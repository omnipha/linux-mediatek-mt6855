/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_WORKQUEUE_H
#define _LINUX_WORKQUEUE_H
#include <linux/kunit_host_base.h>

struct work_struct {
	void (*func)(struct work_struct *work);
};

struct delayed_work {
	struct work_struct work;
};

#define INIT_WORK(_work, _func)		((_work)->func = (_func))
#define INIT_DELAYED_WORK(_dwork, _func) ((_dwork)->work.func = (_func))

static inline bool schedule_work(struct work_struct *w)
{
	(void)w;
	return true;
}

static inline bool schedule_delayed_work(struct delayed_work *dw,
					 unsigned long delay)
{
	(void)dw;
	(void)delay;
	return true;
}

static inline bool cancel_work_sync(struct work_struct *w)
{
	(void)w;
	return false;
}

static inline bool cancel_delayed_work_sync(struct delayed_work *dw)
{
	(void)dw;
	return false;
}

#endif
