// SPDX-License-Identifier: GPL-2.0
/*
 * mt6369.c  --  MediaTek MT6369 SPMI PMIC ALSA SoC audio codec driver
 *
 * Implements the MT6369 PMIC audio codec ("mediatek,mt6369-sound") with
 * MT6685 DCXO clock gating, MTKAIF protocol 2 interface & phase calibration,
 * analog microphone capture (AIN0/AIN1/AIN2 -> PGA_L/R -> ADC_L/R -> UL_SRC),
 * and earpiece/headphone playback (DL_SRC -> SDM -> RCV/HPL/HPR).
 *
 * Register addresses and power-up sequences verified 1:1 against stock
 * snd-soc-mt6369.ko on Cubot KingKong 11 (MT6855 + MT6369 CID=0x6921).
 */

#include <linux/bits.h>
#include <linux/delay.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <sound/pcm_params.h>
#include <sound/soc.h>
#include <sound/tlv.h>

#include "mt6369.h"
#include "mt6685-audclk.h"

struct mt6369_priv {
	struct device *dev;
	struct regmap *regmap;
	int mtkaif_protocol;
	unsigned int dl_rate;
	unsigned int ul_rate;
	unsigned int rcv_gain;
	unsigned int pga_l_gain;
	unsigned int pga_r_gain;
	u32 mic_type[3];
};

static const DECLARE_TLV_DB_SCALE(capture_tlv, 0, 600, 0);
static const DECLARE_TLV_DB_SCALE(playback_tlv, -2200, 100, 0);

void mt6369_set_mtkaif_protocol(struct snd_soc_component *cmpnt,
				int mtkaif_protocol)
{
	struct mt6369_priv *priv = snd_soc_component_get_drvdata(cmpnt);

	priv->mtkaif_protocol = mtkaif_protocol;
}
EXPORT_SYMBOL_GPL(mt6369_set_mtkaif_protocol);

static void mt6369_set_playback_gpio(struct mt6369_priv *priv)
{
	unsigned int val = 0;

	/* Ensure AUD_CLK_MOSI (MODE2[5:3] = 1), DAT_MOSI (MODE3), SYNC/NLE (MODE4) */
	regmap_read(priv->regmap, MT6369_GPIO_MODE2, &val);
	if ((val & 0x38) != 0x08) {
		regmap_write(priv->regmap, MT6369_GPIO_MODE2_CLR, 0x38);
		regmap_write(priv->regmap, MT6369_GPIO_MODE2_SET, 0x08);
	}
	regmap_write(priv->regmap, MT6369_GPIO_MODE3_CLR, 0x3f);
	regmap_write(priv->regmap, MT6369_GPIO_MODE3_SET, 0x09);
	regmap_write(priv->regmap, MT6369_GPIO_MODE4_CLR, 0x07);
	regmap_write(priv->regmap, MT6369_GPIO_MODE4_SET, 0x01);
}

static void mt6369_mtkaif_tx_enable(struct mt6369_priv *priv)
{
	if (priv->mtkaif_protocol == MT6369_MTKAIF_PROTOCOL_2_CLK_P2) {
		regmap_update_bits(priv->regmap, MT6369_AFE_PMIC_NEWIF_CFG2,
				   0xff, 0x10);
		regmap_update_bits(priv->regmap, MT6369_AFE_PMIC_NEWIF_CFG3,
				   0xff, 0x02);
		regmap_update_bits(priv->regmap, MT6369_AFE_ADDA_MTKAIF_TX_CFG,
				   0xff, 0x12);
		regmap_update_bits(priv->regmap, MT6369_AFE_ADDA_MTKAIF_TX_CFG,
				   0xff, 0x13);
	} else if (priv->mtkaif_protocol == MT6369_MTKAIF_PROTOCOL_2) {
		regmap_update_bits(priv->regmap, MT6369_AFE_PMIC_NEWIF_CFG2,
				   0xff, 0x10);
		regmap_update_bits(priv->regmap, MT6369_AFE_PMIC_NEWIF_CFG3,
				   0xff, 0x02);
		regmap_update_bits(priv->regmap, MT6369_AFE_ADDA_MTKAIF_TX_CFG,
				   0xff, 0x11);
	} else {
		regmap_update_bits(priv->regmap, MT6369_AFE_PMIC_NEWIF_CFG2,
				   0xff, 0x00);
		regmap_update_bits(priv->regmap, MT6369_AFE_PMIC_NEWIF_CFG3,
				   0xff, 0x00);
		regmap_update_bits(priv->regmap, MT6369_AFE_ADDA_MTKAIF_TX_CFG,
				   0xff, 0x11);
	}
}

void mt6369_mtkaif_calibration_enable(struct snd_soc_component *cmpnt)
{
	struct mt6369_priv *priv = snd_soc_component_get_drvdata(cmpnt);

	mt6369_set_playback_gpio(priv);
	regmap_write(priv->regmap, MT6369_GPIO_MODE5_CLR, 0x3f);
	regmap_write(priv->regmap, MT6369_GPIO_MODE5_SET, 0x09);
	mt6369_mtkaif_tx_enable(priv);

	mt6685_set_dcxo(true);

	regmap_update_bits(priv->regmap, MT6369_AUDDEC_ANA_CON24, BIT(4), 0);
	regmap_update_bits(priv->regmap, MT6369_AUDENC_ANA_CON12, BIT(0), BIT(0));
	regmap_update_bits(priv->regmap, MT6369_AUD_TOP_CKPDN_CON0, 0x66, 0x00);

	regmap_update_bits(priv->regmap, MT6369_AFE_ADDA_MTKAIF_CFG1, BIT(7), BIT(7));
	regmap_update_bits(priv->regmap, MT6369_AFE_ADDA_MTKAIF_CFG0, BIT(7), BIT(7));
	regmap_update_bits(priv->regmap, MT6369_AFE_ADDA_MTKAIF_CFG2, BIT(7), BIT(7));
}
EXPORT_SYMBOL_GPL(mt6369_mtkaif_calibration_enable);

void mt6369_mtkaif_calibration_disable(struct snd_soc_component *cmpnt)
{
	struct mt6369_priv *priv = snd_soc_component_get_drvdata(cmpnt);

	regmap_update_bits(priv->regmap, MT6369_AFE_ADDA_MTKAIF_CFG1, BIT(7), 0);
	regmap_update_bits(priv->regmap, MT6369_AFE_ADDA_MTKAIF_CFG0, BIT(7), 0);
	regmap_update_bits(priv->regmap, MT6369_AFE_ADDA_MTKAIF_CFG2, BIT(7), 0);

	regmap_update_bits(priv->regmap, MT6369_AUD_TOP_CKPDN_CON0, 0x66, 0x66);
	regmap_update_bits(priv->regmap, MT6369_AUDENC_ANA_CON12, BIT(0), 0);
	regmap_update_bits(priv->regmap, MT6369_AUDDEC_ANA_CON24, BIT(4), BIT(4));

	mt6685_set_dcxo(false);

	regmap_update_bits(priv->regmap, MT6369_AFE_ADDA_MTKAIF_TX_CFG, 0xff, 0x10);
	regmap_write(priv->regmap, MT6369_GPIO_MODE3_CLR, 0x3f);
	regmap_update_bits(priv->regmap, MT6369_GPIO_DIR0, 0x0c, 0x00);
	regmap_write(priv->regmap, MT6369_GPIO_MODE5_CLR, 0x3f);
	regmap_update_bits(priv->regmap, MT6369_GPIO_DIR0, 0xc0, 0x00);
}
EXPORT_SYMBOL_GPL(mt6369_mtkaif_calibration_disable);

