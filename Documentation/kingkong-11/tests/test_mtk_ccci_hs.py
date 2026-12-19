#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Host unit tests for pure MT6855 Gen97 CCCI HS1-HS3 helpers (#96).

Compiles drivers/soc/mediatek/mtk-ccci-hs.c directly with -Wall -Wextra -Werror
against minimal <linux/*.h> shims in a temporary directory and exercises only
synthetic fixtures (zero hardware access, zero stock binary blobs).
"""

from __future__ import annotations

import ctypes
import errno
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True

TESTS_DIR = Path(__file__).resolve().parent
REPO_ROOT = TESTS_DIR.parent.parent.parent
HS_C = REPO_ROOT / "drivers/soc/mediatek/mtk-ccci-hs.c"
HS_H = REPO_ROOT / "drivers/soc/mediatek/mtk-ccci-hs.h"
KCONFIG = REPO_ROOT / "drivers/soc/mediatek/Kconfig"
MAKEFILE = REPO_ROOT / "drivers/soc/mediatek/Makefile"
DEFCONFIG = REPO_ROOT / "arch/arm64/configs/omnipha_mt6855_defconfig"

CH_CONTROL_RX = 0
CH_CONTROL_TX = 1
CH_FS_RX = 14
CH_FS_TX = 15
CH_RPC_RX = 32
CH_RPC_TX = 33

FS_API_RESP_ID = 0xFFFF0000
FS_REQ_SEND_AGAIN = 0x80000000
FS_OP_OPEN = 0x1001
FS_OP_SEEK = 0x1002
FS_OP_READ = 0x1003
FS_OP_WRITE = 0x1004
FS_OP_CLOSE = 0x1005
FS_OP_GETFILESIZE = 0x1009
FS_OP_GETDISKINFO = 0x100E
FS_OP_GETATTRIBUTES = 0x1010
FS_OP_GETFILEDETAIL = 0x1025

FS_ATTR_READ_ONLY = 0x01
FS_ATTR_DIR = 0x10

FS_PATH_INVALID = 0
FS_PATH_ALLOWED_RO = 1
FS_PATH_SENSITIVE = 2
FS_PATH_UNKNOWN_DRIVE = 3
FS_PATH_SCRATCH = 4
FS_PATH_REAL_RW = 5

FS_ROOT_DENY = 0
FS_ROOT_SCRATCH = 1
FS_ROOT_REAL = 2

FS_OPEN_DIR = 0x00000800
FS_CREATE = 0x00010000
FS_CREATE_ALWAYS = 0x00020000
FS_READ_ONLY = 0x00000100
FS_NO_MORE_FILES = -6
FS_FILE_NOT_FOUND = -9
FS_DISK_FULL = -22
FS_DOS_DIR_ENTRY_SIZE = 52
FS_HANDLE_SCRATCH_BASE = 256

FS_NO_ERROR = 0
FS_PARAM_ERROR = -2
FS_INVALID_FILENAME = -3
FS_DRIVE_NOT_FOUND = -4
FS_FILE_NOT_FOUND = -9
FS_ACCESS_DENIED = -16
FS_PATH_NOT_FOUND = -19
FS_READ_ONLY_ERROR = -45
FS_PATH_OVER_LEN = -49

FS_DI_BASIC_INFO = 0x00000001
FS_DI_FREE_SPACE = 0x00000002
FS_DISKINFO_SIZE = 84
FS_FILE_DETAIL_SIZE = 24

MSG_MD_INIT_START_BOOT = 0
MSG_MD_NORMAL_BOOT = 0
MSG_MD_EX = 4
MSG_DRV_VER_ERROR = 5
MSG_MD_EX_REC_OK = 6
MSG_MD_EX_PASS = 8

CHK_ID_HS1 = 0x5555FFFF
MD_FEATURE_PATTERN = 0x49434343
AP_FEATURE_PATTERN = 0x43434349
FEATURE_COUNT = 64

HS1_LEGACY_SIZE = 16
HS1_FULL_SIZE = 240
HS2_V2_PKT_SIZE = 236
HS2_V2_1_PKT_SIZE = 172
SMEM_RUNTIME_AP_SIZE = 0x800
SMEM_RUNTIME_MD_SIZE = 0x800
SMEM_RUNTIME_TOTAL_SZ = 0x1000
GEN97_Q0_RX_SIZE = 0x14000
GEN97_Q0_TX_SIZE = 0x20000
GEN97_Q0_TOTAL_SIZE = 40 + GEN97_Q0_RX_SIZE + GEN97_Q0_TX_SIZE
RB_HDR_MAGIC = 0xEE0000EE
RB_FTR_MAGIC = 0xFF0000FF
RB_PKT_HDR_MAGIC = 0xAABBAABB
RB_PKT_FTR_MAGIC = 0xCCDDEEFF
RB_CURSOR_INIT = 0xFFFFFFFF

FEAT_NOT_EXIST = 0
FEAT_NOT_SUPPORT = 1
FEAT_MUST_SUPPORT = 2
FEAT_OPTIONAL_SUPPORT = 3
FEAT_BACKWARD_COMPAT = 4

FT_BOOT_INFO = 0
FT_EXCEPTION_SMEM = 1
FT_CCIF_SMEM = 2
FT_CCISM_SMEM = 14
FT_CCB_SMEM = 15
FT_DHL_RAW_SMEM = 16
FT_DT_NETD_SMEM = 17
FT_DT_USB_SMEM = 18
FT_AP_CCMNI_MTU = 20
FT_FAST_HEADER = 22
FT_LWA_SMEM = 25
FT_AUDIO_RAW_SMEM = 26
FT_MULTI_MD_MPU = 27
FT_CCISM_SMEM_EXP = 28
FT_MD_CONSYS_SMEM = 30
FT_MD_USIP_SMEM = 31
FT_NVRAM_CACHE_SMEM = 36
FT_MD_MEM_AP_VIEW_INF = 38
FT_AMMS_DRDI_COPY = 45

SMEM_USER_CCB_DHL = 1
SMEM_USER_CCB_MD_MONITOR = 2
SMEM_USER_CCB_META = 3
SMEM_USER_RAW_CCB_CTRL = 4
SMEM_USER_RAW_DHL = 5
SMEM_USER_RAW_NETD = 7
SMEM_USER_RAW_USB = 8
SMEM_USER_RAW_AUDIO = 9
SMEM_USER_RAW_LWA = 11
SMEM_USER_RAW_MDCCCI_DBG = 12
SMEM_USER_RAW_RUNTIME_DATA = 14
SMEM_USER_CCISM_SCP = 16
SMEM_USER_CCISM_MCU = 19
SMEM_USER_CCISM_MCU_EXP = 20
SMEM_USER_RAW_MD_CONSYS = 22
SMEM_USER_RAW_USIP = 24
SMEM_USER_MD_NVRAM_CACHE = 32
SMEM_USER_MD_DRDI = 41
SMEM_USER_MAX = 43

CTRL_INVALID = 0
CTRL_HS1 = 1
CTRL_HS3_READY = 2
CTRL_MD_EX = 3
CTRL_MD_EX_REC_OK = 4
CTRL_MD_EX_PASS = 5
CTRL_DRV_VER_ERROR = 6
CTRL_UNKNOWN = 7

STATE_GATED = 0
STATE_WAIT_HS1 = 1
STATE_WAIT_HS2_TX = 2
STATE_WAIT_HS3 = 3
STATE_READY = 4
STATE_EXCEPTION = 5
STATE_STOPPING = 6

EV_START = 1
EV_HS1 = 2
EV_HS2_SENT = 3
EV_FS_IN = 4
EV_FS_OUT = 5
EV_HS3 = 6
EV_MD_EX = 7
EV_MD_EX_REC_OK = 8
EV_MD_EX_PASS = 9
EV_WDT = 10
EV_STOP = 11

FAIL_NONE = 0
FAIL_HS1_TIMEOUT = 1
FAIL_HS2_TIMEOUT = 2
FAIL_WDT = 3
FAIL_EE = 4
FAIL_EX_REC_OK_TIMEOUT = 5
FAIL_EX_PASS_TIMEOUT = 6
FAIL_INVALID_TRANSITION = 7


class FeatCap(ctypes.Structure):
    _fields_ = [
        ("support_mask", ctypes.c_uint8),
        ("version", ctypes.c_uint8),
    ]


class Hs1Info(ctypes.Structure):
    _fields_ = [
        ("data0", ctypes.c_uint32),
        ("channel", ctypes.c_uint16),
        ("seq_num", ctypes.c_uint16),
        ("assert_bit", ctypes.c_bool),
        ("has_feature_query", ctypes.c_bool),
        ("features", FeatCap * FEATURE_COUNT),
    ]


class SmemDesc(ctypes.Structure):
    _fields_ = [
        ("md_view_phy", ctypes.c_uint32),
        ("size", ctypes.c_uint32),
    ]


class Hs2Cfg(ctypes.Structure):
    _fields_ = [
        ("md_gen", ctypes.c_uint32),
        ("booting_start_id", ctypes.c_uint32),
        ("boot_attributes", ctypes.c_uint32),
        ("ccmni_mtu", ctypes.c_uint32),
        ("sbp_code", ctypes.c_uint32),
        ("wm_id", ctypes.c_uint32),
        ("random_seed", ctypes.c_uint32),
        ("unix_sec", ctypes.c_uint64),
        ("tz_min", ctypes.c_uint32),
        ("dst_time", ctypes.c_uint32),
        ("c2k_flags", ctypes.c_uint32),
        ("mtee_enabled", ctypes.c_uint32),
        ("sib_size", ctypes.c_uint32),
        ("md_img_md_phy", ctypes.c_uint32),
        ("md_img_size", ctypes.c_uint32),
        ("bank0_ap_phy", ctypes.c_uint64),
        ("bank0_size", ctypes.c_uint32),
        ("bank4_nc_ap_phy", ctypes.c_uint64),
        ("bank4_nc_md_phy", ctypes.c_uint32),
        ("bank4_nc_size", ctypes.c_uint32),
        ("bank4_c_ap_phy", ctypes.c_uint64),
        ("bank4_c_md_phy", ctypes.c_uint32),
        ("bank4_c_size", ctypes.c_uint32),
        ("ap_features", FeatCap * FEATURE_COUNT),
        ("smem", SmemDesc * SMEM_USER_MAX),
    ]


class Hs2Result(ctypes.Structure):
    _fields_ = [
        ("sram_len", ctypes.c_uint32),
        ("smem_len", ctypes.c_uint32),
        ("multi_md_mpu_support", ctypes.c_bool),
        ("announced_smem_mask", ctypes.c_uint64),
        ("feature_count", ctypes.c_uint8),
    ]


class Hs3Info(ctypes.Structure):
    _fields_ = [
        ("data0", ctypes.c_uint32),
        ("channel", ctypes.c_uint16),
        ("seq_num", ctypes.c_uint16),
        ("assert_bit", ctypes.c_bool),
        ("boot_ready_id", ctypes.c_uint32),
    ]


class RingbufInfo(ctypes.Structure):
    _fields_ = [
        ("rx_read", ctypes.c_uint32),
        ("rx_write", ctypes.c_uint32),
        ("rx_len", ctypes.c_uint32),
        ("tx_read", ctypes.c_uint32),
        ("tx_write", ctypes.c_uint32),
        ("tx_len", ctypes.c_uint32),
        ("total_bytes", ctypes.c_uint32),
    ]


class EeDbgInfo(ctypes.Structure):
    _fields_ = [
        ("mdccci_seqerr", ctypes.c_uint32),
        ("mdccci_nonzero_words", ctypes.c_uint32),
        ("mdccci_head", ctypes.c_uint32 * 4),
        ("mdss_nonzero_words", ctypes.c_uint32),
        ("mdss_head", ctypes.c_uint32 * 4),
        ("has_ex_overview_v5", ctypes.c_bool),
        ("overview_verno", ctypes.c_uint32),
        ("core_num", ctypes.c_uint32),
        ("ex_type", ctypes.c_uint16),
        ("maincontent_type", ctypes.c_uint8),
        ("elm_status", ctypes.c_uint8),
        ("system_info1", ctypes.c_uint8),
        ("system_info2", ctypes.c_uint8),
        ("core_name", ctypes.c_char * 12),
        ("code1", ctypes.c_uint32),
        ("code2", ctypes.c_uint32),
        ("code3", ctypes.c_uint32),
        ("error_pc", ctypes.c_uint32),
        ("error_lr", ctypes.c_uint32),
        ("error_addr", ctypes.c_uint32),
        ("line_num", ctypes.c_uint32),
        ("offender", ctypes.c_char * 9),
        ("file_name", ctypes.c_char * 64),
    ]


class HsFsm(ctypes.Structure):
    _fields_ = [
        ("state", ctypes.c_int),
        ("fail_reason", ctypes.c_int),
        ("boot_deadline_ms", ctypes.c_uint64),
        ("ex_deadline_ms", ctypes.c_uint64),
        ("boot_timeout_ms", ctypes.c_uint32),
        ("ex_rec_ok_timeout_ms", ctypes.c_uint32),
        ("ex_pass_timeout_ms", ctypes.c_uint32),
        ("fs_ongoing", ctypes.c_bool),
        ("hs1_seen", ctypes.c_bool),
        ("hs2_sent", ctypes.c_bool),
        ("hs3_seen", ctypes.c_bool),
        ("ex_rec_ok_seen", ctypes.c_bool),
        ("ex_pass_seen", ctypes.c_bool),
    ]


class RpcArg(ctypes.Structure):
    _fields_ = [
        ("len", ctypes.c_uint32),
        ("data", ctypes.POINTER(ctypes.c_uint8)),
    ]


class RpcReq(ctypes.Structure):
    _fields_ = [
        ("data0", ctypes.c_uint32),
        ("data1", ctypes.c_uint32),
        ("channel", ctypes.c_uint16),
        ("seq_num", ctypes.c_uint16),
        ("assert_bit", ctypes.c_bool),
        ("reserved", ctypes.c_uint32),
        ("op_id", ctypes.c_uint32),
        ("para_num", ctypes.c_uint32),
        ("args", RpcArg * 6),
    ]


class FsReq(ctypes.Structure):
    _fields_ = [
        ("data0", ctypes.c_uint32),
        ("data1", ctypes.c_uint32),
        ("channel", ctypes.c_uint16),
        ("seq_num", ctypes.c_uint16),
        ("assert_bit", ctypes.c_bool),
        ("reserved", ctypes.c_uint32),
        ("op_id", ctypes.c_uint32),
        ("argc", ctypes.c_uint32),
        ("args", RpcArg * 6),
    ]


class FsDiskFacts(ctypes.Structure):
    _fields_ = [
        ("drive_letter", ctypes.c_char),
        ("write_protect", ctypes.c_bool),
        ("block_size", ctypes.c_uint32),
        ("total_blocks", ctypes.c_uint64),
        ("free_blocks", ctypes.c_uint64),
    ]


class FsFileDetail(ctypes.Structure):
    _fields_ = [
        ("mtime", ctypes.c_uint64),
        ("atime", ctypes.c_uint64),
        ("ctime", ctypes.c_uint64),
    ]


class SimEintAttr(ctypes.Structure):
    _fields_ = [
        ("has_irq", ctypes.c_bool),
        ("irq_num", ctypes.c_uint32),
        ("irq_flags", ctypes.c_uint32),
        ("has_debounce", ctypes.c_bool),
        ("debounce_us", ctypes.c_uint32),
        ("has_sockettype", ctypes.c_bool),
        ("sockettype", ctypes.c_uint32),
        ("has_dedicated", ctypes.c_bool),
        ("dedicated", ctypes.c_uint32),
        ("has_src_pin", ctypes.c_bool),
        ("src_pin", ctypes.c_uint32),
    ]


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
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int32_t s32;
typedef int64_t s64;
typedef uint32_t __le32;
#ifndef __packed
#define __packed __attribute__((__packed__))
#endif
#ifndef ARRAY_SIZE
#define ARRAY_SIZE(arr) (sizeof(arr) / sizeof((arr)[0]))
#endif
#define cpu_to_le32(x) ((__le32)(uint32_t)(x))
#define le32_to_cpu(x) ((uint32_t)(x))
#endif
"""
    )
    (linux_dir / "errno.h").write_text(
        """#ifndef _SHIM_LINUX_ERRNO_H
#define _SHIM_LINUX_ERRNO_H
#define EPERM 1
#define ENOENT 2
#define EIO 5
#define E2BIG 7
#define EAGAIN 11
#define ENOMEM 12
#define EACCES 13
#define EFAULT 14
#define EBUSY 16
#define EXIST 17
#define ENODEV 19
#define EINVAL 22
#define ENOSPC 28
#define ERANGE 34
#define EPROTO 71
#define EBADMSG 74
#define EOPNOTSUPP 95
#define ETIMEDOUT 110
#define EALREADY 114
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
    (linux_dir / "mutex.h").write_text(
        """#ifndef _SHIM_LINUX_MUTEX_H
#define _SHIM_LINUX_MUTEX_H
#include <pthread.h>
struct mutex {
    pthread_mutex_t m;
};
static inline void mutex_init(struct mutex *lock)
{
    pthread_mutex_init(&lock->m, NULL);
}
static inline void mutex_lock(struct mutex *lock)
{
    pthread_mutex_lock(&lock->m);
}
static inline void mutex_unlock(struct mutex *lock)
{
    pthread_mutex_unlock(&lock->m);
}
static inline void mutex_destroy(struct mutex *lock)
{
    pthread_mutex_destroy(&lock->m);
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
    uint16_t v;
    memcpy(&v, p, sizeof(v));
    return v;
}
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
static inline void put_unaligned_le64(uint64_t val, void *p)
{
    memcpy(p, &val, sizeof(val));
}
#endif
"""
    )


def _compile_hs_library(tmpdir: Path) -> ctypes.CDLL:
    cc = _find_compiler()
    if cc is None:
        raise RuntimeError("No host C compiler (clang or gcc) found")

    inc_dir = tmpdir / "include"
    _write_shims(inc_dir)

    src_dir = tmpdir / "src"
    src_dir.mkdir()
    shutil.copy2(HS_C, src_dir / "mtk-ccci-hs.c")
    shutil.copy2(HS_H, src_dir / "mtk-ccci-hs.h")

    so_path = tmpdir / "libmtk_ccci_hs.so"
    subprocess.run(
        [
            cc,
            "-O2",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-fPIC",
            "-shared",
            "-pthread",
            f"-I{inc_dir}",
            f"-I{src_dir}",
            str(src_dir / "mtk-ccci-hs.c"),
            "-o",
            str(so_path),
        ],
        check=True,
        capture_output=True,
        text=True,
    )

    lib = ctypes.CDLL(str(so_path))
    lib.mtk_ccci_parse_hs1.argtypes = [
        ctypes.c_void_p,
        ctypes.c_size_t,
        ctypes.POINTER(Hs1Info),
    ]
    lib.mtk_ccci_parse_hs1.restype = ctypes.c_int

    lib.mtk_ccci_hs2_cfg_init_gen97.argtypes = [ctypes.POINTER(Hs2Cfg)]
    lib.mtk_ccci_hs2_cfg_init_gen97.restype = None

    lib.mtk_ccci_build_hs2.argtypes = [
        ctypes.POINTER(Hs1Info),
        ctypes.POINTER(Hs2Cfg),
        ctypes.c_void_p,
        ctypes.c_size_t,
        ctypes.c_void_p,
        ctypes.c_size_t,
        ctypes.POINTER(Hs2Result),
    ]
    lib.mtk_ccci_build_hs2.restype = ctypes.c_int

    lib.mtk_ccci_check_hs3.argtypes = [
        ctypes.c_void_p,
        ctypes.c_size_t,
        ctypes.POINTER(Hs3Info),
    ]
    lib.mtk_ccci_check_hs3.restype = ctypes.c_int

    lib.mtk_ccci_classify_ctrl_msg.argtypes = [ctypes.c_void_p, ctypes.c_size_t]
    lib.mtk_ccci_classify_ctrl_msg.restype = ctypes.c_int

    lib.mtk_ccci_hs_fsm_init.argtypes = [ctypes.POINTER(HsFsm)]
    lib.mtk_ccci_hs_fsm_init.restype = None

    lib.mtk_ccci_hs_fsm_step.argtypes = [
        ctypes.POINTER(HsFsm),
        ctypes.c_int,
        ctypes.c_uint64,
    ]
    lib.mtk_ccci_hs_fsm_step.restype = ctypes.c_int

    lib.mtk_ccci_hs_fsm_tick.argtypes = [ctypes.POINTER(HsFsm), ctypes.c_uint64]
    lib.mtk_ccci_hs_fsm_tick.restype = ctypes.c_int

    lib.mtk_ccci_q0_ringbuf_inspect.argtypes = [
        ctypes.c_void_p,
        ctypes.c_size_t,
        ctypes.POINTER(RingbufInfo),
    ]
    lib.mtk_ccci_q0_ringbuf_inspect.restype = ctypes.c_int

    lib.mtk_ccci_q0_ringbuf_dequeue_ro.argtypes = [
        ctypes.c_void_p,
        ctypes.c_size_t,
        ctypes.POINTER(ctypes.c_uint32),
        ctypes.c_void_p,
        ctypes.c_size_t,
        ctypes.POINTER(ctypes.c_size_t),
    ]
    lib.mtk_ccci_q0_ringbuf_dequeue_ro.restype = ctypes.c_int

    lib.mtk_ccci_ringbuf_create.argtypes = [
        ctypes.c_void_p,
        ctypes.c_size_t,
        ctypes.c_uint32,
        ctypes.c_uint32,
        ctypes.POINTER(ctypes.c_uint32),
    ]
    lib.mtk_ccci_ringbuf_create.restype = ctypes.c_int

    lib.mtk_ccci_ccism_queue_geom_gen97.argtypes = [
        ctypes.c_uint32,
        ctypes.c_bool,
        ctypes.POINTER(ctypes.c_uint32),
        ctypes.POINTER(ctypes.c_uint32),
        ctypes.POINTER(ctypes.c_uint32),
    ]
    lib.mtk_ccci_ccism_queue_geom_gen97.restype = ctypes.c_int

    lib.mtk_ccci_ccism_ringbuf_total_size_gen97.argtypes = [ctypes.c_bool]
    lib.mtk_ccci_ccism_ringbuf_total_size_gen97.restype = ctypes.c_uint32

    lib.mtk_ccci_ccism_ringbuf_init_gen97.argtypes = [
        ctypes.c_void_p,
        ctypes.c_size_t,
        ctypes.c_bool,
        ctypes.POINTER(ctypes.c_uint32),
    ]
    lib.mtk_ccci_ccism_ringbuf_init_gen97.restype = ctypes.c_int

    lib.mtk_ccci_ccb_ctrl_init.argtypes = [
        ctypes.c_void_p,
        ctypes.c_size_t,
        ctypes.POINTER(ctypes.c_uint32),
    ]
    lib.mtk_ccci_ccb_ctrl_init.restype = ctypes.c_int

    lib.mtk_ccci_ringbuf_inspect_q.argtypes = [
        ctypes.c_void_p,
        ctypes.c_size_t,
        ctypes.POINTER(RingbufInfo),
    ]
    lib.mtk_ccci_ringbuf_inspect_q.restype = ctypes.c_int

    lib.mtk_ccci_parse_ee_smem.argtypes = [
        ctypes.c_void_p,
        ctypes.c_size_t,
        ctypes.c_void_p,
        ctypes.c_size_t,
        ctypes.POINTER(EeDbgInfo),
    ]
    lib.mtk_ccci_parse_ee_smem.restype = ctypes.c_int

    lib.mtk_ccci_ringbuf_dequeue_rx.argtypes = [
        ctypes.c_void_p,
        ctypes.c_size_t,
        ctypes.c_void_p,
        ctypes.c_size_t,
        ctypes.POINTER(ctypes.c_size_t),
    ]
    lib.mtk_ccci_ringbuf_dequeue_rx.restype = ctypes.c_int

    lib.mtk_ccci_ringbuf_enqueue_tx.argtypes = [
        ctypes.c_void_p,
        ctypes.c_size_t,
        ctypes.c_void_p,
        ctypes.c_size_t,
    ]
    lib.mtk_ccci_ringbuf_enqueue_tx.restype = ctypes.c_int

    lib.mtk_ccci_rpc_parse_req.argtypes = [
        ctypes.c_void_p,
        ctypes.c_size_t,
        ctypes.POINTER(RpcReq),
    ]
    lib.mtk_ccci_rpc_parse_req.restype = ctypes.c_int

    lib.mtk_ccci_rpc_build_reply.argtypes = [
        ctypes.POINTER(RpcReq),
        ctypes.c_uint16,
        ctypes.c_bool,
        ctypes.POINTER(RpcArg),
        ctypes.c_uint32,
        ctypes.c_void_p,
        ctypes.c_size_t,
        ctypes.POINTER(ctypes.c_size_t),
    ]
    lib.mtk_ccci_rpc_build_reply.restype = ctypes.c_int

    lib.mtk_ccci_rpc_map_gpio_name.argtypes = [ctypes.c_char_p, ctypes.c_size_t]
    lib.mtk_ccci_rpc_map_gpio_name.restype = ctypes.c_char_p

    lib.mtk_ccci_rpc_eint_attr_val.argtypes = [
        ctypes.POINTER(SimEintAttr),
        ctypes.c_uint32,
        ctypes.POINTER(ctypes.c_int),
    ]
    lib.mtk_ccci_rpc_eint_attr_val.restype = ctypes.c_int

    lib.mtk_ccci_fs_parse_req.argtypes = [
        ctypes.c_void_p,
        ctypes.c_size_t,
        ctypes.POINTER(FsReq),
    ]
    lib.mtk_ccci_fs_parse_req.restype = ctypes.c_int

    lib.mtk_ccci_fs_build_reply.argtypes = [
        ctypes.POINTER(FsReq),
        ctypes.c_uint16,
        ctypes.c_bool,
        ctypes.POINTER(RpcArg),
        ctypes.c_uint32,
        ctypes.c_void_p,
        ctypes.c_size_t,
        ctypes.POINTER(ctypes.c_size_t),
    ]
    lib.mtk_ccci_fs_build_reply.restype = ctypes.c_int

    lib.mtk_ccci_fs_classify_wpath.argtypes = [
        ctypes.POINTER(ctypes.c_uint8),
        ctypes.c_size_t,
        ctypes.c_char_p,
        ctypes.c_size_t,
        ctypes.POINTER(ctypes.c_int),
    ]
    lib.mtk_ccci_fs_classify_wpath.restype = ctypes.c_int

    lib.mtk_ccci_fs_classify_wpath_ex.argtypes = [
        ctypes.POINTER(ctypes.c_uint8),
        ctypes.c_size_t,
        ctypes.c_char_p,
        ctypes.c_size_t,
        ctypes.POINTER(ctypes.c_char_p),
        ctypes.POINTER(ctypes.c_int),
    ]
    lib.mtk_ccci_fs_classify_wpath_ex.restype = ctypes.c_int

    lib.mtk_ccci_fs_classify_wpath_mode.argtypes = [
        ctypes.POINTER(ctypes.c_uint8),
        ctypes.c_size_t,
        ctypes.c_bool,
        ctypes.c_bool,
        ctypes.POINTER(ctypes.c_char),
        ctypes.c_char_p,
        ctypes.c_size_t,
        ctypes.POINTER(ctypes.c_char_p),
        ctypes.POINTER(ctypes.c_int),
    ]
    lib.mtk_ccci_fs_classify_wpath_mode.restype = ctypes.c_int

    lib.mtk_ccci_fs_classify_disk_name.argtypes = [
        ctypes.POINTER(ctypes.c_uint8),
        ctypes.c_size_t,
        ctypes.POINTER(ctypes.c_char),
        ctypes.POINTER(ctypes.c_char_p),
        ctypes.POINTER(ctypes.c_int),
    ]
    lib.mtk_ccci_fs_classify_disk_name.restype = ctypes.c_int

    lib.mtk_ccci_fs_classify_disk_name_ex.argtypes = [
        ctypes.POINTER(ctypes.c_uint8),
        ctypes.c_size_t,
        ctypes.POINTER(ctypes.c_char),
        ctypes.POINTER(ctypes.c_char_p),
        ctypes.POINTER(ctypes.c_char_p),
        ctypes.POINTER(ctypes.c_int),
    ]
    lib.mtk_ccci_fs_classify_disk_name_ex.restype = ctypes.c_int

    lib.mtk_ccci_fs_classify_wpath_root_mode.argtypes = [
        ctypes.POINTER(ctypes.c_uint8),
        ctypes.c_size_t,
        ctypes.c_int,
        ctypes.c_bool,
        ctypes.POINTER(ctypes.c_char),
        ctypes.c_char_p,
        ctypes.c_size_t,
        ctypes.POINTER(ctypes.c_char_p),
        ctypes.POINTER(ctypes.c_int),
    ]
    lib.mtk_ccci_fs_classify_wpath_root_mode.restype = ctypes.c_int

    lib.mtk_ccci_fs_classify_disk_name_root_mode.argtypes = [
        ctypes.POINTER(ctypes.c_uint8),
        ctypes.c_size_t,
        ctypes.c_int,
        ctypes.POINTER(ctypes.c_char),
        ctypes.POINTER(ctypes.c_char_p),
        ctypes.POINTER(ctypes.c_char_p),
        ctypes.POINTER(ctypes.c_int),
    ]
    lib.mtk_ccci_fs_classify_disk_name_root_mode.restype = ctypes.c_int

    lib.mtk_ccci_real_drive_label.argtypes = [ctypes.c_char]
    lib.mtk_ccci_real_drive_label.restype = ctypes.c_char_p

    lib.mtk_ccci_fs_attr_from_mode.argtypes = [ctypes.c_uint32]
    lib.mtk_ccci_fs_attr_from_mode.restype = ctypes.c_int

    lib.mtk_ccci_fs_encode_disk_info.argtypes = [
        ctypes.POINTER(FsDiskFacts),
        ctypes.c_void_p,
        ctypes.c_size_t,
    ]
    lib.mtk_ccci_fs_encode_disk_info.restype = ctypes.c_int

    lib.mtk_ccci_fs_encode_file_detail.argtypes = [
        ctypes.POINTER(FsFileDetail),
        ctypes.c_void_p,
        ctypes.c_size_t,
    ]
    lib.mtk_ccci_fs_encode_file_detail.restype = ctypes.c_int
    return lib


def make_ccci_hdr(
    data0: int,
    data1: int,
    ch: int,
    seq: int = 0,
    assert_bit: bool = False,
    reserved: int = 0,
) -> bytes:
    word2 = (ch & 0xFFFF) | ((seq & 0x7FFF) << 16) | (0x80000000 if assert_bit else 0)
    return struct.pack("<IIII", data0, data1, word2, reserved)


def make_hs1_full(
    features: dict[int, tuple[int, int]] | None = None,
    data0: int = 0x10203040,
    seq: int = 0x15,
    assert_bit: bool = False,
    head_pat: int = MD_FEATURE_PATTERN,
    tail_pat: int = MD_FEATURE_PATTERN,
) -> bytearray:
    buf = bytearray(HS1_FULL_SIZE)
    buf[0:16] = make_ccci_hdr(
        data0, MSG_MD_INIT_START_BOOT, CH_CONTROL_RX, seq, assert_bit, CHK_ID_HS1
    )
    struct.pack_into("<I", buf, 16, head_pat)
    if features:
        for fid, (mask, ver) in features.items():
            buf[20 + fid] = (mask & 0x0F) | ((ver & 0x0F) << 4)
    struct.pack_into("<I", buf, 20 + FEATURE_COUNT, tail_pat)
    return buf


def make_gen97_md_features() -> dict[int, tuple[int, int]]:
    feats = {
        FT_BOOT_INFO: (FEAT_MUST_SUPPORT, 0),
        FT_EXCEPTION_SMEM: (FEAT_MUST_SUPPORT, 0),
        FT_CCIF_SMEM: (FEAT_MUST_SUPPORT, 0),
        FT_DT_NETD_SMEM: (FEAT_MUST_SUPPORT, 0),
        FT_DT_USB_SMEM: (FEAT_MUST_SUPPORT, 0),
        FT_AP_CCMNI_MTU: (FEAT_MUST_SUPPORT, 0),
        FT_MULTI_MD_MPU: (FEAT_MUST_SUPPORT, 0),
        FT_CCISM_SMEM_EXP: (FEAT_MUST_SUPPORT, 0),
        FT_MD_CONSYS_SMEM: (FEAT_MUST_SUPPORT, 0),
        FT_MD_USIP_SMEM: (FEAT_OPTIONAL_SUPPORT, 0),
        FT_NVRAM_CACHE_SMEM: (FEAT_MUST_SUPPORT, 0),
        FT_MD_MEM_AP_VIEW_INF: (FEAT_OPTIONAL_SUPPORT, 0),
        FT_AMMS_DRDI_COPY: (FEAT_MUST_SUPPORT, 0),
        FT_CCB_SMEM: (FEAT_MUST_SUPPORT, 0),
        FT_DHL_RAW_SMEM: (FEAT_MUST_SUPPORT, 0),
        FT_LWA_SMEM: (FEAT_MUST_SUPPORT, 0),
        FT_AUDIO_RAW_SMEM: (FEAT_MUST_SUPPORT, 0),
    }
    return feats


def populate_synthetic_kk11_cfg(lib: ctypes.CDLL) -> Hs2Cfg:
    cfg = Hs2Cfg()
    lib.mtk_ccci_hs2_cfg_init_gen97(ctypes.byref(cfg))
    cfg.booting_start_id = 0x5A000001
    cfg.boot_attributes = 0x1
    cfg.sbp_code = 0x123
    cfg.wm_id = 0x45
    cfg.random_seed = 0xCAFEBABE
    cfg.unix_sec = 1797535200
    cfg.tz_min = 60
    cfg.dst_time = 0
    cfg.sib_size = 0x00800000
    cfg.md_img_md_phy = 0x01000000
    cfg.md_img_size = 0x03600000

    cfg.bank0_ap_phy = 0x170000000
    cfg.bank0_size = 0x0AE00000
    cfg.bank4_nc_ap_phy = 0x17AE00000
    cfg.bank4_nc_md_phy = 0x40000000
    cfg.bank4_nc_size = 0x01000000
    cfg.bank4_c_ap_phy = 0x17BE00000
    cfg.bank4_c_md_phy = 0x48000000
    cfg.bank4_c_size = 0x02600000

    regions = {
        SMEM_USER_RAW_MDCCCI_DBG: (0x40000000, 0x00010000),
        SMEM_USER_RAW_RUNTIME_DATA: (0x40010000, 0x00001000),
        SMEM_USER_CCISM_MCU: (0x40020000, 0x000B4400),
        SMEM_USER_CCISM_MCU_EXP: (0x400D4400, 0x0001E400),
        SMEM_USER_RAW_LWA: (0x40100000, 0x00100000),
        SMEM_USER_RAW_AUDIO: (0x40200000, 0x00008000),
        SMEM_USER_RAW_MD_CONSYS: (0x40210000, 0x00040000),
        SMEM_USER_RAW_USIP: (0x40250000, 0x00020000),
        SMEM_USER_MD_NVRAM_CACHE: (0x40270000, 0x00100000),
        SMEM_USER_CCB_DHL: (0x48000000, 0x00400000),
        SMEM_USER_CCB_MD_MONITOR: (0x48400000, 0x00100000),
        SMEM_USER_CCB_META: (0x48500000, 0x00100000),
        SMEM_USER_RAW_CCB_CTRL: (0x48600000, 0x00004000),
        SMEM_USER_RAW_DHL: (0x48610000, 0x00400000),
        SMEM_USER_RAW_NETD: (0x48A10000, 0x00040000),
        SMEM_USER_RAW_USB: (0x48A50000, 0x00040000),
        SMEM_USER_MD_DRDI: (0x48A90000, 0x00020000),
    }
    for uid, (phy, sz) in regions.items():
        cfg.smem[uid].md_view_phy = phy
        cfg.smem[uid].size = sz
    return cfg


def decode_smem_tlvs(buf: bytes, total_len: int) -> dict[int, tuple[int, int, bytes]]:
    tlvs: dict[int, tuple[int, int, bytes]] = {}
    pos = 0
    while pos < total_len:
        fid, support_info, _r0, _r1, data_len = struct.unpack_from("<BBBBI", buf, pos)
        pos += 8
        payload = buf[pos : pos + data_len]
        pos += data_len
        tlvs[fid] = (support_info & 0x0F, (support_info >> 4) & 0x0F, payload)
    assert pos == total_len
    return tlvs


class TestMtkCcciHs(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls._tmpdir = tempfile.TemporaryDirectory()
        cls.lib = _compile_hs_library(Path(cls._tmpdir.name))

    @classmethod
    def tearDownClass(cls) -> None:
        cls._tmpdir.cleanup()

    def test_kconfig_makefile_and_purity(self) -> None:
        kcfg = KCONFIG.read_text()
        self.assertIn("config MTK_CCCI_HS", kcfg)
        md1_block = kcfg.split("config MTK_MD1_BOOT", 1)[1].split("config MTK_CCCI_HS", 1)[0]
        self.assertIn("\tselect MTK_CCCI_HS\n", md1_block)
        block = kcfg.split("config MTK_CCCI_HS", 1)[1].split("config MTK_DPMAIF_DESC", 1)[0]
        self.assertIn("\tdepends on ARCH_MEDIATEK && ARM64\n", block)
        self.assertIn("\tdefault n\n", block)

        mk = MAKEFILE.read_text()
        self.assertIn("obj-$(CONFIG_MTK_CCCI_HS) += mtk-ccci-hs.o", mk)

        defcfg = DEFCONFIG.read_text()
        self.assertNotIn("CONFIG_MTK_CCCI_HS=y", defcfg)
        self.assertNotIn("CONFIG_MTK_CCCI_HS=m", defcfg)

        forbidden = (
            r"\bioremap\b",
            r"\bof_iomap\b",
            r"\breadl(?:_relaxed)?\b",
            r"\bwritel(?:_relaxed)?\b",
            r"\bioread32\b",
            r"\biowrite32\b",
            r"\brequest_(?:threaded_)?irq\b",
            r"\barm_smccc_smc\b",
            r"\bdevm_",
            r"\bk[zm]alloc\b",
            r"\bvmalloc\b",
        )
        combined = HS_C.read_text() + "\n" + HS_H.read_text()
        for pat in forbidden:
            self.assertIsNone(re.search(pat, combined), f"Forbidden symbol {pat} found")

    def test_classify_ctrl_msg_and_hs1_parse(self) -> None:
        cases = [
            (make_ccci_hdr(0, MSG_MD_INIT_START_BOOT, CH_CONTROL_RX, 0, False, CHK_ID_HS1), CTRL_HS1),
            (make_ccci_hdr(0, MSG_MD_NORMAL_BOOT, CH_CONTROL_RX, 1, False, 0), CTRL_HS3_READY),
            (make_ccci_hdr(0, MSG_MD_NORMAL_BOOT, CH_CONTROL_RX, 2, False, 0x11223344), CTRL_HS3_READY),
            (make_ccci_hdr(0x45584350, MSG_MD_EX, CH_CONTROL_RX, 3, True, 0), CTRL_MD_EX),
            (make_ccci_hdr(0, MSG_MD_EX_REC_OK, CH_CONTROL_RX, 4, True, 0), CTRL_MD_EX_REC_OK),
            (make_ccci_hdr(0, MSG_MD_EX_PASS, CH_CONTROL_RX, 5, True, 0), CTRL_MD_EX_PASS),
            (make_ccci_hdr(0, MSG_DRV_VER_ERROR, CH_CONTROL_RX, 6, False, 0), CTRL_DRV_VER_ERROR),
            (make_ccci_hdr(0, 0x99, CH_CONTROL_RX, 7, False, 0), CTRL_UNKNOWN),
            (make_ccci_hdr(0, 0, CH_CONTROL_TX, 0, False, CHK_ID_HS1), CTRL_INVALID),
        ]
        for pkt, expected in cases:
            raw = (ctypes.c_uint8 * len(pkt)).from_buffer_copy(pkt)
            self.assertEqual(self.lib.mtk_ccci_classify_ctrl_msg(raw, len(pkt)), expected)
        self.assertEqual(self.lib.mtk_ccci_classify_ctrl_msg(None, 16), CTRL_INVALID)
        short = (ctypes.c_uint8 * 15)()
        self.assertEqual(self.lib.mtk_ccci_classify_ctrl_msg(short, 15), CTRL_INVALID)

        hs1_buf = make_hs1_full(
            {FT_BOOT_INFO: (FEAT_MUST_SUPPORT, 2), FT_MULTI_MD_MPU: (FEAT_MUST_SUPPORT, 1)},
            data0=0xAABBCCDD,
            seq=0x2A,
            assert_bit=True,
        )
        raw_hs1 = (ctypes.c_uint8 * len(hs1_buf)).from_buffer(hs1_buf)
        info = Hs1Info()
        rc = self.lib.mtk_ccci_parse_hs1(raw_hs1, len(hs1_buf), ctypes.byref(info))
        self.assertEqual(rc, 0)
        self.assertTrue(info.has_feature_query)
        self.assertEqual(info.data0, 0xAABBCCDD)
        self.assertEqual(info.channel, CH_CONTROL_RX)
        self.assertEqual(info.seq_num, 0x2A)
        self.assertTrue(info.assert_bit)
        self.assertEqual(info.features[FT_BOOT_INFO].support_mask, FEAT_MUST_SUPPORT)
        self.assertEqual(info.features[FT_BOOT_INFO].version, 2)
        self.assertEqual(info.features[FT_MULTI_MD_MPU].support_mask, FEAT_MUST_SUPPORT)
        self.assertEqual(info.features[FT_MULTI_MD_MPU].version, 1)

        legacy = make_ccci_hdr(0x11, MSG_MD_INIT_START_BOOT, CH_CONTROL_RX, 5, False, CHK_ID_HS1)
        raw_leg = (ctypes.c_uint8 * len(legacy)).from_buffer_copy(legacy)
        rc = self.lib.mtk_ccci_parse_hs1(raw_leg, len(legacy), ctypes.byref(info))
        self.assertEqual(rc, 0)
        self.assertFalse(info.has_feature_query)
        self.assertEqual(info.seq_num, 5)

        bad_tail = make_hs1_full(tail_pat=0xDEADBEEF)
        self.assertEqual(
            self.lib.mtk_ccci_parse_hs1((ctypes.c_uint8 * 240).from_buffer(bad_tail), 240, ctypes.byref(info)),
            -errno.EBADMSG,
        )
        bad_hdr = make_ccci_hdr(0, MSG_MD_EX, CH_CONTROL_RX, 0, False, CHK_ID_HS1)
        self.assertEqual(
            self.lib.mtk_ccci_parse_hs1((ctypes.c_uint8 * 16).from_buffer_copy(bad_hdr), 16, ctypes.byref(info)),
            -errno.EPROTO,
        )
        self.assertEqual(self.lib.mtk_ccci_parse_hs1(raw_leg, 17, ctypes.byref(info)), -errno.EINVAL)
        self.assertEqual(self.lib.mtk_ccci_parse_hs1(None, 240, ctypes.byref(info)), -errno.EINVAL)

    def test_hs2_build_v2_1_and_v2_layouts(self) -> None:
        hs1_buf = make_hs1_full(make_gen97_md_features())
        hs1 = Hs1Info()
        self.assertEqual(
            self.lib.mtk_ccci_parse_hs1((ctypes.c_uint8 * 240).from_buffer(hs1_buf), 240, ctypes.byref(hs1)),
            0,
        )
        cfg = populate_synthetic_kk11_cfg(self.lib)
        sram = (ctypes.c_uint8 * 0x100)()
        smem = (ctypes.c_uint8 * SMEM_RUNTIME_AP_SIZE)()
        res = Hs2Result()

        rc = self.lib.mtk_ccci_build_hs2(
            ctypes.byref(hs1),
            ctypes.byref(cfg),
            sram,
            len(sram),
            smem,
            len(smem),
            ctypes.byref(res),
        )
        self.assertEqual(rc, 0)
        self.assertTrue(res.multi_md_mpu_support)
        self.assertEqual(res.sram_len, HS2_V2_1_PKT_SIZE)
        self.assertEqual(res.feature_count, FEATURE_COUNT)
        self.assertGreater(res.smem_len, 0)
        self.assertLessEqual(res.smem_len, SMEM_RUNTIME_AP_SIZE)

        sram_bytes = bytes(sram[: res.sram_len])
        d0, d1, w2, rsv = struct.unpack_from("<IIII", sram_bytes, 0)
        self.assertEqual((d0, d1, w2 & 0xFFFF, rsv), (0, HS2_V2_1_PKT_SIZE, CH_CONTROL_TX, CHK_ID_HS1))
        self.assertEqual(struct.unpack_from("<I", sram_bytes, 16)[0], AP_FEATURE_PATTERN)
        self.assertEqual(sram_bytes[16 + 5], 0x10)
        shm_sup, ap_rt, ap_sz, md_rt, md_sz, nc_phy, nc_sz, c_phy, c_sz = struct.unpack_from(
            "<IIIIIIIII", sram_bytes, 16 + 0x44
        )
        self.assertEqual(shm_sup, 2)
        self.assertEqual((ap_rt, ap_sz), (0x40010000, 0x800))
        self.assertEqual((md_rt, md_sz), (0x40010800, 0x800))
        self.assertEqual((nc_phy, nc_sz), (cfg.bank4_nc_md_phy, cfg.bank4_nc_size))
        self.assertEqual((c_phy, c_sz), (cfg.bank4_c_md_phy, cfg.bank4_c_size))
        self.assertEqual(struct.unpack_from("<I", sram_bytes, 16 + 0x98)[0], AP_FEATURE_PATTERN)

        tlvs = decode_smem_tlvs(bytes(smem[: res.smem_len]), res.smem_len)
        self.assertEqual(len(tlvs), FEATURE_COUNT)
        self.assertEqual(
            struct.unpack_from("<IIII", tlvs[FT_BOOT_INFO][2], 0),
            (CH_CONTROL_RX, cfg.booting_start_id, cfg.boot_attributes, 0),
        )
        self.assertEqual(
            struct.unpack_from("<II", tlvs[FT_CCIF_SMEM][2], 0),
            (0x40020000, 0x000B4280),
        )
        self.assertEqual(self.lib.mtk_ccci_ccism_ringbuf_total_size_gen97(False), 0x000B4280)
        self.assertEqual(self.lib.mtk_ccci_ccism_ringbuf_total_size_gen97(True), 0x0001E280)
        self.assertEqual(
            struct.unpack_from("<II", tlvs[FT_CCISM_SMEM_EXP][2], 0),
            (0x400D4400, 0x0001E400),
        )
        self.assertEqual(struct.unpack_from("<I", tlvs[FT_AP_CCMNI_MTU][2], 0)[0], 3584 - 128)
        self.assertEqual(len(tlvs[FT_MD_MEM_AP_VIEW_INF][2]), 48)
        for uid in (
            SMEM_USER_RAW_RUNTIME_DATA,
            SMEM_USER_RAW_MDCCCI_DBG,
            SMEM_USER_CCISM_MCU,
            SMEM_USER_CCISM_MCU_EXP,
            SMEM_USER_CCB_DHL,
            SMEM_USER_RAW_CCB_CTRL,
        ):
            self.assertTrue(res.announced_smem_mask & (1 << uid), f"uid {uid} not announced")

        # Legacy v2 path (without FT_MULTI_MD_MPU)
        md_feats_v2 = make_gen97_md_features()
        del md_feats_v2[FT_MULTI_MD_MPU]
        hs1_v2_buf = make_hs1_full(md_feats_v2)
        hs1_v2 = Hs1Info()
        self.assertEqual(
            self.lib.mtk_ccci_parse_hs1((ctypes.c_uint8 * 240).from_buffer(hs1_v2_buf), 240, ctypes.byref(hs1_v2)),
            0,
        )
        self.assertEqual(
            self.lib.mtk_ccci_build_hs2(
                ctypes.byref(hs1_v2),
                ctypes.byref(cfg),
                sram,
                len(sram),
                smem,
                len(smem),
                ctypes.byref(res),
            ),
            0,
        )
        self.assertFalse(res.multi_md_mpu_support)
        self.assertEqual(res.sram_len, HS2_V2_PKT_SIZE)
        self.assertEqual(struct.unpack_from("<I", bytes(sram[: res.sram_len]), 16 + 0x44)[0], 1)
        self.assertEqual(struct.unpack_from("<I", bytes(sram[: res.sram_len]), 16 + 0x60)[0], AP_FEATURE_PATTERN)

        # Error checks: unsupported MUST_SUPPORT feature, undersized buffers, missing runtime SMEM
        cfg.ap_features[FT_BOOT_INFO].support_mask = FEAT_NOT_SUPPORT
        self.assertEqual(
            self.lib.mtk_ccci_build_hs2(
                ctypes.byref(hs1), ctypes.byref(cfg), sram, len(sram), smem, len(smem), ctypes.byref(res)
            ),
            -errno.EOPNOTSUPP,
        )
        cfg.ap_features[FT_BOOT_INFO].support_mask = FEAT_MUST_SUPPORT
        self.assertEqual(
            self.lib.mtk_ccci_build_hs2(
                ctypes.byref(hs1), ctypes.byref(cfg), sram, HS2_V2_1_PKT_SIZE - 1, smem, len(smem), ctypes.byref(res)
            ),
            -errno.ENOSPC,
        )
        self.assertEqual(
            self.lib.mtk_ccci_build_hs2(
                ctypes.byref(hs1), ctypes.byref(cfg), sram, len(sram), smem, 32, ctypes.byref(res)
            ),
            -errno.ENOSPC,
        )
        cfg.smem[SMEM_USER_RAW_RUNTIME_DATA].size = 0x400
        self.assertEqual(
            self.lib.mtk_ccci_build_hs2(
                ctypes.byref(hs1), ctypes.byref(cfg), sram, len(sram), smem, len(smem), ctypes.byref(res)
            ),
            -errno.EINVAL,
        )

    def test_hs2_ccism_smem_feature14_negotiation_and_bounds(self) -> None:
        sram = (ctypes.c_uint8 * HS2_V2_1_PKT_SIZE)()
        smem = (ctypes.c_uint8 * SMEM_RUNTIME_AP_SIZE)()
        res = Hs2Result()

        def build_with_feat14(
            md_mask: int,
            md_ver: int = 0,
            scp_phy: int = 0x40020000,
            scp_sz: int = 0x8000,
            ap_mask: int | None = None,
        ) -> tuple[int, dict[int, tuple[int, int, bytes]]]:
            feats = make_gen97_md_features()
            feats[FT_CCISM_SMEM] = (md_mask, md_ver)
            hs1_buf = make_hs1_full(feats)
            hs1 = Hs1Info()
            self.assertEqual(
                self.lib.mtk_ccci_parse_hs1(
                    (ctypes.c_uint8 * 240).from_buffer(hs1_buf), 240, ctypes.byref(hs1)
                ),
                0,
            )
            cfg = populate_synthetic_kk11_cfg(self.lib)
            if ap_mask is None:
                self.assertEqual(cfg.ap_features[FT_CCISM_SMEM].support_mask, FEAT_MUST_SUPPORT)
            else:
                cfg.ap_features[FT_CCISM_SMEM].support_mask = ap_mask
            cfg.smem[SMEM_USER_CCISM_SCP].md_view_phy = scp_phy
            cfg.smem[SMEM_USER_CCISM_SCP].size = scp_sz
            rc = self.lib.mtk_ccci_build_hs2(
                ctypes.byref(hs1),
                ctypes.byref(cfg),
                sram,
                len(sram),
                smem,
                len(smem),
                ctypes.byref(res),
            )
            if rc != 0:
                return rc, {}
            return rc, decode_smem_tlvs(bytes(smem[: res.smem_len]), res.smem_len)

        # MD MUST_SUPPORT & OPTIONAL_SUPPORT (ver=0) negotiate MUST_SUPPORT with 8B LE payload
        for md_mask in (FEAT_MUST_SUPPORT, FEAT_OPTIONAL_SUPPORT):
            rc, tlvs = build_with_feat14(md_mask, 0, 0x40020000, 0x8000)
            self.assertEqual(rc, 0)
            mask, ver, payload = tlvs[FT_CCISM_SMEM]
            self.assertEqual((mask, ver, len(payload)), (FEAT_MUST_SUPPORT, 0, 8))
            self.assertEqual(struct.unpack_from("<II", payload, 0), (0x40020000, 0x8000))
            self.assertTrue(res.announced_smem_mask & (1 << SMEM_USER_CCISM_SCP))

        # Optional version mismatch yields NOT_SUPPORT with zero-length payload
        rc, tlvs = build_with_feat14(FEAT_OPTIONAL_SUPPORT, 1, 0x40020000, 0x8000)
        self.assertEqual(rc, 0)
        self.assertEqual(tlvs[FT_CCISM_SMEM], (FEAT_NOT_SUPPORT, 0, b""))
        self.assertFalse(res.announced_smem_mask & (1 << SMEM_USER_CCISM_SCP))

        # Unsupported by modem (NOT_SUPPORT / NOT_EXIST) stays disabled with 0B payload
        for md_mask, exp_mask in ((FEAT_NOT_SUPPORT, FEAT_NOT_SUPPORT), (FEAT_NOT_EXIST, FEAT_NOT_EXIST)):
            rc, tlvs = build_with_feat14(md_mask, 0, 0, 0)
            self.assertEqual(rc, 0)
            self.assertEqual(tlvs[FT_CCISM_SMEM], (exp_mask, 0, b""))
            self.assertFalse(res.announced_smem_mask & (1 << SMEM_USER_CCISM_SCP))

        # Negotiation error when MD requires MUST_SUPPORT and AP disables it
        rc, _ = build_with_feat14(FEAT_MUST_SUPPORT, 0, 0x40020000, 0x8000, ap_mask=FEAT_NOT_SUPPORT)
        self.assertEqual(rc, -errno.EOPNOTSUPP)

        # Missing, zero, overflowing, or out-of-bank4-NC region must fail instead of announcing
        for bad_phy, bad_sz in (
            (0, 0x8000),
            (0x40020000, 0),
            (0, 0),
            (0xFFFFC000, 0x8000),
            (0x48000000, 0x8000),
        ):
            rc, _ = build_with_feat14(FEAT_OPTIONAL_SUPPORT, 0, bad_phy, bad_sz)
            self.assertEqual(rc, -errno.EINVAL)

    def test_hs2_ccif_smem_feature2_ring_size_and_bounds(self) -> None:
        sram = (ctypes.c_uint8 * HS2_V2_1_PKT_SIZE)()
        smem = (ctypes.c_uint8 * SMEM_RUNTIME_AP_SIZE)()
        res = Hs2Result()
        ring_total = self.lib.mtk_ccci_ccism_ringbuf_total_size_gen97(False)
        self.assertEqual(ring_total, 737920)
        self.assertEqual(ring_total, 0x000B4280)

        def build_with_feat2(
            md_mask: int,
            md_ver: int = 0,
            mcu_phy: int = 0x40020000,
            mcu_sz: int = 0x000B4400,
            ap_mask: int | None = None,
        ) -> tuple[int, dict[int, tuple[int, int, bytes]]]:
            feats = make_gen97_md_features()
            feats[FT_CCIF_SMEM] = (md_mask, md_ver)
            hs1_buf = make_hs1_full(feats)
            hs1 = Hs1Info()
            self.assertEqual(
                self.lib.mtk_ccci_parse_hs1(
                    (ctypes.c_uint8 * 240).from_buffer(hs1_buf), 240, ctypes.byref(hs1)
                ),
                0,
            )
            cfg = populate_synthetic_kk11_cfg(self.lib)
            if ap_mask is None:
                self.assertEqual(cfg.ap_features[FT_CCIF_SMEM].support_mask, FEAT_MUST_SUPPORT)
            else:
                cfg.ap_features[FT_CCIF_SMEM].support_mask = ap_mask
            cfg.smem[SMEM_USER_CCISM_MCU].md_view_phy = mcu_phy
            cfg.smem[SMEM_USER_CCISM_MCU].size = mcu_sz
            rc = self.lib.mtk_ccci_build_hs2(
                ctypes.byref(hs1),
                ctypes.byref(cfg),
                sram,
                len(sram),
                smem,
                len(smem),
                ctypes.byref(res),
            )
            if rc != 0:
                return rc, {}
            return rc, decode_smem_tlvs(bytes(smem[: res.smem_len]), res.smem_len)

        # Both LK reservation (0xb4400) and exact ring size (0xb4280) announce ring_total (0xb4280)
        for md_mask in (FEAT_MUST_SUPPORT, FEAT_OPTIONAL_SUPPORT):
            for lk_sz in (0x000B4400, ring_total):
                rc, tlvs = build_with_feat2(md_mask, 0, 0x40020000, lk_sz)
                self.assertEqual(rc, 0)
                mask, ver, payload = tlvs[FT_CCIF_SMEM]
                self.assertEqual((mask, ver, len(payload)), (FEAT_MUST_SUPPORT, 0, 8))
                self.assertEqual(struct.unpack_from("<II", payload, 0), (0x40020000, ring_total))
                self.assertTrue(res.announced_smem_mask & (1 << SMEM_USER_CCISM_MCU))
                # Regression: other features stay intact
                self.assertEqual(
                    struct.unpack_from("<II", tlvs[FT_CCISM_SMEM_EXP][2], 0),
                    (0x400D4400, 0x0001E400),
                )
                self.assertEqual(
                    struct.unpack_from("<IIII", tlvs[FT_BOOT_INFO][2], 0),
                    (CH_CONTROL_RX, 0x5A000001, 0x1, 0),
                )

        # Optional version mismatch yields NOT_SUPPORT with zero-length payload
        rc, tlvs = build_with_feat2(FEAT_OPTIONAL_SUPPORT, 1, 0x40020000, 0x000B4400)
        self.assertEqual(rc, 0)
        self.assertEqual(tlvs[FT_CCIF_SMEM], (FEAT_NOT_SUPPORT, 0, b""))
        self.assertFalse(res.announced_smem_mask & (1 << SMEM_USER_CCISM_MCU))

        # Unsupported by modem (NOT_SUPPORT / NOT_EXIST) yields 0B payload even when region absent
        for md_mask, exp_mask in ((FEAT_NOT_SUPPORT, FEAT_NOT_SUPPORT), (FEAT_NOT_EXIST, FEAT_NOT_EXIST)):
            rc, tlvs = build_with_feat2(md_mask, 0, 0, 0)
            self.assertEqual(rc, 0)
            self.assertEqual(tlvs[FT_CCIF_SMEM], (exp_mask, 0, b""))
            self.assertFalse(res.announced_smem_mask & (1 << SMEM_USER_CCISM_MCU))

        # Negotiation failure when MD requires MUST_SUPPORT and AP disables it
        rc, _ = build_with_feat2(FEAT_MUST_SUPPORT, 0, 0x40020000, 0x000B4400, ap_mask=FEAT_NOT_SUPPORT)
        self.assertEqual(rc, -errno.EOPNOTSUPP)

        # Missing, zero, undersized (< 0xb4280), overflowing, or out-of-bank4-NC region -> -EINVAL
        for bad_phy, bad_sz in (
            (0, 0x000B4400),
            (0x40020000, 0),
            (0, 0),
            (0x40020000, ring_total - 1),
            (0x40020000, 0x1000),
            (0xFFFF0000, 0x000B4400),
            (0x48000000, 0x000B4400),
            (0x40FA0000, 0x000B4400),
        ):
            rc, _ = build_with_feat2(FEAT_MUST_SUPPORT, 0, bad_phy, bad_sz)
            self.assertEqual(rc, -errno.EINVAL)

    def test_hs2_lwa_smem_feature25_zero_and_mapped(self) -> None:
        sram = (ctypes.c_uint8 * HS2_V2_1_PKT_SIZE)()
        smem = (ctypes.c_uint8 * SMEM_RUNTIME_AP_SIZE)()
        res = Hs2Result()

        def build_with_feat25(
            md_mask: int,
            md_ver: int = 0,
            lwa_phy: int = 0,
            lwa_sz: int = 0,
        ) -> tuple[int, dict[int, tuple[int, int, bytes]]]:
            feats = make_gen97_md_features()
            feats[FT_LWA_SMEM] = (md_mask, md_ver)
            hs1_buf = make_hs1_full(feats)
            hs1 = Hs1Info()
            self.assertEqual(
                self.lib.mtk_ccci_parse_hs1(
                    (ctypes.c_uint8 * 240).from_buffer(hs1_buf), 240, ctypes.byref(hs1)
                ),
                0,
            )
            cfg = populate_synthetic_kk11_cfg(self.lib)
            self.assertEqual(cfg.ap_features[FT_LWA_SMEM].support_mask, FEAT_MUST_SUPPORT)
            cfg.smem[SMEM_USER_RAW_LWA].md_view_phy = lwa_phy
            cfg.smem[SMEM_USER_RAW_LWA].size = lwa_sz
            rc = self.lib.mtk_ccci_build_hs2(
                ctypes.byref(hs1),
                ctypes.byref(cfg),
                sram,
                len(sram),
                smem,
                len(smem),
                ctypes.byref(res),
            )
            if rc != 0:
                return rc, {}
            return rc, decode_smem_tlvs(bytes(smem[: res.smem_len]), res.smem_len)

        # Unmapped SMEM_USER_RAW_LWA (0, 0) emits MUST_SUPPORT + 8B zero payload
        for md_mask in (FEAT_MUST_SUPPORT, FEAT_OPTIONAL_SUPPORT):
            rc, tlvs = build_with_feat25(md_mask, 0, 0, 0)
            self.assertEqual(rc, 0)
            mask, ver, payload = tlvs[FT_LWA_SMEM]
            self.assertEqual((mask, ver, len(payload)), (FEAT_MUST_SUPPORT, 0, 8))
            self.assertEqual(struct.unpack_from("<II", payload, 0), (0, 0))
            self.assertFalse(res.announced_smem_mask & (1 << SMEM_USER_RAW_LWA))

        # Mapped SMEM_USER_RAW_LWA emits {md_view_phy, size} and marks announced bit
        rc, tlvs = build_with_feat25(FEAT_OPTIONAL_SUPPORT, 0, 0x40100000, 0x00100000)
        self.assertEqual(rc, 0)
        mask, ver, payload = tlvs[FT_LWA_SMEM]
        self.assertEqual((mask, ver, len(payload)), (FEAT_MUST_SUPPORT, 0, 8))
        self.assertEqual(struct.unpack_from("<II", payload, 0), (0x40100000, 0x00100000))
        self.assertTrue(res.announced_smem_mask & (1 << SMEM_USER_RAW_LWA))

        # Optional version mismatch / unsupported -> NOT_SUPPORT / NOT_EXIST with 0B
        for md_mask, md_ver, exp_mask in (
            (FEAT_OPTIONAL_SUPPORT, 1, FEAT_NOT_SUPPORT),
            (FEAT_NOT_SUPPORT, 0, FEAT_NOT_SUPPORT),
            (FEAT_NOT_EXIST, 0, FEAT_NOT_EXIST),
        ):
            rc, tlvs = build_with_feat25(md_mask, md_ver, 0, 0)
            self.assertEqual(rc, 0)
            self.assertEqual(tlvs[FT_LWA_SMEM], (exp_mask, 0, b""))

    def test_hs3_check(self) -> None:
        hs3_pkt = make_ccci_hdr(0x1357, MSG_MD_NORMAL_BOOT, CH_CONTROL_RX, 9, False, 0x00010002)
        out = Hs3Info()
        rc = self.lib.mtk_ccci_check_hs3((ctypes.c_uint8 * 16).from_buffer_copy(hs3_pkt), 16, ctypes.byref(out))
        self.assertEqual(rc, 0)
        self.assertEqual(out.data0, 0x1357)
        self.assertEqual(out.channel, CH_CONTROL_RX)
        self.assertEqual(out.seq_num, 9)
        self.assertFalse(out.assert_bit)
        self.assertEqual(out.boot_ready_id, 0x00010002)

        # CHK_ID_HS1 (0x5555ffff) belongs to HS1, not HS3
        hs1_like = make_ccci_hdr(0, MSG_MD_NORMAL_BOOT, CH_CONTROL_RX, 0, False, CHK_ID_HS1)
        self.assertEqual(
            self.lib.mtk_ccci_check_hs3((ctypes.c_uint8 * 16).from_buffer_copy(hs1_like), 16, ctypes.byref(out)),
            -errno.EPROTO,
        )
        wrong_msg = make_ccci_hdr(0, MSG_MD_EX, CH_CONTROL_RX, 0, True, 0)
        self.assertEqual(
            self.lib.mtk_ccci_check_hs3((ctypes.c_uint8 * 16).from_buffer_copy(wrong_msg), 16, ctypes.byref(out)),
            -errno.EPROTO,
        )
        self.assertEqual(
            self.lib.mtk_ccci_check_hs3((ctypes.c_uint8 * 12)(), 12, ctypes.byref(out)),
            -errno.EINVAL,
        )

    def test_fsm_happy_path_fs_pause_timeouts_and_ee(self) -> None:
        fsm = HsFsm()
        self.lib.mtk_ccci_hs_fsm_init(ctypes.byref(fsm))
        self.assertEqual(fsm.state, STATE_GATED)
        self.assertEqual(fsm.boot_timeout_ms, 30000)

        # Happy boot flow
        self.assertEqual(self.lib.mtk_ccci_hs_fsm_step(ctypes.byref(fsm), EV_START, 1000), 0)
        self.assertEqual(fsm.state, STATE_WAIT_HS1)
        self.assertEqual(fsm.boot_deadline_ms, 31000)
        self.assertEqual(self.lib.mtk_ccci_hs_fsm_step(ctypes.byref(fsm), EV_HS1, 1200), 0)
        self.assertEqual(fsm.state, STATE_WAIT_HS2_TX)
        self.assertEqual(self.lib.mtk_ccci_hs_fsm_step(ctypes.byref(fsm), EV_HS2_SENT, 1210), 0)
        self.assertEqual(fsm.state, STATE_WAIT_HS3)
        self.assertEqual(self.lib.mtk_ccci_hs_fsm_step(ctypes.byref(fsm), EV_HS3, 1800), 0)
        self.assertEqual(fsm.state, STATE_READY)
        self.assertTrue(fsm.hs1_seen and fsm.hs2_sent and fsm.hs3_seen)
        # Duplicate HS3 ignored
        self.assertEqual(self.lib.mtk_ccci_hs_fsm_step(ctypes.byref(fsm), EV_HS3, 1900), -errno.EALREADY)
        self.assertEqual(fsm.state, STATE_READY)

        # FS_IN pauses boot timeout and FS_OUT extends deadline by 30000ms
        self.lib.mtk_ccci_hs_fsm_init(ctypes.byref(fsm))
        self.assertEqual(self.lib.mtk_ccci_hs_fsm_step(ctypes.byref(fsm), EV_START, 1000), 0)
        self.assertEqual(self.lib.mtk_ccci_hs_fsm_step(ctypes.byref(fsm), EV_HS1, 1100), 0)
        self.assertEqual(self.lib.mtk_ccci_hs_fsm_step(ctypes.byref(fsm), EV_HS2_SENT, 1150), 0)
        self.assertEqual(self.lib.mtk_ccci_hs_fsm_step(ctypes.byref(fsm), EV_FS_IN, 2000), 0)
        self.assertEqual(self.lib.mtk_ccci_hs_fsm_tick(ctypes.byref(fsm), 40000), 0)
        self.assertEqual(fsm.state, STATE_WAIT_HS3)
        self.assertEqual(self.lib.mtk_ccci_hs_fsm_step(ctypes.byref(fsm), EV_FS_OUT, 40000), 0)
        self.assertEqual(fsm.boot_deadline_ms, 70000)
        self.assertEqual(self.lib.mtk_ccci_hs_fsm_step(ctypes.byref(fsm), EV_HS3, 65000), 0)
        self.assertEqual(fsm.state, STATE_READY)

        # HS1 timeout
        self.lib.mtk_ccci_hs_fsm_init(ctypes.byref(fsm))
        self.lib.mtk_ccci_hs_fsm_step(ctypes.byref(fsm), EV_START, 1000)
        self.assertEqual(self.lib.mtk_ccci_hs_fsm_tick(ctypes.byref(fsm), 30999), 0)
        self.assertEqual(self.lib.mtk_ccci_hs_fsm_tick(ctypes.byref(fsm), 31000), -errno.ETIMEDOUT)
        self.assertEqual(fsm.state, STATE_EXCEPTION)
        self.assertEqual(fsm.fail_reason, FAIL_HS1_TIMEOUT)

        # HS2/HS3 timeout
        self.lib.mtk_ccci_hs_fsm_init(ctypes.byref(fsm))
        self.lib.mtk_ccci_hs_fsm_step(ctypes.byref(fsm), EV_START, 1000)
        self.lib.mtk_ccci_hs_fsm_step(ctypes.byref(fsm), EV_HS1, 1100)
        self.assertEqual(self.lib.mtk_ccci_hs_fsm_tick(ctypes.byref(fsm), 31000), -errno.ETIMEDOUT)
        self.assertEqual(fsm.fail_reason, FAIL_HS2_TIMEOUT)

        # MD exception flow: REC_OK + EX_PASS
        self.lib.mtk_ccci_hs_fsm_init(ctypes.byref(fsm))
        self.lib.mtk_ccci_hs_fsm_step(ctypes.byref(fsm), EV_START, 1000)
        self.lib.mtk_ccci_hs_fsm_step(ctypes.byref(fsm), EV_MD_EX, 5000)
        self.assertEqual(fsm.state, STATE_EXCEPTION)
        self.assertEqual(fsm.fail_reason, FAIL_EE)
        self.assertEqual(self.lib.mtk_ccci_hs_fsm_step(ctypes.byref(fsm), EV_MD_EX_REC_OK, 6000), 0)
        self.assertEqual(fsm.ex_deadline_ms, 16000)
        self.assertEqual(self.lib.mtk_ccci_hs_fsm_step(ctypes.byref(fsm), EV_MD_EX_PASS, 7000), 0)
        self.assertEqual(self.lib.mtk_ccci_hs_fsm_tick(ctypes.byref(fsm), 25000), 0)

        # MD_EX timeout waiting for REC_OK, and WDT timeout waiting for EX_PASS
        self.lib.mtk_ccci_hs_fsm_init(ctypes.byref(fsm))
        self.lib.mtk_ccci_hs_fsm_step(ctypes.byref(fsm), EV_START, 1000)
        self.lib.mtk_ccci_hs_fsm_step(ctypes.byref(fsm), EV_MD_EX, 5000)
        self.assertEqual(self.lib.mtk_ccci_hs_fsm_tick(ctypes.byref(fsm), 15000), -errno.ETIMEDOUT)
        self.assertEqual(fsm.fail_reason, FAIL_EX_REC_OK_TIMEOUT)

        self.lib.mtk_ccci_hs_fsm_init(ctypes.byref(fsm))
        self.lib.mtk_ccci_hs_fsm_step(ctypes.byref(fsm), EV_START, 1000)
        self.lib.mtk_ccci_hs_fsm_step(ctypes.byref(fsm), EV_WDT, 2000)
        self.assertEqual(fsm.fail_reason, FAIL_WDT)
        self.assertEqual(self.lib.mtk_ccci_hs_fsm_tick(ctypes.byref(fsm), 12000), -errno.ETIMEDOUT)
        self.assertEqual(fsm.fail_reason, FAIL_EX_PASS_TIMEOUT)

        # Invalid transition and two-step stop
        self.lib.mtk_ccci_hs_fsm_init(ctypes.byref(fsm))
        self.assertEqual(self.lib.mtk_ccci_hs_fsm_step(ctypes.byref(fsm), EV_HS1, 1000), -errno.EPROTO)
        self.assertEqual(fsm.fail_reason, FAIL_INVALID_TRANSITION)
        self.lib.mtk_ccci_hs_fsm_step(ctypes.byref(fsm), EV_START, 2000)
        self.assertEqual(self.lib.mtk_ccci_hs_fsm_step(ctypes.byref(fsm), EV_STOP, 2100), 0)
        self.assertEqual(fsm.state, STATE_STOPPING)
        self.assertEqual(self.lib.mtk_ccci_hs_fsm_step(ctypes.byref(fsm), EV_STOP, 2200), 0)
        self.assertEqual(fsm.state, STATE_GATED)

    @staticmethod
    def _build_ringbuf(
        rx_len: int,
        tx_len: int,
        rx_read: int = 0,
        rx_write: int = 0,
        tx_read: int = 0,
        tx_write: int = 0,
    ) -> bytearray:
        total = 40 + rx_len + tx_len
        buf = bytearray(total)
        struct.pack_into(
            "<8I",
            buf,
            0,
            RB_HDR_MAGIC,
            RB_HDR_MAGIC,
            rx_read,
            rx_write,
            rx_len,
            tx_read,
            tx_write,
            tx_len,
        )
        struct.pack_into("<2I", buf, total - 8, RB_FTR_MAGIC, RB_FTR_MAGIC)
        return buf

    @staticmethod
    def _ring_write_pkt(buf: bytearray, rx_len: int, write_pos: int, payload: bytes) -> int:
        pkt_rec = bytearray()
        pkt_rec.extend(struct.pack("<2I", RB_PKT_HDR_MAGIC, len(payload)))
        pkt_rec.extend(payload)
        pad = (8 - ((8 + len(payload) + 8) & 7)) & 7
        pkt_rec.extend(b"\x00" * pad)
        pkt_rec.extend(struct.pack("<2I", RB_PKT_FTR_MAGIC, RB_PKT_FTR_MAGIC))
        rx_base = 0x20
        for i, b in enumerate(pkt_rec):
            buf[rx_base + ((write_pos + i) % rx_len)] = b
        return (write_pos + len(pkt_rec)) % rx_len

    def test_q0_ringbuf_ro_wrap_empty_malformed_truncated(self):
        info = RingbufInfo()
        out = (ctypes.c_uint8 * 128)()
        pkt_len = ctypes.c_size_t(0)
        cursor = ctypes.c_uint32(RB_CURSOR_INIT)

        # 1. Gen97 Q0 ringbuf wrap-around + sequential read-only dequeue
        rb = self._build_ringbuf(GEN97_Q0_RX_SIZE, GEN97_Q0_TX_SIZE)
        start = GEN97_Q0_RX_SIZE - 12  # header itself wraps across rx_len
        p1 = struct.pack("<4I", 0x11223344, MSG_MD_NORMAL_BOOT, CH_CONTROL_RX | (2 << 16), 0x12345678)
        w1 = self._ring_write_pkt(rb, GEN97_Q0_RX_SIZE, start, p1)
        p2 = bytes(range(20))  # requires 4-byte 8B padding (8+20+8=36 -> 40)
        w2 = self._ring_write_pkt(rb, GEN97_Q0_RX_SIZE, w1, p2)
        struct.pack_into("<2I", rb, 0x08, start, w2)
        snapshot = bytes(rb)
        raw = (ctypes.c_uint8 * len(rb)).from_buffer(rb)

        self.assertEqual(self.lib.mtk_ccci_q0_ringbuf_inspect(raw, len(rb), ctypes.byref(info)), 0)
        self.assertEqual(info.rx_len, GEN97_Q0_RX_SIZE)
        self.assertEqual(info.tx_len, GEN97_Q0_TX_SIZE)
        self.assertEqual(info.total_bytes, GEN97_Q0_TOTAL_SIZE)

        self.assertEqual(
            self.lib.mtk_ccci_q0_ringbuf_dequeue_ro(
                raw, len(rb), ctypes.byref(cursor), out, len(out), ctypes.byref(pkt_len)
            ),
            0,
        )
        self.assertEqual(pkt_len.value, len(p1))
        self.assertEqual(bytes(out[: pkt_len.value]), p1)
        self.assertEqual(cursor.value, w1)
        hs3 = Hs3Info()
        self.assertEqual(self.lib.mtk_ccci_check_hs3(out, pkt_len.value, ctypes.byref(hs3)), 0)
        self.assertEqual(hs3.boot_ready_id, 0x12345678)

        # Second packet (unaligned payload length = 20 -> aligned record = 40)
        self.assertEqual(
            self.lib.mtk_ccci_q0_ringbuf_dequeue_ro(
                raw, len(rb), ctypes.byref(cursor), out, len(out), ctypes.byref(pkt_len)
            ),
            0,
        )
        self.assertEqual(pkt_len.value, len(p2))
        self.assertEqual(bytes(out[: pkt_len.value]), p2)
        self.assertEqual(cursor.value, w2)
        # Strictly read-only: backing SMEM buffer is untouched!
        self.assertEqual(bytes(rb), snapshot)

        # 2. Empty after draining -> -EAGAIN
        self.assertEqual(
            self.lib.mtk_ccci_q0_ringbuf_dequeue_ro(
                raw, len(rb), ctypes.byref(cursor), out, len(out), ctypes.byref(pkt_len)
            ),
            -errno.EAGAIN,
        )
        self.assertEqual(cursor.value, w2)

        # Fresh empty ring
        empty_rb = self._build_ringbuf(64, 64, 8, 8, 0, 0)
        empty_raw = (ctypes.c_uint8 * len(empty_rb)).from_buffer(empty_rb)
        cursor.value = RB_CURSOR_INIT
        self.assertEqual(
            self.lib.mtk_ccci_q0_ringbuf_dequeue_ro(
                empty_raw, len(empty_rb), ctypes.byref(cursor), out, len(out), ctypes.byref(pkt_len)
            ),
            -errno.EAGAIN,
        )

        # 3. Output buffer too small -> -ENOSPC without advancing cursor
        small_rb = self._build_ringbuf(128, 64)
        w = self._ring_write_pkt(small_rb, 128, 0, p2)
        struct.pack_into("<I", small_rb, 0x0c, w)
        small_raw = (ctypes.c_uint8 * len(small_rb)).from_buffer(small_rb)
        cursor.value = 0
        self.assertEqual(
            self.lib.mtk_ccci_q0_ringbuf_dequeue_ro(
                small_raw, len(small_rb), ctypes.byref(cursor), out, 8, ctypes.byref(pkt_len)
            ),
            -errno.ENOSPC,
        )
        self.assertEqual(pkt_len.value, 20)
        self.assertEqual(cursor.value, 0)

        # 4. Truncated ring buffer / truncated packet -> -EPROTO
        self.assertEqual(self.lib.mtk_ccci_q0_ringbuf_inspect(small_raw, 39, ctypes.byref(info)), -errno.EPROTO)
        self.assertEqual(
            self.lib.mtk_ccci_q0_ringbuf_inspect(small_raw, len(small_rb) - 1, ctypes.byref(info)),
            -errno.EPROTO,
        )
        trunc_hdr = self._build_ringbuf(128, 64, 0, 4, 0, 0)
        trunc_hdr_raw = (ctypes.c_uint8 * len(trunc_hdr)).from_buffer(trunc_hdr)
        cursor.value = RB_CURSOR_INIT
        self.assertEqual(
            self.lib.mtk_ccci_q0_ringbuf_dequeue_ro(
                trunc_hdr_raw, len(trunc_hdr), ctypes.byref(cursor), out, len(out), ctypes.byref(pkt_len)
            ),
            -errno.EPROTO,
        )
        trunc_pkt = self._build_ringbuf(128, 64, 0, w - 8, 0, 0)
        trunc_pkt[0x20 : 0x20 + w - 8] = small_rb[0x20 : 0x20 + w - 8]
        trunc_pkt_raw = (ctypes.c_uint8 * len(trunc_pkt)).from_buffer(trunc_pkt)
        self.assertEqual(
            self.lib.mtk_ccci_q0_ringbuf_dequeue_ro(
                trunc_pkt_raw, len(trunc_pkt), ctypes.byref(cursor), out, len(out), ctypes.byref(pkt_len)
            ),
            -errno.EPROTO,
        )

        # 5. Malformed header/footer/packet magic/indices -> -EBADMSG
        bad_hdr = bytearray(small_rb)
        bad_hdr[0] = 0
        self.assertEqual(
            self.lib.mtk_ccci_q0_ringbuf_inspect((ctypes.c_uint8 * len(bad_hdr)).from_buffer(bad_hdr), len(bad_hdr), ctypes.byref(info)),
            -errno.EBADMSG,
        )
        bad_ftr = bytearray(small_rb)
        bad_ftr[-1] = 0
        self.assertEqual(
            self.lib.mtk_ccci_q0_ringbuf_inspect((ctypes.c_uint8 * len(bad_ftr)).from_buffer(bad_ftr), len(bad_ftr), ctypes.byref(info)),
            -errno.EBADMSG,
        )
        bad_idx = bytearray(small_rb)
        struct.pack_into("<I", bad_idx, 0x0c, 128)
        self.assertEqual(
            self.lib.mtk_ccci_q0_ringbuf_inspect((ctypes.c_uint8 * len(bad_idx)).from_buffer(bad_idx), len(bad_idx), ctypes.byref(info)),
            -errno.EBADMSG,
        )
        bad_pkt_hdr = bytearray(small_rb)
        struct.pack_into("<I", bad_pkt_hdr, 0x20, 0xDEADBEEF)
        cursor.value = 0
        self.assertEqual(
            self.lib.mtk_ccci_q0_ringbuf_dequeue_ro(
                (ctypes.c_uint8 * len(bad_pkt_hdr)).from_buffer(bad_pkt_hdr),
                len(bad_pkt_hdr),
                ctypes.byref(cursor),
                out,
                len(out),
                ctypes.byref(pkt_len),
            ),
            -errno.EBADMSG,
        )
        bad_pkt_len = bytearray(small_rb)
        struct.pack_into("<I", bad_pkt_len, 0x24, 12)  # < 16 min
        self.assertEqual(
            self.lib.mtk_ccci_q0_ringbuf_dequeue_ro(
                (ctypes.c_uint8 * len(bad_pkt_len)).from_buffer(bad_pkt_len),
                len(bad_pkt_len),
                ctypes.byref(cursor),
                out,
                len(out),
                ctypes.byref(pkt_len),
            ),
            -errno.EBADMSG,
        )
        bad_pkt_ftr = bytearray(small_rb)
        struct.pack_into("<I", bad_pkt_ftr, 0x20 + w - 4, 0x11111111)
        self.assertEqual(
            self.lib.mtk_ccci_q0_ringbuf_dequeue_ro(
                (ctypes.c_uint8 * len(bad_pkt_ftr)).from_buffer(bad_pkt_ftr),
                len(bad_pkt_ftr),
                ctypes.byref(cursor),
                out,
                len(out),
                ctypes.byref(pkt_len),
            ),
            -errno.EBADMSG,
        )

    def test_ccism_ringbuf_init_gen97_normal_and_exp(self) -> None:
        # Normal SMEM_USER_CCISM_MCU (0x13): 0xb4400 B total, 16 queues = 0xb4280 B
        smem_norm = (ctypes.c_uint8 * 0xB4400)(*([0xFF] * 0xB4400))
        total = ctypes.c_uint32(0)
        rc = self.lib.mtk_ccci_ccism_ringbuf_init_gen97(
            smem_norm, len(smem_norm), False, ctypes.byref(total)
        )
        self.assertEqual(rc, 0)
        self.assertEqual(total.value, 0xB4280)

        exp_rx = [80, 80, 40, 80, 20, 20, 64, 0, 8, 0, 0, 0, 0, 0, 0, 0]
        exp_tx = [128, 40, 8, 40, 20, 20, 64, 0, 8, 0, 0, 0, 0, 0, 0, 0]
        off = ctypes.c_uint32(0)
        rx_sz = ctypes.c_uint32(0)
        tx_sz = ctypes.c_uint32(0)
        info = RingbufInfo()
        for q in range(16):
            self.assertEqual(
                self.lib.mtk_ccci_ccism_queue_geom_gen97(
                    q, False, ctypes.byref(off), ctypes.byref(rx_sz), ctypes.byref(tx_sz)
                ),
                0,
            )
            self.assertEqual(rx_sz.value, exp_rx[q] * 1024)
            self.assertEqual(tx_sz.value, exp_tx[q] * 1024)
            span = 40 + rx_sz.value + tx_sz.value
            q_ptr = ctypes.c_void_p(ctypes.addressof(smem_norm) + off.value)
            self.assertEqual(
                self.lib.mtk_ccci_ringbuf_inspect_q(q_ptr, span, ctypes.byref(info)),
                0,
            )
            self.assertEqual(info.rx_len, rx_sz.value)
            self.assertEqual(info.tx_len, tx_sz.value)
            self.assertEqual((info.rx_read, info.rx_write, info.tx_read, info.tx_write), (0, 0, 0, 0))
            self.assertEqual(info.total_bytes, span)

        # Q0 passes q0_ringbuf_inspect and empty dequeue_ro -> -EAGAIN
        self.assertEqual(
            self.lib.mtk_ccci_q0_ringbuf_inspect(smem_norm, GEN97_Q0_TOTAL_SIZE, ctypes.byref(info)),
            0,
        )
        out = (ctypes.c_uint8 * 64)()
        pkt_len = ctypes.c_size_t(0)
        cursor = ctypes.c_uint32(RB_CURSOR_INIT)
        self.assertEqual(
            self.lib.mtk_ccci_q0_ringbuf_dequeue_ro(
                smem_norm, GEN97_Q0_TOTAL_SIZE, ctypes.byref(cursor), out, len(out), ctypes.byref(pkt_len)
            ),
            -errno.EAGAIN,
        )
        # Tail slack (0xb4280..0xb4400) zeroed
        self.assertEqual(bytes(smem_norm[0xB4280:0xB4400]), b"\x00" * (0xB4400 - 0xB4280))

        # Exception SMEM_USER_CCISM_MCU_EXP (0x14): 0x1e400 B total, 16 queues = 0x1e280 B
        smem_exp = (ctypes.c_uint8 * 0x1E400)(*([0xAA] * 0x1E400))
        self.assertEqual(
            self.lib.mtk_ccci_ccism_ringbuf_init_gen97(
                smem_exp, len(smem_exp), True, ctypes.byref(total)
            ),
            0,
        )
        self.assertEqual(total.value, 0x1E280)
        exp_q_sizes = [12, 32, 8, 0, 0, 0, 8, 0, 0, 0, 0, 0, 0, 0, 0, 0]
        for q in range(16):
            self.assertEqual(
                self.lib.mtk_ccci_ccism_queue_geom_gen97(
                    q, True, ctypes.byref(off), ctypes.byref(rx_sz), ctypes.byref(tx_sz)
                ),
                0,
            )
            self.assertEqual(rx_sz.value, exp_q_sizes[q] * 1024)
            self.assertEqual(tx_sz.value, exp_q_sizes[q] * 1024)
            span = 40 + rx_sz.value + tx_sz.value
            q_ptr = ctypes.c_void_p(ctypes.addressof(smem_exp) + off.value)
            self.assertEqual(
                self.lib.mtk_ccci_ringbuf_inspect_q(q_ptr, span, ctypes.byref(info)),
                0,
            )

        # Error boundaries
        self.assertEqual(
            self.lib.mtk_ccci_ccism_ringbuf_init_gen97(
                smem_norm, 0xB4280 - 1, False, ctypes.byref(total)
            ),
            -errno.ENOSPC,
        )
        self.assertEqual(
            self.lib.mtk_ccci_ccism_ringbuf_init_gen97(
                None, 0xB4400, False, ctypes.byref(total)
            ),
            -errno.EINVAL,
        )
        self.assertEqual(
            self.lib.mtk_ccci_ccism_queue_geom_gen97(
                16, False, ctypes.byref(off), ctypes.byref(rx_sz), ctypes.byref(tx_sz)
            ),
            -errno.EINVAL,
        )

    def test_ccb_ctrl_init_gen97(self) -> None:
        # Stock SMEM_USER_RAW_CCB_CTRL (0x04): 0x1000 B total, 20 x 64 B entries
        ccb_ctrl = (ctypes.c_uint8 * 0x1000)(*([0xFF] * 0x1000))
        used = ctypes.c_uint32(0)
        rc = self.lib.mtk_ccci_ccb_ctrl_init(ccb_ctrl, len(ccb_ctrl), ctypes.byref(used))
        self.assertEqual(rc, 0)
        self.assertEqual(used.value, 20 * 64)

        expected = [
            (1024, 1024, 32 * 1024, 32 * 1024),
            (20 * 1024, 128, 120 * 1024, 128),
            (512, 1024, 36 * 1024, 32 * 1024),
            (512, 128, 32 * 1024, 128),
            (512, 128, 32 * 1024, 128),
            (512, 128, 128 * 1024, 128),
            *[(128, 128, 128, 128) for _ in range(11)],
            (128, 128, 640, 128),
            (512, 1024, 16 * 1024, 16 * 1024),
            (65 * 1024, 65 * 1024, 520 * 1024, 520 * 1024),
        ]
        raw = bytes(ccb_ctrl)
        for idx, (dl_pg, ul_pg, dl_buf, ul_buf) in enumerate(expected):
            words = struct.unpack_from("<16I", raw, idx * 64)
            # DL half (+0x00..+0x1c): guard=0, alloc/free/read/write=0, page, buf, 0xeeff0011
            self.assertEqual(words[0:5], (0, 0, 0, 0, 0))
            self.assertEqual(words[5], dl_pg)
            self.assertEqual(words[6], dl_buf)
            self.assertEqual(words[7], 0xEEFF0011)
            self.assertEqual(dl_buf % dl_pg, 0)
            # UL half (+0x20..+0x3c)
            self.assertEqual(words[8:13], (0, 0, 0, 0, 0))
            self.assertEqual(words[13], ul_pg)
            self.assertEqual(words[14], ul_buf)
            self.assertEqual(words[15], 0xEEFF0011)
            self.assertEqual(ul_buf % ul_pg, 0)

        self.assertEqual(raw[20 * 64 :], b"\x00" * (0x1000 - 20 * 64))

        # Bounds & NULL checks
        self.assertEqual(
            self.lib.mtk_ccci_ccb_ctrl_init(ccb_ctrl, 20 * 64 - 1, ctypes.byref(used)),
            -errno.ENOSPC,
        )
        self.assertEqual(used.value, 0)
        self.assertEqual(
            self.lib.mtk_ccci_ccb_ctrl_init(None, 0x1000, ctypes.byref(used)),
            -errno.EINVAL,
        )
        self.assertEqual(self.lib.mtk_ccci_ccb_ctrl_init(ccb_ctrl, 20 * 64, None), 0)

    def test_parse_ee_smem_seqerr_and_ex_overview_v5(self) -> None:
        dbg_0c = bytearray(0x800)
        struct.pack_into("<I", dbg_0c, 0x00, 0x11223344)
        struct.pack_into("<I", dbg_0c, 0x34, 0x00000001)  # CCCI_SMEM_OFFSET_SEQERR

        # 1. ASSERT exception record in SMEM_USER_RAW_MDSS_DBG (0x0d)
        dbg_0d = bytearray(0x3800)
        struct.pack_into("<II", dbg_0d, 0x000, 0xAB000005, 2)
        dbg_0d[0x008 : 0x008 + 7] = b"MD_CORE"
        dbg_0d[0x008 + 12 : 0x008 + 12 + 6] = b"L1CORE"
        dbg_0d[0x008 + 12 + 11] = 1  # is_offender
        struct.pack_into("<HBBBBBB", dbg_0d, 0x098, 0x50, 0, 0, 0xDE, 3, 1, 0)
        dbg_0d[0x0A0 : 0x0A0 + 18] = b"synth/modem/assert"
        struct.pack_into("<IIIII", dbg_0d, 0x1A0, 4242, 0x11, 0x22, 0x33, 0x90001234)

        ee = EeDbgInfo()
        rc = self.lib.mtk_ccci_parse_ee_smem(
            (ctypes.c_uint8 * len(dbg_0c)).from_buffer(dbg_0c),
            len(dbg_0c),
            (ctypes.c_uint8 * len(dbg_0d)).from_buffer(dbg_0d),
            len(dbg_0d),
            ctypes.byref(ee),
        )
        self.assertEqual(rc, 0)
        self.assertEqual(ee.mdccci_seqerr, 1)
        self.assertEqual(ee.mdccci_nonzero_words, 2)
        self.assertEqual(ee.mdccci_head[0], 0x11223344)
        self.assertTrue(ee.has_ex_overview_v5)
        self.assertEqual(ee.overview_verno, 0xAB000005)
        self.assertEqual(ee.core_num, 2)
        self.assertEqual(ee.core_name, b"L1CORE")
        self.assertEqual(ee.ex_type, 0x50)
        self.assertEqual(ee.maincontent_type, 0)
        self.assertEqual(ee.elm_status, 0xDE)
        self.assertEqual((ee.system_info1, ee.system_info2), (3, 1))
        self.assertEqual(ee.line_num, 4242)
        self.assertEqual((ee.code1, ee.code2, ee.code3), (0x11, 0x22, 0x33))
        self.assertEqual(ee.error_lr, 0x90001234)
        self.assertEqual(ee.file_name, b"synth/modem/assert")

        # 2. FATAL exception record with offender + filename
        dbg_fatal = bytearray(0x3800)
        struct.pack_into("<II", dbg_fatal, 0x000, 0xAB000005, 1)
        dbg_fatal[0x008 : 0x008 + 5] = b"PCORE"
        struct.pack_into("<HBBBBBB", dbg_fatal, 0x098, 0x31, 0, 1, 0xFF, 0, 0, 0)
        struct.pack_into("<III", dbg_fatal, 0x0A0, 0x3104, 0xDEAD0001, 0xDEAD0002)
        dbg_fatal[0x0AC : 0x0AC + 6] = b"CCCI\x01T"  # test non-printable sanitization
        dbg_fatal[0x0B5] = 1  # is_filename_supported
        struct.pack_into("<III", dbg_fatal, 0x0C4, 0x12340010, 0x12340020, 0x40039000)
        dbg_fatal[0x0D4 : 0x0D4 + 10] = b"fatal_f.c\x00"

        self.assertEqual(
            self.lib.mtk_ccci_parse_ee_smem(
                None,
                0,
                (ctypes.c_uint8 * len(dbg_fatal)).from_buffer(dbg_fatal),
                len(dbg_fatal),
                ctypes.byref(ee),
            ),
            0,
        )
        self.assertTrue(ee.has_ex_overview_v5)
        self.assertEqual(ee.ex_type, 0x31)
        self.assertEqual(ee.maincontent_type, 1)
        self.assertEqual((ee.code1, ee.code2, ee.code3), (0x3104, 0xDEAD0001, 0xDEAD0002))
        self.assertEqual(ee.offender, b"CCCI.T")
        self.assertEqual((ee.error_pc, ee.error_lr, ee.error_addr), (0x12340010, 0x12340020, 0x40039000))
        self.assertEqual(ee.file_name, b"fatal_f.c")

        # 3. Non-overview raw data falls back cleanly
        raw_only = bytearray(0x3800)
        struct.pack_into("<I", raw_only, 0x10, 0xCAFEBABE)
        self.assertEqual(
            self.lib.mtk_ccci_parse_ee_smem(
                None,
                0,
                (ctypes.c_uint8 * len(raw_only)).from_buffer(raw_only),
                len(raw_only),
                ctypes.byref(ee),
            ),
            0,
        )
        self.assertFalse(ee.has_ex_overview_v5)
        self.assertEqual(ee.mdss_nonzero_words, 1)

    def test_ringbuf_dequeue_rx_and_enqueue_tx_wrap(self) -> None:
        rx_len = 64
        tx_len = 64
        rb = self._build_ringbuf(rx_len, tx_len)
        start_rx = 52  # wraps across rx_len=64
        p1 = make_ccci_hdr(0, 56, CH_RPC_RX, 0, True, 0) + b"\x02\x40\x00\x00\x01\x00\x00\x00" + b"\x04\x00\x00\x00test"
        w1 = self._ring_write_pkt(rb, rx_len, start_rx, p1)
        struct.pack_into("<2I", rb, 0x08, start_rx, w1)
        raw = (ctypes.c_uint8 * len(rb)).from_buffer(rb)

        out = (ctypes.c_uint8 * 128)()
        pkt_len = ctypes.c_size_t(0)
        self.assertEqual(
            self.lib.mtk_ccci_ringbuf_dequeue_rx(raw, len(rb), out, len(out), ctypes.byref(pkt_len)),
            0,
        )
        self.assertEqual(pkt_len.value, len(p1))
        self.assertEqual(bytes(out[: pkt_len.value]), p1)
        info = RingbufInfo()
        self.assertEqual(self.lib.mtk_ccci_ringbuf_inspect_q(raw, len(rb), ctypes.byref(info)), 0)
        self.assertEqual(info.rx_read, w1)
        self.assertEqual(info.rx_write, w1)
        self.assertEqual(
            self.lib.mtk_ccci_ringbuf_dequeue_rx(raw, len(rb), out, len(out), ctypes.byref(pkt_len)),
            -errno.EAGAIN,
        )

        # TX wrap-around with 20B payload (padded to 24B + 16B hdr/ftr = 40B)
        tx_start = 48
        struct.pack_into("<2I", rb, 0x14, tx_start, tx_start)
        tx_pkt1 = make_ccci_hdr(0, 20, CH_RPC_TX, 0, True, 0) + b"\xAA\xBB\xCC\xDD"
        c_tx1 = (ctypes.c_uint8 * len(tx_pkt1)).from_buffer_copy(tx_pkt1)
        self.assertEqual(self.lib.mtk_ccci_ringbuf_enqueue_tx(raw, len(rb), c_tx1, len(tx_pkt1)), 0)
        self.assertEqual(self.lib.mtk_ccci_ringbuf_inspect_q(raw, len(rb), ctypes.byref(info)), 0)
        self.assertEqual(info.tx_write, (tx_start + 40) % tx_len)

        # Verify TX framing bytes in tx_buffer (at 0x20 + rx_len)
        tx_base = 0x20 + rx_len
        rec = bytearray()
        for i in range(40):
            rec.append(rb[tx_base + ((tx_start + i) % tx_len)])
        self.assertEqual(struct.unpack_from("<II", rec, 0), (RB_PKT_HDR_MAGIC, 20))
        self.assertEqual(bytes(rec[8:28]), tx_pkt1)
        self.assertEqual(bytes(rec[28:32]), b"\x00\x00\x00\x00")
        self.assertEqual(struct.unpack_from("<II", rec, 32), (RB_PKT_FTR_MAGIC, RB_PKT_FTR_MAGIC))

        # Second 20B TX requires 40B, but only 23B free -> -ENOSPC
        self.assertEqual(
            self.lib.mtk_ccci_ringbuf_enqueue_tx(raw, len(rb), c_tx1, len(tx_pkt1)),
            -errno.ENOSPC,
        )
        # Error boundaries
        self.assertEqual(self.lib.mtk_ccci_ringbuf_enqueue_tx(raw, len(rb), c_tx1, 15), -errno.EINVAL)
        self.assertEqual(self.lib.mtk_ccci_ringbuf_enqueue_tx(None, len(rb), c_tx1, 20), -errno.EINVAL)

    def test_rpc_parse_build_gpio_map_and_eint_attr(self) -> None:
        # 56B CCCI_RPC_RX request (ch=32, op=0x4002, para_num=2, arg0=18B+pad=20B, arg1=4B)
        name_bytes = b"GPIO_SIM1_HOT_PLUG\x00"  # 19B -> align4 = 20B
        req_payload = (
            struct.pack("<II", 0x4002, 2)
            + struct.pack("<I", len(name_bytes))
            + name_bytes
            + b"\x00"
            + struct.pack("<II", 4, len(name_bytes))
        )
        req_pkt = make_ccci_hdr(0, 56, CH_RPC_RX, 0, True, 0) + req_payload
        self.assertEqual(len(req_pkt), 56)

        req = RpcReq()
        c_req = (ctypes.c_uint8 * len(req_pkt)).from_buffer_copy(req_pkt)
        self.assertEqual(self.lib.mtk_ccci_rpc_parse_req(c_req, len(req_pkt), ctypes.byref(req)), 0)
        self.assertEqual((req.channel, req.seq_num, req.assert_bit, req.reserved), (CH_RPC_RX, 0, True, 0))
        self.assertEqual((req.op_id, req.para_num), (0x4002, 2))
        self.assertEqual((req.args[0].len, req.args[1].len), (19, 4))
        self.assertEqual(bytes(req.args[0].data[:19]), name_bytes)

        # Build reply (ch=33, op=0xFFFF4002, para_num=2, two 4B words = 40B total)
        w0 = (ctypes.c_uint8 * 4)(*struct.pack("<I", 51))
        out_args = (RpcArg * 2)(RpcArg(4, w0), RpcArg(4, w0))
        rep_buf = (ctypes.c_uint8 * 128)()
        rep_len = ctypes.c_size_t(0)
        self.assertEqual(
            self.lib.mtk_ccci_rpc_build_reply(
                ctypes.byref(req), 7, True, out_args, 2, rep_buf, len(rep_buf), ctypes.byref(rep_len)
            ),
            0,
        )
        self.assertEqual(rep_len.value, 40)
        rep = bytes(rep_buf[: rep_len.value])
        d0, d1, w2, rsv, op, pnum, l0, v0, l1, v1 = struct.unpack("<IIIIIIIIII", rep)
        self.assertEqual((d0, d1, w2, rsv), (0, 40, CH_RPC_TX | (7 << 16) | 0x80000000, 0))
        self.assertEqual((op, pnum, l0, v0, l1, v1), (0xFFFF4002, 2, 4, 51, 4, 51))

        # Validation failures
        bad_ch = make_ccci_hdr(0, 24, CH_RPC_TX, 0, True, 0) + struct.pack("<II", 0x4002, 0)
        self.assertEqual(
            self.lib.mtk_ccci_rpc_parse_req((ctypes.c_uint8 * len(bad_ch)).from_buffer_copy(bad_ch), len(bad_ch), ctypes.byref(req)),
            -errno.EPROTO,
        )
        bad_pnum = make_ccci_hdr(0, 24, CH_RPC_RX, 0, True, 0) + struct.pack("<II", 0x4002, 7)
        self.assertEqual(
            self.lib.mtk_ccci_rpc_parse_req((ctypes.c_uint8 * len(bad_pnum)).from_buffer_copy(bad_pnum), len(bad_pnum), ctypes.byref(req)),
            -errno.EPROTO,
        )
        bad_rsv = make_ccci_hdr(0, 24, CH_RPC_RX, 0, True, 3) + struct.pack("<II", 0x4002, 0)
        self.assertEqual(
            self.lib.mtk_ccci_rpc_parse_req((ctypes.c_uint8 * len(bad_rsv)).from_buffer_copy(bad_rsv), len(bad_rsv), ctypes.byref(req)),
            -errno.EPROTO,
        )

        # GPIO mapping (both non-NUL and NUL-included length)
        self.assertEqual(
            self.lib.mtk_ccci_rpc_map_gpio_name(b"GPIO_FDD_Band_Support_Detection_1", 33),
            b"GPIO_FDD_BAND_SUPPORT_DETECT_1ST_PIN",
        )
        self.assertEqual(
            self.lib.mtk_ccci_rpc_map_gpio_name(b"GPIO_FDD_Band_Support_Detection_1\x00", 34),
            b"GPIO_FDD_BAND_SUPPORT_DETECT_1ST_PIN",
        )
        self.assertIsNone(self.lib.mtk_ccci_rpc_map_gpio_name(b"GPIO_SIM1_HOT_PLUG", 18))

        # SIM EINT attributes (matching KingKong 11 MD1_SIM1_HOT_PLUG_EINT)
        attr = SimEintAttr(
            has_irq=True, irq_num=0, irq_flags=8,
            has_debounce=True, debounce_us=10000,
            has_sockettype=True, sockettype=0,
            has_dedicated=True, dedicated=0,
            has_src_pin=True, src_pin=1,
        )
        val = ctypes.c_int(0)
        expected_eint = [(0, 0), (1, 10), (2, 0), (3, 0), (4, 0), (5, 0), (6, 1)]
        for qtype, exp_v in expected_eint:
            self.assertEqual(self.lib.mtk_ccci_rpc_eint_attr_val(ctypes.byref(attr), qtype, ctypes.byref(val)), 0)
            self.assertEqual(val.value, exp_v)
        # Edge rising (1) -> pola=1, sens=1; level high (4) -> pola=1, sens=0
        attr.irq_flags = 1
        self.assertEqual(self.lib.mtk_ccci_rpc_eint_attr_val(ctypes.byref(attr), 2, ctypes.byref(val)), 0)
        self.assertEqual(val.value, 1)
        self.assertEqual(self.lib.mtk_ccci_rpc_eint_attr_val(ctypes.byref(attr), 3, ctypes.byref(val)), 0)
        self.assertEqual(val.value, 1)
        attr.irq_flags = 4
        self.assertEqual(self.lib.mtk_ccci_rpc_eint_attr_val(ctypes.byref(attr), 2, ctypes.byref(val)), 0)
        self.assertEqual(val.value, 1)
        self.assertEqual(self.lib.mtk_ccci_rpc_eint_attr_val(ctypes.byref(attr), 3, ctypes.byref(val)), 0)
        self.assertEqual(val.value, 0)
        self.assertEqual(self.lib.mtk_ccci_rpc_eint_attr_val(ctypes.byref(attr), 7, ctypes.byref(val)), -12)

    def test_fs_parse_build_and_wpath_classification(self) -> None:
        # Realistic 80B CCCI_FS_RX OPEN request (ch=14, data1=80, op=0x1001, argc=2):
        # arg0: UTF-16LE "T:\\mddb.txt\0" (24B), arg1: flags=0x00000100 (4B)
        # Total = 16 (hdr) + 8 (op, argc) + (4 + 24) + (4 + 4) = 60B; or 44B wpath = 80B.
        wpath_80 = "T:\\config\\mcfg_ro.xml\x00".encode("utf-16-le")  # 44B
        self.assertEqual(len(wpath_80), 44)
        req_pkt = (
            make_ccci_hdr(0, 80, CH_FS_RX, 0, True, 0)
            + struct.pack("<II", FS_OP_OPEN, 2)
            + struct.pack("<I", len(wpath_80))
            + wpath_80
            + struct.pack("<II", 4, 0x00000100)
        )
        self.assertEqual(len(req_pkt), 80)

        req = FsReq()
        c_req = (ctypes.c_uint8 * len(req_pkt)).from_buffer_copy(req_pkt)
        self.assertEqual(self.lib.mtk_ccci_fs_parse_req(c_req, len(req_pkt), ctypes.byref(req)), 0)
        self.assertEqual((req.channel, req.seq_num, req.assert_bit, req.reserved), (CH_FS_RX, 0, True, 0))
        self.assertEqual((req.op_id, req.argc), (FS_OP_OPEN, 2))
        self.assertEqual((req.args[0].len, req.args[1].len), (44, 4))

        # Reply checks: ch=15, op=0xFFFF1001, data1=32, READ_ONLY / handle return
        ret_word = (ctypes.c_uint8 * 4)(*struct.pack("<i", 1))
        out_args = (RpcArg * 1)(RpcArg(4, ret_word))
        rep_buf = (ctypes.c_uint8 * 4096)()
        rep_len = ctypes.c_size_t(0)
        self.assertEqual(
            self.lib.mtk_ccci_fs_build_reply(
                ctypes.byref(req), 3, False, out_args, 1, rep_buf, len(rep_buf), ctypes.byref(rep_len)
            ),
            0,
        )
        self.assertEqual(rep_len.value, 32)
        d0, d1, w2, rsv, op, argc, l0, v0 = struct.unpack("<IIIIIIII", bytes(rep_buf[:32]))
        self.assertEqual((d0, d1, w2, rsv), (0, 32, CH_FS_TX | (3 << 16), 0))
        self.assertEqual((op, argc, l0, v0), (FS_API_RESP_ID | FS_OP_OPEN, 1, 4, 1))

        # FS_READ padded reply (odd arg2 length aligns cleanly to 4B)
        req_read = (
            make_ccci_hdr(0x1234, 40, CH_FS_RX, 1, False, 4)
            + struct.pack("<IIIIII", FS_OP_READ, 2, 4, 1, 4, 5)
        )
        self.assertEqual(self.lib.mtk_ccci_fs_parse_req((ctypes.c_uint8 * len(req_read)).from_buffer_copy(req_read), len(req_read), ctypes.byref(req)), 0)
        w_ret = (ctypes.c_uint8 * 4)(*struct.pack("<i", 0))
        w_n = (ctypes.c_uint8 * 4)(*struct.pack("<I", 5))
        payload = (ctypes.c_uint8 * 5)(*b"ABCDE")
        read_args = (RpcArg * 3)(RpcArg(4, w_ret), RpcArg(4, w_n), RpcArg(5, payload))
        self.assertEqual(
            self.lib.mtk_ccci_fs_build_reply(
                ctypes.byref(req), 4, False, read_args, 3, rep_buf, len(rep_buf), ctypes.byref(rep_len)
            ),
            0,
        )
        # 24 + (4+4) + (4+4) + (4+8) = 52B
        self.assertEqual(rep_len.value, 52)
        self.assertEqual(bytes(rep_buf[44:52]), b"ABCDE\x00\x00\x00")

        # SEND_AGAIN packet -> -EOPNOTSUPP; malformed header/TLV errors -> -EPROTO / -ENOSPC
        send_again = make_ccci_hdr(FS_REQ_SEND_AGAIN, 24, CH_FS_RX, 0, False, 0) + struct.pack("<II", FS_OP_OPEN, 0)
        self.assertEqual(
            self.lib.mtk_ccci_fs_parse_req((ctypes.c_uint8 * len(send_again)).from_buffer_copy(send_again), len(send_again), ctypes.byref(req)),
            -errno.EOPNOTSUPP,
        )
        for bad_pkt in (
            make_ccci_hdr(0, 24, CH_FS_TX, 0, False, 0) + struct.pack("<II", FS_OP_OPEN, 0),
            make_ccci_hdr(0, 24, CH_FS_RX, 0, False, 5) + struct.pack("<II", FS_OP_OPEN, 0),
            make_ccci_hdr(0, 80, CH_FS_RX, 0, False, 0) + struct.pack("<II", FS_OP_OPEN, 0),
            make_ccci_hdr(0, 32, CH_FS_RX, 0, False, 0) + struct.pack("<IIII", FS_OP_OPEN, 1, 0, 0),
            make_ccci_hdr(0, 24, CH_FS_RX, 0, False, 0) + struct.pack("<II", FS_OP_OPEN, 7),
        ):
            c_bad = (ctypes.c_uint8 * len(bad_pkt)).from_buffer_copy(bad_pkt)
            self.assertEqual(self.lib.mtk_ccci_fs_parse_req(c_bad, len(bad_pkt), ctypes.byref(req)), -errno.EPROTO)

        self.assertEqual(
            self.lib.mtk_ccci_fs_build_reply(
                ctypes.byref(req), 4, False, read_args, 3, rep_buf, 16, ctypes.byref(rep_len)
            ),
            -errno.ENOSPC,
        )

        # Wide-path classification policy checks (non-identifying RO only)
        host_buf = ctypes.create_string_buffer(256)
        fs_err = ctypes.c_int(0)
        for wpath, exp_cls, exp_err, exp_host in (
            ("R:\\cacerts\\tls\\cert.pem\x00", FS_PATH_ALLOWED_RO, FS_NO_ERROR, b"/vendor/etc/md/cacerts/tls/cert.pem"),
            ("T:\\mddb_info.txt\x00", FS_PATH_ALLOWED_RO, FS_NO_ERROR, b"/vendor/etc/mdota/mddb_info.txt"),
            ("W:\\mt6855_cfg.bin\x00", FS_PATH_ALLOWED_RO, FS_NO_ERROR, b"/vendor/firmware/mt6855_cfg.bin"),
            ("W:\\WIFI_NVRAM.bin\x00", FS_PATH_SENSITIVE, FS_ACCESS_DENIED, b""),
            ("T:\\sub\\imei_chk.bin\x00", FS_PATH_SENSITIVE, FS_ACCESS_DENIED, b""),
            ("Z:\\NVRAM\\NVD_IMEI\\MP0B_001\x00", FS_PATH_SENSITIVE, FS_ACCESS_DENIED, b""),
            ("X:\\nvdata\\md\\NVRAM\\CALIB\x00", FS_PATH_SENSITIVE, FS_ACCESS_DENIED, b""),
            ("Y:\\nvcfg\\test\x00", FS_PATH_SENSITIVE, FS_ACCESS_DENIED, b""),
            ("V:\\protect_s\\file\x00", FS_PATH_SENSITIVE, FS_ACCESS_DENIED, b""),
            ("U:\\mdlpm.cfg\x00", FS_PATH_SENSITIVE, FS_ACCESS_DENIED, b""),
            ("S:\\sec_test\x00", FS_PATH_SENSITIVE, FS_ACCESS_DENIED, b""),
            ("T:\\..\\nvdata\\secret\x00", FS_PATH_INVALID, FS_ACCESS_DENIED, b""),
            ("W:\\.\\file.bin\x00", FS_PATH_INVALID, FS_ACCESS_DENIED, b""),
            ("P:\\other\\cfg.bin\x00", FS_PATH_UNKNOWN_DRIVE, FS_PATH_NOT_FOUND, b""),
            ("T:\\cfg", FS_PATH_INVALID, FS_INVALID_FILENAME, b""),
        ):
            raw = wpath.encode("utf-16-le")
            c_w = (ctypes.c_uint8 * len(raw)).from_buffer_copy(raw)
            host_buf.value = b""
            cls = self.lib.mtk_ccci_fs_classify_wpath(
                c_w, len(raw), host_buf, 256, ctypes.byref(fs_err)
            )
            self.assertEqual((wpath, cls, fs_err.value, host_buf.value), (wpath, exp_cls, exp_err, exp_host))

        # Invalid UTF-16LE non-ASCII / odd length -> INVALID / INVALID_FILENAME
        non_ascii = bytes([0xE9, 0x00, 0x00, 0x00])
        self.assertEqual(
            self.lib.mtk_ccci_fs_classify_wpath(
                (ctypes.c_uint8 * 4).from_buffer_copy(non_ascii), 4, host_buf, 256, ctypes.byref(fs_err)
            ),
            FS_PATH_INVALID,
        )
        self.assertEqual(fs_err.value, FS_INVALID_FILENAME)

    def test_fs_getdiskinfo_classify_and_encode(self) -> None:
        drv = ctypes.c_char(b"\x00")
        root = ctypes.c_char_p(None)
        fs_err = ctypes.c_int(0)

        cases = [
            ("R:\x00".encode("utf-16-le"), FS_PATH_ALLOWED_RO, FS_NO_ERROR, b"R", b"/vendor/etc/md"),
            ("r:\\\x00".encode("utf-16-le"), FS_PATH_ALLOWED_RO, FS_NO_ERROR, b"R", b"/vendor/etc/md"),
            ("T:\x00".encode("utf-16-le"), FS_PATH_ALLOWED_RO, FS_NO_ERROR, b"T", b"/vendor/etc/mdota"),
            ("T:\\\x00".encode("utf-16-le"), FS_PATH_ALLOWED_RO, FS_NO_ERROR, b"T", b"/vendor/etc/mdota"),
            ("W:\x00".encode("utf-16-le"), FS_PATH_ALLOWED_RO, FS_NO_ERROR, b"W", b"/vendor/firmware"),
            ("w:/\x00".encode("utf-16-le"), FS_PATH_ALLOWED_RO, FS_NO_ERROR, b"W", b"/vendor/firmware"),
            ("W:".encode("utf-16-le"), FS_PATH_ALLOWED_RO, FS_NO_ERROR, b"W", b"/vendor/firmware"),
            (b"T:\x00", FS_PATH_ALLOWED_RO, FS_NO_ERROR, b"T", b"/vendor/etc/mdota"),
            (b"W:\\\x00", FS_PATH_ALLOWED_RO, FS_NO_ERROR, b"W", b"/vendor/firmware"),
            (b"W:", FS_PATH_ALLOWED_RO, FS_NO_ERROR, b"W", b"/vendor/firmware"),
            ("Z:\x00".encode("utf-16-le"), FS_PATH_SENSITIVE, FS_ACCESS_DENIED, b"\x00", None),
            ("Z:\\\x00".encode("utf-16-le"), FS_PATH_SENSITIVE, FS_ACCESS_DENIED, b"\x00", None),
            (b"Z:\x00", FS_PATH_SENSITIVE, FS_ACCESS_DENIED, b"\x00", None),
            ("X:\x00".encode("utf-16-le"), FS_PATH_SENSITIVE, FS_ACCESS_DENIED, b"\x00", None),
            ("Y:\x00".encode("utf-16-le"), FS_PATH_SENSITIVE, FS_ACCESS_DENIED, b"\x00", None),
            ("V:\x00".encode("utf-16-le"), FS_PATH_SENSITIVE, FS_ACCESS_DENIED, b"\x00", None),
            ("U:\x00".encode("utf-16-le"), FS_PATH_SENSITIVE, FS_ACCESS_DENIED, b"\x00", None),
            ("S:\x00".encode("utf-16-le"), FS_PATH_SENSITIVE, FS_ACCESS_DENIED, b"\x00", None),
            ("C:\x00".encode("utf-16-le"), FS_PATH_UNKNOWN_DRIVE, FS_DRIVE_NOT_FOUND, b"\x00", None),
            (b"D:\\\x00", FS_PATH_UNKNOWN_DRIVE, FS_DRIVE_NOT_FOUND, b"\x00", None),
            ("T:\\sub\x00".encode("utf-16-le"), FS_PATH_INVALID, FS_DRIVE_NOT_FOUND, b"\x00", None),
            ("T:\\..\x00".encode("utf-16-le"), FS_PATH_INVALID, FS_ACCESS_DENIED, b"\x00", None),
            (b"nvram\x00", FS_PATH_SENSITIVE, FS_ACCESS_DENIED, b"\x00", None),
            (b"W", FS_PATH_INVALID, FS_DRIVE_NOT_FOUND, b"\x00", None),
        ]
        for raw, exp_cls, exp_err, exp_drv, exp_root in cases:
            c_raw = (ctypes.c_uint8 * len(raw)).from_buffer_copy(raw)
            drv.value = b"\x00"
            root.value = None
            cls = self.lib.mtk_ccci_fs_classify_disk_name(
                c_raw, len(raw), ctypes.byref(drv), ctypes.byref(root), ctypes.byref(fs_err)
            )
            self.assertEqual((raw, cls, fs_err.value, drv.value, root.value), (raw, exp_cls, exp_err, exp_drv, exp_root))

        # Encode aggregate non-identifying FS_DiskInfo (84 bytes)
        facts = FsDiskFacts(
            drive_letter=b"W",
            write_protect=True,
            block_size=4096,
            total_blocks=53627965,
            free_blocks=42992189,
        )
        wire = (ctypes.c_uint8 * FS_DISKINFO_SIZE)()
        self.assertEqual(
            self.lib.mtk_ccci_fs_encode_disk_info(ctypes.byref(facts), wire, FS_DISKINFO_SIZE),
            0,
        )
        raw_wire = bytes(wire)
        self.assertEqual(len(raw_wire), 84)
        self.assertEqual(raw_wire[0:24], b"\x00" * 24)
        self.assertEqual(raw_wire[0x18], ord("W"))
        self.assertEqual(raw_wire[0x19], 1)
        self.assertEqual(raw_wire[0x1A:0x1C], b"\x00\x00")
        words = struct.unpack_from("<14I", raw_wire, 0x1C)
        # SerialNumber, firstPhysical, FATType, FATCount, MaxDirEntries == 0
        self.assertEqual(words[0:5], (0, 0, 0, 0, 0))
        # BytesPerSector=512, SectorsPerCluster=8
        self.assertEqual(words[5:7], (512, 8))
        # TotalClusters & FreeClusters quantized to 256-cluster size class
        self.assertEqual(words[7], 53627965 & ~255)
        self.assertEqual(words[8], 0)  # BadClusters
        self.assertEqual(words[9], 42992189 & ~255)
        self.assertEqual(words[10:14], (0, 0, 0, 0))

        # Null facts -> 84 zero bytes; short buffer -> -ENOSPC
        self.assertEqual(self.lib.mtk_ccci_fs_encode_disk_info(None, wire, FS_DISKINFO_SIZE), 0)
        self.assertEqual(bytes(wire), b"\x00" * 84)
        self.assertEqual(
            self.lib.mtk_ccci_fs_encode_disk_info(ctypes.byref(facts), wire, 83),
            -errno.ENOSPC,
        )

        # Round-trip 0x100E parse + 120B reply build
        wdrv = "W:\\\x00".encode("utf-16-le")
        req_pkt = (
            make_ccci_hdr(0, 44, CH_FS_RX, 2, True, 0)
            + struct.pack("<II", FS_OP_GETDISKINFO, 2)
            + struct.pack("<I", len(wdrv))
            + wdrv
            + struct.pack("<II", 4, FS_DI_BASIC_INFO | FS_DI_FREE_SPACE)
        )
        req = FsReq()
        self.assertEqual(
            self.lib.mtk_ccci_fs_parse_req(
                (ctypes.c_uint8 * len(req_pkt)).from_buffer_copy(req_pkt),
                len(req_pkt),
                ctypes.byref(req),
            ),
            0,
        )
        self.assertEqual((req.op_id, req.argc), (FS_OP_GETDISKINFO, 2))
        self.assertEqual(self.lib.mtk_ccci_fs_encode_disk_info(ctypes.byref(facts), wire, FS_DISKINFO_SIZE), 0)
        w_ret = (ctypes.c_uint8 * 4)(*struct.pack("<i", 0))
        out_args = (RpcArg * 2)(RpcArg(4, w_ret), RpcArg(FS_DISKINFO_SIZE, wire))
        rep_buf = (ctypes.c_uint8 * 512)()
        rep_len = ctypes.c_size_t(0)
        self.assertEqual(
            self.lib.mtk_ccci_fs_build_reply(
                ctypes.byref(req), 1, True, out_args, 2, rep_buf, len(rep_buf), ctypes.byref(rep_len)
            ),
            0,
        )
        # 24 + (4+4) + (4+84) = 120B
        self.assertEqual(rep_len.value, 120)
        self.assertEqual(struct.unpack_from("<IIII", rep_buf, 16), (FS_API_RESP_ID | FS_OP_GETDISKINFO, 2, 4, 0))
        self.assertEqual(struct.unpack_from("<I", rep_buf, 32)[0], 84)
        self.assertEqual(bytes(rep_buf[36:120]), bytes(wire))

    def test_fs_getattributes_policy_and_attr_from_mode(self) -> None:
        # Mode -> DOS attribute conversion (ccci_fsd.c:123-177)
        self.assertEqual(self.lib.mtk_ccci_fs_attr_from_mode(0o100444), FS_ATTR_READ_ONLY)
        self.assertEqual(self.lib.mtk_ccci_fs_attr_from_mode(0o100440), FS_ATTR_READ_ONLY)
        self.assertEqual(self.lib.mtk_ccci_fs_attr_from_mode(0o100644), 0)
        self.assertEqual(self.lib.mtk_ccci_fs_attr_from_mode(0o100555), 0)
        self.assertEqual(self.lib.mtk_ccci_fs_attr_from_mode(0o040755), FS_ATTR_DIR)
        self.assertEqual(self.lib.mtk_ccci_fs_attr_from_mode(0o040444), FS_ATTR_DIR | FS_ATTR_READ_ONLY)

        # Path classification labels match OPEN exactly without leaking path text
        host_buf = ctypes.create_string_buffer(256)
        cls_lbl = ctypes.c_char_p(None)
        fs_err = ctypes.c_int(0)
        cases = [
            ("R:\\cacerts\\tls\\x\x00", FS_PATH_ALLOWED_RO, FS_NO_ERROR, b"allowed-ro:md", b"/vendor/etc/md/cacerts/tls/x"),
            ("T:\\config\\mcfg.xml\x00", FS_PATH_ALLOWED_RO, FS_NO_ERROR, b"allowed-ro:mdota", b"/vendor/etc/mdota/config/mcfg.xml"),
            ("W:\\WMT_SOC.cfg\x00", FS_PATH_ALLOWED_RO, FS_NO_ERROR, b"allowed-ro:firmware", b"/vendor/firmware/WMT_SOC.cfg"),
            ("Z:\\NVRAM\\NVD_IMEI\\MP0B_001\x00", FS_PATH_SENSITIVE, FS_ACCESS_DENIED, b"sensitive:nvdata", b""),
            ("X:\\protect_f\\md\\item\x00", FS_PATH_SENSITIVE, FS_ACCESS_DENIED, b"sensitive:protect-f", b""),
            ("Y:\\protect_s\\md\\item\x00", FS_PATH_SENSITIVE, FS_ACCESS_DENIED, b"sensitive:protect-s", b""),
            ("V:\\md_cmn\\item\x00", FS_PATH_SENSITIVE, FS_ACCESS_DENIED, b"sensitive:nvdata-cmn", b""),
            ("U:\\mdlpm.cfg\x00", FS_PATH_SENSITIVE, FS_ACCESS_DENIED, b"sensitive:mdlpm", b""),
            ("S:\\nvcfg\\item\x00", FS_PATH_SENSITIVE, FS_ACCESS_DENIED, b"sensitive:nvcfg", b""),
            ("W:\\WIFI_NVRAM.bin\x00", FS_PATH_SENSITIVE, FS_ACCESS_DENIED, b"sensitive:token", b""),
            ("T:\\..\\nvdata\\x\x00", FS_PATH_INVALID, FS_ACCESS_DENIED, b"invalid:traversal", b""),
            ("P:\\unknown\\cfg.bin\x00", FS_PATH_UNKNOWN_DRIVE, FS_PATH_NOT_FOUND, b"unknown-drive", b""),
            ("T:\\cfg", FS_PATH_INVALID, FS_INVALID_FILENAME, b"invalid:syntax", b""),
        ]
        for wpath, exp_cls, exp_err, exp_lbl, exp_host in cases:
            raw = wpath.encode("utf-16-le")
            c_w = (ctypes.c_uint8 * len(raw)).from_buffer_copy(raw)
            host_buf.value = b""
            cls_lbl.value = None
            cls = self.lib.mtk_ccci_fs_classify_wpath_ex(
                c_w, len(raw), host_buf, 256, ctypes.byref(cls_lbl), ctypes.byref(fs_err)
            )
            self.assertEqual((wpath, cls, fs_err.value, cls_lbl.value, host_buf.value), (wpath, exp_cls, exp_err, exp_lbl, exp_host))

        # Round-trip 68B GETATTRIBUTES (0x1010) parse + 32B reply build
        wpath_20 = "Z:\\NVD_DATA\\MD_CFG_\x00".encode("utf-16-le")  # 40B
        self.assertEqual(len(wpath_20), 40)
        req_pkt = (
            make_ccci_hdr(0, 68, CH_FS_RX, 2, True, 0)
            + struct.pack("<II", FS_OP_GETATTRIBUTES, 1)
            + struct.pack("<I", len(wpath_20))
            + wpath_20
        )
        self.assertEqual(len(req_pkt), 68)
        req = FsReq()
        self.assertEqual(
            self.lib.mtk_ccci_fs_parse_req(
                (ctypes.c_uint8 * len(req_pkt)).from_buffer_copy(req_pkt),
                len(req_pkt),
                ctypes.byref(req),
            ),
            0,
        )
        self.assertEqual((req.op_id, req.argc, req.args[0].len), (FS_OP_GETATTRIBUTES, 1, 40))

        w_ret = (ctypes.c_uint8 * 4)(*struct.pack("<i", FS_ACCESS_DENIED))
        out_args = (RpcArg * 1)(RpcArg(4, w_ret))
        rep_buf = (ctypes.c_uint8 * 128)()
        rep_len = ctypes.c_size_t(0)
        self.assertEqual(
            self.lib.mtk_ccci_fs_build_reply(
                ctypes.byref(req), 2, True, out_args, 1, rep_buf, len(rep_buf), ctypes.byref(rep_len)
            ),
            0,
        )
        self.assertEqual(rep_len.value, 32)
        self.assertEqual(
            struct.unpack_from("<IIII", rep_buf, 16),
            (FS_API_RESP_ID | FS_OP_GETATTRIBUTES, 1, 4, FS_ACCESS_DENIED & 0xFFFFFFFF),
        )

    def test_fs_getfiledetail_parse_encode_and_policy(self) -> None:
        # 1. Encode bounds and little-endian 64-bit {mtime, atime, ctime} layout
        detail = FsFileDetail(
            mtime=0x000000017A8B9C0D,
            atime=0x0000000211223344,
            ctime=0x0000000355667788,
        )
        wire = (ctypes.c_uint8 * FS_FILE_DETAIL_SIZE)()
        self.assertEqual(self.lib.mtk_ccci_fs_encode_file_detail(ctypes.byref(detail), None, FS_FILE_DETAIL_SIZE), -errno.EINVAL)
        self.assertEqual(self.lib.mtk_ccci_fs_encode_file_detail(ctypes.byref(detail), wire, FS_FILE_DETAIL_SIZE - 1), -errno.ENOSPC)
        ctypes.memset(wire, 0xAA, FS_FILE_DETAIL_SIZE)
        self.assertEqual(self.lib.mtk_ccci_fs_encode_file_detail(None, wire, FS_FILE_DETAIL_SIZE), 0)
        self.assertEqual(bytes(wire), b"\x00" * FS_FILE_DETAIL_SIZE)

        self.assertEqual(self.lib.mtk_ccci_fs_encode_file_detail(ctypes.byref(detail), wire, FS_FILE_DETAIL_SIZE), 0)
        self.assertEqual(
            struct.unpack("<QQQ", bytes(wire)),
            (0x000000017A8B9C0D, 0x0000000211223344, 0x0000000355667788),
        )

        # 2. Parse 0x1025 GETFILEDETAIL request and build 60B [RetVal(4B), FS_FileDetail(24B)] reply
        wpath = "Z:\\\\NVRAM\\\\MP0B_001\x00".encode("utf-16-le")
        padded_len = (len(wpath) + 3) & ~3
        req_pkt = bytearray(24 + 4 + padded_len)
        req_pkt[0:16] = make_ccci_hdr(0, len(req_pkt), CH_FS_RX, 41, True, 3)
        struct.pack_into("<III", req_pkt, 16, FS_OP_GETFILEDETAIL, 1, len(wpath))
        req_pkt[28 : 28 + len(wpath)] = wpath

        req = FsReq()
        self.assertEqual(
            self.lib.mtk_ccci_fs_parse_req(
                (ctypes.c_uint8 * len(req_pkt)).from_buffer_copy(req_pkt),
                len(req_pkt),
                ctypes.byref(req),
            ),
            0,
        )
        self.assertEqual((req.op_id, req.argc, req.args[0].len), (FS_OP_GETFILEDETAIL, 1, len(wpath)))

        w_ret = (ctypes.c_uint8 * 4)(*struct.pack("<i", 0))
        out_args = (RpcArg * 2)(RpcArg(4, w_ret), RpcArg(FS_FILE_DETAIL_SIZE, wire))
        rep_buf = (ctypes.c_uint8 * 128)()
        rep_len = ctypes.c_size_t(0)
        self.assertEqual(
            self.lib.mtk_ccci_fs_build_reply(
                ctypes.byref(req), 41, True, out_args, 2, rep_buf, len(rep_buf), ctypes.byref(rep_len)
            ),
            0,
        )
        # 16 (CCCI hdr) + 8 (op_id + argc) + 8 (arg0 len+val) + 28 (arg1 len+24B) = 60B
        self.assertEqual(rep_len.value, 60)
        self.assertEqual(
            struct.unpack_from("<IIIII", rep_buf, 16),
            (FS_API_RESP_ID | FS_OP_GETFILEDETAIL, 2, 4, 0, FS_FILE_DETAIL_SIZE),
        )
        self.assertEqual(
            struct.unpack_from("<QQQ", rep_buf, 36),
            (0x000000017A8B9C0D, 0x0000000211223344, 0x0000000355667788),
        )

        # 3. Root confinement & escape policy under FS_ROOT_REAL vs FS_ROOT_DENY
        host_buf = ctypes.create_string_buffer(256)
        cls_lbl = ctypes.c_char_p(None)
        fs_err = ctypes.c_int(0)
        drv = ctypes.c_char(b"\x00")
        for wpath_str, mode, exp_cls, exp_err, exp_host in (
            ("Z:\\\\NVRAM\\\\CAL\x00", FS_ROOT_REAL, FS_PATH_REAL_RW, FS_NO_ERROR, b"/mnt/vendor/nvdata/md/NVRAM/CAL"),
            ("X:\\\\SUB\\\\ITEM\x00", FS_ROOT_REAL, FS_PATH_REAL_RW, FS_NO_ERROR, b"/mnt/vendor/protect_f/md/SUB/ITEM"),
            ("Y:\\\\SUB\\\\ITEM\x00", FS_ROOT_REAL, FS_PATH_REAL_RW, FS_NO_ERROR, b"/mnt/vendor/protect_s/md/SUB/ITEM"),
            ("V:\\\\CMN\x00", FS_ROOT_REAL, FS_PATH_REAL_RW, FS_NO_ERROR, b"/mnt/vendor/nvdata/md_cmn/CMN"),
            ("S:\\NVCFG\x00", FS_ROOT_REAL, FS_PATH_REAL_RW, FS_NO_ERROR, b"/mnt/vendor/nvcfg/NVCFG"),
            ("U:\\\\MDLPM\x00", FS_ROOT_REAL, FS_PATH_SENSITIVE, FS_ACCESS_DENIED, b""),
            ("Q:\\\\TEMP\\\\SUB\x00", FS_ROOT_REAL, FS_PATH_SCRATCH, FS_NO_ERROR, b"TEMP/SUB"),
            ("Q:\\\\TEMP\\\\SUB\x00", FS_ROOT_SCRATCH, FS_PATH_SCRATCH, FS_NO_ERROR, b"TEMP/SUB"),
            ("Q:\\\\TEMP\\\\SUB\x00", FS_ROOT_DENY, FS_PATH_SENSITIVE, FS_ACCESS_DENIED, b""),
            ("Z:\\NVRAM\\CAL\x00", FS_ROOT_DENY, FS_PATH_SENSITIVE, FS_ACCESS_DENIED, b""),
            ("Z:\\..\\etc\\passwd\x00", FS_ROOT_REAL, FS_PATH_INVALID, FS_ACCESS_DENIED, b""),
            ("Z:\\NVRAM\\.\\x\x00", FS_ROOT_REAL, FS_PATH_INVALID, FS_ACCESS_DENIED, b""),
            ("C:\\outside\x00", FS_ROOT_REAL, FS_PATH_UNKNOWN_DRIVE, FS_PATH_NOT_FOUND, b""),
        ):
            raw = wpath_str.encode("utf-16-le")
            c_w = (ctypes.c_uint8 * len(raw)).from_buffer_copy(raw)
            host_buf.value = b""
            cls_lbl.value = None
            cls = self.lib.mtk_ccci_fs_classify_wpath_root_mode(
                c_w, len(raw), mode, mode != FS_ROOT_DENY,
                ctypes.byref(drv), host_buf, 256, ctypes.byref(cls_lbl), ctypes.byref(fs_err),
            )
            self.assertEqual((wpath_str, mode, cls, fs_err.value, host_buf.value), (wpath_str, mode, exp_cls, exp_err, exp_host))

    def test_fs_scratch_classification_and_in_memory_roundtrip(self) -> None:
        # 1. Mode classifier: default off matches old policy; opt-in classifies Z/X/Y/V/U/S
        host_buf = ctypes.create_string_buffer(256)
        cls_lbl = ctypes.c_char_p(None)
        fs_err = ctypes.c_int(0)
        drv = ctypes.c_char(b"\x00")

        for wpath, exp_drv, exp_lbl, exp_rel in (
            ("Z:\\NVRAM\\NVD_IMEI\\MP0B_001\x00", b"Z", b"scratch:z", b"NVRAM/NVD_IMEI/MP0B_001"),
            ("X:\\protect_f\\md\\item\x00", b"X", b"scratch:x", b"protect_f/md/item"),
            ("Y:\\protect_s\\md\\item\x00", b"Y", b"scratch:y", b"protect_s/md/item"),
            ("V:\\md_cmn\\item\x00", b"V", b"scratch:v", b"md_cmn/item"),
            ("U:\\mdlpm.cfg\x00", b"U", b"scratch:u", b"mdlpm.cfg"),
            ("S:\\nvcfg\\item\x00", b"S", b"scratch:s", b"nvcfg/item"),
            ("Q:\\temp\\item\x00", b"Q", b"scratch:q", b"temp/item"),
        ):
            raw = wpath.encode("utf-16-le")
            c_w = (ctypes.c_uint8 * len(raw)).from_buffer_copy(raw)

            # Default-off -> SENSITIVE / ACCESS_DENIED
            host_buf.value = b""
            cls_off = self.lib.mtk_ccci_fs_classify_wpath_mode(
                c_w, len(raw), False, False, ctypes.byref(drv),
                host_buf, 256, ctypes.byref(cls_lbl), ctypes.byref(fs_err)
            )
            self.assertEqual((cls_off, fs_err.value), (FS_PATH_SENSITIVE, FS_ACCESS_DENIED))

            # Scratch enabled -> SCRATCH with clean static label and relative path
            host_buf.value = b""
            cls_on = self.lib.mtk_ccci_fs_classify_wpath_mode(
                c_w, len(raw), True, False, ctypes.byref(drv),
                host_buf, 256, ctypes.byref(cls_lbl), ctypes.byref(fs_err)
            )
            self.assertEqual(
                (cls_on, fs_err.value, drv.value, cls_lbl.value, host_buf.value),
                (FS_PATH_SCRATCH, FS_NO_ERROR, exp_drv, exp_lbl, exp_rel),
            )

        # Q: disk name + label normalization work in scratch/real and deny in DENY
        q_raw = "Q:\x00".encode("utf-16-le")
        c_q = (ctypes.c_uint8 * len(q_raw)).from_buffer_copy(q_raw)
        for q_mode, exp_q_cls, exp_q_err, exp_q_lbl in (
            (FS_ROOT_DENY, FS_PATH_SENSITIVE, FS_ACCESS_DENIED, b"sensitive:vendor-de"),
            (FS_ROOT_SCRATCH, FS_PATH_SCRATCH, FS_NO_ERROR, b"scratch:q"),
            (FS_ROOT_REAL, FS_PATH_SCRATCH, FS_NO_ERROR, b"scratch:q"),
        ):
            cls_lbl.value = None
            cls = self.lib.mtk_ccci_fs_classify_disk_name_root_mode(
                c_q, len(q_raw), q_mode, ctypes.byref(drv), None,
                ctypes.byref(cls_lbl), ctypes.byref(fs_err),
            )
            self.assertEqual((q_mode, cls, fs_err.value, cls_lbl.value), (q_mode, exp_q_cls, exp_q_err, exp_q_lbl))
        self.lib.mtk_ccci_scratch_drive_label.restype = ctypes.c_char_p
        self.assertEqual(self.lib.mtk_ccci_scratch_drive_label(ord(b"q")), b"scratch:q")
        self.assertEqual(self.lib.mtk_ccci_scratch_drive_label(ord(b"R")), None)

        # T:/W: keep RO policy and traversal/drive-relative escapes stay denied even in scratch mode
        for bad_path, exp_cls, exp_err in (
            ("T:\\config\\mcfg.xml\x00", FS_PATH_ALLOWED_RO, FS_NO_ERROR),
            ("W:\\WIFI_NVRAM.bin\x00", FS_PATH_SENSITIVE, FS_ACCESS_DENIED),
            ("Z:\\..\\etc\\passwd\x00", FS_PATH_INVALID, FS_ACCESS_DENIED),
            ("Z:\\NVRAM\\.\\x\x00", FS_PATH_INVALID, FS_ACCESS_DENIED),
            ("Z:relative.bin\x00", FS_PATH_INVALID, FS_INVALID_FILENAME),
            ("Z:\\NVRAM\\\\..\\bad\x00", FS_PATH_INVALID, FS_ACCESS_DENIED),
            ("Z:\\NVRAM\\\\item\x00", FS_PATH_SCRATCH, FS_NO_ERROR),
            ("R:\\cacerts\\tls\\x\x00", FS_PATH_ALLOWED_RO, FS_NO_ERROR),
            ("P:\\unknown\\cfg.bin\x00", FS_PATH_UNKNOWN_DRIVE, FS_PATH_NOT_FOUND),
        ):
            raw = bad_path.encode("utf-16-le")
            c_w = (ctypes.c_uint8 * len(raw)).from_buffer_copy(raw)
            host_buf.value = b""
            cls = self.lib.mtk_ccci_fs_classify_wpath_mode(
                c_w, len(raw), True, True, ctypes.byref(drv),
                host_buf, 256, ctypes.byref(cls_lbl), ctypes.byref(fs_err)
            )
            self.assertEqual((bad_path, cls, fs_err.value), (bad_path, exp_cls, exp_err))

        # 2. Compile & execute direct C tests for mtk_ccci_scratch_* with leak tracking
        cc = _find_compiler()
        assert cc is not None
        scratch_c = r"""
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mtk-ccci-hs.h"

struct track_alloc {
    int64_t live;
};

static void *t_zalloc(void *priv, size_t size)
{
    struct track_alloc *t = priv;
    void *p = calloc(1, size);
    if (p)
        t->live++;
    return p;
}

static void t_free(void *priv, void *ptr)
{
    struct track_alloc *t = priv;
    if (!ptr)
        return;
    t->live--;
    free(ptr);
}

int main(void)
{
    struct track_alloc tr = { 0 };
    struct mtk_ccci_scratch_mem_ops ops = { t_zalloc, t_free, &tr };
    struct mtk_ccci_scratch_fs *sfs = mtk_ccci_scratch_fs_create(&ops);
    struct mtk_ccci_scratch_teardown_stats stats;
    struct mtk_ccci_fs_disk_facts df;
    u32 files = 99, dirs = 99, handles = 99, sz = 0, rd = 0, wr = 0;
    size_t bytes = 99, wnb = 0;
    s32 h = -1, fh = -1, pos = -1;
    u8 buf[64], dos[MTK_CCCI_FS_DOS_DIR_ENTRY_SIZE], wn[128];

    assert(sfs != NULL);
    assert(mtk_ccci_scratch_fs_stats(sfs, &files, &dirs, &bytes, &handles) == 0);
    assert(files == 0 && dirs == 0 && bytes == 0 && handles == 0);

    assert(mtk_ccci_scratch_get_attr(sfs, 'Z', "") == MTK_CCCI_FS_ATTR_DIR);
    assert(mtk_ccci_scratch_get_attr(sfs, 'Z', "NVRAM") == MTK_CCCI_FS_FILE_NOT_FOUND);
    assert(mtk_ccci_scratch_mkdir(sfs, 'Z', "NVRAM") == 0);
    assert(mtk_ccci_scratch_mkdir(sfs, 'Z', "NVRAM/NVD") == 0);
    assert(mtk_ccci_scratch_get_attr(sfs, 'Z', "NVRAM/NVD") == MTK_CCCI_FS_ATTR_DIR);

    /* Create + write + seek + read + attr */
    assert(mtk_ccci_scratch_open(sfs, 'Z', "NVRAM/NVD/ITEM_A", MTK_CCCI_FS_CREATE, &h) == 0);
    assert(h > (s32)MTK_CCCI_FS_HANDLE_SCRATCH_BASE);
    assert(mtk_ccci_scratch_write(sfs, (u32)h, (const u8 *)"HELLO_SCRATCH", 13, &wr) == 0 && wr == 13);
    assert(mtk_ccci_scratch_get_size(sfs, (u32)h, &sz) == 0 && sz == 13);
    assert(mtk_ccci_scratch_seek(sfs, (u32)h, 6, MTK_CCCI_FS_SEEK_SET, &pos) == 0 && pos == 6);
    assert(mtk_ccci_scratch_read(sfs, (u32)h, buf, sizeof(buf), &rd) == 0 && rd == 7);
    assert(memcmp(buf, "SCRATCH", 7) == 0);
    assert(mtk_ccci_scratch_get_attr(sfs, 'Z', "NVRAM/NVD/ITEM_A") == 0);
    /* Deleting open file denied */
    assert(mtk_ccci_scratch_unlink(sfs, 'Z', "NVRAM/NVD/ITEM_A") == MTK_CCCI_FS_ACCESS_DENIED);
    assert(mtk_ccci_scratch_close(sfs, (u32)h) == 0);

    /* FindFirst / FindNext / FindClose */
    assert(mtk_ccci_scratch_open(sfs, 'Z', "NVRAM/NVD/ITEM_B", MTK_CCCI_FS_CREATE, &h) == 0);
    assert(mtk_ccci_scratch_close(sfs, (u32)h) == 0);
    assert(mtk_ccci_scratch_find_first(sfs, 'Z', "NVRAM/NVD/ITEM_*", 0, 0, 32, dos, sizeof(dos), wn, sizeof(wn), &wnb, &fh) == 0);
    assert(fh > (s32)MTK_CCCI_FS_HANDLE_SCRATCH_BASE && wnb == 14);
    assert(mtk_ccci_scratch_find_next(sfs, (u32)fh, 32, dos, sizeof(dos), wn, sizeof(wn), &wnb) == 0 && wnb == 14);
    assert(mtk_ccci_scratch_find_next(sfs, (u32)fh, 32, dos, sizeof(dos), wn, sizeof(wn), &wnb) == MTK_CCCI_FS_NO_MORE_FILES);
    assert(mtk_ccci_scratch_find_close(sfs, (u32)fh) == 0);

    /* DiskInfo reports writable RAM capacity */
    assert(mtk_ccci_scratch_get_disk_info(sfs, 'Z', &df) == 0);
    assert(df.drive_letter == 'Z' && !df.write_protect && df.total_blocks == 1024);

    /* Traversal & root mutation rejection */
    assert(mtk_ccci_scratch_mkdir(sfs, 'Z', "../escape") == MTK_CCCI_FS_INVALID_FILENAME);
    assert(mtk_ccci_scratch_rmdir(sfs, 'Z', "") == MTK_CCCI_FS_ACCESS_DENIED);
    assert(mtk_ccci_scratch_rmdir(sfs, 'Z', "NVRAM/NVD") == MTK_CCCI_FS_GENERAL_FAILURE);

    /* Rename + Move + XDelete */
    assert(mtk_ccci_scratch_rename(sfs, 'Z', "NVRAM/NVD/ITEM_A", 'Z', "NVRAM/NVD/ITEM_C") == 0);
    assert(mtk_ccci_scratch_move(sfs, 'Z', "NVRAM/NVD/ITEM_C", 'X', "COPY_C", MTK_CCCI_FS_MOVE_COPY | MTK_CCCI_FS_MOVE_KILL) == 0);
    assert(mtk_ccci_scratch_get_attr(sfs, 'X', "COPY_C") == 0);
    assert(mtk_ccci_scratch_xdelete(sfs, 'Z', "NVRAM", MTK_CCCI_FS_FILE_TYPE | MTK_CCCI_FS_DIR_TYPE | MTK_CCCI_FS_RECURSIVE_TYPE) == 3);
    assert(mtk_ccci_scratch_get_attr(sfs, 'Z', "NVRAM") == MTK_CCCI_FS_FILE_NOT_FOUND);

    /* Teardown frees everything including still-open handle */
    assert(mtk_ccci_scratch_open(sfs, 'X', "OPEN_AT_EXIT", MTK_CCCI_FS_CREATE, &h) == 0);
    assert(mtk_ccci_scratch_fs_destroy(sfs, &stats) == 0);
    assert(stats.clean && stats.closed_handles == 1 && stats.remaining_nodes == 0 && stats.remaining_bytes == 0 && stats.alloc_balance == 0);
    assert(tr.live == 0);
    return 0;
}
"""
        with tempfile.TemporaryDirectory() as td_raw:
            td = Path(td_raw)
            inc_dir = td / "include"
            src_dir = td / "src"
            src_dir.mkdir(parents=True)
            _write_shims(inc_dir)
            shutil.copy2(HS_C, src_dir / "mtk-ccci-hs.c")
            shutil.copy2(HS_H, src_dir / "mtk-ccci-hs.h")
            test_c = src_dir / "test_scratch.c"
            test_bin = td / "test_scratch"
            test_c.write_text(scratch_c)
            subprocess.run(
                [
                    cc, "-O2", "-Wall", "-Wextra", "-Werror", "-pthread",
                    f"-I{inc_dir}", f"-I{src_dir}",
                    str(test_c), str(src_dir / "mtk-ccci-hs.c"),
                    "-o", str(test_bin),
                ],
                check=True,
            )
            subprocess.run([str(test_bin)], check=True)

    def test_fs_scratch_fault_injection_limits_escapes_and_concurrency(self) -> None:
        # 1. Path normalization & escape attempts (dot segments, absolute paths,
        # embedded NULs, over-long UTF-16, double slashes, wide non-ASCII)
        host_buf = ctypes.create_string_buffer(256)
        cls_lbl = ctypes.c_char_p(None)
        fs_err = ctypes.c_int(0)
        drv = ctypes.c_char(b"\x00")
        disk_drv = ctypes.c_char(b"\x00")
        disk_root = ctypes.c_char_p(None)

        escape_cases = [
            # Dot segments & drive-relative dot escapes
            ("Z:\\..\\x\x00".encode("utf-16-le"), FS_PATH_INVALID, FS_ACCESS_DENIED, b"invalid:traversal"),
            ("Z:\\.\\x\x00".encode("utf-16-le"), FS_PATH_INVALID, FS_ACCESS_DENIED, b"invalid:traversal"),
            ("Z:\\a\\..\\b\x00".encode("utf-16-le"), FS_PATH_INVALID, FS_ACCESS_DENIED, b"invalid:traversal"),
            ("Z:\\a\\.\\b\x00".encode("utf-16-le"), FS_PATH_INVALID, FS_ACCESS_DENIED, b"invalid:traversal"),
            ("Z:\\a\\.\x00".encode("utf-16-le"), FS_PATH_INVALID, FS_ACCESS_DENIED, b"invalid:traversal"),
            ("Z:\\a\\..\x00".encode("utf-16-le"), FS_PATH_INVALID, FS_ACCESS_DENIED, b"invalid:traversal"),
            ("Z:.\x00".encode("utf-16-le"), FS_PATH_INVALID, FS_ACCESS_DENIED, b"invalid:traversal"),
            ("Z:..\x00".encode("utf-16-le"), FS_PATH_INVALID, FS_ACCESS_DENIED, b"invalid:traversal"),
            ("Z:./a\x00".encode("utf-16-le"), FS_PATH_INVALID, FS_ACCESS_DENIED, b"invalid:traversal"),
            ("T:./a\x00".encode("utf-16-le"), FS_PATH_INVALID, FS_ACCESS_DENIED, b"invalid:traversal"),
            ("Z:\\foo..bar\x00".encode("utf-16-le"), FS_PATH_INVALID, FS_ACCESS_DENIED, b"invalid:traversal"),
            # Absolute / non-drive escapes (double-slash subpaths & allow_root_only=False bare roots checked below)
            ("/etc/passwd\x00".encode("utf-16-le"), FS_PATH_INVALID, FS_PATH_NOT_FOUND, b"invalid:syntax"),
            ("\\etc\\passwd\x00".encode("utf-16-le"), FS_PATH_INVALID, FS_PATH_NOT_FOUND, b"invalid:syntax"),
            ("Z:\\\\.\\\\x\x00".encode("utf-16-le"), FS_PATH_INVALID, FS_ACCESS_DENIED, b"invalid:traversal"),
            ("Z:\\a\\\\..\\\\b\x00".encode("utf-16-le"), FS_PATH_INVALID, FS_ACCESS_DENIED, b"invalid:traversal"),
            # Embedded NUL smuggling (non-zero payload after NUL)
            ("Z:\\NVRAM\\ok\x00\\..\\evil\x00".encode("utf-16-le"), FS_PATH_INVALID, FS_INVALID_FILENAME, b"invalid:syntax"),
            ("Z:\\\x00a\x00".encode("utf-16-le"), FS_PATH_INVALID, FS_INVALID_FILENAME, b"invalid:syntax"),
            ("\x00Z:\\ok\x00".encode("utf-16-le"), FS_PATH_INVALID, FS_INVALID_FILENAME, b"invalid:syntax"),
            # Over-long UTF-16 & odd lengths & wide non-ASCII homoglyphs
            (("Z:\\" + ("a" * 253) + "\x00").encode("utf-16-le"), FS_PATH_INVALID, FS_INVALID_FILENAME, b"invalid:syntax"),
            (("Z:\\" + ("a" * 253)).encode("utf-16-le"), FS_PATH_INVALID, FS_INVALID_FILENAME, b"invalid:syntax"),
            (("Z:\\" + ("a" * 260) + "\x00").encode("utf-16-le"), FS_PATH_INVALID, FS_INVALID_FILENAME, b"invalid:syntax"),
            (b"Z\x00:\x00\\\x00a\x00\x00", FS_PATH_INVALID, FS_INVALID_FILENAME, b"invalid:syntax"),
            (b"\x2e\x01\x2f\x01\x00\x00", FS_PATH_INVALID, FS_INVALID_FILENAME, b"invalid:syntax"),
        ]
        for raw, exp_cls, exp_err, exp_lbl in escape_cases:
            c_w = (ctypes.c_uint8 * len(raw)).from_buffer_copy(raw)
            host_buf.value = b""
            cls_lbl.value = None
            cls = self.lib.mtk_ccci_fs_classify_wpath_mode(
                c_w, len(raw), True, True, ctypes.byref(drv),
                host_buf, 256, ctypes.byref(cls_lbl), ctypes.byref(fs_err)
            )
            self.assertEqual((raw, cls, fs_err.value, cls_lbl.value), (raw, exp_cls, exp_err, exp_lbl))

        # Trailing NUL padding (all-zero pad after NUL) & GPL ccci_fsd '//' collapsing remain accepted; over-small host_cap -> FS_PATH_OVER_LEN
        padded_ok = "Z:\\NVRAM\\item\x00\x00\x00".encode("utf-16-le")
        cls = self.lib.mtk_ccci_fs_classify_wpath_mode(
            (ctypes.c_uint8 * len(padded_ok)).from_buffer_copy(padded_ok),
            len(padded_ok), True, False, ctypes.byref(drv),
            host_buf, 256, ctypes.byref(cls_lbl), ctypes.byref(fs_err)
        )
        self.assertEqual((cls, fs_err.value, host_buf.value), (FS_PATH_SCRATCH, FS_NO_ERROR, b"NVRAM/item"))

        for root_only_raw in ("Z:\\\x00".encode("utf-16-le"), "Z://\x00".encode("utf-16-le"), "Z:\\\\\\\\\x00".encode("utf-16-le")):
            host_buf.value = b""
            cls_lbl.value = None
            cls_ro = self.lib.mtk_ccci_fs_classify_wpath_mode(
                (ctypes.c_uint8 * len(root_only_raw)).from_buffer_copy(root_only_raw),
                len(root_only_raw), True, False, ctypes.byref(drv),
                host_buf, 256, ctypes.byref(cls_lbl), ctypes.byref(fs_err)
            )
            self.assertEqual((root_only_raw, cls_ro, fs_err.value, cls_lbl.value), (root_only_raw, FS_PATH_INVALID, FS_INVALID_FILENAME, b"invalid:syntax"))

        for norm_raw, exp_rel in (
            ("Z://foo\x00".encode("utf-16-le"), b"foo"),
            ("Z:\\\\foo\x00".encode("utf-16-le"), b"foo"),
            ("Z:\\a\\\\b\x00".encode("utf-16-le"), b"a/b"),
            ("Z:\\a\\b\\\\\x00".encode("utf-16-le"), b"a/b"),
        ):
            host_buf.value = b""
            cls_lbl.value = None
            cls_n = self.lib.mtk_ccci_fs_classify_wpath_mode(
                (ctypes.c_uint8 * len(norm_raw)).from_buffer_copy(norm_raw),
                len(norm_raw), True, False, ctypes.byref(drv),
                host_buf, 256, ctypes.byref(cls_lbl), ctypes.byref(fs_err)
            )
            self.assertEqual((norm_raw, cls_n, fs_err.value, host_buf.value), (norm_raw, FS_PATH_SCRATCH, FS_NO_ERROR, exp_rel))

        small_buf = ctypes.create_string_buffer(8)
        cls_over = self.lib.mtk_ccci_fs_classify_wpath_mode(
            (ctypes.c_uint8 * len(padded_ok)).from_buffer_copy(padded_ok),
            len(padded_ok), True, False, ctypes.byref(drv),
            small_buf, 8, ctypes.byref(cls_lbl), ctypes.byref(fs_err)
        )
        self.assertEqual((cls_over, fs_err.value, cls_lbl.value), (FS_PATH_INVALID, FS_PATH_OVER_LEN, b"invalid:overlen"))

        # Disk name embedded NUL smuggling & traversal
        for bad_disk in (b"Z:\x00evil", "Z:\x00..\x00".encode("utf-16-le"), "Z://\x00".encode("utf-16-le"), "Z:.\x00".encode("utf-16-le")):
            cls_d = self.lib.mtk_ccci_fs_classify_disk_name_mode(
                (ctypes.c_uint8 * len(bad_disk)).from_buffer_copy(bad_disk),
                len(bad_disk), True, ctypes.byref(disk_drv),
                ctypes.byref(disk_root), ctypes.byref(cls_lbl), ctypes.byref(fs_err)
            )
            self.assertEqual(cls_d, FS_PATH_INVALID)

        # 2. C fault-injection + limit + error-unwind + concurrency suite under ASan/UBSan
        cc = _find_compiler()
        assert cc is not None
        fi_c = r"""
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mtk-ccci-hs.h"

