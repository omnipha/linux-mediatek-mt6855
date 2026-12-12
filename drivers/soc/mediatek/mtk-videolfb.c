// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2026 Omnipha
 * Bridge MediaTek LK /chosen atag,videolfb properties to simple-framebuffer
 * so fbcon / console=tty0 displays early boot logs on the pre-initialized panel.
 */

#include <linux/init.h>
#include <linux/ioport.h>
#include <linux/kernel.h>
#include <linux/moduleparam.h>
#include <linux/of.h>
#include <linux/platform_data/simplefb.h>
#include <linux/platform_device.h>

static unsigned int fb_width = 1080;
module_param(fb_width, uint, 0444);
static unsigned int fb_height = 2400;
module_param(fb_height, uint, 0444);
static unsigned int fb_stride;
module_param(fb_stride, uint, 0444);
static char *fb_format = "a8r8g8b8";
module_param(fb_format, charp, 0444);

static int __init mtk_videolfb_init(void)
{
	struct device_node *chosen;
	struct simplefb_platform_data pdata = {};
	struct resource res = {};
	struct platform_device *pdev;
	u32 fb_base_h = 0, fb_base_l = 0, vram_size = 0;
	u64 fb_base;
	u32 stride;
	size_t fb_size;

	chosen = of_find_node_by_path("/chosen");
	if (!chosen)
		return 0;

	if (of_property_read_u32(chosen, "atag,videolfb-fb_base_l", &fb_base_l)) {
		of_node_put(chosen);
		return 0;
	}
	of_property_read_u32(chosen, "atag,videolfb-fb_base_h", &fb_base_h);
	of_property_read_u32(chosen, "atag,videolfb-vramSize", &vram_size);
	of_node_put(chosen);

	fb_base = ((u64)fb_base_h << 32) | fb_base_l;
	if (!fb_base)
		return 0;

	/* MediaTek LK aligns OVL framebuffer pitch to 32 pixels (1080 -> 1088). */
	stride = fb_stride ? fb_stride : ALIGN(fb_width, 32) * 4;
	fb_size = (size_t)stride * fb_height;
	if (vram_size && fb_size > vram_size)
		fb_size = vram_size;

	res.flags = IORESOURCE_MEM;
	res.start = fb_base;
	res.end = fb_base + fb_size - 1;

	pdata.width = fb_width;
	pdata.height = fb_height;
	pdata.stride = stride;
	pdata.format = fb_format;

	pr_info("mtk-videolfb: registering simple-framebuffer at 0x%llx (vram=0x%x, %ux%u, stride=%u, %s)\n",
		fb_base, vram_size, pdata.width, pdata.height, pdata.stride, pdata.format);

	pdev = platform_device_register_resndata(NULL, "simple-framebuffer", 0,
						 &res, 1, &pdata, sizeof(pdata));
	if (IS_ERR(pdev)) {
		pr_err("mtk-videolfb: failed to register simple-framebuffer: %ld\n",
		       PTR_ERR(pdev));
		return PTR_ERR(pdev);
	}

	return 0;
}
subsys_initcall(mtk_videolfb_init);
