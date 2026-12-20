// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2020 MediaTek Inc.
 *
 * MT6375 USB Type-C Port Controller (TCPC) driver.
 *
 * The MT6375 is a multi-function PMIC whose TCPC register block lives on its
 * own I2C slave address (0x4e), separate from the PMU/charger block (0x34).
 * This driver binds address 0x4e directly and plugs the port into the mainline
 * TCPCI/TCPM framework, while driving the MT6375 5.0 V / 1.8 A OTG VBUS boost
 * and acknowledging the shared PMU interrupt bank on slave 0x34.
 */

#include <linux/bits.h>
#include <linux/delay.h>
#include <linux/i2c.h>
#include <linux/interrupt.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/pm_wakeirq.h>
#include <linux/power_supply.h>
#include <linux/regmap.h>
#include <linux/string.h>
#include <linux/usb/tcpci.h>
#include <linux/usb/tcpm.h>
#include <linux/usb/typec.h>
#include <linux/workqueue.h>

#define MT6375_TCPC_I2C_ADDR		0x4e
#define MT6375_PMU_I2C_ADDR		0x34

#define MT6375_VID			0x29cf
#define MT6375_PID			0x6375

/* TCPC block (I2C slave 0x4e), vendor registers */
#define MT6375_REG_PHYCTRL1		0x80
#define MT6375_REG_PHYCTRL2		0x81
#define MT6375_REG_PHYCTRL3		0x82
#define MT6375_REG_PHYCTRL7		0x86
#define MT6375_REG_VCONCTRL2		0x8b
#define MT6375_REG_VCONCTRL3		0x8c
#define MT6375_REG_SYSCTRL1		0x8f
#define MT6375_REG_MTMASK1		0x91
#define MT6375_REG_MTMASK_NUM		7
#define MT6375_REG_MTINT1		0x98
#define MT6375_REG_MTINT_NUM		7
#define MT6375_REG_MTST2		0xa0
#define MT6375_REG_PHYCTRL9		0xac
#define MT6375_REG_SYSCTRL3		0xb0
#define MT6375_REG_TCPCCTRL1		0xb1
#define MT6375_REG_TCPCCTRL2		0xb2
#define MT6375_REG_TCPCCTRL3		0xb3
#define MT6375_REG_WATCHDOGCTRL		0xbe
#define MT6375_REG_I2CTORSTCTRL		0xbf
#define MT6375_REG_HILOCTRL9		0xc8
#define MT6375_REG_SHIELDCTRL1		0xca
#define MT6375_REG_FODCTRL		0xcf

/* PMU/charger block (I2C slave 0x34) */
#define MT6375_PMU_REG_TM_PAS_CODE1	0x07
#define MT6375_PMU_REG_CHG_TOP1		0x20
#define MT6375_PMU_REG_CHG_TOP2		0x21
#define MT6375_PMU_REG_CHG_VSYS		0x29
#define MT6375_PMU_REG_OTG_V		0x31
#define MT6375_PMU_REG_OTG_C		0x32
#define MT6375_PMU_REG_CHG_DUMY0	0x35
#define MT6375_PMU_REG_CHG_HD_BUCK5	0x40
#define MT6375_PMU_REG_IRQ0		0xd0
#define MT6375_PMU_REG_PD_EVT		0xdf
#define MT6375_PMU_REG_IRQ_MASK0	0xf0
#define MT6375_PMU_REG_PD_EVT_MASK	0xff
#define MT6375_PMU_IRQ_REGS		16
#define MT6375_PMU_PD_EVT_BIT		BIT(0)

#define MT6375_MSK_VCON_OVCC1		BIT(0)
#define MT6375_MSK_VCON_OVCC2		BIT(1)
#define MT6375_MSK_VCON_RVP		BIT(2)
#define MT6375_MSK_VCON_UVP		BIT(4)
#define MT6375_MSK_VCON_SHTGND		BIT(5)
#define MT6375_MSK_VCON_FAULT		(MT6375_MSK_VCON_OVCC1 | \
					 MT6375_MSK_VCON_OVCC2 | \
					 MT6375_MSK_VCON_RVP | \
					 MT6375_MSK_VCON_UVP | \
					 MT6375_MSK_VCON_SHTGND)

