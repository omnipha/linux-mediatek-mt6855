#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
"""Unit tests for kingkong-11-soak-monitor (#119)."""

import datetime as dt
import importlib.machinery
import importlib.util
import json
import os
from pathlib import Path
import tempfile
import unittest

REPO_ROOT = Path(__file__).resolve().parents[3]
MONITOR_PATH = REPO_ROOT / "Documentation/kingkong-11/kingkong-11-soak-monitor"


def load_monitor():
    loader = importlib.machinery.SourceFileLoader("kingkong_11_soak_monitor", str(MONITOR_PATH))
    spec = importlib.util.spec_from_loader("kingkong_11_soak_monitor", loader)
    mod = importlib.util.module_from_spec(spec)
    loader.exec_module(mod)
    return mod


mon = load_monitor()


def make_fixture(root: Path, *, boot_id: str = "c0ec119f-0000-0000-0000-000000000001", bootstatus: str = "0"):
    (root / "boot_id").write_text(boot_id + "\n")
    (root / "uptime").write_text("1234.56 8000.00\n")

    wdt = root / "wdt"
    wdt.mkdir(exist_ok=True)
    (wdt / "bootstatus").write_text(bootstatus + "\n")
    (wdt / "state").write_text("active\n")
    (wdt / "timeleft").write_text("55\n")
    wdt_dbg = root / "mtk-wdt-status"
    wdt_dbg.write_text(
        "boot_wdt_sta:     0x00000000\n"
        "boot_nonrst_reg:  0x00000000\n"
        "boot_nonrst_reg2: 0x40002000\n"
        "bootstatus:       0x00000000\n"
        "live_wdt_sta:     0x00000000\n"
    )

    wwan_stats = root / "wwan0" / "statistics"
    wwan_stats.mkdir(parents=True, exist_ok=True)
    (root / "wwan0" / "operstate").write_text("unknown\n")
    (wwan_stats / "rx_bytes").write_text("2507089\n")
    (wwan_stats / "tx_bytes").write_text("37052\n")
    (wwan_stats / "rx_errors").write_text("0\n")
    (wwan_stats / "tx_errors").write_text("0\n")

    pfs = root / "pstore_fs"
    pfs.mkdir(exist_ok=True)
    psys = root / "pstore_systemd"
    psys.mkdir(exist_ok=True)
    for idx in range(3):
        f = psys / f"entry-{idx}"
        f.write_text("x")
        os.utime(f, (1767049500, 1767049500))

    diag = root / "boot-diag.log"
    diag.write_text(
        json.dumps({"boot_id": boot_id, "alerts": [], "prev_boot": {"end_class": "clean_shutdown"}}) + "\n"
    )

    return mon.parse_args(
        [
            "--log-path", str(root / "soak-monitor.log"),
            "--alert-path", str(root / "soak-monitor-alerts.log"),
            "--state-path", str(root / "soak-monitor-state.json"),
            "--lock-path", str(root / "soak-monitor.lock"),
            "--boot-id-path", str(root / "boot_id"),
            "--uptime-path", str(root / "uptime"),
            "--wdt-dir", str(wdt),
            "--wdt-debugfs-path", str(wdt_dbg),
            "--wwan-dir", str(root / "wwan0"),
            "--pstore-fs-dir", str(pfs),
            "--pstore-systemd-dir", str(psys),
            "--boot-diag-log", str(diag),
        ]
    )


def fake_cmd_healthy(argv, timeout_s):
    if argv[:2] == ["systemctl", "--failed"]:
        return 0, ""
    if argv[:2] == ["mmcli", "-L"]:
        return 0, json.dumps({"modem-list": ["/org/freedesktop/ModemManager1/Modem/0"]})
    if argv[0] == "gdbus" and argv[-1] == "State":
        return 0, "(<11>,)\n"
    if argv[0] == "gdbus" and argv[-1] == "RegistrationState":
        return 0, "(<uint32 1>,)\n"
    return -1, ""


def fake_cmd_modem_busy(argv, timeout_s):
    if argv[:2] == ["systemctl", "--failed"]:
        return 0, "failed.service loaded failed failed dummy\n"
    return -1, ""


