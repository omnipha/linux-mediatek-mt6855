#!/usr/bin/env python3
"""Unit tests for hwrng_smoke.py diagnostic helpers."""

from __future__ import annotations

import os
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import hwrng_smoke  # noqa: E402


class TestHwrngSmoke(unittest.TestCase):
    def test_analyze_and_verify_random_sample(self) -> None:
        sample = os.urandom(65536)
        stats = hwrng_smoke.analyze_sample(sample)
        hwrng_smoke.verify_diagnostics(stats)
        self.assertEqual(stats["bytes"], 65536)
        self.assertEqual(stats["unique_blocks16"], 4096)

    def test_reject_all_zero(self) -> None:
        stats = hwrng_smoke.analyze_sample(b"\x00" * 65536)
        with self.assertRaises(AssertionError):
            hwrng_smoke.verify_diagnostics(stats)

    def test_reject_repeating_blocks(self) -> None:
        sample = b"0123456789abcdef" * 4096
        stats = hwrng_smoke.analyze_sample(sample)
        with self.assertRaises(AssertionError):
            hwrng_smoke.verify_diagnostics(stats)

    def test_read_sysfs_state(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            (base / "rng_available").write_text("mtk-sec-rng none\n", encoding="utf-8")
            (base / "rng_current").write_text("mtk-sec-rng\n", encoding="utf-8")
            (base / "rng_quality").write_text("900\n", encoding="utf-8")
            state = hwrng_smoke.read_sysfs_state(tmp)
            self.assertEqual(state["rng_available"], "mtk-sec-rng none")
            self.assertEqual(state["rng_current"], "mtk-sec-rng")
            self.assertEqual(state["rng_quality"], "900")


if __name__ == "__main__":
    unittest.main()
