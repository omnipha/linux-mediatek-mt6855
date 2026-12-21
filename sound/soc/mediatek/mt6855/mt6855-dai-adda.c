// SPDX-License-Identifier: GPL-2.0
/*
 * mt6855-dai-adda.c  --  MediaTek MT6855 ALSA SoC ADDA / MTKAIF DAI driver
 *
 * Register offsets, IIR coefficients, MTKAIF protocol 2 setup, and AFE_CONN
 * routing (ADDA_DL O03/O04 and UL1 O21/O22) verified 1:1 against stock
 * snd-soc-mt6855-afe.ko on Cubot KingKong 11.
 */

#include <linux/bits.h>
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/regmap.h>
#include <sound/pcm_params.h>
#include <sound/soc.h>

#include "mt6855-afe-clk.h"
#include "mt6855-afe-common.h"

static unsigned int adda_dl_rate_transform(struct device *dev, unsigned int rate)
{
	switch (rate) {
	case 8000:
		return 0;
	case 11025:
		return 1;
	case 12000:
		return 2;
	case 16000:
		return 3;
	case 22050:
		return 4;
	case 24000:
		return 5;
	case 32000:
		return 6;
	case 44100:
		return 7;
	case 48000:
		return 8;
	case 96000:
		return 9;
	case 192000:
		return 10;
	default:
		dev_warn(dev, "unsupported ADDA DL rate %u, defaulting to 48k\n",
			 rate);
		return 8;
	}
}

static unsigned int adda_ul_rate_transform(struct device *dev, unsigned int rate)
{
	switch (rate) {
	case 8000:
		return 0;
	case 16000:
		return 1;
	case 32000:
		return 2;
	case 48000:
		return 3;
	case 96000:
		return 4;
	case 192000:
		return 5;
	default:
		dev_warn(dev, "unsupported ADDA UL rate %u, defaulting to 48k\n",
			 rate);
		return 3;
	}
}

/* ADDA DL interconnection mixers (O03 / O04) */
static const struct snd_kcontrol_new mtk_adda_dl_ch1_mix[] = {
	SOC_DAPM_SINGLE_AUTODISABLE("DL1_CH1", AFE_CONN3,
				    AFE_CONN3_I05_O03_SFT, 1, 0),
	SOC_DAPM_SINGLE_AUTODISABLE("DL2_CH1", AFE_CONN3,
				    AFE_CONN3_I07_O03_SFT, 1, 0),
	SOC_DAPM_SINGLE_AUTODISABLE("DL3_CH1", AFE_CONN3,
				    AFE_CONN3_I23_O03_SFT, 1, 0),
	SOC_DAPM_SINGLE_AUTODISABLE("PCM_2_CAP_CH1", AFE_CONN3,
				    AFE_CONN3_I14_O03_SFT, 1, 0),
};

static const struct snd_kcontrol_new mtk_adda_dl_ch2_mix[] = {
	SOC_DAPM_SINGLE_AUTODISABLE("DL1_CH2", AFE_CONN4,
				    AFE_CONN4_I06_O04_SFT, 1, 0),
	SOC_DAPM_SINGLE_AUTODISABLE("DL2_CH2", AFE_CONN4,
				    AFE_CONN4_I08_O04_SFT, 1, 0),
	SOC_DAPM_SINGLE_AUTODISABLE("DL3_CH2", AFE_CONN4,
				    AFE_CONN4_I24_O04_SFT, 1, 0),
	SOC_DAPM_SINGLE_AUTODISABLE("PCM_2_CAP_CH1", AFE_CONN4,
				    AFE_CONN4_I14_O04_SFT, 1, 0),
	SOC_DAPM_SINGLE_AUTODISABLE("PCM_2_CAP_CH2", AFE_CONN4,
				    AFE_CONN4_I21_O04_SFT, 1, 0),
};

/* UL1 (VUL12, pcmC0D3c) interconnection mixers (O21 / O22 from ADDA_UL I03/I04) */
static const struct snd_kcontrol_new memif_ul1_ch1_mix[] = {
	SOC_DAPM_SINGLE_AUTODISABLE("ADDA_UL_CH1", AFE_CONN21,
				    AFE_CONN21_I03_O21_SFT, 1, 0),
	SOC_DAPM_SINGLE_AUTODISABLE("ADDA_UL_CH2", AFE_CONN21,
				    AFE_CONN21_I04_O21_SFT, 1, 0),
};