void mt6369_set_mtkaif_calibration_phase(struct snd_soc_component *cmpnt,
					 int phase_1, int phase_2, int phase_3)
{
	struct mt6369_priv *priv = snd_soc_component_get_drvdata(cmpnt);

	regmap_update_bits(priv->regmap, MT6369_AFE_ADDA_MTKAIF_CFG0,
			   0x7f, phase_1 & 0x7f);
	regmap_update_bits(priv->regmap, MT6369_AFE_ADDA_MTKAIF_CFG1,
			   0x7f, phase_2 & 0x7f);
	regmap_update_bits(priv->regmap, MT6369_AFE_ADDA_MTKAIF_CFG2,
			   0x7f, phase_3 & 0x7f);
}
EXPORT_SYMBOL_GPL(mt6369_set_mtkaif_calibration_phase);

/* Controls */
static const char *const miso_mux_texts[] = {
	"UL1_CH1", "UL1_CH2", "UL2_CH1", "UL2_CH2"
};

static SOC_ENUM_SINGLE_DECL(miso0_mux_enum, MT6369_AFE_ADDA_MTKAIF_MISO01, 0,
			    miso_mux_texts);
static SOC_ENUM_SINGLE_DECL(miso1_mux_enum, MT6369_AFE_ADDA_MTKAIF_MISO01, 2,
			    miso_mux_texts);

static const struct snd_kcontrol_new mt6369_snd_controls[] = {
	SOC_DOUBLE_R_TLV("Headset Volume", MT6369_ZCD_CON3, MT6369_ZCD_CON4,
			 0, 18, 1, playback_tlv),
	SOC_SINGLE_TLV("Handset Volume", MT6369_ZCD_CON5,
		       0, 18, 1, playback_tlv),
	SOC_SINGLE_TLV("PGA1 Volume", MT6369_AUDENC_ANA_CON1,
		       0, 4, 0, capture_tlv),
	SOC_SINGLE_TLV("PGA2 Volume", MT6369_AUDENC_ANA_CON3,
		       0, 4, 0, capture_tlv),
	SOC_ENUM("MISO0_MUX", miso0_mux_enum),
	SOC_ENUM("MISO1_MUX", miso1_mux_enum),
};

/* DAPM muxes */
static const char *const pga_mux_texts[] = { "None", "AIN0", "AIN1", "AIN2" };
static SOC_ENUM_SINGLE_DECL(pga_l_mux_enum, MT6369_AUDENC_ANA_CON0, 6, pga_mux_texts);
static SOC_ENUM_SINGLE_DECL(pga_r_mux_enum, MT6369_AUDENC_ANA_CON2, 6, pga_mux_texts);
static const struct snd_kcontrol_new pga_l_mux_ctrl = SOC_DAPM_ENUM("PGA L Mux", pga_l_mux_enum);
static const struct snd_kcontrol_new pga_r_mux_ctrl = SOC_DAPM_ENUM("PGA R Mux", pga_r_mux_enum);

static const char *const adc_l_mux_texts[] = { "Idle", "AIN0", "Left Preamplifier", "Idle_1" };
static const char *const adc_r_mux_texts[] = { "Idle", "AIN0", "Right Preamplifier", "Idle_1" };
static SOC_ENUM_SINGLE_DECL(adc_l_mux_enum, MT6369_AUDENC_ANA_CON1, 5, adc_l_mux_texts);
static SOC_ENUM_SINGLE_DECL(adc_r_mux_enum, MT6369_AUDENC_ANA_CON3, 5, adc_r_mux_texts);
static const struct snd_kcontrol_new adc_l_mux_ctrl = SOC_DAPM_ENUM("ADC L Mux", adc_l_mux_enum);
static const struct snd_kcontrol_new adc_r_mux_ctrl = SOC_DAPM_ENUM("ADC R Mux", adc_r_mux_enum);

static const char *const ul_src_mux_texts[] = { "AMIC", "DMIC" };
static SOC_ENUM_SINGLE_DECL(ul_src_mux_enum, MT6369_AFE_UL_SRC_CON0_L, 1, ul_src_mux_texts);
static const struct snd_kcontrol_new ul_src_mux_ctrl = SOC_DAPM_ENUM("UL_SRC_MUX", ul_src_mux_enum);

static const char *const aif_out_mux_texts[] = { "Normal Path", "Sgen" };
static SOC_ENUM_SINGLE_DECL(aif_out_mux_enum, MT6369_AFE_TOP_CON0, 1, aif_out_mux_texts);
static const struct snd_kcontrol_new aif_out_mux_ctrl = SOC_DAPM_ENUM("AIF Out Mux", aif_out_mux_enum);

static const char *const dac_in_mux_texts[] = { "Normal Path", "Sgen" };
static SOC_ENUM_SINGLE_DECL(dac_in_mux_enum, MT6369_AFE_TOP_CON0, 0, dac_in_mux_texts);
static const struct snd_kcontrol_new dac_in_mux_ctrl = SOC_DAPM_ENUM("DAC In Mux", dac_in_mux_enum);

static const char *const rcv_mux_texts[] = { "Open", "Mute", "Voice Playback" };
static SOC_ENUM_SINGLE_VIRT_DECL(rcv_mux_enum, rcv_mux_texts);
static const struct snd_kcontrol_new rcv_mux_ctrl = SOC_DAPM_ENUM("RCV Mux", rcv_mux_enum);

static const char *const hp_mux_texts[] = { "Open", "Audio Playback" };
static SOC_ENUM_SINGLE_VIRT_DECL(hpl_mux_enum, hp_mux_texts);
static SOC_ENUM_SINGLE_VIRT_DECL(hpr_mux_enum, hp_mux_texts);
static const struct snd_kcontrol_new hpl_mux_ctrl = SOC_DAPM_ENUM("HPL Mux", hpl_mux_enum);
static const struct snd_kcontrol_new hpr_mux_ctrl = SOC_DAPM_ENUM("HPR Mux", hpr_mux_enum);

/* DAPM events */
static int mt_dcxo_event(struct snd_soc_dapm_widget *w,
			 struct snd_kcontrol *kcontrol, int event)
{
	switch (event) {
	case SND_SOC_DAPM_PRE_PMU:
		mt6685_set_dcxo(true);
		break;
	case SND_SOC_DAPM_POST_PMD:
		mt6685_set_dcxo(false);
		break;
	default:
		break;
	}
	return 0;
}

static int mt_ul_gpio_event(struct snd_soc_dapm_widget *w,
			    struct snd_kcontrol *kcontrol, int event)
{
	struct snd_soc_component *cmpnt = snd_soc_dapm_to_component(w->dapm);
	struct mt6369_priv *priv = snd_soc_component_get_drvdata(cmpnt);

	switch (event) {
	case SND_SOC_DAPM_PRE_PMU:
		regmap_write(priv->regmap, MT6369_GPIO_MODE5_CLR, 0x3f);
		regmap_write(priv->regmap, MT6369_GPIO_MODE5_SET, 0x09);
		break;
	case SND_SOC_DAPM_POST_PMD:
		regmap_write(priv->regmap, MT6369_GPIO_MODE5_CLR, 0x3f);
		regmap_update_bits(priv->regmap, MT6369_GPIO_DIR0, 0xc0, 0x00);
		break;
	default:
		break;
	}
	return 0;
}

