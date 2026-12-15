// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2026 Omnipha
 *
 * Sony IMX350 20 MP (5184x3880) monochrome MIPI CSI-2 image sensor driver.
 *
 * Modeled on drivers/media/i2c/imx355.c using standard Sony SMIA/CCS
 * 16-bit big-endian I2C CCI registers (chip ID 0x0016 = 0x0350):
 *   - 0x0016 (16-bit): CHIP_ID (expected 0x0350)
 *   - 0x0100 (8-bit):  MODE_SELECT (0x00 standby, 0x01 streaming)
 *   - 0x0101 (8-bit):  IMAGE_ORIENTATION (bit 0 H-flip, bit 1 V-flip)
 *   - 0x0104 (8-bit):  GROUPED_PARAMETER_HOLD (0x01 hold, 0x00 release)
 *   - 0x0136 (16-bit): EXCK_FREQ (8.8 MHz fixed-point, 0x1800 = 24 MHz)
 *   - 0x0138 (8-bit):  TEMP_SENS_CTL (0x01 enable on-die temperature sensor)
 *   - 0x0202 (16-bit): COARSE_INTEGRATION_TIME (exposure in lines)
 *   - 0x0204 (16-bit): ANA_GAIN_GLOBAL (0..960, gain = 1024 / (1024 - val))
 *   - 0x020e (16-bit): DIG_GAIN_GLOBAL (8.8 fixed-point, 0x0100 = 1.0x)
 *   - 0x0340 (16-bit): FRM_LENGTH_LINES (FLL)
 *   - 0x0342 (16-bit): LINE_LENGTH_PCK (LLP)
 *   - 0x0600 (16-bit): TEST_PATTERN_MODE (0 disabled, 1 solid, 2 bars, 3 grey bars, 4 PN9)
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

#define IMX350_REG_CHIP_ID		CCI_REG16(0x0016)
#define IMX350_CHIP_ID			0x0350

#define IMX350_REG_MODE_SELECT		CCI_REG8(0x0100)
#define IMX350_MODE_STANDBY		0x00
#define IMX350_MODE_STREAMING		0x01

#define IMX350_REG_ORIENTATION		CCI_REG8(0x0101)
#define IMX350_REG_GROUP_HOLD		CCI_REG8(0x0104)
#define IMX350_REG_TEMP_SENS_CTL	CCI_REG8(0x0138)

/* Exposure control */
#define IMX350_REG_EXPOSURE		CCI_REG16(0x0202)
#define IMX350_EXPOSURE_MIN		1
#define IMX350_EXPOSURE_STEP		1
#define IMX350_EXPOSURE_OFFSET		20

/* Analog gain control: gain = 1024 / (1024 - val) */
#define IMX350_REG_ANALOG_GAIN		CCI_REG16(0x0204)
#define IMX350_ANA_GAIN_MIN		0
#define IMX350_ANA_GAIN_MAX		960
#define IMX350_ANA_GAIN_STEP		1
#define IMX350_ANA_GAIN_DEFAULT		0

/* Digital gain control (8.8 fixed-point, 0x0100 = 1.0x) */
#define IMX350_REG_DIG_GAIN_GLOBAL	CCI_REG16(0x020e)
#define IMX350_DGTL_GAIN_MIN		256
#define IMX350_DGTL_GAIN_MAX		4095
#define IMX350_DGTL_GAIN_STEP		1
#define IMX350_DGTL_GAIN_DEFAULT	256

/* Vertical timing */
#define IMX350_REG_FLL			CCI_REG16(0x0340)
#define IMX350_FLL_MAX			0xffff
#define IMX350_VBLANK_MIN		20

/* Test pattern control (0x0600 high byte 0x00, 0x0601 pattern index) */
#define IMX350_REG_TEST_PATTERN		CCI_REG16(0x0600)

#define IMX350_EXT_CLK_HZ		24000000UL

#define IMX350_PIXEL_ARRAY_TOP		0
#define IMX350_PIXEL_ARRAY_LEFT		0
#define IMX350_PIXEL_ARRAY_WIDTH	5184
#define IMX350_PIXEL_ARRAY_HEIGHT	3880

struct imx350_reg_list {
	u32 num_of_regs;
	const struct cci_reg_sequence *regs;
};

struct imx350_mode {
	u32 width;
	u32 height;
	struct v4l2_rect crop;
	u32 fll_def;
	u32 llp;
	u32 link_freq_index;
	u64 pixel_rate;
	struct imx350_reg_list reg_list;
};

