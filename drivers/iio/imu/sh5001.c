// SPDX-License-Identifier: GPL-2.0
/*
 * Senodia SH5001 6-axis IMU (3-axis accelerometer + 3-axis gyroscope)
 * polled-mode IIO SPI driver.
 *
 * Register map and bank-select protocol (reg 0x7F: bank 0 for 0x00..0x7F,
 * bank 1 for 0x80..0xFF; WHO_AM_I reg 0x1F = 0xA1) verified on silicon
 * (Cubot KingKong 11, MediaTek MT6855 spi2.0).
 *
 * Operates without a hardware IRQ line via direct sysfs reads and IIO
 * triggered buffer sampling (e.g. iio-trig-hrtimer).
 */

#include <linux/bitfield.h>
#include <linux/bits.h>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/iio/buffer.h>
#include <linux/iio/iio.h>
#include <linux/iio/trigger_consumer.h>
#include <linux/iio/triggered_buffer.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/spi/spi.h>
#include <linux/unaligned.h>

#define SH5001_REG_ACC_XL		0x00
#define SH5001_REG_GYRO_XL		0x06
#define SH5001_REG_WHO_AM_I		0x1f
#define SH5001_WHO_AM_I_VAL		0xa1

#define SH5001_REG_ACC_CONF0		0x20
#define SH5001_REG_ACC_CONF1		0x21
#define SH5001_REG_ACC_CONF2		0x22
#define SH5001_REG_GYRO_CONF0		0x23
#define SH5001_REG_GYRO_CONF1		0x24
#define SH5001_REG_GYRO_CONF2		0x25
#define SH5001_REG_PWR_CTRL		0x28
#define SH5001_REG_RESET_CTRL		0x2b
#define SH5001_REG_SOFT_RESET_CTRL	0x30
#define SH5001_REG_BANK_SEL		0x7f

/* Bank 1 registers (bit 7 indicates bank 1; stripped on wire) */
#define SH5001_REG_TRIM_CD		0xcd
#define SH5001_REG_TRIM_CE		0xce
#define SH5001_REG_TRIM_CF		0xcf
#define SH5001_REG_RST_D1		0xd1
#define SH5001_REG_RST_D2		0xd2
#define SH5001_REG_RST_D5		0xd5
#define SH5001_REG_PWR_DA		0xda
#define SH5001_REG_RST_DE		0xde

#define SH5001_SPI_READ_BIT		BIT(7)
#define SH5001_SPI_ADDR_MASK		GENMASK(6, 0)

#define SH5001_ACC_RANGE_MASK		GENMASK(5, 4)
#define SH5001_ACC_ODR_125HZ		0x01
#define SH5001_GYRO_RANGE_MASK		GENMASK(6, 4)
#define SH5001_GYRO_ODR_125HZ		0x01

#define SH5001_MAX_BURST_LEN		12
#define SH5001_MAX_READ_ATTEMPTS	5

enum sh5001_scan_idx {
	SH5001_SCAN_ACCEL_X,
	SH5001_SCAN_ACCEL_Y,
	SH5001_SCAN_ACCEL_Z,
	SH5001_SCAN_GYRO_X,
	SH5001_SCAN_GYRO_Y,
	SH5001_SCAN_GYRO_Z,
	SH5001_SCAN_TIMESTAMP,
};

struct sh5001_scale_entry {
	u8 reg_val;
	int val;
	int val2;
};

/* Accelerometer full-scale ranges (m/s^2 per LSB): +/-2g, 4g, 8g, 16g */
static const struct sh5001_scale_entry sh5001_accel_scales[] = {
	{ .reg_val = 0x0, .val = 0, .val2 = 598550 },  /* 9.80665 / 16384 */
	{ .reg_val = 0x1, .val = 0, .val2 = 1197101 }, /* 9.80665 / 8192 */
	{ .reg_val = 0x2, .val = 0, .val2 = 2394202 }, /* 9.80665 / 4096 */
	{ .reg_val = 0x3, .val = 0, .val2 = 4788403 }, /* 9.80665 / 2048 */
};

