// SPDX-License-Identifier: GPL-2.0
/*
 * mt6855-afe-pcm.c  --  MediaTek MT6855 ALSA SoC AFE platform driver
 *
 * Register map, memif/IRQ layout, TF-A SMC hooks, and pinctrl state names
 * verified against stock vendor_boot_a DTB and snd-soc-mt6855-afe.ko on
 * Cubot KingKong 11.
 */

#include <linux/arm-smccc.h>
#include <linux/dma-mapping.h>
#include <linux/interrupt.h>
#include <linux/mfd/syscon.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/pinctrl/consumer.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <linux/regmap.h>
#include <sound/soc.h>

#include "../common/mtk-afe-fe-dai.h"
#include "../common/mtk-afe-platform-driver.h"

#include "mt6855-afe-clk.h"
#include "mt6855-afe-common.h"

static const struct snd_pcm_hardware mt6855_afe_hardware = {
	.info = (SNDRV_PCM_INFO_MMAP |
		 SNDRV_PCM_INFO_INTERLEAVED |
		 SNDRV_PCM_INFO_MMAP_VALID),
	.formats = (SNDRV_PCM_FMTBIT_S16_LE |
		    SNDRV_PCM_FMTBIT_S24_LE |
		    SNDRV_PCM_FMTBIT_S32_LE),
	.period_bytes_min = 96,
	.period_bytes_max = 4 * 48 * 1024,
	.periods_min = 2,
	.periods_max = 256,
	.buffer_bytes_max = 4 * 48 * 1024,
	.fifo_size = 0,
};

int mt6855_general_rate_transform(struct device *dev, unsigned int rate)
{
	switch (rate) {
	case 8000:
		return 0;
	case 11025:
		return 1;
	case 12000:
		return 2;
	case 16000:
		return 4;
	case 22050:
		return 5;
	case 24000:
		return 6;
	case 32000:
		return 8;
	case 44100:
		return 9;
	case 48000:
		return 10;
	case 88200:
		return 11;
	case 96000:
		return 12;
	case 176400:
		return 13;
	case 192000:
		return 14;
	case 260000:
		return 15;
	case 352800:
		return 7;
	case 384000:
		return 3;
	default:
		dev_err(dev, "unsupported rate %u\n", rate);
		return -EINVAL;
	}
}

static int mt6855_dai_memif_rate_transform(struct device *dev,
					   unsigned int rate)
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
	default:
		dev_err(dev, "unsupported MOD_DAI rate %u\n", rate);
		return -EINVAL;
	}
}

static int mt6855_memif_fs(struct snd_pcm_substream *substream,
			   unsigned int rate)
{
	struct snd_soc_pcm_runtime *rtd = snd_soc_substream_to_rtd(substream);
	struct snd_soc_component *component =
		snd_soc_rtdcom_lookup(rtd, AFE_PCM_NAME);
	struct mtk_base_afe *afe = snd_soc_component_get_drvdata(component);
	int id = snd_soc_rtd_to_cpu(rtd, 0)->id;

	if (id == MT6855_MEMIF_MOD_DAI)
		return mt6855_dai_memif_rate_transform(afe->dev, rate);

	return mt6855_general_rate_transform(afe->dev, rate);
}

static int mt6855_get_dai_fs(struct mtk_base_afe *afe,
			     int dai_id, unsigned int rate)
{
	if (dai_id == MT6855_MEMIF_MOD_DAI)
		return mt6855_dai_memif_rate_transform(afe->dev, rate);

	return mt6855_general_rate_transform(afe->dev, rate);
}

static int mt6855_irq_fs(struct snd_pcm_substream *substream,
			 unsigned int rate)
{
	struct snd_soc_pcm_runtime *rtd = snd_soc_substream_to_rtd(substream);
	struct snd_soc_component *component =
		snd_soc_rtdcom_lookup(rtd, AFE_PCM_NAME);
	struct mtk_base_afe *afe = snd_soc_component_get_drvdata(component);

	return mt6855_general_rate_transform(afe->dev, rate);
}

static int mt6855_get_memif_pbuf_size(struct snd_pcm_substream *substream)
{
	struct snd_pcm_runtime *runtime = substream->runtime;

	if ((runtime->period_size * 1000) / runtime->rate > 10)
		return MT6855_MEMIF_PBUF_SIZE_256_BYTES;
	return MT6855_MEMIF_PBUF_SIZE_32_BYTES;
}

#define MTK_PCM_RATES (SNDRV_PCM_RATE_8000_48000 | \
		       SNDRV_PCM_RATE_88200 | \
		       SNDRV_PCM_RATE_96000 | \
		       SNDRV_PCM_RATE_176400 | \
		       SNDRV_PCM_RATE_192000)

#define MTK_PCM_DAI_RATES (SNDRV_PCM_RATE_8000 | \
			   SNDRV_PCM_RATE_16000 | \
			   SNDRV_PCM_RATE_32000 | \
			   SNDRV_PCM_RATE_48000)

#define MTK_PCM_FORMATS (SNDRV_PCM_FMTBIT_S16_LE | \
			 SNDRV_PCM_FMTBIT_S24_LE | \
			 SNDRV_PCM_FMTBIT_S32_LE)

