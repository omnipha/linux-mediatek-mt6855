// SPDX-License-Identifier: GPL-2.0
/*
 * mt6855-dai-pcm.c  --  MediaTek MT6855 ALSA SoC MD1 speech PCM & hostless DAI
 *
 * Register offsets, PCM2_INTF_CON defaults (0x053c, 0x46 | mode << 3),
 * AFE_CONN crossbar bits (PCM_2_PB_CH1/2/4/5, PCM_2_CAP_CH1/2, UL2_CH1/2),
 * and DAI/widget names verified against stock MT6855 snd-soc-mt6855-afe.ko
 * and mt6855-mt6369.ko on Cubot KingKong 11.
 */

#include <linux/bits.h>
#include <linux/hrtimer.h>
#include <linux/ktime.h>
#include <linux/math64.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <linux/regmap.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <sound/pcm_params.h>
#include <sound/soc.h>

#include "mt6855-afe-common.h"

#define MT6855_HOSTLESS_PCM_NAME	"mt6855-hostless-pcm"

/* PCM 2 (MD1) TX interconnection mixers (AFE_TO_MD1) */
static const struct snd_kcontrol_new mtk_pcm_2_pb_ch1_mix[] = {
	SOC_DAPM_SINGLE_AUTODISABLE("ADDA_UL_CH1", AFE_CONN_PCM2_PB_CH1,
				    AFE_CONN_I03_SFT, 1, 0),
	SOC_DAPM_SINGLE_AUTODISABLE("ADDA_UL_CH2", AFE_CONN_PCM2_PB_CH1,
				    AFE_CONN_I04_SFT, 1, 0),
	SOC_DAPM_SINGLE_AUTODISABLE("DL2_CH1", AFE_CONN_PCM2_PB_CH1,
				    AFE_CONN_I07_SFT, 1, 0),
};

static const struct snd_kcontrol_new mtk_pcm_2_pb_ch2_mix[] = {
	SOC_DAPM_SINGLE_AUTODISABLE("ADDA_UL_CH1", AFE_CONN_PCM2_PB_CH2,
				    AFE_CONN_I03_SFT, 1, 0),
	SOC_DAPM_SINGLE_AUTODISABLE("ADDA_UL_CH2", AFE_CONN_PCM2_PB_CH2,
				    AFE_CONN_I04_SFT, 1, 0),
	SOC_DAPM_SINGLE_AUTODISABLE("DL2_CH2", AFE_CONN_PCM2_PB_CH2,
				    AFE_CONN_I08_SFT, 1, 0),
};

static const struct snd_kcontrol_new mtk_pcm_2_pb_ch4_mix[] = {
	SOC_DAPM_SINGLE_AUTODISABLE("I2S0_CH1", AFE_CONN_PCM2_PB_CH4,
				    AFE_CONN_I00_SFT, 1, 0),
	SOC_DAPM_SINGLE_AUTODISABLE("I2S0_CH2", AFE_CONN_PCM2_PB_CH4,
				    AFE_CONN_I01_SFT, 1, 0),
	SOC_DAPM_SINGLE_AUTODISABLE("DL1_CH1", AFE_CONN_PCM2_PB_CH4,
				    AFE_CONN_I05_SFT, 1, 0),
};

static const struct snd_kcontrol_new mtk_pcm_2_pb_ch5_mix[] = {
	SOC_DAPM_SINGLE_AUTODISABLE("I2S0_CH2", AFE_CONN_PCM2_PB_CH5,
				    AFE_CONN_I01_SFT, 1, 0),
	SOC_DAPM_SINGLE_AUTODISABLE("DL1_CH2", AFE_CONN_PCM2_PB_CH5,
				    AFE_CONN_I06_SFT, 1, 0),
};

/* UL2 (VUL2, Capture_2) interconnection mixers from MD1 downlink */
static const struct snd_kcontrol_new memif_ul2_ch1_mix[] = {
	SOC_DAPM_SINGLE_AUTODISABLE("PCM_2_CAP_CH1", AFE_CONN32,
				    AFE_CONN32_I14_SFT, 1, 0),
};

static const struct snd_kcontrol_new memif_ul2_ch2_mix[] = {
	SOC_DAPM_SINGLE_AUTODISABLE("PCM_2_CAP_CH1", AFE_CONN33,
				    AFE_CONN33_I14_SFT, 1, 0),
};

