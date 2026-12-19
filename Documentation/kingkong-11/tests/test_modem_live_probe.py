#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
"""Host unit tests for Documentation/kingkong-11/kingkong-11-modem-probe (#97).

All filesystem paths, sysfs/proc/debugfs fixtures, modinfo outputs, and
insmod/rmmod commands are synthetic or mocked inside temporary directories.
Passing these tests validates argument gating, precondition checks, log
parsing, and reversible cycle orchestration ONLY and never runs a live modem
probe.
"""

from __future__ import annotations

import dataclasses
import importlib.machinery
import importlib.util
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from unittest import mock

sys.dont_write_bytecode = True

DOC_DIR = Path(__file__).resolve().parent.parent
PROBE_SCRIPT = DOC_DIR / "kingkong-11-modem-probe"
PREFLIGHT_DOC = DOC_DIR / "MODEM-LIVE-PROBE-PREFLIGHT.md"


def load_probe_module():
    """Load kingkong-11-modem-probe without writing bytecode."""
    loader = importlib.machinery.SourceFileLoader(
        "kingkong_11_modem_probe", str(PROBE_SCRIPT)
    )
    spec = importlib.util.spec_from_loader(loader.name, loader)
    assert spec is not None
    module = importlib.util.module_from_spec(spec)
    sys.modules[loader.name] = module
    loader.exec_module(module)
    return module


probe = load_probe_module()


def _make_fake_env(
    root: Path,
    *,
    kernel_release: str = "7.3.8-gtest1234",
    proc_modules: str = "cfg80211 100000 0 - Live 0x0\n",
    wwan0_present: bool = False,
    builtin_wwan: bool = False,
    include_wwan_ko: bool = True,
    include_clocks: bool = True,
    dt_present: bool = True,
) -> tuple[Path, object]:
    """Create an isolated temporary sysfs/proc/module fixture tree."""
    mod_dir = root / "modules"
    mod_dir.mkdir(parents=True, exist_ok=True)
    for mod_name, ko_file in probe.MODULE_LOAD_ORDER:
        if mod_name == "wwan" and not include_wwan_ko:
            continue
        (mod_dir / ko_file).write_bytes(b"\x7fELFfake-ko")

    proc_dir = root / "proc"
    proc_dir.mkdir(parents=True, exist_ok=True)
    boot_id = proc_dir / "boot_id"
    boot_id.write_text("11111111-2222-3333-4444-555555555555\n", encoding="utf-8")
    uptime = proc_dir / "uptime"
    uptime.write_text("1234.56 4000.00\n", encoding="utf-8")
    modules_file = proc_dir / "modules"
    modules_file.write_text(proc_modules, encoding="utf-8")
    irq_file = proc_dir / "interrupts"
    irq_file.write_text("10: 0 GICv3 42 Level arch_timer\n", encoding="utf-8")

    clk_file = root / "clk_summary"
    if include_clocks:
        clk_lines = [
            "                                 enable  prepare  protect                                duty  hardware",
            "   clock                          count    count    count        rate   accuracy phase  cycle    enable",
            "-------------------------------------------------------------------------------------------------------",
            " clk26m                               1        1        0    26000000          0     0  50000         Y",
        ]
        for g in probe.REQUIRED_DPMAIF_GATES + probe.REQUIRED_CCIF_GATES:
            clk_lines.append(f"    {g:<28} 0 0 0 26000000 0 0 50000 N")
        clk_file.write_text("\n".join(clk_lines) + "\n", encoding="utf-8")
    else:
        clk_file.write_text(" clk26m 1 1 0 26000000 0 0 50000 Y\n ifrao_therm 0 0 0 26000000 0 0 50000 Y\n", encoding="utf-8")

    sys_net = root / "sys_net"
    sys_net.mkdir(parents=True, exist_ok=True)
    if wwan0_present:
        (sys_net / "wwan0").mkdir()

    sys_wwan = root / "sys_module_wwan"
    if builtin_wwan:
        sys_wwan.mkdir()

    dt_dpmaif = root / "dt_dpmaif"
    dt_md = root / "dt_md"
    if dt_present:
        dt_dpmaif.mkdir()
        dt_md.mkdir()

    dt_atag_boot = root / "atag,boot"
    dt_atag_boot.write_bytes(
        (16).to_bytes(4, "little")
        + (0x41000802).to_bytes(4, "little")
        + (0).to_bytes(4, "little")
        + (2).to_bytes(4, "little")
    )

    paths = probe.SystemPaths(
        boot_id=boot_id,
        uptime=uptime,
        proc_modules=modules_file,
        proc_interrupts=irq_file,
        clk_summary=clk_file,
        sys_net=sys_net,
        sys_module_wwan=sys_wwan,
        dt_dpmaif=dt_dpmaif,
        dt_mddriver=dt_md,
        dt_atag_boot=dt_atag_boot,
    )
    return mod_dir, paths


class FakeRunner:
    """Mock subprocess runner recording all invoked commands."""

    def __init__(
        self,
        *,
        vermagic_map: dict[str, str] | None = None,
        default_vermagic: str = "7.3.8-gtest1234 SMP preempt mod_unload aarch64",
        modinfo_params: str = (
            "parm:           allow_md1_release:bool\n"
            "parm:           allow_dpmaif_probe:bool\n"
            "parm:           fs_scratch_roots:bool\n"
            "parm:           fs_real_roots:bool\n"
        ),
        fail_insmod_target: str | None = None,
        dmesg_before: str = "[    0.000000] Booting Linux\n",
        dmesg_after: str = "",
        ip_link_during_observe: str = "9: wwan0: <POINTOPOINT,NOARP> mtu 1500 state DOWN\n",
        paths: object | None = None,
    ) -> None:
        self.calls: list[tuple[str, ...]] = []
        self.vermagic_map = vermagic_map or {}
        self.default_vermagic = default_vermagic
        self.modinfo_params = modinfo_params
        self.fail_insmod_target = fail_insmod_target
        self.dmesg_before = dmesg_before
        self.dmesg_after = dmesg_after
        self.dmesg_calls = 0
        self.ip_link_during_observe = ip_link_during_observe
        self.paths = paths
        self.loaded_modules: list[str] = []

    def __call__(self, argv: list[str] | tuple[str, ...], _timeout_s: float):
        cmd = tuple(str(a) for a in argv)
        self.calls.append(cmd)
        prog = Path(cmd[0]).name

        if prog == "modinfo":
            flag = cmd[1]
            ko = Path(cmd[2]).name
            if flag == "-F" and cmd[2] == "vermagic":
                ko = Path(cmd[3]).name
                vm = self.vermagic_map.get(ko, self.default_vermagic)
                return probe.CmdResult(cmd, 0, vm + "\n", "")
            if flag == "-p":
                return probe.CmdResult(cmd, 0, self.modinfo_params, "")
            return probe.CmdResult(cmd, 1, "", "unsupported modinfo call")

        if prog == "insmod":
            ko = Path(cmd[1]).name
            if self.fail_insmod_target and ko == self.fail_insmod_target:
                return probe.CmdResult(cmd, 1, "", f"insmod failed on {ko}")
            mod_name = ko[:-3].replace("-", "_")
            self.loaded_modules.append(mod_name)
            return probe.CmdResult(cmd, 0, "", "")

        if prog == "rmmod":
            mod_name = cmd[1].replace("-", "_")
            if mod_name in self.loaded_modules:
                self.loaded_modules.remove(mod_name)
            return probe.CmdResult(cmd, 0, "", "")

        if prog == "dmesg":
            self.dmesg_calls += 1
            text = self.dmesg_before if self.dmesg_calls == 1 else self.dmesg_after
            return probe.CmdResult(cmd, 0, text, "")

        if prog == "ip":
            if "wwan0" in cmd and self.loaded_modules:
                return probe.CmdResult(cmd, 0, self.ip_link_during_observe, "")
            if "wwan0" in cmd:
                return probe.CmdResult(cmd, 1, "", "Device \"wwan0\" does not exist.")
            return probe.CmdResult(cmd, 0, "1: lo: <LOOPBACK,UP> state UNKNOWN\n", "")

        return probe.CmdResult(cmd, 127, "", f"unexpected command {prog}")


