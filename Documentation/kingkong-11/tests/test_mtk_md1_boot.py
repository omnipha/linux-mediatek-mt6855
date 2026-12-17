#!/usr/bin/env python3
"""Host unit tests for MT6855 MD1 boot / CCIF HS1 driver constants and tag parsing."""

import pathlib
import re
import shutil
import struct
import subprocess
import tempfile
import unittest

REPO = pathlib.Path(__file__).resolve().parents[3]
DRV = REPO / "drivers/soc/mediatek/mtk-md1-boot.c"


def parse_nc_smem_0d(buf: bytes):
    """Mirror parse_lk_smem_0d() tag walk over LK ccci_tag_mem buffer."""
    pos = 0
    for _ in range(64):
        if pos + 76 > len(buf):
            return None
        name = buf[pos : pos + 64].split(b"\x00", 1)[0].decode("ascii", errors="replace")
        doff, dsz, noff = struct.unpack_from("<III", buf, pos + 64)
        if doff + dsz > len(buf) or noff > len(buf):
            return None
        if name == "nc_smem_layout":
            for off in range(doff, doff + (dsz // 40) * 40, 40):
                _ap_phy, _ap_vir, uid, _ap_off, size, _flags, valid, md_off = struct.unpack_from(
                    "<QQIIIIII", buf, off
                )
                if uid == 0x0D and valid:
                    return (0x40000000 + md_off, size)
            return None
        if noff <= pos:
            return None
        pos = noff
    return None


def is_hs1_header(words):
    """Mirror is_hs1_header(): data[1] == 0 and reserved == 0x5555ffff."""
    return len(words) >= 4 and words[1] == 0 and words[3] == 0x5555FFFF


class TestMtkMd1Boot(unittest.TestCase):
    def test_kconfig_and_driver_constants(self):
        src = DRV.read_text()
        self.assertIn("0xc2000505U", src)
        self.assertIn("0x7274626eU", src)
        self.assertIn("0x5555ffffU", src)
        self.assertIn("0x54430007U", src)
        self.assertIn("0x5443000cU", src)
        self.assertIn("0x5443000fU", src)
        self.assertIn("0x54430012U", src)
        self.assertIn("0x53310000U", src)
        self.assertIn("0x533100ffU", src)
        self.assertIn("0x0b160001U", src)
        self.assertIn("BIT(26)", src)
        self.assertIn("0xc64", src)
        self.assertIn("0xc68", src)
        self.assertIn("(BIT(16) | BIT(17))", src)
        self.assertIn("0x020", src)
        self.assertIn("0x024", src)

    def test_allow_md1_release_guard_and_kconfig_default_n(self):
        src = DRV.read_text()
        kcfg = (REPO / "drivers/soc/mediatek/Kconfig").read_text()
        self.assertIn("config MTK_MD1_BOOT", kcfg)
        kcfg_block = kcfg.split("config MTK_MD1_BOOT", 1)[1].split("endmenu", 1)[0]
        self.assertIn("\tdefault n\n", kcfg_block)

        self.assertIn("static bool allow_md1_release;", src)
        self.assertIn("module_param(allow_md1_release, bool, 0444);", src)
        probe_body = src.split("mtk_md1_boot_probe(struct platform_device *pdev)", 1)[1]
        guard_pos = probe_body.find("if (!allow_md1_release)")
        self.assertGreater(guard_pos, -1)
        self.assertIn("return -EPERM;", probe_body[guard_pos : guard_pos + 300])
        ordered_ops = (
            "devm_kzalloc",
            "of_iomap",
            "check_md_regulators",
            "unmask_ccif_clocks",
            "request_irq",
            "reset_ccif_and_write_nbrt",
            "md_start_platform_and_power_off",
            "ensure_md1_power_and_clocks",
            "release_md1_and_verify_hs1",
        )
        prev = guard_pos
        for op in ordered_ops:
            pos = probe_body.find(op)
            self.assertGreater(pos, guard_pos, f"{op} must follow guard")
            self.assertGreater(pos, prev, f"{op} out of release sequence order")
            prev = pos

    def test_c_boot_status_helpers(self):
        src = DRV.read_text()
        macros = "\n".join(
            line
            for line in src.splitlines()
            if line.startswith("#define MD_BOOT_STATUS_")
        )
        m = re.search(
            r"(enum mtk_md1_boot_status_class \{.*?return \"HS0 bootrom fail\";\n\t\}\n\})",
            src,
            re.S,
        )
        self.assertIsNotNone(m, "Failed to extract boot status helper block")
        cc = shutil.which("clang") or shutil.which("gcc") or shutil.which("cc")
        self.assertIsNotNone(cc, "Need a host C compiler to execute C helpers")

        harness = f"""
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
typedef uint32_t u32;
{macros}
{m.group(1)}
int main(void) {{
    u32 exp97 = mtk_md1_expected_boot_status(0x1899, 0);
    assert(exp97 == 0x5443000cU);
    assert(mtk_md1_expected_boot_status(6295, 0) == 0x54430007U);
    assert(mtk_md1_expected_boot_status(6295, 1) == 0x5443000cU);
    assert(mtk_md1_expected_boot_status(6298, 0) == 0x5443000cU);
    assert(mtk_md1_expected_boot_status(6298, 1) == 0x5443000fU);
    assert(mtk_md1_expected_boot_status(6299, 0) == 0x54430012U);

    assert(mtk_md1_classify_boot_status(0x5443000cU, 0, exp97) == MD1_STATUS_EXPECTED_POST_BROM);
    assert(mtk_md1_classify_boot_status(0x53310000U, 0, exp97) == MD1_STATUS_S1_PROGRESS);
    assert(mtk_md1_classify_boot_status(0x533100ffU, 0, exp97) == MD1_STATUS_S1_PROGRESS);
    assert(mtk_md1_classify_boot_status(0x53310100U, 0, exp97) == MD1_STATUS_BROM_FAIL);
    assert(mtk_md1_classify_boot_status(0x54430007U, 0, exp97) == MD1_STATUS_BROM_FAIL);
    assert(mtk_md1_classify_boot_status(0x53320000U, 0, exp97) == MD1_STATUS_BROM_FAIL);
    assert(mtk_md1_classify_boot_status(0U, 0U, exp97) == MD1_STATUS_POWERON_FAIL);
    assert(mtk_md1_classify_boot_status(0U, 1U, exp97) == MD1_STATUS_ZERO_WITH_SRAM);
    assert(mtk_md1_boot_status_desc(MD1_STATUS_EXPECTED_POST_BROM)[0] != '\\0');
    assert(mtk_md1_boot_status_desc(MD1_STATUS_S1_PROGRESS)[0] != '\\0');
    assert(mtk_md1_boot_status_desc(MD1_STATUS_ZERO_WITH_SRAM)[0] != '\\0');
    assert(mtk_md1_boot_status_desc(MD1_STATUS_POWERON_FAIL)[0] != '\\0');
    assert(mtk_md1_boot_status_desc(MD1_STATUS_BROM_FAIL)[0] != '\\0');
    return 0;
}}
"""
        with tempfile.TemporaryDirectory() as td:
            c_path = pathlib.Path(td) / "test_helpers.c"
            bin_path = pathlib.Path(td) / "test_helpers"
            c_path.write_text(harness)
            subprocess.run([cc, "-Wall", "-Wextra", "-Werror", str(c_path), "-o", str(bin_path)], check=True)
            subprocess.run([str(bin_path)], check=True)

    def test_parse_nc_smem_0d_valid(self):
        buf = bytearray(512)
        struct.pack_into("<64sIII", buf, 0, b"udc_en", 76, 4, 80)
        struct.pack_into("<I", buf, 76, 0)
        struct.pack_into("<64sIII", buf, 80, b"nc_smem_layout", 156, 80, 236)
        struct.pack_into("<QQIIIIII", buf, 156, 0x8E000000, 0, 0x1F, 0, 0x10000, 0, 1, 0)
        struct.pack_into("<QQIIIIII", buf, 196, 0x8E010800, 0, 0x0D, 0x10800, 0x3800, 0, 1, 0x10800)
        self.assertEqual(parse_nc_smem_0d(bytes(buf)), (0x40010800, 0x3800))

    def test_hs1_header_matcher(self):
        self.assertTrue(is_hs1_header([0x00000001, 0x00000000, 0x00000000, 0x5555FFFF]))
        self.assertFalse(is_hs1_header([0x00000001, 0x000000AC, 0x0000000F, 0x5555FFFF]))
        self.assertFalse(is_hs1_header([0x00000001, 0x00000000, 0x00000000, 0x12345678]))

    def test_modem_info_v2_raw_le(self):
        raw = bytes.fromhex(
            "00006fbf00000000 c017000000000000 03000000 1b000000 01000000"
        )
        addr, sz, ver, num, bm = struct.unpack("<QQIII", raw)
        self.assertEqual((addr, sz, ver, num, bm), (0xBF6F0000, 0x17C0, 3, 27, 1))


if __name__ == "__main__":
    unittest.main()