struct fi_alloc {
    int64_t live;
    int64_t alloc_calls;
    int64_t fail_on_call; /* >0 fails that specific 1-based zalloc call */
    pthread_mutex_t m;
};

static void *fi_zalloc(void *priv, size_t size)
{
    struct fi_alloc *f = priv;
    void *p;
    int64_t seq;

    pthread_mutex_lock(&f->m);
    seq = ++f->alloc_calls;
    if (f->fail_on_call > 0 && seq == f->fail_on_call) {
        pthread_mutex_unlock(&f->m);
        return NULL;
    }
    p = calloc(1, size);
    if (p)
        f->live++;
    pthread_mutex_unlock(&f->m);
    return p;
}

static void fi_free(void *priv, void *ptr)
{
    struct fi_alloc *f = priv;

    if (!ptr)
        return;
    pthread_mutex_lock(&f->m);
    f->live--;
    pthread_mutex_unlock(&f->m);
    free(ptr);
}

static void test_create_oom_and_teardown_balance(void)
{
    int fail_step;

    for (fail_step = 1; fail_step <= 9; fail_step++) {
        struct fi_alloc fa = { 0, 0, fail_step, PTHREAD_MUTEX_INITIALIZER };
        struct mtk_ccci_scratch_mem_ops ops = { fi_zalloc, fi_free, &fa };
        struct mtk_ccci_scratch_fs *sfs = mtk_ccci_scratch_fs_create(&ops);

        assert(sfs == NULL);
        assert(fa.live == 0);
    }

    assert(mtk_ccci_scratch_fs_create(NULL) == NULL);
    {
        struct mtk_ccci_scratch_mem_ops bad_ops = { NULL, fi_free, NULL };
        assert(mtk_ccci_scratch_fs_create(&bad_ops) == NULL);
    }
    {
        struct mtk_ccci_scratch_teardown_stats st;
        assert(mtk_ccci_scratch_fs_destroy(NULL, &st) == 0 && st.clean);
    }
}

