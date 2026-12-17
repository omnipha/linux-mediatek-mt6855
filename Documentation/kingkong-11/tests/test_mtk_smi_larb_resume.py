#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-only
"""Regression tests for the mtk_smi_larb_resume() / bind ordering fix (#81).

1. Static source check on drivers/memory/mtk-smi.c verifying that:
   - mtk_smi_larb_resume() enables clocks and sleep-control wakeup, records
     config_pending when larb->mmu is NULL without returning an error or calling
     config_port(), and cleans up clocks if config_port() fails;
   - mtk_smi_larb_bind() and mtk_smi_larb_unbind() explicitly manage
     larb->mmu ownership and bind-while-active configures ports once.
2. Host-side userspace C harness that extracts the real structs and functions
   (mtk_smi_larb_bind, mtk_smi_larb_unbind,
   mtk_smi_larb_config_port_gen2_general, mtk_smi_larb_resume,
   mtk_smi_larb_suspend) from drivers/memory/mtk-smi.c, compiles them with
   minimal shims, and proves all three states:
   - unbound resume performs no MMU dereference and enables clocks/sleep-ctrl;
   - bind-while-active configures ports once;
   - later normal resume configures ports once (plus bind-while-suspended and
     error-path clock cleanup / bind rollback).

NOTE: Host-side verification only; not silicon boot/camera proof.
"""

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
MTK_SMI_C = REPO_ROOT / "drivers/memory/mtk-smi.c"


def _find_compiler():
    for cc in ("clang", "gcc"):
        path = shutil.which(cc)
        if path:
            return path
    return None


def _extract_c_block(src: str, signature_regex: str) -> str:
    """Extract a balanced-brace C block (struct/enum/function) from src."""
    match = re.search(signature_regex, src, re.M)
    if not match:
        raise AssertionError(f"Could not locate pattern: {signature_regex}")
    start = match.start()
    brace_open = src.find("{", match.end() - 1)
    if brace_open == -1:
        raise AssertionError(f"Missing opening brace for: {signature_regex}")

    depth = 0
    i = brace_open
    n = len(src)
    while i < n:
        ch = src[i]
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                end = i + 1
                while end < n and src[end] in " \t":
                    end += 1
                if end < n and src[end] == ";":
                    end += 1
                return src[start:end]
        i += 1
    raise AssertionError(f"Unbalanced braces for: {signature_regex}")


