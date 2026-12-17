#!/usr/bin/python3
# SPDX-License-Identifier: BSD-3-Clause
"""Bounded read-only USB host-attachment observer for Cubot KingKong 11 (#79).

Polls read-only system state while waiting for or observing a physical USB host:
  - /sys/class/udc/*/state (O_RDONLY)
  - /sys/class/net/usb0/operstate (O_RDONLY)
  - serial-getty@ttyGS0.service via `systemctl show` + /proc/<MainPID>/{comm,cmdline}
  - lock table via `lslocks --json` (checking for /dev/console locks / PID 1 blocker)

Strictly read-only and bounded by --duration, --interval, and hard --timeout.
Never writes sysfs, changes USB role, restarts services, opens or locks
/dev/console, or attempts SSH itself.

NOTE: Synthetic unit tests validate state parsing, transition detection, and
bounded execution ONLY and NEVER constitute physical USB host proof.
"""

import argparse
import dataclasses
import datetime
import glob
import json
import os
import signal
import subprocess
import sys
import time
from pathlib import Path

sys.dont_write_bytecode = True

SCHEMA_VERSION = 1
UDC_GLOB = "/sys/class/udc/*/state"
USB0_OPERSTATE_PATH = Path("/sys/class/net/usb0/operstate")
TTYGS0_SERVICE = "serial-getty@ttyGS0.service"
PROC_ROOT = Path("/proc")
CONSOLE_PATH = "/dev/console"

DEFAULT_DURATION_S = 30.0
DEFAULT_INTERVAL_S = 1.0
DEFAULT_TIMEOUT_SLACK_S = 15.0
DEFAULT_SUBPROCESS_TIMEOUT_S = 5.0


@dataclasses.dataclass(frozen=True)
class HostAttachSample:
    """Single read-only snapshot of UDC, usb0, ttyGS0 service, and console locks."""

    mono_s: float
    wall_s: float
    wall_iso: str
    udc_states: dict
    udc_configured: bool
    usb0_operstate: str
    service: dict
    locks: dict


def format_wall_iso(wall_s):
    """Format a UTC wall-clock epoch timestamp in ISO-8601."""
    dt = datetime.datetime.fromtimestamp(wall_s, tz=datetime.timezone.utc)
    return dt.isoformat(timespec="milliseconds")


def _read_bytes_readonly(path, max_bytes=4096):
    """Read a file strictly with O_RDONLY without writing or locking."""
    fd = os.open(str(path), os.O_RDONLY)
    try:
        chunks = []
        total = 0
        while total < max_bytes:
            chunk = os.read(fd, min(512, max_bytes - total))
            if not chunk:
                break
            chunks.append(chunk)
            total += len(chunk)
        return b"".join(chunks)
    finally:
        os.close(fd)


def _read_text_readonly(path):
    """Read stripped UTF-8 text strictly with O_RDONLY."""
    return _read_bytes_readonly(path).decode("utf-8", errors="replace").strip()


def read_udc_states(udc_glob=UDC_GLOB):
    """Read all /sys/class/udc/*/state files strictly read-only."""
    paths = sorted(glob.glob(str(udc_glob)))
    if not paths:
        raise FileNotFoundError(f"no UDC state files matching {udc_glob}")

    states = {}
    for path in paths:
        udc_name = Path(path).parent.name
        states[udc_name] = _read_text_readonly(path)
    return states


def read_usb0_operstate(operstate_path=USB0_OPERSTATE_PATH):
    """Read /sys/class/net/usb0/operstate strictly read-only."""
    try:
        state = _read_text_readonly(operstate_path)
        return state or "unknown"
    except FileNotFoundError:
        return "missing"


