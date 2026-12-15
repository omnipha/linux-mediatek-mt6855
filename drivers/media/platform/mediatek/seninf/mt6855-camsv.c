// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2026 Omnipha
 *
 * MediaTek MT6855 ISP6s CAMSV V4L2 raw-capture DMA engine groundwork (#55 Stage B2).
 *
 * Exposes a videobuf2-dma-contig V4L2 capture video device per enabled CAMSV
 * channel (camsv2..7 at 0x1a092000..0x1a097000, SPIs 143..146/150/151) paired
 * with SMI LARB13 / MT6855 M4U IOMMU. Frame capture streaming remains gated on
 * Stage B2 on-device verification.
 */

#include <linux/clk.h>
#include <linux/dma-mapping.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <linux/spinlock.h>
#include <media/media-entity.h>
#include <media/v4l2-dev.h>
#include <media/v4l2-device.h>
#include <media/v4l2-ioctl.h>
#include <media/videobuf2-dma-contig.h>
#include <media/videobuf2-v4l2.h>

#include "mt6855-seninf-regs.h"

#define MT6855_CAMSV_DRV_NAME		"mt6855-camsv"
#define MT6855_CAMSV_MIN_WIDTH		64U
#define MT6855_CAMSV_MAX_WIDTH		8192U
#define MT6855_CAMSV_MIN_HEIGHT		64U
#define MT6855_CAMSV_MAX_HEIGHT		6144U
#define MT6855_CAMSV_DEF_WIDTH		3280U
#define MT6855_CAMSV_DEF_HEIGHT		2464U
#define MT6855_CAMSV_STRIDE_ALIGN	16U

struct mt6855_camsv_fmt {
	u32 fourcc;
	u8 bpp_num;
	u8 bpp_den;
	u8 hw_fmt;
};

static const struct mt6855_camsv_fmt mt6855_camsv_formats[] = {
	{
		.fourcc = V4L2_PIX_FMT_SRGGB10,
		.bpp_num = 16,
		.bpp_den = 8,
		.hw_fmt = CAMSV_FMT_SEL_RAW10,
	},
	{
		.fourcc = V4L2_PIX_FMT_SRGGB10P,
		.bpp_num = 10,
		.bpp_den = 8,
		.hw_fmt = CAMSV_FMT_SEL_RAW10,
	},
	{
		.fourcc = V4L2_PIX_FMT_SGRBG10,
		.bpp_num = 16,
		.bpp_den = 8,
		.hw_fmt = CAMSV_FMT_SEL_RAW10,
	},
	{
		.fourcc = V4L2_PIX_FMT_SGBRG10,
		.bpp_num = 16,
		.bpp_den = 8,
		.hw_fmt = CAMSV_FMT_SEL_RAW10,
	},
	{
		.fourcc = V4L2_PIX_FMT_SBGGR10,
		.bpp_num = 16,
		.bpp_den = 8,
		.hw_fmt = CAMSV_FMT_SEL_RAW10,
	},
};

struct mt6855_camsv_buffer {
	struct vb2_v4l2_buffer vb;
	struct list_head list;
	dma_addr_t dma_addr;
};

struct mt6855_camsv {
	struct device *dev;
	void __iomem *base;
	struct clk *clk;
	int irq;

	struct v4l2_device v4l2_dev;
	struct video_device vdev;
	struct media_pad pad;
	struct vb2_queue queue;
	struct mutex lock;

	spinlock_t buf_lock;
	struct list_head pending_bufs;
	struct mt6855_camsv_buffer *active_buf;
	unsigned int sequence;

	struct v4l2_pix_format pix_fmt;
	const struct mt6855_camsv_fmt *fmt_info;
};

static const struct mt6855_camsv_fmt *mt6855_camsv_find_fmt(u32 fourcc)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(mt6855_camsv_formats); i++) {
		if (mt6855_camsv_formats[i].fourcc == fourcc)
			return &mt6855_camsv_formats[i];
	}

	return &mt6855_camsv_formats[0];
}

