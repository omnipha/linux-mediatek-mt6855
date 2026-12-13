// SPDX-License-Identifier: GPL-2.0
/*
 * MediaTek MT6855 (Dimensity 7025) MIPI DSI TX D-PHY
 *
 * Register layout and PLL sequence from MediaTek MT6855 vendor mtk_mipi_tx.c
 * and verified against mt6855-beryl-mainline reference patch 0022.
 */

#include <linux/bitops.h>
#include <linux/bits.h>
#include <linux/clk-provider.h>
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/math64.h>
#include <linux/module.h>
#include <linux/phy/phy.h>
#include <linux/preempt.h>
#include <linux/platform_device.h>
#include <linux/wordpart.h>

#include "phy-mtk-io.h"
#include "phy-mtk-mipi-dsi.h"

#define MIPITX_LANE_CON			0x000c
#define RG_DSI_BG_CORE_EN		BIT(7)
#define RG_DSI_PAD_TIEL_SEL		BIT(8)

#define MIPITX_PRESERVED		0x0014

#define MIPITX_PLL_PWR			0x0028
#define AD_DSI_PLL_SDM_PWR_ON		BIT(0)
#define AD_DSI_PLL_SDM_ISO_EN		BIT(1)

#define MIPITX_PLL_CON0			0x002c
#define MIPITX_PLL_CON1			0x0030
#define RG_DSI_PLL_EN			BIT(4)
#define RG_DSI_PLL_POSDIV		GENMASK(10, 8)

#define MIPITX_PLL_CON4			0x003c

#define MIPITX_D2_SW_CTL_EN		0x0144
#define MIPITX_D0_SW_CTL_EN		0x0244
#define MIPITX_CK_CKMODE_EN		0x0328
#define DSI_CK_CKMODE_EN		BIT(0)
#define MIPITX_CK_SW_CTL_EN		0x0344
#define MIPITX_D1_SW_CTL_EN		0x0444
#define MIPITX_D3_SW_CTL_EN		0x0544
#define DSI_SW_CTL_EN			BIT(0)

#define MIPITX_SW_CTRL_CON4		0x0060
#define DSI_SW_ANA_CK_EN		BIT(0)

#define DSI_PHY_XTAL_CLK_HZ		26000000
#define DSI_PHY_PLL_MIN_RATE_HZ		125000000UL
#define DSI_PHY_PLL_MAX_RATE_HZ		2500000000UL

#define MT6855_PLL_CON4_MAGIC		0x00ff12e0
#define MT6855_LANE_CON_BG_TIEL		0x3fff0180
#define MT6855_LANE_CON_BG		0x3fff0080
#define MT6855_LANE_CON_OFF_TIEL	0x3fff0180
#define MT6855_LANE_CON_OFF		0x3fff0100

static void mt6855_mipi_tx_delay(unsigned int us)
{
	if (in_atomic())
		udelay(us);
	else
		usleep_range(us, us + 10);
}

static int mtk_mipi_tx_pll_enable(struct clk_hw *hw)
{
	struct mtk_mipi_tx *mipi_tx = mtk_mipi_tx_from_clk_hw(hw);
	void __iomem *base = mipi_tx->regs;
	u64 pcw_calc;
	unsigned int txdiv, txdiv0;

	dev_dbg(mipi_tx->dev, "enable: %u bps\n", mipi_tx->data_rate);

	if (mipi_tx->data_rate >= 2000000000ULL) {
		txdiv = 1;
		txdiv0 = 0;
	} else if (mipi_tx->data_rate >= 1000000000ULL) {
		txdiv = 2;
		txdiv0 = 1;
	} else if (mipi_tx->data_rate >= 500000000ULL) {
		txdiv = 4;
		txdiv0 = 2;
	} else if (mipi_tx->data_rate > 250000000ULL) {
		txdiv = 8;
		txdiv0 = 3;
	} else if (mipi_tx->data_rate >= 125000000ULL) {
		txdiv = 16;
		txdiv0 = 4;
	} else {
		return -EINVAL;
	}

	pcw_calc = ((u64)mipi_tx->data_rate * txdiv) << 24;
	pcw_calc = div_u64(pcw_calc, DSI_PHY_XTAL_CLK_HZ);

	mtk_phy_set_bits(base + MIPITX_CK_CKMODE_EN, DSI_CK_CKMODE_EN);

	writel(0x0, base + MIPITX_PRESERVED);
	writel(MT6855_PLL_CON4_MAGIC, base + MIPITX_PLL_CON4);

	writel(MT6855_LANE_CON_BG_TIEL, base + MIPITX_LANE_CON);
	mt6855_mipi_tx_delay(500);
	writel(MT6855_LANE_CON_BG, base + MIPITX_LANE_CON);

	mtk_phy_set_bits(base + MIPITX_PLL_PWR, AD_DSI_PLL_SDM_PWR_ON);
	mt6855_mipi_tx_delay(50);
	mtk_phy_clear_bits(base + MIPITX_PLL_PWR, AD_DSI_PLL_SDM_ISO_EN);

	writel(lower_32_bits(pcw_calc), base + MIPITX_PLL_CON0);
	mtk_phy_update_field(base + MIPITX_PLL_CON1, RG_DSI_PLL_POSDIV, txdiv0);
	mtk_phy_set_bits(base + MIPITX_PLL_CON1, RG_DSI_PLL_EN);
	mt6855_mipi_tx_delay(50);

	mtk_phy_set_bits(base + MIPITX_SW_CTRL_CON4, DSI_SW_ANA_CK_EN);

	return 0;
}

