// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2026 Omnipha
 * MediaTek MT6855 PERICFG_AO (0x11036000) clock gate driver.
 * Register offsets and bit shifts derived from stock MT6855 clk-mt6855-peri.
 */

#include <dt-bindings/clock/mediatek,mt6855-clk.h>
#include <linux/clk-provider.h>
#include <linux/of_address.h>
#include <linux/platform_device.h>

#include "clk-gate.h"
#include "clk-mtk.h"
#include "clk-mux.h"
#include "clk-pll.h"

static DEFINE_SPINLOCK(mt6855_clk_lock);

static const struct mtk_gate_regs perao0_cg_regs = {
	.sta_ofs = 0x10,
	.clr_ofs = 0x2c,
	.set_ofs = 0x28,
};

static const struct mtk_gate_regs perao1_cg_regs = {
	.sta_ofs = 0x14,
	.clr_ofs = 0x34,
	.set_ofs = 0x30,
};

#define GATE_PERAO0(_id, _name, _parent, _shift)			\
	GATE_MTK(_id, _name, _parent, &perao0_cg_regs, _shift, &mtk_clk_gate_ops_setclr)

#define GATE_PERAO1(_id, _name, _parent, _shift)			\
	GATE_MTK(_id, _name, _parent, &perao1_cg_regs, _shift, &mtk_clk_gate_ops_setclr)

static const struct mtk_gate perao_clks[] = {
	GATE_PERAO0(CLK_PERAO_UART0, "peraop_uart0", "clk26m", 0),
	GATE_PERAO0(CLK_PERAO_UART1, "peraop_uart1", "clk26m", 1),
	GATE_PERAO0(CLK_PERAO_PWM_HCLK, "peraop_pwm_hclk", "clk26m", 3),
	GATE_PERAO0(CLK_PERAO_PWM_BCLK, "peraop_pwm_bclk", "clk26m", 4),
	GATE_PERAO0(CLK_PERAO_PWM_FBCLK1, "peraop_pwm_fbclk1", "clk26m", 5),
	GATE_PERAO0(CLK_PERAO_PWM_FBCLK2, "peraop_pwm_fbclk2", "clk26m", 6),
	GATE_PERAO0(CLK_PERAO_PWM_FBCLK3, "peraop_pwm_fbclk3", "clk26m", 7),
	GATE_PERAO0(CLK_PERAO_PWM_FBCLK4, "peraop_pwm_fbclk4", "clk26m", 8),
	GATE_PERAO0(CLK_PERAO_BTIF_BCLK, "peraop_btif_bclk", "clk26m", 9),
	GATE_PERAO0(CLK_PERAO_DISP_PWM0, "peraop_disp_pwm0", "disp_pwm_sel", 10),
	GATE_PERAO0(CLK_PERAO_SPI0_BCLK, "peraop_spi0_bclk", "spi_sel", 11),
	GATE_PERAO0(CLK_PERAO_SPI1_BCLK, "peraop_spi1_bclk", "spi_sel", 12),
	GATE_PERAO0(CLK_PERAO_SPI2_BCLK, "peraop_spi2_bclk", "spi_sel", 13),
	GATE_PERAO0(CLK_PERAO_SPI3_BCLK, "peraop_spi3_bclk", "spi_sel", 14),
	GATE_PERAO0(CLK_PERAO_SPI4_BCLK, "peraop_spi4_bclk", "spi_sel", 15),
	GATE_PERAO0(CLK_PERAO_SPI5_BCLK, "peraop_spi5_bclk", "spi_sel", 16),
	GATE_PERAO0(CLK_PERAO_SPI6_BCLK, "peraop_spi6_bclk", "spi_sel", 17),
	GATE_PERAO0(CLK_PERAO_SPI7_BCLK, "peraop_spi7_bclk", "spi_sel", 18),
	GATE_PERAO0(CLK_PERAO_APDMA, "peraop_apdma", "clk26m", 28),
	GATE_PERAO0(CLK_PERAO_USB_PHY, "peraop_usb_phy", "clk26m", 30),
	GATE_PERAO0(CLK_PERAO_USB_SYS, "peraop_usb_sys", "clk26m", 31),
	GATE_PERAO1(CLK_PERAO_USB_DMA_BUS, "peraop_usb_dma_bus", "clk26m", 0),
	GATE_PERAO1(CLK_PERAO_USB_MCU_BUS, "peraop_usb_mcu_bus", "clk26m", 1),
	GATE_PERAO1(CLK_PERAO_MSDC1, "peraop_msdc1", "clk26m", 10),
	GATE_PERAO1(CLK_PERAO_MSDC1_HCLK, "peraop_msdc1_hclk", "clk26m", 11),
	GATE_PERAO1(CLK_PERAO_FMSDC50, "peraop_fmsdc50", "clk26m", 13),
	GATE_PERAO1(CLK_PERAO_FMSDC50_HCLK, "peraop_fmsdc50_hclk", "clk26m", 14),
	GATE_PERAO1(CLK_PERAO_FAES_MSDCFDE, "peraop_faes_msdcfde", "clk26m", 15),
	GATE_PERAO1(CLK_PERAO_MSDC50_XCLK, "peraop_msdc50_xclk", "clk26m", 16),
	GATE_PERAO1(CLK_PERAO_MSDC50_HCLK, "peraop_msdc50_hclk", "clk26m", 17),
	GATE_PERAO1(CLK_PERAO_AUDIO_SLV_PERI, "perao_audio_slv_peri", "clk26m", 29),
	GATE_PERAO1(CLK_PERAO_AUDIO_MST_PERI, "perao_audio_mst_peri", "clk26m", 30),
	GATE_PERAO1(CLK_PERAO_INTBUS_PERI, "perao_intbus_peri", "clk26m", 31),
};

static const struct mtk_clk_desc perao_desc = {
	.clks = perao_clks,
	.num_clks = ARRAY_SIZE(perao_clks),
};

static const struct of_device_id of_match_clk_mt6855_peri[] = {
	{ .compatible = "mediatek,mt6855-pericfg_ao", .data = &perao_desc },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, of_match_clk_mt6855_peri);

static struct platform_driver clk_mt6855_peri_drv = {
	.probe = mtk_clk_simple_probe,
	.remove = mtk_clk_simple_remove,
	.driver = {
		.name = "clk-mt6855-peri",
		.of_match_table = of_match_clk_mt6855_peri,
	},
};

