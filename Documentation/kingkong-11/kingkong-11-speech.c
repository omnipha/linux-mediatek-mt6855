// SPDX-License-Identifier: GPL-2.0
/*
 * kingkong-11-speech.c -- MD1 Gen97 speech control daemon for KingKong 11
 *
 * Manages /dev/ccci_aud (framed sph_msg_t mailbox/payload protocol) and
 * /dev/ccci_raw_audio (0xd000 shared-memory rings) independently of
 * kingkong-11-modem's AT/CMUX DLCI 3 path.
 *
 * Drives the MT6855 AFE crossbar, MT6369 earpiece (RCV Mux / Handset Volume),
 * and Hostless_Speech (pcmC0D5p/D5c) directly via <sound/asound.h> ioctls,
 * and monitors ModemManager1 Voice call state over system sd-bus.
 *
 * Build:
 *   gcc -O2 -Wall -Wextra -Werror -o kingkong-11-speech kingkong-11-speech.c -lm -lsystemd
 */

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <limits.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <sound/asound.h>
#include <systemd/sd-bus.h>

#include "kingkong-11-speech.h"

#define DEFAULT_AUD_DEV		"/dev/ccci_aud"
#define DEFAULT_RAW_DEV		"/dev/ccci_raw_audio"
#define DEFAULT_CTL_SOCK	"/run/kingkong-11-speech/ctl.sock"
#define DEFAULT_CARD		0
#define DEFAULT_HOSTLESS_DEV	5
#define DEFAULT_RATE		16000u
#define DEFAULT_HANDSET_VOL	12
#define DEFAULT_UL_GAIN		23
#define CTL_MAX_LINE		2048
#define P2W_LATE_GAP_MS		35u
#define MM_BUS_NAME		"org.freedesktop.ModemManager1"
#define MM_ROOT_PATH		"/org/freedesktop/ModemManager1"
#define MM_VOICE_IFACE		"org.freedesktop.ModemManager1.Modem.Voice"
#define MM_CALL_IFACE		"org.freedesktop.ModemManager1.Call"
#define MTK_CCCI_IOC_GET_MD_STATE _IOR('C', 1, unsigned int)

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static volatile sig_atomic_t g_stop;

static void on_signal(int sig)
{
	(void)sig;
	g_stop = 1;
}

static uint64_t now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)ts.tv_nsec / 1000000ull;
}

static void log_msg(const char *dir, const struct sph_msg *m)
{
	if (m) {
		fprintf(stderr,
			"[speech] %s type=%s id=0x%04x p16=0x%04x p32=0x%08x w0=0x%08x w1=0x%08x w2=0x%08x w3=0x%08x\n",
			dir, m->is_payload ? "pay" : "mbx",
			m->msg_id, m->param16, m->param32,
			m->w0, m->w1, m->w2, m->w3);
	}
}

struct saved_ctl {
	const char *name;
	bool saved;
	bool is_enum;
	long orig_int;
	unsigned int orig_enum;
};

enum route_mode {
	ROUTE_NONE = 0,
	ROUTE_RCV,
	ROUTE_SPK,
};

struct speech_ctx {
	const char *aud_dev;
	const char *raw_dev;
	const char *ctl_sock_path;
	int card;
	int hostless_dev;
	bool no_alsa;
	bool no_mm;
	bool auto_sph_on;
	bool verbose;

	int aud_fd;
	int raw_fd;
	uint8_t *shm;
	int listen_fd;
	int ctl_fd;
	int pcm_pb_fd;
	int pcm_cp_fd;
	sd_bus *bus;
	bool mm_connected;
	bool mm_auto_speech;
	bool mm_sync_needed;
	uint64_t next_bus_retry_ms;
	struct sph_call_tracker calls;

	uint32_t rate;
	uint8_t app;
	uint8_t path;
	uint8_t lb_flag;
	uint8_t lb_delay;
	enum route_mode route;
	int handset_vol;
	int32_t dl_gain;
	int32_t enh1_gain;
	int32_t ul_gain;
	bool ul_mute;
	bool dl_mute;
	bool p2w_wb;
	uint32_t tone_hz;
	uint32_t tone_amp;
	double tone_phase;

	bool hostless_active;
	bool earpiece_enabled;
	bool shm_formatted_once;
	bool auto_started;
	uint64_t open_ms;

	struct sph_pcm_stats last_md_stats;
	uint64_t md_rx_frames;
	uint64_t ap_tx_frames;
	uint32_t ap_tx_underruns;
	uint32_t md_rx_drops;
	uint32_t pcm_pb_xruns;
	uint32_t pcm_cp_xruns;
	struct sph_gap_stats dl_gap;
	struct sph_gap_stats ul_gap;

	struct sph_sm sm;
	struct saved_ctl saved[16];
};

static const char *route_name(enum route_mode r)
{
	switch (r) {
	case ROUTE_RCV:
		return "rcv";
	case ROUTE_SPK:
		return "spk";
	default:
		return "none";
	}
}

/* ---- Direct ALSA ctl/pcm helpers via <sound/asound.h> ---- */

static int alsa_ctl_open(int card)
{
	char path[64];

	snprintf(path, sizeof(path), "/dev/snd/controlC%d", card);
	return open(path, O_RDWR | O_CLOEXEC);
}

static int alsa_ctl_get_info(int fd, const char *name,
			     struct snd_ctl_elem_info *info)
{
	memset(info, 0, sizeof(*info));
	info->id.iface = SNDRV_CTL_ELEM_IFACE_MIXER;
	snprintf((char *)info->id.name, sizeof(info->id.name), "%s", name);
	if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_INFO, info) < 0)
		return -errno;
	return 0;
}

static int alsa_ctl_find_enum_item(int fd, const struct snd_ctl_elem_info *base,
				   const char *label, unsigned int *out_idx)
{
	unsigned int i;

	for (i = 0; i < base->value.enumerated.items; i++) {
		struct snd_ctl_elem_info it = *base;

		it.value.enumerated.item = i;
		if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_INFO, &it) < 0)
			return -errno;
		if (strcmp(it.value.enumerated.name, label) == 0) {
			*out_idx = i;
			return 0;
		}
	}
	return -ENOENT;
}

static int alsa_ctl_save_and_set(struct speech_ctx *ctx, int ctl_fd, size_t slot,
				 const char *name, long int_val,
				 const char *enum_label)
{
	struct snd_ctl_elem_info info;
	struct snd_ctl_elem_value val;
	int rc;

	if (slot >= sizeof(ctx->saved) / sizeof(ctx->saved[0]))
		return -EINVAL;

	rc = alsa_ctl_get_info(ctl_fd, name, &info);
	if (rc < 0)
		return rc;

	memset(&val, 0, sizeof(val));
	val.id = info.id;
	if (ioctl(ctl_fd, SNDRV_CTL_IOCTL_ELEM_READ, &val) < 0)
		return -errno;

	ctx->saved[slot].name = name;
	ctx->saved[slot].saved = true;
	if (info.type == SNDRV_CTL_ELEM_TYPE_ENUMERATED) {
		unsigned int idx = 0;

		ctx->saved[slot].is_enum = true;
		ctx->saved[slot].orig_enum = val.value.enumerated.item[0];
		if (!enum_label)
			return -EINVAL;
		rc = alsa_ctl_find_enum_item(ctl_fd, &info, enum_label, &idx);
		if (rc < 0)
			return rc;
		val.value.enumerated.item[0] = idx;
	} else {
		ctx->saved[slot].is_enum = false;
		ctx->saved[slot].orig_int = val.value.integer.value[0];
		if (info.type == SNDRV_CTL_ELEM_TYPE_BOOLEAN)
			val.value.integer.value[0] = int_val ? 1 : 0;
		else {
			if (int_val < info.value.integer.min)
				int_val = info.value.integer.min;
			if (int_val > info.value.integer.max)
				int_val = info.value.integer.max;
			val.value.integer.value[0] = int_val;
		}
	}

	if (ioctl(ctl_fd, SNDRV_CTL_IOCTL_ELEM_WRITE, &val) < 0)
		return -errno;
	return 0;
}

static void alsa_restore_saved_ctls(struct speech_ctx *ctx)
{
	int ctl_fd;
	size_t i;

	if (ctx->no_alsa)
		return;

	ctl_fd = alsa_ctl_open(ctx->card);
	if (ctl_fd < 0)
		return;

	for (i = sizeof(ctx->saved) / sizeof(ctx->saved[0]); i > 0; i--) {
		struct saved_ctl *s = &ctx->saved[i - 1];
		struct snd_ctl_elem_value val;

		if (!s->saved || !s->name)
			continue;
		memset(&val, 0, sizeof(val));
		val.id.iface = SNDRV_CTL_ELEM_IFACE_MIXER;
		snprintf((char *)val.id.name, sizeof(val.id.name), "%s", s->name);
		if (s->is_enum)
			val.value.enumerated.item[0] = s->orig_enum;
		else
			val.value.integer.value[0] = s->orig_int;
		(void)ioctl(ctl_fd, SNDRV_CTL_IOCTL_ELEM_WRITE, &val);
		s->saved = false;
	}
	close(ctl_fd);
	ctx->earpiece_enabled = false;
}

static void pcm_mask_set(struct snd_mask *m, unsigned int bit)
{
	m->bits[bit / 32u] |= (1u << (bit % 32u));
}

static void pcm_interval_set(struct snd_interval *iv, unsigned int min,
			     unsigned int max)
{
	iv->min = min;
	iv->max = max;
	iv->openmin = 0;
	iv->openmax = 0;
	iv->integer = 1;
	iv->empty = 0;
}