def _read_proc_comm_cmdline(proc_root, main_pid):
    """Read /proc/<pid>/{comm,cmdline} strictly read-only."""
    if not main_pid or main_pid <= 0:
        return "", []

    pid_dir = Path(proc_root) / str(main_pid)
    comm = ""
    cmdline = []
    try:
        comm = _read_text_readonly(pid_dir / "comm")
    except OSError:
        comm = ""
    try:
        raw_cmd = _read_bytes_readonly(pid_dir / "cmdline")
        cmdline = [
            part.decode("utf-8", errors="replace")
            for part in raw_cmd.split(b"\x00")
            if part
        ]
    except OSError:
        cmdline = []
    return comm, cmdline


def classify_service_phase(active_state, sub_state, main_pid, comm, cmdline_args):
    """Classify serial-getty@ttyGS0.service into waiting_helper, configured_agetty, or other."""
    if active_state in ("inactive", "deactivating"):
        return "inactive"
    if active_state == "failed":
        return "failed"
    if active_state == "activating":
        return "activating"
    if active_state != "active" or sub_state != "running" or main_pid <= 0:
        return "other"

    cmdline_str = " ".join(cmdline_args)
    if "kingkong-11-ttygs0-getty" in cmdline_str or comm.startswith("kingkong-11-tty"):
        return "waiting_helper"

    is_agetty_proc = comm == "agetty" or any(
        os.path.basename(arg) == "agetty" for arg in cmdline_args
    )
    targets_ttygs0 = (not cmdline_args) or any(
        arg == "ttyGS0" or arg.endswith("/ttyGS0") for arg in cmdline_args
    )
    if is_agetty_proc and targets_ttygs0:
        return "configured_agetty"

    return "other_process"


def parse_systemctl_show(output_text, *, service_name=TTYGS0_SERVICE, proc_root=PROC_ROOT):
    """Parse `systemctl show` key=value output and inspect MainPID proc metadata."""
    props = {}
    for line in output_text.splitlines():
        if "=" not in line:
            continue
        key, val = line.split("=", 1)
        props[key.strip()] = val.strip()

    active_state = props.get("ActiveState", "unknown")
    sub_state = props.get("SubState", "unknown")
    try:
        main_pid = int(props.get("MainPID", "0") or 0)
    except ValueError:
        main_pid = 0
    try:
        n_restarts = int(props.get("NRestarts", "0") or 0)
    except ValueError:
        n_restarts = 0

    comm, cmdline = _read_proc_comm_cmdline(proc_root, main_pid)
    phase = classify_service_phase(active_state, sub_state, main_pid, comm, cmdline)

    return {
        "service": service_name,
        "active_state": active_state,
        "sub_state": sub_state,
        "main_pid": main_pid,
        "n_restarts": n_restarts,
        "comm": comm,
        "cmdline": cmdline,
        "phase": phase,
    }


def read_service_state(
    service_name=TTYGS0_SERVICE,
    *,
    proc_root=PROC_ROOT,
    timeout_s=DEFAULT_SUBPROCESS_TIMEOUT_S,
    run_fn=subprocess.run,
):
    """Read serial-getty@ttyGS0.service state strictly read-only via systemctl show."""
    proc = run_fn(
        [
            "systemctl",
            "show",
            service_name,
            "--property=ActiveState,SubState,MainPID,NRestarts",
            "--no-pager",
        ],
        capture_output=True,
        text=True,
        timeout=timeout_s,
        stdin=subprocess.DEVNULL,
        check=False,
    )
    if proc.returncode != 0:
        detail = (proc.stderr or proc.stdout or "").strip()
        raise RuntimeError(
            f"systemctl show {service_name} failed (rc={proc.returncode}): {detail}"
        )
    return parse_systemctl_show(
        proc.stdout, service_name=service_name, proc_root=proc_root
    )


def _to_int_or_none(val):
    if val is None or val == "":
        return None
    try:
        return int(val)
    except (TypeError, ValueError):
        return None


