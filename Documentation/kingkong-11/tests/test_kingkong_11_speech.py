"""Host unit tests for kingkong-11-speech Gen97 protocol helpers and service."""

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
}

int main(void)
{
	test_mailbox_and_payload_framing();
	test_ack_pairing_and_gain_clamps();
	test_shm_format_and_ring_wrap();
	test_state_machine();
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

    def test_daemon_builds_cleanly_and_prints_help(self):
        with tempfile.TemporaryDirectory() as td:
            bin_file = Path(td) / "kingkong-11-speech"
            subprocess.run(
                [
                    "gcc", "-O2", "-Wall", "-Wextra", "-Werror",
                    str(SRC_PATH), "-o", str(bin_file), "-lm",
                ],
                check=True,
            )
            res = subprocess.run([str(bin_file), "--help"], capture_output=True, text=True)
            self.assertEqual(res.returncode, 0)
            self.assertIn("--aud-dev", res.stderr)
            self.assertIn("--raw-dev", res.stderr)
            self.assertIn("--auto-sph-on", res.stderr)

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


if __name__ == "__main__":
    unittest.main()
