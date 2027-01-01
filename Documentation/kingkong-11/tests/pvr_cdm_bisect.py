#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Minimal Vulkan compute (CDM) bisector for PowerVR BXM-8-256 (#122).

Compiles small GLSL compute shaders with glslc, runs each variant in an
isolated subprocess via pvr_cdm_runner, reads /proc/pvr/status before and
after, and aborts the sweep immediately if HWR Event Count increases (unless
--continue-on-hwr is given).
"""

from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

TESTS_DIR = Path(__file__).resolve().parent
RUNNER_SRC = TESTS_DIR / "pvr_cdm_runner.c"
PVR_ROOT = Path("/opt/pvr-ddk-1.15")
PVR_ENV = {
    "PVR_DDK_ROOT": str(PVR_ROOT),
    "LD_LIBRARY_PATH": f"{PVR_ROOT}/shim/glibc-gl:{PVR_ROOT}/shim:{PVR_ROOT}/lib64",
    "VK_ICD_FILENAMES": f"{PVR_ROOT}/shim/pvr_ddk115_icd.json",
}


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


def service_health() -> str:
    parts = []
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
        parts.append(f"{unit}:{kv.get('ActiveState','?')}(pid={kv.get('MainPID','?')},nr={kv.get('NRestarts','?')})")
    return " ".join(parts)


def make_tests() -> list[tuple[str, str, list[str]]]:
    add_body = """
#version 450
layout(local_size_x = {ls}) in;
layout(set = 0, binding = 0) readonly buffer A {{ float a[]; }};
layout(set = 0, binding = 1) readonly buffer B {{ float b[]; }};
layout(set = 0, binding = 2) writeonly buffer C {{ float c[]; }};
void main() {{
    uint i = gl_GlobalInvocationID.x;
    c[i] = a[i] + b[i];
}}
"""
    tests: list[tuple[str, str, list[str]]] = []

    tests.append(("noop_ls1", """
#version 450
layout(local_size_x = 1) in;
void main() {}
""", ["--nbufs", "0", "--mode", "raw"]))

    tests.append(("write42_ls1", """
#version 450
layout(local_size_x = 1) in;
layout(set = 0, binding = 0) writeonly buffer O { uint o[]; };
void main() { o[0] = 42u; }
""", ["--nbufs", "1", "--n", "1", "--mode", "write42"]))

    tests.append(("write42_ls1_direct_hal", """
#version 450
layout(local_size_x = 1) in;
layout(set = 0, binding = 0) writeonly buffer O { uint o[]; };
void main() { o[0] = 42u; }
""", ["--nbufs", "1", "--n", "1", "--mode", "write42", "--direct-hal"]))

    for ls in (1, 8, 16, 32, 64, 128, 256, 512):
        n = max(512, ls)
        gx = n // ls
        tests.append((f"add_f32_ls{ls}", add_body.format(ls=ls),
                      ["--n", str(n), "--gx", str(gx), "--mode", "add"]))

    for mt in (0, 2):
        extra = ["--staging"] if mt == 0 else []
        tests.append((f"add_f32_mem{mt}", add_body.format(ls=64),
                      ["--n", "1024", "--gx", "16", "--mem-type", str(mt), "--mode", "add", *extra]))

    for wmode in ("queue", "device", "timeline"):
        tests.append((f"add_f32_wait_{wmode}", add_body.format(ls=64),
                      ["--n", "512", "--gx", "8", "--wait", wmode, "--mode", "add"]))

    tests.append(("add_f32_q1", add_body.format(ls=64),
                  ["--n", "512", "--gx", "8", "--queue-idx", "1", "--mode", "add"]))

    tests.append(("add_f32_gx1024", add_body.format(ls=64),
                  ["--n", "65536", "--gx", "1024", "--mode", "add"]))

    tests.append(("add_f32_gx16384", add_body.format(ls=64),
                  ["--n", "1048576", "--gx", "16384", "--mode", "add"]))

    tests.append(("add_f32_push16", """
