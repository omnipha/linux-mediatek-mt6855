/* SPDX-License-Identifier: GPL-2.0 */
/*
 * mt6855-reg.h  --  MediaTek MT6855 audio register definitions
 *
 * Register offsets and bitfields verified against stock MT6855
 * snd-soc-mt6855-afe.ko and live silicon on Cubot KingKong 11.
 */

#ifndef _MT6855_REG_H_
#define _MT6855_REG_H_

/* Audio top clock gates (shared with clk-mt6855-afe, marked volatile in regmap) */
#define AUDIO_TOP_CON0			0x0000
#define AUDIO_TOP_CON1			0x0004
#define AUDIO_TOP_CON2			0x0008
#define AUDIO_TOP_CON0_DCM_EN		BIT(29)

/* AFE master enable and I2S control */
#define AFE_DAC_CON0			0x0010
#define AFE_DAC_CON0_AFE_ON		BIT(0)

#define AFE_I2S_CON			0x0018
#define AFE_I2S_CON_EN			BIT(0)
#define AFE_I2S_CON_WLEN_SFT		1
#define AFE_I2S_CON_FMT_SFT		3
#define AFE_I2S_CON_MODE_SFT		8
#define AFE_I2S_CON_HD_EN_SFT		12
#define AFE_I2S_CON_IN_PAD_SEL_SFT	28

/* Interconnection switches for I2S3 (O00/O01) and ADDA DL (O03/O04) */
#define AFE_CONN0			0x0020
#define AFE_CONN1			0x0024
#define AFE_CONN3			0x002c
#define AFE_CONN4			0x0030
#define AFE_CONN0_I05_O00_SFT		5	/* DL1_CH1 -> I2S3_CH1 */
#define AFE_CONN0_I07_O00_SFT		7	/* DL2_CH1 -> I2S3_CH1 */
#define AFE_CONN0_I14_O00_SFT		14	/* PCM_2_CAP_CH1 -> I2S3_CH1 */
#define AFE_CONN0_I23_O00_SFT		23	/* DL3_CH1 -> I2S3_CH1 */
#define AFE_CONN1_I06_O01_SFT		6	/* DL1_CH2 -> I2S3_CH2 */
#define AFE_CONN1_I08_O01_SFT		8	/* DL2_CH2 -> I2S3_CH2 */
#define AFE_CONN1_I14_O01_SFT		14	/* PCM_2_CAP_CH1 -> I2S3_CH2 */
#define AFE_CONN1_I21_O01_SFT		21	/* PCM_2_CAP_CH2 -> I2S3_CH2 */
#define AFE_CONN1_I24_O01_SFT		24	/* DL3_CH2 -> I2S3_CH2 */
#define AFE_CONN3_I05_O03_SFT		5	/* DL1_CH1 -> ADDA_DL_CH1 */
#define AFE_CONN3_I07_O03_SFT		7	/* DL2_CH1 -> ADDA_DL_CH1 */
#define AFE_CONN3_I14_O03_SFT		14	/* PCM_2_CAP_CH1 -> ADDA_DL_CH1 */
#define AFE_CONN3_I23_O03_SFT		23	/* DL3_CH1 -> ADDA_DL_CH1 */
#define AFE_CONN4_I06_O04_SFT		6	/* DL1_CH2 -> ADDA_DL_CH2 */
#define AFE_CONN4_I08_O04_SFT		8	/* DL2_CH2 -> ADDA_DL_CH2 */
#define AFE_CONN4_I14_O04_SFT		14	/* PCM_2_CAP_CH1 -> ADDA_DL_CH2 */
#define AFE_CONN4_I21_O04_SFT		21	/* PCM_2_CAP_CH2 -> ADDA_DL_CH2 */
#define AFE_CONN4_I24_O04_SFT		24	/* DL3_CH2 -> ADDA_DL_CH2 */