struct imx350 {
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

static const struct regulator_bulk_data imx350_supplies[] = {
	{ .supply = "avdd" },
	{ .supply = "dvdd" },
	{ .supply = "dovdd" },
};

static const s64 imx350_link_freq_menu[] = {
	399000000ULL,	/* Mode 0: 2592x1936 2x2-binned, 798 Mbps/lane (4 lanes) */
	842400000ULL,	/* Mode 1: 5184x3880 full 20 MP, 1684.8 Mbps/lane (4 lanes) */
};

static const char * const imx350_test_pattern_menu[] = {
	"Disabled",
	"Solid Colour",
	"Eight Vertical Colour Bars",
	"Colour Bars With Fade to Grey",
	"Pseudorandom Sequence (PN9)",
};

/* Global initialization sequence (24 MHz EXTCLK = 0x1800, Sony IMX350 AFE/pixel/MIPI tuning) */
static const struct cci_reg_sequence imx350_global_regs[] = {
	{ CCI_REG8(0x0136), 0x18 },
	{ CCI_REG8(0x0137), 0x00 },
	{ CCI_REG8(0x3c7d), 0x28 },
	{ CCI_REG8(0x3c7e), 0x01 },
	{ CCI_REG8(0x3c7f), 0x0c },
	{ CCI_REG8(0x3c07), 0x00 },
	{ CCI_REG8(0x3c08), 0x00 },
	{ CCI_REG8(0x3c09), 0x01 },
	{ CCI_REG8(0x3f7f), 0x01 },
	{ CCI_REG8(0x4430), 0x05 },
	{ CCI_REG8(0x4431), 0xdc },
	{ CCI_REG8(0x5222), 0x02 },
	{ CCI_REG8(0x56b7), 0x74 },
	{ CCI_REG8(0x6204), 0xc6 },
	{ CCI_REG8(0x620e), 0x27 },
	{ CCI_REG8(0x6210), 0x69 },
	{ CCI_REG8(0x6211), 0xd6 },
	{ CCI_REG8(0x6213), 0x01 },
	{ CCI_REG8(0x6215), 0x5a },
	{ CCI_REG8(0x6216), 0x75 },
	{ CCI_REG8(0x6218), 0x5a },
	{ CCI_REG8(0x6219), 0x75 },
	{ CCI_REG8(0x6220), 0x06 },
	{ CCI_REG8(0x6222), 0x0c },
	{ CCI_REG8(0x6225), 0x19 },
	{ CCI_REG8(0x6228), 0x32 },
	{ CCI_REG8(0x6229), 0x70 },
	{ CCI_REG8(0x622b), 0x64 },
	{ CCI_REG8(0x622e), 0xb0 },
	{ CCI_REG8(0x6231), 0x71 },
	{ CCI_REG8(0x6234), 0x06 },
	{ CCI_REG8(0x6236), 0x46 },
	{ CCI_REG8(0x6237), 0x46 },
	{ CCI_REG8(0x6239), 0x0c },
	{ CCI_REG8(0x623c), 0x19 },
	{ CCI_REG8(0x623f), 0x32 },
	{ CCI_REG8(0x6240), 0x71 },
	{ CCI_REG8(0x6242), 0x64 },
	{ CCI_REG8(0x6243), 0x44 },
	{ CCI_REG8(0x6245), 0xb0 },
	{ CCI_REG8(0x6246), 0xa8 },
	{ CCI_REG8(0x6248), 0x71 },
	{ CCI_REG8(0x624b), 0x06 },
	{ CCI_REG8(0x624d), 0x46 },
	{ CCI_REG8(0x625c), 0xc9 },
	{ CCI_REG8(0x625f), 0x92 },
	{ CCI_REG8(0x6262), 0x26 },
	{ CCI_REG8(0x6264), 0x46 },
	{ CCI_REG8(0x6265), 0x46 },
	{ CCI_REG8(0x6267), 0x0c },
	{ CCI_REG8(0x626a), 0x19 },
	{ CCI_REG8(0x626d), 0x32 },
	{ CCI_REG8(0x626e), 0x72 },
	{ CCI_REG8(0x6270), 0x64 },
	{ CCI_REG8(0x6271), 0x68 },
	{ CCI_REG8(0x6273), 0xc8 },
	{ CCI_REG8(0x6276), 0x91 },
	{ CCI_REG8(0x6279), 0x27 },
	{ CCI_REG8(0x627b), 0x46 },
	{ CCI_REG8(0x627c), 0x55 },
	{ CCI_REG8(0x627f), 0x95 },
	{ CCI_REG8(0x6282), 0x84 },
	{ CCI_REG8(0x6283), 0x40 },
	{ CCI_REG8(0x6284), 0x00 },
	{ CCI_REG8(0x6285), 0x00 },
	{ CCI_REG8(0x6286), 0x08 },
	{ CCI_REG8(0x6287), 0xc0 },
	{ CCI_REG8(0x6288), 0x00 },
	{ CCI_REG8(0x6289), 0x00 },
	{ CCI_REG8(0x628a), 0x1b },
	{ CCI_REG8(0x628b), 0x80 },
	{ CCI_REG8(0x628c), 0x20 },
	{ CCI_REG8(0x628e), 0x35 },
	{ CCI_REG8(0x628f), 0x00 },
	{ CCI_REG8(0x6290), 0x50 },
	{ CCI_REG8(0x6291), 0x00 },
	{ CCI_REG8(0x6292), 0x14 },
	{ CCI_REG8(0x6293), 0x00 },
	{ CCI_REG8(0x6294), 0x00 },
	{ CCI_REG8(0x6296), 0x54 },
	{ CCI_REG8(0x6297), 0x00 },
	{ CCI_REG8(0x6298), 0x00 },
	{ CCI_REG8(0x6299), 0x01 },
	{ CCI_REG8(0x629a), 0x10 },
	{ CCI_REG8(0x629b), 0x01 },
	{ CCI_REG8(0x629c), 0x00 },
	{ CCI_REG8(0x629d), 0x03 },
	{ CCI_REG8(0x629e), 0x50 },
	{ CCI_REG8(0x629f), 0x05 },
	{ CCI_REG8(0x62a0), 0x00 },
	{ CCI_REG8(0x62b1), 0x00 },
	{ CCI_REG8(0x62b2), 0x00 },
	{ CCI_REG8(0x62b3), 0x00 },
	{ CCI_REG8(0x62b5), 0x00 },
	{ CCI_REG8(0x62b6), 0x00 },
	{ CCI_REG8(0x62b7), 0x00 },
	{ CCI_REG8(0x62b8), 0x00 },
	{ CCI_REG8(0x62b9), 0x00 },
	{ CCI_REG8(0x62ba), 0x00 },
	{ CCI_REG8(0x62bb), 0x00 },
	{ CCI_REG8(0x62bc), 0x00 },
	{ CCI_REG8(0x62bd), 0x00 },
	{ CCI_REG8(0x62be), 0x00 },
	{ CCI_REG8(0x62bf), 0x00 },
	{ CCI_REG8(0x62d0), 0x0c },
	{ CCI_REG8(0x62d1), 0x00 },
	{ CCI_REG8(0x62d2), 0x00 },
	{ CCI_REG8(0x62d4), 0x40 },
	{ CCI_REG8(0x62d5), 0x00 },
	{ CCI_REG8(0x62d6), 0x00 },
	{ CCI_REG8(0x62d7), 0x00 },
	{ CCI_REG8(0x62d8), 0xd8 },
	{ CCI_REG8(0x62d9), 0x00 },
	{ CCI_REG8(0x62da), 0x00 },
	{ CCI_REG8(0x62db), 0x02 },
	{ CCI_REG8(0x62dc), 0xb0 },
	{ CCI_REG8(0x62dd), 0x03 },
	{ CCI_REG8(0x62de), 0x00 },
	{ CCI_REG8(0x62ef), 0x14 },
	{ CCI_REG8(0x62f0), 0x00 },
	{ CCI_REG8(0x62f1), 0x00 },
	{ CCI_REG8(0x62f3), 0x58 },
	{ CCI_REG8(0x62f4), 0x00 },
	{ CCI_REG8(0x62f5), 0x00 },
	{ CCI_REG8(0x62f6), 0x01 },
	{ CCI_REG8(0x62f7), 0x20 },
	{ CCI_REG8(0x62f8), 0x00 },
	{ CCI_REG8(0x62f9), 0x00 },
	{ CCI_REG8(0x62fa), 0x03 },
	{ CCI_REG8(0x62fb), 0x80 },
	{ CCI_REG8(0x62fc), 0x00 },
	{ CCI_REG8(0x62fd), 0x00 },
	{ CCI_REG8(0x62fe), 0x04 },
	{ CCI_REG8(0x62ff), 0x60 },
	{ CCI_REG8(0x6300), 0x04 },
	{ CCI_REG8(0x6301), 0x00 },
	{ CCI_REG8(0x6302), 0x09 },
	{ CCI_REG8(0x6303), 0x00 },
	{ CCI_REG8(0x6304), 0x0c },
	{ CCI_REG8(0x6305), 0x00 },
	{ CCI_REG8(0x6306), 0x1b },
	{ CCI_REG8(0x6307), 0x80 },
	{ CCI_REG8(0x6308), 0x30 },
	{ CCI_REG8(0x630a), 0x38 },
	{ CCI_REG8(0x630b), 0x00 },
	{ CCI_REG8(0x630c), 0x60 },
	{ CCI_REG8(0x630e), 0x14 },
	{ CCI_REG8(0x630f), 0x00 },
	{ CCI_REG8(0x6310), 0x00 },
	{ CCI_REG8(0x6312), 0x58 },
	{ CCI_REG8(0x6313), 0x00 },
	{ CCI_REG8(0x6314), 0x00 },
	{ CCI_REG8(0x6315), 0x01 },
	{ CCI_REG8(0x6316), 0x18 },
	{ CCI_REG8(0x6317), 0x01 },
	{ CCI_REG8(0x6318), 0x80 },
	{ CCI_REG8(0x6319), 0x03 },
	{ CCI_REG8(0x631a), 0x60 },
	{ CCI_REG8(0x631b), 0x06 },
	{ CCI_REG8(0x631c), 0x00 },
	{ CCI_REG8(0x632d), 0x0e },
	{ CCI_REG8(0x632e), 0x00 },
	{ CCI_REG8(0x632f), 0x00 },
	{ CCI_REG8(0x6331), 0x44 },
	{ CCI_REG8(0x6332), 0x00 },
	{ CCI_REG8(0x6333), 0x00 },
	{ CCI_REG8(0x6334), 0x00 },
	{ CCI_REG8(0x6335), 0xe8 },
	{ CCI_REG8(0x6336), 0x00 },
	{ CCI_REG8(0x6337), 0x00 },
	{ CCI_REG8(0x6338), 0x02 },
	{ CCI_REG8(0x6339), 0xf0 },
	{ CCI_REG8(0x633a), 0x00 },
	{ CCI_REG8(0x633b), 0x00 },
	{ CCI_REG8(0x634c), 0x0c },
	{ CCI_REG8(0x634d), 0x00 },
	{ CCI_REG8(0x634e), 0x00 },
	{ CCI_REG8(0x6350), 0x40 },
	{ CCI_REG8(0x6351), 0x00 },
	{ CCI_REG8(0x6352), 0x00 },
	{ CCI_REG8(0x6353), 0x00 },
	{ CCI_REG8(0x6354), 0xd8 },
	{ CCI_REG8(0x6355), 0x00 },
	{ CCI_REG8(0x6356), 0x00 },
	{ CCI_REG8(0x6357), 0x02 },
	{ CCI_REG8(0x6358), 0xb0 },
	{ CCI_REG8(0x6359), 0x04 },
	{ CCI_REG8(0x635a), 0x00 },
	{ CCI_REG8(0x636b), 0x00 },
	{ CCI_REG8(0x636c), 0x00 },
	{ CCI_REG8(0x636d), 0x00 },
	{ CCI_REG8(0x636f), 0x00 },
	{ CCI_REG8(0x6370), 0x00 },
	{ CCI_REG8(0x6371), 0x00 },
	{ CCI_REG8(0x6372), 0x00 },
	{ CCI_REG8(0x6373), 0x00 },
	{ CCI_REG8(0x6374), 0x00 },
	{ CCI_REG8(0x6375), 0x00 },
	{ CCI_REG8(0x6376), 0x00 },
	{ CCI_REG8(0x6377), 0x00 },
	{ CCI_REG8(0x6378), 0x00 },
	{ CCI_REG8(0x6379), 0x00 },
	{ CCI_REG8(0x637a), 0x13 },
	{ CCI_REG8(0x637b), 0xd4 },
	{ CCI_REG8(0x6388), 0x22 },
	{ CCI_REG8(0x6389), 0x82 },
	{ CCI_REG8(0x638a), 0xc8 },
	{ CCI_REG8(0x7ba0), 0x01 },
	{ CCI_REG8(0x7ba9), 0x00 },
	{ CCI_REG8(0x7baa), 0x01 },
	{ CCI_REG8(0x7bad), 0x00 },
	{ CCI_REG8(0x9002), 0x00 },
	{ CCI_REG8(0x9003), 0x00 },
	{ CCI_REG8(0x9004), 0x0c },
	{ CCI_REG8(0x9006), 0x01 },
	{ CCI_REG8(0x9200), 0x93 },
	{ CCI_REG8(0x9201), 0x85 },
	{ CCI_REG8(0x9202), 0x93 },
	{ CCI_REG8(0x9203), 0x87 },
	{ CCI_REG8(0x9204), 0x93 },
	{ CCI_REG8(0x9205), 0x8d },
	{ CCI_REG8(0x9206), 0x93 },
	{ CCI_REG8(0x9207), 0x8f },
	{ CCI_REG8(0x9208), 0x62 },
	{ CCI_REG8(0x9209), 0x2c },
	{ CCI_REG8(0x920a), 0x62 },
	{ CCI_REG8(0x920b), 0x2f },
	{ CCI_REG8(0x920c), 0x6a },
	{ CCI_REG8(0x920d), 0x23 },
	{ CCI_REG8(0x920e), 0x71 },
	{ CCI_REG8(0x920f), 0x08 },
	{ CCI_REG8(0x9210), 0x71 },
	{ CCI_REG8(0x9211), 0x09 },
	{ CCI_REG8(0x9212), 0x71 },
	{ CCI_REG8(0x9213), 0x0b },
	{ CCI_REG8(0x9214), 0x6a },
	{ CCI_REG8(0x9215), 0x0f },
	{ CCI_REG8(0x9216), 0x71 },
	{ CCI_REG8(0x9217), 0x07 },
	{ CCI_REG8(0x935d), 0x01 },
	{ CCI_REG8(0x9389), 0x05 },
	{ CCI_REG8(0x938b), 0x05 },
	{ CCI_REG8(0x9391), 0x05 },
	{ CCI_REG8(0x9393), 0x05 },
	{ CCI_REG8(0x9395), 0x65 },
	{ CCI_REG8(0x9397), 0x5a },
	{ CCI_REG8(0x9399), 0x05 },
	{ CCI_REG8(0x939b), 0x05 },
	{ CCI_REG8(0x939d), 0x05 },
	{ CCI_REG8(0x939f), 0x05 },
	{ CCI_REG8(0x93a1), 0x05 },
	{ CCI_REG8(0x93a3), 0x05 },
	{ CCI_REG8(0xb3f2), 0x0e },
	{ CCI_REG8(0xbc40), 0x03 },
	{ CCI_REG8(0xbc82), 0x07 },
	{ CCI_REG8(0xbc83), 0xb0 },
	{ CCI_REG8(0xbc84), 0x0d },
	{ CCI_REG8(0xbc85), 0x08 },
	{ CCI_REG8(0xe0a6), 0x0a },
	{ CCI_REG8(0x7b80), 0x00 },
	{ CCI_REG8(0x7b81), 0x00 },
	{ CCI_REG8(0x8d1f), 0x00 },
	{ CCI_REG8(0x8d27), 0x00 },
	{ CCI_REG8(0x97c5), 0x14 },
	{ CCI_REG8(0x9963), 0x64 },
	{ CCI_REG8(0x9964), 0x50 },
	{ CCI_REG8(0x9a00), 0x0c },
	{ CCI_REG8(0x9a01), 0x0c },
	{ CCI_REG8(0x9a06), 0x0c },
	{ CCI_REG8(0x9a18), 0x0c },
	{ CCI_REG8(0x9a19), 0x0c },
	{ CCI_REG8(0xa900), 0x20 },
	{ CCI_REG8(0xa901), 0x20 },
	{ CCI_REG8(0xa902), 0x20 },
	{ CCI_REG8(0xa903), 0x15 },
	{ CCI_REG8(0xa904), 0x15 },
	{ CCI_REG8(0xa905), 0x15 },
	{ CCI_REG8(0xa906), 0x20 },
	{ CCI_REG8(0xa907), 0x20 },
	{ CCI_REG8(0xa908), 0x20 },
	{ CCI_REG8(0xa909), 0x15 },
	{ CCI_REG8(0xa90a), 0x15 },
	{ CCI_REG8(0xa90b), 0x15 },
	{ CCI_REG8(0xa915), 0x3f },
	{ CCI_REG8(0xa916), 0x3f },
	{ CCI_REG8(0xa917), 0x3f },
	{ CCI_REG8(0xa91f), 0x04 },
	{ CCI_REG8(0xa921), 0x03 },
	{ CCI_REG8(0xa923), 0x02 },
	{ CCI_REG8(0xa93d), 0x05 },
	{ CCI_REG8(0xa93f), 0x03 },
	{ CCI_REG8(0xa941), 0x02 },
	{ CCI_REG8(0xa949), 0x03 },
	{ CCI_REG8(0xa94b), 0x03 },
	{ CCI_REG8(0xa94d), 0x03 },
	{ CCI_REG8(0xa94f), 0x06 },
	{ CCI_REG8(0xa951), 0x06 },
	{ CCI_REG8(0xa953), 0x06 },
	{ CCI_REG8(0xa955), 0x03 },
	{ CCI_REG8(0xa957), 0x03 },
	{ CCI_REG8(0xa959), 0x03 },
	{ CCI_REG8(0xa95b), 0x06 },
	{ CCI_REG8(0xa95d), 0x06 },
	{ CCI_REG8(0xa95f), 0x06 },
	{ CCI_REG8(0xa98b), 0x1f },
	{ CCI_REG8(0xa98d), 0x1f },
	{ CCI_REG8(0xa98f), 0x1f },
	{ CCI_REG8(0xa9af), 0x04 },
	{ CCI_REG8(0xa9b1), 0x03 },
	{ CCI_REG8(0xa9b3), 0x02 },
	{ CCI_REG8(0xa9cd), 0x05 },
	{ CCI_REG8(0xa9cf), 0x03 },
	{ CCI_REG8(0xa9d1), 0x02 },
	{ CCI_REG8(0xaa20), 0x3f },
	{ CCI_REG8(0xaa21), 0x20 },
	{ CCI_REG8(0xaa22), 0x20 },
	{ CCI_REG8(0xaa23), 0x3f },
	{ CCI_REG8(0xaa24), 0x15 },
	{ CCI_REG8(0xaa25), 0x15 },
	{ CCI_REG8(0xaa26), 0x20 },
	{ CCI_REG8(0xaa27), 0x20 },
	{ CCI_REG8(0xaa28), 0x20 },
	{ CCI_REG8(0xaa29), 0x15 },
	{ CCI_REG8(0xaa2a), 0x15 },
	{ CCI_REG8(0xaa2b), 0x15 },
	{ CCI_REG8(0xaa32), 0x3f },
	{ CCI_REG8(0xaa35), 0x3f },
	{ CCI_REG8(0xaa36), 0x3f },
	{ CCI_REG8(0xaa37), 0x3f },
	{ CCI_REG8(0xaa3f), 0x04 },
	{ CCI_REG8(0xaa41), 0x03 },
	{ CCI_REG8(0xaa43), 0x02 },
	{ CCI_REG8(0xaa5d), 0x05 },
	{ CCI_REG8(0xaa5f), 0x03 },
	{ CCI_REG8(0xaa61), 0x02 },
	{ CCI_REG8(0xaa69), 0x3f },
	{ CCI_REG8(0xaa6b), 0x03 },
	{ CCI_REG8(0xaa6d), 0x03 },
	{ CCI_REG8(0xaa6f), 0x3f },
	{ CCI_REG8(0xaa71), 0x06 },
	{ CCI_REG8(0xaa73), 0x06 },
	{ CCI_REG8(0xaa75), 0x03 },
	{ CCI_REG8(0xaa77), 0x03 },
	{ CCI_REG8(0xaa79), 0x03 },
	{ CCI_REG8(0xaa7b), 0x06 },
	{ CCI_REG8(0xaa7d), 0x06 },
	{ CCI_REG8(0xaa7f), 0x06 },
	{ CCI_REG8(0xaaab), 0x1f },
	{ CCI_REG8(0xaaad), 0x1f },
	{ CCI_REG8(0xaaaf), 0x1f },
	{ CCI_REG8(0xaab0), 0x20 },
	{ CCI_REG8(0xaab1), 0x20 },
	{ CCI_REG8(0xaab2), 0x20 },
	{ CCI_REG8(0xaac2), 0x3f },
	{ CCI_REG8(0xaacf), 0x04 },
	{ CCI_REG8(0xaad1), 0x03 },
	{ CCI_REG8(0xaad3), 0x02 },
	{ CCI_REG8(0xaaed), 0x05 },
	{ CCI_REG8(0xaaef), 0x03 },
	{ CCI_REG8(0xaaf1), 0x02 },
	{ CCI_REG8(0xab53), 0x20 },
	{ CCI_REG8(0xab54), 0x20 },
	{ CCI_REG8(0xab55), 0x20 },
	{ CCI_REG8(0xab57), 0x40 },
	{ CCI_REG8(0xab59), 0x40 },
	{ CCI_REG8(0xab5b), 0x40 },
	{ CCI_REG8(0xab63), 0x03 },
	{ CCI_REG8(0xab65), 0x03 },
	{ CCI_REG8(0xab67), 0x03 },
	{ CCI_REG8(0xab87), 0x04 },
	{ CCI_REG8(0xab89), 0x03 },
	{ CCI_REG8(0xab8b), 0x02 },
	{ CCI_REG8(0xaba5), 0x05 },
	{ CCI_REG8(0xaba7), 0x03 },
	{ CCI_REG8(0xaba9), 0x02 },
	{ CCI_REG8(0xabb7), 0x04 },
	{ CCI_REG8(0xabb9), 0x03 },
	{ CCI_REG8(0xabbb), 0x02 },
	{ CCI_REG8(0xabd5), 0x05 },
	{ CCI_REG8(0xabd7), 0x03 },
	{ CCI_REG8(0xabd9), 0x02 },
	{ CCI_REG8(0xac01), 0x0a },
	{ CCI_REG8(0xac03), 0x0a },
	{ CCI_REG8(0xac05), 0x0a },
	{ CCI_REG8(0xac06), 0x01 },
	{ CCI_REG8(0xac07), 0xc0 },
	{ CCI_REG8(0xac09), 0xc0 },
	{ CCI_REG8(0xac17), 0x0a },
	{ CCI_REG8(0xac19), 0x0a },
	{ CCI_REG8(0xac1b), 0x0a },
	{ CCI_REG8(0xac1c), 0x01 },
	{ CCI_REG8(0xac1d), 0xc0 },
	{ CCI_REG8(0xac1f), 0xc0 },
	{ CCI_REG8(0xb6d9), 0x00 },
};

/* 2592x1936 2x2-binned monochrome RAW10, 4-lane D-PHY 798 Mbps/lane (399 MHz link freq) */
static const struct cci_reg_sequence imx350_mode_2592x1936_regs[] = {
	{ CCI_REG8(0x0100), 0x00 },
	{ CCI_REG8(0x0112), 0x0a },
	{ CCI_REG8(0x0113), 0x0a },
	{ CCI_REG8(0x0114), 0x03 },
	{ CCI_REG8(0x0342), 0x19 },
	{ CCI_REG8(0x0343), 0xf8 },
	{ CCI_REG8(0x0340), 0x08 },
	{ CCI_REG8(0x0341), 0x38 },
	{ CCI_REG8(0x0344), 0x00 },
	{ CCI_REG8(0x0345), 0x00 },
	{ CCI_REG8(0x0346), 0x00 },
	{ CCI_REG8(0x0347), 0x00 },
	{ CCI_REG8(0x0348), 0x14 },
	{ CCI_REG8(0x0349), 0x3f },
	{ CCI_REG8(0x034a), 0x0f },
	{ CCI_REG8(0x034b), 0x1f },
	{ CCI_REG8(0x0220), 0x00 },
	{ CCI_REG8(0x0221), 0x11 },
	{ CCI_REG8(0x0222), 0x01 },
	{ CCI_REG8(0x0381), 0x01 },
	{ CCI_REG8(0x0383), 0x01 },
	{ CCI_REG8(0x0385), 0x01 },
	{ CCI_REG8(0x0387), 0x01 },
	{ CCI_REG8(0x0900), 0x01 },
	{ CCI_REG8(0x0901), 0x22 },
	{ CCI_REG8(0x0902), 0x0a },
	{ CCI_REG8(0x3140), 0x02 },
	{ CCI_REG8(0x3243), 0x00 },
	{ CCI_REG8(0x3f4c), 0x01 },
	{ CCI_REG8(0x3f4d), 0x01 },
	{ CCI_REG8(0x4254), 0x7f },
	{ CCI_REG8(0x0401), 0x00 },
	{ CCI_REG8(0x0404), 0x00 },
	{ CCI_REG8(0x0405), 0x10 },
	{ CCI_REG8(0x0408), 0x00 },
	{ CCI_REG8(0x0409), 0x00 },
	{ CCI_REG8(0x040a), 0x00 },
	{ CCI_REG8(0x040b), 0x00 },
	{ CCI_REG8(0x040c), 0x0a },
	{ CCI_REG8(0x040d), 0x20 },
	{ CCI_REG8(0x040e), 0x07 },
	{ CCI_REG8(0x040f), 0x90 },
	{ CCI_REG8(0x034c), 0x0a },
	{ CCI_REG8(0x034d), 0x20 },
	{ CCI_REG8(0x034e), 0x07 },
	{ CCI_REG8(0x034f), 0x90 },
	{ CCI_REG8(0x0301), 0x05 },
	{ CCI_REG8(0x0303), 0x04 },
	{ CCI_REG8(0x0305), 0x04 },
	{ CCI_REG8(0x0306), 0x01 },
	{ CCI_REG8(0x0307), 0x5e },
	{ CCI_REG8(0x030b), 0x02 },
	{ CCI_REG8(0x030d), 0x04 },
	{ CCI_REG8(0x030e), 0x01 },
	{ CCI_REG8(0x030f), 0x0a },
	{ CCI_REG8(0x0310), 0x01 },
	{ CCI_REG8(0x0820), 0x0c },
	{ CCI_REG8(0x0821), 0x78 },
	{ CCI_REG8(0x0822), 0x00 },
	{ CCI_REG8(0x0823), 0x00 },
	{ CCI_REG8(0xbc41), 0x01 },
	{ CCI_REG8(0x3e20), 0x01 },
	{ CCI_REG8(0x3e37), 0x00 },
	{ CCI_REG8(0x3e3b), 0x01 },
	{ CCI_REG8(0x0106), 0x00 },
	{ CCI_REG8(0x0b00), 0x00 },
	{ CCI_REG8(0x3230), 0x00 },
	{ CCI_REG8(0x3c00), 0x5b },
	{ CCI_REG8(0x3c01), 0x4a },
	{ CCI_REG8(0x3c02), 0x73 },
	{ CCI_REG8(0x3c03), 0x64 },
	{ CCI_REG8(0x3c04), 0x34 },
	{ CCI_REG8(0x3c05), 0x88 },
	{ CCI_REG8(0x3c06), 0x5c },
	{ CCI_REG8(0x3c0a), 0x14 },
	{ CCI_REG8(0x3c0b), 0x00 },
	{ CCI_REG8(0x3f14), 0x01 },
	{ CCI_REG8(0x3f17), 0x00 },
	{ CCI_REG8(0x3f3c), 0x01 },
	{ CCI_REG8(0x3f78), 0x03 },
	{ CCI_REG8(0x3f79), 0xd4 },
	{ CCI_REG8(0x3f7a), 0x00 },
	{ CCI_REG8(0x3f7b), 0x00 },
	{ CCI_REG8(0x562b), 0x0a },
	{ CCI_REG8(0x562d), 0x0c },
	{ CCI_REG8(0x5617), 0x0a },
	{ CCI_REG8(0x9104), 0x04 },
	{ CCI_REG8(0x0202), 0x08 },
	{ CCI_REG8(0x0203), 0x24 },
	{ CCI_REG8(0x0224), 0x01 },
	{ CCI_REG8(0x0225), 0xf4 },
	{ CCI_REG8(0x0204), 0x00 },
	{ CCI_REG8(0x0205), 0x00 },
	{ CCI_REG8(0x0216), 0x00 },
	{ CCI_REG8(0x0217), 0x00 },
	{ CCI_REG8(0x020e), 0x01 },
	{ CCI_REG8(0x020f), 0x00 },
	{ CCI_REG8(0x0218), 0x01 },
	{ CCI_REG8(0x0219), 0x00 },
	{ CCI_REG8(0xe000), 0x00 },
};

/* 5184x3880 full-resolution 20 MP monochrome RAW10, 4-lane D-PHY 1684.8 Mbps/lane (842.4 MHz link freq) */
static const struct cci_reg_sequence imx350_mode_5184x3880_regs[] = {
	{ CCI_REG8(0x0100), 0x00 },
	{ CCI_REG8(0x0112), 0x0a },
	{ CCI_REG8(0x0113), 0x0a },
	{ CCI_REG8(0x0114), 0x03 },
	{ CCI_REG8(0x0342), 0x1a },
	{ CCI_REG8(0x0343), 0x40 },
	{ CCI_REG8(0x0340), 0x0f },
	{ CCI_REG8(0x0341), 0xf0 },
	{ CCI_REG8(0x0344), 0x00 },
	{ CCI_REG8(0x0345), 0x00 },
	{ CCI_REG8(0x0346), 0x00 },
	{ CCI_REG8(0x0347), 0x00 },
	{ CCI_REG8(0x0348), 0x14 },
	{ CCI_REG8(0x0349), 0x3f },
	{ CCI_REG8(0x034a), 0x0f },
	{ CCI_REG8(0x034b), 0x27 },
	{ CCI_REG8(0x0220), 0x00 },
	{ CCI_REG8(0x0221), 0x11 },
	{ CCI_REG8(0x0222), 0x01 },
	{ CCI_REG8(0x0381), 0x01 },
	{ CCI_REG8(0x0383), 0x01 },
	{ CCI_REG8(0x0385), 0x01 },
	{ CCI_REG8(0x0387), 0x01 },
	{ CCI_REG8(0x0900), 0x00 },
	{ CCI_REG8(0x0901), 0x11 },
	{ CCI_REG8(0x0902), 0x0a },
	{ CCI_REG8(0x3140), 0x02 },
	{ CCI_REG8(0x3243), 0x00 },
	{ CCI_REG8(0x3f4c), 0x01 },
	{ CCI_REG8(0x3f4d), 0x01 },
	{ CCI_REG8(0x4254), 0x7f },
	{ CCI_REG8(0x0401), 0x00 },
	{ CCI_REG8(0x0404), 0x00 },
	{ CCI_REG8(0x0405), 0x10 },
	{ CCI_REG8(0x0408), 0x00 },
	{ CCI_REG8(0x0409), 0x00 },
	{ CCI_REG8(0x040a), 0x00 },
	{ CCI_REG8(0x040b), 0x00 },
	{ CCI_REG8(0x040c), 0x14 },
	{ CCI_REG8(0x040d), 0x40 },
	{ CCI_REG8(0x040e), 0x0f },
	{ CCI_REG8(0x040f), 0x28 },
	{ CCI_REG8(0x034c), 0x14 },
	{ CCI_REG8(0x034d), 0x40 },
	{ CCI_REG8(0x034e), 0x0f },
	{ CCI_REG8(0x034f), 0x28 },
	{ CCI_REG8(0x0301), 0x05 },
	{ CCI_REG8(0x0303), 0x02 },
	{ CCI_REG8(0x0305), 0x04 },
	{ CCI_REG8(0x0306), 0x01 },
	{ CCI_REG8(0x0307), 0x57 },
	{ CCI_REG8(0x030b), 0x01 },
	{ CCI_REG8(0x030d), 0x0a },
	{ CCI_REG8(0x030e), 0x02 },
	{ CCI_REG8(0x030f), 0xbe },
	{ CCI_REG8(0x0310), 0x01 },
	{ CCI_REG8(0x0820), 0x1a },
	{ CCI_REG8(0x0821), 0x53 },
	{ CCI_REG8(0x0822), 0x33 },
	{ CCI_REG8(0x0823), 0x33 },
	{ CCI_REG8(0xbc41), 0x01 },
	{ CCI_REG8(0x3e20), 0x01 },
	{ CCI_REG8(0x3e37), 0x00 },
	{ CCI_REG8(0x3e3b), 0x01 },
	{ CCI_REG8(0x0106), 0x00 },
	{ CCI_REG8(0x0b00), 0x00 },
	{ CCI_REG8(0x3230), 0x00 },
	{ CCI_REG8(0x3c00), 0x5b },
	{ CCI_REG8(0x3c01), 0x4a },
	{ CCI_REG8(0x3c02), 0x73 },
	{ CCI_REG8(0x3c03), 0x64 },
	{ CCI_REG8(0x3c04), 0x34 },
	{ CCI_REG8(0x3c05), 0x88 },
	{ CCI_REG8(0x3c06), 0x2e },
	{ CCI_REG8(0x3c0a), 0x14 },
	{ CCI_REG8(0x3c0b), 0x00 },
	{ CCI_REG8(0x3f14), 0x01 },
	{ CCI_REG8(0x3f17), 0x00 },
	{ CCI_REG8(0x3f3c), 0x01 },
	{ CCI_REG8(0x3f78), 0x01 },
	{ CCI_REG8(0x3f79), 0x44 },
	{ CCI_REG8(0x3f7a), 0x01 },
	{ CCI_REG8(0x3f7b), 0xf4 },
	{ CCI_REG8(0x562b), 0x32 },
	{ CCI_REG8(0x562d), 0x34 },
	{ CCI_REG8(0x5617), 0x32 },
	{ CCI_REG8(0x9104), 0x04 },
	{ CCI_REG8(0x97c1), 0x00 },
	{ CCI_REG8(0x0202), 0x0f },
	{ CCI_REG8(0x0203), 0xdc },
	{ CCI_REG8(0x0224), 0x01 },
	{ CCI_REG8(0x0225), 0xf4 },
	{ CCI_REG8(0x0204), 0x00 },
	{ CCI_REG8(0x0205), 0x00 },
	{ CCI_REG8(0x0216), 0x00 },
	{ CCI_REG8(0x0217), 0x00 },
	{ CCI_REG8(0x020e), 0x01 },
	{ CCI_REG8(0x020f), 0x00 },
	{ CCI_REG8(0x0218), 0x01 },
	{ CCI_REG8(0x0219), 0x00 },
	{ CCI_REG8(0x0830), 0x00 },
	{ CCI_REG8(0x0831), 0x00 },
	{ CCI_REG8(0x0832), 0x00 },
	{ CCI_REG8(0xe000), 0x00 },
};

static const struct imx350_mode imx350_supported_modes[] = {
	{
		.width = 2592,
		.height = 1936,
		.crop = {
			.left = 0,
			.top = 0,
			.width = 5184,
			.height = 3872,
		},
		.fll_def = 2104,
		.llp = 6648,
		.link_freq_index = 0,
		.pixel_rate = 319200000ULL,
		.reg_list = {
			.num_of_regs = ARRAY_SIZE(imx350_mode_2592x1936_regs),
			.regs = imx350_mode_2592x1936_regs,
		},
	},
	{
		.width = 5184,
		.height = 3880,
		.crop = {
			.left = 0,
			.top = 0,
			.width = 5184,
			.height = 3880,
		},
		.fll_def = 4080,
		.llp = 6720,
		.link_freq_index = 1,
		.pixel_rate = 673920000ULL,
		.reg_list = {
			.num_of_regs = ARRAY_SIZE(imx350_mode_5184x3880_regs),
			.regs = imx350_mode_5184x3880_regs,
		},
	},
};

static inline struct imx350 *to_imx350(struct v4l2_subdev *sd)
{
	return container_of(sd, struct imx350, sd);
}

static int imx350_set_ctrl(struct v4l2_ctrl *ctrl)
{
	struct imx350 *imx350 = container_of(ctrl->handler,
					     struct imx350, ctrl_handler);
	const struct v4l2_mbus_framefmt *format;
	struct v4l2_subdev_state *state;
	s64 max;
	int ret = 0;

	state = v4l2_subdev_get_locked_active_state(&imx350->sd);
	format = v4l2_subdev_state_get_format(state, 0);

	if (ctrl->id == V4L2_CID_VBLANK) {
		max = format->height + ctrl->val - IMX350_EXPOSURE_OFFSET;
		__v4l2_ctrl_modify_range(imx350->exposure,
					 imx350->exposure->minimum,
					 max, imx350->exposure->step,
					 min_t(s64, imx350->exposure->val, max));
	}

	if (!pm_runtime_get_if_in_use(imx350->dev))
		return 0;

	switch (ctrl->id) {
	case V4L2_CID_ANALOGUE_GAIN:
		cci_write(imx350->regmap, IMX350_REG_GROUP_HOLD, 0x01, &ret);
		cci_write(imx350->regmap, IMX350_REG_ANALOG_GAIN,
			  ctrl->val, &ret);
		cci_write(imx350->regmap, IMX350_REG_GROUP_HOLD, 0x00, &ret);
		break;
	case V4L2_CID_DIGITAL_GAIN:
		cci_write(imx350->regmap, IMX350_REG_DIG_GAIN_GLOBAL,
			  ctrl->val, &ret);
		break;
	case V4L2_CID_EXPOSURE:
		cci_write(imx350->regmap, IMX350_REG_GROUP_HOLD, 0x01, &ret);
		cci_write(imx350->regmap, IMX350_REG_EXPOSURE,
			  ctrl->val, &ret);
		cci_write(imx350->regmap, IMX350_REG_GROUP_HOLD, 0x00, &ret);
		break;
	case V4L2_CID_VBLANK:
		cci_write(imx350->regmap, IMX350_REG_GROUP_HOLD, 0x01, &ret);
		cci_write(imx350->regmap, IMX350_REG_FLL,
			  format->height + ctrl->val, &ret);
		cci_write(imx350->regmap, IMX350_REG_GROUP_HOLD, 0x00, &ret);
		break;
	case V4L2_CID_TEST_PATTERN:
		cci_write(imx350->regmap, IMX350_REG_TEST_PATTERN,
			  ctrl->val, &ret);
		break;
	case V4L2_CID_HFLIP:
	case V4L2_CID_VFLIP:
		cci_write(imx350->regmap, IMX350_REG_ORIENTATION,
			  imx350->hflip->val | (imx350->vflip->val << 1), &ret);
		break;
	case V4L2_CID_LINK_FREQ:
	case V4L2_CID_PIXEL_RATE:
		break;
	default:
		ret = -EINVAL;
		dev_dbg(imx350->dev, "unhandled ctrl id=0x%x val=0x%x\n",
			ctrl->id, ctrl->val);
		break;
	}

	pm_runtime_put(imx350->dev);
	return ret;
}

static const struct v4l2_ctrl_ops imx350_ctrl_ops = {
	.s_ctrl = imx350_set_ctrl,
};

static int imx350_enum_mbus_code(struct v4l2_subdev *sd,
				 struct v4l2_subdev_state *sd_state,
				 struct v4l2_subdev_mbus_code_enum *code)
{
	if (code->index > 0)
		return -EINVAL;

