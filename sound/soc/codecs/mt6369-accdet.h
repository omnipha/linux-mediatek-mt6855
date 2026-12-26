/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _MT6369_ACCDET_H_
#define _MT6369_ACCDET_H_

#include <sound/soc.h>

#if IS_REACHABLE(CONFIG_SND_SOC_MT6369_ACCDET)
int mt6369_accdet_init(struct snd_soc_card *card, struct snd_soc_jack *jack);
void mt6369_accdet_deinit(struct snd_soc_jack *jack);
#else
static inline int mt6369_accdet_init(struct snd_soc_card *card,
				     struct snd_soc_jack *jack)
{
	return 0;
}

static inline void mt6369_accdet_deinit(struct snd_soc_jack *jack)
{
}
#endif

#endif /* _MT6369_ACCDET_H_ */