static void mt6855_camsv_fill_pix_fmt(struct v4l2_pix_format *pix,
				      const struct mt6855_camsv_fmt *info)
{
	u32 raw_bpl;

	pix->width = clamp_t(u32, ALIGN(pix->width, 4),
			     MT6855_CAMSV_MIN_WIDTH, MT6855_CAMSV_MAX_WIDTH);
	pix->height = clamp_t(u32, ALIGN(pix->height, 2),
			      MT6855_CAMSV_MIN_HEIGHT, MT6855_CAMSV_MAX_HEIGHT);
	pix->pixelformat = info->fourcc;
	pix->field = V4L2_FIELD_NONE;
	pix->colorspace = V4L2_COLORSPACE_RAW;
	raw_bpl = DIV_ROUND_UP(pix->width * info->bpp_num, info->bpp_den);
	pix->bytesperline = ALIGN(raw_bpl, MT6855_CAMSV_STRIDE_ALIGN);
	pix->sizeimage = pix->bytesperline * pix->height;
}

static void mt6855_camsv_program_buf(struct mt6855_camsv *camsv,
				     struct mt6855_camsv_buffer *buf)
{
	u32 stride = camsv->pix_fmt.bytesperline;
	u32 xsize = stride ? stride - 1 : 0;
	u32 ysize = camsv->pix_fmt.height ? camsv->pix_fmt.height - 1 : 0;

	writel_relaxed(lower_32_bits(buf->dma_addr),
		       camsv->base + CAMSV_IMGO_BASE_ADDR);
	writel_relaxed(0, camsv->base + CAMSV_IMGO_OFST_ADDR);
	writel_relaxed(xsize, camsv->base + CAMSV_IMGO_XSIZE);
	writel_relaxed(ysize, camsv->base + CAMSV_IMGO_YSIZE);
	writel(stride, camsv->base + CAMSV_IMGO_STRIDE);
}

static irqreturn_t mt6855_camsv_irq_handler(int irq, void *data)
{
	struct mt6855_camsv *camsv = data;
	struct mt6855_camsv_buffer *done = NULL;
	unsigned long flags;
	u32 status;

	status = readl(camsv->base + CAMSV_INT_STATUS);
	if (!status)
		return IRQ_NONE;

	if (status & (CAMSV_INT_TG_ERR | CAMSV_INT_IMGO_ERR))
		dev_warn_ratelimited(camsv->dev,
				     "CAMSV DMA/TG error status=0x%08x\n",
				     status);

	if (status & (CAMSV_INT_PASS1_DON | CAMSV_INT_SW_PASS1_DON)) {
		spin_lock_irqsave(&camsv->buf_lock, flags);
		done = camsv->active_buf;
		camsv->active_buf = NULL;
		if (!list_empty(&camsv->pending_bufs)) {
			camsv->active_buf =
				list_first_entry(&camsv->pending_bufs,
						 struct mt6855_camsv_buffer,
						 list);
			list_del(&camsv->active_buf->list);
			mt6855_camsv_program_buf(camsv, camsv->active_buf);
		}
		spin_unlock_irqrestore(&camsv->buf_lock, flags);

		if (done) {
			done->vb.vb2_buf.timestamp = ktime_get_ns();
			done->vb.sequence = camsv->sequence++;
			done->vb.field = V4L2_FIELD_NONE;
			vb2_buffer_done(&done->vb.vb2_buf, VB2_BUF_STATE_DONE);
		}
	}

	return IRQ_HANDLED;
}

static int mt6855_camsv_queue_setup(struct vb2_queue *q,
				    unsigned int *num_buffers,
				    unsigned int *num_planes,
				    unsigned int sizes[],
				    struct device *alloc_devs[])
{
	struct mt6855_camsv *camsv = vb2_get_drv_priv(q);
	unsigned int size = camsv->pix_fmt.sizeimage;

	if (*num_planes)
		return sizes[0] < size ? -EINVAL : 0;

	*num_planes = 1;
	sizes[0] = size;
	return 0;
}

static int mt6855_camsv_buf_prepare(struct vb2_buffer *vb)
{
	struct mt6855_camsv *camsv = vb2_get_drv_priv(vb->vb2_queue);
	unsigned long size = camsv->pix_fmt.sizeimage;

	if (vb2_plane_size(vb, 0) < size)
		return -EINVAL;

	vb2_set_plane_payload(vb, 0, size);
	return 0;
}

static void mt6855_camsv_buf_queue(struct vb2_buffer *vb)
{
	struct mt6855_camsv *camsv = vb2_get_drv_priv(vb->vb2_queue);
	struct vb2_v4l2_buffer *vbuf = to_vb2_v4l2_buffer(vb);
	struct mt6855_camsv_buffer *buf =
		container_of(vbuf, struct mt6855_camsv_buffer, vb);
	unsigned long flags;

	buf->dma_addr = vb2_dma_contig_plane_dma_addr(vb, 0);

	spin_lock_irqsave(&camsv->buf_lock, flags);
	list_add_tail(&buf->list, &camsv->pending_bufs);
	spin_unlock_irqrestore(&camsv->buf_lock, flags);
}

