# Cubot KingKong 11 · PMIC Base (`#26`)

> **Status:** Repo-side implementation & kernel build prepared (`pending device verification` — blocked on active 12 h unattended soak `#22`/`#23` reaching `h=12`). Do not update `STATUS.md` until verified on-device after cold boot.

## Stock Hardware Verification (`vendor_boot_a` DTB + `dtbo_a` + `lk_a.bin`)

Verified directly from the archived stock Cubot KingKong 11 (`KINGKONG_11`) `vendor_boot_a.bin` FDT (`0x1596040`, 233,283 bytes), `dtbo_a.bin` (32,064 bytes), and `lk_a.bin`:

| Bus | Address / USID | IC | Stock role on KingKong 11 | Mainline tree status |
|---|---|---|---|---|
| SPMI (`spmi@1c804000`, SWINF2 `0x0880`, RCS EINT `222`) | USID `0x4` (`pmic@4`) | **MT6363** | Main PMIC: 10 BUCKs, 25 LDOs, AUXADC, `mt6363keys` | Live: `spmi-mtk-pmif`, `mtk-spmi-pmic`, `mt6363-regulator`, `mt6359-auxadc` (`mediatek,mt6363-auxadc`), `mt6363-keys` |
| SPMI (`spmi@1c804000`) | USID `0x5` (`second_pmic@5`) | **MT6369** | Sub-PMIC: `VBUCK1`, `VSRAM_CORE`, `VUSB`, `VIBR`, `VIO28`, `VFP`, `VTP`, `VMCH`, `VMC`, `VCN33_1/2`, `VAUD28`, `VANT18`, `VEFUSE`, codec/accdet | MFD bound (`mtk-spmi-pmic` chip ID probe); regulators placeholder (no upstream `mt6369-regulator` yet; `VSRAM_CORE` & `VCN33_*` remain driven by `mt6855-mfg-pwr` / `wmt_drv`) |
| SPMI (`spmi@1c804000`) | USID `0x9` (`mt6685_mfd`) | **MT6685** | Clock buffer + RTC (`base = 0x580`, `fg_init`/`fg_soc`/`ext_32k`) | Live: `mtk-spmi-pmic` + `rtc-mt6685` (`/dev/rtc0`) |
| I2C5 (`i2c@11b20000`, SPI `405`) | `0x34` / `0x1a` / `0x4e` | **MT6375** | Sub-PMIC: buck charger + ADC (`0x34`), fuel gauge BM (`0x1a`), USB Type-C TCPC (`0x4e`, GPIO `7` active-low IRQ) | Handled in `#24` (`mt6375-battery`) and `#25` (`tcpci_mt6375`) |
| I2C3 (`i2c@11db0000`, SPI `403`) | `0x61` | **Southchip SC853x** | 2:1 direct-charge pump (`primary_dvchg`, IRQ GPIO `6`) | Placeholder (high-voltage fast-charge only; 5 V charging runs on MT6375) |

### Board Differences vs Reference (`beryl`)

- **MT6363 keys (`mt6363keys`):** Stock KingKong 11 `vendor_boot_a` DTB and `dtbo_a` fragment 38 wire `power` to `KEY_POWER` (`0x74`) and `home` to `KEY_VOLUMEDOWN` (`0x72`), with `KEY_VOLUMEUP` (`0x73`) on the AP keypad (`mtk-kpd`). On `beryl`, `home` is `KEY_VOLUMEUP` and `KEY_VOLUMEDOWN` is on `mtk-kpd`. `mt6363-keys` reads `linux,keycodes` per board from DT.
- **Touch supply:** KingKong 11 uses a Chipone ICNL9922C SPI3 touchscreen powered via GPIOs `106`/`107` rather than MT6369 `VTP`.

### Complete Hardware Key Mapping & Stock Debounce Resolution (`#26` / `#40`)

Verified from stock `vendor_boot_a` FDT, `dtbo_a` fragments 27/28/32/38, and `yft_customkey_f1.ko` disassembly:

