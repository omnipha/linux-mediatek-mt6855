// SPDX-License-Identifier: GPL-2.0
/*
 * mtk_gnss_stp_probe.c -- Diagnostic WMT/STP GNSS probe for MT6855 / MT6631
 *
 * Registers the GPS WMT message callback (WMTDRV_TYPE_GPS = 2) and STP RX
 * event callback (GPS_TASK_INDX = 2) exported by wmt_drv. With default
 * power_on=0 it performs zero hardware operations. When explicitly loaded with
 * power_on=1 it powers on WMTDRV_TYPE_GPS, observes GPS_TASK_INDX for a
 * bounded window, logs the total byte count and first 16 bytes (hex), and
 * powers GPS off cleanly with full error unwinding.
 */

#include <linux/atomic.h>
#include <linux/completion.h>
#include <linux/errno.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/printk.h>
#include <linux/rcupdate.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/types.h>
#include <linux/workqueue.h>

/* Exported WMT/STP ABI constants (wmt_exp.h / stp_exp.h) */
#define WMTDRV_TYPE_GPS			2
#define WMTMSG_TYPE_POWER_ON		0
#define WMTMSG_TYPE_POWER_OFF		1
#define WMTMSG_TYPE_RESET		2
#define WMTMSG_TYPE_STP_RDY		3
#define WMTMSG_TYPE_HW_FUNC_ON		4
#define WMTRSTMSG_RESET_START		0x0
#define WMTRSTMSG_RESET_END		0x1
#define GPS_TASK_INDX			2

#define MTK_GNSS_PROBE_HEAD_BYTES	16U
#define MTK_GNSS_PROBE_HEX_BUF_SIZE	(MTK_GNSS_PROBE_HEAD_BYTES * 3U)
#define MTK_GNSS_PROBE_RX_BUF_SIZE	2048U
#define MTK_GNSS_PROBE_MIN_WAIT_MS	100U
#define MTK_GNSS_PROBE_DEFAULT_WAIT_MS	2000U
#define MTK_GNSS_PROBE_MAX_WAIT_MS	10000U
#define MTK_GNSS_PROBE_MAX_DRAIN_ITERS	64U

typedef void (*mtk_wmt_msg_cb_t)(int src, int dst, int msg_type,
				 void *buf, unsigned int sz);
typedef void (*mtk_stp_event_cb_t)(void);

int mtk_wcn_wmt_func_on(int type);
int mtk_wcn_wmt_func_off(int type);
int mtk_wcn_wmt_msgcb_reg(int type, mtk_wmt_msg_cb_t cb);
int mtk_wcn_wmt_msgcb_unreg(int type);
int mtk_wcn_stp_is_ready(void);
int mtk_wcn_stp_receive_data(unsigned char *buf,
			     unsigned int len, unsigned char type);
int mtk_wcn_stp_is_rxqueue_empty(unsigned char type);
int mtk_wcn_stp_register_event_cb(int type, mtk_stp_event_cb_t cb);

static bool power_on;
module_param(power_on, bool, 0444);
MODULE_PARM_DESC(power_on,
		 "Explicitly power on WMTDRV_TYPE_GPS during probe (default 0: no hardware access)");

static unsigned int wait_ms = MTK_GNSS_PROBE_DEFAULT_WAIT_MS;
module_param(wait_ms, uint, 0444);
MODULE_PARM_DESC(wait_ms,
		 "Bounded RX observation window in ms when power_on=1 (default 2000, max 10000)");

struct mtk_gnss_rx_summary {
	u64 total_bytes;
	u32 chunk_count;
	u8 head_len;
	u8 head[MTK_GNSS_PROBE_HEAD_BYTES];
};

static unsigned int mtk_gnss_clamp_wait_ms(unsigned int requested_ms)
{
	if (requested_ms < MTK_GNSS_PROBE_MIN_WAIT_MS)
		return MTK_GNSS_PROBE_MIN_WAIT_MS;
	if (requested_ms > MTK_GNSS_PROBE_MAX_WAIT_MS)
		return MTK_GNSS_PROBE_MAX_WAIT_MS;
	return requested_ms;
}

