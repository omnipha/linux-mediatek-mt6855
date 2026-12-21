// SPDX-License-Identifier: GPL-2.0
/*
 * mt6855-dai-i2s.c  --  MediaTek MT6855 ALSA SoC I2S DAI control
 *
 * I2S0 (input / IV-sense) and I2S3 (output -> AW88395 speaker amp) register
 * definitions and interconnection bits verified against stock MT6855
 * snd-soc-mt6855-afe.ko on Cubot KingKong 11.
 */

#include <linux/bitops.h>
#include <linux/clk.h>
#include <linux/regmap.h>
#include <sound/pcm_params.h>
#include <sound/soc.h>

#include "mt6855-afe-clk.h"
#include "mt6855-afe-common.h"

enum {
	I2S_FMT_EIAJ = 0,
	I2S_FMT_I2S = 1,
};

enum {
	I2S_WLEN_16_BIT = 0,
	I2S_WLEN_32_BIT = 1,
};

enum {
	I2S_IN_PAD_CONNSYS = 0,
	I2S_IN_PAD_IO_MUX = 1,
};

struct mtk_afe_i2s_priv {
	int id;
	int rate;
	int low_jitter_en;
	int mclk_id;
	int mclk_rate;
	int mclk_apll;
};

static unsigned int get_i2s_wlen(snd_pcm_format_t format)
{
	return snd_pcm_format_physical_width(format) <= 16 ?
	       I2S_WLEN_16_BIT : I2S_WLEN_32_BIT;
}

static int get_i2s_id_by_name(const char *name)
{
	if (strncmp(name, "I2S0", 4) == 0)
		return MT6855_DAI_I2S_0;
	if (strncmp(name, "I2S3", 4) == 0)
		return MT6855_DAI_I2S_3;
	return -EINVAL;
}

static struct mtk_afe_i2s_priv *get_i2s_priv_by_name(struct mtk_base_afe *afe,
						     const char *name)
{
	struct mt6855_afe_private *afe_priv = afe->platform_priv;
	int dai_id = get_i2s_id_by_name(name);

	if (dai_id < 0)
		return NULL;

	return afe_priv->dai_priv[dai_id];
}

static const char *const mt6855_i2s_hd_str[] = {
	"Normal", "Low_Jitter"
};

static SOC_ENUM_SINGLE_EXT_DECL(mt6855_i2s_enum, mt6855_i2s_hd_str);

static int mt6855_i2s_hd_get(struct snd_kcontrol *kcontrol,
			     struct snd_ctl_elem_value *ucontrol)
{
	struct snd_soc_component *cmpnt = snd_kcontrol_chip(kcontrol);
	struct mtk_base_afe *afe = snd_soc_component_get_drvdata(cmpnt);
	struct mtk_afe_i2s_priv *i2s_priv;

	i2s_priv = get_i2s_priv_by_name(afe, kcontrol->id.name);
	if (!i2s_priv)
		return -EINVAL;

	ucontrol->value.integer.value[0] = i2s_priv->low_jitter_en;
	return 0;
}

static int mt6855_i2s_hd_set(struct snd_kcontrol *kcontrol,
			     struct snd_ctl_elem_value *ucontrol)
{
	struct snd_soc_component *cmpnt = snd_kcontrol_chip(kcontrol);
	struct mtk_base_afe *afe = snd_soc_component_get_drvdata(cmpnt);
	struct soc_enum *e = (struct soc_enum *)kcontrol->private_value;
	struct mtk_afe_i2s_priv *i2s_priv;

	if (ucontrol->value.enumerated.item[0] >= e->items)
		return -EINVAL;

	i2s_priv = get_i2s_priv_by_name(afe, kcontrol->id.name);
	if (!i2s_priv)
		return -EINVAL;

	i2s_priv->low_jitter_en = ucontrol->value.integer.value[0];
	return 0;
}