static const int sh5001_accel_scale_avail[] = {
	0, 598550,
	0, 1197101,
	0, 2394202,
	0, 4788403,
};

/* Gyroscope full-scale ranges (rad/s per LSB): +/-125, 250, 500, 1000, 2000 dps */
static const struct sh5001_scale_entry sh5001_gyro_scales[] = {
	{ .reg_val = 0x2, .val = 0, .val2 = 66579 },   /* 125 dps */
	{ .reg_val = 0x3, .val = 0, .val2 = 133158 },  /* 250 dps */
	{ .reg_val = 0x4, .val = 0, .val2 = 266316 },  /* 500 dps */
	{ .reg_val = 0x5, .val = 0, .val2 = 532632 },  /* 1000 dps */
	{ .reg_val = 0x6, .val = 0, .val2 = 1065264 }, /* 2000 dps */
};

static const int sh5001_gyro_scale_avail[] = {
	0, 66579,
	0, 133158,
	0, 266316,
	0, 532632,
	0, 1065264,
};

#define SH5001_CHANNEL(_type, _axis, _addr, _scan_idx) {		\
	.type = _type,							\
	.modified = 1,							\
	.channel2 = IIO_MOD_##_axis,					\
	.address = _addr,						\
	.info_mask_separate = BIT(IIO_CHAN_INFO_RAW),			\
	.info_mask_shared_by_type = BIT(IIO_CHAN_INFO_SCALE),		\
	.info_mask_shared_by_type_available = BIT(IIO_CHAN_INFO_SCALE),	\
	.ext_info = sh5001_ext_info,					\
	.scan_index = _scan_idx,					\
	.scan_type = {							\
		.sign = 's',						\
		.realbits = 16,						\
		.storagebits = 16,					\
		.endianness = IIO_CPU,					\
	},								\
}

struct sh5001_data {
	struct spi_device *spi;
	struct mutex lock;
	struct iio_mount_matrix orientation;
	int cur_bank;
	unsigned int accel_scale_idx;
	unsigned int gyro_scale_idx;
	struct {
		s16 channels[6];
		aligned_s64 timestamp;
	} scan;
	u8 tx_buf[1 + SH5001_MAX_BURST_LEN] __aligned(IIO_DMA_MINALIGN);
	u8 rx_buf[1 + SH5001_MAX_BURST_LEN] __aligned(IIO_DMA_MINALIGN);
};

static const struct iio_mount_matrix *
sh5001_get_mount_matrix(const struct iio_dev *indio_dev,
			const struct iio_chan_spec *chan)
{
	const struct sh5001_data *data = iio_priv(indio_dev);

	return &data->orientation;
}

static const struct iio_chan_spec_ext_info sh5001_ext_info[] = {
	IIO_MOUNT_MATRIX(IIO_SHARED_BY_DIR, sh5001_get_mount_matrix),
	{ }
};

static const struct iio_chan_spec sh5001_channels[] = {
	SH5001_CHANNEL(IIO_ACCEL, X, SH5001_REG_ACC_XL + 0, SH5001_SCAN_ACCEL_X),
	SH5001_CHANNEL(IIO_ACCEL, Y, SH5001_REG_ACC_XL + 2, SH5001_SCAN_ACCEL_Y),
	SH5001_CHANNEL(IIO_ACCEL, Z, SH5001_REG_ACC_XL + 4, SH5001_SCAN_ACCEL_Z),
	SH5001_CHANNEL(IIO_ANGL_VEL, X, SH5001_REG_GYRO_XL + 0, SH5001_SCAN_GYRO_X),
	SH5001_CHANNEL(IIO_ANGL_VEL, Y, SH5001_REG_GYRO_XL + 2, SH5001_SCAN_GYRO_Y),
	SH5001_CHANNEL(IIO_ANGL_VEL, Z, SH5001_REG_GYRO_XL + 4, SH5001_SCAN_GYRO_Z),
	IIO_CHAN_SOFT_TIMESTAMP(SH5001_SCAN_TIMESTAMP),
};

