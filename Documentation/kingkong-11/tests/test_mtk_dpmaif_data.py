#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Synthetic host tests for MT6855 Gen97 DPMAIF v3 bounded RX/TX data path (#97).

Compiles drivers/soc/mediatek/mtk-dpmaif-{desc,plat,net,data}.c directly with
-Wall -Wextra -Werror against minimal <linux/*.h> shims and a synthetic DMA/
MMIO/SKB/WWAN C simulator in a temporary directory. Zero hardware access, zero
live modem probe, zero real packet transmission.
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
DATA_C = REPO_ROOT / "drivers/soc/mediatek/mtk-dpmaif-data.c"
DATA_H = REPO_ROOT / "drivers/soc/mediatek/mtk-dpmaif-data.h"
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
#ifndef ARRAY_SIZE
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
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
#define ENOBUFS 105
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
static inline void atomic_set(atomic_t *v, int i)
{
	__atomic_store_n(&v->counter, i, __ATOMIC_SEQ_CST);
}
static inline int atomic_read(const atomic_t *v)
{
	return __atomic_load_n(&v->counter, __ATOMIC_SEQ_CST);
}
static inline void atomic_inc(atomic_t *v)
{
	__atomic_add_fetch(&v->counter, 1, __ATOMIC_SEQ_CST);
}
static inline int atomic_fetch_inc(atomic_t *v)
{
	return __atomic_fetch_add(&v->counter, 1, __ATOMIC_SEQ_CST);
}
static inline int atomic_dec_and_test(atomic_t *v)
{
	return __atomic_sub_fetch(&v->counter, 1, __ATOMIC_SEQ_CST) == 0;
}
static inline int atomic_add_unless(atomic_t *v, int a, int u)
{
	int cur = __atomic_load_n(&v->counter, __ATOMIC_SEQ_CST);
	while (cur != u) {
		if (__atomic_compare_exchange_n(&v->counter, &cur, cur + a,
						0, __ATOMIC_SEQ_CST,
						__ATOMIC_SEQ_CST))
			return 1;
	}
	return 0;
}
#endif
"""
    )
    (linux_dir / "spinlock.h").write_text(
        """#ifndef _SHIM_LINUX_SPINLOCK_H
#define _SHIM_LINUX_SPINLOCK_H
#ifdef SIM_PTHREAD
#include <pthread.h>
typedef struct {
	pthread_mutex_t m;
} spinlock_t;
static inline void spin_lock_init(spinlock_t *lock)
{
	pthread_mutex_init(&lock->m, NULL);
}
static inline void _shim_spin_lock(spinlock_t *lock, unsigned long *flags)
{
	*flags = 0UL;
	pthread_mutex_lock(&lock->m);
}
static inline void _shim_spin_unlock(spinlock_t *lock, unsigned long flags)
{
	(void)flags;
	pthread_mutex_unlock(&lock->m);
}
#else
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
#endif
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
#define CHECKSUM_PARTIAL 3
#define SIM_MAX_SKB_FRAGS 18U
struct net_device;
struct page {
	u32 len;
	u32 offset;
	u8 buf[2048];
	bool freed;
};
struct sim_skb_frag {
	struct page *page;
	u32 offset;
	u32 len;
};
struct sk_buff {
	u32 len;
	u32 headlen;
	u32 data_off;
	u32 buf_cap;
	u8 *data;
	u8 buf[4096];
	unsigned int headroom;
	struct net_device *dev;
	u16 protocol;
	u8 ip_summed;
	u32 mark;
	bool frag_list_bad;
	u32 nr_frags;
	struct sim_skb_frag frags[SIM_MAX_SKB_FRAGS];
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
	u8 drv_priv[] __attribute__((aligned(8)));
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
#ifdef SIM_PTHREAD
#include <pthread.h>
#endif

#include "mtk-dpmaif-desc.h"
#include "mtk-dpmaif-plat.h"
#include "mtk-dpmaif-net.h"
#include "mtk-dpmaif-data.h"

#define SIM_REG_WORDS 1024U
#define SIM_MAX_LINKS 32U
#define SIM_MAX_GRO 64U

struct sim_ctx {
	u32 regs[MTK_DPMAIF_WIN_MAX][SIM_REG_WORDS];
	u64 next_dma_addr;
	int dma_alloc_cnt;
	int dma_free_cnt;
	int mem_alloc_cnt;
	int mem_free_cnt;
	int rx_skb_alloc_cnt;
	int tx_skb_alloc_cnt;
	int skb_free_cnt;
	int frag_alloc_cnt;
	int frag_free_cnt;
	int dma_map_rx_skb_cnt;
	int dma_unmap_rx_skb_cnt;
	int dma_map_rx_frag_cnt;
	int dma_unmap_rx_frag_cnt;
	int dma_map_tx_cnt;
	int dma_unmap_tx_cnt;
	int pit_sync_cnt;
	int dummy_alloc_cnt;
	int dummy_free_cnt;
	int napi_add_cnt;
	int napi_del_cnt;
	int napi_en_cnt;
	int napi_dis_cnt;
	int wwan_reg_cnt;
	int wwan_unreg_cnt;
	int netdev_alloc_cnt;
	int netdev_free_cnt;
	int netdev_reg_cnt;
	int netdev_unreg_cnt;
	int refill_sched_cnt;
	int udelay_calls;
	int pit_seq_err_calls;
	u32 last_err_pit_idx;
	u8 last_err_obs_seq;
	u8 last_err_exp_seq;
	u32 last_err_consec;

	int fail_rx_skb_on_call;
	int fail_rx_frag_on_call;
	int fail_mem_alloc_on_call;
	int fail_rx_dma_on_call;
	int fail_rx_frag_dma_on_call;
	int fail_tx_dma_on_call;
	int fail_bat_add_after;
	int fail_drb_add_after;
	int fail_rx_skb_set_data_rc;
	int fail_rx_skb_add_frag_rc;
	bool inject_bad_rx_dma;
	bool inject_bad_tx_dma;
	int bat_add_calls;
	int drb_add_calls;

	struct device *wwan_parent;
	const struct wwan_ops *wwan_ops;
	void *wwan_ctxt;
	struct net_device *links[SIM_MAX_LINKS];
	u32 link_count;

	struct sk_buff *gro_skbs[SIM_MAX_GRO];
	u32 gro_cnt;

	u8 next_pit_seq;
};

static struct sim_ctx g_sim;
#ifdef SIM_PTHREAD
static pthread_mutex_t g_sim_hw_lock = PTHREAD_MUTEX_INITIALIZER;
#define SIM_LOCK() pthread_mutex_lock(&g_sim_hw_lock)
#define SIM_UNLOCK() pthread_mutex_unlock(&g_sim_hw_lock)
#else
#define SIM_LOCK() ((void)0)
#define SIM_UNLOCK() ((void)0)
#endif

static void sim_reset(void)
{
	memset(&g_sim, 0, sizeof(g_sim));
	g_sim.next_dma_addr = 0x100000000ULL;
	g_sim.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_PD_AP_CODA_VER / 4U] =
		0x20190903U;
	g_sim.regs[MTK_DPMAIF_WIN_AO_UL][MTK_DPMAIF_AO_UL_AP_L2TIMR0 / 4U] =
		0xffffffffU;
	g_sim.regs[MTK_DPMAIF_WIN_AO_UL][MTK_DPMAIF_AO_UL_APDL_L2TIMR0 / 4U] =
		0xffffffffU;
	g_sim.regs[MTK_DPMAIF_WIN_INFRACFG_AO][MTK_IFRAO_DPMAIF_CTRL_REG / 4U] =
		MTK_IFRAO_DPMAIF_MD_WAKE_BIT;
	/* Simulate non-251 HW reset value so unprogrammed SEQ_END fails at 251 */
	g_sim.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_DL_PIT_SEQ_END / 4U] =
		0xa50000ffU;
}

static void assert_zero_leaks(void)
{
	assert(g_sim.dma_alloc_cnt == g_sim.dma_free_cnt);
	assert(g_sim.mem_alloc_cnt == g_sim.mem_free_cnt);
	assert((g_sim.rx_skb_alloc_cnt + g_sim.tx_skb_alloc_cnt) ==
	       g_sim.skb_free_cnt);
	assert(g_sim.frag_alloc_cnt == g_sim.frag_free_cnt);
	assert(g_sim.dma_map_rx_skb_cnt == g_sim.dma_unmap_rx_skb_cnt);
	assert(g_sim.dma_map_rx_frag_cnt == g_sim.dma_unmap_rx_frag_cnt);
	assert(g_sim.dma_map_tx_cnt == g_sim.dma_unmap_tx_cnt);
	assert(g_sim.dummy_alloc_cnt == g_sim.dummy_free_cnt);
	assert(g_sim.napi_add_cnt == g_sim.napi_del_cnt);
	assert(g_sim.napi_en_cnt == g_sim.napi_dis_cnt);
	assert(g_sim.wwan_reg_cnt == g_sim.wwan_unreg_cnt);
	assert(g_sim.netdev_alloc_cnt == g_sim.netdev_free_cnt);
	assert(g_sim.netdev_reg_cnt == g_sim.netdev_unreg_cnt);
	assert(g_sim.link_count == 0U);
}

void dev_kfree_skb_any(struct sk_buff *skb)
{
	u32 i;

	if (!skb)
		return;
	assert(!skb->freed);
	for (i = 0U; i < skb->nr_frags; i++) {
		if (skb->frags[i].page) {
			assert(!skb->frags[i].page->freed);
			skb->frags[i].page->freed = true;
			free(skb->frags[i].page);
			SIM_LOCK();
			g_sim.frag_free_cnt++;
			SIM_UNLOCK();
		}
	}
	skb->freed = true;
	free(skb);
	SIM_LOCK();
	g_sim.skb_free_cnt++;
	SIM_UNLOCK();
}

struct net_device *alloc_netdev_dummy(int sizeof_priv)
{
	struct net_device *dev = calloc(1, sizeof(*dev));

	assert(dev != NULL);
	if (sizeof_priv > 0)
		dev->priv = calloc(1, (size_t)sizeof_priv);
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
	g_sim.napi_add_cnt++;
}

void netif_napi_del(struct napi_struct *napi)
{
	assert(napi != NULL && napi->added && !napi->enabled);
	napi->added = false;
	g_sim.napi_del_cnt++;
}

void napi_enable(struct napi_struct *n)
{
	assert(n != NULL && n->added && !n->enabled);
	n->enabled = true;
	g_sim.napi_en_cnt++;
}

void napi_disable(struct napi_struct *n)
{
	assert(n != NULL && n->added && n->enabled);
	n->enabled = false;
	n->scheduled = false;
	g_sim.napi_dis_cnt++;
}

void napi_synchronize(const struct napi_struct *n) { (void)n; }
void napi_schedule(struct napi_struct *n)
{
	assert(n != NULL && n->added && n->enabled);
	n->scheduled = true;
}
bool napi_complete_done(struct napi_struct *n, int work_done)
{
	(void)work_done;
	n->scheduled = false;
	return true;
}
int register_netdevice(struct net_device *dev)
{
	dev->registered = true;
	g_sim.netdev_reg_cnt++;
	return 0;
}
void unregister_netdevice_queue(struct net_device *dev, struct list_head *head)
{
	(void)head;
	if (dev->running && dev->netdev_ops && dev->netdev_ops->ndo_stop)
		dev->netdev_ops->ndo_stop(dev);
	dev->registered = false;
	dev->attached = false;
	g_sim.netdev_unreg_cnt++;
}
void netif_device_attach(struct net_device *dev) { dev->attached = true; }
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
void netif_tx_stop_queue(struct netdev_queue *q)
{
	SIM_LOCK();
	q->stopped = true;
	SIM_UNLOCK();
}
void netif_tx_wake_queue(struct netdev_queue *q)
{
	SIM_LOCK();
	q->stopped = false;
	SIM_UNLOCK();
}
bool netif_tx_queue_stopped(const struct netdev_queue *q)
{
	bool s;
	SIM_LOCK();
	s = q->stopped;
	SIM_UNLOCK();
	return s;
}
bool netif_running(const struct net_device *dev) { return dev->running; }
void napi_gro_receive(struct napi_struct *napi, struct sk_buff *skb)
{
	(void)napi;
	assert(g_sim.gro_cnt < SIM_MAX_GRO);
	g_sim.gro_skbs[g_sim.gro_cnt++] = skb;
}

static struct net_device *sim_create_link(u32 if_id)
{
	struct net_device *dev = calloc(1, sizeof(*dev));
	struct wwan_netdev_priv *wp =
		calloc(1, sizeof(*wp) + g_sim.wwan_ops->priv_size);

	wp->link_id = if_id;
	dev->priv = wp;
	dev->real_num_tx_queues = 1U;
	g_sim.netdev_alloc_cnt++;
	g_sim.wwan_ops->setup(dev);
	assert(g_sim.wwan_ops->newlink(g_sim.wwan_ctxt, dev, if_id, NULL) == 0);
	g_sim.links[g_sim.link_count++] = dev;
	return dev;
}

int wwan_register_ops(struct device *parent, const struct wwan_ops *ops,
		      void *ctxt, u32 def_link_id)
{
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
	struct list_head head = { NULL, NULL };

	assert(g_sim.wwan_parent == parent);
	while (g_sim.link_count > 0U) {
		struct net_device *dev = g_sim.links[--g_sim.link_count];

		g_sim.wwan_ops->dellink(g_sim.wwan_ctxt, dev, &head);
		free(dev->priv);
		free(dev);
		g_sim.netdev_free_cnt++;
	}
	g_sim.wwan_ops = NULL;
	g_sim.wwan_ctxt = NULL;
	g_sim.wwan_parent = NULL;
	g_sim.wwan_unreg_cnt++;
}

