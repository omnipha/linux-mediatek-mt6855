// SPDX-License-Identifier: GPL-2.0
/*
 * mt6369-accdet.c  --  MediaTek MT6369 PMIC ACCDET USB-C analog headset driver
 *
 * Initializes MT6369 ACCDET SPMI registers (0x2689..0x26b2), listens to
 * fsa4480 (HL1280 USB-C analog audio switch) TYPEC_MODE_AUDIO transitions,
 * reports ALSA Headset Jack events, and exposes sysfs state attributes.
 *
 * Register map verified against stock mt6369-accdet.ko on Cubot KingKong 11.
 */

#include <linux/bits.h>
#include <linux/delay.h>
#include <linux/input.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <linux/usb/fsa4480.h>
#include <sound/jack.h>
#include <sound/soc.h>

#include "mt6369.h"
#include "mt6369-accdet.h"

/* MT6369 ACCDET SPMI registers (verified against stock mt6369-accdet.ko) */
#define MT6369_ACCDET_CON0		0x2688
#define MT6369_ACCDET_CON1		0x2689
#define MT6369_ACCDET_CON2		0x268a
#define MT6369_ACCDET_CON3		0x268b
#define MT6369_ACCDET_CON4		0x268c
#define MT6369_ACCDET_DEB0_L		0x268e
#define MT6369_ACCDET_DEB0_H		0x268f
#define MT6369_ACCDET_DEB1_L		0x2690
#define MT6369_ACCDET_DEB1_H		0x2691
#define MT6369_ACCDET_DEB3_L		0x2692
#define MT6369_ACCDET_DEB3_H		0x2693
#define MT6369_ACCDET_IRQ		0x2694
#define MT6369_ACCDET_STATE_SWCTRL	0x26ab
#define MT6369_ACCDET_EINT0_CTL		0x26ad
#define MT6369_ACCDET_EINT0_STATE	0x26ae
#define MT6369_ACCDET_MON_FLAG_EN	0x26b1
#define MT6369_ACCDET_EINT1_CTL		0x26b2

enum mt6369_accdet_cable {
	ACCDET_NO_DEVICE = 0,
	ACCDET_HEADSET_MIC = 1,
	ACCDET_HEADSET_NO_MIC = 2,
};

struct mt6369_accdet_priv {
	struct device *dev;
	struct regmap *regmap;
	struct mutex lock;
	struct notifier_block fsa_nb;
	struct snd_soc_jack *jack;
	u32 mic_vol;
	u32 mic_mode;
	u32 plugout_debounce;
	bool usb_c_audio;
	enum mt6369_accdet_cable cable_type;
};

static struct mt6369_accdet_priv *g_accdet;

static void mt6369_accdet_update_state(struct mt6369_accdet_priv *priv,
				       bool attached)
{
	unsigned int con1 = 0, irq_val = 0;
	enum mt6369_accdet_cable new_type = ACCDET_NO_DEVICE;
	int report = 0;

	mutex_lock(&priv->lock);
	priv->usb_c_audio = attached;

	if (attached) {
		/* Enable ACCDET comparator/bias for analog USB-C headset detect */
		regmap_update_bits(priv->regmap, MT6369_ACCDET_CON2, BIT(2), BIT(2));
		regmap_update_bits(priv->regmap, MT6369_ACCDET_STATE_SWCTRL, 0x0f, 0x07);
		usleep_range(5000, 6000);
		regmap_read(priv->regmap, MT6369_ACCDET_CON1, &con1);
		regmap_read(priv->regmap, MT6369_ACCDET_IRQ, &irq_val);
		/*
		 * AB comparator bits in ACCDET_IRQ distinguish 3-pole vs 4-pole:
		 * default to 3-pole headphone unless mic-bias pull-down is detected.
		 */
		if ((irq_val & 0x0c) == 0x04) {
			new_type = ACCDET_HEADSET_MIC;
			report = SND_JACK_HEADSET;
		} else {
			new_type = ACCDET_HEADSET_NO_MIC;
			report = SND_JACK_HEADPHONE;
		}
	} else {
		regmap_update_bits(priv->regmap, MT6369_ACCDET_STATE_SWCTRL, 0x0f, 0x01);
		regmap_update_bits(priv->regmap, MT6369_ACCDET_CON2, BIT(2), 0);
		new_type = ACCDET_NO_DEVICE;
		report = 0;
	}

	priv->cable_type = new_type;
	if (priv->jack)
		snd_soc_jack_report(priv->jack, report, SND_JACK_HEADSET);

	dev_info(priv->dev,
		 "USB-C audio %s -> state=%d (CON1=0x%02x IRQ=0x%02x)\n",
		 attached ? "attached" : "detached", new_type, con1, irq_val);
	mutex_unlock(&priv->lock);
}