#define MT6375_MSK_VCON_RVPCPEN		BIT(1)
#define MT6375_MSK_VCON_RVPEN		BIT(3)
#define MT6375_MSK_VCON_OVCCEN		BIT(7)
#define MT6375_MSK_VCON_PROTEN		(MT6375_MSK_VCON_RVPCPEN | \
					 MT6375_MSK_VCON_RVPEN | \
					 MT6375_MSK_VCON_OVCCEN)
#define MT6375_MSK_VCON_OVPEN		BIT(4)

#define MT6375_MSK_VCONN_UVP_CPEN	BIT(5)
#define MT6375_MSK_VCONN_OCP_CPEN	BIT(4)
#define MT6375_MSK_VCONN_UVP_OCP_CPEN	(MT6375_MSK_VCONN_UVP_CPEN | \
					 MT6375_MSK_VCONN_OCP_CPEN)

#define MT6375_MSK_VBUSDISCHG_OPT	BIT(6)
#define MT6375_MSK_OPEN40MS_EN		BIT(4)
#define MT6375_MSK_FOD_SNK_EN		BIT(6)

/* OTG boost: 4.85 V + 25 mV * (sel - 20) -> sel 26 = 5.00 V; sel 4 = 1.8 A */
#define MT6375_MSK_OTG_EN		BIT(2)
#define MT6375_MSK_OTG_CV		GENMASK(5, 0)
#define MT6375_MSK_OTG_CC		GENMASK(2, 0)
#define MT6375_OTG_VSEL_5V0		26
#define MT6375_OTG_CSEL_1A8		4

static const u8 mt6375_vend_alert_clearall[MT6375_REG_MTINT_NUM] = {
	0x3f, 0xfd, 0xf0, 0xe3, 0xff, 0xf8, 0x3f,
};

struct mt6375_tcpc {
	struct device *dev;
	struct i2c_client *client;
	struct regmap *regmap;
	struct tcpci *tcpci;
	struct tcpci_data tcpci_data;
	int irq;
	bool otg_enabled;
	struct delayed_work poll_work;
};

static int mt6375_pmu_read(struct mt6375_tcpc *priv, u8 reg, void *buf,
			   size_t len)
{
	struct i2c_msg msgs[2] = {
		{
			.addr = MT6375_PMU_I2C_ADDR,
			.flags = 0,
			.len = 1,
			.buf = &reg,
		},
		{
			.addr = MT6375_PMU_I2C_ADDR,
			.flags = I2C_M_RD,
			.len = len,
			.buf = buf,
		},
	};
	int ret;

	ret = i2c_transfer(priv->client->adapter, msgs, ARRAY_SIZE(msgs));
	if (ret < 0)
		return ret;

	return ret == ARRAY_SIZE(msgs) ? 0 : -EIO;
}

static int mt6375_pmu_write(struct mt6375_tcpc *priv, u8 reg, const void *buf,
			    size_t len)
{
	u8 wbuf[1 + MT6375_PMU_IRQ_REGS];
	struct i2c_msg msg = {
		.addr = MT6375_PMU_I2C_ADDR,
		.flags = 0,
		.len = len + 1,
		.buf = wbuf,
	};
	int ret;

	if (WARN_ON(len > MT6375_PMU_IRQ_REGS))
		return -EINVAL;

	wbuf[0] = reg;
	memcpy(wbuf + 1, buf, len);

	ret = i2c_transfer(priv->client->adapter, &msg, 1);
	if (ret < 0)
		return ret;

	return ret == 1 ? 0 : -EIO;
}

static int mt6375_pmu_write8(struct mt6375_tcpc *priv, u8 reg, u8 val)
{
	return mt6375_pmu_write(priv, reg, &val, 1);
}

