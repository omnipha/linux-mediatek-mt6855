/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (c) 2026 Omnipha
 *
 * Public interface for the MediaTek MT6855 MFG/GPU power & DVFS helper.
 */

#ifndef __LINUX_SOC_MEDIATEK_MT6855_MFG_PWR_H
#define __LINUX_SOC_MEDIATEK_MT6855_MFG_PWR_H

#include <linux/types.h>

enum mt6855_gpu_governor {
	MT6855_GPU_GOV_ONDEMAND = 0,
	MT6855_GPU_GOV_USERSPACE = 1,
};

typedef int (*mt6855_mfg_dvfs_cb_t)(int oppidx);

int mt6855_mfg_power_control(bool on);
int mt6855_mfg_set_opp(int oppidx);
int mt6855_mfg_get_cur_opp(void);
int mt6855_mfg_get_opp_count(void);
int mt6855_mfg_get_thermal_min_opp(void);
unsigned int mt6855_mfg_get_cur_freq_khz(void);
unsigned int mt6855_mfg_get_opp_freq_khz(int oppidx);
unsigned int mt6855_mfg_get_cur_volt_10uv(void);
unsigned int mt6855_mfg_get_cur_vsram_10uv(void);
bool mt6855_mfg_is_powered(void);
enum mt6855_gpu_governor mt6855_mfg_get_governor(void);
void mt6855_mfg_register_dvfs_cb(mt6855_mfg_dvfs_cb_t cb);

#endif /* __LINUX_SOC_MEDIATEK_MT6855_MFG_PWR_H */