/* UL_MONO_1 (MOD_DAI, Capture_Mono_1) interconnection mixer from MD1 DL */
static const struct snd_kcontrol_new memif_ul_mono_1_mix[] = {
	SOC_DAPM_SINGLE_AUTODISABLE("PCM_2_CAP_CH1", AFE_CONN38,
				    AFE_CONN38_I14_SFT, 1, 0),
};

static const struct snd_soc_dapm_widget mtk_dai_pcm_widgets[] = {
	SND_SOC_DAPM_MIXER("PCM_2_PB_CH1", SND_SOC_NOPM, 0, 0,
			   mtk_pcm_2_pb_ch1_mix,
			   ARRAY_SIZE(mtk_pcm_2_pb_ch1_mix)),
	SND_SOC_DAPM_MIXER("PCM_2_PB_CH2", SND_SOC_NOPM, 0, 0,
			   mtk_pcm_2_pb_ch2_mix,
			   ARRAY_SIZE(mtk_pcm_2_pb_ch2_mix)),
	SND_SOC_DAPM_MIXER("PCM_2_PB_CH4", SND_SOC_NOPM, 0, 0,
			   mtk_pcm_2_pb_ch4_mix,
			   ARRAY_SIZE(mtk_pcm_2_pb_ch4_mix)),
	SND_SOC_DAPM_MIXER("PCM_2_PB_CH5", SND_SOC_NOPM, 0, 0,
			   mtk_pcm_2_pb_ch5_mix,
			   ARRAY_SIZE(mtk_pcm_2_pb_ch5_mix)),

	SND_SOC_DAPM_MIXER("UL2_CH1", SND_SOC_NOPM, 0, 0,
			   memif_ul2_ch1_mix, ARRAY_SIZE(memif_ul2_ch1_mix)),
	SND_SOC_DAPM_MIXER("UL2_CH2", SND_SOC_NOPM, 0, 0,
			   memif_ul2_ch2_mix, ARRAY_SIZE(memif_ul2_ch2_mix)),
	SND_SOC_DAPM_MIXER("UL_MONO_1_CH1", SND_SOC_NOPM, 0, 0,
			   memif_ul_mono_1_mix,
			   ARRAY_SIZE(memif_ul_mono_1_mix)),

	SND_SOC_DAPM_SUPPLY("PCM_2_EN", AFE_PCM2_INTF_CON, 0, 0, NULL, 0),

	SND_SOC_DAPM_INPUT("MD1_TO_AFE"),
	SND_SOC_DAPM_OUTPUT("AFE_TO_MD1"),
};

static const struct snd_soc_dapm_route mtk_dai_pcm_routes[] = {
	/* PCM 2 (MD1) TX path */
	{"PCM 2 Playback", NULL, "PCM_2_PB_CH1"},
	{"PCM 2 Playback", NULL, "PCM_2_PB_CH2"},
	{"PCM 2 Playback", NULL, "PCM_2_PB_CH4"},
	{"PCM 2 Playback", NULL, "PCM_2_PB_CH5"},
	{"PCM 2 Playback", NULL, "PCM_2_EN"},
	{"AFE_TO_MD1", NULL, "PCM 2 Playback"},

	/* PCM 2 (MD1) RX path */
	{"PCM 2 Capture", NULL, "PCM_2_EN"},
	{"PCM 2 Capture", NULL, "MD1_TO_AFE"},

	/* DL/I2S -> PCM 2 TX */
	{"PCM_2_PB_CH1", "DL2_CH1", "DL2"},
	{"PCM_2_PB_CH2", "DL2_CH2", "DL2"},
	{"PCM_2_PB_CH4", "DL1_CH1", "DL1"},
	{"PCM_2_PB_CH5", "DL1_CH2", "DL1"},
	{"PCM_2_PB_CH4", "I2S0_CH1", "I2S0"},
	{"PCM_2_PB_CH4", "I2S0_CH2", "I2S0"},
	{"PCM_2_PB_CH5", "I2S0_CH2", "I2S0"},

	/* MD1 RX -> UL2 (Capture_2, DMA monitor) */
	{"UL2_CH1", "PCM_2_CAP_CH1", "PCM 2 Capture"},
	{"UL2_CH2", "PCM_2_CAP_CH1", "PCM 2 Capture"},
	{"UL2", NULL, "UL2_CH1"},
	{"UL2", NULL, "UL2_CH2"},

	/* MD1 RX -> UL_MONO_1 (Capture_Mono_1, MOD_DAI) */
	{"UL_MONO_1_CH1", "PCM_2_CAP_CH1", "PCM 2 Capture"},
	{"UL_MONO_1", NULL, "UL_MONO_1_CH1"},
};

