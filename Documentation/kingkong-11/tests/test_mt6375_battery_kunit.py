#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-only
"""Host-side KUnit execution harness for MT6375 capacity state-machine tests.

Compiles and runs the real in-tree drivers/power/supply/mt6375-battery.c
(with -DCONFIG_BATTERY_MT6375_KUNIT_TEST=1, including mt6375-battery-test.c)
against minimal userspace shims (CONFIG_HZ=250) inside a temporary directory.

NOTE: This host harness executes extracted/shimmed state-machine logic in
userspace and is NOT physical hardware proof on MT6375 silicon.
"""

import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.dont_write_bytecode = True

TESTS_DIR = Path(__file__).resolve().parent
REPO_ROOT = TESTS_DIR.parent.parent.parent
SHIMS_DIR = TESTS_DIR / "mt6375_kunit_shims"
RUNNER_C = TESTS_DIR / "mt6375_kunit_runner.c"
DRIVER_C = REPO_ROOT / "drivers/power/supply/mt6375-battery.c"
TEST_C = REPO_ROOT / "drivers/power/supply/mt6375-battery-test.c"


def _find_compiler():
    for cc in ("clang", "gcc"):
        path = shutil.which(cc)
        if path:
            return path
    return None


def _expected_kunit_cases():
    src = TEST_C.read_text(encoding="utf-8")
    return re.findall(r"KUNIT_CASE\(([A-Za-z0-9_]+)\)", src)


class TestMt6375BatteryKunitHost(unittest.TestCase):
    """Compile and execute the 9 in-tree MT6375 KUnit cases on the host."""

    def setUp(self):
        self.cc = _find_compiler()
        if not self.cc:
            self.fail("neither clang nor gcc is available on host PATH")
        self.tmpdir = tempfile.TemporaryDirectory(prefix="kk11-mt6375-kunit-")
        self.addCleanup(self.tmpdir.cleanup)
        self.tmp_path = Path(self.tmpdir.name)

    def _compile_and_run(self, sources, extra_cflags=()):
        bin_path = self.tmp_path / "mt6375_kunit_runner"
        compile_cmd = [
            self.cc,
            "-O2",
            "-Wall",
            "-Werror=implicit-function-declaration",
            "-I",
            str(SHIMS_DIR),
            *extra_cflags,
            *[str(s) for s in sources],
            "-o",
            str(bin_path),
        ]
        comp = subprocess.run(
            compile_cmd,
            stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            timeout=60,
        )
        self.assertEqual(
            comp.returncode,
            0,
            f"compile failed ({self.cc}):\n{comp.stderr}",
        )
        self.assertEqual(comp.stderr.strip(), "", f"unexpected warnings:\n{comp.stderr}")

        run = subprocess.run(
            [str(bin_path)],
            stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            timeout=30,
        )
        return comp, run

    def test_all_nine_in_tree_kunit_cases_pass(self):
        expected_cases = _expected_kunit_cases()
        self.assertEqual(len(expected_cases), 10)
        self.assertIn(
            "mt6375_test_otg_boost_not_online_or_charging",
            expected_cases,
        )

        _, run = self._compile_and_run(
            [DRIVER_C, RUNNER_C],
            extra_cflags=("-DCONFIG_BATTERY_MT6375_KUNIT_TEST=1",),
        )
        self.assertEqual(run.returncode, 0, f"stdout:\n{run.stdout}\nstderr:\n{run.stderr}")
        self.assertIn("NOT hardware proof", run.stdout)
        self.assertIn("ok 1 - mt6375-battery", run.stdout)
        self.assertNotIn("not ok", run.stdout)

        passed_cases = re.findall(r"^\s+ok \d+ - ([A-Za-z0-9_]+)\b", run.stdout, re.M)
        self.assertEqual(passed_cases, expected_cases)
        self.assertIn("# Totals: suites=1 cases=10 assertions=130 failures=0", run.stdout)

    def test_harness_fails_nonzero_on_kunit_expectation_failure(self):
        failing_c = self.tmp_path / "failing_case.c"
        failing_c.write_text(
            "#include <kunit/test.h>\n"
            "static void intentional_fail(struct kunit *test)\n"
            "{\n"
            "\tKUNIT_EXPECT_EQ(test, 1, 2);\n"
            "}\n"
            "static struct kunit_case cases[] = {\n"
            "\tKUNIT_CASE(intentional_fail),\n"
            "\t{}\n"
            "};\n"
            "static struct kunit_suite suite = {\n"
            "\t.name = \"failing-check\",\n"
            "\t.test_cases = cases,\n"
            "};\n"
            "kunit_test_suite(suite);\n",
            encoding="utf-8",
        )
        _, run = self._compile_and_run([failing_c, RUNNER_C])
        self.assertEqual(run.returncode, 1)
        self.assertIn("not ok 1 - intentional_fail", run.stdout)
        self.assertIn("EXPECTATION FAILED: 1 == 2 (1 vs 2)", run.stderr)


if __name__ == "__main__":
    unittest.main()
