// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2026 Omnipha
 *
 * Mainline NCI-over-I2C driver for the SLM NFC controller ("slm,slmnfc").
 *
 * Modeled on drivers/nfc/nxp-nci/i2c.c and drivers/nfc/s3fwrn5/i2c.c, reusing
 * the standard Linux NCI 2.0 core (net/nfc/nci).
 *
 * Hardware notes (measured on Cubot KingKong 11, MT6855 I2C3 @ 0x28):
 *   - NCI 2.0 controller with 3-byte NCI header + payload I2C framing.
 *   - VEN (enable) GPIO is active-HIGH in hardware (stock DT's
 *     GPIO_ACTIVE_LOW flag is inverted); FW_DWNLD stays deasserted (LOW).
 *   - IRQ GPIO asserts HIGH while one or more NCI packets are ready to read.
 */

#include <linux/atomic.h>
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/interrupt.h>
#include <linux/irq.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/nfc.h>
#include <linux/of.h>
#include <linux/skbuff.h>

#include <net/nfc/nci.h>
#include <net/nfc/nci_core.h>
#include <net/nfc/nfc.h>

#define SLMNFC_DRIVER_NAME	"slmnfc"
#define SLMNFC_MAX_RX_ERRORS	20

#define SLMNFC_NFC_PROTOCOLS	(NFC_PROTO_JEWEL_MASK | \
				 NFC_PROTO_MIFARE_MASK | \
				 NFC_PROTO_FELICA_MASK | \
				 NFC_PROTO_ISO14443_MASK | \
				 NFC_PROTO_ISO14443_B_MASK | \
				 NFC_PROTO_ISO15693_MASK | \
				 NFC_PROTO_NFC_DEP_MASK)

static bool debug;
module_param(debug, bool, 0644);
MODULE_PARM_DESC(debug, "Log all NCI TX/RX frames via dev_info");

struct slmnfc_phy {
	struct i2c_client *i2c_dev;
	struct nci_dev *ndev;
	struct gpio_desc *gpiod_ven;
	struct gpio_desc *gpiod_fw;
	struct gpio_desc *gpiod_irq;
	struct clk *clk;
	int irq;

	struct mutex lock; /* Serializes power state and I2C transfers */
	atomic_t irq_enabled;
	bool powered;
	int hard_fault;
	unsigned int rx_err_cnt;
};

static void slmnfc_log_rx_frame(struct slmnfc_phy *phy, const u8 *data,
				size_t len)
{
	struct device *dev = &phy->i2c_dev->dev;
	size_t dump_len = min_t(size_t, len, 64);
	u8 mt, status;
	u16 opcode;

	if (len < NCI_CTRL_HDR_SIZE)
		return;

	mt = nci_mt(data);
	opcode = nci_opcode(data);
	status = (len > NCI_CTRL_HDR_SIZE) ? data[NCI_CTRL_HDR_SIZE] : 0xff;

	if (mt == NCI_MT_RSP_PKT) {
		switch (opcode) {
		case NCI_OP_CORE_RESET_RSP:
			dev_info(dev,
				 "NCI RX CORE_RESET_RSP: status=0x%02x (%*ph)\n",
				 status, (int)dump_len, data);
			return;
		case NCI_OP_CORE_INIT_RSP:
			dev_info(dev,
				 "NCI RX CORE_INIT_RSP: status=0x%02x len=%zu (%*ph)\n",
				 status, len, (int)dump_len, data);
			return;
		case NCI_OP_RF_DISCOVER_MAP_RSP:
			dev_info(dev,
				 "NCI RX RF_DISCOVER_MAP_RSP: status=0x%02x (%*ph)\n",
				 status, (int)dump_len, data);
			return;
		case NCI_OP_RF_DISCOVER_RSP:
			dev_info(dev,
				 "NCI RX RF_DISCOVER_RSP: status=0x%02x (%*ph)\n",
				 status, (int)dump_len, data);
			return;
		case NCI_OP_RF_DEACTIVATE_RSP:
			dev_info(dev,
				 "NCI RX RF_DEACTIVATE_RSP: status=0x%02x (%*ph)\n",
				 status, (int)dump_len, data);
			return;
		default:
			break;
		}
	} else if (mt == NCI_MT_NTF_PKT) {
		switch (opcode) {
		case NCI_OP_CORE_RESET_NTF:
			if (len >= NCI_CTRL_HDR_SIZE + 4) {
				dev_info(dev,
					 "NCI RX CORE_RESET_NTF: trigger=0x%02x cfg=0x%02x nci_ver=0x%02x mfr=0x%02x (%*ph)\n",
					 data[3], data[4], data[5], data[6],
					 (int)dump_len, data);
				return;
			}
			break;
		case NCI_OP_RF_DISCOVER_NTF:
			dev_info(dev,
				 "NCI RX RF_DISCOVER_NTF: len=%zu (%*ph)\n",
				 len, (int)dump_len, data);
			return;
		case NCI_OP_RF_INTF_ACTIVATED_NTF:
			dev_info(dev,
				 "NCI RX RF_INTF_ACTIVATED_NTF: len=%zu (%*ph)\n",
				 len, (int)dump_len, data);
			return;
		default:
			break;
		}
	}

	if (debug)
		dev_info(dev, "NCI RX (%zu B): %*ph\n",
			 len, (int)dump_len, data);
	else
		dev_dbg(dev, "NCI RX (%zu B): %*ph\n",
			len, (int)dump_len, data);
}

