"""Host unit tests for kingkong-11-speech Gen97 protocol helpers and service."""

import re
from pathlib import Path
import subprocess
import tempfile
import unittest

REPO_ROOT = Path(__file__).resolve().parents[3]
SPEECH_DIR = REPO_ROOT / "Documentation" / "kingkong-11"
HEADER_PATH = SPEECH_DIR / "kingkong-11-speech.h"
SRC_PATH = SPEECH_DIR / "kingkong-11-speech.c"
UNIT_PATH = SPEECH_DIR / "kingkong-11-speech.service"
MODEM_UNIT_PATH = SPEECH_DIR / "kingkong-11-modem.service"
UCM_DIR = SPEECH_DIR / "ucm2" / "mt6855-mt6369"


def _parse_systemd_unit(path: Path) -> dict[str, dict[str, list[str]]]:
    sections: dict[str, dict[str, list[str]]] = {}
    current: str | None = None
    for raw_line in path.read_text(encoding="utf-8").splitlines():
        line = raw_line.strip()
        if not line or line.startswith(("#", ";")):
            continue
        if line.startswith("[") and line.endswith("]"):
            current = line[1:-1].strip()
            sections.setdefault(current, {})
            continue
        if current is None or "=" not in line:
            continue
        key, value = line.split("=", 1)
        sections[current].setdefault(key.strip(), []).append(value.strip())
    return sections


def _unit_tokens(parsed: dict[str, dict[str, list[str]]], section: str, key: str) -> list[str]:
    out: list[str] = []
    for val in parsed.get(section, {}).get(key, []):
        out.extend(val.split())
    return out

