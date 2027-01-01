#!/usr/bin/python3
# SPDX-License-Identifier: BSD-3-Clause
"""Isolated temporary-root tests for chrony-first time sync in kingkong-11-rootfs-sync (#120).

Every run passes an explicit non-empty --root inside tempfile.TemporaryDirectory()
and --src pointing at Documentation/kingkong-11/. No root, no network, never touches /.
"""

import hashlib
import os
import stat
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.dont_write_bytecode = True

DOC_DIR = Path(__file__).resolve().parent.parent
SYNC_SCRIPT = DOC_DIR / "kingkong-11-rootfs-sync"

CHRONY_UNIT = Path("usr/lib/systemd/system/chrony.service")
CHRONYD_UNIT = Path("usr/lib/systemd/system/chronyd.service")
TIMESYNCD_UNIT = Path("usr/lib/systemd/system/systemd-timesyncd.service")

CHRONY_WANT = Path("etc/systemd/system/multi-user.target.wants/chrony.service")
CHRONYD_WANT = Path("etc/systemd/system/multi-user.target.wants/chronyd.service")
TIMESYNCD_WANT = Path("etc/systemd/system/sysinit.target.wants/systemd-timesyncd.service")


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


class TestRootfsSyncChrony(unittest.TestCase):
    """Issue #120: chrony-first selection, timesyncd fallback, dangling symlink cleanup."""

    def setUp(self):
        self.tmpdir = tempfile.TemporaryDirectory(prefix="kk11-rootfs-sync-chrony-")
        self.addCleanup(self.tmpdir.cleanup)
        self.root = Path(self.tmpdir.name).resolve()
        self.assertTrue(str(self.root))
        self.assertNotEqual(str(self.root), "/")
        self.assertTrue(self.root.is_dir())

    def _add_unit(self, rel_path):
        unit = self.root / rel_path
        unit.parent.mkdir(parents=True, exist_ok=True)
        unit.write_text("[Unit]\nDescription=stub\n", encoding="utf-8")

    def _run_twice(self):
        res1 = self._run_sync()
        self.assertEqual(res1.returncode, 0, res1.stderr)
        snap1 = _snapshot_tree(self.root)
        res2 = self._run_sync()
        self.assertEqual(res2.returncode, 0, res2.stderr)
        snap2 = _snapshot_tree(self.root)
        self.assertEqual(snap1, snap2)

    def _run_sync(self):
        return subprocess.run(
            [
                "sh",
                str(SYNC_SCRIPT),
                "--root",
                str(self.root),
                "--src",
                str(DOC_DIR),
            ],
            stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            timeout=15,
        )

    def test_chrony_and_timesyncd_present_enables_chrony_only(self):
        self._add_unit(CHRONY_UNIT)
        self._add_unit(TIMESYNCD_UNIT)

        self._run_twice()

        chrony_want = self.root / CHRONY_WANT
        chronyd_want = self.root / CHRONYD_WANT
        timesyncd_want = self.root / TIMESYNCD_WANT
        self.assertTrue(chrony_want.is_symlink())
        self.assertEqual(os.readlink(chrony_want), "/usr/lib/systemd/system/chrony.service")
        self.assertFalse(os.path.lexists(chronyd_want))
        self.assertFalse(os.path.lexists(timesyncd_want))

    def test_chrony_absent_timesyncd_present_enables_timesyncd(self):
        self._add_unit(TIMESYNCD_UNIT)

        self._run_twice()

        chrony_want = self.root / CHRONY_WANT
        chronyd_want = self.root / CHRONYD_WANT
        timesyncd_want = self.root / TIMESYNCD_WANT
        self.assertFalse(os.path.lexists(chrony_want))
        self.assertFalse(os.path.lexists(chronyd_want))
        self.assertTrue(timesyncd_want.is_symlink())
        self.assertEqual(
            os.readlink(timesyncd_want),
            "/usr/lib/systemd/system/systemd-timesyncd.service",
        )

    def test_chrony_present_removes_dangling_timesyncd_symlink(self):
        self._add_unit(CHRONY_UNIT)
        timesyncd_want = self.root / TIMESYNCD_WANT
        timesyncd_want.parent.mkdir(parents=True, exist_ok=True)
        os.symlink("/usr/lib/systemd/system/systemd-timesyncd.service", timesyncd_want)

        self._run_twice()

        chrony_want = self.root / CHRONY_WANT
        self.assertTrue(chrony_want.is_symlink())
        self.assertEqual(os.readlink(chrony_want), "/usr/lib/systemd/system/chrony.service")
        self.assertFalse(os.path.lexists(timesyncd_want))

    def test_chronyd_unit_name_enables_chronyd_only(self):
        self._add_unit(CHRONYD_UNIT)
        self._add_unit(TIMESYNCD_UNIT)

        self._run_twice()

        chrony_want = self.root / CHRONY_WANT
        chronyd_want = self.root / CHRONYD_WANT
        timesyncd_want = self.root / TIMESYNCD_WANT
        self.assertFalse(os.path.lexists(chrony_want))
        self.assertTrue(chronyd_want.is_symlink())
        self.assertEqual(os.readlink(chronyd_want), "/usr/lib/systemd/system/chronyd.service")
        self.assertFalse(os.path.lexists(timesyncd_want))

    def test_dangling_timesyncd_symlink_removed_when_both_absent(self):
        timesyncd_want = self.root / TIMESYNCD_WANT
        timesyncd_want.parent.mkdir(parents=True, exist_ok=True)
        os.symlink("/usr/lib/systemd/system/systemd-timesyncd.service", timesyncd_want)

        self._run_twice()

        self.assertFalse(os.path.lexists(self.root / CHRONY_WANT))
        self.assertFalse(os.path.lexists(self.root / CHRONYD_WANT))
        self.assertFalse(os.path.lexists(timesyncd_want))


if __name__ == "__main__":
    unittest.main()
