#!/usr/bin/python3
# SPDX-License-Identifier: BSD-3-Clause
"""Bounded read-only battery unplug capacity-hold logger for Cubot KingKong 11.

Polls only the read-only /sys/class/power_supply/battery attributes
(capacity, status, voltage_now, current_now) with monotonic and wall-clock
timestamps, bounded by --duration, --interval, and a hard --timeout.
Never writes to sysfs, I2C, debugfs, or charger controls.

NOTE: Unit tests on synthetic sample sequences validate analysis and bounded
execution logic ONLY and NEVER constitute physical hardware proof.
"""

import argparse
import dataclasses
import datetime
import json
import os
import signal
import sys
import time
from pathlib import Path

sys.dont_write_bytecode = True

SCHEMA_VERSION = 1
BATTERY_SYSFS_DIR = Path("/sys/class/power_supply/battery")
BATTERY_FIELDS = ("capacity", "status", "voltage_now", "current_now")

DEFAULT_DURATION_S = 90.0
DEFAULT_INTERVAL_S = 1.0
DEFAULT_TIMEOUT_SLACK_S = 15.0
DEFAULT_MIN_POST_UNPLUG_S = 30.0
MAX_ALLOWED_DROP_PCT = 1
WINDOW_30S = 30.0
WINDOW_60S = 60.0


@dataclasses.dataclass(frozen=True)
class BatterySample:
    """Single read-only snapshot from /sys/class/power_supply/battery."""

    mono_s: float
    wall_s: float
    wall_iso: str
    capacity: int
    status: str
    voltage_now: int
    current_now: int


def format_wall_iso(wall_s):
    """Format a UTC wall-clock epoch timestamp in ISO-8601."""
    dt = datetime.datetime.fromtimestamp(wall_s, tz=datetime.timezone.utc)
    return dt.isoformat(timespec="milliseconds")


def _read_sysfs_text(path):
    """Read a sysfs file strictly with O_RDONLY and return stripped UTF-8 text."""
    fd = os.open(path, os.O_RDONLY)
    try:
        chunks = []
        while True:
            chunk = os.read(fd, 256)
            if not chunk:
                break
            chunks.append(chunk)
        return b"".join(chunks).decode("utf-8", errors="replace").strip()
    finally:
        os.close(fd)


def read_battery_sample(
    battery_dir=BATTERY_SYSFS_DIR,
    *,
    clock_mono=None,
    clock_wall=None,
):
    """Read capacity, status, voltage_now, and current_now strictly read-only."""
    if clock_mono is None:
        clock_mono = time.monotonic
    if clock_wall is None:
        clock_wall = time.time
    base = Path(battery_dir)
    raw = {}
    for field in BATTERY_FIELDS:
        raw[field] = _read_sysfs_text(base / field)

    mono_s = float(clock_mono())
    wall_s = float(clock_wall())

    capacity = int(raw["capacity"])
    if capacity < 0 or capacity > 100:
        raise ValueError(f"capacity out of range 0..100: {capacity}")
    status = raw["status"]
    if not status:
        raise ValueError("empty battery status")
    voltage_now = int(raw["voltage_now"])
    current_now = int(raw["current_now"])

    return BatterySample(
        mono_s=mono_s,
        wall_s=wall_s,
        wall_iso=format_wall_iso(wall_s),
        capacity=capacity,
        status=status,
        voltage_now=voltage_now,
        current_now=current_now,
    )


def _window_stats(pre_sample, post_samples, t0_mono, window_s=None):
    """Compute largest consecutive downward step and max drop from baseline."""
    if window_s is None:
        in_window = list(post_samples)
    else:
        in_window = [s for s in post_samples if (s.mono_s - t0_mono) <= window_s + 1e-9]

    if not in_window:
        return None, None

    seq = [pre_sample, *in_window]
    largest_step = 0
    for idx in range(1, len(seq)):
        step_down = seq[idx - 1].capacity - seq[idx].capacity
        if step_down > largest_step:
            largest_step = step_down

    max_drop = max(0, max(pre_sample.capacity - s.capacity for s in in_window))
    return largest_step, max_drop