UNIT_HARNESS_C = r"""
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "kingkong-11-speech.h"

static void test_mailbox_and_payload_framing(void)
{
	uint8_t mbx[SPH_MSG_MBX_LEN];
	struct sph_msg m;
	uint8_t pay[SPH_MSG_TX_PAY_HDR + SPH_INFO_SIZE];
	uint8_t info[SPH_INFO_SIZE];
	uint8_t rx_live[58];
	size_t n;

	n = sph_pack_mailbox(mbx, MSG_A2M_MD_ALIVE_ACK_BACK, 0x0000u, 0x00000000u);
	assert(n == 16);
	assert(sph_get_le32(mbx + 0) == 0xffffffffu);
	assert(sph_get_le32(mbx + 4) == 0x2fa00000u);
	assert(sph_get_le32(mbx + 8) == SPH_CCCI_CH_TX);
	assert(sph_get_le32(mbx + 12) == 0u);
	assert(sph_parse_rx(mbx, n, &m) == 0);
	assert(!m.is_payload && m.msg_id == 0x2fa0u && m.param16 == 0 && m.param32 == 0);

	/* Live 0xaf70 init no-op mailbox */
	sph_put_le32(mbx + 0, 0xffffffffu);
	sph_put_le32(mbx + 4, 0xaf700000u);
	sph_put_le32(mbx + 8, 0x80010004u);
	sph_put_le32(mbx + 12, 0u);
	assert(sph_parse_rx(mbx, 16, &m) == 0);
	assert(!m.is_payload && m.msg_id == MSG_M2A_NOOP_INIT);

	/* Payload TX uses w1 = plen + 6, sync = 0xa2a2 */
	assert(sph_build_info(info, SPH_APP_NORMAL, 16000u, 2u, 0u, 0u) == 0);
	assert(info[0] == 0 && info[2] == 1 && info[5] == 2);
	assert(sph_get_le16(info + 0x1c) == 0x0006u);
	assert(sph_get_le16(info + 0x1e) == 0xdabdu);
	assert(sph_get_le16(info + 0x34) == 0x0003u);
	assert(sph_build_info(info, SPH_APP_NORMAL, 12345u, 0u, 0u, 0u) < 0);

	n = sph_pack_payload(pay, sizeof(pay), MSG_A2M_SPH_ON,
			     SPH_DTYPE_SPH_INFO, info, sizeof(info));
	assert(n == SPH_MSG_TX_PAY_HDR + SPH_INFO_SIZE);
	assert(sph_get_le32(pay + 0) == 0u);
	assert(sph_get_le32(pay + 4) == 0x86u);
	assert(sph_get_le32(pay + 8) == SPH_CCCI_CH_TX);
	assert(sph_get_le32(pay + 12) == 0x2f200086u);
	assert(sph_get_le16(pay + 16) == SPH_SYNC_TX);
	assert(sph_get_le16(pay + 18) == SPH_DTYPE_SPH_INFO);
	assert(sph_get_le16(pay + 20) == SPH_INFO_SIZE);

	/* Live 0xafa0 MD_ALIVE RX packet (58 bytes) */
	memset(rx_live, 0, sizeof(rx_live));
	sph_put_le32(rx_live + 0, 0x04035c34u);
	sph_put_le32(rx_live + 4, 0x3au);
	sph_put_le32(rx_live + 8, 0x80000004u);
	sph_put_le32(rx_live + 12, 0xafa0002au);
	sph_put_le16(rx_live + 16, SPH_SYNC_RX);
	sph_put_le16(rx_live + 18, SPH_DTYPE_MD_ALIVE);
	sph_put_le16(rx_live + 20, 0x20u);
	sph_put_le16(rx_live + 22, 1u);
	sph_put_le16(rx_live + 24, 1u);
	sph_put_le16(rx_live + 26, 0xaa55u);
	assert(sph_parse_rx(rx_live, sizeof(rx_live), &m) == 0);
	assert(m.is_payload && m.msg_id == MSG_M2A_MD_ALIVE);
	assert(m.data_type == SPH_DTYPE_MD_ALIVE && m.payload_len == 0x20u);
	assert(sph_get_le16(m.payload) == 0xaa55u);

	/* Bad sync and truncated length rejected */
	sph_put_le16(rx_live + 16, 0x9999u);
	assert(sph_parse_rx(rx_live, sizeof(rx_live), &m) < 0);
	sph_put_le16(rx_live + 16, SPH_SYNC_RX);
	assert(sph_parse_rx(rx_live, 20, &m) < 0);
}

static void test_ack_pairing_and_gain_clamps(void)
{
	assert(sph_is_ack_pair(MSG_A2M_SPH_ON, MSG_M2A_SPH_ON_ACK));
	assert(sph_is_ack_pair(MSG_A2M_SPH_OFF, MSG_M2A_SPH_OFF_ACK));
	assert(sph_is_ack_pair(MSG_A2M_PCM2WAY_ON, MSG_M2A_PCM2WAY_ON_ACK));
	assert(sph_is_ack_pair(MSG_A2M_PCM2WAY_OFF, MSG_M2A_PCM2WAY_OFF_ACK));
	assert(sph_is_ack_pair(MSG_A2M_SET_UL_MUTE, MSG_M2A_SET_UL_MUTE_ACK));
	assert(sph_is_ack_pair(MSG_A2M_SET_DL_MUTE, MSG_M2A_SET_DL_MUTE_ACK));
	assert(!sph_is_ack_pair(MSG_A2M_SPH_ON, MSG_M2A_SPH_OFF_ACK));
	assert(!sph_is_ack_pair(0x1f20u, 0x9f20u));

	/* DL gain MUST NEVER be > 0 (prevents MD1 sp_gain.c:199 assert) */
	assert(sph_clamp_dl_gain(256) == 0);
	assert(sph_clamp_dl_gain(1) == 0);
	assert(sph_clamp_dl_gain(0) == 0);
	assert(sph_clamp_dl_gain(-4) == -4);
	assert(sph_clamp_dl_gain(-50000) == -32768);

	assert(sph_clamp_ul_gain_shifted(-5) == 0);
	assert(sph_clamp_ul_gain_shifted(23) == (23u << 2));
	assert(sph_clamp_ul_gain_shifted(100) == (63u << 2));
}

static void test_shm_format_and_ring_wrap(void)
{
	static uint8_t shm[SPH_RAW_SHM_SIZE];
	uint8_t frame[640];
	uint32_t widx = 0;
	uint16_t wlen = 0;
	struct sph_ring_desc ap, md;
	struct sph_pcm_stats st;
	uint8_t md_pkt[650];
	int i;

	memset(shm, 0, sizeof(shm));
	/* Simulate MD1 pre-populating md_flag=1 and version=0x3000 before AP */
	sph_put_le32(shm + SPH_SHM_MD_FLAG_OFF, 1u);
	sph_put_le16(shm + SPH_SHM_MD_VER_OFF, 0x3000u);
	assert(sph_shm_format_if_needed(shm, sizeof(shm)) == true);
	assert(sph_shm_is_valid(shm, sizeof(shm)) == true);
	assert(sph_get_le32(shm + SPH_SHM_AP_FLAG_OFF) == 1u);
	assert(sph_get_le32(shm + SPH_SHM_MD_FLAG_OFF) == 1u);
	assert(sph_get_le16(shm + SPH_SHM_MD_VER_OFF) == 0x3000u);
	assert(sph_get_le32(shm + SPH_SHM_CHK_OFF) == SPH_SHM_CHK_VALUE);
	/* Re-running keeps existing formatted state */
	assert(sph_shm_format_if_needed(shm, sizeof(shm)) == false);

	/* Test ap_data wrap-around across 0x2000 boundary */
	memset(frame, 0x55, sizeof(frame));
	sph_shm_read_desc(shm, SPH_SHM_AP_DESC_OFF, &ap);
	ap.read_idx = 0x1ff0u;
	ap.write_idx = 0x1ff0u;
	sph_shm_write_desc(shm, SPH_SHM_AP_DESC_OFF, &ap);
	assert(sph_shm_ap_write(shm, SPH_DTYPE_PCM, frame, sizeof(frame),
				&widx, &wlen) == 0);
	assert(widx == 0x1ff0u && wlen == 646u);
	sph_shm_read_desc(shm, SPH_SHM_AP_DESC_OFF, &ap);
	assert(ap.write_idx == (0x1ff0u + 646u) % SPH_SHM_AP_SZ);
	assert(sph_get_le16(shm + SPH_SHM_AP_OFF + 0x1ff0u) == SPH_SYNC_TX);
	assert(sph_get_le16(shm + SPH_SHM_AP_OFF + 0x1ff2u) == SPH_DTYPE_PCM);
	assert(sph_get_le16(shm + SPH_SHM_AP_OFF + 0x1ff4u) == 640u);
	/* Wrapped payload lands at offset 0 of ap_data ring */
	assert(shm[SPH_SHM_AP_OFF + 0x1ff6u] == 0x55u);
	assert(shm[SPH_SHM_AP_OFF + 0] == 0x55u);

	/* Full ring check refuses overwrite */
	ap.read_idx = (ap.write_idx + 1u) % SPH_SHM_AP_SZ;
	sph_shm_write_desc(shm, SPH_SHM_AP_DESC_OFF, &ap);
	assert(sph_shm_ap_write(shm, SPH_DTYPE_PCM, frame, sizeof(frame),
				&widx, &wlen) == -3);

	/* md_data Gen97 10-byte header drain with known sine/square wave */
	sph_put_le16(md_pkt + 0, SPH_SYNC_RX);
	sph_put_le16(md_pkt + 2, SPH_DTYPE_PCM_UL);
	sph_put_le16(md_pkt + 4, 640u);
	sph_put_le16(md_pkt + 6, 1u);
	sph_put_le16(md_pkt + 8, 1u);
	for (i = 0; i < 320; i++)
		sph_put_le16(md_pkt + 10 + i * 2, (uint16_t)((i & 1) ? 1000 : -1000));
	sph_shm_read_desc(shm, SPH_SHM_MD_DESC_OFF, &md);
	md.read_idx = 0;
	md.write_idx = sizeof(md_pkt);
	memcpy(shm + SPH_SHM_MD_OFF, md_pkt, sizeof(md_pkt));
	sph_shm_write_desc(shm, SPH_SHM_MD_DESC_OFF, &md);
	assert(sph_shm_md_drain(shm, &st) == (int)sizeof(md_pkt));
	assert(st.packets == 1 && st.samples == 320 && st.nonzero == 320);
	assert(st.peak == 1000 && fabs(st.rms - 1000.0) < 0.1);
	sph_shm_read_desc(shm, SPH_SHM_MD_DESC_OFF, &md);
	assert(md.read_idx == md.write_idx);
}

static void test_state_machine(void)
{
	struct sph_sm sm;
	struct sph_msg m;

	memset(&sm, 0, sizeof(sm));
	sph_sm_on_open(&sm);
	assert(sm.state == SPH_ST_WAIT_ALIVE);

	memset(&m, 0, sizeof(m));
	m.msg_id = MSG_M2A_MD_ALIVE;
	assert(sph_sm_on_rx(&sm, &m) == SPH_ACT_ACK_ALIVE);
	assert(sm.md_alive_seen && sm.state == SPH_ST_READY);

	m.msg_id = MSG_M2A_NOOP_INIT;
	assert(sph_sm_on_rx(&sm, &m) == SPH_ACT_NONE);

	sm.pending_ack_ap_id = MSG_A2M_SPH_ON;
	m.msg_id = MSG_M2A_SPH_ON_ACK;
	assert(sph_sm_on_rx(&sm, &m) == SPH_ACT_NONE);
	assert(sm.state == SPH_ST_ON && sm.pending_ack_ap_id == 0 && sm.ack_count == 1);

	sm.pending_ack_ap_id = MSG_A2M_PCM2WAY_ON;
	m.msg_id = MSG_M2A_PCM2WAY_ON_ACK;
	assert(sph_sm_on_rx(&sm, &m) == SPH_ACT_NONE);
	assert(sm.state == SPH_ST_P2W && sm.ack_count == 2);

	m.msg_id = MSG_M2A_P2W_DL_DATA_REQ;
	assert(sph_sm_on_rx(&sm, &m) == SPH_ACT_P2W_DL_REQ && sm.dl_req_count == 1);
	m.msg_id = MSG_M2A_P2W_UL_DATA_NOTIFY;
	assert(sph_sm_on_rx(&sm, &m) == SPH_ACT_P2W_UL_NOTIFY && sm.ul_notify_count == 1);

	/* EPOF resets cleanly back to WAIT_ALIVE */
	m.msg_id = MSG_M2A_EPOF;
	assert(sph_sm_on_rx(&sm, &m) == SPH_ACT_ACK_EPOF);
	assert(sm.epof_seen && sm.state == SPH_ST_WAIT_ALIVE);

	/* Disconnect increments reopen counter */
	sph_sm_on_disconnect(&sm);
	assert(sm.state == SPH_ST_DISCONNECTED && sm.reopens == 1);

	/* NET_CODEC_INFO and RAT_INFO counters & tags */
	m.msg_id = MSG_M2A_NET_CODEC_INFO;
	m.param16 = 0x0016u;
	assert(sph_sm_on_rx(&sm, &m) == SPH_ACT_ACK_NET_CODEC);
	assert(sm.net_codec_count == 1 && sm.last_net_codec_p16 == 0x0016u);
	m.msg_id = MSG_M2A_RAT_INFO;
	m.param16 = 0x0002u;
	assert(sph_sm_on_rx(&sm, &m) == SPH_ACT_NONE);
	assert(sm.rat_info_count == 1 && sm.last_rat_info_p16 == 0x0002u);
}

static void test_gap_stats_and_call_tracker(void)
{
	struct sph_gap_stats gs;
	struct sph_call_tracker ct;
	char pbuf[32];
	int i;

	sph_gap_stats_reset(&gs);
	sph_gap_stats_record(&gs, 1000u, 35u);
	assert(gs.count == 1 && gs.max_gap_ms == 0 && gs.late_count == 0);
	sph_gap_stats_record(&gs, 1020u, 35u);
	assert(gs.count == 2 && gs.max_gap_ms == 20 && gs.late_count == 0);
	sph_gap_stats_record(&gs, 1070u, 35u);
	assert(gs.count == 3 && gs.max_gap_ms == 50 && gs.late_count == 1);
	/* Backwards timestamp must not underflow */
	sph_gap_stats_record(&gs, 1060u, 35u);
	assert(gs.count == 4 && gs.max_gap_ms == 50 && gs.late_count == 1);

	memset(&ct, 0, sizeof(ct));
	assert(!sph_mm_state_needs_speech(SPH_MM_CALL_STATE_UNKNOWN));
	assert(!sph_mm_state_needs_speech(SPH_MM_CALL_STATE_RINGING_IN));
	assert(!sph_mm_state_needs_speech(SPH_MM_CALL_STATE_WAITING));
	assert(!sph_mm_state_needs_speech(SPH_MM_CALL_STATE_TERMINATED));
	assert(sph_mm_state_needs_speech(SPH_MM_CALL_STATE_DIALING));
	assert(sph_mm_state_needs_speech(SPH_MM_CALL_STATE_RINGING_OUT));
	assert(sph_mm_state_needs_speech(SPH_MM_CALL_STATE_ACTIVE));
	assert(sph_mm_state_needs_speech(SPH_MM_CALL_STATE_HELD));

	/* MT ringing-in stays inactive until answered */
	assert(sph_call_tracker_update(&ct, "/org/freedesktop/ModemManager1/Call/1",
				       SPH_MM_CALL_STATE_RINGING_IN) == 0);
	assert(sph_call_tracker_active_count(&ct) == 0);
	assert(sph_call_tracker_update(&ct, "/org/freedesktop/ModemManager1/Call/1",
				       SPH_MM_CALL_STATE_ACTIVE) == 0);
	assert(sph_call_tracker_active_count(&ct) == 1);

	/* Second MO dialing call keeps active count == 2; hanging up 1 leaves 1 */
	assert(sph_call_tracker_update(&ct, "/org/freedesktop/ModemManager1/Call/2",
				       SPH_MM_CALL_STATE_DIALING) == 0);
	assert(sph_call_tracker_active_count(&ct) == 2);
	assert(sph_call_tracker_update(&ct, "/org/freedesktop/ModemManager1/Call/1",
				       SPH_MM_CALL_STATE_TERMINATED) == 0);
	assert(sph_call_tracker_active_count(&ct) == 1);
	assert(sph_call_tracker_remove(&ct, "/org/freedesktop/ModemManager1/Call/2") == 0);
	assert(sph_call_tracker_active_count(&ct) == 0);

	/* Slot cap and MM restart clear */
	for (i = 0; i < (int)SPH_MM_MAX_CALLS; i++) {
		snprintf(pbuf, sizeof(pbuf), "/Call/%d", i);
		assert(sph_call_tracker_update(&ct, pbuf, SPH_MM_CALL_STATE_ACTIVE) == 0);
	}
	assert(sph_call_tracker_update(&ct, "/Call/overflow", SPH_MM_CALL_STATE_ACTIVE) == -2);
	sph_call_tracker_clear(&ct);
	assert(sph_call_tracker_active_count(&ct) == 0);
}

int main(void)
{
	test_mailbox_and_payload_framing();
	test_ack_pairing_and_gain_clamps();
	test_shm_format_and_ring_wrap();
	test_state_machine();
	test_gap_stats_and_call_tracker();
	puts("OK");
	return 0;
}
"""


