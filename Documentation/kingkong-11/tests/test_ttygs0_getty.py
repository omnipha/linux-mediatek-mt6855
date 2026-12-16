#!/usr/bin/python3
# SPDX-License-Identifier: BSD-3-Clause
"""Isolated regression tests for Documentation/kingkong-11/kingkong-11-ttygs0-getty.

All sysfs paths, device nodes, pollers, exec calls, and signal-delivery
subprocesses are mocked or isolated inside temporary directories. Passing these
tests does not replace physical host-attached USB CDC-ECM / ttyGS0 verification.
"""

import importlib.machinery
import importlib.util
import io
import os
import select
import signal
import stat
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.dont_write_bytecode = True

DOC_DIR = Path(__file__).resolve().parent.parent
SCRIPT_PATH = DOC_DIR / "kingkong-11-ttygs0-getty"


def load_ttygs0_module():
    """Load kingkong-11-ttygs0-getty without writing bytecode."""
    loader = importlib.machinery.SourceFileLoader(
        "kingkong_11_ttygs0_getty", str(SCRIPT_PATH)
    )
    spec = importlib.util.spec_from_loader(loader.name, loader)
    module = importlib.util.module_from_spec(spec)
    loader.exec_module(module)
    return module


class _FakePoll:
    """Deterministic select.poll replacement for wait-loop unit tests."""

    def __init__(self, poll_side_effects):
        self._effects = list(poll_side_effects)
        self.registered = {}
        self.unregistered = []
        self.poll_timeouts = []

    def register(self, fd, eventmask=0):
        self.registered[fd] = eventmask

    def unregister(self, fd):
        if fd not in self.registered:
            raise KeyError(fd)
        self.unregistered.append(fd)
        del self.registered[fd]

    def poll(self, timeout=None):
        self.poll_timeouts.append(timeout)
        if not self._effects:
            raise AssertionError("poller.poll called more times than expected")
        nxt = self._effects.pop(0)
        if isinstance(nxt, BaseException):
            raise nxt
        if callable(nxt):
            return nxt()
        return nxt