def _checkpoint_at(post_samples, t0_mono, pre_sample, target_s):
    """Return sample state at or immediately after target_s post-transition."""
    for sample in post_samples:
        dt_s = sample.mono_s - t0_mono
        if dt_s >= target_s - 1e-9:
            return {
                "reached": True,
                "target_s": float(target_s),
                "actual_dt_s": round(dt_s, 3),
                "capacity_pct": sample.capacity,
                "drop_from_pre_unplug_pct": pre_sample.capacity - sample.capacity,
                "status": sample.status,
                "voltage_now_uv": sample.voltage_now,
                "current_now_ua": sample.current_now,
            }
    return {
        "reached": False,
        "target_s": float(target_s),
        "actual_dt_s": None,
        "capacity_pct": None,
        "drop_from_pre_unplug_pct": None,
        "status": None,
        "voltage_now_uv": None,
        "current_now_ua": None,
    }


def _build_baseline_dict(baseline_samples):
    """Summarize pre-unplug baseline samples."""
    if not baseline_samples:
        return {
            "present": False,
            "sample_count": 0,
            "first_mono_s": None,
            "last_mono_s": None,
            "first_wall_iso": None,
            "last_wall_iso": None,
            "initial_status": None,
            "initial_capacity_pct": None,
            "pre_unplug_status": None,
            "pre_unplug_capacity_pct": None,
            "pre_unplug_voltage_now_uv": None,
            "pre_unplug_current_now_ua": None,
            "min_capacity_pct": None,
            "max_capacity_pct": None,
            "statuses_observed": [],
        }

    first = baseline_samples[0]
    last = baseline_samples[-1]
    statuses = []
    for sample in baseline_samples:
        if sample.status not in statuses:
            statuses.append(sample.status)
    caps = [sample.capacity for sample in baseline_samples]

    return {
        "present": True,
        "sample_count": len(baseline_samples),
        "first_mono_s": round(first.mono_s, 6),
        "last_mono_s": round(last.mono_s, 6),
        "first_wall_iso": first.wall_iso,
        "last_wall_iso": last.wall_iso,
        "initial_status": first.status,
        "initial_capacity_pct": first.capacity,
        "pre_unplug_status": last.status,
        "pre_unplug_capacity_pct": last.capacity,
        "pre_unplug_voltage_now_uv": last.voltage_now,
        "pre_unplug_current_now_ua": last.current_now,
        "min_capacity_pct": min(caps),
        "max_capacity_pct": max(caps),
        "statuses_observed": statuses,
    }


