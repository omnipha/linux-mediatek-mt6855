#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Synthetic host tests for MT6855 Gen97 DPMAIF v3 WWAN netdev & NAPI skeleton (#97).

Compiles drivers/soc/mediatek/mtk-dpmaif-desc.c, mtk-dpmaif-plat.c, and
mtk-dpmaif-net.c directly with -Wall -Wextra -Werror against minimal <linux/*.h>
shims and a synthetic WWAN/netdev/NAPI C simulator in a temporary directory.
Zero hardware access, zero live modem probe, zero packet transmission.
"""

from __future__ import annotations

from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True

TESTS_DIR = Path(__file__).resolve().parent
REPO_ROOT = TESTS_DIR.parent.parent.parent
DESC_C = REPO_ROOT / "drivers/soc/mediatek/mtk-dpmaif-desc.c"
PLAT_C = REPO_ROOT / "drivers/soc/mediatek/mtk-dpmaif-plat.c"
NET_C = REPO_ROOT / "drivers/soc/mediatek/mtk-dpmaif-net.c"
NET_H = REPO_ROOT / "drivers/soc/mediatek/mtk-dpmaif-net.h"
MD1_BOOT_C = REPO_ROOT / "drivers/soc/mediatek/mtk-md1-boot.c"
KCONFIG = REPO_ROOT / "drivers/soc/mediatek/Kconfig"
MAKEFILE = REPO_ROOT / "drivers/soc/mediatek/Makefile"
DEFCONFIG = REPO_ROOT / "arch/arm64/configs/omnipha_mt6855_defconfig"


def _find_compiler() -> str | None:
    for cc in ("clang", "gcc"):
        path = shutil.which(cc)
        if path:
            return path
    return None


def _write_shims(inc_dir: Path) -> None:
    linux_dir = inc_dir / "linux"
    net_dir = inc_dir / "net"
    linux_dir.mkdir(parents=True, exist_ok=True)
    net_dir.mkdir(parents=True, exist_ok=True)

    (linux_dir / "jiffies.h").write_text(
        "#ifndef _SHIM_LINUX_JIFFIES_H\n#define _SHIM_LINUX_JIFFIES_H\n"
        "#ifndef HZ\n#define HZ 250U\n#endif\n#endif\n"
    )
    (net_dir / "pkt_sched.h").write_text(
        "#ifndef _SHIM_NET_PKT_SCHED_H\n#define _SHIM_NET_PKT_SCHED_H\n"
        "#define DEFAULT_TX_QUEUE_LEN 1000U\n#endif\n"
    )

    (linux_dir / "types.h").write_text(
        """#ifndef _SHIM_LINUX_TYPES_H
#define _SHIM_LINUX_TYPES_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef uint32_t __le32;
#ifndef U32_MAX
#define U32_MAX ((u32)~0U)
#endif
#ifndef container_of
#define container_of(ptr, type, member) \
	((type *)((char *)(ptr) - offsetof(type, member)))
#endif
#ifndef BUILD_BUG_ON
#define BUILD_BUG_ON(cond) ((void)sizeof(char[1 - 2 * !!(cond)]))
#endif
#endif
"""
    )
    (linux_dir / "errno.h").write_text(
        """#ifndef _SHIM_LINUX_ERRNO_H
#define _SHIM_LINUX_ERRNO_H
#define EPERM 1
#define EIO 5
#define EAGAIN 11
#define ENOMEM 12
#define EFAULT 14
#define EBUSY 16
#define EEXIST 17
#define ENODEV 19
#define EINVAL 22
#define ENOSPC 28
#define ERANGE 34
#define EPROTO 71
#define EOVERFLOW 75
#define EMSGSIZE 90
#define EPROTONOSUPPORT 93
#define EOPNOTSUPP 95
#define ETIMEDOUT 110
#define EPROBE_DEFER 517
#endif
"""
    )
    (linux_dir / "string.h").write_text("#include <string.h>\n")
    (linux_dir / "export.h").write_text("#define EXPORT_SYMBOL_GPL(sym)\n")
    (linux_dir / "module.h").write_text(
        """#ifndef _SHIM_LINUX_MODULE_H
#define _SHIM_LINUX_MODULE_H
#define MODULE_AUTHOR(x)
#define MODULE_DESCRIPTION(x)
#define MODULE_LICENSE(x)
#endif
"""
    )
    (linux_dir / "unaligned.h").write_text(
        """#ifndef _SHIM_LINUX_UNALIGNED_H
#define _SHIM_LINUX_UNALIGNED_H
#include <stdint.h>
#include <string.h>
static inline uint32_t get_unaligned_le32(const void *p)
{
	uint32_t v;
	memcpy(&v, p, sizeof(v));
	return v;
}
static inline void put_unaligned_le32(uint32_t val, void *p)
{
	memcpy(p, &val, sizeof(val));
}
#endif
"""
    )
    (linux_dir / "atomic.h").write_text(
        """#ifndef _SHIM_LINUX_ATOMIC_H
#define _SHIM_LINUX_ATOMIC_H
typedef struct {
	int counter;
} atomic_t;
static inline void atomic_set(atomic_t *v, int i) { v->counter = i; }
static inline int atomic_read(const atomic_t *v) { return v->counter; }
static inline void atomic_inc(atomic_t *v) { v->counter++; }
static inline int atomic_fetch_inc(atomic_t *v) { return v->counter++; }
static inline int atomic_dec_and_test(atomic_t *v) { return --v->counter == 0; }
static inline int atomic_add_unless(atomic_t *v, int a, int u)
{
	if (v->counter == u)
		return 0;
	v->counter += a;
	return 1;
}
#endif
"""
    )
    (linux_dir / "spinlock.h").write_text(
        """#ifndef _SHIM_LINUX_SPINLOCK_H
#define _SHIM_LINUX_SPINLOCK_H
typedef struct {
	int locked;
} spinlock_t;
static inline void spin_lock_init(spinlock_t *lock) { lock->locked = 0; }
static inline void _shim_spin_lock(spinlock_t *lock, unsigned long *flags)
{
	(void)lock;
	*flags = 0UL;
}
static inline void _shim_spin_unlock(spinlock_t *lock, unsigned long flags)
{
	(void)lock;
	(void)flags;
}
#define spin_lock_irqsave(lock, flags) _shim_spin_lock(lock, &(flags))
#define spin_unlock_irqrestore(lock, flags) _shim_spin_unlock(lock, flags)
#endif
"""
    )
    (linux_dir / "if_arp.h").write_text(
        "#ifndef _SHIM_LINUX_IF_ARP_H\n#define _SHIM_LINUX_IF_ARP_H\n"
        "#define ARPHRD_NONE 0xFFFE\n#endif\n"
    )
    (linux_dir / "if_ether.h").write_text(
        "#ifndef _SHIM_LINUX_IF_ETHER_H\n#define _SHIM_LINUX_IF_ETHER_H\n"
        "#define ETH_DATA_LEN 1500\n#define ETH_P_IP 0x0800\n#define ETH_P_IPV6 0x86DD\n"
        "#endif\n"
    )
    (linux_dir / "netdev_features.h").write_text(
        """#ifndef _SHIM_LINUX_NETDEV_FEATURES_H
#define _SHIM_LINUX_NETDEV_FEATURES_H
#include <linux/types.h>
typedef u64 netdev_features_t;
#define NETIF_F_SG (1ULL << 0)
#define NETIF_F_HW_CSUM (1ULL << 3)
#define NETIF_F_VLAN_CHALLENGED (1ULL << 10)
#define NETIF_F_RXCSUM (1ULL << 14)
#define NETIF_F_GRO (1ULL << 15)
#endif
"""
    )
    (linux_dir / "skbuff.h").write_text(
        """#ifndef _SHIM_LINUX_SKBUFF_H
#define _SHIM_LINUX_SKBUFF_H
#include <linux/types.h>
#define CHECKSUM_NONE 0
#define CHECKSUM_UNNECESSARY 1
struct net_device;
struct sk_buff {
	u32 len;
	u8 *data;
	unsigned int headroom;
	struct net_device *dev;
	u16 protocol;
	u8 ip_summed;
	bool freed;
};
static inline unsigned int skb_headroom(const struct sk_buff *skb)
{
	return skb ? skb->headroom : 0U;
}
void dev_kfree_skb_any(struct sk_buff *skb);
#endif
"""
    )
    (linux_dir / "netdevice.h").write_text(
        """#ifndef _SHIM_LINUX_NETDEVICE_H
#define _SHIM_LINUX_NETDEVICE_H
#include <linux/types.h>
#include <linux/netdev_features.h>

#define IFF_POINTOPOINT (1U << 4)
#define IFF_NOARP (1U << 7)
#define DEFAULT_TX_QUEUE_LEN 1000U
#define HZ 250U

enum netdev_tx {
	NETDEV_TX_OK = 0x00,
	NETDEV_TX_BUSY = 0x10,
};
typedef enum netdev_tx netdev_tx_t;

struct list_head {
	struct list_head *next, *prev;
};

struct netlink_ext_ack;
struct device {
	const char *name;
};
struct sk_buff;
struct net_device;

struct napi_struct {
	int (*poll)(struct napi_struct *, int);
	int weight;
	struct net_device *dev;
	bool added;
	bool enabled;
	bool scheduled;
	u32 complete_calls;
};

struct netdev_queue {
	bool stopped;
};

struct net_device_stats {
	u64 tx_packets;
	u64 tx_bytes;
	u64 tx_dropped;
	u64 tx_errors;
	u64 rx_packets;
	u64 rx_bytes;
	u64 rx_dropped;
};

struct net_device_ops {
	int (*ndo_open)(struct net_device *dev);
	int (*ndo_stop)(struct net_device *dev);
	netdev_tx_t (*ndo_start_xmit)(struct sk_buff *skb, struct net_device *dev);
	void (*ndo_tx_timeout)(struct net_device *dev, unsigned int txqueue);
};

#define SIM_MAX_NETDEV_TXQ 4U

struct net_device {
	unsigned int mtu;
	unsigned int min_mtu;
	unsigned int max_mtu;
	unsigned int needed_headroom;
	unsigned int tx_queue_len;
	unsigned long watchdog_timeo;
	unsigned int flags;
	netdev_features_t features;
	netdev_features_t hw_features;
	bool needs_free_netdev;
	unsigned short type;
	const struct net_device_ops *netdev_ops;
	unsigned int real_num_tx_queues;
	struct netdev_queue _tx[SIM_MAX_NETDEV_TXQ];
	struct net_device_stats stats;
	bool running;
	bool carrier;
	bool registered;
	bool attached;
	void *priv;
};

static inline void *netdev_priv(const struct net_device *dev)
{
	return dev->priv;
}

static inline struct netdev_queue *netdev_get_tx_queue(struct net_device *dev,
						       unsigned int index)
{
	return &dev->_tx[index];
}

struct net_device *alloc_netdev_dummy(int sizeof_priv);
void free_netdev(struct net_device *dev);
void netif_napi_add_weight(struct net_device *dev, struct napi_struct *napi,
			   int (*poll)(struct napi_struct *, int), int weight);
void netif_napi_del(struct napi_struct *napi);
void napi_enable(struct napi_struct *n);
void napi_disable(struct napi_struct *n);
void napi_synchronize(const struct napi_struct *n);
void napi_schedule(struct napi_struct *n);
bool napi_complete_done(struct napi_struct *n, int work_done);
int register_netdevice(struct net_device *dev);
void unregister_netdevice_queue(struct net_device *dev, struct list_head *head);
void netif_device_attach(struct net_device *dev);
void netif_carrier_on(struct net_device *dev);
void netif_carrier_off(struct net_device *dev);
void netif_tx_start_all_queues(struct net_device *dev);
void netif_tx_disable(struct net_device *dev);
void netif_tx_wake_all_queues(struct net_device *dev);
void netif_tx_stop_queue(struct netdev_queue *dev_queue);
void netif_tx_wake_queue(struct netdev_queue *dev_queue);
bool netif_tx_queue_stopped(const struct netdev_queue *dev_queue);
bool netif_running(const struct net_device *dev);
void napi_gro_receive(struct napi_struct *napi, struct sk_buff *skb);
static inline u16 htons(u16 v)
{
	return (u16)((v >> 8) | (v << 8));
}
#endif
"""
    )
    (linux_dir / "wwan.h").write_text(
        """#ifndef _SHIM_LINUX_WWAN_H
#define _SHIM_LINUX_WWAN_H
#include <linux/netdevice.h>
#include <linux/types.h>

#define WWAN_NO_DEFAULT_LINK U32_MAX

struct wwan_netdev_priv {
	u32 link_id;
	u8 drv_priv[];
};

static inline void *wwan_netdev_drvpriv(struct net_device *dev)
{
	return ((struct wwan_netdev_priv *)netdev_priv(dev))->drv_priv;
}

struct wwan_ops {
	unsigned int priv_size;
	void (*setup)(struct net_device *dev);
	int (*newlink)(void *ctxt, struct net_device *dev,
		       u32 if_id, struct netlink_ext_ack *extack);
	void (*dellink)(void *ctxt, struct net_device *dev,
			struct list_head *head);
};

int wwan_register_ops(struct device *parent, const struct wwan_ops *ops,
		      void *ctxt, u32 def_link_id);
void wwan_unregister_ops(struct device *parent);
#endif
"""
    )


C_HARNESS = r"""
#include <assert.h>
#include <linux/errno.h>
#include <linux/if_arp.h>
#include <linux/if_ether.h>
#include <linux/netdevice.h>
#include <linux/skbuff.h>
#include <linux/wwan.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mtk-dpmaif-desc.h"
#include "mtk-dpmaif-plat.h"
#include "mtk-dpmaif-net.h"

#define MAX_SIM_LINKS 32

struct sim_env {
	int dummy_alloc_cnt;
	int dummy_free_cnt;
	int napi_add_cnt;
	int napi_del_cnt;
	int napi_enable_cnt;
	int napi_disable_cnt;
	int napi_sync_cnt;
	int napi_sched_cnt;
	int napi_complete_cnt;
	int wwan_reg_cnt;
	int wwan_unreg_cnt;
	int netdev_alloc_cnt;
	int netdev_free_cnt;
	int netdev_reg_cnt;
	int netdev_unreg_cnt;
	int skb_freed_cnt;

	bool fail_dummy_alloc;
	int fail_wwan_reg_rc;
	int fail_register_netdev_rc;

	struct device *wwan_parent;
	const struct wwan_ops *wwan_ops;
	void *wwan_ctxt;
	struct net_device *links[MAX_SIM_LINKS];
	u32 link_count;

	int rx_poll_ret;
	bool rx_poll_more;
	int rx_poll_calls;
	int rx_unmask_calls;
	int gro_rx_calls;
	struct sk_buff *last_gro_skb;
	int tx_submit_ret;
	int tx_submit_calls;
	u8 last_tx_if_id;
	u8 last_tx_qno;
	struct mtk_dpmaif_net_state *race_net;
	bool race_tx_done_on_busy;
};

static struct sim_env g_sim;

static void sim_reset(void)
{
	memset(&g_sim, 0, sizeof(g_sim));
}

static void assert_zero_leaks(void)
{
	assert(g_sim.dummy_alloc_cnt == g_sim.dummy_free_cnt);
	assert(g_sim.napi_add_cnt == g_sim.napi_del_cnt);
	assert(g_sim.napi_enable_cnt == g_sim.napi_disable_cnt);
	assert(g_sim.wwan_reg_cnt == g_sim.wwan_unreg_cnt);
	assert(g_sim.netdev_alloc_cnt == g_sim.netdev_free_cnt);
	assert(g_sim.netdev_reg_cnt == g_sim.netdev_unreg_cnt);
	assert(g_sim.link_count == 0U);
}

void dev_kfree_skb_any(struct sk_buff *skb)
{
	if (skb) {
		assert(!skb->freed);
		skb->freed = true;
		g_sim.skb_freed_cnt++;
	}
}

struct net_device *alloc_netdev_dummy(int sizeof_priv)
{
	struct net_device *dev;

	if (g_sim.fail_dummy_alloc)
		return NULL;

	dev = calloc(1, sizeof(*dev));
	assert(dev != NULL);
	if (sizeof_priv > 0) {
		dev->priv = calloc(1, (size_t)sizeof_priv);
		assert(dev->priv != NULL);
	}
	g_sim.dummy_alloc_cnt++;
	return dev;
}

void free_netdev(struct net_device *dev)
{
	if (!dev)
		return;
	free(dev->priv);
	free(dev);
	g_sim.dummy_free_cnt++;
}

void netif_napi_add_weight(struct net_device *dev, struct napi_struct *napi,
			   int (*poll)(struct napi_struct *, int), int weight)
{
	assert(dev != NULL && napi != NULL && poll != NULL && weight > 0);
	napi->dev = dev;
	napi->poll = poll;
	napi->weight = weight;
	napi->added = true;
	napi->enabled = false;
	napi->scheduled = false;
	g_sim.napi_add_cnt++;
}

void netif_napi_del(struct napi_struct *napi)
{
	assert(napi != NULL && napi->added && !napi->enabled);
	napi->added = false;
	napi->scheduled = false;
	g_sim.napi_del_cnt++;
}

void napi_enable(struct napi_struct *n)
{
	assert(n != NULL && n->added && !n->enabled);
	n->enabled = true;
	g_sim.napi_enable_cnt++;
}

void napi_disable(struct napi_struct *n)
{
	assert(n != NULL && n->added && n->enabled);
	n->enabled = false;
	n->scheduled = false;
	g_sim.napi_disable_cnt++;
}

void napi_synchronize(const struct napi_struct *n)
{
	assert(n != NULL);
	g_sim.napi_sync_cnt++;
}

void napi_schedule(struct napi_struct *n)
{
	assert(n != NULL && n->added && n->enabled);
	n->scheduled = true;
	g_sim.napi_sched_cnt++;
}

bool napi_complete_done(struct napi_struct *n, int work_done)
{
	(void)work_done;
	assert(n != NULL);
	n->scheduled = false;
	n->complete_calls++;
	g_sim.napi_complete_cnt++;
	return true;
}

int register_netdevice(struct net_device *dev)
{
	assert(dev != NULL && !dev->registered);
	if (g_sim.fail_register_netdev_rc)
		return g_sim.fail_register_netdev_rc;
	if (dev->mtu < dev->min_mtu || dev->mtu > dev->max_mtu)
		return -EINVAL;
	dev->registered = true;
	g_sim.netdev_reg_cnt++;
	return 0;
}

void unregister_netdevice_queue(struct net_device *dev, struct list_head *head)
{
	(void)head;
	assert(dev != NULL && dev->registered);
	if (dev->running && dev->netdev_ops && dev->netdev_ops->ndo_stop)
		dev->netdev_ops->ndo_stop(dev);
	dev->registered = false;
	dev->attached = false;
	g_sim.netdev_unreg_cnt++;
}

void netif_device_attach(struct net_device *dev)
{
	assert(dev != NULL && dev->registered);
	dev->attached = true;
}

void netif_carrier_on(struct net_device *dev) { dev->carrier = true; }
void netif_carrier_off(struct net_device *dev) { dev->carrier = false; }

void netif_tx_start_all_queues(struct net_device *dev)
{
	unsigned int i;
	for (i = 0U; i < dev->real_num_tx_queues; i++)
		dev->_tx[i].stopped = false;
	dev->running = true;
}

void netif_tx_disable(struct net_device *dev)
{
	unsigned int i;
	for (i = 0U; i < dev->real_num_tx_queues; i++)
		dev->_tx[i].stopped = true;
	dev->running = false;
}

void netif_tx_wake_all_queues(struct net_device *dev)
{
	unsigned int i;
	for (i = 0U; i < dev->real_num_tx_queues; i++)
		dev->_tx[i].stopped = false;
}

void netif_tx_stop_queue(struct netdev_queue *q) { q->stopped = true; }
void netif_tx_wake_queue(struct netdev_queue *q) { q->stopped = false; }
bool netif_tx_queue_stopped(const struct netdev_queue *q) { return q->stopped; }
bool netif_running(const struct net_device *dev) { return dev->running; }
void napi_gro_receive(struct napi_struct *napi, struct sk_buff *skb)
{
	assert(napi != NULL && skb != NULL);
	g_sim.gro_rx_calls++;
	g_sim.last_gro_skb = skb;
}

static struct net_device *sim_alloc_wwan_ndev(const struct wwan_ops *ops,
					      u32 if_id)
{
	struct net_device *dev;
	struct wwan_netdev_priv *wp;

	dev = calloc(1, sizeof(*dev));
	assert(dev != NULL);
	wp = calloc(1, sizeof(*wp) + ops->priv_size);
	assert(wp != NULL);
	wp->link_id = if_id;
	dev->priv = wp;
	dev->real_num_tx_queues = 1U;
	g_sim.netdev_alloc_cnt++;
	ops->setup(dev);
	return dev;
}

static void sim_free_wwan_ndev(struct net_device *dev)
{
	free(dev->priv);
	free(dev);
	g_sim.netdev_free_cnt++;
}

static int sim_create_link(u32 if_id)
{
	struct net_device *dev;
	int ret;

	assert(g_sim.wwan_ops != NULL);
	dev = sim_alloc_wwan_ndev(g_sim.wwan_ops, if_id);
	ret = g_sim.wwan_ops->newlink(g_sim.wwan_ctxt, dev, if_id, NULL);
	if (ret) {
		sim_free_wwan_ndev(dev);
		return ret;
	}
	assert(g_sim.link_count < MAX_SIM_LINKS);
	g_sim.links[g_sim.link_count++] = dev;
	return 0;
}

static void sim_delete_link(struct net_device *dev)
{
	u32 i;
	struct list_head head = { NULL, NULL };

	assert(g_sim.wwan_ops != NULL && dev != NULL);
	g_sim.wwan_ops->dellink(g_sim.wwan_ctxt, dev, &head);
	for (i = 0U; i < g_sim.link_count; i++) {
		if (g_sim.links[i] == dev) {
			g_sim.links[i] = g_sim.links[g_sim.link_count - 1U];
			g_sim.links[--g_sim.link_count] = NULL;
			break;
		}
	}
	sim_free_wwan_ndev(dev);
}

int wwan_register_ops(struct device *parent, const struct wwan_ops *ops,
		      void *ctxt, u32 def_link_id)
{
	if (g_sim.fail_wwan_reg_rc)
		return g_sim.fail_wwan_reg_rc;

	assert(parent != NULL && ops != NULL && ops->setup != NULL);
	assert(g_sim.wwan_ops == NULL);
	g_sim.wwan_parent = parent;
	g_sim.wwan_ops = ops;
	g_sim.wwan_ctxt = ctxt;
	g_sim.wwan_reg_cnt++;

	if (def_link_id != WWAN_NO_DEFAULT_LINK)
		(void)sim_create_link(def_link_id);

	return 0;
}

void wwan_unregister_ops(struct device *parent)
{
	assert(g_sim.wwan_parent == parent && g_sim.wwan_ops != NULL);
	while (g_sim.link_count > 0U)
		sim_delete_link(g_sim.links[0]);
	g_sim.wwan_ops = NULL;
	g_sim.wwan_ctxt = NULL;
	g_sim.wwan_parent = NULL;
	g_sim.wwan_unreg_cnt++;
}

static int mock_rx_poll(void *priv, u32 rxq_idx, int budget, bool *more)
{
	(void)priv;
	assert(rxq_idx == 0U && budget > 0);
	g_sim.rx_poll_calls++;
	if (more)
		*more = g_sim.rx_poll_more;
	return g_sim.rx_poll_ret;
}

static void mock_rx_unmask(void *priv, u32 rxq_idx)
{
	(void)priv;
	assert(rxq_idx == 0U);
	g_sim.rx_unmask_calls++;
}

static int mock_tx_submit(void *priv, u8 if_id, u8 txq_idx, struct sk_buff *skb)
{
	(void)priv;
	g_sim.tx_submit_calls++;
	g_sim.last_tx_if_id = if_id;
	g_sim.last_tx_qno = txq_idx;
	if (g_sim.tx_submit_ret == -EBUSY && g_sim.race_tx_done_on_busy &&
	    g_sim.race_net) {
		g_sim.race_tx_done_on_busy = false;
		assert(mtk_dpmaif_net_tx_done_notify(g_sim.race_net, txq_idx,
						     1U) == 0);
	}
	if (g_sim.tx_submit_ret == 0)
		dev_kfree_skb_any(skb);
	return g_sim.tx_submit_ret;
}

static void make_ready_plat(struct mtk_dpmaif_plat_state *plat)
{
	memset(plat, 0, sizeof(*plat));
	mtk_dpmaif_plat_cfg_init_defaults(&plat->cfg);
	plat->cfg.md_bank0_base = 0xd0000000ULL;
	plat->hw_initialized = true;
}

static void test_guards_and_cfg_bounds(void)
{
	struct mtk_dpmaif_plat_state plat;
	struct mtk_dpmaif_net_state net;
	struct mtk_dpmaif_net_cfg cfg;
	struct device dev = { "10014000.dpmaif" };

	sim_reset();
	make_ready_plat(&plat);
	mtk_dpmaif_net_cfg_init_defaults(&cfg, &plat.cfg);
	assert(cfg.rxq_num == 1U);
	assert(cfg.txq_num == 4U);
	assert(cfg.max_links == 22U);
	assert(cfg.def_link_id == 0U);
	assert(cfg.napi_budget == 128U);
	assert(cfg.txq_depth == 2047U);
	assert(cfg.default_mtu == 1500U);
	assert(cfg.max_mtu == 3000U);
	assert(cfg.needed_headroom == 16U);
	assert(!cfg.allow_tx);
	assert(mtk_dpmaif_net_validate_cfg(&cfg, &plat.cfg) == 0);

	/* Both guards must be true and DPMAIF probe already succeeded */
	assert(mtk_dpmaif_net_register(&net, &dev, &plat, false, false, &cfg,
				       NULL) == -EPERM);
	assert(mtk_dpmaif_net_register(&net, &dev, &plat, true, false, &cfg,
				       NULL) == -EPERM);
	assert(mtk_dpmaif_net_register(&net, &dev, &plat, false, true, &cfg,
				       NULL) == -EPERM);
	assert_zero_leaks();

	plat.hw_initialized = false;
	assert(mtk_dpmaif_net_register(&net, &dev, &plat, true, true, &cfg,
				       NULL) == -ENODEV);
	assert_zero_leaks();

	plat.hw_initialized = true;
	assert(mtk_dpmaif_net_register(NULL, &dev, &plat, true, true, &cfg,
				       NULL) == -EINVAL);
	assert(mtk_dpmaif_net_register(&net, NULL, &plat, true, true, &cfg,
				       NULL) == -EINVAL);
	assert(mtk_dpmaif_net_register(&net, &dev, NULL, true, true, &cfg,
				       NULL) == -EINVAL);
	assert(mtk_dpmaif_net_register(&net, &dev, &plat, true, true, NULL,
				       NULL) == -EINVAL);

	/* Invalid config bounds */
	cfg.rxq_num = 2U;
	assert(mtk_dpmaif_net_validate_cfg(&cfg, &plat.cfg) == -EINVAL);
	mtk_dpmaif_net_cfg_init_defaults(&cfg, &plat.cfg);

	cfg.txq_num = 5U;
	assert(mtk_dpmaif_net_validate_cfg(&cfg, &plat.cfg) == -EINVAL);
	mtk_dpmaif_net_cfg_init_defaults(&cfg, &plat.cfg);

	cfg.max_links = 23U;
	assert(mtk_dpmaif_net_validate_cfg(&cfg, &plat.cfg) == -EINVAL);
	mtk_dpmaif_net_cfg_init_defaults(&cfg, &plat.cfg);

	cfg.def_link_id = MTK_DPMAIF_CCMNI_REPLICA_IDX;
	assert(mtk_dpmaif_net_validate_cfg(&cfg, &plat.cfg) == -EINVAL);
	cfg.def_link_id = 22U;
	assert(mtk_dpmaif_net_validate_cfg(&cfg, &plat.cfg) == -EINVAL);
	mtk_dpmaif_net_cfg_init_defaults(&cfg, &plat.cfg);

	cfg.napi_budget = 0U;
	assert(mtk_dpmaif_net_validate_cfg(&cfg, &plat.cfg) == -EINVAL);
	cfg.napi_budget = MTK_DPMAIF_NET_MAX_BUDGET + 1U;
	assert(mtk_dpmaif_net_validate_cfg(&cfg, &plat.cfg) == -EINVAL);
	mtk_dpmaif_net_cfg_init_defaults(&cfg, &plat.cfg);

	cfg.txq_depth = 1U;
	assert(mtk_dpmaif_net_validate_cfg(&cfg, &plat.cfg) == -EINVAL);
	cfg.txq_depth = plat.cfg.ul_drb_entry_size; /* must be <= entries - 1 */
	assert(mtk_dpmaif_net_validate_cfg(&cfg, &plat.cfg) == -EINVAL);
	mtk_dpmaif_net_cfg_init_defaults(&cfg, &plat.cfg);

	cfg.max_mtu = MTK_DPMAIF_NET_MAX_MTU + 1U;
	assert(mtk_dpmaif_net_validate_cfg(&cfg, &plat.cfg) == -EINVAL);
	cfg.max_mtu = 1400U; /* < default_mtu */
	assert(mtk_dpmaif_net_validate_cfg(&cfg, &plat.cfg) == -EINVAL);
	mtk_dpmaif_net_cfg_init_defaults(&cfg, &plat.cfg);

	cfg.needed_headroom = 2U;
	assert(mtk_dpmaif_net_validate_cfg(&cfg, &plat.cfg) == -EINVAL);
	assert_zero_leaks();
}

