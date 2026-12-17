#!/usr/bin/python3
# SPDX-License-Identifier: BSD-3-Clause
"""Synthetic unit tests for usb_host_attach_logger.py.

IMPORTANT: Every test here uses synthetic sample sequences, fake clocks,
isolated temporary directories, or mocked subprocess outputs. Passing these
tests does NOT touch live USB hardware and NEVER constitutes physical USB host
proof for issue #79.
"""

import io
import json
import os
import subprocess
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

import usb_host_attach_logger as uhal  # noqa: E402


def make_service_dict(
    phase="waiting_helper",
    *,
    active_state="active",
    sub_state="running",
    main_pid=652,
    n_restarts=0,
):
    """Build synthetic service state dictionary."""
    if phase == "waiting_helper":
        comm = "kingkong-11-tty"
        cmdline = ["/usr/bin/python3", "/usr/local/sbin/kingkong-11-ttygs0-getty"]
    elif phase == "configured_agetty":
        comm = "agetty"
        cmdline = [
            "/usr/sbin/agetty",
            "--noreset",
            "--noclear",
            "--keep-baud",
            "115200,57600,38400,9600",
            "ttyGS0",
            "vt220",
        ]
    else:
        comm = ""
        cmdline = []

    return {
        "service": uhal.TTYGS0_SERVICE,
        "active_state": active_state,
        "sub_state": sub_state,
        "main_pid": main_pid,
        "n_restarts": n_restarts,
        "comm": comm,
        "cmdline": cmdline,
        "phase": phase,
    }


def make_locks_dict(*, console_locks=None):
    """Build synthetic lslocks summary dictionary."""
    locks = list(console_locks or [])
    return {
        "console_locks": locks,
        "console_flock_count": len(locks),
        "console_flock_held": any(
            str(lk.get("type", "")).upper() == "FLOCK" for lk in locks
        ),
        "pid1_console_flock_blocked": any(
            lk.get("pid") == 1
            or lk.get("blocker") is not None
            or "*" in str(lk.get("mode", ""))
            for lk in locks
        ),
    }


def make_sample(
    mono_s,
    *,
    udc_state="not attached",
    usb0_operstate="down",
    service_phase="waiting_helper",
    main_pid=652,
    console_locks=None,
    wall_base=1797460000.0,
):
    """Build a synthetic HostAttachSample."""
    wall_s = wall_base + float(mono_s)
    return uhal.HostAttachSample(
        mono_s=float(mono_s),
        wall_s=wall_s,
        wall_iso=uhal.format_wall_iso(wall_s),
        udc_states={"musb-hdrc.2.auto": udc_state},
        udc_configured=(udc_state == "configured"),
        usb0_operstate=usb0_operstate,
        service=make_service_dict(service_phase, main_pid=main_pid),
        locks=make_locks_dict(console_locks=console_locks),
    )


class FakeClock:
    """Deterministic monotonic/wall clock driven by sleep calls."""

    def __init__(self, start_mono=500.0, start_wall=1797460000.0):
        self.mono_val = start_mono
        self.start_mono = start_mono
        self.start_wall = start_wall

    def mono(self):
        return self.mono_val

    def wall(self):
        return self.start_wall + (self.mono_val - self.start_mono)

    def sleep(self, seconds):
        self.mono_val += max(0.0, seconds)