static struct snd_soc_dai_driver mt6855_memif_dai_driver[] = {
	{
		.name = "DL1",
		.id = MT6855_MEMIF_DL1,
		.playback = {
			.stream_name = "DL1",
			.channels_min = 1,
			.channels_max = 2,
			.rates = MTK_PCM_RATES,
			.formats = MTK_PCM_FORMATS,
		},
		.ops = &mtk_afe_fe_ops,
	},
	{
		.name = "DL2",
		.id = MT6855_MEMIF_DL2,
		.playback = {
			.stream_name = "DL2",
			.channels_min = 1,
			.channels_max = 2,
			.rates = MTK_PCM_RATES,
			.formats = MTK_PCM_FORMATS,
		},
		.ops = &mtk_afe_fe_ops,
	},
	{
		.name = "DL3",
		.id = MT6855_MEMIF_DL3,
		.playback = {
			.stream_name = "DL3",
			.channels_min = 1,
			.channels_max = 2,
			.rates = MTK_PCM_RATES,
			.formats = MTK_PCM_FORMATS,
		},
		.ops = &mtk_afe_fe_ops,
	},
	{
		.name = "UL1",
		.id = MT6855_MEMIF_VUL12,
		.capture = {
			.stream_name = "UL1",
			.channels_min = 1,
			.channels_max = 2,
			.rates = MTK_PCM_RATES,
			.formats = MTK_PCM_FORMATS,
		},
		.ops = &mtk_afe_fe_ops,
	},
	{
		.name = "UL2",
		.id = MT6855_MEMIF_VUL2,
		.capture = {
			.stream_name = "UL2",
			.channels_min = 1,
			.channels_max = 2,
			.rates = MTK_PCM_RATES,
			.formats = MTK_PCM_FORMATS,
		},
		.ops = &mtk_afe_fe_ops,
	},
	{
		.name = "UL_MONO_1",
		.id = MT6855_MEMIF_MOD_DAI,
		.capture = {
			.stream_name = "UL_MONO_1",
			.channels_min = 1,
			.channels_max = 2,
			.rates = MTK_PCM_DAI_RATES,
			.formats = MTK_PCM_FORMATS,
		},
		.ops = &mtk_afe_fe_ops,
	},
};

