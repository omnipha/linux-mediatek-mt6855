#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Synthetic host unit tests for mtk_fm_stp_probe (#89).

Compiles drivers/soc/mediatek/mtk_fm_stp_probe.c directly against minimal
<linux/*.h> shims in a temporary directory with -Wall -Wextra -Werror (and
ASan/UBSan when supported by the host compiler) and exercises:
- Kconfig/Makefile/defconfig/build-script default-off guards
- Read-only STP command framing (0x03 FM reg read, 0x18 host reg read)
- Exhaustive read-only enforcement (blocking 0x04, 0x19, and all non-RO opcodes)
- power_on=0 complete no-op (zero WMT/STP/hardware calls, zero allocations)
- power_on=1 lifecycle, single TX limit, RX draining/hex formatting, reset wakeup
- Complete error unwinding across every failure point (including wmt_func_off=0)

NOTE: Host-side verification with synthetic fixtures only. Zero hardware access.
"""

from __future__ import annotations

import ctypes
import errno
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
DRIVER_C = REPO_ROOT / "drivers/soc/mediatek/mtk_fm_stp_probe.c"
DRIVER_H = REPO_ROOT / "drivers/soc/mediatek/mtk_fm_stp_probe.h"
KCONFIG = REPO_ROOT / "drivers/soc/mediatek/Kconfig"
MAKEFILE = REPO_ROOT / "drivers/soc/mediatek/Makefile"
DEFCONFIG = REPO_ROOT / "arch/arm64/configs/omnipha_mt6855_defconfig"
BUILD_SH = REPO_ROOT / "scripts/build-mt6855-wifi.sh"

RAW_BYTES = 64
HEX_BUF_SIZE = RAW_BYTES * 3


def _find_compiler() -> str | None:
    for cc in ("clang", "gcc"):
        path = shutil.which(cc)
        if path:
            return path
    return None


def _write_shims(inc_dir: Path) -> None:
    linux_dir = inc_dir / "linux"
    linux_dir.mkdir(parents=True, exist_ok=True)

    (linux_dir / "types.h").write_text(
        """#ifndef _SHIM_LINUX_TYPES_H
#define _SHIM_LINUX_TYPES_H
#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef uint16_t __le16;
typedef uint32_t __le32;
#ifndef U32_MAX
#define U32_MAX UINT32_MAX
#endif
#ifndef U64_MAX
#define U64_MAX UINT64_MAX
#endif
#ifndef __rcu
#define __rcu
#endif
#endif
"""
    )
    (linux_dir / "errno.h").write_text(
        """#ifndef _SHIM_LINUX_ERRNO_H
#define _SHIM_LINUX_ERRNO_H
#define EPERM 1
#define EIO 5
#define ENOMEM 12
#define EBUSY 16
#define EINVAL 22
#define ENOSPC 28
#endif
"""
    )
    (linux_dir / "atomic.h").write_text(
        """#ifndef _SHIM_LINUX_ATOMIC_H
#define _SHIM_LINUX_ATOMIC_H
typedef struct { volatile int counter; } atomic_t;
static inline int atomic_read(const atomic_t *v) { return v->counter; }
static inline void atomic_set(atomic_t *v, int i) { v->counter = i; }
#endif
"""
    )
    (linux_dir / "completion.h").write_text(
        """#ifndef _SHIM_LINUX_COMPLETION_H
#define _SHIM_LINUX_COMPLETION_H
struct completion { unsigned int done; };
static inline void init_completion(struct completion *x) { x->done = 0; }
static inline void complete(struct completion *x) { x->done++; }
static inline unsigned long wait_for_completion_timeout(struct completion *x,
                                                        unsigned long timeout)
{
    (void)timeout;
    return x->done ? 1UL : 0UL;
}
#endif
"""
    )
    (linux_dir / "jiffies.h").write_text(
        """#ifndef _SHIM_LINUX_JIFFIES_H
#define _SHIM_LINUX_JIFFIES_H
static inline unsigned long msecs_to_jiffies(const unsigned int m) { return m; }
#endif
"""
    )
    (linux_dir / "kernel.h").write_text(
        """#ifndef _SHIM_LINUX_KERNEL_H
#define _SHIM_LINUX_KERNEL_H
#include <stddef.h>
#ifndef container_of
#define container_of(ptr, type, member) \
    ((type *)((char *)(ptr) - offsetof(type, member)))
#endif
#endif
"""
    )
    (linux_dir / "module.h").write_text(
        """#ifndef _SHIM_LINUX_MODULE_H
#define _SHIM_LINUX_MODULE_H
#define __init
#define __exit
#define module_init(x) int shim_call_init(void) { return x(); }
#define module_exit(x) void shim_call_exit(void) { x(); }
#define module_param(name, type, perm)
#define MODULE_PARM_DESC(name, desc)
#define MODULE_SOFTDEP(dep)
#define MODULE_DESCRIPTION(desc)
#define MODULE_LICENSE(lic)
#endif
"""
    )
    (linux_dir / "printk.h").write_text(
        """#ifndef _SHIM_LINUX_PRINTK_H
#define _SHIM_LINUX_PRINTK_H
static inline int shim_no_printk(const char *fmt, ...) { (void)fmt; return 0; }
#define pr_info shim_no_printk
#define pr_warn shim_no_printk
#define pr_err shim_no_printk
#endif
"""
    )
    (linux_dir / "rcupdate.h").write_text(
        """#ifndef _SHIM_LINUX_RCUPDATE_H
#define _SHIM_LINUX_RCUPDATE_H
static inline void rcu_read_lock(void) {}
static inline void rcu_read_unlock(void) {}
static inline void synchronize_rcu(void) {}
#define rcu_dereference(p) (p)
#define rcu_assign_pointer(p, v) ((p) = (v))
#endif
"""
    )
    (linux_dir / "slab.h").write_text(
        """#ifndef _SHIM_LINUX_SLAB_H
#define _SHIM_LINUX_SLAB_H
#include <stddef.h>
#define GFP_KERNEL 0
extern void *shim_kzalloc(size_t sz);
extern void shim_kfree(void *p);
#define kzalloc_obj(P, gfp) ((typeof(&(P)))shim_kzalloc(sizeof(P)))
#define kfree(p) shim_kfree(p)
#endif
"""
    )
    (linux_dir / "spinlock.h").write_text(
        """#ifndef _SHIM_LINUX_SPINLOCK_H
#define _SHIM_LINUX_SPINLOCK_H
typedef struct { int locked; } spinlock_t;
static inline void spin_lock_init(spinlock_t *l) { l->locked = 0; }
#define spin_lock_irqsave(l, flags) do { (void)(l); (flags) = 0; } while (0)
#define spin_unlock_irqrestore(l, flags) do { (void)(l); (void)(flags); } while (0)
#endif
"""
    )
    (linux_dir / "string.h").write_text(
        """#ifndef _SHIM_LINUX_STRING_H
#define _SHIM_LINUX_STRING_H
#include <string.h>
static inline size_t strscpy(char *dst, const char *src, size_t size)
{
    size_t i = 0;
    if (!size)
        return 0;
    while (i + 1 < size && src[i]) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\\0';
    return i;
}
#endif
"""
    )
    (linux_dir / "unaligned.h").write_text(
        """#ifndef _SHIM_LINUX_UNALIGNED_H
#define _SHIM_LINUX_UNALIGNED_H
#include <stdint.h>
#include <string.h>
static inline uint16_t get_unaligned_le16(const void *p)
{
    const uint8_t *b = (const uint8_t *)p;
    return (uint16_t)b[0] | ((uint16_t)b[1] << 8);
}
static inline void put_unaligned_le16(uint16_t val, void *p)
{
    uint8_t *b = (uint8_t *)p;
    b[0] = (uint8_t)(val & 0xffU);
    b[1] = (uint8_t)((val >> 8) & 0xffU);
}
static inline void put_unaligned_le32(uint32_t val, void *p)
{
    uint8_t *b = (uint8_t *)p;
    b[0] = (uint8_t)(val & 0xffU);
    b[1] = (uint8_t)((val >> 8) & 0xffU);
    b[2] = (uint8_t)((val >> 16) & 0xffU);
    b[3] = (uint8_t)((val >> 24) & 0xffU);
}
#endif
"""
    )
    (linux_dir / "workqueue.h").write_text(
        """#ifndef _SHIM_LINUX_WORKQUEUE_H
#define _SHIM_LINUX_WORKQUEUE_H
struct work_struct;
typedef void (*work_func_t)(struct work_struct *work);
struct work_struct { work_func_t func; };
#define INIT_WORK(w, fn) do { (w)->func = (fn); } while (0)
static inline bool schedule_work(struct work_struct *w) { (void)w; return true; }
static inline bool cancel_work_sync(struct work_struct *w) { (void)w; return false; }
#endif
"""
    )


C_HARNESS = r"""
#include <linux/atomic.h>
#include <linux/completion.h>
#include <linux/errno.h>
#include <linux/spinlock.h>
#include <linux/types.h>
#include <linux/workqueue.h>
#include <stdlib.h>
#include <string.h>

#include "mtk_fm_stp_probe.h"

struct sim_state {
    int alloc_balance;
    int fail_alloc;

    int wmt_msgcb_reg_ret;
    int wmt_msgcb_unreg_ret;
    int stp_reg_event_ret;
    int wmt_func_on_ret;
    int wmt_func_off_ret;
    int stp_is_ready_ret;
    int stp_send_data_ret;

    int wmt_msgcb_reg_calls;
    int wmt_msgcb_unreg_calls;
    int stp_reg_event_calls;
    int stp_unreg_event_calls;
    int wmt_func_on_calls;
    int wmt_func_off_calls;
    int stp_is_ready_calls;
    int stp_send_data_calls;
    int stp_receive_data_calls;
    int stp_is_rxqueue_empty_calls;
    int sync_rcu_calls;
    int cancel_work_calls;
    int schedule_work_calls;
    int wait_calls;

    int last_wmt_reg_type;
    int last_wmt_unreg_type;
    int last_stp_reg_type;
    int last_wmt_on_type;
    int last_wmt_off_type;
    unsigned char last_tx_type;
    unsigned int last_tx_len;
    uint8_t last_tx_buf[16];
    unsigned int last_wait_ms;

    int trigger_reset_in_func_on;
    int trigger_reset_in_wait;
    int deliver_rx_in_wait;
    size_t rx_chunk_count;
    size_t rx_chunk_idx;
    size_t rx_chunk_lens[4];
    uint8_t rx_chunks[4][64];

    mtk_wmt_msg_cb_t saved_wmt_cb;
    mtk_stp_event_cb_t saved_stp_cb;
};

static struct sim_state g_sim;

void *shim_kzalloc(size_t sz)
{
    void *p;
    if (g_sim.fail_alloc)
        return NULL;
    p = calloc(1, sz);
    if (p)
        g_sim.alloc_balance++;
    return p;
}

void shim_kfree(void *p)
{
    if (!p)
        return;
    g_sim.alloc_balance--;
    free(p);
}

/* Satisfy mtk_fm_stp_hw_ops references; track calls if ever unexpectedly invoked */
extern int shim_call_init(void);
extern void shim_call_exit(void);
int mtk_wcn_wmt_func_on(int type) { (void)type; g_sim.wmt_func_on_calls++; return 0; }
int mtk_wcn_wmt_func_off(int type) { (void)type; g_sim.wmt_func_off_calls++; return 0; }
int mtk_wcn_wmt_msgcb_reg(int type, mtk_wmt_msg_cb_t cb)
{ (void)type; (void)cb; g_sim.wmt_msgcb_reg_calls++; return 0; }
int mtk_wcn_wmt_msgcb_unreg(int type) { (void)type; g_sim.wmt_msgcb_unreg_calls++; return 0; }
int mtk_wcn_stp_is_ready(void) { g_sim.stp_is_ready_calls++; return 0; }
int mtk_wcn_stp_send_data(const unsigned char *buf, unsigned int len, unsigned char type)
{ (void)buf; (void)len; (void)type; g_sim.stp_send_data_calls++; return -EIO; }
int mtk_wcn_stp_receive_data(unsigned char *buf, unsigned int len, unsigned char type)
{ (void)buf; (void)len; (void)type; g_sim.stp_receive_data_calls++; return 0; }
int mtk_wcn_stp_is_rxqueue_empty(unsigned char type)
{ (void)type; g_sim.stp_is_rxqueue_empty_calls++; return 1; }
int mtk_wcn_stp_register_event_cb(int type, mtk_stp_event_cb_t cb)
{ (void)type; (void)cb; g_sim.stp_reg_event_calls++; return -EIO; }

