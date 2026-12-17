#!/usr/bin/python3
# SPDX-License-Identifier: BSD-3-Clause
"""Bounded read-only front-touch event logger for Cubot KingKong 11 (ICNL9922C).

Selects the ICNL9922C front touchscreen by its exact evdev name and multi-touch
capabilities, reads live /dev/input events strictly read-only (O_RDONLY | O_NONBLOCK,
never calling EVIOCGRAB or writing to the device), and verifies bounded event
counts, 1- and 2-finger contact frames, 4-corner coordinate coverage, and absence
of mid-contact dead windows.

Note: Unit tests on synthetic byte streams validate parsing and accounting only
and NEVER constitute physical touch proof.
"""

import argparse
import dataclasses
import errno
import fcntl
import glob
import json
import math
import os
import re
import select
import signal
import stat
import struct
import sys
import time

sys.dont_write_bytecode = True

SCHEMA_VERSION = 1
EXPECTED_DEVICE_NAME = "Chipone ICNL9922C Touchscreen"

# Linux 64-bit struct input_event: (tv_sec, tv_usec, type, code, value)
INPUT_EVENT_FMT = "<qqHHi"
INPUT_EVENT_SIZE = struct.calcsize(INPUT_EVENT_FMT)

# Linux struct input_absinfo: (value, minimum, maximum, fuzz, flat, resolution)
ABS_INFO_FMT = "<6i"
ABS_INFO_SIZE = struct.calcsize(ABS_INFO_FMT)

# Event types and codes from <linux/input-event-codes.h>
EV_SYN = 0x00
EV_KEY = 0x01
EV_ABS = 0x03

SYN_REPORT = 0
SYN_DROPPED = 3

BTN_TOUCH = 0x14A

ABS_MT_SLOT = 0x2F
ABS_MT_TOUCH_MAJOR = 0x30
ABS_MT_POSITION_X = 0x35
ABS_MT_POSITION_Y = 0x36
ABS_MT_TRACKING_ID = 0x39
ABS_MT_PRESSURE = 0x3A

INPUT_PROP_DIRECT = 0x01

REQUIRED_EV_BITS = (EV_SYN, EV_KEY, EV_ABS)
REQUIRED_ABS_BITS = (
    ABS_MT_SLOT,
    ABS_MT_POSITION_X,
    ABS_MT_POSITION_Y,
    ABS_MT_TRACKING_ID,
)

# Linux _IOC(dir, type, nr, size) for read-only evdev ioctls (dir=2 => _IOC_READ).
_IOC_READ = 2


def _ioc_read(nr, size):
    """Build a read-only evdev ('E') ioctl request code."""
    return (_IOC_READ << 30) | (size << 16) | (ord("E") << 8) | nr


def eviocgname(length):
    return _ioc_read(0x06, length)


def eviocgprop(length):
    return _ioc_read(0x09, length)


def eviocgbit(ev_type, length):
    return _ioc_read(0x20 + ev_type, length)


def eviocgabs(abs_code):
    return _ioc_read(0x40 + abs_code, ABS_INFO_SIZE)


def _bit_is_set(raw_bytes, bit):
    byte_idx = bit // 8
    if byte_idx >= len(raw_bytes):
        return False
    return bool(raw_bytes[byte_idx] & (1 << (bit % 8)))


def _event_sort_key(path):
    m = re.search(r"event(\d+)$", path)
    if m:
        return (0, int(m.group(1)), path)
    return (1, 0, path)


@dataclasses.dataclass(frozen=True)
class DeviceInfo:
    """Validated read-only metadata for the front touchscreen input device."""

    path: str
    name: str
    min_x: int
    max_x: int
    min_y: int
    max_y: int
    max_slots: int
    initial_slot: int
    ev_mask_hex: str
    abs_mask_hex: str
    prop_mask_hex: str