static const struct mtk_fixed_clk topck_ufs_clks[] = {
	FIXED_CLK(CLK_TOP_MSDC30_1_SEL, "msdc30_1_sel", "clk26m", 200000000),
	FIXED_CLK(CLK_TOP_DISP_PWM_SEL, "disp_pwm_sel", "ulposc", 130000000),
	FIXED_CLK(CLK_TOP_AES_UFSFDE_SEL, "aes_ufsfde_ck", "clk26m", 273000000),
	FIXED_CLK(CLK_TOP_UFS_SEL, "ufs_ck", "clk26m", 208000000),
	FIXED_CLK(CLK_TOP_MAINPLL_D4, "mainpll_d4", "clk26m", 546000000),
	FIXED_CLK(CLK_TOP_MAINPLL_D4_D2, "mainpll_d4_d2", "clk26m", 273000000),
	FIXED_CLK(CLK_TOP_MAINPLL_D4_D4, "mainpll_d4_d4", "clk26m", 136500000),
	FIXED_CLK(CLK_TOP_UNIVPLL_D4, "univpll_d4", "clk26m", 624000000),
	FIXED_CLK(CLK_TOP_UNIVPLL_D4_D2, "univpll_d4_d2", "clk26m", 312000000),
	FIXED_CLK(CLK_TOP_UNIVPLL_D5, "univpll_d5", "clk26m", 499200000),
	FIXED_CLK(CLK_TOP_UNIVPLL_D6, "univpll_d6", "clk26m", 416000000),
	FIXED_CLK(CLK_TOP_UNIVPLL_D6_D2, "univpll_d6_d2", "clk26m", 208000000),
	FIXED_CLK(CLK_TOP_UNIVPLL_D6_D4, "univpll_d6_d4", "clk26m", 104000000),
	FIXED_CLK(CLK_TOP_UNIVPLL_D6_D8, "univpll_d6_d8", "clk26m", 52000000),
	FIXED_CLK(CLK_TOP_UNIVP_192M_CK, "univpll_192m_ck", "clk26m", 192000000),
	FIXED_CLK(CLK_TOP_IMGPLL_CK, "imgpll_ck", "clk26m", 650000000),
	FIXED_CLK(CLK_TOP_MMPLL_D4, "mmpll_d4", "clk26m", 687500000),
	FIXED_CLK(CLK_TOP_MMPLL_D6, "mmpll_d6", "clk26m", 458333333),
	FIXED_CLK(CLK_TOP_MMPLL_D7, "mmpll_d7", "clk26m", 392857143),
	FIXED_CLK(CLK_TOP_OSC_D2, "osc_d2", "ulposc", 130000000),
};

static const struct mtk_fixed_factor topck_factors[] = {
	FACTOR(CLK_TOP_SPI_SEL, "spi_sel", "univpll_d6_d2", 1, 1),
	FACTOR(CLK_TOP_UNIVP_192M_D4, "univpll_192m_d4", "univpll_192m_ck", 1, 4),
	FACTOR(CLK_TOP_UNIVP_192M_D8, "univpll_192m_d8", "univpll_192m_ck", 1, 8),
	FACTOR(CLK_TOP_UNIVP_192M_D10, "univpll_192m_d10", "univpll_192m_ck", 1, 10),
	FACTOR(CLK_TOP_UNIVP_192M_D16, "univpll_192m_d16", "univpll_192m_ck", 1, 16),
	FACTOR(CLK_TOP_UNIVP_192M_D32, "univpll_192m_d32", "univpll_192m_ck", 1, 32),
	FACTOR(CLK_TOP_APLL1, "apll1_ck", "apll1", 1, 1),
	FACTOR(CLK_TOP_APLL1_D2, "apll1_d2", "apll1", 1, 2),
	FACTOR(CLK_TOP_APLL1_D4, "apll1_d4", "apll1", 1, 4),
	FACTOR(CLK_TOP_APLL1_D8, "apll1_d8", "apll1", 1, 8),
	FACTOR(CLK_TOP_APLL2, "apll2_ck", "apll2", 1, 1),
	FACTOR(CLK_TOP_APLL2_D2, "apll2_d2", "apll2", 1, 2),
	FACTOR(CLK_TOP_APLL2_D4, "apll2_d4", "apll2", 1, 4),
	FACTOR(CLK_TOP_APLL2_D8, "apll2_d8", "apll2", 1, 8),
	FACTOR(CLK_TOP_TCK_26M_MX9, "tck_26m_mx9_ck", "clk26m", 1, 1),
	FACTOR(CLK_TOP_F26M_CK_D2, "f26m_d2", "clk26m", 1, 2),
	FACTOR(CLK_TOP_AUDIO_CK, "audio_ck", "audio_sel", 1, 1),
	FACTOR(CLK_TOP_AUD_ENGEN1_CK, "aud_engen1_ck", "aud_engen1_sel", 1, 1),
	FACTOR(CLK_TOP_AUD_ENGEN2_CK, "aud_engen2_ck", "aud_engen2_sel", 1, 1),
	FACTOR(CLK_TOP_AUD_1_CK, "aud_1_ck", "aud_1_sel", 1, 1),
	FACTOR(CLK_TOP_AUDIO_H_CK, "audio_h_ck", "audio_h_sel", 1, 1),
	FACTOR(CLK_TOP_CAM_CK, "cam_ck", "cam_sel", 1, 1),
};

static const char *const camtg_parents[] = {
	"tck_26m_mx9_ck",
	"univpll_192m_d8",
	"univpll_d6_d8",
	"univpll_192m_d4",
	"f26m_d2",
	"univpll_192m_d10",
	"univpll_192m_d16",
	"univpll_192m_d32",
};

static const char *const seninf_parents[] = {
	"tck_26m_mx9_ck",
	"osc_d2",
	"univpll_d6_d2",
	"imgpll_ck",
	"univpll_d4_d2",
	"mmpll_d7",
	"mmpll_d6",
	"univpll_d5",
};

static const char *const cam_parents[] = {
	"tck_26m_mx9_ck",
	"mainpll_d4",
	"mmpll_d4",
	"univpll_d4",
	"univpll_d5",
	"mmpll_d7",
	"mmpll_d6",
	"univpll_d6",
	"univpll_d4_d2",
	"imgpll_ck",
	"mainpll_d4_d2",
	"osc_d2",
};

static const char *const camtm_parents[] = {
	"tck_26m_mx9_ck",
	"osc_d2",
	"univpll_d6_d2",
	"univpll_d6_d4",
};

static const char *const audio_parents[] = {
	"tck_26m_mx9_ck",
	"mainpll_d5_d8",
	"mainpll_d7_d8",
	"mainpll_d4_d16",
};

static const char *const aud_intbus_parents[] = {
	"tck_26m_mx9_ck",
	"mainpll_d4_d4",
	"mainpll_d7_d4",
};

static const char *const aud_engen1_parents[] = {
	"tck_26m_mx9_ck",
	"apll1_d2",
	"apll1_d4",
	"apll1_d8",
};

static const char *const aud_engen2_parents[] = {
	"tck_26m_mx9_ck",
	"apll2_d2",
	"apll2_d4",
	"apll2_d8",
};

static const char *const aud_1_parents[] = {
	"tck_26m_mx9_ck",
	"apll1_ck",
};

static const char *const aud_2_parents[] = {
	"tck_26m_mx9_ck",
	"apll2_ck",
};

