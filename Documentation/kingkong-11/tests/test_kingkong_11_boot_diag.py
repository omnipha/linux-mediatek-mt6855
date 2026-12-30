#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
"""Unit tests for kingkong-11-pstore-archive and kingkong-11-boot-diag (#119)."""

import datetime as dt
import importlib.machinery
import importlib.util
import json
from pathlib import Path
import struct
import tempfile
import unittest

REPO_ROOT = Path(__file__).resolve().parents[3]
PSTORE_ARCHIVE_PATH = REPO_ROOT / "Documentation/kingkong-11/kingkong-11-pstore-archive"
BOOT_DIAG_PATH = REPO_ROOT / "Documentation/kingkong-11/kingkong-11-boot-diag"


def load_script(name: str, path: Path):
    loader = importlib.machinery.SourceFileLoader(name, str(path))
    spec = importlib.util.spec_from_loader(name, loader)
    mod = importlib.util.module_from_spec(spec)
    loader.exec_module(mod)
    return mod


pstore_mod = load_script("kingkong_11_pstore_archive", PSTORE_ARCHIVE_PATH)
diag_mod = load_script("kingkong_11_boot_diag", BOOT_DIAG_PATH)


class PstoreArchiveTests(unittest.TestCase):
    def test_empty_pstore(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = Path(tmp)
            ps = t / "pstore"
            ps.mkdir()
            bid = t / "boot_id"
            bid.write_text("boot-a\n")
            res = pstore_mod.archive_pstore(ps, t / "archive", bid)
            self.assertFalse(res["archived"])
            self.assertEqual(res["reason"], "empty")

    def test_two_boots_do_not_overwrite_and_highlight(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = Path(tmp)
            ps = t / "pstore"
            ps.mkdir()
            arch = t / "archive"
            bid = t / "boot_id"

            (ps / "dmesg-ramoops-0").write_text(
                "Oops#1 Part1\n"
                "[10.0] Internal error: synchronous external abort: 0000000096000010 [#1] SMP\n"
                "[10.1] pc : pmif_spmi_read_cmd+0x170/0x48c\n"
                "[10.2] Kernel panic - not syncing: Asynchronous SError Interrupt\n"
            )
            bid.write_text("boot-1\n")
            r1 = pstore_mod.archive_pstore(
                ps, arch, bid, now=dt.datetime(2026, 12, 29, 23, 6, 0, tzinfo=dt.timezone.utc)
            )
            self.assertTrue(r1["archived"])
            self.assertTrue(r1["has_dmesg"])

            (ps / "dmesg-ramoops-0").write_text("Panic#2 Part1\n[20.0] SError Interrupt on CPU5\n")
            bid.write_text("boot-2\n")
            r2 = pstore_mod.archive_pstore(
                ps, arch, bid, now=dt.datetime(2026, 12, 30, 5, 0, 0, tzinfo=dt.timezone.utc)
            )
            self.assertTrue(r2["archived"])
            self.assertNotEqual(r1["dest"], r2["dest"])
            self.assertEqual(len(list(arch.iterdir())), 2)

            m1 = json.loads((Path(r1["dest"]) / "manifest.json").read_text())
            self.assertEqual(m1["entries"][0]["first_line"], "Oops#1 Part1")
            self.assertTrue(any("pmif_spmi_read_cmd" in h for h in m1["entries"][0]["highlights"]))
            self.assertTrue((Path(r1["dest"]) / "SHA256SUMS").is_file())

    def test_prunes_oldest_archives(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = Path(tmp)
            ps = t / "pstore"
            ps.mkdir()
            arch = t / "archive"
            bid = t / "boot_id"
            (ps / "console-ramoops-0").write_text("x" * 100)
            for i in range(4):
                bid.write_text(f"boot-{i}\n")
                pstore_mod.archive_pstore(
                    ps,
                    arch,
                    bid,
                    max_archives=2,
                    now=dt.datetime(2026, 12, 29, i, 0, 0, tzinfo=dt.timezone.utc),
                )
            remaining = sorted(p.name for p in arch.iterdir() if p.is_dir())
            self.assertEqual(len(remaining), 2)


class BootDiagTests(unittest.TestCase):
    def test_parse_wdt_status_decodes_bit27(self):
        with tempfile.TemporaryDirectory() as tmp:
            p = Path(tmp) / "status"
            p.write_text(
                "boot_wdt_sta:     0x00000000\n"
                "boot_nonrst_reg:  0x00000000\n"
                "boot_nonrst_reg2: 0x48002006\n"
                "bootstatus:       0x00000000\n"
            )
            out = diag_mod.parse_wdt_status(p)
            self.assertEqual(out["boot_nonrst_reg2_bit27"], 1)
            self.assertEqual(out["boot_nonrst_reg2_mode_nibble"], "0x6")

    def test_refuses_unsafe_mt6685_regmap(self):
        res = diag_mod.read_mt6363_raw(Path("/sys/kernel/debug/regmap/0-09/registers"))
        self.assertEqual(res["error"], "refused_unsafe_0_09")

    def test_bounded_mt6363_raw_read(self):
        with tempfile.TemporaryDirectory() as tmp:
            p = Path(tmp) / "0-04-registers"
            lines = [f"{i:04x}: {i & 0xff:02x}\n" for i in range(0x200)]
            p.write_text("".join(lines))
            res = diag_mod.read_mt6363_raw(p)
            self.assertNotIn("error", res)
            self.assertEqual(len(res["ranges"]["0x0000_0x003f"]), 0x40 * 2)
            self.assertEqual(len(res["ranges"]["0x0130_0x014f"]), 0x20 * 2)
            self.assertTrue(res["ranges"]["0x0130_0x014f"].startswith("3031"))

    def test_parse_dt_chosen_and_alerts_and_jsonl_cap(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = Path(tmp)
            chosen = t / "chosen"
            chosen.mkdir()
            (chosen / "atag,boot").write_bytes(struct.pack("<4I", 0x10, 0x41000802, 0x0, 0x2))
            (chosen / "mrdump,ddr_rsv").write_bytes(b"yes\x00")
            dt_info = diag_mod.parse_dt_chosen(chosen)
            self.assertEqual(dt_info["atag_boot"]["bootmode"], "0x0")
            self.assertEqual(dt_info["atag_boot"]["boottype"], "0x2")
            self.assertEqual(dt_info["mrdump,ddr_rsv"], "yes")

            rec = {
                "mtk_wdt": {"boot_wdt_sta": "0x00000001", "boot_nonrst_reg": "0x0", "bootstatus": "0x0"},
                "pstore_archive": {"current_boot_archived": True, "has_dmesg": True},
                "pmif_regs": {"IRQ_FLAG_0": "0x00000004", "WDT_FLAG_0": "0x0", "mpu_nonzero": {}},
            }
            alerts = diag_mod.has_alert_flags(rec)
            self.assertIn("boot_wdt_sta=0x00000001", alerts)
            self.assertIn("pstore_dmesg_archived", alerts)
            self.assertIn("pmif_IRQ_FLAG_0=0x00000004", alerts)

            log = t / "boot-diag.log"
            for i in range(5):
                diag_mod.append_jsonl_bounded(log, {"n": i}, max_lines=3)
            rows = [json.loads(line)["n"] for line in log.read_text().splitlines()]
            self.assertEqual(rows, [2, 3, 4])


if __name__ == "__main__":
    unittest.main()