def inspect_input_device(fd, path):
    """Verify read-only evdev name and MT-B capabilities; return DeviceInfo or None."""
    name_buf = bytearray(256)
    nlen = fcntl.ioctl(fd, eviocgname(len(name_buf)), name_buf)
    name = bytes(name_buf[:nlen]).split(b"\x00", 1)[0].decode("utf-8", errors="replace")
    if name != EXPECTED_DEVICE_NAME:
        return None

    ev_buf = bytearray(8)
    fcntl.ioctl(fd, eviocgbit(0, len(ev_buf)), ev_buf)
    for bit in REQUIRED_EV_BITS:
        if not _bit_is_set(ev_buf, bit):
            return None

    key_buf = bytearray(96)
    fcntl.ioctl(fd, eviocgbit(EV_KEY, len(key_buf)), key_buf)
    if not _bit_is_set(key_buf, BTN_TOUCH):
        return None

    abs_buf = bytearray(8)
    fcntl.ioctl(fd, eviocgbit(EV_ABS, len(abs_buf)), abs_buf)
    for bit in REQUIRED_ABS_BITS:
        if not _bit_is_set(abs_buf, bit):
            return None

    prop_buf = bytearray(8)
    fcntl.ioctl(fd, eviocgprop(len(prop_buf)), prop_buf)
    if not _bit_is_set(prop_buf, INPUT_PROP_DIRECT):
        return None

    ax_buf = bytearray(ABS_INFO_SIZE)
    ay_buf = bytearray(ABS_INFO_SIZE)
    as_buf = bytearray(ABS_INFO_SIZE)
    fcntl.ioctl(fd, eviocgabs(ABS_MT_POSITION_X), ax_buf)
    fcntl.ioctl(fd, eviocgabs(ABS_MT_POSITION_Y), ay_buf)
    fcntl.ioctl(fd, eviocgabs(ABS_MT_SLOT), as_buf)

    _, min_x, max_x, _, _, _ = struct.unpack(ABS_INFO_FMT, ax_buf)
    _, min_y, max_y, _, _, _ = struct.unpack(ABS_INFO_FMT, ay_buf)
    cur_slot, min_slot, max_slot, _, _, _ = struct.unpack(ABS_INFO_FMT, as_buf)

    if max_x <= min_x or max_y <= min_y or max_slot < 1:
        return None
    if cur_slot < min_slot or cur_slot > max_slot:
        cur_slot = min_slot

    return DeviceInfo(
        path=path,
        name=name,
        min_x=min_x,
        max_x=max_x,
        min_y=min_y,
        max_y=max_y,
        max_slots=(max_slot - min_slot + 1),
        initial_slot=cur_slot,
        ev_mask_hex=hex(int.from_bytes(ev_buf, "little")),
        abs_mask_hex=hex(int.from_bytes(abs_buf, "little")),
        prop_mask_hex=hex(int.from_bytes(prop_buf, "little")),
    )


def open_verified_device(device_path=None):
    """Locate and open the front touchscreen read-only (never grabbed).

    Returns (fd, DeviceInfo). Raises RuntimeError on missing/ambiguous/mismatched device.
    """
    candidates = [device_path] if device_path else sorted(
        glob.glob("/dev/input/event*"), key=_event_sort_key
    )
    matches = []
    errors = []

    for path in candidates:
        try:
            st = os.stat(path)
        except OSError as exc:
            errors.append(f"{path}: {exc}")
            continue
        if not stat.S_ISCHR(st.st_mode):
            if device_path:
                errors.append(f"{path}: not a character device")
            continue

        try:
            fd = os.open(path, os.O_RDONLY | os.O_NONBLOCK)
        except OSError as exc:
            errors.append(f"{path}: open failed: {exc}")
            continue

        try:
            info = inspect_input_device(fd, path)
        except OSError as exc:
            os.close(fd)
            errors.append(f"{path}: ioctl failed: {exc}")
            continue

        if info is None:
            os.close(fd)
            continue

        matches.append((fd, info))

    if not matches:
        detail = "; ".join(errors) if errors else "no matching device found"
        raise RuntimeError(
            f"Front touchscreen {EXPECTED_DEVICE_NAME!r} with required MT-B "
            f"capabilities not found ({detail})"
        )

    if len(matches) > 1:
        paths = [info.path for _, info in matches]
        for fd, _ in matches:
            os.close(fd)
        raise RuntimeError(
            f"Ambiguous match for {EXPECTED_DEVICE_NAME!r}: {paths}"
        )

    return matches[0]