static int mt6375_pmu_update_bits(struct mt6375_tcpc *priv, u8 reg, u8 mask,
				  u8 val)
{
	u8 tmp;
	int ret;

	ret = mt6375_pmu_read(priv, reg, &tmp, 1);
	if (ret)
		return ret;

	tmp = (tmp & ~mask) | (val & mask);
	return mt6375_pmu_write8(priv, reg, tmp);
}

static int mt6375_pmu_mask_all_irqs(struct mt6375_tcpc *priv)
{
	u8 mask[MT6375_PMU_IRQ_REGS];

	memset(mask, 0xff, sizeof(mask));
	return mt6375_pmu_write(priv, MT6375_PMU_REG_IRQ_MASK0, mask,
				sizeof(mask));
}

static int mt6375_pmu_unmask_pd_evt(struct mt6375_tcpc *priv)
{
	return mt6375_pmu_update_bits(priv, MT6375_PMU_REG_PD_EVT_MASK,
				      MT6375_PMU_PD_EVT_BIT, 0);
}

static int mt6375_sw_reset(struct mt6375_tcpc *priv)
{
	int ret;

	ret = regmap_write(priv->regmap, MT6375_REG_SYSCTRL3, 0x01);
	if (ret)
		return ret;

	usleep_range(1000, 2000);
	return 0;
}

