/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef __MTK_DISP_DSC_MT6855_H
#define __MTK_DISP_DSC_MT6855_H

#include <linux/io.h>
#include <linux/types.h>

struct cmdq_client_reg;
struct cmdq_pkt;
struct drm_dsc_config;

/**
 * struct mtk_dsc_variant - SoC-specific DISP_DSC encoder programming
 * @config: program the encoder for a frame
 * @start: force-commit the shadow registers and enable the encoder
 * @stop: disable the encoder
 *
 * The variant is looked up by compatible in mtk_ddp_comp.c; SoCs whose DSC
 * block only needs the generic bypass/UFOE programming have no variant and
 * fall back to the mainline defaults.
 */
struct mtk_dsc_variant {
	void (*config)(void __iomem *regs, struct cmdq_client_reg *cmdq_reg,
		       unsigned int w, unsigned int h,
		       const struct drm_dsc_config *dsc,
		       struct cmdq_pkt *cmdq_pkt);
	void (*start)(void __iomem *regs, struct cmdq_client_reg *cmdq_reg,
		      struct cmdq_pkt *cmdq_pkt);
	void (*stop)(void __iomem *regs, struct cmdq_client_reg *cmdq_reg,
		     struct cmdq_pkt *cmdq_pkt);
};

extern const struct mtk_dsc_variant mtk_dsc_mt6855_variant;

#endif /* __MTK_DISP_DSC_MT6855_H */