static const struct mtk_base_memif_data memif_data[MT6855_MEMIF_NUM] = {
	[MT6855_MEMIF_DL1] = {
		.name = "DL1",
		.id = MT6855_MEMIF_DL1,
		.reg_ofs_base = AFE_DL1_BASE,
		.reg_ofs_cur = AFE_DL1_CUR,
		.reg_ofs_end = AFE_DL1_END,
		.reg_ofs_base_msb = AFE_DL1_BASE_MSB,
		.reg_ofs_cur_msb = AFE_DL1_CUR_MSB,
		.reg_ofs_end_msb = AFE_DL1_END_MSB,
		.fs_reg = AFE_DL1_CON0,
		.fs_shift = MT6855_MEMIF_MODE_SFT,
		.fs_maskbit = MT6855_MEMIF_MODE_MASK,
		.mono_reg = AFE_DL1_CON0,
		.mono_shift = MT6855_MEMIF_MONO_SFT,
		.enable_reg = AFE_DAC_CON0_NEW,
		.enable_shift = AFE_DL1_ON_SFT,
		.hd_reg = AFE_DL1_CON0,
		.hd_shift = MT6855_MEMIF_HD_SFT,
		.hd_align_reg = AFE_DL1_CON0,
		.hd_align_mshift = MT6855_MEMIF_HD_ALIGN_SFT,
		.agent_disable_reg = -1,
		.agent_disable_shift = -1,
		.pbuf_reg = AFE_DL1_CON0,
		.pbuf_mask = MT6855_MEMIF_PBUF_MASK,
		.pbuf_shift = MT6855_MEMIF_PBUF_SFT,
		.minlen_reg = AFE_DL1_CON0,
		.minlen_mask = MT6855_MEMIF_MINLEN_MASK,
		.minlen_shift = MT6855_MEMIF_MINLEN_SFT,
	},
	[MT6855_MEMIF_DL2] = {
		.name = "DL2",
		.id = MT6855_MEMIF_DL2,
		.reg_ofs_base = AFE_DL2_BASE,
		.reg_ofs_cur = AFE_DL2_CUR,
		.reg_ofs_end = AFE_DL2_END,
		.reg_ofs_base_msb = AFE_DL2_BASE_MSB,
		.reg_ofs_cur_msb = AFE_DL2_CUR_MSB,
		.reg_ofs_end_msb = AFE_DL2_END_MSB,
		.fs_reg = AFE_DL2_CON0,
		.fs_shift = MT6855_MEMIF_MODE_SFT,
		.fs_maskbit = MT6855_MEMIF_MODE_MASK,
		.mono_reg = AFE_DL2_CON0,
		.mono_shift = MT6855_MEMIF_MONO_SFT,
		.enable_reg = AFE_DAC_CON0_NEW,
		.enable_shift = AFE_DL2_ON_SFT,
		.hd_reg = AFE_DL2_CON0,
		.hd_shift = MT6855_MEMIF_HD_SFT,
		.hd_align_reg = AFE_DL2_CON0,
		.hd_align_mshift = MT6855_MEMIF_HD_ALIGN_SFT,
		.agent_disable_reg = -1,
		.agent_disable_shift = -1,
		.pbuf_reg = AFE_DL2_CON0,
		.pbuf_mask = MT6855_MEMIF_PBUF_MASK,
		.pbuf_shift = MT6855_MEMIF_PBUF_SFT,
		.minlen_reg = AFE_DL2_CON0,
		.minlen_mask = MT6855_MEMIF_MINLEN_MASK,
		.minlen_shift = MT6855_MEMIF_MINLEN_SFT,
	},
	[MT6855_MEMIF_DL3] = {
		.name = "DL3",
		.id = MT6855_MEMIF_DL3,
		.reg_ofs_base = AFE_DL3_BASE,
		.reg_ofs_cur = AFE_DL3_CUR,
		.reg_ofs_end = AFE_DL3_END,
		.reg_ofs_base_msb = AFE_DL3_BASE_MSB,
		.reg_ofs_cur_msb = AFE_DL3_CUR_MSB,
		.reg_ofs_end_msb = AFE_DL3_END_MSB,
		.fs_reg = AFE_DL3_CON0,
		.fs_shift = MT6855_MEMIF_MODE_SFT,
		.fs_maskbit = MT6855_MEMIF_MODE_MASK,
		.mono_reg = AFE_DL3_CON0,
		.mono_shift = MT6855_MEMIF_MONO_SFT,
		.enable_reg = AFE_DAC_CON0_NEW,
		.enable_shift = AFE_DL3_ON_SFT,
		.hd_reg = AFE_DL3_CON0,
		.hd_shift = MT6855_MEMIF_HD_SFT,
		.hd_align_reg = AFE_DL3_CON0,
		.hd_align_mshift = MT6855_MEMIF_HD_ALIGN_SFT,
		.agent_disable_reg = -1,
		.agent_disable_shift = -1,
		.pbuf_reg = AFE_DL3_CON0,
		.pbuf_mask = MT6855_MEMIF_PBUF_MASK,
		.pbuf_shift = MT6855_MEMIF_PBUF_SFT,
		.minlen_reg = AFE_DL3_CON0,
		.minlen_mask = MT6855_MEMIF_MINLEN_MASK,
		.minlen_shift = MT6855_MEMIF_MINLEN_SFT,
	},
	[MT6855_MEMIF_VUL12] = {
		.name = "VUL12",
		.id = MT6855_MEMIF_VUL12,
		.reg_ofs_base = AFE_VUL12_BASE,
		.reg_ofs_cur = AFE_VUL12_CUR,
		.reg_ofs_end = AFE_VUL12_END,
		.reg_ofs_base_msb = AFE_VUL12_BASE_MSB,
		.reg_ofs_cur_msb = AFE_VUL12_CUR_MSB,
		.reg_ofs_end_msb = AFE_VUL12_END_MSB,
		.fs_reg = AFE_VUL12_CON0,
		.fs_shift = MT6855_MEMIF_MODE_SFT,
		.fs_maskbit = MT6855_MEMIF_MODE_MASK,
		.mono_reg = AFE_VUL12_CON0,
		.mono_shift = MT6855_MEMIF_MONO_SFT,
		.enable_reg = AFE_DAC_CON0_NEW,
		.enable_shift = AFE_VUL12_ON_SFT,
		.hd_reg = AFE_VUL12_CON0,
		.hd_shift = MT6855_MEMIF_HD_SFT,
		.hd_align_reg = AFE_VUL12_CON0,
		.hd_align_mshift = MT6855_MEMIF_HD_ALIGN_SFT,
		.agent_disable_reg = -1,
		.agent_disable_shift = -1,
	},
	[MT6855_MEMIF_VUL2] = {
		.name = "VUL2",
		.id = MT6855_MEMIF_VUL2,
		.reg_ofs_base = AFE_VUL2_BASE,
		.reg_ofs_cur = AFE_VUL2_CUR,
		.reg_ofs_end = AFE_VUL2_END,
		.reg_ofs_base_msb = AFE_VUL2_BASE_MSB,
		.reg_ofs_cur_msb = AFE_VUL2_CUR_MSB,
		.reg_ofs_end_msb = AFE_VUL2_END_MSB,
		.fs_reg = AFE_VUL2_CON0,
		.fs_shift = MT6855_MEMIF_MODE_SFT,
		.fs_maskbit = MT6855_MEMIF_MODE_MASK,
		.mono_reg = AFE_VUL2_CON0,
		.mono_shift = MT6855_MEMIF_MONO_SFT,
		.enable_reg = AFE_DAC_CON0_NEW,
		.enable_shift = AFE_VUL2_ON_SFT,
		.hd_reg = AFE_VUL2_CON0,
		.hd_shift = MT6855_MEMIF_HD_SFT,
		.hd_align_reg = AFE_VUL2_CON0,
		.hd_align_mshift = MT6855_MEMIF_HD_ALIGN_SFT,
		.agent_disable_reg = -1,
		.agent_disable_shift = -1,
	},
	[MT6855_MEMIF_MOD_DAI] = {
		.name = "MOD_DAI",
		.id = MT6855_MEMIF_MOD_DAI,
		.reg_ofs_base = AFE_MOD_DAI_BASE,
		.reg_ofs_cur = AFE_MOD_DAI_CUR,
		.reg_ofs_end = AFE_MOD_DAI_END,
		.reg_ofs_base_msb = AFE_MOD_DAI_BASE_MSB,
		.reg_ofs_cur_msb = AFE_MOD_DAI_CUR_MSB,
		.reg_ofs_end_msb = AFE_MOD_DAI_END_MSB,
		.fs_reg = AFE_MOD_DAI_CON0,
		.fs_shift = MT6855_MEMIF_MODE_SFT,
		.fs_maskbit = MT6855_MOD_DAI_MODE_MASK,
		.mono_reg = AFE_MOD_DAI_CON0,
		.mono_shift = MT6855_MOD_DAI_MONO_SFT,
		.mono_invert = 1,
		.enable_reg = AFE_DAC_CON0_NEW,
		.enable_shift = AFE_MOD_DAI_ON_SFT,
		.hd_reg = AFE_MOD_DAI_CON0,
		.hd_shift = MT6855_MEMIF_HD_SFT,
		.hd_align_reg = AFE_MOD_DAI_CON0,
		.hd_align_mshift = MT6855_MEMIF_HD_ALIGN_SFT,
		.agent_disable_reg = -1,
		.agent_disable_shift = -1,
	},
};

