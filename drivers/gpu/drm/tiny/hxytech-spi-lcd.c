// SPDX-License-Identifier: GPL-2.0-only
/*
 * DRM driver for HxyTech 360x360 SPI rear tiny LCD modules (GC9C01 / ST77916)
 *
 * Uses the upstream MIPI DBI Type C Option 3 (4-wire SPI + separate D/C GPIO)
 * infrastructure. The panel controller variant is selected at probe time by
 * reading the hardware lcd_id strap GPIO (0 = GalaxyCore GC9C01,
 * 1 = Sitronix ST77916). Both init sequences and the 1-wire 16-step backlight
 * dimmer timing on en_12v are derived from the stock vendor module
 * (spi_tiny_lcd_gc9c01.ko) on Cubot KingKong 11 (MT6855).
 */

#include <linux/backlight.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/irqflags.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/property.h>
#include <linux/spi/spi.h>
#include <linux/sysfs.h>

#include <drm/clients/drm_client_setup.h>
#include <drm/drm_atomic_helper.h>
#include <drm/drm_drv.h>
#include <drm/drm_fbdev_dma.h>
#include <drm/drm_gem_atomic_helper.h>
#include <drm/drm_gem_dma_helper.h>
#include <drm/drm_mipi_dbi.h>
#include <drm/drm_modeset_helper.h>
#include <drm/drm_print.h>

#include <video/mipi_display.h>

#define HXYTECH_MAX_BRIGHTNESS		16
#define HXYTECH_DEFAULT_BRIGHTNESS	12

enum hxytech_panel_type {
	HXYTECH_PANEL_GC9C01 = 0,
	HXYTECH_PANEL_ST77916 = 1,
};

struct hxytech_spi_lcd {
	struct mipi_dbi_dev dbidev;

	struct drm_plane plane;
	struct drm_crtc crtc;
	struct drm_encoder encoder;
	struct drm_connector connector;

	struct gpio_desc *en_12v;
	struct gpio_desc *lcd_id;
	struct mutex bl_lock;
	enum hxytech_panel_type panel_type;
};

static struct hxytech_spi_lcd *to_hxytech_spi_lcd(struct drm_device *drm)
{
	return container_of(drm_to_mipi_dbi_dev(drm), struct hxytech_spi_lcd, dbidev);
}

static const char *hxytech_panel_name(enum hxytech_panel_type type)
{
	return type == HXYTECH_PANEL_ST77916 ? "st77916" : "gc9c01";
}

/*
 * Command sequence format: [cmd, num_params, param0, ..., paramN-1].
 * Derived from stock spi_tiny_lcd_gc9c01.ko (initial_gc9c01, lcd_id == 0).
 */
