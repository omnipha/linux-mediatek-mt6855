# Cubot KingKong 11 · USB-A Host Mode / OTG Role Switch (`#25`)

> **Status:** Repo-side driver, DT, defconfig, and build prepared (`pending device verification` — blocked on active 12 h unattended soak `#22`/`#23` reaching `h=12`). Do not update `STATUS.md` until verified on-device after cold boot.

## Stock Hardware Verification (`vendor_boot_a` DTB + `dtbo_a`)

Verified directly from the archived stock Cubot KingKong 11 (`KINGKONG_11`) `vendor_boot_a.bin` FDT and `dtbo_a.bin`:

- **USB2 controller (`/soc/usb0@11210000`):** MediaTek MUSB HDRC (`mediatek,mt6855-usb20`) wired with `dr_mode = "otg"`, `usb-role-switch`, `phys = <&u2port0 PHY_TYPE_USB2>`, and an OF graph endpoint to the role switch.
- **Type-C Port Controller (`i2c@11b20000/mt6375@34/tcpc`, I2C `0x4e`):** MT6375 TCPC (VID `0x29cf`, PID `0x6375`), `tcpc,role_def = <5>` (DRP with Try.SNK), `tcpc,rp_level = <0>` (default USB Rp — differs from `beryl`'s 1.5 A Rp), shared PMU interrupt on GPIO `7` (`IRQ_TYPE_LEVEL_LOW`, also confirmed in `dtbo_a` fragment 31 `subpmic_pmu_eint`).
- **Host VBUS 5 V boost (`mt6375@34/chg/otg` + `/soc/extcon_usb`):** MT6375 buck-boost regulator `mt6375,otg-vbus` (`4.85–5.5 V`, `0.5–2.4 A`), configured by stock `extcon_usb` to `5.0 V / 1.8 A` (`0x4c4b40` uV, `0x1b7740` uA).

## Design & Gadget SSH Non-Regression

- `omnipha_mt6855_defconfig` switches `CONFIG_USB_MUSB_GADGET=y` → `CONFIG_USB_MUSB_DUAL_ROLE=y` and enables `CONFIG_USB_ROLE_SWITCH=y`, `CONFIG_TYPEC=y`, `CONFIG_TYPEC_TCPM=y`, `CONFIG_TYPEC_TCPCI=y`, `CONFIG_TYPEC_TCPCI_MT6375=y`, plus host class drivers (`CONFIG_USB_STORAGE=y`, `CONFIG_USB_HID=y`, `CONFIG_HID_GENERIC=y`, `CONFIG_USB_ACM=m`, `CONFIG_USB_SERIAL_*=m`, `CONFIG_USB_NET_*=m`).
- `drivers/usb/musb/mediatek.c` honors `role-switch-default-mode = "peripheral"` on `&usb0` so cold boot initializes MUSB + T-PHY in `USB_ROLE_DEVICE` via `usb_role_switch_set_role()`, preserving the initramfs CDC-ECM (`usb0` `172.16.42.1/24`) + CDC-ACM (`ttyGS0`) gadget SSH path without regression.
- When a USB-C OTG / USB-A host adapter is attached, `tcpci_mt6375` detects `Rd`, enables the MT6375 5.0 V / 1.8 A OTG boost (`0x34:0x20/0x31/0x32`), and switches the MUSB role switch to `host`.

## Pending On-Device Verification (after 12 h soak finishes)

1. Cold-boot the newly built kernel on `boot_a` with the USB-C cable attached to the host PC.
2. **Verify zero gadget regression:** confirm `usb0` (`172.16.42.1/24`) and key-only SSH over USB gadget still come up cleanly on cold boot, and inspect the Type-C / role-switch state:
   ```bash
   dmesg | grep -iE 'musb|tcpc|mt6375-tcpc|usb-role'
   cat /sys/class/usb_role/*/role
   grep -H '' /sys/class/typec/port0/{data_role,power_role,port_type,power_operation_mode}
   ```
3. **Verify USB-A host mode (using WLAN SSH as control channel):** unplug the PC cable, attach a USB-C OTG adapter + USB flash drive or USB HID keyboard/mouse, and verify enumeration + 5 V VBUS:
   ```bash
   cat /sys/class/usb_role/*/role                   # expect: host
   lsusb -v 2>/dev/null | head -n 40                # or ls /sys/bus/usb/devices/
   dmesg | tail -n 30                               # expect USB device + sdX or input/hidraw enumeration
   ```
4. Unplug the OTG adapter and reconnect the PC cable; confirm role returns to `device` and USB gadget SSH resumes.
5. Update `Documentation/kingkong-11/STATUS.md` `"USB"` row with measured host + gadget results and close `#25`.
