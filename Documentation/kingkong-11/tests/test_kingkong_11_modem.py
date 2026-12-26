"""Host unit tests for kingkong-11-modem daemon helpers and templates."""

from importlib.machinery import SourceFileLoader
from importlib.util import module_from_spec, spec_from_loader
from pathlib import Path
import json
import socket
import struct
import subprocess
import tempfile
import unittest
from unittest import mock

REPO_ROOT = Path(__file__).resolve().parents[3]
DAEMON_PATH = REPO_ROOT / "Documentation" / "kingkong-11" / "kingkong-11-modem"
UNIT_PATH = REPO_ROOT / "Documentation" / "kingkong-11" / "kingkong-11-modem.service"
SPEECH_UNIT_PATH = REPO_ROOT / "Documentation" / "kingkong-11" / "kingkong-11-speech.service"
UDEV_PATH = REPO_ROOT / "Documentation" / "kingkong-11" / "77-mm-kingkong11-modem.rules"
BRIDGE_C_PATH = REPO_ROOT / "drivers" / "soc" / "mediatek" / "mtk-at-bridge.c"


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


def _load_daemon():
    loader = SourceFileLoader("kingkong_11_modem", str(DAEMON_PATH))
    spec = spec_from_loader(loader.name, loader)
    assert spec is not None
    mod = module_from_spec(spec)
    loader.exec_module(mod)
    return mod


MOD = _load_daemon()