#version 450
layout(local_size_x = 64) in;
layout(push_constant) uniform PC { uint n; uint pad0; float scale; uint pad1; } pc;
layout(set = 0, binding = 0) readonly buffer A { float a[]; };
layout(set = 0, binding = 1) readonly buffer B { float b[]; };
layout(set = 0, binding = 2) writeonly buffer C { float c[]; };
void main() {
    uint i = gl_GlobalInvocationID.x;
    if (i < pc.n) c[i] = (a[i] + b[i]) * pc.scale;
}
""", ["--n", "512", "--gx", "8", "--push-bytes", "16", "--mode", "add"]))

    tests.append(("add_f32_multi16_nobar", add_body.format(ls=64),
                  ["--n", "512", "--gx", "8", "--dispatches", "16", "--mode", "add"]))
    tests.append(("add_f32_multi16_bar", add_body.format(ls=64),
                  ["--n", "512", "--gx", "8", "--dispatches", "16", "--barrier", "--mode", "add"]))
    tests.append(("add_f32_submits32", add_body.format(ls=64),
                  ["--n", "512", "--gx", "8", "--submits", "32", "--mode", "add"]))

    for ssz in (64, 512, 2048, 3584, 4096):
        tests.append((f"shmem_{ssz * 4}B", f"""
#version 450
layout(local_size_x = 64) in;
shared float sh[{ssz}];
layout(set = 0, binding = 0) readonly buffer A {{ float a[]; }};
layout(set = 0, binding = 1) readonly buffer B {{ float b[]; }};
layout(set = 0, binding = 2) writeonly buffer C {{ float c[]; }};
void main() {{
    uint lid = gl_LocalInvocationID.x;
    uint gid = gl_GlobalInvocationID.x;
    sh[lid] = a[gid];
    barrier();
    c[gid] = sh[lid] + b[gid];
}}
""", ["--n", "512", "--gx", "8", "--mode", "add"]))

    tests.append(("shmem_ls128_16KB", """
#version 450
layout(local_size_x = 128) in;
shared float sh[4096];
layout(set = 0, binding = 0) readonly buffer A { float a[]; };
layout(set = 0, binding = 1) readonly buffer B { float b[]; };
layout(set = 0, binding = 2) writeonly buffer C { float c[]; };
void main() {
    uint lid = gl_LocalInvocationID.x;
    uint gid = gl_GlobalInvocationID.x;
    sh[lid] = a[gid];
    barrier();
    c[gid] = sh[lid] + b[gid];
}
""", ["--n", "512", "--gx", "4", "--mode", "add"]))

    tests.append(("sg_basic_ls128", """
#version 450
#extension GL_KHR_shader_subgroup_basic : enable
layout(local_size_x = 128) in;
layout(set = 0, binding = 0) writeonly buffer O { uint o[]; };
void main() {
    uint gid = gl_GlobalInvocationID.x;
    o[gid] = gl_SubgroupSize;
}
""", ["--nbufs", "1", "--n", "128", "--gx", "1", "--mode", "raw"]))

    tests.append(("sg_arith_ls128", """
#version 450
#extension GL_KHR_shader_subgroup_arithmetic : enable
layout(local_size_x = 128) in;
layout(set = 0, binding = 0) writeonly buffer O { uint o[]; };
void main() {
    uint s = subgroupAdd(1u);
    if (gl_LocalInvocationID.x == 0u) o[0] = s;
    else o[gl_LocalInvocationID.x] = s;
}
""", ["--nbufs", "1", "--n", "128", "--gx", "1", "--mode", "raw"]))

    tests.append(("sg_arith_ls64", """
#version 450
#extension GL_KHR_shader_subgroup_arithmetic : enable
layout(local_size_x = 64) in;
layout(set = 0, binding = 0) writeonly buffer O { uint o[]; };
void main() {
    uint s = subgroupAdd(1u);
    o[gl_GlobalInvocationID.x] = s;
}
""", ["--nbufs", "1", "--n", "64", "--gx", "1", "--mode", "raw"]))

    tests.append(("sg_shuffle_ls128", """
#version 450
#extension GL_KHR_shader_subgroup_shuffle : enable
layout(local_size_x = 128) in;
layout(set = 0, binding = 0) writeonly buffer O { uint o[]; };
void main() {
    uint v = subgroupShuffleXor(gl_SubgroupInvocationID, 1u);
    o[gl_GlobalInvocationID.x] = v;
}
""", ["--nbufs", "1", "--n", "128", "--gx", "1", "--mode", "raw"]))

    tests.append(("sg_ballot_ls128", """
#version 450
#extension GL_KHR_shader_subgroup_ballot : enable
layout(local_size_x = 128) in;
layout(set = 0, binding = 0) writeonly buffer O { uint o[]; };
void main() {
    uvec4 b = subgroupBallot(true);
    o[gl_GlobalInvocationID.x] = b.x;
}
""", ["--nbufs", "1", "--n", "128", "--gx", "1", "--mode", "raw"]))

    tests.append(("sg_vote_ls128", """