P2W_GUARD_HARNESS_C = r"""
#define main speech_daemon_main
#include "kingkong-11-speech.c"
#undef main

#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>

struct mock_md_state {
	int fd;
	atomic_int stop;
	atomic_int wedged;
	atomic_int p2w_active;
	atomic_int tx_2f30;
	atomic_int tx_2f31;
	atomic_int tx_2f20;
	atomic_int tx_2f21;
	atomic_int last_2f30_p16;
};

static uint16_t parse_tx_msg_id(const uint8_t *buf, size_t len, uint16_t *p16)
{
	uint32_t w0, w1, w3;

	assert(len >= SPH_MSG_MBX_LEN);
	w0 = sph_get_le32(buf + 0);
	w1 = sph_get_le32(buf + 4);
	w3 = sph_get_le32(buf + 12);
	if (w0 == 0xffffffffu) {
		if (p16)
			*p16 = (uint16_t)(w1 & 0xffffu);
		return (uint16_t)((w1 >> 16) & 0xffffu);
	}
	if (p16)
		*p16 = (uint16_t)(w3 & 0xffffu);
	return (uint16_t)((w3 >> 16) & 0xffffu);
}

static void mock_md_send_ack(int fd, uint16_t msg_id, uint16_t p16)
{
	uint8_t pkt[SPH_MSG_MBX_LEN];

	sph_pack_mailbox(pkt, msg_id, p16, 0u);
	assert(write(fd, pkt, sizeof(pkt)) == (ssize_t)sizeof(pkt));
}

static void *mock_md_thread(void *arg)
{
	struct mock_md_state *md = arg;
	uint8_t buf[SPH_MSG_MAX_PAYLOAD];

	while (!atomic_load(&md->stop)) {
		struct pollfd pfd = { .fd = md->fd, .events = POLLIN };
		int prc = poll(&pfd, 1, 20);
		ssize_t n;
		uint16_t id, p16 = 0;

		if (prc <= 0)
			continue;
		if (!(pfd.revents & POLLIN))
			break;
		n = read(md->fd, buf, sizeof(buf));
		if (n <= 0)
			break;
		id = parse_tx_msg_id(buf, (size_t)n, &p16);
		switch (id) {
		case MSG_A2M_SPH_ON:
			atomic_fetch_add(&md->tx_2f20, 1);
			if (!atomic_load(&md->wedged))
				mock_md_send_ack(md->fd, MSG_M2A_SPH_ON_ACK, 0);
			break;
		case MSG_A2M_SET_SPEECH_MODE:
			if (!atomic_load(&md->wedged))
				mock_md_send_ack(md->fd, MSG_M2A_SET_SPEECH_MODE_ACK, 0);
			break;
		case MSG_A2M_SET_UL_MUTE:
			if (!atomic_load(&md->wedged))
				mock_md_send_ack(md->fd, MSG_M2A_SET_UL_MUTE_ACK, 0);
			break;
		case MSG_A2M_SET_DL_MUTE:
			if (!atomic_load(&md->wedged))
				mock_md_send_ack(md->fd, MSG_M2A_SET_DL_MUTE_ACK, 0);
			break;
		case MSG_A2M_SET_ENH:
			if (!atomic_load(&md->wedged))
				mock_md_send_ack(md->fd, MSG_M2A_SET_ENH_ACK, 1);
			break;
		case MSG_A2M_PCM2WAY_ON:
			atomic_fetch_add(&md->tx_2f30, 1);
			atomic_store(&md->last_2f30_p16, p16);
			if (atomic_load(&md->p2w_active)) {
				/* Reproduce Dec 26 MD1 wedge on duplicate TX 0x2f30. */
				atomic_store(&md->wedged, 1);
			} else if (!atomic_load(&md->wedged)) {
				atomic_store(&md->p2w_active, 1);
				mock_md_send_ack(md->fd, MSG_M2A_PCM2WAY_ON_ACK, p16);
			}
			break;
		case MSG_A2M_PCM2WAY_OFF:
			atomic_fetch_add(&md->tx_2f31, 1);
			if (!atomic_load(&md->wedged)) {
				atomic_store(&md->p2w_active, 0);
				mock_md_send_ack(md->fd, MSG_M2A_PCM2WAY_OFF_ACK, 0);
			}
			break;
		case MSG_A2M_SPH_OFF:
			atomic_fetch_add(&md->tx_2f21, 1);
			if (!atomic_load(&md->wedged)) {
				atomic_store(&md->p2w_active, 0);
				mock_md_send_ack(md->fd, MSG_M2A_SPH_OFF_ACK, 0);
			}
			break;
		default:
			break;
		}
	}
	return NULL;
}

static void read_ctl_line(int fd, char *out, size_t cap)
{
	size_t off = 0;

	while (off + 1 < cap) {
		char ch = 0;
		ssize_t n = read(fd, &ch, 1);

		assert(n == 1);
		if (ch == '\n')
			break;
		out[off++] = ch;
	}
	out[off] = '\0';
}

int main(void)
{
	int aud_fds[2], ctl_fds[2];
	struct mock_md_state md;
	struct speech_ctx ctx;
	pthread_t th;
	char resp[1024];

	assert(socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, aud_fds) == 0);
	assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ctl_fds) == 0);

	memset(&md, 0, sizeof(md));
	md.fd = aud_fds[1];
	assert(pthread_create(&th, NULL, mock_md_thread, &md) == 0);

	memset(&ctx, 0, sizeof(ctx));
	ctx.aud_fd = aud_fds[0];
	ctx.raw_fd = -1;
	ctx.listen_fd = -1;
	ctx.ctl_fd = -1;
	ctx.pcm_pb_fd = -1;
	ctx.pcm_cp_fd = -1;
	ctx.no_alsa = true;
	ctx.no_mm = true;
	ctx.verbose = true;
	ctx.rate = 16000u;
	ctx.route = ROUTE_NONE;
	ctx.handset_vol = DEFAULT_HANDSET_VOL;
	ctx.ul_gain = DEFAULT_UL_GAIN;
	ctx.path = 2u;
	ctx.sm.state = SPH_ST_READY;

	/* Case 1: duplicate p2w(on=true) emits one TX 0x2f30 and does not wedge */
	assert(cmd_sph_on(&ctx, false) == 0);
	assert(ctx.sm.state == SPH_ST_ON);
	assert(cmd_p2w_set(&ctx, true, true) == 0);
	assert(ctx.sm.state == SPH_ST_P2W);
	assert(ctx.p2w_wb == true);
	assert(atomic_load(&md.tx_2f30) == 1);
	assert(atomic_load(&md.last_2f30_p16) == SPH_P2W_FLAG_WB);

	ctx.dl_gap.count = 7u;
	ctx.ul_gap.count = 9u;
	assert(cmd_p2w_set(&ctx, true, false) == 0);
	assert(ctx.sm.state == SPH_ST_P2W);
	assert(ctx.p2w_wb == true);
	assert(ctx.dl_gap.count == 7u && ctx.ul_gap.count == 9u);
	assert(ctx.sm.pending_ack_ap_id == 0u);
	assert(atomic_load(&md.tx_2f30) == 1);
	assert(atomic_load(&md.wedged) == 0);

	/* Case 2: p2w(false) after p2w(true) emits TX 0x2f31 and clears state */
	assert(cmd_p2w_set(&ctx, false, true) == 0);
	assert(ctx.sm.state == SPH_ST_ON);
	assert(atomic_load(&md.tx_2f31) == 1);
	assert(atomic_load(&md.p2w_active) == 0);

	/* Re-enabling P2W after a genuine p2w(false) transmits normally */
	assert(cmd_p2w_set(&ctx, true, false) == 0);
	assert(ctx.sm.state == SPH_ST_P2W);
	assert(ctx.p2w_wb == false);
	assert(atomic_load(&md.tx_2f30) == 2);
	assert(atomic_load(&md.last_2f30_p16) == SPH_P2W_FLAG_NB);
	assert(cmd_sph_off(&ctx) == 0);
	assert(ctx.sm.state == SPH_ST_READY);
	assert(atomic_load(&md.tx_2f31) == 2);
	assert(atomic_load(&md.tx_2f21) == 1);

	/* Case 3: sph_on(p2w=true) then CLI p2w(on=true) is a no-op success */
	handle_ctl_line(&ctx, ctl_fds[0],
			"{\"cmd\":\"sph_on\",\"rate\":16000,\"route\":\"none\",\"p2w\":true}");
	read_ctl_line(ctl_fds[1], resp, sizeof(resp));
	assert(strstr(resp, "\"ok\":true,\"rc\":0,\"state\":\"p2w\"") != NULL);
	assert(atomic_load(&md.tx_2f30) == 3);
	assert(atomic_load(&md.last_2f30_p16) == SPH_P2W_FLAG_WB);

	handle_ctl_line(&ctx, ctl_fds[0],
			"{\"cmd\":\"p2w\",\"on\":true,\"wb\":false,\"tone_hz\":1000,\"tone_amp\":12000}");
	read_ctl_line(ctl_fds[1], resp, sizeof(resp));
	assert(strstr(resp, "\"ok\":true,\"rc\":0,\"state\":\"p2w\"") != NULL);
	assert(ctx.sm.state == SPH_ST_P2W);
	assert(ctx.p2w_wb == true);
	assert(ctx.tone_hz == 1000u && ctx.tone_amp == 12000u);
	assert(atomic_load(&md.tx_2f30) == 3);
	assert(atomic_load(&md.wedged) == 0);

	/* Non-verbose duplicate p2w(on=true) stays silent at default log level */
	ctx.verbose = false;
	handle_ctl_line(&ctx, ctl_fds[0], "{\"cmd\":\"p2w\",\"on\":true}");
	read_ctl_line(ctl_fds[1], resp, sizeof(resp));
	assert(strstr(resp, "\"ok\":true,\"rc\":0,\"state\":\"p2w\"") != NULL);
	assert(atomic_load(&md.tx_2f30) == 3);
	assert(atomic_load(&md.wedged) == 0);

	/* Genuine CLI p2w(false) and sph_off tear down cleanly */
	handle_ctl_line(&ctx, ctl_fds[0], "{\"cmd\":\"p2w\",\"on\":false}");
	read_ctl_line(ctl_fds[1], resp, sizeof(resp));
	assert(strstr(resp, "\"ok\":true,\"rc\":0,\"state\":\"on\"") != NULL);
	assert(atomic_load(&md.tx_2f31) == 3);

	handle_ctl_line(&ctx, ctl_fds[0], "{\"cmd\":\"sph_off\"}");
	read_ctl_line(ctl_fds[1], resp, sizeof(resp));
	assert(strstr(resp, "\"ok\":true,\"rc\":0,\"state\":\"ready\"") != NULL);
	assert(atomic_load(&md.tx_2f21) == 2);
	assert(ctx.tone_hz == 0u);
	assert(atomic_load(&md.wedged) == 0);

	atomic_store(&md.stop, 1);
	close(aud_fds[0]);
	close(ctl_fds[0]);
	close(ctl_fds[1]);
	pthread_join(th, NULL);
	close(aud_fds[1]);
	puts("OK");
	return 0;
}
"""