static int alsa_open_hostless_dir(int card, int dev, bool capture,
				  uint32_t rate)
{
	char path[64];
	struct snd_pcm_hw_params hw;
	struct snd_pcm_sw_params sw;
	unsigned int period = rate / 50u; /* 20 ms */
	unsigned int buf = period * 4u;
	int fd, i;

	snprintf(path, sizeof(path), "/dev/snd/pcmC%dD%d%c",
		 card, dev, capture ? 'c' : 'p');
	fd = open(path, O_RDWR | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0) {
		fprintf(stderr, "[speech] open %s failed: %s\n",
			path, strerror(errno));
		return -errno;
	}

	memset(&hw, 0, sizeof(hw));
	for (i = 0; i <= SNDRV_PCM_HW_PARAM_LAST_MASK; i++)
		memset(&hw.masks[i], 0xff, sizeof(hw.masks[i]));
	for (i = 0; i < (SNDRV_PCM_HW_PARAM_LAST_INTERVAL -
			 SNDRV_PCM_HW_PARAM_FIRST_INTERVAL + 1); i++) {
		hw.intervals[i].min = 0;
		hw.intervals[i].max = ~0u;
	}
	hw.rmask = ~0u;
	hw.cmask = 0;
	hw.info = ~0u;

	memset(&hw.masks[SNDRV_PCM_HW_PARAM_ACCESS - SNDRV_PCM_HW_PARAM_FIRST_MASK],
	       0, sizeof(struct snd_mask));
	pcm_mask_set(&hw.masks[SNDRV_PCM_HW_PARAM_ACCESS - SNDRV_PCM_HW_PARAM_FIRST_MASK],
		     SNDRV_PCM_ACCESS_RW_INTERLEAVED);
	memset(&hw.masks[SNDRV_PCM_HW_PARAM_FORMAT - SNDRV_PCM_HW_PARAM_FIRST_MASK],
	       0, sizeof(struct snd_mask));
	pcm_mask_set(&hw.masks[SNDRV_PCM_HW_PARAM_FORMAT - SNDRV_PCM_HW_PARAM_FIRST_MASK],
		     SNDRV_PCM_FORMAT_S16_LE);
	pcm_interval_set(&hw.intervals[SNDRV_PCM_HW_PARAM_CHANNELS - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL],
			 2u, 2u);
	pcm_interval_set(&hw.intervals[SNDRV_PCM_HW_PARAM_RATE - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL],
			 rate, rate);
	pcm_interval_set(&hw.intervals[SNDRV_PCM_HW_PARAM_PERIOD_SIZE - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL],
			 period, period);
	pcm_interval_set(&hw.intervals[SNDRV_PCM_HW_PARAM_BUFFER_SIZE - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL],
			 buf, buf);

	if (ioctl(fd, SNDRV_PCM_IOCTL_HW_PARAMS, &hw) < 0) {
		int err = -errno;

		fprintf(stderr, "[speech] %s HW_PARAMS(%u Hz) failed: %s\n",
			path, rate, strerror(-err));
		close(fd);
		return err;
	}

	memset(&sw, 0, sizeof(sw));
	sw.tstamp_mode = SNDRV_PCM_TSTAMP_NONE;
	sw.period_step = 1;
	sw.avail_min = period;
	sw.start_threshold = 1;
	/* Never auto-stop on underrun/overrun: hostless pacing has no payload */
	sw.stop_threshold = (snd_pcm_uframes_t)(~0ul >> 1);
	sw.silence_threshold = 0;
	sw.silence_size = 0;
	if (ioctl(fd, SNDRV_PCM_IOCTL_SW_PARAMS, &sw) < 0) {
		int err = -errno;

		fprintf(stderr, "[speech] %s SW_PARAMS failed: %s\n",
			path, strerror(-err));
		close(fd);
		return err;
	}

	if (ioctl(fd, SNDRV_PCM_IOCTL_PREPARE) < 0) {
		int err = -errno;

		fprintf(stderr, "[speech] %s PREPARE failed: %s\n",
			path, strerror(-err));
		close(fd);
		return err;
	}
	if (ioctl(fd, SNDRV_PCM_IOCTL_START) < 0) {
		int err = -errno;

		fprintf(stderr, "[speech] %s START failed: %s\n",
			path, strerror(-err));
		close(fd);
		return err;
	}
	return fd;
}

static void alsa_close_hostless(struct speech_ctx *ctx)
{
	if (ctx->pcm_pb_fd >= 0) {
		(void)ioctl(ctx->pcm_pb_fd, SNDRV_PCM_IOCTL_DROP);
		close(ctx->pcm_pb_fd);
		ctx->pcm_pb_fd = -1;
	}
	if (ctx->pcm_cp_fd >= 0) {
		(void)ioctl(ctx->pcm_cp_fd, SNDRV_PCM_IOCTL_DROP);
		close(ctx->pcm_cp_fd);
		ctx->pcm_cp_fd = -1;
	}
	ctx->hostless_active = false;
	alsa_restore_saved_ctls(ctx);
}

static int alsa_ctl_read_bool(int ctl_fd, const char *name, bool *out)
{
	struct snd_ctl_elem_info info;
	struct snd_ctl_elem_value val;
	int rc;

	rc = alsa_ctl_get_info(ctl_fd, name, &info);
	if (rc < 0)
		return rc;
	memset(&val, 0, sizeof(val));
	val.id = info.id;
	if (ioctl(ctl_fd, SNDRV_CTL_IOCTL_ELEM_READ, &val) < 0)
		return -errno;
	*out = val.value.integer.value[0] != 0;
	return 0;
}

static int alsa_ctl_write_value(int ctl_fd, const char *name, long int_val,
				const char *enum_label)
{
	struct snd_ctl_elem_info info;
	struct snd_ctl_elem_value val;
	int rc;

	rc = alsa_ctl_get_info(ctl_fd, name, &info);
	if (rc < 0)
		return rc;

	memset(&val, 0, sizeof(val));
	val.id = info.id;
	if (info.type == SNDRV_CTL_ELEM_TYPE_ENUMERATED) {
		unsigned int idx = 0;

		if (!enum_label)
			return -EINVAL;
		rc = alsa_ctl_find_enum_item(ctl_fd, &info, enum_label, &idx);
		if (rc < 0)
			return rc;
		val.value.enumerated.item[0] = idx;
	} else if (info.type == SNDRV_CTL_ELEM_TYPE_BOOLEAN) {
		val.value.integer.value[0] = int_val ? 1 : 0;
	} else {
		if (int_val < info.value.integer.min)
			int_val = info.value.integer.min;
		if (int_val > info.value.integer.max)
			int_val = info.value.integer.max;
		val.value.integer.value[0] = int_val;
	}

	if (ioctl(ctl_fd, SNDRV_CTL_IOCTL_ELEM_WRITE, &val) < 0)
		return -errno;
	return 0;
}

static int alsa_apply_route_live(struct speech_ctx *ctx, enum route_mode route)
{
	int ctl_fd, rc = 0;

	ctx->route = route;
	if (ctx->no_alsa)
		return 0;

	ctl_fd = alsa_ctl_open(ctx->card);
	if (ctl_fd < 0)
		return -errno;

	if (route == ROUTE_RCV) {
		rc = alsa_ctl_write_value(ctl_fd, "I2S3_CH1 PCM_2_CAP_CH1", 0, NULL);
		if (rc == 0)
			rc = alsa_ctl_write_value(ctl_fd, "I2S3_CH2 PCM_2_CAP_CH1", 0, NULL);
		if (rc == 0)
			rc = alsa_ctl_write_value(ctl_fd, "ADDA_DL_CH1 PCM_2_CAP_CH1", 1, NULL);
		if (rc == 0)
			rc = alsa_ctl_write_value(ctl_fd, "ADDA_DL_CH2 PCM_2_CAP_CH1", 1, NULL);
		if (rc == 0)
			rc = alsa_ctl_write_value(ctl_fd, "RCV Mux", 0, "Voice Playback");
		if (rc == 0)
			rc = alsa_ctl_write_value(ctl_fd, "Handset Volume", ctx->handset_vol, NULL);
		ctx->earpiece_enabled = (rc == 0);
	} else if (route == ROUTE_SPK) {
		rc = alsa_ctl_write_value(ctl_fd, "RCV Mux", 0, "Open");
		if (rc == 0)
			rc = alsa_ctl_write_value(ctl_fd, "Handset Volume", 0, NULL);
		if (rc == 0)
			rc = alsa_ctl_write_value(ctl_fd, "ADDA_DL_CH1 PCM_2_CAP_CH1", 0, NULL);
		if (rc == 0)
			rc = alsa_ctl_write_value(ctl_fd, "ADDA_DL_CH2 PCM_2_CAP_CH1", 0, NULL);
		if (rc == 0)
			rc = alsa_ctl_write_value(ctl_fd, "I2S3_CH1 PCM_2_CAP_CH1", 1, NULL);
		if (rc == 0)
			rc = alsa_ctl_write_value(ctl_fd, "I2S3_CH2 PCM_2_CAP_CH1", 1, NULL);
		ctx->earpiece_enabled = false;
	} else {
		rc = alsa_ctl_write_value(ctl_fd, "RCV Mux", 0, "Open");
		if (rc == 0)
			rc = alsa_ctl_write_value(ctl_fd, "Handset Volume", 0, NULL);
		if (rc == 0)
			rc = alsa_ctl_write_value(ctl_fd, "ADDA_DL_CH1 PCM_2_CAP_CH1", 0, NULL);
		if (rc == 0)
			rc = alsa_ctl_write_value(ctl_fd, "ADDA_DL_CH2 PCM_2_CAP_CH1", 0, NULL);
		if (rc == 0)
			rc = alsa_ctl_write_value(ctl_fd, "I2S3_CH1 PCM_2_CAP_CH1", 0, NULL);
		if (rc == 0)
			rc = alsa_ctl_write_value(ctl_fd, "I2S3_CH2 PCM_2_CAP_CH1", 0, NULL);
		ctx->earpiece_enabled = false;
	}
	close(ctl_fd);
	return rc;
}

