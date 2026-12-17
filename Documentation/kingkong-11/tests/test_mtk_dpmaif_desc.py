#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Host unit tests for pure MT6855 Gen97 DPMAIF v3 descriptor helpers (#97).

Compiles drivers/soc/mediatek/mtk-dpmaif-desc.c directly with
-Wall -Wextra -Werror against minimal <linux/*.h> shims in a temporary
directory and exercises synthetic fixtures only (zero hardware access,
zero stock binary blobs).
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
DESC_C = REPO_ROOT / "drivers/soc/mediatek/mtk-dpmaif-desc.c"
DESC_H = REPO_ROOT / "drivers/soc/mediatek/mtk-dpmaif-desc.h"
KCONFIG = REPO_ROOT / "drivers/soc/mediatek/Kconfig"
MAKEFILE = REPO_ROOT / "drivers/soc/mediatek/Makefile"
DEFCONFIG = REPO_ROOT / "arch/arm64/configs/omnipha_mt6855_defconfig"

DL_BAT_SIZE = 8
DL_PIT_SIZE = 16
UL_DRB_SIZE = 8
LHIF_HDR_SIZE = 4

PIT_PT_PD = 0
PIT_PT_MSG = 1
DRB_DTYP_PD = 0
DRB_DTYP_MSG = 1
BUF_NORMAL = 0
BUF_FRAG = 1

HW_BAT_PKTBUF_FRG = 128 * 13
HW_FRG_PKTBUF = 128 * 15
HW_MTU_SIZE = 3 * 1024 + 8


class BatDesc(ctypes.Structure):
    _fields_ = [
        ("dma_addr", ctypes.c_uint64),
        ("reserved", ctypes.c_uint32),
    ]


class PitPd(ctypes.Structure):
    _fields_ = [
        ("c_bit", ctypes.c_uint8),
        ("buffer_type", ctypes.c_uint8),
        ("buffer_id", ctypes.c_uint16),
        ("data_len", ctypes.c_uint16),
        ("data_addr", ctypes.c_uint64),
        ("data_addr_hi_rsv", ctypes.c_uint32),
        ("pit_seq", ctypes.c_uint8),
        ("reserved2", ctypes.c_uint8),
        ("ig", ctypes.c_uint8),
        ("bi_f", ctypes.c_uint8),
        ("header_offset", ctypes.c_uint8),
        ("ulq_done", ctypes.c_uint8),
        ("dlq_done", ctypes.c_uint8),
    ]


class PitMsg(ctypes.Structure):
    _fields_ = [
        ("c_bit", ctypes.c_uint8),
        ("check_sum", ctypes.c_uint8),
        ("error_bit", ctypes.c_uint8),
        ("src_qid", ctypes.c_uint8),
        ("hpc_idx", ctypes.c_uint8),
        ("reserved", ctypes.c_uint8),
        ("channel_id", ctypes.c_uint8),
        ("network_type", ctypes.c_uint8),
        ("reserved2", ctypes.c_uint8),
        ("dp", ctypes.c_uint8),
        ("count_l", ctypes.c_uint16),
        ("flow", ctypes.c_uint8),
        ("reserved3", ctypes.c_uint8),
        ("cmd", ctypes.c_uint8),
        ("hp_idx", ctypes.c_uint8),
        ("reserved4", ctypes.c_uint8),
        ("vbid", ctypes.c_uint16),
        ("pro", ctypes.c_uint8),
        ("reserved5", ctypes.c_uint8),
        ("hash", ctypes.c_uint8),
        ("pit_seq", ctypes.c_uint8),
        ("h_bid", ctypes.c_uint8),
        ("reserved6", ctypes.c_uint8),
        ("ig", ctypes.c_uint8),
        ("reserved7", ctypes.c_uint8),
        ("mr", ctypes.c_uint8),
        ("reserved8", ctypes.c_uint8),
        ("ip", ctypes.c_uint8),
        ("ulq_done", ctypes.c_uint8),
        ("dlq_done", ctypes.c_uint8),
    ]


class PitPayload(ctypes.Union):
    _fields_ = [
        ("pd", PitPd),
        ("msg", PitMsg),
    ]


class PitDesc(ctypes.Structure):
    _anonymous_ = ("u",)
    _fields_ = [
        ("packet_type", ctypes.c_uint8),
        ("u", PitPayload),
    ]


class DrbPd(ctypes.Structure):
    _fields_ = [
        ("c_bit", ctypes.c_uint8),
        ("reserved", ctypes.c_uint8),
        ("data_len", ctypes.c_uint16),
        ("data_addr", ctypes.c_uint64),
    ]


class DrbMsg(ctypes.Structure):
    _fields_ = [
        ("c_bit", ctypes.c_uint8),
        ("reserved", ctypes.c_uint16),
        ("packet_len", ctypes.c_uint16),
        ("count_l", ctypes.c_uint16),
        ("channel_id", ctypes.c_uint8),
        ("network_type", ctypes.c_uint8),
        ("r", ctypes.c_uint8),
        ("ipv4", ctypes.c_uint8),
        ("l4", ctypes.c_uint8),
        ("rsv", ctypes.c_uint8),
    ]


class DrbPayload(ctypes.Union):
    _fields_ = [
        ("pd", DrbPd),
        ("msg", DrbMsg),
    ]


class DrbDesc(ctypes.Structure):
    _anonymous_ = ("u",)
    _fields_ = [
        ("dtyp", ctypes.c_uint8),
        ("u", DrbPayload),
    ]


class LhifHdr(ctypes.Structure):
    _fields_ = [
        ("pdcp_count", ctypes.c_uint16),
        ("flow", ctypes.c_uint8),
        ("f", ctypes.c_uint8),
        ("reserved", ctypes.c_uint8),
        ("netif", ctypes.c_uint8),
        ("nw_type", ctypes.c_uint8),
    ]


class DpmaifRing(ctypes.Structure):
    _fields_ = [
        ("size", ctypes.c_uint32),
        ("wr_idx", ctypes.c_uint32),
        ("rd_idx", ctypes.c_uint32),
        ("rel_idx", ctypes.c_uint32),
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
#ifndef U32_MAX
#define U32_MAX ((u32)~0U)
#endif
#endif
"""
    )
    (linux_dir / "errno.h").write_text(
        """#ifndef _SHIM_LINUX_ERRNO_H
#define _SHIM_LINUX_ERRNO_H
#define EAGAIN 11
#define EINVAL 22
#define ENOSPC 28
#define ERANGE 34
#define EPROTO 71
#define EMSGSIZE 90
#define EPROTONOSUPPORT 93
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


def _compile_desc_library(tmpdir: Path) -> ctypes.CDLL:
    cc = _find_compiler()
    if cc is None:
        raise RuntimeError("No host C compiler (clang or gcc) found")

    inc_dir = tmpdir / "include"
    _write_shims(inc_dir)

    src_dir = tmpdir / "src"
    src_dir.mkdir()
    shutil.copy2(DESC_C, src_dir / "mtk-dpmaif-desc.c")
    shutil.copy2(DESC_H, src_dir / "mtk-dpmaif-desc.h")

    so_path = tmpdir / "libmtk_dpmaif_desc.so"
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
            str(src_dir / "mtk-dpmaif-desc.c"),
            "-o",
            str(so_path),
        ],
        check=True,
        capture_output=True,
        text=True,
    )

    lib = ctypes.CDLL(str(so_path))

    lib.mtk_dpmaif_pack_bat.argtypes = [
        ctypes.POINTER(BatDesc),
        ctypes.c_void_p,
        ctypes.c_size_t,
    ]
    lib.mtk_dpmaif_pack_bat.restype = ctypes.c_int

    lib.mtk_dpmaif_parse_bat.argtypes = [
        ctypes.c_void_p,
        ctypes.c_size_t,
        ctypes.POINTER(BatDesc),
    ]
    lib.mtk_dpmaif_parse_bat.restype = ctypes.c_int

    lib.mtk_dpmaif_pack_pit.argtypes = [
        ctypes.POINTER(PitDesc),
        ctypes.c_void_p,
        ctypes.c_size_t,
    ]
    lib.mtk_dpmaif_pack_pit.restype = ctypes.c_int

    lib.mtk_dpmaif_parse_pit.argtypes = [
        ctypes.c_void_p,
        ctypes.c_size_t,
        ctypes.POINTER(PitDesc),
    ]
    lib.mtk_dpmaif_parse_pit.restype = ctypes.c_int

    lib.mtk_dpmaif_pack_drb.argtypes = [
        ctypes.POINTER(DrbDesc),
        ctypes.c_void_p,
        ctypes.c_size_t,
    ]
    lib.mtk_dpmaif_pack_drb.restype = ctypes.c_int

    lib.mtk_dpmaif_parse_drb.argtypes = [
        ctypes.c_void_p,
        ctypes.c_size_t,
        ctypes.POINTER(DrbDesc),
    ]
    lib.mtk_dpmaif_parse_drb.restype = ctypes.c_int

    lib.mtk_dpmaif_drb_entries_to_words.argtypes = [
        ctypes.c_uint32,
        ctypes.POINTER(ctypes.c_uint32),
    ]
    lib.mtk_dpmaif_drb_entries_to_words.restype = ctypes.c_int

    lib.mtk_dpmaif_drb_words_to_entries.argtypes = [
        ctypes.c_uint32,
        ctypes.POINTER(ctypes.c_uint32),
    ]
    lib.mtk_dpmaif_drb_words_to_entries.restype = ctypes.c_int

    lib.mtk_dpmaif_pack_lhif_hdr.argtypes = [
        ctypes.POINTER(LhifHdr),
        ctypes.c_void_p,
        ctypes.c_size_t,
    ]
    lib.mtk_dpmaif_pack_lhif_hdr.restype = ctypes.c_int

    lib.mtk_dpmaif_parse_lhif_hdr.argtypes = [
        ctypes.c_void_p,
        ctypes.c_size_t,
        ctypes.POINTER(LhifHdr),
    ]
    lib.mtk_dpmaif_parse_lhif_hdr.restype = ctypes.c_int

    lib.mtk_dpmaif_ccmni_to_ch.argtypes = [
        ctypes.c_uint8,
        ctypes.POINTER(ctypes.c_uint16),
        ctypes.POINTER(ctypes.c_uint16),
        ctypes.POINTER(ctypes.c_uint16),
    ]
    lib.mtk_dpmaif_ccmni_to_ch.restype = ctypes.c_int

    lib.mtk_dpmaif_ring_init.argtypes = [
        ctypes.POINTER(DpmaifRing),
        ctypes.c_uint32,
    ]
    lib.mtk_dpmaif_ring_init.restype = ctypes.c_int

    lib.mtk_dpmaif_ring_next_idx.argtypes = [
        ctypes.c_uint32,
        ctypes.c_uint32,
        ctypes.c_uint32,
        ctypes.POINTER(ctypes.c_uint32),
    ]
    lib.mtk_dpmaif_ring_next_idx.restype = ctypes.c_int

    lib.mtk_dpmaif_ring_readable.argtypes = [
        ctypes.c_uint32,
        ctypes.c_uint32,
        ctypes.c_uint32,
        ctypes.POINTER(ctypes.c_uint32),
    ]
    lib.mtk_dpmaif_ring_readable.restype = ctypes.c_int

    lib.mtk_dpmaif_ring_writeable.argtypes = [
        ctypes.c_uint32,
        ctypes.c_uint32,
        ctypes.c_uint32,
        ctypes.POINTER(ctypes.c_uint32),
    ]
    lib.mtk_dpmaif_ring_writeable.restype = ctypes.c_int

    lib.mtk_dpmaif_ring_releasable.argtypes = [
        ctypes.c_uint32,
        ctypes.c_uint32,
        ctypes.c_uint32,
        ctypes.POINTER(ctypes.c_uint32),
    ]
    lib.mtk_dpmaif_ring_releasable.restype = ctypes.c_int

    lib.mtk_dpmaif_ring_is_empty.argtypes = [ctypes.POINTER(DpmaifRing)]
    lib.mtk_dpmaif_ring_is_empty.restype = ctypes.c_bool

    lib.mtk_dpmaif_ring_is_full.argtypes = [ctypes.POINTER(DpmaifRing)]
    lib.mtk_dpmaif_ring_is_full.restype = ctypes.c_bool

    lib.mtk_dpmaif_ring_produce.argtypes = [
        ctypes.POINTER(DpmaifRing),
        ctypes.c_uint32,
    ]
    lib.mtk_dpmaif_ring_produce.restype = ctypes.c_int

    lib.mtk_dpmaif_ring_consume.argtypes = [
        ctypes.POINTER(DpmaifRing),
        ctypes.c_uint32,
    ]
    lib.mtk_dpmaif_ring_consume.restype = ctypes.c_int

    lib.mtk_dpmaif_ring_release.argtypes = [
        ctypes.POINTER(DpmaifRing),
        ctypes.c_uint32,
    ]
    lib.mtk_dpmaif_ring_release.restype = ctypes.c_int

    lib.mtk_dpmaif_validate_tx_pkt.argtypes = [
        ctypes.c_uint32,
        ctypes.POINTER(ctypes.c_uint16),
        ctypes.c_size_t,
        ctypes.c_uint32,
        ctypes.c_uint8,
        ctypes.c_bool,
        ctypes.POINTER(ctypes.c_bool),
        ctypes.POINTER(ctypes.c_bool),
    ]
    lib.mtk_dpmaif_validate_tx_pkt.restype = ctypes.c_int

    lib.mtk_dpmaif_validate_rx_csum.argtypes = [
        ctypes.c_uint8,
        ctypes.c_uint8,
        ctypes.POINTER(ctypes.c_bool),
    ]
    lib.mtk_dpmaif_validate_rx_csum.restype = ctypes.c_int

    lib.mtk_dpmaif_validate_rx_pkt.argtypes = [
        ctypes.POINTER(PitMsg),
        ctypes.POINTER(PitPd),
        ctypes.c_size_t,
        ctypes.c_uint32,
        ctypes.c_uint32,
        ctypes.c_uint32,
        ctypes.POINTER(ctypes.c_uint32),
    ]
    lib.mtk_dpmaif_validate_rx_pkt.restype = ctypes.c_int

    return lib


class TestMtkDpmaifDesc(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls._tmp = tempfile.TemporaryDirectory(prefix="mtk_dpmaif_desc_test_")
        cls.lib = _compile_desc_library(Path(cls._tmp.name))

    @classmethod
    def tearDownClass(cls) -> None:
        cls._tmp.cleanup()

    def test_bat_pack_parse_and_malformed(self) -> None:
        buf = (ctypes.c_uint8 * DL_BAT_SIZE)()
        bat = BatDesc(dma_addr=0xAB12345678, reserved=0x123456)
        self.assertEqual(self.lib.mtk_dpmaif_pack_bat(ctypes.byref(bat), buf, DL_BAT_SIZE), 0)

        w0, w1 = struct.unpack("<II", bytes(buf))
        self.assertEqual(w0, 0x12345678)
        self.assertEqual(w1, (0xAB & 0xFF) | (0x123456 << 8))

        parsed = BatDesc()
        self.assertEqual(self.lib.mtk_dpmaif_parse_bat(buf, DL_BAT_SIZE, ctypes.byref(parsed)), 0)
        self.assertEqual(parsed.dma_addr, 0xAB12345678)
        self.assertEqual(parsed.reserved, 0x123456)

        bad_addr = BatDesc(dma_addr=1 << 40, reserved=0)
        self.assertEqual(
            self.lib.mtk_dpmaif_pack_bat(ctypes.byref(bad_addr), buf, DL_BAT_SIZE),
            -errno.ERANGE,
        )
        bad_rsv = BatDesc(dma_addr=0x1000, reserved=0x1000000)
        self.assertEqual(
            self.lib.mtk_dpmaif_pack_bat(ctypes.byref(bad_rsv), buf, DL_BAT_SIZE),
            -errno.EINVAL,
        )
        self.assertEqual(
            self.lib.mtk_dpmaif_pack_bat(ctypes.byref(bat), buf, DL_BAT_SIZE - 1),
            -errno.EINVAL,
        )
        self.assertEqual(
            self.lib.mtk_dpmaif_parse_bat(buf, DL_BAT_SIZE - 1, ctypes.byref(parsed)),
            -errno.EINVAL,
        )

    def test_pit_pd_pack_parse_including_hbid_and_malformed(self) -> None:
        buf = (ctypes.c_uint8 * DL_PIT_SIZE)()
        pit = PitDesc()
        pit.packet_type = PIT_PT_PD
        pit.pd.c_bit = 1
        pit.pd.buffer_type = BUF_FRAG
        pit.pd.buffer_id = (5 << 13) | 0x12AB  # 16-bit BID split across bid[12:0] + h_bid[2:0]
        pit.pd.data_len = 1480
        pit.pd.data_addr = 0x9C87654321
        pit.pd.data_addr_hi_rsv = 0x0000A5
        pit.pd.pit_seq = 250
        pit.pd.reserved2 = 0x15
        pit.pd.ig = 1
        pit.pd.bi_f = 2
        pit.pd.header_offset = 17
        pit.pd.ulq_done = 0x2B
        pit.pd.dlq_done = 3

        self.assertEqual(self.lib.mtk_dpmaif_pack_pit(ctypes.byref(pit), buf, DL_PIT_SIZE), 0)
        w0, w1, w2, w3 = struct.unpack("<IIII", bytes(buf))
        self.assertEqual(w0 & 0x1, 0)
        self.assertEqual((w0 >> 1) & 0x1, 1)
        self.assertEqual((w0 >> 2) & 0x1, 1)
        self.assertEqual((w0 >> 3) & 0x1FFF, 0x12AB)
        self.assertEqual((w0 >> 16) & 0xFFFF, 1480)
        self.assertEqual(w1, 0x87654321)
        self.assertEqual(w2, 0x9C | (0xA5 << 8))
        self.assertEqual(w3 & 0xFF, 250)
        self.assertEqual((w3 >> 8) & 0x7, 5)
        self.assertEqual((w3 >> 11) & 0x1F, 0x15)
        self.assertEqual((w3 >> 16) & 0x1, 1)
        self.assertEqual((w3 >> 17) & 0x3, 2)
        self.assertEqual((w3 >> 19) & 0x1F, 17)
        self.assertEqual((w3 >> 24) & 0x3F, 0x2B)
        self.assertEqual((w3 >> 30) & 0x3, 3)

        out = PitDesc()
        self.assertEqual(self.lib.mtk_dpmaif_parse_pit(buf, DL_PIT_SIZE, ctypes.byref(out)), 0)
        self.assertEqual(out.packet_type, PIT_PT_PD)
        self.assertEqual(out.pd.c_bit, 1)
        self.assertEqual(out.pd.buffer_type, BUF_FRAG)
        self.assertEqual(out.pd.buffer_id, (5 << 13) | 0x12AB)
        self.assertEqual(out.pd.data_len, 1480)
        self.assertEqual(out.pd.data_addr, 0x9C87654321)
        self.assertEqual(out.pd.data_addr_hi_rsv, 0xA5)
        self.assertEqual(out.pd.pit_seq, 250)
        self.assertEqual(out.pd.reserved2, 0x15)
        self.assertEqual(out.pd.ig, 1)
        self.assertEqual(out.pd.bi_f, 2)
        self.assertEqual(out.pd.header_offset, 17)
        self.assertEqual(out.pd.ulq_done, 0x2B)
        self.assertEqual(out.pd.dlq_done, 3)

        # Malformed packet_type and field overflows
        pit.packet_type = 2
        self.assertEqual(
            self.lib.mtk_dpmaif_pack_pit(ctypes.byref(pit), buf, DL_PIT_SIZE),
            -errno.EINVAL,
        )
        pit.packet_type = PIT_PT_PD
        pit.pd.header_offset = 0x20
        self.assertEqual(
            self.lib.mtk_dpmaif_pack_pit(ctypes.byref(pit), buf, DL_PIT_SIZE),
            -errno.EINVAL,
        )
        pit.pd.header_offset = 0
        pit.pd.data_addr = 1 << 40
        self.assertEqual(
            self.lib.mtk_dpmaif_pack_pit(ctypes.byref(pit), buf, DL_PIT_SIZE),
            -errno.ERANGE,
        )
        self.assertEqual(
            self.lib.mtk_dpmaif_parse_pit(buf, DL_PIT_SIZE - 1, ctypes.byref(out)),
            -errno.EINVAL,
        )

    def test_pit_msg_pack_parse_and_malformed(self) -> None:
        buf = (ctypes.c_uint8 * DL_PIT_SIZE)()
        pit = PitDesc()
        pit.packet_type = PIT_PT_MSG
        pit.msg.c_bit = 1
        pit.msg.check_sum = 0
        pit.msg.error_bit = 0
        pit.msg.src_qid = 3
        pit.msg.hpc_idx = 9
        pit.msg.reserved = 4
        pit.msg.channel_id = 21  # ccmni-lan or netif index
        pit.msg.network_type = 5
        pit.msg.reserved2 = 7
        pit.msg.dp = 1
        pit.msg.count_l = 0xBEEF
        pit.msg.flow = 0x1A
        pit.msg.reserved3 = 3
        pit.msg.cmd = 6
        pit.msg.hp_idx = 29
        pit.msg.reserved4 = 5
        pit.msg.vbid = 0x1555
        pit.msg.pro = 2
        pit.msg.reserved5 = 0x2A
        pit.msg.hash = 0xCD
        pit.msg.pit_seq = 123
        pit.msg.h_bid = 6
        pit.msg.reserved6 = 0x11
        pit.msg.ig = 1
        pit.msg.reserved7 = 4
        pit.msg.mr = 2
        pit.msg.reserved8 = 1
        pit.msg.ip = 1
        pit.msg.ulq_done = 0x1F
        pit.msg.dlq_done = 2

        self.assertEqual(self.lib.mtk_dpmaif_pack_pit(ctypes.byref(pit), buf, DL_PIT_SIZE), 0)
        w0, w1, w2, w3 = struct.unpack("<IIII", bytes(buf))
        self.assertEqual(w0 & 0x1, 1)
        self.assertEqual((w0 >> 16) & 0xFF, 21)
        self.assertEqual((w0 >> 31) & 0x1, 1)
        self.assertEqual(w1 & 0xFFFF, 0xBEEF)
        self.assertEqual((w2 >> 3) & 0x1FFF, 0x1555)
        self.assertEqual((w3 >> 23) & 0x1, 1)

        out = PitDesc()
        self.assertEqual(self.lib.mtk_dpmaif_parse_pit(buf, DL_PIT_SIZE, ctypes.byref(out)), 0)
        for field_name, _ in PitMsg._fields_:
            self.assertEqual(
                getattr(out.msg, field_name),
                getattr(pit.msg, field_name),
                f"mismatch in PitMsg.{field_name}",
            )

        pit.msg.vbid = 0x2000
        self.assertEqual(
            self.lib.mtk_dpmaif_pack_pit(ctypes.byref(pit), buf, DL_PIT_SIZE),
            -errno.EINVAL,
        )

    def test_drb_gen97_8byte_pack_parse_and_word_conversion(self) -> None:
        buf = (ctypes.c_uint8 * UL_DRB_SIZE)()

        # MSG DRB (Gen97 8-byte layout)
        msg_drb = DrbDesc()
        msg_drb.dtyp = DRB_DTYP_MSG
        msg_drb.msg.c_bit = 1
        msg_drb.msg.reserved = 0x123
        msg_drb.msg.packet_len = 1500
        msg_drb.msg.count_l = 0x1000
        msg_drb.msg.channel_id = 3
        msg_drb.msg.network_type = 4
        msg_drb.msg.r = 1
        msg_drb.msg.ipv4 = 1
        msg_drb.msg.l4 = 1
        msg_drb.msg.rsv = 2
        self.assertEqual(self.lib.mtk_dpmaif_pack_drb(ctypes.byref(msg_drb), buf, UL_DRB_SIZE), 0)

        w0, w1 = struct.unpack("<II", bytes(buf))
        self.assertEqual(w0 & 0x3, DRB_DTYP_MSG)
        self.assertEqual((w0 >> 2) & 0x1, 1)
        self.assertEqual((w0 >> 3) & 0x1FFF, 0x123)
        self.assertEqual((w0 >> 16) & 0xFFFF, 1500)
        self.assertEqual(w1 & 0xFFFF, 0x1000)
        self.assertEqual((w1 >> 16) & 0xFF, 3)
        self.assertEqual((w1 >> 28) & 0x1, 1)
        self.assertEqual((w1 >> 29) & 0x1, 1)

        parsed = DrbDesc()
        self.assertEqual(self.lib.mtk_dpmaif_parse_drb(buf, UL_DRB_SIZE, ctypes.byref(parsed)), 0)
        self.assertEqual(parsed.dtyp, DRB_DTYP_MSG)
        for field_name, _ in DrbMsg._fields_:
            self.assertEqual(
                getattr(parsed.msg, field_name),
                getattr(msg_drb.msg, field_name),
                f"mismatch in DrbMsg.{field_name}",
            )

        # PD DRB (Gen97 8-byte layout: data_addr_ext is inside word0[15:8])
        pd_drb = DrbDesc()
        pd_drb.dtyp = DRB_DTYP_PD
        pd_drb.pd.c_bit = 0
        pd_drb.pd.reserved = 0x1B
        pd_drb.pd.data_len = 1420
        pd_drb.pd.data_addr = 0xFE11223344
        self.assertEqual(self.lib.mtk_dpmaif_pack_drb(ctypes.byref(pd_drb), buf, UL_DRB_SIZE), 0)

        w0, w1 = struct.unpack("<II", bytes(buf))
        self.assertEqual(w0 & 0x3, DRB_DTYP_PD)
        self.assertEqual((w0 >> 2) & 0x1, 0)
        self.assertEqual((w0 >> 3) & 0x1F, 0x1B)
        self.assertEqual((w0 >> 8) & 0xFF, 0xFE)
        self.assertEqual((w0 >> 16) & 0xFFFF, 1420)
        self.assertEqual(w1, 0x11223344)

        self.assertEqual(self.lib.mtk_dpmaif_parse_drb(buf, UL_DRB_SIZE, ctypes.byref(parsed)), 0)
        self.assertEqual(parsed.dtyp, DRB_DTYP_PD)
        self.assertEqual(parsed.pd.c_bit, 0)
        self.assertEqual(parsed.pd.reserved, 0x1B)
        self.assertEqual(parsed.pd.data_len, 1420)
        self.assertEqual(parsed.pd.data_addr, 0xFE11223344)

        # Word / entry helpers
        words = ctypes.c_uint32()
        entries = ctypes.c_uint32()
        self.assertEqual(self.lib.mtk_dpmaif_drb_entries_to_words(2048, ctypes.byref(words)), 0)
        self.assertEqual(words.value, 4096)
        self.assertEqual(self.lib.mtk_dpmaif_drb_words_to_entries(4096, ctypes.byref(entries)), 0)
        self.assertEqual(entries.value, 2048)
        self.assertEqual(
            self.lib.mtk_dpmaif_drb_words_to_entries(3, ctypes.byref(entries)),
            -errno.EINVAL,
        )
        self.assertEqual(
            self.lib.mtk_dpmaif_drb_entries_to_words(0x80000001, ctypes.byref(words)),
            -errno.EINVAL,
        )

        # Malformed DRBs
        bad_buf = struct.pack("<II", 2, 0)  # dtyp=2 invalid
        self.assertEqual(
            self.lib.mtk_dpmaif_parse_drb(bad_buf, UL_DRB_SIZE, ctypes.byref(parsed)),
            -errno.EPROTO,
        )
        pd_drb.pd.data_addr = 1 << 40
        self.assertEqual(
            self.lib.mtk_dpmaif_pack_drb(ctypes.byref(pd_drb), buf, UL_DRB_SIZE),
            -errno.ERANGE,
        )
        self.assertEqual(
            self.lib.mtk_dpmaif_pack_drb(ctypes.byref(msg_drb), buf, UL_DRB_SIZE - 1),
            -errno.EINVAL,
        )

    def test_lhif_header_and_ccmni_channel_mapping(self) -> None:
        buf = (ctypes.c_uint8 * LHIF_HDR_SIZE)()
        lhif = LhifHdr(pdcp_count=0x1234, flow=9, f=5, reserved=1, netif=21, nw_type=6)
        self.assertEqual(self.lib.mtk_dpmaif_pack_lhif_hdr(ctypes.byref(lhif), buf, LHIF_HDR_SIZE), 0)

        out = LhifHdr()
        self.assertEqual(self.lib.mtk_dpmaif_parse_lhif_hdr(buf, LHIF_HDR_SIZE, ctypes.byref(out)), 0)
        for field_name, _ in LhifHdr._fields_:
            self.assertEqual(getattr(out, field_name), getattr(lhif, field_name))

        bad_lhif = LhifHdr(pdcp_count=0, flow=0, f=0, reserved=0, netif=32, nw_type=0)
        self.assertEqual(
            self.lib.mtk_dpmaif_pack_lhif_hdr(ctypes.byref(bad_lhif), buf, LHIF_HDR_SIZE),
            -errno.EINVAL,
        )

        rx = ctypes.c_uint16()
        tx = ctypes.c_uint16()
        ack = ctypes.c_uint16()
        expected = {
            0: (20, 22, 64),
            1: (24, 26, 65),
            2: (28, 30, 30),
            3: (69, 71, 71),
            7: (89, 91, 93),
            9: (103, 105, 105),
            20: (158, 160, 160),
            21: (96, 98, 100),
        }
        for idx, (e_rx, e_tx, e_ack) in expected.items():
            self.assertEqual(
                self.lib.mtk_dpmaif_ccmni_to_ch(
                    idx, ctypes.byref(rx), ctypes.byref(tx), ctypes.byref(ack)
                ),
                0,
            )
            self.assertEqual((rx.value, tx.value, ack.value), (e_rx, e_tx, e_ack))

        for bad_idx in (8, 22, 255):
            self.assertEqual(
                self.lib.mtk_dpmaif_ccmni_to_ch(
                    bad_idx, ctypes.byref(rx), ctypes.byref(tx), ctypes.byref(ack)
                ),
                -errno.EINVAL,
            )

    def test_ring_wrap_and_full_empty_lifecycle(self) -> None:
        ring = DpmaifRing()
        self.assertEqual(self.lib.mtk_dpmaif_ring_init(ctypes.byref(ring), 1), -errno.EINVAL)
        self.assertEqual(self.lib.mtk_dpmaif_ring_init(ctypes.byref(ring), 8), 0)

        self.assertTrue(self.lib.mtk_dpmaif_ring_is_empty(ctypes.byref(ring)))
        self.assertFalse(self.lib.mtk_dpmaif_ring_is_full(ctypes.byref(ring)))

        cnt = ctypes.c_uint32()
        nxt = ctypes.c_uint32()

        # Produce 5, consume 3, release 2 -> wr=5, rd=3, rel=2
        self.assertEqual(self.lib.mtk_dpmaif_ring_produce(ctypes.byref(ring), 5), 0)
        self.assertFalse(self.lib.mtk_dpmaif_ring_is_empty(ctypes.byref(ring)))
        self.assertEqual(self.lib.mtk_dpmaif_ring_consume(ctypes.byref(ring), 6), -errno.EAGAIN)
        self.assertEqual(self.lib.mtk_dpmaif_ring_consume(ctypes.byref(ring), 3), 0)
        self.assertEqual(self.lib.mtk_dpmaif_ring_release(ctypes.byref(ring), 4), -errno.EINVAL)
        self.assertEqual(self.lib.mtk_dpmaif_ring_release(ctypes.byref(ring), 2), 0)
        self.assertEqual((ring.wr_idx, ring.rd_idx, ring.rel_idx), (5, 3, 2))

        # Writeable = size(8) - wr(5) + rel(2) - 1 = 4; fill to full across wrap
        self.assertEqual(
            self.lib.mtk_dpmaif_ring_writeable(8, ring.rel_idx, ring.wr_idx, ctypes.byref(cnt)),
            0,
        )
        self.assertEqual(cnt.value, 4)
        self.assertEqual(self.lib.mtk_dpmaif_ring_produce(ctypes.byref(ring), 5), -errno.ENOSPC)
        self.assertEqual(self.lib.mtk_dpmaif_ring_produce(ctypes.byref(ring), 4), 0)
        self.assertEqual(ring.wr_idx, 1)  # wrapped: (5 + 4) % 8
        self.assertTrue(self.lib.mtk_dpmaif_ring_is_full(ctypes.byref(ring)))

        # Readable across wrap: wr(1) < rd(3) -> 8 - 3 + 1 = 6
        self.assertEqual(
            self.lib.mtk_dpmaif_ring_readable(8, ring.rd_idx, ring.wr_idx, ctypes.byref(cnt)),
            0,
        )
        self.assertEqual(cnt.value, 6)
        self.assertEqual(self.lib.mtk_dpmaif_ring_consume(ctypes.byref(ring), 6), 0)
        self.assertEqual(ring.rd_idx, 1)

        # Releasable across wrap: rd(1) < rel(2) -> 8 - 2 + 1 = 7
        self.assertEqual(
            self.lib.mtk_dpmaif_ring_releasable(8, ring.rel_idx, ring.rd_idx, ctypes.byref(cnt)),
            0,
        )
        self.assertEqual(cnt.value, 7)
        self.assertEqual(self.lib.mtk_dpmaif_ring_release(ctypes.byref(ring), 7), 0)
        self.assertEqual(ring.rel_idx, 1)
        self.assertTrue(self.lib.mtk_dpmaif_ring_is_empty(ctypes.byref(ring)))

        # Wrap multi-step index helper & out-of-range guards
        self.assertEqual(self.lib.mtk_dpmaif_ring_next_idx(8, 6, 11, ctypes.byref(nxt)), 0)
        self.assertEqual(nxt.value, 1)
        self.assertEqual(
            self.lib.mtk_dpmaif_ring_next_idx(8, 8, 1, ctypes.byref(nxt)),
            -errno.EINVAL,
        )

    def test_tx_and_rx_validation(self) -> None:
        need_v4 = ctypes.c_bool()
        need_l4 = ctypes.c_bool()

        # TX IPv4 + IPv6 checksum offload & scatter-gather validation
        segs = (ctypes.c_uint16 * 2)(1000, 500)
        self.assertEqual(
            self.lib.mtk_dpmaif_validate_tx_pkt(
                1500, segs, 2, HW_MTU_SIZE, 4, True, ctypes.byref(need_v4), ctypes.byref(need_l4)
            ),
            0,
        )
        self.assertTrue(need_v4.value)
        self.assertTrue(need_l4.value)

        self.assertEqual(
            self.lib.mtk_dpmaif_validate_tx_pkt(
                1500, segs, 2, HW_MTU_SIZE, 6, True, ctypes.byref(need_v4), ctypes.byref(need_l4)
            ),
            0,
        )
        self.assertFalse(need_v4.value)
        self.assertTrue(need_l4.value)

        self.assertEqual(
            self.lib.mtk_dpmaif_validate_tx_pkt(
                1500, segs, 2, HW_MTU_SIZE, 4, False, ctypes.byref(need_v4), ctypes.byref(need_l4)
            ),
            0,
        )
        self.assertFalse(need_v4.value)
        self.assertFalse(need_l4.value)

        # Malformed TX inputs
        self.assertEqual(
            self.lib.mtk_dpmaif_validate_tx_pkt(
                1499, segs, 2, HW_MTU_SIZE, 4, True, ctypes.byref(need_v4), ctypes.byref(need_l4)
            ),
            -errno.EINVAL,
        )
        self.assertEqual(
            self.lib.mtk_dpmaif_validate_tx_pkt(
                HW_MTU_SIZE + 1, segs, 2, HW_MTU_SIZE, 4, True, None, None
            ),
            -errno.EMSGSIZE,
        )
        self.assertEqual(
            self.lib.mtk_dpmaif_validate_tx_pkt(
                1500, segs, 2, HW_MTU_SIZE, 5, True, None, None
            ),
            -errno.EPROTONOSUPPORT,
        )

        # RX checksum validation
        csum_ok = ctypes.c_bool()
        self.assertEqual(self.lib.mtk_dpmaif_validate_rx_csum(0, 0, ctypes.byref(csum_ok)), 0)
        self.assertTrue(csum_ok.value)
        self.assertEqual(self.lib.mtk_dpmaif_validate_rx_csum(1, 0, ctypes.byref(csum_ok)), 0)
        self.assertFalse(csum_ok.value)
        self.assertEqual(self.lib.mtk_dpmaif_validate_rx_csum(0, 1, ctypes.byref(csum_ok)), 0)
        self.assertFalse(csum_ok.value)
        self.assertEqual(
            self.lib.mtk_dpmaif_validate_rx_csum(4, 0, ctypes.byref(csum_ok)),
            -errno.EINVAL,
        )

        # RX packet PIT sequence validation (MSG + normal PD + frag PD)
        msg = PitMsg(c_bit=1, check_sum=0, channel_id=0)
        pds = (PitPd * 2)()
        pds[0].c_bit = 1
        pds[0].buffer_type = BUF_NORMAL
        pds[0].data_len = 1600
        pds[1].c_bit = 0
        pds[1].buffer_type = BUF_FRAG
        pds[1].data_len = 1400
        total_len = ctypes.c_uint32()
        self.assertEqual(
            self.lib.mtk_dpmaif_validate_rx_pkt(
                ctypes.byref(msg),
                pds,
                2,
                HW_BAT_PKTBUF_FRG,
                HW_FRG_PKTBUF,
                HW_MTU_SIZE,
                ctypes.byref(total_len),
            ),
            0,
        )
        self.assertEqual(total_len.value, 3000)

        # Malformed RX PIT chains
        pds_bad_first = (PitPd * 1)(PitPd(c_bit=0, buffer_type=BUF_FRAG, data_len=100))
        self.assertEqual(
            self.lib.mtk_dpmaif_validate_rx_pkt(
                ctypes.byref(msg),
                pds_bad_first,
                1,
                HW_BAT_PKTBUF_FRG,
                HW_FRG_PKTBUF,
                HW_MTU_SIZE,
                ctypes.byref(total_len),
            ),
            -errno.EPROTO,
        )
        pds[0].c_bit = 0  # premature last bit
        self.assertEqual(
            self.lib.mtk_dpmaif_validate_rx_pkt(
                ctypes.byref(msg),
                pds,
                2,
                HW_BAT_PKTBUF_FRG,
                HW_FRG_PKTBUF,
                HW_MTU_SIZE,
                ctypes.byref(total_len),
            ),
            -errno.EPROTO,
        )
        pds[0].c_bit = 1
        pds[1].data_len = 1600  # 1600 + 1600 > 3080 MTU
        self.assertEqual(
            self.lib.mtk_dpmaif_validate_rx_pkt(
                ctypes.byref(msg),
                pds,
                2,
                HW_BAT_PKTBUF_FRG,
                HW_FRG_PKTBUF,
                HW_MTU_SIZE,
                ctypes.byref(total_len),
            ),
            -errno.EMSGSIZE,
        )

    def test_kconfig_makefile_defconfig_and_purity(self) -> None:
        kconfig_text = KCONFIG.read_text()
        m = re.search(
            r"config MTK_DPMAIF_DESC\b(?P<body>.*?)(?=\nconfig |\nendmenu|\Z)",
            kconfig_text,
            re.S,
        )
        self.assertIsNotNone(m)
        body = m.group("body")
        self.assertRegex(body, r"\bdefault\s+n\b")
        self.assertRegex(body, r"\bdepends on\s+MTK_CCCI_HS\b")

        makefile_text = MAKEFILE.read_text()
        self.assertIn("obj-$(CONFIG_MTK_DPMAIF_DESC) += mtk-dpmaif-desc.o", makefile_text)

        defconfig_text = DEFCONFIG.read_text()
        self.assertNotIn("CONFIG_MTK_DPMAIF_DESC=y", defconfig_text)
        self.assertNotIn("CONFIG_MTK_DPMAIF_DESC=m", defconfig_text)

        src_text = DESC_C.read_text()
        for forbidden in (
            "ioremap",
            "writel",
            "readl",
            "request_irq",
            "arm_smccc_smc",
            "dma_map_",
            "dma_alloc_",
            "register_netdev",
            "wwan_register_ops",
        ):
            self.assertNotIn(forbidden, src_text)


if __name__ == "__main__":
    unittest.main()