def analyze_samples(
    samples,
    *,
    source="live_sysfs",
    duration_limit_s=DEFAULT_DURATION_S,
    interval_s=DEFAULT_INTERVAL_S,
    timeout_s=None,
    min_post_unplug_s=DEFAULT_MIN_POST_UNPLUG_S,
    stop_reason="completed",
    battery_dir=BATTERY_SYSFS_DIR,
):
    """Analyze recorded BatterySample sequence for unplug hold compliance."""
    effective_timeout_s = (
        float(timeout_s)
        if timeout_s is not None
        else float(duration_limit_s) + DEFAULT_TIMEOUT_SLACK_S
    )
    elapsed_s = (
        round(max(0.0, samples[-1].mono_s - samples[0].mono_s), 3)
        if len(samples) >= 2
        else 0.0
    )

    transition_idx = None
    for idx, sample in enumerate(samples):
        if sample.status == "Discharging":
            transition_idx = idx
            break

    failure_reasons = []
    if not samples:
        baseline = _build_baseline_dict([])
        transition_reason = "insufficient_samples"
        failure_reasons.append("no samples recorded")
    elif transition_idx is None:
        baseline = _build_baseline_dict(samples)
        transition_reason = "no_discharging_transition"
        failure_reasons.append("no transition to Discharging occurred")
    elif transition_idx == 0:
        baseline = _build_baseline_dict([])
        transition_reason = "already_discharging_at_start"
        failure_reasons.append(
            "started already Discharging; no pre-unplug baseline or transition observed"
        )
    else:
        baseline = _build_baseline_dict(samples[:transition_idx])
        transition_reason = "transitioned_to_Discharging"

    base_summary = {
        "schema_version": SCHEMA_VERSION,
        "source": source,
        "physical_unplug_proof": False,
        "passed": False,
        "battery_sysfs_dir": str(battery_dir),
        "fields_read": list(BATTERY_FIELDS),
        "duration_limit_s": float(duration_limit_s),
        "interval_s": float(interval_s),
        "timeout_s": effective_timeout_s,
        "min_post_unplug_s": float(min_post_unplug_s),
        "elapsed_s": elapsed_s,
        "stop_reason": stop_reason,
        "sample_count": len(samples),
        "baseline": baseline,
    }

    if transition_idx is None or transition_idx == 0:
        base_summary["transition"] = {
            "detected": False,
            "reason": transition_reason,
            "sample_index": None,
            "mono_s": None,
            "wall_iso": None,
            "elapsed_from_start_s": None,
            "from_status": None,
            "to_status": None,
            "from_capacity_pct": None,
            "to_capacity_pct": None,
            "immediate_drop_pct": None,
            "voltage_now_uv": None,
            "current_now_ua": None,
        }
        base_summary["post_unplug"] = {
            "sample_count": 0,
            "observed_duration_s": 0.0,
            "continuous_discharging_s": 0.0,
            "replugged_before_min_window": False,
            "at_30s": _checkpoint_at([], 0.0, BatterySample(0, 0, "", 0, "", 0, 0), WINDOW_30S),
            "at_60s": _checkpoint_at([], 0.0, BatterySample(0, 0, "", 0, "", 0, 0), WINDOW_60S),
            "largest_downward_step_30s_pct": None,
            "max_drop_from_baseline_30s_pct": None,
            "largest_downward_step_60s_pct": None,
            "max_drop_from_baseline_60s_pct": None,
            "largest_downward_step_overall_pct": None,
            "max_drop_from_baseline_overall_pct": None,
            "min_capacity_pct": None,
            "max_capacity_pct": None,
        }
        base_summary["checks"] = {
            "has_baseline": baseline["present"],
            "transition_detected": False,
            "post_unplug_min_duration_met": False,
            "continuous_discharging_min_window": False,
            "window_30s_within_1pct": False,
            "window_60s_within_1pct": False,
            "no_step_gt_1pct": False,
        }
        base_summary["failure_reasons"] = failure_reasons
        return base_summary

    pre = samples[transition_idx - 1]
    trans = samples[transition_idx]
    t0 = trans.mono_s
    post = samples[transition_idx:]
    observed_duration_s = max(0.0, post[-1].mono_s - t0)

    last_cont_mono = t0
    replugged_at_dt = None
    for sample in post:
        if sample.status == "Discharging":
            last_cont_mono = sample.mono_s
        else:
            replugged_at_dt = sample.mono_s - t0
            break
    continuous_discharging_s = max(0.0, last_cont_mono - t0)
    replugged_before_min = (
        replugged_at_dt is not None and continuous_discharging_s < min_post_unplug_s - 1e-9
    )

    at_30s = _checkpoint_at(post, t0, pre, WINDOW_30S)
    at_60s = _checkpoint_at(post, t0, pre, WINDOW_60S)

    step_30, drop_30 = _window_stats(pre, post, t0, WINDOW_30S)
    step_60, drop_60 = _window_stats(pre, post, t0, WINDOW_60S)
    step_all, drop_all = _window_stats(pre, post, t0, None)

    post_caps = [s.capacity for s in post]

    post_min_met = observed_duration_s >= min_post_unplug_s - 1e-9
    cont_met = (continuous_discharging_s >= min_post_unplug_s - 1e-9) and (
        not replugged_before_min
    )
    win_30_ok = (
        drop_30 is not None
        and step_30 is not None
        and drop_30 <= MAX_ALLOWED_DROP_PCT
        and step_30 <= MAX_ALLOWED_DROP_PCT
    )
    win_60_ok = (
        drop_60 is not None
        and step_60 is not None
        and drop_60 <= MAX_ALLOWED_DROP_PCT
        and step_60 <= MAX_ALLOWED_DROP_PCT
    )
    no_step_gt_1 = step_all is not None and step_all <= MAX_ALLOWED_DROP_PCT

    if not post_min_met:
        failure_reasons.append(
            f"post-unplug observation {observed_duration_s:.1f}s < required {min_post_unplug_s:.1f}s"
        )
    if not cont_met:
        failure_reasons.append(
            f"continuous Discharging {continuous_discharging_s:.1f}s < required {min_post_unplug_s:.1f}s"
        )
    if not win_30_ok:
        failure_reasons.append(
            f"capacity dropped >{MAX_ALLOWED_DROP_PCT}% within 30s "
            f"(max_drop={drop_30}%, largest_step={step_30}%)"
        )
    if not win_60_ok:
        failure_reasons.append(
            f"capacity dropped >{MAX_ALLOWED_DROP_PCT}% within 60s "
            f"(max_drop={drop_60}%, largest_step={step_60}%)"
        )
    if not no_step_gt_1 and win_30_ok and win_60_ok:
        failure_reasons.append(
            f"downward capacity step >{MAX_ALLOWED_DROP_PCT}% post-unplug "
            f"(largest_step={step_all}%)"
        )

    passed = (
        post_min_met
        and cont_met
        and win_30_ok
        and win_60_ok
        and no_step_gt_1
    )

    base_summary["passed"] = passed
    base_summary["physical_unplug_proof"] = bool(passed and source == "live_sysfs")
    base_summary["transition"] = {
        "detected": True,
        "reason": transition_reason,
        "sample_index": transition_idx,
        "mono_s": round(trans.mono_s, 6),
        "wall_iso": trans.wall_iso,
        "elapsed_from_start_s": round(trans.mono_s - samples[0].mono_s, 3),
        "from_status": pre.status,
        "to_status": trans.status,
        "from_capacity_pct": pre.capacity,
        "to_capacity_pct": trans.capacity,
        "immediate_drop_pct": max(0, pre.capacity - trans.capacity),
        "voltage_now_uv": trans.voltage_now,
        "current_now_ua": trans.current_now,
    }
    base_summary["post_unplug"] = {
        "sample_count": len(post),
        "observed_duration_s": round(observed_duration_s, 3),
        "continuous_discharging_s": round(continuous_discharging_s, 3),
        "replugged_before_min_window": replugged_before_min,
        "at_30s": at_30s,
        "at_60s": at_60s,
        "largest_downward_step_30s_pct": step_30,
        "max_drop_from_baseline_30s_pct": drop_30,
        "largest_downward_step_60s_pct": step_60,
        "max_drop_from_baseline_60s_pct": drop_60,
        "largest_downward_step_overall_pct": step_all,
        "max_drop_from_baseline_overall_pct": drop_all,
        "min_capacity_pct": min(post_caps),
        "max_capacity_pct": max(post_caps),
    }
    base_summary["checks"] = {
        "has_baseline": True,
        "transition_detected": True,
        "post_unplug_min_duration_met": post_min_met,
        "continuous_discharging_min_window": cont_met,
        "window_30s_within_1pct": win_30_ok,
        "window_60s_within_1pct": win_60_ok,
        "no_step_gt_1pct": no_step_gt_1,
    }
    base_summary["failure_reasons"] = failure_reasons
    return base_summary


