// SPDX-License-Identifier: GPL-2.0
/*
 * mt6855-mt6369.c  --  MT6855 ALSA SoC machine driver (AW88395 + MT6369)
 *
 * Binds to the stock /soc/sound node ("mediatek,mt6855-mt6369-sound").
 * DAI link names ("Playback_1..3", "Capture_1..2", "I2S3", "I2S0",
 * "Primary Codec"), I2S3 32-bit slot fixup + 128*Fs MCLK, MTKAIF protocol 2
 * phase calibration, and MT6369 ACCDET jack binding match stock
 * mt6855-mt6369.ko on Cubot KingKong 11.
 */

#include <linux/delay.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <linux/regmap.h>
#include <sound/jack.h>
#include <sound/pcm_params.h>
#include <sound/soc.h>

#include "../common/mtk-afe-platform-driver.h"
#include "../../codecs/mt6369.h"
#include "../../codecs/mt6369-accdet.h"
#include "mt6855-afe-common.h"

#define MTKAIF_CALIB_MAX_PHASE		16

struct mt6855_mt6369_priv {
	struct snd_soc_jack headset_jack;
};

static int mt6855_i2s_hw_params_fixup(struct snd_soc_pcm_runtime *rtd,
				      struct snd_pcm_hw_params *params)
{
	struct snd_mask *fmt = hw_param_mask(params, SNDRV_PCM_HW_PARAM_FORMAT);

	/*
	 * Match AW88395 ACF I2SCTRL (0x0ce8: 32-bit slots / 64*Fs BCLK) and
	 * stock mt6855_i2s_hw_params_fixup().
	 */
	snd_mask_none(fmt);
	snd_mask_set_format(fmt, SNDRV_PCM_FORMAT_S32_LE);

	return 0;
}

static int mt6855_i2s_hw_params(struct snd_pcm_substream *substream,
				struct snd_pcm_hw_params *params)
{
	struct snd_soc_pcm_runtime *rtd = snd_soc_substream_to_rtd(substream);
	struct snd_soc_dai *cpu_dai = snd_soc_rtd_to_cpu(rtd, 0);
	unsigned int rate = params_rate(params);
	unsigned int mclk_rate = rate * 128;

	return snd_soc_dai_set_sysclk(cpu_dai, 0, mclk_rate, SND_SOC_CLOCK_OUT);
}

static const struct snd_soc_ops mt6855_i2s_ops = {
	.hw_params = mt6855_i2s_hw_params,
};

