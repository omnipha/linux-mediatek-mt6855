"""Host unit tests for kingkong-11-modem daemon helpers and templates."""

from importlib.machinery import SourceFileLoader
from importlib.util import module_from_spec, spec_from_loader
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest
from unittest import mock

REPO_ROOT = Path(__file__).resolve().parents[3]
DAEMON_PATH = REPO_ROOT / "Documentation" / "kingkong-11" / "kingkong-11-modem"
UNIT_PATH = REPO_ROOT / "Documentation" / "kingkong-11" / "kingkong-11-modem.service"
UDEV_PATH = REPO_ROOT / "Documentation" / "kingkong-11" / "77-mm-kingkong11-modem.rules"
BRIDGE_C_PATH = REPO_ROOT / "drivers" / "soc" / "mediatek" / "mtk-at-bridge.c"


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

    def test_dispatcher_hook_template(self):
        disp = (REPO_ROOT / "Documentation" / "kingkong-11" / "90-kingkong11-wwan0").read_text(encoding="utf-8")
        self.assertIn("/run/kingkong-11-modem/dns.list", disp)
        self.assertIn("dev wwan0", disp)
        self.assertIn("/etc/resolv.conf", disp)
        self.assertNotIn("apn", disp.lower())

    def test_unit_udev_and_bridge_templates(self):
        unit = UNIT_PATH.read_text(encoding="utf-8")
        self.assertIn(
            "After=local-fs.target systemd-udevd.service NetworkManager.service ModemManager.service",
            unit,
        )
        self.assertIn("Wants=NetworkManager.service ModemManager.service", unit)
        self.assertIn("ExecStart=/usr/local/sbin/kingkong-11-modem", unit)
        self.assertIn("Restart=on-failure", unit)
        self.assertIn("WantedBy=multi-user.target", unit)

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

            # AT*ENAP=0 after active session disables data while keeping PDP alive.
            daemon.mbm_enap_active = True
            with mock.patch.object(daemon, "_teardown_nm_connection") as m_td:
                self.assertTrue(daemon._handle_mbm_cmd(0, "AT*ENAP=0"))
                m_td.assert_called_once()
            self.assertFalse(daemon.mbm_enap_active)
            self.assertTrue(daemon.data_user_disabled)
            self.assertTrue(daemon.pdp_active)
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


if __name__ == "__main__":
    unittest.main()
