#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Host unit tests for mtk-ccci-probe pure LK tag parser (#90).

Extracts the real structs and pure parser functions directly from
drivers/soc/mediatek/mtk-ccci-probe.c, compiles them into a shared library
under a temporary directory using host clang/gcc with minimal kernel shims,
and exercises synthetic 27-tag fixtures and malformed/boundary inputs.

NOTE: Host-side verification with synthetic fixtures only (no firmware payload).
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
DRIVER_C = REPO_ROOT / "drivers/soc/mediatek/mtk-ccci-probe.c"
KCONFIG = REPO_ROOT / "drivers/soc/mediatek/Kconfig"
MAKEFILE = REPO_ROOT / "drivers/soc/mediatek/Makefile"

TAG_NAME_LEN = 64
TAG_HDR_SIZE = 0x4C
MD_MEM_BLK_SIZE = 24
SMEM_REGION_SIZE = 40


def _find_compiler() -> str | None:
    for cc in ("clang", "gcc"):
        path = shutil.which(cc)
        if path:
            return path
    return None


def _extract_c_block(src: str, signature_regex: str) -> str:
    match = re.search(signature_regex, src, re.M)
    if not match:
        raise AssertionError(f"Pattern not found: {signature_regex}")
    start = match.start()
    brace_open = src.find("{", match.end() - 1)
    if brace_open == -1:
        raise AssertionError(f"Missing '{{' for: {signature_regex}")

    depth = 0
    i = brace_open
    n = len(src)
    while i < n:
        ch = src[i]
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                j = i + 1
                while j < n and src[j] in " \t":
                    j += 1
                if j < n and src[j] == ";":
                    j += 1
                return src[start:j]
        i += 1
    raise AssertionError(f"Unbalanced braces for: {signature_regex}")


def _extract_defines(src: str) -> str:
    lines = []
    for line in src.splitlines():
        if line.startswith("#define CCCI_") or line.startswith("#define CCIF_"):
            lines.append(line)
    return "\n".join(lines)


class LkInfo(ctypes.Structure):
    _fields_ = [
        ("tag_mem_base", ctypes.c_uint64),
        ("tag_mem_size", ctypes.c_uint64),
        ("version", ctypes.c_uint32),
        ("tag_num", ctypes.c_uint32),
        ("md_enable_bitmap", ctypes.c_uint32),
    ]


class MdMemBlk(ctypes.Structure):
    _fields_ = [
        ("words", ctypes.c_uint32 * 6),
        ("ap_phy_addr", ctypes.c_uint64),
    ]


class SmemRegion(ctypes.Structure):
    _fields_ = [
        ("ap_phy_addr", ctypes.c_uint64),
        ("words", ctypes.c_uint32 * 10),
    ]


class ParsedTags(ctypes.Structure):
    _fields_ = [
        ("parsed_count", ctypes.c_uint32),
        ("has_md_platform", ctypes.c_bool),
        ("md_platform", ctypes.c_char * 64),
        ("has_md_build_ver", ctypes.c_bool),
        ("md_build_ver", ctypes.c_char * 64),
        ("has_md_bank0_base", ctypes.c_bool),
        ("md_bank0_base", ctypes.c_uint64),
        ("has_md_mem_layout", ctypes.c_bool),
        ("md_mem_blk_count", ctypes.c_uint32),
        ("md_mem_layout_bytes", ctypes.c_uint32),
        ("md_mem_blks", MdMemBlk * 16),
        ("has_nc_smem_num", ctypes.c_bool),
        ("nc_smem_num", ctypes.c_uint32),
        ("has_nc_smem_layout", ctypes.c_bool),
        ("nc_smem_count", ctypes.c_uint32),
        ("nc_smem_layout_bytes", ctypes.c_uint32),
        ("nc_smem", SmemRegion * 64),
        ("has_c_smem_num", ctypes.c_bool),
        ("c_smem_num", ctypes.c_uint32),
        ("has_c_smem_layout", ctypes.c_bool),
        ("c_smem_count", ctypes.c_uint32),
        ("c_smem_layout_bytes", ctypes.c_uint32),
        ("c_smem", SmemRegion * 64),
        ("has_cache_info", ctypes.c_bool),
        ("cache_info_bytes", ctypes.c_uint32),
        ("cache_info_words", ctypes.c_uint32 * 6),
        ("has_cache_layout", ctypes.c_bool),
        ("cache_layout_bytes", ctypes.c_uint32),
        ("cache_layout_words", ctypes.c_uint32 * 40),
        ("has_cache_offset", ctypes.c_bool),
        ("cache_offset", ctypes.c_uint32),
        ("has_ccb_info", ctypes.c_bool),
        ("ccb_info_bytes", ctypes.c_uint32),
        ("ccb_info_words", ctypes.c_uint32 * 4),
        ("has_err_trace", ctypes.c_bool),
        ("err_trace_size", ctypes.c_uint32),
        ("err_trace_snippet", ctypes.c_char * 2048),
    ]


