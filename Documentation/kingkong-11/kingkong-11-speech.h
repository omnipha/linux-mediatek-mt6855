/* SPDX-License-Identifier: GPL-2.0 */
/*
 * kingkong-11-speech.h -- Gen97 MOLY sph_msg_t protocol & shm helpers
 *
 * Verified live against Cubot KingKong 11 (KINGKONG_11, MT6855,
 * MOLY.NR15.R3.MP.V207) on 7.3.8-00056-g845a69a53e29 and stock
 * audio.primary.mediatek.so (SpeechDriverNormal / SpeechExtMemCCCI).
 */

#ifndef KINGKONG_11_SPEECH_H
#define KINGKONG_11_SPEECH_H

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define SPH_CCCI_CH_RX		4u
#define SPH_CCCI_CH_TX		5u

#define SPH_SYNC_TX		0xa2a2u
#define SPH_SYNC_RX		0x1234u

#define SPH_MSG_MBX_LEN		16u
#define SPH_MSG_TX_PAY_HDR	22u	/* 16B CCCI hdr + 6B sph hdr */
#define SPH_MSG_RX_PAY_HDR	26u	/* 16B CCCI hdr + 10B sph hdr */
#define SPH_MSG_MAX_PAYLOAD	4096u

/* /dev/ccci_raw_audio Gen97 layout (0xd000 bytes) */
#define SPH_RAW_SHM_SIZE	0xd000u
#define SPH_SHM_GUARD_BYTE	0x0au
#define SPH_SHM_GUARD_LEN	32u
#define SPH_SHM_FOOT_OFF	(SPH_RAW_SHM_SIZE - SPH_SHM_GUARD_LEN)
#define SPH_SHM_AP_FLAG_OFF	0x0020u
#define SPH_SHM_MD_FLAG_OFF	0x0024u
#define SPH_SHM_PARAM_DESC_OFF	0x0028u
#define SPH_SHM_AP_DESC_OFF	0x0038u
#define SPH_SHM_MD_DESC_OFF	0x0048u
#define SPH_SHM_MD_VER_OFF	0x0078u
#define SPH_SHM_CHK_OFF		0x007cu
#define SPH_SHM_CHK_VALUE	0x007cu

#define SPH_SHM_PARAM_OFF	0x0080u
#define SPH_SHM_PARAM_SZ	0x3000u
#define SPH_SHM_AP_OFF		0x3080u
#define SPH_SHM_AP_SZ		0x2000u
#define SPH_SHM_MD_OFF		0x5080u
#define SPH_SHM_MD_SZ		0x7f60u

#define SPH_RING_PKT_HDR_LEN	6u
#define SPH_INFO_SIZE		0x80u

/* Data types observed in SpeechDriverNormal / live Gen97 traffic */
#define SPH_DTYPE_PCM		0x01u
#define SPH_DTYPE_PCM_UL	0x02u
#define SPH_DTYPE_SPH_INFO	0x19u
#define SPH_DTYPE_MD_ALIVE	0x1au

/* AP -> MD speech message IDs (0x2fxx) */
#define MSG_A2M_SET_DL_GAIN		0x2f00u
#define MSG_A2M_SET_UL_GAIN		0x2f01u
#define MSG_A2M_SET_UL_MUTE		0x2f02u
#define MSG_A2M_SET_DL_MUTE		0x2f03u
#define MSG_A2M_SET_ENH1_DL_GAIN	0x2f05u
#define MSG_A2M_SET_LOOPBACK_PT		0x2f13u
#define MSG_A2M_SPH_ON			0x2f20u
#define MSG_A2M_SPH_OFF			0x2f21u
#define MSG_A2M_SET_ENH			0x2f23u
#define MSG_A2M_SET_SPEECH_MODE		0x2f2bu
#define MSG_A2M_PCM2WAY_ON		0x2f30u
#define MSG_A2M_PCM2WAY_OFF		0x2f31u
#define MSG_A2M_RECORD_ON		0x2f3cu
#define MSG_A2M_RECORD_OFF		0x2f3du
#define MSG_A2M_BGSOUND_ON		0x2f43u
#define MSG_A2M_BGSOUND_OFF		0x2f44u
#define MSG_A2M_BGSOUND_CFG		0x2f45u
#define MSG_A2M_P2W_DL_DATA_NOTIFY	0x2f50u
#define MSG_A2M_P2W_UL_DATA_ACK		0x2f60u
#define MSG_A2M_EPOF_ACK		0x2f78u
#define MSG_A2M_NET_CODEC_ACK		0x2f90u
#define MSG_A2M_MD_ALIVE_ACK_BACK	0x2fa0u

