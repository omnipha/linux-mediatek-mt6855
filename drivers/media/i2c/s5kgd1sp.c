// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2026 Omnipha
 *
 * Samsung S5KGD1SP 32 MP (6560x4928) MIPI CSI-2 D-PHY image sensor driver.
 *
 * Modeled on drivers/media/i2c/s5k3m5.c, s5kjn1.c, and s5khm2sp.c using
 * standard Samsung SMIA/MIPI-CCS 16-bit big-endian I2C CCI registers
 * (chip ID 0x0000 = 0x0841):
 *   - 0x0000 (16-bit): CHIP_ID (expected 0x0841)
 *   - 0x0005 (8-bit):  FRAME_COUNT (0xff in standby, increments per frame)
 *   - 0x0100 (8-bit):  MODE_SELECT (0x00 standby, 0x01 streaming)
 *   - 0x0101 (8-bit):  IMAGE_ORIENTATION (bit 0 H-flip, bit 1 V-flip)
 *   - 0x0104 (8-bit):  GROUPED_PARAMETER_HOLD (0x01 hold, 0x00 release)
 *   - 0x0110..0x011c:  CSI-2 signaling / lane count (4-lane D-PHY)
 *   - 0x0136 (16-bit): EXCK_FREQ (8.8 MHz fixed-point, 0x1800 = 24 MHz)
 *   - 0x0202 (16-bit): COARSE_INTEGRATION_TIME (exposure in lines)
 *   - 0x0204 (16-bit): ANA_GAIN_GLOBAL (gain = val / 32, 0x0020 = 1.0x)
 *   - 0x020e (16-bit): DIG_GAIN_GLOBAL (8.8 fixed-point, 0x0100 = 1.0x)
 *   - 0x0300..0x0312:  VT / OP PLL dividers and multipliers
 *   - 0x0340 (16-bit): FRM_LENGTH_LINES (FLL / VTS)
 *   - 0x0342 (16-bit): LINE_LENGTH_PCK (LLP / HTS)
 *   - 0x0344..0x0352:  Analog crop window and X/Y output size
 *   - 0x0600 (16-bit): TEST_PATTERN_MODE (0 off, 1 solid, 2 bars, 3 fade, 4 PN9)
 *   - 0x0900 (16-bit): BINNING_MODE (0x0112 2x2 Tetracell binning)
 *   - 0x6010 (16-bit): Software reset trigger
 *   - 0x6028 / 0x602a / 0x6f12: Paged indirect register bank access
 */

#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/pm_runtime.h>
#include <linux/regmap.h>
#include <linux/regulator/consumer.h>

#include <media/v4l2-cci.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-device.h>
#include <media/v4l2-event.h>
#include <media/v4l2-fwnode.h>

#define S5KGD1SP_REG_CHIP_ID		CCI_REG16(0x0000)
#define S5KGD1SP_CHIP_ID		0x0841

#define S5KGD1SP_REG_FRAME_COUNT	CCI_REG8(0x0005)
#define S5KGD1SP_REG_MODE_SELECT	CCI_REG8(0x0100)
#define S5KGD1SP_MODE_STANDBY		0x00
#define S5KGD1SP_MODE_STREAMING		0x01

#define S5KGD1SP_REG_ORIENTATION	CCI_REG8(0x0101)
#define S5KGD1SP_REG_GROUP_HOLD		CCI_REG8(0x0104)

#define S5KGD1SP_REG_EXPOSURE		CCI_REG16(0x0202)
#define S5KGD1SP_EXPOSURE_MIN		4
#define S5KGD1SP_EXPOSURE_STEP		1
#define S5KGD1SP_EXPOSURE_MARGIN	16

/* Analog gain: gain = val / 32 (0x0020 = 1.0x, 0x0200 = 16.0x) */
#define S5KGD1SP_REG_ANALOG_GAIN	CCI_REG16(0x0204)
#define S5KGD1SP_ANA_GAIN_MIN		32
#define S5KGD1SP_ANA_GAIN_MAX		512
#define S5KGD1SP_ANA_GAIN_STEP		1
#define S5KGD1SP_ANA_GAIN_DEFAULT	64

/* Digital gain (8.8 fixed-point, 0x0100 = 1.0x) */
#define S5KGD1SP_REG_DIG_GAIN_GLOBAL	CCI_REG16(0x020e)
#define S5KGD1SP_DGTL_GAIN_MIN		256
#define S5KGD1SP_DGTL_GAIN_MAX		4095
#define S5KGD1SP_DGTL_GAIN_STEP		1
#define S5KGD1SP_DGTL_GAIN_DEFAULT	256

#define S5KGD1SP_REG_FLL		CCI_REG16(0x0340)
#define S5KGD1SP_FLL_MAX		0xffff
#define S5KGD1SP_VBLANK_MIN		16

#define S5KGD1SP_REG_TEST_PATTERN	CCI_REG16(0x0600)
#define S5KGD1SP_REG_PAGE_SEL		CCI_REG16(0x6028)
#define S5KGD1SP_PAGE_DIRECT		0x4000

#define S5KGD1SP_EXT_CLK_HZ		24000000UL
#define S5KGD1SP_DATA_LANES		4

#define S5KGD1SP_PIXEL_ARRAY_TOP	0
#define S5KGD1SP_PIXEL_ARRAY_LEFT	0
#define S5KGD1SP_PIXEL_ARRAY_WIDTH	6560
#define S5KGD1SP_PIXEL_ARRAY_HEIGHT	4928

struct s5kgd1sp_reg_list {
	u32 num_of_regs;
	const struct cci_reg_sequence *regs;
};

struct s5kgd1sp_mode {
	u32 width;
	u32 height;
	struct v4l2_rect crop;
	u32 fll_def;
	u32 llp;
	u32 link_freq_index;
	u64 pixel_rate;
	struct s5kgd1sp_reg_list reg_list;
};

struct s5kgd1sp {
	struct device *dev;
	struct clk *clk;
	struct regmap *regmap;

	struct v4l2_subdev sd;
	struct media_pad pad;

	struct v4l2_ctrl_handler ctrl_handler;
	struct v4l2_ctrl *link_freq;
	struct v4l2_ctrl *pixel_rate;
	struct v4l2_ctrl *vblank;
	struct v4l2_ctrl *hblank;
	struct v4l2_ctrl *exposure;
	struct v4l2_ctrl *vflip;
	struct v4l2_ctrl *hflip;

	struct gpio_desc *reset_gpio;
	struct regulator_bulk_data *supplies;
};

static const struct regulator_bulk_data s5kgd1sp_supplies[] = {
	{ .supply = "avdd" },
	{ .supply = "dvdd" },
	{ .supply = "dovdd" },
};

/* 4-lane MIPI D-PHY link frequency: 864 Mbps/lane DDR = 432 MHz */
static const s64 s5kgd1sp_link_freq_menu[] = {
	432000000ULL,
};

/* Flip-indexed Bayer media bus codes (default GrBG matching sensor_output_dataformat=Gr) */
static const u32 s5kgd1sp_mbus_codes[] = {
	MEDIA_BUS_FMT_SGRBG10_1X10,
	MEDIA_BUS_FMT_SRGGB10_1X10,
	MEDIA_BUS_FMT_SBGGR10_1X10,
	MEDIA_BUS_FMT_SGBRG10_1X10,
};

static const char * const s5kgd1sp_test_pattern_menu[] = {
	"Disabled",
	"Solid Colour",
	"Eight Vertical Colour Bars",
	"Colour Bars With Fade to Grey",
	"Pseudorandom Sequence (PN9)",
};

