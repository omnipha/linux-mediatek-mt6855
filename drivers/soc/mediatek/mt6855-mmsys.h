/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * MT6855 (Dimensity 7025) MMSYS routing
 *
 * Ported from the beryl-mainline-linux MT6855 reference port (No-22-Github).
 * Register offsets and mux values are taken from the MediaTek MT6855 driver:
 *   drivers/gpu/drm/mediatek/mediatek_v2/mtk_drm_ddp.c
 *     MT6855_* defines                                          (:1960-2105)
 *     mtk_ddp_mout_en_MT6855()                                  (:11519)
 *     mtk_ddp_sel_in_MT6855()                                   (:11571)
 *     mtk_ddp_sout_sel_MT6855()                                 (:11648)
 *     mtk_ddp_ovl_bg_blend_en_MT6855()                          (:11689)
 *
 * Pipeline modelled for native DSC modeset:
 *
 *   OVL0 blend out -> MAIN_OVL_DISP_PQ0_SEL -> PQ0_SEL -> PQ0_SOUT_SEL ->
 *   DSC_WRAP0_L_SEL -> DSC_WRAP0 (DSC0) -> DSC_WRAP0_MOUT_EN -> MAIN0_SEL ->
 *   MAIN0_SOUT_SEL -> DSI0_SEL -> DSI0
 *
 * Note that MT6855 has no "OVL0_BLEND_MOUT_EN bit for RDMA0": the OVL output
 * is steered through the PQ0 mux chain, hence the multiple entries sharing
 * the (OVL0, DSC0) pair.
 */

#ifndef __SOC_MEDIATEK_MT6855_MMSYS_H
#define __SOC_MEDIATEK_MT6855_MMSYS_H

#define MT6855_MMSYS_OVL_CON				0xf08
#define MT6855_OVL0_GO_BLEND				BIT(0)
#define MT6855_OVL1_2L_GO_BLEND				BIT(5)

#define MT6855_DISP_MAIN_OVL_DISP_PQ0_SEL		0xf34
#define MT6855_MAIN_OVL_DISP_PQ0_FROM_OVL0_BLEND_MOUT	3
#define MT6855_DISP_PQ0_SEL				0xf38
#define MT6855_PQ0_FROM_MAIN_OVL_DISP_PQ0		1

#define MT6855_DISP_OVL0_BLEND_MOUT_EN			0xfcc
#define MT6855_OVL0_MOUT_TO_MAIN_OVL_DISP_PQ0		BIT(4)

#define MT6855_DISP_PQ0_SOUT_SEL			0xfac
#define MT6855_PQ0_SOUT_TO_DSC_WRAP0_L_SEL		4
#define MT6855_DISP_DSC_WRAP0_L_SEL			0xf68
#define MT6855_DSC_WRAP0_L_FROM_PQ0_SOUT		0
#define MT6855_DISP_DSC_WRAP0_MOUT_EN			0xff4
#define MT6855_DSC_WRAP0_MOUT_TO_MAIN0_SEL		0x1
#define MT6855_DISP_MAIN0_SEL				0xf78
#define MT6855_MAIN0_FROM_DSC_WRAP0_MOUT		3
#define MT6855_DISP_MAIN0_SOUT_SEL			0xfbc
#define MT6855_MAIN0_SOUT_TO_DSI0			1
#define MT6855_DISP_DSI0_SEL				0xf84
#define MT6855_DSI0_FROM_MAIN0_SOUT			1

static const struct mtk_mmsys_routes mt6855_mmsys_routing_table[] = {
	/* OVL0 -> DSC0: MAIN_OVL_DISP_PQ0 -> PQ0 -> DSC_WRAP0 -> MAIN0 */
	MMSYS_ROUTE(OVL, 0, DSC, 0,
		    MT6855_DISP_MAIN_OVL_DISP_PQ0_SEL, 0xf,
		    MT6855_MAIN_OVL_DISP_PQ0_FROM_OVL0_BLEND_MOUT),
	MMSYS_ROUTE(OVL, 0, DSC, 0,
		    MT6855_DISP_PQ0_SEL, 0xf,
		    MT6855_PQ0_FROM_MAIN_OVL_DISP_PQ0),
	MMSYS_ROUTE(OVL, 0, DSC, 0,
		    MT6855_DISP_OVL0_BLEND_MOUT_EN,
		    MT6855_OVL0_MOUT_TO_MAIN_OVL_DISP_PQ0,
		    MT6855_OVL0_MOUT_TO_MAIN_OVL_DISP_PQ0),
	MMSYS_ROUTE(OVL, 0, DSC, 0,
		    MT6855_DISP_PQ0_SOUT_SEL, 0xf,
		    MT6855_PQ0_SOUT_TO_DSC_WRAP0_L_SEL),
	MMSYS_ROUTE(OVL, 0, DSC, 0,
		    MT6855_DISP_DSC_WRAP0_L_SEL, 0xf,
		    MT6855_DSC_WRAP0_L_FROM_PQ0_SOUT),
	MMSYS_ROUTE(OVL, 0, DSC, 0,
		    MT6855_DISP_DSC_WRAP0_MOUT_EN, 0x1,
		    MT6855_DSC_WRAP0_MOUT_TO_MAIN0_SEL),
	MMSYS_ROUTE(OVL, 0, DSC, 0,
		    MT6855_DISP_MAIN0_SEL, 0xf,
		    MT6855_MAIN0_FROM_DSC_WRAP0_MOUT),
	/* OVL0 normal (non-background) blend; clear LK's OVL1_2L cascade bit */
	MMSYS_ROUTE(OVL, 0, DSC, 0,
		    MT6855_MMSYS_OVL_CON,
		    MT6855_OVL0_GO_BLEND | MT6855_OVL1_2L_GO_BLEND,
		    MT6855_OVL0_GO_BLEND),
	/* DSC0 -> DSI0: MAIN0_SOUT -> DSI0 */
	MMSYS_ROUTE(DSC, 0, DSI, 0,
		    MT6855_DISP_MAIN0_SOUT_SEL, 0xf,
		    MT6855_MAIN0_SOUT_TO_DSI0),
	MMSYS_ROUTE(DSC, 0, DSI, 0,
		    MT6855_DISP_DSI0_SEL, 0xf,
		    MT6855_DSI0_FROM_MAIN0_SOUT),
};

#endif /* __SOC_MEDIATEK_MT6855_MMSYS_H */