class SramSummary(ctypes.Structure):
    _fields_ = [
        ("total_words", ctypes.c_uint32),
        ("zero_words", ctypes.c_uint32),
        ("ones_words", ctypes.c_uint32),
        ("other_words", ctypes.c_uint32),
        ("has_hs1", ctypes.c_bool),
        ("has_hs2_hdr", ctypes.c_bool),
        ("has_rt_magic", ctypes.c_bool),
        ("has_nbrt", ctypes.c_bool),
        ("hs1", ctypes.c_uint32 * 4),
        ("hs2", ctypes.c_uint32 * 4),
        ("rt_magic", ctypes.c_uint32),
        ("nbrt", ctypes.c_uint32 * 3),
    ]


def build_synthetic_tag_blob(tags: list[tuple[str, bytes]]) -> bytearray:
    """Build an LK v3 8-byte-aligned tag table from (name, payload) pairs."""
    buf = bytearray()
    for name, payload in tags:
        off = len(buf)
        name_bytes = name.encode("ascii")[: TAG_NAME_LEN - 1]
        name_field = name_bytes + b"\x00" * (TAG_NAME_LEN - len(name_bytes))
        data_off = off + TAG_HDR_SIZE
        data_sz = len(payload)
        next_off = (data_off + data_sz + 7) & ~7
        pad_len = next_off - (data_off + data_sz)
        buf.extend(name_field)
        buf.extend(struct.pack("<III", data_off, data_sz, next_off))
        buf.extend(payload)
        buf.extend(b"\x00" * pad_len)
    return buf


