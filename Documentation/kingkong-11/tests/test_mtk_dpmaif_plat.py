#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Synthetic host tests for MT6855 Gen97 DPMAIF v3 platform setup (#97).

Compiles drivers/soc/mediatek/mtk-dpmaif-desc.c and
drivers/soc/mediatek/mtk-dpmaif-plat.c directly with -Wall -Wextra -Werror
against minimal <linux/*.h> shims and a synthetic C MMIO/clock/IRQ/DMA
simulator in a temporary directory. Zero hardware access, zero live modem
probe, zero stock binary blobs.
"""

from __future__ import annotations

from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True

TESTS_DIR = Path(__file__).resolve().parent
REPO_ROOT = TESTS_DIR.parent.parent.parent
DESC_C = REPO_ROOT / "drivers/soc/mediatek/mtk-dpmaif-desc.c"
PLAT_C = REPO_ROOT / "drivers/soc/mediatek/mtk-dpmaif-plat.c"
PLAT_H = REPO_ROOT / "drivers/soc/mediatek/mtk-dpmaif-plat.h"
MD1_BOOT_C = REPO_ROOT / "drivers/soc/mediatek/mtk-md1-boot.c"
KCONFIG = REPO_ROOT / "drivers/soc/mediatek/Kconfig"
MAKEFILE = REPO_ROOT / "drivers/soc/mediatek/Makefile"
DEFCONFIG = REPO_ROOT / "arch/arm64/configs/omnipha_mt6855_defconfig"


def _find_compiler() -> str | None:
    for cc in ("clang", "gcc"):
        path = shutil.which(cc)
        if path:
            return path
    return None


def _write_shims(inc_dir: Path) -> None:
    linux_dir = inc_dir / "linux"
    linux_dir.mkdir(parents=True, exist_ok=True)

    (linux_dir / "types.h").write_text(
        """#ifndef _SHIM_LINUX_TYPES_H
#define _SHIM_LINUX_TYPES_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef uint32_t __le32;
#ifndef U32_MAX
#define U32_MAX ((u32)~0U)
#endif
#endif
"""
    )
    (linux_dir / "errno.h").write_text(
        """#ifndef _SHIM_LINUX_ERRNO_H
#define _SHIM_LINUX_ERRNO_H
#define EIO 5
#define EAGAIN 11
#define ENOMEM 12
#define EFAULT 14
#define EBUSY 16
#define ENODEV 19
#define EINVAL 22
#define ENOSPC 28
#define ERANGE 34
#define EPROTO 71
#define EOVERFLOW 75
#define EMSGSIZE 90
#define EPROTONOSUPPORT 93
#define EOPNOTSUPP 95
#define ETIMEDOUT 110
#define EPROBE_DEFER 517
#endif
"""
    )
    (linux_dir / "string.h").write_text("#include <string.h>\n")
    (linux_dir / "export.h").write_text("#define EXPORT_SYMBOL_GPL(sym)\n")
    (linux_dir / "module.h").write_text(
        """#ifndef _SHIM_LINUX_MODULE_H
#define _SHIM_LINUX_MODULE_H
#define MODULE_AUTHOR(x)
#define MODULE_DESCRIPTION(x)
#define MODULE_LICENSE(x)
#endif
"""
    )
    (linux_dir / "unaligned.h").write_text(
        """#ifndef _SHIM_LINUX_UNALIGNED_H
#define _SHIM_LINUX_UNALIGNED_H
#include <stdint.h>
#include <string.h>
static inline uint32_t get_unaligned_le32(const void *p)
{
    uint32_t v;
    memcpy(&v, p, sizeof(v));
    return v;
}
static inline void put_unaligned_le32(uint32_t val, void *p)
{
    memcpy(p, &val, sizeof(val));
}
#endif
"""
    )


C_HARNESS = r"""
#include <assert.h>
#include <linux/errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mtk-dpmaif-desc.h"
#include "mtk-dpmaif-plat.h"

#define WIN_WORDS 0x400U
#define MAX_LOG_EVENTS 256

enum sim_event_kind {
	EV_GET_CLKS = 1,
	EV_PUT_CLKS,
	EV_EN_CLKS,
	EV_DIS_CLKS,
	EV_MAP_MMIO,
	EV_UNMAP_MMIO,
	EV_REQ_IRQ,
	EV_FREE_IRQ,
	EV_EN_IRQ,
	EV_DIS_IRQ,
	EV_DMA_ALLOC,
	EV_DMA_FREE,
};

struct sim_hw {
	u32 regs[MTK_DPMAIF_WIN_MAX][WIN_WORDS];

	int clks_held;
	int clks_enabled;
	int mmio_mapped;
	bool mmio_need_reset_pd;
	int irq_held;
	int irq_enabled;
	int dma_active;
	int dma_calls;
	int dma_total_allocs;
	int dma_total_frees;
	u64 next_dma_addr;
	u32 udelay_calls;
	u32 dma_sync_dev_calls;

	int fail_get_clks_rc;
	int fail_en_clks_rc;
	int fail_map_mmio_rc;
	int fail_req_irq_rc;
	int fail_dma_on_call;
	int fail_dma_rc;
	bool inject_bad_dma_addr;
	bool inject_null_dma_va;

	u32 stick_mask_win;
	u32 stick_mask_off;
	u32 stick_mask_val;
	bool stick_mask_active;

	u32 event_log[MAX_LOG_EVENTS];
	u32 event_cnt;
};

static void sim_log(struct sim_hw *hw, enum sim_event_kind ev)
{
	if (hw->event_cnt < MAX_LOG_EVENTS)
		hw->event_log[hw->event_cnt++] = (u32)ev;
}

static void sim_init(struct sim_hw *hw)
{
	memset(hw, 0, sizeof(*hw));
	hw->next_dma_addr = 0x100000000ULL; /* > 32-bit to exercise addr_hi */
	hw->regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_PD_AP_CODA_VER / 4U] =
		0x20190903U;
	hw->regs[MTK_DPMAIF_WIN_AO_UL][MTK_DPMAIF_AO_UL_AP_L2TIMR0 / 4U] =
		0xffffffffU;
	hw->regs[MTK_DPMAIF_WIN_AO_UL][MTK_DPMAIF_AO_UL_APDL_L2TIMR0 / 4U] =
		0xffffffffU;
	hw->regs[MTK_DPMAIF_WIN_INFRACFG_AO][MTK_IFRAO_DPMAIF_CTRL_REG / 4U] =
		MTK_IFRAO_DPMAIF_MD_WAKE_BIT;
	/* Non-251 reset value with upper bits set to verify masked RMW */
	hw->regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_DL_PIT_SEQ_END / 4U] =
		0xa50000ffU;
}

