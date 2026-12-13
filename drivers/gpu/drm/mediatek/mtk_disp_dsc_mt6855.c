// SPDX-License-Identifier: GPL-2.0
/*
 * MT6855 DISP_DSC encoder support.
 *
 * Mainline's mediatek-drm has a DSC component but only programs the
 * MT8195 bypass/UFOE bits, so the encoder never compresses. This file
 * ports the MT6855 mtk_dsc1_config() register programming from the
 * beryl-mainline-linux reference port; all numeric parameters come from
 * the attached panel's struct drm_dsc_config (published through dsi->dsc).
 *
 * Register/field values are from:
 *   drivers/gpu/drm/mediatek/mediatek_v2/mtk_disp_dsc.c
 *     mtk_dsc1_config()                 (configuration sequence)
 *     mtk_dsc_start()/mtk_dsc_stop()    (force commit + DSC_EN)
 *
 * The PPS registers use MediaTek's own field packing, which is not the MIPI
 * PPS byte order; each field is named and packed with FIELD_PREP() instead
 * of open-coded shifts.
 *
 * Based on the beryl-mainline-linux MT6855 port (No-22-Github).
 */

#include <linux/bitfield.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/types.h>

#include <drm/display/drm_dsc.h>

#include "mtk_ddp_comp.h"
#include "mtk_disp_dsc_mt6855.h"

/* Vendor: MT6855_DISP_DSC_* (mediatek_v2/mtk_disp_dsc.h) */
#define DSC_REG_CON			0x0000
#define DSC_CON_EN			BIT(0)
#define DSC_CON_EMPTY_FLAG_SEL		BIT(14)	/* LK verified: 0x00014001 */
#define DSC_CON_UFOE_SEL		BIT(16)

#define DSC_REG_PIC_W			0x0018
#define DSC_PIC_W_GROUP			GENMASK(31, 16)
#define DSC_PIC_W_PIXELS		GENMASK(15, 0)

#define DSC_REG_PIC_H			0x001c
#define DSC_PIC_H_EXT			GENMASK(31, 16)
#define DSC_PIC_H_PIXELS		GENMASK(15, 0)

#define DSC_REG_SLICE_W			0x0020
#define DSC_SLICE_W_GROUP		GENMASK(31, 16)
#define DSC_SLICE_W_PIXELS		GENMASK(15, 0)

#define DSC_REG_SLICE_H			0x0024
#define DSC_SLICE_H_MOD			GENMASK(31, 30)
#define DSC_SLICE_H_EXT			GENMASK(29, 16)
#define DSC_SLICE_H_PIXELS		GENMASK(15, 0)

#define DSC_REG_CHUNK_SIZE		0x0028
#define DSC_REG_BUF_SIZE		0x002c
#define DSC_REG_MODE			0x0030
#define DSC_MODE_SLICE_MODE		BIT(0)
#define DSC_MODE_INIT_DELAY_HEIGHT	GENMASK(15, 8)
#define DSC_REG_CFG			0x0034
#define DSC_REG_PAD			0x0038
#define DSC_REG_ENC_WIDTH		0x003c
#define DSC_ENC_WIDTH_PIC		GENMASK(31, 16)
#define DSC_ENC_WIDTH_SLICE		GENMASK(15, 0)
#define DSC_REG_DBG_CON			0x0060
#define DSC_DBG_CKSM_CAL_EN		BIT(9)

#define DSC_REG_SHADOW			0x0200
#define DSC_SHADOW_FORCE_COMMIT		BIT(0)
#define DSC_SHADOW_VERSION		GENMASK(6, 5)
#define DSC_SHADOW_VERSION_1		1
#define DSC_SHADOW_VERSION_2		2
#define DSC_REG_DSC1_OFFSET		0x0400