/*
 * Cross-component DAPM routes attached to mt6855-hostless-pcm so they are
 * added after mt6855-audio widgets (Playback_1 links first) and Hostless
 * Speech DAI widgets both exist.
 */
static const struct snd_soc_dapm_route mtk_dai_hostless_routes[] = {
	/* Hostless Speech DL -> MD1 TX & Speaker/Earpiece DL */
	{"PCM_2_PB_CH1", "ADDA_UL_CH1", "Hostless Speech DL"},
	{"PCM_2_PB_CH1", "ADDA_UL_CH2", "Hostless Speech DL"},
	{"PCM_2_PB_CH2", "ADDA_UL_CH1", "Hostless Speech DL"},
	{"PCM_2_PB_CH2", "ADDA_UL_CH2", "Hostless Speech DL"},

	{"ADDA_DL_CH1", "PCM_2_CAP_CH1", "Hostless Speech DL"},
	{"ADDA_DL_CH2", "PCM_2_CAP_CH1", "Hostless Speech DL"},
	{"ADDA_DL_CH2", "PCM_2_CAP_CH2", "Hostless Speech DL"},
	{"I2S3_CH1", "PCM_2_CAP_CH1", "Hostless Speech DL"},
	{"I2S3_CH2", "PCM_2_CAP_CH1", "Hostless Speech DL"},
	{"I2S3_CH2", "PCM_2_CAP_CH2", "Hostless Speech DL"},

	/* Hostless Speech UL keeps MD1 RX and ADDA mic capture powered */
	{"Hostless Speech UL", NULL, "PCM 2 Capture"},
	{"Hostless Speech UL", NULL, "ADDA Capture"},
};

static int mt6855_pcm_rate_transform(struct device *dev, unsigned int rate)
{
	switch (rate) {
	case 8000:
		return 0;
	case 16000:
		return 1;
	case 32000:
		return 2;
	case 48000:
		return 3;
	default:
		dev_warn(dev, "unsupported PCM 2 rate %u, defaulting to 16k\n",
			 rate);
		return 1;
	}
}

static int mtk_dai_pcm_hw_params(struct snd_pcm_substream *substream,
				 struct snd_pcm_hw_params *params,
				 struct snd_soc_dai *dai)
{
	struct mtk_base_afe *afe = snd_soc_dai_get_drvdata(dai);
	unsigned int rate = params_rate(params);
	unsigned int rate_mode = mt6855_pcm_rate_transform(afe->dev, rate);
	unsigned int val;

	if (dai->id != MT6855_DAI_PCM_2)
		return -EINVAL;

	if (dai->stream[SNDRV_PCM_STREAM_PLAYBACK].active &&
	    dai->stream[SNDRV_PCM_STREAM_CAPTURE].active)
		return 0;

	/*
	 * Matches stock mt6855 mtk_dai_pcm_hw_params() for PCM 2 (0x053c):
	 * leave bit 0 (PCM_2_EN) to DAPM while programming format/rate mode.
	 */
	val = AFE_PCM2_INTF_CON_FMT_DEFAULT |
	      (rate_mode << AFE_PCM2_INTF_CON_MODE_SFT);
	return regmap_update_bits(afe->regmap, AFE_PCM2_INTF_CON,
				  (unsigned int)~AFE_PCM2_INTF_CON_EN, val);
}

static const struct snd_soc_dai_ops mtk_dai_pcm_ops = {
	.hw_params = mtk_dai_pcm_hw_params,
};

#define MTK_PCM_SPEECH_RATES (SNDRV_PCM_RATE_8000 | \
			      SNDRV_PCM_RATE_16000 | \
			      SNDRV_PCM_RATE_32000 | \
			      SNDRV_PCM_RATE_48000)

#define MTK_PCM_SPEECH_FORMATS (SNDRV_PCM_FMTBIT_S16_LE | \
				SNDRV_PCM_FMTBIT_S24_LE | \
				SNDRV_PCM_FMTBIT_S32_LE)

