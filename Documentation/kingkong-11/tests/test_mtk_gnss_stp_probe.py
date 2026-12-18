#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Synthetic host unit tests for mtk_gnss_stp_probe (#91).

Compiles drivers/soc/mediatek/mtk_gnss_stp_probe.c directly against minimal
<linux/*.h> shims in a temporary directory with -Wall -Wextra -Werror (and
-fsanitize=address,undefined) and exercises:
- Kconfig/Makefile/defconfig/build-script default-off guards
- Pure RX summary accumulation (0..64+ bytes), clamp_wait_ms, hex formatting
- Strict non-destructive TX gate (allowlisting ONLY "$PMTK000*32\\r\\n")
- power_on=0 complete no-op (zero allocations, zero WMT/STP/hardware calls)
- power_on=1 passive RX lifecycle, MAX_DRAIN_ITERS=64 bound, and reset wakeup
- power_on=1 send_sync=1 lifecycle, single-TX -EBUSY limit, and RCU teardown
- Complete error unwinding across every failure point (including wmt_func_off=0)

NOTE: Host-side verification with synthetic fixtures only. Zero hardware access.
"""

from __future__ import annotations

import ctypes
import errno
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True

TESTS_DIR = Path(__file__).resolve().parent
REPO_ROOT = TESTS_DIR.parent.parent.parent
DRIVER_C = REPO_ROOT / "drivers/soc/mediatek/mtk_gnss_stp_probe.c"
DRIVER_H = REPO_ROOT / "drivers/soc/mediatek/mtk_gnss_stp_probe.h"
KCONFIG = REPO_ROOT / "drivers/soc/mediatek/Kconfig"
MAKEFILE = REPO_ROOT / "drivers/soc/mediatek/Makefile"
DEFCONFIG = REPO_ROOT / "arch/arm64/configs/omnipha_mt6855_defconfig"
BUILD_SH = REPO_ROOT / "scripts/build-mt6855-wifi.sh"

HEAD_BYTES = 64
HEX_BUF_SIZE = HEAD_BYTES * 3
PMTK_SYNC = b"$PMTK000*32\r\n"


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
#define container_of(ptr, type, member) \\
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

#include "mtk_gnss_stp_probe.h"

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
    uint8_t last_tx_buf[32];
    unsigned int last_wait_ms;

    int trigger_reset_in_func_on;
    int trigger_reset_in_wait;
    int deliver_rx_in_wait;
    int infinite_rx_chunks;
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

/* Satisfy mtk_gnss_stp_hw_ops references; track calls if unexpectedly invoked */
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
        g_sim.saved_wmt_cb(4, type, WMTMSG_TYPE_RESET, &rst, sizeof(rst));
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
    if (g_sim.infinite_rx_chunks)
        return 0;
    return g_sim.rx_chunk_idx >= g_sim.rx_chunk_count ? 1 : 0;
}