def capture_live(
    *,
    duration_s=DEFAULT_DURATION_S,
    interval_s=DEFAULT_INTERVAL_S,
    timeout_s=None,
    min_post_unplug_s=DEFAULT_MIN_POST_UNPLUG_S,
    battery_dir=BATTERY_SYSFS_DIR,
    progress=False,
    sample_fn=None,
    mono_fn=None,
    wall_fn=None,
    sleep_fn=None,
):
    """Capture bounded read-only battery samples and return summary dict."""
    if sample_fn is None:
        sample_fn = read_battery_sample
    if mono_fn is None:
        mono_fn = time.monotonic
    if wall_fn is None:
        wall_fn = time.time
    if sleep_fn is None:
        sleep_fn = time.sleep
    effective_timeout_s = (
        float(timeout_s)
        if timeout_s is not None
        else float(duration_s) + DEFAULT_TIMEOUT_SLACK_S
    )
    start_mono = float(mono_fn())
    capture_deadline = start_mono + float(duration_s)
    hard_deadline = start_mono + effective_timeout_s
    effective_deadline = min(capture_deadline, hard_deadline)

    stop_state = {"reason": None}

    def _on_signal(signum, _frame):
        if signum == getattr(signal, "SIGALRM", -1):
            stop_state["reason"] = "timeout_reached"
        else:
            stop_state["reason"] = "signal_interrupt"

    prev_sigint = signal.getsignal(signal.SIGINT)
    prev_sigterm = signal.getsignal(signal.SIGTERM)
    has_sigalrm = hasattr(signal, "SIGALRM") and hasattr(signal, "setitimer")
    prev_sigalrm = signal.getsignal(signal.SIGALRM) if has_sigalrm else None

    signal.signal(signal.SIGINT, _on_signal)
    signal.signal(signal.SIGTERM, _on_signal)
    if has_sigalrm:
        signal.signal(signal.SIGALRM, _on_signal)
        signal.setitimer(signal.ITIMER_REAL, max(0.001, effective_timeout_s))

    samples = []
    next_sample_mono = start_mono
    stop_reason = "duration_elapsed"

    try:
        while True:
            if stop_state["reason"] is not None:
                stop_reason = stop_state["reason"]
                break

            now = float(mono_fn())
            if now >= hard_deadline:
                stop_reason = "timeout_reached"
                break
            if now >= capture_deadline and samples:
                stop_reason = "duration_elapsed"
                break

            sample = sample_fn(
                battery_dir=battery_dir,
                clock_mono=mono_fn,
                clock_wall=wall_fn,
            )
            samples.append(sample)

            if progress:
                print(
                    f"[sample {len(samples):03d}] t={sample.mono_s - start_mono:6.2f}s "
                    f"status={sample.status} cap={sample.capacity}% "
                    f"vbat={sample.voltage_now / 1000.0:.1f}mV "
                    f"ibat={sample.current_now / 1000.0:.1f}mA",
                    file=sys.stderr,
                    flush=True,
                )

            while next_sample_mono <= sample.mono_s:
                next_sample_mono += interval_s

            now_after = float(mono_fn())
            if stop_state["reason"] is not None:
                stop_reason = stop_state["reason"]
                break
            if now_after >= hard_deadline:
                stop_reason = "timeout_reached"
                break
            if now_after >= capture_deadline:
                stop_reason = "duration_elapsed"
                break

            sleep_target = min(next_sample_mono, effective_deadline)
            sleep_s = sleep_target - now_after
            if sleep_s > 0:
                sleep_fn(sleep_s)
    finally:
        if has_sigalrm:
            signal.setitimer(signal.ITIMER_REAL, 0.0)
            signal.signal(signal.SIGALRM, prev_sigalrm)
        signal.signal(signal.SIGINT, prev_sigint)
        signal.signal(signal.SIGTERM, prev_sigterm)

    return analyze_samples(
        samples,
        source="live_sysfs",
        duration_limit_s=duration_s,
        interval_s=interval_s,
        timeout_s=effective_timeout_s,
        min_post_unplug_s=min_post_unplug_s,
        stop_reason=stop_reason,
        battery_dir=battery_dir,
    )