static void alsa_query_pcm_status(int fd, const char **state_out,
				  unsigned long long *hw_ptr_out,
				  uint32_t *xruns_io)
{
	struct snd_pcm_status st;

	*state_out = "closed";
	*hw_ptr_out = 0;
	if (fd < 0)
		return;
	memset(&st, 0, sizeof(st));
	if (ioctl(fd, SNDRV_PCM_IOCTL_STATUS, &st) < 0) {
		*state_out = "err";
		return;
	}
	*hw_ptr_out = (unsigned long long)st.hw_ptr;
	switch (st.state) {
	case SNDRV_PCM_STATE_OPEN:
		*state_out = "open";
		break;
	case SNDRV_PCM_STATE_SETUP:
		*state_out = "setup";
		break;
	case SNDRV_PCM_STATE_PREPARED:
		*state_out = "prepared";
		break;
	case SNDRV_PCM_STATE_RUNNING:
		*state_out = "running";
		break;
	case SNDRV_PCM_STATE_XRUN:
		*state_out = "xrun";
		if (xruns_io)
			(*xruns_io)++;
		break;
	case SNDRV_PCM_STATE_DRAINING:
		*state_out = "draining";
		break;
	case SNDRV_PCM_STATE_PAUSED:
		*state_out = "paused";
		break;
	case SNDRV_PCM_STATE_SUSPENDED:
		*state_out = "suspended";
		break;
	default:
		*state_out = "other";
		break;
	}
}

static int alsa_start_hostless(struct speech_ctx *ctx)
{
	int ctl_fd, rc;
	size_t slot = 0;

	if (ctx->no_alsa) {
		ctx->hostless_active = false;
		return 0;
	}

	alsa_close_hostless(ctx);

	ctl_fd = alsa_ctl_open(ctx->card);
	if (ctl_fd < 0)
		return -errno;

	/* Save and apply sane MT6855/MT6369 uplink & DAC defaults */
	rc = alsa_ctl_save_and_set(ctx, ctl_fd, slot++,
				   "MTKAIF_DMIC Switch", 0, NULL);
	if (rc == 0)
		rc = alsa_ctl_save_and_set(ctx, ctl_fd, slot++,
					   "UL_SRC_MUX", 0, "AMIC");
	if (rc == 0)
		rc = alsa_ctl_save_and_set(ctx, ctl_fd, slot++,
					   "PGA_L_Mux", 0, "AIN0");
	if (rc == 0)
		rc = alsa_ctl_save_and_set(ctx, ctl_fd, slot++,
					   "ADC_L_Mux", 0, "Left Preamplifier");
	if (rc == 0)
		rc = alsa_ctl_save_and_set(ctx, ctl_fd, slot++,
					   "DAC In Mux", 0, "Normal Path");
	if (rc == 0)
		rc = alsa_ctl_save_and_set(ctx, ctl_fd, slot++,
					   "PCM_2_PB_CH1 ADDA_UL_CH1", 1, NULL);

	/* Save all route controls so live route switches restore cleanly */
	if (rc == 0)
		rc = alsa_ctl_save_and_set(ctx, ctl_fd, slot++,
					   "ADDA_DL_CH1 PCM_2_CAP_CH1",
					   ctx->route == ROUTE_RCV ? 1 : 0, NULL);
	if (rc == 0)
		rc = alsa_ctl_save_and_set(ctx, ctl_fd, slot++,
					   "ADDA_DL_CH2 PCM_2_CAP_CH1",
					   ctx->route == ROUTE_RCV ? 1 : 0, NULL);
	if (rc == 0)
		rc = alsa_ctl_save_and_set(ctx, ctl_fd, slot++,
					   "RCV Mux", 0,
					   ctx->route == ROUTE_RCV ? "Voice Playback" : "Open");
	if (rc == 0)
		rc = alsa_ctl_save_and_set(ctx, ctl_fd, slot++,
					   "Handset Volume",
					   ctx->route == ROUTE_RCV ? ctx->handset_vol : 0, NULL);
	if (rc == 0)
		rc = alsa_ctl_save_and_set(ctx, ctl_fd, slot++,
					   "I2S3_CH1 PCM_2_CAP_CH1",
					   ctx->route == ROUTE_SPK ? 1 : 0, NULL);
	if (rc == 0)
		rc = alsa_ctl_save_and_set(ctx, ctl_fd, slot++,
					   "I2S3_CH2 PCM_2_CAP_CH1",
					   ctx->route == ROUTE_SPK ? 1 : 0, NULL);
	close(ctl_fd);
	if (rc < 0) {
		fprintf(stderr, "[speech] mixer setup failed: %s\n",
			strerror(-rc));
		alsa_restore_saved_ctls(ctx);
		return rc;
	}
	ctx->earpiece_enabled = (ctx->route == ROUTE_RCV);

	ctx->pcm_pb_fd = alsa_open_hostless_dir(ctx->card, ctx->hostless_dev,
						false, ctx->rate);
	if (ctx->pcm_pb_fd < 0) {
		rc = ctx->pcm_pb_fd;
		alsa_restore_saved_ctls(ctx);
		return rc;
	}
	ctx->pcm_cp_fd = alsa_open_hostless_dir(ctx->card, ctx->hostless_dev,
						true, ctx->rate);
	if (ctx->pcm_cp_fd < 0) {
		rc = ctx->pcm_cp_fd;
		alsa_close_hostless(ctx);
		return rc;
	}
	ctx->hostless_active = true;
	fprintf(stderr,
		"[speech] hostless hw:%d,%d running at %u Hz route=%s vol=%d\n",
		ctx->card, ctx->hostless_dev, ctx->rate,
		route_name(ctx->route), ctx->handset_vol);
	return 0;
}

/* ---- /dev/ccci_aud & /dev/ccci_raw_audio helpers ---- */

static int tx_raw(struct speech_ctx *ctx, const uint8_t *buf, size_t len,
		  uint16_t msg_id, bool expect_ack)
{
	ssize_t n;

	if (ctx->aud_fd < 0)
		return -ENODEV;

	n = write(ctx->aud_fd, buf, len);
	if (n < 0) {
		fprintf(stderr, "[speech] TX 0x%04x write failed: %s\n",
			msg_id, strerror(errno));
		return -errno;
	}
	if ((size_t)n != len) {
		fprintf(stderr, "[speech] TX 0x%04x short write %zd/%zu\n",
			msg_id, n, len);
		return -EIO;
	}

	ctx->sm.last_tx_id = msg_id;
	ctx->sm.tx_count++;
	if (expect_ack)
		ctx->sm.pending_ack_ap_id = msg_id;

	if (ctx->verbose || (msg_id != MSG_A2M_P2W_DL_DATA_NOTIFY &&
			     msg_id != MSG_A2M_P2W_UL_DATA_ACK)) {
		fprintf(stderr,
			"[speech] TX id=0x%04x len=%zu w0=0x%08x w1=0x%08x w2=0x%08x w3=0x%08x\n",
			msg_id, len,
			sph_get_le32(buf + 0), sph_get_le32(buf + 4),
			sph_get_le32(buf + 8), sph_get_le32(buf + 12));
	}
	return 0;
}

static int tx_mbx(struct speech_ctx *ctx, uint16_t msg_id, uint16_t p16,
		  uint32_t p32, bool expect_ack)
{
	uint8_t pkt[SPH_MSG_MBX_LEN];

	sph_pack_mailbox(pkt, msg_id, p16, p32);
	return tx_raw(ctx, pkt, sizeof(pkt), msg_id, expect_ack);
}

static int tx_payload(struct speech_ctx *ctx, uint16_t msg_id, uint16_t dtype,
		      const uint8_t *payload, uint16_t plen, bool expect_ack)
{
	uint8_t pkt[SPH_MSG_TX_PAY_HDR + SPH_INFO_SIZE];
	size_t n;

	n = sph_pack_payload(pkt, sizeof(pkt), msg_id, dtype, payload, plen);
	if (!n)
		return -EMSGSIZE;
	return tx_raw(ctx, pkt, n, msg_id, expect_ack);
}

static void fill_p2w_frame(struct speech_ctx *ctx, uint8_t *out, size_t bytes)
{
	size_t n = bytes / 2u;
	size_t i;

	if (ctx->tone_hz == 0 || ctx->tone_amp == 0) {
		memset(out, 0, bytes);
		return;
	}
	for (i = 0; i < n; i++) {
		double v = (double)ctx->tone_amp * sin(ctx->tone_phase);
		int16_t s = (int16_t)(v > 32767.0 ? 32767.0 :
				      (v < -32768.0 ? -32768.0 : v));

		sph_put_le16(out + i * 2u, (uint16_t)s);
		ctx->tone_phase += 2.0 * M_PI * (double)ctx->tone_hz /
				   (double)ctx->rate;
		if (ctx->tone_phase >= 2.0 * M_PI)
			ctx->tone_phase -= 2.0 * M_PI;
	}
}

static int handle_rx_packet(struct speech_ctx *ctx, const uint8_t *buf,
			    size_t len)
{
	struct sph_msg msg;
	enum sph_rx_action act;
	int rc;

	rc = sph_parse_rx(buf, len, &msg);
	if (rc < 0) {
		ctx->sm.rx_parse_errs++;
		fprintf(stderr, "[speech] RX parse err=%d len=%zu\n", rc, len);
		return 0;
	}

	act = sph_sm_on_rx(&ctx->sm, &msg);
	if (ctx->verbose || (msg.msg_id != MSG_M2A_P2W_DL_DATA_REQ &&
			     msg.msg_id != MSG_M2A_P2W_UL_DATA_NOTIFY))
		log_msg("RX", &msg);

	switch (act) {
	case SPH_ACT_ACK_ALIVE:
		rc = tx_mbx(ctx, MSG_A2M_MD_ALIVE_ACK_BACK, 0, 0, false);
		if (rc == 0)
			ctx->sm.md_alive_acked = true;
		return rc;
	case SPH_ACT_ACK_EPOF:
		alsa_close_hostless(ctx);
		return tx_mbx(ctx, MSG_A2M_EPOF_ACK, 0, 0, false);
	case SPH_ACT_ACK_NET_CODEC:
		return tx_mbx(ctx, MSG_A2M_NET_CODEC_ACK, 0, 0, false);
	case SPH_ACT_P2W_DL_REQ:
		sph_gap_stats_record(&ctx->dl_gap, now_ms(), P2W_LATE_GAP_MS);
		if (ctx->shm) {
			uint16_t req = msg.param16;
			uint8_t frame[1920];
			uint32_t widx = 0;
			uint16_t wlen = 0;

			if (req == 0 || req > sizeof(frame))
				req = (uint16_t)((ctx->rate / 50u) * 2u);
			if (req > sizeof(frame))
				req = sizeof(frame);
			fill_p2w_frame(ctx, frame, req);
			if (sph_shm_ap_write(ctx->shm, SPH_DTYPE_PCM, frame,
					     req, &widx, &wlen) == 0) {
				ctx->ap_tx_frames++;
				return tx_mbx(ctx, MSG_A2M_P2W_DL_DATA_NOTIFY,
					      wlen, widx, false);
			}
			ctx->ap_tx_underruns++;
		}
		return 0;
	case SPH_ACT_P2W_UL_NOTIFY:
		sph_gap_stats_record(&ctx->ul_gap, now_ms(), P2W_LATE_GAP_MS);
		if (ctx->shm) {
			struct sph_pcm_stats st;

			if (sph_shm_md_drain(ctx->shm, &st) >= 0) {
				ctx->last_md_stats = st;
				ctx->md_rx_frames += st.packets;
			} else {
				ctx->md_rx_drops++;
			}
			return tx_mbx(ctx, MSG_A2M_P2W_UL_DATA_ACK, 0, 0, false);
		}
		return 0;
	default:
		return 0;
	}
}