class TestArgumentGating(unittest.TestCase):
    def test_refuses_missing_mode_or_sensitive_root_mode(self) -> None:
        with redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as cm:
            probe.main([])
        self.assertEqual(cm.exception.code, 2)

        with redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as cm2:
            probe.main(["--dry-run"])
        self.assertEqual(cm2.exception.code, 2)

        with redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as cm3:
            probe.main(["--dry-run", "--execute-live", "--sensitive-root-mode", "option-a-tmpfs"])
        self.assertEqual(cm3.exception.code, 2)

        with self.assertRaises(ValueError):
            probe.validate_mode_token(None)

    def test_rejects_disallowed_or_path_like_sensitive_root_mode(self) -> None:
        bad_modes = (
            "",
            "   ",
            "none",
            "NONE",
            "unset",
            "null",
            "auto",
            "default",
            "/mnt/vendor/nvdata",
            "Z:\\NVRAM",
            "a..b",
            "bad mode",
            "-leading-dash",
            "_leading_underscore",
            "a" * 33,
        )
        for bad in bad_modes:
            out = io.StringIO()
            err = io.StringIO()
            with redirect_stdout(out), redirect_stderr(err):
                rc = probe.main(["--dry-run", f"--sensitive-root-mode={bad}"])
            self.assertEqual(rc, 2, f"expected rc=2 for mode {bad!r}")

    def test_rejects_unbounded_observe_seconds(self) -> None:
        for bad in ("0", "-5", "120.1", "240", "nan", "NaN", "inf", "-inf"):
            err = io.StringIO()
            with redirect_stderr(err):
                rc = probe.main(
                    [
                        "--dry-run",
                        "--sensitive-root-mode",
                        "option-a-tmpfs",
                        f"--observe-seconds={bad}",
                    ]
                )
            self.assertEqual(rc, 2, f"expected rc=2 for observe-seconds {bad!r}")

        with redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as cm:
            probe.main(
                [
                    "--dry-run",
                    "--sensitive-root-mode",
                    "option-a-tmpfs",
                    "--observe-seconds",
                    "not-a-float",
                ]
            )
        self.assertEqual(cm.exception.code, 2)

        with tempfile.TemporaryDirectory() as tmp:
            mod_dir, paths = _make_fake_env(Path(tmp))
            runner = FakeRunner()
            for good in ("0.1", "120"):
                out = io.StringIO()
                with redirect_stdout(out), mock.patch.object(
                    probe.os, "uname", return_value=type("U", (), {"release": "7.3.8-gtest1234"})()
                ):
                    rc = probe.main(
                        [
                            "--dry-run",
                            "--sensitive-root-mode",
                            "option-a-tmpfs",
                            "--module-dir",
                            str(mod_dir),
                            "--observe-seconds",
                            good,
                        ],
                        run_cmd=runner,
                        paths=paths,
                    )
                self.assertEqual(rc, 0, f"expected boundary {good!r} to pass: {out.getvalue()}")

    def test_rejects_invalid_fs_mode_param(self) -> None:
        for bad in ("", "1bad", "bad-param", "a" * 33, "foo=bar", "path/to/x"):
            err = io.StringIO()
            with redirect_stderr(err):
                rc = probe.main(
                    [
                        "--dry-run",
                        "--sensitive-root-mode",
                        "option-a-tmpfs",
                        "--fs-mode-param",
                        bad,
                    ]
                )
            self.assertEqual(rc, 2, f"expected rc=2 for fs-mode-param {bad!r}")

    def test_execute_live_refuses_missing_any_guard_and_never_runs_insmod(self) -> None:
        with self.assertRaises(ValueError):
            probe.validate_owner_decision(None)

        with tempfile.TemporaryDirectory() as tmp:
            mod_dir, paths = _make_fake_env(Path(tmp))
            runner = FakeRunner()
            base_args = [
                "--execute-live",
                "--sensitive-root-mode",
                "option-a-tmpfs",
                "--module-dir",
                str(mod_dir),
            ]
            all_guards_no_moddir = [
                "--execute-live",
                "--sensitive-root-mode",
                "option-a-tmpfs",
                "--confirm-live-probe",
                "CONFIRM",
                "--owner-decision",
                "issue96-opt-a",
                "--allow-md1-release",
                "--allow-dpmaif-probe",
            ]
            variants = [
                base_args,
                base_args + ["--confirm-live-probe", "YES"],
                base_args + ["--confirm-live-probe", "CONFIRM"],
                base_args + ["--confirm-live-probe", "CONFIRM", "--owner-decision", ""],
                base_args + ["--confirm-live-probe", "CONFIRM", "--owner-decision", "   "],
                base_args + ["--confirm-live-probe", "CONFIRM", "--owner-decision", "../bad"],
                base_args + ["--confirm-live-probe", "CONFIRM", "--owner-decision", "bad token"],
                base_args + ["--confirm-live-probe", "CONFIRM", "--owner-decision", "a" * 33],
                base_args + ["--confirm-live-probe", "CONFIRM", "--owner-decision", "issue96-opt-a"],
                base_args
                + [
                    "--confirm-live-probe",
                    "CONFIRM",
                    "--owner-decision",
                    "issue96-opt-a",
                    "--allow-md1-release",
                ],
                base_args
                + [
                    "--confirm-live-probe",
                    "CONFIRM",
                    "--owner-decision",
                    "issue96-opt-a",
                    "--allow-dpmaif-probe",
                ],
                all_guards_no_moddir,
                all_guards_no_moddir + ["--module-dir", str(mod_dir), "--parse-log", str(Path(tmp) / "x.log")],
            ]
            for argv in variants:
                err = io.StringIO()
                with redirect_stderr(err):
                    rc = probe.main(
                        argv, run_cmd=runner, paths=paths, geteuid_fn=lambda: 0
                    )
                self.assertEqual(rc, 2, f"should fail gating for {argv}")
                self.assertEqual(runner.calls, [])

    def test_dry_run_parse_log_missing_or_leaky_returns_two(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            mod_dir, paths = _make_fake_env(root)
            runner = FakeRunner()

            err = io.StringIO()
            with redirect_stdout(io.StringIO()), redirect_stderr(err), mock.patch.object(
                probe.os, "uname", return_value=type("U", (), {"release": "7.3.8-gtest1234"})()
            ):
                rc_missing = probe.main(
                    [
                        "--dry-run",
                        "--sensitive-root-mode",
                        "option-a-tmpfs",
                        "--module-dir",
                        str(mod_dir),
                        "--parse-log",
                        str(root / "missing.log"),
                    ],
                    run_cmd=runner,
                    paths=paths,
                )
            self.assertEqual(rc_missing, 2)
            self.assertIn("ERROR:", err.getvalue())

            leaky_log = root / "leaky.log"
            leaky_log.write_text(
                "MDSS EX_OVERVIEW v5: verno=0x1 cores=1 core=MCU ex_type=0x50 class=0 elm=0x0 "
                "sys=(0,0) code=(0x1,0x2,0x3) pc=0x0 lr=0x0 addr=0x0 line=42 "
                "offender=NONE file=mcu/nvdata_leak.c\n",
                encoding="utf-8",
            )
            err2 = io.StringIO()
            with redirect_stdout(io.StringIO()), redirect_stderr(err2), mock.patch.object(
                probe.os, "uname", return_value=type("U", (), {"release": "7.3.8-gtest1234"})()
            ):
                rc_leaky = probe.main(
                    [
                        "--dry-run",
                        "--sensitive-root-mode",
                        "option-a-tmpfs",
                        "--module-dir",
                        str(mod_dir),
                        "--parse-log",
                        str(leaky_log),
                    ],
                    run_cmd=runner,
                    paths=paths,
                )
            self.assertEqual(rc_leaky, 2)
            self.assertIn("sanitization violation", err2.getvalue())

    def test_execute_live_refuses_non_root(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            mod_dir, paths = _make_fake_env(Path(tmp))
            runner = FakeRunner()
            err = io.StringIO()
            with redirect_stderr(err):
                rc = probe.main(
                    [
                        "--execute-live",
                        "--sensitive-root-mode",
                        "option-a-tmpfs",
                        "--confirm-live-probe",
                        "CONFIRM",
                        "--owner-decision",
                        "issue96-opt-a",
                        "--allow-md1-release",
                        "--allow-dpmaif-probe",
                        "--module-dir",
                        str(mod_dir),
                    ],
                    run_cmd=runner,
                    paths=paths,
                    geteuid_fn=lambda: 1000,
                )
            self.assertEqual(rc, 1)
            self.assertIn("root_privilege", err.getvalue())
            self.assertFalse(any(Path(c[0]).name == "insmod" for c in runner.calls))


class TestPreconditionsAndDryRun(unittest.TestCase):
    def test_dry_run_passes_when_all_preconditions_met(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            mod_dir, paths = _make_fake_env(Path(tmp))
            runner = FakeRunner()
            out = io.StringIO()
            with redirect_stdout(out), mock.patch.object(
                probe.os, "uname", return_value=type("U", (), {"release": "7.3.8-gtest1234"})()
            ):
                rc = probe.main(
                    [
                        "--dry-run",
                        "--sensitive-root-mode",
                        "option-a-tmpfs",
                        "--module-dir",
                        str(mod_dir),
                        "--observe-seconds",
                        "30",
                    ],
                    run_cmd=runner,
                    paths=paths,
                )
            self.assertEqual(rc, 0, out.getvalue())

    def test_refuses_when_wwan0_already_exists(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            mod_dir, paths = _make_fake_env(Path(tmp), wwan0_present=True)
            runner = FakeRunner()
            out = io.StringIO()
            with redirect_stdout(out), mock.patch.object(
                probe.os, "uname", return_value=type("U", (), {"release": "7.3.8-gtest1234"})()
            ):
                rc = probe.main(
                    [
                        "--dry-run",
                        "--sensitive-root-mode",
                        "option-a-tmpfs",
                        "--module-dir",
                        str(mod_dir),
                    ],
                    run_cmd=runner,
                    paths=paths,
                )
            self.assertEqual(rc, 1)
            self.assertIn("[FAIL] wwan0_absent", out.getvalue())

    def test_dry_run_with_parse_log_emits_sanitized_summary(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            mod_dir, paths = _make_fake_env(root)
            log_file = root / "sample.log"
            log_file.write_text(
                "Q4 FS[1] RX/TX: len=80 seq=0 op=0x1001 status=-16 reply_len=32 class=sensitive:protect-f (policy-denied)\n"
                "post-release (hs_rc=-71 fsm=3 fail=2): boot0=0x5443000c (exp=0x5443000c, ok) boot1=0x53320000 irq=(31,1) wdt_irq=0 rchnum=0x18012 ex=1\n"
                "MD1 MTCMOS powered OFF (con=0x0 sta=0x0)\n",
                encoding="utf-8",
            )
            runner = FakeRunner()
            out = io.StringIO()
            with redirect_stdout(out), mock.patch.object(
                probe.os, "uname", return_value=type("U", (), {"release": "7.3.8-gtest1234"})()
            ):
                rc = probe.main(
                    [
                        "--dry-run",
                        "--sensitive-root-mode",
                        "option-a-tmpfs",
                        "--module-dir",
                        str(mod_dir),
                        "--parse-log",
                        str(log_file),
                    ],
                    run_cmd=runner,
                    paths=paths,
                )
            self.assertEqual(rc, 0, out.getvalue())
            text = out.getvalue()
            self.assertIn("Parsed Log Summary:", text)
            self.assertIn("0x1001(OPEN)->-16[sensitive:protect-f]", text)
            self.assertIn("DRY-RUN MODE: zero hardware calls", text)
            self.assertIn("sensitive_root_mode=option-a-tmpfs", text)
            self.assertIn("[PASS] module_vermagic_match", text)
            self.assertIn("[PASS] infracfg_ao_clock_gates", text)
            self.assertIn("[PASS] no_modem_modules_loaded", text)
            self.assertFalse(any(Path(c[0]).name in ("insmod", "rmmod") for c in runner.calls))

    def test_refuses_kpoc_bootmode(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            mod_dir, paths = _make_fake_env(Path(tmp))
            paths.dt_atag_boot.write_bytes(
                (16).to_bytes(4, "little")
                + (0x41000802).to_bytes(4, "little")
                + (8).to_bytes(4, "little")
                + (2).to_bytes(4, "little")
            )
            runner = FakeRunner()
            out = io.StringIO()
            err = io.StringIO()
            with redirect_stdout(out), redirect_stderr(err), mock.patch.object(
                probe.os, "uname", return_value=type("U", (), {"release": "7.3.8-gtest1234"})()
            ):
                rc = probe.main(
                    [
                        "--dry-run",
                        "--sensitive-root-mode",
                        "option-a-tmpfs",
                        "--module-dir",
                        str(mod_dir),
                    ],
                    run_cmd=runner,
                    paths=paths,
                    geteuid_fn=lambda: 0,
                )
            self.assertEqual(rc, 1)
            self.assertIn("lk_normal_bootmode", out.getvalue())
            self.assertIn("bootmode=0x8", out.getvalue())

    def test_refuses_vermagic_mismatch(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            mod_dir, paths = _make_fake_env(Path(tmp))
            runner = FakeRunner(
                vermagic_map={
                    "mtk-md1-boot.ko": "7.3.8-gwrong SMP preempt mod_unload aarch64"
                }
            )
            out = io.StringIO()
            err = io.StringIO()
            with redirect_stdout(out), redirect_stderr(err), mock.patch.object(
                probe.os, "uname", return_value=type("U", (), {"release": "7.3.8-gtest1234"})()
            ):
                rc = probe.main(
                    [
                        "--dry-run",
                        "--sensitive-root-mode",
                        "option-a-tmpfs",
                        "--module-dir",
                        str(mod_dir),
                    ],
                    run_cmd=runner,
                    paths=paths,
                )
            self.assertEqual(rc, 1)
            self.assertIn("[FAIL] module_vermagic_match", out.getvalue())

            # Also verify live execution refuses before any insmod.
            with redirect_stderr(err), mock.patch.object(
                probe.os, "uname", return_value=type("U", (), {"release": "7.3.8-gtest1234"})()
            ):
                rc_live = probe.main(
                    [
                        "--execute-live",
                        "--sensitive-root-mode",
                        "option-a-tmpfs",
                        "--confirm-live-probe",
                        "CONFIRM",
                        "--owner-decision",
                        "issue96-opt-a",
                        "--allow-md1-release",
                        "--allow-dpmaif-probe",
                        "--module-dir",
                        str(mod_dir),
                    ],
                    run_cmd=runner,
                    paths=paths,
                    geteuid_fn=lambda: 0,
                )
            self.assertEqual(rc_live, 1)
            self.assertFalse(any(Path(c[0]).name == "insmod" for c in runner.calls))

    def test_refuses_when_modem_modules_already_loaded(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            mod_dir, paths = _make_fake_env(
                Path(tmp),
                proc_modules="mtk_ccci_probe 32768 0 - Live 0x0\nmtk_ccci_hs 45056 0 - Live 0x0\n",
            )
            runner = FakeRunner()
            out = io.StringIO()
            with redirect_stdout(out), mock.patch.object(
                probe.os, "uname", return_value=type("U", (), {"release": "7.3.8-gtest1234"})()
            ):
                rc = probe.main(
                    [
                        "--dry-run",
                        "--sensitive-root-mode",
                        "option-a-tmpfs",
                        "--module-dir",
                        str(mod_dir),
                    ],
                    run_cmd=runner,
                    paths=paths,
                )
            self.assertEqual(rc, 1)
            self.assertIn("[FAIL] no_modem_modules_loaded", out.getvalue())
            self.assertIn("mtk_ccci_hs, mtk_ccci_probe", out.getvalue())

    def test_fails_when_infracfg_ao_clock_gates_missing(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            mod_dir, paths = _make_fake_env(Path(tmp), include_clocks=False)
            runner = FakeRunner()
            out = io.StringIO()
            with redirect_stdout(out), mock.patch.object(
                probe.os, "uname", return_value=type("U", (), {"release": "7.3.8-gtest1234"})()
            ):
                rc = probe.main(
                    [
                        "--dry-run",
                        "--sensitive-root-mode",
                        "option-a-tmpfs",
                        "--module-dir",
                        str(mod_dir),
                    ],
                    run_cmd=runner,
                    paths=paths,
                )
            self.assertEqual(rc, 1)
            self.assertIn("[FAIL] infracfg_ao_clock_gates", out.getvalue())
            self.assertIn("ifrao_dpmaif_main", out.getvalue())

    def test_fails_when_driver_missing_fs_mode_param(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            mod_dir, paths = _make_fake_env(Path(tmp))
            runner = FakeRunner(
                modinfo_params=(
                    "parm:           allow_md1_release:bool\n"
                    "parm:           allow_dpmaif_probe:bool\n"
                )
            )
            out = io.StringIO()
            with redirect_stdout(out), mock.patch.object(
                probe.os, "uname", return_value=type("U", (), {"release": "7.3.8-gtest1234"})()
            ):
                rc = probe.main(
                    [
                        "--dry-run",
                        "--sensitive-root-mode",
                        "option-a-tmpfs",
                        "--module-dir",
                        str(mod_dir),
                    ],
                    run_cmd=runner,
                    paths=paths,
                )
            self.assertEqual(rc, 1)
            self.assertIn("[FAIL] driver_guard_params", out.getvalue())
            self.assertIn("fs_scratch_roots", out.getvalue())

    def test_allows_builtin_wwan_when_flag_and_sysfs_present(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            mod_dir, paths = _make_fake_env(
                Path(tmp), include_wwan_ko=False, builtin_wwan=True
            )
            runner = FakeRunner()
            out = io.StringIO()
            with redirect_stdout(out), mock.patch.object(
                probe.os, "uname", return_value=type("U", (), {"release": "7.3.8-gtest1234"})()
            ):
                rc = probe.main(
                    [
                        "--dry-run",
                        "--sensitive-root-mode",
                        "option-a-tmpfs",
                        "--module-dir",
                        str(mod_dir),
                        "--allow-builtin-wwan",
                    ],
                    run_cmd=runner,
                    paths=paths,
                )
            self.assertEqual(rc, 0, out.getvalue())
            self.assertIn("insmod wwan.ko (or skip if CONFIG_WWAN=y)", out.getvalue())

    def test_fails_when_module_dir_unset_missing_or_ko_absent(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            _, paths = _make_fake_env(root, include_wwan_ko=False, builtin_wwan=False)
            runner = FakeRunner()

            out_unset = io.StringIO()
            with redirect_stdout(out_unset), mock.patch.object(
                probe.os, "uname", return_value=type("U", (), {"release": "7.3.8-gtest1234"})()
            ):
                rc_unset = probe.main(
                    ["--dry-run", "--sensitive-root-mode", "option-a-tmpfs"],
                    run_cmd=runner,
                    paths=paths,
                )
            self.assertEqual(rc_unset, 1)
            self.assertIn("Module directory: <unset>", out_unset.getvalue())
            self.assertIn("[FAIL] module_dir_and_vermagic", out_unset.getvalue())

            out_bad_dir = io.StringIO()
            with redirect_stdout(out_bad_dir), mock.patch.object(
                probe.os, "uname", return_value=type("U", (), {"release": "7.3.8-gtest1234"})()
            ):
                rc_bad_dir = probe.main(
                    [
                        "--dry-run",
                        "--sensitive-root-mode",
                        "option-a-tmpfs",
                        "--module-dir",
                        str(root / "no-such-dir"),
                    ],
                    run_cmd=runner,
                    paths=paths,
                )
            self.assertEqual(rc_bad_dir, 1)
            self.assertIn("[FAIL] module_dir_and_vermagic", out_bad_dir.getvalue())

            mod_dir = root / "modules"
            out_no_wwan = io.StringIO()
            with redirect_stdout(out_no_wwan), mock.patch.object(
                probe.os, "uname", return_value=type("U", (), {"release": "7.3.8-gtest1234"})()
            ):
                rc_no_wwan = probe.main(
                    [
                        "--dry-run",
                        "--sensitive-root-mode",
                        "option-a-tmpfs",
                        "--module-dir",
                        str(mod_dir),
                        "--allow-builtin-wwan",
                    ],
                    run_cmd=runner,
                    paths=paths,
                )
            self.assertEqual(rc_no_wwan, 1)
            self.assertIn("[FAIL] module_files_present: missing wwan.ko", out_no_wwan.getvalue())

    def test_fails_when_proc_unreadable_dt_missing_or_ccif_gate_missing(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            mod_dir, paths = _make_fake_env(root, dt_present=False)
            paths.proc_modules.unlink()
            # Keep only DPMAIF gates, omit CCIF gates.
            clk_lines = [
                f"    {g:<28} 0 0 0 26000000 0 0 50000 N"
                for g in probe.REQUIRED_DPMAIF_GATES
            ]
            paths.clk_summary.write_text("\n".join(clk_lines) + "\n", encoding="utf-8")

            runner = FakeRunner()
            out = io.StringIO()
            with redirect_stdout(out), mock.patch.object(
                probe.os, "uname", return_value=type("U", (), {"release": "7.3.8-gtest1234"})()
            ):
                rc = probe.main(
                    [
                        "--dry-run",
                        "--sensitive-root-mode",
                        "option-a-tmpfs",
                        "--module-dir",
                        str(mod_dir),
                    ],
                    run_cmd=runner,
                    paths=paths,
                )
            self.assertEqual(rc, 1)
            text = out.getvalue()
            self.assertIn("[FAIL] no_modem_modules_loaded", text)
            self.assertIn("[FAIL] infracfg_ao_clock_gates: missing gates in clk_summary: ifrao_ccif1_ap", text)
            self.assertIn("[FAIL] devicetree_nodes", text)

            paths.clk_summary.unlink()
            out2 = io.StringIO()
            with redirect_stdout(out2), mock.patch.object(
                probe.os, "uname", return_value=type("U", (), {"release": "7.3.8-gtest1234"})()
            ):
                rc2 = probe.main(
                    [
                        "--dry-run",
                        "--sensitive-root-mode",
                        "option-a-tmpfs",
                        "--module-dir",
                        str(mod_dir),
                    ],
                    run_cmd=runner,
                    paths=paths,
                )
            self.assertEqual(rc2, 1)
            self.assertIn("[FAIL] infracfg_ao_clock_gates: cannot inspect", out2.getvalue())

    def test_handles_modinfo_failures_and_custom_fs_mode_param(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            mod_dir, paths = _make_fake_env(Path(tmp))

            class FailingModinfoRunner(FakeRunner):
                def __call__(self, argv, timeout_s):
                    cmd = tuple(str(a) for a in argv)
                    self.calls.append(cmd)
                    if Path(cmd[0]).name == "modinfo":
                        return probe.CmdResult(cmd, 1, "", "modinfo error")
                    return super().__call__(argv, timeout_s)

            out_fail = io.StringIO()
            with redirect_stdout(out_fail), mock.patch.object(
                probe.os, "uname", return_value=type("U", (), {"release": "7.3.8-gtest1234"})()
            ):
                rc_fail = probe.main(
                    [
                        "--dry-run",
                        "--sensitive-root-mode",
                        "option-a-tmpfs",
                        "--module-dir",
                        str(mod_dir),
                    ],
                    run_cmd=FailingModinfoRunner(),
                    paths=paths,
                )
            self.assertEqual(rc_fail, 1)
            self.assertIn("[FAIL] module_vermagic_match", out_fail.getvalue())
            self.assertIn("[FAIL] driver_guard_params: modinfo -p failed", out_fail.getvalue())

            runner_custom = FakeRunner(
                modinfo_params=(
                    "allow_md1_release:bool\n"
                    "allow_dpmaif_probe:bool\n"
                    "custom_fs_mode:charp\n"
                )
            )
            out_ok = io.StringIO()
            with redirect_stdout(out_ok), mock.patch.object(
                probe.os, "uname", return_value=type("U", (), {"release": "7.3.8-gtest1234"})()
            ):
                rc_ok = probe.main(
                    [
                        "--dry-run",
                        "--sensitive-root-mode",
                        "option-a-tmpfs",
                        "--fs-mode-param",
                        "custom_fs_mode",
                        "--module-dir",
                        str(mod_dir),
                    ],
                    run_cmd=runner_custom,
                    paths=paths,
                )
            self.assertEqual(rc_ok, 0, out_ok.getvalue())
            self.assertIn("custom_fs_mode=option-a-tmpfs", out_ok.getvalue())

    def test_selects_scratch_mode_by_name_and_rejects_unsupported_mode(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            mod_dir, paths = _make_fake_env(Path(tmp))
            runner = FakeRunner()
            for mode_name, exp_arg in (
                ("scratch", "fs_scratch_roots=1"),
                ("option-a-scratch", "fs_scratch_roots=1"),
                ("option-a-tmpfs", "fs_scratch_roots=1"),
                ("deny", "fs_scratch_roots=0"),
            ):
                out = io.StringIO()
                with redirect_stdout(out), mock.patch.object(
                    probe.os, "uname", return_value=type("U", (), {"release": "7.3.8-gtest1234"})()
                ):
                    rc = probe.main(
                        [
                            "--dry-run",
                            "--sensitive-root-mode",
                            mode_name,
                            "--module-dir",
                            str(mod_dir),
                        ],
                        run_cmd=runner,
                        paths=paths,
                    )
                self.assertEqual(rc, 0, out.getvalue())
                self.assertIn(exp_arg, out.getvalue())

            err = io.StringIO()
            with redirect_stderr(err):
                rc_bad = probe.main(
                    [
                        "--dry-run",
                        "--sensitive-root-mode",
                        "unsupported-mode-token",
                    ],
                    run_cmd=runner,
                    paths=paths,
                )
            self.assertEqual(rc_bad, 2)
            self.assertIn("unsupported --sensitive-root-mode", err.getvalue())


class TestLogParsingAndSanitization(unittest.TestCase):
    def test_parses_hs3_failure_and_ordered_fs_sequence_without_paths(self) -> None:
        sample_log = "\n".join(
            [
                "[14792.000068] mtk-md1-boot mtk-md1-boot: Q4 FS[1] RX/TX: len=80 seq=0 op=0x1001 status=-16 reply_len=32 class=sensitive:protect-f (policy-denied)",
                "[14792.000737] mtk-md1-boot mtk-md1-boot: Q4 FS[2] RX/TX: len=44 seq=1 op=0x100e status=-16 reply_len=120 class=sensitive:nvdata (policy-denied)",
                "[14792.001367] mtk-md1-boot mtk-md1-boot: Q4 FS[3] RX/TX: len=68 seq=2 op=0x1010 status=-16 reply_len=32 class=sensitive:nvdata (policy-denied)",
                "[14792.001991] mtk-md1-boot mtk-md1-boot: Q4 FS[4] RX/TX: len=56 seq=3 op=0x1001 status=-16 reply_len=32 class=sensitive:nvdata (policy-denied)",
                "[14797.000256] mtk-md1-boot mtk-md1-boot: CCIF exception channel raised while waiting Q0 (rchnum=0x00018012 q0_hdr=0x00000000 0x00000000)",
                "[14797.000300] mtk-md1-boot mtk-md1-boot: post-release (hs_rc=-71 fsm=3 fail=2): boot0=0x5443000c (exp=0x5443000c, expected) boot1=0x53320000 irq=(31,1) wdt_irq=0 rchnum=0x00018012 ex=1",
                "[14797.000310] mtk-md1-boot mtk-md1-boot: HS1 match=1 parsed=1 (data0=0xffffffff seq=0 feat_q=1) hs2_sent=1 (sram=172 smem=848) hs3=0 rpc=26 last_rpc=0x4005 rpc_unhandled=0 fs_seen=1 fs=4 fs_denied=4 last_fs=0x1001 fs_st=-16 fs_unhandled=0 fs_pol_stop=0",
                "[14797.000400] mtk-md1-boot mtk-md1-boot: MDSS EX_OVERVIEW v5: verno=0xab000005 cores=2 core=MCU ex_type=0x50 class=0 elm=0x00 sys=(0,0) code=(0xfffffff0,0x00000a83,0x00000000) pc=0x00000000 lr=0x9125de28 addr=0x00000000 line=1104 offender=NVRAM file=mcu/service/nvram/src/nvram_drval_fat.c",
                "[14797.001000] mtk-md1-boot mtk-md1-boot: powering OFF MD1 MTCMOS (con=0x00000000 sta=0x00000001)",
                "[14797.001200] mtk-md1-boot mtk-md1-boot: MD1 MTCMOS powered OFF (con=0x00000000 sta=0x00000000)",
                "[14797.001300] mtk-md1-boot mtk-md1-boot: SMC flight_mode(1): a0=0x0 a1=0x0",
            ]
        )
        parsed = probe.parse_kernel_log(sample_log)
        self.assertEqual(parsed["handshake"]["stage_reached"], "EXCEPTION")
        self.assertEqual(parsed["handshake"]["fsm_state_name"], "WAIT_HS3")
        self.assertEqual(parsed["handshake"]["hs_rc"], -71)
        self.assertEqual(parsed["handshake"]["rpc_count"], 26)
        self.assertEqual(
            [(x["op_hex"], x["op_name"], x["status"], x["class_label"]) for x in parsed["fs_sequence"]],
            [
                ("0x1001", "OPEN", -16, "sensitive:protect-f"),
                ("0x100e", "GETDISKINFO", -16, "sensitive:nvdata"),
                ("0x1010", "GETATTRIBUTES", -16, "sensitive:nvdata"),
                ("0x1001", "OPEN", -16, "sensitive:nvdata"),
            ],
        )
        self.assertTrue(parsed["exception"]["ccif_ex"])
        self.assertEqual(parsed["exception"]["ex_type"], "0x50")
        self.assertEqual(parsed["exception"]["line"], 1104)
        self.assertEqual(parsed["exception"]["file_basename"], "nvram_drval_fat.c")
        self.assertEqual(parsed["teardown"]["mtcmos_off"], "powered_off")
        self.assertTrue(parsed["teardown"]["flight_mode_on"])

        text = probe.format_summary_text(parsed)
        self.assertNotIn("mcu/service", text)
        self.assertNotIn("NVRAM", text)
        self.assertIn("nvram_drval_fat.c:1104", text)

    def test_parses_post_hs3_ccif_exception_and_ee_overview(self) -> None:
        post_hs3_ee_log = "\n".join(
            [
                "post-release (hs_rc=0 fsm=4 fail=0): boot0=0x5443000c (exp=0x5443000c, expected post-BROM status (HS1 stage)) boot1=0x53320000 irq=(964,0) wdt_irq=0 rchnum=0x00008013 ex=0",
                "HS1 match=1 parsed=1 (data0=0xffffffff seq=0 feat_q=1) hs2_sent=1 (sram=172 smem=864) hs3=1 rpc=33 last_rpc=0x4014 rpc_unhandled=0 fs_seen=1 fs=900 fs_denied=11 last_fs=0x1007 fs_st=-19 fs_unhandled=0 fs_pol_stop=0",
                "HS3 verified: data0=0x00000000 ch=0 seq=1 assert=0 boot_ready_id=0x00000000",
                "Q5 CCIF port bind OK: q=5 off=0x860c8 span=0xa028 (at_rx_pkts=2 at_preopen=2 mipc_drops=0)",
                "CCIF exception channel raised post-HS3 (rchnum=0x00018073 irq=(979,1) wdt=0 AP_BUSY=0x30 MD_RCH=0x30)",
                "MDSS EX_OVERVIEW v5: core=MD_CORE0 ex_type=0x50 class=2 elm=0x1 sys=(0x1,0x2,0x3) code=(0x10,0x20,0x30) line=1104 offender=MODEM file=mcu/service/nvram/src/nvram_drval_fat.c",
                "MD1 MTCMOS powered OFF (con=0x0 sta=0x0)",
                "SMC flight_mode(1): a0=0x0 a1=0x0",
            ]
        )
        parsed = probe.parse_kernel_log(post_hs3_ee_log)
        self.assertEqual(parsed["handshake"]["stage_reached"], "EXCEPTION")
        self.assertEqual(parsed["handshake"]["hs_rc"], 0)
        self.assertEqual(parsed["handshake"]["fsm_state_name"], "READY")
        self.assertEqual(parsed["handshake"]["fail_reason_name"], "NONE")
        self.assertTrue(parsed["exception"]["ccif_ex"])
        self.assertEqual(parsed["exception"]["ex_type"], "0x50")
        self.assertEqual(parsed["exception"]["line"], 1104)
        self.assertEqual(parsed["exception"]["file_basename"], "nvram_drval_fat.c")
        self.assertEqual(parsed["teardown"]["mtcmos_off"], "powered_off")
        self.assertTrue(parsed["teardown"]["flight_mode_on"])
        text = probe.format_summary_text(parsed)
        self.assertNotIn("mcu/service", text)
        self.assertIn("nvram_drval_fat.c:1104", text)

    def test_parses_full_hs3_and_dpmaif_success(self) -> None:
        success_log = "\n".join(
            [
                "Q4 FS[1] RX/TX: len=80 seq=0 op=0x100e status=0 reply_len=120 class=allowed-ro:mdota",
                "post-release (hs_rc=0 fsm=4 fail=0): boot0=0x5443000c (exp=0x5443000c, expected) boot1=0x53320000 irq=(35,0) wdt_irq=0 rchnum=0x00008000 ex=0",
                "HS1 match=1 parsed=1 (data0=0xffffffff seq=0 feat_q=1) hs2_sent=1 (sram=172 smem=848) hs3=1 rpc=26 last_rpc=0x4005 rpc_unhandled=0 fs_seen=1 fs=1 fs_denied=0 last_fs=0x100e fs_st=0 fs_unhandled=0 fs_pol_stop=0",
                "HS3 verified: data0=0x00000000 ch=0 seq=1 assert=0 boot_ready_id=0x5443000c",
                "DPMAIF v3 probe setup OK: cap=0x4 rst_ver=1 coda=0x03000001 infra=0x00001000 irq=(238,259) bat=8192 pit=16384 sta=(0x0,0x0,0x0) l2=(0x0/0x0,0x0/0x0)",
                "DPMAIF WWAN netdev & data path registered: links=1 max_links=22 txq=4 depth=2047 budget=128 mtu=68..3000",
                "MD1 MTCMOS powered OFF (con=0x0 sta=0x0)",
                "SMC flight_mode(1): a0=0x0 a1=0x0",
            ]
        )
        parsed = probe.parse_kernel_log(success_log)
        self.assertEqual(parsed["handshake"]["stage_reached"], "HS3_READY")
        self.assertTrue(parsed["handshake"]["hs3_verified"])
        self.assertEqual(parsed["dpmaif"]["status"], "net_registered")
        self.assertEqual(parsed["dpmaif"]["coda_ver"], "0x03000001")
        self.assertEqual(parsed["dpmaif"]["bat_entries"], 8192)
        self.assertEqual(parsed["dpmaif"]["pit_entries"], 16384)
        self.assertEqual(parsed["dpmaif"]["l2_err_count"], 0)
        summary_text = probe.format_summary_text(parsed)
        self.assertIn("stage=HS3_READY", summary_text)
        self.assertIn("status=net_registered", summary_text)

    def test_sanitization_rejects_paths_and_identifiers(self) -> None:
        probe.assert_sanitized_text(
            "Handshake: stage=EXCEPTION\n"
            "FS sequence (1): 1:0x1001(OPEN)->-16[sensitive:nvdata] -> "
            "2:0x1001(OPEN)->-16[sensitive:protect-f]\n"
        )
        for leaky in (
            "class=Z:\\NVRAM\\MP0B_001",
            "path=/mnt/vendor/nvdata/md",
            "dt=/sys/firmware/devicetree/base",
            "imei=123456789012345",
            "calibrat_blob=abcd",
            "dir=protect_f",
            "dir=protect_s",
            "file=nvcfg_blob",
            "tag=mp09_cal",
        ):
            with self.assertRaises(ValueError, msg=f"expected ValueError for {leaky!r}"):
                probe.assert_sanitized_text(leaky)

    def test_parses_hs_stages_pre_hs1_hs1_hs2_and_hs_fail_fallback(self) -> None:
        empty = probe.parse_kernel_log("unrelated boot line\n")
        self.assertEqual(empty["handshake"]["stage_reached"], "NONE")
        self.assertEqual(empty["dpmaif"]["status"], "not_reached")
        self.assertEqual(empty["teardown"]["mtcmos_off"], "not_observed")
        self.assertIn("FS sequence (0):", probe.format_summary_text(empty))

        pre_hs1 = probe.parse_kernel_log(
            "MD1 release/handshake failed: hs_rc=-110 (fsm=99 fail=88)\n"
        )
        self.assertEqual(pre_hs1["handshake"]["stage_reached"], "PRE_HS1")
        self.assertEqual(pre_hs1["handshake"]["hs_rc"], -110)
        self.assertEqual(pre_hs1["handshake"]["fsm_state_name"], "STATE_99")
        self.assertEqual(pre_hs1["handshake"]["fail_reason_name"], "FAIL_88")

        no_overwrite = probe.parse_kernel_log(
            "post-release (hs_rc=-71 fsm=3 fail=2): boot0=0x5443000c (exp=0x5443000c, ok) "
            "boot1=0x53320000 irq=(31,1) wdt_irq=2 rchnum=0x18012 ex=0\n"
            "MD1 release/handshake failed: hs_rc=-999 (fsm=0 fail=0)\n"
        )
        self.assertEqual(no_overwrite["handshake"]["hs_rc"], -71)
        self.assertEqual(no_overwrite["exception"]["wdt_irq_count"], 2)

        hs1_only = probe.parse_kernel_log(
            "HS1 match=1 parsed=1 (data0=0xffffffff seq=0 feat_q=1) hs2_sent=0 (sram=0 smem=0) "
            "hs3=0 rpc=0 last_rpc=0x0 rpc_unhandled=0 fs_seen=0 fs=0 fs_denied=0 "
            "last_fs=0x0 fs_st=0 fs_unhandled=0 fs_pol_stop=0\n"
        )
        self.assertEqual(hs1_only["handshake"]["stage_reached"], "HS1")

        hs2_only = probe.parse_kernel_log(
            "HS1 match=1 parsed=1 (data0=0xffffffff seq=0 feat_q=1) hs2_sent=1 (sram=172 smem=848) "
            "hs3=0 rpc=3 last_rpc=0x4001 rpc_unhandled=0 fs_seen=0 fs=0 fs_denied=0 "
            "last_fs=0x0 fs_st=0 fs_unhandled=0 fs_pol_stop=0\n"
        )
        self.assertEqual(hs2_only["handshake"]["stage_reached"], "HS2")

    def test_parses_q4_fs_errors_and_sanitizes_overview_edge_cases(self) -> None:
        log = "\n".join(
            [
                "Q4 FS[1] RX/TX: len=32 seq=0 op=0x1999 status=-99 reply_len=16 class=/mnt/vendor/nvdata",
                "Q4 FS op=0x101d unsupported/err (-12); stopping without guessing",
                "Q4 FS op=0x1fff unsupported/err (-22); stopping without guessing",
                "Q4 FS RX dequeue err=-5",
                "Q4 FS RX parse err=-22 len=8",
                "Q4 FS TX ring enqueue err=-11",
                "Q4 CCIF H2D_RINGQ4 trigger err=-16",
                "CCIF exception channel raised while waiting Q0 (rchnum=0x00018012 q0_hdr=0x0 0x0)",
                "MDSS EX_OVERVIEW v5: verno=0x1 cores=1 core=bad/core ex_type=0x51 class=0 elm=0x0 "
                "sys=(0,0) code=(0x1,0x2,0x3) pc=0x0 lr=0x0 addr=0x0 line=77 "
                "offender= file=mcu\\service\\nvram\\nvram_helper.c",
            ]
        )
        parsed = probe.parse_kernel_log(log)
        self.assertEqual(parsed["handshake"]["stage_reached"], "EXCEPTION")
        self.assertEqual(
            [
                (x["op_hex"], x["op_name"], x["status"], x["status_name"], x["class_label"])
                for x in parsed["fs_sequence"]
            ],
            [
                ("0x1999", "UNKNOWN_OP", -99, "STATUS_-99", "redacted"),
                ("0x101d", "OTP_WRITE", -12, "ERR_-12", "unsupported"),
                ("0x1fff", "UNKNOWN_OP", -22, "ERR_-22", "unsupported"),
                ("0x0000", "FS_RING_IO_ERR", -5, "ERR_-5", "io-error"),
                ("0x0000", "FS_RING_IO_ERR", -22, "ERR_-22", "io-error"),
                ("0x0000", "FS_RING_IO_ERR", -11, "ERR_-11", "io-error"),
                ("0x0000", "FS_RING_IO_ERR", -16, "ERR_-16", "io-error"),
            ],
        )
        self.assertEqual(parsed["exception"]["core"], "UNKNOWN")
        self.assertEqual(parsed["exception"]["file_basename"], "nvram_helper.c")
        summary_text = probe.format_summary_text(parsed)
        self.assertIn("[redacted]", summary_text)
        self.assertIn("nvram_helper.c:77", summary_text)

        bad_file_log = (
            "MDSS EX_OVERVIEW v5: verno=0x1 cores=1 core=MCU ex_type=0x51 class=0 elm=0x0 "
            "sys=(0,0) code=(0x1,0x2,0x3) pc=0x0 lr=0x0 addr=0x0 line=88 "
            "offender=NONE file=dir/bad?name\n"
        )
        self.assertEqual(
            probe.parse_kernel_log(bad_file_log)["exception"]["file_basename"],
            "redacted",
        )

    def test_parses_dpmaif_disabled_probe_only_errors_teardown_and_faults(self) -> None:
        disabled = probe.parse_kernel_log(
            "DPMAIF probe disabled (allow_dpmaif_probe=0); HS3 ready without DPMAIF setup\n"
            "MD1 MTCMOS already OFF (con=0x0 sta=0x0)\n"
        )
        self.assertEqual(disabled["dpmaif"]["status"], "disabled")
        self.assertEqual(disabled["teardown"]["mtcmos_off"], "already_off")

        probe_only_err = probe.parse_kernel_log(
            "\n".join(
                [
                    "DPMAIF v3 probe setup OK: cap=0x4 rst_ver=1 coda=0x03000001 infra=0x1000 irq=(238,259) bat=8192 pit=16384 sta=(0,0,0) l2=(0/0,0/0)",
                    "DPMAIF probe disabled (allow_dpmaif_probe=0)",
                    "DPMAIF L2 err irq=238 ul=0x1/0x1 dl=0x0/0x0",
                    "DPMAIF L2 err irq=238 ul=0x2/0x2 dl=0x0/0x0",
                    "DPMAIF TXQ0 done err=-5",
                    "MD1 MTCMOS already OFF (con=0x0 sta=0x0)",
                    "MD1 MTCMOS powered OFF (con=0x0 sta=0x0)",
                    "MD1 MTCMOS disable timeout (sta=0x1)",
                    "MD1 MTCMOS powered OFF (con=0x0 sta=0x0)",
                    "Unable to handle kernel NULL pointer dereference at virtual address 0",
                    "Internal error: Oops: 0000000096000004 [#1] PREEMPT SMP",
                    "kernel BUG at drivers/soc/mediatek/mtk-dpmaif-data.c:10!",
                    "Kernel panic - not syncing: Fatal exception",
                    "SError Interrupt on CPU0, code 0x00000000be000011",
                    "EMI-MPU violation on MD1 domain",
                ]
            )
        )
        self.assertEqual(probe_only_err["dpmaif"]["status"], "probe_ok")
        self.assertFalse(probe_only_err["dpmaif"]["net_registered"])
        self.assertEqual(probe_only_err["dpmaif"]["l2_err_count"], 2)
        self.assertEqual(probe_only_err["dpmaif"]["tx_done_err_count"], 1)
        self.assertEqual(probe_only_err["teardown"]["mtcmos_off"], "timeout")
        self.assertEqual(probe_only_err["exception"]["kernel_fault_lines"], 6)

    def test_extract_new_dmesg_lines_and_sysfs_parsers(self) -> None:
        self.assertEqual(probe.extract_new_dmesg_lines("", "a\nb\n"), ["a", "b"])
        before = "line1\nline2\nline3\n"
        after = "line1\nline2\nline3\nnew1\nnew2\n"
        self.assertEqual(probe.extract_new_dmesg_lines(before, after), ["new1", "new2"])
        # Scrolled ring buffer: early line1 dropped, tail still overlaps
        self.assertEqual(
            probe.extract_new_dmesg_lines("line1\nline2\nline3\n", "line2\nline3\nnew1\n"),
            ["new1"],
        )
        # Single last_line fallback when earlier line differs
        self.assertEqual(
            probe.extract_new_dmesg_lines("a\nb\nc\n", "x\nc\nnew_tail\n"),
            ["new_tail"],
        )
        # Complete ring buffer wrap (disjoint)
        self.assertEqual(
            probe.extract_new_dmesg_lines("old1\nold2\n", "fresh1\nfresh2\n"),
            ["fresh1", "fresh2"],
        )

        self.assertEqual(
            probe.parse_link_states(
                "1: lo: <LOOPBACK,UP> state UNKNOWN\n"
                "9: wwan0@NONE: <POINTOPOINT> mtu 1500\n"
                "not a link line\n"
            ),
            {"lo": "UNKNOWN", "wwan0": "UNKNOWN"},
        )
        self.assertEqual(
            probe.filter_modem_interrupts(
                "10: 0 GICv3 42 arch_timer\n"
                "238:   5   0   GICv3 270 dpmaif_rx\n"
                "240:   1   0   GICv3 100 CCIF0_AP\n"
                "241:   0   0   GICv3 101 md-wdt\n"
                "242:   0   0   GICv3 102 md_wdt\n"
            ),
            [
                "238: 5 0 GICv3 270 dpmaif_rx",
                "240: 1 0 GICv3 100 CCIF0_AP",
                "241: 0 0 GICv3 101 md-wdt",
                "242: 0 0 GICv3 102 md_wdt",
            ],
        )


class TestReversibleCycleOrchestration(unittest.TestCase):
    def test_full_cycle_load_observe_reverse_unload_and_evidence_output(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            mod_dir, paths = _make_fake_env(root)
            ev_dir = root / "evidence"
            success_dmesg = "\n".join(
                [
                    "[    0.000000] Booting Linux",
                    "[ 100.00] post-release (hs_rc=0 fsm=4 fail=0): boot0=0x5443000c (exp=0x5443000c, ok) boot1=0x53320000 irq=(35,0) wdt_irq=0 rchnum=0x8000 ex=0",
                    "[ 100.01] HS1 match=1 parsed=1 (data0=0xffffffff seq=0 feat_q=1) hs2_sent=1 (sram=172 smem=848) hs3=1 rpc=26 last_rpc=0x4005 rpc_unhandled=0 fs_seen=0 fs=0 fs_denied=0 last_fs=0x0000 fs_st=0 fs_unhandled=0 fs_pol_stop=0",
                    "[ 100.02] HS3 verified: data0=0x0 ch=0 seq=1 assert=0 boot_ready_id=0x5443000c",
                    "[ 100.03] DPMAIF v3 probe setup OK: cap=0x4 rst_ver=1 coda=0x03000001 infra=0x1000 irq=(238,259) bat=8192 pit=16384 sta=(0x0,0x0,0x0) l2=(0x0/0x0,0x0/0x0)",
                    "[ 100.04] DPMAIF WWAN netdev & data path registered: links=1 max_links=22 txq=4 depth=2047 budget=128 mtu=68..3000",
                    "[ 102.00] MD1 MTCMOS powered OFF (con=0x0 sta=0x0)",
                    "[ 102.01] SMC flight_mode(1): a0=0x0 a1=0x0",
                ]
            )
            runner = FakeRunner(dmesg_after=success_dmesg)
            clock = [0.0]

            def fake_mono() -> float:
                return clock[0]

            def fake_sleep(dt: float) -> None:
                clock[0] += dt

            rc, summary, summary_text = probe.execute_live_cycle(
                sensitive_root_mode="scratch",
                fs_mode_param="fs_scratch_roots",
                observe_seconds=2.0,
                module_dir=mod_dir,
                evidence_dir=ev_dir,
                allow_builtin_wwan=False,
                run_cmd=runner,
                paths=paths,
                sleep_fn=fake_sleep,
                monotonic_fn=fake_mono,
            )
            self.assertEqual(rc, 0, summary_text)
            self.assertEqual(summary["dpmaif"]["status"], "net_registered")
            self.assertEqual(summary["cycle"]["observed_wwan0_states"], ["DOWN"])
            self.assertEqual(summary["cycle"]["fs_mode_param_arg"], "fs_scratch_roots=1")

            insmods = [Path(c[1]).name for c in runner.calls if Path(c[0]).name == "insmod"]
            self.assertEqual(insmods, [ko for _, ko in probe.MODULE_LOAD_ORDER])
            boot_insmod = [c for c in runner.calls if Path(c[0]).name == "insmod" and Path(c[1]).name == "mtk-md1-boot.ko"][0]
            self.assertIn("allow_md1_release=1", boot_insmod)
            self.assertIn("allow_dpmaif_probe=1", boot_insmod)
            self.assertIn("fs_scratch_roots=1", boot_insmod)

            rmmods = [c[1] for c in runner.calls if Path(c[0]).name == "rmmod"]
            self.assertEqual(rmmods, [name for name, _ in reversed(probe.MODULE_LOAD_ORDER)])

            txt_files = list(ev_dir.glob("probe-summary-*.txt"))
            json_files = list(ev_dir.glob("probe-summary-*.json"))
            self.assertEqual(len(txt_files), 1)
            self.assertEqual(len(json_files), 1)
            loaded_json = json.loads(json_files[0].read_text(encoding="utf-8"))
            self.assertEqual(loaded_json["handshake"]["stage_reached"], "HS3_READY")

    def test_mid_load_failure_triggers_reverse_unload(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            mod_dir, paths = _make_fake_env(root)
            ev_dir = root / "evidence"
            runner = FakeRunner(
                fail_insmod_target="mtk-md1-boot.ko",
                dmesg_after="[    0.000000] Booting Linux\n",
            )
            rc, summary, _text = probe.execute_live_cycle(
                sensitive_root_mode="option-a-tmpfs",
                fs_mode_param="sensitive_root_mode",
                observe_seconds=2.0,
                module_dir=mod_dir,
                evidence_dir=ev_dir,
                allow_builtin_wwan=False,
                run_cmd=runner,
                paths=paths,
                sleep_fn=lambda _dt: None,
                monotonic_fn=lambda: 0.0,
            )
            self.assertEqual(rc, 1)
            self.assertFalse(summary["cycle"]["load_ok"])
            rmmods = [c[1] for c in runner.calls if Path(c[0]).name == "rmmod"]
            self.assertEqual(
                rmmods,
                [name for name, _ in reversed(probe.MODULE_LOAD_ORDER[:-1])],
            )

    def test_builtin_wwan_observe_state_dedup_and_failure_gates(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            mod_dir, paths = _make_fake_env(
                root, include_wwan_ko=False, builtin_wwan=True
            )
            ev_dir = root / "evidence"
            states = iter(
                [
                    "9: wwan0: <POINTOPOINT> state DOWN\n",
                    "9: wwan0: <POINTOPOINT,UP> state UP\n",
                    "9: wwan0: <POINTOPOINT,UP> state UP\n",
                    "9: wwan0: <POINTOPOINT> state DOWN\n",
                ]
            )
            base_dmesg = "\n".join(
                [
                    "[ 100.00] post-release (hs_rc=0 fsm=4 fail=0): boot0=0x5443000c (exp=0x5443000c, ok) boot1=0x53320000 irq=(35,0) wdt_irq=0 rchnum=0x8000 ex=0",
                    "[ 100.01] HS1 match=1 parsed=1 (data0=0xffffffff seq=0 feat_q=1) hs2_sent=1 (sram=172 smem=848) hs3=1 rpc=26 last_rpc=0x4005 rpc_unhandled=0 fs_seen=0 fs=0 fs_denied=0 last_fs=0x0 fs_st=0 fs_unhandled=0 fs_pol_stop=0",
                    "[ 100.02] HS3 verified: data0=0x0 ch=0 seq=1 assert=0 boot_ready_id=0x5443000c",
                    "[ 100.03] DPMAIF v3 probe setup OK: cap=0x4 rst_ver=1 coda=0x03000001 infra=0x1000 irq=(238,259) bat=8192 pit=16384 sta=(0,0,0) l2=(0/0,0/0)",
                    "[ 100.04] DPMAIF WWAN netdev & data path registered: links=1 max_links=22 txq=4 depth=2047 budget=128 mtu=68..3000",
                    "[ 102.00] MD1 MTCMOS powered OFF (con=0 sta=0)",
                    "[ 102.01] SMC flight_mode(1): a0=0x0 a1=0x0",
                ]
            )

            class StateSeqRunner(FakeRunner):
                def __call__(self, argv, timeout_s):
                    cmd = tuple(str(a) for a in argv)
                    if Path(cmd[0]).name == "ip" and "wwan0" in cmd and self.loaded_modules:
                        self.calls.append(cmd)
                        return probe.CmdResult(cmd, 0, next(states, "9: wwan0: state DOWN\n"), "")
                    return super().__call__(argv, timeout_s)

            clock = [0.0]

            def fake_mono() -> float:
                return clock[0]

            def fake_sleep(dt: float) -> None:
                clock[0] += dt

            rc, summary, _ = probe.execute_live_cycle(
                sensitive_root_mode="option-a-tmpfs",
                fs_mode_param="sensitive_root_mode",
                observe_seconds=3.0,
                module_dir=mod_dir,
                evidence_dir=ev_dir,
                allow_builtin_wwan=True,
                run_cmd=StateSeqRunner(dmesg_after=base_dmesg),
                paths=paths,
                sleep_fn=fake_sleep,
                monotonic_fn=fake_mono,
            )
            self.assertEqual(rc, 0)
            self.assertEqual(summary["cycle"]["observed_wwan0_states"], ["DOWN", "UP", "DOWN"])

            # DPMAIF L2 error in dmesg must fail overall_ok even on clean unload
            rc_l2, _, _ = probe.execute_live_cycle(
                sensitive_root_mode="option-a-tmpfs",
                fs_mode_param="sensitive_root_mode",
                observe_seconds=0.5,
                module_dir=mod_dir,
                evidence_dir=ev_dir,
                allow_builtin_wwan=True,
                run_cmd=FakeRunner(dmesg_after=base_dmesg + "\nDPMAIF L2 err irq=238\n"),
                paths=paths,
                sleep_fn=lambda dt: clock.__setitem__(0, clock[0] + dt),
                monotonic_fn=lambda: clock[0],
            )
            self.assertEqual(rc_l2, 1)

            # rmmod failure fails overall_ok
            class RmmodFailRunner(FakeRunner):
                def __call__(self, argv, timeout_s):
                    cmd = tuple(str(a) for a in argv)
                    if Path(cmd[0]).name == "rmmod" and cmd[1] == "mtk_md1_boot":
                        self.calls.append(cmd)
                        return probe.CmdResult(cmd, 1, "", "rmmod busy")
                    return super().__call__(argv, timeout_s)

            rc_rmmod, sum_rmmod, _ = probe.execute_live_cycle(
                sensitive_root_mode="option-a-tmpfs",
                fs_mode_param="sensitive_root_mode",
                observe_seconds=0.5,
                module_dir=mod_dir,
                evidence_dir=ev_dir,
                allow_builtin_wwan=True,
                run_cmd=RmmodFailRunner(dmesg_after=base_dmesg),
                paths=paths,
                sleep_fn=lambda dt: clock.__setitem__(0, clock[0] + dt),
                monotonic_fn=lambda: clock[0],
            )
            self.assertEqual(rc_rmmod, 1)
            self.assertFalse(sum_rmmod["teardown"]["rmmod_ok"])

            # boot_id change post-cycle fails overall_ok
            class RebootDriftRunner(FakeRunner):
                def __call__(self, argv, timeout_s):
                    res = super().__call__(argv, timeout_s)
                    if Path(argv[0]).name == "rmmod" and argv[1] == "mtk_ccci_hs":
                        paths.boot_id.write_text("99999999-8888-7777-6666-555555555555\n", encoding="utf-8")
                    return res

            rc_boot, sum_boot, _ = probe.execute_live_cycle(
                sensitive_root_mode="option-a-tmpfs",
                fs_mode_param="sensitive_root_mode",
                observe_seconds=0.5,
                module_dir=mod_dir,
                evidence_dir=ev_dir,
                allow_builtin_wwan=True,
                run_cmd=RebootDriftRunner(dmesg_after=base_dmesg),
                paths=paths,
                sleep_fn=lambda dt: clock.__setitem__(0, clock[0] + dt),
                monotonic_fn=lambda: clock[0],
            )
            self.assertEqual(rc_boot, 1)
            self.assertFalse(sum_boot["teardown"]["same_boot_id"])

            # Missing .ko in execute_live_cycle raises RuntimeError
            with self.assertRaises(RuntimeError):
                probe.execute_live_cycle(
                    sensitive_root_mode="option-a-tmpfs",
                    fs_mode_param="sensitive_root_mode",
                    observe_seconds=0.5,
                    module_dir=mod_dir,
                    evidence_dir=ev_dir,
                    allow_builtin_wwan=False,
                    run_cmd=FakeRunner(),
                    paths=paths,
                )

    def test_real_root_mode_hs3_only_mounts_preconditions_and_teardown(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            mod_dir, base_paths = _make_fake_env(root, include_clocks=False)
            backup_dir = root / "backups"
            backup_dir.mkdir()
            for lbl in ("nvdata", "protect_f", "protect_s"):
                (backup_dir / f"modem-root-backup-{lbl}-20261218.img").write_bytes(b"img")
                (backup_dir / f"modem-root-backup-{lbl}-20261218.img.sha256").write_text("0  x\n", encoding="utf-8")
            (backup_dir / "modem-root-backup-nvcfg-20261219.img").write_bytes(b"img")
            (backup_dir / "modem-root-backup-nvcfg-20261219.img.sha256").write_text("0  x\n", encoding="utf-8")
            proc_mounts = root / "proc" / "mounts"
            proc_mounts.write_text("/dev/root / ext4 ro 0 0\n", encoding="utf-8")
            real_base = root / "mnt_vendor"
            paths = dataclasses.replace(
                base_paths,
                proc_mounts=proc_mounts,
                backup_dir=backup_dir,
                real_mount_base=real_base,
            )
            ev_dir = root / "evidence"

            class RealFakeRunner(FakeRunner):
                def __init__(self, *, fail_sha_target: str | None = None, **kw):
                    super().__init__(**kw)
                    self.mounted: list[str] = []
                    self.fail_sha_target = fail_sha_target

                def __call__(self, argv, timeout_s):
                    cmd = tuple(str(a) for a in argv)
                    prog = Path(cmd[0]).name
                    if prog == "env" and "sha256sum" in cmd:
                        self.calls.append(cmd)
                        if self.fail_sha_target and self.fail_sha_target in cmd[-1]:
                            return probe.CmdResult(cmd, 1, "", "checksum mismatch")
                        return probe.CmdResult(cmd, 0, "", "")
                    if prog == "lsblk":
                        self.calls.append(cmd)
                        return probe.CmdResult(
                            cmd, 0,
                            "sdc6 nvdata ext4\nsdc15 protect1 ext4\nsdc16 protect2 ext4\nsdc5 nvcfg ext4\n",
                            "",
                        )
                    if prog == "mount":
                        self.calls.append(cmd)
                        self.mounted.append(cmd[-1])
                        proc_mounts.write_text(
                            "/dev/root / ext4 ro 0 0\n"
                            + "".join(f"/dev/x {m} ext4 rw 0 0\n" for m in self.mounted),
                            encoding="utf-8",
                        )
                        return probe.CmdResult(cmd, 0, "", "")
                    if prog == "sync":
                        self.calls.append(cmd)
                        return probe.CmdResult(cmd, 0, "", "")
                    if prog == "umount":
                        self.calls.append(cmd)
                        if cmd[-1] in self.mounted:
                            self.mounted.remove(cmd[-1])
                        proc_mounts.write_text(
                            "/dev/root / ext4 ro 0 0\n"
                            + "".join(f"/dev/x {m} ext4 rw 0 0\n" for m in self.mounted),
                            encoding="utf-8",
                        )
                        return probe.CmdResult(cmd, 0, "", "")
                    return super().__call__(argv, timeout_s)

            # Mutually exclusive --hs3-only and --allow-dpmaif-probe
            with redirect_stderr(io.StringIO()):
                rc_conflict = probe.main(
                    ["--dry-run", "--sensitive-root-mode", "real", "--hs3-only", "--allow-dpmaif-probe"]
                )
            self.assertEqual(rc_conflict, 2)

            # Missing backup blocks check_preconditions in real mode
            missing_bk = root / "missing_bk"
            missing_bk.mkdir()
            paths_nobk = dataclasses.replace(paths, backup_dir=missing_bk)
            pre_fail = probe.check_preconditions(
                execute_live=True,
                confirm_token="CONFIRM",
                owner_decision="issue96-opt-b",
                allow_md1_release=True,
                allow_dpmaif_probe=False,
                hs3_only=True,
                sensitive_root_mode="real",
                fs_mode_param="fs_real_roots",
                observe_seconds=2.0,
                module_dir=mod_dir,
                kernel_release="7.3.8-gtest1234",
                geteuid_fn=lambda: 0,
                run_cmd=RealFakeRunner(),
                paths=paths_nobk,
            )
            self.assertFalse(all(r.passed for r in pre_fail))
            self.assertTrue(any(r.name == "real_root_backups_present" and not r.passed for r in pre_fail))

            # Full preconditions pass in real + hs3-only mode even without DPMAIF clock gates
            pre_ok = probe.check_preconditions(
                execute_live=True,
                confirm_token="CONFIRM",
                owner_decision="issue96-opt-b",
                allow_md1_release=True,
                allow_dpmaif_probe=False,
                hs3_only=True,
                sensitive_root_mode="real",
                fs_mode_param="fs_real_roots",
                observe_seconds=2.0,
                module_dir=mod_dir,
                kernel_release="7.3.8-gtest1234",
                geteuid_fn=lambda: 0,
                run_cmd=RealFakeRunner(),
                paths=paths,
            )
            self.assertTrue(all(r.passed for r in pre_ok), str(pre_ok))

            # Execute single cycle with --sensitive-root-mode real --hs3-only
            hs3_dmesg = "\n".join(
                [
                    "[    0.000000] Booting Linux",
                    "[ 100.00] post-release (hs_rc=0 fsm=4 fail=0): boot0=0x5443000c (exp=0x5443000c, ok) boot1=0x53320000 irq=(35,0) wdt_irq=0 rchnum=0x8000 ex=0",
                    "[ 100.01] HS1 match=1 parsed=1 (data0=0xffffffff seq=0 feat_q=1) hs2_sent=1 (sram=172 smem=848) hs3=1 rpc=26 last_rpc=0x4005 rpc_unhandled=0 fs_seen=12 fs=12 fs_denied=0 last_fs=0x1005 fs_st=0 fs_unhandled=0 fs_pol_stop=0",
                    "[ 100.02] HS3 verified: data0=0x0 ch=0 seq=1 assert=0 boot_ready_id=0x5443000c",
                    "[ 100.03] DPMAIF probe disabled (allow_dpmaif_probe=0); HS3 ready without DPMAIF setup",
                    "[ 102.00] MD1 MTCMOS powered OFF (con=0x0 sta=0x0)",
                    "[ 102.01] SMC flight_mode(1): a0=0x0 a1=0x0",
                ]
            )
            clock = [0.0]
            runner = RealFakeRunner(dmesg_after=hs3_dmesg)
            rc, summary, summary_text = probe.execute_live_cycle(
                sensitive_root_mode="real",
                fs_mode_param="fs_real_roots",
                hs3_only=True,
                observe_seconds=1.0,
                module_dir=mod_dir,
                evidence_dir=ev_dir,
                allow_builtin_wwan=False,
                run_cmd=runner,
                paths=paths,
                sleep_fn=lambda dt: clock.__setitem__(0, clock[0] + dt),
                monotonic_fn=lambda: clock[0],
            )
            self.assertEqual(rc, 0, summary_text)
            self.assertEqual(summary["dpmaif"]["status"], "disabled")
            self.assertEqual(summary["teardown"]["real_mounts_remaining_count"], 0)
            boot_insmod = [c for c in runner.calls if Path(c[0]).name == "insmod" and Path(c[1]).name == "mtk-md1-boot.ko"][0]
            self.assertIn("allow_dpmaif_probe=0", boot_insmod)
            self.assertIn("fs_real_roots=1", boot_insmod)
            mount_calls = [c[-1] for c in runner.calls if Path(c[0]).name == "mount"]
            sha_calls = [c[-1] for c in runner.calls if Path(c[0]).name == "env" and "sha256sum" in c]
            umount_calls = [c[-1] for c in runner.calls if Path(c[0]).name == "umount"]
            self.assertEqual(len(sha_calls), 4)
            self.assertEqual(mount_calls, [str(real_base / "nvdata"), str(real_base / "protect_f"), str(real_base / "protect_s"), str(real_base / "nvcfg")])
            self.assertEqual(umount_calls, list(reversed(mount_calls)))

            # Checksum verification failure prevents mount and unmounts prior mount cleanly
            sha_fail_runner = RealFakeRunner(fail_sha_target="protect_f", dmesg_after="")
            rc_sha, sum_sha, _ = probe.execute_live_cycle(
                sensitive_root_mode="real",
                fs_mode_param="fs_real_roots",
                hs3_only=True,
                observe_seconds=1.0,
                module_dir=mod_dir,
                evidence_dir=ev_dir,
                allow_builtin_wwan=False,
                run_cmd=sha_fail_runner,
                paths=paths,
                sleep_fn=lambda dt: clock.__setitem__(0, clock[0] + dt),
                monotonic_fn=lambda: clock[0],
            )
            self.assertEqual(rc_sha, 1)
            self.assertFalse(sum_sha["cycle"]["mount_ok"])
            self.assertEqual(sha_fail_runner.mounted, [])
            self.assertEqual([c[-1] for c in sha_fail_runner.calls if Path(c[0]).name == "mount"], [str(real_base / "nvdata")])
            self.assertEqual([c[-1] for c in sha_fail_runner.calls if Path(c[0]).name == "umount"], [str(real_base / "nvdata")])

            # Failure during insmod must still unmount RW mounts in reverse order
            fail_runner = RealFakeRunner(fail_insmod_target="mtk-md1-boot.ko", dmesg_after="")
            rc_fail, sum_fail, _ = probe.execute_live_cycle(
                sensitive_root_mode="real",
                fs_mode_param="fs_real_roots",
                hs3_only=True,
                observe_seconds=1.0,
                module_dir=mod_dir,
                evidence_dir=ev_dir,
                allow_builtin_wwan=False,
                run_cmd=fail_runner,
                paths=paths,
                sleep_fn=lambda dt: clock.__setitem__(0, clock[0] + dt),
                monotonic_fn=lambda: clock[0],
            )
            self.assertEqual(rc_fail, 1)
            self.assertEqual(sum_fail["teardown"]["real_mounts_remaining_count"], 0)
            self.assertEqual(fail_runner.mounted, [])


class TestStaticAndSubprocessBoundaries(unittest.TestCase):
    def test_harness_has_no_sensitive_serving_or_destructive_commands(self) -> None:
        import ast

        src = PROBE_SCRIPT.read_text(encoding="utf-8")
        tree = ast.parse(src)
        code_strings = [
            node.value
            for node in ast.walk(tree)
            if isinstance(node, ast.Constant) and isinstance(node.value, str)
        ]
        # Exclude module docstring (first Expr(Constant) in module body).
        if (
            tree.body
            and isinstance(tree.body[0], ast.Expr)
            and isinstance(tree.body[0].value, ast.Constant)
            and isinstance(tree.body[0].value.value, str)
        ):
            code_strings.remove(tree.body[0].value.value)
        joined = "\n".join(code_strings)
        for forbidden in ("/dev/mem", "md1img", "AT+CGSN", "AT+CIMI", "AT+CCID", "AT+CNUM", "/sbin/reboot", "fastboot", "systemctl"):
            self.assertNotIn(forbidden, joined)
        self.assertNotIn("os.kill", src)
        self.assertIn("stdin=subprocess.DEVNULL", src)
        self.assertIn("MAX_OBSERVE_SECONDS = 120.0", src)
        self.assertTrue(PREFLIGHT_DOC.is_file())
        doc = PREFLIGHT_DOC.read_text(encoding="utf-8")
        self.assertIn("infracfg_ao", doc)
        self.assertIn("ifrao_dpmaif_main", doc)
        self.assertIn("PASS", doc)
        self.assertIn("FAIL", doc)

    def test_cli_dry_run_subprocess_executes_without_touching_hw(self) -> None:
        res = subprocess.run(
            [
                sys.executable,
                "-B",
                str(PROBE_SCRIPT),
                "--dry-run",
                "--sensitive-root-mode",
                "option-a-tmpfs",
                "--observe-seconds",
                "15",
            ],
            stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            timeout=15,
            check=False,
        )
        self.assertIn(res.returncode, (0, 1), res.stderr)
        self.assertIn("DRY-RUN MODE: zero hardware calls", res.stdout)
        self.assertIn("Planned Single Reversible Cycle:", res.stdout)
        self.assertIn("Precondition Checks:", res.stdout)

    def test_default_run_cmd_handles_timeout_and_oserror(self) -> None:
        with mock.patch.object(
            probe.subprocess,
            "run",
            side_effect=subprocess.TimeoutExpired(cmd=["sleep", "5"], timeout=1.5),
        ):
            res_to = probe.default_run_cmd(["sleep", "5"], timeout_s=1.5)
        self.assertEqual(res_to.returncode, 124)
        self.assertTrue(res_to.timed_out)
        self.assertIn("timed out after 1.5s", res_to.stderr)

        with mock.patch.object(
            probe.subprocess,
            "run",
            side_effect=FileNotFoundError("no such binary"),
        ):
            res_err = probe.default_run_cmd(["nonexistent-tool-xyz"])
        self.assertEqual(res_err.returncode, 127)
        self.assertFalse(res_err.timed_out)
        self.assertIn("no such binary", res_err.stderr)

    def test_parses_q1_rpc_unhandled_op_numeric_only(self) -> None:
        log = "\n".join(
            [
                "Q1 RPC op=0x400f unsupported/err (-95); stopping without guessing",
                "post-release (hs_rc=-95 fsm=3 fail=0): boot0=0x5443000c (exp=0x5443000c, expected) boot1=0x53320000 irq=(476,0) wdt_irq=0 rchnum=0x00008012 ex=0",
                "HS1 match=1 parsed=1 (data0=0xffffffff seq=0 feat_q=1) hs2_sent=1 (sram=172 smem=864) hs3=0 rpc=28 last_rpc=0x400f rpc_unhandled=1 fs_seen=1 fs=407 fs_denied=11 last_fs=0x1022 fs_st=0 fs_unhandled=0 fs_pol_stop=0",
            ]
        )
        parsed = probe.parse_kernel_log(log)
        hs = parsed["handshake"]
        self.assertEqual(hs["last_rpc"], "0x400f")
        self.assertEqual(hs["rpc_unhandled"], 1)
        self.assertEqual(hs["rpc_unhandled_ops"], [{"op_hex": "0x400f", "err": -95}])
        summary_text = probe.format_summary_text(parsed)
        self.assertIn("unhandled=1 unhandled_ops=[0x400f:-95]", summary_text)

    def test_parses_q5_logs_and_teardown(self) -> None:
        log = "\n".join(
            [
                "Q5 WWAN port registered: AT type=0 rx_ch=10 tx_ch=12 preopen_allow=1",
                "Q5 WWAN port registered: MIPC0 type=8 rx_ch=214 tx_ch=215 preopen_allow=0",
                "Q5 port AT buffered pre-open rx len=43 (cnt=1)",
                "Q5 CCIF port bind OK: q=5 off=0x860c8 span=0xa028 (at_rx_pkts=1 at_preopen=1 mipc_drops=0)",
                "Q5 WWAN port AT close (rx_pkts=4 rx_bytes=91 tx_pkts=3 tx_bytes=21 rx_drops=0)",
                "Q5 WWAN port MIPC0 close (rx_pkts=0 rx_bytes=0 tx_pkts=0 tx_bytes=0 rx_drops=0)",
            ]
        )
        parsed = probe.parse_kernel_log(log)
        q5 = parsed["q5"]
        self.assertTrue(q5["bind_ok"])
        self.assertEqual([p["name"] for p in q5["ports_registered"]], ["AT", "MIPC0"])
        self.assertEqual(q5["at_preopen_pkts"], 1)
        self.assertEqual(q5["at_preopen_bytes"], 43)
        self.assertEqual(q5["mipc_preopen_drops"], 0)
        self.assertEqual(len(q5["ports_closed"]), 2)
        summary_text = probe.format_summary_text(parsed)
        self.assertIn("Q5: bind_ok=True ports=['AT', 'MIPC0']", summary_text)

    def test_parse_at_response_sanitized_discards_strings(self) -> None:
        import json

        cgmm = probe.parse_at_response_sanitized(
            "AT+CGMM", "\r\nFakeSensitiveModel999\r\n\r\nOK\r\n"
        )
        self.assertTrue(cgmm["answered"])
        self.assertTrue(cgmm["ok"])
        self.assertTrue(cgmm["has_identity_line"])
        self.assertNotIn("FakeSensitiveModel999", json.dumps(cgmm))

        cereg = probe.parse_at_response_sanitized(
            "AT+CEREG?", '\r\n+CEREG: 2,1,"ABCD","01234567",7\r\n\r\nOK\r\n'
        )
        self.assertTrue(cereg["registered"])
        self.assertEqual(cereg["reg_stat"], 1)
        self.assertNotIn("ABCD", json.dumps(cereg))

        cgd = probe.parse_at_response_sanitized(
            "AT+CGDCONT?", '\r\n+CGDCONT: 1,"IPV4V6","secret.carrier.apn","0.0.0.0",0,0\r\nOK\r\n'
        )
        self.assertTrue(cgd["cid1_defined"])
        self.assertTrue(cgd["cid1_apn_configured"])
        self.assertEqual(cgd["defined_cid_count"], 1)
        self.assertEqual(cgd["cids_summary"], [{"cid": 1, "apn_configured": True}])
        self.assertNotIn("secret.carrier.apn", json.dumps(cgd))

        cgd_empty = probe.parse_at_response_sanitized(
            "AT+CGDCONT?", '\r\n+CGDCONT: 1,"IP","","0.0.0.0",0,0\r\nOK\r\n'
        )
        self.assertTrue(cgd_empty["cid1_defined"])
        self.assertFalse(cgd_empty["cid1_apn_configured"])

        efun = probe.parse_at_response_sanitized("AT+EFUN?", "\r\n+EFUN: 1\r\nOK\r\n")
        self.assertEqual(efun["efun_mode"], 1)

        cpin_pin = probe.parse_at_response_sanitized("AT+CPIN?", "\r\n+CPIN: SIM PIN\r\nOK\r\n")
        self.assertFalse(cpin_pin["pin_ready"])
        self.assertEqual(cpin_pin["pin_state"], "sim_pin")

        cpin_absent = probe.parse_at_response_sanitized("AT+CPIN?", "\r\n+CME ERROR: 10\r\n")
        self.assertFalse(cpin_absent["pin_ready"])
        self.assertEqual(cpin_absent["pin_state"], "not_inserted")
        self.assertEqual(cpin_absent["cme_err"], 10)

        cops = probe.parse_at_response_sanitized(
            "AT+COPS?", '\r\n+COPS: 0,0,"SecretCarrier",7\r\nOK\r\n'
        )
        self.assertEqual(cops["cops_mode"], 0)
        self.assertEqual(cops["cops_format"], 0)
        self.assertTrue(cops["cops_oper_present"])
        self.assertNotIn("SecretCarrier", json.dumps(cops))

        csq = probe.parse_at_response_sanitized("AT+CSQ", "\r\n+CSQ: 22,99\r\nOK\r\n")
        self.assertEqual(csq["csq_rssi"], 22)
        self.assertEqual(csq["csq_ber"], 99)

        cesq = probe.parse_at_response_sanitized("AT+CESQ", "\r\n+CESQ: 99,99,255,255,20,45\r\nOK\r\n")
        self.assertEqual(cesq["cesq_values"], [99, 99, 255, 255, 20, 45])

        esims = probe.parse_at_response_sanitized("AT+ESIMS", "\r\n+ESIMS: 1,0\r\nOK\r\n")
        self.assertTrue(esims["esims_inserted"])
        self.assertEqual(esims["esims_cause"], 0)

        esimp = probe.parse_at_response_sanitized("AT+ESIMPOWER?", "\r\n+ESIMPOWER: 1\r\nOK\r\n")
        self.assertEqual(esimp["esimpower"], 1)

        cereg_rej = probe.parse_at_response_sanitized(
            "AT+CEREG?", '\r\n+CEREG: 2,3,"1234","5678",7,0,15\r\nOK\r\n'
        )
        self.assertEqual(cereg_rej["reg_stat"], 3)
        self.assertFalse(cereg_rej["registered"])
        self.assertEqual(cereg_rej["reg_reject_cause"], 15)
        self.assertNotIn("5678", json.dumps(cereg_rej))

        cgp = probe.parse_at_response_sanitized(
            "AT+CGPADDR=1", '\r\n+CGPADDR: 1,"10.20.30.40"\r\nOK\r\n'
        )
        self.assertTrue(cgp["has_ipv4"])
        self.assertFalse(cgp["has_ipv6"])
        self.assertNotIn("10.20.30.40", json.dumps(cgp))

        cgc = probe.parse_at_response_sanitized(
            "AT+CGCONTRDP=1",
            '\r\n+CGCONTRDP: 1,5,"secret.apn","10.20.30.40.255.255.255.0","10.20.30.1","8.8.8.8","8.8.4.4"\r\nOK\r\n',
        )
        self.assertTrue(cgc["has_ipv4"])
        self.assertEqual(cgc["dns_count"], 2)
        self.assertNotIn("secret.apn", json.dumps(cgc))
        self.assertNotIn("10.20.30.40", json.dumps(cgc))
        self.assertNotIn("8.8.8.8", json.dumps(cgc))

    def test_extract_pdp_net_params_and_dns_wire(self) -> None:
        net = probe._extract_pdp_net_params(
            '\r\n+CGPADDR: 1,"0.0.0.0"\r\nOK\r\n',
            '\r\n+CGCONTRDP: 1,5,"apn","100.64.1.2.255.255.255.0","100.64.1.1","1.1.1.1","9.9.9.9"\r\nOK\r\n',
        )
        self.assertEqual(net["ipv4"], "100.64.1.2")
        self.assertIsNone(net["ipv6"])
        self.assertEqual(net["dns_v4"], ["1.1.1.1", "9.9.9.9"])

        q = probe._build_dns_a_query("example.com", 0x1970)
        # Minimal valid DNS response echoing question + 1 A record (93.184.216.34)
        import struct
        hdr = struct.pack(">HHHHHH", 0x1970, 0x8180, 1, 1, 0, 0)
        ans = b"\xc0\x0c" + struct.pack(">HHIH", 1, 1, 60, 4) + bytes([93, 184, 216, 34])
        resp = hdr + q[12:] + ans
        self.assertEqual(probe._parse_dns_a_response(resp, 0x1970), "93.184.216.34")
        self.assertIsNone(probe._parse_dns_a_response(resp, 0x9999))

    def test_execute_live_cycle_tracks_q5_probe_and_leftover_ports(self) -> None:
        with tempfile.TemporaryDirectory() as td_raw:
            td = Path(td_raw)
            mod_dir, base_paths = _make_fake_env(td, builtin_wwan=True)
            dev_dir = td / "dev"
            dev_dir.mkdir()
            ev_dir = td / "ev"

            paths = dataclasses.replace(base_paths, dev_dir=dev_dir)
            base_dmesg = "\n".join(
                [
                    "HS3 verified: data0=0x0 ch=0 seq=0 assert=0 boot_ready_id=0x53000001",
                    "DPMAIF v3 probe setup OK: cap=0x1 rst_ver=1 coda=0x1 infra=0x0 irq=(10,11) bat=128 pit=256",
                    "DPMAIF WWAN netdev & data path registered: links=1 max_links=22 txq=4 depth=128 budget=64 mtu=1500..3000",
                    "Q5 WWAN port registered: AT type=0 rx_ch=10 tx_ch=12 preopen_allow=1",
                    "Q5 WWAN port registered: MIPC0 type=8 rx_ch=214 tx_ch=215 preopen_allow=0",
                    "Q5 CCIF port bind OK: q=5 off=0x860c8 span=0xa028 (at_rx_pkts=1 at_preopen=1 mipc_drops=0)",
                ]
            )

            clock = [0.0]

            def fake_port_probe(**_kwargs):
                return {
                    "at_dev_exists": True,
                    "mipc_dev_exists": True,
                    "at_open_ok": True,
                    "at_preopen_rx_bytes": 43,
                    "at_preopen_rx_chunks": 1,
                    "at_ping_ok": True,
                    "at_cgmm_ok": True,
                    "mipc_open_ok": True,
                    "mipc_rx_bytes": 0,
                    "sim1_pin_ready": True,
                    "sim1_registered": False,
                    "wwan0_data_call_up": False,
                }

            rc, summary, text = probe.execute_live_cycle(
                sensitive_root_mode="option-a-tmpfs",
                fs_mode_param="sensitive_root_mode",
                observe_seconds=1.0,
                module_dir=mod_dir,
                evidence_dir=ev_dir,
                allow_builtin_wwan=True,
                run_cmd=FakeRunner(dmesg_after=base_dmesg),
                paths=paths,
                sleep_fn=lambda dt: clock.__setitem__(0, clock[0] + dt),
                monotonic_fn=lambda: clock[0],
                port_probe_fn=fake_port_probe,
            )
            self.assertEqual(rc, 0)
            self.assertTrue(summary["q5_probe"]["at_ping_ok"])
            self.assertIn("Q5 probe: at_dev=True", text)

            # Leftover /dev/wwan0at0 after rmmod must fail overall_ok
            (dev_dir / "wwan0at0").write_text("", encoding="utf-8")
            clock[0] = 0.0
            rc2, summary2, _ = probe.execute_live_cycle(
                sensitive_root_mode="option-a-tmpfs",
                fs_mode_param="sensitive_root_mode",
                hs3_only=True,
                observe_seconds=1.0,
                module_dir=mod_dir,
                evidence_dir=ev_dir,
                allow_builtin_wwan=True,
                run_cmd=FakeRunner(dmesg_after="HS3 verified: data0=0x0 ch=0 seq=0 assert=0 boot_ready_id=0x53000001\n"),
                paths=paths,
                sleep_fn=lambda dt: clock.__setitem__(0, clock[0] + dt),
                monotonic_fn=lambda: clock[0],
                port_probe_fn=fake_port_probe,
            )
            self.assertEqual(rc2, 1)
            self.assertTrue(summary2["teardown"]["wwan0at0_present_after"])

    def test_parses_q4_fs_summary_and_new_at_helpers(self) -> None:
        log = "\n".join(
            [
                "post-release (hs_rc=0 fsm=4 fail=0): boot0=0x5443000c (exp=0x5443000c, expected) boot1=0x53320000 irq=(964,0) wdt_irq=0 rchnum=0x00008013 ex=0",
                "HS1 match=1 parsed=1 (data0=0xffffffff seq=0 feat_q=1) hs2_sent=1 (sram=172 smem=864) hs3=1 rpc=33 last_rpc=0x4014 rpc_unhandled=0 fs_seen=1 fs=896 fs_denied=11 last_fs=0x1022 fs_st=0 fs_unhandled=0 fs_pol_stop=0",
                "HS3 verified: data0=0x00000000 ch=0 seq=1 assert=0 boot_ready_id=0x00000000",
                "Q4 FS[35] DENIED: op=0x1007 class=sensitive:nvcfg status=-16",
                "Q4 FS[57] DENIED: op=0x1022 class=sensitive:nvcfg status=-16",
                "Q4 FS[58] DENIED: op=0x1022 class=sensitive:nvcfg status=-16",
                "Q4 FS summary (teardown): total=2345 ok=1980 err=350 denied=15 unknown_drv=4 last_op=0x1005 last_st=0",
            ]
        )
        parsed = probe.parse_kernel_log(log)
        hs = parsed["handshake"]
        self.assertEqual(hs["fs_count"], 2345)
        self.assertEqual(hs["fs_ok"], 1980)
        self.assertEqual(hs["fs_err"], 350)
        self.assertEqual(hs["fs_denied"], 15)
        self.assertEqual(hs["fs_unknown_drv"], 4)
        self.assertEqual(hs["last_fs"], "0x1005")
        self.assertEqual(hs["fs_st"], 0)
        self.assertEqual(
            hs["fs_denied_ops"],
            [
                {"op_hex": "0x1007", "class_label": "sensitive:nvcfg", "status": -16, "count": 1},
                {"op_hex": "0x1022", "class_label": "sensitive:nvcfg", "status": -16, "count": 2},
            ],
        )
        text = probe.format_summary_text(parsed)
        self.assertIn("FS sequence (0): fs_seen=True fs=2345 denied=15 ok=1980 err=350 unknown_drv=4 last_op=0x1005 last_st=0", text)
        self.assertIn("FS denied ops: 0x1007[sensitive:nvcfg]=-16x1, 0x1022[sensitive:nvcfg]=-16x2", text)

        self.assertEqual(probe._classify_emm_reject_cause(15), "no_suitable_cells_in_ta")
        self.assertEqual(probe._classify_emm_reject_cause(0), "none")
        self.assertEqual(probe._classify_ceer_text("\r\n+CEER: PLMN not allowed\r\nOK\r\n"), "plmn_not_allowed")

        cereg_4 = probe.parse_at_response_sanitized("AT+CEREG?", "\r\n+CEREG: 3,3,1,11\r\nOK\r\n")
        self.assertEqual(cereg_4["reg_stat"], 3)
        self.assertEqual(cereg_4["reg_reject_cause"], 11)
        self.assertEqual(cereg_4["reg_reject_cause_class"], "plmn_not_allowed")

        epbseh = probe.parse_at_response_sanitized("AT+EPBSEH?", '\r\n+EPBSEH: "00000001","000000a0","00","ff"\r\nOK\r\n')
        self.assertEqual(epbseh["epbseh_masks"], ["00000001", "000000a0", "00", "ff"])

        epbseh_long = probe.parse_at_response_sanitized(
            "AT+EPBSEH?",
            '\r\n+EPBSEH: "0000009a","000400bb","00000000000000000b0f18df","00000000000001e200000042"\r\nOK\r\n',
        )
        self.assertEqual(len(epbseh_long["epbseh_masks"]), 4)

        cops_scan = probe.parse_at_response_sanitized(
            "AT+COPS=?",
            '\r\n+COPS: (2,"SecretOperA","OpA","99901",7),(1,"SecretOperB","OpB","99902",0),,(0,1,2,3,4),(0,1,2)\r\nOK\r\n',
        )
        self.assertTrue(cops_scan["ok"])
        self.assertEqual(cops_scan["cops_scan_oper_count"], 2)
        self.assertEqual(
            cops_scan["cops_scan_entries"],
            [
                {"stat": 2, "stat_class": "current", "act": 7, "act_class": "E-UTRAN"},
                {"stat": 1, "stat_class": "available", "act": 0, "act_class": "GSM"},
            ],
        )
        self.assertNotIn("SecretOper", json.dumps(cops_scan))
        self.assertNotIn("99901", json.dumps(cops_scan))

        ecell = probe.parse_at_response_sanitized(
            "AT+ECELL",
            '\r\n+ECELL: 1,7,"1A2B","01234567",999,01,100,1300,50,1,20,45,10,0\r\nOK\r\n',
        )
        self.assertEqual(ecell["ecell_count"], 1)
        self.assertEqual(ecell["ecell_rats"], [7])
        self.assertNotIn("01234567", json.dumps(ecell))

        enbr = probe.parse_at_response_sanitized(
            "AT+ENBR",
            "\r\n+ENBR: 2,1300,50\r\n+ENBR: 1,100,20,12\r\nOK\r\n",
        )
        self.assertEqual(enbr["enbr_count"], 2)
        self.assertEqual(enbr["enbr_rats"], [2, 1])

        erftx = probe.parse_at_response_sanitized("AT+ERFTX=11", "\r\n+ERFTX: 11,1,0,2,3\r\nOK\r\n")
        self.assertEqual(erftx["erftx11_values"], [11, 1, 0, 2, 3])

        fs_stat_log = "Q4 FS stat[0]: op=0x101a class=real:z st=90 post_hs3=1 denied=0 cnt=1\n"
        parsed_stat = probe.parse_kernel_log(fs_stat_log)
        self.assertEqual(
            parsed_stat["handshake"]["fs_stats"],
            [
                {
                    "op_hex": "0x101a",
                    "op_name": "GETDRIVE",
                    "class_label": "real:z",
                    "status": 90,
                    "post_hs3": True,
                    "denied": False,
                    "count": 1,
                }
            ],
        )
        stat_txt = probe.format_summary_text(parsed_stat)
        self.assertIn("FS stats: GETDRIVE(real:z):st=90,p3=1,x1", stat_txt)
        self.assertEqual(probe.validate_cops_scan_seconds(160.0), 160.0)
        with self.assertRaises(ValueError):
            probe.validate_cops_scan_seconds(190.0)

    def test_reject_urc_summary_and_no_data_setup(self) -> None:
        # ECCAUSE numeric parse, sanitizing away all text.
        ecc = probe.parse_at_response_sanitized("AT+ECCAUSE", "\r\n+ECCAUSE: 1,0,15\r\nOK\r\n")
        self.assertEqual(ecc["eccause_vals"], [1, 0, 15])
        self.assertNotIn("OK", json.dumps(ecc))

        ecfgset = probe.parse_at_response_sanitized('AT+ECFGSET="report_eimsreginfo_urc","1"', "\r\nOK\r\n")
        self.assertTrue(ecfgset["ok"])
        self.assertTrue(ecfgset["ecfgset_ok"])

        # MTK reject URC aggregation: numeric fields only.
        events = [
            {"t_s": 1.0, "urc": "EREJINFO", "vals": [7, 1, 0, 2, 11]},
            {"t_s": 2.0, "urc": "ENWREJAC", "vals": [2, 11, 7, 0, 0, 0, 0, 0, 0, 0, 0, 0]},
            {"t_s": 3.0, "urc": "ECCAUSE", "vals": [1, 0, 14]},
            {"t_s": 4.0, "urc": "CEREG", "stat": 3, "trailing": [0, 14]},
            {"t_s": 5.0, "urc": "CGEV", "ev": "nw_detach"},
        ]
        summary = probe._summarize_reject_urcs(events)
        self.assertEqual(summary["erejinfo_vals"], [7, 1, 0, 2, 11])
        self.assertEqual(summary["enwrejac_vals"], [2, 11, 7, 0, 0, 0, 0, 0, 0, 0, 0, 0])
        self.assertEqual(summary["eccause_vals"], [1, 0, 14])
        self.assertEqual(summary["reject_cause_codes"], [1, 2, 7, 11, 14])
        self.assertEqual(summary["reject_domains"], ["cause"])
        empty = probe._summarize_reject_urcs([])
        self.assertIsNone(empty["erejinfo_vals"])
        self.assertEqual(empty["reject_cause_codes"], [])

        # +ENWREJAC URC extraction from a live stream.
        urcs = probe._extract_sanitized_urcs_from_text(
            "+ENWREJAC: 2,11,7,0,0,0,0,0,0,0,0,0\r\n+ECCAUSE: 1,0,3\r\n",
            9.9,
        )
        self.assertEqual(
            urcs,
            [
                {"t_s": 9.9, "urc": "ENWREJAC", "vals": [2, 11, 7, 0, 0, 0, 0, 0, 0, 0, 0, 0]},
                {"t_s": 9.9, "urc": "ECCAUSE", "vals": [1, 0, 3]},
            ],
        )

        # --no-data-setup CLI flag exists and is wired end to end.
        parser = probe.build_parser()
        args = parser.parse_args(
            [
                "--dry-run",
                "--sensitive-root-mode",
                "scratch",
                "--no-data-setup",
            ]
        )
        self.assertTrue(args.no_data_setup)

        src = Path(probe.__file__).read_text()
        self.assertIn("no_data_setup", src)
        # Data-setup commands must be gated on the flag in the probe source.
        self.assertIn("(not no_data_setup)", src)

    def test_mtk_extended_reg_urc_positional_parse(self) -> None:
        # MTK extended +EGREG URC: <n>,"lac","ci",<eAct>,"rac",<nwk_existence>,
        # <roam_indicator>,<cause_type>,<reject_cause>,<dcnr>,<endc_sib>,<endc_avail>.
        # The quoted identifiers must never be stored.
        raw = (
            '+EGREG: 3,"A1B2","001234567",13,"2F",1,0,0,14,0,2,1\r\n'
            '+EGREG: 3,"A1B2","001234567",4096,"FF",1,0,1,11,0,2,1\r\n'
        )
        evs = probe._parse_mtk_extended_reg_urcs(raw)
        self.assertEqual(len(evs), 2)
        self.assertEqual(
            evs[0],
            {
                "urc": "EGREG",
                "stat": 3,
                "act": 13,
                "cause_type": 0,
                "reject_cause": 14,
                "tail_nums": [0, 14, 0, 2, 1],
            },
        )
        self.assertEqual(evs[1]["cause_type"], 1)
        self.assertEqual(evs[1]["reject_cause"], 11)
        text = json.dumps(evs)
        self.assertNotIn("A1B2", text)
        self.assertNotIn("001234567", text)
        self.assertNotIn("2F", text)

        summary = probe._summarize_reject_urcs([{"t_s": 0.0, **e} for e in evs])
        self.assertEqual(summary["reject_cause_codes"], [11, 14])
        self.assertEqual(summary["reject_cause_types"], [0, 1])
        self.assertEqual(len(summary["ext_reg_reject"]), 2)
        self.assertEqual(summary["ext_reg_reject"][0]["reject_cause"], 14)

        # Non-reject stats must not contribute codes.
        idle = probe._parse_mtk_extended_reg_urcs('+EGREG: 2,"A1B2","001234567",7,"FF",1,0,0,0,0,2,1\r\n')
        self.assertEqual(idle[0]["stat"], 2)
        empty_sum = probe._summarize_reject_urcs([{"t_s": 0.0, **idle[0]}])
        self.assertEqual(empty_sum["reject_cause_codes"], [])

        plmn = probe._extract_plmn_from_cops_numeric('\r\n+COPS: 0,2,"99901",7\r\nOK\r\n')
        self.assertEqual(plmn, ("999", "01"))
        xml_sample = (
            '<apns count="2">'
            '<apn carrier="FakeMVNO" mcc="999" mnc="01" apn="mvno.apn" type="default" mvno_type="spn" protocol="IP" />'
            '<apn carrier="FakeMain" mcc="999" mnc="01" apn="main.internet" type="default,supl" protocol="IPV4V6" />'
            "</apns>"
        )
        self.assertEqual(probe._select_default_apn_from_xml(xml_sample, "999", "01"), ("main.internet", "IPV4V6"))

        egtype = probe.parse_at_response_sanitized("AT+EGTYPE?", "\r\n+EGTYPE: 1\r\nOK\r\n")
        self.assertEqual(egtype["egtype_mode"], 1)
        cemode = probe.parse_at_response_sanitized("AT+CEMODE?", "\r\n+CEMODE: 2\r\nOK\r\n")
        self.assertEqual(cemode["cemode"], 2)
        cgclass = probe.parse_at_response_sanitized("AT+CGCLASS?", '\r\n+CGCLASS: "B"\r\nOK\r\n')
        self.assertEqual(cgclass["cgclass"], "B")
        ecncfg = probe.parse_at_response_sanitized("AT+ECNCFG?", "\r\n+ECNCFG: 1,1,,1\r\nOK\r\n")
        self.assertEqual(ecncfg["ecncfg_values"], [1, 1, 1])
        cgact_err = probe.parse_at_response_sanitized("AT+CGACT=1,1", "\r\n+CME ERROR: 3663\r\n")
        self.assertFalse(cgact_err["ok"])
        self.assertEqual(cgact_err["cme_err"], 3663)

        cli_args = probe.build_parser().parse_args(
            [
                "--dry-run",
                "--sensitive-root-mode",
                "option-a-tmpfs",
                "--reg-variations",
                "--skip-cops2",
                "--lte-attach-test",
                "--ia-pdp-probe",
                "--force-cgatt",
            ]
        )
        self.assertTrue(cli_args.reg_variations)
        self.assertTrue(cli_args.skip_cops2)
        self.assertTrue(cli_args.lte_attach_test)
        self.assertTrue(cli_args.ia_pdp_probe)
        self.assertTrue(cli_args.force_cgatt)

        psbearer = probe.parse_at_response_sanitized("AT+PSBEARER?", "\r\n+PSBEARER: 1,1\r\nOK\r\n")
        self.assertEqual(psbearer["psbearer_values"], [1, 1])
        epsb = probe.parse_at_response_sanitized("AT+EPSB?", "\r\n+EPSB: 1\r\nOK\r\n")
        self.assertEqual(epsb["epsb_val"], 1)
        edefroam = probe.parse_at_response_sanitized("AT+EDEFROAM?", "\r\n+EDEFROAM: 1\r\nOK\r\n")
        self.assertEqual(edefroam["edefroam_val"], 1)
        edatasim = probe.parse_at_response_sanitized("AT+EDATASIM?", "\r\n+EDATASIM: 1\r\nOK\r\n")
        self.assertEqual(edatasim["edatasim_val"], 1)
        edallow = probe.parse_at_response_sanitized("AT+EDALLOW?", "\r\n+EDALLOW: 2,1\r\nOK\r\n")
        self.assertEqual(edallow["edallow_values"], [2, 1])
        eroambar = probe.parse_at_response_sanitized("AT+EROAMBAR?", "\r\n+EROAMBAR: 0,0\r\nOK\r\n")
        self.assertEqual(eroambar["eroambar_values"], [0, 0])
        epscfg = probe.parse_at_response_sanitized(
            'AT+EPSCONFIG?,"nr_ps"', '\r\n+EPSCONFIG: "nr_ps",0\r\nOK\r\n'
        )
        self.assertEqual(epscfg["epsconfig_nr_ps"], 0)

        eapnact_ok = probe.parse_at_response_sanitized(
            'AT+EAPNACT=1,"main.internet","default",0',
            "\r\n+EAPNACT: 0,0\r\n+CGEV: ME PDN ACT 3\r\nOK\r\n",
        )
        self.assertTrue(eapnact_ok["ok"])
        self.assertEqual(eapnact_ok["eapnact_aid"], 3)
        self.assertEqual(eapnact_ok["eapnact_cause"], 0)

        epdn_addr_raw = '\r\n+EPDN: 3,"addr","192.0.2.10","2001:db8::10"\r\nOK\r\n'
        epdn_addr_san = probe.parse_at_response_sanitized('AT+EPDN=3,"addr"', epdn_addr_raw)
        self.assertTrue(epdn_addr_san["has_ipv4"])
        self.assertTrue(epdn_addr_san["has_ipv6"])
        self.assertNotIn("192.0.2.10", json.dumps(epdn_addr_san))
        self.assertNotIn("2001:db8::10", json.dumps(epdn_addr_san))
        self.assertEqual(
            probe._extract_epdn_addr_params(epdn_addr_raw),
            {"ipv4": "192.0.2.10", "ipv6": "2001:db8::10"},
        )
        epdn_ran = probe.parse_at_response_sanitized('AT+EPDN=3,"ran"', '\r\n+EPDN: 3,"ran",2\r\nOK\r\n')
        self.assertEqual(epdn_ran["epdn_ran"], 2)
        epdn_mtu = probe.parse_at_response_sanitized('AT+EPDN=3,"mtu"', '\r\n+EPDN: 3,"mtu",1500\r\nOK\r\n')
        self.assertEqual(epdn_mtu["epdn_mtu"], 1500)
        epdn_deact = probe.parse_at_response_sanitized(
            'AT+EPDN=0,"deact_info"', '\r\n+EPDN: 0,"deact_info",33\r\nOK\r\n'
        )
        self.assertEqual(epdn_deact["epdn_deact_cause"], 33)

        prof = probe._select_default_apn_profile_from_xml(
            (
                '<apns count="1">'
                '<apn carrier="FakeMain" mcc="999" mnc="01" apn="main.internet" '
                'type="default,supl" protocol="IPV4V6" roaming_protocol="IP" authtype="3" '
                'user="u" password="p" bearer_bitmask="0" />'
                "</apns>"
            ),
            "999",
            "01",
        )
        self.assertEqual(
            prof,
            {
                "apn": "main.internet",
                "apn_type": "default,supl",
                "protocol": "IPV4V6",
                "roaming_protocol": "IP",
                "authtype": 2,
                "user": "u",
                "password": "p",
                "bearer_bitmask": 0x7FFDFFFF,
            },
        )
        self.assertEqual(
            probe._extract_ehplmn_plmn_candidates('\r\n+CRSM: 144,0,"99F910FFFFFF"\r\nOK\r\n'),
            [("999", "01")],
        )
        self.assertEqual(
            probe._extract_sim_plmn_candidates_in_memory(
                ef_imsi_crsm_raw='\r\n+CRSM: 144,0,"089999100000000001"\r\nOK\r\n',
                crsm_raw='\r\n+CRSM: 144,0,"00000002"\r\nOK\r\n',
            ),
            [("999", "01"), ("999", "010")],
        )
        stock_cli = probe.build_parser().parse_args(
            [
                "--dry-run",
                "--sensitive-root-mode",
                "real",
                "--stock-data-seq",
                "--blank-ia-apn",
                "--gsm-attach-test",
                "--home-plmn-probe",
            ]
        )
        self.assertTrue(stock_cli.stock_data_seq)
        self.assertTrue(stock_cli.blank_ia_apn)
        self.assertTrue(stock_cli.gsm_attach_test)
        self.assertTrue(stock_cli.home_plmn_probe)

        fake_counters = {"at_cmds": 0}
        with mock.patch.object(
            probe,
            "_send_at_raw",
            side_effect=[
                ('\r\n+CRSM: 144,0,"99F910FFFFFF"\r\nOK\r\n', {"ok": True}),
            ],
        ):
            self.assertEqual(
                probe._lookup_home_plmn_code_in_memory(
                    afd=10,
                    deadline=100.0,
                    monotonic_fn=lambda: 10.0,
                    counters=fake_counters,
                ),
                "99901",
            )
        with mock.patch.object(
            probe,
            "_send_at_raw",
            side_effect=[
                ('\r\n+CRSM: 144,0,"FFFFFFFFFFFF"\r\nOK\r\n', {"ok": True}),
                ('\r\n+CRSM: 144,0,"FFFFFFFFFFFF"\r\nOK\r\n', {"ok": True}),
                ('\r\n+CRSM: 144,0,"089999100000000001"\r\nOK\r\n', {"ok": True}),
                ('\r\n+CRSM: 144,0,"00000002"\r\nOK\r\n', {"ok": True}),
            ],
        ):
            self.assertEqual(
                probe._lookup_home_plmn_code_in_memory(
                    afd=10,
                    deadline=100.0,
                    monotonic_fn=lambda: 10.0,
                    counters=fake_counters,
                ),
                "99901",
            )
        with mock.patch.object(
            probe,
            "_send_at_raw",
            side_effect=[
                ('\r\n+CRSM: 106,130\r\nOK\r\n', {"ok": True}),
                ('\r\n+CRSM: 108,6\r\nOK\r\n', {"ok": True}),
                ('\r\n+CRSM: 144,0,"99F910FFFFFF"\r\nOK\r\n', {"ok": True}),
            ],
        ):
            diag: list[dict[str, object]] = []
            self.assertEqual(
                probe._lookup_home_plmn_code_in_memory(
                    afd=10,
                    deadline=100.0,
                    monotonic_fn=lambda: 10.0,
                    counters=fake_counters,
                    diag_sw=diag,
                ),
                "99901",
            )
            self.assertEqual(diag[-1]["sw1"], 144)

        self.assertEqual(probe.parse_at_response_sanitized("AT+ES3G?", "+ES3G: 1,1\r\nOK\r\n")["es3g_values"], [1, 1])
        self.assertEqual(probe.parse_at_response_sanitized("AT+EMOBD?", "+EMOBD: 0\r\nOK\r\n")["emobd_val"], 0)
        self.assertEqual(probe.parse_at_response_sanitized("AT+EDRAT?", "+EDRAT: 1\r\nOK\r\n")["edrat_val"], 1)
        self.assertEqual(probe.parse_at_response_sanitized("AT+ESIMAPP=1,0", '+ESIMAPP: 1, 2, "AIDHEX"\r\nOK\r\n')["int_fields"], [1, 2])
        urcs = probe._extract_sanitized_urcs_from_text(
            '+EREJINFO: 1, 14, 7, 1, 0, 2\r\n+CEREG: 2,"BEEF","12345678",7,0,14\r\n+CGEV: NW DETACH\r\n',
            12.3,
        )
        self.assertEqual(urcs[0], {"t_s": 12.3, "urc": "EREJINFO", "vals": [1, 14, 7, 1, 0, 2]})
        self.assertEqual(urcs[1], {"t_s": 12.3, "urc": "CEREG", "stat": 2, "act": 7, "trailing": [0, 14]})
        self.assertEqual(urcs[2], {"t_s": 12.3, "urc": "CGEV", "ev": "nw_detach"})

    def test_mux_dsds_helpers_and_sanitization(self) -> None:
        # 1. TS 27.010 basic-mode frame round-trip and corrupted-FCS rejection
        f_sabm = probe._cmux_build_frame(8, 0x3F, b"", cr=1)
        f_uih = probe._cmux_build_frame(8, 0xEF, b"AT+CPIN?\r", cr=1)
        f_long = probe._cmux_build_frame(3, 0xEF, b"A" * 140, cr=1)
        buf = bytearray(f_sabm + f_uih + f_long)
        frames = probe._cmux_parse_frames(buf)
        self.assertEqual(len(frames), 3)
        self.assertEqual(frames[0], (8, 1, 0x3F, b"", True))
        self.assertEqual(frames[1], (8, 1, 0xEF, b"AT+CPIN?\r", True))
        self.assertEqual(frames[2], (3, 1, 0xEF, b"A" * 140, True))
        self.assertEqual(len(buf), 1)  # trailing 0xF9 delimiter kept

        bad = bytearray(f_uih)
        bad[-2] ^= 0x01  # corrupt FCS byte
        bad_frames = probe._cmux_parse_frames(bad)
        self.assertEqual(len(bad_frames), 1)
        self.assertFalse(bad_frames[0][4])

        # 2. CGPADDR + CGCONTRDP (4-octet, 8-octet, and self-IP exclusion from DNS)
        p4, p6 = probe._parse_cgpaddr_in_memory('+CGPADDR: 1,"192.0.2.10"\r\nOK\r\n')
        self.assertEqual(p4, "192.0.2.10")
        self.assertIsNone(p6)
        rdp = probe._parse_cgcontrdp_in_memory(
            '+CGCONTRDP: 1,5,"test.apn","192.0.2.10.255.255.255.0","",'
            '"198.51.100.1","198.51.100.2"\r\nOK\r\n'
        )
        self.assertEqual(rdp["ipv4"], "192.0.2.10")
        self.assertEqual(rdp["dns_v4"], ["198.51.100.1", "198.51.100.2"])
        dns_only = probe._extract_dns_v4_excluding_self(
            '+EPDN: 1,"addr",0,"192.0.2.10","198.51.100.9"\r\nOK\r\n',
            "192.0.2.10",
        )
        self.assertEqual(dns_only, ["198.51.100.9"])

        # 3. --mux-dsds CLI flag and sanitized MUX-DSDS summary line
        args = probe.build_parser().parse_args(
            ["--dry-run", "--sensitive-root-mode", "real", "--mux-dsds"]
        )
        self.assertTrue(args.mux_dsds)
        sample = {
            "handshake": {
                "stage_reached": "HS3_READY",
                "hs_rc": 0,
                "fsm_state_name": "READY",
                "fail_reason_name": "NONE",
                "hs1_match": True,
                "hs1_parsed": True,
                "hs2_sent": True,
                "hs3_verified": True,
                "rpc_count": 33,
                "rpc_unhandled": 0,
                "fs_seen": True,
                "fs_count": 10,
                "fs_denied": 0,
                "fs_stats": [],
            },
            "fs_sequence": [],
            "exception": {
                "ccif_ex": False,
                "wdt_irq_count": 0,
                "ex_overview_v5": False,
                "ex_type": None,
                "code": None,
                "file_basename": None,
                "line": None,
                "kernel_fault_lines": 0,
            },
            "dpmaif": {
                "status": "net_registered",
                "ver": 3,
                "coda_ver": "0x20171111",
                "bat_entries": 8192,
                "pit_entries": 16384,
                "net_registered": True,
                "l2_err_count": 0,
                "tx_done_err_count": 0,
            },
            "q5": {
                "bind_ok": True,
                "ports_registered": [{"name": "ttyC0"}],
                "at_preopen_pkts": 1,
                "at_preopen_bytes": 40,
                "mipc_preopen_drops": 0,
                "err_count": 0,
            },
            "q5_probe": {
                "mux_dsds": True, "cmux_ok": True, "dlcis_opened": 7, "mux_bad_fcs": 0,
                "active_slot": 2, "reg_t_s": 50.6, "creg_stat": 1, "cgreg_stat": 1,
                "cereg_stat": 1, "cgatt": 1, "eapnact_ok": True, "eapnact_aid": 1,
                "epdn_ifst_ok": True, "pdp_has_ipv4": True, "pdp_has_dns": True,
                "pdp_ip_configured": True, "dns_ok": True, "dns_has_a": True,
                "http_ok": True, "http_status": 200, "http_rx_bytes": 930,
                "wwan0_tx_packets": 8, "wwan0_tx_bytes": 481,
                "wwan0_rx_packets": 7, "wwan0_rx_bytes": 1383,
            },
            "teardown": {
                "mtcmos_off": "powered_off",
                "flight_mode_on": True,
                "rmmod_ok": True,
                "modules_remaining": [],
                "wwan0_present_after": False,
                "wwan0at0_present_after": False,
                "wwan0mipc0_present_after": False,
                "same_boot_id": True,
            },
        }
        rendered = probe.format_summary_text(sample)
        self.assertIn("MUX-DSDS:", rendered)
        self.assertIn("http=True(200,930B)", rendered)
        self.assertIn("wwan0_rx=7p/1383B", rendered)
        probe.assert_sanitized_text(rendered)


if __name__ == "__main__":
    unittest.main()
