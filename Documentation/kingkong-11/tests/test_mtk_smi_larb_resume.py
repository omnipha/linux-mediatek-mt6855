#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-only
"""Regression tests for the mtk_smi_larb_resume() larb->mmu NULL-dereference fix (#81).

1. Static source check on drivers/memory/mtk-smi.c verifying that
   mtk_smi_larb_resume() explains the component-bind vs. runtime-PM supplier
   ordering race and checks larb->mmu before enabling clocks or calling
   config_port().
2. Host-side userspace C harness that extracts the real structs and functions
   (mtk_smi_larb_bind, mtk_smi_larb_config_port_gen2_general,
   mtk_smi_larb_resume) from drivers/memory/mtk-smi.c, compiles them with
   minimal shims, and executes pre-bind (larb->mmu == NULL) and post-bind
   resume scenarios.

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

    def test_static_resume_checks_larb_mmu_before_clks_and_config_port(self):
        resume_fn = _extract_c_block(
            self.src,
            r"static\s+int\s+(?:__maybe_unused\s+)?mtk_smi_larb_resume\s*\([^)]*\)",
        )
        mmu_check = re.search(r"if\s*\(\s*!.*larb->mmu", resume_fn)
        clk_call = re.search(r"\bclk_bulk_prepare_enable\s*\(", resume_fn)
        cfg_call = re.search(r"\blarb_gen->config_port\s*\(", resume_fn)

        self.assertIsNotNone(mmu_check, "mtk_smi_larb_resume() must check larb->mmu")
        self.assertIsNotNone(clk_call, "expected clk_bulk_prepare_enable() in resume")
        self.assertIsNotNone(cfg_call, "expected larb_gen->config_port() in resume")
        self.assertLess(
            mmu_check.start(),
            clk_call.start(),
            "larb->mmu NULL check must precede clk_bulk_prepare_enable()",
        )
        self.assertLess(
            mmu_check.start(),
            cfg_call.start(),
            "larb->mmu NULL check must precede larb_gen->config_port()",
        )
        self.assertIn("-EPROBE_DEFER", resume_fn)

        # Verify explanatory comment states the ordering reason.
        lower = resume_fn.lower()
        self.assertIn("component", lower)
        self.assertIn("bind", lower)
        self.assertIn("pm_runtime", lower)

    def test_static_bind_sets_larb_mmu_larbid_and_bank(self):
        bind_fn = _extract_c_block(
            self.src,
            r"static\s+int\s*\n?\s*mtk_smi_larb_bind\s*\([^)]*\)",
        )
        self.assertIn("larb->larbid", bind_fn)
        self.assertIn("larb->bank", bind_fn)
        self.assertIn("larb->mmu", bind_fn)

    def test_compiled_harness_pre_and_post_bind_resume(self):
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
                    r"static\s+int\s+mtk_smi_larb_config_port_gen2_general\s*\([^)]*\)",
                ),
                _extract_c_block(
                    self.src,
                    r"static\s+int\s+(?:__maybe_unused\s+)?mtk_smi_larb_resume\s*\([^)]*\)",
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
#define EPROBE_DEFER 517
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

struct device {
\tvoid *driver_data;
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
static int g_config_port_wrapper_calls;

static int clk_bulk_prepare_enable(int num, struct clk_bulk_data *clks)
{
\t(void)num;
\t(void)clks;
\tg_clk_enable_calls++;
\treturn 0;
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
static void mtk_smi_larb_sleep_ctrl_disable(struct mtk_smi_larb *larb)
{
\t(void)larb;
}

/* --- Extracted from drivers/memory/mtk-smi.c --- */
""" + extracted + """
/* --- End extracted --- */

static int config_port_wrapper(struct device *dev)
{
\tg_config_port_wrapper_calls++;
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
\t};
\tstruct mtk_smi_larb larb = {
\t\t.smi = { .dev = &larb13_dev, .clk_num = 2 },
\t\t.base = mmio,
\t\t.larb_gen = &larb_gen,
\t};
\tstruct mtk_smi_larb_iommu larb_mmu[MTK_LARB_NR_MAX];
\tint ret;

\tmemset(larb_mmu, 0, sizeof(larb_mmu));
\tlarb13_dev.driver_data = &larb;

\t/* 1. Pre-bind resume: larb->mmu is NULL (matches mt6855_camsv race). */
\tassert(larb.mmu == NULL);
\tret = mtk_smi_larb_resume(&larb13_dev);
\tassert(ret == -EPROBE_DEFER);
\tassert(g_clk_enable_calls == 0);
\tassert(g_config_port_wrapper_calls == 0);

\t/* 2. Failed bind for unmatched device leaves larb->mmu NULL and safe. */
\tlarb_mmu[13].dev = &other_dev;
\tret = mtk_smi_larb_bind(&larb13_dev, &iommu_dev, larb_mmu);
\tassert(ret == -ENODEV);
\tassert(larb.mmu == NULL);
\tret = mtk_smi_larb_resume(&larb13_dev);
\tassert(ret == -EPROBE_DEFER);
\tassert(g_clk_enable_calls == 0);
\tassert(g_config_port_wrapper_calls == 0);

\t/* 3. Post-bind resume: mtk_smi_larb_bind() populates larbid/bank/mmu. */
\tlarb_mmu[13].dev = &larb13_dev;
\tlarb_mmu[13].mmu = (unsigned int)(BIT(1) | BIT(3));
\tlarb_mmu[13].bank[1] = 2;
\tlarb_mmu[13].bank[3] = 1;
\tret = mtk_smi_larb_bind(&larb13_dev, &iommu_dev, larb_mmu);
\tassert(ret == 0);
\tassert(larb.larbid == 13);
\tassert(larb.mmu == &larb_mmu[13].mmu);
\tassert(larb.bank == larb_mmu[13].bank);

\tret = mtk_smi_larb_resume(&larb13_dev);
\tassert(ret == 0);
\tassert(g_clk_enable_calls == 1);
\tassert(g_config_port_wrapper_calls == 1);
\tassert(readl_relaxed(mmio + SMI_LARB_NONSEC_CON(1)) == (F_MMU_EN | BANK_SEL(2)));
\tassert(readl_relaxed(mmio + SMI_LARB_NONSEC_CON(3)) == (F_MMU_EN | BANK_SEL(1)));
\tassert(readl_relaxed(mmio + SMI_LARB_NONSEC_CON(0)) == 0);

\tprintf("PASS: mtk_smi_larb_resume pre-bind=-EPROBE_DEFER post-bind=0\\n");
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
            self.assertIn("pre-bind=-EPROBE_DEFER post-bind=0", run.stdout)


if __name__ == "__main__":
    unittest.main()