class TestKingKong11Speech(unittest.TestCase):
    def test_c_protocol_and_shm_unit_harness(self):
        with tempfile.TemporaryDirectory() as td:
            c_file = Path(td) / "harness.c"
            bin_file = Path(td) / "harness"
            c_file.write_text(UNIT_HARNESS_C, encoding="utf-8")
            subprocess.run(
                [
                    "gcc", "-O2", "-Wall", "-Wextra", "-Werror",
                    f"-I{SPEECH_DIR}", str(c_file), "-o", str(bin_file), "-lm",
                ],
                check=True,
            )
            res = subprocess.run([str(bin_file)], check=True, text=True, capture_output=True)
            self.assertEqual(res.stdout.strip(), "OK")

    def test_p2w_idempotency_guard_harness(self):
        with tempfile.TemporaryDirectory() as td:
            c_file = Path(td) / "p2w_harness.c"
            bin_file = Path(td) / "p2w_harness"
            c_file.write_text(P2W_GUARD_HARNESS_C, encoding="utf-8")
            subprocess.run(
                [
                    "gcc", "-O2", "-Wall", "-Wextra", "-Werror",
                    f"-I{SPEECH_DIR}", str(c_file), "-o", str(bin_file),
                    "-lm", "-lsystemd", "-lpthread",
                ],
                check=True,
            )
            res = subprocess.run(
                [str(bin_file)],
                check=True,
                text=True,
                capture_output=True,
                timeout=15,
            )
            self.assertEqual(res.stdout.strip(), "OK")
            skip_lines = [
                ln for ln in res.stderr.splitlines()
                if "skipping duplicate TX 0x2f30" in ln
            ]
            # Emitted once per verbose redundant call (Cases 1 and 3); silent when verbose=false.
            self.assertEqual(len(skip_lines), 2, res.stderr)

    def test_daemon_builds_cleanly_and_prints_help(self):
        with tempfile.TemporaryDirectory() as td:
            bin_file = Path(td) / "kingkong-11-speech"
            subprocess.run(
                [
                    "gcc", "-O2", "-Wall", "-Wextra", "-Werror",
                    str(SRC_PATH), "-o", str(bin_file), "-lm", "-lsystemd",
                ],
                check=True,
            )
            res = subprocess.run([str(bin_file), "--help"], capture_output=True, text=True)
            self.assertEqual(res.returncode, 0)
            self.assertIn("--aud-dev", res.stderr)
            self.assertIn("--raw-dev", res.stderr)
            self.assertIn("--auto-sph-on", res.stderr)
            self.assertIn("--no-mm", res.stderr)

    def test_systemd_unit_orders_after_modem(self):
        parsed = _parse_systemd_unit(UNIT_PATH)
        self.assertIn("kingkong-11-modem.service", _unit_tokens(parsed, "Unit", "BindsTo"))
        self.assertIn("kingkong-11-modem.service", _unit_tokens(parsed, "Unit", "PartOf"))
        self.assertEqual(
            _unit_tokens(parsed, "Unit", "After"),
            ["kingkong-11-modem.service", "sound.target"],
        )
        self.assertNotIn("kingkong-11-modem.service", _unit_tokens(parsed, "Unit", "Wants"))
        self.assertNotIn("kingkong-11-modem.service", _unit_tokens(parsed, "Unit", "Before"))
        self.assertEqual(parsed["Service"]["ExecStart"], ["/usr/local/sbin/kingkong-11-speech"])
        self.assertEqual(parsed["Service"]["RuntimeDirectory"], ["kingkong-11-speech"])
        self.assertEqual(parsed["Service"]["RuntimeDirectoryMode"], ["0700"])
        self.assertEqual(parsed["Service"]["TimeoutStopSec"], ["15"])
        self.assertEqual(parsed["Install"]["WantedBy"], ["multi-user.target"])
        self.assertNotIn("ttyMTMD", UNIT_PATH.read_text(encoding="utf-8"))

        modem_parsed = _parse_systemd_unit(MODEM_UNIT_PATH)
        self.assertIn("kingkong-11-speech.service", _unit_tokens(modem_parsed, "Unit", "Wants"))
        self.assertNotIn("kingkong-11-speech.service", _unit_tokens(modem_parsed, "Unit", "After"))

    def test_daemon_does_not_touch_dlci3_or_at_bridge(self):
        src = SRC_PATH.read_text(encoding="utf-8") + HEADER_PATH.read_text(encoding="utf-8")
        for forbidden in ("ttyMTMD", "AT+E", "/run/kingkong-11-modem"):
            self.assertNotIn(forbidden, src)

    def test_ucm2_profiles_cover_hifi_and_voice_call_without_stealing_hostless(self):
        master = (UCM_DIR / "mt6855-mt6369.conf").read_text(encoding="utf-8")
        hifi = (UCM_DIR / "HiFi.conf").read_text(encoding="utf-8")
        voice = (UCM_DIR / "VoiceCall.conf").read_text(encoding="utf-8")

        self.assertIn('SectionUseCase."HiFi"', master)
        self.assertIn('SectionUseCase."Voice Call"', master)
        self.assertIn('SectionDevice."Speaker"', hifi)
        self.assertIn('SectionDevice."Headphones"', hifi)
        self.assertIn('JackControl "Headset Jack"', hifi)
        self.assertIn('SectionDevice."Mic"', hifi)
        self.assertIn('CapturePCM "hw:${CardId},3"', hifi)

        self.assertIn('SectionDevice."Earpiece"', voice)
        self.assertIn('SectionDevice."Speaker"', voice)
        self.assertIn('SectionDevice."Mic"', voice)
        self.assertIn('PlaybackPCM "hw:${CardId},0"', voice)
        self.assertIn('CapturePCM "hw:${CardId},3"', voice)
        # Must not steal hw:0,5 (Hostless_Speech), owned by kingkong-11-speech.
        for name, txt in (("HiFi.conf", hifi), ("VoiceCall.conf", voice)):
            self.assertNotRegex(txt, r'(Playback|Capture)PCM\s+"hw:\$\{CardId\},5"', name)

        known_ctls = {
            "MTKAIF_DMIC Switch",
            "UL_SRC_MUX",
            "DAC In Mux",
            "I2S3_HD_Mux",
            "I2S3_CH1 DL1_CH1",
            "I2S3_CH2 DL1_CH2",
            "I2S3_CH1 PCM_2_CAP_CH1",
            "I2S3_CH2 PCM_2_CAP_CH1",
            "ADDA_DL_CH1 DL1_CH1",
            "ADDA_DL_CH2 DL1_CH2",
            "ADDA_DL_CH1 PCM_2_CAP_CH1",
            "ADDA_DL_CH2 PCM_2_CAP_CH1",
            "PCM_2_PB_CH1 ADDA_UL_CH1",
            "UL1_CH1 ADDA_UL_CH1",
            "UL1_CH2 ADDA_UL_CH2",
            "RCV Mux",
            "Handset Volume",
            "HPL Mux",
            "HPR Mux",
            "PGA_L_Mux",
            "PGA_R_Mux",
            "ADC_L_Mux",
            "ADC_R_Mux",
            "PGA1 Volume",
            "PGA2 Volume",
        }
        for name, txt in (("HiFi.conf", hifi), ("VoiceCall.conf", voice)):
            for m in re.finditer(r'cset\s+"name=\'([^\']+)\'', txt):
                self.assertIn(m.group(1), known_ctls, f"{name}: unknown ctl {m.group(1)}")


if __name__ == "__main__":
    unittest.main()