static void slmnfc_log_tx_frame(struct slmnfc_phy *phy, const u8 *data,
				size_t len)
{
	struct device *dev = &phy->i2c_dev->dev;
	size_t dump_len = min_t(size_t, len, 64);

	if (debug)
		dev_info(dev, "NCI TX (%zu B): %*ph\n",
			 len, (int)dump_len, data);
	else
		dev_dbg(dev, "NCI TX (%zu B): %*ph\n",
			len, (int)dump_len, data);
}

static void slmnfc_power_on(struct slmnfc_phy *phy)
{
	if (phy->gpiod_fw)
		gpiod_set_value_cansleep(phy->gpiod_fw, 0);

	gpiod_set_value_cansleep(phy->gpiod_ven, 0);
	usleep_range(10000, 15000);
	gpiod_set_value_cansleep(phy->gpiod_ven, 1);
	msleep(20);
}

static void slmnfc_power_off(struct slmnfc_phy *phy)
{
	if (phy->gpiod_fw)
		gpiod_set_value_cansleep(phy->gpiod_fw, 0);

	gpiod_set_value_cansleep(phy->gpiod_ven, 0);
	usleep_range(10000, 15000);
}

static int slmnfc_nci_open(struct nci_dev *ndev)
{
	struct slmnfc_phy *phy = nci_get_drvdata(ndev);

	mutex_lock(&phy->lock);
	if (phy->powered) {
		mutex_unlock(&phy->lock);
		return -EBUSY;
	}

	phy->hard_fault = 0;
	phy->rx_err_cnt = 0;
	slmnfc_power_on(phy);
	phy->powered = true;
	mutex_unlock(&phy->lock);

	if (!atomic_xchg(&phy->irq_enabled, 1))
		enable_irq(phy->irq);

	return 0;
}

static int slmnfc_nci_close(struct nci_dev *ndev)
{
	struct slmnfc_phy *phy = nci_get_drvdata(ndev);
	bool was_powered;

	mutex_lock(&phy->lock);
	was_powered = phy->powered;
	phy->powered = false;
	mutex_unlock(&phy->lock);

	if (atomic_xchg(&phy->irq_enabled, 0))
		disable_irq(phy->irq);

	if (was_powered) {
		mutex_lock(&phy->lock);
		slmnfc_power_off(phy);
		mutex_unlock(&phy->lock);
	}

	return 0;
}

static int slmnfc_nci_send(struct nci_dev *ndev, struct sk_buff *skb)
{
	struct slmnfc_phy *phy = nci_get_drvdata(ndev);
	struct i2c_client *client = phy->i2c_dev;
	int r;

	mutex_lock(&phy->lock);
	if (!phy->powered) {
		r = -EINVAL;
		goto out;
	}

	if (phy->hard_fault) {
		r = phy->hard_fault;
		goto out;
	}

	slmnfc_log_tx_frame(phy, skb->data, skb->len);

	r = i2c_master_send(client, skb->data, skb->len);
	if (r == -ENXIO || r == -EREMOTEIO) {
		/* Retry once in case controller was waking from standby */
		usleep_range(10000, 15000);
		r = i2c_master_send(client, skb->data, skb->len);
	}

	if (r < 0) {
		dev_err(&client->dev, "I2C send failed (%d)\n", r);
	} else if (r != skb->len) {
		dev_err(&client->dev, "short I2C send: %d of %u bytes\n",
			r, skb->len);
		r = -EREMOTEIO;
	} else {
		r = 0;
	}

out:
	mutex_unlock(&phy->lock);

	if (r < 0)
		kfree_skb(skb);
	else
		consume_skb(skb);

	return r;
}

