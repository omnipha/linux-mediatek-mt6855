#!/usr/bin/python3
# SPDX-License-Identifier: BSD-3-Clause
"""Synthetic unit tests for battery_unplug_logger.py.

IMPORTANT: Every test here feeds synthetic sample sequences, fake clocks, or
temporary directories. Passing these unit tests validates analysis and bounded
execution logic ONLY and does NOT touch live hardware or constitute physical
unplug proof for #69.
"""

import io
import json
import os
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
from unittest import mock

sys.dont_write_bytecode = True

TESTS_DIR = Path(__file__).resolve().parent
if str(TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(TESTS_DIR))

import battery_unplug_logger as bul  # noqa: E402


def make_sample(
    mono_s,
    capacity,
    status,
    voltage_now=4451000,
    current_now=2000,
    wall_base=1797450000.0,
):
    """Build a synthetic BatterySample."""
    wall_s = wall_base + mono_s
    return bul.BatterySample(
        mono_s=float(mono_s),
        wall_s=wall_s,
        wall_iso=bul.format_wall_iso(wall_s),
        capacity=int(capacity),
        status=status,
        voltage_now=int(voltage_now),
        current_now=int(current_now),
    )


def build_unplug_sequence(
    *,
    pre_count=5,
    pre_status="Full",
    pre_cap=100,
    post_caps=None,
    post_seconds=70,
    interval_s=1.0,
):
    """Build a synthetic pre-unplug + post-unplug sample sequence."""
    samples = []
    t = 0.0
    for _ in range(pre_count):
        samples.append(
            make_sample(t, pre_cap, pre_status, voltage_now=4451000, current_now=2000)
        )
        t += interval_s

    if post_caps is None:
        post_caps = [pre_cap] * (int(post_seconds / interval_s) + 1)

    for cap in post_caps:
        samples.append(
            make_sample(t, cap, "Discharging", voltage_now=4320000, current_now=-450000)
        )
        t += interval_s
    return samples


class FakeClock:
    """Deterministic monotonic/wall clock driven by sleep calls."""

    def __init__(self, start_mono=1000.0, start_wall=1797450000.0):
        self.mono_val = start_mono
        self.start_mono = start_mono
        self.start_wall = start_wall

    def mono(self):
        return self.mono_val

    def wall(self):
        return self.start_wall + (self.mono_val - self.start_mono)

    def sleep(self, seconds):
        self.mono_val += max(0.0, seconds)


