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
typedef uint32_t __le32;
#ifndef __packed
#define __packed __attribute__((__packed__))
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
            (0x40020000, 0x000B4400),
        )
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


if __name__ == "__main__":
    unittest.main()