static const u8 hxytech_gc9c01_init_seq[] = {
	0xfe, 0,
	0xef, 0,
	0x80, 1, 0x11,
	0x81, 1, 0x70,
	0x82, 1, 0x09,
	0x83, 1, 0x03,
	0x84, 1, 0x70,
	0x89, 1, 0x10,
	0x8a, 1, 0x4f,
	0x8c, 1, 0x59,
	0x8d, 1, 0x51,
	0x36, 1, 0x40,
	0x3a, 1, 0x05,
	0xec, 1, 0xf7,
	0x74, 6, 0x01, 0x80, 0x00, 0x00, 0x00, 0x00,
	0x98, 1, 0x3e,
	0x99, 1, 0x3e,
	0xc3, 1, 0x3a,
	0xc4, 1, 0x16,
	0xa1, 2, 0x01, 0x04,
	0xa2, 2, 0x01, 0x04,
	0xcb, 1, 0x02,
	0x7c, 2, 0xb6, 0x26,
	0xac, 1, 0x24,
	0xf6, 1, 0x80,
	0xb5, 2, 0x09, 0x09,
	0xb6, 2, 0x00, 0x40,
	0x60, 4, 0x38, 0x0b, 0x5b, 0x56,
	0x63, 4, 0x3a, 0xe0, 0x5b, 0x56,
	0x64, 6, 0x38, 0x0d, 0x72, 0xdd, 0x5b, 0x56,
	0x66, 6, 0x38, 0x11, 0x72, 0xe1, 0x5b, 0x56,
	0x68, 7, 0x3b, 0x08, 0x08, 0x00, 0x08, 0x29, 0x5b,
	0x6e, 32,
		0x00, 0x00, 0x00, 0x07, 0x01, 0x13, 0x11, 0x0b,
		0x09, 0x16, 0x15, 0x1d, 0x1e, 0x00, 0x00, 0x00,
		0x00, 0x00, 0x00, 0x1e, 0x1d, 0x15, 0x16, 0x0a,
		0x0c, 0x12, 0x14, 0x02, 0x08, 0x00, 0x00, 0x00,
	0xbe, 1, 0x11,
	0x6c, 7, 0xcc, 0x0c, 0xcc, 0x84, 0xcc, 0x04, 0x5f,
	0x7d, 1, 0x72,
	0x7e, 1, 0x38,
	0x70, 10, 0x02, 0x03, 0x09, 0x05, 0x0c, 0x06, 0x09, 0x05, 0x0c, 0x06,
	0x90, 4, 0x06, 0x06, 0x05, 0x06,
	0x93, 3, 0x45, 0xff, 0x00,
	0xf0, 6, 0x46, 0x0b, 0x0f, 0x0a, 0x10, 0x3f,
	0xf1, 6, 0x52, 0x9a, 0x4f, 0x36, 0x37, 0xff,
	0xf2, 6, 0x46, 0x0b, 0x0f, 0x0a, 0x10, 0x3f,
	0xf3, 6, 0x52, 0x9a, 0x4f, 0x36, 0x37, 0xff,
	0xb4, 1, 0x0a,
	0xfe, 0,
	0xee, 0,
};

/*
 * Derived from stock spi_tiny_lcd_gc9c01.ko (initial_gc9c01, lcd_id == 1).
 */