static int mt_dl_gpio_event(struct snd_soc_dapm_widget *w,
			    struct snd_kcontrol *kcontrol, int event)
{
	struct snd_soc_component *cmpnt = snd_soc_dapm_to_component(w->dapm);
	struct mt6369_priv *priv = snd_soc_component_get_drvdata(cmpnt);

	switch (event) {
	case SND_SOC_DAPM_PRE_PMU:
		mt6369_set_playback_gpio(priv);
		break;
	case SND_SOC_DAPM_POST_PMD:
		regmap_write(priv->regmap, MT6369_GPIO_MODE3_CLR, 0x3f);
		regmap_update_bits(priv->regmap, MT6369_GPIO_DIR0, 0x0c, 0x00);
		break;
	default:
		break;
	}
	return 0;
}

static int mt_mic_bias_0_event(struct snd_soc_dapm_widget *w,
			       struct snd_kcontrol *kcontrol, int event)
{
	struct snd_soc_component *cmpnt = snd_soc_dapm_to_component(w->dapm);
	struct mt6369_priv *priv = snd_soc_component_get_drvdata(cmpnt);

	switch (event) {
	case SND_SOC_DAPM_PRE_PMU:
		regmap_update_bits(priv->regmap, MT6369_AUDENC_ANA_CON16, 0xff, 0x01);
		/* 1.9V ACC mode (mic-type = <1 1 1> on KingKong 11) */
		regmap_update_bits(priv->regmap, MT6369_AUDENC_ANA_CON15, 0x70, 0x20);
		regmap_update_bits(priv->regmap, MT6369_AUDENC_ANA_CON15, BIT(2), BIT(2));
		break;
	case SND_SOC_DAPM_POST_PMD:
		regmap_write(priv->regmap, MT6369_AUDENC_ANA_CON15, 0x00);
		regmap_write(priv->regmap, MT6369_AUDENC_ANA_CON16, 0x00);
		break;
	default:
		break;
	}
	return 0;
}

static int mt_mic_bias_1_event(struct snd_soc_dapm_widget *w,
			       struct snd_kcontrol *kcontrol, int event)
{
	struct snd_soc_component *cmpnt = snd_soc_dapm_to_component(w->dapm);
	struct mt6369_priv *priv = snd_soc_component_get_drvdata(cmpnt);

	switch (event) {
	case SND_SOC_DAPM_PRE_PMU:
		regmap_write(priv->regmap, MT6369_AUDENC_ANA_CON18, 0x01);
		regmap_update_bits(priv->regmap, MT6369_AUDENC_ANA_CON17, 0x70, 0x20);
		regmap_update_bits(priv->regmap, MT6369_AUDENC_ANA_CON17, BIT(2), BIT(2));
		break;
	case SND_SOC_DAPM_POST_PMD:
		regmap_update_bits(priv->regmap, MT6369_AUDENC_ANA_CON17, BIT(2), 0);
		regmap_write(priv->regmap, MT6369_AUDENC_ANA_CON18, 0x00);
		break;
	default:
		break;
	}
	return 0;
}

static int mt_dcc_clk_event(struct snd_soc_dapm_widget *w,
			    struct snd_kcontrol *kcontrol, int event)
{
	struct snd_soc_component *cmpnt = snd_soc_dapm_to_component(w->dapm);
	struct mt6369_priv *priv = snd_soc_component_get_drvdata(cmpnt);

	switch (event) {
	case SND_SOC_DAPM_PRE_PMU:
		regmap_update_bits(priv->regmap, MT6369_AFE_DCCLK_CFG1,
				   0xff, 0x03);
		regmap_update_bits(priv->regmap, MT6369_AFE_DCCLK_CFG0,
				   0xf7, 0x22);
		regmap_update_bits(priv->regmap, MT6369_AFE_DCCLK_CFG0,
				   0xf7, 0x20);
		regmap_update_bits(priv->regmap, MT6369_AFE_DCCLK_CFG0,
				   0xf7, 0x21);
		regmap_write(priv->regmap, MT6369_AFE_DCCLK_CFG2, 0x10);
		break;
	case SND_SOC_DAPM_POST_PMD:
		regmap_update_bits(priv->regmap, MT6369_AFE_DCCLK_CFG1,
				   0xff, 0x03);
		regmap_update_bits(priv->regmap, MT6369_AFE_DCCLK_CFG0,
				   0xf7, 0x20);
		regmap_update_bits(priv->regmap, MT6369_AFE_DCCLK_CFG0,
				   0xf7, 0x22);
		break;
	default:
		break;
	}
	return 0;
}

static int mt_sgen_event(struct snd_soc_dapm_widget *w,
			 struct snd_kcontrol *kcontrol, int event)
{
	struct snd_soc_component *cmpnt = snd_soc_dapm_to_component(w->dapm);
	struct mt6369_priv *priv = snd_soc_component_get_drvdata(cmpnt);

	switch (event) {
	case SND_SOC_DAPM_PRE_PMU:
		regmap_write(priv->regmap, MT6369_AFE_DL_SDM_CON4, 0x06);
		regmap_write(priv->regmap, MT6369_AFE_DL_SDM_CON1, 0xcb);
		regmap_write(priv->regmap, MT6369_AFE_DL_SDM_CON0, 0xa1);
		regmap_write(priv->regmap, MT6369_AFE_DL_SDM_CON4, 0x03);
		regmap_write(priv->regmap, MT6369_AFE_DL_SDM_CON4, 0x0b);
		regmap_update_bits(priv->regmap, MT6369_AFE_SGEN_CFG0,
				   0xff, 0x80);
		regmap_update_bits(priv->regmap, MT6369_AFE_SGEN_CFG1,
				   0xff, 0x01);
		regmap_update_bits(priv->regmap, MT6369_AFE_SGEN_CFG2,
				   0xff, 0x00);
		break;
	case SND_SOC_DAPM_POST_PMD:
		regmap_update_bits(priv->regmap, MT6369_AFE_SGEN_CFG0,
				   0xff, 0x40);
		regmap_update_bits(priv->regmap, MT6369_AFE_SGEN_CFG1,
				   0xff, 0x00);
		regmap_write(priv->regmap, MT6369_AFE_DL_SDM_CON4, 0x00);
		regmap_write(priv->regmap, MT6369_AFE_DL_SDM_CON1, 0xcb);
		regmap_write(priv->regmap, MT6369_AFE_DL_SDM_CON0, 0xa0);
		break;
	default:
		break;
	}
	return 0;
}

static int mt_adc_clk_gen_event(struct snd_soc_dapm_widget *w,
				struct snd_kcontrol *kcontrol, int event)
{
	struct snd_soc_component *cmpnt = snd_soc_dapm_to_component(w->dapm);
	struct mt6369_priv *priv = snd_soc_component_get_drvdata(cmpnt);