class TestBatteryUnplugAnalysis(unittest.TestCase):
    """Unit tests feeding synthetic sample sequences to analyze_samples."""

    def test_stable_full_unplug_no_drop_for_60s_passes(self):
        samples = build_unplug_sequence(
            pre_count=5,
            pre_status="Full",
            pre_cap=100,
            post_seconds=65,
            interval_s=1.0,
        )
        summary = bul.analyze_samples(
            samples,
            source="synthetic",
            duration_limit_s=90.0,
            interval_s=1.0,
            stop_reason="duration_elapsed",
        )

        self.assertTrue(summary["passed"])
        self.assertFalse(summary["physical_unplug_proof"])
        self.assertEqual(summary["baseline"]["pre_unplug_status"], "Full")
        self.assertEqual(summary["baseline"]["pre_unplug_capacity_pct"], 100)
        self.assertEqual(summary["baseline"]["sample_count"], 5)
        self.assertTrue(summary["transition"]["detected"])
        self.assertEqual(summary["transition"]["sample_index"], 5)
        self.assertEqual(summary["transition"]["from_status"], "Full")
        self.assertEqual(summary["transition"]["to_status"], "Discharging")
        self.assertEqual(summary["transition"]["to_capacity_pct"], 100)

        post = summary["post_unplug"]
        self.assertTrue(post["at_30s"]["reached"])
        self.assertEqual(post["at_30s"]["capacity_pct"], 100)
        self.assertEqual(post["at_30s"]["drop_from_pre_unplug_pct"], 0)
        self.assertTrue(post["at_60s"]["reached"])
        self.assertEqual(post["at_60s"]["capacity_pct"], 100)
        self.assertEqual(post["at_60s"]["drop_from_pre_unplug_pct"], 0)
        self.assertEqual(post["largest_downward_step_30s_pct"], 0)
        self.assertEqual(post["largest_downward_step_60s_pct"], 0)
        self.assertEqual(post["largest_downward_step_overall_pct"], 0)
        self.assertEqual(summary["failure_reasons"], [])

    def test_one_percent_step_after_hold_passes(self):
        # Holds 100% for 60 s (dt=0..60), then steps down 1% to 99% at dt=61..70.
        post_caps_after_60 = [100] * 61 + [99] * 10
        samples = build_unplug_sequence(
            pre_count=5,
            pre_status="Full",
            pre_cap=100,
            post_caps=post_caps_after_60,
            interval_s=1.0,
        )
        summary = bul.analyze_samples(samples, source="synthetic")

        self.assertTrue(summary["passed"])
        self.assertFalse(summary["physical_unplug_proof"])
        post = summary["post_unplug"]
        self.assertEqual(post["at_30s"]["capacity_pct"], 100)
        self.assertEqual(post["at_60s"]["capacity_pct"], 100)
        self.assertEqual(post["largest_downward_step_30s_pct"], 0)
        self.assertEqual(post["largest_downward_step_60s_pct"], 0)
        self.assertEqual(post["largest_downward_step_overall_pct"], 1)
        self.assertEqual(post["max_drop_from_baseline_overall_pct"], 1)

        # Also verify a 1% step right at the 60 s hold expiry boundary passes.
        post_caps_at_60 = [100] * 60 + [99] * 11
        samples_boundary = build_unplug_sequence(
            pre_count=5,
            pre_status="Full",
            pre_cap=100,
            post_caps=post_caps_at_60,
            interval_s=1.0,
        )
        summary_boundary = bul.analyze_samples(samples_boundary, source="synthetic")
        self.assertTrue(summary_boundary["passed"])
        self.assertEqual(summary_boundary["post_unplug"]["at_30s"]["capacity_pct"], 100)
        self.assertEqual(summary_boundary["post_unplug"]["at_60s"]["capacity_pct"], 99)
        self.assertEqual(summary_boundary["post_unplug"]["largest_downward_step_60s_pct"], 1)

    def test_gt_one_percent_drop_inside_30s_fails(self):
        # Single OCV sag jump from 100% -> 92% at dt=2 s.
        post_caps = [100, 100] + [92] * 65
        samples = build_unplug_sequence(
            pre_count=5,
            pre_status="Full",
            pre_cap=100,
            post_caps=post_caps,
            interval_s=1.0,
        )
        summary = bul.analyze_samples(samples, source="synthetic")

        self.assertFalse(summary["passed"])
        self.assertFalse(summary["physical_unplug_proof"])
        self.assertFalse(summary["checks"]["window_30s_within_1pct"])
        self.assertFalse(summary["checks"]["no_step_gt_1pct"])
        self.assertEqual(summary["post_unplug"]["at_30s"]["capacity_pct"], 92)
        self.assertEqual(summary["post_unplug"]["largest_downward_step_30s_pct"], 8)
        self.assertEqual(summary["post_unplug"]["max_drop_from_baseline_30s_pct"], 8)
        self.assertTrue(any("within 30s" in r for r in summary["failure_reasons"]))

        # Also verify two consecutive 1% drops (100 -> 99 -> 98) inside 30 s fails.
        multi_step_caps = [100] * 5 + [99] * 5 + [98] * 55
        multi_samples = build_unplug_sequence(
            pre_count=3,
            pre_status="Full",
            pre_cap=100,
            post_caps=multi_step_caps,
            interval_s=1.0,
        )
        multi_summary = bul.analyze_samples(multi_samples, source="synthetic")
        self.assertFalse(multi_summary["passed"])
        self.assertFalse(multi_summary["checks"]["window_30s_within_1pct"])
        self.assertEqual(multi_summary["post_unplug"]["largest_downward_step_30s_pct"], 1)
        self.assertEqual(multi_summary["post_unplug"]["max_drop_from_baseline_30s_pct"], 2)

    def test_no_unplug_transition_fails_explicitly(self):
        # Tethered the entire capture: Full 100%, never Discharging.
        tethered = [
            make_sample(t, 100, "Full", voltage_now=4451000, current_now=2000)
            for t in range(10)
        ]
        summary = bul.analyze_samples(tethered, source="synthetic")

        self.assertFalse(summary["passed"])
        self.assertFalse(summary["physical_unplug_proof"])
        self.assertTrue(summary["baseline"]["present"])
        self.assertEqual(summary["baseline"]["pre_unplug_status"], "Full")
        self.assertFalse(summary["transition"]["detected"])
        self.assertEqual(summary["transition"]["reason"], "no_discharging_transition")
        self.assertIn("no transition to Discharging occurred", summary["failure_reasons"])
        human = bul.format_human_summary(summary)
        self.assertIn("Transition to Discharging: NONE", human)

        # Also verify starting already Discharging fails without a baseline transition.
        already_discharging = [
            make_sample(t, 95, "Discharging", voltage_now=4250000, current_now=-400000)
            for t in range(40)
        ]
        summary_already = bul.analyze_samples(already_discharging, source="synthetic")
        self.assertFalse(summary_already["passed"])
        self.assertFalse(summary_already["baseline"]["present"])
        self.assertFalse(summary_already["transition"]["detected"])
        self.assertEqual(summary_already["transition"]["reason"], "already_discharging_at_start")

    def test_insufficient_post_unplug_window_and_replug_fail(self):
        short_samples = build_unplug_sequence(
            pre_count=5,
            pre_status="Full",
            pre_cap=100,
            post_seconds=15,
            interval_s=1.0,
        )
        short_summary = bul.analyze_samples(short_samples, source="synthetic")
        self.assertFalse(short_summary["passed"])
        self.assertFalse(short_summary["checks"]["post_unplug_min_duration_met"])
        self.assertFalse(short_summary["post_unplug"]["at_30s"]["reached"])

        # Replugged after 10 s of Discharging.
        replug_samples = [
            make_sample(0, 100, "Full"),
            make_sample(1, 100, "Full"),
        ]
        for t in range(2, 12):
            replug_samples.append(make_sample(t, 100, "Discharging"))
        for t in range(12, 50):
            replug_samples.append(make_sample(t, 100, "Charging"))
        replug_summary = bul.analyze_samples(replug_samples, source="synthetic")
        self.assertFalse(replug_summary["passed"])
        self.assertTrue(replug_summary["post_unplug"]["replugged_before_min_window"])
        self.assertFalse(replug_summary["checks"]["continuous_discharging_min_window"])


