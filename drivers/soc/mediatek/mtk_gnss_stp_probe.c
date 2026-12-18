// SPDX-License-Identifier: GPL-2.0
/*
 * mtk_gnss_stp_probe.c -- Diagnostic WMT/STP GNSS probe for MT6855 / MT6631
 *
 * Registers the GPS WMT message callback (WMTDRV_TYPE_GPS = 2) and STP RX
 * event callback (GPS_TASK_INDX = 2) exported by wmt_drv. With default
 * power_on=0 it performs zero allocations and zero hardware/WMT/STP calls.
 * When explicitly loaded with power_on=1 it powers on WMTDRV_TYPE_GPS, checks
 * mtk_wcn_stp_is_ready(), optionally sends at most one validated
 * non-destructive "$PMTK000*32\r\n" sync ping when send_sync=1, observes
 * GPS_TASK_INDX for a bounded window, logs the byte count and up to 64 hex
 * bytes, and powers GPS off cleanly with full RCU and error unwinding.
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

#include "mtk_gnss_stp_probe.h"

static bool power_on;
module_param(power_on, bool, 0444);
MODULE_PARM_DESC(power_on,
		 "Explicitly power on WMTDRV_TYPE_GPS during probe (default 0: no hardware/WMT/STP access)");

static bool send_sync;
module_param(send_sync, bool, 0444);
MODULE_PARM_DESC(send_sync,
		 "Send one $PMTK000*32\\r\\n sync ping on GPS_TASK_INDX when power_on=1 (default 0: passive RX only)");

static unsigned int wait_ms = MTK_GNSS_PROBE_DEFAULT_WAIT_MS;
module_param(wait_ms, uint, 0444);
MODULE_PARM_DESC(wait_ms,
		 "Bounded RX observation window in ms when power_on=1 (default 2000, max 10000)");

static struct mtk_gnss_stp_probe_ctx __rcu *g_probe_ctx;

unsigned int mtk_gnss_clamp_wait_ms(unsigned int requested_ms)
{
	if (requested_ms < MTK_GNSS_PROBE_MIN_WAIT_MS)
		return MTK_GNSS_PROBE_MIN_WAIT_MS;
	if (requested_ms > MTK_GNSS_PROBE_MAX_WAIT_MS)
		return MTK_GNSS_PROBE_MAX_WAIT_MS;
	return requested_ms;
}

void mtk_gnss_rx_summary_init(struct mtk_gnss_rx_summary *sum)
{
	if (!sum)
		return;
	memset(sum, 0, sizeof(*sum));
}

int mtk_gnss_rx_summary_append(struct mtk_gnss_rx_summary *sum,
			       const u8 *buf, size_t len)
{
	if (!sum || (len > 0 && !buf))
		return -EINVAL;
	if (len == 0)
		return 0;

	if (sum->chunk_count < U32_MAX)
		sum->chunk_count++;
	if (sum->total_bytes > U64_MAX - (u64)len)
		sum->total_bytes = U64_MAX;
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

int mtk_gnss_format_hex(const u8 *buf, size_t len,
			char *out, size_t out_sz)
{
	static const char hex_digits[] = "0123456789abcdef";
	size_t needed;
	size_t pos = 0;
	size_t i;

	if (!out || out_sz == 0 || (len > 0 && !buf))
		return -EINVAL;

	if (len == 0) {
		if (out_sz < sizeof("none"))
			return -ENOSPC;
		memcpy(out, "none", sizeof("none"));
		return (int)(sizeof("none") - 1);
	}

	if (len > (SIZE_MAX / 3U))
		return -EINVAL;
	needed = len * 3U;
	if (out_sz < needed)
		return -ENOSPC;

	for (i = 0; i < len; i++) {
		u8 b = buf[i];

		if (i > 0)
			out[pos++] = ' ';
		out[pos++] = hex_digits[(b >> 4) & 0x0f];
		out[pos++] = hex_digits[b & 0x0f];
	}
	out[pos] = '\0';

	return (int)pos;
}

int mtk_gnss_format_rx_hex(const struct mtk_gnss_rx_summary *sum,
			   char *out, size_t out_sz)
{
	if (!sum || sum->head_len > MTK_GNSS_PROBE_HEAD_BYTES)
		return -EINVAL;

	return mtk_gnss_format_hex(sum->head, sum->head_len, out, out_sz);
}

int mtk_gnss_stp_validate_tx_packet(const u8 *buf, size_t len)
{
	if (!buf || len != MTK_GNSS_PMTK_SYNC_LEN)
		return -EINVAL;

	if (memcmp(buf, MTK_GNSS_PMTK_SYNC_CMD, MTK_GNSS_PMTK_SYNC_LEN) != 0)
		return -EPERM;

	return 0;
}

static void mtk_gnss_drain_stp_rx(struct mtk_gnss_stp_probe_ctx *ctx)
{
	unsigned long flags;
	unsigned int iter = 0;
	bool got_data = false;
	int len;

	while (iter++ < MTK_GNSS_PROBE_MAX_DRAIN_ITERS &&
	       !atomic_read(&ctx->resetting) &&
	       !ctx->ops->stp_is_rxqueue_empty(GPS_TASK_INDX)) {
		len = ctx->ops->stp_receive_data(ctx->rx_buf,
						 sizeof(ctx->rx_buf),
						 GPS_TASK_INDX);
		if (len <= 0)
			break;

		spin_lock_irqsave(&ctx->summary_lock, flags);
		mtk_gnss_rx_summary_append(&ctx->summary, ctx->rx_buf,
					   (size_t)len);
		spin_unlock_irqrestore(&ctx->summary_lock, flags);
		got_data = true;
	}

	if (got_data && ctx->wake_on_rx)
		complete(&ctx->wait_done);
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
	struct mtk_gnss_stp_probe_ctx *ctx;

	rcu_read_lock();
	ctx = rcu_dereference(g_probe_ctx);
	if (ctx && !atomic_read(&ctx->stopping) &&
	    !atomic_read(&ctx->resetting))
		ctx->ops->schedule_rx_work(&ctx->rx_work);
	rcu_read_unlock();
}

static void mtk_gnss_wmt_msg_cb(int src, int dst, int msg_type,
				void *buf, unsigned int sz)
{
	struct mtk_gnss_stp_probe_ctx *ctx;
	unsigned int rst_msg;

	rcu_read_lock();
	ctx = rcu_dereference(g_probe_ctx);
	if (!ctx || atomic_read(&ctx->stopping)) {
		rcu_read_unlock();
		return;
	}

	pr_info("mtk_gnss_stp_probe: wmt_msg src=%d dst=%d type=%d sz=%u\n",
		src, dst, msg_type, sz);

	if (msg_type == WMTMSG_TYPE_RESET && buf && sz >= sizeof(unsigned int)) {
		rst_msg = *(const unsigned int *)buf;
		if (rst_msg == WMTRSTMSG_RESET_START) {
			atomic_set(&ctx->resetting, 1);
			pr_warn("mtk_gnss_stp_probe: CONNSYS whole-chip reset start\n");
			complete(&ctx->wait_done);
		} else if (rst_msg == WMTRSTMSG_RESET_END) {
			pr_info("mtk_gnss_stp_probe: CONNSYS whole-chip reset end\n");
		}
	}
	rcu_read_unlock();
}

void mtk_gnss_stp_test_wmt_msg_cb(int src, int dst, int msg_type,
				  void *buf, unsigned int sz)
{
	mtk_gnss_wmt_msg_cb(src, dst, msg_type, buf, sz);
}

void mtk_gnss_stp_test_event_cb(void)
{
	mtk_gnss_stp_event_cb();
}

int mtk_gnss_stp_send_sync_packet(struct mtk_gnss_stp_probe_ctx *ctx,
				  const u8 *buf, size_t len)
{
	char tx_hex[MTK_GNSS_TX_HEX_SIZE];
	int ret;
	int sent;

	if (!ctx)
		return -EINVAL;

	ret = mtk_gnss_stp_validate_tx_packet(buf, len);
	if (ret < 0) {
		pr_err("mtk_gnss_stp_probe: blocked non-sync or invalid TX frame (%d)\n",
		       ret);
		return ret;
	}

	if (ctx->tx_sent)
		return -EBUSY;
	ctx->tx_sent = true;

	if (mtk_gnss_format_hex(buf, len, tx_hex, sizeof(tx_hex)) < 0)
		strscpy(tx_hex, "fmt_err", sizeof(tx_hex));

	pr_info("mtk_gnss_stp_probe: sending sync ping on GPS_TASK_INDX=%u len=%zu cmd=[%s]\n",
		GPS_TASK_INDX, len, tx_hex);

	sent = ctx->ops->stp_send_data(buf, (unsigned int)len, GPS_TASK_INDX);
	if (sent < 0) {
		pr_err("mtk_gnss_stp_probe: mtk_wcn_stp_send_data(GPS) failed (%d)\n",
		       sent);
		return sent;
	}
	if (sent != (int)len) {
		pr_err("mtk_gnss_stp_probe: mtk_wcn_stp_send_data(GPS) short TX %d/%zu\n",
		       sent, len);
		return -EIO;
	}

	return 0;
}

void mtk_gnss_stp_teardown_probe(struct mtk_gnss_stp_probe_ctx *ctx)
{
	const struct mtk_gnss_stp_ops *ops;

	if (!ctx)
		return;

	ops = ctx->ops;
	atomic_set(&ctx->stopping, 1);

	if (ctx->gps_powered) {
		if (!ops->wmt_func_off(WMTDRV_TYPE_GPS))
			pr_warn("mtk_gnss_stp_probe: mtk_wcn_wmt_func_off(WMTDRV_TYPE_GPS) failed\n");
		ctx->gps_powered = false;
	}

	if (ctx->stp_cb_registered) {
		ops->stp_register_event_cb(GPS_TASK_INDX, NULL);
		ctx->stp_cb_registered = false;
	}
	if (ctx->wmt_cb_registered) {
		ops->wmt_msgcb_unreg(WMTDRV_TYPE_GPS);
		ctx->wmt_cb_registered = false;
	}

	rcu_assign_pointer(g_probe_ctx, NULL);
	ops->sync_rcu();
	ops->cancel_rx_work(&ctx->rx_work);
	kfree(ctx);
}

static bool mtk_gnss_stp_ops_valid(const struct mtk_gnss_stp_ops *ops)
{
	return ops && ops->wmt_msgcb_reg && ops->wmt_msgcb_unreg &&
	       ops->stp_register_event_cb && ops->wmt_func_on &&
	       ops->wmt_func_off && ops->stp_is_ready &&
	       ops->stp_send_data && ops->stp_receive_data &&
	       ops->stp_is_rxqueue_empty && ops->sync_rcu &&
	       ops->cancel_rx_work && ops->schedule_rx_work &&
	       ops->wait_for_done;
}

int mtk_gnss_stp_run_probe(const struct mtk_gnss_stp_probe_cfg *cfg,
			   const struct mtk_gnss_stp_ops *ops)
{
	static const char sync_cmd[] = MTK_GNSS_PMTK_SYNC_CMD;
	struct mtk_gnss_stp_probe_ctx *ctx;
	struct mtk_gnss_rx_summary summary;
	char hex_buf[MTK_GNSS_PROBE_HEX_BUF_SIZE];
	unsigned long flags;
	unsigned long rem;
	unsigned int bounded_ms;
	int ret;

	if (!cfg)
		return -EINVAL;

	if (!cfg->power_on) {
		pr_info("mtk_gnss_stp_probe: loaded with power_on=0 (no hardware action)\n");
		return 0;
	}

	if (!mtk_gnss_stp_ops_valid(ops))
		return -EINVAL;

	ctx = kzalloc_obj(*ctx, GFP_KERNEL);
	if (!ctx)
		return -ENOMEM;

	ctx->ops = ops;
	ctx->wake_on_rx = cfg->send_sync;
	spin_lock_init(&ctx->summary_lock);
	init_completion(&ctx->wait_done);
	INIT_WORK(&ctx->rx_work, mtk_gnss_stp_rx_work);
	mtk_gnss_rx_summary_init(&ctx->summary);
	atomic_set(&ctx->resetting, 0);
	atomic_set(&ctx->stopping, 0);

	rcu_assign_pointer(g_probe_ctx, ctx);

	if (!ops->wmt_msgcb_reg(WMTDRV_TYPE_GPS, mtk_gnss_wmt_msg_cb)) {
		pr_err("mtk_gnss_stp_probe: mtk_wcn_wmt_msgcb_reg(GPS) failed\n");
		ret = -EIO;
		goto err_unwind;
	}
	ctx->wmt_cb_registered = true;

	if (ops->stp_register_event_cb(GPS_TASK_INDX,
				       mtk_gnss_stp_event_cb) < 0) {
		pr_err("mtk_gnss_stp_probe: mtk_wcn_stp_register_event_cb(GPS) failed\n");
		ret = -EIO;
		goto err_unwind;
	}
	ctx->stp_cb_registered = true;

	bounded_ms = mtk_gnss_clamp_wait_ms(cfg->wait_ms);
	pr_info("mtk_gnss_stp_probe: power_on=1 requested (wait_ms=%u, send_sync=%u)\n",
		bounded_ms, cfg->send_sync ? 1U : 0U);

	if (!ops->wmt_func_on(WMTDRV_TYPE_GPS)) {
		pr_err("mtk_gnss_stp_probe: mtk_wcn_wmt_func_on(WMTDRV_TYPE_GPS) failed\n");
		ret = -EIO;
		goto err_unwind;
	}
	ctx->gps_powered = true;

	if (!ops->stp_is_ready() || atomic_read(&ctx->resetting)) {
		pr_err("mtk_gnss_stp_probe: STP transport not ready after GPS func_on\n");
		ret = -EIO;
		goto err_unwind;
	}

	if (cfg->send_sync) {
		ret = mtk_gnss_stp_send_sync_packet(ctx, (const u8 *)sync_cmd,
						    MTK_GNSS_PMTK_SYNC_LEN);
		if (ret < 0)
			goto err_unwind;
	}

	ops->schedule_rx_work(&ctx->rx_work);

	rem = ops->wait_for_done(&ctx->wait_done, bounded_ms);
	if (rem > 0 && atomic_read(&ctx->resetting))
		pr_warn("mtk_gnss_stp_probe: observation ended early due to CONNSYS reset\n");

	atomic_set(&ctx->stopping, 1);
	if (ctx->stp_cb_registered) {
		ops->stp_register_event_cb(GPS_TASK_INDX, NULL);
		ctx->stp_cb_registered = false;
	}
	ops->cancel_rx_work(&ctx->rx_work);

	if (!atomic_read(&ctx->resetting))
		mtk_gnss_drain_stp_rx(ctx);

	spin_lock_irqsave(&ctx->summary_lock, flags);
	summary = ctx->summary;
	spin_unlock_irqrestore(&ctx->summary_lock, flags);

	if (mtk_gnss_format_rx_hex(&summary, hex_buf, sizeof(hex_buf)) < 0)
		strscpy(hex_buf, "fmt_err", sizeof(hex_buf));

	pr_info("mtk_gnss_stp_probe: GPS_TASK_INDX rx_bytes=%llu chunks=%u head_len=%u head_hex=[%s] reset=%d\n",
		summary.total_bytes, summary.chunk_count,
		summary.head_len, hex_buf, atomic_read(&ctx->resetting));

	mtk_gnss_stp_teardown_probe(ctx);
	return 0;

err_unwind:
	mtk_gnss_stp_teardown_probe(ctx);
	return ret;
}

static void mtk_gnss_hw_sync_rcu(void)
{
	synchronize_rcu();
}

static void mtk_gnss_hw_cancel_work(struct work_struct *work)
{
	cancel_work_sync(work);
}

static void mtk_gnss_hw_schedule_work(struct work_struct *work)
{
	schedule_work(work);
}

static unsigned long mtk_gnss_hw_wait_done(struct completion *done,
					   unsigned int timeout_ms)
{
	return wait_for_completion_timeout(done, msecs_to_jiffies(timeout_ms));
}

static const struct mtk_gnss_stp_ops mtk_gnss_stp_hw_ops = {
	.wmt_msgcb_reg = mtk_wcn_wmt_msgcb_reg,
	.wmt_msgcb_unreg = mtk_wcn_wmt_msgcb_unreg,
	.stp_register_event_cb = mtk_wcn_stp_register_event_cb,
	.wmt_func_on = mtk_wcn_wmt_func_on,
	.wmt_func_off = mtk_wcn_wmt_func_off,
	.stp_is_ready = mtk_wcn_stp_is_ready,
	.stp_send_data = mtk_wcn_stp_send_data,
	.stp_receive_data = mtk_wcn_stp_receive_data,
	.stp_is_rxqueue_empty = mtk_wcn_stp_is_rxqueue_empty,
	.sync_rcu = mtk_gnss_hw_sync_rcu,
	.cancel_rx_work = mtk_gnss_hw_cancel_work,
	.schedule_rx_work = mtk_gnss_hw_schedule_work,
	.wait_for_done = mtk_gnss_hw_wait_done,
};

static int __init mtk_gnss_stp_probe_init(void)
{
	const struct mtk_gnss_stp_probe_cfg cfg = {
		.power_on = power_on,
		.send_sync = send_sync,
		.wait_ms = wait_ms,
	};

	return mtk_gnss_stp_run_probe(&cfg, &mtk_gnss_stp_hw_ops);
}

static void __exit mtk_gnss_stp_probe_exit(void)
{
	pr_info("mtk_gnss_stp_probe: unloaded\n");
}

module_init(mtk_gnss_stp_probe_init);
module_exit(mtk_gnss_stp_probe_exit);

MODULE_SOFTDEP("pre: wmt_drv");
MODULE_DESCRIPTION("MediaTek MT6631 WMT/STP GNSS diagnostic probe");
MODULE_LICENSE("GPL");