static int mt6375_tcpc_init(struct tcpci *tcpci, struct tcpci_data *data)
{
	struct mt6375_tcpc *priv = container_of(data, struct mt6375_tcpc,
						tcpci_data);
	struct regmap *regmap = priv->regmap;
	u16 val;
	int i, ret;

	/* UFP Both RD setting: DRP = 0, RpVal = 0 (default), Rd, Rd */
	ret = regmap_write(regmap, TCPC_ROLE_CTRL, 0x0a);
	if (ret)
		return ret;

	/* tTCPCFilter = 250us */
	ret = regmap_write(regmap, MT6375_REG_TCPCCTRL1, 0x0a);
	if (ret)
		return ret;

	/* DRP Toggle Cycle & 30% Rp duty cycle */
	ret = regmap_write(regmap, MT6375_REG_TCPCCTRL2, 0x00);
	if (ret)
		return ret;

	val = 308;
	ret = regmap_raw_write(regmap, MT6375_REG_TCPCCTRL3, &val, sizeof(val));
	if (ret)
		return ret;

	ret = regmap_write(regmap, MT6375_REG_PHYCTRL1, 0x74);
	if (ret)
		return ret;

	ret = regmap_write(regmap, MT6375_REG_PHYCTRL2, 0x3a);
	if (ret)
		return ret;

	ret = regmap_write(regmap, MT6375_REG_PHYCTRL3, 0x82);
	if (ret)
		return ret;

	ret = regmap_write(regmap, MT6375_REG_PHYCTRL7, 0x36);
	if (ret)
		return ret;

	ret = regmap_write(regmap, MT6375_REG_PHYCTRL9, 0x3c);
	if (ret)
		return ret;

	/* Enable PD Vconn current limit mode, ocp sel 100mA, analog OVP */
	ret = regmap_write(regmap, MT6375_REG_VCONCTRL3, 0x11);
	if (ret)
		return ret;

	/* Set HILOCCFILTER 250us */
	ret = regmap_write(regmap, MT6375_REG_HILOCTRL9, 0xaa);
	if (ret)
		return ret;

	/* Enable CC open 40ms when PMIC SYSUV */
	ret = regmap_update_bits(regmap, MT6375_REG_SHIELDCTRL1,
				 MT6375_MSK_OPEN40MS_EN,
				 MT6375_MSK_OPEN40MS_EN);
	if (ret)
		return ret;

	ret = regmap_update_bits(regmap, TCPC_TCPC_CTRL,
				 TCPC_TCPC_CTRL_EN_LK4CONN_ALRT,
				 TCPC_TCPC_CTRL_EN_LK4CONN_ALRT);
	if (ret)
		return ret;

	/*
	 * Standard TCPCI alerts only: do not unmask VENDOR_DEFINED (BIT(15))
	 * because tcpci_irq() does not clear MTINT1..7, leaving INT_N wedged
	 * low and blocking subsequent PMU PD_EVT edge latches.
	 */
	val = TCPC_ALERT_CC_STATUS | TCPC_ALERT_VBUS_DISCNCT |
	      TCPC_ALERT_FAULT | TCPC_ALERT_POWER_STATUS |
	      TCPC_ALERT_TX_SUCCESS | TCPC_ALERT_TX_DISCARDED |
	      TCPC_ALERT_TX_FAILED | TCPC_ALERT_RX_HARD_RST |
	      TCPC_ALERT_RX_STATUS | TCPC_ALERT_RX_BUF_OVF;
	ret = regmap_raw_write(regmap, TCPC_ALERT_MASK, &val, sizeof(val));
	if (ret)
		return ret;

	ret = regmap_write(regmap, TCPC_POWER_STATUS_MASK, 0x00);
	if (ret)
		return ret;

	ret = regmap_write(regmap, TCPC_FAULT_STATUS_MASK,
			   TCPC_FAULT_STATUS_MASK_VCONN_OC);
	if (ret)
		return ret;

	ret = regmap_write(regmap, TCPC_EXTENDED_STATUS_MASK, 0x00);
	if (ret)
		return ret;

	for (i = 0; i < MT6375_REG_MTMASK_NUM; i++) {
		ret = regmap_write(regmap, MT6375_REG_MTMASK1 + i, 0x00);
		if (ret)
			return ret;
	}

	ret = regmap_bulk_write(regmap, MT6375_REG_MTINT1,
				mt6375_vend_alert_clearall,
				ARRAY_SIZE(mt6375_vend_alert_clearall));
	if (ret)
		return ret;

	ret = regmap_update_bits(regmap, MT6375_REG_WATCHDOGCTRL,
				 MT6375_MSK_VBUSDISCHG_OPT,
				 MT6375_MSK_VBUSDISCHG_OPT);
	if (ret)
		return ret;

	ret = regmap_update_bits(regmap, TCPC_POWER_CTRL,
				 TCPC_POWER_CTRL_BLEED_DISCHARGE, 0);
	if (ret)
		return ret;

	/* SHIPPING off, AUTOIDLE enable, TIMEOUT = 6.4ms */
	ret = regmap_write(regmap, MT6375_REG_SYSCTRL1, 0xb8);
	if (ret)
		return ret;
	mdelay(1);

	/* Disable FOD sink detector */
	return regmap_update_bits(regmap, MT6375_REG_FODCTRL,
				  MT6375_MSK_FOD_SNK_EN, 0);
}

static int mt6375_set_vconn(struct tcpci *tcpci, struct tcpci_data *data,
			    bool enable)
{
	struct mt6375_tcpc *priv = container_of(data, struct mt6375_tcpc,
						tcpci_data);
	struct regmap *regmap = priv->regmap;
	unsigned int status;
	int ret;

	if (enable) {
		ret = regmap_update_bits(regmap, MT6375_REG_VCONCTRL3,
					 MT6375_MSK_VCON_OVPEN,
					 MT6375_MSK_VCON_OVPEN);
		if (ret)
			return ret;

		ret = regmap_update_bits(regmap, MT6375_REG_VCONCTRL2,
					 MT6375_MSK_VCON_PROTEN,
					 MT6375_MSK_VCON_PROTEN);
		if (ret)
			return ret;

		usleep_range(20, 50);

		ret = regmap_read(regmap, MT6375_REG_MTST2, &status);
		if (!ret && (status & MT6375_MSK_VCON_FAULT))
			return -EINVAL;
	}

	ret = regmap_update_bits(regmap, TCPC_POWER_CTRL,
				 TCPC_POWER_CTRL_VCONN_ENABLE,
				 enable ? TCPC_POWER_CTRL_VCONN_ENABLE : 0);
	if (ret)
		return ret;

	if (!enable) {
		ret = regmap_update_bits(regmap, MT6375_REG_VCONCTRL2,
					 MT6375_MSK_VCON_PROTEN, 0);
		if (ret)
			return ret;

		ret = regmap_update_bits(regmap, MT6375_REG_VCONCTRL3,
					 MT6375_MSK_VCON_OVPEN, 0);
		if (ret)
			return ret;
	}

	mdelay(1);

	return regmap_update_bits(regmap, MT6375_REG_I2CTORSTCTRL,
				  MT6375_MSK_VCONN_UVP_OCP_CPEN,
				  enable ? MT6375_MSK_VCONN_UVP_OCP_CPEN : 0);
}