static int wait_for_ack(struct speech_ctx *ctx, uint16_t expect_md_id,
			uint32_t timeout_ms)
{
	uint64_t deadline = now_ms() + timeout_ms;
	uint8_t buf[SPH_MSG_MAX_PAYLOAD];

	while (now_ms() < deadline) {
		struct pollfd pfd = { .fd = ctx->aud_fd, .events = POLLIN };
		uint64_t rem = deadline - now_ms();
		int prc = poll(&pfd, 1, (int)(rem > 50 ? 50 : rem));

		if (prc < 0) {
			if (errno == EINTR)
				continue;
			return -errno;
		}
		if (prc == 0)
			continue;
		if (pfd.revents & (POLLHUP | POLLERR | POLLNVAL))
			return -EPIPE;
		if (pfd.revents & POLLIN) {
			ssize_t n = read(ctx->aud_fd, buf, sizeof(buf));

			if (n <= 0) {
				if (n < 0 && errno == EAGAIN)
					continue;
				return -EPIPE;
			}
			(void)handle_rx_packet(ctx, buf, (size_t)n);
			if (ctx->sm.last_rx_id == expect_md_id)
				return 0;
		}
	}
	return -ETIMEDOUT;
}

static void close_md_fds(struct speech_ctx *ctx)
{
	alsa_close_hostless(ctx);
	if (ctx->shm && ctx->shm != MAP_FAILED) {
		munmap(ctx->shm, SPH_RAW_SHM_SIZE);
		ctx->shm = NULL;
	}
	if (ctx->raw_fd >= 0) {
		close(ctx->raw_fd);
		ctx->raw_fd = -1;
	}
	if (ctx->aud_fd >= 0) {
		close(ctx->aud_fd);
		ctx->aud_fd = -1;
	}
}

static int open_md_fds(struct speech_ctx *ctx)
{
	int rc;

	ctx->raw_fd = open(ctx->raw_dev, O_RDWR | O_CLOEXEC);
	if (ctx->raw_fd < 0)
		return -errno;

	ctx->shm = mmap(NULL, SPH_RAW_SHM_SIZE, PROT_READ | PROT_WRITE,
			MAP_SHARED, ctx->raw_fd, 0);
	if (ctx->shm == MAP_FAILED) {
		rc = -errno;
		ctx->shm = NULL;
		close(ctx->raw_fd);
		ctx->raw_fd = -1;
		return rc;
	}

	ctx->shm_formatted_once = sph_shm_format_if_needed(ctx->shm,
							   SPH_RAW_SHM_SIZE);
	fprintf(stderr,
		"[speech] raw shm mapped (%s, ap_flag=0x%x md_flag=0x%x md_ver=0x%04x)\n",
		ctx->shm_formatted_once ? "formatted" : "reused",
		sph_get_le32(ctx->shm + SPH_SHM_AP_FLAG_OFF),
		sph_get_le32(ctx->shm + SPH_SHM_MD_FLAG_OFF),
		sph_get_le16(ctx->shm + SPH_SHM_MD_VER_OFF));

	ctx->aud_fd = open(ctx->aud_dev, O_RDWR | O_NONBLOCK | O_CLOEXEC);
	if (ctx->aud_fd < 0) {
		rc = -errno;
		close_md_fds(ctx);
		return rc;
	}

	sph_sm_on_open(&ctx->sm);
	/*
	 * On a speech-only restart after MD1 already sent MD_ALIVE (0xafa0),
	 * shm is reused with md_flag=1 and GET_MD_STATE reports 2 (ready).
	 * Allow SPH_ON immediately instead of wedging in wait_alive.
	 */
	if (!ctx->shm_formatted_once &&
	    (sph_get_le32(ctx->shm + SPH_SHM_MD_FLAG_OFF) & 1u)) {
		unsigned int md_state = 0;

		if (ioctl(ctx->aud_fd, MTK_CCCI_IOC_GET_MD_STATE, &md_state) == 0 &&
		    md_state == 2u) {
			ctx->sm.state = SPH_ST_READY;
			fprintf(stderr,
				"[speech] md already ready (GET_MD_STATE=2, shm reused)\n");
		}
	}
	ctx->open_ms = now_ms();
	ctx->auto_started = false;
	return 0;
}

/* ---- High-level SpeechDriverNormal actions ---- */

static int cmd_apply_gains(struct speech_ctx *ctx, int32_t dl, int32_t enh1,
			   int32_t ul)
{
	int16_t safe_dl = sph_clamp_dl_gain(dl);
	int16_t safe_enh1 = sph_clamp_dl_gain(enh1);
	uint16_t safe_ul = sph_clamp_ul_gain_shifted(ul);
	int rc;

	ctx->dl_gain = safe_dl;
	ctx->enh1_gain = safe_enh1;
	ctx->ul_gain = ul < 0 ? 0 : (ul > 63 ? 63 : ul);

	rc = tx_mbx(ctx, MSG_A2M_SET_DL_GAIN, (uint16_t)safe_dl, 0, false);
	if (rc == 0)
		rc = tx_mbx(ctx, MSG_A2M_SET_ENH1_DL_GAIN,
			    (uint16_t)safe_enh1, 0, false);
	if (rc == 0)
		rc = tx_mbx(ctx, MSG_A2M_SET_UL_GAIN, safe_ul, 0, false);
	return rc;
}

static int cmd_apply_mutes(struct speech_ctx *ctx, bool ul_mute, bool dl_mute)
{
	int rc;

	ctx->ul_mute = ul_mute;
	ctx->dl_mute = dl_mute;
	rc = tx_mbx(ctx, MSG_A2M_SET_UL_MUTE, ul_mute ? 1u : 0u, 0, true);
	if (rc == 0)
		(void)wait_for_ack(ctx, MSG_M2A_SET_UL_MUTE_ACK, 1000);
	rc = tx_mbx(ctx, MSG_A2M_SET_DL_MUTE, dl_mute ? 1u : 0u, 0, true);
	if (rc == 0)
		(void)wait_for_ack(ctx, MSG_M2A_SET_DL_MUTE_ACK, 1000);
	return rc;
}

static int cmd_p2w_set(struct speech_ctx *ctx, bool on, bool wb)
{
	int rc;

	if (on && ctx->sm.state == SPH_ST_P2W) {
		if (ctx->verbose)
			fprintf(stderr,
				"[speech] p2w already active (wb=%d), skipping duplicate TX 0x%04x\n",
				ctx->p2w_wb ? 1 : 0, MSG_A2M_PCM2WAY_ON);
		return 0;
	}

	ctx->p2w_wb = wb;
	if (on) {
		uint16_t flag = wb ? SPH_P2W_FLAG_WB : SPH_P2W_FLAG_NB;

		sph_gap_stats_reset(&ctx->dl_gap);
		sph_gap_stats_reset(&ctx->ul_gap);
		rc = tx_mbx(ctx, MSG_A2M_PCM2WAY_ON, flag, 0, true);
		if (rc < 0)
			return rc;
		return wait_for_ack(ctx, MSG_M2A_PCM2WAY_ON_ACK, 1500);
	}
	rc = tx_mbx(ctx, MSG_A2M_PCM2WAY_OFF, 0, 0, true);
	if (rc < 0)
		return rc;
	return wait_for_ack(ctx, MSG_M2A_PCM2WAY_OFF_ACK, 1500);
}

static int cmd_sph_off(struct speech_ctx *ctx)
{
	int rc = 0;

	if (ctx->aud_fd >= 0) {
		if (ctx->sm.state == SPH_ST_P2W)
			(void)cmd_p2w_set(ctx, false, ctx->p2w_wb);
		if (ctx->sm.state == SPH_ST_ON || ctx->sm.state == SPH_ST_P2W) {
			rc = tx_mbx(ctx, MSG_A2M_SPH_OFF, 0, 0, true);
			if (rc == 0)
				rc = wait_for_ack(ctx, MSG_M2A_SPH_OFF_ACK,
						  1500);
		}
	}
	ctx->sm.loopback = false;
	ctx->tone_hz = 0;
	ctx->mm_auto_speech = false;
	sph_gap_stats_reset(&ctx->dl_gap);
	sph_gap_stats_reset(&ctx->ul_gap);
	alsa_close_hostless(ctx);
	return rc;
}

