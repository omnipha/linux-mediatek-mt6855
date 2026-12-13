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
#include <linux/firmware.h>
#include <linux/gpio/consumer.h>
#include <linux/input.h>
#include <linux/input/mt.h>
#include <linux/interrupt.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/spi/spi.h>
#include <linux/unaligned.h>

#define ICNL9922C_FW_NAME		"chipone_firmware.bin"

#define ICNL9922C_PROG_DEV_ADDR		0x60
#define ICNL9922C_PROG_CHUNK_SIZE	1024
#define ICNL9922C_REG_HWID		0x70000
#define ICNL9922C_REG_BOOT_MODE_WR	0x70010
#define ICNL9922C_REG_BOOT_MODE_RD	0x70011
#define ICNL9922C_BOOT_MODE_PROG	0x02
#define ICNL9922C_BOOT_MODE_SRAM	0x03
#define ICNL9922C_BOOT_MODE_CRC_ERR	0x05
#define ICNL9922C_HWID_9922C		0x99c220
#define ICNL9922C_BOOT_CRC_BASE		0x2bff0
#define ICNL9922_BOOT_CRC_BASE		0x1fff0
#define ICNL9922C_BOOT_MAGIC		0xcc33555a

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
	u8 tx_buf[ICNL9922C_PROG_CHUNK_SIZE + 32] ____cacheline_aligned;
	u8 rx_buf[ICNL9922C_PROG_CHUNK_SIZE + 32] ____cacheline_aligned;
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

static u32 icnl9922c_crc32(const u8 *data, size_t len)
{
	u32 crc = 0;
	size_t i;
	int b;

	for (i = 0; i < len; i++) {
		crc ^= (u32)data[i] << 24;
		for (b = 0; b < 8; b++) {
			if (crc & 0x80000000U)
				crc = (crc << 1) ^ 0x04c11db7U;
			else
				crc <<= 1;
		}
	}

	return crc;
}

static int icnl9922c_prog_write(struct icnl9922c_ts *ts, u32 addr,
				const void *data, size_t len)
{
	struct spi_transfer xfer = {
		.tx_buf = ts->tx_buf,
		.rx_buf = ts->rx_buf,
		.len = len + 18,
	};
	struct spi_message msg;
	u16 hdr_crc, dat_crc;

	if (len > ICNL9922C_PROG_CHUNK_SIZE)
		return -EINVAL;

	memset(ts->tx_buf, 0, xfer.len);
	ts->tx_buf[0] = ICNL9922C_PROG_DEV_ADDR;
	ts->tx_buf[1] = (addr >> 16) & 0xff;
	ts->tx_buf[2] = (addr >> 8) & 0xff;
	ts->tx_buf[3] = addr & 0xff;
	ts->tx_buf[4] = (len >> 16) & 0xff;
	ts->tx_buf[5] = (len >> 8) & 0xff;
	ts->tx_buf[6] = len & 0xff;
	hdr_crc = ~icnl9922c_crc16(ts->tx_buf, 7);
	put_unaligned_be16(hdr_crc, &ts->tx_buf[7]);
	/* bytes 9..12 are 4 dummy zeroes */
	memcpy(&ts->tx_buf[13], data, len);
	dat_crc = ~icnl9922c_crc16(data, len);
	put_unaligned_be16(dat_crc, &ts->tx_buf[13 + len]);
	/* bytes 15+len..17+len are 3 tail zeroes */

	spi_message_init(&msg);
	spi_message_add_tail(&xfer, &msg);
	{
		int ret = spi_sync(ts->spi, &msg);

		udelay(300);
		return ret;
	}
}

static int icnl9922c_prog_read(struct icnl9922c_ts *ts, u32 addr,
			       void *dst, size_t len)
{
	struct spi_transfer xfer = {
		.tx_buf = ts->tx_buf,
		.rx_buf = ts->rx_buf,
		.len = len + 18,
	};
	struct spi_message msg;
	u16 hdr_crc, rx_crc, calc_crc;
	int ret, attempt;

	if (len > ICNL9922C_PROG_CHUNK_SIZE)
		return -EINVAL;

	for (attempt = 0; attempt < 5; attempt++) {
		memset(ts->tx_buf, 0, xfer.len);
		ts->tx_buf[0] = ICNL9922C_PROG_DEV_ADDR | 0x01;
		ts->tx_buf[1] = (addr >> 16) & 0xff;
		ts->tx_buf[2] = (addr >> 8) & 0xff;
		ts->tx_buf[3] = addr & 0xff;
		ts->tx_buf[4] = (len >> 16) & 0xff;
		ts->tx_buf[5] = (len >> 8) & 0xff;
		ts->tx_buf[6] = len & 0xff;
		hdr_crc = ~icnl9922c_crc16(ts->tx_buf, 7);
		put_unaligned_be16(hdr_crc, &ts->tx_buf[7]);

		spi_message_init(&msg);
		spi_message_add_tail(&xfer, &msg);
		ret = spi_sync(ts->spi, &msg);
		udelay(300);
		if (ret)
			continue;

		rx_crc = get_unaligned_be16(&ts->rx_buf[13 + len]);
		calc_crc = ~icnl9922c_crc16(&ts->rx_buf[13], len);
		if (rx_crc == calc_crc) {
			memcpy(dst, &ts->rx_buf[13], len);
			return 0;
		}
		dev_dbg(&ts->spi->dev,
			"prog_read 0x%05x try %d crc mismatch: rx=0x%04x calc=0x%04x raw=%*ph\n",
			addr, attempt, rx_crc, calc_crc,
			(int)min_t(size_t, xfer.len, 24), ts->rx_buf);
		usleep_range(1000, 1500);
	}

	return ret ? ret : -EIO;
}