static const u8 hxytech_st77916_init_seq[] = {
	0xf0, 1, 0x28,
	0xf2, 1, 0x28,
	0x73, 1, 0xf0,
	0x7c, 1, 0xd1,
	0x83, 1, 0xe0,
	0x84, 1, 0x61,
	0xf2, 1, 0x82,
	0xf0, 1, 0x00,
	0xf0, 1, 0x01,
	0xf1, 1, 0x01,
	0xb0, 1, 0x50,
	0xb1, 1, 0x23,
	0xb2, 1, 0x36,
	0xb3, 1, 0x01,
	0xb4, 1, 0x06,
	0xb5, 1, 0x24,
	0xb6, 1, 0xa5,
	0xb7, 1, 0x10,
	0xb8, 1, 0x8c,
	0xb9, 1, 0x15,
	0xba, 1, 0x00,
	0xbb, 1, 0x08,
	0xbc, 1, 0x08,
	0xbd, 1, 0x00,
	0xbe, 1, 0x00,
	0xbf, 1, 0x07,
	0xc0, 1, 0x80,
	0xc1, 1, 0x10,
	0xc2, 1, 0x37,
	0xc3, 1, 0x80,
	0xc4, 1, 0x10,
	0xc5, 1, 0x37,
	0xc6, 1, 0xa9,
	0xc7, 1, 0x41,
	0xc8, 1, 0x01,
	0xc9, 1, 0xa9,
	0xca, 1, 0x41,
	0xcb, 1, 0x01,
	0xcc, 1, 0x7f,
	0xcd, 1, 0x7f,
	0xce, 1, 0xff,
	0xd0, 1, 0x91,
	0xd1, 1, 0x68,
	0xd2, 1, 0x68,
	0xf5, 2, 0x00, 0xa5,
	0xf1, 1, 0x10,
	0xf0, 1, 0x00,
	0xf0, 1, 0x02,
	0xe0, 14,
		0xf0, 0x0b, 0x12, 0x0b, 0x0a, 0x06, 0x39,
		0x43, 0x4f, 0x07, 0x14, 0x14, 0x2f, 0x34,
	0xe1, 14,
		0xf0, 0x0b, 0x11, 0x0a, 0x09, 0x05, 0x32,
		0x33, 0x48, 0x07, 0x13, 0x13, 0x2c, 0x33,
	0xf0, 1, 0x10,
	0xf3, 1, 0x10,
	0xe0, 1, 0x0a,
	0xe1, 1, 0x00,
	0xe2, 1, 0x00,
	0xe3, 1, 0x00,
	0xe4, 1, 0xe0,
	0xe5, 1, 0x06,
	0xe6, 1, 0x21,
	0xe7, 1, 0x00,
	0xe8, 1, 0x05,
	0xe9, 1, 0xf2,
	0xea, 1, 0xdf,
	0xeb, 1, 0x80,
	0xec, 1, 0x20,
	0xed, 1, 0x14,
	0xee, 1, 0xff,
	0xef, 1, 0x00,
	0xf8, 1, 0xff,
	0xf9, 1, 0x00,
	0xfa, 1, 0x00,
	0xfb, 1, 0x30,
	0xfc, 1, 0x00,
	0xfd, 1, 0x00,
	0xfe, 1, 0x00,
	0xff, 1, 0x00,
	0x60, 1, 0x42,
	0x61, 1, 0xe0,
	0x62, 1, 0x40,
	0x63, 1, 0x40,
	0x64, 1, 0x02,
	0x65, 1, 0x00,
	0x66, 1, 0x40,
	0x67, 1, 0x03,
	0x68, 1, 0x00,
	0x69, 1, 0x00,
	0x6a, 1, 0x00,
	0x6b, 1, 0x00,
	0x70, 1, 0x42,
	0x71, 1, 0xe0,
	0x72, 1, 0x40,
	0x73, 1, 0x40,
	0x74, 1, 0x02,
	0x75, 1, 0x00,
	0x76, 1, 0x40,
	0x77, 1, 0x03,
	0x78, 1, 0x00,
	0x79, 1, 0x00,
	0x7a, 1, 0x00,
	0x7b, 1, 0x00,
	0x80, 1, 0x48,
	0x81, 1, 0x00,
	0x82, 1, 0x05,
	0x83, 1, 0x02,
	0x84, 1, 0xdd,
	0x85, 1, 0x00,
	0x86, 1, 0x00,
	0x87, 1, 0x00,
	0x88, 1, 0x48,
	0x89, 1, 0x00,
	0x8a, 1, 0x07,
	0x8b, 1, 0x02,
	0x8c, 1, 0xdf,
	0x8d, 1, 0x00,
	0x8e, 1, 0x00,
	0x8f, 1, 0x00,
	0x90, 1, 0x48,
	0x91, 1, 0x00,
	0x92, 1, 0x09,
	0x93, 1, 0x02,
	0x94, 1, 0xe1,
	0x95, 1, 0x00,
	0x96, 1, 0x00,
	0x97, 1, 0x00,
	0x98, 1, 0x48,
	0x99, 1, 0x00,
	0x9a, 1, 0x0b,
	0x9b, 1, 0x02,
	0x9c, 1, 0xe3,
	0x9d, 1, 0x00,
	0x9e, 1, 0x00,
	0x9f, 1, 0x00,
	0xa0, 1, 0x48,
	0xa1, 1, 0x00,
	0xa2, 1, 0x04,
	0xa3, 1, 0x02,
	0xa4, 1, 0xdc,
	0xa5, 1, 0x00,
	0xa6, 1, 0x00,
	0xa7, 1, 0x00,
	0xa8, 1, 0x48,
	0xa9, 1, 0x00,
	0xaa, 1, 0x06,
	0xab, 1, 0x02,
	0xac, 1, 0xde,
	0xad, 1, 0x00,
	0xae, 1, 0x00,
	0xaf, 1, 0x00,
	0xb0, 1, 0x48,
	0xb1, 1, 0x00,
	0xb2, 1, 0x08,
	0xb3, 1, 0x02,
	0xb4, 1, 0xe0,
	0xb5, 1, 0x00,
	0xb6, 1, 0x00,
	0xb7, 1, 0x00,
	0xb8, 1, 0x48,
	0xb9, 1, 0x00,
	0xba, 1, 0x0a,
	0xbb, 1, 0x02,
	0xbc, 1, 0xe2,
	0xbd, 1, 0x00,
	0xbe, 1, 0x00,
	0xbf, 1, 0x00,
	0xc0, 1, 0x22,
	0xc1, 1, 0x98,
	0xc2, 1, 0x65,
	0xc3, 1, 0x74,
	0xc4, 1, 0x47,
	0xc5, 1, 0x56,
	0xc6, 1, 0x00,
	0xc7, 1, 0xba,
	0xc8, 1, 0xab,
	0xc9, 1, 0x33,
	0xd0, 1, 0x11,
	0xd1, 1, 0x98,
	0xd2, 1, 0x65,
	0xd3, 1, 0x74,
	0xd4, 1, 0x47,
	0xd5, 1, 0x56,
	0xd6, 1, 0x00,
	0xd7, 1, 0xba,
	0xd8, 1, 0xab,
	0xd9, 1, 0x33,
	0xf3, 1, 0x01,
	0xf0, 1, 0x00,
	0x2a, 4, 0x00, 0x00, 0x01, 0x67,
	0x2b, 4, 0x00, 0x00, 0x01, 0x67,
	0x3a, 1, 0x05,
	0x36, 1, 0xc0,
	MIPI_DCS_ENTER_INVERT_MODE, 0,
};