static void mt6855_camsv_return_all_bufs(struct mt6855_camsv *camsv,
					 enum vb2_buffer_state state)
{
	struct mt6855_camsv_buffer *buf, *tmp;
	unsigned long flags;

	spin_lock_irqsave(&camsv->buf_lock, flags);
	if (camsv->active_buf) {
		vb2_buffer_done(&camsv->active_buf->vb.vb2_buf, state);
		camsv->active_buf = NULL;
	}
	list_for_each_entry_safe(buf, tmp, &camsv->pending_bufs, list) {
		list_del(&buf->list);
		vb2_buffer_done(&buf->vb.vb2_buf, state);
	}
	spin_unlock_irqrestore(&camsv->buf_lock, flags);
}

static int mt6855_camsv_start_streaming(struct vb2_queue *q,
					unsigned int count)
{
	struct mt6855_camsv *camsv = vb2_get_drv_priv(q);
	unsigned long flags;
	int ret;

	ret = pm_runtime_resume_and_get(camsv->dev);
	if (ret) {
		mt6855_camsv_return_all_bufs(camsv, VB2_BUF_STATE_QUEUED);
		return ret;
	}

	camsv->sequence = 0;

	/* Configure TG grab window, RAW format, and IMGO DMA for Stage B2 */
	writel_relaxed(camsv->fmt_info->hw_fmt, camsv->base + CAMSV_FMT_SEL);
	writel_relaxed(camsv->pix_fmt.width << 16,
		       camsv->base + CAMSV_TG_SEN_GRAB_PXL);
	writel_relaxed(camsv->pix_fmt.height << 16,
		       camsv->base + CAMSV_TG_SEN_GRAB_LIN);
	writel_relaxed(CAMSV_FBC_IMGO_CTL1_EN,
		       camsv->base + CAMSV_FBC_IMGO_CTL1);

	spin_lock_irqsave(&camsv->buf_lock, flags);
	if (!list_empty(&camsv->pending_bufs)) {
		camsv->active_buf =
			list_first_entry(&camsv->pending_bufs,
					 struct mt6855_camsv_buffer, list);
		list_del(&camsv->active_buf->list);
		mt6855_camsv_program_buf(camsv, camsv->active_buf);
	}
	spin_unlock_irqrestore(&camsv->buf_lock, flags);

	writel_relaxed(CAMSV_INT_PASS1_DON | CAMSV_INT_TG_ERR |
		       CAMSV_INT_IMGO_ERR, camsv->base + CAMSV_INT_EN);
	writel_relaxed(CAMSV_MODULE_EN_TG | CAMSV_MODULE_EN_IMGO |
		       CAMSV_MODULE_EN_PAK | CAMSV_MODULE_EN_DB_EN,
		       camsv->base + CAMSV_MODULE_EN);
	writel_relaxed(CAMSV_TG_SEN_MODE_CMOS_EN,
		       camsv->base + CAMSV_TG_SEN_MODE);
	writel(CAMSV_TG_VF_CON_VFDATA_EN, camsv->base + CAMSV_TG_VF_CON);

	return 0;
}

static void mt6855_camsv_stop_streaming(struct vb2_queue *q)
{
	struct mt6855_camsv *camsv = vb2_get_drv_priv(q);

	writel_relaxed(0, camsv->base + CAMSV_TG_VF_CON);
	writel_relaxed(0, camsv->base + CAMSV_INT_EN);
	writel(0, camsv->base + CAMSV_MODULE_EN);

	synchronize_irq(camsv->irq);
	mt6855_camsv_return_all_bufs(camsv, VB2_BUF_STATE_ERROR);
	pm_runtime_put_sync(camsv->dev);
}

static const struct vb2_ops mt6855_camsv_vb2_ops = {
	.queue_setup = mt6855_camsv_queue_setup,
	.buf_prepare = mt6855_camsv_buf_prepare,
	.buf_queue = mt6855_camsv_buf_queue,
	.start_streaming = mt6855_camsv_start_streaming,
	.stop_streaming = mt6855_camsv_stop_streaming,
};

static int mt6855_camsv_querycap(struct file *file, void *priv,
				 struct v4l2_capability *cap)
{
	strscpy(cap->driver, MT6855_CAMSV_DRV_NAME, sizeof(cap->driver));
	strscpy(cap->card, "MT6855 CAMSV Raw Capture", sizeof(cap->card));
	return 0;
}