static const struct snd_kcontrol_new mtk_dai_i2s_controls[] = {
	SOC_ENUM_EXT("I2S0_HD_Mux", mt6855_i2s_enum,
		     mt6855_i2s_hd_get, mt6855_i2s_hd_set),
	SOC_ENUM_EXT("I2S3_HD_Mux", mt6855_i2s_enum,
		     mt6855_i2s_hd_get, mt6855_i2s_hd_set),
};

/* I2S3 output interconnection mixers (O00 / O01) */
static const struct snd_kcontrol_new mtk_i2s3_ch1_mix[] = {
	SOC_DAPM_SINGLE_AUTODISABLE("DL1_CH1", AFE_CONN0,
				    AFE_CONN0_I05_O00_SFT, 1, 0),
	SOC_DAPM_SINGLE_AUTODISABLE("DL2_CH1", AFE_CONN0,
				    AFE_CONN0_I07_O00_SFT, 1, 0),
	SOC_DAPM_SINGLE_AUTODISABLE("DL3_CH1", AFE_CONN0,
				    AFE_CONN0_I23_O00_SFT, 1, 0),
	SOC_DAPM_SINGLE_AUTODISABLE("PCM_2_CAP_CH1", AFE_CONN0,
				    AFE_CONN0_I14_O00_SFT, 1, 0),
};

static const struct snd_kcontrol_new mtk_i2s3_ch2_mix[] = {
	SOC_DAPM_SINGLE_AUTODISABLE("DL1_CH2", AFE_CONN1,
				    AFE_CONN1_I06_O01_SFT, 1, 0),
	SOC_DAPM_SINGLE_AUTODISABLE("DL2_CH2", AFE_CONN1,
				    AFE_CONN1_I08_O01_SFT, 1, 0),
	SOC_DAPM_SINGLE_AUTODISABLE("DL3_CH2", AFE_CONN1,
				    AFE_CONN1_I24_O01_SFT, 1, 0),
	SOC_DAPM_SINGLE_AUTODISABLE("PCM_2_CAP_CH1", AFE_CONN1,
				    AFE_CONN1_I14_O01_SFT, 1, 0),
	SOC_DAPM_SINGLE_AUTODISABLE("PCM_2_CAP_CH2", AFE_CONN1,
				    AFE_CONN1_I21_O01_SFT, 1, 0),
};

static int mtk_i2s_en_event(struct snd_soc_dapm_widget *w,
			    struct snd_kcontrol *kcontrol,
			    int event)
{
	struct snd_soc_component *cmpnt = snd_soc_dapm_to_component(w->dapm);
	struct mtk_base_afe *afe = snd_soc_component_get_drvdata(cmpnt);
	struct mt6855_afe_private *afe_priv = afe->platform_priv;
	int dai_id = get_i2s_id_by_name(w->name);
	int ret = 0;

	switch (event) {
	case SND_SOC_DAPM_PRE_PMU:
		if (dai_id == MT6855_DAI_I2S_3) {
			ret = clk_prepare_enable(afe_priv->clk[CLK_I2S3_BCLK]);
			if (ret)
				return ret;
			mt6855_afe_gpio_select(afe, MT6855_AFE_GPIO_I2S3_ON);
		} else if (dai_id == MT6855_DAI_I2S_0) {
			mt6855_afe_gpio_select(afe, MT6855_AFE_GPIO_I2S0_ON);
		}
		break;
	case SND_SOC_DAPM_POST_PMD:
		if (dai_id == MT6855_DAI_I2S_3) {
			mt6855_afe_gpio_select(afe, MT6855_AFE_GPIO_I2S3_OFF);
			clk_disable_unprepare(afe_priv->clk[CLK_I2S3_BCLK]);
		} else if (dai_id == MT6855_DAI_I2S_0) {
			mt6855_afe_gpio_select(afe, MT6855_AFE_GPIO_I2S0_OFF);
		}
		break;
	default:
		break;
	}

	return ret;
}