static int hxytech_exec_init_seq(struct mipi_dbi *dbi, const u8 *seq, size_t len)
{
	size_t i = 0;
	int ret;

	while (i + 1 < len) {
		u8 cmd = seq[i++];
		u8 nparams = seq[i++];

		if (i + nparams > len)
			return -EINVAL;

		if (nparams)
			ret = mipi_dbi_command_stackbuf(dbi, cmd, &seq[i], nparams);
		else
			ret = mipi_dbi_command(dbi, cmd);
		if (ret)
			return ret;

		i += nparams;
	}

	return 0;
}

static int hxytech_bl_update_status(struct backlight_device *bl)
{
	struct hxytech_spi_lcd *hxy = bl_get_data(bl);
	int brightness = backlight_get_brightness(bl);
	unsigned int pulses, i;
	unsigned long flags;

	if (!hxy->en_12v)
		return 0;

	mutex_lock(&hxy->bl_lock);

	if (brightness <= 0) {
		gpiod_set_value_cansleep(hxy->en_12v, 0);
		msleep(5);
		goto out_unlock;
	}

	if (brightness > HXYTECH_MAX_BRIGHTNESS)
		brightness = HXYTECH_MAX_BRIGHTNESS;

	/*
	 * 1-wire 16-step LED dimmer on en_12v:
	 *   - Holding LOW >= 2 ms shuts down / resets the dimmer counter.
	 *   - Rising edge enables 16/16 (max brightness, 0 extra pulses).
	 *   - Each subsequent 5 us LOW / 5 us HIGH pulse steps current down
	 *     (1..15 pulses => 15/16 down to 1/16).
	 */
	pulses = HXYTECH_MAX_BRIGHTNESS - brightness;

	gpiod_set_value_cansleep(hxy->en_12v, 0);
	if (pulses == 0) {
		msleep(5);
		gpiod_set_value_cansleep(hxy->en_12v, 1);
		usleep_range(1000, 1500);
		goto out_unlock;
	}

	usleep_range(2000, 2500);
	if (!gpiod_cansleep(hxy->en_12v)) {
		local_irq_save(flags);
		gpiod_set_value(hxy->en_12v, 1);
		udelay(35);
		for (i = 0; i < pulses; i++) {
			gpiod_set_value(hxy->en_12v, 0);
			udelay(5);
			gpiod_set_value(hxy->en_12v, 1);
			udelay(5);
		}
		local_irq_restore(flags);
	} else {
		gpiod_set_value_cansleep(hxy->en_12v, 1);
		udelay(35);
		for (i = 0; i < pulses; i++) {
			gpiod_set_value_cansleep(hxy->en_12v, 0);
			udelay(5);
			gpiod_set_value_cansleep(hxy->en_12v, 1);
			udelay(5);
		}
	}
	usleep_range(1000, 1500);

out_unlock:
	mutex_unlock(&hxy->bl_lock);
	return 0;
}

