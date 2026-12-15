// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2026 Omnipha
 *
 * MediaTek MT6855 ISP6s SENINF MIPI CSI-2 D-PHY RX & Media Controller host.
 *
 * Stage A (#53) exposed /dev/media* and V4L2 async subdev binding for attached
 * CSI-2 sensors (Sony IMX355 on KingKong 11).
 * Stage B1 (#55) attached CAM_MAIN (PD 9) and CSI_RX (PD 15) SCPSYS power
 * domains, enabled CAMSYS/TOPCKGEN SENINF clocks, and verified live SENINF_TOP
 * MMIO reachability.
 * Stage B2 (#55) adds MIPI_RX_ANA_CSI (0x11c80000) D-PHY RX setup, CSI efuse
 * readout, SENINF5 CSI-2 MAC + MUX + CAM_MUX routing, and live media-graph +
 * streaming integration with mt6855-camsv.
 */

#include <linux/clk.h>
#include <linux/debugfs.h>
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/media.h>
#include <linux/module.h>
#include <linux/nvmem-consumer.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm_domain.h>
#include <linux/pm_runtime.h>
#include <linux/property.h>
#include <linux/seq_file.h>
#include <media/media-device.h>
#include <media/media-entity.h>
#include <media/v4l2-async.h>
#include <media/v4l2-dev.h>
#include <media/v4l2-device.h>
#include <media/v4l2-fwnode.h>
#include <media/v4l2-subdev.h>

#include "mt6855-seninf-regs.h"

#define MT6855_SENINF_MAX_INSTANCES	8
#define MT6855_SENINF_MAX_PADS		(MT6855_SENINF_MAX_INSTANCES + 1)
#define MT6855_SENINF_EFUSE_CELLS	4
#define MT6855_SENINF_MIN_WIDTH		64U
#define MT6855_SENINF_MAX_WIDTH		8192U
#define MT6855_SENINF_MIN_HEIGHT	64U
#define MT6855_SENINF_MAX_HEIGHT	6144U
#define MT6855_SENINF_DEF_WIDTH		3280U
#define MT6855_SENINF_DEF_HEIGHT	2464U

static const u32 mt6855_seninf_mbus_codes[] = {
	MEDIA_BUS_FMT_SRGGB10_1X10,
	MEDIA_BUS_FMT_SGRBG10_1X10,
	MEDIA_BUS_FMT_SGBRG10_1X10,
	MEDIA_BUS_FMT_SBGGR10_1X10,
	MEDIA_BUS_FMT_Y10_1X10,
};

static unsigned int cam_mux = 2;
module_param(cam_mux, uint, 0644);
MODULE_PARM_DESC(cam_mux, "SENINF_CAM_MUX index routed to CAMSV2 (default 2)");

static unsigned int seninf_mux;
module_param(seninf_mux, uint, 0644);
MODULE_PARM_DESC(seninf_mux, "SENINF_MUX index (0..7, default 0)");

static bool test_pattern;
module_param(test_pattern, bool, 0644);
MODULE_PARM_DESC(test_pattern, "Use SENINF internal TG test model instead of CSI-2");

static const char *const mt6855_seninf_clk_names[] = {
	"CAMSYS_SENINF_CGPDN",
	"TOP_MUX_SENINF",
	"TOP_MUX_SENINF1",
	"TOP_MUX_SENINF2",
	"TOP_MUX_SENINF3",
};

static const char *const mt6855_seninf_pd_names[] = {
	"cam_main",
	"csi_rx",
};

struct mt6855_seninf_inst {
	char name[16];
	u32 index;
	u32 csi_port;
	u32 reg_offset;
	unsigned int sink_pad;
	enum v4l2_mbus_type bus_type;
	unsigned int num_data_lanes;
	unsigned char data_lanes[V4L2_MBUS_CSI2_MAX_DATA_LANES];
	unsigned char clock_lane;
	bool csi2_parsed;
	struct device_node *of_node;
	struct v4l2_subdev *remote_sd;
};

struct mt6855_seninf_asd {
	struct v4l2_async_connection base;
	struct mt6855_seninf_inst *inst;
	unsigned int sink_pad;
};

struct mt6855_seninf {
	struct device *dev;
	void __iomem *base;
	resource_size_t base_size;
	void __iomem *mipi_rx_base;
	resource_size_t mipi_rx_size;
	struct dev_pm_domain_list *pd_list;
	struct clk_bulk_data *clks;
	int num_clks;
	struct clk *clk_univpll_d6_d8;
	struct mt6855_seninf_inst instances[MT6855_SENINF_MAX_INSTANCES];
	unsigned int num_instances;
	unsigned int source_pad;
	u32 csi_efuse[MT6855_SENINF_EFUSE_CELLS];
	bool csi_efuse_valid[MT6855_SENINF_EFUSE_CELLS];
	struct dentry *debugfs_dir;
	struct media_device mdev;
	struct v4l2_device v4l2_dev;
	struct v4l2_subdev sd;
	struct media_pad pads[MT6855_SENINF_MAX_PADS];
	struct v4l2_async_notifier notifier;
	struct mt6855_seninf_inst *active_inst;
	bool mdev_registered;
	bool streaming;
};

static void mt6855_seninf_update_bits(void __iomem *reg, u32 mask, u32 val)
{
	u32 tmp = readl_relaxed(reg);

	tmp &= ~mask;
	tmp |= (val & mask);
	writel_relaxed(tmp, reg);
}

static void mt6855_seninf_phy_power(struct mt6855_seninf *seninf,
				    u32 csi_port, enum v4l2_mbus_type bus_type,
				    unsigned int num_lanes, bool on)
{
	void __iomem *phya, *phyb, *dphy, *cphy;
	bool is_cphy = (bus_type == V4L2_MBUS_CSI2_CPHY);
	u32 port_off;

	if (!seninf->mipi_rx_base)
		return;

	port_off = csi_port * MIPI_RX_CSI_STRIDE;
	if (port_off + MIPI_RX_CSI_STRIDE > seninf->mipi_rx_size)
		return;

	phya = seninf->mipi_rx_base + port_off + MIPI_RX_PHYA_OFF;
	phyb = seninf->mipi_rx_base + port_off + MIPI_RX_PHYB_OFF;
	dphy = seninf->mipi_rx_base + port_off + MIPI_RX_DPHY_OFF;
	cphy = seninf->mipi_rx_base + port_off + MIPI_RX_CPHY_OFF;

	/* Stock hal_csirx_phyA_power_on() on both phyA and phyB */
	for (unsigned int sub = 0; sub < 2; sub++) {
		void __iomem *p = sub ? phyb : phya;

		mt6855_seninf_update_bits(p + MIPI_RX_ANA20_CSI,
					  MIPI_RX_ANA20_LDO_MASK, 0);
		mt6855_seninf_update_bits(p + MIPI_RX_ANA00_CSI,
					  MIPI_RX_ANA00_BG_CORE_EN |
					  MIPI_RX_ANA00_BG_LPF_EN, 0);
	}
	usleep_range(200, 250);

	if (!on) {
		writel_relaxed(0, dphy + MIPI_RX_DPHY_LANE_EN);
		writel_relaxed(0, cphy + MIPI_RX_CPHY_TRIO_EN);
		mt6855_seninf_update_bits(phya + MIPI_RX_ANA00_CSI,
					  MIPI_RX_ANA00_CPHY_EN |
					  MIPI_RX_ANA00_DPHY_LANE_EN_MASK |
					  MIPI_RX_ANA00_DPHY_CKMODE_MASK, 0);
		mt6855_seninf_update_bits(phyb + MIPI_RX_ANA00_CSI,
					  MIPI_RX_ANA00_CPHY_EN |
					  MIPI_RX_ANA00_DPHY_LANE_EN_MASK |
					  MIPI_RX_ANA00_DPHY_CKMODE_MASK, 0);
		return;
	}

	for (unsigned int sub = 0; sub < 2; sub++) {
		void __iomem *p = sub ? phyb : phya;

		mt6855_seninf_update_bits(p + MIPI_RX_ANA00_CSI,
					  MIPI_RX_ANA00_BG_CORE_EN,
					  MIPI_RX_ANA00_BG_CORE_EN);
		usleep_range(30, 50);
		mt6855_seninf_update_bits(p + MIPI_RX_ANA00_CSI,
					  MIPI_RX_ANA00_BG_LPF_EN,
					  MIPI_RX_ANA00_BG_LPF_EN);
		udelay(2);
		mt6855_seninf_update_bits(p + MIPI_RX_ANA20_CSI,
					  MIPI_RX_ANA20_LDO_MASK,
					  MIPI_RX_ANA20_LDO_MASK);
	}
	udelay(2);

	/* Stock hal_csirx_phyA_init() + hal_csirx_phyA_setting() (D-PHY / C-PHY) */
	for (unsigned int sub = 0; sub < 2; sub++) {
		void __iomem *p = sub ? phyb : phya;

		mt6855_seninf_update_bits(p + MIPI_RX_ANA04_CSI, 0x7, 0x4);
		mt6855_seninf_update_bits(p + MIPI_RX_ANA04_CSI, 0x70, 0x40);
		mt6855_seninf_update_bits(p + MIPI_RX_ANA08_CSI,
					  0x70000000, 0x40000000);
		mt6855_seninf_update_bits(p + MIPI_RX_ANA08_CSI,
					  0x07000000, 0x04000000);
		mt6855_seninf_update_bits(p + MIPI_RX_ANA04_CSI, 0xf00, 0x800);
		mt6855_seninf_update_bits(p + MIPI_RX_ANA04_CSI,
					  0x70000, 0x20000);
		mt6855_seninf_update_bits(p + MIPI_RX_ANA24_CSI,
					  0xffff0000, 0x30030000);

		if (is_cphy) {
			/* Full stock hal_csirx_phyA_init() termination/CDR trims */
			mt6855_seninf_update_bits(p + MIPI_RX_ANAF0_CSI,
						  0x30000, 0x20000);
			mt6855_seninf_update_bits(p + MIPI_RX_ANA08_CSI,
						  0x31f1f, 0x01010);
			mt6855_seninf_update_bits(p + MIPI_RX_ANA0C_CSI,
						  0x1f1f, 0x1010);
			mt6855_seninf_update_bits(p + MIPI_RX_ANA10_CSI,
						  0x1f1f, 0x1010);
			mt6855_seninf_update_bits(p + MIPI_RX_ANA18_CSI,
						  0x3f3f3f3f, 0x00090909);
			mt6855_seninf_update_bits(p + MIPI_RX_ANA1C_CSI,
						  0x3f3f3f3f, 0x00090909);
			mt6855_seninf_update_bits(p + MIPI_RX_ANA14_CSI,
						  0xffff, 0x0357);
			mt6855_seninf_update_bits(p + MIPI_RX_ANA00_CSI,
						  BIT(22) | BIT(21) |
						  MIPI_RX_ANA00_CPHY_EN |
						  MIPI_RX_ANA00_DPHY_CKMODE_MASK |
						  MIPI_RX_ANA00_DPHY_LANE_EN_MASK,
						  MIPI_RX_ANA00_CPHY_EN);
		} else {
			mt6855_seninf_update_bits(p + MIPI_RX_ANA14_CSI,
						  0xffff, 0x0077);
			/* Clear CPHY_EN, enable D-PHY lanes L0/L1/L2, clock on phyA L2 */
			mt6855_seninf_update_bits(p + MIPI_RX_ANA00_CSI,
						  MIPI_RX_ANA00_CPHY_EN |
						  MIPI_RX_ANA00_DPHY_CKMODE_MASK |
						  MIPI_RX_ANA00_DPHY_LANE_EN_MASK,
						  MIPI_RX_ANA00_DPHY_LANE_EN_MASK |
						  (sub == 0 ? MIPI_RX_ANA00_DPHY_CKMODE_L2 : 0));
		}
	}

	if (is_cphy) {
		u32 trio_mask = GENMASK(num_lanes ? num_lanes - 1 : 2, 0) & 0xfU;

		/* Stock hal_csirx_cphy_init() + hal_csirx_cphy_setting() */
		mt6855_seninf_update_bits(cphy + MIPI_RX_CPHY_T0_CTRL,
					  BIT(4), BIT(4));
		mt6855_seninf_update_bits(cphy + MIPI_RX_CPHY_TRIO_EN,
					  0xf, trio_mask);
	} else {
		/* Stock hal_csirx_dphy_init() + hal_csirx_dphy_setting() (4-lane DPHY) */
		mt6855_seninf_update_bits(dphy + MIPI_RX_DPHY_CLK0_HS_PARAM,
					  0x00ff0000, 0);
		mt6855_seninf_update_bits(dphy + MIPI_RX_DPHY_CLK1_HS_PARAM,
					  0x00ff0000, 0);
		mt6855_seninf_update_bits(dphy + MIPI_RX_DPHY_SETTLE0, 0x00ff00ff,
					  (0x20 << 16) | 0x2);
		mt6855_seninf_update_bits(dphy + MIPI_RX_DPHY_SETTLE1, 0x00ff00ff,
					  (0x20 << 16) | 0x2);
		mt6855_seninf_update_bits(dphy + MIPI_RX_DPHY_SETTLE2, 0x00ff00ff,
					  (0x20 << 16) | 0x2);
		mt6855_seninf_update_bits(dphy + MIPI_RX_DPHY_SETTLE3, 0x00ff00ff,
					  (0x20 << 16) | 0x2);
		writel_relaxed(MIPI_RX_DPHY_LANE_SEL_4LANE,
			       dphy + MIPI_RX_DPHY_LANE_SEL);
		writel(MIPI_RX_DPHY_LANE_EN_4LANE, dphy + MIPI_RX_DPHY_LANE_EN);
	}
}

static void mt6855_seninf_set_top_mux(struct mt6855_seninf *seninf,
				      unsigned int mux_id, u32 seninf_idx)
{
	u32 reg_off = (mux_id < 4) ? SENINF_TOP_MUX_CTRL_0 :
				     SENINF_TOP_MUX_CTRL_1;
	unsigned int shift = (mux_id & 3) * 8;

	mt6855_seninf_update_bits(seninf->base + reg_off,
				  0xfU << shift,
				  (seninf_idx & 0xfU) << shift);
}

static void mt6855_seninf_set_cam_mux(struct mt6855_seninf *seninf,
				      unsigned int cmux, unsigned int mux_id,
				      u32 width, u32 height, u32 mipi_dt,
				      unsigned int pix_mode, bool enable)
{
	u32 ctrl_off;
	unsigned int shift;

	if (cmux >= 12)
		return;

	if (!enable) {
		mt6855_seninf_update_bits(seninf->base + SENINF_TOP_CAM_MUX_EN,
					  BIT(cmux), 0);
		return;
	}

	if (cmux < 4)
		ctrl_off = SENINF_TOP_CAM_MUX_CTRL0;
	else if (cmux < 8)
		ctrl_off = SENINF_TOP_CAM_MUX_CTRL1;
	else
		ctrl_off = SENINF_TOP_CAM_MUX_CTRL2;

	shift = (cmux & 3) * 8;
	mt6855_seninf_update_bits(seninf->base + ctrl_off,
				  0xfU << shift,
				  (mux_id & 0xfU) << shift);

	/* VC=0, DT=mipi_dt (0x2b for RAW10); bypass VC/DT check in test model */
	if (test_pattern)
		writel_relaxed(0, seninf->base + SENINF_TOP_CAM_MUX_OPT(cmux));
	else
		writel_relaxed(((mipi_dt & 0x3fU) << 16) | BIT(1) | BIT(0),
			       seninf->base + SENINF_TOP_CAM_MUX_OPT(cmux));

	/* Expected frame size (lines << 16 | pixels) and checker pixel mode */
	writel_relaxed(((height & 0xffffU) << 16) | (width & 0xffffU),
		       seninf->base + SENINF_CAM_MUX_EXP(cmux));
	mt6855_seninf_update_bits(seninf->base + SENINF_CAM_MUX_CHK_CTL(cmux),
				  0x3U, pix_mode & 0x3U);

	/* Clear pending IRQ status and enable CAM_MUX */
	writel_relaxed(0x3U << (cmux * 2),
		       seninf->base + SENINF_CAM_MUX_IRQ_STATUS);
	mt6855_seninf_update_bits(seninf->base + SENINF_TOP_CAM_MUX_EN,
				  BIT(cmux), BIT(cmux));
}

static unsigned int
mt6855_seninf_inst_pix_mode(const struct mt6855_seninf_inst *inst)
{
	/*
	 * C-PHY sensors (e.g. s5khm2sp 3-trio @ 1.496 Gsps = 1009.8 MPix/s)
	 * exceed the 1-pixel SENINF_MUX/CAMSV clock rate (~499.2 MHz) and
	 * require 4-pixel mode (pix_mode = 2 -> 4 pixels/clock) to avoid
	 * SENINF_MUX FIFO overflows and line drops.
	 */
	if (inst && inst->bus_type == V4L2_MBUS_CSI2_CPHY)
		return 2;

	return 0;
}

static struct mt6855_seninf_inst *
mt6855_seninf_find_active_inst(struct mt6855_seninf *seninf)
{
	struct media_link *link;

	list_for_each_entry(link, &seninf->sd.entity.links, list) {
		if (link->sink->entity == &seninf->sd.entity &&
		    (link->flags & MEDIA_LNK_FL_ENABLED) &&
		    link->sink->index < seninf->num_instances)
			return &seninf->instances[link->sink->index];
	}

	if (test_pattern && seninf->num_instances)
		return &seninf->instances[0];

	return NULL;
}

unsigned int mt6855_seninf_get_pix_mode(struct device *seninf_dev)
{
	struct mt6855_seninf *seninf = dev_get_drvdata(seninf_dev);
	struct mt6855_seninf_inst *inst;

	if (!seninf)
		return 0;

	inst = seninf->active_inst ? seninf->active_inst :
				     mt6855_seninf_find_active_inst(seninf);
	return mt6855_seninf_inst_pix_mode(inst);
}
EXPORT_SYMBOL_GPL(mt6855_seninf_get_pix_mode);

int mt6855_seninf_stream(struct device *seninf_dev, u32 width, u32 height,
			 u32 mipi_dt, bool enable)
{
	struct mt6855_seninf *seninf = dev_get_drvdata(seninf_dev);
	struct mt6855_seninf_inst *inst;
	u32 off, mux_off, lane_mask;
	unsigned int mux_id = seninf_mux & 7;
	unsigned int cmux = cam_mux;
	int ret;

	if (!seninf || !seninf->base || !seninf->num_instances)
		return -ENODEV;

	mux_off = mux_id * 0x1000;
	if (mux_off + SENINF_MUX_IRQ_STATUS + 4 > seninf->base_size)
		return -ERANGE;

	if (enable) {
		if (seninf->streaming)
			return 0;

		inst = mt6855_seninf_find_active_inst(seninf);
		if (!inst) {
			dev_err(seninf->dev,
				"no active sensor link enabled on mt6855-seninf\n");
			return -ENOLINK;
		}

		off = inst->reg_offset;
		if (off + SENINF_MUX_IRQ_STATUS + 4 > seninf->base_size)
			return -ERANGE;

		ret = pm_runtime_resume_and_get(seninf->dev);
		if (ret)
			return ret;

		bool is_cphy = (inst->bus_type == V4L2_MBUS_CSI2_CPHY);
		unsigned int num_lanes = inst->num_data_lanes ?
					 inst->num_data_lanes :
					 (is_cphy ? 3 : 4);

		lane_mask = GENMASK(num_lanes - 1, 0);

		/* 1. Power up and configure MIPI CSI-2 D-PHY/C-PHY RX & TOP PHY */
		if (!test_pattern) {
			mt6855_seninf_phy_power(seninf, inst->csi_port,
						inst->bus_type, num_lanes,
						true);
			/* Stock hal_csirx_seninf_top_setting(): 0x001 D-PHY, 0x002 C-PHY */
			mt6855_seninf_update_bits(seninf->base +
						  SENINF_TOP_PHY_SENINF_CTL(inst->csi_port),
						  0x303,
						  is_cphy ? 0x002 : 0x001);
		}

		/* 2. Enable SENINF instance & CSI-2 MAC (D-PHY or C-PHY) or TG */
		if (test_pattern) {
			mt6855_seninf_update_bits(seninf->base + off +
						  SENINF_TESTMDL_CON,
						  SENINF_TESTMDL_CON_EN,
						  SENINF_TESTMDL_CON_EN);
			writel_relaxed(SENINF_CTRL_EN,
				       seninf->base + off + SENINF_CTRL);
			mt6855_seninf_update_bits(seninf->base + off +
						  SENINF_TG_TM_CTL,
						  0x1f0, 0x0c0);
			writel_relaxed(((height & 0xffffU) << 16) |
				       (width & 0xffffU),
				       seninf->base + off + SENINF_TG_TM_SIZE);
			mt6855_seninf_update_bits(seninf->base + off +
						  SENINF_TG_TM_CLK, 0xff, 0x7);
			writel_relaxed((0x64U << 16) | 0x64U,
				       seninf->base + off +
				       SENINF_TG_TM_DUMMYPXL);
			mt6855_seninf_update_bits(seninf->base + off +
						  SENINF_TG_TM_CTL,
						  BIT(0), BIT(0));
		} else {
			/* Stock hal_csirx_seninf_setting(): CSI2_CTRL + CTRL */
			mt6855_seninf_update_bits(seninf->base + off +
						  SENINF_CSI2_CTRL,
						  SENINF_CSI2_CTRL_EN,
						  SENINF_CSI2_CTRL_EN);
			writel_relaxed(SENINF_CTRL_EN,
				       seninf->base + off + SENINF_CTRL);
			mt6855_seninf_update_bits(seninf->base + off +
						  SENINF_CSI2_DPHY_SYNC,
						  SENINF_CSI2_DPHY_SYNC_EN,
						  SENINF_CSI2_DPHY_SYNC_EN);
			mt6855_seninf_update_bits(seninf->base + off +
						  SENINF_CSI2_RESYNC_MERGE_CTL,
						  SENINF_CSI2_RESYNC_BYPASS,
						  SENINF_CSI2_RESYNC_BYPASS);
			if (is_cphy) {
				static const u32 cphy_hdr_lanes[] = {
					0x102, 0x202, 0x402, 0x502,
				};
				u32 hdr = cphy_hdr_lanes[min(num_lanes - 1, 3U)];

				mt6855_seninf_update_bits(seninf->base + off +
							  SENINF_CSI2_OPT,
							  BIT(0), BIT(0));
				mt6855_seninf_update_bits(seninf->base + off +
							  SENINF_CSI2_HDR_MODE_0,
							  0x7ff, hdr);
			} else {
				mt6855_seninf_update_bits(seninf->base + off +
							  SENINF_CSI2_OPT,
							  BIT(0), 0);
				mt6855_seninf_update_bits(seninf->base + off +
							  SENINF_CSI2_HDR_MODE_0,
							  0x7ff, 0);
			}
			writel_relaxed(lane_mask,
				       seninf->base + off + SENINF_CSI2_EN);
		}

		/* 3. Route SENINF instance -> SENINF_MUX -> SENINF_CAM_MUX */
		unsigned int pix_mode = mt6855_seninf_inst_pix_mode(inst);

		mt6855_seninf_set_top_mux(seninf, mux_id, inst->index);

		mt6855_seninf_update_bits(seninf->base + mux_off +
					  SENINF_MUX_CTRL_1,
					  SENINF_MUX_PIX_MODE_MASK | 0xfU,
					  (pix_mode << SENINF_MUX_PIX_MODE_SHIFT) |
					  (test_pattern ?
					   SENINF_MUX_SRC_TEST_MODEL :
					   SENINF_MUX_SRC_MIPI_SENSOR));
		mt6855_seninf_update_bits(seninf->base + mux_off +
					  SENINF_MUX_OPT,
					  BIT(17) | BIT(16), 0);
		mt6855_seninf_update_bits(seninf->base + mux_off +
					  SENINF_MUX_CTRL_0,
					  SENINF_MUX_CTRL_0_SW_RST,
					  SENINF_MUX_CTRL_0_SW_RST);
		mt6855_seninf_update_bits(seninf->base + mux_off +
					  SENINF_MUX_CTRL_0,
					  SENINF_MUX_CTRL_0_SW_RST, 0);
		mt6855_seninf_update_bits(seninf->base + mux_off +
					  SENINF_MUX_CTRL_0,
					  SENINF_MUX_CTRL_0_EN,
					  SENINF_MUX_CTRL_0_EN);

		mt6855_seninf_set_cam_mux(seninf, cmux, mux_id, width, height,
					  mipi_dt, pix_mode, true);

		/* 4. Start active remote sensor streaming */
		if (!test_pattern && inst->remote_sd) {
			ret = v4l2_subdev_call(inst->remote_sd, video,
					       s_stream, 1);
			if (ret && ret != -ENOIOCTLCMD) {
				dev_err(seninf->dev,
					"sensor %s s_stream(1) failed: %d\n",
					inst->remote_sd->name, ret);
				mt6855_seninf_set_cam_mux(seninf, cmux, mux_id,
							  0, 0, 0, 0, false);
				writel_relaxed(0, seninf->base + mux_off +
					       SENINF_MUX_CTRL_0);
				writel_relaxed(0, seninf->base + off +
					       SENINF_CSI2_EN);
				writel(0, seninf->base + off + SENINF_CTRL);
				mt6855_seninf_phy_power(seninf, inst->csi_port,
							inst->bus_type, 0,
							false);
				pm_runtime_put_sync(seninf->dev);
				return ret;
			}
		}

		seninf->active_inst = inst;
		seninf->streaming = true;
		dev_info(seninf->dev,
			 "streaming ON: %s (%s, csi%u, %u %s, %u-pix) -> mux%u -> cam_mux%u (%ux%u dt=0x%02x%s)\n",
			 inst->name,
			 inst->remote_sd ? inst->remote_sd->name : "none",
			 inst->csi_port, num_lanes,
			 is_cphy ? "C-PHY trios" : "D-PHY lanes",
			 1U << pix_mode,
			 mux_id, cmux, width, height, mipi_dt,
			 test_pattern ? " TEST_MODEL" : "");
	} else {
		if (!seninf->streaming)
			return 0;

		inst = seninf->active_inst ? seninf->active_inst :
					     &seninf->instances[0];
		off = inst->reg_offset;

		if (!test_pattern && inst->remote_sd)
			v4l2_subdev_call(inst->remote_sd, video, s_stream, 0);

		mt6855_seninf_set_cam_mux(seninf, cmux, mux_id, 0, 0, 0, 0, false);
		writel_relaxed(0, seninf->base + mux_off + SENINF_MUX_CTRL_0);
		if (test_pattern) {
			writel_relaxed(0, seninf->base + off + SENINF_TG_TM_CTL);
			writel_relaxed(0, seninf->base + off + SENINF_TESTMDL_CON);
		}
		writel_relaxed(0, seninf->base + off + SENINF_CSI2_EN);
		writel_relaxed(0, seninf->base + off + SENINF_CSI2_CTRL);
		writel(0, seninf->base + off + SENINF_CTRL);
		if (!test_pattern)
			mt6855_seninf_phy_power(seninf, inst->csi_port,
						inst->bus_type, 0, false);

		seninf->active_inst = NULL;
		seninf->streaming = false;
		pm_runtime_put_sync(seninf->dev);
	}

	return 0;
}
EXPORT_SYMBOL_GPL(mt6855_seninf_stream);

struct v4l2_device *mt6855_seninf_get_v4l2_dev(struct device *seninf_dev)
{
	struct mt6855_seninf *seninf = dev_get_drvdata(seninf_dev);

	return seninf ? &seninf->v4l2_dev : NULL;
}
EXPORT_SYMBOL_GPL(mt6855_seninf_get_v4l2_dev);

int mt6855_seninf_link_camsv(struct device *seninf_dev,
			     struct video_device *vdev)
{
	struct mt6855_seninf *seninf = dev_get_drvdata(seninf_dev);
	int ret;

	if (!seninf || !vdev)
		return -EINVAL;

	ret = media_create_pad_link(&seninf->sd.entity,
				    seninf->source_pad,
				    &vdev->entity, 0,
				    MEDIA_LNK_FL_ENABLED |
				    MEDIA_LNK_FL_IMMUTABLE);
	if (ret)
		dev_err(seninf->dev, "failed to link %s:%u -> %s:0 (%d)\n",
			seninf->sd.entity.name, seninf->source_pad,
			vdev->entity.name, ret);
	else
		dev_info(seninf->dev, "linked %s:%u -> %s:0\n",
			 seninf->sd.entity.name, seninf->source_pad,
			 vdev->entity.name);

	return ret;
}
EXPORT_SYMBOL_GPL(mt6855_seninf_link_camsv);

static bool mt6855_seninf_mbus_code_valid(u32 code)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(mt6855_seninf_mbus_codes); i++) {
		if (mt6855_seninf_mbus_codes[i] == code)
			return true;
	}

	return false;
}

static void mt6855_seninf_init_fmt(struct v4l2_mbus_framefmt *mf)
{
	mf->width = MT6855_SENINF_DEF_WIDTH;
	mf->height = MT6855_SENINF_DEF_HEIGHT;
	mf->code = MEDIA_BUS_FMT_SRGGB10_1X10;
	mf->field = V4L2_FIELD_NONE;
	mf->colorspace = V4L2_COLORSPACE_RAW;
	mf->xfer_func = V4L2_XFER_FUNC_NONE;
	mf->ycbcr_enc = V4L2_YCBCR_ENC_DEFAULT;
	mf->quantization = V4L2_QUANTIZATION_FULL_RANGE;
}

static int mt6855_seninf_init_state(struct v4l2_subdev *sd,
				    struct v4l2_subdev_state *state)
{
	struct mt6855_seninf *seninf = container_of(sd, struct mt6855_seninf, sd);
	unsigned int i;

	for (i = 0; i <= seninf->source_pad; i++) {
		struct v4l2_mbus_framefmt *mf =
			v4l2_subdev_state_get_format(state, i);

		if (mf)
			mt6855_seninf_init_fmt(mf);
	}

	return 0;
}

static int mt6855_seninf_enum_mbus_code(struct v4l2_subdev *sd,
					struct v4l2_subdev_state *state,
					struct v4l2_subdev_mbus_code_enum *code)
{
	if (code->index >= ARRAY_SIZE(mt6855_seninf_mbus_codes))
		return -EINVAL;

	code->code = mt6855_seninf_mbus_codes[code->index];
	return 0;
}

static int mt6855_seninf_enum_frame_size(struct v4l2_subdev *sd,
					 struct v4l2_subdev_state *state,
					 struct v4l2_subdev_frame_size_enum *fse)
{
	if (fse->index > 0)
		return -EINVAL;

	if (!mt6855_seninf_mbus_code_valid(fse->code))
		return -EINVAL;

	fse->min_width = MT6855_SENINF_MIN_WIDTH;
	fse->max_width = MT6855_SENINF_MAX_WIDTH;
	fse->min_height = MT6855_SENINF_MIN_HEIGHT;
	fse->max_height = MT6855_SENINF_MAX_HEIGHT;
	return 0;
}

static int mt6855_seninf_set_fmt(struct v4l2_subdev *sd,
				 struct v4l2_subdev_state *state,
				 struct v4l2_subdev_format *format)
{
	struct mt6855_seninf *seninf = container_of(sd, struct mt6855_seninf, sd);
	struct v4l2_mbus_framefmt *mf;

	if (format->pad == seninf->source_pad) {
		mf = v4l2_subdev_state_get_format(state, format->pad);
		if (!mf)
			return -EINVAL;
		format->format = *mf;
		return 0;
	}

	if (!mt6855_seninf_mbus_code_valid(format->format.code))
		format->format.code = MEDIA_BUS_FMT_SRGGB10_1X10;

	format->format.width = clamp_t(u32, ALIGN(format->format.width, 4),
				       MT6855_SENINF_MIN_WIDTH,
				       MT6855_SENINF_MAX_WIDTH);
	format->format.height = clamp_t(u32, ALIGN(format->format.height, 2),
					MT6855_SENINF_MIN_HEIGHT,
					MT6855_SENINF_MAX_HEIGHT);
	format->format.field = V4L2_FIELD_NONE;
	format->format.colorspace = V4L2_COLORSPACE_RAW;
	format->format.xfer_func = V4L2_XFER_FUNC_NONE;
	format->format.ycbcr_enc = V4L2_YCBCR_ENC_DEFAULT;
	format->format.quantization = V4L2_QUANTIZATION_FULL_RANGE;

	mf = v4l2_subdev_state_get_format(state, format->pad);
	if (!mf)
		return -EINVAL;
	*mf = format->format;

	/* Propagate sink pad format to the single pass-through source pad. */
	mf = v4l2_subdev_state_get_format(state, seninf->source_pad);
	if (mf)
		*mf = format->format;

	return 0;
}

static int mt6855_seninf_s_stream(struct v4l2_subdev *sd, int enable)
{
	struct mt6855_seninf *seninf = container_of(sd, struct mt6855_seninf, sd);
	struct v4l2_subdev_state *state;
	struct v4l2_mbus_framefmt *mf;
	u32 width = MT6855_SENINF_DEF_WIDTH;
	u32 height = MT6855_SENINF_DEF_HEIGHT;

	state = v4l2_subdev_lock_and_get_active_state(sd);
	mf = v4l2_subdev_state_get_format(state, seninf->source_pad);
	if (mf && mf->width && mf->height) {
		width = mf->width;
		height = mf->height;
	}
	v4l2_subdev_unlock_state(state);

	return mt6855_seninf_stream(seninf->dev, width, height, 0x2b, !!enable);
}

static const struct v4l2_subdev_internal_ops mt6855_seninf_internal_ops = {
	.init_state = mt6855_seninf_init_state,
};

static const struct v4l2_subdev_video_ops mt6855_seninf_video_ops = {
	.s_stream = mt6855_seninf_s_stream,
};

static const struct v4l2_subdev_pad_ops mt6855_seninf_pad_ops = {
	.enum_mbus_code = mt6855_seninf_enum_mbus_code,
	.enum_frame_size = mt6855_seninf_enum_frame_size,
	.get_fmt = v4l2_subdev_get_fmt,
	.set_fmt = mt6855_seninf_set_fmt,
};

static const struct v4l2_subdev_ops mt6855_seninf_subdev_ops = {
	.video = &mt6855_seninf_video_ops,
	.pad = &mt6855_seninf_pad_ops,
};

static int mt6855_seninf_runtime_resume(struct device *dev)
{
	struct mt6855_seninf *seninf = dev_get_drvdata(dev);
	int ret;

	ret = clk_bulk_prepare_enable(seninf->num_clks, seninf->clks);
	if (ret) {
		dev_err(dev, "failed to enable SENINF clocks: %d\n", ret);
		return ret;
	}

	if (seninf->clk_univpll_d6_d8) {
		ret = clk_prepare_enable(seninf->clk_univpll_d6_d8);
		if (ret) {
			clk_bulk_disable_unprepare(seninf->num_clks,
						   seninf->clks);
			return ret;
		}
	}

	return 0;
}

static int mt6855_seninf_runtime_suspend(struct device *dev)
{
	struct mt6855_seninf *seninf = dev_get_drvdata(dev);

	clk_disable_unprepare(seninf->clk_univpll_d6_d8);
	clk_bulk_disable_unprepare(seninf->num_clks, seninf->clks);
	return 0;
}

static int mt6855_seninf_regs_show(struct seq_file *s, void *unused)
{
	struct mt6855_seninf *seninf = s->private;
	unsigned int i;
	int ret;

	if (!seninf->base)
		return -ENODEV;

	ret = pm_runtime_resume_and_get(seninf->dev);
	if (ret)
		return ret;

	seq_puts(s, "=== MT6855 SENINF_TOP (0x1a004000) ===\n");
	seq_printf(s, "SENINF_TOP_CTRL        (0x%04x) = 0x%08x\n",
		   SENINF_TOP_CTRL, readl(seninf->base + SENINF_TOP_CTRL));
	seq_printf(s, "SENINF_TOP_CMODEL_PAR  (0x%04x) = 0x%08x\n",
		   SENINF_TOP_CMODEL_PAR,
		   readl(seninf->base + SENINF_TOP_CMODEL_PAR));
	seq_printf(s, "SENINF_TOP_MUX_CTRL_0  (0x%04x) = 0x%08x\n",
		   SENINF_TOP_MUX_CTRL_0,
		   readl(seninf->base + SENINF_TOP_MUX_CTRL_0));
	seq_printf(s, "SENINF_TOP_MUX_CTRL_1  (0x%04x) = 0x%08x\n",
		   SENINF_TOP_MUX_CTRL_1,
		   readl(seninf->base + SENINF_TOP_MUX_CTRL_1));
	seq_printf(s, "SENINF_TOP_CAM_MUX0    (0x%04x) = 0x%08x\n",
		   SENINF_TOP_CAM_MUX_CTRL0,
		   readl(seninf->base + SENINF_TOP_CAM_MUX_CTRL0));
	seq_printf(s, "SENINF_TOP_CAM_MUX1    (0x%04x) = 0x%08x\n",
		   SENINF_TOP_CAM_MUX_CTRL1,
		   readl(seninf->base + SENINF_TOP_CAM_MUX_CTRL1));
	seq_printf(s, "SENINF_TOP_CAM_MUX2    (0x%04x) = 0x%08x\n",
		   SENINF_TOP_CAM_MUX_CTRL2,
		   readl(seninf->base + SENINF_TOP_CAM_MUX_CTRL2));
	seq_printf(s, "SENINF_TOP_CAM_MUX_EN  (0x%04x) = 0x%08x\n",
		   SENINF_TOP_CAM_MUX_EN,
		   readl(seninf->base + SENINF_TOP_CAM_MUX_EN));
	seq_printf(s, "SENINF_CAM_MUX_IRQ_EN  (0x%04x) = 0x%08x\n",
		   SENINF_CAM_MUX_IRQ_EN,
		   readl(seninf->base + SENINF_CAM_MUX_IRQ_EN));
	seq_printf(s, "SENINF_CAM_MUX_IRQ_STA (0x%04x) = 0x%08x\n",
		   SENINF_CAM_MUX_IRQ_STATUS,
		   readl(seninf->base + SENINF_CAM_MUX_IRQ_STATUS));

	for (i = 0; i < 8; i++)
		seq_printf(s, "SENINF_CAM_MUX%u_CHK    (0x%04x) = 0x%08x (err=0x%08x opt=0x%08x)\n",
			   i, SENINF_CAM_MUX_CHK_RES(i),
			   readl(seninf->base + SENINF_CAM_MUX_CHK_RES(i)),
			   readl(seninf->base + SENINF_CAM_MUX_ERR_RES(i)),
			   readl(seninf->base + SENINF_TOP_CAM_MUX_OPT(i)));

	for (i = 0; i < seninf->num_instances; i++) {
		u32 off = seninf->instances[i].reg_offset;

		if (off + SENINF_MUX_IRQ_STATUS + 4 > seninf->base_size)
			continue;

		seq_printf(s, "=== %s (offset 0x%04x, csi%u) ===\n",
			   seninf->instances[i].name, off,
			   seninf->instances[i].csi_port);
		seq_printf(s, "  SENINF_TOP_PHY_CTL   (0x%04x) = 0x%08x\n",
			   SENINF_TOP_PHY_SENINF_CTL(seninf->instances[i].csi_port),
			   readl(seninf->base +
				 SENINF_TOP_PHY_SENINF_CTL(seninf->instances[i].csi_port)));
		seq_printf(s, "  SENINF_CTRL          (0x%04x) = 0x%08x CSI2_CTRL=0x%08x TM_CON=0x%08x\n",
			   off + SENINF_CTRL,
			   readl(seninf->base + off + SENINF_CTRL),
			   readl(seninf->base + off + SENINF_CSI2_CTRL),
			   readl(seninf->base + off + SENINF_TESTMDL_CON));
		seq_printf(s, "  SENINF_CSI2_EN       (0x%04x) = 0x%08x\n",
			   off + SENINF_CSI2_EN,
			   readl(seninf->base + off + SENINF_CSI2_EN));
		seq_printf(s, "  SENINF_CSI2_OPT      (0x%04x) = 0x%08x\n",
			   off + SENINF_CSI2_OPT,
			   readl(seninf->base + off + SENINF_CSI2_OPT));
		seq_printf(s, "  SENINF_CSI2_IRQ_STA  (0x%04x) = 0x%08x\n",
			   off + SENINF_CSI2_IRQ_STATUS,
			   readl(seninf->base + off + SENINF_CSI2_IRQ_STATUS));
		seq_printf(s, "  SENINF_MUX%u_CTRL0/1  (0x%04x) = 0x%08x / 0x%08x IRQ=0x%08x\n",
			   seninf_mux & 7,
			   ((seninf_mux & 7) * 0x1000) + SENINF_MUX_CTRL_0,
			   readl(seninf->base + ((seninf_mux & 7) * 0x1000) +
				 SENINF_MUX_CTRL_0),
			   readl(seninf->base + ((seninf_mux & 7) * 0x1000) +
				 SENINF_MUX_CTRL_1),
			   readl(seninf->base + ((seninf_mux & 7) * 0x1000) +
				 SENINF_MUX_IRQ_STATUS));
		if (seninf->instances[i].csi2_parsed)
			seq_printf(s, "  CSI2 %s           = %u data %s (clk=%u)\n",
				   seninf->instances[i].bus_type == V4L2_MBUS_CSI2_CPHY ?
				   "C-PHY" : "D-PHY",
				   seninf->instances[i].num_data_lanes,
				   seninf->instances[i].bus_type == V4L2_MBUS_CSI2_CPHY ?
				   "trios" : "lanes",
				   seninf->instances[i].clock_lane);

		if (seninf->mipi_rx_base &&
		    (seninf->instances[i].csi_port + 1) * MIPI_RX_CSI_STRIDE <=
		    seninf->mipi_rx_size) {
			u32 p = seninf->instances[i].csi_port * MIPI_RX_CSI_STRIDE;
			void __iomem *phya = seninf->mipi_rx_base + p;
			void __iomem *dphy = phya + MIPI_RX_DPHY_OFF;
			void __iomem *cphy = phya + MIPI_RX_CPHY_OFF;

			seq_printf(s, "  MIPI_RX_CSI%u ANA00   = 0x%08x ANA14=0x%08x ANA20=0x%08x\n",
				   seninf->instances[i].csi_port,
				   readl(phya + MIPI_RX_ANA00_CSI),
				   readl(phya + MIPI_RX_ANA14_CSI),
				   readl(phya + MIPI_RX_ANA20_CSI));
			seq_printf(s, "  MIPI_RX_CSI%u DPHY_EN = 0x%08x SEL=0x%08x CPHY_EN=0x%08x\n",
				   seninf->instances[i].csi_port,
				   readl(dphy + MIPI_RX_DPHY_LANE_EN),
				   readl(dphy + MIPI_RX_DPHY_LANE_SEL),
				   readl(cphy + MIPI_RX_CPHY_TRIO_EN));
		}
	}

	seq_puts(s, "=== CSI-2 Efuse ===\n");
	for (i = 0; i < MT6855_SENINF_EFUSE_CELLS; i++) {
		if (seninf->csi_efuse_valid[i])
			seq_printf(s, "  csi_efuse%u           = 0x%08x\n",
				   i, seninf->csi_efuse[i]);
		else
			seq_printf(s, "  csi_efuse%u           = (not wired)\n", i);
	}

	seq_puts(s, "=== Clocks ===\n");
	for (i = 0; i < (unsigned int)seninf->num_clks; i++)
		seq_printf(s, "  %-22s = %lu Hz\n",
			   seninf->clks[i].id,
			   clk_get_rate(seninf->clks[i].clk));
	if (seninf->clk_univpll_d6_d8)
		seq_printf(s, "  %-22s = %lu Hz\n",
			   "TOP_UNIVPLL_D6_D8",
			   clk_get_rate(seninf->clk_univpll_d6_d8));

	pm_runtime_put_sync(seninf->dev);
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(mt6855_seninf_regs);

static int mt6855_seninf_link_setup(struct media_entity *entity,
				    const struct media_pad *local,
				    const struct media_pad *remote, u32 flags)
{
	struct v4l2_subdev *sd = media_entity_to_v4l2_subdev(entity);
	struct mt6855_seninf *seninf = container_of(sd, struct mt6855_seninf, sd);
	struct media_link *link;

	if (!(local->flags & MEDIA_PAD_FL_SINK))
		return 0;

	if (seninf->streaming)
		return -EBUSY;

	if (flags & MEDIA_LNK_FL_ENABLED) {
		list_for_each_entry(link, &entity->links, list) {
			if (link->sink->entity == entity &&
			    link->sink != local &&
			    (link->flags & MEDIA_LNK_FL_ENABLED))
				return -EBUSY;
		}
	}

	return 0;
}

static const struct media_entity_operations mt6855_seninf_entity_ops = {
	.link_setup = mt6855_seninf_link_setup,
};

static int mt6855_seninf_notify_bound(struct v4l2_async_notifier *notifier,
				      struct v4l2_subdev *sd,
				      struct v4l2_async_connection *asc)
{
	struct mt6855_seninf *seninf =
		container_of(notifier, struct mt6855_seninf, notifier);
	struct mt6855_seninf_asd *asd =
		container_of(asc, struct mt6855_seninf_asd, base);
	unsigned int sink_pad = asd->sink_pad;
	u32 link_flags;
	int src_pad;
	int ret;

	src_pad = media_entity_get_fwnode_pad(&sd->entity, sd->fwnode,
					      MEDIA_PAD_FL_SOURCE);
	if (src_pad < 0)
		src_pad = 0;

	if (seninf->num_instances <= 1)
		link_flags = MEDIA_LNK_FL_ENABLED | MEDIA_LNK_FL_IMMUTABLE;
	else
		link_flags = sink_pad == 0 ? MEDIA_LNK_FL_ENABLED : 0;

	ret = media_create_pad_link(&sd->entity, src_pad,
				    &seninf->sd.entity,
				    sink_pad, link_flags);
	if (ret) {
		dev_err(seninf->dev, "failed to link %s:%d -> %s:%u (%d)\n",
			sd->entity.name, src_pad, seninf->sd.entity.name,
			sink_pad, ret);
		return ret;
	}

	if (asd->inst) {
		asd->inst->remote_sd = sd;
		dev_info(seninf->dev,
			 "bound sensor subdev %s on pad %u (%s, csi%u)\n",
			 sd->name, sink_pad, asd->inst->name,
			 asd->inst->csi_port);
	} else {
		dev_info(seninf->dev, "bound sensor subdev %s on pad %u\n",
			 sd->name, sink_pad);
	}
	return 0;
}

static int mt6855_seninf_notify_complete(struct v4l2_async_notifier *notifier)
{
	struct mt6855_seninf *seninf =
		container_of(notifier, struct mt6855_seninf, notifier);
	int ret;

	ret = v4l2_device_register_subdev_nodes(&seninf->v4l2_dev);
	if (ret) {
		dev_err(seninf->dev, "failed to register subdev nodes: %d\n",
			ret);
		return ret;
	}

	if (!seninf->mdev_registered) {
		ret = media_device_register(&seninf->mdev);
		if (ret) {
			dev_err(seninf->dev,
				"failed to register media device: %d\n", ret);
			return ret;
		}
		seninf->mdev_registered = true;
	}

	dev_info(seninf->dev, "Stage B2 media graph ready (%u seninf instance%s)\n",
		 seninf->num_instances, seninf->num_instances == 1 ? "" : "s");
	return 0;
}

static const struct v4l2_async_notifier_operations mt6855_seninf_notify_ops = {
	.bound = mt6855_seninf_notify_bound,
	.complete = mt6855_seninf_notify_complete,
};

static void mt6855_seninf_parse_instances(struct mt6855_seninf *seninf)
{
	struct device *dev = seninf->dev;
	struct device_node *child;

	/* Parse per-instance seninfN child nodes (e.g. seninf@0..seninf@7). */
	for_each_available_child_of_node(dev->of_node, child) {
		u32 idx = 0, csi_port;
		struct mt6855_seninf_inst *inst;

		if (!of_node_name_prefix(child, "seninf"))
			continue;

		if (seninf->num_instances >= MT6855_SENINF_MAX_INSTANCES) {
			dev_warn(dev, "ignoring extra child %pOF\n", child);
			continue;
		}

		of_property_read_u32(child, "reg", &idx);
		csi_port = idx / 2;
		of_property_read_u32(child, "mediatek,csi-port", &csi_port);

		inst = &seninf->instances[seninf->num_instances];
		inst->sink_pad = seninf->num_instances;
		seninf->num_instances++;
		inst->index = idx;
		inst->csi_port = csi_port;
		inst->bus_type = V4L2_MBUS_CSI2_DPHY;
		inst->reg_offset = idx * 0x1000;
		inst->of_node = of_node_get(child);
		snprintf(inst->name, sizeof(inst->name), "seninf%u", idx + 1);

		dev_info(dev, "registered child %s (offset 0x%04x, csi%u, pad %u)\n",
			 inst->name, inst->reg_offset, inst->csi_port,
			 inst->sink_pad);
	}

	seninf->source_pad = seninf->num_instances ? seninf->num_instances : 1;
}

static int mt6855_seninf_parse_endpoints(struct mt6855_seninf *seninf)
{
	struct device *dev = seninf->dev;
	struct fwnode_handle *ep;
	struct mt6855_seninf_asd *asd;
	unsigned int i, num_eps = 0;

	for (i = 0; i < seninf->num_instances; i++) {
		struct mt6855_seninf_inst *inst = &seninf->instances[i];

		fwnode_graph_for_each_endpoint(of_fwnode_handle(inst->of_node), ep) {
			struct v4l2_fwnode_endpoint vep = {
				.bus_type = V4L2_MBUS_UNKNOWN,
			};

			if (!v4l2_fwnode_endpoint_parse(ep, &vep) &&
			    (vep.bus_type == V4L2_MBUS_CSI2_DPHY ||
			     vep.bus_type == V4L2_MBUS_CSI2_CPHY) &&
			    vep.bus.mipi_csi2.num_data_lanes > 0) {
				inst->bus_type = vep.bus_type;
				inst->num_data_lanes = vep.bus.mipi_csi2.num_data_lanes;
				inst->clock_lane = vep.bus.mipi_csi2.clock_lane;
				memcpy(inst->data_lanes,
				       vep.bus.mipi_csi2.data_lanes,
				       sizeof(inst->data_lanes));
				inst->csi2_parsed = true;
			}

			asd = v4l2_async_nf_add_fwnode_remote(&seninf->notifier,
							      ep,
							      struct mt6855_seninf_asd);
			if (IS_ERR(asd)) {
				fwnode_handle_put(ep);
				return PTR_ERR(asd);
			}
			asd->inst = inst;
			asd->sink_pad = inst->sink_pad;
			num_eps++;
		}
		of_node_put(inst->of_node);
		inst->of_node = NULL;
	}

	/* Also support direct endpoints on the parent seninf node (Stage A compat). */
	fwnode_graph_for_each_endpoint(dev_fwnode(dev), ep) {
		asd = v4l2_async_nf_add_fwnode_remote(&seninf->notifier, ep,
						      struct mt6855_seninf_asd);
		if (IS_ERR(asd)) {
			fwnode_handle_put(ep);
			return PTR_ERR(asd);
		}
		asd->inst = NULL;
		asd->sink_pad = 0;
		num_eps++;
	}

	if (!num_eps) {
		dev_err(dev, "no remote sensor endpoints found\n");
		return -ENODEV;
	}

	return 0;
}

static int mt6855_seninf_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct mt6855_seninf *seninf;
	struct resource *res;
	u32 top_ctrl, mux0, mux1, cam_mux1, cam_mux2;
	int i, ret;

	seninf = devm_kzalloc(dev, sizeof(*seninf), GFP_KERNEL);
	if (!seninf)
		return -ENOMEM;

	seninf->dev = dev;
	platform_set_drvdata(pdev, seninf);

	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	if (res) {
		struct resource clamped = *res;

		/*
		 * SENINF1..8 live in 0x1a004000..0x1a00bfff (0x8000 bytes).
		 * 0x1a00c000 and 0x1a00d000 belong to smi_cam_sub_comm2/0;
		 * clamp larger DT regions so SMI sub-commons do not get -EBUSY.
		 */
		if (resource_size(&clamped) > 0x8000)
			clamped.end = clamped.start + 0x8000 - 1;

		seninf->base = devm_ioremap_resource(dev, &clamped);
		if (IS_ERR(seninf->base))
			return dev_err_probe(dev, PTR_ERR(seninf->base),
					     "failed to map seninf_top MMIO\n");
		seninf->base_size = resource_size(&clamped);
		dev_info(dev, "mapped seninf_top MMIO %pR (%pa bytes)\n",
			 &clamped, &seninf->base_size);
	}

	res = platform_get_resource(pdev, IORESOURCE_MEM, 1);
	if (res) {
		seninf->mipi_rx_base = devm_ioremap_resource(dev, res);
		if (IS_ERR(seninf->mipi_rx_base))
			return dev_err_probe(dev, PTR_ERR(seninf->mipi_rx_base),
					     "failed to map mipi_rx MMIO\n");
		seninf->mipi_rx_size = resource_size(res);
		dev_info(dev, "mapped mipi_rx MMIO %pR (%pa bytes)\n",
			 res, &seninf->mipi_rx_size);
	}

	/* Attach CAM_MAIN + CSI_RX multi-power-domains when wired in DT. */
	if (of_property_present(dev->of_node, "power-domains")) {
		static const struct dev_pm_domain_attach_data pd_data = {
			.pd_names = mt6855_seninf_pd_names,
			.num_pd_names = ARRAY_SIZE(mt6855_seninf_pd_names),
		};

		ret = devm_pm_domain_attach_list(dev, &pd_data,
						 &seninf->pd_list);
		if (ret < 0)
			return dev_err_probe(dev, ret,
					     "failed to attach CAM_MAIN/CSI_RX power domains\n");
		dev_info(dev, "attached %d SCPSYS power domains (cam_main, csi_rx)\n",
			 ret);
	}

	/* Acquire SENINF/CAMSYS clocks when wired in DT. */
	if (of_property_present(dev->of_node, "clocks")) {
		seninf->num_clks = ARRAY_SIZE(mt6855_seninf_clk_names);
		seninf->clks = devm_kcalloc(dev, seninf->num_clks,
					    sizeof(*seninf->clks), GFP_KERNEL);
		if (!seninf->clks)
			return -ENOMEM;

		for (i = 0; i < seninf->num_clks; i++)
			seninf->clks[i].id = mt6855_seninf_clk_names[i];

		ret = devm_clk_bulk_get(dev, seninf->num_clks, seninf->clks);
		if (ret)
			return dev_err_probe(dev, ret,
					     "failed to get SENINF clocks\n");

		seninf->clk_univpll_d6_d8 =
			devm_clk_get_optional(dev, "TOP_UNIVPLL_D6_D8");
		if (IS_ERR(seninf->clk_univpll_d6_d8))
			return dev_err_probe(dev,
					     PTR_ERR(seninf->clk_univpll_d6_d8),
					     "failed to get TOP_UNIVPLL_D6_D8\n");
	}

	/* Read optional CSI-2 D-PHY RX efuse calibration cells (csi_efuse0..3). */
	for (i = 0; i < MT6855_SENINF_EFUSE_CELLS; i++) {
		char cell_name[16];
		u32 val = 0;

		snprintf(cell_name, sizeof(cell_name), "csi_efuse%d", i);
		if (!nvmem_cell_read_u32(dev, cell_name, &val)) {
			seninf->csi_efuse[i] = val;
			seninf->csi_efuse_valid[i] = true;
		}
	}

	ret = devm_pm_runtime_enable(dev);
	if (ret)
		return ret;

	/* MMIO reachability proof: power ON PDs + clocks, read top regs. */
	if (seninf->base) {
		ret = pm_runtime_resume_and_get(dev);
		if (ret)
			return dev_err_probe(dev, ret,
					     "failed to resume SENINF PDs/clocks\n");

		top_ctrl = readl(seninf->base + SENINF_TOP_CTRL);
		mux0 = readl(seninf->base + SENINF_TOP_MUX_CTRL_0);
		mux1 = readl(seninf->base + SENINF_TOP_MUX_CTRL_1);
		cam_mux1 = readl(seninf->base + SENINF_TOP_CAM_MUX_CTRL1);
		cam_mux2 = readl(seninf->base + SENINF_TOP_CAM_MUX_CTRL2);

		dev_info(dev,
			 "SENINF_TOP live: CTRL=0x%08x MUX0=0x%08x MUX1=0x%08x CAM_MUX1=0x%08x CAM_MUX2=0x%08x (seninf_clk=%lu Hz)\n",
			 top_ctrl, mux0, mux1, cam_mux1, cam_mux2,
			 seninf->num_clks ? clk_get_rate(seninf->clks[0].clk) : 0UL);

		pm_runtime_put_sync(dev);
	}

	seninf->mdev.dev = dev;
	strscpy(seninf->mdev.driver_name, "mtk-seninf",
		sizeof(seninf->mdev.driver_name));
	strscpy(seninf->mdev.model, "MT6855 SENINF", sizeof(seninf->mdev.model));
	media_device_init(&seninf->mdev);

	seninf->v4l2_dev.mdev = &seninf->mdev;
	ret = v4l2_device_register(dev, &seninf->v4l2_dev);
	if (ret)
		goto err_media_cleanup;

	mt6855_seninf_parse_instances(seninf);

	v4l2_subdev_init(&seninf->sd, &mt6855_seninf_subdev_ops);
	seninf->sd.internal_ops = &mt6855_seninf_internal_ops;
	seninf->sd.owner = THIS_MODULE;
	seninf->sd.dev = dev;
	seninf->sd.flags = V4L2_SUBDEV_FL_HAS_DEVNODE;
	strscpy(seninf->sd.name, "mt6855-seninf", sizeof(seninf->sd.name));
	seninf->sd.entity.function = MEDIA_ENT_F_VID_IF_BRIDGE;
	seninf->sd.entity.ops = &mt6855_seninf_entity_ops;

	for (i = 0; i < (int)seninf->source_pad; i++)
		seninf->pads[i].flags = MEDIA_PAD_FL_SINK;
	seninf->pads[seninf->source_pad].flags = MEDIA_PAD_FL_SOURCE;

	ret = media_entity_pads_init(&seninf->sd.entity,
				     seninf->source_pad + 1, seninf->pads);
	if (ret)
		goto err_v4l2_unreg;

	ret = v4l2_subdev_init_finalize(&seninf->sd);
	if (ret)
		goto err_entity_cleanup;

	ret = v4l2_device_register_subdev(&seninf->v4l2_dev, &seninf->sd);
	if (ret)
		goto err_subdev_cleanup;

	v4l2_async_nf_init(&seninf->notifier, &seninf->v4l2_dev);
	seninf->notifier.ops = &mt6855_seninf_notify_ops;

	ret = mt6855_seninf_parse_endpoints(seninf);
	if (ret)
		goto err_nf_cleanup;

	ret = v4l2_async_nf_register(&seninf->notifier);
	if (ret)
		goto err_nf_cleanup;

	if (seninf->base) {
		seninf->debugfs_dir = debugfs_create_dir("mt6855-seninf", NULL);
		debugfs_create_file("regs", 0444, seninf->debugfs_dir, seninf,
				    &mt6855_seninf_regs_fops);
	}

	return 0;

err_nf_cleanup:
	v4l2_async_nf_cleanup(&seninf->notifier);
	v4l2_device_unregister_subdev(&seninf->sd);
err_subdev_cleanup:
	v4l2_subdev_cleanup(&seninf->sd);
err_entity_cleanup:
	media_entity_cleanup(&seninf->sd.entity);
err_v4l2_unreg:
	v4l2_device_unregister(&seninf->v4l2_dev);
err_media_cleanup:
	media_device_cleanup(&seninf->mdev);
	return ret;
}

static void mt6855_seninf_remove(struct platform_device *pdev)
{
	struct mt6855_seninf *seninf = platform_get_drvdata(pdev);

	if (seninf->streaming)
		mt6855_seninf_stream(seninf->dev, 0, 0, 0, false);

	debugfs_remove_recursive(seninf->debugfs_dir);
	v4l2_async_nf_unregister(&seninf->notifier);
	v4l2_async_nf_cleanup(&seninf->notifier);
	if (seninf->mdev_registered)
		media_device_unregister(&seninf->mdev);
	v4l2_device_unregister_subdev(&seninf->sd);
	v4l2_subdev_cleanup(&seninf->sd);
	media_entity_cleanup(&seninf->sd.entity);
	v4l2_device_unregister(&seninf->v4l2_dev);
	media_device_cleanup(&seninf->mdev);
}

static const struct dev_pm_ops mt6855_seninf_pm_ops = {
	RUNTIME_PM_OPS(mt6855_seninf_runtime_suspend,
		       mt6855_seninf_runtime_resume, NULL)
};

static const struct of_device_id mt6855_seninf_of_match[] = {
	{ .compatible = "mediatek,mt6855-seninf" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, mt6855_seninf_of_match);

static struct platform_driver mt6855_seninf_driver = {
	.probe = mt6855_seninf_probe,
	.remove = mt6855_seninf_remove,
	.driver = {
		.name = "mt6855-seninf",
		.of_match_table = mt6855_seninf_of_match,
		.pm = pm_ptr(&mt6855_seninf_pm_ops),
	},
};
module_platform_driver(mt6855_seninf_driver);

MODULE_DESCRIPTION("MediaTek MT6855 SENINF MIPI CSI-2 receiver and Media Controller host");
MODULE_LICENSE("GPL");