static void test_registration_multilink_and_napi_refcnt(void)
{
	struct mtk_dpmaif_plat_state plat;
	struct mtk_dpmaif_net_state net;
	struct mtk_dpmaif_net_cfg cfg;
	struct device dev = { "10014000.dpmaif" };
	struct net_device *wwan0, *wwan1, *wwan_lan;

	sim_reset();
	make_ready_plat(&plat);
	mtk_dpmaif_net_cfg_init_defaults(&cfg, &plat.cfg);

	assert(mtk_dpmaif_net_register(&net, &dev, &plat, true, true, &cfg,
				       NULL) == 0);
	assert(net.initialized && net.wwan_registered);
	assert(net.active_links == 1U);
	assert(g_sim.link_count == 1U);
	wwan0 = g_sim.links[0];
	assert(wwan0->registered && wwan0->attached);
	assert(wwan0->type == ARPHRD_NONE);
	assert(wwan0->flags == (IFF_POINTOPOINT | IFF_NOARP));
	assert(wwan0->mtu == 1500U && wwan0->max_mtu == 3000U);
	assert(wwan0->needed_headroom == 16U);
	assert((wwan0->features & (NETIF_F_SG | NETIF_F_HW_CSUM |
				   NETIF_F_RXCSUM | NETIF_F_GRO |
				   NETIF_F_VLAN_CHALLENGED)) ==
	       (NETIF_F_SG | NETIF_F_HW_CSUM | NETIF_F_RXCSUM |
		NETIF_F_GRO | NETIF_F_VLAN_CHALLENGED));

	/* Invalid newlink indices: replica slot 8, out-of-range 22, duplicate 0 */
	assert(sim_create_link(MTK_DPMAIF_CCMNI_REPLICA_IDX) == -EINVAL);
	assert(sim_create_link(MTK_DPMAIF_CCMNI_MAX) == -EINVAL);
	assert(sim_create_link(0U) == -EEXIST);
	assert(net.active_links == 1U);

	/* Valid secondary link 1 and ccmni-lan (21) */
	assert(sim_create_link(1U) == 0);
	assert(sim_create_link(MTK_DPMAIF_CCMNI_LAN_IDX) == 0);
	assert(net.active_links == 3U);
	wwan1 = g_sim.links[1];
	wwan_lan = g_sim.links[2];

	/* NAPI refcounting across open/close of multiple links */
	assert(wwan0->netdev_ops->ndo_open(wwan0) == 0);
	assert(wwan0->running && wwan0->carrier);
	assert(atomic_read(&net.napi_usr_refcnt) == 1);
	assert(g_sim.napi_enable_cnt == 1);
	assert(net.rxq[0].napi_enabled && net.rxq[0].que_started);

	assert(wwan1->netdev_ops->ndo_open(wwan1) == 0);
	assert(atomic_read(&net.napi_usr_refcnt) == 2);
	assert(g_sim.napi_enable_cnt == 1);

	assert(wwan0->netdev_ops->ndo_stop(wwan0) == 0);
	assert(!wwan0->running && !wwan0->carrier);
	assert(atomic_read(&net.napi_usr_refcnt) == 1);
	assert(g_sim.napi_disable_cnt == 0);

	/* Extra close on already-closed link must not underflow */
	assert(wwan0->netdev_ops->ndo_stop(wwan0) == 0);
	assert(atomic_read(&net.napi_usr_refcnt) == 1);

	assert(wwan1->netdev_ops->ndo_stop(wwan1) == 0);
	assert(atomic_read(&net.napi_usr_refcnt) == 0);
	assert(g_sim.napi_disable_cnt == 1);
	assert(g_sim.napi_sync_cnt == 1);
	assert(!net.rxq[0].napi_enabled && !net.rxq[0].que_started);

	/* Individual dellink of wwan_lan, then teardown with open wwan1 */
	sim_delete_link(wwan_lan);
	assert(net.active_links == 2U);
	assert(wwan1->netdev_ops->ndo_open(wwan1) == 0);
	assert(atomic_read(&net.napi_usr_refcnt) == 1);

	mtk_dpmaif_net_teardown(&net);
	assert(!net.initialized && !net.wwan_registered);
	assert(atomic_read(&net.napi_usr_refcnt) == 0);
	assert_zero_leaks();

	/* Idempotent second teardown */
	mtk_dpmaif_net_teardown(&net);
	assert_zero_leaks();
}