static const char *const audio_h_parents[] = {
	"tck_26m_mx9_ck",
	"univpll_d7_d2",
	"apll1_ck",
	"apll2_ck",
};

static const char *const apll_i2s_mck_parents[] = {
	"aud_1_sel",
	"aud_2_sel",
};

static const struct mtk_mux topck_audio_muxes[] = {
	/*
	 * Camera sensor MCLK muxes (CLK_CFG_3 @ 0x0030, CLK_CFG_UPDATE @ 0x0004):
	 * camtg_sel = CMMCLK0 (GPIO97), camtg2_sel = CMMCLK1 (GPIO98),
	 * camtg3_sel = CMMCLK2 (GPIO99), camtg4_sel = CMMCLK3 (GPIO100).
	 * Offsets, shifts, and parent table verified directly against stock
	 * MT6855 clk-mt6855.ko (vendor_boot_a ramdisk) and clk-mt8192.c.
	 */
	MUX_GATE_CLR_SET_UPD(CLK_TOP_CAMTG_SEL, "camtg_sel", camtg_parents,
			     0x0030, 0x0034, 0x0038, 0, 3, 7, 0x0004, 8),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_CAMTG2_SEL, "camtg2_sel", camtg_parents,
			     0x0030, 0x0034, 0x0038, 8, 3, 15, 0x0004, 9),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_CAMTG3_SEL, "camtg3_sel", camtg_parents,
			     0x0030, 0x0034, 0x0038, 16, 3, 23, 0x0004, 10),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_CAMTG4_SEL, "camtg4_sel", camtg_parents,
			     0x0030, 0x0034, 0x0038, 24, 3, 31, 0x0004, 11),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_CAMTG5_SEL, "camtg5_sel", camtg_parents,
			     0x0040, 0x0044, 0x0048, 0, 3, 7, 0x0004, 12),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_CAMTG6_SEL, "camtg6_sel", camtg_parents,
			     0x0040, 0x0044, 0x0048, 8, 3, 15, 0x0004, 13),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_AUDIO_SEL, "audio_sel", audio_parents,
			     0x0060, 0x0064, 0x0068, 16, 2, 23, 0x0004, 22),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_AUD_INTBUS_SEL, "aud_intbus_sel",
			     aud_intbus_parents,
			     0x0060, 0x0064, 0x0068, 24, 2, 31, 0x0004, 23),
	/* SENINF CSI-2 receiver clocks (CLK_CFG_8/9, verified against clk-mt6855.ko) */
	MUX_GATE_CLR_SET_UPD(CLK_TOP_SENINF_SEL, "seninf_sel", seninf_parents,
			     0x0080, 0x0084, 0x0088, 8, 3, 15, 0x0004, 29),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_SENINF1_SEL, "seninf1_sel", seninf_parents,
			     0x0080, 0x0084, 0x0088, 16, 3, 23, 0x0004, 30),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_SENINF2_SEL, "seninf2_sel", seninf_parents,
			     0x0080, 0x0084, 0x0088, 24, 3, 31, 0x0008, 0),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_SENINF3_SEL, "seninf3_sel", seninf_parents,
			     0x0090, 0x0094, 0x0098, 0, 3, 7, 0x0008, 1),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_AUD_ENGEN1_SEL, "aud_engen1_sel",
			     aud_engen1_parents,
			     0x0090, 0x0094, 0x0098, 16, 2, 23, 0x0008, 3),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_AUD_ENGEN2_SEL, "aud_engen2_sel",
			     aud_engen2_parents,
			     0x0090, 0x0094, 0x0098, 24, 2, 31, 0x0008, 4),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_AUD_1_SEL, "aud_1_sel", aud_1_parents,
			     0x00a0, 0x00a4, 0x00a8, 24, 1, 31, 0x0008, 8),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_AUD_2_SEL, "aud_2_sel", aud_2_parents,
			     0x00b0, 0x00b4, 0x00b8, 0, 1, 7, 0x0008, 9),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_AUDIO_H_SEL, "audio_h_sel",
			     audio_h_parents,
			     0x00c0, 0x00c4, 0x00c8, 8, 2, 15, 0x0008, 14),
	/* CAMSYS main & timer clocks (CLK_CFG_15, verified against clk-mt6855.ko) */
	MUX_GATE_CLR_SET_UPD(CLK_TOP_CAM_SEL, "cam_sel", cam_parents,
			     0x00f0, 0x00f4, 0x00f8, 0, 4, 7, 0x0008, 25),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_CAMTM_SEL, "camtm_sel", camtm_parents,
			     0x00f0, 0x00f4, 0x00f8, 8, 2, 15, 0x0008, 26),
};

static const struct mtk_composite topck_audio_composites[] = {
	MUX(CLK_TOP_APLL_I2S0_MCK_SEL, "apll_i2s0_mck_sel",
	    apll_i2s_mck_parents, 0x0320, 16, 1),
	MUX(CLK_TOP_APLL_I2S1_MCK_SEL, "apll_i2s1_mck_sel",
	    apll_i2s_mck_parents, 0x0320, 17, 1),
	MUX(CLK_TOP_APLL_I2S2_MCK_SEL, "apll_i2s2_mck_sel",
	    apll_i2s_mck_parents, 0x0320, 18, 1),
	MUX(CLK_TOP_APLL_I2S3_MCK_SEL, "apll_i2s3_mck_sel",
	    apll_i2s_mck_parents, 0x0320, 19, 1),
	MUX(CLK_TOP_APLL_I2S4_MCK_SEL, "apll_i2s4_mck_sel",
	    apll_i2s_mck_parents, 0x0320, 20, 1),
	MUX(CLK_TOP_APLL_I2S5_MCK_SEL, "apll_i2s5_mck_sel",
	    apll_i2s_mck_parents, 0x0320, 21, 1),
	DIV_GATE(CLK_TOP_APLL12_DIV0, "apll12_div0", "apll_i2s0_mck_sel",
		 0x0320, 0, 0x0328, 8, 0),
	DIV_GATE(CLK_TOP_APLL12_DIV1, "apll12_div1", "apll_i2s1_mck_sel",
		 0x0320, 1, 0x0328, 8, 8),
	DIV_GATE(CLK_TOP_APLL12_DIV2, "apll12_div2", "apll_i2s2_mck_sel",
		 0x0320, 2, 0x0328, 8, 16),
	DIV_GATE(CLK_TOP_APLL12_DIV3, "apll12_div3", "apll_i2s3_mck_sel",
		 0x0320, 3, 0x0328, 8, 24),
	DIV_GATE(CLK_TOP_APLL12_DIV4, "apll12_div4", "apll_i2s4_mck_sel",
		 0x0320, 4, 0x0334, 8, 0),
	DIV_GATE(CLK_TOP_APLL12_DIVB, "apll12_divb", "apll12_div4",
		 0x0320, 5, 0x0334, 8, 8),
	DIV_GATE(CLK_TOP_APLL12_DIV5, "apll12_div5", "apll_i2s5_mck_sel",
		 0x0320, 6, 0x0334, 8, 16),
};

