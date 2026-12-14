// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2026 Omnipha
 *
 * MediaTek MT6685 SPMI PMIC Real Time Clock (RTC) driver.
 *
 * Register layout and read/write sequence match MediaTek's MT6685 RTC block
 * (base 0x0580 on SPMI USID 9, TOP_DIG_WPK 0x03a8/0x03a9, SCK_TOP_CKPDN_CON0
 * 0x0515/0x0516, hardware year epoch 1968).
 */

#include <linux/bits.h>
#include <linux/delay.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <linux/rtc.h>

#define MT6685_RTC_DEFAULT_BASE		0x0580

#define RTC_BBPU			0x08
#define RTC_TC_SEC			0x12
#define RTC_TC_MIN			0x14
#define RTC_TC_HOU			0x16
#define RTC_TC_DOM			0x18
#define RTC_TC_DOW			0x1a
#define RTC_TC_MTH			0x1c
#define RTC_TC_YEA			0x1e
#define RTC_WRTGR			0x42

#define TOP_DIG_WPK			0x03a8
#define TOP_DIG_WPK_H			0x03a9
#define SCK_TOP_CKPDN_CON0_L_SET	0x0515
#define SCK_TOP_CKPDN_CON0_L_CLR	0x0516
#define RG_RTC_MCLK_PDN_MASK		BIT(4)

#define RTC_BBPU_KEY			0x4300
#define RTC_BBPU_RELOAD			BIT(5)
#define RTC_BBPU_PWREN			BIT(0)

#define RTC_TC_SEC_MASK			0x3f
#define RTC_TC_MIN_MASK			0x3f
#define RTC_TC_HOU_MASK			0x1f
#define RTC_TC_DOM_MASK			0x1f
#define RTC_TC_MTH_MASK			0x0f
#define RTC_TC_YEA_MASK			0x7f

/* Hardware year 0 corresponds to 1968 (tm_year = 68). */
#define MT6685_RTC_MIN_YEAR_OFFSET	68

struct mt6685_rtc {
	struct device *dev;
	struct regmap *regmap;
	struct rtc_device *rtc_dev;
	struct mutex lock;
	u32 base;
};

static int mt6685_rtc_rd16(struct mt6685_rtc *rtc, u32 offset, u16 *val)
{
	unsigned int lo = 0, hi = 0;
	int ret;

	ret = regmap_read(rtc->regmap, rtc->base + offset, &lo);
	if (ret)
		return ret;

	ret = regmap_read(rtc->regmap, rtc->base + offset + 1, &hi);
	if (ret)
		return ret;

	*val = (u16)((lo & 0xff) | ((hi & 0xff) << 8));
	return 0;
}

static int mt6685_rtc_wr16(struct mt6685_rtc *rtc, u32 offset, u16 val)
{
	int ret;

	ret = regmap_write(rtc->regmap, rtc->base + offset, val & 0xff);
	if (ret)
		return ret;

	return regmap_write(rtc->regmap, rtc->base + offset + 1, (val >> 8) & 0xff);
}

static int mt6685_rtc_mclk_ctrl(struct mt6685_rtc *rtc, bool enable)
{
	int ret;

	ret = regmap_write(rtc->regmap, TOP_DIG_WPK, 0x15);
	if (ret)
		return ret;
	ret = regmap_write(rtc->regmap, TOP_DIG_WPK_H, 0x63);
	if (ret)
		return ret;
	ret = regmap_write(rtc->regmap,
			   enable ? SCK_TOP_CKPDN_CON0_L_CLR :
				    SCK_TOP_CKPDN_CON0_L_SET,
			   RG_RTC_MCLK_PDN_MASK);
	if (ret)
		return ret;

	usleep_range(1000, 1500);
	return 0;
}

static int mt6685_rtc_trigger(struct mt6685_rtc *rtc)
{
	return regmap_write(rtc->regmap, rtc->base + RTC_WRTGR, 1);
}

static int mt6685_rtc_read_time(struct device *dev, struct rtc_time *tm)
{
	struct mt6685_rtc *rtc = dev_get_drvdata(dev);
	u16 data[7], bbpu = 0;
	int ret, i;

	mutex_lock(&rtc->lock);

	ret = mt6685_rtc_mclk_ctrl(rtc, true);
	if (ret)
		goto out_unlock;

	ret = mt6685_rtc_rd16(rtc, RTC_BBPU, &bbpu);
	if (ret)
		goto out_mclk_off;

	if (!(bbpu & RTC_BBPU_PWREN)) {
		ret = mt6685_rtc_wr16(rtc, RTC_BBPU,
				      RTC_BBPU_KEY | RTC_BBPU_PWREN);
		if (ret)
			goto out_mclk_off;
		ret = mt6685_rtc_trigger(rtc);
		if (ret)
			goto out_mclk_off;
	}

	ret = mt6685_rtc_wr16(rtc, RTC_BBPU,
			      bbpu | RTC_BBPU_KEY | RTC_BBPU_RELOAD);
	if (ret)
		goto out_mclk_off;
	ret = mt6685_rtc_trigger(rtc);
	if (ret)
		goto out_mclk_off;

	mt6685_rtc_mclk_ctrl(rtc, false);

	for (i = 0; i < ARRAY_SIZE(data); i++) {
		ret = mt6685_rtc_rd16(rtc, RTC_TC_SEC + i * 2, &data[i]);
		if (ret)
			goto out_unlock;
	}

	memset(tm, 0, sizeof(*tm));
	tm->tm_sec = data[0] & RTC_TC_SEC_MASK;
	tm->tm_min = data[1] & RTC_TC_MIN_MASK;
	tm->tm_hour = data[2] & RTC_TC_HOU_MASK;
	tm->tm_mday = data[3] & RTC_TC_DOM_MASK;
	tm->tm_mon = (data[5] & RTC_TC_MTH_MASK) - 1;
	tm->tm_year = (data[6] & RTC_TC_YEA_MASK) + MT6685_RTC_MIN_YEAR_OFFSET;

	mutex_unlock(&rtc->lock);
	return rtc_valid_tm(tm);

out_mclk_off:
	mt6685_rtc_mclk_ctrl(rtc, false);
out_unlock:
	mutex_unlock(&rtc->lock);
	return ret;
}

