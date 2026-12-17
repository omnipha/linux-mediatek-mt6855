#!/usr/bin/env python3
"""Bounded smoke and statistical diagnostic test for /dev/hwrng (issue #83)."""

from __future__ import annotations

import argparse
from collections import Counter
import hashlib
import math
import os
from pathlib import Path
import struct
import sys
import time


DEFAULT_DEVICE = "/dev/hwrng"
DEFAULT_SYSFS_DIR = "/sys/devices/virtual/misc/hw_random"
DEFAULT_BYTES = 1024 * 1024


def read_exact(fd: int, size: int) -> bytes:
    """Read exactly ``size`` bytes from raw file descriptor ``fd``."""
    chunks = bytearray()
    while len(chunks) < size:
        data = os.read(fd, size - len(chunks))
        if not data:
            raise EOFError(f"unexpected EOF after {len(chunks)}/{size} bytes")
        chunks.extend(data)
    return bytes(chunks)


def analyze_sample(data: bytes) -> dict[str, float | int | str]:
    """Compute basic non-cryptographic sanity diagnostics over ``data``."""
    total = len(data)
    if total == 0:
        raise ValueError("sample must not be empty")

    nonzero = any(data)
    counts = Counter(data)
    ones = sum(bin(byte).count("1") * count for byte, count in counts.items())
    ones_ratio = ones / (total * 8)

    entropy = -sum(
        (count / total) * math.log2(count / total)
        for count in counts.values()
    )
    expected = total / 256.0
    chi2 = sum(
        ((counts.get(val, 0) - expected) ** 2) / expected
        for val in range(256)
    )

    block16_count = total // 16
    unique_blocks16 = len(
        {data[i * 16:(i + 1) * 16] for i in range(block16_count)}
    )
    word32_count = total // 4
    unique_words32 = len(
        {struct.unpack_from("<I", data, i * 4)[0] for i in range(word32_count)}
    )

    return {
        "bytes": total,
        "nonzero": int(nonzero),
        "sha256_prefix": hashlib.sha256(data).hexdigest()[:16],
        "unique_blocks16": unique_blocks16,
        "blocks16_total": block16_count,
        "unique_words32": unique_words32,
        "words32_total": word32_count,
        "byte_min": min(counts.get(val, 0) for val in range(256)),
        "byte_max": max(counts.get(val, 0) for val in range(256)),
        "ones_ratio": ones_ratio,
        "shannon_entropy": entropy,
        "chi2_df255": chi2,
    }


def verify_diagnostics(stats: dict[str, float | int | str]) -> None:
    """Assert bounded sanity bounds (not cryptographic certification)."""
    if not stats["nonzero"]:
        raise AssertionError("sample is all zero")
    blocks_total = int(stats["blocks16_total"])
    if blocks_total > 0 and int(stats["unique_blocks16"]) != blocks_total:
        raise AssertionError(
            f"repeated 16-byte block: {stats['unique_blocks16']}/{blocks_total}"
        )
    if float(stats["shannon_entropy"]) < 7.9 if int(stats["bytes"]) >= 65536 else False:
        raise AssertionError(
            f"low Shannon entropy: {stats['shannon_entropy']:.4f} bits/byte"
        )
    ones_ratio = float(stats["ones_ratio"])
    if int(stats["bytes"]) >= 65536 and not (0.48 <= ones_ratio <= 0.52):
        raise AssertionError(f"skewed bit ratio: {ones_ratio:.5f}")


def read_sysfs_state(sysfs_dir: str) -> dict[str, str]:
    """Read rng_available, rng_current and rng_quality from sysfs."""
    base = Path(sysfs_dir)
    out = {}
    for name in ("rng_available", "rng_current", "rng_quality"):
        path = base / name
        out[name] = path.read_text(encoding="utf-8").strip() if path.exists() else ""
    return out


def run_smoke(device: str, sysfs_dir: str, total_bytes: int, chunk_size: int) -> int:
    """Run live /dev/hwrng checks."""
    sysfs = read_sysfs_state(sysfs_dir)
    print(
        f"sysfs: available={sysfs['rng_available']!r} "
        f"current={sysfs['rng_current']!r} quality={sysfs['rng_quality']!r}"
    )
    if not sysfs["rng_current"] or sysfs["rng_current"] == "none":
        print("ERROR: no active rng_current provider", file=sys.stderr)
        return 1

    # Distinct 64-byte reads and unaligned short reads
    fd = os.open(device, os.O_RDONLY)
    try:
        s1 = read_exact(fd, 64)
        s2 = read_exact(fd, 64)
        if not any(s1) or not any(s2) or s1 == s2:
            print("ERROR: 64-byte reads failed non-zero/distinct check", file=sys.stderr)
            return 1
        for n in (1, 7, 17, 31):
            short = read_exact(fd, n)
            if len(short) != n:
                print(f"ERROR: short read {n} returned {len(short)}", file=sys.stderr)
                return 1
    finally:
        os.close(fd)

    # Non-blocking read check
    nb_fd = os.open(device, os.O_RDONLY | os.O_NONBLOCK)
    try:
        nb = os.read(nb_fd, 32)
        if len(nb) == 0 or not any(nb):
            print("ERROR: O_NONBLOCK read returned empty/zero", file=sys.stderr)
            return 1
    finally:
        os.close(nb_fd)

    # Main bounded bulk read
    buf = bytearray()
    fd = os.open(device, os.O_RDONLY)
    t0 = time.monotonic()
    try:
        while len(buf) < total_bytes:
            want = min(chunk_size, total_bytes - len(buf))
            chunk = os.read(fd, want)
            if not chunk:
                print(
                    f"ERROR: EOF at {len(buf)}/{total_bytes} bytes",
                    file=sys.stderr,
                )
                return 1
            buf.extend(chunk)
    finally:
        os.close(fd)
    elapsed = time.monotonic() - t0

    stats = analyze_sample(bytes(buf))
    verify_diagnostics(stats)
    rate_kib = (total_bytes / elapsed / 1024.0) if elapsed > 0 else 0.0
    print(
        f"bulk: bytes={stats['bytes']} elapsed={elapsed:.3f}s "
        f"rate={rate_kib:.2f} KiB/s sha256={stats['sha256_prefix']} "
        f"unique16={stats['unique_blocks16']}/{stats['blocks16_total']} "
        f"unique32={stats['unique_words32']}/{stats['words32_total']} "
        f"byte_range=[{stats['byte_min']},{stats['byte_max']}] "
        f"ones={stats['ones_ratio']:.5f} "
        f"entropy={stats['shannon_entropy']:.5f} "
        f"chi2={stats['chi2_df255']:.2f}"
    )
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--device", default=DEFAULT_DEVICE)
    parser.add_argument("--sysfs-dir", default=DEFAULT_SYSFS_DIR)
    parser.add_argument("--bytes", type=int, default=DEFAULT_BYTES)
    parser.add_argument("--chunk-size", type=int, default=65536)
    args = parser.parse_args(argv)
    return run_smoke(args.device, args.sysfs_dir, args.bytes, args.chunk_size)


if __name__ == "__main__":
    sys.exit(main())