int harness_call_module_init_exit_default(void)
{
    int rc = shim_call_init();
    shim_call_exit();
    return rc;
}

static int sim_wmt_msgcb_reg(int type, mtk_wmt_msg_cb_t cb)
{
    g_sim.wmt_msgcb_reg_calls++;
    g_sim.last_wmt_reg_type = type;
    if (g_sim.wmt_msgcb_reg_ret)
        g_sim.saved_wmt_cb = cb;
    return g_sim.wmt_msgcb_reg_ret;
}

static int sim_wmt_msgcb_unreg(int type)
{
    g_sim.wmt_msgcb_unreg_calls++;
    g_sim.last_wmt_unreg_type = type;
    g_sim.saved_wmt_cb = NULL;
    return g_sim.wmt_msgcb_unreg_ret;
}

static int sim_stp_register_event_cb(int type, mtk_stp_event_cb_t cb)
{
    g_sim.last_stp_reg_type = type;
    if (cb)
        g_sim.stp_reg_event_calls++;
    else
        g_sim.stp_unreg_event_calls++;
    if (g_sim.stp_reg_event_ret >= 0 || !cb)
        g_sim.saved_stp_cb = cb;
    return cb ? g_sim.stp_reg_event_ret : 0;
}

static int sim_wmt_func_on(int type)
{
    g_sim.wmt_func_on_calls++;
    g_sim.last_wmt_on_type = type;
    if (g_sim.trigger_reset_in_func_on && g_sim.saved_wmt_cb) {
        unsigned int rst = WMTRSTMSG_RESET_START;
        g_sim.saved_wmt_cb(WMTDRV_TYPE_WMT_SRC, type, WMTMSG_TYPE_RESET,
                           &rst, sizeof(rst));
    }
    return g_sim.wmt_func_on_ret;
}