static int sim_stp_receive_data(unsigned char *buf, unsigned int len,
                                unsigned char type)
{
    size_t n;
    (void)type;
    g_sim.stp_receive_data_calls++;
    if (g_sim.infinite_rx_chunks) {
        if (len < 4)
            return 0;
        memcpy(buf, "PING", 4);
        return 4;
    }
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
        g_sim.saved_wmt_cb(4, WMTDRV_TYPE_GPS, WMTMSG_TYPE_RESET,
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

static const struct mtk_gnss_stp_ops g_sim_ops = {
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

int harness_run_probe(bool power_on_v, bool send_sync_v, uint32_t wait_ms_v,
                      int use_null_ops)
{
    const struct mtk_gnss_stp_probe_cfg cfg = {
        .power_on = power_on_v,
        .send_sync = send_sync_v,
        .wait_ms = wait_ms_v,
    };
    return mtk_gnss_stp_run_probe(&cfg, use_null_ops ? NULL : &g_sim_ops);
}

int harness_test_send_sync_direct(const uint8_t *buf, size_t len, int send_twice)
{
    struct mtk_gnss_stp_probe_ctx *ctx = shim_kzalloc(sizeof(*ctx));
    int rc;
    if (!ctx)
        return -ENOMEM;
    ctx->ops = &g_sim_ops;
    rc = mtk_gnss_stp_send_sync_packet(ctx, buf, len);
    if (send_twice && rc == 0)
        rc = mtk_gnss_stp_send_sync_packet(ctx, buf, len);
    shim_kfree(ctx);
    return rc;
}

void harness_call_callbacks_after_teardown(void)
{
    unsigned int rst = WMTRSTMSG_RESET_START;
    mtk_gnss_stp_test_wmt_msg_cb(4, WMTDRV_TYPE_GPS, WMTMSG_TYPE_RESET,
                                 &rst, sizeof(rst));
    mtk_gnss_stp_test_event_cb();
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
        ("last_tx_buf", ctypes.c_ubyte * 32),
        ("last_wait_ms", ctypes.c_uint),
        ("trigger_reset_in_func_on", ctypes.c_int),
        ("trigger_reset_in_wait", ctypes.c_int),
        ("deliver_rx_in_wait", ctypes.c_int),
        ("infinite_rx_chunks", ctypes.c_int),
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
        ("head_len", ctypes.c_uint8),
        ("head", ctypes.c_uint8 * HEAD_BYTES),
    ]


class TestMtkGnssStpProbe(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cc = _find_compiler()
        if not cc:
            raise unittest.SkipTest("No host C compiler (clang/gcc) found")

        cls.tmpdir = tempfile.TemporaryDirectory(prefix="gnss_probe_test_")
        tmp = Path(cls.tmpdir.name)
        inc_dir = tmp / "inc"
        _write_shims(inc_dir)

        harness_c = tmp / "gnss_probe_harness.c"
        so_path = tmp / "gnss_probe_host.so"
        harness_c.write_text(C_HARNESS, encoding="utf-8")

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
            ctypes.c_int,
        ]
        lib.harness_run_probe.restype = ctypes.c_int
        lib.harness_test_send_sync_direct.argtypes = [
            ctypes.c_void_p,
            ctypes.c_size_t,
            ctypes.c_int,
        ]
        lib.harness_test_send_sync_direct.restype = ctypes.c_int
        lib.harness_call_module_init_exit_default.argtypes = []
        lib.harness_call_module_init_exit_default.restype = ctypes.c_int
        lib.harness_call_callbacks_after_teardown.argtypes = []
        lib.harness_call_callbacks_after_teardown.restype = None

        lib.mtk_gnss_clamp_wait_ms.argtypes = [ctypes.c_uint]
        lib.mtk_gnss_clamp_wait_ms.restype = ctypes.c_uint
        lib.mtk_gnss_rx_summary_init.argtypes = [ctypes.POINTER(RxSummary)]
        lib.mtk_gnss_rx_summary_init.restype = None
        lib.mtk_gnss_rx_summary_append.argtypes = [
            ctypes.POINTER(RxSummary),
            ctypes.c_void_p,
            ctypes.c_size_t,
        ]
        lib.mtk_gnss_rx_summary_append.restype = ctypes.c_int
        lib.mtk_gnss_format_rx_hex.argtypes = [
            ctypes.POINTER(RxSummary),
            ctypes.c_void_p,
            ctypes.c_size_t,
        ]
        lib.mtk_gnss_format_rx_hex.restype = ctypes.c_int
        lib.mtk_gnss_stp_validate_tx_packet.argtypes = [
            ctypes.c_void_p,
            ctypes.c_size_t,
        ]
        lib.mtk_gnss_stp_validate_tx_packet.restype = ctypes.c_int
        cls.lib = lib

    @classmethod
    def tearDownClass(cls) -> None:
        if hasattr(cls, "tmpdir"):
            cls.tmpdir.cleanup()

    def setUp(self) -> None:
        self.lib.harness_reset()
        self.st = self.lib.harness_state().contents

    def test_kconfig_makefile_defconfig_and_build_guards(self) -> None:
        kconfig = KCONFIG.read_text(encoding="utf-8")
        makefile = MAKEFILE.read_text(encoding="utf-8")
        defconfig = DEFCONFIG.read_text(encoding="utf-8")
        driver_c = DRIVER_C.read_text(encoding="utf-8")
        driver_h = DRIVER_H.read_text(encoding="utf-8")
        build_sh = BUILD_SH.read_text(encoding="utf-8")

        self.assertRegex(
            kconfig,
            r"config MTK_GNSS_STP_PROBE\s+tristate .*\s+depends on ARCH_MEDIATEK\s+default n",
        )
        self.assertIn(
            "obj-$(CONFIG_MTK_GNSS_STP_PROBE) += mtk_gnss_stp_probe.o", makefile
        )
        self.assertNotIn("CONFIG_MTK_GNSS_STP_PROBE=y", defconfig)
        self.assertNotIn("CONFIG_MTK_GNSS_STP_PROBE=m", defconfig)
        self.assertNotIn("CONFIG_GNSS=y", defconfig)
        self.assertNotIn("CONFIG_GNSS=m", defconfig)
        self.assertIn('WMT_GPS_SUPPORT="${WMT_GPS_SUPPORT:-0}"', build_sh)
        self.assertIn("CFG_FUNC_GPS_SUPPORT 1", build_sh)
        self.assertIn("CFG_FUNC_GPSL5_SUPPORT 0", build_sh)
        self.assertIn("mtk_gnss_stp_probe.h", build_sh)
        self.assertIn("static bool power_on;", driver_c)
        self.assertIn("static bool send_sync;", driver_c)
        self.assertIn("if (!cfg->power_on)", driver_c)
        self.assertIn("rcu_read_lock();", driver_c)
        self.assertIn("rcu_dereference(g_probe_ctx);", driver_c)
        self.assertIn("rcu_assign_pointer(g_probe_ctx, NULL);", driver_c)
        self.assertIn('#define MTK_GNSS_PMTK_SYNC_CMD\t\t"$PMTK000*32\\r\\n"', driver_h)

    def test_clamp_wait_ms_bounds(self) -> None:
        self.assertEqual(self.lib.mtk_gnss_clamp_wait_ms(0), 100)
        self.assertEqual(self.lib.mtk_gnss_clamp_wait_ms(1), 100)
        self.assertEqual(self.lib.mtk_gnss_clamp_wait_ms(99), 100)
        self.assertEqual(self.lib.mtk_gnss_clamp_wait_ms(100), 100)
        self.assertEqual(self.lib.mtk_gnss_clamp_wait_ms(2000), 2000)
        self.assertEqual(self.lib.mtk_gnss_clamp_wait_ms(10000), 10000)
        self.assertEqual(self.lib.mtk_gnss_clamp_wait_ms(10001), 10000)
        self.assertEqual(self.lib.mtk_gnss_clamp_wait_ms(0xFFFFFFFF), 10000)

    def test_summary_accumulation_and_64_byte_hex_formatting(self) -> None:
        summary = RxSummary()
        summary.total_bytes = 99
        summary.chunk_count = 7
        summary.head_len = 5
        self.lib.mtk_gnss_rx_summary_init(ctypes.byref(summary))

        self.assertEqual(summary.total_bytes, 0)
        self.assertEqual(summary.chunk_count, 0)
        self.assertEqual(summary.head_len, 0)

        rc = self.lib.mtk_gnss_rx_summary_append(ctypes.byref(summary), None, 0)
        self.assertEqual(rc, 0)

        out = ctypes.create_string_buffer(HEX_BUF_SIZE)
        self.assertEqual(
            self.lib.mtk_gnss_format_rx_hex(ctypes.byref(summary), out, len(out)), 4
        )
        self.assertEqual(out.value, b"none")

        chunk1 = b"$PMTK001,0,3*30\r\n"  # 17 bytes (> old 16B cap)
        chunk2 = bytes(range(100))  # fills remaining 47 bytes up to 64B cap
        b1 = ctypes.create_string_buffer(chunk1, len(chunk1))
        b2 = ctypes.create_string_buffer(chunk2, len(chunk2))

        self.assertEqual(
            self.lib.mtk_gnss_rx_summary_append(
                ctypes.byref(summary), b1, len(chunk1)
            ),
            0,
        )
        self.assertEqual(
            self.lib.mtk_gnss_rx_summary_append(
                ctypes.byref(summary), b2, len(chunk2)
            ),
            0,
        )
        self.assertEqual(summary.total_bytes, len(chunk1) + len(chunk2))
        self.assertEqual(summary.chunk_count, 2)
        self.assertEqual(summary.head_len, HEAD_BYTES)

        expected_head = (chunk1 + chunk2)[:HEAD_BYTES]
        expected_hex = " ".join(f"{b:02x}" for b in expected_head).encode("ascii")
        n = self.lib.mtk_gnss_format_rx_hex(ctypes.byref(summary), out, len(out))
        self.assertEqual(n, len(expected_hex))
        self.assertEqual(out.value, expected_hex)

        # Error bounds and overflow saturation
        self.assertEqual(
            self.lib.mtk_gnss_rx_summary_append(None, b1, 2), -errno.EINVAL
        )
        self.assertEqual(
            self.lib.mtk_gnss_rx_summary_append(ctypes.byref(summary), None, 2),
            -errno.EINVAL,
        )
        self.assertEqual(
            self.lib.mtk_gnss_format_rx_hex(ctypes.byref(summary), out, 4),
            -errno.ENOSPC,
        )
        summary.head_len = HEAD_BYTES + 1
        self.assertEqual(
            self.lib.mtk_gnss_format_rx_hex(
                ctypes.byref(summary), out, len(out)
            ),
            -errno.EINVAL,
        )
        self.lib.mtk_gnss_rx_summary_init(ctypes.byref(summary))
        summary.total_bytes = (1 << 64) - 3
        self.assertEqual(
            self.lib.mtk_gnss_rx_summary_append(ctypes.byref(summary), b1, 5), 0
        )
        self.assertEqual(summary.total_bytes, (1 << 64) - 1)

    def test_sync_tx_allowlist_and_single_tx_gate(self) -> None:
        buf_ok = ctypes.create_string_buffer(PMTK_SYNC, len(PMTK_SYNC))
        self.assertEqual(
            self.lib.mtk_gnss_stp_validate_tx_packet(buf_ok, len(PMTK_SYNC)), 0
        )

        self.assertEqual(
            self.lib.mtk_gnss_stp_validate_tx_packet(None, len(PMTK_SYNC)),
            -errno.EINVAL,
        )
        self.assertEqual(
            self.lib.mtk_gnss_stp_validate_tx_packet(buf_ok, len(PMTK_SYNC) - 1),
            -errno.EINVAL,
        )
        self.assertEqual(
            self.lib.mtk_gnss_stp_validate_tx_packet(buf_ok, len(PMTK_SYNC) + 1),
            -errno.EINVAL,
        )

        rejected_cmds = [
            b"$PMTK101*32\r\n",  # hot restart
            b"$PMTK103*30\r\n",  # cold restart
            b"$PMTK104*37\r\n",  # full cold restart
            b"$PMTK000*33\r\n",  # bad checksum
            b"COMD4\x00\x00\x00\x00\x00\x00\x00\x00",  # DSP loader header
        ]
        for bad in rejected_cmds:
            b = ctypes.create_string_buffer(bad, len(bad))
            self.assertEqual(
                self.lib.mtk_gnss_stp_validate_tx_packet(b, len(bad)), -errno.EPERM
            )
            self.assertEqual(
                self.lib.harness_test_send_sync_direct(b, len(bad), 0), -errno.EPERM
            )

        # Single TX limit blocks any second TX
        self.assertEqual(
            self.lib.harness_test_send_sync_direct(buf_ok, len(PMTK_SYNC), 1),
            -errno.EBUSY,
        )
        self.assertEqual(self.st.stp_send_data_calls, 1)
        self.assertEqual(self.st.alloc_balance, 0)

    def test_power_on_zero_is_pure_noop(self) -> None:
        self.assertEqual(self.lib.harness_call_module_init_exit_default(), 0)
        # Even if send_sync=1, power_on=0 must still perform zero actions
        self.assertEqual(self.lib.harness_run_probe(False, True, 2000, 1), 0)

        self.assertEqual(self.st.alloc_balance, 0)
        self.assertEqual(self.st.wmt_msgcb_reg_calls, 0)
        self.assertEqual(self.st.wmt_msgcb_unreg_calls, 0)
        self.assertEqual(self.st.stp_reg_event_calls, 0)
        self.assertEqual(self.st.stp_unreg_event_calls, 0)
        self.assertEqual(self.st.wmt_func_on_calls, 0)
        self.assertEqual(self.st.wmt_func_off_calls, 0)
        self.assertEqual(self.st.stp_is_ready_calls, 0)
        self.assertEqual(self.st.stp_send_data_calls, 0)
        self.assertEqual(self.st.stp_receive_data_calls, 0)
        self.assertEqual(self.st.wait_calls, 0)

    def test_power_on_one_passive_and_send_sync_lifecycles(self) -> None:
        # 1. Passive RX observation (send_sync=0): zero TX, full bounded wait
        rx0 = b"$PMTK010,001*2E\r\n"
        self.lib.harness_set_rx_chunk(
            0, ctypes.create_string_buffer(rx0, len(rx0)), len(rx0)
        )
        self.st.deliver_rx_in_wait = 1

        rc = self.lib.harness_run_probe(True, False, 50000, 0)
        self.assertEqual(rc, 0)
        self.assertEqual(self.st.alloc_balance, 0)
        self.assertEqual(self.st.last_wmt_reg_type, 2)
        self.assertEqual(self.st.last_stp_reg_type, 2)
        self.assertEqual(self.st.last_wmt_on_type, 2)
        self.assertEqual(self.st.last_wmt_off_type, 2)
        self.assertEqual(self.st.last_wait_ms, 10000)
        self.assertEqual(self.st.stp_send_data_calls, 0)
        self.assertEqual(self.st.stp_receive_data_calls, 1)
        self.assertEqual(self.st.wmt_func_off_calls, 1)
        self.assertEqual(self.st.stp_unreg_event_calls, 1)
        self.assertEqual(self.st.wmt_msgcb_unreg_calls, 1)
        self.assertEqual(self.st.sync_rcu_calls, 1)

        # Callbacks invoked after teardown must safely no-op
        self.lib.harness_call_callbacks_after_teardown()
        self.assertEqual(self.st.schedule_work_calls, 2)

        # 2. Active sync ping (send_sync=1): sends exact $PMTK000*32\r\n on GPS_TASK_INDX=2
        self.lib.harness_reset()
        self.st = self.lib.harness_state().contents
        rx1 = b"$PMTK001,0,3*30\r\n"
        self.lib.harness_set_rx_chunk(
            0, ctypes.create_string_buffer(rx1, len(rx1)), len(rx1)
        )
        self.st.deliver_rx_in_wait = 1

        rc = self.lib.harness_run_probe(True, True, 50, 0)
        self.assertEqual(rc, 0)
        self.assertEqual(self.st.alloc_balance, 0)
        self.assertEqual(self.st.last_wait_ms, 100)
        self.assertEqual(self.st.stp_send_data_calls, 1)
        self.assertEqual(self.st.last_tx_type, 2)
        self.assertEqual(self.st.last_tx_len, len(PMTK_SYNC))
        self.assertEqual(bytes(self.st.last_tx_buf[: len(PMTK_SYNC)]), PMTK_SYNC)
        self.assertEqual(self.st.stp_receive_data_calls, 1)

        # 3. Drain cap (MAX_DRAIN_ITERS=64) prevents infinite loop if RX never empties
        self.lib.harness_reset()
        self.st = self.lib.harness_state().contents
        self.st.infinite_rx_chunks = 1
        rc = self.lib.harness_run_probe(True, False, 100, 0)
        self.assertEqual(rc, 0)
        self.assertEqual(self.st.alloc_balance, 0)
        self.assertEqual(self.st.stp_receive_data_calls, 64)

        # 4. Reset notification during wait ends wait early and drains safely
        self.lib.harness_reset()
        self.st = self.lib.harness_state().contents
        self.st.trigger_reset_in_wait = 1
        rc = self.lib.harness_run_probe(True, True, 2000, 0)
        self.assertEqual(rc, 0)
        self.assertEqual(self.st.alloc_balance, 0)
        self.assertEqual(self.st.stp_receive_data_calls, 0)

    def test_error_unwinding_paths(self) -> None:
        # Null ops
        self.assertEqual(self.lib.harness_run_probe(True, False, 2000, 1), -errno.EINVAL)
        self.assertEqual(self.st.alloc_balance, 0)

        # Allocation failure
        self.st.fail_alloc = 1
        self.assertEqual(self.lib.harness_run_probe(True, False, 2000, 0), -errno.ENOMEM)
        self.assertEqual(self.st.alloc_balance, 0)

        # wmt_msgcb_reg fails
        self.lib.harness_reset()
        self.st = self.lib.harness_state().contents
        self.st.wmt_msgcb_reg_ret = 0
        self.assertEqual(self.lib.harness_run_probe(True, False, 2000, 0), -errno.EIO)
        self.assertEqual(self.st.alloc_balance, 0)
        self.assertEqual(self.st.stp_reg_event_calls, 0)
        self.assertEqual(self.st.wmt_func_on_calls, 0)

        # stp_register_event_cb fails -> must unreg wmt_msgcb
        self.lib.harness_reset()
        self.st = self.lib.harness_state().contents
        self.st.stp_reg_event_ret = -errno.EINVAL
        self.assertEqual(self.lib.harness_run_probe(True, False, 2000, 0), -errno.EIO)
        self.assertEqual(self.st.alloc_balance, 0)
        self.assertEqual(self.st.wmt_msgcb_unreg_calls, 1)

        # wmt_func_on fails -> must unreg stp & wmt_msgcb without calling func_off
        self.lib.harness_reset()
        self.st = self.lib.harness_state().contents
        self.st.wmt_func_on_ret = 0
        self.assertEqual(self.lib.harness_run_probe(True, False, 2000, 0), -errno.EIO)
        self.assertEqual(self.st.alloc_balance, 0)
        self.assertEqual(self.st.wmt_func_off_calls, 0)
        self.assertEqual(self.st.stp_unreg_event_calls, 1)
        self.assertEqual(self.st.wmt_msgcb_unreg_calls, 1)

        # stp_is_ready fails -> must call func_off and unwind
        self.lib.harness_reset()
        self.st = self.lib.harness_state().contents
        self.st.stp_is_ready_ret = 0
        self.assertEqual(self.lib.harness_run_probe(True, False, 2000, 0), -errno.EIO)
        self.assertEqual(self.st.alloc_balance, 0)
        self.assertEqual(self.st.wmt_func_off_calls, 1)

        # Reset triggered during wmt_func_on -> must abort & unwind cleanly
        self.lib.harness_reset()
        self.st = self.lib.harness_state().contents
        self.st.trigger_reset_in_func_on = 1
        self.assertEqual(self.lib.harness_run_probe(True, True, 2000, 0), -errno.EIO)
        self.assertEqual(self.st.alloc_balance, 0)
        self.assertEqual(self.st.stp_send_data_calls, 0)
        self.assertEqual(self.st.wmt_func_off_calls, 1)

        # Short TX on send_sync=1 -> must power off & unwind cleanly
        self.lib.harness_reset()
        self.st = self.lib.harness_state().contents
        self.st.stp_send_data_ret = 5
        self.assertEqual(self.lib.harness_run_probe(True, True, 2000, 0), -errno.EIO)
        self.assertEqual(self.st.alloc_balance, 0)
        self.assertEqual(self.st.wmt_func_off_calls, 1)

        # wmt_func_off returns 0 -> still cleans callbacks and frees ctx
        self.lib.harness_reset()
        self.st = self.lib.harness_state().contents
        self.st.wmt_func_off_ret = 0
        self.assertEqual(self.lib.harness_run_probe(True, False, 2000, 0), 0)
        self.assertEqual(self.st.alloc_balance, 0)
        self.assertEqual(self.st.stp_unreg_event_calls, 1)
        self.assertEqual(self.st.wmt_msgcb_unreg_calls, 1)

    def test_asan_ubsan_lifecycle_and_unwind(self) -> None:
        tmp = Path(self.tmpdir.name)
        san_main = tmp / "san_main.c"
        san_bin = tmp / "san_bin"
        san_main.write_text(
            """#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

extern void harness_reset(void);
extern int harness_call_module_init_exit_default(void);
extern int harness_run_probe(bool power_on_v, bool send_sync_v,
                             uint32_t wait_ms_v, int use_null_ops);
extern int harness_test_send_sync_direct(const uint8_t *buf, size_t len,
                                         int send_twice);
extern void harness_set_rx_chunk(size_t idx, const uint8_t *data, size_t len);
extern void harness_call_callbacks_after_teardown(void);
extern int *harness_state(void);

int main(void)
{
    const uint8_t ok[] = "$PMTK000*32\\r\\n";
    const uint8_t bad[] = "$PMTK104*37\\r\\n";
    const uint8_t rx_ok[] = "$PMTK001,0,3*30\\r\\n";
    int *alloc_balance;

    harness_reset();
    alloc_balance = harness_state();
    assert(harness_call_module_init_exit_default() == 0);
    assert(*alloc_balance == 0);

    assert(harness_test_send_sync_direct(bad, sizeof(bad) - 1, 0) == -EPERM);
    assert(harness_test_send_sync_direct(ok, sizeof(ok) - 1, 1) == -EBUSY);
    assert(*alloc_balance == 0);

    harness_reset();
    harness_set_rx_chunk(0, rx_ok, sizeof(rx_ok) - 1);
    assert(harness_run_probe(true, false, 500, 0) == 0);
    assert(*alloc_balance == 0);

    harness_reset();
    harness_set_rx_chunk(0, rx_ok, sizeof(rx_ok) - 1);
    assert(harness_run_probe(true, true, 500, 0) == 0);
    assert(*alloc_balance == 0);
    harness_call_callbacks_after_teardown();

    harness_reset();
    assert(harness_run_probe(true, true, 500, 1) == -EINVAL);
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
