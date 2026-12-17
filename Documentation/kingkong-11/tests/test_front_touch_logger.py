#!/usr/bin/python3
# SPDX-License-Identifier: BSD-3-Clause
"""Parser and accounting unit tests for front_touch_logger.py.

IMPORTANT: Every test here feeds local synthetic struct input_event byte streams
or mocked evdev descriptors. Passing these parser tests validates byte decoding,
MT-B slot tracking, corner/MT coverage accounting, dead-window classification,
and read-only device selection logic ONLY — it does NOT constitute physical
front-touch evidence for #76.
"""

import io
import json
import os
import stat
import struct
import sys
import unittest
from contextlib import redirect_stdout
from pathlib import Path
from unittest import mock

sys.dont_write_bytecode = True

TESTS_DIR = Path(__file__).resolve().parent
if str(TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(TESTS_DIR))

import front_touch_logger as ftl  # noqa: E402

EVIOCGRAB = 0x40044590


def pack_event(ts_s, ev_type, ev_code, value):
    """Pack one 64-bit Linux struct input_event (24 bytes)."""
    sec = int(ts_s)
    usec = int(round((ts_s - sec) * 1_000_000))
    if usec >= 1_000_000:
        sec += 1
        usec -= 1_000_000
    return struct.pack(ftl.INPUT_EVENT_FMT, sec, usec, ev_type, ev_code, value)


def emit_frame(buf, ts_s, slot_ops, *, btn_touch=None):
    """Append MT-B slot updates and SYN_REPORT to bytearray buf."""
    for slot, tracking_id, x, y in slot_ops:
        buf.extend(pack_event(ts_s, ftl.EV_ABS, ftl.ABS_MT_SLOT, slot))
        if tracking_id is not None:
            buf.extend(pack_event(ts_s, ftl.EV_ABS, ftl.ABS_MT_TRACKING_ID, tracking_id))
        if x is not None:
            buf.extend(pack_event(ts_s, ftl.EV_ABS, ftl.ABS_MT_POSITION_X, x))
        if y is not None:
            buf.extend(pack_event(ts_s, ftl.EV_ABS, ftl.ABS_MT_POSITION_Y, y))
    if btn_touch is not None:
        buf.extend(pack_event(ts_s, ftl.EV_KEY, ftl.BTN_TOUCH, btn_touch))
    buf.extend(pack_event(ts_s, ftl.EV_SYN, ftl.SYN_REPORT, 0))


def build_valid_touch_stream(
    *,
    num_move_frames=550,
    include_all_corners=True,
    include_two_finger=True,
    idle_gap_s=None,
    mid_contact_gap_s=None,
    leave_slot_open=False,
):
    """Build a synthetic MT-B byte stream exercising touch gestures."""
    buf = bytearray()
    t = 1000.0

    corners = [
        (30, 40),
        (1050, 45),
        (35, 2360),
    ]
    if include_all_corners:
        corners.append((1045, 2350))

    # 1-finger sweep across corners with enough frames to clear 2,000 input_event structs.
    emit_frame(buf, t, [(0, 1, corners[0][0], corners[0][1])], btn_touch=1)
    for i in range(1, num_move_frames + 1):
        t += 0.015
        if mid_contact_gap_s is not None and i == num_move_frames // 2:
            t += mid_contact_gap_s - 0.015
        cx, cy = corners[i % len(corners)]
        jitter = (i % 7) - 3
        x = max(0, min(1079, cx + jitter))
        y = max(0, min(2399, cy + jitter))
        emit_frame(buf, t, [(0, None, x, y)])

    if not leave_slot_open:
        t += 0.015
        emit_frame(buf, t, [(0, -1, None, None)], btn_touch=0)
        if idle_gap_s is not None:
            t += idle_gap_s
        else:
            t += 0.05

    if include_two_finger and not leave_slot_open:
        emit_frame(
            buf,
            t,
            [(0, 2, 300, 900), (1, 3, 700, 1300)],
            btn_touch=1,
        )
        for j in range(1, 10):
            t += 0.015
            emit_frame(
                buf,
                t,
                [(0, None, 300 + j * 4, 900 + j * 3), (1, None, 700 - j * 4, 1300 - j * 3)],
            )
        t += 0.015
        emit_frame(buf, t, [(0, -1, None, None), (1, -1, None, None)], btn_touch=0)

    return bytes(buf), t