def parse_lslocks_json(output_text, *, console_path=CONSOLE_PATH):
    """Parse `lslocks --json` output and inspect /dev/console lock/blocker entries."""
    payload = json.loads(output_text)
    if not isinstance(payload, dict):
        raise ValueError("lslocks JSON root must be an object")

    raw_locks = payload.get("locks")
    if raw_locks is None:
        raw_locks = []
    if not isinstance(raw_locks, list):
        raise ValueError("lslocks JSON 'locks' must be a list")

    console_locks = []
    pid1_console_flock_blocked = False
    console_flock_held = False

    for entry in raw_locks:
        if not isinstance(entry, dict):
            continue
        if entry.get("path") != console_path:
            continue

        pid = _to_int_or_none(entry.get("pid"))
        blocker_raw = entry.get("blocker")
        blocker = _to_int_or_none(blocker_raw)
        if blocker is None and blocker_raw not in (None, ""):
            blocker = str(blocker_raw)

        lock_type = str(entry.get("type") or "")
        mode = str(entry.get("mode") or "")
        normalized = {
            "command": str(entry.get("command") or ""),
            "pid": pid,
            "type": lock_type,
            "mode": mode,
            "mandatory": bool(entry.get("m", False)),
            "path": console_path,
            "blocker": blocker,
        }
        console_locks.append(normalized)

        if lock_type.upper() == "FLOCK":
            console_flock_held = True
        if pid == 1 or blocker is not None or "*" in mode:
            pid1_console_flock_blocked = True

    return {
        "console_locks": console_locks,
        "console_flock_count": len(console_locks),
        "console_flock_held": console_flock_held,
        "pid1_console_flock_blocked": pid1_console_flock_blocked,
    }


def read_console_locks(
    *,
    timeout_s=DEFAULT_SUBPROCESS_TIMEOUT_S,
    run_fn=subprocess.run,
):
    """Read lock table strictly read-only via `lslocks --json`."""
    proc = run_fn(
        [
            "lslocks",
            "--json",
            "-o",
            "COMMAND,PID,TYPE,MODE,M,PATH,BLOCKER",
        ],
        capture_output=True,
        text=True,
        timeout=timeout_s,
        stdin=subprocess.DEVNULL,
        check=False,
    )
    if proc.returncode != 0:
        detail = (proc.stderr or proc.stdout or "").strip()
        raise RuntimeError(f"lslocks failed (rc={proc.returncode}): {detail}")
    return parse_lslocks_json(proc.stdout)


def read_host_attach_sample(
    *,
    udc_glob=UDC_GLOB,
    usb0_operstate_path=USB0_OPERSTATE_PATH,
    service_name=TTYGS0_SERVICE,
    proc_root=PROC_ROOT,
    subprocess_timeout_s=DEFAULT_SUBPROCESS_TIMEOUT_S,
    run_fn=subprocess.run,
    clock_mono=None,
    clock_wall=None,
):
    """Collect one read-only snapshot across UDC, usb0, ttyGS0 service, and locks."""
    if clock_mono is None:
        clock_mono = time.monotonic
    if clock_wall is None:
        clock_wall = time.time

    udc_states = read_udc_states(udc_glob=udc_glob)
    udc_configured = any(state == "configured" for state in udc_states.values())
    usb0_operstate = read_usb0_operstate(operstate_path=usb0_operstate_path)
    service = read_service_state(
        service_name=service_name,
        proc_root=proc_root,
        timeout_s=subprocess_timeout_s,
        run_fn=run_fn,
    )
    locks = read_console_locks(
        timeout_s=subprocess_timeout_s,
        run_fn=run_fn,
    )

    mono_s = float(clock_mono())
    wall_s = float(clock_wall())
    return HostAttachSample(
        mono_s=mono_s,
        wall_s=wall_s,
        wall_iso=format_wall_iso(wall_s),
        udc_states=udc_states,
        udc_configured=udc_configured,
        usb0_operstate=usb0_operstate,
        service=service,
        locks=locks,
    )


def _ordered_unique(items):
    seen = []
    for item in items:
        if item not in seen:
            seen.append(item)
    return seen


