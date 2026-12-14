// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2026 Omnipha
 *
 * MediaTek MT6855 SENINF Stage A V4L2 Media Controller host.
 *
 * Exposes a media device (/dev/media*) and V4L2 async subdev host so MIPI
 * CSI-2 camera sensors (e.g. Sony IMX355 on KingKong 11) bind into the V4L2
 * subdev graph (/dev/v4l-subdev*) for control/format/register verification
 * before Stage B (#55) adds CSI-2 PHY/SENINF MMIO, CAMSV DMA, SCPSYS camera
 * power domains, and SMI LARB IOMMU wiring.
 *
 * Stage A intentionally performs zero SENINF/CAMSYS MMIO accesses while
 * CAM_MAIN (PD 9) and CSI_RX (PD 15) remain unpowered.
 */

#include <linux/media.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/property.h>
#include <media/media-device.h>
#include <media/media-entity.h>
#include <media/v4l2-async.h>
#include <media/v4l2-device.h>
#include <media/v4l2-subdev.h>

struct mt6855_seninf {
	struct device *dev;
	struct media_device mdev;
	struct v4l2_device v4l2_dev;
	struct v4l2_subdev sd;
	struct media_pad sink_pad;
	struct v4l2_async_notifier notifier;
	bool mdev_registered;
};

static const struct v4l2_subdev_ops mt6855_seninf_subdev_ops = {};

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

	dev_info(seninf->dev, "Stage A media graph ready\n");
	return 0;
}

static const struct v4l2_async_notifier_operations mt6855_seninf_notify_ops = {
	.bound = mt6855_seninf_notify_bound,
	.complete = mt6855_seninf_notify_complete,
};

static int mt6855_seninf_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct mt6855_seninf *seninf;
	struct fwnode_handle *ep;
	struct v4l2_async_connection *asc;
	unsigned int num_eps = 0;
	int ret;

	seninf = devm_kzalloc(dev, sizeof(*seninf), GFP_KERNEL);
	if (!seninf)
		return -ENOMEM;

	seninf->dev = dev;
	platform_set_drvdata(pdev, seninf);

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

	fwnode_graph_for_each_endpoint(dev_fwnode(dev), ep) {
		asc = v4l2_async_nf_add_fwnode_remote(&seninf->notifier, ep,
						      struct v4l2_async_connection);
		if (IS_ERR(asc)) {
			fwnode_handle_put(ep);
			ret = PTR_ERR(asc);
			goto err_nf_cleanup;
		}
		num_eps++;
	}

	if (!num_eps) {
		dev_err(dev, "no remote sensor endpoints found\n");
		ret = -ENODEV;
		goto err_nf_cleanup;
	}

	ret = v4l2_async_nf_register(&seninf->notifier);
	if (ret)
		goto err_nf_cleanup;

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

	v4l2_async_nf_unregister(&seninf->notifier);
	v4l2_async_nf_cleanup(&seninf->notifier);
	if (seninf->mdev_registered)
		media_device_unregister(&seninf->mdev);
	v4l2_device_unregister_subdev(&seninf->sd);
	media_entity_cleanup(&seninf->sd.entity);
	v4l2_device_unregister(&seninf->v4l2_dev);
	media_device_cleanup(&seninf->mdev);
}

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
	},
};
module_platform_driver(mt6855_seninf_driver);

MODULE_DESCRIPTION("MediaTek MT6855 SENINF Stage A V4L2 media-graph host");
MODULE_LICENSE("GPL");