	switch (event) {
	case SND_SOC_DAPM_PRE_PMU:
		regmap_update_bits(priv->regmap, MT6369_AUDDEC_ANA_CON24,
				   BIT(5), BIT(5));
		if (priv->ul_rate > 48000) {
			regmap_update_bits(priv->regmap, MT6369_AUDENC_ANA_CON6,
					   0x0c, 0x0c);
			regmap_update_bits(priv->regmap, MT6369_AUDENC_ANA_CON6,
					   BIT(0), BIT(0));
		} else {
			regmap_update_bits(priv->regmap, MT6369_AUDENC_ANA_CON6,
					   0x0c, 0);
			regmap_update_bits(priv->regmap, MT6369_AUDENC_ANA_CON6,
					   BIT(1), 0);
		}
		regmap_update_bits(priv->regmap, MT6369_AUDDEC_ANA_CON26,
				   BIT(0), BIT(0));
		regmap_update_bits(priv->regmap, MT6369_AUDDEC_ANA_CON26,
				   BIT(2), BIT(2));
		regmap_update_bits(priv->regmap, MT6369_AUDDEC_ANA_CON26,
				   BIT(5), BIT(5));
		break;
	case SND_SOC_DAPM_POST_PMD:
		regmap_update_bits(priv->regmap, MT6369_AUDDEC_ANA_CON26,
				   BIT(2), 0);
		regmap_update_bits(priv->regmap, MT6369_AUDDEC_ANA_CON26,
				   BIT(5), 0);
		regmap_update_bits(priv->regmap, MT6369_AUDDEC_ANA_CON26,
				   BIT(0), 0);
		regmap_update_bits(priv->regmap, MT6369_AUDENC_ANA_CON6,
				   0x0c, 0);
		regmap_update_bits(priv->regmap, MT6369_AUDENC_ANA_CON6,
				   BIT(1), 0);
		regmap_update_bits(priv->regmap, MT6369_AUDDEC_ANA_CON24,
				   BIT(5), 0);
		break;
	default:
		break;
	}
	return 0;
}

static int mt_pga_l_event(struct snd_soc_dapm_widget *w,
			  struct snd_kcontrol *kcontrol, int event)
{
	struct snd_soc_component *cmpnt = snd_soc_dapm_to_component(w->dapm);
	struct mt6369_priv *priv = snd_soc_component_get_drvdata(cmpnt);

	switch (event) {
	case SND_SOC_DAPM_POST_PMU:
		regmap_update_bits(priv->regmap, MT6369_AUDENC_ANA_CON0, BIT(2), BIT(2));
		usleep_range(1000, 1050);
		break;
	case SND_SOC_DAPM_PRE_PMD:
		regmap_update_bits(priv->regmap, MT6369_AUDENC_ANA_CON0, BIT(2), 0);
		break;
	default:
		break;
	}
	return 0;
}

static int mt_pga_r_event(struct snd_soc_dapm_widget *w,
			  struct snd_kcontrol *kcontrol, int event)
{
	struct snd_soc_component *cmpnt = snd_soc_dapm_to_component(w->dapm);
	struct mt6369_priv *priv = snd_soc_component_get_drvdata(cmpnt);

	switch (event) {
	case SND_SOC_DAPM_POST_PMU:
		regmap_update_bits(priv->regmap, MT6369_AUDENC_ANA_CON2, BIT(2), BIT(2));
		usleep_range(1000, 1050);
		break;
	case SND_SOC_DAPM_PRE_PMD:
		regmap_update_bits(priv->regmap, MT6369_AUDENC_ANA_CON2, BIT(2), 0);
		break;
	default:
		break;
	}
	return 0;
}

static int mt_adc_l_event(struct snd_soc_dapm_widget *w,
			  struct snd_kcontrol *kcontrol, int event)
{
	struct snd_soc_component *cmpnt = snd_soc_dapm_to_component(w->dapm);
	struct mt6369_priv *priv = snd_soc_component_get_drvdata(cmpnt);
	unsigned int val;

	switch (event) {
	case SND_SOC_DAPM_POST_PMU:
		usleep_range(500, 520);
		regmap_read(priv->regmap, MT6369_AUDENC_ANA_CON10, &val);
		if ((val & 0x1f) == 0) {
			regmap_update_bits(priv->regmap, MT6369_AUDENC_ANA_CON1,
					   BIT(4), 0);
			regmap_update_bits(priv->regmap, MT6369_AUDENC_ANA_CON1,
					   BIT(4), BIT(4));
			usleep_range(500, 520);
			regmap_read(priv->regmap, MT6369_AUDENC_ANA_CON10, &val);
		}
		/* Audio L preamplifier DCC precharge off */
		regmap_update_bits(priv->regmap, MT6369_AUDENC_ANA_CON0,
				   BIT(2), 0);
		break;
	default:
		break;
	}
	return 0;
}

static int mt_adc_r_event(struct snd_soc_dapm_widget *w,
			  struct snd_kcontrol *kcontrol, int event)
{
	struct snd_soc_component *cmpnt = snd_soc_dapm_to_component(w->dapm);
	struct mt6369_priv *priv = snd_soc_component_get_drvdata(cmpnt);
	unsigned int val;

	switch (event) {
	case SND_SOC_DAPM_POST_PMU:
		usleep_range(500, 520);
		regmap_read(priv->regmap, MT6369_AUDENC_ANA_CON11, &val);
		if ((val & 0x1f) == 0) {
			regmap_update_bits(priv->regmap, MT6369_AUDENC_ANA_CON3,
					   BIT(4), 0);
			regmap_update_bits(priv->regmap, MT6369_AUDENC_ANA_CON3,
					   BIT(4), BIT(4));
			usleep_range(500, 520);
			regmap_read(priv->regmap, MT6369_AUDENC_ANA_CON11, &val);
		}
		/* Audio R preamplifier DCC precharge off */
		regmap_update_bits(priv->regmap, MT6369_AUDENC_ANA_CON2,
				   BIT(2), 0);
		break;
	default:
		break;
	}
	return 0;
}

static int mt_mtkaif_tx_event(struct snd_soc_dapm_widget *w,
			      struct snd_kcontrol *kcontrol, int event)
{
	struct snd_soc_component *cmpnt = snd_soc_dapm_to_component(w->dapm);
	struct mt6369_priv *priv = snd_soc_component_get_drvdata(cmpnt);

	switch (event) {
	case SND_SOC_DAPM_PRE_PMU:
		/* Enable UL AFE core and MTKAIF TX (protocol 2) */
		regmap_update_bits(priv->regmap, MT6369_AFE_UL_DL_CON0, BIT(0), BIT(0));
		regmap_write(priv->regmap, MT6369_AFE_UL_SRC_CON0_H, 0x00);
		mt6369_mtkaif_tx_enable(priv);
		break;
	case SND_SOC_DAPM_POST_PMD:
		regmap_update_bits(priv->regmap, MT6369_AFE_ADDA_MTKAIF_TX_CFG, 0xff, 0x10);
		break;
	default:
		break;
	}
	return 0;
}

static int mt_ncp_event(struct snd_soc_dapm_widget *w,
			struct snd_kcontrol *kcontrol, int event)
{
	struct snd_soc_component *cmpnt = snd_soc_dapm_to_component(w->dapm);
	struct mt6369_priv *priv = snd_soc_component_get_drvdata(cmpnt);

	switch (event) {
	case SND_SOC_DAPM_PRE_PMU:
		regmap_update_bits(priv->regmap, MT6369_AUDNCP_CLKDIV_CON1, BIT(0), BIT(0));
		regmap_write(priv->regmap, MT6369_AUDNCP_CLKDIV_CON2, 0x2c);
		regmap_update_bits(priv->regmap, MT6369_AUDNCP_CLKDIV_CON0, BIT(0), BIT(0));
		regmap_update_bits(priv->regmap, MT6369_AUDNCP_CLKDIV_CON4, 0x03, 0x03);
		regmap_update_bits(priv->regmap, MT6369_AUDNCP_CLKDIV_CON3, BIT(0), 0);
		usleep_range(250, 270);
		break;
	case SND_SOC_DAPM_POST_PMD:
		regmap_update_bits(priv->regmap, MT6369_AUDNCP_CLKDIV_CON3, BIT(0), BIT(0));
		regmap_update_bits(priv->regmap, MT6369_AUDNCP_CLKDIV_CON1, BIT(0), 0);
		break;
	default:
		break;
	}
	return 0;
}