def _sample_digest(sample):
    if sample is None:
        return None
    return {
        "mono_s": round(sample.mono_s, 6),
        "wall_iso": sample.wall_iso,
        "udc_states": dict(sample.udc_states),
        "udc_configured": sample.udc_configured,
        "usb0_operstate": sample.usb0_operstate,
        "service_phase": sample.service["phase"],
        "service_active_state": sample.service["active_state"],
        "service_sub_state": sample.service["sub_state"],
        "service_main_pid": sample.service["main_pid"],
        "service_n_restarts": sample.service["n_restarts"],
        "service_comm": sample.service["comm"],
        "console_flock_count": sample.locks["console_flock_count"],
        "pid1_console_flock_blocked": sample.locks["pid1_console_flock_blocked"],
    }


def analyze_samples(
    samples,
    *,
    source="live_system",
    duration_limit_s=DEFAULT_DURATION_S,
    interval_s=DEFAULT_INTERVAL_S,
    timeout_s=None,
    require_transition=False,
    stop_reason="completed",
):
    """Analyze recorded HostAttachSample sequence for #79 host-attachment checks."""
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

    udc_states_observed = _ordered_unique(
        state for s in samples for state in s.udc_states.values()
    )
    usb0_operstates_observed = _ordered_unique(s.usb0_operstate for s in samples)
    service_phases_observed = _ordered_unique(s.service["phase"] for s in samples)

    first_configured_idx = None
    for idx, s in enumerate(samples):
        if s.udc_configured:
            first_configured_idx = idx
            break

    udc_configured_observed = first_configured_idx is not None
    usb0_up_observed = any(s.usb0_operstate == "up" for s in samples)
    usb0_up_while_configured = any(
        s.udc_configured and s.usb0_operstate == "up" for s in samples
    )
    service_waiting_helper_observed = any(
        s.service["phase"] == "waiting_helper" for s in samples
    )
    service_configured_agetty_observed = any(
        s.service["phase"] == "configured_agetty" for s in samples
    )
    service_configured_agetty_while_configured = any(
        s.udc_configured and s.service["phase"] == "configured_agetty"
        for s in samples
    )

    waiting_idx = None
    transition_idx = None
    for idx, s in enumerate(samples):
        phase = s.service["phase"]
        if phase == "waiting_helper" and waiting_idx is None:
            waiting_idx = idx
        elif phase == "configured_agetty" and waiting_idx is not None:
            transition_idx = idx
            break

    if transition_idx is not None:
        from_sample = samples[waiting_idx]
        to_sample = samples[transition_idx]
        service_transition = {
            "detected": True,
            "reason": "waiting_helper_to_configured_agetty",
            "from_phase": "waiting_helper",
            "to_phase": "configured_agetty",
            "from_sample_index": waiting_idx,
            "to_sample_index": transition_idx,
            "from_main_pid": from_sample.service["main_pid"],
            "to_main_pid": to_sample.service["main_pid"],
            "elapsed_from_start_s": round(
                to_sample.mono_s - samples[0].mono_s, 3
            ),
            "wall_iso": to_sample.wall_iso,
        }
    else:
        if not samples:
            reason = "insufficient_samples"
        elif service_configured_agetty_observed:
            reason = "started_already_configured_agetty"
        else:
            reason = "never_reached_configured_agetty"
        service_transition = {
            "detected": False,
            "reason": reason,
            "from_phase": None,
            "to_phase": None,
            "from_sample_index": None,
            "to_sample_index": None,
            "from_main_pid": None,
            "to_main_pid": None,
            "elapsed_from_start_s": None,
            "wall_iso": None,
        }

    pid1_console_flock_blocked_ever = any(
        s.locks["pid1_console_flock_blocked"] for s in samples
    )
    console_flock_held_ever = any(
        s.locks["console_flock_held"] for s in samples
    )
    max_console_flock_count = max(
        (s.locks["console_flock_count"] for s in samples),
        default=0,
    )
    console_locks_seen = []
    seen_lock_keys = set()
    for s in samples:
        for lk in s.locks["console_locks"]:
            key = (
                lk["command"],
                lk["pid"],
                lk["type"],
                lk["mode"],
                lk["path"],
                lk["blocker"],
            )
            if key not in seen_lock_keys:
                seen_lock_keys.add(key)
                console_locks_seen.append(lk)

    failure_reasons = []
    if not samples:
        failure_reasons.append("no samples recorded")
    if not udc_configured_observed:
        failure_reasons.append(
            "no host attachment was observed (UDC never became configured)"
        )
    else:
        if not usb0_up_while_configured:
            failure_reasons.append(
                "usb0 operational state never reached 'up' while UDC was configured"
            )
        if not service_configured_agetty_while_configured:
            failure_reasons.append(
                "serial-getty@ttyGS0.service never reached configured ttyGS0 agetty while UDC was configured"
            )
        if require_transition and not service_transition["detected"]:
            failure_reasons.append(
                "serial-getty@ttyGS0.service transition from waiting helper to configured ttyGS0 agetty was not observed during this run"
            )
    if pid1_console_flock_blocked_ever:
        failure_reasons.append(
            "lslocks observed /dev/console flock held or blocked involving PID 1"
        )

    checks = {
        "samples_recorded": len(samples) > 0,
        "udc_configured_observed": udc_configured_observed,
        "usb0_up_while_configured": usb0_up_while_configured,
        "service_configured_agetty_observed": service_configured_agetty_observed,
        "service_configured_agetty_while_configured": service_configured_agetty_while_configured,
        "service_transition_observed": service_transition["detected"],
        "no_pid1_console_flock_blocked": not pid1_console_flock_blocked_ever,
        "require_transition_satisfied": (
            (not require_transition) or service_transition["detected"]
        ),
    }

    passed = len(failure_reasons) == 0
    physical_host_proof = bool(passed and source == "live_system")

    return {
        "schema_version": SCHEMA_VERSION,
        "source": source,
        "passed": passed,
        "host_attachment_observed": udc_configured_observed,
        "physical_host_proof": physical_host_proof,
        "ssh_tested": False,
        "ssh_note": (
            "Read-only observer never attempts SSH itself; owner must verify "
            "usb0 CDC-ECM SSH from the attached USB host."
        ),
        "sample_count": len(samples),
        "elapsed_s": elapsed_s,
        "duration_limit_s": float(duration_limit_s),
        "interval_s": float(interval_s),
        "timeout_s": effective_timeout_s,
        "require_transition": bool(require_transition),
        "stop_reason": stop_reason,
        "udc": {
            "configured_observed": udc_configured_observed,
            "states_observed": udc_states_observed,
            "first_configured_sample_index": first_configured_idx,
            "first_configured_elapsed_s": (
                round(samples[first_configured_idx].mono_s - samples[0].mono_s, 3)
                if first_configured_idx is not None
                else None
            ),
            "first_configured_wall_iso": (
                samples[first_configured_idx].wall_iso
                if first_configured_idx is not None
                else None
            ),
        },
        "usb0": {
            "operstates_observed": usb0_operstates_observed,
            "up_observed": usb0_up_observed,
            "up_while_configured": usb0_up_while_configured,
        },
        "service": {
            "name": TTYGS0_SERVICE,
            "phases_observed": service_phases_observed,
            "waiting_helper_observed": service_waiting_helper_observed,
            "configured_agetty_observed": service_configured_agetty_observed,
            "configured_agetty_while_configured": service_configured_agetty_while_configured,
            "transition": service_transition,
        },
        "locks": {
            "max_console_flock_count": max_console_flock_count,
            "console_flock_held_ever": console_flock_held_ever,
            "pid1_console_flock_blocked_ever": pid1_console_flock_blocked_ever,
            "console_locks_seen": console_locks_seen,
        },
        "initial_sample": _sample_digest(samples[0] if samples else None),
        "final_sample": _sample_digest(samples[-1] if samples else None),
        "checks": checks,
        "failure_reasons": failure_reasons,
    }