static int mt6855_camsv_enum_fmt(struct file *file, void *priv,
				 struct v4l2_fmtdesc *f)
{
	if (f->index >= ARRAY_SIZE(mt6855_camsv_formats))
		return -EINVAL;

	f->pixelformat = mt6855_camsv_formats[f->index].fourcc;
	return 0;
}

static int mt6855_camsv_g_fmt(struct file *file, void *priv,
			      struct v4l2_format *f)
{
	struct mt6855_camsv *camsv = video_drvdata(file);

	f->fmt.pix = camsv->pix_fmt;
	return 0;
}

static int mt6855_camsv_try_fmt(struct file *file, void *priv,
				struct v4l2_format *f)
{
	const struct mt6855_camsv_fmt *info =
		mt6855_camsv_find_fmt(f->fmt.pix.pixelformat);

	mt6855_camsv_fill_pix_fmt(&f->fmt.pix, info);
	return 0;
}

static int mt6855_camsv_s_fmt(struct file *file, void *priv,
			      struct v4l2_format *f)
{
	struct mt6855_camsv *camsv = video_drvdata(file);
	const struct mt6855_camsv_fmt *info;

	if (vb2_is_busy(&camsv->queue))
		return -EBUSY;

	info = mt6855_camsv_find_fmt(f->fmt.pix.pixelformat);
	mt6855_camsv_fill_pix_fmt(&f->fmt.pix, info);
	camsv->fmt_info = info;
	camsv->pix_fmt = f->fmt.pix;
	return 0;
}

static const struct v4l2_ioctl_ops mt6855_camsv_ioctl_ops = {
	.vidioc_querycap = mt6855_camsv_querycap,
	.vidioc_enum_fmt_vid_cap = mt6855_camsv_enum_fmt,
	.vidioc_g_fmt_vid_cap = mt6855_camsv_g_fmt,
	.vidioc_try_fmt_vid_cap = mt6855_camsv_try_fmt,
	.vidioc_s_fmt_vid_cap = mt6855_camsv_s_fmt,
	.vidioc_reqbufs = vb2_ioctl_reqbufs,
	.vidioc_querybuf = vb2_ioctl_querybuf,
	.vidioc_qbuf = vb2_ioctl_qbuf,
	.vidioc_dqbuf = vb2_ioctl_dqbuf,
	.vidioc_create_bufs = vb2_ioctl_create_bufs,
	.vidioc_prepare_buf = vb2_ioctl_prepare_buf,
	.vidioc_streamon = vb2_ioctl_streamon,
	.vidioc_streamoff = vb2_ioctl_streamoff,
};

static const struct v4l2_file_operations mt6855_camsv_fops = {
	.owner = THIS_MODULE,
	.open = v4l2_fh_open,
	.release = vb2_fop_release,
	.read = vb2_fop_read,
	.poll = vb2_fop_poll,
	.unlocked_ioctl = video_ioctl2,
	.mmap = vb2_fop_mmap,
};

static int mt6855_camsv_runtime_resume(struct device *dev)
{
	struct mt6855_camsv *camsv = dev_get_drvdata(dev);

	return clk_prepare_enable(camsv->clk);
}

static int mt6855_camsv_runtime_suspend(struct device *dev)
{
	struct mt6855_camsv *camsv = dev_get_drvdata(dev);

	clk_disable_unprepare(camsv->clk);
	return 0;
}

static const struct dev_pm_ops mt6855_camsv_pm_ops = {
	RUNTIME_PM_OPS(mt6855_camsv_runtime_suspend,
		       mt6855_camsv_runtime_resume, NULL)
};