/*
 * UL2 (VUL2, Capture_2) interconnection switches on MT6855 silicon.
 * Live probing showed 0x0044/0x00bc (AFE_CONN5/AFE_CONN6 on mt8183/mt8186/
 * mt8192) do not feed VUL2; 0x04cc drives VUL2_LCH (ch0/mono, 0x0b8c) and
 * 0x0408 drives VUL2_RCH (ch1, 0x0b88).
 */
#define AFE_CONN32			0x04cc
#define AFE_CONN33			0x0408
#define AFE_CONN32_I14_SFT		14	/* PCM_2_CAP_CH1 -> UL2_CH1 */
#define AFE_CONN33_I14_SFT		14	/* PCM_2_CAP_CH1 -> UL2_CH2 */

/*
 * UL_MONO_1 (MOD_DAI, Capture_Mono_1) interconnection switch from MD1
 * (PCM_2_CAP_CH1, I14) — matches stock snd-soc-mt6855-afe.ko
 * memif_ul_mono_1_mix (0x044c bit 14).
 */
#define AFE_CONN38			0x044c
#define AFE_CONN38_I14_SFT		14	/* PCM_2_CAP_CH1 -> UL_MONO_1_CH1 */

/* I2S3 output control */
#define AFE_I2S_CON3			0x0040
#define AFE_I2S_CON3_EN			BIT(0)
#define AFE_I2S_CON3_WLEN_SFT		1
#define AFE_I2S_CON3_FMT_SFT		3
#define AFE_I2S_CON3_MODE_SFT		8
#define AFE_I2S_CON3_HD_EN_SFT		12

/* 24-bit interconnection output mode */
#define AFE_CONN_24BIT			0x0048
#define AFE_CONN_24BIT_1		0x0994

/* DL1 memif */
#define AFE_DL1_CON0			0x004c
#define AFE_DL1_BASE_MSB		0x0050
#define AFE_DL1_BASE			0x0054
#define AFE_DL1_CUR_MSB			0x0058
#define AFE_DL1_CUR			0x005c
#define AFE_DL1_END_MSB			0x0060
#define AFE_DL1_END			0x0064

/* DL2 memif */
#define AFE_DL2_CON0			0x0068
#define AFE_DL2_BASE_MSB		0x006c
#define AFE_DL2_BASE			0x0070
#define AFE_DL2_CUR_MSB			0x0074
#define AFE_DL2_CUR			0x0078
#define AFE_DL2_END_MSB			0x007c
#define AFE_DL2_END			0x0080

/* DL3 memif */
#define AFE_DL3_CON0			0x0084
#define AFE_DL3_BASE_MSB		0x0088
#define AFE_DL3_BASE			0x008c
#define AFE_DL3_CUR_MSB			0x0090
#define AFE_DL3_CUR			0x0094
#define AFE_DL3_END_MSB			0x0098
#define AFE_DL3_END			0x009c

/* ADDA DL / UL / MTKAIF registers (verified against stock snd-soc-mt6855-afe.ko) */
#define AFE_ADDA_DL_SRC2_CON0		0x0108
#define AFE_ADDA_DL_SRC2_CON1		0x010c
#define AFE_ADDA_UL_SRC_CON0		0x0114
#define AFE_ADDA_UL_SRC_CON1		0x0118
#define AFE_ADDA_TOP_CON0		0x0120
#define AFE_ADDA_UL_DL_CON0		0x0124
#define AFE_ADDA_PREDIS_CON0		0x0260
#define AFE_ADDA_PREDIS_CON1		0x0264
#define AFE_ADDA_IIR_COEF_02_01		0x0290
#define AFE_ADDA_IIR_COEF_04_03		0x0294
#define AFE_ADDA_IIR_COEF_06_05		0x0298
#define AFE_ADDA_IIR_COEF_08_07		0x029c
#define AFE_ADDA_IIR_COEF_10_09		0x02a0

