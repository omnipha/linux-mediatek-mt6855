/* SPDX-License-Identifier: GPL-2.0 */
/*
 * mtk_gnss_stp_probe.h -- Diagnostic WMT/STP GNSS probe definitions
 */

#ifndef _MTK_GNSS_STP_PROBE_H_
#define _MTK_GNSS_STP_PROBE_H_

#include <linux/atomic.h>
#include <linux/completion.h>
#include <linux/spinlock.h>
#include <linux/types.h>
#include <linux/workqueue.h>

/* Exported WMT/STP ABI constants (beryl wmt_exp.h / stp_exp.h) */
#define WMTDRV_TYPE_GPS			2
#define WMTMSG_TYPE_POWER_ON		0
#define WMTMSG_TYPE_POWER_OFF		1
#define WMTMSG_TYPE_RESET		2
#define WMTMSG_TYPE_STP_RDY		3
#define WMTMSG_TYPE_HW_FUNC_ON		4
#define WMTRSTMSG_RESET_START		0x0
#define WMTRSTMSG_RESET_END		0x1
#define GPS_TASK_INDX			2

/* Single allowed non-destructive PMTK sync ping (MODEM-GPS-NFC.md #91) */
#define MTK_GNSS_PMTK_SYNC_CMD		"$PMTK000*32\r\n"
#define MTK_GNSS_PMTK_SYNC_LEN		13U
#define MTK_GNSS_TX_HEX_SIZE		(MTK_GNSS_PMTK_SYNC_LEN * 3U)

#define MTK_GNSS_PROBE_HEAD_BYTES	64U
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
int mtk_wcn_stp_send_data(const unsigned char *buf,
			  unsigned int len, unsigned char type);
int mtk_wcn_stp_receive_data(unsigned char *buf,
			     unsigned int len, unsigned char type);
int mtk_wcn_stp_is_rxqueue_empty(unsigned char type);
int mtk_wcn_stp_register_event_cb(int type, mtk_stp_event_cb_t cb);

struct mtk_gnss_rx_summary {
	u64 total_bytes;
	u32 chunk_count;
	u8 head_len;
	u8 head[MTK_GNSS_PROBE_HEAD_BYTES];
};

struct mtk_gnss_stp_probe_cfg {
	bool power_on;
	bool send_sync;
	u32 wait_ms;
};

struct mtk_gnss_stp_ops {
	int (*wmt_msgcb_reg)(int type, mtk_wmt_msg_cb_t cb);
	int (*wmt_msgcb_unreg)(int type);
	int (*stp_register_event_cb)(int type, mtk_stp_event_cb_t cb);
	int (*wmt_func_on)(int type);
	int (*wmt_func_off)(int type);
	int (*stp_is_ready)(void);
	int (*stp_send_data)(const unsigned char *buf, unsigned int len,
			     unsigned char type);
	int (*stp_receive_data)(unsigned char *buf, unsigned int len,
				unsigned char type);
	int (*stp_is_rxqueue_empty)(unsigned char type);
	void (*sync_rcu)(void);
	void (*cancel_rx_work)(struct work_struct *work);
	void (*schedule_rx_work)(struct work_struct *work);
	unsigned long (*wait_for_done)(struct completion *done,
				       unsigned int wait_ms);
};

struct mtk_gnss_stp_probe_ctx {
	const struct mtk_gnss_stp_ops *ops;
	spinlock_t summary_lock;
	struct mtk_gnss_rx_summary summary;
	struct work_struct rx_work;
	struct completion wait_done;
	atomic_t resetting;
	atomic_t stopping;
	bool wmt_cb_registered;
	bool stp_cb_registered;
	bool gps_powered;
	bool wake_on_rx;
	bool tx_sent;
	u8 rx_buf[MTK_GNSS_PROBE_RX_BUF_SIZE];
};

unsigned int mtk_gnss_clamp_wait_ms(unsigned int requested_ms);
void mtk_gnss_rx_summary_init(struct mtk_gnss_rx_summary *sum);
int mtk_gnss_rx_summary_append(struct mtk_gnss_rx_summary *sum,
			       const u8 *buf, size_t len);
int mtk_gnss_format_hex(const u8 *buf, size_t len,
			char *out, size_t out_sz);
int mtk_gnss_format_rx_hex(const struct mtk_gnss_rx_summary *sum,
			   char *out, size_t out_sz);
int mtk_gnss_stp_validate_tx_packet(const u8 *buf, size_t len);
int mtk_gnss_stp_send_sync_packet(struct mtk_gnss_stp_probe_ctx *ctx,
				  const u8 *buf, size_t len);
int mtk_gnss_stp_run_probe(const struct mtk_gnss_stp_probe_cfg *cfg,
			   const struct mtk_gnss_stp_ops *ops);
void mtk_gnss_stp_teardown_probe(struct mtk_gnss_stp_probe_ctx *ctx);
void mtk_gnss_stp_test_wmt_msg_cb(int src, int dst, int msg_type,
				  void *buf, unsigned int sz);
void mtk_gnss_stp_test_event_cb(void);

#endif /* _MTK_GNSS_STP_PROBE_H_ */