static void test_schedule_napi_on_open(void)
{
	struct mtk_dpmaif_plat_state plat;
	struct mtk_dpmaif_net_state net;
	struct mtk_dpmaif_net_cfg cfg;
	struct device dev = { "10014000.dpmaif" };
	struct net_device *wwan0;

	sim_reset();
	make_ready_plat(&plat);
	mtk_dpmaif_net_cfg_init_defaults(&cfg, &plat.cfg);
	cfg.schedule_napi_on_open = true;
	assert(mtk_dpmaif_net_register(&net, &dev, &plat, true, true, &cfg,
				       NULL) == 0);
	wwan0 = g_sim.links[0];
	assert(wwan0->netdev_ops->ndo_open(wwan0) == 0);
	assert(g_sim.napi_sched_cnt == 1 && net.rxq[0].schedule_calls == 1U);
	assert(net.rxq[0].napi.scheduled);
	mtk_dpmaif_net_teardown(&net);
	assert_zero_leaks();
}

static void test_napi_poll_and_queue_bounds(void)
{
	struct mtk_dpmaif_plat_state plat;
	struct mtk_dpmaif_net_state net;
	struct mtk_dpmaif_net_cfg cfg;
	struct mtk_dpmaif_net_ops ops = {
		.rx_poll = mock_rx_poll,
		.rx_unmask = mock_rx_unmask,
		.tx_submit = mock_tx_submit,
	};
	struct device dev = { "10014000.dpmaif" };
	struct net_device *wwan0;
	u8 ip4_pkt[64] = { 0x45 };
	u8 ip6_pkt[64] = { 0x60 };
	u8 bad_pkt[64] = { 0x30 };
	struct sk_buff skb;
	int i;

	/* 1. Skeleton mode (ops == NULL, allow_tx == false): zero TX, zero RX */
	sim_reset();
	make_ready_plat(&plat);
	mtk_dpmaif_net_cfg_init_defaults(&cfg, &plat.cfg);
	assert(mtk_dpmaif_net_register(&net, &dev, &plat, true, true, &cfg,
				       NULL) == 0);
	wwan0 = g_sim.links[0];

	/* Schedule before open: safely ignored */
	assert(mtk_dpmaif_net_schedule_rx(&net, 0U) == 0);
	assert(g_sim.napi_sched_cnt == 0);
	assert(mtk_dpmaif_net_schedule_rx(&net, 1U) == -EINVAL);

	assert(wwan0->netdev_ops->ndo_open(wwan0) == 0);
	assert(mtk_dpmaif_net_schedule_rx(&net, 0U) == 0);
	assert(g_sim.napi_sched_cnt == 1);
	assert(net.rxq[0].napi.poll(&net.rxq[0].napi, 64) == 0);
	assert(g_sim.napi_complete_cnt == 1);

	/* Valid IPv4 packet in skeleton mode is dropped cleanly (never sent) */
	memset(&skb, 0, sizeof(skb));
	skb.len = 64U;
	skb.data = ip4_pkt;
	skb.headroom = 16U;
	assert(wwan0->netdev_ops->ndo_start_xmit(&skb, wwan0) == NETDEV_TX_OK);
	assert(skb.freed);
	assert(wwan0->stats.tx_dropped == 1U);
	assert(wwan0->stats.tx_packets == 0U);
	mtk_dpmaif_net_teardown(&net);
	assert_zero_leaks();

	/* 2. Synthetic TX/RX bounds with mock ops */
	sim_reset();
	make_ready_plat(&plat);
	mtk_dpmaif_net_cfg_init_defaults(&cfg, &plat.cfg);
	cfg.txq_depth = 3U;
	cfg.napi_budget = 16U;
	cfg.allow_tx = true;
	assert(mtk_dpmaif_net_register(&net, &dev, &plat, true, true, &cfg,
				       &ops) == 0);
	wwan0 = g_sim.links[0];
	assert(wwan0->netdev_ops->ndo_open(wwan0) == 0);

	/* Reject bad MTU, zero length, low headroom, non-IPv4/6 */
	memset(&skb, 0, sizeof(skb));
	skb.len = 0U;
	skb.data = ip4_pkt;
	skb.headroom = 16U;
	assert(wwan0->netdev_ops->ndo_start_xmit(&skb, wwan0) == NETDEV_TX_OK);
	assert(skb.freed);

	memset(&skb, 0, sizeof(skb));
	skb.len = 1501U;
	skb.data = ip4_pkt;
	skb.headroom = 16U;
	assert(wwan0->netdev_ops->ndo_start_xmit(&skb, wwan0) == NETDEV_TX_OK);
	assert(skb.freed);

	memset(&skb, 0, sizeof(skb));
	skb.len = 64U;
	skb.data = ip4_pkt;
	skb.headroom = 8U;
	assert(wwan0->netdev_ops->ndo_start_xmit(&skb, wwan0) == NETDEV_TX_OK);
	assert(skb.freed);

	memset(&skb, 0, sizeof(skb));
	skb.len = 64U;
	skb.data = bad_pkt;
	skb.headroom = 16U;
	assert(wwan0->netdev_ops->ndo_start_xmit(&skb, wwan0) == NETDEV_TX_OK);
	assert(skb.freed);
	assert(wwan0->stats.tx_dropped == 4U);

	/* Enqueue up to txq_depth=3, then hit NETDEV_TX_BUSY on 4th */
	for (i = 0; i < 3; i++) {
		memset(&skb, 0, sizeof(skb));
		skb.len = 64U;
		skb.data = (i & 1) ? ip6_pkt : ip4_pkt;
		skb.headroom = 16U;
		assert(wwan0->netdev_ops->ndo_start_xmit(&skb, wwan0) ==
		       NETDEV_TX_OK);
		assert(skb.freed);
	}
	assert(wwan0->stats.tx_packets == 3U);
	assert(wwan0->stats.tx_bytes == 192U);
	assert(net.txq[0].queued_pkts == 3U);

	memset(&skb, 0, sizeof(skb));
	skb.len = 64U;
	skb.data = ip4_pkt;
	skb.headroom = 16U;
	assert(wwan0->netdev_ops->ndo_start_xmit(&skb, wwan0) ==
	       NETDEV_TX_BUSY);
	assert(!skb.freed);
	assert(net.txq[0].stopped && net.txq[0].full_cnt == 1U);
	assert(wwan0->_tx[0].stopped);

	/* TX done notification wakes stopped queue and resets bounds */
	assert(mtk_dpmaif_net_tx_done_notify(&net, 4U, 1U) == -EINVAL);
	assert(mtk_dpmaif_net_tx_done_notify(&net, 0U, 2U) == 0);
	assert(net.txq[0].queued_pkts == 1U);
	assert(!net.txq[0].stopped && net.txq[0].wake_cnt == 1U);
	assert(!wwan0->_tx[0].stopped);

	assert(mtk_dpmaif_net_tx_full_notify(&net, 0U) == 0);
	assert(wwan0->_tx[0].stopped);
	wwan0->netdev_ops->ndo_tx_timeout(wwan0, 0U);
	assert(wwan0->stats.tx_errors == 1U);
	assert(!wwan0->_tx[0].stopped);

	/* NAPI poll: budget clamping & completion vs reschedule */
	g_sim.rx_poll_ret = 5;
	g_sim.rx_poll_more = false;
	assert(net.rxq[0].napi.poll(&net.rxq[0].napi, 100) == 5);
	assert(g_sim.napi_complete_cnt == 1 && g_sim.rx_unmask_calls == 1);
	assert(net.rxq[0].rx_packets == 5U);

	g_sim.rx_poll_ret = 99;
	g_sim.rx_poll_more = true;
	assert(net.rxq[0].napi.poll(&net.rxq[0].napi, 32) == 16);
	assert(g_sim.napi_complete_cnt == 1); /* stayed scheduled */

	/* more=true with work_done < budget returns budget so NAPI reschedules */
	g_sim.rx_poll_ret = 2;
	g_sim.rx_poll_more = true;
	assert(net.rxq[0].napi.poll(&net.rxq[0].napi, 16) == 16);
	assert(g_sim.napi_complete_cnt == 1 && g_sim.rx_unmask_calls == 1);
	assert(net.rxq[0].rx_packets == 23U);

	/* budget == 0 (netpoll) never calls napi_complete_done or rx_unmask */
	assert(net.rxq[0].napi.poll(&net.rxq[0].napi, 0) == 0);
	assert(g_sim.napi_complete_cnt == 1 && g_sim.rx_unmask_calls == 1);

	/* Permanent pit_seq mismatch (-EIO, more=false) completes without unmask */
	g_sim.rx_poll_ret = -EIO;
	g_sim.rx_poll_more = false;
	assert(net.rxq[0].napi.poll(&net.rxq[0].napi, 16) == 0);
	assert(g_sim.napi_complete_cnt == 2 && g_sim.rx_unmask_calls == 1);
	g_sim.rx_poll_ret = 0;

	/* Concurrent tx_done_notify during -EBUSY tx_submit does not wedge queue */
	g_sim.race_net = &net;
	g_sim.race_tx_done_on_busy = true;
	g_sim.tx_submit_ret = -EBUSY;
	memset(&skb, 0, sizeof(skb));
	skb.len = 64U;
	skb.data = ip4_pkt;
	skb.headroom = 16U;
	assert(wwan0->netdev_ops->ndo_start_xmit(&skb, wwan0) ==
	       NETDEV_TX_BUSY);
	assert(!net.txq[0].stopped && !wwan0->_tx[0].stopped);
	g_sim.tx_submit_ret = 0;

	/* Closed/stopped RXQ does not call rx_poll */
	assert(wwan0->netdev_ops->ndo_stop(wwan0) == 0);
	assert(net.rxq[0].napi.poll(&net.rxq[0].napi, 16) == 0);
	assert(g_sim.rx_poll_calls == 4);

	/* RX delivery validation (open vs closed, MTU, proto, checksum) */
	assert(wwan0->netdev_ops->ndo_open(wwan0) == 0);
	memset(&skb, 0, sizeof(skb));
	skb.len = 128U;
	skb.data = ip4_pkt;
	assert(mtk_dpmaif_net_rx_deliver(&net, 0U, 0U, &skb,
					 MTK_DPMAIF_PIT_IP4, true) == 0);
	assert(g_sim.gro_rx_calls == 1);
	assert(skb.dev == wwan0 && skb.ip_summed == CHECKSUM_UNNECESSARY);
	assert(skb.protocol == htons(ETH_P_IP));
	assert(wwan0->stats.rx_packets == 1U && wwan0->stats.rx_bytes == 128U);

	memset(&skb, 0, sizeof(skb));
	skb.len = 1501U; /* > MTU */
	skb.data = ip6_pkt;
	assert(mtk_dpmaif_net_rx_deliver(&net, 0U, 0U, &skb,
					 MTK_DPMAIF_PIT_IP6, false) == -EMSGSIZE);
	assert(skb.freed && wwan0->stats.rx_dropped == 1U);

	memset(&skb, 0, sizeof(skb));
	skb.len = 64U;
	skb.data = ip4_pkt;
	assert(mtk_dpmaif_net_rx_deliver(&net, 0U, 8U, &skb,
					 MTK_DPMAIF_PIT_IP4, true) == -EINVAL);
	assert(skb.freed);

	assert(wwan0->netdev_ops->ndo_stop(wwan0) == 0);
	memset(&skb, 0, sizeof(skb));
	skb.len = 64U;
	skb.data = ip4_pkt;
	assert(mtk_dpmaif_net_rx_deliver(&net, 0U, 0U, &skb,
					 MTK_DPMAIF_PIT_IP4, true) == -ENODEV);
	assert(skb.freed);

	mtk_dpmaif_net_teardown(&net);
	assert_zero_leaks();
}