static int cmd_sph_on(struct speech_ctx *ctx, bool p2w)
{
	uint8_t info[SPH_INFO_SIZE];
	int rc;

	if (ctx->aud_fd < 0)
		return -ENODEV;
	if (sph_rate_to_enum(ctx->rate) < 0)
		return -EINVAL;

	if (ctx->sm.state == SPH_ST_ON || ctx->sm.state == SPH_ST_P2W)
		(void)cmd_sph_off(ctx);

	rc = alsa_start_hostless(ctx);
	if (rc < 0)
		return rc;

	if (sph_build_info(info, ctx->app, ctx->rate, ctx->path,
			   ctx->lb_flag, ctx->lb_delay) < 0) {
		alsa_close_hostless(ctx);
		return -EINVAL;
	}

	rc = tx_payload(ctx, MSG_A2M_SPH_ON, SPH_DTYPE_SPH_INFO, info,
			sizeof(info), true);
	if (rc < 0) {
		alsa_close_hostless(ctx);
		return rc;
	}
	rc = wait_for_ack(ctx, MSG_M2A_SPH_ON_ACK, 2000);
	if (rc < 0) {
		alsa_close_hostless(ctx);
		return rc;
	}
	ctx->sm.loopback = (ctx->app == SPH_APP_LOOPBACK);

	(void)tx_payload(ctx, MSG_A2M_SET_SPEECH_MODE, SPH_DTYPE_SPH_INFO,
			 info, sizeof(info), true);
	(void)wait_for_ack(ctx, MSG_M2A_SET_SPEECH_MODE_ACK, 500);

	(void)cmd_apply_mutes(ctx, ctx->ul_mute, ctx->dl_mute);
	(void)cmd_apply_gains(ctx, ctx->dl_gain, ctx->enh1_gain, ctx->ul_gain);

	(void)tx_mbx(ctx, MSG_A2M_SET_ENH, 1, 0, true);
	(void)wait_for_ack(ctx, MSG_M2A_SET_ENH_ACK, 500);

	if (p2w) {
		rc = cmd_p2w_set(ctx, true, ctx->rate >= 16000u);
		if (rc < 0)
			return rc;
	}
	return 0;
}

/* ---- Minimal local Unix control socket JSON parser/responder ---- */

static bool json_get_str(const char *js, const char *key, char *out,
			 size_t out_cap)
{
	char pat[64];
	const char *p, *q;
	size_t n;

	snprintf(pat, sizeof(pat), "\"%s\"", key);
	p = strstr(js, pat);
	if (!p)
		return false;
	p = strchr(p + strlen(pat), ':');
	if (!p)
		return false;
	p++;
	while (*p == ' ' || *p == '\t')
		p++;
	if (*p != '"')
		return false;
	p++;
	q = strchr(p, '"');
	if (!q)
		return false;
	n = (size_t)(q - p);
	if (n >= out_cap)
		n = out_cap - 1;
	memcpy(out, p, n);
	out[n] = '\0';
	return true;
}

static bool json_get_int(const char *js, const char *key, long *out)
{
	char pat[64];
	const char *p;
	char *end = NULL;
	long v;

	snprintf(pat, sizeof(pat), "\"%s\"", key);
	p = strstr(js, pat);
	if (!p)
		return false;
	p = strchr(p + strlen(pat), ':');
	if (!p)
		return false;
	p++;
	while (*p == ' ' || *p == '\t')
		p++;
	errno = 0;
	v = strtol(p, &end, 10);
	if (end == p || errno != 0)
		return false;
	*out = v;
	return true;
}

static bool json_get_bool(const char *js, const char *key, bool *out)
{
	char pat[64];
	const char *p;

	snprintf(pat, sizeof(pat), "\"%s\"", key);
	p = strstr(js, pat);
	if (!p)
		return false;
	p = strchr(p + strlen(pat), ':');
	if (!p)
		return false;
	p++;
	while (*p == ' ' || *p == '\t')
		p++;
	if (strncmp(p, "true", 4) == 0) {
		*out = true;
		return true;
	}
	if (strncmp(p, "false", 5) == 0) {
		*out = false;
		return true;
	}
	return false;
}

static int parse_route_str(const char *s, enum route_mode *out)
{
	if (strcmp(s, "rcv") == 0)
		*out = ROUTE_RCV;
	else if (strcmp(s, "spk") == 0)
		*out = ROUTE_SPK;
	else if (strcmp(s, "none") == 0)
		*out = ROUTE_NONE;
	else
		return -EINVAL;
	return 0;
}

static void ctl_reply(int fd, const char *line)
{
	size_t len = strlen(line);

	(void)write(fd, line, len);
	(void)write(fd, "\n", 1);
}

static void format_status(struct speech_ctx *ctx, char *buf, size_t cap)
{
	struct sph_ring_desc ap = { 0 }, md = { 0 };
	const char *pb_st, *cp_st;
	unsigned long long pb_hw, cp_hw;

	if (ctx->shm) {
		sph_shm_read_desc(ctx->shm, SPH_SHM_AP_DESC_OFF, &ap);
		sph_shm_read_desc(ctx->shm, SPH_SHM_MD_DESC_OFF, &md);
	}
	alsa_query_pcm_status(ctx->pcm_pb_fd, &pb_st, &pb_hw, &ctx->pcm_pb_xruns);
	alsa_query_pcm_status(ctx->pcm_cp_fd, &cp_st, &cp_hw, &ctx->pcm_cp_xruns);
	snprintf(buf, cap,
		 "{\"ok\":true,\"state\":\"%s\",\"md_alive_seen\":%s,"
		 "\"md_alive_acked\":%s,\"epof_seen\":%s,\"loopback\":%s,"
		 "\"hostless_active\":%s,\"earpiece_enabled\":%s,"
		 "\"route\":\"%s\",\"rate\":%u,\"handset_vol\":%d,"
		 "\"dl_gain\":%ld,\"enh1_gain\":%ld,\"ul_gain\":%ld,"
		 "\"ul_mute\":%s,\"dl_mute\":%s,"
		 "\"tone_hz\":%u,\"tone_amp\":%u,"
		 "\"last_rx\":\"0x%04x\",\"last_tx\":\"0x%04x\","
		 "\"rx_count\":%u,\"tx_count\":%u,\"ack_count\":%u,"
		 "\"rx_parse_errs\":%u,\"net_codec_count\":%u,\"rat_info_count\":%u,"
		 "\"last_net_codec_p16\":\"0x%04x\",\"last_rat_info_p16\":\"0x%04x\","
		 "\"dl_req_count\":%u,\"ul_notify_count\":%u,"
		 "\"ap_tx_frames\":%llu,\"md_rx_frames\":%llu,"
		 "\"ap_tx_underruns\":%u,\"md_rx_drops\":%u,"
		 "\"dl_req_max_gap_ms\":%u,\"dl_req_late_count\":%u,"
		 "\"ul_notify_max_gap_ms\":%u,\"ul_notify_late_count\":%u,"
		 "\"pcm_pb_state\":\"%s\",\"pcm_pb_hw_ptr\":%llu,\"pcm_pb_xruns\":%u,"
		 "\"pcm_cp_state\":\"%s\",\"pcm_cp_hw_ptr\":%llu,\"pcm_cp_xruns\":%u,"
		 "\"md_rx_rms\":%.1f,\"md_rx_peak\":%u,\"md_rx_nz\":%u,"
		 "\"ap_r\":%u,\"ap_w\":%u,\"md_r\":%u,\"md_w\":%u,"
		 "\"mm_connected\":%s,\"mm_active_calls\":%d,"
		 "\"mm_auto_speech\":%s,\"mm_call_events\":%u,"
		 "\"reopens\":%u}",
		 sph_state_name(ctx->sm.state),
		 ctx->sm.md_alive_seen ? "true" : "false",
		 ctx->sm.md_alive_acked ? "true" : "false",
		 ctx->sm.epof_seen ? "true" : "false",
		 ctx->sm.loopback ? "true" : "false",
		 ctx->hostless_active ? "true" : "false",
		 ctx->earpiece_enabled ? "true" : "false",
		 route_name(ctx->route), ctx->rate, ctx->handset_vol,
		 (long)ctx->dl_gain, (long)ctx->enh1_gain, (long)ctx->ul_gain,
		 ctx->ul_mute ? "true" : "false",
		 ctx->dl_mute ? "true" : "false",
		 ctx->tone_hz, ctx->tone_amp,
		 ctx->sm.last_rx_id, ctx->sm.last_tx_id,
		 ctx->sm.rx_count, ctx->sm.tx_count, ctx->sm.ack_count,
		 ctx->sm.rx_parse_errs, ctx->sm.net_codec_count,
		 ctx->sm.rat_info_count, ctx->sm.last_net_codec_p16,
		 ctx->sm.last_rat_info_p16,
		 ctx->sm.dl_req_count, ctx->sm.ul_notify_count,
		 (unsigned long long)ctx->ap_tx_frames,
		 (unsigned long long)ctx->md_rx_frames,
		 ctx->ap_tx_underruns, ctx->md_rx_drops,
		 ctx->dl_gap.max_gap_ms, ctx->dl_gap.late_count,
		 ctx->ul_gap.max_gap_ms, ctx->ul_gap.late_count,
		 pb_st, pb_hw, ctx->pcm_pb_xruns,
		 cp_st, cp_hw, ctx->pcm_cp_xruns,
		 ctx->last_md_stats.rms, ctx->last_md_stats.peak,
		 ctx->last_md_stats.nonzero,
		 ap.read_idx, ap.write_idx, md.read_idx, md.write_idx,
		 ctx->mm_connected ? "true" : "false",
		 sph_call_tracker_active_count(&ctx->calls),
		 ctx->mm_auto_speech ? "true" : "false",
		 ctx->calls.events,
		 ctx->sm.reopens);
}