static const struct mtk_base_irq_data irq_data[MT6855_IRQ_NUM] = {
	[MT6855_IRQ_0] = {
		.id = MT6855_IRQ_0,
		.irq_cnt_reg = AFE_IRQ_MCU_CNT0,
		.irq_cnt_shift = 0,
		.irq_cnt_maskbit = 0x3ffff,
		.irq_fs_reg = AFE_IRQ_MCU_CON1,
		.irq_fs_shift = 0,
		.irq_fs_maskbit = 0xf,
		.irq_en_reg = AFE_IRQ_MCU_EN,
		.irq_en_shift = 0,
		.irq_clr_reg = AFE_IRQ_MCU_CLR,
		.irq_clr_shift = 0,
		.irq_status_shift = 0,
	},
	[MT6855_IRQ_1] = {
		.id = MT6855_IRQ_1,
		.irq_cnt_reg = AFE_IRQ_MCU_CNT1,
		.irq_cnt_shift = 0,
		.irq_cnt_maskbit = 0x3ffff,
		.irq_fs_reg = AFE_IRQ_MCU_CON1,
		.irq_fs_shift = 4,
		.irq_fs_maskbit = 0xf,
		.irq_en_reg = AFE_IRQ_MCU_EN,
		.irq_en_shift = 1,
		.irq_clr_reg = AFE_IRQ_MCU_CLR,
		.irq_clr_shift = 1,
		.irq_status_shift = 1,
	},
	[MT6855_IRQ_2] = {
		.id = MT6855_IRQ_2,
		.irq_cnt_reg = AFE_IRQ_MCU_CNT2,
		.irq_cnt_shift = 0,
		.irq_cnt_maskbit = 0x3ffff,
		.irq_fs_reg = AFE_IRQ_MCU_CON1,
		.irq_fs_shift = 8,
		.irq_fs_maskbit = 0xf,
		.irq_en_reg = AFE_IRQ_MCU_EN,
		.irq_en_shift = 2,
		.irq_clr_reg = AFE_IRQ_MCU_CLR,
		.irq_clr_shift = 2,
		.irq_status_shift = 2,
	},
	[MT6855_IRQ_11] = {
		.id = MT6855_IRQ_11,
		.irq_cnt_reg = AFE_IRQ_MCU_CNT11,
		.irq_cnt_shift = 0,
		.irq_cnt_maskbit = 0x3ffff,
		.irq_fs_reg = AFE_IRQ_MCU_CON2,
		.irq_fs_shift = 12,
		.irq_fs_maskbit = 0xf,
		.irq_en_reg = AFE_IRQ_MCU_EN,
		.irq_en_shift = 11,
		.irq_clr_reg = AFE_IRQ_MCU_CLR,
		.irq_clr_shift = 11,
		.irq_status_shift = 11,
	},
	[MT6855_IRQ_13] = {
		.id = MT6855_IRQ_13,
		.irq_cnt_reg = AFE_IRQ_MCU_CNT13,
		.irq_cnt_shift = 0,
		.irq_cnt_maskbit = 0x3ffff,
		.irq_fs_reg = AFE_IRQ_MCU_CON2,
		.irq_fs_shift = 20,
		.irq_fs_maskbit = 0xf,
		.irq_en_reg = AFE_IRQ_MCU_EN,
		.irq_en_shift = 13,
		.irq_clr_reg = AFE_IRQ_MCU_CLR,
		.irq_clr_shift = 13,
		.irq_status_shift = 13,
	},
	[MT6855_IRQ_14] = {
		.id = MT6855_IRQ_14,
		.irq_cnt_reg = AFE_IRQ_MCU_CNT14,
		.irq_cnt_shift = 0,
		.irq_cnt_maskbit = 0x3ffff,
		.irq_fs_reg = AFE_IRQ_MCU_CON2,
		.irq_fs_shift = 24,
		.irq_fs_maskbit = 0xf,
		.irq_en_reg = AFE_IRQ_MCU_EN,
		.irq_en_shift = 14,
		.irq_clr_reg = AFE_IRQ_MCU_CLR,
		.irq_clr_shift = 14,
		.irq_status_shift = 14,
	},
};