static int sim_get_clks(void *priv)
{
	struct sim_hw *hw = priv;

	sim_log(hw, EV_GET_CLKS);
	if (hw->fail_get_clks_rc)
		return hw->fail_get_clks_rc;
	hw->clks_held++;
	return 0;
}

static void sim_put_clks(void *priv)
{
	struct sim_hw *hw = priv;

	sim_log(hw, EV_PUT_CLKS);
	assert(hw->clks_held > 0);
	hw->clks_held--;
}

static int sim_enable_clks(void *priv)
{
	struct sim_hw *hw = priv;

	sim_log(hw, EV_EN_CLKS);
	if (hw->fail_en_clks_rc)
		return hw->fail_en_clks_rc;
	hw->clks_enabled++;
	return 0;
}

static void sim_disable_clks(void *priv)
{
	struct sim_hw *hw = priv;

	sim_log(hw, EV_DIS_CLKS);
	assert(hw->clks_enabled > 0);
	hw->clks_enabled--;
}

static int sim_map_mmio(void *priv, bool need_reset_pd)
{
	struct sim_hw *hw = priv;

	sim_log(hw, EV_MAP_MMIO);
	if (hw->fail_map_mmio_rc)
		return hw->fail_map_mmio_rc;
	hw->mmio_mapped++;
	hw->mmio_need_reset_pd = need_reset_pd;
	return 0;
}

static void sim_unmap_mmio(void *priv)
{
	struct sim_hw *hw = priv;

	sim_log(hw, EV_UNMAP_MMIO);
	assert(hw->mmio_mapped > 0);
	hw->mmio_mapped--;
}

static int sim_request_irq(void *priv)
{
	struct sim_hw *hw = priv;

	sim_log(hw, EV_REQ_IRQ);
	if (hw->fail_req_irq_rc)
		return hw->fail_req_irq_rc;
	hw->irq_held++;
	return 0;
}

static void sim_free_irq(void *priv)
{
	struct sim_hw *hw = priv;

	sim_log(hw, EV_FREE_IRQ);
	assert(hw->irq_held > 0);
	assert(hw->irq_enabled == 0);
	hw->irq_held--;
}

static void sim_enable_irq(void *priv)
{
	struct sim_hw *hw = priv;

	sim_log(hw, EV_EN_IRQ);
	assert(hw->irq_held > 0);
	hw->irq_enabled++;
}

static void sim_disable_irq(void *priv)
{
	struct sim_hw *hw = priv;

	sim_log(hw, EV_DIS_IRQ);
	assert(hw->irq_enabled > 0);
	hw->irq_enabled--;
}

static int sim_dma_alloc(void *priv, size_t size, bool cacheable,
			 struct mtk_dpmaif_dma_buf *buf)
{
	struct sim_hw *hw = priv;
	void *mem;

	sim_log(hw, EV_DMA_ALLOC);
	hw->dma_calls++;
	if (hw->fail_dma_on_call > 0 &&
	    hw->dma_calls == hw->fail_dma_on_call)
		return hw->fail_dma_rc ? hw->fail_dma_rc : -ENOMEM;

	mem = malloc(size);
	assert(mem != NULL);
	memset(mem, 0xaa, size);
	hw->dma_total_allocs++;

	buf->va = hw->inject_null_dma_va ? NULL : mem;
	buf->dma_addr = hw->inject_bad_dma_addr ?
			(MTK_DPMAIF_MAX_DMA_ADDR + 0x1000ULL) :
			hw->next_dma_addr;
	buf->size = size;
	buf->cacheable = cacheable;
	if (hw->inject_null_dma_va)
		free(mem);

	hw->next_dma_addr += ((u64)size + 0xfffULL) & ~0xfffULL;
	hw->dma_active++;
	return 0;
}

static void sim_dma_free(void *priv, struct mtk_dpmaif_dma_buf *buf)
{
	struct sim_hw *hw = priv;

	sim_log(hw, EV_DMA_FREE);
	assert(hw->dma_active > 0);
	hw->dma_active--;
	hw->dma_total_frees++;
	if (buf->va)
		free(buf->va);
}

static void sim_dma_sync_dev(void *priv, const struct mtk_dpmaif_dma_buf *buf)
{
	struct sim_hw *hw = priv;

	assert(buf != NULL && buf->cacheable && buf->va != NULL);
	hw->dma_sync_dev_calls++;
}

static u32 sim_read32(void *priv, enum mtk_dpmaif_mmio_win win, u32 off)
{
	struct sim_hw *hw = priv;

	assert(win < MTK_DPMAIF_WIN_MAX);
	assert((off & 3U) == 0U && off / 4U < WIN_WORDS);
	if (win == MTK_DPMAIF_WIN_INFRACFG && !hw->mmio_need_reset_pd)
		assert(0 && "INFRACFG touched when hw_reset_ver == 0");

	return hw->regs[win][off / 4U];
}