class TouchSessionTracker:
    """Stateful parser and coverage/dead-window evaluator for MT-B input_event streams."""

    CORNER_NAMES = ("top_left", "top_right", "bottom_left", "bottom_right")

    def __init__(
        self,
        *,
        min_x=0,
        max_x=1079,
        min_y=0,
        max_y=2399,
        max_slots=10,
        initial_slot=0,
        min_events=2000,
        min_two_finger_frames=5,
        corner_margin_px=180,
        max_contact_gap_s=2.0,
        source="live_evdev",
    ):
        self.min_x = int(min_x)
        self.max_x = int(max_x)
        self.min_y = int(min_y)
        self.max_y = int(max_y)
        self.max_slots = int(max_slots)
        self.current_slot = int(initial_slot)
        self.min_events = int(min_events)
        self.min_two_finger_frames = int(min_two_finger_frames)
        self.corner_margin_px = int(corner_margin_px)
        self.max_contact_gap_s = float(max_contact_gap_s)
        self.source = source

        self._rx_buf = bytearray()
        self.active_slots = {}
        self.slot_coords = {}
        self.slots_seen = set()
        self.tracking_activations = 0

        self.event_count = 0
        self.ev_syn_count = 0
        self.ev_key_count = 0
        self.ev_abs_count = 0
        self.ev_other_count = 0
        self.syn_report_frames = 0
        self.syn_dropped_count = 0
        self.btn_touch_down_count = 0
        self.btn_touch_up_count = 0

        self.max_simultaneous_slots = 0
        self.zero_contact_frames = 0
        self.one_finger_frames = 0
        self.two_finger_frames = 0
        self.multi_finger_frames = 0

        self.observed_min_x = None
        self.observed_max_x = None
        self.observed_min_y = None
        self.observed_max_y = None

        self.corner_targets = {
            "top_left": (self.min_x, self.min_y),
            "top_right": (self.max_x, self.min_y),
            "bottom_left": (self.min_x, self.max_y),
            "bottom_right": (self.max_x, self.max_y),
        }
        self.corner_hits = {name: 0 for name in self.CORNER_NAMES}
        self.corner_closest = {name: None for name in self.CORNER_NAMES}

        self.first_event_ts = None
        self.last_event_ts = None
        self.first_frame_ts = None
        self.prev_frame_ts = None
        self.prev_frame_mono = None
        self.prev_frame_active_slots = 0
        self.clock_backward_count = 0

        self.frame_gap_count = 0
        self.min_frame_gap_s = None
        self.max_frame_gap_s = None
        self.sum_frame_gaps_s = 0.0

        self.mid_contact_gap_count = 0
        self.idle_gap_count = 0
        self.longest_quiet_gap_after_first_event_s = 0.0
        self.longest_mid_contact_gap_s = 0.0
        self.longest_idle_gap_s = 0.0
        self.open_contact_tail_gap_s = None
        self.tail_idle_after_release_s = None
        self.dead_window_gaps = []
        self.dead_window_gap_count = 0
        self._finalized = False

    def _record_coord(self, x, y):
        if self.observed_min_x is None or x < self.observed_min_x:
            self.observed_min_x = x
        if self.observed_max_x is None or x > self.observed_max_x:
            self.observed_max_x = x
        if self.observed_min_y is None or y < self.observed_min_y:
            self.observed_min_y = y
        if self.observed_max_y is None or y > self.observed_max_y:
            self.observed_max_y = y

        in_left = x <= self.min_x + self.corner_margin_px
        in_right = x >= self.max_x - self.corner_margin_px
        in_top = y <= self.min_y + self.corner_margin_px
        in_bottom = y >= self.max_y - self.corner_margin_px

        flags = {
            "top_left": in_left and in_top,
            "top_right": in_right and in_top,
            "bottom_left": in_left and in_bottom,
            "bottom_right": in_right and in_bottom,
        }
        for name in self.CORNER_NAMES:
            if flags[name]:
                self.corner_hits[name] += 1
            tx, ty = self.corner_targets[name]
            dist = math.hypot(x - tx, y - ty)
            cur = self.corner_closest[name]
            if cur is None or dist < cur["distance_px"]:
                self.corner_closest[name] = {
                    "x": x,
                    "y": y,
                    "distance_px": round(dist, 2),
                }

    def process_event(self, tv_sec, tv_usec, ev_type, ev_code, value, now_mono=None):
        """Process one decoded Linux input_event tuple."""
        ts = tv_sec + tv_usec * 1e-6
        self.event_count += 1
        if self.first_event_ts is None:
            self.first_event_ts = ts
        self.last_event_ts = ts

        if ev_type == EV_SYN:
            self.ev_syn_count += 1
            if ev_code == SYN_REPORT:
                self._on_syn_report(ts, now_mono)
            elif ev_code == SYN_DROPPED:
                self.syn_dropped_count += 1
        elif ev_type == EV_KEY:
            self.ev_key_count += 1
            if ev_code == BTN_TOUCH:
                if value:
                    self.btn_touch_down_count += 1
                else:
                    self.btn_touch_up_count += 1
        elif ev_type == EV_ABS:
            self.ev_abs_count += 1
            if ev_code == ABS_MT_SLOT:
                if value >= 0:
                    self.current_slot = value
            elif ev_code == ABS_MT_TRACKING_ID:
                if value >= 0:
                    self.active_slots[self.current_slot] = value
                    self.slots_seen.add(self.current_slot)
                    self.tracking_activations += 1
                else:
                    self.active_slots.pop(self.current_slot, None)
            elif ev_code == ABS_MT_POSITION_X:
                coords = self.slot_coords.setdefault(self.current_slot, [None, None])
                coords[0] = value
            elif ev_code == ABS_MT_POSITION_Y:
                coords = self.slot_coords.setdefault(self.current_slot, [None, None])
                coords[1] = value
        else:
            self.ev_other_count += 1

    def _on_syn_report(self, ts, now_mono):
        self.syn_report_frames += 1
        n_active = len(self.active_slots)
        if n_active > self.max_simultaneous_slots:
            self.max_simultaneous_slots = n_active

        if n_active == 0:
            self.zero_contact_frames += 1
        elif n_active == 1:
            self.one_finger_frames += 1
        elif n_active == 2:
            self.two_finger_frames += 1

        if n_active >= 2:
            self.multi_finger_frames += 1

        for slot in self.active_slots:
            coords = self.slot_coords.get(slot)
            if coords is not None and coords[0] is not None and coords[1] is not None:
                self._record_coord(coords[0], coords[1])

        if self.first_frame_ts is None:
            self.first_frame_ts = ts

        if self.prev_frame_ts is not None:
            raw_dt = ts - self.prev_frame_ts
            if raw_dt < 0:
                self.clock_backward_count += 1
                dt = 0.0
            else:
                dt = raw_dt

            self.frame_gap_count += 1
            self.sum_frame_gaps_s += dt
            if self.min_frame_gap_s is None or dt < self.min_frame_gap_s:
                self.min_frame_gap_s = dt
            if self.max_frame_gap_s is None or dt > self.max_frame_gap_s:
                self.max_frame_gap_s = dt
            if dt > self.longest_quiet_gap_after_first_event_s:
                self.longest_quiet_gap_after_first_event_s = dt

            if self.prev_frame_active_slots > 0:
                self.mid_contact_gap_count += 1
                if dt > self.longest_mid_contact_gap_s:
                    self.longest_mid_contact_gap_s = dt
                if dt > self.max_contact_gap_s:
                    self.dead_window_gap_count += 1
                    if len(self.dead_window_gaps) < 10:
                        self.dead_window_gaps.append(
                            {
                                "kind": "interframe",
                                "gap_s": round(dt, 4),
                                "active_slots": self.prev_frame_active_slots,
                            }
                        )
            else:
                self.idle_gap_count += 1
                if dt > self.longest_idle_gap_s:
                    self.longest_idle_gap_s = dt

        self.prev_frame_ts = ts
        self.prev_frame_mono = now_mono
        self.prev_frame_active_slots = n_active

    def feed_bytes(self, data, now_mono=None, max_events=0):
        """Decode complete struct input_event records from raw bytes.

        Returns the number of events processed from this chunk.
        """
        if not data:
            return 0
        self._rx_buf.extend(data)
        processed = 0
        offset = 0
        buf_len = len(self._rx_buf)

        while offset + INPUT_EVENT_SIZE <= buf_len:
            if max_events > 0 and self.event_count >= max_events:
                break
            tv_sec, tv_usec, ev_type, ev_code, value = struct.unpack_from(
                INPUT_EVENT_FMT, self._rx_buf, offset
            )
            offset += INPUT_EVENT_SIZE
            self.process_event(
                tv_sec, tv_usec, ev_type, ev_code, value, now_mono=now_mono
            )
            processed += 1

        if offset:
            del self._rx_buf[:offset]
        return processed

    def finalize(self, *, end_mono=None, stream_end_ts=None):
        """Evaluate any trailing open-contact or post-release idle tail once."""
        if self._finalized:
            return
        self._finalized = True

        if self.prev_frame_ts is None:
            return

        tail_gap = None
        if stream_end_ts is not None:
            tail_gap = max(0.0, float(stream_end_ts) - self.prev_frame_ts)
        elif end_mono is not None and self.prev_frame_mono is not None:
            tail_gap = max(0.0, float(end_mono) - self.prev_frame_mono)

        if tail_gap is None:
            return

        if self.prev_frame_active_slots > 0:
            self.open_contact_tail_gap_s = tail_gap
            if tail_gap > self.longest_mid_contact_gap_s:
                self.longest_mid_contact_gap_s = tail_gap
            if tail_gap > self.longest_quiet_gap_after_first_event_s:
                self.longest_quiet_gap_after_first_event_s = tail_gap
            if tail_gap > self.max_contact_gap_s:
                self.dead_window_gap_count += 1
                if len(self.dead_window_gaps) < 10:
                    self.dead_window_gaps.append(
                        {
                            "kind": "open_contact_tail",
                            "gap_s": round(tail_gap, 4),
                            "active_slots": self.prev_frame_active_slots,
                        }
                    )
        else:
            self.tail_idle_after_release_s = tail_gap

    def coverage_passed(self):
        return (
            self.one_finger_frames >= 1
            and self.two_finger_frames >= self.min_two_finger_frames
            and all(self.corner_hits[c] > 0 for c in self.CORNER_NAMES)
        )

    def gates_passed(self):
        return (
            self.event_count >= self.min_events
            and self.syn_report_frames >= 1
            and self.coverage_passed()
            and self.dead_window_gap_count == 0
            and self.syn_dropped_count == 0
        )

    def failure_reasons(self):
        reasons = []
        if self.event_count < self.min_events:
            reasons.append(
                f"insufficient_events ({self.event_count} < {self.min_events})"
            )
        if self.syn_report_frames < 1:
            reasons.append("no_syn_report_frames")
        if self.one_finger_frames < 1:
            reasons.append("missing_one_finger_contact")
        if self.two_finger_frames < self.min_two_finger_frames:
            reasons.append(
                f"missing_two_finger_contact ({self.two_finger_frames} < {self.min_two_finger_frames})"
            )
        missing_corners = [c for c in self.CORNER_NAMES if self.corner_hits[c] == 0]
        if missing_corners:
            reasons.append(f"missing_corners ({', '.join(missing_corners)})")
        if self.dead_window_gap_count > 0:
            reasons.append(
                f"dead_window_detected (longest_mid_contact_gap_s={self.longest_mid_contact_gap_s:.4f} > {self.max_contact_gap_s:.4f})"
            )
        if self.syn_dropped_count > 0:
            reasons.append(f"syn_dropped_events ({self.syn_dropped_count})")
        return reasons

    def build_summary(self, *, device_info=None, elapsed_s=0.0, stop_reason="completed"):
        """Return a JSON-serializable summary dictionary."""
        reasons = self.failure_reasons()
        passed = len(reasons) == 0
        mean_gap = (
            self.sum_frame_gaps_s / self.frame_gap_count
            if self.frame_gap_count > 0
            else None
        )
        missing_corners = [c for c in self.CORNER_NAMES if self.corner_hits[c] == 0]

        summary = {
            "schema_version": SCHEMA_VERSION,
            "source": self.source,
            "physical_touch_proof": (self.source == "live_evdev" and passed),
            "passed": passed,
            "stop_reason": stop_reason,
            "elapsed_s": round(elapsed_s, 4),
            "device": {
                "path": device_info.path if device_info else None,
                "name": device_info.name if device_info else EXPECTED_DEVICE_NAME,
                "x_range": [self.min_x, self.max_x],
                "y_range": [self.min_y, self.max_y],
                "max_slots": self.max_slots,
                "ev_mask": device_info.ev_mask_hex if device_info else None,
                "abs_mask": device_info.abs_mask_hex if device_info else None,
                "prop_mask": device_info.prop_mask_hex if device_info else None,
            },
            "thresholds": {
                "min_events": self.min_events,
                "min_two_finger_frames": self.min_two_finger_frames,
                "corner_margin_px": self.corner_margin_px,
                "max_contact_gap_s": self.max_contact_gap_s,
            },
            "counts": {
                "input_events": self.event_count,
                "syn_report_frames": self.syn_report_frames,
                "syn_dropped": self.syn_dropped_count,
                "ev_syn": self.ev_syn_count,
                "ev_key": self.ev_key_count,
                "ev_abs": self.ev_abs_count,
                "ev_other": self.ev_other_count,
                "btn_touch_down": self.btn_touch_down_count,
                "btn_touch_up": self.btn_touch_up_count,
                "unparsed_trailing_bytes": len(self._rx_buf),
            },
            "slots": {
                "slots_seen": sorted(self.slots_seen),
                "tracking_activations": self.tracking_activations,
                "max_simultaneous_slots": self.max_simultaneous_slots,
                "active_slots_at_end": len(self.active_slots),
                "zero_contact_frames": self.zero_contact_frames,
                "one_finger_frames": self.one_finger_frames,
                "two_finger_frames": self.two_finger_frames,
                "multi_finger_frames": self.multi_finger_frames,
            },
            "coverage": {
                "observed_bounds": {
                    "min_x": self.observed_min_x,
                    "max_x": self.observed_max_x,
                    "min_y": self.observed_min_y,
                    "max_y": self.observed_max_y,
                },
                "corners_hit_count": dict(self.corner_hits),
                "corners_missing": missing_corners,
                "all_corners_covered": len(missing_corners) == 0,
                "corner_closest": self.corner_closest,
            },
            "timing": {
                "dead_window_definition": (
                    f"Gap > {self.max_contact_gap_s:.2f}s between consecutive SYN_REPORT "
                    "frames while >=1 slot is active, or an active slot left unclosed "
                    f"> {self.max_contact_gap_s:.2f}s after the last SYN_REPORT at capture end. "
                    "Idle gaps after all fingers are released (0 active slots) are excluded."
                ),
                "frame_gap_count": self.frame_gap_count,
                "mid_contact_gap_count": self.mid_contact_gap_count,
                "idle_gap_count": self.idle_gap_count,
                "min_frame_gap_s": (
                    round(self.min_frame_gap_s, 6)
                    if self.min_frame_gap_s is not None
                    else None
                ),
                "mean_frame_gap_s": (
                    round(mean_gap, 6) if mean_gap is not None else None
                ),
                "max_frame_gap_s": (
                    round(self.max_frame_gap_s, 6)
                    if self.max_frame_gap_s is not None
                    else None
                ),
                "longest_quiet_gap_after_first_event_s": round(
                    self.longest_quiet_gap_after_first_event_s, 6
                ),
                "longest_mid_contact_gap_s": round(
                    self.longest_mid_contact_gap_s, 6
                ),
                "longest_idle_gap_s": round(self.longest_idle_gap_s, 6),
                "open_contact_tail_gap_s": (
                    round(self.open_contact_tail_gap_s, 6)
                    if self.open_contact_tail_gap_s is not None
                    else None
                ),
                "tail_idle_after_release_s": (
                    round(self.tail_idle_after_release_s, 6)
                    if self.tail_idle_after_release_s is not None
                    else None
                ),
                "dead_window_detected": self.dead_window_gap_count > 0,
                "syn_dropped_detected": self.syn_dropped_count > 0,
                "dead_window_gap_count": self.dead_window_gap_count,
                "dead_window_samples": list(self.dead_window_gaps),
                "clock_backward_count": self.clock_backward_count,
            },
            "failure_reasons": reasons,
        }
        return summary