static int sh5001_spi_xfer_locked(struct sh5001_data *data, size_t len)
{
	struct spi_transfer xfer = {
		.tx_buf = data->tx_buf,
		.rx_buf = data->rx_buf,
		.len = len,
	};

	return spi_sync_transfer(data->spi, &xfer, 1);
}

static int sh5001_set_bank_locked(struct sh5001_data *data, u8 reg)
{
	int bank = reg >> 7;
	int ret;

	if (bank == data->cur_bank)
		return 0;

	data->tx_buf[0] = SH5001_REG_BANK_SEL;
	data->tx_buf[1] = bank;

	ret = sh5001_spi_xfer_locked(data, 2);
	if (ret)
		return ret;

	data->cur_bank = bank;
	return 0;
}

static int sh5001_read_bulk_locked(struct sh5001_data *data, u8 reg, u8 *buf,
				   size_t len)
{
	int ret;

	if (len == 0 || len > SH5001_MAX_BURST_LEN)
		return -EINVAL;

	ret = sh5001_set_bank_locked(data, reg);
	if (ret)
		return ret;

	memset(data->tx_buf, 0, 1 + len);
	data->tx_buf[0] = (reg & SH5001_SPI_ADDR_MASK) | SH5001_SPI_READ_BIT;

	ret = sh5001_spi_xfer_locked(data, 1 + len);
	if (ret)
		return ret;

	memcpy(buf, &data->rx_buf[1], len);
	return 0;
}

static int sh5001_read_reg_locked(struct sh5001_data *data, u8 reg, u8 *val)
{
	return sh5001_read_bulk_locked(data, reg, val, 1);
}

/*
 * Direct reads of the SH5001 output registers (0x00..0x0b) lack a hardware
 * BDU/shadow-latch freeze bit (stock SCP firmware reads the hardware FIFO at
 * 0x1d instead). On silicon, the first SPI read after a new sample becomes
 * ready triggers the staging-to-output update ~0..600 ns after the first data
 * byte clocks out, tearing the high byte (partial bit transitions on MSB-first
 * SPI, +/-256 LSB at 0xFD<->0xFE or up to +/-32515 LSB at 0x00<->0xFF) and
 * returning a 1-sample-stale low byte.
 *
 * Perform a bounded convergent read: re-read until two consecutive transfers
 * match identically (typically 2-3 SPI transfers, zero sleeps). Because the
 * internal update cadence (~2.25 ms) is much longer than the bounded retry
 * window (<250 us), at most one accel and one gyro update can land during the
 * loop, guaranteeing a settled untorn sample.
 */
static int sh5001_read_stable_locked(struct sh5001_data *data, u8 reg, u8 *buf,
				     size_t len)
{
	u8 prev[SH5001_MAX_BURST_LEN];
	int attempt, ret;

	ret = sh5001_read_bulk_locked(data, reg, prev, len);
	if (ret)
		return ret;

	for (attempt = 1; attempt < SH5001_MAX_READ_ATTEMPTS; attempt++) {
		ret = sh5001_read_bulk_locked(data, reg, buf, len);
		if (ret)
			return ret;

		if (!memcmp(prev, buf, len))
			return 0;

		memcpy(prev, buf, len);
	}

	return 0;
}

static int sh5001_write_reg_locked(struct sh5001_data *data, u8 reg, u8 val)
{
	int ret;

	ret = sh5001_set_bank_locked(data, reg);
	if (ret)
		return ret;

	data->tx_buf[0] = reg & SH5001_SPI_ADDR_MASK;
	data->tx_buf[1] = val;

	return sh5001_spi_xfer_locked(data, 2);
}