static int icnl9922c_prog_write_verify(struct icnl9922c_ts *ts, u32 addr,
				       const void *data, size_t len)
{
	u8 *rb;
	int attempt, ret;

	rb = kmalloc(len, GFP_KERNEL);
	if (!rb)
		return -ENOMEM;

	for (attempt = 0; attempt < 4; attempt++) {
		ret = icnl9922c_prog_write(ts, addr, data, len);
		if (ret)
			continue;
		ret = icnl9922c_prog_read(ts, addr, rb, len);
		if (!ret && !memcmp(rb, data, len)) {
			kfree(rb);
			return 0;
		}
		usleep_range(500, 1000);
	}

	kfree(rb);
	return ret ? ret : -EIO;
}

static int icnl9922c_enter_program_mode(struct icnl9922c_ts *ts)
{
	static const u8 magic[4] = { 0xcc, 0x33, 0x55, 0x5a };
	struct spi_transfer xfer = {
		.tx_buf = ts->tx_buf,
		.len = sizeof(magic),
	};
	struct spi_message msg;
	u8 mode = 0;
	int ret, attempt;

	for (attempt = 0; attempt < 3; attempt++) {
		memcpy(ts->tx_buf, magic, sizeof(magic));
		spi_message_init(&msg);
		spi_message_add_tail(&xfer, &msg);
		ret = spi_sync(ts->spi, &msg);
		if (ret)
			return ret;

		usleep_range(5000, 6000);

		ret = icnl9922c_prog_read(ts, ICNL9922C_REG_BOOT_MODE_RD, &mode, 1);
		if (!ret && (mode == ICNL9922C_BOOT_MODE_PROG ||
			     mode == ICNL9922C_BOOT_MODE_CRC_ERR)) {
			dev_info(&ts->spi->dev, "entered program mode (boot_mode=0x%02x)\n", mode);
			return 0;
		}
		dev_dbg(&ts->spi->dev, "program mode attempt %d: ret=%d mode=0x%02x\n",
			attempt, ret, mode);
	}

	return ret ? ret : -EIO;
}