def format_human_summary(summary):
    """Render a concise human-readable report from build_summary()."""
    dev = summary["device"]
    cnt = summary["counts"]
    slt = summary["slots"]
    cov = summary["coverage"]
    tim = summary["timing"]
    thr = summary["thresholds"]

    status = "PASS" if summary["passed"] else "FAIL"
    bounds = cov["observed_bounds"]
    bounds_str = (
        f"x=[{bounds['min_x']}..{bounds['max_x']}], y=[{bounds['min_y']}..{bounds['max_y']}]"
        if bounds["min_x"] is not None
        else "none"
    )
    corners_str = ", ".join(
        f"{name}={cov['corners_hit_count'][name]}"
        for name in TouchSessionTracker.CORNER_NAMES
    )
    lines = [
        f"Front-touch logger result: {status} (source={summary['source']}, stop={summary['stop_reason']}, elapsed={summary['elapsed_s']:.2f}s)",
        f"Device: {dev['path']} ({dev['name']}, {dev['x_range'][0]}..{dev['x_range'][1]} x {dev['y_range'][0]}..{dev['y_range'][1]}, {dev['max_slots']} slots)",
        f"Counts: input_events={cnt['input_events']} (min {thr['min_events']}), syn_report_frames={cnt['syn_report_frames']}, syn_dropped={cnt['syn_dropped']}",
        f"MT slots: seen={slt['slots_seen']}, max_simultaneous={slt['max_simultaneous_slots']}, 1-finger_frames={slt['one_finger_frames']}, 2-finger_frames={slt['two_finger_frames']} (min {thr['min_two_finger_frames']}), multi_finger_frames={slt['multi_finger_frames']}",
        f"Coverage: {bounds_str}; corners(margin={thr['corner_margin_px']}px): {corners_str}",
        (
            f"Timing gaps: longest_after_first_event={tim['longest_quiet_gap_after_first_event_s']:.4f}s, "
            f"longest_mid_contact={tim['longest_mid_contact_gap_s']:.4f}s (limit {thr['max_contact_gap_s']:.2f}s), "
            f"longest_idle_released={tim['longest_idle_gap_s']:.4f}s, "
            f"dead_window={tim['dead_window_detected']}"
        ),
    ]
    if summary["failure_reasons"]:
        lines.append("Failures: " + "; ".join(summary["failure_reasons"]))
    return "\n".join(lines)