#define DSC_REG_PPS(n)			(0x0080 + 4 * (n))
#define DSC_PPS0_LINE_BUF_DEPTH		GENMASK(3, 0)
#define DSC_PPS0_BPC			GENMASK(7, 4)
#define DSC_PPS0_BPP			GENMASK(15, 8)
#define DSC_PPS0_RCT_ON			BIT(18)
#define DSC_PPS0_BP_ENABLE		BIT(19)
#define DSC_PPS1_XMIT_DELAY		GENMASK(15, 0)
#define DSC_PPS1_DEC_DELAY		GENMASK(31, 16)
#define DSC_PPS2_SCALE_VALUE		GENMASK(5, 0)
#define DSC_PPS2_INC_INTERVAL		GENMASK(31, 16)
#define DSC_PPS3_DEC_INTERVAL		GENMASK(15, 0)
#define DSC_PPS3_LINE_BPG_OFFSET	GENMASK(31, 16)
#define DSC_PPS4_NFL_BPG_OFFSET		GENMASK(15, 0)
#define DSC_PPS4_SLICE_BPG_OFFSET	GENMASK(31, 16)
#define DSC_PPS5_INITIAL_OFFSET		GENMASK(15, 0)
#define DSC_PPS5_FINAL_OFFSET		GENMASK(31, 16)
#define DSC_PPS6_FLATNESS_MINQP		GENMASK(7, 0)
#define DSC_PPS6_FLATNESS_MAXQP		GENMASK(15, 8)
#define DSC_PPS6_RC_MODEL_SIZE		GENMASK(31, 16)
#define DSC_PPS7_RC_EDGE_FACTOR		GENMASK(7, 0)
#define DSC_PPS7_RC_QUANT_INCR_LIMIT0	GENMASK(15, 8)
#define DSC_PPS7_RC_QUANT_INCR_LIMIT1	GENMASK(23, 16)
#define DSC_PPS7_RC_TGT_OFFSET_HI	GENMASK(27, 24)
#define DSC_PPS7_RC_TGT_OFFSET_LO	GENMASK(31, 28)

/*
 * DSC encoder control value (vendor mtk_dsc1_config(): dsc_cfg = 34).
 * This is an encoder control field, not part of the panel's DSC parameters.
 */
#define DSC_CFG_VALUE			34

static void mtk_dsc_mt6855_config(void __iomem *regs,
				  struct cmdq_client_reg *cmdq_reg,
				  unsigned int w, unsigned int h,
				  const struct drm_dsc_config *dsc,
				  struct cmdq_pkt *cmdq_pkt)
{
	unsigned int slices = dsc->slice_count ? dsc->slice_count : 1;
	unsigned int pic_group_width, slice_group_width, pic_height_ext_num;
	unsigned int chunk_size, pad_num;
	u32 pps[8];
	unsigned int i;
	u32 shadow_version;

	/*
	 * The slice geometry defines the encoded width; the vendor ignores the
	 * width passed down from the display path in the same way.
	 */
	(void)w;

	pic_group_width = DIV_ROUND_UP(dsc->slice_width * slices, 3);
	slice_group_width = DIV_ROUND_UP(dsc->slice_width, 3);
	pic_height_ext_num = DIV_ROUND_UP(h, dsc->slice_height);
	chunk_size = dsc->slice_chunk_size;
	if (!chunk_size)
		chunk_size = DIV_ROUND_UP(dsc->slice_width * dsc->bits_per_pixel,
					  8 * 16);
	pad_num = DIV_ROUND_UP(chunk_size * slices, 3) * 3 -
		  chunk_size * slices;

	/*
	 * Vendor: dsc_ver 17 (DSC 1.1, the o17 panel) uses the version-1
	 * shadow group; a DSC 1.2 version byte (0x12) selects version 2.
	 */
	shadow_version = dsc->dsc_version_minor == 2 ? DSC_SHADOW_VERSION_2 :
						       DSC_SHADOW_VERSION_1;

	/*
	 * Match LK-verified MT6855 DISP_DSC0_CON (0x00014001 once DSC_EN is set):
	 * UFOE_SEL | EMPTY_FLAG_SEL. Setting BIT(7) corrupts DSC output on KK11;
	 * DSC version 1.1 vs 1.2 is selected in DSC_REG_SHADOW[6:5].
	 *
	 * Clear DSC_EN and force-commit first so any stale in-flight encoder
	 * state from bootloader handover (or a prior modeset) is flushed
	 * before programming the new geometry and PPS registers.
	 */
	mtk_ddp_write_relaxed(cmdq_pkt, DSC_CON_EMPTY_FLAG_SEL | DSC_CON_UFOE_SEL,
			      cmdq_reg, regs, DSC_REG_CON);
	mtk_ddp_write_mask(cmdq_pkt, DSC_SHADOW_FORCE_COMMIT, cmdq_reg, regs,
			   DSC_REG_SHADOW, DSC_SHADOW_FORCE_COMMIT);