static void sim_write32(void *priv, enum mtk_dpmaif_mmio_win win, u32 off,
			u32 val)
{
	struct sim_hw *hw = priv;
	bool sticky = hw->stick_mask_active &&
		      hw->stick_mask_win == (u32)win &&
		      hw->stick_mask_off == off;

	assert(win < MTK_DPMAIF_WIN_MAX);
	assert((off & 3U) == 0U && off / 4U < WIN_WORDS);
	if (win == MTK_DPMAIF_WIN_INFRACFG && !hw->mmio_need_reset_pd)
		assert(0 && "INFRACFG written when hw_reset_ver == 0");

	if (win == MTK_DPMAIF_WIN_PD_UL) {
		switch (off) {
		case MTK_DPMAIF_PD_AP_MEM_CLR:
			hw->regs[win][off / 4U] =
				sticky ? (val | hw->stick_mask_val) :
					 (val & ~MTK_DPMAIF_MEM_CLR_MASK);
			return;
		case MTK_DPMAIF_PD_AP_OVERWRITE_CFG:
			hw->regs[win][off / 4U] =
				sticky ? (val | hw->stick_mask_val) :
					 (val & ~MTK_DPMAIF_SRAM_SYNC_MASK);
			return;
		case MTK_DPMAIF_PD_DL_PIT_INIT:
			hw->regs[win][off / 4U] =
				sticky ? (val | hw->stick_mask_val) :
					 (val & ~MTK_DPMAIF_DL_PIT_INIT_NOT_RDY);
			return;
		case MTK_DPMAIF_PD_DL_BAT_INIT:
			hw->regs[win][off / 4U] =
				sticky ? (val | hw->stick_mask_val) :
					 (val & ~MTK_DPMAIF_DL_BAT_INIT_NOT_RDY);
			if (!sticky && (val & MTK_DPMAIF_DL_BAT_INIT_EN)) {
				u32 con1 = hw->regs[win][MTK_DPMAIF_PD_DL_BAT_INIT_CON1 / 4U];
				if ((con1 & MTK_DPMAIF_BAT_EN_MSK) == 0U)
					hw->regs[win][MTK_DPMAIF_PD_DL_DBG_STA1 / 4U] |=
						MTK_DPMAIF_DL_IDLE_STS;
				else
					hw->regs[win][MTK_DPMAIF_PD_DL_DBG_STA1 / 4U] &=
						~MTK_DPMAIF_DL_IDLE_STS;
			}
			return;
		case MTK_DPMAIF_PD_DL_BAT_ADD:
		case MTK_DPMAIF_PD_DL_PIT_ADD:
		case MTK_DPMAIF_PD_UL_ADD_DESC_CH(0):
		case MTK_DPMAIF_PD_UL_ADD_DESC_CH(1):
		case MTK_DPMAIF_PD_UL_ADD_DESC_CH(2):
		case MTK_DPMAIF_PD_UL_ADD_DESC_CH(3):
			hw->regs[win][off / 4U] =
				sticky ? (val | hw->stick_mask_val) :
					 (val & ~MTK_DPMAIF_DL_ADD_NOT_READY);
			return;
		case MTK_DPMAIF_PD_AP_UL_L2TISAR0:
		case MTK_DPMAIF_PD_AP_DL_L2TISAR0:
		case MTK_DPMAIF_PD_AP_IP_BUSY:
			hw->regs[win][off / 4U] &= ~val; /* W1C */
			return;
		default:
			break;
		}
	} else if (win == MTK_DPMAIF_WIN_AO_UL) {
		bool stick_ul_imr = hw->stick_mask_active &&
				    hw->stick_mask_win == (u32)win &&
				    hw->stick_mask_off ==
				    MTK_DPMAIF_AO_UL_AP_L2TIMR0;
		bool stick_dl_imr = hw->stick_mask_active &&
				    hw->stick_mask_win == (u32)win &&
				    hw->stick_mask_off ==
				    MTK_DPMAIF_AO_UL_APDL_L2TIMR0;

		switch (off) {
		case MTK_DPMAIF_AO_UL_AP_L2TIMCR0:
			if (!stick_ul_imr)
				hw->regs[win][MTK_DPMAIF_AO_UL_AP_L2TIMR0 / 4U] &= ~val;
			return;
		case MTK_DPMAIF_AO_UL_AP_L2TIMSR0:
			if (!stick_ul_imr)
				hw->regs[win][MTK_DPMAIF_AO_UL_AP_L2TIMR0 / 4U] |= val;
			return;
		case MTK_DPMAIF_AO_UL_APDL_L2TIMCR0:
			if (!stick_dl_imr)
				hw->regs[win][MTK_DPMAIF_AO_UL_APDL_L2TIMR0 / 4U] &= ~val;
			return;
		case MTK_DPMAIF_AO_UL_APDL_L2TIMSR0:
			if (!stick_dl_imr)
				hw->regs[win][MTK_DPMAIF_AO_UL_APDL_L2TIMR0 / 4U] |= val;
			return;
		case MTK_DPMAIF_AO_UL_CHNL_ARB0:
			hw->regs[win][off / 4U] = val;
			if ((val & MTK_DPMAIF_UL_ALL_QUE_ARB_EN) == 0U)
				hw->regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_PD_UL_DBG_STA2 / 4U] |=
					(MTK_DPMAIF_UL_IDLE_STS_MSK << MTK_DPMAIF_UL_STS_CUR_SHIFT);
			else
				hw->regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_PD_UL_DBG_STA2 / 4U] &=
					~(MTK_DPMAIF_UL_IDLE_STS_MSK << MTK_DPMAIF_UL_STS_CUR_SHIFT);
			return;
		default:
			break;
		}
	}

	hw->regs[win][off / 4U] = val;
}

static void sim_udelay(void *priv, unsigned int usecs)
{
	struct sim_hw *hw = priv;
	(void)usecs;
	hw->udelay_calls++;
}

static struct mtk_dpmaif_plat_ops make_ops(struct sim_hw *hw)
{
	struct mtk_dpmaif_plat_ops ops = {
		.priv = hw,
		.get_clks = sim_get_clks,
		.put_clks = sim_put_clks,
		.enable_clks = sim_enable_clks,
		.disable_clks = sim_disable_clks,
		.map_mmio = sim_map_mmio,
		.unmap_mmio = sim_unmap_mmio,
		.request_irq = sim_request_irq,
		.free_irq = sim_free_irq,
		.enable_irq = sim_enable_irq,
		.disable_irq = sim_disable_irq,
		.dma_alloc = sim_dma_alloc,
		.dma_free = sim_dma_free,
		.dma_sync_dev = sim_dma_sync_dev,
		.read32 = sim_read32,
		.write32 = sim_write32,
		.udelay = sim_udelay,
	};
	return ops;
}

static void assert_zero_leaks(const struct sim_hw *hw)
{
	assert(hw->clks_held == 0);
	assert(hw->clks_enabled == 0);
	assert(hw->mmio_mapped == 0);
	assert(hw->irq_held == 0);
	assert(hw->irq_enabled == 0);
	assert(hw->dma_active == 0);
	assert(hw->dma_total_allocs == hw->dma_total_frees);
}