static const struct backlight_ops hxytech_bl_ops = {
	.update_status = hxytech_bl_update_status,
};

static const u32 hxytech_plane_formats[] = {
	DRM_MIPI_DBI_PLANE_FORMATS,
};

static const u64 hxytech_plane_format_modifiers[] = {
	DRM_MIPI_DBI_PLANE_FORMAT_MODIFIERS,
};

static const struct drm_plane_helper_funcs hxytech_plane_helper_funcs = {
	DRM_MIPI_DBI_PLANE_HELPER_FUNCS,
};

static const struct drm_plane_funcs hxytech_plane_funcs = {
	DRM_MIPI_DBI_PLANE_FUNCS,
	.destroy = drm_plane_cleanup,
};

static void hxytech_hw_reset(struct mipi_dbi *dbi)
{
	if (!dbi->reset)
		return;

	/*
	 * Match stock spi_probe reset sequence and drm_mipi_dbi GPIO_ACTIVE_HIGH
	 * convention (0 = reset asserted LOW, 1 = normal operation HIGH).
	 */
	gpiod_set_value_cansleep(dbi->reset, 1);
	msleep(50);
	gpiod_set_value_cansleep(dbi->reset, 0);
	msleep(50);
	gpiod_set_value_cansleep(dbi->reset, 1);
	msleep(120);
}

static void hxytech_crtc_helper_atomic_enable(struct drm_crtc *crtc,
					      struct drm_atomic_commit *state)
{
	struct drm_device *drm = crtc->dev;
	struct hxytech_spi_lcd *hxy = to_hxytech_spi_lcd(drm);
	struct mipi_dbi_dev *dbidev = &hxy->dbidev;
	struct mipi_dbi *dbi = &dbidev->dbi;
	const u8 *seq;
	size_t seq_len;
	int ret, idx;

	if (!drm_dev_enter(drm, &idx))
		return;

	hxytech_hw_reset(dbi);

	if (hxy->panel_type == HXYTECH_PANEL_ST77916) {
		seq = hxytech_st77916_init_seq;
		seq_len = sizeof(hxytech_st77916_init_seq);
	} else {
		seq = hxytech_gc9c01_init_seq;
		seq_len = sizeof(hxytech_gc9c01_init_seq);
	}

	ret = hxytech_exec_init_seq(dbi, seq, seq_len);
	if (ret) {
		drm_err(drm, "Failed to initialize %s panel: %d\n",
			hxytech_panel_name(hxy->panel_type), ret);
		goto out_exit;
	}

	mipi_dbi_command(dbi, MIPI_DCS_EXIT_SLEEP_MODE);
	msleep(120);

	mipi_dbi_command(dbi, MIPI_DCS_SET_DISPLAY_ON);
	msleep(50);

	backlight_enable(dbidev->backlight);

out_exit:
	drm_dev_exit(idx);
}

static void hxytech_crtc_helper_atomic_disable(struct drm_crtc *crtc,
					       struct drm_atomic_commit *state)
{
	struct drm_device *drm = crtc->dev;
	struct hxytech_spi_lcd *hxy = to_hxytech_spi_lcd(drm);
	struct mipi_dbi_dev *dbidev = &hxy->dbidev;
	struct mipi_dbi *dbi = &dbidev->dbi;
	int idx;

	backlight_disable(dbidev->backlight);

	if (!drm_dev_enter(drm, &idx))
		return;

	mipi_dbi_command(dbi, MIPI_DCS_SET_DISPLAY_OFF);
	msleep(120);
	mipi_dbi_command(dbi, MIPI_DCS_ENTER_SLEEP_MODE);
	msleep(50);

	drm_dev_exit(idx);
}

static const struct drm_crtc_helper_funcs hxytech_crtc_helper_funcs = {
	.mode_valid = drm_mipi_dbi_crtc_helper_mode_valid,
	.atomic_check = drm_mipi_dbi_crtc_helper_atomic_check,
	.atomic_enable = hxytech_crtc_helper_atomic_enable,
	.atomic_disable = hxytech_crtc_helper_atomic_disable,
};

