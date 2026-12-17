#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Host unit tests for mtk_gnss_stp_probe pure RX summary & hex helpers (#91).

Extracts the real struct and pure helper functions directly from
drivers/soc/mediatek/mtk_gnss_stp_probe.c, compiles them into a shared
library in a temporary directory using host clang/gcc with minimal kernel
shims, and exercises synthetic byte-stream fixtures and error bounds.

NOTE: Host-side verification with synthetic fixtures only.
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
DRIVER_C = REPO_ROOT / "drivers/soc/mediatek/mtk_gnss_stp_probe.c"
KCONFIG = REPO_ROOT / "drivers/soc/mediatek/Kconfig"
MAKEFILE = REPO_ROOT / "drivers/soc/mediatek/Makefile"
BUILD_SH = REPO_ROOT / "scripts/build-mt6855-wifi.sh"

HEAD_BYTES = 16
HEX_BUF_SIZE = HEAD_BYTES * 3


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
        if line.startswith("#define MTK_GNSS_PROBE_"):
            lines.append(line)
    return "\n".join(lines)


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

        src = DRIVER_C.read_text(encoding="utf-8")
        defines = _extract_defines(src)
        struct_summary = _extract_c_block(src, r"struct mtk_gnss_rx_summary\s*\{")
        fn_clamp = _extract_c_block(
            src, r"static unsigned int mtk_gnss_clamp_wait_ms\b"
        )
        fn_init = _extract_c_block(
            src, r"static void mtk_gnss_rx_summary_init\b"
        )
        fn_append = _extract_c_block(
            src, r"static int mtk_gnss_rx_summary_append\b"
        )
        fn_hex = _extract_c_block(
            src, r"static int mtk_gnss_format_rx_hex\b"
        )

        cls.tmpdir = tempfile.TemporaryDirectory(prefix="gnss_probe_test_")
        c_path = Path(cls.tmpdir.name) / "gnss_probe_host.c"
        so_path = Path(cls.tmpdir.name) / "gnss_probe_host.so"

        harness = f"""
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef uint8_t u8;
typedef uint32_t u32;
typedef uint64_t u64;

{defines}
{struct_summary}
{fn_clamp}
{fn_init}
{fn_append}
{fn_hex}

unsigned int test_clamp_wait_ms(unsigned int requested_ms)
{{
    return mtk_gnss_clamp_wait_ms(requested_ms);
}}

void test_summary_init(struct mtk_gnss_rx_summary *sum)
{{
    mtk_gnss_rx_summary_init(sum);
}}

int test_summary_append(struct mtk_gnss_rx_summary *sum,
                        const uint8_t *buf, size_t len)
{{
    return mtk_gnss_rx_summary_append(sum, buf, len);
}}

int test_format_rx_hex(const struct mtk_gnss_rx_summary *sum,
                       char *out, size_t out_sz)
{{
    return mtk_gnss_format_rx_hex(sum, out, out_sz);
}}
"""
        c_path.write_text(harness, encoding="utf-8")
        subprocess.run(
            [
                cc,
                "-shared",
                "-fPIC",
                "-O2",
                "-Wall",
                "-Wextra",
                "-Werror",
                str(c_path),
                "-o",
                str(so_path),
            ],
            check=True,
        )

        lib = ctypes.CDLL(str(so_path))
        lib.test_clamp_wait_ms.argtypes = [ctypes.c_uint]
        lib.test_clamp_wait_ms.restype = ctypes.c_uint
        lib.test_summary_init.argtypes = [ctypes.POINTER(RxSummary)]
        lib.test_summary_init.restype = None
        lib.test_summary_append.argtypes = [
            ctypes.POINTER(RxSummary),
            ctypes.c_void_p,
            ctypes.c_size_t,
        ]
        lib.test_summary_append.restype = ctypes.c_int
        lib.test_format_rx_hex.argtypes = [
            ctypes.POINTER(RxSummary),
            ctypes.c_void_p,
            ctypes.c_size_t,
        ]
        lib.test_format_rx_hex.restype = ctypes.c_int
        cls.lib = lib

    @classmethod
    def tearDownClass(cls) -> None:
        if hasattr(cls, "tmpdir"):
            cls.tmpdir.cleanup()

    def test_kconfig_makefile_and_default_safe_guards(self) -> None:
        kconfig = KCONFIG.read_text(encoding="utf-8")
        makefile = MAKEFILE.read_text(encoding="utf-8")
        driver_src = DRIVER_C.read_text(encoding="utf-8")
        build_sh = BUILD_SH.read_text(encoding="utf-8")

        self.assertRegex(
            kconfig,
            r"config MTK_GNSS_STP_PROBE\s+tristate .*\s+depends on ARCH_MEDIATEK\s+default n",
        )
        self.assertIn("obj-$(CONFIG_MTK_GNSS_STP_PROBE) += mtk_gnss_stp_probe.o", makefile)
        self.assertIn('WMT_GPS_SUPPORT="${WMT_GPS_SUPPORT:-0}"', build_sh)
        self.assertIn("CFG_FUNC_GPS_SUPPORT 1", build_sh)
        self.assertIn("CFG_FUNC_GPSL5_SUPPORT 0", build_sh)
        self.assertIn("static bool power_on;", driver_src)
        self.assertIn("if (!power_on)", driver_src)

    def test_clamp_wait_ms_bounds(self) -> None:
        self.assertEqual(self.lib.test_clamp_wait_ms(0), 100)
        self.assertEqual(self.lib.test_clamp_wait_ms(1), 100)
        self.assertEqual(self.lib.test_clamp_wait_ms(99), 100)
        self.assertEqual(self.lib.test_clamp_wait_ms(100), 100)
        self.assertEqual(self.lib.test_clamp_wait_ms(2000), 2000)
        self.assertEqual(self.lib.test_clamp_wait_ms(10000), 10000)
        self.assertEqual(self.lib.test_clamp_wait_ms(10001), 10000)
        self.assertEqual(self.lib.test_clamp_wait_ms(0xFFFFFFFF), 10000)

    def test_empty_summary_and_zero_length_append(self) -> None:
        summary = RxSummary()
        summary.total_bytes = 99
        summary.chunk_count = 7
        summary.head_len = 5
        self.lib.test_summary_init(ctypes.byref(summary))

        self.assertEqual(summary.total_bytes, 0)
        self.assertEqual(summary.chunk_count, 0)
        self.assertEqual(summary.head_len, 0)

        rc = self.lib.test_summary_append(ctypes.byref(summary), None, 0)
        self.assertEqual(rc, 0)
        self.assertEqual(summary.total_bytes, 0)
        self.assertEqual(summary.chunk_count, 0)

        out = ctypes.create_string_buffer(HEX_BUF_SIZE)
        n = self.lib.test_format_rx_hex(ctypes.byref(summary), out, len(out))
        self.assertEqual(n, 4)
        self.assertEqual(out.value, b"none")

    def test_multi_chunk_accumulation_and_16_byte_cap(self) -> None:
        summary = RxSummary()
        self.lib.test_summary_init(ctypes.byref(summary))

        chunk1 = b"$PMTK000*32\r\n"  # 13 bytes
        chunk2 = b"\x00\xff\x7e\x81\xaa\xbb"  # 6 bytes (first 3 fit in head)
        chunk3 = bytes(range(100))  # 100 bytes beyond head

        b1 = ctypes.create_string_buffer(chunk1, len(chunk1))
        b2 = ctypes.create_string_buffer(chunk2, len(chunk2))
        b3 = ctypes.create_string_buffer(chunk3, len(chunk3))

        self.assertEqual(
            self.lib.test_summary_append(ctypes.byref(summary), b1, len(chunk1)), 0
        )
        self.assertEqual(summary.total_bytes, 13)
        self.assertEqual(summary.chunk_count, 1)
        self.assertEqual(summary.head_len, 13)

        self.assertEqual(
            self.lib.test_summary_append(ctypes.byref(summary), b2, len(chunk2)), 0
        )
        self.assertEqual(summary.total_bytes, 19)
        self.assertEqual(summary.chunk_count, 2)
        self.assertEqual(summary.head_len, 16)

        self.assertEqual(
            self.lib.test_summary_append(ctypes.byref(summary), b3, len(chunk3)), 0
        )
        self.assertEqual(summary.total_bytes, 119)
        self.assertEqual(summary.chunk_count, 3)
        self.assertEqual(summary.head_len, 16)

        expected_head = (chunk1 + chunk2)[:16]
        expected_hex = " ".join(f"{b:02x}" for b in expected_head).encode("ascii")

        out = ctypes.create_string_buffer(HEX_BUF_SIZE)
        n = self.lib.test_format_rx_hex(ctypes.byref(summary), out, len(out))
        self.assertEqual(n, len(expected_hex))
        self.assertEqual(out.value, expected_hex)

    def test_exact_16_bytes_hex_formatting(self) -> None:
        summary = RxSummary()
        self.lib.test_summary_init(ctypes.byref(summary))

        payload = bytes(range(16))
        buf = ctypes.create_string_buffer(payload, len(payload))
        self.assertEqual(
            self.lib.test_summary_append(ctypes.byref(summary), buf, len(payload)), 0
        )
        out = ctypes.create_string_buffer(HEX_BUF_SIZE)
        n = self.lib.test_format_rx_hex(ctypes.byref(summary), out, len(out))
        self.assertEqual(n, 47)
        self.assertEqual(
            out.value,
            b"00 01 02 03 04 05 06 07 08 09 0a 0b 0c 0d 0e 0f",
        )

    def test_error_bounds_and_overflow_saturation(self) -> None:
        summary = RxSummary()
        self.lib.test_summary_init(ctypes.byref(summary))
        dummy = ctypes.create_string_buffer(b"\xaa\xbb", 2)
        out = ctypes.create_string_buffer(HEX_BUF_SIZE)

        self.assertEqual(self.lib.test_summary_append(None, dummy, 2), -errno.EINVAL)
        self.assertEqual(
            self.lib.test_summary_append(ctypes.byref(summary), None, 2), -errno.EINVAL
        )
        self.assertEqual(
            self.lib.test_format_rx_hex(None, out, len(out)), -errno.EINVAL
        )
        self.assertEqual(
            self.lib.test_format_rx_hex(ctypes.byref(summary), None, len(out)),
            -errno.EINVAL,
        )
        self.assertEqual(
            self.lib.test_format_rx_hex(ctypes.byref(summary), out, 0), -errno.EINVAL
        )
        # "none\0" needs 5 bytes
        self.assertEqual(
            self.lib.test_format_rx_hex(ctypes.byref(summary), out, 4), -errno.ENOSPC
        )

        # 16 bytes needs 48 bytes ("xx "*15 + "xx\0")
        payload = bytes([0xAA] * 16)
        buf = ctypes.create_string_buffer(payload, len(payload))
        self.assertEqual(
            self.lib.test_summary_append(ctypes.byref(summary), buf, len(payload)), 0
        )
        self.assertEqual(
            self.lib.test_format_rx_hex(ctypes.byref(summary), out, 47), -errno.ENOSPC
        )

        # Corrupted head_len rejected
        summary.head_len = 17
        self.assertEqual(
            self.lib.test_format_rx_hex(ctypes.byref(summary), out, len(out)),
            -errno.EINVAL,
        )

        # Overflow saturation on total_bytes
        self.lib.test_summary_init(ctypes.byref(summary))
        summary.total_bytes = (1 << 64) - 3
        self.assertEqual(
            self.lib.test_summary_append(ctypes.byref(summary), buf, 5), 0
        )
        self.assertEqual(summary.total_bytes, (1 << 64) - 1)


if __name__ == "__main__":
    unittest.main()