	code->code = MEDIA_BUS_FMT_Y10_1X10;
	return 0;
}

static int imx350_enum_frame_size(struct v4l2_subdev *sd,
				  struct v4l2_subdev_state *sd_state,
				  struct v4l2_subdev_frame_size_enum *fse)
{
	if (fse->index >= ARRAY_SIZE(imx350_supported_modes))
		return -EINVAL;

	if (fse->code != MEDIA_BUS_FMT_Y10_1X10)
		return -EINVAL;

	fse->min_width = imx350_supported_modes[fse->index].width;
	fse->max_width = fse->min_width;
	fse->min_height = imx350_supported_modes[fse->index].height;
	fse->max_height = fse->min_height;
	return 0;
}

static void imx350_update_pad_format(const struct imx350_mode *mode,
				     struct v4l2_subdev_format *fmt)
{
	fmt->format.width = mode->width;
	fmt->format.height = mode->height;
	fmt->format.code = MEDIA_BUS_FMT_Y10_1X10;
	fmt->format.field = V4L2_FIELD_NONE;
	fmt->format.colorspace = V4L2_COLORSPACE_RAW;
	fmt->format.ycbcr_enc = V4L2_YCBCR_ENC_601;
	fmt->format.quantization = V4L2_QUANTIZATION_FULL_RANGE;
	fmt->format.xfer_func = V4L2_XFER_FUNC_NONE;
}

static int imx350_set_pad_format(struct v4l2_subdev *sd,
				 struct v4l2_subdev_state *sd_state,
				 struct v4l2_subdev_format *fmt)
{
	struct imx350 *imx350 = to_imx350(sd);
	const struct imx350_mode *mode;
	struct v4l2_mbus_framefmt *framefmt;
	struct v4l2_rect *crop;
	s64 hblank;

