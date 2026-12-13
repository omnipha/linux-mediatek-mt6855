// SPDX-License-Identifier: GPL-2.0-only
/*
 * MediaTek stock DTB "mediatek,pwm-leds" backlight driver.
 *
 * MediaTek Android vendor_boot/dtbo device trees describe the display
 * backlight under a parent node with compatible = "mediatek,pwm-leds" and a
 * child node carrying pwms = <&disp_pwm0 0 period_ns>, label = "lcd-backlight",
 * and max-hw-brightness = <1023>.  Expose this as a standard Linux backlight
 * class device driven by pwm-mtk-disp.
 */

#include <linux/backlight.h>
#include <linux/err.h>
#include <linux/math64.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pwm.h>

struct mtk_pwm_bl {
	struct device *dev;
	struct pwm_device *pwm;
	u64 period_ns;
	u32 max_brightness;
	bool enabled;
};

static int mtk_pwm_bl_update_status(struct backlight_device *bl)
{
	struct mtk_pwm_bl *pb = bl_get_data(bl);
	int brightness = backlight_get_brightness(bl);
	struct pwm_state state;
	int ret;

	pwm_get_state(pb->pwm, &state);
	state.period = pb->period_ns;
	state.polarity = PWM_POLARITY_NORMAL;

	if (brightness <= 0) {
		if (!pb->enabled)
			return 0;
		state.duty_cycle = 0;
		state.enabled = false;
	} else {
		state.duty_cycle = mul_u64_u64_div_u64(pb->period_ns,
						       brightness,
						       pb->max_brightness);
		state.enabled = true;
	}

	ret = pwm_apply_might_sleep(pb->pwm, &state);
	if (!ret)
		pb->enabled = state.enabled;

	return ret;
}

static const struct backlight_ops mtk_pwm_bl_ops = {
	.update_status = mtk_pwm_bl_update_status,
};

static int mtk_pwm_bl_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct device_node *child;
	struct mtk_pwm_bl *pb;
	struct backlight_properties props = {};
	struct backlight_device *bl;
	struct pwm_state dt_state, hw_state;
	const char *label = "lcd-backlight";
	u32 max_bl = 1023;
	u32 init_bl;

	for_each_available_child_of_node(dev->of_node, child) {
		if (of_property_present(child, "pwms"))
			break;
	}
	if (!child)
		return -ENODEV;

	pb = devm_kzalloc(dev, sizeof(*pb), GFP_KERNEL);
	if (!pb) {
		of_node_put(child);
		return -ENOMEM;
	}
	pb->dev = dev;

	pb->pwm = devm_fwnode_pwm_get(dev, of_fwnode_handle(child), NULL);
	if (IS_ERR(pb->pwm)) {
		int err = PTR_ERR(pb->pwm);

		of_node_put(child);
		return dev_err_probe(dev, err, "failed to get PWM\n");
	}

	of_property_read_string(child, "label", &label);
	if (of_property_read_u32(child, "max-hw-brightness", &max_bl) || !max_bl) {
		if (of_property_read_u32(child, "max-brightness", &max_bl) || !max_bl)
			max_bl = 1023;
	}
	of_node_put(child);

	pwm_init_state(pb->pwm, &dt_state);
	pwm_get_state(pb->pwm, &hw_state);
	pb->period_ns = dt_state.period ? dt_state.period : 39385;
	pb->max_brightness = max_bl;
	pb->enabled = hw_state.enabled;

	if (hw_state.enabled && hw_state.period) {
		init_bl = mul_u64_u64_div_u64(hw_state.duty_cycle, max_bl,
					      hw_state.period);
		if (init_bl == 0)
			init_bl = max_bl * 3 / 4;
		if (init_bl > max_bl)
			init_bl = max_bl;
	} else {
		init_bl = max_bl * 3 / 4;
	}

	props.type = BACKLIGHT_RAW;
	props.scale = BACKLIGHT_SCALE_LINEAR;
	props.max_brightness = max_bl;
	props.brightness = init_bl;
	props.power = BACKLIGHT_POWER_ON;

	bl = devm_backlight_device_register(dev, label, dev, pb,
					    &mtk_pwm_bl_ops, &props);
	if (IS_ERR(bl))
		return dev_err_probe(dev, PTR_ERR(bl),
				     "failed to register backlight %s\n", label);

	backlight_update_status(bl);
	platform_set_drvdata(pdev, bl);
	dev_info(dev, "registered %s (max=%u, init=%u, period=%llu ns)\n",
		 label, max_bl, init_bl, pb->period_ns);

	return 0;
}

static const struct of_device_id mtk_pwm_bl_of_match[] = {
	{ .compatible = "mediatek,pwm-leds" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, mtk_pwm_bl_of_match);

static struct platform_driver mtk_pwm_bl_driver = {
	.driver = {
		.name = "mtk-pwm-leds-bl",
		.of_match_table = mtk_pwm_bl_of_match,
	},
	.probe = mtk_pwm_bl_probe,
};
module_platform_driver(mtk_pwm_bl_driver);

MODULE_DESCRIPTION("MediaTek pwm-leds disp-pwm backlight driver");
MODULE_LICENSE("GPL");
