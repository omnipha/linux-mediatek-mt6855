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

    def test_reason_classification_and_run_fallback(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = Path(tmp)
            ps = t / "pstore"
            ps.mkdir()
            run_ps = t / "run_pstore"
            run_ps.mkdir()
            arch = t / "archive"
            bid = t / "boot_id"
            bid.write_text("00000000-0000-0000-0000-000000000010\n")

            # Non-ramoops files in /run/pstore must be ignored.
            (run_ps / "live-dmesg.txt").write_text("boot log")
            (run_ps / "root-mount.log").write_text("mount ok")
            empty_res = pstore_mod.archive_pstore(ps, arch, bid, run_pstore_dir=run_ps)
            self.assertFalse(empty_res["archived"])

            # Shutdown-only record in /run/pstore fallback is archived without crash flag.
            (run_ps / "dmesg-ramoops-0").write_text("Shutdown#1 Part1\n[12.0] reboot: Restarting system\n")
            res_sd = pstore_mod.archive_pstore(
                ps, arch, bid, run_pstore_dir=run_ps,
                now=dt.datetime(2026, 12, 30, 9, 0, 0, tzinfo=dt.timezone.utc),
            )
            self.assertTrue(res_sd["archived"])
            self.assertEqual(res_sd["pstore_source"], "run_fallback")
            self.assertTrue(res_sd["has_shutdown_dmesg"])
            self.assertFalse(res_sd["has_crash_dmesg"])
            self.assertEqual(res_sd["dmesg_reasons"], ["Shutdown"])
            self.assertTrue(any("Restarting system" in h for h in res_sd["entries"][0]["highlights"]))

            # Emergency# crash record is flagged as crash.
            (ps / "dmesg-ramoops-0").write_text(
                "Emergency#1 Part1\n[30.0] pmif_diag sta=0x1\n[30.1] synchronous external abort\n"
            )
            bid.write_text("00000000-0000-0000-0000-000000000011\n")
            res_em = pstore_mod.archive_pstore(
                ps, arch, bid, run_pstore_dir=run_ps,
                now=dt.datetime(2026, 12, 30, 10, 0, 0, tzinfo=dt.timezone.utc),
            )
            self.assertEqual(res_em["pstore_source"], "sysfs")
            self.assertTrue(res_em["has_crash_dmesg"])
            self.assertFalse(res_em["has_shutdown_dmesg"])
            self.assertEqual(res_em["dmesg_reasons"], ["Emergency"])
            self.assertTrue(any("pmif_diag" in h for h in res_em["entries"][0]["highlights"]))
            self.assertTrue(any("synchronous external abort" in h for h in res_em["entries"][0]["highlights"]))


class BootDiagTests(unittest.TestCase):
    def test_parse_wdt_status_decodes_bit27_and_flags(self):
        with tempfile.TemporaryDirectory() as tmp:
            p = Path(tmp) / "status"
            p.write_text(
                "boot_wdt_sta:     0x80010000\n"
                "boot_nonrst_reg:  0x00000000\n"
                "boot_nonrst_reg2: 0x48002006\n"
                "bootstatus:       0x00000021\n"
                "live_wdt_sta:     0x00000000\n"
            )
            out = diag_mod.parse_wdt_status(p)
            self.assertEqual(out["boot_nonrst_reg2_bit27"], 1)
            self.assertEqual(out["boot_nonrst_reg2_mode_nibble"], "0x6")
            self.assertEqual(out["boot_nonrst_reg2_mode_note"], "ddr_reserve")
            self.assertEqual(out["boot_wdt_sta_flags"], ["HW_WDT_RST", "THERMAL_RST"])
            self.assertEqual(out["bootstatus_flags"], ["WDIOF_OVERHEAT", "WDIOF_CARDRESET"])
            self.assertEqual(out["live_wdt_sta_flags"], [])

    def test_refuses_unsafe_mt6685_regmap(self):
        res = diag_mod.read_mt6363_raw(Path("/sys/kernel/debug/regmap/0-09/registers"))
        self.assertEqual(res["error"], "refused_unsafe_0_09")

    def test_bounded_mt6363_raw_read_and_confirmed_decode(self):
        with tempfile.TemporaryDirectory() as tmp:
            p = Path(tmp) / "0-04-registers"
            vals = {i: 0 for i in range(0x200)}
            vals[0x0008] = 0x40
            vals[0x0009] = 0x63
            vals[0x000A] = 0x30
            vals[0x000B] = 0x63
            vals[0x001E] = 0x1E
            vals[0x0136] = 0x02
            p.write_text("".join(f"{i:04x}: {vals[i]:02x}\n" for i in range(0x200)))
            res = diag_mod.read_mt6363_raw(p)
            self.assertNotIn("error", res)
            self.assertEqual(len(res["ranges"]["0x0000_0x003f"]), 0x40 * 2)
            self.assertEqual(len(res["ranges"]["0x0130_0x014f"]), 0x20 * 2)
            self.assertEqual(res["decoded_confirmed"]["swcid"], "0x6340")
            self.assertEqual(res["decoded_confirmed"]["hwcid"], "0x6330")
            self.assertEqual(res["decoded_confirmed"]["topstatus"], "0x1e")
            self.assertEqual(res["decoded_confirmed"]["topstatus_bits"]["pwrkey_deb_bit1"], 1)
            self.assertEqual(res["unconfirmed_nonzero"], {"0x0136": "0x02"})

    def test_legacy_archive_name_does_not_shadow_newer_archive(self):
        with tempfile.TemporaryDirectory() as tmp:
            arch = Path(tmp) / "pstore-archive"
            # Legacy manual dir starts with '4' (> '2') and has no manifest.json.
            legacy = arch / "416ba9a0000000000000000000000000-20261229T2205Z"
            legacy.mkdir(parents=True)
            (legacy / "dmesg-ramoops-0").write_text("Oops#1 Part1\n")

            cur_bid = "deadbeef-0000-0000-0000-000000000001"
            newer = arch / f"20261231T010203Z-{cur_bid}"
            newer.mkdir(parents=True)
            (newer / "dmesg-ramoops-0").write_text("Panic#1 Part1\n")
            (newer / "manifest.json").write_text(json.dumps({
                "boot_id": cur_bid,
                "ts_utc": "20261231T010203Z",
                "has_dmesg": True,
                "has_crash_dmesg": True,
                "has_shutdown_dmesg": False,
                "dmesg_reasons": ["Panic"],
                "pstore_source": "sysfs",
                "entries": [{"name": "dmesg-ramoops-0", "size": 14, "dmesg_reason": "Panic", "first_line": "Panic#1 Part1"}],
            }))

            summary = diag_mod.latest_pstore_archive(arch, cur_bid)
            self.assertEqual(summary["count"], 2)
            self.assertEqual(summary["latest"], newer.name)
            self.assertTrue(summary["current_boot_archived"])
            self.assertTrue(summary["has_crash_dmesg"])
            self.assertEqual(summary["dmesg_reasons"], ["Panic"])

            alerts = diag_mod.has_alert_flags({"pstore_archive": summary})
            self.assertIn("pstore_crash_dmesg_archived", alerts)

    def test_prev_boot_classification_privacy_and_clean_shutdown_suppression(self):
        def fake_abrupt_cmd(argv, timeout_s):
            if "--list-boots" in argv:
                return 0, " -1 aabbccdd000000000000000000000099 Wed 2026-12-30 04:00:00 CET Wed 2026-12-30 05:00:00 CET\n"
            if "-n" in argv:
                return 0, "2026-12-30T05:00:00+01:00 host kernel: Drop Gratuitous ARP from [00:11:22:33:44:55] [10:0:0:1]\n"
            if any(a.startswith("--grep=") for a in argv):
                return 0, (
                    "Dec 30 04:00:01 h kernel: initcall fserror_init+0x0/0x20 returned 0\n"
                    "Dec 30 04:30:00 h kernel: spmi spmi-0: failed to wait for SWINF_IDLE\n"
                    "Dec 30 04:30:00 h kernel: mt6363-keys: failed to read TOPSTATUS: -110\n"
                )
            return -1, ""

        prev = diag_mod.read_prev_boot_summary(use_journalctl=True, run_cmd=fake_abrupt_cmd)
        self.assertEqual(prev["boot_id_prefix"], "aabbccdd")
        self.assertFalse(prev["clean_shutdown"])
        self.assertEqual(prev["end_class"], "abrupt_end")
        self.assertEqual(prev["last_entry_iso"], "2026-12-30T05:00:00+01:00")
        self.assertEqual(prev["fault_counts"], {"swinf_idle": 1, "topstatus_err": 1})
        serialized = json.dumps(prev)
        self.assertNotIn("00:11:22:33:44:55", serialized)
        self.assertNotIn("aabbccdd000000000000000000000099", serialized)

        alerts = diag_mod.has_alert_flags({
            "mtk_wdt": {"live_wdt_sta": "0x00000001"},
            "expdb_offset0": {"has_aee0dead": True},
            "pstore_live": {"fs": {"count": 1}},
            "prev_boot": prev,
        })
        self.assertIn("prev_boot_abrupt", alerts)
        self.assertIn("prev_boot_fault:swinf_idle=1", alerts)
        self.assertIn("prev_boot_fault:topstatus_err=1", alerts)
        self.assertIn("live_wdt_sta=0x00000001", alerts)
        self.assertIn("expdb_aee0dead_unconsumed", alerts)
        self.assertIn("pstore_fs_unarchived", alerts)

        # Clean reboot with Shutdown# dmesg must not raise crash/unexpected alert.
        clean_alerts = diag_mod.has_alert_flags({
            "prev_boot": {"clean_shutdown": True, "end_class": "clean_shutdown", "fault_counts": {}},
            "pstore_archive": {
                "current_boot_archived": True,
                "has_dmesg": True,
                "has_crash_dmesg": False,
                "has_shutdown_dmesg": True,
            },
        })
        self.assertEqual(clean_alerts, [])

    def test_parse_dt_chosen_ramoops_params_and_alerts_and_jsonl_cap(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = Path(tmp)
            chosen = t / "chosen"
            chosen.mkdir()
            (chosen / "atag,boot").write_bytes(struct.pack("<4I", 0x10, 0x41000802, 0x0, 0x2))
            (chosen / "mrdump,ddr_rsv").write_bytes(b"yes\x00")
            (chosen / "mrdump,lk").write_bytes(b"MRDUMP11\x00")
            (chosen / "mrdump,cblock").write_bytes(b"\x48\x08\x20\x00")
            (chosen / "log_store").write_bytes(b"\x00\xdf\x11\x00")
            (chosen / "ram_console").write_bytes(b"\x00\xd0\x11\x00")
            # Sensitive properties must never be returned.
            (chosen / "atag,chipid").write_bytes(b"SECRETCHIP")
            (chosen / "kaslr-seed").write_bytes(b"SECRETSEED")
            dt_info = diag_mod.parse_dt_chosen(chosen)
            self.assertEqual(dt_info["atag_boot"]["bootmode"], "0x0")
            self.assertEqual(dt_info["atag_boot"]["boottype"], "0x2")
            self.assertEqual(dt_info["mrdump,ddr_rsv"], "yes")
            self.assertEqual(dt_info["mrdump,lk"], "MRDUMP11")
            self.assertEqual(dt_info["mrdump,cblock"], "48082000")
            self.assertNotIn("atag,chipid", dt_info)
            self.assertNotIn("kaslr-seed", dt_info)

            cmdline = t / "cmdline"
            cmdline.write_text("ramoops.console_size=0x40000 ramoops.console_size=0x80000 ramoops.max_reason=4\n")
            cmd_info = diag_mod.parse_cmdline_diag(cmdline)
            self.assertTrue(cmd_info["cmdline_duplicate_ramoops"])

            rp_dir = t / "ramoops_params"
            rp_dir.mkdir()
            for k, v in (
                ("mem_size", "917504"),
                ("console_size", "524288"),
                ("pmsg_size", "131072"),
                ("ftrace_size", "0"),
                ("record_size", "65536"),
                ("max_reason", "4"),
            ):
                (rp_dir / k).write_text(v + "\n")
            ps_dir = t / "pstore_params"
            ps_dir.mkdir()
            (ps_dir / "backend").write_text("ramoops\n")
            params = diag_mod.read_ramoops_pstore_params(rp_dir, ps_dir)
            self.assertEqual(params["ramoops"]["dmesg_zone_count"], 4)
            self.assertEqual(params["pstore"]["backend"], "ramoops")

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