	mode = v4l2_find_nearest_size(imx350_supported_modes,
				      ARRAY_SIZE(imx350_supported_modes),
				      width, height,
				      fmt->format.width, fmt->format.height);
	imx350_update_pad_format(mode, fmt);

	framefmt = v4l2_subdev_state_get_format(sd_state, 0);
	*framefmt = fmt->format;

	crop = v4l2_subdev_state_get_crop(sd_state, 0);
	*crop = mode->crop;

	if (fmt->which == V4L2_SUBDEV_FORMAT_ACTIVE) {
		__v4l2_ctrl_s_ctrl(imx350->link_freq, mode->link_freq_index);
		__v4l2_ctrl_modify_range(imx350->pixel_rate,
					 mode->pixel_rate, mode->pixel_rate,
					 1, mode->pixel_rate);
		__v4l2_ctrl_modify_range(imx350->vblank, IMX350_VBLANK_MIN,
					 IMX350_FLL_MAX - mode->height, 1,
					 mode->fll_def - mode->height);
		__v4l2_ctrl_s_ctrl(imx350->vblank,
				   mode->fll_def - mode->height);

		hblank = mode->llp - mode->width;
		__v4l2_ctrl_modify_range(imx350->hblank, hblank, hblank, 1,
					 hblank);
	}