/* Plat ops */
static int plat_ok_priv(void *p) { (void)p; return 0; }
static void plat_noop(void *p) { (void)p; }
static int plat_map_mmio(void *p, bool b) { (void)p; (void)b; return 0; }
static int plat_dma_alloc(void *p, size_t size, bool cacheable,
			  struct mtk_dpmaif_dma_buf *buf)
{
	(void)p;
	buf->va = calloc(1, size);
	assert(buf->va != NULL);
	buf->dma_addr = g_sim.next_dma_addr;
	g_sim.next_dma_addr += ((size + 4095ULL) & ~4095ULL);
	buf->size = size;
	buf->cacheable = cacheable;
	g_sim.dma_alloc_cnt++;
	return 0;
}
static void plat_dma_free(void *p, struct mtk_dpmaif_dma_buf *buf)
{
	(void)p;
	if (buf && buf->va) {
		free(buf->va);
		buf->va = NULL;
		g_sim.dma_free_cnt++;
	}
}
static u32 plat_read32(void *p, enum mtk_dpmaif_mmio_win win, u32 off)
{
	u32 v;
	(void)p;
	SIM_LOCK();
	v = g_sim.regs[win][off / 4U];
	SIM_UNLOCK();
	return v;
}
static void plat_write32(void *p, enum mtk_dpmaif_mmio_win win, u32 off, u32 val)
{
	(void)p;
	SIM_LOCK();
	if (win == MTK_DPMAIF_WIN_PD_UL) {
		if (off == MTK_DPMAIF_PD_DL_BAT_ADD) {
			g_sim.bat_add_calls++;
			if (g_sim.fail_bat_add_after > 0 &&
			    g_sim.bat_add_calls >= g_sim.fail_bat_add_after) {
				g_sim.regs[win][off / 4U] =
					val | MTK_DPMAIF_DL_ADD_NOT_READY;
				SIM_UNLOCK();
				return;
			}
			g_sim.regs[win][off / 4U] =
				val & ~MTK_DPMAIF_DL_ADD_NOT_READY;
			SIM_UNLOCK();
			return;
		}
		if (off >= MTK_DPMAIF_PD_UL_ADD_DESC_CH(0) &&
		    off <= MTK_DPMAIF_PD_UL_ADD_DESC_CH(3)) {
			g_sim.drb_add_calls++;
			if (g_sim.fail_drb_add_after > 0 &&
			    g_sim.drb_add_calls >= g_sim.fail_drb_add_after) {
				g_sim.regs[win][off / 4U] =
					val | MTK_DPMAIF_UL_ADD_NOT_READY;
				SIM_UNLOCK();
				return;
			}
			g_sim.regs[win][off / 4U] =
				val & ~MTK_DPMAIF_UL_ADD_NOT_READY;
			SIM_UNLOCK();
			return;
		}
		if (off == MTK_DPMAIF_PD_AP_IP_BUSY ||
		    off == MTK_DPMAIF_PD_AP_UL_L2TISAR0 ||
		    off == MTK_DPMAIF_PD_AP_DL_L2TISAR0) {
			g_sim.regs[win][off / 4U] &= ~val;
			SIM_UNLOCK();
			return;
		}
		if (off == MTK_DPMAIF_PD_AP_MEM_CLR ||
		    off == MTK_DPMAIF_PD_DL_PIT_INIT ||
		    off == MTK_DPMAIF_PD_DL_BAT_INIT ||
		    off == MTK_DPMAIF_PD_AP_OVERWRITE_CFG ||
		    off == MTK_DPMAIF_PD_DL_PIT_ADD) {
			g_sim.regs[win][off / 4U] = val & 0x7fffffffU & ~1U;
			SIM_UNLOCK();
			return;
		}
	} else if (win == MTK_DPMAIF_WIN_AO_UL) {
		switch (off) {
		case MTK_DPMAIF_AO_UL_AP_L2TIMCR0:
			g_sim.regs[win][MTK_DPMAIF_AO_UL_AP_L2TIMR0 / 4U] &= ~val;
			SIM_UNLOCK();
			return;
		case MTK_DPMAIF_AO_UL_AP_L2TIMSR0:
			g_sim.regs[win][MTK_DPMAIF_AO_UL_AP_L2TIMR0 / 4U] |= val;
			SIM_UNLOCK();
			return;
		case MTK_DPMAIF_AO_UL_APDL_L2TIMCR0:
			g_sim.regs[win][MTK_DPMAIF_AO_UL_APDL_L2TIMR0 / 4U] &= ~val;
			SIM_UNLOCK();
			return;
		case MTK_DPMAIF_AO_UL_APDL_L2TIMSR0:
			g_sim.regs[win][MTK_DPMAIF_AO_UL_APDL_L2TIMR0 / 4U] |= val;
			SIM_UNLOCK();
			return;
		case MTK_DPMAIF_AO_UL_CHNL_ARB0:
			g_sim.regs[win][off / 4U] = val;
			if ((val & MTK_DPMAIF_UL_ALL_QUE_ARB_EN) == 0U)
				g_sim.regs[MTK_DPMAIF_WIN_PD_UL]
					[MTK_DPMAIF_PD_UL_DBG_STA2 / 4U] |=
					MTK_DPMAIF_UL_IDLE_STS_MSK <<
					MTK_DPMAIF_UL_STS_CUR_SHIFT;
			SIM_UNLOCK();
			return;
		default:
			break;
		}
	} else if (win == MTK_DPMAIF_WIN_PD_UL &&
		   off == MTK_DPMAIF_PD_DL_BAT_INIT_CON1) {
		g_sim.regs[win][off / 4U] = val;
		if ((val & MTK_DPMAIF_BAT_EN_MSK) == 0U)
			g_sim.regs[win][MTK_DPMAIF_PD_DL_DBG_STA1 / 4U] |=
				MTK_DPMAIF_DL_IDLE_STS;
		SIM_UNLOCK();
		return;
	}
	g_sim.regs[win][off / 4U] = val;
	SIM_UNLOCK();
}
static void plat_udelay(void *p, unsigned int us)
{
	(void)p;
	(void)us;
	SIM_LOCK();
	g_sim.udelay_calls++;
	SIM_UNLOCK();
}

static struct mtk_dpmaif_plat_ops make_plat_ops(void)
{
	struct mtk_dpmaif_plat_ops ops = {
		.priv = &g_sim,
		.get_clks = plat_ok_priv,
		.put_clks = plat_noop,
		.enable_clks = plat_ok_priv,
		.disable_clks = plat_noop,
		.map_mmio = plat_map_mmio,
		.unmap_mmio = plat_noop,
		.request_irq = plat_ok_priv,
		.free_irq = plat_noop,
		.enable_irq = plat_noop,
		.disable_irq = plat_noop,
		.dma_alloc = plat_dma_alloc,
		.dma_free = plat_dma_free,
		.read32 = plat_read32,
		.write32 = plat_write32,
		.udelay = plat_udelay,
	};
	return ops;
}

/* Data ops */
static void *data_mem_alloc(void *p, size_t sz)
{
	void *ptr;
	(void)p;
	SIM_LOCK();
	if (g_sim.fail_mem_alloc_on_call > 0 &&
	    --g_sim.fail_mem_alloc_on_call == 0) {
		SIM_UNLOCK();
		return NULL;
	}
	ptr = calloc(1, sz);
	assert(ptr != NULL);
	g_sim.mem_alloc_cnt++;
	SIM_UNLOCK();
	return ptr;
}
static void data_mem_free(void *p, void *ptr)
{
	(void)p;
	if (ptr) {
		free(ptr);
		SIM_LOCK();
		g_sim.mem_free_cnt++;
		SIM_UNLOCK();
	}
}
static struct sk_buff *data_rx_skb_alloc(void *p, u32 size)
{
	struct sk_buff *skb;
	(void)p;
	SIM_LOCK();
	if (g_sim.fail_rx_skb_on_call > 0 && --g_sim.fail_rx_skb_on_call == 0) {
		SIM_UNLOCK();
		return NULL;
	}
	skb = calloc(1, sizeof(*skb));
	assert(skb != NULL && size <= sizeof(skb->buf));
	skb->data = skb->buf;
	skb->buf_cap = size;
	g_sim.rx_skb_alloc_cnt++;
	SIM_UNLOCK();
	return skb;
}
static void data_skb_free(void *p, struct sk_buff *skb)
{
	(void)p;
	dev_kfree_skb_any(skb);
}
static int data_rx_skb_set_data(void *p, struct sk_buff *skb, u32 off, u32 len)
{
	(void)p;
	if (g_sim.fail_rx_skb_set_data_rc != 0) {
		int rc = g_sim.fail_rx_skb_set_data_rc;
		g_sim.fail_rx_skb_set_data_rc = 0;
		return rc;
	}
	if (off + len > skb->buf_cap)
		return -ENOBUFS;
	skb->data_off = off;
	skb->data = skb->buf + off;
	skb->len = len;
	skb->headlen = len;
	return 0;
}
static struct page *data_rx_frag_alloc(void *p, u32 size, u32 *off_out)
{
	struct page *pg;
	(void)p;
	SIM_LOCK();
	if (g_sim.fail_rx_frag_on_call > 0 && --g_sim.fail_rx_frag_on_call == 0) {
		SIM_UNLOCK();
		return NULL;
	}
	pg = calloc(1, sizeof(*pg));
	assert(pg != NULL && size <= sizeof(pg->buf) - 64U);
	pg->offset = 64U;
	pg->len = size;
	*off_out = pg->offset;
	g_sim.frag_alloc_cnt++;
	SIM_UNLOCK();
	return pg;
}
static void data_rx_frag_free(void *p, struct page *pg)
{
	(void)p;
	if (pg) {
		assert(!pg->freed);
		pg->freed = true;
		free(pg);
		SIM_LOCK();
		g_sim.frag_free_cnt++;
		SIM_UNLOCK();
	}
}
static int data_rx_skb_add_frag(void *p, struct sk_buff *skb, struct page *pg,
				u32 off, u32 len, u32 truesize)
{
	(void)p;
	(void)truesize;
	if (g_sim.fail_rx_skb_add_frag_rc != 0) {
		int rc = g_sim.fail_rx_skb_add_frag_rc;
		g_sim.fail_rx_skb_add_frag_rc = 0;
		return rc;
	}
	if (skb->nr_frags >= SIM_MAX_SKB_FRAGS)
		return -EINVAL;
	skb->frags[skb->nr_frags].page = pg;
	skb->frags[skb->nr_frags].offset = off;
	skb->frags[skb->nr_frags].len = len;
	skb->nr_frags++;
	skb->len += len;
	return 0;
}
static int data_dma_map_rx_skb(void *p, struct sk_buff *skb, u32 size,
			       u64 *dma_out)
{
	(void)p;
	(void)skb;
	(void)size;
	SIM_LOCK();
	if (g_sim.fail_rx_dma_on_call > 0 && --g_sim.fail_rx_dma_on_call == 0) {
		SIM_UNLOCK();
		return -ENOMEM;
	}
	if (g_sim.inject_bad_rx_dma) {
		g_sim.inject_bad_rx_dma = false;
		*dma_out = MTK_DPMAIF_MAX_DMA_ADDR + 0x1000ULL;
		g_sim.dma_map_rx_skb_cnt++;
		SIM_UNLOCK();
		return 0;
	}
	*dma_out = g_sim.next_dma_addr;
	g_sim.next_dma_addr += 0x1000ULL;
	g_sim.dma_map_rx_skb_cnt++;
	SIM_UNLOCK();
	return 0;
}
static void data_dma_unmap_rx_skb(void *p, u64 dma_addr, u32 size)
{
	(void)p;
	(void)dma_addr;
	(void)size;
	SIM_LOCK();
	g_sim.dma_unmap_rx_skb_cnt++;
	SIM_UNLOCK();
}
static int data_dma_map_rx_frag(void *p, struct page *pg, u32 off, u32 size,
				u64 *dma_out)
{
	(void)p;
	(void)pg;
	(void)off;
	(void)size;
	SIM_LOCK();
	if (g_sim.fail_rx_frag_dma_on_call > 0 &&
	    --g_sim.fail_rx_frag_dma_on_call == 0) {
		SIM_UNLOCK();
		return -ENOMEM;
	}
	if (g_sim.inject_bad_rx_dma) {
		g_sim.inject_bad_rx_dma = false;
		*dma_out = MTK_DPMAIF_MAX_DMA_ADDR + 0x1000ULL;
		g_sim.dma_map_rx_frag_cnt++;
		SIM_UNLOCK();
		return 0;
	}
	*dma_out = g_sim.next_dma_addr;
	g_sim.next_dma_addr += 0x1000ULL;
	g_sim.dma_map_rx_frag_cnt++;
	SIM_UNLOCK();
	return 0;
}
static void data_dma_unmap_rx_frag(void *p, u64 dma_addr, u32 size)
{
	(void)p;
	(void)dma_addr;
	(void)size;
	SIM_LOCK();
	g_sim.dma_unmap_rx_frag_cnt++;
	SIM_UNLOCK();
}
static void data_dma_sync_pit_cpu(void *p, const struct mtk_dpmaif_dma_buf *buf,
				  size_t off, size_t len)
{
	(void)p;
	(void)buf;
	(void)off;
	(void)len;
	SIM_LOCK();
	g_sim.pit_sync_cnt++;
	SIM_UNLOCK();
}
static int data_tx_skb_inspect(void *p, const struct sk_buff *skb,
			       u32 *pkt_len_out, u8 *ip_ver_out,
			       bool *csum_partial_out, bool *high_prio_out,
			       u16 *seg_lens_out, size_t max_segs,
			       size_t *seg_cnt_out)
{
	u32 i;
	u8 nib;

	(void)p;
	if (skb->frag_list_bad)
		return -EOPNOTSUPP;
	if (skb->headlen == 0U || skb->headlen > 0xffffU)
		return -EINVAL;
	if (1U + skb->nr_frags > max_segs)
		return -EMSGSIZE;

	nib = skb->data[0] & 0xf0U;
	if (nib == 0x40U)
		*ip_ver_out = 4U;
	else if (nib == 0x60U)
		*ip_ver_out = 6U;
	else
		return -EPROTONOSUPPORT;

	*pkt_len_out = skb->len;
	*csum_partial_out = (skb->ip_summed == CHECKSUM_PARTIAL);
	*high_prio_out = !!(skb->mark & MTK_DPMAIF_DATA_TX_PRIO_MARK);
	seg_lens_out[0] = (u16)skb->headlen;
	for (i = 0U; i < skb->nr_frags; i++)
		seg_lens_out[i + 1U] = (u16)skb->frags[i].len;
	*seg_cnt_out = 1U + skb->nr_frags;
	return 0;
}
static int data_tx_dma_map_seg(void *p, const struct sk_buff *skb,
			       size_t seg_idx, u64 *dma_out)
{
	(void)p;
	(void)skb;
	(void)seg_idx;
	SIM_LOCK();
	if (g_sim.fail_tx_dma_on_call > 0 && --g_sim.fail_tx_dma_on_call == 0) {
		SIM_UNLOCK();
		return -ENOMEM;
	}
	if (g_sim.inject_bad_tx_dma) {
		g_sim.inject_bad_tx_dma = false;
		*dma_out = MTK_DPMAIF_MAX_DMA_ADDR + 0x1000ULL;
		g_sim.dma_map_tx_cnt++;
		SIM_UNLOCK();
		return 0;
	}
	*dma_out = g_sim.next_dma_addr;
	g_sim.next_dma_addr += 0x1000ULL;
	g_sim.dma_map_tx_cnt++;
	SIM_UNLOCK();
	return 0;
}
static void data_tx_dma_unmap_seg(void *p, u64 dma_addr, u32 len, bool is_frag)
{
	(void)p;
	(void)dma_addr;
	(void)len;
	(void)is_frag;
	SIM_LOCK();
	g_sim.dma_unmap_tx_cnt++;
	SIM_UNLOCK();
}
static void data_sched_refill(void *p)
{
	(void)p;
	SIM_LOCK();
	g_sim.refill_sched_cnt++;
	SIM_UNLOCK();
}
static void data_pit_seq_err(void *p, u32 pit_idx, u8 obs_seq, u8 expect_seq,
			     u64 timeouts, u32 consec)
{
	(void)p;
	(void)timeouts;
	SIM_LOCK();
	g_sim.pit_seq_err_calls++;
	g_sim.last_err_pit_idx = pit_idx;
	g_sim.last_err_obs_seq = obs_seq;
	g_sim.last_err_exp_seq = expect_seq;
	g_sim.last_err_consec = consec;
	SIM_UNLOCK();
}