static const int memif_irq_usage[MT6855_MEMIF_NUM] = {
	[MT6855_MEMIF_DL1] = MT6855_IRQ_0,
	[MT6855_MEMIF_DL2] = MT6855_IRQ_1,
	[MT6855_MEMIF_DL3] = MT6855_IRQ_2,
	[MT6855_MEMIF_VUL12] = MT6855_IRQ_13,
	[MT6855_MEMIF_VUL2] = MT6855_IRQ_14,
	[MT6855_MEMIF_MOD_DAI] = MT6855_IRQ_11,
};

static bool mt6855_is_volatile_reg(struct device *dev, unsigned int reg)
{
	switch (reg) {
	/* Shared with clk-mt6855-afe: never cache/clobber on regcache_sync */
	case AUDIO_TOP_CON0:
	case AUDIO_TOP_CON1:
	case AUDIO_TOP_CON2:
	/* Read-only / live status / DMA current pointers / W1C clear */
	case AFE_DAC_MON:
	case AFE_DL1_CUR:
	case AFE_DL1_CUR_MSB:
	case AFE_DL2_CUR:
	case AFE_DL2_CUR_MSB:
	case AFE_DL3_CUR:
	case AFE_DL3_CUR_MSB:
	case AFE_VUL12_CUR:
	case AFE_VUL12_CUR_MSB:
	case AFE_VUL2_CUR:
	case AFE_VUL2_CUR_MSB:
	case AFE_MOD_DAI_CUR:
	case AFE_MOD_DAI_CUR_MSB:
	case AFE_VUL12_RCH_MON:
	case AFE_VUL12_LCH_MON:
	case AFE_VUL2_RCH_MON:
	case AFE_VUL2_LCH_MON:
	case AFE_MOD_DAI_DATA_MON:
	case AFE_IRQ_MCU_CLR:
	case AFE_IRQ_MCU_STATUS:
	case AFE_IRQ_MCU_MISS_CLR:
		return true;
	default:
		return false;
	}
}

static const struct regmap_config mt6855_afe_regmap_config = {
	.reg_bits = 32,
	.reg_stride = 4,
	.val_bits = 32,
	.volatile_reg = mt6855_is_volatile_reg,
	.max_register = MT6855_AFE_MAX_REGISTER - 3,
	.num_reg_defaults_raw = (MT6855_AFE_MAX_REGISTER + 1) / 4,
	.cache_type = REGCACHE_FLAT,
};

static const char *const mt6855_afe_gpio_names[MT6855_AFE_GPIO_NUM] = {
	[MT6855_AFE_GPIO_I2S0_OFF] = "aud_gpio_i2s0_off",
	[MT6855_AFE_GPIO_I2S0_ON] = "aud_gpio_i2s0_on",
	[MT6855_AFE_GPIO_I2S3_OFF] = "aud_gpio_i2s3_off",
	[MT6855_AFE_GPIO_I2S3_ON] = "aud_gpio_i2s3_on",
	[MT6855_AFE_GPIO_CLK_MOSI_OFF] = "aud_clk_mosi_off",
	[MT6855_AFE_GPIO_CLK_MOSI_ON] = "aud_clk_mosi_on",
	[MT6855_AFE_GPIO_DAT_MOSI_OFF] = "aud_dat_mosi_off",
	[MT6855_AFE_GPIO_DAT_MOSI_ON] = "aud_dat_mosi_on",
	[MT6855_AFE_GPIO_DAT_MISO0_OFF] = "aud_dat_miso0_off",
	[MT6855_AFE_GPIO_DAT_MISO0_ON] = "aud_dat_miso0_on",
	[MT6855_AFE_GPIO_DAT_MISO1_OFF] = "aud_dat_miso1_off",
	[MT6855_AFE_GPIO_DAT_MISO1_ON] = "aud_dat_miso1_on",
	[MT6855_AFE_GPIO_DAT_MISO2_OFF] = "aud_dat_miso2_off",
	[MT6855_AFE_GPIO_DAT_MISO2_ON] = "aud_dat_miso2_on",
};

static void mt6855_afe_gpio_init(struct mtk_base_afe *afe)
{
	struct mt6855_afe_private *afe_priv = afe->platform_priv;
	int i;

	afe_priv->pinctrl = devm_pinctrl_get(afe->dev);
	if (IS_ERR(afe_priv->pinctrl)) {
		dev_warn(afe->dev, "pinctrl not available: %pe\n",
			 afe_priv->pinctrl);
		afe_priv->pinctrl = NULL;
		return;
	}

	for (i = 0; i < MT6855_AFE_GPIO_NUM; i++) {
		struct pinctrl_state *st;

		st = pinctrl_lookup_state(afe_priv->pinctrl,
					  mt6855_afe_gpio_names[i]);
		if (IS_ERR(st)) {
			dev_warn(afe->dev, "pinctrl state %s missing: %pe\n",
				 mt6855_afe_gpio_names[i], st);
			afe_priv->pinctrl_states[i] = NULL;
		} else {
			afe_priv->pinctrl_states[i] = st;
		}
	}

	/*
	 * Mux the 5 dedicated AP<->MT6369 MTKAIF pins (GPIO172/174/175/179/180)
	 * to func1 at probe so MTKAIF calibration and ADDA capture/playback
	 * always have active pad routing without tearing down CLK_MOSI across
	 * concurrent playback/capture streams.
	 */
	mt6855_afe_gpio_select(afe, MT6855_AFE_GPIO_CLK_MOSI_ON);
	mt6855_afe_gpio_select(afe, MT6855_AFE_GPIO_DAT_MOSI_ON);
	mt6855_afe_gpio_select(afe, MT6855_AFE_GPIO_DAT_MISO0_ON);
	mt6855_afe_gpio_select(afe, MT6855_AFE_GPIO_DAT_MISO1_ON);
}