static const struct nci_ops slmnfc_nci_ops = {
	.open = slmnfc_nci_open,
	.close = slmnfc_nci_close,
	.send = slmnfc_nci_send,
};

static int slmnfc_i2c_read_frame(struct slmnfc_phy *phy, struct sk_buff **skb)
{
	struct i2c_client *client = phy->i2c_dev;
	struct nci_ctrl_hdr hdr;
	int r;

	r = i2c_master_recv(client, (u8 *)&hdr, NCI_CTRL_HDR_SIZE);
	if (r < 0)
		return r;
	if (r != NCI_CTRL_HDR_SIZE) {
		dev_err(&client->dev, "short NCI header read: %d bytes\n", r);
		return -EBADMSG;
	}

	*skb = alloc_skb(NCI_CTRL_HDR_SIZE + hdr.plen, GFP_KERNEL);
	if (!*skb)
		return -ENOMEM;

	skb_put_data(*skb, &hdr, NCI_CTRL_HDR_SIZE);

	if (!hdr.plen)
		return 0;

	r = i2c_master_recv(client, skb_put(*skb, hdr.plen), hdr.plen);
	if (r < 0)
		goto err_free;
	if (r != hdr.plen) {
		dev_err(&client->dev,
			"short NCI payload read: %d of %u bytes\n",
			r, hdr.plen);
		r = -EBADMSG;
		goto err_free;
	}

	return 0;

err_free:
	kfree_skb(*skb);
	*skb = NULL;
	return r;
}

static irqreturn_t slmnfc_i2c_irq_thread_fn(int irq, void *phy_id)
{
	struct slmnfc_phy *phy = phy_id;
	struct i2c_client *client = phy->i2c_dev;
	struct sk_buff *skb = NULL;
	int r;

	if (!phy || !phy->ndev || irq != phy->irq) {
		WARN_ON_ONCE(1);
		return IRQ_NONE;
	}

	mutex_lock(&phy->lock);

	if (!phy->powered || phy->hard_fault) {
		mutex_unlock(&phy->lock);
		return IRQ_HANDLED;
	}

	r = slmnfc_i2c_read_frame(phy, &skb);
	if (r < 0) {
		phy->rx_err_cnt++;
		if (r == -ENXIO)
			dev_dbg(&client->dev,
				"no NCI frame ready yet (-ENXIO, retry %u)\n",
				phy->rx_err_cnt);
		else
			dev_err(&client->dev,
				"NCI I2C read failed (%d, retry %u)\n",
				r, phy->rx_err_cnt);

		if (phy->rx_err_cnt >= SLMNFC_MAX_RX_ERRORS) {
			dev_err(&client->dev,
				"disabling IRQ after %u consecutive I2C read errors\n",
				phy->rx_err_cnt);
			phy->hard_fault = r;
			if (atomic_xchg(&phy->irq_enabled, 0))
				disable_irq_nosync(phy->irq);
		} else {
			usleep_range(1000, 2000);
		}

		mutex_unlock(&phy->lock);
		return IRQ_HANDLED;
	}

	phy->rx_err_cnt = 0;
	slmnfc_log_rx_frame(phy, skb->data, skb->len);
	mutex_unlock(&phy->lock);

	nci_recv_frame(phy->ndev, skb);
	return IRQ_HANDLED;
}