| Physical button | Hardware path | Stock DT / driver | Linux keycode | Debounce | Mainline status |
|---|---|---|---|---|---|
| Power | MT6363 PMIC `PWRKEY` (SPMI USID 4) | `mt6363keys/power` | `KEY_POWER` (`116` / `0x74`, wakeup) | PMIC HW | Wired (`mt6363-keys`, `CONFIG_INPUT_MT6363_KEYS=y`) |
| Volume Down | MT6363 PMIC `HOMEKEY` (SPMI USID 4) | `mt6363keys/home` (KK11 maps `HOMEKEY` to `KEY_VOLUMEDOWN`; `beryl` uses `KEY_VOLUMEUP`) | `KEY_VOLUMEDOWN` (`114` / `0x72`) | PMIC HW | Wired (`mt6363-keys`) |
| Volume Up | AP keypad `kp@1c00e000` (`mtk-kpd`) | `dtbo_a` fragment 38 `hw-init-map[0] = 0x73` | `KEY_VOLUMEUP` (`115` / `0x73`) | `0x400` = `1024` ticks @ `32 kHz` = **`32 ms`** (KPD HW register, not `1024 ms`) | AP `mtk-kpd` node/driver not wired yet |
| Rugged custom key | AP `GPIO60` (`0x3c`, active-low) | `dtbo_a` fragments 27/28 (`yft_customkey_f1`) + `yft_customkey_f1.ko` (`cmp raw, #0; cset eq` → active-low; emits `0x3b`) | `KEY_F1` (`59` / `0x3b`, wakeup) | `debounce = <0x3c 0x0a>` → index 1 = **`10 ms`** (`10000 µs` HW / 10 ms SW fallback) | Repo-wired (`gpio-keys`, `CONFIG_KEYBOARD_GPIO=y`, `debounce-interval = <10>`) |
| AEE MRDUMP ext reset | AP `GPIO13` (`0x0d`) | `dtbo_a` fragment 32 (`target = mrdump_ext_rst`) | N/A (MediaTek AEE crash-dump trigger, **not** custom key) | `0x7d000` = `512000 µs` (`512 ms`) | Not needed on mainline |

## Live vs Placeholder Rails (MT6363)

All 35 MT6363 BUCK/LDO regulators are registered by mainline `drivers/regulator/mt6363-regulator.c`:

- **Live & protected (`regulator-always-on` in board DT):** `vbuck1`–`vbuck7`, `vs1`–`vs3`, `vsram-cpub`, `vsram-cpul`, `vsram-digrf`, `vsram-modem`, `va12-1`, `va12-2`, `va15`, `vaux18`, `vcn13`, `vcn15`, `vemc`, `vio0p75`, `vio18`, `vm18`, `vrf12`, `vtref18`, `vufs12`, `vufs18` (protects CPU/DRAM/UFS/Wi-Fi/GPU rails from `regulator_late_cleanup()`).
- **Placeholder (no active consumer in mainline DT):** `vsram-apu`, `vsram-cpum`, `vsram-mdfe`, `vrf0p9`, `vrf13`, `vrf18`, `vrf-io18` (and all MT6369 rails).

## Pending On-Device Verification (after 12 h soak finishes)

1. Cold-boot the newly built kernel on `boot_a`.
2. Verify SPMI controller and MFD bindings in `dmesg`:
   ```bash
   dmesg | grep -iE 'spmi|mtk-spmi-pmic|mt6363|mt6369|mt6685'
   ls -la /sys/bus/spmi/devices/
   ```
3. Verify MT6363 regulators, AUXADC IIO channels, and MT6685 RTC:
   ```bash
   ls /sys/class/regulator/
   for r in /sys/class/regulator/regulator.*; do
       printf '%s: %s (%s uV, %s)\n' "$(basename "$r")" "$(cat "$r/name")" "$(cat "$r/microvolts" 2>/dev/null || echo n/a)" "$(cat "$r/state" 2>/dev/null || echo n/a)"
   done | grep mt6363
   ls /sys/bus/iio/devices/iio:device*/
   hwclock -r -f /dev/rtc0
   ```