static int mt6375_otg_set_boost(struct mt6375_tcpc *priv, bool boost)
{
	static const u8 regs[] = {
		MT6375_PMU_REG_CHG_TOP2,
		MT6375_PMU_REG_CHG_DUMY0,
		MT6375_PMU_REG_CHG_HD_BUCK5,
		MT6375_PMU_REG_CHG_VSYS,
	};
	static const u8 msks[] = { 0xc0, 0x03, 0xc0, 0x80 };
	static const u8 buck[] = { 0x40, 0x00, 0x40, 0x80 };
	static const u8 boost_val[] = { 0x00, 0x03, 0xc0, 0x00 };
	int i, ret;

	ret = mt6375_pmu_write8(priv, MT6375_PMU_REG_TM_PAS_CODE1, 0x69);
	if (ret)
		return ret;

	for (i = 0; i < ARRAY_SIZE(regs); i++) {
		ret = mt6375_pmu_update_bits(priv, regs[i], msks[i],
					     boost ? boost_val[i] : buck[i]);
		if (ret)
			break;
	}

	mt6375_pmu_write8(priv, MT6375_PMU_REG_TM_PAS_CODE1, 0x00);
	return ret;
}

static int mt6375_otg_enable(struct mt6375_tcpc *priv)
{
	int ret;

	ret = mt6375_otg_set_boost(priv, true);
	if (ret)
		return ret;

	ret = mt6375_pmu_update_bits(priv, MT6375_PMU_REG_OTG_V,
				     MT6375_MSK_OTG_CV, MT6375_OTG_VSEL_5V0);
	if (ret)
		return ret;

	ret = mt6375_pmu_update_bits(priv, MT6375_PMU_REG_OTG_C,
				     MT6375_MSK_OTG_CC, MT6375_OTG_CSEL_1A8);
	if (ret)
		return ret;

	return mt6375_pmu_update_bits(priv, MT6375_PMU_REG_CHG_TOP1,
				      MT6375_MSK_OTG_EN, MT6375_MSK_OTG_EN);
}

static void mt6375_notify_usb_psy(struct mt6375_tcpc *priv)
{
	struct power_supply *psy;

	psy = power_supply_get_by_name("mt6375-usb");
	if (!psy)
		return;

	power_supply_changed(psy);
	power_supply_put(psy);
}

static int mt6375_otg_disable(struct mt6375_tcpc *priv)
{
	int ret, ret2;

	ret = mt6375_pmu_update_bits(priv, MT6375_PMU_REG_CHG_TOP1,
				     MT6375_MSK_OTG_EN, 0);
	ret2 = mt6375_otg_set_boost(priv, false);
	return ret ? ret : ret2;
}

static int mt6375_set_vbus(struct tcpci *tcpci, struct tcpci_data *data,
			   bool source, bool sink)
{
	struct mt6375_tcpc *priv = container_of(data, struct mt6375_tcpc,
						tcpci_data);
	int ret;

	if (source == priv->otg_enabled)
		return 1;

	ret = source ? mt6375_otg_enable(priv) : mt6375_otg_disable(priv);
	if (ret < 0)
		return ret;

	priv->otg_enabled = source;
	mt6375_notify_usb_psy(priv);
	return 1;
}