class TestUsbHostAttachAnalysis(unittest.TestCase):
    """Synthetic analysis tests for configured, not-attached, and transition cases."""

    def test_configured_case_passes_without_claiming_physical_proof(self):
        samples = [
            make_sample(
                t,
                udc_state="configured",
                usb0_operstate="up",
                service_phase="configured_agetty",
                main_pid=652,
            )
            for t in range(5)
        ]
        summary = uhal.analyze_samples(
            samples,
            source="synthetic",
            duration_limit_s=5.0,
            interval_s=1.0,
            stop_reason="duration_elapsed",
        )

        self.assertTrue(summary["passed"])
        self.assertTrue(summary["host_attachment_observed"])
        self.assertFalse(summary["physical_host_proof"])
        self.assertFalse(summary["ssh_tested"])
        self.assertTrue(summary["checks"]["udc_configured_observed"])
        self.assertTrue(summary["checks"]["usb0_up_while_configured"])
        self.assertTrue(summary["checks"]["service_configured_agetty_while_configured"])
        self.assertTrue(summary["checks"]["no_pid1_console_flock_blocked"])
        self.assertFalse(summary["service"]["transition"]["detected"])
        self.assertEqual(
            summary["service"]["transition"]["reason"],
            "started_already_configured_agetty",
        )

        # With require_transition=True, already-configured capture fails transition check.
        strict_summary = uhal.analyze_samples(
            samples,
            source="synthetic",
            require_transition=True,
        )
        self.assertFalse(strict_summary["passed"])
        self.assertFalse(strict_summary["checks"]["require_transition_satisfied"])

    def test_not_attached_case_fails_explicitly(self):
        samples = [
            make_sample(
                t,
                udc_state="not attached",
                usb0_operstate="down",
                service_phase="waiting_helper",
                main_pid=652,
            )
            for t in range(4)
        ]
        summary = uhal.analyze_samples(
            samples,
            source="synthetic",
            duration_limit_s=4.0,
            interval_s=1.0,
            stop_reason="duration_elapsed",
        )

        self.assertFalse(summary["passed"])
        self.assertFalse(summary["host_attachment_observed"])
        self.assertFalse(summary["physical_host_proof"])
        self.assertFalse(summary["checks"]["udc_configured_observed"])
        self.assertFalse(summary["checks"]["usb0_up_while_configured"])
        self.assertFalse(summary["checks"]["service_transition_observed"])
        self.assertTrue(
            any("no host attachment was observed" in r for r in summary["failure_reasons"])
        )
        human = uhal.format_human_summary(summary)
        self.assertIn("no host attachment was observed", human.lower())

    def test_service_transition_case_passes_and_records_transition(self):
        samples = [
            make_sample(0.0, udc_state="not attached", usb0_operstate="down", service_phase="waiting_helper", main_pid=652),
            make_sample(1.0, udc_state="not attached", usb0_operstate="down", service_phase="waiting_helper", main_pid=652),
            make_sample(2.0, udc_state="addressed", usb0_operstate="down", service_phase="waiting_helper", main_pid=652),
            make_sample(3.0, udc_state="configured", usb0_operstate="up", service_phase="configured_agetty", main_pid=652),
            make_sample(4.0, udc_state="configured", usb0_operstate="up", service_phase="configured_agetty", main_pid=652),
        ]
        summary = uhal.analyze_samples(
            samples,
            source="synthetic",
            require_transition=True,
            duration_limit_s=5.0,
            interval_s=1.0,
            stop_reason="duration_elapsed",
        )

        self.assertTrue(summary["passed"])
        self.assertTrue(summary["host_attachment_observed"])
        self.assertFalse(summary["physical_host_proof"])
        self.assertEqual(summary["udc"]["first_configured_sample_index"], 3)
        self.assertEqual(summary["udc"]["first_configured_elapsed_s"], 3.0)
        trans = summary["service"]["transition"]
        self.assertTrue(trans["detected"])
        self.assertEqual(trans["from_phase"], "waiting_helper")
        self.assertEqual(trans["to_phase"], "configured_agetty")
        self.assertEqual(trans["from_main_pid"], 652)
        self.assertEqual(trans["to_main_pid"], 652)
        self.assertEqual(trans["elapsed_from_start_s"], 3.0)

    def test_pid1_console_flock_blocked_and_missing_agetty_or_usb0_fail(self):
        # 1. PID 1 blocked on /dev/console flock fails even if UDC configured.
        blocked_samples = [
            make_sample(
                0.0,
                udc_state="configured",
                usb0_operstate="up",
                service_phase="configured_agetty",
                console_locks=[
                    {
                        "command": "systemd",
                        "pid": 1,
                        "type": "FLOCK",
                        "mode": "WRITE*",
                        "mandatory": False,
                        "path": "/dev/console",
                        "blocker": 25851,
                    },
                    {
                        "command": "(agetty)",
                        "pid": 25851,
                        "type": "FLOCK",
                        "mode": "WRITE",
                        "mandatory": False,
                        "path": "/dev/console",
                        "blocker": None,
                    },
                ],
            )
        ]
        blocked_summary = uhal.analyze_samples(blocked_samples, source="synthetic")
        self.assertFalse(blocked_summary["passed"])
        self.assertFalse(blocked_summary["checks"]["no_pid1_console_flock_blocked"])
        self.assertTrue(blocked_summary["locks"]["pid1_console_flock_blocked_ever"])

        # 2. UDC configured + usb0 down + service still waiting_helper fails.
        stuck_samples = [
            make_sample(
                t,
                udc_state="configured",
                usb0_operstate="down",
                service_phase="waiting_helper",
            )
            for t in range(3)
        ]
        stuck_summary = uhal.analyze_samples(stuck_samples, source="synthetic")
        self.assertFalse(stuck_summary["passed"])
        self.assertFalse(stuck_summary["checks"]["usb0_up_while_configured"])
        self.assertFalse(stuck_summary["checks"]["service_configured_agetty_while_configured"])

    def test_classify_service_phase_guards_against_pre_execve_and_wrong_tty(self):
        self.assertEqual(
            uhal.classify_service_phase(
                "active",
                "running",
                25851,
                "(agetty)",
                [],
            ),
            "other_process",
        )
        self.assertEqual(
            uhal.classify_service_phase(
                "active",
                "running",
                653,
                "agetty",
                ["/usr/sbin/agetty", "115200", "ttyS0", "vt220"],
            ),
            "other_process",
        )
        self.assertEqual(
            uhal.classify_service_phase(
                "active",
                "running",
                652,
                "agetty",
                ["/usr/sbin/agetty", "--noreset", "115200", "ttyGS0", "vt220"],
            ),
            "configured_agetty",
        )
        self.assertEqual(
            uhal.classify_service_phase(
                "active",
                "running",
                652,
                "kingkong-11-tty",
                ["/usr/bin/python3", "/usr/local/sbin/kingkong-11-ttygs0-getty"],
            ),
            "waiting_helper",
        )