def _sample_satisfies_early_pass(sample, seen_waiting_helper, require_transition):
    if not sample.udc_configured:
        return False
    if sample.usb0_operstate != "up":
        return False
    if sample.service["phase"] != "configured_agetty":
        return False
    if sample.locks["pid1_console_flock_blocked"]:
        return False
    if require_transition and not seen_waiting_helper:
        return False
    return True


def capture_live(
    *,
    duration_s=DEFAULT_DURATION_S,
    interval_s=DEFAULT_INTERVAL_S,
    timeout_s=None,
    require_transition=False,
    stop_on_pass=False,
    progress=False,
    udc_glob=UDC_GLOB,
    usb0_operstate_path=USB0_OPERSTATE_PATH,
    service_name=TTYGS0_SERVICE,
    proc_root=PROC_ROOT,
    sample_fn=None,
    mono_fn=None,
    wall_fn=None,
    sleep_fn=None,
):
    """Run bounded read-only observation loop up to duration_s and hard timeout_s."""
    if sample_fn is None:
        sample_fn = read_host_attach_sample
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

    stop_state = {"reason": None}

    def _on_signal(signum, _frame):
        if signum == signal.SIGALRM:
            stop_state["reason"] = "timeout_reached"
        elif signum == signal.SIGINT:
            stop_state["reason"] = "sigint"
        elif signum == signal.SIGTERM:
            stop_state["reason"] = "sigterm"
        else:
            stop_state["reason"] = f"signal_{signum}"

    prev_sigint = signal.signal(signal.SIGINT, _on_signal)
    prev_sigterm = signal.signal(signal.SIGTERM, _on_signal)
    has_sigalrm = (
        sleep_fn is time.sleep
        and hasattr(signal, "SIGALRM")
        and hasattr(signal, "setitimer")
    )
    prev_sigalrm = None
    if has_sigalrm:
        prev_sigalrm = signal.signal(signal.SIGALRM, _on_signal)
        signal.setitimer(signal.ITIMER_REAL, effective_timeout_s)

    samples = []
    seen_waiting_helper = False
    stop_reason = "duration_elapsed"

    try:
        start_mono = float(mono_fn())
        capture_deadline = start_mono + float(duration_s)
        hard_deadline = start_mono + effective_timeout_s
        effective_deadline = min(capture_deadline, hard_deadline)
        next_sample_mono = start_mono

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

            remaining_s = max(0.2, hard_deadline - now)
            subproc_timeout = min(DEFAULT_SUBPROCESS_TIMEOUT_S, remaining_s)
            try:
                sample = sample_fn(
                    udc_glob=udc_glob,
                    usb0_operstate_path=usb0_operstate_path,
                    service_name=service_name,
                    proc_root=proc_root,
                    subprocess_timeout_s=subproc_timeout,
                    clock_mono=mono_fn,
                    clock_wall=wall_fn,
                )
            except subprocess.TimeoutExpired:
                if samples:
                    stop_reason = "timeout_reached"
                    break
                raise

            samples.append(sample)
            if sample.service["phase"] == "waiting_helper":
                seen_waiting_helper = True

            if progress:
                udc_desc = ",".join(
                    f"{k}={v}" for k, v in sorted(sample.udc_states.items())
                )
                print(
                    f"[sample {len(samples):03d}] t={sample.mono_s - start_mono:6.2f}s "
                    f"udc=({udc_desc}) usb0={sample.usb0_operstate} "
                    f"svc={sample.service['phase']}(pid={sample.service['main_pid']}) "
                    f"console_locks={sample.locks['console_flock_count']} "
                    f"pid1_blocked={sample.locks['pid1_console_flock_blocked']}",
                    file=sys.stderr,
                    flush=True,
                )

            if stop_on_pass and _sample_satisfies_early_pass(
                sample, seen_waiting_helper, require_transition
            ):
                stop_reason = "passed_early"
                break

            while next_sample_mono <= sample.mono_s:
                next_sample_mono += float(interval_s)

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
        source="live_system",
        duration_limit_s=duration_s,
        interval_s=interval_s,
        timeout_s=effective_timeout_s,
        require_transition=require_transition,
        stop_reason=stop_reason,
    )