static const struct snd_kcontrol_new memif_ul1_ch2_mix[] = {
	SOC_DAPM_SINGLE_AUTODISABLE("ADDA_UL_CH1", AFE_CONN22,
				    AFE_CONN22_I03_O22_SFT, 1, 0),
	SOC_DAPM_SINGLE_AUTODISABLE("ADDA_UL_CH2", AFE_CONN22,
				    AFE_CONN22_I04_O22_SFT, 1, 0),
};

static int mtk_adda_pad_top_event(struct snd_soc_dapm_widget *w,
				  struct snd_kcontrol *kcontrol, int event)
{
	struct snd_soc_component *cmpnt = snd_soc_dapm_to_component(w->dapm);
	struct mtk_base_afe *afe = snd_soc_component_get_drvdata(cmpnt);

	switch (event) {
	case SND_SOC_DAPM_PRE_PMU:
		regmap_update_bits(afe->regmap, AFE_AUD_PAD_TOP, 0xff, 0xb8);
		break;
	default:
		break;
	}
	return 0;
}

static int mtk_adda_mtkaif_cfg_event(struct snd_soc_dapm_widget *w,
				     struct snd_kcontrol *kcontrol, int event)
{
	struct snd_soc_component *cmpnt = snd_soc_dapm_to_component(w->dapm);
	struct mtk_base_afe *afe = snd_soc_component_get_drvdata(cmpnt);
	struct mt6855_afe_private *afe_priv = afe->platform_priv;
	int delay_data, delay_cycle;

	if (event != SND_SOC_DAPM_PRE_PMU)
		return 0;

	/* Protocol 2 + inverted RX ADC clock matching stock mtk_adda_mtkaif_cfg_event */
	regmap_write(afe->regmap, AFE_ADDA_MTKAIF_CFG0, BIT(16) | BIT(31));
	regmap_write(afe->regmap, AFE_ADDA6_MTKAIF_CFG0, BIT(16) | BIT(31));

	if (!afe_priv->mtkaif_calibration_ok)
		return 0;

	if (afe_priv->mtkaif_phase_cycle[MT6855_MTKAIF_MISO_0] <
	    afe_priv->mtkaif_phase_cycle[MT6855_MTKAIF_MISO_1]) {
		delay_data = 1; /* delay MISO0 */
		delay_cycle = afe_priv->mtkaif_phase_cycle[MT6855_MTKAIF_MISO_1] -
			      afe_priv->mtkaif_phase_cycle[MT6855_MTKAIF_MISO_0];
	} else {
		delay_data = 0; /* delay MISO1 */
		delay_cycle = afe_priv->mtkaif_phase_cycle[MT6855_MTKAIF_MISO_0] -
			      afe_priv->mtkaif_phase_cycle[MT6855_MTKAIF_MISO_1];
	}

	regmap_update_bits(afe->regmap, AFE_ADDA_MTKAIF_RX_CFG2,
			   BIT(8), delay_data ? BIT(8) : 0);
	regmap_update_bits(afe->regmap, AFE_ADDA_MTKAIF_RX_CFG2,
			   0xf000, (delay_cycle & 0xf) << 12);

	return 0;
}

static int mtk_adda_dl_event(struct snd_soc_dapm_widget *w,
			     struct snd_kcontrol *kcontrol, int event)
{
	struct snd_soc_component *cmpnt = snd_soc_dapm_to_component(w->dapm);
	struct mtk_base_afe *afe = snd_soc_component_get_drvdata(cmpnt);
	struct mt6855_afe_private *afe_priv = afe->platform_priv;
	int ret;

	switch (event) {
	case SND_SOC_DAPM_PRE_PMU:
		ret = clk_prepare_enable(afe_priv->clk[CLK_DAC]);
		if (ret)
			return ret;
		ret = clk_prepare_enable(afe_priv->clk[CLK_DAC_PREDIS]);
		if (ret) {
			clk_disable_unprepare(afe_priv->clk[CLK_DAC]);
			return ret;
		}
		mt6855_afe_gpio_select(afe, MT6855_AFE_GPIO_CLK_MOSI_ON);
		mt6855_afe_gpio_select(afe, MT6855_AFE_GPIO_DAT_MOSI_ON);
		break;
	case SND_SOC_DAPM_POST_PMD:
		/* Wait >= 1/fs (125 us at 8 kHz) before gating DAC clocks */
		usleep_range(125, 140);
		clk_disable_unprepare(afe_priv->clk[CLK_DAC_PREDIS]);
		clk_disable_unprepare(afe_priv->clk[CLK_DAC]);
		break;
	default:
		break;
	}
	return 0;
}

