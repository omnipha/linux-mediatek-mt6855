// SPDX-License-Identifier: GPL-2.0
/*
 * mt6855-mt6369.c  --  MT6855 ALSA SoC machine driver (speaker I2S3/AW88395)
 *
 * Binds to the stock /soc/sound node ("mediatek,mt6855-mt6369-sound").
 * DAI link names ("Playback_1", "Playback_2", "Playback_3", "Capture_1",
 * "Capture_2", "I2S3", "I2S0") and the I2S3 32-bit slot fixup + 128*Fs MCLK
 * match stock mt6855-mt6369.ko on Cubot KingKong 11.
 */

#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <sound/pcm_params.h>
#include <sound/soc.h>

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
};

static struct snd_soc_card mt6855_mt6369_card = {
	.name = "mt6855-mt6369",
	.owner = THIS_MODULE,
	.dai_link = mt6855_mt6369_dai_links,
	.num_links = ARRAY_SIZE(mt6855_mt6369_dai_links),
};

static int mt6855_mt6369_dev_probe(struct platform_device *pdev)
{
	struct snd_soc_card *card = &mt6855_mt6369_card;
	struct device *dev = &pdev->dev;
	struct device_node *platform_node;
	struct device_node *spk_subnode, *spk_codec_node = NULL;
	struct snd_soc_dai_link *dai_link;
	int i, ret;

	card->dev = dev;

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

	for_each_card_prelinks(card, i, dai_link) {
		if (dai_link->platforms && !dai_link->platforms->name)
			dai_link->platforms->of_node = platform_node;

		if (strcmp(dai_link->name, "I2S3") == 0)
			dai_link->codecs->of_node = spk_codec_node;
	}

	ret = devm_snd_soc_register_card(dev, card);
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