	return 0;
}

static int imx350_get_selection(struct v4l2_subdev *sd,
				struct v4l2_subdev_state *sd_state,
				struct v4l2_subdev_selection *sel)
{
	switch (sel->target) {
	case V4L2_SEL_TGT_CROP:
		sel->r = *v4l2_subdev_state_get_crop(sd_state, 0);
		return 0;
	case V4L2_SEL_TGT_CROP_DEFAULT:
	case V4L2_SEL_TGT_CROP_BOUNDS:
	case V4L2_SEL_TGT_NATIVE_SIZE:
		sel->r.top = IMX350_PIXEL_ARRAY_TOP;
		sel->r.left = IMX350_PIXEL_ARRAY_LEFT;
		sel->r.width = IMX350_PIXEL_ARRAY_WIDTH;
		sel->r.height = IMX350_PIXEL_ARRAY_HEIGHT;
		return 0;
	default:
		return -EINVAL;
	}
}

static int imx350_entity_init_state(struct v4l2_subdev *subdev,
				    struct v4l2_subdev_state *sd_state)
{
	struct v4l2_subdev_format fmt = {
		.which = V4L2_SUBDEV_FORMAT_TRY,
		.format = {
			.code = MEDIA_BUS_FMT_Y10_1X10,
			.width = imx350_supported_modes[0].width,
			.height = imx350_supported_modes[0].height,
		},
	};