static void mtk_adda_ul_mictype(struct mtk_base_afe *afe, bool dmic)
{
	if (dmic) {
		/* mtkaif_rxif_data_mode = 1 (DMIC), 3.25 MHz */
		regmap_update_bits(afe->regmap, AFE_ADDA_MTKAIF_RX_CFG0,
				   BIT(0) | GENMASK(23, 20), BIT(0));
		regmap_update_bits(afe->regmap, AFE_ADDA_UL_SRC_CON0,
				   BIT(5) | GENMASK(15, 14) |
				   BIT(1) | BIT(21) | BIT(22),
				   BIT(1) | BIT(21) | BIT(22));
	} else {
		/* mtkaif_rxif_data_mode = 0 (AMIC), clear DMIC-only SRC bits */
		regmap_update_bits(afe->regmap, AFE_ADDA_MTKAIF_RX_CFG0,
				   BIT(0), 0);
		regmap_update_bits(afe->regmap, AFE_ADDA_UL_SRC_CON0,
				   BIT(1) | BIT(21) | BIT(22), 0);
	}
}

static int mt6855_adda_dmic_get(struct snd_kcontrol *kcontrol,
				struct snd_ctl_elem_value *ucontrol)
{
	struct snd_soc_component *cmpnt = snd_kcontrol_chip(kcontrol);
	struct mtk_base_afe *afe = snd_soc_component_get_drvdata(cmpnt);
	struct mt6855_afe_private *afe_priv = afe->platform_priv;

	ucontrol->value.integer.value[0] = afe_priv->mtkaif_dmic;
	return 0;
}

static int mt6855_adda_dmic_set(struct snd_kcontrol *kcontrol,
				struct snd_ctl_elem_value *ucontrol)
{
	struct snd_soc_component *cmpnt = snd_kcontrol_chip(kcontrol);
	struct mtk_base_afe *afe = snd_soc_component_get_drvdata(cmpnt);
	struct mt6855_afe_private *afe_priv = afe->platform_priv;
	int dmic_on = !!ucontrol->value.integer.value[0];

	if (afe_priv->mtkaif_dmic == dmic_on)
		return 0;

	afe_priv->mtkaif_dmic = dmic_on;
	return 1;
}

static const struct snd_kcontrol_new mtk_adda_controls[] = {
	SOC_SINGLE_BOOL_EXT("MTKAIF_DMIC Switch", 0,
			    mt6855_adda_dmic_get, mt6855_adda_dmic_set),
};

static int mtk_adda_ul_event(struct snd_soc_dapm_widget *w,
			     struct snd_kcontrol *kcontrol, int event)
{
	struct snd_soc_component *cmpnt = snd_soc_dapm_to_component(w->dapm);
	struct mtk_base_afe *afe = snd_soc_component_get_drvdata(cmpnt);
	struct mt6855_afe_private *afe_priv = afe->platform_priv;
	int ret;

	switch (event) {
	case SND_SOC_DAPM_PRE_PMU:
		ret = clk_prepare_enable(afe_priv->clk[CLK_ADC]);
		if (ret)
			return ret;
		mt6855_afe_gpio_select(afe, MT6855_AFE_GPIO_CLK_MOSI_ON);
		mt6855_afe_gpio_select(afe, MT6855_AFE_GPIO_DAT_MISO0_ON);
		mt6855_afe_gpio_select(afe, MT6855_AFE_GPIO_DAT_MISO1_ON);
		mtk_adda_ul_mictype(afe, !!afe_priv->mtkaif_dmic);
		break;
	case SND_SOC_DAPM_POST_PMD:
		usleep_range(125, 140);
		clk_disable_unprepare(afe_priv->clk[CLK_ADC]);
		break;
	default:
		break;
	}
	return 0;
}