class TestBatteryUnplugReaderAndCLI(unittest.TestCase):
    """Isolated sysfs reader, bounded capture, and CLI exit-code tests."""

    def test_read_battery_sample_temp_sysfs_readonly_only(self):
        with tempfile.TemporaryDirectory(prefix="kk11-bat-sysfs-") as tmpdir:
            bat_dir = Path(tmpdir)
            (bat_dir / "capacity").write_text("100\n", encoding="utf-8")
            (bat_dir / "status").write_text("Full\n", encoding="utf-8")
            (bat_dir / "voltage_now").write_text("4451000\n", encoding="utf-8")
            (bat_dir / "current_now").write_text("2000\n", encoding="utf-8")

            opened = []
            real_open = os.open

            def spy_open(path, flags, *args, **kwargs):
                opened.append((Path(path), flags))
                return real_open(path, flags, *args, **kwargs)

            with mock.patch("battery_unplug_logger.os.open", side_effect=spy_open):
                sample = bul.read_battery_sample(
                    battery_dir=bat_dir,
                    clock_mono=lambda: 12.5,
                    clock_wall=lambda: 1797450000.0,
                )

            self.assertEqual(sample.capacity, 100)
            self.assertEqual(sample.status, "Full")
            self.assertEqual(sample.voltage_now, 4451000)
            self.assertEqual(sample.current_now, 2000)
            self.assertEqual(
                [(p.name, flags) for p, flags in opened],
                [(f, os.O_RDONLY) for f in bul.BATTERY_FIELDS],
            )

    def test_capture_live_enforces_timeout_and_cli_exit_codes(self):
        clock = FakeClock()

        def fake_reader(battery_dir=bul.BATTERY_SYSFS_DIR, *, clock_mono, clock_wall):
            dt = clock_mono() - clock.start_mono
            if dt < 3.0:
                return make_sample(clock_mono(), 100, "Full")
            return make_sample(clock_mono(), 100, "Discharging", 4320000, -400000)

        # Timeout shorter than duration stops cleanly with timeout_reached.
        timeout_summary = bul.capture_live(
            duration_s=90.0,
            interval_s=1.0,
            timeout_s=10.0,
            sample_fn=fake_reader,
            mono_fn=clock.mono,
            wall_fn=clock.wall,
            sleep_fn=clock.sleep,
        )
        self.assertEqual(timeout_summary["stop_reason"], "timeout_reached")
        self.assertFalse(timeout_summary["passed"])
        self.assertLessEqual(timeout_summary["elapsed_s"], 10.0)

        # Full 90 s passing run via CLI main() prints summary + JSON_SUMMARY and returns 0.
        pass_clock = FakeClock()

        def pass_reader(battery_dir=bul.BATTERY_SYSFS_DIR, *, clock_mono, clock_wall):
            dt = clock_mono() - pass_clock.start_mono
            if dt < 5.0:
                return make_sample(clock_mono(), 100, "Full")
            if dt < 66.0:
                return make_sample(clock_mono(), 100, "Discharging", 4320000, -400000)
            return make_sample(clock_mono(), 99, "Discharging", 4310000, -400000)

        stdout_pass = io.StringIO()
        with (
            mock.patch("battery_unplug_logger.read_battery_sample", side_effect=pass_reader),
            mock.patch("battery_unplug_logger.time.monotonic", side_effect=pass_clock.mono),
            mock.patch("battery_unplug_logger.time.time", side_effect=pass_clock.wall),
            mock.patch("battery_unplug_logger.time.sleep", side_effect=pass_clock.sleep),
            redirect_stdout(stdout_pass),
        ):
            rc_pass = bul.main(["--duration", "90", "--interval", "1", "--timeout", "105"])

        self.assertEqual(rc_pass, 0)
        out_text = stdout_pass.getvalue()
        self.assertIn("PASS", out_text)
        json_lines = [ln for ln in out_text.splitlines() if ln.startswith("JSON_SUMMARY=")]
        self.assertEqual(len(json_lines), 1)
        payload = json.loads(json_lines[0].split("=", 1)[1])
        self.assertTrue(payload["passed"])
        self.assertTrue(payload["physical_unplug_proof"])
        self.assertEqual(payload["post_unplug"]["at_30s"]["capacity_pct"], 100)
        self.assertEqual(payload["post_unplug"]["at_60s"]["capacity_pct"], 100)
        self.assertEqual(payload["post_unplug"]["largest_downward_step_overall_pct"], 1)

        # No transition via CLI main() returns 1 and explicitly reports no transition.
        notrans_clock = FakeClock()

        def notrans_reader(battery_dir=bul.BATTERY_SYSFS_DIR, *, clock_mono, clock_wall):
            return make_sample(clock_mono(), 100, "Full")

        stdout_fail = io.StringIO()
        with (
            mock.patch("battery_unplug_logger.read_battery_sample", side_effect=notrans_reader),
            mock.patch("battery_unplug_logger.time.monotonic", side_effect=notrans_clock.mono),
            mock.patch("battery_unplug_logger.time.time", side_effect=notrans_clock.wall),
            mock.patch("battery_unplug_logger.time.sleep", side_effect=notrans_clock.sleep),
            redirect_stdout(stdout_fail),
        ):
            rc_fail = bul.main(["--duration", "5", "--interval", "1", "--timeout", "10"])

        self.assertEqual(rc_fail, 1)
        fail_text = stdout_fail.getvalue()
        self.assertIn("Transition to Discharging: NONE", fail_text)
        fail_json = json.loads(
            [ln for ln in fail_text.splitlines() if ln.startswith("JSON_SUMMARY=")][0].split("=", 1)[1]
        )
        self.assertFalse(fail_json["passed"])
        self.assertFalse(fail_json["transition"]["detected"])

    def test_missing_sysfs_returns_two(self):
        err_buf = io.StringIO()
        with (
            mock.patch(
                "battery_unplug_logger.read_battery_sample",
                side_effect=FileNotFoundError("missing /sys/class/power_supply/battery"),
            ),
            redirect_stderr(err_buf),
        ):
            rc = bul.main(["--duration", "1", "--interval", "0.5", "--timeout", "2"])
        self.assertEqual(rc, 2)
        self.assertIn("ERROR", err_buf.getvalue())


if __name__ == "__main__":
    unittest.main()