static int mt6369_accdet_fsa_notify(struct notifier_block *nb,
				    unsigned long event, void *data)
{
	struct mt6369_accdet_priv *priv =
		container_of(nb, struct mt6369_accdet_priv, fsa_nb);

	mt6369_accdet_update_state(priv, event == FSA4480_AUDIO_ATTACHED);
	return NOTIFY_OK;
}

int mt6369_accdet_init(struct snd_soc_card *card, struct snd_soc_jack *jack)
{
	struct mt6369_accdet_priv *priv = READ_ONCE(g_accdet);
	int ret;

	if (!priv)
		return -EPROBE_DEFER;

	ret = snd_soc_card_jack_new(card, "Headset Jack",
				    SND_JACK_HEADSET | SND_JACK_BTN_0 |
				    SND_JACK_BTN_1 | SND_JACK_BTN_2,
				    jack);
	if (ret)
		return ret;

	snd_jack_set_key(jack->jack, SND_JACK_BTN_0, KEY_PLAYPAUSE);
	snd_jack_set_key(jack->jack, SND_JACK_BTN_1, KEY_VOLUMEUP);
	snd_jack_set_key(jack->jack, SND_JACK_BTN_2, KEY_VOLUMEDOWN);

	mutex_lock(&priv->lock);
	priv->jack = jack;
	mutex_unlock(&priv->lock);

	mt6369_accdet_update_state(priv, fsa4480_is_audio_accessory_attached());
	return 0;
}
EXPORT_SYMBOL_GPL(mt6369_accdet_init);

void mt6369_accdet_deinit(struct snd_soc_jack *jack)
{
	struct mt6369_accdet_priv *priv = READ_ONCE(g_accdet);

	if (!priv)
		return;

	mutex_lock(&priv->lock);
	if (priv->jack == jack)
		priv->jack = NULL;
	mutex_unlock(&priv->lock);
}
EXPORT_SYMBOL_GPL(mt6369_accdet_deinit);

static ssize_t state_show(struct device *dev, struct device_attribute *attr,
			  char *buf)
{
	struct mt6369_accdet_priv *priv = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%d\n", priv->cable_type);
}
static DEVICE_ATTR_RO(state);

static ssize_t usb_c_audio_show(struct device *dev,
				struct device_attribute *attr, char *buf)
{
	struct mt6369_accdet_priv *priv = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%u\n", priv->usb_c_audio ? 1 : 0);
}
static DEVICE_ATTR_RO(usb_c_audio);

static ssize_t accdet_regs_show(struct device *dev,
				struct device_attribute *attr, char *buf)
{
	struct mt6369_accdet_priv *priv = dev_get_drvdata(dev);
	unsigned int c0 = 0, c1 = 0, c2 = 0, c3 = 0, c4 = 0, irq = 0, sw = 0;

	regmap_read(priv->regmap, MT6369_ACCDET_CON0, &c0);
	regmap_read(priv->regmap, MT6369_ACCDET_CON1, &c1);
	regmap_read(priv->regmap, MT6369_ACCDET_CON2, &c2);
	regmap_read(priv->regmap, MT6369_ACCDET_CON3, &c3);
	regmap_read(priv->regmap, MT6369_ACCDET_CON4, &c4);
	regmap_read(priv->regmap, MT6369_ACCDET_IRQ, &irq);
	regmap_read(priv->regmap, MT6369_ACCDET_STATE_SWCTRL, &sw);

	return sysfs_emit(buf,
			  "CON0=0x%02x CON1=0x%02x CON2=0x%02x CON3=0x%02x CON4=0x%02x IRQ=0x%02x SWCTRL=0x%02x\n",
			  c0, c1, c2, c3, c4, irq, sw);
}
static DEVICE_ATTR_RO(accdet_regs);

static struct attribute *mt6369_accdet_attrs[] = {
	&dev_attr_state.attr,
	&dev_attr_usb_c_audio.attr,
	&dev_attr_accdet_regs.attr,
	NULL,
};
ATTRIBUTE_GROUPS(mt6369_accdet);