static int icnl9922c_load_sram_firmware(struct icnl9922c_ts *ts)
{
	struct device *dev = &ts->spi->dev;
	const struct firmware *fw = NULL;
	u8 hwid_raw[4] = {};
	u32 hwid = 0, crc_base, fw_crc;
	__le32 magic_le, crc_le, size_le;
	u8 mode_sram = ICNL9922C_BOOT_MODE_SRAM;
	size_t off;
	int ret;

	ret = request_firmware(&fw, ICNL9922C_FW_NAME, dev);
	if (ret) {
		dev_err(dev, "request_firmware(%s) failed: %d\n", ICNL9922C_FW_NAME, ret);
		return ret;
	}

	ret = icnl9922c_enter_program_mode(ts);
	if (ret) {
		dev_err(dev, "failed to enter program mode: %d\n", ret);
		goto out_release;
	}

	if (!icnl9922c_prog_read(ts, ICNL9922C_REG_HWID, hwid_raw, 3)) {
		hwid = ((u32)hwid_raw[2] << 16) | ((u32)hwid_raw[1] << 8) | hwid_raw[0];
		dev_info(dev, "ICNL9922C program-mode HWID=0x%06x (raw=%*ph)\n",
			 hwid, 3, hwid_raw);
	}

	for (off = 0; off < fw->size; off += ICNL9922C_PROG_CHUNK_SIZE) {
		size_t chunk = min_t(size_t, ICNL9922C_PROG_CHUNK_SIZE, fw->size - off);

		ret = icnl9922c_prog_write_verify(ts, off, fw->data + off, chunk);
		if (ret) {
			dev_err(dev, "SRAM write/verify failed at 0x%zx: %d\n", off, ret);
			goto out_release;
		}
	}

	fw_crc = icnl9922c_crc32(fw->data, fw->size);
	crc_base = ((hwid & 0xfffff0U) == ICNL9922C_HWID_9922C || !hwid) ?
		   ICNL9922C_BOOT_CRC_BASE : ICNL9922_BOOT_CRC_BASE;

	magic_le = cpu_to_le32(ICNL9922C_BOOT_MAGIC);
	crc_le = cpu_to_le32(fw_crc);
	size_le = cpu_to_le32((u32)fw->size);

	ret = icnl9922c_prog_write_verify(ts, crc_base, &magic_le, 4);
	if (!ret)
		ret = icnl9922c_prog_write_verify(ts, crc_base + 8, &crc_le, 4);
	if (!ret)
		ret = icnl9922c_prog_write_verify(ts, crc_base + 12, &size_le, 4);
	if (ret) {
		dev_err(dev, "SRAM boot CRC write/verify failed: %d\n", ret);
		goto out_release;
	}

	ret = icnl9922c_prog_write(ts, ICNL9922C_REG_BOOT_MODE_WR, &mode_sram, 1);
	if (ret) {
		dev_err(dev, "failed to switch to SRAM boot mode: %d\n", ret);
		goto out_release;
	}

	msleep(40);
	dev_info(dev, "downloaded & verified %zu bytes to SRAM (crc32=0x%08x, base=0x%05x)\n",
		 fw->size, fw_crc, crc_base);

out_release:
	release_firmware(fw);
	return ret;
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
		.rx_buf = ts->rx_buf,
		.len = ICNL9922C_TCS_TX_HDR_LEN,
	};
	struct spi_transfer xfer_rx = {
		.tx_buf = ts->tx_buf,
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

	udelay(300);

	memset(ts->tx_buf, 0, xfer_rx.len);
	spi_message_init(&msg);
	spi_message_add_tail(&xfer_rx, &msg);
	ret = spi_sync(ts->spi, &msg);
	udelay(300);
	if (ret)
		return ret;

	echo_cmd = get_unaligned_le16(&ts->rx_buf[xfer_rx.len - 4]);
	rx_crc = get_unaligned_le16(&ts->rx_buf[xfer_rx.len - 2]);
	calc_crc = icnl9922c_crc16(ts->rx_buf, xfer_rx.len - 2);
	if (echo_cmd != cmd || rx_crc != calc_crc) {
		dev_dbg(&ts->spi->dev,
			"tcs_2cs cmd=0x%04x len=%u fail: echo=0x%04x crc=0x%04x/0x%04x rx=%*ph\n",
			cmd, datlen, echo_cmd, rx_crc, calc_crc,
			(int)min_t(u16, xfer_rx.len, 24), ts->rx_buf);
		return -EIO;
	}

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
	udelay(300);
	if (ret)
		return ret;

	echo_cmd = get_unaligned_le16(&ts->rx_buf[datlen - 4]);
	rx_crc = get_unaligned_le16(&ts->rx_buf[datlen - 2]);
	calc_crc = icnl9922c_crc16(ts->rx_buf, datlen - 2);
	if (echo_cmd != cmd || rx_crc != calc_crc) {
		dev_dbg(&ts->spi->dev,
			"tcs_1cs cmd=0x%04x len=%u fail: echo=0x%04x crc=0x%04x/0x%04x head=%*ph tail=%*ph\n",
			cmd, datlen, echo_cmd, rx_crc, calc_crc,
			16, ts->rx_buf, 16, &ts->rx_buf[datlen - 16]);
		return -EIO;
	}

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
	spi->max_speed_hz = 2000000;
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

	for (ret = -EIO; ;) {
		int try_i, dl_try;

		for (try_i = 0; try_i < 8; try_i++) {
			ret = icnl9922c_tcs_read_2cs(ts, ICNL9922C_CMD_FW_ID,
						     fw_id_buf, sizeof(fw_id_buf));
			if (!ret)
				break;
			usleep_range(3000, 4000);
		}
		if (!ret)
			break;

		/*
		 * On TDDI panels, a concurrent DRM modeset during early boot
		 * pulses the shared panel/touch reset GPIO and clears SRAM;
		 * retry the SRAM download if FW_ID does not come online.
		 */
		for (dl_try = 0; dl_try < 3 && ret; dl_try++) {
			dev_info(dev, "ICNL9922C not running yet (%d, raw rx=%*ph), loading SRAM firmware (try %d)\n",
				 ret, 9, ts->rx_buf, dl_try + 1);
			ret = icnl9922c_load_sram_firmware(ts);
			if (!ret) {
				for (try_i = 0; try_i < 25; try_i++) {
					ret = icnl9922c_tcs_read_2cs(ts, ICNL9922C_CMD_FW_ID,
								     fw_id_buf, sizeof(fw_id_buf));
					if (!ret)
						break;
					usleep_range(5000, 6000);
				}
			}
			if (ret && dl_try < 2)
				msleep(500);
		}
		break;
	}
	if (!ret) {
		int try_i;

		fw_id = get_unaligned_le16(fw_id_buf);
		for (try_i = 0; try_i < 8; try_i++) {
			if (!icnl9922c_tcs_read_2cs(ts, ICNL9922C_CMD_FW_VER,
						    fw_ver_buf, sizeof(fw_ver_buf))) {
				fw_ver = get_unaligned_le16(fw_ver_buf);
				break;
			}
			usleep_range(3000, 4000);
		}
		dev_info(dev, "ICNL9922C online: fw_id=0x%04x fw_ver=0x%04x (%ux%u, %u slots)\n",
			 fw_id, fw_ver, ts->max_x, ts->max_y, ts->max_slots);
	} else {
		dev_warn(dev, "ICNL9922C FW_ID read failed after SRAM load (%d, raw rx=%*ph)\n",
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
