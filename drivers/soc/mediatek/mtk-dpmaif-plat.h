/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (c) 2026 Omnipha
 *
 * Bounded DPMAIF v3 platform-probe resource setup, clock/reset/IRQ lifecycle,
 * and descriptor/doorbell plumbing for MediaTek MT6855 / Gen97 (#97).
 *
 * Register offsets, bitmasks, and lifecycle ordering follow
 * MiCode/Xiaomi_Kernel_OpenSource (branch beryl-u-oss,
 * drivers/misc/mediatek/eccci/hif/{ccci_hif_dpmaif_comm.*,
 * ccci_hif_dpmaif_v3.*,dpmaif_reg_v3.h,dpmaif_arch_v3.h,dpmaif_drv_v3.*,
 * dpmaif_bat_v3.*}), cross-checked against live KingKong 11 DT properties.
 */

#ifndef __MTK_DPMAIF_PLAT_H__
#define __MTK_DPMAIF_PLAT_H__

#include <linux/types.h>

#include "mtk-dpmaif-desc.h"

/* DT identity and capability bits (ccci_hif_dpmaif_comm.h:24-26, .c:116-123) */
#define MTK_DPMAIF_VER_V3		3U
#define MTK_DPMAIF_CAP_LRO		0x00000001U	/* BIT(0) */
#define MTK_DPMAIF_CAP_2RXQ		0x00000002U	/* BIT(1) */
#define MTK_DPMAIF_CAP_PIT_DEG		0x00000004U	/* BIT(2), KK11=0x4 */

#define MTK_DPMAIF_HW_RESET_V0		0U
#define MTK_DPMAIF_HW_RESET_V1		1U		/* KK11=1 */

#define MTK_DPMAIF_NUM_CLKS		3U
#define MTK_DPMAIF_REG_WIN_COUNT	4U
#define MTK_DPMAIF_REMAP_REG_COUNT	8U
#define MTK_DPMAIF_MD_BANK_STEP		0x02000000ULL	/* 32 MiB */
#define MTK_DPMAIF_MD_REMAP_SLOTS	24U
#define MTK_DPMAIF_MD_REMAP_EN_SLOTS	16U		/* Bank0[0..7]+Bank1[0..7] */
#define MTK_DPMAIF_DMA_MASK_BITS	36U
#define MTK_DPMAIF_DEFAULT_POLL_ITERS	10000U

/* Ring bounds enforced by HW register masks (dpmaif_arch_v3.h:166,171,188,253) */
#define MTK_DPMAIF_MIN_RING_ENTRIES	2U
#define MTK_DPMAIF_MAX_BAT_ENTRIES	0x0000ffffU
#define MTK_DPMAIF_MAX_PIT_ENTRIES	0x0003ffffU
#define MTK_DPMAIF_MAX_DRB_ENTRIES	0x00007fffU	/* entries * 2 <= 0xffff */
#define MTK_DPMAIF_FALLBACK_BAT_ENTRIES	16384U		/* ccci_hif_dpmaif_v3.c:4064 */

/*
 * INFRACFG_AO (0x10001000) & INFRACFG (0x1020e000) register offsets
 * (dpmaif_reg_v3.h:33-42, ccci_hif_dpmaif_v3.c:3297-3372,3678-3848)
 */
#define MTK_IFRAO_DPMAIF_RST0_AO_V1	0x0130U
#define MTK_IFRAO_DPMAIF_RST1_AO_V1	0x0134U
#define MTK_IFRAO_DPMAIF_RST_AO_V1_BIT	0x00000001U	/* BIT(0) */
#define MTK_IFRAO_DPMAIF_RST0_AO_V0	0x0140U
#define MTK_IFRAO_DPMAIF_RST1_AO_V0	0x0144U
#define MTK_IFRAO_DPMAIF_RST_AO_V0_BIT	0x00000040U	/* BIT(6) */
#define MTK_IFRAO_DPMAIF_RST0_PD_V0	0x0150U
#define MTK_IFRAO_DPMAIF_RST1_PD_V0	0x0154U
#define MTK_IFRAO_DPMAIF_RST_PD_V0_BIT	0x00000004U	/* BIT(2) */
#define MTK_IFRAO_DPMAIF_BUS_EN		0x0208U
#define MTK_IFRAO_DPMAIF_BUS_EN_BIT	0x00008000U	/* BIT(15) */
#define MTK_IFRAO_DPMAIF_CTRL_REG	0x0c00U
#define MTK_IFRAO_DPMAIF_IP_BUSY_MASK	0x00003000U	/* 0x3 << 12 */
#define MTK_IFRAO_DPMAIF_MD_WAKE_BIT	0x00002000U	/* BIT(13) */

#define MTK_INFRACFG_DPMAIF_RST0_PD_V1	0x0f50U
#define MTK_INFRACFG_DPMAIF_RST1_PD_V1	0x0f54U
#define MTK_INFRACFG_DPMAIF_RST_PD_V1	0x00400000U	/* BIT(22) */

/*
 * Window 0: reg[0] @ 0x10014000 (ccci_hif_dpmaif_v3.c:4145-4154)
 *   +0x000 ao_ul, +0x400 ao_dl, +0x800 ao_md_dl
 */
#define MTK_DPMAIF_AO_UL_INIT_SET	0x0000U
#define MTK_DPMAIF_AO_UL_CHNL_ARB0	0x001cU
#define MTK_DPMAIF_AO_UL_AP_L2TIMR0	0x0080U
#define MTK_DPMAIF_AO_UL_AP_L2TIMCR0	0x0084U
#define MTK_DPMAIF_AO_UL_AP_L2TIMSR0	0x0088U
#define MTK_DPMAIF_AO_UL_AP_L1TIMR0	0x008cU
#define MTK_DPMAIF_AO_UL_APDL_L2TIMR0	0x0090U
#define MTK_DPMAIF_AO_UL_APDL_L2TIMCR0	0x0094U
#define MTK_DPMAIF_AO_UL_APDL_L2TIMSR0	0x0098U
#define MTK_DPMAIF_AO_UL_IP_BUSY_MASK	0x009cU

#define MTK_DPMAIF_AO_DL_INIT_SET	0x0400U
#define MTK_DPMAIF_AO_MD_DL_MISC_CFG	0x0864U

#define MTK_DPMAIF_UL_INIT_DONE_MASK	0x00000001U
#define MTK_DPMAIF_DL_INIT_DONE_MASK	0x00000001U
#define MTK_DPMAIF_UL_ALL_QUE_ARB_EN	0x00000f00U	/* 0xF << 8 */
#define MTK_DPMAIF_L1_INTR_MASK_VAL	0x00018600U	/* BIT(9,10,15,16) */

/*
 * L2 interrupt masks (dpmaif_arch_v3.h:281-330)
 */
#define MTK_DPMAIF_UL_INT_QDONE_MSK	0x0000001fU
#define MTK_DPMAIF_UL_INT_MD_NOTRDY_MSK	0x00007c00U
#define MTK_DPMAIF_UL_INT_PWR_NOTRDY_MSK 0x000f8000U
#define MTK_DPMAIF_UL_INT_LEN_ERR_MSK	0x01f00000U
#define MTK_DPMAIF_AP_UL_L2INTR_ERR_MSK \
	(MTK_DPMAIF_UL_INT_LEN_ERR_MSK | MTK_DPMAIF_UL_INT_MD_NOTRDY_MSK | \
	 MTK_DPMAIF_UL_INT_PWR_NOTRDY_MSK)
#define MTK_DPMAIF_AP_UL_L2INTR_EN_MSK \
	(MTK_DPMAIF_AP_UL_L2INTR_ERR_MSK | MTK_DPMAIF_UL_INT_QDONE_MSK)

#define MTK_DPMAIF_DL_INT_QDONE_MSK	0x00000001U	/* BIT(0) */
#define MTK_DPMAIF_DL_INT_SKB_LEN_ERR	0x00000002U	/* BIT(1) */
#define MTK_DPMAIF_DL_INT_BATCNT_ERR	0x00000004U	/* BIT(2) */
#define MTK_DPMAIF_DL_INT_PITCNT_ERR	0x00000008U	/* BIT(3) */
#define MTK_DPMAIF_DL_INT_MTU_ERR_MSK	0x00000040U	/* BIT(6) */
#define MTK_DPMAIF_AP_DL_L2INTR_ERR_MSK \
	(MTK_DPMAIF_DL_INT_SKB_LEN_ERR | MTK_DPMAIF_DL_INT_MTU_ERR_MSK)
#define MTK_DPMAIF_AP_DL_L2INTR_EN_MSK \
	(MTK_DPMAIF_AP_DL_L2INTR_ERR_MSK | MTK_DPMAIF_DL_INT_QDONE_MSK)

/*
 * Window 1: reg[1] @ 0x1022d000 (ccci_hif_dpmaif_v3.c:4156-4174)
 *   +0x000 pd_ul, +0x100 pd_dl, +0x200 pd_rdma, +0x300 pd_wdma,
 *   +0x400 pd_misc, +0xC00 ao_dl_sram, +0xD00 ao_ul_sram, +0xE00 ao_misc_sram
 */
#define MTK_DPMAIF_PD_UL_DBG_STA2	0x0088U
#define MTK_DPMAIF_PD_UL_ADD_DESC_CH(q)	(0x00b0U + 0x04U * (q))

#define MTK_DPMAIF_PD_DL_BAT_INIT	0x0100U
#define MTK_DPMAIF_PD_DL_BAT_ADD	0x0104U
#define MTK_DPMAIF_PD_DL_BAT_INIT_CON0	0x0108U
#define MTK_DPMAIF_PD_DL_BAT_INIT_CON1	0x010cU
#define MTK_DPMAIF_PD_DL_PIT_INIT	0x0120U
#define MTK_DPMAIF_PD_DL_PIT_ADD	0x0124U
#define MTK_DPMAIF_PD_DL_PIT_INIT_CON0	0x0128U
#define MTK_DPMAIF_PD_DL_PIT_INIT_CON1	0x012cU
#define MTK_DPMAIF_PD_DL_PIT_INIT_CON3	0x0134U
#define MTK_DPMAIF_PD_DL_RESERVE_RW	0x01a8U
#define MTK_DPMAIF_PD_DL_DBG_STA1	0x01b4U

#define MTK_DPMAIF_PD_AP_UL_L2TISAR0	0x0400U
#define MTK_DPMAIF_PD_AP_L1TISAR0	0x0410U
#define MTK_DPMAIF_PD_AP_L1TIMR0	0x0414U
#define MTK_DPMAIF_PD_AP_DL_L2TISAR0	0x0450U
#define MTK_DPMAIF_PD_AP_IP_BUSY	0x0460U
#define MTK_DPMAIF_PD_AP_CG_EN		0x0468U
#define MTK_DPMAIF_PD_AP_CODA_VER	0x046cU
#define MTK_DPMAIF_PD_AP_OVERWRITE_CFG	0x0490U
#define MTK_DPMAIF_PD_AP_MEM_CLR	0x0494U

#define MTK_DPMAIF_AO_DL_PKTINFO_CON0	0x0c00U
#define MTK_DPMAIF_AO_DL_PKTINFO_CON1	0x0c04U
#define MTK_DPMAIF_AO_DL_PKTINFO_CON2	0x0c08U
#define MTK_DPMAIF_AO_DL_RDY_CHK_THRES	0x0c0cU
#define MTK_DPMAIF_AO_DL_RDY_CHK_FRG	0x0c10U
/*
 * PD_SRAM_DL (0x1022dc00) + 0x40 = 0x1022dc40. Confirmed in beryl-u-oss
 * dpmaif_reg_v3.h:344 (NRL2_DPMAIF_AO_DL_PIT_SEQ_END, unused by CCCI) and
 * upstream t7xx_reg.h:228 (DPMAIF_AO_DL_PIT_SEQ_END).
 */
#define MTK_DPMAIF_AO_DL_PIT_SEQ_END	0x0c40U
#define MTK_DPMAIF_AO_DL_PIT_STA3	0x0c60U
#define MTK_DPMAIF_AO_DL_FRGBAT_STA2	0x0c78U
#define MTK_DPMAIF_AO_DL_BAT_STA2	0x0cd8U

#define MTK_DPMAIF_AO_UL_CHNL_CON0(q)	(0x0d10U + 0x10U * (q))
#define MTK_DPMAIF_AO_UL_CHNL_CON1(q)	(0x0d14U + 0x10U * (q))
#define MTK_DPMAIF_AO_UL_CH_STA(q)	(0x0d70U + 0x04U * (q))

#define MTK_DPMAIF_AO_MISC_REMAP(idx)	(0x0e0cU + 0x04U * (idx))

/* Window 2: reg[2] @ 0x1022c000 (dpmaif_reg_v3.h:617-620) */
#define MTK_DPMAIF_PD_MD_IP_BUSY	0x0000U
#define MTK_DPMAIF_PD_MD_IP_BUSY_MASK	0x0040U

/* Register bit fields (dpmaif_arch_v3.h:141-274, dpmaif_drv_v3.c:752-904) */
#define MTK_DPMAIF_DL_ADD_UPDATE	0x80000000U
#define MTK_DPMAIF_DL_ADD_NOT_READY	0x80000000U
#define MTK_DPMAIF_DL_BAT_FRG_ADD	0x00010000U
#define MTK_DPMAIF_DL_BAT_INIT_ALLSET	0x00000001U
#define MTK_DPMAIF_DL_BAT_FRG_INIT	0x00010000U
#define MTK_DPMAIF_DL_BAT_INIT_EN	0x80000000U
#define MTK_DPMAIF_DL_BAT_INIT_NOT_RDY	0x80000000U
#define MTK_DPMAIF_DL_PIT_INIT_ALLSET	0x00000001U
#define MTK_DPMAIF_DL_PIT_INIT_EN	0x80000000U
#define MTK_DPMAIF_DL_PIT_INIT_NOT_RDY	0x80000000U

#define MTK_DPMAIF_BAT_EN_MSK		0x00010000U
#define MTK_DPMAIF_BAT_CACHE_EN_BIT	0x00400000U	/* BIT(22) */
#define MTK_DPMAIF_BAT_SIZE_MSK		0x0000ffffU
#define MTK_DPMAIF_BAT_ADDRH_MSK	0xff000000U
#define MTK_DPMAIF_PIT_EN_MSK		0x00000001U
#define MTK_DPMAIF_PIT_SIZE_MSK		0x0003ffffU
#define MTK_DPMAIF_PIT_ADDRH_MSK	0xff000000U
#define MTK_DPMAIF_DL_BAT_WRIDX_MSK	0x0000ffffU
#define MTK_DPMAIF_DL_PIT_WRIDX_MSK	0x0003ffffU

#define MTK_DPMAIF_BAT_BID_MAXCNT_MSK	0xffff0000U
#define MTK_DPMAIF_BAT_REMAIN_MINSZ_MSK	0x0000ff00U
#define MTK_DPMAIF_CHK_RB_PITNUM_MSK	0x000000ffU
#define MTK_DPMAIF_PIT_CHK_NUM_MSK	0xff000000U
#define MTK_DPMAIF_BAT_BUF_SZ_MSK	0x0001ff00U
#define MTK_DPMAIF_BAT_RSV_LEN_MSK	0x000000ffU
#define MTK_DPMAIF_PKT_ALIGN_MSK	0x00c00000U	/* 0x3 << 22 */
#define MTK_DPMAIF_PKT_ALIGN_EN		0x00800000U	/* BIT(23) */
#define MTK_DPMAIF_BAT_CHECK_THRES_MSK	0x003f0000U	/* 0x3f << 16 */
#define MTK_DPMAIF_PIT_BURST_EN_BIT	0x00002000U	/* BIT(13) */
#define MTK_DPMAIF_CHKSUM_ON_MSK	0x80000000U	/* BIT(31) */
#define MTK_DPMAIF_FRG_CHECK_THRES_MSK	0x000000ffU
#define MTK_DPMAIF_FRG_BAT_BUF_SZ_MSK	0x0000ff00U
#define MTK_DPMAIF_FRG_BAT_FEAT_EN	0x10000000U	/* BIT(28) */
#define MTK_DPMAIF_DL_PIT_SEQ_MSK	0x000000ffU	/* GENMASK(7, 0) */

#define MTK_DPMAIF_UL_ADD_UPDATE	0x80000000U
#define MTK_DPMAIF_UL_ADD_NOT_READY	0x80000000U
#define MTK_DPMAIF_DRB_ADDRH_MSK	0xff000000U
#define MTK_DPMAIF_DRB_SIZE_MSK		0x0000ffffU
#define MTK_DPMAIF_UL_STS_CUR_SHIFT	11U
#define MTK_DPMAIF_UL_IDLE_STS_MSK	0x00000001U
#define MTK_DPMAIF_DL_IDLE_STS		0x00800000U	/* BIT(23) */

#define MTK_DPMAIF_MEM_CLR_MASK		0x00000001U
#define MTK_DPMAIF_SRAM_SYNC_MASK	0x00000001U
#define MTK_DPMAIF_CG_EN_ALL		0x0000007fU
#define MTK_DPMAIF_PWR_FLAG_ON		0x000000ffU

#define MTK_DPMAIF_HW_PKT_BIDCNT	1U
#define MTK_DPMAIF_HW_PKT_ALIGN64	0U
#define MTK_DPMAIF_HW_BAT_RSVLEN	0U
#define MTK_DPMAIF_HW_CHK_BAT_NUM	62U
#define MTK_DPMAIF_HW_CHK_FRG_NUM	62U
#define MTK_DPMAIF_HW_CHK_PIT_NUM	124U
#define MTK_DPMAIF_HW_CHK_RB_PIT_NUM	64U

enum mtk_dpmaif_mmio_win {
	MTK_DPMAIF_WIN_AO_UL = 0,	/* reg[0] @ 0x10014000 */
	MTK_DPMAIF_WIN_PD_UL,		/* reg[1] @ 0x1022d000 */
	MTK_DPMAIF_WIN_PD_MD_MISC,	/* reg[2] @ 0x1022c000 */
	MTK_DPMAIF_WIN_PD_SRAM,		/* reg[3] @ 0x1022e000 */
	MTK_DPMAIF_WIN_INFRACFG_AO,	/* 0x10001000 */
	MTK_DPMAIF_WIN_INFRACFG,	/* 0x1020e000 (hw_reset_ver == 1) */
	MTK_DPMAIF_WIN_MAX
};

struct mtk_dpmaif_plat_cfg {
	u32 dpmaif_ver;
	u32 dpmaif_cap;
	u32 hw_reset_ver;
	u32 net_spd_ver;
	u32 dl_bat_entry_size;
	u32 dl_pit_entry_size;
	u32 ul_drb_entry_size;
	u32 rxq_num;
	u32 txq_num;
	u64 md_bank0_base;
	u32 poll_max_iters;
	bool enable_frg;
	bool enable_rx_csum;
	bool cacheable_pit;
};

struct mtk_dpmaif_dma_buf {
	void *va;
	u64 dma_addr;
	size_t size;
	bool cacheable;
};

struct mtk_dpmaif_plat_ops {
	void *priv;
	int (*get_clks)(void *priv);
	void (*put_clks)(void *priv);
	int (*enable_clks)(void *priv);
	void (*disable_clks)(void *priv);
	int (*map_mmio)(void *priv, bool need_reset_pd);
	void (*unmap_mmio)(void *priv);
	int (*request_irq)(void *priv);
	void (*free_irq)(void *priv);
	void (*enable_irq)(void *priv);
	void (*disable_irq)(void *priv);
	int (*dma_alloc)(void *priv, size_t size, bool cacheable,
			 struct mtk_dpmaif_dma_buf *buf);
	void (*dma_free)(void *priv, struct mtk_dpmaif_dma_buf *buf);
	void (*dma_sync_dev)(void *priv, const struct mtk_dpmaif_dma_buf *buf);
	u32 (*read32)(void *priv, enum mtk_dpmaif_mmio_win win, u32 off);
	void (*write32)(void *priv, enum mtk_dpmaif_mmio_win win, u32 off,
			u32 val);
	void (*udelay)(void *priv, unsigned int usecs);
};

struct mtk_dpmaif_irq_snapshot {
	u32 ul_isr;
	u32 ul_mask;
	u32 dl_isr;
	u32 dl_mask;
	u32 ip_busy;
	bool ul_err;
	bool dl_err;
};

struct mtk_dpmaif_plat_state {
	struct mtk_dpmaif_plat_cfg cfg;
	struct mtk_dpmaif_plat_ops ops_copy;
	const struct mtk_dpmaif_plat_ops *ops;

	bool clks_acquired;
	bool clks_enabled;
	bool mmio_mapped;
	bool irq_requested;
	bool irq_enabled;
	bool hw_touched;
	bool hw_initialized;

	struct mtk_dpmaif_dma_buf pit_buf;
	struct mtk_dpmaif_dma_buf bat_buf;
	struct mtk_dpmaif_dma_buf frg_buf;
	struct mtk_dpmaif_dma_buf drb_buf[MTK_DPMAIF_V3_TXQ_NUM];

	struct mtk_dpmaif_ring pit_ring;
	struct mtk_dpmaif_ring bat_ring;
	struct mtk_dpmaif_ring frg_ring;
	struct mtk_dpmaif_ring drb_ring[MTK_DPMAIF_V3_TXQ_NUM];

	u32 coda_ver;
	u32 infra_ctrl_reg;
	u32 pit_seq_end_rst;
	u32 pit_seq_end_val;
	u32 ul_l2_isr;
	u32 ul_l2_mask;
	u32 dl_l2_isr;
	u32 dl_l2_mask;
	u32 bat_sta2;
	u32 frg_sta2;
	u32 pit_sta3;

	u32 ul_isr_cnt;
	u32 dl_isr_cnt;
	u32 ul_err_cnt;
	u32 dl_err_cnt;
};

const char *const *mtk_dpmaif_plat_clk_names(size_t *count_out);

void mtk_dpmaif_plat_cfg_init_defaults(struct mtk_dpmaif_plat_cfg *cfg);
int mtk_dpmaif_plat_validate_cfg(struct mtk_dpmaif_plat_cfg *cfg);
int mtk_dpmaif_plat_encode_bus_remap(u64 md_bank0_base,
				     u32 regs[MTK_DPMAIF_REMAP_REG_COUNT]);

int mtk_dpmaif_plat_probe_setup(struct mtk_dpmaif_plat_state *st,
				const struct mtk_dpmaif_plat_cfg *cfg,
				const struct mtk_dpmaif_plat_ops *ops);
void mtk_dpmaif_plat_disable_irq(struct mtk_dpmaif_plat_state *st);
void mtk_dpmaif_plat_teardown(struct mtk_dpmaif_plat_state *st);
int mtk_dpmaif_plat_hw_reset(struct mtk_dpmaif_plat_state *st);

int mtk_dpmaif_plat_add_dl_bat(struct mtk_dpmaif_plat_state *st, u16 count,
			       bool is_frag);
int mtk_dpmaif_plat_set_dl_bat_en(struct mtk_dpmaif_plat_state *st,
				  bool enable, bool is_frag);
int mtk_dpmaif_plat_add_dl_pit(struct mtk_dpmaif_plat_state *st, u32 count);
int mtk_dpmaif_plat_add_ul_drb(struct mtk_dpmaif_plat_state *st, u8 q_num,
			       u16 entries);

int mtk_dpmaif_plat_read_dl_bat_ridx(struct mtk_dpmaif_plat_state *st,
				     bool is_frag, u16 *ridx_out);
int mtk_dpmaif_plat_read_dl_pit_widx(struct mtk_dpmaif_plat_state *st,
				     u32 *widx_out);
int mtk_dpmaif_plat_read_ul_drb_ridx(struct mtk_dpmaif_plat_state *st,
				     u8 q_num, u16 *ridx_out);

int mtk_dpmaif_plat_handle_irq(struct mtk_dpmaif_plat_state *st,
			       struct mtk_dpmaif_irq_snapshot *snap);

int mtk_dpmaif_plat_mask_dl_rx(struct mtk_dpmaif_plat_state *st);
int mtk_dpmaif_plat_unmask_dl_rx(struct mtk_dpmaif_plat_state *st);
int mtk_dpmaif_plat_mask_ul_tx(struct mtk_dpmaif_plat_state *st, u8 q_num);
int mtk_dpmaif_plat_unmask_ul_tx(struct mtk_dpmaif_plat_state *st, u8 q_num);
int mtk_dpmaif_plat_clr_ip_busy(struct mtk_dpmaif_plat_state *st);

#endif /* __MTK_DPMAIF_PLAT_H__ */
