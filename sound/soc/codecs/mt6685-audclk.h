/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _MT6685_AUDCLK_H_
#define _MT6685_AUDCLK_H_

#include <linux/types.h>

#if IS_REACHABLE(CONFIG_SND_SOC_MT6369)
void mt6685_set_dcxo(bool enable);
#else
static inline void mt6685_set_dcxo(bool enable) {}
#endif

#endif /* _MT6685_AUDCLK_H_ */