static void mtk_gnss_rx_summary_init(struct mtk_gnss_rx_summary *sum)
{
	if (!sum)
		return;
	memset(sum, 0, sizeof(*sum));
}

static int mtk_gnss_rx_summary_append(struct mtk_gnss_rx_summary *sum,
				      const u8 *buf, size_t len)
{
	if (!sum || (len > 0 && !buf))
		return -EINVAL;
	if (len == 0)
		return 0;

	if (sum->chunk_count < (~(u32)0))
		sum->chunk_count++;
	if (sum->total_bytes > (~(u64)0) - (u64)len)
		sum->total_bytes = ~(u64)0;
	else
		sum->total_bytes += (u64)len;

	if (sum->head_len < MTK_GNSS_PROBE_HEAD_BYTES) {
		size_t room = MTK_GNSS_PROBE_HEAD_BYTES - sum->head_len;
		size_t copy_len = len < room ? len : room;

		memcpy(&sum->head[sum->head_len], buf, copy_len);
		sum->head_len += (u8)copy_len;
	}

	return 0;
}

static int mtk_gnss_format_rx_hex(const struct mtk_gnss_rx_summary *sum,
				  char *out, size_t out_sz)
{
	static const char hex_digits[] = "0123456789abcdef";
	size_t needed;
	size_t pos = 0;
	u8 i;

	if (!sum || !out || out_sz == 0)
		return -EINVAL;
	if (sum->head_len > MTK_GNSS_PROBE_HEAD_BYTES)
		return -EINVAL;

	if (sum->head_len == 0) {
		if (out_sz < sizeof("none"))
			return -ENOSPC;
		memcpy(out, "none", sizeof("none"));
		return (int)(sizeof("none") - 1);
	}

	needed = (size_t)sum->head_len * 3U;
	if (out_sz < needed)
		return -ENOSPC;

	for (i = 0; i < sum->head_len; i++) {
		u8 b = sum->head[i];

		if (i > 0)
			out[pos++] = ' ';
		out[pos++] = hex_digits[(b >> 4) & 0x0f];
		out[pos++] = hex_digits[b & 0x0f];
	}
	out[pos] = '\0';

	return (int)pos;
}

struct mtk_gnss_stp_probe_ctx {
	spinlock_t summary_lock;
	struct mtk_gnss_rx_summary summary;
	struct work_struct rx_work;
	struct completion reset_done;
	atomic_t resetting;
	atomic_t stopping;
	bool wmt_cb_registered;
	bool stp_cb_registered;
	bool gps_powered;
	u8 rx_buf[MTK_GNSS_PROBE_RX_BUF_SIZE];
};

static struct mtk_gnss_stp_probe_ctx *g_probe_ctx;
static struct mtk_gnss_stp_probe_ctx *g_owned_ctx;

static void mtk_gnss_drain_stp_rx(struct mtk_gnss_stp_probe_ctx *ctx)
{
	unsigned long flags;
	unsigned int iter = 0;
	int len;

	while (iter++ < MTK_GNSS_PROBE_MAX_DRAIN_ITERS &&
	       !atomic_read(&ctx->resetting) &&
	       !mtk_wcn_stp_is_rxqueue_empty(GPS_TASK_INDX)) {
		len = mtk_wcn_stp_receive_data(ctx->rx_buf,
					       sizeof(ctx->rx_buf),
					       GPS_TASK_INDX);
		if (len <= 0)
			break;

		spin_lock_irqsave(&ctx->summary_lock, flags);
		mtk_gnss_rx_summary_append(&ctx->summary, ctx->rx_buf,
					   (size_t)len);
		spin_unlock_irqrestore(&ctx->summary_lock, flags);
	}
}

static void mtk_gnss_stp_rx_work(struct work_struct *work)
{
	struct mtk_gnss_stp_probe_ctx *ctx =
		container_of(work, struct mtk_gnss_stp_probe_ctx, rx_work);

	if (atomic_read(&ctx->stopping))
		return;

	mtk_gnss_drain_stp_rx(ctx);
}