static void mt6369_accdet_hw_init(struct mt6369_accdet_priv *priv)
{
	u32 mode_set[15] = { 0x500, 0x500, 0x1, 0x1f0, 0x800, 0x800, 0x20, 0x44 };

	of_property_read_u32_array(priv->dev->of_node, "headset-mode-setting",
				   mode_set, ARRAY_SIZE(mode_set));

	/* Reset ACCDET digital block (matching stock accdet_init_once) */
	regmap_update_bits(priv->regmap, MT6369_AUD_TOP_RST_CON0, BIT(1), BIT(1));
	regmap_update_bits(priv->regmap, MT6369_AUD_TOP_RST_CON0, BIT(1), 0);

	/* Program debounce timers from DT headset-mode-setting */
	regmap_write(priv->regmap, MT6369_ACCDET_DEB0_L, mode_set[3] & 0xff);
	regmap_write(priv->regmap, MT6369_ACCDET_DEB0_H, (mode_set[3] >> 8) & 0xff);
	regmap_write(priv->regmap, MT6369_ACCDET_DEB1_L, mode_set[4] & 0xff);
	regmap_write(priv->regmap, MT6369_ACCDET_DEB1_H, (mode_set[4] >> 8) & 0xff);
	regmap_write(priv->regmap, MT6369_ACCDET_DEB3_L, mode_set[5] & 0xff);
	regmap_write(priv->regmap, MT6369_ACCDET_DEB3_H, (mode_set[5] >> 8) & 0xff);

	/* Safe idle defaults until USB-C audio accessory attaches */
	regmap_write(priv->regmap, MT6369_ACCDET_CON4, 0x07);
	regmap_write(priv->regmap, MT6369_ACCDET_EINT0_CTL, 0x00);
	regmap_write(priv->regmap, MT6369_ACCDET_STATE_SWCTRL, 0x01);
	regmap_write(priv->regmap, MT6369_ACCDET_CON2, 0x00);
}

static int mt6369_accdet_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct mt6369_accdet_priv *priv;
	unsigned int con4 = 0, swctrl = 0;

	priv = devm_kzalloc(dev, sizeof(*priv), GFP_KERNEL);
	if (!priv)
		return -ENOMEM;

	priv->regmap = dev_get_regmap(dev->parent, NULL);
	if (!priv->regmap)
		return dev_err_probe(dev, -ENODEV,
				     "failed to get parent MT6369 SPMI regmap\n");

	priv->dev = dev;
	mutex_init(&priv->lock);
	priv->mic_vol = 7;
	priv->mic_mode = 1;
	priv->plugout_debounce = 1;
	of_property_read_u32(dev->of_node, "accdet-mic-vol", &priv->mic_vol);
	of_property_read_u32(dev->of_node, "accdet-mic-mode", &priv->mic_mode);
	of_property_read_u32(dev->of_node, "accdet-plugout-debounce",
			     &priv->plugout_debounce);

	mt6369_accdet_hw_init(priv);
	regmap_read(priv->regmap, MT6369_ACCDET_CON4, &con4);
	regmap_read(priv->regmap, MT6369_ACCDET_STATE_SWCTRL, &swctrl);

	priv->fsa_nb.notifier_call = mt6369_accdet_fsa_notify;
	fsa4480_register_audio_notifier(&priv->fsa_nb);

	platform_set_drvdata(pdev, priv);
	WRITE_ONCE(g_accdet, priv);

	mt6369_accdet_update_state(priv, fsa4480_is_audio_accessory_attached());

	dev_info(dev,
		 "MT6369 ACCDET ready (mic_vol=%u mic_mode=%u CON4=0x%02x SWCTRL=0x%02x state=%d)\n",
		 priv->mic_vol, priv->mic_mode, con4, swctrl, priv->cable_type);
	return 0;
}

static void mt6369_accdet_remove(struct platform_device *pdev)
{
	struct mt6369_accdet_priv *priv = platform_get_drvdata(pdev);

	fsa4480_unregister_audio_notifier(&priv->fsa_nb);
	if (READ_ONCE(g_accdet) == priv)
		WRITE_ONCE(g_accdet, NULL);
}

static const struct of_device_id mt6369_accdet_of_match[] = {
	{ .compatible = "mediatek,mt6369-accdet" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, mt6369_accdet_of_match);

static struct platform_driver mt6369_accdet_driver = {
	.driver = {
		.name = "mt6369-accdet",
		.of_match_table = mt6369_accdet_of_match,
		.dev_groups = mt6369_accdet_groups,
	},
	.probe = mt6369_accdet_probe,
	.remove = mt6369_accdet_remove,
};
module_platform_driver(mt6369_accdet_driver);

MODULE_DESCRIPTION("MediaTek MT6369 PMIC ACCDET USB-C analog headset driver");
MODULE_LICENSE("GPL");