static void test_limits_handles_and_error_unwinds(void)
{
    struct fi_alloc fa = { 0, 0, 0, PTHREAD_MUTEX_INITIALIZER };
    struct mtk_ccci_scratch_mem_ops ops = { fi_zalloc, fi_free, &fa };
    struct mtk_ccci_scratch_fs *sfs = mtk_ccci_scratch_fs_create(&ops);
    struct mtk_ccci_scratch_teardown_stats stats;
    struct mtk_ccci_fs_disk_facts df;
    u32 files = 0, dirs = 0, handles = 0, wr = 0, rd = 0, sz = 0;
    size_t bytes = 0, wnb = 0;
    s32 h_list[MTK_CCCI_SCRATCH_MAX_HANDLES];
    s32 h = -1, h2 = -1, pos = -1;
    u8 chunk[4096];
    u8 dos[MTK_CCCI_FS_DOS_DIR_ENTRY_SIZE], wn[256];
    char name[32];
    int i, j;

    assert(sfs != NULL);
    memset(chunk, 0xA5, sizeof(chunk));

    /* A. Handle exhaustion: 31 handles open -> 32nd open/find fails without orphan/truncation */
    assert(mtk_ccci_scratch_open(sfs, 'Z', "KEEP", MTK_CCCI_FS_CREATE, &h) == 0);
    assert(mtk_ccci_scratch_write(sfs, (u32)h, (const u8 *)"DO_NOT_WIPE", 11, &wr) == 0 && wr == 11);
    assert(mtk_ccci_scratch_close(sfs, (u32)h) == 0);

    for (i = 0; i < (int)MTK_CCCI_SCRATCH_MAX_HANDLES - 1; i++) {
        snprintf(name, sizeof(name), "H_%02d", i);
        assert(mtk_ccci_scratch_open(sfs, 'Z', name, MTK_CCCI_FS_CREATE, &h_list[i]) == 0);
        assert(h_list[i] > (s32)MTK_CCCI_FS_HANDLE_SCRATCH_BASE);
    }
    assert(mtk_ccci_scratch_fs_stats(sfs, &files, &dirs, &bytes, &handles) == 0);
    assert(handles == MTK_CCCI_SCRATCH_MAX_HANDLES - 1);

    /* Failed CREATE must NOT leave an orphan file */
    assert(mtk_ccci_scratch_open(sfs, 'Z', "ORPHAN", MTK_CCCI_FS_CREATE, &h2) == 0);
    assert(h2 == MTK_CCCI_FS_TOO_MANY_FILES);
    assert(mtk_ccci_scratch_get_attr(sfs, 'Z', "ORPHAN") == MTK_CCCI_FS_FILE_NOT_FOUND);

    /* Failed CREATE_ALWAYS on existing file must NOT truncate KEEP */
    assert(mtk_ccci_scratch_open(sfs, 'Z', "KEEP", MTK_CCCI_FS_CREATE_ALWAYS, &h2) == 0);
    assert(h2 == MTK_CCCI_FS_TOO_MANY_FILES);

    /* Failed FINDFIRST must return TOO_MANY_FILES cleanly */
    assert(mtk_ccci_scratch_find_first(sfs, 'Z', "KEEP", 0, 0, 32, dos, sizeof(dos), wn, sizeof(wn), &wnb, &h2) == 0);
    assert(h2 == MTK_CCCI_FS_TOO_MANY_FILES && wnb == 0);

    /* Close all 31 handles and verify KEEP still holds 11 intact bytes */
    for (i = 0; i < (int)MTK_CCCI_SCRATCH_MAX_HANDLES - 1; i++) {
        assert(mtk_ccci_scratch_close(sfs, (u32)h_list[i]) == 0);
        assert(mtk_ccci_scratch_close(sfs, (u32)h_list[i]) == MTK_CCCI_FS_INVALID_FILE_HANDLE);
    }
    assert(mtk_ccci_scratch_open(sfs, 'Z', "KEEP", MTK_CCCI_FS_READ_ONLY, &h) == 0);
    assert(mtk_ccci_scratch_get_size(sfs, (u32)h, &sz) == 0 && sz == 11);
    assert(mtk_ccci_scratch_read(sfs, (u32)h, chunk, 32, &rd) == 0 && rd == 11);
    assert(memcmp(chunk, "DO_NOT_WIPE", 11) == 0);
    /* Writing to RO handle denied; bad boundary handles fail cleanly */
    assert(mtk_ccci_scratch_write(sfs, (u32)h, (const u8 *)"X", 1, &wr) == MTK_CCCI_FS_ACCESS_DENIED);
    assert(mtk_ccci_scratch_find_next(sfs, (u32)h, 32, dos, sizeof(dos), wn, sizeof(wn), &wnb) == MTK_CCCI_FS_INVALID_FILE_HANDLE);
    assert(mtk_ccci_scratch_find_close(sfs, (u32)h) == MTK_CCCI_FS_INVALID_FILE_HANDLE);
    assert(mtk_ccci_scratch_read(sfs, 0U, chunk, 4, &rd) == MTK_CCCI_FS_INVALID_FILE_HANDLE);
    assert(mtk_ccci_scratch_read(sfs, MTK_CCCI_FS_HANDLE_SCRATCH_BASE, chunk, 4, &rd) == MTK_CCCI_FS_INVALID_FILE_HANDLE);
    assert(mtk_ccci_scratch_read(sfs, MTK_CCCI_FS_HANDLE_SCRATCH_BASE + MTK_CCCI_SCRATCH_MAX_HANDLES, chunk, 4, &rd) == MTK_CCCI_FS_INVALID_FILE_HANDLE);
    assert(mtk_ccci_scratch_read(sfs, 0xffffffffU, chunk, 4, &rd) == MTK_CCCI_FS_INVALID_FILE_HANDLE);
    assert(mtk_ccci_scratch_close(sfs, (u32)h) == 0);

    /* Clean Z: so node/size accounting starts fresh */
    assert(mtk_ccci_scratch_xdelete(sfs, 'Z', "", MTK_CCCI_FS_FILE_TYPE | MTK_CCCI_FS_DIR_TYPE | MTK_CCCI_FS_RECURSIVE_TYPE) == 32);

    /* B. Per-file size limit (256 KiB) + total-size limit (4 MiB) + doubling fallback */
    for (i = 0; i < 16; i++) {
        snprintf(name, sizeof(name), "BIG_%02d", i);
        assert(mtk_ccci_scratch_open(sfs, 'Z', name, MTK_CCCI_FS_CREATE, &h) == 0);
        for (j = 0; j < 64; j++) {
            assert(mtk_ccci_scratch_write(sfs, (u32)h, chunk, 4096, &wr) == 0 && wr == 4096);
        }
        /* +1 byte past 256 KiB fails with DISK_FULL and preserves 256 KiB */
        assert(mtk_ccci_scratch_write(sfs, (u32)h, chunk, 1, &wr) == MTK_CCCI_FS_DISK_FULL);
        assert(mtk_ccci_scratch_get_size(sfs, (u32)h, &sz) == 0 && sz == MTK_CCCI_SCRATCH_MAX_FILE_BYTES);
        /* Seek past 256 KiB or INT_MAX fails cleanly */
        assert(mtk_ccci_scratch_seek(sfs, (u32)h, 0x7fffffff, MTK_CCCI_FS_SEEK_SET, &pos) == 0 && pos == 0x7fffffff);
        assert(mtk_ccci_scratch_write(sfs, (u32)h, chunk, 1, &wr) == MTK_CCCI_FS_DISK_FULL);
        assert(mtk_ccci_scratch_seek(sfs, (u32)h, 1, MTK_CCCI_FS_SEEK_CUR, &pos) == 0 && pos == MTK_CCCI_FS_INVALID_FILE_POS);
        assert(mtk_ccci_scratch_close(sfs, (u32)h) == 0);
    }
    /* Total RAM is now exactly 4 MiB */
    assert(mtk_ccci_scratch_fs_stats(sfs, &files, &dirs, &bytes, &handles) == 0);
    assert(bytes == MTK_CCCI_SCRATCH_MAX_TOTAL_BYTES);
    assert(mtk_ccci_scratch_get_disk_info(sfs, 'z', &df) == 0 && df.drive_letter == 'Z' && df.free_blocks == 0);

    /* Any further write fails DISK_FULL; MOVE_COPY | MOVE_OVERWRITE exceeding 4 MiB preserves dst */
    assert(mtk_ccci_scratch_open(sfs, 'Z', "ZERO", MTK_CCCI_FS_CREATE, &h) == 0);
    assert(mtk_ccci_scratch_write(sfs, (u32)h, chunk, 1, &wr) == MTK_CCCI_FS_DISK_FULL);
    assert(mtk_ccci_scratch_close(sfs, (u32)h) == 0);
    assert(mtk_ccci_scratch_open(sfs, 'Z', "SMALL_DST", MTK_CCCI_FS_CREATE, &h) == 0);
    assert(mtk_ccci_scratch_close(sfs, (u32)h) == 0);
    assert(mtk_ccci_scratch_move(sfs, 'Z', "BIG_00", 'Z', "SMALL_DST", MTK_CCCI_FS_MOVE_COPY | MTK_CCCI_FS_MOVE_OVERWRITE) == MTK_CCCI_FS_DISK_FULL);
    assert(mtk_ccci_scratch_get_attr(sfs, 'Z', "SMALL_DST") == 0);

    /* Unlink one 256 KiB file, test doubling-cap fallback to exact 4 MiB boundary */
    assert(mtk_ccci_scratch_unlink(sfs, 'Z', "BIG_15") == 0);
    assert(mtk_ccci_scratch_open(sfs, 'Z', "SMALL_DST", MTK_CCCI_FS_CREATE_ALWAYS, &h) == 0);
    assert(mtk_ccci_scratch_write(sfs, (u32)h, chunk, 200, &wr) == 0 && wr == 200); /* cap=256 */
    assert(mtk_ccci_scratch_close(sfs, (u32)h) == 0);
    /* Reclaim remaining space leaving exactly 144 bytes free before 4 MiB */
    assert(mtk_ccci_scratch_open(sfs, 'Z', "FILLER", MTK_CCCI_FS_CREATE, &h) == 0);
    for (j = 0; j < 63; j++)
        assert(mtk_ccci_scratch_write(sfs, (u32)h, chunk, 4096, &wr) == 0);
    assert(mtk_ccci_scratch_write(sfs, (u32)h, chunk, 4096 - 400, &wr) == 0); /* cap=256K-400, total=4M-400 */
    assert(mtk_ccci_scratch_close(sfs, (u32)h) == 0);
    /* Now SMALL_DST has cap=256 (56B spare), total_bytes=4M-144; writing 200 more bytes needs new_cap=400 (doubling 512 would overflow!) */
    assert(mtk_ccci_scratch_open(sfs, 'Z', "SMALL_DST", MTK_CCCI_FS_OPEN_NO_DIR, &h) == 0);
    assert(mtk_ccci_scratch_seek(sfs, (u32)h, 0, MTK_CCCI_FS_SEEK_END, &pos) == 0 && pos == 200);
    assert(mtk_ccci_scratch_write(sfs, (u32)h, chunk, 201, &wr) == MTK_CCCI_FS_DISK_FULL);
    assert(mtk_ccci_scratch_write(sfs, (u32)h, chunk, 200, &wr) == 0 && wr == 200);
    assert(mtk_ccci_scratch_close(sfs, (u32)h) == 0);
    assert(mtk_ccci_scratch_fs_stats(sfs, &files, &dirs, &bytes, &handles) == 0);
    assert(bytes == MTK_CCCI_SCRATCH_MAX_TOTAL_BYTES);

    assert(mtk_ccci_scratch_xdelete(sfs, 'Z', "", MTK_CCCI_FS_FILE_TYPE | MTK_CCCI_FS_DIR_TYPE | MTK_CCCI_FS_RECURSIVE_TYPE) >= 16);

    /* C. Node limit (256 total = 8 roots + 248 user nodes) */
    for (i = 0; i < 248; i++) {
        snprintf(name, sizeof(name), "N_%03d", i);
        assert(mtk_ccci_scratch_open(sfs, 'X', name, MTK_CCCI_FS_CREATE, &h) == 0);
        assert(mtk_ccci_scratch_close(sfs, (u32)h) == 0);
    }
    assert(mtk_ccci_scratch_open(sfs, 'X', "OVER_NODE", MTK_CCCI_FS_CREATE, &h) == 0 && h == MTK_CCCI_FS_DISK_FULL);
    assert(mtk_ccci_scratch_mkdir(sfs, 'Y', "OVER_DIR") == MTK_CCCI_FS_DISK_FULL);
    assert(mtk_ccci_scratch_move(sfs, 'X', "N_000", 'Y', "NEW_N", MTK_CCCI_FS_MOVE_COPY) == MTK_CCCI_FS_DISK_FULL);
    /* MOVE_COPY | MOVE_OVERWRITE replacing an existing node at MAX_NODES succeeds */
    assert(mtk_ccci_scratch_move(sfs, 'X', "N_000", 'X', "N_001", MTK_CCCI_FS_MOVE_COPY | MTK_CCCI_FS_MOVE_OVERWRITE) == 0);
    assert(mtk_ccci_scratch_xdelete(sfs, 'X', "", MTK_CCCI_FS_FILE_TYPE | MTK_CCCI_FS_DIR_TYPE | MTK_CCCI_FS_RECURSIVE_TYPE) == 248);

    /* D. OOM fault injection on mkdir, open, write, move(COPY|OVERWRITE) */
    assert(mtk_ccci_scratch_open(sfs, 'Z', "SRC", MTK_CCCI_FS_CREATE, &h) == 0);
    assert(mtk_ccci_scratch_write(sfs, (u32)h, (const u8 *)"SRC_DATA", 8, &wr) == 0);
    assert(mtk_ccci_scratch_close(sfs, (u32)h) == 0);
    assert(mtk_ccci_scratch_open(sfs, 'Z', "DST", MTK_CCCI_FS_CREATE, &h) == 0);
    assert(mtk_ccci_scratch_write(sfs, (u32)h, (const u8 *)"DST_KEEP", 8, &wr) == 0);
    assert(mtk_ccci_scratch_close(sfs, (u32)h) == 0);

    /* OOM on mkdir & open(CREATE) */
    fa.fail_on_call = fa.alloc_calls + 1;
    assert(mtk_ccci_scratch_mkdir(sfs, 'Z', "OOM_DIR") == MTK_CCCI_FS_GENERAL_FAILURE);
    fa.fail_on_call = fa.alloc_calls + 1;
    assert(mtk_ccci_scratch_open(sfs, 'Z', "OOM_FILE", MTK_CCCI_FS_CREATE, &h) == 0 && h == MTK_CCCI_FS_GENERAL_FAILURE);

    /* OOM on write buffer grow preserves existing DST_KEEP */
    assert(mtk_ccci_scratch_open(sfs, 'Z', "DST", MTK_CCCI_FS_OPEN_NO_DIR, &h) == 0);
    fa.fail_on_call = fa.alloc_calls + 1;
    assert(mtk_ccci_scratch_write(sfs, (u32)h, chunk, 512, &wr) == MTK_CCCI_FS_GENERAL_FAILURE);
    assert(mtk_ccci_scratch_get_size(sfs, (u32)h, &sz) == 0 && sz == 8);
    assert(mtk_ccci_scratch_read(sfs, (u32)h, chunk, 16, &rd) == 0 && rd == 8);
    assert(memcmp(chunk, "DST_KEEP", 8) == 0);
    assert(mtk_ccci_scratch_close(sfs, (u32)h) == 0);

    /* OOM on move(COPY | OVERWRITE) copy_node AND copy_node->data both preserve DST */
    fa.fail_on_call = fa.alloc_calls + 1;
    assert(mtk_ccci_scratch_move(sfs, 'Z', "SRC", 'Z', "DST", MTK_CCCI_FS_MOVE_COPY | MTK_CCCI_FS_MOVE_OVERWRITE) == MTK_CCCI_FS_GENERAL_FAILURE);
    fa.fail_on_call = fa.alloc_calls + 2;
    assert(mtk_ccci_scratch_move(sfs, 'Z', "SRC", 'Z', "DST", MTK_CCCI_FS_MOVE_COPY | MTK_CCCI_FS_MOVE_OVERWRITE) == MTK_CCCI_FS_GENERAL_FAILURE);
    fa.fail_on_call = 0;
    assert(mtk_ccci_scratch_open(sfs, 'Z', "DST", MTK_CCCI_FS_READ_ONLY, &h) == 0);
    assert(mtk_ccci_scratch_read(sfs, (u32)h, chunk, 16, &rd) == 0 && rd == 8 && memcmp(chunk, "DST_KEEP", 8) == 0);
    assert(mtk_ccci_scratch_close(sfs, (u32)h) == 0);

    /* E. Self-overwrite case-insensitive UAF check + type mismatch overwrite + xdelete partial recursive + cross-drive subtree drv_letter + find_first escapes */
    assert(mtk_ccci_scratch_move(sfs, 'z', "SRC", 'Z', "SRC", MTK_CCCI_FS_MOVE_COPY | MTK_CCCI_FS_MOVE_OVERWRITE) == MTK_CCCI_FS_PARAM_ERROR);
    assert(mtk_ccci_scratch_get_attr(sfs, 'Z', "SRC") == 0);

    assert(mtk_ccci_scratch_mkdir(sfs, 'Z', "D1") == 0);
    assert(mtk_ccci_scratch_mkdir(sfs, 'Z', "D1/D2") == 0);
    assert(mtk_ccci_scratch_open(sfs, 'Z', "D1/F1", MTK_CCCI_FS_CREATE, &h) == 0);
    assert(mtk_ccci_scratch_close(sfs, (u32)h) == 0);
    assert(mtk_ccci_scratch_open(sfs, 'Z', "D1/D2/F2", MTK_CCCI_FS_CREATE, &h) == 0);
    assert(mtk_ccci_scratch_close(sfs, (u32)h) == 0);

    /* Dir-over-file & file-over-nonempty-dir MOVE_OVERWRITE denied cleanly */
    assert(mtk_ccci_scratch_move(sfs, 'Z', "D1", 'Z', "DST", MTK_CCCI_FS_MOVE_COPY | MTK_CCCI_FS_MOVE_OVERWRITE) == MTK_CCCI_FS_ACCESS_DENIED);
    assert(mtk_ccci_scratch_move(sfs, 'Z', "SRC", 'Z', "D1", MTK_CCCI_FS_MOVE_COPY | MTK_CCCI_FS_MOVE_OVERWRITE) == MTK_CCCI_FS_ACCESS_DENIED);
    assert(mtk_ccci_scratch_get_attr(sfs, 'Z', "DST") == 0);
    assert(mtk_ccci_scratch_get_attr(sfs, 'Z', "D1/D2/F2") == 0);

    /* Cross-drive dir rename updates descendant drv_letter */
    assert(mtk_ccci_scratch_rename(sfs, 'Z', "D1", 'X', "D1_MOVED") == 0);
    assert(mtk_ccci_scratch_open(sfs, 'X', "D1_MOVED/D2/F2", MTK_CCCI_FS_READ_ONLY, &h) == 0);
    assert(strcmp(mtk_ccci_scratch_handle_class(sfs, (u32)h), "scratch:x") == 0);
    assert(mtk_ccci_scratch_close(sfs, (u32)h) == 0);

    /* Partial-type recursive xdelete (previously infinite-looped!) */
    assert(mtk_ccci_scratch_xdelete(sfs, 'X', "D1_MOVED", MTK_CCCI_FS_DIR_TYPE | MTK_CCCI_FS_RECURSIVE_TYPE) == 0);
    assert(mtk_ccci_scratch_xdelete(sfs, 'X', "D1_MOVED", MTK_CCCI_FS_FILE_TYPE | MTK_CCCI_FS_RECURSIVE_TYPE) == 2);
    assert(mtk_ccci_scratch_get_attr(sfs, 'X', "D1_MOVED/D2") == MTK_CCCI_FS_ATTR_DIR);
    assert(mtk_ccci_scratch_get_attr(sfs, 'X', "D1_MOVED/D2/F2") == MTK_CCCI_FS_FILE_NOT_FOUND);

    /* find_first direct C API escape rejections */
    assert(mtk_ccci_scratch_find_first(sfs, 'Z', "/*", 0, 0, 32, dos, sizeof(dos), wn, sizeof(wn), &wnb, &h) == 0 && h == MTK_CCCI_FS_INVALID_FILENAME);
    assert(mtk_ccci_scratch_find_first(sfs, 'Z', "/SRC", 0, 0, 32, dos, sizeof(dos), wn, sizeof(wn), &wnb, &h) == 0 && h == MTK_CCCI_FS_INVALID_FILENAME);
    assert(mtk_ccci_scratch_find_first(sfs, 'X', "D1_MOVED/.", 0, 0, 32, dos, sizeof(dos), wn, sizeof(wn), &wnb, &h) == 0 && h == MTK_CCCI_FS_INVALID_FILENAME);
    assert(mtk_ccci_scratch_find_first(sfs, 'X', "D1_MOVED/..", 0, 0, 32, dos, sizeof(dos), wn, sizeof(wn), &wnb, &h) == 0 && h == MTK_CCCI_FS_INVALID_FILENAME);

    assert(mtk_ccci_scratch_fs_destroy(sfs, &stats) == 0);
    assert(stats.clean && stats.alloc_balance == 0 && fa.live == 0);
}

