/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (c) 2026 Omnipha
 *
 * Register map and passive Stage B/C handoff helpers for MediaTek MT6369
 * (SPMI USID 0x05) and MT6685 (SPMI USID 0x09) CONNSYS PMIC/clock control.
 *
 * Derived from MT6855 stock vendor_boot FDT, live SPMI regmap audits on
 * Cubot KingKong 11, and MT6855 CONNAC 1.x (MT6631) power-on sequences (#45).
 */

#ifndef __LINUX_MFD_MT6369_CONSYS_H
#define __LINUX_MFD_MT6369_CONSYS_H

#include <linux/errno.h>
#include <linux/regmap.h>
#include <linux/types.h>

/*
 * MT6363 (SPMI USID 0x04) CONNSYS LDO & PMRC RC6..9 HW-mode registers
 * (documented here alongside MT6369/MT6685 for the unified Stage B/C handoff).
 */
#define MT6363_LDO_VRFIO18_CON0			0x1bcd
#define MT6363_LDO_VRFIO18_RC_OP_EN_LO		0x1bd2 /* [7:6] RC7/RC6 */
#define MT6363_LDO_VRFIO18_RC_OP_EN_HI		0x1bd3 /* [1:0] RC9/RC8 */
#define MT6363_LDO_VRFIO18_RC_OP_CFG_LO		0x1bd5
#define MT6363_LDO_VRFIO18_RC_OP_CFG_HI		0x1bd6
#define MT6363_LDO_VRFIO18_RC_OP_MODE_LO	0x1bd8
#define MT6363_LDO_VRFIO18_RC_OP_MODE_HI	0x1bd9
#define MT6363_LDO_VCN13_CON0			0x1d07

/*
 * MT6369 (SPMI USID 0x05) CONNSYS LDO & PMRC RC6..9 HW-mode registers.
 * SW_EN is bit 0, SW_LP is bit 1 in each LDO CON0 register.
 */
#define MT6369_LDO_SW_EN_BIT			BIT(0)
#define MT6369_LDO_SW_LP_BIT			BIT(1)

#define MT6369_LDO_VCN33_1_CON0			0x1c3f
#define MT6369_LDO_VCN33_1_RC_OP_EN_LO		0x1c44 /* [7:6] RC7/RC6 */
#define MT6369_LDO_VCN33_1_RC_OP_EN_HI		0x1c45 /* [1:0] RC9/RC8 */
#define MT6369_LDO_VCN33_1_RC_OP_CFG_LO		0x1c47
#define MT6369_LDO_VCN33_1_RC_OP_CFG_HI		0x1c48
#define MT6369_LDO_VCN33_1_RC_OP_MODE_LO	0x1c4a
#define MT6369_LDO_VCN33_1_RC_OP_MODE_HI	0x1c4b
#define MT6369_LDO_VCN33_1_ELR0			0x1db1 /* [3:0] VOSEL */
#define MT6369_LDO_VCN33_1_VOSEL_MASK		GENMASK(3, 0)
#define MT6369_LDO_VCN33_1_VOSEL_3V3		0x0d

#define MT6369_LDO_VCN33_2_CON0			0x1c4d
#define MT6369_LDO_VCN33_2_RC_OP_EN_LO		0x1c52 /* bit 6: RC6 */
#define MT6369_LDO_VCN33_2_RC_OP_EN_HI		0x1c53 /* bit 1: RC9 */
#define MT6369_LDO_VCN33_2_RC_OP_CFG_LO		0x1c55
#define MT6369_LDO_VCN33_2_RC_OP_CFG_HI		0x1c56
#define MT6369_LDO_VCN33_2_RC_OP_MODE_LO	0x1c58
#define MT6369_LDO_VCN33_2_RC_OP_MODE_HI	0x1c59
#define MT6369_LDO_VCN33_2_ELR0			0x1db5 /* [3:0] VOSEL */
#define MT6369_LDO_VCN33_2_VOSEL_MASK		GENMASK(3, 0)
#define MT6369_LDO_VCN33_2_VOSEL_2V8		0x09

/* PMRC bitmasks within RC_OP_{EN,CFG,MODE}_{LO,HI} */
#define MT6369_PMRC_RC6_MASK			BIT(6)
#define MT6369_PMRC_RC7_MASK			BIT(7)
#define MT6369_PMRC_RC6_RC7_MASK		(BIT(6) | BIT(7))
#define MT6369_PMRC_RC8_MASK			BIT(0)
#define MT6369_PMRC_RC9_MASK			BIT(1)
#define MT6369_PMRC_RC8_RC9_MASK		(BIT(0) | BIT(1))

/*
 * MT6685 (SPMI USID 0x09) CONCK & DCXO clock-buffer registers.
 * Writing 0x7a/0x99 to DIG_WPK_KEY_{L,H} unlocks CONCK_CON0; 0x00/0x00 relocks.
 */
#define MT6685_TOP_DIG_WPK_KEY_L		0x039e
#define MT6685_TOP_DIG_WPK_KEY_H		0x039f
#define MT6685_TOP_DIG_WPK_UNLOCK_L		0x7a
#define MT6685_TOP_DIG_WPK_UNLOCK_H		0x99

#define MT6685_DCXO_EXTBUF2_CW0			0x079b /* XO_BBCK2 (CONNSYS MCU/Wi-Fi) */
#define MT6685_DCXO_EXTBUF7_CW0			0x07a0 /* XO_RFCK1B (CONNSYS GPS/BT) */
#define MT6685_DCXO_EXTBUF12_CW0		0x07a5 /* XO_CONCK1: [1:0]=mode, [2]=EN_M */
#define MT6685_DCXO_EXTBUF13_CW0		0x07a6 /* XO_CONCK2: [1:0]=mode, [2]=EN_M */
#define MT6685_CONCK_CTRL_REG			0x1c92 /* [3:0] cleared under WPK unlock */
#define MT6685_CONCK_CTRL_MASK			GENMASK(3, 0)

#if IS_ENABLED(CONFIG_MFD_MT6369_CONSYS)
struct regmap *mt6369_consys_get_regmap(void);
struct regmap *mt6685_consys_get_regmap(void);
int mt6363_consys_configure_rc(struct regmap *mt6363_regmap);
int mt6369_consys_configure_rc(void);
int mt6369_consys_set_vcn33_2_vosel(u8 vosel);
int mt6685_consys_conck_enable(void);
#else
static inline struct regmap *mt6369_consys_get_regmap(void)
{
	return NULL;
}

static inline struct regmap *mt6685_consys_get_regmap(void)
{
	return NULL;
}

static inline int mt6363_consys_configure_rc(struct regmap *mt6363_regmap)
{
	return -ENODEV;
}

static inline int mt6369_consys_configure_rc(void)
{
	return -ENODEV;
}

static inline int mt6369_consys_set_vcn33_2_vosel(u8 vosel)
{
	return -ENODEV;
}

static inline int mt6685_consys_conck_enable(void)
{
	return -ENODEV;
}
#endif

#endif /* __LINUX_MFD_MT6369_CONSYS_H */