/* MD -> AP speech message IDs (0xafxx) */
#define MSG_M2A_SET_UL_MUTE_ACK		0xaf02u
#define MSG_M2A_SET_DL_MUTE_ACK		0xaf03u
#define MSG_M2A_SPH_ON_ACK		0xaf20u
#define MSG_M2A_SPH_OFF_ACK		0xaf21u
#define MSG_M2A_SET_ENH_ACK		0xaf23u
#define MSG_M2A_SET_SPEECH_MODE_ACK	0xaf2bu
#define MSG_M2A_PCM2WAY_ON_ACK		0xaf30u
#define MSG_M2A_PCM2WAY_OFF_ACK		0xaf31u
#define MSG_M2A_P2W_DL_DATA_REQ		0xaf50u
#define MSG_M2A_P2W_UL_DATA_NOTIFY	0xaf60u
#define MSG_M2A_NOOP_INIT		0xaf70u
#define MSG_M2A_RAT_INFO		0xaf75u
#define MSG_M2A_EPOF			0xaf78u
#define MSG_M2A_NET_CODEC_INFO		0xaf90u
#define MSG_M2A_MD_ALIVE		0xafa0u

#define SPH_P2W_FLAG_NB			0x06u
#define SPH_P2W_FLAG_WB			0x16u

#define SPH_APP_NORMAL			0u
#define SPH_APP_LOOPBACK		2u
#define SPH_LOOPBACK_FLAG_ACOUSTIC	3u

static inline uint16_t sph_get_le16(const uint8_t *p)
{
	return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static inline uint32_t sph_get_le32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline void sph_put_le16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)(v & 0xffu);
	p[1] = (uint8_t)((v >> 8) & 0xffu);
}

static inline void sph_put_le32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v & 0xffu);
	p[1] = (uint8_t)((v >> 8) & 0xffu);
	p[2] = (uint8_t)((v >> 16) & 0xffu);
	p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static inline bool sph_is_ack_pair(uint16_t ap_id, uint16_t md_id)
{
	return (ap_id & 0xff00u) == 0x2f00u &&
	       (md_id & 0xff00u) == 0xaf00u &&
	       (uint16_t)(ap_id | 0x8000u) == md_id;
}

static inline int sph_rate_to_enum(uint32_t rate_hz)
{
	switch (rate_hz) {
	case 8000u:
		return 0;
	case 16000u:
		return 1;
	case 32000u:
		return 2;
	case 48000u:
		return 3;
	default:
		return -1;
	}
}

/*
 * MD1 Gen97 asserts in sp_gain.c line 199 if DL or Enh1 DL gain > 0.
 * Clamp any positive input to 0 so a positive value can never reach MD1.
 */
static inline int16_t sph_clamp_dl_gain(int32_t gain)
{
	if (gain > 0)
		return 0;
	if (gain < -32768)
		return -32768;
	return (int16_t)gain;
}

static inline uint16_t sph_clamp_ul_gain_shifted(int32_t gain)
{
	if (gain < 0)
		gain = 0;
	if (gain > 63)
		gain = 63;
	return (uint16_t)((uint32_t)gain << 2);
}

struct sph_msg {
	bool is_payload;
	uint32_t w0;
	uint32_t w1;
	uint32_t w2;
	uint32_t w3;
	uint16_t msg_id;
	uint16_t param16;
	uint32_t param32;
	uint16_t sync;
	uint16_t data_type;
	uint16_t payload_len;
	uint16_t total_idx;
	uint16_t cur_idx;
	const uint8_t *payload;
};