static void handle_ctl_line(struct speech_ctx *ctx, int fd, const char *line)
{
	char cmd[64];
	char str[64];
	char resp[2048];
	long iv;
	bool bv;
	int rc;

	if (!json_get_str(line, "cmd", cmd, sizeof(cmd))) {
		ctl_reply(fd, "{\"ok\":false,\"error\":\"missing cmd\"}");
		return;
	}

	if (strcmp(cmd, "status") == 0) {
		format_status(ctx, resp, sizeof(resp));
		ctl_reply(fd, resp);
	} else if (strcmp(cmd, "sph_on") == 0) {
		bool p2w = false;

		ctx->app = SPH_APP_NORMAL;
		ctx->path = 2u;
		ctx->lb_flag = 0u;
		ctx->lb_delay = 0u;
		if (json_get_int(line, "rate", &iv))
			ctx->rate = (uint32_t)iv;
		if (json_get_int(line, "app", &iv))
			ctx->app = (uint8_t)iv;
		if (json_get_int(line, "path", &iv))
			ctx->path = (uint8_t)iv;
		if (json_get_int(line, "lb_flag", &iv))
			ctx->lb_flag = (uint8_t)iv;
		if (json_get_int(line, "lb_delay", &iv))
			ctx->lb_delay = (uint8_t)iv;
		if (json_get_int(line, "handset_vol", &iv))
			ctx->handset_vol = (int)iv;
		if (json_get_str(line, "route", str, sizeof(str))) {
			if (parse_route_str(str, &ctx->route) < 0) {
				ctl_reply(fd, "{\"ok\":false,\"error\":\"bad route\"}");
				return;
			}
		}
		(void)json_get_bool(line, "p2w", &p2w);
		rc = cmd_sph_on(ctx, p2w);
		snprintf(resp, sizeof(resp),
			 "{\"ok\":%s,\"rc\":%d,\"state\":\"%s\"}",
			 rc == 0 ? "true" : "false", rc,
			 sph_state_name(ctx->sm.state));
		ctl_reply(fd, resp);
	} else if (strcmp(cmd, "sph_off") == 0) {
		rc = cmd_sph_off(ctx);
		snprintf(resp, sizeof(resp),
			 "{\"ok\":%s,\"rc\":%d,\"state\":\"%s\"}",
			 rc == 0 ? "true" : "false", rc,
			 sph_state_name(ctx->sm.state));
		ctl_reply(fd, resp);
	} else if (strcmp(cmd, "loopback") == 0) {
		bool on = true;

		(void)json_get_bool(line, "on", &on);
		if (!on) {
			rc = cmd_sph_off(ctx);
		} else {
			ctx->app = SPH_APP_LOOPBACK;
			ctx->path = 2u;
			ctx->lb_flag = SPH_LOOPBACK_FLAG_ACOUSTIC;
			ctx->lb_delay = 2u;
			if (json_get_int(line, "rate", &iv))
				ctx->rate = (uint32_t)iv;
			if (json_get_int(line, "delay", &iv))
				ctx->lb_delay = (uint8_t)iv;
			if (json_get_int(line, "handset_vol", &iv))
				ctx->handset_vol = (int)iv;
			if (json_get_str(line, "route", str, sizeof(str)))
				(void)parse_route_str(str, &ctx->route);
			rc = cmd_sph_on(ctx, false);
		}
		snprintf(resp, sizeof(resp),
			 "{\"ok\":%s,\"rc\":%d,\"state\":\"%s\",\"loopback\":%s}",
			 rc == 0 ? "true" : "false", rc,
			 sph_state_name(ctx->sm.state),
			 ctx->sm.loopback ? "true" : "false");
		ctl_reply(fd, resp);
	} else if (strcmp(cmd, "p2w") == 0) {
		bool on = true;
		bool wb = ctx->rate >= 16000u;

		(void)json_get_bool(line, "on", &on);
		(void)json_get_bool(line, "wb", &wb);
		if (json_get_int(line, "tone_hz", &iv) && iv >= 0)
			ctx->tone_hz = (uint32_t)iv;
		if (json_get_int(line, "tone_amp", &iv) && iv >= 0)
			ctx->tone_amp = (uint32_t)iv;
		rc = cmd_p2w_set(ctx, on, wb);
		snprintf(resp, sizeof(resp),
			 "{\"ok\":%s,\"rc\":%d,\"state\":\"%s\"}",
			 rc == 0 ? "true" : "false", rc,
			 sph_state_name(ctx->sm.state));
		ctl_reply(fd, resp);
	} else if (strcmp(cmd, "tone") == 0) {
		if (json_get_int(line, "hz", &iv) && iv >= 0)
			ctx->tone_hz = (uint32_t)iv;
		if (json_get_int(line, "amp", &iv) && iv >= 0)
			ctx->tone_amp = (uint32_t)iv;
		snprintf(resp, sizeof(resp),
			 "{\"ok\":true,\"tone_hz\":%u,\"tone_amp\":%u}",
			 ctx->tone_hz, ctx->tone_amp);
		ctl_reply(fd, resp);
	} else if (strcmp(cmd, "gain") == 0) {
		int32_t dl = ctx->dl_gain;
		int32_t enh1 = ctx->enh1_gain;
		int32_t ul = ctx->ul_gain;

		if (json_get_int(line, "dl", &iv))
			dl = (int32_t)iv;
		if (json_get_int(line, "enh1", &iv))
			enh1 = (int32_t)iv;
		if (json_get_int(line, "ul", &iv))
			ul = (int32_t)iv;
		rc = cmd_apply_gains(ctx, dl, enh1, ul);
		snprintf(resp, sizeof(resp),
			 "{\"ok\":%s,\"rc\":%d,\"dl_gain\":%ld,\"enh1_gain\":%ld,\"ul_gain\":%ld}",
			 rc == 0 ? "true" : "false", rc,
			 (long)ctx->dl_gain, (long)ctx->enh1_gain,
			 (long)ctx->ul_gain);
		ctl_reply(fd, resp);
	} else if (strcmp(cmd, "route") == 0) {
		enum route_mode next_route = ctx->route;

		if (!json_get_str(line, "route", str, sizeof(str)) ||
		    parse_route_str(str, &next_route) < 0) {
			ctl_reply(fd, "{\"ok\":false,\"error\":\"bad route\"}");
			return;
		}
		if (json_get_int(line, "handset_vol", &iv))
			ctx->handset_vol = (int)iv;
		if (ctx->hostless_active)
			rc = alsa_apply_route_live(ctx, next_route);
		else {
			ctx->route = next_route;
			rc = 0;
		}
		snprintf(resp, sizeof(resp),
			 "{\"ok\":%s,\"rc\":%d,\"route\":\"%s\",\"earpiece_enabled\":%s}",
			 rc == 0 ? "true" : "false", rc,
			 route_name(ctx->route),
			 ctx->earpiece_enabled ? "true" : "false");
		ctl_reply(fd, resp);
	} else if (strcmp(cmd, "mute") == 0) {
		bool ulm = ctx->ul_mute;
		bool dlm = ctx->dl_mute;

		if (json_get_bool(line, "ul", &bv))
			ulm = bv;
		if (json_get_bool(line, "dl", &bv))
			dlm = bv;
		rc = cmd_apply_mutes(ctx, ulm, dlm);
		snprintf(resp, sizeof(resp),
			 "{\"ok\":%s,\"rc\":%d,\"ul_mute\":%s,\"dl_mute\":%s}",
			 rc == 0 ? "true" : "false", rc,
			 ctx->ul_mute ? "true" : "false",
			 ctx->dl_mute ? "true" : "false");
		ctl_reply(fd, resp);
	} else {
		ctl_reply(fd, "{\"ok\":false,\"error\":\"unknown cmd\"}");
	}
}

static int open_ctl_socket(const char *path)
{
	struct sockaddr_un sun;
	char dir[PATH_MAX];
	char *slash;
	int fd;

	snprintf(dir, sizeof(dir), "%s", path);
	slash = strrchr(dir, '/');
	if (slash && slash != dir) {
		*slash = '\0';
		(void)mkdir(dir, 0700);
	}

	fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return -errno;

	unlink(path);
	memset(&sun, 0, sizeof(sun));
	sun.sun_family = AF_UNIX;
	if (strlen(path) >= sizeof(sun.sun_path)) {
		close(fd);
		return -ENAMETOOLONG;
	}
	snprintf(sun.sun_path, sizeof(sun.sun_path), "%s", path);

	if (bind(fd, (struct sockaddr *)&sun, sizeof(sun)) < 0) {
		int err = -errno;

		close(fd);
		return err;
	}
	(void)chmod(path, 0600);
	if (listen(fd, 4) < 0) {
		int err = -errno;

		close(fd);
		unlink(path);
		return err;
	}
	return fd;
}

/* ---- System D-Bus ModemManager1 Voice call lifecycle watcher ---- */

static enum route_mode detect_initial_mm_route(struct speech_ctx *ctx)
{
	int ctl_fd;
	bool spk_on = false;

	if (ctx->no_alsa)
		return ctx->route;
	ctl_fd = alsa_ctl_open(ctx->card);
	if (ctl_fd < 0)
		return ctx->route;
	if (alsa_ctl_read_bool(ctl_fd, "I2S3_CH1 PCM_2_CAP_CH1", &spk_on) == 0 &&
	    spk_on) {
		close(ctl_fd);
		return ROUTE_SPK;
	}
	close(ctl_fd);
	return ROUTE_RCV;
}

static void mm_sync_speech_state(struct speech_ctx *ctx)
{
	int active = sph_call_tracker_active_count(&ctx->calls);

	if (active > 0) {
		if (ctx->aud_fd >= 0 && ctx->sm.state == SPH_ST_READY) {
			ctx->route = detect_initial_mm_route(ctx);
			fprintf(stderr,
				"[speech] mm_call active=%d -> sph_on route=%s\n",
				active, route_name(ctx->route));
			if (cmd_sph_on(ctx, false) == 0)
				ctx->mm_auto_speech = true;
		}
	} else if (ctx->mm_auto_speech) {
		fprintf(stderr, "[speech] mm_call active=0 -> sph_off\n");
		(void)cmd_sph_off(ctx);
		ctx->mm_auto_speech = false;
	}
}

static void mm_query_call_state(struct speech_ctx *ctx, const char *path)
{
	sd_bus_message *reply = NULL;
	sd_bus_error err = SD_BUS_ERROR_NULL;
	int32_t st = SPH_MM_CALL_STATE_UNKNOWN;
	int rc;

	if (!ctx->bus || !path)
		return;
	rc = sd_bus_call_method(ctx->bus, MM_BUS_NAME, path,
				"org.freedesktop.DBus.Properties", "Get",
				&err, &reply, "ss", MM_CALL_IFACE, "State");
	if (rc >= 0 &&
	    sd_bus_message_enter_container(reply, 'v', "i") >= 0 &&
	    sd_bus_message_read_basic(reply, 'i', &st) >= 0) {
		(void)sph_call_tracker_update(&ctx->calls, path, st);
		fprintf(stderr, "[speech] mm_call query state=%d active=%d\n",
			st, sph_call_tracker_active_count(&ctx->calls));
		mm_sync_speech_state(ctx);
	}
	sd_bus_error_free(&err);
	sd_bus_message_unref(reply);
}