#version 450
#extension GL_KHR_shader_subgroup_vote : enable
layout(local_size_x = 128) in;
layout(set = 0, binding = 0) writeonly buffer O { uint o[]; };
void main() {
    o[gl_GlobalInvocationID.x] = subgroupAll(true) ? 42u : 0u;
}
""", ["--nbufs", "1", "--n", "128", "--gx", "1", "--mode", "write42"]))

    tests.append(("sg_clustered_ls128", """
#version 450
#extension GL_KHR_shader_subgroup_clustered : enable
layout(local_size_x = 128) in;
layout(set = 0, binding = 0) writeonly buffer O { uint o[]; };
void main() {
    o[gl_GlobalInvocationID.x] = subgroupClusteredAdd(1u, 4u);
}
""", ["--nbufs", "1", "--n", "128", "--gx", "1", "--mode", "raw"]))

    tests.append(("fp16_storage_arith", """
#version 450
#extension GL_EXT_shader_explicit_arithmetic_types_float16 : enable
#extension GL_EXT_shader_16bit_storage : enable
layout(local_size_x = 64) in;
layout(set = 0, binding = 0) readonly buffer A { float a[]; };
layout(set = 0, binding = 1) readonly buffer B { float b[]; };
layout(set = 0, binding = 2) writeonly buffer C { float c[]; };
void main() {
    uint i = gl_GlobalInvocationID.x;
    float16_t x = float16_t(a[i]);
    float16_t y = float16_t(b[i]);
    c[i] = float(x + y);
}
""", ["--n", "512", "--gx", "8", "--feat", "f16", "--feat", "s16", "--mode", "add"]))

    tests.append(("fp16_ssbo_rw", """
#version 450
#extension GL_EXT_shader_explicit_arithmetic_types_float16 : enable
#extension GL_EXT_shader_16bit_storage : enable
layout(local_size_x = 64) in;
layout(set = 0, binding = 0) readonly buffer A { float16_t a[]; };
layout(set = 0, binding = 1) readonly buffer B { float16_t b[]; };
layout(set = 0, binding = 2) writeonly buffer C { float c[]; };
void main() {
    uint i = gl_GlobalInvocationID.x;
    c[i] = float(a[i] + b[i]);
}
""", ["--n", "512", "--gx", "8", "--feat", "f16", "--feat", "s16", "--mode", "raw"]))

    tests.append(("int8_ssbo_rw", """
#version 450
#extension GL_EXT_shader_explicit_arithmetic_types_int8 : enable
#extension GL_EXT_shader_8bit_storage : enable
layout(local_size_x = 64) in;
layout(set = 0, binding = 0) readonly buffer A { int8_t a[]; };
layout(set = 0, binding = 1) writeonly buffer O { uint o[]; };
void main() {
    uint i = gl_GlobalInvocationID.x;
    o[i] = uint(int(a[i]));
}
""", ["--nbufs", "2", "--n", "512", "--gx", "8", "--feat", "i8", "--feat", "s8", "--mode", "raw"]))

    tests.append(("sg_fp16_ext_types", """
#version 450
#extension GL_EXT_shader_explicit_arithmetic_types_float16 : enable
#extension GL_KHR_shader_subgroup_arithmetic : enable
#extension GL_EXT_shader_subgroup_extended_types_float16 : enable
layout(local_size_x = 128) in;
layout(set = 0, binding = 0) writeonly buffer O { uint o[]; };
void main() {
    float16_t s = subgroupAdd(float16_t(1.0));
    o[gl_GlobalInvocationID.x] = uint(float(s));
}
""", ["--nbufs", "1", "--n", "128", "--gx", "1", "--feat", "f16", "--feat", "sg_ext", "--mode", "raw"]))

    tests.append(("add_all_vk11_feats", add_body.format(ls=64),
                  ["--n", "512", "--gx", "8", "--feat", "all_vk11", "--api-ver", "1.2", "--wait", "timeline", "--mode", "add"]))

    tests.append(("add_f32_128MB_buf", add_body.format(ls=64),
                  ["--n", "512", "--gx", "8", "--buf-bytes", str(128 * 1024 * 1024), "--mode", "add"]))

    for ls in (16, 32, 64, 96):
        tests.append((f"sg_partial_add_ls{ls}", f"""
