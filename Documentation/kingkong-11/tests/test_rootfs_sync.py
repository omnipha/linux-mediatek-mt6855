#!/usr/bin/python3
# SPDX-License-Identifier: BSD-3-Clause
"""Isolated temporary-root idempotency regression for kingkong-11-rootfs-sync.

Every run passes an explicit non-empty --root inside tempfile.TemporaryDirectory()
and --src pointing at Documentation/kingkong-11/. Never runs against /.
"""

import hashlib
import os
import re
import shutil
import stat
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.dont_write_bytecode = True

DOC_DIR = Path(__file__).resolve().parent.parent
REPO_ROOT = DOC_DIR.parents[1]
BUILD_SCRIPT = REPO_ROOT / "build-kingkong11.sh"
SYNC_SCRIPT = DOC_DIR / "kingkong-11-rootfs-sync"
GETTY_SCRIPT = DOC_DIR / "kingkong-11-ttygs0-getty"
GPU_INIT_SCRIPT = DOC_DIR / "kingkong11-gpu-init"


def _sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while True:
            chunk = f.read(65536)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def _snapshot_tree(root):
    entries = []
    root_path = Path(root)
    for cur_root, dirnames, filenames in os.walk(root_path, followlinks=False):
        dirnames.sort()
        filenames.sort()
        for name in dirnames + filenames:
            p = Path(cur_root) / name
            rel = p.relative_to(root_path).as_posix()
            st = os.lstat(p)
            mode = stat.S_IMODE(st.st_mode)
            if stat.S_ISLNK(st.st_mode):
                entries.append(("link", rel, mode, os.readlink(p)))
            elif stat.S_ISDIR(st.st_mode):
                entries.append(("dir", rel, mode, None))
            else:
                entries.append(("file", rel, mode, _sha256(p)))
    entries.sort(key=lambda item: item[1])
    return entries