static void mt6855_mt6369_mtkaif_calibration(struct snd_soc_pcm_runtime *rtd)
{
	struct snd_soc_component *cmpnt_afe =
		snd_soc_rtdcom_lookup(rtd, AFE_PCM_NAME);
	struct snd_soc_component *cmpnt_codec =
		snd_soc_rtd_to_codec(rtd, 0)->component;
	struct mtk_base_afe *afe;
	struct mt6855_afe_private *afe_priv;
	int phase, phase_miso0 = 0, phase_miso1 = 0;
	int cycle_miso0 = 0, cycle_miso1 = 0;
	int miso0_valid_cnt = 0, miso1_valid_cnt = 0;
	int miso0_first = -1, miso1_first = -1;
	int ret;

	if (!cmpnt_afe || !cmpnt_codec)
		return;

	afe = snd_soc_component_get_drvdata(cmpnt_afe);
	afe_priv = afe->platform_priv;

	mt6369_set_mtkaif_protocol(cmpnt_codec, MT6369_MTKAIF_PROTOCOL_2_CLK_P2);
	afe_priv->mtkaif_protocol = MT6369_MTKAIF_PROTOCOL_2_CLK_P2;

	ret = pm_runtime_resume_and_get(afe->dev);
	if (ret) {
		dev_warn(rtd->card->dev, "MTKAIF calib pm_runtime_get failed: %d\n",
			 ret);
		return;
	}

	mt6855_afe_gpio_select(afe, MT6855_AFE_GPIO_CLK_MOSI_ON);
	mt6855_afe_gpio_select(afe, MT6855_AFE_GPIO_DAT_MOSI_ON);
	mt6855_afe_gpio_select(afe, MT6855_AFE_GPIO_DAT_MISO0_ON);
	mt6855_afe_gpio_select(afe, MT6855_AFE_GPIO_DAT_MISO1_ON);

	mt6369_mtkaif_calibration_enable(cmpnt_codec);

	regmap_update_bits(afe->regmap, AFE_AUD_PAD_TOP, 0xff, 0xb8);
	regmap_update_bits(afe->regmap, AFE_AUD_PAD_TOP, 0xff, 0xb9);
	regmap_update_bits(afe->regmap, AFE_ADDA_MTKAIF_SYNCWORD_CFG, 0xffff, 0x0004);

	for (phase = 0; phase < MTKAIF_CALIB_MAX_PHASE; phase++) {
		unsigned int mon0 = 0;

		regmap_update_bits(afe->regmap, AFE_ADDA_MTKAIF_SYNCWORD_CFG,
				   BIT(0), 0);
		mt6369_set_mtkaif_calibration_phase(cmpnt_codec, phase, phase, 0);
		regmap_update_bits(afe->regmap, AFE_ADDA_MTKAIF_SYNCWORD_CFG,
				   BIT(0), BIT(0));
		usleep_range(200, 250);
		regmap_read(afe->regmap, AFE_ADDA_MTKAIF_MON0, &mon0);

		if (mon0 & BIT(28)) {
			if (miso0_first < 0)
				miso0_first = phase;
			miso0_valid_cnt++;
			if (miso0_valid_cnt == 1)
				cycle_miso0 = mon0 & 0xf;
		}
		if (mon0 & BIT(29)) {
			if (miso1_first < 0)
				miso1_first = phase;
			miso1_valid_cnt++;
			if (miso1_valid_cnt == 1)
				cycle_miso1 = (mon0 >> 4) & 0xf;
		}
	}

	if (miso0_valid_cnt > 0)
		phase_miso0 = miso0_first + miso0_valid_cnt / 2;
	if (miso1_valid_cnt > 0)
		phase_miso1 = miso1_first + miso1_valid_cnt / 2;

	mt6369_set_mtkaif_calibration_phase(cmpnt_codec,
					    phase_miso0, phase_miso1, 0);

	regmap_update_bits(afe->regmap, AFE_AUD_PAD_TOP, 0xff, 0xb8);
	mt6369_mtkaif_calibration_disable(cmpnt_codec);

	mt6855_afe_gpio_select(afe, MT6855_AFE_GPIO_DAT_MISO1_OFF);
	mt6855_afe_gpio_select(afe, MT6855_AFE_GPIO_DAT_MISO0_OFF);
	mt6855_afe_gpio_select(afe, MT6855_AFE_GPIO_DAT_MOSI_OFF);
	mt6855_afe_gpio_select(afe, MT6855_AFE_GPIO_CLK_MOSI_OFF);

	pm_runtime_put_sync(afe->dev);

	afe_priv->mtkaif_chosen_phase[MT6855_MTKAIF_MISO_0] = phase_miso0;
	afe_priv->mtkaif_chosen_phase[MT6855_MTKAIF_MISO_1] = phase_miso1;
	afe_priv->mtkaif_phase_cycle[MT6855_MTKAIF_MISO_0] = cycle_miso0;
	afe_priv->mtkaif_phase_cycle[MT6855_MTKAIF_MISO_1] = cycle_miso1;
	afe_priv->mtkaif_calibration_ok = (miso0_valid_cnt > 0 || miso1_valid_cnt > 0);

	dev_info(rtd->card->dev,
		 "MTKAIF calibration %s: phase[0/1]=%d/%d cycle[0/1]=%d/%d valid=%d/%d\n",
		 afe_priv->mtkaif_calibration_ok ? "OK" : "fallback",
		 phase_miso0, phase_miso1, cycle_miso0, cycle_miso1,
		 miso0_valid_cnt, miso1_valid_cnt);
}

static int mt6855_mt6369_primary_init(struct snd_soc_pcm_runtime *rtd)
{
	struct mt6855_mt6369_priv *priv = snd_soc_card_get_drvdata(rtd->card);
	int ret;

	mt6855_mt6369_mtkaif_calibration(rtd);

	ret = mt6369_accdet_init(rtd->card, &priv->headset_jack);
	if (ret == -EPROBE_DEFER)
		return ret;
	if (ret)
		dev_warn(rtd->card->dev, "mt6369_accdet_init failed: %d\n", ret);

	return 0;
}

SND_SOC_DAILINK_DEFS(playback1,
	DAILINK_COMP_ARRAY(COMP_CPU("DL1")),
	DAILINK_COMP_ARRAY(COMP_DUMMY()),
	DAILINK_COMP_ARRAY(COMP_EMPTY()));

SND_SOC_DAILINK_DEFS(playback2,
	DAILINK_COMP_ARRAY(COMP_CPU("DL2")),
	DAILINK_COMP_ARRAY(COMP_DUMMY()),
	DAILINK_COMP_ARRAY(COMP_EMPTY()));