def format_human_summary(summary):
    """Format a concise human-readable summary of the unplug analysis."""
    lines = [
        f"Battery unplug logger ({summary['source']}): "
        f"{'PASS' if summary['passed'] else 'FAIL'} "
        f"(physical_unplug_proof={str(summary['physical_unplug_proof']).lower()})",
        f"Samples: {summary['sample_count']} over {summary['elapsed_s']:.2f}s "
        f"(interval={summary['interval_s']:.2f}s, duration={summary['duration_limit_s']:.1f}s, "
        f"timeout={summary['timeout_s']:.1f}s, stop={summary['stop_reason']})",
    ]

    base = summary["baseline"]
    if base["present"]:
        lines.append(
            f"Baseline (pre-unplug, n={base['sample_count']}): "
            f"{base['initial_status']} {base['initial_capacity_pct']}% -> "
            f"{base['pre_unplug_status']} {base['pre_unplug_capacity_pct']}% "
            f"({base['pre_unplug_voltage_now_uv'] / 1000.0:.1f} mV, "
            f"{base['pre_unplug_current_now_ua'] / 1000.0:.1f} mA)"
        )
    else:
        lines.append("Baseline (pre-unplug): NONE")

    trans = summary["transition"]
    if not trans["detected"]:
        lines.append(
            f"Transition to Discharging: NONE ({trans['reason']})"
        )
    else:
        lines.append(
            f"First transition to Discharging: idx={trans['sample_index']} "
            f"at t+{trans['elapsed_from_start_s']:.2f}s ({trans['wall_iso']}), "
            f"{trans['from_status']} {trans['from_capacity_pct']}% -> "
            f"{trans['to_status']} {trans['to_capacity_pct']}% "
            f"({trans['voltage_now_uv'] / 1000.0:.1f} mV, "
            f"{trans['current_now_ua'] / 1000.0:.1f} mA)"
        )
        post = summary["post_unplug"]
        at30 = post["at_30s"]
        at60 = post["at_60s"]
        if at30["reached"]:
            c30 = (
                f"{at30['capacity_pct']}% (dt={at30['actual_dt_s']:.2f}s, "
                f"drop={at30['drop_from_pre_unplug_pct']}%, status={at30['status']})"
            )
        else:
            c30 = "not reached"
        if at60["reached"]:
            c60 = (
                f"{at60['capacity_pct']}% (dt={at60['actual_dt_s']:.2f}s, "
                f"drop={at60['drop_from_pre_unplug_pct']}%, status={at60['status']})"
            )
        else:
            c60 = "not reached"
        lines.append(f"Post-unplug @30s: {c30}; @60s: {c60}")
        lines.append(
            "Largest downward capacity step: "
            f"0-30s={post['largest_downward_step_30s_pct']}% "
            f"(max_drop={post['max_drop_from_baseline_30s_pct']}%), "
            f"0-60s={post['largest_downward_step_60s_pct']}% "
            f"(max_drop={post['max_drop_from_baseline_60s_pct']}%), "
            f"overall={post['largest_downward_step_overall_pct']}% "
            f"(observed={post['observed_duration_s']:.2f}s, "
            f"continuous_discharging={post['continuous_discharging_s']:.2f}s)"
        )

    if summary["failure_reasons"]:
        lines.append("Failures: " + "; ".join(summary["failure_reasons"]))
    return "\n".join(lines)