static void mtk_gnss_stp_event_cb(void)
{
	struct mtk_gnss_stp_probe_ctx *ctx = READ_ONCE(g_probe_ctx);

	if (ctx && !atomic_read(&ctx->stopping) &&
	    !atomic_read(&ctx->resetting))
		schedule_work(&ctx->rx_work);
}

static void mtk_gnss_wmt_msg_cb(int src, int dst, int msg_type,
				void *buf, unsigned int sz)
{
	struct mtk_gnss_stp_probe_ctx *ctx = READ_ONCE(g_probe_ctx);
	unsigned int rst_msg;

	if (!ctx || atomic_read(&ctx->stopping))
		return;

	pr_info("mtk_gnss_stp_probe: wmt_msg src=%d dst=%d type=%d sz=%u\n",
		src, dst, msg_type, sz);

	if (msg_type == WMTMSG_TYPE_RESET && buf && sz >= sizeof(unsigned int)) {
		rst_msg = *(const unsigned int *)buf;
		if (rst_msg == WMTRSTMSG_RESET_START) {
			atomic_set(&ctx->resetting, 1);
			pr_warn("mtk_gnss_stp_probe: CONNSYS whole-chip reset start\n");
			complete(&ctx->reset_done);
		} else if (rst_msg == WMTRSTMSG_RESET_END) {
			pr_info("mtk_gnss_stp_probe: CONNSYS whole-chip reset end\n");
		}
	}
}

static void mtk_gnss_stp_probe_cleanup_callbacks(struct mtk_gnss_stp_probe_ctx *ctx)
{
	atomic_set(&ctx->stopping, 1);

	if (ctx->stp_cb_registered) {
		mtk_wcn_stp_register_event_cb(GPS_TASK_INDX, NULL);
		ctx->stp_cb_registered = false;
	}
	if (ctx->wmt_cb_registered) {
		mtk_wcn_wmt_msgcb_unreg(WMTDRV_TYPE_GPS);
		ctx->wmt_cb_registered = false;
	}

	WRITE_ONCE(g_probe_ctx, NULL);
	synchronize_rcu();
	cancel_work_sync(&ctx->rx_work);
}