/* Global initialization sequence (24 MHz EXTCLK, Samsung S5KGD1SP T&P and AFE setup) */
static const struct cci_reg_sequence s5kgd1sp_init_regs[] = {
	{ CCI_REG16(0x6214), 0xf9f0 },
	{ CCI_REG16(0x6218), 0xe150 },
	{ CCI_REG16(0x6242), 0x0e00 },
	{ CCI_REG16(0x6028), 0x2001 },
	{ CCI_REG16(0x602a), 0x518c },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x6f12), 0x0549 },
	{ CCI_REG16(0x6f12), 0x0448 },
	{ CCI_REG16(0x6f12), 0x054a },
	{ CCI_REG16(0x6f12), 0xc1f8 },
	{ CCI_REG16(0x6f12), 0xd006 },
	{ CCI_REG16(0x6f12), 0x101a },
	{ CCI_REG16(0x6f12), 0xa1f8 },
	{ CCI_REG16(0x6f12), 0xd406 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x59ba },
	{ CCI_REG16(0x6f12), 0x2001 },
	{ CCI_REG16(0x6f12), 0x5880 },
	{ CCI_REG16(0x6f12), 0x2000 },
	{ CCI_REG16(0x6f12), 0x68c0 },
	{ CCI_REG16(0x6f12), 0x2001 },
	{ CCI_REG16(0x6f12), 0xf800 },
	{ CCI_REG16(0x6f12), 0x2de9 },
	{ CCI_REG16(0x6f12), 0xff4f },
	{ CCI_REG16(0x6f12), 0x0446 },
	{ CCI_REG16(0x6f12), 0x0878 },
	{ CCI_REG16(0x6f12), 0x85b0 },
	{ CCI_REG16(0x6f12), 0x9246 },
	{ CCI_REG16(0x6f12), 0x0f46 },
	{ CCI_REG16(0x6f12), 0x0028 },
	{ CCI_REG16(0x6f12), 0x6fd0 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0xabfa },
	{ CCI_REG16(0x6f12), 0x0028 },
	{ CCI_REG16(0x6f12), 0x6bd0 },
	{ CCI_REG16(0x6f12), 0x0026 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0xa6fa },
	{ CCI_REG16(0x6f12), 0x0328 },
	{ CCI_REG16(0x6f12), 0x69d0 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0xa7fa },
	{ CCI_REG16(0x6f12), 0x050a },
	{ CCI_REG16(0x6f12), 0xb6fa },
	{ CCI_REG16(0x6f12), 0x86f0 },
	{ CCI_REG16(0x6f12), 0xc0f1 },
	{ CCI_REG16(0x6f12), 0x2002 },
	{ CCI_REG16(0x6f12), 0x092a },
	{ CCI_REG16(0x6f12), 0x00d2 },
	{ CCI_REG16(0x6f12), 0x0922 },
	{ CCI_REG16(0x6f12), 0x093a },
	{ CCI_REG16(0x6f12), 0xd640 },
	{ CCI_REG16(0x6f12), 0xb5fa },
	{ CCI_REG16(0x6f12), 0x85f0 },
	{ CCI_REG16(0x6f12), 0xc0f1 },
	{ CCI_REG16(0x6f12), 0x2000 },
	{ CCI_REG16(0x6f12), 0xf6b2 },
	{ CCI_REG16(0x6f12), 0x0928 },
	{ CCI_REG16(0x6f12), 0x00d2 },
	{ CCI_REG16(0x6f12), 0x0920 },
	{ CCI_REG16(0x6f12), 0x0938 },
	{ CCI_REG16(0x6f12), 0xc540 },
	{ CCI_REG16(0x6f12), 0x00eb },
	{ CCI_REG16(0x6f12), 0x8008 },
	{ CCI_REG16(0x6f12), 0x0898 },
	{ CCI_REG16(0x6f12), 0x05f0 },
	{ CCI_REG16(0x6f12), 0xff09 },
	{ CCI_REG16(0x6f12), 0x00eb },
	{ CCI_REG16(0x6f12), 0xc003 },
	{ CCI_REG16(0x6f12), 0x03eb },
	{ CCI_REG16(0x6f12), 0x0013 },
	{ CCI_REG16(0x6f12), 0x0021 },
	{ CCI_REG16(0x6f12), 0xeb46 },
	{ CCI_REG16(0x6f12), 0x07eb },
	{ CCI_REG16(0x6f12), 0xc30c },
	{ CCI_REG16(0x6f12), 0x01eb },
	{ CCI_REG16(0x6f12), 0xc100 },
	{ CCI_REG16(0x6f12), 0x00eb },
	{ CCI_REG16(0x6f12), 0x0110 },
	{ CCI_REG16(0x6f12), 0x0ceb },
	{ CCI_REG16(0x6f12), 0x4000 },
	{ CCI_REG16(0x6f12), 0x00eb },
	{ CCI_REG16(0x6f12), 0x4800 },
	{ CCI_REG16(0x6f12), 0x851c },
	{ CCI_REG16(0x6f12), 0x531c },
	{ CCI_REG16(0x6f12), 0x0c30 },
	{ CCI_REG16(0x6f12), 0x35f9 },
	{ CCI_REG16(0x6f12), 0x1370 },
	{ CCI_REG16(0x6f12), 0x30f9 },
	{ CCI_REG16(0x6f12), 0x1330 },
	{ CCI_REG16(0x6f12), 0x35f9 },
	{ CCI_REG16(0x6f12), 0x1250 },
	{ CCI_REG16(0x6f12), 0x30f9 },
	{ CCI_REG16(0x6f12), 0x1200 },
	{ CCI_REG16(0x6f12), 0x7f1b },
	{ CCI_REG16(0x6f12), 0x1b1a },
	{ CCI_REG16(0x6f12), 0x7743 },
	{ CCI_REG16(0x6f12), 0x7343 },
	{ CCI_REG16(0x6f12), 0x8037 },
	{ CCI_REG16(0x6f12), 0x8033 },
	{ CCI_REG16(0x6f12), 0x05eb },
	{ CCI_REG16(0x6f12), 0x2725 },
	{ CCI_REG16(0x6f12), 0x00eb },
	{ CCI_REG16(0x6f12), 0x2320 },
	{ CCI_REG16(0x6f12), 0x401b },
	{ CCI_REG16(0x6f12), 0x00fb },
	{ CCI_REG16(0x6f12), 0x09f0 },
	{ CCI_REG16(0x6f12), 0x8030 },
	{ CCI_REG16(0x6f12), 0x05eb },
	{ CCI_REG16(0x6f12), 0x2020 },
	{ CCI_REG16(0x6f12), 0x4bf8 },
	{ CCI_REG16(0x6f12), 0x2100 },
	{ CCI_REG16(0x6f12), 0x00fa },
	{ CCI_REG16(0x6f12), 0x0af0 },
	{ CCI_REG16(0x6f12), 0x4bf8 },
	{ CCI_REG16(0x6f12), 0x2100 },
	{ CCI_REG16(0x6f12), 0x491c },
	{ CCI_REG16(0x6f12), 0x0429 },
	{ CCI_REG16(0x6f12), 0xd3d3 },
	{ CCI_REG16(0x6f12), 0xd4f8 },
	{ CCI_REG16(0x6f12), 0x0001 },
	{ CCI_REG16(0x6f12), 0x0099 },
	{ CCI_REG16(0x6f12), 0x0844 },
	{ CCI_REG16(0x6f12), 0xc4f8 },
	{ CCI_REG16(0x6f12), 0x0001 },
	{ CCI_REG16(0x6f12), 0xd4f8 },
	{ CCI_REG16(0x6f12), 0x0401 },
	{ CCI_REG16(0x6f12), 0x0199 },
	{ CCI_REG16(0x6f12), 0x0844 },
	{ CCI_REG16(0x6f12), 0xc4f8 },
	{ CCI_REG16(0x6f12), 0x0401 },
	{ CCI_REG16(0x6f12), 0xd4f8 },
	{ CCI_REG16(0x6f12), 0x0801 },
	{ CCI_REG16(0x6f12), 0x0299 },
	{ CCI_REG16(0x6f12), 0x0844 },
	{ CCI_REG16(0x6f12), 0xc4f8 },
	{ CCI_REG16(0x6f12), 0x0801 },
	{ CCI_REG16(0x6f12), 0xd4f8 },
	{ CCI_REG16(0x6f12), 0x0c01 },
	{ CCI_REG16(0x6f12), 0x0399 },
	{ CCI_REG16(0x6f12), 0x0844 },
	{ CCI_REG16(0x6f12), 0xc4f8 },
	{ CCI_REG16(0x6f12), 0x0c01 },
	{ CCI_REG16(0x6f12), 0x09b0 },
	{ CCI_REG16(0x6f12), 0xbde8 },
	{ CCI_REG16(0x6f12), 0xf08f },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x42fa },
	{ CCI_REG16(0x6f12), 0x050a },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x44fa },
	{ CCI_REG16(0x6f12), 0x060a },
	{ CCI_REG16(0x6f12), 0x91e7 },
	{ CCI_REG16(0x6f12), 0x2de9 },
	{ CCI_REG16(0x6f12), 0xf843 },
	{ CCI_REG16(0x6f12), 0x1c46 },
	{ CCI_REG16(0x6f12), 0x0093 },
	{ CCI_REG16(0x6f12), 0x0e46 },
	{ CCI_REG16(0x6f12), 0x1546 },
	{ CCI_REG16(0x6f12), 0x1346 },
	{ CCI_REG16(0x6f12), 0x0746 },
	{ CCI_REG16(0x6f12), 0x0022 },
	{ CCI_REG16(0x6f12), 0xfd49 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x3bfa },
	{ CCI_REG16(0x6f12), 0xfc49 },
	{ CCI_REG16(0x6f12), 0x2b46 },
	{ CCI_REG16(0x6f12), 0x0422 },
	{ CCI_REG16(0x6f12), 0x1831 },
	{ CCI_REG16(0x6f12), 0x3846 },
	{ CCI_REG16(0x6f12), 0x0094 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x33fa },
	{ CCI_REG16(0x6f12), 0xf849 },
	{ CCI_REG16(0x6f12), 0x2b46 },
	{ CCI_REG16(0x6f12), 0x0822 },
	{ CCI_REG16(0x6f12), 0x3031 },
	{ CCI_REG16(0x6f12), 0x3846 },
	{ CCI_REG16(0x6f12), 0x0094 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x2bfa },
	{ CCI_REG16(0x6f12), 0x96f8 },
	{ CCI_REG16(0x6f12), 0x5a02 },
	{ CCI_REG16(0x6f12), 0x0028 },
	{ CCI_REG16(0x6f12), 0x69d0 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x11fa },
	{ CCI_REG16(0x6f12), 0x0028 },
	{ CCI_REG16(0x6f12), 0x65d0 },
	{ CCI_REG16(0x6f12), 0xf14d },
	{ CCI_REG16(0x6f12), 0x4ff0 },
	{ CCI_REG16(0x6f12), 0x0008 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x0afa },
	{ CCI_REG16(0x6f12), 0x0328 },
	{ CCI_REG16(0x6f12), 0x60d0 },
	{ CCI_REG16(0x6f12), 0x0923 },
	{ CCI_REG16(0x6f12), 0x1022 },
	{ CCI_REG16(0x6f12), 0x2968 },
	{ CCI_REG16(0x6f12), 0x686a },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x1bfa },
	{ CCI_REG16(0x6f12), 0x070a },
	{ CCI_REG16(0x6f12), 0xb7fa },
	{ CCI_REG16(0x6f12), 0x87f0 },
	{ CCI_REG16(0x6f12), 0xc0f1 },
	{ CCI_REG16(0x6f12), 0x2001 },
	{ CCI_REG16(0x6f12), 0x0929 },
	{ CCI_REG16(0x6f12), 0x00d2 },
	{ CCI_REG16(0x6f12), 0x0921 },
	{ CCI_REG16(0x6f12), 0xb8fa },
	{ CCI_REG16(0x6f12), 0x88f0 },
	{ CCI_REG16(0x6f12), 0xc0f1 },
	{ CCI_REG16(0x6f12), 0x2005 },
	{ CCI_REG16(0x6f12), 0x0939 },
	{ CCI_REG16(0x6f12), 0x092d },
	{ CCI_REG16(0x6f12), 0x00d2 },
	{ CCI_REG16(0x6f12), 0x0925 },
	{ CCI_REG16(0x6f12), 0x0020 },
	{ CCI_REG16(0x6f12), 0x01eb },
	{ CCI_REG16(0x6f12), 0x8107 },
	{ CCI_REG16(0x6f12), 0x093d },
	{ CCI_REG16(0x6f12), 0x00eb },
	{ CCI_REG16(0x6f12), 0xc001 },
	{ CCI_REG16(0x6f12), 0x01eb },
	{ CCI_REG16(0x6f12), 0x0011 },
	{ CCI_REG16(0x6f12), 0x06eb },
	{ CCI_REG16(0x6f12), 0x4101 },
	{ CCI_REG16(0x6f12), 0x01eb },
	{ CCI_REG16(0x6f12), 0x4701 },
	{ CCI_REG16(0x6f12), 0x01eb },
	{ CCI_REG16(0x6f12), 0x4501 },
	{ CCI_REG16(0x6f12), 0x54f8 },
	{ CCI_REG16(0x6f12), 0x2020 },
	{ CCI_REG16(0x6f12), 0xb1f8 },
	{ CCI_REG16(0x6f12), 0x5c12 },
	{ CCI_REG16(0x6f12), 0x4a43 },
	{ CCI_REG16(0x6f12), 0x110b },
	{ CCI_REG16(0x6f12), 0x44f8 },
	{ CCI_REG16(0x6f12), 0x2010 },
	{ CCI_REG16(0x6f12), 0x401c },
	{ CCI_REG16(0x6f12), 0x0428 },
	{ CCI_REG16(0x6f12), 0xead3 },
	{ CCI_REG16(0x6f12), 0x0020 },
	{ CCI_REG16(0x6f12), 0x00eb },
	{ CCI_REG16(0x6f12), 0xc001 },
	{ CCI_REG16(0x6f12), 0x01eb },
	{ CCI_REG16(0x6f12), 0x0011 },
	{ CCI_REG16(0x6f12), 0x06eb },
	{ CCI_REG16(0x6f12), 0x4101 },
	{ CCI_REG16(0x6f12), 0x01eb },
	{ CCI_REG16(0x6f12), 0x4701 },
	{ CCI_REG16(0x6f12), 0x01eb },
	{ CCI_REG16(0x6f12), 0x4501 },
	{ CCI_REG16(0x6f12), 0xb1f8 },
	{ CCI_REG16(0x6f12), 0xec23 },
	{ CCI_REG16(0x6f12), 0x04eb },
	{ CCI_REG16(0x6f12), 0x8001 },
	{ CCI_REG16(0x6f12), 0x401c },
	{ CCI_REG16(0x6f12), 0x0b69 },
	{ CCI_REG16(0x6f12), 0x5343 },
	{ CCI_REG16(0x6f12), 0x1a0b },
	{ CCI_REG16(0x6f12), 0x0a61 },
	{ CCI_REG16(0x6f12), 0x0428 },
	{ CCI_REG16(0x6f12), 0xead3 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0xc1f9 },
	{ CCI_REG16(0x6f12), 0x0328 },
	{ CCI_REG16(0x6f12), 0x15d1 },
	{ CCI_REG16(0x6f12), 0x0020 },
	{ CCI_REG16(0x6f12), 0x00eb },
	{ CCI_REG16(0x6f12), 0xc001 },
	{ CCI_REG16(0x6f12), 0x01eb },
	{ CCI_REG16(0x6f12), 0x0011 },
	{ CCI_REG16(0x6f12), 0x06eb },
	{ CCI_REG16(0x6f12), 0x4101 },
	{ CCI_REG16(0x6f12), 0x01eb },
	{ CCI_REG16(0x6f12), 0x4701 },
	{ CCI_REG16(0x6f12), 0x01eb },
	{ CCI_REG16(0x6f12), 0x4501 },
	{ CCI_REG16(0x6f12), 0xb1f8 },
	{ CCI_REG16(0x6f12), 0x2423 },
	{ CCI_REG16(0x6f12), 0x04eb },
	{ CCI_REG16(0x6f12), 0x8001 },
	{ CCI_REG16(0x6f12), 0x401c },
	{ CCI_REG16(0x6f12), 0x0b6a },
	{ CCI_REG16(0x6f12), 0x5343 },
	{ CCI_REG16(0x6f12), 0x1a0b },
	{ CCI_REG16(0x6f12), 0x0a62 },
	{ CCI_REG16(0x6f12), 0x0428 },
	{ CCI_REG16(0x6f12), 0xead3 },
	{ CCI_REG16(0x6f12), 0xbde8 },
	{ CCI_REG16(0x6f12), 0xf883 },
	{ CCI_REG16(0x6f12), 0x0923 },
	{ CCI_REG16(0x6f12), 0x1022 },
	{ CCI_REG16(0x6f12), 0xa96c },
	{ CCI_REG16(0x6f12), 0x686a },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0xbaf9 },
	{ CCI_REG16(0x6f12), 0x070a },
	{ CCI_REG16(0x6f12), 0x0923 },
	{ CCI_REG16(0x6f12), 0x1022 },
	{ CCI_REG16(0x6f12), 0x2968 },
	{ CCI_REG16(0x6f12), 0xa86c },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0xb3f9 },
	{ CCI_REG16(0x6f12), 0x4fea },
	{ CCI_REG16(0x6f12), 0x1028 },
	{ CCI_REG16(0x6f12), 0x95e7 },
	{ CCI_REG16(0x6f12), 0x70b5 },
	{ CCI_REG16(0x6f12), 0x0646 },
	{ CCI_REG16(0x6f12), 0xb548 },
	{ CCI_REG16(0x6f12), 0x0022 },
	{ CCI_REG16(0x6f12), 0xc168 },
	{ CCI_REG16(0x6f12), 0x0c0c },
	{ CCI_REG16(0x6f12), 0x8db2 },
	{ CCI_REG16(0x6f12), 0x2946 },
	{ CCI_REG16(0x6f12), 0x2046 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0xaaf9 },
	{ CCI_REG16(0x6f12), 0x3046 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0xacf9 },
	{ CCI_REG16(0x6f12), 0x0122 },
	{ CCI_REG16(0x6f12), 0x2946 },
	{ CCI_REG16(0x6f12), 0x2046 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0xa2f9 },
	{ CCI_REG16(0x6f12), 0xad49 },
	{ CCI_REG16(0x6f12), 0x4ff4 },
	{ CCI_REG16(0x6f12), 0x8060 },
	{ CCI_REG16(0x6f12), 0x0880 },
	{ CCI_REG16(0x6f12), 0xab4a },
	{ CCI_REG16(0x6f12), 0x4ff4 },
	{ CCI_REG16(0x6f12), 0xd661 },
	{ CCI_REG16(0x6f12), 0x921c },
	{ CCI_REG16(0x6f12), 0x1180 },
	{ CCI_REG16(0x6f12), 0x911c },
	{ CCI_REG16(0x6f12), 0x0880 },
	{ CCI_REG16(0x6f12), 0x121d },
	{ CCI_REG16(0x6f12), 0x40f2 },
	{ CCI_REG16(0x6f12), 0x9c51 },
	{ CCI_REG16(0x6f12), 0x1180 },
	{ CCI_REG16(0x6f12), 0x921c },
	{ CCI_REG16(0x6f12), 0x1080 },
	{ CCI_REG16(0x6f12), 0x921c },
	{ CCI_REG16(0x6f12), 0x1180 },
	{ CCI_REG16(0x6f12), 0x921c },
	{ CCI_REG16(0x6f12), 0x1080 },
	{ CCI_REG16(0x6f12), 0x921c },
	{ CCI_REG16(0x6f12), 0x1180 },
	{ CCI_REG16(0x6f12), 0x921c },
	{ CCI_REG16(0x6f12), 0x1080 },
	{ CCI_REG16(0x6f12), 0x901c },
	{ CCI_REG16(0x6f12), 0x0180 },
	{ CCI_REG16(0x6f12), 0x70bd },
	{ CCI_REG16(0x6f12), 0xa04b },
	{ CCI_REG16(0x6f12), 0x10b5 },
	{ CCI_REG16(0x6f12), 0xd3f8 },
	{ CCI_REG16(0x6f12), 0x7424 },
	{ CCI_REG16(0x6f12), 0x002a },
	{ CCI_REG16(0x6f12), 0x0ed0 },
	{ CCI_REG16(0x6f12), 0xd3f8 },
	{ CCI_REG16(0x6f12), 0x0843 },
	{ CCI_REG16(0x6f12), 0x00fb },
	{ CCI_REG16(0x6f12), 0x0410 },
	{ CCI_REG16(0x6f12), 0x9c49 },
	{ CCI_REG16(0x6f12), 0x8c88 },
	{ CCI_REG16(0x6f12), 0x4443 },
	{ CCI_REG16(0x6f12), 0xc888 },
	{ CCI_REG16(0x6f12), 0xd3f8 },
	{ CCI_REG16(0x6f12), 0x1413 },
	{ CCI_REG16(0x6f12), 0xb4fb },
	{ CCI_REG16(0x6f12), 0xf0f0 },
	{ CCI_REG16(0x6f12), 0x401a },
	{ CCI_REG16(0x6f12), 0xb0fb },
	{ CCI_REG16(0x6f12), 0xf2f0 },
	{ CCI_REG16(0x6f12), 0x10bd },
	{ CCI_REG16(0x6f12), 0x2de9 },
	{ CCI_REG16(0x6f12), 0xff4f },
	{ CCI_REG16(0x6f12), 0x89b0 },
	{ CCI_REG16(0x6f12), 0x9146 },
	{ CCI_REG16(0x6f12), 0x16aa },
	{ CCI_REG16(0x6f12), 0x9149 },
	{ CCI_REG16(0x6f12), 0x92e8 },
	{ CCI_REG16(0x6f12), 0x0111 },
	{ CCI_REG16(0x6f12), 0xdde9 },
	{ CCI_REG16(0x6f12), 0x1a47 },
	{ CCI_REG16(0x6f12), 0xdde9 },
	{ CCI_REG16(0x6f12), 0x1d6a },
	{ CCI_REG16(0x6f12), 0x0978 },
	{ CCI_REG16(0x6f12), 0xddf8 },
	{ CCI_REG16(0x6f12), 0x64b0 },
	{ CCI_REG16(0x6f12), 0x1d46 },
	{ CCI_REG16(0x6f12), 0x11b1 },
	{ CCI_REG16(0x6f12), 0x2146 },
	{ CCI_REG16(0x6f12), 0xfff7 },
	{ CCI_REG16(0x6f12), 0xd6ff },
	{ CCI_REG16(0x6f12), 0x8d49 },
	{ CCI_REG16(0x6f12), 0x0af0 },
	{ CCI_REG16(0x6f12), 0xff03 },
	{ CCI_REG16(0x6f12), 0x1ffa },
	{ CCI_REG16(0x6f12), 0x89f2 },
	{ CCI_REG16(0x6f12), 0xa1f8 },
	{ CCI_REG16(0x6f12), 0x9e51 },
	{ CCI_REG16(0x6f12), 0xc1f8 },
	{ CCI_REG16(0x6f12), 0x8c01 },
	{ CCI_REG16(0x6f12), 0xa1f8 },
	{ CCI_REG16(0x6f12), 0x9081 },
	{ CCI_REG16(0x6f12), 0xa1f8 },
	{ CCI_REG16(0x6f12), 0xc2c1 },
	{ CCI_REG16(0x6f12), 0xc1f8 },
	{ CCI_REG16(0x6f12), 0xb0b1 },
	{ CCI_REG16(0x6f12), 0xa1f8 },
	{ CCI_REG16(0x6f12), 0xb441 },
	{ CCI_REG16(0x6f12), 0xa1f8 },
	{ CCI_REG16(0x6f12), 0xe671 },
	{ CCI_REG16(0x6f12), 0x1c98 },
	{ CCI_REG16(0x6f12), 0xc1f8 },
	{ CCI_REG16(0x6f12), 0xd401 },
	{ CCI_REG16(0x6f12), 0xa1f8 },
	{ CCI_REG16(0x6f12), 0xd861 },
	{ CCI_REG16(0x6f12), 0x01f5 },
	{ CCI_REG16(0x6f12), 0xc271 },
	{ CCI_REG16(0x6f12), 0x0c46 },
	{ CCI_REG16(0x6f12), 0x6846 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x48f9 },
	{ CCI_REG16(0x6f12), 0x2146 },
	{ CCI_REG16(0x6f12), 0x6846 },
	{ CCI_REG16(0x6f12), 0x1f9a },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x48f9 },
	{ CCI_REG16(0x6f12), 0x7d48 },
	{ CCI_REG16(0x6f12), 0x0078 },
	{ CCI_REG16(0x6f12), 0x38b1 },
	{ CCI_REG16(0x6f12), 0xdde9 },
	{ CCI_REG16(0x6f12), 0x0912 },
	{ CCI_REG16(0x6f12), 0x6846 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x45f9 },
	{ CCI_REG16(0x6f12), 0x08b1 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x47f9 },
	{ CCI_REG16(0x6f12), 0x0021 },
	{ CCI_REG16(0x6f12), 0x7148 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x48f9 },
	{ CCI_REG16(0x6f12), 0x6f48 },
	{ CCI_REG16(0x6f12), 0x0121 },
	{ CCI_REG16(0x6f12), 0x2430 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x43f9 },
	{ CCI_REG16(0x6f12), 0x6d48 },
	{ CCI_REG16(0x6f12), 0x0221 },
	{ CCI_REG16(0x6f12), 0x4830 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x3ef9 },
	{ CCI_REG16(0x6f12), 0x0db0 },
	{ CCI_REG16(0x6f12), 0xc3e6 },
	{ CCI_REG16(0x6f12), 0x6e48 },
	{ CCI_REG16(0x6f12), 0x90f8 },
	{ CCI_REG16(0x6f12), 0xc110 },
	{ CCI_REG16(0x6f12), 0x19b1 },
	{ CCI_REG16(0x6f12), 0x90f8 },
	{ CCI_REG16(0x6f12), 0x5700 },
	{ CCI_REG16(0x6f12), 0x1128 },
	{ CCI_REG16(0x6f12), 0x01d0 },
	{ CCI_REG16(0x6f12), 0x0020 },
	{ CCI_REG16(0x6f12), 0x7047 },
	{ CCI_REG16(0x6f12), 0x0120 },
	{ CCI_REG16(0x6f12), 0x7047 },
	{ CCI_REG16(0x6f12), 0x10b5 },
	{ CCI_REG16(0x6f12), 0xe8b1 },
	{ CCI_REG16(0x6f12), 0x6949 },
	{ CCI_REG16(0x6f12), 0x2822 },
	{ CCI_REG16(0x6f12), 0xa1f5 },
	{ CCI_REG16(0x6f12), 0x5670 },
	{ CCI_REG16(0x6f12), 0x0446 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x2cf9 },
	{ CCI_REG16(0x6f12), 0x604a },
	{ CCI_REG16(0x6f12), 0x6249 },
	{ CCI_REG16(0x6f12), 0x0020 },
	{ CCI_REG16(0x6f12), 0x1070 },
	{ CCI_REG16(0x6f12), 0x0888 },
	{ CCI_REG16(0x6f12), 0x50b1 },
	{ CCI_REG16(0x6f12), 0x4888 },
	{ CCI_REG16(0x6f12), 0x30b9 },
	{ CCI_REG16(0x6f12), 0xfff7 },
	{ CCI_REG16(0x6f12), 0xe1ff },
	{ CCI_REG16(0x6f12), 0x28b1 },
	{ CCI_REG16(0x6f12), 0x5c48 },
	{ CCI_REG16(0x6f12), 0x90f8 },
	{ CCI_REG16(0x6f12), 0x7e04 },
	{ CCI_REG16(0x6f12), 0x08b9 },
	{ CCI_REG16(0x6f12), 0x0120 },
	{ CCI_REG16(0x6f12), 0x1070 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x1ef9 },
	{ CCI_REG16(0x6f12), 0x2046 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x20f9 },
	{ CCI_REG16(0x6f12), 0x06e0 },
	{ CCI_REG16(0x6f12), 0x5a49 },
	{ CCI_REG16(0x6f12), 0x0e22 },
	{ CCI_REG16(0x6f12), 0x1831 },
	{ CCI_REG16(0x6f12), 0xa1f5 },
	{ CCI_REG16(0x6f12), 0x5670 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x0ef9 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x1bf9 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x1ef9 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x21f9 },
	{ CCI_REG16(0x6f12), 0xbde8 },
	{ CCI_REG16(0x6f12), 0x1040 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x22b9 },
	{ CCI_REG16(0x6f12), 0x70b5 },
	{ CCI_REG16(0x6f12), 0x524d },
	{ CCI_REG16(0x6f12), 0x534c },
	{ CCI_REG16(0x6f12), 0x2888 },
	{ CCI_REG16(0x6f12), 0x2081 },
	{ CCI_REG16(0x6f12), 0xa081 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x1ff9 },
	{ CCI_REG16(0x6f12), 0x2080 },
	{ CCI_REG16(0x6f12), 0x2888 },
	{ CCI_REG16(0x6f12), 0xe080 },
	{ CCI_REG16(0x6f12), 0x0320 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x1ef9 },
	{ CCI_REG16(0x6f12), 0x0820 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x20f9 },
	{ CCI_REG16(0x6f12), 0x4c4d },
	{ CCI_REG16(0x6f12), 0xa080 },
	{ CCI_REG16(0x6f12), 0x287d },
	{ CCI_REG16(0x6f12), 0x0328 },
	{ CCI_REG16(0x6f12), 0x06d1 },
	{ CCI_REG16(0x6f12), 0x0020 },
	{ CCI_REG16(0x6f12), 0x2875 },
	{ CCI_REG16(0x6f12), 0x4a48 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x1bf9 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x1ef9 },
	{ CCI_REG16(0x6f12), 0x287d },
	{ CCI_REG16(0x6f12), 0x58bb },
	{ CCI_REG16(0x6f12), 0x474c },
	{ CCI_REG16(0x6f12), 0x94f8 },
	{ CCI_REG16(0x6f12), 0x6709 },
	{ CCI_REG16(0x6f12), 0x68b9 },
	{ CCI_REG16(0x6f12), 0x4648 },
	{ CCI_REG16(0x6f12), 0x0078 },
	{ CCI_REG16(0x6f12), 0x50b9 },
	{ CCI_REG16(0x6f12), 0x94f8 },
	{ CCI_REG16(0x6f12), 0x6c09 },
	{ CCI_REG16(0x6f12), 0x38b9 },
	{ CCI_REG16(0x6f12), 0x3a48 },
	{ CCI_REG16(0x6f12), 0x007a },
	{ CCI_REG16(0x6f12), 0x10b1 },
	{ CCI_REG16(0x6f12), 0x94f8 },
	{ CCI_REG16(0x6f12), 0x5c09 },
	{ CCI_REG16(0x6f12), 0x08b9 },
	{ CCI_REG16(0x6f12), 0x687d },
	{ CCI_REG16(0x6f12), 0x18b1 },
	{ CCI_REG16(0x6f12), 0x1021 },
	{ CCI_REG16(0x6f12), 0x3d48 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x0bf9 },
	{ CCI_REG16(0x6f12), 0x94f8 },
	{ CCI_REG16(0x6f12), 0x6909 },
	{ CCI_REG16(0x6f12), 0x08b9 },
	{ CCI_REG16(0x6f12), 0x687d },
	{ CCI_REG16(0x6f12), 0x18b1 },
	{ CCI_REG16(0x6f12), 0x4021 },
	{ CCI_REG16(0x6f12), 0x3848 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x02f9 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x05f9 },
	{ CCI_REG16(0x6f12), 0x08b9 },
	{ CCI_REG16(0x6f12), 0x687d },
	{ CCI_REG16(0x6f12), 0x38b1 },
	{ CCI_REG16(0x6f12), 0x0c21 },
	{ CCI_REG16(0x6f12), 0x3448 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0xf9f8 },
	{ CCI_REG16(0x6f12), 0x0121 },
	{ CCI_REG16(0x6f12), 0x3248 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0xf5f8 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0xfdf8 },
	{ CCI_REG16(0x6f12), 0x687d },
	{ CCI_REG16(0x6f12), 0x0028 },
	{ CCI_REG16(0x6f12), 0x04d0 },
	{ CCI_REG16(0x6f12), 0xbde8 },
	{ CCI_REG16(0x6f12), 0x7040 },
	{ CCI_REG16(0x6f12), 0x3048 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0xfab8 },
	{ CCI_REG16(0x6f12), 0x70bd },
	{ CCI_REG16(0x6f12), 0x8908 },
	{ CCI_REG16(0x6f12), 0x8900 },
	{ CCI_REG16(0x6f12), 0x41ea },
	{ CCI_REG16(0x6f12), 0x4000 },
	{ CCI_REG16(0x6f12), 0x82b2 },
	{ CCI_REG16(0x6f12), 0x3e21 },
	{ CCI_REG16(0x6f12), 0x46f2 },
	{ CCI_REG16(0x6f12), 0x4420 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0xf4b8 },
	{ CCI_REG16(0x6f12), 0x10b5 },
	{ CCI_REG16(0x6f12), 0x0022 },
	{ CCI_REG16(0x6f12), 0xaff2 },
	{ CCI_REG16(0x6f12), 0xab41 },
	{ CCI_REG16(0x6f12), 0x2848 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0xf2f8 },
	{ CCI_REG16(0x6f12), 0x184c },
	{ CCI_REG16(0x6f12), 0x0022 },
	{ CCI_REG16(0x6f12), 0xaff2 },
	{ CCI_REG16(0x6f12), 0xb531 },
	{ CCI_REG16(0x6f12), 0x6060 },
	{ CCI_REG16(0x6f12), 0x2548 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0xeaf8 },
	{ CCI_REG16(0x6f12), 0x0022 },
	{ CCI_REG16(0x6f12), 0xaff2 },
	{ CCI_REG16(0x6f12), 0x8921 },
	{ CCI_REG16(0x6f12), 0xa060 },
	{ CCI_REG16(0x6f12), 0x2248 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0xe3f8 },
	{ CCI_REG16(0x6f12), 0x0022 },
	{ CCI_REG16(0x6f12), 0xaff2 },
	{ CCI_REG16(0x6f12), 0x0f21 },
	{ CCI_REG16(0x6f12), 0xe060 },
	{ CCI_REG16(0x6f12), 0x2048 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0xdcf8 },
	{ CCI_REG16(0x6f12), 0x0022 },
	{ CCI_REG16(0x6f12), 0xaff2 },
	{ CCI_REG16(0x6f12), 0x5f11 },
	{ CCI_REG16(0x6f12), 0x1e48 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0xd6f8 },
	{ CCI_REG16(0x6f12), 0x0020 },
	{ CCI_REG16(0x6f12), 0x2146 },
	{ CCI_REG16(0x6f12), 0x0122 },
	{ CCI_REG16(0x6f12), 0x0870 },
	{ CCI_REG16(0x6f12), 0xaff2 },
	{ CCI_REG16(0x6f12), 0x1111 },
	{ CCI_REG16(0x6f12), 0x1a48 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0xcdf8 },
	{ CCI_REG16(0x6f12), 0x0022 },
	{ CCI_REG16(0x6f12), 0xaff2 },
	{ CCI_REG16(0x6f12), 0x7101 },
	{ CCI_REG16(0x6f12), 0xbde8 },
	{ CCI_REG16(0x6f12), 0x1040 },
	{ CCI_REG16(0x6f12), 0x1748 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0xc5b8 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x6f12), 0x2000 },
	{ CCI_REG16(0x6f12), 0x9c68 },
	{ CCI_REG16(0x6f12), 0x2001 },
	{ CCI_REG16(0x6f12), 0x46b4 },
	{ CCI_REG16(0x6f12), 0x2001 },
	{ CCI_REG16(0x6f12), 0x5870 },
	{ CCI_REG16(0x6f12), 0x4000 },
	{ CCI_REG16(0x6f12), 0x9d62 },
	{ CCI_REG16(0x6f12), 0x2000 },
	{ CCI_REG16(0x6f12), 0x68c0 },
	{ CCI_REG16(0x6f12), 0x2001 },
	{ CCI_REG16(0x6f12), 0xf000 },
	{ CCI_REG16(0x6f12), 0x2001 },
	{ CCI_REG16(0x6f12), 0x45b0 },
	{ CCI_REG16(0x6f12), 0x2000 },
	{ CCI_REG16(0x6f12), 0x12f0 },
	{ CCI_REG16(0x6f12), 0x2000 },
	{ CCI_REG16(0x6f12), 0x6d34 },
	{ CCI_REG16(0x6f12), 0x2000 },
	{ CCI_REG16(0x6f12), 0xed50 },
	{ CCI_REG16(0x6f12), 0x2000 },
	{ CCI_REG16(0x6f12), 0x61f0 },
	{ CCI_REG16(0x6f12), 0x2000 },
	{ CCI_REG16(0x6f12), 0x2390 },
	{ CCI_REG16(0x6f12), 0x2000 },
	{ CCI_REG16(0x6f12), 0x3a70 },
	{ CCI_REG16(0x6f12), 0x2000 },
	{ CCI_REG16(0x6f12), 0xba00 },
	{ CCI_REG16(0x6f12), 0x2000 },
	{ CCI_REG16(0x6f12), 0xed60 },
	{ CCI_REG16(0x6f12), 0x2000 },
	{ CCI_REG16(0x6f12), 0x9420 },
	{ CCI_REG16(0x6f12), 0x0001 },
	{ CCI_REG16(0x6f12), 0x7547 },
	{ CCI_REG16(0x6f12), 0x0001 },
	{ CCI_REG16(0x6f12), 0x7361 },
	{ CCI_REG16(0x6f12), 0x0001 },
	{ CCI_REG16(0x6f12), 0x574d },
	{ CCI_REG16(0x6f12), 0x0002 },
	{ CCI_REG16(0x6f12), 0x432d },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x6f12), 0xb127 },
	{ CCI_REG16(0x6f12), 0x0001 },
	{ CCI_REG16(0x6f12), 0x7e15 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x6f12), 0x6d83 },
	{ CCI_REG16(0x6f12), 0x40f6 },
	{ CCI_REG16(0x6f12), 0xd91c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x000c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x44f2 },
	{ CCI_REG16(0x6f12), 0xcd3c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x020c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x44f2 },
	{ CCI_REG16(0x6f12), 0xdd3c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x020c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x44f2 },
	{ CCI_REG16(0x6f12), 0xd53c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x020c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x47f2 },
	{ CCI_REG16(0x6f12), 0x3d3c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x010c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x47f6 },
	{ CCI_REG16(0x6f12), 0xe95c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x000c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x48f2 },
	{ CCI_REG16(0x6f12), 0x391c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x000c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x45f2 },
	{ CCI_REG16(0x6f12), 0x4d7c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x010c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x43f6 },
	{ CCI_REG16(0x6f12), 0xb76c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x020c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x43f6 },
	{ CCI_REG16(0x6f12), 0xe96c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x020c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x44f2 },
	{ CCI_REG16(0x6f12), 0xa90c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x020c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x44f2 },
	{ CCI_REG16(0x6f12), 0xb92c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x020c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x44f2 },
	{ CCI_REG16(0x6f12), 0xf72c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x020c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x46f2 },
	{ CCI_REG16(0x6f12), 0xed1c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x020c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x45f6 },
	{ CCI_REG16(0x6f12), 0xe51c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x020c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x4bf2 },
	{ CCI_REG16(0x6f12), 0x770c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x000c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x40f6 },
	{ CCI_REG16(0x6f12), 0xc76c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x000c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x4af2 },
	{ CCI_REG16(0x6f12), 0xc17c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x000c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x4af2 },
	{ CCI_REG16(0x6f12), 0x797c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x000c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x48f2 },
	{ CCI_REG16(0x6f12), 0x691c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x010c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x41f2 },
	{ CCI_REG16(0x6f12), 0x331c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x000c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x44f2 },
	{ CCI_REG16(0x6f12), 0xe53c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x020c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x48f2 },
	{ CCI_REG16(0x6f12), 0x554c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x000c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x40f2 },
	{ CCI_REG16(0x6f12), 0x6d7c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x000c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x47f6 },
	{ CCI_REG16(0x6f12), 0x975c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x010c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x40f2 },
	{ CCI_REG16(0x6f12), 0x476c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x000c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x40f6 },
	{ CCI_REG16(0x6f12), 0xbf6c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x000c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x47f6 },
	{ CCI_REG16(0x6f12), 0xc55c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x010c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x43f6 },
	{ CCI_REG16(0x6f12), 0xbb1c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x010c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x48f2 },
	{ CCI_REG16(0x6f12), 0x551c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x000c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x4bf6 },
	{ CCI_REG16(0x6f12), 0x152c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x000c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x6f12), 0x0841 },
	{ CCI_REG16(0x6f12), 0x02ba },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x6f12), 0x003f },
	{ CCI_REG16(0x602a), 0xf000 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x6f12), 0x0004 },
	{ CCI_REG16(0x6f12), 0x0001 },
	{ CCI_REG16(0x6f12), 0x0100 },
	{ CCI_REG16(0x6028), 0x2000 },
	{ CCI_REG16(0x602a), 0x2500 },
	{ CCI_REG16(0x6f12), 0x0080 },
	{ CCI_REG16(0x602a), 0x10b8 },
	{ CCI_REG16(0x6f12), 0x0020 },
	{ CCI_REG16(0x602a), 0x1ee0 },
	{ CCI_REG16(0x6f12), 0x0078 },
	{ CCI_REG16(0x602a), 0x2870 },
	{ CCI_REG16(0x6f12), 0x0100 },
	{ CCI_REG16(0x602a), 0x250a },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x23a0 },
	{ CCI_REG16(0x6f12), 0x0001 },
	{ CCI_REG16(0x602a), 0x3022 },
	{ CCI_REG16(0x6f12), 0x1281 },
	{ CCI_REG16(0x602a), 0x32e8 },
	{ CCI_REG16(0x6f12), 0x0100 },
	{ CCI_REG16(0x602a), 0x54a2 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x120e },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x1212 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x2860 },
	{ CCI_REG16(0x6f12), 0x0001 },
	{ CCI_REG16(0x602a), 0x3220 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x1226 },
	{ CCI_REG16(0x6f12), 0x0301 },
	{ CCI_REG16(0x602a), 0x29c8 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x32ec },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x12be },
	{ CCI_REG16(0x6f12), 0x0101 },
	{ CCI_REG16(0x602a), 0x3034 },
	{ CCI_REG16(0x6f12), 0x049b },
	{ CCI_REG16(0x602a), 0x1230 },
	{ CCI_REG16(0x6f12), 0x0100 },
	{ CCI_REG16(0x602a), 0x1232 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x602a), 0x1236 },
	{ CCI_REG16(0x6f12), 0x01ff },
	{ CCI_REG16(0x602a), 0x123a },
	{ CCI_REG16(0x6f12), 0x0004 },
	{ CCI_REG16(0x602a), 0x123e },
	{ CCI_REG16(0x6f12), 0xf45a },
	{ CCI_REG16(0x602a), 0x1ee2 },
	{ CCI_REG16(0x6f12), 0x19cd },
	{ CCI_REG16(0x602a), 0x115e },
	{ CCI_REG16(0x6f12), 0x0048 },
	{ CCI_REG16(0x602a), 0x131c },
	{ CCI_REG16(0x6f12), 0x2400 },
	{ CCI_REG16(0x602a), 0x2872 },
	{ CCI_REG16(0x6f12), 0x0001 },
	{ CCI_REG16(0x602a), 0x1314 },
	{ CCI_REG16(0x6f12), 0x0100 },
	{ CCI_REG16(0x602a), 0x20de },
	{ CCI_REG16(0x6f12), 0x0003 },
	{ CCI_REG16(0x6f12), 0x0011 },
	{ CCI_REG16(0x6f12), 0x0022 },
	{ CCI_REG16(0x6f12), 0x0011 },
	{ CCI_REG16(0x6f12), 0x0022 },
	{ CCI_REG16(0x6f12), 0x0011 },
	{ CCI_REG16(0x6f12), 0x0022 },
	{ CCI_REG16(0x6f12), 0x0011 },
	{ CCI_REG16(0x6f12), 0x0022 },
	{ CCI_REG16(0x6f12), 0x0011 },
	{ CCI_REG16(0x6f12), 0x0022 },
	{ CCI_REG16(0x602a), 0x2108 },
	{ CCI_REG16(0x6f12), 0x0022 },
	{ CCI_REG16(0x6f12), 0x0011 },
	{ CCI_REG16(0x6f12), 0x0022 },
	{ CCI_REG16(0x6f12), 0x0011 },
	{ CCI_REG16(0x6f12), 0x0022 },
	{ CCI_REG16(0x6f12), 0x0011 },
	{ CCI_REG16(0x6f12), 0x0022 },
	{ CCI_REG16(0x6f12), 0x0011 },
	{ CCI_REG16(0x6f12), 0x0022 },
	{ CCI_REG16(0x6f12), 0x0011 },
	{ CCI_REG16(0x602a), 0x1edc },
	{ CCI_REG16(0x6f12), 0x5008 },
	{ CCI_REG16(0x602a), 0x138e },
	{ CCI_REG16(0x6f12), 0x13c0 },
	{ CCI_REG16(0x602a), 0x1392 },
	{ CCI_REG16(0x6f12), 0x0038 },
	{ CCI_REG16(0x602a), 0x21b6 },
	{ CCI_REG16(0x6f12), 0x0002 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x2550 },
	{ CCI_REG16(0x6f12), 0x193c },
	{ CCI_REG16(0x6028), 0x4000 },
	{ CCI_REG16(0x0bc0), 0x0040 },
	{ CCI_REG16(0x0fe8), 0x49c1 },
	{ CCI_REG16(0x0fea), 0x0040 },
	{ CCI_REG16(0x0bc8), 0x0001 },
	{ CCI_REG16(0x0b0a), 0x0101 },
	{ CCI_REG16(0x0bc6), 0x0000 },
	{ CCI_REG16(0x0b06), 0x0101 },
	{ CCI_REG16(0xf446), 0x000c },
	{ CCI_REG16(0xf448), 0x0018 },
	{ CCI_REG16(0xf450), 0x0010 },
	{ CCI_REG16(0xf44e), 0x0000 },
	{ CCI_REG16(0xf468), 0xe000 },
	{ CCI_REG16(0x6028), 0x2000 },
	{ CCI_REG16(0x602a), 0x3778 },
	{ CCI_REG16(0x6f12), 0x0100 },
	{ CCI_REG16(0x602a), 0x37fc },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x4bfc },
	{ CCI_REG16(0x6f12), 0xd2d2 },
	{ CCI_REG16(0x6f12), 0xd2d2 },
	{ CCI_REG16(0x6f12), 0xd2d2 },
	{ CCI_REG16(0x602a), 0x465c },
	{ CCI_REG16(0x6f12), 0x1414 },
	{ CCI_REG16(0x6f12), 0x1414 },
	{ CCI_REG16(0x6f12), 0x1414 },
	{ CCI_REG16(0x602a), 0x4652 },
	{ CCI_REG16(0x6f12), 0x1023 },
	{ CCI_REG16(0x6f12), 0x2323 },
	{ CCI_REG16(0x6f12), 0x2323 },
	{ CCI_REG16(0x6f12), 0x2300 },
	{ CCI_REG16(0x602a), 0x466e },
	{ CCI_REG16(0x6f12), 0x1313 },
	{ CCI_REG16(0x6f12), 0x1313 },
	{ CCI_REG16(0x6f12), 0x1313 },
	{ CCI_REG16(0x602a), 0x469a },
	{ CCI_REG16(0x6f12), 0x1014 },
	{ CCI_REG16(0x6f12), 0x1414 },
	{ CCI_REG16(0x6f12), 0x1414 },
	{ CCI_REG16(0x6f12), 0x1400 },
	{ CCI_REG16(0x602a), 0x46ac },
	{ CCI_REG16(0x6f12), 0x1013 },
	{ CCI_REG16(0x6f12), 0x1313 },
	{ CCI_REG16(0x6f12), 0x1313 },
	{ CCI_REG16(0x6f12), 0x1300 },
	{ CCI_REG16(0x602a), 0x4676 },
	{ CCI_REG16(0x6f12), 0x100a },
	{ CCI_REG16(0x6f12), 0x0a0a },
	{ CCI_REG16(0x6f12), 0x0a0a },
	{ CCI_REG16(0x6f12), 0x0a00 },
	{ CCI_REG16(0x602a), 0x4688 },
	{ CCI_REG16(0x6f12), 0x101d },
	{ CCI_REG16(0x6f12), 0x1d1d },
	{ CCI_REG16(0x6f12), 0x1d1d },
	{ CCI_REG16(0x6f12), 0x1d00 },
	{ CCI_REG16(0x602a), 0x4c0e },
	{ CCI_REG16(0x6f12), 0x7878 },
	{ CCI_REG16(0x6f12), 0x7878 },
	{ CCI_REG16(0x6f12), 0x7878 },
	{ CCI_REG16(0x602a), 0x3b1e },
	{ CCI_REG16(0x6f12), 0x008c },
	{ CCI_REG16(0x602a), 0x4c20 },
	{ CCI_REG16(0x6f12), 0x1d1d },
	{ CCI_REG16(0x6f12), 0x1d1d },
	{ CCI_REG16(0x6f12), 0x1d1d },
	{ CCI_REG16(0x602a), 0x3b12 },
	{ CCI_REG16(0x6f12), 0x0002 },
	{ CCI_REG16(0x602a), 0x3af2 },
	{ CCI_REG16(0x6f12), 0x0002 },
	{ CCI_REG16(0x602a), 0x3af6 },
	{ CCI_REG16(0x6f12), 0x0005 },
	{ CCI_REG16(0x602a), 0x3afa },
	{ CCI_REG16(0x6f12), 0x0007 },
	{ CCI_REG16(0x602a), 0x3afe },
	{ CCI_REG16(0x6f12), 0x0064 },
	{ CCI_REG16(0x602a), 0x3b02 },
	{ CCI_REG16(0x6f12), 0x00af },
	{ CCI_REG16(0x602a), 0x3b06 },
	{ CCI_REG16(0x6f12), 0x00c8 },
	{ CCI_REG16(0x602a), 0x46be },
	{ CCI_REG16(0x6f12), 0x10d4 },
	{ CCI_REG16(0x6f12), 0xd4d4 },
	{ CCI_REG16(0x6f12), 0xd4d4 },
	{ CCI_REG16(0x6f12), 0xd400 },
	{ CCI_REG16(0x602a), 0x46c8 },
	{ CCI_REG16(0x6f12), 0xfafa },
	{ CCI_REG16(0x6f12), 0xfafa },
	{ CCI_REG16(0x6f12), 0xfafa },
	{ CCI_REG16(0x602a), 0x3b2e },
	{ CCI_REG16(0x6f12), 0x0008 },
	{ CCI_REG16(0x602a), 0x3b32 },
	{ CCI_REG16(0x6f12), 0x0070 },
	{ CCI_REG16(0x602a), 0x4c28 },
	{ CCI_REG16(0x6f12), 0x1033 },
	{ CCI_REG16(0x6f12), 0x3333 },
	{ CCI_REG16(0x6f12), 0x3333 },
	{ CCI_REG16(0x6f12), 0x3300 },
	{ CCI_REG16(0x602a), 0x4c32 },
	{ CCI_REG16(0x6f12), 0x1919 },
	{ CCI_REG16(0x6f12), 0x1919 },
	{ CCI_REG16(0x6f12), 0x1919 },
	{ CCI_REG16(0x602a), 0x4c3a },
	{ CCI_REG16(0x6f12), 0x10cc },
	{ CCI_REG16(0x6f12), 0xcccc },
	{ CCI_REG16(0x6f12), 0xcccc },
	{ CCI_REG16(0x6f12), 0xcc00 },
	{ CCI_REG16(0x602a), 0x4c44 },
	{ CCI_REG16(0x6f12), 0x3333 },
	{ CCI_REG16(0x6f12), 0x3333 },
	{ CCI_REG16(0x6f12), 0x3333 },
	{ CCI_REG16(0x602a), 0x4c4c },
	{ CCI_REG16(0x6f12), 0x1066 },
	{ CCI_REG16(0x6f12), 0x6666 },
	{ CCI_REG16(0x6f12), 0x6666 },
	{ CCI_REG16(0x6f12), 0x6600 },
	{ CCI_REG16(0x602a), 0x4c56 },
	{ CCI_REG16(0x6f12), 0x2222 },
	{ CCI_REG16(0x6f12), 0x2222 },
	{ CCI_REG16(0x6f12), 0x2222 },
	{ CCI_REG16(0x602a), 0x3e06 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x3e0a },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x3e2e },
	{ CCI_REG16(0x6f12), 0x0060 },
	{ CCI_REG16(0x602a), 0x37fe },
	{ CCI_REG16(0x6f12), 0x0001 },
	{ CCI_REG16(0x6f12), 0x0001 },
	{ CCI_REG16(0x6f12), 0x0001 },
	{ CCI_REG16(0x6f12), 0x0001 },
	{ CCI_REG16(0x602a), 0x3e0e },
	{ CCI_REG16(0x6f12), 0x0019 },
	{ CCI_REG16(0x602a), 0x3e12 },
	{ CCI_REG16(0x6f12), 0x00fe },
	{ CCI_REG16(0x602a), 0x3e16 },
	{ CCI_REG16(0x6f12), 0x0019 },
	{ CCI_REG16(0x602a), 0x3e1a },
	{ CCI_REG16(0x6f12), 0x00fe },
	{ CCI_REG16(0x602a), 0x3e1e },
	{ CCI_REG16(0x6f12), 0x001e },
	{ CCI_REG16(0x602a), 0x3e22 },
	{ CCI_REG16(0x6f12), 0x00ff },
	{ CCI_REG16(0x602a), 0x3e26 },
	{ CCI_REG16(0x6f12), 0x0014 },
	{ CCI_REG16(0x602a), 0x3e2a },
	{ CCI_REG16(0x6f12), 0x00da },
	{ CCI_REG16(0x602a), 0x3cb2 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x3ba2 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x4c5e },
	{ CCI_REG16(0x6f12), 0x4078 },
	{ CCI_REG16(0x6f12), 0x785e },
	{ CCI_REG16(0x6f12), 0x4236 },
	{ CCI_REG16(0x6f12), 0x3601 },
	{ CCI_REG16(0x602a), 0x4c68 },
	{ CCI_REG16(0x6f12), 0x7878 },
	{ CCI_REG16(0x6f12), 0x5e42 },
	{ CCI_REG16(0x6f12), 0x3636 },
	{ CCI_REG16(0x602a), 0x4c70 },
	{ CCI_REG16(0x6f12), 0x405a },
	{ CCI_REG16(0x6f12), 0x5a78 },
	{ CCI_REG16(0x6f12), 0x96b4 },
	{ CCI_REG16(0x6f12), 0xb401 },
	{ CCI_REG16(0x602a), 0x4c7a },
	{ CCI_REG16(0x6f12), 0x6464 },
	{ CCI_REG16(0x6f12), 0x85a7 },
	{ CCI_REG16(0x602a), 0x4c82 },
	{ CCI_REG16(0x6f12), 0x4053 },
	{ CCI_REG16(0x6f12), 0x5370 },
	{ CCI_REG16(0x6f12), 0x8ba7 },
	{ CCI_REG16(0x6f12), 0xa701 },
	{ CCI_REG16(0x602a), 0x4c8c },
	{ CCI_REG16(0x6f12), 0x5353 },
	{ CCI_REG16(0x6f12), 0x708b },
	{ CCI_REG16(0x6f12), 0xa7a7 },
	{ CCI_REG16(0x602a), 0x4c94 },
	{ CCI_REG16(0x6f12), 0x4064 },
	{ CCI_REG16(0x6f12), 0x6486 },
	{ CCI_REG16(0x6f12), 0xa7c8 },
	{ CCI_REG16(0x6f12), 0xc801 },
	{ CCI_REG16(0x602a), 0x4c9e },
	{ CCI_REG16(0x6f12), 0x1414 },
	{ CCI_REG16(0x6f12), 0x1b21 },
	{ CCI_REG16(0x6f12), 0x2828 },
	{ CCI_REG16(0x602a), 0x4ca6 },
	{ CCI_REG16(0x6f12), 0x4014 },
	{ CCI_REG16(0x6f12), 0x141b },
	{ CCI_REG16(0x6f12), 0x2128 },
	{ CCI_REG16(0x6f12), 0x2801 },
	{ CCI_REG16(0x602a), 0x4cb0 },
	{ CCI_REG16(0x6f12), 0x1b1b },
	{ CCI_REG16(0x6f12), 0x232d },
	{ CCI_REG16(0x6f12), 0x3636 },
	{ CCI_REG16(0x602a), 0x4cb8 },
	{ CCI_REG16(0x6f12), 0x403c },
	{ CCI_REG16(0x6f12), 0x3c50 },
	{ CCI_REG16(0x6f12), 0x6478 },
	{ CCI_REG16(0x6f12), 0x7801 },
	{ CCI_REG16(0x602a), 0x4cc2 },
	{ CCI_REG16(0x6f12), 0x3c3c },
	{ CCI_REG16(0x6f12), 0x5064 },
	{ CCI_REG16(0x6f12), 0x7878 },
	{ CCI_REG16(0x602a), 0x3da6 },
	{ CCI_REG16(0x6f12), 0x0035 },
	{ CCI_REG16(0x602a), 0x3daa },
	{ CCI_REG16(0x6f12), 0x0028 },
	{ CCI_REG16(0x602a), 0x3db0 },
	{ CCI_REG16(0x6f12), 0x01ab },
	{ CCI_REG16(0x6f12), 0x0001 },
	{ CCI_REG16(0x6f12), 0x01ac },
	{ CCI_REG16(0x6f12), 0x0050 },
	{ CCI_REG16(0x6f12), 0x01ad },
	{ CCI_REG16(0x6f12), 0x0064 },
	{ CCI_REG16(0x6f12), 0x01ae },
	{ CCI_REG16(0x6f12), 0x0064 },
	{ CCI_REG16(0x6f12), 0x01af },
	{ CCI_REG16(0x6f12), 0x00c8 },
	{ CCI_REG16(0x6f12), 0x01b0 },
	{ CCI_REG16(0x6f12), 0x00c8 },
	{ CCI_REG16(0x602a), 0x3dd4 },
	{ CCI_REG16(0x6f12), 0x01b4 },
	{ CCI_REG16(0x6f12), 0x0032 },
	{ CCI_REG16(0x6f12), 0x01b5 },
	{ CCI_REG16(0x6f12), 0x0050 },
	{ CCI_REG16(0x6f12), 0x01b6 },
	{ CCI_REG16(0x6f12), 0x0050 },
	{ CCI_REG16(0x6f12), 0x01b7 },
	{ CCI_REG16(0x6f12), 0x00c8 },
	{ CCI_REG16(0x6f12), 0x01b8 },
	{ CCI_REG16(0x6f12), 0x00c8 },
	{ CCI_REG16(0x6f12), 0x01b9 },
	{ CCI_REG16(0x6f12), 0x0081 },
	{ CCI_REG16(0x6028), 0x4000 },
	{ CCI_REG16(0xf452), 0x000d },
};

