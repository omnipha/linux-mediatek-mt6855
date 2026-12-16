// SPDX-License-Identifier: GPL-2.0-only
/*
 * Chipone ICNL9922C TDDI SPI touchscreen driver (TCS v3.x protocol)
 *
 * Protocol constants, CRC-16/IBM (poly 0x8005), TCS command IDs (0x4003 FW_ID,
 * 0x4005 FW_VER, 0x4103 single-CS touchinfo, 0x2217/0x2218 INT pin self-test),
 * and 7-byte touch message format verified against Cubot KingKong 11 (MT6855)
 * stock icnl9922c.ko and vendor_boot_a DTB (/soc/spi3@11013000/touch@0).
 *
 * Because ICNL9922C is a RAM-only TDDI whose SRAM firmware is wiped whenever
 * the partner DSI panel cuts power or pulses reset (e.g. DPMS Off -> On),
 * this driver registers as a drm_panel_follower to suspend IRQs before panel
 * unprepare and asynchronously reload the cached SRAM firmware after panel
 * prepare.
 */

#include <linux/atomic.h>
#include <linux/debugfs.h>
#include <linux/delay.h>
#include <linux/firmware.h>
#include <linux/gpio/consumer.h>
#include <linux/input.h>
#include <linux/input/mt.h>
#include <linux/interrupt.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/sched.h>
#include <linux/spi/spi.h>
#include <linux/unaligned.h>
#include <linux/workqueue.h>

#include <drm/drm_panel.h>

#define ICNL9922C_FW_NAME		"chipone_firmware.bin"
#define ICNL9922C_SPI_SPEED_HZ		6000000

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
#define ICNL9922C_TCS_WR_TAIL_LEN	2

#define ICNL9922C_CMD_FW_ID		0x4003
#define ICNL9922C_CMD_FW_VER		0x4005
#define ICNL9922C_CMD_GET_TOUCHINFO	0x4103
#define ICNL9922C_CMD_SET_INT_TEST	0x2217
#define ICNL9922C_CMD_SET_INT_PIN	0x2218

#define ICNL9922C_TOUCHINFO_LEN		117
#define ICNL9922C_MAX_SLOTS		10

#define ICNL9922C_EV_DOWN		1
#define ICNL9922C_EV_MOVE		2
#define ICNL9922C_EV_STAY		3
#define ICNL9922C_EV_UP			4

#define ICNL9922C_TCS_RETRIES		30
#define ICNL9922C_INT_TEST_MAX_PULSES	5000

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
	struct drm_panel_follower panel_follower;
	struct work_struct resume_work;
	struct mutex lock;
	struct dentry *debugfs_dir;
	const u8 *fw_data;
	size_t fw_size;
	u32 max_x;
	u32 max_y;
	u32 max_slots;
	u16 fw_id;
	u16 fw_ver;
	int irq;
	bool has_panel_follower;
	bool panel_ready;
	bool online;
	bool irq_enabled;
	atomic_t irq_count;
	atomic_t read_ok_count;
	atomic_t read_err_count;
	atomic_t fw_reload_count;
	atomic_t esd_recovery_count;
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

static void icnl9922c_irq_enable_locked(struct icnl9922c_ts *ts)
{
	if (ts->irq > 0 && !ts->irq_enabled) {
		enable_irq(ts->irq);
		ts->irq_enabled = true;
	}
}

static void icnl9922c_irq_disable_locked(struct icnl9922c_ts *ts)
{
	if (ts->irq > 0 && ts->irq_enabled) {
		disable_irq(ts->irq);
		ts->irq_enabled = false;
	}
}

