// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2026 Omnipha
 * MediaTek MT6855 PERICFG_AO (0x11036000) clock gate driver.
 * Register offsets and bit shifts derived from stock MT6855 clk-mt6855-peri.
 */

#include <dt-bindings/clock/mediatek,mt6855-clk.h>
#include <linux/clk-provider.h>
#include <linux/platform_device.h>

#include "clk-gate.h"
#include "clk-mtk.h"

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
	FIXED_CLK(CLK_TOP_SPI_PARENT, "spi_parent_ck", "clk26m", 208000000),
};

static const struct mtk_fixed_factor topck_factors[] = {
	FACTOR(CLK_TOP_SPI_SEL, "spi_sel", "spi_parent_ck", 1, 1),
};

static int clk_mt6855_topckgen_probe(struct platform_device *pdev)
{
	struct device_node *node = pdev->dev.of_node;
	struct clk_hw_onecell_data *clk_data;
	int r;

	clk_data = mtk_alloc_clk_data(CLK_TOP_NR_CLK);
	if (!clk_data)
		return -ENOMEM;

	r = mtk_clk_register_fixed_clks(topck_ufs_clks,
					ARRAY_SIZE(topck_ufs_clks), clk_data);
	if (r)
		goto err_free;

	r = mtk_clk_register_factors(topck_factors,
				     ARRAY_SIZE(topck_factors), clk_data);
	if (r)
		goto err_unreg_fixed;

	r = of_clk_add_hw_provider(node, of_clk_hw_onecell_get, clk_data);
	if (r)
		goto err_unreg_factors;

	platform_set_drvdata(pdev, clk_data);
	return 0;

err_unreg_factors:
	mtk_clk_unregister_factors(topck_factors,
				   ARRAY_SIZE(topck_factors), clk_data);
err_unreg_fixed:
	mtk_clk_unregister_fixed_clks(topck_ufs_clks,
				      ARRAY_SIZE(topck_ufs_clks), clk_data);
err_free:
	mtk_free_clk_data(clk_data);
	return r;
}

static void clk_mt6855_topckgen_remove(struct platform_device *pdev)
{
	struct clk_hw_onecell_data *clk_data = platform_get_drvdata(pdev);

	of_clk_del_provider(pdev->dev.of_node);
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
 * Stock vendor_boot_a DTBs point lvts@10315000 at <&infracfg_ao 0>
 * (CLK_IFRAO_THERM).  LK leaves the LVTS thermal gate enabled and
 * clk_ignore_unused preserves it; expose index 0 as a fixed 26 MHz
 * stub without claiming or writing 0x10001000 MMIO so syscon users
 * and live gates remain untouched.
 */
#define MT6855_INFRACFG_AO_STUB_NR_CLK	1
#define MT6855_INFRACFG_AO_THERM_HZ	26000000UL

static int clk_mt6855_infracfg_ao_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct clk_hw_onecell_data *clk_data;
	struct clk_hw *hw;
	int r;

	clk_data = mtk_alloc_clk_data(MT6855_INFRACFG_AO_STUB_NR_CLK);
	if (!clk_data)
		return -ENOMEM;

	hw = devm_clk_hw_register_fixed_rate(dev, "ifrao_therm", NULL, 0,
					     MT6855_INFRACFG_AO_THERM_HZ);
	if (IS_ERR(hw)) {
		r = PTR_ERR(hw);
		mtk_free_clk_data(clk_data);
		return r;
	}
	clk_data->hws[0] = hw;

	r = of_clk_add_hw_provider(dev->of_node, of_clk_hw_onecell_get,
				   clk_data);
	if (r) {
		mtk_free_clk_data(clk_data);
		return r;
	}

	platform_set_drvdata(pdev, clk_data);
	dev_info(dev, "registered infracfg_ao stub clock 0 (ifrao_therm 26 MHz)\n");
	return 0;
}

static void clk_mt6855_infracfg_ao_remove(struct platform_device *pdev)
{
	struct clk_hw_onecell_data *clk_data = platform_get_drvdata(pdev);

	of_clk_del_provider(pdev->dev.of_node);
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

static int __init clk_mt6855_peri_init(void)
{
	int ret;

	ret = platform_driver_register(&clk_mt6855_peri_drv);
	if (ret)
		return ret;

	ret = platform_driver_register(&clk_mt6855_topckgen_drv);
	if (ret) {
		platform_driver_unregister(&clk_mt6855_peri_drv);
		return ret;
	}

	ret = platform_driver_register(&clk_mt6855_dispsys_drv);
	if (ret) {
		platform_driver_unregister(&clk_mt6855_topckgen_drv);
		platform_driver_unregister(&clk_mt6855_peri_drv);
		return ret;
	}

	ret = platform_driver_register(&clk_mt6855_infracfg_ao_drv);
	if (ret) {
		platform_driver_unregister(&clk_mt6855_dispsys_drv);
		platform_driver_unregister(&clk_mt6855_topckgen_drv);
		platform_driver_unregister(&clk_mt6855_peri_drv);
	}

	return ret;
}
arch_initcall(clk_mt6855_peri_init);

static void __exit clk_mt6855_peri_exit(void)
{
	platform_driver_unregister(&clk_mt6855_infracfg_ao_drv);
	platform_driver_unregister(&clk_mt6855_dispsys_drv);
	platform_driver_unregister(&clk_mt6855_topckgen_drv);
	platform_driver_unregister(&clk_mt6855_peri_drv);
}
module_exit(clk_mt6855_peri_exit);

MODULE_DESCRIPTION("MediaTek MT6855 pericfg_ao clock gate driver");
MODULE_LICENSE("GPL");
