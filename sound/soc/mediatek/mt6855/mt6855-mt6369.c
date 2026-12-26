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

#include <linux/cleanup.h>
#include <linux/delay.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/notifier.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <linux/regmap.h>
#include <linux/workqueue.h>
#include <sound/jack.h>
#include <sound/pcm_params.h>
#include <sound/soc.h>

#include "../common/mtk-afe-platform-driver.h"
#include "../../codecs/mt6369.h"
#include "../../codecs/mt6369-accdet.h"
#include "mt6855-afe-common.h"

#define MTKAIF_CALIB_MAX_PHASE		42
#define MT6855_SPK_FALLBACK_DELAY_MS	3000
#define MT6855_SPK_REBIND_DELAY_MS	50

struct mt6855_mt6369_priv {
	struct snd_soc_jack headset_jack;
	struct snd_soc_card *card;
	struct snd_soc_dai_link *i2s3_link;
	struct snd_soc_dai_link_component spk_codecs[1];
	struct device_node *platform_node;
	struct device_node *pmic_codec_node;
	struct device_node *spk_codec_node;
	struct mutex state_lock;
	struct delayed_work fallback_work;
	struct delayed_work rebind_work;
	struct notifier_block i2c_nb;
	bool i2c_nb_registered;
	bool card_registered;
	bool using_dummy_spk;
	bool removing;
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
	int phase, chosen_phase_0 = -1, chosen_phase_1 = -1;
	int cycle_0 = -1, cycle_1 = -1;
	int prev_cycle_0 = -1, prev_cycle_1 = -1;
	int phase_cycle_0 = 0, phase_cycle_1 = 0;
	bool calib_ok = true;
	int ret;

	if (!cmpnt_afe || !cmpnt_codec)
		return;

	afe = snd_soc_component_get_drvdata(cmpnt_afe);
	afe_priv = afe->platform_priv;

	mt6369_set_mtkaif_protocol(cmpnt_codec, MT6369_MTKAIF_PROTOCOL_2_CLK_P2);
	afe_priv->mtkaif_protocol = MT6369_MTKAIF_PROTOCOL_2_CLK_P2;

	if (!afe_priv->topckgen) {
		dev_warn(rtd->card->dev,
			 "MTKAIF calibration skipped: topckgen syscon unavailable\n");
		return;
	}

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

	/* Enable protocol 2 + RX FIFO in AFE_AUD_PAD_TOP */
	regmap_update_bits(afe->regmap, AFE_AUD_PAD_TOP, 0xff, 0xb8);
	regmap_update_bits(afe->regmap, AFE_AUD_PAD_TOP, 0xff, 0xb9);

	/* Set test type to synchronizer pulse in topckgen (0x10000000 + 0x32c) */
	regmap_update_bits(afe_priv->topckgen, CKSYS_AUD_TOP_CFG, 0xffff, 0x0004);

	for (phase = 0; phase <= MTKAIF_CALIB_MAX_PHASE && calib_ok; phase++) {
		unsigned int monitor = 0;
		int test_done_0 = 0, test_done_1 = 0;
		int counter = 0;

		mt6369_set_mtkaif_calibration_phase(cmpnt_codec,
						    phase, phase, 0);
		regmap_update_bits(afe_priv->topckgen,
				   CKSYS_AUD_TOP_CFG, BIT(0), BIT(0));

		cycle_0 = -1;
		cycle_1 = -1;
		while (!test_done_0 || !test_done_1) {
			regmap_read(afe_priv->topckgen,
				    CKSYS_AUD_TOP_MON, &monitor);

			if (!test_done_0)
				test_done_0 = (monitor >> 28) & 0x1;
			if (!test_done_1)
				test_done_1 = (monitor >> 29) & 0x1;

			if (test_done_0)
				cycle_0 = monitor & 0xf;
			if (test_done_1)
				cycle_1 = (monitor >> 4) & 0xf;

			if (++counter > 10000) {
				dev_warn(rtd->card->dev,
					 "MTKAIF calib timeout at phase %d (cycle %d/%d mon=0x%08x)\n",
					 phase, cycle_0, cycle_1, monitor);
				calib_ok = false;
				break;
			}
		}

		if (phase == 0) {
			prev_cycle_0 = cycle_0;
			prev_cycle_1 = cycle_1;
		}

		if (cycle_0 != prev_cycle_0 && chosen_phase_0 < 0) {
			chosen_phase_0 = phase - 1;
			phase_cycle_0 = prev_cycle_0;
		}
		if (cycle_1 != prev_cycle_1 && chosen_phase_1 < 0) {
			chosen_phase_1 = phase - 1;
			phase_cycle_1 = prev_cycle_1;
		}

		regmap_update_bits(afe_priv->topckgen,
				   CKSYS_AUD_TOP_CFG, BIT(0), 0);

		if (chosen_phase_0 >= 0 && chosen_phase_1 >= 0)
			break;
	}