def parse_event_stream(
    raw_bytes,
    *,
    min_x=0,
    max_x=1079,
    min_y=0,
    max_y=2399,
    max_slots=10,
    min_events=2000,
    min_two_finger_frames=5,
    corner_margin_px=180,
    max_contact_gap_s=2.0,
    stream_end_ts=None,
    chunk_size=None,
):
    """Parse an offline byte stream for unit testing (NEVER physical touch proof)."""
    tracker = TouchSessionTracker(
        min_x=min_x,
        max_x=max_x,
        min_y=min_y,
        max_y=max_y,
        max_slots=max_slots,
        min_events=min_events,
        min_two_finger_frames=min_two_finger_frames,
        corner_margin_px=corner_margin_px,
        max_contact_gap_s=max_contact_gap_s,
        source="synthetic_stream",
    )
    if chunk_size and chunk_size > 0:
        for i in range(0, len(raw_bytes), chunk_size):
            tracker.feed_bytes(raw_bytes[i : i + chunk_size])
    else:
        tracker.feed_bytes(raw_bytes)
    tracker.finalize(stream_end_ts=stream_end_ts)
    elapsed = 0.0
    if tracker.first_event_ts is not None and tracker.last_event_ts is not None:
        elapsed = max(0.0, tracker.last_event_ts - tracker.first_event_ts)
    return tracker.build_summary(elapsed_s=elapsed, stop_reason="stream_eof")