static int sim_wmt_func_off(int type)
{
    g_sim.wmt_func_off_calls++;
    g_sim.last_wmt_off_type = type;
    return g_sim.wmt_func_off_ret;
}

static int sim_stp_is_ready(void)
{
    g_sim.stp_is_ready_calls++;
    return g_sim.stp_is_ready_ret;
}

static int sim_stp_send_data(const unsigned char *buf, unsigned int len,
                             unsigned char type)
{
    g_sim.stp_send_data_calls++;
    g_sim.last_tx_type = type;
    g_sim.last_tx_len = len;
    if (buf && len <= sizeof(g_sim.last_tx_buf))
        memcpy(g_sim.last_tx_buf, buf, len);
    if (g_sim.stp_send_data_ret == 0x7fffffff)
        return (int)len;
    return g_sim.stp_send_data_ret;
}

static int sim_stp_is_rxqueue_empty(unsigned char type)
{
    (void)type;
    g_sim.stp_is_rxqueue_empty_calls++;
    return g_sim.rx_chunk_idx >= g_sim.rx_chunk_count ? 1 : 0;
}

static int sim_stp_receive_data(unsigned char *buf, unsigned int len,
                                unsigned char type)
{
    size_t n;
    (void)type;
    g_sim.stp_receive_data_calls++;
    if (g_sim.rx_chunk_idx >= g_sim.rx_chunk_count)
        return 0;
    n = g_sim.rx_chunk_lens[g_sim.rx_chunk_idx];
    if (n > len)
        n = len;
    memcpy(buf, g_sim.rx_chunks[g_sim.rx_chunk_idx], n);
    g_sim.rx_chunk_idx++;
    return (int)n;
}

static void sim_sync_rcu(void)
{
    g_sim.sync_rcu_calls++;
}

static void sim_cancel_rx_work(struct work_struct *work)
{
    (void)work;
    g_sim.cancel_work_calls++;
}

static struct work_struct *g_last_scheduled_work;

static void sim_schedule_rx_work(struct work_struct *work)
{
    g_sim.schedule_work_calls++;
    g_last_scheduled_work = work;
}

static unsigned long sim_wait_for_done(struct completion *done,
                                       unsigned int wait_ms)
{
    g_sim.wait_calls++;
    g_sim.last_wait_ms = wait_ms;
    if (g_sim.trigger_reset_in_wait && g_sim.saved_wmt_cb) {
        unsigned int rst = WMTRSTMSG_RESET_START;
        g_sim.saved_wmt_cb(4, WMTDRV_TYPE_FM, WMTMSG_TYPE_RESET,
                           &rst, sizeof(rst));
        return done->done ? 1UL : 0UL;
    }
    if (g_sim.deliver_rx_in_wait && g_sim.saved_stp_cb) {
        g_sim.saved_stp_cb();
        if (g_last_scheduled_work && g_last_scheduled_work->func)
            g_last_scheduled_work->func(g_last_scheduled_work);
        return done->done ? 1UL : 0UL;
    }
    return 0UL;
}

static const struct mtk_fm_stp_ops g_sim_ops = {
    .wmt_msgcb_reg = sim_wmt_msgcb_reg,
    .wmt_msgcb_unreg = sim_wmt_msgcb_unreg,
    .stp_register_event_cb = sim_stp_register_event_cb,
    .wmt_func_on = sim_wmt_func_on,
    .wmt_func_off = sim_wmt_func_off,
    .stp_is_ready = sim_stp_is_ready,
    .stp_send_data = sim_stp_send_data,
    .stp_receive_data = sim_stp_receive_data,
    .stp_is_rxqueue_empty = sim_stp_is_rxqueue_empty,
    .sync_rcu = sim_sync_rcu,
    .cancel_rx_work = sim_cancel_rx_work,
    .schedule_rx_work = sim_schedule_rx_work,
    .wait_for_done = sim_wait_for_done,
};

void harness_reset(void)
{
    memset(&g_sim, 0, sizeof(g_sim));
    g_last_scheduled_work = NULL;
    g_sim.wmt_msgcb_reg_ret = 1;
    g_sim.wmt_msgcb_unreg_ret = 1;
    g_sim.stp_reg_event_ret = 0;
    g_sim.wmt_func_on_ret = 1;
    g_sim.wmt_func_off_ret = 1;
    g_sim.stp_is_ready_ret = 1;
    g_sim.stp_send_data_ret = 0x7fffffff;
}

struct sim_state *harness_state(void)
{
    return &g_sim;
}