static void test_clk_names_and_cfg_bounds(void)
{
	struct mtk_dpmaif_plat_cfg cfg;
	size_t n = 0;
	const char *const *names = mtk_dpmaif_plat_clk_names(&n);

	assert(n == 3U);
	assert(strcmp(names[0], "infra-dpmaif-clk") == 0);
	assert(strcmp(names[1], "infra-dpmaif-blk-clk") == 0);
	assert(strcmp(names[2], "infra-dpmaif-rg-mmw-clk") == 0);

	assert(mtk_dpmaif_plat_validate_cfg(NULL) == -EINVAL);

	mtk_dpmaif_plat_cfg_init_defaults(&cfg);
	cfg.md_bank0_base = 0xd0000000ULL;
	assert(cfg.dpmaif_ver == 3U);
	assert(cfg.dpmaif_cap == 0x4U);
	assert(cfg.hw_reset_ver == 1U);
	assert(cfg.dl_bat_entry_size == 8192U);
	assert(cfg.dl_pit_entry_size == 16384U);
	assert(cfg.ul_drb_entry_size == 2048U);
	assert(cfg.rxq_num == 1U);
	assert(cfg.txq_num == 4U);
	assert(mtk_dpmaif_plat_validate_cfg(&cfg) == 0);

	/* Fallback defaults when bat/pit are 0 */
	cfg.dl_bat_entry_size = 0U;
	cfg.dl_pit_entry_size = 0U;
	assert(mtk_dpmaif_plat_validate_cfg(&cfg) == 0);
	assert(cfg.dl_bat_entry_size == 16384U);
	assert(cfg.dl_pit_entry_size == 32768U);

	/* Invalid version, reset ver, ring bounds, queue counts, bank0 base */
	mtk_dpmaif_plat_cfg_init_defaults(&cfg);
	cfg.md_bank0_base = 0xd0000000ULL;
	cfg.dpmaif_ver = 2U;
	assert(mtk_dpmaif_plat_validate_cfg(&cfg) == -EOPNOTSUPP);

	cfg.dpmaif_ver = 3U;
	cfg.hw_reset_ver = 2U;
	assert(mtk_dpmaif_plat_validate_cfg(&cfg) == -EINVAL);

	cfg.hw_reset_ver = 1U;
	cfg.dl_bat_entry_size = 1U;
	cfg.dl_pit_entry_size = 2U;
	assert(mtk_dpmaif_plat_validate_cfg(&cfg) == -EINVAL);

	cfg.dl_bat_entry_size = 0x10000U;
	cfg.dl_pit_entry_size = 0x20000U;
	assert(mtk_dpmaif_plat_validate_cfg(&cfg) == -EINVAL);

	cfg.dl_bat_entry_size = 8192U;
	cfg.dl_pit_entry_size = 8192U; /* must be 2 * bat */
	assert(mtk_dpmaif_plat_validate_cfg(&cfg) == -EINVAL);

	cfg.dl_pit_entry_size = 16384U;
	cfg.ul_drb_entry_size = 0x8000U; /* 0x10000 words > 16-bit */
	assert(mtk_dpmaif_plat_validate_cfg(&cfg) == -EINVAL);

	cfg.ul_drb_entry_size = 1U;
	assert(mtk_dpmaif_plat_validate_cfg(&cfg) == -EINVAL);

	cfg.ul_drb_entry_size = 2048U;
	cfg.rxq_num = 2U;
	assert(mtk_dpmaif_plat_validate_cfg(&cfg) == -EINVAL);

	cfg.rxq_num = 1U;
	cfg.txq_num = 0U;
	assert(mtk_dpmaif_plat_validate_cfg(&cfg) == -EINVAL);
	cfg.txq_num = 5U;
	assert(mtk_dpmaif_plat_validate_cfg(&cfg) == -EINVAL);

	cfg.txq_num = 4U;
	cfg.poll_max_iters = 0U;
	assert(mtk_dpmaif_plat_validate_cfg(&cfg) == -EINVAL);

	cfg.poll_max_iters = 100U;
	cfg.md_bank0_base = 0ULL;
	assert(mtk_dpmaif_plat_validate_cfg(&cfg) == -EINVAL);

	cfg.md_bank0_base = 0xd0001000ULL; /* unaligned to 32 MiB */
	assert(mtk_dpmaif_plat_validate_cfg(&cfg) == -EINVAL);

	cfg.md_bank0_base = 0x400000000ULL; /* > 16 GiB 34-bit span */
	assert(mtk_dpmaif_plat_validate_cfg(&cfg) == -ERANGE);
}

static void test_bus_remap_encoding(void)
{
	u32 regs[MTK_DPMAIF_REMAP_REG_COUNT];

	assert(mtk_dpmaif_plat_encode_bus_remap(0xd0000000ULL, NULL) == -EINVAL);
	assert(mtk_dpmaif_plat_encode_bus_remap(0xd0001000ULL, regs) == -EINVAL);
	assert(mtk_dpmaif_plat_encode_bus_remap(0xd0000000ULL, regs) == 0);

	/*
	 * Bank0 slots 0,1,2: 0xd0000000, 0xd2000000, 0xd4000000 -> enabled
	 * Slot 0: (0xd0 | 1) = 0xd1
	 * Slot 1: (0xd2 | 1) << 10 = 0xd3 << 10
	 * Slot 2: (0xd4 | 1) << 20 = 0xd5 << 20
	 */
	assert(regs[0] == (0xd1U | (0xd3U << 10) | (0xd5U << 20)));

	/*
	 * Reg 5 holds slot 15 (Bank1_7 = 0xee000000, enabled),
	 * slot 16 (Bank4_0 = 0xf0000000, disabled),
	 * slot 17 (Bank4_1 = 0xf2000000, disabled).
	 */
	assert(regs[5] == (0xefU | (0xf0U << 10) | (0xf2U << 20)));

	/* Reg 7 holds slots 21..23 (all Bank4 disabled) */
	assert((regs[7] & ((1U << 0) | (1U << 10) | (1U << 20))) == 0U);
}

