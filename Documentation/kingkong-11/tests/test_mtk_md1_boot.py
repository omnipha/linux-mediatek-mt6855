#!/usr/bin/env python3
"""Host unit tests for MT6855 MD1 boot / CCIF HS1 driver constants and tag parsing."""

import pathlib
import struct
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
        self.assertIn("0x5443000cU", src)
        self.assertIn("0x0b160001U", src)
        self.assertIn("BIT(26)", src)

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
        for op in (
            "devm_kzalloc",
            "of_iomap",
            "check_md_regulators",
            "ensure_md1_power_and_clocks",
            "reset_ccif_and_write_nbrt",
            "release_md1_and_verify_hs1",
        ):
            self.assertLess(guard_pos, probe_body.find(op))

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
