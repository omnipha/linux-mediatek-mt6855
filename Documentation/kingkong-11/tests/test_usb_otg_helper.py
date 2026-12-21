#!/usr/bin/env python3
"""Host-side unit tests for kingkong-11-usb-otg (issue #111 / #88)."""

import importlib.machinery
import importlib.util
import pathlib
import tempfile
import unittest

REPO_ROOT = pathlib.Path(__file__).resolve().parents[3]
HELPER_PATH = REPO_ROOT / "Documentation/kingkong-11/kingkong-11-usb-otg"


def _load_helper():
    loader = importlib.machinery.SourceFileLoader("kingkong_11_usb_otg", str(HELPER_PATH))
    spec = importlib.util.spec_from_loader(loader.name, loader)
    mod = importlib.util.module_from_spec(spec)
    loader.exec_module(mod)
    return mod


class FakeClock:
    def __init__(self):
        self.t = 100.0

    def __call__(self):
        return self.t

    def advance(self, dt):
        self.t += dt


class TestUsbOtgHelper(unittest.TestCase):
    def setUp(self):
        self.mod = _load_helper()
        self.tmp = tempfile.TemporaryDirectory()
        self.root = pathlib.Path(self.tmp.name)
        self.port_dir = self.root / "typec/port0"
        self.partner_dir = self.port_dir / "port0-partner"
        self.power_role = self.port_dir / "power_role"
        self.partner_pd = self.partner_dir / "supports_usb_power_delivery"
        self.role = self.root / "usb_role/role"
        self.gadget_udc = self.root / "gadget/UDC"
        self.udc_dir = self.root / "udc"
        self.usb_dir = self.root / "usb/devices"

        for d in (self.port_dir, self.role.parent, self.gadget_udc.parent, self.udc_dir / "musb-hdrc.2.auto", self.usb_dir):
            d.mkdir(parents=True)
        (self.usb_dir / "usb1").mkdir()
        (self.usb_dir / "1-0:1.0").mkdir()

        self.power_role.write_text("source [sink]\n", encoding="utf-8")
        self.role.write_text("device\n", encoding="utf-8")
        self.gadget_udc.write_text("musb-hdrc.2.auto\n", encoding="utf-8")
        (self.udc_dir / "musb-hdrc.2.auto/state").write_text("not attached\n", encoding="utf-8")

        self.clock = FakeClock()
        self.logs = []
        self.helper = self.mod.OtgAutoSwitch(
            partner_dir=str(self.partner_dir),
            power_role_path=str(self.power_role),
            partner_pd_path=str(self.partner_pd),
            role_path=str(self.role),
            gadget_udc_path=str(self.gadget_udc),
            udc_class_dir=str(self.udc_dir),
            usb_devices_dir=str(self.usb_dir),
            attach_grace_s=5.0,
            enum_wait_s=2.0,
            clock=self.clock,
            log=self.logs.append,
        )

    def tearDown(self):
        self.tmp.cleanup()

    def _attach(self, pd="no"):
        self.partner_dir.mkdir(exist_ok=True)
        self.partner_pd.write_text(f"{pd}\n", encoding="utf-8")

    def _detach(self):
        if self.partner_pd.exists():
            self.partner_pd.unlink()
        if self.partner_dir.exists():
            self.partner_dir.rmdir()

    def _add_usb_dev(self, name="1-1", vid="05e3", pid="0756"):
        d = self.usb_dir / name
        d.mkdir(exist_ok=True)
        (d / "idVendor").write_text(f"{vid}\n", encoding="utf-8")
        (d / "idProduct").write_text(f"{pid}\n", encoding="utf-8")
        (d / "serial").write_text("SECRET-SERIAL\n", encoding="utf-8")

    def test_pc_configured_never_switches(self):
        self._attach(pd="no")
        (self.udc_dir / "musb-hdrc.2.auto/state").write_text("configured\n", encoding="utf-8")
        self.helper.step()
        self.clock.advance(10.0)
        self.helper.step()
        self.assertEqual(self.role.read_text().strip(), "device")
        self.assertTrue(self.helper.probed_this_attach)

    def test_passive_otg_source_never_touched(self):
        self._attach(pd="no")
        self.power_role.write_text("[source] sink\n", encoding="utf-8")
        self.role.write_text("host\n", encoding="utf-8")
        self.helper.step()
        self.clock.advance(10.0)
        self.helper.step()
        self.assertEqual(self.role.read_text().strip(), "host")
        self.assertFalse(self.helper.we_forced_host)

    def test_pd_partner_skipped(self):
        self._attach(pd="yes")
        self.helper.step()
        self.clock.advance(10.0)
        self.helper.step()
        self.assertEqual(self.role.read_text().strip(), "device")
        self.assertFalse(self.helper.probed_this_attach)

    def test_unbound_udc_skipped(self):
        self._attach(pd="no")
        self.gadget_udc.write_text("\n", encoding="utf-8")
        self.helper.step()
        self.clock.advance(10.0)
        self.helper.step()
        self.assertEqual(self.role.read_text().strip(), "device")

    def test_splitter_with_peripheral_stays_host_without_serial_log(self):
        self._attach(pd="no")
        self.helper.step()
        self.clock.advance(4.9)
        self.helper.step()
        self.assertEqual(self.role.read_text().strip(), "device")

        self.clock.advance(0.2)
        self.helper.step()
        self.assertEqual(self.role.read_text().strip(), "host")

        self._add_usb_dev("1-1", "05e3", "0756")
        self.clock.advance(0.5)
        self.helper.step()
        self.assertEqual(self.role.read_text().strip(), "host")
        self.assertTrue(self.helper.we_forced_host)
        joined = "\n".join(self.logs)
        self.assertIn("05e3:0756", joined)
        self.assertNotIn("SECRET-SERIAL", joined)

        # Unplug: TCPM switches role to none; helper must not overwrite with device
        self._detach()
        self.role.write_text("none\n", encoding="utf-8")
        self.helper.step()
        self.assertEqual(self.role.read_text().strip(), "none")
        self.assertFalse(self.helper.we_forced_host)
        self.assertFalse(self.helper.probed_this_attach)

    def test_wall_charger_probes_once_and_returns_device(self):
        self._attach(pd="no")
        self.helper.step()
        self.clock.advance(5.1)
        self.helper.step()
        self.assertEqual(self.role.read_text().strip(), "host")

        self.clock.advance(1.9)
        self.helper.step()
        self.assertEqual(self.role.read_text().strip(), "host")

        self.clock.advance(0.2)
        self.helper.step()
        self.assertEqual(self.role.read_text().strip(), "device")
        self.assertTrue(self.helper.probed_this_attach)

        # Does not loop on the same attach
        self.clock.advance(20.0)
        self.helper.step()
        self.assertEqual(self.role.read_text().strip(), "device")

    def test_manual_override_respected(self):
        self._attach(pd="no")
        self.helper.step()
        self.clock.advance(5.1)
        self.helper.step()
        self._add_usb_dev()
        self.helper.step()
        self.assertTrue(self.helper.we_forced_host)

        self.role.write_text("device\n", encoding="utf-8")
        self.helper.step()
        self.assertFalse(self.helper.we_forced_host)
        self.clock.advance(20.0)
        self.helper.step()
        self.assertEqual(self.role.read_text().strip(), "device")

    def test_cleanup_restores_device_only_when_forced_and_attached(self):
        self._attach(pd="no")
        self.helper.step()
        self.clock.advance(5.1)
        self.helper.step()
        self._add_usb_dev()
        self.helper.step()
        self.helper.cleanup()
        self.assertEqual(self.role.read_text().strip(), "device")


if __name__ == "__main__":
    unittest.main()
