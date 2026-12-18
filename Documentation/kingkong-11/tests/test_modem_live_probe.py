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
            "parm:           sensitive_root_mode:charp\n"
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

    def test_rejects_disallowed_or_path_like_sensitive_root_mode(self) -> None:
        for bad in ("", "none", "auto", "/mnt/vendor/nvdata", "Z:\\NVRAM", "a..b", "bad mode"):
            out = io.StringIO()
            err = io.StringIO()
            with redirect_stdout(out), redirect_stderr(err):
                rc = probe.main(["--dry-run", "--sensitive-root-mode", bad])
            self.assertEqual(rc, 2, f"expected rc=2 for mode {bad!r}")

    def test_rejects_unbounded_observe_seconds(self) -> None:
        for bad in ("0", "-5", "60.1", "120"):
            err = io.StringIO()
            with redirect_stderr(err):
                rc = probe.main(
                    [
                        "--dry-run",
                        "--sensitive-root-mode",
                        "option-a-tmpfs",
                        "--observe-seconds",
                        bad,
                    ]
                )
            self.assertEqual(rc, 2)

    def test_execute_live_refuses_missing_any_guard_and_never_runs_insmod(self) -> None:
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
            variants = [
                base_args,
                base_args + ["--confirm-live-probe", "YES"],
                base_args + ["--confirm-live-probe", "CONFIRM"],
                base_args + ["--confirm-live-probe", "CONFIRM", "--owner-decision", "issue96-opt-a"],
                base_args
                + [
                    "--confirm-live-probe",
                    "CONFIRM",
                    "--owner-decision",
                    "issue96-opt-a",
                    "--allow-md1-release",
                ],
            ]
            for argv in variants:
                err = io.StringIO()
                with redirect_stderr(err):
                    rc = probe.main(
                        argv, run_cmd=runner, paths=paths, geteuid_fn=lambda: 0
                    )
                self.assertEqual(rc, 2, f"should fail gating for {argv}")
                self.assertEqual(runner.calls, [])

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
            self.assertIn("Parsed Log Summary:", out.getvalue())
            self.assertIn("0x1001(OPEN)->-16[sensitive:protect-f]", out.getvalue())
            text = out.getvalue()
            self.assertIn("DRY-RUN MODE: zero hardware calls", text)
            self.assertIn("sensitive_root_mode=option-a-tmpfs", text)
            self.assertIn("[PASS] module_vermagic_match", text)
            self.assertIn("[PASS] infracfg_ao_clock_gates", text)
            self.assertIn("[PASS] no_modem_modules_loaded", text)
            self.assertFalse(any(Path(c[0]).name in ("insmod", "rmmod") for c in runner.calls))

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
            self.assertIn("sensitive_root_mode", out.getvalue())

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
            self.assertIn("Parsed Log Summary:", out.getvalue())
            self.assertIn("0x1001(OPEN)->-16[sensitive:protect-f]", out.getvalue())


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
        for leaky in (
            "class=Z:\\NVRAM\\MP0B_001",
            "path=/mnt/vendor/nvdata/md",
            "imei=123456789012345",
            "calibrat_blob=abcd",
        ):
            with self.assertRaises(ValueError):
                probe.assert_sanitized_text(leaky)

    def test_extract_new_dmesg_lines(self) -> None:
        before = "line1\nline2\nline3\n"
        after = "line1\nline2\nline3\nnew1\nnew2\n"
        self.assertEqual(probe.extract_new_dmesg_lines(before, after), ["new1", "new2"])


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
                sensitive_root_mode="option-a-tmpfs",
                fs_mode_param="sensitive_root_mode",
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

            insmods = [Path(c[1]).name for c in runner.calls if Path(c[0]).name == "insmod"]
            self.assertEqual(insmods, [ko for _, ko in probe.MODULE_LOAD_ORDER])
            boot_insmod = [c for c in runner.calls if Path(c[0]).name == "insmod" and Path(c[1]).name == "mtk-md1-boot.ko"][0]
            self.assertIn("allow_md1_release=1", boot_insmod)
            self.assertIn("allow_dpmaif_probe=1", boot_insmod)
            self.assertIn("sensitive_root_mode=option-a-tmpfs", boot_insmod)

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
        for forbidden in ("/dev/mem", "md1img", "AT+CGACT", "AT+CGDCONT", "/sbin/reboot", "fastboot", "systemctl"):
            self.assertNotIn(forbidden, joined)
        self.assertNotIn("os.kill", src)
        self.assertIn("stdin=subprocess.DEVNULL", src)
        self.assertIn("MAX_OBSERVE_SECONDS = 60.0", src)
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


if __name__ == "__main__":
    unittest.main()