def format_human_summary(summary):
    """Format a concise human-readable summary of the host-attachment observation."""
    lines = [
        f"USB host-attach logger ({summary['source']}): "
        f"{'PASS' if summary['passed'] else 'FAIL'} "
        f"(host_attachment_observed={str(summary['host_attachment_observed']).lower()}, "
        f"physical_host_proof={str(summary['physical_host_proof']).lower()})",
        f"Samples: {summary['sample_count']} over {summary['elapsed_s']:.2f}s "
        f"(interval={summary['interval_s']:.2f}s, duration={summary['duration_limit_s']:.1f}s, "
        f"timeout={summary['timeout_s']:.1f}s, stop={summary['stop_reason']})",
    ]

    udc = summary["udc"]
    if not udc["configured_observed"]:
        lines.append(
            "Host attachment: NONE — no host attachment was observed "
            f"(UDC states={udc['states_observed']})"
        )
    else:
        lines.append(
            f"UDC configured: YES (first at idx={udc['first_configured_sample_index']}, "
            f"t+{udc['first_configured_elapsed_s']:.2f}s, {udc['first_configured_wall_iso']}, "
            f"states={udc['states_observed']})"
        )

    usb0 = summary["usb0"]
    lines.append(
        f"usb0 operstate: observed={usb0['operstates_observed']}, "
        f"up_while_configured={str(usb0['up_while_configured']).lower()}"
    )

    svc = summary["service"]
    trans = svc["transition"]
    if trans["detected"]:
        trans_desc = (
            f"DETECTED ({trans['from_phase']} -> {trans['to_phase']} at "
            f"t+{trans['elapsed_from_start_s']:.2f}s, pid {trans['from_main_pid']} -> {trans['to_main_pid']})"
        )
    else:
        trans_desc = f"NONE ({trans['reason']})"
    lines.append(
        f"{svc['name']}: phases={svc['phases_observed']}, "
        f"configured_agetty_while_configured={str(svc['configured_agetty_while_configured']).lower()}, "
        f"transition={trans_desc}"
    )

    locks = summary["locks"]
    lines.append(
        f"lslocks /dev/console: max_count={locks['max_console_flock_count']}, "
        f"pid1_flock_blocked={str(locks['pid1_console_flock_blocked_ever']).lower()}"
    )
    lines.append(f"SSH note: {summary['ssh_note']}")

    if summary["failure_reasons"]:
        lines.append("Failures: " + "; ".join(summary["failure_reasons"]))
    return "\n".join(lines)