static int sh5001_hw_init(struct sh5001_data *data)
{
	u8 val, acc_rng, gyro_rng;
	int ret;

	/* Soft reset */
	ret = sh5001_write_reg_locked(data, SH5001_REG_RESET_CTRL, 0x01);
	if (ret)
		return ret;
	ret = sh5001_write_reg_locked(data, SH5001_REG_ACC_XL, 0x73);
	if (ret)
		return ret;
	msleep(50);

	/* Reset sequence stage 1 */
	ret = sh5001_write_reg_locked(data, SH5001_REG_RESET_CTRL, 0x01);
	if (ret)
		return ret;
	usleep_range(2000, 3000);
	ret = sh5001_write_reg_locked(data, SH5001_REG_RESET_CTRL, 0x00);
	if (ret)
		return ret;
	usleep_range(1000, 2000);

	/* Reset sequence stage 2 (analog/digital reset via bank 1) */
	ret = sh5001_write_reg_locked(data, SH5001_REG_SOFT_RESET_CTRL, 0x08);
	if (ret)
		return ret;
	ret = sh5001_write_reg_locked(data, SH5001_REG_RST_D2, 0x00);
	if (ret)
		return ret;
	ret = sh5001_write_reg_locked(data, SH5001_REG_RST_D1, 0x6b);
	if (ret)
		return ret;
	ret = sh5001_write_reg_locked(data, SH5001_REG_RST_D5, 0x02);
	if (ret)
		return ret;
	usleep_range(5000, 6000);
	ret = sh5001_write_reg_locked(data, SH5001_REG_RST_D1, 0x68);
	if (ret)
		return ret;
	usleep_range(2000, 3000);
	ret = sh5001_write_reg_locked(data, SH5001_REG_RST_D5, 0x00);
	if (ret)
		return ret;
	ret = sh5001_write_reg_locked(data, SH5001_REG_SOFT_RESET_CTRL, 0x00);
	if (ret)
		return ret;
	msleep(50);

	/* Reset sequence stage 3 (oscillator and trim settle) */
	ret = sh5001_read_reg_locked(data, SH5001_REG_RST_DE, &val);
	if (ret)
		return ret;
	ret = sh5001_write_reg_locked(data, SH5001_REG_RST_DE, val & 0xc7);
	if (ret)
		return ret;
	usleep_range(5000, 6000);
	ret = sh5001_write_reg_locked(data, SH5001_REG_RST_DE, val | 0x38);
	if (ret)
		return ret;
	usleep_range(5000, 6000);
	ret = sh5001_write_reg_locked(data, SH5001_REG_RST_DE, val);
	if (ret)
		return ret;
	usleep_range(5000, 6000);

	ret = sh5001_write_reg_locked(data, SH5001_REG_TRIM_CD, 0x12);
	if (ret)
		return ret;
	ret = sh5001_write_reg_locked(data, SH5001_REG_TRIM_CE, 0x12);
	if (ret)
		return ret;
	ret = sh5001_write_reg_locked(data, SH5001_REG_TRIM_CF, 0x12);
	if (ret)
		return ret;
	usleep_range(2000, 3000);
	ret = sh5001_write_reg_locked(data, SH5001_REG_TRIM_CD, 0x02);
	if (ret)
		return ret;
	ret = sh5001_write_reg_locked(data, SH5001_REG_TRIM_CE, 0x02);
	if (ret)
		return ret;
	ret = sh5001_write_reg_locked(data, SH5001_REG_TRIM_CF, 0x02);
	if (ret)
		return ret;
	msleep(50);

	ret = sh5001_read_reg_locked(data, SH5001_REG_PWR_DA, &val);
	if (ret)
		return ret;
	if ((val & 0x07) != 0x07) {
		ret = sh5001_write_reg_locked(data, SH5001_REG_PWR_DA,
					      val | 0x07);
		if (ret)
			return ret;
	}

	/* Configure accelerometer: digital/filter on, +/-8g default, 125 Hz */
	acc_rng = sh5001_accel_scales[data->accel_scale_idx].reg_val;
	ret = sh5001_read_reg_locked(data, SH5001_REG_ACC_CONF0, &val);
	if (ret)
		return ret;
	ret = sh5001_write_reg_locked(data, SH5001_REG_ACC_CONF0, val | 0x03);
	if (ret)
		return ret;

	ret = sh5001_read_reg_locked(data, SH5001_REG_ACC_CONF1, &val);
	if (ret)
		return ret;
	val = (val & BIT(7)) | FIELD_PREP(SH5001_ACC_RANGE_MASK, acc_rng) |
	      SH5001_ACC_ODR_125HZ;
	ret = sh5001_write_reg_locked(data, SH5001_REG_ACC_CONF1, val);
	if (ret)
		return ret;

	ret = sh5001_read_reg_locked(data, SH5001_REG_ACC_CONF2, &val);
	if (ret)
		return ret;
	ret = sh5001_write_reg_locked(data, SH5001_REG_ACC_CONF2, val & 0xf0);
	if (ret)
		return ret;

	/* Configure gyroscope: digital/filter on, +/-2000 dps default, 125 Hz */
	gyro_rng = sh5001_gyro_scales[data->gyro_scale_idx].reg_val;
	ret = sh5001_read_reg_locked(data, SH5001_REG_GYRO_CONF0, &val);
	if (ret)
		return ret;
	ret = sh5001_write_reg_locked(data, SH5001_REG_GYRO_CONF0,
				      (val & 0x7c) | 0x03);
	if (ret)
		return ret;

	ret = sh5001_read_reg_locked(data, SH5001_REG_GYRO_CONF1, &val);
	if (ret)
		return ret;
	val = (val & BIT(7)) | FIELD_PREP(SH5001_GYRO_RANGE_MASK, gyro_rng) |
	      SH5001_GYRO_ODR_125HZ;
	ret = sh5001_write_reg_locked(data, SH5001_REG_GYRO_CONF1, val);
	if (ret)
		return ret;

	ret = sh5001_read_reg_locked(data, SH5001_REG_GYRO_CONF2, &val);
	if (ret)
		return ret;
	ret = sh5001_write_reg_locked(data, SH5001_REG_GYRO_CONF2, val & 0xf0);
	if (ret)
		return ret;

	/* Enable accelerometer and gyroscope normal measurement mode */
	ret = sh5001_read_reg_locked(data, SH5001_REG_PWR_CTRL, &val);
	if (ret)
		return ret;
	ret = sh5001_write_reg_locked(data, SH5001_REG_PWR_CTRL, val | 0x07);
	if (ret)
		return ret;

	msleep(20);
	return 0;
}

