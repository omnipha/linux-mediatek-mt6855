// SPDX-License-Identifier: GPL-2.0-only
/*
 * Chipone ICNL9922C TDDI SPI touchscreen driver (TCS v3.x protocol)
 *
 * Protocol constants, CRC-16/IBM (poly 0x8005), TCS command IDs (0x4003 FW_ID,
 * 0x4005 FW_VER, 0x4103 single-CS touchinfo), and 7-byte touch message format
 * verified against Cubot KingKong 11 (MT6855) stock icnl9922c.ko and
 * vendor_boot_a DTB (/soc/spi3@11013000/touch@0).
 */

#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/input.h>
#include <linux/input/mt.h>
#include <linux/interrupt.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/spi/spi.h>
#include <linux/unaligned.h>

#define ICNL9922C_TCS_RD_ADDR		0xf1
#define ICNL9922C_TCS_WR_ADDR		0xf0
#define ICNL9922C_TCS_TX_HDR_LEN	7
#define ICNL9922C_TCS_RX_TAIL_LEN	5

#define ICNL9922C_CMD_FW_ID		0x4003
#define ICNL9922C_CMD_FW_VER		0x4005
#define ICNL9922C_CMD_GET_TOUCHINFO	0x4103

#define ICNL9922C_TOUCHINFO_LEN		117
#define ICNL9922C_MAX_SLOTS		10

#define ICNL9922C_EV_DOWN		1
#define ICNL9922C_EV_MOVE		2
#define ICNL9922C_EV_STAY		3
#define ICNL9922C_EV_UP			4

struct icnl9922c_touch_msg {
	u8 id;
	__le16 x;
	__le16 y;
	u8 pressure;
	u8 event;
} __packed;

struct icnl9922c_ts {
	struct spi_device *spi;
	struct input_dev *input;
	struct gpio_desc *irq_gpio;
	struct gpio_desc *reset_gpio;
	u32 max_x;
	u32 max_y;
	u32 max_slots;
	int irq;
	u8 tx_buf[256] ____cacheline_aligned;
	u8 rx_buf[256] ____cacheline_aligned;
};

static u16 icnl9922c_crc16(const u8 *data, size_t len)
{
	u16 crc = 0;
	size_t i;
	int b;

	for (i = 0; i < len; i++) {
		crc ^= (u16)data[i] << 8;
		for (b = 0; b < 8; b++) {
			if (crc & 0x8000)
				crc = (crc << 1) ^ 0x8005;
			else
				crc <<= 1;
		}
	}

	return crc;
}

static void icnl9922c_pack_tcs_hdr(u8 *tx, u8 addr, u16 cmd, u16 datlen)
{
	u16 crc;

	tx[0] = addr;
	put_unaligned_le16(cmd, &tx[1]);
	put_unaligned_le16(datlen, &tx[3]);
	crc = icnl9922c_crc16(tx, 5);
	put_unaligned_le16(crc, &tx[5]);
}

static int icnl9922c_tcs_read_2cs(struct icnl9922c_ts *ts, u16 cmd,
				  void *buf, u16 datlen)
{
	struct spi_transfer xfer_tx = {
		.tx_buf = ts->tx_buf,
		.len = ICNL9922C_TCS_TX_HDR_LEN,
	};
	struct spi_transfer xfer_rx = {
		.rx_buf = ts->rx_buf,
		.len = datlen + ICNL9922C_TCS_RX_TAIL_LEN,
	};
	struct spi_message msg;
	u16 echo_cmd, rx_crc, calc_crc;
	int ret;

	if (xfer_rx.len > sizeof(ts->rx_buf))
		return -EINVAL;

	icnl9922c_pack_tcs_hdr(ts->tx_buf, ICNL9922C_TCS_RD_ADDR, cmd, datlen);

	spi_message_init(&msg);
	spi_message_add_tail(&xfer_tx, &msg);
	ret = spi_sync(ts->spi, &msg);
	if (ret)
		return ret;

	udelay(100);

	spi_message_init(&msg);
	spi_message_add_tail(&xfer_rx, &msg);
	ret = spi_sync(ts->spi, &msg);
	if (ret)
		return ret;

	echo_cmd = get_unaligned_le16(&ts->rx_buf[xfer_rx.len - 4]);
	rx_crc = get_unaligned_le16(&ts->rx_buf[xfer_rx.len - 2]);
	calc_crc = icnl9922c_crc16(ts->rx_buf, xfer_rx.len - 2);
	if (echo_cmd != cmd || rx_crc != calc_crc)
		return -EIO;

	memcpy(buf, ts->rx_buf, datlen);
	return 0;
}

