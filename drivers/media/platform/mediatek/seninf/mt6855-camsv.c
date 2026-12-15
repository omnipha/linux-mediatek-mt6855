// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2026 Omnipha
 *
 * MediaTek MT6855 ISP6s CAMSV V4L2 raw-capture DMA engine (#55 Stage B2).
 *
 * Exposes a videobuf2-dma-contig V4L2 capture video device per enabled CAMSV
 * channel (camsv2..7 at 0x1a092000..0x1a097000, SPIs 143..146/150/151) paired
 * with SMI LARB13 / MT6855 M4U IOMMU and linked into the mt6855-seninf
 * Media Controller graph (/dev/media0).
 */

#include <linux/clk.h>
#include <linux/debugfs.h>
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/iommu.h>
#include <linux/iopoll.h>
#include <linux/media-bus-format.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <linux/seq_file.h>
#include <linux/spinlock.h>
#include <linux/workqueue.h>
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

static bool rshift10 = true;
module_param(rshift10, bool, 0644);
MODULE_PARM_DESC(rshift10,
		 "Right-align unpacked 10-bit CAMSV frames from bits [13:4] to [9:0] (default true)");

static bool expose_packed;
module_param(expose_packed, bool, 0644);
MODULE_PARM_DESC(expose_packed,
		 "Expose hardware CAMSV_PAK packed 10-bit formats (default false)");

static unsigned int pak_mode_raw10 = CAMSV_PAK_MODE_RAW10;
module_param(pak_mode_raw10, uint, 0644);
MODULE_PARM_DESC(pak_mode_raw10,
		 "CAMSV_PAK[4:0] mode value for packed RAW10 (default 0x09)");

struct mt6855_camsv_fmt {
	u32 fourcc;
	u32 mbus_code;
	u8 bpp_num;
	u8 bpp_den;
	u8 hw_fmt;
	u8 mipi_dt;
	bool packed;
};

static const struct mt6855_camsv_fmt mt6855_camsv_formats[] = {
	{
		.fourcc = V4L2_PIX_FMT_SRGGB10,
		.mbus_code = MEDIA_BUS_FMT_SRGGB10_1X10,
		.bpp_num = 16,
		.bpp_den = 8,
		.hw_fmt = CAMSV_FMT_SEL_RAW10,
		.mipi_dt = 0x2b,
		.packed = false,
	},
	{
		.fourcc = V4L2_PIX_FMT_SGRBG10,
		.mbus_code = MEDIA_BUS_FMT_SGRBG10_1X10,
		.bpp_num = 16,
		.bpp_den = 8,
		.hw_fmt = CAMSV_FMT_SEL_RAW10,
		.mipi_dt = 0x2b,
		.packed = false,
	},
	{
		.fourcc = V4L2_PIX_FMT_SGBRG10,
		.mbus_code = MEDIA_BUS_FMT_SGBRG10_1X10,
		.bpp_num = 16,
		.bpp_den = 8,
		.hw_fmt = CAMSV_FMT_SEL_RAW10,
		.mipi_dt = 0x2b,
		.packed = false,
	},
	{
		.fourcc = V4L2_PIX_FMT_SBGGR10,
		.mbus_code = MEDIA_BUS_FMT_SBGGR10_1X10,
		.bpp_num = 16,
		.bpp_den = 8,
		.hw_fmt = CAMSV_FMT_SEL_RAW10,
		.mipi_dt = 0x2b,
		.packed = false,
	},
	{
		.fourcc = V4L2_PIX_FMT_Y10,
		.mbus_code = MEDIA_BUS_FMT_Y10_1X10,
		.bpp_num = 16,
		.bpp_den = 8,
		.hw_fmt = CAMSV_FMT_SEL_RAW10,
		.mipi_dt = 0x2b,
		.packed = false,
	},
	{
		.fourcc = V4L2_PIX_FMT_SRGGB10P,
		.mbus_code = MEDIA_BUS_FMT_SRGGB10_1X10,
		.bpp_num = 10,
		.bpp_den = 8,
		.hw_fmt = CAMSV_FMT_SEL_RAW10,
		.mipi_dt = 0x2b,
		.packed = true,
	},
	{
		.fourcc = V4L2_PIX_FMT_SGRBG10P,
		.mbus_code = MEDIA_BUS_FMT_SGRBG10_1X10,
		.bpp_num = 10,
		.bpp_den = 8,
		.hw_fmt = CAMSV_FMT_SEL_RAW10,
		.mipi_dt = 0x2b,
		.packed = true,
	},
	{
		.fourcc = V4L2_PIX_FMT_SGBRG10P,
		.mbus_code = MEDIA_BUS_FMT_SGBRG10_1X10,
		.bpp_num = 10,
		.bpp_den = 8,
		.hw_fmt = CAMSV_FMT_SEL_RAW10,
		.mipi_dt = 0x2b,
		.packed = true,
	},
	{
		.fourcc = V4L2_PIX_FMT_SBGGR10P,
		.mbus_code = MEDIA_BUS_FMT_SBGGR10_1X10,
		.bpp_num = 10,
		.bpp_den = 8,
		.hw_fmt = CAMSV_FMT_SEL_RAW10,
		.mipi_dt = 0x2b,
		.packed = true,
	},
	{
		.fourcc = V4L2_PIX_FMT_Y10P,
		.mbus_code = MEDIA_BUS_FMT_Y10_1X10,
		.bpp_num = 10,
		.bpp_den = 8,
		.hw_fmt = CAMSV_FMT_SEL_RAW10,
		.mipi_dt = 0x2b,
		.packed = true,
	},
};

struct mt6855_camsv_buffer {
	struct vb2_v4l2_buffer vb;
	struct list_head list;
	dma_addr_t dma_addr;
};

struct mt6855_camsv {
	struct device *dev;
	struct device *seninf_dev;
	void __iomem *base;
	struct clk_bulk_data *clks;
	int num_clks;
	int irq;

	struct v4l2_device own_v4l2_dev;
	struct v4l2_device *v4l2_dev;
	bool own_v4l2_registered;
	struct video_device vdev;
	struct media_pad pad;
	struct vb2_queue queue;
	struct mutex lock;

	spinlock_t buf_lock;
	struct list_head pending_bufs;
	struct list_head done_bufs;
	struct mt6855_camsv_buffer *active_buf;
	struct workqueue_struct *done_wq;
	struct work_struct done_work;
	bool stopping;
	unsigned int sequence;
	unsigned int irq_count;
	unsigned int vs1_count;
	unsigned int pass1_count;
	unsigned int err_count;
	u32 last_irq_status;

	struct dentry *debugfs_dir;
	struct v4l2_pix_format pix_fmt;
	const struct mt6855_camsv_fmt *fmt_info;
};

static const struct mt6855_camsv_fmt *mt6855_camsv_find_fmt_exact(u32 fourcc)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(mt6855_camsv_formats); i++) {
		const struct mt6855_camsv_fmt *fmt = &mt6855_camsv_formats[i];

		if (fmt->packed && !expose_packed)
			continue;
		if (fmt->fourcc == fourcc)
			return fmt;
	}

	return NULL;
}

