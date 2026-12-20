// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2026 Omnipha
 *
 * Bounded WWAN/CCMNI net-device and NAPI skeleton for MediaTek MT6855 /
 * Gen97 DPMAIF v3 (#97).
 *
 * Lifecycle, dummy NAPI netdev, ARPHRD_NONE raw-IP netdev flags/features, and
 * TX/RX queue flow control follow drivers/net/wwan/t7xx/t7xx_netdev.c and
 * drivers/net/wwan/wwan_core.c, gated behind allow_md1_release=1,
 * allow_dpmaif_probe=1, and plat->hw_initialized == true.
 */

#include <linux/atomic.h>
#include <linux/errno.h>
#include <linux/export.h>
#include <linux/if_arp.h>
#include <linux/if_ether.h>
#include <linux/jiffies.h>
#include <linux/module.h>
#include <linux/netdev_features.h>
#include <linux/netdevice.h>
#include <linux/skbuff.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/types.h>
#include <linux/wwan.h>
#include <net/pkt_sched.h>

#include "mtk-dpmaif-desc.h"
#include "mtk-dpmaif-net.h"
#include "mtk-dpmaif-plat.h"

#define MTK_DPMAIF_IP_VER_MASK		0xf0U
#define MTK_DPMAIF_IP_VER_V4		0x40U
#define MTK_DPMAIF_IP_VER_V6		0x60U

void mtk_dpmaif_net_cfg_init_defaults(struct mtk_dpmaif_net_cfg *cfg,
				      const struct mtk_dpmaif_plat_cfg *plat_cfg)
{
	u32 drb_entries = MTK_DPMAIF_DEFAULT_DRB_ENTRIES;
	u32 txq_num = MTK_DPMAIF_V3_TXQ_NUM;

	if (!cfg)
		return;

	if (plat_cfg) {
		if (plat_cfg->ul_drb_entry_size >= MTK_DPMAIF_MIN_RING_ENTRIES &&
		    plat_cfg->ul_drb_entry_size <= MTK_DPMAIF_MAX_DRB_ENTRIES)
			drb_entries = plat_cfg->ul_drb_entry_size;
		if (plat_cfg->txq_num >= 1U &&
		    plat_cfg->txq_num <= MTK_DPMAIF_V3_TXQ_NUM)
			txq_num = plat_cfg->txq_num;
	}

	memset(cfg, 0, sizeof(*cfg));
	cfg->rxq_num = MTK_DPMAIF_V3_RXQ_NUM;
	cfg->txq_num = txq_num;
	cfg->max_links = MTK_DPMAIF_CCMNI_MAX;
	cfg->def_link_id = MTK_DPMAIF_NET_DEFAULT_LINK_ID;
	cfg->napi_budget = MTK_DPMAIF_NET_DEFAULT_BUDGET;
	cfg->txq_depth = drb_entries - 1U;
	cfg->default_mtu = MTK_DPMAIF_NET_DEFAULT_MTU;
	cfg->max_mtu = MTK_DPMAIF_NET_MAX_MTU;
	cfg->needed_headroom = MTK_DPMAIF_NET_HEADROOM;
	cfg->allow_tx = false;
	cfg->schedule_napi_on_open = false;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_net_cfg_init_defaults);

int mtk_dpmaif_net_validate_cfg(const struct mtk_dpmaif_net_cfg *cfg,
				const struct mtk_dpmaif_plat_cfg *plat_cfg)
{
	u32 max_txq = MTK_DPMAIF_V3_TXQ_NUM;
	u32 max_rxq = MTK_DPMAIF_V3_RXQ_NUM;
	u32 max_drb = MTK_DPMAIF_MAX_DRB_ENTRIES;

	if (!cfg)
		return -EINVAL;

	if (plat_cfg) {
		max_rxq = plat_cfg->rxq_num;
		max_txq = plat_cfg->txq_num;
		max_drb = plat_cfg->ul_drb_entry_size;
	}

	if (cfg->rxq_num != MTK_DPMAIF_V3_RXQ_NUM || cfg->rxq_num != max_rxq)
		return -EINVAL;

	if (cfg->txq_num == 0U || cfg->txq_num > MTK_DPMAIF_V3_TXQ_NUM ||
	    cfg->txq_num > max_txq)
		return -EINVAL;

	if (cfg->max_links == 0U || cfg->max_links > MTK_DPMAIF_CCMNI_MAX)
		return -EINVAL;

	if (cfg->def_link_id != WWAN_NO_DEFAULT_LINK &&
	    (cfg->def_link_id >= cfg->max_links ||
	     cfg->def_link_id == MTK_DPMAIF_CCMNI_REPLICA_IDX))
		return -EINVAL;

	if (cfg->napi_budget == 0U ||
	    cfg->napi_budget > MTK_DPMAIF_NET_MAX_BUDGET)
		return -EINVAL;

	if (max_drb < MTK_DPMAIF_MIN_RING_ENTRIES ||
	    cfg->txq_depth < MTK_DPMAIF_MIN_RING_ENTRIES ||
	    cfg->txq_depth > max_drb - 1U)
		return -EINVAL;

	if (cfg->max_mtu < MTK_DPMAIF_NET_MIN_MTU ||
	    cfg->max_mtu > MTK_DPMAIF_NET_MAX_MTU)
		return -EINVAL;

	if (cfg->default_mtu < MTK_DPMAIF_NET_MIN_MTU ||
	    cfg->default_mtu > cfg->max_mtu)
		return -EINVAL;

	if (cfg->needed_headroom < MTK_DPMAIF_LHIF_HDR_SIZE ||
	    cfg->needed_headroom > MTK_DPMAIF_NET_MAX_HEADROOM)
		return -EINVAL;

	return 0;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_net_validate_cfg);

static void mtk_dpmaif_net_enable_napi(struct mtk_dpmaif_net_state *net)
{
	unsigned long flags;
	u32 i;

	for (i = 0U; i < net->cfg.rxq_num; i++) {
		struct mtk_dpmaif_net_rxq_state *rxq = &net->rxq[i];
		bool sched = false;

		if (!rxq->napi_added || rxq->napi_enabled)
			continue;

		napi_enable(&rxq->napi);
		spin_lock_irqsave(&net->lock, flags);
		rxq->napi_enabled = true;
		rxq->que_started = true;
		if (net->cfg.schedule_napi_on_open) {
			rxq->schedule_calls++;
			sched = true;
		}
		spin_unlock_irqrestore(&net->lock, flags);

		if (sched)
			napi_schedule(&rxq->napi);
	}
}

static void mtk_dpmaif_net_disable_napi(struct mtk_dpmaif_net_state *net)
{
	unsigned long flags;
	u32 i;

	for (i = 0U; i < net->cfg.rxq_num; i++) {
		struct mtk_dpmaif_net_rxq_state *rxq = &net->rxq[i];

		if (!rxq->napi_added || !rxq->napi_enabled)
			continue;

		spin_lock_irqsave(&net->lock, flags);
		rxq->que_started = false;
		spin_unlock_irqrestore(&net->lock, flags);

		napi_synchronize(&rxq->napi);
		napi_disable(&rxq->napi);

		spin_lock_irqsave(&net->lock, flags);
		rxq->napi_enabled = false;
		spin_unlock_irqrestore(&net->lock, flags);
	}
}

static void mtk_dpmaif_net_stop_ndev_queue(struct net_device *dev, u8 txq_idx)
{
	u16 ndev_q;
	struct netdev_queue *txq;

	if (!dev || dev->real_num_tx_queues == 0U)
		return;

	ndev_q = (txq_idx < dev->real_num_tx_queues) ? txq_idx : 0U;
	txq = netdev_get_tx_queue(dev, ndev_q);
	if (txq)
		netif_tx_stop_queue(txq);
}

static void mtk_dpmaif_net_wake_ndev_queue(struct net_device *dev, u8 txq_idx)
{
	u16 ndev_q;
	struct netdev_queue *txq;

	if (!dev || dev->real_num_tx_queues == 0U || !netif_running(dev))
		return;

	ndev_q = (txq_idx < dev->real_num_tx_queues) ? txq_idx : 0U;
	txq = netdev_get_tx_queue(dev, ndev_q);
	if (txq && netif_tx_queue_stopped(txq))
		netif_tx_wake_queue(txq);
}

static int mtk_dpmaif_net_open(struct net_device *dev)
{
	struct mtk_dpmaif_net_link *link = wwan_netdev_drvpriv(dev);
	struct mtk_dpmaif_net_state *net = link->net;

	if (!net || net->tearing_down || !net->wwan_registered)
		return -ENODEV;

	netif_carrier_on(dev);
	netif_tx_start_all_queues(dev);
	atomic_inc(&link->usage);
	if (atomic_fetch_inc(&net->napi_usr_refcnt) == 0)
		mtk_dpmaif_net_enable_napi(net);

	return 0;
}

static int mtk_dpmaif_net_close(struct net_device *dev)
{
	struct mtk_dpmaif_net_link *link = wwan_netdev_drvpriv(dev);
	struct mtk_dpmaif_net_state *net = link->net;

	if (atomic_add_unless(&link->usage, -1, 0) && net) {
		if (atomic_dec_and_test(&net->napi_usr_refcnt))
			mtk_dpmaif_net_disable_napi(net);
	}

	netif_carrier_off(dev);
	netif_tx_disable(dev);
	return 0;
}

static netdev_tx_t mtk_dpmaif_net_start_xmit(struct sk_buff *skb,
					     struct net_device *dev)
{
	struct mtk_dpmaif_net_link *link = wwan_netdev_drvpriv(dev);
	struct mtk_dpmaif_net_state *net = link->net;
	struct mtk_dpmaif_net_txq_state *txq;
	unsigned long flags;
	u32 skb_len;
	u64 done_seq;
	u8 ip_nibble;
	u8 txq_idx = 0U;
	int ret;

	if (!skb)
		return NETDEV_TX_OK;

	if (!net || net->tearing_down || !net->wwan_registered ||
	    atomic_read(&link->usage) <= 0)
		goto drop_skb;

	skb_len = skb->len;
	if (skb_len == 0U || skb_len > dev->mtu ||
	    skb_headroom(skb) < dev->needed_headroom)
		goto drop_skb;

	if (!skb->data)
		goto drop_skb;

	ip_nibble = skb->data[0] & MTK_DPMAIF_IP_VER_MASK;
	if (ip_nibble != MTK_DPMAIF_IP_VER_V4 &&
	    ip_nibble != MTK_DPMAIF_IP_VER_V6)
		goto drop_skb;

	if (txq_idx >= net->cfg.txq_num)
		goto drop_skb;

	txq = &net->txq[txq_idx];

	spin_lock_irqsave(&net->lock, flags);
	if (net->tearing_down || !net->wwan_registered) {
		spin_unlock_irqrestore(&net->lock, flags);
		goto drop_skb;
	}
	if (txq->queued_pkts >= txq->max_pkts) {
		txq->stopped = true;
		txq->full_cnt++;
		mtk_dpmaif_net_stop_ndev_queue(dev, txq_idx);
		spin_unlock_irqrestore(&net->lock, flags);
		return NETDEV_TX_BUSY;
	}

	if (!net->cfg.allow_tx || !net->ops || !net->ops->tx_submit) {
		txq->tx_dropped++;
		spin_unlock_irqrestore(&net->lock, flags);
		goto drop_skb;
	}

	txq->queued_pkts++;
	done_seq = txq->done_seq;
	spin_unlock_irqrestore(&net->lock, flags);

	ret = net->ops->tx_submit(net->ops->priv, link->if_id, txq_idx, skb);
	if (ret == 0) {
		spin_lock_irqsave(&net->lock, flags);
		txq->tx_packets++;
		txq->tx_bytes += skb_len;
		spin_unlock_irqrestore(&net->lock, flags);
		dev->stats.tx_packets++;
		dev->stats.tx_bytes += skb_len;
		return NETDEV_TX_OK;
	}

	spin_lock_irqsave(&net->lock, flags);
	if (txq->queued_pkts > 0U)
		txq->queued_pkts--;
	if (ret == -EBUSY) {
		if (txq->done_seq == done_seq) {
			txq->stopped = true;
			txq->full_cnt++;
			mtk_dpmaif_net_stop_ndev_queue(dev, txq_idx);
		}
		spin_unlock_irqrestore(&net->lock, flags);
		return NETDEV_TX_BUSY;
	}
	txq->tx_dropped++;
	spin_unlock_irqrestore(&net->lock, flags);

drop_skb:
	dev_kfree_skb_any(skb);
	dev->stats.tx_dropped++;
	return NETDEV_TX_OK;
}

static void mtk_dpmaif_net_tx_timeout(struct net_device *dev,
				      unsigned int txqueue)
{
	struct mtk_dpmaif_net_link *link = wwan_netdev_drvpriv(dev);
	struct mtk_dpmaif_net_state *net = link->net;

	(void)txqueue;
	dev->stats.tx_errors++;

	if (net && !net->tearing_down && atomic_read(&link->usage) > 0)
		netif_tx_wake_all_queues(dev);
}

static const struct net_device_ops mtk_dpmaif_netdev_ops = {
	.ndo_open	= mtk_dpmaif_net_open,
	.ndo_stop	= mtk_dpmaif_net_close,
	.ndo_start_xmit	= mtk_dpmaif_net_start_xmit,
	.ndo_tx_timeout	= mtk_dpmaif_net_tx_timeout,
};

/*
 * Configures ARPHRD_NONE raw-IP WWAN netdev defaults (t7xx_netdev.c:222-254).
 */
static void mtk_dpmaif_net_wwan_setup(struct net_device *dev)
{
	BUILD_BUG_ON(MTK_DPMAIF_NET_MAX_MTU > MTK_DPMAIF_HW_MTU_SIZE);

	dev->needed_headroom += MTK_DPMAIF_NET_HEADROOM;
	dev->mtu = MTK_DPMAIF_NET_DEFAULT_MTU;
	dev->min_mtu = MTK_DPMAIF_NET_MIN_MTU;
	dev->max_mtu = MTK_DPMAIF_NET_MAX_MTU;

	dev->tx_queue_len = DEFAULT_TX_QUEUE_LEN;
	dev->watchdog_timeo = MTK_DPMAIF_NET_WDT_TO_SECS * HZ;
	dev->flags = IFF_POINTOPOINT | IFF_NOARP;

	dev->features = NETIF_F_VLAN_CHALLENGED | NETIF_F_SG |
			NETIF_F_HW_CSUM | NETIF_F_RXCSUM | NETIF_F_GRO;
	dev->hw_features |= NETIF_F_SG | NETIF_F_HW_CSUM |
			    NETIF_F_RXCSUM | NETIF_F_GRO;
	dev->needs_free_netdev = true;
	dev->type = ARPHRD_NONE;
	dev->netdev_ops = &mtk_dpmaif_netdev_ops;
}

static int mtk_dpmaif_net_wwan_newlink(void *ctxt, struct net_device *dev,
				       u32 if_id,
				       struct netlink_ext_ack *extack)
{
	struct mtk_dpmaif_net_state *net = ctxt;
	struct mtk_dpmaif_net_link *link;
	unsigned long flags;
	int ret;

	(void)extack;

	if (!net || !dev || net->tearing_down ||
	    if_id >= net->cfg.max_links ||
	    if_id == MTK_DPMAIF_CCMNI_REPLICA_IDX)
		return -EINVAL;

	link = wwan_netdev_drvpriv(dev);
	if (!link)
		return -EINVAL;

	spin_lock_irqsave(&net->lock, flags);
	if (net->links[if_id]) {
		spin_unlock_irqrestore(&net->lock, flags);
		return -EEXIST;
	}

	link->if_id = (u8)if_id;
	link->net = net;
	link->dev = dev;
	atomic_set(&link->usage, 0);
	net->links[if_id] = link;
	net->active_links++;
	spin_unlock_irqrestore(&net->lock, flags);

	dev->mtu = net->cfg.default_mtu;
	dev->max_mtu = net->cfg.max_mtu;
	dev->needed_headroom = net->cfg.needed_headroom;

	ret = register_netdevice(dev);
	if (ret) {
		spin_lock_irqsave(&net->lock, flags);
		if (net->links[if_id] == link) {
			net->links[if_id] = NULL;
			if (net->active_links > 0U)
				net->active_links--;
		}
		spin_unlock_irqrestore(&net->lock, flags);
		return ret;
	}

	netif_device_attach(dev);
	return 0;
}

static void mtk_dpmaif_net_wwan_dellink(void *ctxt, struct net_device *dev,
					struct list_head *head)
{
	struct mtk_dpmaif_net_state *net = ctxt;
	struct mtk_dpmaif_net_link *link;
	unsigned long flags;
	u8 if_id;

	if (!net || !dev)
		return;

	link = wwan_netdev_drvpriv(dev);
	if (!link)
		return;

	if_id = link->if_id;
	if (if_id >= MTK_DPMAIF_CCMNI_MAX)
		return;

	spin_lock_irqsave(&net->lock, flags);
	if (net->links[if_id] != link) {
		spin_unlock_irqrestore(&net->lock, flags);
		return;
	}

	net->links[if_id] = NULL;
	if (net->active_links > 0U)
		net->active_links--;
	spin_unlock_irqrestore(&net->lock, flags);

	unregister_netdevice_queue(dev, head);
}

static const struct wwan_ops mtk_dpmaif_wwan_ops = {
	.priv_size	= sizeof(struct mtk_dpmaif_net_link),
	.setup		= mtk_dpmaif_net_wwan_setup,
	.newlink	= mtk_dpmaif_net_wwan_newlink,
	.dellink	= mtk_dpmaif_net_wwan_dellink,
};

static int mtk_dpmaif_net_napi_poll(struct napi_struct *napi, int budget)
{
	struct mtk_dpmaif_net_rxq_state *rxq =
		container_of(napi, struct mtk_dpmaif_net_rxq_state, napi);
	struct mtk_dpmaif_net_state *net = rxq->net;
	int eff_budget, work_done = 0, rx_err = 0;
	bool started, more = false;
	unsigned long flags;

	if (!net) {
		if (budget > 0)
			napi_complete_done(napi, 0);
		return 0;
	}

	if (budget <= 0)
		return 0;

	eff_budget = budget;
	if ((u32)eff_budget > net->cfg.napi_budget)
		eff_budget = (int)net->cfg.napi_budget;

	spin_lock_irqsave(&net->lock, flags);
	rxq->poll_calls++;
	started = rxq->que_started && !net->tearing_down;
	spin_unlock_irqrestore(&net->lock, flags);

	if (!started) {
		napi_complete_done(napi, 0);
		return 0;
	}

	if (net->ops && net->ops->rx_poll) {
		int rc = net->ops->rx_poll(net->ops->priv, rxq->index,
					   eff_budget, &more);

		if (rc > 0)
			work_done = (rc > eff_budget) ? eff_budget : rc;
		else if (rc < 0)
			rx_err = rc;
	}

	if (work_done > 0) {
		spin_lock_irqsave(&net->lock, flags);
		rxq->rx_packets += (u32)work_done;
		spin_unlock_irqrestore(&net->lock, flags);
	}

	if (!more && work_done < eff_budget) {
		napi_complete_done(napi, work_done);
		/*
		 * Leave DL RX IRQ masked on permanent pit_seq mismatch (-EIO)
		 * so level-triggered HW cannot re-enter an IRQ/NAPI spin.
		 */
		if (rx_err != -EIO && net->ops && net->ops->rx_unmask)
			net->ops->rx_unmask(net->ops->priv, rxq->index);
		return work_done;
	}

	/*
	 * When more work remains (e.g. bounded transient pit_seq retry with
	 * work_done < budget), return budget so net_rx_action() reschedules
	 * NAPI instead of leaving NAPI_STATE_SCHED wedged (t7xx_hif_dpmaif_rx.c:878).
	 */
	if (more && work_done < eff_budget)
		return budget;

	return work_done;
}

int mtk_dpmaif_net_register(struct mtk_dpmaif_net_state *net,
			    struct device *parent_dev,
			    struct mtk_dpmaif_plat_state *plat,
			    bool allow_md1_release_guard,
			    bool allow_dpmaif_probe_guard,
			    const struct mtk_dpmaif_net_cfg *cfg,
			    const struct mtk_dpmaif_net_ops *ops)
{
	u32 i;
	int ret;

	/* Never register WWAN netdevs unless both runtime guards are opted in. */
	if (!allow_md1_release_guard || !allow_dpmaif_probe_guard)
		return -EPERM;

	if (!net || !parent_dev || !plat || !cfg)
		return -EINVAL;

	if (!plat->hw_initialized)
		return -ENODEV;

	ret = mtk_dpmaif_net_validate_cfg(cfg, &plat->cfg);
	if (ret)
		return ret;

	memset(net, 0, sizeof(*net));
	net->cfg = *cfg;
	if (ops) {
		net->ops_copy = *ops;
		net->ops = &net->ops_copy;
	}
	net->parent_dev = parent_dev;
	net->plat = plat;
	spin_lock_init(&net->lock);
	atomic_set(&net->napi_usr_refcnt, 0);

	for (i = 0U; i < net->cfg.txq_num; i++)
		net->txq[i].max_pkts = net->cfg.txq_depth;

	/* Dummy netdev hosts the shared Gen97 RXQ NAPI context (t7xx_netdev.c:263). */
	net->dummy_dev = alloc_netdev_dummy(0);
	if (!net->dummy_dev) {
		ret = -ENOMEM;
		goto err_unwind;
	}

	for (i = 0U; i < net->cfg.rxq_num; i++) {
		struct mtk_dpmaif_net_rxq_state *rxq = &net->rxq[i];

		rxq->net = net;
		rxq->index = i;
		netif_napi_add_weight(net->dummy_dev, &rxq->napi,
				      mtk_dpmaif_net_napi_poll,
				      (int)net->cfg.napi_budget);
		rxq->napi_added = true;
	}

	ret = wwan_register_ops(parent_dev, &mtk_dpmaif_wwan_ops, net,
				net->cfg.def_link_id);
	if (ret < 0)
		goto err_unwind;

	net->wwan_registered = true;
	net->initialized = true;
	return 0;

err_unwind:
	mtk_dpmaif_net_teardown(net);
	return ret;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_net_register);

void mtk_dpmaif_net_teardown(struct mtk_dpmaif_net_state *net)
{
	unsigned long flags;
	u32 i;

	if (!net)
		return;

	spin_lock_irqsave(&net->lock, flags);
	net->tearing_down = true;
	net->initialized = false;
	for (i = 0U; i < MTK_DPMAIF_V3_RXQ_NUM; i++)
		net->rxq[i].que_started = false;
	spin_unlock_irqrestore(&net->lock, flags);

	if (net->wwan_registered && net->parent_dev) {
		wwan_unregister_ops(net->parent_dev);
		net->wwan_registered = false;
	}

	mtk_dpmaif_net_disable_napi(net);
	atomic_set(&net->napi_usr_refcnt, 0);

	for (i = 0U; i < MTK_DPMAIF_V3_RXQ_NUM; i++) {
		if (net->rxq[i].napi_added) {
			netif_napi_del(&net->rxq[i].napi);
			net->rxq[i].napi_added = false;
		}
		net->rxq[i].net = NULL;
	}

	if (net->dummy_dev) {
		free_netdev(net->dummy_dev);
		net->dummy_dev = NULL;
	}

	net->active_links = 0U;
	net->initialized = false;
	net->parent_dev = NULL;
	net->plat = NULL;
	net->ops = NULL;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_net_teardown);

int mtk_dpmaif_net_schedule_rx(struct mtk_dpmaif_net_state *net, u32 rxq_idx)
{
	struct mtk_dpmaif_net_rxq_state *rxq;
	unsigned long flags;

	if (!net || !net->initialized || rxq_idx >= net->cfg.rxq_num)
		return -EINVAL;

	rxq = &net->rxq[rxq_idx];

	spin_lock_irqsave(&net->lock, flags);
	if (!net->initialized || net->tearing_down || !rxq->napi_added ||
	    !rxq->napi_enabled || !rxq->que_started) {
		spin_unlock_irqrestore(&net->lock, flags);
		return 0;
	}
	rxq->schedule_calls++;
	napi_schedule(&rxq->napi);
	spin_unlock_irqrestore(&net->lock, flags);
	return 0;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_net_schedule_rx);

int mtk_dpmaif_net_rx_deliver(struct mtk_dpmaif_net_state *net, u32 rxq_idx,
			      u8 if_id, struct sk_buff *skb, u8 ip_ver,
			      bool csum_unnecessary)
{
	struct mtk_dpmaif_net_rxq_state *rxq;
	struct mtk_dpmaif_net_link *link;
	struct net_device *dev = NULL;
	unsigned long flags;
	u32 skb_len;
	int err = 0;

	if (!skb)
		return -EINVAL;

	if (!net || !net->initialized || rxq_idx >= net->cfg.rxq_num) {
		dev_kfree_skb_any(skb);
		return -EINVAL;
	}

	rxq = &net->rxq[rxq_idx];

	if (if_id >= net->cfg.max_links ||
	    if_id == MTK_DPMAIF_CCMNI_REPLICA_IDX) {
		err = -EINVAL;
		goto drop_skb;
	}

	if (ip_ver != MTK_DPMAIF_PIT_IP4 && ip_ver != MTK_DPMAIF_PIT_IP6) {
		err = -EPROTONOSUPPORT;
		goto drop_skb;
	}

	spin_lock_irqsave(&net->lock, flags);
	if (net->tearing_down || !net->wwan_registered || !rxq->que_started) {
		spin_unlock_irqrestore(&net->lock, flags);
		err = -ENODEV;
		goto drop_skb;
	}

	link = net->links[if_id];
	if (!link || !link->dev || atomic_read(&link->usage) <= 0 ||
	    !netif_running(link->dev)) {
		if (link && link->dev)
			dev = link->dev;
		spin_unlock_irqrestore(&net->lock, flags);
		err = -ENODEV;
		goto drop_skb;
	}
	dev = link->dev;
	spin_unlock_irqrestore(&net->lock, flags);

	skb_len = skb->len;
	if (skb_len == 0U || skb_len > dev->mtu || !skb->data) {
		err = -EMSGSIZE;
		goto drop_skb;
	}

	skb->dev = dev;
	skb->protocol = (ip_ver == MTK_DPMAIF_PIT_IP6) ? htons(ETH_P_IPV6) :
							 htons(ETH_P_IP);
	skb->ip_summed = csum_unnecessary ? CHECKSUM_UNNECESSARY :
					    CHECKSUM_NONE;

	dev->stats.rx_packets++;
	dev->stats.rx_bytes += skb_len;
	napi_gro_receive(&rxq->napi, skb);
	return 0;

drop_skb:
	spin_lock_irqsave(&net->lock, flags);
	rxq->rx_dropped++;
	spin_unlock_irqrestore(&net->lock, flags);
	if (dev)
		dev->stats.rx_dropped++;
	dev_kfree_skb_any(skb);
	return err;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_net_rx_deliver);

static void mtk_dpmaif_net_wake_all_links_txq(struct mtk_dpmaif_net_state *net,
					      u8 txq_idx)
{
	u32 i;

	for (i = 0U; i < net->cfg.max_links; i++) {
		struct mtk_dpmaif_net_link *link = net->links[i];

		if (!link || !link->dev || atomic_read(&link->usage) <= 0)
			continue;

		mtk_dpmaif_net_wake_ndev_queue(link->dev, txq_idx);
	}
}

int mtk_dpmaif_net_tx_done_notify(struct mtk_dpmaif_net_state *net,
				  u8 txq_idx, u32 released_pkts)
{
	struct mtk_dpmaif_net_txq_state *txq;
	unsigned long flags;

	if (!net || !net->initialized || txq_idx >= net->cfg.txq_num)
		return -EINVAL;

	txq = &net->txq[txq_idx];

	spin_lock_irqsave(&net->lock, flags);
	if (released_pkts > 0U)
		txq->done_seq++;
	if (released_pkts >= txq->queued_pkts)
		txq->queued_pkts = 0U;
	else
		txq->queued_pkts -= released_pkts;

	if (txq->stopped && txq->queued_pkts < txq->max_pkts &&
	    !net->tearing_down) {
		txq->stopped = false;
		txq->wake_cnt++;
		mtk_dpmaif_net_wake_all_links_txq(net, txq_idx);
	}
	spin_unlock_irqrestore(&net->lock, flags);

	return 0;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_net_tx_done_notify);

int mtk_dpmaif_net_tx_full_notify(struct mtk_dpmaif_net_state *net, u8 txq_idx)
{
	struct mtk_dpmaif_net_txq_state *txq;
	unsigned long flags;
	u32 i;

	if (!net || !net->initialized || txq_idx >= net->cfg.txq_num)
		return -EINVAL;

	txq = &net->txq[txq_idx];

	spin_lock_irqsave(&net->lock, flags);
	txq->stopped = true;
	txq->full_cnt++;

	for (i = 0U; i < net->cfg.max_links; i++) {
		struct mtk_dpmaif_net_link *link = net->links[i];

		if (!link || !link->dev || atomic_read(&link->usage) <= 0)
			continue;

		mtk_dpmaif_net_stop_ndev_queue(link->dev, txq_idx);
	}
	spin_unlock_irqrestore(&net->lock, flags);

	return 0;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_net_tx_full_notify);

MODULE_AUTHOR("Omnipha");
MODULE_DESCRIPTION("MediaTek MT6855 Gen97 DPMAIF v3 WWAN netdev and NAPI skeleton");
MODULE_LICENSE("GPL");
