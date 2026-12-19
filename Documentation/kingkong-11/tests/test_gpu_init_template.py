#!/usr/bin/python3
# SPDX-License-Identifier: BSD-3-Clause
"""Issue #98: kingkong11-gpu-init template must fail loudly, not silently.

Runs the repo template in an isolated temporary tree with stubbed
/bin/sh helpers (modprobe/lsmod/insmod/udevadm/sleep) and a fake
/usr/local/lib/modules, so no real module is ever loaded and the live
system is never touched. Never executes with ROOT="/".
"""

import os
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.dont_write_bytecode = True

DOC_DIR = Path(__file__).resolve().parent.parent
GPU_INIT = DOC_DIR / "kingkong11-gpu-init"
EXTRACT_DDK = Path("/usr/local/sbin/mt6855-extract-pvr-ddk.sh")


def _running_krel() -> str:
    """Kernel release the template will see in tests (stubbed `uname`)."""
    return "7.3.8-gtestkrel01"


def _sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while True:
            chunk = f.read(65536)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def _read_vermagic(ko_path: Path) -> str:
    data = ko_path.read_bytes()
    m = re.search(rb"vermagic=([^\x00 ]+)", data)
    return m.group(1).decode() if m else ""


class TestGpuInitTemplate(unittest.TestCase):
    """Template is a strict, non-interactive bring-up with explicit failures."""

    def setUp(self):
        self.assertTrue(GPU_INIT.is_file(), f"missing template {GPU_INIT}")
        self.script = GPU_INIT.read_text()
        self.tmpdir = tempfile.TemporaryDirectory(prefix="kk11-gpu-init-test-")
        self.addCleanup(self.tmpdir.cleanup)
        self.root = Path(self.tmpdir.name).resolve()
        self.assertNotEqual(str(self.root), "/")
        self.fake_bin = self.root / "fake-bin"
        self.fake_lib = self.root / "fake-lib"
        self.fake_dev = self.root / "fake-dev"
        self.fake_bin.mkdir(parents=True)
        self.fake_lib.mkdir(parents=True)
        self.fake_dev.mkdir(parents=True)
        self._stub_helpers()

    def _stub_helpers(self):
        """Write stub modprobe/insmod/lsmod/uname/sleep/test into fake-bin."""
        for name in ("modprobe", "insmod", "udevadm", "sleep", "chgrp", "chmod"):
            (self.fake_bin / name).write_text("#!/bin/sh\nexit 0\n")
            (self.fake_bin / name).chmod(0o755)
        # uname stub: fixed kernel release, independent of the host kernel.
        (self.fake_bin / "uname").write_text(
            f"#!/bin/sh\n[ \"$1\" = -r ] && echo {_running_krel()} || /usr/bin/uname \"$@\"\n"
        )
        (self.fake_bin / "uname").chmod(0o755)
        # lsmod stub: report nothing loaded unless STUB_LSMOD_FILE says so.
        (self.fake_bin / "lsmod").write_text(
            "#!/bin/sh\n"
            'cat "${STUB_LSMOD_FILE:-/dev/null}" 2>/dev/null\n'
            # A successful insmod makes the module appear in lsmod.
            'if [ -f "${STUB_LSMOD_AFTER_FILE:-/nonexistent}" ]; then\n'
            '  cat "${STUB_LSMOD_AFTER_FILE}" 2>/dev/null\n'
            "fi\n"
            "exit 0\n"
        )
        (self.fake_bin / "lsmod").chmod(0o755)
        # grep stub: plain grep, plus -c/-x regular-file checks for char nodes
        # ([ -c path ] in the template becomes a plain existence test via a
        # helper the test substitutes before running).
        (self.fake_bin / "grep").write_text("#!/bin/sh\nexec /usr/bin/grep \"$@\"\n")
        (self.fake_bin / "grep").chmod(0o755)

    def _device_checks_to_files(self, script: str) -> str:
        """Replace [ -c /dev/X ] checks with [ -f <tmp>/dev/X ] (no mknod in
        unprivileged tests; plain files prove the existence logic)."""
        mapping = {
            "/dev/dri/renderD128": self.fake_dev / "renderD128",
            "/dev/dri/card0": self.fake_dev / "card0",
            "/dev/pvr_sync": self.fake_dev / "pvr_sync",
            "/dev/dma_heap/system": self.fake_dev / "dma_heap_system",
        }
        for dev_path, fake in mapping.items():
            script = script.replace(f'[ -c "{dev_path}" ]', f'[ -f "{fake}" ]')
            script = script.replace(f"[ -c {dev_path} ]", f'[ -f "{fake}" ]')
        return script

    def _write_ko(self, krel: str, name: str = "pvrsrvkm_mt6855.ko",
                  subdir: str = "") -> Path:
        """Place a fake .ko for `krel` where the template expects it."""
        ko = self.fake_lib / krel / subdir / name
        ko.parent.mkdir(parents=True, exist_ok=True)
        # Minimal payload carrying a vermagic string the template greps for.
        # Real modules store it as one NUL-terminated string:
        # "vermagic=<krel> SMP preempt mod_unload aarch64".
        ko.write_bytes(
            b"\x00\x01ELF fake ko\nvermagic="
            + krel.encode()
            + b" SMP preempt mod_unload aarch64\x00"
        )
        ko.chmod(0o644)
        return ko

    def _env(self, krel: str, lsmod_file: str = "") -> dict:
        env = dict(os.environ)
        env["PATH"] = f"{self.fake_bin}:{env.get('PATH', '')}"
        env["STUB_LSMOD_FILE"] = lsmod_file or str(self.root / "lsmod.empty")
        Path(env["STUB_LSMOD_FILE"]).write_text("")
        return env

    def _run(self, krel: str, env_extra: dict | None = None, lsmod_after: str = "") -> subprocess.CompletedProcess:
        env = self._env(krel)
        # After a successful insmod, report the module as loaded so the
        # template's post-insmod lsmod check passes (simulated module load).
        lsmod = self.root / "lsmod.after"
        lsmod.write_text(lsmod_after)
        env["STUB_LSMOD_AFTER_FILE"] = str(lsmod)
        if lsmod_after:
            lsmod.write_text(lsmod_after)
        if env_extra:
            env.update(env_extra)
        # Rewrite the template's absolute module search paths so the test
        # never reads or writes the live filesystem.
        script = self.script.replace("/usr/local/lib/modules/", str(self.fake_lib) + "/")
        script = script.replace("/lib/modules/", str(self.fake_lib) + "/")
        script = script.replace("/usr/lib/modules/", str(self.fake_lib) + "/")
        script = self._device_checks_to_files(script)
        script = script.replace(
            "/usr/local/sbin/mt6855-extract-pvr-ddk.sh", str(EXTRACT_DDK)
        )
        script_path = self.root / "gpu-init-under-test.sh"
        script_path.write_text(script)
        script_path.chmod(0o755)
        return subprocess.run(
            ["sh", str(script_path)],
            capture_output=True,
            text=True,
            env=env,
            cwd=str(self.root),
            timeout=30,
        )

    # --- template properties -------------------------------------------------

    def test_template_is_executable_shell(self):
        self.assertTrue(GPU_INIT.is_file())
        self.assertTrue(self.script.startswith("#!/bin/sh"))
        self.assertIn("set -eu", self.script)

    def test_template_fails_on_missing_module(self):
        """No module on disk -> non-zero exit, clear journal-visible message."""
        proc = self._run("7.3.8-gtestkrel01")
        self.assertNotEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn("ERROR", proc.stderr)
        self.assertIn("missing", proc.stderr.lower())

    def test_template_fails_on_vermagic_mismatch(self):
        """Module for another kernel -> refuse to insmod, non-zero exit."""
        # Same on-disk path as the running kernel, wrong vermagic inside.
        ko = self.fake_lib / _running_krel() / "pvrsrvkm_mt6855.ko"
        ko.parent.mkdir(parents=True, exist_ok=True)
        ko.write_bytes(b"vermagic=7.3.8-gOTHERkernel9 SMP preempt mod_unload aarch64\x00")
        proc = self._run(_running_krel())
        self.assertNotEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn("vermagic", proc.stderr)

    def test_template_fails_on_missing_mod_unload(self):
        """Module missing mod_unload (stale autoconf.h, #98) must be refused."""
        krel = _running_krel()
        ko = self.fake_lib / krel / "extra" / "pvrsrvkm_mt6855.ko"
        ko.parent.mkdir(parents=True, exist_ok=True)
        ko.write_bytes(f"vermagic={krel} SMP preempt aarch64\x00".encode())
        proc = self._run(krel)
        self.assertNotEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn("mod_unload", proc.stderr)

    def test_template_fails_when_mfg_pwr_missing_mod_unload(self):
        """Stale mt6855-mfg-pwr.ko without mod_unload (#98 regression) must fail."""
        krel = _running_krel()
        self._write_ko(krel, subdir="extra")
        mfg = self.fake_lib / krel / "kernel/drivers/soc/mediatek/mt6855-mfg-pwr.ko"
        mfg.parent.mkdir(parents=True, exist_ok=True)
        mfg.write_bytes(f"vermagic={krel} SMP preempt aarch64\x00".encode())
        proc = self._run(krel)
        self.assertNotEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn("mt6855-mfg-pwr.ko", proc.stderr)
        self.assertIn("mod_unload", proc.stderr)

    def test_template_fails_when_render_node_never_appears(self):
        """Module present and matching, but no render node -> non-zero exit."""
        self._write_ko(_running_krel())
        proc = self._run(_running_krel(), lsmod_after="pvrsrvkm_mt6855 1234 0 - Live 0x0\n")
        self.assertNotEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn("ERROR", proc.stderr)

    def test_template_succeeds_with_all_nodes(self):
        """All required char devices present -> exit 0 (happy path)."""
        ko = self._write_ko(_running_krel())
        for node in ("renderD128", "card0", "pvr_sync", "dma_heap_system"):
            (self.fake_dev / node).write_text("x")
        proc = self._run(
            _running_krel(),
            lsmod_after="pvrsrvkm_mt6855 1234 0 - Live 0x0\n",
        )
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertEqual(_read_vermagic(ko), _running_krel())

    def test_template_never_reports_success_on_failure(self):
        """Failure paths must not print a success-looking line."""
        self._write_ko("7.3.8-gOTHERkernel9")
        proc = self._run(_running_krel())
        self.assertNotEqual(proc.returncode, 0)
        self.assertNotIn("SUCCESS", (proc.stdout + proc.stderr).upper())

    def test_template_uses_set_e_and_die_helper(self):
        """Structure guarantee: set -eu plus an explicit die() helper."""
        self.assertIn("set -eu", self.script)
        self.assertRegex(self.script, r"die\(\)\s*\{")

    def test_template_checks_modprobe_failure(self):
        """A failing modprobe must be caught, not ignored."""
        self.assertIn("modprobe mt6855-mfg-pwr", self.script)
        self.assertIn("|| die", self.script)

    def test_template_succeeds_with_ota_staged_module(self):
        """The modules-tree path used by kingkong-11-kernel-update is found."""
        krel = _running_krel()
        self._write_ko(krel, subdir="extra")
        for node in ("renderD128", "card0", "pvr_sync", "dma_heap_system"):
            (self.fake_dev / node).write_text("x")
        proc = self._run(krel, lsmod_after="pvrsrvkm_mt6855 1234 0 - Live 0x0\n")
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)

    def test_template_prefers_modules_tree_over_usr_local(self):
        """When both exist, the kernel modules tree copy wins (OTA-staged)."""
        krel = _running_krel()
        tree_ko = self._write_ko(krel, subdir="extra")   # modules tree
        legacy = self.fake_lib / krel / "pvrsrvkm_mt6855.ko"
        legacy.parent.mkdir(parents=True, exist_ok=True)
        legacy.write_bytes(b"vermagic=7.3.8-gLEGACYlegacy SMP preempt\n")
        for node in ("renderD128", "card0", "pvr_sync", "dma_heap_system"):
            (self.fake_dev / node).write_text("x")
        proc = self._run(krel, lsmod_after="pvrsrvkm_mt6855 1234 0 - Live 0x0\n")
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertEqual(_read_vermagic(tree_ko), krel)

    def test_template_no_pixman_fallback(self):
        """Owner correction: no software-rendered fallback anywhere."""
        self.assertNotIn("pixman", self.script.lower())
        self.assertNotIn("LIBGL_ALWAYS_SOFTWARE", self.script)


if __name__ == "__main__":
    unittest.main(verbosity=2)