static const struct drm_crtc_funcs hxytech_crtc_funcs = {
	DRM_MIPI_DBI_CRTC_FUNCS,
	.destroy = drm_crtc_cleanup,
};

static const struct drm_encoder_funcs hxytech_encoder_funcs = {
	.destroy = drm_encoder_cleanup,
};

static const struct drm_connector_helper_funcs hxytech_connector_helper_funcs = {
	DRM_MIPI_DBI_CONNECTOR_HELPER_FUNCS,
};

static const struct drm_connector_funcs hxytech_connector_funcs = {
	DRM_MIPI_DBI_CONNECTOR_FUNCS,
	.destroy = drm_connector_cleanup,
};

static const struct drm_mode_config_helper_funcs hxytech_mode_config_helper_funcs = {
	DRM_MIPI_DBI_MODE_CONFIG_HELPER_FUNCS,
};

static const struct drm_mode_config_funcs hxytech_mode_config_funcs = {
	DRM_MIPI_DBI_MODE_CONFIG_FUNCS,
};

static const struct drm_display_mode hxytech_360x360_mode = {
	DRM_SIMPLE_MODE(360, 360, 37, 37),
};

DEFINE_DRM_GEM_DMA_FOPS(hxytech_spi_lcd_fops);

static const struct drm_driver hxytech_spi_lcd_drm_driver = {
	.driver_features	= DRIVER_GEM | DRIVER_MODESET | DRIVER_ATOMIC,
	.fops			= &hxytech_spi_lcd_fops,
	DRM_GEM_DMA_DRIVER_OPS_VMAP,
	DRM_FBDEV_DMA_DRIVER_OPS,
	.debugfs_init		= mipi_dbi_debugfs_init,
	.name			= "hxytech-spi-lcd",
	.desc			= "HxyTech 360x360 SPI tiny LCD (GC9C01/ST77916)",
	.major			= 1,
	.minor			= 0,
};

static ssize_t panel_id_show(struct device *dev, struct device_attribute *attr,
			     char *buf)
{
	struct drm_device *drm = dev_get_drvdata(dev);
	struct hxytech_spi_lcd *hxy = to_hxytech_spi_lcd(drm);

	return sysfs_emit(buf, "%d\n", hxy->panel_type);
}
static DEVICE_ATTR_RO(panel_id);

static ssize_t panel_name_show(struct device *dev, struct device_attribute *attr,
			       char *buf)
{
	struct drm_device *drm = dev_get_drvdata(dev);
	struct hxytech_spi_lcd *hxy = to_hxytech_spi_lcd(drm);

	return sysfs_emit(buf, "%s\n", hxytech_panel_name(hxy->panel_type));
}
static DEVICE_ATTR_RO(panel_name);

static struct attribute *hxytech_spi_lcd_attrs[] = {
	&dev_attr_panel_id.attr,
	&dev_attr_panel_name.attr,
	NULL,
};
ATTRIBUTE_GROUPS(hxytech_spi_lcd);

static struct gpio_desc *hxytech_get_gpio(struct device *dev,
					  const char *std_name,
					  const char *legacy_name,
					  enum gpiod_flags flags)
{
	struct gpio_desc *desc;

	desc = devm_gpiod_get_optional(dev, std_name, flags);
	if (IS_ERR(desc) || desc)
		return desc;

	return devm_gpiod_get_optional(dev, legacy_name, flags);
}

