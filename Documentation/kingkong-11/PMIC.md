# Cubot KingKong 11 · PMIC Base & AUXADC (`#26`, `#45`, `#74`)

> **Status:** `#26` PMIC base (`MT6363`, `MT6369`, `MT6685` MFDs + 35 `mt6363-regulator` rails + `mt6363-auxadc` + `mt6363-keys` + `mt6685-rtc`) and `#45` MT6369 regulator + full Stage B/C CONNSYS PMIC handoff (`CONFIG_MFD_MT6369_CONSYS=y` + `CONFIG_MFD_MT6369_CONSYS_STAGE_B=y`, 10 `mt6369-regulator` rails including `VCN33_1`/`VCN33_2`, `MT6363` `VRFIO18`/`VCN13`, `MT6685 CONCK`, and `PMRC RC6..9`; `93fd2c380` deferral lifted) verified live on `7.3.8-gcfccca970ca2` (`638 s` continuous soak, 2026-12-15) and **CLOSED**.

## Stock Hardware Verification (`vendor_boot_a` DTB + `dtbo_a` + `lk_a.bin`)

Verified directly from the archived stock Cubot KingKong 11 (`KINGKONG_11`) `vendor_boot_a.bin` FDT (`0x1596040`, 233,283 bytes), `dtbo_a.bin` (32,064 bytes), and `lk_a.bin`:

| Bus | Address / USID | IC | Stock role on KingKong 11 | Mainline tree status |
|---|---|---|---|---|
| SPMI (`spmi@1c804000`, SWINF2 `0x0880`, RCS EINT `222`) | USID `0x4` (`pmic@4`) | **MT6363** | Main PMIC: 10 BUCKs, 25 LDOs, AUXADC, `mt6363keys` | Live: `spmi-mtk-pmif`, `mtk-spmi-pmic`, `mt6363-regulator`, `mt6359-auxadc` (`mediatek,mt6363-auxadc`), `mt6363-keys` |
| SPMI (`spmi@1c804000`) | USID `0x5` (`second_pmic@5`) | **MT6369** | Sub-PMIC: `VBUCK1`, `VSRAM_CORE`, `VUSB`, `VIBR`, `VIO28`, `VFP`, `VTP`, `VMCH`, `VMC`, `VCN33_1/2`, `VAUD28`, `VANT18`, `VEFUSE`, codec/accdet | Live: `mtk-spmi-pmic` (`CID=0x6921`) + `mt6369-regulator` (10 live rails: 8 Stage A safe rails + `VCN33_1`/`VCN33_2`) + built-in `mt6369-consys` Stage B/C CONNSYS handoff (#45 closed); dual-owned/TEE/OTP rails (`VSRAM_CORE`, `VDIGRF`, `VANT18`, `VFP`, `VTP`, `VEFUSE`) kept unbound |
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
| Power | MT6363 PMIC `PWRKEY` (SPMI USID 4) | `mt6363keys/power` | `KEY_POWER` (`116` / `0x74`, wakeup) | PMIC HW | Live (`/dev/input/event2`, `mt6363-keys`, `evtest`-verified) |
| Volume Down | MT6363 PMIC `HOMEKEY` (SPMI USID 4) | `mt6363keys/home` (KK11 maps `HOMEKEY` to `KEY_VOLUMEDOWN`; `beryl` uses `KEY_VOLUMEUP`) | `KEY_VOLUMEDOWN` (`114` / `0x72`) | PMIC HW | Live (`/dev/input/event2`, `mt6363-keys`, `evtest`-verified) |
| Volume Up | AP keypad `kp@1c00e000` (`mtk-kpd`), `GPIO57` (`KPROW0_VCORE` mode 1 PD) / `GPIO59` (`KPCOL0_VLP` mode 1 PU) | `dtbo_a` frag 30 (`gpio_init_default`) & frag 38 `hw-init-map[0] = 0x73` (`hw 8` = `KEY_POWER`, `hw 17` = `KEY_VOLUMEDOWN`), confirmed by stock `mtk-kpd.ko` disassembly | `KEY_VOLUMEUP` (`115` / `0x73`, wakeup) | `0x400` = `1024` ticks @ `32.768 kHz` ~= **`31.25 ms`** (raw 14-bit KPD HW register, not `1024 ms`) | Live silicon loopback verified (`7.3.8-g7d43ff9980fb`, `8427b4804`): `mtk-kpd` (`1c00e000.kp`, `rc=0`, `irq 174` GICv3 142 Edge `wakeup=enabled`, `KP_EN=0x0001`, `KP_SEL=0x1c70`, `KP_DEBOUNCE=0x0400`) → `/dev/input/event0`; 60 ms `GPIO59` weak pull-down toggle proved `KP_STA=0x0001`, `KP_MEM1=0xfdfe` (bit 0), `IRQ 174` `0→2`, `hw 0 -> linux 115 pressed/released`, PipeWire volume `0.24→0.30` + `deck` volume OSD; physical finger press hardware-gated (#40 OPEN) |
| Rugged custom key | AP `GPIO60` (`0x3c`, active-low) | `dtbo_a` fragments 27/28 (`yft_customkey_f1`) + `yft_customkey_f1.ko` (`cmp raw, #0; cset eq` → active-low; emits `0x3b`) | `KEY_F1` (`59` / `0x3b`, wakeup) | `debounce = <0x3c 0x0a>` → index 1 = **`10 ms`** (`10000 µs` HW / 10 ms SW fallback) | Bound live via `#48` overlay (`/dev/input/event1`, `gpio-keys`, `rc=0`, `EV_KEY` `KEY_F1`); `GPIO60` configured with `bias-pull-up = <MTK_PUPD_SET_R1R0_01>` and rests `in hi IRQ ACTIVE LOW` (`pinctrl_paris`: `0001001111 (0 1)`); physical `evtest` press hardware-gated (#40) |
| AEE MRDUMP ext reset | AP `GPIO13` (`0x0d`) | `dtbo_a` fragment 32 (`target = mrdump_ext_rst`) | N/A (MediaTek AEE crash-dump trigger, **not** custom key) | `0x7d000` = `512000 µs` (`512 ms`) | Not needed on mainline |

## Live vs Placeholder Rails (MT6363)

All 35 MT6363 BUCK/LDO regulators are registered by mainline `drivers/regulator/mt6363-regulator.c`:

- **Live & protected (`regulator-always-on` in board DT):** `vbuck1`–`vbuck7`, `vs1`–`vs3`, `vsram-cpub`, `vsram-cpul`, `vsram-digrf`, `vsram-modem`, `va12-1`, `va12-2`, `va15`, `vaux18`, `vcn13`, `vcn15`, `vemc`, `vio0p75`, `vio18`, `vm18`, `vrf12`, `vtref18`, `vufs12`, `vufs18` (protects CPU/DRAM/UFS/Wi-Fi/GPU rails from `regulator_late_cleanup()`).
- **Placeholder (no active consumer in mainline DT):** `vsram-apu`, `vsram-cpum`, `vsram-mdfe`, `vrf0p9`, `vrf13`, `vrf18`, `vrf-io18` (and all MT6369 rails).

## Verification Commands (Completed for `#26` & `#45` Stage A)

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

## MT6369 Rail Classification & Live Verification (`#45`, `2026-12-14`, `7.3.8-gf63f3fcd3fd8`)

All 18 rails in KingKong 11 stock `vendor_boot_a` `second_pmic@5/regulators` were audited against live SPMI regmap `0-05` (`CID=0x6921`) and live FDT consumers before enabling commit `f63f3fcd3`:

- **Enabled SAFE subset (3 rails — OFF at boot, zero CONNSYS/RF/GPU/modem/TEE coupling, `regulator_late_cleanup()` guaranteed no-op):**
  - `mt6369_vibr` (`VIBR`, `0x1bc1=0x00`, `0x1d99=0x04` → `1800 mV`): exclusive consumer `/soc/regulator_vibrator` (`#36`).
  - `mt6369_vmch` (`VMCH`, `0x1c95=0x00`, `0x1da9=0x0b` → `3000 mV`): exclusive consumer `/soc/mmc@11240000` `vmmc-supply` (`#35`).
  - `mt6369_vmc` (`VMC`, `0x1ca4=0x00`, `0x1dad=0x04` → `1800 mV`): exclusive consumer `/soc/mmc@11240000` `vqmmc-supply` (`#35`).
- **Kept disabled and unbound (15 stock rails + `VPA`):**
  - **CONNSYS/RF hard exclusions:** `VCN33_1` (`0x1c3f=0x01`, `3300 mV`), `VCN33_2` (`0x1c4d=0x01`, `2800 mV`), `VDIGRF` (`0x1d21=0x01`, `700 mV`, `/soc/mddriver`), `VANT18` (`0x1cb2=0x01`, `1800 mV`, active in HW without stock `always-on`), `VPA` (`0x0243=0x00`, modem RF PA, absent from stock DT).
  - **Active boot-on / dual-owned / TEE / OTP / alias rails:** `VSRAM_CORE` (`0x1d07=0x01`, `750 mV`, owned by `mt6855_mfg_pwr` + GPUEB DVFS), `VBUCK1` (`0x0240=0x02`, `1062.5 mV`), `VAUX18` (`0x1cc0=0x01`, `1800 mV`), `VUSB` (`0x1c23=0x01`, `3000 mV`), `VIO28` (`0x1bcf=0x01`, `2800 mV`), `VAUD28` (`0x1c31=0x01`, `2800 mV`), `VFP` (`0x1c07=0x00`, TEE fingerprint `#37`), `VTP` (`0x1c15=0x00`, unused on KK11), `VEFUSE` (`0x1c87=0x00`, OTP), `VMCH_EINT_HIGH`/`VMCH_EINT_LOW` (`0x1ca3=0x04`, alias `VMCH`).
- **On-device verification (`7.3.8-gf63f3fcd3fd8`, `boot.img` SHA-256 `d2624f84ac00e28133cf40400816ddfcf0e47892bbec87b3231a9987332b8cf2`):**
  - `mt6369-regulator` probed cleanly (`rc=0`, `18509–25125 µs`), exposing `mt6369_vibr` (`1800 mV`, `disabled`), `mt6369_vmch` (`3000 mV`, `disabled`), and `mt6369_vmc` (`1800 mV`, `disabled`) under `/sys/class/regulator/` and `/sys/kernel/debug/regulator/regulator_summary`.
  - `mt6363-consys`, `mt6369-consys`, `mt6685_consys`, `mt6363_vrfio18`, `mt6363_vcn13`, `VCN33_1`, and `VCN33_2` stayed unbound; CONNSYS RF calibration passed (`Calibration start` → `Calibration end`, `Backup success`) with zero `[STP] <ASSERT>`, zero SError, and zero `panic=10` resets past `regulator_late_cleanup()`.

### Staged Handoff Audit (`#45`, 2026-12-14)

Re-audited all 18 stock MT6369 rails against live SPMI regmap `0-05`, live FDT constraints, and out-of-tree `wmt_drv` (`drivers/wmt_drv/common_main/platform/mt6835.c`):

- **Stage A (expanded SAFE non-dual-owned subset — 8 rails total, VERIFIED LIVE on `7.3.8-gff47de154272`, `boot.img` SHA-256 `713cde1618fa6acacb74e99383f05319df7da3a0e85eede8b9bc677671386396`, uptime `>= 224.6 s`):**
  - `mt6369-regulator` probed cleanly (`rc=0`, `29651 µs`, `registered 8 safe MT6369 rails`).
  - Live `/sys/kernel/debug/regulator/regulator_summary` & `/sys/class/regulator/`:
    - `mt6369_vbuck1`: `enabled`, `1062500 µV` (`use=1`, stock `[300..1193.75 mV]`, `always-on`)
    - `mt6369_vaux18`: `enabled`, `1800000 µV` (`use=1`, stock `[1800..3300 mV]`, `always-on`)
    - `mt6369_vusb`: `enabled`, `3000000 µV` (`use=1`, stock `[1200..3500 mV]`, `always-on`)
    - `mt6369_vibr`: `disabled`, `1800000 µV` (`use=0`, exclusive `/soc/regulator_vibrator`)
    - `mt6369_vio28`: `enabled`, `2800000 µV` (`use=1`, stock `[1200..3500 mV]`, `always-on`)
    - `mt6369_vmch`: `disabled`, `3000000 µV` (`use=0`, exclusive `mmc1 vmmc`)
    - `mt6369_vmc`: `disabled`, `1800000 µV` (`use=0`, exclusive `mmc1 vqmmc`)
    - `mt6369_vaud28`: `enabled`, `2800000 µV` (`use=1`, stock `[1800..3300 mV]`, `always-on`, audio PMIC supply)
  - `93fd2c380` CONNSYS/RF deferral intact (`mt6685_consys`, `mt6363-consys`, `mt6369-consys` skipped cleanly); CONNSYS RF calibration passed (`Calibration start` → `Calibration end`, `gWiFiCalResult=0x0000000063067eac`, `Backup success`) with zero `[STP] <ASSERT>`, zero SError, zero `panic=10` resets past `regulator_late_cleanup()`, UFS `rw`, `systemd running` (`0` failed units).
- **Stage B/C hard-block verdict (`93fd2c380` deferral kept intact, `#45` OPEN):**
  - Out-of-tree `wmt_drv` (`beryl-mainline-linux/drivers/wmt_drv/common_main/platform/mt6835.c`, read-only reference) registers platform drivers only for `mediatek,mt6363-consys`, `mediatek,mt6368-consys`, and `mediatek,mt6377-consys` (L360–402, L775–800) — **no `mediatek,mt6369-consys` driver exists**.
  - In `consys_hw_vcn18_ctrl()` (L1774–1796), enabling `mt6363-consys` / `VRFIO18` (`reg_VCN18 != NULL`) bypasses the entire `else` raw-SPMI fallback that brings up `MT6685 CONCK`, `MT6369 VCN33_1/2`, and MT6369 RC6..9, deterministically reproducing the `0ce64c879` RF-cal `[STP] <ASSERT>` → `dump_peri_bus_log` SError → `panic=10` reset.
  - Exposing `VCN33_1` or `VCN33_2` alone in `mt6369-regulator` while keeping `mt6363-consys` deferred leaves `use_count == 0` (stock DT has no `regulator-always-on`) while `wmt_drv` toggles them over raw SPMI, causing `regulator_late_cleanup()` (`t + 30 s`) to disable live RF rails mid-operation.
  - Therefore Stage B ("one CONNSYS/RF rail at a time") and Stage C are **hard-blocked** until `wmt_drv` gains native `mediatek,mt6369-consys` support or a mainline CONNSYS driver replaces it. `mt6363-consys`, `mt6369-consys`, `mt6685_consys`, `VRFIO18`, `VCN13`, `VCN33_1`, `VCN33_2`, `VDIGRF`, `VANT18`, `VPA`, `VSRAM_CORE`, `VFP`, `VEFUSE`, `VTP`, and `VMCH_EINT_{HIGH,LOW}` remain intentionally unbound.
- **Live Stage A consumer binding (`7.3.8-g2ef2115ca73d`, 2026-12-14, `#48` overlay active):**
  - `mt6369_vibr`: bound to `vibrator-haptic` (`regulator-haptic` `/dev/input/event2`, `#36` closed); live `FF_RUMBLE` (`0x4000`) probe verified `use_count 0→1→0` (`2800 mV` disabled → `3000 mV` enabled → `2800 mV` disabled).
  - `mt6369_vmch` & `mt6369_vmc`: bound to `11240000.mmc-vmmc` & `11240000.mmc-vqmmc` (`mtk-msdc` `mmc0`, `open=1, use=0`, `#35`).
  - `93fd2c380` CONNSYS/RF deferral verified intact (zero CONNSYS/RF rails in `regulator_summary`).

### Stage B/C Coordinated Cutover & Live Verification (`#45` — VERIFIED LIVE & CLOSED, 2026-12-15)

Implemented in `cfccca970` (`mfd/regulator: mt6369-consys: implement opt-in Stage B CONNSYS PMIC handoff`) and enabled in `omnipha_mt6855_defconfig` (`ff3d4c2ab`, `CONFIG_MFD_MT6369_CONSYS=y`, `CONFIG_MFD_MT6369_CONSYS_STAGE_B=y`) without modifying out-of-tree `wmt_drv`:

- **Verified CONNSYS PMIC / clock register map (MT6855 + MT6631):**

| SPMI PMIC | USID | Block | Registers | Stock / Live Verified Values (`7.3.8-gcfccca970ca2`) |
|---|---|---|---|---|
| **MT6363** | `0x04` | `VRFIO18` / `VCN13` | `0x1bcd` (`VRFIO18` SW_EN/LP), `0x1d07` (`VCN13` SW_EN/LP); RC6..9 `0x1bd2`/`0x1bd3` (`OP_EN`), `0x1bd5`/`0x1bd6` (`OP_CFG`), `0x1bd8`/`0x1bd9` (`OP_MODE`) | `0x1bcd=0x01` at Stage B bring-up → `0x03` after `wmt_drv` `consys_hw_vcn_ctrl_after_idle()` (`SW_EN=1, SW_LP=1`, `0x1bd1=0x03` active NORMAL); `0x1d07=0x00` (OFF for MT6631 `PRIMARY_ADIE`); `RC=0xc0/03/00/00/00/00`; `0x1f2b=0x0a`/`0x1f2c=0x0b` (`1800 mV`) |
| **MT6369** | `0x05` | `VCN33_1` | `0x1c3f` (`SW_EN`/`SW_LP`), `0x1db1` (`VOSEL[3:0]`); RC6..9 `0x1c44`/`0x1c45`, `0x1c47`/`0x1c48`, `0x1c4a`/`0x1c4b` | `0x1c3f=0x01` (`SW_EN=1, SW_LP=0`), `0x1db1=0x0d` (`3300 mV`), `RC=0xc0/03/00/00/00/00` |
| **MT6369** | `0x05` | `VCN33_2` | `0x1c4d` (`SW_EN`/`SW_LP`), `0x1db5` (`VOSEL[3:0] = 0x9` → 2.8 V for MT6631); RC6/9 `0x1c52` bit 6 / `0x1c53` bit 1, `0x1c55`/`0x1c56`, `0x1c58`/`0x1c59` | `0x1c4d=0x01` (`SW_EN=1, SW_LP=0`), `0x1db5=0x09` (`2800 mV`), `RC=0x40/02/00/00/00/00` |
| **MT6685** | `0x09` | `CONCK` / DCXO | `0x039e`/`0x039f` (`DIG_WPK` `0x7a`/`0x99` unlock, `0x00`/`0x00` relock); `0x1c92[3:0]=0` (`CONCK` enable); `0x079b`, `0x07a0`, `0x07a5`, `0x07a6` | `0x039e=0x00`, `0x039f=0x00` (relocked), `0x1c92=0x00`, `XO_BBCK2=0x31`, `XO_RFCK1B=0x01`, `XO_CONCK1=0x10`, `XO_CONCK2=0x10` |

- **Ordering guarantee & architecture:**
  - `CONFIG_MFD_MT6369_CONSYS_STAGE_B` depends on `MFD_MT6369_CONSYS=y`, `REGULATOR_MT6363=y`, and `REGULATOR_MT6369=y` (default `n` in Kconfig; enabled in `omnipha_mt6855_defconfig`), structurally guaranteeing built-in early-boot execution ahead of userspace `wmt_drv.ko` load.
  - `mt6855-cubot-kingkong-11-overlay.dtso` and `mt6855-cubot-kingkong-11.dts` wire `mt6363_vrfio18-supply`, `mt6369_vcn33_1-supply`, and `mt6369_vcn33_2-supply` on `mt6369_consys`, establishing `fw_devlink` supplier links (`supplier:regulator:regulator.36/37/50`, `supplier:spmi:0-04`, `supplier:spmi:0-05`), reinforced by `devm_regulator_get_optional()` → `-EPROBE_DEFER` and explicit MT6685/MT6363 regmap checks.
  - `mtk-spmi-pmic` lifts the `93fd2c380` skip for `mt6363-consys`, `mt6369-consys`, and `mt6685-consys` when `STAGE_B=y`; `mt6363-regulator` registers `VRFIO18` and `VCN13` (35 rails total); `mt6369-regulator` registers `VCN33_1` and `VCN33_2` alongside all 8 Stage A rails (10 rails total).
  - Built-in `mt6369-consys` binds `mt6685_consys` (`580 µs`) and `mt6369-consys` (`3677 µs`, after async regulator probes complete) and executes the exact stock-verified, idempotent power-on sequence (`MT6685 CONCK` → `VCN33_2 2.8 V` → `VRFIO18 1.8 V + 300 µs` → `VCN33_1 3.3 V` → `VCN33_2 enable` → `MT6363/MT6369 PMRC RC6..9`) before `switch_root`.
  - When `wmt_drv` subsequently loads, `consys_pmic_mt6363_probe()` binds `mt6363-consys` (`201 µs`), acquires `mt6363_vrfio18` through the regulator framework, executes **zero** `mt6855_spmi_*` raw-SPMI writes, and passes RF calibration cleanly.
- **On-device soak verification (`7.3.8-gcfccca970ca2`, `boot.img` SHA-256 `82349d9aefd5dd7656d18e75f72b64508a99ad8a9206bf70eae35123189a8ca7`, `boot_id 2b6ab64a-eaf2-4ccd-b83a-2cd5c35dcc9f`, continuous uptime `638.29 s`):**
  - `regulator_summary` (identical at `t+75 s` past `regulator_late_cleanup()` and at `t+635 s` end of soak):
    - `mt6363_vrfio18`: `use=2 open=2 normal 1800 mV` (`mt6363-consys` + `mt6369-consys`)
    - `mt6363_vcn13`: `use=0 open=0 1350 mV` (OFF `0x1d07=0x00`, unused on MT6631)
    - `mt6369_vcn33_1`: `use=1 open=1 normal 3300 mV` (`mt6369-consys`)
    - `mt6369_vcn33_2`: `use=1 open=1 normal 2800 mV` (`mt6369-consys`)
    - All 8 Stage A `mt6369` rails (`vbuck1`, `vaux18`, `vusb`, `vibr`, `vio28`, `vmch`, `vmc`, `vaud28`) unchanged.
  - CONNSYS RF calibration: `Calibration start` → `Calibration end`, `gWiFiCalResult=0x00000000fa62c661`, `Backup success`, `wmt call wlan probe ok`; `0` `mt6855_spmi_*` raw-SPMI calls; `0` `[STP] <ASSERT>`, SError, panic, Oops, BUG, IOMMU fault, `flip_done` timeout, or disabled RF rails; `devices_deferred` empty (`0` lines).
  - Full-system non-regression: `ufshcd-mtk` `rc=0` (`81,571 µs`), `/dev/sdc66 ext4 rw`, `systemd running` (`0` failed units), SSH over `wlan0` and `usb0`, `wlan0` ping `0%` loss (`1.963 ms` avg), BT `hci0 UP RUNNING`, `deck.service` `active/running` (`NRestarts=0`), PVR `Driver Status: OK` / `Firmware Status: OK` / `HWR Event Count: 0`, `watchdog0` `active 60` (`bootstatus=0`), front `card0-DSI-1` + rear `card2-SPI-1` connected, audio `card 0 [mt6855mt6369]` intact.
  - Non-CONNSYS dual-owned / TEE / OTP / alias MT6369 rails (`VSRAM_CORE`, `VDIGRF`, `VANT18`, `VPA`, `VFP`, `VTP`, `VEFUSE`, `VMCH_EINT_{HIGH,LOW}`) remain intentionally unbound.

## MT6363 AUXADC Bring-Up & Channel Verification (`#74` — VERIFIED LIVE & CLOSED, 2026-12-15)

### Root Cause (`drivers/iio/adc/mt6359-auxadc.c`)

Audit of upstream `drivers/iio/adc/mt6359-auxadc.c` against MediaTek's MT6363/MT6373 register map (`include/linux/mfd/mt6363/registers.h`, `lk2`/`coreboot` `mt6363_sdmadc`) and live MT6363 SPMI regmap `0-04` revealed three bugs in the driver's MT6363 (and MT6373) tables:

1. **Missing `PMIC_AUXADC_SDMADC_CON0` address (`-EIO` on `in1_v`–`in7_v`):** `mt6363_auxadc_regs[]` omitted `[PMIC_AUXADC_SDMADC_CON0]`, leaving it `0x0000`. Every read of `VIN1`–`VIN7` called `regmap_update_bits(regmap, 0x0000, 0x1f, ext_sel)` over SPMI, immediately failing with `-EIO`. Real MT6363/MT6373 hardware address: `0x11c4` (hardware default `0x80`, preserved by `0x1f` bitmask).
2. **Wrong ADC data-register offsets relative to `ADC0` (`0x1088`):**
   - `VSYSSNS` (`sys_sns_v`): upstream used index `6` (`0x1094`, reads `0x0000` -> `-ETIMEDOUT` -> `"Resetting stuck ADC!"`); actual register `MT6363_AUXADC_ADC_CH14_L` is **`0x10d8`** (index **`40`**).
   - `VCORE_TEMP` / `VPROC_TEMP` / `VGPU_TEMP`: upstream used indices `38/39/40` (`0x10d4/0x10d6/0x10d8`), causing `vcore_temp`/`vproc_temp` to time out and `vgpu_temp` to **silently read the low 12 bits of `VSYSSNS` (`0x10d8`)** (`1964`). Actual registers `ADC38_L`–`ADC40_L` (`CH4_BY_THR1..3`) are **`0x10c4/0x10c6/0x10c8`** (indices **`30/31/32`**).
   - `VIN1`–`VIN7` (and MT6373 `VIN1`–`VIN5`): upstream used index `45` (`0x10e2`, would time out after fixing `SDMADC_CON0`); actual register `MT6363_AUXADC_ADC_CH12_L` is **`0x10d2`** (index **`37`**).
3. **Pull-up cleanup on error:** `mt6359_auxadc_read_adc()` now restores `MT6363_PULLUP_RES_OPEN` on `SDMADC_CON0` unconditionally even if sampling returns an error, preserving the sampling error code.

### Live Verification (`7.3.8-g9c19485f0dac`, `9c19485f0`, `boot_id 1f940dc7-e8e1-4279-90c6-8589f8e9fd97`, 2026-12-15)

All 16 channels under `/sys/bus/iio/devices/iio:device1` (`MT6363`) read cleanly across 3 consecutive interleaved full passes (`48/48` reads in `75.1 ms`, `0` timeouts, `0` `-EIO`, `0` `"Resetting stuck ADC!"` in `dmesg`, zero cross-channel bleed on shared `0x10d2`, post-read `0x11c4 = 0x99` confirming bit 7 preserved and `PURES=OPEN` restored):

| Channel | Sysfs | HW Reg (idx) | Scale | Pass 1 / 2 / 3 raw | Avg dt | Computed / Notes | Board status |
|---|---|---|---|---|---|---|---|
| `sys_sns_v` | `in_voltage4_raw` | `0x10d8` (`40`) | `5520` | `26529 / 26525 / 26522` | `1.87 ms` | `4468.3 mV` (`4.468 V` VSYS bus) | ✅ populated |
| `tref_v` | `in_voltage5_raw` | `0x109e` (`11`) | `2760` | `2714 / 2714 / 2714` | `0.98 ms` | `1828.8 mV` (`1.829 V` VTREF18) | ✅ populated |
| `chip_temp` | `in_temp3_raw` | `0x1090` (`4`) | `1840` | `1481 / 1481 / 1479` | `0.65 ms` | `665 mV` PMIC die sensor (`ts1`) | ✅ populated |
| `vcore_temp` | `in_temp6_raw` | `0x10c4` (`30`) | `1840` | `1473 / 1474 / 1473` | `0.65 ms` | `662 mV` PMIC die sensor (`ts2`) | ✅ populated |
| `vproc_temp` | `in_temp7_raw` | `0x10c6` (`31`) | `1840` | `1490 / 1490 / 1490` | `0.68 ms` | `669 mV` PMIC die sensor (`ts3`) | ✅ populated |
| `vgpu_temp` | `in_temp8_raw` | `0x10c8` (`32`) | `1840` | `1484 / 1484 / 1481` | `0.67 ms` | `666 mV` PMIC die sensor (`ts4`, was `1964` `VSYSSNS` alias) | ✅ populated |
| `cdt_v` | `in_temp1_raw` | `0x108c` (`2`) | `1840` | `484 / 483 / 487` | `0.69 ms` | `218 mV` (`VCDT` charger detect divider) | ✅ populated |
| `in1_v` | `in_voltage9_raw` | `0x10d2` (`37`) | `1840` | `16486 / 16486 / 16485` | `2.33 ms` | `925.8 mV` (board 100 kΩ NTC divider; stock `md_auxadc`) | ✅ populated |
| `bat_adc` | `in_resistance0_raw` | `0x1088` (`0`) | `7360` | `0 / 1 / 0` | `1.50 ms` | Converts cleanly; VBAT monitored on MT6375 (`i2c-5 @ 0x34`) | 🟡 unwired on board |
| `batt_temp` | `in_temp2_raw` | `0x108e` (`3`) | `2760` | `2 / 2 / 2` | `0.96 ms` | Converts cleanly; pack NTC monitored on MT6375 HK2 (`#65`) | 🟡 unwired on board |
| `in2_v` | `in_voltage10_raw` | `0x10d2` (`37`) | `1840` | `240 / 239 / 240` | `2.29 ms` | `13.5 mV` floor (no stock DT consumer) | 🟡 unwired on board |
| `in3_v` | `in_voltage11_raw` | `0x10d2` (`37`) | `1840` | `238 / 238 / 238` | `2.31 ms` | `13.4 mV` floor (no stock DT consumer) | 🟡 unwired on board |
| `in4_v` | `in_voltage12_raw` | `0x10d2` (`37`) | `1840` | `241 / 242 / 242` | `2.34 ms` | `13.6 mV` floor (no stock DT consumer) | 🟡 unwired on board |
| `in5_v` | `in_voltage13_raw` | `0x10d2` (`37`) | `1840` | `242 / 242 / 243` | `2.30 ms` | `13.6 mV` floor (no stock DT consumer) | 🟡 unwired on board |
| `in6_v` | `in_voltage14_raw` | `0x10d2` (`37`) | `1840` | `237 / 237 / 237` | `2.30 ms` | `13.3 mV` floor (no stock DT consumer) | 🟡 unwired on board |
| `in7_v` | `in_voltage15_raw` | `0x10d2` (`37`) | `1840` | `240 / 240 / 240` | `2.37 ms` | `13.5 mV` floor (no stock DT consumer) | 🟡 unwired on board |