static void test_full_init_and_cleanup_v1(void)
{
	struct sim_hw hw;
	struct mtk_dpmaif_plat_ops ops;
	struct mtk_dpmaif_plat_cfg cfg;
	struct mtk_dpmaif_plat_state st;
	u32 q;

	sim_init(&hw);
	ops = make_ops(&hw);
	mtk_dpmaif_plat_cfg_init_defaults(&cfg);
	cfg.md_bank0_base = 0xd0000000ULL;
	cfg.poll_max_iters = 32U;

	assert(mtk_dpmaif_plat_probe_setup(&st, &cfg, &ops) == 0);
	assert(st.hw_initialized);
	assert(st.coda_ver == 0x20190903U);
	assert((st.infra_ctrl_reg & MTK_IFRAO_DPMAIF_IP_BUSY_MASK) ==
	       (MTK_IFRAO_DPMAIF_IP_BUSY_MASK & ~MTK_IFRAO_DPMAIF_MD_WAKE_BIT));
	assert((st.infra_ctrl_reg & MTK_IFRAO_DPMAIF_MD_WAKE_BIT) == 0U);

	/* 1 PIT + 1 BAT + 1 FRG + 4 DRB = 7 active DMA allocations */
	assert(hw.dma_active == 7);
	assert(st.pit_buf.cacheable == true);
	assert(st.pit_buf.size == 16384U * 16U);
	assert(st.bat_buf.cacheable == false);
	assert(st.bat_buf.size == 8192U * 8U);
	assert(st.frg_buf.size == 8192U * 8U);
	for (q = 0; q < 4U; q++) {
		u32 con0, con1;

		assert(st.drb_buf[q].size == 2048U * 8U);
		con0 = hw.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_UL_CHNL_CON0(q) / 4U];
		con1 = hw.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_UL_CHNL_CON1(q) / 4U];
		assert(con0 == (u32)(st.drb_buf[q].dma_addr & 0xffffffffULL));
		assert((con1 & MTK_DPMAIF_DRB_SIZE_MSK) == 2048U * 2U); /* 4096 words */
		assert(((con1 >> 24) & 0xffU) ==
		       (u32)((st.drb_buf[q].dma_addr >> 32) & 0xffU));
	}

	/* Verify register programming */
	assert((hw.regs[MTK_DPMAIF_WIN_INFRACFG_AO][MTK_IFRAO_DPMAIF_BUS_EN / 4U] &
		MTK_IFRAO_DPMAIF_BUS_EN_BIT) != 0U);
	assert(hw.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_PD_AP_CG_EN / 4U] ==
	       MTK_DPMAIF_CG_EN_ALL);
	assert(hw.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_PD_DL_RESERVE_RW / 4U] ==
	       MTK_DPMAIF_PWR_FLAG_ON);
	assert(hw.regs[MTK_DPMAIF_WIN_AO_UL][MTK_DPMAIF_AO_UL_AP_L1TIMR0 / 4U] ==
	       MTK_DPMAIF_L1_INTR_MASK_VAL);
	assert((hw.regs[MTK_DPMAIF_WIN_AO_UL][MTK_DPMAIF_AO_UL_AP_L2TIMR0 / 4U] &
		MTK_DPMAIF_AP_UL_L2INTR_EN_MSK) == 0U);
	assert((hw.regs[MTK_DPMAIF_WIN_AO_UL][MTK_DPMAIF_AO_UL_APDL_L2TIMR0 / 4U] &
		MTK_DPMAIF_AP_DL_L2INTR_EN_MSK) == 0U);
	assert(hw.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_DL_PKTINFO_CON1 / 4U] ==
	       MTK_DPMAIF_HW_MTU_SIZE);
	assert(st.pit_seq_end_rst == 0xa50000ffU);
	assert(st.pit_seq_end_val ==
	       (0xa5000000U | MTK_DPMAIF_DL_PIT_SEQ_VALUE));
	assert(hw.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_DL_PIT_SEQ_END / 4U] ==
	       (0xa5000000U | MTK_DPMAIF_DL_PIT_SEQ_VALUE));
	assert((hw.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_DL_RDY_CHK_FRG / 4U] &
		MTK_DPMAIF_FRG_BAT_FEAT_EN) != 0U);
	assert(hw.regs[MTK_DPMAIF_WIN_AO_UL][MTK_DPMAIF_AO_UL_INIT_SET / 4U] ==
	       MTK_DPMAIF_UL_INIT_DONE_MASK);
	assert(hw.regs[MTK_DPMAIF_WIN_AO_UL][MTK_DPMAIF_AO_DL_INIT_SET / 4U] ==
	       MTK_DPMAIF_DL_INIT_DONE_MASK);
	assert(hw.clks_held == 1 && hw.clks_enabled == 1);
	assert(hw.irq_held == 1 && hw.irq_enabled == 1);

	/* Teardown + idempotent second teardown */
	mtk_dpmaif_plat_teardown(&st);
	assert(!st.hw_initialized);
	assert_zero_leaks(&hw);
	assert((hw.regs[MTK_DPMAIF_WIN_INFRACFG_AO][MTK_IFRAO_DPMAIF_BUS_EN / 4U] &
		MTK_IFRAO_DPMAIF_BUS_EN_BIT) == 0U);
	assert(hw.regs[MTK_DPMAIF_WIN_INFRACFG][MTK_INFRACFG_DPMAIF_RST0_PD_V1 / 4U] ==
	       MTK_INFRACFG_DPMAIF_RST_PD_V1);
	assert(hw.regs[MTK_DPMAIF_WIN_INFRACFG][MTK_INFRACFG_DPMAIF_RST1_PD_V1 / 4U] ==
	       MTK_INFRACFG_DPMAIF_RST_PD_V1);
	assert(hw.regs[MTK_DPMAIF_WIN_INFRACFG_AO][MTK_IFRAO_DPMAIF_RST0_AO_V1 / 4U] ==
	       MTK_IFRAO_DPMAIF_RST_AO_V1_BIT);
	assert(hw.regs[MTK_DPMAIF_WIN_INFRACFG_AO][MTK_IFRAO_DPMAIF_RST1_AO_V1 / 4U] ==
	       MTK_IFRAO_DPMAIF_RST_AO_V1_BIT);

	mtk_dpmaif_plat_teardown(&st);
	assert_zero_leaks(&hw);
}

static void test_v0_reset_and_no_frg(void)
{
	struct sim_hw hw;
	struct mtk_dpmaif_plat_ops ops;
	struct mtk_dpmaif_plat_cfg cfg;
	struct mtk_dpmaif_plat_state st;

	sim_init(&hw);
	ops = make_ops(&hw);
	mtk_dpmaif_plat_cfg_init_defaults(&cfg);
	cfg.md_bank0_base = 0xd0000000ULL;
	cfg.hw_reset_ver = MTK_DPMAIF_HW_RESET_V0;
	cfg.enable_frg = false;
	cfg.cacheable_pit = false;
	cfg.poll_max_iters = 32U;

	assert(mtk_dpmaif_plat_probe_setup(&st, &cfg, &ops) == 0);
	assert(hw.dma_active == 6); /* PIT + BAT + 4 DRB (no FRG) */
	assert(st.frg_buf.va == NULL);
	assert((hw.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_DL_RDY_CHK_FRG / 4U] &
		MTK_DPMAIF_FRG_BAT_FEAT_EN) == 0U);
	assert(mtk_dpmaif_plat_add_dl_bat(&st, 10U, true) == -EOPNOTSUPP);

	mtk_dpmaif_plat_teardown(&st);
	assert_zero_leaks(&hw);
	assert(hw.regs[MTK_DPMAIF_WIN_INFRACFG_AO][MTK_IFRAO_DPMAIF_RST0_PD_V0 / 4U] ==
	       MTK_IFRAO_DPMAIF_RST_PD_V0_BIT);
	assert(hw.regs[MTK_DPMAIF_WIN_INFRACFG_AO][MTK_IFRAO_DPMAIF_RST1_PD_V0 / 4U] ==
	       MTK_IFRAO_DPMAIF_RST_PD_V0_BIT);
	assert(hw.regs[MTK_DPMAIF_WIN_INFRACFG_AO][MTK_IFRAO_DPMAIF_RST0_AO_V0 / 4U] ==
	       MTK_IFRAO_DPMAIF_RST_AO_V0_BIT);
	assert(hw.regs[MTK_DPMAIF_WIN_INFRACFG_AO][MTK_IFRAO_DPMAIF_RST1_AO_V0 / 4U] ==
	       MTK_IFRAO_DPMAIF_RST_AO_V0_BIT);
}