	if (chosen_phase_0 < 0) {
		chosen_phase_0 = 0;
		calib_ok = false;
	}
	if (chosen_phase_1 < 0) {
		chosen_phase_1 = 0;
		calib_ok = false;
	}

	mt6369_set_mtkaif_calibration_phase(cmpnt_codec,
					    chosen_phase_0, chosen_phase_1, 0);

	regmap_update_bits(afe->regmap, AFE_AUD_PAD_TOP, 0xff, 0xb8);
	mt6369_mtkaif_calibration_disable(cmpnt_codec);

	pm_runtime_put_sync(afe->dev);

	afe_priv->mtkaif_chosen_phase[MT6855_MTKAIF_MISO_0] = chosen_phase_0;
	afe_priv->mtkaif_chosen_phase[MT6855_MTKAIF_MISO_1] = chosen_phase_1;
	afe_priv->mtkaif_phase_cycle[MT6855_MTKAIF_MISO_0] = phase_cycle_0;
	afe_priv->mtkaif_phase_cycle[MT6855_MTKAIF_MISO_1] = phase_cycle_1;
	afe_priv->mtkaif_calibration_ok = calib_ok;
	afe_priv->mtkaif_dmic = of_property_read_bool(rtd->card->dev->of_node,
						      "mediatek,mtkaif-dmic");

