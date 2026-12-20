// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2026 Omnipha
 *
 * Bounded DPMAIF v3 platform-probe resource setup, clock/reset/IRQ lifecycle,
 * and descriptor/doorbell plumbing for MediaTek MT6855 / Gen97 (#97).
 *
 * Delegates MMIO, clock, IRQ, DMA, and delay primitives through
 * struct mtk_dpmaif_plat_ops so the entire initialization, doorbell, error-
 * unwinding, and cleanup paths can be verified on-host with synthetic fixtures.
 */

#include <linux/errno.h>
#include <linux/export.h>
#include <linux/module.h>
#include <linux/string.h>
#include <linux/types.h>

#include "mtk-dpmaif-desc.h"
#include "mtk-dpmaif-plat.h"

/* Required DPMAIF clocks (ccci_hif_dpmaif_v3.c:86-91) */
static const char *const mtk_dpmaif_clk_name_tbl[MTK_DPMAIF_NUM_CLKS] = {
	"infra-dpmaif-clk",
	"infra-dpmaif-blk-clk",
	"infra-dpmaif-rg-mmw-clk",
};

const char *const *mtk_dpmaif_plat_clk_names(size_t *count_out)
{
	if (count_out)
		*count_out = MTK_DPMAIF_NUM_CLKS;

	return mtk_dpmaif_clk_name_tbl;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_plat_clk_names);

static u32 dpmaif_rd32(const struct mtk_dpmaif_plat_state *st,
		       enum mtk_dpmaif_mmio_win win, u32 off)
{
	return st->ops->read32(st->ops->priv, win, off);
}

static void dpmaif_wr32(const struct mtk_dpmaif_plat_state *st,
			enum mtk_dpmaif_mmio_win win, u32 off, u32 val)
{
	st->ops->write32(st->ops->priv, win, off, val);
}

static void dpmaif_rmw32(const struct mtk_dpmaif_plat_state *st,
			 enum mtk_dpmaif_mmio_win win, u32 off,
			 u32 clr_mask, u32 set_mask)
{
	u32 val = dpmaif_rd32(st, win, off);

	val = (val & ~clr_mask) | set_mask;
	dpmaif_wr32(st, win, off, val);
}

static void dpmaif_delay_us(const struct mtk_dpmaif_plat_state *st,
			    unsigned int usecs)
{
	if (st->ops->udelay)
		st->ops->udelay(st->ops->priv, usecs);
}

static int dpmaif_poll_mask_clear(const struct mtk_dpmaif_plat_state *st,
				  enum mtk_dpmaif_mmio_win win, u32 off,
				  u32 mask)
{
	u32 i;

	for (i = 0; i < st->cfg.poll_max_iters; i++) {
		if ((dpmaif_rd32(st, win, off) & mask) == 0U)
			return 0;
		dpmaif_delay_us(st, 1U);
	}

	return -ETIMEDOUT;
}

static int dpmaif_poll_mask_set(const struct mtk_dpmaif_plat_state *st,
				enum mtk_dpmaif_mmio_win win, u32 off,
				u32 mask)
{
	u32 i;

	for (i = 0; i < st->cfg.poll_max_iters; i++) {
		if ((dpmaif_rd32(st, win, off) & mask) == mask)
			return 0;
		dpmaif_delay_us(st, 1U);
	}

	return -ETIMEDOUT;
}

static int dpmaif_poll_mask_not_all(const struct mtk_dpmaif_plat_state *st,
				    enum mtk_dpmaif_mmio_win win, u32 off,
				    u32 mask)
{
	u32 i;

	for (i = 0; i < st->cfg.poll_max_iters; i++) {
		if ((dpmaif_rd32(st, win, off) & mask) != mask)
			return 0;
		dpmaif_delay_us(st, 1U);
	}

	return -ETIMEDOUT;
}

static bool dpmaif_ops_valid(const struct mtk_dpmaif_plat_ops *ops)
{
	if (!ops)
		return false;

	return ops->get_clks && ops->put_clks &&
	       ops->enable_clks && ops->disable_clks &&
	       ops->map_mmio && ops->unmap_mmio &&
	       ops->request_irq && ops->free_irq &&
	       ops->enable_irq && ops->disable_irq &&
	       ops->dma_alloc && ops->dma_free &&
	       ops->read32 && ops->write32;
}

void mtk_dpmaif_plat_cfg_init_defaults(struct mtk_dpmaif_plat_cfg *cfg)
{
	if (!cfg)
		return;

	memset(cfg, 0, sizeof(*cfg));
	cfg->dpmaif_ver = MTK_DPMAIF_VER_V3;
	cfg->dpmaif_cap = MTK_DPMAIF_CAP_PIT_DEG;
	cfg->hw_reset_ver = MTK_DPMAIF_HW_RESET_V1;
	cfg->net_spd_ver = 7U;
	cfg->dl_bat_entry_size = MTK_DPMAIF_DEFAULT_BAT_ENTRIES;
	cfg->dl_pit_entry_size = MTK_DPMAIF_DEFAULT_PIT_ENTRIES;
	cfg->ul_drb_entry_size = MTK_DPMAIF_DEFAULT_DRB_ENTRIES;
	cfg->rxq_num = MTK_DPMAIF_V3_RXQ_NUM;
	cfg->txq_num = MTK_DPMAIF_V3_TXQ_NUM;
	cfg->poll_max_iters = MTK_DPMAIF_DEFAULT_POLL_ITERS;
	cfg->enable_frg = true;
	cfg->enable_rx_csum = true;
	cfg->cacheable_pit = true;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_plat_cfg_init_defaults);

int mtk_dpmaif_plat_validate_cfg(struct mtk_dpmaif_plat_cfg *cfg)
{
	u64 remap_span;

	if (!cfg)
		return -EINVAL;

	if (cfg->dpmaif_ver != MTK_DPMAIF_VER_V3)
		return -EOPNOTSUPP;

	if (cfg->hw_reset_ver != MTK_DPMAIF_HW_RESET_V0 &&
	    cfg->hw_reset_ver != MTK_DPMAIF_HW_RESET_V1)
		return -EINVAL;

	if (cfg->dl_bat_entry_size == 0U)
		cfg->dl_bat_entry_size = MTK_DPMAIF_FALLBACK_BAT_ENTRIES;

	if (cfg->dl_bat_entry_size < MTK_DPMAIF_MIN_RING_ENTRIES ||
	    cfg->dl_bat_entry_size > MTK_DPMAIF_MAX_BAT_ENTRIES)
		return -EINVAL;

	if (cfg->dl_pit_entry_size == 0U)
		cfg->dl_pit_entry_size = cfg->dl_bat_entry_size * 2U;

	if (cfg->dl_pit_entry_size != cfg->dl_bat_entry_size * 2U ||
	    cfg->dl_pit_entry_size > MTK_DPMAIF_MAX_PIT_ENTRIES)
		return -EINVAL;

	if (cfg->ul_drb_entry_size < MTK_DPMAIF_MIN_RING_ENTRIES ||
	    cfg->ul_drb_entry_size > MTK_DPMAIF_MAX_DRB_ENTRIES)
		return -EINVAL;

	if (cfg->rxq_num != MTK_DPMAIF_V3_RXQ_NUM)
		return -EINVAL;

	if (cfg->txq_num == 0U || cfg->txq_num > MTK_DPMAIF_V3_TXQ_NUM)
		return -EINVAL;

	if (cfg->poll_max_iters == 0U)
		return -EINVAL;

	remap_span = (u64)MTK_DPMAIF_MD_REMAP_SLOTS * MTK_DPMAIF_MD_BANK_STEP;
	if (cfg->md_bank0_base == 0ULL ||
	    (cfg->md_bank0_base & (MTK_DPMAIF_MD_BANK_STEP - 1ULL)) != 0ULL)
		return -EINVAL;

	if (cfg->md_bank0_base > (1ULL << 34) - remap_span)
		return -ERANGE;

	return 0;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_plat_validate_cfg);

/*
 * Encodes the 24 x 32 MiB MD Bank0/1/4 bus-remap slots into 8 registers
 * (dpmaif_drv_v3.c:810-888): Bank0[0..7] and Bank1[0..7] enabled, Bank4[0..7]
 * left disabled.
 */
int mtk_dpmaif_plat_encode_bus_remap(u64 md_bank0_base,
				     u32 regs[MTK_DPMAIF_REMAP_REG_COUNT])
{
	u64 remap_span;
	u32 r;

	if (!regs)
		return -EINVAL;

	remap_span = (u64)MTK_DPMAIF_MD_REMAP_SLOTS * MTK_DPMAIF_MD_BANK_STEP;
	if (md_bank0_base == 0ULL ||
	    (md_bank0_base & (MTK_DPMAIF_MD_BANK_STEP - 1ULL)) != 0ULL)
		return -EINVAL;
	if (md_bank0_base > (1ULL << 34) - remap_span)
		return -ERANGE;

	for (r = 0; r < MTK_DPMAIF_REMAP_REG_COUNT; r++) {
		u32 k, val = 0U;

		for (k = 0; k < 3U; k++) {
			u32 slot = r * 3U + k;
			u64 addr = md_bank0_base +
				   (u64)slot * MTK_DPMAIF_MD_BANK_STEP;
			u32 shift = k * 10U;
			u32 field = (u32)((addr >> 24) & 0x3feULL);

			val |= field << shift;
			if (slot < MTK_DPMAIF_MD_REMAP_EN_SLOTS)
				val |= 1U << shift;
		}
		regs[r] = val;
	}

	return 0;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_plat_encode_bus_remap);

static int dpmaif_alloc_ring_buf(struct mtk_dpmaif_plat_state *st,
				 size_t entries, size_t desc_bytes,
				 bool cacheable,
				 struct mtk_dpmaif_dma_buf *buf,
				 struct mtk_dpmaif_ring *ring)
{
	size_t bytes;
	int ret;

	if (entries > ((size_t)-1) / desc_bytes)
		return -EOVERFLOW;

	bytes = entries * desc_bytes;
	ret = st->ops->dma_alloc(st->ops->priv, bytes, cacheable, buf);
	if (ret)
		return ret;

	if (!buf->va || buf->size < bytes ||
	    buf->dma_addr > MTK_DPMAIF_MAX_DMA_ADDR) {
		st->ops->dma_free(st->ops->priv, buf);
		memset(buf, 0, sizeof(*buf));
		return -EFAULT;
	}

	memset(buf->va, 0, bytes);
	if (cacheable && st->ops->dma_sync_dev)
		st->ops->dma_sync_dev(st->ops->priv, buf);
	ret = mtk_dpmaif_ring_init(ring, (u32)entries);
	if (ret) {
		st->ops->dma_free(st->ops->priv, buf);
		memset(buf, 0, sizeof(*buf));
		return ret;
	}

	return 0;
}

static void dpmaif_free_all_rings(struct mtk_dpmaif_plat_state *st)
{
	u32 q;

	for (q = 0; q < MTK_DPMAIF_V3_TXQ_NUM; q++) {
		if (st->drb_buf[q].va) {
			st->ops->dma_free(st->ops->priv, &st->drb_buf[q]);
			memset(&st->drb_buf[q], 0, sizeof(st->drb_buf[q]));
		}
		memset(&st->drb_ring[q], 0, sizeof(st->drb_ring[q]));
	}

	if (st->frg_buf.va) {
		st->ops->dma_free(st->ops->priv, &st->frg_buf);
		memset(&st->frg_buf, 0, sizeof(st->frg_buf));
	}
	memset(&st->frg_ring, 0, sizeof(st->frg_ring));

	if (st->bat_buf.va) {
		st->ops->dma_free(st->ops->priv, &st->bat_buf);
		memset(&st->bat_buf, 0, sizeof(st->bat_buf));
	}
	memset(&st->bat_ring, 0, sizeof(st->bat_ring));

	if (st->pit_buf.va) {
		st->ops->dma_free(st->ops->priv, &st->pit_buf);
		memset(&st->pit_buf, 0, sizeof(st->pit_buf));
	}
	memset(&st->pit_ring, 0, sizeof(st->pit_ring));
}

static int dpmaif_alloc_all_rings(struct mtk_dpmaif_plat_state *st)
{
	u32 q;
	int ret;

	ret = dpmaif_alloc_ring_buf(st, st->cfg.dl_pit_entry_size,
				    MTK_DPMAIF_DL_PIT_SIZE,
				    st->cfg.cacheable_pit,
				    &st->pit_buf, &st->pit_ring);
	if (ret)
		return ret;

	ret = dpmaif_alloc_ring_buf(st, st->cfg.dl_bat_entry_size,
				    MTK_DPMAIF_DL_BAT_SIZE, false,
				    &st->bat_buf, &st->bat_ring);
	if (ret)
		goto err_free;

	if (st->cfg.enable_frg) {
		ret = dpmaif_alloc_ring_buf(st, st->cfg.dl_bat_entry_size,
					    MTK_DPMAIF_DL_BAT_SIZE, false,
					    &st->frg_buf, &st->frg_ring);
		if (ret)
			goto err_free;
	}

	for (q = 0; q < st->cfg.txq_num; q++) {
		ret = dpmaif_alloc_ring_buf(st, st->cfg.ul_drb_entry_size,
					    MTK_DPMAIF_UL_DRB_SIZE, false,
					    &st->drb_buf[q], &st->drb_ring[q]);
		if (ret)
			goto err_free;
	}

	return 0;

err_free:
	dpmaif_free_all_rings(st);
	return ret;
}

static int dpmaif_common_hw_init(struct mtk_dpmaif_plat_state *st)
{
	u32 remap_regs[MTK_DPMAIF_REMAP_REG_COUNT];
	u32 r;
	int ret;

	/* drv3_dpmaif_sram_init (dpmaif_drv_v3.c:780-790) */
	dpmaif_rmw32(st, MTK_DPMAIF_WIN_PD_UL, MTK_DPMAIF_PD_AP_MEM_CLR,
		     0U, MTK_DPMAIF_MEM_CLR_MASK);
	ret = dpmaif_poll_mask_clear(st, MTK_DPMAIF_WIN_PD_UL,
				     MTK_DPMAIF_PD_AP_MEM_CLR,
				     MTK_DPMAIF_MEM_CLR_MASK);
	if (ret)
		return ret;

	/* drv3_dpmaif_common_hw_init (dpmaif_drv_v3.c:890-904) */
	dpmaif_wr32(st, MTK_DPMAIF_WIN_PD_UL, MTK_DPMAIF_PD_AP_CG_EN,
		    MTK_DPMAIF_CG_EN_ALL);

	ret = mtk_dpmaif_plat_encode_bus_remap(st->cfg.md_bank0_base,
					       remap_regs);
	if (ret)
		return ret;

	for (r = 0; r < MTK_DPMAIF_REMAP_REG_COUNT; r++)
		dpmaif_wr32(st, MTK_DPMAIF_WIN_PD_UL,
			    MTK_DPMAIF_AO_MISC_REMAP(r), remap_regs[r]);

	dpmaif_wr32(st, MTK_DPMAIF_WIN_AO_UL, MTK_DPMAIF_AO_UL_AP_L1TIMR0,
		    MTK_DPMAIF_L1_INTR_MASK_VAL);
	dpmaif_wr32(st, MTK_DPMAIF_WIN_PD_UL, MTK_DPMAIF_PD_DL_RESERVE_RW,
		    MTK_DPMAIF_PWR_FLAG_ON);

	return 0;
}

static int dpmaif_intr_hw_init(struct mtk_dpmaif_plat_state *st)
{
	int ret;

	/* drv3_dpmaif_intr_hw_init (dpmaif_drv_v3.c:1050-1103) */
	dpmaif_wr32(st, MTK_DPMAIF_WIN_PD_UL, MTK_DPMAIF_PD_AP_UL_L2TISAR0,
		    0xffffffffU);
	dpmaif_wr32(st, MTK_DPMAIF_WIN_AO_UL, MTK_DPMAIF_AO_UL_AP_L2TIMCR0,
		    MTK_DPMAIF_AP_UL_L2INTR_EN_MSK);
	dpmaif_wr32(st, MTK_DPMAIF_WIN_AO_UL, MTK_DPMAIF_AO_UL_AP_L2TIMSR0,
		    ~MTK_DPMAIF_AP_UL_L2INTR_EN_MSK);

	ret = dpmaif_poll_mask_not_all(st, MTK_DPMAIF_WIN_AO_UL,
				       MTK_DPMAIF_AO_UL_AP_L2TIMR0,
				       MTK_DPMAIF_AP_UL_L2INTR_EN_MSK);
	if (ret)
		return ret;

	dpmaif_wr32(st, MTK_DPMAIF_WIN_PD_UL, MTK_DPMAIF_PD_AP_DL_L2TISAR0,
		    0xffffffffU);
	dpmaif_wr32(st, MTK_DPMAIF_WIN_AO_UL, MTK_DPMAIF_AO_UL_APDL_L2TIMCR0,
		    MTK_DPMAIF_AP_DL_L2INTR_EN_MSK);
	dpmaif_wr32(st, MTK_DPMAIF_WIN_AO_UL, MTK_DPMAIF_AO_UL_APDL_L2TIMSR0,
		    ~MTK_DPMAIF_AP_DL_L2INTR_EN_MSK);

	ret = dpmaif_poll_mask_not_all(st, MTK_DPMAIF_WIN_AO_UL,
				       MTK_DPMAIF_AO_UL_APDL_L2TIMR0,
				       MTK_DPMAIF_AP_DL_L2INTR_EN_MSK);
	if (ret)
		return ret;

	dpmaif_wr32(st, MTK_DPMAIF_WIN_PD_UL, MTK_DPMAIF_PD_AP_IP_BUSY,
		    0xffffffffU);
	dpmaif_wr32(st, MTK_DPMAIF_WIN_AO_UL, MTK_DPMAIF_AO_UL_IP_BUSY_MASK,
		    1U);

	return 0;
}

static int dpmaif_rx_hw_init(struct mtk_dpmaif_plat_state *st)
{
	u32 addr_hi, remain_unit;
	int ret;

	/* dpmaif_rx_hw_init (ccci_hif_dpmaif_v3.c:3012-3060, drv3:536-778) */
	remain_unit = MTK_DPMAIF_HW_BAT_REMAIN / 16U;
	dpmaif_rmw32(st, MTK_DPMAIF_WIN_PD_UL, MTK_DPMAIF_AO_DL_PKTINFO_CON0,
		     MTK_DPMAIF_BAT_BID_MAXCNT_MSK |
		     MTK_DPMAIF_BAT_REMAIN_MINSZ_MSK |
		     MTK_DPMAIF_CHK_RB_PITNUM_MSK,
		     ((MTK_DPMAIF_HW_PKT_BIDCNT << 16) &
		      MTK_DPMAIF_BAT_BID_MAXCNT_MSK) |
		     ((remain_unit << 8) & MTK_DPMAIF_BAT_REMAIN_MINSZ_MSK) |
		     (MTK_DPMAIF_HW_CHK_RB_PIT_NUM &
		      MTK_DPMAIF_CHK_RB_PITNUM_MSK));

	dpmaif_wr32(st, MTK_DPMAIF_WIN_PD_UL, MTK_DPMAIF_AO_DL_PKTINFO_CON1,
		    MTK_DPMAIF_HW_MTU_SIZE);

	dpmaif_rmw32(st, MTK_DPMAIF_WIN_PD_UL, MTK_DPMAIF_AO_DL_PKTINFO_CON2,
		     MTK_DPMAIF_PIT_CHK_NUM_MSK,
		     (MTK_DPMAIF_HW_CHK_PIT_NUM << 24) &
		     MTK_DPMAIF_PIT_CHK_NUM_MSK);

	/* 64-byte packet alignment + PIT burst enable (drv3:610-628,762-764) */
	dpmaif_rmw32(st, MTK_DPMAIF_WIN_PD_UL, MTK_DPMAIF_AO_DL_RDY_CHK_THRES,
		     MTK_DPMAIF_PKT_ALIGN_MSK | MTK_DPMAIF_PKT_ALIGN_EN |
		     MTK_DPMAIF_CHKSUM_ON_MSK,
		     MTK_DPMAIF_PKT_ALIGN_EN |
		     ((MTK_DPMAIF_HW_PKT_ALIGN64 << 22) &
		      MTK_DPMAIF_PKT_ALIGN_MSK) |
		     MTK_DPMAIF_PIT_BURST_EN_BIT |
		     (st->cfg.enable_rx_csum ? MTK_DPMAIF_CHKSUM_ON_MSK : 0U));

	/*
	 * Program DL PIT sequence wrap end to match expect_pit_seq modulo
	 * MTK_DPMAIF_DL_PIT_SEQ_VALUE (t7xx_dpmaif.c:697-704). Record reset
	 * and readback values so probe logs verify Gen97 silicon behavior.
	 */
	st->pit_seq_end_rst = dpmaif_rd32(st, MTK_DPMAIF_WIN_PD_UL,
					  MTK_DPMAIF_AO_DL_PIT_SEQ_END);
	dpmaif_wr32(st, MTK_DPMAIF_WIN_PD_UL, MTK_DPMAIF_AO_DL_PIT_SEQ_END,
		    (st->pit_seq_end_rst & ~MTK_DPMAIF_DL_PIT_SEQ_MSK) |
		    (MTK_DPMAIF_DL_PIT_SEQ_VALUE & MTK_DPMAIF_DL_PIT_SEQ_MSK));
	st->pit_seq_end_val = dpmaif_rd32(st, MTK_DPMAIF_WIN_PD_UL,
					  MTK_DPMAIF_AO_DL_PIT_SEQ_END);

	/* BAT cache enable (drv3_dpmaif_dl_set_performance:757-759) */
	dpmaif_rmw32(st, MTK_DPMAIF_WIN_PD_UL, MTK_DPMAIF_PD_DL_BAT_INIT_CON1,
		     0U, MTK_DPMAIF_BAT_CACHE_EN_BIT);

	/* PIT base, size, enable, and init_done (drv3:404-438,488-534) */
	dpmaif_wr32(st, MTK_DPMAIF_WIN_PD_UL, MTK_DPMAIF_PD_DL_PIT_INIT_CON0,
		    (u32)(st->pit_buf.dma_addr & 0xffffffffULL));
	addr_hi = (u32)((st->pit_buf.dma_addr >> 8) &
			MTK_DPMAIF_PIT_ADDRH_MSK);
	dpmaif_rmw32(st, MTK_DPMAIF_WIN_PD_UL, MTK_DPMAIF_PD_DL_PIT_INIT_CON1,
		     MTK_DPMAIF_PIT_ADDRH_MSK | MTK_DPMAIF_PIT_SIZE_MSK,
		     addr_hi | (st->cfg.dl_pit_entry_size &
				MTK_DPMAIF_PIT_SIZE_MSK));
	dpmaif_rmw32(st, MTK_DPMAIF_WIN_PD_UL, MTK_DPMAIF_PD_DL_PIT_INIT_CON3,
		     0U, MTK_DPMAIF_PIT_EN_MSK);

	ret = dpmaif_poll_mask_clear(st, MTK_DPMAIF_WIN_PD_UL,
				     MTK_DPMAIF_PD_DL_PIT_INIT,
				     MTK_DPMAIF_DL_PIT_INIT_NOT_RDY);
	if (ret)
		return ret;

	dpmaif_wr32(st, MTK_DPMAIF_WIN_PD_UL, MTK_DPMAIF_PD_DL_PIT_INIT,
		    MTK_DPMAIF_DL_PIT_INIT_EN | MTK_DPMAIF_DL_PIT_INIT_ALLSET);

	return dpmaif_poll_mask_clear(st, MTK_DPMAIF_WIN_PD_UL,
				      MTK_DPMAIF_PD_DL_PIT_INIT,
				      MTK_DPMAIF_DL_PIT_INIT_NOT_RDY);
}

static int dpmaif_bat_init_commit(struct mtk_dpmaif_plat_state *st,
				  u64 dma_addr, u32 entries, bool is_frag)
{
	u32 addr_hi, init_val;
	int ret;

	dpmaif_wr32(st, MTK_DPMAIF_WIN_PD_UL, MTK_DPMAIF_PD_DL_BAT_INIT_CON0,
		    (u32)(dma_addr & 0xffffffffULL));
	addr_hi = (u32)((dma_addr >> 8) & MTK_DPMAIF_BAT_ADDRH_MSK);
	dpmaif_rmw32(st, MTK_DPMAIF_WIN_PD_UL, MTK_DPMAIF_PD_DL_BAT_INIT_CON1,
		     MTK_DPMAIF_BAT_ADDRH_MSK | MTK_DPMAIF_BAT_SIZE_MSK |
		     MTK_DPMAIF_BAT_EN_MSK,
		     addr_hi | (entries & MTK_DPMAIF_BAT_SIZE_MSK));

	ret = dpmaif_poll_mask_clear(st, MTK_DPMAIF_WIN_PD_UL,
				     MTK_DPMAIF_PD_DL_BAT_INIT,
				     MTK_DPMAIF_DL_BAT_INIT_NOT_RDY);
	if (ret)
		return ret;

	init_val = MTK_DPMAIF_DL_BAT_INIT_EN | MTK_DPMAIF_DL_BAT_INIT_ALLSET;
	if (is_frag)
		init_val |= MTK_DPMAIF_DL_BAT_FRG_INIT;

	dpmaif_wr32(st, MTK_DPMAIF_WIN_PD_UL, MTK_DPMAIF_PD_DL_BAT_INIT,
		    init_val);

	return dpmaif_poll_mask_clear(st, MTK_DPMAIF_WIN_PD_UL,
				      MTK_DPMAIF_PD_DL_BAT_INIT,
				      MTK_DPMAIF_DL_BAT_INIT_NOT_RDY);
}

static int dpmaif_bat_hw_init(struct mtk_dpmaif_plat_state *st)
{
	u32 pkt_buf_sz, bufsz_units;
	int ret;

	/* ccci_dpmaif_bat_hw_init_v3 (dpmaif_bat_v3.c:1023-1064) */
	pkt_buf_sz = st->cfg.enable_frg ? MTK_DPMAIF_HW_BAT_PKTBUF_FRG :
					  MTK_DPMAIF_HW_BAT_PKTBUF_NOFRG;
	bufsz_units = pkt_buf_sz / 128U;

	dpmaif_rmw32(st, MTK_DPMAIF_WIN_PD_UL, MTK_DPMAIF_AO_DL_PKTINFO_CON2,
		     MTK_DPMAIF_BAT_BUF_SZ_MSK | MTK_DPMAIF_BAT_RSV_LEN_MSK,
		     ((bufsz_units << 8) & MTK_DPMAIF_BAT_BUF_SZ_MSK) |
		     (MTK_DPMAIF_HW_BAT_RSVLEN & MTK_DPMAIF_BAT_RSV_LEN_MSK));
	dpmaif_rmw32(st, MTK_DPMAIF_WIN_PD_UL, MTK_DPMAIF_AO_DL_RDY_CHK_THRES,
		     MTK_DPMAIF_BAT_CHECK_THRES_MSK,
		     (MTK_DPMAIF_HW_CHK_BAT_NUM << 16) &
		     MTK_DPMAIF_BAT_CHECK_THRES_MSK);

	ret = dpmaif_bat_init_commit(st, st->bat_buf.dma_addr,
				     st->cfg.dl_bat_entry_size, false);
	if (ret)
		return ret;

	if (!st->cfg.enable_frg) {
		dpmaif_rmw32(st, MTK_DPMAIF_WIN_PD_UL,
			     MTK_DPMAIF_AO_DL_RDY_CHK_FRG,
			     MTK_DPMAIF_FRG_BAT_FEAT_EN, 0U);
		return 0;
	}

	dpmaif_rmw32(st, MTK_DPMAIF_WIN_PD_UL, MTK_DPMAIF_AO_DL_RDY_CHK_FRG,
		     MTK_DPMAIF_FRG_BAT_FEAT_EN |
		     MTK_DPMAIF_FRG_BAT_BUF_SZ_MSK |
		     MTK_DPMAIF_FRG_CHECK_THRES_MSK,
		     MTK_DPMAIF_FRG_BAT_FEAT_EN |
		     (((MTK_DPMAIF_HW_FRG_PKTBUF / 128U) << 8) &
		      MTK_DPMAIF_FRG_BAT_BUF_SZ_MSK) |
		     (MTK_DPMAIF_HW_CHK_FRG_NUM &
		      MTK_DPMAIF_FRG_CHECK_THRES_MSK));

	return dpmaif_bat_init_commit(st, st->frg_buf.dma_addr,
				      st->cfg.dl_bat_entry_size, true);
}

static int dpmaif_tx_hw_init(struct mtk_dpmaif_plat_state *st)
{
	u32 q, drb_words = 0U;
	int ret;

	ret = mtk_dpmaif_drb_entries_to_words(st->cfg.ul_drb_entry_size,
					      &drb_words);
	if (ret)
		return ret;

	/* dpmaif_tx_hw_init (ccci_hif_dpmaif_v3.c:3152-3179, drv3:950-1011) */
	for (q = 0; q < st->cfg.txq_num; q++) {
		u64 addr = st->drb_buf[q].dma_addr;
		u32 addr_hi = (u32)((addr >> 8) & MTK_DPMAIF_DRB_ADDRH_MSK);

		dpmaif_wr32(st, MTK_DPMAIF_WIN_PD_UL,
			    MTK_DPMAIF_AO_UL_CHNL_CON0(q),
			    (u32)(addr & 0xffffffffULL));
		dpmaif_rmw32(st, MTK_DPMAIF_WIN_PD_UL,
			     MTK_DPMAIF_AO_UL_CHNL_CON1(q),
			     MTK_DPMAIF_DRB_ADDRH_MSK |
			     MTK_DPMAIF_DRB_SIZE_MSK,
			     addr_hi | (drb_words & MTK_DPMAIF_DRB_SIZE_MSK));
		dpmaif_rmw32(st, MTK_DPMAIF_WIN_AO_UL,
			     MTK_DPMAIF_AO_UL_CHNL_ARB0, 0U,
			     (1U << q) | (1U << (q + 8U)));
	}

	return 0;
}

static int dpmaif_hw_init_done(struct mtk_dpmaif_plat_state *st)
{
	int ret;

	/* drv3_dpmaif_hw_init_done (dpmaif_drv_v3.c:792-808) */
	dpmaif_rmw32(st, MTK_DPMAIF_WIN_PD_UL, MTK_DPMAIF_PD_AP_OVERWRITE_CFG,
		     0U, MTK_DPMAIF_SRAM_SYNC_MASK);
	ret = dpmaif_poll_mask_clear(st, MTK_DPMAIF_WIN_PD_UL,
				     MTK_DPMAIF_PD_AP_OVERWRITE_CFG,
				     MTK_DPMAIF_SRAM_SYNC_MASK);
	if (ret)
		return ret;

	dpmaif_wr32(st, MTK_DPMAIF_WIN_AO_UL, MTK_DPMAIF_AO_UL_INIT_SET,
		    MTK_DPMAIF_UL_INIT_DONE_MASK);
	dpmaif_wr32(st, MTK_DPMAIF_WIN_AO_UL, MTK_DPMAIF_AO_DL_INIT_SET,
		    MTK_DPMAIF_DL_INIT_DONE_MASK);

	if (dpmaif_rd32(st, MTK_DPMAIF_WIN_PD_UL, MTK_DPMAIF_PD_AP_IP_BUSY))
		dpmaif_wr32(st, MTK_DPMAIF_WIN_PD_UL,
			    MTK_DPMAIF_PD_AP_IP_BUSY,
			    dpmaif_rd32(st, MTK_DPMAIF_WIN_PD_UL,
					MTK_DPMAIF_PD_AP_IP_BUSY));

	return 0;
}

int mtk_dpmaif_plat_hw_reset(struct mtk_dpmaif_plat_state *st)
{
	if (!st || !dpmaif_ops_valid(st->ops) || !st->mmio_mapped)
		return -EINVAL;

	/* dpmaif_hw_reset / dpmaif_hw_reset_v1 (ccci_hif_dpmaif_v3.c:3671-3849) */
	dpmaif_rmw32(st, MTK_DPMAIF_WIN_INFRACFG_AO, MTK_IFRAO_DPMAIF_BUS_EN,
		     MTK_IFRAO_DPMAIF_BUS_EN_BIT, 0U);
	(void)dpmaif_rd32(st, MTK_DPMAIF_WIN_INFRACFG_AO,
			  MTK_IFRAO_DPMAIF_BUS_EN);
	dpmaif_delay_us(st, 500U);

	if (st->cfg.hw_reset_ver == MTK_DPMAIF_HW_RESET_V1) {
		dpmaif_wr32(st, MTK_DPMAIF_WIN_INFRACFG,
			    MTK_INFRACFG_DPMAIF_RST0_PD_V1,
			    MTK_INFRACFG_DPMAIF_RST_PD_V1);
		(void)dpmaif_rd32(st, MTK_DPMAIF_WIN_INFRACFG,
				  MTK_INFRACFG_DPMAIF_RST0_PD_V1);
		dpmaif_delay_us(st, 500U);

		dpmaif_wr32(st, MTK_DPMAIF_WIN_INFRACFG_AO,
			    MTK_IFRAO_DPMAIF_RST0_AO_V1,
			    MTK_IFRAO_DPMAIF_RST_AO_V1_BIT);
		(void)dpmaif_rd32(st, MTK_DPMAIF_WIN_INFRACFG_AO,
				  MTK_IFRAO_DPMAIF_RST0_AO_V1);
		dpmaif_delay_us(st, 500U);

		dpmaif_wr32(st, MTK_DPMAIF_WIN_INFRACFG_AO,
			    MTK_IFRAO_DPMAIF_RST1_AO_V1,
			    MTK_IFRAO_DPMAIF_RST_AO_V1_BIT);
		(void)dpmaif_rd32(st, MTK_DPMAIF_WIN_INFRACFG_AO,
				  MTK_IFRAO_DPMAIF_RST1_AO_V1);
		dpmaif_delay_us(st, 500U);

		dpmaif_wr32(st, MTK_DPMAIF_WIN_INFRACFG,
			    MTK_INFRACFG_DPMAIF_RST1_PD_V1,
			    MTK_INFRACFG_DPMAIF_RST_PD_V1);
		(void)dpmaif_rd32(st, MTK_DPMAIF_WIN_INFRACFG,
				  MTK_INFRACFG_DPMAIF_RST1_PD_V1);
	} else {
		dpmaif_wr32(st, MTK_DPMAIF_WIN_INFRACFG_AO,
			    MTK_IFRAO_DPMAIF_RST0_PD_V0,
			    MTK_IFRAO_DPMAIF_RST_PD_V0_BIT);
		(void)dpmaif_rd32(st, MTK_DPMAIF_WIN_INFRACFG_AO,
				  MTK_IFRAO_DPMAIF_RST0_PD_V0);
		dpmaif_delay_us(st, 500U);

		dpmaif_wr32(st, MTK_DPMAIF_WIN_INFRACFG_AO,
			    MTK_IFRAO_DPMAIF_RST0_AO_V0,
			    MTK_IFRAO_DPMAIF_RST_AO_V0_BIT);
		(void)dpmaif_rd32(st, MTK_DPMAIF_WIN_INFRACFG_AO,
				  MTK_IFRAO_DPMAIF_RST0_AO_V0);
		dpmaif_delay_us(st, 500U);

		dpmaif_wr32(st, MTK_DPMAIF_WIN_INFRACFG_AO,
			    MTK_IFRAO_DPMAIF_RST1_AO_V0,
			    MTK_IFRAO_DPMAIF_RST_AO_V0_BIT);
		(void)dpmaif_rd32(st, MTK_DPMAIF_WIN_INFRACFG_AO,
				  MTK_IFRAO_DPMAIF_RST1_AO_V0);
		dpmaif_delay_us(st, 500U);

		dpmaif_wr32(st, MTK_DPMAIF_WIN_INFRACFG_AO,
			    MTK_IFRAO_DPMAIF_RST1_PD_V0,
			    MTK_IFRAO_DPMAIF_RST_PD_V0_BIT);
		(void)dpmaif_rd32(st, MTK_DPMAIF_WIN_INFRACFG_AO,
				  MTK_IFRAO_DPMAIF_RST1_PD_V0);
	}

	return 0;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_plat_hw_reset);

static void dpmaif_stop_hw_quiesce(struct mtk_dpmaif_plat_state *st)
{
	/* Mask L2 interrupts (dpmaif_drv_v3.c:153-160,258-265) */
	dpmaif_wr32(st, MTK_DPMAIF_WIN_AO_UL, MTK_DPMAIF_AO_UL_AP_L2TIMSR0,
		    0xffffffffU);
	dpmaif_wr32(st, MTK_DPMAIF_WIN_AO_UL, MTK_DPMAIF_AO_UL_APDL_L2TIMSR0,
		    0xffffffffU);

	/* Stop UL arbitration & poll idle (ccci_hif_dpmaif_v3.c:3488-3503) */
	dpmaif_rmw32(st, MTK_DPMAIF_WIN_AO_UL, MTK_DPMAIF_AO_UL_CHNL_ARB0,
		     MTK_DPMAIF_UL_ALL_QUE_ARB_EN, 0U);
	(void)dpmaif_poll_mask_set(st, MTK_DPMAIF_WIN_PD_UL,
				   MTK_DPMAIF_PD_UL_DBG_STA2,
				   MTK_DPMAIF_UL_IDLE_STS_MSK <<
				   MTK_DPMAIF_UL_STS_CUR_SHIFT);

	/* Disable DL BAT & poll idle (dpmaif_drv_v3.c:191-250,3532-3551) */
	dpmaif_rmw32(st, MTK_DPMAIF_WIN_PD_UL, MTK_DPMAIF_PD_DL_BAT_INIT_CON1,
		     MTK_DPMAIF_BAT_EN_MSK, 0U);
	if (dpmaif_poll_mask_clear(st, MTK_DPMAIF_WIN_PD_UL,
				   MTK_DPMAIF_PD_DL_BAT_INIT,
				   MTK_DPMAIF_DL_BAT_INIT_NOT_RDY) == 0) {
		dpmaif_wr32(st, MTK_DPMAIF_WIN_PD_UL,
			    MTK_DPMAIF_PD_DL_BAT_INIT,
			    MTK_DPMAIF_DL_BAT_INIT_EN);
		(void)dpmaif_poll_mask_clear(st, MTK_DPMAIF_WIN_PD_UL,
					     MTK_DPMAIF_PD_DL_BAT_INIT,
					     MTK_DPMAIF_DL_BAT_INIT_NOT_RDY);
	}
	(void)dpmaif_poll_mask_set(st, MTK_DPMAIF_WIN_PD_UL,
				   MTK_DPMAIF_PD_DL_DBG_STA1,
				   MTK_DPMAIF_DL_IDLE_STS);
}

void mtk_dpmaif_plat_disable_irq(struct mtk_dpmaif_plat_state *st)
{
	if (!st || !dpmaif_ops_valid(st->ops))
		return;

	if (st->irq_enabled) {
		st->ops->disable_irq(st->ops->priv);
		st->irq_enabled = false;
	}
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_plat_disable_irq);

void mtk_dpmaif_plat_teardown(struct mtk_dpmaif_plat_state *st)
{
	const struct mtk_dpmaif_plat_ops *ops;

	if (!st || !dpmaif_ops_valid(st->ops))
		return;

	ops = st->ops;

	mtk_dpmaif_plat_disable_irq(st);

	if (st->mmio_mapped && st->clks_enabled && st->hw_touched)
		dpmaif_stop_hw_quiesce(st);

	if (st->irq_requested) {
		ops->free_irq(ops->priv);
		st->irq_requested = false;
	}

	dpmaif_free_all_rings(st);

	if (st->clks_enabled) {
		ops->disable_clks(ops->priv);
		st->clks_enabled = false;
	}

	if (st->mmio_mapped && st->hw_touched) {
		(void)mtk_dpmaif_plat_hw_reset(st);
		st->hw_touched = false;
	}

	st->hw_initialized = false;

	if (st->mmio_mapped) {
		ops->unmap_mmio(ops->priv);
		st->mmio_mapped = false;
	}

	if (st->clks_acquired) {
		ops->put_clks(ops->priv);
		st->clks_acquired = false;
	}
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_plat_teardown);

int mtk_dpmaif_plat_probe_setup(struct mtk_dpmaif_plat_state *st,
				const struct mtk_dpmaif_plat_cfg *cfg,
				const struct mtk_dpmaif_plat_ops *ops)
{
	struct mtk_dpmaif_plat_cfg validated;
	bool need_reset_pd;
	int ret;

	if (!st || !cfg || !dpmaif_ops_valid(ops))
		return -EINVAL;

	validated = *cfg;
	ret = mtk_dpmaif_plat_validate_cfg(&validated);
	if (ret)
		return ret;

	memset(st, 0, sizeof(*st));
	st->cfg = validated;
	st->ops_copy = *ops;
	st->ops = &st->ops_copy;
	need_reset_pd = (validated.hw_reset_ver == MTK_DPMAIF_HW_RESET_V1);

	ret = ops->get_clks(ops->priv);
	if (ret)
		goto err_unwind;
	st->clks_acquired = true;

	ret = ops->map_mmio(ops->priv, need_reset_pd);
	if (ret)
		goto err_unwind;
	st->mmio_mapped = true;

	ret = dpmaif_alloc_all_rings(st);
	if (ret)
		goto err_unwind;

	ret = ops->request_irq(ops->priv);
	if (ret)
		goto err_unwind;
	st->irq_requested = true;

	/* Wakeup source init (ccci_hif_dpmaif_v3.c:3297-3308: | 0x3000 then & ~BIT(13)) */
	dpmaif_rmw32(st, MTK_DPMAIF_WIN_INFRACFG_AO, MTK_IFRAO_DPMAIF_CTRL_REG,
		     MTK_IFRAO_DPMAIF_MD_WAKE_BIT,
		     MTK_IFRAO_DPMAIF_IP_BUSY_MASK &
		     ~MTK_IFRAO_DPMAIF_MD_WAKE_BIT);
	st->infra_ctrl_reg = dpmaif_rd32(st, MTK_DPMAIF_WIN_INFRACFG_AO,
					 MTK_IFRAO_DPMAIF_CTRL_REG);

	ret = ops->enable_clks(ops->priv);
	if (ret)
		goto err_unwind;
	st->clks_enabled = true;

	/* Enable DPMAIF infra bus path (ccci_hif_dpmaif_v3.c:3353-3367) */
	dpmaif_rmw32(st, MTK_DPMAIF_WIN_INFRACFG_AO, MTK_IFRAO_DPMAIF_BUS_EN,
		     0U, MTK_IFRAO_DPMAIF_BUS_EN_BIT);
	(void)dpmaif_rd32(st, MTK_DPMAIF_WIN_INFRACFG_AO,
			  MTK_IFRAO_DPMAIF_BUS_EN);
	st->hw_touched = true;

	st->coda_ver = dpmaif_rd32(st, MTK_DPMAIF_WIN_PD_UL,
				   MTK_DPMAIF_PD_AP_CODA_VER);

	ret = dpmaif_common_hw_init(st);
	if (ret)
		goto err_unwind;

	ret = dpmaif_intr_hw_init(st);
	if (ret)
		goto err_unwind;

	ret = dpmaif_rx_hw_init(st);
	if (ret)
		goto err_unwind;

	ret = dpmaif_bat_hw_init(st);
	if (ret)
		goto err_unwind;

	ret = dpmaif_tx_hw_init(st);
	if (ret)
		goto err_unwind;

	ret = dpmaif_hw_init_done(st);
	if (ret)
		goto err_unwind;

	st->ul_l2_isr = dpmaif_rd32(st, MTK_DPMAIF_WIN_PD_UL,
				    MTK_DPMAIF_PD_AP_UL_L2TISAR0);
	st->ul_l2_mask = dpmaif_rd32(st, MTK_DPMAIF_WIN_AO_UL,
				     MTK_DPMAIF_AO_UL_AP_L2TIMR0);
	st->dl_l2_isr = dpmaif_rd32(st, MTK_DPMAIF_WIN_PD_UL,
				    MTK_DPMAIF_PD_AP_DL_L2TISAR0);
	st->dl_l2_mask = dpmaif_rd32(st, MTK_DPMAIF_WIN_AO_UL,
				     MTK_DPMAIF_AO_UL_APDL_L2TIMR0);
	st->bat_sta2 = dpmaif_rd32(st, MTK_DPMAIF_WIN_PD_UL,
				   MTK_DPMAIF_AO_DL_BAT_STA2);
	st->frg_sta2 = dpmaif_rd32(st, MTK_DPMAIF_WIN_PD_UL,
				   MTK_DPMAIF_AO_DL_FRGBAT_STA2);
	st->pit_sta3 = dpmaif_rd32(st, MTK_DPMAIF_WIN_PD_UL,
				   MTK_DPMAIF_AO_DL_PIT_STA3);

	ops->enable_irq(ops->priv);
	st->irq_enabled = true;
	st->hw_initialized = true;
	return 0;

err_unwind:
	mtk_dpmaif_plat_teardown(st);
	return ret;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_plat_probe_setup);

int mtk_dpmaif_plat_set_dl_bat_en(struct mtk_dpmaif_plat_state *st,
				  bool enable, bool is_frag)
{
	u32 init_val;
	int ret;

	if (!st || !st->mmio_mapped || !st->hw_initialized)
		return -EINVAL;
	if (is_frag && !st->cfg.enable_frg)
		return -EOPNOTSUPP;

	/*
	 * drv3_dpmaif_dl_all_queue_en / drv3_dpmaif_dl_all_frg_queue_en:
	 * toggle BIT(16) in PD_DL_BAT_INIT_CON1 and commit with ONLY
	 * INIT_EN (plus FRG_INIT for frag) — never ALLSET after BAT fill,
	 * otherwise HW resets the BAT pointers (ccci_dpmaif.ko 0x1a534/0x1c584).
	 */
	dpmaif_rmw32(st, MTK_DPMAIF_WIN_PD_UL, MTK_DPMAIF_PD_DL_BAT_INIT_CON1,
		     MTK_DPMAIF_BAT_EN_MSK,
		     enable ? MTK_DPMAIF_BAT_EN_MSK : 0U);

	ret = dpmaif_poll_mask_clear(st, MTK_DPMAIF_WIN_PD_UL,
				     MTK_DPMAIF_PD_DL_BAT_INIT,
				     MTK_DPMAIF_DL_BAT_INIT_NOT_RDY);
	if (ret)
		return ret;

	init_val = MTK_DPMAIF_DL_BAT_INIT_EN;
	if (is_frag)
		init_val |= MTK_DPMAIF_DL_BAT_FRG_INIT;

	dpmaif_wr32(st, MTK_DPMAIF_WIN_PD_UL, MTK_DPMAIF_PD_DL_BAT_INIT,
		    init_val);

	return dpmaif_poll_mask_clear(st, MTK_DPMAIF_WIN_PD_UL,
				      MTK_DPMAIF_PD_DL_BAT_INIT,
				      MTK_DPMAIF_DL_BAT_INIT_NOT_RDY);
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_plat_set_dl_bat_en);

int mtk_dpmaif_plat_add_dl_bat(struct mtk_dpmaif_plat_state *st, u16 count,
			       bool is_frag)
{
	struct mtk_dpmaif_ring *ring;
	u32 space = 0U, val;
	u16 hw_ridx = 0U;
	int ret;

	if (!st || !st->hw_initialized || count == 0U)
		return -EINVAL;
	if (is_frag && !st->cfg.enable_frg)
		return -EOPNOTSUPP;

	ret = mtk_dpmaif_plat_read_dl_bat_ridx(st, is_frag, &hw_ridx);
	if (ret)
		return ret;

	ring = is_frag ? &st->frg_ring : &st->bat_ring;
	ret = mtk_dpmaif_ring_writeable(ring->size, hw_ridx, ring->wr_idx,
					&space);
	if (ret)
		return ret;
	if (count > space)
		return -ENOSPC;

	/* drv3_dpmaif_dl_add_bat_cnt / frg (dpmaif_drv_v3.c:32-95) */
	ret = dpmaif_poll_mask_clear(st, MTK_DPMAIF_WIN_PD_UL,
				     MTK_DPMAIF_PD_DL_BAT_ADD,
				     MTK_DPMAIF_DL_ADD_NOT_READY);
	if (ret)
		return ret;

	val = ((u32)count & MTK_DPMAIF_DL_BAT_WRIDX_MSK) |
	      MTK_DPMAIF_DL_ADD_UPDATE;
	if (is_frag)
		val |= MTK_DPMAIF_DL_BAT_FRG_ADD;

	dpmaif_wr32(st, MTK_DPMAIF_WIN_PD_UL, MTK_DPMAIF_PD_DL_BAT_ADD, val);

	ret = dpmaif_poll_mask_clear(st, MTK_DPMAIF_WIN_PD_UL,
				     MTK_DPMAIF_PD_DL_BAT_ADD,
				     MTK_DPMAIF_DL_ADD_NOT_READY);
	if (ret)
		return ret;

	ring->rel_idx = hw_ridx;
	ring->rd_idx = hw_ridx;
	return mtk_dpmaif_ring_produce(ring, count);
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_plat_add_dl_bat);

int mtk_dpmaif_plat_add_dl_pit(struct mtk_dpmaif_plat_state *st, u32 count)
{
	u32 val;
	int ret;

	if (!st || !st->hw_initialized || count == 0U ||
	    count >= st->pit_ring.size || count > MTK_DPMAIF_MAX_PIT_ENTRIES)
		return -EINVAL;

	/* drv3_dpmaif_dl_add_pit_remain_cnt (dpmaif_drv_v3.c:97-136) */
	ret = dpmaif_poll_mask_clear(st, MTK_DPMAIF_WIN_PD_UL,
				     MTK_DPMAIF_PD_DL_PIT_ADD,
				     MTK_DPMAIF_DL_ADD_NOT_READY);
	if (ret)
		return ret;

	val = (count & MTK_DPMAIF_DL_PIT_WRIDX_MSK) | MTK_DPMAIF_DL_ADD_UPDATE;
	dpmaif_wr32(st, MTK_DPMAIF_WIN_PD_UL, MTK_DPMAIF_PD_DL_PIT_ADD, val);

	return dpmaif_poll_mask_clear(st, MTK_DPMAIF_WIN_PD_UL,
				      MTK_DPMAIF_PD_DL_PIT_ADD,
				      MTK_DPMAIF_DL_ADD_NOT_READY);
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_plat_add_dl_pit);

int mtk_dpmaif_plat_add_ul_drb(struct mtk_dpmaif_plat_state *st, u8 q_num,
			       u16 entries)
{
	struct mtk_dpmaif_ring *ring;
	u32 words = 0U, space = 0U, val;
	u16 hw_ridx = 0U;
	int ret;

	if (!st || !st->hw_initialized || q_num >= st->cfg.txq_num ||
	    entries == 0U)
		return -EINVAL;

	ret = mtk_dpmaif_drb_entries_to_words(entries, &words);
	if (ret)
		return ret;
	if (words > MTK_DPMAIF_DRB_SIZE_MSK)
		return -ERANGE;

	ret = mtk_dpmaif_plat_read_ul_drb_ridx(st, q_num, &hw_ridx);
	if (ret)
		return ret;

	ring = &st->drb_ring[q_num];
	ret = mtk_dpmaif_ring_writeable(ring->size, hw_ridx, ring->wr_idx,
					&space);
	if (ret)
		return ret;
	if (entries > space)
		return -ENOSPC;

	/* drv3_dpmaif_ul_add_wcnt (dpmaif_drv_v3.c:307-340) */
	ret = dpmaif_poll_mask_clear(st, MTK_DPMAIF_WIN_PD_UL,
				     MTK_DPMAIF_PD_UL_ADD_DESC_CH(q_num),
				     MTK_DPMAIF_UL_ADD_NOT_READY);
	if (ret)
		return ret;

	val = (words & MTK_DPMAIF_DRB_SIZE_MSK) | MTK_DPMAIF_UL_ADD_UPDATE;
	dpmaif_wr32(st, MTK_DPMAIF_WIN_PD_UL,
		    MTK_DPMAIF_PD_UL_ADD_DESC_CH(q_num), val);

	ret = dpmaif_poll_mask_clear(st, MTK_DPMAIF_WIN_PD_UL,
				     MTK_DPMAIF_PD_UL_ADD_DESC_CH(q_num),
				     MTK_DPMAIF_UL_ADD_NOT_READY);
	if (ret)
		return ret;

	ring->rel_idx = hw_ridx;
	ring->rd_idx = hw_ridx;
	return mtk_dpmaif_ring_produce(ring, entries);
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_plat_add_ul_drb);

int mtk_dpmaif_plat_read_dl_bat_ridx(struct mtk_dpmaif_plat_state *st,
				     bool is_frag, u16 *ridx_out)
{
	u32 reg, ridx;

	if (!st || !st->mmio_mapped || !ridx_out)
		return -EINVAL;
	if (is_frag && !st->cfg.enable_frg)
		return -EOPNOTSUPP;

	reg = is_frag ? MTK_DPMAIF_AO_DL_FRGBAT_STA2 :
			MTK_DPMAIF_AO_DL_BAT_STA2;
	ridx = dpmaif_rd32(st, MTK_DPMAIF_WIN_PD_UL, reg) &
	       MTK_DPMAIF_DL_BAT_WRIDX_MSK;
	if (ridx >= st->cfg.dl_bat_entry_size)
		return -ERANGE;

	*ridx_out = (u16)ridx;
	return 0;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_plat_read_dl_bat_ridx);

int mtk_dpmaif_plat_read_dl_pit_widx(struct mtk_dpmaif_plat_state *st,
				     u32 *widx_out)
{
	u32 widx;

	if (!st || !st->mmio_mapped || !widx_out)
		return -EINVAL;

	widx = dpmaif_rd32(st, MTK_DPMAIF_WIN_PD_UL,
			   MTK_DPMAIF_AO_DL_PIT_STA3) &
	       MTK_DPMAIF_DL_PIT_WRIDX_MSK;
	if (widx >= st->cfg.dl_pit_entry_size)
		return -ERANGE;

	*widx_out = widx;
	return 0;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_plat_read_dl_pit_widx);

int mtk_dpmaif_plat_read_ul_drb_ridx(struct mtk_dpmaif_plat_state *st,
				     u8 q_num, u16 *ridx_out)
{
	u32 raw_words, entries = 0U;
	int ret;

	if (!st || !st->mmio_mapped || !ridx_out ||
	    q_num >= st->cfg.txq_num)
		return -EINVAL;

	/* drv3_dpmaif_ul_get_ridx (dpmaif_drv_v3.c:289-296, ccci:1905-1906) */
	raw_words = (dpmaif_rd32(st, MTK_DPMAIF_WIN_PD_UL,
				 MTK_DPMAIF_AO_UL_CH_STA(q_num)) >> 16) &
		    0x0000ffffU;
	ret = mtk_dpmaif_drb_words_to_entries(raw_words, &entries);
	if (ret)
		return ret;
	if (entries >= st->cfg.ul_drb_entry_size)
		return -ERANGE;

	*ridx_out = (u16)entries;
	return 0;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_plat_read_ul_drb_ridx);

int mtk_dpmaif_plat_handle_irq(struct mtk_dpmaif_plat_state *st,
			       struct mtk_dpmaif_irq_snapshot *snap)
{
	u32 dl_isr, dl_mask, ul_isr, ul_mask, ip_busy;
	bool ul_err = false, dl_err = false;

	if (!st || !st->mmio_mapped || !st->hw_initialized)
		return -EINVAL;

	/* dpmaif_irq_cb (ccci_hif_dpmaif_v3.c:2762-2865) */
	dl_isr = dpmaif_rd32(st, MTK_DPMAIF_WIN_PD_UL,
			     MTK_DPMAIF_PD_AP_DL_L2TISAR0);
	dl_mask = dpmaif_rd32(st, MTK_DPMAIF_WIN_AO_UL,
			      MTK_DPMAIF_AO_UL_APDL_L2TIMR0);
	ul_isr = dpmaif_rd32(st, MTK_DPMAIF_WIN_PD_UL,
			     MTK_DPMAIF_PD_AP_UL_L2TISAR0);
	ul_mask = dpmaif_rd32(st, MTK_DPMAIF_WIN_AO_UL,
			      MTK_DPMAIF_AO_UL_AP_L2TIMR0);

	ip_busy = dpmaif_rd32(st, MTK_DPMAIF_WIN_PD_UL,
			      MTK_DPMAIF_PD_AP_IP_BUSY);
	if (ip_busy)
		dpmaif_wr32(st, MTK_DPMAIF_WIN_PD_UL,
			    MTK_DPMAIF_PD_AP_IP_BUSY, ip_busy);

	if (ul_isr) {
		u32 active = ul_isr & ~ul_mask;

		if (active) {
			dpmaif_wr32(st, MTK_DPMAIF_WIN_PD_UL,
				    MTK_DPMAIF_PD_AP_UL_L2TISAR0, active);
			st->ul_isr_cnt++;
			if (active & MTK_DPMAIF_UL_INT_LEN_ERR_MSK) {
				st->ul_err_cnt++;
				ul_err = true;
			}
		}
		ul_isr = active;
	}

	if (dl_isr) {
		u32 active = dl_isr & ~dl_mask;

		if (active) {
			dpmaif_wr32(st, MTK_DPMAIF_WIN_PD_UL,
				    MTK_DPMAIF_PD_AP_DL_L2TISAR0, active);
			st->dl_isr_cnt++;
			if (active & MTK_DPMAIF_AP_DL_L2INTR_ERR_MSK) {
				st->dl_err_cnt++;
				dl_err = true;
			}
		}
		dl_isr = active;
	}

	st->ul_l2_isr = ul_isr;
	st->ul_l2_mask = ul_mask;
	st->dl_l2_isr = dl_isr;
	st->dl_l2_mask = dl_mask;

	if (snap) {
		snap->ul_isr = ul_isr;
		snap->ul_mask = ul_mask;
		snap->dl_isr = dl_isr;
		snap->dl_mask = dl_mask;
		snap->ip_busy = ip_busy;
		snap->ul_err = ul_err;
		snap->dl_err = dl_err;
	}

	return 0;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_plat_handle_irq);

int mtk_dpmaif_plat_mask_dl_rx(struct mtk_dpmaif_plat_state *st)
{
	int ret;

	if (!st || !st->mmio_mapped || !st->hw_initialized)
		return -EINVAL;

	dpmaif_wr32(st, MTK_DPMAIF_WIN_AO_UL, MTK_DPMAIF_AO_UL_APDL_L2TIMSR0,
		    MTK_DPMAIF_DL_INT_QDONE_MSK);
	ret = dpmaif_poll_mask_set(st, MTK_DPMAIF_WIN_AO_UL,
				   MTK_DPMAIF_AO_UL_APDL_L2TIMR0,
				   MTK_DPMAIF_DL_INT_QDONE_MSK);
	st->dl_l2_mask = dpmaif_rd32(st, MTK_DPMAIF_WIN_AO_UL,
				     MTK_DPMAIF_AO_UL_APDL_L2TIMR0);
	return ret;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_plat_mask_dl_rx);

int mtk_dpmaif_plat_unmask_dl_rx(struct mtk_dpmaif_plat_state *st)
{
	int ret;

	if (!st || !st->mmio_mapped || !st->hw_initialized)
		return -EINVAL;

	dpmaif_wr32(st, MTK_DPMAIF_WIN_AO_UL, MTK_DPMAIF_AO_UL_APDL_L2TIMCR0,
		    MTK_DPMAIF_DL_INT_QDONE_MSK);
	ret = dpmaif_poll_mask_clear(st, MTK_DPMAIF_WIN_AO_UL,
				     MTK_DPMAIF_AO_UL_APDL_L2TIMR0,
				     MTK_DPMAIF_DL_INT_QDONE_MSK);
	st->dl_l2_mask = dpmaif_rd32(st, MTK_DPMAIF_WIN_AO_UL,
				     MTK_DPMAIF_AO_UL_APDL_L2TIMR0);
	return ret;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_plat_unmask_dl_rx);

int mtk_dpmaif_plat_mask_ul_tx(struct mtk_dpmaif_plat_state *st, u8 q_num)
{
	u32 bit;
	int ret;

	if (!st || !st->mmio_mapped || !st->hw_initialized ||
	    q_num >= st->cfg.txq_num)
		return -EINVAL;

	bit = (1U << q_num) & MTK_DPMAIF_UL_INT_QDONE_MSK;
	dpmaif_wr32(st, MTK_DPMAIF_WIN_AO_UL, MTK_DPMAIF_AO_UL_AP_L2TIMSR0,
		    bit);
	ret = dpmaif_poll_mask_set(st, MTK_DPMAIF_WIN_AO_UL,
				   MTK_DPMAIF_AO_UL_AP_L2TIMR0, bit);
	st->ul_l2_mask = dpmaif_rd32(st, MTK_DPMAIF_WIN_AO_UL,
				     MTK_DPMAIF_AO_UL_AP_L2TIMR0);
	return ret;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_plat_mask_ul_tx);

int mtk_dpmaif_plat_unmask_ul_tx(struct mtk_dpmaif_plat_state *st, u8 q_num)
{
	u32 bit;
	int ret;

	if (!st || !st->mmio_mapped || !st->hw_initialized ||
	    q_num >= st->cfg.txq_num)
		return -EINVAL;

	bit = (1U << q_num) & MTK_DPMAIF_UL_INT_QDONE_MSK;
	dpmaif_wr32(st, MTK_DPMAIF_WIN_AO_UL, MTK_DPMAIF_AO_UL_AP_L2TIMCR0,
		    bit);
	ret = dpmaif_poll_mask_clear(st, MTK_DPMAIF_WIN_AO_UL,
				     MTK_DPMAIF_AO_UL_AP_L2TIMR0, bit);
	st->ul_l2_mask = dpmaif_rd32(st, MTK_DPMAIF_WIN_AO_UL,
				     MTK_DPMAIF_AO_UL_AP_L2TIMR0);
	return ret;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_plat_unmask_ul_tx);

int mtk_dpmaif_plat_clr_ip_busy(struct mtk_dpmaif_plat_state *st)
{
	u32 ip_busy;

	if (!st || !st->mmio_mapped || !st->hw_initialized)
		return -EINVAL;

	ip_busy = dpmaif_rd32(st, MTK_DPMAIF_WIN_PD_UL,
			      MTK_DPMAIF_PD_AP_IP_BUSY);
	if (ip_busy)
		dpmaif_wr32(st, MTK_DPMAIF_WIN_PD_UL,
			    MTK_DPMAIF_PD_AP_IP_BUSY, ip_busy);

	return 0;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_plat_clr_ip_busy);

MODULE_AUTHOR("Omnipha");
MODULE_DESCRIPTION("MediaTek MT6855 Gen97 DPMAIF v3 platform resource helpers");
MODULE_LICENSE("GPL");
