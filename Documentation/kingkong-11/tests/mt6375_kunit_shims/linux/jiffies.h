/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_JIFFIES_H
#define _LINUX_JIFFIES_H
#include <linux/kunit_host_base.h>

/* Matches CONFIG_HZ=250 in omnipha_mt6855_defconfig and out/kunit/.config */
#define HZ 250

extern unsigned long jiffies;

static inline unsigned long msecs_to_jiffies(const unsigned int m)
{
	return ((unsigned long)m + (1000 / HZ) - 1) / (1000 / HZ);
}

#define time_after(a, b)	((long)((b) - (a)) < 0)
#define time_before(a, b)	time_after(b, a)
#define time_after_eq(a, b)	((long)((a) - (b)) >= 0)

#endif