static irqreturn_t sh5001_trigger_handler(int irq, void *p)
{
	struct iio_poll_func *pf = p;
	struct iio_dev *indio_dev = pf->indio_dev;
	struct sh5001_data *data = iio_priv(indio_dev);
	u8 raw[SH5001_MAX_BURST_LEN];
	int bit, i = 0;
	int ret;

	mutex_lock(&data->lock);
	ret = sh5001_read_stable_locked(data, SH5001_REG_ACC_XL, raw,
					sizeof(raw));
	mutex_unlock(&data->lock);
	if (ret)
		goto out;

	iio_for_each_active_channel(indio_dev, bit) {
		if (bit >= SH5001_SCAN_TIMESTAMP)
			break;
		data->scan.channels[i++] = get_unaligned_le16(&raw[bit * 2]);
	}

	iio_push_to_buffers_with_timestamp(indio_dev, &data->scan,
					   pf->timestamp);

out:
	iio_trigger_notify_done(indio_dev->trig);
	return IRQ_HANDLED;
}

static int sh5001_read_avail(struct iio_dev *indio_dev,
			     struct iio_chan_spec const *chan,
			     const int **vals, int *type, int *length,
			     long mask)
{
	if (mask != IIO_CHAN_INFO_SCALE)
		return -EINVAL;

	*type = IIO_VAL_INT_PLUS_NANO;

	switch (chan->type) {
	case IIO_ACCEL:
		*vals = sh5001_accel_scale_avail;
		*length = ARRAY_SIZE(sh5001_accel_scale_avail);
		return IIO_AVAIL_LIST;
	case IIO_ANGL_VEL:
		*vals = sh5001_gyro_scale_avail;
		*length = ARRAY_SIZE(sh5001_gyro_scale_avail);
		return IIO_AVAIL_LIST;
	default:
		return -EINVAL;
	}
}