static struct mtk_dpmaif_data_ops make_data_ops(bool async_refill)
{
	struct mtk_dpmaif_data_ops ops = {
		.priv = &g_sim,
		.mem_alloc = data_mem_alloc,
		.mem_free = data_mem_free,
		.rx_skb_alloc = data_rx_skb_alloc,
		.skb_free = data_skb_free,
		.rx_skb_set_data = data_rx_skb_set_data,
		.rx_frag_alloc = data_rx_frag_alloc,
		.rx_frag_free = data_rx_frag_free,
		.rx_skb_add_frag = data_rx_skb_add_frag,
		.dma_map_rx_skb = data_dma_map_rx_skb,
		.dma_unmap_rx_skb = data_dma_unmap_rx_skb,
		.dma_map_rx_frag = data_dma_map_rx_frag,
		.dma_unmap_rx_frag = data_dma_unmap_rx_frag,
		.dma_sync_pit_cpu = data_dma_sync_pit_cpu,
		.tx_skb_inspect = data_tx_skb_inspect,
		.tx_dma_map_seg = data_tx_dma_map_seg,
		.tx_dma_unmap_seg = data_tx_dma_unmap_seg,
		.udelay = plat_udelay,
		.schedule_rx_refill = async_refill ? data_sched_refill : NULL,
		.pit_seq_err = data_pit_seq_err,
	};
	return ops;
}

static struct sk_buff *make_tx_skb(u32 headlen, u32 nr_frags, u32 frag_len,
				   u8 ip_nibble, u8 ip_summed, u32 mark)
{
	struct sk_buff *skb = calloc(1, sizeof(*skb));
	u32 i;

	assert(skb != NULL && headlen <= sizeof(skb->buf));
	skb->data = skb->buf;
	skb->headroom = 16U;
	skb->headlen = headlen;
	skb->len = headlen;
	skb->data[0] = ip_nibble;
	skb->ip_summed = ip_summed;
	skb->mark = mark;
	for (i = 0U; i < nr_frags; i++) {
		struct page *pg = calloc(1, sizeof(*pg));

		assert(pg != NULL);
		pg->len = frag_len;
		skb->frags[i].page = pg;
		skb->frags[i].len = frag_len;
		skb->len += frag_len;
		g_sim.frag_alloc_cnt++;
	}
	skb->nr_frags = nr_frags;
	g_sim.tx_skb_alloc_cnt++;
	return skb;
}

static void setup_stack(struct mtk_dpmaif_plat_state *plat,
			struct mtk_dpmaif_net_state *net,
			struct mtk_dpmaif_data_state *data,
			u32 bat_cnt, u32 drb_cnt, bool enable_frg,
			bool async_refill)
{
	struct mtk_dpmaif_plat_cfg pcfg;
	struct mtk_dpmaif_net_cfg ncfg;
	struct mtk_dpmaif_data_cfg dcfg;
	struct mtk_dpmaif_plat_ops pops = make_plat_ops();
	struct mtk_dpmaif_data_ops dops = make_data_ops(async_refill);
	struct mtk_dpmaif_net_ops net_ops;
	static struct device dev = { "10014000.dpmaif" };

	mtk_dpmaif_plat_cfg_init_defaults(&pcfg);
	pcfg.md_bank0_base = 0xd0000000ULL;
	pcfg.dl_bat_entry_size = bat_cnt;
	pcfg.dl_pit_entry_size = bat_cnt * 2U;
	pcfg.ul_drb_entry_size = drb_cnt;
	pcfg.enable_frg = enable_frg;
	pcfg.poll_max_iters = 8U;
	assert(mtk_dpmaif_plat_probe_setup(plat, &pcfg, &pops) == 0);

	mtk_dpmaif_net_cfg_init_defaults(&ncfg, &plat->cfg);
	ncfg.allow_tx = true;
	mtk_dpmaif_data_cfg_init_defaults(&dcfg, &plat->cfg, &ncfg);
	assert(mtk_dpmaif_data_init(data, plat, net, true, true, &dcfg,
				    &dops) == 0);
	mtk_dpmaif_data_get_net_ops(&net_ops, data);
	assert(mtk_dpmaif_net_register(net, &dev, plat, true, true, &ncfg,
				       &net_ops) == 0);
	assert(mtk_dpmaif_data_start(data, true, true) == 0);
	assert(g_sim.links[0]->netdev_ops->ndo_open(g_sim.links[0]) == 0);
}

static void teardown_stack(struct mtk_dpmaif_plat_state *plat,
			   struct mtk_dpmaif_net_state *net,
			   struct mtk_dpmaif_data_state *data)
{
	u32 i;

	for (i = 0U; i < g_sim.gro_cnt; i++)
		dev_kfree_skb_any(g_sim.gro_skbs[i]);
	g_sim.gro_cnt = 0U;
	mtk_dpmaif_net_teardown(net);
	mtk_dpmaif_data_teardown(data);
	mtk_dpmaif_plat_teardown(plat);
}

static void emit_pit(struct mtk_dpmaif_plat_state *plat, u32 *pit_widx,
		     const struct mtk_dpmaif_pit_desc *pit_in)
{
	struct mtk_dpmaif_pit_desc pit = *pit_in;
	u8 *slot = (u8 *)plat->pit_buf.va +
		   (size_t)(*pit_widx) * MTK_DPMAIF_DL_PIT_SIZE;
	u32 seq_end;

	if (pit.packet_type == MTK_DPMAIF_PIT_PT_MSG)
		pit.msg.pit_seq = g_sim.next_pit_seq;
	else
		pit.pd.pit_seq = g_sim.next_pit_seq;
	/* Wrap mock HW only at the programmed AO_DL_PIT_SEQ_END value */
	SIM_LOCK();
	seq_end = g_sim.regs[MTK_DPMAIF_WIN_PD_UL]
			    [MTK_DPMAIF_AO_DL_PIT_SEQ_END / 4U] &
		  MTK_DPMAIF_DL_PIT_SEQ_MSK;
	g_sim.next_pit_seq = (seq_end > 0U) ?
		(u8)((g_sim.next_pit_seq + 1U) % seq_end) :
		(u8)(g_sim.next_pit_seq + 1U);
	SIM_UNLOCK();
	assert(mtk_dpmaif_pack_pit(&pit, slot, MTK_DPMAIF_DL_PIT_SIZE) == 0);
	*pit_widx = (*pit_widx + 1U) % plat->cfg.dl_pit_entry_size;
	SIM_LOCK();
	g_sim.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_DL_PIT_STA3 / 4U] =
		*pit_widx;
	SIM_UNLOCK();
}

static void test_guards_inert_and_cfg_bounds(void)
{
	struct mtk_dpmaif_plat_state plat;
	struct mtk_dpmaif_net_state net;
	struct mtk_dpmaif_data_state data;
	struct mtk_dpmaif_plat_cfg pcfg;
	struct mtk_dpmaif_net_cfg ncfg;
	struct mtk_dpmaif_data_cfg dcfg;
	struct mtk_dpmaif_plat_ops pops = make_plat_ops();
	struct mtk_dpmaif_data_ops dops = make_data_ops(false);
	struct sk_buff *skb;
	bool more = false;

	sim_reset();
	memset(&plat, 0, sizeof(plat));
	memset(&net, 0, sizeof(net));
	memset(&data, 0, sizeof(data));

	mtk_dpmaif_plat_cfg_init_defaults(&pcfg);
	pcfg.md_bank0_base = 0xd0000000ULL;
	pcfg.dl_bat_entry_size = 16U;
	pcfg.dl_pit_entry_size = 32U;
	pcfg.ul_drb_entry_size = 16U;
	assert(mtk_dpmaif_plat_probe_setup(&plat, &pcfg, &pops) == 0);

	mtk_dpmaif_net_cfg_init_defaults(&ncfg, &plat.cfg);
	mtk_dpmaif_data_cfg_init_defaults(&dcfg, &plat.cfg, &ncfg);

	/* Inert unless both guards are true AND plat->hw_initialized */
	assert(mtk_dpmaif_data_init(&data, &plat, &net, false, true, &dcfg,
				    &dops) == -EPERM);
	assert(mtk_dpmaif_data_init(&data, &plat, &net, true, false, &dcfg,
				    &dops) == -EPERM);

	plat.hw_initialized = false;
	assert(mtk_dpmaif_data_init(&data, &plat, &net, true, true, &dcfg,
				    &dops) == -ENODEV);
	plat.hw_initialized = true;

	/* Invalid config bounds */
	dcfg.bat_cnt = 15U;
	assert(mtk_dpmaif_data_validate_cfg(&dcfg, &plat.cfg, NULL) == -EINVAL);
	mtk_dpmaif_data_cfg_init_defaults(&dcfg, &plat.cfg, &ncfg);
	dcfg.txq_num = 5U;
	assert(mtk_dpmaif_data_validate_cfg(&dcfg, &plat.cfg, NULL) == -EINVAL);
	mtk_dpmaif_data_cfg_init_defaults(&dcfg, &plat.cfg, &ncfg);
	dcfg.max_mtu = MTK_DPMAIF_NET_MAX_MTU + 1U;
	assert(mtk_dpmaif_data_validate_cfg(&dcfg, &plat.cfg, NULL) == -EINVAL);
	mtk_dpmaif_data_cfg_init_defaults(&dcfg, &plat.cfg, &ncfg);
	dcfg.pit_seq_poll_iters = 0U;
	assert(mtk_dpmaif_data_validate_cfg(&dcfg, &plat.cfg, NULL) == -EINVAL);

	/* Valid init, but before start() -> inert */
	mtk_dpmaif_data_cfg_init_defaults(&dcfg, &plat.cfg, &ncfg);
	assert(mtk_dpmaif_data_init(&data, &plat, &net, true, true, &dcfg,
				    &dops) == 0);
	assert(mtk_dpmaif_data_start(&data, false, true) == -EPERM);
	assert(mtk_dpmaif_data_start(&data, true, false) == -EPERM);
	assert(mtk_dpmaif_data_rx_poll(&data, 0U, 16, &more) == -ENODEV);
	skb = make_tx_skb(64U, 0U, 0U, 0x45U, CHECKSUM_NONE, 0U);
	assert(mtk_dpmaif_data_tx_submit(&data, 0U, 0U, skb) == -ENODEV);
	dev_kfree_skb_any(skb);
	assert(mtk_dpmaif_data_tx_done(&data, 0U, 16U) == -ENODEV);

	mtk_dpmaif_data_teardown(&data);
	mtk_dpmaif_data_teardown(&data); /* idempotent */
	mtk_dpmaif_plat_teardown(&plat);
	assert_zero_leaks();
}