static const struct mt6855_camsv_fmt *mt6855_camsv_find_fmt(u32 fourcc)
{
	const struct mt6855_camsv_fmt *fmt = mt6855_camsv_find_fmt_exact(fourcc);

	return fmt ? fmt : &mt6855_camsv_formats[0];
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
	writel_relaxed(stride, camsv->base + CAMSV_IMGO_STRIDE);
	writel(0, camsv->base + CAMSV_IMGO_CROP);
}

static void mt6855_camsv_hw_reset(struct mt6855_camsv *camsv)
{
	u32 val;

	writel_relaxed(0, camsv->base + CAMSV_SW_CTL);
	writel(CAMSV_SW_CTL_IMGO_RST_TRIG, camsv->base + CAMSV_SW_CTL);
	readl_poll_timeout_atomic(camsv->base + CAMSV_SW_CTL, val,
				  val & CAMSV_SW_CTL_IMGO_RST_ST, 10, 1000);
	writel(CAMSV_SW_CTL_IMGO_RST_TRIG | CAMSV_SW_CTL_SW_RST,
	       camsv->base + CAMSV_SW_CTL);
	udelay(5);
	writel(0, camsv->base + CAMSV_SW_CTL);
}

static void mt6855_camsv_rshift10_buf(struct vb2_buffer *vb)
{
	void *vaddr = vb2_plane_vaddr(vb, 0);
	unsigned long size = vb2_get_plane_payload(vb, 0);
	u64 *p64;
	u16 *p16;
	size_t n64, rem;

	if (!vaddr || !size)
		return;

	p64 = vaddr;
	n64 = size / sizeof(u64);
	while (n64--) {
		*p64 = (*p64 >> 4) & 0x03ff03ff03ff03ffULL;
		p64++;
	}

	p16 = (u16 *)p64;
	rem = (size % sizeof(u64)) / sizeof(u16);
	while (rem--) {
		*p16 = (*p16 >> 4) & 0x03ffU;
		p16++;
	}
}

