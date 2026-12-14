// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2026 Omnipha
 *
 * MediaTek MT6363 SPMI PMIC power/home key driver.
 *
 * Reads the active-low debounced key bits in MT6363 TOPSTATUS (0x001e) via
 * the parent SPMI MFD regmap (PWRKEY_DEB bit 1, HOMEKEY_DEB bit 3) using the
 * standard input polling framework. Keycodes are configured per-board via
 * DT child nodes ("power" and "home" with linux,keycodes).
 */

#include <linux/bits.h>
#include <linux/input.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>

#define MT6363_TOPSTATUS		0x001e
#define MT6363_TOPSTATUS_PWRKEY_BIT	1
#define MT6363_TOPSTATUS_HOMEKEY_BIT	3

#define MT6363_KEYS_POLL_MS		25
#define MT6363_KEYS_DEBOUNCE_SAMPLES	2

struct mt6363_key_slot {
	const char *name;
	u32 code;
	u8 bit;
	bool enabled;
	bool pressed;
	unsigned int count;
};

struct mt6363_keys {
	struct device *dev;
	struct regmap *regmap;
	struct input_dev *input;
	struct mt6363_key_slot keys[2];
};

static void mt6363_key_update(struct mt6363_keys *priv,
			      struct mt6363_key_slot *slot, bool pressed)
{
	if (!slot->enabled)
		return;

	if (pressed == slot->pressed) {
		slot->count = 0;
		return;
	}

	if (++slot->count < MT6363_KEYS_DEBOUNCE_SAMPLES)
		return;

	slot->count = 0;
	slot->pressed = pressed;
	input_report_key(priv->input, slot->code, pressed);
	input_sync(priv->input);
}

static void mt6363_keys_poll(struct input_dev *input)
{
	struct mt6363_keys *priv = input_get_drvdata(input);
	unsigned int status = 0;
	int ret, i;

	ret = regmap_read(priv->regmap, MT6363_TOPSTATUS, &status);
	if (ret) {
		dev_warn_ratelimited(priv->dev,
				     "failed to read TOPSTATUS: %d\n", ret);
		return;
	}

	for (i = 0; i < ARRAY_SIZE(priv->keys); i++) {
		struct mt6363_key_slot *slot = &priv->keys[i];

		if (!slot->enabled)
			continue;
		/* Active-low status bits: 0 means key is pressed. */
		mt6363_key_update(priv, slot, !(status & BIT(slot->bit)));
	}
}

static void mt6363_keys_parse_slot(struct device *dev, struct device_node *np,
				   const char *child_name, u8 bit,
				   u32 default_code,
				   struct mt6363_key_slot *slot)
{
	struct device_node *child __free(device_node) =
		of_get_child_by_name(np, child_name);
	u32 code = default_code;

	if (!child)
		return;

	of_property_read_u32(child, "linux,keycodes", &code);
	slot->name = child_name;
	slot->bit = bit;
	slot->code = code;
	slot->enabled = true;
}

static int mt6363_keys_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct mt6363_keys *priv;
	unsigned int status = 0;
	int ret, i;

	priv = devm_kzalloc(dev, sizeof(*priv), GFP_KERNEL);
	if (!priv)
		return -ENOMEM;

	priv->dev = dev;
	priv->regmap = dev_get_regmap(dev->parent, NULL);
	if (!priv->regmap)
		return dev_err_probe(dev, -ENODEV,
				     "parent SPMI regmap not available\n");

	mt6363_keys_parse_slot(dev, dev->of_node, "power",
			       MT6363_TOPSTATUS_PWRKEY_BIT, KEY_POWER,
			       &priv->keys[0]);
	mt6363_keys_parse_slot(dev, dev->of_node, "home",
			       MT6363_TOPSTATUS_HOMEKEY_BIT, KEY_VOLUMEDOWN,
			       &priv->keys[1]);

	if (!priv->keys[0].enabled && !priv->keys[1].enabled) {
		priv->keys[0].name = "power";
		priv->keys[0].bit = MT6363_TOPSTATUS_PWRKEY_BIT;
		priv->keys[0].code = KEY_POWER;
		priv->keys[0].enabled = true;
	}

	ret = regmap_read(priv->regmap, MT6363_TOPSTATUS, &status);
	if (ret)
		return dev_err_probe(dev, ret,
				     "failed to read MT6363 TOPSTATUS\n");

	priv->input = devm_input_allocate_device(dev);
	if (!priv->input)
		return -ENOMEM;

	priv->input->name = "mt6363-keys";
	priv->input->phys = "mt6363-keys/input0";
	priv->input->id.bustype = BUS_HOST;
	input_set_drvdata(priv->input, priv);

	for (i = 0; i < ARRAY_SIZE(priv->keys); i++) {
		if (!priv->keys[i].enabled)
			continue;
		input_set_capability(priv->input, EV_KEY, priv->keys[i].code);
	}

	ret = input_setup_polling(priv->input, mt6363_keys_poll);
	if (ret)
		return dev_err_probe(dev, ret, "failed to setup polling\n");

	input_set_poll_interval(priv->input, MT6363_KEYS_POLL_MS);
	input_set_min_poll_interval(priv->input, 10);
	input_set_max_poll_interval(priv->input, 500);

	ret = input_register_device(priv->input);
	if (ret)
		return dev_err_probe(dev, ret,
				     "failed to register input device\n");

	dev_info(dev, "MT6363 keys ready (TOPSTATUS=0x%02x, power=%u home=%u)\n",
		 status,
		 priv->keys[0].enabled ? priv->keys[0].code : 0,
		 priv->keys[1].enabled ? priv->keys[1].code : 0);

	return 0;
}

static const struct of_device_id mt6363_keys_of_match[] = {
	{ .compatible = "mediatek,mt6363-keys" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, mt6363_keys_of_match);

static struct platform_driver mt6363_keys_driver = {
	.probe = mt6363_keys_probe,
	.driver = {
		.name = "mt6363-keys",
		.of_match_table = mt6363_keys_of_match,
	},
};
module_platform_driver(mt6363_keys_driver);

MODULE_DESCRIPTION("MediaTek MT6363 SPMI PMIC power/home key driver");
MODULE_LICENSE("GPL");