/* 3280x2464 2x2 Tetracell-binned 10-bit Bayer, 4-lane MIPI D-PHY @ 864 Mbps/lane (432 MHz), 30 fps */
static const struct cci_reg_sequence s5kgd1sp_mode_3280x2464_regs[] = {
	{ CCI_REG16(0x6028), 0x4000 },
	{ CCI_REG16(0x6214), 0xf9f0 },
	{ CCI_REG16(0x6218), 0xe150 },
	{ CCI_REG16(0x6242), 0x0e00 },
	{ CCI_REG16(0x6028), 0x2000 },
	{ CCI_REG16(0x602a), 0x12f2 },
	{ CCI_REG16(0x6f12), 0x0d10 },
	{ CCI_REG16(0x6f12), 0x0a18 },
	{ CCI_REG16(0x6f12), 0x19b0 },
	{ CCI_REG16(0x6f12), 0x1350 },
	{ CCI_REG16(0x602a), 0x1eb6 },
	{ CCI_REG16(0x6f12), 0x0206 },
	{ CCI_REG16(0x602a), 0x3770 },
	{ CCI_REG16(0x6f12), 0x0100 },
	{ CCI_REG16(0x602a), 0x1eb8 },
	{ CCI_REG16(0x6f12), 0x0301 },
	{ CCI_REG16(0x602a), 0x131e },
	{ CCI_REG16(0x6f12), 0x0100 },
	{ CCI_REG16(0x602a), 0x3dea },
	{ CCI_REG16(0x6f12), 0x0081 },
	{ CCI_REG16(0x602a), 0x11a6 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x6f12), 0x0004 },
	{ CCI_REG16(0x602a), 0x11ae },
	{ CCI_REG16(0x6f12), 0x0003 },
	{ CCI_REG16(0x602a), 0x13fc },
	{ CCI_REG16(0x6f12), 0x0044 },
	{ CCI_REG16(0x6f12), 0x0064 },
	{ CCI_REG16(0x6f12), 0x0044 },
	{ CCI_REG16(0x602a), 0x3302 },
	{ CCI_REG16(0x6f12), 0x0100 },
	{ CCI_REG16(0x6f12), 0x0100 },
	{ CCI_REG16(0x6f12), 0x0001 },
	{ CCI_REG16(0x602a), 0x27d2 },
	{ CCI_REG16(0x6f12), 0x0203 },
	{ CCI_REG16(0x602a), 0x1ec8 },
	{ CCI_REG16(0x6f12), 0x0503 },
	{ CCI_REG16(0x6f12), 0x0504 },
	{ CCI_REG16(0x602a), 0x1ed2 },
	{ CCI_REG16(0x6f12), 0x080f },
	{ CCI_REG16(0x602a), 0x1ed6 },
	{ CCI_REG16(0x6f12), 0x0307 },
	{ CCI_REG16(0x602a), 0x123c },
	{ CCI_REG16(0x6f12), 0x0009 },
	{ CCI_REG16(0x602a), 0x21be },
	{ CCI_REG16(0x6f12), 0x04d2 },
	{ CCI_REG16(0x6f12), 0x41a6 },
	{ CCI_REG16(0x602a), 0x145c },
	{ CCI_REG16(0x6f12), 0x0035 },
	{ CCI_REG16(0x6f12), 0x0049 },
	{ CCI_REG16(0x6f12), 0x0035 },
	{ CCI_REG16(0x602a), 0x140e },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x6f12), 0x0001 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x6028), 0x4000 },
	{ CCI_REG16(0xf466), 0x0e0d },
	{ CCI_REG16(0x0344), 0x0008 },
	{ CCI_REG16(0x0346), 0x0000 },
	{ CCI_REG16(0x0348), 0x19a7 },
	{ CCI_REG16(0x034a), 0x134e },
	{ CCI_REG16(0x034c), 0x0cd0 },
	{ CCI_REG16(0x034e), 0x09a0 },
	{ CCI_REG16(0x0350), 0x0000 },
	{ CCI_REG16(0x0352), 0x0004 },
	{ CCI_REG16(0x0900), 0x0112 },
	{ CCI_REG16(0x0380), 0x0001 },
	{ CCI_REG16(0x0382), 0x0001 },
	{ CCI_REG16(0x0384), 0x0002 },
	{ CCI_REG16(0x0386), 0x0002 },
	{ CCI_REG16(0x0400), 0x2010 },
	{ CCI_REG16(0x0404), 0x1000 },
	{ CCI_REG16(0x0402), 0x1010 },
	{ CCI_REG16(0x0114), 0x0300 },
	{ CCI_REG16(0x0116), 0x3000 },
	{ CCI_REG16(0x0110), 0x1002 },
	{ CCI_REG16(0x011c), 0x0100 },
	{ CCI_REG16(0x0136), 0x1800 },
	{ CCI_REG16(0x0300), 0x0002 },
	{ CCI_REG16(0x0302), 0x0003 },
	{ CCI_REG16(0x0304), 0x0004 },
	{ CCI_REG16(0x0306), 0x011e },
	{ CCI_REG16(0x0308), 0x0008 },
	{ CCI_REG16(0x030a), 0x0002 },
	{ CCI_REG16(0x030c), 0x0000 },
	{ CCI_REG16(0x030e), 0x0004 },
	{ CCI_REG16(0x0310), 0x0120 },
	{ CCI_REG16(0x0312), 0x0002 },
	{ CCI_REG16(0x0340), 0x0a40 },
	{ CCI_REG16(0x0342), 0x38c0 },
	{ CCI_REG16(0x0202), 0x0100 },
	{ CCI_REG16(0x0200), 0x0100 },
	{ CCI_REG16(0x022c), 0x0100 },
	{ CCI_REG16(0x0226), 0x0100 },
	{ CCI_REG16(0x021e), 0x0000 },
	{ CCI_REG16(0x6028), 0x2000 },
	{ CCI_REG16(0x602a), 0x3020 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x6028), 0x4000 },
	{ CCI_REG16(0x0b00), 0x0080 },
	{ CCI_REG16(0x0b08), 0x0000 },
	{ CCI_REG16(0x0d00), 0x0000 },
	{ CCI_REG16(0x0d02), 0x0000 },
	{ CCI_REG16(0x0d04), 0x0000 },
};

