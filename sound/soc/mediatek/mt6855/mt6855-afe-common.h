/* SPDX-License-Identifier: GPL-2.0 */
/*
 * mt6855-afe-common.h  --  MediaTek MT6855 audio driver definitions
 */

#ifndef _MT6855_AFE_COMMON_H_
#define _MT6855_AFE_COMMON_H_

#include <linux/clk.h>
#include <linux/pinctrl/consumer.h>
#include <sound/soc.h>

#include "../common/mtk-base-afe.h"
#include "mt6855-reg.h"

enum {
	MT6855_MEMIF_DL1,
	MT6855_MEMIF_DL2,
	MT6855_MEMIF_DL3,
	MT6855_MEMIF_VUL12,
	MT6855_MEMIF_VUL2,
	MT6855_MEMIF_MOD_DAI,
	MT6855_MEMIF_NUM,
	MT6855_DAI_I2S_0 = MT6855_MEMIF_NUM,
	MT6855_DAI_I2S_3,
	MT6855_DAI_ADDA,
	MT6855_DAI_PCM_2,
	MT6855_DAI_HOSTLESS_SPEECH,
	MT6855_DAI_NUM,
};

enum {
	MT6855_IRQ_0,
	MT6855_IRQ_1,
	MT6855_IRQ_2,
	MT6855_IRQ_11,
	MT6855_IRQ_13,
	MT6855_IRQ_14,
	MT6855_IRQ_NUM,
};

enum {
	MT6855_APLL1 = 0,
	MT6855_APLL2,
};

enum {
	MT6855_I2S0_MCK = 0,
	MT6855_I2S3_MCK,
	MT6855_MCK_NUM,
};

enum {
	MT6855_MEMIF_PBUF_SIZE_32_BYTES,
	MT6855_MEMIF_PBUF_SIZE_64_BYTES,
	MT6855_MEMIF_PBUF_SIZE_128_BYTES,
	MT6855_MEMIF_PBUF_SIZE_256_BYTES,
};

enum {
	MT6855_AFE_GPIO_I2S0_OFF = 0,
	MT6855_AFE_GPIO_I2S0_ON,
	MT6855_AFE_GPIO_I2S3_OFF,
	MT6855_AFE_GPIO_I2S3_ON,
	MT6855_AFE_GPIO_CLK_MOSI_OFF,
	MT6855_AFE_GPIO_CLK_MOSI_ON,
	MT6855_AFE_GPIO_DAT_MOSI_OFF,
	MT6855_AFE_GPIO_DAT_MOSI_ON,
	MT6855_AFE_GPIO_DAT_MISO0_OFF,
	MT6855_AFE_GPIO_DAT_MISO0_ON,
	MT6855_AFE_GPIO_DAT_MISO1_OFF,
	MT6855_AFE_GPIO_DAT_MISO1_ON,
	MT6855_AFE_GPIO_DAT_MISO2_OFF,
	MT6855_AFE_GPIO_DAT_MISO2_ON,
	MT6855_AFE_GPIO_NUM,
};

enum {
	MT6855_MTKAIF_MISO_0 = 0,
	MT6855_MTKAIF_MISO_1,
	MT6855_MTKAIF_MISO_2,
	MT6855_MTKAIF_MISO_NUM,
};

struct mt6855_afe_private {
	struct clk **clk;
	struct regmap *topckgen;
	struct pinctrl *pinctrl;
	struct pinctrl_state *pinctrl_states[MT6855_AFE_GPIO_NUM];
	struct mutex gpio_lock;
	struct platform_device *hostless_pdev;

	void *dai_priv[MT6855_DAI_NUM];

	struct mutex dram_resource_lock;
	int dram_resource_counter;
	int mck_ref_cnt[MT6855_MCK_NUM];
	bool pm_runtime_bypass_reg_ctl;

	/* MTKAIF protocol, mic mode & calibration results */
	int mtkaif_protocol;
	int mtkaif_dmic;
	int mtkaif_chosen_phase[MT6855_MTKAIF_MISO_NUM];
	int mtkaif_phase_cycle[MT6855_MTKAIF_MISO_NUM];
	bool mtkaif_calibration_ok;
};

int mt6855_general_rate_transform(struct device *dev, unsigned int rate);
int mt6855_dai_adda_register(struct mtk_base_afe *afe);
int mt6855_dai_i2s_register(struct mtk_base_afe *afe);
int mt6855_dai_pcm_register(struct mtk_base_afe *afe);
int mt6855_hostless_driver_register(void);
void mt6855_hostless_driver_unregister(void);
int mt6855_afe_gpio_select(struct mtk_base_afe *afe, int gpio_state);

#endif /* _MT6855_AFE_COMMON_H_ */