class TestFrontTouchParser(unittest.TestCase):
    """Synthetic byte-stream parser and accounting tests (not physical proof)."""

    def test_valid_synthetic_stream_counts_coverage_and_never_claims_physical(self):
        raw, end_ts = build_valid_touch_stream(num_move_frames=550, idle_gap_s=4.5)
        summary = ftl.parse_event_stream(raw, stream_end_ts=end_ts + 12.0)

        self.assertEqual(summary["source"], "synthetic_stream")
        self.assertFalse(summary["physical_touch_proof"])
        self.assertTrue(summary["passed"], summary["failure_reasons"])
        self.assertGreaterEqual(summary["counts"]["input_events"], 2000)
        self.assertGreater(
            summary["counts"]["input_events"],
            summary["counts"]["syn_report_frames"],
        )
        self.assertEqual(summary["counts"]["unparsed_trailing_bytes"], 0)
        self.assertEqual(summary["slots"]["slots_seen"], [0, 1])
        self.assertEqual(summary["slots"]["max_simultaneous_slots"], 2)
        self.assertEqual(summary["slots"]["active_slots_at_end"], 0)
        self.assertEqual(summary["slots"]["one_finger_frames"], 551)
        self.assertEqual(summary["slots"]["two_finger_frames"], 10)
        self.assertTrue(summary["coverage"]["all_corners_covered"])
        self.assertEqual(summary["coverage"]["corners_missing"], [])
        self.assertEqual(summary["counts"]["syn_dropped"], 0)
        self.assertFalse(summary["timing"]["dead_window_detected"])
        self.assertFalse(summary["timing"]["syn_dropped_detected"])
        self.assertAlmostEqual(summary["timing"]["longest_idle_gap_s"], 4.5, places=3)
        self.assertAlmostEqual(
            summary["timing"]["longest_quiet_gap_after_first_event_s"], 4.5, places=3
        )
        self.assertLess(summary["timing"]["longest_mid_contact_gap_s"], 0.05)
        self.assertAlmostEqual(summary["timing"]["tail_idle_after_release_s"], 12.0, places=3)

        human = ftl.format_human_summary(summary)
        self.assertIn("PASS", human)
        self.assertIn("source=synthetic_stream", human)
        self.assertIn("dead_window=False", human)

    def test_chunked_reads_match_whole_stream_and_track_trailing_bytes(self):
        raw, end_ts = build_valid_touch_stream(num_move_frames=360)
        whole = ftl.parse_event_stream(raw, stream_end_ts=end_ts)
        chunked = ftl.parse_event_stream(raw + b"\x01\x02\x03", stream_end_ts=end_ts, chunk_size=13)

        self.assertEqual(chunked["counts"]["input_events"], whole["counts"]["input_events"])
        self.assertEqual(chunked["counts"]["syn_report_frames"], whole["counts"]["syn_report_frames"])
        self.assertEqual(chunked["counts"]["unparsed_trailing_bytes"], 3)
        self.assertEqual(chunked["slots"], whole["slots"])

    def test_mid_contact_interframe_gap_triggers_dead_window_failure(self):
        raw, end_ts = build_valid_touch_stream(num_move_frames=360, mid_contact_gap_s=2.75)
        summary = ftl.parse_event_stream(raw, max_contact_gap_s=2.0, stream_end_ts=end_ts)

        self.assertFalse(summary["passed"])
        self.assertTrue(summary["timing"]["dead_window_detected"])
        self.assertEqual(summary["timing"]["dead_window_gap_count"], 1)
        self.assertAlmostEqual(summary["timing"]["longest_mid_contact_gap_s"], 2.75, places=3)
        self.assertTrue(
            any(r.startswith("dead_window_detected") for r in summary["failure_reasons"])
        )

    def test_open_contact_frozen_tail_triggers_dead_window_failure(self):
        raw, last_ts = build_valid_touch_stream(
            num_move_frames=400, include_two_finger=False, leave_slot_open=True
        )
        summary = ftl.parse_event_stream(raw, max_contact_gap_s=2.0, stream_end_ts=last_ts + 3.2)

        self.assertFalse(summary["passed"])
        self.assertEqual(summary["slots"]["active_slots_at_end"], 1)
        self.assertTrue(summary["timing"]["dead_window_detected"])
        self.assertAlmostEqual(summary["timing"]["open_contact_tail_gap_s"], 3.2, places=3)
        self.assertEqual(summary["timing"]["dead_window_samples"][0]["kind"], "open_contact_tail")

    def test_insufficient_events_missing_corners_and_missing_multitouch_fail(self):
        # Insufficient count even with full coverage.
        small_raw, end_ts = build_valid_touch_stream(num_move_frames=50)
        small_summary = ftl.parse_event_stream(small_raw, min_events=2000, stream_end_ts=end_ts)
        self.assertFalse(small_summary["passed"])
        self.assertTrue(
            any(r.startswith("insufficient_events") for r in small_summary["failure_reasons"])
        )

        # Missing bottom_right corner.
        no_br_raw, end_ts = build_valid_touch_stream(num_move_frames=360, include_all_corners=False)
        no_br_summary = ftl.parse_event_stream(no_br_raw, stream_end_ts=end_ts)
        self.assertFalse(no_br_summary["passed"])
        self.assertEqual(no_br_summary["coverage"]["corners_missing"], ["bottom_right"])
        self.assertTrue(
            any(r.startswith("missing_corners") for r in no_br_summary["failure_reasons"])
        )

        # Missing 2-finger MT.
        no_mt_raw, end_ts = build_valid_touch_stream(num_move_frames=400, include_two_finger=False)
        no_mt_summary = ftl.parse_event_stream(no_mt_raw, stream_end_ts=end_ts)
        self.assertFalse(no_mt_summary["passed"])
        self.assertEqual(no_mt_summary["slots"]["two_finger_frames"], 0)
        self.assertTrue(
            any(
                r.startswith("missing_two_finger_contact")
                for r in no_mt_summary["failure_reasons"]
            )
        )

    def test_syn_dropped_and_max_events_cap(self):
        raw, _ = build_valid_touch_stream(num_move_frames=550)
        dropped_pkt = pack_event(1005.0, ftl.EV_SYN, ftl.SYN_DROPPED, 0)
        tracker = ftl.TouchSessionTracker(min_events=10, source="synthetic_stream")
        tracker.feed_bytes(dropped_pkt + raw, max_events=25)
        self.assertEqual(tracker.event_count, 25)
        self.assertEqual(tracker.syn_dropped_count, 1)

    def test_syn_dropped_in_valid_stream_triggers_failure(self):
        raw, end_ts = build_valid_touch_stream(num_move_frames=550)
        dropped_pkt = pack_event(end_ts + 0.005, ftl.EV_SYN, ftl.SYN_DROPPED, 0)
        summary = ftl.parse_event_stream(raw + dropped_pkt, stream_end_ts=end_ts + 0.01)

        self.assertFalse(summary["passed"])
        self.assertFalse(summary["physical_touch_proof"])
        self.assertEqual(summary["counts"]["syn_dropped"], 1)
        self.assertTrue(summary["timing"]["syn_dropped_detected"])
        self.assertIn("syn_dropped_events (1)", summary["failure_reasons"])

        human = ftl.format_human_summary(summary)
        self.assertIn("FAIL", human)
        self.assertIn("syn_dropped=1", human)