static const struct s5kgd1sp_mode s5kgd1sp_supported_modes[] = {
	{
		.width = 3280,
		.height = 2464,
		.crop = {
			.left = 0,
			.top = 0,
			.width = 6560,
			.height = 4928,
		},
		.fll_def = 2624,
		.llp = 14528,
		.link_freq_index = 0,
		.pixel_rate = 345600000ULL,
		.reg_list = {
			.num_of_regs = ARRAY_SIZE(s5kgd1sp_mode_3280x2464_regs),
			.regs = s5kgd1sp_mode_3280x2464_regs,
		},
	},
};

static inline struct s5kgd1sp *to_s5kgd1sp(struct v4l2_subdev *sd)
{
	return container_of(sd, struct s5kgd1sp, sd);
}

static u32 s5kgd1sp_get_format_code(struct s5kgd1sp *s5kgd1sp)
{
	unsigned int idx = 0;

	if (s5kgd1sp->hflip && s5kgd1sp->hflip->val)
		idx |= 1;
	if (s5kgd1sp->vflip && s5kgd1sp->vflip->val)
		idx |= 2;

	return s5kgd1sp_mbus_codes[idx];
}

static int s5kgd1sp_set_ctrl(struct v4l2_ctrl *ctrl)
{
	struct s5kgd1sp *s5kgd1sp = container_of(ctrl->handler,
						 struct s5kgd1sp, ctrl_handler);
	const struct v4l2_mbus_framefmt *format;
	struct v4l2_subdev_state *state;
	int ret = 0;

	state = v4l2_subdev_get_locked_active_state(&s5kgd1sp->sd);
	format = v4l2_subdev_state_get_format(state, 0);

	if (ctrl->id == V4L2_CID_VBLANK) {
		int exposure_max = format->height + ctrl->val -
				   S5KGD1SP_EXPOSURE_MARGIN;
		int exposure_val = clamp(s5kgd1sp->exposure->val,
					 S5KGD1SP_EXPOSURE_MIN, exposure_max);

		__v4l2_ctrl_modify_range(s5kgd1sp->exposure,
					 S5KGD1SP_EXPOSURE_MIN,
					 exposure_max, S5KGD1SP_EXPOSURE_STEP,
					 exposure_val);
	}

	if (!pm_runtime_get_if_in_use(s5kgd1sp->dev))
		return 0;

	switch (ctrl->id) {
	case V4L2_CID_ANALOGUE_GAIN:
		cci_write(s5kgd1sp->regmap, S5KGD1SP_REG_ANALOG_GAIN,
			  ctrl->val, &ret);
		break;
	case V4L2_CID_EXPOSURE:
		cci_write(s5kgd1sp->regmap, S5KGD1SP_REG_EXPOSURE,
			  ctrl->val, &ret);
		break;
	case V4L2_CID_DIGITAL_GAIN:
		cci_write(s5kgd1sp->regmap, S5KGD1SP_REG_DIG_GAIN_GLOBAL,
			  ctrl->val, &ret);
		break;
	case V4L2_CID_VBLANK:
		cci_write(s5kgd1sp->regmap, S5KGD1SP_REG_FLL,
			  format->height + ctrl->val, &ret);
		break;
	case V4L2_CID_HFLIP:
	case V4L2_CID_VFLIP:
		cci_write(s5kgd1sp->regmap, S5KGD1SP_REG_ORIENTATION,
			  (s5kgd1sp->vflip->val << 1) | s5kgd1sp->hflip->val,
			  &ret);
		break;
	case V4L2_CID_TEST_PATTERN:
		cci_write(s5kgd1sp->regmap, S5KGD1SP_REG_TEST_PATTERN,
			  ctrl->val, &ret);
		break;
	default:
		ret = -EINVAL;
		break;
	}

	pm_runtime_put(s5kgd1sp->dev);
	return ret;
}