static void icnl9922c_release_all_touches(struct icnl9922c_ts *ts)
{
	u32 i;

	if (!ts->input)
		return;

	for (i = 0; i < ts->max_slots; i++) {
		input_mt_slot(ts->input, i);
		input_mt_report_slot_state(ts->input, MT_TOOL_FINGER, false);
	}
	input_mt_sync_frame(ts->input);
	input_sync(ts->input);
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
	int attempt, ret = -EIO;

	if (len > ICNL9922C_PROG_CHUNK_SIZE)
		return -EINVAL;

	for (attempt = 0; attempt < 12; attempt++) {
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
		/* bytes 15+len..17+len are 3 tail zeroes (ROM clocks out ACK 0x0a) */

		spi_message_init(&msg);
		spi_message_add_tail(&xfer, &msg);
		ret = spi_sync(ts->spi, &msg);
		udelay(200);
		if (ret)
			continue;

		/*
		 * ROM bootloader clocks 0x0a in tail byte [16 + len] (e.g.
		 * 0a 0a for SRAM writes, 0a aa for BOOT_MODE_WR=0x03) when
		 * the write is accepted, and 0x00/0xe0 when dropped during a
		 * TDDI 60 Hz scan busy window.
		 */
		if (ts->rx_buf[16 + len] == 0x0a)
			return 0;

		dev_dbg(&ts->spi->dev,
			"prog_write 0x%05x len=%zu try %d NACK tail=%*ph\n",
			addr, len, attempt, 3, &ts->rx_buf[15 + len]);
		ret = -EIO;
		usleep_range(1000, 1500);
	}

	return ret;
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
	int ret = -EIO, attempt;

	if (len > ICNL9922C_PROG_CHUNK_SIZE)
		return -EINVAL;

	for (attempt = 0; attempt < 12; attempt++) {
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
		udelay(200);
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
	int attempt, ret = -EIO;

	rb = kmalloc(len, GFP_KERNEL);
	if (!rb)
		return -ENOMEM;

	for (attempt = 0; attempt < 12; attempt++) {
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
	int ret = -EIO, attempt;

	for (attempt = 0; attempt < 4; attempt++) {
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
	udelay(100);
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

static int icnl9922c_tcs_read_2cs_retry(struct icnl9922c_ts *ts, u16 cmd,
					void *buf, u16 datlen, int max_tries,
					bool abort_on_rom)
{
	int i, ret = -EIO;

	for (i = 0; i < max_tries; i++) {
		ret = icnl9922c_tcs_read_2cs(ts, cmd, buf, datlen);
		if (!ret)
			return 0;
		/*
		 * ROM bootloader answers 0x55 0x55 on SPI MISO; stop waiting
		 * immediately so SRAM firmware upload can proceed without delay.
		 */
		if (abort_on_rom && ts->rx_buf[0] == 0x55 && ts->rx_buf[1] == 0x55)
			return -EIO;
		usleep_range(1500, 2000);
	}

	return ret;
}

static int icnl9922c_tcs_write_2cs(struct icnl9922c_ts *ts, u16 cmd,
				   const void *data, u16 datlen)
{
	u16 tx_len = ICNL9922C_TCS_TX_HDR_LEN + datlen + ICNL9922C_TCS_WR_TAIL_LEN;
	struct spi_transfer xfer_tx = {
		.tx_buf = ts->tx_buf,
		.len = tx_len,
	};
	struct spi_transfer xfer_rx = {
		.rx_buf = ts->rx_buf,
		.len = ICNL9922C_TCS_RX_TAIL_LEN,
	};
	struct spi_message msg;
	u16 dat_crc, echo_cmd, rx_crc, calc_crc;
	int ret;

	if (tx_len > sizeof(ts->tx_buf))
		return -EINVAL;

	icnl9922c_pack_tcs_hdr(ts->tx_buf, ICNL9922C_TCS_WR_ADDR, cmd, datlen);
	memcpy(&ts->tx_buf[ICNL9922C_TCS_TX_HDR_LEN], data, datlen);
	dat_crc = icnl9922c_crc16(data, datlen);
	put_unaligned_le16(dat_crc, &ts->tx_buf[ICNL9922C_TCS_TX_HDR_LEN + datlen]);

	spi_message_init(&msg);
	spi_message_add_tail(&xfer_tx, &msg);
	ret = spi_sync(ts->spi, &msg);
	if (ret)
		return ret;

	udelay(100);

	spi_message_init(&msg);
	spi_message_add_tail(&xfer_rx, &msg);
	ret = spi_sync(ts->spi, &msg);
	udelay(100);
	if (ret)
		return ret;

	echo_cmd = get_unaligned_le16(&ts->rx_buf[1]);
	rx_crc = get_unaligned_le16(&ts->rx_buf[3]);
	calc_crc = icnl9922c_crc16(ts->rx_buf, 3);
	if (echo_cmd != cmd || rx_crc != calc_crc)
		return -EIO;

	return 0;
}

static int icnl9922c_tcs_write_2cs_retry(struct icnl9922c_ts *ts, u16 cmd,
					 const void *data, u16 datlen,
					 int max_tries)
{
	int i, ret = -EIO;

	for (i = 0; i < max_tries; i++) {
		ret = icnl9922c_tcs_write_2cs(ts, cmd, data, datlen);
		if (!ret)
			return 0;
		usleep_range(1500, 2000);
	}

	return ret;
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
	/*
	 * In 1-CS mode the firmware streams its pre-staged touchinfo frame
	 * whose echoed command word carries the last 2-CS command processed
	 * by the firmware (e.g. 0x4003 FW_ID, 0x4005 FW_VER, 0x2217/0x2218
	 * INT self-test) rather than 0x4103. Match stock cts_tcs_spi_read_1_cs()
	 * by validating CRC-16 while rejecting all-zero, 0x7f busy, and 0xff
	 * floating bus patterns.
	 */
	if (rx_crc != calc_crc || echo_cmd == 0x0000 ||
	    echo_cmd == 0x5555 || echo_cmd == 0x7f7f || echo_cmd == 0xffff) {
		dev_dbg(&ts->spi->dev,
			"tcs_1cs cmd=0x%04x len=%u fail: echo=0x%04x crc=0x%04x/0x%04x head=%*ph tail=%*ph\n",
			cmd, datlen, echo_cmd, rx_crc, calc_crc,
			16, ts->rx_buf, 16, &ts->rx_buf[datlen - 16]);
		return -EIO;
	}

	memcpy(buf, ts->rx_buf, datlen);
	return 0;
}

static int icnl9922c_load_sram_firmware_locked(struct icnl9922c_ts *ts)
{
	struct device *dev = &ts->spi->dev;
	u8 hwid_raw[4] = {};
	u32 hwid = 0, crc_base, fw_crc;
	__le32 magic_le, crc_le, size_le;
	u8 mode_sram = ICNL9922C_BOOT_MODE_SRAM;
	size_t off;
	int ret, attempt;

	if (!ts->fw_data || !ts->fw_size)
		return -ENOENT;

	ret = icnl9922c_enter_program_mode(ts);
	if (ret) {
		dev_err(dev, "failed to enter program mode: %d\n", ret);
		return ret;
	}

	if (!icnl9922c_prog_read(ts, ICNL9922C_REG_HWID, hwid_raw, 3)) {
		hwid = ((u32)hwid_raw[2] << 16) | ((u32)hwid_raw[1] << 8) | hwid_raw[0];
		dev_info(dev, "ICNL9922C program-mode HWID=0x%06x (raw=%*ph)\n",
			 hwid, 3, hwid_raw);
	}

	for (off = 0; off < ts->fw_size; off += ICNL9922C_PROG_CHUNK_SIZE) {
		size_t chunk = min_t(size_t, ICNL9922C_PROG_CHUNK_SIZE, ts->fw_size - off);

		ret = icnl9922c_prog_write_verify(ts, off, ts->fw_data + off, chunk);
		if (ret) {
			dev_err(dev, "SRAM write/verify failed at 0x%zx: %d\n", off, ret);
			return ret;
		}
	}

	fw_crc = icnl9922c_crc32(ts->fw_data, ts->fw_size);
	crc_base = ((hwid & 0xfffff0U) == ICNL9922C_HWID_9922C || !hwid) ?
		   ICNL9922C_BOOT_CRC_BASE : ICNL9922_BOOT_CRC_BASE;

	magic_le = cpu_to_le32(ICNL9922C_BOOT_MAGIC);
	crc_le = cpu_to_le32(fw_crc);
	size_le = cpu_to_le32((u32)ts->fw_size);

	ret = icnl9922c_prog_write_verify(ts, crc_base, &magic_le, 4);
	if (!ret)
		ret = icnl9922c_prog_write_verify(ts, crc_base + 8, &crc_le, 4);
	if (!ret)
		ret = icnl9922c_prog_write_verify(ts, crc_base + 12, &size_le, 4);
	if (ret) {
		dev_err(dev, "SRAM boot CRC write/verify failed: %d\n", ret);
		return ret;
	}

	for (attempt = 0; attempt < 10; attempt++) {
		u8 mode = 0;
		int rd_ret;

		ret = icnl9922c_prog_write(ts, ICNL9922C_REG_BOOT_MODE_WR,
					   &mode_sram, 1);
		if (ret) {
			usleep_range(1500, 2000);
			continue;
		}

		usleep_range(3000, 4000);
		rd_ret = icnl9922c_prog_read(ts, ICNL9922C_REG_BOOT_MODE_RD,
					     &mode, 1);
		if (rd_ret || mode == ICNL9922C_BOOT_MODE_SRAM) {
			ret = 0;
			break;
		}
		if (mode == ICNL9922C_BOOT_MODE_CRC_ERR) {
			dev_err(dev, "SRAM CRC check failed in ROM (boot_mode=0x%02x)\n",
				mode);
			return -EIO;
		}
		dev_dbg(dev, "BOOT_MODE_WR attempt %d left boot_mode=0x%02x, retrying\n",
			attempt + 1, mode);
		ret = -EIO;
		usleep_range(2000, 3000);
	}
	if (ret) {
		dev_err(dev, "failed to switch to SRAM boot mode: %d\n", ret);
		return ret;
	}

	msleep(50);
	atomic_inc(&ts->fw_reload_count);
	dev_info(dev, "downloaded & verified %zu bytes to SRAM (crc32=0x%08x, base=0x%05x)\n",
		 ts->fw_size, fw_crc, crc_base);

	return 0;
}

static int icnl9922c_bringup_locked(struct icnl9922c_ts *ts, bool force_reload)
{
	struct device *dev = &ts->spi->dev;
	u8 fw_id_buf[4] = {};
	u8 fw_ver_buf[4] = {};
	u8 last_rx[9] = {};
	int dl_try, ret = -EIO;

	if (!force_reload) {
		ret = icnl9922c_tcs_read_2cs_retry(ts, ICNL9922C_CMD_FW_ID,
						   fw_id_buf, sizeof(fw_id_buf),
						   ICNL9922C_TCS_RETRIES, true);
		memcpy(last_rx, ts->rx_buf, sizeof(last_rx));
	}

	for (dl_try = 0; dl_try < 3 && ret; dl_try++) {
		if (ts->has_panel_follower && !READ_ONCE(ts->panel_ready))
			return -ECANCELED;

		dev_info(dev, "ICNL9922C loading SRAM firmware (try %d, raw rx=%*ph)\n",
			 dl_try + 1, 9, last_rx);
		ret = icnl9922c_load_sram_firmware_locked(ts);
		if (!ret) {
			ret = icnl9922c_tcs_read_2cs_retry(ts, ICNL9922C_CMD_FW_ID,
							   fw_id_buf, sizeof(fw_id_buf),
							   ICNL9922C_TCS_RETRIES, false);
			memcpy(last_rx, ts->rx_buf, sizeof(last_rx));
			if (ret) {
				u8 mode = 0;

				if (!icnl9922c_prog_read(ts, ICNL9922C_REG_BOOT_MODE_RD,
							 &mode, 1))
					dev_warn(dev, "post-SRAM FW_ID failed (boot_mode=0x%02x)\n",
						 mode);
			}
		}
		if (ret && dl_try < 2)
			msleep(100);
	}

	if (ret) {
		ts->online = false;
		dev_err(dev, "ICNL9922C FW_ID read failed after SRAM load (%d, raw rx=%*ph)\n",
			ret, 9, last_rx);
		return ret;
	}

	ts->fw_id = get_unaligned_le16(fw_id_buf);
	ts->fw_ver = 0;
	if (!icnl9922c_tcs_read_2cs_retry(ts, ICNL9922C_CMD_FW_VER,
					  fw_ver_buf, sizeof(fw_ver_buf),
					  ICNL9922C_TCS_RETRIES, false))
		ts->fw_ver = get_unaligned_le16(fw_ver_buf);

	ts->online = true;
	icnl9922c_irq_enable_locked(ts);
	dev_info(dev, "ICNL9922C online: fw_id=0x%04x fw_ver=0x%04x (%ux%u, %u slots, irq=%d)\n",
		 ts->fw_id, ts->fw_ver, ts->max_x, ts->max_y, ts->max_slots, ts->irq);
	return 0;
}

static void icnl9922c_resume_work_fn(struct work_struct *work)
{
	struct icnl9922c_ts *ts = container_of(work, struct icnl9922c_ts, resume_work);

	if (ts->has_panel_follower && !READ_ONCE(ts->panel_ready))
		return;

	mutex_lock(&ts->lock);
	if (!ts->has_panel_follower || READ_ONCE(ts->panel_ready))
		icnl9922c_bringup_locked(ts, false);
	mutex_unlock(&ts->lock);
}

static irqreturn_t icnl9922c_irq_handler(int irq, void *dev_id)
{
	struct icnl9922c_ts *ts = dev_id;
	u8 info[ICNL9922C_TOUCHINFO_LEN];
	u8 num_msg, i;
	int attempt, ret = -EIO;
	bool rom_detected = false;

	mutex_lock(&ts->lock);
	if (!ts->online) {
		mutex_unlock(&ts->lock);
		return IRQ_HANDLED;
	}

	atomic_inc(&ts->irq_count);

	for (attempt = 0; attempt < 5; attempt++) {
		ret = icnl9922c_tcs_read_1cs(ts, ICNL9922C_CMD_GET_TOUCHINFO,
					     info, sizeof(info));
		if (!ret)
			break;
		if (ts->rx_buf[0] == 0x55 && ts->rx_buf[1] == 0x55) {
			rom_detected = true;
			break;
		}
		usleep_range(300, 500);
	}

	if (ret && !rom_detected) {
		/* Fallback to 2-CS read (112 B payload + 5 B tail = 117 B) */
		ret = icnl9922c_tcs_read_2cs(ts, ICNL9922C_CMD_GET_TOUCHINFO,
					     info,
					     ICNL9922C_TOUCHINFO_LEN -
					     ICNL9922C_TCS_RX_TAIL_LEN);
		if (ret && ts->rx_buf[0] == 0x55 && ts->rx_buf[1] == 0x55)
			rom_detected = true;
	}

	if (ret) {
		atomic_inc(&ts->read_err_count);
		if (rom_detected) {
			atomic_inc(&ts->esd_recovery_count);
			ts->online = false;
			dev_warn(&ts->spi->dev,
				 "ICNL9922C dropped to ROM bootloader; scheduling SRAM reload\n");
			schedule_work(&ts->resume_work);
		} else {
			dev_dbg(&ts->spi->dev, "touchinfo read failed: %d\n", ret);
		}
		mutex_unlock(&ts->lock);
		return IRQ_HANDLED;
	}

	atomic_inc(&ts->read_ok_count);
	mutex_unlock(&ts->lock);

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

static int icnl9922c_panel_prepared(struct drm_panel_follower *follower)
{
	struct icnl9922c_ts *ts = container_of(follower, struct icnl9922c_ts,
					       panel_follower);

	WRITE_ONCE(ts->panel_ready, true);
	schedule_work(&ts->resume_work);
	return 0;
}

static int icnl9922c_panel_unpreparing(struct drm_panel_follower *follower)
{
	struct icnl9922c_ts *ts = container_of(follower, struct icnl9922c_ts,
					       panel_follower);

	WRITE_ONCE(ts->panel_ready, false);
	cancel_work_sync(&ts->resume_work);

	mutex_lock(&ts->lock);
	ts->online = false;
	icnl9922c_irq_disable_locked(ts);
	icnl9922c_release_all_touches(ts);
	mutex_unlock(&ts->lock);

	return 0;
}

static const struct drm_panel_follower_funcs icnl9922c_panel_follower_funcs = {
	.panel_prepared = icnl9922c_panel_prepared,
	.panel_unpreparing = icnl9922c_panel_unpreparing,
};

static ssize_t icnl9922c_status_read(struct file *file, char __user *ubuf,
				     size_t len, loff_t *ppos)
{
	struct icnl9922c_ts *ts = file->private_data;
	char buf[384];
	int n;

	n = scnprintf(buf, sizeof(buf),
		      "online=%d panel_follower=%d panel_ready=%d irq=%d irq_enabled=%d\n"
		      "fw_id=0x%04x fw_ver=0x%04x spi_hz=%u\n"
		      "irq_count=%d read_ok=%d read_err=%d fw_reloads=%d esd_recoveries=%d\n",
		      ts->online, ts->has_panel_follower,
		      READ_ONCE(ts->panel_ready), ts->irq, ts->irq_enabled,
		      ts->fw_id, ts->fw_ver, ts->spi->max_speed_hz,
		      atomic_read(&ts->irq_count),
		      atomic_read(&ts->read_ok_count),
		      atomic_read(&ts->read_err_count),
		      atomic_read(&ts->fw_reload_count),
		      atomic_read(&ts->esd_recovery_count));
	return simple_read_from_buffer(ubuf, len, ppos, buf, n);
}

static const struct file_operations icnl9922c_status_fops = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = icnl9922c_status_read,
	.llseek = default_llseek,
};

static ssize_t icnl9922c_int_pin_test_write(struct file *file,
					    const char __user *ubuf,
					    size_t len, loff_t *ppos)
{
	struct icnl9922c_ts *ts = file->private_data;
	u32 pulses = 0, i, ok_pulses = 0, missed = 0;
	u8 one = 1, zero = 0;
	int ret, wait_i;

	ret = kstrtou32_from_user(ubuf, len, 0, &pulses);
	if (ret)
		return ret;
	if (pulses == 0 || pulses > ICNL9922C_INT_TEST_MAX_PULSES)
		return -EINVAL;

	mutex_lock(&ts->lock);
	if (!ts->online || !ts->irq_enabled) {
		mutex_unlock(&ts->lock);
		return -ENODEV;
	}
	ret = icnl9922c_tcs_write_2cs_retry(ts, ICNL9922C_CMD_SET_INT_TEST,
					    &one, 1, ICNL9922C_TCS_RETRIES);
	mutex_unlock(&ts->lock);
	if (ret)
		return ret;

	for (i = 0; i < pulses; i++) {
		int before;

		if (ts->has_panel_follower && !READ_ONCE(ts->panel_ready)) {
			ret = -ECANCELED;
			break;
		}

		before = atomic_read(&ts->irq_count);

		mutex_lock(&ts->lock);
		if (!ts->online) {
			mutex_unlock(&ts->lock);
			ret = -ENODEV;
			break;
		}
		ret = icnl9922c_tcs_write_2cs_retry(ts, ICNL9922C_CMD_SET_INT_PIN,
						    &zero, 1, ICNL9922C_TCS_RETRIES);
		mutex_unlock(&ts->lock);
		if (ret)
			break;

		for (wait_i = 0; wait_i < 80; wait_i++) {
			if (atomic_read(&ts->irq_count) != before)
				break;
			usleep_range(200, 300);
		}
		if (atomic_read(&ts->irq_count) != before)
			ok_pulses++;
		else
			missed++;

		mutex_lock(&ts->lock);
		if (!ts->online) {
			mutex_unlock(&ts->lock);
			ret = -ENODEV;
			break;
		}
		ret = icnl9922c_tcs_write_2cs_retry(ts, ICNL9922C_CMD_SET_INT_PIN,
						    &one, 1, ICNL9922C_TCS_RETRIES);
		mutex_unlock(&ts->lock);
		if (ret)
			break;

		usleep_range(100, 150);
		cond_resched();
	}

	mutex_lock(&ts->lock);
	if (ts->online) {
		icnl9922c_tcs_write_2cs_retry(ts, ICNL9922C_CMD_SET_INT_PIN,
					      &one, 1, ICNL9922C_TCS_RETRIES);
		icnl9922c_tcs_write_2cs_retry(ts, ICNL9922C_CMD_SET_INT_TEST,
					      &zero, 1, ICNL9922C_TCS_RETRIES);
	}
	mutex_unlock(&ts->lock);

	dev_info(&ts->spi->dev,
		 "INT pin hardware test: requested=%u irq_fired=%u missed=%u read_ok=%d read_err=%d ret=%d\n",
		 pulses, ok_pulses, missed,
		 atomic_read(&ts->read_ok_count),
		 atomic_read(&ts->read_err_count), ret);

	return ret ? ret : len;
}

static const struct file_operations icnl9922c_int_pin_test_fops = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.write = icnl9922c_int_pin_test_write,
	.llseek = noop_llseek,
};

static void icnl9922c_debugfs_remove(void *data)
{
	debugfs_remove_recursive(data);
}

static void icnl9922c_cancel_work_action(void *data)
{
	struct icnl9922c_ts *ts = data;

	cancel_work_sync(&ts->resume_work);
}

static int icnl9922c_register_panel_follower(struct icnl9922c_ts *ts)
{
	struct device *dev = &ts->spi->dev;
	struct device_node *panel_np;
	struct drm_panel *panel;
	int ret;

	ts->panel_follower.funcs = &icnl9922c_panel_follower_funcs;

	if (drm_is_panel_follower(dev)) {
		ts->has_panel_follower = true;
		ret = devm_drm_panel_add_follower(dev, &ts->panel_follower);
		if (ret) {
			ts->has_panel_follower = false;
			return ret;
		}
		dev_info(dev, "registered as DRM panel follower via DT panel phandle\n");
		return 0;
	}

	/*
	 * Stock vendor_boot_a + dtbo_a FDTs omit the "panel" phandle on
	 * /soc/spi3@11013000/touch@0 and of_overlay_fdt_apply() skips adding
	 * new "phandle" properties to pre-existing nodes. Locate the partner
	 * ICNL9922C TDDI DSI panel node directly so DPMS Off -> On still
	 * reloads the volatile touch SRAM firmware.
	 */
	panel_np = of_find_compatible_node(NULL, NULL, "hf,icnl9922c,dphy,vdo");
	if (!panel_np)
		return 0;

	panel = of_drm_find_panel(panel_np);
	of_node_put(panel_np);
	if (IS_ERR(panel)) {
		ret = PTR_ERR(panel);
		return ret == -ENODEV ? 0 : ret;
	}

	ts->has_panel_follower = true;
	ret = devm_drm_panel_add_follower_by_panel(dev, panel, &ts->panel_follower);
	drm_panel_put(panel);
	if (ret) {
		ts->has_panel_follower = false;
		return ret;
	}

	dev_info(dev, "registered as DRM panel follower via partner ICNL9922C panel\n");
	return 0;
}

static int icnl9922c_probe(struct spi_device *spi)
{
	struct device *dev = &spi->dev;
	const struct firmware *fw;
	struct icnl9922c_ts *ts;
	int ret;

	ts = devm_kzalloc(dev, sizeof(*ts), GFP_KERNEL);
	if (!ts)
		return -ENOMEM;

	ts->spi = spi;
	mutex_init(&ts->lock);
	INIT_WORK(&ts->resume_work, icnl9922c_resume_work_fn);
	spi_set_drvdata(spi, ts);

	spi->mode = SPI_MODE_0;
	spi->bits_per_word = 8;
	spi->max_speed_hz = min_t(u32, spi->max_speed_hz ? spi->max_speed_hz : ICNL9922C_SPI_SPEED_HZ,
				  ICNL9922C_SPI_SPEED_HZ);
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

	ts->reset_gpio = devm_gpiod_get_optional(dev, "touch,reset", GPIOD_OUT_HIGH);
	if (IS_ERR(ts->reset_gpio))
		ts->reset_gpio = NULL;

	ret = request_firmware(&fw, ICNL9922C_FW_NAME, dev);
	if (ret)
		return dev_err_probe(dev, ret, "request_firmware(%s) failed\n",
				     ICNL9922C_FW_NAME);

	ts->fw_data = devm_kmemdup(dev, fw->data, fw->size, GFP_KERNEL);
	ts->fw_size = fw->size;
	release_firmware(fw);
	if (!ts->fw_data)
		return -ENOMEM;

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

	ret = devm_add_action_or_reset(dev, icnl9922c_cancel_work_action, ts);
	if (ret)
		return ret;

	ts->irq = spi->irq;
	if (ts->irq <= 0 && ts->irq_gpio)
		ts->irq = gpiod_to_irq(ts->irq_gpio);

	if (ts->irq > 0) {
		ret = devm_request_threaded_irq(dev, ts->irq, NULL,
						icnl9922c_irq_handler,
						IRQF_TRIGGER_FALLING | IRQF_ONESHOT |
						IRQF_NO_AUTOEN,
						dev_name(dev), ts);
		if (ret)
			return dev_err_probe(dev, ret, "failed to request IRQ %d\n", ts->irq);
	} else {
		dev_warn(dev, "ICNL9922C: no valid IRQ configured\n");
	}

	ret = icnl9922c_register_panel_follower(ts);
	if (ret)
		return dev_err_probe(dev, ret, "failed to register DRM panel follower\n");

	if (ts->has_panel_follower) {
		flush_work(&ts->resume_work);
	} else {
		mutex_lock(&ts->lock);
		ret = icnl9922c_bringup_locked(ts, false);
		mutex_unlock(&ts->lock);
		if (ret)
			return ret;
	}

	ts->debugfs_dir = debugfs_create_dir("icnl9922c_ts", NULL);
	if (!IS_ERR_OR_NULL(ts->debugfs_dir)) {
		debugfs_create_file("status", 0444, ts->debugfs_dir, ts,
				    &icnl9922c_status_fops);
		debugfs_create_file("int_pin_test", 0200, ts->debugfs_dir, ts,
				    &icnl9922c_int_pin_test_fops);
		devm_add_action_or_reset(dev, icnl9922c_debugfs_remove,
					 ts->debugfs_dir);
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