/* Topckgen (0x10000000) MTKAIF syncword test/monitor registers */
#define CKSYS_AUD_TOP_CFG		0x032c
#define CKSYS_AUD_TOP_MON		0x0330

/* UL1 (VUL12) interconnection switches (O21/O22 from ADDA_UL I03/I04) */
#define AFE_CONN21			0x0470
#define AFE_CONN22			0x0474
#define AFE_CONN21_I03_O21_SFT		3	/* ADDA_UL_CH1 -> UL1_CH1 */
#define AFE_CONN21_I04_O21_SFT		4	/* ADDA_UL_CH2 -> UL1_CH1 */
#define AFE_CONN22_I03_O22_SFT		3	/* ADDA_UL_CH1 -> UL1_CH2 */
#define AFE_CONN22_I04_O22_SFT		4	/* ADDA_UL_CH2 -> UL1_CH2 */

/* PCM 2 (MD1) speech interconnection switches and interface control */
#define AFE_CONN_PCM2_PB_CH1		0x0460
#define AFE_CONN_PCM2_PB_CH2		0x0464
#define AFE_CONN_PCM2_PB_CH4		0x047c
#define AFE_CONN_PCM2_PB_CH5		0x04b0
#define AFE_CONN_I00_SFT		0	/* I2S0_CH1 */
#define AFE_CONN_I01_SFT		1	/* I2S0_CH2 */
#define AFE_CONN_I03_SFT		3	/* ADDA_UL_CH1 */
#define AFE_CONN_I04_SFT		4	/* ADDA_UL_CH2 */
#define AFE_CONN_I05_SFT		5	/* DL1_CH1 */
#define AFE_CONN_I06_SFT		6	/* DL1_CH2 */
#define AFE_CONN_I07_SFT		7	/* DL2_CH1 */
#define AFE_CONN_I08_SFT		8	/* DL2_CH2 */

#define AFE_PCM2_INTF_CON		0x053c
#define AFE_PCM2_INTF_CON_EN		BIT(0)
#define AFE_PCM2_INTF_CON_FMT_DEFAULT	0x46
#define AFE_PCM2_INTF_CON_MODE_SFT	3

/* ADDA DL SDM & MTKAIF RX/PAD control */
#define AFE_ADDA_DL_SDM_DCCOMP_CON	0x0c50
#define AFE_ADDA_DL_SDM_AUTO_RESET_CON	0x0c74
#define AFE_ADDA_MTKAIF_CFG0		0x0e00
#define AFE_ADDA_MTKAIF_RX_CFG0		0x0e20
#define AFE_ADDA_MTKAIF_RX_CFG2		0x0e28
#define AFE_AUD_PAD_TOP			0x0e40
#define AFE_ADDA6_MTKAIF_CFG0		0x0e70
#define AFE_ADDA6_MTKAIF_RX_CFG2	0x0e7c

/* Sinegen (reset during suspend) */
#define AFE_SINEGEN_CON2		0x01dc
#define AFE_SINEGEN_CON0		0x01f0

/* VUL2 memif */
#define AFE_VUL2_CON0			0x020c
#define AFE_VUL2_BASE_MSB		0x0210
#define AFE_VUL2_BASE			0x0214
#define AFE_VUL2_CUR_MSB		0x0218
#define AFE_VUL2_CUR			0x021c
#define AFE_VUL2_END_MSB		0x0220
#define AFE_VUL2_END			0x0224

/* IRQ configuration and status */
#define AFE_IRQ_MCU_CON1		0x02e4
#define AFE_IRQ_MCU_CON2		0x02e8
#define AFE_DAC_MON			0x02ec
#define AFE_DAC_MON_AFE_ON_RETM		BIT(0)
#define AFE_IRQ_MCU_CNT0		0x0300

/* VUL12 memif */
#define AFE_VUL12_CON0			0x0374
#define AFE_VUL12_BASE_MSB		0x0378
#define AFE_VUL12_BASE			0x037c
#define AFE_VUL12_CUR_MSB		0x0380
#define AFE_VUL12_CUR			0x0384
#define AFE_VUL12_END_MSB		0x0388
#define AFE_VUL12_END			0x038c