static void mt6375_poll_work(struct work_struct *work)
{
	struct mt6375_tcpc *priv = container_of(to_delayed_work(work),
						struct mt6375_tcpc, poll_work);

	tcpci_irq(priv->tcpci);
	schedule_delayed_work(&priv->poll_work, msecs_to_jiffies(100));
}

static irqreturn_t mt6375_irq(int irq, void *dev_id)
{
	struct mt6375_tcpc *priv = dev_id;
	u8 evt[MT6375_PMU_IRQ_REGS];
	int i, ret;

	for (i = 0; i < 4; i++) {
		ret = mt6375_pmu_read(priv, MT6375_PMU_REG_IRQ0, evt,
				      sizeof(evt));
		if (ret)
			break;

		if (!memchr_inv(evt, 0, sizeof(evt)))
			break;

		mt6375_pmu_write(priv, MT6375_PMU_REG_IRQ0, evt, sizeof(evt));
		tcpci_irq(priv->tcpci);

		if (!(evt[MT6375_PMU_REG_PD_EVT - MT6375_PMU_REG_IRQ0] & BIT(0)))
			break;
	}

	return IRQ_HANDLED;
}

static void mt6375_tcpc_unregister(void *data)
{
	struct mt6375_tcpc *priv = data;

	cancel_delayed_work_sync(&priv->poll_work);

	if (priv->otg_enabled) {
		mt6375_otg_disable(priv);
		priv->otg_enabled = false;
		mt6375_notify_usb_psy(priv);
	}

	tcpci_unregister_port(priv->tcpci);
}

static int mt6375_check_id(struct mt6375_tcpc *priv)
{
	u8 id[2];
	int ret;

	ret = regmap_bulk_read(priv->regmap, TCPC_VENDOR_ID, id, sizeof(id));
	if (ret)
		return ret;

	if ((id[1] << 8 | id[0]) != MT6375_VID)
		return dev_err_probe(priv->dev, -ENODEV,
				     "unexpected VID 0x%04x\n",
				     id[1] << 8 | id[0]);

	ret = regmap_bulk_read(priv->regmap, TCPC_PRODUCT_ID, id, sizeof(id));
	if (ret)
		return ret;

	if ((id[1] << 8 | id[0]) != MT6375_PID)
		return dev_err_probe(priv->dev, -ENODEV,
				     "unexpected PID 0x%04x\n",
				     id[1] << 8 | id[0]);

	return 0;
}

static const struct regmap_config mt6375_tcpc_regmap_config = {
	.reg_bits = 8,
	.val_bits = 8,
	.max_register = 0xff,
};