static int mt_sdm_event(struct snd_soc_dapm_widget *w,
			struct snd_kcontrol *kcontrol, int event)
{
	struct snd_soc_component *cmpnt = snd_soc_dapm_to_component(w->dapm);
	struct mt6369_priv *priv = snd_soc_component_get_drvdata(cmpnt);

	switch (event) {
	case SND_SOC_DAPM_PRE_PMU:
		regmap_update_bits(priv->regmap, MT6369_AFE_UL_DL_CON0, 0xc1, 0x01);
		regmap_update_bits(priv->regmap, MT6369_AFE_DL_SDM_CON4, 0xfd, 0x06);
		regmap_write(priv->regmap, MT6369_AFE_DL_SDM_CON1, 0xcb);
		regmap_write(priv->regmap, MT6369_AFE_DL_SDM_CON0, 0xa1);
		break;
	case SND_SOC_DAPM_POST_PMD:
		regmap_update_bits(priv->regmap, MT6369_AFE_DL_SDM_CON4, 0xfd, 0x00);
		regmap_write(priv->regmap, MT6369_AFE_DL_SDM_CON1, 0xcb);
		regmap_write(priv->regmap, MT6369_AFE_DL_SDM_CON0, 0xa0);
		break;
	default:
		break;
	}
	return 0;
}

static int mt_rcv_event(struct snd_soc_dapm_widget *w,
			struct snd_kcontrol *kcontrol, int event)
{
	struct snd_soc_component *cmpnt = snd_soc_dapm_to_component(w->dapm);
	struct mt6369_priv *priv = snd_soc_component_get_drvdata(cmpnt);
	unsigned int zcd_gain = 0x08;

	switch (event) {
	case SND_SOC_DAPM_PRE_PMU:
		regmap_read(priv->regmap, MT6369_ZCD_CON5, &zcd_gain);
		regmap_update_bits(priv->regmap, MT6369_AUDDEC_ANA_CON5, BIT(0), BIT(0));
		regmap_update_bits(priv->regmap, MT6369_AUDDEC_ANA_CON26, BIT(4), BIT(4));
		regmap_write(priv->regmap, MT6369_AUDDEC_ANA_CON25, 0x55);
		regmap_update_bits(priv->regmap, MT6369_AUDDEC_ANA_CON27, BIT(0), BIT(0));
		usleep_range(100, 120);
		regmap_update_bits(priv->regmap, MT6369_AUDDEC_ANA_CON10, BIT(4), BIT(4));
		regmap_update_bits(priv->regmap, MT6369_AUDDEC_ANA_CON22, BIT(4), 0);
		regmap_update_bits(priv->regmap, MT6369_AUDDEC_ANA_CON21, 0x70, 0x20);
		regmap_write(priv->regmap, MT6369_AUDDEC_ANA_CON23, 0x55);
		regmap_write(priv->regmap, MT6369_AUDDEC_ANA_CON10, 0x90);
		regmap_write(priv->regmap, MT6369_AUDDEC_ANA_CON17, 0x00);
		regmap_write(priv->regmap, MT6369_AUDDEC_ANA_CON18, 0x00);
		regmap_write(priv->regmap, MT6369_AUDDEC_ANA_CON19, 0x00);
		regmap_write(priv->regmap, MT6369_AUDDEC_ANA_CON10, 0x92);
		regmap_write(priv->regmap, MT6369_AUDDEC_ANA_CON10, 0x93);
		regmap_write(priv->regmap, MT6369_ZCD_CON5, zcd_gain & 0x1f);
		regmap_update_bits(priv->regmap, MT6369_AUDDEC_ANA_CON24, BIT(0), BIT(0));
		regmap_update_bits(priv->regmap, MT6369_AUDDEC_ANA_CON0, 0x09, 0x09);
		regmap_write(priv->regmap, MT6369_AUDDEC_ANA_CON16, 0x01);
		regmap_update_bits(priv->regmap, MT6369_AUDDEC_ANA_CON10, 0x0c, 0x08);
		regmap_update_bits(priv->regmap, MT6369_AUDDEC_ANA_CON20, 0x07, 0x02);
		regmap_update_bits(priv->regmap, MT6369_ZCD_CON0, 0x7f, 0x0b);
		break;
	case SND_SOC_DAPM_POST_PMD:
		regmap_update_bits(priv->regmap, MT6369_AUDDEC_ANA_CON10, 0x0c, 0x00);
		regmap_update_bits(priv->regmap, MT6369_AUDDEC_ANA_CON0, 0x09, 0x00);
		regmap_update_bits(priv->regmap, MT6369_AUDDEC_ANA_CON24, BIT(0), 0);
		regmap_write(priv->regmap, MT6369_ZCD_CON5, 0x1f);
		regmap_update_bits(priv->regmap, MT6369_AUDDEC_ANA_CON10, 0x03, 0x00);
		regmap_update_bits(priv->regmap, MT6369_AUDDEC_ANA_CON20, 0x07, 0x04);
		regmap_write(priv->regmap, MT6369_ZCD_CON0, 0x00);
		break;
	default:
		break;
	}
	return 0;
}

