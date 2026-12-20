# Cubot KingKong 11 · USB-C Host Mode / OTG Role Switch (`#25`, `#42`)

> **Status:** Partial on-device verification complete on `7.3.8-gb76e7b369464` / `7.3.8-ge50e1a9d50a8` (`630f127d4` + `287cb1379`, 2026-12-14): stock-DT `port0 -> 11210000.usb0-role-switch` swnode linkage, `tcpci_mt6375` vendor-alert IRQ fix, live TCPM `SNK_READY` (`port0-partner`, `orientation=normal`, `1.5A`) with automatic `usb-role` switching, manual `device -> host -> device` switching, and `usb0` gadget SSH recovery are verified on silicon; untethered physical OTG peripheral enumeration and 5 V VBUS boost remain open (`#25`, `#42`).

## Stock Hardware Verification (`vendor_boot_a` DTB + `dtbo_a`)

Verified directly from the archived stock Cubot KingKong 11 (`KINGKONG_11`) `vendor_boot_a.bin` FDT and `dtbo_a.bin`:

- **USB2 controller (`/soc/usb0@11210000`):** MediaTek MUSB HDRC (`mediatek,mt6855-usb20`) wired with `dr_mode = "otg"`, `usb-role-switch`, `phys = <&u2port0 PHY_TYPE_USB2>`, and an OF graph endpoint to the role switch.
- **Type-C Port Controller (`i2c@11b20000/mt6375@34/tcpc`, I2C5 slave `0x4e`):** MT6375 TCPC (VID `0x29cf`, PID `0x6375`), `tcpc,role_def = <5>` (DRP with Try.SNK), `tcpc,rp_level = <0>` (default USB Rp — differs from `beryl`'s 1.5 A Rp), shared PMU interrupt on GPIO `7` (`IRQ_TYPE_LEVEL_LOW`, also confirmed in `dtbo_a` fragment 31 `subpmic_pmu_eint`).
- **Host VBUS 5 V boost (`i2c@11b20000/mt6375@34/chg/otg` + `/soc/extcon_usb`):** Stock DT models the MT6375 buck-boost stage as a child regulator under `mt6375@34/chg`:
  - `regulator-compatible = "mt6375,otg-vbus"`, `regulator-name = "usb-otg-vbus"`
  - `regulator-min-microvolt = <4850000>`, `regulator-max-microvolt = <5500000>` (`4.85–5.5 V`)
  - `regulator-min-microamp = <500000>`, `regulator-max-microamp = <2400000>` (`0.5–2.4 A`)
  - Consumed by MediaTek's out-of-tree `/soc/extcon_usb` (`vbus-supply`, `vbus-voltage = 5.0 V`, `vbus-current = 1.8 A`).
  - Note: the Southchip `SC853x` (`i2c3 @ 0x61`) is a 2:1 direct-charge pump (`primary_dvchg`) for high-voltage charging only and does **not** source host-mode OTG VBUS.

## Host VBUS Supply Path & DT Regulator Audit (`#42`)

- **Why there is no `otg-vbus` regulator node in `mt6855-cubot-kingkong-11.dts`:**
  - This kernel tree (`v7.3.8`) has **no upstream MT6375 MFD or `mt6375-regulator` driver** (unlike `mt6360`/`mt6370`).
  - Mainline `drivers/usb/musb/mediatek.c` does not parse or request a `vbus-supply` regulator property.
  - Rather than inventing an unbacked DT binding, no standalone `otg-vbus` regulator node is added to the board DTS.
- **How 5 V host VBUS is actually driven in this tree:**
  - `drivers/usb/typec/tcpm/tcpci_mt6375.c` (added in `#25`) drives the MT6375 OTG boost directly over I2C5 slave `0x34` inside `tcpci_data.set_vbus = mt6375_set_vbus()` (`mt6375_otg_enable()` / `mt6375_otg_disable()`):
    1. Unlocks PMU test mode (`TM_PAS_CODE1` `0x07 = 0x69`), switches buck-boost control registers (`CHG_TOP2` `0x21`, `CHG_DUMY0` `0x35`, `CHG_HD_BUCK5` `0x40`, `CHG_VSYS` `0x29`) to boost mode, then re-locks `0x07 = 0x00`.
    2. Programs `OTG_V` (`0x31` `[5:0]` = `26` → `4.85 V + 25 mV * (26 - 20) = 5.00 V`) and `OTG_C` (`0x32` `[2:0]` = `4` → `1.8 A`).
    3. Sets `CHG_TOP1` (`0x20`) bit 2 (`MT6375_MSK_OTG_EN`) to enable VBUS output (and clears it on disable or probe cleanup).
  - **Shared-register watch item:** `mt6375-battery` (`i2c5 @ 0x34`) toggles `CHG_TOP1` (`0x20`) bit 0 (`CHG_EN`) while `tcpci_mt6375` toggles `CHG_TOP1` (`0x20`) bit 2 (`OTG_EN`) via separate read-modify-write transfers over the same I2C5 adapter. Under normal mutually exclusive sink/source transitions this is safe, but concurrent `charge_enable` writes during OTG boost should be avoided until unified under an MT6375 MFD regmap.

## Defconfig Host-Side Symbol Audit (`#25`, `#42`)

`arch/arm64/configs/omnipha_mt6855_defconfig`:

| Symbol | Setting | Notes |
|---|---|---|
| `CONFIG_USB_MUSB_HDRC` / `CONFIG_USB_MUSB_DUAL_ROLE` / `CONFIG_USB_MUSB_MEDIATEK` | `=y` | Dual-role MUSB compiles both host (`musb_host.o`) and gadget (`musb_gadget.o`); `CONFIG_USB_MUSB_HDRC_HCD` does **not** exist in `v7.3.8`. |
| `CONFIG_USB_ROLE_SWITCH` / `CONFIG_TYPEC` / `CONFIG_TYPEC_TCPM` / `CONFIG_TYPEC_TCPCI` / `CONFIG_TYPEC_TCPCI_MT6375` | `=y` | Type-C connector class + TCPM state machine + MT6375 TCPC & OTG boost. |
| `CONFIG_USB_OTG` | `=y` | Core USB OTG support (`drivers/usb/core/{hub,hcd}.c`). |
| `CONFIG_USB_OTG_WHITELIST` | **N/A** | Symbol does **not** exist in `v7.3.8` (renamed upstream to `CONFIG_USB_OTG_PRODUCTLIST`). |
| `CONFIG_USB_OTG_PRODUCTLIST` | **unset** | Deliberately disabled (`# CONFIG_USB_OTG_PRODUCTLIST is not set`); enabling it rejects USB peripherals absent from `otg_productlist.h`. |
| `CONFIG_USB_STORAGE` / `CONFIG_USB_UAS` | `=y` | Built-in USB Mass Storage (BBB) and USB Attached SCSI (UAS) for flash drives / SSD enclosures. |
| `CONFIG_USB_HID` / `CONFIG_HID_GENERIC` / `CONFIG_USB_HIDDEV` / `CONFIG_HIDRAW` | `=y` | Standard USB keyboards/mice plus `/dev/usb/hiddevX` and `/dev/hidraw*` raw USB HID interfaces. |
| `CONFIG_VFAT_FS` / `CONFIG_EXFAT_FS` + `CONFIG_NLS_{CODEPAGE_437,ISO8859_1,UTF8}` | `=m` / `=y` | FAT32 / exFAT USB flash-drive filesystem modules with built-in required NLS codepages. |
| `CONFIG_USB_CONFIGFS_F_HID` / `CONFIG_USB_F_HID` | `=y` | ConfigFS HID gadget function (alongside ECM/ACM/RNDIS/FFS/mass-storage). |
| `CONFIG_USB_ACM`, `CONFIG_USB_SERIAL_*`, `CONFIG_USB_USBNET`, `CONFIG_USB_NET_*`, `CONFIG_USB_RTL8152` | `=m` | Host CDC-ACM, USB-serial (FTDI/CP210x/CH341), and USB Ethernet adapters. |

## Design & Gadget SSH Non-Regression

- `drivers/usb/musb/mediatek.c` honors `role-switch-default-mode = "peripheral"` on `&usb0` so cold boot initializes MUSB + T-PHY in `USB_ROLE_DEVICE` via `usb_role_switch_set_role()`, preserving the initramfs CDC-ECM (`usb0` `172.16.42.1/24`) + CDC-ACM (`ttyGS0`) gadget SSH path without regression.
- When a passive USB-C OTG / USB-A host adapter (`Rd` on CC) is attached, TCPM detects `Rd`, calls `tcpci_mt6375.mt6375_set_vbus(source=true)` to enable the 5.0 V / 1.8 A OTG boost, and switches the MUSB role switch to `host`.

## Userspace Role-Switch & Type-C Sysfs Paths

Two distinct sysfs interfaces exist post-probe; they do **not** have identical effects on VBUS:

1. **USB Role Switch class (`/sys/class/usb_role/11210000.usb-role-switch/`):**
   - Registered by `drivers/usb/musb/mediatek.c` (`mtk_otg_switch_init()`, `allow_userspace_control = true`).
   - `role` (read/write): accepts `host`, `device`, or `none`.
   - **Important:** Writing `host` here invokes `mtk_otg_switch_set()` directly (reconfigures MUSB + T-PHY only) and does **not** invoke `tcpci_mt6375`'s `mt6375_set_vbus()`. Use this only for manual controller role testing or with externally powered hubs; do not expect 5 V VBUS sourcing from a bare `usb_role` write alone.
   - Note: on non-ACPI ARM64 kernels (`v7.3.8`), `drivers/usb/typec/port-mapper.c` is not built (`typec-$(CONFIG_ACPI) += port-mapper.o`), so `connector` / `usb-role-switch` component symlinks are ACPI-only. Instead, `fw_devlink` exposes `/sys/devices/platform/soc/11210000.usb0/consumer:typec:port0` and `/sys/class/typec/port0/supplier:platform:11210000.usb0`.
2. **USB Type-C Connector class (`/sys/class/typec/port0/`):**
   - Registered by `tcpm` for `mt6375_tcpc` (`power-role = "dual"`, `data-role = "dual"`, `try-power-role = "sink"`, `pd-disable`, `typec-power-opmode = "default"`).
   - On stock `vendor_boot_a` FDT boots, `drivers/power/supply/mt6375-battery.c` attaches `PROPERTY_ENTRY_REF_ARRAY("usb-role-switch", ...)` (`SOFTWARE_NODE_REFERENCE(of_fwnode_handle(usb_np))`) to `/sys/kernel/software_nodes/mt6375-tcpc/connector`, so `tcpm_register_port()`'s `fwnode_usb_role_switch_get(tcpc->fwnode)` resolves `11210000.usb0-role-switch` directly.
   - `port_type` (read/write): shows `[dual] source sink`. Writing `source` forces Source/DFP (`Rp` on CC, enabling 5 V VBUS via `mt6375_set_vbus()` once a sink attaches); writing `dual` restores DRP toggling; writing `sink` forces Sink/UFP.
   - `preferred_role` (read/write): initialized to `sink` (`try-power-role = "sink"`). Accepts `source`, `sink`, or `none` via `tcpm_try_role()`.
   - `power_role` (read, shows `source [sink]` / `[source] sink`): live writes return `-EIO` while `pd-disable` is set (`power_role_store()` requires `TYPEC_PWR_MODE_PD`).
   - `data_role` (read/write, shows `host [device]` / `[host] device`): with `pd-disable`, `tcpm_dr_set()` only triggers a non-PD `PORT_RESET` swap when `preferred_role` differs from the current `power_role`.
   - `power_operation_mode` (read-only): `default` / `1.5A` / `3.0A` / `usb_power_delivery` — reports CC Rp advertisement from an attached charger/host (see `BATTERY.md`).
   - `orientation` (read-only): `normal` / `reverse` / `unknown`.
   - `supplier:platform:11210000.usb0` (`fw_devlink`) links `port0` to `/sys/devices/platform/soc/11210000.usb0`.

## Remaining Untethered Physical OTG Verification (`#25`, `#42`)

Steps 1–2 and manual role-switch recovery are already verified below; steps 3–4 remain **unmeasured** pending an untethered physical USB-C OTG adapter + downstream peripheral on bench:

1. Cold-boot the newly built kernel on `boot_a` with the USB-C cable attached to the host PC.
2. **Verify zero gadget regression:** confirm `usb0` (`172.16.42.1/24`) and key-only SSH over USB gadget still come up cleanly on cold boot, and inspect the Type-C / role-switch state:
   ```bash
   dmesg | grep -iE 'musb|tcpc|mt6375-tcpc|usb-role'
   cat /sys/class/usb_role/*/role
   grep -H '' /sys/class/typec/port0/{data_role,power_role,port_type,preferred_role,power_operation_mode,orientation}
   ```
3. **Verify USB-C host mode, VBUS 5 V, and class drivers (using WLAN SSH as control channel):** unplug the PC cable, attach a passive USB-C OTG adapter + USB flash drive (MSC/UAS) and/or USB HID keyboard/mouse:
   ```bash
   cat /sys/class/usb_role/*/role                                # expect: host
   cat /sys/class/typec/port0/{power_role,data_role}             # expect: [source] sink / [host] device
   cat /sys/class/power_supply/mt6375-usb/voltage_now            # check VBUS ~5000000 uV (or inline USB-C meter)
   lsusb -v 2>/dev/null | head -n 40
   ls -l /dev/sd* /dev/usb/hiddev* /dev/input/event* 2>/dev/null
   dmesg | tail -n 40
   ```
   Mount a read-only test partition on the USB stick and record sequential read throughput (`dd` / `hdparm`).
4. **Verify manual role-switch + clean peripheral return:** unplug the OTG adapter, reconnect the PC cable, confirm `role` returns to `device`, `mt6375` OTG boost turns off (`voltage_now` drops when unplugged), and CDC-ECM/ACM gadget SSH resumes cleanly.
5. Update `Documentation/kingkong-11/STATUS.md` `"USB (host)"` row with measured results and close `#25` / `#42`.

## Initial Hardware Probe (`2026-12-14`, `7.3.8-g25ba6febbc43`, rescue initramfs — pre-rollback)

Captured live on Cubot KingKong 11 (`KINGKONG_11`) before rolling back `boot_a` over the `#26` UFS regulator deferral:

- **MUSB dual-role + gadget non-regression:** `11210000.usb0` (`dr_mode = "otg"`) probed `musb-hdrc.2.auto` (`MUSB HDRC host driver`, USB bus 1 registered) AND defaulted cleanly to peripheral mode (`usb0=172.16.42.1/24` CDC-ECM + Dropbear SSH live).
- **Role-switch sysfs:** `/sys/class/usb_role/11210000.usb0-role-switch/role` = `device`.
- **Type-C TCPC (`mt6375-tcpc 5-004e`, irq 22):** `/sys/class/typec/port0/`: `power_role=source [sink]`, `data_role=host [device]`, `port_type=[dual] source sink`, `preferred_role=sink`, `power_operation_mode=default`, `orientation=unknown`.
- **Still pending full Debian cold boot (after `#26` UFS fix):** host-side module load check (`uas.ko`, `usb-storage`, `hid`), physical USB-C OTG adapter + USB device attachment, 5 V OTG VBUS boost measurement, and `lsusb` host enumeration proof (`#25`, `#42`).

## Live Re-Verification (`2026-12-14`, `7.3.8-gf63f3fcd3fd8`, Debian `forky`)

Measured over `wlan0` SSH on `7.3.8-gf63f3fcd3fd8` (`f63f3fcd3`, uptime `64–87 s`):

- **Role switch (`device -> host -> device`):**
  - `BEFORE`: `role=device`, `mode=b_peripheral`, `vbus="Vbus on, timeout 1100 msec"`, `mt6375-usb/voltage_now=5025000 µV`, `tcpm-source-psy-5-004e/voltage_now=0 µV` (`online=0`), `usb0=up`.
  - `echo host > /sys/class/usb_role/11210000.usb0-role-switch/role` (`rc=0`): `role=host`, `mode=a_wait_vrise`, `mt6375-usb/voltage_now=5006000 µV`, `usb1` (`1d6b:0002`, 480 Mbps root hub) active.
  - `echo device > /sys/class/usb_role/11210000.usb0-role-switch/role` (`rc=0`): `role=device`, `mode=b_peripheral`, `mt6375-usb/voltage_now=5031000 µV`, `usb0=up`, USB gadget SSH (`172.16.42.1`) recovered cleanly.
- **Stock-DT `port0 -> usb_role` swnode linkage state:**
  - `/sys/class/typec/port0/software_node` points to `/sys/kernel/software_nodes/mt6375-tcpc/connector` (`port_type=[dual] source sink`, `power_role=source [sink]`, `data_role=host [device]`, `preferred_role=sink`, `power_operation_mode=default`, `usb_typec_revision=1.2`, `usb_power_delivery_revision=3.0`).
  - Confirmed **no `usb-role-switch` symlink** under `/sys/class/typec/port0/` (stock DT `/soc/usb0@11210000/port/endpoint@0` points to unbound `/soc/extcon_usb`, and synthetic `mt6375-tcpc/connector` swnode has no `usb-role-switch` reference).
- **Physical OTG peripheral & 5 V VBUS boost:** no physical OTG peripheral attached (unit remained tethered to host PC USB port, so only `usb1` `1d6b:0002` root hub enumerated); 5 V OTG boost intentionally not forced while tethered to avoid back-powering host VBUS (`tcpm-source-psy-5-004e` `online=0`, `0 µV`). `#25` remains **OPEN**.

## Live Verification (`2026-12-14`, `7.3.8-g287cb1379eb1`, Debian `forky`, commits `630f127d4` + `287cb1379`)

- **Stock-DT `port0 -> 11210000.usb0-role-switch` linkage & `tcpci_mt6375` IRQ fix (`#25`):**
  - `mt6375-battery 5-0034` linked `mt6375-tcpc/connector` to `/soc/usb0@11210000` (`PROPERTY_ENTRY_REF_ARRAY("usb-role-switch", ...)`), creating `/sys/class/typec/port0/supplier:platform:11210000.usb0` (`status=available`, `waiting_for_supplier=0`) and `/sys/devices/platform/soc/11210000.usb0/consumer:typec:port0`.
  - Masking `VENDOR_DEFINED` (`BIT(15)`) in `TCPC_ALERT_MASK` (`0x0e7f`) and `MTMASK1..7 = 0x00` cleared the previously wedged `TCPC_ALERT=0x8003` (`0x10..0x11 = 0x0000`).
  - `/sys/kernel/debug/usb/tcpm-5-004e/log` confirmed live TCPM -> MUSB auto-switching: `PORT_RESET` (`t=12.721 s`, `usb-role 0`) -> `TOGGLING` (`t=13.655 s`) -> `SNK_ATTACH_WAIT` (`CC1=4`) -> `SNK_DEBOUNCED` -> `SNK_ATTACHED` (`t=13.862 s`, `Requesting mux state 1, usb-role 2, orientation 1`) -> `SNK_READY` (`5000 mV / 1500 mA`), automatically restoring `11210000.usb0-role-switch/role=device` and USB gadget SSH; `port0-partner` registered (`orientation=normal`, `power_operation_mode=1.5A`).
- **Host defconfig, power-supply telemetry, and role-switch regression (`#42`):**
  - Live `/proc/config.gz` verified: `CONFIG_USB_UAS=y`, `CONFIG_HIDRAW=y`, `CONFIG_NLS_CODEPAGE_437=y`, `CONFIG_NLS_ISO8859_1=y`, `CONFIG_NLS_UTF8=y`, `CONFIG_USB_OTG=y`, `CONFIG_USB_STORAGE=y`, `CONFIG_USB_HID=y`, `CONFIG_HID_GENERIC=y`, `CONFIG_USB_HIDDEV=y`, `CONFIG_USB_CONFIGFS_F_HID=y`, `CONFIG_USB_F_HID=y`, `# CONFIG_USB_OTG_PRODUCTLIST is not set`; vermagic-matched `vfat.ko`/`exfat.ko`/`cdc-acm.ko`/`usbnet.ko`/`r8152.ko` installed (`modprobe -n` OK).
  - Power-supply readings (tethered to host PC; 5 V OTG boost intentionally not forced while tethered): `tcpm-source-psy-5-004e` now live (`online=1`, `usb_type=[C]`, `voltage_now=5000000 µV`, `current_now=1500000 µA`, `current_max=1500000 µA`); `mt6375-usb` (`online=1`, `voltage_now=4993000–5025000 µV`, `current_now=415000–505000 µA`, `input_current_limit=2000000 µA`).
  - Manual role-switch regression `device` (`b_peripheral`) -> `host` (`write_rc=0`, `a_wait_vrise`, `usb1` `1d6b:0002` 480 Mbps) -> `device` (`write_rc=0`, `b_peripheral`, `usb0=up`, USB gadget SSH recovered cleanly).
- **Remaining physical hardware gap:** untethered passive USB-C OTG adapter + downstream USB mass-storage/HID enumeration (`lsusb`, `dmesg`, mount + read throughput) and untethered 5 V OTG VBUS boost measurement (`#25`, `#42` remain **OPEN**).

## Forced-Host Root Cause & `7.3.8-00071-g9d5b2db374d1` Fix (`2026-12-20`, `#111`, `#88`)

- **Reproduced on `7.3.8-00056-g845a69a53e29` (boot `230fbb80`, 1.5 A charger attached on CC2 — OTG boost intentionally NOT forced):**
  - Baseline: `Power=0xe0`, `IntrRxE=0x00fe`, `IntrTxE=0x00ff`, `IntrUsbE=0xf7`, `DevCtl=0x99`, `U2PHYDTM0=0x02000000`, `U2PHYDTM1=0x00003f2e`, `role=device`, `udc=musb-hdrc.2.auto`, `hl1280` (`i2c3 @ 0x42`) routing D+/D- to USB (`0x04=0x98`, `0x05=0x18`, `0x06=0x05`).
  - After `echo "" > UDC`: `musb_gadget_stop()` -> `musb_stop()` cleared `IntrRxE=0x0000`, `IntrTxE=0x0000`, `IntrUsbE=0x00`, `DevCtl=0x98`, `Power=0xa0`.
  - After `echo host > role`: `U2PHYDTM1=0x00003f2c` (`RG_IDDIG=0`), `DevCtl=0x19` (`t=0.1 s`) -> `0x5d` (`t=0.6 s`, `HM=1 | FSDEV=1 | VBUS=11 | SESSION=1`), yet **`IntrRxE=0x0000`, `IntrTxE=0x0000`, `IntrUsbE=0x00`** remained masked so `MUSB_INTR_CONNECT` could never fire. `Power` read `0xe0` during host and `0xf0` after restoring `device` + `UDC`, and `debugfs/softconnect` stayed `0` (indicating stale `A_HOST`/`A_WAIT_BCON` state).
  - False charging UI cause: `mt6375-battery.c` derived `online` purely from `vbus_mv > 4000` (true during self-sourced ~5.0 V OTG boost), reporting `mt6375-usb/online=1`, `battery/online=1`, `battery/status=Not charging`, which caused UPower `line_power_mt6375_usb online: yes` and Deck charging UI. `tcpm_psy_get_online()` already returns `TCPM_PSY_OFFLINE` when `vbus_charge=false`.
- **Fixes in `9d5b2db37` (built as `7.3.8-00071-g9d5b2db374d1`, staged & flashed to `boot_a`, pending supervisor reboot):**
  - `drivers/usb/musb/mediatek.c`: `mtk_otg_switch_apply_role()` disconnects gadget (`musb_g_disconnect()`) or host root hub (`musb_root_disconnect()`), disarms IRQs, drops `SOFTCONN`, clears `DEVCTL`, calls `phy_power_on` + `phy_set_mode()` **before** setting `MUSB_DEVCTL_SESSION`, re-arms `INTRTXE`/`INTRRXE`/`INTRUSBE=0xf7`/`USB_L1INTM`, tracks `port1_status` / `vbuserr_retry` / `OTG_STATE_*`, restores `SOFTCONN` when returning to `device` with gadget bound, respects `lock_held` for `mode_store()`, and logs `role -> host` / `host -> device` register state.
  - `drivers/usb/musb/musb_gadget.c`: suppresses `MUSB_POWER_SOFTCONN` pullup and skips clobbering/stopping the active host controller in `musb_gadget_start()`/`musb_gadget_stop()` under `MUSB_OTG && is_host_active(musb)`.
  - `drivers/usb/typec/tcpm/tcpci_mt6375.c`: clears `MT6375_MSK_OTG_EN` before switching buck-boost back to buck in `mt6375_otg_disable()`, and calls `power_supply_changed()` on `mt6375-usb` when `otg_enabled` toggles.
  - `drivers/power/supply/mt6375-battery.c`: tracks `otg_active` from `CHG_TOP1` bit 2 (`OTG_EN`) and `CHG_STAT0 == 0x0f`, defines `mt6375_is_charger_online()`, reports `online=0` and `Discharging` during OTG boost (keeping raw `voltage_now` for diagnostics), refreshes OTG state immediately on `mt6375-usb/online` reads, and skips JEITA writes while `otg_active` is true.
- **Not yet measured on silicon (pending supervisor reboot + real peripheral):** booting `7.3.8-00071-g9d5b2db374d1`, live `role -> host` / `host -> device` dmesg lines (`IntrUsbE=0xf7`, `power_wr -> power_rd`), real USB-C OTG attach auto-switch, `lsusb` enumeration + read/keystroke, unplug gadget return, and Deck/UPower UI with OTG boost enabled (`#111`, `#88`).