static int sh5001_read_raw(struct iio_dev *indio_dev,
			   struct iio_chan_spec const *chan,
			   int *val, int *val2, long mask)
{
	struct sh5001_data *data = iio_priv(indio_dev);
	u8 raw[2];
	int ret;

	switch (mask) {
	case IIO_CHAN_INFO_RAW:
		if (!iio_device_claim_direct(indio_dev))
			return -EBUSY;

		mutex_lock(&data->lock);
		ret = sh5001_read_stable_locked(data, chan->address, raw,
						sizeof(raw));
		mutex_unlock(&data->lock);

		iio_device_release_direct(indio_dev);
		if (ret)
			return ret;

		*val = sign_extend32(get_unaligned_le16(raw), 15);
		return IIO_VAL_INT;

	case IIO_CHAN_INFO_SCALE:
		switch (chan->type) {
		case IIO_ACCEL:
			*val = sh5001_accel_scales[data->accel_scale_idx].val;
			*val2 = sh5001_accel_scales[data->accel_scale_idx].val2;
			return IIO_VAL_INT_PLUS_NANO;
		case IIO_ANGL_VEL:
			*val = sh5001_gyro_scales[data->gyro_scale_idx].val;
			*val2 = sh5001_gyro_scales[data->gyro_scale_idx].val2;
			return IIO_VAL_INT_PLUS_NANO;
		default:
			return -EINVAL;
		}

	default:
		return -EINVAL;
	}
}

static int sh5001_write_scale(struct sh5001_data *data,
			      enum iio_chan_type type, int val, int val2)
{
	u8 reg_val, hw;
	unsigned int i;
	int ret;

	switch (type) {
	case IIO_ACCEL:
		for (i = 0; i < ARRAY_SIZE(sh5001_accel_scales); i++) {
			if (sh5001_accel_scales[i].val == val &&
			    sh5001_accel_scales[i].val2 == val2)
				break;
		}
		if (i == ARRAY_SIZE(sh5001_accel_scales))
			return -EINVAL;

		reg_val = sh5001_accel_scales[i].reg_val;
		ret = sh5001_read_reg_locked(data, SH5001_REG_ACC_CONF1, &hw);
		if (ret)
			return ret;
		hw = (hw & ~SH5001_ACC_RANGE_MASK) |
		     FIELD_PREP(SH5001_ACC_RANGE_MASK, reg_val);
		ret = sh5001_write_reg_locked(data, SH5001_REG_ACC_CONF1, hw);
		if (!ret)
			data->accel_scale_idx = i;
		return ret;

	case IIO_ANGL_VEL:
		for (i = 0; i < ARRAY_SIZE(sh5001_gyro_scales); i++) {
			if (sh5001_gyro_scales[i].val == val &&
			    sh5001_gyro_scales[i].val2 == val2)
				break;
		}
		if (i == ARRAY_SIZE(sh5001_gyro_scales))
			return -EINVAL;

		reg_val = sh5001_gyro_scales[i].reg_val;
		ret = sh5001_read_reg_locked(data, SH5001_REG_GYRO_CONF1, &hw);
		if (ret)
			return ret;
		hw = (hw & ~SH5001_GYRO_RANGE_MASK) |
		     FIELD_PREP(SH5001_GYRO_RANGE_MASK, reg_val);
		ret = sh5001_write_reg_locked(data, SH5001_REG_GYRO_CONF1, hw);
		if (!ret)
			data->gyro_scale_idx = i;
		return ret;

	default:
		return -EINVAL;
	}
}

static int sh5001_write_raw(struct iio_dev *indio_dev,
			    struct iio_chan_spec const *chan,
			    int val, int val2, long mask)
{
	struct sh5001_data *data = iio_priv(indio_dev);
	int ret;

	if (mask != IIO_CHAN_INFO_SCALE)
		return -EINVAL;

	if (!iio_device_claim_direct(indio_dev))
		return -EBUSY;

	mutex_lock(&data->lock);
	ret = sh5001_write_scale(data, chan->type, val, val2);
	mutex_unlock(&data->lock);

	iio_device_release_direct(indio_dev);
	return ret;
}