static inline size_t sph_pack_mailbox(uint8_t out[SPH_MSG_MBX_LEN],
				      uint16_t msg_id, uint16_t param16,
				      uint32_t param32)
{
	sph_put_le32(out + 0, 0xffffffffu);
	sph_put_le32(out + 4, ((uint32_t)msg_id << 16) | (uint32_t)param16);
	sph_put_le32(out + 8, SPH_CCCI_CH_TX);
	sph_put_le32(out + 12, param32);
	return SPH_MSG_MBX_LEN;
}

static inline size_t sph_pack_payload(uint8_t *out, size_t out_cap,
				      uint16_t msg_id, uint16_t data_type,
				      const uint8_t *payload, uint16_t plen)
{
	uint32_t wlen = (uint32_t)plen + 6u;

	if (out_cap < SPH_MSG_TX_PAY_HDR + (size_t)plen)
		return 0;

	sph_put_le32(out + 0, 0u);
	sph_put_le32(out + 4, wlen);
	sph_put_le32(out + 8, SPH_CCCI_CH_TX);
	sph_put_le32(out + 12, ((uint32_t)msg_id << 16) | (wlen & 0xffffu));
	sph_put_le16(out + 16, SPH_SYNC_TX);
	sph_put_le16(out + 18, data_type);
	sph_put_le16(out + 20, plen);
	if (plen > 0 && payload)
		memcpy(out + 22, payload, plen);
	return SPH_MSG_TX_PAY_HDR + (size_t)plen;
}

static inline int sph_parse_rx(const uint8_t *buf, size_t len,
			       struct sph_msg *msg)
{
	if (!buf || !msg || len < SPH_MSG_MBX_LEN)
		return -1;

	memset(msg, 0, sizeof(*msg));
	msg->w0 = sph_get_le32(buf + 0);
	msg->w1 = sph_get_le32(buf + 4);
	msg->w2 = sph_get_le32(buf + 8);
	msg->w3 = sph_get_le32(buf + 12);

	if (msg->w0 == 0xffffffffu) {
		msg->is_payload = false;
		msg->msg_id = (uint16_t)((msg->w1 >> 16) & 0xffffu);
		msg->param16 = (uint16_t)(msg->w1 & 0xffffu);
		msg->param32 = msg->w3;
		return 0;
	}

	if (len < SPH_MSG_RX_PAY_HDR)
		return -2;

	msg->is_payload = true;
	msg->msg_id = (uint16_t)((msg->w3 >> 16) & 0xffffu);
	msg->param16 = (uint16_t)(msg->w3 & 0xffffu);
	msg->param32 = msg->w1;
	msg->sync = sph_get_le16(buf + 16);
	msg->data_type = sph_get_le16(buf + 18);
	msg->payload_len = sph_get_le16(buf + 20);
	msg->total_idx = sph_get_le16(buf + 22);
	msg->cur_idx = sph_get_le16(buf + 24);

	if (msg->sync != SPH_SYNC_RX)
		return -3;
	if (SPH_MSG_RX_PAY_HDR + (size_t)msg->payload_len > len)
		return -4;
	if (msg->w1 != (uint32_t)msg->payload_len + SPH_MSG_RX_PAY_HDR)
		return -5;

	msg->payload = buf + SPH_MSG_RX_PAY_HDR;
	return 0;
}

static inline int sph_build_info(uint8_t out[SPH_INFO_SIZE], uint8_t app,
				 uint32_t rate_hz, uint8_t path,
				 uint8_t lb_flag, uint8_t lb_delay)
{
	/* Defaults from stock SpeechGeneral_AudioParam.xml */
	static const uint16_t common_para[12] = {
		0x0006u, 0xdabdu, 0x7918u, 0x2a00u,
		0x8001u, 0x0000u, 0x0000u, 0x0000u,
		0x0000u, 0x0000u, 0x0000u, 0x0000u,
	};
	int rate_enum = sph_rate_to_enum(rate_hz);
	size_t i;

	if (rate_enum < 0)
		return -1;

	memset(out, 0, SPH_INFO_SIZE);
	out[0] = app;
	out[1] = 0u; /* bt */
	out[2] = (uint8_t)rate_enum;
	out[3] = 0u; /* opendsp */
	out[4] = 0u; /* param_emi_valid */
	out[5] = path;
	out[12] = lb_flag;
	out[13] = lb_delay;
	for (i = 0; i < 12; i++)
		sph_put_le16(out + 0x1cu + i * 2u, common_para[i]);
	sph_put_le16(out + 0x34u, 0x0003u); /* debug_info[0] */
	return 0;
}