static void mm_resync_existing_calls(struct speech_ctx *ctx)
{
	sd_bus_message *reply = NULL;
	sd_bus_error err = SD_BUS_ERROR_NULL;
	int rc;

	if (!ctx->bus)
		return;
	sph_call_tracker_clear(&ctx->calls);
	rc = sd_bus_call_method(ctx->bus, MM_BUS_NAME, MM_ROOT_PATH,
				"org.freedesktop.DBus.ObjectManager",
				"GetManagedObjects", &err, &reply, NULL);
	if (rc < 0) {
		sd_bus_error_free(&err);
		return;
	}
	if (sd_bus_message_enter_container(reply, 'a', "{oa{sa{sv}}}") >= 0) {
		while (sd_bus_message_enter_container(reply, 'e', "oa{sa{sv}}") > 0) {
			const char *obj_path = NULL;

			if (sd_bus_message_read(reply, "o", &obj_path) >= 0 &&
			    sd_bus_message_enter_container(reply, 'a', "{sa{sv}}") >= 0) {
				while (sd_bus_message_enter_container(reply, 'e', "sa{sv}") > 0) {
					const char *iface = NULL;

					if (sd_bus_message_read(reply, "s", &iface) >= 0 &&
					    iface && strcmp(iface, MM_CALL_IFACE) == 0 &&
					    sd_bus_message_enter_container(reply, 'a', "{sv}") >= 0) {
						while (sd_bus_message_enter_container(reply, 'e', "sv") > 0) {
							const char *prop = NULL;

							if (sd_bus_message_read(reply, "s", &prop) >= 0 &&
							    prop && strcmp(prop, "State") == 0 &&
							    sd_bus_message_enter_container(reply, 'v', "i") >= 0) {
								int32_t st = 0;

								if (sd_bus_message_read(reply, "i", &st) >= 0 && obj_path)
									(void)sph_call_tracker_update(&ctx->calls, obj_path, st);
								sd_bus_message_exit_container(reply);
							} else {
								(void)sd_bus_message_skip(reply, "v");
							}
							sd_bus_message_exit_container(reply);
						}
						sd_bus_message_exit_container(reply);
					} else {
						(void)sd_bus_message_skip(reply, "a{sv}");
					}
					sd_bus_message_exit_container(reply);
				}
				sd_bus_message_exit_container(reply);
			}
			sd_bus_message_exit_container(reply);
		}
		sd_bus_message_exit_container(reply);
	}
	sd_bus_error_free(&err);
	sd_bus_message_unref(reply);
	ctx->mm_sync_needed = false;
	fprintf(stderr, "[speech] mm_call sync active=%d\n",
		sph_call_tracker_active_count(&ctx->calls));
	mm_sync_speech_state(ctx);
}

static int on_mm_name_owner_changed(sd_bus_message *m, void *userdata,
				    sd_bus_error *ret_error)
{
	struct speech_ctx *ctx = userdata;
	const char *name = NULL, *old_owner = NULL, *new_owner = NULL;

	(void)ret_error;
	if (sd_bus_message_read(m, "sss", &name, &old_owner, &new_owner) < 0)
		return 0;
	if (!name || strcmp(name, MM_BUS_NAME) != 0)
		return 0;
	if (!new_owner || !new_owner[0]) {
		sph_call_tracker_clear(&ctx->calls);
		fprintf(stderr, "[speech] mm_owner lost\n");
		mm_sync_speech_state(ctx);
	} else {
		fprintf(stderr, "[speech] mm_owner ready\n");
		ctx->mm_sync_needed = true;
	}
	return 0;
}

static int on_mm_call_added(sd_bus_message *m, void *userdata,
			    sd_bus_error *ret_error)
{
	struct speech_ctx *ctx = userdata;
	const char *path = NULL;

	(void)ret_error;
	if (sd_bus_message_read(m, "o", &path) < 0 || !path)
		return 0;
	mm_query_call_state(ctx, path);
	return 0;
}

static int on_mm_call_deleted(sd_bus_message *m, void *userdata,
			      sd_bus_error *ret_error)
{
	struct speech_ctx *ctx = userdata;
	const char *path = NULL;

	(void)ret_error;
	if (sd_bus_message_read(m, "o", &path) < 0 || !path)
		return 0;
	(void)sph_call_tracker_remove(&ctx->calls, path);
	fprintf(stderr, "[speech] mm_call deleted active=%d\n",
		sph_call_tracker_active_count(&ctx->calls));
	mm_sync_speech_state(ctx);
	return 0;
}

static int on_mm_call_state_changed(sd_bus_message *m, void *userdata,
				    sd_bus_error *ret_error)
{
	struct speech_ctx *ctx = userdata;
	const char *path = sd_bus_message_get_path(m);
	int32_t old_st = 0, new_st = 0;
	uint32_t reason = 0;

	(void)ret_error;
	if (!path || sd_bus_message_read(m, "iiu", &old_st, &new_st, &reason) < 0)
		return 0;
	(void)sph_call_tracker_update(&ctx->calls, path, new_st);
	fprintf(stderr,
		"[speech] mm_call state %d->%d reason=%u active=%d\n",
		old_st, new_st, reason,
		sph_call_tracker_active_count(&ctx->calls));
	mm_sync_speech_state(ctx);
	return 0;
}

static int open_mm_bus(struct speech_ctx *ctx)
{
	int rc;

	if (ctx->no_mm || ctx->bus)
		return 0;
	rc = sd_bus_open_system(&ctx->bus);
	if (rc < 0) {
		ctx->bus = NULL;
		ctx->mm_connected = false;
		return rc;
	}
	rc = sd_bus_add_match(ctx->bus, NULL,
			      "type='signal',sender='org.freedesktop.DBus',"
			      "interface='org.freedesktop.DBus',"
			      "member='NameOwnerChanged',"
			      "arg0='" MM_BUS_NAME "'",
			      on_mm_name_owner_changed, ctx);
	if (rc >= 0)
		rc = sd_bus_add_match(ctx->bus, NULL,
				      "type='signal',sender='" MM_BUS_NAME "',"
				      "interface='" MM_VOICE_IFACE "',"
				      "member='CallAdded'",
				      on_mm_call_added, ctx);
	if (rc >= 0)
		rc = sd_bus_add_match(ctx->bus, NULL,
				      "type='signal',sender='" MM_BUS_NAME "',"
				      "interface='" MM_VOICE_IFACE "',"
				      "member='CallDeleted'",
				      on_mm_call_deleted, ctx);
	if (rc >= 0)
		rc = sd_bus_add_match(ctx->bus, NULL,
				      "type='signal',sender='" MM_BUS_NAME "',"
				      "interface='" MM_CALL_IFACE "',"
				      "member='StateChanged'",
				      on_mm_call_state_changed, ctx);
	if (rc < 0) {
		sd_bus_unref(ctx->bus);
		ctx->bus = NULL;
		ctx->mm_connected = false;
		return rc;
	}
	ctx->mm_connected = true;
	ctx->mm_sync_needed = true;
	fprintf(stderr, "[speech] connected to system D-Bus for ModemManager Voice\n");
	return 0;
}

static void close_mm_bus(struct speech_ctx *ctx)
{
	if (ctx->bus) {
		sd_bus_unref(ctx->bus);
		ctx->bus = NULL;
	}
	ctx->mm_connected = false;
	ctx->mm_sync_needed = false;
}

static void usage(const char *argv0)
{
	fprintf(stderr,
		"Usage: %s [options]\n"
		"  --aud-dev PATH      CCCI audio device (default %s)\n"
		"  --raw-dev PATH      CCCI raw audio shm device (default %s)\n"
		"  --ctl-sock PATH     Unix control socket (default %s)\n"
		"  --card N            ALSA card number (default %d)\n"
		"  --hostless-dev N    Hostless_Speech PCM device (default %d)\n"
		"  --rate HZ           8000/16000/32000/48000 (default %u)\n"
		"  --route rcv|spk|none  Audio DL route (default rcv)\n"
		"  --handset-vol N     MT6369 Handset Volume (default %d)\n"
		"  --auto-sph-on       Send SPH_ON automatically after MD_ALIVE\n"
		"  --no-mm             Disable ModemManager1 Voice call watcher\n"
		"  --no-alsa           Protocol-only mode (do not open ALSA)\n"
		"  --verbose           Log every RX/TX message including 20ms data\n",
		argv0, DEFAULT_AUD_DEV, DEFAULT_RAW_DEV, DEFAULT_CTL_SOCK,
		DEFAULT_CARD, DEFAULT_HOSTLESS_DEV, DEFAULT_RATE,
		DEFAULT_HANDSET_VOL);
}