class TestMtkCcciProbe(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cc = _find_compiler()
        if not cc:
            raise unittest.SkipTest("No C compiler (clang/gcc) found on host")

        src = DRIVER_C.read_text(encoding="utf-8")
        defines = _extract_defines(src)
        blocks = [
            _extract_c_block(src, r"struct mtk_ccci_lk_info\s*\{"),
            _extract_c_block(src, r"struct mtk_ccci_md_mem_blk\s*\{"),
            _extract_c_block(src, r"struct mtk_ccci_smem_region\s*\{"),
            _extract_c_block(src, r"struct mtk_ccci_parsed_tags\s*\{"),
            _extract_c_block(src, r"struct mtk_ccci_sram_summary\s*\{"),
            _extract_c_block(src, r"static int mtk_ccci_parse_lk_info\b"),
            _extract_c_block(src, r"static int mtk_ccci_validate_phys_span\b"),
            _extract_c_block(src, r"static int mtk_ccci_validate_tag_span\b"),
            _extract_c_block(src, r"static int mtk_ccci_inspect_sram\b"),
            _extract_c_block(src, r"static void mtk_ccci_copy_ascii\b"),
            _extract_c_block(src, r"static void mtk_ccci_parse_u32_words\b"),
            _extract_c_block(src, r"static void mtk_ccci_parse_smem_array\b"),
            _extract_c_block(src, r"static int mtk_ccci_parse_tags\b"),
        ]

        shim_c = f"""
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef uint8_t u8;
typedef uint32_t u32;
typedef uint64_t u64;

#define U32_MAX UINT32_MAX

static inline u32 get_unaligned_le32(const void *p)
{{
\tu32 v;
\tmemcpy(&v, p, sizeof(v));
\treturn v;
}}

static inline u64 get_unaligned_le64(const void *p)
{{
\tu64 v;
\tmemcpy(&v, p, sizeof(v));
\treturn v;
}}

{defines}

{chr(10).join(blocks)}

int test_parse_lk_info(const u8 *prop, size_t prop_len,
\t\t       struct mtk_ccci_lk_info *info)
{{
\treturn mtk_ccci_parse_lk_info(prop, prop_len, info);
}}

int test_validate_tag_span(u64 base, u64 size, u64 mblock_base, u64 mblock_size)
{{
\treturn mtk_ccci_validate_tag_span(base, size, mblock_base, mblock_size);
}}

int test_validate_phys_span(u64 base, u64 size, u64 mblock_base, u64 mblock_size,
\t\t\t    u64 max_size)
{{
\treturn mtk_ccci_validate_phys_span(base, size, mblock_base, mblock_size,
\t\t\t\t\t   max_size);
}}

int test_inspect_sram(const u32 *words, size_t word_count,
\t\t      struct mtk_ccci_sram_summary *out)
{{
\treturn mtk_ccci_inspect_sram(words, word_count, out);
}}

int test_parse_tags(const u8 *buf, size_t buf_size, u32 expected_tag_num,
\t\t    struct mtk_ccci_parsed_tags *out)
{{
\treturn mtk_ccci_parse_tags(buf, buf_size, expected_tag_num, out);
}}
"""
        cls._tmpdir = tempfile.TemporaryDirectory(prefix="ccci_probe_test_")
        c_path = Path(cls._tmpdir.name) / "parser_shim.c"
        so_path = Path(cls._tmpdir.name) / "libccci_parser.so"
        c_path.write_text(shim_c, encoding="utf-8")
        subprocess.run(
            [cc, "-O2", "-Wall", "-Wextra", "-Werror", "-shared", "-fPIC",
             str(c_path), "-o", str(so_path)],
            check=True,
        )
        lib = ctypes.CDLL(str(so_path))
        lib.test_parse_lk_info.argtypes = [
            ctypes.c_char_p, ctypes.c_size_t, ctypes.POINTER(LkInfo)
        ]
        lib.test_parse_lk_info.restype = ctypes.c_int

        lib.test_validate_tag_span.argtypes = [
            ctypes.c_uint64, ctypes.c_uint64, ctypes.c_uint64, ctypes.c_uint64
        ]
        lib.test_validate_tag_span.restype = ctypes.c_int

        lib.test_validate_phys_span.argtypes = [
            ctypes.c_uint64, ctypes.c_uint64, ctypes.c_uint64, ctypes.c_uint64,
            ctypes.c_uint64
        ]
        lib.test_validate_phys_span.restype = ctypes.c_int

        lib.test_inspect_sram.argtypes = [
            ctypes.POINTER(ctypes.c_uint32), ctypes.c_size_t,
            ctypes.POINTER(SramSummary)
        ]
        lib.test_inspect_sram.restype = ctypes.c_int

        lib.test_parse_tags.argtypes = [
            ctypes.c_char_p, ctypes.c_size_t, ctypes.c_uint32,
            ctypes.POINTER(ParsedTags)
        ]
        lib.test_parse_tags.restype = ctypes.c_int
        cls.lib = lib

    @classmethod
    def tearDownClass(cls) -> None:
        if hasattr(cls, "_tmpdir"):
            cls._tmpdir.cleanup()

    def test_static_readonly_and_kconfig(self) -> None:
        src = DRIVER_C.read_text(encoding="utf-8")
        self.assertIn('"mediatek,mddriver"', src)
        self.assertIn('"mediatek,ccci_ccif"', src)
        for forbidden in (
            "writel", "writew", "writeb", "iowrite", "memset_io", "memcpy_toio",
            "request_irq", "devm_request_irq", "clk_prepare_enable",
            "regulator_enable", "arm_smccc",
        ):
            self.assertNotIn(forbidden, src)

        kc = KCONFIG.read_text(encoding="utf-8")
        self.assertIn("config MTK_CCCI_PROBE", kc)
        self.assertIn("depends on ARCH_MEDIATEK", kc)
        self.assertIn("default n", kc)

        mk = MAKEFILE.read_text(encoding="utf-8")
        self.assertIn("obj-$(CONFIG_MTK_CCCI_PROBE) += mtk-ccci-probe.o", mk)

    def test_parse_lk_info_and_span_validation(self) -> None:
        prop = struct.pack(
            "<QQIII5I",
            0xBF6F0000, 0x17C0, 3, 27, 1, 0, 0, 0, 0, 0
        )
        info = LkInfo()
        rc = self.lib.test_parse_lk_info(prop, len(prop), ctypes.byref(info))
        self.assertEqual(rc, 0)
        self.assertEqual(info.tag_mem_base, 0xBF6F0000)
        self.assertEqual(info.tag_mem_size, 0x17C0)
        self.assertEqual(info.version, 3)
        self.assertEqual(info.tag_num, 27)
        self.assertEqual(info.md_enable_bitmap, 1)

        self.assertEqual(
            self.lib.test_parse_lk_info(prop[:47], 47, ctypes.byref(info)),
            -errno.EINVAL,
        )
        self.assertEqual(
            self.lib.test_validate_tag_span(0xBF6F0000, 0x17C0, 0xBF6F0000, 0x10000),
            0,
        )
        self.assertEqual(
            self.lib.test_validate_tag_span(0xBF6E0000, 0x17C0, 0xBF6F0000, 0x10000),
            -errno.ERANGE,
        )
        self.assertEqual(
            self.lib.test_validate_tag_span(0xBF6FF000, 0x2000, 0xBF6F0000, 0x10000),
            -errno.ERANGE,
        )
        self.assertEqual(
            self.lib.test_validate_tag_span(0xBF6F0000, 0, 0xBF6F0000, 0x10000),
            -errno.EINVAL,
        )

    def test_parse_27_synthetic_tags_and_skip_sensitive(self) -> None:
        md_mem_payload = (
            struct.pack("<IIIIQ", 0x00000000, 0x01FB0000, 0, 0, 0xD0000000)
            + struct.pack("<IIIIQ", 0x03000000, 0x000F0000, 1, 0, 0xD3000000)
        )
        nc_smem_payload = (
            struct.pack("<Q8I", 0x8E000000, 0, 0x10000, 1, 0, 0, 0, 0, 0)
            + struct.pack("<Q8I", 0x8E010000, 0x10000, 0x20000, 2, 0, 0, 0, 0, 0)
        )
        c_layout_payload = struct.pack("<4I", 0x8A000000, 0, 0x2960000, 1)
        tags: list[tuple[str, bytes]] = [
            ("md_platform", b"SYNTH_6855_S00\x00\x00"),
            ("md_build_ver", b"SYNTH.NR15.R3.V1\x00".ljust(64, b"\x00")),
            ("md_bank0_base", struct.pack("<Q", 0xD0000000)),
            ("md_mem_layout", md_mem_payload),
            ("nc_smem_layout_num", struct.pack("<I", 2)),
            ("nc_smem_layout", nc_smem_payload),
            ("md1_bank4_cache_info", struct.pack("<6I", 0x8A000000, 0, 0x2960000, 1, 2, 3)),
            ("md1_bank4_cache_layout", c_layout_payload),
            ("md1_smem_cahce_offset", struct.pack("<I", 0x1000)),
            ("ccb_info", struct.pack("<4I", 0x8A000000, 0, 0x100000, 0)),
            # Synthetic sensitive-named tags must never be copied into ParsedTags
            ("imei_dummy", b"SENTINEL_SECRET_IMEI"),
            ("nvram_cal_dummy", b"SENTINEL_SECRET_CAL"),
        ]
        while len(tags) < 27:
            tags.append((f"synth_misc_{len(tags)}", struct.pack("<I", len(tags))))

        blob = bytes(build_synthetic_tag_blob(tags))
        out = ParsedTags()
        rc = self.lib.test_parse_tags(blob, len(blob), 27, ctypes.byref(out))
        self.assertEqual(rc, 0)
        self.assertEqual(out.parsed_count, 27)
        self.assertTrue(out.has_md_platform)
        self.assertEqual(out.md_platform, b"SYNTH_6855_S00")
        self.assertTrue(out.has_md_build_ver)
        self.assertEqual(out.md_build_ver, b"SYNTH.NR15.R3.V1")
        self.assertTrue(out.has_md_bank0_base)
        self.assertEqual(out.md_bank0_base, 0xD0000000)
        self.assertTrue(out.has_md_mem_layout)
        self.assertEqual(out.md_mem_blk_count, 2)
        self.assertEqual(out.md_mem_blks[0].ap_phy_addr, 0xD0000000)
        self.assertEqual(out.md_mem_blks[1].ap_phy_addr, 0xD3000000)
        self.assertTrue(out.has_nc_smem_num)
        self.assertEqual(out.nc_smem_num, 2)
        self.assertTrue(out.has_nc_smem_layout)
        self.assertEqual(out.nc_smem_count, 2)
        self.assertEqual(out.nc_smem[0].ap_phy_addr, 0x8E000000)
        self.assertEqual(out.nc_smem[1].ap_phy_addr, 0x8E010000)
        self.assertTrue(out.has_cache_info)
        self.assertEqual(out.cache_info_words[0], 0x8A000000)
        self.assertTrue(out.has_cache_layout)
        self.assertEqual(out.cache_layout_words[0], 0x8A000000)
        self.assertTrue(out.has_cache_offset)
        self.assertEqual(out.cache_offset, 0x1000)
        self.assertTrue(out.has_ccb_info)
        self.assertFalse(out.has_err_trace)

        raw_struct = bytes(ctypes.string_at(ctypes.byref(out), ctypes.sizeof(out)))
        self.assertNotIn(b"SENTINEL_SECRET", raw_struct)

    def test_err_trace_present_and_sanitized(self) -> None:
        blob = bytes(
            build_synthetic_tag_blob([
                ("md_platform", b"SYNTH_S00\x00"),
                ("err_trace", b"[CCCI] err\x01\x02line\x00"),
            ])
        )
        out = ParsedTags()
        rc = self.lib.test_parse_tags(blob, len(blob), 2, ctypes.byref(out))
        self.assertEqual(rc, 0)
        self.assertTrue(out.has_err_trace)
        self.assertEqual(out.err_trace_size, 17)
        self.assertEqual(out.err_trace_snippet, b"[CCCI] err..line")

    def test_malformed_tag_tables_rejected(self) -> None:
        out = ParsedTags()
        good = build_synthetic_tag_blob([
            ("md_platform", b"SYNTH\x00"),
            ("md_bank0_base", struct.pack("<Q", 0xD0000000)),
        ])

        # Truncated buffer
        self.assertEqual(
            self.lib.test_parse_tags(bytes(good[:32]), 32, 1, ctypes.byref(out)),
            -errno.EINVAL,
        )
        # Zero or excessive tag_num
        self.assertEqual(
            self.lib.test_parse_tags(bytes(good), len(good), 0, ctypes.byref(out)),
            -errno.EINVAL,
        )
        self.assertEqual(
            self.lib.test_parse_tags(bytes(good), len(good), 129, ctypes.byref(out)),
            -errno.EINVAL,
        )
        # Self-looping next_tag_offset == 0
        loop_blob = bytearray(good)
        struct.pack_into("<I", loop_blob, TAG_NAME_LEN + 8, 0)
        self.assertEqual(
            self.lib.test_parse_tags(bytes(loop_blob), len(loop_blob), 2, ctypes.byref(out)),
            -errno.EINVAL,
        )
        # data_size exceeds buf_size
        oversize = bytearray(good)
        struct.pack_into("<I", oversize, TAG_NAME_LEN + 4, 0x1000)
        self.assertEqual(
            self.lib.test_parse_tags(bytes(oversize), len(oversize), 2, ctypes.byref(out)),
            -errno.EINVAL,
        )
        # data_offset inside header
        bad_off = bytearray(good)
        struct.pack_into("<I", bad_off, TAG_NAME_LEN + 0, 16)
        self.assertEqual(
            self.lib.test_parse_tags(bytes(bad_off), len(bad_off), 2, ctypes.byref(out)),
            -errno.EINVAL,
        )

    def test_inspect_sram_and_smem_span(self) -> None:
        summary = SramSummary()
        words = (ctypes.c_uint32 * 128)()
        # Uninitialized-like words: neither HS1 nor HS2 nor nbrt
        for i in range(128):
            words[i] = 0xDEADBEEF if i % 2 else 0xFFFFFFFF
        rc = self.lib.test_inspect_sram(words, 128, ctypes.byref(summary))
        self.assertEqual(rc, 0)
        self.assertEqual(summary.total_words, 128)
        self.assertEqual(summary.zero_words, 0)
        self.assertEqual(summary.ones_words, 64)
        self.assertEqual(summary.other_words, 64)
        self.assertFalse(summary.has_hs1)
        self.assertFalse(summary.has_hs2_hdr)
        self.assertFalse(summary.has_rt_magic)
        self.assertFalse(summary.has_nbrt)

        # Synthetic HS1 + HS2 + CCCI + nbrt layout
        for i in range(128):
            words[i] = 0
        words[0] = 0x00000001
        words[1] = 0x00000000  # HS1 control msg id
        words[2] = 0x00000040
        words[3] = 0x5555FFFF  # HS1 reserved magic
        words[0x3C] = 0x00000000
        words[0x3D] = 0x000000AC
        words[0x3E] = 0x00000000
        words[0x3F] = 0x5555FFFF  # HS2 header magic
        words[0x40] = 0x43434349  # "CCCI"
        words[0x7D] = 0x7274626E  # "nbrt"
        words[0x7E] = 0x40010800
        words[0x7F] = 0x00003800
        rc = self.lib.test_inspect_sram(words, 128, ctypes.byref(summary))
        self.assertEqual(rc, 0)
        self.assertTrue(summary.has_hs1)
        self.assertTrue(summary.has_hs2_hdr)
        self.assertTrue(summary.has_rt_magic)
        self.assertTrue(summary.has_nbrt)

        # Too short SRAM slice rejected
        self.assertEqual(
            self.lib.test_inspect_sram(words, 64, ctypes.byref(summary)),
            -errno.EINVAL,
        )

        # SMEM span validation (e.g. inside mblock-31 0x8a000000+0x2960000)
        self.assertEqual(
            self.lib.test_validate_phys_span(
                0x8A900000, 0x2000000, 0x8A000000, 0x2960000, 128 * 1024 * 1024
            ),
            0,
        )
        self.assertEqual(
            self.lib.test_validate_phys_span(
                0x8C900000, 0x100000, 0x8A000000, 0x2960000, 128 * 1024 * 1024
            ),
            -errno.ERANGE,
        )


if __name__ == "__main__":
    unittest.main()