static const struct snd_soc_dapm_widget mtk_dai_adda_widgets[] = {
	/* ADDA DL mixers */
	SND_SOC_DAPM_MIXER("ADDA_DL_CH1", SND_SOC_NOPM, 0, 0,
			   mtk_adda_dl_ch1_mix, ARRAY_SIZE(mtk_adda_dl_ch1_mix)),
	SND_SOC_DAPM_MIXER("ADDA_DL_CH2", SND_SOC_NOPM, 0, 0,
			   mtk_adda_dl_ch2_mix, ARRAY_SIZE(mtk_adda_dl_ch2_mix)),

	/* UL1 (VUL12) capture mixers */
	SND_SOC_DAPM_MIXER("UL1_CH1", SND_SOC_NOPM, 0, 0,
			   memif_ul1_ch1_mix, ARRAY_SIZE(memif_ul1_ch1_mix)),
	SND_SOC_DAPM_MIXER("UL1_CH2", SND_SOC_NOPM, 0, 0,
			   memif_ul1_ch2_mix, ARRAY_SIZE(memif_ul1_ch2_mix)),

	/* ADDA hardware supplies (subseq verified against stock mtk_dai_adda_widgets) */
	SND_SOC_DAPM_SUPPLY_S("ADDA Enable", 0, AFE_ADDA_UL_DL_CON0, 0, 0,
			      NULL, 0),
	SND_SOC_DAPM_SUPPLY_S("ADDA Playback Enable", 1, AFE_ADDA_DL_SRC2_CON0, 0, 0,
			      mtk_adda_dl_event,
			      SND_SOC_DAPM_PRE_PMU | SND_SOC_DAPM_POST_PMD),
	SND_SOC_DAPM_SUPPLY_S("AUD_PAD_TOP", 2, AFE_AUD_PAD_TOP, 0, 0,
			      mtk_adda_pad_top_event, SND_SOC_DAPM_PRE_PMU),
	SND_SOC_DAPM_SUPPLY_S("ADDA_MTKAIF_CFG", 3, SND_SOC_NOPM, 0, 0,
			      mtk_adda_mtkaif_cfg_event, SND_SOC_DAPM_PRE_PMU),
	SND_SOC_DAPM_SUPPLY_S("ADDA_FIFO", 5, AFE_ADDA_UL_DL_CON0, 28, 1,
			      NULL, 0),
	SND_SOC_DAPM_SUPPLY_S("ADDA Capture Enable", 7, AFE_ADDA_UL_SRC_CON0, 0, 0,
			      mtk_adda_ul_event,
			      SND_SOC_DAPM_PRE_PMU | SND_SOC_DAPM_POST_PMD),
};

static const struct snd_soc_dapm_route mtk_dai_adda_routes[] = {
	/* DL -> ADDA Playback */
	{"ADDA_DL_CH1", "DL1_CH1", "DL1"},
	{"ADDA_DL_CH2", "DL1_CH2", "DL1"},
	{"ADDA_DL_CH1", "DL2_CH1", "DL2"},
	{"ADDA_DL_CH2", "DL2_CH2", "DL2"},
	{"ADDA_DL_CH1", "DL3_CH1", "DL3"},
	{"ADDA_DL_CH2", "DL3_CH2", "DL3"},

	{"ADDA Playback", NULL, "ADDA_DL_CH1"},
	{"ADDA Playback", NULL, "ADDA_DL_CH2"},
	{"ADDA Playback", NULL, "ADDA Enable"},
	{"ADDA Playback", NULL, "ADDA Playback Enable"},
	{"ADDA Playback", NULL, "AUD_PAD_TOP"},
	{"ADDA Playback", NULL, "ADDA_MTKAIF_CFG"},

	/* ADDA Capture -> UL1 (VUL12, pcmC0D3c) */
	{"ADDA Capture", NULL, "ADDA Enable"},
	{"ADDA Capture", NULL, "AUD_PAD_TOP"},
	{"ADDA Capture", NULL, "ADDA_MTKAIF_CFG"},
	{"ADDA Capture", NULL, "ADDA_FIFO"},
	{"ADDA Capture", NULL, "ADDA Capture Enable"},

	{"UL1_CH1", "ADDA_UL_CH1", "ADDA Capture"},
	{"UL1_CH1", "ADDA_UL_CH2", "ADDA Capture"},
	{"UL1_CH2", "ADDA_UL_CH1", "ADDA Capture"},
	{"UL1_CH2", "ADDA_UL_CH2", "ADDA Capture"},

	{"UL1", NULL, "UL1_CH1"},
	{"UL1", NULL, "UL1_CH2"},
};

static int mtk_dai_adda_hw_params(struct snd_pcm_substream *substream,
				  struct snd_pcm_hw_params *params,
				  struct snd_soc_dai *dai)
{
	struct mtk_base_afe *afe = snd_soc_dai_get_drvdata(dai);
	unsigned int rate = params_rate(params);