static void test_error_unwinding_matrix(void)
{
	struct mtk_dpmaif_plat_state plat;
	struct mtk_dpmaif_net_state net;
	struct mtk_dpmaif_net_cfg cfg;
	struct device dev = { "10014000.dpmaif" };

	make_ready_plat(&plat);
	mtk_dpmaif_net_cfg_init_defaults(&cfg, &plat.cfg);

	/* 1. alloc_netdev_dummy fails */
	sim_reset();
	g_sim.fail_dummy_alloc = true;
	assert(mtk_dpmaif_net_register(&net, &dev, &plat, true, true, &cfg,
				       NULL) == -ENOMEM);
	assert(!net.initialized);
	assert_zero_leaks();

	/* 2. wwan_register_ops fails after dummy_dev + NAPI add */
	sim_reset();
	g_sim.fail_wwan_reg_rc = -EBUSY;
	assert(mtk_dpmaif_net_register(&net, &dev, &plat, true, true, &cfg,
				       NULL) == -EBUSY);
	assert(!net.initialized && !net.wwan_registered);
	assert_zero_leaks();

	/* 3. register_netdevice fails inside newlink -> rolls back link slot */
	sim_reset();
	g_sim.fail_register_netdev_rc = -EEXIST;
	assert(mtk_dpmaif_net_register(&net, &dev, &plat, true, true, &cfg,
				       NULL) == 0);
	assert(net.active_links == 0U);
	assert(net.links[0] == NULL);
	mtk_dpmaif_net_teardown(&net);
	assert_zero_leaks();
}

