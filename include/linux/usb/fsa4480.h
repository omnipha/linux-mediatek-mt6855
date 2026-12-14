/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_USB_FSA4480_H
#define _LINUX_USB_FSA4480_H

#include <linux/notifier.h>

enum fsa4480_audio_event {
	FSA4480_AUDIO_DETACHED = 0,
	FSA4480_AUDIO_ATTACHED = 1,
};

#if IS_REACHABLE(CONFIG_TYPEC_MUX_FSA4480)
int fsa4480_register_audio_notifier(struct notifier_block *nb);
int fsa4480_unregister_audio_notifier(struct notifier_block *nb);
bool fsa4480_is_audio_accessory_attached(void);
#else
static inline int fsa4480_register_audio_notifier(struct notifier_block *nb)
{
	return 0;
}

static inline int fsa4480_unregister_audio_notifier(struct notifier_block *nb)
{
	return 0;
}

static inline bool fsa4480_is_audio_accessory_attached(void)
{
	return false;
}
#endif

#endif /* _LINUX_USB_FSA4480_H */
