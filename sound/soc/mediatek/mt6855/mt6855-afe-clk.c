// SPDX-License-Identifier: GPL-2.0
/*
 * mt6855-afe-clk.c  --  MediaTek MT6855 AFE clock control
 *
 * Clock names and enable/tuner sequences verified against the stock
 * vendor_boot_a DTB and snd-soc-mt6855-afe.ko on Cubot KingKong 11.
 */

#include <linux/arm-smccc.h>
#include <linux/clk.h>
#include <linux/regmap.h>

#include "mt6855-afe-clk.h"
#include "mt6855-afe-common.h"

static const char *const aud_clks[CLK_NUM] = {
	[CLK_AFE] = "aud_afe_clk",
	[CLK_DAC] = "aud_dac_clk",
	[CLK_DAC_PREDIS] = "aud_dac_predis_clk",
	[CLK_ADC] = "aud_adc_clk",
	[CLK_DAC_HIRES] = "aud_dac_hires_clk",
	[CLK_ADC_HIRES] = "aud_adc_hires_clk",
	[CLK_APLL22M] = "aud_apll22m_clk",
	[CLK_APLL24M] = "aud_apll24m_clk",
	[CLK_APLL1_TUNER] = "aud_apll1_tuner_clk",
	[CLK_APLL2_TUNER] = "aud_apll2_tuner_clk",
	[CLK_I2S3_BCLK] = "aud_i2s3_bclk",
	[CLK_APMIXED_APLL1] = "aud_clk_apmixed_apll1",
	[CLK_APMIXED_APLL2] = "aud_clk_apmixed_apll2",
	[CLK_MUX_AUDIO] = "top_mux_audio",
	[CLK_MUX_AUDIOINTBUS] = "top_mux_audio_int",
	[CLK_TOP_MUX_AUD_1] = "top_mux_aud_1",
	[CLK_TOP_APLL1_CK] = "top_apll1_ck",
	[CLK_TOP_MUX_AUD_2] = "top_mux_aud_2",
	[CLK_TOP_APLL2_CK] = "top_apll2_ck",
	[CLK_TOP_MUX_AUD_ENG1] = "top_mux_aud_eng1",
	[CLK_TOP_APLL1_D4] = "top_apll1_d4",
	[CLK_TOP_MUX_AUD_ENG2] = "top_mux_aud_eng2",
	[CLK_TOP_APLL2_D4] = "top_apll2_d4",
	[CLK_TOP_I2S0_M_SEL] = "top_i2s0_m_sel",
	[CLK_TOP_I2S3_M_SEL] = "top_i2s3_m_sel",
	[CLK_TOP_APLL12_DIV0] = "top_apll12_div0",
	[CLK_TOP_APLL12_DIV3] = "top_apll12_div3",
	[CLK_TOP_MUX_AUDIO_H] = "top_mux_audio_h",
	[CLK_CLK26M] = "top_clk26m_clk",
	[CLK_PERAO_AUDIO_SLV] = "aud_slv_ck_peri",
	[CLK_PERAO_AUDIO_MST] = "aud_mst_ck_peri",
	[CLK_PERAO_AUDIO_INTBUS] = "aud_intbus_ck_peri",
};

static int apll1_mux_setting(struct mtk_base_afe *afe, bool enable)
{
	struct mt6855_afe_private *afe_priv = afe->platform_priv;
	int ret;

	if (enable) {
		ret = clk_prepare_enable(afe_priv->clk[CLK_TOP_MUX_AUD_1]);
		if (ret)
			return ret;

		ret = clk_set_parent(afe_priv->clk[CLK_TOP_MUX_AUD_1],
				     afe_priv->clk[CLK_TOP_APLL1_CK]);
		if (ret)
			goto err_disable_aud_1;

		/* 180.6336 MHz / 4 = 45.1584 MHz */
		ret = clk_prepare_enable(afe_priv->clk[CLK_TOP_MUX_AUD_ENG1]);
		if (ret)
			goto err_reparent_aud_1;

		ret = clk_set_parent(afe_priv->clk[CLK_TOP_MUX_AUD_ENG1],
				     afe_priv->clk[CLK_TOP_APLL1_D4]);
		if (ret)
			goto err_disable_eng1;
	} else {
		clk_set_parent(afe_priv->clk[CLK_TOP_MUX_AUD_ENG1],
			       afe_priv->clk[CLK_CLK26M]);
		clk_disable_unprepare(afe_priv->clk[CLK_TOP_MUX_AUD_ENG1]);

		clk_set_parent(afe_priv->clk[CLK_TOP_MUX_AUD_1],
			       afe_priv->clk[CLK_CLK26M]);
		clk_disable_unprepare(afe_priv->clk[CLK_TOP_MUX_AUD_1]);
	}

	return 0;

err_disable_eng1:
	clk_disable_unprepare(afe_priv->clk[CLK_TOP_MUX_AUD_ENG1]);
err_reparent_aud_1:
	clk_set_parent(afe_priv->clk[CLK_TOP_MUX_AUD_1],
		       afe_priv->clk[CLK_CLK26M]);
err_disable_aud_1:
	clk_disable_unprepare(afe_priv->clk[CLK_TOP_MUX_AUD_1]);
	return ret;
}

