/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (c) 2026 Omnipha
 *
 * MediaTek MT6855 ISP6s MIPI CSI-2 D-PHY RX, SENINF, and CAMSV DMA register
 * definitions. Offsets verified against live Cubot KingKong 11 hardware
 * (Stage B1) and stock MT6855 ISP6s drivers/libraries (Stage B2).
 */

#ifndef _MT6855_SENINF_REGS_H_
#define _MT6855_SENINF_REGS_H_

#include <linux/bits.h>
#include <linux/types.h>

struct device;
struct video_device;

/*
 * MIPI CSI-2 D-PHY RX Analog & Digital PHY (0x11c80000, 64 KiB)
 * 4 CSI ports (CSI0..3), 0x4000 stride per port:
 *   +0x0000: phyA (lanes 0/1 + clk)
 *   +0x1000: phyB (lanes 2/3)
 *   +0x2000: D-PHY digital RX
 *   +0x3000: C-PHY digital RX
 */
#define MIPI_RX_CSI_STRIDE		0x4000
#define MIPI_RX_PHYA_OFF		0x0000
#define MIPI_RX_PHYB_OFF		0x1000
#define MIPI_RX_DPHY_OFF		0x2000
#define MIPI_RX_CPHY_OFF		0x3000

/* phyA / phyB analog registers */
#define MIPI_RX_ANA00_CSI		0x0000
#define MIPI_RX_ANA00_BG_CORE_EN	BIT(0)
#define MIPI_RX_ANA00_BG_LPF_EN		BIT(1)
#define MIPI_RX_ANA00_DPHY_LANE_EN_MASK	GENMASK(10, 8)
#define MIPI_RX_ANA00_DPHY_CKMODE_MASK	GENMASK(14, 12)
#define MIPI_RX_ANA00_DPHY_CKMODE_L2	BIT(14)
#define MIPI_RX_ANA00_CPHY_EN		BIT(20)
#define MIPI_RX_ANA04_CSI		0x0004
#define MIPI_RX_ANA08_CSI		0x0008
#define MIPI_RX_ANA0C_CSI		0x000c
#define MIPI_RX_ANA10_CSI		0x0010
#define MIPI_RX_ANA14_CSI		0x0014
#define MIPI_RX_ANA18_CSI		0x0018
#define MIPI_RX_ANA1C_CSI		0x001c
#define MIPI_RX_ANA20_CSI		0x0020
#define MIPI_RX_ANA20_LDO_MASK		GENMASK(21, 16)
#define MIPI_RX_ANA24_CSI		0x0024
#define MIPI_RX_ANAF0_CSI		0x00f0

/* D-PHY digital RX registers */
#define MIPI_RX_DPHY_LANE_EN		0x0000
#define MIPI_RX_DPHY_LANE_EN_4LANE	(BIT(11) | BIT(10) | BIT(9) | BIT(8) | BIT(0))
#define MIPI_RX_DPHY_LANE_SEL		0x0004
#define MIPI_RX_DPHY_LANE_SEL_4LANE	0x80403102U
#define MIPI_RX_DPHY_CLK0_HS_PARAM	0x0010
#define MIPI_RX_DPHY_CLK1_HS_PARAM	0x0014
#define MIPI_RX_DPHY_SETTLE0		0x0020
#define MIPI_RX_DPHY_SETTLE1		0x0024
#define MIPI_RX_DPHY_SETTLE2		0x0028
#define MIPI_RX_DPHY_SETTLE3		0x002c

/* C-PHY digital RX registers (+0x3000) */
#define MIPI_RX_CPHY_TRIO_EN		0x0000
#define MIPI_RX_CPHY_T0_CTRL		0x0018

/* SENINF_TOP (0x1a004000, size 0x8000 covering seninf1..8) */
#define SENINF_TOP_CTRL			0x0000
#define SENINF_TOP_CMODEL_PAR		0x0004
#define SENINF_TOP_MUX_CTRL_0		0x0010
#define SENINF_TOP_MUX_CTRL_1		0x0014
#define SENINF_TOP_PHY_SENINF_CTL(csi)	(0x0060 + ((csi) * 4))
#define SENINF_TOP_CAM_MUX_CTRL0	0x0400
#define SENINF_TOP_CAM_MUX_CTRL1	0x0404
#define SENINF_TOP_CAM_MUX_CTRL2	0x0408
#define SENINF_TOP_CAM_MUX_EN		0x0410
#define SENINF_TOP_CAM_MUX_OPT(n)	(0x0420 + ((n) * 4))
#define SENINF_CAM_MUX_IRQ_EN		0x04a0
#define SENINF_CAM_MUX_IRQ_STATUS	0x04a8
#define SENINF_CAM_MUX_CHK_CTL(n)	(0x0500 + ((n) * 0x10))
#define SENINF_CAM_MUX_EXP(n)		(0x0504 + ((n) * 0x10))
#define SENINF_CAM_MUX_CHK_RES(n)	(0x0508 + ((n) * 0x10))
#define SENINF_CAM_MUX_ERR_RES(n)	(0x050c + ((n) * 0x10))