static int hxytech_spi_lcd_probe(struct spi_device *spi)
{
	struct device *dev = &spi->dev;
	struct hxytech_spi_lcd *hxy;
	struct mipi_dbi_dev *dbidev;
	struct drm_device *drm;
	struct mipi_dbi *dbi;
	struct gpio_desc *dc;
	struct drm_plane *plane;
	struct drm_crtc *crtc;
	struct drm_encoder *encoder;
	struct drm_connector *connector;
	struct backlight_properties bl_props = { };
	u32 rotation = 0;
	int id_val = 0;
	int ret;

	spi->mode = SPI_MODE_0;
	spi->bits_per_word = 8;
	ret = spi_setup(spi);
	if (ret)
		return dev_err_probe(dev, ret, "Failed to configure SPI mode\n");

	hxy = devm_drm_dev_alloc(dev, &hxytech_spi_lcd_drm_driver,
				 struct hxytech_spi_lcd, dbidev.drm);
	if (IS_ERR(hxy))
		return PTR_ERR(hxy);

	mutex_init(&hxy->bl_lock);
	dbidev = &hxy->dbidev;
	dbi = &dbidev->dbi;
	drm = &dbidev->drm;

	spi_set_drvdata(spi, drm);

	dbi->reset = hxytech_get_gpio(dev, "reset", "tiny_lcd,reset", GPIOD_OUT_LOW);
	if (IS_ERR(dbi->reset))
		return dev_err_probe(dev, PTR_ERR(dbi->reset), "Failed to get reset GPIO\n");

	dc = hxytech_get_gpio(dev, "dc", "tiny_lcd,dc_ctrl", GPIOD_OUT_LOW);
	if (IS_ERR(dc))
		return dev_err_probe(dev, PTR_ERR(dc), "Failed to get dc GPIO\n");
	if (!dc)
		return dev_err_probe(dev, -EINVAL, "Missing D/C control GPIO\n");

	hxy->en_12v = hxytech_get_gpio(dev, "en-12v", "tiny_lcd,en_12v", GPIOD_OUT_LOW);
	if (IS_ERR(hxy->en_12v))
		return dev_err_probe(dev, PTR_ERR(hxy->en_12v), "Failed to get en_12v GPIO\n");

	hxy->lcd_id = hxytech_get_gpio(dev, "lcd-id", "tiny_lcd,lcd_id", GPIOD_IN);
	if (IS_ERR(hxy->lcd_id))
		return dev_err_probe(dev, PTR_ERR(hxy->lcd_id), "Failed to get lcd_id GPIO\n");

	if (hxy->lcd_id) {
		id_val = gpiod_get_value_cansleep(hxy->lcd_id);
		if (id_val < 0)
			return dev_err_probe(dev, id_val, "Failed to read lcd_id GPIO\n");
	}
	hxy->panel_type = id_val ? HXYTECH_PANEL_ST77916 : HXYTECH_PANEL_GC9C01;

	if (hxy->en_12v) {
		bl_props.type = BACKLIGHT_RAW;
		bl_props.max_brightness = HXYTECH_MAX_BRIGHTNESS;
		bl_props.brightness = HXYTECH_DEFAULT_BRIGHTNESS;
		bl_props.power = BACKLIGHT_POWER_OFF;
		dbidev->backlight = devm_backlight_device_register(dev, "tiny-lcd-backlight",
								   dev, hxy, &hxytech_bl_ops,
								   &bl_props);
		if (IS_ERR(dbidev->backlight))
			return dev_err_probe(dev, PTR_ERR(dbidev->backlight),
					     "Failed to register backlight\n");
	}

	device_property_read_u32(dev, "rotation", &rotation);

	ret = mipi_dbi_spi_init(spi, dbi, dc);
	if (ret)
		return ret;

	/* Write-only 4-wire Type C Option 3 (GPIO64 is D/C, no MISO) */
	dbi->read_commands = NULL;
	dbi->write_memory_bpw = 8;
	dbi->swap_bytes = true;

	ret = drm_mipi_dbi_dev_init(dbidev, &hxytech_360x360_mode,
				    DRM_FORMAT_RGB565, rotation, 0);
	if (ret)
		return ret;

	ret = drmm_mode_config_init(drm);
	if (ret)
		return ret;

	drm->mode_config.min_width = dbidev->mode.hdisplay;
	drm->mode_config.max_width = dbidev->mode.hdisplay;
	drm->mode_config.min_height = dbidev->mode.vdisplay;
	drm->mode_config.max_height = dbidev->mode.vdisplay;
	drm->mode_config.funcs = &hxytech_mode_config_funcs;
	drm->mode_config.preferred_depth = 16;
	drm->mode_config.helper_private = &hxytech_mode_config_helper_funcs;

	plane = &hxy->plane;
	ret = drm_universal_plane_init(drm, plane, 0, &hxytech_plane_funcs,
				       hxytech_plane_formats,
				       ARRAY_SIZE(hxytech_plane_formats),
				       hxytech_plane_format_modifiers,
				       DRM_PLANE_TYPE_PRIMARY, NULL);
	if (ret)
		return ret;
	drm_plane_helper_add(plane, &hxytech_plane_helper_funcs);
	drm_plane_enable_fb_damage_clips(plane);

	crtc = &hxy->crtc;
	ret = drm_crtc_init_with_planes(drm, crtc, plane, NULL,
					&hxytech_crtc_funcs, NULL);
	if (ret)
		return ret;
	drm_crtc_helper_add(crtc, &hxytech_crtc_helper_funcs);

	encoder = &hxy->encoder;
	ret = drm_encoder_init(drm, encoder, &hxytech_encoder_funcs,
			       DRM_MODE_ENCODER_NONE, NULL);
	if (ret)
		return ret;
	encoder->possible_crtcs = drm_crtc_mask(crtc);

	connector = &hxy->connector;
	ret = drm_connector_init(drm, connector, &hxytech_connector_funcs,
				 DRM_MODE_CONNECTOR_SPI);
	if (ret)
		return ret;
	drm_connector_helper_add(connector, &hxytech_connector_helper_funcs);

	ret = drm_connector_attach_encoder(connector, encoder);
	if (ret)
		return ret;

	drm_mode_config_reset(drm);

	ret = drm_dev_register(drm, 0);
	if (ret)
		return ret;

	dev_info(dev, "Registered 360x360 SPI tiny LCD (lcd_id=%d, panel=%s, spi=%u Hz)\n",
		 hxy->panel_type, hxytech_panel_name(hxy->panel_type), spi->max_speed_hz);

	drm_client_setup_with_fourcc(drm, DRM_FORMAT_RGB565);

	return 0;
}