static void test_rx_reassembly_bounds_and_refill(void)
{
	struct mtk_dpmaif_plat_state plat;
	struct mtk_dpmaif_net_state net;
	struct mtk_dpmaif_data_state data;
	struct mtk_dpmaif_pit_desc pit;
	u32 pit_widx = 0U;
	bool more = false;
	int rc;

	sim_reset();
	setup_stack(&plat, &net, &data, 16U, 16U, true, false);
	/* Verify 15 BAT and 15 FRG initial entries populated */
	assert(data.rx.bat.ring.wr_idx == 15U);
	assert(data.rx.frg.ring.wr_idx == 15U);
	assert(g_sim.bat_add_calls == 2);
	assert(g_sim.links[0] != NULL);

	/* 1. Single-PD IPv4 packet on wwan0 (if_id=0, CSUM pass) */
	memset(&pit, 0, sizeof(pit));
	pit.packet_type = MTK_DPMAIF_PIT_PT_MSG;
	pit.msg.c_bit = 1U;
	pit.msg.check_sum = MTK_DPMAIF_CS_PASS;
	pit.msg.channel_id = 0U;
	pit.msg.ip = MTK_DPMAIF_PIT_IP4;
	emit_pit(&plat, &pit_widx, &pit);

	memset(&pit, 0, sizeof(pit));
	pit.packet_type = MTK_DPMAIF_PIT_PT_PD;
	pit.pd.c_bit = 0U;
	pit.pd.buffer_type = MTK_DPMAIF_BUF_NORMAL;
	pit.pd.buffer_id = 0U;
	pit.pd.data_len = 120U;
	pit.pd.data_addr = data.rx.bat.bat_slots[0].dma_addr + 64ULL;
	data.rx.bat.bat_slots[0].skb->buf[64] = 0x45U;
	emit_pit(&plat, &pit_widx, &pit);
	g_sim.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_DL_BAT_STA2 / 4U] = 1U;

	/* 2. Multi-PD IPv6 packet (normal + 2 frags, CSUM fail -> CHECKSUM_NONE) */
	memset(&pit, 0, sizeof(pit));
	pit.packet_type = MTK_DPMAIF_PIT_PT_MSG;
	pit.msg.c_bit = 1U;
	pit.msg.check_sum = 1U;
	pit.msg.error_bit = 1U;
	pit.msg.channel_id = 0U;
	pit.msg.ip = MTK_DPMAIF_PIT_IP6;
	emit_pit(&plat, &pit_widx, &pit);

	memset(&pit, 0, sizeof(pit));
	pit.packet_type = MTK_DPMAIF_PIT_PT_PD;
	pit.pd.c_bit = 1U;
	pit.pd.buffer_type = MTK_DPMAIF_BUF_NORMAL;
	pit.pd.buffer_id = 1U;
	pit.pd.data_len = 1000U;
	pit.pd.data_addr = data.rx.bat.bat_slots[1].dma_addr;
	data.rx.bat.bat_slots[1].skb->buf[0] = 0x60U;
	emit_pit(&plat, &pit_widx, &pit);

	memset(&pit, 0, sizeof(pit));
	pit.packet_type = MTK_DPMAIF_PIT_PT_PD;
	pit.pd.c_bit = 1U;
	pit.pd.buffer_type = MTK_DPMAIF_BUF_FRAG;
	pit.pd.buffer_id = 0U;
	pit.pd.data_len = 1000U;
	pit.pd.data_addr = data.rx.frg.frg_slots[0].dma_addr;
	emit_pit(&plat, &pit_widx, &pit);

	memset(&pit, 0, sizeof(pit));
	pit.packet_type = MTK_DPMAIF_PIT_PT_PD;
	pit.pd.c_bit = 0U;
	pit.pd.buffer_type = MTK_DPMAIF_BUF_FRAG;
	pit.pd.buffer_id = 1U;
	pit.pd.data_len = 500U;
	pit.pd.data_addr = data.rx.frg.frg_slots[1].dma_addr;
	emit_pit(&plat, &pit_widx, &pit);
	g_sim.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_DL_BAT_STA2 / 4U] = 2U;
	g_sim.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_DL_FRGBAT_STA2 / 4U] = 2U;

	/* Poll with budget=1: only packet 1 delivered, more=true */
	rc = net.rxq[0].napi.poll(&net.rxq[0].napi, 1);
	assert(rc == 1);
	assert(g_sim.gro_cnt == 1U);
	assert(g_sim.gro_skbs[0]->len == 120U);
	assert(g_sim.gro_skbs[0]->ip_summed == CHECKSUM_UNNECESSARY);
	assert(g_sim.gro_skbs[0]->protocol == htons(ETH_P_IP));
	assert(data.rx.pit_ring.rd_idx == 2U);

	/* Poll remaining packet 2 (2500 B: dropped when mtu=1500, accepted when mtu=3000) */
	g_sim.links[0]->mtu = 3000U;
	rc = net.rxq[0].napi.poll(&net.rxq[0].napi, 8);
	assert(rc == 1);
	assert(g_sim.gro_cnt == 2U);
	assert(g_sim.gro_skbs[1]->len == 2500U);
	assert(g_sim.gro_skbs[1]->nr_frags == 2U);
	assert(g_sim.gro_skbs[1]->ip_summed == CHECKSUM_NONE);
	assert(g_sim.gro_skbs[1]->protocol == htons(ETH_P_IPV6));
	assert(data.rx.rx_packets == 2U && data.rx.rx_bytes == 2620U);
	assert(g_sim.pit_sync_cnt == 6);

	/* 3. Malformed descriptors: bad BID, double BID, bad offset, oversize */
	/* 3a: double-referenced BID 0 (already consumed) */
	memset(&pit, 0, sizeof(pit));
	pit.packet_type = MTK_DPMAIF_PIT_PT_MSG;
	pit.msg.c_bit = 1U;
	emit_pit(&plat, &pit_widx, &pit);
	memset(&pit, 0, sizeof(pit));
	pit.packet_type = MTK_DPMAIF_PIT_PT_PD;
	pit.pd.c_bit = 0U;
	pit.pd.buffer_id = 0U; /* already consumed */
	pit.pd.data_len = 64U;
	emit_pit(&plat, &pit_widx, &pit);

	/* 3b: bad data_addr < dma_addr on BID 2 (reclaims slot cleanly) */
	memset(&pit, 0, sizeof(pit));
	pit.packet_type = MTK_DPMAIF_PIT_PT_MSG;
	pit.msg.c_bit = 1U;
	emit_pit(&plat, &pit_widx, &pit);
	memset(&pit, 0, sizeof(pit));
	pit.packet_type = MTK_DPMAIF_PIT_PT_PD;
	pit.pd.c_bit = 0U;
	pit.pd.buffer_id = 2U;
	pit.pd.data_len = 64U;
	pit.pd.data_addr = data.rx.bat.bat_slots[2].dma_addr - 4ULL;
	emit_pit(&plat, &pit_widx, &pit);

	/* 3c: dp=1 drop flag on BID 3 */
	memset(&pit, 0, sizeof(pit));
	pit.packet_type = MTK_DPMAIF_PIT_PT_MSG;
	pit.msg.c_bit = 1U;
	pit.msg.dp = 1U;
	emit_pit(&plat, &pit_widx, &pit);
	memset(&pit, 0, sizeof(pit));
	pit.packet_type = MTK_DPMAIF_PIT_PT_PD;
	pit.pd.c_bit = 0U;
	pit.pd.buffer_id = 3U;
	pit.pd.data_len = 64U;
	pit.pd.data_addr = data.rx.bat.bat_slots[3].dma_addr;
	emit_pit(&plat, &pit_widx, &pit);

	/* 3d: oversize packet > max_mtu (1664 + 1920 = 3584 > 3000) */
	memset(&pit, 0, sizeof(pit));
	pit.packet_type = MTK_DPMAIF_PIT_PT_MSG;
	pit.msg.c_bit = 1U;
	emit_pit(&plat, &pit_widx, &pit);
	memset(&pit, 0, sizeof(pit));
	pit.packet_type = MTK_DPMAIF_PIT_PT_PD;
	pit.pd.c_bit = 1U;
	pit.pd.buffer_id = 4U;
	pit.pd.data_len = 1664U;
	pit.pd.data_addr = data.rx.bat.bat_slots[4].dma_addr;
	emit_pit(&plat, &pit_widx, &pit);
	memset(&pit, 0, sizeof(pit));
	pit.packet_type = MTK_DPMAIF_PIT_PT_PD;
	pit.pd.c_bit = 0U;
	pit.pd.buffer_type = MTK_DPMAIF_BUF_FRAG;
	pit.pd.buffer_id = 2U;
	pit.pd.data_len = 1920U;
	pit.pd.data_addr = data.rx.frg.frg_slots[2].dma_addr;
	emit_pit(&plat, &pit_widx, &pit);
	g_sim.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_DL_BAT_STA2 / 4U] = 5U;
	g_sim.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_DL_FRGBAT_STA2 / 4U] = 3U;

	rc = mtk_dpmaif_data_rx_poll(&data, 0U, 16, &more);
	assert(rc == 4 && !more);
	assert(data.rx.rx_packets == 2U); /* unchanged */
	assert(data.rx.rx_errors == 3U && data.rx.rx_dropped == 1U);

	/* 4. Refill wraps cleanly and recovers from partial OOM */
	g_sim.fail_rx_skb_on_call = 3; /* fail on 3rd refill alloc */
	assert(mtk_dpmaif_data_refill_rx(&data) == -ENOMEM);
	assert(data.rx.bat.ring.rel_idx == 5U);
	assert(data.rx.bat.ring.wr_idx == 1U); /* wrapped 15->0->1 */
	assert(data.rx.frg.ring.rel_idx == 3U);
	assert(data.rx.frg.ring.wr_idx == 2U);

	/* Subsequent refill finishes remaining 3 free BAT slots */
	assert(mtk_dpmaif_data_refill_rx(&data) == 0);
	assert(data.rx.bat.ring.wr_idx == 4U);

	/* 5. PIT sequence mismatch timeout sets *more=true without advancing rd */
	g_sim.next_pit_seq = (u8)((g_sim.next_pit_seq + 1U) %
				  MTK_DPMAIF_DL_PIT_SEQ_VALUE);
	memset(&pit, 0, sizeof(pit));
	pit.packet_type = MTK_DPMAIF_PIT_PT_MSG;
	pit.msg.c_bit = 1U;
	emit_pit(&plat, &pit_widx, &pit);
	rc = mtk_dpmaif_data_rx_poll(&data, 0U, 16, &more);
	assert(rc == 0 && more);
	assert(data.rx.pit_seq_timeouts == 1U);

	teardown_stack(&plat, &net, &data);
	assert_zero_leaks();
}