def capture_live(
    fd,
    device_info,
    *,
    min_events=2000,
    max_events=20000,
    duration_s=60.0,
    timeout_s=75.0,
    max_contact_gap_s=2.0,
    corner_margin_px=180,
    min_two_finger_frames=5,
    stop_on_pass=False,
    progress=False,
    start_mono=None,
):
    """Read live /dev/input events read-only within bounded count, duration, and timeout."""
    t_start = time.monotonic() if start_mono is None else start_mono
    duration_deadline = t_start + duration_s
    timeout_deadline = t_start + timeout_s
    hard_deadline = min(duration_deadline, timeout_deadline)

    tracker = TouchSessionTracker(
        min_x=device_info.min_x,
        max_x=device_info.max_x,
        min_y=device_info.min_y,
        max_y=device_info.max_y,
        max_slots=device_info.max_slots,
        initial_slot=device_info.initial_slot,
        min_events=min_events,
        min_two_finger_frames=min_two_finger_frames,
        corner_margin_px=corner_margin_px,
        max_contact_gap_s=max_contact_gap_s,
        source="live_evdev",
    )

    poller = select.poll()
    poller.register(fd, select.POLLIN)

    stop_signal = [None]

    def _on_signal(signum, _frame):
        stop_signal[0] = signum

    prev_sigint = signal.signal(signal.SIGINT, _on_signal)
    prev_sigterm = signal.signal(signal.SIGTERM, _on_signal)

    stop_reason = "duration_elapsed"
    last_progress_mono = t_start

    try:
        while True:
            if stop_signal[0] is not None:
                stop_reason = f"signal_{stop_signal[0]}"
                break

            now = time.monotonic()
            if now >= hard_deadline:
                stop_reason = (
                    "timeout_elapsed"
                    if timeout_deadline <= duration_deadline
                    else "duration_elapsed"
                )
                break

            if max_events > 0 and tracker.event_count >= max_events:
                stop_reason = "max_events_reached"
                break

            if stop_on_pass and tracker.gates_passed():
                stop_reason = "gates_passed"
                break

            remaining_ms = max(1, min(500, int((hard_deadline - now) * 1000)))
            try:
                ready = poller.poll(remaining_ms)
            except InterruptedError:
                continue

            now = time.monotonic()
            if ready:
                while True:
                    if max_events > 0 and tracker.event_count >= max_events:
                        stop_reason = "max_events_reached"
                        break
                    try:
                        chunk = os.read(fd, INPUT_EVENT_SIZE * 64)
                    except BlockingIOError:
                        break
                    except OSError as exc:
                        if exc.errno in (errno.EAGAIN, errno.EWOULDBLOCK):
                            break
                        raise
                    if not chunk:
                        stop_reason = "eof"
                        break
                    tracker.feed_bytes(chunk, now_mono=now, max_events=max_events)
                    if stop_on_pass and tracker.gates_passed():
                        stop_reason = "gates_passed"
                        break

                if stop_reason in ("max_events_reached", "gates_passed", "eof"):
                    break

            if progress and (now - last_progress_mono) >= 2.0:
                last_progress_mono = now
                covered = sum(1 for c in tracker.CORNER_NAMES if tracker.corner_hits[c] > 0)
                print(
                    f"[progress] elapsed={now - t_start:.1f}s events={tracker.event_count}/{min_events} "
                    f"frames={tracker.syn_report_frames} 2f_frames={tracker.two_finger_frames} "
                    f"corners={covered}/4 max_mid_gap={tracker.longest_mid_contact_gap_s:.2f}s",
                    file=sys.stderr,
                    flush=True,
                )
    finally:
        signal.signal(signal.SIGINT, prev_sigint)
        signal.signal(signal.SIGTERM, prev_sigterm)
        try:
            poller.unregister(fd)
        except (KeyError, OSError):
            pass

    end_mono = time.monotonic()
    tracker.finalize(end_mono=end_mono)
    return tracker.build_summary(
        device_info=device_info,
        elapsed_s=max(0.0, end_mono - t_start),
        stop_reason=stop_reason,
    )