static void test_doorbells_status_and_irq(void)
{
	struct sim_hw hw;
	struct mtk_dpmaif_plat_ops ops;
	struct mtk_dpmaif_plat_cfg cfg;
	struct mtk_dpmaif_plat_state st;
	struct mtk_dpmaif_irq_snapshot snap;
	u16 ridx = 0U;
	u32 pit_widx = 0U;

	sim_init(&hw);
	ops = make_ops(&hw);
	mtk_dpmaif_plat_cfg_init_defaults(&cfg);
	cfg.md_bank0_base = 0xd0000000ULL;
	cfg.poll_max_iters = 16U;

	assert(mtk_dpmaif_plat_probe_setup(&st, &cfg, &ops) == 0);
	assert(hw.dma_sync_dev_calls == 1U); /* cacheable PIT synced for device */

	/* BAT & FRG doorbells + ring bounds */
	assert(mtk_dpmaif_plat_add_dl_bat(&st, 8191U, false) == 0);
	assert(st.bat_ring.wr_idx == 8191U);
	assert(mtk_dpmaif_plat_add_dl_bat(&st, 1U, false) == -ENOSPC);

	/* Advance HW BAT read index to 4096 and wrap write */
	hw.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_DL_BAT_STA2 / 4U] = 4096U;
	assert(mtk_dpmaif_plat_read_dl_bat_ridx(&st, false, &ridx) == 0);
	assert(ridx == 4096U);
	assert(mtk_dpmaif_plat_add_dl_bat(&st, 100U, false) == 0);
	assert(st.bat_ring.wr_idx == 99U);

	/* FRG BAT doorbell */
	assert(mtk_dpmaif_plat_add_dl_bat(&st, 500U, true) == 0);
	assert(st.frg_ring.wr_idx == 500U);

	/* PIT doorbell & HW widx bounds */
	assert(mtk_dpmaif_plat_add_dl_pit(&st, 128U) == 0);
	assert(mtk_dpmaif_plat_add_dl_pit(&st, 16384U) == -EINVAL);
	hw.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_DL_PIT_STA3 / 4U] = 1234U;
	assert(mtk_dpmaif_plat_read_dl_pit_widx(&st, &pit_widx) == 0);
	assert(pit_widx == 1234U);
	hw.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_DL_PIT_STA3 / 4U] = 16384U;
	assert(mtk_dpmaif_plat_read_dl_pit_widx(&st, &pit_widx) == -ERANGE);

	/* UL DRB doorbell: 3 entries = 6 words, wrap, odd-word rejection */
	assert(mtk_dpmaif_plat_add_ul_drb(&st, 0U, 2047U) == 0);
	assert(st.drb_ring[0].wr_idx == 2047U);
	assert(mtk_dpmaif_plat_add_ul_drb(&st, 0U, 1U) == -ENOSPC);
	hw.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_UL_CH_STA(0U) / 4U] =
		(200U << 16);
	assert(mtk_dpmaif_plat_read_ul_drb_ridx(&st, 0U, &ridx) == 0);
	assert(ridx == 100U);
	assert(mtk_dpmaif_plat_add_ul_drb(&st, 0U, 3U) == 0);
	assert(st.drb_ring[0].wr_idx == 2U);
	assert(mtk_dpmaif_plat_add_ul_drb(&st, 4U, 1U) == -EINVAL);

	hw.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_UL_CH_STA(0U) / 4U] =
		(101U << 16); /* odd 4B word count */
	assert(mtk_dpmaif_plat_read_ul_drb_ridx(&st, 0U, &ridx) == -EINVAL);
	hw.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_AO_UL_CH_STA(0U) / 4U] =
		(4096U << 16); /* >= drb_size_cnt (2048) */
	assert(mtk_dpmaif_plat_read_ul_drb_ridx(&st, 0U, &ridx) == -ERANGE);

	/* IRQ snapshot & W1C handling (unmasked vs masked + error counters) */
	hw.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_PD_AP_IP_BUSY / 4U] = 0x1U;
	hw.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_PD_AP_UL_L2TISAR0 / 4U] =
		MTK_DPMAIF_UL_INT_LEN_ERR_MSK | (1U << 5); /* bit 5 masked */
	hw.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_PD_AP_DL_L2TISAR0 / 4U] =
		MTK_DPMAIF_DL_INT_QDONE_MSK | MTK_DPMAIF_DL_INT_MTU_ERR_MSK;

	assert(mtk_dpmaif_plat_handle_irq(&st, &snap) == 0);
	assert(snap.ip_busy == 0x1U);
	assert(snap.ul_isr == MTK_DPMAIF_UL_INT_LEN_ERR_MSK);
	assert(snap.dl_isr == (MTK_DPMAIF_DL_INT_QDONE_MSK |
			       MTK_DPMAIF_DL_INT_MTU_ERR_MSK));
	assert(snap.ul_err == true && snap.dl_err == true);
	assert(st.ul_err_cnt == 1U && st.dl_err_cnt == 1U);
	assert(hw.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_PD_AP_IP_BUSY / 4U] == 0U);
	assert(hw.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_PD_AP_DL_L2TISAR0 / 4U] == 0U);
	assert(hw.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_PD_AP_UL_L2TISAR0 / 4U] ==
	       (1U << 5)); /* masked bit untouched */

	/* L2 mask/unmask & IP_BUSY clear helpers */
	assert(mtk_dpmaif_plat_mask_dl_rx(&st) == 0);
	assert((hw.regs[MTK_DPMAIF_WIN_AO_UL][MTK_DPMAIF_AO_UL_APDL_L2TIMR0 / 4U] &
		MTK_DPMAIF_DL_INT_QDONE_MSK) != 0U);
	assert(mtk_dpmaif_plat_unmask_dl_rx(&st) == 0);
	assert((hw.regs[MTK_DPMAIF_WIN_AO_UL][MTK_DPMAIF_AO_UL_APDL_L2TIMR0 / 4U] &
		MTK_DPMAIF_DL_INT_QDONE_MSK) == 0U);

	assert(mtk_dpmaif_plat_mask_ul_tx(&st, 2U) == 0);
	assert((hw.regs[MTK_DPMAIF_WIN_AO_UL][MTK_DPMAIF_AO_UL_AP_L2TIMR0 / 4U] &
		(1U << 2)) != 0U);
	assert(mtk_dpmaif_plat_unmask_ul_tx(&st, 2U) == 0);
	assert((hw.regs[MTK_DPMAIF_WIN_AO_UL][MTK_DPMAIF_AO_UL_AP_L2TIMR0 / 4U] &
		(1U << 2)) == 0U);
	assert(mtk_dpmaif_plat_mask_ul_tx(&st, 4U) == -EINVAL);
	assert(mtk_dpmaif_plat_unmask_ul_tx(&st, 4U) == -EINVAL);

	hw.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_PD_AP_IP_BUSY / 4U] = 0x3U;
	assert(mtk_dpmaif_plat_clr_ip_busy(&st) == 0);
	assert(hw.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_PD_AP_IP_BUSY / 4U] == 0U);

	/* Post-write BAT doorbell NOT_READY timeout does not advance wr_idx */
	hw.stick_mask_win = MTK_DPMAIF_WIN_PD_UL;
	hw.stick_mask_off = MTK_DPMAIF_PD_DL_BAT_ADD;
	hw.stick_mask_val = MTK_DPMAIF_DL_ADD_NOT_READY;
	hw.stick_mask_active = true;
	assert(mtk_dpmaif_plat_add_dl_bat(&st, 1U, false) == -ETIMEDOUT);
	assert(st.bat_ring.wr_idx == 99U);
	hw.stick_mask_active = false;
	hw.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_PD_DL_BAT_ADD / 4U] = 0U;

	/* Explicit DL BAT enable/disable uses INIT_EN only (never ALLSET) */
	assert(mtk_dpmaif_plat_set_dl_bat_en(&st, true, true) == 0);
	assert((hw.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_PD_DL_BAT_INIT_CON1 / 4U] &
		MTK_DPMAIF_BAT_EN_MSK) != 0U);
	assert((hw.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_PD_DL_BAT_INIT / 4U] &
		(MTK_DPMAIF_DL_BAT_INIT_ALLSET | MTK_DPMAIF_DL_BAT_FRG_INIT)) ==
	       MTK_DPMAIF_DL_BAT_FRG_INIT);
	assert(mtk_dpmaif_plat_set_dl_bat_en(&st, true, false) == 0);
	assert((hw.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_PD_DL_BAT_INIT_CON1 / 4U] &
		MTK_DPMAIF_BAT_EN_MSK) != 0U);
	assert((hw.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_PD_DL_BAT_INIT / 4U] &
		(MTK_DPMAIF_DL_BAT_INIT_ALLSET | MTK_DPMAIF_DL_BAT_FRG_INIT)) == 0U);
	assert(mtk_dpmaif_plat_set_dl_bat_en(&st, false, false) == 0);
	assert((hw.regs[MTK_DPMAIF_WIN_PD_UL][MTK_DPMAIF_PD_DL_BAT_INIT_CON1 / 4U] &
		MTK_DPMAIF_BAT_EN_MSK) == 0U);

	/* Explicit disable_irq is idempotent with teardown */
	mtk_dpmaif_plat_disable_irq(&st);
	assert(hw.irq_enabled == 0 && !st.irq_enabled);
	mtk_dpmaif_plat_disable_irq(&st);
	assert(hw.irq_enabled == 0);

	mtk_dpmaif_plat_teardown(&st);
	assert_zero_leaks(&hw);
}