static int apll2_mux_setting(struct mtk_base_afe *afe, bool enable)
{
	struct mt6855_afe_private *afe_priv = afe->platform_priv;
	int ret;

	if (enable) {
		ret = clk_prepare_enable(afe_priv->clk[CLK_TOP_MUX_AUD_2]);
		if (ret)
			return ret;

		ret = clk_set_parent(afe_priv->clk[CLK_TOP_MUX_AUD_2],
				     afe_priv->clk[CLK_TOP_APLL2_CK]);
		if (ret)
			goto err_disable_aud_2;

		/* 196.608 MHz / 4 = 49.152 MHz */
		ret = clk_prepare_enable(afe_priv->clk[CLK_TOP_MUX_AUD_ENG2]);
		if (ret)
			goto err_reparent_aud_2;

		ret = clk_set_parent(afe_priv->clk[CLK_TOP_MUX_AUD_ENG2],
				     afe_priv->clk[CLK_TOP_APLL2_D4]);
		if (ret)
			goto err_disable_eng2;
	} else {
		clk_set_parent(afe_priv->clk[CLK_TOP_MUX_AUD_ENG2],
			       afe_priv->clk[CLK_CLK26M]);
		clk_disable_unprepare(afe_priv->clk[CLK_TOP_MUX_AUD_ENG2]);

		clk_set_parent(afe_priv->clk[CLK_TOP_MUX_AUD_2],
			       afe_priv->clk[CLK_CLK26M]);
		clk_disable_unprepare(afe_priv->clk[CLK_TOP_MUX_AUD_2]);
	}

	return 0;

err_disable_eng2:
	clk_disable_unprepare(afe_priv->clk[CLK_TOP_MUX_AUD_ENG2]);
err_reparent_aud_2:
	clk_set_parent(afe_priv->clk[CLK_TOP_MUX_AUD_2],
		       afe_priv->clk[CLK_CLK26M]);
err_disable_aud_2:
	clk_disable_unprepare(afe_priv->clk[CLK_TOP_MUX_AUD_2]);
	return ret;
}

int mt6855_afe_enable_clock(struct mtk_base_afe *afe)
{
	struct mt6855_afe_private *afe_priv = afe->platform_priv;
	struct arm_smccc_res res;
	int ret;

	ret = clk_prepare_enable(afe_priv->clk[CLK_PERAO_AUDIO_INTBUS]);
	if (ret)
		return ret;

	ret = clk_prepare_enable(afe_priv->clk[CLK_PERAO_AUDIO_SLV]);
	if (ret)
		goto err_intbus;

	ret = clk_prepare_enable(afe_priv->clk[CLK_PERAO_AUDIO_MST]);
	if (ret)
		goto err_slv;

	ret = clk_prepare_enable(afe_priv->clk[CLK_MUX_AUDIO]);
	if (ret)
		goto err_mst;

	ret = clk_set_parent(afe_priv->clk[CLK_MUX_AUDIO],
			     afe_priv->clk[CLK_CLK26M]);
	if (ret)
		goto err_mux_audio;

	ret = clk_prepare_enable(afe_priv->clk[CLK_MUX_AUDIOINTBUS]);
	if (ret)
		goto err_mux_audio;

	ret = clk_set_parent(afe_priv->clk[CLK_MUX_AUDIOINTBUS],
			     afe_priv->clk[CLK_CLK26M]);
	if (ret)
		goto err_mux_intbus;

	ret = clk_set_parent(afe_priv->clk[CLK_TOP_MUX_AUDIO_H],
			     afe_priv->clk[CLK_TOP_APLL2_CK]);
	if (ret)
		goto err_mux_intbus;

	ret = clk_prepare_enable(afe_priv->clk[CLK_AFE]);
	if (ret)
		goto err_mux_intbus;

	arm_smccc_smc(MTK_SIP_AUDIO_CONTROL,
		      MTK_AUDIO_SMC_OP_DOMAIN_SIDEBANDS,
		      0, 0, 0, 0, 0, 0, &res);

	return 0;

err_mux_intbus:
	clk_disable_unprepare(afe_priv->clk[CLK_MUX_AUDIOINTBUS]);
err_mux_audio:
	clk_disable_unprepare(afe_priv->clk[CLK_MUX_AUDIO]);
err_mst:
	clk_disable_unprepare(afe_priv->clk[CLK_PERAO_AUDIO_MST]);
err_slv:
	clk_disable_unprepare(afe_priv->clk[CLK_PERAO_AUDIO_SLV]);
err_intbus:
	clk_disable_unprepare(afe_priv->clk[CLK_PERAO_AUDIO_INTBUS]);
	return ret;
}