struct sph_ring_desc {
	uint32_t off;
	uint32_t size;
	uint32_t read_idx;
	uint32_t write_idx;
};

static inline void sph_shm_read_desc(const uint8_t *shm, size_t desc_off,
				     struct sph_ring_desc *d)
{
	d->off = sph_get_le32(shm + desc_off + 0);
	d->size = sph_get_le32(shm + desc_off + 4);
	d->read_idx = sph_get_le32(shm + desc_off + 8);
	d->write_idx = sph_get_le32(shm + desc_off + 12);
}

static inline void sph_shm_write_desc(uint8_t *shm, size_t desc_off,
				      const struct sph_ring_desc *d)
{
	sph_put_le32(shm + desc_off + 0, d->off);
	sph_put_le32(shm + desc_off + 4, d->size);
	sph_put_le32(shm + desc_off + 8, d->read_idx);
	sph_put_le32(shm + desc_off + 12, d->write_idx);
}

static inline bool sph_shm_is_valid(const uint8_t *shm, size_t shm_len)
{
	struct sph_ring_desc sp, ap, md;
	size_t i;

	if (!shm || shm_len < SPH_RAW_SHM_SIZE)
		return false;

	for (i = 0; i < SPH_SHM_GUARD_LEN; i++) {
		if (shm[i] != SPH_SHM_GUARD_BYTE ||
		    shm[SPH_SHM_FOOT_OFF + i] != SPH_SHM_GUARD_BYTE)
			return false;
	}
	if (sph_get_le32(shm + SPH_SHM_CHK_OFF) != SPH_SHM_CHK_VALUE)
		return false;

	sph_shm_read_desc(shm, SPH_SHM_PARAM_DESC_OFF, &sp);
	sph_shm_read_desc(shm, SPH_SHM_AP_DESC_OFF, &ap);
	sph_shm_read_desc(shm, SPH_SHM_MD_DESC_OFF, &md);

	return sp.off == SPH_SHM_PARAM_OFF && sp.size == SPH_SHM_PARAM_SZ &&
	       ap.off == SPH_SHM_AP_OFF && ap.size == SPH_SHM_AP_SZ &&
	       md.off == SPH_SHM_MD_OFF && md.size == SPH_SHM_MD_SZ &&
	       ap.read_idx < ap.size && ap.write_idx < ap.size &&
	       md.read_idx < md.size && md.write_idx < md.size;
}

/*
 * Format /dev/ccci_raw_audio if invalid; always preserve md_flag and the
 * u16 MD version slot at 0x78 that MD1 may have already written at boot.
 * Returns true if the region was freshly formatted.
 */