class TestRootfsSyncIsolated(unittest.TestCase):
    """Confined temporary-root idempotency and #79 drop-in assertions."""

    def setUp(self):
        self.tmpdir = tempfile.TemporaryDirectory(prefix="kk11-rootfs-sync-test-")
        self.addCleanup(self.tmpdir.cleanup)
        self.root = Path(self.tmpdir.name).resolve()
        # Guardrail: refuse any non-temporary or root path.
        self.assertTrue(str(self.root))
        self.assertNotEqual(str(self.root), "/")
        self.assertTrue(self.root.is_dir())

    def _run_sync(self, *extra_args, umask=0o022, env=None):
        cmd = [
            "sh",
            str(SYNC_SCRIPT),
            "--root",
            str(self.root),
            "--src",
            str(DOC_DIR),
            *extra_args,
        ]
        return subprocess.run(
            cmd,
            stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            timeout=15,
            umask=umask,
            env=env,
        )

    def test_idempotent_under_restrictive_umask_and_stages_issue79_files(self):
        # Run under caller umask 0077 to regress-test the 2e8facf97 umask fix.
        res1 = self._run_sync(umask=0o077)
        self.assertEqual(res1.returncode, 0, res1.stderr)
        self.assertEqual(res1.stdout, "")
        snap1 = _snapshot_tree(self.root)
        self.assertGreaterEqual(len(snap1), 60)

        res2 = self._run_sync(umask=0o077)
        self.assertEqual(res2.returncode, 0, res2.stderr)
        self.assertEqual(res2.stdout, "")
        snap2 = _snapshot_tree(self.root)
        self.assertEqual(snap1, snap2)

        dropin_dir = self.root / "etc/systemd/system/serial-getty@ttyGS0.service.d"
        dropin_file = dropin_dir / "10-kingkong11-udc.conf"
        staged_getty = self.root / "usr/local/sbin/kingkong-11-ttygs0-getty"
        staged_sync = self.root / "usr/local/sbin/kingkong-11-rootfs-sync"

        self.assertEqual(stat.S_IMODE(os.lstat(dropin_dir).st_mode), 0o755)
        self.assertEqual(stat.S_IMODE(os.lstat(dropin_file).st_mode), 0o644)
        self.assertEqual(stat.S_IMODE(os.lstat(staged_getty).st_mode), 0o755)
        self.assertEqual(stat.S_IMODE(os.lstat(staged_sync).st_mode), 0o755)

        self.assertEqual(
            dropin_file.read_text(encoding="utf-8"),
            "[Unit]\n"
            "StartLimitIntervalSec=0\n"
            "\n"
            "[Service]\n"
            "TTYPath=\n"
            "TTYReset=no\n"
            "TTYVHangup=no\n"
            "StandardInput=null\n"
            "StandardOutput=journal\n"
            "StandardError=journal\n"
            "Environment=TERM=vt220\n"
            "ExecStart=\n"
            "ExecStart=-/usr/local/sbin/kingkong-11-ttygs0-getty\n",
        )
        self.assertEqual(_sha256(staged_getty), _sha256(GETTY_SCRIPT))
        self.assertEqual(_sha256(staged_sync), _sha256(SYNC_SCRIPT))

        # #119 stage 12: staged journald drop-in matches journald-persistent-next.conf.
        jd = self.root / "etc/systemd/journald.conf.d/99-kingkong11-persistent.conf"
        self.assertEqual(stat.S_IMODE(os.lstat(jd).st_mode), 0o644)
        jd_text = jd.read_text(encoding="utf-8")
        for expected_line in (
            "Storage=persistent",
            "SystemMaxUse=2G",
            "SystemKeepFree=4G",
            "RuntimeMaxUse=64M",
            "SyncIntervalSec=5s",
        ):
            self.assertIn(expected_line, jd_text)

    def test_stages_strict_gpu_init_and_unit(self):
        """Issue #98: strict gpu-init + unit staged, deck Requires it."""
        res = self._run_sync()
        self.assertEqual(res.returncode, 0, res.stderr)

        staged_init = self.root / "usr/local/sbin/kingkong11-gpu-init"
        unit = self.root / "etc/systemd/system/kingkong11-gpu-init.service"
        want = self.root / "etc/systemd/system/multi-user.target.wants/kingkong11-gpu-init.service"
        deck_dropin = self.root / "etc/systemd/system/deck.service.d/10-kingkong11.conf"

        self.assertTrue(staged_init.is_file())
        self.assertEqual(stat.S_IMODE(os.lstat(staged_init).st_mode), 0o755)
        # Template and staged copy must be byte-identical (live == repo).
        self.assertEqual(_sha256(staged_init), _sha256(GPU_INIT_SCRIPT))

        self.assertTrue(unit.is_file())
        self.assertEqual(stat.S_IMODE(os.lstat(unit).st_mode), 0o644)
        unit_text = unit.read_text(encoding="utf-8")
        self.assertIn("ExecStart=/usr/local/sbin/kingkong11-gpu-init", unit_text)
        self.assertIn("Before=deck.service", unit_text)

        self.assertTrue(want.is_symlink())
        self.assertEqual(os.readlink(want), "../kingkong11-gpu-init.service")

        deck_text = deck_dropin.read_text(encoding="utf-8")
        # The GPU bring-up must be a hard requirement, not a soft want.
        self.assertIn("Requires=kingkong11-gpu-init.service", deck_text)
        self.assertNotIn("Wants=", deck_text.split("[Service]")[0].replace(
            "Wants=dbus.service systemd-logind.service seatd.service", ""
        ))

        # The staged script must fail loudly instead of reporting success.
        body = staged_init.read_text(encoding="utf-8")
        self.assertIn("die()", body)
        self.assertNotIn("pixman", body.lower())

    def test_invalid_argument_exits_nonzero_without_writing(self):
        res = self._run_sync("--unknown-flag")
        self.assertEqual(res.returncode, 1)
        self.assertIn("Usage:", res.stderr)
        self.assertEqual(_snapshot_tree(self.root), [])

    def test_hostname_default_and_override(self):
        """Issue #121: KK11_HOSTNAME defaults to mb017 and honors override."""
        env_default = {k: v for k, v in os.environ.items() if k != "KK11_HOSTNAME"}
        res_def = self._run_sync(env=env_default)
        self.assertEqual(res_def.returncode, 0, res_def.stderr)
        self.assertEqual(
            (self.root / "etc/hostname").read_text(encoding="utf-8"),
            "mb017\n",
        )
        hosts_def = (self.root / "etc/hosts").read_text(encoding="utf-8")
        self.assertIn("127.0.1.1\tmb017\n", hosts_def)
        self.assertNotIn("kingkong-11", hosts_def)

        env_override = dict(env_default)
        env_override["KK11_HOSTNAME"] = "test-host-42"
        res_ovr = self._run_sync(env=env_override)
        self.assertEqual(res_ovr.returncode, 0, res_ovr.stderr)
        self.assertEqual(
            (self.root / "etc/hostname").read_text(encoding="utf-8"),
            "test-host-42\n",
        )
        hosts_ovr = (self.root / "etc/hosts").read_text(encoding="utf-8")
        self.assertIn("127.0.1.1\ttest-host-42\n", hosts_ovr)
        self.assertNotIn("mb017", hosts_ovr)
        self.assertNotIn("kingkong-11", hosts_ovr)