4. Verify MT6363 POWER (`KEY_POWER`) and VOLUME DOWN (`KEY_VOLUMEDOWN`) key events:
   ```bash
   grep -H '' /sys/class/input/event*/device/name
   evtest /dev/input/eventX   # press POWER and VOL-DOWN, confirm KEY_POWER (116) & KEY_VOLUMEDOWN (114)
   ```
5. Confirm no regression on UFS, Wi-Fi (`wlan0`), GPU (`mt6855-mfg-pwr`), display (`deck`), and USB gadget SSH.
6. Update `Documentation/kingkong-11/STATUS.md` with a measured `PMIC` row and close `#26`.

## Initial Hardware Probe & Rollback Evidence (`2026-12-14`, `7.3.8-g25ba6febbc43`, rescue initramfs)

Flashed `7.3.8-g25ba6febbc43` (`25ba6febb`) to `boot_a` (rolled back immediately to last-known-good `7.3.8-g4906f547ef70`, SHA-256 `db07f4e9f757848615b496b3d5c18bed7e1e0d0d021da0704a1710e9de192a5a`, because UFS deferred on MT6363 regulator phandles — see below). Captured live on-silicon before rollback:

- **SPMI controller (`1c804000.spmi`):** `spmi-mtk` probed cleanly (`spmi-0`, bootloader-enabled SPMI clocks on stock `vendor_boot_a` DTB).
- **SPMI MFD bindings (`/sys/bus/spmi/devices/`):**
  - `0-04` (**MT6363**): `SPMI bound, CID=0x6340`
  - `0-05` (**MT6369**): `SPMI bound, CID=0x6921`
  - `0-09` (**MT6685**): `SPMI bound, CID=0x2800`
- **MT6363 AUXADC:** `1c804000.spmi:pmic@4:mt6363-auxadc` bound `mt6359-auxadc` -> `/sys/bus/iio/devices/iio:device0` (`MT6363`).
- **MT6363 Keys:** `mt6363-keys` bound `/dev/input/event0` (`TOPSTATUS=0x1e, power=116 home=114`); physical button press via `evtest` still pending full Debian boot.
- **MT6685 RTC:** `mt6685-rtc` bound `/dev/rtc0` (`MT6685 RTC time 2010-01-02T00:53:14`, `date`/`time` readable via `/sys/class/rtc/rtc0/`).
- **MT6363 Regulators — 2 bugs root-caused on hardware & fixed in tree (pending next cold boot):**
  1. **UFS `-EPROBE_DEFER` blocker:** stock `vendor_boot_a` `ufshci@112b0000` references `vcc-supply` (`VEMC`, phandle `0x73`), `vccq-supply` (`VUFS12`, `0x79`), and `vccq2-supply` (`VUFS18`, `0x74`) under `pmic@4/regulators/`. Because `mt6363-regulator` had `config.of_node = NULL` on stock DTB, `ufshcd_get_vreg` deferred indefinitely (`-517`) and dropped to rescue initramfs. Fixed in `drivers/regulator/mt6363-regulator.c` by binding each regulator to its stock uppercase DT child node (`of_get_regulator_init_data` + `always_on` for boot-enabled rails).
  2. **Register base offset `0x30`:** upstream `mt6363-regulator.h` offsets (`MT6363_RG_BUCK0_EN_ADDR = 0x210`, `VBUCK5_VOSEL = 0x221`) are relative to `reg = <0x30>` (matching real hardware `0x240`/`0x251` in `mt6855-mfg-pwr.c`), not `0x0`. Fixed in both `mt6363-regulator.c` default fallback and `mt6855-cubot-kingkong-11.dts` (`regulator@30`).