static void test_tx_framing_bounds_and_completion(void)
{
	struct mtk_dpmaif_plat_state plat;
	struct mtk_dpmaif_net_state net;
	struct mtk_dpmaif_data_state data;
	struct mtk_dpmaif_drb_desc drb;
	struct net_device *wwan0;
	struct sk_buff *skb;
	u8 *drb_va;
	int i;

	sim_reset();
	/* drb_cnt=16 -> 15 usable DRB slots */
	setup_stack(&plat, &net, &data, 16U, 16U, true, false);
	wwan0 = g_sim.links[0];
	drb_va = (u8 *)plat.drb_buf[0].va;

	/* 1. Reject invalid sizes, frag_list, >MAX_SKB_FRAGS, bad if_id/txq */
	skb = make_tx_skb(64U, 0U, 0U, 0x45U, CHECKSUM_NONE, 0U);
	skb->frag_list_bad = true;
	assert(wwan0->netdev_ops->ndo_start_xmit(skb, wwan0) == NETDEV_TX_OK);
	assert(wwan0->stats.tx_dropped == 1U);

	skb = make_tx_skb(100U, 18U, 10U, 0x45U, CHECKSUM_NONE, 0U);
	assert(mtk_dpmaif_data_tx_submit(&data, 0U, 0U, skb) == -EMSGSIZE);
	dev_kfree_skb_any(skb);

	skb = make_tx_skb(64U, 0U, 0U, 0x45U, CHECKSUM_NONE, 0U);
	assert(mtk_dpmaif_data_tx_submit(&data, 8U, 0U, skb) == -EINVAL);
	assert(mtk_dpmaif_data_tx_submit(&data, 0U, 4U, skb) == -EINVAL);
	dev_kfree_skb_any(skb);

	/* 2. Multi-frag IPv4 TX with CHECKSUM_PARTIAL + high-prio mark */
	skb = make_tx_skb(100U, 2U, 200U, 0x45U, CHECKSUM_PARTIAL,
			  MTK_DPMAIF_DATA_TX_PRIO_MARK);
	assert(wwan0->netdev_ops->ndo_start_xmit(skb, wwan0) == NETDEV_TX_OK);
	assert(wwan0->stats.tx_packets == 1U && wwan0->stats.tx_bytes == 500U);
	/* Consumes 4 DRBs: 1 MSG + 3 PD */
	assert(data.txq[0].ring.wr_idx == 4U);
	assert(g_sim.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_PD_UL_ADD_DESC_CH(0) / 4U] ==
	       (4U * 2U)); /* Gen97 8B DRB -> words = entries * 2 */

	assert(mtk_dpmaif_parse_drb(drb_va, MTK_DPMAIF_UL_DRB_SIZE, &drb) == 0);
	assert(drb.dtyp == MTK_DPMAIF_DRB_DTYP_MSG && drb.msg.c_bit == 1U);
	assert(drb.msg.packet_len == 500U && drb.msg.channel_id == 0U);
	assert(drb.msg.count_l == MTK_DPMAIF_DATA_TX_PRIO_CNTL);
	assert(drb.msg.ipv4 == 1U && drb.msg.l4 == 1U);

	for (i = 0; i < 3; i++) {
		assert(mtk_dpmaif_parse_drb(drb_va + (i + 1) * MTK_DPMAIF_UL_DRB_SIZE,
					    MTK_DPMAIF_UL_DRB_SIZE, &drb) == 0);
		assert(drb.dtyp == MTK_DPMAIF_DRB_DTYP_PD);
		assert(drb.pd.c_bit == (i < 2 ? 1U : 0U));
		assert(drb.pd.data_len == (i == 0 ? 100U : 200U));
	}

	/* 3. IPv6 CHECKSUM_PARTIAL -> ipv4=0, l4=1 */
	skb = make_tx_skb(120U, 0U, 0U, 0x60U, CHECKSUM_PARTIAL, 0U);
	assert(wwan0->netdev_ops->ndo_start_xmit(skb, wwan0) == NETDEV_TX_OK);
	assert(mtk_dpmaif_parse_drb(drb_va + 4U * MTK_DPMAIF_UL_DRB_SIZE,
				    MTK_DPMAIF_UL_DRB_SIZE, &drb) == 0);
	assert(drb.dtyp == MTK_DPMAIF_DRB_DTYP_MSG &&
	       drb.msg.ipv4 == 0U && drb.msg.l4 == 1U);
	assert(data.txq[0].ring.wr_idx == 6U);

	/* 4. Fill remaining DRB slots (9 free) with 4x 2-DRB pkts -> 1 left */
	for (i = 0; i < 4; i++) {
		skb = make_tx_skb(64U, 0U, 0U, 0x45U, CHECKSUM_NONE, 0U);
		assert(wwan0->netdev_ops->ndo_start_xmit(skb, wwan0) ==
		       NETDEV_TX_OK);
	}
	assert(data.txq[0].ring.wr_idx == 14U);
	assert(net.txq[0].stopped && wwan0->_tx[0].stopped);

	/* 5. Next packet hits -EBUSY -> NETDEV_TX_BUSY without freeing skb */
	skb = make_tx_skb(64U, 0U, 0U, 0x45U, CHECKSUM_NONE, 0U);
	assert(wwan0->netdev_ops->ndo_start_xmit(skb, wwan0) == NETDEV_TX_BUSY);
	assert(!skb->freed);
	dev_kfree_skb_any(skb);

	/* 6. Bogus HW read index > wr_idx is rejected with -ERANGE */
	g_sim.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_UL_CH_STA(0) / 4U] =
		(15U * 2U) << 16;
	assert(mtk_dpmaif_data_tx_done(&data, 0U, 16U) == -ERANGE);

	/* 7. Budgeted TX completion: advance HW ridx to 6, release 4 then 2 */
	g_sim.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_UL_CH_STA(0) / 4U] =
		(6U * 2U) << 16;
	assert(mtk_dpmaif_data_tx_done(&data, 0U, 4U) == -EAGAIN);
	assert(data.txq[0].ring.rel_idx == 4U);
	assert(!wwan0->_tx[0].stopped); /* 1 packet released -> woke queue */

	assert(mtk_dpmaif_data_tx_done(&data, 0U, 8U) == 0);
	assert(data.txq[0].ring.rel_idx == 6U);
	assert(net.txq[0].queued_pkts == 4U);

	/* Remaining 4 in-flight TX packets are cleanly freed on teardown */
	teardown_stack(&plat, &net, &data);
	assert_zero_leaks();
}

static void test_error_unwinding_and_rollback(void)
{
	struct mtk_dpmaif_plat_state plat;
	struct mtk_dpmaif_net_state net;
	struct mtk_dpmaif_data_state data;
	struct mtk_dpmaif_plat_cfg pcfg;
	struct mtk_dpmaif_net_cfg ncfg;
	struct mtk_dpmaif_data_cfg dcfg;
	struct mtk_dpmaif_plat_ops pops = make_plat_ops();
	struct mtk_dpmaif_data_ops dops = make_data_ops(false);
	struct sk_buff *skb;

	/* 1. Initial BAT alloc OOM unwinds cleanly */
	sim_reset();
	mtk_dpmaif_plat_cfg_init_defaults(&pcfg);
	pcfg.md_bank0_base = 0xd0000000ULL;
	pcfg.dl_bat_entry_size = 16U;
	pcfg.dl_pit_entry_size = 32U;
	pcfg.ul_drb_entry_size = 16U;
	pcfg.poll_max_iters = 4U;
	assert(mtk_dpmaif_plat_probe_setup(&plat, &pcfg, &pops) == 0);
	mtk_dpmaif_net_cfg_init_defaults(&ncfg, &plat.cfg);
	mtk_dpmaif_data_cfg_init_defaults(&dcfg, &plat.cfg, &ncfg);
	g_sim.fail_rx_skb_on_call = 4;
	assert(mtk_dpmaif_data_init(&data, &plat, &net, true, true, &dcfg,
				    &dops) == -ENOMEM);
	mtk_dpmaif_plat_teardown(&plat);
	assert_zero_leaks();

	/* 2. Initial FRG alloc OOM unwinds all BAT + FRG slots */
	sim_reset();
	assert(mtk_dpmaif_plat_probe_setup(&plat, &pcfg, &pops) == 0);
	g_sim.fail_rx_frag_on_call = 3;
	assert(mtk_dpmaif_data_init(&data, &plat, &net, true, true, &dcfg,
				    &dops) == -ENOMEM);
	mtk_dpmaif_plat_teardown(&plat);
	assert_zero_leaks();

	/* 3. Initial BAT & FRG doorbell timeouts unwind cleanly */
	sim_reset();
	assert(mtk_dpmaif_plat_probe_setup(&plat, &pcfg, &pops) == 0);
	g_sim.fail_bat_add_after = 1; /* fail on BAT doorbell */
	assert(mtk_dpmaif_data_init(&data, &plat, &net, true, true, &dcfg,
				    &dops) == -ETIMEDOUT);
	mtk_dpmaif_plat_teardown(&plat);
	assert_zero_leaks();

	sim_reset();
	assert(mtk_dpmaif_plat_probe_setup(&plat, &pcfg, &pops) == 0);
	g_sim.fail_bat_add_after = 2; /* fail on FRG doorbell after BAT ok */
	assert(mtk_dpmaif_data_init(&data, &plat, &net, true, true, &dcfg,
				    &dops) == -ETIMEDOUT);
	mtk_dpmaif_plat_teardown(&plat);
	assert_zero_leaks();

	/* 3b. Exhaustive mem_alloc & DMA map / >40-bit DMA faults during init */
	for (int call = 1; call <= 8; call++) {
		sim_reset();
		assert(mtk_dpmaif_plat_probe_setup(&plat, &pcfg, &pops) == 0);
		g_sim.fail_mem_alloc_on_call = call;
		assert(mtk_dpmaif_data_init(&data, &plat, &net, true, true,
					    &dcfg, &dops) == -ENOMEM);
		mtk_dpmaif_plat_teardown(&plat);
		assert_zero_leaks();
	}

	sim_reset();
	assert(mtk_dpmaif_plat_probe_setup(&plat, &pcfg, &pops) == 0);
	g_sim.fail_rx_dma_on_call = 3;
	assert(mtk_dpmaif_data_init(&data, &plat, &net, true, true, &dcfg,
				    &dops) == -ENOMEM);
	mtk_dpmaif_plat_teardown(&plat);
	assert_zero_leaks();

	sim_reset();
	assert(mtk_dpmaif_plat_probe_setup(&plat, &pcfg, &pops) == 0);
	g_sim.fail_rx_frag_dma_on_call = 3;
	assert(mtk_dpmaif_data_init(&data, &plat, &net, true, true, &dcfg,
				    &dops) == -ENOMEM);
	mtk_dpmaif_plat_teardown(&plat);
	assert_zero_leaks();

	sim_reset();
	assert(mtk_dpmaif_plat_probe_setup(&plat, &pcfg, &pops) == 0);
	g_sim.inject_bad_rx_dma = true;
	assert(mtk_dpmaif_data_init(&data, &plat, &net, true, true, &dcfg,
				    &dops) == -EFAULT);
	mtk_dpmaif_plat_teardown(&plat);
	assert_zero_leaks();

	/* 4. TX DMA map failure, >40-bit DMA, & doorbell timeout roll back */
	sim_reset();
	setup_stack(&plat, &net, &data, 16U, 16U, true, false);
	skb = make_tx_skb(100U, 2U, 100U, 0x45U, CHECKSUM_NONE, 0U);
	g_sim.fail_tx_dma_on_call = 3; /* fail on 2nd frag */
	assert(mtk_dpmaif_data_tx_submit(&data, 0U, 0U, skb) == -ENOMEM);
	assert(data.txq[0].ring.wr_idx == 0U);
	assert(g_sim.dma_map_tx_cnt == g_sim.dma_unmap_tx_cnt);

	g_sim.inject_bad_tx_dma = true;
	assert(mtk_dpmaif_data_tx_submit(&data, 0U, 0U, skb) == -EFAULT);
	assert(data.txq[0].ring.wr_idx == 0U);
	assert(g_sim.dma_map_tx_cnt == g_sim.dma_unmap_tx_cnt);

	g_sim.fail_drb_add_after = 1; /* doorbell timeout */
	assert(mtk_dpmaif_data_tx_submit(&data, 0U, 0U, skb) == -ETIMEDOUT);
	assert(data.txq[0].ring.wr_idx == 0U);
	assert(g_sim.dma_map_tx_cnt == g_sim.dma_unmap_tx_cnt);
	dev_kfree_skb_any(skb);

	teardown_stack(&plat, &net, &data);
	assert_zero_leaks();
}

static void emit_valid_single_pd(struct mtk_dpmaif_plat_state *plat,
				 struct mtk_dpmaif_data_state *data,
				 u32 *pit_widx, u16 bid, u32 len)
{
	struct mtk_dpmaif_pit_desc pit;

	memset(&pit, 0, sizeof(pit));
	pit.packet_type = MTK_DPMAIF_PIT_PT_MSG;
	pit.msg.c_bit = 1U;
	pit.msg.check_sum = MTK_DPMAIF_CS_PASS;
	pit.msg.channel_id = 0U;
	pit.msg.ip = MTK_DPMAIF_PIT_IP4;
	emit_pit(plat, pit_widx, &pit);

	memset(&pit, 0, sizeof(pit));
	pit.packet_type = MTK_DPMAIF_PIT_PT_PD;
	pit.pd.c_bit = 0U;
	pit.pd.buffer_type = MTK_DPMAIF_BUF_NORMAL;
	pit.pd.buffer_id = bid;
	pit.pd.data_len = (u16)len;
	pit.pd.data_addr = data->rx.bat.bat_slots[bid].dma_addr;
	data->rx.bat.bat_slots[bid].skb->buf[0] = 0x45U;
	emit_pit(plat, pit_widx, &pit);
}