int mt6855_afe_gpio_select(struct mtk_base_afe *afe, int gpio_state)
{
	struct mt6855_afe_private *afe_priv = afe->platform_priv;
	int ret;

	if (!afe_priv->pinctrl || gpio_state < 0 ||
	    gpio_state >= MT6855_AFE_GPIO_NUM ||
	    !afe_priv->pinctrl_states[gpio_state])
		return 0;

	mutex_lock(&afe_priv->gpio_lock);
	ret = pinctrl_select_state(afe_priv->pinctrl,
				   afe_priv->pinctrl_states[gpio_state]);
	mutex_unlock(&afe_priv->gpio_lock);
	return ret;
}
EXPORT_SYMBOL_GPL(mt6855_afe_gpio_select);

static irqreturn_t mt6855_afe_irq_handler(int irq_id, void *dev)
{
	struct mtk_base_afe *afe = dev;
	struct mtk_base_afe_irq *irq;
	unsigned int status = 0, mcu_en = 0, status_mcu;
	int ret, i;

	regmap_read(afe->regmap, AFE_IRQ_MCU_EN, &mcu_en);
	ret = regmap_read(afe->regmap, AFE_IRQ_MCU_STATUS, &status);
	status_mcu = status & mcu_en & AFE_IRQ_STATUS_BITS;

	if (ret || status_mcu == 0) {
		dev_dbg(afe->dev, "spurious irq ret=%d status=0x%x en=0x%x\n",
			ret, status, mcu_en);
		goto clear_irq;
	}

	for (i = 0; i < MT6855_MEMIF_NUM; i++) {
		struct mtk_base_afe_memif *memif = &afe->memif[i];

		if (!memif->substream || memif->irq_usage < 0)
			continue;

		irq = &afe->irqs[memif->irq_usage];
		if (status_mcu & BIT(irq->irq_data->irq_status_shift))
			snd_pcm_period_elapsed(memif->substream);
	}

clear_irq:
	regmap_write(afe->regmap, AFE_IRQ_MCU_CLR, status_mcu);
	return IRQ_HANDLED;
}

static int mt6855_afe_runtime_suspend(struct device *dev)
{
	struct mtk_base_afe *afe = dev_get_drvdata(dev);
	struct mt6855_afe_private *afe_priv = afe->platform_priv;
	unsigned int value;
	int ret;

	if (!afe->regmap || afe_priv->pm_runtime_bypass_reg_ctl)
		goto skip_regmap;

	/* Disable AFE master switch and wait for AFE_ON_RETM == 0 */
	regmap_update_bits(afe->regmap, AFE_DAC_CON0, AFE_DAC_CON0_AFE_ON, 0);
	ret = regmap_read_poll_timeout(afe->regmap, AFE_DAC_MON, value,
				       (value & AFE_DAC_MON_AFE_ON_RETM) == 0,
				       20, 100000);
	if (ret)
		dev_warn(afe->dev, "AFE_DAC_MON wait timed out: 0x%x\n", value);

	/* Clear all pending IRQs (twice, matching stock sequence) */
	regmap_write(afe->regmap, AFE_IRQ_MCU_CLR, 0xffffffff);
	regmap_write(afe->regmap, AFE_IRQ_MCU_CLR, 0xffffffff);

	/* Reset sinegen */
	regmap_write(afe->regmap, AFE_SINEGEN_CON0, 0x0);
	regmap_update_bits(afe->regmap, AFE_SINEGEN_CON2, 0x7f, 0x3f);

	regcache_cache_only(afe->regmap, true);
	regcache_mark_dirty(afe->regmap);

skip_regmap:
	mt6855_afe_disable_clock(afe);
	return 0;
}

static int mt6855_afe_runtime_resume(struct device *dev)
{
	struct mtk_base_afe *afe = dev_get_drvdata(dev);
	struct mt6855_afe_private *afe_priv = afe->platform_priv;
	int ret;

	ret = mt6855_afe_enable_clock(afe);
	if (ret)
		return ret;

	if (!afe->regmap || afe_priv->pm_runtime_bypass_reg_ctl)
		return 0;

	regcache_cache_only(afe->regmap, false);
	ret = regcache_sync(afe->regmap);
	if (ret) {
		regcache_cache_only(afe->regmap, true);
		mt6855_afe_disable_clock(afe);
		return ret;
	}

	/* Enable audio DCM */
	regmap_update_bits(afe->regmap, AUDIO_TOP_CON0,
			   AUDIO_TOP_CON0_DCM_EN, AUDIO_TOP_CON0_DCM_EN);

	/* Use 8_24 alignment for 32-bit CPU writes */
	regmap_update_bits(afe->regmap, AFE_MEMIF_CON0,
			   AFE_MEMIF_CON0_CPU_HD_ALIGN, 0);

	/* Set all interconnection outputs to 24-bit */
	regmap_write(afe->regmap, AFE_CONN_24BIT, 0xffffffff);
	regmap_write(afe->regmap, AFE_CONN_24BIT_1, 0xffffffff);

	/* Enable AFE master switch */
	regmap_update_bits(afe->regmap, AFE_DAC_CON0,
			   AFE_DAC_CON0_AFE_ON, AFE_DAC_CON0_AFE_ON);
	return 0;
}