static inline bool sph_shm_format_if_needed(uint8_t *shm, size_t shm_len)
{
	uint32_t ap_flag, md_flag;
	uint16_t md_ver;
	struct sph_ring_desc sp = { SPH_SHM_PARAM_OFF, SPH_SHM_PARAM_SZ, 0, 0 };
	struct sph_ring_desc ap = { SPH_SHM_AP_OFF, SPH_SHM_AP_SZ, 0, 0 };
	struct sph_ring_desc md = { SPH_SHM_MD_OFF, SPH_SHM_MD_SZ, 0, 0 };

	if (sph_shm_is_valid(shm, shm_len)) {
		ap_flag = sph_get_le32(shm + SPH_SHM_AP_FLAG_OFF);
		if (!(ap_flag & 1u))
			sph_put_le32(shm + SPH_SHM_AP_FLAG_OFF, ap_flag | 1u);
		return false;
	}

	md_flag = sph_get_le32(shm + SPH_SHM_MD_FLAG_OFF);
	md_ver = sph_get_le16(shm + SPH_SHM_MD_VER_OFF);

	memset(shm, 0, SPH_RAW_SHM_SIZE);
	memset(shm, SPH_SHM_GUARD_BYTE, SPH_SHM_GUARD_LEN);
	memset(shm + SPH_SHM_FOOT_OFF, SPH_SHM_GUARD_BYTE, SPH_SHM_GUARD_LEN);

	sph_put_le32(shm + SPH_SHM_AP_FLAG_OFF, 1u);
	sph_put_le32(shm + SPH_SHM_MD_FLAG_OFF, md_flag);
	sph_shm_write_desc(shm, SPH_SHM_PARAM_DESC_OFF, &sp);
	sph_shm_write_desc(shm, SPH_SHM_AP_DESC_OFF, &ap);
	sph_shm_write_desc(shm, SPH_SHM_MD_DESC_OFF, &md);
	sph_put_le16(shm + SPH_SHM_MD_VER_OFF, md_ver);
	sph_put_le32(shm + SPH_SHM_CHK_OFF, SPH_SHM_CHK_VALUE);
	return true;
}

static inline uint32_t sph_ring_free(uint32_t size, uint32_t r, uint32_t w)
{
	if (size == 0 || r >= size || w >= size)
		return 0;
	if (w >= r)
		return size - (w - r) - 1u;
	return (r - w) - 1u;
}

static inline int sph_shm_ap_write(uint8_t *shm, uint16_t data_type,
				   const uint8_t *payload, uint16_t plen,
				   uint32_t *widx_before, uint16_t *wlen_out)
{
	struct sph_ring_desc ap;
	uint8_t hdr[SPH_RING_PKT_HDR_LEN];
	uint32_t total = SPH_RING_PKT_HDR_LEN + (uint32_t)plen;
	uint32_t w, nw, first;

	if (!shm || (!payload && plen > 0))
		return -1;

	sph_shm_read_desc(shm, SPH_SHM_AP_DESC_OFF, &ap);
	if (ap.off != SPH_SHM_AP_OFF || ap.size != SPH_SHM_AP_SZ)
		return -2;
	if (total > 0xffffu || sph_ring_free(ap.size, ap.read_idx, ap.write_idx) < total)
		return -3;

	sph_put_le16(hdr + 0, SPH_SYNC_TX);
	sph_put_le16(hdr + 2, data_type);
	sph_put_le16(hdr + 4, plen);

	w = ap.write_idx;
	if (w + SPH_RING_PKT_HDR_LEN <= ap.size) {
		memcpy(shm + ap.off + w, hdr, SPH_RING_PKT_HDR_LEN);
		w = (w + SPH_RING_PKT_HDR_LEN) % ap.size;
	} else {
		first = ap.size - w;
		memcpy(shm + ap.off + w, hdr, first);
		memcpy(shm + ap.off, hdr + first, SPH_RING_PKT_HDR_LEN - first);
		w = SPH_RING_PKT_HDR_LEN - first;
	}

	if (plen > 0) {
		if (w + plen <= ap.size) {
			memcpy(shm + ap.off + w, payload, plen);
			nw = (w + plen) % ap.size;
		} else {
			first = ap.size - w;
			memcpy(shm + ap.off + w, payload, first);
			memcpy(shm + ap.off, payload + first, plen - first);
			nw = plen - first;
		}
	} else {
		nw = w;
	}

	if (widx_before)
		*widx_before = ap.write_idx;
	if (wlen_out)
		*wlen_out = (uint16_t)total;

	sph_put_le32(shm + SPH_SHM_AP_DESC_OFF + 12u, nw);
	return 0;
}

struct sph_pcm_stats {
	uint32_t packets;
	uint32_t samples;
	uint32_t nonzero;
	uint16_t peak;
	double rms;
};