struct mt_worker_arg {
    struct mtk_ccci_scratch_fs *sfs;
    int tid;
};

static void *mt_worker(void *arg)
{
    struct mt_worker_arg *w = arg;
    char dir_name[32], file_name[64], ren_name[64];
    u8 buf[128], dos[MTK_CCCI_FS_DOS_DIR_ENTRY_SIZE], wn[128];
    size_t wnb = 0;
    u32 wr = 0, rd = 0, sz = 0, files = 0, dirs = 0, handles = 0;
    size_t bytes = 0;
    s32 h = -1, fh = -1, pos = -1;
    int iter;

    snprintf(dir_name, sizeof(dir_name), "TDIR_%d", w->tid);
    mtk_ccci_scratch_mkdir(w->sfs, 'Z', dir_name);

    for (iter = 0; iter < 60; iter++) {
        snprintf(file_name, sizeof(file_name), "TDIR_%d/F_%d", w->tid, iter % 4);
        snprintf(ren_name, sizeof(ren_name), "TDIR_%d/R_%d", w->tid, iter % 4);

        if (mtk_ccci_scratch_open(w->sfs, 'Z', file_name, MTK_CCCI_FS_CREATE_ALWAYS, &h) == 0 &&
            h > (s32)MTK_CCCI_FS_HANDLE_SCRATCH_BASE) {
            memset(buf, (u8)(w->tid + iter), sizeof(buf));
            mtk_ccci_scratch_write(w->sfs, (u32)h, buf, sizeof(buf), &wr);
            mtk_ccci_scratch_get_size(w->sfs, (u32)h, &sz);
            mtk_ccci_scratch_seek(w->sfs, (u32)h, 0, MTK_CCCI_FS_SEEK_SET, &pos);
            mtk_ccci_scratch_read(w->sfs, (u32)h, buf, sizeof(buf), &rd);
            (void)mtk_ccci_scratch_handle_class(w->sfs, (u32)h);
            mtk_ccci_scratch_close(w->sfs, (u32)h);
        }
        snprintf(file_name, sizeof(file_name), "TDIR_%d/*", w->tid);
        if (mtk_ccci_scratch_find_first(w->sfs, 'Z', file_name, 0, 0, 64,
                                        dos, sizeof(dos), wn, sizeof(wn),
                                        &wnb, &fh) == 0 &&
            fh > (s32)MTK_CCCI_FS_HANDLE_SCRATCH_BASE) {
            mtk_ccci_scratch_find_next(w->sfs, (u32)fh, 64, dos, sizeof(dos),
                                       wn, sizeof(wn), &wnb);
            mtk_ccci_scratch_find_close(w->sfs, (u32)fh);
        }
        snprintf(file_name, sizeof(file_name), "TDIR_%d/F_%d", w->tid, iter % 4);
        mtk_ccci_scratch_rename(w->sfs, 'Z', file_name, 'Z', ren_name);
        mtk_ccci_scratch_unlink(w->sfs, 'Z', ren_name);
        mtk_ccci_scratch_fs_stats(w->sfs, &files, &dirs, &bytes, &handles);
        assert(bytes <= MTK_CCCI_SCRATCH_MAX_TOTAL_BYTES);
        assert(handles < MTK_CCCI_SCRATCH_MAX_HANDLES);
    }
    return NULL;
}

