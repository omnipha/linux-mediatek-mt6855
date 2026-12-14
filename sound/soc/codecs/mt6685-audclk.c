// SPDX-License-Identifier: GPL-2.0
/*
 * mt6685-audclk.c  --  MediaTek MT6685 PMIC audio DCXO clock gate driver
 *
 * Register address (0x079e, BIT(2)) and 400-420 us settle delay verified 1:1
 * against stock mt6685-audclk.ko on Cubot KingKong 11.
 */

#include <linux/bits.h>
#include <linux/delay.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>

#include "mt6685-audclk.h"

#define MT6685_DCXO_AUD_CON_REG		0x079e
#define MT6685_DCXO_AUD_EN_BIT		BIT(2)

struct mt6685_audclk {
	struct device *dev;
	struct regmap *regmap;
	struct mutex lock;
};

static struct mt6685_audclk *g_audclk;

void mt6685_set_dcxo(bool enable)
{
	struct mt6685_audclk *clk = READ_ONCE(g_audclk);

	if (!clk || !clk->regmap)
		return;

	mutex_lock(&clk->lock);
	regmap_update_bits(clk->regmap, MT6685_DCXO_AUD_CON_REG,
			   MT6685_DCXO_AUD_EN_BIT,
			   enable ? MT6685_DCXO_AUD_EN_BIT : 0);
	if (enable)
		usleep_range(400, 420);
	mutex_unlock(&clk->lock);
}
EXPORT_SYMBOL_GPL(mt6685_set_dcxo);

static int mt6685_audclk_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct mt6685_audclk *clk;

	clk = devm_kzalloc(dev, sizeof(*clk), GFP_KERNEL);
	if (!clk)
		return -ENOMEM;

	clk->regmap = dev_get_regmap(dev->parent, NULL);
	if (!clk->regmap)
		return dev_err_probe(dev, -ENODEV,
				     "failed to get parent MT6685 SPMI regmap\n");

	clk->dev = dev;
	mutex_init(&clk->lock);
	platform_set_drvdata(pdev, clk);
	WRITE_ONCE(g_audclk, clk);

	dev_info(dev, "MT6685 audio DCXO clock driver ready (reg 0x%04x)\n",
		 MT6685_DCXO_AUD_CON_REG);
	return 0;
}

static void mt6685_audclk_remove(struct platform_device *pdev)
{
	struct mt6685_audclk *clk = platform_get_drvdata(pdev);

	if (READ_ONCE(g_audclk) == clk)
		WRITE_ONCE(g_audclk, NULL);
}

static const struct of_device_id mt6685_audclk_of_match[] = {
	{ .compatible = "mediatek,mt6685_audclk" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, mt6685_audclk_of_match);

static struct platform_driver mt6685_audclk_driver = {
	.driver = {
		.name = "mt6685-audclk",
		.of_match_table = mt6685_audclk_of_match,
	},
	.probe = mt6685_audclk_probe,
	.remove = mt6685_audclk_remove,
};
module_platform_driver(mt6685_audclk_driver);

MODULE_DESCRIPTION("MediaTek MT6685 PMIC audio DCXO clock gate driver");
MODULE_LICENSE("GPL");