static inline int sph_shm_md_drain(uint8_t *shm, struct sph_pcm_stats *st)
{
	struct sph_ring_desc md;
	uint8_t tmp[SPH_SHM_MD_SZ];
	uint32_t avail, off = 0, total_samples = 0, nz = 0, pkts = 0;
	uint16_t peak = 0;
	double sum_sq = 0.0;

	if (!shm)
		return -1;
	sph_shm_read_desc(shm, SPH_SHM_MD_DESC_OFF, &md);
	if (md.off != SPH_SHM_MD_OFF || md.size != SPH_SHM_MD_SZ ||
	    md.read_idx >= md.size || md.write_idx >= md.size)
		return -2;

	if (md.read_idx == md.write_idx) {
		if (st)
			memset(st, 0, sizeof(*st));
		return 0;
	}

	if (md.write_idx > md.read_idx) {
		avail = md.write_idx - md.read_idx;
		memcpy(tmp, shm + md.off + md.read_idx, avail);
	} else {
		uint32_t first = md.size - md.read_idx;

		avail = first + md.write_idx;
		memcpy(tmp, shm + md.off + md.read_idx, first);
		memcpy(tmp + first, shm + md.off, md.write_idx);
	}

	/* Consume ring before returning so MD1 does not stall */
	sph_put_le32(shm + SPH_SHM_MD_DESC_OFF + 8u, md.write_idx);

	while (off + SPH_RING_PKT_HDR_LEN <= avail) {
		uint16_t sync = sph_get_le16(tmp + off);
		uint16_t plen = sph_get_le16(tmp + off + 4);
		uint32_t hdr_skip = SPH_RING_PKT_HDR_LEN;
		uint32_t i;

		if (sync != SPH_SYNC_RX) {
			off += 2u;
			continue;
		}
		if (off + SPH_RING_PKT_HDR_LEN + 4u + plen <= avail &&
		    sph_get_le16(tmp + off + 6u) == 1u &&
		    sph_get_le16(tmp + off + 8u) == 1u) {
			/* Gen97 MD ring uses 10-byte header (total_idx=1, cur_idx=1) */
			hdr_skip = 10u;
		}
		if (off + hdr_skip + plen > avail)
			break;

		pkts++;
		for (i = 0; i + 1u < plen; i += 2u) {
			int16_t s = (int16_t)sph_get_le16(tmp + off + hdr_skip + i);
			uint16_t a = (uint16_t)(s < 0 ? -(int32_t)s : s);

			if (s != 0)
				nz++;
			if (a > peak)
				peak = a;
			sum_sq += (double)s * (double)s;
			total_samples++;
		}
		off += hdr_skip + plen;
	}

	if (st) {
		st->packets = pkts;
		st->samples = total_samples;
		st->nonzero = nz;
		st->peak = peak;
		st->rms = total_samples ? sqrt(sum_sq / (double)total_samples) : 0.0;
	}
	return (int)avail;
}

enum sph_state {
	SPH_ST_DISCONNECTED = 0,
	SPH_ST_WAIT_ALIVE,
	SPH_ST_READY,
	SPH_ST_ON,
	SPH_ST_P2W,
};

struct sph_sm {
	enum sph_state state;
	bool md_alive_seen;
	bool md_alive_acked;
	bool epof_seen;
	bool loopback;
	uint16_t pending_ack_ap_id;
	uint16_t last_rx_id;
	uint16_t last_tx_id;
	uint32_t rx_count;
	uint32_t tx_count;
	uint32_t ack_count;
	uint32_t rx_parse_errs;
	uint32_t dl_req_count;
	uint32_t ul_notify_count;
	uint32_t net_codec_count;
	uint32_t rat_info_count;
	uint16_t last_net_codec_p16;
	uint16_t last_rat_info_p16;
	uint32_t reopens;
};

struct sph_gap_stats {
	uint64_t last_ms;
	uint32_t count;
	uint32_t max_gap_ms;
	uint32_t late_count;
};

static inline void sph_gap_stats_reset(struct sph_gap_stats *gs)
{
	if (gs)
		memset(gs, 0, sizeof(*gs));
}