static void test_concurrent_requests(void)
{
    struct fi_alloc fa = { 0, 0, 0, PTHREAD_MUTEX_INITIALIZER };
    struct mtk_ccci_scratch_mem_ops ops = { fi_zalloc, fi_free, &fa };
    struct mtk_ccci_scratch_fs *sfs = mtk_ccci_scratch_fs_create(&ops);
    struct mtk_ccci_scratch_teardown_stats stats;
    pthread_t th[8];
    struct mt_worker_arg args[8];
    int i;

    assert(sfs != NULL);
    for (i = 0; i < 8; i++) {
        args[i].sfs = sfs;
        args[i].tid = i;
        assert(pthread_create(&th[i], NULL, mt_worker, &args[i]) == 0);
    }
    for (i = 0; i < 8; i++)
        assert(pthread_join(th[i], NULL) == 0);

    assert(mtk_ccci_scratch_fs_destroy(sfs, &stats) == 0);
    assert(stats.clean && stats.remaining_handles == 0U &&
           stats.remaining_nodes == 0U && stats.remaining_bytes == 0U &&
           stats.alloc_balance == 0);
    assert(fa.live == 0);
}

int main(void)
{
    test_create_oom_and_teardown_balance();
    test_limits_handles_and_error_unwinds();
    test_concurrent_requests();
    return 0;
}
"""
        with tempfile.TemporaryDirectory() as td_raw:
            td = Path(td_raw)
            inc_dir = td / "include"
            src_dir = td / "src"
            src_dir.mkdir(parents=True)
            _write_shims(inc_dir)
            shutil.copy2(HS_C, src_dir / "mtk-ccci-hs.c")
            shutil.copy2(HS_H, src_dir / "mtk-ccci-hs.h")
            test_c = src_dir / "test_scratch_fi.c"
            test_bin = td / "test_scratch_fi"
            test_c.write_text(fi_c)
            subprocess.run(
                [
                    cc, "-O2", "-g", "-Wall", "-Wextra", "-Werror",
                    "-pthread", "-fsanitize=address,undefined",
                    f"-I{inc_dir}", f"-I{src_dir}",
                    str(test_c), str(src_dir / "mtk-ccci-hs.c"),
                    "-o", str(test_bin),
                ],
                check=True,
            )
            subprocess.run([str(test_bin)], check=True)

    def test_fs_real_root_mode_classification(self) -> None:
        host_buf = ctypes.create_string_buffer(256)
        cls_lbl = ctypes.c_char_p()
        disk_root = ctypes.c_char_p()
        fs_err = ctypes.c_int(0)
        drv = ctypes.c_char(b"\x00")

        # Real-root mode maps Z:, X:, Y:, V: into confined /mnt/vendor/... subtrees; U: stays denied.
        for wpath, exp_drv, exp_lbl, exp_host in (
            ("Z:\\NVRAM\\MP0B_001\x00", b"Z", b"real:z", b"/mnt/vendor/nvdata/md/NVRAM/MP0B_001"),
            ("X:\\item\x00", b"X", b"real:x", b"/mnt/vendor/protect_f/md/item"),
            ("Y:\\item\x00", b"Y", b"real:y", b"/mnt/vendor/protect_s/md/item"),
            ("V:\\cmn.dat\x00", b"V", b"real:v", b"/mnt/vendor/nvdata/md_cmn/cmn.dat"),
            ("S:\\mdota\\x.bin\x00", b"S", b"real:s", b"/mnt/vendor/nvcfg/mdota/x.bin"),
        ):
            raw = wpath.encode("utf-16-le")
            c_w = (ctypes.c_uint8 * len(raw)).from_buffer_copy(raw)
            host_buf.value = b""
            cls_on = self.lib.mtk_ccci_fs_classify_wpath_root_mode(
                c_w, len(raw), FS_ROOT_REAL, False, ctypes.byref(drv),
                host_buf, 256, ctypes.byref(cls_lbl), ctypes.byref(fs_err),
            )
            self.assertEqual(
                (cls_on, fs_err.value, drv.value, cls_lbl.value, host_buf.value),
                (FS_PATH_REAL_RW, FS_NO_ERROR, exp_drv, exp_lbl, exp_host),
            )

        for denied_path, exp_cls, exp_err in (
            ("U:\\mdlpm.cfg\x00", FS_PATH_SENSITIVE, FS_ACCESS_DENIED),
            ("W:\\WIFI_NVRAM.bin\x00", FS_PATH_SENSITIVE, FS_ACCESS_DENIED),
            ("Z:\\..\\etc\\passwd\x00", FS_PATH_INVALID, FS_ACCESS_DENIED),
            ("Z:\\NVRAM\\.\\x\x00", FS_PATH_INVALID, FS_ACCESS_DENIED),
            ("T:\\config\\mcfg.xml\x00", FS_PATH_ALLOWED_RO, FS_NO_ERROR),
        ):
            raw = denied_path.encode("utf-16-le")
            c_w = (ctypes.c_uint8 * len(raw)).from_buffer_copy(raw)
            host_buf.value = b""
            cls = self.lib.mtk_ccci_fs_classify_wpath_root_mode(
                c_w, len(raw), FS_ROOT_REAL, False, ctypes.byref(drv),
                host_buf, 256, ctypes.byref(cls_lbl), ctypes.byref(fs_err),
            )
            self.assertEqual((denied_path, cls, fs_err.value), (denied_path, exp_cls, exp_err))

        # Root-only disk query and GETDISKINFO root resolution
        for disk_w, exp_cls, exp_drv, exp_root, exp_lbl in (
            ("Z:\\\x00", FS_PATH_REAL_RW, b"Z", b"/mnt/vendor/nvdata/md", b"real:z"),
            ("X:\x00", FS_PATH_REAL_RW, b"X", b"/mnt/vendor/protect_f/md", b"real:x"),
            ("Y:\\\x00", FS_PATH_REAL_RW, b"Y", b"/mnt/vendor/protect_s/md", b"real:y"),
            ("V:\\\x00", FS_PATH_REAL_RW, b"V", b"/mnt/vendor/nvdata/md_cmn", b"real:v"),
            ("U:\\\x00", FS_PATH_SENSITIVE, b"\x00", None, b"sensitive:mdlpm"),
            ("S:\\\x00", FS_PATH_REAL_RW, b"S", b"/mnt/vendor/nvcfg", b"real:s"),
            ("T:\\\x00", FS_PATH_ALLOWED_RO, b"\x00", b"/vendor/etc/mdota", b"allowed-ro:mdota"),
        ):
            raw = disk_w.encode("utf-16-le")
            c_w = (ctypes.c_uint8 * len(raw)).from_buffer_copy(raw)
            cls_d = self.lib.mtk_ccci_fs_classify_disk_name_root_mode(
                c_w, len(raw), FS_ROOT_REAL, ctypes.byref(drv),
                ctypes.byref(disk_root), ctypes.byref(cls_lbl), ctypes.byref(fs_err),
            )
            self.assertEqual(cls_d, exp_cls)
            self.assertEqual(cls_lbl.value, exp_lbl)
            if exp_cls == FS_PATH_REAL_RW:
                self.assertEqual((drv.value, disk_root.value, fs_err.value), (exp_drv, exp_root, FS_NO_ERROR))
        self.assertEqual(self.lib.mtk_ccci_real_drive_label(b"Z"), b"real:z")
        self.assertEqual(self.lib.mtk_ccci_real_drive_label(b"S"), b"real:s")
        self.assertIsNone(self.lib.mtk_ccci_real_drive_label(b"?"))

    def test_fs_rx_reassembly_and_tx_fragmentation(self) -> None:
        cc = shutil.which("clang") or shutil.which("gcc") or shutil.which("cc")
        self.assertIsNotNone(cc)
        c_src = r"""
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <linux/types.h>
#include "mtk-ccci-hs.h"