static int clk_mt6855_topckgen_probe(struct platform_device *pdev)
{
	struct device_node *node = pdev->dev.of_node;
	struct clk_hw_onecell_data *clk_data;
	void __iomem *base;
	int r;

	base = of_iomap(node, 0);
	if (!base)
		return -ENOMEM;

	clk_data = mtk_alloc_clk_data(CLK_TOP_NR_CLK);
	if (!clk_data) {
		r = -ENOMEM;
		goto err_unmap;
	}

	r = mtk_clk_register_fixed_clks(topck_ufs_clks,
					ARRAY_SIZE(topck_ufs_clks), clk_data);
	if (r)
		goto err_free;

	r = mtk_clk_register_factors(topck_factors,
				     ARRAY_SIZE(topck_factors), clk_data);
	if (r)
		goto err_unreg_fixed;

	r = mtk_clk_register_muxes(&pdev->dev, topck_audio_muxes,
				   ARRAY_SIZE(topck_audio_muxes), node,
				   &mt6855_clk_lock, clk_data);
	if (r)
		goto err_unreg_factors;

	r = mtk_clk_register_composites(&pdev->dev, topck_audio_composites,
					ARRAY_SIZE(topck_audio_composites),
					base, &mt6855_clk_lock, clk_data);
	if (r)
		goto err_unreg_muxes;

	r = of_clk_add_hw_provider(node, of_clk_hw_onecell_get, clk_data);
	if (r)
		goto err_unreg_composites;

	platform_set_drvdata(pdev, clk_data);
	return 0;

err_unreg_composites:
	mtk_clk_unregister_composites(topck_audio_composites,
				      ARRAY_SIZE(topck_audio_composites),
				      clk_data);
err_unreg_muxes:
	mtk_clk_unregister_muxes(topck_audio_muxes,
				 ARRAY_SIZE(topck_audio_muxes), clk_data);
err_unreg_factors:
	mtk_clk_unregister_factors(topck_factors,
				   ARRAY_SIZE(topck_factors), clk_data);
err_unreg_fixed:
	mtk_clk_unregister_fixed_clks(topck_ufs_clks,
				      ARRAY_SIZE(topck_ufs_clks), clk_data);
err_free:
	mtk_free_clk_data(clk_data);
err_unmap:
	iounmap(base);
	return r;
}

static void clk_mt6855_topckgen_remove(struct platform_device *pdev)
{
	struct clk_hw_onecell_data *clk_data = platform_get_drvdata(pdev);

	of_clk_del_provider(pdev->dev.of_node);
	mtk_clk_unregister_composites(topck_audio_composites,
				      ARRAY_SIZE(topck_audio_composites),
				      clk_data);
	mtk_clk_unregister_muxes(topck_audio_muxes,
				 ARRAY_SIZE(topck_audio_muxes), clk_data);
	mtk_clk_unregister_factors(topck_factors,
				   ARRAY_SIZE(topck_factors), clk_data);
	mtk_clk_unregister_fixed_clks(topck_ufs_clks,
				      ARRAY_SIZE(topck_ufs_clks), clk_data);
	mtk_free_clk_data(clk_data);
}

static const struct of_device_id of_match_clk_mt6855_topckgen[] = {
	{ .compatible = "mediatek,mt6855-topckgen" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, of_match_clk_mt6855_topckgen);

static struct platform_driver clk_mt6855_topckgen_drv = {
	.probe = clk_mt6855_topckgen_probe,
	.remove = clk_mt6855_topckgen_remove,
	.driver = {
		.name = "clk-mt6855-topckgen",
		.of_match_table = of_match_clk_mt6855_topckgen,
	},
};

/*
 * Stock vendor_boot_a DTBs point all display block clocks (dispsys_config,
 * disp_ovl0, disp_dsc_wrap0, dsi0 engine/digital) at /syscon@14000000
 * ("mediatek,mt6855-dispsys").  Provide nominal 435 MHz (DISP0 OPP2)
 * fixed-rate stub clocks without claiming or writing 0x14000000 MMIO so
 * mtk-mmsys keeps exclusive MMIO ownership and LK's live CG gates remain
 * untouched.
 */
#define MT6855_DISPSYS_NR_CLK	64
#define MT6855_DISPSYS_RATE_HZ	435000000UL

static int clk_mt6855_dispsys_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct clk_hw_onecell_data *clk_data;
	int i, r;

	clk_data = mtk_alloc_clk_data(MT6855_DISPSYS_NR_CLK);
	if (!clk_data)
		return -ENOMEM;

	for (i = 0; i < MT6855_DISPSYS_NR_CLK; i++) {
		char *name = devm_kasprintf(dev, GFP_KERNEL, "mm_disp_clk_%d", i);
		struct clk_hw *hw;

		if (!name) {
			r = -ENOMEM;
			goto err_unreg;
		}
		hw = devm_clk_hw_register_fixed_rate(dev, name, NULL, 0,
						     MT6855_DISPSYS_RATE_HZ);
		if (IS_ERR(hw)) {
			r = PTR_ERR(hw);
			goto err_unreg;
		}
		clk_data->hws[i] = hw;
	}

	r = of_clk_add_hw_provider(dev->of_node, of_clk_hw_onecell_get,
				   clk_data);
	if (r)
		goto err_unreg;

	platform_set_drvdata(pdev, clk_data);
	dev_info(dev, "registered %d nominal %lu MHz dispsys stub clocks\n",
		 MT6855_DISPSYS_NR_CLK, MT6855_DISPSYS_RATE_HZ / 1000000UL);
	return 0;

err_unreg:
	mtk_free_clk_data(clk_data);
	return r;
}

static void clk_mt6855_dispsys_remove(struct platform_device *pdev)
{
	struct clk_hw_onecell_data *clk_data = platform_get_drvdata(pdev);

	of_clk_del_provider(pdev->dev.of_node);
	mtk_free_clk_data(clk_data);
}