def build_arg_parser():
    parser = argparse.ArgumentParser(
        description=(
            "Bounded read-only USB host-attachment observer for Cubot KingKong 11 (#79). "
            "Reads UDC state, usb0 operstate, serial-getty@ttyGS0.service, and lslocks only."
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
        "--require-transition",
        action="store_true",
        help="Require observing waiting_helper -> configured_agetty transition during this run.",
    )
    parser.add_argument(
        "--stop-on-pass",
        action="store_true",
        help="Exit early as soon as all pass checks succeed on a sample.",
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
    ):
        parser.error("--duration, --interval, and --timeout must be > 0")

    try:
        summary = capture_live(
            duration_s=args.duration,
            interval_s=args.interval,
            timeout_s=args.timeout,
            require_transition=args.require_transition,
            stop_on_pass=args.stop_on_pass,
            progress=args.progress,
        )
    except (OSError, ValueError, RuntimeError, subprocess.TimeoutExpired) as exc:
        err_payload = {
            "schema_version": SCHEMA_VERSION,
            "source": "live_system",
            "host_attachment_observed": False,
            "physical_host_proof": False,
            "ssh_tested": False,
            "passed": False,
            "error": str(exc),
        }
        if args.json:
            print(json.dumps(err_payload, indent=2))
        else:
            print(f"ERROR observing USB host attachment: {exc}", file=sys.stderr)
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