SND_SOC_DAILINK_DEFS(playback3,
	DAILINK_COMP_ARRAY(COMP_CPU("DL3")),
	DAILINK_COMP_ARRAY(COMP_DUMMY()),
	DAILINK_COMP_ARRAY(COMP_EMPTY()));

SND_SOC_DAILINK_DEFS(capture1,
	DAILINK_COMP_ARRAY(COMP_CPU("UL1")),
	DAILINK_COMP_ARRAY(COMP_DUMMY()),
	DAILINK_COMP_ARRAY(COMP_EMPTY()));

SND_SOC_DAILINK_DEFS(capture2,
	DAILINK_COMP_ARRAY(COMP_CPU("UL2")),
	DAILINK_COMP_ARRAY(COMP_DUMMY()),
	DAILINK_COMP_ARRAY(COMP_EMPTY()));

SND_SOC_DAILINK_DEFS(i2s3,
	DAILINK_COMP_ARRAY(COMP_CPU("I2S3")),
	DAILINK_COMP_ARRAY(COMP_CODEC(NULL, "aw88395-aif")),
	DAILINK_COMP_ARRAY(COMP_EMPTY()));

SND_SOC_DAILINK_DEFS(i2s0,
	DAILINK_COMP_ARRAY(COMP_CPU("I2S0")),
	DAILINK_COMP_ARRAY(COMP_DUMMY()),
	DAILINK_COMP_ARRAY(COMP_EMPTY()));

SND_SOC_DAILINK_DEFS(primary_codec,
	DAILINK_COMP_ARRAY(COMP_CPU("ADDA")),
	DAILINK_COMP_ARRAY(COMP_CODEC("mt6369-sound", "mt6369-snd-codec-aif1")),
	DAILINK_COMP_ARRAY(COMP_EMPTY()));

static struct snd_soc_dai_link mt6855_mt6369_dai_links[] = {
	/* Front-End DAI links (stock names) */
	{
		.name = "Playback_1",
		.stream_name = "Playback_1",
		.trigger = { SND_SOC_DPCM_TRIGGER_POST,
			     SND_SOC_DPCM_TRIGGER_POST },
		.dynamic = 1,
		.playback_only = 1,
		SND_SOC_DAILINK_REG(playback1),
	},
	{
		.name = "Playback_2",
		.stream_name = "Playback_2",
		.trigger = { SND_SOC_DPCM_TRIGGER_POST,
			     SND_SOC_DPCM_TRIGGER_POST },
		.dynamic = 1,
		.playback_only = 1,
		SND_SOC_DAILINK_REG(playback2),
	},
	{
		.name = "Playback_3",
		.stream_name = "Playback_3",
		.trigger = { SND_SOC_DPCM_TRIGGER_POST,
			     SND_SOC_DPCM_TRIGGER_POST },
		.dynamic = 1,
		.playback_only = 1,
		SND_SOC_DAILINK_REG(playback3),
	},
	{
		.name = "Capture_1",
		.stream_name = "Capture_1",
		.trigger = { SND_SOC_DPCM_TRIGGER_POST,
			     SND_SOC_DPCM_TRIGGER_POST },
		.dynamic = 1,
		.capture_only = 1,
		SND_SOC_DAILINK_REG(capture1),
	},
	{
		.name = "Capture_2",
		.stream_name = "Capture_2",
		.trigger = { SND_SOC_DPCM_TRIGGER_POST,
			     SND_SOC_DPCM_TRIGGER_POST },
		.dynamic = 1,
		.capture_only = 1,
		SND_SOC_DAILINK_REG(capture2),
	},
	/* Back-End DAI links (stock names) */
	{
		.name = "I2S3",
		.no_pcm = 1,
		.playback_only = 1,
		.dai_fmt = SND_SOC_DAIFMT_I2S |
			   SND_SOC_DAIFMT_NB_NF |
			   SND_SOC_DAIFMT_CBC_CFC,
		.be_hw_params_fixup = mt6855_i2s_hw_params_fixup,
		.ops = &mt6855_i2s_ops,
		SND_SOC_DAILINK_REG(i2s3),
	},
	{
		.name = "I2S0",
		.no_pcm = 1,
		.capture_only = 1,
		.dai_fmt = SND_SOC_DAIFMT_I2S |
			   SND_SOC_DAIFMT_NB_NF |
			   SND_SOC_DAIFMT_CBC_CFC,
		.be_hw_params_fixup = mt6855_i2s_hw_params_fixup,
		.ops = &mt6855_i2s_ops,
		SND_SOC_DAILINK_REG(i2s0),
	},
	{
		.name = "Primary Codec",
		.no_pcm = 1,
		.init = mt6855_mt6369_primary_init,
		SND_SOC_DAILINK_REG(primary_codec),
	},
};