static const struct v4l2_ctrl_ops s5kgd1sp_ctrl_ops = {
	.s_ctrl = s5kgd1sp_set_ctrl,
};

static void s5kgd1sp_update_pad_format(struct s5kgd1sp *s5kgd1sp,
				       const struct s5kgd1sp_mode *mode,
				       struct v4l2_mbus_framefmt *fmt)
{
	fmt->width = mode->width;
	fmt->height = mode->height;
	fmt->code = s5kgd1sp_get_format_code(s5kgd1sp);
	fmt->field = V4L2_FIELD_NONE;
	fmt->colorspace = V4L2_COLORSPACE_RAW;
	fmt->ycbcr_enc = V4L2_YCBCR_ENC_DEFAULT;
	fmt->quantization = V4L2_QUANTIZATION_FULL_RANGE;
	fmt->xfer_func = V4L2_XFER_FUNC_NONE;
}

static int s5kgd1sp_init_state(struct v4l2_subdev *sd,
			       struct v4l2_subdev_state *state)
{
	struct s5kgd1sp *s5kgd1sp = to_s5kgd1sp(sd);
	const struct s5kgd1sp_mode *mode = &s5kgd1sp_supported_modes[0];
	struct v4l2_mbus_framefmt *fmt = v4l2_subdev_state_get_format(state, 0);
	struct v4l2_rect *crop = v4l2_subdev_state_get_crop(state, 0);

