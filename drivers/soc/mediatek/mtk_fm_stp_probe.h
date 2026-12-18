/* SPDX-License-Identifier: GPL-2.0 */
/*
 * mtk_fm_stp_probe.h -- Diagnostic WMT/STP FM read-only probe definitions
 */

#ifndef _MTK_FM_STP_PROBE_H_
#define _MTK_FM_STP_PROBE_H_

#include <linux/atomic.h>
#include <linux/completion.h>
#include <linux/spinlock.h>
#include <linux/types.h>
#include <linux/workqueue.h>

/* Exported WMT/STP ABI constants (beryl wmt_exp.h / stp_exp.h) */
#define WMTDRV_TYPE_FM			1
#define WMTMSG_TYPE_POWER_ON		0
#define WMTMSG_TYPE_POWER_OFF		1
#define WMTMSG_TYPE_RESET		2
#define WMTMSG_TYPE_STP_RDY		3
#define WMTMSG_TYPE_HW_FUNC_ON		4
#define WMTRSTMSG_RESET_START		0x0
#define WMTRSTMSG_RESET_END		0x1
#define FM_TASK_INDX			1

/*
 * STP FM command framing (measured in stock fmradio_drv_mt6631_6635.ko):
 * 4-byte header: [0]=0x01 (CMD), [1]=opcode, [2..3]=__le16 payload_len
 */
#define MTK_FM_STP_PKT_CMD		0x01U
#define MTK_FM_STP_HDR_BYTES		4U
#define MTK_FM_STP_FM_REG_READ_BYTES	5U
#define MTK_FM_STP_HOST_REG_READ_BYTES	8U
#define MTK_FM_STP_MAX_CMD_BYTES	8U

/* Read-only opcodes */
#define MTK_FM_OPC_REG_READ		0x03U
#define MTK_FM_OPC_HOST_REG_READ	0x18U

/* Write opcodes explicitly blocked by the read-only gate */
#define MTK_FM_OPC_REG_WRITE		0x04U
#define MTK_FM_OPC_HOST_REG_WRITE	0x19U

/* Default read-only targets (MODEM-GPS-NFC.md #89) */
#define MTK_FM_DEFAULT_REG		0x61U
#define MTK_FM_DEFAULT_HOST_ADDR	0x8102600cU

#define MTK_FM_PROBE_RAW_BYTES		64U
#define MTK_FM_PROBE_HEX_BUF_SIZE	(MTK_FM_PROBE_RAW_BYTES * 3U)
#define MTK_FM_PROBE_CMD_HEX_SIZE	(MTK_FM_STP_MAX_CMD_BYTES * 3U)
#define MTK_FM_PROBE_RX_BUF_SIZE	2048U
#define MTK_FM_PROBE_MIN_WAIT_MS	100U
#define MTK_FM_PROBE_DEFAULT_WAIT_MS	2000U
#define MTK_FM_PROBE_MAX_WAIT_MS	10000U
#define MTK_FM_PROBE_MAX_DRAIN_ITERS	64U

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

enum mtk_fm_stp_probe_mode {
	MTK_FM_PROBE_MODE_FM_REG = 0,
	MTK_FM_PROBE_MODE_HOST_REG = 1,
};

struct mtk_fm_rx_summary {
	u64 total_bytes;
	u32 chunk_count;
	u8 raw_len;
	u8 raw[MTK_FM_PROBE_RAW_BYTES];
};

struct mtk_fm_stp_probe_cfg {
	bool power_on;
	bool host_reg;
	u32 fm_reg;
	u32 host_addr;
	u32 wait_ms;
};

struct mtk_fm_stp_ops {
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

struct mtk_fm_stp_probe_ctx {
	const struct mtk_fm_stp_ops *ops;
	spinlock_t summary_lock;
	struct mtk_fm_rx_summary summary;
	struct work_struct rx_work;
	struct completion wait_done;
	atomic_t resetting;
	atomic_t stopping;
	bool wmt_cb_registered;
	bool stp_cb_registered;
	bool fm_powered;
	bool tx_sent;
	u8 rx_buf[MTK_FM_PROBE_RX_BUF_SIZE];
};

unsigned int mtk_fm_stp_clamp_wait_ms(unsigned int requested_ms);
void mtk_fm_stp_rx_summary_init(struct mtk_fm_rx_summary *sum);
int mtk_fm_stp_rx_summary_append(struct mtk_fm_rx_summary *sum,
				 const u8 *buf, size_t len);
int mtk_fm_stp_format_hex(const u8 *buf, size_t len,
			  char *out, size_t out_sz);
int mtk_fm_stp_format_rx_hex(const struct mtk_fm_rx_summary *sum,
			     char *out, size_t out_sz);
int mtk_fm_stp_build_ro_cmd(enum mtk_fm_stp_probe_mode mode,
			    u32 fm_reg, u32 host_addr,
			    u8 *out, size_t out_sz, size_t *out_len);
int mtk_fm_stp_validate_ro_packet(const u8 *buf, size_t len);
int mtk_fm_stp_send_ro_packet(struct mtk_fm_stp_probe_ctx *ctx,
			      const u8 *buf, size_t len);
int mtk_fm_stp_run_probe(const struct mtk_fm_stp_probe_cfg *cfg,
			 const struct mtk_fm_stp_ops *ops,
			 struct mtk_fm_stp_probe_ctx **out_ctx);
void mtk_fm_stp_teardown_probe(struct mtk_fm_stp_probe_ctx *ctx);
void mtk_fm_stp_test_wmt_msg_cb(int src, int dst, int msg_type,
				void *buf, unsigned int sz);
void mtk_fm_stp_test_event_cb(void);

#endif /* _MTK_FM_STP_PROBE_H_ */