static int mt6855_afe_dram_request(struct device *dev)
{
	struct mtk_base_afe *afe = dev_get_drvdata(dev);
	struct mt6855_afe_private *afe_priv = afe->platform_priv;
	struct arm_smccc_res res;

	mutex_lock(&afe_priv->dram_resource_lock);
	if (afe_priv->dram_resource_counter == 0)
		arm_smccc_smc(MTK_SIP_AUDIO_CONTROL,
			      MTK_AUDIO_SMC_OP_DRAM_REQUEST,
			      0, 0, 0, 0, 0, 0, &res);
	afe_priv->dram_resource_counter++;
	mutex_unlock(&afe_priv->dram_resource_lock);
	return 0;
}

static int mt6855_afe_dram_release(struct device *dev)
{
	struct mtk_base_afe *afe = dev_get_drvdata(dev);
	struct mt6855_afe_private *afe_priv = afe->platform_priv;
	struct arm_smccc_res res;

	mutex_lock(&afe_priv->dram_resource_lock);
	if (afe_priv->dram_resource_counter > 0) {
		afe_priv->dram_resource_counter--;
		if (afe_priv->dram_resource_counter == 0)
			arm_smccc_smc(MTK_SIP_AUDIO_CONTROL,
				      MTK_AUDIO_SMC_OP_DRAM_RELEASE,
				      0, 0, 0, 0, 0, 0, &res);
	}
	mutex_unlock(&afe_priv->dram_resource_lock);
	return 0;
}

static int mt6855_dai_memif_register(struct mtk_base_afe *afe)
{
	struct mtk_base_afe_dai *dai;

	dai = devm_kzalloc(afe->dev, sizeof(*dai), GFP_KERNEL);
	if (!dai)
		return -ENOMEM;

	list_add(&dai->list, &afe->sub_dais);
	dai->dai_drivers = mt6855_memif_dai_driver;
	dai->num_dai_drivers = ARRAY_SIZE(mt6855_memif_dai_driver);
	return 0;
}