	mtk_ddp_write_relaxed(cmdq_pkt,
			      FIELD_PREP(DSC_PIC_W_GROUP, pic_group_width - 1) |
			      FIELD_PREP(DSC_PIC_W_PIXELS, dsc->pic_width),
			      cmdq_reg, regs, DSC_REG_PIC_W);
	mtk_ddp_write_relaxed(cmdq_pkt,
			      FIELD_PREP(DSC_PIC_H_EXT,
					 pic_height_ext_num * dsc->slice_height - 1) |
			      FIELD_PREP(DSC_PIC_H_PIXELS, h - 1),
			      cmdq_reg, regs, DSC_REG_PIC_H);
	mtk_ddp_write_relaxed(cmdq_pkt,
			      FIELD_PREP(DSC_SLICE_W_GROUP, slice_group_width - 1) |
			      FIELD_PREP(DSC_SLICE_W_PIXELS, dsc->slice_width),
			      cmdq_reg, regs, DSC_REG_SLICE_W);
	mtk_ddp_write_relaxed(cmdq_pkt,
			      FIELD_PREP(DSC_SLICE_H_MOD, dsc->slice_width % 3) |
			      FIELD_PREP(DSC_SLICE_H_EXT, pic_height_ext_num - 1) |
			      FIELD_PREP(DSC_SLICE_H_PIXELS, dsc->slice_height - 1),
			      cmdq_reg, regs, DSC_REG_SLICE_H);
	mtk_ddp_write_relaxed(cmdq_pkt, chunk_size, cmdq_reg, regs,
			      DSC_REG_CHUNK_SIZE);
	mtk_ddp_write_relaxed(cmdq_pkt, pad_num, cmdq_reg, regs,
			      DSC_REG_PAD);
	mtk_ddp_write_relaxed(cmdq_pkt, chunk_size * dsc->slice_height,
			      cmdq_reg, regs, DSC_REG_BUF_SIZE);

	mtk_ddp_write_mask(cmdq_pkt,
			   FIELD_PREP(DSC_MODE_SLICE_MODE, slices > 1) |
			   FIELD_PREP(DSC_MODE_INIT_DELAY_HEIGHT, 1),
			   cmdq_reg, regs, DSC_REG_MODE, 0xffff);

	mtk_ddp_write_relaxed(cmdq_pkt, DSC_CFG_VALUE, cmdq_reg, regs,
			      DSC_REG_CFG);

	mtk_ddp_write_mask(cmdq_pkt, DSC_DBG_CKSM_CAL_EN, cmdq_reg, regs,
			   DSC_REG_DBG_CON, DSC_DBG_CKSM_CAL_EN);
	mtk_ddp_write_mask(cmdq_pkt,
			   FIELD_PREP(DSC_SHADOW_VERSION, shadow_version),
			   cmdq_reg, regs, DSC_REG_SHADOW, DSC_SHADOW_VERSION);

	mtk_ddp_write_relaxed(cmdq_pkt,
			      FIELD_PREP(DSC_ENC_WIDTH_PIC, dsc->pic_width) |
			      FIELD_PREP(DSC_ENC_WIDTH_SLICE, dsc->slice_width),
			      cmdq_reg, regs, DSC_REG_ENC_WIDTH);

