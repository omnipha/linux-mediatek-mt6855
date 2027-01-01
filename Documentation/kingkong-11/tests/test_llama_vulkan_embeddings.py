#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Live 20-string accuracy, HWR stability, and CPU/GPU timing benchmark (#122).

Starts isolated CPU and patched Vulkan llama-server instances on loopback
ephemeral ports (does not touch openclaw-gateway.service or openclaw.json),
computes 768-dim embeddings for 20 test strings plus a batch(4) request, checks
cosine similarity (> 0.999 on every string), verifies /proc/pvr/status HWR/CRR/
Server Errors stay flat, and reports CPU vs GPU latency.
"""

from __future__ import annotations

import argparse
import json
import math
import os
import re
import socket
import statistics
import subprocess
import sys
import time
import urllib.request
from pathlib import Path

CPU_BIN = Path("/home/user/.openclaw/tools/llama.cpp/b10809/linux-arm64/llama-server")
VK_BIN = Path("/home/user/.local/opt/llama-cpp-vulkan-b10809/llama-b10809/llama-server")
MODEL = Path("/home/user/.openclaw/models/llama.cpp/hf_ggml-org_embeddinggemma-300m-qat-Q8_0.gguf")
PVR_ROOT = Path("/opt/pvr-ddk-1.15")

PVR_ENV = {
    "PVR_DDK_ROOT": str(PVR_ROOT),
    "LD_LIBRARY_PATH": f"{PVR_ROOT}/shim/glibc-gl:{PVR_ROOT}/shim:{PVR_ROOT}/lib64",
    "VK_ICD_FILENAMES": f"{PVR_ROOT}/shim/pvr_ddk115_icd.json",
}

STRINGS_20 = [
    "hello world test",
    "The quick brown fox jumps over the lazy dog.",
    "MediaTek Dimensity 7025 PowerVR BXM-8-256 GPU compute test.",
    "Linux kernel 7.3.8 running on Cubot KingKong 11 arm64 phone.",
    "EmbeddingGemma 300M Q8_0 quantized local semantic search vector.",
    "How do I configure chrony for NTP time synchronization on Debian?",
    "Vulkan 1.1 requires KHR extension structs for 16-bit storage and fp16.",
    "Disable subgroup arithmetic on Imagination Rogue DDK 1.15 drivers.",
    "Hardware watchdogs reset stalled compute data master jobs after overrun.",
    "Wayland compositor uses GLES2 over dma-buf zero-copy swapchains.",
    "Batteries charge up to 4.45 volts with constant-voltage taper current.",
    "UFS 3.1 internal flash storage provides fast sequential read speeds.",
    "Modem cellular data runs over wwan0 with LTE and 5G EN-DC support.",
    "Bluetooth 5.4 Low Energy scan detects nearby wearable peripherals.",
    "NFC controller replies to NCI 2.0 core reset and init commands.",
    "Rear ultrawide camera uses IMX355 8MP raw Bayer sensor via libcamera.",
    "Front touchscreen driver handles ten concurrent contact slots reliably.",
    "Persistent journald logs retain early kernel boot diagnostics across resets.",
    "Short query",
    "A longer paragraph about on-device memory retrieval: local embedding models convert text chunks into normalized 768-dimensional float vectors so cosine similarity can rank relevant notes without sending private data to any cloud service or remote API endpoint.",
]

BATCH4_INDICES = (1, 5, 9, 19)


def free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return int(s.getsockname()[1])


def read_pvr_status() -> dict[str, int]:
    out: dict[str, int] = {}
    p = Path("/proc/pvr/status")
    if not p.is_file():
        return out
    for line in p.read_text(encoding="utf-8", errors="replace").splitlines():
        m = re.match(r"^(HWR Event Count|CRR Event Count|Server Errors):\s+(\d+)", line)
        if m:
            out[m.group(1)] = int(m.group(2))
    return out


def service_health() -> dict[str, str]:
    res: dict[str, str] = {}
    for unit, scope in (
        ("deck.service", []),
        ("kingkong11-gpu-init.service", []),
        ("chromium-cdp.service", ["--user"]),
        ("openclaw-gateway.service", ["--user"]),
    ):
        r = subprocess.run(
            ["systemctl", *scope, "show", "-p", "ActiveState,MainPID,NRestarts", unit],
            capture_output=True, text=True, timeout=5, stdin=subprocess.DEVNULL,
        )
        kv = dict(line.split("=", 1) for line in r.stdout.strip().splitlines() if "=" in line)
        res[unit] = f"{kv.get('ActiveState', '?')}(pid={kv.get('MainPID', '?')},nr={kv.get('NRestarts', '?')})"
    return res


def cosine(a: list[float], b: list[float]) -> float:
    dot = sum(x * y for x, y in zip(a, b))
    na = math.sqrt(sum(x * x for x in a))
    nb = math.sqrt(sum(x * x for x in b))
    return dot / (na * nb) if (na > 0.0 and nb > 0.0) else 0.0


def run_server(bin_path: Path, extra_env: dict[str, str], threads: int,
               ngl: int, timeout_s: int, extra_args: tuple[str, ...] = (),
               json_log: Path | None = None) -> tuple[list[list[float]], list[float], float, float, dict[str, int]]:
    port = free_port()
    env = {"HOME": os.environ.get("HOME", "/home/user"), "PATH": os.environ.get("PATH", "/usr/bin:/bin")}
    env.update(extra_env)
    cmd = [
        str(bin_path),
        "-m", str(MODEL),
        "--host", "127.0.0.1",
        "--port", str(port),
        "--embeddings",
        "-ngl", str(ngl),
        "-c", "512",
        "-t", str(threads),
        *extra_args,
    ]
    pre = read_pvr_status()
    t_start = time.monotonic()
    stderr_dst = open(json_log, "w", encoding="utf-8") if json_log else subprocess.DEVNULL
    proc = subprocess.Popen(cmd, env=env, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=stderr_dst)
    vecs: list[list[float]] = []
    latencies_ms: list[float] = []
    batch_ms = 0.0
    ready_s = 0.0
    try:
        ready = False
        for _ in range(100):
            try:
                with urllib.request.urlopen(f"http://127.0.0.1:{port}/health", timeout=1) as r:
                    if r.status == 200:
                        ready = True
                        break
            except Exception:
                if proc.poll() is not None:
                    raise RuntimeError(f"{bin_path.name} exited rc={proc.poll()}")
                time.sleep(0.25)
        if not ready:
            raise RuntimeError(f"{bin_path.name} did not become ready")
        ready_s = time.monotonic() - t_start

        for s in STRINGS_20:
            req = urllib.request.Request(
                f"http://127.0.0.1:{port}/v1/embeddings",
                data=json.dumps({"input": s}).encode("utf-8"),
                headers={"Content-Type": "application/json"},
            )
            t0 = time.monotonic()
            with urllib.request.urlopen(req, timeout=timeout_s) as r:
                body = json.loads(r.read().decode("utf-8"))
                latencies_ms.append((time.monotonic() - t0) * 1000.0)
                vecs.append(body["data"][0]["embedding"])

        batch_inputs = [STRINGS_20[i] for i in BATCH4_INDICES]
        req = urllib.request.Request(
            f"http://127.0.0.1:{port}/v1/embeddings",
            data=json.dumps({"input": batch_inputs}).encode("utf-8"),
            headers={"Content-Type": "application/json"},
        )
        t0 = time.monotonic()
        with urllib.request.urlopen(req, timeout=timeout_s) as r:
            body = json.loads(r.read().decode("utf-8"))
            batch_ms = (time.monotonic() - t0) * 1000.0
            if len(body["data"]) != len(batch_inputs):
                raise RuntimeError("batch size mismatch")
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
        if stderr_dst is not subprocess.DEVNULL:
            stderr_dst.close()
    time.sleep(0.3)
    post = read_pvr_status()
    deltas = {k: post.get(k, 0) - pre.get(k, 0) for k in ("HWR Event Count", "CRR Event Count", "Server Errors")}
    return vecs, latencies_ms, batch_ms, ready_s, deltas


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--threads", type=int, default=2)
    ap.add_argument("--timeout", type=int, default=30)
    ap.add_argument("--min-cosine", type=float, default=0.999)
    ap.add_argument("--extra-gpu-env", action="append", default=[], help="KEY=VAL")
    ap.add_argument("--label", default="gpu_pvr_vk11_fixed")
    args = ap.parse_args()

    extra_gpu = dict(PVR_ENV)
    for kv in args.extra_gpu_env:
        k, v = kv.split("=", 1)
        extra_gpu[k] = v

    print("PRE services:", service_health(), flush=True)
    print("PRE pvr:", read_pvr_status(), flush=True)

    cv, cm, cb, cr, cd = run_server(CPU_BIN, {}, args.threads, 0, args.timeout)
    print(f"[cpu_b10809_{args.threads}t_fa_auto] ready={cr:.2f}s cold={cm[0]:.1f}ms warm_med={statistics.median(cm[1:]):.1f}ms "
          f"min={min(cm[1:]):.1f}ms max={max(cm[1:]):.1f}ms batch4={cb:.1f}ms deltas={cd}", flush=True)

    cv_off, cm_off, cb_off, cr_off, cd_off = run_server(CPU_BIN, {}, args.threads, 0, args.timeout, ("-fa", "off"))
    print(f"[cpu_b10809_{args.threads}t_fa_off ] ready={cr_off:.2f}s cold={cm_off[0]:.1f}ms warm_med={statistics.median(cm_off[1:]):.1f}ms "
          f"min={min(cm_off[1:]):.1f}ms max={max(cm_off[1:]):.1f}ms batch4={cb_off:.1f}ms deltas={cd_off}", flush=True)

    gv, gm, gb, gr, gd = run_server(VK_BIN, extra_gpu, args.threads, 99, args.timeout)
    print(f"[{args.label}] ready={gr:.2f}s cold={gm[0]:.1f}ms warm_med={statistics.median(gm[1:]):.1f}ms "
          f"min={min(gm[1:]):.1f}ms max={max(gm[1:]):.1f}ms batch4={gb:.1f}ms deltas={gd}", flush=True)

    cos_auto_list = []
    cos_off_list = []
    mad_off_list = []
    for i, s in enumerate(STRINGS_20):
        c_auto = cosine(cv[i], gv[i])
        c_off = cosine(cv_off[i], gv[i])
        mad_off = max(abs(a - b) for a, b in zip(cv_off[i], gv[i]))
        norm_g = math.sqrt(sum(x * x for x in gv[i]))
        finite = all(math.isfinite(x) for x in gv[i])
        cos_auto_list.append(c_auto)
        cos_off_list.append(c_off)
        mad_off_list.append(mad_off)
        print(f"  [{i:2d}] len={len(s):3d} cpu={cm[i]:6.1f}ms gpu={gm[i]:7.1f}ms "
              f"ratio={gm[i]/cm[i]:5.1f}x cos_auto={c_auto:.6f} cos_fa_off={c_off:.6f} "
              f"mad_off={mad_off:.6f} norm={norm_g:.6f} fin={finite}")

    print(f"SUMMARY(vs cpu fa=auto): cos_min={min(cos_auto_list):.6f} cos_med={statistics.median(cos_auto_list):.6f} "
          f"cos_max={max(cos_auto_list):.6f}")
    print(f"SUMMARY(vs cpu fa=off ): cos_min={min(cos_off_list):.6f} cos_med={statistics.median(cos_off_list):.6f} "
          f"cos_max={max(cos_off_list):.6f} mad_max={max(mad_off_list):.6f} "
          f"warm_ratio={statistics.median(gm[1:])/statistics.median(cm[1:]):.2f}x "
          f"batch4_ratio={gb/cb:.2f}x", flush=True)
    print("POST services:", service_health(), flush=True)
    print("POST pvr:", read_pvr_status(), flush=True)

    ok_hwr = all(v == 0 for v in gd.values())
    ok_cos = min(cos_off_list) > args.min_cosine
    ok_fin = all(all(math.isfinite(x) for x in v) for v in gv)
    if not (ok_hwr and ok_cos and ok_fin):
        print(f"FAIL: ok_hwr={ok_hwr} ok_cos={ok_cos} ok_fin={ok_fin}", file=sys.stderr)
        return 1
    print(f"PASS: 20/20 cosine(vs cpu fa=off) > {args.min_cosine}, HWR/CRR/ServerErrors flat, all finite")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