	return imx350_set_pad_format(subdev, sd_state, &fmt);
}

static int imx350_start_streaming(struct imx350 *imx350)
{
	const struct v4l2_mbus_framefmt *fmt;
	struct v4l2_subdev_state *state;
	const struct imx350_mode *mode;
	int ret = 0;

	/* Global initialization and on-die temperature sensor enable */
	cci_multi_reg_write(imx350->regmap, imx350_global_regs,
			    ARRAY_SIZE(imx350_global_regs), &ret);
	cci_write(imx350->regmap, IMX350_REG_TEMP_SENS_CTL, 0x01, &ret);

	/* Apply selected mode registers */
	state = v4l2_subdev_get_locked_active_state(&imx350->sd);
	fmt = v4l2_subdev_state_get_format(state, 0);
	mode = v4l2_find_nearest_size(imx350_supported_modes,
				      ARRAY_SIZE(imx350_supported_modes),
				      width, height, fmt->width, fmt->height);
	cci_multi_reg_write(imx350->regmap, mode->reg_list.regs,
			    mode->reg_list.num_of_regs, &ret);

	/* Apply customized V4L2 control values (FLL, exposure, gain, flip, test pattern) */
	if (!ret)
		ret = __v4l2_ctrl_handler_setup(imx350->sd.ctrl_handler);

	/* Enter MIPI CSI-2 streaming mode */
	cci_write(imx350->regmap, IMX350_REG_MODE_SELECT,
		  IMX350_MODE_STREAMING, &ret);

	return ret;
}

static int imx350_stop_streaming(struct imx350 *imx350)
{
	return cci_write(imx350->regmap, IMX350_REG_MODE_SELECT,
			 IMX350_MODE_STANDBY, NULL);
}

static int imx350_set_stream(struct v4l2_subdev *sd, int enable)
{
	struct imx350 *imx350 = to_imx350(sd);
	struct v4l2_subdev_state *state;
	int ret = 0;

	state = v4l2_subdev_lock_and_get_active_state(sd);

	if (enable) {
		ret = pm_runtime_resume_and_get(imx350->dev);
		if (ret < 0)
			goto err_unlock;

		ret = imx350_start_streaming(imx350);
		if (ret)
			goto err_rpm_put;
	} else {
		imx350_stop_streaming(imx350);
		pm_runtime_put_autosuspend(imx350->dev);
	}

	__v4l2_ctrl_grab(imx350->vflip, enable);
	__v4l2_ctrl_grab(imx350->hflip, enable);

	v4l2_subdev_unlock_state(state);
	return ret;

err_rpm_put:
	pm_runtime_put_autosuspend(imx350->dev);
err_unlock:
	v4l2_subdev_unlock_state(state);
	return ret;
}

static int imx350_identify_module(struct imx350 *imx350)
{
	u64 val;
	int ret;

	ret = cci_read(imx350->regmap, IMX350_REG_CHIP_ID, &val, NULL);
	if (ret)
		return ret;

	if (val != IMX350_CHIP_ID) {
		dev_err(imx350->dev, "chip id mismatch: 0x%04x != 0x%04llx\n",
			IMX350_CHIP_ID, val);
		return -EIO;
	}

	dev_info(imx350->dev, "detected imx350 sensor (chip id 0x%04llx)\n",
		 val);
	return 0;
}

static const struct v4l2_subdev_core_ops imx350_subdev_core_ops = {
	.subscribe_event = v4l2_ctrl_subdev_subscribe_event,
	.unsubscribe_event = v4l2_event_subdev_unsubscribe,
};

static const struct v4l2_subdev_video_ops imx350_video_ops = {
	.s_stream = imx350_set_stream,
};

static const struct v4l2_subdev_pad_ops imx350_pad_ops = {
	.enum_mbus_code = imx350_enum_mbus_code,
	.get_fmt = v4l2_subdev_get_fmt,
	.set_fmt = imx350_set_pad_format,
	.enum_frame_size = imx350_enum_frame_size,
	.get_selection = imx350_get_selection,
};

static const struct v4l2_subdev_ops imx350_subdev_ops = {
	.core = &imx350_subdev_core_ops,
	.video = &imx350_video_ops,
	.pad = &imx350_pad_ops,
};

static const struct media_entity_operations imx350_subdev_entity_ops = {
	.link_validate = v4l2_subdev_link_validate,
};

static const struct v4l2_subdev_internal_ops imx350_internal_ops = {
	.init_state = imx350_entity_init_state,
};

static int imx350_power_off(struct device *dev)
{
	struct i2c_client *client = container_of(dev, struct i2c_client, dev);
	struct v4l2_subdev *sd = i2c_get_clientdata(client);
	struct imx350 *imx350 = to_imx350(sd);

	gpiod_set_value_cansleep(imx350->reset_gpio, 1);
	regulator_bulk_disable(ARRAY_SIZE(imx350_supplies), imx350->supplies);
	clk_disable_unprepare(imx350->clk);

	return 0;
}

static int imx350_power_on(struct device *dev)
{
	struct i2c_client *client = container_of(dev, struct i2c_client, dev);
	struct v4l2_subdev *sd = i2c_get_clientdata(client);
	struct imx350 *imx350 = to_imx350(sd);
	int ret;

	gpiod_set_value_cansleep(imx350->reset_gpio, 1);

	ret = clk_prepare_enable(imx350->clk);
	if (ret)
		return dev_err_probe(dev, ret, "failed to enable clock\n");

	ret = regulator_bulk_enable(ARRAY_SIZE(imx350_supplies),
				    imx350->supplies);
	if (ret) {
		dev_err_probe(dev, ret, "failed to enable regulators\n");
		clk_disable_unprepare(imx350->clk);
		return ret;
	}

	usleep_range(1000, 2000);
	gpiod_set_value_cansleep(imx350->reset_gpio, 0);
	usleep_range(10000, 11000);

	return 0;
}

static DEFINE_RUNTIME_DEV_PM_OPS(imx350_pm_ops, imx350_power_off,
				 imx350_power_on, NULL);

static int imx350_init_controls(struct imx350 *imx350)
{
	struct v4l2_fwnode_device_properties props;
	struct v4l2_ctrl_handler *ctrl_hdlr = &imx350->ctrl_handler;
	const struct imx350_mode *mode = &imx350_supported_modes[0];
	s64 exposure_max, vblank_def, hblank;
	int ret;

	ret = v4l2_ctrl_handler_init(ctrl_hdlr, 12);
	if (ret)
		return ret;

	imx350->link_freq =
		v4l2_ctrl_new_int_menu(ctrl_hdlr, &imx350_ctrl_ops,
				       V4L2_CID_LINK_FREQ,
				       ARRAY_SIZE(imx350_link_freq_menu) - 1,
				       0, imx350_link_freq_menu);
	if (imx350->link_freq)
		imx350->link_freq->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	imx350->pixel_rate =
		v4l2_ctrl_new_std(ctrl_hdlr, &imx350_ctrl_ops,
				  V4L2_CID_PIXEL_RATE,
				  mode->pixel_rate, mode->pixel_rate,
				  1, mode->pixel_rate);
	if (imx350->pixel_rate)
		imx350->pixel_rate->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	vblank_def = mode->fll_def - mode->height;
	imx350->vblank =
		v4l2_ctrl_new_std(ctrl_hdlr, &imx350_ctrl_ops,
				  V4L2_CID_VBLANK, IMX350_VBLANK_MIN,
				  IMX350_FLL_MAX - mode->height, 1,
				  vblank_def);

	hblank = mode->llp - mode->width;
	imx350->hblank =
		v4l2_ctrl_new_std(ctrl_hdlr, NULL, V4L2_CID_HBLANK,
				  hblank, hblank, 1, hblank);
	if (imx350->hblank)
		imx350->hblank->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	exposure_max = mode->fll_def - IMX350_EXPOSURE_OFFSET;
	imx350->exposure =
		v4l2_ctrl_new_std(ctrl_hdlr, &imx350_ctrl_ops,
				  V4L2_CID_EXPOSURE, IMX350_EXPOSURE_MIN,
				  exposure_max, IMX350_EXPOSURE_STEP,
				  exposure_max);

	imx350->hflip = v4l2_ctrl_new_std(ctrl_hdlr, &imx350_ctrl_ops,
					  V4L2_CID_HFLIP, 0, 1, 1, 0);
	imx350->vflip = v4l2_ctrl_new_std(ctrl_hdlr, &imx350_ctrl_ops,
					  V4L2_CID_VFLIP, 0, 1, 1, 0);

	v4l2_ctrl_new_std(ctrl_hdlr, &imx350_ctrl_ops, V4L2_CID_ANALOGUE_GAIN,
			  IMX350_ANA_GAIN_MIN, IMX350_ANA_GAIN_MAX,
			  IMX350_ANA_GAIN_STEP, IMX350_ANA_GAIN_DEFAULT);

	v4l2_ctrl_new_std(ctrl_hdlr, &imx350_ctrl_ops, V4L2_CID_DIGITAL_GAIN,
			  IMX350_DGTL_GAIN_MIN, IMX350_DGTL_GAIN_MAX,
			  IMX350_DGTL_GAIN_STEP, IMX350_DGTL_GAIN_DEFAULT);

	v4l2_ctrl_new_std_menu_items(ctrl_hdlr, &imx350_ctrl_ops,
				     V4L2_CID_TEST_PATTERN,
				     ARRAY_SIZE(imx350_test_pattern_menu) - 1,
				     0, 0, imx350_test_pattern_menu);
	if (ctrl_hdlr->error) {
		ret = ctrl_hdlr->error;
		dev_err(imx350->dev, "control init failed: %d\n", ret);
		goto err_free;
	}

	ret = v4l2_fwnode_device_parse(imx350->dev, &props);
	if (ret)
		goto err_free;

	ret = v4l2_ctrl_new_fwnode_properties(ctrl_hdlr, &imx350_ctrl_ops,
					      &props);
	if (ret)
		goto err_free;

	imx350->sd.ctrl_handler = ctrl_hdlr;
	return 0;

err_free:
	v4l2_ctrl_handler_free(ctrl_hdlr);
	return ret;
}

static int imx350_check_hwcfg(struct device *dev)
{
	struct fwnode_handle *fwnode = dev_fwnode(dev);
	struct fwnode_handle *ep;
	struct v4l2_fwnode_endpoint bus_cfg = {
		.bus_type = V4L2_MBUS_CSI2_DPHY,
	};
	unsigned long link_freq_bitmap;
	int ret;

	if (!fwnode)
		return -ENXIO;

	ep = fwnode_graph_get_next_endpoint(fwnode, NULL);
	if (!ep)
		return -ENXIO;

	ret = v4l2_fwnode_endpoint_alloc_parse(ep, &bus_cfg);
	fwnode_handle_put(ep);
	if (ret)
		return ret;

	if (bus_cfg.bus.mipi_csi2.num_data_lanes != 4) {
		dev_err(dev, "only 4-lane CSI-2 D-PHY is supported (got %u)\n",
			bus_cfg.bus.mipi_csi2.num_data_lanes);
		ret = -EINVAL;
		goto out_free;
	}

	ret = v4l2_link_freq_to_bitmap(dev, bus_cfg.link_frequencies,
				       bus_cfg.nr_of_link_frequencies,
				       imx350_link_freq_menu,
				       ARRAY_SIZE(imx350_link_freq_menu),
				       &link_freq_bitmap);
	if (ret)
		dev_err(dev, "no supported link-frequencies in DT\n");

out_free:
	v4l2_fwnode_endpoint_free(&bus_cfg);
	return ret;
}

static int imx350_probe(struct i2c_client *client)
{
	struct imx350 *imx350;
	unsigned long freq;
	int ret;

	imx350 = devm_kzalloc(&client->dev, sizeof(*imx350), GFP_KERNEL);
	if (!imx350)
		return -ENOMEM;

	imx350->dev = &client->dev;

	ret = imx350_check_hwcfg(imx350->dev);
	if (ret)
		return ret;

	imx350->regmap = devm_cci_regmap_init_i2c(client, 16);
	if (IS_ERR(imx350->regmap))
		return dev_err_probe(imx350->dev, PTR_ERR(imx350->regmap),
				     "unable to initialize CCI regmap\n");

	imx350->clk = devm_v4l2_sensor_clk_get(imx350->dev, NULL);
	if (IS_ERR(imx350->clk))
		return dev_err_probe(imx350->dev, PTR_ERR(imx350->clk),
				     "failed to get clock\n");

	freq = clk_get_rate(imx350->clk);
	if (freq != IMX350_EXT_CLK_HZ)
		return dev_err_probe(imx350->dev, -EINVAL,
				     "external clock %lu Hz is not supported (need 24 MHz)\n",
				     freq);

	ret = devm_regulator_bulk_get_const(imx350->dev,
					    ARRAY_SIZE(imx350_supplies),
					    imx350_supplies,
					    &imx350->supplies);
	if (ret)
		return dev_err_probe(imx350->dev, ret,
				     "could not get regulators\n");

	imx350->reset_gpio = devm_gpiod_get_optional(imx350->dev, "reset",
						     GPIOD_OUT_HIGH);
	if (IS_ERR(imx350->reset_gpio))
		return dev_err_probe(imx350->dev, PTR_ERR(imx350->reset_gpio),
				     "failed to get reset GPIO\n");

	v4l2_i2c_subdev_init(&imx350->sd, client, &imx350_subdev_ops);

	ret = imx350_power_on(imx350->dev);
	if (ret)
		return ret;

	ret = imx350_identify_module(imx350);
	if (ret)
		goto err_power_off;

	ret = imx350_init_controls(imx350);
	if (ret)
		goto err_power_off;

	imx350->sd.internal_ops = &imx350_internal_ops;
	imx350->sd.flags |= V4L2_SUBDEV_FL_HAS_DEVNODE |
			    V4L2_SUBDEV_FL_HAS_EVENTS;
	imx350->sd.entity.ops = &imx350_subdev_entity_ops;
	imx350->sd.entity.function = MEDIA_ENT_F_CAM_SENSOR;

	imx350->pad.flags = MEDIA_PAD_FL_SOURCE;
	ret = media_entity_pads_init(&imx350->sd.entity, 1, &imx350->pad);
	if (ret)
		goto err_handler_free;

	imx350->sd.state_lock = imx350->ctrl_handler.lock;
	ret = v4l2_subdev_init_finalize(&imx350->sd);
	if (ret < 0)
		goto err_entity_cleanup;

	pm_runtime_set_active(imx350->dev);
	pm_runtime_enable(imx350->dev);
	pm_runtime_set_autosuspend_delay(imx350->dev, 1000);
	pm_runtime_use_autosuspend(imx350->dev);

	ret = v4l2_async_register_subdev_sensor(&imx350->sd);
	if (ret < 0)
		goto err_rpm_cleanup;

	pm_runtime_idle(imx350->dev);
	return 0;

err_rpm_cleanup:
	pm_runtime_disable(imx350->dev);
	pm_runtime_set_suspended(imx350->dev);
	pm_runtime_dont_use_autosuspend(imx350->dev);
	v4l2_subdev_cleanup(&imx350->sd);
err_entity_cleanup:
	media_entity_cleanup(&imx350->sd.entity);
err_handler_free:
	v4l2_ctrl_handler_free(imx350->sd.ctrl_handler);
err_power_off:
	imx350_power_off(imx350->dev);
	return ret;
}

static void imx350_remove(struct i2c_client *client)
{
	struct v4l2_subdev *sd = i2c_get_clientdata(client);
	struct imx350 *imx350 = to_imx350(sd);

	v4l2_async_unregister_subdev(sd);
	v4l2_subdev_cleanup(sd);
	media_entity_cleanup(&sd->entity);
	v4l2_ctrl_handler_free(sd->ctrl_handler);

	pm_runtime_disable(imx350->dev);
	if (!pm_runtime_status_suspended(imx350->dev)) {
		imx350_power_off(imx350->dev);
		pm_runtime_set_suspended(imx350->dev);
	}
	pm_runtime_dont_use_autosuspend(imx350->dev);
}

static const struct of_device_id imx350_of_match[] = {
	{ .compatible = "sony,imx350" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, imx350_of_match);

static struct i2c_driver imx350_i2c_driver = {
	.driver = {
		.name = "imx350",
		.of_match_table = imx350_of_match,
		.pm = pm_ptr(&imx350_pm_ops),
	},
	.probe = imx350_probe,
	.remove = imx350_remove,
};
module_i2c_driver(imx350_i2c_driver);

MODULE_DESCRIPTION("Sony IMX350 monochrome CMOS image sensor driver");
MODULE_LICENSE("GPL");