class TestModemDaemonHelpers(unittest.TestCase):
    def test_parse_bootmode_normal_and_kpoc(self):
        self.assertEqual(MOD.parse_bootmode(struct.pack("<4I", 16, 0x41000802, 0, 2)), 0)
        self.assertEqual(MOD.parse_bootmode(struct.pack("<4I", 16, 0x41000802, 8, 2)), 8)
        self.assertIsNone(MOD.parse_bootmode(struct.pack("<4I", 16, 0xDEADBEEF, 0, 2)))
        self.assertIsNone(MOD.parse_bootmode(b"\x00" * 4))

    def test_cmux_roundtrip_short_and_long(self):
        short_info = b"AT+CPIN?\r"
        long_info = b"A" * 260
        raw = MOD.cmux_build_frame(8, 0xEF, short_info) + MOD.cmux_build_frame(3, 0xEF, long_info)
        buf = bytearray(raw)
        frames = MOD.cmux_parse_frames(buf)
        self.assertEqual(len(frames), 2)
        self.assertEqual((frames[0][0], frames[0][2], frames[0][3], frames[0][4]), (8, 0xEF, short_info, True))
        self.assertEqual((frames[1][0], frames[1][2], frames[1][3], frames[1][4]), (3, 0xEF, long_info, True))
        self.assertEqual(bytes(buf), b"\xF9")

    def test_chunk_uih_payloads(self):
        self.assertEqual(MOD.chunk_uih_payloads(b""), [])
        chunks = MOD.chunk_uih_payloads(b"X" * 1050, max_info=500)
        self.assertEqual([len(c) for c in chunks], [500, 500, 50])

    def test_classify_at_verb_and_result_privacy(self):
        self.assertEqual(MOD.classify_at_verb("ATD+49123456789;"), "ATD")
        self.assertEqual(MOD.classify_at_verb('AT+CMGS="12345"'), "AT+CMGS=")
        self.assertEqual(MOD.classify_at_verb("AT+CGDCONT?"), "AT+CGDCONT?")
        self.assertEqual(MOD.classify_at_verb("AT+CGDCONT=?"), "AT+CGDCONT=?")
        self.assertEqual(MOD.classify_at_result("\r\nOK\r\n"), "OK")
        self.assertEqual(MOD.classify_at_result("\r\n+CME ERROR: 10\r\n"), "CME:10")
        self.assertEqual(MOD.classify_at_result("\r\n+CMS ERROR: 500\r\n"), "CMS:500")
        self.assertEqual(MOD.classify_at_result(""), "TIMEOUT")

    def test_should_intercept_mm_cmd(self):
        self.assertEqual(MOD.should_intercept_mm_cmd("AT+CFUN=0", True), b"\r\nOK\r\n")
        self.assertEqual(MOD.should_intercept_mm_cmd("AT+CFUN=4", False), b"\r\nOK\r\n")
        self.assertEqual(MOD.should_intercept_mm_cmd("AT+CMUX=0,0,5,512", False), b"\r\nERROR\r\n")
        self.assertEqual(MOD.should_intercept_mm_cmd("ATD*99***1#", True), b"\r\nERROR\r\n")
        self.assertEqual(MOD.should_intercept_mm_cmd("AT+CGDCONT=1,\"IP\",\"x\"", True), b"\r\nOK\r\n")
        self.assertIsNone(MOD.should_intercept_mm_cmd("AT+CGDCONT=2,\"IP\",\"x\"", True, pdp_aid=1))
        self.assertEqual(MOD.should_intercept_mm_cmd("AT+CGDCONT=2,\"IP\",\"x\"", True, pdp_aid=2), b"\r\nOK\r\n")
        self.assertEqual(MOD.should_intercept_mm_cmd("AT+CGACT=0,1", True, pdp_aid=1), b"\r\nOK\r\n")
        self.assertEqual(MOD.should_intercept_mm_cmd("AT*EMRDY?", False), b"\r\n*EMRDY: 1\r\n\r\nOK\r\n")
        self.assertEqual(MOD.should_intercept_mm_cmd("AT*EPIN?", False), b"\r\n*EPIN: 3, 10, 3, 10\r\n\r\nOK\r\n")
        self.assertEqual(MOD.should_intercept_mm_cmd("AT*E2NAP=1", False), b"\r\nOK\r\n")
        self.assertEqual(MOD.should_intercept_mm_cmd("AT*ERINFO=1", False), b"\r\nOK\r\n")
        self.assertEqual(MOD.should_intercept_mm_cmd("AT*EPEE=0", False), b"\r\nOK\r\n")
        self.assertEqual(MOD.should_intercept_mm_cmd("AT*EIAD=0", False), b"\r\nOK\r\n")
        self.assertEqual(MOD.should_intercept_mm_cmd('AT*EIAAUW=1,1,"",""', False), b"\r\nOK\r\n")
        self.assertEqual(
            MOD.format_e2ipcfg("10.20.30.40", ["10.0.0.1", "10.0.0.2"]),
            b'\r\n*E2IPCFG: (1,"10.20.30.40"),(2,"10.20.30.40"),(3,"10.0.0.1"),(3,"10.0.0.2")\r\n\r\nOK\r\n',
        )
        self.assertEqual(
            MOD.format_e2ipcfg("10.20.30.40", []),
            b'\r\n*E2IPCFG: (1,"10.20.30.40"),(2,"10.20.30.40"),(3,"1.1.1.1"),(3,"8.8.8.8")\r\n\r\nOK\r\n',
        )
        self.assertIsNone(MOD.should_intercept_mm_cmd("AT+CGDCONT?", True))
        self.assertIsNone(MOD.should_intercept_mm_cmd("AT+CGDCONT=?", True))
        self.assertIsNone(MOD.should_intercept_mm_cmd("ATD+1000000;", True))
        self.assertIsNone(MOD.should_intercept_mm_cmd("AT+CMGS=24", True))
        self.assertTrue(MOD.is_sms_body_cmd("AT+CMGS=24"))
        self.assertFalse(MOD.is_sms_body_cmd("AT+CMGR=1"))

    def test_parse_reg_and_capability_responses(self):
        self.assertEqual(MOD.parse_reg_stat('+CREG: 2,1,"0001","0002",0', "CREG"), (1, 0))
        self.assertEqual(MOD.parse_reg_stat('+CEREG: 3,1,"0001","0002",7', "CEREG"), (1, 7))
        self.assertEqual(MOD.parse_reg_stat('+CEREG: 5,"0001","0002",7', "CEREG"), (5, 7))
        self.assertEqual(MOD.parse_reg_stat("+CREG: 1", "CREG"), (1, None))
        self.assertEqual(MOD.parse_cgatt("+CGATT: 1"), 1)
        self.assertTrue(MOD.parse_pin_ready("+CPIN: READY\r\nOK"))
        self.assertFalse(MOD.parse_pin_ready("+CPIN: SIM PIN\r\nOK"))
        self.assertEqual(MOD.parse_es3g("+ES3G: 1"), [1])
        self.assertEqual(MOD.parse_esimmap("+ESIMMAP: 2"), 2)
        self.assertEqual(MOD.parse_epsmap("+EPSMAP: 2,2,1"), {1: 2, 2: 1})
        self.assertEqual(MOD.parse_erat("+ERAT: 14, 0, 1"), [14, 0, 1])

    def test_parse_pdp_addresses_excluding_self(self):
        epdn = MOD.parse_epdn_addr('+EPDN: 1,"addr","10.20.30.40","10.0.0.1","10.0.0.2"')
        self.assertEqual(epdn["ipv4"], "10.20.30.40")
        self.assertEqual(epdn["dns_v4"], ["10.0.0.1", "10.0.0.2"])
        p4, p6 = MOD.parse_cgpaddr('+CGPADDR: 1,"10.20.30.40.255.255.255.0"')
        self.assertEqual(p4, "10.20.30.40")
        self.assertIsNone(p6)
        rdp = MOD.parse_cgcontrdp('+CGCONTRDP: 1,5,"x","10.20.30.40.255.255.255.0",,10.0.0.1,10.20.30.40', "10.20.30.40")
        self.assertEqual(rdp["ipv4"], "10.20.30.40")
        self.assertEqual(rdp["dns_v4"], ["10.0.0.1"])

    def test_select_default_apn_from_xml(self):
        xml = (
            '<apns version="8">'
            '<apn carrier="Test" mcc="999" mnc="01" apn="mvno.test" type="default" mvno_type="spn" protocol="IP"/>'
            '<apn carrier="Main" mcc="999" mnc="01" apn="net.test" type="default,supl" protocol="IPV4V6"/>'
            "</apns>"
        )
        prof = MOD.select_default_apn_profile_from_xml(xml, "999", "01")
        self.assertEqual(prof, {"apn": "net.test", "protocol": "IPV4V6"})

    def test_normalize_reg_for_mm(self):
        raw = (
            b'\r\n+CEREG: 3,1,"0001","00000002",7,0,0\r\n'
            b'+CGREG: 3,1,"0001","00000002",3,"01",0,0\r\n'
            b'+CREG: 3,2,0,0\r\n'
            b'+CEREG: 1,"0001","00000002",7,0,0\r\n'
            b"OK\r\n"
        )
        out = MOD.normalize_reg_for_mm(raw)
        self.assertEqual(
            out,
            (
                b'\r\n+CEREG: 2,1,"0001","00000002",7\r\n'
                b'+CGREG: 2,1,"0001","00000002",3\r\n'
                b"+CREG: 2,2\r\n"
                b'+CEREG: 1,"0001","00000002",7\r\n'
                b"OK\r\n"
            ),
        )
        cpms_raw = b'+CPMS: ("SM", "ME", "SM_P", "ME_P", "MT"), ("SM", "ME", "MT"), ("SM", "ME", "MT")\r\n'
        self.assertEqual(
            MOD.normalize_reg_for_mm(cpms_raw),
            b'+CPMS: ("SM","ME","MT"),("SM","ME","MT"),("SM","ME","MT")\r\n',
        )
        cpms_cur = b'+CPMS: "ME", 0, 50, "ME", 0, 50, "ME", 0, 50\r\n'
        self.assertEqual(
            MOD.normalize_reg_for_mm(cpms_cur),
            b'+CPMS: "ME",0,50,"ME",0,50,"ME",0,50\r\n',
        )
        cnmi_cur = b"+CNMI: 1, 2, 2, 1, 0\r\n"
        self.assertEqual(MOD.normalize_reg_for_mm(cnmi_cur), b"+CNMI: 1,2,2,1,0\r\n")
        ecpi_raw = b'\r\n+ECPI: 1,130,0,0,0,0,"10000000",129,""\r\n+ESPEECH: 1,0\r\nOK\r\n'
        self.assertEqual(MOD.normalize_reg_for_mm(ecpi_raw), b"\r\nOK\r\n")
        # MTK AcT=13 (EN-DC) maps to 7 (E-UTRAN) for ModemManager 1.24.2.
        raw_endc = (
            b'\r\n+CEREG: 3,1,"0001","00000002",13,0,0\r\n'
            b'+CGREG: 3,1,"0001","00000002",13,"01",0,0\r\n'
            b'+CREG: 1,"0001","00000002",13,0,0\r\n'
            b'+CEREG: 2,1,"0001","00000002",13\r\n'
            b'+CREG: 1,"0001","00000002",13\r\n'
        )
        self.assertEqual(
            MOD.normalize_reg_for_mm(raw_endc),
            (
                b'\r\n+CEREG: 2,1,"0001","00000002",7\r\n'
                b'+CGREG: 2,1,"0001","00000002",7\r\n'
                b'+CREG: 1,"0001","00000002",7\r\n'
                b'+CEREG: 2,1,"0001","00000002",7\r\n'
                b'+CREG: 1,"0001","00000002",7\r\n'
            ),
        )

    def test_classify_sms_urc_is_type_only(self):
        # Synthetic inbound URCs: only the fixed tag may ever be returned.
        self.assertEqual(MOD.classify_sms_urc(b'\r\n+CMTI: "ME",1\r\n'), "CMTI")
        self.assertEqual(MOD.classify_sms_urc(b'\r\n+CMTI: "SM",42\r\n'), "CMTI")
        self.assertEqual(MOD.classify_sms_urc(b'\r\n+CMT: "+10000000000",,"260101120000"\r\n'), "CMT")
        self.assertEqual(MOD.classify_sms_urc(b"\r\n+CDS: 1,2,3\r\n"), "CDS")
        self.assertEqual(MOD.classify_sms_urc(b"\r\n+CBM: 1\r\n"), "CBM")
        self.assertIsNone(MOD.classify_sms_urc(b""))
        self.assertIsNone(MOD.classify_sms_urc(b"\r\n+CREG: 1\r\nOK\r\n"))
        self.assertIsNone(MOD.classify_sms_urc(b"\r\nOK\r\n"))
        # A solicited +CMGR/+CMGL response must not be mistaken for a URC.
        self.assertIsNone(MOD.classify_sms_urc(b"\r\n+CMGL: 0,1,,145\r\n"))
        self.assertIsNone(MOD.classify_sms_urc(b"\r\n+CMGR: 0,,25\r\n"))
        # No payload field may leak through the returned value.
        tag = MOD.classify_sms_urc(b'\r\n+CMT: "+10000000000",,"260101120000"\r\n')
        self.assertNotIn("10000000000", tag or "")
        self.assertNotIn("260101120000", tag or "")

    def test_parse_cnmi_mode(self):
        self.assertEqual(MOD.parse_cnmi_mode("\r\n+CNMI: 2, 1, 2, 1, 0\r\n\r\nOK\r\n"), 2)
        self.assertEqual(MOD.parse_cnmi_mode("\r\n+CNMI: 1,2,0,0,0\r\nOK\r\n"), 1)
        self.assertIsNone(MOD.parse_cnmi_mode("\r\nERROR\r\n"))
        self.assertEqual(MOD.SMS_CNMI_INBOUND_MODE, 2)
        self.assertTrue(MOD.SMS_CNMI_INBOUND.startswith("AT+CNMI=2,"))

    def test_normalize_preserves_inbound_sms_urcs(self):
        cmti = b'\r\n+CMTI: "ME",1\r\n'
        self.assertEqual(MOD.normalize_reg_for_mm(cmti), cmti)
        cmt = b'\r\n+CMT: "+10000000000",,"260101120000"\r\n'
        self.assertEqual(MOD.normalize_reg_for_mm(cmt), cmt)
        mixed = b'\r\n+ECPI: 1,130,0,0,0,0,"10000000",129,""\r\n+CMTI: "ME",1\r\nOK\r\n'
        self.assertEqual(MOD.normalize_reg_for_mm(mixed), b'\r\n+CMTI: "ME",1\r\nOK\r\n')

    def test_broadcast_urc_logs_sms_type_without_payload(self):
        daemon = MOD.ModemDaemon()
        daemon.bridge_fds = [7, 8]
        written: list[tuple[int, bytes]] = []

        with (
            mock.patch.object(daemon, "_write_bridge", side_effect=lambda i, d: written.append((i, d))),
            mock.patch.object(MOD, "log") as m_log,
        ):
            daemon._broadcast_urc(b'\r\n+CMTI: "ME",1\r\n')
            daemon._broadcast_urc(b'\r\n+CMT: "+10000000000",,"260101120000"\r\n')

        self.assertEqual(daemon.sms_urc_count, 2)
        self.assertEqual([i for i, _ in written], [0, 1, 0, 1])
        self.assertEqual(written[0][1], b'\r\n+CMTI: "ME",1\r\n')
        self.assertEqual(written[2][1], b'\r\n+CMT: "+10000000000",,"260101120000"\r\n')

        logs = [c.args[0] for c in m_log.call_args_list]
        self.assertEqual(len(logs), 2)
        self.assertIn("+CMTI", logs[0])
        self.assertIn("+CMT", logs[1])
        for line in logs:
            self.assertNotIn("10000000000", line)
            self.assertNotIn("260101120000", line)
            self.assertNotIn('"ME"', line)
            self.assertNotIn("1\r\n", line)

        # Non-SMS URCs are broadcast but never counted or logged as SMS.
        written.clear()
        with (
            mock.patch.object(daemon, "_write_bridge", side_effect=lambda i, d: written.append((i, d))),
            mock.patch.object(MOD, "log") as m_log2,
        ):
            daemon._broadcast_urc(b"\r\n+CREG: 1\r\n")
        self.assertEqual(daemon.sms_urc_count, 2)
        self.assertEqual([i for i, _ in written], [0, 1])
        self.assertEqual(m_log2.call_args_list, [])

    def test_on_dlci_data_forwards_sms_urc_during_inflight(self):
        daemon = MOD.ModemDaemon()
        daemon.bridge_fds = [7, 8]
        daemon.active_at_dlci = MOD.CMUX_SIM1_AT_DLCI
        daemon.active_urc_dlci = MOD.CMUX_SIM1_URC_DLCI
        seen: list[bytes] = []
        daemon.inflight = {
            "source": "bridge0",
            "dlci": daemon.active_at_dlci,
            "buf": bytearray(b"\r\nOK\r\n"),
            "await_prompt": False,
            "in_sms_body": False,
            "deadline": 1e9,
            "cb": seen.append,
        }
        written: list[tuple[int, bytes]] = []

        with (
            mock.patch.object(daemon, "_write_bridge", side_effect=lambda i, d: written.append((i, d))),
            mock.patch.object(MOD, "log"),
        ):
            # URC arriving on the AT DLCI while a command is in flight.
            daemon._on_dlci_data(daemon.active_at_dlci, b'\r\n+CMTI: "ME",1\r\n')

        self.assertEqual([i for i, _ in written], [0, 1])
        self.assertEqual(written[0][1], b'\r\n+CMTI: "ME",1\r\n')
        self.assertEqual(daemon.sms_urc_count, 1)
        # The in-flight response buffer and callback are untouched.
        self.assertIsNotNone(daemon.inflight)
        self.assertEqual(bytes(daemon.inflight["buf"]), b"\r\nOK\r\n")
        self.assertEqual(seen, [])

        # URC on the dedicated URC DLCI still broadcasts to both bridge fds.
        written.clear()
        with (
            mock.patch.object(daemon, "_write_bridge", side_effect=lambda i, d: written.append((i, d))),
            mock.patch.object(MOD, "log"),
        ):
            daemon._on_dlci_data(daemon.active_urc_dlci, b'\r\n+CMT: "+10000000000",,"260101120000"\r\n')
        self.assertEqual([i for i, _ in written], [0, 1])
        self.assertEqual(daemon.sms_urc_count, 2)

    def test_should_intercept_cnmi_write_only(self):
        # ModemManager must not be able to disable the inbound +CMTI indication.
        self.assertEqual(MOD.should_intercept_mm_cmd("AT+CNMI=1,2,0,0,0", True), b"\r\nOK\r\n")
        self.assertEqual(MOD.should_intercept_mm_cmd("AT+CNMI=0,0,0,0,0", False), b"\r\nOK\r\n")
        self.assertEqual(MOD.should_intercept_mm_cmd("at+cnmi=3,0,0,0,0", True), b"\r\nOK\r\n")
        # Reads still reach the modem so ModemManager can parse capabilities.
        self.assertIsNone(MOD.should_intercept_mm_cmd("AT+CNMI?", True))
        self.assertIsNone(MOD.should_intercept_mm_cmd("AT+CNMI=?", True))

    def test_sms_helpers_normalize_and_privacy(self):
        self.assertEqual(MOD.parse_cnmi_params("\r\n+CNMI: 2, 1, 2, 1, 0\r\nOK\r\n"), (2, 1, 2, 1, 0))
        self.assertIsNone(MOD.parse_cnmi_params("\r\nERROR\r\n"))
        self.assertEqual(MOD.parse_csms_service("\r\n+CSMS: 1, 1, 1, 1\r\nOK\r\n"), 1)
        self.assertEqual(MOD.parse_csms_service("\r\n+CSMS: 0, 1, 1, 0\r\nOK\r\n"), 0)
        self.assertEqual(MOD.parse_cmti_location(b'\r\n+CMTI: "ME",3\r\n'), ("ME", 3))
        self.assertEqual(MOD.parse_cmti_location(b'\r\n+CMTI: "SM_P", 7\r\n'), ("SM", 7))
        self.assertIsNone(MOD.parse_cmti_location(b"\r\n+CREG: 1\r\n"))
        self.assertEqual(MOD.parse_cmgr_or_cmgl_index("AT+CMGR=4"), 4)
        self.assertIsNone(MOD.parse_cmgr_or_cmgl_index("AT+CMGL=4"))

        # Vendor *_P storage names are normalized on +CMTI for ModemManager.
        self.assertEqual(
            MOD.normalize_reg_for_mm(b'\r\n+CMTI: "ME_P", 5\r\n'),
            b'\r\n+CMTI: "ME",5\r\n',
        )
        self.assertEqual(
            MOD.normalize_reg_for_mm(b'\r\n+CMTI: "SM_P",2\r\n'),
            b'\r\n+CMTI: "SM",2\r\n',
        )

        # Count/length extractor never returns message content or numbers.
        cmgr_resp = "\r\n+CMGR: 0,,24\r\n07910000000000F0040B911000000000F0\r\n\r\nOK\r\n"
        self.assertEqual(MOD.count_sms_list_entries(cmgr_resp, "CMGR"), (1, 34, None))
        cmgl_resp = "\r\n+CMGL: 2,0,,24\r\n0791ABCDEF\r\n+CMGL: 5,1,,24\r\n0791123456\r\nOK\r\n"
        self.assertEqual(MOD.count_sms_list_entries(cmgl_resp, "CMGL"), (2, 20, 2))
        self.assertEqual(MOD.count_sms_list_entries("\r\nOK\r\n", "CMGL"), (0, 0, None))

    def test_split_sms_urc_mixed_and_multiline_cmt(self):
        # Mixed +CMTI + OK in one UIH frame during an in-flight command.
        events, rest, pending = MOD.split_sms_urc_data(b'\r\n+CMTI: "ME",1\r\n\r\nOK\r\n')
        self.assertEqual(events, [("CMTI", b'\r\n+CMTI: "ME",1\r\n', True)])
        self.assertEqual(rest, b"\r\nOK\r\n")
        self.assertIsNone(pending)

        # Complete +CMT header + PDU in one frame.
        cmt_full = b'\r\n+CMT: "",24\r\n07910000000000F0\r\n\r\nOK\r\n'
        events, rest, pending = MOD.split_sms_urc_data(cmt_full)
        self.assertEqual(events, [("CMT", b'\r\n+CMT: "",24\r\n07910000000000F0\r\n', True)])
        self.assertEqual(rest, b"\r\nOK\r\n")
        self.assertIsNone(pending)

        # Split +CMT header followed by PDU + OK in the next frame.
        events1, rest1, pending1 = MOD.split_sms_urc_data(b'\r\n+CMT: "",24\r\n')
        self.assertEqual(events1, [("CMT", b'\r\n+CMT: "",24\r\n', True)])
        self.assertEqual(rest1, b"")
        self.assertEqual(pending1, "CMT")

        events2, rest2, pending2 = MOD.split_sms_urc_data(b"07910000000000F0\r\nOK\r\n", pending1)
        self.assertEqual(events2, [("CMT", b"07910000000000F0\r\n", False)])
        self.assertEqual(rest2, b"OK\r\n")
        self.assertIsNone(pending2)

        # Solicited +CMGR/+CMGL responses stay untouched in non_urc bytes.
        cmgr = b"\r\n+CMGR: 0,,24\r\n07910000000000F0\r\nOK\r\n"
        events3, rest3, pending3 = MOD.split_sms_urc_data(cmgr)
        self.assertEqual(events3, [])
        self.assertEqual(rest3, cmgr)
        self.assertIsNone(pending3)

        # Truncated +CMT does not swallow a terminal OK response.
        events4, rest4, pending4 = MOD.split_sms_urc_data(b"OK\r\n", "CMT")
        self.assertEqual(events4, [])
        self.assertEqual(rest4, b"OK\r\n")
        self.assertIsNone(pending4)

    def test_on_dlci_data_mixed_cmti_and_split_cmt_ack(self):
        daemon = MOD.ModemDaemon()
        daemon.bridge_fds = [7, 8]
        daemon.modem_fd = 9
        daemon.active_at_dlci = MOD.CMUX_SIM1_AT_DLCI
        daemon.active_urc_dlci = MOD.CMUX_SIM1_URC_DLCI
        daemon.sms_csms_service = 1
        seen: list[bytes] = []
        sent_at: list[tuple[int, bytes]] = []
        written: list[tuple[int, bytes]] = []
        logs: list[str] = []
        daemon.inflight = {
            "source": "bridge0",
            "dlci": daemon.active_at_dlci,
            "buf": bytearray(),
            "await_prompt": False,
            "in_sms_body": False,
            "deadline": 1e9,
            "cb": seen.append,
        }

        with (
            mock.patch.object(daemon, "_write_bridge", side_effect=lambda i, d: written.append((i, d))),
            mock.patch.object(daemon, "_send_uih", side_effect=lambda dl, p: (sent_at.append((dl, p)), True)[1]),
            mock.patch.object(MOD, "log", side_effect=logs.append),
        ):
            # Mixed +CMTI + OK completes the in-flight command AND forwards +CMTI.
            daemon._on_dlci_data(daemon.active_at_dlci, b'\r\n+CMTI: "ME",2\r\n\r\nOK\r\n')
            self.assertIsNone(daemon.inflight)
            self.assertEqual(seen, [b"\r\nOK\r\n"])
            self.assertEqual([i for i, _ in written], [0, 1])
            self.assertEqual(written[0][1], b'\r\n+CMTI: "ME",2\r\n')
            self.assertEqual(daemon.sms_cmti_count, 1)
            # +CMTI does not trigger AT+CNMA (already stored/acked by MT).
            daemon._process_pending_sms()
            self.assertEqual(sent_at, [])

            # Direct-delivery split +CMT forwards both frames, counts once, and sends AT+CNMA.
            written.clear()
            daemon.inflight = {
                "source": "bridge0",
                "dlci": daemon.active_at_dlci,
                "buf": bytearray(),
                "await_prompt": False,
                "in_sms_body": False,
                "deadline": 1e9,
                "cb": seen.append,
            }
            daemon._on_dlci_data(daemon.active_at_dlci, b'\r\n+CMT: "",24\r\n')
            self.assertEqual(daemon._sms_pending_pdu_tag.get(daemon.active_at_dlci), "CMT")
            self.assertEqual(daemon.sms_cmt_count, 1)
            self.assertEqual(daemon._sms_pending_ack_count, 0)
            daemon._on_dlci_data(daemon.active_at_dlci, b"07910000000000F0\r\n")
            self.assertNotIn(daemon.active_at_dlci, daemon._sms_pending_pdu_tag)
            self.assertEqual(daemon.sms_cmt_count, 1)
            self.assertEqual(daemon.sms_urc_count, 2)
            self.assertEqual(daemon._sms_pending_ack_count, 1)
            self.assertEqual(len(written), 4)
            # Finish in-flight so _process_pending_sms can issue AT+CNMA.
            daemon._on_dlci_data(daemon.active_at_dlci, b"OK\r\n")
            self.assertIsNone(daemon.inflight)
            daemon._process_pending_sms()
            self.assertEqual(sent_at, [(daemon.active_at_dlci, b"AT+CNMA\r")])
            daemon._on_dlci_data(daemon.active_at_dlci, b"\r\nOK\r\n")
            self.assertEqual(daemon.sms_ack_count, 1)

        # Privacy check: no PDU, storage name or index appears in logs.
        for line in logs:
            self.assertNotIn("07910000000000F0", line)
            self.assertNotIn('"ME"', line)
            self.assertNotIn(",2", line)

    def test_cmti_mm_fetch_cancels_fallback_and_fallback_retrieves_cmgr_cmgl(self):
        daemon = MOD.ModemDaemon()
        daemon.bridge_fds = [7, 8]
        daemon.modem_fd = 9
        daemon.active_at_dlci = MOD.CMUX_SIM1_AT_DLCI
        sent_at: list[bytes] = []
        written: list[tuple[int, bytes]] = []
        logs: list[str] = []

        # Case 1: MM sends AT+CMGR=3 promptly -> fallback cancelled, no duplicate AT+CMGR.
        with (
            mock.patch.object(daemon, "_write_bridge", side_effect=lambda i, d: written.append((i, d))),
            mock.patch.object(daemon, "_send_uih", side_effect=lambda _dl, p: (sent_at.append(p), True)[1]),
            mock.patch.object(MOD, "log", side_effect=logs.append),
        ):
            daemon._broadcast_urc(b'\r\n+CMTI: "ME",3\r\n')
            self.assertEqual(len(daemon._sms_pending_cmti), 1)
            daemon._mark_mm_sms_fetch("AT+CMGR=3")
            self.assertEqual(daemon._sms_pending_cmti, [])
            self.assertEqual(daemon.sms_mm_fetch_count, 1)
            daemon._process_pending_sms()
            self.assertEqual(sent_at, [])

            # Case 2: MM misses +CMTI on SM -> switch CPMS, CMGR fails, CMGL finds msg, resurfaces, restores ME.
            written.clear()
            with mock.patch.object(MOD.time, "monotonic", return_value=10.0):
                daemon._broadcast_urc(b'\r\n+CMTI: "SM_P",4\r\n')
            with mock.patch.object(MOD.time, "monotonic", return_value=10.0 + MOD.SMS_MM_FETCH_GRACE_S + 0.1):
                daemon._process_pending_sms()
                self.assertEqual(sent_at[-1], b'AT+CPMS="SM"\r')
                daemon._on_dlci_data(daemon.active_at_dlci, b'\r\n+CPMS: 1,10\r\nOK\r\n')
                self.assertEqual(sent_at[-1], b"AT+CMGR=4\r")
                daemon._on_dlci_data(daemon.active_at_dlci, b"\r\n+CMS ERROR: 321\r\n")
                self.assertEqual(sent_at[-1], b"AT+CMGL=4\r")
                daemon._on_dlci_data(daemon.active_at_dlci, b"\r\n+CMGL: 9,0,,24\r\n0791DEADBEEF\r\nOK\r\n")
                self.assertEqual(sent_at[-1], b'AT+CPMS="ME"\r')
                daemon._on_dlci_data(daemon.active_at_dlci, b'\r\n+CPMS: 0,50\r\nOK\r\n')

            self.assertEqual(daemon.sms_cmgr_count, 1)
            self.assertEqual(daemon.sms_cmgl_count, 1)
            # Re-surfaced with normalized storage and real index from CMGL to both bridges.
            self.assertIn((0, b'\r\n+CMTI: "SM",9\r\n'), written)
            self.assertIn((1, b'\r\n+CMTI: "SM",9\r\n'), written)
            # Privacy check: PDU, storage name and indices never hit logs.
            for line in logs:
                self.assertNotIn("0791DEADBEEF", line)
                self.assertNotIn('"SM"', line)
                self.assertNotIn("SM_P", line)
                self.assertNotIn("=9", line)
                self.assertNotIn("=4", line)

    def test_dispatcher_hook_template(self):
        disp = (REPO_ROOT / "Documentation" / "kingkong-11" / "90-kingkong11-wwan0").read_text(encoding="utf-8")
        self.assertIn("/run/kingkong-11-modem/dns.list", disp)
        self.assertIn("dev wwan0", disp)
        self.assertIn("/etc/resolv.conf", disp)
        self.assertNotIn("apn", disp.lower())

    def test_unit_udev_and_bridge_templates(self):
        parsed = _parse_systemd_unit(UNIT_PATH)
        self.assertEqual(
            _unit_tokens(parsed, "Unit", "After"),
            ["local-fs.target", "systemd-udevd.service", "NetworkManager.service", "ModemManager.service"],
        )
        self.assertEqual(
            _unit_tokens(parsed, "Unit", "Wants"),
            ["NetworkManager.service", "ModemManager.service", "kingkong-11-speech.service"],
        )
        self.assertNotIn("kingkong-11-speech.service", _unit_tokens(parsed, "Unit", "After"))
        self.assertEqual(parsed["Unit"]["StartLimitIntervalSec"], ["300"])
        self.assertEqual(parsed["Unit"]["StartLimitBurst"], ["3"])
        self.assertEqual(parsed["Service"]["ExecStart"], ["/usr/local/sbin/kingkong-11-modem"])
        self.assertEqual(parsed["Service"]["Restart"], ["on-failure"])
        self.assertEqual(parsed["Service"]["RestartSec"], ["30"])
        self.assertEqual(parsed["Service"]["RestartSteps"], ["3"])
        self.assertEqual(parsed["Service"]["RestartMaxDelaySec"], ["120"])
        self.assertEqual(parsed["Service"]["TimeoutStopSec"], ["30"])
        self.assertEqual(parsed["Install"]["WantedBy"], ["multi-user.target"])

        speech = _parse_systemd_unit(SPEECH_UNIT_PATH)
        self.assertIn("kingkong-11-modem.service", _unit_tokens(speech, "Unit", "BindsTo"))
        self.assertIn("kingkong-11-modem.service", _unit_tokens(speech, "Unit", "PartOf"))
        self.assertIn("kingkong-11-modem.service", _unit_tokens(speech, "Unit", "After"))
        self.assertNotIn("kingkong-11-modem.service", _unit_tokens(speech, "Unit", "Before"))

        udev = UDEV_PATH.read_text(encoding="utf-8")
        self.assertIn('KERNEL=="wwan0at0|wwan0mipc0", ENV{ID_MM_DEVICE_IGNORE}="1"', udev)
        self.assertIn('SUBSYSTEM=="net", KERNEL=="wwan0", GOTO="mm_kk11_port"', udev)
        self.assertIn('SUBSYSTEM=="tty", KERNEL=="ttyMTMD0|ttyMTMD1", GOTO="mm_kk11_port"', udev)
        self.assertIn('LABEL="mm_kk11_port"', udev)
        self.assertIn(
            'TEST!="/run/kingkong-11-modem/mm-ready", ENV{ID_MM_DEVICE_IGNORE}="1", GOTO="mm_kk11_end"',
            udev,
        )
        self.assertIn('ENV{ID_MM_DEVICE_IGNORE}=""', udev)
        self.assertLess(udev.index('TEST!="/run/kingkong-11-modem/mm-ready"'), udev.index('ID_MM_ERICSSON_MBM}="1"'))
        self.assertIn('KERNEL=="wwan0", ENV{ID_MM_CANDIDATE}="1"', udev)
        self.assertIn('ID_MM_ERICSSON_MBM}="1"', udev)
        self.assertIn('KERNEL=="ttyMTMD0"', udev)
        self.assertIn('ID_MM_PORT_TYPE_AT_PRIMARY}="1"', udev)
        self.assertIn('KERNEL=="ttyMTMD1"', udev)
        self.assertIn('ID_MM_PORT_TYPE_AT_SECONDARY}="1"', udev)

        bridge = BRIDGE_C_PATH.read_text(encoding="utf-8")
        self.assertIn("platform_device_register_simple", bridge)
        self.assertIn("tty_port_register_device", bridge)
        self.assertIn("misc_register", bridge)
        self.assertIn("0600", bridge)

    def test_mm_ready_gate_and_udev_ordering(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            ready = root / "run" / "mm-ready"
            wwan_sys = root / "wwan0"
            tty0_sys = root / "ttyMTMD0"
            tty1_sys = root / "ttyMTMD1"
            for p in (wwan_sys, tty0_sys, tty1_sys):
                p.mkdir()

            events: list[tuple[list[str], bool]] = []

            def fake_cmd(argv, _timeout):
                events.append((list(argv[1:]), ready.exists()))
                return subprocess.CompletedProcess(list(argv), 0, "", "")

            # Cold boot: settle first while mm-ready absent, then create mm-ready,
            # then single add burst covering all 3 ports, then settle.
            ports = MOD.notify_udev_mm_ports(
                wwan_sys=wwan_sys,
                tty_sys_paths=[tty0_sys, tty1_sys],
                ready_path=ready,
                had_stale_ready=False,
                loaded_bridge_now=True,
                cmd_fn=fake_cmd,
            )
            expected_ports = [str(tty0_sys), str(tty1_sys), str(wwan_sys)]
            self.assertEqual(ports, expected_ports)
            self.assertTrue(ready.exists())
            self.assertEqual(
                events,
                [
                    (["settle", "--timeout=5"], False),
                    (["trigger", "--action=add", *expected_ports], True),
                    (["settle", "--timeout=5"], True),
                ],
            )

            # Restart / stale marker: remove all 3 + settle before flipping mm-ready + add.
            events.clear()
            MOD.withdraw_udev_mm_ports(
                wwan_sys=wwan_sys,
                tty_sys_paths=[tty0_sys, tty1_sys],
                ready_path=ready,
                cmd_fn=fake_cmd,
            )
            self.assertFalse(ready.exists())
            self.assertEqual(
                events,
                [
                    (["trigger", "--action=remove", *expected_ports], False),
                    (["settle", "--timeout=5"], False),
                ],
            )

            events.clear()
            MOD.notify_udev_mm_ports(
                wwan_sys=wwan_sys,
                tty_sys_paths=[tty0_sys, tty1_sys],
                ready_path=ready,
                had_stale_ready=False,
                loaded_bridge_now=False,
                cmd_fn=fake_cmd,
            )
            self.assertEqual(
                events,
                [
                    (["settle", "--timeout=5"], False),
                    (["trigger", "--action=remove", *expected_ports], False),
                    (["settle", "--timeout=5"], False),
                    (["trigger", "--action=add", *expected_ports], True),
                    (["settle", "--timeout=5"], True),
                ],
            )

            # Stale mm-ready marker forces remove+settle even when bridge loaded now.
            events.clear()
            ready.write_bytes(b"1\n")
            MOD.notify_udev_mm_ports(
                wwan_sys=wwan_sys,
                tty_sys_paths=[tty0_sys, tty1_sys],
                ready_path=ready,
                had_stale_ready=True,
                loaded_bridge_now=True,
                cmd_fn=fake_cmd,
            )
            self.assertEqual(
                events,
                [
                    (["settle", "--timeout=5"], True),
                    (["trigger", "--action=remove", *expected_ports], True),
                    (["settle", "--timeout=5"], True),
                    (["trigger", "--action=add", *expected_ports], True),
                    (["settle", "--timeout=5"], True),
                ],
            )

            def fail_add(argv, _timeout):
                rc = 1 if "--action=add" in argv else 0
                return subprocess.CompletedProcess(list(argv), rc, "", "boom")

            with self.assertRaises(RuntimeError):
                MOD.notify_udev_mm_ports(
                    wwan_sys=wwan_sys,
                    tty_sys_paths=[tty0_sys, tty1_sys],
                    ready_path=ready,
                    cmd_fn=fail_add,
                )

            # Withdraw with no existing ports clears mm-ready without invoking udevadm.
            events.clear()
            missing = root / "missing"
            self.assertEqual(
                MOD.withdraw_udev_mm_ports(
                    wwan_sys=missing,
                    tty_sys_paths=[missing],
                    ready_path=ready,
                    cmd_fn=fake_cmd,
                ),
                [],
            )
            self.assertFalse(ready.exists())
            self.assertEqual(events, [])

    def test_open_bridges_requires_all_ports_and_shutdown_withdraws(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            dev_dir = root / "dev"
            net_dir = root / "sys" / "class" / "net"
            tty_dir = root / "sys" / "class" / "tty"
            for d in (dev_dir, net_dir, tty_dir):
                d.mkdir(parents=True)
            bridge0 = dev_dir / "mtk-at-bridge0"
            bridge1 = dev_dir / "mtk-at-bridge1"
            tty0 = dev_dir / "ttyMTMD0"
            tty1 = dev_dir / "ttyMTMD1"
            for p in (bridge0, bridge1, tty0, tty1):
                p.touch()
            (tty_dir / "ttyMTMD0").mkdir()
            (tty_dir / "ttyMTMD1").mkdir()

            def fake_path(arg):
                if arg == "/sys/class/net":
                    return net_dir
                if arg == "/sys/class/tty":
                    return tty_dir
                return Path(arg)

            daemon = MOD.ModemDaemon(bridge_devs=(bridge0, bridge1), tty_devs=(tty0, tty1))
            daemon._had_stale_mm_ready = True
            clock = [0.0]

            def fake_monotonic():
                return clock[0]

            def fake_sleep(dt):
                clock[0] += dt + 5.0

            # Missing wwan0: fail loudly before opening bridge fds or notifying MM.
            with (
                mock.patch.object(MOD, "Path", side_effect=fake_path),
                mock.patch.object(MOD, "load_single_module", return_value=True),
                mock.patch.object(MOD.time, "monotonic", side_effect=fake_monotonic),
                mock.patch.object(MOD.time, "sleep", side_effect=fake_sleep),
                mock.patch.object(MOD.os, "open") as m_open,
                mock.patch.object(MOD, "notify_udev_mm_ports") as m_notify,
            ):
                with self.assertRaisesRegex(RuntimeError, "wwan0"):
                    daemon._open_bridges_and_notify_mm()
                m_open.assert_not_called()
                m_notify.assert_not_called()
                self.assertFalse(daemon._mm_ports_exposed)

            # Once all 3 ports exist: open bridge fds FIRST, then notify udev with all 3.
            (net_dir / "wwan0").mkdir()
            order: list[str] = []

            def fake_open(path, _flags):
                order.append(f"open:{Path(path).name}")
                return 100 + len(order)

            def fake_notify(**kwargs):
                order.append("notify")
                self.assertEqual(kwargs["wwan_sys"], net_dir / "wwan0")
                self.assertEqual(kwargs["tty_sys_paths"], [tty_dir / "ttyMTMD0", tty_dir / "ttyMTMD1"])
                self.assertTrue(kwargs["had_stale_ready"])
                self.assertFalse(kwargs["loaded_bridge_now"])
                return [str(tty_dir / "ttyMTMD0"), str(tty_dir / "ttyMTMD1"), str(net_dir / "wwan0")]

            with (
                mock.patch.object(MOD, "Path", side_effect=fake_path),
                mock.patch.object(MOD, "load_single_module", return_value=False),
                mock.patch.object(MOD.os, "open", side_effect=fake_open),
                mock.patch.object(MOD, "notify_udev_mm_ports", side_effect=fake_notify),
            ):
                daemon._open_bridges_and_notify_mm()

            self.assertEqual(order, ["open:mtk-at-bridge0", "open:mtk-at-bridge1", "notify"])
            self.assertTrue(daemon._mm_ports_exposed)

            # Shutdown withdraws MM ports BEFORE closing bridge fds or unloading MD1.
            sd_order: list[str] = []
            with (
                mock.patch.object(MOD, "Path", side_effect=fake_path),
                mock.patch.object(daemon, "_teardown_nm_connection", side_effect=lambda: sd_order.append("teardown")),
                mock.patch.object(MOD, "withdraw_udev_mm_ports", side_effect=lambda **kw: sd_order.append("withdraw")),
                mock.patch.object(MOD.os, "close", side_effect=lambda fd: sd_order.append(f"close:{fd}")),
                mock.patch.object(MOD.time, "sleep"),
                mock.patch.object(MOD, "unload_md1_boot", side_effect=lambda: sd_order.append("unload")),
            ):
                daemon.shutdown()

            self.assertEqual(sd_order, ["teardown", "withdraw", "close:101", "close:102", "unload"])
            self.assertFalse(daemon._mm_ports_exposed)

    def test_nm_ownership_mbm_lifecycle_and_takeover_alarm(self):
        self.assertFalse(MOD.build_parser().parse_args([]).legacy_fallback)
        self.assertTrue(MOD.build_parser().parse_args(["--legacy-fallback"]).legacy_fallback)

        daemon = MOD.ModemDaemon()
        daemon.pdp_active = True
        daemon.pdp_ipv4 = "10.20.30.40"
        daemon.pdp_dns_v4 = []
        written: list[tuple[int, bytes]] = []
        cmds: list[list[str]] = []

        def fake_write(idx, data):
            written.append((idx, data))

        def fake_at(_dlci, cmd, _timeout=2.0):
            if cmd.startswith("AT+CGPADDR="):
                return '+CGPADDR: 1,"10.20.30.40"\r\nOK\r\n'
            if cmd.startswith("AT+EPDN="):
                return '+EPDN: 1,"addr","10.20.30.40","10.0.0.1","10.0.0.2"\r\nOK\r\n'
            if cmd.startswith("AT+CGCONTRDP="):
                return '+CGCONTRDP: 1,5,"x","10.20.30.40",,10.0.0.1,10.0.0.2\r\nOK\r\n'
            return "OK\r\n"

        def fake_run(argv, _timeout):
            cmds.append(list(argv[1:]))
            return subprocess.CompletedProcess(list(argv), 0, "", "")

        with (
            mock.patch.object(daemon, "_write_bridge", side_effect=fake_write),
            mock.patch.object(daemon, "_exec_at_sync", side_effect=fake_at),
            mock.patch.object(MOD, "run_cmd", side_effect=fake_run),
            mock.patch.object(MOD, "DNS_LIST_PATH", Path("/tmp/nonexistent-kk11-dns-test")),
        ):
            # Pre-warmed PDP before NM connects reports *ENAP: 0.
            self.assertTrue(daemon._handle_mbm_cmd(0, "AT*ENAP?"))
            self.assertEqual(written[-1], (0, b"\r\n*ENAP: 0\r\n\r\nOK\r\n"))

            # Takeover alarm fires once after NM_TAKEOVER_TIMEOUT_S.
            daemon._mm_exposed_at = 100.0
            daemon.last_health_t = 0.0
            with (
                mock.patch.object(MOD.time, "monotonic", return_value=100.0 + MOD.NM_TAKEOVER_TIMEOUT_S + 1.0),
                mock.patch.object(MOD, "log") as m_log,
            ):
                daemon._periodic_health_check()
                daemon.last_health_t = 0.0
                daemon._periodic_health_check()
            self.assertTrue(daemon.nm_takeover_error)
            err_logs = [c.args[0] for c in m_log.call_args_list if "ERROR:" in c.args[0]]
            self.assertEqual(len(err_logs), 1)

            # AT*ENAP=1 refreshes empty DNS, flushes wwan0, clears alarm, sets *ENAP: 1.
            self.assertTrue(daemon._handle_mbm_cmd(0, "AT*ENAP=1,1"))
            self.assertTrue(daemon.mbm_enap_active)
            self.assertTrue(daemon.nm_connected)
            self.assertFalse(daemon.nm_takeover_error)
            self.assertEqual(daemon.pdp_dns_v4, ["10.0.0.1", "10.0.0.2"])
            self.assertIn(["route", "del", "default", "dev", "wwan0", "metric", "700"], cmds)
            self.assertIn(["addr", "flush", "dev", "wwan0"], cmds)
            self.assertIn(["link", "set", "wwan0", "mtu", "1400", "up"], cmds)
            self.assertEqual(written[-1], (0, b"\r\nOK\r\n"))

            self.assertTrue(daemon._handle_mbm_cmd(0, "AT*ENAP?"))
            self.assertEqual(written[-1], (0, b"\r\n*ENAP: 1\r\n\r\nOK\r\n"))

            self.assertTrue(daemon._handle_mbm_cmd(0, "AT*E2IPCFG?"))
            self.assertEqual(
                written[-1],
                (0, b'\r\n*E2IPCFG: (1,"10.20.30.40"),(2,"10.20.30.40"),(3,"10.0.0.1"),(3,"10.0.0.2")\r\n\r\nOK\r\n'),
            )

            # _emit_e2nap_disconnected notifies MM and resets takeover window.
            daemon.bridge_fds = [99]
            with mock.patch.object(MOD.time, "monotonic", return_value=500.0):
                daemon._emit_e2nap_disconnected()
            self.assertFalse(daemon.mbm_enap_active)
            self.assertFalse(daemon.nm_connected)
            self.assertEqual(daemon._mm_exposed_at, 500.0)
            self.assertEqual(written[-1], (0, b"\r\n*E2NAP: 0\r\n"))
            daemon.bridge_fds = []

            # AT*ENAP=0 after active session deactivates PDP cleanly and tears down wwan0.
            daemon.mbm_enap_active = True
            with mock.patch.object(daemon, "_teardown_nm_connection") as m_td:
                self.assertTrue(daemon._handle_mbm_cmd(0, "AT*ENAP=0"))
                m_td.assert_called_once()
            self.assertFalse(daemon.mbm_enap_active)
            self.assertTrue(daemon.data_user_disabled)
            self.assertFalse(daemon.pdp_active)
            self.assertIsNone(daemon.pdp_ipv4)
            self.assertEqual(daemon.pdp_dns_v4, [])
            self.assertEqual(written[-1], (0, b"\r\nOK\r\n"))

        # _activate_pdp_and_nm(apply_ip=False) prefers "IP" for IPV4V6 APNs,
        # falls back to "IPV4V6" if rejected, and never applies legacy routes.
        d2 = MOD.ModemDaemon()
        tried_protos: list[str] = []

        def fake_at_pdp(_dlci, cmd, _timeout=2.0):
            if cmd.startswith("AT+EAPNACT=1,"):
                proto = cmd.split(",")[2].strip('"')
                tried_protos.append(proto)
                return "ERROR\r\n" if proto == "IP" else "+EAPNACT: 1\r\nOK\r\n"
            if cmd.startswith("AT+CGACT=1,1"):
                return "ERROR\r\n"
            if cmd.startswith("AT+EPDN="):
                return '+EPDN: 1,"addr","10.20.30.40","10.0.0.1","10.0.0.2"\r\nOK\r\n'
            if cmd.startswith("AT+CGPADDR="):
                return '+CGPADDR: 1,"10.20.30.40"\r\nOK\r\n'
            if cmd.startswith("AT+CGCONTRDP="):
                return "OK\r\n"
            return "OK\r\n"

        with (
            mock.patch.object(d2, "_refresh_reg_state", return_value=True),
            mock.patch.object(d2, "_resolve_apn_in_ram", return_value=("net.test", "IPV4V6")),
            mock.patch.object(d2, "_exec_at_sync", side_effect=fake_at_pdp),
            mock.patch.object(d2, "_apply_nm_connection") as m_apply,
            mock.patch.object(MOD, "run_cmd", side_effect=fake_run),
            mock.patch.object(MOD.time, "sleep"),
        ):
            self.assertTrue(d2._activate_pdp_and_nm(apply_ip=False))
            m_apply.assert_not_called()
        self.assertEqual(tried_protos, ["IP", "IPV4V6"])
        self.assertTrue(d2.pdp_active)
        self.assertFalse(d2.nm_connected)

        # LTE/5G EN-DC initial attach activates cid=0 via +CGEV: ME PDN ACT 0.
        self.assertEqual(MOD.parse_eapnact_aid("+CGEV: ME PDN ACT 0\r\nOK\r\n"), 0)
        self.assertEqual(MOD.parse_eapnact_aid("+EAPNACT: 2\r\nOK\r\n"), 2)
        d3 = MOD.ModemDaemon()
        ifst_aids: list[str] = []

        def fake_at_lte(_dlci, cmd, _timeout=2.0):
            if cmd.startswith("AT+EAPNACT=1,"):
                return "+CGEV: ME PDN ACT 0\r\nOK\r\n"
            if cmd.startswith("AT+EPDN=") and '"ifst",16' in cmd:
                ifst_aids.append(cmd.split("=", 1)[1].split(",", 1)[0])
                return '+EPDN: 0,"new",1,100,1500,1,"x"\r\nOK\r\n'
            if cmd == "AT+CGPADDR=0":
                return '+CGPADDR: 0,"10.20.30.40"\r\nOK\r\n'
            if cmd == "AT+CGCONTRDP=0":
                return '+CGCONTRDP: 0,5,"x","10.20.30.40",,10.0.0.1,10.0.0.2\r\nOK\r\n'
            return "OK\r\n"

        with (
            mock.patch.object(d3, "_refresh_reg_state", return_value=True),
            mock.patch.object(d3, "_resolve_apn_in_ram", return_value=("net.test", "IPV4V6")),
            mock.patch.object(d3, "_exec_at_sync", side_effect=fake_at_lte),
            mock.patch.object(MOD, "run_cmd", side_effect=fake_run),
            mock.patch.object(MOD.time, "sleep"),
        ):
            self.assertTrue(d3._activate_pdp_and_nm(apply_ip=False))
        self.assertEqual(d3.pdp_aid, 0)
        self.assertEqual(d3.pdp_trans_id, 100)
        self.assertEqual(d3.pdp_if_id, 0)
        self.assertEqual(ifst_aids, ["0"])
        self.assertEqual(d3.pdp_dns_v4, ["10.0.0.1", "10.0.0.2"])

        # Fallback to aid=0 when EAPNACT echoes plain OK with no +CGEV line.
        d4 = MOD.ModemDaemon()
        ifst_aids4: list[str] = []

        def fake_at_lte_fb(_dlci, cmd, _timeout=2.0):
            if cmd.startswith("AT+EAPNACT=1,"):
                return "OK\r\n"
            if cmd.startswith("AT+EPDN=") and '"ifst",16' in cmd:
                ifst_aids4.append(cmd.split("=", 1)[1].split(",", 1)[0])
                return "OK\r\n"
            if cmd == "AT+CGPADDR=0":
                return '+CGPADDR: 0,"10.20.30.40"\r\nOK\r\n'
            if cmd == "AT+CGCONTRDP=0":
                return '+CGCONTRDP: 0,5,"x","10.20.30.40",,10.0.0.1\r\nOK\r\n'
            return "OK\r\n"

        with (
            mock.patch.object(d4, "_refresh_reg_state", return_value=True),
            mock.patch.object(d4, "_resolve_apn_in_ram", return_value=("net.test", "IP")),
            mock.patch.object(d4, "_exec_at_sync", side_effect=fake_at_lte_fb),
            mock.patch.object(MOD, "run_cmd", side_effect=fake_run),
            mock.patch.object(MOD.time, "sleep"),
        ):
            self.assertTrue(d4._activate_pdp_and_nm(apply_ip=False))
        self.assertEqual(d4.pdp_aid, 0)
        self.assertEqual(ifst_aids4, ["1", "0"])
        self.assertEqual(d4.pdp_dns_v4, ["10.0.0.1"])

    def test_bootmode_helpers_and_backoff(self):
        self.assertEqual(MOD.bootmode_label(0x0), "NORMAL")
        self.assertEqual(MOD.bootmode_label(0x8), "KPOC")
        self.assertEqual(MOD.bootmode_label(0x1), "META")
        self.assertEqual(MOD.bootmode_label(0x4), "FACTORY")
        self.assertEqual(MOD.bootmode_label(0x99), "NONZERO")
        self.assertEqual(
            [MOD.bootmode_retry_delay(i) for i in range(1, 7)],
            [10.0, 20.0, 40.0, 80.0, 120.0, 120.0],
        )
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            atag = root / "atag,boot"
            atag.write_bytes(struct.pack("<4I", 16, 0x41000802, 8, 2))
            self.assertEqual(MOD.read_bootmode(atag), 8)
            atag.write_bytes(struct.pack("<4I", 16, 0x41000802, 0, 2))
            self.assertEqual(MOD.read_bootmode(atag), 0)
            self.assertIsNone(MOD.read_bootmode(root / "missing"))

            rmem = root / "reserved-memory"
            rmem.mkdir()
            (rmem / "mblock-25-ccci_tag_mem").mkdir()
            self.assertFalse(MOD.has_modem_smem_nodes(rmem))
            (rmem / "mblock-30-ap_md_nc_smem").mkdir()
            self.assertFalse(MOD.has_modem_smem_nodes(rmem))
            (rmem / "mblock-31-ap_md_c_smem").mkdir()
            self.assertTrue(MOD.has_modem_smem_nodes(rmem))

    def test_run_defers_under_kpoc_bootmode_with_bounded_backoff_and_ctl_status(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            atag = root / "atag,boot"
            atag.write_bytes(struct.pack("<4I", 16, 0x41000802, 8, 2))
            rmem = root / "reserved-memory"
            rmem.mkdir()
            (rmem / "mblock-25-ccci_tag_mem").mkdir()
            (rmem / "mblock-30-ap_md_nc_smem").mkdir()
            (rmem / "mblock-31-ap_md_c_smem").mkdir()
            run_dir = root / "run"
            run_dir.mkdir()
            stale_ready = run_dir / "mm-ready"
            stale_ready.write_bytes(b"1\n")
            guard = root / "kpoc-recovery.json"
            reboots: list[int] = []

            daemon = MOD.ModemDaemon(
                atag_boot_path=atag,
                reserved_mem_dir=rmem,
                run_dir=run_dir,
                recovery_state_path=guard,
                wwan_data_check_fn=lambda: False,
                recovery_reboot_fn=lambda: (reboots.append(1), True)[1],
            )
            waits: list[float | None] = []
            logs: list[str] = []

            def fake_wait(wait_s):
                waits.append(wait_s)
                if wait_s is None:
                    # Verify ctl.sock status while parked in deferred_terminal.
                    sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                    sock.settimeout(2.0)
                    sock.connect(str(run_dir / "ctl.sock"))
                    sock.sendall(json.dumps({"cmd": "status"}).encode("utf-8"))
                    import threading
                    t = threading.Thread(target=lambda: daemon._handle_ctl_client(daemon.ctl_sock.accept()[0]))
                    t.start()
                    raw = sock.recv(4096)
                    t.join(timeout=2.0)
                    sock.close()
                    payload = json.loads(raw.decode("utf-8"))
                    self.assertTrue(payload["ok"])
                    st = payload["status"]
                    self.assertEqual(st["state"], "deferred_terminal")
                    self.assertEqual(st["bootmode"], "0x8")
                    self.assertEqual(st["bootmode_label"], "KPOC")
                    self.assertTrue(st["smem_present"])
                    self.assertEqual(st["deferred_attempts"], 6)
                    self.assertEqual(st["recovery_attempts"], 0)
                    self.assertEqual(st["recovery_max_attempts"], 2)
                    self.assertEqual(st["recovery_reason"], "smem_present")
                    self.assertTrue(st["degraded"])
                    daemon.stop_requested = True

            with (
                mock.patch.object(MOD, "log", side_effect=logs.append),
                mock.patch.object(MOD, "withdraw_udev_mm_ports", side_effect=lambda **kw: kw["ready_path"].unlink(missing_ok=True)) as m_withdraw,
                mock.patch.object(MOD, "ensure_real_root_mounts") as m_mount,
                mock.patch.object(MOD, "load_modem_modules") as m_load,
                mock.patch.object(daemon, "_init_mux_and_sim") as m_mux,
                mock.patch.object(daemon, "_open_bridges_and_notify_mm") as m_open,
                mock.patch.object(daemon, "_teardown_nm_connection") as m_td,
                mock.patch.object(MOD, "unload_md1_boot") as m_unload,
                mock.patch.object(daemon, "_serve_ctl_during_wait", side_effect=fake_wait),
            ):
                rc = daemon.run()

            self.assertEqual(rc, 0)
            self.assertEqual(waits, [10.0, 20.0, 40.0, 80.0, 120.0, None])
            self.assertEqual(reboots, [])
            self.assertFalse(guard.exists())
            self.assertEqual(daemon.state, "deferred_terminal")
            self.assertFalse(stale_ready.exists())
            self.assertFalse((run_dir / "ctl.sock").exists())
            m_withdraw.assert_called_once()
            m_mount.assert_not_called()
            m_load.assert_not_called()
            m_mux.assert_not_called()
            m_open.assert_not_called()
            m_td.assert_not_called()
            m_unload.assert_not_called()
            self.assertTrue(any("bootmode=0x8 KPOC: modem deferred, retry in 10s" in ln for ln in logs))
            self.assertTrue(any("recovery reboot skipped because MD1 SMEM nodes are present" in ln for ln in logs))
            self.assertFalse(any("FATAL:" in ln for ln in logs))

    def test_kpoc_recovery_helpers_and_reboot_ordering(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            guard = root / "state" / "kpoc-recovery.json"
            self.assertEqual(MOD.load_kpoc_recovery_state(guard), ([], False))

            attempts = [{"boot_id": "boot-1", "epoch": 1000.0, "bootmode": "0x8"}]
            MOD.save_kpoc_recovery_state(guard, attempts)
            self.assertEqual(MOD.load_kpoc_recovery_state(guard), (attempts, False))
            self.assertEqual(guard.stat().st_mode & 0o777, 0o600)

            self.assertEqual(
                MOD.evaluate_kpoc_recovery([], corrupt=False, current_boot_id="b1", now_epoch=1000.0),
                ("reboot", 0.0),
            )
            self.assertEqual(
                MOD.evaluate_kpoc_recovery(attempts, corrupt=False, current_boot_id="boot-1", now_epoch=2000.0),
                ("already_attempted_this_boot", 0.0),
            )
            self.assertEqual(
                MOD.evaluate_kpoc_recovery(attempts, corrupt=False, current_boot_id="boot-2", now_epoch=1300.0),
                ("cooldown", 600.0),
            )
            self.assertEqual(
                MOD.evaluate_kpoc_recovery(attempts, corrupt=False, current_boot_id="boot-2", now_epoch=500.0),
                ("clock_backwards", 900.0),
            )
            self.assertEqual(
                MOD.evaluate_kpoc_recovery(attempts, corrupt=False, current_boot_id="boot-2", now_epoch=1900.0),
                ("reboot", 0.0),
            )
            two = attempts + [{"boot_id": "boot-2", "epoch": 1900.0, "bootmode": "0x8"}]
            self.assertEqual(
                MOD.evaluate_kpoc_recovery(two, corrupt=False, current_boot_id="boot-3", now_epoch=9999.0),
                ("exhausted", 0.0),
            )
            self.assertEqual(
                MOD.evaluate_kpoc_recovery([], corrupt=True, current_boot_id="b1", now_epoch=1000.0),
                ("corrupt", 0.0),
            )
            self.assertEqual(
                MOD.evaluate_kpoc_recovery([], corrupt=False, current_boot_id=None, now_epoch=1000.0),
                ("no_boot_id", 0.0),
            )

            guard.write_text("{not-json", encoding="utf-8")
            self.assertEqual(MOD.load_kpoc_recovery_state(guard), ([], True))
            guard.write_text(json.dumps({"attempts": [{"boot_id": "", "epoch": 1}]}), encoding="utf-8")
            self.assertEqual(MOD.load_kpoc_recovery_state(guard), ([], True))
            guard.write_text(json.dumps({"attempts": [{"boot_id": "b1", "epoch": True}]}), encoding="utf-8")
            self.assertEqual(MOD.load_kpoc_recovery_state(guard), ([], True))
            self.assertTrue(MOD.clear_kpoc_recovery_state(guard))
            self.assertFalse(MOD.clear_kpoc_recovery_state(guard))

            # is_wwan0_data_working() matrix.
            sys_net = root / "net"
            sys_net.mkdir()
            self.assertFalse(MOD.is_wwan0_data_working(sys_net_dir=sys_net))
            wwan_dir = sys_net / "wwan0"
            wwan_dir.mkdir()
            (wwan_dir / "flags").write_text("0x90\n", encoding="utf-8")  # IFF_UP unset
            self.assertFalse(MOD.is_wwan0_data_working(sys_net_dir=sys_net))
            (wwan_dir / "flags").write_text("0x91\n", encoding="utf-8")  # IFF_UP set

            def fake_no_ip(_argv, _t):
                return subprocess.CompletedProcess([], 0, "", "")

            self.assertFalse(MOD.is_wwan0_data_working(sys_net_dir=sys_net, cmd_fn=fake_no_ip))

            def fake_ip_and_204(argv, _t):
                if argv[0].endswith("ip"):
                    return subprocess.CompletedProcess(list(argv), 0, "6: wwan0 inet 10.0.0.1/32 scope global\n", "")
                return subprocess.CompletedProcess(list(argv), 0, "204", "")

            self.assertTrue(MOD.is_wwan0_data_working(sys_net_dir=sys_net, cmd_fn=fake_ip_and_204))

            def fake_ip_and_fail(argv, _t):
                if argv[0].endswith("ip"):
                    return subprocess.CompletedProcess(list(argv), 0, "6: wwan0 inet 10.0.0.1/32 scope global\n", "")
                return subprocess.CompletedProcess(list(argv), 28, "000", "")

            self.assertFalse(MOD.is_wwan0_data_working(sys_net_dir=sys_net, cmd_fn=fake_ip_and_fail))

            # perform_kpoc_recovery_reboot(): speech MUST stop strictly before reboot.
            calls: list[list[str]] = []

            def fake_sys(argv, _t):
                calls.append(list(argv[1:]))
                return subprocess.CompletedProcess(list(argv), 0, "", "")

            with mock.patch.object(MOD, "log"):
                self.assertTrue(MOD.perform_kpoc_recovery_reboot(cmd_fn=fake_sys))
            self.assertEqual(calls, [["stop", "kingkong-11-speech.service"], ["reboot"]])

            calls.clear()

            def fake_sys_stop_fail(argv, _t):
                calls.append(list(argv[1:]))
                rc = 1 if argv[1] == "stop" else 0
                return subprocess.CompletedProcess(list(argv), rc, "", "")

            with mock.patch.object(MOD, "log"):
                self.assertTrue(MOD.perform_kpoc_recovery_reboot(cmd_fn=fake_sys_stop_fail))
            self.assertEqual(calls, [["stop", "kingkong-11-speech.service"], ["reboot"]])

            def fake_sys_reb_fail(argv, _t):
                rc = 1 if argv[1] == "reboot" else 0
                return subprocess.CompletedProcess(list(argv), rc, "", "")

            with mock.patch.object(MOD, "log"):
                self.assertFalse(MOD.perform_kpoc_recovery_reboot(cmd_fn=fake_sys_reb_fail))

    def test_kpoc_recovery_full_matrix(self):
        import threading

        def _query_ctl(daemon, sock_path: Path) -> dict[str, object]:
            sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            sock.settimeout(2.0)
            sock.connect(str(sock_path))
            sock.sendall(json.dumps({"cmd": "status"}).encode("utf-8"))
            t = threading.Thread(target=lambda: daemon._handle_ctl_client(daemon.ctl_sock.accept()[0]))
            t.start()
            raw = sock.recv(4096)
            t.join(timeout=2.0)
            sock.close()
            return json.loads(raw.decode("utf-8"))

        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            atag = root / "atag,boot"
            atag.write_bytes(struct.pack("<4I", 16, 0x41000802, 8, 2))
            rmem = root / "reserved-memory"
            rmem.mkdir()
            (rmem / "mblock-25-ccci_tag_mem").mkdir()  # SMEM absent
            run_dir = root / "run"
            run_dir.mkdir()
            guard = root / "kpoc-recovery.json"
            boot_id_file = root / "boot_id"

            # 1) Boot 1: defer -> guarded recovery reboot attempt 1/2 (state saved BEFORE reboot).
            boot_id_file.write_text("boot-uuid-1\n", encoding="utf-8")
            events: list[str] = []

            def fake_reboot_1():
                saved, corrupt = MOD.load_kpoc_recovery_state(guard)
                self.assertFalse(corrupt)
                self.assertEqual(len(saved), 1)
                self.assertEqual(saved[0]["boot_id"], "boot-uuid-1")
                self.assertEqual(saved[0]["epoch"], 1000.0)
                self.assertEqual(saved[0]["bootmode"], "0x8")
                events.append("reboot-1")
                return True

            d1 = MOD.ModemDaemon(
                atag_boot_path=atag,
                reserved_mem_dir=rmem,
                run_dir=run_dir,
                recovery_state_path=guard,
                boot_id_path=boot_id_file,
                wwan_data_check_fn=lambda: False,
                recovery_reboot_fn=fake_reboot_1,
                clock_epoch_fn=lambda: 1000.0,
            )
            waits1: list[float | None] = []

            def fake_wait_1(wait_s):
                waits1.append(wait_s)
                if wait_s is None:
                    payload = _query_ctl(d1, run_dir / "ctl.sock")
                    self.assertTrue(payload["ok"])
                    st = payload["status"]
                    self.assertEqual(st["state"], "kpoc_recovery_rebooting")
                    self.assertTrue(st["degraded"])
                    self.assertEqual(st["recovery_attempts"], 1)
                    self.assertEqual(st["recovery_max_attempts"], 2)
                    self.assertEqual(st["recovery_reason"], "reboot_initiated")
                    d1.stop_requested = True

            with (
                mock.patch.object(MOD, "log"),
                mock.patch.object(d1, "_serve_ctl_during_wait", side_effect=fake_wait_1),
                mock.patch.object(MOD, "ensure_real_root_mounts") as m_mount,
                mock.patch.object(MOD, "load_modem_modules") as m_load,
                mock.patch.object(MOD, "unload_md1_boot") as m_unload,
                mock.patch.object(d1, "_teardown_nm_connection") as m_td,
            ):
                self.assertEqual(d1.run(), 0)
            self.assertEqual(waits1, [10.0, 20.0, 40.0, 80.0, 120.0, None])
            self.assertEqual(events, ["reboot-1"])
            m_mount.assert_not_called()
            m_load.assert_not_called()
            m_unload.assert_not_called()
            m_td.assert_not_called()

            # 2) Same-boot restart: already attempted on boot-uuid-1 -> no reboot.
            d_same = MOD.ModemDaemon(
                atag_boot_path=atag,
                reserved_mem_dir=rmem,
                run_dir=run_dir,
                recovery_state_path=guard,
                boot_id_path=boot_id_file,
                wwan_data_check_fn=lambda: False,
                recovery_reboot_fn=lambda: (events.append("BAD-same"), True)[1],
                clock_epoch_fn=lambda: 1100.0,
            )
            with (
                mock.patch.object(MOD, "log"),
                mock.patch.object(d_same, "_serve_ctl_during_wait", side_effect=lambda w: setattr(d_same, "stop_requested", w is None)),
            ):
                self.assertEqual(d_same.run(), 0)
            self.assertEqual(d_same.state, "deferred_terminal")
            self.assertEqual(d_same.kpoc_recovery_reason, "already_attempted_this_boot")
            self.assertEqual(events, ["reboot-1"])

            # 3) Boot 2: cooldown (elapsed=300s < 900s) -> wait 600s -> attempt 2/2.
            boot_id_file.write_text("boot-uuid-2\n", encoding="utf-8")
            now_box = [1300.0]
            waits2: list[float | None] = []

            d2 = MOD.ModemDaemon(
                atag_boot_path=atag,
                reserved_mem_dir=rmem,
                run_dir=run_dir,
                recovery_state_path=guard,
                boot_id_path=boot_id_file,
                wwan_data_check_fn=lambda: False,
                recovery_reboot_fn=lambda: (events.append("reboot-2"), True)[1],
                clock_epoch_fn=lambda: now_box[0],
            )

            def fake_wait_2(wait_s):
                waits2.append(wait_s)
                if wait_s == 600.0:
                    payload = _query_ctl(d2, run_dir / "ctl.sock")
                    st = payload["status"]
                    self.assertEqual(st["state"], "kpoc_recovery_cooldown")
                    self.assertTrue(st["degraded"])
                    self.assertEqual(st["recovery_cooldown_s"], 600.0)
                    self.assertEqual(st["recovery_reason"], "cooldown")
                    now_box[0] = 1900.0
                elif wait_s is None:
                    d2.stop_requested = True

            with (
                mock.patch.object(MOD, "log"),
                mock.patch.object(d2, "_serve_ctl_during_wait", side_effect=fake_wait_2),
            ):
                self.assertEqual(d2.run(), 0)
            self.assertEqual(waits2, [10.0, 20.0, 40.0, 80.0, 120.0, 600.0, None])
            self.assertEqual(events, ["reboot-1", "reboot-2"])
            saved2, _ = MOD.load_kpoc_recovery_state(guard)
            self.assertEqual([e["boot_id"] for e in saved2], ["boot-uuid-1", "boot-uuid-2"])

            # 4) Boot 3: exhausted (2/2) -> never reboot, state=kpoc_recovery_exhausted, exit 0.
            boot_id_file.write_text("boot-uuid-3\n", encoding="utf-8")
            d3 = MOD.ModemDaemon(
                atag_boot_path=atag,
                reserved_mem_dir=rmem,
                run_dir=run_dir,
                recovery_state_path=guard,
                boot_id_path=boot_id_file,
                wwan_data_check_fn=lambda: False,
                recovery_reboot_fn=lambda: (events.append("BAD-exhausted"), True)[1],
                clock_epoch_fn=lambda: 9999.0,
            )

            def fake_wait_3(wait_s):
                if wait_s is None:
                    payload = _query_ctl(d3, run_dir / "ctl.sock")
                    st = payload["status"]
                    self.assertEqual(st["state"], "kpoc_recovery_exhausted")
                    self.assertTrue(st["degraded"])
                    self.assertEqual(st["recovery_attempts"], 2)
                    self.assertEqual(st["recovery_reason"], "max_attempts_reached")
                    d3.stop_requested = True

            with (
                mock.patch.object(MOD, "log"),
                mock.patch.object(d3, "_serve_ctl_during_wait", side_effect=fake_wait_3),
            ):
                self.assertEqual(d3.run(), 0)
            self.assertEqual(events, ["reboot-1", "reboot-2"])

            # 5) wwan0 data working -> never reboot even with empty guard.
            wwan_guard = root / "wwan-ok-guard.json"
            dw = MOD.ModemDaemon(
                atag_boot_path=atag,
                reserved_mem_dir=rmem,
                run_dir=run_dir,
                recovery_state_path=wwan_guard,
                boot_id_path=boot_id_file,
                wwan_data_check_fn=lambda: True,
                recovery_reboot_fn=lambda: (events.append("BAD-wwan-ok"), True)[1],
                clock_epoch_fn=lambda: 9999.0,
            )
            with (
                mock.patch.object(MOD, "log"),
                mock.patch.object(dw, "_serve_ctl_during_wait", side_effect=lambda w: setattr(dw, "stop_requested", w is None)),
            ):
                self.assertEqual(dw.run(), 0)
            self.assertEqual(dw.state, "deferred_terminal")
            self.assertEqual(dw.kpoc_recovery_reason, "wwan0_data_working")
            self.assertFalse(wwan_guard.exists())

            # 6) Corrupt guard -> fail safe, never reboot, exit 0.
            bad_guard = root / "corrupt-guard.json"
            bad_guard.write_text("corrupt", encoding="utf-8")
            dc = MOD.ModemDaemon(
                atag_boot_path=atag,
                reserved_mem_dir=rmem,
                run_dir=run_dir,
                recovery_state_path=bad_guard,
                boot_id_path=boot_id_file,
                wwan_data_check_fn=lambda: False,
                recovery_reboot_fn=lambda: (events.append("BAD-corrupt"), True)[1],
                clock_epoch_fn=lambda: 9999.0,
            )
            with (
                mock.patch.object(MOD, "log"),
                mock.patch.object(dc, "_serve_ctl_during_wait", side_effect=lambda w: setattr(dc, "stop_requested", w is None)),
            ):
                self.assertEqual(dc.run(), 0)
            self.assertEqual(dc.state, "kpoc_recovery_exhausted")
            self.assertEqual(dc.kpoc_recovery_reason, "guard_state_corrupt")
            self.assertTrue(dc.kpoc_recovery_corrupt)

            # 7) Reboot command failure -> stays exhausted, guard retained, exit 0.
            fail_guard = root / "fail-guard.json"
            df = MOD.ModemDaemon(
                atag_boot_path=atag,
                reserved_mem_dir=rmem,
                run_dir=run_dir,
                recovery_state_path=fail_guard,
                boot_id_path=boot_id_file,
                wwan_data_check_fn=lambda: False,
                recovery_reboot_fn=lambda: False,
                clock_epoch_fn=lambda: 5000.0,
            )
            with (
                mock.patch.object(MOD, "log"),
                mock.patch.object(df, "_serve_ctl_during_wait", side_effect=lambda w: setattr(df, "stop_requested", w is None)),
            ):
                self.assertEqual(df.run(), 0)
            self.assertEqual(df.state, "kpoc_recovery_exhausted")
            self.assertEqual(df.kpoc_recovery_reason, "reboot_cmd_failed")
            self.assertTrue(fail_guard.exists())

            # 8) Guard persist failure -> aborts reboot, stays exhausted, exit 0.
            persist_guard = root / "persist-guard.json"
            dp = MOD.ModemDaemon(
                atag_boot_path=atag,
                reserved_mem_dir=rmem,
                run_dir=run_dir,
                recovery_state_path=persist_guard,
                boot_id_path=boot_id_file,
                wwan_data_check_fn=lambda: False,
                recovery_reboot_fn=lambda: (events.append("BAD-persist"), True)[1],
                clock_epoch_fn=lambda: 5000.0,
            )
            with (
                mock.patch.object(MOD, "log"),
                mock.patch.object(MOD, "save_kpoc_recovery_state", side_effect=OSError(28, "ENOSPC")),
                mock.patch.object(dp, "_serve_ctl_during_wait", side_effect=lambda w: setattr(dp, "stop_requested", w is None)),
            ):
                self.assertEqual(dp.run(), 0)
            self.assertEqual(dp.state, "kpoc_recovery_exhausted")
            self.assertEqual(dp.kpoc_recovery_reason, "guard_persist_failed")
            self.assertEqual(events, ["reboot-1", "reboot-2"])

            # 9) Normal boot 0x0 failure BEFORE modem ready does NOT clear guard.
            atag.write_bytes(struct.pack("<4I", 16, 0x41000802, 0, 2))
            self.assertTrue(guard.exists())
            dn_fail = MOD.ModemDaemon(
                atag_boot_path=atag,
                reserved_mem_dir=rmem,
                run_dir=run_dir,
                recovery_state_path=guard,
                no_data=False,
            )
            with (
                mock.patch.object(MOD, "log"),
                mock.patch.object(MOD, "ensure_real_root_mounts"),
                mock.patch.object(MOD, "load_modem_modules"),
                mock.patch.object(dn_fail, "_load_apns_xml"),
                mock.patch.object(dn_fail, "_init_mux_and_sim"),
                mock.patch.object(dn_fail, "_open_bridges_and_notify_mm", side_effect=RuntimeError("boom")),
                mock.patch.object(dn_fail, "_teardown_nm_connection"),
                mock.patch.object(MOD, "unload_md1_boot"),
            ):
                self.assertEqual(dn_fail.run(), 1)
            self.assertTrue(guard.exists())

            # 10) Normal boot 0x0 with no_data=False and pdp_active=False keeps guard until PDP active.
            dn_ok = MOD.ModemDaemon(
                atag_boot_path=atag,
                reserved_mem_dir=rmem,
                run_dir=run_dir,
                recovery_state_path=guard,
                no_data=False,
            )

            def fake_expose():
                dn_ok._mm_ports_exposed = True
                dn_ok.stop_requested = True

            with (
                mock.patch.object(MOD, "log"),
                mock.patch.object(MOD, "ensure_real_root_mounts"),
                mock.patch.object(MOD, "load_modem_modules"),
                mock.patch.object(dn_ok, "_load_apns_xml"),
                mock.patch.object(dn_ok, "_init_mux_and_sim"),
                mock.patch.object(dn_ok, "_open_bridges_and_notify_mm", side_effect=fake_expose),
                mock.patch.object(dn_ok, "_activate_pdp_and_nm", return_value=False),
                mock.patch.object(dn_ok, "_teardown_nm_connection"),
                mock.patch.object(MOD, "unload_md1_boot"),
            ):
                self.assertEqual(dn_ok.run(), 0)
            self.assertTrue(guard.exists())

            # Once PDP activates on bootmode=0x0 with modem ready, guard clears.
            dn_ok._mm_ports_exposed = True
            dn_ok.pdp_active = True
            dn_ok._maybe_clear_kpoc_recovery_guard()
            self.assertFalse(guard.exists())

            # Normal boot 0x0 with no_data=True clears guard once state=running and mm ports exposed.
            MOD.save_kpoc_recovery_state(guard, [{"boot_id": "boot-uuid-1", "epoch": 1000.0, "bootmode": "0x8"}])
            dn_nodata = MOD.ModemDaemon(
                atag_boot_path=atag,
                reserved_mem_dir=rmem,
                run_dir=run_dir,
                recovery_state_path=guard,
                no_data=True,
            )

            def fake_expose_nodata():
                dn_nodata._mm_ports_exposed = True
                dn_nodata.stop_requested = True

            with (
                mock.patch.object(MOD, "log"),
                mock.patch.object(MOD, "ensure_real_root_mounts"),
                mock.patch.object(MOD, "load_modem_modules"),
                mock.patch.object(dn_nodata, "_load_apns_xml"),
                mock.patch.object(dn_nodata, "_init_mux_and_sim"),
                mock.patch.object(dn_nodata, "_open_bridges_and_notify_mm", side_effect=fake_expose_nodata),
                mock.patch.object(dn_nodata, "_teardown_nm_connection"),
                mock.patch.object(MOD, "unload_md1_boot"),
            ):
                self.assertEqual(dn_nodata.run(), 0)
            self.assertFalse(guard.exists())

    def test_run_recovers_when_bootmode_transitions_to_normal(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            atag = root / "atag,boot"
            atag.write_bytes(struct.pack("<4I", 16, 0x41000802, 8, 2))
            rmem = root / "reserved-memory"
            rmem.mkdir()
            run_dir = root / "run"
            run_dir.mkdir()

            daemon = MOD.ModemDaemon(
                atag_boot_path=atag,
                reserved_mem_dir=rmem,
                run_dir=run_dir,
                no_data=True,
            )
            waits: list[float | None] = []
            logs: list[str] = []

            def fake_wait(wait_s):
                waits.append(wait_s)
                if len(waits) == 2:
                    atag.write_bytes(struct.pack("<4I", 16, 0x41000802, 0, 2))

            def fake_open_bridges():
                daemon.stop_requested = True

            with (
                mock.patch.object(MOD, "log", side_effect=logs.append),
                mock.patch.object(daemon, "_serve_ctl_during_wait", side_effect=fake_wait),
                mock.patch.object(MOD, "ensure_real_root_mounts") as m_mount,
                mock.patch.object(MOD, "load_modem_modules") as m_load,
                mock.patch.object(daemon, "_load_apns_xml") as m_apn,
                mock.patch.object(daemon, "_init_mux_and_sim") as m_mux,
                mock.patch.object(daemon, "_open_bridges_and_notify_mm", side_effect=fake_open_bridges),
                mock.patch.object(daemon, "_teardown_nm_connection"),
                mock.patch.object(MOD, "unload_md1_boot"),
            ):
                rc = daemon.run()

            self.assertEqual(rc, 0)
            self.assertEqual(waits, [10.0, 20.0])
            self.assertEqual(daemon.state, "running")
            self.assertEqual(daemon.deferred_attempts, 2)
            m_mount.assert_called_once()
            m_load.assert_called_once()
            m_apn.assert_called_once()
            m_mux.assert_called_once()
            self.assertTrue(any("recovered after 2 deferred attempt(s)" in ln for ln in logs))

    def test_run_unreadable_bootmode_remains_fatal(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            daemon = MOD.ModemDaemon(atag_boot_path=root / "missing", run_dir=root / "run")
            logs: list[str] = []
            with (
                mock.patch.object(MOD, "log", side_effect=logs.append),
                mock.patch.object(daemon, "_teardown_nm_connection"),
                mock.patch.object(MOD, "unload_md1_boot"),
            ):
                rc = daemon.run()
            self.assertEqual(rc, 1)
            self.assertTrue(any("FATAL: cannot read" in ln for ln in logs))

    def test_check_only_semantics_for_normal_kpoc_unreadable_and_missing_modules(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            atag_ok = root / "atag0"
            atag_ok.write_bytes(struct.pack("<4I", 16, 0x41000802, 0, 2))
            atag_kpoc = root / "atag8"
            atag_kpoc.write_bytes(struct.pack("<4I", 16, 0x41000802, 8, 2))
            atag_missing = root / "missing"
            logs: list[str] = []

            with (
                mock.patch.object(MOD, "log", side_effect=logs.append),
                mock.patch.object(Path, "is_file", return_value=True),
                mock.patch.object(MOD, "has_modem_smem_nodes", return_value=False),
            ):
                self.assertEqual(MOD.main(["--check-only", "--atag-boot", str(atag_ok)]), 0)
                self.assertEqual(MOD.main(["--check-only", "--atag-boot", str(atag_kpoc)]), 0)
                self.assertEqual(MOD.main(["--check-only", "--atag-boot", str(atag_missing)]), 1)

            self.assertTrue(any("bootmode=0x0 NORMAL state=ready" in ln for ln in logs))
            self.assertTrue(any("bootmode=0x8 KPOC state=deferred smem_present=False" in ln for ln in logs))
            self.assertTrue(any("bootmode=UNKNOWN state=fatal" in ln for ln in logs))

            logs.clear()
            with (
                mock.patch.object(MOD, "log", side_effect=logs.append),
                mock.patch.object(Path, "is_file", return_value=False),
            ):
                self.assertEqual(MOD.main(["--check-only", "--atag-boot", str(atag_ok)]), 1)
                self.assertEqual(MOD.main(["--check-only", "--atag-boot", str(atag_kpoc)]), 1)
            self.assertTrue(all("state=missing_modules" in ln for ln in logs))

    def test_epdn_if_id_parsing_and_pdp_recycle_to_wwan0(self):
        self.assertEqual(MOD.parse_epdn_trans_id('+EPDN: 0, "new", 1, 1500, 1500, 1, "10.20.30.40"'), 1500)
        self.assertEqual(MOD.parse_epdn_if_id('+EPDN: 0, "new", 1, 1500, 1500, 1, "10.20.30.40"'), 0)
        self.assertEqual(MOD.parse_epdn_trans_id('+EPDN: 1,"new",1,201,1500,3,"10.20.30.40"'), 201)
        self.assertEqual(MOD.parse_epdn_if_id('+EPDN: 1,"new",1,201,1500,3,"10.20.30.40"'), 1)
        self.assertEqual(MOD.parse_epdn_trans_id('+EPDN: 0, "update", 1401, 1, "10.20.30.40"'), 1401)
        self.assertEqual(MOD.parse_epdn_if_id('+EPDN: 0, "update", 1401, 1, "10.20.30.40"'), 1)
        self.assertIsNone(MOD.parse_epdn_trans_id('+EPDN: 0, "addr", 1, "10.20.30.40"'))
        self.assertIsNone(MOD.parse_epdn_if_id("OK\r\n"))

        def fake_run(argv, _timeout):
            return subprocess.CompletedProcess(list(argv), 0, "", "")

        # Recycle from ccmni1 (201) -> ccmni0 (300) and ignore stale EPDN("addr") IPv4.
        d = MOD.ModemDaemon()
        seen: list[str] = []
        seq = [201, 300]

        def fake_at(_dlci, cmd, _timeout=2.0):
            seen.append(cmd)
            if cmd.startswith("AT+EAPNACT=1,"):
                return "+CGEV: ME PDN ACT 0\r\nOK\r\n"
            if cmd.startswith("AT+EAPNACT=0,"):
                return "+CGEV: ME PDN DEACT 0\r\nOK\r\n"
            if cmd == 'AT+EPDN=0,"ifst",16':
                tid = seq.pop(0)
                return f'+EPDN: 0, "new", 1, {tid}, 1500, 1, "10.20.30.42"\r\nOK\r\n'
            if cmd == "AT+CGPADDR=0":
                return '+CGPADDR: 0,"10.20.30.42",""\r\nOK\r\n'
            if cmd == 'AT+EPDN=0,"addr"':
                return '+EPDN: 0, "addr", 1, "10.20.30.99","10.0.0.1","10.0.0.2"\r\nOK\r\n'
            if cmd == "AT+CGCONTRDP=0":
                return '+CGCONTRDP: 0,5,"x","10.20.30.42",,10.0.0.1,10.0.0.2\r\nOK\r\n'
            return "OK\r\n"

        with (
            mock.patch.object(d, "_refresh_reg_state", return_value=True),
            mock.patch.object(d, "_resolve_apn_in_ram", return_value=("net.test", "IP")),
            mock.patch.object(d, "_exec_at_sync", side_effect=fake_at),
            mock.patch.object(MOD, "run_cmd", side_effect=fake_run),
            mock.patch.object(MOD.time, "sleep"),
        ):
            self.assertTrue(d._activate_pdp_and_nm(apply_ip=False))
        self.assertIn("AT+EAPNACT=0,0,0", seen)
        self.assertEqual(seen.count('AT+EPDN=0,"ifst",16'), 2)
        self.assertEqual(d.pdp_trans_id, 300)
        self.assertEqual(d.pdp_if_id, 0)
        self.assertEqual(d.pdp_ipv4, "10.20.30.42")
        self.assertEqual(d.pdp_dns_v4, ["10.0.0.1", "10.0.0.2"])

        # Exhausting PDP_IFID_MAX_RETRIES on non-zero if_id fails cleanly.
        d_bad = MOD.ModemDaemon()
        bad_seen: list[str] = []

        def fake_at_bad(_dlci, cmd, _timeout=2.0):
            bad_seen.append(cmd)
            if cmd.startswith("AT+EAPNACT=1,"):
                return "+CGEV: ME PDN ACT 0\r\nOK\r\n"
            if cmd == 'AT+EPDN=0,"ifst",16':
                return '+EPDN: 0, "update", 401, 1, "10.20.30.42"\r\nOK\r\n'
            if cmd == "AT+CGPADDR=0":
                return '+CGPADDR: 0,"10.20.30.42",""\r\nOK\r\n'
            return "OK\r\n"

        with (
            mock.patch.object(d_bad, "_refresh_reg_state", return_value=True),
            mock.patch.object(d_bad, "_resolve_apn_in_ram", return_value=("net.test", "IP")),
            mock.patch.object(d_bad, "_exec_at_sync", side_effect=fake_at_bad),
            mock.patch.object(MOD, "run_cmd", side_effect=fake_run),
            mock.patch.object(MOD.time, "sleep"),
        ):
            self.assertFalse(d_bad._activate_pdp_and_nm(apply_ip=False))
        self.assertFalse(d_bad.pdp_active)
        self.assertEqual(bad_seen.count('AT+EPDN=0,"ifst",16'), MOD.PDP_IFID_MAX_RETRIES + 1)

        # AT*ENAP=0 falls back to keeping PDP active if AT+EAPNACT=0 fails.
        d_fb = MOD.ModemDaemon()
        d_fb.mbm_enap_active = True
        d_fb.pdp_active = True
        d_fb.pdp_aid = 0
        d_fb.pdp_ipv4 = "10.20.30.42"
        written: list[tuple[int, bytes]] = []
        with (
            mock.patch.object(d_fb, "_write_bridge", side_effect=lambda i, b: written.append((i, b))),
            mock.patch.object(d_fb, "_exec_at_sync", return_value="ERROR\r\n"),
            mock.patch.object(d_fb, "_teardown_nm_connection") as m_td,
        ):
            self.assertTrue(d_fb._handle_mbm_cmd(0, "AT*ENAP=0"))
            m_td.assert_called_once()
        self.assertTrue(d_fb.data_user_disabled)
        self.assertTrue(d_fb.pdp_active)
        self.assertEqual(written[-1], (0, b"\r\nOK\r\n"))

        # AT*ENAP=1 does not reuse an active PDP bound to a non-zero ccmni if_id.
        d_reuse = MOD.ModemDaemon()
        d_reuse.pdp_active = True
        d_reuse.pdp_aid = 0
        d_reuse.pdp_if_id = 1
        d_reuse.pdp_ipv4 = "10.20.30.42"
        with (
            mock.patch.object(d_reuse, "_write_bridge", side_effect=lambda i, b: written.append((i, b))),
            mock.patch.object(d_reuse, "_activate_pdp_and_nm", return_value=True) as m_act,
            mock.patch.object(MOD, "run_cmd", side_effect=fake_run),
            mock.patch.object(MOD, "DNS_LIST_PATH", Path("/tmp/nonexistent-kk11-dns-test")),
        ):
            self.assertTrue(d_reuse._handle_mbm_cmd(0, "AT*ENAP=1,1"))
            m_act.assert_called_once_with(apply_ip=False)

    def test_module_refcount_and_unload_md1_boot_retries_without_force(self):
        with tempfile.TemporaryDirectory() as tmp:
            proc_mods = Path(tmp) / "modules"
            proc_mods.write_text(
                "mtk_md1_boot 106496 2 - Live 0x0000000000000000\n"
                "wwan 24576 4 mtk_md1_boot,mtk_dpmaif_net, Live 0x0000000000000000\n",
                encoding="utf-8",
            )
            self.assertEqual(MOD.module_refcount("mtk_md1_boot", proc_mods), 2)
            self.assertEqual(MOD.module_refcount("wwan", proc_mods), 4)
            self.assertIsNone(MOD.module_refcount("absent", proc_mods))
            self.assertIsNone(MOD.module_refcount("mtk_md1_boot", Path(tmp) / "missing"))

        # Already unloaded: never invokes rmmod.
        calls: list[list[str]] = []

        def fake_cmd_ok(argv, _timeout):
            calls.append(list(argv))
            return subprocess.CompletedProcess(list(argv), 0, "", "")

        with mock.patch.object(MOD, "loaded_modules", return_value=set()):
            self.assertTrue(MOD.unload_md1_boot(cmd_fn=fake_cmd_ok))
        self.assertEqual(calls, [])

        # Transient busy clears on attempt 3; no -f flag ever passed.
        attempts_seen = [0]
        sleeps: list[float] = []
        logs: list[str] = []

        def fake_cmd_flaky(argv, _timeout):
            calls.append(list(argv))
            attempts_seen[0] += 1
            if attempts_seen[0] < 3:
                return subprocess.CompletedProcess(list(argv), 1, "", "rmmod: ERROR: Module mtk_md1_boot is in use")
            return subprocess.CompletedProcess(list(argv), 0, "", "")

        with (
            mock.patch.object(MOD, "loaded_modules", return_value={"mtk_md1_boot"}),
            mock.patch.object(MOD, "module_refcount", side_effect=[2, 1]),
            mock.patch.object(MOD.time, "sleep", side_effect=sleeps.append),
            mock.patch.object(MOD, "log", side_effect=logs.append),
        ):
            self.assertTrue(MOD.unload_md1_boot(cmd_fn=fake_cmd_flaky, attempts=5, retry_delay_s=0.25))
        self.assertEqual(len(calls), 3)
        self.assertTrue(all("-f" not in c and "--force" not in c for c in calls))
        self.assertEqual(sleeps, [0.25, 0.25])
        self.assertTrue(any("attempt 1/5 failed" in ln and "refcount=2" in ln for ln in logs))
        self.assertTrue(any("unloaded mtk_md1_boot (attempt 3/5)" in ln for ln in logs))

        # Persistent busy exhausts bounded attempts, does not sleep after last, logs clearly.
        calls.clear()
        sleeps.clear()
        logs.clear()

        def fake_cmd_busy(argv, _timeout):
            calls.append(list(argv))
            return subprocess.CompletedProcess(list(argv), 1, "", "rmmod: ERROR: Module mtk_md1_boot is in use")

        with (
            mock.patch.object(MOD, "loaded_modules", return_value={"mtk_md1_boot"}),
            mock.patch.object(MOD, "module_refcount", return_value=2),
            mock.patch.object(MOD.time, "sleep", side_effect=sleeps.append),
            mock.patch.object(MOD, "log", side_effect=logs.append),
        ):
            self.assertFalse(MOD.unload_md1_boot(cmd_fn=fake_cmd_busy, attempts=4, retry_delay_s=0.5))
        self.assertEqual(len(calls), 4)
        self.assertTrue(all("-f" not in c and "--force" not in c for c in calls))
        self.assertEqual(sleeps, [0.5, 0.5, 0.5])
        self.assertTrue(
            any("still busy after 4 attempts" in ln and "rc=1" in ln and "refcount=2" in ln for ln in logs)
        )

        # Disappears externally between failed rmmod and /proc/modules re-check.
        calls.clear()
        logs.clear()
        with (
            mock.patch.object(MOD, "loaded_modules", side_effect=[{"mtk_md1_boot"}, set()]),
            mock.patch.object(MOD, "log", side_effect=logs.append),
        ):
            self.assertTrue(MOD.unload_md1_boot(cmd_fn=fake_cmd_busy, attempts=3, retry_delay_s=0.5))
        self.assertTrue(any("already unloaded after attempt 1/3" in ln for ln in logs))


if __name__ == "__main__":
    unittest.main()