#version 450
#extension GL_KHR_shader_subgroup_arithmetic : enable
layout(local_size_x = {ls}) in;
layout(set = 0, binding = 0) writeonly buffer O {{ uint o[]; }};
void main() {{
    o[gl_GlobalInvocationID.x] = subgroupAdd(1u);
}}
""", ["--nbufs", "1", "--n", str(ls), "--gx", "1", "--mode", "raw"]))

    tests.append(("spin_16M_iters", """
#version 450
layout(local_size_x = 128) in;
layout(push_constant) uniform PC { uint iters; uint pad0; uint pad1; uint pad2; } pc;
layout(set = 0, binding = 0) writeonly buffer O { uint o[]; };
void main() {
    uint x = gl_GlobalInvocationID.x;
    for (uint i = 0u; i < pc.iters; i++) x = x * 1664525u + 1013904223u;
    o[gl_GlobalInvocationID.x] = x;
}
""", ["--nbufs", "1", "--n", "16000000", "--buf-bytes", "512", "--push-bytes", "16", "--mode", "raw"]))

    return tests


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--only", help="regex filter on test name")
    ap.add_argument("--continue-on-hwr", action="store_true")
    ap.add_argument("--timeout", type=int, default=20)
    ap.add_argument("--list", action="store_true")
    args = ap.parse_args()

    tests = make_tests()
    if args.only:
        pat = re.compile(args.only)
        tests = [t for t in tests if pat.search(t[0])]

    if args.list:
        for name, _, _ in tests:
            print(name)
        return 0

    print(f"PRE services: {service_health()}")
    print(f"PRE pvr: {read_pvr_status()}")

    with tempfile.TemporaryDirectory(prefix="pvr-cdm-bisect-") as td:
        runner_bin = Path(td) / "pvr_cdm_runner"
        cc = subprocess.run(
            ["gcc", "-O2", "-Wall", "-Wextra", str(RUNNER_SRC), "-ldl", "-lm", "-o", str(runner_bin)],
            capture_output=True, text=True, timeout=20, stdin=subprocess.DEVNULL,
        )
        if cc.returncode != 0:
            print(cc.stderr, file=sys.stderr)
            return 2

        env = {"HOME": os.environ.get("HOME", "/home/user"), "PATH": os.environ.get("PATH", "/usr/bin:/bin")}
        env.update(PVR_ENV)

        for name, glsl, extra in tests:
            comp = Path(td) / f"{name}.comp"
            spv = Path(td) / f"{name}.spv"
            comp.write_text(glsl.lstrip(), encoding="utf-8")
            gc = subprocess.run(
                ["glslc", "--target-env=vulkan1.1", "-fshader-stage=compute", str(comp), "-o", str(spv)],
                capture_output=True, text=True, timeout=15, stdin=subprocess.DEVNULL,
            )
            if gc.returncode != 0:
                print(f"[{name}] COMPILE_FAIL: {gc.stderr.strip()}")
                continue

            pre = read_pvr_status()
            try:
                r = subprocess.run(
                    [str(runner_bin), "--spv", str(spv), *extra],
                    env=env, capture_output=True, text=True,
                    timeout=args.timeout, stdin=subprocess.DEVNULL,
                )
                rc = r.returncode
                out = (r.stdout.strip() + (" | ERR: " + r.stderr.strip() if r.stderr.strip() else ""))
            except subprocess.TimeoutExpired:
                rc = -99
                out = "TIMEOUT"

            post = read_pvr_status()
            dhwr = post.get("HWR Event Count", 0) - pre.get("HWR Event Count", 0)
            dcrr = post.get("CRR Event Count", 0) - pre.get("CRR Event Count", 0)
            derr = post.get("Server Errors", 0) - pre.get("Server Errors", 0)
            flag = "HWR!" if (dhwr or dcrr or derr) else ("OK" if rc == 0 else f"RC={rc}")
            print(f"[{name:24s}] {flag:6s} dHWR={dhwr} dCRR={dcrr} dERR={derr} {out}", flush=True)
            if (dhwr or dcrr or derr) and not args.continue_on_hwr:
                print(f"STOP on HWR at {name}", flush=True)
                print(f"POST services: {service_health()}", flush=True)
                return 3

    print(f"POST services: {service_health()}")
    print(f"POST pvr: {read_pvr_status()}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