static void test_error_unwinding_matrix(void)
{
	struct sim_hw hw;
	struct mtk_dpmaif_plat_ops ops;
	struct mtk_dpmaif_plat_cfg cfg;
	struct mtk_dpmaif_plat_state st;
	int i;

	mtk_dpmaif_plat_cfg_init_defaults(&cfg);
	cfg.md_bank0_base = 0xd0000000ULL;
	cfg.poll_max_iters = 4U;

	/* 1. get_clks failure */
	sim_init(&hw);
	ops = make_ops(&hw);
	hw.fail_get_clks_rc = -EPROBE_DEFER;
	assert(mtk_dpmaif_plat_probe_setup(&st, &cfg, &ops) == -EPROBE_DEFER);
	assert_zero_leaks(&hw);

	/* 2. map_mmio failure */
	sim_init(&hw);
	hw.fail_map_mmio_rc = -ENOMEM;
	assert(mtk_dpmaif_plat_probe_setup(&st, &cfg, &ops) == -ENOMEM);
	assert_zero_leaks(&hw);

	/* 3. DMA allocation failure at every one of the 7 ring allocations */
	for (i = 1; i <= 7; i++) {
		sim_init(&hw);
		hw.fail_dma_on_call = i;
		hw.fail_dma_rc = -ENOMEM;
		assert(mtk_dpmaif_plat_probe_setup(&st, &cfg, &ops) == -ENOMEM);
		assert_zero_leaks(&hw);
	}

	/* 4. Bad DMA address (>40-bit) and NULL DMA VA */
	sim_init(&hw);
	hw.inject_bad_dma_addr = true;
	assert(mtk_dpmaif_plat_probe_setup(&st, &cfg, &ops) == -EFAULT);
	assert_zero_leaks(&hw);

	sim_init(&hw);
	hw.inject_null_dma_va = true;
	assert(mtk_dpmaif_plat_probe_setup(&st, &cfg, &ops) == -EFAULT);
	assert_zero_leaks(&hw);

	/* 5. request_irq failure */
	sim_init(&hw);
	hw.fail_req_irq_rc = -EBUSY;
	assert(mtk_dpmaif_plat_probe_setup(&st, &cfg, &ops) == -EBUSY);
	assert_zero_leaks(&hw);

	/* 6. enable_clks failure */
	sim_init(&hw);
	hw.fail_en_clks_rc = -EIO;
	assert(mtk_dpmaif_plat_probe_setup(&st, &cfg, &ops) == -EIO);
	assert_zero_leaks(&hw);

	/* 7. Sticky poll timeout unwinding at every HW handshake point */
	{
		struct {
			u32 win;
			u32 off;
			u32 val;
		} timeouts[] = {
			{ MTK_DPMAIF_WIN_PD_UL, MTK_DPMAIF_PD_AP_MEM_CLR,
			  MTK_DPMAIF_MEM_CLR_MASK },
			{ MTK_DPMAIF_WIN_AO_UL, MTK_DPMAIF_AO_UL_AP_L2TIMR0,
			  MTK_DPMAIF_AP_UL_L2INTR_EN_MSK },
			{ MTK_DPMAIF_WIN_AO_UL, MTK_DPMAIF_AO_UL_APDL_L2TIMR0,
			  MTK_DPMAIF_AP_DL_L2INTR_EN_MSK },
			{ MTK_DPMAIF_WIN_PD_UL, MTK_DPMAIF_PD_DL_PIT_INIT,
			  MTK_DPMAIF_DL_PIT_INIT_NOT_RDY },
			{ MTK_DPMAIF_WIN_PD_UL, MTK_DPMAIF_PD_DL_BAT_INIT,
			  MTK_DPMAIF_DL_BAT_INIT_NOT_RDY },
			{ MTK_DPMAIF_WIN_PD_UL, MTK_DPMAIF_PD_AP_OVERWRITE_CFG,
			  MTK_DPMAIF_SRAM_SYNC_MASK },
		};
		size_t t;

		for (t = 0; t < sizeof(timeouts) / sizeof(timeouts[0]); t++) {
			sim_init(&hw);
			hw.stick_mask_win = timeouts[t].win;
			hw.stick_mask_off = timeouts[t].off;
			hw.stick_mask_val = timeouts[t].val;
			hw.stick_mask_active = true;
			hw.regs[timeouts[t].win][timeouts[t].off / 4U] |=
				timeouts[t].val;
			assert(mtk_dpmaif_plat_probe_setup(&st, &cfg, &ops) ==
			       -ETIMEDOUT);
			assert(!st.hw_initialized);
			assert_zero_leaks(&hw);
			assert(hw.regs[MTK_DPMAIF_WIN_INFRACFG][MTK_INFRACFG_DPMAIF_RST0_PD_V1 / 4U] ==
			       MTK_INFRACFG_DPMAIF_RST_PD_V1);
		}
	}
}

