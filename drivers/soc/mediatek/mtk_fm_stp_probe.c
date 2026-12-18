// SPDX-License-Identifier: GPL-2.0
/*
 * mtk_fm_stp_probe.c -- Diagnostic WMT/STP FM read-only probe for MT6855 / MT6631
 *
 * Mirrors mtk_gnss_stp_probe (#91) for WMTDRV_TYPE_FM = 1 / FM_TASK_INDX = 1.
 * With default power_on=0 it performs zero hardware and zero WMT/STP calls.
 * When explicitly loaded with power_on=1 it registers the WMT message and STP
 * event callbacks, calls mtk_wcn_wmt_func_on(WMTDRV_TYPE_FM), verifies
 * mtk_wcn_stp_is_ready(), sends exactly one validated read-only STP register
 * read (FM reg 0x61 [01 03 01 00 61] or host reg 0x8102600c [01 18 04 00 ...]),
 * logs the raw reply with no tuning, audio, or firmware staging, and powers FM
 * off cleanly with full error unwinding.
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
#include <linux/unaligned.h>
#include <linux/workqueue.h>

#include "mtk_fm_stp_probe.h"

static bool power_on;
module_param(power_on, bool, 0444);
MODULE_PARM_DESC(power_on,
		 "Explicitly power on WMTDRV_TYPE_FM during probe (default 0: no hardware access)");

static bool host_reg;
module_param(host_reg, bool, 0444);
MODULE_PARM_DESC(host_reg,
		 "Send host reg read (0x18) instead of FM reg read (0x03) when power_on=1 (default 0)");

static unsigned int fm_reg = MTK_FM_DEFAULT_REG;
module_param(fm_reg, uint, 0444);
MODULE_PARM_DESC(fm_reg,
		 "8-bit FM register to read when power_on=1 and host_reg=0 (default 0x61)");

static unsigned int host_addr = MTK_FM_DEFAULT_HOST_ADDR;
module_param(host_addr, uint, 0444);
MODULE_PARM_DESC(host_addr,
		 "32-bit CONNSYS host address to read when power_on=1 and host_reg=1 (default 0x8102600c)");

static unsigned int wait_ms = MTK_FM_PROBE_DEFAULT_WAIT_MS;
module_param(wait_ms, uint, 0444);
MODULE_PARM_DESC(wait_ms,
		 "Bounded RX wait window in ms when power_on=1 (default 2000, max 10000)");

static struct mtk_fm_stp_probe_ctx __rcu *g_probe_ctx;
static struct mtk_fm_stp_probe_ctx *g_owned_ctx;

unsigned int mtk_fm_stp_clamp_wait_ms(unsigned int requested_ms)
{
	if (requested_ms < MTK_FM_PROBE_MIN_WAIT_MS)
		return MTK_FM_PROBE_MIN_WAIT_MS;
	if (requested_ms > MTK_FM_PROBE_MAX_WAIT_MS)
		return MTK_FM_PROBE_MAX_WAIT_MS;
	return requested_ms;
}

void mtk_fm_stp_rx_summary_init(struct mtk_fm_rx_summary *sum)
{
	if (!sum)
		return;
	memset(sum, 0, sizeof(*sum));
}

int mtk_fm_stp_rx_summary_append(struct mtk_fm_rx_summary *sum,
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

	if (sum->raw_len < MTK_FM_PROBE_RAW_BYTES) {
		size_t room = MTK_FM_PROBE_RAW_BYTES - sum->raw_len;
		size_t copy_len = len < room ? len : room;

		memcpy(&sum->raw[sum->raw_len], buf, copy_len);
		sum->raw_len += (u8)copy_len;
	}

	return 0;
}

int mtk_fm_stp_format_hex(const u8 *buf, size_t len,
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

int mtk_fm_stp_format_rx_hex(const struct mtk_fm_rx_summary *sum,
			     char *out, size_t out_sz)
{
	if (!sum || sum->raw_len > MTK_FM_PROBE_RAW_BYTES)
		return -EINVAL;

	return mtk_fm_stp_format_hex(sum->raw, sum->raw_len, out, out_sz);
}

int mtk_fm_stp_build_ro_cmd(enum mtk_fm_stp_probe_mode mode,
			    u32 reg8, u32 addr32,
			    u8 *out, size_t out_sz, size_t *out_len)
{
	if (!out || !out_len)
		return -EINVAL;

	switch (mode) {
	case MTK_FM_PROBE_MODE_FM_REG:
		if (reg8 > 0xffU)
			return -EINVAL;
		if (out_sz < MTK_FM_STP_FM_REG_READ_BYTES)
			return -ENOSPC;
		out[0] = MTK_FM_STP_PKT_CMD;
		out[1] = MTK_FM_OPC_REG_READ;
		put_unaligned_le16(1U, &out[2]);
		out[4] = (u8)reg8;
		*out_len = MTK_FM_STP_FM_REG_READ_BYTES;
		return 0;

	case MTK_FM_PROBE_MODE_HOST_REG:
		if (out_sz < MTK_FM_STP_HOST_REG_READ_BYTES)
			return -ENOSPC;
		out[0] = MTK_FM_STP_PKT_CMD;
		out[1] = MTK_FM_OPC_HOST_REG_READ;
		put_unaligned_le16(4U, &out[2]);
		put_unaligned_le32(addr32, &out[4]);
		*out_len = MTK_FM_STP_HOST_REG_READ_BYTES;
		return 0;

	default:
		return -EPERM;
	}
}

int mtk_fm_stp_validate_ro_packet(const u8 *buf, size_t len)
{
	u16 payload_len;

	if (!buf || len < MTK_FM_STP_HDR_BYTES ||
	    len > MTK_FM_STP_MAX_CMD_BYTES)
		return -EINVAL;

	if (buf[0] != MTK_FM_STP_PKT_CMD)
		return -EPERM;

	payload_len = get_unaligned_le16(&buf[2]);
	if ((size_t)payload_len != len - MTK_FM_STP_HDR_BYTES)
		return -EINVAL;

	switch (buf[1]) {
	case MTK_FM_OPC_REG_READ:
		return len == MTK_FM_STP_FM_REG_READ_BYTES ? 0 : -EINVAL;
	case MTK_FM_OPC_HOST_REG_READ:
		return len == MTK_FM_STP_HOST_REG_READ_BYTES ? 0 : -EINVAL;
	default:
		return -EPERM;
	}
}

static void mtk_fm_drain_stp_rx(struct mtk_fm_stp_probe_ctx *ctx)
{
	unsigned long flags;
	unsigned int iter = 0;
	bool got_data = false;
	int len;

	while (iter++ < MTK_FM_PROBE_MAX_DRAIN_ITERS &&
	       !atomic_read(&ctx->resetting) &&
	       !ctx->ops->stp_is_rxqueue_empty(FM_TASK_INDX)) {
		len = ctx->ops->stp_receive_data(ctx->rx_buf,
						 sizeof(ctx->rx_buf),
						 FM_TASK_INDX);
		if (len <= 0)
			break;

		spin_lock_irqsave(&ctx->summary_lock, flags);
		mtk_fm_stp_rx_summary_append(&ctx->summary, ctx->rx_buf,
					     (size_t)len);
		spin_unlock_irqrestore(&ctx->summary_lock, flags);
		got_data = true;
	}

	if (got_data)
		complete(&ctx->wait_done);
}

static void mtk_fm_stp_rx_work(struct work_struct *work)
{
	struct mtk_fm_stp_probe_ctx *ctx =
		container_of(work, struct mtk_fm_stp_probe_ctx, rx_work);

	if (atomic_read(&ctx->stopping))
		return;

	mtk_fm_drain_stp_rx(ctx);
}

static void mtk_fm_stp_event_cb(void)
{
	struct mtk_fm_stp_probe_ctx *ctx;

	rcu_read_lock();
	ctx = rcu_dereference(g_probe_ctx);
	if (ctx && !atomic_read(&ctx->stopping) &&
	    !atomic_read(&ctx->resetting))
		ctx->ops->schedule_rx_work(&ctx->rx_work);
	rcu_read_unlock();
}

static void mtk_fm_wmt_msg_cb(int src, int dst, int msg_type,
			      void *buf, unsigned int sz)
{
	struct mtk_fm_stp_probe_ctx *ctx;
	unsigned int rst_msg;

	rcu_read_lock();
	ctx = rcu_dereference(g_probe_ctx);
	if (!ctx || atomic_read(&ctx->stopping)) {
		rcu_read_unlock();
		return;
	}

	pr_info("mtk_fm_stp_probe: wmt_msg src=%d dst=%d type=%d sz=%u\n",
		src, dst, msg_type, sz);

	if (msg_type == WMTMSG_TYPE_RESET && buf && sz >= sizeof(unsigned int)) {
		rst_msg = *(const unsigned int *)buf;
		if (rst_msg == WMTRSTMSG_RESET_START) {
			atomic_set(&ctx->resetting, 1);
			pr_warn("mtk_fm_stp_probe: CONNSYS whole-chip reset start\n");
			complete(&ctx->wait_done);
		} else if (rst_msg == WMTRSTMSG_RESET_END) {
			pr_info("mtk_fm_stp_probe: CONNSYS whole-chip reset end\n");
		}
	}
	rcu_read_unlock();
}

void mtk_fm_stp_test_wmt_msg_cb(int src, int dst, int msg_type,
				void *buf, unsigned int sz)
{
	mtk_fm_wmt_msg_cb(src, dst, msg_type, buf, sz);
}

void mtk_fm_stp_test_event_cb(void)
{
	mtk_fm_stp_event_cb();
}

int mtk_fm_stp_send_ro_packet(struct mtk_fm_stp_probe_ctx *ctx,
			      const u8 *buf, size_t len)
{
	char cmd_hex[MTK_FM_PROBE_CMD_HEX_SIZE];
	int ret;
	int sent;

	ret = mtk_fm_stp_validate_ro_packet(buf, len);
	if (ret < 0) {
		pr_err("mtk_fm_stp_probe: blocked non-read-only or invalid STP frame (%d)\n",
		       ret);
		return ret;
	}

	if (ctx->tx_sent)
		return -EBUSY;
	ctx->tx_sent = true;

	if (mtk_fm_stp_format_hex(buf, len, cmd_hex, sizeof(cmd_hex)) < 0)
		strscpy(cmd_hex, "fmt_err", sizeof(cmd_hex));

	pr_info("mtk_fm_stp_probe: sending RO STP read on FM_TASK_INDX=%u len=%zu cmd=[%s]\n",
		FM_TASK_INDX, len, cmd_hex);

	sent = ctx->ops->stp_send_data(buf, (unsigned int)len, FM_TASK_INDX);
	if (sent < 0) {
		pr_err("mtk_fm_stp_probe: mtk_wcn_stp_send_data(FM) failed (%d)\n",
		       sent);
		return sent;
	}
	if (sent != (int)len) {
		pr_err("mtk_fm_stp_probe: mtk_wcn_stp_send_data(FM) short TX %d/%zu\n",
		       sent, len);
		return -EIO;
	}

	return 0;
}

void mtk_fm_stp_teardown_probe(struct mtk_fm_stp_probe_ctx *ctx)
{
	const struct mtk_fm_stp_ops *ops;

	if (!ctx)
		return;

	ops = ctx->ops;
	atomic_set(&ctx->stopping, 1);

	if (ctx->fm_powered) {
		if (!ops->wmt_func_off(WMTDRV_TYPE_FM))
			pr_warn("mtk_fm_stp_probe: mtk_wcn_wmt_func_off(WMTDRV_TYPE_FM) failed\n");
		ctx->fm_powered = false;
	}

	if (ctx->stp_cb_registered) {
		ops->stp_register_event_cb(FM_TASK_INDX, NULL);
		ctx->stp_cb_registered = false;
	}
	if (ctx->wmt_cb_registered) {
		ops->wmt_msgcb_unreg(WMTDRV_TYPE_FM);
		ctx->wmt_cb_registered = false;
	}

	rcu_assign_pointer(g_probe_ctx, NULL);
	ops->sync_rcu();
	ops->cancel_rx_work(&ctx->rx_work);
	kfree(ctx);
}

static bool mtk_fm_stp_ops_valid(const struct mtk_fm_stp_ops *ops)
{
	return ops && ops->wmt_msgcb_reg && ops->wmt_msgcb_unreg &&
	       ops->stp_register_event_cb && ops->wmt_func_on &&
	       ops->wmt_func_off && ops->stp_is_ready &&
	       ops->stp_send_data && ops->stp_receive_data &&
	       ops->stp_is_rxqueue_empty && ops->sync_rcu &&
	       ops->cancel_rx_work && ops->schedule_rx_work &&
	       ops->wait_for_done;
}

int mtk_fm_stp_run_probe(const struct mtk_fm_stp_probe_cfg *cfg,
			 const struct mtk_fm_stp_ops *ops,
			 struct mtk_fm_stp_probe_ctx **out_ctx)
{
	struct mtk_fm_stp_probe_ctx *ctx;
	struct mtk_fm_rx_summary summary;
	enum mtk_fm_stp_probe_mode mode;
	char hex_buf[MTK_FM_PROBE_HEX_BUF_SIZE];
	u8 cmd_buf[MTK_FM_STP_MAX_CMD_BYTES];
	size_t cmd_len = 0;
	unsigned long flags;
	unsigned long rem;
	unsigned int bounded_ms;
	int ret;

	if (!cfg)
		return -EINVAL;

	if (out_ctx)
		*out_ctx = NULL;

	if (!cfg->power_on) {
		pr_info("mtk_fm_stp_probe: loaded with power_on=0 (no hardware action)\n");
		return 0;
	}

	if (!mtk_fm_stp_ops_valid(ops))
		return -EINVAL;

	mode = cfg->host_reg ? MTK_FM_PROBE_MODE_HOST_REG :
			       MTK_FM_PROBE_MODE_FM_REG;
	ret = mtk_fm_stp_build_ro_cmd(mode, cfg->fm_reg, cfg->host_addr,
				      cmd_buf, sizeof(cmd_buf), &cmd_len);
	if (ret < 0)
		return ret;

	ret = mtk_fm_stp_validate_ro_packet(cmd_buf, cmd_len);
	if (ret < 0)
		return ret;

	ctx = kzalloc_obj(*ctx, GFP_KERNEL);
	if (!ctx)
		return -ENOMEM;

	ctx->ops = ops;
	spin_lock_init(&ctx->summary_lock);
	init_completion(&ctx->wait_done);
	INIT_WORK(&ctx->rx_work, mtk_fm_stp_rx_work);
	mtk_fm_stp_rx_summary_init(&ctx->summary);
	atomic_set(&ctx->resetting, 0);
	atomic_set(&ctx->stopping, 0);

	rcu_assign_pointer(g_probe_ctx, ctx);

	if (!ops->wmt_msgcb_reg(WMTDRV_TYPE_FM, mtk_fm_wmt_msg_cb)) {
		pr_err("mtk_fm_stp_probe: mtk_wcn_wmt_msgcb_reg(FM) failed\n");
		ret = -EIO;
		goto err_unwind;
	}
	ctx->wmt_cb_registered = true;

	if (ops->stp_register_event_cb(FM_TASK_INDX, mtk_fm_stp_event_cb) < 0) {
		pr_err("mtk_fm_stp_probe: mtk_wcn_stp_register_event_cb(FM) failed\n");
		ret = -EIO;
		goto err_unwind;
	}
	ctx->stp_cb_registered = true;

	bounded_ms = mtk_fm_stp_clamp_wait_ms(cfg->wait_ms);
	pr_info("mtk_fm_stp_probe: power_on=1 requested (wait_ms=%u, host_reg=%u)\n",
		bounded_ms, cfg->host_reg ? 1U : 0U);

	if (!ops->wmt_func_on(WMTDRV_TYPE_FM)) {
		pr_err("mtk_fm_stp_probe: mtk_wcn_wmt_func_on(WMTDRV_TYPE_FM) failed\n");
		ret = -EIO;
		goto err_unwind;
	}
	ctx->fm_powered = true;

	if (!ops->stp_is_ready() || atomic_read(&ctx->resetting)) {
		pr_err("mtk_fm_stp_probe: STP transport not ready after FM func_on\n");
		ret = -EIO;
		goto err_unwind;
	}

	ret = mtk_fm_stp_send_ro_packet(ctx, cmd_buf, cmd_len);
	if (ret < 0)
		goto err_unwind;

	ops->schedule_rx_work(&ctx->rx_work);
	rem = ops->wait_for_done(&ctx->wait_done, bounded_ms);
	if (rem > 0 && atomic_read(&ctx->resetting))
		pr_warn("mtk_fm_stp_probe: wait ended early due to CONNSYS reset\n");

	atomic_set(&ctx->stopping, 1);
	if (ctx->stp_cb_registered) {
		ops->stp_register_event_cb(FM_TASK_INDX, NULL);
		ctx->stp_cb_registered = false;
	}
	ops->cancel_rx_work(&ctx->rx_work);

	if (!atomic_read(&ctx->resetting))
		mtk_fm_drain_stp_rx(ctx);

	spin_lock_irqsave(&ctx->summary_lock, flags);
	summary = ctx->summary;
	spin_unlock_irqrestore(&ctx->summary_lock, flags);

	if (mtk_fm_stp_format_rx_hex(&summary, hex_buf, sizeof(hex_buf)) < 0)
		strscpy(hex_buf, "fmt_err", sizeof(hex_buf));

	pr_info("mtk_fm_stp_probe: FM_TASK_INDX rx_bytes=%llu chunks=%u raw_len=%u raw_hex=[%s] reset=%d\n",
		summary.total_bytes, summary.chunk_count,
		summary.raw_len, hex_buf, atomic_read(&ctx->resetting));

	mtk_fm_stp_teardown_probe(ctx);
	return 0;

err_unwind:
	mtk_fm_stp_teardown_probe(ctx);
	return ret;
}

static void mtk_fm_hw_sync_rcu(void)
{
	synchronize_rcu();
}

static void mtk_fm_hw_cancel_work(struct work_struct *work)
{
	cancel_work_sync(work);
}

static void mtk_fm_hw_schedule_work(struct work_struct *work)
{
	schedule_work(work);
}

static unsigned long mtk_fm_hw_wait_done(struct completion *done,
					 unsigned int timeout_ms)
{
	return wait_for_completion_timeout(done, msecs_to_jiffies(timeout_ms));
}

static const struct mtk_fm_stp_ops mtk_fm_stp_hw_ops = {
	.wmt_msgcb_reg = mtk_wcn_wmt_msgcb_reg,
	.wmt_msgcb_unreg = mtk_wcn_wmt_msgcb_unreg,
	.stp_register_event_cb = mtk_wcn_stp_register_event_cb,
	.wmt_func_on = mtk_wcn_wmt_func_on,
	.wmt_func_off = mtk_wcn_wmt_func_off,
	.stp_is_ready = mtk_wcn_stp_is_ready,
	.stp_send_data = mtk_wcn_stp_send_data,
	.stp_receive_data = mtk_wcn_stp_receive_data,
	.stp_is_rxqueue_empty = mtk_wcn_stp_is_rxqueue_empty,
	.sync_rcu = mtk_fm_hw_sync_rcu,
	.cancel_rx_work = mtk_fm_hw_cancel_work,
	.schedule_rx_work = mtk_fm_hw_schedule_work,
	.wait_for_done = mtk_fm_hw_wait_done,
};

static int __init mtk_fm_stp_probe_init(void)
{
	const struct mtk_fm_stp_probe_cfg cfg = {
		.power_on = power_on,
		.host_reg = host_reg,
		.fm_reg = fm_reg,
		.host_addr = host_addr,
		.wait_ms = wait_ms,
	};

	return mtk_fm_stp_run_probe(&cfg, &mtk_fm_stp_hw_ops, &g_owned_ctx);
}

static void __exit mtk_fm_stp_probe_exit(void)
{
	struct mtk_fm_stp_probe_ctx *ctx = g_owned_ctx;

	if (ctx) {
		g_owned_ctx = NULL;
		mtk_fm_stp_teardown_probe(ctx);
	}
	pr_info("mtk_fm_stp_probe: unloaded\n");
}

module_init(mtk_fm_stp_probe_init);
module_exit(mtk_fm_stp_probe_exit);

MODULE_SOFTDEP("pre: wmt_drv");
MODULE_DESCRIPTION("MediaTek MT6631 WMT/STP FM diagnostic probe");
MODULE_LICENSE("GPL");