static void put_le32(void *dst, u32 val)
{
    u8 *p = dst;
    p[0] = (u8)(val & 0xffU);
    p[1] = (u8)((val >> 8) & 0xffU);
    p[2] = (u8)((val >> 16) & 0xffU);
    p[3] = (u8)((val >> 24) & 0xffU);
}

static u32 get_le32(const void *src)
{
    const u8 *p = src;
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

static void make_hdr(u8 *dst, u32 data0, u32 data1, u16 ch, u16 seq, bool ab, u32 res)
{
    put_le32(dst + 0x00, data0);
    put_le32(dst + 0x04, data1);
    put_le32(dst + 0x08, (u32)ch | ((u32)seq << 16) | (ab ? 0x80000000U : 0U));
    put_le32(dst + 0x0c, res);
}

int main(void)
{
    struct mtk_ccci_fs_rx_slots *slots = calloc(1, sizeof(*slots));
    u8 *big_req = calloc(1, MTK_CCCI_FS_MAX_FULL_BUF_SIZE);
    u8 *big_rep = calloc(1, MTK_CCCI_FS_MAX_FULL_BUF_SIZE);
    u8 *reasm_rep = calloc(1, MTK_CCCI_FS_MAX_FULL_BUF_SIZE);
    u8 *payload = calloc(1, 9000U);
    u8 frag[20U + MTK_CCCI_FS_MAX_PKT_SIZE];
    struct mtk_ccci_fs_req req;
    struct mtk_ccci_rpc_arg out_args[4];
    u8 cmpt_ret[8], fsz[4], act[4], wpath[16];
    const u8 *full_buf = NULL;
    size_t full_len = 0, rep_len = 0, frag_len = 0, reasm_off = 0, off = 0;
    u32 tx_off = 0, i, frag_cnt = 0;
    u16 tx_seq = 9U;
    int rc;

    assert(slots && big_req && big_rep && reasm_rep && payload);
    for (i = 0; i < 9000U; i++)
        payload[i] = (u8)((i * 37U + 11U) & 0xffU);

    /* Build an 8192-byte CMPT_WRITE full request in big_req (slot 2) */
    memset(wpath, 0, sizeof(wpath));
    wpath[0] = 'Z'; wpath[2] = ':'; wpath[4] = '\\'; wpath[6] = 'A';
    off = 24U;
    put_le32(big_req + off, 10U); off += 4U;
    memcpy(big_req + off, wpath, 10U); off += 12U;
    put_le32(big_req + off, MTK_CCCI_FS_CMPTW_PARA_SIZE); off += 4U;
    put_le32(big_req + off + 0x00U, MTK_CCCI_FS_CMPT_OPEN | MTK_CCCI_FS_CMPT_WRITE | MTK_CCCI_FS_CMPT_CLOSE);
    put_le32(big_req + off + 0x1cU, 8192U);
    put_le32(big_req + off + 0x20U, (u32)-1);
    off += MTK_CCCI_FS_CMPTW_PARA_SIZE;
    put_le32(big_req + off, 8192U); off += 4U;
    memcpy(big_req + off, payload, 8192U); off += 8192U;
    make_hdr(big_req, 0U, (u32)off, MTK_CCCI_CH_FS_RX, 7U, true, 2U);
    put_le32(big_req + 0x10, MTK_CCCI_FS_OP_CMPT_WRITE);
    put_le32(big_req + 0x14, 3U);

    /* Fragment big_req into 3456-byte chunks with SEND_AGAIN while interleaving slot 1 single pkt */
    {
        u32 rx_off = 0, data_len = (u32)(off - 20U);
        u8 single_pkt[40];

        while (rx_off < data_len) {
            u32 rem = data_len - rx_off;
            u32 chunk = rem > MTK_CCCI_FS_MAX_PKT_SIZE ? MTK_CCCI_FS_MAX_PKT_SIZE : rem;
            bool again = rem > MTK_CCCI_FS_MAX_PKT_SIZE;
            size_t flen = 20U + chunk;

            memcpy(frag, big_req, 20U);
            make_hdr(frag, again ? MTK_CCCI_FS_REQ_SEND_AGAIN : 0U, (u32)flen,
                     MTK_CCCI_CH_FS_RX, 7U, true, 2U);
            memcpy(frag + 20U, big_req + 20U + rx_off, chunk);
            rx_off += chunk;

            if (again && rx_off == chunk) {
                /* Interleave a single-packet request on slot 1 without disturbing slot 2 */
                make_hdr(single_pkt, 0U, 24U, MTK_CCCI_CH_FS_RX, 1U, true, 1U);
                put_le32(single_pkt + 0x10, MTK_CCCI_FS_OP_CLOSEALL);
                put_le32(single_pkt + 0x14, 0U);
                assert(mtk_ccci_fs_rx_feed(slots, single_pkt, 24U, &full_buf, &full_len) == 0);
                assert(full_len == 24U && mtk_ccci_fs_parse_req_full(full_buf, full_len, &req) == 0);
                assert(req.op_id == MTK_CCCI_FS_OP_CLOSEALL);
            }

            rc = mtk_ccci_fs_rx_feed(slots, frag, flen, &full_buf, &full_len);
            if (again)
                assert(rc == -EAGAIN);
            else
                assert(rc == 0);
        }
        assert(full_len == off);
        assert(mtk_ccci_fs_parse_req_full(full_buf, full_len, &req) == 0);
        assert(req.op_id == MTK_CCCI_FS_OP_CMPT_WRITE && req.argc == 3U);
        assert(req.args[2].len == 8192U && memcmp(req.args[2].data, payload, 8192U) == 0);
    }

    /* Fragmented TX reply (> 3456 B): build 9000-byte CMPT_READ reply and step fragments */
    put_le32(cmpt_ret, 0x1fU);
    put_le32(cmpt_ret + 4U, 0U);
    put_le32(fsz, 9000U);
    put_le32(act, 9000U);
    out_args[0].len = 8U; out_args[0].data = cmpt_ret;
    out_args[1].len = 4U; out_args[1].data = fsz;
    out_args[2].len = 4U; out_args[2].data = act;
    out_args[3].len = 9000U; out_args[3].data = payload;
    req.data0 = 0x1234U;
    req.op_id = MTK_CCCI_FS_OP_CMPT_READ;
    assert(mtk_ccci_fs_build_reply_full(&req, tx_seq, true, out_args, 4U,
                                        big_rep, MTK_CCCI_FS_MAX_FULL_BUF_SIZE, &rep_len) == 0);
    assert(rep_len == 9056U);

    do {
        u32 word2;

        rc = mtk_ccci_fs_next_tx_frag(big_rep, rep_len, &tx_off, &tx_seq,
                                      frag, sizeof(frag), &frag_len);
        assert(rc == 0 || rc == 1);
        assert(frag_len >= 20U && frag_len <= 20U + MTK_CCCI_FS_MAX_PKT_SIZE);
        assert(get_le32(frag + 0x04) == frag_len);
        word2 = get_le32(frag + 0x08);
        assert((word2 & MTK_CCCI_HDR_CH_MASK) == MTK_CCCI_CH_FS_TX);
        assert(((word2 & MTK_CCCI_HDR_SEQ_MASK) >> MTK_CCCI_HDR_SEQ_SHIFT) == (9U + frag_cnt));
        assert((word2 & MTK_CCCI_HDR_ASSERT_BIT) != 0U);
        assert(get_le32(frag + 0x0c) == 2U);
        assert(get_le32(frag + 0x10) == (MTK_CCCI_FS_API_RESP_ID | MTK_CCCI_FS_OP_CMPT_READ));
        if (rc == 1)
            assert(get_le32(frag) == (0x1234U | MTK_CCCI_FS_REQ_SEND_AGAIN));
        else
            assert(get_le32(frag) == 0x1234U);
        if (frag_cnt == 0U) {
            memcpy(reasm_rep, frag, frag_len);
            reasm_off = frag_len;
        } else {
            memcpy(reasm_rep + reasm_off, frag + 20U, frag_len - 20U);
            reasm_off += frag_len - 20U;
        }
        frag_cnt++;
    } while (rc == 1);
    assert(frag_cnt == 3U && reasm_off == rep_len && tx_seq == 12U);
    assert(memcmp(reasm_rep + 20U, big_rep + 20U, rep_len - 20U) == 0);

    /* Exact FS[37] 5092-byte reply at tx_seq=36: 2 fragments with seq=36, seq=37 */
    put_le32(fsz, 5036U);
    put_le32(act, 5036U);
    out_args[3].len = 5036U;
    req.data0 = 0U;
    assert(mtk_ccci_fs_build_reply_full(&req, 36U, true, out_args, 4U,
                                        big_rep, MTK_CCCI_FS_MAX_FULL_BUF_SIZE, &rep_len) == 0);
    assert(rep_len == 5092U);
    tx_off = 0U;
    tx_seq = 36U;
    assert(mtk_ccci_fs_next_tx_frag(big_rep, rep_len, &tx_off, &tx_seq,
                                    frag, sizeof(frag), &frag_len) == 1);
    assert(frag_len == 20U + MTK_CCCI_FS_MAX_PKT_SIZE && tx_seq == 37U);
    assert((get_le32(frag) & MTK_CCCI_FS_REQ_SEND_AGAIN) != 0U);
    assert(((get_le32(frag + 0x08) & MTK_CCCI_HDR_SEQ_MASK) >> MTK_CCCI_HDR_SEQ_SHIFT) == 36U);
    assert(mtk_ccci_fs_next_tx_frag(big_rep, rep_len, &tx_off, &tx_seq,
                                    frag, sizeof(frag), &frag_len) == 0);
    assert(frag_len == 20U + (5092U - 20U - MTK_CCCI_FS_MAX_PKT_SIZE) && tx_seq == 38U);
    assert((get_le32(frag) & MTK_CCCI_FS_REQ_SEND_AGAIN) == 0U);
    assert(((get_le32(frag + 0x08) & MTK_CCCI_HDR_SEQ_MASK) >> MTK_CCCI_HDR_SEQ_SHIFT) == 37U);

    /* 15-bit sequence wraparound (0x7ffe -> 0x7fff -> 0) preserving assert_bit=false */
    put_le32(fsz, 9000U);
    put_le32(act, 9000U);
    out_args[3].len = 9000U;
    assert(mtk_ccci_fs_build_reply_full(&req, 0x7ffeU, false, out_args, 4U,
                                        big_rep, MTK_CCCI_FS_MAX_FULL_BUF_SIZE, &rep_len) == 0);
    {
        static const u16 exp_wrap[3] = { 0x7ffeU, 0x7fffU, 0U };
        tx_off = 0U;
        tx_seq = 0x7ffeU;
        frag_cnt = 0U;
        do {
            u32 w2;

            rc = mtk_ccci_fs_next_tx_frag(big_rep, rep_len, &tx_off, &tx_seq,
                                          frag, sizeof(frag), &frag_len);
            assert(rc == 0 || rc == 1);
            w2 = get_le32(frag + 0x08);
            assert((w2 & MTK_CCCI_HDR_CH_MASK) == MTK_CCCI_CH_FS_TX);
            assert((w2 & MTK_CCCI_HDR_ASSERT_BIT) == 0U);
            assert(((w2 & MTK_CCCI_HDR_SEQ_MASK) >> MTK_CCCI_HDR_SEQ_SHIFT) == exp_wrap[frag_cnt]);
            frag_cnt++;
        } while (rc == 1);
        assert(frag_cnt == 3U && tx_seq == 1U);
    }

    /* Single-fragment boundary (20 + MAX_PKT_SIZE) vs 2-fragment boundary (+1) */
    {
        size_t exact_payload = MTK_CCCI_FS_MAX_PKT_SIZE - (0x38U - 20U);

        put_le32(fsz, (u32)exact_payload);
        put_le32(act, (u32)exact_payload);
        out_args[3].len = (u32)exact_payload;
        assert(mtk_ccci_fs_build_reply_full(&req, 0x7fffU, true, out_args, 4U,
                                            big_rep, MTK_CCCI_FS_MAX_FULL_BUF_SIZE, &rep_len) == 0);
        assert(rep_len == 20U + MTK_CCCI_FS_MAX_PKT_SIZE);
        tx_off = 0U;
        tx_seq = 0x7fffU;
        assert(mtk_ccci_fs_next_tx_frag(big_rep, rep_len, &tx_off, &tx_seq,
                                        frag, sizeof(frag), &frag_len) == 0);
        assert(frag_len == rep_len && tx_seq == 0U);
        assert((get_le32(frag) & MTK_CCCI_FS_REQ_SEND_AGAIN) == 0U);
        assert((get_le32(frag + 0x08) & MTK_CCCI_HDR_ASSERT_BIT) != 0U);
        assert(((get_le32(frag + 0x08) & MTK_CCCI_HDR_SEQ_MASK) >> MTK_CCCI_HDR_SEQ_SHIFT) == 0x7fffU);
    }

    /* Error/bounds checks on rx_feed & next_tx_frag (errors must not advance tx_seq) */
    make_hdr(frag, 0U, 24U, MTK_CCCI_CH_FS_TX, 0U, false, 0U);
    assert(mtk_ccci_fs_rx_feed(slots, frag, 24U, &full_buf, &full_len) == -EPROTO);
    make_hdr(frag, 0U, 24U, MTK_CCCI_CH_FS_RX, 0U, false, MTK_CCCI_FS_REQ_BUF_NUM);
    assert(mtk_ccci_fs_rx_feed(slots, frag, 24U, &full_buf, &full_len) == -EPROTO);
    tx_seq = 42U;
    assert(mtk_ccci_fs_next_tx_frag(big_rep, rep_len, &tx_off, &tx_seq, frag, sizeof(frag), &frag_len) == -EINVAL);
    assert(tx_seq == 42U);
    tx_off = 0U;
    assert(mtk_ccci_fs_next_tx_frag(big_rep, rep_len, &tx_off, NULL, frag, sizeof(frag), &frag_len) == -EINVAL);
    assert(mtk_ccci_fs_next_tx_frag(big_rep, rep_len, &tx_off, &tx_seq, frag, 16U, &frag_len) == -ENOSPC);
    assert(tx_seq == 42U);

    free(slots); free(big_req); free(big_rep); free(reasm_rep); free(payload);
    return 0;
}
"""
        with tempfile.TemporaryDirectory() as td_raw:
            td = Path(td_raw)
            inc_dir = td / "include"
            src_dir = td / "src"
            src_dir.mkdir(parents=True)
            _write_shims(inc_dir)
            shutil.copy2(HS_C, src_dir / "mtk-ccci-hs.c")
            shutil.copy2(HS_H, src_dir / "mtk-ccci-hs.h")
            test_c = src_dir / "test_fs_frag.c"
            test_bin = td / "test_fs_frag"
            test_c.write_text(c_src)
            subprocess.run(
                [
                    cc, "-O2", "-g", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=address,undefined",
                    f"-I{inc_dir}", f"-I{src_dir}",
                    str(test_c), str(src_dir / "mtk-ccci-hs.c"),
                    "-o", str(test_bin),
                ],
                check=True,
            )
            subprocess.run([str(test_bin)], check=True)

    def test_rpc_amms_drdi_ctrl_layout_and_bounds(self) -> None:
        cc = _find_compiler()
        if cc is None:
            self.skipTest("No host C compiler found")
        c_src = r"""
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <string.h>
#include "mtk-ccci-hs.h"

static void put_le32(u8 *p, u32 v)
{
    p[0] = (u8)(v & 0xffU);
    p[1] = (u8)((v >> 8) & 0xffU);
    p[2] = (u8)((v >> 16) & 0xffU);
    p[3] = (u8)((v >> 24) & 0xffU);
}

struct mock_drdi_ctx {
    u8 img[4096];
    u8 smem[MTK_CCCI_RPC_AMMS_DRDI_SMEM_SIZE];
    u32 calls;
    int force_err;
};

static int mock_copy_slice(void *priv, u32 src_off, u32 dst_off, u32 len)
{
    struct mock_drdi_ctx *ctx = priv;

    ctx->calls++;
    if (ctx->force_err)
        return ctx->force_err;
    if ((size_t)src_off + len > sizeof(ctx->img) ||
        (size_t)dst_off + len > sizeof(ctx->smem))
        return -EINVAL;
    memcpy(ctx->smem + dst_off, ctx->img + src_off, len);
    return 0;
}

int main(void)
{
    struct mock_drdi_ctx ctx;
    struct mtk_ccci_amms_drdi_state st;
    struct mtk_ccci_amms_drdi_copy_ops ops = {
        .priv = &ctx,
        .copy_slice = mock_copy_slice,
    };
    u8 req[MTK_CCCI_RPC_AMMS_DRDI_REQ_SIZE];
    u8 resp[MTK_CCCI_RPC_AMMS_DRDI_RESP_SIZE];
    s32 ret_val = 99;
    size_t i;

    memset(&ctx, 0, sizeof(ctx));
    for (i = 0; i < sizeof(ctx.img); i++)
        ctx.img[i] = (u8)((i * 7U + 3U) & 0xffU);
    memset(&st, 0, sizeof(st));
    st.copy_state = -1;

    /* 1. Invalid req/resp args or wrong length */
    assert(mtk_ccci_rpc_handle_amms_drdi(NULL, 188U, &st, &ops, resp, &ret_val) == -EINVAL);
    memset(req, 0, sizeof(req));
    assert(mtk_ccci_rpc_handle_amms_drdi(req, 187U, &st, &ops, resp, &ret_val) == 0);
    assert(ret_val == -1);
    for (i = 0; i < sizeof(resp); i++)
        assert(resp[i] == 0U);

    /* 2. Not ready -> status=0xff, ver=3, info_stat=0xff, ret=-1 */
    req[0] = MTK_CCCI_RPC_AMMS_DRDI_CMD_INIT;
    req[1] = 7U;
    req[4] = MTK_CCCI_RPC_AMMS_DRDI_INIT_VER;
    req[5] = 1U;
    assert(mtk_ccci_rpc_handle_amms_drdi(req, sizeof(req), &st, &ops, resp, &ret_val) == 0);
    assert(ret_val == -1 && resp[0] == 0xffU && resp[4] == 3U && resp[6] == 0xffU);

    st.ready = true;
    st.drdi_img_size = sizeof(ctx.img);
    st.smem_size = sizeof(ctx.smem);

    /* 3. Bad version / >15 sets / out-of-range set */
    req[4] = 2U;
    assert(mtk_ccci_rpc_handle_amms_drdi(req, sizeof(req), &st, &ops, resp, &ret_val) == 0);
    assert(ret_val == -1 && resp[0] == 0xffU && resp[1] == 7U && resp[4] == 3U && resp[6] == 0xffU);

    req[4] = 3U;
    req[5] = 16U;
    assert(mtk_ccci_rpc_handle_amms_drdi(req, sizeof(req), &st, &ops, resp, &ret_val) == 0);
    assert(ret_val == -1 && resp[0] == 0xffU && resp[6] == 0xffU);

    req[5] = 1U;
    put_le32(req + 8U, 4000U);
    put_le32(req + 12U, 200U);
    assert(mtk_ccci_rpc_handle_amms_drdi(req, sizeof(req), &st, &ops, resp, &ret_val) == 0);
    assert(ret_val == -1 && resp[0] == 0xfeU && resp[6] == 0xffU);

    /* 4. Valid CMD_INIT before any copy -> copy_stat=0x00 */
    req[5] = 2U;
    put_le32(req + 8U, 0x100U);
    put_le32(req + 12U, 0x200U);
    put_le32(req + 16U, 0x400U);
    put_le32(req + 20U, 0x100U);
    assert(mtk_ccci_rpc_handle_amms_drdi(req, sizeof(req), &st, &ops, resp, &ret_val) == 0);
    assert(ret_val == 0 && resp[0] == 0U && resp[1] == 7U &&
           resp[4] == 3U && resp[5] == 0U && resp[6] == 0U);
    assert(st.total_sets == 2U);

    /* 5. Valid CMD_COPY (2 sets, len=0x200 and len=0x80, is_last=1) */
    memset(req, 0, sizeof(req));
    req[0] = MTK_CCCI_RPC_AMMS_DRDI_CMD_COPY;
    req[1] = 8U;
    req[4] = MTK_CCCI_RPC_AMMS_DRDI_COPY_LAST;
    put_le32(req + 8U, 0x100U);
    put_le32(req + 12U, 0x40U);
    put_le32(req + 16U, 0x200U);
    put_le32(req + 20U, 0x400U);
    put_le32(req + 24U, 0x300U);
    put_le32(req + 28U, 0x80U);
    assert(mtk_ccci_rpc_handle_amms_drdi(req, sizeof(req), &st, &ops, resp, &ret_val) == 0);
    assert(ret_val == 0 && resp[0] == 0U && resp[1] == 8U && resp[4] == 0U);
    assert(ctx.calls == 2U);
    assert(memcmp(ctx.smem + 0x40U, ctx.img + 0x100U, 0x200U) == 0);
    assert(memcmp(ctx.smem + 0x300U, ctx.img + 0x400U, 0x80U) == 0);

    /* 6. Repeat CMD_COPY is skipped (already copied), CMD_INIT reports copy_stat=0xff */
    assert(mtk_ccci_rpc_handle_amms_drdi(req, sizeof(req), &st, &ops, resp, &ret_val) == 0);
    assert(ret_val == 0 && resp[0] == 0U && ctx.calls == 2U);

    memset(req, 0, sizeof(req));
    req[0] = MTK_CCCI_RPC_AMMS_DRDI_CMD_INIT;
    req[1] = 9U;
    req[4] = MTK_CCCI_RPC_AMMS_DRDI_INIT_VER;
    req[5] = 1U;
    assert(mtk_ccci_rpc_handle_amms_drdi(req, sizeof(req), &st, &ops, resp, &ret_val) == 0);
    assert(ret_val == 0 && resp[5] == 0xffU);

    /* 7. Unknown cmd + OOB copy reset */
    st.copy_state = -1;
    memset(req, 0, sizeof(req));
    req[0] = 9U;
    req[1] = 10U;
    assert(mtk_ccci_rpc_handle_amms_drdi(req, sizeof(req), &st, &ops, resp, &ret_val) == 0);
    assert(ret_val == -1 && resp[0] == 0xffU && resp[1] == 10U);

    memset(req, 0, sizeof(req));
    req[0] = MTK_CCCI_RPC_AMMS_DRDI_CMD_COPY;
    req[1] = 11U;
    req[4] = 1U;
    put_le32(req + 8U, 0xF00U);
    put_le32(req + 12U, 0U);
    put_le32(req + 16U, 0x200U);
    assert(mtk_ccci_rpc_handle_amms_drdi(req, sizeof(req), &st, &ops, resp, &ret_val) == 0);
    assert(ret_val == -1 && resp[0] == 0xffU && ctx.calls == 2U);

    return 0;
}
"""
        with tempfile.TemporaryDirectory() as td_raw:
            td = Path(td_raw)
            inc_dir = td / "include"
            src_dir = td / "src"
            src_dir.mkdir(parents=True)
            _write_shims(inc_dir)
            shutil.copy2(HS_C, src_dir / "mtk-ccci-hs.c")
            shutil.copy2(HS_H, src_dir / "mtk-ccci-hs.h")
            test_c = src_dir / "test_amms_drdi.c"
            test_bin = td / "test_amms_drdi"
            test_c.write_text(c_src)
            subprocess.run(
                [
                    cc, "-O2", "-g", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=address,undefined",
                    f"-I{inc_dir}", f"-I{src_dir}",
                    str(test_c), str(src_dir / "mtk-ccci-hs.c"),
                    "-o", str(test_bin),
                ],
                check=True,
            )
            subprocess.run([str(test_bin)], check=True)

    def test_q5_port_cfgs_and_pkt_helpers(self):
        cc = _find_compiler()
        self.assertIsNotNone(cc)
        c_src = r"""
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <linux/errno.h>
#include "mtk-ccci-hs.h"

static void put_le16_raw(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xffU);
    p[1] = (uint8_t)(v >> 8);
}