static void mt6855_camsv_done_work(struct work_struct *work)
{
	struct mt6855_camsv *camsv =
		container_of(work, struct mt6855_camsv, done_work);
	struct mt6855_camsv_buffer *buf;
	unsigned long flags;

	for (;;) {
		spin_lock_irqsave(&camsv->buf_lock, flags);
		if (camsv->stopping) {
			spin_unlock_irqrestore(&camsv->buf_lock, flags);
			break;
		}
		buf = list_first_entry_or_null(&camsv->done_bufs,
					       struct mt6855_camsv_buffer,
					       list);
		if (buf)
			list_del(&buf->list);
		spin_unlock_irqrestore(&camsv->buf_lock, flags);

		if (!buf)
			break;

		mt6855_camsv_rshift10_buf(&buf->vb.vb2_buf);
		vb2_buffer_done(&buf->vb.vb2_buf, VB2_BUF_STATE_DONE);
	}
}

static irqreturn_t mt6855_camsv_irq_handler(int irq, void *data)
{
	struct mt6855_camsv *camsv = data;
	struct mt6855_camsv_buffer *done = NULL;
	unsigned long flags;
	bool queue_done = false;
	u32 status;

	status = readl(camsv->base + CAMSV_INT_STATUS);
	if (!status)
		return IRQ_NONE;

	camsv->irq_count++;
	camsv->last_irq_status = status;

	if (status & CAMSV_INT_VS1)
		camsv->vs1_count++;

	if (status & (CAMSV_INT_TG_ERR | CAMSV_INT_TG_GBERR |
		      CAMSV_INT_IMGO_ERR | CAMSV_INT_IMGO_OVERR)) {
		u32 dma_err = readl_relaxed(camsv->base + CAMSV_IMGO_ERR_STAT);

		camsv->err_count++;
		dev_warn_ratelimited(camsv->dev,
				     "CAMSV DMA/TG error status=0x%08x imgo_err=0x%08x fbc2=0x%08x\n",
				     status, dma_err,
				     readl_relaxed(camsv->base + CAMSV_FBC_IMGO_CTL2));
		/* Mask sticky level-triggered IMGO_ERR after logging */
		if (status & CAMSV_INT_IMGO_ERR) {
			u32 en = readl_relaxed(camsv->base + CAMSV_INT_EN);

			writel_relaxed(en & ~CAMSV_INT_IMGO_ERR,
				       camsv->base + CAMSV_INT_EN);
		}
	}

	if (status & CAMSV_INT_DONE_MASK) {
		camsv->pass1_count++;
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
		if (done) {
			done->vb.vb2_buf.timestamp = ktime_get_ns();
			done->vb.sequence = camsv->sequence++;
			done->vb.field = V4L2_FIELD_NONE;
			if (!camsv->fmt_info->packed && rshift10) {
				list_add_tail(&done->list, &camsv->done_bufs);
				queue_done = !camsv->stopping;
				done = NULL;
			}
		}
		spin_unlock_irqrestore(&camsv->buf_lock, flags);

		if (queue_done)
			queue_work(camsv->done_wq, &camsv->done_work);
		else if (done)
			vb2_buffer_done(&done->vb.vb2_buf, VB2_BUF_STATE_DONE);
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
	list_for_each_entry_safe(buf, tmp, &camsv->done_bufs, list) {
		list_del(&buf->list);
		vb2_buffer_done(&buf->vb.vb2_buf, state);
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
	unsigned int pix_mode = 0;
	unsigned long flags;
	u32 mod_en, pak_val, sen_mode;
	int ret;

	ret = pm_runtime_resume_and_get(camsv->dev);
	if (ret) {
		mt6855_camsv_return_all_bufs(camsv, VB2_BUF_STATE_QUEUED);
		return ret;
	}

	if (camsv->seninf_dev)
		pix_mode = mt6855_seninf_get_pix_mode(camsv->seninf_dev) & 0x3U;

	camsv->sequence = 0;
	camsv->irq_count = 0;
	camsv->vs1_count = 0;
	camsv->pass1_count = 0;
	camsv->err_count = 0;
	camsv->last_irq_status = 0;

	mt6855_camsv_hw_reset(camsv);

	/* Enable CAMSV internal TG/PAK/IMGO datapath clocks (0x0030) */
	writel_relaxed(CAMSV_CLK_EN_TG_DP | CAMSV_CLK_EN_PAK_DP |
		       CAMSV_CLK_EN_IMGO_DP, camsv->base + CAMSV_CLK_EN);

	/* Disable frame header DMA, configure RAW format + PAK (incl. pixel mode) */
	writel_relaxed(0, camsv->base + CAMSV_IMGO_FH_EN);
	writel_relaxed(camsv->fmt_info->hw_fmt, camsv->base + CAMSV_FMT_SEL);
	pak_val = (camsv->fmt_info->packed ?
		   (pak_mode_raw10 & 0x1fU) : CAMSV_PAK_MODE_UNPACK) |
		  (pix_mode << CAMSV_PAK_DBL_MODE_SHIFT);
	writel_relaxed(pak_val, camsv->base + CAMSV_PAK);
	if (camsv->fmt_info->packed) {
		u32 cont = readl_relaxed(camsv->base + CAMSV_PAK_CONT);

		cont = (cont & ~CAMSV_PAK_CONT_OBIT_MASK) |
		       CAMSV_PAK_CONT_OBIT_RAW10;
		writel_relaxed(cont, camsv->base + CAMSV_PAK_CONT);
	}

	/* Configure TG grab window (0x0138 / 0x013c) */
	writel_relaxed(camsv->pix_fmt.width << 16,
		       camsv->base + CAMSV_TG_SEN_GRAB_PXL);
	writel_relaxed(camsv->pix_fmt.height << 16,
		       camsv->base + CAMSV_TG_SEN_GRAB_LIN);

	/* Configure IMGO DMA FIFO/burst thresholds for camsv2..7 (stock DMAO_CAMSV_B) */
	writel_relaxed(0x80000080U, camsv->base + CAMSV_IMGO_CON);
	writel_relaxed(0x00400030U, camsv->base + CAMSV_IMGO_CON2);
	writel_relaxed(0x00200010U, camsv->base + CAMSV_IMGO_CON3);
	writel_relaxed(readl_relaxed(camsv->base + CAMSV_SPECIAL_FUN_EN) |
		       0x61000000U, camsv->base + CAMSV_SPECIAL_FUN_EN);
	writel_relaxed(readl_relaxed(camsv->base + CAMSV_DMA_ERR_CTRL) &
		       0x7fffffffU, camsv->base + CAMSV_DMA_ERR_CTRL);
	writel_relaxed(0xffffffffU, camsv->base + CAMSV_DMA_RSV1);

	/* Keep FBC disabled so IMGO_BASE_ADDR updates cleanly on every VS1 */
	writel_relaxed(0, camsv->base + CAMSV_FBC_IMGO_CTL1);

	/* Program initial DMA buffer and increment FBC */
	spin_lock_irqsave(&camsv->buf_lock, flags);
	camsv->stopping = false;
	if (!list_empty(&camsv->pending_bufs)) {
		camsv->active_buf =
			list_first_entry(&camsv->pending_bufs,
					 struct mt6855_camsv_buffer, list);
		list_del(&camsv->active_buf->list);
		mt6855_camsv_program_buf(camsv, camsv->active_buf);
	}
	spin_unlock_irqrestore(&camsv->buf_lock, flags);

	/* Clear stale IRQs and enable VS1 + PASS1_DON + error IRQs (0x00031c71) */
	readl_relaxed(camsv->base + CAMSV_INT_STATUS);
	writel_relaxed(CAMSV_INT_VS1 | CAMSV_INT_DONE_MASK |
		       CAMSV_INT_TG_ERR | CAMSV_INT_TG_GBERR |
		       CAMSV_INT_TG_DROP | CAMSV_INT_IMGO_ERR |
		       CAMSV_INT_IMGO_OVERR, camsv->base + CAMSV_INT_EN);

	/*
	 * Enable CAMSV TG/PAK/IMGO with DB_EN=0 so CAMSV_IMGO_BASE_ADDR writes
	 * during vertical blanking (PASS1_DON) take effect directly on the next
	 * frame without needing CQ/FBC double-buffer reload.
	 */
	mod_en = CAMSV_MODULE_EN_TG | CAMSV_MODULE_EN_IMGO;
	if (camsv->fmt_info->packed)
		mod_en |= CAMSV_MODULE_EN_PAK;
	else
		mod_en |= CAMSV_MODULE_EN_PAK_SEL;
	writel_relaxed(mod_en, camsv->base + CAMSV_MODULE_EN);
	sen_mode = CAMSV_TG_SEN_MODE_CMOS_EN;
	if (pix_mode & BIT(0))
		sen_mode |= CAMSV_TG_SEN_MODE_DBL_DATA_BUS;
	if (pix_mode & BIT(1))
		sen_mode |= CAMSV_TG_SEN_MODE_DBL_DATA_BUS1;
	writel_relaxed(sen_mode, camsv->base + CAMSV_TG_SEN_MODE);
	writel(CAMSV_TG_VF_CON_VFDATA_EN, camsv->base + CAMSV_TG_VF_CON);

	/* Start SENINF + MIPI CSI-2 RX + remote sensor (imx355) */
	if (camsv->seninf_dev) {
		ret = mt6855_seninf_stream(camsv->seninf_dev,
					   camsv->pix_fmt.width,
					   camsv->pix_fmt.height,
					   camsv->fmt_info->mipi_dt, true);
		if (ret) {
			writel_relaxed(0, camsv->base + CAMSV_TG_VF_CON);
			writel_relaxed(0, camsv->base + CAMSV_INT_EN);
			writel(0, camsv->base + CAMSV_MODULE_EN);
			synchronize_irq(camsv->irq);
			spin_lock_irqsave(&camsv->buf_lock, flags);
			camsv->stopping = true;
			spin_unlock_irqrestore(&camsv->buf_lock, flags);
			cancel_work_sync(&camsv->done_work);
			mt6855_camsv_return_all_bufs(camsv,
						     VB2_BUF_STATE_QUEUED);
			pm_runtime_put_sync(camsv->dev);
			return ret;
		}
	}

	return 0;
}

static void mt6855_camsv_stop_streaming(struct vb2_queue *q)
{
	struct mt6855_camsv *camsv = vb2_get_drv_priv(q);
	unsigned long flags;

	if (camsv->seninf_dev)
		mt6855_seninf_stream(camsv->seninf_dev, 0, 0, 0, false);

	writel_relaxed(0, camsv->base + CAMSV_TG_VF_CON);
	writel_relaxed(0, camsv->base + CAMSV_TG_SEN_MODE);
	writel_relaxed(0, camsv->base + CAMSV_INT_EN);
	writel(0, camsv->base + CAMSV_MODULE_EN);

	synchronize_irq(camsv->irq);

	spin_lock_irqsave(&camsv->buf_lock, flags);
	camsv->stopping = true;
	spin_unlock_irqrestore(&camsv->buf_lock, flags);

	cancel_work_sync(&camsv->done_work);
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
	unsigned int i, match = 0;

	for (i = 0; i < ARRAY_SIZE(mt6855_camsv_formats); i++) {
		const struct mt6855_camsv_fmt *fmt = &mt6855_camsv_formats[i];

		if (fmt->packed && !expose_packed)
			continue;
		if (f->mbus_code && fmt->mbus_code != f->mbus_code)
			continue;
		if (match == f->index) {
			f->pixelformat = fmt->fourcc;
			return 0;
		}
		match++;
	}

	return -EINVAL;
}

static int mt6855_camsv_enum_framesizes(struct file *file, void *priv,
					struct v4l2_frmsizeenum *fsize)
{
	if (fsize->index != 0)
		return -EINVAL;

	if (!mt6855_camsv_find_fmt_exact(fsize->pixel_format))
		return -EINVAL;

	fsize->type = V4L2_FRMSIZE_TYPE_STEPWISE;
	fsize->stepwise.min_width = MT6855_CAMSV_MIN_WIDTH;
	fsize->stepwise.max_width = MT6855_CAMSV_MAX_WIDTH;
	fsize->stepwise.step_width = 4;
	fsize->stepwise.min_height = MT6855_CAMSV_MIN_HEIGHT;
	fsize->stepwise.max_height = MT6855_CAMSV_MAX_HEIGHT;
	fsize->stepwise.step_height = 2;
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
	.vidioc_enum_framesizes = mt6855_camsv_enum_framesizes,
	.vidioc_g_fmt_vid_cap = mt6855_camsv_g_fmt,
	.vidioc_try_fmt_vid_cap = mt6855_camsv_try_fmt,
	.vidioc_s_fmt_vid_cap = mt6855_camsv_s_fmt,
	.vidioc_reqbufs = vb2_ioctl_reqbufs,
	.vidioc_querybuf = vb2_ioctl_querybuf,
	.vidioc_qbuf = vb2_ioctl_qbuf,
	.vidioc_dqbuf = vb2_ioctl_dqbuf,
	.vidioc_expbuf = vb2_ioctl_expbuf,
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

static int mt6855_camsv_regs_show(struct seq_file *s, void *unused)
{
	struct mt6855_camsv *camsv = s->private;
	int ret;

	ret = pm_runtime_resume_and_get(camsv->dev);
	if (ret)
		return ret;

	seq_printf(s, "=== MT6855 CAMSV (%s) ===\n", dev_name(camsv->dev));
	seq_printf(s, "CAMSV_MODULE_EN    (0x%04x) = 0x%08x\n",
		   CAMSV_MODULE_EN, readl(camsv->base + CAMSV_MODULE_EN));
	seq_printf(s, "CAMSV_FMT_SEL      (0x%04x) = 0x%08x\n",
		   CAMSV_FMT_SEL, readl(camsv->base + CAMSV_FMT_SEL));
	seq_printf(s, "CAMSV_INT_EN       (0x%04x) = 0x%08x\n",
		   CAMSV_INT_EN, readl(camsv->base + CAMSV_INT_EN));
	seq_printf(s, "CAMSV_SW_CTL       (0x%04x) = 0x%08x\n",
		   CAMSV_SW_CTL, readl(camsv->base + CAMSV_SW_CTL));
	seq_printf(s, "CAMSV_CLK_EN       (0x%04x) = 0x%08x\n",
		   CAMSV_CLK_EN, readl(camsv->base + CAMSV_CLK_EN));
	seq_printf(s, "CAMSV_PAK          (0x%04x) = 0x%08x\n",
		   CAMSV_PAK, readl(camsv->base + CAMSV_PAK));
	seq_printf(s, "CAMSV_TG_SEN_MODE  (0x%04x) = 0x%08x\n",
		   CAMSV_TG_SEN_MODE, readl(camsv->base + CAMSV_TG_SEN_MODE));
	seq_printf(s, "CAMSV_TG_VF_CON    (0x%04x) = 0x%08x\n",
		   CAMSV_TG_VF_CON, readl(camsv->base + CAMSV_TG_VF_CON));
	seq_printf(s, "CAMSV_TG_GRAB_PXL  (0x%04x) = 0x%08x\n",
		   CAMSV_TG_SEN_GRAB_PXL,
		   readl(camsv->base + CAMSV_TG_SEN_GRAB_PXL));
	seq_printf(s, "CAMSV_TG_GRAB_LIN  (0x%04x) = 0x%08x\n",
		   CAMSV_TG_SEN_GRAB_LIN,
		   readl(camsv->base + CAMSV_TG_SEN_GRAB_LIN));
	seq_printf(s, "CAMSV_TG_FRMSIZE   (0x%04x) = 0x%08x\n",
		   CAMSV_TG_FRMSIZE_ST,
		   readl(camsv->base + CAMSV_TG_FRMSIZE_ST));
	seq_printf(s, "CAMSV_TG_INTER_ST  (0x%04x) = 0x%08x\n",
		   CAMSV_TG_INTER_ST, readl(camsv->base + CAMSV_TG_INTER_ST));
	seq_printf(s, "CAMSV_IMGO_BASE    (0x%04x) = 0x%08x\n",
		   CAMSV_IMGO_BASE_ADDR,
		   readl(camsv->base + CAMSV_IMGO_BASE_ADDR));
	seq_printf(s, "CAMSV_IMGO_XSIZE   (0x%04x) = 0x%08x\n",
		   CAMSV_IMGO_XSIZE, readl(camsv->base + CAMSV_IMGO_XSIZE));
	seq_printf(s, "CAMSV_IMGO_YSIZE   (0x%04x) = 0x%08x\n",
		   CAMSV_IMGO_YSIZE, readl(camsv->base + CAMSV_IMGO_YSIZE));
	seq_printf(s, "CAMSV_IMGO_STRIDE  (0x%04x) = 0x%08x\n",
		   CAMSV_IMGO_STRIDE, readl(camsv->base + CAMSV_IMGO_STRIDE));
	seq_printf(s, "CAMSV_FBC_CTL1     (0x%04x) = 0x%08x\n",
		   CAMSV_FBC_IMGO_CTL1,
		   readl(camsv->base + CAMSV_FBC_IMGO_CTL1));
	seq_printf(s, "CAMSV_FBC_CTL2     (0x%04x) = 0x%08x\n",
		   CAMSV_FBC_IMGO_CTL2,
		   readl(camsv->base + CAMSV_FBC_IMGO_CTL2));
	seq_printf(s, "stats: irq=%u vs1=%u pass1=%u err=%u last_sta=0x%08x seq=%u\n",
		   camsv->irq_count, camsv->vs1_count, camsv->pass1_count,
		   camsv->err_count, camsv->last_irq_status, camsv->sequence);

	pm_runtime_put_sync(camsv->dev);
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(mt6855_camsv_regs);

static int mt6855_camsv_runtime_resume(struct device *dev)
{
	struct mt6855_camsv *camsv = dev_get_drvdata(dev);

	return clk_bulk_prepare_enable(camsv->num_clks, camsv->clks);
}

static int mt6855_camsv_runtime_suspend(struct device *dev)
{
	struct mt6855_camsv *camsv = dev_get_drvdata(dev);

	clk_bulk_disable_unprepare(camsv->num_clks, camsv->clks);
	return 0;
}

static const struct dev_pm_ops mt6855_camsv_pm_ops = {
	RUNTIME_PM_OPS(mt6855_camsv_runtime_suspend,
		       mt6855_camsv_runtime_resume, NULL)
};

static int mt6855_camsv_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct device_node *seninf_np;
	struct platform_device *seninf_pdev = NULL;
	struct mt6855_camsv *camsv;
	int ret;

	camsv = devm_kzalloc(dev, sizeof(*camsv), GFP_KERNEL);
	if (!camsv)
		return -ENOMEM;

	camsv->dev = dev;
	mutex_init(&camsv->lock);
	spin_lock_init(&camsv->buf_lock);
	INIT_LIST_HEAD(&camsv->pending_bufs);
	INIT_LIST_HEAD(&camsv->done_bufs);
	INIT_WORK(&camsv->done_work, mt6855_camsv_done_work);
	platform_set_drvdata(pdev, camsv);

	/* Wait for mtk-iommu to attach when iommus is wired in DT */
	if (of_property_present(dev->of_node, "iommus") &&
	    !device_iommu_mapped(dev))
		return -EPROBE_DEFER;

	/* Resolve parent SENINF host when linked in DT so we share /dev/media0 */
	seninf_np = of_parse_phandle(dev->of_node, "mediatek,seninf", 0);
	if (seninf_np) {
		seninf_pdev = of_find_device_by_node(seninf_np);
		of_node_put(seninf_np);
		if (!seninf_pdev)
			return -EPROBE_DEFER;

		camsv->v4l2_dev = mt6855_seninf_get_v4l2_dev(&seninf_pdev->dev);
		if (!camsv->v4l2_dev) {
			put_device(&seninf_pdev->dev);
			return -EPROBE_DEFER;
		}
		camsv->seninf_dev = &seninf_pdev->dev;
	}

	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (ret)
		goto err_put_seninf;

	camsv->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(camsv->base)) {
		ret = PTR_ERR(camsv->base);
		goto err_put_seninf;
	}

	camsv->num_clks = devm_clk_bulk_get_all(dev, &camsv->clks);
	if (camsv->num_clks < 0) {
		ret = dev_err_probe(dev, camsv->num_clks,
				    "failed to get CAMSV clocks\n");
		goto err_put_seninf;
	}

	camsv->irq = platform_get_irq(pdev, 0);
	if (camsv->irq < 0) {
		ret = camsv->irq;
		goto err_put_seninf;
	}

	camsv->done_wq = devm_alloc_ordered_workqueue(dev, "%s-rshift", 0,
						      dev_name(dev));
	if (!camsv->done_wq) {
		ret = -ENOMEM;
		goto err_put_seninf;
	}

	ret = devm_request_irq(dev, camsv->irq, mt6855_camsv_irq_handler,
			       0, dev_name(dev), camsv);
	if (ret) {
		dev_err_probe(dev, ret, "failed to request CAMSV IRQ\n");
		goto err_put_seninf;
	}

	camsv->fmt_info = &mt6855_camsv_formats[0];
	camsv->pix_fmt.width = MT6855_CAMSV_DEF_WIDTH;
	camsv->pix_fmt.height = MT6855_CAMSV_DEF_HEIGHT;
	mt6855_camsv_fill_pix_fmt(&camsv->pix_fmt, camsv->fmt_info);

	ret = devm_pm_runtime_enable(dev);
	if (ret)
		goto err_put_seninf;

	if (!camsv->v4l2_dev) {
		ret = v4l2_device_register(dev, &camsv->own_v4l2_dev);
		if (ret)
			goto err_put_seninf;
		camsv->v4l2_dev = &camsv->own_v4l2_dev;
		camsv->own_v4l2_registered = true;
	}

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
	camsv->vdev.v4l2_dev = camsv->v4l2_dev;
	camsv->vdev.queue = &camsv->queue;
	camsv->vdev.lock = &camsv->lock;
	camsv->vdev.device_caps = V4L2_CAP_VIDEO_CAPTURE | V4L2_CAP_STREAMING |
				  V4L2_CAP_IO_MC;
	strscpy(camsv->vdev.name, MT6855_CAMSV_DRV_NAME,
		sizeof(camsv->vdev.name));
	video_set_drvdata(&camsv->vdev, camsv);

	camsv->pad.flags = MEDIA_PAD_FL_SINK;
	ret = media_entity_pads_init(&camsv->vdev.entity, 1, &camsv->pad);
	if (ret)
		goto err_vb2_release;

	ret = video_register_device(&camsv->vdev, VFL_TYPE_VIDEO, -1);
	if (ret)
		goto err_entity_cleanup;

	if (camsv->seninf_dev)
		mt6855_seninf_link_camsv(camsv->seninf_dev, &camsv->vdev);

	camsv->debugfs_dir = debugfs_create_dir(MT6855_CAMSV_DRV_NAME, NULL);
	debugfs_create_file("regs", 0444, camsv->debugfs_dir, camsv,
			    &mt6855_camsv_regs_fops);

	dev_info(dev, "MT6855 CAMSV raw capture DMA registered (%s, IRQ %d, %d clocks)\n",
		 video_device_node_name(&camsv->vdev), camsv->irq,
		 camsv->num_clks);
	return 0;

err_entity_cleanup:
	media_entity_cleanup(&camsv->vdev.entity);
err_vb2_release:
	vb2_queue_release(&camsv->queue);
err_v4l2_unreg:
	if (camsv->own_v4l2_registered)
		v4l2_device_unregister(&camsv->own_v4l2_dev);
err_put_seninf:
	if (camsv->seninf_dev)
		put_device(camsv->seninf_dev);
	return ret;
}

static void mt6855_camsv_remove(struct platform_device *pdev)
{
	struct mt6855_camsv *camsv = platform_get_drvdata(pdev);

	debugfs_remove_recursive(camsv->debugfs_dir);
	video_unregister_device(&camsv->vdev);
	media_entity_cleanup(&camsv->vdev.entity);
	vb2_queue_release(&camsv->queue);
	if (camsv->own_v4l2_registered)
		v4l2_device_unregister(&camsv->own_v4l2_dev);
	if (camsv->seninf_dev)
		put_device(camsv->seninf_dev);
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