static const struct snd_soc_dapm_widget mt6369_dapm_widgets[] = {
	/* Global Clocks & Supplies */
	SND_SOC_DAPM_SUPPLY_S("CLK_BUF", 0, SND_SOC_NOPM, 0, 0,
			      mt_dcxo_event,
			      SND_SOC_DAPM_PRE_PMU | SND_SOC_DAPM_POST_PMD),
	SND_SOC_DAPM_SUPPLY_S("AUDGLB", 1, MT6369_AUDDEC_ANA_CON24, 4, 1, NULL, 0),
	SND_SOC_DAPM_SUPPLY_S("CLKSQ Audio", 5, MT6369_AUDENC_ANA_CON12, 0, 0, NULL, 0),
	SND_SOC_DAPM_SUPPLY_S("AUDNCP_CK", 7, MT6369_AUD_TOP_CKPDN_CON0, 6, 1, NULL, 0),
	SND_SOC_DAPM_SUPPLY_S("ZCD13M_CK", 7, MT6369_AUD_TOP_CKPDN_CON0, 5, 1, NULL, 0),
	SND_SOC_DAPM_SUPPLY_S("AUDIF_CK", 7, MT6369_AUD_TOP_CKPDN_CON0, 2, 1, NULL, 0),
	SND_SOC_DAPM_SUPPLY_S("AUD_CK", 8, MT6369_AUD_TOP_CKPDN_CON0, 1, 1, NULL, 0),
	SND_SOC_DAPM_SUPPLY_S("AUDIO_TOP_PDN_RESERVED", 12, MT6369_AUDIO_TOP_CON0, 0, 1, NULL, 0),
	SND_SOC_DAPM_SUPPLY_S("AUDIO_TOP_PDN_AFE_TESTMODEL", 12, MT6369_AUDIO_TOP_CON0, 1, 1, NULL, 0),
	SND_SOC_DAPM_SUPPLY_S("AUDIO_TOP_PWR_CLK", 12, MT6369_AUDIO_TOP_CON0, 2, 1, NULL, 0),
	SND_SOC_DAPM_SUPPLY_S("AUDIO_TOP_ADDA6_ADC_CTL", 12, MT6369_AUDIO_TOP_CON0, 4, 1, NULL, 0),
	SND_SOC_DAPM_SUPPLY_S("AUDIO_TOP_ADC_CTL", 12, MT6369_AUDIO_TOP_CON0, 5, 1, NULL, 0),
	SND_SOC_DAPM_SUPPLY_S("AUDIO_TOP_DAC_CTL", 12, MT6369_AUDIO_TOP_CON0, 6, 1, NULL, 0),
	SND_SOC_DAPM_SUPPLY_S("AUDIO_TOP_AFE_CTL", 13, MT6369_AUDIO_TOP_CON0, 7, 1, NULL, 0),
	SND_SOC_DAPM_SUPPLY_S("DCC_CLK", 9, SND_SOC_NOPM, 0, 0, mt_dcc_clk_event,
			      SND_SOC_DAPM_PRE_PMU | SND_SOC_DAPM_POST_PMD),
	SND_SOC_DAPM_SUPPLY_S("AFE_ON", 17, MT6369_AFE_UL_DL_CON0, 0, 0, NULL, 0),
	SND_SOC_DAPM_SUPPLY_S("SGEN_EN", 15, SND_SOC_NOPM, 0, 0, mt_sgen_event,
			      SND_SOC_DAPM_PRE_PMU | SND_SOC_DAPM_POST_PMD),
	SND_SOC_DAPM_INPUT("SGEN"),

	SND_SOC_DAPM_SUPPLY("DL_GPIO", SND_SOC_NOPM, 0, 0, mt_dl_gpio_event,
			    SND_SOC_DAPM_PRE_PMU | SND_SOC_DAPM_POST_PMD),
	SND_SOC_DAPM_SUPPLY("UL_GPIO", SND_SOC_NOPM, 0, 0, mt_ul_gpio_event,
			    SND_SOC_DAPM_PRE_PMU | SND_SOC_DAPM_POST_PMD),

	/* Playback Path */
	SND_SOC_DAPM_AIF_IN("AIF1RX", "AIF1 Playback", 0, SND_SOC_NOPM, 0, 0),
	SND_SOC_DAPM_MUX("DAC In Mux", SND_SOC_NOPM, 0, 0, &dac_in_mux_ctrl),
	SND_SOC_DAPM_SUPPLY_S("SDM_FIFO_CLK", 14, MT6369_AFE_DL_SDM_CON4, 1, 0, NULL, 0),
	SND_SOC_DAPM_SUPPLY_S("SDM", 15, SND_SOC_NOPM, 0, 0, mt_sdm_event,
			      SND_SOC_DAPM_PRE_PMU | SND_SOC_DAPM_POST_PMD),
	SND_SOC_DAPM_SUPPLY_S("AFE_DL_SRC", 18, MT6369_AFE_DL_SRC2_CON0_L, 0, 0, NULL, 0),
	SND_SOC_DAPM_SUPPLY_S("NCP", 20, SND_SOC_NOPM, 0, 0, mt_ncp_event,
			      SND_SOC_DAPM_PRE_PMU | SND_SOC_DAPM_POST_PMD),
	SND_SOC_DAPM_DAC("DACL", NULL, SND_SOC_NOPM, 0, 0),
	SND_SOC_DAPM_DAC("DACR", NULL, SND_SOC_NOPM, 0, 0),
	SND_SOC_DAPM_MUX("RCV Mux", SND_SOC_NOPM, 0, 0, &rcv_mux_ctrl),
	SND_SOC_DAPM_MUX("HPL Mux", SND_SOC_NOPM, 0, 0, &hpl_mux_ctrl),
	SND_SOC_DAPM_MUX("HPR Mux", SND_SOC_NOPM, 0, 0, &hpr_mux_ctrl),
	SND_SOC_DAPM_PGA_E("RCV", SND_SOC_NOPM, 0, 0, NULL, 0, mt_rcv_event,
			   SND_SOC_DAPM_PRE_PMU | SND_SOC_DAPM_POST_PMD),
	SND_SOC_DAPM_PGA("HP_L", SND_SOC_NOPM, 0, 0, NULL, 0),
	SND_SOC_DAPM_PGA("HP_R", SND_SOC_NOPM, 0, 0, NULL, 0),
	SND_SOC_DAPM_OUTPUT("EARPIECE"),
	SND_SOC_DAPM_OUTPUT("HEADPHONE"),

	/* Capture Path */
	SND_SOC_DAPM_INPUT("AIN0"),
	SND_SOC_DAPM_INPUT("AIN1"),
	SND_SOC_DAPM_INPUT("AIN2"),
	SND_SOC_DAPM_SUPPLY_S("MIC_BIAS_0", 10, MT6369_AUDENC_ANA_CON15, 0, 0,
			      mt_mic_bias_0_event,
			      SND_SOC_DAPM_PRE_PMU | SND_SOC_DAPM_POST_PMD),
	SND_SOC_DAPM_SUPPLY_S("MIC_BIAS_1", 10, MT6369_AUDENC_ANA_CON17, 0, 0,
			      mt_mic_bias_1_event,
			      SND_SOC_DAPM_PRE_PMU | SND_SOC_DAPM_POST_PMD),
	SND_SOC_DAPM_SUPPLY_S("ADC_CLKGEN", 6, SND_SOC_NOPM, 0, 0,
			      mt_adc_clk_gen_event,
			      SND_SOC_DAPM_PRE_PMU | SND_SOC_DAPM_POST_PMD),
	SND_SOC_DAPM_MUX("PGA_L_Mux", SND_SOC_NOPM, 0, 0, &pga_l_mux_ctrl),
	SND_SOC_DAPM_MUX("PGA_R_Mux", SND_SOC_NOPM, 0, 0, &pga_r_mux_ctrl),
	SND_SOC_DAPM_SUPPLY_S("PGA_L_EN", 37, MT6369_AUDENC_ANA_CON0, 0, 0,
			      mt_pga_l_event,
			      SND_SOC_DAPM_POST_PMU | SND_SOC_DAPM_PRE_PMD),
	SND_SOC_DAPM_SUPPLY_S("PGA_R_EN", 37, MT6369_AUDENC_ANA_CON2, 0, 0,
			      mt_pga_r_event,
			      SND_SOC_DAPM_POST_PMU | SND_SOC_DAPM_PRE_PMD),
	SND_SOC_DAPM_PGA("PGA_L", SND_SOC_NOPM, 0, 0, NULL, 0),
	SND_SOC_DAPM_PGA("PGA_R", SND_SOC_NOPM, 0, 0, NULL, 0),
	SND_SOC_DAPM_MUX("ADC_L_Mux", SND_SOC_NOPM, 0, 0, &adc_l_mux_ctrl),
	SND_SOC_DAPM_MUX("ADC_R_Mux", SND_SOC_NOPM, 0, 0, &adc_r_mux_ctrl),
	SND_SOC_DAPM_SUPPLY_S("ADC_L_EN", 38, MT6369_AUDENC_ANA_CON1, 4, 0,
			      mt_adc_l_event, SND_SOC_DAPM_POST_PMU),
	SND_SOC_DAPM_SUPPLY_S("ADC_R_EN", 38, MT6369_AUDENC_ANA_CON3, 4, 0,
			      mt_adc_r_event, SND_SOC_DAPM_POST_PMU),
	SND_SOC_DAPM_ADC("ADC_L", NULL, SND_SOC_NOPM, 0, 0),
	SND_SOC_DAPM_ADC("ADC_R", NULL, SND_SOC_NOPM, 0, 0),
	SND_SOC_DAPM_MUX("UL_SRC_MUX", SND_SOC_NOPM, 0, 0, &ul_src_mux_ctrl),
	SND_SOC_DAPM_SUPPLY_S("MTKAIF_TX", 39, SND_SOC_NOPM, 0, 0,
			      mt_mtkaif_tx_event,
			      SND_SOC_DAPM_PRE_PMU | SND_SOC_DAPM_POST_PMD),
	SND_SOC_DAPM_SUPPLY_S("UL_SRC", 41, MT6369_AFE_UL_SRC_CON0_L, 0, 0, NULL, 0),
	SND_SOC_DAPM_MUX("AIF Out Mux", SND_SOC_NOPM, 0, 0, &aif_out_mux_ctrl),
	SND_SOC_DAPM_AIF_OUT("AIF1TX", "AIF1 Capture", 0, SND_SOC_NOPM, 0, 0),
};