int main(void)
{
	test_guards_and_cfg_bounds();
	test_registration_multilink_and_napi_refcnt();
	test_napi_poll_and_queue_bounds();
	test_schedule_napi_on_open();
	test_error_unwinding_matrix();
	printf("test_mtk_dpmaif_net C harness: ALL OK\n");
	return 0;
}
"""


class TestMtkDpmaifNet(unittest.TestCase):
    def test_host_c_suite_compiles_and_passes(self) -> None:
        cc = _find_compiler()
        self.assertIsNotNone(cc, "clang or gcc required for host tests")

        with tempfile.TemporaryDirectory() as tmp:
            tdir = Path(tmp)
            inc_dir = tdir / "include"
            _write_shims(inc_dir)

            harness_c = tdir / "harness.c"
            harness_c.write_text(C_HARNESS)
            bin_path = tdir / "harness"

            cmd = [
                cc,
                "-Wall",
                "-Wextra",
                "-Werror",
                "-std=gnu11",
                f"-I{inc_dir}",
                f"-I{NET_C.parent}",
                str(DESC_C),
                str(PLAT_C),
                str(NET_C),
                str(harness_c),
                "-o",
                str(bin_path),
            ]
            res = subprocess.run(cmd, capture_output=True, text=True, check=False)
            self.assertEqual(res.returncode, 0, msg=res.stderr)

            run = subprocess.run([str(bin_path)], capture_output=True, text=True, check=False)
            self.assertEqual(run.returncode, 0, msg=run.stdout + run.stderr)
            self.assertIn("ALL OK", run.stdout)

    def test_kconfig_makefile_defconfig_and_guards(self) -> None:
        kconfig_text = KCONFIG.read_text()
        m_net = re.search(
            r"config MTK_DPMAIF_NET\b(?P<body>.*?)(?=\nconfig |\nendmenu|\Z)",
            kconfig_text,
            re.S,
        )
        self.assertIsNotNone(m_net)
        body = m_net.group("body")
        self.assertRegex(body, r"\bdefault\s+n\b")
        self.assertRegex(body, r"\bdepends on\s+MTK_DPMAIF_PLAT && NETDEVICES && WWAN\b")

        m_boot = re.search(
            r"config MTK_MD1_BOOT\b(?P<body>.*?)(?=\nconfig |\nendmenu|\Z)",
            kconfig_text,
            re.S,
        )
        self.assertIsNotNone(m_boot)
        boot_kcfg = m_boot.group("body")
        self.assertRegex(boot_kcfg, r"\bdefault\s+n\b")
        self.assertRegex(boot_kcfg, r"\bselect\s+WWAN\b")
        self.assertRegex(boot_kcfg, r"\bselect\s+MTK_DPMAIF_NET\b")

        makefile_text = MAKEFILE.read_text()
        self.assertIn("obj-$(CONFIG_MTK_DPMAIF_NET) += mtk-dpmaif-net.o", makefile_text)

        defconfig_text = DEFCONFIG.read_text()
        self.assertNotIn("CONFIG_MTK_DPMAIF_NET=y", defconfig_text)
        self.assertNotIn("CONFIG_MTK_DPMAIF_NET=m", defconfig_text)
        self.assertNotIn("CONFIG_MTK_MD1_BOOT=y", defconfig_text)
        self.assertNotIn("CONFIG_MTK_MD1_BOOT=m", defconfig_text)
        self.assertNotIn("CONFIG_WWAN=y", defconfig_text)

        net_src = NET_C.read_text()
        self.assertIn("if (!allow_md1_release_guard || !allow_dpmaif_probe_guard)", net_src)
        self.assertIn("if (!plat->hw_initialized)", net_src)
        for forbidden in (
            r"\bioremap\s*\(",
            r"\bof_iomap\s*\(",
            r"\bwritel\s*\(",
            r"\breadl\s*\(",
            r"\brequest_irq\s*\(",
            r"\barm_smccc_smc\s*\(",
            r"\bdma_alloc_\w*\s*\(",
        ):
            self.assertIsNone(re.search(forbidden, net_src), msg=forbidden)

        boot_src = MD1_BOOT_C.read_text()
        setup_net_body = boot_src.split("mtk_md1_setup_dpmaif_net(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("if (!allow_md1_release || !allow_dpmaif_probe)", setup_net_body)
        self.assertIn("return -EPERM;", setup_net_body)
        self.assertIn("!ctx->dpmaif_active || !ctx->dpmaif.hw_initialized", setup_net_body)
        self.assertIn("!ctx->dpmaif_data_active", setup_net_body)
        self.assertIn("!ctx->dpmaif_data.initialized", setup_net_body)
        self.assertIn("return -ENODEV;", setup_net_body)
        self.assertIn("&net_cfg, &ctx->dpmaif_net_ops", setup_net_body)

        probe_body = boot_src.split("mtk_md1_boot_probe(", 1)[1].split("\n}\n", 1)[0]
        pos_dpmaif = probe_body.find("mtk_md1_setup_dpmaif(ctx)")
        pos_net = probe_body.find("mtk_md1_setup_dpmaif_net(ctx)")
        self.assertGreater(pos_dpmaif, -1)
        self.assertGreater(pos_net, pos_dpmaif)


if __name__ == "__main__":
    unittest.main()
