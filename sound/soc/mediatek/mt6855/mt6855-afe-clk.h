/* SPDX-License-Identifier: GPL-2.0 */
/*
 * mt6855-afe-clk.h  --  MediaTek MT6855 AFE clock control
 */

#ifndef _MT6855_AFE_CLK_H_
#define _MT6855_AFE_CLK_H_

struct mtk_base_afe;

#define APLL1_W_NAME "APLL1"
#define APLL2_W_NAME "APLL2"

enum {
	CLK_AFE,
	CLK_DAC,
	CLK_DAC_PREDIS,
	CLK_ADC,
	CLK_DAC_HIRES,
	CLK_ADC_HIRES,
	CLK_APLL22M,
	CLK_APLL24M,
	CLK_APLL1_TUNER,
	CLK_APLL2_TUNER,
	CLK_I2S3_BCLK,
	CLK_APMIXED_APLL1,
	CLK_APMIXED_APLL2,
	CLK_MUX_AUDIO,
	CLK_MUX_AUDIOINTBUS,
	CLK_TOP_MUX_AUD_1,
	CLK_TOP_APLL1_CK,
	CLK_TOP_MUX_AUD_2,
	CLK_TOP_APLL2_CK,
	CLK_TOP_MUX_AUD_ENG1,
	CLK_TOP_APLL1_D4,
	CLK_TOP_MUX_AUD_ENG2,
	CLK_TOP_APLL2_D4,
	CLK_TOP_I2S0_M_SEL,
	CLK_TOP_I2S3_M_SEL,
	CLK_TOP_APLL12_DIV0,
	CLK_TOP_APLL12_DIV3,
	CLK_TOP_MUX_AUDIO_H,
	CLK_CLK26M,
	CLK_PERAO_AUDIO_SLV,
	CLK_PERAO_AUDIO_MST,
	CLK_PERAO_AUDIO_INTBUS,
	CLK_NUM,
};

int mt6855_init_clock(struct mtk_base_afe *afe);
int mt6855_afe_enable_clock(struct mtk_base_afe *afe);
void mt6855_afe_disable_clock(struct mtk_base_afe *afe);

int mt6855_apll1_enable(struct mtk_base_afe *afe);
void mt6855_apll1_disable(struct mtk_base_afe *afe);
int mt6855_apll2_enable(struct mtk_base_afe *afe);
void mt6855_apll2_disable(struct mtk_base_afe *afe);

int mt6855_get_apll_rate(struct mtk_base_afe *afe, int apll);
int mt6855_get_apll_by_rate(struct mtk_base_afe *afe, int rate);
int mt6855_get_apll_by_name(struct mtk_base_afe *afe, const char *name);

int mt6855_mck_enable(struct mtk_base_afe *afe, int mck_id, int rate);
void mt6855_mck_disable(struct mtk_base_afe *afe, int mck_id);

#endif /* _MT6855_AFE_CLK_H_ */