static void hxytech_spi_lcd_remove(struct spi_device *spi)
{
	struct drm_device *drm = spi_get_drvdata(spi);

	drm_dev_unplug(drm);
	drm_atomic_helper_shutdown(drm);
}

static void hxytech_spi_lcd_shutdown(struct spi_device *spi)
{
	drm_atomic_helper_shutdown(spi_get_drvdata(spi));
}

static int hxytech_spi_lcd_pm_suspend(struct device *dev)
{
	return drm_mode_config_helper_suspend(dev_get_drvdata(dev));
}

static int hxytech_spi_lcd_pm_resume(struct device *dev)
{
	drm_mode_config_helper_resume(dev_get_drvdata(dev));
	return 0;
}

static DEFINE_SIMPLE_DEV_PM_OPS(hxytech_spi_lcd_pm_ops,
				hxytech_spi_lcd_pm_suspend,
				hxytech_spi_lcd_pm_resume);

static const struct of_device_id hxytech_spi_lcd_of_match[] = {
	{ .compatible = "hxytech,spi_tiny_lcd" },
	{ .compatible = "hxytech, spi_tiny_lcd" },
	{ }
};
MODULE_DEVICE_TABLE(of, hxytech_spi_lcd_of_match);

static const struct spi_device_id hxytech_spi_lcd_id[] = {
	{ "spi_tiny_lcd", 0 },
	{ " spi_tiny_lcd", 0 },
	{ }
};
MODULE_DEVICE_TABLE(spi, hxytech_spi_lcd_id);

static struct spi_driver hxytech_spi_lcd_driver = {
	.driver = {
		.name = "hxytech-spi-lcd",
		.of_match_table = hxytech_spi_lcd_of_match,
		.dev_groups = hxytech_spi_lcd_groups,
		.pm = pm_sleep_ptr(&hxytech_spi_lcd_pm_ops),
	},
	.id_table = hxytech_spi_lcd_id,
	.probe = hxytech_spi_lcd_probe,
	.remove = hxytech_spi_lcd_remove,
	.shutdown = hxytech_spi_lcd_shutdown,
};
module_spi_driver(hxytech_spi_lcd_driver);

MODULE_DESCRIPTION("HxyTech 360x360 SPI tiny LCD DRM driver (GC9C01/ST77916)");
MODULE_LICENSE("GPL");