static struct snd_soc_dai_driver mtk_dai_pcm_driver[] = {
	{
		.name = "PCM 2",
		.id = MT6855_DAI_PCM_2,
		.playback = {
			.stream_name = "PCM 2 Playback",
			.channels_min = 1,
			.channels_max = 2,
			.rates = MTK_PCM_SPEECH_RATES,
			.formats = MTK_PCM_SPEECH_FORMATS,
		},
		.capture = {
			.stream_name = "PCM 2 Capture",
			.channels_min = 1,
			.channels_max = 2,
			.rates = MTK_PCM_SPEECH_RATES,
			.formats = MTK_PCM_SPEECH_FORMATS,
		},
		.ops = &mtk_dai_pcm_ops,
	},
};

static struct snd_soc_dai_driver mtk_dai_hostless_driver[] = {
	{
		.name = "Hostless Speech DAI",
		.id = MT6855_DAI_HOSTLESS_SPEECH,
		.playback = {
			.stream_name = "Hostless Speech DL",
			.channels_min = 1,
			.channels_max = 2,
			.rates = MTK_PCM_SPEECH_RATES,
			.formats = MTK_PCM_SPEECH_FORMATS,
		},
		.capture = {
			.stream_name = "Hostless Speech UL",
			.channels_min = 1,
			.channels_max = 2,
			.rates = MTK_PCM_SPEECH_RATES,
			.formats = MTK_PCM_SPEECH_FORMATS,
		},
	},
};

/*
 * Hostless Speech PCM pacing component: keeps ALSA playback/capture streams
 * running cleanly at the negotiated sample rate while the actual voice audio
 * flows directly inside MT6855 AFE <-> MD1 hardware over PCM 2.
 */
struct mt6855_hostless_stream {
	struct snd_pcm_substream *substream;
	struct hrtimer timer;
	spinlock_t lock;
	ktime_t period_kt;
	ktime_t last_kt;
	u64 frames_elapsed;
	unsigned int rate;
	snd_pcm_uframes_t buffer_size;
	bool running;
};

static const struct snd_pcm_hardware mt6855_hostless_hardware = {
	.info = SNDRV_PCM_INFO_MMAP |
		SNDRV_PCM_INFO_INTERLEAVED |
		SNDRV_PCM_INFO_MMAP_VALID,
	.formats = MTK_PCM_SPEECH_FORMATS,
	.rates = MTK_PCM_SPEECH_RATES,
	.rate_min = 8000,
	.rate_max = 48000,
	.channels_min = 1,
	.channels_max = 2,
	.buffer_bytes_max = 64 * 1024,
	.period_bytes_min = 160,
	.period_bytes_max = 16 * 1024,
	.periods_min = 2,
	.periods_max = 16,
};

static enum hrtimer_restart mt6855_hostless_timer_cb(struct hrtimer *timer)
{
	struct mt6855_hostless_stream *hs =
		container_of(timer, struct mt6855_hostless_stream, timer);
	unsigned long flags;
	bool running;
	ktime_t period;

	spin_lock_irqsave(&hs->lock, flags);
	running = hs->running;
	period = hs->period_kt;
	spin_unlock_irqrestore(&hs->lock, flags);

	if (!running)
		return HRTIMER_NORESTART;

	snd_pcm_period_elapsed(hs->substream);
	hrtimer_forward_now(timer, period);
	return HRTIMER_RESTART;
}

static int mt6855_hostless_open(struct snd_soc_component *component,
				struct snd_pcm_substream *substream)
{
	struct mtk_base_afe *afe = snd_soc_component_get_drvdata(component);
	struct mt6855_hostless_stream *hs;
	int ret;

	ret = pm_runtime_resume_and_get(afe->dev);
	if (ret)
		return ret;

	hs = kzalloc_obj(*hs);
	if (!hs) {
		pm_runtime_put_sync(afe->dev);
		return -ENOMEM;
	}

	hs->substream = substream;
	spin_lock_init(&hs->lock);
	hrtimer_setup(&hs->timer, mt6855_hostless_timer_cb,
		      CLOCK_MONOTONIC, HRTIMER_MODE_REL);
	substream->runtime->private_data = hs;

	snd_soc_set_runtime_hwparams(substream, &mt6855_hostless_hardware);
	ret = snd_pcm_hw_constraint_integer(substream->runtime,
					    SNDRV_PCM_HW_PARAM_PERIODS);
	if (ret < 0) {
		substream->runtime->private_data = NULL;
		kfree(hs);
		pm_runtime_put_sync(afe->dev);
		return ret;
	}
	return 0;
}