void mt6855_afe_disable_clock(struct mtk_base_afe *afe)
{
	struct mt6855_afe_private *afe_priv = afe->platform_priv;

	clk_disable_unprepare(afe_priv->clk[CLK_AFE]);
	clk_set_parent(afe_priv->clk[CLK_MUX_AUDIOINTBUS],
		       afe_priv->clk[CLK_CLK26M]);
	clk_disable_unprepare(afe_priv->clk[CLK_MUX_AUDIOINTBUS]);
	clk_disable_unprepare(afe_priv->clk[CLK_MUX_AUDIO]);
	clk_disable_unprepare(afe_priv->clk[CLK_PERAO_AUDIO_MST]);
	clk_disable_unprepare(afe_priv->clk[CLK_PERAO_AUDIO_SLV]);
	clk_disable_unprepare(afe_priv->clk[CLK_PERAO_AUDIO_INTBUS]);
}

int mt6855_apll1_enable(struct mtk_base_afe *afe)
{
	struct mt6855_afe_private *afe_priv = afe->platform_priv;
	int ret;

	ret = apll1_mux_setting(afe, true);
	if (ret)
		return ret;

	ret = clk_prepare_enable(afe_priv->clk[CLK_APLL22M]);
	if (ret)
		goto err_mux;

	ret = clk_prepare_enable(afe_priv->clk[CLK_APLL1_TUNER]);
	if (ret)
		goto err_22m;

	regmap_update_bits(afe->regmap, AFE_APLL1_TUNER_CFG,
			   0x0000fff7, 0x00000372);
	regmap_update_bits(afe->regmap, AFE_APLL1_TUNER_CFG, BIT(0), BIT(0));

	regmap_update_bits(afe->regmap, AFE_HD_ENGEN_ENABLE,
			   AFE_HD_ENGEN_22M_ON, AFE_HD_ENGEN_22M_ON);
	return 0;

err_22m:
	clk_disable_unprepare(afe_priv->clk[CLK_APLL22M]);
err_mux:
	apll1_mux_setting(afe, false);
	return ret;
}

void mt6855_apll1_disable(struct mtk_base_afe *afe)
{
	struct mt6855_afe_private *afe_priv = afe->platform_priv;

	regmap_update_bits(afe->regmap, AFE_HD_ENGEN_ENABLE,
			   AFE_HD_ENGEN_22M_ON, 0);
	regmap_update_bits(afe->regmap, AFE_APLL1_TUNER_CFG, BIT(0), 0);

	clk_disable_unprepare(afe_priv->clk[CLK_APLL1_TUNER]);
	clk_disable_unprepare(afe_priv->clk[CLK_APLL22M]);

	apll1_mux_setting(afe, false);
}

int mt6855_apll2_enable(struct mtk_base_afe *afe)
{
	struct mt6855_afe_private *afe_priv = afe->platform_priv;
	int ret;

	ret = apll2_mux_setting(afe, true);
	if (ret)
		return ret;

	ret = clk_prepare_enable(afe_priv->clk[CLK_APLL24M]);
	if (ret)
		goto err_mux;

	ret = clk_prepare_enable(afe_priv->clk[CLK_APLL2_TUNER]);
	if (ret)
		goto err_24m;

	regmap_update_bits(afe->regmap, AFE_APLL2_TUNER_CFG,
			   0x0000fff7, 0x00000374);
	regmap_update_bits(afe->regmap, AFE_APLL2_TUNER_CFG, BIT(0), BIT(0));

	regmap_update_bits(afe->regmap, AFE_HD_ENGEN_ENABLE,
			   AFE_HD_ENGEN_24M_ON, AFE_HD_ENGEN_24M_ON);
	return 0;

err_24m:
	clk_disable_unprepare(afe_priv->clk[CLK_APLL24M]);
err_mux:
	apll2_mux_setting(afe, false);
	return ret;
}