/* Per-instance SENINF (0x1000 stride per seninf1..8 starting at 0x1a004000) */
#define SENINF_CTRL			0x0200
#define SENINF_CTRL_EN			BIT(0)
#define SENINF_CTRL_CSI2_SW_RST		BIT(7)
#define SENINF_CSI2_CTRL		0x0210
#define SENINF_CSI2_CTRL_EN		BIT(0)
#define SENINF_TESTMDL_CON		0x0220
#define SENINF_TESTMDL_CON_EN		BIT(0)

/* Per-instance SENINF Test Generator (TG) */
#define SENINF_TG_TM_CTL		0x0608
#define SENINF_TG_TM_SIZE		0x060c
#define SENINF_TG_TM_CLK		0x0610
#define SENINF_TG_TM_DUMMYPXL		0x0618

/* Per-instance MIPI CSI-2 D-PHY RX MAC (ISP6s layout within 0x1000 slice) */
#define SENINF_CSI2_EN			0x0a00
#define SENINF_CSI2_EN_DATA_LANE0	BIT(0)
#define SENINF_CSI2_EN_DATA_LANE1	BIT(1)
#define SENINF_CSI2_EN_DATA_LANE2	BIT(2)
#define SENINF_CSI2_EN_DATA_LANE3	BIT(3)
#define SENINF_CSI2_OPT			0x0a04
#define SENINF_CSI2_HDR_MODE_0		0x0a08
#define SENINF_CSI2_RESYNC_MERGE_CTL	0x0a10
#define SENINF_CSI2_RESYNC_BYPASS	BIT(8)
#define SENINF_CSI2_IRQ_EN		0x0ac0
#define SENINF_CSI2_IRQ_STATUS		0x0ac8
#define SENINF_CSI2_DPHY_SYNC		0x0ae0
#define SENINF_CSI2_DPHY_SYNC_EN	BIT(17)

/* Per-instance SENINF MUX */
#define SENINF_MUX_CTRL_0		0x0d00
#define SENINF_MUX_CTRL_0_EN		BIT(0)
#define SENINF_MUX_CTRL_0_SW_RST	(BIT(1) | BIT(2))
#define SENINF_MUX_CTRL_1		0x0d04
#define SENINF_MUX_SRC_TEST_MODEL	0x1
#define SENINF_MUX_SRC_MIPI_SENSOR	0x8
#define SENINF_MUX_PIX_MODE_SHIFT	8
#define SENINF_MUX_PIX_MODE_MASK	GENMASK(9, 8)
#define SENINF_MUX_OPT			0x0d08
#define SENINF_MUX_INTEN		0x0d14
#define SENINF_MUX_IRQ_STATUS		0x0d18

/*
 * CAMSV (0x1a092000..0x1a097000, 4 KiB per camsv2..7 channel)
 * Exact ISP6s MT6855 register map verified from stock camera_isp.ko and
 * libimageio_plat_drv.so.
 */
#define CAMSV_MODULE_EN			0x0010
#define CAMSV_MODULE_EN_TG		BIT(0)
#define CAMSV_MODULE_EN_PAK		BIT(2)
#define CAMSV_MODULE_EN_PAK_SEL		BIT(3)
#define CAMSV_MODULE_EN_IMGO		BIT(4)
#define CAMSV_MODULE_EN_DB_EN		BIT(30)
#define CAMSV_MODULE_EN_DB_LOCK		BIT(31)

#define CAMSV_FMT_SEL			0x0014
#define CAMSV_FMT_SEL_RAW8		0x0
#define CAMSV_FMT_SEL_RAW10		0x1
#define CAMSV_FMT_SEL_RAW12		0x2
#define CAMSV_FMT_SEL_RAW14		0x3

#define CAMSV_INT_EN			0x0018
#define CAMSV_INT_STATUS		0x001c
#define CAMSV_INT_VS1			BIT(0)
#define CAMSV_INT_TG_ERR		BIT(4)
#define CAMSV_INT_TG_GBERR		BIT(5)
#define CAMSV_INT_TG_DROP		BIT(6)
#define CAMSV_INT_PASS1_DON		BIT(10)
#define CAMSV_INT_SW_PASS1_DON		BIT(11)
#define CAMSV_INT_PASS1_DON_ALT		BIT(12)
#define CAMSV_INT_IMGO_ERR		BIT(16)
#define CAMSV_INT_IMGO_OVERR		BIT(17)
#define CAMSV_INT_DONE_MASK		(CAMSV_INT_PASS1_DON | \
					 CAMSV_INT_SW_PASS1_DON | \
					 CAMSV_INT_PASS1_DON_ALT)