static int mtk_apll_event(struct snd_soc_dapm_widget *w,
			  struct snd_kcontrol *kcontrol,
			  int event)
{
	struct snd_soc_component *cmpnt = snd_soc_dapm_to_component(w->dapm);
	struct mtk_base_afe *afe = snd_soc_component_get_drvdata(cmpnt);

	switch (event) {
	case SND_SOC_DAPM_PRE_PMU:
		if (strcmp(w->name, APLL1_W_NAME) == 0)
			return mt6855_apll1_enable(afe);
		return mt6855_apll2_enable(afe);
	case SND_SOC_DAPM_POST_PMD:
		if (strcmp(w->name, APLL1_W_NAME) == 0)
			mt6855_apll1_disable(afe);
		else
			mt6855_apll2_disable(afe);
		break;
	default:
		break;
	}

	return 0;
}

static int mtk_mclk_en_event(struct snd_soc_dapm_widget *w,
			     struct snd_kcontrol *kcontrol,
			     int event)
{
	struct snd_soc_component *cmpnt = snd_soc_dapm_to_component(w->dapm);
	struct mtk_base_afe *afe = snd_soc_component_get_drvdata(cmpnt);
	struct mtk_afe_i2s_priv *i2s_priv = get_i2s_priv_by_name(afe, w->name);

	if (!i2s_priv)
		return -EINVAL;

	switch (event) {
	case SND_SOC_DAPM_PRE_PMU:
		return mt6855_mck_enable(afe, i2s_priv->mclk_id,
					 i2s_priv->mclk_rate);
	case SND_SOC_DAPM_POST_PMD:
		i2s_priv->mclk_rate = 0;
		mt6855_mck_disable(afe, i2s_priv->mclk_id);
		break;
	default:
		break;
	}

	return 0;
}

static const struct snd_soc_dapm_widget mtk_dai_i2s_widgets[] = {
	SND_SOC_DAPM_MIXER("I2S3_CH1", SND_SOC_NOPM, 0, 0,
			   mtk_i2s3_ch1_mix, ARRAY_SIZE(mtk_i2s3_ch1_mix)),
	SND_SOC_DAPM_MIXER("I2S3_CH2", SND_SOC_NOPM, 0, 0,
			   mtk_i2s3_ch2_mix, ARRAY_SIZE(mtk_i2s3_ch2_mix)),

	/* I2S enable */
	SND_SOC_DAPM_SUPPLY_S("I2S0_EN", 1, AFE_I2S_CON, 0, 0,
			      mtk_i2s_en_event,
			      SND_SOC_DAPM_PRE_PMU | SND_SOC_DAPM_POST_PMD),
	SND_SOC_DAPM_SUPPLY_S("I2S3_EN", 1, AFE_I2S_CON3, 0, 0,
			      mtk_i2s_en_event,
			      SND_SOC_DAPM_PRE_PMU | SND_SOC_DAPM_POST_PMD),

	/* I2S low-jitter HD enable */
	SND_SOC_DAPM_SUPPLY("I2S0_HD_EN", AFE_I2S_CON,
			    AFE_I2S_CON_HD_EN_SFT, 0, NULL, 0),
	SND_SOC_DAPM_SUPPLY("I2S3_HD_EN", AFE_I2S_CON3,
			    AFE_I2S_CON3_HD_EN_SFT, 0, NULL, 0),

	/* I2S MCLK */
	SND_SOC_DAPM_SUPPLY("I2S0_MCLK_EN", SND_SOC_NOPM, 0, 0,
			    mtk_mclk_en_event,
			    SND_SOC_DAPM_PRE_PMU | SND_SOC_DAPM_POST_PMD),
	SND_SOC_DAPM_SUPPLY("I2S3_MCLK_EN", SND_SOC_NOPM, 0, 0,
			    mtk_mclk_en_event,
			    SND_SOC_DAPM_PRE_PMU | SND_SOC_DAPM_POST_PMD),

	/* APLL clocks */
	SND_SOC_DAPM_SUPPLY(APLL1_W_NAME, SND_SOC_NOPM, 0, 0,
			    mtk_apll_event,
			    SND_SOC_DAPM_PRE_PMU | SND_SOC_DAPM_POST_PMD),
	SND_SOC_DAPM_SUPPLY(APLL2_W_NAME, SND_SOC_NOPM, 0, 0,
			    mtk_apll_event,
			    SND_SOC_DAPM_PRE_PMU | SND_SOC_DAPM_POST_PMD),
};