def build_arg_parser():
    parser = argparse.ArgumentParser(
        description=(
            "Bounded read-only physical front-touch event logger for Cubot KingKong 11 "
            "(ICNL9922C). Never grabs or writes to /dev/input."
        )
    )
    parser.add_argument(
        "--device",
        default=None,
        help="Optional /dev/input/eventN path; still verified by exact name and capabilities.",
    )
    parser.add_argument(
        "--min-events",
        type=int,
        default=2000,
        help="Minimum Linux input_event records required to pass (default: 2000).",
    )
    parser.add_argument(
        "--max-events",
        type=int,
        default=20000,
        help="Upper event bound to stop reading; 0 disables upper count cap (default: 20000).",
    )
    parser.add_argument(
        "--duration",
        type=float,
        default=60.0,
        help="Bounded capture duration in seconds (default: 60.0).",
    )
    parser.add_argument(
        "--timeout",
        type=float,
        default=75.0,
        help="Overall hard wall-clock timeout in seconds (default: 75.0).",
    )
    parser.add_argument(
        "--max-contact-gap",
        type=float,
        default=2.0,
        help=(
            "Maximum allowed SYN_REPORT gap in seconds while >=1 finger slot is active "
            "(default: 2.0). Idle gaps after all fingers lift do not fail."
        ),
    )
    parser.add_argument(
        "--corner-margin-px",
        type=int,
        default=180,
        help="Pixel margin from each edge defining the 4 corner boxes (default: 180).",
    )
    parser.add_argument(
        "--min-two-finger-frames",
        type=int,
        default=5,
        help="Minimum SYN_REPORT frames with 2 active slots (default: 5).",
    )
    parser.add_argument(
        "--stop-on-pass",
        action="store_true",
        help="Stop early as soon as event count, 4 corners, and 1/2-finger gates are met.",
    )
    parser.add_argument(
        "--json",
        action="store_true",
        help="Output only the machine-readable JSON summary on stdout.",
    )
    parser.add_argument(
        "--progress",
        action="store_true",
        help="Print periodic capture progress to stderr.",
    )
    return parser


