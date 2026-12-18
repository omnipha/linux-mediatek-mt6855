/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (c) 2026 Omnipha
 *
 * Bounded WWAN/CCMNI net-device and NAPI skeleton for MediaTek MT6855 /
 * Gen97 DPMAIF v3 (#97).
 *
 * Net-device setup, NAPI lifecycle on a shared dummy netdev, and WWAN ops
 * registration follow mainline drivers/net/wwan/t7xx/t7xx_netdev.{c,h},
 * drivers/net/wwan/t7xx/t7xx_hif_dpmaif_rx.c, and drivers/net/wwan/wwan_core.c,
 * bounded to MT6855 Gen97 queue and CCMNI limits.
 */

#ifndef __MTK_DPMAIF_NET_H__
#define __MTK_DPMAIF_NET_H__

#include <linux/atomic.h>
#include <linux/netdevice.h>
#include <linux/spinlock.h>
#include <linux/types.h>
#include <linux/wwan.h>

#include "mtk-dpmaif-desc.h"
#include "mtk-dpmaif-plat.h"

/* Netdev / NAPI bounds (t7xx_netdev.h:27-33, t7xx_netdev.c:224-254) */
#define MTK_DPMAIF_NET_DEFAULT_LINK_ID	0U
#define MTK_DPMAIF_NET_MIN_MTU		68U
#define MTK_DPMAIF_NET_DEFAULT_MTU	1500U
#define MTK_DPMAIF_NET_MAX_MTU		3000U	/* <= MTK_DPMAIF_HW_MTU_SIZE (3080) */
#define MTK_DPMAIF_NET_HEADROOM		16U	/* covers 4 B LHIF & 16 B ccci_header */
#define MTK_DPMAIF_NET_MAX_HEADROOM	64U
#define MTK_DPMAIF_NET_DEFAULT_BUDGET	128U	/* NIC_NAPI_POLL_BUDGET */
#define MTK_DPMAIF_NET_MAX_BUDGET	256U
#define MTK_DPMAIF_NET_WDT_TO_SECS	1U	/* CCMNI_NETDEV_WDT_TO = 1 * HZ */

struct mtk_dpmaif_net_state;
struct sk_buff;

struct mtk_dpmaif_net_cfg {
	u32 rxq_num;
	u32 txq_num;
	u32 max_links;
	u32 def_link_id;
	u32 napi_budget;
	u32 txq_depth;
	u32 default_mtu;
	u32 max_mtu;
	u32 needed_headroom;
	bool allow_tx;
	bool schedule_napi_on_open;
};

struct mtk_dpmaif_net_ops {
	void *priv;
	int (*rx_poll)(void *priv, u32 rxq_idx, int budget, bool *more);
	void (*rx_unmask)(void *priv, u32 rxq_idx);
	int (*tx_submit)(void *priv, u8 if_id, u8 txq_idx, struct sk_buff *skb);
};

struct mtk_dpmaif_net_txq_state {
	u32 max_pkts;
	u32 queued_pkts;
	bool stopped;
	u64 done_seq;
	u64 tx_packets;
	u64 tx_bytes;
	u64 tx_dropped;
	u64 full_cnt;
	u64 wake_cnt;
};

struct mtk_dpmaif_net_rxq_state {
	struct napi_struct napi;
	struct mtk_dpmaif_net_state *net;
	u32 index;
	bool napi_added;
	bool napi_enabled;
	bool que_started;
	u64 poll_calls;
	u64 rx_packets;
	u64 rx_dropped;
	u64 schedule_calls;
};

struct mtk_dpmaif_net_link {
	u8 if_id;
	atomic_t usage;
	struct net_device *dev;
	struct mtk_dpmaif_net_state *net;
};

struct mtk_dpmaif_net_state {
	struct mtk_dpmaif_net_cfg cfg;
	struct mtk_dpmaif_net_ops ops_copy;
	const struct mtk_dpmaif_net_ops *ops;
	struct device *parent_dev;
	struct mtk_dpmaif_plat_state *plat;

	struct net_device *dummy_dev;
	struct mtk_dpmaif_net_rxq_state rxq[MTK_DPMAIF_V3_RXQ_NUM];
	struct mtk_dpmaif_net_txq_state txq[MTK_DPMAIF_V3_TXQ_NUM];
	struct mtk_dpmaif_net_link *links[MTK_DPMAIF_CCMNI_MAX];

	u32 active_links;
	atomic_t napi_usr_refcnt;
	spinlock_t lock;

	bool wwan_registered;
	bool tearing_down;
	bool initialized;
};

void mtk_dpmaif_net_cfg_init_defaults(struct mtk_dpmaif_net_cfg *cfg,
				      const struct mtk_dpmaif_plat_cfg *plat_cfg);
int mtk_dpmaif_net_validate_cfg(const struct mtk_dpmaif_net_cfg *cfg,
				const struct mtk_dpmaif_plat_cfg *plat_cfg);

int mtk_dpmaif_net_register(struct mtk_dpmaif_net_state *net,
			    struct device *parent_dev,
			    struct mtk_dpmaif_plat_state *plat,
			    bool allow_md1_release_guard,
			    bool allow_dpmaif_probe_guard,
			    const struct mtk_dpmaif_net_cfg *cfg,
			    const struct mtk_dpmaif_net_ops *ops);
void mtk_dpmaif_net_teardown(struct mtk_dpmaif_net_state *net);

int mtk_dpmaif_net_schedule_rx(struct mtk_dpmaif_net_state *net, u32 rxq_idx);
int mtk_dpmaif_net_rx_deliver(struct mtk_dpmaif_net_state *net, u32 rxq_idx,
			      u8 if_id, struct sk_buff *skb, u8 ip_ver,
			      bool csum_unnecessary);
int mtk_dpmaif_net_tx_done_notify(struct mtk_dpmaif_net_state *net,
				  u8 txq_idx, u32 released_pkts);
int mtk_dpmaif_net_tx_full_notify(struct mtk_dpmaif_net_state *net, u8 txq_idx);

#endif /* __MTK_DPMAIF_NET_H__ */