static int mt6855_camsv_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct mt6855_camsv *camsv;
	int ret;

	camsv = devm_kzalloc(dev, sizeof(*camsv), GFP_KERNEL);
	if (!camsv)
		return -ENOMEM;

	camsv->dev = dev;
	mutex_init(&camsv->lock);
	spin_lock_init(&camsv->buf_lock);
	INIT_LIST_HEAD(&camsv->pending_bufs);
	platform_set_drvdata(pdev, camsv);

	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(34));
	if (ret)
		return ret;

	camsv->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(camsv->base))
		return PTR_ERR(camsv->base);

	camsv->clk = devm_clk_get(dev, NULL);
	if (IS_ERR(camsv->clk))
		return dev_err_probe(dev, PTR_ERR(camsv->clk),
				     "failed to get CAMSV clock\n");

	camsv->irq = platform_get_irq(pdev, 0);
	if (camsv->irq < 0)
		return camsv->irq;

	ret = devm_request_irq(dev, camsv->irq, mt6855_camsv_irq_handler,
			       0, dev_name(dev), camsv);
	if (ret)
		return dev_err_probe(dev, ret, "failed to request CAMSV IRQ\n");

	camsv->fmt_info = &mt6855_camsv_formats[0];
	camsv->pix_fmt.width = MT6855_CAMSV_DEF_WIDTH;
	camsv->pix_fmt.height = MT6855_CAMSV_DEF_HEIGHT;
	mt6855_camsv_fill_pix_fmt(&camsv->pix_fmt, camsv->fmt_info);

	ret = devm_pm_runtime_enable(dev);
	if (ret)
		return ret;

	ret = v4l2_device_register(dev, &camsv->v4l2_dev);
	if (ret)
		return ret;

	camsv->queue.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	camsv->queue.io_modes = VB2_MMAP | VB2_DMABUF;
	camsv->queue.drv_priv = camsv;
	camsv->queue.buf_struct_size = sizeof(struct mt6855_camsv_buffer);
	camsv->queue.ops = &mt6855_camsv_vb2_ops;
	camsv->queue.mem_ops = &vb2_dma_contig_memops;
	camsv->queue.timestamp_flags = V4L2_BUF_FLAG_TIMESTAMP_MONOTONIC;
	camsv->queue.min_queued_buffers = 2;
	camsv->queue.lock = &camsv->lock;
	camsv->queue.dev = dev;

	ret = vb2_queue_init(&camsv->queue);
	if (ret)
		goto err_v4l2_unreg;

	camsv->vdev.fops = &mt6855_camsv_fops;
	camsv->vdev.ioctl_ops = &mt6855_camsv_ioctl_ops;
	camsv->vdev.release = video_device_release_empty;
	camsv->vdev.v4l2_dev = &camsv->v4l2_dev;
	camsv->vdev.queue = &camsv->queue;
	camsv->vdev.lock = &camsv->lock;
	camsv->vdev.device_caps = V4L2_CAP_VIDEO_CAPTURE | V4L2_CAP_STREAMING;
	snprintf(camsv->vdev.name, sizeof(camsv->vdev.name),
		 "%s-%s", MT6855_CAMSV_DRV_NAME, dev_name(dev));
	video_set_drvdata(&camsv->vdev, camsv);

	camsv->pad.flags = MEDIA_PAD_FL_SINK;
	ret = media_entity_pads_init(&camsv->vdev.entity, 1, &camsv->pad);
	if (ret)
		goto err_vb2_release;

	ret = video_register_device(&camsv->vdev, VFL_TYPE_VIDEO, -1);
	if (ret)
		goto err_entity_cleanup;

	dev_info(dev, "MT6855 CAMSV raw capture DMA registered (%s, IRQ %d)\n",
		 video_device_node_name(&camsv->vdev), camsv->irq);
	return 0;

err_entity_cleanup:
	media_entity_cleanup(&camsv->vdev.entity);
err_vb2_release:
	vb2_queue_release(&camsv->queue);
err_v4l2_unreg:
	v4l2_device_unregister(&camsv->v4l2_dev);
	return ret;
}

static void mt6855_camsv_remove(struct platform_device *pdev)
{
	struct mt6855_camsv *camsv = platform_get_drvdata(pdev);

	video_unregister_device(&camsv->vdev);
	media_entity_cleanup(&camsv->vdev.entity);
	vb2_queue_release(&camsv->queue);
	v4l2_device_unregister(&camsv->v4l2_dev);
}

static const struct of_device_id mt6855_camsv_of_match[] = {
	{ .compatible = "mediatek,mt6855-camsv" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, mt6855_camsv_of_match);

static struct platform_driver mt6855_camsv_driver = {
	.probe = mt6855_camsv_probe,
	.remove = mt6855_camsv_remove,
	.driver = {
		.name = MT6855_CAMSV_DRV_NAME,
		.of_match_table = mt6855_camsv_of_match,
		.pm = pm_ptr(&mt6855_camsv_pm_ops),
	},
};
module_platform_driver(mt6855_camsv_driver);

MODULE_DESCRIPTION("MediaTek MT6855 ISP6s CAMSV V4L2 raw capture DMA driver");
MODULE_LICENSE("GPL");