static int mtk_afe_i2s_hd_connect(struct snd_soc_dapm_widget *source,
				  struct snd_soc_dapm_widget *sink)
{
	struct snd_soc_component *cmpnt = snd_soc_dapm_to_component(sink->dapm);
	struct mtk_base_afe *afe = snd_soc_component_get_drvdata(cmpnt);
	struct mtk_afe_i2s_priv *i2s_priv = get_i2s_priv_by_name(afe, sink->name);

	return i2s_priv ? i2s_priv->low_jitter_en : 0;
}

static int mtk_afe_i2s_apll_connect(struct snd_soc_dapm_widget *source,
				    struct snd_soc_dapm_widget *sink)
{
	struct snd_soc_component *cmpnt = snd_soc_dapm_to_component(sink->dapm);
	struct mtk_base_afe *afe = snd_soc_component_get_drvdata(cmpnt);
	struct mtk_afe_i2s_priv *i2s_priv = get_i2s_priv_by_name(afe, sink->name);

	if (!i2s_priv)
		return 0;

	return mt6855_get_apll_by_name(afe, source->name) ==
	       mt6855_get_apll_by_rate(afe, i2s_priv->rate);
}

static int mtk_afe_i2s_mclk_connect(struct snd_soc_dapm_widget *source,
				    struct snd_soc_dapm_widget *sink)
{
	struct snd_soc_component *cmpnt = snd_soc_dapm_to_component(sink->dapm);
	struct mtk_base_afe *afe = snd_soc_component_get_drvdata(cmpnt);
	struct mtk_afe_i2s_priv *i2s_priv = get_i2s_priv_by_name(afe, sink->name);

	return (i2s_priv && i2s_priv->mclk_rate > 0) ? 1 : 0;
}

static int mtk_afe_mclk_apll_connect(struct snd_soc_dapm_widget *source,
				     struct snd_soc_dapm_widget *sink)
{
	struct snd_soc_component *cmpnt = snd_soc_dapm_to_component(sink->dapm);
	struct mtk_base_afe *afe = snd_soc_component_get_drvdata(cmpnt);
	struct mtk_afe_i2s_priv *i2s_priv = get_i2s_priv_by_name(afe, sink->name);

	if (!i2s_priv)
		return 0;

	return mt6855_get_apll_by_name(afe, source->name) == i2s_priv->mclk_apll;
}