static const struct snd_soc_dapm_widget mt6855_mt6369_widgets[] = {
	SND_SOC_DAPM_SPK("Earpiece", NULL),
	SND_SOC_DAPM_HP("Headphone", NULL),
	SND_SOC_DAPM_MIC("Main Mic", NULL),
	SND_SOC_DAPM_MIC("Headset Mic", NULL),
	SND_SOC_DAPM_MIC("Sub Mic", NULL),
};

static const struct snd_soc_dapm_route mt6855_mt6369_routes[] = {
	{"Earpiece", NULL, "EARPIECE"},
	{"Headphone", NULL, "HEADPHONE"},
	{"AIN0", NULL, "Main Mic"},
	{"AIN1", NULL, "Headset Mic"},
	{"AIN2", NULL, "Sub Mic"},
};

static struct snd_soc_card mt6855_mt6369_card = {
	.name = "mt6855-mt6369",
	.owner = THIS_MODULE,
	.dai_link = mt6855_mt6369_dai_links,
	.num_links = ARRAY_SIZE(mt6855_mt6369_dai_links),
	.dapm_widgets = mt6855_mt6369_widgets,
	.num_dapm_widgets = ARRAY_SIZE(mt6855_mt6369_widgets),
	.dapm_routes = mt6855_mt6369_routes,
	.num_dapm_routes = ARRAY_SIZE(mt6855_mt6369_routes),
};

static int mt6855_mt6369_dev_probe(struct platform_device *pdev)
{
	struct snd_soc_card *card = &mt6855_mt6369_card;
	struct device *dev = &pdev->dev;
	struct mt6855_mt6369_priv *priv;
	struct device_node *platform_node;
	struct device_node *spk_subnode, *spk_codec_node = NULL;
	struct device_node *pmic_codec_node;
	struct snd_soc_dai_link *dai_link;
	int i, ret;

	priv = devm_kzalloc(dev, sizeof(*priv), GFP_KERNEL);
	if (!priv)
		return -ENOMEM;

	card->dev = dev;
	snd_soc_card_set_drvdata(card, priv);

	platform_node = of_parse_phandle(dev->of_node, "mediatek,platform", 0);
	if (!platform_node)
		return dev_err_probe(dev, -EINVAL,
				     "missing mediatek,platform phandle\n");

	spk_subnode = of_get_child_by_name(dev->of_node,
					   "mediatek,speaker-codec");
	if (spk_subnode) {
		spk_codec_node = of_parse_phandle(spk_subnode, "sound-dai", 0);
		of_node_put(spk_subnode);
	}
	if (!spk_codec_node) {
		of_node_put(platform_node);
		return dev_err_probe(dev, -EINVAL,
				     "missing mediatek,speaker-codec sound-dai\n");
	}

	pmic_codec_node = of_find_compatible_node(NULL, NULL,
						  "mediatek,mt6369-sound");

	for_each_card_prelinks(card, i, dai_link) {
		if (dai_link->platforms && !dai_link->platforms->name)
			dai_link->platforms->of_node = platform_node;

		if (strcmp(dai_link->name, "I2S3") == 0)
			dai_link->codecs->of_node = spk_codec_node;

		if (strcmp(dai_link->name, "Primary Codec") == 0 &&
		    pmic_codec_node) {
			dai_link->codecs->name = NULL;
			dai_link->codecs->of_node = pmic_codec_node;
		}
	}

	ret = devm_snd_soc_register_card(dev, card);
	of_node_put(pmic_codec_node);
	of_node_put(spk_codec_node);
	of_node_put(platform_node);
	if (ret)
		return dev_err_probe(dev, ret,
				     "devm_snd_soc_register_card failed\n");

	dev_info(dev, "MT6855 audio card registered (%d links)\n",
		 card->num_links);
	return 0;
}

static const struct of_device_id mt6855_mt6369_dt_match[] = {
	{ .compatible = "mediatek,mt6855-mt6369-sound" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, mt6855_mt6369_dt_match);

static struct platform_driver mt6855_mt6369_driver = {
	.driver = {
		.name = "mt6855-mt6369",
		.of_match_table = mt6855_mt6369_dt_match,
		.pm = &snd_soc_pm_ops,
	},
	.probe = mt6855_mt6369_dev_probe,
};

module_platform_driver(mt6855_mt6369_driver);

MODULE_DESCRIPTION("MediaTek MT6855 ALSA SoC machine driver");
MODULE_LICENSE("GPL");
