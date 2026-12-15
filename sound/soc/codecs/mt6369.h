/* SPDX-License-Identifier: GPL-2.0 */
/*
 * mt6369.h  --  MediaTek MT6369 SPMI PMIC ALSA SoC codec definitions
 *
 * Register map verified 1:1 against stock snd-soc-mt6369.ko on Cubot KingKong 11.
 */

#ifndef _MT6369_H_
#define _MT6369_H_

#include <sound/soc.h>

/* Chip ID & GPIO/PAD config (MT6369 SPMI 16-bit address space) */
#define MT6369_HWCID_L			0x0008
#define MT6369_HWCID_H			0x0009
#define MT6369_SMT_CON1			0x0023
#define MT6369_SMT_CON2			0x0024
#define MT6369_DRV_CON2			0x002a
#define MT6369_DRV_CON3			0x002b
#define MT6369_DRV_CON4			0x002c
#define MT6369_DRV_CON5			0x002d
#define MT6369_GPIO_DIR0		0x008b
#define MT6369_GPIO_MODE2		0x00c7
#define MT6369_GPIO_MODE2_SET		0x00c8
#define MT6369_GPIO_MODE2_CLR		0x00c9
#define MT6369_GPIO_MODE3_SET		0x00cb
#define MT6369_GPIO_MODE3_CLR		0x00cc
#define MT6369_GPIO_MODE4_SET		0x00ce
#define MT6369_GPIO_MODE4_CLR		0x00cf
#define MT6369_GPIO_MODE5_SET		0x00d1
#define MT6369_GPIO_MODE5_CLR		0x00d2

/* Audio top clock & reset */
#define MT6369_AUD_TOP_CKPDN_CON0	0x230c
#define MT6369_AUD_TOP_RST_CON0		0x2319

/* Audio digital core */
#define MT6369_AFE_UL_DL_CON0		0x2388
#define MT6369_AFE_DL_SRC2_CON0_L	0x2389
#define MT6369_AFE_UL_SRC_CON0_H	0x238a
#define MT6369_AFE_UL_SRC_CON0_L	0x238b
#define MT6369_AFE_ADDA6_UL_SRC_CON0_H	0x238c
#define MT6369_AFE_ADDA6_UL_SRC_CON0_L	0x238d
#define MT6369_AFE_TOP_CON0		0x238e
#define MT6369_AUDIO_TOP_CON0		0x238f
#define MT6369_AFE_DL_SDM_CON0		0x2392
#define MT6369_AFE_DL_SDM_CON1		0x2393
#define MT6369_AFE_DL_SDM_CON4		0x2396

/* MTKAIF interface */
#define MT6369_AFE_PMIC_NEWIF_CFG2	0x23bc
#define MT6369_AFE_PMIC_NEWIF_CFG3	0x23bd
#define MT6369_AFE_ADDA_MTKAIF_CFG0	0x23d0
#define MT6369_AFE_ADDA_MTKAIF_CFG1	0x23d1
#define MT6369_AFE_ADDA_MTKAIF_CFG2	0x23d2
#define MT6369_AFE_ADDA_MTKAIF_TX_CFG	0x23d3
#define MT6369_AFE_ADDA_MTKAIF_MISC	0x23d7
#define MT6369_AFE_ADDA_MTKAIF_MISO01	0x23de
#define MT6369_AFE_ADDA_MTKAIF_MISO2	0x23df

/* Negative Charge Pump (NCP) */
#define MT6369_AUDNCP_CLKDIV_CON0	0x248d
#define MT6369_AUDNCP_CLKDIV_CON1	0x248e
#define MT6369_AUDNCP_CLKDIV_CON2	0x248f
#define MT6369_AUDNCP_CLKDIV_CON3	0x2490
#define MT6369_AUDNCP_CLKDIV_CON4	0x2491

/* Analog UL (PGA / ADC / MICBIAS) */
#define MT6369_AUDENC_ANA_CON0		0x2508
#define MT6369_AUDENC_ANA_CON1		0x2509
#define MT6369_AUDENC_ANA_CON2		0x250a
#define MT6369_AUDENC_ANA_CON3		0x250b
#define MT6369_AUDENC_ANA_CON6		0x250e
#define MT6369_AUDENC_ANA_CON10		0x2512
#define MT6369_AUDENC_ANA_CON11		0x2513
#define MT6369_AUDENC_ANA_CON12		0x2514
#define MT6369_AUDENC_ANA_CON15		0x2519
#define MT6369_AUDENC_ANA_CON16		0x251a
#define MT6369_AUDENC_ANA_CON17		0x251b
#define MT6369_AUDENC_ANA_CON18		0x251c
#define MT6369_AUDENC_ANA_CON21		0x251f

/* Analog DL (DAC / RCV / HP / LDOs) */
#define MT6369_AUDDEC_ANA_CON0		0x2588
#define MT6369_AUDDEC_ANA_CON1		0x2589
#define MT6369_AUDDEC_ANA_CON5		0x258d
#define MT6369_AUDDEC_ANA_CON10		0x2592
#define MT6369_AUDDEC_ANA_CON12		0x2594
#define MT6369_AUDDEC_ANA_CON14		0x2596
#define MT6369_AUDDEC_ANA_CON16		0x2598
#define MT6369_AUDDEC_ANA_CON17		0x2599
#define MT6369_AUDDEC_ANA_CON18		0x259a
#define MT6369_AUDDEC_ANA_CON19		0x259b
#define MT6369_AUDDEC_ANA_CON20		0x259c
#define MT6369_AUDDEC_ANA_CON21		0x259d
#define MT6369_AUDDEC_ANA_CON22		0x259e
#define MT6369_AUDDEC_ANA_CON23		0x259f
#define MT6369_AUDDEC_ANA_CON24		0x25a0
#define MT6369_AUDDEC_ANA_CON25		0x25a1
#define MT6369_AUDDEC_ANA_CON26		0x25a2
#define MT6369_AUDDEC_ANA_CON27		0x25a3

/* ZCD & Analog Output Gains */
#define MT6369_ZCD_CON0			0x2608
#define MT6369_ZCD_CON1			0x2609
#define MT6369_ZCD_CON2			0x260a
#define MT6369_ZCD_CON3			0x260b
#define MT6369_ZCD_CON4			0x260c
#define MT6369_ZCD_CON5			0x260d

enum {
	MT6369_MTKAIF_PROTOCOL_1 = 0,
	MT6369_MTKAIF_PROTOCOL_2,
	MT6369_MTKAIF_PROTOCOL_2_CLK_P2,
};

enum {
	MT6369_DAI_AIF1 = 0,
};

void mt6369_set_mtkaif_protocol(struct snd_soc_component *cmpnt,
				int mtkaif_protocol);
void mt6369_mtkaif_calibration_enable(struct snd_soc_component *cmpnt);
void mt6369_mtkaif_calibration_disable(struct snd_soc_component *cmpnt);
void mt6369_set_mtkaif_calibration_phase(struct snd_soc_component *cmpnt,
					 int phase_1, int phase_2, int phase_3);

#endif /* _MT6369_H_ */