int main(void)
{
	test_clk_names_and_cfg_bounds();
	test_bus_remap_encoding();
	test_full_init_and_cleanup_v1();
	test_v0_reset_and_no_frg();
	test_doorbells_status_and_irq();
	test_error_unwinding_matrix();
	printf("test_mtk_dpmaif_plat C harness: ALL OK\n");
	return 0;
}
"""


class TestMtkDpmaifPlat(unittest.TestCase):
    def test_host_c_suite_compiles_and_passes(self) -> None:
        cc = _find_compiler()
        self.assertIsNotNone(cc, "clang or gcc required for host tests")

        with tempfile.TemporaryDirectory() as tmp:
            tdir = Path(tmp)
            inc_dir = tdir / "include"
            _write_shims(inc_dir)

            harness_c = tdir / "harness.c"
            harness_c.write_text(C_HARNESS)
            bin_path = tdir / "harness"

            cmd = [
                cc,
                "-Wall",
                "-Wextra",
                "-Werror",
                "-std=gnu11",
                f"-I{inc_dir}",
                f"-I{PLAT_C.parent}",
                str(DESC_C),
                str(PLAT_C),
                str(harness_c),
                "-o",
                str(bin_path),
            ]
            res = subprocess.run(cmd, capture_output=True, text=True, check=False)
            self.assertEqual(res.returncode, 0, msg=res.stderr)

            run = subprocess.run([str(bin_path)], capture_output=True, text=True, check=False)
            self.assertEqual(run.returncode, 0, msg=run.stdout + run.stderr)
            self.assertIn("ALL OK", run.stdout)

    def test_kconfig_makefile_defconfig_and_guards(self) -> None:
        kconfig_text = KCONFIG.read_text()
        m_plat = re.search(
            r"config MTK_DPMAIF_PLAT\b(?P<body>.*?)(?=\nconfig |\nendmenu|\Z)",
            kconfig_text,
            re.S,
        )
        self.assertIsNotNone(m_plat)
        self.assertRegex(m_plat.group("body"), r"\bdefault\s+n\b")
        self.assertRegex(m_plat.group("body"), r"\bdepends on\s+MTK_DPMAIF_DESC\b")

        m_boot = re.search(
            r"config MTK_MD1_BOOT\b(?P<body>.*?)(?=\nconfig |\nendmenu|\Z)",
            kconfig_text,
            re.S,
        )
        self.assertIsNotNone(m_boot)
        self.assertRegex(m_boot.group("body"), r"\bdefault\s+n\b")
        self.assertRegex(m_boot.group("body"), r"\bselect\s+MTK_DPMAIF_PLAT\b")

        makefile_text = MAKEFILE.read_text()
        self.assertIn("obj-$(CONFIG_MTK_DPMAIF_PLAT) += mtk-dpmaif-plat.o", makefile_text)

        defconfig_text = DEFCONFIG.read_text()
        self.assertNotIn("CONFIG_MTK_DPMAIF_PLAT=y", defconfig_text)
        self.assertNotIn("CONFIG_MTK_DPMAIF_PLAT=m", defconfig_text)
        self.assertNotIn("CONFIG_MTK_MD1_BOOT=y", defconfig_text)
        self.assertNotIn("CONFIG_MTK_MD1_BOOT=m", defconfig_text)

        plat_src = PLAT_C.read_text()
        for forbidden in (
            r"(?<!->)\bioremap\s*\(",
            r"(?<!->)\bof_iomap\s*\(",
            r"(?<!->)\bwritel\s*\(",
            r"(?<!->)\breadl\s*\(",
            r"(?<!->)\brequest_irq\s*\(",
            r"(?<!->)\barm_smccc_smc\s*\(",
            r"(?<!->)\bdma_map_\w*\s*\(",
            r"(?<!->)\bdma_alloc_\w*\s*\(",
            r"(?<!->)\bregister_netdev\s*\(",
            r"(?<!->)\bwwan_register_ops\s*\(",
        ):
            self.assertIsNone(re.search(forbidden, plat_src), msg=forbidden)

        boot_src = MD1_BOOT_C.read_text()
        self.assertIn("static bool allow_dpmaif_probe;", boot_src)
        self.assertIn("module_param(allow_dpmaif_probe, bool, 0444);", boot_src)
        self.assertNotIn("wwan_register_ops", boot_src)
        self.assertNotIn("register_netdev", boot_src)

        setup_body = boot_src.split("mtk_md1_setup_dpmaif(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("if (!allow_md1_release || !allow_dpmaif_probe)", setup_body)
        self.assertIn("return -EPERM;", setup_body)


if __name__ == "__main__":
    unittest.main()