	s5kgd1sp_update_pad_format(s5kgd1sp, mode, fmt);
	*crop = mode->crop;

	return 0;
}

static int s5kgd1sp_enum_mbus_code(struct v4l2_subdev *sd,
				   struct v4l2_subdev_state *state,
				   struct v4l2_subdev_mbus_code_enum *code)
{
	struct s5kgd1sp *s5kgd1sp = to_s5kgd1sp(sd);

	if (code->index > 0)
		return -EINVAL;

	code->code = s5kgd1sp_get_format_code(s5kgd1sp);
	return 0;
}

static int s5kgd1sp_enum_frame_size(struct v4l2_subdev *sd,
				    struct v4l2_subdev_state *state,
				    struct v4l2_subdev_frame_size_enum *fse)
{
	struct s5kgd1sp *s5kgd1sp = to_s5kgd1sp(sd);

	if (fse->index >= ARRAY_SIZE(s5kgd1sp_supported_modes))
		return -EINVAL;

	if (fse->code != s5kgd1sp_get_format_code(s5kgd1sp))
		return -EINVAL;

	fse->min_width = s5kgd1sp_supported_modes[fse->index].width;
	fse->max_width = fse->min_width;
	fse->min_height = s5kgd1sp_supported_modes[fse->index].height;
	fse->max_height = fse->min_height;