class TestTtygs0Getty(unittest.TestCase):
    """Unit and isolated subprocess tests for kingkong-11-ttygs0-getty."""

    def setUp(self):
        self.mod = load_ttygs0_module()
        self.tmpdir = tempfile.TemporaryDirectory(prefix="kk11-ttygs0-test-")
        self.addCleanup(self.tmpdir.cleanup)

        # Guardrail: never touch live /sys/class/udc, /dev/ttyGS0, or /usr/sbin/agetty.
        self.udc_root = Path(self.tmpdir.name) / "udc"
        self.udc_root.mkdir()
        self.isolated_udc_glob = str(self.udc_root / "*" / "state")
        self.isolated_tty_dev = str(Path(self.tmpdir.name) / "ttyGS0")
        self.isolated_agetty = "/nonexistent/test-agetty"

        self._patch_udc = mock.patch.object(
            self.mod, "UDC_GLOB", self.isolated_udc_glob
        )
        self._patch_tty = mock.patch.object(
            self.mod, "TTY_DEV", self.isolated_tty_dev
        )
        self._patch_udc.start()
        self._patch_tty.start()
        self.addCleanup(self._patch_udc.stop)
        self.addCleanup(self._patch_tty.stop)

    def _write_udc_state(self, name, content):
        state_path = self.udc_root / name / "state"
        state_path.parent.mkdir(parents=True, exist_ok=True)
        if isinstance(content, bytes):
            state_path.write_bytes(content)
        else:
            state_path.write_text(content, encoding="utf-8")
        return str(state_path)

    def test_udc_configured_positive_and_negative_states(self):
        self.assertFalse(self.mod.udc_configured())

        for state in (
            "not attached\n",
            "powered\n",
            "default\n",
            "addressed\n",
            "suspended\n",
            "attached\n",
            "",
            "   \n",
            "configured_extra\n",
        ):
            self._write_udc_state("musb-0", state)
            self.assertFalse(
                self.mod.udc_configured(),
                f"unexpected True for UDC state {state!r}",
            )

        self._write_udc_state("musb-0", "configured\n")
        self.assertTrue(self.mod.udc_configured())

        # Multiple UDCs: one unattached, one configured -> True.
        self._write_udc_state("musb-0", "not attached\n")
        self._write_udc_state("musb-1", "  configured \n")
        self.assertTrue(self.mod.udc_configured())

        # All UDCs unattached/powered -> False.
        self._write_udc_state("musb-1", "powered\n")
        self.assertFalse(self.mod.udc_configured())

        # Non-UTF8 bytes are decoded with errors='ignore' without raising.
        self._write_udc_state("musb-0", b"\xff\xfenot attached\n")
        self.assertFalse(self.mod.udc_configured())
        self._write_udc_state("musb-0", b"\xff\xfeconfigured\n")
        self.assertTrue(self.mod.udc_configured())

    def test_udc_configured_absent_and_unreadable_states(self):
        p_unreadable = self._write_udc_state("udc-a", "not attached\n")
        p_good = self._write_udc_state("udc-b", "configured\n")

        real_open = open

        def fake_open(path, *args, **kwargs):
            if path == p_unreadable:
                raise PermissionError("simulated unreadable state")
            return real_open(path, *args, **kwargs)

        with mock.patch("builtins.open", side_effect=fake_open):
            self.assertTrue(self.mod.udc_configured())

        # If the only UDC state is unreadable, udc_configured() returns False cleanly.
        Path(p_good).unlink()
        with mock.patch("builtins.open", side_effect=fake_open):
            self.assertFalse(self.mod.udc_configured())

    def test_tty_ready_checks_chr_device_and_handles_errors(self):
        # Missing isolated path -> False.
        self.assertFalse(self.mod.tty_ready())

        # Regular file in isolated tmpdir -> False.
        Path(self.isolated_tty_dev).write_text("not a char dev", encoding="utf-8")
        self.assertFalse(self.mod.tty_ready())

        # Character device st_mode -> True.
        chr_stat = os.stat_result((stat.S_IFCHR | 0o660, 0, 0, 1, 0, 0, 0, 0, 0, 0))
        with mock.patch.object(self.mod.os, "stat", return_value=chr_stat):
            self.assertTrue(self.mod.tty_ready())

        # Non-char modes and OSError -> False.
        for mode in (stat.S_IFDIR | 0o755, stat.S_IFIFO | 0o600, stat.S_IFLNK | 0o777):
            st = os.stat_result((mode, 0, 0, 1, 0, 0, 0, 0, 0, 0))
            with mock.patch.object(self.mod.os, "stat", return_value=st):
                self.assertFalse(self.mod.tty_ready())

        for exc in (FileNotFoundError("missing"), PermissionError("denied"), OSError("io")):
            with mock.patch.object(self.mod.os, "stat", side_effect=exc):
                self.assertFalse(self.mod.tty_ready())

    def test_open_close_and_unregister_watches_cleanup_and_fd_leak_guard(self):
        paths = [
            "/isolated/udc/a/state",
            "/isolated/udc/b/state",
            "/isolated/udc/c/state",
        ]
        # a: open fails; b: open succeeds (fd 101) but read fails (must close 101);
        # c: open + lseek + read succeed (fd 102).
        open_map = {
            paths[0]: PermissionError("EACCES"),
            paths[1]: 101,
            paths[2]: 102,
        }
        closed = []

        def fake_open(path, flags):
            val = open_map[path]
            if isinstance(val, BaseException):
                raise val
            return val

        def fake_read(fd, n):
            if fd == 101:
                raise OSError("ENODEV during initial read")
            return b"not attached\n"

        with (
            mock.patch.object(self.mod.glob, "glob", return_value=list(reversed(paths))),
            mock.patch.object(self.mod.os, "open", side_effect=fake_open),
            mock.patch.object(self.mod.os, "lseek") as mock_lseek,
            mock.patch.object(self.mod.os, "read", side_effect=fake_read),
            mock.patch.object(self.mod.os, "close", side_effect=lambda fd: closed.append(fd)),
        ):
            watches = self.mod.open_udc_watches()

        self.assertEqual(watches, {paths[2]: 102})
        self.assertEqual(closed, [101])
        mock_lseek.assert_any_call(101, 0, os.SEEK_SET)
        mock_lseek.assert_any_call(102, 0, os.SEEK_SET)

        # unregister_watches tolerates KeyError and OSError.
        poller = mock.MagicMock()
        poller.unregister.side_effect = [KeyError("gone"), OSError("bad fd")]
        self.mod.unregister_watches(poller, {"x": 11, "y": 12})
        self.assertEqual(
            poller.unregister.call_args_list,
            [mock.call(11), mock.call(12)],
        )

        # close_watches ignores OSError on close and clears dict.
        with mock.patch.object(
            self.mod.os, "close", side_effect=[OSError("ebadf"), None]
        ) as mock_close:
            w = {"x": 11, "y": 12}
            self.mod.close_watches(w)
        self.assertEqual(w, {})
        self.assertEqual(mock_close.call_args_list, [mock.call(11), mock.call(12)])

    def test_wait_for_udc_gating_dynamic_paths_and_cleanup(self):
        # Cycle 1: udc=False (tty_ready short-circuited) -> gated, no UDC paths yet.
        # Cycle 2: udc=True, tty=False -> gated, UDC path appears -> watch opened & registered.
        # Cycle 3: udc=False -> path unchanged, poll timeout.
        # Cycle 4: udc=False -> path rotates, poll event read raises OSError -> watches closed.
        # Cycle 5: udc=True, tty=True -> returns True.
        udc_states = iter([False, True, False, False, True])
        tty_states = iter([False, True])
        glob_seq = iter(
            [
                [],  # cycle 1 current_paths: no UDC path
                ["/isolated/udc/musb0/state"],  # cycle 2 current_paths
                ["/isolated/udc/musb0/state"],  # cycle 2 open_udc_watches
                ["/isolated/udc/musb0/state"],  # cycle 3 current_paths
                ["/isolated/udc/musb1/state"],  # cycle 4 current_paths
                ["/isolated/udc/musb1/state"],  # cycle 4 open_udc_watches
            ]
        )

        opened_fds = []
        closed_fds = []
        next_fd = {"v": 200}

        def fake_open(path, flags):
            next_fd["v"] += 1
            fd = next_fd["v"]
            opened_fds.append((path, fd))
            return fd

        read_calls = []

        def fake_read(fd, n):
            read_calls.append(fd)
            # Fail during cycle-4 event drain (after initial read on fd 202).
            if fd == 202 and read_calls.count(202) >= 2:
                raise OSError("sysfs node removed")
            return b"not attached\n"

        fake_poller = _FakePoll(
            [
                [],  # cycle 1 poll timeout
                [(201, select.POLLPRI)],  # cycle 2 poll wakeup
                [],  # cycle 3 poll timeout
                [(202, select.POLLPRI)],  # cycle 4 poll wakeup -> read OSError
            ]
        )

        with (
            mock.patch.object(
                self.mod, "udc_configured", side_effect=lambda: next(udc_states)
            ),
            mock.patch.object(
                self.mod, "tty_ready", side_effect=lambda: next(tty_states)
            ),
            mock.patch.object(
                self.mod.glob, "glob", side_effect=lambda _pat: next(glob_seq)
            ),
            mock.patch.object(self.mod.select, "poll", return_value=fake_poller),
            mock.patch.object(self.mod.os, "open", side_effect=fake_open),
            mock.patch.object(self.mod.os, "lseek") as mock_lseek,
            mock.patch.object(self.mod.os, "read", side_effect=fake_read),
            mock.patch.object(
                self.mod.os, "close", side_effect=lambda fd: closed_fds.append(fd)
            ),
        ):
            self.assertTrue(self.mod.wait_for_udc())

        self.assertEqual(
            opened_fds,
            [
                ("/isolated/udc/musb0/state", 201),
                ("/isolated/udc/musb1/state", 202),
            ],
        )
        self.assertEqual(closed_fds, [201, 202])
        self.assertEqual(fake_poller.unregistered, [201, 202])
        self.assertEqual(fake_poller.poll_timeouts, [self.mod.POLL_INTERVAL_MS] * 4)
        self.assertGreaterEqual(mock_lseek.call_count, 3)

    def test_wait_for_udc_stop_signal_closes_watches_and_main_returns_zero(self):
        fake_poller = _FakePoll([self.mod._StopSignal()])
        closed_fds = []

        with (
            mock.patch.object(self.mod, "udc_configured", return_value=False),
            mock.patch.object(
                self.mod.glob, "glob", return_value=["/isolated/udc/musb0/state"]
            ),
            mock.patch.object(self.mod.select, "poll", return_value=fake_poller),
            mock.patch.object(self.mod.os, "open", return_value=301),
            mock.patch.object(self.mod.os, "lseek"),
            mock.patch.object(self.mod.os, "read", return_value=b"not attached\n"),
            mock.patch.object(
                self.mod.os, "close", side_effect=lambda fd: closed_fds.append(fd)
            ),
            mock.patch.object(self.mod.signal, "signal") as mock_sig,
            mock.patch.object(self.mod.os, "execv") as mock_execv,
        ):
            rc = self.mod.main()

        self.assertEqual(rc, 0)
        self.assertEqual(closed_fds, [301])
        mock_execv.assert_not_called()
        installed = {call.args[0] for call in mock_sig.call_args_list}
        self.assertEqual(installed, {signal.SIGTERM, signal.SIGINT, signal.SIGHUP})

    def test_disposable_child_exits_zero_while_waiting_on_stop_signals(self):
        self._write_udc_state("musb-test", "not attached\n")
        child_code = """
import importlib.machinery, importlib.util, select, sys
sys.dont_write_bytecode = True
script_path, udc_glob, tty_dev, agetty_bin = sys.argv[1:5]
loader = importlib.machinery.SourceFileLoader("kk11_child", script_path)
spec = importlib.util.spec_from_loader(loader.name, loader)
mod = importlib.util.module_from_spec(spec)
loader.exec_module(mod)
mod.UDC_GLOB = udc_glob
mod.TTY_DEV = tty_dev
mod.AGETTY_BIN = agetty_bin
real_poll = select.poll
class ReadyPoll:
    def __init__(self):
        self._inner = real_poll()
        self._announced = False
    def register(self, fd, eventmask=select.POLLIN):
        return self._inner.register(fd, eventmask)
    def unregister(self, fd):
        return self._inner.unregister(fd)
    def poll(self, timeout=None):
        if not self._announced:
            self._announced = True
            sys.stdout.write("READY\\n")
            sys.stdout.flush()
        return self._inner.poll(timeout)
mod.select.poll = ReadyPoll
sys.exit(mod.main())
"""
        for sig in (signal.SIGTERM, signal.SIGINT, signal.SIGHUP):
            with self.subTest(signal=sig.name):
                proc = subprocess.Popen(
                    [
                        sys.executable,
                        "-B",
                        "-c",
                        child_code,
                        str(SCRIPT_PATH),
                        self.isolated_udc_glob,
                        self.isolated_tty_dev,
                        self.isolated_agetty,
                    ],
                    stdin=subprocess.DEVNULL,
                    stdout=subprocess.PIPE,
                    stderr=subprocess.PIPE,
                    text=True,
                )
                try:
                    ready, _, _ = select.select([proc.stdout], [], [], 5.0)
                    self.assertTrue(ready, f"child did not enter wait loop for {sig.name}")
                    line = proc.stdout.readline()
                    self.assertEqual(line, "READY\n")
                    self.assertIsNone(proc.poll(), "child exited prematurely while UDC unattached")

                    proc.send_signal(sig)
                    rc = proc.wait(timeout=5.0)
                    rest_out = proc.stdout.read()
                    err = proc.stderr.read()
                    self.assertEqual(rc, 0)
                    self.assertEqual(rest_out, "")
                    self.assertEqual(err, "")
                finally:
                    if proc.poll() is None:
                        proc.kill()
                        proc.wait(timeout=5.0)
                    if proc.stdout:
                        proc.stdout.close()
                    if proc.stderr:
                        proc.stderr.close()

    def test_main_agetty_execv_args_and_term_fallback(self):
        cases = [
            (None, "vt220"),
            ("", "vt220"),
            ("dumb", "vt220"),
            ("xterm-256color", "xterm-256color"),
            ("vt100", "vt100"),
        ]
        for term_in, expected_term in cases:
            with self.subTest(term=term_in):
                env = {k: v for k, v in os.environ.items() if k != "TERM"}
                if term_in is not None:
                    env["TERM"] = term_in

                with (
                    mock.patch.dict(os.environ, env, clear=True),
                    mock.patch.object(self.mod.signal, "signal"),
                    mock.patch.object(self.mod, "wait_for_udc", return_value=True),
                    mock.patch.object(self.mod.os, "execv") as mock_execv,
                ):
                    self.mod.main()

                mock_execv.assert_called_once_with(
                    "/usr/sbin/agetty",
                    [
                        "/usr/sbin/agetty",
                        "--noreset",
                        "--noclear",
                        "--keep-baud",
                        "115200,57600,38400,9600",
                        "ttyGS0",
                        expected_term,
                    ],
                )

    def test_main_execv_oserror_logs_and_returns_one(self):
        stderr_buf = io.StringIO()
        with (
            mock.patch.dict(os.environ, {"TERM": "vt220"}, clear=True),
            mock.patch.object(self.mod.signal, "signal"),
            mock.patch.object(self.mod, "wait_for_udc", return_value=True),
            mock.patch.object(
                self.mod.os,
                "execv",
                side_effect=FileNotFoundError(2, "No such file or directory"),
            ),
            mock.patch.object(self.mod.time, "sleep") as mock_sleep,
            mock.patch.object(self.mod.sys, "stderr", stderr_buf),
        ):
            rc = self.mod.main()

        self.assertEqual(rc, 1)
        mock_sleep.assert_called_once_with(2)
        self.assertIn("kingkong-11-ttygs0-getty: exec /usr/sbin/agetty failed:", stderr_buf.getvalue())


if __name__ == "__main__":
    unittest.main()