class SoakMonitorTests(unittest.TestCase):
    def test_baseline_and_clean_second_sample_with_rx_increase(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = Path(tmp)
            args = make_fixture(t)
            s1 = mon.run_once(
                args,
                now=dt.datetime(2026, 12, 30, 7, 30, 0, tzinfo=dt.timezone.utc),
                run_cmd=fake_cmd_healthy,
            )
            self.assertEqual(s1["boot_id"], "c0ec119f")
            self.assertFalse(s1["reset_detected"])
            self.assertEqual(s1["alert_reasons"], [])
            self.assertEqual(s1["pstore_fs_count"], 0)
            self.assertEqual(s1["pstore_systemd_count"], 3)
            self.assertEqual(s1["boot_diag_alerts"], 0)
            self.assertTrue(s1["mm_ok"])
            self.assertEqual(s1["mm_modems"], 1)
            self.assertEqual(s1["mm_reg_state"], 1)
            self.assertTrue(s1["mm_registered"])
            self.assertFalse((t / "soak-monitor-alerts.log").exists())

            # Second sample on same boot with higher wwan0 rx_bytes.
            (t / "uptime").write_text("2134.10 14000.00\n")
            (t / "wwan0" / "statistics" / "rx_bytes").write_text("2508000\n")
            s2 = mon.run_once(
                args,
                now=dt.datetime(2026, 12, 30, 7, 45, 0, tzinfo=dt.timezone.utc),
                run_cmd=fake_cmd_healthy,
            )
            self.assertFalse(s2["reset_detected"])
            self.assertEqual(s2["alert_reasons"], [])
            self.assertEqual(s2["prev_boot_id"], "c0ec119f")
            self.assertEqual(s2["wwan0_rx_bytes"], 2508000)

            log_lines = (t / "soak-monitor.log").read_text().splitlines()
            self.assertEqual(len(log_lines), 2)
            self.assertIn("reset_detected=false", log_lines[1])
            self.assertNotIn("c0ec119f-0000-0000-0000-000000000001", "\n".join(log_lines))
            self.assertNotIn("SOAK_ALERT", "\n".join(log_lines))

    def test_reset_detected_emits_loud_alert_marker(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = Path(tmp)
            args = make_fixture(t, boot_id="c0ec119f-0000-0000-0000-000000000000")
            mon.run_once(args, now=dt.datetime(2026, 12, 30, 7, 30, 0, tzinfo=dt.timezone.utc), run_cmd=fake_cmd_healthy)

            # Simulate unexpected reset with new boot_id, non-zero bootstatus, and boot-diag alert.
            (t / "boot_id").write_text("deadbeef-1111-2222-3333-444444444444\n")
            (t / "wdt" / "bootstatus").write_text("32\n")
            (t / "mtk-wdt-status").write_text(
                "boot_wdt_sta:     0x80000000\n"
                "boot_nonrst_reg:  0x00000000\n"
                "boot_nonrst_reg2: 0x48002000\n"
                "bootstatus:       0x00000020\n"
                "live_wdt_sta:     0x00000002\n"
            )
            (t / "boot-diag.log").write_text(
                json.dumps({
                    "boot_id": "deadbeef-1111-2222-3333-444444444444",
                    "alerts": ["boot_wdt_sta=0x80000000", "prev_boot_abrupt"],
                    "prev_boot": {"end_class": "abrupt_end"},
                }) + "\n"
            )
            s2 = mon.run_once(
                args,
                now=dt.datetime(2026, 12, 30, 7, 45, 0, tzinfo=dt.timezone.utc),
                run_cmd=fake_cmd_healthy,
            )
            self.assertTrue(s2["reset_detected"])
            self.assertIn("reset_detected", s2["alert_reasons"])
            self.assertIn("wdt_bootstatus_nonzero(32)", s2["alert_reasons"])
            self.assertIn("wdt_sta_nonzero(0x80000000)", s2["alert_reasons"])
            self.assertIn("wdt_live_sta_nonzero(0x00000002)", s2["alert_reasons"])
            self.assertIn("boot_diag_alerts(2)", s2["alert_reasons"])
            self.assertEqual(s2["boot_diag_match"], "true")
            self.assertEqual(s2["boot_diag_prev_end"], "abrupt_end")

            alert_lines = (t / "soak-monitor-alerts.log").read_text().splitlines()
            self.assertEqual(len(alert_lines), 1)
            self.assertTrue(alert_lines[0].startswith("SOAK_ALERT "))
            self.assertIn("boot_id=deadbeef", alert_lines[0])
            self.assertIn("prev_boot_id=c0ec119f", alert_lines[0])
            self.assertIn("wdt_sta=0x80000000", alert_lines[0])
            self.assertIn("wdt_nonrst2=0x48002000", alert_lines[0])
            self.assertIn("wdt_live_sta=0x00000002", alert_lines[0])
            self.assertIn("boot_diag_codes=boot_wdt_sta_0x80000000,prev_boot_abrupt", alert_lines[0])
            self.assertIn("boot_diag_prev_end=abrupt_end", alert_lines[0])
            self.assertNotIn("444444444444", alert_lines[0])

    def test_new_pstore_entry_by_fs_count_or_systemd_mtime_triggers_alert(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = Path(tmp)
            args = make_fixture(t)
            mon.run_once(args, now=dt.datetime(2026, 12, 30, 7, 30, 0, tzinfo=dt.timezone.utc), run_cmd=fake_cmd_healthy)

            # Same count in /var/lib/systemd/pstore, but overwritten with newer mtime.
            f0 = t / "pstore_systemd" / "entry-0"
            os.utime(f0, (1767090000, 1767090000))
            s2 = mon.run_once(args, now=dt.datetime(2026, 12, 30, 7, 45, 0, tzinfo=dt.timezone.utc), run_cmd=fake_cmd_healthy)
            self.assertIn("pstore_systemd_new", s2["alert_reasons"])

            # Live entry in /sys/fs/pstore.
            (t / "pstore_fs" / "dmesg-ramoops-0").write_text("panic")
            s3 = mon.run_once(args, now=dt.datetime(2026, 12, 30, 8, 0, 0, tzinfo=dt.timezone.utc), run_cmd=fake_cmd_healthy)
            self.assertIn("pstore_fs_present", s3["alert_reasons"])

    def test_survives_busy_modem_and_records_failed_units(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = Path(tmp)
            args = make_fixture(t)
            s1 = mon.run_once(
                args,
                now=dt.datetime(2026, 12, 30, 7, 30, 0, tzinfo=dt.timezone.utc),
                run_cmd=fake_cmd_modem_busy,
            )
            self.assertFalse(s1["mm_ok"])
            self.assertEqual(s1["mm_modems"], -1)
            self.assertEqual(s1["mm_reg_state"], -1)
            self.assertFalse(s1["mm_registered"])
            self.assertEqual(s1["failed_units"], 1)
            self.assertEqual(s1["alert_reasons"], [])

    def test_dry_run_does_not_write_files(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = Path(tmp)
            args = make_fixture(t)
            args.dry_run = True
            s1 = mon.run_once(
                args,
                now=dt.datetime(2026, 12, 30, 7, 30, 0, tzinfo=dt.timezone.utc),
                run_cmd=fake_cmd_healthy,
            )
            self.assertEqual(s1["boot_id"], "c0ec119f")
            self.assertFalse((t / "soak-monitor.log").exists())
            self.assertFalse((t / "soak-monitor-state.json").exists())
            self.assertFalse((t / "soak-monitor.lock").exists())

    def test_rejects_unexpected_modem_object_path(self):
        def bad_path_cmd(argv, timeout_s):
            if argv[:2] == ["mmcli", "-L"]:
                return 0, json.dumps({"modem-list": ["/org/evil/object"]})
            return -1, ""

        st = mon.read_modem_status(bad_path_cmd, 1.0)
        self.assertFalse(st["mm_ok"])
        self.assertEqual(st["mm_modems"], -1)

    def test_dry_run_does_not_leak_sensitive_mmcli_fields(self):
        # Even if a stub returned extra fields, only numeric/boolean state is emitted.
        def extra_fields_cmd(argv, timeout_s):
            if argv[:2] == ["systemctl", "--failed"]:
                return 0, ""
            if argv[:2] == ["mmcli", "-L"]:
                return 0, json.dumps({"modem-list": ["/org/freedesktop/ModemManager1/Modem/0"]})
            if argv[0] == "gdbus" and argv[-1] == "State":
                return 0, "(<11>,)\n"
            if argv[0] == "gdbus" and argv[-1] == "RegistrationState":
                return 0, "(<uint32 5>,)\n"
            return -1, ""

        with tempfile.TemporaryDirectory() as tmp:
            t = Path(tmp)
            args = make_fixture(t)
            s = mon.run_once(args, run_cmd=extra_fields_cmd)
            line = mon.format_sample_line(s)
            self.assertIn("mm_reg_state=5", line)
            self.assertIn("mm_registered=true", line)
            for forbidden in ("imei", "imsi", "iccid", "ssid", "bssid", "apn", "plmn"):
                self.assertNotIn(forbidden, line.lower())

    def test_boot_diag_stale_and_missing_debugfs_fallback(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = Path(tmp)
            args = make_fixture(t)
            (t / "mtk-wdt-status").unlink()
            # boot-diag.log still references an earlier boot.
            (t / "boot-diag.log").write_text(
                json.dumps({"boot_id": "11112222-0000-0000-0000-000000000000", "alerts": []}) + "\n"
            )
            s = mon.run_once(
                args,
                now=dt.datetime(2026, 12, 30, 8, 15, 0, tzinfo=dt.timezone.utc),
                run_cmd=fake_cmd_healthy,
            )
            self.assertEqual(s["wdt_sta"], "na")
            self.assertEqual(s["wdt_nonrst2"], "na")
            self.assertEqual(s["wdt_live_sta"], "na")
            self.assertEqual(s["boot_diag_match"], "false")
            self.assertIn("boot_diag_stale", s["alert_reasons"])
            line = mon.format_sample_line(s)
            self.assertIn("boot_diag_match=false", line)
            self.assertNotIn("11112222-0000-0000-0000-000000000000", line)


if __name__ == "__main__":
    unittest.main()