static int __init mtk_gnss_stp_probe_init(void)
{
	struct mtk_gnss_stp_probe_ctx *ctx;
	struct mtk_gnss_rx_summary summary;
	char hex_buf[MTK_GNSS_PROBE_HEX_BUF_SIZE];
	unsigned long flags;
	unsigned long rem;
	unsigned int bounded_ms;
	int ret;

	ctx = kzalloc_obj(*ctx, GFP_KERNEL);
	if (!ctx)
		return -ENOMEM;

	spin_lock_init(&ctx->summary_lock);
	init_completion(&ctx->reset_done);
	INIT_WORK(&ctx->rx_work, mtk_gnss_stp_rx_work);
	mtk_gnss_rx_summary_init(&ctx->summary);
	atomic_set(&ctx->resetting, 0);
	atomic_set(&ctx->stopping, 0);

	g_owned_ctx = ctx;
	WRITE_ONCE(g_probe_ctx, ctx);

	if (!mtk_wcn_wmt_msgcb_reg(WMTDRV_TYPE_GPS, mtk_gnss_wmt_msg_cb)) {
		pr_err("mtk_gnss_stp_probe: mtk_wcn_wmt_msgcb_reg(GPS) failed\n");
		ret = -EIO;
		goto err_unwind;
	}
	ctx->wmt_cb_registered = true;

	if (mtk_wcn_stp_register_event_cb(GPS_TASK_INDX,
					  mtk_gnss_stp_event_cb) < 0) {
		pr_err("mtk_gnss_stp_probe: mtk_wcn_stp_register_event_cb(GPS) failed\n");
		ret = -EIO;
		goto err_unwind;
	}
	ctx->stp_cb_registered = true;

	if (!power_on) {
		pr_info("mtk_gnss_stp_probe: loaded with power_on=0 (callbacks registered, no hardware action)\n");
		return 0;
	}

	bounded_ms = mtk_gnss_clamp_wait_ms(wait_ms);
	pr_info("mtk_gnss_stp_probe: power_on=1 requested (wait_ms=%u)\n",
		bounded_ms);

	if (!mtk_wcn_wmt_func_on(WMTDRV_TYPE_GPS)) {
		pr_err("mtk_gnss_stp_probe: mtk_wcn_wmt_func_on(WMTDRV_TYPE_GPS) failed\n");
		ret = -EIO;
		goto err_unwind;
	}
	ctx->gps_powered = true;

	if (!mtk_wcn_stp_is_ready()) {
		pr_err("mtk_gnss_stp_probe: STP transport not ready after GPS func_on\n");
		ret = -EIO;
		goto err_unwind;
	}

	schedule_work(&ctx->rx_work);

	rem = wait_for_completion_timeout(&ctx->reset_done,
					  msecs_to_jiffies(bounded_ms));
	if (rem > 0)
		pr_warn("mtk_gnss_stp_probe: observation ended early due to CONNSYS reset\n");

	atomic_set(&ctx->stopping, 1);
	if (ctx->stp_cb_registered) {
		mtk_wcn_stp_register_event_cb(GPS_TASK_INDX, NULL);
		ctx->stp_cb_registered = false;
	}
	cancel_work_sync(&ctx->rx_work);

	if (!atomic_read(&ctx->resetting))
		mtk_gnss_drain_stp_rx(ctx);

	spin_lock_irqsave(&ctx->summary_lock, flags);
	summary = ctx->summary;
	spin_unlock_irqrestore(&ctx->summary_lock, flags);

	if (mtk_gnss_format_rx_hex(&summary, hex_buf, sizeof(hex_buf)) < 0)
		strscpy(hex_buf, "fmt_err", sizeof(hex_buf));

	pr_info("mtk_gnss_stp_probe: GPS_TASK_INDX rx_bytes=%llu chunks=%u head_len=%u head_hex=[%s]\n",
		summary.total_bytes, summary.chunk_count,
		summary.head_len, hex_buf);

	if (!mtk_wcn_wmt_func_off(WMTDRV_TYPE_GPS))
		pr_warn("mtk_gnss_stp_probe: mtk_wcn_wmt_func_off(WMTDRV_TYPE_GPS) failed\n");
	ctx->gps_powered = false;

	mtk_gnss_stp_probe_cleanup_callbacks(ctx);
	return 0;

err_unwind:
	if (ctx->gps_powered) {
		if (!mtk_wcn_wmt_func_off(WMTDRV_TYPE_GPS))
			pr_warn("mtk_gnss_stp_probe: unwind func_off(WMTDRV_TYPE_GPS) failed\n");
		ctx->gps_powered = false;
	}
	mtk_gnss_stp_probe_cleanup_callbacks(ctx);
	g_owned_ctx = NULL;
	kfree(ctx);
	return ret;
}

static void __exit mtk_gnss_stp_probe_exit(void)
{
	struct mtk_gnss_stp_probe_ctx *ctx = g_owned_ctx;

	if (!ctx)
		return;

	if (ctx->gps_powered) {
		if (!mtk_wcn_wmt_func_off(WMTDRV_TYPE_GPS))
			pr_warn("mtk_gnss_stp_probe: exit func_off(WMTDRV_TYPE_GPS) failed\n");
		ctx->gps_powered = false;
	}
	mtk_gnss_stp_probe_cleanup_callbacks(ctx);
	g_owned_ctx = NULL;
	kfree(ctx);
	pr_info("mtk_gnss_stp_probe: unloaded\n");
}

module_init(mtk_gnss_stp_probe_init);
module_exit(mtk_gnss_stp_probe_exit);

MODULE_SOFTDEP("pre: wmt_drv");
MODULE_DESCRIPTION("MediaTek MT6631 WMT/STP GNSS diagnostic probe");
MODULE_LICENSE("GPL");
