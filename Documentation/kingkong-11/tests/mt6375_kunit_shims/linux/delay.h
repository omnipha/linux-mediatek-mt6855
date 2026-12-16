/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_DELAY_H
#define _LINUX_DELAY_H
#include <linux/kunit_host_base.h>
static inline void usleep_range(unsigned long min_us, unsigned long max_us)
{
	(void)min_us;
	(void)max_us;
}
#endif