static int icnl9922c_tcs_read_1cs(struct icnl9922c_ts *ts, u16 cmd,
				  void *buf, u16 datlen)
{
	u16 xfer_len = max_t(u16, datlen, ICNL9922C_TCS_TX_HDR_LEN);
	struct spi_transfer xfer = {
		.tx_buf = ts->tx_buf,
		.rx_buf = ts->rx_buf,
		.len = xfer_len,
	};
	struct spi_message msg;
	u16 echo_cmd, rx_crc, calc_crc;
	int ret;

	if (xfer_len > sizeof(ts->tx_buf))
		return -EINVAL;

	memset(ts->tx_buf, 0, xfer_len);
	icnl9922c_pack_tcs_hdr(ts->tx_buf, ICNL9922C_TCS_RD_ADDR, cmd, datlen);

	spi_message_init(&msg);
	spi_message_add_tail(&xfer, &msg);
	ret = spi_sync(ts->spi, &msg);
	if (ret)
		return ret;

	echo_cmd = get_unaligned_le16(&ts->rx_buf[datlen - 4]);
	rx_crc = get_unaligned_le16(&ts->rx_buf[datlen - 2]);
	calc_crc = icnl9922c_crc16(ts->rx_buf, datlen - 2);
	if (echo_cmd != cmd || rx_crc != calc_crc)
		return -EIO;

	memcpy(buf, ts->rx_buf, datlen);
	return 0;
}

static irqreturn_t icnl9922c_irq_handler(int irq, void *dev_id)
{
	struct icnl9922c_ts *ts = dev_id;
	u8 info[ICNL9922C_TOUCHINFO_LEN];
	u8 num_msg, i;
	int ret;

	ret = icnl9922c_tcs_read_1cs(ts, ICNL9922C_CMD_GET_TOUCHINFO,
				     info, sizeof(info));
	if (ret) {
		/* Fallback to 2-CS read if 1-CS failed */
		ret = icnl9922c_tcs_read_2cs(ts, ICNL9922C_CMD_GET_TOUCHINFO,
					     info, sizeof(info));
		if (ret) {
			dev_dbg(&ts->spi->dev, "touchinfo read failed: %d\n", ret);
			return IRQ_HANDLED;
		}
	}

	num_msg = info[1];
	if (num_msg > ts->max_slots)
		return IRQ_HANDLED;

	for (i = 0; i < num_msg; i++) {
		const struct icnl9922c_touch_msg *m =
			(const struct icnl9922c_touch_msg *)&info[2 + i * sizeof(*m)];
		bool active = (m->event == ICNL9922C_EV_DOWN ||
			       m->event == ICNL9922C_EV_MOVE ||
			       m->event == ICNL9922C_EV_STAY);

		if (m->id >= ts->max_slots)
			continue;

		input_mt_slot(ts->input, m->id);
		input_mt_report_slot_state(ts->input, MT_TOOL_FINGER, active);
		if (active) {
			input_report_abs(ts->input, ABS_MT_POSITION_X,
					 get_unaligned_le16(&m->x));
			input_report_abs(ts->input, ABS_MT_POSITION_Y,
					 get_unaligned_le16(&m->y));
			input_report_abs(ts->input, ABS_MT_TOUCH_MAJOR,
					 m->pressure);
			input_report_abs(ts->input, ABS_MT_PRESSURE,
					 m->pressure);
		}
	}

	input_mt_sync_frame(ts->input);
	input_sync(ts->input);
	return IRQ_HANDLED;
}