class TestUsbHostAttachReaderAndCLI(unittest.TestCase):
    """Isolated temp-dir sysfs/proc parsing, read-only guard, and CLI tests."""

    def setUp(self):
        # Guardrail: unit tests must never touch live sysfs, proc, or subprocesses.
        self._guard_udc = mock.patch.object(
            uhal, "UDC_GLOB", "/nonexistent/isolated/udc/*/state"
        )
        self._guard_usb0 = mock.patch.object(
            uhal,
            "USB0_OPERSTATE_PATH",
            Path("/nonexistent/isolated/net/usb0/operstate"),
        )
        self._guard_proc = mock.patch.object(
            uhal, "PROC_ROOT", Path("/nonexistent/isolated/proc")
        )
        self._guard_run = mock.patch.object(
            uhal.subprocess,
            "run",
            side_effect=AssertionError("live subprocess.run forbidden in unit tests"),
        )
        for p in (self._guard_udc, self._guard_usb0, self._guard_proc, self._guard_run):
            p.start()
            self.addCleanup(p.stop)

    def test_isolated_readers_are_strictly_readonly_and_never_touch_hardware(self):
        with tempfile.TemporaryDirectory(prefix="kk11-usb-attach-") as tmpdir:
            root = Path(tmpdir)
            udc_state_file = root / "sys" / "udc" / "musb-hdrc.2.auto" / "state"
            udc_state_file.parent.mkdir(parents=True)
            udc_state_file.write_text("configured\n", encoding="utf-8")

            usb0_oper = root / "sys" / "net" / "usb0" / "operstate"
            usb0_oper.parent.mkdir(parents=True)
            usb0_oper.write_text("up\n", encoding="utf-8")

            proc_pid = root / "proc" / "652"
            proc_pid.mkdir(parents=True)
            (proc_pid / "comm").write_text("agetty\n", encoding="utf-8")
            (proc_pid / "cmdline").write_bytes(
                b"/usr/sbin/agetty\x00--noreset\x00ttyGS0\x00vt220\x00"
            )

            commands_run = []

            def fake_run(cmd, **kwargs):
                commands_run.append(list(cmd))
                if cmd[0] == "systemctl":
                    return subprocess.CompletedProcess(
                        cmd,
                        0,
                        stdout=(
                            "ActiveState=active\n"
                            "SubState=running\n"
                            "MainPID=652\n"
                            "NRestarts=0\n"
                        ),
                        stderr="",
                    )
                if cmd[0] == "lslocks":
                    return subprocess.CompletedProcess(
                        cmd,
                        0,
                        stdout=json.dumps(
                            {
                                "locks": [
                                    {
                                        "command": "pipewire",
                                        "pid": 720,
                                        "type": "FLOCK",
                                        "mode": "WRITE",
                                        "m": False,
                                        "path": "/run/user/1000/pipewire-0.lock",
                                        "blocker": None,
                                    }
                                ]
                            }
                        ),
                        stderr="",
                    )
                raise AssertionError(f"unexpected command: {cmd}")

            opened = []
            real_open = os.open

            def spy_open(path, flags, *args, **kwargs):
                opened.append((str(path), flags))
                return real_open(path, flags, *args, **kwargs)

            with mock.patch("usb_host_attach_logger.os.open", side_effect=spy_open):
                sample = uhal.read_host_attach_sample(
                    udc_glob=str(root / "sys" / "udc" / "*" / "state"),
                    usb0_operstate_path=usb0_oper,
                    proc_root=root / "proc",
                    run_fn=fake_run,
                    clock_mono=lambda: 10.0,
                    clock_wall=lambda: 1797460010.0,
                )

            self.assertEqual(sample.udc_states, {"musb-hdrc.2.auto": "configured"})
            self.assertTrue(sample.udc_configured)
            self.assertEqual(sample.usb0_operstate, "up")
            self.assertEqual(sample.service["phase"], "configured_agetty")
            self.assertEqual(sample.locks["console_flock_count"], 0)
            self.assertFalse(sample.locks["pid1_console_flock_blocked"])

            # Verify strictly O_RDONLY and never /dev/console or live sysfs.
            self.assertTrue(opened)
            for path_str, flags in opened:
                self.assertEqual(flags, os.O_RDONLY)
                self.assertNotEqual(path_str, "/dev/console")
                self.assertTrue(path_str.startswith(str(root)))

            # Verify only read-only systemctl show and lslocks --json were invoked.
            self.assertEqual(commands_run[0][:2], ["systemctl", "show"])
            self.assertEqual(commands_run[1][:2], ["lslocks", "--json"])

    def test_cli_service_transition_not_attached_timeout_and_missing_udc(self):
        # 1. Service transition case via CLI main() -> rc=0 with --require-transition --stop-on-pass.
        trans_clock = FakeClock()

        def trans_reader(**kwargs):
            dt = trans_clock.mono() - trans_clock.start_mono
            if dt < 2.0:
                return make_sample(
                    trans_clock.mono(),
                    udc_state="not attached",
                    usb0_operstate="down",
                    service_phase="waiting_helper",
                    main_pid=652,
                )
            return make_sample(
                trans_clock.mono(),
                udc_state="configured",
                usb0_operstate="up",
                service_phase="configured_agetty",
                main_pid=652,
            )

        out_pass = io.StringIO()
        with (
            mock.patch("usb_host_attach_logger.read_host_attach_sample", side_effect=trans_reader),
            mock.patch("usb_host_attach_logger.time.monotonic", side_effect=trans_clock.mono),
            mock.patch("usb_host_attach_logger.time.time", side_effect=trans_clock.wall),
            mock.patch("usb_host_attach_logger.time.sleep", side_effect=trans_clock.sleep),
            redirect_stdout(out_pass),
        ):
            rc_pass = uhal.main(
                [
                    "--duration",
                    "10",
                    "--interval",
                    "1",
                    "--timeout",
                    "15",
                    "--require-transition",
                    "--stop-on-pass",
                ]
            )

        self.assertEqual(rc_pass, 0)
        text_pass = out_pass.getvalue()
        payload_pass = json.loads(
            [ln for ln in text_pass.splitlines() if ln.startswith("JSON_SUMMARY=")][0].split("=", 1)[1]
        )
        self.assertTrue(payload_pass["passed"])
        self.assertTrue(payload_pass["host_attachment_observed"])
        self.assertTrue(payload_pass["service"]["transition"]["detected"])
        self.assertEqual(payload_pass["stop_reason"], "passed_early")
        self.assertFalse(payload_pass["ssh_tested"])

        # 2. Not-attached case bounded by timeout -> rc=1 and says no host attachment observed.
        na_clock = FakeClock()

        def na_reader(**kwargs):
            return make_sample(
                na_clock.mono(),
                udc_state="not attached",
                usb0_operstate="down",
                service_phase="waiting_helper",
                main_pid=652,
            )

        out_fail = io.StringIO()
        with (
            mock.patch("usb_host_attach_logger.read_host_attach_sample", side_effect=na_reader),
            mock.patch("usb_host_attach_logger.time.monotonic", side_effect=na_clock.mono),
            mock.patch("usb_host_attach_logger.time.time", side_effect=na_clock.wall),
            mock.patch("usb_host_attach_logger.time.sleep", side_effect=na_clock.sleep),
            redirect_stdout(out_fail),
        ):
            rc_fail = uhal.main(["--duration", "30", "--interval", "1", "--timeout", "2"])

        self.assertEqual(rc_fail, 1)
        text_fail = out_fail.getvalue()
        self.assertIn("no host attachment was observed", text_fail.lower())
        payload_fail = json.loads(
            [ln for ln in text_fail.splitlines() if ln.startswith("JSON_SUMMARY=")][0].split("=", 1)[1]
        )
        self.assertFalse(payload_fail["passed"])
        self.assertFalse(payload_fail["host_attachment_observed"])
        self.assertEqual(payload_fail["stop_reason"], "timeout_reached")
        self.assertLessEqual(payload_fail["elapsed_s"], 2.0)

        # 3. Missing UDC state files -> rc=2.
        err_buf = io.StringIO()
        with (
            mock.patch(
                "usb_host_attach_logger.read_host_attach_sample",
                side_effect=FileNotFoundError("no UDC state files"),
            ),
            redirect_stderr(err_buf),
        ):
            rc_err = uhal.main(["--duration", "1", "--interval", "0.5", "--timeout", "2"])
        self.assertEqual(rc_err, 2)
        self.assertIn("ERROR", err_buf.getvalue())


if __name__ == "__main__":
    unittest.main()