int main(int argc, char **argv)
{
	static const struct option opts[] = {
		{ "aud-dev", required_argument, NULL, 'a' },
		{ "raw-dev", required_argument, NULL, 'r' },
		{ "ctl-sock", required_argument, NULL, 's' },
		{ "card", required_argument, NULL, 'c' },
		{ "hostless-dev", required_argument, NULL, 'd' },
		{ "rate", required_argument, NULL, 'f' },
		{ "route", required_argument, NULL, 'o' },
		{ "handset-vol", required_argument, NULL, 'v' },
		{ "auto-sph-on", no_argument, NULL, 'A' },
		{ "no-mm", no_argument, NULL, 'M' },
		{ "no-alsa", no_argument, NULL, 'N' },
		{ "verbose", no_argument, NULL, 'V' },
		{ "help", no_argument, NULL, 'h' },
		{ NULL, 0, NULL, 0 },
	};
	struct speech_ctx ctx;
	struct sigaction sa;
	char ctl_buf[CTL_MAX_LINE];
	size_t ctl_len = 0;
	int opt;
	uint64_t next_open_ms = 0;

	memset(&ctx, 0, sizeof(ctx));
	ctx.aud_dev = DEFAULT_AUD_DEV;
	ctx.raw_dev = DEFAULT_RAW_DEV;
	ctx.ctl_sock_path = DEFAULT_CTL_SOCK;
	ctx.card = DEFAULT_CARD;
	ctx.hostless_dev = DEFAULT_HOSTLESS_DEV;
	ctx.rate = DEFAULT_RATE;
	ctx.route = ROUTE_RCV;
	ctx.handset_vol = DEFAULT_HANDSET_VOL;
	ctx.ul_gain = DEFAULT_UL_GAIN;
	ctx.path = 2u;
	ctx.aud_fd = -1;
	ctx.raw_fd = -1;
	ctx.listen_fd = -1;
	ctx.ctl_fd = -1;
	ctx.pcm_pb_fd = -1;
	ctx.pcm_cp_fd = -1;

	while ((opt = getopt_long(argc, argv, "h", opts, NULL)) != -1) {
		switch (opt) {
		case 'a':
			ctx.aud_dev = optarg;
			break;
		case 'r':
			ctx.raw_dev = optarg;
			break;
		case 's':
			ctx.ctl_sock_path = optarg;
			break;
		case 'c':
			ctx.card = atoi(optarg);
			break;
		case 'd':
			ctx.hostless_dev = atoi(optarg);
			break;
		case 'f':
			ctx.rate = (uint32_t)strtoul(optarg, NULL, 10);
			if (sph_rate_to_enum(ctx.rate) < 0) {
				fprintf(stderr, "[speech] unsupported rate %u\n",
					ctx.rate);
				return 2;
			}
			break;
		case 'o':
			if (parse_route_str(optarg, &ctx.route) < 0) {
				fprintf(stderr, "[speech] bad route '%s'\n",
					optarg);
				return 2;
			}
			break;
		case 'v':
			ctx.handset_vol = atoi(optarg);
			break;
		case 'A':
			ctx.auto_sph_on = true;
			break;
		case 'M':
			ctx.no_mm = true;
			break;
		case 'N':
			ctx.no_alsa = true;
			break;
		case 'V':
			ctx.verbose = true;
			break;
		case 'h':
			usage(argv[0]);
			return 0;
		default:
			usage(argv[0]);
			return 2;
		}
	}

	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = on_signal;
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);

	ctx.listen_fd = open_ctl_socket(ctx.ctl_sock_path);
	if (ctx.listen_fd < 0) {
		fprintf(stderr, "[speech] ctl sock %s failed: %s\n",
			ctx.ctl_sock_path, strerror(-ctx.listen_fd));
		return 1;
	}

	fprintf(stderr, "[speech] started ctl=%s aud=%s raw=%s route=%s rate=%u\n",
		ctx.ctl_sock_path, ctx.aud_dev, ctx.raw_dev,
		route_name(ctx.route), ctx.rate);

	while (!g_stop) {
		struct pollfd pfds[4];
		int nfds = 0;
		int idx_aud = -1, idx_listen = -1, idx_ctl = -1, idx_bus = -1;
		uint64_t now = now_ms();
		int prc, timeout_ms = 250;

		if (!ctx.no_mm && !ctx.bus && now >= ctx.next_bus_retry_ms) {
			int brc = open_mm_bus(&ctx);

			if (brc < 0) {
				fprintf(stderr,
					"[speech] mm sd-bus open failed: %s (retry in 3s)\n",
					strerror(-brc));
				ctx.next_bus_retry_ms = now + 3000u;
			}
		}
		if (ctx.bus && ctx.mm_sync_needed)
			mm_resync_existing_calls(&ctx);
		if (ctx.bus) {
			while (sd_bus_process(ctx.bus, NULL) > 0)
				;
		}

		if (ctx.aud_fd < 0 && now >= next_open_ms) {
			int rc = open_md_fds(&ctx);

			if (rc < 0) {
				fprintf(stderr,
					"[speech] open md devs failed: %s (retry in 1s)\n",
					strerror(-rc));
				next_open_ms = now + 1000u;
			} else {
				fprintf(stderr, "[speech] opened %s & %s\n",
					ctx.aud_dev, ctx.raw_dev);
			}
		}

		if (ctx.auto_sph_on && !ctx.auto_started && ctx.aud_fd >= 0 &&
		    (ctx.sm.state == SPH_ST_READY ||
		     (ctx.sm.state == SPH_ST_WAIT_ALIVE &&
		      now - ctx.open_ms >= 500u))) {
			ctx.auto_started = true;
			(void)cmd_sph_on(&ctx, false);
		}
		if (!ctx.no_mm && ctx.aud_fd >= 0 && ctx.sm.state == SPH_ST_READY &&
		    sph_call_tracker_active_count(&ctx.calls) > 0) {
			mm_sync_speech_state(&ctx);
		}

		if (ctx.aud_fd >= 0) {
			idx_aud = nfds;
			pfds[nfds].fd = ctx.aud_fd;
			pfds[nfds].events = POLLIN;
			nfds++;
		}
		idx_listen = nfds;
		pfds[nfds].fd = ctx.listen_fd;
		pfds[nfds].events = POLLIN;
		nfds++;
		if (ctx.ctl_fd >= 0) {
			idx_ctl = nfds;
			pfds[nfds].fd = ctx.ctl_fd;
			pfds[nfds].events = POLLIN;
			nfds++;
		}
		if (ctx.bus) {
			int bfd = sd_bus_get_fd(ctx.bus);
			int bev = sd_bus_get_events(ctx.bus);
			uint64_t busec = 0;

			if (bfd >= 0) {
				idx_bus = nfds;
				pfds[nfds].fd = bfd;
				pfds[nfds].events = (short)bev;
				nfds++;
			}
			if (sd_bus_get_timeout(ctx.bus, &busec) > 0 && busec != UINT64_MAX) {
				if (timeout_ms > 50)
					timeout_ms = 50;
			}
		}

		prc = poll(pfds, nfds, timeout_ms);
		if (prc < 0) {
			if (errno == EINTR)
				continue;
			fprintf(stderr, "[speech] poll error: %s\n",
				strerror(errno));
			break;
		}
		if (prc == 0)
			continue;

		if (idx_bus >= 0 && pfds[idx_bus].revents) {
			if (pfds[idx_bus].revents & (POLLHUP | POLLERR | POLLNVAL)) {
				fprintf(stderr, "[speech] mm sd-bus disconnected, retrying\n");
				close_mm_bus(&ctx);
				ctx.next_bus_retry_ms = now_ms() + 3000u;
			} else {
				while (sd_bus_process(ctx.bus, NULL) > 0)
					;
			}
		}

		if (idx_aud >= 0 && pfds[idx_aud].revents) {
			if (pfds[idx_aud].revents & (POLLHUP | POLLERR | POLLNVAL)) {
				fprintf(stderr,
					"[speech] aud_fd hangup/err=0x%x, reopening\n",
					pfds[idx_aud].revents);
				close_md_fds(&ctx);
				sph_sm_on_disconnect(&ctx.sm);
				next_open_ms = now_ms() + 1000u;
			} else if (pfds[idx_aud].revents & POLLIN) {
				uint8_t buf[SPH_MSG_MAX_PAYLOAD];
				ssize_t n = read(ctx.aud_fd, buf, sizeof(buf));

				if (n > 0) {
					(void)handle_rx_packet(&ctx, buf,
							       (size_t)n);
				} else if (n == 0 ||
					   (errno != EAGAIN && errno != EINTR)) {
					fprintf(stderr,
						"[speech] aud_fd read=%zd err=%s, reopening\n",
						n, strerror(errno));
					close_md_fds(&ctx);
					sph_sm_on_disconnect(&ctx.sm);
					next_open_ms = now_ms() + 1000u;
				}
			}
		}

		if (idx_listen >= 0 && (pfds[idx_listen].revents & POLLIN)) {
			int nfd = accept4(ctx.listen_fd, NULL, NULL,
					  SOCK_NONBLOCK | SOCK_CLOEXEC);
			if (nfd >= 0) {
				if (ctx.ctl_fd >= 0)
					close(ctx.ctl_fd);
				ctx.ctl_fd = nfd;
				ctl_len = 0;
			}
		} else if (idx_ctl >= 0 && pfds[idx_ctl].revents) {
			if (pfds[idx_ctl].revents & (POLLHUP | POLLERR | POLLNVAL)) {
				close(ctx.ctl_fd);
				ctx.ctl_fd = -1;
				ctl_len = 0;
			} else if (pfds[idx_ctl].revents & POLLIN) {
				ssize_t n = read(ctx.ctl_fd, ctl_buf + ctl_len,
						 sizeof(ctl_buf) - 1u - ctl_len);
				if (n <= 0) {
					if (n < 0 && (errno == EAGAIN ||
						      errno == EINTR))
						continue;
					close(ctx.ctl_fd);
					ctx.ctl_fd = -1;
					ctl_len = 0;
				} else {
					char *nl;

					ctl_len += (size_t)n;
					ctl_buf[ctl_len] = '\0';
					while ((nl = strchr(ctl_buf, '\n')) != NULL) {
						size_t consume = (size_t)(nl - ctl_buf) + 1u;

						*nl = '\0';
						if (nl > ctl_buf)
							handle_ctl_line(&ctx,
									ctx.ctl_fd,
									ctl_buf);
						ctl_len -= consume;
						memmove(ctl_buf, nl + 1, ctl_len);
						ctl_buf[ctl_len] = '\0';
					}
					if (ctl_len >= sizeof(ctl_buf) - 1u) {
						ctl_reply(ctx.ctl_fd,
							  "{\"ok\":false,\"error\":\"line too long\"}");
						ctl_len = 0;
					}
				}
			}
		}
	}

	fprintf(stderr, "[speech] shutting down\n");
	(void)cmd_sph_off(&ctx);
	close_mm_bus(&ctx);
	close_md_fds(&ctx);
	if (ctx.ctl_fd >= 0)
		close(ctx.ctl_fd);
	if (ctx.listen_fd >= 0)
		close(ctx.listen_fd);
	unlink(ctx.ctl_sock_path);
	return 0;
}