static const struct snd_soc_dapm_route mt6369_dapm_routes[] = {
	/* Playback */
	{"DAC In Mux", "Normal Path", "AIF1RX"},
	{"DACL", NULL, "DAC In Mux"},
	{"DACR", NULL, "DAC In Mux"},

	{"DACL", NULL, "CLK_BUF"},
	{"DACL", NULL, "AUDGLB"},
	{"DACL", NULL, "CLKSQ Audio"},
	{"DACL", NULL, "AUDNCP_CK"},
	{"DACL", NULL, "ZCD13M_CK"},
	{"DACL", NULL, "AUDIF_CK"},
	{"DACL", NULL, "AUD_CK"},
	{"DACL", NULL, "AUDIO_TOP_PWR_CLK"},
	{"DACL", NULL, "AUDIO_TOP_DAC_CTL"},
	{"DACL", NULL, "AUDIO_TOP_AFE_CTL"},
	{"DACL", NULL, "DL_GPIO"},
	{"DACL", NULL, "SDM_FIFO_CLK"},
	{"DACL", NULL, "SDM"},
	{"DACL", NULL, "AFE_DL_SRC"},
	{"DACL", NULL, "NCP"},

	{"DACR", NULL, "CLK_BUF"},
	{"DACR", NULL, "AUDGLB"},
	{"DACR", NULL, "CLKSQ Audio"},
	{"DACR", NULL, "AUDNCP_CK"},
	{"DACR", NULL, "ZCD13M_CK"},
	{"DACR", NULL, "AUDIF_CK"},
	{"DACR", NULL, "AUD_CK"},
	{"DACR", NULL, "AUDIO_TOP_PWR_CLK"},
	{"DACR", NULL, "AUDIO_TOP_DAC_CTL"},
	{"DACR", NULL, "AUDIO_TOP_AFE_CTL"},
	{"DACR", NULL, "DL_GPIO"},
	{"DACR", NULL, "SDM_FIFO_CLK"},
	{"DACR", NULL, "SDM"},
	{"DACR", NULL, "AFE_DL_SRC"},
	{"DACR", NULL, "NCP"},

	{"RCV Mux", "Voice Playback", "DACL"},
	{"RCV", NULL, "RCV Mux"},
	{"EARPIECE", NULL, "RCV"},

	{"HPL Mux", "Audio Playback", "DACL"},
	{"HPR Mux", "Audio Playback", "DACR"},
	{"HP_L", NULL, "HPL Mux"},
	{"HP_R", NULL, "HPR Mux"},
	{"HEADPHONE", NULL, "HP_L"},
	{"HEADPHONE", NULL, "HP_R"},

	/* Capture */
	{"PGA_L_Mux", "AIN0", "AIN0"},
	{"PGA_L_Mux", "AIN1", "AIN1"},
	{"PGA_L_Mux", "AIN2", "AIN2"},
	{"PGA_R_Mux", "AIN0", "AIN0"},
	{"PGA_R_Mux", "AIN1", "AIN1"},
	{"PGA_R_Mux", "AIN2", "AIN2"},

	{"PGA_L", NULL, "PGA_L_Mux"},
	{"PGA_L", NULL, "PGA_L_EN"},
	{"PGA_L", NULL, "DCC_CLK"},
	{"PGA_R", NULL, "PGA_R_Mux"},
	{"PGA_R", NULL, "PGA_R_EN"},
	{"PGA_R", NULL, "DCC_CLK"},
	{"AIN0", NULL, "MIC_BIAS_0"},
	{"AIN1", NULL, "MIC_BIAS_1"},
	{"AIN2", NULL, "MIC_BIAS_0"},

	{"ADC_L_Mux", "Left Preamplifier", "PGA_L"},
	{"ADC_L_Mux", "AIN0", "AIN0"},
	{"ADC_R_Mux", "Right Preamplifier", "PGA_R"},
	{"ADC_R_Mux", "AIN0", "AIN0"},

	{"ADC_L", NULL, "ADC_L_Mux"},
	{"ADC_L", NULL, "ADC_L_EN"},
	{"ADC_L", NULL, "ADC_CLKGEN"},
	{"ADC_R", NULL, "ADC_R_Mux"},
	{"ADC_R", NULL, "ADC_R_EN"},
	{"ADC_R", NULL, "ADC_L_EN"},
	{"ADC_R", NULL, "ADC_CLKGEN"},

	{"UL_SRC_MUX", "AMIC", "ADC_L"},
	{"UL_SRC_MUX", "AMIC", "ADC_R"},

	{"SGEN", NULL, "SGEN_EN"},
	{"SGEN", NULL, "AUDIO_TOP_PDN_AFE_TESTMODEL"},
	{"AIF Out Mux", "Normal Path", "UL_SRC_MUX"},
	{"AIF Out Mux", "Sgen", "SGEN"},
	{"AIF1TX", NULL, "AIF Out Mux"},
	{"AIF1TX", NULL, "CLK_BUF"},
	{"AIF1TX", NULL, "AUDGLB"},
	{"AIF1TX", NULL, "CLKSQ Audio"},
	{"AIF1TX", NULL, "AUDIF_CK"},
	{"AIF1TX", NULL, "AUD_CK"},
	{"AIF1TX", NULL, "AUDIO_TOP_PDN_RESERVED"},
	{"AIF1TX", NULL, "AUDIO_TOP_PWR_CLK"},
	{"AIF1TX", NULL, "AUDIO_TOP_ADDA6_ADC_CTL"},
	{"AIF1TX", NULL, "AUDIO_TOP_ADC_CTL"},
	{"AIF1TX", NULL, "AUDIO_TOP_AFE_CTL"},
	{"AIF1TX", NULL, "AFE_ON"},
	{"AIF1TX", NULL, "UL_GPIO"},
	{"AIF1TX", NULL, "MTKAIF_TX"},
	{"AIF1TX", NULL, "UL_SRC"},
};

static int mt6369_codec_dai_hw_params(struct snd_pcm_substream *substream,
				      struct snd_pcm_hw_params *params,
				      struct snd_soc_dai *dai)
{
	struct mt6369_priv *priv = snd_soc_component_get_drvdata(dai->component);
	unsigned int rate = params_rate(params);

	if (substream->stream == SNDRV_PCM_STREAM_PLAYBACK)
		priv->dl_rate = rate;
	else
		priv->ul_rate = rate;

	return 0;
}

static const struct snd_soc_dai_ops mt6369_dai_ops = {
	.hw_params = mt6369_codec_dai_hw_params,
};

#define MT6369_RATES (SNDRV_PCM_RATE_8000_48000 | \
		      SNDRV_PCM_RATE_96000 | \
		      SNDRV_PCM_RATE_192000)

