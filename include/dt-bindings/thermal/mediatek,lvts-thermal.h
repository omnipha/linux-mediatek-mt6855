/* SPDX-License-Identifier: (GPL-2.0-only OR BSD-2-Clause) */
/*
 * Copyright (c) 2023 MediaTek Inc.
 * Author: Balsam CHIHI <bchihi@baylibre.com>
 */

#ifndef __MEDIATEK_LVTS_DT_H
#define __MEDIATEK_LVTS_DT_H

/*
 * MT6855 has 21 hardware sensors spread over six controllers (AP + MCU banks).
 * Stock thermal zones reserve sensor id 0 for the "soc_max" aggregate zone,
 * so the hardware sensors use ids 1..21 (hardware index + 1).
 */
#define MT6855_TS1_0		1
#define MT6855_TS1_1		2
#define MT6855_TS1_2		3
#define MT6855_TS1_3		4
#define MT6855_TS2_0		5
#define MT6855_TS2_1		6
#define MT6855_TS2_2		7
#define MT6855_TS2_3		8
#define MT6855_TS3_0		9
#define MT6855_TS3_1		10
#define MT6855_TS3_2		11
#define MT6855_TS3_3		12
#define MT6855_TS4_0		13
#define MT6855_TS4_1		14
#define MT6855_TS5_0		15
#define MT6855_TS5_1		16
#define MT6855_TS5_2		17
#define MT6855_TS5_3		18
#define MT6855_TS6_0		19
#define MT6855_TS6_1		20
#define MT6855_TS6_2		21

#define MT7987_CPU		0
#define MT7987_ETH2P5G		1

#define MT7988_CPU_0		0
#define MT7988_CPU_1		1
#define MT7988_ETH2P5G_0	2
#define MT7988_ETH2P5G_1	3
#define MT7988_TOPS_0		4
#define MT7988_TOPS_1		5
#define MT7988_ETHWARP_0	6
#define MT7988_ETHWARP_1	7

#define MT8186_LITTLE_CPU0	0
#define MT8186_LITTLE_CPU1	1
#define MT8186_LITTLE_CPU2	2
#define MT8186_CAM		3
#define MT8186_BIG_CPU0	4
#define MT8186_BIG_CPU1	5
#define MT8186_NNA		6
#define MT8186_ADSP		7
#define MT8186_GPU		8

#define MT8188_MCU_LITTLE_CPU0	0
#define MT8188_MCU_LITTLE_CPU1	1
#define MT8188_MCU_LITTLE_CPU2	2
#define MT8188_MCU_LITTLE_CPU3	3
#define MT8188_MCU_BIG_CPU0	4
#define MT8188_MCU_BIG_CPU1	5

#define MT8188_AP_APU		0
#define MT8188_AP_GPU0		1
#define MT8188_AP_GPU1		2
#define MT8188_AP_ADSP		3
#define MT8188_AP_VDO		4
#define MT8188_AP_INFRA		5
#define MT8188_AP_CAM1		6
#define MT8188_AP_CAM2		7

#define MT8195_MCU_BIG_CPU0     0
#define MT8195_MCU_BIG_CPU1     1
#define MT8195_MCU_BIG_CPU2     2
#define MT8195_MCU_BIG_CPU3     3
#define MT8195_MCU_LITTLE_CPU0  4
#define MT8195_MCU_LITTLE_CPU1  5
#define MT8195_MCU_LITTLE_CPU2  6
#define MT8195_MCU_LITTLE_CPU3  7

#define MT8195_AP_VPU0  8
#define MT8195_AP_VPU1  9
#define MT8195_AP_GPU0  10
#define MT8195_AP_GPU1  11
#define MT8195_AP_VDEC  12
#define MT8195_AP_IMG   13
#define MT8195_AP_INFRA 14
#define MT8195_AP_CAM0  15
#define MT8195_AP_CAM1  16

#define MT8192_MCU_BIG_CPU0     0
#define MT8192_MCU_BIG_CPU1     1
#define MT8192_MCU_BIG_CPU2     2
#define MT8192_MCU_BIG_CPU3     3
#define MT8192_MCU_LITTLE_CPU0  4
#define MT8192_MCU_LITTLE_CPU1  5
#define MT8192_MCU_LITTLE_CPU2  6
#define MT8192_MCU_LITTLE_CPU3  7

#define MT8192_AP_VPU0  8
#define MT8192_AP_VPU1  9
#define MT8192_AP_GPU0  10
#define MT8192_AP_GPU1  11
#define MT8192_AP_INFRA 12
#define MT8192_AP_CAM   13
#define MT8192_AP_MD0   14
#define MT8192_AP_MD1   15
#define MT8192_AP_MD2   16

#define MT8196_MCU_MEDIUM_CPU6_0        0
#define MT8196_MCU_MEDIUM_CPU6_1        1
#define MT8196_MCU_DSU2                 2
#define MT8196_MCU_DSU3                 3
#define MT8196_MCU_LITTLE_CPU3          4
#define MT8196_MCU_LITTLE_CPU0          5
#define MT8196_MCU_LITTLE_CPU1          6
#define MT8196_MCU_LITTLE_CPU2          7
#define MT8196_MCU_MEDIUM_CPU4_0        8
#define MT8196_MCU_MEDIUM_CPU4_1        9
#define MT8196_MCU_MEDIUM_CPU5_0        10
#define MT8196_MCU_MEDIUM_CPU5_1        11
#define MT8196_MCU_DSU0                 12
#define MT8196_MCU_DSU1                 13
#define MT8196_MCU_BIG_CPU7_0           14
#define MT8196_MCU_BIG_CPU7_1           15

#define MT8196_AP_TOP0                  0
#define MT8196_AP_TOP1                  1
#define MT8196_AP_TOP2                  2
#define MT8196_AP_TOP3                  3
#define MT8196_AP_BOT0                  4
#define MT8196_AP_BOT1                  5
#define MT8196_AP_BOT2                  6
#define MT8196_AP_BOT3                  7

#endif /* __MEDIATEK_LVTS_DT_H */
