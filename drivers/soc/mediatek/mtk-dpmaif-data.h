/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (c) 2026 Omnipha
 *
 * Bounded RX/TX data-path engine for MediaTek MT6855 / Gen97 DPMAIF v3 (#97).
 *
 * Implements DL BAT/FRG pool ownership, PIT sequence/descriptor parsing,
 * multi-fragment RX SKB reassembly, UL Gen97 8-byte DRB framing, doorbell
 * submission, TX completion release, and clean teardown/unwinding following:
 *   - drivers/net/wwan/t7xx/t7xx_hif_dpmaif_rx.c
 *   - drivers/net/wwan/t7xx/t7xx_hif_dpmaif_tx.c
 *   - drivers/net/wwan/t7xx/t7xx_hif_dpmaif.c
 *
 * Kept hardware-free via mtk-dpmaif-plat and mtk_dpmaif_data_ops so all
 * queue bounds, ownership, limits, and error paths can be verified on-host.
 */

#ifndef __MTK_DPMAIF_DATA_H__
#define __MTK_DPMAIF_DATA_H__

#include <linux/spinlock.h>
#include <linux/types.h>

#include "mtk-dpmaif-desc.h"
#include "mtk-dpmaif-net.h"
#include "mtk-dpmaif-plat.h"

#define MTK_DPMAIF_DATA_MAX_TX_FRAGS	17U
#define MTK_DPMAIF_DATA_MAX_TX_SEGS	(MTK_DPMAIF_DATA_MAX_TX_FRAGS + 1U)
#define MTK_DPMAIF_DATA_MAX_RX_PDS	(MTK_DPMAIF_DATA_MAX_TX_FRAGS + 1U)

#define MTK_DPMAIF_DATA_BAT_REL_THRES	30U	/* DPMAIF_BAT_CNT_THRESHOLD */
#define MTK_DPMAIF_DATA_PIT_REL_THRES	60U	/* DPMAIF_PIT_CNT_THRESHOLD */
#define MTK_DPMAIF_DATA_PIT_NOTIFY_CNT	128U	/* DPMAIF_NOTIFY_RELEASE_COUNT */
#define MTK_DPMAIF_DATA_PIT_SEQ_POLLS	100U	/* 2000 us / 20 us */
#define MTK_DPMAIF_DATA_PIT_SEQ_MAX_RETRY	8U
#define MTK_DPMAIF_DATA_TX_PRIO_MARK	0x80000000U
#define MTK_DPMAIF_DATA_TX_PRIO_CNTL	0x1000U

struct page;
struct sk_buff;

struct mtk_dpmaif_data_cfg {
	u32 bat_cnt;
	u32 pit_cnt;
	u32 drb_cnt;
	u32 txq_num;
	u32 bat_buf_sz;
	u32 frg_buf_sz;
	u32 max_mtu;
	u32 bat_rel_thres;
	u32 pit_rel_thres;
	u32 pit_notify_batch;
	u32 pit_seq_poll_iters;
	u32 tx_stop_thres;
	bool enable_frg;
};

struct mtk_dpmaif_data_ops {
	void *priv;
	void *(*mem_alloc)(void *priv, size_t size);
	void (*mem_free)(void *priv, void *ptr);

	struct sk_buff *(*rx_skb_alloc)(void *priv, u32 size);
	void (*skb_free)(void *priv, struct sk_buff *skb);
	int (*rx_skb_set_data)(void *priv, struct sk_buff *skb,
			       u32 offset, u32 len);

	struct page *(*rx_frag_alloc)(void *priv, u32 size, u32 *offset_out);
	void (*rx_frag_free)(void *priv, struct page *page);
	int (*rx_skb_add_frag)(void *priv, struct sk_buff *skb,
			       struct page *page, u32 offset,
			       u32 len, u32 truesize);

	int (*dma_map_rx_skb)(void *priv, struct sk_buff *skb, u32 size,
			      u64 *dma_addr_out);
	void (*dma_unmap_rx_skb)(void *priv, u64 dma_addr, u32 size);
	int (*dma_map_rx_frag)(void *priv, struct page *page, u32 offset,
			       u32 size, u64 *dma_addr_out);
	void (*dma_unmap_rx_frag)(void *priv, u64 dma_addr, u32 size);
	void (*dma_sync_pit_cpu)(void *priv,
				 const struct mtk_dpmaif_dma_buf *pit_buf,
				 size_t offset, size_t len);

	int (*tx_skb_inspect)(void *priv, const struct sk_buff *skb,
			      u32 *pkt_len_out, u8 *ip_ver_out,
			      bool *csum_partial_out, bool *high_prio_out,
			      u16 *seg_lens_out, size_t max_segs,
			      size_t *seg_cnt_out);
	int (*tx_dma_map_seg)(void *priv, const struct sk_buff *skb,
			      size_t seg_idx, u64 *dma_addr_out);
	void (*tx_dma_unmap_seg)(void *priv, u64 dma_addr, u32 len,
				 bool is_frag);

	void (*udelay)(void *priv, unsigned int usecs);
	void (*schedule_rx_refill)(void *priv);
	void (*pit_seq_err)(void *priv, u32 pit_idx, u8 obs_seq, u8 expect_seq,
			    u64 timeouts, u32 consec);
};

struct mtk_dpmaif_bat_slot {
	struct sk_buff *skb;
	u64 dma_addr;
	u32 data_len;
};

struct mtk_dpmaif_frg_slot {
	struct page *page;
	u64 dma_addr;
	u32 offset;
	u32 data_len;
};

struct mtk_dpmaif_bat_pool {
	struct mtk_dpmaif_ring ring;
	struct mtk_dpmaif_bat_slot *bat_slots;
	struct mtk_dpmaif_frg_slot *frg_slots;
	u8 *done_map;
	u32 done_cnt;
	bool is_frag;
	bool refilling;
	spinlock_t lock;
};

struct mtk_dpmaif_rx_asm {
	bool msg_received;
	bool pd_started;
	bool err_payload;
	struct mtk_dpmaif_pit_msg msg;
	struct mtk_dpmaif_pit_pd pds[MTK_DPMAIF_DATA_MAX_RX_PDS];
	u32 pd_cnt;
	struct sk_buff *cur_skb;
};

struct mtk_dpmaif_rx_data {
	struct mtk_dpmaif_ring pit_ring;
	struct mtk_dpmaif_bat_pool bat;
	struct mtk_dpmaif_bat_pool frg;
	struct mtk_dpmaif_rx_asm asm_pkt;
	spinlock_t refill_lock;
	u8 expect_pit_seq;
	u32 pit_remain_rel;
	u64 rx_packets;
	u64 rx_bytes;
	u64 rx_dropped;
	u64 rx_errors;
	u64 pit_seq_timeouts;
	u64 pit_seq_mismatches;
	u32 pit_seq_consec_tmo;
	u32 last_pit_seq_idx;
	u8 last_pit_seq_obs;
	u8 last_pit_seq_exp;
	bool pit_seq_stalled;
	u64 refill_calls;
};

struct mtk_dpmaif_drb_slot {
	struct sk_buff *skb;
	u64 dma_addr;
	u16 data_len;
	bool is_msg;
	bool is_frag;
	bool is_last;
};

struct mtk_dpmaif_txq_data {
	struct mtk_dpmaif_ring ring;
	struct mtk_dpmaif_drb_slot *slots;
	spinlock_t lock;
	bool started;
	u64 tx_packets;
	u64 tx_bytes;
	u64 tx_drbs;
	u64 tx_dropped;
	u64 tx_errors;
	u64 tx_busy_cnt;
	u64 tx_done_cnt;
};

struct mtk_dpmaif_data_state {
	struct mtk_dpmaif_data_cfg cfg;
	struct mtk_dpmaif_data_ops ops_copy;
	const struct mtk_dpmaif_data_ops *ops;
	struct mtk_dpmaif_plat_state *plat;
	struct mtk_dpmaif_net_state *net;

	struct mtk_dpmaif_rx_data rx;
	struct mtk_dpmaif_txq_data txq[MTK_DPMAIF_V3_TXQ_NUM];

	bool initialized;
	bool started;
	bool tearing_down;
};

void mtk_dpmaif_data_cfg_init_defaults(struct mtk_dpmaif_data_cfg *cfg,
				       const struct mtk_dpmaif_plat_cfg *plat_cfg,
				       const struct mtk_dpmaif_net_cfg *net_cfg);
int mtk_dpmaif_data_validate_cfg(const struct mtk_dpmaif_data_cfg *cfg,
				 const struct mtk_dpmaif_plat_cfg *plat_cfg,
				 const struct mtk_dpmaif_net_cfg *net_cfg);

int mtk_dpmaif_data_init(struct mtk_dpmaif_data_state *data,
			 struct mtk_dpmaif_plat_state *plat,
			 struct mtk_dpmaif_net_state *net,
			 bool allow_md1_release_guard,
			 bool allow_dpmaif_probe_guard,
			 const struct mtk_dpmaif_data_cfg *cfg,
			 const struct mtk_dpmaif_data_ops *ops);
int mtk_dpmaif_data_start(struct mtk_dpmaif_data_state *data,
			  bool allow_md1_release_guard,
			  bool allow_dpmaif_probe_guard);
void mtk_dpmaif_data_stop(struct mtk_dpmaif_data_state *data);
void mtk_dpmaif_data_teardown(struct mtk_dpmaif_data_state *data);

void mtk_dpmaif_data_get_net_ops(struct mtk_dpmaif_net_ops *net_ops,
				 struct mtk_dpmaif_data_state *data);

int mtk_dpmaif_data_rx_poll(void *priv, u32 rxq_idx, int budget, bool *more);
void mtk_dpmaif_data_rx_unmask(void *priv, u32 rxq_idx);
int mtk_dpmaif_data_refill_rx(struct mtk_dpmaif_data_state *data);

int mtk_dpmaif_data_tx_submit(void *priv, u8 if_id, u8 txq_idx,
			      struct sk_buff *skb);
int mtk_dpmaif_data_tx_done(struct mtk_dpmaif_data_state *data, u8 txq_idx,
			    u32 budget);

#endif /* __MTK_DPMAIF_DATA_H__ */