static void put_le32_raw(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffU);
    p[1] = (uint8_t)((v >> 8) & 0xffU);
    p[2] = (uint8_t)((v >> 16) & 0xffU);
    p[3] = (uint8_t)(v >> 24);
}

int main(void)
{
    size_t cnt = 0U, pkt_len = 0U, payload_len = 0U;
    const struct mtk_ccci_q5_port_cfg *cfgs;
    const struct mtk_ccci_q5_port_cfg *c;
    uint8_t pkt[MTK_CCCI_Q5_MAX_PKT_SIZE];
    uint8_t rx_pkt[MTK_CCCI_HDR_SIZE + 43U];
    const uint8_t *out_payload = NULL;
    uint16_t ch = 0U, seq = 0U;
    bool assert_bit = true;
    uint8_t *smem;
    u32 q5_off = 0U, q5_rx = 0U, q5_tx = 0U, q5_span;
    uint8_t rx_out[128];
    size_t out_len = 0U;

    /* 1. Port table order and queue bindings match stock gen97 */
    cfgs = mtk_ccci_q5_port_cfgs(&cnt);
    assert(cfgs != NULL && cnt == MTK_CCCI_Q5_PORT_COUNT && cnt == 2U);
    assert(cfgs[0].id == MTK_CCCI_Q5_PORT_AT);
    assert(strcmp(cfgs[0].stock_name, "ttyC0") == 0);
    assert(cfgs[0].q_idx == MTK_CCCI_Q5_IDX);
    assert(cfgs[0].rx_ch == 10U && cfgs[0].tx_ch == 12U);
    assert(cfgs[0].allow_rx_when_closed == true);

    assert(cfgs[1].id == MTK_CCCI_Q5_PORT_MIPC0);
    assert(strcmp(cfgs[1].stock_name, "ttyCMIPC0") == 0);
    assert(cfgs[1].q_idx == MTK_CCCI_Q5_IDX);
    assert(cfgs[1].rx_ch == 214U && cfgs[1].tx_ch == 215U);
    assert(cfgs[1].allow_rx_when_closed == false);

    c = mtk_ccci_q5_port_by_rx_ch(10U);
    assert(c == &cfgs[0]);
    c = mtk_ccci_q5_port_by_rx_ch(214U);
    assert(c == &cfgs[1]);
    assert(mtk_ccci_q5_port_by_rx_ch(999U) == NULL);

    /* 2. Build TX packet and parse back */
    assert(mtk_ccci_build_port_tx_pkt(12U, 7U, false, "AT\r", 3U,
                                      pkt, sizeof(pkt), &pkt_len) == 0);
    assert(pkt_len == MTK_CCCI_HDR_SIZE + 3U);
    assert(mtk_ccci_parse_port_rx_pkt(pkt, pkt_len, &ch, &seq, &assert_bit,
                                      &out_payload, &payload_len) == 0);
    assert(ch == 12U && seq == 7U && !assert_bit);
    assert(payload_len == 3U && memcmp(out_payload, "AT\r", 3U) == 0);

    /* Negative bounds checks */
    assert(mtk_ccci_build_port_tx_pkt(12U, 0U, false, "AT", 0U,
                                      pkt, sizeof(pkt), &pkt_len) == -EINVAL);
    assert(mtk_ccci_build_port_tx_pkt(12U, 0U, false, "AT", 2U,
                                      pkt, 17U, &pkt_len) == -ENOSPC);
    assert(mtk_ccci_parse_port_rx_pkt(pkt, 15U, &ch, &seq, &assert_bit,
                                      &out_payload, &payload_len) == -EPROTO);

    /* 3. Gen97 Q5 ringbuf enqueue RX (59 B on ch=10 like stock) & dequeue */
    smem = calloc(1U, MTK_CCIF_GEN97_SMEM_TOTAL_SIZE);
    assert(smem != NULL);
    {
        u32 total_bytes = 0U;

        assert(mtk_ccci_ccism_ringbuf_init_gen97(smem,
                                                 MTK_CCIF_GEN97_SMEM_TOTAL_SIZE,
                                                 false, &total_bytes) == 0);
        assert(total_bytes > 0U);
    }
    assert(mtk_ccci_ccism_queue_geom_gen97(MTK_CCCI_Q5_IDX, false,
                                           &q5_off, &q5_rx, &q5_tx) == 0);
    assert(q5_off == 0x860c8U && q5_rx == 0x5000U && q5_tx == 0x5000U);
    q5_span = MTK_CCCI_RINGBUF_CTL_LEN + q5_rx + q5_tx;

    memset(rx_pkt, 0, sizeof(rx_pkt));
    put_le32_raw(rx_pkt + 0, 0U);
    put_le32_raw(rx_pkt + 4, sizeof(rx_pkt));
    put_le16_raw(rx_pkt + 8, 10U);
    put_le16_raw(rx_pkt + 10, 0U);
    put_le32_raw(rx_pkt + 12, 0U);
    memcpy(rx_pkt + MTK_CCCI_HDR_SIZE, "\r\n+EIND: 128\r\n", 14U);

    /* Simulate MD writing rx_pkt into AP RX ring with ringbuf framing */
    {
        uint32_t padded = ((uint32_t)sizeof(rx_pkt) + 16U + 7U) & ~7U;
        uint8_t *ring_rx = smem + q5_off + 0x20U;

        put_le32_raw(ring_rx + 0U, MTK_CCCI_RB_PKT_HDR_MAGIC);
        put_le32_raw(ring_rx + 4U, (uint32_t)sizeof(rx_pkt));
        memcpy(ring_rx + 8U, rx_pkt, sizeof(rx_pkt));
        put_le32_raw(ring_rx + padded - 8U, MTK_CCCI_RB_PKT_FTR_MAGIC);
        put_le32_raw(ring_rx + padded - 4U, MTK_CCCI_RB_PKT_FTR_MAGIC);
        put_le32_raw(smem + q5_off + 0x0cU, padded); /* rx.write */
    }

    assert(mtk_ccci_ringbuf_dequeue_rx(smem + q5_off, q5_span,
                                       rx_out, sizeof(rx_out), &out_len) == 0);
    assert(out_len == 59U);
    assert(mtk_ccci_parse_port_rx_pkt(rx_out, out_len, &ch, &seq, &assert_bit,
                                      &out_payload, &payload_len) == 0);
    assert(ch == 10U && payload_len == 43U);

    free(smem);
    return 0;
}
"""
        with tempfile.TemporaryDirectory() as td_raw:
            td = Path(td_raw)
            inc_dir = td / "include"
            src_dir = td / "src"
            src_dir.mkdir(parents=True)
            _write_shims(inc_dir)
            shutil.copy2(HS_C, src_dir / "mtk-ccci-hs.c")
            shutil.copy2(HS_H, src_dir / "mtk-ccci-hs.h")
            test_c = src_dir / "test_q5_ports.c"
            test_bin = td / "test_q5_ports"
            test_c.write_text(c_src)
            subprocess.run(
                [
                    cc, "-O2", "-g", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=address,undefined",
                    f"-I{inc_dir}", f"-I{src_dir}",
                    str(test_c), str(src_dir / "mtk-ccci-hs.c"),
                    "-o", str(test_bin),
                ],
                check=True,
            )
            subprocess.run([str(test_bin)], check=True)


if __name__ == "__main__":
    unittest.main()