	return 0;
}

static int s5kgd1sp_set_pad_format(struct v4l2_subdev *sd,
				   struct v4l2_subdev_state *state,
				   struct v4l2_subdev_format *fmt)
{
	struct s5kgd1sp *s5kgd1sp = to_s5kgd1sp(sd);
	const struct s5kgd1sp_mode *mode;
	struct v4l2_mbus_framefmt *framefmt;
	struct v4l2_rect *crop;
	s64 hblank, vblank, exposure_max;

	mode = v4l2_find_nearest_size(s5kgd1sp_supported_modes,
				      ARRAY_SIZE(s5kgd1sp_supported_modes),
				      width, height,
				      fmt->format.width, fmt->format.height);

	s5kgd1sp_update_pad_format(s5kgd1sp, mode, &fmt->format);

	framefmt = v4l2_subdev_state_get_format(state, fmt->pad);
	*framefmt = fmt->format;

	crop = v4l2_subdev_state_get_crop(state, fmt->pad);
	*crop = mode->crop;

	if (fmt->which == V4L2_SUBDEV_FORMAT_ACTIVE) {
		__v4l2_ctrl_s_ctrl(s5kgd1sp->link_freq, mode->link_freq_index);
		__v4l2_ctrl_s_ctrl_int64(s5kgd1sp->pixel_rate, mode->pixel_rate);

		hblank = mode->llp - mode->width;
		__v4l2_ctrl_modify_range(s5kgd1sp->hblank, hblank, hblank,
					 1, hblank);

		vblank = mode->fll_def - mode->height;
		__v4l2_ctrl_modify_range(s5kgd1sp->vblank, S5KGD1SP_VBLANK_MIN,
					 S5KGD1SP_FLL_MAX - mode->height,
					 1, vblank);
		__v4l2_ctrl_s_ctrl(s5kgd1sp->vblank, vblank);

		exposure_max = mode->fll_def - S5KGD1SP_EXPOSURE_MARGIN;
		__v4l2_ctrl_modify_range(s5kgd1sp->exposure,
					 S5KGD1SP_EXPOSURE_MIN, exposure_max,
					 S5KGD1SP_EXPOSURE_STEP,
					 min_t(s64, exposure_max, 0x0100));
	}

	return 0;
}

static int s5kgd1sp_get_selection(struct v4l2_subdev *sd,
				  struct v4l2_subdev_state *state,
				  struct v4l2_subdev_selection *sel)
{
	switch (sel->target) {
	case V4L2_SEL_TGT_CROP:
		sel->r = *v4l2_subdev_state_get_crop(state, 0);
		return 0;
	case V4L2_SEL_TGT_NATIVE_SIZE:
	case V4L2_SEL_TGT_CROP_DEFAULT:
	case V4L2_SEL_TGT_CROP_BOUNDS:
		sel->r.top = S5KGD1SP_PIXEL_ARRAY_TOP;
		sel->r.left = S5KGD1SP_PIXEL_ARRAY_LEFT;
		sel->r.width = S5KGD1SP_PIXEL_ARRAY_WIDTH;
		sel->r.height = S5KGD1SP_PIXEL_ARRAY_HEIGHT;
		return 0;
	default:
		return -EINVAL;
	}
}

static int s5kgd1sp_sensor_init_preamble(struct s5kgd1sp *s5kgd1sp)
{
	int ret = 0;

	/* Samsung S5KGD1SP T&P unlock and software reset sequence */
	cci_write(s5kgd1sp->regmap, CCI_REG16(0x0100), 0x0000, &ret);
	cci_write(s5kgd1sp->regmap, S5KGD1SP_REG_PAGE_SEL,
		  S5KGD1SP_PAGE_DIRECT, &ret);
	cci_write(s5kgd1sp->regmap, CCI_REG16(0x0000), 0x0010, &ret);
	cci_write(s5kgd1sp->regmap, CCI_REG16(0x0000), S5KGD1SP_CHIP_ID, &ret);
	cci_write(s5kgd1sp->regmap, CCI_REG16(0x6010), 0x0001, &ret);
	if (ret)
		return ret;

	usleep_range(14000, 16000);
	return 0;
}

static int s5kgd1sp_enable_streams(struct v4l2_subdev *sd,
				   struct v4l2_subdev_state *state, u32 pad,
				   u64 streams_mask)
{
	struct s5kgd1sp *s5kgd1sp = to_s5kgd1sp(sd);
	const struct v4l2_mbus_framefmt *fmt =
		v4l2_subdev_state_get_format(state, 0);
	const struct s5kgd1sp_mode *mode;
	int ret;

	mode = v4l2_find_nearest_size(s5kgd1sp_supported_modes,
				      ARRAY_SIZE(s5kgd1sp_supported_modes),
				      width, height, fmt->width, fmt->height);

	ret = pm_runtime_resume_and_get(s5kgd1sp->dev);
	if (ret)
		return ret;

	ret = s5kgd1sp_sensor_init_preamble(s5kgd1sp);
	if (ret) {
		dev_err(s5kgd1sp->dev, "failed sensor preamble: %d\n", ret);
		goto err_pm;
	}

	ret = cci_multi_reg_write(s5kgd1sp->regmap, s5kgd1sp_init_regs,
				  ARRAY_SIZE(s5kgd1sp_init_regs), NULL);
	if (ret) {
		dev_err(s5kgd1sp->dev, "failed global init regs: %d\n", ret);
		goto err_pm;
	}

	ret = cci_multi_reg_write(s5kgd1sp->regmap, mode->reg_list.regs,
				  mode->reg_list.num_of_regs, NULL);
	if (ret) {
		dev_err(s5kgd1sp->dev, "failed mode %ux%u regs: %d\n",
			mode->width, mode->height, ret);
		goto err_pm;
	}

	ret = cci_write(s5kgd1sp->regmap, S5KGD1SP_REG_PAGE_SEL,
			S5KGD1SP_PAGE_DIRECT, NULL);
	if (ret)
		goto err_pm;

	ret = __v4l2_ctrl_handler_setup(&s5kgd1sp->ctrl_handler);
	if (ret)
		goto err_pm;

	ret = cci_write(s5kgd1sp->regmap, S5KGD1SP_REG_MODE_SELECT,
			S5KGD1SP_MODE_STREAMING, NULL);
	if (ret) {
		dev_err(s5kgd1sp->dev, "failed to start streaming: %d\n", ret);
		goto err_pm;
	}

	return 0;

err_pm:
	pm_runtime_put_autosuspend(s5kgd1sp->dev);
	return ret;
}

static int s5kgd1sp_disable_streams(struct v4l2_subdev *sd,
				    struct v4l2_subdev_state *state, u32 pad,
				    u64 streams_mask)
{
	struct s5kgd1sp *s5kgd1sp = to_s5kgd1sp(sd);
	u64 frame_cnt = 0;
	int i, ret;

	ret = cci_write(s5kgd1sp->regmap, S5KGD1SP_REG_MODE_SELECT,
			S5KGD1SP_MODE_STANDBY, NULL);
	if (ret)
		dev_err(s5kgd1sp->dev, "failed to stop streaming: %d\n", ret);

	for (i = 0; i < 50; i++) {
		if (!cci_read(s5kgd1sp->regmap, S5KGD1SP_REG_FRAME_COUNT,
			      &frame_cnt, NULL) && frame_cnt == 0xff)
			break;
		usleep_range(1000, 1500);
	}

	pm_runtime_put_autosuspend(s5kgd1sp->dev);
	return ret;
}

static const struct v4l2_subdev_video_ops s5kgd1sp_video_ops = {
	.s_stream = v4l2_subdev_s_stream_helper,
};

static const struct v4l2_subdev_pad_ops s5kgd1sp_pad_ops = {
	.enum_mbus_code = s5kgd1sp_enum_mbus_code,
	.enum_frame_size = s5kgd1sp_enum_frame_size,
	.get_fmt = v4l2_subdev_get_fmt,
	.set_fmt = s5kgd1sp_set_pad_format,
	.get_selection = s5kgd1sp_get_selection,
	.enable_streams = s5kgd1sp_enable_streams,
	.disable_streams = s5kgd1sp_disable_streams,
};

static const struct v4l2_subdev_core_ops s5kgd1sp_core_ops = {
	.subscribe_event = v4l2_ctrl_subdev_subscribe_event,
	.unsubscribe_event = v4l2_event_subdev_unsubscribe,
};

static const struct v4l2_subdev_ops s5kgd1sp_subdev_ops = {
	.core = &s5kgd1sp_core_ops,
	.video = &s5kgd1sp_video_ops,
	.pad = &s5kgd1sp_pad_ops,
};

static const struct v4l2_subdev_internal_ops s5kgd1sp_internal_ops = {
	.init_state = s5kgd1sp_init_state,
};

static int s5kgd1sp_power_on(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct s5kgd1sp *s5kgd1sp = to_s5kgd1sp(sd);
	int ret;

	gpiod_set_value_cansleep(s5kgd1sp->reset_gpio, 1);

	ret = regulator_bulk_enable(ARRAY_SIZE(s5kgd1sp_supplies),
				    s5kgd1sp->supplies);
	if (ret) {
		dev_err(dev, "failed to enable regulators: %d\n", ret);
		return ret;
	}

	usleep_range(2000, 3000);

	ret = clk_prepare_enable(s5kgd1sp->clk);
	if (ret) {
		dev_err(dev, "failed to enable MCLK: %d\n", ret);
		regulator_bulk_disable(ARRAY_SIZE(s5kgd1sp_supplies),
				       s5kgd1sp->supplies);
		return ret;
	}

	usleep_range(1000, 1500);
	gpiod_set_value_cansleep(s5kgd1sp->reset_gpio, 0);
	usleep_range(5000, 7000);

	return 0;
}