static int mt6855_afe_pcm_dev_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct mtk_base_afe *afe;
	struct mt6855_afe_private *afe_priv;
	struct arm_smccc_res res;
	int i, ret, irq_id;

	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(34));
	if (ret)
		return ret;

	afe = devm_kzalloc(dev, sizeof(*afe), GFP_KERNEL);
	if (!afe)
		return -ENOMEM;
	platform_set_drvdata(pdev, afe);

	afe_priv = devm_kzalloc(dev, sizeof(*afe_priv), GFP_KERNEL);
	if (!afe_priv)
		return -ENOMEM;

	afe->platform_priv = afe_priv;
	afe->dev = dev;
	afe->preallocate_buffers = true;
	mutex_init(&afe_priv->dram_resource_lock);
	mutex_init(&afe_priv->gpio_lock);

	afe_priv->topckgen = syscon_regmap_lookup_by_phandle(dev->of_node,
							     "topckgen");
	if (IS_ERR(afe_priv->topckgen)) {
		dev_warn(dev, "topckgen syscon missing: %pe\n",
			 afe_priv->topckgen);
		afe_priv->topckgen = NULL;
	}

	ret = mt6855_init_clock(afe);
	if (ret)
		return ret;

	mt6855_afe_gpio_init(afe);

	afe->base_addr = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(afe->base_addr))
		return PTR_ERR(afe->base_addr);

	arm_smccc_smc(MTK_SIP_AUDIO_CONTROL, MTK_AUDIO_SMC_OP_INIT,
		      0, 0, 0, 0, 0, 0, &res);

	ret = devm_pm_runtime_enable(dev);
	if (ret)
		return ret;

	/* Enable AFE clocks while regmap reads initial hardware defaults */
	afe_priv->pm_runtime_bypass_reg_ctl = true;
	ret = pm_runtime_resume_and_get(dev);
	if (ret) {
		afe_priv->pm_runtime_bypass_reg_ctl = false;
		return dev_err_probe(dev, ret, "pm_runtime_resume_and_get failed\n");
	}

	afe->regmap = devm_regmap_init_mmio(dev, afe->base_addr,
					    &mt6855_afe_regmap_config);
	pm_runtime_put_sync(dev);
	afe_priv->pm_runtime_bypass_reg_ctl = false;

	if (IS_ERR(afe->regmap))
		return dev_err_probe(dev, PTR_ERR(afe->regmap),
				     "devm_regmap_init_mmio failed\n");

	regcache_cache_only(afe->regmap, true);
	regcache_mark_dirty(afe->regmap);

	/* Init memifs */
	afe->memif_size = MT6855_MEMIF_NUM;
	afe->memif = devm_kcalloc(dev, afe->memif_size, sizeof(*afe->memif),
				  GFP_KERNEL);
	if (!afe->memif)
		return -ENOMEM;

	for (i = 0; i < afe->memif_size; i++) {
		afe->memif[i].data = &memif_data[i];
		afe->memif[i].irq_usage = memif_irq_usage[i];
		afe->memif[i].const_irq = 1;
	}

	mutex_init(&afe->irq_alloc_lock);

	/* Init IRQs */
	afe->irqs_size = MT6855_IRQ_NUM;
	afe->irqs = devm_kcalloc(dev, afe->irqs_size, sizeof(*afe->irqs),
				 GFP_KERNEL);
	if (!afe->irqs)
		return -ENOMEM;

	for (i = 0; i < afe->irqs_size; i++)
		afe->irqs[i].irq_data = &irq_data[i];

	irq_id = platform_get_irq(pdev, 0);
	if (irq_id < 0)
		return irq_id;

	ret = devm_request_irq(dev, irq_id, mt6855_afe_irq_handler,
			       IRQF_TRIGGER_NONE, "asys-isr", afe);
	if (ret)
		return dev_err_probe(dev, ret, "could not request AFE IRQ\n");

	/*
	 * Register sub-DAIs. Each helper uses list_add() (head insertion), so
	 * register memif last to place DL1 (id 0) at index 0; otherwise ASoC
	 * reassigns DL1's dai->id to component->num_dai (#117). Matches
	 * mt8186/mt8192 ordering.
	 */
	INIT_LIST_HEAD(&afe->sub_dais);

	ret = mt6855_dai_i2s_register(afe);
	if (ret)
		return ret;

	ret = mt6855_dai_adda_register(afe);
	if (ret)
		return ret;

	ret = mt6855_dai_pcm_register(afe);
	if (ret)
		return ret;

	ret = mt6855_dai_memif_register(afe);
	if (ret)
		return ret;

	ret = mtk_afe_combine_sub_dai(afe);
	if (ret)
		return dev_err_probe(dev, ret, "mtk_afe_combine_sub_dai failed\n");

	afe->mtk_afe_hardware = &mt6855_afe_hardware;
	afe->memif_fs = mt6855_memif_fs;
	afe->irq_fs = mt6855_irq_fs;
	afe->get_dai_fs = mt6855_get_dai_fs;
	afe->get_memif_pbuf_size = mt6855_get_memif_pbuf_size;
	afe->request_dram_resource = mt6855_afe_dram_request;
	afe->release_dram_resource = mt6855_afe_dram_release;
	/*
	 * MT6855 memif DMA treats hd_mode=2 as 16-bit packed mode (two 16-bit
	 * samples per 32-bit word); use hd_mode=1, hd_align=1 (24_8) for
	 * S32_LE, matching stock MT6855 and mt8186.
	 */
	afe->memif_32bit_supported = 0;

	afe->runtime_resume = mt6855_afe_runtime_resume;
	afe->runtime_suspend = mt6855_afe_runtime_suspend;

	ret = devm_snd_soc_register_component(dev, &mtk_afe_pcm_platform,
					      afe->dai_drivers,
					      afe->num_dai_drivers);
	if (ret)
		return dev_err_probe(dev, ret, "failed to register AFE component\n");

	dev_info(dev, "MT6855 AFE registered (%u DAIs, IRQ %d)\n",
		 afe->num_dai_drivers, irq_id);
	return 0;
}

static void mt6855_afe_pcm_dev_remove(struct platform_device *pdev)
{
	/* devm_pm_runtime_enable() handles pm_runtime_disable() on unwind. */
	if (!pm_runtime_status_suspended(&pdev->dev))
		mt6855_afe_runtime_suspend(&pdev->dev);
}

static const struct of_device_id mt6855_afe_pcm_dt_match[] = {
	{ .compatible = "mediatek,mt6855-sound" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, mt6855_afe_pcm_dt_match);

static const struct dev_pm_ops mt6855_afe_pm_ops = {
	RUNTIME_PM_OPS(mt6855_afe_runtime_suspend,
		       mt6855_afe_runtime_resume, NULL)
};

static struct platform_driver mt6855_afe_pcm_driver = {
	.driver = {
		.name = "mt6855-audio",
		.of_match_table = mt6855_afe_pcm_dt_match,
		.pm = pm_ptr(&mt6855_afe_pm_ops),
	},
	.probe = mt6855_afe_pcm_dev_probe,
	.remove = mt6855_afe_pcm_dev_remove,
};

static int __init mt6855_afe_pcm_init(void)
{
	int ret;

	ret = mt6855_hostless_driver_register();
	if (ret)
		return ret;

	ret = platform_driver_register(&mt6855_afe_pcm_driver);
	if (ret) {
		mt6855_hostless_driver_unregister();
		return ret;
	}

	return 0;
}
module_init(mt6855_afe_pcm_init);

static void __exit mt6855_afe_pcm_exit(void)
{
	platform_driver_unregister(&mt6855_afe_pcm_driver);
	mt6855_hostless_driver_unregister();
}
module_exit(mt6855_afe_pcm_exit);

MODULE_DESCRIPTION("MediaTek MT6855 ALSA SoC AFE platform driver");
MODULE_LICENSE("GPL");