static const struct of_device_id of_match_clk_mt6855_dispsys[] = {
	{ .compatible = "mediatek,mt6855-dispsys" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, of_match_clk_mt6855_dispsys);

static struct platform_driver clk_mt6855_dispsys_drv = {
	.probe = clk_mt6855_dispsys_probe,
	.remove = clk_mt6855_dispsys_remove,
	.driver = {
		.name = "clk-mt6855-dispsys",
		.of_match_table = of_match_clk_mt6855_dispsys,
	},
};

/*
 * MT6855 INFRACFG_AO (0x10001000) clocks for LVTS, CCIF, and DPMAIF (#97).
 *
 * Index 0 (CLK_IFRAO_THERM) remains a fixed 26 MHz stub for lvts@10315000
 * without toggling hardware gates on probe.  The CCIF (4, 5, 6, 8, 15, 24)
 * and DPMAIF (12, 22, 25) gate offsets/bits match MiCode beryl-u-oss
 * drivers/clk/mediatek/clk-mt6855-bus.c and stock clk-dbg-mt6855.ko;
 * indices match beryl DT consumers (inferred for KK11 pending stock DTB read).
 * mtk_clk_register_gates() uses device_node_to_regmap() on the shared syscon
 * node without claiming 0x10001000 exclusively.  Parents use "clk26m" until
 * topckgen exposes axi_ck / dpmaif_main_ck / f26m_ck.
 */
#define MT6855_CLK_IFRAO_THERM			0
#define MT6855_CLK_IFRAO_CCIF1_AP		4
#define MT6855_CLK_IFRAO_CCIF1_MD		5
#define MT6855_CLK_IFRAO_CCIF_AP		6
#define MT6855_CLK_IFRAO_CCIF_MD		8
#define MT6855_CLK_IFRAO_CLDMA_BCLK		12
#define MT6855_CLK_IFRAO_CCIF5_MD		15
#define MT6855_CLK_IFRAO_DPMAIF_MAIN		22
#define MT6855_CLK_IFRAO_CCIF4_MD		24
#define MT6855_CLK_IFRAO_RG_MMW_DPMAIF26M_CK	25
#define MT6855_INFRACFG_AO_NR_CLK		26
#define MT6855_INFRACFG_AO_THERM_HZ		26000000UL

static const struct mtk_gate_regs ifrao1_cg_regs = {
	.set_ofs = 0x88,
	.clr_ofs = 0x8c,
	.sta_ofs = 0x94,
};

static const struct mtk_gate_regs ifrao2_cg_regs = {
	.set_ofs = 0xa4,
	.clr_ofs = 0xa8,
	.sta_ofs = 0xac,
};

static const struct mtk_gate_regs ifrao3_cg_regs = {
	.set_ofs = 0xc0,
	.clr_ofs = 0xc4,
	.sta_ofs = 0xc8,
};

static const struct mtk_gate_regs ifrao4_cg_regs = {
	.set_ofs = 0xe0,
	.clr_ofs = 0xe4,
	.sta_ofs = 0xe8,
};

#define GATE_IFRAO1(_id, _name, _parent, _shift)			\
	GATE_MTK(_id, _name, _parent, &ifrao1_cg_regs, _shift,		\
		 &mtk_clk_gate_ops_setclr)

#define GATE_IFRAO2(_id, _name, _parent, _shift)			\
	GATE_MTK(_id, _name, _parent, &ifrao2_cg_regs, _shift,		\
		 &mtk_clk_gate_ops_setclr)

#define GATE_IFRAO3(_id, _name, _parent, _shift)			\
	GATE_MTK(_id, _name, _parent, &ifrao3_cg_regs, _shift,		\
		 &mtk_clk_gate_ops_setclr)

#define GATE_IFRAO4(_id, _name, _parent, _shift)			\
	GATE_MTK(_id, _name, _parent, &ifrao4_cg_regs, _shift,		\
		 &mtk_clk_gate_ops_setclr)

static const struct mtk_gate ifrao_clks[] = {
	GATE_IFRAO1(MT6855_CLK_IFRAO_CCIF1_AP, "ifrao_ccif1_ap", "clk26m", 12),
	GATE_IFRAO1(MT6855_CLK_IFRAO_CCIF1_MD, "ifrao_ccif1_md", "clk26m", 13),
	GATE_IFRAO1(MT6855_CLK_IFRAO_CCIF_AP, "ifrao_ccif_ap", "clk26m", 23),
	GATE_IFRAO1(MT6855_CLK_IFRAO_CCIF_MD, "ifrao_ccif_md", "clk26m", 26),
	GATE_IFRAO2(MT6855_CLK_IFRAO_CLDMA_BCLK, "ifrao_cldmabclk", "clk26m", 3),
	GATE_IFRAO3(MT6855_CLK_IFRAO_CCIF5_MD, "ifrao_ccif5_md", "clk26m", 10),
	GATE_IFRAO3(MT6855_CLK_IFRAO_DPMAIF_MAIN, "ifrao_dpmaif_main", "clk26m", 26),
	GATE_IFRAO3(MT6855_CLK_IFRAO_CCIF4_MD, "ifrao_ccif4_md", "clk26m", 29),
	GATE_IFRAO4(MT6855_CLK_IFRAO_RG_MMW_DPMAIF26M_CK,
		    "ifrao_dpmaif_26m_set", "clk26m", 17),
};

static int clk_mt6855_infracfg_ao_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct clk_hw_onecell_data *clk_data;
	struct clk_hw *hw;
	int r;

	clk_data = mtk_alloc_clk_data(MT6855_INFRACFG_AO_NR_CLK);
	if (!clk_data)
		return -ENOMEM;

	hw = devm_clk_hw_register_fixed_rate(dev, "ifrao_therm", NULL, 0,
					     MT6855_INFRACFG_AO_THERM_HZ);
	if (IS_ERR(hw)) {
		r = PTR_ERR(hw);
		goto err_free;
	}
	clk_data->hws[MT6855_CLK_IFRAO_THERM] = hw;

	r = mtk_clk_register_gates(dev, dev->of_node, ifrao_clks,
				   ARRAY_SIZE(ifrao_clks), clk_data);
	if (r)
		goto err_free;

	r = of_clk_add_hw_provider(dev->of_node, of_clk_hw_onecell_get,
				   clk_data);
	if (r)
		goto err_unreg_gates;

	platform_set_drvdata(pdev, clk_data);
	dev_info(dev,
		 "registered infracfg_ao stub 0 (ifrao_therm) + %zu CCIF/DPMAIF gates\n",
		 ARRAY_SIZE(ifrao_clks));
	return 0;

err_unreg_gates:
	mtk_clk_unregister_gates(ifrao_clks, ARRAY_SIZE(ifrao_clks), clk_data);
err_free:
	mtk_free_clk_data(clk_data);
	return r;
}

static void clk_mt6855_infracfg_ao_remove(struct platform_device *pdev)
{
	struct clk_hw_onecell_data *clk_data = platform_get_drvdata(pdev);

	of_clk_del_provider(pdev->dev.of_node);
	mtk_clk_unregister_gates(ifrao_clks, ARRAY_SIZE(ifrao_clks), clk_data);
	mtk_free_clk_data(clk_data);
}

