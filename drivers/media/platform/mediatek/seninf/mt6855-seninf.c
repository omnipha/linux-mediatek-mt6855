// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2026 Omnipha
 *
 * MediaTek MT6855 SENINF Stage B1 V4L2 Media Controller host & MMIO driver.
 *
 * Stage A (#53) exposed /dev/media* and V4L2 async subdev binding for attached
 * CSI-2 sensors (Sony IMX355 on KingKong 11).
 *
 * Stage B1 (#55) attaches the CAM_MAIN (PD 9) and CSI_RX (PD 15) SCPSYS power
 * domains, enables the CAMSYS/TOPCKGEN SENINF clocks, maps seninf_top
 * (0x1a004000, size 0x4000), parses per-instance seninfN CSI-2 receiver child
 * nodes, verifies live SENINF MMIO reachability during probe, and exposes a
 * read-only debugfs register view (/sys/kernel/debug/mt6855-seninf/regs).
 *
 * Pixel streaming (CAMSV DMA + SMI LARB IOMMU) is deferred to Stage B2.
 */

#include <linux/clk.h>
#include <linux/debugfs.h>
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
#include <media/v4l2-device.h>
#include <media/v4l2-fwnode.h>
#include <media/v4l2-subdev.h>

#include "mt6855-seninf-regs.h"

#define MT6855_SENINF_MAX_INSTANCES	4
#define MT6855_SENINF_EFUSE_CELLS	4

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
	u32 reg_offset;
	unsigned int num_data_lanes;
	unsigned char data_lanes[V4L2_MBUS_CSI2_MAX_DATA_LANES];
	unsigned char clock_lane;
	bool csi2_parsed;
};

struct mt6855_seninf {
	struct device *dev;
	void __iomem *base;
	resource_size_t base_size;
	struct dev_pm_domain_list *pd_list;
	struct clk_bulk_data *clks;
	int num_clks;
	struct mt6855_seninf_inst instances[MT6855_SENINF_MAX_INSTANCES];
	unsigned int num_instances;
	u32 csi_efuse[MT6855_SENINF_EFUSE_CELLS];
	bool csi_efuse_valid[MT6855_SENINF_EFUSE_CELLS];
	struct dentry *debugfs_dir;
	struct media_device mdev;
	struct v4l2_device v4l2_dev;
	struct v4l2_subdev sd;
	struct media_pad sink_pad;
	struct v4l2_async_notifier notifier;
	struct v4l2_subdev *remote_sd;
	bool mdev_registered;
};

static int mt6855_seninf_s_stream(struct v4l2_subdev *sd, int enable)
{
	struct mt6855_seninf *seninf = container_of(sd, struct mt6855_seninf, sd);
	u32 off, lane_mask;
	int ret;

	if (!seninf->base || !seninf->num_instances)
		return -ENODEV;

	off = seninf->instances[0].reg_offset;
	if (enable) {
		ret = pm_runtime_resume_and_get(seninf->dev);
		if (ret)
			return ret;

		lane_mask = GENMASK(seninf->instances[0].num_data_lanes ?
				    seninf->instances[0].num_data_lanes - 1 : 3,
				    0);
		writel_relaxed(SENINF_CTRL_EN, seninf->base + off + SENINF_CTRL);
		writel_relaxed(lane_mask, seninf->base + off + SENINF_CSI2_EN);
		writel(SENINF_MUX_CTRL_0_EN,
		       seninf->base + off + SENINF_MUX_CTRL_0);

		if (seninf->remote_sd) {
			ret = v4l2_subdev_call(seninf->remote_sd, video,
					       s_stream, 1);
			if (ret && ret != -ENOIOCTLCMD) {
				writel_relaxed(0, seninf->base + off + SENINF_MUX_CTRL_0);
				writel_relaxed(0, seninf->base + off + SENINF_CSI2_EN);
				writel(0, seninf->base + off + SENINF_CTRL);
				pm_runtime_put_sync(seninf->dev);
				return ret;
			}
		}
	} else {
		if (seninf->remote_sd)
			v4l2_subdev_call(seninf->remote_sd, video, s_stream, 0);

		writel_relaxed(0, seninf->base + off + SENINF_MUX_CTRL_0);
		writel_relaxed(0, seninf->base + off + SENINF_CSI2_EN);
		writel(0, seninf->base + off + SENINF_CTRL);
		pm_runtime_put_sync(seninf->dev);
	}

	return 0;
}

static const struct v4l2_subdev_video_ops mt6855_seninf_video_ops = {
	.s_stream = mt6855_seninf_s_stream,
};

static const struct v4l2_subdev_ops mt6855_seninf_subdev_ops = {
	.video = &mt6855_seninf_video_ops,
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

	return 0;
}

static int mt6855_seninf_runtime_suspend(struct device *dev)
{
	struct mt6855_seninf *seninf = dev_get_drvdata(dev);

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
	seq_printf(s, "SENINF_TOP_CAM_MUX     (0x%04x) = 0x%08x\n",
		   SENINF_TOP_CAM_MUX_CTRL,
		   readl(seninf->base + SENINF_TOP_CAM_MUX_CTRL));
	seq_printf(s, "SENINF_CAM_MUX_CTRL1   (0x%04x) = 0x%08x\n",
		   SENINF_CAM_MUX_CTRL1,
		   readl(seninf->base + SENINF_CAM_MUX_CTRL1));
	seq_printf(s, "SENINF_CAM_MUX_CTRL2   (0x%04x) = 0x%08x\n",
		   SENINF_CAM_MUX_CTRL2,
		   readl(seninf->base + SENINF_CAM_MUX_CTRL2));
	seq_printf(s, "SENINF_CAM_MUX_IRQ_EN  (0x%04x) = 0x%08x\n",
		   SENINF_CAM_MUX_IRQ_EN,
		   readl(seninf->base + SENINF_CAM_MUX_IRQ_EN));
	seq_printf(s, "SENINF_CAM_MUX_IRQ_STA (0x%04x) = 0x%08x\n",
		   SENINF_CAM_MUX_IRQ_STATUS,
		   readl(seninf->base + SENINF_CAM_MUX_IRQ_STATUS));
	seq_printf(s, "SENINF_CAM_MUX0_CHK    (0x%04x) = 0x%08x\n",
		   SENINF_CAM_MUX0_CHK_RES,
		   readl(seninf->base + SENINF_CAM_MUX0_CHK_RES));
	seq_printf(s, "SENINF_CAM_MUX1_CHK    (0x%04x) = 0x%08x\n",
		   SENINF_CAM_MUX1_CHK_RES,
		   readl(seninf->base + SENINF_CAM_MUX1_CHK_RES));
	seq_printf(s, "SENINF_CAM_MUX2_CHK    (0x%04x) = 0x%08x\n",
		   SENINF_CAM_MUX2_CHK_RES,
		   readl(seninf->base + SENINF_CAM_MUX2_CHK_RES));
	seq_printf(s, "SENINF_CAM_MUX3_CHK    (0x%04x) = 0x%08x\n",
		   SENINF_CAM_MUX3_CHK_RES,
		   readl(seninf->base + SENINF_CAM_MUX3_CHK_RES));

	for (i = 0; i < seninf->num_instances; i++) {
		u32 off = seninf->instances[i].reg_offset;

		if (off + SENINF_MUX_IRQ_STATUS + 4 > seninf->base_size)
			continue;

		seq_printf(s, "=== %s (offset 0x%04x) ===\n",
			   seninf->instances[i].name, off);
		seq_printf(s, "  SENINF_CTRL          (0x%04x) = 0x%08x\n",
			   off + SENINF_CTRL,
			   readl(seninf->base + off + SENINF_CTRL));
		seq_printf(s, "  SENINF_CSI2_EN       (0x%04x) = 0x%08x\n",
			   off + SENINF_CSI2_EN,
			   readl(seninf->base + off + SENINF_CSI2_EN));
		seq_printf(s, "  SENINF_CSI2_IRQ_STA  (0x%04x) = 0x%08x\n",
			   off + SENINF_CSI2_IRQ_STATUS,
			   readl(seninf->base + off + SENINF_CSI2_IRQ_STATUS));
		seq_printf(s, "  SENINF_MUX_CTRL_0    (0x%04x) = 0x%08x\n",
			   off + SENINF_MUX_CTRL_0,
			   readl(seninf->base + off + SENINF_MUX_CTRL_0));
		seq_printf(s, "  SENINF_MUX_IRQ_STA   (0x%04x) = 0x%08x\n",
			   off + SENINF_MUX_IRQ_STATUS,
			   readl(seninf->base + off + SENINF_MUX_IRQ_STATUS));
		if (seninf->instances[i].csi2_parsed)
			seq_printf(s, "  CSI2 D-PHY           = %u data lanes (clk=%u)\n",
				   seninf->instances[i].num_data_lanes,
				   seninf->instances[i].clock_lane);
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

	pm_runtime_put_sync(seninf->dev);
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(mt6855_seninf_regs);

static int mt6855_seninf_notify_bound(struct v4l2_async_notifier *notifier,
				      struct v4l2_subdev *sd,
				      struct v4l2_async_connection *asc)
{
	struct mt6855_seninf *seninf =
		container_of(notifier, struct mt6855_seninf, notifier);
	int src_pad;
	int ret;

	src_pad = media_entity_get_fwnode_pad(&sd->entity, sd->fwnode,
					      MEDIA_PAD_FL_SOURCE);
	if (src_pad < 0)
		src_pad = 0;

	ret = media_create_pad_link(&sd->entity, src_pad,
				    &seninf->sd.entity, 0,
				    MEDIA_LNK_FL_ENABLED |
				    MEDIA_LNK_FL_IMMUTABLE);
	if (ret) {
		dev_err(seninf->dev, "failed to link %s:%d -> %s:0 (%d)\n",
			sd->entity.name, src_pad, seninf->sd.entity.name, ret);
		return ret;
	}

	seninf->remote_sd = sd;
	dev_info(seninf->dev, "bound sensor subdev %s\n", sd->name);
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

	dev_info(seninf->dev, "Stage B1 media graph ready (%u seninf instance%s)\n",
		 seninf->num_instances, seninf->num_instances == 1 ? "" : "s");
	return 0;
}

static const struct v4l2_async_notifier_operations mt6855_seninf_notify_ops = {
	.bound = mt6855_seninf_notify_bound,
	.complete = mt6855_seninf_notify_complete,
};

static int mt6855_seninf_parse_endpoints(struct mt6855_seninf *seninf)
{
	struct device *dev = seninf->dev;
	struct device_node *child;
	struct fwnode_handle *ep;
	struct v4l2_async_connection *asc;
	unsigned int num_eps = 0;

	/* Parse per-instance seninfN child nodes (e.g. seninf@0..seninf@3). */
	for_each_available_child_of_node(dev->of_node, child) {
		u32 idx = 0;
		struct mt6855_seninf_inst *inst;

		if (!of_node_name_prefix(child, "seninf"))
			continue;

		if (seninf->num_instances >= MT6855_SENINF_MAX_INSTANCES) {
			dev_warn(dev, "ignoring extra child %pOF\n", child);
			continue;
		}

		of_property_read_u32(child, "reg", &idx);
		inst = &seninf->instances[seninf->num_instances++];
		inst->index = idx;
		inst->reg_offset = idx * 0x1000;
		snprintf(inst->name, sizeof(inst->name), "seninf%u", idx + 1);

		dev_info(dev, "registered child %s (offset 0x%04x)\n",
			 inst->name, inst->reg_offset);

		fwnode_graph_for_each_endpoint(of_fwnode_handle(child), ep) {
			struct v4l2_fwnode_endpoint vep = {
				.bus_type = V4L2_MBUS_CSI2_DPHY,
			};

			if (!v4l2_fwnode_endpoint_parse(ep, &vep) &&
			    vep.bus.mipi_csi2.num_data_lanes > 0) {
				inst->num_data_lanes = vep.bus.mipi_csi2.num_data_lanes;
				inst->clock_lane = vep.bus.mipi_csi2.clock_lane;
				memcpy(inst->data_lanes,
				       vep.bus.mipi_csi2.data_lanes,
				       sizeof(inst->data_lanes));
				inst->csi2_parsed = true;
			}

			asc = v4l2_async_nf_add_fwnode_remote(&seninf->notifier,
							      ep,
							      struct v4l2_async_connection);
			if (IS_ERR(asc)) {
				fwnode_handle_put(ep);
				of_node_put(child);
				return PTR_ERR(asc);
			}
			num_eps++;
		}
	}

	/* Also support direct endpoints on the parent seninf node (Stage A compat). */
	fwnode_graph_for_each_endpoint(dev_fwnode(dev), ep) {
		asc = v4l2_async_nf_add_fwnode_remote(&seninf->notifier, ep,
						      struct v4l2_async_connection);
		if (IS_ERR(asc)) {
			fwnode_handle_put(ep);
			return PTR_ERR(asc);
		}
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
		seninf->base = devm_ioremap_resource(dev, res);
		if (IS_ERR(seninf->base))
			return dev_err_probe(dev, PTR_ERR(seninf->base),
					     "failed to map seninf_top MMIO\n");
		seninf->base_size = resource_size(res);
		dev_info(dev, "mapped seninf_top MMIO %pR (%pa bytes)\n",
			 res, &seninf->base_size);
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

	/* Stage B1 MMIO reachability proof: power ON PDs + clocks, read top regs. */
	if (seninf->base) {
		ret = pm_runtime_resume_and_get(dev);
		if (ret)
			return dev_err_probe(dev, ret,
					     "failed to resume SENINF PDs/clocks\n");

		top_ctrl = readl(seninf->base + SENINF_TOP_CTRL);
		mux0 = readl(seninf->base + SENINF_TOP_MUX_CTRL_0);
		mux1 = readl(seninf->base + SENINF_TOP_MUX_CTRL_1);
		cam_mux1 = readl(seninf->base + SENINF_CAM_MUX_CTRL1);
		cam_mux2 = readl(seninf->base + SENINF_CAM_MUX_CTRL2);

		dev_info(dev,
			 "SENINF_TOP live: CTRL=0x%08x MUX0=0x%08x MUX1=0x%08x CAM_MUX1=0x%08x CAM_MUX2=0x%08x (seninf_clk=%lu Hz)\n",
			 top_ctrl, mux0, mux1, cam_mux1, cam_mux2,
			 seninf->num_clks ? clk_get_rate(seninf->clks[0].clk) : 0UL);

		pm_runtime_put_sync(dev);
	}

	seninf->mdev.dev = dev;
	strscpy(seninf->mdev.model, "MT6855 SENINF", sizeof(seninf->mdev.model));
	media_device_init(&seninf->mdev);

	seninf->v4l2_dev.mdev = &seninf->mdev;
	ret = v4l2_device_register(dev, &seninf->v4l2_dev);
	if (ret)
		goto err_media_cleanup;

	v4l2_subdev_init(&seninf->sd, &mt6855_seninf_subdev_ops);
	seninf->sd.owner = THIS_MODULE;
	seninf->sd.dev = dev;
	seninf->sd.flags = V4L2_SUBDEV_FL_HAS_DEVNODE;
	strscpy(seninf->sd.name, "mt6855-seninf", sizeof(seninf->sd.name));
	seninf->sd.entity.function = MEDIA_ENT_F_VID_IF_BRIDGE;
	seninf->sink_pad.flags = MEDIA_PAD_FL_SINK;

	ret = media_entity_pads_init(&seninf->sd.entity, 1, &seninf->sink_pad);
	if (ret)
		goto err_v4l2_unreg;

	ret = v4l2_device_register_subdev(&seninf->v4l2_dev, &seninf->sd);
	if (ret)
		goto err_entity_cleanup;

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

	debugfs_remove_recursive(seninf->debugfs_dir);
	v4l2_async_nf_unregister(&seninf->notifier);
	v4l2_async_nf_cleanup(&seninf->notifier);
	if (seninf->mdev_registered)
		media_device_unregister(&seninf->mdev);
	v4l2_device_unregister_subdev(&seninf->sd);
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

MODULE_DESCRIPTION("MediaTek MT6855 SENINF Stage B1 V4L2 host and MMIO driver");
MODULE_LICENSE("GPL");