static void test_malformed_rx_reclaims_slots_and_no_stall(void)
{
	struct mtk_dpmaif_plat_state plat;
	struct mtk_dpmaif_net_state net;
	struct mtk_dpmaif_data_state data;
	struct mtk_dpmaif_pit_desc pit;
	u32 pit_widx = 0U;
	bool more = false;
	u16 i;

	/* 1. Malformed PD shapes must still reclaim BAT/FRG slots & never stall */
	sim_reset();
	setup_stack(&plat, &net, &data, 32U, 16U, true, false);

	/* 1a. Two consecutive normal PDs in one packet (BID 0 and BID 1) */
	memset(&pit, 0, sizeof(pit));
	pit.packet_type = MTK_DPMAIF_PIT_PT_MSG;
	pit.msg.c_bit = 1U;
	emit_pit(&plat, &pit_widx, &pit);
	for (i = 0U; i < 2U; i++) {
		memset(&pit, 0, sizeof(pit));
		pit.packet_type = MTK_DPMAIF_PIT_PT_PD;
		pit.pd.c_bit = (i == 0U) ? 1U : 0U;
		pit.pd.buffer_type = MTK_DPMAIF_BUF_NORMAL;
		pit.pd.buffer_id = i;
		pit.pd.data_len = 64U;
		pit.pd.data_addr = data.rx.bat.bat_slots[i].dma_addr;
		emit_pit(&plat, &pit_widx, &pit);
	}

	/* 1b. Frag PD without preceding normal PD (FRG BID 0) */
	memset(&pit, 0, sizeof(pit));
	pit.packet_type = MTK_DPMAIF_PIT_PT_MSG;
	pit.msg.c_bit = 1U;
	emit_pit(&plat, &pit_widx, &pit);
	memset(&pit, 0, sizeof(pit));
	pit.packet_type = MTK_DPMAIF_PIT_PT_PD;
	pit.pd.c_bit = 0U;
	pit.pd.buffer_type = MTK_DPMAIF_BUF_FRAG;
	pit.pd.buffer_id = 0U;
	pit.pd.data_len = 64U;
	pit.pd.data_addr = data.rx.frg.frg_slots[0].dma_addr;
	emit_pit(&plat, &pit_widx, &pit);

	/* 1c. Orphan normal + frag PDs with no MSG (BAT BID 2, FRG BID 1) */
	memset(&pit, 0, sizeof(pit));
	pit.packet_type = MTK_DPMAIF_PIT_PT_PD;
	pit.pd.c_bit = 1U;
	pit.pd.buffer_type = MTK_DPMAIF_BUF_NORMAL;
	pit.pd.buffer_id = 2U;
	pit.pd.data_len = 64U;
	pit.pd.data_addr = data.rx.bat.bat_slots[2].dma_addr;
	emit_pit(&plat, &pit_widx, &pit);
	memset(&pit, 0, sizeof(pit));
	pit.packet_type = MTK_DPMAIF_PIT_PT_PD;
	pit.pd.c_bit = 0U;
	pit.pd.buffer_type = MTK_DPMAIF_BUF_FRAG;
	pit.pd.buffer_id = 1U;
	pit.pd.data_len = 64U;
	pit.pd.data_addr = data.rx.frg.frg_slots[1].dma_addr;
	emit_pit(&plat, &pit_widx, &pit);

	/* 1d. >18 PDs in one packet (1 normal BID 3 + 18 frag BIDs 2..19) */
	memset(&pit, 0, sizeof(pit));
	pit.packet_type = MTK_DPMAIF_PIT_PT_MSG;
	pit.msg.c_bit = 1U;
	emit_pit(&plat, &pit_widx, &pit);
	memset(&pit, 0, sizeof(pit));
	pit.packet_type = MTK_DPMAIF_PIT_PT_PD;
	pit.pd.c_bit = 1U;
	pit.pd.buffer_type = MTK_DPMAIF_BUF_NORMAL;
	pit.pd.buffer_id = 3U;
	pit.pd.data_len = 64U;
	pit.pd.data_addr = data.rx.bat.bat_slots[3].dma_addr;
	emit_pit(&plat, &pit_widx, &pit);
	for (i = 0U; i < 18U; i++) {
		u16 fbid = (u16)(2U + i);

		memset(&pit, 0, sizeof(pit));
		pit.packet_type = MTK_DPMAIF_PIT_PT_PD;
		pit.pd.c_bit = (i < 17U) ? 1U : 0U;
		pit.pd.buffer_type = MTK_DPMAIF_BUF_FRAG;
		pit.pd.buffer_id = fbid;
		pit.pd.data_len = 64U;
		pit.pd.data_addr = data.rx.frg.frg_slots[fbid].dma_addr;
		emit_pit(&plat, &pit_widx, &pit);
	}

	/* 1e. Interrupted incomplete packet (MSG + normal BID 4 c=1, then new MSG + BID 5) */
	memset(&pit, 0, sizeof(pit));
	pit.packet_type = MTK_DPMAIF_PIT_PT_MSG;
	pit.msg.c_bit = 1U;
	emit_pit(&plat, &pit_widx, &pit);
	memset(&pit, 0, sizeof(pit));
	pit.packet_type = MTK_DPMAIF_PIT_PT_PD;
	pit.pd.c_bit = 1U;
	pit.pd.buffer_type = MTK_DPMAIF_BUF_NORMAL;
	pit.pd.buffer_id = 4U;
	pit.pd.data_len = 64U;
	pit.pd.data_addr = data.rx.bat.bat_slots[4].dma_addr;
	emit_pit(&plat, &pit_widx, &pit);
	emit_valid_single_pd(&plat, &data, &pit_widx, 5U, 100U);
	g_sim.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_DL_BAT_STA2 / 4U] = 6U;
	g_sim.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_DL_FRGBAT_STA2 / 4U] = 20U;
	assert(mtk_dpmaif_data_rx_poll(&data, 0U, 32, &more) == 5);
	assert(!more);
	assert(data.rx.rx_packets == 1U && g_sim.gro_cnt == 1U);
	assert(data.rx.rx_errors == 5U && data.rx.rx_dropped == 0U);

	/* 1f. rx_skb_set_data & rx_skb_add_frag failures reclaim slots */
	g_sim.fail_rx_skb_set_data_rc = -ENOBUFS;
	emit_valid_single_pd(&plat, &data, &pit_widx, 6U, 64U);
	g_sim.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_DL_BAT_STA2 / 4U] = 7U;
	assert(mtk_dpmaif_data_rx_poll(&data, 0U, 32, &more) == 1);
	assert(!more && data.rx.rx_errors == 6U);
	g_sim.fail_rx_skb_set_data_rc = 0;

	g_sim.fail_rx_skb_add_frag_rc = -EINVAL;
	memset(&pit, 0, sizeof(pit));
	pit.packet_type = MTK_DPMAIF_PIT_PT_MSG;
	pit.msg.c_bit = 1U;
	emit_pit(&plat, &pit_widx, &pit);
	memset(&pit, 0, sizeof(pit));
	pit.packet_type = MTK_DPMAIF_PIT_PT_PD;
	pit.pd.c_bit = 1U;
	pit.pd.buffer_type = MTK_DPMAIF_BUF_NORMAL;
	pit.pd.buffer_id = 7U;
	pit.pd.data_len = 64U;
	pit.pd.data_addr = data.rx.bat.bat_slots[7].dma_addr;
	emit_pit(&plat, &pit_widx, &pit);
	memset(&pit, 0, sizeof(pit));
	pit.packet_type = MTK_DPMAIF_PIT_PT_PD;
	pit.pd.c_bit = 0U;
	pit.pd.buffer_type = MTK_DPMAIF_BUF_FRAG;
	pit.pd.buffer_id = 20U;
	pit.pd.data_len = 64U;
	pit.pd.data_addr = data.rx.frg.frg_slots[20].dma_addr;
	emit_pit(&plat, &pit_widx, &pit);
	g_sim.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_DL_BAT_STA2 / 4U] = 8U;
	g_sim.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_DL_FRGBAT_STA2 / 4U] = 21U;
	assert(mtk_dpmaif_data_rx_poll(&data, 0U, 32, &more) == 1);
	assert(!more && data.rx.rx_errors == 7U);
	g_sim.fail_rx_skb_add_frag_rc = 0;

	/* Invalid channel_id (8 replica, 22 out-of-range) */
	memset(&pit, 0, sizeof(pit));
	pit.packet_type = MTK_DPMAIF_PIT_PT_MSG;
	pit.msg.c_bit = 1U;
	pit.msg.channel_id = 8U;
	emit_pit(&plat, &pit_widx, &pit);
	memset(&pit, 0, sizeof(pit));
	pit.packet_type = MTK_DPMAIF_PIT_PT_PD;
	pit.pd.c_bit = 0U;
	pit.pd.buffer_id = 8U;
	pit.pd.data_len = 64U;
	pit.pd.data_addr = data.rx.bat.bat_slots[8].dma_addr;
	emit_pit(&plat, &pit_widx, &pit);

	g_sim.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_DL_BAT_STA2 / 4U] = 9U;

	assert(mtk_dpmaif_data_rx_poll(&data, 0U, 32, &more) == 1);
	assert(!more);
	assert(data.rx.rx_packets == 1U && g_sim.gro_cnt == 1U);
	assert(data.rx.rx_dropped == 1U && data.rx.rx_errors == 7U);
	for (i = 0U; i < g_sim.gro_cnt; i++)
		dev_kfree_skb_any(g_sim.gro_skbs[i]);
	g_sim.gro_cnt = 0U;

	/* Every single BAT[0..8] and FRG[0..20] must be marked done and refillable! */
	for (i = 0U; i < 9U; i++)
		assert(data.rx.bat.done_map[i] == 1U);
	for (i = 0U; i < 21U; i++)
		assert(data.rx.frg.done_map[i] == 1U);

	assert(mtk_dpmaif_data_refill_rx(&data) == 0);
	assert(data.rx.bat.ring.rel_idx == 9U && data.rx.bat.done_cnt == 0U);
	assert(data.rx.frg.ring.rel_idx == 21U && data.rx.frg.done_cnt == 0U);

	teardown_stack(&plat, &net, &data);
	assert_zero_leaks();

	/* 2. Frag PD when enable_frg == false must fail cleanly with zero NULL deref */
	sim_reset();
	pit_widx = 0U;
	setup_stack(&plat, &net, &data, 16U, 16U, false, false);
	memset(&pit, 0, sizeof(pit));
	pit.packet_type = MTK_DPMAIF_PIT_PT_MSG;
	pit.msg.c_bit = 1U;
	emit_pit(&plat, &pit_widx, &pit);
	memset(&pit, 0, sizeof(pit));
	pit.packet_type = MTK_DPMAIF_PIT_PT_PD;
	pit.pd.c_bit = 0U;
	pit.pd.buffer_type = MTK_DPMAIF_BUF_FRAG;
	pit.pd.buffer_id = 0U;
	pit.pd.data_len = 64U;
	emit_pit(&plat, &pit_widx, &pit);
	assert(mtk_dpmaif_data_rx_poll(&data, 0U, 8, &more) == 1);
	assert(data.rx.rx_errors == 1U && data.rx.rx_packets == 0U);
	teardown_stack(&plat, &net, &data);
	assert_zero_leaks();
}