static int s5kgd1sp_power_off(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct s5kgd1sp *s5kgd1sp = to_s5kgd1sp(sd);

	gpiod_set_value_cansleep(s5kgd1sp->reset_gpio, 1);
	clk_disable_unprepare(s5kgd1sp->clk);
	regulator_bulk_disable(ARRAY_SIZE(s5kgd1sp_supplies),
			       s5kgd1sp->supplies);

	return 0;
}

static int s5kgd1sp_identify_module(struct s5kgd1sp *s5kgd1sp)
{
	u64 val = 0;
	int ret;

	ret = cci_read(s5kgd1sp->regmap, S5KGD1SP_REG_CHIP_ID, &val, NULL);
	if (ret) {
		dev_err(s5kgd1sp->dev, "failed to read chip id: %d\n", ret);
		return ret;
	}

	if (val != S5KGD1SP_CHIP_ID) {
		dev_err(s5kgd1sp->dev, "chip id mismatch: 0x%04llx != 0x%04x\n",
			val, S5KGD1SP_CHIP_ID);
		return -ENXIO;
	}

	dev_info(s5kgd1sp->dev, "detected s5kgd1sp sensor (chip id 0x%04llx)\n",
		 val);
	return 0;
}

static int s5kgd1sp_init_controls(struct s5kgd1sp *s5kgd1sp)
{
	struct v4l2_ctrl_handler *hdlr = &s5kgd1sp->ctrl_handler;
	const struct s5kgd1sp_mode *mode = &s5kgd1sp_supported_modes[0];
	struct v4l2_fwnode_device_properties props;
	s64 hblank, vblank, exposure_max;
	int ret;

	ret = v4l2_ctrl_handler_init(hdlr, 12);
	if (ret)
		return ret;

	s5kgd1sp->link_freq = v4l2_ctrl_new_int_menu(hdlr, &s5kgd1sp_ctrl_ops,
						     V4L2_CID_LINK_FREQ,
						     ARRAY_SIZE(s5kgd1sp_link_freq_menu) - 1,
						     0, s5kgd1sp_link_freq_menu);
	if (s5kgd1sp->link_freq)
		s5kgd1sp->link_freq->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	s5kgd1sp->pixel_rate = v4l2_ctrl_new_std(hdlr, &s5kgd1sp_ctrl_ops,
						 V4L2_CID_PIXEL_RATE,
						 mode->pixel_rate,
						 mode->pixel_rate, 1,
						 mode->pixel_rate);

	hblank = mode->llp - mode->width;
	s5kgd1sp->hblank = v4l2_ctrl_new_std(hdlr, &s5kgd1sp_ctrl_ops,
					     V4L2_CID_HBLANK, hblank, hblank,
					     1, hblank);
	if (s5kgd1sp->hblank)
		s5kgd1sp->hblank->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	vblank = mode->fll_def - mode->height;
	s5kgd1sp->vblank = v4l2_ctrl_new_std(hdlr, &s5kgd1sp_ctrl_ops,
					     V4L2_CID_VBLANK,
					     S5KGD1SP_VBLANK_MIN,
					     S5KGD1SP_FLL_MAX - mode->height,
					     1, vblank);

	exposure_max = mode->fll_def - S5KGD1SP_EXPOSURE_MARGIN;
	s5kgd1sp->exposure = v4l2_ctrl_new_std(hdlr, &s5kgd1sp_ctrl_ops,
					       V4L2_CID_EXPOSURE,
					       S5KGD1SP_EXPOSURE_MIN,
					       exposure_max,
					       S5KGD1SP_EXPOSURE_STEP,
					       0x0100);

	v4l2_ctrl_new_std(hdlr, &s5kgd1sp_ctrl_ops, V4L2_CID_ANALOGUE_GAIN,
			  S5KGD1SP_ANA_GAIN_MIN, S5KGD1SP_ANA_GAIN_MAX,
			  S5KGD1SP_ANA_GAIN_STEP, S5KGD1SP_ANA_GAIN_DEFAULT);

	v4l2_ctrl_new_std(hdlr, &s5kgd1sp_ctrl_ops, V4L2_CID_DIGITAL_GAIN,
			  S5KGD1SP_DGTL_GAIN_MIN, S5KGD1SP_DGTL_GAIN_MAX,
			  S5KGD1SP_DGTL_GAIN_STEP, S5KGD1SP_DGTL_GAIN_DEFAULT);

	s5kgd1sp->hflip = v4l2_ctrl_new_std(hdlr, &s5kgd1sp_ctrl_ops,
					    V4L2_CID_HFLIP, 0, 1, 1, 0);
	if (s5kgd1sp->hflip)
		s5kgd1sp->hflip->flags |= V4L2_CTRL_FLAG_MODIFY_LAYOUT;

	s5kgd1sp->vflip = v4l2_ctrl_new_std(hdlr, &s5kgd1sp_ctrl_ops,
					    V4L2_CID_VFLIP, 0, 1, 1, 0);
	if (s5kgd1sp->vflip)
		s5kgd1sp->vflip->flags |= V4L2_CTRL_FLAG_MODIFY_LAYOUT;

	v4l2_ctrl_new_std_menu_items(hdlr, &s5kgd1sp_ctrl_ops,
				     V4L2_CID_TEST_PATTERN,
				     ARRAY_SIZE(s5kgd1sp_test_pattern_menu) - 1,
				     0, 0, s5kgd1sp_test_pattern_menu);

	if (hdlr->error) {
		ret = hdlr->error;
		goto err_free;
	}

	ret = v4l2_fwnode_device_parse(s5kgd1sp->dev, &props);
	if (ret)
		goto err_free;

	ret = v4l2_ctrl_new_fwnode_properties(hdlr, &s5kgd1sp_ctrl_ops, &props);
	if (ret)
		goto err_free;

	s5kgd1sp->sd.ctrl_handler = hdlr;
	return 0;

err_free:
	v4l2_ctrl_handler_free(hdlr);
	return ret;
}

static int s5kgd1sp_check_hwcfg(struct device *dev)
{
	struct fwnode_handle *ep;
	struct v4l2_fwnode_endpoint bus_cfg = {
		.bus_type = V4L2_MBUS_CSI2_DPHY,
	};
	unsigned long link_freq_bitmap;
	int ret;

	ep = fwnode_graph_get_next_endpoint(dev_fwnode(dev), NULL);
	if (!ep)
		return dev_err_probe(dev, -EINVAL, "no endpoint node found\n");

	ret = v4l2_fwnode_endpoint_alloc_parse(ep, &bus_cfg);
	fwnode_handle_put(ep);
	if (ret)
		return ret;

	if (bus_cfg.bus.mipi_csi2.num_data_lanes != S5KGD1SP_DATA_LANES) {
		dev_err(dev, "expected %u D-PHY lanes, got %u\n",
			S5KGD1SP_DATA_LANES,
			bus_cfg.bus.mipi_csi2.num_data_lanes);
		ret = -EINVAL;
		goto out_free;
	}

	ret = v4l2_link_freq_to_bitmap(dev, bus_cfg.link_frequencies,
				       bus_cfg.nr_of_link_frequencies,
				       s5kgd1sp_link_freq_menu,
				       ARRAY_SIZE(s5kgd1sp_link_freq_menu),
				       &link_freq_bitmap);

out_free:
	v4l2_fwnode_endpoint_free(&bus_cfg);
	return ret;
}

static int s5kgd1sp_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct s5kgd1sp *s5kgd1sp;
	unsigned long freq;
	int ret;

	s5kgd1sp = devm_kzalloc(dev, sizeof(*s5kgd1sp), GFP_KERNEL);
	if (!s5kgd1sp)
		return -ENOMEM;

	s5kgd1sp->dev = dev;
	v4l2_i2c_subdev_init(&s5kgd1sp->sd, client, &s5kgd1sp_subdev_ops);

	ret = s5kgd1sp_check_hwcfg(dev);
	if (ret)
		return ret;

	s5kgd1sp->regmap = devm_cci_regmap_init_i2c(client, 16);
	if (IS_ERR(s5kgd1sp->regmap))
		return dev_err_probe(dev, PTR_ERR(s5kgd1sp->regmap),
				     "failed to init CCI regmap\n");

	s5kgd1sp->clk = devm_v4l2_sensor_clk_get(dev, NULL);
	if (IS_ERR(s5kgd1sp->clk))
		return dev_err_probe(dev, PTR_ERR(s5kgd1sp->clk),
				     "failed to get MCLK\n");

	freq = clk_get_rate(s5kgd1sp->clk);
	if (freq != S5KGD1SP_EXT_CLK_HZ)
		return dev_err_probe(dev, -EINVAL,
				     "unsupported MCLK rate %lu Hz (need 24 MHz)\n",
				     freq);

	s5kgd1sp->reset_gpio = devm_gpiod_get_optional(dev, "reset",
						       GPIOD_OUT_HIGH);
	if (IS_ERR(s5kgd1sp->reset_gpio))
		return dev_err_probe(dev, PTR_ERR(s5kgd1sp->reset_gpio),
				     "failed to get reset GPIO\n");

	ret = devm_regulator_bulk_get_const(dev, ARRAY_SIZE(s5kgd1sp_supplies),
					    s5kgd1sp_supplies,
					    &s5kgd1sp->supplies);
	if (ret)
		return dev_err_probe(dev, ret, "failed to get regulators\n");

	ret = s5kgd1sp_power_on(dev);
	if (ret)
		return ret;

	ret = s5kgd1sp_identify_module(s5kgd1sp);
	if (ret)
		goto err_power_off;

	ret = s5kgd1sp_init_controls(s5kgd1sp);
	if (ret)
		goto err_power_off;

	s5kgd1sp->sd.internal_ops = &s5kgd1sp_internal_ops;
	s5kgd1sp->sd.flags |= V4L2_SUBDEV_FL_HAS_DEVNODE |
			      V4L2_SUBDEV_FL_HAS_EVENTS;
	s5kgd1sp->sd.entity.function = MEDIA_ENT_F_CAM_SENSOR;
	s5kgd1sp->pad.flags = MEDIA_PAD_FL_SOURCE;

	ret = media_entity_pads_init(&s5kgd1sp->sd.entity, 1, &s5kgd1sp->pad);
	if (ret)
		goto err_free_ctrl;

	s5kgd1sp->sd.state_lock = s5kgd1sp->ctrl_handler.lock;
	ret = v4l2_subdev_init_finalize(&s5kgd1sp->sd);
	if (ret)
		goto err_clean_entity;

	pm_runtime_set_active(dev);
	pm_runtime_enable(dev);
	pm_runtime_set_autosuspend_delay(dev, 1000);
	pm_runtime_use_autosuspend(dev);

	ret = v4l2_async_register_subdev_sensor(&s5kgd1sp->sd);
	if (ret) {
		dev_err(dev, "failed to register V4L2 subdev: %d\n", ret);
		goto err_pm;
	}

	pm_runtime_idle(dev);
	return 0;

err_pm:
	pm_runtime_disable(dev);
	pm_runtime_set_suspended(dev);
	v4l2_subdev_cleanup(&s5kgd1sp->sd);
err_clean_entity:
	media_entity_cleanup(&s5kgd1sp->sd.entity);
err_free_ctrl:
	v4l2_ctrl_handler_free(&s5kgd1sp->ctrl_handler);
err_power_off:
	s5kgd1sp_power_off(dev);
	return ret;
}

static void s5kgd1sp_remove(struct i2c_client *client)
{
	struct v4l2_subdev *sd = i2c_get_clientdata(client);
	struct s5kgd1sp *s5kgd1sp = to_s5kgd1sp(sd);

	v4l2_async_unregister_subdev(sd);
	v4l2_subdev_cleanup(sd);
	media_entity_cleanup(&sd->entity);
	v4l2_ctrl_handler_free(&s5kgd1sp->ctrl_handler);

	pm_runtime_disable(&client->dev);
	if (!pm_runtime_status_suspended(&client->dev))
		s5kgd1sp_power_off(&client->dev);
	pm_runtime_set_suspended(&client->dev);
}

static DEFINE_RUNTIME_DEV_PM_OPS(s5kgd1sp_pm_ops, s5kgd1sp_power_off,
				 s5kgd1sp_power_on, NULL);

static const struct of_device_id s5kgd1sp_of_match[] = {
	{ .compatible = "samsung,s5kgd1sp" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, s5kgd1sp_of_match);

static struct i2c_driver s5kgd1sp_i2c_driver = {
	.driver = {
		.name = "s5kgd1sp",
		.pm = pm_ptr(&s5kgd1sp_pm_ops),
		.of_match_table = s5kgd1sp_of_match,
	},
	.probe = s5kgd1sp_probe,
	.remove = s5kgd1sp_remove,
};
module_i2c_driver(s5kgd1sp_i2c_driver);

MODULE_DESCRIPTION("Samsung S5KGD1SP 32 MP MIPI CSI-2 D-PHY image sensor driver");
MODULE_LICENSE("GPL");