static inline void sph_gap_stats_record(struct sph_gap_stats *gs,
					uint64_t now_ms, uint32_t threshold_ms)
{
	if (!gs)
		return;
	if (gs->count > 0 && now_ms >= gs->last_ms) {
		uint64_t gap = now_ms - gs->last_ms;
		uint32_t gap32 = gap > UINT32_MAX ? UINT32_MAX : (uint32_t)gap;

		if (gap32 > gs->max_gap_ms)
			gs->max_gap_ms = gap32;
		if (threshold_ms > 0 && gap32 > threshold_ms)
			gs->late_count++;
	}
	gs->last_ms = now_ms;
	gs->count++;
}

/* ModemManager1 call states (MMCallState) */
#define SPH_MM_CALL_STATE_UNKNOWN	0
#define SPH_MM_CALL_STATE_DIALING	1
#define SPH_MM_CALL_STATE_RINGING_OUT	2
#define SPH_MM_CALL_STATE_RINGING_IN	3
#define SPH_MM_CALL_STATE_ACTIVE	4
#define SPH_MM_CALL_STATE_HELD		5
#define SPH_MM_CALL_STATE_WAITING	6
#define SPH_MM_CALL_STATE_TERMINATED	7

#define SPH_MM_MAX_CALLS		8u
#define SPH_MM_PATH_MAX			96u

struct sph_mm_call_slot {
	bool used;
	char path[SPH_MM_PATH_MAX];
	int state;
};

struct sph_call_tracker {
	struct sph_mm_call_slot slots[SPH_MM_MAX_CALLS];
	uint32_t events;
};

static inline bool sph_mm_state_needs_speech(int state)
{
	return state == SPH_MM_CALL_STATE_DIALING ||
	       state == SPH_MM_CALL_STATE_RINGING_OUT ||
	       state == SPH_MM_CALL_STATE_ACTIVE ||
	       state == SPH_MM_CALL_STATE_HELD;
}

static inline void sph_call_tracker_clear(struct sph_call_tracker *ct)
{
	if (ct)
		memset(ct->slots, 0, sizeof(ct->slots));
}

static inline int sph_call_tracker_active_count(const struct sph_call_tracker *ct)
{
	size_t i;
	int n = 0;

	if (!ct)
		return 0;
	for (i = 0; i < SPH_MM_MAX_CALLS; i++) {
		if (ct->slots[i].used && sph_mm_state_needs_speech(ct->slots[i].state))
			n++;
	}
	return n;
}

static inline int sph_call_tracker_remove(struct sph_call_tracker *ct,
					  const char *path)
{
	size_t i;

	if (!ct || !path || !path[0])
		return -1;
	for (i = 0; i < SPH_MM_MAX_CALLS; i++) {
		if (ct->slots[i].used && strcmp(ct->slots[i].path, path) == 0) {
			memset(&ct->slots[i], 0, sizeof(ct->slots[i]));
			ct->events++;
			return 0;
		}
	}
	return -1;
}

static inline int sph_call_tracker_update(struct sph_call_tracker *ct,
					  const char *path, int state)
{
	size_t i, free_idx = SPH_MM_MAX_CALLS;

	if (!ct || !path || !path[0] || strlen(path) >= SPH_MM_PATH_MAX)
		return -1;
	if (state == SPH_MM_CALL_STATE_TERMINATED) {
		(void)sph_call_tracker_remove(ct, path);
		return 0;
	}
	for (i = 0; i < SPH_MM_MAX_CALLS; i++) {
		if (ct->slots[i].used && strcmp(ct->slots[i].path, path) == 0) {
			ct->slots[i].state = state;
			ct->events++;
			return 0;
		}
		if (!ct->slots[i].used && free_idx == SPH_MM_MAX_CALLS)
			free_idx = i;
	}
	if (free_idx == SPH_MM_MAX_CALLS)
		return -2;
	ct->slots[free_idx].used = true;
	strncpy(ct->slots[free_idx].path, path, SPH_MM_PATH_MAX - 1u);
	ct->slots[free_idx].path[SPH_MM_PATH_MAX - 1u] = '\0';
	ct->slots[free_idx].state = state;
	ct->events++;
	return 0;
}

enum sph_rx_action {
	SPH_ACT_NONE = 0,
	SPH_ACT_ACK_ALIVE,
	SPH_ACT_ACK_EPOF,
	SPH_ACT_ACK_NET_CODEC,
	SPH_ACT_P2W_DL_REQ,
	SPH_ACT_P2W_UL_NOTIFY,
};