def build_arg_parser():
    parser = argparse.ArgumentParser(
        description=(
            "Bounded read-only USB unplug capacity-hold logger for Cubot KingKong 11. "
            "Reads only /sys/class/power_supply/battery/{capacity,status,voltage_now,current_now}."
        )
    )
    parser.add_argument(
        "--duration",
        type=float,
        default=DEFAULT_DURATION_S,
        help=f"Bounded capture duration in seconds (default: {DEFAULT_DURATION_S:.0f}).",
    )
    parser.add_argument(
        "--interval",
        type=float,
        default=DEFAULT_INTERVAL_S,
        help=f"Polling interval in seconds (default: {DEFAULT_INTERVAL_S:.0f}).",
    )
    parser.add_argument(
        "--timeout",
        type=float,
        default=None,
        help=(
            "Hard wall-clock timeout in seconds "
            f"(default: duration + {DEFAULT_TIMEOUT_SLACK_S:.0f}s)."
        ),
    )
    parser.add_argument(
        "--min-post-unplug",
        type=float,
        default=DEFAULT_MIN_POST_UNPLUG_S,
        help=(
            "Minimum continuous Discharging duration required after transition in seconds "
            f"(default: {DEFAULT_MIN_POST_UNPLUG_S:.0f})."
        ),
    )
    parser.add_argument(
        "--json",
        action="store_true",
        help="Output only the machine-readable JSON summary on stdout.",
    )
    parser.add_argument(
        "--progress",
        action="store_true",
        help="Print per-sample progress to stderr.",
    )
    return parser


def main(argv=None):
    parser = build_arg_parser()
    args = parser.parse_args(argv)

    if (
        args.duration <= 0
        or args.interval <= 0
        or (args.timeout is not None and args.timeout <= 0)
        or args.min_post_unplug <= 0
    ):
        parser.error("--duration, --interval, --timeout, and --min-post-unplug must be > 0")

    try:
        summary = capture_live(
            duration_s=args.duration,
            interval_s=args.interval,
            timeout_s=args.timeout,
            min_post_unplug_s=args.min_post_unplug,
            progress=args.progress,
        )
    except (OSError, ValueError) as exc:
        err_payload = {
            "schema_version": SCHEMA_VERSION,
            "source": "live_sysfs",
            "physical_unplug_proof": False,
            "passed": False,
            "error": str(exc),
        }
        if args.json:
            print(json.dumps(err_payload, indent=2))
        else:
            print(f"ERROR reading {BATTERY_SYSFS_DIR}: {exc}", file=sys.stderr)
        return 2

    if args.json:
        print(json.dumps(summary, indent=2))
    else:
        print(format_human_summary(summary))
        print()
        print("JSON_SUMMARY=" + json.dumps(summary, separators=(",", ":")))

    return 0 if summary["passed"] else 1


if __name__ == "__main__":
    sys.exit(main())