class TestHostnameConfig(unittest.TestCase):
    """Issue #121: single KK11_HOSTNAME variable across build + rootfs-sync."""

    def setUp(self):
        self.tmpdir = tempfile.TemporaryDirectory(prefix="kk11-hostname-test-")
        self.addCleanup(self.tmpdir.cleanup)
        self.root = Path(self.tmpdir.name).resolve()

    def _run_prepare_initramfs(self, hostname_override=None):
        text = BUILD_SCRIPT.read_text(encoding="utf-8")
        var_m = re.search(r'^KK11_HOSTNAME="[^"]+"$', text, re.M)
        fn_m = re.search(
            r'^prepare_initramfs\(\) \{.*?\n\t\)\n\}',
            text,
            re.M | re.S,
        )
        self.assertIsNotNone(var_m, "KK11_HOSTNAME assignment missing in build-kingkong11.sh")
        self.assertIsNotNone(fn_m, "prepare_initramfs() missing in build-kingkong11.sh")

        fake_bb = self.root / "busybox"
        fake_bb.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
        os.chmod(fake_bb, 0o755)
        fake_bin = self.root / "bin"
        fake_bin.mkdir(exist_ok=True)
        fake_lz4 = fake_bin / "lz4"
        fake_lz4.write_text(
            "#!/bin/sh\n"
            "out=''\n"
            "for a in \"$@\"; do out=\"$a\"; done\n"
            "cat > \"$out\"\n",
            encoding="utf-8",
        )
        os.chmod(fake_lz4, 0o755)

        tmp_work = self.root / "work"
        if tmp_work.exists():
            shutil.rmtree(tmp_work)
        tmp_work.mkdir()
        harness = self.root / "harness.sh"
        harness.write_text(
            "#!/usr/bin/env bash\n"
            "set -euo pipefail\n"
            f'REPO_ROOT="{REPO_ROOT}"\n'
            f'TMP_DIR="{tmp_work}"\n'
            'INITRAMFS=""\n'
            'WITH_DROPBEAR=0\n'
            'SSH_AUTHORIZED_KEYS=""\n'
            'SOURCE_DATE_EPOCH=0\n'
            f'resolve_busybox_aarch64() {{ printf "%s\\n" "{fake_bb}"; }}\n'
            + var_m.group(0)
            + "\n"
            + fn_m.group(0)
            + f'\nprepare_initramfs "{self.root}/out.cpio.lz4"\n',
            encoding="utf-8",
        )
        os.chmod(harness, 0o755)

        env = {k: v for k, v in os.environ.items() if k != "KK11_HOSTNAME"}
        env["PATH"] = f"{fake_bin}:{env.get('PATH', '/usr/bin:/bin')}"
        if hostname_override is not None:
            env["KK11_HOSTNAME"] = hostname_override
        res = subprocess.run(
            ["bash", str(harness)],
            stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            timeout=15,
            env=env,
        )
        return res, tmp_work / "initramfs_root"

    def test_build_script_hostname_default_override_and_validation(self):
        res_def, stage = self._run_prepare_initramfs(hostname_override=None)
        self.assertEqual(res_def.returncode, 0, res_def.stderr)
        self.assertEqual((stage / "etc/hostname").read_text(encoding="utf-8"), "mb017\n")
        init_def = (stage / "init.omnipha").read_text(encoding="utf-8")
        self.assertIn('hostname "mb017" 2>/dev/null || true\n', init_def)
        # Ensure later quoted heredoc body was not prematurely expanded.
        self.assertIn('echo "$1" > /dev/kmsg 2>/dev/null || true', init_def)

        res_ovr, stage_ovr = self._run_prepare_initramfs(hostname_override="test-host-42")
        self.assertEqual(res_ovr.returncode, 0, res_ovr.stderr)
        self.assertEqual((stage_ovr / "etc/hostname").read_text(encoding="utf-8"), "test-host-42\n")
        init_ovr = (stage_ovr / "init.omnipha").read_text(encoding="utf-8")
        self.assertIn('hostname "test-host-42" 2>/dev/null || true\n', init_ovr)
        self.assertNotIn('hostname "mb017"', init_ovr)

        res_bad, _ = self._run_prepare_initramfs(hostname_override="bad$(id)")
        self.assertNotEqual(res_bad.returncode, 0)
        self.assertIn("invalid KK11_HOSTNAME", res_bad.stderr)

    def test_no_hardcoded_kingkong_11_hostname_writes(self):
        """Grep-style check: no hard-coded kingkong-11 hostname writes; project names kept."""
        build_text = BUILD_SCRIPT.read_text(encoding="utf-8")
        sync_text = SYNC_SCRIPT.read_text(encoding="utf-8")

        self.assertEqual(
            len(re.findall(r'^KK11_HOSTNAME="\$\{KK11_HOSTNAME:-mb017\}"$', build_text, re.M)),
            1,
        )
        self.assertEqual(
            len(re.findall(r'^KK11_HOSTNAME="\$\{KK11_HOSTNAME:-mb017\}"$', sync_text, re.M)),
            1,
        )

        bad_patterns = (
            re.compile(r"(?i)(etc/hostname|etc/hosts|127\.0\.1\.1|\bhostname\s+).*kingkong-11"),
            re.compile(r"(?i)kingkong-11.*(etc/hostname|etc/hosts)"),
        )
        for label, text in (("build-kingkong11.sh", build_text), ("kingkong-11-rootfs-sync", sync_text)):
            for lineno, line in enumerate(text.splitlines(), start=1):
                for pat in bad_patterns:
                    self.assertIsNone(
                        pat.search(line),
                        f"{label}:{lineno}: hard-coded kingkong-11 hostname write: {line}",
                    )

        # Project names must remain unchanged.
        self.assertIn('DTB_REL="mediatek/mt6855-cubot-kingkong-11.dtb"', build_text)
        self.assertIn('DTB_BASENAME="mt6855-cubot-kingkong-11.dtb"', build_text)
        self.assertIn("kingkong-11-early-setup.service", sync_text)
        self.assertIn("kingkong-11-watchdog.service", sync_text)


if __name__ == "__main__":
    unittest.main()