static int icnl9922c_probe(struct spi_device *spi)
{
	struct device *dev = &spi->dev;
	struct icnl9922c_ts *ts;
	u8 fw_id_buf[4] = {};
	u8 fw_ver_buf[4] = {};
	u16 fw_id = 0, fw_ver = 0;
	int ret;

	ts = devm_kzalloc(dev, sizeof(*ts), GFP_KERNEL);
	if (!ts)
		return -ENOMEM;

	ts->spi = spi;
	spi_set_drvdata(spi, ts);

	spi->mode = SPI_MODE_0;
	spi->bits_per_word = 8;
	if (!spi->max_speed_hz || spi->max_speed_hz > 6000000)
		spi->max_speed_hz = 6000000;
	ret = spi_setup(spi);
	if (ret)
		return dev_err_probe(dev, ret, "spi_setup failed\n");

	ts->max_x = 1080;
	ts->max_y = 2400;
	ts->max_slots = ICNL9922C_MAX_SLOTS;
	of_property_read_u32(dev->of_node, "touch,x-res", &ts->max_x);
	of_property_read_u32(dev->of_node, "touch,y-res", &ts->max_y);
	of_property_read_u32(dev->of_node, "touch,max-touch-number", &ts->max_slots);
	if (ts->max_slots == 0 || ts->max_slots > ICNL9922C_MAX_SLOTS)
		ts->max_slots = ICNL9922C_MAX_SLOTS;

	ts->irq_gpio = devm_gpiod_get_optional(dev, "touch,irq", GPIOD_IN);
	if (IS_ERR(ts->irq_gpio))
		return dev_err_probe(dev, PTR_ERR(ts->irq_gpio), "irq gpio\n");
	if (!ts->irq_gpio) {
		ts->irq_gpio = devm_gpiod_get_optional(dev, "irq", GPIOD_IN);
		if (IS_ERR(ts->irq_gpio))
			return dev_err_probe(dev, PTR_ERR(ts->irq_gpio), "irq gpio\n");
	}

	ts->reset_gpio = devm_gpiod_get_optional(dev, "touch,reset", GPIOD_ASIS);
	if (IS_ERR(ts->reset_gpio))
		ts->reset_gpio = NULL;

	ret = icnl9922c_tcs_read_2cs(ts, ICNL9922C_CMD_FW_ID,
				     fw_id_buf, sizeof(fw_id_buf));
	if (!ret) {
		fw_id = get_unaligned_le16(fw_id_buf);
		if (!icnl9922c_tcs_read_2cs(ts, ICNL9922C_CMD_FW_VER,
					    fw_ver_buf, sizeof(fw_ver_buf)))
			fw_ver = get_unaligned_le16(fw_ver_buf);
		dev_info(dev, "ICNL9922C online: fw_id=0x%04x fw_ver=0x%04x (%ux%u, %u slots)\n",
			 fw_id, fw_ver, ts->max_x, ts->max_y, ts->max_slots);
	} else {
		dev_warn(dev, "ICNL9922C FW_ID read failed (%d, raw rx=%*ph) — chip may need SRAM firmware load\n",
			 ret, 9, ts->rx_buf);
	}

	ts->input = devm_input_allocate_device(dev);
	if (!ts->input)
		return -ENOMEM;

	ts->input->name = "Chipone ICNL9922C Touchscreen";
	ts->input->id.bustype = BUS_SPI;
	ts->input->dev.parent = dev;

	input_set_abs_params(ts->input, ABS_MT_POSITION_X, 0, ts->max_x - 1, 0, 0);
	input_set_abs_params(ts->input, ABS_MT_POSITION_Y, 0, ts->max_y - 1, 0, 0);
	input_set_abs_params(ts->input, ABS_MT_TOUCH_MAJOR, 0, 255, 0, 0);
	input_set_abs_params(ts->input, ABS_MT_PRESSURE, 0, 255, 0, 0);

	ret = input_mt_init_slots(ts->input, ts->max_slots,
				  INPUT_MT_DIRECT | INPUT_MT_DROP_UNUSED);
	if (ret)
		return ret;

	ret = input_register_device(ts->input);
	if (ret)
		return ret;

	ts->irq = spi->irq;
	if (ts->irq <= 0 && ts->irq_gpio)
		ts->irq = gpiod_to_irq(ts->irq_gpio);

	if (ts->irq > 0) {
		ret = devm_request_threaded_irq(dev, ts->irq, NULL,
						icnl9922c_irq_handler,
						IRQF_TRIGGER_FALLING | IRQF_ONESHOT,
						dev_name(dev), ts);
		if (ret)
			return dev_err_probe(dev, ret, "failed to request IRQ %d\n", ts->irq);
		dev_info(dev, "ICNL9922C IRQ %d active\n", ts->irq);
	} else {
		dev_warn(dev, "ICNL9922C: no valid IRQ configured\n");
	}

	return 0;
}

static const struct of_device_id icnl9922c_of_match[] = {
	{ .compatible = "chipone,icnl9922c" },
	{ .compatible = "touch,spi" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, icnl9922c_of_match);

static const struct spi_device_id icnl9922c_spi_id[] = {
	{ "icnl9922c", 0 },
	{ "touch", 0 },
	{ "spi", 0 },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(spi, icnl9922c_spi_id);

static struct spi_driver icnl9922c_driver = {
	.driver = {
		.name = "chipone-icnl9922c",
		.of_match_table = icnl9922c_of_match,
	},
	.probe = icnl9922c_probe,
	.id_table = icnl9922c_spi_id,
};
module_spi_driver(icnl9922c_driver);

MODULE_DESCRIPTION("Chipone ICNL9922C TDDI SPI Touchscreen Driver");
MODULE_LICENSE("GPL");