def main(argv=None):
    parser = build_arg_parser()
    args = parser.parse_args(argv)

    if (
        args.min_events < 1
        or args.max_events < 0
        or args.duration <= 0
        or args.timeout <= 0
        or args.max_contact_gap <= 0
        or args.corner_margin_px < 1
        or args.min_two_finger_frames < 1
    ):
        parser.error("numeric bounds must be positive (and --max-events >= 0)")

    start_mono = time.monotonic()
    try:
        fd, dev_info = open_verified_device(args.device)
    except RuntimeError as exc:
        err_payload = {
            "schema_version": SCHEMA_VERSION,
            "source": "live_evdev",
            "physical_touch_proof": False,
            "passed": False,
            "error": str(exc),
        }
        if args.json:
            print(json.dumps(err_payload, indent=2))
        else:
            print(f"ERROR: {exc}", file=sys.stderr)
        return 2

    try:
        if args.progress:
            print(
                f"Listening read-only on {dev_info.path} ({dev_info.name}, "
                f"{dev_info.min_x}..{dev_info.max_x} x {dev_info.min_y}..{dev_info.max_y}, "
                f"{dev_info.max_slots} slots) for up to {args.duration:.1f}s...",
                file=sys.stderr,
                flush=True,
            )
        summary = capture_live(
            fd,
            dev_info,
            min_events=args.min_events,
            max_events=args.max_events,
            duration_s=args.duration,
            timeout_s=args.timeout,
            max_contact_gap_s=args.max_contact_gap,
            corner_margin_px=args.corner_margin_px,
            min_two_finger_frames=args.min_two_finger_frames,
            stop_on_pass=args.stop_on_pass,
            progress=args.progress,
            start_mono=start_mono,
        )
    except OSError as exc:
        print(f"ERROR reading {dev_info.path}: {exc}", file=sys.stderr)
        return 2
    finally:
        try:
            os.close(fd)
        except OSError:
            pass

    if args.json:
        print(json.dumps(summary, indent=2))
    else:
        print(format_human_summary(summary))
        print()
        print("JSON_SUMMARY=" + json.dumps(summary, separators=(",", ":")))

    return 0 if summary["passed"] else 1


if __name__ == "__main__":
    sys.exit(main())