class _FakeEvdev:
    """In-memory evdev capability table for mocked read-only discovery tests."""

    def __init__(self, *, name, ev_bits, key_bits, abs_bits, prop_bits, abs_ranges):
        self.name = name
        self.ev_bits = ev_bits
        self.key_bits = key_bits
        self.abs_bits = abs_bits
        self.prop_bits = prop_bits
        self.abs_ranges = abs_ranges


def _bits_to_bytes(bits, length):
    val = 0
    for b in bits:
        val |= 1 << b
    return val.to_bytes(length, "little")


class TestFrontTouchDeviceSelectionAndCLI(unittest.TestCase):
    """Mocked evdev discovery and CLI bounding tests (no live hardware touch)."""

    def _make_icnl9922c_dev(self, name=ftl.EXPECTED_DEVICE_NAME, prop_bits=(ftl.INPUT_PROP_DIRECT,)):
        return _FakeEvdev(
            name=name,
            ev_bits=(ftl.EV_SYN, ftl.EV_KEY, ftl.EV_ABS),
            key_bits=(ftl.BTN_TOUCH,),
            abs_bits=(
                ftl.ABS_MT_SLOT,
                ftl.ABS_MT_TOUCH_MAJOR,
                ftl.ABS_MT_POSITION_X,
                ftl.ABS_MT_POSITION_Y,
                ftl.ABS_MT_TRACKING_ID,
                ftl.ABS_MT_PRESSURE,
            ),
            prop_bits=prop_bits,
            abs_ranges={
                ftl.ABS_MT_POSITION_X: (0, 0, 1079, 0, 0, 0),
                ftl.ABS_MT_POSITION_Y: (0, 0, 2399, 0, 0, 0),
                ftl.ABS_MT_SLOT: (0, 0, 9, 0, 0, 0),
            },
        )

    def _run_with_fake_devices(self, device_map):
        fd_to_dev = {}
        next_fd = [100]
        open_calls = []
        closed_fds = []
        ioctl_requests = []

        def fake_stat(path):
            if path not in device_map:
                raise FileNotFoundError(path)
            return os.stat_result((stat.S_IFCHR | 0o660, 0, 0, 1, 0, 0, 0, 0, 0, 0))

        def fake_open(path, flags):
            open_calls.append((path, flags))
            next_fd[0] += 1
            fd = next_fd[0]
            fd_to_dev[fd] = device_map[path]
            return fd

        def fake_close(fd):
            closed_fds.append(fd)
            fd_to_dev.pop(fd, None)

        def fake_ioctl(fd, req, buf):
            ioctl_requests.append(req)
            if req == EVIOCGRAB:
                raise AssertionError("EVIOCGRAB must never be called")
            dev = fd_to_dev[fd]
            if req == ftl.eviocgname(len(buf)):
                raw = dev.name.encode("utf-8") + b"\x00"
                buf[: len(raw)] = raw
                return len(raw)
            if req == ftl.eviocgbit(0, len(buf)):
                buf[:] = _bits_to_bytes(dev.ev_bits, len(buf))
                return 0
            if req == ftl.eviocgbit(ftl.EV_KEY, len(buf)):
                buf[:] = _bits_to_bytes(dev.key_bits, len(buf))
                return 0
            if req == ftl.eviocgbit(ftl.EV_ABS, len(buf)):
                buf[:] = _bits_to_bytes(dev.abs_bits, len(buf))
                return 0
            if req == ftl.eviocgprop(len(buf)):
                buf[:] = _bits_to_bytes(dev.prop_bits, len(buf))
                return 0
            for code, vals in dev.abs_ranges.items():
                if req == ftl.eviocgabs(code):
                    buf[:] = struct.pack(ftl.ABS_INFO_FMT, *vals)
                    return 0
            raise OSError(f"unexpected ioctl {req:#x}")

        return (
            fake_stat,
            fake_open,
            fake_close,
            fake_ioctl,
            open_calls,
            closed_fds,
            ioctl_requests,
        )

    def test_discovery_selects_icnl9922c_readonly_never_grabs_and_closes_nonmatches(self):
        rear = _FakeEvdev(
            name="Hynitron CST816x Series Touchscreen",
            ev_bits=(ftl.EV_SYN, ftl.EV_KEY, ftl.EV_ABS),
            key_bits=(ftl.BTN_TOUCH,),
            abs_bits=(0, 1),
            prop_bits=(ftl.INPUT_PROP_DIRECT,),
            abs_ranges={
                ftl.ABS_MT_POSITION_X: (0, 0, 359, 0, 0, 0),
                ftl.ABS_MT_POSITION_Y: (0, 0, 359, 0, 0, 0),
                ftl.ABS_MT_SLOT: (0, 0, 0, 0, 0, 0),
            },
        )
        imposter = self._make_icnl9922c_dev(prop_bits=())
        front = self._make_icnl9922c_dev()

        dev_map = {
            "/dev/input/event3": front,
            "/dev/input/event4": rear,
            "/dev/input/event9": imposter,
        }
        (
            fake_stat,
            fake_open,
            fake_close,
            fake_ioctl,
            open_calls,
            closed_fds,
            ioctl_requests,
        ) = self._run_with_fake_devices(dev_map)

        with (
            mock.patch.object(ftl.glob, "glob", return_value=list(dev_map.keys())),
            mock.patch.object(ftl.os, "stat", side_effect=fake_stat),
            mock.patch.object(ftl.os, "open", side_effect=fake_open),
            mock.patch.object(ftl.os, "close", side_effect=fake_close),
            mock.patch.object(ftl.fcntl, "ioctl", side_effect=fake_ioctl),
        ):
            fd, info = ftl.open_verified_device()

        self.assertEqual(info.path, "/dev/input/event3")
        self.assertEqual(info.name, ftl.EXPECTED_DEVICE_NAME)
        self.assertEqual((info.min_x, info.max_x, info.min_y, info.max_y), (0, 1079, 0, 2399))
        self.assertEqual(info.max_slots, 10)
        for _path, flags in open_calls:
            self.assertEqual(flags, os.O_RDONLY | os.O_NONBLOCK)
        self.assertNotIn(EVIOCGRAB, ioctl_requests)
        self.assertEqual(len(closed_fds), 2)
        self.assertNotIn(fd, closed_fds)

    def test_main_missing_device_returns_two(self):
        stdout_buf = io.StringIO()
        with (
            mock.patch.object(ftl.glob, "glob", return_value=[]),
            redirect_stdout(stdout_buf),
        ):
            rc = ftl.main(["--json", "--duration", "0.1", "--timeout", "0.2"])

        self.assertEqual(rc, 2)
        payload = json.loads(stdout_buf.getvalue())
        self.assertFalse(payload["passed"])
        self.assertFalse(payload["physical_touch_proof"])

    def test_main_mocked_live_stream_passes_and_timeout_smoke_fails(self):
        front = self._make_icnl9922c_dev()
        dev_map = {"/dev/input/event3": front}
        (
            fake_stat,
            fake_open,
            fake_close,
            fake_ioctl,
            _open_calls,
            _closed_fds,
            _ioctl_requests,
        ) = self._run_with_fake_devices(dev_map)

        raw, _ = build_valid_touch_stream(num_move_frames=550)
        read_chunks = [raw, BlockingIOError()]

        class _PassPoller:
            def register(self, fd, mask):
                self.fd = fd

            def unregister(self, fd):
                pass

            def poll(self, timeout_ms):
                return [(self.fd, ftl.select.POLLIN)]

        def fake_read(_fd, _n):
            nxt = read_chunks.pop(0) if read_chunks else BlockingIOError()
            if isinstance(nxt, BaseException):
                raise nxt
            return nxt

        stdout_pass = io.StringIO()
        with (
            mock.patch.object(ftl.glob, "glob", return_value=["/dev/input/event3"]),
            mock.patch.object(ftl.os, "stat", side_effect=fake_stat),
            mock.patch.object(ftl.os, "open", side_effect=fake_open),
            mock.patch.object(ftl.os, "close", side_effect=fake_close),
            mock.patch.object(ftl.fcntl, "ioctl", side_effect=fake_ioctl),
            mock.patch.object(ftl.select, "poll", return_value=_PassPoller()),
            mock.patch.object(ftl.os, "read", side_effect=fake_read),
            redirect_stdout(stdout_pass),
        ):
            rc_pass = ftl.main(
                ["--json", "--stop-on-pass", "--duration", "5", "--timeout", "10"]
            )

        self.assertEqual(rc_pass, 0)
        pass_json = json.loads(stdout_pass.getvalue())
        self.assertTrue(pass_json["passed"])
        self.assertEqual(pass_json["stop_reason"], "gates_passed")
        self.assertGreaterEqual(pass_json["counts"]["input_events"], 2000)

        # No-touch bounded timeout path exits nonzero (1).
        class _IdlePoller:
            def register(self, fd, mask):
                pass

            def unregister(self, fd):
                pass

            def poll(self, timeout_ms):
                return []

        mono_seq = iter([10.0, 10.0, 10.06])
        stdout_idle = io.StringIO()
        with (
            mock.patch.object(ftl.glob, "glob", return_value=["/dev/input/event3"]),
            mock.patch.object(ftl.os, "stat", side_effect=fake_stat),
            mock.patch.object(ftl.os, "open", side_effect=fake_open),
            mock.patch.object(ftl.os, "close", side_effect=fake_close),
            mock.patch.object(ftl.fcntl, "ioctl", side_effect=fake_ioctl),
            mock.patch.object(ftl.select, "poll", return_value=_IdlePoller()),
            mock.patch.object(ftl.time, "monotonic", side_effect=lambda: next(mono_seq, 10.1)),
            redirect_stdout(stdout_idle),
        ):
            rc_idle = ftl.main(["--json", "--duration", "0.05", "--timeout", "0.1"])

        self.assertEqual(rc_idle, 1)
        idle_json = json.loads(stdout_idle.getvalue())
        self.assertFalse(idle_json["passed"])
        self.assertEqual(idle_json["counts"]["input_events"], 0)
        self.assertEqual(idle_json["stop_reason"], "duration_elapsed")

    def test_main_mocked_live_stream_with_syn_dropped_fails(self):
        front = self._make_icnl9922c_dev()
        dev_map = {"/dev/input/event3": front}
        (
            fake_stat,
            fake_open,
            fake_close,
            fake_ioctl,
            _open_calls,
            _closed_fds,
            _ioctl_requests,
        ) = self._run_with_fake_devices(dev_map)

        raw, end_ts = build_valid_touch_stream(num_move_frames=550)
        dropped_pkt = pack_event(end_ts + 0.005, ftl.EV_SYN, ftl.SYN_DROPPED, 0)
        read_chunks = [raw + dropped_pkt, BlockingIOError()]

        class _DropPoller:
            def register(self, fd, mask):
                self.fd = fd

            def unregister(self, fd):
                pass

            def poll(self, timeout_ms):
                return [(self.fd, ftl.select.POLLIN)]

        def fake_read(_fd, _n):
            nxt = read_chunks.pop(0) if read_chunks else BlockingIOError()
            if isinstance(nxt, BaseException):
                raise nxt
            return nxt

        mono_seq = iter([10.0, 10.0, 10.0, 10.06])
        stdout_drop = io.StringIO()
        with (
            mock.patch.object(ftl.glob, "glob", return_value=["/dev/input/event3"]),
            mock.patch.object(ftl.os, "stat", side_effect=fake_stat),
            mock.patch.object(ftl.os, "open", side_effect=fake_open),
            mock.patch.object(ftl.os, "close", side_effect=fake_close),
            mock.patch.object(ftl.fcntl, "ioctl", side_effect=fake_ioctl),
            mock.patch.object(ftl.select, "poll", return_value=_DropPoller()),
            mock.patch.object(ftl.os, "read", side_effect=fake_read),
            mock.patch.object(ftl.time, "monotonic", side_effect=lambda: next(mono_seq, 10.1)),
            redirect_stdout(stdout_drop),
        ):
            rc_drop = ftl.main(
                ["--json", "--stop-on-pass", "--duration", "0.05", "--timeout", "0.1"]
            )

        self.assertEqual(rc_drop, 1)
        drop_json = json.loads(stdout_drop.getvalue())
        self.assertFalse(drop_json["passed"])
        self.assertFalse(drop_json["physical_touch_proof"])
        self.assertEqual(drop_json["stop_reason"], "duration_elapsed")
        self.assertEqual(drop_json["counts"]["syn_dropped"], 1)
        self.assertTrue(drop_json["timing"]["syn_dropped_detected"])
        self.assertIn("syn_dropped_events (1)", drop_json["failure_reasons"])


if __name__ == "__main__":
    unittest.main()