	if (substream->stream == SNDRV_PCM_STREAM_PLAYBACK) {
		unsigned int dl_mode = adda_dl_rate_transform(afe->dev, rate);
		unsigned int dl_con0 = 0;

		/* Clear predistortion */
		regmap_write(afe->regmap, AFE_ADDA_PREDIS_CON0, 0x0);
		regmap_write(afe->regmap, AFE_ADDA_PREDIS_CON1, 0x0);

		/* Configure DL SRC2 rate, music mode, and output select */
		dl_con0 |= (dl_mode & 0xf) << 28;
		dl_con0 |= (rate <= 16000) ? BIT(24) : 0;
		dl_con0 |= BIT(11); /* DL_2_OUTPUT_SEL_CTL */
		regmap_update_bits(afe->regmap, AFE_ADDA_DL_SRC2_CON0,
				   0xf3001822, dl_con0);

		/* Unity DL digital gain (0xf74f0000, matching MTK AFE default) */
		regmap_write(afe->regmap, AFE_ADDA_DL_SRC2_CON1, 0xf74f0000);

		/* SDM & auto-reset settings from stock mtk_dai_adda_hw_params */
		regmap_update_bits(afe->regmap, AFE_ADDA_DL_SDM_DCCOMP_CON,
				   0x3f, 0x1d);
		regmap_update_bits(afe->regmap, AFE_ADDA_DL_SDM_DCCOMP_CON,
				   BIT(28), 0);
		regmap_write(afe->regmap, AFE_ADDA_DL_SDM_AUTO_RESET_CON,
			     0x00190000);
		regmap_update_bits(afe->regmap, AFE_ADDA_DL_SDM_AUTO_RESET_CON,
				   0x1f, 0);
	} else {
		struct mt6855_afe_private *afe_priv = afe->platform_priv;
		unsigned int ul_mode = adda_ul_rate_transform(afe->dev, rate);
		unsigned int ul_con0 = 0;

		/* High-pass DC-removal IIR filter (verbatim from stock afe) */
		regmap_write(afe->regmap, AFE_ADDA_IIR_COEF_02_01, 0x00000000);
		regmap_write(afe->regmap, AFE_ADDA_IIR_COEF_04_03, 0x00003fb8);
		regmap_write(afe->regmap, AFE_ADDA_IIR_COEF_06_05, 0x3fb80000);
		regmap_write(afe->regmap, AFE_ADDA_IIR_COEF_08_07, 0x3fb80000);
		regmap_write(afe->regmap, AFE_ADDA_IIR_COEF_10_09, 0x0000c048);

		ul_con0 |= (ul_mode & 0x7) << 17;
		ul_con0 |= BIT(10); /* UL_IIR_ON, UL_IIRMODE_CTL = 0 (SW coeff) */
		regmap_update_bits(afe->regmap, AFE_ADDA_UL_SRC_CON0,
				   GENMASK(19, 17) | BIT(10) | GENMASK(9, 7),
				   ul_con0);

		regmap_update_bits(afe->regmap, AFE_ADDA_TOP_CON0, BIT(0), 0);
		mtk_adda_ul_mictype(afe, !!afe_priv->mtkaif_dmic);
	}

	return 0;
}

static const struct snd_soc_dai_ops mtk_dai_adda_ops = {
	.hw_params = mtk_dai_adda_hw_params,
};

#define MTK_ADDA_RATES (SNDRV_PCM_RATE_8000_48000 | \
			SNDRV_PCM_RATE_96000 | \
			SNDRV_PCM_RATE_192000)

#define MTK_ADDA_FORMATS (SNDRV_PCM_FMTBIT_S16_LE | \
			  SNDRV_PCM_FMTBIT_S24_LE | \
			  SNDRV_PCM_FMTBIT_S32_LE)

static struct snd_soc_dai_driver mtk_dai_adda_driver[] = {
	{
		.name = "ADDA",
		.id = MT6855_DAI_ADDA,
		.playback = {
			.stream_name = "ADDA Playback",
			.channels_min = 1,
			.channels_max = 2,
			.rates = MTK_ADDA_RATES,
			.formats = MTK_ADDA_FORMATS,
		},
		.capture = {
			.stream_name = "ADDA Capture",
			.channels_min = 1,
			.channels_max = 2,
			.rates = MTK_ADDA_RATES,
			.formats = MTK_ADDA_FORMATS,
		},
		.ops = &mtk_dai_adda_ops,
	},
};

int mt6855_dai_adda_register(struct mtk_base_afe *afe)
{
	struct mtk_base_afe_dai *dai;

	dai = devm_kzalloc(afe->dev, sizeof(*dai), GFP_KERNEL);
	if (!dai)
		return -ENOMEM;

	list_add(&dai->list, &afe->sub_dais);

	dai->dai_drivers = mtk_dai_adda_driver;
	dai->num_dai_drivers = ARRAY_SIZE(mtk_dai_adda_driver);
	dai->controls = mtk_adda_controls;
	dai->num_controls = ARRAY_SIZE(mtk_adda_controls);
	dai->dapm_widgets = mtk_dai_adda_widgets;
	dai->num_dapm_widgets = ARRAY_SIZE(mtk_dai_adda_widgets);
	dai->dapm_routes = mtk_dai_adda_routes;
	dai->num_dapm_routes = ARRAY_SIZE(mtk_dai_adda_routes);

	return 0;
}
