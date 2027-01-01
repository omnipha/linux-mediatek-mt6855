#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
"""Unit tests for kingkong-11-soak-report (#119)."""

import datetime as dt
import importlib.machinery
import importlib.util
import io
import json
from contextlib import redirect_stdout
from pathlib import Path
import tempfile
import unittest

REPO_ROOT = Path(__file__).resolve().parents[3]
REPORT_PATH = REPO_ROOT / "Documentation/kingkong-11/kingkong-11-soak-report"


def load_report():
    loader = importlib.machinery.SourceFileLoader("kingkong_11_soak_report", str(REPORT_PATH))
    spec = importlib.util.spec_from_loader("kingkong_11_soak_report", loader)
    mod = importlib.util.module_from_spec(spec)
    loader.exec_module(mod)
    return mod


rep = load_report()


def fmt_sample(
    ts: dt.datetime,
    boot_id: str,
    uptime_s: int,
    *,
    prev_boot_id: str = "none",
    reset_detected: bool = False,
    alert: bool = False,
    alert_reasons: str = "none",
    wdt_bootstatus: int = 0,
    wdt_sta: str | None = "0x00000000",
    wdt_nonrst2: str | None = "0x40002000",
    wdt_live_sta: str | None = "0x00000000",
    failed_units: int = 0,
    rx_bytes: int = 2507089,
    tx_bytes: int = 37052,
    rx_errors: int = 0,
    tx_errors: int = 0,
    mm_ok: bool = True,
    mm_registered: bool = True,
    pstore_fs_count: int = 0,
    pstore_systemd_count: int = 3,
    boot_diag_match: str | None = "true",
    boot_diag_alerts: int = 0,
    boot_diag_codes: str | None = "none",
    boot_diag_prev_end: str | None = "clean_shutdown",
) -> str:
    ts_s = ts.astimezone(dt.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    parts = [
        f"ts_utc={ts_s}",
        f"boot_id={boot_id}",
        f"uptime_s={uptime_s}",
        f"wdt_bootstatus={wdt_bootstatus}",
    ]
    if wdt_sta is not None:
        parts.append(f"wdt_sta={wdt_sta}")
    if wdt_nonrst2 is not None:
        parts.append(f"wdt_nonrst2={wdt_nonrst2}")
    if wdt_live_sta is not None:
        parts.append(f"wdt_live_sta={wdt_live_sta}")
    parts.extend([
        "wdt_state=active",
        "wdt_timeleft=55",
        f"failed_units={failed_units}",
        f"wwan0_rx_bytes={rx_bytes}",
        f"wwan0_tx_bytes={tx_bytes}",
        f"wwan0_rx_errors={rx_errors}",
        f"wwan0_tx_errors={tx_errors}",
        "wwan0_operstate=unknown",
        f"mm_ok={'true' if mm_ok else 'false'}",
        "mm_modems=1",
        "mm_state=11",
        "mm_reg_state=1",
        f"mm_registered={'true' if mm_registered else 'false'}",
        f"pstore_fs_count={pstore_fs_count}",
        f"pstore_systemd_count={pstore_systemd_count}",
    ])
    if boot_diag_match is not None:
        parts.append(f"boot_diag_match={boot_diag_match}")
    parts.append(f"boot_diag_alerts={boot_diag_alerts}")
    if boot_diag_codes is not None:
        parts.append(f"boot_diag_codes={boot_diag_codes}")
    if boot_diag_prev_end is not None:
        parts.append(f"boot_diag_prev_end={boot_diag_prev_end}")
    parts.extend([
        f"prev_boot_id={prev_boot_id}",
        f"reset_detected={'true' if reset_detected else 'false'}",
        f"alert={'true' if alert else 'false'}",
        f"alert_reasons={alert_reasons}",
    ])
    return " ".join(parts)


def make_clean_series(
    start_ts: dt.datetime,
    boot_id: str,
    count: int,
    *,
    start_uptime_s: int = 720,
    interval_s: int = 900,
    stage4_prefix: int = 0,
) -> list[str]:
    lines = []
    for i in range(count):
        ts = start_ts + dt.timedelta(seconds=i * interval_s)
        up = start_uptime_s + i * interval_s
        is_s4 = i < stage4_prefix
        lines.append(
            fmt_sample(
                ts,
                boot_id,
                up,
                prev_boot_id="none" if i == 0 else boot_id,
                wdt_sta=None if is_s4 else "0x00000000",
                wdt_nonrst2=None if is_s4 else "0x40002000",
                wdt_live_sta=None if is_s4 else "0x00000000",
                boot_diag_match=None if is_s4 else "true",
                boot_diag_codes=None if is_s4 else "none",
                boot_diag_prev_end=None if is_s4 else "na",
                rx_bytes=2507089 + i * 100,
                tx_bytes=37052 + i * 50,
            )
        )
    return lines


def fake_jctl_cmd(usage_text: str):
    def _run(argv, timeout_s):
        if argv[:2] == ["journalctl", "--disk-usage"]:
            return 0, usage_text
        return -1, ""

    return _run


class SoakReportTests(unittest.TestCase):
    def test_pass_over_48h_with_mixed_stage4_and_stage5_schema(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = Path(tmp)
            start = dt.datetime(2026, 12, 30, 7, 28, 33, tzinfo=dt.timezone.utc)
            # 193 samples * 900s = 48h span; max_uptime = 720 + 192*900 = 173520s (48.2h).
            lines = make_clean_series(start, "c0ec119f", 193, stage4_prefix=3)
            log = t / "soak-monitor.log"
            log.write_text("\n".join(lines) + "\n")

            state = t / "soak-monitor-state.json"
            state.write_text(json.dumps({
                "ts_utc": "2027-01-01T07:28:33Z",
                "boot_id": "c0ec119f",
                "pstore_fs_count": 0,
                "pstore_systemd_count": 3,
                "boot_diag_alerts": 0,
            }))
            diag = t / "boot-diag.log"
            diag.write_text(json.dumps({
                "ts_utc": "2026-12-30T07:16:52Z",
                "boot_id": "c0ec119f-0000-0000-0000-000000000001",
                "kernel": "7.3.8-g7422c739310e",
                "alerts": [],
                "prev_boot": {"end_class": "clean_shutdown"},
            }) + "\n")
            pfs = t / "pstore_fs"
            pfs.mkdir()
            psys = t / "pstore_sys"
            psys.mkdir()
            for i in range(3):
                (psys / f"e{i}").write_text("x")
            jconf = t / "journald.conf"
            jconf.write_text("[Journal]\nSystemMaxUse=512M\nSystemKeepFree=4G\nSyncIntervalSec=5s\n")
            jdir = t / "journal"
            jdir.mkdir()

            report = rep.evaluate_soak_report(
                log_path=log,
                alert_path=t / "soak-monitor-alerts.log",
                state_path=state,
                boot_diag_log=diag,
                journald_conf=jconf,
                journal_dir=jdir,
                pstore_fs_dir=pfs,
                pstore_systemd_dir=psys,
                run_cmd=fake_jctl_cmd("Archived and active journals take up 200.0M in the file system.\n"),
            )
            self.assertEqual(report["verdict"], "PASS")
            self.assertEqual(report["sample_count"], 193)
            self.assertEqual(report["schema_coverage"], {"stage4_samples": 3, "stage5_samples": 190})
            self.assertEqual(report["longest_run"]["boot_id"], "c0ec119f")
            self.assertEqual(report["longest_run"]["max_uptime_s"], 173520)
            self.assertEqual(report["min_uptime_s"], 720)
            self.assertEqual(report["max_uptime_s"], 173520)
            self.assertEqual(report["counts"]["reset_detected"], 0)
            self.assertEqual(report["counts"]["alert_samples"], 0)
            self.assertEqual(report["wwan0"]["rx_bytes_delta"], 19200)
            self.assertEqual(report["wwan0"]["tx_bytes_delta"], 9600)
            self.assertEqual(report["extras"]["journal_pressure"]["status"], "ok")
            self.assertEqual(report["fail_reasons"], [])
            self.assertEqual(report["inconclusive_reasons"], [])
            self.assertEqual(report["warnings"], [])
            text = rep.format_human_report(report)
            self.assertIn("verdict: PASS", text)
            self.assertNotIn("000000000001", text)

    def test_inconclusive_under_48h_and_milestone_projection(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = Path(tmp)
            start = dt.datetime(2026, 12, 30, 7, 28, 33, tzinfo=dt.timezone.utc)
            lines = make_clean_series(start, "c0ec119f", 4, stage4_prefix=3)
            log = t / "soak-monitor.log"
            log.write_text("\n".join(lines) + "\n")

            report = rep.evaluate_soak_report(log_path=log, include_extras=False)
            self.assertEqual(report["verdict"], "INCONCLUSIVE")
            self.assertEqual(report["fail_reasons"], [])
            self.assertIn("uptime_below_threshold(3420s<172800s)", report["inconclusive_reasons"])
            self.assertEqual(report["boot_start_est_utc"], "2026-12-30T07:16:33Z")
            self.assertEqual(report["milestone_utc"], "2027-01-01T07:16:33Z")
            self.assertEqual(report["remaining_s"], 169380)

    def test_fail_on_reset_alert_pstore_wdt_and_window_filtering(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = Path(tmp)
            start = dt.datetime(2026, 12, 30, 7, 30, 0, tzinfo=dt.timezone.utc)
            lines = make_clean_series(start, "aaaa1111", 3)
            crash_ts = start + dt.timedelta(seconds=3 * 900)
            lines.append(fmt_sample(
                crash_ts,
                "bbbb2222",
                120,
                prev_boot_id="aaaa1111",
                reset_detected=True,
                alert=True,
                alert_reasons="reset_detected,wdt_sta_nonzero(0x80000000),pstore_fs_present,boot_diag_alerts(1)",
                wdt_bootstatus=32,
                wdt_sta="0x80000000",
                pstore_fs_count=1,
                boot_diag_alerts=1,
                boot_diag_prev_end="abrupt_end",
            ))
            lines.append(
                f"SOAK_ALERT ts_utc={rep.fmt_utc(crash_ts)} boot_id=bbbb2222 prev_boot_id=aaaa1111"
                " uptime_s=120 reasons=reset_detected,pstore_fs_present"
            )
            # Clean 49h run on the subsequent boot.
            lines.extend(make_clean_series(crash_ts + dt.timedelta(seconds=900), "bbbb2222", 197, start_uptime_s=1020))
            log = t / "soak-monitor.log"
            log.write_text("\n".join(lines) + "\n")

            alerts_file = t / "soak-monitor-alerts.log"
            alerts_file.write_text(
                f"SOAK_ALERT ts_utc={rep.fmt_utc(crash_ts)} boot_id=bbbb2222 prev_boot_id=aaaa1111"
                " uptime_s=120 reasons=reset_detected\n"
            )

            full = rep.evaluate_soak_report(log_path=log, alert_path=alerts_file, include_extras=False)
            self.assertEqual(full["verdict"], "FAIL")
            self.assertEqual(full["counts"]["reset_detected"], 1)
            self.assertEqual(full["counts"]["alert_samples"], 1)
            self.assertEqual(full["counts"]["inline_alert_lines"], 1)
            self.assertEqual(full["counts"]["external_alert_lines"], 1)
            self.assertEqual(full["counts"]["wdt_nonzero"], 1)
            self.assertEqual(full["counts"]["pstore_fs_nonzero"], 1)
            self.assertEqual(full["counts"]["boot_diag_alerts"], 1)
            self.assertIn("multiple_boot_ids(2)", full["fail_reasons"])
            self.assertIn("boot_diag_prev_boot_abrupt(1)", full["warnings"])

            # Window starting after the reset sees only the clean 49h boot run.
            clean_since = crash_ts + dt.timedelta(seconds=900)
            sliced = rep.evaluate_soak_report(
                log_path=log,
                alert_path=alerts_file,
                since=clean_since,
                include_extras=False,
            )
            self.assertEqual(sliced["verdict"], "PASS")
            self.assertEqual(sliced["longest_run"]["boot_id"], "bbbb2222")
            self.assertEqual(sliced["counts"]["reset_detected"], 0)
            self.assertEqual(sliced["counts"]["external_alert_lines"], 0)

    def test_silent_boot_id_change_and_uptime_regression_fail(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = Path(tmp)
            start = dt.datetime(2026, 12, 30, 7, 30, 0, tzinfo=dt.timezone.utc)
            lines = [
                fmt_sample(start, "1111aaaa", 1000, prev_boot_id="none"),
                fmt_sample(start + dt.timedelta(seconds=900), "1111aaaa", 500, prev_boot_id="1111aaaa"),
                fmt_sample(start + dt.timedelta(seconds=1800), "2222bbbb", 100, prev_boot_id="1111aaaa", reset_detected=False),
            ]
            log = t / "soak-monitor.log"
            log.write_text("\n".join(lines) + "\n")

            r = rep.evaluate_soak_report(log_path=log, include_extras=False)
            self.assertEqual(r["verdict"], "FAIL")
            self.assertIn("multiple_boot_ids(2)", r["fail_reasons"])
            self.assertIn("uptime_regression(1)", r["fail_reasons"])

    def test_sample_gap_and_parse_errors_and_drift_detection(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = Path(tmp)
            start = dt.datetime(2026, 12, 30, 7, 0, 0, tzinfo=dt.timezone.utc)
            lines = make_clean_series(start, "c0ec119f", 190)
            # Introduce a 45-minute gap (2700s > 1800s max_gap_s) and a corrupted line.
            late_ts = start + dt.timedelta(seconds=189 * 900 + 2700)
            lines.append("corrupt garbage line without kv")
            lines.append(fmt_sample(late_ts, "c0ec119f", 720 + 189 * 900 + 2700 + 500))
            log = t / "soak-monitor.log"
            log.write_text("\n".join(lines) + "\n")

            r = rep.evaluate_soak_report(log_path=log, include_extras=False)
            self.assertEqual(r["verdict"], "INCONCLUSIVE")
            self.assertEqual(r["parse_errors"], 1)
            self.assertEqual(r["gaps"]["large_gap_count"], 1)
            self.assertEqual(r["gaps"]["large_gaps"][0]["gap_s"], 2700)
            self.assertEqual(r["gaps"]["large_gaps"][0]["missed_samples_est"], 2)
            self.assertIn("parse_errors(1)", r["inconclusive_reasons"])
            self.assertIn("sample_gaps(1)", r["inconclusive_reasons"])
            self.assertIn("uptime_wall_drift(1)", r["warnings"])

    def test_journal_disk_pressure_warn_crit_and_dir_fallback(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = Path(tmp)
            jconf = t / "journald.conf"
            jconf.write_text("[Journal]\nSystemMaxUse=512M\nSystemKeepFree=4G\nSyncIntervalSec=5s\n")
            jdir = t / "journal"
            jdir.mkdir()
            (jdir / "system@001.journal~").write_bytes(b"a" * 1024)
            (jdir / "system@002.journal").write_bytes(b"b" * 2048)

            warn_jp = rep.collect_journal_pressure(
                jconf,
                jdir,
                run_cmd=fake_jctl_cmd("Archived and active journals take up 469.2M in the file system.\n"),
            )
            self.assertEqual(warn_jp["status"], "warn")
            self.assertEqual(warn_jp["usage_pct"], 91.6)
            self.assertEqual(warn_jp["unclean_journal_files"], 1)
            self.assertEqual(warn_jp["used_source"], "journalctl")

            crit_jp = rep.collect_journal_pressure(
                jconf,
                jdir,
                run_cmd=fake_jctl_cmd("Archived and active journals take up 500.0M in the file system.\n"),
            )
            self.assertEqual(crit_jp["status"], "crit")
            self.assertGreaterEqual(crit_jp["usage_pct"], 95.0)

            fb_jp = rep.collect_journal_pressure(jconf, jdir, use_journalctl=False)
            self.assertEqual(fb_jp["used_source"], "dir_scan")
            self.assertEqual(fb_jp["used_bytes"], 3072)

    def test_boot_diag_newer_boot_live_pstore_and_state_mismatch(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = Path(tmp)
            start = dt.datetime(2026, 12, 30, 7, 30, 0, tzinfo=dt.timezone.utc)
            log = t / "soak-monitor.log"
            log.write_text("\n".join(make_clean_series(start, "c0ec119f", 3)) + "\n")

            state = t / "soak-monitor-state.json"
            state.write_text(json.dumps({"ts_utc": "2026-12-30T08:00:00Z", "boot_id": "deadbeef"}))
            diag = t / "boot-diag.log"
            diag.write_text(json.dumps({
                "ts_utc": "2026-12-30T08:05:00Z",
                "boot_id": "deadbeef-9999-8888-7777-666655554444",
                "alerts": ["prev_boot_abrupt"],
            }) + "\n")
            pfs = t / "pstore_fs"
            pfs.mkdir()
            (pfs / "dmesg-ramoops-0").write_text("panic")
            psys = t / "pstore_sys"
            psys.mkdir()

            r = rep.evaluate_soak_report(
                log_path=log,
                state_path=state,
                boot_diag_log=diag,
                pstore_fs_dir=pfs,
                pstore_systemd_dir=psys,
            )
            self.assertEqual(r["verdict"], "FAIL")
            self.assertIn("live_pstore_fs_present(1)", r["fail_reasons"])
            self.assertIn("boot_diag_newer_boot", r["fail_reasons"])
            self.assertIn("state_boot_id_mismatch", r["inconclusive_reasons"])
            self.assertNotIn("666655554444", json.dumps(r))

    def test_missing_log_dry_run_exit_codes_and_privacy_redaction(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = Path(tmp)
            missing = t / "missing.log"
            buf = io.StringIO()
            with redirect_stdout(buf):
                rc = rep.main([
                    "--log-path", str(missing),
                    "--no-extras",
                    "--dry-run",
                    "--exit-code",
                ])
            self.assertEqual(rc, 2)
            self.assertIn("verdict: INCONCLUSIVE", buf.getvalue())
            self.assertIn("log_unreadable", buf.getvalue())
            self.assertFalse(missing.exists())

            # Inject sensitive-looking extra tokens and full UUID into a soak log line.
            secret_uuid = "c0ec119f-1234-5678-9abc-def012345678"
            log = t / "soak-monitor.log"
            log.write_text(
                fmt_sample(
                    dt.datetime(2026, 12, 30, 7, 30, 0, tzinfo=dt.timezone.utc),
                    secret_uuid,
                    720,
                )
                + " ssid=SecretNet ip=10.20.30.40 imei=123456789012345\n"
            )
            buf2 = io.StringIO()
            with redirect_stdout(buf2):
                rc2 = rep.main([
                    "--log-path", str(log),
                    "--no-extras",
                    "--dry-run",
                    "--json",
                    "--check-staleness",
                ])
            self.assertEqual(rc2, 0)
            out = buf2.getvalue()
            for forbidden in ("1234-5678", "SecretNet", "10.20.30.40", "123456789012345", "imei", "ssid"):
                self.assertNotIn(forbidden, out)
            parsed = json.loads(out)
            self.assertEqual(parsed["distinct_boot_ids"], ["c0ec119f"])
            self.assertTrue(any(w.startswith("latest_sample_stale(") for w in parsed["warnings"]))
            # Verify --dry-run wrote zero files next to the log.
            self.assertEqual(sorted(p.name for p in t.iterdir()), ["soak-monitor.log"])

    def test_handoff_verdict_milestone_reset_attributed_and_preflight(self):
        """#119 stage 12: hand-off combines soak verdict (PASS/INCONCLUSIVE/
        RESET_ATTRIBUTED), target milestone check, and pre-flight gate result."""
        with tempfile.TemporaryDirectory() as tmp:
            t = Path(tmp)
            start = dt.datetime(2026, 12, 30, 7, 28, 33, tzinfo=dt.timezone.utc)
            log_48h = t / "soak-48h.log"
            log_48h.write_text("\n".join(make_clean_series(start, "c0ec119f", 193)) + "\n")
            milestone = dt.datetime(2027, 1, 1, 7, 16, 32, tzinfo=dt.timezone.utc)

            # Synthetic fake preflight gate module returning configurable result.
            def write_fake_gate(name: str, result: str) -> Path:
                p = t / name
                p.write_text(
                    "import argparse\n"
                    "def build_parser():\n"
                    "    p = argparse.ArgumentParser()\n"
                    "    p.add_argument('--dry-run', action='store_true')\n"
                    "    p.add_argument('--slot', default='a')\n"
                    "    return p\n"
                    "def evaluate_gates(args):\n"
                    f"    return {{'result': {result!r}, 'failed_gates': [] if {result!r} == 'PASS' else ['journald_dropin'], "
                    f"'gates': [{{'gate': 'journald_dropin', 'status': {result!r}, 'detail': 'synthetic'}}]}}\n",
                    encoding="utf-8",
                )
                return p

            pass_gate = write_fake_gate("gate_pass.py", "PASS")
            fail_gate = write_fake_gate("gate_fail.py", "FAIL")

            # Before milestone: even 48h samples cannot claim PASS yet.
            r_early = rep.evaluate_soak_report(log_path=log_48h, include_extras=False)
            rep.attach_handoff_verdict(
                r_early,
                target_milestone_utc=milestone,
                with_preflight=True,
                preflight_gate_path=pass_gate,
                now=dt.datetime(2026, 12, 30, 10, 0, 0, tzinfo=dt.timezone.utc),
            )
            self.assertEqual(r_early["verdict"], "INCONCLUSIVE")
            self.assertEqual(r_early["handoff"]["soak_outcome"], "INCONCLUSIVE")
            self.assertFalse(r_early["handoff"]["milestone_reached"])
            self.assertFalse(r_early["handoff"]["ready_for_owner_window"])
            self.assertIn("before_milestone_utc(2027-01-01T07:16:32Z)", r_early["inconclusive_reasons"])

            # At/after milestone with clean 48h + passing preflight: PASS and ready.
            r_pass = rep.evaluate_soak_report(log_path=log_48h, include_extras=False)
            rep.attach_handoff_verdict(
                r_pass,
                target_milestone_utc=milestone,
                with_preflight=True,
                preflight_gate_path=pass_gate,
                now=milestone,
            )
            self.assertEqual(r_pass["verdict"], "PASS")
            self.assertEqual(r_pass["handoff"]["soak_outcome"], "PASS")
            self.assertTrue(r_pass["handoff"]["milestone_reached"])
            self.assertTrue(r_pass["handoff"]["ready_for_owner_window"])
            txt_pass = rep.format_human_report(r_pass)
            self.assertIn("handoff_soak_outcome: PASS", txt_pass)
            self.assertIn("handoff_preflight_result: PASS failed_gates=none", txt_pass)
            self.assertIn("handoff_ready_for_owner_window: True", txt_pass)

            # At/after milestone with failing preflight: not ready.
            r_pf_fail = rep.evaluate_soak_report(log_path=log_48h, include_extras=False)
            rep.attach_handoff_verdict(
                r_pf_fail,
                target_milestone_utc=milestone,
                with_preflight=True,
                preflight_gate_path=fail_gate,
                now=milestone,
            )
            self.assertEqual(r_pf_fail["handoff"]["soak_outcome"], "PASS")
            self.assertFalse(r_pf_fail["handoff"]["ready_for_owner_window"])

            # Attributed reset BEFORE milestone still yields RESET_ATTRIBUTED and ready.
            log_rst = t / "soak-rst.log"
            rst_lines = make_clean_series(start, "aaaa1111", 2)
            rst_lines.append(
                fmt_sample(
                    start + dt.timedelta(seconds=1800),
                    "bbbb2222",
                    90,
                    prev_boot_id="aaaa1111",
                    reset_detected=True,
                    alert=True,
                    alert_reasons="reset_detected,wdt_sta_nonzero",
                    wdt_bootstatus=32,
                    wdt_sta="0x80000000",
                    pstore_fs_count=1,
                )
            )
            log_rst.write_text("\n".join(rst_lines) + "\n")
            r_rst = rep.evaluate_soak_report(log_path=log_rst, include_extras=False)
            rep.attach_handoff_verdict(
                r_rst,
                target_milestone_utc=milestone,
                with_preflight=True,
                preflight_gate_path=pass_gate,
                now=dt.datetime(2026, 12, 30, 12, 0, 0, tzinfo=dt.timezone.utc),
            )
            self.assertEqual(r_rst["verdict"], "FAIL")
            self.assertEqual(r_rst["handoff"]["soak_outcome"], "RESET_ATTRIBUTED")
            self.assertIn("reset_detected(1)", r_rst["handoff"]["attribution_codes"])
            self.assertTrue(r_rst["handoff"]["ready_for_owner_window"])

    def test_handoff_default_dist_dir_warning_and_explicit_stage11_clean(self):
        """#119 stage 13: omitting --preflight-dist-dir (or using a non-staged
        bundle) emits a loud warning naming both the resolved bundle and
        out/dist-next-119-stage11 without altering the pre-flight result; an
        explicit stage-11 bundle emits no warning."""
        import contextlib
        from unittest import mock

        with tempfile.TemporaryDirectory() as tmp:
            t = Path(tmp)
            fake_repo = t / "repo"
            staged = fake_repo / "out" / "dist-next-119-stage11"
            stale = fake_repo / "out" / "dist"
            staged.mkdir(parents=True)
            stale.mkdir(parents=True)
            start = dt.datetime(2026, 12, 30, 7, 28, 33, tzinfo=dt.timezone.utc)
            milestone = dt.datetime(2027, 1, 1, 7, 16, 32, tzinfo=dt.timezone.utc)
            log_48h = t / "soak-48h.log"
            log_48h.write_text("\n".join(make_clean_series(start, "c0ec119f", 193)) + "\n")

            fake_gate = t / "gate_dist.py"
            fake_gate.write_text(
                "import argparse\n"
                "from pathlib import Path\n"
                "def build_parser():\n"
                "    p = argparse.ArgumentParser()\n"
                "    p.add_argument('--dry-run', action='store_true')\n"
                "    p.add_argument('--slot', default='a')\n"
                "    p.add_argument('--repo-root', type=Path, default=Path(" + repr(str(fake_repo)) + "))\n"
                "    p.add_argument('--out-dir', type=Path, default=None)\n"
                "    p.add_argument('--dist-dir', type=Path, default=None)\n"
                "    return p\n"
                "def evaluate_gates(args):\n"
                "    out_dir = (args.out_dir or (args.repo_root / 'out')).resolve()\n"
                "    dist_dir = (args.dist_dir or (out_dir / 'dist')).resolve()\n"
                "    if dist_dir.name == 'dist-next-119-stage11':\n"
                "        return {'result': 'PASS', 'failed_gates': [], 'gates': [{'gate': 'boot_img', 'status': 'PASS', 'detail': 'ok'}]}\n"
                "    return {'result': 'FAIL', 'failed_gates': ['boot_img'], 'gates': [{'gate': 'boot_img', 'status': 'FAIL', 'detail': 'stale bundle'}]}\n",
                encoding="utf-8",
            )

            # 1. Explicit stage-11 bundle: PASS, zero warning on stdout/stderr/warnings.
            out_ok = io.StringIO()
            err_ok = io.StringIO()
            with mock.patch.object(rep, "DEFAULT_PREFLIGHT_GATE", fake_gate):
                with contextlib.redirect_stdout(out_ok), contextlib.redirect_stderr(err_ok):
                    rc_ok = rep.main([
                        "--log-path", str(log_48h),
                        "--no-extras",
                        "--dry-run",
                        "--with-preflight",
                        "--preflight-dist-dir", str(staged),
                        "--target-milestone-utc", rep.fmt_utc(milestone),
                    ])
            self.assertEqual(rc_ok, 0)
            self.assertEqual(err_ok.getvalue(), "")
            self.assertNotIn("handoff_preflight_dist_warning:", out_ok.getvalue())
            self.assertNotIn("preflight_default_dist_dir", out_ok.getvalue())
            self.assertNotIn("preflight_non_staged_dist_dir", out_ok.getvalue())
            self.assertIn("handoff_preflight_dist_dir: out/dist-next-119-stage11 (explicit=True)", out_ok.getvalue())
            self.assertIn("handoff_preflight_result: PASS failed_gates=none", out_ok.getvalue())
            self.assertIn("handoff_ready_for_owner_window: True", out_ok.getvalue())

            # 2. Default (omitted --preflight-dist-dir): warning emitted, FAIL unchanged.
            out_def = io.StringIO()
            err_def = io.StringIO()
            with mock.patch.object(rep, "DEFAULT_PREFLIGHT_GATE", fake_gate):
                with contextlib.redirect_stdout(out_def), contextlib.redirect_stderr(err_def):
                    rc_def = rep.main([
                        "--log-path", str(log_48h),
                        "--no-extras",
                        "--dry-run",
                        "--with-preflight",
                        "--target-milestone-utc", rep.fmt_utc(milestone),
                        "--exit-code",
                    ])
            self.assertEqual(rc_def, 1)
            self.assertIn("out/dist", err_def.getvalue())
            self.assertIn("out/dist-next-119-stage11", err_def.getvalue())
            self.assertIn("handoff_preflight_dist_dir: out/dist (explicit=False)", out_def.getvalue())
            self.assertIn("handoff_preflight_dist_warning: WARNING:", out_def.getvalue())
            self.assertIn("out/dist-next-119-stage11", out_def.getvalue())
            self.assertIn("preflight_default_dist_dir(out/dist)", out_def.getvalue())
            self.assertIn("handoff_preflight_result: FAIL failed_gates=boot_img", out_def.getvalue())
            self.assertIn("handoff_ready_for_owner_window: False", out_def.getvalue())

            # 3. Default with --json: stdout stays valid JSON and carries warning metadata.
            out_json = io.StringIO()
            err_json = io.StringIO()
            with mock.patch.object(rep, "DEFAULT_PREFLIGHT_GATE", fake_gate):
                with contextlib.redirect_stdout(out_json), contextlib.redirect_stderr(err_json):
                    rc_json = rep.main([
                        "--log-path", str(log_48h),
                        "--no-extras",
                        "--dry-run",
                        "--with-preflight",
                        "--target-milestone-utc", rep.fmt_utc(milestone),
                        "--json",
                    ])
            self.assertEqual(rc_json, 0)
            payload = json.loads(out_json.getvalue())
            self.assertEqual(payload["handoff"]["preflight_dist_dir"], "out/dist")
            self.assertFalse(payload["handoff"]["preflight_dist_dir_explicit"])
            self.assertEqual(payload["handoff"]["preflight_expected_dist_dir"], "out/dist-next-119-stage11")
            self.assertIn("out/dist-next-119-stage11", payload["handoff"]["preflight_dist_warning"])
            self.assertEqual(payload["handoff"]["preflight"]["result"], "FAIL")
            self.assertIn("out/dist-next-119-stage11", err_json.getvalue())

            # 4. Explicit non-staged bundle: warns clearly, keeps preflight result unchanged.
            out_ns = io.StringIO()
            err_ns = io.StringIO()
            with mock.patch.object(rep, "DEFAULT_PREFLIGHT_GATE", fake_gate):
                with contextlib.redirect_stdout(out_ns), contextlib.redirect_stderr(err_ns):
                    rep.main([
                        "--log-path", str(log_48h),
                        "--no-extras",
                        "--dry-run",
                        "--with-preflight",
                        "--preflight-dist-dir", str(stale),
                        "--target-milestone-utc", rep.fmt_utc(milestone),
                    ])
            self.assertIn("handoff_preflight_dist_dir: out/dist (explicit=True)", out_ns.getvalue())
            self.assertIn("preflight_non_staged_dist_dir(out/dist)", out_ns.getvalue())
            self.assertIn("out/dist-next-119-stage11", err_ns.getvalue())
            self.assertIn("handoff_preflight_result: FAIL failed_gates=boot_img", out_ns.getvalue())


if __name__ == "__main__":
    unittest.main()