static void test_rx_ring_wrap_pit_seq_wrap_and_overflow_guards(void)
{
	struct mtk_dpmaif_plat_state plat;
	struct mtk_dpmaif_net_state net;
	struct mtk_dpmaif_data_state data;
	struct mtk_dpmaif_plat_cfg pcfg;
	struct mtk_dpmaif_net_cfg ncfg;
	struct mtk_dpmaif_data_cfg dcfg;
	struct mtk_dpmaif_plat_ops pops = make_plat_ops();
	struct mtk_dpmaif_data_ops dops = make_data_ops(true);
	struct mtk_dpmaif_net_ops net_ops;
	static struct device dev = { "10014000.dpmaif" };
	struct mtk_dpmaif_pit_desc pit;
	u32 pit_widx = 0U, bat_ridx = 0U;
	bool more = false;
	int round, rc;

	sim_reset();
	mtk_dpmaif_plat_cfg_init_defaults(&pcfg);
	pcfg.md_bank0_base = 0xd0000000ULL;
	pcfg.dl_bat_entry_size = 16U;
	pcfg.dl_pit_entry_size = 32U;
	pcfg.ul_drb_entry_size = 16U;
	pcfg.poll_max_iters = 8U;
	assert(mtk_dpmaif_plat_probe_setup(&plat, &pcfg, &pops) == 0);
	assert(plat.pit_seq_end_rst == 0xa50000ffU);
	assert(plat.pit_seq_end_val ==
	       (0xa5000000U | MTK_DPMAIF_DL_PIT_SEQ_VALUE));
	assert(g_sim.regs[MTK_DPMAIF_WIN_PD_UL]
			 [MTK_DPMAIF_AO_DL_PIT_SEQ_END / 4U] ==
	       (0xa5000000U | MTK_DPMAIF_DL_PIT_SEQ_VALUE));

	mtk_dpmaif_net_cfg_init_defaults(&ncfg, &plat.cfg);
	ncfg.allow_tx = true;
	ncfg.napi_budget = 16U;
	mtk_dpmaif_data_cfg_init_defaults(&dcfg, &plat.cfg, &ncfg);
	/* Stress carry-over pit_remain_rel across polls with high thresholds */
	dcfg.bat_rel_thres = 8U;
	dcfg.pit_rel_thres = 20U;
	dcfg.pit_notify_batch = 24U;
	assert(mtk_dpmaif_data_init(&data, &plat, &net, true, true, &dcfg,
				    &dops) == 0);
	mtk_dpmaif_data_get_net_ops(&net_ops, &data);
	assert(mtk_dpmaif_net_register(&net, &dev, &plat, true, true, &ncfg,
				       &net_ops) == 0);
	assert(mtk_dpmaif_data_start(&data, true, true) == 0);
	assert((g_sim.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_PD_DL_BAT_INIT_CON1 / 4U] &
		MTK_DPMAIF_BAT_EN_MSK) != 0U);
	assert(g_sim.links[0]->netdev_ops->ndo_open(g_sim.links[0]) == 0);

	/* Run 1200 packets (2400 PITs -> 9+ pit_seq wraps at 251 + ring wraps) */
	for (round = 0; round < 1200; round++) {
		u16 bid = (u16)(bat_ridx % 16U);

		emit_valid_single_pd(&plat, &data, &pit_widx, bid, 80U);
		bat_ridx = (bat_ridx + 1U) % 16U;
		g_sim.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_DL_BAT_STA2 / 4U] =
			bat_ridx;

		if ((round % 5) == 4) {
			rc = mtk_dpmaif_data_rx_poll(&data, 0U, 16, &more);
			assert(rc == 5 && !more);
		}
		if (g_sim.gro_cnt > 0U) {
			for (u32 k = 0U; k < g_sim.gro_cnt; k++)
				dev_kfree_skb_any(g_sim.gro_skbs[k]);
			g_sim.gro_cnt = 0U;
		}
		if (g_sim.refill_sched_cnt > 0) {
			g_sim.refill_sched_cnt = 0;
			assert(mtk_dpmaif_data_refill_rx(&data) == 0);
		}
	}
	assert(data.rx.rx_packets == 1200U && data.rx.rx_errors == 0U);
	assert(data.rx.pit_seq_timeouts == 0U &&
	       data.rx.pit_seq_mismatches == 0U);
	assert(data.rx.pit_remain_rel < data.rx.pit_ring.size);

	/* Test partial RX packet split across two rx_poll() calls */
	memset(&pit, 0, sizeof(pit));
	pit.packet_type = MTK_DPMAIF_PIT_PT_MSG;
	pit.msg.c_bit = 1U;
	pit.msg.ip = MTK_DPMAIF_PIT_IP4;
	emit_pit(&plat, &pit_widx, &pit);
	memset(&pit, 0, sizeof(pit));
	pit.packet_type = MTK_DPMAIF_PIT_PT_PD;
	pit.pd.c_bit = 1U;
	pit.pd.buffer_type = MTK_DPMAIF_BUF_NORMAL;
	pit.pd.buffer_id = (u16)bat_ridx;
	pit.pd.data_len = 100U;
	pit.pd.data_addr = data.rx.bat.bat_slots[bat_ridx].dma_addr;
	emit_pit(&plat, &pit_widx, &pit);
	bat_ridx = (bat_ridx + 1U) % 16U;
	g_sim.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_DL_BAT_STA2 / 4U] = bat_ridx;

	rc = mtk_dpmaif_data_rx_poll(&data, 0U, 16, &more);
	assert(rc == 0 && !more && data.rx.asm_pkt.cur_skb != NULL);

	memset(&pit, 0, sizeof(pit));
	pit.packet_type = MTK_DPMAIF_PIT_PT_PD;
	pit.pd.c_bit = 0U;
	pit.pd.buffer_type = MTK_DPMAIF_BUF_FRAG;
	pit.pd.buffer_id = 0U;
	pit.pd.data_len = 100U;
	pit.pd.data_addr = data.rx.frg.frg_slots[0].dma_addr;
	emit_pit(&plat, &pit_widx, &pit);
	g_sim.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_DL_FRGBAT_STA2 / 4U] = 1U;

	rc = mtk_dpmaif_data_rx_poll(&data, 0U, 16, &more);
	assert(rc == 1 && !more && data.rx.asm_pkt.cur_skb == NULL);
	assert(g_sim.gro_cnt == 1U && g_sim.gro_skbs[0]->len == 200U);
	dev_kfree_skb_any(g_sim.gro_skbs[0]);
	g_sim.gro_cnt = 0U;

	/* Post-OOM low-watermark refill trigger: fail all allocs so done_cnt=0, free_slots>=thres */
	assert(mtk_dpmaif_data_refill_rx(&data) == 0);
	for (u32 k = 0U; k < 8U; k++) {
		emit_valid_single_pd(&plat, &data, &pit_widx,
				     (u16)((bat_ridx + k) % 16U), 64U);
	}
	bat_ridx = (bat_ridx + 8U) % 16U;
	g_sim.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_DL_BAT_STA2 / 4U] = bat_ridx;
	g_sim.refill_sched_cnt = 0;
	assert(mtk_dpmaif_data_rx_poll(&data, 0U, 16, &more) == 8);
	for (u32 k = 0U; k < g_sim.gro_cnt; k++)
		dev_kfree_skb_any(g_sim.gro_skbs[k]);
	g_sim.gro_cnt = 0U;
	assert(g_sim.refill_sched_cnt > 0);
	g_sim.fail_rx_skb_on_call = 1; /* fail on very first slot -> done_cnt=0, free_slots>=8 */
	assert(mtk_dpmaif_data_refill_rx(&data) == -ENOMEM);
	assert(data.rx.bat.done_cnt == 0U);
	g_sim.refill_sched_cnt = 0;
	assert(mtk_dpmaif_data_rx_poll(&data, 0U, 16, &more) == 0);
	assert(g_sim.refill_sched_cnt == 1); /* still triggered via free_slots! */
	assert(mtk_dpmaif_data_refill_rx(&data) == 0);

	/* NAPI transient pit_seq retry returns budget, permanent stops spinning */
	{
		u8 exp_seq = data.rx.expect_pit_seq;
		u8 bad_seq = (u8)((exp_seq + 1U) % MTK_DPMAIF_DL_PIT_SEQ_VALUE);
		u32 saved_pit_idx = data.rx.pit_ring.rd_idx;
		int saved_udelay, dl_mask_before;

		g_sim.pit_seq_err_calls = 0;
		g_sim.next_pit_seq = bad_seq;
		emit_valid_single_pd(&plat, &data, &pit_widx, (u16)bat_ridx, 64U);
		assert(net.rxq[0].napi.poll(&net.rxq[0].napi, 16) == 16);
		assert(data.rx.pit_seq_timeouts == 1U);
		assert(data.rx.pit_seq_mismatches == 0U);
		assert(!data.rx.pit_seq_stalled);
		assert(g_sim.pit_seq_err_calls == 1);
		assert(g_sim.last_err_pit_idx == saved_pit_idx);
		assert(g_sim.last_err_obs_seq == bad_seq);
		assert(g_sim.last_err_exp_seq == exp_seq);
		assert(g_sim.last_err_consec == 1U);

		for (u32 k = 2U; k < MTK_DPMAIF_DATA_PIT_SEQ_MAX_RETRY; k++)
			assert(net.rxq[0].napi.poll(&net.rxq[0].napi, 16) == 16);
		/* Retry cap: returns 0 (no budget spin), logs once more, masks IRQ */
		assert(mtk_dpmaif_plat_mask_dl_rx(&plat) == 0);
		dl_mask_before = (int)g_sim.regs[MTK_DPMAIF_WIN_AO_UL]
						[MTK_DPMAIF_AO_UL_APDL_L2TIMR0 / 4U];
		assert(net.rxq[0].napi.poll(&net.rxq[0].napi, 16) == 0);
		assert(data.rx.pit_seq_stalled);
		assert(data.rx.pit_seq_mismatches == 1U);
		assert(data.rx.rx_errors == 1U);
		assert(g_sim.pit_seq_err_calls == 2);
		assert(g_sim.last_err_consec == MTK_DPMAIF_DATA_PIT_SEQ_MAX_RETRY);
		assert((int)g_sim.regs[MTK_DPMAIF_WIN_AO_UL]
				      [MTK_DPMAIF_AO_UL_APDL_L2TIMR0 / 4U] ==
		       dl_mask_before);

		/* Subsequent poll while stalled skips busy-wait and log spam */
		saved_udelay = g_sim.udelay_calls;
		assert(net.rxq[0].napi.poll(&net.rxq[0].napi, 16) == 0);
		assert(g_sim.udelay_calls == saved_udelay);
		assert(g_sim.pit_seq_err_calls == 2);
		assert(data.rx.pit_seq_mismatches == 1U);
	}

	/* Bogus hw_pit_widx overlapping pit_remain_rel returns -ERANGE */
	if (data.rx.pit_remain_rel > 0U) {
		u32 bad_widx = data.rx.pit_ring.rel_idx;
		g_sim.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_DL_PIT_STA3 / 4U] =
			bad_widx;
		assert(mtk_dpmaif_data_rx_poll(&data, 0U, 16, &more) == -ERANGE);
	}

	teardown_stack(&plat, &net, &data);
	assert_zero_leaks();
}

static void test_tx_wrap_split_completion_and_multi_txq(void)
{
	struct mtk_dpmaif_plat_state plat;
	struct mtk_dpmaif_net_state net;
	struct mtk_dpmaif_data_state data;
	struct net_device *wwan0;
	struct sk_buff *skb;
	u32 hw_ridx = 0U;
	int i;

	sim_reset();
	setup_stack(&plat, &net, &data, 16U, 16U, true, false);
	wwan0 = g_sim.links[0];

	/* 1. Multi-frag TX wraparound across 16-entry DRB ring */
	for (i = 0; i < 20; i++) {
		/* 1 MSG + 3 PDs = 4 DRBs per packet */
		skb = make_tx_skb(100U, 2U, 100U, 0x45U, CHECKSUM_NONE, 0U);
		assert(wwan0->netdev_ops->ndo_start_xmit(skb, wwan0) ==
		       NETDEV_TX_OK);
		hw_ridx = (hw_ridx + 4U) % 16U;
		g_sim.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_UL_CH_STA(0) / 4U] =
			(hw_ridx * 2U) << 16;
		/* Split TX completion in the middle of a 4-DRB packet (budget=2) */
		assert(mtk_dpmaif_data_tx_done(&data, 0U, 2U) == -EAGAIN);
		assert(data.txq[0].tx_done_cnt == (u64)(i * 4 + 2));
		assert(mtk_dpmaif_data_tx_done(&data, 0U, 2U) == 0);
	}
	assert(data.txq[0].tx_packets == 20U);
	assert(data.txq[0].ring.wr_idx == data.txq[0].ring.rel_idx);

	/* 2. Multi-TXQ (txq 1..3) independent submission & completion */
	for (u8 q = 1U; q < MTK_DPMAIF_V3_TXQ_NUM; q++) {
		skb = make_tx_skb(80U, 1U, 80U, 0x60U, CHECKSUM_PARTIAL, 0U);
		assert(mtk_dpmaif_data_tx_submit(&data, 0U, q, skb) == 0);
		assert(data.txq[q].ring.wr_idx == 3U);
		g_sim.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_UL_CH_STA(q) / 4U] =
			(3U * 2U) << 16;
		assert(mtk_dpmaif_data_tx_done(&data, q, 16U) == 0);
		assert(data.txq[q].ring.rel_idx == 3U);
	}

	/* 3. tx_done error paths: budget==0, odd hw_ridx words */
	assert(mtk_dpmaif_data_tx_done(&data, 0U, 0U) == 0);
	g_sim.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_UL_CH_STA(0) / 4U] =
		(1U) << 16; /* odd words */
	assert(mtk_dpmaif_data_tx_done(&data, 0U, 8U) == -EINVAL);

	/* 4. stop() -> inert (-ENODEV) -> start() resume */
	mtk_dpmaif_data_stop(&data);
	skb = make_tx_skb(64U, 0U, 0U, 0x45U, CHECKSUM_NONE, 0U);
	assert(mtk_dpmaif_data_tx_submit(&data, 0U, 0U, skb) == -ENODEV);
	dev_kfree_skb_any(skb);
	assert(mtk_dpmaif_data_tx_done(&data, 0U, 8U) == -ENODEV);
	assert(mtk_dpmaif_data_refill_rx(&data) == -ENODEV);
	assert(mtk_dpmaif_data_start(&data, true, true) == 0);

	/* 5. Teardown with simultaneous partial RX + unrefilled BAT + in-flight TX */
	{
		struct mtk_dpmaif_pit_desc pit;
		u32 pit_widx = data.rx.pit_ring.wr_idx;

		memset(&pit, 0, sizeof(pit));
		pit.packet_type = MTK_DPMAIF_PIT_PT_MSG;
		pit.msg.c_bit = 1U;
		emit_pit(&plat, &pit_widx, &pit);
		memset(&pit, 0, sizeof(pit));
		pit.packet_type = MTK_DPMAIF_PIT_PT_PD;
		pit.pd.c_bit = 1U;
		pit.pd.buffer_id = (u16)data.rx.bat.ring.rel_idx;
		pit.pd.data_len = 64U;
		pit.pd.data_addr =
			data.rx.bat.bat_slots[data.rx.bat.ring.rel_idx].dma_addr;
		emit_pit(&plat, &pit_widx, &pit);
		bool more = false;
		assert(mtk_dpmaif_data_rx_poll(&data, 0U, 8, &more) == 0);
		assert(data.rx.asm_pkt.cur_skb != NULL);

		skb = make_tx_skb(64U, 1U, 64U, 0x45U, CHECKSUM_NONE, 0U);
		assert(wwan0->netdev_ops->ndo_start_xmit(skb, wwan0) ==
		       NETDEV_TX_OK);
	}

	teardown_stack(&plat, &net, &data);
	assert_zero_leaks();
}

#ifdef SIM_PTHREAD
#include <sched.h>
struct race_ctx {
	struct mtk_dpmaif_plat_state *plat;
	struct mtk_dpmaif_net_state *net;
	struct mtk_dpmaif_data_state *data;
	struct net_device *wwan0;
	int tx_done_stop;
	int rx_stop;
};

static void *tx_producer_thread(void *arg)
{
	struct race_ctx *rc = arg;
	int sent = 0;

	while (sent < 400) {
		struct sk_buff *skb = make_tx_skb(80U, (u32)(sent & 3), 64U,
						  0x45U, CHECKSUM_PARTIAL, 0U);
		netdev_tx_t r = rc->wwan0->netdev_ops->ndo_start_xmit(skb,
								      rc->wwan0);
		if (r == NETDEV_TX_OK) {
			sent++;
		} else {
			dev_kfree_skb_any(skb);
			sched_yield();
		}
	}
	__atomic_store_n(&rc->tx_done_stop, 1, __ATOMIC_SEQ_CST);
	return NULL;
}

static void *tx_consumer_thread(void *arg)
{
	struct race_ctx *rc = arg;

	for (;;) {
		unsigned long flags;
		u32 wr_idx;
		int done_stop = __atomic_load_n(&rc->tx_done_stop,
						__ATOMIC_SEQ_CST);

		spin_lock_irqsave(&rc->data->txq[0].lock, flags);
		wr_idx = rc->data->txq[0].ring.wr_idx;
		spin_unlock_irqrestore(&rc->data->txq[0].lock, flags);

		SIM_LOCK();
		g_sim.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_UL_CH_STA(0) / 4U] =
			(wr_idx * 2U) << 16;
		SIM_UNLOCK();

		(void)mtk_dpmaif_data_tx_done(rc->data, 0U, 16U);

		if (done_stop) {
			spin_lock_irqsave(&rc->data->txq[0].lock, flags);
			wr_idx = rc->data->txq[0].ring.wr_idx;
			u32 rel_idx = rc->data->txq[0].ring.rel_idx;
			spin_unlock_irqrestore(&rc->data->txq[0].lock, flags);
			if (wr_idx == rel_idx)
				break;
		}
		sched_yield();
	}
	return NULL;
}