#define CAMSV_SW_CTL			0x0020
#define CAMSV_SW_CTL_IMGO_RST_TRIG	BIT(0)
#define CAMSV_SW_CTL_IMGO_RST_ST	BIT(1)
#define CAMSV_SW_CTL_SW_RST		BIT(2)

#define CAMSV_IMGO_FBC			0x002c
#define CAMSV_IMGO_FBC_RCNT_INC		BIT(0)

#define CAMSV_CLK_EN			0x0030
#define CAMSV_CLK_EN_TG_DP		BIT(0)
#define CAMSV_CLK_EN_PAK_DP		BIT(2)
#define CAMSV_CLK_EN_IMGO_DP		BIT(15)

#define CAMSV_PAK			0x004c
#define CAMSV_PAK_MODE_UNPACK		0x00
#define CAMSV_PAK_MODE_RAW8		0x08
#define CAMSV_PAK_MODE_RAW10		0x09
#define CAMSV_PAK_MODE_RAW12		0x0a
#define CAMSV_PAK_MODE_RAW14		0x0b
#define CAMSV_PAK_DBL_MODE_SHIFT	5
#define CAMSV_PAK_DBL_MODE_MASK		GENMASK(6, 5)

#define CAMSV_PAK_CONT			0x02d0
#define CAMSV_PAK_CONT_OBIT_MASK	GENMASK(20, 16)
#define CAMSV_PAK_CONT_OBIT_RAW10	(0x0eU << 16)

/* CAMSV Timing Generator (TG) */
#define CAMSV_TG_SEN_MODE		0x0130
#define CAMSV_TG_SEN_MODE_CMOS_EN	BIT(0)
#define CAMSV_TG_SEN_MODE_DBL_DATA_BUS	BIT(1)
#define CAMSV_TG_SEN_MODE_DBL_DATA_BUS1	BIT(13)
#define CAMSV_TG_VF_CON			0x0134
#define CAMSV_TG_VF_CON_VFDATA_EN	BIT(0)
#define CAMSV_TG_SEN_GRAB_PXL		0x0138
#define CAMSV_TG_SEN_GRAB_LIN		0x013c
#define CAMSV_TG_FRMSIZE_ST		0x0168
#define CAMSV_TG_INTER_ST		0x016c

/* CAMSV IMGO DMA */
#define CAMSV_SPECIAL_FUN_EN		0x0418
#define CAMSV_IMGO_BASE_ADDR		0x0420
#define CAMSV_IMGO_OFST_ADDR		0x0428
#define CAMSV_IMGO_XSIZE		0x0430
#define CAMSV_IMGO_YSIZE		0x0434
#define CAMSV_IMGO_STRIDE		0x0438
#define CAMSV_IMGO_STRIDE_BUS_EN	0x080f0000U
#define CAMSV_IMGO_CON			0x043c
#define CAMSV_IMGO_CON2			0x0440
#define CAMSV_IMGO_CON3			0x0444
#define CAMSV_IMGO_CROP			0x0448
#define CAMSV_DMA_ERR_CTRL		0x07b0
#define CAMSV_IMGO_ERR_STAT		0x07b4
#define CAMSV_DMA_RSV1			0x07c4

/* CAMSV Frame Header & FBC */
#define CAMSV_IMGO_FH_EN		0x0800
#define CAMSV_IMGO_FH_BASE_ADDR		0x0804
#define CAMSV_FBC_IMGO_CTL1		0x0a00
#define CAMSV_FBC_IMGO_CTL1_LOCK_EN	BIT(10)
#define CAMSV_FBC_IMGO_CTL1_EN		BIT(11)
#define CAMSV_FBC_IMGO_CTL1_DB_EN	BIT(15)
#define CAMSV_FBC_IMGO_CTL2		0x0a04

/* Cross-driver SENINF <-> CAMSV integration API */
struct v4l2_device *mt6855_seninf_get_v4l2_dev(struct device *seninf_dev);
int mt6855_seninf_link_camsv(struct device *seninf_dev,
			     struct video_device *vdev);
unsigned int mt6855_seninf_get_pix_mode(struct device *seninf_dev);
int mt6855_seninf_stream(struct device *seninf_dev, u32 width, u32 height,
			 u32 mipi_dt, bool enable);

#endif /* _MT6855_SENINF_REGS_H_ */