class TestMtkSmiLarbResumeGuard(unittest.TestCase):
    """Static and compiled host-harness regression tests for issue #81."""

    @classmethod
    def setUpClass(cls):
        cls.src = MTK_SMI_C.read_text(encoding="utf-8")

    def test_static_resume_handles_unbound_mmu_with_pending_flag(self):
        resume_fn = _extract_c_block(
            self.src,
            r"static\s+int\s+(?:__maybe_unused\s+)?mtk_smi_larb_resume\s*\([^)]*\)",
        )
        clk_call = re.search(r"\bclk_bulk_prepare_enable\s*\(", resume_fn)
        slp_call = re.search(r"\bmtk_smi_larb_sleep_ctrl_disable\s*\(", resume_fn)
        mmu_check = re.search(r"if\s*\(\s*!.*larb->mmu", resume_fn)
        pending_set = re.search(r"larb->config_pending\s*=\s*true", resume_fn)
        cfg_call = re.search(r"\blarb_gen->config_port\s*\(", resume_fn)
        clk_cleanup = re.search(r"\bclk_bulk_disable_unprepare\s*\(", resume_fn)

        self.assertIsNotNone(clk_call, "expected clk_bulk_prepare_enable() in resume")
        self.assertIsNotNone(slp_call, "expected sleep_ctrl_disable() in resume")
        self.assertIsNotNone(mmu_check, "mtk_smi_larb_resume() must check larb->mmu")
        self.assertIsNotNone(pending_set, "resume must record pending MMU configuration")
        self.assertIsNotNone(cfg_call, "expected larb_gen->config_port() in resume")
        self.assertIsNotNone(clk_cleanup, "resume must clean up clocks if config_port fails")

        self.assertLess(
            clk_call.start(),
            mmu_check.start(),
            "clk_bulk_prepare_enable() must precede larb->mmu check for supplier dependency",
        )
        self.assertLess(
            slp_call.start(),
            mmu_check.start(),
            "sleep_ctrl_disable() must precede larb->mmu check when required",
        )
        self.assertLess(
            mmu_check.start(),
            cfg_call.start(),
            "larb->mmu NULL check must precede larb_gen->config_port()",
        )
        self.assertNotIn(
            "-EPROBE_DEFER",
            resume_fn,
            "pm_runtime_get_suppliers() ignores resume error; must not return -EPROBE_DEFER",
        )

        # Verify explanatory comment states the ordering and ignored-return reason.
        lower = resume_fn.lower()
        self.assertIn("component", lower)
        self.assertIn("bind", lower)
        self.assertIn("pm_runtime_get_suppliers", lower)

    def test_static_bind_and_unbind_own_larb_mmu(self):
        bind_fn = _extract_c_block(
            self.src,
            r"static\s+int\s*\n?\s*mtk_smi_larb_bind\s*\([^)]*\)",
        )
        unbind_fn = _extract_c_block(
            self.src,
            r"static\s+void\s*\n?\s*mtk_smi_larb_unbind\s*\([^)]*\)",
        )
        self.assertIn("larb->larbid", bind_fn)
        self.assertIn("larb->bank", bind_fn)
        self.assertIn("smp_store_release(&larb->mmu", bind_fn)
        self.assertIn("pm_runtime_barrier", bind_fn)
        self.assertIn("pm_runtime_get_if_active", bind_fn)
        self.assertIn("config_pending", bind_fn)
        self.assertIn("config_port", bind_fn)
        self.assertIn("pm_runtime_put", bind_fn)

        self.assertIn("smp_store_release(&larb->mmu, NULL)", unbind_fn)
        self.assertIn("larb->bank = NULL", unbind_fn)
        self.assertIn("larb->larbid = 0", unbind_fn)
        self.assertIn("larb->config_pending = false", unbind_fn)

    def test_compiled_harness_unbound_bind_active_and_later_resume(self):
        cc = _find_compiler()
        if not cc:
            self.fail("neither clang nor gcc is available on host PATH")

        # Extract the exact definitions and functions from drivers/memory/mtk-smi.c.
        defs_slice_start = self.src.index("#define SMI_LARB_SLP_CON")
        defs_slice_end = self.src.index("struct mtk_smi_reg_pair")
        larb_defines = self.src[defs_slice_start:defs_slice_end]

        extracted = "\n\n".join(
            [
                larb_defines,
                _extract_c_block(self.src, r"struct\s+mtk_smi_reg_pair\s*\{"),
                _extract_c_block(self.src, r"enum\s+mtk_smi_type\s*\{"),
                "#define MTK_SMI_CLK_NR_MAX 4",
                _extract_c_block(self.src, r"struct\s+mtk_smi_common_plat\s*\{"),
                _extract_c_block(self.src, r"struct\s+mtk_smi_larb_gen\s*\{"),
                _extract_c_block(self.src, r"struct\s+mtk_smi\s*\{"),
                _extract_c_block(self.src, r"struct\s+mtk_smi_larb\s*\{"),
                _extract_c_block(
                    self.src,
                    r"static\s+int\s*\n?\s*mtk_smi_larb_bind\s*\([^)]*\)",
                ),
                _extract_c_block(
                    self.src,
                    r"static\s+void\s*\n?\s*mtk_smi_larb_unbind\s*\([^)]*\)",
                ),
                _extract_c_block(
                    self.src,
                    r"static\s+int\s+mtk_smi_larb_config_port_gen2_general\s*\([^)]*\)",
                ),
                _extract_c_block(
                    self.src,
                    r"static\s+int\s+(?:__maybe_unused\s+)?mtk_smi_larb_resume\s*\([^)]*\)",
                ),
                _extract_c_block(
                    self.src,
                    r"static\s+int\s+(?:__maybe_unused\s+)?mtk_smi_larb_suspend\s*\([^)]*\)",
                ),
            ]
        )

        harness_c = """\
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint32_t u32;
typedef uint8_t u8;

#define __iomem
#define __maybe_unused __attribute__((unused))
#define ENODEV 19
#define EINVAL 22
#define MTK_LARB_NR_MAX 32
#define MTK_SIP_KERNEL_IOMMU_CONTROL 0
#define IOMMU_ATF_CMD_CONFIG_SMI_LARB 0

#define BIT(nr) (1UL << (nr))
#define GENMASK(h, l) (((~0UL) << (l)) & (~0UL >> (63 - (h))))
#define ARRAY_SIZE(arr) (sizeof(arr) / sizeof((arr)[0]))

#define smp_store_release(p, v) __atomic_store_n((p), (v), __ATOMIC_RELEASE)
#define smp_load_acquire(p) __atomic_load_n((p), __ATOMIC_ACQUIRE)

#define for_each_set_bit(bit, addr, size) \\
\tfor ((bit) = 0; (bit) < (int)(size); (bit)++) \\
\t\tif ((((const volatile unsigned long *)(addr))[(bit) / 64] >> ((bit) % 64)) & 1UL)

struct mutex {
\tint locked;
};

static inline void mutex_init(struct mutex *m)
{
\tm->locked = 0;
}

static inline void mutex_lock(struct mutex *m)
{
\tassert(!m->locked);
\tm->locked = 1;
}

static inline void mutex_unlock(struct mutex *m)
{
\tassert(m->locked == 1);
\tm->locked = 0;
}

struct device {
\tvoid *driver_data;
\tbool rpm_active;
\tint usage_count;
};

static inline void *dev_get_drvdata(const struct device *dev)
{
\treturn dev->driver_data;
}

#define dev_err(dev, fmt, ...) ((void)(dev))

struct clk { int unused; };
struct clk_bulk_data {
\tstruct clk *clk;
\tconst char *id;
};

struct arm_smccc_res {
\tunsigned long a0, a1, a2, a3;
};

static inline void arm_smccc_smc(unsigned long a0, unsigned long a1,
\t\t\t\t unsigned long a2, unsigned long a3,
\t\t\t\t unsigned long a4, unsigned long a5,
\t\t\t\t unsigned long a6, unsigned long a7,
\t\t\t\t struct arm_smccc_res *res)
{
\t(void)a0; (void)a1; (void)a2; (void)a3;
\t(void)a4; (void)a5; (void)a6; (void)a7;
\tres->a0 = 0;
}

struct mtk_smi_larb_iommu {
\tstruct device *dev;
\tunsigned int mmu;
\tunsigned char bank[32];
};

static int g_clk_enable_calls;
static int g_clk_disable_calls;
static int g_sleep_ctrl_enable_calls;
static int g_sleep_ctrl_disable_calls;
static int g_config_port_wrapper_calls;
static int g_pm_barrier_calls;
static int g_pm_get_if_active_calls;
static int g_pm_put_calls;
static int g_fail_config_port;

static int clk_bulk_prepare_enable(int num, struct clk_bulk_data *clks)
{
\t(void)num;
\t(void)clks;
\tg_clk_enable_calls++;
\treturn 0;
}

static void clk_bulk_disable_unprepare(int num, struct clk_bulk_data *clks)
{
\t(void)num;
\t(void)clks;
\tg_clk_disable_calls++;
}

static inline u32 readl_relaxed(const void __iomem *addr)
{
\treturn *(const volatile u32 *)addr;
}

static inline void writel_relaxed(u32 val, void __iomem *addr)
{
\t*(volatile u32 *)addr = val;
}

static inline void writel(u32 val, void __iomem *addr)
{
\t*(volatile u32 *)addr = val;
}

struct mtk_smi_larb;
static int mtk_smi_larb_sleep_ctrl_enable(struct mtk_smi_larb *larb)
{
\t(void)larb;
\tg_sleep_ctrl_enable_calls++;
\treturn 0;
}

static void mtk_smi_larb_sleep_ctrl_disable(struct mtk_smi_larb *larb)
{
\t(void)larb;
\tg_sleep_ctrl_disable_calls++;
}

static void pm_runtime_barrier(struct device *dev)
{
\t(void)dev;
\tg_pm_barrier_calls++;
}

static int pm_runtime_get_if_active(struct device *dev)
{
\tg_pm_get_if_active_calls++;
\tif (!dev->rpm_active)
\t\treturn 0;
\tdev->usage_count++;
\treturn 1;
}

static int pm_runtime_put(struct device *dev)
{
\tg_pm_put_calls++;
\tassert(dev->usage_count > 0);
\tdev->usage_count--;
\treturn 0;
}

/* --- Extracted from drivers/memory/mtk-smi.c --- */
""" + extracted + """
/* --- End extracted --- */

static int sim_pm_runtime_get_sync(struct device *dev)
{
\tdev->usage_count++;
\tif (!dev->rpm_active) {
\t\tint ret = mtk_smi_larb_resume(dev);
\t\tif (ret == 0)
\t\t\tdev->rpm_active = true;
\t\treturn ret;
\t}
\treturn 1;
}

static int sim_pm_runtime_put_sync(struct device *dev)
{
\tassert(dev->usage_count > 0);
\tdev->usage_count--;
\tif (dev->usage_count == 0 && dev->rpm_active) {
\t\tint ret = mtk_smi_larb_suspend(dev);
\t\tif (ret == 0)
\t\t\tdev->rpm_active = false;
\t\treturn ret;
\t}
\treturn 0;
}

static int config_port_wrapper(struct device *dev)
{
\tg_config_port_wrapper_calls++;
\tif (g_fail_config_port)
\t\treturn g_fail_config_port;
\treturn mtk_smi_larb_config_port_gen2_general(dev);
}

int main(void)
{
\tstatic u8 mmio[0x1000];
\tstruct device larb13_dev = {0};
\tstruct device other_dev = {0};
\tstruct device iommu_dev = {0};
\tstruct mtk_smi_larb_gen larb_gen = {
\t\t.config_port = config_port_wrapper,
\t\t.flags_general = MTK_SMI_FLAG_SLEEP_CTL,
\t};
\tstruct mtk_smi_larb larb = {
\t\t.smi = { .dev = &larb13_dev, .clk_num = 2 },
\t\t.base = mmio,
\t\t.larb_gen = &larb_gen,
\t};
\tstruct mtk_smi_larb_iommu larb_mmu[MTK_LARB_NR_MAX];
\tint ret;

\tmutex_init(&larb.lock);
\tmemset(larb_mmu, 0, sizeof(larb_mmu));
\tlarb13_dev.driver_data = &larb;

\t/*
\t * 1. Unbound resume: larb->mmu is NULL (matches mt6855_camsv race).
\t *    Clocks and sleep-ctrl wakeup must still be enabled, config_pending
\t *    is recorded, and config_port() is NOT called (no NULL dereference).
\t */
\tassert(larb.mmu == NULL);
\tret = sim_pm_runtime_get_sync(&larb13_dev);
\tassert(ret == 0);
\tassert(larb13_dev.rpm_active == true);
\tassert(g_clk_enable_calls == 1);
\tassert(g_clk_disable_calls == 0);
\tassert(g_sleep_ctrl_disable_calls == 1);
\tassert(g_config_port_wrapper_calls == 0);
\tassert(larb.config_pending == true);
\tassert(larb.lock.locked == 0);

\t/* Failed unmatched bind leaves larb->mmu NULL and pending intact. */
\tlarb_mmu[13].dev = &other_dev;
\tret = mtk_smi_larb_bind(&larb13_dev, &iommu_dev, larb_mmu);
\tassert(ret == -ENODEV);
\tassert(larb.mmu == NULL);
\tassert(larb.config_pending == true);
\tassert(g_config_port_wrapper_calls == 0);
\tassert(larb.lock.locked == 0);

\t/*
\t * 2. Bind-while-active: publishes larb->mmu, detects active runtime PM
\t *    with config_pending, and configures ports exactly once.
\t */
\tlarb_mmu[13].dev = &larb13_dev;
\tlarb_mmu[13].mmu = (unsigned int)(BIT(1) | BIT(3));
\tlarb_mmu[13].bank[1] = 2;
\tlarb_mmu[13].bank[3] = 1;
\tret = mtk_smi_larb_bind(&larb13_dev, &iommu_dev, larb_mmu);
\tassert(ret == 0);
\tassert(larb.larbid == 13);
\tassert(larb.mmu == &larb_mmu[13].mmu);
\tassert(larb.bank == larb_mmu[13].bank);
\tassert(larb.config_pending == false);
\tassert(g_pm_barrier_calls == 1);
\tassert(g_pm_get_if_active_calls == 1);
\tassert(g_pm_put_calls == 1);
\tassert(g_clk_enable_calls == 1);
\tassert(g_config_port_wrapper_calls == 1);
\tassert(readl_relaxed(mmio + SMI_LARB_NONSEC_CON(1)) == (F_MMU_EN | BANK_SEL(2)));
\tassert(readl_relaxed(mmio + SMI_LARB_NONSEC_CON(3)) == (F_MMU_EN | BANK_SEL(1)));
\tassert(readl_relaxed(mmio + SMI_LARB_NONSEC_CON(0)) == 0);
\tassert(larb.lock.locked == 0);

\t/*
\t * 3. Suspend and later normal resume: configures ports once after clocks
\t *    are re-enabled (no double configuration).
\t */
\tret = sim_pm_runtime_put_sync(&larb13_dev);
\tassert(ret == 0);
\tassert(larb13_dev.rpm_active == false);
\tassert(g_sleep_ctrl_enable_calls == 1);
\tassert(g_clk_disable_calls == 1);
\tmemset(mmio, 0, sizeof(mmio));

\tret = sim_pm_runtime_get_sync(&larb13_dev);
\tassert(ret == 0);
\tassert(larb13_dev.rpm_active == true);
\tassert(g_clk_enable_calls == 2);
\tassert(g_sleep_ctrl_disable_calls == 2);
\tassert(g_config_port_wrapper_calls == 2);
\tassert(larb.config_pending == false);
\tassert(readl_relaxed(mmio + SMI_LARB_NONSEC_CON(1)) == (F_MMU_EN | BANK_SEL(2)));
\tassert(readl_relaxed(mmio + SMI_LARB_NONSEC_CON(3)) == (F_MMU_EN | BANK_SEL(1)));
\tassert(larb.lock.locked == 0);

\t/*
\t * 4. Explicit unbind, bind-while-suspended, and later normal resume.
\t */
\tret = sim_pm_runtime_put_sync(&larb13_dev);
\tassert(ret == 0);
\tassert(larb13_dev.rpm_active == false);
\tassert(g_clk_disable_calls == 2);

\tmtk_smi_larb_unbind(&larb13_dev, &iommu_dev, larb_mmu);
\tassert(larb.mmu == NULL);
\tassert(larb.bank == NULL);
\tassert(larb.larbid == 0);
\tassert(larb.config_pending == false);
\tassert(larb.lock.locked == 0);

\tret = mtk_smi_larb_bind(&larb13_dev, &iommu_dev, larb_mmu);
\tassert(ret == 0);
\tassert(larb.mmu == &larb_mmu[13].mmu);
\tassert(g_config_port_wrapper_calls == 2);

\tmemset(mmio, 0, sizeof(mmio));
\tret = sim_pm_runtime_get_sync(&larb13_dev);
\tassert(ret == 0);
\tassert(g_clk_enable_calls == 3);
\tassert(g_config_port_wrapper_calls == 3);
\tassert(readl_relaxed(mmio + SMI_LARB_NONSEC_CON(1)) == (F_MMU_EN | BANK_SEL(2)));

\t/*
\t * 5. Error paths: failed config_port on resume disables clocks;
\t *    failed config_port on bind-while-active rolls back bind ownership.
\t */
\tret = sim_pm_runtime_put_sync(&larb13_dev);
\tassert(ret == 0);
\tassert(g_clk_disable_calls == 3);

\tg_fail_config_port = -EINVAL;
\tret = sim_pm_runtime_get_sync(&larb13_dev);
\tassert(ret == -EINVAL);
\tassert(larb13_dev.rpm_active == false);
\tassert(g_clk_enable_calls == 4);
\tassert(g_clk_disable_calls == 4);
\tassert(larb.lock.locked == 0);

\tg_fail_config_port = 0;
\tmtk_smi_larb_unbind(&larb13_dev, &iommu_dev, larb_mmu);
\tret = sim_pm_runtime_get_sync(&larb13_dev);
\tassert(ret == 0);
\tassert(larb.config_pending == true);
\tg_fail_config_port = -EINVAL;
\tret = mtk_smi_larb_bind(&larb13_dev, &iommu_dev, larb_mmu);
\tassert(ret == -EINVAL);
\tassert(larb.mmu == NULL);
\tassert(larb.bank == NULL);
\tassert(larb.larbid == 0);
\tassert(larb.config_pending == true);
\tassert(larb.lock.locked == 0);

\tprintf("PASS: unbound_resume=0 bind_while_active=1 later_resume=1 error_cleanup=ok\\n");
\treturn 0;
}
"""
        with tempfile.TemporaryDirectory(prefix="kk11-mtk-smi-test-") as tmp:
            tmp_path = Path(tmp)
            src_path = tmp_path / "test_mtk_smi_harness.c"
            bin_path = tmp_path / "test_mtk_smi_harness"
            src_path.write_text(harness_c, encoding="utf-8")

            comp = subprocess.run(
                [
                    cc,
                    "-O2",
                    "-Wall",
                    "-Wextra",
                    "-Wno-unused-parameter",
                    "-Werror=implicit-function-declaration",
                    str(src_path),
                    "-o",
                    str(bin_path),
                ],
                stdin=subprocess.DEVNULL,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                text=True,
                timeout=60,
            )
            self.assertEqual(
                comp.returncode,
                0,
                f"compile failed ({cc}):\n{comp.stderr}",
            )
            self.assertEqual(
                comp.stderr.strip(),
                "",
                f"unexpected warnings:\n{comp.stderr}",
            )

            run = subprocess.run(
                [str(bin_path)],
                stdin=subprocess.DEVNULL,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                text=True,
                timeout=30,
            )
            self.assertEqual(
                run.returncode,
                0,
                f"harness failed:\nstdout={run.stdout}\nstderr={run.stderr}",
            )
            self.assertIn(
                "unbound_resume=0 bind_while_active=1 later_resume=1 error_cleanup=ok",
                run.stdout,
            )


if __name__ == "__main__":
    unittest.main()
