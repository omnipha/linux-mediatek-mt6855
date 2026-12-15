// SPDX-License-Identifier: GPL-2.0
/*
 * MediaTek KPD keypad controller driver
 *
 * Driver for the MediaTek AP keypad block ("mediatek,kp") found on MT6855
 * and similar SoCs. Unlike mt6779-keypad.c, this driver consumes the
 * flat hardware-code-to-Linux-keycode table ("mediatek,hw-init-map") and
 * power/reset key mapping properties ("mediatek,hw-pwrkey"/"sw-pwrkey",
 * "mediatek,hw-rstkey"/"sw-rstkey") passed in device tree.
 *
 * Register map (16-bit registers at 4-byte stride):
 *   0x0000  KP_STA       Status register (read-only debug; never written)
 *   0x0004  KP_MEM1..5   Key state bitmaps (bit == 0 means pressed)
 *   0x0018  KP_DEBOUNCE  14-bit raw debounce counter (32.768 kHz ticks)
 *   0x0020  KP_SEL       Matrix selection / double-key mode
 *   0x0024  KP_EN        Block enable (bit 0)
 */

#include <linux/bits.h>
#include <linux/clk.h>
#include <linux/device.h>
#include <linux/input.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm_wakeup.h>
#include <linux/property.h>
#include <linux/string.h>

#define MTK_KPD_NAME		"mtk-kpd"

#define KP_STA			0x0000
#define KP_MEM1			0x0004
#define KP_MEM2			0x0008
#define KP_MEM3			0x000c
#define KP_MEM4			0x0010
#define KP_MEM5			0x0014
#define KP_DEBOUNCE		0x0018
#define KP_SEL			0x0020
#define KP_EN			0x0024

#define KP_EN_KPD_EN		BIT(0)
#define KPD_DEBOUNCE_MASK	GENMASK(13, 0)
#define KPD_DEFAULT_DEBOUNCE	1024

#define KPD_NUM_MEMS		5
#define KPD_MEM5_BITS		8
#define KPD_NUM_KEYS		(4 * 16 + KPD_MEM5_BITS) /* 72 */

struct mtk_kpd {
	struct input_dev *input_dev;
	struct clk *clk;
	void __iomem *base;
	int irq;
	bool wakeup;
	u32 debounce;
	u32 pwr_hw;
	u32 rst_hw;
	u16 keymap[KPD_NUM_KEYS];
	u16 state[KPD_NUM_MEMS];
};

static void mtk_kpd_read_state(struct mtk_kpd *kpd, u16 state[KPD_NUM_MEMS])
{
	state[0] = readw(kpd->base + KP_MEM1);
	state[1] = readw(kpd->base + KP_MEM2);
	state[2] = readw(kpd->base + KP_MEM3);
	state[3] = readw(kpd->base + KP_MEM4);
	state[4] = readw(kpd->base + KP_MEM5);
}

static int mtk_kpd_parse_keymap(struct mtk_kpd *kpd, struct device *dev)
{
	struct device_node *np = dev->of_node;
	u32 init_map[KPD_NUM_KEYS];
	u32 hw, sw;
	int n, i;

	kpd->pwr_hw = KPD_NUM_KEYS;
	kpd->rst_hw = KPD_NUM_KEYS;

	n = of_property_count_u32_elems(np, "mediatek,hw-init-map");
	if (n > 0) {
		if (n > KPD_NUM_KEYS)
			n = KPD_NUM_KEYS;
		if (of_property_read_u32_array(np, "mediatek,hw-init-map",
					       init_map, n)) {
			dev_err(dev, "failed to read mediatek,hw-init-map\n");
			return -EINVAL;
		}

		for (i = 0; i < n; i++) {
			if (init_map[i] && init_map[i] < KEY_MAX)
				kpd->keymap[i] = init_map[i];
		}
	}

	if (!of_property_read_u32(np, "mediatek,hw-pwrkey", &hw) &&
	    !of_property_read_u32(np, "mediatek,sw-pwrkey", &sw)) {
		if (hw < KPD_NUM_KEYS && sw && sw < KEY_MAX) {
			kpd->keymap[hw] = sw;
			kpd->pwr_hw = hw;
		}
	}

	if (!of_property_read_u32(np, "mediatek,hw-rstkey", &hw) &&
	    !of_property_read_u32(np, "mediatek,sw-rstkey", &sw)) {
		if (hw < KPD_NUM_KEYS && sw && sw < KEY_MAX) {
			kpd->keymap[hw] = sw;
			kpd->rst_hw = hw;
		}
	}

	return 0;
}

static irqreturn_t mtk_kpd_irq_thread(int irq, void *data)
{
	struct mtk_kpd *kpd = data;
	u16 state[KPD_NUM_MEMS];
	int i, j;

	mtk_kpd_read_state(kpd, state);

	for (i = 0; i < KPD_NUM_MEMS; i++) {
		u16 change = state[i] ^ kpd->state[i];

		if (!change)
			continue;

		for (j = 0; j < 16; j++) {
			unsigned int hw = i * 16 + j;
			bool pressed;

			if (!(change & BIT(j)) || hw >= KPD_NUM_KEYS)
				continue;
			if (!kpd->keymap[hw])
				continue;

			pressed = !(state[i] & BIT(j));
			dev_info(&kpd->input_dev->dev,
				 "hw %u -> linux %u %s\n", hw, kpd->keymap[hw],
				 pressed ? "pressed" : "released");
			input_report_key(kpd->input_dev, kpd->keymap[hw],
					 pressed);
		}
	}

	memcpy(kpd->state, state, sizeof(state));
	input_sync(kpd->input_dev);

	/* Read KP_STA for debug only; never write it. */
	dev_dbg(&kpd->input_dev->dev, "KP_STA=0x%04x\n",
		readw(kpd->base + KP_STA));

	return IRQ_HANDLED;
}