static int mt6685_rtc_set_time(struct device *dev, struct rtc_time *tm)
{
	struct mt6685_rtc *rtc = dev_get_drvdata(dev);
	u16 data[7], bbpu = 0;
	int ret, i;

	if (tm->tm_year < MT6685_RTC_MIN_YEAR_OFFSET ||
	    tm->tm_year > MT6685_RTC_MIN_YEAR_OFFSET + RTC_TC_YEA_MASK)
		return -EINVAL;

	data[0] = tm->tm_sec;
	data[1] = tm->tm_min;
	data[2] = tm->tm_hour;
	data[3] = tm->tm_mday;
	data[4] = tm->tm_wday & 0x7;
	data[5] = tm->tm_mon + 1;
	data[6] = tm->tm_year - MT6685_RTC_MIN_YEAR_OFFSET;

	mutex_lock(&rtc->lock);

	ret = mt6685_rtc_mclk_ctrl(rtc, true);
	if (ret)
		goto out_unlock;

	ret = mt6685_rtc_rd16(rtc, RTC_BBPU, &bbpu);
	if (ret)
		goto out_mclk_off;

	if (!(bbpu & RTC_BBPU_PWREN)) {
		ret = mt6685_rtc_wr16(rtc, RTC_BBPU,
				      RTC_BBPU_KEY | RTC_BBPU_PWREN);
		if (ret)
			goto out_mclk_off;
		ret = mt6685_rtc_trigger(rtc);
		if (ret)
			goto out_mclk_off;
	}

	for (i = 0; i < ARRAY_SIZE(data); i++) {
		ret = mt6685_rtc_wr16(rtc, RTC_TC_SEC + i * 2, data[i]);
		if (ret)
			goto out_mclk_off;
	}

	ret = mt6685_rtc_trigger(rtc);

out_mclk_off:
	mt6685_rtc_mclk_ctrl(rtc, false);
out_unlock:
	mutex_unlock(&rtc->lock);
	return ret;
}

static const struct rtc_class_ops mt6685_rtc_ops = {
	.read_time = mt6685_rtc_read_time,
	.set_time = mt6685_rtc_set_time,
};

static int mt6685_rtc_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct mt6685_rtc *rtc;
	struct rtc_time tm = {};
	int ret;

	rtc = devm_kzalloc(dev, sizeof(*rtc), GFP_KERNEL);
	if (!rtc)
		return -ENOMEM;

	rtc->dev = dev;
	mutex_init(&rtc->lock);
	rtc->regmap = dev_get_regmap(dev->parent, NULL);
	if (!rtc->regmap)
		return dev_err_probe(dev, -ENODEV,
				     "parent SPMI regmap not available\n");

	if (of_property_read_u32(dev->of_node, "reg", &rtc->base))
		rtc->base = MT6685_RTC_DEFAULT_BASE;

	platform_set_drvdata(pdev, rtc);

	rtc->rtc_dev = devm_rtc_allocate_device(dev);
	if (IS_ERR(rtc->rtc_dev))
		return PTR_ERR(rtc->rtc_dev);

	rtc->rtc_dev->ops = &mt6685_rtc_ops;
	rtc->rtc_dev->range_min = RTC_TIMESTAMP_BEGIN_2000;
	rtc->rtc_dev->range_max = RTC_TIMESTAMP_END_2099;

	ret = mt6685_rtc_read_time(dev, &tm);
	if (!ret)
		dev_info(dev, "MT6685 RTC time %ptR\n", &tm);
	else
		dev_warn(dev, "MT6685 RTC initial read returned %d\n", ret);

	return devm_rtc_register_device(rtc->rtc_dev);
}

static const struct of_device_id mt6685_rtc_of_match[] = {
	{ .compatible = "mediatek,mt6685-rtc" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, mt6685_rtc_of_match);

static struct platform_driver mt6685_rtc_driver = {
	.probe = mt6685_rtc_probe,
	.driver = {
		.name = "mt6685-rtc",
		.of_match_table = mt6685_rtc_of_match,
	},
};
module_platform_driver(mt6685_rtc_driver);

MODULE_DESCRIPTION("MediaTek MT6685 SPMI PMIC RTC driver");
MODULE_LICENSE("GPL");