static int mt6855_hostless_close(struct snd_soc_component *component,
				 struct snd_pcm_substream *substream)
{
	struct mtk_base_afe *afe = snd_soc_component_get_drvdata(component);
	struct mt6855_hostless_stream *hs = substream->runtime->private_data;

	if (hs) {
		unsigned long flags;

		spin_lock_irqsave(&hs->lock, flags);
		hs->running = false;
		spin_unlock_irqrestore(&hs->lock, flags);
		hrtimer_cancel(&hs->timer);
		substream->runtime->private_data = NULL;
		kfree(hs);
	}
	pm_runtime_put_sync(afe->dev);
	return 0;
}

static int mt6855_hostless_hw_params(struct snd_soc_component *component,
				     struct snd_pcm_substream *substream,
				     struct snd_pcm_hw_params *params)
{
	struct mt6855_hostless_stream *hs = substream->runtime->private_data;
	unsigned int rate = params_rate(params);
	unsigned int period_size = params_period_size(params);
	unsigned long flags;
	u64 period_ns;

	if (!rate || !period_size)
		return -EINVAL;

	period_ns = div64_u64((u64)period_size * NSEC_PER_SEC, rate);
	if (period_ns < NSEC_PER_MSEC)
		period_ns = NSEC_PER_MSEC;

	spin_lock_irqsave(&hs->lock, flags);
	hs->rate = rate;
	hs->buffer_size = params_buffer_size(params);
	hs->period_kt = ns_to_ktime(period_ns);
	spin_unlock_irqrestore(&hs->lock, flags);

	return 0;
}

static int mt6855_hostless_prepare(struct snd_soc_component *component,
				   struct snd_pcm_substream *substream)
{
	struct mt6855_hostless_stream *hs = substream->runtime->private_data;
	unsigned long flags;

	spin_lock_irqsave(&hs->lock, flags);
	hs->frames_elapsed = 0;
	hs->last_kt = ktime_get();
	spin_unlock_irqrestore(&hs->lock, flags);

	return 0;
}

static int mt6855_hostless_trigger(struct snd_soc_component *component,
				   struct snd_pcm_substream *substream,
				   int cmd)
{
	struct mt6855_hostless_stream *hs = substream->runtime->private_data;
	unsigned long flags;

	switch (cmd) {
	case SNDRV_PCM_TRIGGER_START:
	case SNDRV_PCM_TRIGGER_RESUME:
	case SNDRV_PCM_TRIGGER_PAUSE_RELEASE:
		spin_lock_irqsave(&hs->lock, flags);
		hs->running = true;
		hs->last_kt = ktime_get();
		hrtimer_start(&hs->timer, hs->period_kt, HRTIMER_MODE_REL);
		spin_unlock_irqrestore(&hs->lock, flags);
		return 0;
	case SNDRV_PCM_TRIGGER_STOP:
	case SNDRV_PCM_TRIGGER_SUSPEND:
	case SNDRV_PCM_TRIGGER_PAUSE_PUSH:
		spin_lock_irqsave(&hs->lock, flags);
		hs->running = false;
		spin_unlock_irqrestore(&hs->lock, flags);
		hrtimer_try_to_cancel(&hs->timer);
		return 0;
	default:
		return -EINVAL;
	}
}

static snd_pcm_uframes_t
mt6855_hostless_pointer(struct snd_soc_component *component,
			struct snd_pcm_substream *substream)
{
	struct mt6855_hostless_stream *hs = substream->runtime->private_data;
	unsigned long flags;
	snd_pcm_uframes_t pos = 0;

	spin_lock_irqsave(&hs->lock, flags);
	if (hs->buffer_size && hs->rate) {
		if (hs->running) {
			ktime_t now = ktime_get();
			s64 delta_ns = ktime_to_ns(ktime_sub(now, hs->last_kt));

			if (delta_ns > 0) {
				u64 adv = div64_u64((u64)delta_ns * hs->rate,
						    NSEC_PER_SEC);
				hs->frames_elapsed += adv;
				hs->last_kt = ktime_add_ns(hs->last_kt,
					div64_u64(adv * NSEC_PER_SEC, hs->rate));
			}
		}
		pos = div64_u64(hs->frames_elapsed, hs->buffer_size);
		pos = hs->frames_elapsed - pos * hs->buffer_size;
	}
	spin_unlock_irqrestore(&hs->lock, flags);

	return pos;
}