static void mtk_mipi_tx_pll_disable(struct clk_hw *hw)
{
	struct mtk_mipi_tx *mipi_tx = mtk_mipi_tx_from_clk_hw(hw);
	void __iomem *base = mipi_tx->regs;

	mtk_phy_clear_bits(base + MIPITX_PLL_CON1, RG_DSI_PLL_EN);
	mtk_phy_clear_bits(base + MIPITX_SW_CTRL_CON4, DSI_SW_ANA_CK_EN);

	mtk_phy_set_bits(base + MIPITX_PLL_PWR, AD_DSI_PLL_SDM_ISO_EN);
	mtk_phy_clear_bits(base + MIPITX_PLL_PWR, AD_DSI_PLL_SDM_PWR_ON);

	writel(MT6855_LANE_CON_OFF_TIEL, base + MIPITX_LANE_CON);
	writel(MT6855_LANE_CON_OFF, base + MIPITX_LANE_CON);
}

static int mtk_mipi_tx_pll_determine_rate(struct clk_hw *hw,
					  struct clk_rate_request *req)
{
	req->rate = clamp_val(req->rate,
			      DSI_PHY_PLL_MIN_RATE_HZ, DSI_PHY_PLL_MAX_RATE_HZ);

	return 0;
}

static const struct clk_ops mtk_mipi_tx_pll_ops = {
	.enable = mtk_mipi_tx_pll_enable,
	.disable = mtk_mipi_tx_pll_disable,
	.determine_rate = mtk_mipi_tx_pll_determine_rate,
	.set_rate = mtk_mipi_tx_pll_set_rate,
	.recalc_rate = mtk_mipi_tx_pll_recalc_rate,
};

static void mtk_mipi_tx_power_on_signal(struct phy *phy)
{
	struct mtk_mipi_tx *mipi_tx = phy_get_drvdata(phy);
	void __iomem *base = mipi_tx->regs;

	mtk_phy_clear_bits(base + MIPITX_D0_SW_CTL_EN, DSI_SW_CTL_EN);
	mtk_phy_clear_bits(base + MIPITX_D1_SW_CTL_EN, DSI_SW_CTL_EN);
	mtk_phy_clear_bits(base + MIPITX_D2_SW_CTL_EN, DSI_SW_CTL_EN);
	mtk_phy_clear_bits(base + MIPITX_D3_SW_CTL_EN, DSI_SW_CTL_EN);
	mtk_phy_clear_bits(base + MIPITX_CK_SW_CTL_EN, DSI_SW_CTL_EN);
}

static void mtk_mipi_tx_power_off_signal(struct phy *phy)
{
	struct mtk_mipi_tx *mipi_tx = phy_get_drvdata(phy);
	void __iomem *base = mipi_tx->regs;

	mtk_phy_set_bits(base + MIPITX_D0_SW_CTL_EN, DSI_SW_CTL_EN);
	mtk_phy_set_bits(base + MIPITX_D1_SW_CTL_EN, DSI_SW_CTL_EN);
	mtk_phy_set_bits(base + MIPITX_D2_SW_CTL_EN, DSI_SW_CTL_EN);
	mtk_phy_set_bits(base + MIPITX_D3_SW_CTL_EN, DSI_SW_CTL_EN);
	mtk_phy_set_bits(base + MIPITX_CK_SW_CTL_EN, DSI_SW_CTL_EN);
}

const struct mtk_mipitx_data mt6855_mipitx_data = {
	.mipi_tx_clk_ops = &mtk_mipi_tx_pll_ops,
	.mipi_tx_enable_signal = mtk_mipi_tx_power_on_signal,
	.mipi_tx_disable_signal = mtk_mipi_tx_power_off_signal,
};