static const struct snd_soc_dapm_route mtk_dai_i2s_routes[] = {
	/* I2S0 (input / IV-sense) */
	{"I2S0", NULL, "I2S0_EN"},
	{"I2S0", NULL, "I2S0_HD_EN", mtk_afe_i2s_hd_connect},
	{"I2S0_HD_EN", NULL, APLL1_W_NAME, mtk_afe_i2s_apll_connect},
	{"I2S0_HD_EN", NULL, APLL2_W_NAME, mtk_afe_i2s_apll_connect},
	{"I2S0", NULL, "I2S0_MCLK_EN", mtk_afe_i2s_mclk_connect},
	{"I2S0_MCLK_EN", NULL, APLL1_W_NAME, mtk_afe_mclk_apll_connect},
	{"I2S0_MCLK_EN", NULL, APLL2_W_NAME, mtk_afe_mclk_apll_connect},

	/* I2S3 (speaker output -> AW88395) */
	{"I2S3_CH1", "DL1_CH1", "DL1"},
	{"I2S3_CH2", "DL1_CH2", "DL1"},
	{"I2S3_CH1", "DL2_CH1", "DL2"},
	{"I2S3_CH2", "DL2_CH2", "DL2"},
	{"I2S3_CH1", "DL3_CH1", "DL3"},
	{"I2S3_CH2", "DL3_CH2", "DL3"},

	{"I2S3", NULL, "I2S3_CH1"},
	{"I2S3", NULL, "I2S3_CH2"},
	{"I2S3", NULL, "I2S3_EN"},
	{"I2S3", NULL, "I2S3_HD_EN", mtk_afe_i2s_hd_connect},
	{"I2S3_HD_EN", NULL, APLL1_W_NAME, mtk_afe_i2s_apll_connect},
	{"I2S3_HD_EN", NULL, APLL2_W_NAME, mtk_afe_i2s_apll_connect},
	{"I2S3", NULL, "I2S3_MCLK_EN", mtk_afe_i2s_mclk_connect},
	{"I2S3_MCLK_EN", NULL, APLL1_W_NAME, mtk_afe_mclk_apll_connect},
	{"I2S3_MCLK_EN", NULL, APLL2_W_NAME, mtk_afe_mclk_apll_connect},
};

static int mtk_dai_i2s_hw_params(struct snd_pcm_substream *substream,
				 struct snd_pcm_hw_params *params,
				 struct snd_soc_dai *dai)
{
	struct mtk_base_afe *afe = snd_soc_dai_get_drvdata(dai);
	struct mt6855_afe_private *afe_priv = afe->platform_priv;
	struct mtk_afe_i2s_priv *i2s_priv = afe_priv->dai_priv[dai->id];
	unsigned int rate = params_rate(params);
	int rate_reg = mt6855_general_rate_transform(afe->dev, rate);
	snd_pcm_format_t format = params_format(params);
	unsigned int i2s_con;

	if (rate_reg < 0)
		return rate_reg;

	if (i2s_priv)
		i2s_priv->rate = rate;

	switch (dai->id) {
	case MT6855_DAI_I2S_0:
		i2s_con = I2S_IN_PAD_IO_MUX << AFE_I2S_CON_IN_PAD_SEL_SFT;
		i2s_con |= rate_reg << AFE_I2S_CON_MODE_SFT;
		i2s_con |= I2S_FMT_I2S << AFE_I2S_CON_FMT_SFT;
		i2s_con |= get_i2s_wlen(format) << AFE_I2S_CON_WLEN_SFT;
		regmap_update_bits(afe->regmap, AFE_I2S_CON,
				   0xffffeffe, i2s_con);
		break;
	case MT6855_DAI_I2S_3:
		i2s_con = rate_reg << AFE_I2S_CON3_MODE_SFT;
		i2s_con |= I2S_FMT_I2S << AFE_I2S_CON3_FMT_SFT;
		i2s_con |= get_i2s_wlen(format) << AFE_I2S_CON3_WLEN_SFT;
		regmap_update_bits(afe->regmap, AFE_I2S_CON3,
				   0xffffeffe, i2s_con);
		break;
	default:
		return -EINVAL;
	}

	return 0;
}

static int mtk_dai_i2s_set_sysclk(struct snd_soc_dai *dai,
				  int clk_id, unsigned int freq, int dir)
{
	struct mtk_base_afe *afe = snd_soc_dai_get_drvdata(dai);
	struct mt6855_afe_private *afe_priv = afe->platform_priv;
	struct mtk_afe_i2s_priv *i2s_priv = afe_priv->dai_priv[dai->id];
	int apll, apll_rate;

	if (!i2s_priv || dir != SND_SOC_CLOCK_OUT)
		return -EINVAL;

	apll = mt6855_get_apll_by_rate(afe, freq);
	apll_rate = mt6855_get_apll_rate(afe, apll);
	if (freq > apll_rate)
		return -EINVAL;
	if (apll_rate % freq != 0)
		return -EINVAL;

	i2s_priv->mclk_rate = freq;
	i2s_priv->mclk_apll = apll;
	return 0;
}