static int mt6855_hostless_pcm_construct(struct snd_soc_component *component,
					 struct snd_soc_pcm_runtime *rtd)
{
	return snd_pcm_set_managed_buffer_all(rtd->pcm, SNDRV_DMA_TYPE_VMALLOC,
					      NULL, 0, 0);
}

static const struct snd_soc_component_driver mt6855_hostless_component = {
	.name = MT6855_HOSTLESS_PCM_NAME,
	.dapm_routes = mtk_dai_hostless_routes,
	.num_dapm_routes = ARRAY_SIZE(mtk_dai_hostless_routes),
	.open = mt6855_hostless_open,
	.close = mt6855_hostless_close,
	.hw_params = mt6855_hostless_hw_params,
	.prepare = mt6855_hostless_prepare,
	.trigger = mt6855_hostless_trigger,
	.pointer = mt6855_hostless_pointer,
	.pcm_new = mt6855_hostless_pcm_construct,
};

static int mt6855_hostless_pcm_probe(struct platform_device *pdev)
{
	struct mtk_base_afe *const *afe_p = dev_get_platdata(&pdev->dev);

	if (!afe_p || !*afe_p)
		return -ENODEV;

	/*
	 * Register the hostless PCM component and Hostless Speech DAI from a
	 * bound platform_driver probe so pdev->dev.driver is non-NULL when
	 * ASoC fmt_single_name() inspects dev->driver->name (#102), and keep
	 * Hostless Speech DAI off the AFE component so mtk_afe_pcm_new() and
	 * mtk_afe_pcm_pointer() never collide with Hostless_Speech (#100).
	 */
	platform_set_drvdata(pdev, *afe_p);
	return devm_snd_soc_register_component(&pdev->dev,
					       &mt6855_hostless_component,
					       mtk_dai_hostless_driver,
					       ARRAY_SIZE(mtk_dai_hostless_driver));
}

static struct platform_driver mt6855_hostless_pcm_driver = {
	.driver = {
		.name = MT6855_HOSTLESS_PCM_NAME,
	},
	.probe = mt6855_hostless_pcm_probe,
};

int mt6855_hostless_driver_register(void)
{
	return platform_driver_register(&mt6855_hostless_pcm_driver);
}

void mt6855_hostless_driver_unregister(void)
{
	platform_driver_unregister(&mt6855_hostless_pcm_driver);
}

static void mt6855_hostless_unregister_pdev(void *data)
{
	platform_device_unregister(data);
}

int mt6855_dai_pcm_register(struct mtk_base_afe *afe)
{
	struct mt6855_afe_private *afe_priv = afe->platform_priv;
	struct mtk_base_afe_dai *dai;
	struct platform_device *pdev;
	int ret;

	dai = devm_kzalloc(afe->dev, sizeof(*dai), GFP_KERNEL);
	if (!dai)
		return -ENOMEM;

	list_add(&dai->list, &afe->sub_dais);
	dai->dai_drivers = mtk_dai_pcm_driver;
	dai->num_dai_drivers = ARRAY_SIZE(mtk_dai_pcm_driver);
	dai->dapm_widgets = mtk_dai_pcm_widgets;
	dai->num_dapm_widgets = ARRAY_SIZE(mtk_dai_pcm_widgets);
	dai->dapm_routes = mtk_dai_pcm_routes;
	dai->num_dapm_routes = ARRAY_SIZE(mtk_dai_pcm_routes);

	pdev = platform_device_alloc(MT6855_HOSTLESS_PCM_NAME,
				     PLATFORM_DEVID_NONE);
	if (!pdev)
		return -ENOMEM;

	/*
	 * Leave pdev->dev.parent unset: soc_component_to_node() falls back to
	 * parent->of_node when dev.of_node is NULL, which caused this
	 * component to match every AFE of_node DAI link (Playback_1..3,
	 * Capture_1..2, etc.) and fail snd_soc_pcm_component_new() with
	 * -EINVAL on double snd_pcm_set_managed_buffer_all() (#100).
	 */
	ret = platform_device_add_data(pdev, &afe, sizeof(afe));
	if (ret) {
		platform_device_put(pdev);
		return ret;
	}

	ret = platform_device_add(pdev);
	if (ret) {
		platform_device_put(pdev);
		return ret;
	}

	ret = devm_add_action_or_reset(afe->dev,
				       mt6855_hostless_unregister_pdev, pdev);
	if (ret)
		return ret;

	if (!device_is_bound(&pdev->dev))
		return -ENODEV;

	afe_priv->hostless_pdev = pdev;
	return 0;
}