void mt6855_apll2_disable(struct mtk_base_afe *afe)
{
	struct mt6855_afe_private *afe_priv = afe->platform_priv;

	regmap_update_bits(afe->regmap, AFE_HD_ENGEN_ENABLE,
			   AFE_HD_ENGEN_24M_ON, 0);
	regmap_update_bits(afe->regmap, AFE_APLL2_TUNER_CFG, BIT(0), 0);

	clk_disable_unprepare(afe_priv->clk[CLK_APLL2_TUNER]);
	clk_disable_unprepare(afe_priv->clk[CLK_APLL24M]);

	apll2_mux_setting(afe, false);
}

int mt6855_get_apll_rate(struct mtk_base_afe *afe, int apll)
{
	return (apll == MT6855_APLL1) ? 180633600 : 196608000;
}

int mt6855_get_apll_by_rate(struct mtk_base_afe *afe, int rate)
{
	return ((rate % 8000) == 0) ? MT6855_APLL2 : MT6855_APLL1;
}

int mt6855_get_apll_by_name(struct mtk_base_afe *afe, const char *name)
{
	if (strcmp(name, APLL1_W_NAME) == 0)
		return MT6855_APLL1;
	return MT6855_APLL2;
}

struct mt6855_mck_div {
	int m_sel_id;
	int div_clk_id;
};

static const struct mt6855_mck_div mck_div[MT6855_MCK_NUM] = {
	[MT6855_I2S0_MCK] = {
		.m_sel_id = CLK_TOP_I2S0_M_SEL,
		.div_clk_id = CLK_TOP_APLL12_DIV0,
	},
	[MT6855_I2S3_MCK] = {
		.m_sel_id = CLK_TOP_I2S3_M_SEL,
		.div_clk_id = CLK_TOP_APLL12_DIV3,
	},
};

int mt6855_mck_enable(struct mtk_base_afe *afe, int mck_id, int rate)
{
	struct mt6855_afe_private *afe_priv = afe->platform_priv;
	int apll = mt6855_get_apll_by_rate(afe, rate);
	int apll_clk_id = (apll == MT6855_APLL1) ?
			  CLK_TOP_MUX_AUD_1 : CLK_TOP_MUX_AUD_2;
	int m_sel_id = mck_div[mck_id].m_sel_id;
	int div_clk_id = mck_div[mck_id].div_clk_id;
	int ret;

	ret = clk_prepare_enable(afe_priv->clk[m_sel_id]);
	if (ret)
		return ret;

	ret = clk_set_parent(afe_priv->clk[m_sel_id],
			     afe_priv->clk[apll_clk_id]);
	if (ret)
		goto err_m_sel;

	ret = clk_prepare_enable(afe_priv->clk[div_clk_id]);
	if (ret)
		goto err_m_sel;

	ret = clk_set_rate(afe_priv->clk[div_clk_id], rate);
	if (ret)
		goto err_div;

	afe_priv->mck_ref_cnt[mck_id]++;
	return 0;

err_div:
	clk_disable_unprepare(afe_priv->clk[div_clk_id]);
err_m_sel:
	clk_disable_unprepare(afe_priv->clk[m_sel_id]);
	return ret;
}

void mt6855_mck_disable(struct mtk_base_afe *afe, int mck_id)
{
	struct mt6855_afe_private *afe_priv = afe->platform_priv;
	int m_sel_id = mck_div[mck_id].m_sel_id;
	int div_clk_id = mck_div[mck_id].div_clk_id;

	if (afe_priv->mck_ref_cnt[mck_id] <= 0)
		return;

	afe_priv->mck_ref_cnt[mck_id]--;
	clk_disable_unprepare(afe_priv->clk[div_clk_id]);
	clk_disable_unprepare(afe_priv->clk[m_sel_id]);
}

int mt6855_init_clock(struct mtk_base_afe *afe)
{
	struct mt6855_afe_private *afe_priv = afe->platform_priv;
	int i;

	afe_priv->clk = devm_kcalloc(afe->dev, CLK_NUM, sizeof(*afe_priv->clk),
				     GFP_KERNEL);
	if (!afe_priv->clk)
		return -ENOMEM;

	for (i = 0; i < CLK_NUM; i++) {
		afe_priv->clk[i] = devm_clk_get(afe->dev, aud_clks[i]);
		if (IS_ERR(afe_priv->clk[i]))
			return dev_err_probe(afe->dev,
					     PTR_ERR(afe_priv->clk[i]),
					     "failed to get clk %s\n",
					     aud_clks[i]);
	}

	return 0;
}
