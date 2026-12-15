# Cubot KingKong 11 · PMIC Base (`#26`, `#45`)

> **Status:** `#26` PMIC base (`MT6363`, `MT6369`, `MT6685` MFDs + 33 `mt6363-regulator` rails + `mt6363-auxadc` + `mt6363-keys` + `mt6685-rtc`) verified live and **CLOSED**. `#45` Stage A `mt6369-regulator` 8-rail safe subset (`mt6369_vbuck1`, `mt6369_vaux18`, `mt6369_vusb`, `mt6369_vibr`, `mt6369_vio28`, `mt6369_vmch`, `mt6369_vmc`, `mt6369_vaud28`) verified live on `7.3.8-gff47de154272` & `7.3.8-ge50e1a9d50a8` (2026-12-14); `#45` Stage B/C CONNSYS handoff is **HARD-BLOCKED** because out-of-tree `wmt_drv` (`mt6835.c`) lacks a `mediatek,mt6369-consys` driver (`93fd2c380` deferral kept intact).

## Stock Hardware Verification (`vendor_boot_a` DTB + `dtbo_a` + `lk_a.bin`)

Verified directly from the archived stock Cubot KingKong 11 (`KINGKONG_11`) `vendor_boot_a.bin` FDT (`0x1596040`, 233,283 bytes), `dtbo_a.bin` (32,064 bytes), and `lk_a.bin`:

| Bus | Address / USID | IC | Stock role on KingKong 11 | Mainline tree status |
|---|---|---|---|---|
| SPMI (`spmi@1c804000`, SWINF2 `0x0880`, RCS EINT `222`) | USID `0x4` (`pmic@4`) | **MT6363** | Main PMIC: 10 BUCKs, 25 LDOs, AUXADC, `mt6363keys` | Live: `spmi-mtk-pmif`, `mtk-spmi-pmic`, `mt6363-regulator`, `mt6359-auxadc` (`mediatek,mt6363-auxadc`), `mt6363-keys` |
| SPMI (`spmi@1c804000`) | USID `0x5` (`second_pmic@5`) | **MT6369** | Sub-PMIC: `VBUCK1`, `VSRAM_CORE`, `VUSB`, `VIBR`, `VIO28`, `VFP`, `VTP`, `VMCH`, `VMC`, `VCN33_1/2`, `VAUD28`, `VANT18`, `VEFUSE`, codec/accdet | Live: `mtk-spmi-pmic` (`CID=0x6921`) + `mt6369-regulator` Stage A 8-rail safe subset (`vbuck1`, `vaux18`, `vusb`, `vibr`, `vio28`, `vmch`, `vmc`, `vaud28`); CONNSYS/RF/dual-owned/TEE/OTP rails kept unbound (#45) |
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

### Stage B/C Mainline Prep (`#45` — stays OPEN, no RF rails enabled)

Repo-side preparation landed in `drivers/mfd/mt6369-consys.c` (`CONFIG_MFD_MT6369_CONSYS=m`) and `include/linux/mfd/mt6369-consys.h` with disabled board DT bindings (`mt6369_consys`, `mt6685_consys`, `mt6369_vcn33_1`, `mt6369_vcn33_2` all `status = "disabled"`):

- **Verified CONNSYS PMIC / clock register map (MT6855 + MT6631):**

| SPMI PMIC | USID | Block | Registers | Purpose |
|---|---|---|---|---|
| **MT6363** | `0x04` | `VRFIO18` / `VCN13` | `0x1bcd` (`VRFIO18` SW_EN/LP), `0x1d07` (`VCN13` SW_EN/LP); RC6..9 `0x1bd2`/`0x1bd3` (`OP_EN` `[7:6]`/`[1:0]`), `0x1bd5`/`0x1bd6` (`OP_CFG`), `0x1bd8`/`0x1bd9` (`OP_MODE`) | 1.8 V / 1.3 V CONNSYS rails + PMRC RC6/7/8/9 HW-mode control |
| **MT6369** | `0x05` | `VCN33_1` | `0x1c3f` (`SW_EN`/`SW_LP`); RC6..9 `0x1c44`/`0x1c45` (`OP_EN` `[7:6]`/`[1:0]`), `0x1c47`/`0x1c48` (`OP_CFG`), `0x1c4a`/`0x1c4b` (`OP_MODE`) | 3.3 V Wi-Fi/BT RF PA rail + PMRC RC6/7/8/9 HW-mode control |
| **MT6369** | `0x05` | `VCN33_2` | `0x1c4d` (`SW_EN`/`SW_LP`), `0x1db5` (`VOSEL[3:0] = 0x9` → 2.8 V for MT6631); RC6/9 `0x1c52` bit 6 / `0x1c53` bit 1 (`OP_EN`), `0x1c55`/`0x1c56` (`OP_CFG`), `0x1c58`/`0x1c59` (`OP_MODE`) | 2.8 V MT6631 Wi-Fi/BT RF rail + PMRC RC6/RC9 HW-mode control |
| **MT6685** | `0x09` | `CONCK` / DCXO | `0x039e = 0x7a`, `0x039f = 0x99` (`DIG_WPK` unlock; `0x00`/`0x00` relock); `0x1c92[3:0] = 0` (`CONCK` enable); `0x079b` (`XO_BBCK2`), `0x07a0` (`XO_RFCK1B`), `0x07a5` (`XO_CONCK1`), `0x07a6` (`XO_CONCK2`) | CONNSYS clock buffer enable and status |

- **Passive safety invariants preserved:**
  - `93fd2c380` in `drivers/mfd/mtk-spmi-pmic.c` and `drivers/regulator/mt6363-regulator.c` remains **100% untouched**: `mediatek,mt6363-consys`, `mediatek,mt6369-consys`, and `mediatek,mt6685-consys` are NOT populated on stock FDT boots, and `VRFIO18`, `VCN13`, `VCN33_1`, `VCN33_2` remain unbound.
  - `mt6369-consys.c` performs **zero** register writes or regulator calls in `probe()`/`remove()`; all helpers (`mt6369_consys_configure_rc()`, `mt6369_consys_set_vcn33_2_vosel()`, `mt6685_consys_conck_enable()`) are strictly passive until called by a Stage B/C CONNSYS consumer.
- **Stage B/C execution plan & exact remaining blocker (`#45` stays OPEN):**
  1. **Exact remaining blocker:** out-of-tree `wmt_drv` (`beryl-mainline-linux/drivers/wmt_drv/common_main/platform/mt6835.c`) still owns MT6631 power-on and RF calibration via its direct SPMI PMIF fallback (`mt6855_spmi_*`) whenever `reg_VCN18 == NULL`, and has no consumer integration with `mt6369-consys` / `mt6685-consys`. Modifying `wmt_drv` or dropping `93fd2c380` without coordinated consumer handoff causes `consys_hw_vcn18_ctrl()` to skip `VCN33_1`/`VCN33_2` + `CONCK` + `RC6..9` and trigger the `0ce64c879` RF-cal `[STP] <ASSERT>` → SError reset.
  2. **Stage B (coordinated `wmt_drv` / CONNSYS consumer cutover):** teach the CONNSYS driver to acquire `mt6363_vrfio18`, `mt6363_vcn13`, `mt6369_vcn33_1`, `mt6369_vcn33_2` via `devm_regulator_get()` AND call `mt6369_consys_set_vcn33_2_vosel(0x9)` + `mt6369_consys_configure_rc()` + `mt6685_consys_conck_enable()` in lockstep before lifting `93fd2c380` from `mtk-spmi-pmic.c`.
  3. **Stage C (full regulator handoff & soak):** remove the `93fd2c380` deferral, expose `VRFIO18`/`VCN13`/`VCN33_1`/`VCN33_2` through `mt6363-regulator` & `mt6369-regulator`, verify `regulator_late_cleanup()` (`t + 30 s`) and `>= 120 s` boot survival with passing RF calibration, zero `[STP] <ASSERT>` / SError, and live Wi-Fi + BT.