#define MT6369_FORMATS (SNDRV_PCM_FMTBIT_S16_LE | \
			SNDRV_PCM_FMTBIT_S24_LE | \
			SNDRV_PCM_FMTBIT_S32_LE)

static struct snd_soc_dai_driver mt6369_dai_driver[] = {
	{
		.name = "mt6369-snd-codec-aif1",
		.id = MT6369_DAI_AIF1,
		.playback = {
			.stream_name = "AIF1 Playback",
			.channels_min = 1,
			.channels_max = 2,
			.rates = MT6369_RATES,
			.formats = MT6369_FORMATS,
		},
		.capture = {
			.stream_name = "AIF1 Capture",
			.channels_min = 1,
			.channels_max = 2,
			.rates = MT6369_RATES,
			.formats = MT6369_FORMATS,
		},
		.ops = &mt6369_dai_ops,
	},
};

static int mt6369_codec_init_reg(struct mt6369_priv *priv)
{
	unsigned int cid_lo = 0, cid_hi = 0;

	mt6685_set_dcxo(true);

	regmap_read(priv->regmap, MT6369_HWCID_L, &cid_lo);
	regmap_read(priv->regmap, MT6369_HWCID_H, &cid_hi);

	/* Stock mt6369_codec_probe hardware initialization sequence */
	regmap_update_bits(priv->regmap, MT6369_AUDENC_ANA_CON12, BIT(1), 0);
	regmap_update_bits(priv->regmap, MT6369_AUDDEC_ANA_CON1, 0x30, 0x30);
	regmap_update_bits(priv->regmap, MT6369_AUDDEC_ANA_CON10, BIT(4), BIT(4));
	regmap_update_bits(priv->regmap, MT6369_AUDDEC_ANA_CON12, BIT(4), BIT(4));
	regmap_update_bits(priv->regmap, MT6369_AUDENC_ANA_CON21, 0xf0, 0x20);

	/* Pad SMT & drive strength for MTKAIF pins */
	regmap_update_bits(priv->regmap, MT6369_SMT_CON1, 0xff, 0xfc);
	regmap_update_bits(priv->regmap, MT6369_SMT_CON2, 0x0f, 0x0f);
	regmap_update_bits(priv->regmap, MT6369_DRV_CON2, 0xff, 0x88);
	regmap_update_bits(priv->regmap, MT6369_DRV_CON3, 0xff, 0x88);
	regmap_update_bits(priv->regmap, MT6369_DRV_CON4, 0xff, 0x88);
	regmap_update_bits(priv->regmap, MT6369_DRV_CON5, 0xff, 0x88);

	/* Default MTKAIF GPIO state */
	regmap_write(priv->regmap, MT6369_GPIO_MODE3_CLR, 0x3f);
	regmap_update_bits(priv->regmap, MT6369_GPIO_DIR0, 0x0c, 0x00);
	regmap_write(priv->regmap, MT6369_GPIO_MODE5_CLR, 0x3f);
	regmap_update_bits(priv->regmap, MT6369_GPIO_DIR0, 0xc0, 0x00);

	regmap_update_bits(priv->regmap, MT6369_AFE_ADDA_MTKAIF_MISC, 0x24, 0x00);
	regmap_update_bits(priv->regmap, MT6369_AUDDEC_ANA_CON20, 0x07, 0x04);
	regmap_write(priv->regmap, MT6369_ZCD_CON0, 0x00);

	mt6685_set_dcxo(false);

	regmap_update_bits(priv->regmap, MT6369_AUDDEC_ANA_CON14, BIT(6), BIT(6));
	regmap_update_bits(priv->regmap, MT6369_AUDENC_ANA_CON0, BIT(1), BIT(1));
	regmap_update_bits(priv->regmap, MT6369_AUDENC_ANA_CON2, BIT(1), BIT(1));

	/*
	 * Set safe default routing for internal analog mics (AIN0 -> PGA_L ->
	 * ADC_L, AIN2 -> PGA_R -> ADC_R, +18 dB PGA gain, MISO0=UL1_CH1,
	 * MISO1=UL1_CH2) and handset volume (-4 dB); all adjustable via amixer.
	 */
	regmap_update_bits(priv->regmap, MT6369_AUDENC_ANA_CON0, 0xc0, 0x40);
	regmap_update_bits(priv->regmap, MT6369_AUDENC_ANA_CON2, 0xc0, 0xc0);
	regmap_update_bits(priv->regmap, MT6369_AUDENC_ANA_CON1, 0x67, 0x43);
	regmap_update_bits(priv->regmap, MT6369_AUDENC_ANA_CON3, 0x67, 0x43);
	regmap_write(priv->regmap, MT6369_AFE_ADDA_MTKAIF_MISO01, 0x04);
	regmap_write(priv->regmap, MT6369_ZCD_CON5, 0x08);

	dev_info(priv->dev, "MT6369 audio codec initialized (CID=0x%02x%02x)\n",
		 cid_hi, cid_lo);
	return 0;
}

static int mt6369_codec_probe(struct snd_soc_component *cmpnt)
{
	struct mt6369_priv *priv = snd_soc_component_get_drvdata(cmpnt);

	snd_soc_component_init_regmap(cmpnt, priv->regmap);
	return mt6369_codec_init_reg(priv);
}

static const struct snd_soc_component_driver mt6369_soc_component_driver = {
	.name = "mt6369-sound",
	.probe = mt6369_codec_probe,
	.controls = mt6369_snd_controls,
	.num_controls = ARRAY_SIZE(mt6369_snd_controls),
	.dapm_widgets = mt6369_dapm_widgets,
	.num_dapm_widgets = ARRAY_SIZE(mt6369_dapm_widgets),
	.dapm_routes = mt6369_dapm_routes,
	.num_dapm_routes = ARRAY_SIZE(mt6369_dapm_routes),
};

static int mt6369_platform_driver_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct mt6369_priv *priv;
	int ret;

	priv = devm_kzalloc(dev, sizeof(*priv), GFP_KERNEL);
	if (!priv)
		return -ENOMEM;

	priv->regmap = dev_get_regmap(dev->parent, NULL);
	if (!priv->regmap)
		return dev_err_probe(dev, -ENODEV,
				     "failed to get parent MT6369 SPMI regmap\n");

	priv->dev = dev;
	priv->mtkaif_protocol = MT6369_MTKAIF_PROTOCOL_2_CLK_P2;
	of_property_read_u32_array(dev->of_node, "mediatek,mic-type",
				   priv->mic_type, ARRAY_SIZE(priv->mic_type));
	platform_set_drvdata(pdev, priv);

	ret = devm_snd_soc_register_component(dev,
					      &mt6369_soc_component_driver,
					      mt6369_dai_driver,
					      ARRAY_SIZE(mt6369_dai_driver));
	if (ret)
		return dev_err_probe(dev, ret,
				     "failed to register MT6369 codec component\n");

	return 0;
}

static const struct of_device_id mt6369_of_match[] = {
	{ .compatible = "mediatek,mt6369-sound" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, mt6369_of_match);

static struct platform_driver mt6369_platform_driver = {
	.driver = {
		.name = "mt6369-sound",
		.of_match_table = mt6369_of_match,
	},
	.probe = mt6369_platform_driver_probe,
};
module_platform_driver(mt6369_platform_driver);

MODULE_DESCRIPTION("MediaTek MT6369 SPMI PMIC ALSA SoC codec driver");
MODULE_LICENSE("GPL");