static int sh5001_write_raw_get_fmt(struct iio_dev *indio_dev,
				    struct iio_chan_spec const *chan,
				    long info)
{
	return IIO_VAL_INT_PLUS_NANO;
}

static const struct iio_info sh5001_info = {
	.read_avail = sh5001_read_avail,
	.read_raw = sh5001_read_raw,
	.write_raw = sh5001_write_raw,
	.write_raw_get_fmt = sh5001_write_raw_get_fmt,
};

static int sh5001_probe(struct spi_device *spi)
{
	struct device *dev = &spi->dev;
	struct iio_dev *indio_dev;
	struct sh5001_data *data;
	u8 chip_id = 0;
	int ret, tries;

	spi->mode = SPI_MODE_0;
	spi->bits_per_word = 8;
	ret = spi_setup(spi);
	if (ret)
		return dev_err_probe(dev, ret, "SPI setup failed\n");

	indio_dev = devm_iio_device_alloc(dev, sizeof(*data));
	if (!indio_dev)
		return -ENOMEM;

	data = iio_priv(indio_dev);
	data->spi = spi;
	data->cur_bank = -1;
	data->accel_scale_idx = 2; /* +/-8g (4096 LSB/g) */
	data->gyro_scale_idx = 4;  /* +/-2000 dps */
	mutex_init(&data->lock);

	ret = iio_read_mount_matrix(dev, &data->orientation);
	if (ret)
		return dev_err_probe(dev, ret,
				     "Failed to read mount matrix\n");

	mutex_lock(&data->lock);
	for (tries = 0; tries < 3; tries++) {
		ret = sh5001_read_reg_locked(data, SH5001_REG_WHO_AM_I,
					     &chip_id);
		if (!ret && chip_id == SH5001_WHO_AM_I_VAL)
			break;
		usleep_range(1000, 2000);
	}
	if (ret) {
		mutex_unlock(&data->lock);
		return dev_err_probe(dev, ret, "Failed to read WHO_AM_I\n");
	}
	if (chip_id != SH5001_WHO_AM_I_VAL) {
		mutex_unlock(&data->lock);
		return dev_err_probe(dev, -ENODEV,
				     "Unexpected WHO_AM_I: 0x%02x (expected 0x%02x)\n",
				     chip_id, SH5001_WHO_AM_I_VAL);
	}

	ret = sh5001_hw_init(data);
	mutex_unlock(&data->lock);
	if (ret)
		return dev_err_probe(dev, ret, "SH5001 initialization failed\n");

	indio_dev->name = "sh5001";
	indio_dev->channels = sh5001_channels;
	indio_dev->num_channels = ARRAY_SIZE(sh5001_channels);
	indio_dev->modes = INDIO_DIRECT_MODE;
	indio_dev->info = &sh5001_info;

	ret = devm_iio_triggered_buffer_setup(dev, indio_dev,
					      iio_pollfunc_store_time,
					      sh5001_trigger_handler, NULL);
	if (ret)
		return dev_err_probe(dev, ret,
				     "Failed to setup IIO triggered buffer\n");

	ret = devm_iio_device_register(dev, indio_dev);
	if (ret)
		return dev_err_probe(dev, ret,
				     "Failed to register IIO device\n");

	dev_info(dev, "Senodia SH5001 6-axis IMU probed (WHO_AM_I=0x%02x)\n",
		 chip_id);
	return 0;
}

static const struct spi_device_id sh5001_spi_id[] = {
	{ "sh5001" },
	{ }
};
MODULE_DEVICE_TABLE(spi, sh5001_spi_id);

static const struct of_device_id sh5001_of_match[] = {
	{ .compatible = "senodia,sh5001" },
	{ }
};
MODULE_DEVICE_TABLE(of, sh5001_of_match);

static struct spi_driver sh5001_driver = {
	.probe = sh5001_probe,
	.id_table = sh5001_spi_id,
	.driver = {
		.name = "sh5001",
		.of_match_table = sh5001_of_match,
	},
};
module_spi_driver(sh5001_driver);

MODULE_DESCRIPTION("Senodia SH5001 6-axis IMU SPI driver");
MODULE_LICENSE("GPL");