void harness_set_rx_chunk(size_t idx, const uint8_t *data, size_t len)
{
    if (idx < 4 && len <= 64) {
        memcpy(g_sim.rx_chunks[idx], data, len);
        g_sim.rx_chunk_lens[idx] = len;
        if (idx + 1 > g_sim.rx_chunk_count)
            g_sim.rx_chunk_count = idx + 1;
    }
}

int harness_run_probe(bool power_on_v, bool host_reg_v, uint32_t fm_reg_v,
                      uint32_t host_addr_v, uint32_t wait_ms_v,
                      int use_null_ops)
{
    const struct mtk_fm_stp_probe_cfg cfg = {
        .power_on = power_on_v,
        .host_reg = host_reg_v,
        .fm_reg = fm_reg_v,
        .host_addr = host_addr_v,
        .wait_ms = wait_ms_v,
    };
    struct mtk_fm_stp_probe_ctx *ctx = (struct mtk_fm_stp_probe_ctx *)(uintptr_t)0xdead;
    int rc = mtk_fm_stp_run_probe(&cfg, use_null_ops ? NULL : &g_sim_ops, &ctx);
    if (ctx != NULL)
        return -9999;
    return rc;
}

int harness_test_send_ro_packet_direct(const uint8_t *buf, size_t len, int send_twice)
{
    struct mtk_fm_stp_probe_ctx *ctx = shim_kzalloc(sizeof(*ctx));
    int rc;
    if (!ctx)
        return -ENOMEM;
    ctx->ops = &g_sim_ops;
    rc = mtk_fm_stp_send_ro_packet(ctx, buf, len);
    if (send_twice && rc == 0)
        rc = mtk_fm_stp_send_ro_packet(ctx, buf, len);
    shim_kfree(ctx);
    return rc;
}
"""


class SimState(ctypes.Structure):
    _fields_ = [
        ("alloc_balance", ctypes.c_int),
        ("fail_alloc", ctypes.c_int),
        ("wmt_msgcb_reg_ret", ctypes.c_int),
        ("wmt_msgcb_unreg_ret", ctypes.c_int),
        ("stp_reg_event_ret", ctypes.c_int),
        ("wmt_func_on_ret", ctypes.c_int),
        ("wmt_func_off_ret", ctypes.c_int),
        ("stp_is_ready_ret", ctypes.c_int),
        ("stp_send_data_ret", ctypes.c_int),
        ("wmt_msgcb_reg_calls", ctypes.c_int),
        ("wmt_msgcb_unreg_calls", ctypes.c_int),
        ("stp_reg_event_calls", ctypes.c_int),
        ("stp_unreg_event_calls", ctypes.c_int),
        ("wmt_func_on_calls", ctypes.c_int),
        ("wmt_func_off_calls", ctypes.c_int),
        ("stp_is_ready_calls", ctypes.c_int),
        ("stp_send_data_calls", ctypes.c_int),
        ("stp_receive_data_calls", ctypes.c_int),
        ("stp_is_rxqueue_empty_calls", ctypes.c_int),
        ("sync_rcu_calls", ctypes.c_int),
        ("cancel_work_calls", ctypes.c_int),
        ("schedule_work_calls", ctypes.c_int),
        ("wait_calls", ctypes.c_int),
        ("last_wmt_reg_type", ctypes.c_int),
        ("last_wmt_unreg_type", ctypes.c_int),
        ("last_stp_reg_type", ctypes.c_int),
        ("last_wmt_on_type", ctypes.c_int),
        ("last_wmt_off_type", ctypes.c_int),
        ("last_tx_type", ctypes.c_ubyte),
        ("last_tx_len", ctypes.c_uint),
        ("last_tx_buf", ctypes.c_ubyte * 16),
        ("last_wait_ms", ctypes.c_uint),
        ("trigger_reset_in_func_on", ctypes.c_int),
        ("trigger_reset_in_wait", ctypes.c_int),
        ("deliver_rx_in_wait", ctypes.c_int),
        ("rx_chunk_count", ctypes.c_size_t),
        ("rx_chunk_idx", ctypes.c_size_t),
        ("rx_chunk_lens", ctypes.c_size_t * 4),
        ("rx_chunks", (ctypes.c_ubyte * 64) * 4),
        ("saved_wmt_cb", ctypes.c_void_p),
        ("saved_stp_cb", ctypes.c_void_p),
    ]


class RxSummary(ctypes.Structure):
    _fields_ = [
        ("total_bytes", ctypes.c_uint64),
        ("chunk_count", ctypes.c_uint32),
        ("raw_len", ctypes.c_uint8),
        ("raw", ctypes.c_uint8 * RAW_BYTES),
    ]


class TestMtkFmStpProbe(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cc = _find_compiler()
        if not cc:
            raise unittest.SkipTest("No host C compiler (clang/gcc) found")

        cls.tmpdir = tempfile.TemporaryDirectory(prefix="fm_probe_test_")
        tmp = Path(cls.tmpdir.name)
        inc_dir = tmp / "inc"
        _write_shims(inc_dir)

        harness_c = tmp / "fm_probe_harness.c"
        so_path = tmp / "fm_probe_host.so"
        harness_src = C_HARNESS.replace("WMTDRV_TYPE_WMT_SRC", "4")
        harness_c.write_text(harness_src, encoding="utf-8")

        subprocess.run(
            [
                cc,
                "-shared",
                "-fPIC",
                "-O2",
                "-Wall",
                "-Wextra",
                "-Werror",
                f"-I{inc_dir}",
                f"-I{DRIVER_C.parent}",
                str(DRIVER_C),
                str(harness_c),
                "-o",
                str(so_path),
            ],
            check=True,
        )
        cls.cc = cc
        cls.inc_dir = inc_dir
        cls.harness_c = harness_c

        lib = ctypes.CDLL(str(so_path))
        lib.harness_reset.argtypes = []
        lib.harness_reset.restype = None
        lib.harness_state.argtypes = []
        lib.harness_state.restype = ctypes.POINTER(SimState)
        lib.harness_set_rx_chunk.argtypes = [
            ctypes.c_size_t,
            ctypes.c_void_p,
            ctypes.c_size_t,
        ]
        lib.harness_set_rx_chunk.restype = None
        lib.harness_run_probe.argtypes = [
            ctypes.c_bool,
            ctypes.c_bool,
            ctypes.c_uint32,
            ctypes.c_uint32,
            ctypes.c_uint32,
            ctypes.c_int,
        ]
        lib.harness_run_probe.restype = ctypes.c_int
        lib.harness_test_send_ro_packet_direct.argtypes = [
            ctypes.c_void_p,
            ctypes.c_size_t,
            ctypes.c_int,
        ]
        lib.harness_test_send_ro_packet_direct.restype = ctypes.c_int
        lib.harness_call_module_init_exit_default.argtypes = []
        lib.harness_call_module_init_exit_default.restype = ctypes.c_int

        lib.mtk_fm_stp_clamp_wait_ms.argtypes = [ctypes.c_uint]
        lib.mtk_fm_stp_clamp_wait_ms.restype = ctypes.c_uint
        lib.mtk_fm_stp_rx_summary_init.argtypes = [ctypes.POINTER(RxSummary)]
        lib.mtk_fm_stp_rx_summary_init.restype = None
        lib.mtk_fm_stp_rx_summary_append.argtypes = [
            ctypes.POINTER(RxSummary),
            ctypes.c_void_p,
            ctypes.c_size_t,
        ]
        lib.mtk_fm_stp_rx_summary_append.restype = ctypes.c_int
        lib.mtk_fm_stp_format_rx_hex.argtypes = [
            ctypes.POINTER(RxSummary),
            ctypes.c_void_p,
            ctypes.c_size_t,
        ]
        lib.mtk_fm_stp_format_rx_hex.restype = ctypes.c_int
        lib.mtk_fm_stp_build_ro_cmd.argtypes = [
            ctypes.c_int,
            ctypes.c_uint32,
            ctypes.c_uint32,
            ctypes.c_void_p,
            ctypes.c_size_t,
            ctypes.POINTER(ctypes.c_size_t),
        ]
        lib.mtk_fm_stp_build_ro_cmd.restype = ctypes.c_int
        lib.mtk_fm_stp_validate_ro_packet.argtypes = [
            ctypes.c_void_p,
            ctypes.c_size_t,
        ]
        lib.mtk_fm_stp_validate_ro_packet.restype = ctypes.c_int

        cls.lib = lib

    @classmethod
    def tearDownClass(cls) -> None:
        if hasattr(cls, "tmpdir"):
            cls.tmpdir.cleanup()

    def setUp(self) -> None:
        self.lib.harness_reset()
        self.st = self.lib.harness_state().contents

    def test_kconfig_makefile_defconfig_and_build_script(self) -> None:
        kconfig = KCONFIG.read_text(encoding="utf-8")
        makefile = MAKEFILE.read_text(encoding="utf-8")
        defconfig = DEFCONFIG.read_text(encoding="utf-8")
        driver_c = DRIVER_C.read_text(encoding="utf-8")
        build_sh = BUILD_SH.read_text(encoding="utf-8")

        self.assertRegex(
            kconfig,
            r"config MTK_FM_STP_PROBE\s+tristate .*\s+depends on ARCH_MEDIATEK\s+default n",
        )
        self.assertIn("obj-$(CONFIG_MTK_FM_STP_PROBE) += mtk_fm_stp_probe.o", makefile)
        self.assertNotIn("CONFIG_MTK_FM_STP_PROBE=", defconfig)
        self.assertNotIn("CONFIG_MEDIA_RADIO_SUPPORT=y", defconfig)

        self.assertIn('WMT_FM_SUPPORT="${WMT_FM_SUPPORT:-0}"', build_sh)
        self.assertIn("CFG_FUNC_FM_SUPPORT 1", build_sh)
        self.assertIn("mtk_fm_stp_probe.ko", build_sh)

        # Default behavior guard: WMT_FM_SUPPORT=0 skips FM edits and module
        self.assertRegex(build_sh, r'if \[ "\$\{WMT_FM_SUPPORT\}" = "1" \]; then')
        self.assertRegex(build_sh, r'if \[ "\$\{WMT_FM_SUPPORT\}" = "1" \] &&')

        subprocess.run(["bash", "-n", str(BUILD_SH)], check=True)

        # No tuning, audio, or firmware staging in the diagnostic probe
        self.assertIn("static bool power_on;", driver_c)
        self.assertIn("module_param(power_on, bool, 0444);", driver_c)
        self.assertNotIn("request_firmware", driver_c)
        self.assertNotIn("v4l2_", driver_c)
        self.assertNotIn("snd_", driver_c)

    def test_ro_packet_framing_and_bounds(self) -> None:
        buf = (ctypes.c_ubyte * 16)()
        out_len = ctypes.c_size_t(0)

        # Default FM reg 0x61 read: [01 03 01 00 61]
        rc = self.lib.mtk_fm_stp_build_ro_cmd(
            0, 0x61, 0, buf, ctypes.sizeof(buf), ctypes.byref(out_len)
        )
        self.assertEqual(rc, 0)
        self.assertEqual(out_len.value, 5)
        self.assertEqual(bytes(buf[:5]), b"\x01\x03\x01\x00\x61")
        self.assertEqual(self.lib.mtk_fm_stp_validate_ro_packet(buf, 5), 0)

        # Default host reg 0x8102600c read: [01 18 04 00 0c 60 02 81]
        rc = self.lib.mtk_fm_stp_build_ro_cmd(
            1, 0, 0x8102600C, buf, ctypes.sizeof(buf), ctypes.byref(out_len)
        )
        self.assertEqual(rc, 0)
        self.assertEqual(out_len.value, 8)
        self.assertEqual(bytes(buf[:8]), b"\x01\x18\x04\x00\x0c\x60\x02\x81")
        self.assertEqual(self.lib.mtk_fm_stp_validate_ro_packet(buf, 8), 0)

        # Boundary checks
        self.assertEqual(
            self.lib.mtk_fm_stp_build_ro_cmd(
                0, 0x100, 0, buf, ctypes.sizeof(buf), ctypes.byref(out_len)
            ),
            -errno.EINVAL,
        )
        self.assertEqual(
            self.lib.mtk_fm_stp_build_ro_cmd(
                0, 0x61, 0, buf, 4, ctypes.byref(out_len)
            ),
            -errno.ENOSPC,
        )
        self.assertEqual(
            self.lib.mtk_fm_stp_build_ro_cmd(
                1, 0, 0x8102600C, buf, 7, ctypes.byref(out_len)
            ),
            -errno.ENOSPC,
        )
        self.assertEqual(
            self.lib.mtk_fm_stp_build_ro_cmd(
                99, 0, 0, buf, ctypes.sizeof(buf), ctypes.byref(out_len)
            ),
            -errno.EPERM,
        )
        self.assertEqual(
            self.lib.mtk_fm_stp_build_ro_cmd(
                0, 0x61, 0, None, 16, ctypes.byref(out_len)
            ),
            -errno.EINVAL,
        )

    def test_readonly_guarantee_blocks_all_writes_and_second_tx(self) -> None:
        # Exhaustively test all 256 opcodes at len=5 and len=8
        for op in range(256):
            pkt5 = bytes([0x01, op, 0x01, 0x00, 0x61])
            b5 = ctypes.create_string_buffer(pkt5, len(pkt5))
            rc5 = self.lib.mtk_fm_stp_validate_ro_packet(b5, 5)
            if op == 0x03:
                self.assertEqual(rc5, 0)
            elif op == 0x18:
                self.assertEqual(rc5, -errno.EINVAL)
            else:
                self.assertEqual(rc5, -errno.EPERM, f"op 0x{op:02x} len 5 not blocked")

            pkt8 = bytes([0x01, op, 0x04, 0x00, 0x0C, 0x60, 0x02, 0x81])
            b8 = ctypes.create_string_buffer(pkt8, len(pkt8))
            rc8 = self.lib.mtk_fm_stp_validate_ro_packet(b8, 8)
            if op == 0x18:
                self.assertEqual(rc8, 0)
            elif op == 0x03:
                self.assertEqual(rc8, -errno.EINVAL)
            else:
                self.assertEqual(rc8, -errno.EPERM, f"op 0x{op:02x} len 8 not blocked")

        # Explicit FM reg write (0x04) and host reg write (0x19) frames blocked at TX gate
        for bad_pkt, expected in (
            (b"\x01\x04\x03\x00\x61\x10\x00", -errno.EPERM),
            (b"\x01\x19\x08\x00\x0c\x60\x02\x81\x00\x00\x00\x00", -errno.EINVAL),
            (b"\x01\x19\x04\x00\x0c\x60\x02\x81", -errno.EPERM),
            (b"\x04\x03\x01\x00\x61", -errno.EPERM),
            (b"\x01\x03\x02\x00\x61", -errno.EINVAL),
            (b"\x01\x03\x01\x00", -errno.EINVAL),
        ):
            cb = ctypes.create_string_buffer(bad_pkt, len(bad_pkt))
            self.assertEqual(
                self.lib.harness_test_send_ro_packet_direct(cb, len(bad_pkt), 0),
                expected,
            )
            self.assertEqual(self.st.stp_send_data_calls, 0)
            self.assertEqual(self.st.alloc_balance, 0)

        # Second TX on same probe context blocked (-EBUSY)
        good_pkt = b"\x01\x03\x01\x00\x61"
        cg = ctypes.create_string_buffer(good_pkt, len(good_pkt))
        self.assertEqual(
            self.lib.harness_test_send_ro_packet_direct(cg, len(good_pkt), 1),
            -errno.EBUSY,
        )
        self.assertEqual(self.st.stp_send_data_calls, 1)
        self.assertEqual(self.st.alloc_balance, 0)

    def test_clamp_wait_ms_and_rx_hex_formatting(self) -> None:
        self.assertEqual(self.lib.mtk_fm_stp_clamp_wait_ms(0), 100)
        self.assertEqual(self.lib.mtk_fm_stp_clamp_wait_ms(100), 100)
        self.assertEqual(self.lib.mtk_fm_stp_clamp_wait_ms(2000), 2000)
        self.assertEqual(self.lib.mtk_fm_stp_clamp_wait_ms(10000), 10000)
        self.assertEqual(self.lib.mtk_fm_stp_clamp_wait_ms(99999), 10000)

        summary = RxSummary()
        self.lib.mtk_fm_stp_rx_summary_init(ctypes.byref(summary))
        out = ctypes.create_string_buffer(HEX_BUF_SIZE)
        self.assertEqual(
            self.lib.mtk_fm_stp_format_rx_hex(ctypes.byref(summary), out, len(out)), 4
        )
        self.assertEqual(out.value, b"none")

        chunk = bytes(range(80))
        cb = ctypes.create_string_buffer(chunk, len(chunk))
        self.assertEqual(
            self.lib.mtk_fm_stp_rx_summary_append(ctypes.byref(summary), cb, len(chunk)),
            0,
        )
        self.assertEqual(summary.total_bytes, 80)
        self.assertEqual(summary.chunk_count, 1)
        self.assertEqual(summary.raw_len, RAW_BYTES)

        n = self.lib.mtk_fm_stp_format_rx_hex(ctypes.byref(summary), out, len(out))
        expected = " ".join(f"{b:02x}" for b in chunk[:RAW_BYTES]).encode("ascii")
        self.assertEqual(n, len(expected))
        self.assertEqual(out.value, expected)

    def test_power_on_zero_noop(self) -> None:
        # Real module init/exit with default power_on=0 performs zero WMT/STP/alloc calls
        rc = self.lib.harness_call_module_init_exit_default()
        self.assertEqual(rc, 0)
        self.assertEqual(self.st.alloc_balance, 0)
        self.assertEqual(self.st.wmt_msgcb_reg_calls, 0)
        self.assertEqual(self.st.stp_reg_event_calls, 0)
        self.assertEqual(self.st.wmt_func_on_calls, 0)
        self.assertEqual(self.st.stp_is_ready_calls, 0)
        self.assertEqual(self.st.stp_send_data_calls, 0)
        self.assertEqual(self.st.wmt_func_off_calls, 0)
        self.assertEqual(self.st.wmt_msgcb_unreg_calls, 0)

        # Even with NULL ops, power_on=0 returns 0 and performs zero calls
        rc = self.lib.harness_run_probe(False, False, 0x61, 0x8102600C, 2000, 1)
        self.assertEqual(rc, 0)
        self.assertEqual(self.st.alloc_balance, 0)

        rc = self.lib.harness_run_probe(False, True, 0x61, 0x8102600C, 2000, 0)
        self.assertEqual(rc, 0)
        self.assertEqual(self.st.alloc_balance, 0)
        self.assertEqual(self.st.wmt_msgcb_reg_calls, 0)
        self.assertEqual(self.st.stp_reg_event_calls, 0)
        self.assertEqual(self.st.wmt_func_on_calls, 0)
        self.assertEqual(self.st.stp_is_ready_calls, 0)
        self.assertEqual(self.st.stp_send_data_calls, 0)
        self.assertEqual(self.st.wmt_func_off_calls, 0)
        self.assertEqual(self.st.wmt_msgcb_unreg_calls, 0)

    def test_power_on_one_ro_probe_fm_reg_and_host_reg(self) -> None:
        # FM register read with RX reply
        reply = b"\x04\x03\x02\x00\x34\x12"
        rbuf = ctypes.create_string_buffer(reply, len(reply))
        self.lib.harness_set_rx_chunk(0, rbuf, len(reply))
        self.st.deliver_rx_in_wait = 1

        rc = self.lib.harness_run_probe(True, False, 0x61, 0x8102600C, 1500, 0)
        self.assertEqual(rc, 0)
        self.assertEqual(self.st.alloc_balance, 0)
        self.assertEqual(self.st.wmt_msgcb_reg_calls, 1)
        self.assertEqual(self.st.last_wmt_reg_type, 1)  # WMTDRV_TYPE_FM
        self.assertEqual(self.st.stp_reg_event_calls, 1)
        self.assertEqual(self.st.last_stp_reg_type, 1)  # FM_TASK_INDX
        self.assertEqual(self.st.wmt_func_on_calls, 1)
        self.assertEqual(self.st.last_wmt_on_type, 1)
        self.assertEqual(self.st.stp_is_ready_calls, 1)
        self.assertEqual(self.st.stp_send_data_calls, 1)
        self.assertEqual(self.st.last_tx_type, 1)
        self.assertEqual(self.st.last_tx_len, 5)
        self.assertEqual(bytes(self.st.last_tx_buf[:5]), b"\x01\x03\x01\x00\x61")
        self.assertEqual(self.st.last_wait_ms, 1500)
        self.assertGreaterEqual(self.st.stp_receive_data_calls, 1)
        self.assertEqual(self.st.wmt_func_off_calls, 1)
        self.assertEqual(self.st.last_wmt_off_type, 1)
        self.assertEqual(self.st.stp_unreg_event_calls, 1)
        self.assertEqual(self.st.wmt_msgcb_unreg_calls, 1)
        self.assertEqual(self.st.last_wmt_unreg_type, 1)
        self.assertEqual(self.st.sync_rcu_calls, 1)
        self.assertGreaterEqual(self.st.cancel_work_calls, 1)
        self.assertIsNone(self.st.saved_wmt_cb)
        self.assertIsNone(self.st.saved_stp_cb)

        # Host register read with 0 RX bytes (timeout still powers off cleanly)
        self.lib.harness_reset()
        rc = self.lib.harness_run_probe(True, True, 0x61, 0x8102600C, 50, 0)
        self.assertEqual(rc, 0)
        self.assertEqual(self.st.alloc_balance, 0)
        self.assertEqual(self.st.stp_send_data_calls, 1)
        self.assertEqual(self.st.last_tx_len, 8)
        self.assertEqual(
            bytes(self.st.last_tx_buf[:8]), b"\x01\x18\x04\x00\x0c\x60\x02\x81"
        )
        self.assertEqual(self.st.last_wait_ms, 100)  # clamped
        self.assertEqual(self.st.wmt_func_off_calls, 1)
        self.assertEqual(self.st.wmt_msgcb_unreg_calls, 1)

        # Reset notification during wait ends cleanly without post-reset RX drain
        self.lib.harness_reset()
        self.lib.harness_set_rx_chunk(0, rbuf, len(reply))
        self.st.trigger_reset_in_wait = 1
        rc = self.lib.harness_run_probe(True, False, 0x61, 0x8102600C, 2000, 0)
        self.assertEqual(rc, 0)
        self.assertEqual(self.st.alloc_balance, 0)
        self.assertEqual(self.st.stp_receive_data_calls, 0)
        self.assertEqual(self.st.wmt_func_off_calls, 1)
        self.assertEqual(self.st.wmt_msgcb_unreg_calls, 1)

    def test_error_unwinding_every_failure_point(self) -> None:
        # 1. Invalid fm_reg > 0xff before alloc
        rc = self.lib.harness_run_probe(True, False, 0x100, 0x8102600C, 2000, 0)
        self.assertEqual(rc, -errno.EINVAL)
        self.assertEqual(self.st.alloc_balance, 0)
        self.assertEqual(self.st.wmt_msgcb_reg_calls, 0)

        # 2. NULL ops
        rc = self.lib.harness_run_probe(True, False, 0x61, 0x8102600C, 2000, 1)
        self.assertEqual(rc, -errno.EINVAL)
        self.assertEqual(self.st.alloc_balance, 0)

        # 3. kzalloc OOM
        self.lib.harness_reset()
        self.st.fail_alloc = 1
        rc = self.lib.harness_run_probe(True, False, 0x61, 0x8102600C, 2000, 0)
        self.assertEqual(rc, -errno.ENOMEM)
        self.assertEqual(self.st.alloc_balance, 0)
        self.assertEqual(self.st.wmt_msgcb_reg_calls, 0)

        # 4. wmt_msgcb_reg fails
        self.lib.harness_reset()
        self.st.wmt_msgcb_reg_ret = 0
        rc = self.lib.harness_run_probe(True, False, 0x61, 0x8102600C, 2000, 0)
        self.assertEqual(rc, -errno.EIO)
        self.assertEqual(self.st.alloc_balance, 0)
        self.assertEqual(self.st.stp_reg_event_calls, 0)
        self.assertEqual(self.st.wmt_func_on_calls, 0)
        self.assertEqual(self.st.wmt_func_off_calls, 0)
        self.assertEqual(self.st.wmt_msgcb_unreg_calls, 0)

        # 5. stp_register_event_cb fails -> unregisters WMT msgcb
        self.lib.harness_reset()
        self.st.stp_reg_event_ret = -1
        rc = self.lib.harness_run_probe(True, False, 0x61, 0x8102600C, 2000, 0)
        self.assertEqual(rc, -errno.EIO)
        self.assertEqual(self.st.alloc_balance, 0)
        self.assertEqual(self.st.wmt_msgcb_unreg_calls, 1)
        self.assertEqual(self.st.stp_unreg_event_calls, 0)
        self.assertEqual(self.st.wmt_func_on_calls, 0)
        self.assertEqual(self.st.wmt_func_off_calls, 0)
        self.assertEqual(self.st.sync_rcu_calls, 1)

        # 6. wmt_func_on fails -> unregisters STP + WMT callbacks, no func_off
        self.lib.harness_reset()
        self.st.wmt_func_on_ret = 0
        rc = self.lib.harness_run_probe(True, False, 0x61, 0x8102600C, 2000, 0)
        self.assertEqual(rc, -errno.EIO)
        self.assertEqual(self.st.alloc_balance, 0)
        self.assertEqual(self.st.wmt_func_off_calls, 0)
        self.assertEqual(self.st.stp_unreg_event_calls, 1)
        self.assertEqual(self.st.wmt_msgcb_unreg_calls, 1)

        # 7. stp_is_ready returns 0 -> calls func_off + unregisters both callbacks
        self.lib.harness_reset()
        self.st.stp_is_ready_ret = 0
        rc = self.lib.harness_run_probe(True, False, 0x61, 0x8102600C, 2000, 0)
        self.assertEqual(rc, -errno.EIO)
        self.assertEqual(self.st.alloc_balance, 0)
        self.assertEqual(self.st.stp_send_data_calls, 0)
        self.assertEqual(self.st.wmt_func_off_calls, 1)
        self.assertEqual(self.st.stp_unreg_event_calls, 1)
        self.assertEqual(self.st.wmt_msgcb_unreg_calls, 1)

        # 8. Whole-chip reset signaled during wmt_func_on -> func_off + unwind
        self.lib.harness_reset()
        self.st.trigger_reset_in_func_on = 1
        rc = self.lib.harness_run_probe(True, False, 0x61, 0x8102600C, 2000, 0)
        self.assertEqual(rc, -errno.EIO)
        self.assertEqual(self.st.alloc_balance, 0)
        self.assertEqual(self.st.stp_send_data_calls, 0)
        self.assertEqual(self.st.wmt_func_off_calls, 1)
        self.assertEqual(self.st.stp_unreg_event_calls, 1)
        self.assertEqual(self.st.wmt_msgcb_unreg_calls, 1)

        # 9. stp_send_data failure (negative, zero, short) -> func_off + unwind
        for bad_tx, expected_rc in ((-errno.EIO, -errno.EIO), (0, -errno.EIO), (3, -errno.EIO)):
            self.lib.harness_reset()
            self.st.stp_send_data_ret = bad_tx
            rc = self.lib.harness_run_probe(True, False, 0x61, 0x8102600C, 2000, 0)
            self.assertEqual(rc, expected_rc)
            self.assertEqual(self.st.alloc_balance, 0)
            self.assertEqual(self.st.wmt_func_off_calls, 1)
            self.assertEqual(self.st.stp_unreg_event_calls, 1)
            self.assertEqual(self.st.wmt_msgcb_unreg_calls, 1)

        # 10. wmt_func_off failure still unregisters callbacks and frees ctx
        self.lib.harness_reset()
        self.st.wmt_func_off_ret = 0
        self.st.stp_send_data_ret = -errno.EIO
        rc = self.lib.harness_run_probe(True, False, 0x61, 0x8102600C, 2000, 0)
        self.assertEqual(rc, -errno.EIO)
        self.assertEqual(self.st.alloc_balance, 0)
        self.assertEqual(self.st.wmt_func_off_calls, 1)
        self.assertEqual(self.st.stp_unreg_event_calls, 1)
        self.assertEqual(self.st.wmt_msgcb_unreg_calls, 1)

    def test_asan_ubsan_lifecycle_and_unwind(self) -> None:
        tmp = Path(self.tmpdir.name)
        san_main = tmp / "san_main.c"
        san_bin = tmp / "san_bin"
        san_main.write_text(
            """#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