	/*
	 * PPS0..PPS7. The hardware reset defaults for the RC buffer threshold
	 * and range tables (PPS8..PPS19) match the standard VESA DSC 1.1
	 * 8 bpc / 8 bpp tables, matching MediaTek's mtk_dsc1_config().
	 */
	pps[0] = FIELD_PREP(DSC_PPS0_LINE_BUF_DEPTH, dsc->line_buf_depth) |
		 FIELD_PREP(DSC_PPS0_BPC, dsc->bits_per_component) |
		 FIELD_PREP(DSC_PPS0_BPP, dsc->bits_per_pixel) |
		 FIELD_PREP(DSC_PPS0_RCT_ON, dsc->convert_rgb) |
		 FIELD_PREP(DSC_PPS0_BP_ENABLE, dsc->block_pred_enable);
	pps[1] = FIELD_PREP(DSC_PPS1_XMIT_DELAY, dsc->initial_xmit_delay) |
		 FIELD_PREP(DSC_PPS1_DEC_DELAY, dsc->initial_dec_delay);
	pps[2] = FIELD_PREP(DSC_PPS2_SCALE_VALUE, dsc->initial_scale_value) |
		 FIELD_PREP(DSC_PPS2_INC_INTERVAL,
			    dsc->scale_increment_interval);
	pps[3] = FIELD_PREP(DSC_PPS3_DEC_INTERVAL,
			    dsc->scale_decrement_interval) |
		 FIELD_PREP(DSC_PPS3_LINE_BPG_OFFSET,
			    dsc->first_line_bpg_offset);
	pps[4] = FIELD_PREP(DSC_PPS4_NFL_BPG_OFFSET, dsc->nfl_bpg_offset) |
		 FIELD_PREP(DSC_PPS4_SLICE_BPG_OFFSET, dsc->slice_bpg_offset);
	pps[5] = FIELD_PREP(DSC_PPS5_INITIAL_OFFSET, dsc->initial_offset) |
		 FIELD_PREP(DSC_PPS5_FINAL_OFFSET, dsc->final_offset);
	pps[6] = FIELD_PREP(DSC_PPS6_FLATNESS_MINQP, dsc->flatness_min_qp) |
		 FIELD_PREP(DSC_PPS6_FLATNESS_MAXQP, dsc->flatness_max_qp) |
		 FIELD_PREP(DSC_PPS6_RC_MODEL_SIZE, dsc->rc_model_size);
	pps[7] = FIELD_PREP(DSC_PPS7_RC_EDGE_FACTOR, dsc->rc_edge_factor) |
		 FIELD_PREP(DSC_PPS7_RC_QUANT_INCR_LIMIT0,
			    dsc->rc_quant_incr_limit0) |
		 FIELD_PREP(DSC_PPS7_RC_QUANT_INCR_LIMIT1,
			    dsc->rc_quant_incr_limit1) |
		 FIELD_PREP(DSC_PPS7_RC_TGT_OFFSET_HI,
			    dsc->rc_tgt_offset_high) |
		 FIELD_PREP(DSC_PPS7_RC_TGT_OFFSET_LO,
			    dsc->rc_tgt_offset_low);

	for (i = 0; i < ARRAY_SIZE(pps); i++)
		mtk_ddp_write_relaxed(cmdq_pkt, pps[i], cmdq_reg, regs,
				      DSC_REG_PPS(i));
}

static void mtk_dsc_mt6855_start(void __iomem *regs,
				 struct cmdq_client_reg *cmdq_reg,
				 struct cmdq_pkt *cmdq_pkt)
{
	/*
	 * Set DSC_EN before force-committing the shadow registers so the
	 * enabled state and programmed geometry/PPS latch together cleanly.
	 */
	mtk_ddp_write_mask(cmdq_pkt, DSC_CON_EN, cmdq_reg, regs,
			   DSC_REG_CON, DSC_CON_EN);
	mtk_ddp_write_mask(cmdq_pkt, DSC_SHADOW_FORCE_COMMIT, cmdq_reg, regs,
			   DSC_REG_SHADOW, DSC_SHADOW_FORCE_COMMIT);
	mtk_ddp_write_mask(cmdq_pkt, DSC_SHADOW_FORCE_COMMIT, cmdq_reg, regs,
			   DSC_REG_SHADOW + DSC_REG_DSC1_OFFSET,
			   DSC_SHADOW_FORCE_COMMIT);
}

static void mtk_dsc_mt6855_stop(void __iomem *regs,
				struct cmdq_client_reg *cmdq_reg,
				struct cmdq_pkt *cmdq_pkt)
{
	mtk_ddp_write_mask(cmdq_pkt, 0, cmdq_reg, regs, DSC_REG_CON, DSC_CON_EN);
}

const struct mtk_dsc_variant mtk_dsc_mt6855_variant = {
	.config = mtk_dsc_mt6855_config,
	.start = mtk_dsc_mt6855_start,
	.stop = mtk_dsc_mt6855_stop,
};