static int mtk_kpd_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct mtk_kpd *kpd;
	u16 val;
	int error, i;

	kpd = devm_kzalloc(dev, sizeof(*kpd), GFP_KERNEL);
	if (!kpd)
		return -ENOMEM;

	kpd->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(kpd->base))
		return PTR_ERR(kpd->base);

	kpd->clk = devm_clk_get_enabled(dev, "kpd");
	if (IS_ERR(kpd->clk))
		return dev_err_probe(dev, PTR_ERR(kpd->clk),
				     "failed to get/enable kpd clock\n");

	kpd->irq = platform_get_irq(pdev, 0);
	if (kpd->irq < 0)
		return kpd->irq;

	error = mtk_kpd_parse_keymap(kpd, dev);
	if (error)
		return error;

	kpd->input_dev = devm_input_allocate_device(dev);
	if (!kpd->input_dev)
		return -ENOMEM;

	kpd->input_dev->name = MTK_KPD_NAME;
	kpd->input_dev->phys = MTK_KPD_NAME "/input0";
	kpd->input_dev->id.bustype = BUS_HOST;
	kpd->input_dev->dev.parent = dev;

	__set_bit(EV_KEY, kpd->input_dev->evbit);
	for (i = 0; i < KPD_NUM_KEYS; i++) {
		if (kpd->keymap[i])
			__set_bit(kpd->keymap[i], kpd->input_dev->keybit);
	}

	error = input_register_device(kpd->input_dev);
	if (error)
		return dev_err_probe(dev, error, "failed to register input\n");

	/*
	 * Write the 14-bit debounce counter value raw (32.768 kHz ticks;
	 * 1024 ticks ~= 31.25 ms). Do not multiply by 32.
	 */
	kpd->debounce = KPD_DEFAULT_DEBOUNCE;
	if (of_property_read_u32(dev->of_node, "mediatek,key-debounce-ms",
				 &kpd->debounce))
		of_property_read_u32(dev->of_node, "mediatek,key-debounce",
				     &kpd->debounce);
	if (kpd->debounce > KPD_DEBOUNCE_MASK)
		kpd->debounce = KPD_DEBOUNCE_MASK;
	writew((u16)kpd->debounce, kpd->base + KP_DEBOUNCE);

	/* All bits high (0xffff) corresponds to all keys released. */
	memset(kpd->state, 0xff, sizeof(kpd->state));

	error = devm_request_threaded_irq(dev, kpd->irq, NULL,
					  mtk_kpd_irq_thread, IRQF_ONESHOT,
					  MTK_KPD_NAME, kpd);
	if (error)
		return dev_err_probe(dev, error, "failed to request IRQ\n");

	kpd->wakeup = device_property_read_bool(dev, "wakeup-source");
	error = device_init_wakeup(dev, kpd->wakeup);
	if (error) {
		dev_warn(dev, "device_init_wakeup() failed: %d\n", error);
		kpd->wakeup = false;
	} else if (kpd->wakeup) {
		error = enable_irq_wake(kpd->irq);
		if (error) {
			dev_warn(dev, "enable_irq_wake() failed: %d\n", error);
			kpd->wakeup = false;
		}
	}

	val = readw(kpd->base + KP_EN);
	writew(val | KP_EN_KPD_EN, kpd->base + KP_EN);

	platform_set_drvdata(pdev, kpd);

	dev_info(dev,
		 "MTK KPD ready: irq %d, debounce %u, wakeup %d, keys hw0=%u pwr=%u rst=%u\n",
		 kpd->irq, kpd->debounce, kpd->wakeup, kpd->keymap[0],
		 kpd->pwr_hw < KPD_NUM_KEYS ? kpd->keymap[kpd->pwr_hw] : 0,
		 kpd->rst_hw < KPD_NUM_KEYS ? kpd->keymap[kpd->rst_hw] : 0);

	return 0;
}

static void mtk_kpd_remove(struct platform_device *pdev)
{
	struct mtk_kpd *kpd = platform_get_drvdata(pdev);

	if (kpd->wakeup)
		disable_irq_wake(kpd->irq);
	device_init_wakeup(&pdev->dev, false);
}

static const struct of_device_id mtk_kpd_of_match[] = {
	{ .compatible = "mediatek,kp" },
	{ .compatible = "mediatek,mt6855-keypad" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, mtk_kpd_of_match);

static struct platform_driver mtk_kpd_driver = {
	.probe = mtk_kpd_probe,
	.remove = mtk_kpd_remove,
	.driver = {
		.name = MTK_KPD_NAME,
		.of_match_table = mtk_kpd_of_match,
	},
};
module_platform_driver(mtk_kpd_driver);

MODULE_AUTHOR("MediaTek MT6855 mainline contributors");
MODULE_DESCRIPTION("MediaTek KPD keypad controller driver");
MODULE_LICENSE("GPL");