static void *rx_refill_thread(void *arg)
{
	struct race_ctx *rc = arg;

	while (!__atomic_load_n(&rc->rx_stop, __ATOMIC_SEQ_CST)) {
		int err = mtk_dpmaif_data_refill_rx(rc->data);
		assert(err == 0 || err == -EBUSY || err == -ENOMEM);
		sched_yield();
	}
	return NULL;
}

static void test_concurrent_tx_stop_wake_and_rx_refill_races(void)
{
	struct mtk_dpmaif_plat_state plat;
	struct mtk_dpmaif_net_state net;
	struct mtk_dpmaif_data_state data;
	struct race_ctx rc;
	pthread_t t_tx_prod, t_tx_cons, t_refill1, t_refill2;
	u32 pit_widx = 0U, bat_ridx = 0U;

	sim_reset();
	setup_stack(&plat, &net, &data, 32U, 32U, true, true);
	memset(&rc, 0, sizeof(rc));
	rc.plat = &plat;
	rc.net = &net;
	rc.data = &data;
	rc.wwan0 = g_sim.links[0];

	/* Run concurrent TX submit + TX done alongside concurrent RX + 2 refillers */
	assert(pthread_create(&t_tx_prod, NULL, tx_producer_thread, &rc) == 0);
	assert(pthread_create(&t_tx_cons, NULL, tx_consumer_thread, &rc) == 0);
	assert(pthread_create(&t_refill1, NULL, rx_refill_thread, &rc) == 0);
	assert(pthread_create(&t_refill2, NULL, rx_refill_thread, &rc) == 0);

	for (int i = 0; i < 120; i++) {
		u16 bid;
		unsigned long flags;
		bool has_slot;
		bool more = false;

		u32 in_use = 0U, consumed_hw = 0U;

		spin_lock_irqsave(&data.rx.bat.lock, flags);
		bid = (u16)bat_ridx;
		has_slot = (mtk_dpmaif_ring_readable(32U,
						     data.rx.bat.ring.rel_idx,
						     data.rx.bat.ring.wr_idx,
						     &in_use) == 0 &&
			    mtk_dpmaif_ring_readable(32U,
						     data.rx.bat.ring.rel_idx,
						     bat_ridx,
						     &consumed_hw) == 0 &&
			    consumed_hw < in_use &&
			    data.rx.bat.bat_slots[bid].skb != NULL &&
			    !data.rx.bat.done_map[bid]);
		spin_unlock_irqrestore(&data.rx.bat.lock, flags);

		if (has_slot) {
			emit_valid_single_pd(&plat, &data, &pit_widx, bid, 80U);
			bat_ridx = (bat_ridx + 1U) % 32U;
			SIM_LOCK();
			g_sim.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_DL_BAT_STA2 / 4U] =
				bat_ridx;
			SIM_UNLOCK();
		}
		(void)mtk_dpmaif_data_rx_poll(&data, 0U, 8, &more);
		struct sk_buff *to_free[SIM_MAX_GRO];
		u32 free_n;
		SIM_LOCK();
		free_n = g_sim.gro_cnt;
		for (u32 k = 0U; k < free_n; k++)
			to_free[k] = g_sim.gro_skbs[k];
		g_sim.gro_cnt = 0U;
		SIM_UNLOCK();
		for (u32 k = 0U; k < free_n; k++)
			dev_kfree_skb_any(to_free[k]);
		sched_yield();
	}

	__atomic_store_n(&rc.rx_stop, 1, __ATOMIC_SEQ_CST);
	assert(pthread_join(t_tx_prod, NULL) == 0);
	assert(pthread_join(t_tx_cons, NULL) == 0);
	assert(pthread_join(t_refill1, NULL) == 0);
	assert(pthread_join(t_refill2, NULL) == 0);

	/* After draining all TX packets, queue MUST NOT remain deadlocked stopped! */
	assert(data.txq[0].tx_packets == 400U);
	assert(data.txq[0].ring.wr_idx == data.txq[0].ring.rel_idx);
	assert(!net.txq[0].stopped && !rc.wwan0->_tx[0].stopped);

	teardown_stack(&plat, &net, &data);
	assert_zero_leaks();
}
#endif

static void test_unprogrammed_pit_seq_end_stalls_safely_and_recovers(void)
{
	struct mtk_dpmaif_plat_state plat;
	struct mtk_dpmaif_net_state net;
	struct mtk_dpmaif_data_state data;
	u32 pit_widx = 0U, bat_ridx = 0U;
	int round, saved_udelay, rc;
	bool more = false;
	u8 *slot;
	struct mtk_dpmaif_pit_desc pit;

	sim_reset();
	setup_stack(&plat, &net, &data, 32U, 32U, true, false);

	/* Simulate HW ignoring SEQ_END write (stays at reset 0xff) */
	g_sim.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_DL_PIT_SEQ_END / 4U] =
		0x000000ffU;

	/* First 125 packets (PIT 0..249) succeed */
	for (round = 0; round < 125; round++) {
		u16 bid = (u16)(bat_ridx % 32U);

		emit_valid_single_pd(&plat, &data, &pit_widx, bid, 80U);
		bat_ridx = (bat_ridx + 1U) % 32U;
		g_sim.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_DL_BAT_STA2 / 4U] =
			bat_ridx;
		rc = mtk_dpmaif_data_rx_poll(&data, 0U, 16, &more);
		assert(rc == 1 && !more);
		for (u32 k = 0U; k < g_sim.gro_cnt; k++)
			dev_kfree_skb_any(g_sim.gro_skbs[k]);
		g_sim.gro_cnt = 0U;
		(void)mtk_dpmaif_data_refill_rx(&data);
	}
	assert(data.rx.rx_packets == 125U && data.rx.pit_seq_mismatches == 0U);
	assert(data.rx.expect_pit_seq == 250U);

	/* Packet #126: MSG has seq=250 (matches), PD has seq=251 != expect=0 */
	emit_valid_single_pd(&plat, &data, &pit_widx, (u16)(bat_ridx % 32U), 80U);
	bat_ridx = (bat_ridx + 1U) % 32U;
	g_sim.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_DL_BAT_STA2 / 4U] =
		bat_ridx;

	g_sim.pit_seq_err_calls = 0;
	for (u32 k = 1U; k < MTK_DPMAIF_DATA_PIT_SEQ_MAX_RETRY; k++)
		assert(net.rxq[0].napi.poll(&net.rxq[0].napi, 16) == 16);
	assert(net.rxq[0].napi.poll(&net.rxq[0].napi, 16) == 0);
	assert(data.rx.rx_packets == 125U);
	assert(data.rx.pit_seq_stalled && data.rx.pit_seq_mismatches == 1U);
	assert(data.rx.last_pit_seq_obs == 251U && data.rx.last_pit_seq_exp == 0U);
	assert(g_sim.last_err_obs_seq == 251U && g_sim.last_err_exp_seq == 0U);
	assert(g_sim.pit_seq_err_calls == 2);

	saved_udelay = g_sim.udelay_calls;
	assert(net.rxq[0].napi.poll(&net.rxq[0].napi, 16) == 0);
	assert(g_sim.udelay_calls == saved_udelay);

	/* If the entry at rd_idx later arrives with seq=0, RX recovers cleanly */
	slot = (u8 *)plat.pit_buf.va +
	       (size_t)data.rx.pit_ring.rd_idx * MTK_DPMAIF_DL_PIT_SIZE;
	assert(mtk_dpmaif_parse_pit(slot, MTK_DPMAIF_DL_PIT_SIZE, &pit) == 0);
	assert(pit.packet_type == MTK_DPMAIF_PIT_PT_PD);
	pit.pd.pit_seq = 0U;
	assert(mtk_dpmaif_pack_pit(&pit, slot, MTK_DPMAIF_DL_PIT_SIZE) == 0);
	rc = mtk_dpmaif_data_rx_poll(&data, 0U, 16, &more);
	assert(rc == 1 && !more);
	assert(data.rx.rx_packets == 126U && !data.rx.pit_seq_stalled);
	assert(data.rx.pit_seq_consec_tmo == 0U);

	teardown_stack(&plat, &net, &data);
	assert_zero_leaks();
}

int main(void)
{
	test_guards_inert_and_cfg_bounds();
	test_rx_reassembly_bounds_and_refill();
	test_tx_framing_bounds_and_completion();
	test_error_unwinding_and_rollback();
	test_malformed_rx_reclaims_slots_and_no_stall();
	test_rx_ring_wrap_pit_seq_wrap_and_overflow_guards();
	test_unprogrammed_pit_seq_end_stalls_safely_and_recovers();
	test_tx_wrap_split_completion_and_multi_txq();
#ifdef SIM_PTHREAD
	test_concurrent_tx_stop_wake_and_rx_refill_races();
#endif
	printf("test_mtk_dpmaif_data C harness: ALL OK\n");
	return 0;
}
"""


class TestMtkDpmaifData(unittest.TestCase):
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
                f"-I{DATA_C.parent}",
                str(DESC_C),
                str(PLAT_C),
                str(NET_C),
                str(DATA_C),
                str(harness_c),
                "-o",
                str(bin_path),
            ]
            res = subprocess.run(cmd, capture_output=True, text=True, check=False)
            self.assertEqual(res.returncode, 0, msg=res.stderr)

            run = subprocess.run([str(bin_path)], capture_output=True, text=True, check=False)
            self.assertEqual(run.returncode, 0, msg=run.stdout + run.stderr)
            self.assertIn("ALL OK", run.stdout)

            san_bin = tdir / "harness_san_pthread"
            san_cmd = [
                cc,
                "-Wall",
                "-Wextra",
                "-Werror",
                "-std=gnu11",
                "-DSIM_PTHREAD",
                "-pthread",
                "-fsanitize=address,undefined",
                f"-I{inc_dir}",
                f"-I{DATA_C.parent}",
                str(DESC_C),
                str(PLAT_C),
                str(NET_C),
                str(DATA_C),
                str(harness_c),
                "-o",
                str(san_bin),
            ]
            sres = subprocess.run(san_cmd, capture_output=True, text=True, check=False)
            self.assertEqual(sres.returncode, 0, msg=sres.stderr)

            srun = subprocess.run([str(san_bin)], capture_output=True, text=True, check=False)
            self.assertEqual(srun.returncode, 0, msg=srun.stdout + srun.stderr)
            self.assertIn("ALL OK", srun.stdout)

    def test_kconfig_makefile_defconfig_and_guards(self) -> None:
        kconfig_text = KCONFIG.read_text()
        m_data = re.search(
            r"config MTK_DPMAIF_DATA\b(?P<body>.*?)(?=\nconfig |\nendmenu|\Z)",
            kconfig_text,
            re.S,
        )
        self.assertIsNotNone(m_data)
        body = m_data.group("body")
        self.assertRegex(body, r"\bdefault\s+n\b")
        self.assertRegex(body, r"\bdepends on\s+MTK_DPMAIF_NET\b")

        m_boot = re.search(
            r"config MTK_MD1_BOOT\b(?P<body>.*?)(?=\nconfig |\nendmenu|\Z)",
            kconfig_text,
            re.S,
        )
        self.assertIsNotNone(m_boot)
        boot_kcfg = m_boot.group("body")
        self.assertRegex(boot_kcfg, r"\bdefault\s+n\b")
        self.assertRegex(boot_kcfg, r"\bselect\s+MTK_DPMAIF_DATA\b")

        makefile_text = MAKEFILE.read_text()
        self.assertIn("obj-$(CONFIG_MTK_DPMAIF_DATA) += mtk-dpmaif-data.o", makefile_text)

        defconfig_text = DEFCONFIG.read_text()
        self.assertNotIn("CONFIG_MTK_DPMAIF_DATA=y", defconfig_text)
        self.assertNotIn("CONFIG_MTK_DPMAIF_DATA=m", defconfig_text)
        self.assertNotIn("CONFIG_MTK_MD1_BOOT=y", defconfig_text)
        self.assertNotIn("CONFIG_MTK_MD1_BOOT=m", defconfig_text)

        data_src = DATA_C.read_text()
        self.assertIn("if (!allow_md1_release_guard || !allow_dpmaif_probe_guard)", data_src)
        self.assertIn("if (!plat->hw_initialized)", data_src)
        for forbidden in (
            r"\bioremap\s*\(",
            r"\bof_iomap\s*\(",
            r"\bwritel\s*\(",
            r"\breadl\s*\(",
            r"\brequest_irq\s*\(",
            r"\barm_smccc_smc\s*\(",
            r"\bdma_alloc_\w*\s*\(",
        ):
            self.assertIsNone(re.search(forbidden, data_src), msg=forbidden)

        boot_src = MD1_BOOT_C.read_text()
        setup_data_body = boot_src.split("mtk_md1_setup_dpmaif_data(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("if (!allow_md1_release || !allow_dpmaif_probe)", setup_data_body)
        self.assertIn("return -EPERM;", setup_data_body)
        self.assertIn("!ctx->dpmaif_active || !ctx->dpmaif.hw_initialized", setup_data_body)
        self.assertIn("return -ENODEV;", setup_data_body)

        td_body = boot_src.split("mtk_md1_teardown_dpmaif(", 1)[1].split("\n}\n", 1)[0]
        p_net = td_body.find("mtk_md1_teardown_dpmaif_net")
        p_data = td_body.find("mtk_md1_teardown_dpmaif_data")
        p_plat = td_body.find("mtk_dpmaif_plat_teardown")
        self.assertGreater(p_data, p_net)
        self.assertGreater(p_plat, p_data)


if __name__ == "__main__":
    unittest.main()