static const struct snd_soc_dai_ops mtk_dai_i2s_ops = {
	.hw_params = mtk_dai_i2s_hw_params,
	.set_sysclk = mtk_dai_i2s_set_sysclk,
};

#define MTK_I2S_RATES (SNDRV_PCM_RATE_8000_48000 | \
		       SNDRV_PCM_RATE_88200 | \
		       SNDRV_PCM_RATE_96000 | \
		       SNDRV_PCM_RATE_176400 | \
		       SNDRV_PCM_RATE_192000)

#define MTK_I2S_FORMATS (SNDRV_PCM_FMTBIT_S16_LE | \
			 SNDRV_PCM_FMTBIT_S24_LE | \
			 SNDRV_PCM_FMTBIT_S32_LE)

static struct snd_soc_dai_driver mtk_dai_i2s_driver[] = {
	{
		.name = "I2S0",
		.id = MT6855_DAI_I2S_0,
		.capture = {
			.stream_name = "I2S0",
			.channels_min = 1,
			.channels_max = 2,
			.rates = MTK_I2S_RATES,
			.formats = MTK_I2S_FORMATS,
		},
		.ops = &mtk_dai_i2s_ops,
	},
	{
		.name = "I2S3",
		.id = MT6855_DAI_I2S_3,
		.playback = {
			.stream_name = "I2S3",
			.channels_min = 1,
			.channels_max = 2,
			.rates = MTK_I2S_RATES,
			.formats = MTK_I2S_FORMATS,
		},
		.ops = &mtk_dai_i2s_ops,
	},
};

static int init_i2s_priv_data(struct mtk_base_afe *afe)
{
	struct mt6855_afe_private *afe_priv = afe->platform_priv;
	static const struct {
		int dai_id;
		int mclk_id;
	} i2s_map[] = {
		{ MT6855_DAI_I2S_0, MT6855_I2S0_MCK },
		{ MT6855_DAI_I2S_3, MT6855_I2S3_MCK },
	};
	int i;

	for (i = 0; i < ARRAY_SIZE(i2s_map); i++) {
		struct mtk_afe_i2s_priv *priv;

		priv = devm_kzalloc(afe->dev, sizeof(*priv), GFP_KERNEL);
		if (!priv)
			return -ENOMEM;

		priv->id = i2s_map[i].dai_id;
		priv->mclk_id = i2s_map[i].mclk_id;
		priv->low_jitter_en = 1;
		priv->rate = 48000;
		afe_priv->dai_priv[priv->id] = priv;
	}

	return 0;
}

int mt6855_dai_i2s_register(struct mtk_base_afe *afe)
{
	struct mtk_base_afe_dai *dai;
	int ret;

	ret = init_i2s_priv_data(afe);
	if (ret)
		return ret;

	dai = devm_kzalloc(afe->dev, sizeof(*dai), GFP_KERNEL);
	if (!dai)
		return -ENOMEM;

	list_add(&dai->list, &afe->sub_dais);

	dai->dai_drivers = mtk_dai_i2s_driver;
	dai->num_dai_drivers = ARRAY_SIZE(mtk_dai_i2s_driver);

	dai->controls = mtk_dai_i2s_controls;
	dai->num_controls = ARRAY_SIZE(mtk_dai_i2s_controls);
	dai->dapm_widgets = mtk_dai_i2s_widgets;
	dai->num_dapm_widgets = ARRAY_SIZE(mtk_dai_i2s_widgets);
	dai->dapm_routes = mtk_dai_i2s_routes;
	dai->num_dapm_routes = ARRAY_SIZE(mtk_dai_i2s_routes);

	return 0;
}