/* IRQ enable / clear / status */
#define AFE_IRQ_MCU_EN			0x03a0
#define AFE_IRQ_MCU_EN1			0x03a4
#define AFE_IRQ_MCU_CLR			0x03a8
#define AFE_IRQ_MCU_CNT1		0x03ac
#define AFE_IRQ_MCU_CNT2		0x03b0
#define AFE_IRQ_MCU_STATUS		0x03b4
#define AFE_IRQ_MCU_MISS_CLR		0x03d4
#define AFE_IRQ_MCU_CNT11		0x03ec
#define AFE_IRQ_STATUS_BITS		0x7fffffff

/* APLL tuner config */
#define AFE_APLL1_TUNER_CFG		0x03f0
#define AFE_APLL2_TUNER_CFG		0x03f4

/* VUL12 / VUL2 IRQ counters */
#define AFE_IRQ_MCU_CNT13		0x0608
#define AFE_IRQ_MCU_CNT14		0x060c

/* Memif global control */
#define AFE_MEMIF_CON0			0x08cc
#define AFE_MEMIF_CON0_CPU_HD_ALIGN	BIT(1)

/* MOD_DAI (UL_MONO_1, Capture_Mono_1) memif */
#define AFE_MOD_DAI_CON0		0x0b00
#define AFE_MOD_DAI_BASE_MSB		0x0b04
#define AFE_MOD_DAI_BASE		0x0b08
#define AFE_MOD_DAI_CUR_MSB		0x0b0c
#define AFE_MOD_DAI_CUR			0x0b10
#define AFE_MOD_DAI_END_MSB		0x0b14
#define AFE_MOD_DAI_END			0x0b18

/* UL1 (VUL12), UL2 (VUL2), and MOD_DAI channel data monitor registers */
#define AFE_VUL12_RCH_MON		0x0b80
#define AFE_VUL12_LCH_MON		0x0b84
#define AFE_VUL2_RCH_MON		0x0b88
#define AFE_VUL2_LCH_MON		0x0b8c
#define AFE_MOD_DAI_DATA_MON		0x0b94

/* HD engen enable (APLL1 22M / APLL2 24M) */
#define AFE_HD_ENGEN_ENABLE		0x0dd0
#define AFE_HD_ENGEN_22M_ON		BIT(0)
#define AFE_HD_ENGEN_24M_ON		BIT(1)

/* Memif enable register (MT6855 new layout) */
#define AFE_DAC_CON0_NEW		0x1b00
#define AFE_DL1_ON_SFT			4
#define AFE_DL2_ON_SFT			5
#define AFE_DL3_ON_SFT			6
#define AFE_VUL2_ON_SFT			19
#define AFE_MOD_DAI_ON_SFT		30
#define AFE_VUL12_ON_SFT		31

/* Common memif CON0 bitfields (identical for DL1/DL2/DL3/VUL12/VUL2) */
#define MT6855_MEMIF_HD_SFT		0
#define MT6855_MEMIF_HD_ALIGN_SFT	4
#define MT6855_MEMIF_MONO_SFT		8
#define MT6855_MOD_DAI_MONO_SFT		10	/* MOD_DAI_DUPLICATE_WR */
#define MT6855_MEMIF_PBUF_SFT		12
#define MT6855_MEMIF_PBUF_MASK		0x3
#define MT6855_MEMIF_MINLEN_SFT		20
#define MT6855_MEMIF_MINLEN_MASK	0xf
#define MT6855_MEMIF_MODE_SFT		24
#define MT6855_MEMIF_MODE_MASK		0xf
#define MT6855_MOD_DAI_MODE_MASK	0x3

#define MT6855_AFE_MAX_REGISTER		0x1fff

#endif /* _MT6855_REG_H_ */