static inline void sph_sm_on_open(struct sph_sm *sm)
{
	sm->state = SPH_ST_WAIT_ALIVE;
	sm->md_alive_seen = false;
	sm->md_alive_acked = false;
	sm->epof_seen = false;
	sm->loopback = false;
	sm->pending_ack_ap_id = 0;
}

static inline void sph_sm_on_disconnect(struct sph_sm *sm)
{
	sm->state = SPH_ST_DISCONNECTED;
	sm->md_alive_seen = false;
	sm->md_alive_acked = false;
	sm->loopback = false;
	sm->pending_ack_ap_id = 0;
	sm->reopens++;
}

static inline enum sph_rx_action sph_sm_on_rx(struct sph_sm *sm,
					      const struct sph_msg *msg)
{
	sm->last_rx_id = msg->msg_id;
	sm->rx_count++;

	if (sm->pending_ack_ap_id &&
	    sph_is_ack_pair(sm->pending_ack_ap_id, msg->msg_id)) {
		sm->pending_ack_ap_id = 0;
		sm->ack_count++;
	}

	switch (msg->msg_id) {
	case MSG_M2A_MD_ALIVE:
		sm->md_alive_seen = true;
		sm->epof_seen = false;
		if (sm->state == SPH_ST_WAIT_ALIVE)
			sm->state = SPH_ST_READY;
		return SPH_ACT_ACK_ALIVE;
	case MSG_M2A_NOOP_INIT:
		if (sm->state == SPH_ST_WAIT_ALIVE)
			sm->state = SPH_ST_READY;
		return SPH_ACT_NONE;
	case MSG_M2A_EPOF:
		sm->epof_seen = true;
		sm->md_alive_acked = false;
		sm->loopback = false;
		sm->state = SPH_ST_WAIT_ALIVE;
		return SPH_ACT_ACK_EPOF;
	case MSG_M2A_NET_CODEC_INFO:
		sm->net_codec_count++;
		sm->last_net_codec_p16 = msg->param16;
		return SPH_ACT_ACK_NET_CODEC;
	case MSG_M2A_RAT_INFO:
		sm->rat_info_count++;
		sm->last_rat_info_p16 = msg->param16;
		return SPH_ACT_NONE;
	case MSG_M2A_SPH_ON_ACK:
		if (sm->state == SPH_ST_WAIT_ALIVE || sm->state == SPH_ST_READY)
			sm->state = SPH_ST_ON;
		return SPH_ACT_NONE;
	case MSG_M2A_SPH_OFF_ACK:
		sm->loopback = false;
		if (sm->state == SPH_ST_ON || sm->state == SPH_ST_P2W)
			sm->state = SPH_ST_READY;
		return SPH_ACT_NONE;
	case MSG_M2A_PCM2WAY_ON_ACK:
		if (sm->state == SPH_ST_ON)
			sm->state = SPH_ST_P2W;
		return SPH_ACT_NONE;
	case MSG_M2A_PCM2WAY_OFF_ACK:
		if (sm->state == SPH_ST_P2W)
			sm->state = SPH_ST_ON;
		return SPH_ACT_NONE;
	case MSG_M2A_P2W_DL_DATA_REQ:
		sm->dl_req_count++;
		return SPH_ACT_P2W_DL_REQ;
	case MSG_M2A_P2W_UL_DATA_NOTIFY:
		sm->ul_notify_count++;
		return SPH_ACT_P2W_UL_NOTIFY;
	default:
		return SPH_ACT_NONE;
	}
}

static inline const char *sph_state_name(enum sph_state st)
{
	switch (st) {
	case SPH_ST_DISCONNECTED:
		return "disconnected";
	case SPH_ST_WAIT_ALIVE:
		return "wait_alive";
	case SPH_ST_READY:
		return "ready";
	case SPH_ST_ON:
		return "on";
	case SPH_ST_P2W:
		return "p2w";
	default:
		return "unknown";
	}
}

#endif /* KINGKONG_11_SPEECH_H */