static int mt6375_tcpc_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct mt6375_tcpc *priv;
	u8 top1 = 0;
	int ret;

	if (client->addr != MT6375_TCPC_I2C_ADDR)
		dev_warn(dev, "unexpected I2C address 0x%02x (expected 0x%02x)\n",
			 client->addr, MT6375_TCPC_I2C_ADDR);

	priv = devm_kzalloc(dev, sizeof(*priv), GFP_KERNEL);
	if (!priv)
		return -ENOMEM;

	priv->dev = dev;
	priv->client = client;
	i2c_set_clientdata(client, priv);
	INIT_DELAYED_WORK(&priv->poll_work, mt6375_poll_work);

	priv->regmap = devm_regmap_init_i2c(client, &mt6375_tcpc_regmap_config);
	if (IS_ERR(priv->regmap))
		return dev_err_probe(dev, PTR_ERR(priv->regmap),
				     "failed to init regmap\n");

	ret = mt6375_check_id(priv);
	if (ret)
		return ret;

	priv->irq = client->irq;

	ret = mt6375_sw_reset(priv);
	if (ret)
		return dev_err_probe(dev, ret, "failed to reset TCPC\n");

	ret = mt6375_pmu_read(priv, MT6375_PMU_REG_CHG_TOP1, &top1, 1);
	if (!ret && (top1 & MT6375_MSK_OTG_EN)) {
		dev_warn(dev, "OTG boost was left enabled, turning it off\n");
		mt6375_otg_disable(priv);
	}

	ret = mt6375_pmu_mask_all_irqs(priv);
	if (ret)
		dev_warn(dev, "failed to mask PMU interrupts: %d\n", ret);

	priv->tcpci_data.regmap = priv->regmap;
	priv->tcpci_data.init = mt6375_tcpc_init;
	priv->tcpci_data.set_vconn = mt6375_set_vconn;
	priv->tcpci_data.set_vbus = mt6375_set_vbus;

	priv->tcpci = tcpci_register_port(dev, &priv->tcpci_data);
	if (IS_ERR(priv->tcpci))
		return dev_err_probe(dev, PTR_ERR(priv->tcpci),
				     "failed to register TCPCI port\n");

	ret = devm_add_action_or_reset(dev, mt6375_tcpc_unregister, priv);
	if (ret)
		return ret;

	if (priv->irq > 0) {
		u8 evt[MT6375_PMU_IRQ_REGS];

		/*
		 * Drain alerts raised during tcpm_init() and ack stale PMU
		 * latches before unmasking PD_EVT so TCPC INT_N starts high.
		 */
		tcpci_irq(priv->tcpci);
		if (!mt6375_pmu_read(priv, MT6375_PMU_REG_IRQ0, evt,
				     sizeof(evt)) &&
		    memchr_inv(evt, 0, sizeof(evt)))
			mt6375_pmu_write(priv, MT6375_PMU_REG_IRQ0, evt,
					 sizeof(evt));

		ret = devm_request_threaded_irq(dev, priv->irq, NULL,
						mt6375_irq,
						IRQF_ONESHOT | IRQF_SHARED,
						dev_name(dev), priv);
		if (ret) {
			dev_warn(dev, "failed to request irq %d (%d), falling back to 100 ms polling\n",
				 priv->irq, ret);
			priv->irq = 0;
			schedule_delayed_work(&priv->poll_work, msecs_to_jiffies(100));
		} else {
			ret = mt6375_pmu_unmask_pd_evt(priv);
			if (ret)
				dev_warn(dev, "failed to unmask PD_EVT: %d\n", ret);

			device_init_wakeup(dev, true);
			dev_pm_set_wake_irq(dev, priv->irq);
		}
	} else {
		dev_warn(dev, "no interrupt, polling TCPC every 100 ms\n");
		schedule_delayed_work(&priv->poll_work, msecs_to_jiffies(100));
	}

	dev_info(dev, "MT6375 TCPC registered (irq %d)\n", priv->irq);
	return 0;
}

static void mt6375_tcpc_remove(struct i2c_client *client)
{
	dev_pm_clear_wake_irq(&client->dev);
	device_init_wakeup(&client->dev, false);
}

static const struct of_device_id mt6375_tcpc_of_match[] = {
	{ .compatible = "mediatek,mt6375-tcpc" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, mt6375_tcpc_of_match);

static const struct i2c_device_id mt6375_tcpc_id[] = {
	{ "mt6375-tcpc" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(i2c, mt6375_tcpc_id);

static struct i2c_driver mt6375_tcpc_driver = {
	.driver = {
		.name = "mt6375-tcpc",
		.of_match_table = mt6375_tcpc_of_match,
	},
	.probe = mt6375_tcpc_probe,
	.remove = mt6375_tcpc_remove,
	.id_table = mt6375_tcpc_id,
};
module_i2c_driver(mt6375_tcpc_driver);

MODULE_AUTHOR("Gene Chen <gene_chen@richtek.com>");
MODULE_AUTHOR("MediaTek Inc.");
MODULE_DESCRIPTION("MT6375 USB Type-C Port Controller Interface driver");
MODULE_LICENSE("GPL");