extern void harness_reset(void);
extern int harness_call_module_init_exit_default(void);
extern int harness_run_probe(bool power_on_v, bool host_reg_v, uint32_t fm_reg_v,
                             uint32_t host_addr_v, uint32_t wait_ms_v,
                             int use_null_ops);
extern int harness_test_send_ro_packet_direct(const uint8_t *buf, size_t len, int send_twice);
extern void harness_set_rx_chunk(size_t idx, const uint8_t *data, size_t len);

struct sim_state;
extern int *harness_state(void);

int main(void)
{
    const uint8_t wr_fm[] = {0x01, 0x04, 0x03, 0x00, 0x61, 0x10, 0x00};
    const uint8_t wr_host[] = {0x01, 0x19, 0x04, 0x00, 0x0c, 0x60, 0x02, 0x81};
    const uint8_t rd_fm[] = {0x01, 0x03, 0x01, 0x00, 0x61};
    const uint8_t rx_ok[] = {0x04, 0x03, 0x02, 0x00, 0x00, 0x01};
    int *alloc_balance;

    harness_reset();
    alloc_balance = harness_state();
    assert(harness_call_module_init_exit_default() == 0);
    assert(*alloc_balance == 0);

    assert(harness_test_send_ro_packet_direct(wr_fm, sizeof(wr_fm), 0) == -EPERM);
    assert(harness_test_send_ro_packet_direct(wr_host, sizeof(wr_host), 0) == -EPERM);
    assert(harness_test_send_ro_packet_direct(rd_fm, sizeof(rd_fm), 1) == -EBUSY);
    assert(*alloc_balance == 0);

    harness_reset();
    harness_set_rx_chunk(0, rx_ok, sizeof(rx_ok));
    assert(harness_run_probe(true, false, 0x61, 0x8102600cU, 500, 0) == 0);
    assert(*alloc_balance == 0);

    harness_reset();
    assert(harness_run_probe(true, true, 0x61, 0x8102600cU, 500, 0) == 0);
    assert(*alloc_balance == 0);

    harness_reset();
    assert(harness_run_probe(true, false, 0x100, 0x8102600cU, 500, 0) == -EINVAL);
    assert(*alloc_balance == 0);
    return 0;
}
""",
            encoding="utf-8",
        )
        res = subprocess.run(
            [
                self.cc,
                "-O1",
                "-g",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-fsanitize=address,undefined",
                "-fno-sanitize-recover=all",
                f"-I{self.inc_dir}",
                f"-I{DRIVER_C.parent}",
                str(DRIVER_C),
                str(self.harness_c),
                str(san_main),
                "-o",
                str(san_bin),
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(res.returncode, 0, msg=res.stderr)
        run = subprocess.run([str(san_bin)], capture_output=True, text=True, check=False)
        self.assertEqual(run.returncode, 0, msg=run.stdout + run.stderr)


if __name__ == "__main__":
    unittest.main()