static int slmnfc_i2c_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct slmnfc_phy *phy;
	unsigned long irqflags;
	int r;

	if (!i2c_check_functionality(client->adapter, I2C_FUNC_I2C))
		return dev_err_probe(dev, -ENODEV, "I2C_FUNC_I2C required\n");

	phy = devm_kzalloc(dev, sizeof(*phy), GFP_KERNEL);
	if (!phy)
		return -ENOMEM;

	phy->i2c_dev = client;
	mutex_init(&phy->lock);
	atomic_set(&phy->irq_enabled, 0);
	i2c_set_clientdata(client, phy);

	/*
	 * Prefer standard mainline GPIO names ("enable", "firmware"), with
	 * fallback to vendor stock property names ("slm,slmnfc-ven",
	 * "slm,slmnfc-fw-dwnld"). Hardware VEN is active-HIGH.
	 */
	phy->gpiod_ven = devm_gpiod_get_optional(dev, "enable", GPIOD_OUT_LOW);
	if (IS_ERR(phy->gpiod_ven))
		return dev_err_probe(dev, PTR_ERR(phy->gpiod_ven),
				     "failed to get enable GPIO\n");
	if (!phy->gpiod_ven) {
		phy->gpiod_ven = devm_gpiod_get(dev, "slm,slmnfc-ven",
						GPIOD_OUT_LOW);
		if (IS_ERR(phy->gpiod_ven))
			return dev_err_probe(dev, PTR_ERR(phy->gpiod_ven),
					     "failed to get VEN GPIO\n");
	}

	phy->gpiod_fw = devm_gpiod_get_optional(dev, "firmware", GPIOD_OUT_LOW);
	if (IS_ERR(phy->gpiod_fw))
		return dev_err_probe(dev, PTR_ERR(phy->gpiod_fw),
				     "failed to get firmware GPIO\n");
	if (!phy->gpiod_fw) {
		phy->gpiod_fw = devm_gpiod_get_optional(dev,
							"slm,slmnfc-fw-dwnld",
							GPIOD_OUT_LOW);
		if (IS_ERR(phy->gpiod_fw))
			return dev_err_probe(dev, PTR_ERR(phy->gpiod_fw),
					     "failed to get FW_DWNLD GPIO\n");
	}

	phy->clk = devm_clk_get_optional_enabled(dev, NULL);
	if (IS_ERR(phy->clk))
		return dev_err_probe(dev, PTR_ERR(phy->clk),
				     "failed to enable reference clock\n");

	phy->irq = client->irq;
	if (phy->irq <= 0) {
		phy->gpiod_irq = devm_gpiod_get_optional(dev, "slm,slmnfc-irq",
							 GPIOD_IN);
		if (IS_ERR(phy->gpiod_irq))
			return dev_err_probe(dev, PTR_ERR(phy->gpiod_irq),
					     "failed to get IRQ GPIO\n");
		if (phy->gpiod_irq)
			phy->irq = gpiod_to_irq(phy->gpiod_irq);
	}
	if (phy->irq <= 0)
		return dev_err_probe(dev, -EINVAL, "no valid IRQ configured\n");

	irqflags = irq_get_trigger_type(phy->irq);
	if (!irqflags)
		irqflags = IRQF_TRIGGER_HIGH;

	phy->ndev = nci_allocate_device(&slmnfc_nci_ops, SLMNFC_NFC_PROTOCOLS,
					0, 0);
	if (!phy->ndev)
		return -ENOMEM;

	nci_set_parent_dev(phy->ndev, dev);
	nci_set_drvdata(phy->ndev, phy);

	r = devm_request_threaded_irq(dev, phy->irq, NULL,
				      slmnfc_i2c_irq_thread_fn,
				      irqflags | IRQF_ONESHOT | IRQF_NO_AUTOEN,
				      SLMNFC_DRIVER_NAME, phy);
	if (r < 0) {
		dev_err(dev, "failed to request IRQ %d (%d)\n", phy->irq, r);
		nci_free_device(phy->ndev);
		return r;
	}

	r = nci_register_device(phy->ndev);
	if (r < 0) {
		dev_err(dev, "failed to register NCI device (%d)\n", r);
		devm_free_irq(dev, phy->irq, phy);
		nci_free_device(phy->ndev);
		return r;
	}

	dev_info(dev, "registered NCI-over-I2C device %s (irq=%d, trigger=0x%lx)\n",
		 dev_name(&phy->ndev->nfc_dev->dev), phy->irq, irqflags);
	return 0;
}

static void slmnfc_i2c_remove(struct i2c_client *client)
{
	struct slmnfc_phy *phy = i2c_get_clientdata(client);

	nci_unregister_device(phy->ndev);

	if (atomic_xchg(&phy->irq_enabled, 0))
		disable_irq(phy->irq);

	devm_free_irq(&client->dev, phy->irq, phy);
	slmnfc_power_off(phy);
	nci_free_device(phy->ndev);
}

static const struct i2c_device_id slmnfc_i2c_id_table[] = {
	{ .name = SLMNFC_DRIVER_NAME },
	{ }
};
MODULE_DEVICE_TABLE(i2c, slmnfc_i2c_id_table);

static const struct of_device_id slmnfc_i2c_of_match[] = {
	{ .compatible = "slm,slmnfc" },
	{ }
};
MODULE_DEVICE_TABLE(of, slmnfc_i2c_of_match);

static struct i2c_driver slmnfc_i2c_driver = {
	.driver = {
		.name = SLMNFC_DRIVER_NAME,
		.of_match_table = slmnfc_i2c_of_match,
	},
	.probe = slmnfc_i2c_probe,
	.remove = slmnfc_i2c_remove,
	.id_table = slmnfc_i2c_id_table,
};
module_i2c_driver(slmnfc_i2c_driver);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("SLM NCI-over-I2C NFC controller driver");
MODULE_AUTHOR("Omnipha");