	dev_info(rtd->card->dev,
		 "MTKAIF calibration %s: phase[0/1]=%d/%d cycle[0/1]=%d/%d\n",
		 afe_priv->mtkaif_calibration_ok ? "OK" : "fallback",
		 chosen_phase_0, chosen_phase_1,
		 phase_cycle_0, phase_cycle_1);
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

SND_SOC_DAILINK_DEFS(hostless_speech,
	DAILINK_COMP_ARRAY(COMP_CPU("Hostless Speech DAI")),
	DAILINK_COMP_ARRAY(COMP_DUMMY()),
	DAILINK_COMP_ARRAY(COMP_PLATFORM("mt6855-hostless-pcm")));

SND_SOC_DAILINK_DEFS(pcm2,
	DAILINK_COMP_ARRAY(COMP_CPU("PCM 2")),
	DAILINK_COMP_ARRAY(COMP_DUMMY()),
	DAILINK_COMP_ARRAY(COMP_EMPTY()));

SND_SOC_DAILINK_DEFS(capture_mono1,
	DAILINK_COMP_ARRAY(COMP_CPU("UL_MONO_1")),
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
	{
		.name = "Hostless_Speech",
		.stream_name = "Hostless_Speech",
		.trigger = { SND_SOC_DPCM_TRIGGER_POST,
			     SND_SOC_DPCM_TRIGGER_POST },
		.dynamic = 1,
		SND_SOC_DAILINK_REG(hostless_speech),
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
	{
		.name = "PCM 2",
		.no_pcm = 1,
		SND_SOC_DAILINK_REG(pcm2),
	},
	/* Appended after Hostless_Speech so hw:0,0..5 keep stable indices. */
	{
		.name = "Capture_Mono_1",
		.stream_name = "Capture_Mono_1",
		.trigger = { SND_SOC_DPCM_TRIGGER_POST,
			     SND_SOC_DPCM_TRIGGER_POST },
		.dynamic = 1,
		.capture_only = 1,
		SND_SOC_DAILINK_REG(capture_mono1),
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

static int mt6855_mt6369_card_remove(struct snd_soc_card *card)
{
	struct mt6855_mt6369_priv *priv = snd_soc_card_get_drvdata(card);

	mt6369_accdet_deinit(&priv->headset_jack);
	return 0;
}

static struct snd_soc_card mt6855_mt6369_card = {
	.name = "mt6855-mt6369",
	.owner = THIS_MODULE,
	.remove = mt6855_mt6369_card_remove,
	.dai_link = mt6855_mt6369_dai_links,
	.num_links = ARRAY_SIZE(mt6855_mt6369_dai_links),
	.dapm_widgets = mt6855_mt6369_widgets,
	.num_dapm_widgets = ARRAY_SIZE(mt6855_mt6369_widgets),
	.dapm_routes = mt6855_mt6369_routes,
	.num_dapm_routes = ARRAY_SIZE(mt6855_mt6369_routes),
};

static void mt6855_mt6369_set_i2s3_dummy(struct mt6855_mt6369_priv *priv,
					 bool use_dummy)
{
	if (use_dummy) {
		priv->i2s3_link->codecs = &snd_soc_dummy_dlc;
		priv->i2s3_link->num_codecs = 1;
	} else {
		priv->i2s3_link->codecs = priv->spk_codecs;
		priv->i2s3_link->num_codecs = 1;
	}
	WRITE_ONCE(priv->using_dummy_spk, use_dummy);
}

static bool mt6855_mt6369_is_spk_dai_ready(struct mt6855_mt6369_priv *priv)
{
	return snd_soc_find_dai_with_mutex(&priv->spk_codecs[0]) != NULL;
}

static void mt6855_mt6369_fallback_work(struct work_struct *work)
{
	struct mt6855_mt6369_priv *priv =
		container_of(work, struct mt6855_mt6369_priv, fallback_work.work);
	int ret;

	guard(mutex)(&priv->state_lock);
	if (priv->removing || !priv->card_registered || priv->using_dummy_spk)
		return;
	if (snd_soc_card_is_instantiated(priv->card))
		return;
	if (mt6855_mt6369_is_spk_dai_ready(priv))
		return;

	dev_warn(priv->card->dev,
		 "I2S3 speaker codec (%pOF) missing after %u ms; falling back to snd-soc-dummy\n",
		 priv->spk_codec_node, MT6855_SPK_FALLBACK_DELAY_MS);

	snd_soc_unregister_card(priv->card);
	priv->card_registered = false;
	mt6855_mt6369_set_i2s3_dummy(priv, true);

	ret = snd_soc_register_card(priv->card);
	if (ret) {
		dev_err(priv->card->dev,
			"degraded card registration failed: %d\n", ret);
		return;
	}
	priv->card_registered = true;

	if (snd_soc_card_is_instantiated(priv->card))
		dev_warn(priv->card->dev,
			 "MT6855 audio card registered in degraded mode (%d links, speaker codec dummy)\n",
			 priv->card->num_links);
	else
		dev_info(priv->card->dev,
			 "MT6855 audio card still deferred in degraded mode\n");
}

static void mt6855_mt6369_rebind_work(struct work_struct *work)
{
	struct mt6855_mt6369_priv *priv =
		container_of(work, struct mt6855_mt6369_priv, rebind_work.work);
	int ret;

	guard(mutex)(&priv->state_lock);
	if (priv->removing || !priv->card_registered || !priv->using_dummy_spk)
		return;
	if (!mt6855_mt6369_is_spk_dai_ready(priv))
		return;

	dev_info(priv->card->dev,
		 "I2S3 speaker codec (%pOF) appeared; rebinding card\n",
		 priv->spk_codec_node);

	snd_soc_unregister_card(priv->card);
	priv->card_registered = false;
	mt6855_mt6369_set_i2s3_dummy(priv, false);

	ret = snd_soc_register_card(priv->card);
	if (ret || !snd_soc_card_is_instantiated(priv->card)) {
		dev_warn(priv->card->dev,
			 "speaker codec rebind did not instantiate (ret=%d); restoring dummy fallback\n",
			 ret);
		if (!ret)
			snd_soc_unregister_card(priv->card);
		mt6855_mt6369_set_i2s3_dummy(priv, true);
		ret = snd_soc_register_card(priv->card);
		if (ret) {
			dev_err(priv->card->dev,
				"failed to restore degraded card: %d\n", ret);
			return;
		}
	}
	priv->card_registered = true;

	if (snd_soc_card_is_instantiated(priv->card))
		dev_info(priv->card->dev,
			 "MT6855 audio card registered (%d links)\n",
			 priv->card->num_links);
}

static int mt6855_mt6369_i2c_notify(struct notifier_block *nb,
				    unsigned long action, void *data)
{
	struct mt6855_mt6369_priv *priv =
		container_of(nb, struct mt6855_mt6369_priv, i2c_nb);
	struct device *dev = data;

	if (!dev || dev_of_node(dev) != priv->spk_codec_node)
		return NOTIFY_DONE;

	if (READ_ONCE(priv->removing))
		return NOTIFY_DONE;

	switch (action) {
	case BUS_NOTIFY_BOUND_DRIVER:
		cancel_delayed_work(&priv->fallback_work);
		if (!READ_ONCE(priv->using_dummy_spk))
			return NOTIFY_DONE;
		schedule_delayed_work(&priv->rebind_work,
				      msecs_to_jiffies(MT6855_SPK_REBIND_DELAY_MS));
		return NOTIFY_OK;
	case BUS_NOTIFY_UNBOUND_DRIVER:
	case BUS_NOTIFY_REMOVED_DEVICE:
		cancel_delayed_work(&priv->rebind_work);
		if (READ_ONCE(priv->using_dummy_spk))
			return NOTIFY_DONE;
		schedule_delayed_work(&priv->fallback_work,
				      msecs_to_jiffies(MT6855_SPK_FALLBACK_DELAY_MS));
		return NOTIFY_OK;
	default:
		return NOTIFY_DONE;
	}
}

static void mt6855_mt6369_put_nodes(struct mt6855_mt6369_priv *priv)
{
	of_node_put(priv->pmic_codec_node);
	of_node_put(priv->spk_codec_node);
	of_node_put(priv->platform_node);
	priv->pmic_codec_node = NULL;
	priv->spk_codec_node = NULL;
	priv->platform_node = NULL;
}

static int mt6855_mt6369_dev_probe(struct platform_device *pdev)
{
	struct snd_soc_card *card = &mt6855_mt6369_card;
	struct device *dev = &pdev->dev;
	struct mt6855_mt6369_priv *priv;
	struct device_node *spk_subnode;
	struct snd_soc_dai_link *dai_link;
	bool need_defer_setup = false;
	int i, ret;

	priv = devm_kzalloc(dev, sizeof(*priv), GFP_KERNEL);
	if (!priv)
		return -ENOMEM;

	mutex_init(&priv->state_lock);
	INIT_DELAYED_WORK(&priv->fallback_work, mt6855_mt6369_fallback_work);
	INIT_DELAYED_WORK(&priv->rebind_work, mt6855_mt6369_rebind_work);
	priv->i2c_nb.notifier_call = mt6855_mt6369_i2c_notify;
	priv->card = card;

	card->dev = dev;
	snd_soc_card_set_drvdata(card, priv);

	priv->platform_node = of_parse_phandle(dev->of_node, "mediatek,platform", 0);
	if (!priv->platform_node)
		return dev_err_probe(dev, -EINVAL,
				     "missing mediatek,platform phandle\n");

	spk_subnode = of_get_child_by_name(dev->of_node,
					   "mediatek,speaker-codec");
	if (spk_subnode) {
		priv->spk_codec_node = of_parse_phandle(spk_subnode, "sound-dai", 0);
		of_node_put(spk_subnode);
	}
	if (!priv->spk_codec_node) {
		mt6855_mt6369_put_nodes(priv);
		return dev_err_probe(dev, -EINVAL,
				     "missing mediatek,speaker-codec sound-dai\n");
	}

	priv->pmic_codec_node = of_find_compatible_node(NULL, NULL,
							"mediatek,mt6369-sound");

	priv->spk_codecs[0].of_node = priv->spk_codec_node;
	priv->spk_codecs[0].dai_name = "aw88395-aif";

	for_each_card_prelinks(card, i, dai_link) {
		if (dai_link->platforms && !dai_link->platforms->name)
			dai_link->platforms->of_node = priv->platform_node;

		if (strcmp(dai_link->name, "I2S3") == 0) {
			priv->i2s3_link = dai_link;
			mt6855_mt6369_set_i2s3_dummy(priv, false);
		}

		if (strcmp(dai_link->name, "Primary Codec") == 0 &&
		    priv->pmic_codec_node) {
			dai_link->codecs->name = NULL;
			dai_link->codecs->of_node = priv->pmic_codec_node;
		}
	}

	if (!priv->i2s3_link) {
		mt6855_mt6369_put_nodes(priv);
		return dev_err_probe(dev, -EINVAL, "missing I2S3 DAI link\n");
	}

	/*
	 * Register the i2c bus notifier before snd_soc_register_card() so both
	 * deferred probes and runtime unbinds/removals of the speaker codec
	 * are covered for the entire lifetime of the device.
	 */
	ret = bus_register_notifier(&i2c_bus_type, &priv->i2c_nb);
	if (ret)
		dev_warn(dev,
			 "failed to register i2c notifier for speaker codec recovery: %d\n",
			 ret);
	else
		priv->i2c_nb_registered = true;

	ret = snd_soc_register_card(card);
	if (ret) {
		scoped_guard(mutex, &priv->state_lock) {
			WRITE_ONCE(priv->removing, true);
		}
		if (priv->i2c_nb_registered) {
			bus_unregister_notifier(&i2c_bus_type, &priv->i2c_nb);
			priv->i2c_nb_registered = false;
		}
		cancel_delayed_work_sync(&priv->fallback_work);
		cancel_delayed_work_sync(&priv->rebind_work);
		mt6855_mt6369_put_nodes(priv);
		return dev_err_probe(dev, ret,
				     "snd_soc_register_card failed\n");
	}

	scoped_guard(mutex, &priv->state_lock) {
		priv->card_registered = true;
		if (snd_soc_card_is_instantiated(card)) {
			dev_info(dev, "MT6855 audio card registered (%d links)\n",
				 card->num_links);
		} else {
			dev_info(dev,
				 "MT6855 audio card deferred (waiting for components; speaker fallback in %u ms)\n",
				 MT6855_SPK_FALLBACK_DELAY_MS);
			need_defer_setup = true;
		}
	}

	if (need_defer_setup)
		schedule_delayed_work(&priv->fallback_work,
				      msecs_to_jiffies(MT6855_SPK_FALLBACK_DELAY_MS));

	return 0;
}

static void mt6855_mt6369_dev_remove(struct platform_device *pdev)
{
	struct snd_soc_card *card = platform_get_drvdata(pdev);
	struct mt6855_mt6369_priv *priv = snd_soc_card_get_drvdata(card);

	scoped_guard(mutex, &priv->state_lock) {
		WRITE_ONCE(priv->removing, true);
	}

	if (priv->i2c_nb_registered) {
		bus_unregister_notifier(&i2c_bus_type, &priv->i2c_nb);
		priv->i2c_nb_registered = false;
	}

	cancel_delayed_work_sync(&priv->fallback_work);
	cancel_delayed_work_sync(&priv->rebind_work);

	scoped_guard(mutex, &priv->state_lock) {
		if (priv->card_registered) {
			snd_soc_unregister_card(card);
			priv->card_registered = false;
		}
	}

	mt6855_mt6369_put_nodes(priv);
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
	.remove = mt6855_mt6369_dev_remove,
};

module_platform_driver(mt6855_mt6369_driver);

MODULE_DESCRIPTION("MediaTek MT6855 ALSA SoC machine driver");
MODULE_LICENSE("GPL");