static const struct of_device_id of_match_clk_mt6855_infracfg_ao[] = {
	{ .compatible = "mediatek,mt6855-infracfg_ao" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, of_match_clk_mt6855_infracfg_ao);

static struct platform_driver clk_mt6855_infracfg_ao_drv = {
	.probe = clk_mt6855_infracfg_ao_probe,
	.remove = clk_mt6855_infracfg_ao_remove,
	.driver = {
		.name = "clk-mt6855-infracfg-ao",
		.of_match_table = of_match_clk_mt6855_infracfg_ao,
	},
};

/*
 * MT6855 APMIXEDSYS (0x1000c000): expose only APLL1 (id=8) and APLL2 (id=9)
 * for audio bring-up so CPU/MAIN/UNIV/GPU PLLs remain untouched on probe.
 * Offsets verified directly against stock MT6855 clk-mt6855.ko.
 */
#define MT6855_PLL_FMAX		(3800UL * MHZ)
#define MT6855_PLL_FMIN		(1500UL * MHZ)
#define MT6855_INTEGER_BITS	8

static const struct mtk_pll_data mt6855_apmixed_plls[] = {
	{
		.id = CLK_APMIXED_APLL1,
		.name = "apll1",
		.reg = 0x0328,
		.pwr_reg = 0x0338,
		.en_mask = 0,
		.flags = 0,
		.rst_bar_mask = 0,
		.fmax = MT6855_PLL_FMAX,
		.fmin = MT6855_PLL_FMIN,
		.pcwbits = 32,
		.pcwibits = MT6855_INTEGER_BITS,
		.pd_reg = 0x032c,
		.pd_shift = 24,
		.tuner_reg = 0x0040,
		.tuner_en_reg = 0x000c,
		.tuner_en_bit = 0,
		.pcw_reg = 0x0330,
		.pcw_shift = 0,
		.pcw_chg_reg = 0x032c,
		.en_reg = 0x0328,
		.pll_en_bit = 0,
	},
	{
		.id = CLK_APMIXED_APLL2,
		.name = "apll2",
		.reg = 0x033c,
		.pwr_reg = 0x034c,
		.en_mask = 0,
		.flags = 0,
		.rst_bar_mask = 0,
		.fmax = MT6855_PLL_FMAX,
		.fmin = MT6855_PLL_FMIN,
		.pcwbits = 32,
		.pcwibits = MT6855_INTEGER_BITS,
		.pd_reg = 0x0340,
		.pd_shift = 24,
		.tuner_reg = 0x0044,
		.tuner_en_reg = 0x000c,
		.tuner_en_bit = 5,
		.pcw_reg = 0x0344,
		.pcw_shift = 0,
		.pcw_chg_reg = 0x0340,
		.en_reg = 0x033c,
		.pll_en_bit = 0,
	},
};

static int clk_mt6855_apmixed_probe(struct platform_device *pdev)
{
	struct clk_hw_onecell_data *clk_data;
	int r;

	clk_data = mtk_alloc_clk_data(CLK_APMIXED_NR_CLK);
	if (!clk_data)
		return -ENOMEM;

	r = mtk_clk_register_plls(&pdev->dev, mt6855_apmixed_plls,
				  ARRAY_SIZE(mt6855_apmixed_plls), clk_data);
	if (r)
		goto err_free;

	r = of_clk_add_hw_provider(pdev->dev.of_node, of_clk_hw_onecell_get,
				   clk_data);
	if (r)
		goto err_unreg;

	platform_set_drvdata(pdev, clk_data);
	dev_info(&pdev->dev, "registered MT6855 APMIXEDSYS APLL1/APLL2 clocks\n");
	return 0;

err_unreg:
	mtk_clk_unregister_plls(mt6855_apmixed_plls,
				ARRAY_SIZE(mt6855_apmixed_plls), clk_data);
err_free:
	mtk_free_clk_data(clk_data);
	return r;
}

static void clk_mt6855_apmixed_remove(struct platform_device *pdev)
{
	struct clk_hw_onecell_data *clk_data = platform_get_drvdata(pdev);

	of_clk_del_provider(pdev->dev.of_node);
	mtk_clk_unregister_plls(mt6855_apmixed_plls,
				ARRAY_SIZE(mt6855_apmixed_plls), clk_data);
	mtk_free_clk_data(clk_data);
}

static const struct of_device_id of_match_clk_mt6855_apmixed[] = {
	{ .compatible = "mediatek,mt6855-apmixedsys" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, of_match_clk_mt6855_apmixed);

static struct platform_driver clk_mt6855_apmixed_drv = {
	.probe = clk_mt6855_apmixed_probe,
	.remove = clk_mt6855_apmixed_remove,
	.driver = {
		.name = "clk-mt6855-apmixed",
		.of_match_table = of_match_clk_mt6855_apmixed,
	},
};

/*
 * MT6855 AFE internal audio gates (syscon@11050000, AUDIO_TOP_CON0/1/2).
 * Offsets and shifts verified directly against stock clk-mt6855-adsp.ko.
 * shared_io avoids conflicting with mt6855-afe-pcm@11050000 MMIO mapping.
 */
static const struct mtk_gate_regs afe0_cg_regs = {
	.set_ofs = 0x0,
	.clr_ofs = 0x0,
	.sta_ofs = 0x0,
};

static const struct mtk_gate_regs afe1_cg_regs = {
	.set_ofs = 0x4,
	.clr_ofs = 0x4,
	.sta_ofs = 0x4,
};

static const struct mtk_gate_regs afe2_cg_regs = {
	.set_ofs = 0x8,
	.clr_ofs = 0x8,
	.sta_ofs = 0x8,
};

#define GATE_AFE0(_id, _name, _parent, _shift) \
	GATE_MTK(_id, _name, _parent, &afe0_cg_regs, _shift, &mtk_clk_gate_ops_no_setclr)

#define GATE_AFE1(_id, _name, _parent, _shift) \
	GATE_MTK(_id, _name, _parent, &afe1_cg_regs, _shift, &mtk_clk_gate_ops_no_setclr)

#define GATE_AFE2(_id, _name, _parent, _shift) \
	GATE_MTK(_id, _name, _parent, &afe2_cg_regs, _shift, &mtk_clk_gate_ops_no_setclr)

static const struct mtk_gate afe_clks[] = {
	GATE_AFE0(CLK_AFE_AFE, "afe_afe", "audio_ck", 2),
	GATE_AFE0(CLK_AFE_22M, "afe_22m", "aud_engen1_ck", 8),
	GATE_AFE0(CLK_AFE_24M, "afe_24m", "aud_engen2_ck", 9),
	GATE_AFE0(CLK_AFE_APLL2_TUNER, "afe_apll2_tuner", "aud_engen2_ck", 18),
	GATE_AFE0(CLK_AFE_APLL_TUNER, "afe_apll_tuner", "aud_engen1_ck", 19),
	GATE_AFE0(CLK_AFE_TDM_CK, "afe_tdm_ck", "aud_1_ck", 20),
	GATE_AFE0(CLK_AFE_ADC, "afe_adc", "audio_ck", 24),
	GATE_AFE0(CLK_AFE_DAC, "afe_dac", "audio_ck", 25),
	GATE_AFE0(CLK_AFE_DAC_PREDIS, "afe_dac_predis", "audio_ck", 26),
	GATE_AFE0(CLK_AFE_TML, "afe_tml", "audio_ck", 27),
	GATE_AFE0(CLK_AFE_NLE, "afe_nle", "audio_ck", 28),
	GATE_AFE1(CLK_AFE_GENERAL3_ASRC, "afe_general3_asrc", "audio_ck", 11),
	GATE_AFE1(CLK_AFE_CONNSYS_I2S_ASRC, "afe_connsys_i2s_asrc", "audio_ck", 12),
	GATE_AFE1(CLK_AFE_GENERAL1_ASRC, "afe_general1_asrc", "audio_ck", 13),
	GATE_AFE1(CLK_AFE_GENERAL2_ASRC, "afe_general2_asrc", "audio_ck", 14),
	GATE_AFE1(CLK_AFE_DAC_HIRES, "afe_dac_hires", "audio_h_ck", 15),
	GATE_AFE1(CLK_AFE_ADC_HIRES, "afe_adc_hires", "audio_h_ck", 16),
	GATE_AFE1(CLK_AFE_ADC_HIRES_TML, "afe_adc_hires_tml", "audio_h_ck", 17),
	GATE_AFE1(CLK_AFE_3RD_DAC, "afe_3rd_dac", "audio_ck", 28),
	GATE_AFE1(CLK_AFE_3RD_DAC_PREDIS, "afe_3rd_dac_predis", "audio_ck", 29),
	GATE_AFE1(CLK_AFE_3RD_DAC_TML, "afe_3rd_dac_tml", "audio_ck", 30),
	GATE_AFE1(CLK_AFE_3RD_DAC_HIRES, "afe_3rd_dac_hires", "audio_h_ck", 31),
	GATE_AFE2(CLK_AFE_I2S5_BCLK, "afe_i2s5_bclk", "audio_ck", 0),
	GATE_AFE2(CLK_AFE_I2S6_BCLK, "afe_i2s6_bclk", "audio_ck", 1),
	GATE_AFE2(CLK_AFE_I2S7_BCLK, "afe_i2s7_bclk", "audio_ck", 2),
	GATE_AFE2(CLK_AFE_I2S8_BCLK, "afe_i2s8_bclk", "audio_ck", 3),
	GATE_AFE2(CLK_AFE_I2S9_BCLK, "afe_i2s9_bclk", "audio_ck", 4),
	GATE_AFE2(CLK_AFE_ETDM_IN0_BCLK, "afe_etdm_in0_bclk", "audio_ck", 5),
	GATE_AFE2(CLK_AFE_ETDM_OUT0_BCLK, "afe_etdm_out0_bclk", "audio_ck", 6),
	GATE_AFE2(CLK_AFE_I2S1_BCLK, "afe_i2s1_bclk", "audio_ck", 7),
	GATE_AFE2(CLK_AFE_I2S2_BCLK, "afe_i2s2_bclk", "audio_ck", 8),
	GATE_AFE2(CLK_AFE_I2S3_BCLK, "afe_i2s3_bclk", "audio_ck", 9),
	GATE_AFE2(CLK_AFE_I2S4_BCLK, "afe_i2s4_bclk", "audio_ck", 10),
	GATE_AFE2(CLK_AFE_ETDM_IN1_BCLK, "afe_etdm_in1_bclk", "audio_ck", 23),
	GATE_AFE2(CLK_AFE_ETDM_OUT1_BCLK, "afe_etdm_out1_bclk", "audio_ck", 24),
};

static const struct mtk_clk_desc afe_desc = {
	.clks = afe_clks,
	.num_clks = ARRAY_SIZE(afe_clks),
	.shared_io = true,
};

static const struct of_device_id of_match_clk_mt6855_afe[] = {
	{ .compatible = "mediatek,mt6855-afe", .data = &afe_desc },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, of_match_clk_mt6855_afe);

static struct platform_driver clk_mt6855_afe_drv = {
	.probe = mtk_clk_simple_probe,
	.remove = mtk_clk_simple_remove,
	.driver = {
		.name = "clk-mt6855-afe",
		.of_match_table = of_match_clk_mt6855_afe,
	},
};

/*
 * MT6855 CAMSYS_MAIN (0x1a000000), CAMSYS_RAWA (0x1a04f000), and
 * CAMSYS_RAWB (0x1a06f000) CG gate drivers.
 * Offsets and shifts verified directly against stock clk-mt6855-cam_m.ko
 * and clk-mt6855-cam.ko.  need_runtime_pm ensures CAM_MAIN / CAM_SUBA /
 * CAM_SUBB power domains are powered on around every MMIO access.
 */
static const struct mtk_gate_regs cam_cg_regs = {
	.sta_ofs = 0x0,
	.set_ofs = 0x4,
	.clr_ofs = 0x8,
};

#define GATE_CAM_M(_id, _name, _parent, _shift) \
	GATE_MTK(_id, _name, _parent, &cam_cg_regs, _shift, &mtk_clk_gate_ops_setclr)

static const struct mtk_gate cam_m_clks[] = {
	GATE_CAM_M(CLK_CAM_M_LARB13, "cam_m_larb13", "cam_ck", 0),
	GATE_CAM_M(CLK_CAM_M_DFP_VAD, "cam_m_dfp_vad", "cam_ck", 1),
	GATE_CAM_M(CLK_CAM_M_LARB14, "cam_m_larb14", "cam_ck", 2),
	GATE_CAM_M(CLK_CAM_M_CAM, "cam_m_cam", "cam_ck", 6),
	GATE_CAM_M(CLK_CAM_M_CAMTG, "cam_m_camtg", "cam_ck", 7),
	GATE_CAM_M(CLK_CAM_M_SENINF, "cam_m_seninf", "cam_ck", 8),
	GATE_CAM_M(CLK_CAM_M_CAMSV0, "cam_m_camsv0", "cam_ck", 9),
	GATE_CAM_M(CLK_CAM_M_CAMSV1, "cam_m_camsv1", "cam_ck", 10),
	GATE_CAM_M(CLK_CAM_M_CAMSV2, "cam_m_camsv2", "cam_ck", 11),
	GATE_CAM_M(CLK_CAM_M_CAMSV3, "cam_m_camsv3", "cam_ck", 12),
	GATE_CAM_M(CLK_CAM_M_CCU0, "cam_m_ccu0", "cam_ck", 13),
	GATE_CAM_M(CLK_CAM_M_CCU1, "cam_m_ccu1", "cam_ck", 14),
	GATE_CAM_M(CLK_CAM_M_MRAW0, "cam_m_mraw0", "cam_ck", 15),
	GATE_CAM_M(CLK_CAM_M_FAKE_ENG, "cam_m_fake_eng", "cam_ck", 17),
	GATE_CAM_M(CLK_CAM_M_CCU_GALS, "cam_m_ccu_gals", "cam_ck", 18),
	GATE_CAM_M(CLK_CAM_M_CAM2MM_GALS, "cam_m_cam2mm_gals", "cam_ck", 19),
	GATE_CAM_M(CLK_CAM_M_CAMSV4, "cam_m_camsv4", "cam_ck", 20),
	GATE_CAM_M(CLK_CAM_M_PDA, "cam_m_pda", "cam_ck", 21),
};

static const struct mtk_clk_desc cam_m_desc = {
	.clks = cam_m_clks,
	.num_clks = ARRAY_SIZE(cam_m_clks),
	.shared_io = true,
	.need_runtime_pm = true,
};

static const struct mtk_gate cam_ra_clks[] = {
	GATE_CAM_M(CLK_CAM_RA_LARBX, "cam_ra_larbx", "cam_ck", 0),
	GATE_CAM_M(CLK_CAM_RA_CAM, "cam_ra_cam", "cam_ck", 1),
	GATE_CAM_M(CLK_CAM_RA_CAMTG, "cam_ra_camtg", "cam_ck", 2),
};

static const struct mtk_clk_desc cam_ra_desc = {
	.clks = cam_ra_clks,
	.num_clks = ARRAY_SIZE(cam_ra_clks),
	.shared_io = true,
	.need_runtime_pm = true,
};

static const struct mtk_gate cam_rb_clks[] = {
	GATE_CAM_M(CLK_CAM_RB_LARBX, "cam_rb_larbx", "cam_ck", 0),
	GATE_CAM_M(CLK_CAM_RB_CAM, "cam_rb_cam", "cam_ck", 1),
	GATE_CAM_M(CLK_CAM_RB_CAMTG, "cam_rb_camtg", "cam_ck", 2),
};

static const struct mtk_clk_desc cam_rb_desc = {
	.clks = cam_rb_clks,
	.num_clks = ARRAY_SIZE(cam_rb_clks),
	.shared_io = true,
	.need_runtime_pm = true,
};

/*
 * MMINFRA_CONFIG (0x1e800000) — CG offsets and gate bits verified from stock
 * clk-mt6855-mmsys.ko and live /dev/mem reads (0x1e800100=0xfffffff8,
 * 0x1e800110=0xfffdffff). MM_INFRA PD (id=13) is always on.
 * Keep these four MMINFRA SMI/GCE gates CLK_IS_CRITICAL: mediatek-drm/cmdq
 * on LARB0 (which stays in physical bypass) depend on mminfra_smi and GCE
 * remaining enabled when smi_disp_comm/disp_iommu runtime-suspend at idle.
 */
static const struct mtk_gate_regs mminfra0_cg_regs = {
	.set_ofs = 0x104,
	.clr_ofs = 0x108,
	.sta_ofs = 0x100,
};

static const struct mtk_gate_regs mminfra1_cg_regs = {
	.set_ofs = 0x114,
	.clr_ofs = 0x118,
	.sta_ofs = 0x110,
};

#define GATE_MMINFRA0(_id, _name, _parent, _shift)			\
	GATE_MTK_FLAGS(_id, _name, _parent, &mminfra0_cg_regs, _shift,	\
		       &mtk_clk_gate_ops_setclr, CLK_IS_CRITICAL)

#define GATE_MMINFRA1(_id, _name, _parent, _shift)			\
	GATE_MTK_FLAGS(_id, _name, _parent, &mminfra1_cg_regs, _shift,	\
		       &mtk_clk_gate_ops_setclr, CLK_IS_CRITICAL)

static const struct mtk_gate mminfra_config_clks[] = {
	GATE_MMINFRA0(CLK_MMINFRA_GCE_D, "mminfra_gce_d", "clk26m", 0),
	GATE_MMINFRA0(CLK_MMINFRA_GCE_M, "mminfra_gce_m", "clk26m", 1),
	GATE_MMINFRA0(CLK_MMINFRA_SMI, "mminfra_smi", "clk26m", 2),
	GATE_MMINFRA1(CLK_MMINFRA_GCE_26M, "mminfra_gce_26m", "clk26m", 17),
};

static const struct mtk_clk_desc mminfra_config_desc = {
	.clks = mminfra_config_clks,
	.num_clks = ARRAY_SIZE(mminfra_config_clks),
	.shared_io = true,
};

static const struct of_device_id of_match_clk_mt6855_cam[] = {
	{ .compatible = "mediatek,mt6855-camsys_main", .data = &cam_m_desc },
	{ .compatible = "mediatek,mt6855-camsys_rawa", .data = &cam_ra_desc },
	{ .compatible = "mediatek,mt6855-camsys_rawb", .data = &cam_rb_desc },
	{ .compatible = "mediatek,mt6855-mminfra_config", .data = &mminfra_config_desc },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, of_match_clk_mt6855_cam);

static struct platform_driver clk_mt6855_cam_drv = {
	.probe = mtk_clk_simple_probe,
	.remove = mtk_clk_simple_remove,
	.driver = {
		.name = "clk-mt6855-cam",
		.of_match_table = of_match_clk_mt6855_cam,
	},
};

static int __init clk_mt6855_peri_init(void)
{
	int ret;

	ret = platform_driver_register(&clk_mt6855_peri_drv);
	if (ret)
		return ret;

	ret = platform_driver_register(&clk_mt6855_apmixed_drv);
	if (ret)
		goto err_peri;

	ret = platform_driver_register(&clk_mt6855_topckgen_drv);
	if (ret)
		goto err_apmixed;

	ret = platform_driver_register(&clk_mt6855_afe_drv);
	if (ret)
		goto err_topck;

	ret = platform_driver_register(&clk_mt6855_cam_drv);
	if (ret)
		goto err_afe;

	ret = platform_driver_register(&clk_mt6855_dispsys_drv);
	if (ret)
		goto err_cam;

	ret = platform_driver_register(&clk_mt6855_infracfg_ao_drv);
	if (ret)
		goto err_disp;

	return 0;

err_disp:
	platform_driver_unregister(&clk_mt6855_dispsys_drv);
err_cam:
	platform_driver_unregister(&clk_mt6855_cam_drv);
err_afe:
	platform_driver_unregister(&clk_mt6855_afe_drv);
err_topck:
	platform_driver_unregister(&clk_mt6855_topckgen_drv);
err_apmixed:
	platform_driver_unregister(&clk_mt6855_apmixed_drv);
err_peri:
	platform_driver_unregister(&clk_mt6855_peri_drv);
	return ret;
}
arch_initcall(clk_mt6855_peri_init);

static void __exit clk_mt6855_peri_exit(void)
{
	platform_driver_unregister(&clk_mt6855_infracfg_ao_drv);
	platform_driver_unregister(&clk_mt6855_dispsys_drv);
	platform_driver_unregister(&clk_mt6855_cam_drv);
	platform_driver_unregister(&clk_mt6855_afe_drv);
	platform_driver_unregister(&clk_mt6855_topckgen_drv);
	platform_driver_unregister(&clk_mt6855_apmixed_drv);
	platform_driver_unregister(&clk_mt6855_peri_drv);
}
module_exit(clk_mt6855_peri_exit);

MODULE_DESCRIPTION("MediaTek MT6855 pericfg_ao clock gate driver");
MODULE_LICENSE("GPL");
