# Cubot KingKong 11 · Modem, GPS, and NFC Audit (`#28`)

> **Status:** Read-only audit complete from archived stock `vendor_boot_a.bin` FDT, `dtbo_a.bin`, `lk_a.bin`, partition headers, and stock Android runtime inventories. No kernel code changes in scope; no IMEIs, serials, or MACs read or stored.

## Summary Matrix (Hardware Presence & Mainline Reality)

| Subsystem | Present on `KINGKONG_11` SKU? | Stock Hardware / Bus / Firmware | Mainline Linux Driver Status (`v7.3.8`) | Realistic Mainline Scope |
|---|---|---|---|---|
| **Cellular Modem (`md1`)** | **Yes (present, not fused off)** | MT6855 integrated Gen97 5G NR / LTE / WCDMA / GSM modem (`MOLY.NR15.R3.MP.V207` in 200 MiB `md1img_a` partition), DSDS Dual-SIM | **None.** Upstream `drivers/net/wwan/t7xx` is PCIe T700/MT6890 only — no upstream SoC CCCI/DPMAIF/CCMNI driver | **Not realistic without full MediaTek CCCI + RIL stack** (proprietary `ccci_md_all`, `ccci_dpmaif`, `ccmni`, `c6m_1rild`, `gsm0710muxd`, NVRAM daemon, IMS/VoLTE). Deferred. |
| **GNSS / GPS** | **Yes (present, not fused off)** | CONNSYS MT6855 N-die (`0x6855`) + MT6631 A-die (`0x6631`), `gps@18c00000`, external L1 LNA on GPIO 133 (`GPS_L1_ELNA_EN`) | **None.** No upstream `drivers/gnss/` or WMT/STP transport for MediaTek CONNAC 1.x (`MT6631`) | **Not realistic without MediaTek WMT/STP + `mnld`/`agpsd` stack.** Note `connsys_gnss_a` partition is all-zero (8 MiB placeholder); CONNAC 1.x firmware lives in `/vendor/firmware`. Deferred. |
| **NFC** | **Yes (present, not fused off)** | Discrete I2C NCI controller **`slmnfc@28`** (`compatible = "slm,slmnfc"`) on **I2C3 (`0x11db0000`, SPI 403) @ `0x28`**, 3 GPIOs (0/1/2) + `XO_BBCK4` 26 MHz clock | **Mainline driver live (`#58` CLOSED):** `drivers/nfc/slmnfc.c` (`CONFIG_NFC_SLMNFC=y`) reusing `net/nfc/nci` NCI 2.0 core; binds `3-0028` (`rc=0`), registers `/sys/class/nfc/nfc0`, kernel-driven `CORE_RESET`/`CORE_INIT`/`RF_DISCOVER` all `STATUS_OK` | **Live in mainline** — ready for physical NFC tag tap read/write once a tag is on the bench. |
| **FM Radio** | **Die block only (no antenna path on SKU)** | MT6631/MT6635 CONNSYS combo FM block (`ro.vendor.fm.platform = mt6631_6635`); `MTK_FM_50KHZ_SUPPORT = no`, `MTK_FM_SHORT_ANTENNA_SUPPORT = no`; board has USB-C analog switch `hl1280@42` only (no 3.5 mm jack) | **None.** No upstream MT6631 FM driver and no `radio_md_cfg` consumer; relies on vendor WMT/STP + out-of-tree FM char driver | **Out of scope — deferred upstream (`#44`).** Do not wire DT or Kconfig; headset-antenna FM is physically unreachable on this SKU without a 3.5 mm jack. |

## Detailed Stock Audit Findings

### 1. Cellular Modem (`md1` / CCCI / Dual-SIM)

- **Firmware partition (`md1img_a.bin`, 200 MiB):** Populated (non-zero from offset `0x0`), containing `TK_MD_MDBIN_PCB01_MT6855_S00.MOLY_NR15_R3_MP_V207.bin` (`MOLY.NR15.R3.MP.V207`), matching stock Android `[gsm.version.baseband]: [MOLY.NR15.R3.MP.V207,MOLY.NR15.R3.MP.V207]`.
- **LK boot handoff (`lk_a.bin`):** Contains full CCCI pre-boot loader (`app_load_modem`, `ccci_let_md_go`, `ccci_plat_apply_mpu_setting`, `ccci_apply_md_bank0_1_hw_remap`) which parses `md1img_a` and reserves EMI-MPU protected DRAM regions.
- **Stock DTB nodes (`vendor_boot_a`):**
  - `mddriver` (`compatible = "mediatek,mddriver"`): `md_generation = 0x1899` (Gen97 / MT6297), `ap_plat_info = 0x1ac7` (MT6855), `mdhif_type = 6` (DPMAIF + CCIF), `power-domains = <&scpsys 0>` (`MD1`), rails `md_vmodem` / `md_vsram` / `md_vdigrf`, `srclken-rc` clock request `md1-ctl = "XO_RFCK2A"`, interrupts SPI `111`, `228`, `229`.
  - `ccifdriver@10209000` (`mediatek,ccci_ccif`): CCIF0/1/4/5 mailboxes (`0x10209000`, `0x1020a000`, 512 B SRAM, SPI `228`/`229`).
  - `dpmaif@10014000` (`mediatek,dpmaif`): DPMAIF v3 packet DMA (`0x10014000` + `infra_dpmaif@1022c000..1022f000`, SPI `238`/`259`, `dl_bat_entry_size = 0x2000`).
  - `ccci_scp` (`0x1023c000`/`0x1023d000`), `mt6297-md-cooler`, `mt6855-mdpm`, `md-power-throttling`, `modem_temp_share`.
- **Dual-SIM DSDS wiring (`dtbo_a` fragments 29, 36, 37):**
  - **SIM1:** `GPIO88` (`MD1_SIM1_SCLK`), `GPIO89` (`MD1_SIM1_SRST`), `GPIO90` (`MD1_SIM1_SIO`), hot-plug EINT `GPIO51` (`MD_INT1_C2K_UIM0_HOT_PLUG`, debounce `10000`).
  - **SIM2:** `GPIO91` (`MD1_SIM2_SCLK`), `GPIO92` (`MD1_SIM2_SRST`), `GPIO93` (`MD1_SIM2_SIO`), hot-plug EINT `GPIO52` (`MD_INT2_C2K_UIM1_HOT_PLUG`, debounce `10000`).
  - Band detect pin: `GPIO183` (`GPIO_FDD_BAND_SUPPORT_DETECT_1ST_PIN`).
- **Stock kernel & userspace stack:** `ccci_md_all.ko`, `ccci_ccif.ko`, `ccci_dpmaif.ko`, `ccci_auxadc.ko`, `ccci_md_clk.ko`, `ccci_rtc.ko`, `ccci_fsm_scp.ko`, `ccci_util_lib.ko`, `ccmni.ko`, `mddp.ko`, `mtk_mdpm.ko` plus proprietary Android RIL (`c6m_1rild`, `gsm0710muxd`, NVRAM/calibration daemons, VoLTE/IMS stack).
- **Mainline gap:** Bringing up cellular voice/SMS/data on mainline Linux would require writing an out-of-tree or new upstream Gen97 CCCI + DPMAIF + CCMNI kernel driver, replicating LK/CCCI EMI-MPU & MD power-on sequencing, and interfacing with the proprietary AT/MUX/QMI-unlike MediaTek modem protocol (or ModemManager plugin). Out of scope for mainline bring-up.
- **2026-12-15 Read-Only Modem / SIM Mainline Re-Assessment (SIM card inserted on unit):**
  - **Live stock DT & pinmux inspection (`7.3.8-gda4f8d1ad6cc`):** Stock FDT exposes `/soc/mddriver`, `/soc/ccifdriver@10209000` (`ap_ccif0..5`, `md_ccif0..5`), `/soc/dpmaif@10014000` + `infra_dpmaif@1022c000..1022f000`, `/soc/mdcldmain@1021c000`, `/reserved-memory/mblock-25-ccci_tag_mem`, and `/soc/MD1_SIM{1,2}_HOT_PLUG_EINT` (`compatible = "mediatek,md1_sim{1,2}_hot_plug_eint-eint"`, `debounce = 10000`, `src_pin = 1/2`). Live `pinctrl_paris` shows `GPIO51` (`MD_INT1_C2K_UIM0_HOT_PLUG`) and `GPIO52` (`MD_INT2_C2K_UIM1_HOT_PLUG`) muxed in mode `1` (`1001001111`, input pull-up, `din=1`), and `GPIO88..93` (`MD1_SIM{1,2}_{SCLK,SRST,SIO}`) in mode `1` (modem-owned ISO 7816 lines).
  - **Upstream `v7.3.8` & `beryl` status:** `drivers/net/wwan/` contains only `t7xx` (PCIe T700/MT6890), `iosm`, `mhi_wwan_*`, `qcom_bam_dmux`, and `rpmsg_wwan_ctrl`; there is **zero** upstream MediaTek SoC CCCI/CCIF/DPMAIF/CCMNI driver, and `beryl-mainline-linux` likewise leaves `mddriver`/CCCI unported (using a stub `mtk_ccci_register_md_state_cb` for Wi-Fi coex only).
  - **Exact requirements for cellular WWAN bring-up:** (1) `md1` power-domain + `md_vmodem`/`md_vsram`/`md_vdigrf` + `XO_RFCK2A` sequencing and `md1img_a` ELF/EMI-MPU loader, (2) Gen97 CCIF mailbox + DPMAIF v3 packet DMA + CCMNI netdev + CCCI control char/WWAN channels, and (3) a Linux userspace modem stack (AT/MUX over CCCI + `ModemManager` plugin + NVRAM/RF calibration/IMS).
  - **Issue:** the SIM-inserted re-assessment is tracked in **#66**.
  - **2026-12-15 Read-Only Device Measurements (`7.3.8-g41d57ff2d1a8`, SIM1 inserted, zero modem register writes, zero RF rail changes, zero NVRAM/IMEI/serial reads):**
    - **MD1 power domain (`scpsys` index 0) in `/sys/kernel/debug/pm_genpd/pm_genpd_summary`:** **not registered** in mainline `mt6855-scpsys` (only 9 domains exist: `csi_rx`, `cam_subb`, `cam_suba`, `cam_main`, `mm_infra`, `disp`, `audio`, `ufs0`, `conn`). Live PMIC SRAM rails (`mt6363-regulator`): `mt6363_vsram_modem` (`regulator.45`: `enabled`, `825000 µV`, `users=1`), `mt6363_vsram_digrf` (`regulator.43`: `enabled`, `850000 µV`, `users=1`), `mt6363_vsram_mdfe` (`regulator.44`: `disabled`, `800000 µV`, `users=0`).
    - **`md1img_a`/`md1img_b` UFS partition metadata (no `/proc/mtd`):** `md1img_a` → `/dev/sdc19` (`209,715,200 B` = `200 MiB`), `md1img_b` → `/dev/sdc44` (`209,715,200 B` = `200 MiB`). Read-only header parse of `md1img_a`: MKIMG `magic = 0x58881688`, `dsize = 33,176,800 B`, `name = 'md1rom'`, `ext_magic = 0x58891689`; build string at `0x640` `TK_MD_MDBIN_PCB01_MT6855_S00.MOLY_NR15_R3_MP_V207.bin` (`MOLY.NR15.R3.MP.V207` at `0x6c0`).
    - **CCIF / MD1 GIC interrupts (`/proc/interrupts`):** `0` registered handlers for GIC SPI `111`, `228`, `229` (`ccif`/`md1`/`dpmaif` absent).
    - **SIM1/2 tray hot-plug & ISO-7816 pinmux (`10005000.pinctrl-pinctrl_paris`):** `GPIO51` (`MD_INT1_C2K_UIM0_HOT_PLUG`) and `GPIO52` (`MD_INT2_C2K_UIM1_HOT_PLUG`) both mode `1` (`1001001111`, input enabled, pull-up, Schmitt enabled, `din = 1`, unclaimed by Linux GPIO); `GPIO88..93` (`MD1_SIM{1,2}_{SCLK,SRST,SIO}`) mode `1` (modem-owned; `SCLK`/`SRST` `din = 0`, `SIO` pull-up `din = 1`).
    - **WWAN / TTY / SIM interfaces:** no `/sys/class/wwan`, no `/dev/ttyUSB*`, `/dev/ttyACM*`, or `/dev/cdc-wdm*`, no `drivers/sim/`.
  - **Scope Decision (`#66`) — Option (a): Explicit Hard-Block / Deferred Upstream:**
    - **Decision:** Reject option (b) (a default-off `mediatek,ccci_ccif` mailbox + `MD1` power-domain/rail stub) and record an explicit **hard-block / deferred upstream** verdict (matching `#37` fingerprint, `#39` HWRNG, and `#44` FM radio).
    - **Rationale:** Even with `md1img_a` populated and a SIM card inserted, powering `MD1` or binding `ccifdriver@10209000` without an `md1img_a` signed ELF/EMI-MPU loader + bank0/1 HW remap (`lk_a.bin` `app_load_modem`/`ccci_plat_apply_mpu_setting`/`ccci_apply_md_bank0_1_hw_remap`), Gen97 CCCI control/MUX + DPMAIF v3 packet DMA + CCMNI netdev drivers, and a Linux userspace RIL/ModemManager/NVRAM/IMS stack cannot boot or talk to `MOLY.NR15.R3.MP.V207`. Staging a dead-end out-of-tree MD1 power/CCIF stub adds unmaintained code and PMIC/scpsys regression risk with zero path to cellular service. Upstream Linux (`v7.3.8` / `v7.4-rc6`) and `beryl-mainline-linux` have zero MediaTek SoC CCCI/DPMAIF/CCMNI support.
    - **Is a small SIM-detect GPIO step actionable now?** No practical value without a modem driver: `GPIO88..93` have no AP smartcard/ISO-7816 controller, and remuxing `GPIO51`/`GPIO52` from mode `1` (`MD_INT*_HOT_PLUG`) to mode `0` GPIO would only export a raw tray/SIM pin level while conflicting with modem EINT ownership if CCCI is ever brought up. Status remains 🔴 (`deferred upstream`, `#66` closed).

### 2. GNSS / GPS

- **Stock DTB nodes (`vendor_boot_a` + `dtbo_a` fragments 10/11):**
  - `gps@18c00000` (`compatible = "mediatek,gps"`, `status = "okay"`): shares CONNSYS EMI region `0x1d` (`emi-offset = 0x400000`, `emi-size = 0xfffff` = 1 MiB, `emi-domain-ap = 0`, `emi-domain-conn = 2`).
  - Parent subsystem: `consys@18002000` (`mediatek,mt6855-consys`, MT6855 N-die `0x6855` + MT6631 A-die `0x6631`, power domain `1` `CONN`, `srclken-rc` `gps-ctl = "XO_RFCK1B"`).
  - External LNA pinctrl (`dtbo_a` fragment 10): **GPIO 133** (`0x85`, func 3 = `GPS_L1_ELNA_EN`). Both `gps_l1_lna` and `gps_l5_lna` pinctrl groups map to GPIO 133 (`0x8503`), indicating single-band L1 external LNA hardware (L5 aliased).
- **Firmware partition (`connsys_gnss_a.bin`, 8 MiB):** Verified **100% zero-filled** (same as `connsys_wifi_a.bin` and `connsys_bt_a.bin`), because MT6631 CONNAC 1.x firmware is loaded from `/vendor/firmware/` by `wmt_drv.ko`, not from dedicated CONNAC 2.x/3.x partitions. For the shared MT6631 CONNAC 1.x Bluetooth channel (`BT_TASK_INDX` over `btif@1100c000` + `wmt_drv` STP) and `/vendor/firmware` inventory, see [`BLUETOOTH.md`](BLUETOOTH.md) (`#34`).
- **Stock kernel & userspace stack:** `wmt_drv.ko` + `gps_drv_stp.ko` + `gps_pwr.ko` + proprietary userspace `mnld` / `agpsd` (stock Android `[init.svc.agpsd]: [running]`, `[ro.vendor.mtk_gps_support]: [1]`).
- **Mainline gap:** Even though `wmt_drv` is already used on this tree for Wi-Fi (`MT6631`), GNSS requires the proprietary STP-GPS channel (`gps_drv_stp.ko`) plus closed-source `mnld` binary (navigation engine runs in userspace on MTK CONNAC 1.x, not NMEA directly from firmware). Not realistic on pure mainline Linux.

### 3. NFC (`slmnfc@28`)

- **Stock DTB node (`dtbo_a` fragment 23 on `i2c3` = `i2c@11db0000`, 400 kHz, GIC SPI `403`):**
  ```dts
  slmnfc@28 {
      status = "okay";
      clock-frequency = <400000>;
      compatible = "slm,slmnfc";
      reg = <0x28>;
      slm,slmnfc-irq = <&pio 2 GPIO_ACTIVE_HIGH>;
      slm,slmnfc-ven = <&pio 0 GPIO_ACTIVE_LOW>;
      slm,slmnfc-fw-dwnld = <&pio 1 GPIO_ACTIVE_HIGH>;
  };
  ```
- **Clock buffer (`vendor_boot_a`):** `srclken-rc@1c00d000` maps `nfc-ctl = "XO_BBCK4"` and `clock_buffer_ctrl` sets `mediatek,xo-bbck4 = <1>` (26 MHz reference clock supplied by MT6685 PMIC).
- **Stock driver & Android state:** Stock vendor ramdisk ships `slmnfc_i2c.ko` (NCI-over-I2C misc device driver with `validate_nfc_state_nci` and `nfcc_slm_hw_check`), and stock Android booted with `[nfc.initialized]: [true]` and `com.android.nfc` (`NfcNci.apk`).
- **Mainline feasibility:** Unlike the cellular modem and CONNSYS GNSS, the NFC controller is a standalone I2C NCI chip on `i2c3 @ 0x28` with three simple AP GPIOs (`GPIO0` VEN, `GPIO1` FW_DWNLD, `GPIO2` IRQ/EINT2).
- **Live on-device NCI 2.0 probe (`2026-12-14`, `7.3.8-gf63f3fcd3fd8`, `#29` verified & closed):**
  - `i2c-3` (`11db0000.i2c`, `GPIO143`/`GPIO144` func 1) probed cleanly; `/sys/bus/i2c/devices/3-0028` (`of:NslmnfcT(null)Cslm,slmnfc`) is present in sysfs and **unbound** (no upstream `slm,slmnfc` driver in `v7.3.8`).
  - Read-based bus scan (`0x03..0x77`) ACKed `0x42` (`HL1280`) and `0x61` (`SC853x`); unprompted 1-byte reads to `0x28` NACK while `IRQ=0` (standard NCI-over-I2C behavior).
  - **VEN polarity verified on hardware:** boot default is `GPIO0=0` (output LOW, `0100001110`), `GPIO1=0`, `GPIO2=0`. With `GPIO0=0`, writes to `0x28` NACK (`-ENXIO`). Driving `GPIO0=1` (HIGH) with `GPIO1=0` (`FW_DWNLD=0`) via `/dev/gpiochip0` powers on the NFCC (hardware `VEN` is **active-HIGH**, despite stock DT flag `GPIO_ACTIVE_LOW`) and `0x28` ACKs NCI writes immediately (confirming the `XO_BBCK4` 26 MHz reference clock is active).
  - **NCI 2.0 `CORE_RESET_CMD` (`20 00 01 01`)** asserted `GPIO2` (`IRQ=0 -> 1`) and returned:
    - `CORE_RESET_RSP`: `40 00 01 | 00` (`STATUS_OK`)
    - `CORE_RESET_NTF`: `60 00 09 | 02 01 20 04 04 41 12 50 02` (Reset Trigger `0x02` = `CORE_RESET_CMD`, Config Reset `0x01`, **NCI Version `0x20` = NCI 2.0**, Manufacturer ID `0x04`, Manufacturer Specific Info `41 12 50 02`)
    - Proprietary NTF: `6e 02 26 | 00240000000000000000000000000000000001110000493243005311a800ffdeffffffff0204` (ASCII `49 32 43` = `"I2C"`).
  - **NCI 2.0 `CORE_INIT_CMD` (`20 01 02 00 00`)** asserted `GPIO2` (`IRQ=1`) and returned:
    - `CORE_INIT_RSP`: `40 01 1e | 00 1a 7e 06 00 01 5c 03 ff ff 01 ff 00 08 00 00 01 00 02 00 03 00 80 00 82 00 83 00 84 00` (`STATUS_OK`, 1 logical connection, 860 B routing table, 255 B max control/data payload, 8 supported RF interfaces including Frame `0x01`, ISO-DEP `0x02`, NFC-DEP `0x03`, and proprietary `0x80/0x82/0x83/0x84`).
  - Restored `GPIO0=0` (`VEN=0`) cleanly afterward (`0x28` returned to `-ENXIO`).
  - **Verdict:** Hardware, `i2c-3`, `GPIO0`/`GPIO1`/`GPIO2`, clock, and standard NCI 2.0 framing are 100% live and mainline-compatible.
- **Mainline NCI-over-I2C driver & kernel-driven verification (`2026-12-15`, `7.3.8-gfee959d3d8f1`, commit `5096fc3da`, `#58` CLOSED):**
  - **Driver (`drivers/nfc/slmnfc.c`, `CONFIG_NFC=y`, `CONFIG_NFC_NCI=y`, `CONFIG_NFC_SLMNFC=y`):** Reuses the standard Linux NCI 2.0 core (`net/nfc/nci`), modeled on `drivers/nfc/nxp-nci/i2c.c` and `drivers/nfc/s3fwrn5/i2c.c`. Matches `"slm,slmnfc"`, drives `VEN` active-HIGH on open (fixing stock DT's inverted `GPIO_ACTIVE_LOW` flag via the boot-time KingKong 11 DTBO overlay and board DTS while leaving `vendor_boot_a` and `dtbo_a` untouched), keeps `FW_DWNLD` (`GPIO1`) deasserted LOW, and handles multi-packet level-high `EINT2` (`GPIO2`) interrupts with an I2C error storm guard.
  - **Boot bind:** `slmnfc 3-0028: registered NCI-over-I2C device nfc0 (irq=17, trigger=0x4)` (`probe returned 0 after 843 usecs`, zero `-EIO`); `/sys/bus/i2c/devices/3-0028/driver -> slmnfc` and `/sys/class/nfc/nfc0` registered (`protocols=0xfe`).
  - **Kernel-driven NCI 2.0 verification via Generic Netlink (`NFC_GENL_NAME="nfc"`, zero manual `/dev/i2c-3` writes; 2 consecutive `DEV_UP -> START_POLL -> GET_TARGET -> STOP_POLL -> DEV_DOWN` cycles, `34` `mt-eint 2 Level slmnfc` interrupts, `0` errors):**
    - `NFC_CMD_DEV_UP` (`rc=0`, `powered=0 -> 1`):
      - `TX`: `20 00 01 01` (`CORE_RESET_CMD`) → `RX CORE_RESET_RSP: status=0x00 (40 00 01 00)` + `RX CORE_RESET_NTF: trigger=0x02 cfg=0x01 nci_ver=0x20 mfr=0x04 (60 00 09 02 01 20 04 04 41 12 50 02)` + SLM vendor NTF `6e 02 26 ... 49 32 43 ...` (`"I2C"`).
      - `TX`: `20 01 02 00 00` (`CORE_INIT_CMD` NCI 2.0) → `RX CORE_INIT_RSP: status=0x00 len=33 (40 01 1e 00 1a 7e 06 00 01 5c 03 ff ff 01 ff 00 08 00 00 01 00 02 00 03 00 80 00 82 00 83 00 84 00)`.
      - `TX`: `21 00 07 02 04 03 02 05 03 03` (`RF_DISCOVER_MAP_CMD`, ISO-DEP + NFC-DEP) → `RX RF_DISCOVER_MAP_RSP: status=0x00 (41 00 01 00)`.
    - `NFC_CMD_START_POLL` (`im_protocols=0xde`: NFC-A/B/F/V, Jewel, Mifare; `rc=0`):
      - `TX`: `21 03 09 04 00 01 01 01 02 01 06 01` (`RF_DISCOVER_CMD`) → `RX RF_DISCOVER_RSP: status=0x00 (41 03 01 00)`.
      - Periodic vendor poll-cycle NTFs (`6e 02 01 04`) confirmed active RF polling; `NFC_CMD_GET_TARGET` after a 3 s poll window returned `0` targets because **no physical NFC tag was available on the bench**.
    - `NFC_CMD_STOP_POLL` (`rc=0`): `TX 21 06 01 00` → `RX RF_DEACTIVATE_RSP: status=0x00 (41 06 01 00)`.
    - `NFC_CMD_DEV_DOWN` (`rc=0`, `powered=1 -> 0`): `CORE_RESET_CMD` → `CORE_RESET_RSP`/`CORE_RESET_NTF` (`STATUS_OK`), IRQ disabled, `GPIO0` VEN restored `out lo` (`0100001110`), `GPIO1=0`, `GPIO2=0`.

### 4. FM Radio (`mt6631_6635`, `#44`)

- **Measured stock state:**
  - Stock Android property `ro.vendor.fm.platform = mt6631_6635` identifies the MT6631/MT6635 CONNSYS combo FM receiver block.
  - Stock build flags set `MTK_FM_50KHZ_SUPPORT = no` and `MTK_FM_SHORT_ANTENNA_SUPPORT = no` (long headset-antenna configuration only; no internal short-antenna mode).
  - No `radio_md_cfg` consumer exists in mainline; the stock stack requires the MediaTek CONNSYS WMT/STP firmware path plus an out-of-tree vendor FM character driver.
  - **No antenna path on this SKU:** the Cubot KingKong 11 has **no 3.5 mm audio jack** (USB-C analog switch `hl1280@42` on `i2c3` only), so headset-antenna FM has no wired 3.5 mm antenna path on this unit.
- **Mainline verdict (`#44`):**
  - Upstream `v7.3.8` has **no** MT6631 FM driver; porting MediaTek's vendor WMT/STP FM character driver and co-firmware path is out of scope.
  - **Deferred upstream** — intentionally **do not** add FM DT nodes or `CONFIG_FM*` / radio Kconfig options to this tree.

---

## Consolidated Cellular Modem Bring-Up Status & Go-Live Runbook (`#90`, `#94`, `#96`, `#97`)

> **Consolidation Baseline:** Commit `b90cb79a80fb7c12048bfdaf15dc0361559b501e` on `main` (`2026-12-18`, host-only documentation package; zero live module loads, zero `allow_md1_release=1` / `allow_dpmaif_probe=1`, zero real `nvdata`/`protect_f`/`protect_s`/`nvcfg`/`nvram`/`md1img`/`/dev/mem`/EMI-MPU reads, zero reboots).
> **Running kernel at consolidation:** `Linux kingkong-11 7.3.8-gbaaaa3604772 #1 SMP PREEMPT Fri Dec 11 14:40:00 UTC 2026 aarch64 GNU/Linux` (commit `baaaa3604772ceb8eb2a2e529b6f0c4c8f4f9cd`).
> **Pre-step-3 read-only baseline (`#90` Steps 1–2):** `mtk-ccci-probe` (`43b979444`, `d212d06fc`) verified LK `ccci,modem_info_v2` tags (`version=3`, `tag_num=27`, `MT6855_S00`, `MOLY.NR15.R3.MP.V207`, `md_bank0_base=0xd0000000`, `17 NC + 5 C SMEM` regions) and `AP_CCIF0`/`MD_CCIF0` static RO state (`status-details.md:1543` area / `MODEM-GPS-NFC.md:235-277`).

### 1. Consolidated Bring-Up Status Table (`#90`)

State legend: **`Measured-live`** (observed on Cubot KingKong 11 hardware in a recorded live cycle) · **`Host-tested-only`** (code + synthetic host tests / `LLVM=1 W=1` build only; never run on hardware) · **`Not-started`** (design notes only; not implemented or tested live).

| Step | State | Implementing Commits | Exact Evidence Source & `file:line` Citations |
|---|---|---|---|
| **MD1 power and release** | **Measured-live** *(re-evaluated `#94`: power/clock/release + `0x5443000c`/`0x53320000` + teardown confirmed across 7 live cycles; `#94` stays OPEN pending standalone/post-HS3 probe + `pstore`/soak stability after overwritten `16:55:49`/`21:35:01` panics)* | `54b6e5a07`, `9ba1f96a7`, `086468b0c`, `7652b1504` | Live: [`status-details.md:1563-1579,1611-1620,1637-1646,1664-1673,1691-1698,1715-1724,1741-1752`](status-details.md#L1563-L1579), [`MODEM-GPS-NFC.md:296-329`](MODEM-GPS-NFC.md#L296-L329). Driver: [`mtk-md1-boot.c:2716-2904,4235-4374,5252-5429`](../../drivers/soc/mediatek/mtk-md1-boot.c#L2716-L2904). GPL (`MiCode` `beryl-u-oss` `68abb843`): `md_sys1_platform.c:221-287,666-926,1415-1537`, `modem_sys1.c:362-441`, `mtk-scpsys-mt6855.c:30-43`, `mtk-scpsys.c:736-842`. |
| **HS1** *(MD→AP `D2H_SRAM` ch 15, `240 B`)* | **Measured-live** *(arrived & parsed on 7/7 live cycles: `HS1 match=1 parsed=1`, `data0=0xffffffff`, `0x5555ffff`, `"ICCC"`)* | `a5936575b`, `9062af5da`, `086468b0c` | Live: [`status-details.md:1575,1615,1640,1666,1693,1717,1743`](status-details.md#L1575), [`MODEM-GPS-NFC.md:439,447-451`](MODEM-GPS-NFC.md#L439). Driver: [`mtk-ccci-hs.c`](../../drivers/soc/mediatek/mtk-ccci-hs.c), [`mtk-md1-boot.c:4235-4327`](../../drivers/soc/mediatek/mtk-md1-boot.c#L4235-L4327). |
| **HS2** *(AP→MD `H2D_SRAM` ch 15 + SMEM `0x0e` TLV + `0x13`/`0x14` Q0..Q15 init)* | **Measured-live** *(sent & accepted cleanly on 5/5 post-`87c6039f7` live cycles: `sram=172 smem=848`, `0x0c` `"CCCIEDBG"`, `0x0d` `"HS20"`, `ex=0`)* | `a5936575b`, `9062af5da`, `7652b1504`, `87c6039f7` | Live: [`status-details.md:1639-1644,1666,1693,1717,1743`](status-details.md#L1639-L1644), [`MODEM-GPS-NFC.md:440,453-485,574-612`](MODEM-GPS-NFC.md#L440). Driver: [`mtk-ccci-hs.c`](../../drivers/soc/mediatek/mtk-ccci-hs.c), [`mtk-md1-boot.c:4235-4327`](../../drivers/soc/mediatek/mtk-md1-boot.c#L4235-L4327). |
| **Q1 RPC** *(`CCCI_RPC_RX=32` → `TX=33` on `0x13` Q1)* | **Measured-live** *(33 boot requests answered live (`rpc_unhandled=0`): 8 `op=0x4002` SIM GPIO, 18 `op=0x4005` SIM/PMIC EINT, 1 `op=0x400e` DTSI query, 6 `op=0x4014` `AMMS_DRDI_CTRL` (`1` INIT + `5` COPY))* | `50b5ea635`, `ad11cff55`, `#96` | Live: [`MODEM-GPS-NFC.md §26`](MODEM-GPS-NFC.md#26-q1-rpc-0x4014-amms_drdi_ctrl--hs3_ready--97-live-dpmaifwwan0-cycle-738-g0e1256c31112-96-97-2026-12-18), [`status-details.md:1667-1669,1693,1717,1743`](status-details.md#L1667-L1669). Driver: [`mtk-md1-boot.c`](../../drivers/soc/mediatek/mtk-md1-boot.c). GPL (`MiCode` `68abb843`): `eccci/port/port_rpc.c:49-378,588-1315,1461`. |
| **Q4 FS** *(`CCCI_FS_RX=14` → `TX=15` on `0x13` Q4)* | **Measured-live** *(Option (b) `fs_real_roots=1` on `7.3.8-g0e1256c31112` / `ad11cff55` served all `889` Q4 FS ops with `fs_denied=11`, `fs_unhandled=0`, `0` `seqerr`; `-EAGAIN` + `ccci_shm_bm.c:602` cleared)* · **Host-tested-only** *(Option (a) `fs_scratch_roots=0`, `0x1024 CMPT_WRITE`)* | `081e149fe`, `d14f9603a`, `6c67ab7e4`, `4a62dbba6`, `a83dfc324`, `67a73d647`, `2a29f256a`, `d55c012dd`, `43db1f92e`, `6d490acb2`, `799cffe39`, `c36c66228`, `ad11cff55`, `#96` | Live Option (b): [`MODEM-GPS-NFC.md §26`](MODEM-GPS-NFC.md#26-q1-rpc-0x4014-amms_drdi_ctrl--hs3_ready--97-live-dpmaifwwan0-cycle-738-g0e1256c31112-96-97-2026-12-18), [`status-details.md`](status-details.md#2026-12-18--96-q1-rpc-0x4014-amms_drdi_ctrl--hs3_ready--97-live-dpmaifwwan0-cycle-738-g0e1256c31112). Driver: [`mtk-md1-boot.c`](../../drivers/soc/mediatek/mtk-md1-boot.c), [`mtk-ccci-hs.c`](../../drivers/soc/mediatek/mtk-ccci-hs.c). |
| **HS3** *(MD→AP `D2H_RINGQ0` ch 0 `MD_NORMAL_BOOT`)* | **Measured-live** *(`7.3.8-g0e1256c31112` / `ad11cff55`: `hs3=1`, `hs_rc=0`, `fsm=4 READY`, `ex=0`, `wdt_irq=0`, `Q0` control channel UP `0x80010000`, `Q5` `ch=10` `UART2_RX` `59 B` queued)* | `a5936575b`, `9062af5da`, `7652b1504`, `c546906ce`, `6c67ab7e4`, `67a73d647`, `2a29f256a`, `dbdb5291f`, `4de6936a0`, `4a642ca20`, `dea363f52`, `53c8ae411`, `0e1256c31`, `6d490acb2`, `799cffe39`, `c36c66228`, `ad11cff55`, `#96` | Live cycle (`7.3.8-g0e1256c31112`): [`MODEM-GPS-NFC.md §26`](MODEM-GPS-NFC.md#26-q1-rpc-0x4014-amms_drdi_ctrl--hs3_ready--97-live-dpmaifwwan0-cycle-738-g0e1256c31112-96-97-2026-12-18), [`status-details.md`](status-details.md#2026-12-18--96-q1-rpc-0x4014-amms_drdi_ctrl--hs3_ready--97-live-dpmaifwwan0-cycle-738-g0e1256c31112). Host tests: [`tests/test_mtk_ccci_hs.py`](tests/test_mtk_ccci_hs.py), [`tests/test_mtk_md1_boot.py`](tests/test_mtk_md1_boot.py). |
| **DPMAIF probe** *(`dpmaif@10014000` clocks, MMIO, DMA rings, SPI `238`)* | **Measured-live** *(verified pre-HS1 and post-HS3 on `7.3.8-g0e1256c31112` / `ad11cff55`: `l2_err=0`, `tx_err=0`, `wwan0` registered, clean teardown)* | `0e3da83d1`, `4f25cc23d`, `3af5c0bc9`, `e2311d588`, `eb188349a`, `4e3ecc75c`, `53c8ae411`, `0e1256c31112`, `ad11cff55` | Live (`7.3.8-g0e1256c31112`): [`status-details.md`](status-details.md#2026-12-18--96-q1-rpc-0x4014-amms_drdi_ctrl--hs3_ready--97-live-dpmaifwwan0-cycle-738-g0e1256c31112), [`MODEM-GPS-NFC.md §26`](MODEM-GPS-NFC.md#26-q1-rpc-0x4014-amms_drdi_ctrl--hs3_ready--97-live-dpmaifwwan0-cycle-738-g0e1256c31112-96-97-2026-12-18). Driver: [`clk-mt6855-peri.c:504-603`](../../drivers/clk/mediatek/clk-mt6855-peri.c#L504-L603), [`mtk-dpmaif-plat.c:23-27,790-845`](../../drivers/soc/mediatek/mtk-dpmaif-plat.c#L23-L27), [`mtk-md1-boot.c`](../../drivers/soc/mediatek/mtk-md1-boot.c). |
| **WWAN netdev** *(`wwan_register_ops` / `wwan0` + NAPI skeleton)* | **Measured-live** *(`7.3.8-g0e1256c31112` / `ad11cff55`: `DPMAIF WWAN netdev & data path registered` `links=1 max_links=22 txq=4 depth=2047 budget=128 mtu=1500..3000`; `ip link` observed `wwan0` `DOWN` for `30 s`, `l2_err=0`, `tx_err=0`, clean teardown)* | `b95257e46`, `e2311d588`, `ad11cff55`, `#97` | Live (`7.3.8-g0e1256c31112`): [`MODEM-GPS-NFC.md §26`](MODEM-GPS-NFC.md#26-q1-rpc-0x4014-amms_drdi_ctrl--hs3_ready--97-live-dpmaifwwan0-cycle-738-g0e1256c31112-96-97-2026-12-18), [`status-details.md`](status-details.md#2026-12-18--96-q1-rpc-0x4014-amms_drdi_ctrl--hs3_ready--97-live-dpmaifwwan0-cycle-738-g0e1256c31112). Driver: [`mtk-dpmaif-net.c`](../../drivers/soc/mediatek/mtk-dpmaif-net.c), [`mtk-md1-boot.c`](../../drivers/soc/mediatek/mtk-md1-boot.c). |
| **RX/TX** *(DL BAT/FRG/PIT -> `napi_gro_receive`, UL 8 B DRB + completion)* | **Host-tested-only** *(synthetic + ASan/UBSan + `LLVM=1 W=1` build only; zero live packets or IRQs)* | `0e3da83d1`, `87705dd5c`, `e2311d588` | Host tests/builds: [`status-details.md:1793-1840`](status-details.md#L1793-L1840), [`tests/test_mtk_dpmaif_data.py`](tests/test_mtk_dpmaif_data.py), [`tests/test_mtk_dpmaif_desc.py`](tests/test_mtk_dpmaif_desc.py). Driver: [`mtk-dpmaif-data.c`](../../drivers/soc/mediatek/mtk-dpmaif-data.c), [`mtk-md1-boot.c:4376-4428,5009-5072`](../../drivers/soc/mediatek/mtk-md1-boot.c#L4376-L4428). |
| **PDP attach** *(Q5 `WWAN_PORT_AT`/`MIPC`, SIM1 `AT+CPIN?`, `AT+CEREG?`, `AT+CGACT=1,1`)* | **Not-started** *(design only; `wwan_create_port()` for `CCCI_UART2` `10/12` / `CCCI_MIPC0` `214/215` not yet implemented)* | None *(design notes in `a5936575b`, `0e3da83d1`)* | Design: [`MODEM-GPS-NFC.md:510-530,866-875`](MODEM-GPS-NFC.md#L510-L530). Channel IDs only: [`mtk-ccci-hs.h:52-65`](../../drivers/soc/mediatek/mtk-ccci-hs.h#L52-L65) (zero `wwan_create_port` calls in `drivers/soc/mediatek/`). |
| **data** *(`wwan0` UP + IP/route/DNS + ping / SMS over SIM1)* | **Not-started** *(blocked behind HS3, DPMAIF/`wwan0` live probe, control ports, and PDP attach; excluded from `#97` Step 1)* | None *(plan notes in `0e3da83d1`)* | Plan & acceptance: [`MODEM-GPS-NFC.md:870-875`](MODEM-GPS-NFC.md#L870-L875), issues `#90` / `#97`. |

### 2. Go-Live Runbook for the Single Next Live Cycle

Execute the steps below **strictly in order** for the next single bounded live cycle (`#96` HS3 + `#97` Step 1 DPMAIF v3 / `wwan0` link check without PDP attach or RF TX):

1. **Required owner decisions (`#96` brief in [`MODEM-GPS-NFC.md §14`](MODEM-GPS-NFC.md#L659-L742), [`MODEM-LIVE-PROBE-PREFLIGHT.md §1`](MODEM-LIVE-PROBE-PREFLIGHT.md#L15-L24)):**
   - **Next live step (`#96` HS3 + `#97` Step 1 DPMAIF/`wwan0` link check, offline/no RF TX):** Needs explicit owner **`YES`** on **Option (a)** (`fs_scratch_roots=1` — volatile RAM-only slab tree for `Z:/X:/Y:/V:/U:/S:`, `T:`/`W:` RO, `OP_RESTORE`/`BIN_REGION_ACCESS`/`OTP_*` denied `-16`, zero real partitions read/opened), **plus** explicit owner authorization for (1) building/flashing/booting the updated kernel with `4f25cc23d` and (2) running one reversible live-probe cycle (`allow_md1_release=1 allow_dpmaif_probe=1`, `--observe-seconds <= 60`, no PDP attach, no packet TX).
   - **Fallback if Option (a) fails HS3 & future SIM1 PDP attach / RF calibration / cellular data (`#97` Step 2+):** Needs explicit owner **`YES`** on **Option (b)** (confined on-device access to real `/mnt/vendor/nvdata`, `/mnt/vendor/protect_f`, `/mnt/vendor/protect_s`, with verified host backups + SHA-256 sums and zero off-device export or path/data logging). **Do not** proceed to RF TX or SIM1 mobile data under Option (a) (`uncalibrated RF must not transmit`).
   - **Option (c):** Permanently stops modem bring-up (`allow_md1_release=0`, `allow_dpmaif_probe=0` permanently) and cancels all further live steps.

2. **Kernel that must be booted (verified from repository history and running kernel build identity):**
   - **Running kernel identity (`uname -a`):** `Linux kingkong-11 7.3.8-gbaaaa3604772 #1 SMP PREEMPT Fri Dec 11 14:40:00 UTC 2026 aarch64 GNU/Linux` (commit `baaaa3604772ceb8eb2a2e529b6f0c4c8f4f9cd`, `2026-12-16 09:41:44 +0100`).
   - **Repository ancestry verification (`git merge-base --is-ancestor 4f25cc23dd0211abd97ab297db747a1472605fa7 baaaa3604772ceb8eb2a2e529b6f0c4c8f4f9cd`):** **No (`ANCESTOR=no`)**. Commit `4f25cc23d` (`clk: mediatek: mt6855: register DPMAIF and CCIF infracfg_ao gates (#97)`) is **44 commits after** `baaaa3604772` on `main`.
   - **Result:** The running kernel `7.3.8-gbaaaa3604772` **does NOT contain** the `infracfg_ao` DPMAIF/CCIF clock gates (`ifrao_cldmabclk` `12`, `ifrao_dpmaif_main` `22`, `ifrao_dpmaif_26m_set` `25`, plus 6 `ifrao_ccif*` gates in `drivers/clk/mediatek/clk-mt6855-peri.c:504-603`). On `7.3.8-gbaaaa3604772`, `mtk_md1_dpmaif_get_clks()` (`mtk-md1-boot.c:4430-4453`) fails `-ENOENT` looking up `"infra-dpmaif-clk"` / `"infra-dpmaif-blk-clk"` / `"infra-dpmaif-rg-mmw-clk"` (`mtk-dpmaif-plat.c:23-27,812`) and `kingkong-11-modem-probe --dry-run` fails `infracfg_ao_clock_gates`. Running `/proc/config.gz` also has `# CONFIG_WWAN is not set`.
   - **Required kernel:** Build and boot `boot_a` from `main` **at or after `4f25cc23d`** (recommended: current `main` `>= b90cb79a8`), plus matching-`vermagic` modules (`wwan.ko` unless `CONFIG_WWAN=y`, `mtk-ccci-hs.ko`, `mtk-dpmaif-desc.ko`, `mtk-dpmaif-plat.ko`, `mtk-dpmaif-net.ko`, `mtk-dpmaif-data.ko`, `mtk-md1-boot.ko`), and verify after reboot that `/sys/kernel/debug/clk/clk_summary` contains `ifrao_cldmabclk`, `ifrao_dpmaif_main`, `ifrao_dpmaif_26m_set`, and all 6 `ifrao_ccif*` gates.

3. **Who performs the kernel update:**
   - **Strictly owner-level.** The guarded on-device OTA updater [`kingkong-11-kernel-update`](kingkong-11-kernel-update) (`sudo /usr/local/sbin/kingkong-11-kernel-update --boot <boot.img> --modules <modules.tar.gz> --sha256sums <SHA256SUMS> --slot a --reboot`, documented in [`ROOTFS.md:236-270`](ROOTFS.md#L236-L270)) is **owner-only**; **the worker and supervisor never flash and never reboot**. Keep Preloader (`0e8d:2000`) recovery and verified host backups of `persist`, `nvcfg`, `nvdata`, `protect1/2`, `seccfg`, `otp`, `frp`, and the boot chain intact (`AGENTS.md`).

4. **Exact probe harness commands (on the newly booted `>= 4f25cc23d` kernel):**
   - **Step A — Pre-flight dry-run (must exit `0` with every precondition `[PASS]` before any live load):**
     ```sh
     sudo ./Documentation/kingkong-11/kingkong-11-modem-probe \
       --dry-run \
       --sensitive-root-mode scratch \
       --module-dir <path-to-vermagic-matched-ko-dir> \
       --observe-seconds 15 </dev/null
     ```
     *(Add `--allow-builtin-wwan` if `CONFIG_WWAN=y` is built into the booted kernel instead of `wwan.ko`.)*
   - **Step B — Single reversible live cycle (only after owner Option (a) `YES`, dry-run exit `0`, and owner live-probe GO):**
     ```sh
     sudo ./Documentation/kingkong-11/kingkong-11-modem-probe \
       --execute-live \
       --confirm-live-probe CONFIRM \
       --owner-decision <issue-96-decision-token> \
       --sensitive-root-mode scratch \
       --allow-md1-release \
       --allow-dpmaif-probe \
       --module-dir <path-to-vermagic-matched-ko-dir> \
       --observe-seconds 15 \
       --evidence-dir ./modem-probe-evidence </dev/null
     ```
     *(Token constraints: `--owner-decision` matches `^[A-Za-z0-9][A-Za-z0-9_-]{0,31}$`; `--observe-seconds <= 60`; `--fs-mode-param` defaults to `fs_scratch_roots` and maps `scratch` → `fs_scratch_roots=1` per `kingkong-11-modem-probe:46-57,370-383`. The harness loads `wwan.ko` → `mtk-ccci-hs.ko` → `mtk-dpmaif-desc.ko` → `mtk-dpmaif-plat.ko` → `mtk-dpmaif-net.ko` → `mtk-dpmaif-data.ko` → `mtk-md1-boot.ko allow_md1_release=1 allow_dpmaif_probe=1 fs_scratch_roots=1`, observes `wwan0` link state read-only for `15 s` with zero TX/PDP/AT, and always executes reverse `rmmod` in `finally:`.)*

5. **Expected kernel & harness log lines (`drivers/soc/mediatek/mtk-md1-boot.c`, `kingkong-11-modem-probe`):**
   - **PASS (`exit 0`, all required):**
     - `SMC LET_MD_GO: a0=0x0 status0=0x0 status1=0x0 slave=0x1` (`mtk-md1-boot.c:4270`)
     - `post-release (hs_rc=0 fsm=4 fail=0): boot0=0x5443000c (exp=0x5443000c, ...) boot1=0x53320000 irq=(...) wdt_irq=0 rchnum=0x... ex=0` (`mtk-md1-boot.c:4294-4299`)
     - `HS1 match=1 parsed=1 (data0=0x... seq=... feat_q=1) hs2_sent=1 (sram=... smem=...) hs3=1 rpc=26 last_rpc=0x... rpc_unhandled=0 fs_seen=... fs=... fs_denied=... last_fs=0x... fs_st=... fs_unhandled=0 fs_pol_stop=0` (`mtk-md1-boot.c:4316-4326`)
     - `HS3 verified: data0=0x... ch=0 seq=... assert=... boot_ready_id=0x...` (`mtk-md1-boot.c:4329-4333`)
     - `DPMAIF v3 probe setup OK: cap=0x4 rst_ver=1 coda=0x... infra=0x... irq=(...,...) bat=8192 pit=16384 sta=(...) l2=(...)` (`mtk-md1-boot.c:5183-5192`, non-zero `coda=`)
     - `DPMAIF WWAN netdev & data path registered: links=1 max_links=... txq=4 depth=2047 budget=128 mtu=1500..3000` (`mtk-md1-boot.c:5109-5113`)
     - `MD1 MTCMOS powered OFF (con=0x00000008 sta=0xda01103e)` (or `MD1 MTCMOS already OFF ...`) + `SMC flight_mode(1): a0=0x0 ...` (`mtk-md1-boot.c:2695,2766-2770`)
     - Harness summary (`kingkong-11-modem-probe:1078-1117`): `stage=HS3_READY`, `hs_rc=0`, `fsm=READY`, `hs3=True`, `DPMAIF: status=net_registered ... l2_err=0 tx_err=0`, `Teardown: mtcmos=powered_off flight_mode_1=True rmmod_ok=True remaining=[] wwan0_after=False same_boot=True`.
   - **FAIL (any triggers failure & immediate teardown):**
     - `Q4 FS op=0x... unsupported/err (...)` (`mtk-md1-boot.c:3927`) or `Q1 RPC op=0x... unsupported/err (...)` (`:4081`)
     - `CCIF exception channel raised while waiting Q0 (rchnum=0x...` (`:4168`) or `MDSS EX_OVERVIEW v5: ...` (`:3276`, e.g. `nvram_drval_fat.c:1104`)
     - `MD1 release/handshake failed: hs_rc=... (fsm=... fail=...)` (`:4362`)
     - `DPMAIF probe disabled (allow_dpmaif_probe=0)` (`:5405`), `DPMAIF L2 err irq=...` (`:4391`), or `DPMAIF TXQ... done err=...` (`:4951`)
     - `MD1 MTCMOS disable timeout (sta=0x...)` (`:2758`), `scratch FS teardown incomplete on unload` (`:5471`), or any kernel `Oops:` / `BUG:` / `kernel BUG at` / `Kernel panic` / `SError Interrupt` / `EMI_MPU`.

6. **Abort criteria (`kingkong-11-modem-probe:500-740,1241-1271,1482-1486`):**
   - **Pre-load abort (exit `1`, zero HW touch):** missing guard arg, non-root UID, pre-loaded modem module, pre-existing `wwan0`, missing `infracfg_ao` clock gate in `clk_summary`, missing `dpmaif@10014000` / `mddriver` DT node, missing `.ko`, `vermagic` mismatch, or missing module param.
   - **Live abort (triggers `finally:` reverse `rmmod` + `md1_power_off_hw()`, `mtk-md1-boot.c:5381-5403,5421-5429`):** any `insmod` failure (`-EPERM`, `-ENODEV`, `-ENODATA`, `-EPROTO`, `-ETIMEDOUT`, `-ENOMEM`), `10 s` subprocess timeout, `CCIF_EX` / `EX_OVERVIEW v5` / `MD_WDT` IRQ, `Q4 FS` unsupported/ring error, `DPMAIF L2 err` / `TXQ done err`, `Oops`/`BUG`/`SError`/`EMI-MPU` fault, or `boot_id` change. On any unexpected reset, **do not retry**; capture `/sys/fs/pstore/dmesg-ramoops-0` on the very first boot before another crash overwrites `ramoops`.

7. **Teardown verification:**
   - Verify `dmesg` shows `MD1 MTCMOS powered OFF` (or `already OFF`), `SMC flight_mode(1): a0=0x0`, and zero `scratch FS teardown incomplete` / `WARN` lines (`mtk-md1-boot.c:2695,2766-2770,5469-5475`).
   - Verify every `rmmod` in reverse order (`mtk_md1_boot` → `mtk_dpmaif_data` → `mtk_dpmaif_net` → `mtk_dpmaif_plat` → `mtk_dpmaif_desc` → `mtk_ccci_hs` → `wwan`) exited `0`.
   - Verify `/proc/modules` has `0` modem modules (`remaining=[]`), `/sys/class/net/wwan0` is absent (`wwan0_after=False`), `/proc/interrupts` has `0` leftover `ccif`/`dpmaif`/`md-wdt` IRQs, and `/proc/sys/kernel/random/boot_id` matches baseline (`same_boot=True`).

8. **What to wipe afterwards:**
   - **Option (a) RAM-scratch tree:** Destroyed in-kernel on teardown (`mtk_md1_scratch_teardown()` at `mtk-md1-boot.c:5204` → `mtk_ccci_scratch_fs_destroy()` with `alloc_balance == 0` check + `mtk_md1_boot_exit()` check at `:5469-5475`); confirm `0` scratch mounts or NVRAM files exist on disk.
   - **Logs & evidence artifacts:** Verify `./modem-probe-evidence/probe-summary-*.{txt,json}` (filtered by `assert_sanitized_text()`) and `dmesg`/journal contain **zero** paths, filenames, IMEI/IMSI/ICCID/serials, or calibration data; delete any temporary raw `dmesg` scratch files after parsing, and keep `main`, stashes, and `omnipha_mt6855_defconfig` clean. *(If **Option (b)** is ever authorized later: also wipe any `ccci_fsd` `is_protect_path` logs and temporary `libnvram` `AllFile`/`AllMap`/`RestoreFlag` artifacts, and restore `nvdata`/`protect_f`/`protect_s` from host backups if rollback is desired.)*

### 3. Remaining Unknowns & Settling Measurements

| # | Unknown (Unmeasured on `KINGKONG_11`) | Single Measurement That Settles It |
|---|---|---|
| 1 | Whether `MOLY.NR15.R3.MP.V207` passes `HS3` under **Option (a)** (`fs_scratch_roots=1` empty RAM tree) vs requiring `OP_RESTORE` (`0x1021`), factory `CALIBRAT`/`NVD_IMEI`, or `X:` (`protect_f`) via **Option (b)** | One owner-authorized `--execute-live --sensitive-root-mode scratch` cycle of `kingkong-11-modem-probe` on a booted `>= 4f25cc23d` kernel (checking `HS3 verified:` vs `Q4 FS` `0x1021` / `EX_OVERVIEW v5`). |
| 2 | Exact `Q4` opcode/root sequence requested by `MOLY.NR15.R3.MP.V207` after `Q4 FS[4]` (`seq=3`), and whether `X:` (`protect_f`) is retried or required before `HS3` | The ordered `Q4 FS[N]` (`op`, `status`, static `class=`) summary from the same single Option (a) live cycle. |
| 3 | `#94` repeated-probe / post-teardown stability and future reset attribution *(historical `16:55:49` and `21:35:01` `dmesg-ramoops-0` dumps were overwritten by `21:37` `#81 camsv` crashes and cannot be recovered retroactively)* | A zero-`/dev/mem` repeated-probe + `>= 15 min` post-`rmmod` soak check verifying unchanged `boot_id`, clean `dmesg`, and empty `/sys/fs/pstore` (and immediate first-boot `/sys/fs/pstore/dmesg-ramoops-0` capture if any reset occurs). |
| 4 | Live `DPMAIF_PD_AP_CODA_VER` (`0x1022d46c`) value, `BAT_INIT`/`PIT_INIT` `BIT(31)` clear timing, `0` SPI `238` L2 error IRQs, and `wwan0` link creation (`ARPHRD_NONE`, `mtu 1500`) | The single `--execute-live` cycle (`allow_md1_release=1 allow_dpmaif_probe=1`) on a `>= 4f25cc23d` kernel once `HS3` completes (`DPMAIF v3 probe setup OK:` + `DPMAIF WWAN netdev & data path registered:` + `ip -o link show dev wwan0`). |
| 5 | Whether Gen97 `dpmaif@10014000` uses `NRL2_DPMAIF_DL_PIT_INIT` (`pd_dl+0x20`) vs `t7xx` `DL_DLQPIT_INIT` (`0x1022d900`), and whether explicit `DPMAIF_AO_DL_PIT_SEQ_END` (`0x0c40 = 251`) init is required | `PIT_INIT` completion (`BAT_INIT`/`PIT_INIT` clear `BIT(31)`) in the live DPMAIF probe (`coda=`, `sta=`) plus `pit_seq` sequence observation on the first live DL RX packet. |
| 6 | Hardware routing/role of secondary DT IRQ `SPI 259` (`dpmaif@10014000` `interrupts[1]`) vs `SPI 238` | Reading `/proc/interrupts` (`dpmaif` primary/aux IRQ counts) during the live DPMAIF probe and RX/TX test. |
| 7 | Whether `MOLY.NR15.R3.MP.V207` accepts raw un-muxed AT commands on `CCCI_UART2` (`10/12` Q5 → `/dev/wwan0at0`) or mandates GSM 07.10 MUX (`AT+CMUX` / `n_gsm`), and whether MIPC (`CCCI_MIPC0` `214/215` Q5) startup messages are mandatory | Once Q5 `WWAN_PORT_AT` (`/dev/wwan0at0`) is implemented and registered post-HS3, sending one `AT\r` command on `/dev/wwan0at0` (checking `OK` vs CMUX/timeout). |
| 8 | Whether `AT+CGACT=1,1` automatically binds `cid=1` to `ccmni0` (`msg_pit.channel_id = 0` / `wwan0`) or requires vendor AT (`AT+CGDATA="M-CCMNI",1` / `AT+EPDN`) / MIPC, and whether SIM1 network attach / RF TX requires Option (b) real RF `CALIBRAT` / `NVD_IMEI` | An owner-authorized post-Option-(b) SIM1 data-attach test (`AT+CPIN?`, `AT+CEREG?`/`AT+C5GREG?`, `AT+CGDCONT=1,...`, `AT+CGACT=1,1`, `AT+CGPADDR=1`) observing whether `ping -I wwan0` exchanges UL/DL DPMAIF packets on `if_id=0`. |
| 9 | Proprietary firmware internals outside GPL kernel source: BL31 `0xc200040b`/`0x82000415` APC/remap tables, `boot1 = 0x53320000` sub-state, and `nvram_drval_fat.c` `code[1] = 0x00000a83` | Out of GPL scope unless an EMI-MPU/BL31 fault occurs during live bring-up; settled only by observing whether live probes pass without EMI-MPU violations (`boot0 == 0x5443000c`, `ex=0`). |

---

## 2026-12-17 · Cellular Modem Loader & Mainline CCCI/DPMAIF Design (`#90`)

> **Scope:** Read-only static analysis of `/dev/disk/by-partlabel/lk_a` (`4,194,304 B`) and `/dev/disk/by-partlabel/md1img_a` headers (`209,715,200 B`), read-only inspection of live `/sys/firmware/devicetree/base` on `7.3.8-gbaaaa3604772`, and upstream `drivers/net/wwan/` (`v7.3.8` & `linux-next`) comparison. Zero modem/CCIF/DPMAIF/PMIC writes, zero kernel/DT changes, zero private IDs or firmware payloads dumped.

### 1. Static Analysis of Stock `lk_a` (`lk` Sub-Image)

In `lk_a`, the `lk` MKIMG sub-image starts at file offset `0x0` with a `0x200`-byte MKIMG header (`dsize = 0xac188`, AArch64 payload at `lk_a+0x200..0xac388`, linked at virtual base `0xffff000050f00000`). Below, `lk+<off>` denotes offsets inside the `lk` payload (`lk_a` file offset = `lk+<off> + 0x200`).

#### 1.1 Call Sequence (`app_load_modem` → `ccci_let_md_go`)

The boot caller at `lk+0xb464` invokes **`app_load_modem(fdt, b_mode)`** at **`lk+0x1e764`** (`lk_a+0x1e964`, asserted `== NO_ERROR` at `lk+0xb5d4`):

1. **Enable check (`lk+0x1e784..0x1e7b4`):** Calls DT/env setup (`lk+0x1d080`) and MD1 enable check (`lk+0x1d590`). If MD1 is disabled, logs `"[CCCI]MD not EN, power off directly"`, calls `ccci_md_power_off()` (`lk+0x69798`), and returns `0`.
2. **Trace & tag init (`lk+0x1e790..0x1e79c`):** Calls `ccci_lk_trace_init()` (`lk+0x1f194`, `16 KiB` buffer) and `ccci_lk_tag_info_init()` (`lk+0x20e40`, allocates `64 KiB` mblock `"ccci_tag_mem"` and initializes `struct ccci_lk_info` v3).
3. **Boot-mode branch (`lk+0x1e7a4..0x1e7b0`):** `lk+0x69d6c` tests `b_mode & 0xff`: for META (`2`) or Factory (`8`), LK calls `load_soc_modem_image_only()` (`lk+0x1e948`), skips SMEM/MPU/release, and powers off MD1.
4. **Normal-boot image load, Bank0/1 MPU, and Bank0/1 remap (`lk+0x1e7f4` → `load_soc_modem_image_only` `lk+0x1e948`):**
   - Allocates `"md_mem_usage"` mblock (`lk+0x1ce48`, default limit `0x20000000` = `512 MiB`) → `md_bank0_base`.
   - Reads the sub-image table (`lk+0x85e48`): `type=1` `"md1rom"`, `type=2` `"md1dsp"`, `type=4` `"md1drdi"` from partition `"md1img"` (`md1img_a`).
   - Loads `"md1rom"` via `load_image_by_name()` (`lk+0x1ee58` → `lk+0x60694`) to `md_bank0_base`, then calls `ccci_main_img_parsing(pa, sz, &tail)` (`lk+0x1d5b8` → `get_check_header` `lk+0x1dc5c`) to parse the `512 B` `CHECK_HEADER` v6 trailer, construct the MD memory-block list (`ccci_insert_mem_node` `lk+0x1f508`), and record `md_platform`, `md_build_time`, `md_build_ver`, `md_capability`, `md1_chk`, `md1img`, `udc_en`, `consys_size`, `nv_cache_shm_size`, and `drdi_version` tags.
   - Loads `"md1dsp"` (`md_bank0_base + dsp_off`) and `"md1drdi"` (when enabled and `drdi_version == 3`), then calls `ccci_update_base_to_mem_tbl(md_bank0_base)` (`lk+0x1fda0`).
   - Calls `apply_md_mpu_region_setting(tbl, num_blks)` (`lk+0x2024c`), which coalesces/flags padding blocks (`flags |= 0x10`), queries padding MPU slots (`lk+0x69a14` → region `40`), and updates `blk_id` `0..3` (plus padding blocks on region `40`), `4`/`5` (DSP RO/RW via `apply_dsp_region_mpu` `lk+0x2057c`/`0x2062c`), and `6` (DRDI via `apply_drdi_region_mpu` `lk+0x20690`) in the static MPU table (`lk+0xab6d8`).
   - Calls **`ccci_apply_md_bank0_1_hw_remap(md_bank0_base)`** (`lk+0x209a0`), issuing **TF-A SiP SMC `0xc200040b`** via `lk+0x14c70`:
     - `w1 = 1` (`MD_BANK0_HW_REMAP`), `x2 = lower_32_bits(md_bank0_base)`, `x3 = upper_32_bits(md_bank0_base)` → returns `BANK0_MAP0..2` (`res.a1..a3`).
     - `w1 = 2` (`MD_BANK1_HW_REMAP`), `x2 = lower_32_bits(md_bank0_base)`, `x3 = upper_32_bits(md_bank0_base)` → returns `BANK1_MAP0..3` (`res.a0..a3`).
   - Appends `md_mem_layout` & `md_bank0_base` tags and queues up to `32` unused/padding blocks at `lk+0xee1c8` for later `mblock_free`.
5. **AP-MD shared memory & Bank4/SIB remap (`lk+0x1e804` → `lk+0x1b6f8`):**
   - `smem_sib_init` (`lk+0x1b72c..0x1b858`): if `sib_size > 0`, allocates `"md1_sib_mem"`, calls `ccci_apply_md_sib_remapping()` (`lk+0x20c0c`, **SMC `0xc200040b`**, `w1 = 4`, `x2/x3 = sib_pa`), updates `blk_id = 7`.
   - `smem_noncacheable_init` (`lk+0x1b858..0x1bdd4`): allocates `"ap_md_nc_smem"`, calls `md_smem_remapping_helper()` (`lk+0x1cd2c`) → `ccci_apply_md_bank4_remap_by_slot(ap_addr, slot)` (`lk+0x20b3c`, **SMC `0xc200040b`**, `w1 = 3`, `x2/x3 = ap_addr`, `w4 = slot`) in `32 MiB` slots (`0x40000000 + (slot << 25)`, `slot = 0..7`), updates `blk_id = 10` (NC SMEM) and `blk_id = 8` (item ID `0x16`).
   - `smem_cacheable_init` (`lk+0x1bdd4..0x1c6a8`): allocates `"ap_md_c_smem"` and updates `blk_id = 9` (C SMEM) and `blk_id = 8` (item ID `0x16`).
6. **EMI-MPU programming (`lk+0x1e80c` → `ccci_plat_apply_mpu_setting` `lk+0x6992c`):**
   - Iterates the 12-entry `24 B`-stride table at `lk+0xab6d8` (`lk_a+0xab8d8`), skipping entries with `!(flags & 0x1)` or `(flags & 0x80)`:
     - If `flags & 0x2` (padding region `40`), calls `emi_mpu_set_apc_smc(region_id, blk_id)` (`lk+0x17770`) → **SMC `0x82000415`**, `w1 = 6`, `w2 = region_id`, `w3 = entry[+0x10]`.
     - Calls `emi_mpu_set_protection(&region_info)` (`lk+0x17888`). Because `lk+0x2bc8` hard-returns `2`, LK executes the TEE path (`lk+0x17960`): **SMC `0x82000415`**, `w1 = 0`, `x2 = start >> 12`, `x3 = end >> 12`, `w4 = region_id`. (A non-TEE fallback at `lk+0x178c8..0x179e4` writing `0x10350ef0` is unreachable dead code.)
   - **Important:** LK does **not** pass domain access-permission bitmasks for normal regions `32..43`; **TF-A BL31 (`tee_a`) owns the per-region EMI-MPU domain permission matrix** (`0x82000415` handler).
7. **Free padding mblocks (`lk+0x1e814..0x1e868`):** Frees recorded unused/padding slices back to AP DRAM via `mblock_free()` (`lk+0x1cfe8`).
8. **Lock HW remap (`lk+0x1e86c` → `ccci_set_hw_locked` `lk+0x20d08`):** Issues **SMC `0xc200040b`, `w1 = 8`** (`MD_HW_REMAP_LOCKED`).
9. **Finalize tags & FDT (`lk+0x1e870..0x1e928`):** Appends `hdr_count`, `hdr_tbl_inf`, `err_trace`, and calls `ccci_update_md_arg_info_to_dt()` (`lk+0x210e0`), writing `/soc/mddriver/ccci,modem_info_v2` (`48 B`) and `/soc/mddriver/md_attr_node` (`compatible = "mediatek,md_attr_node"`).
10. **MD1 MTCMOS power-on (`lk+0x1e92c` → `ccci_md_power_on` `lk+0x6987c`):** Writes `0x0b160001` to `0x1c001000` (`scpsys POWERON_CONFIG_EN`), sets `BIT(14)` in `0x1c001008`, clears `bits [9:8]` (`0x300`) of `0x10000000` (`md1_clk_mod`), and calls `spm_mtcmos_ctrl_md1_enable()` (`lk+0x40fd0`, polling `0x1c001f34 & 1` on `0x1c001e00` and writing `0x200` to `0x10001c58`).
11. **Release modem CPU (`lk+0x1e930` → `ccci_let_md_go` `lk+0x20dac`):** Issues **SMC `0xc200040b`, `w1 = 6`, `w2 = 1`** (`Trigger MD run`), logging `md_power_value`, `HW code`, and `SW_version` from `res.a0..a2`, returning `0` if `res.a0 == 0` else `-1`.

#### 1.2 EMI-MPU Region Table (`lk+0xab6d8`, `12 × 24 B`) & Live Boot Evidence

| Table index | `region_id` | Default `blk_id` | Default `flags` | Assigned content (from `apply_*` / `smem_*` callers) |
|---|---|---|---|---|
| `0` | `32` | `0` | `0x00` | MD Bank0 sub-region `0` (`md1rom` RO/code) |
| `1` | `33` | `4` | `0x00` | `md1dsp` RO (`apply_dsp_region_mpu` `lk+0x2057c`) |
| `2` | `34` | `5` | `0x00` | `md1dsp` RW (`apply_dsp_region_mpu` `lk+0x2062c`) |
| `3` | `35` | `6` | `0x00` | `md1drdi` (`apply_drdi_region_mpu` `lk+0x20690`) |
| `4` | `36` | `1` | `0x00` | MD sub-region `1` |
| `5` | `37` | `2` | `0x00` | MD sub-region `2` |
| `6` | `38` | `3` | `0x00` | MD sub-region `3` |
| `7` | `39` | `7` | `0x00` | `md1_sib_mem` (`smem_sib_init` `lk+0x1b810`) |
| `8` | `40` | `0` | `0x02` | Dynamic padding MPU region (relates `blk_id` via SMC `0x82000415` `w1=6`) |
| `9` | `41` | `8` | `0x00` | Shared SMEM common block `0x16` (`config_smem_common_mpu`) |
| `10` | `42` | `10` | `0x00` | `ap_md_nc_smem` (`lk+0x1bd74`) |
| `11` | `43` | `9` | `0x00` | `ap_md_c_smem` (`lk+0x1c648`) |

- **Critical live-system observation (`7.3.8-gbaaaa3604772`, read-only `/sys/firmware/devicetree/base`):** Stock `lk_a` **already runs `app_load_modem()` before jumping to mainline Linux**:
  - `/soc/mddriver/ccci,modem_info_v2` (`48 B`) is live: `base = 0xbf6f0000`, `size = 0x17c0`, `version = 3`, `tag_num = 27`, `md_enable_bitmap = 1`, `md_low_power_addr = 0x8e01fc00`, and `/soc/mddriver` has no `status = "disabled"`.
  - `/reserved-memory/` contains LK-injected `no-map` regions: `mblock-25-ccci_tag_mem` (`0xbf6f0000`, `64 KiB`), `mblock-26-md_mem_usage` (`0xd0000000`, `0x01fb0000`), `mblock-27-md_mem_usage` (`0xd3000000`, `0x000f0000`), `mblock-28-md_mem_usage` (`0xd4000000`, `0x073a0000`), `mblock-29-md_mem_usage` (`0xeb880000`, `0x01a80000`), `mblock-30-ap_md_nc_smem` (`0x8e000000`, `0x00120000`), `mblock-31-ap_md_c_smem` (`0x8a000000`, `0x02960000`).

### 2. `md1img_a` MKIMG & `CHECK_HEADER` v6 Load Layout

Read-only header parsing of `/dev/disk/by-partlabel/md1img_a` (`209,715,200 B`) shows a chained `0x200`-byte MKIMG (`magic = 0x58881688`, `ext_magic = 0x58891689`, `hdr_ver = 1`, `align = 16`) image list:

- **Primary & sub-images loaded by LK:**
  - `md1rom` at `md1img_a+0x0`: `dsize = 0x1fa3ce0` (`33,176,800 B`), `img_type = 0x1000000`, followed by `cert1md` (`0x6d9 B`) and `cert2` (`0x3d6 B`).
  - `md1drdi` at `md1img_a+0x1fa4da0`: `dsize = 0x394a0` (`234,656 B`), followed by `cert1`/`cert2`.
  - `md1dsp` at `md1img_a+0x1fdf2d0`: `dsize = 0x5ad1d8` (`5,951,960 B`), followed by `cert1`/`cert2`.
  - Remaining non-boot MKIMG entries (`0x258d540..0x3c12520`, `img_list_end = 1` at `md1_file_map`): `md1_filter*` (7 variants), `md1_emfilter`, `md1_dbginfodsp`, `md1_dbginfo`, `md1_mddbmeta`, `md1_mddbmetaodb`, `md1_mddb`, `md1_mdmlayout`, `md1_file_map`.
- **`CHECK_HEADER` v6 trailer (`md1img_a+0x1fa3ce0`, `512 B` at end of `md1rom`):**
  - `magic = "CHECK_HEADER"`, `header_verno = 6`, `product_ver = 0x2`, `image_type = 0xe`, `platform = "MT6855_S00"`, `build_time = "2025/05/15 11:13*TK_MD*NLWCG_6855"`, `build_ver = "MOLY.NR15.R3.MP.V207"`, `hdr_size = 512`.
  - `mem_size = 0x1d300000` (`467 MiB`), `md_img_size = 0x1fdce9c`, `dsp_off = 0x1c9e0000`, `dsp_size = 0x920000` (`9.125 MiB`), `drdi_rt_size = 0x394a0` (matches `md1drdi` `dsize`).
  - **Bank0/Bank1 & padding split (`md_bank0_base = 0xd0000000` on live boot):**
    - `region[0]`: `0x00000000 + 0x03000000` (`padding[1]` `0x01fb0000 + 0x01050000` freed → leaves `mblock-26` `0xd0000000 + 0x01fb0000`, holding `md1rom`).
    - `region[1]`: `0x03000000 + 0x01000000` (`padding[2]` `0x030f0000 + 0x00f10000` freed → leaves `mblock-27` `0xd3000000 + 0x000f0000`).
    - `region[2]`: `0x04000000 + 0x05200000` and `region[3]`: `0x09200000 + 0x14100000` (`padding[0]` `0x0b3a0000 + 0x104e0000` freed → leaves `mblock-28` `0xd4000000 + 0x073a0000` and `mblock-29` `0xeb880000 + 0x01a80000`, which includes `md1dsp` at `0x1c9e0000` = `0xec9e0000`).
    - TF-A `MD_BANK0_HW_REMAP` (`w1=1`) maps MD `0x0000_0000..0x0FFF_FFFF` (`256 MiB`) and `MD_BANK1_HW_REMAP` (`w1=2`) maps MD `0x1000_0000..0x1FFF_FFFF` (`256 MiB`) from `md_bank0_base` (`0xd0000000`), while `MD_BANK4_HW_REMAP` (`w1=3`) maps `32 MiB` SMEM slots starting at MD `0x4000_0000` (`ap_md_nc_smem` / `ap_md_c_smem`).

### 3. Upstream WWAN Comparison (`v7.3.8` & `linux-next`)

Checked `drivers/net/wwan/` in this tree (`v7.3.8`) and `linux-next` (`drivers/net/wwan/`, `include/linux/wwan.h`, `drivers/soc/mediatek/`, `drivers/mailbox/`): **zero** upstream MediaTek SoC CCCI/CCIF/DPMAIF driver exists.

| Upstream component | What is reusable | What is NOT reusable (MT6855 SoC gap) |
|---|---|---|
| **`wwan_core` (`include/linux/wwan.h`, `wwan_core.c`)** | **Directly reusable:** `wwan_create_port()` (`WWAN_PORT_AT`, `WWAN_PORT_MIPC`, `WWAN_PORT_MBIM`), `wwan_port_rx`/`txon`/`txoff`, `wwan_register_ops()` + `wwan_netdev_drvpriv()` for `wwan0..N` netdevs. | Core framework only; provides no MediaTek CCCI/CCIF/DPMAIF transport. |
| **`drivers/net/wwan/t7xx` (`t7xx_dpmaif.c`, `t7xx_reg.h`)** | **Register map & ring logic largely reusable:** `t7xx_reg.h` uses the exact same `DPMAIF_AO_BASE` (`0x10014000`) and `DPMAIF_PD_BASE` (`0x1022d000`) offsets and BAT/FRG/PIT/DRB ring descriptors as MT6855 `dpmaif@10014000` (`mediatek,dpmaif_ver = 3`, `dl_bat_entry_size = 0x2000`). | `t7xx_dpmaif.c` hard-wires `hw_info->pcie_base`, `DPMAIF_PORT_MODE_PCIE` (`BIT(30)`), `DPMAIF_PCIE_MODE_SET_VALUE` (`0x55`), and PCIe MAC IRQ/reset/ATR helpers; MT6855 uses platform MMIO (`0x10014000`, `0x1022c000..0x1022e000`), GIC SPIs `238`/`259`, 3 `infra-dpmaif-*` clocks, and `icc-mdspd-bw`. |
| **`t7xx_port_proxy.c`, `t7xx_port_ctrl_msg.c`, `t7xx_netdev.c`** | **Protocol & NAPI pattern reusable:** `struct ccci_header` (`16 B`), `struct ctrl_msg_header` (`CTL_ID_HS1/2/3_MSG`, `CTL_ID_PORT_ENUM`, `CTL_ID_MD_EX*`), `PORT_CH_*` channel IDs (`UART2` AT, `MIPC`, `CONTROL`), and NAPI/GRO CCMNI RX/TX flow. | `t7xx` runs control/AT over PCIe `CLDMA` + `MHCCIF` (`0x10024000`), whereas MT6855 `mdhif_type = 6` uses **SoC CCIF (`0x10209000` AP / `0x1020a000` MD, 512 B SRAM, SPI `228`/`229`) + AP-MD SMEM (`mblock-30/31`)**; no `CLDMA` is used for control on `mdhif_type = 6`. |
| **`rpmsg_wwan_ctrl.c`** | Pattern for minimal `wwan_create_port` wrapping a messaging bus. | Requires Linux `rpmsg_device` endpoints (Qualcomm GLINK/SMD), incompatible with raw CCIF SRAM/SMEM without a custom rpmsg bridge. |
| **Userspace (`ModemManager` `mtk` plugin)** | Existing `mm-plugin-mtk` / `mm-broadband-modem` handles `wwan` + `net` + AT ports. | `mm-plugin-mtk.c` currently matches `drivers = {"mtk_t7xx"}` + MBIM (`0x14c3`); AT-over-CCCI + `wwan_ops` IP bearer needs either `WWAN_PORT_AT` matching or a lightweight udev/bearer adaptation. |

### 4. Minimal Mainline Architecture & First Testable Step

#### 4.1 Stage Split

1. **Pre-Linux bootloader stage (stays in `lk_a` + `tee_a`):**
   - `md1img_a` verification and loading (`md1rom`, `md1dsp`, `md1drdi`), EMI-MPU `32..43` setup (`0x82000415`), Bank0/1/4/SIB remaps + `MD_HW_REMAP_LOCKED` (`0xc200040b`), MD1 MTCMOS power-on, and `ccci_let_md_go()`.
   - Because `lk_a` already executes this before Linux starts and locks remaps in BL31, **Linux must not reload `md1img_a` or reprogram Bank0/1/4**; Linux must preserve `/reserved-memory/mblock-25..31-*` `no-map` reservations in its boot DTB.
2. **Kernel side (3 clean module/driver boundaries under `drivers/net/wwan/mtk_ccci/` or `drivers/soc/mediatek/` + `drivers/net/wwan/`):**
   - **`mtk-ccif` (mailbox/doorbell transport):** Platform driver binding `mediatek,ccci_ccif` (`0x10209000` AP CCIF, `0x1020a000` MD CCIF, `512 B` SRAM, SPI `228`/`229`, `6` clocks). Exposes channel trigger + SRAM/RX ISR dispatch.
   - **`mtk-ccci-core` (state machine + SMEM + WWAN port mux):** Platform driver binding `mediatek,mddriver`. Parses `ccci,modem_info_v2` and `mblock-25-ccci_tag_mem` + `mblock-30/31` (`ap_md_nc_smem`, `ap_md_c_smem`), runs `HS1 -> HS2 -> HS3` / exception handshake over CCIF + SMEM ring, frames `16 B` `ccci_header` packets, and registers control ports via `wwan_create_port(..., WWAN_PORT_AT, ...)` (and `WWAN_PORT_MIPC` / `WWAN_PORT_MBIM` if enumerated by firmware).
   - **`mtk-dpmaif` (SoC packet DMA + CCMNI netdev):** Platform driver binding `mediatek,dpmaif` (`0x10014000`, `0x1022d000`, `0x1022c000`, `0x1022e000`, SPI `238`/`259`, `3` clocks, `icc-mdspd-bw`). Reuses `t7xx_dpmaif` register/ring logic parameterized for SoC MMIO (no `DPMAIF_PORT_MODE_PCIE`) and exposes `wwan0..N` via `wwan_register_ops()`.
3. **Userspace side:**
   - Primary control: `/dev/wwan0at0` (`WWAN_PORT_AT`), plus `n_gsm` / `gsm0710muxd` only if `MOLY.NR15.R3.MP.V207` requires GSM 07.10 MUX over a single AT channel rather than dedicated CCCI channels, and `ModemManager` + `NetworkManager` (or `ip` + AT data-call setup) driving `wwan0`.

#### 4.2 Explicit Unknowns (Not Measured Here)

- **TF-A BL31 (`tee_a`) internals:** Exact SoC remap MMIO addresses programmed by SMC `0xc200040b` (`w1=1,2,3,4,8`) and exact EMI-MPU domain APC permission matrix enforced by SMC `0x82000415` (`w1=0,6`).
- **Live `mblock-25-ccci_tag_mem` & SMEM contents:** Exact runtime tag entries (`tag_num = 27`), CCIF/CCCI NC ring offsets inside `mblock-30`, and CCB offsets inside `mblock-31` (RAM not dumped here).
- **CCIF MMIO & MD boot state at Linux entry:** Exact `ap_ccif0`/`md_ccif0` register offsets (`0x10209000`/`0x1020a000`) and whether `MOLY.NR15.R3.MP.V207` waits indefinitely at HS1 after `ccci_let_md_go()` or triggers MD WDT/exception when Linux has no CCCI driver bound.
- **SoC DPMAIF v3 deltas vs `t7xx`:** Role of the two extra `reg` windows (`0x1022c000`, `0x1022e000`), `net_spd_ver = 7`, and `dl_bat_entry_size = 0x2000` vs `t7xx` PCIe DPMAIF.
- **Firmware userspace dependencies:** Whether `MOLY.NR15.R3.MP.V207` reaches network registration without stock `ccci_fsd` (AP-side NVRAM/MD-filesystem RPC over CCCI) or proprietary RIL initialization commands.

#### 4.3 First Testable Code Step & Pass Criteria

- **Step 1 (`mtk-ccci-tag-probe`, read-only platform diagnostic driver/module):**
  - Bind `mediatek,mddriver`, validate `/soc/mddriver/ccci,modem_info_v2` against `/reserved-memory/mblock-25-ccci_tag_mem`, `memremap(..., MEMREMAP_WB)` read-only, parse and print the `27` LK tag names/sizes (specifically `md_platform`, `md_build_ver`, `md_bank0_base`, `md_mem_layout`, `nc_smem_layout`, `c_smem_layout`, and `err_trace` if non-empty — skipping any sensitive fields), and `ioremap` `ccifdriver@10209000` read-only to report non-mutating IRQ/busy status (zero register writes, zero IRQ enables, zero MD1 power changes).
- **Pass criteria:**
  1. `mtk-ccci-tag-probe` binds `mediatek,mddriver` with `rc = 0`, zero kernel warnings/Oops, and zero EMI-MPU security violations.
  2. Tag parser verifies `version == 3`, `tag_num == 27`, `md_platform == "MT6855_S00"`, `md_build_ver == "MOLY.NR15.R3.MP.V207"`, `md_bank0_base == 0xd0000000`, and NC/C SMEM tag spans matching `mblock-30` (`0x8e000000`) and `mblock-31` (`0x8a000000`).
  3. Read-only CCIF status + `err_trace` dump proves whether MD1 is alive/waiting in HS1 or faulted before Linux booted, giving the exact SMEM ring offsets needed for Step 2 (HS1/HS2 CCIF handshake).

#### 4.4 Step 1 Live Measurement (`2026-12-17`, `7.3.8-gbaaaa3604772`, `mtk-ccci-probe`)

- **Driver & tests:** [`drivers/soc/mediatek/mtk-ccci-probe.c`](../../drivers/soc/mediatek/mtk-ccci-probe.c) (`CONFIG_MTK_CCCI_PROBE`, `tristate`, `default n`, `depends on ARCH_MEDIATEK`; `checkpatch.pl` `0` errors / `0` warnings) + [`tests/test_mtk_ccci_probe.py`](tests/test_mtk_ccci_probe.py) (`5/5` host unit tests passed using synthetic fixtures; `olddefconfig` + `mtk-ccci-probe.o` Kbuild check and `mtk-ccci-probe.ko` `LLVM=1 W=1` build passed with `0` warnings).
- **Live module smoke test (`insmod` -> `dmesg` -> `rmmod`, zero writes, zero IRQs, zero MD1 power changes):**
  - **Bind:** `soc:mddriver` bound cleanly to `mtk-ccci-probe` (`rc=0` in `1497 usecs`, no-op unbound `pm_domain` used to bypass unbound stock `/power-controller@1C001000` `-ETIMEDOUT` without touching MD1 power domain), zero warnings/Oops, clean `rmmod`.
  - **Header & identity:** `version=3`, `tag_num=27`, `parsed=27`, `md_enable_bitmap=0x1`, `tag_mem=0xbf6f0000+0x17c0` (inside `mblock-25`), `md_platform=MT6855_S00`, `md_build_ver=MOLY.NR15.R3.MP.V207`, `md_bank0_base=0xd0000000`.
  - **Memory layout (`md_mem_layout`, `480 B` = `20` blocks, first `16` logged):** `ap=0xd0000000` (`0x394a0`), `0xd00394a0` (`0x1f76b60`), `0xd1fb0000` (`0x1050000` pad), `0xd3000000` (`0xf0000`), `0xd30f0000` (`0xf10000` pad), `0xd4000000` (`0x5200000`), `0xd9200000..0xdb3a0000` (`+0x104e0000` pad).
  - **NC SMEM (`nc_smem_layout`, `num=17`, `680 B`, matches `mblock-30` `0x8e000000+0x120000`):**
    - `0x8e000000+0x10000` (`id=0x1f`), `0x8e010000+0x800` (`id=0x0c`), `0x8e010800+0x3800` (`id=0x0d`), `0x8e014000+0xa800` (`id=0x12`), `0x8e01e800+0x1000` (`id=0x0e`), `0x8e01f800+0x400` (`id=0x0f`), `0x8e01fc00+0x200` (`id=0x21`, `md_low_power_addr`), `0x8e01fe00+0x200` (`id=0x00`), `0x8e020000+0x8000` (`id=0x10`), `0x8e028000+0x1000` (`id=0x04`), `0x8e029000+0x2000` (`id=0x07`), `0x8e02b000+0x1000` (`id=0x08`), `0x8e02c000+0xd000` (`id=0x09`), `0x8e039000+0xb4400` (`id=0x13`), `0x8e0ed400+0x1e400` (`id=0x14`), `0x8e10b800+0x4800` (`id=0x28`), `0x8e110000+0x10000` (`id=0x29`).
  - **C SMEM (`c_smem_layout`, `num=5`, `200 B`, matches `mblock-31` `0x8a000000+0x2960000`, `md1_smem_cache_offset=0x8000000`, `ccb_info=0x8a900000+0x2000000`):**
    - `0x8a000000+0x180000` (`id=0x16`), `0x8a180000+0x700000` (`id=0x20`), `0x8a880000+0x80000` (`id=0x01`), `0x8a900000+0x2000000` (`id=0x01`, CCB), `0x8c900000+0x60000` (`id=0x18`).
  - **LK `err_trace` & AP_CCIF0 (`0x10209000`) state:**
    - `err_trace` present (`1556 B`), holding LK `ccci_resv_named_memory` trace lines (`mblock_alloc:sz=0x10000...`), not a modem runtime exception.
    - `ccif@0x10209000 (ro)`: `CON=0x00000000`, `BUSY=0x00000000`, `START=0x00000000`, `RCHNUM=0x00000000`, `IRQ0_MASK=0x00000000`, `IRQ1_MASK=0x00000000`; `sram[0..7]` holds uninitialized pattern (`ff7d0083 52247fdd dfdf1000 01f2bfbf ffff8028 0008ef8f e7bf3100 80b46d7f`). No MD->AP CCIF doorbell (`RCHNUM=0`) or HS1 `ccci_header` is queued in AP_CCIF0 SRAM yet — ready for Step 2 CCIF IRQ/mask + HS1/HS2 handshake probe against `nc_smem` (`0x8e000000`).

#### 4.5 Step 2 Static CCIF Layout & Live Read-Only State (`2026-12-17`, `7.3.8-gbaaaa3604772`, `mtk-ccci-probe`)

- **Static Gen97 CCIF register map (`AP_CCIF0` `0x10209000` `reg[0]`, `MD_CCIF0` `0x1020a000` `reg[1]`):** verified by read-only disassembly of `ccci_ccif.ko` (`ccci_ccif_hif_init` `0x81bc`, `md_cd_dump_ccif_reg` `0x698c`, `md_ccif_send` `0x29f0`, `md_ccif_isr` `0x9950`, `md_cd_ccif_isr` `0xbd6c`, `ccif_mask_setting` `0x2490`, `ccci_reset_ccif_hw` `0x262c`):
  - `+0x000`: `AP_CON` / `MD_CON`
  - `+0x004`: `AP_BUSY` / `MD_BUSY` (1 bit per channel `BIT(ch)`, tested and written in `md_ccif_send`)
  - `+0x008`: `AP_START` / `MD_START` (pending TX bitmask)
  - `+0x00c`: `AP_TCHNUM` / `MD_TCHNUM` (channel index `0..23` written to trigger peer IRQ)
  - `+0x010`: `AP_RCHNUM` / `MD_RCHNUM` (RX channel bitmask `BIT(0..23)`)
  - `+0x014`: `AP_ACK` / `MD_ACK` (`md_ccif_isr` writes `rchnum & 0xffff`; `md_cd_ccif_isr` writes `rchnum & 0x7fff8000`)
  - `+0x018`, `+0x01c`: not accessed anywhere in `ccci_ccif.ko` (`RSV18`/`RSV1C`; Step 1 `IRQ0_MASK`/`IRQ1_MASK` labels were unverified)
  - `+0x024`: `CCIF_IRQ_MASK` (`ccif_mask_setting` clears/sets `BIT(23)` `0x00800000` for CCB wake)
  - `+0x100..+0x2fc`: `512 B` (`mediatek,sram_size = 0x200`) shared `CHDATA` SRAM (`ccci_ccif_hif_init` `0x8478` stores `ap_ccif_base + 0x100` at `[x19, #0x1320]`)
  - IRQs (`ccci_ccif_hif_init`): `interrupts[0]` = GIC SPI `228` (`0xe4`, `md_ccif_isr`), `interrupts[1]` = GIC SPI `229` (`0xe5`, `md_cd_ccif_isr`).
- **HS1 / HS2 / exception / reset protocol (`ccci_ccif.ko` & `ccci_md_all.ko`) & `md1rom` entry (`md1img_a+0x200`):**
  - **MD->AP HS1:** triggered on `AP_RCHNUM` bit `15` (`0x8000`, `md_ccif_launch_work` `0x9b6c` -> `md_ccif_sram_rx_work` `0x8bd0`), reading `240 B` (`0xf0 B`) from `SRAM +0x000..+0x0ef`. First `16 B` is `struct ccci_header { data[0], data[1], channel_len, reserved }`; `ccci_fsm_recv_control_packet` (`0x25c3c`) matches HS1 via `data[1] == 0` (`0x25d74`) and `reserved == 0x5555ffff` (`0x25e0c..0x25e18`), appending `FSM_EVENT` `1`.
  - **AP->MD HS2:** `md_cd_send_runtime_data_v2` (`0xa8f0`) calls `ccif_hif_fill_rt_header` (`0xb4b4`), writing the `16 B` header (`data[0]=0`, `data[1]=pkt_sz` `0xac`/`0xec`, `ch`, `reserved=0x5555ffff`) at `SRAM +0x0f0..+0x0fc` (`0x102091f0..0x102091fc`) and returning `SRAM +0x100` (`0x10209200`) for runtime data (`"CCCI"` `0x43434349` head/tail magic + SMEM user `0xe`/`0x0`), then calling `md_ccif_send(1, 15)` (`AP_BUSY=BIT(15)`, `AP_TCHNUM=15`).
  - **Reset / runtime SMEM tag:** `ccci_reset_ccif_hw` (`0x2830..0x28cc`) clears `0x200 B` SRAM in AP/MD CCIF, writes `"nbrt"` (`0x7274626e`), SMEM user `0xd` (`0x8e010800+0x3800`) `md_phy`, and `size` at `SRAM +0x1f4..+0x1fc`, and resets `infracfg_ao` (`0x150`/`0x154` `0x100`, `0xf50`/`0xf54` `BIT(26)`).
  - **Exception / boot status / release:** `md_ccif_handle_exception` (`0x9d1c`) checks `AP_RCHNUM` `BIT(16)` (`0x10000`) / `BIT(21)` (`0x200000`); `md_cd_exception` (`0xbefc`) uses SMEM user `0xc` (`0x8e010000+0x800`). `md_cd_get_md_bootup_status` (`0x38ef4`) issues SMC `0xc2000505 w1=6 w2=4` and reads `infracfg@1020e000 + 0x300`/`0x304`, expecting `0x54430007` (`get_expected_boot_status_val` `0x392f0`). Stock Android runs `md_cd_power_on()` and `md_cd_let_md_go()` (`SMC 0xc2000505 w1=6`, `"[POWER ON]set MD boot slave"`), whereas LK only runs `SMC 0xc200040b w1=6 w2=1` and clears `topckgen` `bits [9:8]`.
  - **`md1rom` entry (`md1img_a+0x200`):** `GFH FILE_INFO` at `md1rom+0x400` (`load_addr=0x400`, `content_offset=0x44c`, `sig_len=0x66c`), `GFH 0x0212` at `md1rom+0x830` (`0x860`, `len=0x1a8`), 8-byte boot vector `128060c0 d8c001e7` at `md1rom+0x84c` (mirrored at `md1rom+0x000`), and `0x1a8 B` unencrypted boot stub at `md1rom+0x860..0xa08`.
- **Live read-only measurements (`insmod` -> `dmesg` -> `rmmod`, `rc=0` in `2039471 usecs`, NO register writes, NO IRQs, NO SMCs):**
  - **CCIF 3-sample time series (`t=0s, 1s, 2s`, 1 s apart):** both `ap_ccif0@0x10209000` and `md_ccif0@0x1020a000` identical across all 3 samples: `CON=0x00000000 BUSY=0x00000000 START=0x00000000 TCHNUM=0x00000000 RCHNUM=0x00000000 ACK=0x00000000 MASK=0x00ff0000 RSV18=0x00000000 RSV1C=0x00000000` (`md_ccif0` logs `CON..MASK`).
  - **CCIF SRAM (512 B, `ap_ccif0` & `md_ccif0`):** `zero=0 ones=0 other=128 changed_2s=0 has_hs1=0 has_hs2_hdr=0 has_rt_magic=0 has_nbrt=0`; `ap_ccif0 sram[0..7]` `ff7d0083 52247fdd dfdf1000 01f2bfbf ffff8028 0008ef8f e7bf3100 80b46d7f`, `sram[0x3c..0x43]` (`+0x0f0`) `d5bd0805 0006beff ffef0004 5900e77f ffff0008 0010bfff fdff800c 0000abfe`, `sram[0x7c..0x7f]` (`+0x1f0`) `ea3b1925 2103e7ff eff31010 012255f7`; `md_ccif0 sram[0..7]` matches.
  - **`err_trace` & SMEM:** `err_trace` (`1556 B`) holds only LK `ccci_resv_named_memory` / `nc_smem_legacy_compatible` / `c_smem_legacy_compatible` / `ccci_retrieve_mem` trace lines. `md_bank0_base=0xd0000000` (`mblock-26: 0xd0000000+0x1fb0000`, EMI-MPU region 32) is not AP-mapped by `ccci_md_all.ko` and is skipped to avoid an EMI-MPU fault. `nc_smem[0..16]` (64-word RO scan) is all `0x00000000` except `nc_smem[2]` (`id=0x0d`, `+0x0a0=0x00200000`, `+0x0ac=0x00000002`) and `nc_smem[12]` (`id=0x09`, `+0x0e4=0x08000000`, `+0x0f4=0x02000000`). `c_smem[0..4]` (64-word RO scan) contains uninitialized DRAM (`0xffffffff`/`0xfdffbfff`/`0xfdff7fff`); `ccb_info` reads `[0x8a900000 0x00000000 0x02000000 0x00000000]`.
  - **Power/clock/boot status (`debugfs`/`sysfs`):** `/sys/kernel/debug/pm_genpd/pm_genpd_summary` omits `MD1`; `/sys/kernel/debug/regmap/` does not expose `1c001000.power-controller` (`scpsys`/`spm` MD1 MTCMOS bit is **unknown**); `dummy-infracfg@0x000000001020e000` `300=0x00000000` (`304/308/30c/f00/f34=0x00000000` vs expected `0x54430007`); `dummy-syscon@0x0000000010000000` `000=0x00000000`, `f0c=0x00000000`; `mt6363_vsram_digrf` `enabled` `850000` uV, `mt6363_vsram_modem` `enabled` `825000` uV, `mt6363_vsram_mdfe` `disabled` `800000` uV.
- **Verdict (measured vs. inferred) & Step 3 gating:**
  - **Measured:** CCIF registers/SRAM uninitialized and static over 2 s (`RCHNUM=0`, `MASK=0x00ff0000`, `has_hs1=0`, `has_nbrt=0`), `infracfg+0x300=0`, `topckgen+0xf0c=0`, no modem runtime exception in `err_trace`, `1c001000` MTCMOS status **unknown**.
  - **Inferred:** MD1 is **not waiting in HS1** (never reached `0x54430007` or CCIF init; stock requires `md_cd_power_on()` + `md_cd_let_md_go()` `SMC 0xc2000505 w1=6`). `request_irq()` was therefore **not** added in Step 2.
  - **Step 3 needs:** read-only exposure/check of `1c001000` `MD1` MTCMOS status, kernel `md_cd_power_on()` (`mt6363_vsram_mdfe`, `md1_srcclkena`, MTCMOS) + boot-slave release (`SMC 0xc2000505 w1=6`) until `0x1020e300 == 0x54430007`, `ccci_reset_ccif_hw` `"nbrt"` SMEM `0xd` handoff at `SRAM +0x1f4..+0x1fc`, and claiming CCIF SPI `228`/`229` before unmasking IRQs.

#### 4.6 Step 3 Interrupted Live Run & Recovery Guard (`2026-12-17`, `#94`)

> **Recovery scope:** Preserves the interrupted `#94` driver from stash `ed447c273d3d0c1af7fedd7e964ca8f560f24715` behind a default-off runtime guard (`allow_md1_release=0`). **Another live attempt is not authorized by this recovery package; `#94` stays OPEN.**

- **Measured (previous-boot kernel log & timeline before reboot):**
  - On `2026-12-17` prior to `16:55:49`, `mtk-md1-boot.ko` ([`drivers/soc/mediatek/mtk-md1-boot.c`](../../drivers/soc/mediatek/mtk-md1-boot.c)) was inserted once on Cubot KingKong 11 (`KINGKONG_11`).
  - It reported MD1 MTCMOS already on, performed a CCIF reset and `"nbrt"` (`0x7274626e`) SRAM handoff (`SMEM 0x0d`), and issued the BL31 boot-slave release SMC (`0xc2000505`).
  - Post-release, it reported boot status `0x5443000c` / `0x53320000` (instead of `0x54430007`), and no CCIF HS1 pattern appeared within the timeout (`2000 ms`).
  - The module was removed (`rmmod`). Several later root `/dev/mem` reads followed.
  - The boot was interrupted by an unexpected reboot at `2026-12-17 16:55:49`.
- **Inferred vs. Unknown:**
  - **Unknown:** The cause of the `2026-12-17 16:55:49` unexpected reboot is **NOT proven** (it is unknown whether the reboot resulted from MD1 state, the earlier module sequence, the subsequent `/dev/mem` reads, or an unrelated cause), and why MD1 did not emit CCIF HS1 after reporting `0x5443000c` / `0x53320000` is unverified.
  - **Inferred:** `0x5443000c` matches `MD_BOOT_STATUS_EXP_GEN97` in `mtk-md1-boot.c` (as opposed to Gen93 `0x54430007`), suggesting MD1 may have transitioned past its `0x00000000` pre-release state without completing AP-MD CCIF HS1 within the `2000 ms` probe window.
- **Preserved driver & runtime safety guard:**
  - [`drivers/soc/mediatek/mtk-md1-boot.c`](../../drivers/soc/mediatek/mtk-md1-boot.c) (`CONFIG_MTK_MD1_BOOT`, `tristate`, `default n`) and [`tests/test_mtk_md1_boot.py`](tests/test_mtk_md1_boot.py) are committed with a hard runtime guard: `mtk_md1_boot_probe()` checks `allow_md1_release` (default `0`) and immediately returns `-EPERM` before any register write, SMC, clock, regulator, or power operation unless `allow_md1_release=1` is explicitly passed.
  - **No live module build, install, `insmod`, `/dev/mem`, or MD1 power attempt is authorized by this recovery package.**

#### 4.7 Issue `#94` Source Decode of `0x5443000c` / `0x53320000` & Release Sequence Fix (`2026-12-17`)

> **Scope:** Static GPL-2.0 source analysis, driver update, host unit test + `checkpatch.pl`, and module-only compile (`allow_md1_release=0` default, `CONFIG_MTK_MD1_BOOT` `default n`, zero live module loads, zero `/dev/mem`). `#94` stays **OPEN** for the subsequent single controlled load test.

- **Primary GPL-2.0 reference:** `MiCode/Xiaomi_Kernel_OpenSource`, branch `beryl-u-oss` (MT6855, Linux `5.10.209`, commit `68abb8434dd5635733d04d015fa36fc6a6286fc0`).
- **Decoded boot status words (`0x5443000c` / `0x53320000`):**
  - `md_cd_get_md_bootup_status()` (`drivers/misc/mediatek/eccci/platform/md_sys1_platform.c:221-255`) queries BL31 via `SMC(MTK_SIP_KERNEL_CCCI_CONTROL=0xc2000505, MD_POWER_CONFIG=6, MD_BOOT_STATUS=4)` and stores `boot_status_0 = res.a1` and `boot_status_1 = res.a2` (replacing pre-Gen95 MMIO `0x1020e300` / `0x1020e304` at `:241, :246` and `modem_reg_base.h:18`).
  - **`boot0 = 0x5443000c`** is **not** a mismatch against `0x54430007`: `get_expected_boot_status_val()` (`md_sys1_platform.c:257-287`) defines `MD_BOOT_STATUS_EXPECTED_VAL_GEN97 = 0x5443000CU` (`:261`) for `md_gen == 6297` (`0x1899` in MT6855 DT) and `md_gen == 6298 && !md_sub_ver` (`:272-274`), reserving `0x54430007U` for `md_gen <= 6295 && !md_sub_ver` (`:270`). `md_cd_dump_debug_register()` (`:304-318`) and `mdee_dumper_v5.c:753-800` (`md_HS1_Fail_dump`, used for `md_gen >= 6297` per `ccci_fsm_ee.c:365-366`) accept `boot0 == boot_status_val` (`0x5443000c`), `0x53310000..0x533100ff`, or `0` (with non-zero `ccif_sram[0]`) as valid post-BROM / HS1-stage status (`MD_BOOT_UP_FAIL(HS1)`), classifying only `boot0 == 0 && sram0 == 0` as `HS0 - MD poweron failed` (`:773-777`) and all other values as `HS0 - MD bootrom failed` (`:786-795`).
  - **`boot1 = 0x53320000`** (`"S2\0\0"`) is `res.a2`, the second raw ATF MD boot-status diagnostic register word (`md_sys1_platform.c:236, 1522`). `eccci` logs `reg_value[1]` unconditionally for diagnostics (`mdee_dumper_v5.c:765-770, 790`) and performs no expected-value check against it; internal BL31/MD meanings of `"S2\0\0"` are outside GPL-2.0 kernel source.
- **Condition transitioning MD1 firmware to CCIF HS1 (`AP_RCHNUM BIT(15)`, `data[1]==0`, `reserved==0x5555ffff`):**
  1. `ccci_fsm.c:374-375` -> `ccci_hif.c:436-438` -> `ccci_hif_ccif.c:2105-2131` (`ccif_start()`): claim AP CCIF0 IRQs (`ccci_hif_ccif.c:1996, 2303`), unmask `infracfg_ao` CCIF clock gates (`:2016-2040`), and run `ccci_reset_ccif_hw()` (`:1827-1890`: `infracfg 0xf50/0xf54 BIT(26)`, zero AP/MD 512 B SRAM, write `"nbrt"` `0x7274626e` + `SMEM_USER_RAW_MDSS_DBG` `0x0d` descriptor at tail).
  2. `modem_sys1.c:378` -> `md_start_platform()` (`md_sys1_platform.c:768-814`): wait for `MD_CHECK_DONE`, read `MD_CHECK_FLAG` + `MD_BOOT_STATUS`, and call **`md_cd_power_off(md, 0)`** (`:811`, `:666-750`). Because LK leaves MD1 MTCMOS ON after `MD_LK_BOOT_UP` (`:1758`), MD1 must first be powered **OFF** (MT6855 bus protections `INFRASYS1_MD` `0x0c54 BIT(9)` -> `EMISYS0_MD` `0x0c64 BIT(16)|BIT(17)` per `mtk-scpsys-mt6855.c:29-42` + `mtk-scpsys.c:786-829`, clear `PWR_ON`, set SRAM ISO, clear `PWR_RST_B`, `flight_mode(1)`, `topckgen` off).
  3. `modem_sys1.c:411` -> `md_cd_power_on()` (`md_sys1_platform.c:1415-1504`): `topckgen` on, `srclken_o1` on, `flight_mode(0)`, cold-power MD1 MTCMOS ON (`0xf2c`, `0xe00`, `0xf34`, clearing `0x0c68 BIT(16)|BIT(17)` then `0x0c58 BIT(9)` per `mtk-scpsys.c:736-784`).
  4. `modem_sys1.c:428` -> `md_cd_let_md_go()` (`md_sys1_platform.c:1506-1537`): issue `SMC(0xc2000505, 6, 0)` (`MD_KERNEL_BOOT_UP`) and wait (`ccci_fsm.c:1003-1007`) for MD1 CCIF `D2H_SRAM` (`ccif_hif_reg.h:73`, `BIT(15)`) with `data[1] == 0` and `reserved == 0x5555ffff`.
- **Corrected [`drivers/soc/mediatek/mtk-md1-boot.c`](../../drivers/soc/mediatek/mtk-md1-boot.c) & host verification:**
  - Added pure status helpers `mtk_md1_expected_boot_status()` and `mtk_md1_classify_boot_status()`, split `unmask_ccif_clocks()`, added `md_start_platform_and_power_off()` (performing `md_cd_power_off` when LK leaves MTCMOS ON), updated `ensure_md1_power_and_clocks()` to cold-power MD1 MTCMOS ON clearing both `EMISYS0_MD` (`0x0c68 BIT(16)|BIT(17)`) and `INFRASYS1_MD` (`0x0c58 BIT(9)`), raised HS1 wait to `5000 ms`, and logged both `APCCIF_IRQ0_MASK` (`0x020`) and `APCCIF_IRQ1_MASK` (`0x024`). Kept `allow_md1_release` default `0` and `CONFIG_MTK_MD1_BOOT` `default n`.
  - **Checks (non-live):** `python3 -B -m unittest -v Documentation/kingkong-11/tests/test_mtk_md1_boot.py` -> `6/6 OK` (compiling and testing C helpers on host); `scripts/checkpatch.pl --no-tree -f drivers/soc/mediatek/mtk-md1-boot.c` -> `0 errors, 0 warnings`; `make O=out ARCH=arm64 LLVM=1 W=1 drivers/soc/mediatek/mtk-md1-boot.ko` -> `0` warnings; `omnipha_mt6855_defconfig` + `olddefconfig` leaves `CONFIG_MTK_MD1_BOOT` unset.

#### 4.8 Issue `#94` Status Re-Evaluation Against `#96` Live Evidence (`2026-12-18`, host-only)

> **Scope:** Host-only re-check starting at `a83dfc324759cfba409f37eb0a2db4c4bd71dbe7` against the post-`9ba1f96a7` `#96` live cycles (`status-details.md:1543-1749`, `MODEM-GPS-NFC.md:579-641`) and GPL-2.0 references (`MiCode/Xiaomi_Kernel_OpenSource`, branch `beryl-u-oss`, `68abb8434dd5635733d04d015fa36fc6a6286fc0`). Zero live module loads, zero `allow_md1_release=1`, zero `/dev/mem`, zero reboots. **`#94` remains OPEN.**

1. **MD1 power, clock, release sequence & post-BROM status — CONFIRMED CORRECT (no code defect found):**
   - **Sequence (`drivers/soc/mediatek/mtk-md1-boot.c`):** `unmask_ccif_clocks()` (`:2716-2730`), `request_irq()` for CCIF0 SPI `228`/`229` (`:2588-2624, 5337-5347`) and `MD_WDT` SPI `111` (`:2626-2639, 5349-5361`), `reset_ccif_and_write_nbrt()` (`:2877-2904`: `infracfg 0x1020e000 + 0xf50/0xf54 BIT(26)`, 512 B SRAM clear, `"nbrt"` `0x7274626e` + `SMEM 0x0d` at `+0x1f4..+0x1fc`), `md_start_platform_and_power_off()` (`:2787-2819`), `md1_power_off_hw()` (`:2732-2785`: `0x0c54 BIT(9)` -> `0x0c64 BIT(16)|BIT(17)`, `PWR_ON` clear, `0x0f2c |= 0x3`, `PWR_RST_B` clear, `flight_mode(1)`, `topckgen` off, pending CCIF/WDT clear), `ensure_md1_power_and_clocks()` (`:2821-2875`: `topckgen` on, `srclken_o1` via `power_flow_cfg & BIT(1)`, `flight_mode(0)`, `0x0f2c &= ~0x3`, `PWR_RST_B` + `PWR_ON`, `0x0c68 BIT(16)|BIT(17)` -> `0x0c58 BIT(9)`), and `release_md1_and_verify_hs1()` (`:4235-4374`: `SMC 0xc2000505, 6, 0` `LET_MD_GO` and `6, 4` `GET_BOOT_STATUS`) match GPL `eccci/platform/md_sys1_platform.c:221-287, 666-926, 1415-1537`, `modem_sys1.c:362-441`, `ccci_hif_ccif.c:1827-1890, 1962-1983, 2016-2039, 2105-2131`, `ccci_fsm.c:557-564`, `mtk-scpsys-mt6855.c:30-43`, and `mtk-scpsys.c:736-842`. (In `mtk-md1-boot.c:5363-5365`, `reset_ccif_and_write_nbrt()` runs prior to `md_start_platform_and_power_off()`, which preserves `"nbrt"` in CCIF SRAM because `md1_power_off_hw()` only ACKs `CCIF_RCHNUM` and keeps CCIF gates unmasked.)
   - **Live `#96` confirmation (`status-details.md:1543-1749`, `MODEM-GPS-NFC.md:579-641`):** Across all post-`9ba1f96a7` live cycles (`086468b0c` and the subsequent cycles `7652b1504`, `87c6039f7`, `2026-12-18 00:33:37`, `00:02:46 UTC`, `00:26:46 UTC`, `00:44:57 UTC`), cold MTCMOS OFF (`con=0x00000008 sta=0xda01103e`) -> ON (`con=0x4000000d sta=0xda01103f`) -> `LET_MD_GO (a0=0x0 slave=0x1)` cleanly booted MD1 into **HS1** (`BIT(15)`, `data0=0xffffffff`, `0x5555ffff`), **HS2** (`"HS20"` accepted in `0x0d`), all **26 `Q1` `CCCI_RPC`** replies (`rpc_unhandled=0`), and the ordered **4-op `Q4` `CCCI_FS`** sequence (`0x1001 -16 X:` -> `0x100e -16 Z:` -> `0x1010 -16 Z:` -> `0x1001 -16 Z:`) before MD1 raised `CCIF_EX` (`rchnum=0x00018012`) and `MDSS EX_OVERVIEW v5` `ex_type=0x50` (`nvram_drval_fat.c:1104`, `code=0xfffffff0`), followed on every teardown by clean MTCMOS OFF (`con=0x00000008 sta=0xda01103e`), `SMC flight_mode(1)` (`a0=0x0`), and `rmmod` exit `0`.
   - **Measured post-BROM status value:** Every live cycle measured **`boot0 = 0x5443000c`** and **`boot1 = 0x53320000`** (`status-details.md:1570, 1615, 1637, 1667, 1693, 1719, 1746`). `0x5443000c` **still matches** the expected Gen97 post-BROM value (`mtk_md1_expected_boot_status(0x1899, 0) == 0x5443000cU` in `mtk-md1-boot.c:101, 429-439`; `get_expected_boot_status_val()` `0x5443000CU` in `md_sys1_platform.c:261, 272-274`; `MD1_STATUS_EXPECTED_POST_BROM` matching `mdee_dumper_v5.c:753-777`). `boot1 = 0x53320000` is the raw BL31 `res.a2` word logged without an expected-value check (`md_sys1_platform.c:232, 1522`, `mdee_dumper_v5.c:765-770, 790`).
2. **Attribution of the `16:55:49` and `21:35:01` reboots/panics — NOT ESTABLISHED:**
   - **Measured (`status-details.md:24-27, 1583-1586`, `MODEM-GPS-NFC.md:546-556`):** `mtk-wdt` (`nonrst2=0x40002000`, `BIT(27)` clear) and `Boot -3`/`Boot -2` `pstore` creation (`dmesg-ramoops-0` `109,196 B` at `16:56:04`, `109,160 B` at `21:36:29`) prove both resets were AP kernel panics/oopses (`panic=10 oops=panic`). However, **both `ramoops` dumps were overwritten by the `21:37` `#81 camsv` crashes** before collection, so neither stack trace exists.
   - **Why evidence does not establish MD1 attribution:** On `Boot -4` (`16:55:49`), the pre-`9ba1f96a7` `#94` module left MD1 MTCMOS ON after `rmmod`, and `19 s` before journal end (`16:54:54`) a root `/dev/mem` script accessed `0x20150000` (`MDTOP_CLKSW_BASE`); which factor triggered the panic is **unknown**. On `Boot -3` (`21:35:01`), `mtk-md1-boot` completed full MTCMOS OFF + `flight_mode(1)` + `rmmod` at `21:24:50` with `10 min 11 s` idle before `deck`/Nautilus/`IMGSRV` activity at `21:34:58..59` (`[Inferred]` direct MD1 causation unlikely, exact panic **unknown**). Across all 7 subsequent `#96` live cycles without `/dev/mem` (`6` consecutive cycles on `boot_id 09d16dfd-b654-479d-89b9-769a9bc49c02`), zero panics, Oops, SErrors, or reboots occurred.
   - **Exact measurement that would settle attribution:** Because the historical `16:55:49` and `21:35:01` `dmesg-ramoops-0` buffers were overwritten, historical attribution cannot be recovered retroactively; going forward, attribution is settled by (a) **capturing/archiving `/sys/fs/pstore/dmesg-ramoops-0` (or live serial/USB-ACM panic log) immediately on the first boot after any unexpected reset** before another crash overwrites `ramoops`, and (b) **running a clean repeated-probe + post-teardown soak check** of `mtk-md1-boot` with **zero** `/dev/mem` access and verifying `boot_id`, `dmesg`, and empty `pstore` across a `>= 15 min` post-`rmmod` window.
3. **Dependency on the pending `#96` owner decision (`MODEM-GPS-NFC.md` §14, `MODEM-LIVE-PROBE-PREFLIGHT.md:17-25`):**
   - **Technical sequence (`#94`):** **No dependency.** Unmasking CCIF clocks, CCIF reset + `"nbrt"` handoff, `md_start_platform_and_power_off()`, cold MTCMOS ON + `srclken_o1` + `flight_mode(0)`, `SMC LET_MD_GO`, `0x5443000c` status check, CCIF `HS1` arrival, and `md1_power_off_hw()` teardown all execute **before** HS2 and **before** any `Q4` `CCCI_FS` (`Z:`/`X:`) request (`status-details.md:1562-1575` reached HS1 with HS2 refused and `fs_scratch_roots=0`).
   - **Operational / acceptance gating:** While `fs_scratch_roots=0` keeps `#96` Option (a) inert, `mtk-md1-boot.c` executes `#94` and `#96` together in `release_md1_and_verify_hs1()` (`:4235-4374`) and live `allow_md1_release=1` execution is gated by the `#96`/live-probe owner decision (`MODEM-LIVE-PROBE-PREFLIGHT.md:17-25`, e.g., Option (c) would halt further live MD1 runs). `#94` stays **OPEN** because the `16:55:49`/`21:35:01` `pstore` traces were lost and `mtk_md1_boot_probe()` returned non-zero in the integrated `#96` HS2/HS3 phase rather than completing a clean standalone/post-HS3 acceptance probe + soak.

---

## 2026-12-17 · MT6631 WMT/STP GNSS Transport & NMEA/`mnld` Research (`#91`)

> **Scope:** Source and static research only (zero GNSS power-on, zero module/firmware/DT/GPIO changes on the running unit, zero proprietary files committed). Sources inspected: local `omnipha/linux-mediatek-mt6855` tree (`d212d06fc`), staged `~/github_repos/beryl-mainline-linux/drivers/{btif_drv,wmt_drv}`, local read-only stock images (`vendor_dlkm_a.img`: `gps_drv_stp.ko`, `gps_pwr.ko`; `vendor_a.img`: `bin/mnld`, `lib64/mt6855/libmnl.so`, `etc/MNL_Config.xml`, `firmware/`), and upstream `drivers/gnss/` (`v7.3.8`, `torvalds/linux`, `linux-next`). Every claim below is marked **[Measured]**, **[Inferred]**, or **[Unknown]**.

### 1. Existing MT6631 WMT/STP Transport in This Tree (Wi-Fi / Bluetooth)

- **Build & module staging (`omnipha/linux-mediatek-mt6855`):**
  - **[Measured]** `scripts/build-mt6855-wifi.sh:4-17,23,42-51,88-97` stages `btif_drv`, `compat_inc`, `mtk_wifi_shim`, `wmt_drv`, `wmt_chrdev_wifi`, and `wlan_gen4m` read-only from `~/github_repos/beryl-mainline-linux/drivers/` and compiles `btif_drv.ko`, `mtk_wifi_shim.ko`, `wmt_drv.ko`, `wmt_chrdev_wifi.ko`, and `wlan_drv_gen4m_6855.ko` against `out/Module.symvers`.
  - **[Measured]** `scripts/build-mt6855-wifi.sh:100-113` compiles the in-tree GPL Bluetooth bridge `drivers/bluetooth/hci_mtk_stp/hci_mtk_stp.c` (`drivers/bluetooth/hci_mtk_stp/Kbuild:1-2`) against `wmt_drv.symvers` (`KBUILD_EXTRA_SYMBOLS`).
- **In-tree STP consumer pattern (`hci_mtk_stp.c`):**
  - **[Measured]** `drivers/bluetooth/hci_mtk_stp/hci_mtk_stp.c:27-31,42-52` uses `wmt_drv`'s exported kernel ABI (`WMTDRV_TYPE_BT = 0`, `BT_TASK_INDX = 0`, `mtk_wcn_wmt_func_on()`, `mtk_wcn_wmt_func_off()`, `mtk_wcn_wmt_msgcb_reg()`, `mtk_wcn_wmt_msgcb_unreg()`, `mtk_wcn_stp_is_ready()`, `mtk_wcn_stp_send_data()`, `mtk_wcn_stp_receive_data()`, `mtk_wcn_stp_is_rxqueue_empty()`, `mtk_wcn_stp_register_event_cb()`), matching `"mediatek,mt6631-bt"` (`hci_mtk_stp.c:348-352`) with `MODULE_SOFTDEP("pre: wlan_drv_gen4m_6855")` (`hci_mtk_stp.c:364`).
  - **[Measured]** `hci_mtk_stp.c:80-118,140-198,205-259` drives power-on/off in `.open`/`.close` via `mtk_wcn_wmt_func_on/off()`, drains the 16 KiB STP RX queue from an event callback + workqueue, and transmits via `mtk_wcn_stp_send_data()`.
- **In-tree DT nodes, power domains, PMIC rails, and Kconfig:**
  - **[Measured]** Under boot-header v4 (`boot_a`-only flashing, `drivers/soc/mediatek/mt6855-cubot-kingkong-11-overlay.dtso:6-11`), LK supplies the stock `vendor_boot_a` + `dtbo_a` FDT containing `/soc/consys@18002000`, `/soc/btif@1100c000`, `/soc/gps@18c00000`, and `/reserved-memory/mblock-*` CONNSYS EMI (`0x7b000000..0x7b4fffff`) (`BLUETOOTH.md:11-12`, `MODEM-GPS-NFC.md:49-53`).
  - **[Measured]** In-tree DT adds `mt6631-bt` (`compatible = "mediatek,mt6631-bt"`, `mt6855-cubot-kingkong-11-overlay.dtso:358-360` and `arch/arm64/boot/dts/mediatek/mt6855-cubot-kingkong-11.dts:100-102`) and wires `mt6363_vrfio18`/`mt6369_vcn33_1`/`mt6369_vcn33_2` onto `&mt6369_consys` (`mt6855-cubot-kingkong-11-overlay.dtso:862-866`, `mt6855-cubot-kingkong-11.dts:1787-1792`). `arch/arm64/boot/dts/mediatek/mt6855.dtsi` has no CONNSYS/BTIF/GPS nodes, and the overlay has no GNSS node or GPIO 133 pinctrl.
  - **[Measured]** `drivers/pmdomain/mediatek/mt6855-scpsys-ufs.c:10-12,278,387,453,503,553-565` registers `MT6855_POWER_DOMAIN_CONN` (`1`, `mt6855_conn_pd`, always-on no-op) and marks `mediatek,mt6855-infracfg_ao` initialized so `fw_devlink` does not defer `consys@18002000`.
  - **[Measured]** `drivers/mfd/mtk-spmi-pmic.c:47-61,88-96`, `drivers/mfd/mt6369-consys.c:5-25,525-540`, `drivers/regulator/mt6363-regulator.c:880-890`, and `drivers/regulator/mt6369-regulator.c:517-540` implement Stage B/C CONNSYS PMIC/clock handoff (`CONFIG_MFD_MT6369_CONSYS=y` and `CONFIG_MFD_MT6369_CONSYS_STAGE_B=y` at `arch/arm64/configs/omnipha_mt6855_defconfig:178-179`), bringing up MT6685 `CONCK`, MT6363 `VRFIO18` (`1.8 V`), MT6369 `VCN33_1` (`3.3 V`), MT6369 `VCN33_2` (`2.8 V`), and PMRC RC6..9 before `wmt_drv` loads. `PMIC.md:134` measured `MT6685` `XO_RFCK1B = 0x01` (shared CONNSYS GPS & BT clock buffer).
  - **[Measured]** `arch/arm64/configs/omnipha_mt6855_defconfig:204,290-294` enables `CONFIG_FW_LOADER_USER_HELPER=y` and `CONFIG_BT*`; `CONFIG_GNSS*` is unset.
- **Physical transport, firmware loading path, and channel model (staged `beryl-mainline-linux/drivers/wmt_drv/`):**
  - **[Measured]** Physical link: `btif_drv.ko` drives on-SoC `btif@1100c000` + APDMA TX/RX; `wmt_drv` exclusively claims BTIF (`stp_btif.c:75-103`, `BTIF_OWNER_NAME = "CONSYS_STP"`) and runs `MTKSTP_BTIF_MAND_MODE` (`wmt_core.c:903-906,1797-1799`).
  - **[Measured]** Firmware loading path: `wmt_ctrl.c:667-755` (`wmt_rom_patch_files[]` + `wmt_ctrl_rom_patch_info_local()` via `request_firmware()`) resolves only `WMTDRV_TYPE_BT` (`soc2_2_ram_bt_1{b,c}_1_hdr.bin`), `WMTDRV_TYPE_WIFI` (`soc2_2_ram_wifi_1{b,c}_1_hdr.bin`), and `WMTDRV_TYPE_WMT` (`soc2_2_ram_mcu_1{b,c}_1_hdr.bin`) from `/vendor/firmware/` and downloads them into CONNSYS EMI (`mtk_wcn_soc_rom_patch_dwn()` at `wmt_ic_soc.c:3514`); there is no GPS ROM patch entry.
  - **[Measured]** STP channel model: `stp_exp.h:45-61` defines multiplexed task channels (`BT_TASK_INDX=0`, `FM_TASK_INDX=1`, `GPS_TASK_INDX=2`, `WIFI_TASK_INDX=3`, `WMT_TASK_INDX=4`, `STP_TASK_INDX=5`, `GPSL5_TASK_INDX=6`, `ANT_TASK_INDX=7`) with 16 KiB per-channel RX rings (`MTKSTP_BUFFER_SIZE=16384`), and `stp_exp.c:178-312` exports the TX/RX/event API unconditionally (`STP_EXP_HID_API_EXPORT = 0`, `wmt_drv/Kbuild:17`).
  - **[Measured]** **Current GPS gap in staged `wmt_drv`:** `wmt_func.h:49-55` gates `CFG_FUNC_GPS_SUPPORT` and `CFG_FUNC_GPSL5_SUPPORT` on `#if IS_ENABLED(CONFIG_MTK_COMBO_GPS)`. Because `CONFIG_MTK_COMBO_GPS` is unset in `wmt_drv/Kbuild:1-27` and `omnipha_mt6855_defconfig`, `gpWmtFuncOps[WMTDRV_TYPE_GPS]` (`WMTDRV_TYPE_GPS = 2`, `wmt_exp.h:110`) compiles to `NULL` (`wmt_core.c:64-74`), `wmt_func_gps_on/off` (`wmt_func.c:380-603`) is compiled out, and `do_gps_drv_init()` (`gps_drv_init.c:31-42`) is a no-op.
  - **[Measured]** When `CFG_FUNC_GPS_SUPPORT=1` is enabled, `wmt_drv` already contains `wmt_func_gps_on/off` (`wmt_func.c:518-602`), `WMTDRV_TYPE_GPS` WMT `FUNC_CTRL` (`0x06`), `WMT_CTRL_GPS_LNA_SET` (`wmt_ctrl.c:1208-1225` -> `wmt_plat_soc_gps_lna_ctrl()` `wmt_plat_alps.c:1352-1425`, looking up `gps_lna_state_{init,oh,ol}` on `consys@18002000`), `GPS_PALDO` -> `consys_hw_vcn28_ctrl()` (`mt6835.c:1985-2040`, configuring `VCN33_2` 2.8 V), `CONSYS_EMI_GPS_MAPPING_OFFSET` (`mt6835.c:2290`), and `mtk_wcn_stp_*` for `GPS_TASK_INDX = 2`. Note that stock `gps_drv_stp.ko` controls GPIO 133 via `mediatek,gps` (`gps@18c00000`) pinctrl rather than `consys@18002000` `pinctrl-1`.

### 2. NMEA-vs-`mnld` Finding (Read-Only Stock Binary Inspection)

- **[Measured]** **CONNSYS GNSS firmware does NOT emit standard NMEA directly; `/vendor/bin/mnld` + `/vendor/lib64/mt6855/libmnl.so` (`6.8 MiB`) embed the GNSS DSP firmware and perform full AP-side navigation processing:**
  - **[Measured]** Stock `gps_drv_stp.ko` (`depends: wmt_drv`) is purely a pass-through kernel bridge: `GPS_open`/`GPS_close`/`GPS_read`/`GPS_write` wrap `mtk_wcn_wmt_func_on/off(2)` (`WMTDRV_TYPE_GPS`) and `mtk_wcn_stp_send_data`/`receive_data(..., 2)` (`GPS_TASK_INDX`) on `/dev/stpgps` (plus `/dev/stpgps2` on `WMTDRV_TYPE_GPSL5 = 11` / `GPSL5_TASK_INDX = 6`, `/dev/gps_emi`, `/dev/fw_log_gps`, and `mediatek,gps` LNA pinctrl), with zero NMEA or PVT logic. `gps_pwr.ko` (`depends: connadp`) wraps `/dev/gps_pwr` (`conn_pwr_drv_pre_on`/`post_off`).
  - **[Measured]** Stock `/vendor/firmware/` ships no standalone GNSS DSP image (`WIFI_RAM_CODE_soc2_2_1b_1.bin` and `soc2_2_ram_{bt,mcu,wifi}_1b_1_hdr.bin` only; `beryl-mainline-linux/docs/WMT_LAUNCHER_REVERSE.md:209,735` matches).
  - **[Measured]** `/vendor/lib64/mt6855/libmnl.so` embeds the GNSS DSP firmware images (`BINFO(): MT6855_E1 L1 DSP`, `MT6855_E1_L1_CW DSP`, `MT6855_E1_L5_CW DSP`, etc.) and uploads the DSP binary fragment-by-fragment over `/dev/stpgps` at startup (`_BootDSP_UART_V2()`: `COMD4` handshake, `FragNo`/`FragSize`, `MEND` trailer).
  - **[Measured]** After DSP boot, `/dev/stpgps` carries proprietary MediaTek DSP/PMTK frames (`DSPTP`, `DSPOUT`, `PMTK015`, `PMTK710`..`PMTK768`, raw baseband measurements and navigation subframes), while `libmnl.so` runs the AP-CPU navigation engine: Kalman filter (`NK_Set_Ext_Pvt KF_FIX`), least-squares solver (`NK_Set_Ext_Pvt LS_FIX`), multi-constellation ephemeris/almanac decoding (`EXT_PVT_{GPS,GLO,BDS,GAL,QZS}_EPH`), calibration from `/vendor/etc/MNL_Config.xml` (`IFB`, `GGTO`, `DCB`), A-GNSS (`EPO`/`QEPO`/`BEE`), and **formats NMEA 0183 sentences itself** (`GPGGA`, `GNGGA`, `GPRMC`, `GNRMC`, `GPVTG`, `GNGSA`, `$BD*`, `$GA*`, `$GL*` via `mtk_gps_sys_nmea_output` -> `mnld` `nmea_reader_parse`).
  - **[Unknown]** Whether the CONNSYS MCU/GNSS ROM responds to any basic `PMTK` command after `mtk_wcn_wmt_func_on(WMTDRV_TYPE_GPS)` without first uploading the `libmnl.so` DSP image via `_BootDSP_UART_V2()`, and whether any closed-source firmware path can emit NMEA without AP-side `libmnl.so`.

### 3. Upstream `drivers/gnss/` & Recent CONNSYS GNSS Work

- **[Measured]** Checked local `v7.3.8` (`drivers/gnss/`, `include/linux/gnss.h`), upstream `torvalds/linux` (`drivers/gnss/Makefile`), and `linux-next` (`drivers/gnss/Makefile`, `drivers/gnss/Kconfig`, `drivers/soc/mediatek/Makefile`), plus public web search for recent MediaTek CONNSYS GNSS patches:
  - **Upstream status:** `drivers/gnss/` contains only `core.c` (`gnss.ko`), `serial.c`, `mtk.c` (`globaltop,pa6h` serdev UART), `sirf.c`, `ubx.c`, and `usb.c`. There is **zero** upstream MediaTek CONNSYS/WMT/STP GNSS driver in `drivers/gnss/` or `drivers/soc/mediatek/`.
  - **Reusable:** `drivers/gnss/core.c` + `include/linux/gnss.h` (`CONFIG_GNSS`) — `gnss_allocate_device()`, `gnss_register_device()`, `gnss_deregister_device()`, `gnss_insert_raw()`, and `struct gnss_operations` (`.open`, `.close`, `.write_raw`) expose `/dev/gnss0` and `/sys/class/gnss/gnss0` cleanly without reimplementing a chardev/kfifo layer.
  - **Not reusable:** `drivers/gnss/mtk.c` (`CONFIG_GNSS_MTK_SERIAL`) and `drivers/gnss/serial.c` are strictly `serdev_device_driver` wrappers for external UART NMEA/PMTK receivers and cannot attach to on-SoC `btif@1100c000` + `wmt_drv` STP (`GPS_TASK_INDX = 2`), GPIO 133 LNA, or CONNSYS EMI.

### 4. Minimal Mainline Design & First Testable Code Step

- **Reusable transport (`[Measured]` / `[Inferred]`):**
  - **[Measured]** Reuse the live CONNSYS stack (`btif_drv.ko`, `wmt_drv.ko`, `mt6855-scpsys-ufs` `CONN` domain, `mt6369-consys` Stage B PMIC/clock handoff) and follow `hci_mtk_stp.c`'s exact pattern: do not touch `btif@1100c000` directly; sit above `wmt_drv`'s STP multiplexer on `WMTDRV_TYPE_GPS = 2` and `GPS_TASK_INDX = 2` (`WMTDRV_TYPE_GPSL5` / `GPSL5_TASK_INDX` stay disabled on single-band L1 KingKong 11).
- **Kernel driver boundary (`[Inferred]`):**
  1. Enable `CFG_FUNC_GPS_SUPPORT=1` (with `CFG_FUNC_GPSL5_SUPPORT=0`) in the `wmt_drv` build (`scripts/build-mt6855-wifi.sh`) so `gpWmtFuncOps[WMTDRV_TYPE_GPS]` is populated without altering `wlan0` or `hci0`.
  2. Add a minimal in-repo GPL driver (e.g. `drivers/gnss/gnss_mtk_stp.c`, `CONFIG_GNSS=m`/`y`) matching `"mediatek,mt6631-gnss"` or `gps@18c00000` (`mediatek,gps`), owning L1 LNA GPIO 133 (`GPS_L1_ELNA_EN`, active-HIGH on `.open`/`.close` instead of `wmt_plat_soc_gps_lna_ctrl`'s `consys` `pinctrl-1` lookup), calling `mtk_wcn_wmt_func_on/off(WMTDRV_TYPE_GPS)`, registering `mtk_wcn_wmt_msgcb_reg(WMTDRV_TYPE_GPS, ...)`, and bridging `GPS_TASK_INDX = 2` RX/TX to `gnss_insert_raw()` / `.write_raw()` (`/dev/gnss0`, `/sys/class/gnss/gnss0`).
  3. **[Unknown]** Whether `gps@18c00000` `emi-offset = 0x400000` (`1 MiB` at `0x7b400000..0x7b4fffff`) must be mapped/configured by the kernel driver or only by `libmnl.so` (`ioctls` on `/dev/gps_emi`), and whether `mtk_wmt_gps_mcu_ctrl()` (`WMT` opcode `0x32`) is required during L1 operation.
- **Userspace boundary (`[Measured]` / `[Inferred]`):**
  - **[Measured]** Standard Linux userspace (`gpsd`, `geoclue`) consumes NMEA 0183 / UBX / SiRF streams, whereas `GPS_TASK_INDX = 2` requires `_BootDSP_UART_V2` DSP binary upload and AP-side PVT computation currently implemented only in proprietary Bionic `mnld` + `libmnl.so`.
  - **[Inferred]** Exposing `/dev/gnss0` alone will **not** yield NMEA coordinates in `gpsd`/`geoclue` unless either (a) an open-source cleanroom userspace DSP-loader + baseband-to-PVT daemon is written against `/dev/gnss0` (if the DSP protocol is reverse-engineered and firmware redistribution constraints are resolved), or (b) the MT6631 ROM/MCU unexpectedly emits NMEA or `PMTK` responses without `_BootDSP_UART_V2`.
- **First testable code step & pass criteria (`[Inferred]` / `[Unknown]`):**
  - **Step 1 (`mtk_gnss_stp_probe`, reversible diagnostic module + `CFG_FUNC_GPS_SUPPORT=1` in `wmt_drv`):**
    - Enable `CFG_FUNC_GPS_SUPPORT=1` (`CFG_FUNC_GPSL5_SUPPORT=0`) in `wmt_drv` and build a standalone `default n` module (`mtk_gnss_stp_probe.ko`, `LLVM=1 W=1`) that registers `mtk_wcn_wmt_msgcb_reg(WMTDRV_TYPE_GPS, ...)` and `mtk_wcn_stp_register_event_cb(GPS_TASK_INDX, ...)`, calls `mtk_wcn_wmt_func_on(WMTDRV_TYPE_GPS)` while `wlan0` and `hci0` are live, checks `mtk_wcn_stp_is_ready()`, logs any spontaneous RX bytes on `GPS_TASK_INDX = 2` for `2 s`, optionally sends a single non-destructive `$PMTK000*32\r\n` / sync query, and calls `mtk_wcn_wmt_func_off(WMTDRV_TYPE_GPS)` cleanly on `rmmod`.
  - **Pass criteria:**
    1. `wmt_drv.ko` + `mtk_gnss_stp_probe.ko` build with `0` warnings under `LLVM=1 W=1` and load/unload with `0` Oops, `0` SErrors, and `0` `[STP] <ASSERT>` panics.
    2. `mtk_wcn_wmt_func_on(WMTDRV_TYPE_GPS)` and `mtk_wcn_wmt_func_off(WMTDRV_TYPE_GPS)` both return non-zero (`MTK_WCN_BOOL_TRUE`) with `wlan0` SSH and `hci0` uninterrupted.
    3. `dmesg` conclusively records whether `GPS_TASK_INDX = 2` emits any spontaneous boot banner / `PMTK` / NMEA bytes or stays silent awaiting `_BootDSP_UART_V2` DSP download — deciding whether a `/dev/gnss0` cleanroom userspace path is viable or GNSS stays blocked (`🔴`) on proprietary `mnld`/`libmnl.so`.

### 5. Step 1 Implementation, Self-Review & Scratch Build (`#91`, build and host test only)

> **Scope:** Build and host-test verification only. Zero modules installed, loaded, or unloaded on the live unit; `out/wifi-modules/` and `lsmod` remain untouched.

- **Build-option & driver changes:**
  - [`scripts/build-mt6855-wifi.sh`](../../scripts/build-mt6855-wifi.sh): Added `WMT_GPS_SUPPORT` (default `0`, preserving existing behavior) and `BUILD_WLAN` (default `1`). When `WMT_GPS_SUPPORT=1`, enables `CFG_FUNC_GPS_SUPPORT 1` (leaving `CFG_FUNC_GPSL5_SUPPORT 0`) in the staged scratch copy of `wmt_drv/common_main/core/include/wmt_func.h` and builds `mtk_gnss_stp_probe.ko` with `LLVM=1 W=1` against `wmt_drv.symvers`.
  - [`drivers/soc/mediatek/mtk_gnss_stp_probe.c`](../../drivers/soc/mediatek/mtk_gnss_stp_probe.c) (`CONFIG_MTK_GNSS_STP_PROBE`, `tristate`, `default n`, `depends on ARCH_MEDIATEK` in [`drivers/soc/mediatek/Kconfig`](../../drivers/soc/mediatek/Kconfig) and [`Makefile`](../../drivers/soc/mediatek/Makefile)):
    - Registers `mtk_wcn_wmt_msgcb_reg(WMTDRV_TYPE_GPS, ...)` and `mtk_wcn_stp_register_event_cb(GPS_TASK_INDX, ...)`.
    - Defaults to `power_on=0` (exits `init` immediately after callback registration with zero hardware access).
    - With explicit `power_on=1`, calls `mtk_wcn_wmt_func_on(WMTDRV_TYPE_GPS)`, verifies `mtk_wcn_stp_is_ready()`, waits up to clamped `wait_ms` (`100..10000` ms, default `2000` ms) with early wakeup on `WMTRSTMSG_RESET_START`, drains `GPS_TASK_INDX = 2` (bounded to `64` iterations per pass) into `struct mtk_gnss_rx_summary`, logs `rx_bytes`, `chunks`, `head_len`, and first 16 hex bytes via pure helper `mtk_gnss_format_rx_hex()`, then calls `mtk_wcn_wmt_func_off(WMTDRV_TYPE_GPS)` and unwinds callbacks (`synchronize_rcu()` + `cancel_work_sync()`).
- **Hardware-touch self-review:**
  - **Hardware/firmware-touching calls (reachable ONLY when `power_on=1`):**
    1. `mtk_wcn_wmt_func_on(WMTDRV_TYPE_GPS)` -> `DISABLE_PSM_MONITOR()` / `wmt_lib_host_awake_get()` (CONNSYS wake) -> `wmt_func_gps_on()` (`consys_hw_vcn28_ctrl(1)` `VCN33_2` 2.8 V, `wmt_func_gps_pre_on()` GPS sync/LNA pinctrl, `wmt_core_func_ctrl_cmd(WMTDRV_TYPE_GPS, TRUE)` WMT `FUNC_CTRL` `0x06` over BTIF/STP) + `opfunc_utc_time_sync(NULL)`.
    2. `mtk_wcn_wmt_func_off(WMTDRV_TYPE_GPS)` -> `wmt_func_gps_off()` (`wmt_func_gps_pre_off()`, `wmt_core_func_ctrl_cmd(WMTDRV_TYPE_GPS, FALSE)`, `consys_hw_vcn28_ctrl(0)` if no other user).
  - **Calls executed at `insmod` time with default `power_on=0`:** only `mtk_wcn_wmt_msgcb_reg(WMTDRV_TYPE_GPS, ...)` (writes `gDevWmt.rFdrvCb.fDrvRst[2]`) and `mtk_wcn_stp_register_event_cb(GPS_TASK_INDX, ...)` (writes `event_callback_tbl[2]` and resets software ring indices `read_p`/`write_p`). Confirmed: zero hardware, register, regulator, pinctrl, or STP TX/RX calls execute when `power_on=0`.
- **Host unit tests & scratch build verification (`2026-12-17`, tree at `7.3.8-gbaaaa3604772`):**
  - [`tests/test_mtk_gnss_stp_probe.py`](tests/test_mtk_gnss_stp_probe.py): `6/6` passed (`0.218 s`) compiling extracted pure C helpers (`mtk_gnss_clamp_wait_ms`, `mtk_gnss_rx_summary_init`, `mtk_gnss_rx_summary_append`, `mtk_gnss_format_rx_hex`) with `-Wall -Wextra -Werror` against synthetic fixtures; full suite `Documentation/kingkong-11/tests/test_*.py` passed `62/62` (`14.581 s`).
  - Scratch `olddefconfig` (`/tmp/mt6855-gnss-kconfig`): confirms `# CONFIG_MTK_GNSS_STP_PROBE is not set` by default; enabling it builds `drivers/soc/mediatek/mtk_gnss_stp_probe.o` (`LLVM=1 W=1`) with `0` warnings.
  - Scratch out-of-tree build (`SCRATCH=/tmp/mt6855-gnss-build OUT_MOD_DIR=/tmp/mt6855-gnss-modules JOBS=2 WMT_GPS_SUPPORT=1 BUILD_WLAN=0 bash scripts/build-mt6855-wifi.sh`):
    - `wmt_drv.ko` built with `CFG_FUNC_GPS_SUPPORT=1` (`CFG_FUNC_GPSL5_SUPPORT=0`); `llvm-nm` confirms `wmt_func_gps_ops`/`wmt_func_gps_on`/`wmt_func_gps_off` present and `wmt_func_gpsl5_ops` absent; `wmt_func.c` and `wmt_core.c` compiled with `0` warnings (3 pre-existing beryl warnings in `stp_sdio.c:3582` and `stp_uart.c:47-48`).
    - `mtk_gnss_stp_probe.ko` built (`LLVM=1 W=1`, `0` warnings, `vermagic: 7.3.8-gbaaaa3604772 SMP preempt mod_unload aarch64`, `depends: wmt_drv`).
- **Live-test procedure & Wi-Fi link risk (deferred to a dedicated device-test step):**
  - **Wi-Fi link risk:** `wmt_drv` shares `btif@1100c000`, the `wmtd` worker thread, CONNSYS MCU, STP multiplexer, and PMIC/clock rails (`XO_RFCK1B`, `VRFIO18`, `VCN33_2`) with `wlan_drv_gen4m_6855` (`wlan0`) and `hci_mtk_stp` (`hci0`). A `wmt_func_gps_on()` timeout waiting on CONNSYS `FUNC_CTRL` can trigger `dump_peri_bus_log()` (`0x0D0A0000` SError panic, [`BOOT-RESET-ANALYSIS.md`](BOOT-RESET-ANALYSIS.md)) or a whole-chip CONNSYS reset, dropping `wlan0` SSH.
  - **Procedure:**
    1. Establish non-Wi-Fi fallback access (`usb0` CDC-ECM or `ttyGS0`) before swapping `wmt_drv.ko`.
    2. Build the full module set (`WMT_GPS_SUPPORT=1 BUILD_WLAN=1`), stage to `/lib/modules/$(uname -r)/updates/`, run `depmod -a`, and reboot cleanly (or swap from USB console).
    3. Load default-safe first: `insmod mtk_gnss_stp_probe.ko` (`power_on=0`), verify `dmesg` confirms no hardware action, then `rmmod mtk_gnss_stp_probe`.
    4. Run bounded probe: `insmod mtk_gnss_stp_probe.ko power_on=1 wait_ms=2000`, record `dmesg` `GPS_TASK_INDX rx_bytes=... head_hex=[...]` and `wlan0`/`hci0` health, then `rmmod mtk_gnss_stp_probe`.

### 6. Host-Only Review of WMT/STP GNSS Design & Probe Hardening (`2026-12-18`, `#91`)

> **Scope:** Host-only design and code review starting at `2c69ae8199018c7740ff32c9e2fc07d0e6ab8325` against `beryl-mainline-linux/drivers/wmt_drv/` GPL sources, `drivers/gnss/` (`v7.3.8`), read-only `/sys/firmware/devicetree/base`, and recorded stock-module analysis in `MODEM-GPS-NFC.md` §2/§4/§5 & `BLUETOOTH.md`, plus bounded hardening of `mtk_gnss_stp_probe` (`#91`). **Zero live `insmod`, zero WMT/GNSS power-on, zero I2C/GPIO/sysfs writes, zero `/dev/mem`, zero reboot/flash, and zero impact on live `wlan0` or `hci0`. Any live GNSS test remains deferred until mobile data works.**

#### 6.1 Gap List (`file:line` citations)

1. **Implemented and host-tested (hardened in this package, never run on hardware):**
   - **WMT GPS build option ([`scripts/build-mt6855-wifi.sh:18,31,33,58-70,123-129,149-167`](../../scripts/build-mt6855-wifi.sh#L18)):** `WMT_GPS_SUPPORT` (default `0`, keeping `wmt_func.h` unchanged by default) flips `#define CFG_FUNC_GPS_SUPPORT 1` while keeping `CFG_FUNC_GPSL5_SUPPORT 0` (`beryl` `wmt_func.h:49-55`, populating `gpWmtFuncOps[WMTDRV_TYPE_GPS]` in `wmt_core.c:64-68` and `wmt_func_gps_on/off` in `wmt_func.c:380-603` while leaving `wmt_func_gpsl5_ops` `NULL`), and builds `mtk_gnss_stp_probe.ko` (`LLVM=1 W=1`) against `wmt_drv.symvers`.
   - **CONNSYS power/PMIC prerequisites already live for Wi-Fi/BT:** `mt6855-scpsys-ufs.c:278,387,453,503,553-565` (`CONN` power domain `1`), `drivers/mfd/mt6369-consys.c:15-25` + `mt6855-cubot-kingkong-11-overlay.dtso:862-866` + `omnipha_mt6855_defconfig:178-179` (`STAGE_B=y`: `CONCK`, `VRFIO18` `1.8 V`, `VCN33_1` `3.3 V`, `VCN33_2` `2.8 V` in RC6..9 HW mode), `mt6835.c:1985-2080` (`consys_hw_vcn28_ctrl` safely no-ops when `reg_VCN33_2`/`g_regmap_mt6368`/`g_regmap_mt6377` are `NULL`), and `mt6835.c:3250` (`consys_get_options = 0x07080CA8`, `OPT_GPS_SYNC` bit 15 clear so `mtk_wcn_soc_gps_sync_ctrl` at `wmt_ic_soc.c:1897` safely skips `0x80050078`).
   - **Diagnostic WMT/STP probe ([`drivers/soc/mediatek/mtk_gnss_stp_probe.h:1-121`](../../drivers/soc/mediatek/mtk_gnss_stp_probe.h), [`mtk_gnss_stp_probe.c:1-491`](../../drivers/soc/mediatek/mtk_gnss_stp_probe.c), [`Kconfig:131-145`](../../drivers/soc/mediatek/Kconfig#L131-L145), [`Makefile:18`](../../drivers/soc/mediatek/Makefile#L18)):** `CONFIG_MTK_GNSS_STP_PROBE` stays `default n` (`# CONFIG_MTK_GNSS_STP_PROBE is not set` in `omnipha_mt6855_defconfig`). Review of commit `77e8c5fd4` found and resolved 6 concrete code/test gaps in this package:
     1. *RCU callback-teardown race (`77e8c5fd4` `mtk_gnss_stp_probe.c:207,217,251-253`):* callbacks previously read `g_probe_ctx` with `READ_ONCE` without `rcu_read_lock()`/`rcu_dereference()`, even though teardown relied on `synchronize_rcu()` before `kfree(ctx)`. Fixed with `__rcu`, `rcu_read_lock()`, `rcu_dereference()`, and `rcu_assign_pointer()` (`mtk_gnss_stp_probe.c:45,189-223,304,357`).
     2. *Non-no-op `power_on=0` (`77e8c5fd4` `:266-298`):* previously allocated `ctx` and registered WMT/STP callbacks (flushing `stp_core_ctx.ring[2]` via `stp_exp.c:232`) even with `power_on=0`. Fixed so `power_on=0` performs zero allocations and zero WMT/STP/hardware calls (`mtk_gnss_stp_probe.c:336-339`) and `ctx` is freed on `run_probe()` completion (`:425-430`).
     3. *Missing post-`func_on` reset check (`77e8c5fd4` `:311`):* now checks `!ops->stp_is_ready() || atomic_read(&ctx->resetting)` (`:385`).
     4. *8 `checkpatch.pl` extern-in-`.c` warnings (`77e8c5fd4` `:50-58`):* eliminated (`0` errors, `0` warnings) by moving prototypes to `mtk_gnss_stp_probe.h:42-55` and adding `struct mtk_gnss_stp_ops` injection (`mtk_gnss_stp_probe.h:69-85`).
     5. *Missing optional `$PMTK000*32\r\n` TX probe from §4 (`MODEM-GPS-NFC.md:499`):* added opt-in `send_sync=0` parameter (`mtk_gnss_stp_probe.c:32-36`), strict `mtk_gnss_stp_validate_tx_packet()` allowlisting only `13`-byte `"$PMTK000*32\r\n"` (`:136-145`), single-TX `-EBUSY` guard (`:254-256`), and expanded `MTK_GNSS_PROBE_HEAD_BYTES` from `16` to `64` (`mtk_gnss_stp_probe.h:31`) so full `$PMTK001,...` replies fit without truncation.
     6. *Helper-only host tests (`77e8c5fd4` `test_mtk_gnss_stp_probe.py`):* upgraded from 6 helper tests to 8 tests compiling `mtk_gnss_stp_probe.c` with `-Wall -Wextra -Werror` and `-fsanitize=address,undefined`, exercising `power_on=0` no-op, passive/sync `power_on=1` lifecycles, `MAX_DRAIN_ITERS=64`, reset wakeup, allowlist/single-TX gates, and all error unwinds (`Documentation/kingkong-11/tests/test_mtk_gnss_stp_probe.py:1-1097`).

2. **Designed (`MODEM-GPS-NFC.md` §2/§4) but NOT implemented:**
   - **Mainline `/dev/gnss0` STP bridge driver (`gnss_mtk_stp.c`, `MODEM-GPS-NFC.md:483,490-493`):** `CONFIG_GNSS` is `# CONFIG_GNSS is not set` in `omnipha_mt6855_defconfig` and `/proc/config.gz`; `drivers/gnss/core.c:223-330` + `include/linux/gnss.h:30-65` (`gnss_allocate_device`, `gnss_register_device`, `gnss_insert_raw`) are reusable, while `drivers/gnss/mtk.c` (`serdev`) cannot attach to on-SoC BTIF/STP (`MODEM-GPS-NFC.md:482-484`). Not implemented yet.
   - **DT binding & GPIO 133 (`GPS_L1_ELNA_EN`) LNA pinctrl wiring (`MODEM-GPS-NFC.md:459,468,492`):** `arch/arm64/boot/dts/mediatek/mt6855.dtsi` and `mt6855-cubot-kingkong-11-overlay.dtso` have no GPS node or GPIO 133 pinctrl. Read-only inspection of `/sys/firmware/devicetree/base/soc/consys@18002000/` confirms `consys` has **no** `pinctrl-*` properties (`wmt_plat_soc_gps_lna_ctrl` at `wmt_plat_alps.c:1381-1403` fails its `gps_lna_state_{init,oh,ol}` lookup and returns `0` as a silent no-op, and `gps_lna_pin_num` at `mtk_wcn_consys_hw.c:446-459` remains `0`). Instead, `/sys/firmware/devicetree/base/gps@18c00000/` owns `pinctrl-0..6` (`default`, `gps_l1_lna_disable` `0x8500` out-lo, `gps_l1_lna_dsp_ctrl` `0x8503` func 3 `GPS_L1_ELNA_EN`, `gps_l1_lna_enable` `0x8500` out-hi, plus aliased L5 states on GPIO 133). A functional GNSS driver must bind `gps@18c00000` (or overlay DT) directly.
   - **CONNSYS GNSS EMI (`/dev/gps_emi` `emi-offset = 0x400000`, `1 MiB` at `0x7b400000..0x7b4fffff`), `/dev/fw_log_gps`, `mtk_wmt_gps_mcu_ctrl()` (`WMT` opcode `0x32`, `wmt_core.c:3616-3689`), and `mtk_wmt_gps_l1_suspend_ctrl()` (`wmt_exp.c:809-870`):** Recorded/exported (`MODEM-GPS-NFC.md:50,473,493`), unimplemented in mainline.
   - **Userspace DSP loader (`_BootDSP_UART_V2`) & AP-side PVT/NMEA engine (`MODEM-GPS-NFC.md:472-477,494-496`):** Stock `libmnl.so` (`6.8 MiB`) embeds `MT6855_E1 L1 DSP`, uploads fragments via `COMD4`/`MEND` over `/dev/stpgps`, exchanges `DSPTP`/`DSPOUT`/`PMTK015`/`PMTK710..768` frames, solves PVT on AP CPU, and formats NMEA 0183. No open-source replacement exists; `gpsd`/`geoclue` cannot drive raw DSP frames.

3. **Still unknown (requires future live test or further static RE):**
   - Whether MT6631 ROM/MCU emits any spontaneous boot banner or answers `$PMTK000*32\r\n` on `GPS_TASK_INDX = 2` after `mtk_wcn_wmt_func_on(WMTDRV_TYPE_GPS)` without first uploading `MT6855_E1 L1 DSP` via `_BootDSP_UART_V2()` (`MODEM-GPS-NFC.md:477,503`).
   - Whether `WMTDRV_TYPE_GPS` `OPCODE_FUNC_CTRL` (`0x06`, `wmt_core.c:446-520`) succeeds on KingKong 11's `soc2_2_ram_mcu_1b_1_hdr.bin` (`BLUETOOTH.md:93`) alongside live `wlan0`/`hci0` without triggering `wmt_lib_trigger_assert(WMTDRV_TYPE_WMT, 32)` (`wmt_core.c:491`).
   - Whether functional L1 reception requires `gps_l1_lna_enable` (`0x8500` out-hi) vs `gps_l1_lna_dsp_ctrl` (`0x8503` func 3) on `gps@18c00000` (`MODEM-GPS-NFC.md:492` vs `/sys/firmware/devicetree/base/gps@18c00000/pinctrl-names`).
   - Whether `gps@18c00000` `emi-offset = 0x400000` (`1 MiB`) mapping or `mtk_wmt_gps_mcu_ctrl()` (`WMT` opcode `0x32`) is mandatory for L1 operation (`MODEM-GPS-NFC.md:493`), and whether an open-source cleanroom userspace DSP loader + PVT solver is feasible if `_BootDSP_UART_V2()` is required (`MODEM-GPS-NFC.md:496`).

#### 6.2 Single Next Host-Only Code Step (Implemented & Verified Here)

- **Chosen step:** Harden `mtk_gnss_stp_probe` (`mtk_gnss_stp_probe.{h,c}`, `scripts/build-mt6855-wifi.sh`, `drivers/soc/mediatek/Kconfig`, `Documentation/kingkong-11/tests/test_mtk_gnss_stp_probe.py`) to close the 6 RCU/no-op/checkpatch/test-coverage gaps and add the bounded, default-off (`send_sync=0`) `$PMTK000*32\r\n` TX gate so that one future live session can test both spontaneous RX and `$PMTK000*32\r\n` ping without another module rewrite. Full `gnss_mtk_stp.c` / DT GPIO 133 changes are intentionally **not** staged until Step 1 settles whether MT6631 answers without `_BootDSP_UART_V2()`.
- **Host verification & scratch build (`2026-12-18`, running kernel `7.3.8-gbaaaa3604772`):**
  - `./scripts/checkpatch.pl --no-tree -f drivers/soc/mediatek/mtk_gnss_stp_probe.{h,c}`: `0` errors, `0` warnings.
  - [`tests/test_mtk_gnss_stp_probe.py`](tests/test_mtk_gnss_stp_probe.py): `8/8` passed (`1.326 s`, `-Wall -Wextra -Werror` + `-fsanitize=address,undefined`); full suite `Documentation/kingkong-11/tests/test_*.py`: `158/158` passed (`32.133 s`).
  - Scratch `olddefconfig` (`/tmp/mt6855-gnss-defcfg`): confirms `# CONFIG_MTK_GNSS_STP_PROBE is not set` (and `CONFIG_GNSS` unset) by default.
  - Scratch `/proc/config.gz` kernel build (`/tmp/mt6855-gnss-kbuild`, `--module CONFIG_MTK_GNSS_STP_PROBE`, `--set-str CONFIG_LOCALVERSION "-gbaaaa3604772"`, `--disable CONFIG_LOCALVERSION_AUTO`, `olddefconfig`, `LLVM=1 W=1 -j2 LOCALVERSION=`): `drivers/soc/mediatek/mtk_gnss_stp_probe.o` compiled with `0` warnings.
  - Scratch out-of-tree builds (`OUT_DIR=/tmp/mt6855-gnss-kbuild JOBS=2 BUILD_WLAN=0 bash scripts/build-mt6855-wifi.sh`):
    - `WMT_GPS_SUPPORT=0`: `wmt_drv.ko` contains `0` `wmt_func_gps*` symbols (`llvm-nm`) and `mtk_gnss_stp_probe.ko` is not built.
    - `WMT_GPS_SUPPORT=1`: `wmt_drv.ko` (`1,608,848 B`, SHA-256 `2901338828fddd09078d7f72050c60e30a5dff82e340765218a23a01a22f23a2`, `vermagic: 7.3.8-gbaaaa3604772 SMP preempt mod_unload aarch64`; `wmt_func_gps_ops`/`on`/`off` present, `wmt_func_gpsl5_ops` absent; `0` warnings in `wmt_func.c`/`wmt_core.c`) and `mtk_gnss_stp_probe.ko` (`17,616 B`, SHA-256 `324c2e2b3619b94d1f6b659540bbf3c8b4783b0b33addff1ee13915bef6657ed`, `vermagic: 7.3.8-gbaaaa3604772 SMP preempt mod_unload aarch64`, `depends: wmt_drv`, params `power_on`/`send_sync`/`wait_ms`, `0` compiler warnings, `0` modpost warnings).

#### 6.3 Future Live Test Requirements & Deferral Until Mobile Data Works

- **Why deferred until mobile data works:** MT6631 (`consys@18002000`, `btif@1100c000`) is a single CONNSYS chip shared with live `wlan0` (primary SSH/control link) and `hci0`. Swapping `wmt_drv.ko` with `CFG_FUNC_GPS_SUPPORT=1` and calling `mtk_wcn_wmt_func_on(WMTDRV_TYPE_GPS)` runs on the shared `wmtd` thread, STP multiplexer, and PMIC/clock rails (`XO_RFCK1B`, `VRFIO18`, `VCN33_2`); if the MCU patch rejects or times out on `WMTDRV_TYPE_GPS`, `wmt_core_func_ctrl_cmd()` (`wmt_core.c:486-493`) triggers `wmt_lib_trigger_assert(WMTDRV_TYPE_WMT, 32)` (whole-chip reset / SError panic risk), breaking `wlan0` while cellular modem bring-up (`#90`/`#94`/`#96`/`#97`, SIM1 mobile data) is active priority. Live WMT/GNSS testing therefore stays deferred until mobile data works (and owner authorization is given).
- **What a future live test will need (not authorized or scheduled now):**
  1. Working mobile data (or explicit owner go) plus active non-Wi-Fi fallback console (`usb0` CDC-ECM or `ttyGS0`) before swapping `wmt_drv.ko`.
  2. Cohesive matching-`vermagic` module bundle built with `WMT_GPS_SUPPORT=1 BUILD_WLAN=1`, staged and swapped cleanly.
  3. Default no-op verification first (`insmod mtk_gnss_stp_probe.ko && rmmod mtk_gnss_stp_probe` with `power_on=0`, verifying `no hardware action` in `dmesg`).
  4. Bounded passive RX observation (`insmod mtk_gnss_stp_probe.ko power_on=1 wait_ms=2000 && rmmod mtk_gnss_stp_probe`), optionally followed by one sync ping (`insmod mtk_gnss_stp_probe.ko power_on=1 send_sync=1 wait_ms=2000 && rmmod mtk_gnss_stp_probe`), confirming `wlan0`/`hci0` remain uninterrupted and recording `GPS_TASK_INDX` `rx_bytes`/`head_hex` with `0` Oops/SError/`[STP] <ASSERT>`.

---

## CCCI handshake HS1–HS3 and WWAN control ports (MT6855 / Gen97, issue #96)

**Status:** Documented from MiCode `beryl-u-oss` (`drivers/misc/mediatek/eccci/`) and stock KingKong 11 DLKM modules (`/mnt/stockref-dlkm/lib/modules/{ccci_ccif,ccci_md_all}.ko`) plus upstream `drivers/net/wwan/`; pure host-side helpers and unit tests implemented in `drivers/soc/mediatek/mtk-ccci-hs.[ch]` and `Documentation/kingkong-11/tests/test_mtk_ccci_hs.py`. **No live MD1 release or hardware test** is part of this change.

Evidence tags used below:
- **Measured** — verified directly in KingKong 11 stock `.ko` disassembly/tables or on-device SMEM dumps (#90/#94).
- **Inferred** — derived from MiCode `beryl-u-oss` (same MT6855 / Gen97 SoC family) where binary symbols/sizes match KingKong 11 stock modules.
- **Unknown** — cannot be determined without a live MD1 boot capture on KingKong 11.

### 1. HS1, HS2, HS3 wire sequence (CCIF channel, SRAM offsets, `ccci_header`)

MiCode `eccci` uses two `CCCI_FSM_EVENT` IDs (`CCCI_EVENT_HS1`, `CCCI_EVENT_HS2`) across three actual wire transfers: HS1 (`MD->AP` in CCIF SRAM), HS2 (`AP->MD` runtime-data TLV in SMEM + trigger descriptor in CCIF SRAM), and HS3 (`MD->AP` `MD_NORMAL_BOOT` ready packet in CCIF normal ring queue 0).

| Step | Dir | CCIF ch | Transport / SRAM offset | `ccci_header` fields (`<data0, data1, word2, reserved>`) | Status & citations |
|---|---|---|---|---|---|
| Pre-HS1 (`NBRT`) | AP→MD | `—` | CCIF SRAM `+0x1f4` (`0x102602f4`) | Magic `0x7274626e` (`"nbrt"`), MD version check | **Measured** (#94, `mtk-md1-boot.c`); `md_cd_send_runtime_data_v2` |
| **HS1** | MD→AP | `D2H_SRAM` (`15`) | CCIF SRAM `+0x000..+0x0ef` (`dl_header` `16 B` at `+0x000` + `md_query_ap_feature` `224 B` at `+0x010`, total `240 B = 0xf0`; legacy `16 B` also handled) | `data[0]` = MD dbg/ver (`u32`), `data[1] = 0x0` (`MD_INIT_START_BOOT`), `word2[15:0] = 0` (`CCCI_CONTROL_RX`), `word2[30:16] = seq`, `word2[31] = assert`, `reserved = 0x5555ffff` (`MD_INIT_CHK_ID`) | **Measured** (`ccci_ccif.ko`: `md_ccif_sram_rx_work` `@0x8bd0`, `0xf0 B`); **Inferred** (`ccif_hif_reg.h:73`, `ccci_hif_ccif.h:48-53`, `ccci_hif_ccif.c:628-675`, `mtk_ccci_common.h:77-84,351`, `ccci_fsm.c:385-400,1003-1007`) |
| **HS2** | AP→MD | `H2D_SRAM` (`15`) | TLV stream written to DRAM SMEM `SMEM_USER_RAW_RUNTIME_DATA` (`0x0e`, `0..0x7ff`); CCIF SRAM `+0x0f0` (`up_header` `16 B`) + `+0x100` (`ap_query_md_feature_v2_1` `156 B`, total `0xac = 172 B`, or `v2` `220 B`, total `0xec = 236 B`) | `data[0] = 0x0`, `data[1] = pkt_sz` (`0xac` or `0xec`), `word2 = 0x1` (`CCCI_CONTROL_TX`, seq `0`), `reserved = 0x5555ffff` (`MD_INIT_CHK_ID`) | **Measured** (`ccci_ccif.ko`: `ccif_hif_fill_rt_header` `@0xb4b4`; `ccci_md_all.ko`: `md_cd_send_runtime_data_v2` `@0xa8f0` sends `0xac B`); **Inferred** (`ccif_hif_reg.h:53`, `ccci_hif_ccif.c:1164,2154-2180`, `modem_sys1.c:799-846`, `ccci_fsm.c:410`) |
| **HS3** | MD→AP | `D2H_RINGQ0` (`0`) | SMEM `SMEM_USER_CCISM_MCU` (`0x13`) RX ring queue 0 (`80 KiB` RX / `128 KiB` TX for Q0) | `data[0]` = MD payload, `data[1] = 0x0` (`MD_NORMAL_BOOT`), `word2[15:0] = 0` (`CCCI_CONTROL_RX`), `reserved != 0x5555ffff` (`boot_ready_id`) | **Measured** (`ccci_md_all.ko`: `ccci_fsm_recv_control_packet` `@0x25c3c`; `ccci_ccif.ko`: `rx_queue_buffer_size_up_95` `@0x3284`); **Inferred** (`ccif_hif_reg.h:74`, `ccci_hif_ccif.c:186-207,1341,1699,1781`, `mtk_ccci_common.h:352`, `ccci_fsm.c:414-419,1003-1009`) |

`ccci_header` bitfields in word2 (`mtk_ccci_common.h:77-84`, `ccci_hif_ccif.c:658,2171`): bits `[15:0]` = logical CCCI channel, `[30:16]` = sequence number (`seq_num`), `[31]` = `assert_bit`. Upstream `t7xx` uses identical bitfields (`drivers/net/wwan/t7xx/t7xx_port_proxy.h:49-61`), though PCIe `t7xx` uses distinct control IDs `0/1/2` (`t7xx_port_proxy.h:70-72`) instead of SoC CCIF's `data[1]=0` + `reserved=0x5555ffff` discriminator.

### 2. HS1 `md_query_ap_feature` and HS2 SRAM + SMEM runtime-data layout

#### HS1 payload (`struct md_query_ap_feature`, `ccci_modem.h:245-250`, `224 B` at SRAM `+0x010`)
- `+0x00..+0x03`: `head_pattern` = `0x49434343` (`MD_FEATURE_QUERY_PATTERN`, ASCII `"CCCI"` in LE bytes, `ccci_modem.h:240`).
- `+0x04..+0x43`: `feature_set[64]`, 1 byte per feature ID `0..63`: bits `[3:0]` = `support_mask` (`0` = `NOT_EXIST`, `1` = `NOT_SUPPORT`, `2` = `MUST_SUPPORT`, `3` = `OPTIONAL_SUPPORT`, `4` = `BACKWARD_COMPAT`), bits `[7:4]` = `version` (`ccci_modem.h:157-166`).
- `+0x44..+0x47`: `tail_pattern` = `0x49434343`.
- `+0x48..+0xdf`: `reserved[152]` (`CCCI_MD_RUNTIME_RESERVED_SIZE`, `ccci_modem.h:243`).

#### HS2 SRAM descriptor (`struct ap_query_md_feature_v2_1`, `ccci_modem.h:266-280`, `156 B` at SRAM `+0x100`)
Selected whenever `FT_MULTI_MD_MPU` (`27`) is negotiated (`md->multi_md_mpu_support != 0`, **Measured** in stock `ccci_md_all.ko` `md_cd_send_runtime_data_v2` `@0xa8f0`, **Inferred** from `modem_sys1.c:765-798,812-825`):
- `+0x00`: `head_pattern` = `0x43434349` (`AP_FEATURE_QUERY_PATTERN`, `ccci_modem.h:241`).
- `+0x04..+0x43`: `feature_set[64]`; `feature_set[1]` = `0x10` (`support_mask=0, version=1`, indicating Bank4 dual non-cacheable+cacheable MPU format, `modem_sys1.c:791-796`).
- `+0x44`: `share_memory_support` = `2` (`MULTI_MD_MPU_SUPPORT`, `ccci_modem.h:299`, `modem_sys1.c:774`; legacy `v2` uses `1` `INTERNAL_MODEM`).
- `+0x48..+0x57`: `ap_runtime_data_addr` (`SMEM(0x0e).md_view_phy`), `ap_runtime_data_size` (`0x800`), `md_runtime_data_addr` (`+0x800`), `md_runtime_data_size` (`0x800`) (`ccci_common_config.h`, `modem_sys1.c:775-779`).
- `+0x58..+0x67`: `noncached_mpu_start_addr`, `noncached_mpu_total_size`, `cached_mpu_start_addr`, `cached_mpu_total_size` (`modem_sys1.c:780-787`).
- `+0x68..+0x97`: `reserve_addr[12]` (`0`), `+0x98`: `tail_pattern` = `0x43434349`. (Legacy `ap_query_md_feature` v2 is `220 B` with only `set_md_mpu_start_addr/total_size` at `+0x58..+0x5f` and `tail_pattern` at `+0x60`, `ccci_modem.h:252-264`.)

#### HS2 SMEM TLV table (`SMEM_USER_RAW_RUNTIME_DATA = 14`, AP half `0x000..0x7ff`)
Built by `ccci_md_prepare_runtime_data()` (`ccci_modem.c:1691-2180`) using `config_ap_side_feature()` (`ccci_modem.c:1373-1569`) before `md_cd_send_runtime_data_v2()` rings `H2D_SRAM`. Every feature ID `0..63` writes an `8 B` header `struct ccci_runtime_feature { u8 feature_id; u8 support_info; u8 reserved[2]; __le32 data_len; }` (`ccci_modem.h:356-362`). Payloads are appended only when the negotiated `support_mask == CCCI_FEATURE_MUST_SUPPORT (2)`:

| Feature ID (`ccci_modem.h`) | Announced `SMEM_USER_ID` (`mtk_ccci_common.h:523-574`) | TLV payload | KK11 SMEM layout status (#90 / `ccci_md_all.ko`) |
|---|---|---|---|
| `0` (`BOOT_INFO`) | `—` | `16 B`: `{ch=0, booting_start_id, boot_attributes, 0}` (`ccci_modem.c:1802`) | **Inferred** (actual `booting_start_id` value is **Unknown**) |
| `1` (`EXCEPTION_SHARE_MEMORY`) | `12` (`RAW_MDCCCI_DBG`, `0x10000 B` total `CCCI_EE_SMEM_TOTAL_SIZE`) | `8 B`: `{md_phy, 0x10000}` (`ccci_modem.c:1821`) | **Measured** (NC #1 `0x000000`, `ccci_md_all.ko` `md1_6297_noncacheable_fat`) |
| `2` (`CCIF_SHARE_MEMORY`) | `19` (`CCISM_MCU`, `721 KiB = 0xb4400`) | `8 B`: `{md_phy, size}` (`ccci_modem.c:1831`, `ccci_hif_ccif.c:1709-1820`) | **Measured** (NC #11 `0xb4400`) |
| `14` (`CCISM_SHARE_MEMORY`) | `16` (`CCISM_SCP`, `32 KiB = 0x8000`) | `8 B`: `{md_phy, size}` (`ccci_modem.c:1838`) | **Measured** (NC #9 `0x8e020000+0x8000`, `MUST_SUPPORT` in `ccci_md_all.ko:0x7518` & `ccci_modem.c:1387-1390` `FEATURE_SCP_CCCI_SUPPORT`) |
| `15` (`CCB_SHARE_MEMORY`) | `1..3` (`CCB_DHL/MD_MONITOR/META`) + `4` (`RAW_CCB_CTRL`) | `16 B`: `{ctrl_phy, ctrl_sz, cache_phy, sum_cache_sz}` (`ccci_modem.c:1845`) | **Measured** (NC #7 + C #1..3, `ccci_md_all.ko` `md1_6297_cacheable`) |
| `16` (`DHL_RAW_SHARE_MEMORY`) | `5` (`RAW_DHL`) | `8 B`: `{md_phy, size}` (`ccci_modem.c:1884`) | **Measured** (C #4 `md1_6297_cacheable`) |
| `17` (`DT_NETD_SHARE_MEMORY`) | `7` (`RAW_NETD`) | `8 B`: `{md_phy, size}` (`ccci_modem.c:1916`) | **Measured** (NC #8 `md1_6297_noncacheable_fat`) |
| `18` (`DT_USB_SHARE_MEMORY`) | `8` (`RAW_USB`) | `8 B`: `{md_phy, size}` (`ccci_modem.c:1923`) | **Measured** (NC #9 `md1_6297_noncacheable_fat`) |
| `25` (`LWA_SHARE_MEMORY`) | `11` (`RAW_LWA`) | `8 B`: `{md_phy, size}` (`ccci_modem.c:1891`) | **Inferred** (`ccci_modem.c:1525`) |
| `26` (`AUDIO_RAW_SHARE_MEMORY`) | `9` (`RAW_AUDIO`) | `8 B`: `{md_phy, size}` (`ccci_modem.c:2059`) | **Measured** (NC #10 `md1_6297_noncacheable_fat`) |
| `27` (`MULTI_MD_MPU`) | `—` | `0 B` header only (`ccci_modem.c:1908`) | **Measured** (`md_cd_send_runtime_data_v2` takes v2.1 path) |
| `28` (`CCISM_SHARE_MEMORY_EXP`) | `20` (`CCISM_MCU_EXP`, `121 KiB = 0x1e400`) | `8 B`: `{md_phy, size}` (`ccci_modem.c:2066`) | **Measured** (NC #12 `0x1e400`) |
| `30` (`MD_CONSYS_SHARE_MEMORY`) | `22` (`RAW_MD_CONSYS`) | `8 B`: `{md_phy, size}` (`ccci_modem.c:2118`) | **Measured** (NC `md1_6297_noncacheable_fat`) |
| `31` (`MD_USIP_SHARE_MEMORY`) | `24` (`RAW_USIP`) | `8 B`: `{md_phy, size}` (`ccci_modem.c:2125`) | **Measured** (C #5 `md1_6297_cacheable`) |
| `35` (`MD_WIFI_PROXY_SHARE_MEMORY`) | `31` (`MD_WIFI_PROXY`) | `8 B`: `{md_phy, size}` (`ccci_modem.c:2146`) | **Inferred** (`OPTIONAL_SUPPORT`, `ccci_modem.c:1545`) |
| `36` (`NVRAM_CACHE_SHARE_MEMORY`) | `32` (`MD_NVRAM_CACHE`) | `8 B`: `{md_phy, size}` (`ccci_modem.c:2153`) | **Measured** (`md1_6297_noncacheable_fat`) |
| `38` (`MD_MEM_AP_VIEW_INF`) | `—` | `48 B`: Bank0 + Bank4 NC + Bank4 C `{md_phy, sz, ap_phy_lo, ap_phy_hi}` (`ccci_modem.c:2160`) | **Inferred** (`OPTIONAL_SUPPORT`) |
| `45` (`AMMS_DRDI_COPY`) | `41` (`MD_DRDI`) | `8 B`: `{md_phy, size}` (`ccci_modem.c:2175`) | **Measured** (`md1_6297_noncacheable_fat`) |
| `5..13, 19..22, 29, 32..34, 37, 49` | `14` (`RAW_RUNTIME_DATA`) via SRAM; `23, 29, 34` disabled for 6297 | `4/8/16 B` misc config (`MTU`, `random_seed`, `sbp_id`, `clib_time`, `fast_header=1`, etc.) | **Inferred** (`ccci_modem.c:1945-2170`); `sbp_id`, `wm_id`, `sib_size` on KK11 are **Unknown** until LK/ATAG read |

Note: the exact runtime subset of `feature_set[64]` requested by KingKong 11's `md1rom` in HS1 is **Unknown** until a live MD1 boot capture reads SRAM `+0x000..+0x0ef`.

### 3. FSM states, `CCCI_FSM_EVENT` names, and timeouts

From `eccci/fsm/ccci_fsm_internal.h:34-73,155-160` and `eccci/fsm/ccci_fsm.c:222-310,324-465,517-568,789-795,952-963,1003-1015` (**Inferred** from MiCode; matched in stock `ccci_md_all.ko` `ccci_fsm_recv_control_packet`):

- **FSM states** (`ccci_fsm_internal.h:34-41`, external `MD_STATE` in `mtk_ccci_common.h:443-452`): `CCCI_FSM_GATED (1)` -> `CCCI_FSM_STARTING (2)` (broadcasts `BOOT_WAITING_FOR_HS1`, then `BOOT_WAITING_FOR_HS2` on HS1) -> `CCCI_FSM_READY (3)` -> `CCCI_FSM_STOPPING (4)` -> `CCCI_FSM_GATED`; any fault transitions to `CCCI_FSM_EXCEPTION (5)`.
  In the pure host helpers (`drivers/soc/mediatek/mtk-ccci-hs.h:296-304`), `CCCI_FSM_STARTING` is split explicitly into `MTK_CCCI_HS_WAIT_HS1`, `MTK_CCCI_HS_WAIT_HS2_TX`, and `MTK_CCCI_HS_WAIT_HS3`.
- **FSM events & commands** (`ccci_fsm_internal.h:43-64`):
  - `CCCI_FSM_COMMAND`: `CCCI_COMMAND_START (1)`, `CCCI_COMMAND_STOP (2)`, `CCCI_COMMAND_WDT (3)`, `CCCI_COMMAND_EE (4)`, `CCCI_COMMAND_MD_HANG (5)`.
  - `CCCI_FSM_EVENT`: `CCCI_EVENT_HS1 (1)`, `CCCI_EVENT_FS_IN (2)`, `CCCI_EVENT_FS_OUT (3)`, `CCCI_EVENT_HS2 (4)` (wire HS3!), `CCCI_EVENT_CCIF_EX_HS_DONE (5)`, `CCCI_EVENT_MD_EX (6)`, `CCCI_EVENT_MD_EX_REC_OK (7)`, `CCCI_EVENT_MD_EX_PASS (8)`.
- **Transitions**:
  1. `CCCI_COMMAND_START`: `GATED` -> `BOOT_WAITING_FOR_HS1` (`ccci_fsm.c:374`).
  2. `D2H_SRAM` (`ch=15`) + `MD_INIT_START_BOOT` (`data[1]=0`, `reserved=0x5555ffff`) -> `CCCI_EVENT_HS1` -> `BOOT_WAITING_FOR_HS2`, prepare SMEM TLV table, write HS2 SRAM packet, ring `H2D_SRAM` (`ccci_fsm.c:385-413`).
  3. `CCCI_EVENT_FS_IN` / `CCCI_EVENT_FS_OUT` during modem NVRAM/FS RPCs: sets/clears `fs_ongoing` and resets `count = 0` (`boot_deadline` paused/re-armed, `ccci_fsm.c:430-433,789-795`).
  4. `D2H_RINGQ0` (`ch=0`) + `MD_NORMAL_BOOT` (`data[1]=0`, `reserved != 0x5555ffff`) -> `CCCI_EVENT_HS2` -> `CCCI_FSM_READY` (`ccci_fsm.c:414-420`). Duplicate HS3 in `READY` is ignored (`ccci_fsm.c:123` + `mtk-ccci-hs.c:783`).
  5. `MD_EX` (`0x4`), `MD_EX_REC_OK` (`0x6`), `MD_EX_PASS` (`0x8`), `CCCI_DRV_VER_ERROR` (`0x5`), or `WDT` -> `CCCI_FSM_EXCEPTION`.
- **Timeouts** (`ccci_fsm_internal.h:155-160`, `ccci_fsm_poller.c:8-10`):
  - `EVENT_POLL_INTEVAL` = `20 ms`
  - `BOOT_TIMEOUT` = `30000 ms` (covers HS1 if `hs1_got==0` -> `EXCEPTION_HS1_TIMEOUT`, and HS2/HS3 if `hs1_got==1` -> `EXCEPTION_HS2_TIMEOUT`, paused while `fs_ongoing`)
  - `MD_EX_CCIF_TIMEOUT` = `10000 ms`, `MD_EX_REC_OK_TIMEOUT` = `10000 ms`, `MD_EX_PASS_TIMEOUT` = `10000 ms`, `EE_DONE_TIMEOUT` = `30 s`
  - Steady-state poller (`ccci_fsm_poller.c`): `POLLING_INTERVAL_TIME = 15000 ms`, `POLLING_TIMEOUT = 15 s`, `FORCE_ASSERT_TIMEOUT = 15000 ms`.

### 4. WWAN control-port design (`drivers/net/wwan/`)

Upstream mainline provides the `wwan` subsystem (`include/linux/wwan.h:29-108`, `drivers/net/wwan/wwan_core.c:317-360,623-680`) to expose standardized `/dev/wwan%d<type>%d` control character devices via `wwan_create_port(struct device *parent, enum wwan_port_type type, const struct wwan_port_ops *ops, struct wwan_port_caps *caps, void *drvdata)`, avoiding legacy Android char devices (`/dev/ttyC*`, `/dev/ttyCMIPC*`).

| Upstream WWAN / Kernel port | CCCI TX / RX channel (`ccci_core.h`) | Stock `md1_ccci_ports` (`port_cfg.c` & `ccci_md_all.ko`) | CCIF queue (Q) | Role & citations |
|---|---|---|---|---|
| `/dev/wwan0at0` (`WWAN_PORT_AT`) | `CCCI_UART2_TX` (`12`) / `CCCI_UART2_RX` (`10`) | `ttyC0` (`DATA_AT_CMD_Q = Q5`, `char_port_ops`, **Measured**) | TX/RX Q5 | Primary AT command channel (`ccci_core.h:320-323`, `port_cfg.c:367`, `t7xx_port_proxy.c:57-66`) |
| `/dev/wwan0mipc0` (`WWAN_PORT_MIPC`) | `CCCI_MIPC0_CHANNEL_TX` (`215`) / `CCCI_MIPC0_CHANNEL_RX` (`214`) | `ttyCMIPC0` (`Q5`, `char_port_ops`, **Measured**; `ttyCMIPC1..9` on `216..233` also in table) | TX/RX Q5 | MediaTek MIPC binary modem control (`ccci_core.h:504-523`, `port_cfg.c:484-523`, `t7xx_port_proxy.c:115-122`, `wwan_core.c:349`) |
| *(in-kernel)* | `CCCI_CONTROL_TX/RX` (`1/0`) | `ccci_ctrl` (`Q0`, `ctl_port_ops`) | TX/RX Q0 | HS1–HS3 & exception control FSM (`port_cfg.c:552`) |
| *(in-kernel)* | `CCCI_SYSTEM_TX/RX` (`3/2`), `CCCI_STATUS_TX/RX` (`68/67`) | `ccci_sys`, `ccci_poll` (`Q0`) | TX/RX Q0 | System messages (`FORCE_STOP`, battery/thermal) & heartbeat poller (`port_cfg.c:550-555`) |
| *(in-kernel or misc helper)* | `CCCI_FS_TX/RX` (`15/14`), `CCCI_RPC_TX/RX` (`33/32`) | `ccci_fs` (`Q4`), `ccci_rpc` (`Q1`) | Q4 / Q1 | NVRAM/FS & kernel RPCs required during boot (`port_cfg.c:370,418`) |

Design points and **Unknowns**:
- **Parent device & transport wiring:** When the runtime CCIF transport driver is added later, pass the MD1 platform `struct device *` (not yet mainline) to `wwan_create_port()`, register `wwan_port_ops` (`.start`, `.stop`, `.tx`, `.tx_blocking`, `.needed_headroom` = `16 B` `ccci_header`), and push demuxed Q5 RX buffers (`CCCI_UART2_RX`, `CCCI_MIPC0_CHANNEL_RX`) via `wwan_port_rx()`, gating TX with `wwan_port_txoff()` / `wwan_port_txon()` when Q5 rings fill/drain (`include/linux/wwan.h:64-130`, `t7xx_port_wwan.c:163-235`). Wait until FSM reaches `CCCI_FSM_READY` before calling `wwan_create_port()` so userspace never sends AT/MIPC before HS3 completes.
- **No MBIM control port on SoC CCIF:** Stock `md1_ccci_ports` defines `AT` (`ttyC0`), `MIPC0..9` (`ttyCMIPC0..9`), `FS`, `RPC`, `MDLOG`, `SYS`, `CTRL`, `POLL`, and `CCMNI` network interfaces (`ccci_dpmaif.ko` + `ccmni.ko`), with **no** MBIM channel (unlike PCIe `t7xx`). `CONFIG_WWAN` is currently `# CONFIG_WWAN is not set` in `arch/arm64/configs/omnipha_mt6855_defconfig` and must be enabled (`=m`/`=y`) when wiring live WWAN ports.
- **Required userspace components:**
  1. **ModemManager plugin (required):** Upstream ModemManager's `mtk-t7xx` / `generic` plugins match PCIe/USB/MBIM modems; an MTK Gen97 SoC plugin (matching `wwan` platform parent + `/dev/wwan0at0` AT port, optionally `/dev/wwan0mipc0` MIPC) is needed for SIM/registration/call/SMS orchestration.
  2. **`ccci_fsd` / NVRAM responder (critical boot dependency):** During MD1 boot (`HS2 -> HS3`), MD uses `CCCI_FS` (`14/15` Q4) to read NVRAM/calibration files (`FS_IN`/`FS_OUT`). Whether KingKong 11 MD1 completes HS3 without an active `ccci_fs` responder or stalls indefinitely on NVRAM read is **Unknown** (must be measured live alongside the exact filenames requested by MD1).
  3. **GSM 07.10 MUX (`n_gsm`, conditional):** `CCCI_UART2_RX` is labeled `/* MUX */` (`ccci_core.h:320`) and stock Android runs `gsm0710muxd` over `/dev/ttyC0`. Whether KingKong 11 MD1 accepts raw un-muxed AT commands on `CCCI_UART2` initially or mandates `AT+CMUX` / binary header framing on channel `10/12` is **Unknown**.
  4. **Control-message vs AT-first / MIPC framing:** Whether MD1 requires MIPC `ccci_mipc_srv` startup messages or allows ModemManager to manage radio state via AT alone is **Unknown**. Also **Unknown** is the cause of the `2026-12-17 16:55:49` reboot during the earlier live MD1 run (#94), which remains gated behind `allow_md1_release=0`.

### 5. Host-side helpers and verification scope (#96)

- `drivers/soc/mediatek/mtk-ccci-hs.h` & `drivers/soc/mediatek/mtk-ccci-hs.c` (Kconfig `CONFIG_MTK_CCCI_HS`, `depends on ARCH_MEDIATEK && ARM64`, `default n`, selected by `CONFIG_MTK_MD1_BOOT`): pure, hardware-free HS1 parser (`mtk_ccci_parse_hs1`), Gen97 HS2 config & SRAM/SMEM builder (`mtk_ccci_hs2_cfg_init_gen97`, `mtk_ccci_build_hs2`), HS3 & control packet classifier (`mtk_ccci_check_hs3`, `mtk_ccci_classify_ctrl_msg`), and handshake/exception FSM (`mtk_ccci_hs_fsm_init`, `mtk_ccci_hs_fsm_step`, `mtk_ccci_hs_fsm_tick`).
- `Documentation/kingkong-11/tests/test_mtk_ccci_hs.py`: compiles `mtk-ccci-hs.c` cleanly with `-Wall -Wextra -Werror` using `<linux/*.h>` host shims and tests all HS1/HS2/HS3 paths, SMEM TLV encoding, feature negotiation errors, control classification, and FSM state/timeout transitions against synthetic fixtures only.
- **What a later live test needs (after #94 reboot investigation and owner go):**
  1. Do not flip `allow_md1_release=1` until the `2026-12-17 16:55:49` reboot cause is understood and gated safely.
  2. Read LK ATAG `nc_smem_layout` + `c_smem_layout` (`mtk-ccci-probe`) and map the exact `17 NC + 5 C` `SMEM_USER_*` regions into `struct mtk_ccci_hs2_cfg`.
  3. On `D2H_SRAM` (`AP_RCHNUM` `BIT(15)`), read `240 B` from CCIF SRAM `+0x000`, pass to `mtk_ccci_parse_hs1()`, record the live `md_query_ap_feature.feature_set[64]` bitmap, build HS2 in `SMEM_USER_RAW_RUNTIME_DATA` + CCIF SRAM `+0x0f0/+0x100`, ring `H2D_SRAM` (`BIT(15)`), and monitor `CCCI_FS` (`14/15`) and `D2H_RINGQ0` (`ch=0`) for `MTK_CCCI_CTRL_HS3_READY`.

### 6. Guarded HS1–HS3 integration in `mtk-md1-boot` (`2026-12-17`, issue #96)

> **Scope:** Kernel driver integration, Kconfig wiring, host-side C integration tests (`-Wall -Wextra -Werror` against synthetic fixtures), and `LLVM=1 W=1` object/module compile verification only. **Zero live module load, zero `allow_md1_release=1`, zero `/dev/mem`, zero MMIO/SMC access, and zero live modem release** (`2026-12-17 16:55:49` reboot remains unresolved; `#94` and `#96` stay **OPEN**).

- **Guard preservation (`drivers/soc/mediatek/mtk-md1-boot.c`, `drivers/soc/mediatek/Kconfig`):**
  - `CONFIG_MTK_MD1_BOOT` and `CONFIG_MTK_CCCI_HS` remain `default n` (`MTK_MD1_BOOT` selects `MTK_CCCI_HS`; `MTK_CCCI_HS` depends on `ARCH_MEDIATEK && ARM64`).
  - `allow_md1_release` remains `0` by default. `mtk_md1_boot_probe()` returns `-EPERM` immediately when `!allow_md1_release`, before any DT node lookup, `of_iomap()`, `memremap()`, regulator/clock access, `request_irq()`, SMC, or CCIF/SMEM write. The same `!allow_md1_release` / `authorized` check also guards `mtk_md1_ccif_wait_hs1()`, `mtk_md1_ccif_send_hs2()`, `release_md1_and_verify_hs1()`, and `mtk_md1_run_hs_sequence()`.
- **Guarded HS1 → HS2 → HS3 sequence (`mtk_md1_run_hs_sequence()`):**
  1. **LK / SMEM layout parsing (`parse_lk_layout()` → `mtk_md1_parse_lk_layout_buf()`):** Parses `nc_smem_layout` (`40 B` `lk_nc_smem_entry` entries for `0x0d` `RAW_MDSS_DBG`, `0x0e` `RAW_RUNTIME_DATA`, `0x13` `CCISM_MCU`, and the remaining NC SMEM IDs, plus NC `ap_phy`/`md_view_phy`/`size` span), `md_bank0_base`, and `md1_smem_cache_offset`, plus Linux `ktime_get_real_ts64()` (`unix_sec`, `sys_tz.tz_minuteswest`) and `get_random_u32()` (`random_seed`).
  2. **HS1 capture & parse (`mtk_md1_ccif_wait_hs1()` → `mtk_md1_parse_hs1_sram()`):** Snapshots full `240 B` (`MTK_CCCI_HS1_FULL_SIZE`) from `AP_CCIF0` SRAM `+0x000..+0x0ef` on `D2H_SRAM` (`BIT(15)`), classifies control packets via `mtk_ccci_classify_ctrl_msg()`, and parses full `240 B` (or all-zero-tail legacy `16 B`) HS1 headers via `mtk_ccci_parse_hs1()` while stepping `mtk_ccci_hs_fsm_step(EV_HS1)` under `MTK_CCCI_BOOT_TIMEOUT_MS` / `MD1_HS1_WAIT_MS` and `MTK_CCCI_EX_*_TIMEOUT_MS`.
  3. **HS2 readiness validation & write (`mtk_md1_prepare_hs2_cfg()` → `mtk_ccci_build_hs2()` → `mtk_md1_ccif_send_hs2()`):** Checks every negotiated `MUST_SUPPORT` feature and required SMEM user against `struct mtk_md1_lk_layout`. Only when all required fields are known and `SMEM_USER_RAW_RUNTIME_DATA` (`0x0e`) is valid (`size >= 0x1000`), maps `0x0e` via `memremap(MEMREMAP_WC)`, zeroes the AP `0x800` half, writes the TLV stream, polls `CCIF_BUSY` bit `15`, writes the HS2 descriptor at CCIF SRAM `+0x0f0` (bounded strictly before `"nbrt"` at `+0x1f4`), and rings `CCIF_TCHNUM = 15` (`H2D_SRAM`) before stepping `EV_HS2_SENT`.
  4. **HS3 / exception classification (`mtk_md1_handle_ctrl_msg()`):** Enforces FSM deadlines via `mtk_ccci_hs_fsm_tick()`, classifies incoming control frames (`HS3_READY`, `MD_EX`, `MD_EX_REC_OK`, `MD_EX_PASS`, `DRV_VER_ERROR`), verifies HS3 via `mtk_ccci_check_hs3()`, and transitions to `MTK_CCCI_HS_READY` or `MTK_CCCI_HS_EXCEPTION`.
- **Explicit unknowns kept disabled (never guessed or zero-filled):**
  - **`booting_start_id` / `boot_attributes` (`FT_BOOT_INFO`), `sbp_code` / `wm_id` (`FT_MISC_SBP_ID`), `sib_size` (`FT_MD_PHY_CAPTURE`), `md_img_md_phy` / `md_img_size` (`FT_MD_IMAGE_START_MEM`), `bank0_size` (`FT_MD_MEM_AP_VIEW_INF`), `c2k_flags` (`FT_MISC_C2K`), `mtee_enabled` (`FT_MD_MTEE_SMEM_EN`):** Not derivable from the documented KingKong 11 LK/SMEM tags or DT citations. `mtk_md1_prepare_hs2_cfg()` tracks missing fields in `struct mtk_md1_hs2_unknowns` and returns `-ENODATA` if any negotiated feature requires an unknown field, leaving HS2 TX disabled and logging the exact unknown flags.
  - **Cacheable SMEM (`c_smem_layout`) `md_offset` & CCB split (`CCB_DHL`/`CCB_MD_MONITOR`/`CCB_META`):** `c_smem_layout` presence is detected, but its `md_offset` base vs `md1_smem_cache_offset` and duplicate `id=0x01` split on KingKong 11 were not measured in `#90`/`#94`; left disabled unless populated by verified layout data.
  - **`SMEM_USER_CCISM_MCU` (`0x13`) Q0 RX ring header/index offsets for live HS3:** The internal ring-buffer header and `read_idx`/`write_idx` offsets inside `SMEM_USER_CCISM_MCU` (`0x13`) are not cited in repo docs yet; therefore `ops.wait_ctrl_msg` is left `NULL` in `release_md1_and_verify_hs1()`, disabling live Q0 SMEM ring dequeue and reporting `-EOPNOTSUPP` (`ccism_q0_ring_unknown = true`) rather than guessing offsets.
- **Host tests (`Documentation/kingkong-11/tests/test_mtk_md1_boot.py`):** Compiles the extracted C integration code (`mtk_md1_parse_lk_layout_buf`, `mtk_md1_parse_hs1_sram`, `mtk_md1_prepare_hs2_cfg`, `mtk_md1_handle_ctrl_msg`, `mtk_md1_run_hs_sequence`) with `mtk-ccci-hs.c` under `-Wall -Wextra -Werror` and verifies default-off `-EPERM` (zero ops called), malformed HS1 (`-EBADMSG`/`-EPROTO`/`-EINVAL`), valid synthetic HS2/HS3 (`MTK_CCCI_HS_READY`), HS1/HS3/EX timeouts (`-ETIMEDOUT`), insufficient layout / unknown runtime fields (`-ENODATA` with HS2 TX disabled), and unknown Q0 ring disabling live HS3 dequeue (`-EOPNOTSUPP`).

### 7. Reset correlation, HS2 LK/DT population & Q0 dequeue (`2026-12-17`, issue #96, host-only)

> **Scope:** Host-side static/journal/binary analysis, driver/helper implementation, host tests, and `LLVM=1 W=1` build verification only (`vermagic = 7.3.8-gbaaaa3604772 SMP preempt mod_unload aarch64`). **Zero live module load, zero `allow_md1_release=1`, zero `/dev/mem`, zero MMIO/SMC access, and `#96` stays OPEN.**

#### Reset correlation (`16:55:49` and `21:35:01` unexpected resets)

| Check / Observation | Evidence | Status |
|---|---|---|
| TOPRGU watchdog registers across boots (`-5..0`) | `mtk-wdt 1c007000.watchdog`: `sta=0x00000000, nonrst=0x00000000, nonrst2=0x40002000, bootstatus=0x0, ddr_rsv=1` (`BIT(27)` hardware WDT bite unset; `0x40002000` matches `panic=10` reset per [`WATCHDOG.md`](WATCHDOG.md)) | **Measured** |
| Pstore crash records (`Boot -3` `16:56:04` & `Boot -2` `21:36:29`) | Both boots initialized `pstore entries: console-ramoops-0 dmesg-ramoops-0` (`109196 B` and `109160 B`), later overwritten by `21:37` `#81 camsv` crashes. With cmdline `panic=10 oops=panic ramoops.max_reason=2`, `dmesg-ramoops-0` proves both resets were AP kernel panics/oopses, not silent power cuts; exact overwritten panic traces lost | **Measured** (overwritten stacks **Unknown**) |
| `Boot -4` (`16:51:17..16:54:54`) context | `mtk-md1-boot` left MD1 MTCMOS ON (`con=0x4000000d`) after `rmmod`; `19 s` before `16:54:54` journal end, a root `/dev/mem` script touched `0x20150000` (`MDTOP_CLKSW_BASE`). Specific panic fault unresolved | **Measured** timeline, **Unknown** trigger |
| `Boot -3` (`21:24:41..21:35:01`) context | `mtk-md1-boot` ran full teardown at `21:24:42..50` (`MTCMOS OFF con=0x00000008 sta=0xda01103e`, `flight_mode(1)`, `free_irq`, `rmmod`); `10 min 11 s` elapsed with zero MD1/CCCI activity. At `21:34:58..59`, `kingkong11-screen-idle` unblanked, `deck` launched Nautilus, `IMGSRV` gralloc init failed, and `systemd-hostnamed`/`localsearch-3` started; journal stops at `21:35:01` | **Measured** timeline; MD1 causal link unlikely (**Inferred**), panic cause **Unknown** |
| BL31 `flight_mode(1)` (`SMC 0xc2000505, w1=7, w2=1`) | BL31 (`tee_a.img` `0xd124..0xd170`) calls `lp_notify(0xffffffff, 7, &mode)` (`0xef2c`); does not invoke TOPRGU reset or touch boot-slave `0x20000024` | **Measured** |
| Stock `ccci_md_all.ko` & MiCode `eccci` (`MD_WDT` / `EE`) | `ccci_fsm.c`, `ccci_fsm_ee.c`, and `ccci_md_all.ko` never invoke `panic()`/`BUG()`/`machine_restart()` on `MD_WDT` (`SPI 111`) or MD EE; AP resets require an AP bus/SError MMIO fault (`oops=panic`) or explicit panic | **Measured** |
| Teardown delta (`MD_WDT` SPI `111` & `AP_CCIF` pending state) | Stock `ccci_md_all.ko:0xc8c8` claims `MD_WDT` with `disable_irq_nosync()`, and `ccci_fsm.c:557-564` clears pending state via `irq_set_irqchip_state(..., IRQCHIP_STATE_PENDING, false)` after `md_cd_power_off()`. Unclaimed SPI `111` stays masked in GIC (**Inferred**), so it cannot trigger a kernel panic alone, but `mtk-md1-boot.c` now claims `wdt_irq` (`of_irq_get(md_np, 0)`), clears `IRQCHIP_STATE_PENDING`, and ACKs `AP_CCIF` `CCIF_RCHNUM` in `md1_power_off_hw()` behind `allow_md1_release` | **Measured** stock behavior / implemented behind `allow_md1_release` |

#### Populated HS2 runtime fields (`mtk_md1_parse_lk_layout_buf()` + `mtk_md1_apply_dt_and_gen97_defaults()`)

| HS2 field / Feature | Value / Rule | Provenance & Classification |
|---|---|---|
| `FT_BOOT_INFO` (`booting_start_id`, `boot_attributes`) | `booting_start_id = 0x0` (`NORMAL_BOOT_ID`), `boot_attributes = 0x2` (`BIT(1)` Phone) | `/chosen/atag,boot` (`16 B`: `{0x10, 0x41000802, bootmode=0, boottype=2}`) [**Measured**] + `ccci_modem.c:1294-1371,1803-1814` (`mdlg_mode=0`, `mdwait_time=0`, Phone `BIT(1)`) [**Inferred**] |
| `FT_MD_MEM_AP_VIEW_INF` (`bank0_ap_phy`, `bank0_size`) | `0xd0000000`, `0x1d300000` | LK tags `"md_bank0_base"`, `"hdr_count"`, `"hdr_tbl_inf"` (`24 B` `struct _modem_info` `md_id=0`, `ccci_util_lib_fo.c:103-111,678-707`) [**Measured**] |
| `FT_MD_IMAGE_START_MEM` (`md_img_md_phy`, `md_img_size`) | `0xd0000000`, `0x01fdce9c` | LK tag `"md1_chk"` (`CHECK_HEADER` v6, `+0xb0 md_img_size`; fallback `"md1img"`) + `"md_bank0_base"` (`ccci_modem.c:771,2032`, `ccci_md_all.ko:0x7e78`) [**Measured**] |
| `FT_MISC_SBP_ID` (`sbp_code`, `wm_id`) & `FT_MISC_C2K` (`c2k_flags`) | `sbp_code = 0x0`, `wm_id = 0x7d`, `c2k_flags = 0x4` (`BIT(2)`) | `"md1_chk"` `image_type = 14` (`NLWCG`) -> `ccci_util_lib.ko` `.rodata+0x4808` `md_img_capability_map[14] = 0x7d` [**Measured**]; pre-userspace `sbp_code=0`, `wm_id=0x7d`, `c2k_flags=(cap & BIT(2))` (`ccci_modem.c:1974,2019-2020`, `ccci_md_all.ko:0x7cec,0x7e0c`) [**Inferred**] |
| `FT_MD_MTEE_SMEM_EN` (`mtee_enabled`) | Uses LK `"mtee_support"` if present, else `0` when NC SMEM present | `ccci_util_lib_fo.c:398,649-653` ([**Measured**] if tag present / [**Inferred**] Gen97 `0` default when tag absent) |
| `c_smem_layout` & Gen97 `2 MiB` CCB split (`FT_CCB_SMEM`, `FT_DHL_RAW_SMEM`, `FT_MULTI_MD_MPU`, `FT_MD_CONSYS_SMEM`, `FT_MD_USIP_SMEM`, `FT_NVRAM_CACHE_SMEM`) | `bank4_c`: `0x8a000000 -> 0x48000000`, size `0x02960000`; `CCB_DHL`/`MD_MONITOR`/`META`: `0x48900000 + 0x200000`; `RAW_DHL`/`RAW_MDM`: `0x48b00000 + 0x1e00000`; `MD_CONSYS` (`0x180000`), `NVRAM_CACHE` (`0x700000`), `USIP` (`0x60000`) | LK `"c_smem_layout"` (`40 B` entries), `"md1_smem_cahce_offset"` (`0x08000000`; `0x08000000` fallback [**Inferred**]), `"ccb_info"` (`0x8a900000+0x2000000`), fallback `"md1_bank4_cache_layout"` (`24 B`), `CCB_CACHE_MIN_SIZE = 0x200000` (`ccci_modem.c:575-607`, `ccci_md_all.ko:0x5730..0x57c4`) [**Measured**] |
| `FT_LWA_SMEM` (`fid=25`) | Disabled (`NOT_SUPPORT`) in `mtk_md1_prepare_hs2_cfg()` when `SMEM_USER_RAW_LWA` (`0x0b`) is absent and MD reports `OPTIONAL_SUPPORT` | Live `nc_smem_layout` omits `0x0b` (`21:24:42` run `smem_mask` bit `11`, HS1 `feat[25]=0x03`) [**Measured**] |
| Missing/unverified LK or DT dependencies | Keep `has_*` disabled and return `-ENODATA` | Guarded in `mtk_md1_parse_lk_layout_buf()` / `mtk_md1_apply_dt_and_gen97_defaults()` (never guessed) |

#### Read-only `SMEM_USER_CCISM_MCU` (`0x13`) Q0 dequeue & next-run conditions

- **Verified Gen97 Q0 geometry ([`mtk-ccci-hs.h`](../../drivers/soc/mediatek/mtk-ccci-hs.h), [**Measured** in `ccci_ccif.ko` `md_ccif_ring_buf_init` `0x3644..0x37b0`, `.rodata` `0x3284`/`0x32c4`, and MiCode `ccci_ringbuf.c:135-409`]):** Q0 starts at offset `0` inside `SMEM_USER_CCISM_MCU` (`0x13`, total SMEM `0xb4400`), spanning `MTK_CCIF_GEN97_Q0_TOTAL_SIZE = 0x34028` (`40 B` control/header/footer + `0x14000` RX + `0x20000` TX). Header `{0xEE0000EE, 0xEE0000EE}` sits at `+0x00`, `rx_control` (`read`/`write`/`length`) at `+0x08..+0x13`, `tx_control` at `+0x14..+0x1f`, RX circular payload buffer at `+0x20..+0x1401f`, and footer `{0xFF0000FF, 0xFF0000FF}` at `+0x34020`. Packets wrap modulo `rx_len` with `{0xAABBAABB, pkt_len}`, `pkt_len >= 16`, 8-byte aligned record `((pkt_len + 16 + 7) & ~7)`, and footer `{0xCCDDEEFF, 0xCCDDEEFF}`.
- **Read-only driver wiring (`mtk_ccci_q0_ringbuf_inspect()` / `mtk_ccci_q0_ringbuf_dequeue_ro()` / `mtk_md1_ccif_wait_ctrl_msg()`):** Dequeues strictly read-only using a driver-local cursor (`ctx->ccism_q0_rx_cursor`) without writing to SMEM `0x13`.
- **Conditions for next single live attempt (requires explicit owner go):**
  1. Clean post-reboot state free of `#81` `camsv` crash taint; single `allow_md1_release=1` `insmod` + `rmmod` cycle with rollback image preserved and pre-load `boot_id`/journal checkpoint saved.
  2. Observe `dmesg` `LK+DT layout:` + HS2 TX confirmation + Q0 `0x13` dequeue result (`[Inferred]`/`[Unknown]` whether LK pre-initialized Q0 header `0xEE0000EE` in `0x13`, or whether AP `md_ccif_ring_buf_init()` write setup before `LET_MD_GO` / HS2 is required before MD1 emits HS3).

### 8. Controlled Live Retry (`7652b1504`, `2026-12-17`) & `wait_ctrl_msg` Exception Fix

- **Measured live outcome (`7.3.8-gbaaaa3604772`, `boot_id=09d16dfd-b654-479d-89b9-769a9bc49c02`, `23:36:55..23:37:00`):**
  - `LK+DT layout:` populated all required HS2 fields (`bank0=(1,0xd0000000,0x1d300000)`, `bank4_c=(1,0x8a000000->0x48000000,0x2960000)`, `md_img=(1,0xd0000000,0x1fdce9c)`, `boot_id=(1,0x0,attr=0x2)`, `sbp=(1,0x0,wm=0x7d)`, `c2k=(1,0x4)`, `mtee=(1,0)`).
  - **HS1** arrived and parsed (`HS1 match=1 parsed=1`, `data0=0xffffffff seq=0 feat_q=1`, `"ICCC"` header); **HS2** built and sent (`hs2_sent=1`).
  - **HS3** did not complete (`hs3=0`, `hs_rc=-74` `-EBADMSG`, `probe` returned `-74` after `5,012,623 usecs`): `CCISM Q0 (0x13) read-only dequeue rc=-74 cursor=0xffffffff irq0=1 wdt=0` proved LK does **not** pre-initialize `0x13` Q0 (`0xEE0000EE`), and MD1 fired `MTK_CCIF_D2H_EX_INIT` (`irq=(1,1)`, `rchnum=0x00018000` `BIT(15) | BIT(16)`, `ex=1`). Clean teardown (`MTCMOS OFF`, `flight_mode(1)`, `rmmod` exit `0`).
- **Defect fixed (not re-run in this package):** Updated `mtk_md1_ccif_wait_ctrl_msg()` in `drivers/soc/mediatek/mtk-md1-boot.c` to wake and abort immediately (`-EPROTO`, logging `rchnum` and `q0_hdr`) via `mtk_md1_read_irq_snapshot()` when `CCIF_EX_CH_MASK` is raised on `irq1`, and logged `(sram=%u smem=%u)` in `release_md1_and_verify_hs1()`.
- **Exact next measurement:** Implement AP-side `md_ccif_ring_buf_init()` write setup for `SMEM_USER_CCISM_MCU` (`0x13`) Q0..Q7 before `LET_MD_GO`/`HS2` plus read-only `SMEM_USER_RAW_MDCCCI_DBG` (`0x0c`) dump on `D2H_EX_INIT`, then run one controlled `allow_md1_release=1` cycle to measure HS3 completion (`MTK_CCCI_CTRL_HS3_READY`) vs `CCCI_FS` (`14/15` Q4) activity.

### 9. CCISM `Q0..Q15` Ring Init, Debug SMEM Dump & Live Q1 `CCCI_RPC_RX` Measurement (`87c6039f7`, `2026-12-17`)

- **GPL reference corrections over §8 (`MiCode/Xiaomi_Kernel_OpenSource` `beryl-u-oss` `68abb843`):**
  - `ccci_hif_ccif.h:18` defines `QUEUE_NUM = 16` (`Q0..Q15`, not `Q0..Q7`); `ccci_hif_ccif.c:186-207,1653-1820` initializes all 16 queues in both `0x13` (`SMEM_USER_CCISM_MCU`, `0xb4280 = 737,920 B <= 0xb4400`, incl. `Q8` `8K/8K`) and `0x14` (`SMEM_USER_CCISM_MCU_EXP`, `0x1e280 = 123,520 B <= 0x1e400`, `Q0..Q2, Q6`).
  - `0x0c` (`SMEM_USER_RAW_MDCCCI_DBG`) carries `CCCI_SMEM_OFFSET_SEQERR` (`+0x34`, `ccci_common_config.h:29`, `modem_sys1.c:174-175`) and raw CCCI debug breadcrumbs (`"CCCIEDBG"`), whereas `struct ex_overview_t` v5 (`mdee_dumper_v5.c:417,688-740`, `mdee_dumper_v5.h:85-100`) lives in `0x0d` (`SMEM_USER_RAW_MDSS_DBG`). All three (`0x0c`, `0x0d`, `0x0e`) lack `SMF_NCLR_FIRST` (`ccci_modem.c:62-77,289-319`) and are cleared before release.
- **Measured live outcome (`7.3.8-gbaaaa3604772`, `boot_id=09d16dfd-b654-479d-89b9-769a9bc49c02`, `23:58:18..23:58:23`):**
  - Initialized `0x13` (`737920/738304 B`) and `0x14` (`123520/123904 B`) `Q0..Q15`, cleared `0x0c`/`0x0d`/`0x0e`, completed HS1 (`feat_q=1`) and HS2 (`sram=172`, `smem=848`).
  - **No modem exception (`ex=0`, `wdt_irq=0`, `irq=(2,0)`):** `0x0c` logged `"CCCIEDBG"` (`seqerr=0`, `nz=11`) and `0x0d` logged `"HS20"` at `+0x284c` (`nz=108`, `v5=0`), proving MD1 accepted HS2.
  - **HS3 timeout (`-110` at `fsm=5`, `boot1=0x53320000`, `rchnum=0x00008002`):** MD1 raised `BIT(1)` (`Q1`) and queued a `56 B` packet in `CCISM_0x13 Q1` (`off=0x34028`, `rx=(r=0 w=72 len=0x14000)`): `rx_head (len=56): 00000000 00000038 80000020 00000000` (`channel=32=CCCI_RPC_RX`, `ccci_core.h:342`). Teardown and reverse `rmmod` exited `0`.
- **Exact next measurement (`#96` remains OPEN):** Decode the full Q1 `CCCI_RPC_RX` (`ch=32`) payload beyond the 16 B `ccci_header` and implement the boot-time `CCCI_RPC` responder (`CCCI_RPC_TX` ch=33 on Q1, plus `CCCI_FS` Q4 if requested) before running one live `allow_md1_release=1` cycle to reach `MTK_CCCI_CTRL_HS3_READY`.

### 10. Bounded Q1 `CCCI_RPC` Responder & Live Q1→Q4 (`CCCI_FS_RX`) Measurement (`2026-12-18`)

- **GPL-derived Q1 responder (`MiCode/Xiaomi_Kernel_OpenSource` `beryl-u-oss` `68abb843`):** Implemented AP Q1 (`0x34028`, `rx=80 KiB`, `tx=40 KiB`) ring dequeue/enqueue (`eccci/hif/ccci_hif_ccif.c:186-207,1131-1155,1465-1532,1653-1820`, `ccci_ringbuf.c:133-395`) and `CCCI_RPC` (`ch=32->33`) request/reply codecs (`eccci/port/port_rpc.h:11-227`, `port_rpc.c:49-378,588-1315`) in `mtk-ccci-hs.[ch]`, plus live DT/GPIO/SIM-EINT/TRNG callbacks (unverified/userspace ops fail with `-EOPNOTSUPP`; TRNG outputs redacted) and read-only Q4 (`CCCI_FS_RX`, `ch=14`) peek in `mtk-md1-boot.c`.
- **Host validation (`7.3.8-gbaaaa3604772`):** `checkpatch.pl` `0 errors, 0 warnings`; full suite `101/101` passed (`17.825 s`); `mtk-ccci-hs.ko` (`8d4bad2f...fbf33`) and `mtk-md1-boot.ko` (`3daea6d2...7f50ba`) built with `LLVM=1 W=1` (`0` compiler warnings, matching `vermagic`).
- **Measured live outcome (ONE cycle, `2026-12-18 00:33:37..00:33:42`, `boot_id=09d16dfd-b654-479d-89b9-769a9bc49c02`):**
  - HS1 (`feat_q=1`) + HS2 (`"HS20"`, `ex=0`) accepted; **all 26 `Q1` `CCCI_RPC_RX` (`ch=32`, `seq=0..25`, `assert=1`) requests decoded and answered on `Q1` (`ch=33`) (`rpc=26`, `rpc_unhandled=0`)**: 8 `op=0x4002` (`GPIO_SIM{1,2}_{HOT_PLUG,SIO,SCLK,SRST}`) and 18 `op=0x4005` (`MD1_SIM{1..4}_HOT_PLUG_EINT` and `MD1_PMIC{1,2}_EINT` x3 each).
  - MD1 then raised `H2D_RINGQ4` (`irq=(28,0)`, `rchnum=0x00008012`) and queued an `80 B` packet in `CCISM_0x13` **Q4** (`off=0x7c0a0`, `rx=(r=0 w=96 len=0x5000)`): `rx_head: 00000000 00000050 8000000e 00000000` (`ch=14 = CCCI_FS_RX`, `eccci/port/port_cfg.c:22,111,368`), `fs_op=0x00001001`, blocking HS3 (`-110` at `fsm=5`, `boot1=0x53320000`). Teardown and reverse `rmmod` exited `0`.
- **Exact next measurement (`#96` remains OPEN):** Decode the full 80-byte Q4 `CCCI_FS_RX` (`fs_op=0x00001001`) request and add bounded `CCCI_FS` (`Q4` `ch=14->15`) handling before the next controlled live cycle to reach `MTK_CCCI_CTRL_HS3_READY`.

### 11. Bounded Q4 `CCCI_FS` Responder & Live `op=0x1001→0x100e` Measurement (`2026-12-18`)

- **GPL/AOSP-derived Q4 responder:** Implemented Q4 (`CCCI_FS_RX=14 -> CCCI_FS_TX=15`, `H2D_RINGQ4=4`, `DATA_FSD_Q=4` per `MiCode` `beryl-u-oss` `eccci/port/port_cfg.c:22,111,368` and `eccci/hif/ccci_hif_ccif.c:186-207,1131-1155,1699-1702`) codec & path policy (`eemcs_fs_ut.c:55-290,561-585,826-947,1149-1389`; `ccci_fsd.{c,h}`: `48-53,284-289`) in `mtk-ccci-hs.[ch]` and `mtk-md1-boot.c`. Only non-identifying read-only roots (`T:` `/vendor/etc/mdota`, `W:` `/vendor/firmware` minus sensitive tokens) may open read-only via `filp_open(..., O_RDONLY | O_NOFOLLOW, 0)`; write/erase/NVRAM/NVDATA/NVCFG/protect/traversal requests answer with `FS_ACCESS_DENIED (-16)` / `FS_READ_ONLY_ERROR (-45)` (logging only `op` and `status`, never path or data), and unverified ops return `-EOPNOTSUPP`.
- **Host validation (`7.3.8-gbaaaa3604772`):** `checkpatch.pl` `0 errors, 0 warnings`; full suite `104/104` passed (`18.241 s`); `mtk-ccci-hs.ko` (`e8820185...337041`) and `mtk-md1-boot.ko` (`a6c265f7...2089176`) built with `LLVM=1 W=1` (`0` compiler warnings, matching `vermagic`).
- **Measured live outcome (ONE cycle, `2026-12-18 00:02:46..00:02:47 UTC`, `boot_id=09d16dfd-b654-479d-89b9-769a9bc49c02`):**
  - `HS1` + `HS2` (`"HS20"`, `ex=0`) + all `26` `Q1` `CCCI_RPC` replies (`rpc=26`, `rpc_unhandled=0`) succeeded.
  - **`Q4` `op=0x1001` (`OPEN`):** Answered on `Q4` (`ch=15`, `status=-16 policy-denied`, `fs=1 fs_denied=1`) without exposing paths or NVRAM/NVDATA contents.
  - **`Q4` `op=0x100e` (`GETDISKINFO`, blocker):** MD1 accepted the `0x1001` reply and `~100 us` later sent `op=0x100e` (`MTK_CCCI_FS_OP_GETDISKINFO`), where `mtk_md1_dispatch_fs_req` returned `-95` (`-EOPNOTSUPP`, `fsm=3 WAIT_HS3`, `boot1=0x53320000`, `irq=(29,0)`, `rchnum=0x00008012`, `ex=0`). Clean MTCMOS OFF and reverse `rmmod`.
- **Exact next measurement (`#96` remains OPEN):** Implement bounded `MTK_CCCI_FS_OP_GETDISKINFO` (`0x100e`, `ccci_fsd.c:3943-3954`) handling with host unit/integration tests before the next single `allow_md1_release=1` cycle to advance toward `MTK_CCCI_CTRL_HS3_READY`.

### 12. Bounded `MTK_CCCI_FS_OP_GETDISKINFO` (`0x100e`) & Live `0x100e→0x1010→0x1001` Measurement (`2026-12-18`)

- **GPL/AOSP `0x100e` derivation (`ccci_fsd.h:179-182,256,387-407`, `ccci_fsd.c:2835-2856,3943-3954`):** Added `mtk_ccci_fs_classify_disk_name()`, `mtk_ccci_fs_encode_disk_info()` (`84 B` `FS_DiskInfo` wire layout, `120 B` reply with `RetVal` + `FS_DiskInfo`), `MTK_CCCI_FS_OP_GETDISKINFO` dispatch in `mtk_md1_dispatch_fs_req()`, and `mtk_md1_fs_get_disk_info()` (`kern_path` + `vfs_statfs`). Only non-identifying RO roots `T:` (`/vendor/etc/mdota`) and `W:` (`/vendor/firmware`) report aggregate size-class geometry (`BytesPerSector=512`, `SectorsPerCluster`, 256-cluster quantized `TotalClusters`/`FreeClusters`, `WriteProtect=1`, `Label=0`, `SerialNumber=0`); sensitive drives (`Z:/X:/Y:/V:/U:/S:`) return `FS_ACCESS_DENIED (-16)` and unrecognized drives return `FS_DRIVE_NOT_FOUND (-4)` with 84 zero bytes and op/status-only logging.
- **Host validation (`7.3.8-gbaaaa3604772`):** `checkpatch.pl` `0 errors, 0 warnings`; full suite `105/105` passed (`18.443 s`); `mtk-ccci-hs.ko` (`6fdba635...989d1`) and `mtk-md1-boot.ko` (`25f852e1...501a`) built with `LLVM=1 W=1` (`0` compiler warnings, matching `vermagic`).
- **Measured live outcome (ONE cycle, `2026-12-18 00:26:46..00:26:52 UTC`, `boot_id=09d16dfd-b654-479d-89b9-769a9bc49c02`):**
  - `HS1` + `HS2` + `26` `Q1` `CCCI_RPC` (`rpc_unhandled=0`) + `4` `Q4` `CCCI_FS` (`fs=4`, `fs_denied=3`, `fs_unhandled=0`): `0x1001` (`-16`) -> **`0x100e` (`GETDISKINFO`, `-16`)** -> `0x1010` (`GETATTRIBUTES`, `-12`) -> `0x1001` (`-16`).
  - MD1 accepted `0x100e` without error or exception (`ex=0`, `0x0d nz=907 v5=0`), then remained quiet for `4.71 s` until `MD1_HS1_WAIT_MS` (`5000 ms`) expired (`hs_rc=-110 fsm=5 fail=2`, `irq=(31,0)`, `boot0=0x5443000c`, `boot1=0x53320000`, `hs3=0`). Clean MTCMOS OFF and reverse `rmmod`.
- **Exact next measurement (`#96` remains OPEN):** Add path-classified `0x1010` (`GETATTRIBUTES`) handling for `T:`/`W:` vs sensitive drives and align the HS3 wait timeout with `MTK_CCCI_BOOT_TIMEOUT_MS` (`30000 ms`) + `FS_IN`/`FS_OUT` events before the next single `allow_md1_release=1` cycle.

### 13. Path-Classified `GETATTRIBUTES` (`0x1010`), `30000 ms` Boot Timeout Alignment & Live `nvram_drval_fat.c:1104` Verdict (`2026-12-18`)

- **GPL/AOSP `0x1010` & boot-timeout derivation:**
  - `StyxProject/vendor_mediatek_opensource` `external/ccci_fsd/ccci_fsd.h:156-162,258` and `ccci_fsd.c:123-177,2021-2064,3964-3972`: `FS_CCCI_OP_GETATTRIBUTES` (`0x1010`) receives `[FileName]` (UTF-16LE) and replies `[RetVal (4 B)]` (`FS_AttrReconv()` bitmask: `MTK_CCCI_FS_ATTR_READ_ONLY = 0x01`, `MTK_CCCI_FS_ATTR_DIR = 0x10`, or negative `FS_*` error). Implemented `mtk_ccci_fs_attr_from_mode()`, `mtk_ccci_fs_classify_wpath_ex()`, `mtk_ccci_fs_classify_disk_name_ex()` in `drivers/soc/mediatek/mtk-ccci-hs.[ch]`, and `mtk_md1_fs_get_attributes()` (`kern_path(..., 0, ...)` without symlink following) + `MTK_CCCI_FS_OP_GETATTRIBUTES` dispatch in `drivers/soc/mediatek/mtk-md1-boot.c` (same path classification as `OPEN`, never `FS_UNSUPPORTED_FUNC`).
  - `MiCode/Xiaomi_Kernel_OpenSource` (`beryl-u-oss`, `68abb843`) `drivers/misc/mediatek/eccci/fsm/ccci_fsm_internal.h:156` and `ccci_fsm.c:380,432-437,789-795`: aligned `.boot_timeout_ms` in `release_md1_and_verify_hs1()` with `MTK_CCCI_BOOT_TIMEOUT_MS` (`30000 ms`), wired `MTK_CCCI_FSM_EV_FS_IN`/`EV_FS_OUT` in `mtk_md1_run_hs_sequence()`, raised `MD1_HS_MAX_CTRL_MSGS` (`256`) / `MD1_FS_MAX_DENIED_PKTS` (`64`), and logged every Q4 FS op in order (`op`, `status`, `reply_len`, and static `class=` label only — never path text or file contents).
- **Host validation (`7.3.8-gbaaaa3604772`):** `checkpatch.pl` `0 errors, 0 warnings`; full suite `106/106` passed (`18.286 s`); `mtk-ccci-hs.ko` (`f635ee70...a5686d`) and `mtk-md1-boot.ko` (`b82f3c1a...eb60c53`) built with `LLVM=1 W=1 -j2` (`0` compiler warnings, matching `vermagic=7.3.8-gbaaaa3604772 SMP preempt mod_unload aarch64`).
- **Measured live outcome (ONE cycle, `2026-12-18 00:44:57..00:45:03 UTC`, `boot_id=09d16dfd-b654-479d-89b9-769a9bc49c02`):**
  - `HS1` + `HS2` (`sram=172 smem=848`) + all `26` `Q1` `CCCI_RPC_RX` (`rpc_unhandled=0`) succeeded.
  - **Ordered `Q4` `CCCI_FS` sequence (`fs=4`, `fs_denied=4`, `fs_unhandled=0`, `fs_pol_stop=0`):**
    1. `[14792.000068]` `seq=0` `op=0x1001` (`OPEN`) `status=-16` (`FS_ACCESS_DENIED`) `reply_len=32` `class=sensitive:protect-f` (`X:`)
    2. `[14792.000737]` `seq=1` `op=0x100e` (`GETDISKINFO`) `status=-16` (`FS_ACCESS_DENIED`) `reply_len=120` `class=sensitive:nvdata` (`Z:`)
    3. `[14792.001367]` `seq=2` `op=0x1010` (`GETATTRIBUTES`) `status=-16` (`FS_ACCESS_DENIED`) `reply_len=32` `class=sensitive:nvdata` (`Z:`)
    4. `[14792.001991]` `seq=3` `op=0x1001` (`OPEN`) `status=-16` (`FS_ACCESS_DENIED`) `reply_len=32` `class=sensitive:nvdata` (`Z:`)
  - **Final state (`~5.00 s` after Q4 #4, `probe` `-71` `-EPROTO` in `5,282,207 usecs`, `hs3=0`):** Within the aligned `30000 ms` wait (`[14797.000256]`), MD1 raised `CCIF_EX` (`rchnum=0x00018012`, `irq=(31,1)`, `boot0=0x5443000c`, `boot1=0x53320000`, `fsm=3`) and logged `MDSS EX_OVERVIEW v5`: `core=MCU ex_type=0x50 code=(0xfffffff0,0x00000a83,0x00000000) lr=0x9125de28 line=1104 file=mcu/service/nvram/src/nvram_drval_fat.c` (`0xfffffff0 == -16 == FS_ACCESS_DENIED`). Clean MTCMOS OFF and reverse `rmmod` (`exit 0`).
- **Required next request class & owner decision (`#96` remains OPEN):** `MOLY.NR15.R3.MP.V207` **requires** **`sensitive:nvdata` (`Z:`)** (and probes **`sensitive:protect-f` (`X:`)** first via `0x1001` `OPEN`) to reach `HS3`, asserting in `nvram_drval_fat.c:1104` when `Z:` (`0x100e`/`0x1010`/`0x1001`) returns `-16`. No workaround or fabrication is added; owner decision is required on how authorized on-device `nvdata`/`protect_f` access (e.g. userspace `ccci_fsd` / scoped device policy) should be provided before the next cycle.

### 14. Owner Decision Brief: NVRAM/NVDATA Requirement for HS3 (`2026-12-18`)

> **Status (`2026-12-18`):** **Option (a) implemented, inert (`fs_scratch_roots=0` default, zero live load/run executed), awaiting the owner decision.** Code is prepared behind `fs_scratch_roots=0` so it can run immediately after an explicit owner `YES`; nothing in the Option (a) patch touched hardware, loaded modules, or opened any real partition.
>
> **Original brief scope:** Research-only decision brief starting from commit `3af5c0bc99f1cd9d1fd4658b3d02f1c4a6e18c28` on `main`. Zero live modem runs, zero reboots, and zero reads of device `nvram`/`nvdata`/`nvcfg`/`protect*`, `md1img`, `/dev/mem`, or EMI-MPU state. Issue `#96` remains **OPEN**.

Evidence sources cited below:
- **Live & repo [Measured]:** already-logged `#96` cycle (`2026-12-18 00:44:57..00:45:03 UTC`, `MODEM-GPS-NFC.md:633-641`), `drivers/soc/mediatek/mtk-ccci-hs.[ch]`, and `drivers/soc/mediatek/mtk-md1-boot.c`.
- **Open-source kernel [GPL-2.0]:** `MiCode/Xiaomi_Kernel_OpenSource` (`beryl-u-oss`, commit `68abb8434dd5635733d04d015fa36fc6a6286fc0`) `drivers/misc/mediatek/eccci/` and `Comsecuris/mtk-baseband-sanctuary` (`mtk_kernel_sources/eemcs/eemcs_fs_ut.c`).
- **Open-source userspace [Apache-2.0]:** `StyxProject/vendor_mediatek_opensource` (branch `S`, commit `68be90c0f9d84aa8c6892e5243b09cef2f431f6c`) `external/{ccci_fsd,ccci_mdinit_src,libnvram,libnvram_ext,nvram}`.

#### 14.1 What MD1 Needs Under `Z:` and `X:` to Leave NVRAM Init

- **Drive-root mapping (`[Measured]` in open-source `ccci_fsd`):**
  - `external/ccci_fsd/ccci_fsd.h:33-37,51,53-60,333-335` and `ccci_fsd.c:48,52-53` map MD1 drive prefixes to AP directories:
    - `Z:` (`MD_ROOT_DIR`) -> `/mnt/vendor/nvdata/md` (`FS_ROOT_DIR_MD1`, `FsRootDir_MD1[0]`)
    - `X:` (`MD_ROOT_DIR1`) -> `/mnt/vendor/protect_f/md` (`FS_ROOT_DIR1_MD1`, `FsRootDir_MD1[1]`)
    - `Y:` (`MD_ROOT_DIR2`) -> `/mnt/vendor/protect_s/md` (`FS_ROOT_DIR2_MD1`, `FsRootDir_MD1[2]`)
    - `V:` (`MD_ROOT_DIR3`) -> `/mnt/vendor/nvdata/md_cmn` (`FS_ROOT_COMMON`)
    - `U:` (`MD_ROOT_DIR4`) -> `/data/vendor/mdlpm` (`FS_ROOT_MDLPM`)
    - `S:` (`MD_ROOT_DIR6`) -> `/mnt/vendor/nvcfg` (`FS_ROOT_DIR4_MD1`)
    - Read-only non-sensitive roots: `W:` (`/vendor/firmware`, `ccci_fsd.h:333-335`) and `T:` (`/vendor/etc/mdota`, `ccci_fsd.h:36,59`).
  - Before entering its Q4 loop, `ccci_fsd` `FS_Init(0)` (`ccci_fsd.c:3180-3235`) ensures `/mnt/vendor/nvdata`, `/mnt/vendor/nvdata/md_cmn`, `/mnt/vendor/nvdata/md` (`Z:`), `/mnt/vendor/protect_f/md` (`X:`), and `/mnt/vendor/protect_s/md` (`Y:`) exist via `mkdir(..., 0770)` (`external/ccci_mdinit_src/init.cccimdinit.rc:6` also creates `/mnt/vendor/nvdata/md 0770 root system`).
  - `MiCode` `eccci/fsm/ccci_fsm.c:380-468,789-795`, `ccci_fsm_internal.h:156`, and `eccci/port/port_proxy.c:118-119,208-216,491-501,1199-1210` establish that MD1 runs `CCCI_FS` (`Q4`, `ch=14/15`) during `BOOT_WAITING_FOR_HS2` (`BOOT_TIMEOUT = 30000 ms`, paused by `CCCI_EVENT_FS_IN`/`FS_OUT`) **before** emitting `CCCI_EVENT_HS2` (`HS3` / `MD_NORMAL_BOOT`).
- **Already-logged live Q4 op sequence (`[Measured]`, `MODEM-GPS-NFC.md:635-640`):**
  1. `seq=0` (`[14792.000068]`): `op=0x1001` (`OPEN`), `req_len=80` (`24 B` FS header + `48 B` UTF-16LE `FileName` TLV + `8 B` `Flag` TLV = `21–22` UTF-16LE code units incl. NUL), `class=sensitive:protect-f` (`X:`) -> replied `-16` (`FS_ACCESS_DENIED`). MD1 did **not** assert; `+669 µs` later it issued `seq=1`.
  2. `seq=1` (`[14792.000737]`): `op=0x100e` (`GETDISKINFO`), `req_len=44`, `class=sensitive:nvdata` (`Z:`) -> replied `-16` + `84` zero bytes (`120 B`). Note `ccci_fsd.c:2835-2856,3943-3954` always runs `statfs(FsRootDir[0])` (`Z:`), setting `BytesPerSector=512`, `SectorsPerCluster=f_bsize/512`, `TotalClusters=f_blocks`, and hardcoded `FreeClusters=512`.
  3. `seq=2` (`[14792.001367]`): `op=0x1010` (`GETATTRIBUTES`), `req_len=68` (`24 B` hdr + `44 B` `FileName` TLV = `19–20` UTF-16LE code units incl. NUL), `class=sensitive:nvdata` (`Z:`) -> replied `-16`.
  4. `seq=3` (`[14792.001991]`): `op=0x1001` (`OPEN`), `req_len=56` (`24 B` hdr + `24 B` `FileName` TLV + `8 B` `Flag` TLV = `9–10` UTF-16LE code units incl. NUL), `class=sensitive:nvdata` (`Z:`) -> replied `-16`.
  - `+5.00 s` later (`[14797.000256]`), MD1 raised `CCIF_EX` (`rchnum=0x00018012`, `boot0=0x5443000c`, `boot1=0x53320000`, `fsm=3` `WAIT_HS3`) with `MDSS EX_OVERVIEW v5`: `core=MCU ex_type=0x50 code=(0xfffffff0,0x00000a83,0x00000000) line=1104 file=mcu/service/nvram/src/nvram_drval_fat.c` (`0xfffffff0 == -16 == FS_ACCESS_DENIED`, `ccci_fsd.h:87`).
- **Folder/file classes & Q4 op set (`[Measured]` in open-source `ccci_fsd` / `libnvram`):**
  - **MD1 folder classes under `Z:` (`/mnt/vendor/nvdata/md/NVRAM/`):** `external/libnvram_ext/libnvram.cpp:75-81` and `external/libnvram/libfile_op/libfile_op.c:84-88,1617-1622,2274-2279,2906-2911` list: `CALIBRAT` (RF calibration), `NVD_IMEI` (IMEI/barcode, `PREFIX_IMEI "MP0B_"` / `PREFIX_BARCODE "MP09_"` at `libnvram_ext.cpp:41-42`), `IMPORTNT` (e.g. `MP0D_000` at `libnvram_ext.cpp:109`, `libfile_op.c:118`), `NVD_DATA`, `NVD_CORE`, `BACKUP`, and `INFO_FILE` (mapped in `libfile_op.c:4341-4515` to restore classes `MDBOOT`, `MDCLN`, `MDIMP`, `MDCOR`, `MDDATA`).
  - **Read vs. create/write ops in `ccci_fsd` (`ccci_fsd.h:166-177,241-286`, `ccci_fsd.c:782-1550,1880-3179,3724-4187`, `eemcs_fs_ut.c:256-293,1149-1450`):**
    - *Probe/query/read ops:* `GETDISKINFO` (`0x100e`), `GETATTRIBUTES` (`0x1010`), `OPEN` (`0x1001` with `FS_READ_ONLY=0x100` or `FS_OPEN_DIR=0x800`), `OPENHINT` (`0x1011`), `GETFILESIZE` (`0x1009`), `SEEK` (`0x1002`), `READ` (`0x1003`), `CLOSE` (`0x1005`), `CLOSEALL` (`0x1006`), `FINDFIRST`/`FINDNEXT`/`FINDCLOSE` (`0x1012..0x1014`), `GETFOLDERSIZE` (`0x100A`), `COUNT` (`0x100D`), `GETDRIVE` (`0x101A`, returns `'Z'` at `2816-2819`), `GETCLUSTERSIZE` (`0x101B`), `GETFILEDETAIL` (`0x1025`), `CMPT_READ` (`0x1022`, `nvram_fs_para_cmpt_t` `ccci_fsd.h:426-437`, `ccci_fsd.c:2905-3045`).
    - *Create/write/mutate/restore ops:* `CREATEDIR` (`0x1007`), `REMOVEDIR` (`0x1008`), `OPEN` (`0x1001` with `FS_READ_WRITE=0x0` -> `O_RDWR`, `FS_CREATE=0x10000` -> `O_CREAT|O_RDWR`, `FS_CREATE_ALWAYS=0x20000` -> `O_CREAT|O_RDWR|O_TRUNC`, `FS_COMMITTED=0x01000000` -> `fsync()` on `CLOSE` at `ccci_fsd.c:834-844,1114-1125`), `WRITE` (`0x1004`), `CMPT_WRITE` (`0x1024`, `nvram_fs_para_cmptw_t` `ccci_fsd.h:439-451`, `ccci_fsd.c:3048-3154`), `RENAME` (`0x100B`), `MOVE` (`0x100C`), `DELETE` (`0x100F`), `XDELETE` (`0x1018`), `RESTORE` (`0x1021` -> `NVM_RestoreFromBinRegion_OneFile` at `ccci_fsd.c:2862-2901`), plus `LOCKFAT`/`UNLOCKALL`/`CLEARDISKFLAG`/`SETDISKFLAG` (`0x1015,0x1016,0x1019,0x101C`, no-ops returning `0` or `1` at `4025-4097`).
- **Inferred vs. Unknown:**
  - **`[Inferred]`** `X:` (`protect_f`, `seq=0`) returning `-16` did not stop MD1 immediately, whereas `Z:` (`nvdata`, `seq=1..3`) returning `-16` stopped MD1 inside `nvram_drval_fat.c:1104`. `ccci_fsd.c:834-837` also opens any `OPEN` lacking `FS_READ_ONLY` with `O_RDWR`, and `nvram` init on FAT/FS normally verifies or initializes `Z:` files (read/write, not strictly read-only).
  - **`[Unknown]`** Exact filenames/subpaths and `Flag` bitmasks in `Q4 FS[1,3,4]` (redacted by design), whether `X:` is retried or required later in boot/runtime once `Z:` succeeds, what exact ops/files MD1 (`MOLY.NR15.R3.MP.V207`) requests after `Q4 FS[4]`, and the meaning of `code[1] = 0x00000a83` inside proprietary `mcu/service/nvram/src/nvram_drval_fat.c`.

#### 14.2 Does GPL Define an MD1 Self-Creation Default Path When `Z:`/`X:` Is Empty?

- **`[Measured]` What the open-source AP stack does:**
  1. `ccci_fsd` `FS_Init(0)` (`ccci_fsd.c:3180-3235`) creates only empty root directories (`/mnt/vendor/nvdata`, `md_cmn`, `md`, `protect_f/md`, `protect_s/md`); it creates **no** NVRAM files. (If `/mnt/vendor/nvdata` or `/mnt/vendor/nvdata/md` is absent when `FS_CCCI_Open` fails, `CCCI_Dump_FS_Path` at `ccci_fsd.c:733-780` deliberately crashes the daemon via NULL dereference.)
  2. AP-side `NVM_ResetFileToDefault()` (`libnvram_ext.cpp:3597-3785`) and `NVM_GetFileDesc()` (`:4689-4853`) synthesize defaults (`DEFAULT_ZERO`, `DEFAULT_FF`, `SIGNLE_DEFUALT_REC`, `MULTIPLE_DEFUALT_REC`) **only** for AP LIDs in `CFG_file_info.c:41-305` (`/mnt/vendor/nvdata/{APCFG,media}/`), **not** for MD1 files under `/mnt/vendor/nvdata/md/NVRAM/`.
  3. For MD1 files, AP `nvram_daemon` (`nvram_daemon.c:127-190`) + `FileOp_RecoveryData()` (`libfile_op.c:3931-4020`) + `FileOp_RestoreFromFiles(MDBOOT/MDCLN/MDIMP/MDCOR/MDDATA)` (`:4341-4515`) only restore pre-existing files from the raw `nvram` BinRegion partition; and when MD1 sends `FS_CCCI_OP_RESTORE` (`0x1021`), `ccci_fsd.c:2862-2901` calls `NVM_RestoreFromBinRegion_OneFile(-1, FsFileName)` (`libnvram_ext.cpp:2764-3178`) against `/mnt/vendor/nvdata/AllFile`/`AllMap` and `nvram` BinRegion.
  4. **MD1's own `mcu/service/nvram/src/nvram_drval_fat.c` is inside proprietary `md1img` (not in GPL sources).**
- **`[Measured]` Write/create ops that `ccci_fsd` provides if MD1 creates defaults itself (`ccci_fsd.h:166-177,243-286`, `ccci_fsd.c:782-1516,2835-2901,3048-3154`):**
  - `GETDISKINFO` (`0x100e`) + `GETCLUSTERSIZE` (`0x101b`) + `GETATTRIBUTES` (`0x1010`) + `FINDFIRST`/`FINDNEXT`/`FINDCLOSE` (`0x1012..0x1014`)
  - `CREATEDIR` (`0x1007`), `OPEN` (`0x1001` with `FS_CREATE`/`FS_CREATE_ALWAYS`/`FS_READ_WRITE`), `WRITE` (`0x1004`), `CMPT_WRITE` (`0x1024`), `CLOSE` (`0x1005`), `SEEK` (`0x1002`), `READ` (`0x1003`), `GETFILESIZE` (`0x1009`), `RENAME` (`0x100b`), `MOVE` (`0x100c`), `DELETE` (`0x100f`), `XDELETE` (`0x1018`), `REMOVEDIR` (`0x1008`)
  - Fallback factory restore (if MD1 requests it): `FS_CCCI_OP_RESTORE` (`0x1021`).
- **`[Inferred]` / `[Unknown]`:**
  - **`[Inferred]`** Because `ccci_fsd` creates only empty `md` root directories and implements `CREATEDIR` / `OPEN(FS_CREATE|FS_CREATE_ALWAYS)` / `WRITE` / `CMPT_WRITE`, MediaTek's `Q4` protocol explicitly supports MD1 creating its own NVRAM directory tree and writing default files when a directory/file is missing (`FS_FILE_NOT_FOUND=-9` / `FS_PATH_NOT_FOUND=-19`, as distinct from `FS_ACCESS_DENIED=-16`).
  - **`[Unknown]`** Whether `MOLY.NR15.R3.MP.V207` (`nvram_drval_fat.c`) successfully reaches `HS3` on an empty `Z:`/`X:` root using only self-generated defaults (with `OP_RESTORE` denied/absent), OR whether it still asserts if `OP_RESTORE`, factory `CALIBRAT`/`NVD_IMEI`, or `X:` (`protect_f`) items are missing. This cannot be known from GPL sources without an owner-authorized test on an empty scratch root.

#### 14.3 Concrete Options for the Owner

| Option | Mechanism & Scope | Risk | Reversibility | Privacy Impact & Writes (IDs / Calibration) | Wipe Required Afterwards |
|---|---|---|---|---|---|
| **(a) Empty RAM-backed scratch root (`tmpfs`)** | Serve `Z:`/`X:`/`Y:`/`V:`/`U:`/`S:` from a fresh, empty `tmpfs` mount in RAM with **zero** real partition files; keep `T:`/`W:` RO; keep `OP_RESTORE` (`0x1021`), `BIN_REGION_ACCESS` (`0x1023`), and `OTP_*` (`0x101d..0x1020`) denied (`-16`); keep path/content logging off; stay in flight/offline mode (no RF TX). | **Low partition risk** (real `nvdata`/`protect1/2`/`nvcfg`/`nvram`/`proinfo` untouched). **Technical uncertainty:** MD1 might still assert if it requires `OP_RESTORE` or factory `CALIBRAT`/`NVD_IMEI`/`X:` to pass `HS3`; uncalibrated RF must not transmit. | **100% immediate** (`umount` `tmpfs` + `rmmod` + MTCMOS OFF); zero disk persistence. | **Zero real device data read.** MD1 can write only its own volatile generic defaults (if it has a self-init path) into RAM; **never writes real IMEI, MAC, serial, or factory RF calibration** (caveat: keep SIM/OTP queries off/redacted). | Unmount & discard the `tmpfs` scratch mount immediately on teardown; confirm zero scratch files on disk and zero path/NVRAM logs in `dmesg`/journal. |
| **(b) Userspace `ccci_fsd` (or scoped helper) on real partitions** | Expose `Q4` (`/dev/ccci_fs`) to `ccci_fsd` backed by real `/mnt/vendor/nvdata`, `/mnt/vendor/protect_f`, `/mnt/vendor/protect_s`, `/mnt/vendor/nvcfg` (and optionally `nvram` BinRegion). | **High operational/data risk:** `ccci_fsd.c:837` opens non-RO files `O_RDWR` and supports `WRITE`/`DELETE`/`XDELETE`/`RENAME`/`CMPT_WRITE` and `O_RDWR` BinRegion access (`libnvram_ext.cpp:2802`), plus intentional segfault if `/mnt/vendor/nvdata/md` is missing (`ccci_fsd.c:778`). Needs exact permissions/backup discipline; breaks current zero-NVRAM policy unless explicitly lifted on-device. | **Not cleanly reversible without restoring backups:** MD1/daemon writes persist on UFS `nvdata`/`protect1/2` until restored from host backups. | **Reads & writes real identifiers and calibration data** (`NVD_IMEI`/`MP0B_*`, `CALIBRAT`, `IMPORTNT`, `protect_f` SIM-lock/radio state) inside MD1/daemon. Note `ccci_fsd.c:891-892` logs `is_protect_path` paths via `LOGW` if logging is active. | Wipe daemon logs (`is_protect_path` lines), remove any temporary `libnvram` `AllFile`/`AllMap`/`RestoreFlag` artifacts if generated, and restore `nvdata`/`protect_f`/`protect_s` from pre-test backup if rollback is desired; never export off-device. |
| **(c) Stop modem work (`#96` / `#97` / `#90` deferred)** | Keep `allow_md1_release=0` and `allow_dpmaif_probe=0`; make no further live MD1 runs. | **Zero HW/privacy risk.** Contradicts 2026-12-17 owner priority ("the modem must work with mobile data; SIM1 is already inserted"). | **100% reversible** (code stays safely gated in `main`). | **Zero reads, zero writes.** | **None.** |

#### 14.4 Recommendation & Exact Owner Decision Text

- **Recommendation:** Choose **Option (a) first** (fresh, empty RAM-backed `tmpfs` scratch root, `OP_RESTORE`/`OTP_*` denied, zero real partition access, zero RF TX / offline AT check only).
  - *Rationale:* It respects the zero-NVRAM/zero-identifier boundary while settling the exact **`[Unknown]`** question on `MOLY.NR15.R3.MP.V207`: whether MD1 initializes default NVRAM in RAM to reach `HS3` (unlocking `/dev/wwan0at0` `AT` -> `OK` and `#97` DPMAIF probe without touching real `nvdata`/`protect_f`), or whether it halts on `OP_RESTORE`/missing factory items. Even if Option (a) reaches `HS3`, **live mobile data with SIM1** will later require a separate explicit owner authorization for **Option (b)** (confined on-device-only access to real RF `CALIBRAT` and `NVD_IMEI`/`protect_f`, never exported or logged).

- **Exact owner decision text (answer `YES` / `NO`):**
  1. **Option (a) — Empty RAM-backed scratch root (`tmpfs`) for HS3 / AT bring-up:**
     > `Do you authorize Option (a): serving Z:/X:/Y:/V:/U:/S: exclusively from a fresh, empty, volatile tmpfs scratch tree in RAM (0 real nvdata/protect_f/protect_s/nvcfg/nvram files, OP_RESTORE and OTP_* denied, zero path/content logging, tmpfs wiped on teardown, flight/offline mode only without RF network attach)?` — **[YES / NO]**
  2. **Option (b) — On-device access to real `nvdata`/`protect_f`/`protect_s` (either immediately, or only as a fallback if Option (a) fails HS3, or later for live SIM1 mobile data):**
     > `Do you authorize Option (b): confined on-device userspace ccci_fsd (or kernel-mediated) access to the phone's real /mnt/vendor/nvdata, /mnt/vendor/protect_f, and /mnt/vendor/protect_s partitions (with verified pre-run backup checksums and zero off-device export or path/data logging)?` — **[YES / NO]** *(specify: `immediately` / `only after Option (a) fails HS3` / `only for post-HS3 live mobile data`)*
  3. **Option (c) — Stop modem bring-up (`#96` / `#97` / `#90`):**
     > `Do you choose Option (c): stop live MD1/CCCI/DPMAIF modem bring-up and keep allow_md1_release=0 and allow_dpmaif_probe=0 permanently?` — **[YES / NO]**

#### 14.5 Implemented Mechanism for Option (a) (Inert, Host-Verified Only)

- **Default-off module parameter (`drivers/soc/mediatek/mtk-md1-boot.c:78-80`):** `fs_scratch_roots` (`bool`, default `0`, sysfs `0444`). With default `0`, `ctx->scratch_fs` stays `NULL` and `mtk_md1_dispatch_fs_req()` is byte-for-byte identical to the deny-all baseline (`Z:`/`X:`/`Y:`/`V:`/`U:`/`S:` return `MTK_CCCI_FS_ACCESS_DENIED = -16`).
- **Chosen mechanism (kernfs-style in-memory RAM tree, `drivers/soc/mediatek/mtk-ccci-hs.[ch]`):** `struct mtk_ccci_scratch_fs` allocates an internal volatile kernel slab tree (`kzalloc`/`kfree` via `mtk_md1_scratch_mem_ops`, starting empty with `0` files and `0` seeded NVRAM defaults) rather than mounting a VFS `tmpfs`/`ramfs` superblock (whose `shmem_fs_type`/`ramfs_fs_type` symbols are unexported and which is unnecessary when dispatching CCCI `Q4` requests directly).
  - **Why it cannot reach real storage:** There is no VFS mount, no block device, no loop device, and no VFS lookup (`kern_path`/`filp_open`/`vfs_statfs`); sensitive root prefixes (`Z:`, `X:`, `Y:`, `V:`, `U:`, `S:`) map into one private bounded RAM object graph (`256` max nodes, `256 KiB` max file, `4 MiB` total RAM budget, `32` max open/find handles, `4096 B` cluster/block reporting), and never touch `/mnt`, `/vendor`, `/data`, `/home`, or any real partition. Non-sensitive `T:`/`W:` roots keep their existing read-only `md_file_fs_root` policy.
  - **Hard denials & path bounds:** `FS_CCCI_OP_RESTORE` (`0x1021`), `FS_CCCI_OP_BIN_REGION_ACCESS` (`0x1023`), all `OTP_*` (`0x101d..0x1020`), unclassified ops (`0x1017` `SHUTDOWN`, `0x1025` `GETFILEDETAIL`, unknown), and any path traversal (`..`), NUL/control byte, `/` separator, or escape outside the scratch tree are hard-denied.
  - **Supported scratch operations (GPL citations from `StyxProject/vendor_mediatek_opensource/S/external/ccci_fsd/ccci_fsd.{h,c}`):** `OPEN`/`SEEK`/`READ`/`WRITE` (`1006-1074`), `CREATEDIR`/`REMOVEDIR` (`1215-1335`), `RENAME` (`1379-1460`), `DELETE`/`XDELETE` (`1462-1516`, `2111-2203`), `MOVE` (`2205-2422`), `FINDFIRST`/`FINDNEXT`/`FINDCLOSE` (`ccci_fsd.h:234-239,366-385`, `ccci_fsd.c:368-385,2424-2795`), `GETDRIVE`/`GETCLUSTERSIZE`/`GETDISKINFO`/`GETATTRIBUTES` (`1518-1550,2797-2828`), `GETFILESIZE`/`CLOSE`/`CLOSEALL` (dispatcher `3724-4187`, `FS_ErrorConv` `75-101`).
  - **Logging & teardown guarantees:** Logs remain restricted to op, status, reply length, and static class labels (`scratch:z`..`scratch:s`), never logging paths, filenames, or contents. Teardown destroys the tree (`alloc_balance == 0` verified in `mtk_ccci_scratch_fs_destroy()`) and `mtk_md1_boot_exit()` issues a `WARN` + `pr_err` if any scratch instance or allocation remains (`mtk-md1-boot.c:5466-5470`).
  - **Host tooling:** `Documentation/kingkong-11/kingkong-11-modem-probe` maps `--sensitive-root-mode scratch` to `fs_scratch_roots=1` (`deny` -> `fs_scratch_roots=0`) while still blocking live runs without explicit owner confirmations.

### 15. Confined Real-Root NVDATA/PROTECT Access & Single Live HS1–HS3 Cycle (`#96`, `2026-12-18`)

Per binding owner decision **Option (b)** (`/home/user/.config/sprintcx/shift/mt6855.json`, `ownerSensitiveRootDecision.option = "b"`, `ownerRebootApproved = true`), raw backups of all three modem NVRAM partitions were streamed and SHA-256 verified before any real-root access, confined VFS serving was added behind `fs_real_roots` (default `0`, `0444`), and **one** bounded HS1–HS3 live cycle (`allow_dpmaif_probe=0`, `--hs3-only`) was executed on `7.3.8-gbaaaa3604772`.

#### 15.1 Verified Raw Backups & Partition/Drive Mapping (Pre-Access)

- **Backup directory:** `/home/user/stock-reference` (`chmod 700`, raw `.img` + `.sha256` sidecars kept mode `600` as **read-only backups for manual recovery only** — never restored automatically or written back to any block device; checksum digests and partition contents never logged or committed):
  - `/home/user/stock-reference/modem-root-backup-nvdata-20261218.img`: `67,108,864 B` + `.sha256` (`126 B`, SHA-256 verified)
  - `/home/user/stock-reference/modem-root-backup-protect_f-20261218.img`: `8,388,608 B` + `.sha256` (`128 B`, SHA-256 verified)
  - `/home/user/stock-reference/modem-root-backup-protect_s-20261218.img`: `8,388,608 B` + `.sha256` (`128 B`, SHA-256 verified)

| Item | Classification | Details |
|---|---|---|
| `nvdata` (`/dev/disk/by-partlabel/nvdata`, `/dev/sdc6`, `ext4`, `64 MiB`) | **Measured** (`lsblk` + stock `fstab.mt6855` RO) | Fstype detected dynamically; mounted read-write at `/mnt/vendor/nvdata` only after backup checksum verification, unmounted cleanly after `sync` even when HS3 is not reached. |
| `protect_f` (`/dev/disk/by-partlabel/protect1`, `/dev/sdc15`, `ext4`, `8 MiB`) | **Measured** (`lsblk` + stock `fstab.mt6855` RO) | Fstype detected dynamically; mounted read-write at `/mnt/vendor/protect_f` only after backup checksum verification, unmounted cleanly after `sync`. |
| `protect_s` (`/dev/disk/by-partlabel/protect2`, `/dev/sdc16`, `ext4`, `8 MiB`) | **Measured** (`lsblk` + stock `fstab.mt6855` RO) | Fstype detected dynamically; mounted read-write at `/mnt/vendor/protect_s` only after backup checksum verification, unmounted cleanly after `sync`. |
| Drive-to-root map (`Z:`, `X:`, `Y:`, `V:`) | **Measured** (stock `ccci_fsd` + live Q4 cycle) | `Z:` -> `nvdata/md`, `X:` -> `protect_f/md`, `Y:` -> `protect_s/md`, `V:` -> `nvdata/md_cmn`. `U:` (`mdlpm`) & `S:` (`nvcfg`) remain denied (`-16`); `OTP_*` & `BIN_REGION_ACCESS` remain denied in all modes; `RESTORE` (`0x1021`) allowed only with `fs_real_roots=1`. |
| `CMPT_READ` (`0x1022`) / `CMPT_WRITE` (`0x1024`) compound NVRAM ops | **Inferred** (not yet implemented; settled at op `#17` live) | Derived from `ccci_fsd` as single-RPC compound open + read/write + close. Kept returning `-EOPNOTSUPP` (`-95`) in this package; requires implementation before a subsequent `#96` HS3 retry. |

#### 15.2 Measured Single Live Cycle Result (`7.3.8-gbaaaa3604772`)

- **Command:** `sudo ./Documentation/kingkong-11/kingkong-11-modem-probe --execute-live --confirm-live-probe CONFIRM --owner-decision issue96-opt-b --sensitive-root-mode real --hs3-only --allow-md1-release --module-dir /tmp/ccci-real-mods --observe-seconds 2`
- **Handshake & Q4 sequence (sanitized op/status/class only, `0` paths/contents):**
  - `stage=HS2 hs_rc=-95 fsm=WAIT_HS3 fail=NONE hs1=True/True hs2=True hs3=False rpc=26(unhandled=0)`
  - 17-op Q4 sequence (`nvram_drval_fat.c:1104` assertion **cleared**):
    1. `0x1001(OPEN) -> -3` (`invalid:syntax`)
    2. `0x100e(GETDISKINFO) -> 0` (`real:z`, `reply_len=120`)
    3. `0x1010(GETATTRIBUTES) -> -9` (`real:z`)
    4. `0x1001(OPEN) -> 1` (`real:z`)
    5. `0x1005(CLOSE) -> 0` (`real:z`)
    6–12. `7x 0x1010(GETATTRIBUTES) -> 16` (`real:z` x5, `real:x` x1, `real:y` x1)
    13. `0x1001(OPEN) -> 1` (`real:z`)
    14. `0x1003(READ) -> 0` (`real:z`, `reply_len=68`)
    15. `0x1003(READ) -> 0` (`real:z`, `reply_len=1900`)
    16. `0x1005(CLOSE) -> 0` (`real:z`)
    17. `0x1022(CMPT_READ) -> -95` (`unsupported`, clean `-EOPNOTSUPP` stop; `0x0d_MDSS_DBG` `"HS20"`, no exception)
- **Safety & teardown:** `0` kernel faults/Oops/SError/EMI-MPU faults, `0` CCIF exceptions, `0` WDT IRQs; `MTCMOS` powered OFF (`con=0x00000008 sta=0xda01103e`), `SMC flight_mode(1)` (`a0=0x0`), all `7` modules unloaded, `sync` + `umount` left `0` `/mnt/vendor/*` mounts and identical `boot_id`. **`#96` remains OPEN until `CMPT_READ`/`CMPT_WRITE` unblocks HS3.**

### 16. `CMPT_READ`/`CMPT_WRITE`, Q4 Fragmentation & Second Live Real-Roots Cycle (`#96`, `2026-12-18`)

- **Implemented wire/VFS support (`67a73d647`, verified against stock KingKong 11 ARM32 `ccci_fsd` ELF & GPL `ccci_fsd`/`eccci` sources):**
  - `0x1022` `CMPT_READ` (`MTK_CCCI_FS_OP_CMPT_READ`): `nvram_fs_para_cmpt_t` (`40 B` ILP32: `opid_map@0x00`, `ret[2]@0x04`, `flag@0x0c`, `file_size@0x10`, `offset@0x14`, `whence@0x18`, `data_ptr@0x1c`, `length@0x20`, `act_read@0x24`; `ccci_fsd` `0xc51c..0xc55c`, `0xd524..0xd594`, `0xb1b4..0xb1cc`, GPL `ccci_fsd.h:278-283,417-436`, `ccci_fsd.c:2905-3154`). Reply `PackInfo[0..3]` returns `{opid_map+ret(8B), file_size(4B), act_read(4B), data(act_read B)}`.
  - `0x1024` `CMPT_WRITE` (`MTK_CCCI_FS_OP_CMPT_WRITE`): `nvram_fs_para_cmptw_t` (`44 B` ILP32: `opid_map@0x00`, `ret[2]@0x04`, `flag@0x0c`, `offset@0x10`, `whence@0x14`, `data_ptr@0x18`, `length@0x1c`, `file_handle@0x20`, `file_handle_ptr@0x24`, `act_write_size@0x28`; `ccci_fsd` `0xc614..0xc654`, `0xd66c..0xd6d0`, `0xb1c8..0xb1e8`, GPL `ccci_fsd.h:438-451`, `ccci_fsd.c:3664-3795`). Reply `PackInfo[0..2]` returns `{opid_map+ret(8B), file_handle_ptr(4B), act_write_size(4B)}`.
  - Strictly confined to `MTK_CCCI_FS_PATH_REAL_RW` (`Z:`, `X:`, `Y:`, `V:`) when `fs_real_roots=1`; all other classes and modes remain denied/unchanged.
  - Added Q4 `MTK_CCCI_FS_OP_SEND_AGAIN` (`0x80000000`) RX reassembly & TX fragmentation up to `16,584 B` (`16 KiB` `FS_MAX_BUF_SIZE` in `ccci_fs.h:21`, `ccci_fsd.c:531-691`, MiCode `beryl-u-oss` `eccci`: `ccci_core.h:324-325`, `ccci_common_config.h:12` `3456 B` MTU, `port_proxy.c:500-555`, `hif/ccci_hif_ccif.c:999-1000,1519-1532`).
- **Measured single live cycle on `7.3.8-gbaaaa3604772` (`67a73d647`, `--hs3-only --sensitive-root-mode real --fs-mode-param fs_real_roots --allow-md1-release --observe-seconds 10`, pre-verified SHA-256 backups):**
  - `HS1` (`match=1, parsed=1, feat_q=1`), `HS2` (`sram=172, smem=848`), `26` Q1 RPC replies (`rpc_unhandled=0`).
  - `25` Q4 FS ops (`fs=25, fs_denied=9, fs_unhandled=0, fs_pol_stop=0`; zero paths/filenames/contents logged):
    - `1`: `0x1001(OPEN)` `len=80 -> -3` (`FS_INVALID_FILENAME`, `invalid:syntax`)
    - `2`: `0x100e(GETDISKINFO)` `len=44 -> 0` (`real:z`, `reply_len=120`)
    - `3`: `0x1010(GETATTRIBUTES)` `len=68 -> -9` (`real:z`)
    - `4`: `0x1001(OPEN)` `len=56 -> 1` (`real:z`); `5`: `0x1005(CLOSE)` `len=32 -> 0` (`real:z`)
    - `6..9`: `0x1010(GETATTRIBUTES)` `len=64 x4 -> 16` (`real:z` x4)
    - `10`: `0x1010(GETATTRIBUTES)` `len=36 -> 16` (`real:x`); `11`: `len=36 -> 16` (`real:y`); `12`: `len=60 -> 16` (`real:z`)
    - `13`: `0x1001(OPEN)` `len=76 -> 1` (`real:z`); `14`: `0x1003(READ)` `len=40 -> 0` (`real:z`, `reply_len=68`); `15`: `0x1003(READ)` `len=40 -> 0` (`real:z`, `reply_len=1900`); `16`: `0x1005(CLOSE)` `len=32 -> 0` (`real:z`)
    - `17`: `0x1022(CMPT_READ)` `len=128 -> 0` (`real:z`, `reply_len=136`) — **first live `CMPT_READ` succeeded**
    - `18,19`: `0x1022(CMPT_READ)` `len=100,100 -> -3` (`invalid:syntax`)
    - `20,21`: `0x100f(DELETE)` `len=56,56 -> -3` (`invalid:syntax`)
    - `22..25`: `0x1001(OPEN)` `len=64 x4 -> -3` (`invalid:syntax`)
  - Outcome (`3.0 s` post-Q4): `CCIF exception channel raised` (`hs_rc=-71`, `fsm=3 WAIT_HS3`, `hs3=0`, `wdt_irq=0`, `boot0=0x5443000c`, `boot1=0x53320000`), `MDSS EX_OVERVIEW v5: core=MCU ex_type=0x50 class=0 elm=0xde sys=(9,0) code=(0xfffffffd,0x0000000e,0x0000f203) lr=0x9128f6b2 line=3190 file=mcu/service/nvram/src/nvram_io.c` (`0xfffffffd == -3 == FS_INVALID_FILENAME`).
  - Teardown: clean `MD1 MTCMOS powered OFF (con=0x00000008 sta=0xda01103e)`, `SMC flight_mode(1): a0=0x0`, `rmmod_ok=true`, `0` `/mnt/vendor/*` mounts remaining, `0` modem modules loaded, `wwan0_present_after=false`, `boot_id` unchanged (`09d16dfd-b654-479d-89b9-769a9bc49c02`).
- **Root cause & GPL-aligned fix (host-verified only; NOT re-run live in this package):**
  - Comparing deny-all (`FS[1]` previously returned `-16 sensitive:protect-f`, proving UTF-16LE decode & dot-traversal checks passed) against real-roots mode narrowed the `-3 invalid:syntax` rejections (`FS[1]` and `18..25`) to consecutive-backslash path normalization (`Z:\\NVRAM\\...`, `X:\\...` -> `Z:/NVRAM//...`, `X://...`).
  - GPL `ccci_fsd.c:266-302` (`FS_ConvWcsToCs`) and `ccci_fsd.c:821` (`snprintf("%s%s", FsRootDir[i], ConvFileName + strlen(MdRootDir[i]))`) convert `\` -> `/` without rejecting repeated slashes (`//`), letting Linux VFS collapse them inside the fixed root.
  - Replaced `fs_subpath_has_empty_component()` in [`drivers/soc/mediatek/mtk-ccci-hs.c`](../../drivers/soc/mediatek/mtk-ccci-hs.c) with `fs_normalize_subpath()`, collapsing consecutive `/` inside confined subpaths while keeping `conv[2] == '/'`, empty non-root (`!allow_root_only`), `.`/`..` traversal, embedded-NUL, and overlen rejections intact.
- **Exact next measurement (leave `#96` OPEN until HS3 is evidenced):**
  - Run ONE `--hs3-only --sensitive-root-mode real --fs-mode-param fs_real_roots` live cycle with updated `mtk-ccci-hs.ko`/`mtk-md1-boot.ko` (`fs_normalize_subpath()`) to verify ops `1` & `18..25` clear `-3` and MD1 reaches **`HS3`** (`hs3=1`). (Once `HS3` completes, `#97` live DPMAIF/`wwan0` probing requires an owner reboot onto a kernel built at or after `4f25cc23d` with `infracfg_ao` clock gates + `CONFIG_WWAN`.)

### 17. Live `fs_normalize_subpath()` Retest & Fragmented `CCCI_FS_TX` Sequence Error (`#96`, `2026-12-18`)

- **Measured single live cycle on `7.3.8-gbaaaa3604772` (`2a29f256a`, `--execute-live --hs3-only --sensitive-root-mode real --fs-mode-param fs_real_roots --allow-md1-release --observe-seconds 10`, pre-verified SHA-256 backups, `boot_id=09d16dfd-b654-479d-89b9-769a9bc49c02`):**
  - `HS1` (`match=1, parsed=1, feat_q=1`), `HS2` (`sram=172, smem=848`), `26` Q1 RPC replies (`rpc_unhandled=0`).
  - **`37` Q4 FS ops (`fs=37, fs_denied=1, fs_unhandled=0, fs_pol_stop=0`; zero `-3` `FS_INVALID_FILENAME` errors):**
    - `1`: `0x1001(OPEN)` `len=80 seq=0 -> -9` (`FS_FILE_NOT_FOUND`, `real:x`, `reply_len=32`) — cleared `-3`
    - `2..17`: identical to §16 (`0x100e -> 0`, `0x1010 -> -9`, `OPEN/READ/CLOSE -> 0/1`, `CMPT_READ[17] -> 0` `reply_len=136`)
    - `18..34`: `17x 0x1022(CMPT_READ) -> 0` across `real:x` (`18,22..28,30..33`), `real:y` (`19,29`), and `real:z` (`20,21,34`) (`reply_len=72..224`) — ops `18..25` cleared `-3`
    - `35`: `0x1007(CREATEDIR)` `len=48 seq=34 -> -16` (`sensitive:nvcfg` policy-denied, `reply_len=32`)
    - `36`: `0x1022(CMPT_READ)` `len=128 seq=35 -> 0` (`real:z`, `reply_len=2944`)
    - `37`: `0x1022(CMPT_READ)` `len=100 seq=36 -> 0` (`real:x`, `reply_len=5092`, fragmented `> 3456 B`)
  - **Outcome (`3.0 s` post-Q4):** `hs3=0`, control channel not up, `CCIF exception channel raised` (`hs_rc=-71`, `fsm=3 WAIT_HS3`, `wdt_irq=0`, `irq=(64,1)`, `boot0=0x5443000c`, `boot1=0x53320000`), `0x0c(seqerr=0x0000000f nz=153)`, `MDSS EX_OVERVIEW v5: core=MCU ex_type=0x50 class=0 elm=0xde sys=(9,0) code=(0x00000201,0x0000000f,0x00000024) lr=0x90f46656 line=152 file=mcu/service/hif/nccci/src/ccci_error_code.c`.
  - **Root cause (`FS[37]` `reply_len=5092`):** `mtk_ccci_fs_next_tx_frag()` (`mtk-ccci-hs.c:1893`) copies the 20-byte header verbatim across `SEND_AGAIN` fragments, so both TX fragments of `FS[37]` carried `seq=36` (`0x24`) on `CCCI_FS_TX` (`ch=15 = 0x0f`) instead of incrementing `tx_seq` per transmitted CCIF packet.
  - **Teardown:** Clean (`MD1 MTCMOS powered OFF` `con=0x00000008 sta=0xda01103e`, `SMC flight_mode(1): a0=0x0`, `rmmod_ok=true`, `0` `/mnt/vendor/*` mounts remaining, `0` modem modules loaded, `wwan0_present_after=false`, `kernel_faults=0`, `boot_id` unchanged).
- **Exact next measurement (leave `#96` OPEN):** Fix `mtk_ccci_fs_next_tx_frag()` / `mtk_md1_handle_q4_fs()` to increment `ctx->fs_tx_seq` per transmitted `CCCI_FS_TX` fragment (with host unit tests), then run ONE `--hs3-only --sensitive-root-mode real --fs-mode-param fs_real_roots` live cycle to verify `FS[37]` clears `ccci_error_code.c:152`, observe whether `FS[35]` (`sensitive:nvcfg`) or later ops advance, and verify `hs3=1`.

### 18. Per-Fragment `CCCI_FS_TX` Sequence Fix & Single Live Cycle (`#96`, `2026-12-18`)

- **GPL-verified TX sequence fix (`d55c012dd`):**
  - GPL `ccci_fsd.c:531-575,641-691` (`FS_PreparePktEx()` / `FS_WriteToMD()`) calls `write()` once per fragment preserving `data[0]` (toggling `CCCI_FS_REQ_SEND_AGAIN`), `channel`, `reserved` (`ReqBufIndex`), and `OperateID`; `port_proxy.c:480-599,1189-1223` (`port_dev_write()` -> `port_send_skb_to_md()`) sends each fragment as its own CCIF skb; `ccci_hif_ccif.c:1474-1475` and `ccci_hif_internal.h:151-174` (`ccci_md_inc_tx_seq_num()`) assign and increment the 15-bit per-channel `seq_num` (`& 0x7fff`) on **every** transmitted CCIF packet.
  - Updated `mtk_ccci_fs_next_tx_frag()` (`drivers/soc/mediatek/mtk-ccci-hs.{h,c}`) to take `u16 *tx_seq_io` and assign/increment consecutive 15-bit `seq_num` on every fragment (single- and multi-fragment) without touching `channel`, `assert_bit`, `reserved`, or `OperateID`; extracted host-testable `mtk_md1_handle_q4_fs()` in `drivers/soc/mediatek/mtk-md1-boot.c` (with `mtk_md1_dispatch_fs_req()` taking `u16 tx_seq` by value so no sequence number is skipped or duplicated).
  - Host suite `164/164` OK (including `test_fs_rx_reassembly_and_tx_fragmentation` and `test_hs_integration_q4_fs_tx_frag_seq_and_wrap` covering `5092 B` `seq=36..37`, 15-bit `0x7ffe->0x7fff->0` wrap, single-fragment, and RX reassembly).
- **Measured single live cycle on `KINGKONG_11` / `7.3.8-gbaaaa3604772` (`d55c012dd`, `2026-12-18T08:46:18Z`, `--execute-live --hs3-only --sensitive-root-mode real --fs-mode-param fs_real_roots --allow-md1-release --observe-seconds 10`, pre-verified SHA-256 backups, `boot_id=09d16dfd-b654-479d-89b9-769a9bc49c02`):**
  - `HS1` (`match=1, parsed=1, data0=0xffffffff, seq=0, feat_q=1`), `HS2` (`sram=172, smem=848`), `26` Q1 RPC replies (`rpc_unhandled=0`).
  - **`40` completed Q4 FS ops + stop at `41` (`fs_seen=1, fs=40, fs_denied=1, fs_unhandled=1, fs_pol_stop=0`; `0` sequence errors):**
    - `1..36`: identical to §17 (`1:0x1001->-9[real:x]`, `2:0x100e->0[real:z]`, `3:0x1010->-9[real:z]`, `4..5:OPEN/CLOSE`, `6..12:GETATTRIBUTES`, `13..16:OPEN/READ/CLOSE`, `17..34:CMPT_READ->0`, `35:0x1007(CREATEDIR)->-16[sensitive:nvcfg]`, `36:0x1022->0[real:z] reply_len=2944`).
    - `37`: `0x1022(CMPT_READ)` `len=100 seq=36 -> 0` (`real:x`, `reply_len=5092`, `frags=2`, `tx_seq=36..37`) — **cleared `ccci_error_code.c:152` `0x0c seqerr=0x0f`**
    - `38`: `0x1022(CMPT_READ)` `len=100 seq=37 -> 0` (`real:y`, `reply_len=5092`, `frags=2`, `tx_seq=38..39`)
    - `39`: `0x1022(CMPT_READ)` `len=100 seq=38 -> 0` (`real:x`, `reply_len=448`)
    - `40`: `0x1022(CMPT_READ)` `len=100 seq=39 -> 0` (`real:y`, `reply_len=448`)
    - `41`: `0x1025(GETFILEDETAIL)` `-> -95` (`unsupported`, clean `-EOPNOTSUPP` stop)
  - **Outcome (`hs_rc=-95`, `fsm=3 WAIT_HS3`, `fail=NONE`, `hs3=0`, control channel not up):** `ccif_ex=False`, `wdt_irq=0`, `0x0c(seqerr=0x00000000 nz=150)`, `0x0d_MDSS_DBG` `"HS20"` (`v5=0`), `kernel_faults=0`.
  - **Teardown:** Clean (`MD1 MTCMOS powered OFF` `con=0x00000008 sta=0xda01103e`, `SMC flight_mode(1): a0=0x0`, `rmmod_ok=true`, `0` modem modules loaded, `0` `/mnt/vendor/*` mounts remaining, `wwan0_present_after=false`, `boot_id` unchanged).
- **Next fix & measurement (`#96` remains OPEN):** Implement `0x1025` `MTK_CCCI_FS_OP_GETFILEDETAIL` (`FS_FileDetail` `24 B` = three `__le64` timestamps `{mtime, atime, ctime}`, returning `[RetVal(4B), FS_FileDetail(24B)]` per GPL `ccci_fsd.h:285,409-414` and `ccci_fsd.c:179-198,2066-2109,4170-4179`, confined to allowed roots/read-only policy), then run ONE `--hs3-only --sensitive-root-mode real --fs-mode-param fs_real_roots` live cycle to reach `HS3`.

### 19. FS `0x1025` (`GETFILEDETAIL`) Implementation & Single Live Cycle (`#96`, `2026-12-18`)

- **GPL-verified `0x1025` (`GETFILEDETAIL`) implementation (`43db1f92e`):**
  - GPL `ccci_fsd.h:285,409-414` defines `FS_CCCI_OP_GETFILEDETAIL = 0x1025` and `FS_FileDetail` (`24 B`, three LE64 timestamps `{mtime, atime, ctime}`); `ccci_fsd.c:179-198,2066-2109,4170-4179` (`FS_GetFileDetail()` -> `FS_GetFileDetailByStat()`) stats the path (no symlink follow), fills `FS_FileDetail`, and replies `[RetVal (4 B), FS_FileDetail (24 B)]` (`28 B` FS payload = `60 B` total with `16 B` `ccci_header` + `4 B` op + `12 B` arg framing). `FS_GetFileDetail()` maps `ENOENT` to `-9` (`FS_FILE_NOT_FOUND`), other errors to `-1` (`FS_ERROR_PARAM`), and denied roots (`sensitive:*`) return `-16` (`FS_ACCESS_DENIED`).
  - Added `MTK_CCCI_FS_FILE_DETAIL_SIZE` (`24U`), `struct mtk_ccci_fs_file_detail`, `mtk_ccci_fs_encode_file_detail()`, and `mtk_ccci_scratch_get_file_detail()` in `drivers/soc/mediatek/mtk-ccci-hs.{h,c}`, wired `get_file_detail` via `mtk_md1_fs_dispatch_path_query()` and confined read-only `mtk_md1_fs_stat_confined()` (`kern_path(..., 0)` + `expected_mnt` confinement + `S_ISLNK` rejection) in `drivers/soc/mediatek/mtk-md1-boot.c`, logging only static root class, status, and byte length (zero paths/filenames/timestamps).
  - `checkpatch.pl` `0` errors / `0` warnings; `git diff --check` clean; host suite `166/166` OK; out-of-tree `LLVM=1 W=1` build matched running `7.3.8-gbaaaa3604772` `vermagic` with `0` warnings.
- **Measured single live cycle on `KINGKONG_11` / `7.3.8-gbaaaa3604772` (`43db1f92e`, `2026-12-18T09:28:39Z`, `--execute-live --hs3-only --sensitive-root-mode real --fs-mode-param fs_real_roots --allow-md1-release --observe-seconds 10`, SHA-256 backups pre-verified, `boot_id=09d16dfd-b654-479d-89b9-769a9bc49c02`):**
  - `HS1` (`match=1, parsed=1, data0=0xffffffff, seq=0, feat_q=1`), `HS2` (`sram=172, smem=848`), **`27` Q1 RPC replies** (`rpc_unhandled=0`: `seq=0..7` `0x4002` `req=52..56 -> rep=40`, `seq=8..25` `0x4005` -> `rep=40`, `seq=26` `0x400e` `mediatek,md_product_name_model_id` `req=96 -> rep=104` at `+0.285 s`).
  - **`395` completed Q4 FS ops** (`fs_seen=1, fs=395, fs_denied=11, fs_unhandled=0, fs_pol_stop=0`, `0` CCIF `seqerr`, `+0.269 s..+0.352 s`; full ordered table in [`status-details.md`](status-details.md#2026-12-18--96-live-getfiledetail-0x1025-cycle--new-blocker-ccci_shm_bmc602)):
    - Cleared the `FS[41]` stop: **`16`x `0x1025(GETFILEDETAIL)`** (`41,42,45,46,49,50,53..56,59,60,82..85`, `reply_len=60`: `8`x `allowed-ro:mdota -> -9`, `8`x `sensitive:nvcfg -> -16`), plus multi-fragment `0x1022(CMPT_READ)` up to `reply_len=16440` (`frags=5`) and `0x1004(WRITE)` up to `req=16428` -> `0` on `real:z`.
  - **New blocker (`+3.000 s` after `FS[395]`, `+3.352 s` post-`LET_MD_GO`):** `hs_rc=-71`, `fsm=3 WAIT_HS3`, `fail=NONE`, `hs3=0`, control channel not up; `CCIF exception channel raised while waiting Q0` (`rchnum=0x00018012`, `irq=(463,1)`, `wdt_irq=0`, `boot0=0x5443000c`, `boot1=0x53320000`), `0x0c(seqerr=0x00000000 nz=174)`, **`MDSS EX_OVERVIEW v5: verno=0xab000005 cores=12 core=MCU ex_type=0x50 class=0 elm=0xde sys=(0,0) code=(0x00000000,0x00000000,0x00000000) pc=0x00000000 lr=0x90f507d6 line=602 file=mcu/service/hif/ncccisrv/ccci_shm_bm/src/ccci_shm_bm.c`**, `0` kernel faults.
  - **Teardown:** Clean (`MD1 MTCMOS powered OFF` `con=0x00000008 sta=0xda01103e`, `SMC flight_mode(1): a0=0x0`, `rmmod_ok=true`, `0` modem modules loaded, `0` `/mnt/vendor/*` mounts remaining, `wwan0_present_after=false`, `boot_id` unchanged).
- **Root-cause diagnosis & narrowest GPL-grounded next fix (`#96` remains OPEN):**
  - MD1's CCCI Shared Memory Buffer Manager (`ccci_shm_bm.c:602`, `ex_type=0x50`) runs after Q4 NVRAM sync completes (`FS[395]`) and faults against two concrete SMEM initialization mismatches vs GPL/stock:
    1. **Unzeroed non-`SMF_NCLR_FIRST` SMEM regions:** GPL `ccci_modem.c:289-319,1113-1126` (`clear_smem_region` / `ccci_md_clear_smem(..., first_boot=1)`) and stock `ccci_md_all.ko` (`0x67a0, 0x690c`) `memset_io(..., 0, size)` **all** `nc_smem` and `c_smem` regions whose flags lack `SMF_NCLR_FIRST` (`BIT(1)`) — including NC `0x12` (`RAW_FORCE_ASSERT`), `0x0f`, `0x10`, `0x07`, `0x08`, `0x00`, plus C-SMEM `0x01..0x03` (`CCB_*`), `0x05..0x06` (`RAW_DHL`/`RAW_MDM`), and `0x20` (`MD_NVRAM_CACHE`, `7 MiB`), which hold uninitialized DRAM (`0xffffffff`/`0xfdffbfff`, §4.5 above). `mtk_md1_init_ccism_and_dbg_smem()` (`mtk-md1-boot.c:3931-3940`) currently clears only `0x0c`, `0x0d`, and `0x0e`.
    2. **Overlapping `CCB_*` split geometry (`mtk-md1-boot.c:620-649`, `mtk-ccci-hs.c:332-347`):** Stock `ccci_md_all.ko` (`port_smem_init` `0x20c10..0x20f04`, `ccb_configs` `.data+0x11658`) assigns **non-overlapping sequential** slices inside the first `2 MiB` of `ccb_info` (`CCB_DHL` `0x72000 B`, `CCB_MD_MONITOR` `0x8000 B`, `CCB_META` `0x104000 B`, total `0x17e000 B`), whereas `mtk_md1_populate_ccb_split()` places all three at identical `0x48900000` (`ccb_total = 0x600000` overlapping `RAW_DHL` at `0x48b00000`).
  - **Next step:** Implement GPL `clear_smem_region` zeroing for non-`SMF_NCLR_FIRST` NC+C SMEM regions and non-overlapping `CCB_DHL..META` sizing per `port_smem_init`/`ccb_configs` (with host tests), then run ONE `--hs3-only --sensitive-root-mode real --fs-mode-param fs_real_roots` live cycle to verify `ccci_shm_bm.c:602` clears and `hs3=1`.

### 20. SMEM First-Boot Clear, Sequential CCB Split & Single Live Cycle (`#96`, `2026-12-18`)

- **Re-verified & implemented (`dbdb5291f`):**
  - Re-verified GPL `ccci_modem.c:51-101,289-319,1113-1126` & stock `ccci_md_all.ko` (`0x67a0, 0x690c`, `.data+0x4b8..0x9b8`) for first-boot zeroing of non-`SMF_NCLR_FIRST` NC+C SMEM regions, plus `port_smem.c:71-209,793` & `ccci_md_all.ko` (`port_smem_init` `0x20a74..0x20f44`, `ccb_configs` `.data+0x1165c`) for sequential CCB carving (`0x72000 + 0x8000 + 0x104000 = 0x17e000 B`). Note: `ccci_shm_bm.c` is proprietary MD1 firmware absent from `beryl-u-oss`.
  - Updated `mtk_md1_populate_ccb_split()` and added `mtk_md1_smem_clear_policy()` + `mtk_md1_build_smem_clear_plan()` (`drivers/soc/mediatek/mtk-md1-boot.c`, proving `no-map` `/reserved-memory` containment, `u64` bounds, and non-overlap before bounded `MEMREMAP_WC` clearing); `checkpatch.pl` `0/0`, `168/168` host tests OK, `LLVM=1 W=1` build `0` warnings (`vermagic=7.3.8-gbaaaa3604772`).
- **Measured single live cycle (`dbdb5291f`, `2026-12-18T10:19:05Z`, `--hs3-only` `fs_real_roots=1`):**
  - Cleared `12` NC + `5` C non-`SMF_NCLR_FIRST` SMEM regions (`40,556,544 B`, skipped `7` `SMF_NCLR_FIRST`), initialized `0x13` (`737920/738304 B`) and `0x14` (`123520/123904 B`).
  - `HS1` + `HS2` (`sram=172, smem=848`) + `27` Q1 RPC (`rpc_unhandled=0`) + `395` Q4 FS ops (`fs_denied=11`, `fs_unhandled=0`, `17` multi-frag, `0` `seqerr`) completed cleanly (same op/status/len trace as §19; full ordered summary in [`status-details.md`](status-details.md#2026-12-18--96-smem-first-boot-clear--sequential-ccb-split--single-live-cycle-dbdb5291f)).
  - **Result (`+3.000 s` post-`FS[395]`):** `hs3=0`, control channel not up, `hs_rc=-71`, `fsm=3 WAIT_HS3`, `CCIF exception` (`rchnum=0x00018012`, `0x0c 0x010=0x0000f009`, `0x0d nz=1420`) with the **same** `MDSS EX_OVERVIEW v5` (`ex_type=0x50`, `lr=0x90f507d6`, `line=602`, `mcu/service/hif/ncccisrv/ccci_shm_bm/src/ccci_shm_bm.c`), `0` kernel faults, clean teardown (`MTCMOS OFF`, `flight_mode(1)`, `0` modules/`/mnt/vendor/*` mounts, `boot_id` unchanged).
- **Narrowest GPL-grounded next fix (`#96` stays OPEN):** Enable `MTK_CCCI_FT_CCISM_SMEM` (`14`, `SMEM_USER_CCISM_SCP` `0x10` `0x40020000+0x8000` present in KK11 LK `nc_smem_layout`) as `MUST_SUPPORT` in `mtk_ccci_hs2_cfg_init_gen97()` (`drivers/soc/mediatek/mtk-ccci-hs.c:208`) per stock `ccci_md_all.ko` (`0x7518`, `0x7ea0->0x825c`) & GPL `ccci_modem.c:1387-1390,1838-1844`, and (secondary if still asserted) align `0x13` HS2 size (`737920 B`, `ccci_hif_ccif.c:1818`), `FT_LWA_SMEM` (`25`, `ccci_modem.c:1455,1891`), or `0`-CCB behavior (`ccci_md_all.ko:0x5730..0x57a4`).

### 21. Feature 14 (`MTK_CCCI_FT_CCISM_SMEM` / `SMEM_USER_CCISM_SCP`) HS2 Negotiation & Single Live Cycle (`#96`, `2026-12-18`)

- **Verified & implemented (`4de6936a0`):**
  - Re-verified GPL `beryl-u-oss` `ccci_modem.c:69,1387-1393,1671-1689,1767-1783,1838-1844` and stock `ccci_md_all.ko` (`0x7518`, `0x7e9c..0x7ea4 -> 0x825c`, `.data+0x670`): feature 14 (`MTK_CCCI_FT_CCISM_SMEM`) is negotiated as `MUST_SUPPORT` with `8 B` `{md_view_phy, size}` for `SMEM_USER_CCISM_SCP` (`0x10`, `0x8e020000+0x8000` -> `0x40020000+0x8000` inside `no-map` `/reserved-memory/mblock-30-ap_md_nc_smem`).
  - Enabled `MTK_CCCI_FT_CCISM_SMEM = MTK_CCCI_FEAT_MUST_SUPPORT` in `mtk_ccci_hs2_cfg_init_gen97()`, guarded `MTK_CCCI_FT_CCISM_SMEM` payload/bounds in `mtk-ccci-hs.c` and `mtk-md1-boot.c` (`mtk_md1_nc_smem_entry_valid()`), added synthetic host tests (`170/170` OK), `checkpatch.pl` `0/0`, `LLVM=1 W=1` build `0` warnings (`vermagic=7.3.8-gbaaaa3604772`).
- **Measured single live cycle (`4de6936a0`, `2026-12-18T11:30:01Z`, `--hs3-only` `fs_real_roots=1`):**
  - `HS1` (`feat[14]=0x03` `OPTIONAL_SUPPORT`) + `HS2` (`sram=172, smem=856`, `+8 B` feature-14 `{0x40020000,0x8000}` TLV negotiated `MUST_SUPPORT`) + `27` Q1 RPC (`rpc_unhandled=0`) + `395` Q4 FS ops (`fs_denied=11`, `fs_unhandled=0`, `17` multi-frag, `0` `seqerr`; full summary in [`status-details.md`](status-details.md#2026-12-18--96-feature-14-mtk_ccci_ft_ccism_smem--smem_user_ccism_scp-hs2-negotiation--single-live-cycle-4de6936a0)).
  - **Result (`+3.000 s` post-`FS[395]`):** `hs3=0`, control channel not up, `hs_rc=-71`, `fsm=3 WAIT_HS3`, `CCIF exception` (`rchnum=0x00018012`, `0x0c 0x010=0x0000e7b2`, `0x0d nz=1412`) with unchanged `MDSS EX_OVERVIEW v5` (`ex_type=0x50`, `lr=0x90f507d6`, `line=602`, `mcu/service/hif/ncccisrv/ccci_shm_bm/src/ccci_shm_bm.c`), `0` kernel faults, clean teardown (`MTCMOS OFF`, `flight_mode(1)`, `0` modules/`/mnt/vendor/*` mounts, `boot_id` unchanged).
- **Next GPL-grounded step (`#96` stays OPEN):** Test `CCIF_SHARE_MEMORY` (`feat 2`, `0x13`) HS2 size alignment (`737920 B` `total_smem_size` per `ccci_hif_ccif.c:1818` vs `738304 B`) and/or `FT_LWA_SMEM` (`25`, `MUST_SUPPORT` `(0,0)` per `ccci_modem.c:1455,1891` & `ccci_md_all.ko:0x7698`) and `0`-CCB behavior (`ccci_md_all.ko:0x5730..0x57a4`).

### 22. Feature 2 (`CCIF_SHARE_MEMORY` / `SMEM_USER_CCISM_MCU`) Ring-Total Size Alignment & Single Live Cycle (`#96`, `2026-12-18`)

- **Verified & implemented (`4a642ca20`):**
  - Re-verified GPL `beryl-u-oss` (`ccci_hif_ccif.h:18,24`, `ccci_hif_ccif.c:186-207,1653-1820,1985-2013,2105-2131`, `ccci_ringbuf.c:140-174`, `ccci_modem.c:76,1671-1689,1831-1837`) and KK11 stock (`ccci_ccif.ko`: `.rodata+0x3284`/`0x32c4`, `md_ccif_ring_buf_init` `0x3644..0x3850` with `flow_ctrl = NULL` at `0x37f4` and `ccism->size = total_smem_size` at `0x3824..0x382c`, called from `ccif_start` `0xac48->0xad24`; `ccci_md_all.ko`: `ccci_md_prepare_runtime_data` `0x7c38->0x825c`). Total initialized Q0..Q15 ring size is `401408 + 335872 + 16*40 = 737920 B = 0xb4280`, strictly inside the `738304 B = 0xb4400` LK `nc_smem_layout` reservation (`0x8e039000..0x8e0ed400`, MD `0x40039000`, `384 B` trailing slack). `SMEM_USER_CCISM_MCU_EXP` (`0x14`) keeps `0x1e400 = 123904 B`.
  - Added `mtk_ccci_ccism_ringbuf_total_size_gen97()` and shared `smem_desc_in_bank4_nc()` helper in `drivers/soc/mediatek/mtk-ccci-hs.{h,c}` so feature-2 (`MTK_CCCI_FT_CCIF_SMEM`) encodes the ring-derived `737920 B` (`0xb4280`) while verifying `md_view_phy != 0`, `size >= ring_total`, no `u32` overflow, and Bank4-NC containment; tightened `MTK_CCCI_FT_CCIF_SMEM` validation in `mtk_md1_prepare_hs2_cfg()` (`drivers/soc/mediatek/mtk-md1-boot.c`) with `mtk_md1_nc_smem_entry_valid()` and `size >= ring_total`.
  - Added synthetic tests (`test_hs2_ccif_smem_feature2_ring_size_and_bounds` in `test_mtk_ccci_hs.py`, `test_hs_integration_ccif_smem_feature2` in `test_mtk_md1_boot.py`): `git diff --check` clean, `checkpatch.pl` `0` errors / `0` warnings, full host suite **`172/172` OK** (`37.939 s`), out-of-tree `LLVM=1 W=1 -j2` against `/proc/config.gz` built `7` `.ko` files with `0` warnings and exact `vermagic=7.3.8-gbaaaa3604772 SMP preempt mod_unload aarch64`.
- **Measured single live cycle (`4a642ca20`, `2026-12-18T11:45:02Z`, `--hs3-only` `fs_real_roots=1`):**
  - `HS1` (`match=1, parsed=1`) + `HS2` (`sram=172, smem=856`, feature 2 `{0x40039000, 0x000b4280}` + feature 14 `{0x40020000, 0x8000}`) + `27` Q1 RPC (`rpc_unhandled=0`, `last_rpc=0x400e`) + `395` Q4 FS ops (`fs_denied=11`, `fs_unhandled=0`, `0` `seqerr`; full summary in [`status-details.md`](status-details.md#2026-12-18--96-feature-2-ccif_share_memory--smem_user_ccism_mcu-ring-total-alignment--single-live-cycle-4a642ca20)).
  - **Result (`+3.067 s` post-`last_rpc`, `+3.359 s` post-`LET_MD_GO`):** `hs3=0`, control channel not up, `hs_rc=-71`, `fsm=3 WAIT_HS3`, `CCIF exception` (`rchnum=0x00018012`, `0x0c 0x010=0x0000f183`, `0x0d nz=1419`) with unchanged `MDSS EX_OVERVIEW v5` (`ex_type=0x50`, `lr=0x90f507d6`, `line=602`, `mcu/service/hif/ncccisrv/ccci_shm_bm/src/ccci_shm_bm.c`), `0` kernel faults, clean teardown (`MTCMOS OFF`, `flight_mode(1)`, `0` modules/`/mnt/vendor/*` mounts, `boot_id` unchanged).
- **Narrowest GPL-grounded next step (`#96` stays OPEN):** Test `FT_LWA_SMEM` (`feat 25`, `SMEM_USER_RAW_LWA` `MUST_SUPPORT` `(0, 0)` per `ccci_modem.c:1455,1891` and stock `ccci_md_all.ko:0x7698,0x804c->0x825c`) and verify stock `0`-CCB (`ccci_md_all.ko:0x5730..0x57a4`) / `ccci_shm_bm.c:602` prerequisites.

---

## DPMAIF v3 and CCMNI data path (MT6855 / Gen97, issue #97) · `2026-12-17`

> **Scope:** Host-side design, pure descriptor/ring helpers (`drivers/soc/mediatek/mtk-dpmaif-desc.[ch]`), and synthetic-fixture unit tests (`Documentation/kingkong-11/tests/test_mtk_dpmaif_desc.py`) only. **No live MD1 release, no `insmod`, no MMIO/SMC access, and no hardware test** is authorized here (prior live attempt ended before the unexplained `2026-12-17 16:55:49` reboot; `#94` and `#97` stay **OPEN**).

Evidence tags used below:
- **Measured** — verified directly in KingKong 11 stock `.ko` disassembly/strings (`/mnt/stockref-dlkm/lib/modules/{ccci_dpmaif,ccmni}.ko`), KingKong 11 DT facts (`MODEM-GPS-NFC.md:23`), or current `omnipha/linux-mediatek-mt6855` kernel source.
- **Inferred** — derived from MiCode `beryl-u-oss` (`drivers/misc/mediatek/eccci/`, commit `68abb84`, and `beryl-mainline-linux/kernel/dts/live_mt6855_beryl.dts`) plus upstream `drivers/net/wwan/t7xx/` where stock KingKong 11 symbol names/instructions match.
- **Unknown** — cannot be determined without a live MD1 boot + HS3 completion + data-call capture on KingKong 11.

### 1. Register blocks, clocks, power, and reset dependencies

- **DPMAIF v3 MMIO windows (`reg[0..3]` of `dpmaif@10014000`, `mediatek,dpmaif_ver = 3`):**
  - `reg[0]` = **`0x10014000`** (`0x1000` B, Always-On / AO domain): `+0x000` `dpmaif_ao_ul_base`, `+0x400` `dpmaif_ao_dl_base`, `+0x800` `dpmaif_ao_md_dl_base` (**Measured** in stock `ccci_dpmaif.ko` `of_iomap(node, 0..3)` & KingKong 11 DT; **Inferred** sub-offsets from `ccci_hif_dpmaif_v3.c:4145-4154`, `dpmaif_reg_v3.h:14-16`, `live_mt6855_beryl.dts:5829`).
  - `reg[1]` = **`0x1022d000`** (`0x1000` B, Power-Down / PD domain + PD-mapped AO SRAM shadow): `+0x000` `dpmaif_pd_ul_base`, `+0x100` `dpmaif_pd_dl_base`, `+0x200` `dpmaif_pd_rdma_base`, `+0x300` `dpmaif_pd_wdma_base`, `+0x400` `dpmaif_pd_misc_base`, `+0xc00` `dpmaif_ao_dl_sram_base`, `+0xd00` `dpmaif_ao_ul_sram_base`, `+0xe00` `dpmaif_ao_msic_sram_base` (**Inferred** from `ccci_hif_dpmaif_v3.c:4156-4174`, `dpmaif_reg_v3.h:20-27`).
  - `reg[2]` = **`0x1022c000`** (`0x1000` B): `dpmaif_pd_md_misc_base` (`DPMAIF_PD_MD_IP_BUSY` `+0x000`, `DPMAIF_PD_MD_IP_BUSY_MASK` `+0x040`) (**Inferred** from `ccci_hif_dpmaif_v3.c:4176`, `dpmaif_reg_v3.h:18,617-620`).
  - `reg[3]` = **`0x1022e000`** (`0x1000` B): `dpmaif_pd_sram_base` (**Inferred** from `ccci_hif_dpmaif_v3.c:4184`, `dpmaif_reg_v3.h:29`). Stock DT also lists `infra_dpmaif@1022c000..1022f000` placeholder nodes (`MODEM-GPS-NFC.md:23`; `0x1022f000` is unmapped by `ccci_dpmaif_hif_init`, `live_mt6855_beryl.dts:5790-5793`).
- **Clocks (`ccci_hif_dpmaif_v3.c:86-91, 4135`):**
  - Three named clocks required: `"infra-dpmaif-clk"`, `"infra-dpmaif-blk-clk"`, `"infra-dpmaif-rg-mmw-clk"` (**Measured** in stock `ccci_dpmaif.ko` strings; **Inferred** DT bindings `<&infracfg_ao 22>`, `<&infracfg_ao 12>`, `<&infracfg_ao 25>` from `live_mt6855_beryl.dts:5834-5835`).
  - **Mainline gap (`drivers/clk/mediatek/clk-mt6855-peri.c:499-532`):** **Measured** that `clk_mt6855_infracfg_ao_probe()` currently registers only stub clock index `0` (`ifrao_therm`), so indices `12`/`22`/`25` do not exist yet in the mainline clock provider.
- **`infracfg_ao` (`ccci-infracfg` syscon `0x10001000`), reset, and wakeup (`ccci_hif_dpmaif_v3.c:3296-3308, 3353-3372, 3671-3849`, `dpmaif_reg_v3.h:33-40`):**
  - `dpmaif_late_init` sets `INFRA_DPMAIF_CTRL_REG` (`0xC00`) `DPMAIF_IP_BUSY_MASK` (`0x3 << 12`) and clears `BIT(13)` (`MD to AP wakeup event`).
  - `dpmaif_start` sets `infracfg_ao + 0x0208` `BIT(15)` (bus protection/enable); `dpmaif_hw_reset` (`hw_reset_ver == 0`) clears `0x0208 BIT(15)` and toggles `INFRA_RST0/1_REG_PD` (`0x150`/`0x154` `BIT(2)`) and `INFRA_RST0/1_REG_AO` (`0x140`/`0x144` `BIT(6)`), whereas `dpmaif_hw_reset_v1` (`hw_reset_ver == 1` in `live_mt6855_beryl.dts:5840`) uses `dpmaif_reset_pd_base + 0xF50/0xF54 BIT(22)` and `infracfg_ao + 0x130/0x134 BIT(0)` (**Inferred**; exact `hw-reset-ver` property on KingKong 11 DT is **Unknown**).
- **Power, interconnect, and DMA mask:**
  - `dpmaif_ctrl->plat_val.md_gen` and `ccci-infracfg` are read from `mediatek,mddriver` (`ccci_hif_dpmaif_v3.c:4126-4133`); `MD1` power domain and `MD` SRAM/EMI-MPU must already be active (post-HS3).
  - Interconnect `"icc-mdspd-bw"` is parsed for QoS/DVFS (**Measured** in `ccci_dpmaif.ko` strings; **Inferred** optional for initial low-rate bring-up).
  - DMA mask: `DMA_BIT_MASK(36)` (`ccci_hif_dpmaif_v3.c:4085`; descriptors support up to 40-bit `32 + 8` addresses).
  - Resume wakeup check uses `arm_smccc_smc(MTK_SIP_KERNEL_CCCI_CONTROL=0xc2000505, MD_CLOCK_REQUEST, MD_WAKEUP_AP_SRC, WAKE_SRC_HIF_DPMAIF, ...)` (`ccci_hif_dpmaif_v3.c:4289-4291`).

### 2. DL BAT / FRG BAT / PIT ring layout (`ccci_hif_dpmaif_v3.c`, `dpmaif_bat_v3.c`)

- **Queue count & sizes (`ccci_hif_dpmaif_v3.h:25, 30-56`, `ccci_hif_dpmaif_v3.c:4062-4074`):**
  - `DPMAIF_RXQ_NUM = 1` (single HW DL PIT queue `rxq[0]` + shared `bat_req` + `bat_frag`).
  - KingKong 11 DT configures `dl_bat_entry_size = 0x2000` (`8192`, **Measured** `MODEM-GPS-NFC.md:23`; MiCode fallback is `16384`).
  - `dl_pit_entry_size = dl_bat_entry_size * 2` (`16384` entries; `16 B` each = `256 KiB`, cacheable `kmalloc` + `dma_map_single(..., DMA_TO_DEVICE)` + `dma_sync_single_for_cpu(..., DMA_FROM_DEVICE)` because `PIT_USING_CACHE_MEM` is enabled, **Measured** `"Using cacheable PIT memory"` string in `ccci_dpmaif.ko`, **Inferred** from `ccci_config.h:29`, `ccci_hif_dpmaif_v3.c:2965-2976, 1580-1604`).
  - `dl_bat_size = dl_bat_entry_size * 8` (`64 KiB` coherent DMA ring for both `bat_req` and `bat_frag`).
  - Buffer sizes (`ccci_common_config.h:42-56`, `ccci_hif_dpmaif_v3.h:29-48`): with `HW_FRG_FEATURE_ENABLE`, `bat_req` skb data size = `128 * 13 = 1664 B` and `bat_frag` page-frag size = `128 * 15 = 1920 B` (`1664 + 1920 = 3584 B`); without FRG, `bat_req` = `3584 B`. `DPMAIF_HW_MTU_SIZE = 3080 B` (`3*1024 + 8`). `HW_BAT_REMAIN = 64 B`, `HW_BAT_RSVLEN = 0`, `HW_CHK_BAT_NUM = 62`, `HW_CHK_PIT_NUM = 124`, `HW_CHK_RB_PIT_NUM = 64`.
- **BAT / PIT ring index arithmetic (`ccci_hif_dpmaif_v3.c:1113-1159`, `dpmaif_bat_v3.c:107-131`):**
  - 3-index ring `(wr_idx, rd_idx, rel_idx)` in `[0, size - 1]`, capacity `size >= 2`, keeping one sentinel slot so `size - 1` entries are usable:
    - Wrap: `next(idx, cnt) = (idx + cnt) % size`.
    - `readable(size, rd, wr) = (wr >= rd) ? (wr - rd) : (size + wr - rd)`.
    - `writeable(size, rel, wr) = (wr < rel) ? (rel - wr - 1) : (size + rel - wr - 1)` (full when `0`).
    - `releasable(size, rel, rd) = (rel <= rd) ? (rd - rel) : (size + rd - rel)`.
    - Empty when `wr == rd == rel`.
  - **BAT refill (`dpmaif_bat_v3.c:433-519, 962-1010`):** initially populates `bat_size_cnt - 1` entries into `bat_req` and `bat_frag`, submits counts via `DPMAIF_PD_DL_BAT_ADD` (`BIT(31)` update, `BIT(16)` for frag), and polls HW read index in `DPMAIF_AO_DL_BAT_STA2` / `DPMAIF_AO_DL_FRGBAT_STA2`.
  - **PIT consumption (`ccci_hif_dpmaif_v3.c:1547-1760`):** polls HW write index from `DPMAIF_AO_DL_PIT_STA3 & 0x3ffff`, processes each MSG PIT + PD PIT(s) until `c_bit == 0`, advances `pit_rd_idx`, and releases consumed PIT count in batches (every `128` or at end) via `DPMAIF_PD_DL_PIT_ADD` (`BIT(31) | (cnt & 0x3ffff)`).

### 3. UL DRB ring layout (`ccci_hif_dpmaif_v3.c`, `dpmaif_drv_v3.c`)

- **Queues & Gen97 8-byte DRB size (`ccci_hif_dpmaif_v3.h:26, 52-58, 243`):**
  - `DPMAIF_TXQ_NUM = 4` (`txq[0..3]`), `DPMAIF_UL_DRB_ENTRY_SIZE = 2048` entries per queue.
  - **Critical Gen97 v3 layout (`ccci_hif_dpmaif_v3.h:56, 243-271`):** each DRB is **`8 B` (`2` × 32-bit words)** (`DPMAIF_UL_DRB_BYTE_SIZE = 8`, `DPMAIF_UL_DRB_ENTRY_WORD = 2`), total `16 KiB` coherent DMA per TXQ (**Measured** in stock `ccci_dpmaif.ko` `drv3_dpmaif_ul_update_drb_size` `bfxil w9, w1, #2, #16` = `size_bytes / 4`).
  - Hardware registers count UL DRBs in **4-byte words**:
    - `DPMAIF_PD_UL_CHNL{q}_CON1` stores `drb_size_bytes / 4` = `2048 * 2 = 4096` (`dpmaif_drv_v3.c:950-963`).
    - Doorbell `DPMAIF_ULQ_ADD_DESC_CH_n(q)` (`0xB0 + 4*q`) submits `send_cnt * 2` words (`ccci_hif_dpmaif_v3.c:2603-2604`, `dpmaif_drv_v3.c:307-340`).
    - HW read index read from `DPMAIF_AO_UL_CH{q}_STA >> 16` is divided by `2` (`ccci_hif_dpmaif_v3.c:1905-1906`, `dpmaif_drv_v3.c:289-296`).
  - **Packet framing (`ccci_hif_dpmaif_v3.c:2448-2582`):** every TX skb consumes `1` **MSG DRB** (`dtyp=1, c_bit=1`) followed by `1 + nr_frags` **PD DRB**s (`dtyp=0`; `c_bit=1` for all non-final segments, `c_bit=0` on the last segment). `tx_budget` starts at `2048` and triggers `TX_FULL` / `TX_IRQ` at `drb_size_cnt / 8` (`256`).

### 4. Descriptor bit fields (little-endian wire format)

- **DL BAT (`8 B`, `struct dpmaif_bat_t`, `ccci_hif_dpmaif_v3.h:138-142`):**
  - Word `0` (`+0x00`): `[31:0]` `p_buffer_addr` (`dma_addr[31:0]`).
  - Word `1` (`+0x04`): `[7:0]` `buffer_addr_ext` (`dma_addr[39:32]`), `[31:8]` `reserved`.
- **DL Normal PD PIT (`16 B`, `struct dpmaifq_normal_pit`, `ccci_hif_dpmaif_v3.h:70-86`):**
  - Word `0` (`+0x00`): `[0]` `packet_type` (`0=PD`), `[1]` `c_bit` (`0=last`, `1=more`), `[2]` `buffer_type` (`0=normal`, `1=frag`), `[15:3]` `buffer_id` (low 13 bits), `[31:16]` `data_len`.
  - Word `1` (`+0x04`): `[31:0]` `p_data_addr` (`dma_addr[31:0]`).
  - Word `2` (`+0x08`): `[31:0]` `data_addr_ext` (`[7:0]` = `dma_addr[39:32]`).
  - Word `3` (`+0x0c`): `[7:0]` `pit_seq`, `[10:8]` `h_bid` (combined 16-bit `bid = (h_bid << 13) | buffer_id`, `ccci_hif_dpmaif_v3.c:1380`), `[15:11]` `reserved2`, `[16]` `ig`, `[18:17]` `bi_f`, `[23:19]` `header_offset`, `[29:24]` `ulq_done`, `[31:30]` `dlq_done`.
- **DL MSG PIT (`16 B`, `struct dpmaifq_msg_pit`, `ccci_hif_dpmaif_v3.h:96-133`):**
  - Word `0` (`+0x00`): `[0]` `packet_type` (`1=MSG`), `[1]` `c_bit`, `[3:2]` `check_sum` (`0` -> `CHECKSUM_UNNECESSARY`), `[4]` `error_bit`, `[7:5]` `src_qid`, `[11:8]` `hpc_idx`, `[15:12]` `reserved`, `[23:16]` `channel_id` (netif/CCMNI index), `[26:24]` `network_type`, `[30:27]` `reserved2`, `[31]` `dp` (drop flag).
  - Word `1` (`+0x04`): `[15:0]` `count_l`, `[20:16]` `flow`, `[23:21]` `reserved3`, `[26:24]` `cmd`, `[31:27]` `hp_idx`.
  - Word `2` (`+0x08`): `[2:0]` `reserved4`, `[15:3]` `vbid`, `[17:16]` `pro`, `[23:18]` `reserved5`, `[31:24]` `hash`.
  - Word `3` (`+0x0c`): `[7:0]` `pit_seq`, `[10:8]` `h_bid`, `[15:11]` `reserved6`, `[16]` `ig`, `[19:17]` `reserved7`, `[21:20]` `mr`, `[22]` `reserved8`, `[23]` `ip` (`0=IPv4`, `1=IPv6`), `[29:24]` `ulq_done`, `[31:30]` `dlq_done`.
- **UL DRB PD (`8 B`, Gen97 `struct dpmaif_drb_pd`, `ccci_hif_dpmaif_v3.h:245-253`):**
  - Word `0` (`+0x00`): `[1:0]` `dtyp` (`0=PD`), `[2]` `c_bit` (`0=last`, `1=more`), `[7:3]` `reserved`, `[15:8]` `data_addr_ext` (`dma_addr[39:32]`), `[31:16]` `data_len`.
  - Word `1` (`+0x04`): `[31:0]` `p_data_addr` (`dma_addr[31:0]`).
- **UL DRB MSG (`8 B`, Gen97 `struct dpmaif_drb_msg`, `ccci_hif_dpmaif_v3.h:259-271`):**
  - Word `0` (`+0x00`): `[1:0]` `dtyp` (`1=MSG`), `[2]` `c_bit` (`1`), `[15:3]` `reserved`, `[31:16]` `packet_len`.
  - Word `1` (`+0x04`): `[15:0]` `count_l` (`0x1000` when `skb->mark & 0x80000000` else `0`), `[23:16]` `channel_id` (`ccmni_idx`), `[26:24]` `network_type` (`0`), `[27]` `r`, `[28]` `ipv4` (`1` for IPv4 `CHECKSUM_PARTIAL`), `[29]` `l4` (`1` for IPv4/IPv6 `CHECKSUM_PARTIAL`), `[31:30]` `rsv`.
- **LHIF header (`4 B`, `struct lhif_header`, `mtk_ccci_common.h:86-93`):**
  - `[15:0]` `pdcp_count`, `[19:16]` `flow`, `[22:20]` `f`, `[23]` `reserved`, `[28:24]` `netif`, `[31:29]` `nw_type`.

### 5. Interrupt sources (`dpmaif_arch_v3.h:280-330`, `ccci_hif_dpmaif_v3.c:2644-2935, 4196`)

- **GIC SPI lines (`MODEM-GPS-NFC.md:23`, `live_mt6855_beryl.dts:5830`):** `interrupts[0]` = **SPI `238`** (`0xee`, `IRQ_TYPE_LEVEL_HIGH`, claimed via `irq_of_parse_and_map(node, 0)`), `interrupts[1]` = **SPI `259`** (`0x103`, unused by `ccci_hif_dpmaif_v3.c` when `DPMAIF_RXQ_NUM == 1`; exact hardware routing of SPI 259 vs DLQ1/LRO is **Unknown**).
- **L2 UL (`DPMAIF_PD_AP_UL_L2TISAR0` `pd_misc+0x00`, mask `ao_ul+0x80` set/clr `0x88/0x84`, `dpmaif_arch_v3.h:281-310`):**
  - `[4:0]` `UL_INT_QDONE` (per-TXQ completion; `dpmaif_irq_tx_done` masks queue IRQ and schedules 500 µs `hrtimer` + `dpmaif_tx_done_kernel_thread`, `ccci_hif_dpmaif_v3.c:2681-2709`).
  - `[9:5]` `UL_INT_EMPTY` (DRB empty, unmasked=masked in `AP_UL_L2INTR_En_Msk`).
  - `[14:10]` `UL_INT_MD_NOTRDY` (MD URB/meta not ready; logged as info).
  - `[19:15]` `UL_INT_PWR_NOTRDY` (MD auto-power-on wake; logged as info).
  - `[24:20]` `UL_INT_LEN_ERR` (DRB length error).
- **L2 DL (`DPMAIF_PD_AP_DL_L2TISAR0` `pd_misc+0x50`, mask `ao_ul+0x90` set/clr `0x98/0x94`, `dpmaif_arch_v3.h:312-326`):**
  - `[0]` `DPMAIF_DL_INT_QDONE` (`dpmaif_irq_rx_done` masks DL done IRQ and schedules `dpmaif_rxq0_task` hi-tasklet -> `dpmaif_rxq0_work`, `ccci_hif_dpmaif_v3.c:2669-2679`).
  - `[1]` `SKB_LEN_ERR`, `[2]` `BATCNT_LEN_ERR`, `[3]` `PITCNT_LEN_ERR`, `[5:4]` `DL_INT_EMPTY`, `[6]` `MTU_ERR`. (`AP_DL_L2INTR_En_Msk = BIT(0) | BIT(1) | BIT(6)`.)
- **L1 & IP_BUSY:** `DPMAIF_AO_UL_AP_L1TIMR0` (`ao_ul+0x8c`) masks `BIT(9)|BIT(10)|BIT(15)|BIT(16)` (`dpmaif_drv_v3.c:899-900`); `DPMAIF_PD_AP_IP_BUSY` (`pd_misc+0x60`) is W1C cleared in `dpmaif_irq_cb` and `tx_done` (`dpmaif_drv_v3.c:350-355`).

### 6. CCMNI to netdev mapping (`port_net.c`, `port_cfg.c`, `ccmni.ko`, `t7xx_netdev.c`)

- **Stock CCMNI channel mapping (`port_net.c:37-226`, `port_cfg.c:289-355`, `ccci_core.h:330-467`):**
  - Stock registers `21` network ports (`ccmni0..ccmni7`, `ccmni9..ccmni20`, `ccmni-lan` at index `21`; index `8` is an unused replica slot).
  - Over DPMAIF (`MD1_NET_HIF`), `ccci_hif_dpmaif_v3.c:1284, 1489-1491` reads `msg_pit.channel_id` as the `ccmni_idx` (`0..21`) and prepends `struct lhif_header { netif = ccmni_idx }` (unlike `CLDMA` / `char` ports which use `16 B` `struct ccci_header`). On TX, `ccmni_send_pkt()` (`port_net.c:262-268`) pushes a `16 B` `ccci_header` with `data[0] = ccmni_idx`, which `dpmaif_tx_send_skb()` (`ccci_hif_dpmaif_v3.c:2507-2517`) immediately strips and encodes into `drb_msg.channel_id = ccmni_idx`.
  - In `ccmni.ko` (**Measured** disassembly of `ccmni_rx_callback` `@0xc4c`), `ccmni_idx < 32` selects `ccmni_inst[ccmni_idx]`, sets `skb->protocol` from `skb->data[0] & 0xf0` (`0x60` -> `ETH_P_IPV6`, else `ETH_P_IP`), and delivers raw IP (`ARPHRD_NONE`, `IFF_POINTOPOINT | IFF_NOARP`).
- **Mainline `wwan` netdev mapping (`t7xx_netdev.c:222-355`):**
  - Instead of out-of-tree `ccmni0..20` Ethernet-headered devices, mainline uses `wwan_register_ops(dev, &ccmni_wwan_ops, ctlb, 0)`, which automatically creates **`wwan0`** (`if_id = 0`, matching `msg_pit.channel_id == 0`) with `ARPHRD_NONE`, `IFF_POINTOPOINT | IFF_NOARP`, `NETIF_F_SG | NETIF_F_HW_CSUM | NETIF_F_RXCSUM | NETIF_F_GRO`, and NAPI (`t7xx_dpmaif_napi_rx_poll`), plus additional PDN links (`if_id = 1..20`) created on demand via `rtnl` `WWAN` netlink (`ip link add wwan0.1 ...` / ModemManager).

### 7. Upstream `t7xx` reuse vs Gen97 / MT6855 deltas

| Component | Directly reusable from `drivers/net/wwan/t7xx/` | Gen97 / MT6855 SoC-specific (must NOT copy verbatim) |
|---|---|---|
| **DL BAT & PIT descriptors** | `struct dpmaif_bat`, `struct dpmaif_pit` (`t7xx_hif_dpmaif.h:60-63`, `t7xx_hif_dpmaif_rx.h:31-96`) bit layout, `h_bid` + `buffer_id`, `check_sum`, `pit_seq`, BAT/FRG/PIT state machine (`t7xx_hif_dpmaif_rx.c`) | `DPMAIF_RXQ_NUM = 1` vs `t7xx` `2`; KingKong 11 `dl_bat_entry_size = 8192`, `pit_size = 16384` (cacheable PIT in stock, coherent DMA in `t7xx`); `t7xx` uses `DPMAIF_DL_DLQPIT_*` (`+0x900`) and `HPC` (`+0x600`) whereas `ccci_hif_dpmaif_v3.c` uses `DPMAIF_PD_DL_PIT_*` (`+0x120`) and `DPMAIF_AO_DL_PIT_STA3`; `channel_id` is full 8-bit in v3 (`t7xx` masks `GENMASK(4, 0)`) |
| **UL DRB ring & descriptors** | Ring arithmetic (`t7xx_hif_dpmaif.c:35-56`), TX kthread/workqueue pattern, TX budget `TX_FULL`/`TX_IRQ` backpressure | **8-byte (2-word) DRB vs `t7xx` 16-byte (4-word) DRB** (`t7xx_dpmaif.h:25` vs `ccci_hif_dpmaif_v3.h:243-271`), `DPMAIF_TXQ_NUM = 4` vs `5`, `data_addr_ext` in word 0 `[15:8]` (not word 2), `drb_size/4` and `send_cnt * 2` word counts in HW doorbell |
| **MMIO, clocks, reset, IRQ** | `DPMAIF_AO_BASE` (`0x10014000`) & `DPMAIF_PD_BASE` (`0x1022d000`) internal register offsets (`t7xx_reg.h:161-236`) | Platform device (`reg[0..3]` incl. `0x1022c000` & `0x1022e000`), GIC SPI `238`, `3` `infracfg_ao` clocks + `0xC00`/`0x208`/`0x140..0x154` syscon reset, **omit** `DPMAIF_PORT_MODE_PCIE` (`BIT(30)`), `DPMAIF_PCIE_MODE_SET_VALUE` (`0x55`), and `t7xx_pcie_mac` |
| **`wwan` netdev & NAPI** | `t7xx_netdev.c` (`wwan_register_ops`, `ARPHRD_NONE`, NAPI on dummy netdev, `NETIF_F_HW_CSUM`/`RXCSUM`/`SG`) | Remove `t7xx_pci_dev` / `pm_runtime` PCIe sleep locks; strip `ccci_header` only if `t7xx_ccmni` path keeps `ccci_header` (`needed_headroom` vs direct `channel_id` metadata) |

### 8. Bring-up plan: HS3 completion to `wwan0` with IP (`2026-12-17`)

#### Exact bring-up order (only after `#94` reboot root-cause & `#96` HS1–HS3 pass)
1. **Handshake completion (`mtk-ccci-hs`, `#96`):** MD1 completes `HS1 -> HS2 -> HS3` (`MTK_CCCI_HS_READY`), with any required `CCCI_FS` (`14/15` Q4) NVRAM reads served.
2. **Control & AT/MIPC WWAN ports (`wwan_core`):** Register `WWAN_PORT_AT` (`/dev/wwan0at0` on `CCCI_UART2` `10/12` Q5, plus `n_gsm` if `MOLY` mandates CMUX) and `WWAN_PORT_MIPC` (`/dev/wwan0mipc0` on `CCCI_MIPC0` `214/215` Q5).
3. **DPMAIF v3 platform init:** Expose the 3 `infracfg_ao` DPMAIF gates (`12, 22, 25`) in `clk-mt6855-peri.c`, map `reg[0..3]`, claim SPI `238` (IRQ disabled), allocate cache-coherent/coherent `BAT` (`8192`), `FRG BAT` (`8192`), `PIT` (`16384`), and `4 × DRB` (`2048 × 8 B`) rings, initialize `infracfg_ao + 0x208 BIT(15)` + `0xC00`, run `drv3_dpmaif_common_hw_init()`, `intr_hw_init()`, `rx_hw_init()`, `bat_hw_init()` + `bat_start()`, `tx_hw_init()`, `hw_init_done()`, and enable SPI `238`.
4. **Register `wwan0` netdev (`wwan_register_ops`):** Register `ccmni_wwan_ops` on the platform device so `wwan_core` creates `wwan0` (`if_id = 0`) with `ARPHRD_NONE` and NAPI RX poll (`dpmaif_rx_start` -> `napi_gro_receive`).
5. **SIM1 check & network registration (via `/dev/wwan0at0` or MIPC):**
   - `AT+CPIN?` -> `+CPIN: READY` (verify SIM1 detected; unlock PIN only if needed).
   - `AT+CSQ` / `AT+CESQ` -> valid RSSI/RSRP (not `99,99`).
   - `AT+CEREG?` / `AT+C5GREG?` -> status `1` (home) or `5` (roaming).
6. **PDP context attach via AT (or MIPC fallback) & `wwan0` IP setup:**
   - Configure PDP context `cid=1`: `AT+CGDCONT=1,"IP","<carrier_apn>"` (or `"IPV4V6"`), verify with `AT+CGDCONT?`.
   - Activate PDP context: `AT+CGACT=1,1`, then query assigned address with `AT+CGPADDR=1` (and DNS via `AT+CGCONTRDP=1`).
   - If `MOLY.NR15.R3.MP.V207` does not bind `cid=1` to `ccmni0` (`if_id=0`) automatically on `AT+CGACT=1,1`, issue the MediaTek data-call bind command (AT or MIPC over `/dev/wwan0mipc0`; exact command is **Unknown** — see below).
   - Configure Linux `wwan0`: `ip link set wwan0 up`, `ip addr add <ip>/32 dev wwan0`, `ip route add default dev wwan0`, add DNS from `AT+CGCONTRDP=1`, and verify `ping -I wwan0 <carrier DNS> -c 3`.

#### Single smallest live step (after `#94` + `#96` pass, with owner go) & pass criteria
- **Smallest live step:** Do NOT bring up TX/RX or PDP first. Once `HS3` reaches `MTK_CCCI_HS_READY` and `clk-mt6855-peri.c` exposes the 3 DPMAIF clocks, load a read/init-only `mtk-dpmaif-probe` step that enables the clocks, maps `0x10014000`/`0x1022d000`/`0x1022c000`/`0x1022e000`, reads `DPMAIF_PD_AP_CODA_VER` (`0x1022d46c`), `L2TISAR0`/`L2TIMR0`, and `INFRA_DPMAIF_CTRL_REG` (`0x10001c00`), allocates `BAT`/`PIT`/`DRB` rings without registering `wwan0` or transmitting packets, runs `hw_init_done()`, and verifies `SPI 238` produces `0` error IRQs (`SKB_LEN_ERR`/`MTU_ERR`/`UL_LEN_ERR`) before cleanly stopping and releasing resources on `rmmod`.
- **Pass criteria:**
  1. `0` Oops, `0` SErrors, `0` EMI-MPU faults, and `DPMAIF_PD_AP_CODA_VER` reads non-zero/valid.
  2. `DPMAIF_PD_DL_BAT_INIT` & `DPMAIF_PD_DL_PIT_INIT` clear `BIT(31)` (HW init handshake completes without timeout), and `AO_DL_BAT_STA2` / `AO_DL_PIT_STA3` reflect initialized ring pointers.
  3. Zero spurious L2 error interrupts on `SPI 238` during a `2 s` idle window, and clean `rmmod` leaves the device stable.

#### Explicit Unknowns for `#97`
- **Root cause of `2026-12-17 16:55:49` reboot (`#94`)** and whether `MOLY.NR15.R3.MP.V207` reaches `HS3` without an active `ccci_fsd` NVRAM responder (`#96`).
- **KingKong 11 DT `dpmaif@10014000` `hw-reset-ver` and `mediatek,dpmaif_cap` values** (whether LRO/2RXQ/PIT_DEG bits are set on KingKong 11 stock DT, and exact role of `SPI 259` vs `SPI 238`).
- **PDP-to-`ccmni0` binding in `MOLY.NR15.R3.MP.V207`:** whether `AT+CGACT=1,1` alone routes `cid=1` IPv4/IPv6 traffic onto `msg_pit.channel_id = 0` (`wwan0`) or whether a vendor AT command (`AT+CGDATA="M-CCMNI",1` / `AT+EPDN`) or MIPC (`ttyCMIPC0` `/dev/wwan0mipc0`) request is mandatory.
- **PIT register block variant on KingKong 11 `ccci_dpmaif.ko`:** whether `ccci_dpmaif_hif_init_v3` uses legacy `NRL2_DPMAIF_DL_PIT_INIT` (`pd_dl+0x20`) vs `t7xx` `DL_DLQPIT_INIT` (`0x1022d900`), and whether `header_offset` in PD PIT is non-zero (`REFINE_BAT_OFFSET_REMOVE` vs `GET_HEADER_OFFSET_FROM_PIT`).

### 9. Host-side helpers & verification (`#97`)

- [`drivers/soc/mediatek/mtk-dpmaif-desc.h`](../../drivers/soc/mediatek/mtk-dpmaif-desc.h) & [`drivers/soc/mediatek/mtk-dpmaif-desc.c`](../../drivers/soc/mediatek/mtk-dpmaif-desc.c) (`CONFIG_MTK_DPMAIF_DESC`, `depends on MTK_CCCI_HS`, `default n`): pure, hardware-free DL BAT/PIT & Gen97 8-byte UL DRB pack/parse helpers, LHIF header pack/parse, CCMNI-to-CCCI channel mapping, 3-pointer ring arithmetic with wrap and full/empty detection, and TX/RX checksum/length validation.
- [`Documentation/kingkong-11/tests/test_mtk_dpmaif_desc.py`](tests/test_mtk_dpmaif_desc.py): compiles `mtk-dpmaif-desc.c` with `-Wall -Wextra -Werror` against host `<linux/*.h>` shims and tests all descriptor fields, 8-byte DRB word conversion, ring wrap & full/empty transitions, checksum/length validation, malformed inputs, and Kconfig/Makefile/purity constraints against synthetic fixtures only.

### 10. INFRACFG_AO DPMAIF & CCIF clock gates and reset table (`2026-12-17`, `#97`)

> **Scope:** Host-side source/binary analysis, `clk-mt6855-peri.c` gate registration, unit tests, and compile checks only. **No live module load, no `/dev/mem`, no SMC/MMIO access, and no hardware test** is authorized here; `#97` remains **OPEN**. KingKong 11's stock DTB (`vendor_boot_a`) is unavailable on the build host, so `<&infracfg_ao N>` DT consumer indices are marked **Inferred** from `MiCode/Xiaomi_Kernel_OpenSource` (`beryl-u-oss`, commit `68abb8434dd5635733d04d015fa36fc6a6286fc0`) and `beryl-mainline-linux/kernel/dts/live_mt6855_beryl.dts`, while gate names and driver register operations present in `/mnt/stockref-dlkm/lib/modules/{clk-dbg-mt6855,ccci_dpmaif,ccci_ccif}.ko` are marked **Measured**.

#### INFRACFG_AO clock-gate table (`0x10001000`, `mtk_clk_gate_ops_setclr`)

All gates below use `set`/`clr`/`sta` semantics (writing `1` to `clr_ofs` clears the gate bit to unmask/enable; writing `1` to `set_ofs` sets the bit to mask/disable; `sta_ofs` bit `== 0` indicates enabled).

| Subsystem | DT `clock-names` | Index (`<&infracfg_ao N>`) | Gate name | Register bank (`set` / `clr` / `sta`) | Bit | Evidence class & citations |
|---|---|---|---|---|---|---|
| LVTS (preserved stub) | `—` | `0` | `ifrao_therm` | Fixed `26 MHz` stub (no MMIO touch) | `—` | **Measured** (`clk-mt6855-peri.c:493-531`, `clk-dbg-mt6855.ko`); **Inferred** (`mt6855-clk.h:200`, `clk-mt6855-bus.c:99-100` `IFRAO0` `BIT(10)`) |
| CCIF (`ccifdriver`) | `infra-ccif1-ap` | `4` (**Inferred**) | `ifrao_ccif1_ap` | `IFRAO1` (`0x88` / `0x8c` / `0x94`) | `12` | **Measured** (`clk-dbg-mt6855.ko`, `ccci_ccif.ko`, `mtk-md1-boot.c:78`); **Inferred** (`mt6855-clk.h:204`, `clk-mt6855-bus.c:28-32,108-109`, `ccci_hif_ccif.c:82,2025-2036,2242-2251`, `live_mt6855_beryl.dts:5853-5854`) |
| CCIF (`ccifdriver`) | `infra-ccif1-md` | `5` (**Inferred**) | `ifrao_ccif1_md` | `IFRAO1` (`0x88` / `0x8c` / `0x94`) | `13` | **Measured** (`clk-dbg-mt6855.ko`, `ccci_ccif.ko`, `mtk-md1-boot.c:78`); **Inferred** (`mt6855-clk.h:205`, `clk-mt6855-bus.c:28-32,110-111`, `ccci_hif_ccif.c:83`, `live_mt6855_beryl.dts:5853-5854`) |
| CCIF (`ccifdriver`) | `infra-ccif-ap` | `6` (**Inferred**) | `ifrao_ccif_ap` | `IFRAO1` (`0x88` / `0x8c` / `0x94`) | `23` | **Measured** (`clk-dbg-mt6855.ko`, `ccci_ccif.ko`, `mtk-md1-boot.c:78`); **Inferred** (`mt6855-clk.h:206`, `clk-mt6855-bus.c:28-32,112-113`, `ccci_hif_ccif.c:80`, `live_mt6855_beryl.dts:5853-5854`) |
| CCIF (`ccifdriver`) | `infra-ccif-md` | `8` (**Inferred**) | `ifrao_ccif_md` | `IFRAO1` (`0x88` / `0x8c` / `0x94`) | `26` | **Measured** (`clk-dbg-mt6855.ko`, `ccci_ccif.ko`, `mtk-md1-boot.c:78`); **Inferred** (`mt6855-clk.h:208`, `clk-mt6855-bus.c:28-32,116-117`, `ccci_hif_ccif.c:81`, `live_mt6855_beryl.dts:5853-5854`) |
| DPMAIF (`dpmaif`, bus clock) | `infra-dpmaif-blk-clk` | `12` (**Inferred**) | `ifrao_cldmabclk` | `IFRAO2` (`0xa4` / `0xa8` / `0xac`) | `3` | **Measured** (`clk-dbg-mt6855.ko`, `ccci_dpmaif.ko` `"infra-dpmaif-blk-clk"`); **Inferred** (`mt6855-clk.h:212`, `clk-mt6855-bus.c:34-38,125-126`, `ccci_hif_dpmaif_v3.c:88,3351,4135`, `ccci_hif_dpmaif_comm.c:48-108`, `live_mt6855_beryl.dts:5834-5835`) |
| CCIF (`ccifdriver`) | `infra-ccif5-md` | `15` (**Inferred**) | `ifrao_ccif5_md` | `IFRAO3` (`0xc0` / `0xc4` / `0xc8`) | `10` | **Measured** (`clk-dbg-mt6855.ko`, `ccci_ccif.ko`, `mtk-md1-boot.c:79`); **Inferred** (`mt6855-clk.h:215`, `clk-mt6855-bus.c:40-44,132-133`, `ccci_hif_ccif.c:85`, `live_mt6855_beryl.dts:5853-5854`) |
| DPMAIF (`dpmaif`) | `infra-dpmaif-clk` | `22` (**Inferred**) | `ifrao_dpmaif_main` | `IFRAO3` (`0xc0` / `0xc4` / `0xc8`) | `26` | **Measured** (`clk-dbg-mt6855.ko`, `ccci_dpmaif.ko` `"infra-dpmaif-clk"`); **Inferred** (`mt6855-clk.h:222`, `clk-mt6855-bus.c:40-44,146-147`, `ccci_hif_dpmaif_v3.c:87,3351,4135`, `ccci_hif_dpmaif_comm.c:48-108`, `live_mt6855_beryl.dts:5834-5835`) |
| CCIF (`ccifdriver`) | `infra-ccif4-md` | `24` (**Inferred**) | `ifrao_ccif4_md` | `IFRAO3` (`0xc0` / `0xc4` / `0xc8`) | `29` | **Measured** (`clk-dbg-mt6855.ko`, `ccci_ccif.ko`, `mtk-md1-boot.c:79`); **Inferred** (`mt6855-clk.h:224`, `clk-mt6855-bus.c:40-44,150-151`, `ccci_hif_ccif.c:84`, `live_mt6855_beryl.dts:5853-5854`) |
| DPMAIF (`dpmaif`) | `infra-dpmaif-rg-mmw-clk` | `25` (**Inferred**) | `ifrao_dpmaif_26m_set` | `IFRAO4` (`0xe0` / `0xe4` / `0xe8`) | `17` | **Measured** (`clk-dbg-mt6855.ko`, `ccci_dpmaif.ko` `"infra-dpmaif-rg-mmw-clk"`); **Inferred** (`mt6855-clk.h:225`, `clk-mt6855-bus.c:46-50,153-154`, `ccci_hif_dpmaif_v3.c:89,3351,4135`, `ccci_hif_dpmaif_comm.c:48-108`, `live_mt6855_beryl.dts:5834-5835`) |

- **Notes on unadded clocks:**
  - `ifrao_cldmabclk` (`12`) is the confirmed DPMAIF/CLDMA bus gate (`infra-dpmaif-blk-clk`). Unreferenced `infracfg_ao` gates (`1..3`, `7`, `9..11`, `13`, `14` `ccif5_ap`, `16..19` `ccif2/3` — `ccif2` is `ccci_scp` only in `live_mt6855_beryl.dts:5904`, `20`, `21`, `23` `ccif4_ap`, `26` `mem_sub_ck`) and `topckgen` `dpmaif_main_sel` (`CLK_CFG_10` `0x00b0` in `clk-mt6855.c:66,1510-1514`, unreferenced by `dpmaif@10014000`) are omitted as non-confirmed / speculative.
  - Because `topckgen` in `clk-mt6855-peri.c` does not yet expose `axi_ck`, `dpmaif_main_ck`, or `f26m_ck` (`clk-mt6855.c:411-414,453-454`), the 9 `ifrao` gates parent onto `"clk26m"` (matching `perao_clks` and `mminfra_config_clks` in `clk-mt6855-peri.c`).

#### DPMAIF & CCIF reset / control registers (`infracfg_ao` `0x10001000` vs `infracfg` `0x1020e000`)

| Block base | Offset | Bits / Value | Semantics | Evidence class & citations |
|---|---|---|---|---|
| `infracfg` (`0x1020e000`, `mediatek,infracfg`) | `0xf50` / `0xf54` | `BIT(26)` (`0x04000000`) | **CCIF0 HW reset (`ccif_hw_reset_ver == 1`):** write `BIT(26)` to `0xf50` (assert) then `0xf54` (deassert) before clearing CCIF SRAM and writing `"nbrt"` (`mtk-md1-boot.c:91-93,605-610`). Note: resides on `infracfg` `0x1020e000`, not `infracfg_ao` `0x10001000`. | **Measured** (`ccci_ccif.ko` `ccci_reset_ccif_hw` `0x26bc..0x2700`); **Inferred** (`ccci_hif_ccif.c:1838-1845,2317-2339`, `live_mt6855_beryl.dts:5850-5851`) |
| `infracfg_ao` (`0x10001000`, `ccci-infracfg`) | `0x150` / `0x154` | `BIT(8)` (`0x100`) | **CCIF0 HW reset fallback (`ccif_hw_reset_ver == 0`):** write `BIT(8)` to `0x150` (assert) then `0x154` (clear). | **Measured** (`ccci_ccif.ko` `0x2704..0x2718`); **Inferred** (`ccci_hif_ccif.c:1846-1866`) |
| `infracfg_ao` (`0x10001000`, `ccci-infracfg`) | `0xbf0` | `0xf7ff` | **CCIF4/5 power-off W1C (`ap_plat_info == 6855` or `ccif_hw_reset_ver == 1`):** `ccif_set_clk_off` writes `0xf7ff` before disabling `ccif_clk_table[]`. | **Measured** (`ccci_ccif.ko` `ccif_set_clk_off` `0xb968..0xb9a4`); **Inferred** (`ccci_hif_ccif.c:2043-2061`) |
| `infracfg_ao` (`0x10001000`, `ccci-infracfg`) | `0xc00` (`INFRA_DPMAIF_CTRL_REG`) | `BIT(12)` set, `BIT(13)` clr | **DPMAIF IP_BUSY / MD->AP wakeup init:** `dpmaif_late_init` sets `DPMAIF_IP_BUSY_MASK` (`0x3 << 12`) and clears `BIT(13)` (`reg_val \|= (0x3 << 12); reg_val &= ~(1 << 13)`). | **Measured** (`ccci_dpmaif.ko` `0xc74/0xc8c`, `0x15798/0x157b0`); **Inferred** (`dpmaif_reg_v3.h:39-40`, `ccci_hif_dpmaif_v3.c:3297-3308`) |
| `infracfg_ao` (`0x10001000`, `ccci-infracfg`) | `0x208` | `BIT(15)` (`0x8000`) | **DPMAIF infra bus enable / reset quiesce:** `dpmaif_start` sets `BIT(15)` after enabling `g_clk_tbs`; `dpmaif_hw_reset` and `dpmaif_hw_reset_v1` clear `BIT(15)` and wait `500 us` before asserting resets. | **Measured** (`ccci_dpmaif.ko` `dpmaif_hw_reset_v1` `0x11040..0x1109c`); **Inferred** (`ccci_hif_dpmaif_v3.c:3353-3372,3678-3698,3777-3797`) |
| `infracfg` (`0x1020e000`) + `infracfg_ao` (`0x10001000`) | `0x1020e000 + 0xf50/0xf54` (`BIT(22)`), `0x10001000 + 0x130/0x134` (`BIT(0)`) | `BIT(22)` PD, `BIT(0)` AO | **DPMAIF HW reset v1 (`hw_reset_ver == 1`):** clear `0x208 BIT(15)` -> assert PD `0x1020e000+0xf50 BIT(22)` -> assert AO `0x10001000+0x130 BIT(0)` -> clear AO `0x134 BIT(0)` -> clear PD `0x1020e000+0xf54 BIT(22)` (`500 us` delays). | **Measured** (`ccci_dpmaif.ko` `dpmaif_hw_reset_v1` `0x110b0..0x1123c`, `"hw_reset_ver"`); **Inferred** (`ccci_hif_dpmaif_v3.c:3771-3849,4041-4055`, `live_mt6855_beryl.dts:5840`) |
| `infracfg_ao` (`0x10001000`, `ccci-infracfg`) | `0x150/0x154` (`BIT(2)`), `0x140/0x144` (`BIT(6)`) | `BIT(2)` PD, `BIT(6)` AO | **DPMAIF HW reset v0 (`hw_reset_ver == 0`):** `INFRA_RST0/1_REG_PD` (`0x150/0x154 BIT(2)`) and `INFRA_RST0/1_REG_AO` (`0x140/0x144 BIT(6)`). | **Inferred** (`dpmaif_reg_v3.h:33-38`, `ccci_hif_dpmaif_v3.c:3671-3769`) |
| KK11 runtime DT properties | `hw_reset_ver`, `mediatek,ccif_hw_reset_ver`, `clocks` indices | `—` | **Unknown on live KK11 DTB** until `/sys/firmware/devicetree/base/soc/{dpmaif@10014000,ccifdriver@10209000}` is inspected on-device (note MiCode code reads `hw_reset_ver` / `mediatek,ccif_hw_reset_ver` while `live_mt6855_beryl.dts` uses hyphens). | **Unknown** (KK11 `vendor_boot_a` DTB unavailable on build host) |

#### What changed & first live step enabled (still NOT authorized here)

- **Driver (`drivers/clk/mediatek/clk-mt6855-peri.c`):** Expanded `clk_mt6855_infracfg_ao_probe()` (`MT6855_INFRACFG_AO_NR_CLK = 26`) preserving index `0` (`ifrao_therm`, fixed `26 MHz` stub) and registering the 9 confirmed `mtk_clk_gate_ops_setclr` gates (`ifrao_ccif1_ap` `4`, `ifrao_ccif1_md` `5`, `ifrao_ccif_ap` `6`, `ifrao_ccif_md` `8`, `ifrao_cldmabclk` `12`, `ifrao_ccif5_md` `15`, `ifrao_dpmaif_main` `22`, `ifrao_ccif4_md` `24`, `ifrao_dpmaif_26m_set` `25`) via `mtk_clk_register_gates()` over the shared `syscon` regmap (`device_node_to_regmap()`), with matching `mtk_clk_unregister_gates()` cleanup on error/remove.
- **Host tests (`Documentation/kingkong-11/tests/test_mt6855_infracfg_ao_clks.py`):** Verifies from source text that all 9 gates plus index `0` appear with the expected indices/offsets/shifts (and no speculative gates), checks global clock-name uniqueness across `clk-mt6855-peri.c` and `mt6855*.dts*`, and compiles/executes the extracted C gate table with `-Wall -Wextra -Werror`.
- **First live step now unblocked (pending `#94` reboot root-cause, `#96` HS3 pass, and explicit owner authorization):** Booting a kernel with this `clk-mt6855-peri.c` update allows DT consumers (`dpmaif@10014000`, `ccifdriver@10209000`) and a read/init-only `mtk-dpmaif-probe` module to resolve `devm_clk_get()` for `"infra-dpmaif-clk"`, `"infra-dpmaif-blk-clk"`, and `"infra-dpmaif-rg-mmw-clk"` (`12/22/25`) and inspect `/sys/kernel/debug/clk/clk_summary` + read `DPMAIF_PD_AP_CODA_VER` (`0x1022d46c`) after confirming the live KK11 DT `clocks` indices and `hw_reset_ver`.

### 11. Bounded DPMAIF v3 platform-probe resource setup & guarded integration (`2026-12-18`, `#97`)

> **Scope:** Read-only live stock DT inspection (`/sys/firmware/devicetree/base/soc/dpmaif@10014000`), GPL-derived platform-probe/doorbell/reset implementation (`drivers/soc/mediatek/mtk-dpmaif-plat.[ch]`), guarded integration into `drivers/soc/mediatek/mtk-md1-boot.c`, synthetic host verification, and `LLVM=1 W=1` module build only. **Zero live modem/MMIO/DMA/IRQ probe, zero `allow_md1_release=1`, zero `allow_dpmaif_probe=1`, zero `wwan` netdev registration, and zero PDP attach** (`#96` HS3 remains blocked on `sensitive:nvdata`/`protect-f` owner policy; `#97` remains **OPEN**).

#### Measured KingKong 11 `dpmaif@10014000` DT properties (`7.3.8-gbaaaa3604772`, read-only sysfs)

| DT Property | Measured Value on `KINGKONG_11` | Classification & Notes |
|---|---|---|
| `compatible` | `"mediatek,dpmaif"` | **Measured** (`/sys/firmware/devicetree/base/soc/dpmaif@10014000`) |
| `reg[0..3]` | `0x10014000`, `0x1022d000`, `0x1022c000`, `0x1022e000` (`0x1000` each) | **Measured** (matches `ccci_hif_dpmaif_v3.c:4145-4184`) |
| `interrupts` | `<0 0xee 4 0>`, `<0 0x103 4 0>` (SPI `238` + SPI `259`, `IRQ_TYPE_LEVEL_HIGH`) | **Measured** (`SPI 238` claimed via `of_irq_get(0)`; `SPI 259` routing remains **Unknown**) |
| `clocks` & `clock-names` | `<&infracfg_ao 22>` `"infra-dpmaif-clk"`, `<&infracfg_ao 12>` `"infra-dpmaif-blk-clk"`, `<&infracfg_ao 25>` `"infra-dpmaif-rg-mmw-clk"` (`phandle 3 = /syscon@10001000`) | **Measured** (settles §10 `infracfg_ao` clock index inference) |
| `mediatek,dpmaif_ver` / `dpmaif_cap` | `3` / `0x4` (`DPMAIF_CAP_PIT_DEG` only; `LRO=0`, `2RXQ=0`) | **Measured** (`ccci_hif_dpmaif_comm.h:24-26`, differs from beryl `0x4a`) |
| `hw_reset_ver` | `1` (requires `mediatek,infracfg` `0x1020e000` `0xF50/0xF54 BIT(22)` + `infracfg_ao` `0x130/0x134 BIT(0)`) | **Measured** (settles §10 unknown; matches `ccci_hif_dpmaif_v3.c:3771-3849,4041-4055`) |
| `dl_bat_entry_size` / `net_spd_ver` | `0x2000` (`8192`) / `7`, `interconnect-names = "icc-mdspd-bw"` | **Measured** (`dl_pit_entry_size = 16384` per `ccci_hif_dpmaif_v3.c:4070`) |

#### GPL-derived lifecycle, register offsets, and bounds (`MiCode/Xiaomi_Kernel_OpenSource` `beryl-u-oss`)

- **Resource setup (`mtk-dpmaif-plat.[ch]`, `CONFIG_MTK_DPMAIF_PLAT`, `default n`, `depends on MTK_DPMAIF_DESC`):**
  - Validates `dpmaif_ver == 3`, `hw_reset_ver` (`0` or `1`), `dl_bat_entry_size` (`[2, 0xFFFF]`, fallback `16384`), `dl_pit_entry_size == 2 * bat <= 0x3FFFF`, `ul_drb_entry_size` (`[2, 0x7FFF]` so `entries * 2 <= 0xFFFF`), `rxq_num == 1`, `txq_num` (`1..4`), and 32 MiB-aligned `md_bank0_base` within 34-bit MD remap span (`ccci_hif_dpmaif_v3.c:4018-4076`, `dpmaif_arch_v3.h:166,171,188,253`).
  - Acquires 3 clocks, maps `reg[0..3]` + `infracfg_ao` (`+ infracfg` when `hw_reset_ver == 1`), allocates bounded DMA rings (`PIT` cacheable `16 B * 16384 = 256 KiB` per `ccci_hif_dpmaif_v3.c:2965-2996`, coherent `BAT` / `FRG` `8 B * 8192 = 64 KiB` per `dpmaif_bat_v3.c:351-378`, `4 x DRB` `8 B * 2048 = 16 KiB` per `ccci_hif_dpmaif_v3.c:3114-3134`), and requests `SPI 238` with `IRQF_NO_AUTOEN`.
  - Executes `INFRA_DPMAIF_CTRL_REG` (`0xC00`: set `BIT(12)`, clear `BIT(13)`, `ccci_hif_dpmaif_v3.c:3297-3308`), clock enable (`ccci_hif_dpmaif_comm.c:75-108`), infra bus enable `0x0208 BIT(15)` (`ccci_hif_dpmaif_v3.c:3353-3367`), `CODA_VER` read (`pd_misc+0x6C`), SRAM clear (`pd_misc+0x94 BIT(0)`, bounded poll), `AP_MISC_CG_EN = 0x7F` (`pd_misc+0x68`), 8-register MD Bank0/1/4 bus remap (`ao_misc_sram+0x0C..0x28`, `dpmaif_drv_v3.c:810-888`), L1 mask (`ao_ul+0x8C`, `BIT(9,10,15,16)`), `DL_RESERVE_RW = 0xFF` (`pd_dl+0xA8`), UL/DL L2 IRQ init (`ao_ul+0x80..0x9C`, `pd_misc+0x00,0x50,0x60`), RX PIT/BAT/FRG init (`dpmaif_drv_v3.c:364-778`, `dpmaif_bat_v3.c:1023-1064`), TX DRB base/word-size (`4096` words) & ARB0 (`ao_ul_sram+0x10..0x48`, `ao_ul+0x1C`), `OVERWRITE_CFG` SRAM sync + `AO_UL_INIT_SET`/`AO_DL_INIT_SET` (`dpmaif_drv_v3.c:792-808`), and IRQ enable.
  - Exposes bounded doorbell & status helpers (`mtk_dpmaif_plat_add_dl_bat`, `add_dl_pit`, `add_ul_drb`, `read_dl_bat_ridx`, `read_dl_pit_widx`, `read_ul_drb_ridx`, `handle_irq`) with ring space checks, 8-byte DRB word conversion, and `-ETIMEDOUT` bounded register polls.
  - Reverses everything on any allocation/mapping/IRQ/timeout failure or `mtk_dpmaif_plat_teardown()` (`disable_irq`, L2 mask, UL/DL idle quiesce, `free_irq`, DMA free, clock disable, `hw_reset` v0/v1, `unmap_mmio`, `put_clks`).
- **Guarded integration (`drivers/soc/mediatek/mtk-md1-boot.c`):**
  - `CONFIG_MTK_MD1_BOOT` remains `default n` (`select MTK_DPMAIF_DESC`, `select MTK_DPMAIF_PLAT`).
  - Both `allow_md1_release=0` and `allow_dpmaif_probe=0` default to disabled (`0`). `mtk_md1_setup_dpmaif()` immediately returns `-EPERM` if either guard is `0`, runs only after `release_md1_and_verify_hs1()` returns `0` (`HS3` ready), uses `of_clk_get_by_name(dpmaif_np, ...)` and `of_find_device_by_node(dpmaif_np)` (`DMA_BIT_MASK(36)`), and `unmap_all_resources()` runs `mtk_md1_teardown_dpmaif()` before unmapping `infracfg_ao`/`infracfg`.
- **Remaining unknowns (unmeasured until live run):** live `DPMAIF_PD_AP_CODA_VER` value, `SPI 259` role, `NRL2_DPMAIF_DL_PIT_INIT` vs `DL_DLQPIT_INIT` on KK11 `ccci_dpmaif.ko`, and `AT+CGACT=1,1` vs vendor AT/MIPC `ccmni0` binding.
- **Exact next code step after this commit:** No new DPMAIF netdev (`wwan_register_ops` / `wwan0`) or NAPI/PDP code until (1) the owner resolves `#96` `sensitive:nvdata`/`protect-f` access so `HS3` completes, (2) a kernel containing `4f25cc23d` (`infracfg_ao` gates `12/22/25`) is booted (requiring a future owner-authorized reboot), and (3) one controlled `allow_md1_release=1 allow_dpmaif_probe=1` run verifies `DPMAIF_PD_AP_CODA_VER`, `BAT_INIT`/`PIT_INIT` clear `BIT(31)`, and `0` SPI `238` error IRQs. Only after that measurement passes should `wwan_register_ops()` (`wwan0`) + NAPI RX/TX data path be implemented.

### 12. Bounded WWAN/CCMNI netdev & NAPI skeleton (`2026-12-18`, `#97`)

> **Scope:** Host-side WWAN/CCMNI netdev and NAPI skeleton (`drivers/soc/mediatek/mtk-dpmaif-net.[ch]`), guarded integration into `drivers/soc/mediatek/mtk-md1-boot.c`, Kconfig/Makefile wiring, synthetic host tests (`-Wall -Wextra -Werror`), and `LLVM=1 W=1` module build only. **Zero live modem/DPMAIF probe, zero `insmod`, zero `allow_md1_release=1`, zero `allow_dpmaif_probe=1`, zero packet transmission, zero PDP attach, and zero carrier configuration** (`#96` HS3 remains blocked awaiting the owner's decision; `#97` remains **OPEN**).

#### GPL-derived WWAN/CCMNI & NAPI lifecycle (`drivers/net/wwan/`, `v7.3.8`)

| Component | Bounded behaviour & GPL citations | Status |
|---|---|---|
| Config & CCMNI bounds | `mtk_dpmaif_net_validate_cfg()` enforces `rxq_num == 1` (`mtk-dpmaif-desc.h:19`), `txq_num` `1..4` (`mtk-dpmaif-desc.h:20`), `max_links <= 22` (`MTK_DPMAIF_CCMNI_MAX`, excluding unused replica slot `8` per `mtk-dpmaif-desc.c:591-593`), `napi_budget` `1..256` (default `128`, `t7xx_netdev.h:33`), `txq_depth` `2..ul_drb_entry_size-1` (`2047` default for `2048`-entry ring), `mtu` `68..3000` (`CCMNI_MTU_MAX <= MTK_DPMAIF_HW_MTU_SIZE` `3080`, `t7xx_netdev.h:32`, `t7xx_netdev.c:228`), and `needed_headroom` `4..64` (default `16 B`, `t7xx_netdev.c:224`). | **Inferred** (GPL mainline `t7xx` + Gen97 DT `dl_bat_entry_size=0x2000` **Measured** in §11) |
| Dual-guard + probe gate | `mtk_dpmaif_net_register()` returns `-EPERM` if `!allow_md1_release_guard \|\| !allow_dpmaif_probe_guard`, and `-ENODEV` if `!plat->hw_initialized`. `mtk_md1_setup_dpmaif_net()` in `mtk-md1-boot.c` enforces the same guards + `ctx->dpmaif_active && ctx->dpmaif.hw_initialized && ctx->dpmaif_pdev`, is invoked only inside `if (allow_dpmaif_probe)` after `mtk_md1_setup_dpmaif()` succeeds, and passes `ops = NULL` (skeleton mode). | **Measured** (host C & static guard checks) |
| Dummy netdev & NAPI lifecycle | Allocates `alloc_netdev_dummy(0)` (`include/linux/netdevice.h:5051`, `t7xx_netdev.c:263`) and registers `netif_napi_add_weight(..., mtk_dpmaif_net_napi_poll, napi_budget)` (`t7xx_netdev.c:272`) **before** `wwan_register_ops(parent_dev, &mtk_dpmaif_wwan_ops, net, 0)` (`wwan_core.c:1337-1367`). `ndo_open`/`ndo_stop` refcount `napi_usr_refcnt` across active links (`0->1` calls `napi_enable()`, `1->0` calls `napi_synchronize()` + `napi_disable()`, `t7xx_netdev.c:47-115`), rejecting unbalanced closes safely. | **Inferred** (GPL mainline `wwan_core.c` / `t7xx_netdev.c`, verified under synthetic host shims) |
| Link & TX/RX queue skeleton | `setup()` configures `ARPHRD_NONE`, `IFF_POINTOPOINT \| IFF_NOARP`, `DEFAULT_TX_QUEUE_LEN` (`1000`, `include/net/pkt_sched.h:13`), `1 * HZ` watchdog, and `SG \| HW_CSUM \| RXCSUM \| GRO \| VLAN_CHALLENGED` (`t7xx_netdev.c:222-254`). `newlink()` rolls back `links[if_id]` if `register_netdevice()` fails; `dellink()` unregisters via `unregister_netdevice_queue(dev, head)` (`wwan_core.c:1213`). `ndo_start_xmit()` drops cleanly with `tx_dropped++` in skeleton mode (`allow_tx=false`, `tx_submit=NULL`) and enforces `txq_depth` + `NETDEV_TX_BUSY` stop/wake accounting; `ndo_tx_timeout()` uses `wwan_netdev_drvpriv(dev)`. | **Inferred** (GPL mainline `wwan_core.c` / `t7xx_netdev.c`, verified under synthetic host shims) |
| Reverse teardown & Kconfig | `mtk_md1_teardown_dpmaif()` calls `mtk_md1_teardown_dpmaif_net()` (`wwan_unregister_ops()` -> `napi_synchronize()`/`napi_disable()` -> `netif_napi_del()` -> `free_netdev(dummy_dev)`) **before** `mtk_dpmaif_plat_teardown()`. `CONFIG_MTK_DPMAIF_NET` is `default n` (`depends on MTK_DPMAIF_PLAT && NETDEVICES && WWAN`); `CONFIG_MTK_MD1_BOOT` stays `default n` (`select WWAN`, `select MTK_DPMAIF_NET`, `depends on NETDEVICES` and `GNSS \|\| GNSS = n`); `omnipha_mt6855_defconfig` stays untouched (`# CONFIG_WWAN is not set` in stock `/proc/config.gz`). | **Measured** (`olddefconfig`, `LLVM=1 W=1` build, `vermagic` check) |
| Unmeasured / Unknown | Live `wwan0` creation on `KINGKONG_11`, live `DPMAIF_PD_AP_CODA_VER`, `SPI 259` role, `NRL2_DPMAIF_DL_PIT_INIT` vs `DL_DLQPIT_INIT`, and PDP `AT+CGACT=1,1` vs vendor AT/MIPC `ccmni0` binding. | **Unknown** (pending `#96` HS3 + live DPMAIF probe) |

- **Exact next measurement after this commit:**
  1. Resolve `#96` `sensitive:nvdata`/`protect-f` owner policy so `HS3` completes (`MTK_CCCI_HS_READY`).
  2. Boot a kernel containing `4f25cc23d` (`infracfg_ao` gates `12/22/25`, requiring a future owner-authorized reboot) with `wwan.ko` + `mtk-dpmaif-{desc,plat,net,data}.ko` + `mtk-md1-boot.ko` (`vermagic = 7.3.8-gbaaaa3604772` or matching kernel).
  3. Run one controlled `allow_md1_release=1 allow_dpmaif_probe=1` probe (still without PDP attach or live TX traffic) to verify `DPMAIF_PD_AP_CODA_VER`, `BAT_INIT`/`PIT_INIT` completion, `0` SPI `238` L2 error IRQs, `ip link show wwan0` (`ARPHRD_NONE`, `NOARP`, `mtu 1500`), and clean `rmmod` teardown.

### 13. Bounded DPMAIF v3 RX/TX data path (`2026-12-18`, `#97`)

> **Scope:** Host-side bounded RX/TX data-path implementation (`drivers/soc/mediatek/mtk-dpmaif-data.[ch]`), L2 mask/unmask & IP_BUSY helpers (`mtk-dpmaif-plat.[ch]`), RX netdev delivery (`mtk-dpmaif-net.[ch]`), guarded integration (`drivers/soc/mediatek/mtk-md1-boot.c`), Kconfig/Makefile wiring, synthetic host tests (`-Wall -Wextra -Werror` + ASan/UBSan), and `LLVM=1 W=1` module build only. **Zero live modem/DPMAIF probe, zero `insmod`, zero `allow_md1_release=1`, zero `allow_dpmaif_probe=1`, zero packet transmission, zero PDP attach, and zero carrier configuration** (`#96` HS3 remains blocked awaiting the owner's decision; `#97` remains **OPEN**).

#### GPL-derived RX/TX data-path lifecycle (`drivers/net/wwan/t7xx/`, `v7.3.8`)

| Component | Bounded behaviour & GPL citations | Status |
|---|---|---|
| Dual-guard + probe gate | `mtk_dpmaif_data_init()` and `mtk_dpmaif_data_start()` immediately return `-EPERM` unless both `allow_md1_release_guard` and `allow_dpmaif_probe_guard` are `true`, and return `-ENODEV` unless `plat->hw_initialized` (`mtk_dpmaif_plat_probe_setup()` succeeded). `rx_poll`, `rx_unmask`, `tx_submit`, `tx_done`, and `refill_rx` remain inert (`-ENODEV`) until `start()` and immediately reject calls once `stop()` or `teardown()` sets `tearing_down`. | **Measured** (host C & static guard checks) |
| Ops ownership & L2 IRQ masks | `mtk_dpmaif_plat_probe_setup()`, `mtk_dpmaif_net_register()`, and `mtk_dpmaif_data_init()` store an owned `ops_copy` inside their state structs so `->ops` never dangles after setup returns. Added `mtk_dpmaif_plat_{mask,unmask}_dl_rx()`, `mtk_dpmaif_plat_{mask,unmask}_ul_tx()`, and `mtk_dpmaif_plat_clr_ip_busy()` (`t7xx_dpmaif.c:82-179`); `mtk_md1_dpmaif_irq_handler()` masks active DL/UL QDONE bits under `ctx->lock` before scheduling NAPI or `dpmaif_tx_work[q]`. | **Inferred** (GPL mainline `t7xx_dpmaif.c`, verified under synthetic host shims) |
| DL BAT/FRG ownership, PIT poll & RX delivery | `mtk_dpmaif_data_init()` populates `bat_cnt - 1` (`8191`) SKB slots (`1664 B` w/ FRG, `3584 B` w/o FRG) and `8191` `1920 B` FRG page slots (`t7xx_hif_dpmaif_rx.c:165-234,320-391`), packing 8 B BAT entries (`mtk_dpmaif_pack_bat()`) and ringing `mtk_dpmaif_plat_add_dl_bat()`. `mtk_dpmaif_data_rx_poll()` syncs cacheable PIT (`dma_sync_single_range_for_cpu`), checks `pit_seq` (`mod 251` with bounded poll, `t7xx_hif_dpmaif_rx.c:467-482`), enforces `done_map` + `slot->dma_addr` + `data_len` bounds on normal/frag PDs, validates whole packets via `mtk_dpmaif_validate_rx_pkt()` / `validate_rx_csum()` / `ccmni_to_ch()`, delivers via `mtk_dpmaif_net_rx_deliver()` -> `napi_gro_receive()` (`t7xx_netdev.c:412-445`), batch-releases PITs (`mtk_dpmaif_plat_add_dl_pit()`), and refills BAT/FRG up to `hw_ridx` with OOM-safe partial recovery. | **Inferred** (GPL mainline `t7xx_hif_dpmaif_rx.c` / `t7xx_netdev.c`, verified under synthetic host shims) |
| UL 8-byte DRB TX & completion | `mtk_dpmaif_data_tx_submit()` validates `if_id` (`mtk_dpmaif_ccmni_to_ch()`), `txq_idx < txq_num`, `nr_frags <= 17`, `frag_list == NULL`, `pkt_len <= max_mtu`, and `mtk_dpmaif_validate_tx_pkt()`; checks `free_drbs >= 1 + payload_cnt` (`-EBUSY` if full); DMA-maps all segments (`DMA_TO_DEVICE`); packs 1 MSG DRB (`c_bit=1`, `ipv4`/`l4` checksum flags, `count_l=0x1000` for high-prio mark) + `1 + nr_frags` Gen97 8-byte PD DRBs (`mtk_dpmaif_pack_drb()`); rings `mtk_dpmaif_plat_add_ul_drb()` (`entries * 2` words); and notifies `mtk_dpmaif_net_tx_full_notify()` at `tx_stop_thres`. `mtk_dpmaif_data_tx_done()` validates `hw_ridx` within `outstanding`, unmaps DMA, frees SKBs once per packet (`is_last`), calls `mtk_dpmaif_net_tx_done_notify()` with `released_pkts`, and unmasks UL TX IRQ. | **Inferred** (GPL mainline `t7xx_hif_dpmaif_tx.c` + Gen97 8 B DRB layout, verified under synthetic host shims) |
| Error rollback & reverse teardown | Unwinds partial BAT/FRG init OOM, doorbell timeouts, TX DMA map failures, and TX doorbell timeouts with `0` leaks. `mtk_md1_teardown_dpmaif()` executes `teardown_dpmaif_net` (`wwan_unregister_ops`, NAPI disable/del) -> `teardown_dpmaif_data` (`data_stop`, `flush_workqueue`/`destroy_workqueue`, unmap/free all BAT/FRG/in-flight TX/partial RX slots) -> `plat_teardown` (`disable_irq`, HW quiesce, free rings). | **Measured** (host C + ASan/UBSan + `LLVM=1 W=1` build) |
| Host-only review & fault-injection fixes (`2026-12-18`) | Fixed concrete lifecycle/race/overflow defects vs `drivers/net/wwan/t7xx/` GPL sources: (1) `dpmaif_data_claim_{bat,frg}_slot()` reclaims & DMA-unmaps HW-consumed BAT/FRG slots *before* malformed-PD `-EPROTO` checks (`EEXIST`, orphan frag, `>18` PDs, `enable_frg=false` NULL guard); (2) PIT release batching by `pit_remain_rel >= pit_notify_batch` chunked by `size - 1` + `pit_avail <= size - 1 - pit_remain_rel` (`-ERANGE`); (3) serialized `rx.refill_lock` + `pool->refilling` + low-watermark `(done_cnt + free_slots) >= bat_rel_thres` + `ring_produce` before `add_dl_bat` with locked rollback; (4) `u64` length accumulators in `mtk-dpmaif-desc.c`; (5) post-write `DPMAIF_DL_ADD_NOT_READY` poll in `mtk_dpmaif_plat_add_dl_bat()` (`t7xx_dpmaif.c:1016,1026`), `dma_sync_dev` (`DMA_BIDIRECTIONAL`) after cacheable PIT zeroing, and `mtk_dpmaif_plat_disable_irq()` called first in `mtk_md1_teardown_dpmaif()` (`t7xx_hif_dpmaif.c:392-406`); (6) NAPI returns `budget` on `more && work_done < budget` (`t7xx_hif_dpmaif_rx.c:876-883`), `budget <= 0` netpoll guard, `net->lock` around `napi_schedule`/`teardown`/`netif_tx_{stop,wake}_queue` + `links[]` traversal + `done_seq` `-EBUSY` race check, and `schedule_napi_on_open=true` (`t7xx_netdev.c:69`); (7) bounded IRQ TX work loop (`<= MTK_DPMAIF_V3_TXQ_NUM`). **Host-only verified** with `-DSIM_PTHREAD -pthread -fsanitize=address,undefined`; cannot prove real hardware behaviour. | **Inferred** (GPL mainline `t7xx` `v7.3.8`; verified only under synthetic host shims + ASan/UBSan) |
| Unmeasured / Unknown | Live `wwan0` RX/TX packet flow on `KINGKONG_11`, live `DPMAIF_PD_AP_CODA_VER`, `SPI 259` role, `NRL2_DPMAIF_DL_PIT_INIT` vs `DL_DLQPIT_INIT`, whether Gen97 `dpmaif_drv_v3.c` needs explicit `DPMAIF_AO_DL_PIT_SEQ_END` (`0x0c40 = 251`, **Inferred** from `t7xx_dpmaif.c:701-704` / `t7xx_reg.h:228,341`, unverified on Gen97), and PDP `AT+CGACT=1,1` vs vendor AT/MIPC `ccmni0` binding. | **Unknown** (pending `#96` HS3 + live DPMAIF probe) |

- **Exact next measurement after this commit:**
  1. Resolve `#96` `sensitive:nvdata`/`protect-f` owner policy so `HS3` completes (`MTK_CCCI_HS_READY`).
  2. Boot a kernel containing `4f25cc23d` (`infracfg_ao` gates `12/22/25`, requiring a future owner-authorized reboot) with `wwan.ko` + `mtk-ccci-hs.ko` + `mtk-dpmaif-{desc,plat,net,data}.ko` + `mtk-md1-boot.ko` (`vermagic = 7.3.8-gbaaaa3604772` or matching kernel).
  3. Run one controlled `allow_md1_release=1 allow_dpmaif_probe=1` probe (without PDP attach or TX traffic) to verify `DPMAIF_PD_AP_CODA_VER`, `BAT_INIT`/`PIT_INIT` completion, `0` SPI `238` L2 error IRQs, `ip link show wwan0` (`ARPHRD_NONE`, `NOARP`, `mtu 1500`), and clean `rmmod` teardown before attempting AT/MIPC PDP attach (`#97`).

### 14. Host-only live-probe harness & pre-flight checklist (`2026-12-18`, `#97`)

> **Scope:** Host-only tooling and documentation (`Documentation/kingkong-11/kingkong-11-modem-probe`, `Documentation/kingkong-11/MODEM-LIVE-PROBE-PREFLIGHT.md`, `Documentation/kingkong-11/tests/test_modem_live_probe.py`) starting from `e2311d5886332e32472b2a165303e84e23eb66e8`. **Dry-run mode only executed on host; zero live modem/DPMAIF probe, zero `insmod`, zero `allow_md1_release=1` / `allow_dpmaif_probe=1`, zero MMIO/DMA/IRQ/NVRAM access, zero packet TX, and zero PDP attach** (`#96` and `#97` remain **OPEN**).

- **Guarded harness ([`kingkong-11-modem-probe`](kingkong-11-modem-probe)):**
  - Enforces `--dry-run` vs `--execute-live` with explicit guard flags (`--confirm-live-probe CONFIRM`, `--owner-decision`, `--allow-md1-release`, `--allow-dpmaif-probe`, `--sensitive-root-mode` token pass-through only, `--observe-seconds <= 60`), root UID for live mode, zero pre-loaded modem modules in `/proc/modules`, `wwan0` absence, `infracfg_ao` clock gates (`ifrao_cldmabclk`, `ifrao_dpmaif_main`, `ifrao_dpmaif_26m_set`, plus CCIF gates) in `clk_summary`, `vermagic` match against `uname -r`, and `modinfo -p mtk-md1-boot.ko` parameter verification.
  - Orchestrates the single reversible cycle in fixed order (`baseline -> ordered insmod -> <=60 s read-only observation -> reverse rmmod -> post-cycle verification -> sanitized evidence summary`) with `DEVNULL` stdin and finite timeouts on every command.
  - Parses kernel logs (`parse_kernel_log()` + `assert_sanitized_text()`) into a short summary covering handshake state, ordered `Q4` FS op/status sequence, exception status, DPMAIF probe result, and teardown status with **zero** paths, file contents, identifiers, or calibration data.
- **Pre-flight checklist ([`MODEM-LIVE-PROBE-PREFLIGHT.md`](MODEM-LIVE-PROBE-PREFLIGHT.md)):** Documents the `#96` and reboot/probe owner decisions, `infracfg_ao` clock-gate prerequisites (`clk-mt6855-peri.c:504-603`, `mtk-dpmaif-plat.c:23-26`), build/`vermagic` rules, and exact PASS/FAIL criteria.
- **Unit tests ([`tests/test_modem_live_probe.py`](tests/test_modem_live_probe.py)):** Synthetic host tests covering argument gating, precondition checks, log parsing & sanitization, reversible cycle orchestration, and mid-load reverse-unload recovery.

---

## 2026-12-17 · FM Radio USB-C Antenna Path & MT6631 WMT-FM Design (`#89`)

> **Scope:** Read-only research and driver design only (zero hardware access, zero `insmod`, zero `/dev/mem`, zero I2C/GPIO/sysfs writes, zero WMT/FM power-on, zero driver/build changes, zero proprietary blobs copied). Sources inspected: live read-only stock DT (`/sys/firmware/devicetree/base`), `/mnt/stockref-dlkm/lib/modules/{fmradio_drv_mt6631_6635,wmt_drv}.ko`, `/home/user/stock-reference/vendor_a.img` (read-only via `/sbin/debugfs`; `/mnt/stockref-vendor` is an unmounted empty directory), staged `~/github_repos/beryl-mainline-linux/drivers/wmt_drv/`, local `v7.3.8` (`drivers/media/radio/`, `drivers/gnss/`, `drivers/usb/typec/mux/fsa4480.c`, `sound/soc/codecs/mt6369-accdet.c`), and `linux-next` (`git.kernel.org`) + `lore.kernel.org` search. Every statement below is marked **[Measured]**, **[Inferred]**, or **[Unknown]**.

### 1. USB-C / HL1280 FM Antenna Path Verdict (`UNKNOWN`)

- **Three-case separation:**
  - **Wiring proven:** **No** — neither stock DT, nor stock vendor configs/HALs, nor stock `.ko` modules prove a physical RF path or switch routing USB-C analog pins (`hl1280@42`) to MT6631's FM RF input.
  - **Wiring disproven:** **No** — absence of DT/software switch bindings does not disprove passive PCB RF coupling (such as an RF choke/capacitor tap from a USB-C analog headset cable to MT6631 `FM_LANT_P/N`), and `init.project.rc:84` leaves an unresolved `fm_ant_switch` sysfs reference.
  - **Verdict:** **`[Unknown]`** — whether a USB-C analog headset connected through `hl1280@42` provides an FM antenna path on KingKong 11 cannot be proven or disproven from DT and stock vendor images alone.
- **Evidence (from stock DT, `vendor_a.img`, `vendor_dlkm`, and `AUDIO.md`):**
  1. **`[Measured]` Chassis & USB-C audio switch (`hl1280@42`):** KingKong 11 has no 3.5 mm jack ([`AUDIO.md:15`](AUDIO.md)). Stock DT `/sys/firmware/devicetree/base/i2c@11db0000/hl1280@42` exposes only `compatible = "mediatek,hl1280-i2c"`, `reg = <0x42>`, `status = "okay"`. Live register dump (`0x00..0x1f`, `DEV_ID = 0x49` in [`AUDIO.md:117-121`](AUDIO.md)) and [`drivers/usb/typec/mux/fsa4480.c:39-162`](../../drivers/usb/typec/mux/fsa4480.c) confirm `HL1280` is an FSA4480-compatible USB-C analog audio switch (`DP/DN/SBU1/SBU2` ↔ Audio `L/R/MIC/AGND/SENSE`) with **no** FM-antenna switch register or dedicated FM RF pin.
  2. **`[Measured]` Missing FM/antenna DT nodes:** `/sys/firmware/devicetree/base` has **no** `mediatek,fmradio` node and **no** `fm_lna_gpio` property (which `fmradio_drv_mt6631_6635.ko` `mt_fm_probe()` at `0xe128..0xe150` queries via `of_find_compatible_node(..., "mediatek,fmradio")` + `of_get_named_gpio_flags(..., "fm_lna_gpio")`). `/sys/firmware/devicetree/base/soc/spmi@1c804000/second_pmic@5/accdet` has only standard `mt6369-accdet` properties (no FM antenna GPIO/pinctrl), and `/sys/firmware/devicetree/base/soc/radio_md_cfg` has only `compatible = "mediatek,radio_md_cfg"` (`phandle = 0x1d4`).
  3. **`[Measured]` Vendor init, properties, and `fm_ant_switch` artifact:**
     - `vendor_a.img/build.prop` sets `persist.vendor.connsys.fm_chipid=mt6631_6635` and `ro.vendor.fm.platform=mt6631_6635`.
     - `vendor_a.img/etc/init/init.fmradio_drv.rc` loads `/vendor/lib/modules/fmradio_drv_${ro.vendor.fm.platform}.ko` on `vendor.connsys.driver.ready=yes` (`factory_init.connectivity.common.rc:75-77` and `meta_init.connectivity.common.rc:68-70` also `insmod` it); `init.mt6855.rc:532-534` sets `0660 media:media` on `/dev/fm`.
     - `vendor_a.img/etc/init/hw/init.project.rc:84` executes `chmod 0777 /sys/bus/platform/drivers/pmic-codec-accdet/fm_ant_switch` (alongside project-customized `#miniscreen` and `auxiliarycamera` lines). However, no binary/library inspected in `vendor_a.img` (`audio.primary.mediatek.so`, `audiocmdservice_atci`, `wmt_launcher`, `wmt_loader`) references `fm_ant_switch`, and `/mnt/stockref-dlkm/lib/modules/` does not ship `pmic-codec-accdet` or `mt6369-accdet.ko` (stock `mt6369-accdet` lives in `vendor_boot_a`, not present in `/home/user/stock-reference/`).
     - `vendor_a.img/firmware/fm_cust.cfg` (`304 B`) sets `FM_RX_RSSI_TH_LONG = -296`, `FM_RX_RSSI_TH_SHORT = -296`, `FM_RX_DESENSE_RSSI = -240`, `FM_RX_SMG_TH = 16421`, `FM_RX_DEEMPHASIS = 0`, `FM_RX_OSC_FREQ = 0`. Earlier stock audit ([`MODEM-GPS-NFC.md:104`](MODEM-GPS-NFC.md)) recorded `MTK_FM_50KHZ_SUPPORT = no` and `MTK_FM_SHORT_ANTENNA_SUPPORT = no`.
     - `vendor_a.img/etc/audio_policy_configuration.xml`, `etc/audio_device.xml`, and `lib64/hw/audio.primary.mediatek.so` (`AudioALSACaptureDataProviderFMRadio`, `/dev/fm`) retain generic MediaTek BSP FM audio routing (`FM Tuner In`, `CONNSYS_TO_CAPTURE3`, `CONNSYS_TO_ADDA_DL`, `CONNSYS_TO_I2S1/3/5`), while `vendor_a.img` ships no FM tuner service or APK in `vendor_a/bin/` or `vendor_a/app/`.
  4. **`[Measured]` Stock `fmradio_drv_mt6631_6635.ko` antenna control:** Imports zero `i2c_*` or external switch APIs (`llvm-nm -u`). `mt6631_SetAntennaType()` (`0x5ce0`) and `mt6631_GetAntennaType()` (`0x5dac`) toggle/read `BIT(4)` of internal MT6631 FM register `0x61` (`0 = long`, `1 = short`) via `fm_reg_read`/`fm_reg_write`; `fm_ana_switch()` (`0x157b4`) dispatches this callback without touching any external switch.
- **Single piece of evidence that would settle the antenna path (`[Inferred]`):**
  - After bringing up minimal `WMTDRV_TYPE_FM` + `FM_TASK_INDX` control (Step 1 below), measure live MT6631 FM RSSI / carrier lock on a known strong local broadcast station in long-antenna mode (`FM` reg `0x61` `BIT(4)=0`) **without** vs. **with** a wired USB-C analog headset/adapter plugged in (`hl1280@42` switched to `TYPEC_MODE_AUDIO`): a reproducible RSSI/SNR increase when the USB-C analog headset is inserted proves passive/PCB RF coupling to MT6631; a flat noise floor disproves it (no hardware modification needed to measure). A complementary offline check of `vendor_boot_a` `mt6369-accdet.ko` can confirm whether `fm_ant_switch` in `init.project.rc:84` is dead BSP text or a real sysfs/GPIO hook.

### 2. Reusable WMT/STP Transport, Firmware Files & Stock Control Surface

- **Reusable `wmt_drv` / STP transport (`[Measured]`):**
  - Same physical link already live for Wi-Fi (`wlan0`) and Bluetooth (`hci0` in [`drivers/bluetooth/hci_mtk_stp/hci_mtk_stp.c`](../../drivers/bluetooth/hci_mtk_stp/hci_mtk_stp.c)): `btif_drv.ko` (`btif@1100c000`) + `wmt_drv.ko` (`mtk_wcn_wmt_*` / `mtk_wcn_stp_*`).
  - `beryl-mainline-linux/drivers/wmt_drv/` constants match stock `wmt_drv.ko` (`0x32660..0x32b0c`, `0x4404`): `WMTDRV_TYPE_FM = 1` (`wmt_exp.h:109`), `FM_TASK_INDX = 1` (`stp_exp.h:46`, 16 KiB STP RX ring exported unconditionally in `stp_exp.c:178-312`), `FM_PALDO = 2` (`wmt_plat.h:187` -> `consys_hw_vcn28_ctrl()` `VCN33_2` 2.8 V, shared with GPS via `gGpsFmState` `WMT_FM_ON = BIT(3)`).
  - **Current build gap:** `wmt_func.h:43-47` gates `CFG_FUNC_FM_SUPPORT` on `#if IS_ENABLED(CONFIG_MTK_FMRADIO)`. Because `CONFIG_MTK_FMRADIO` is unset in [`scripts/build-mt6855-wifi.sh`](../../scripts/build-mt6855-wifi.sh) and `omnipha_mt6855_defconfig`, `gpWmtFuncOps[WMTDRV_TYPE_FM]` compiles to `NULL` (`wmt_core.c:58-62`), just as GPS (`#91`) did prior to `WMT_GPS_SUPPORT=1`. Stock `wmt_drv.ko` has `CFG_FUNC_FM_SUPPORT=1` (`wmt_func_fm_ops` at `0x0cf60`, `wmt_func_fm_on` at `0x329c0`, `wmt_func_fm_off` at `0x32b0c`), and `do_fm_drv_init()` (`0x4404`) is a print-only stub.
  - **Audio path (`[Measured]`):** FM PCM audio does **not** travel over STP. MT6631 routes FM audio over CONNSYS I2S (`CONNSYS_I2S_CH1/2`), which `vendor_a.img/etc/audio_device.xml` mixes via `HW_GAIN1` to speaker (`CONNSYS_TO_I2S3` -> AW88395 PA), earpiece/headset (`CONNSYS_TO_ADDA_DL` -> MT6369), or capture (`CONNSYS_TO_CAPTURE3`).
- **FM firmware, coefficient & config files (`[Measured]`, file names/sizes only):**
  - `vendor_a.img/firmware/mt6631_fm_v1_patch.bin` (`1028 B`, inode `1385`), `vendor_a.img/firmware/mt6631_fm_v1_coeff.bin` (`1092 B`, inode `1384`), and `vendor_a.img/firmware/fm_cust.cfg` (`304 B`, inode `1375`).
  - `fmradio_drv_mt6631_6635.ko` `mt6631_patch_tbl` (`.data+0x240`) maps ROM `v1..v5` to `mt6631_fm_v{1..5}_{patch,coeff}.bin` (falling back through the table if `v2..v5` are absent, as on `vendor_a.img`); `file_read_thread()` (`0x22164`) loads them via `request_firmware()`.
- **Stock `fmradio_drv_mt6631_6635.ko` control surface & STP wire protocol (`[Measured]`):**
  - **Devices:** Character device `/dev/fm` (`alloc_chrdev_region`, `cdev_init(&fm_ops)`, `class_create`, `device_create`, all named `"fm"`) and debug procfs node `/proc/fm` (`proc_create("fm", ..., &fm_proc_ops)`, reading/setting `g_dbg_level`). **Zero** sysfs attributes and **zero** I2C calls.
  - **`/dev/fm` ioctl surface (`fm_ops_ioctl` at `0xf268`):** 66-entry `.rodata` jump table dispatching `_IOWR(0xf5, 0x00..0x41, ...)` (`0xc008f500..0xc008f541`, plus `0xc004f525`, `0xc004f52d`, `0xc004f52e`, and `0xc008f4ff`) covering `fm_powerup`, `fm_powerdown`, `fm_tune`, `fm_soft_mute_tune`, `fm_hwscan_stop`, `fm_setvol`/`fm_getvol`, `fm_mute`, `fm_getrssi`, `fm_ana_switch`, `fm_i2s_set`/`fm_get_i2s_info`, `fm_rds_onoff`/`fm_rds_*`, `fm_reg_read`/`write`, `fm_top_reg_read`/`write`, `fm_host_reg_read`/`write`, `fm_pmic_read`/`write`, `fm_chipid_get`, `fm_monostereo_get`/`set`, and `fm_cqi_get`.
  - **STP packet framing over `FM_TASK_INDX = 1` (`fm_cmd_tx` `0x24ec4`, `fm_reg_read` `0x28708`, `fm_reg_write` `0x28898`, `fm_host_reg_read` `0x28ef8`, `fm_host_reg_write` `0x290b0`):** 4-byte header `[0] = 0x01` (command), `[1] = opcode`, `[2..3] = __le16 payload_len`:
    - FM register read (`0x03`, `len = 1`): `[01 03 01 00 <reg8>]` (`5 B`).
    - FM register write (`0x04`, `len = 3`): `[01 04 03 00 <reg8> <val_lo> <val_hi>]` (`7 B`).
    - Host register read (`0x18`, `len = 4`): `[01 18 04 00 <addr_le32>]` (`8 B`, e.g. `0x8102600c` accessed during `mt6631_PowerUp` at `0x314c..0x3158`).
    - Host register write (`0x19`, `len = 8`): `[01 19 08 00 <addr_le32> <val_le32>]` (`12 B`).

### 3. Upstream Check (`drivers/media/radio/`, `drivers/gnss/`, MediaTek CONNSYS FM)

- **`[Measured]` Upstream `drivers/media/radio/` (`v7.3.8` & `linux-next`):** Contains only legacy ISA/PCI/USB/I2C tuners (`radio-tea5764.c`, `radio-si476x.c`, `si470x/radio-si470x-common.c`, `saa7706h.c`, etc.). **Zero** MediaTek CONNSYS/WMT FM driver exists in `drivers/media/radio/`, `drivers/gnss/`, `drivers/soc/mediatek/`, or `lore.kernel.org`/`git.kernel.org`.
- **`[Measured]` Reusable upstream V4L2 radio framework:** [`arch/arm64/configs/omnipha_mt6855_defconfig`](../../arch/arm64/configs/omnipha_mt6855_defconfig) already enables `CONFIG_MEDIA_SUPPORT=y` and `CONFIG_VIDEO_DEV=y`; only `CONFIG_MEDIA_RADIO_SUPPORT` is missing. Reusable primitives (e.g. `radio-tea5764.c:288-473`, `radio-si470x-common.c:598-775`): `struct v4l2_device`, `video_register_device(..., VFL_TYPE_RADIO, ...)` (`/dev/radio0`), `struct v4l2_ctrl_handler` (`V4L2_CID_AUDIO_MUTE`, `V4L2_CID_AUDIO_VOLUME`, `V4L2_CID_TUNE_DEEMPHASIS`), `struct v4l2_ioctl_ops` (`vidioc_querycap`, `vidioc_g_tuner`/`vidioc_s_tuner` with `V4L2_TUNER_RADIO`, `vidioc_g_frequency`/`vidioc_s_frequency`, `vidioc_s_hw_freq_seek`, and `read`/`poll` for RDS). `drivers/gnss/core.c` is GNSS-specific and not reusable for FM, though the `#91` `mtk_gnss_stp_probe` pattern over `wmt_drv` is directly reusable.

### 4. Bounded Driver Design & First Testable Code Step

- **Driver design choice (`[Inferred]`):** Implement a standard **V4L2 radio** driver (`/dev/radio0`, e.g. `drivers/media/radio/radio-mtk-stp.c`, `CONFIG_MEDIA_RADIO_SUPPORT=y`) sitting above `wmt_drv` (`WMTDRV_TYPE_FM = 1`, `FM_TASK_INDX = 1`), paired with an ASoC `CONNSYS_I2S` DAI/mixer route in `mt6855-afe` (`CONNSYS_TO_I2S3` -> AW88395 speaker PA, or `CONNSYS_TO_ADDA_DL` -> MT6369 headset) — **not** a port of MediaTek's proprietary `/dev/fm` (`0xf5` ioctl) character device. Stage it only after Step 1 proves STP transport and Step 2 settles the unknown antenna path via live RSSI.
- **First testable code step (`mtk_fm_stp_probe`, reversible diagnostic module + `WMT_FM_SUPPORT=1` in `scripts/build-mt6855-wifi.sh`):**
  - Mirror `#91` (`mtk_gnss_stp_probe`): add `WMT_FM_SUPPORT` (default `0`) in [`scripts/build-mt6855-wifi.sh`](../../scripts/build-mt6855-wifi.sh) to flip `CFG_FUNC_FM_SUPPORT 1` in the scratch `wmt_func.h` copy, and add a `default n` module `mtk_fm_stp_probe.ko` (`power_on=0` default no-op).
  - With `power_on=1`: register `mtk_wcn_wmt_msgcb_reg(WMTDRV_TYPE_FM, ...)` and `mtk_wcn_stp_register_event_cb(FM_TASK_INDX, ...)`, call `mtk_wcn_wmt_func_on(WMTDRV_TYPE_FM)`, verify `mtk_wcn_stp_is_ready()`, send one non-destructive read-only STP command on `FM_TASK_INDX = 1` (FM register `0x61` read `[01 03 01 00 61]` and/or host register `0x8102600c` read `[01 18 04 00 0c 60 02 81]`), log the raw RX reply (without tuning, speaker audio, or persistent firmware staging), and call `mtk_wcn_wmt_func_off(WMTDRV_TYPE_FM)` cleanly on exit.
- **Pass criteria (`[Inferred]` / `[Unknown]`):**
  1. `wmt_drv.ko` (`CFG_FUNC_FM_SUPPORT=1`) and `mtk_fm_stp_probe.ko` build with `0` warnings under `LLVM=1 W=1` and load/unload with `0` Oops, `0` SErrors, and `0` `[STP] <ASSERT>` panics (`power_on=0` performs zero hardware calls).
  2. `mtk_wcn_wmt_func_on(WMTDRV_TYPE_FM)` and `mtk_wcn_wmt_func_off(WMTDRV_TYPE_FM)` return non-zero (`MTK_WCN_BOOL_TRUE`) with `wlan0` SSH and `hci0` uninterrupted.
  3. `dmesg` records the `FM_TASK_INDX = 1` RX response to the read-only probe packet (or conclusively records whether `mt6631_pwrup_clock_on` + `mt6631_fm_v1_{patch,coeff}.bin` download are required before FM register `0x61` responds), unblocking the follow-up live RSSI antenna measurement (with vs. without USB-C analog headset) that settles `#89`'s **`[Unknown]`** antenna verdict.

### 5. Step 1 Implementation, Host Verification & Scratch Build (`#89` — Implemented, Not Run)

> **Status:** **Implemented, not run.** Host-only code, build switch, synthetic unit tests, and scratch `vermagic` build only. **Zero** live `insmod`, zero WMT/FM power-on, zero I2C/GPIO/sysfs writes, zero `/dev/mem` access, zero reboot/flash, and zero impact on live `wlan0` or `hci0`. **Any live WMT/FM test remains deferred until mobile data works; this host-only package neither authorizes nor schedules a live test.**

- **Implemented files & GPL/stock citations:**
  - [`scripts/build-mt6855-wifi.sh`](../../scripts/build-mt6855-wifi.sh): Added `WMT_FM_SUPPORT` (default `0`; default behavior unchanged). When `WMT_FM_SUPPORT=1`, enables `#define CFG_FUNC_FM_SUPPORT 1` (verifying `#define CFG_FUNC_FM_SUPPORT 0` is absent) in the scratch `wmt_drv/common_main/core/include/wmt_func.h` copy and builds `mtk_fm_stp_probe.ko` (`LLVM=1 W=1`) against `wmt_drv.symvers`.
  - [`drivers/soc/mediatek/mtk_fm_stp_probe.h`](../../drivers/soc/mediatek/mtk_fm_stp_probe.h) & [`drivers/soc/mediatek/mtk_fm_stp_probe.c`](../../drivers/soc/mediatek/mtk_fm_stp_probe.c) (`CONFIG_MTK_FM_STP_PROBE`, `tristate`, `default n`, `depends on ARCH_MEDIATEK` in [`drivers/soc/mediatek/Kconfig`](../../drivers/soc/mediatek/Kconfig) and [`Makefile`](../../drivers/soc/mediatek/Makefile)):
    - Module parameters: `power_on` (`bool`, default `0`), `host_reg` (`bool`, default `0`), `fm_reg` (`uint`, default `0x61`), `host_addr` (`uint`, default `0x8102600c`), `wait_ms` (`uint`, default `2000`, clamped `100..10000`).
    - **`power_on=0` (default):** returns `0` immediately with zero allocations and zero WMT/STP/hardware calls.
    - **`power_on=1` (code path only, never executed):** registers `mtk_wcn_wmt_msgcb_reg(WMTDRV_TYPE_FM, ...)` (`wmt_exp.h:109`, `wmt_exp.c:379-383`, `wmt_lib.c:2470-2485`) and `mtk_wcn_stp_register_event_cb(FM_TASK_INDX, ...)` (`stp_exp.h:46`, `stp_exp.c:225-236`), calls `mtk_wcn_wmt_func_on(WMTDRV_TYPE_FM)` (`wmt_exp.c:210-224`, `wmt_func.c:717-743`), verifies `mtk_wcn_stp_is_ready()` (`stp_exp.h:167`), validates and sends **exactly one** read-only STP register read (`[01 03 01 00 <reg8>]` from stock `fmradio_drv_mt6631_6635.ko` `fm_reg_read` `0x28708`, or `[01 18 04 00 <addr_le32>]` from `fm_host_reg_read` `0x28ef8`) via `mtk_wcn_stp_send_data()` (`stp_core.c:2595-2781`), drains `FM_TASK_INDX = 1` up to `wait_ms` (or early on `WMTRSTMSG_RESET_START`, `wmt_exp.h:266`), logs the raw RX hex (`raw_hex=[...]`) with zero tuning/audio/firmware staging, calls `mtk_wcn_wmt_func_off(WMTDRV_TYPE_FM)` (`wmt_exp.c:193-208`, `wmt_func.c:745-767`), and unwinds callbacks (`rcu_assign_pointer` + `synchronize_rcu()` + `cancel_work_sync()` + `kfree()`) on normal exit and every error path.
    - **Read-only guarantee:** `mtk_fm_stp_validate_ro_packet()` allowlists only `0x03` (`len=5`) and `0x18` (`len=8`), rejecting `0x04` (`fm_reg_write` `0x28898`), `0x19` (`fm_host_reg_write` `0x290b0`), and all other opcodes with `-EPERM`; `ctx->tx_sent` blocks any second TX (`-EBUSY`).
- **Exact command for the future live step (deferred until mobile data works; NOT authorized/scheduled now):**
  1. Ensure non-Wi-Fi fallback access (`usb0` CDC-ECM or `ttyGS0`) before swapping `wmt_drv.ko`, and stage a matching-`vermagic` module set built with `WMT_FM_SUPPORT=1`.
  2. Verify the default no-op first:
     ```sh
     sudo insmod mtk_fm_stp_probe.ko && sudo rmmod mtk_fm_stp_probe
     ```
  3. Execute the single bounded read-only FM register `0x61` probe (or pass `host_reg=1` for `0x8102600c`):
     ```sh
     sudo insmod mtk_fm_stp_probe.ko power_on=1 wait_ms=2000 && sudo rmmod mtk_fm_stp_probe
     ```
- **Pass / Fail criteria (unchanged from §4):**
  - **Pass:**
    1. `wmt_drv.ko` (`CFG_FUNC_FM_SUPPORT=1`) and `mtk_fm_stp_probe.ko` build with `0` warnings (`LLVM=1 W=1`) and load/unload with `0` Oops, `0` SErrors, and `0` `[STP] <ASSERT>` panics (`power_on=0` logs `no hardware action`).
    2. `mtk_wcn_wmt_func_on(WMTDRV_TYPE_FM)` and `mtk_wcn_wmt_func_off(WMTDRV_TYPE_FM)` return non-zero (`MTK_WCN_BOOL_TRUE`) with `wlan0` SSH and `hci0` uninterrupted.
    3. `dmesg` records the `FM_TASK_INDX = 1` RX reply (`raw_hex=[...]`) to the read-only probe packet (or conclusively records `rx_bytes=0 raw_hex=[none]` proving `mt6631_pwrup_clock_on` + `mt6631_fm_v1_{patch,coeff}.bin` download are required first).
  - **Fail:** Any `Oops` / `SError` / `[STP] <ASSERT>` / CONNSYS whole-chip reset (`reset=1`), `mtk_wcn_wmt_func_on(WMTDRV_TYPE_FM)` or `mtk_wcn_stp_is_ready()` failure, `stp_send_data` failure, `wlan0`/`hci0` interruption, or incomplete `rmmod` unwind.
- **Host verification & scratch build (`2026-12-18`, running kernel `7.3.8-gbaaaa3604772`):**
  - `./scripts/checkpatch.pl --no-tree -f drivers/soc/mediatek/mtk_fm_stp_probe.{h,c}`: `0` errors, `0` warnings.
  - [`tests/test_mtk_fm_stp_probe.py`](tests/test_mtk_fm_stp_probe.py): `8/8` passed (including `-Wall -Wextra -Werror` and `-fsanitize=address,undefined` checks for packet framing, exhaustive 256-opcode read-only gate, `power_on=0` no-op, `power_on=1` lifecycle, and every error unwind path); full host suite: `156/156` passed.
  - Scratch build from `/proc/config.gz` (`--module CONFIG_MTK_FM_STP_PROBE`, `--set-str CONFIG_LOCALVERSION "-gbaaaa3604772"`, `--disable CONFIG_LOCALVERSION_AUTO`, `olddefconfig`, `LLVM=1 W=1 -j2 LOCALVERSION=`):
    - `omnipha_mt6855_defconfig` + `olddefconfig` keeps `# CONFIG_MTK_FM_STP_PROBE is not set` and `# CONFIG_MEDIA_RADIO_SUPPORT is not set`; default `WMT_FM_SUPPORT=0` keeps scratch `wmt_func.h` byte-for-byte identical (`0` `wmt_func_fm*` symbols in `wmt_drv.ko`).
    - `WMT_FM_SUPPORT=1` scratch `wmt_drv.ko` (`7,833,240 B`, SHA-256 `874753d1a1d4b87df66f7f600940d02dee9a3eb794c48133480d32c8888a7e8b`, `vermagic: 7.3.8-gbaaaa3604772 SMP preempt mod_unload aarch64`): `0` warnings in `wmt_func.c`/`wmt_core.c`; `llvm-nm` confirms `wmt_func_fm_ops`, `wmt_func_fm_on`, `wmt_func_fm_off`, `wmt_func_fm_ctrl` present.
    - `mtk_fm_stp_probe.ko` (`263,824 B`, SHA-256 `1ed734287124573ad225d79d8b04191bd3df3dcf2f51bad720f03d2e6b5b68c6`, `vermagic: 7.3.8-gbaaaa3604772 SMP preempt mod_unload aarch64`, `depends: wmt_drv`): `0` compiler warnings, `0` modpost warnings.

---

### 22. Systematic `HS2 -> MD_READY` Audit, `FT_LWA_SMEM` Fix & Blocker Verdict (`#96`, `2026-12-18`)

- **Systematic obligations audit:** Audited all AP-side obligations between `BOOT_WAITING_FOR_HS1`/`HS2` and `MD_READY` against GPL `beryl-u-oss` (`ccci_fsm.c`, `ccci_hif.c`, `ccci_modem.c`, `modem_sys1.c`, `port_proxy.c`, `port_ctlmsg.c`, `port_sysmsg.c`, `port_smem.c`, `port_ipc.c`, `ccci_hif_ccif.c`, `ccci_hif_dpmaif_v3.c`, `ccci_fsm_scp.c`, `ccci_fsm_poller.c`) and read-only stock KK11 modules (`vendor_dlkm_a.img`: `ccci_md_all.ko`, `ccci_ccif.ko`, `ccci_dpmaif.ko`, `ccci_util_lib.ko`); full cited table recorded in [`status-details.md`](status-details.md#2026-12-18--96-systematic-audit-hs2---md_ready-ft_lwa_smem-fix--single-live-cycle-dea363f52).
  - Refuted `0`-CCB speculation: `ccci_util_lib.ko` (`0x1708,0x1f80..0x22d4`) falls back to `ccb_info` (`0x8a900000+0x2000000`) when `md1_bank4_cache_info`/`md1_bank4_cache_layout` tags are absent, and `port_smem_init` (`0x20a74..0x20e04`) unconditionally assigns `0x72000 + 0x8000 + 0x104000 = 0x17e000 B` across `CCB_DHL..CCB_META`, matching `mtk_md1_populate_ccb_split()` (`mtk-md1-boot.c:655-703`).
- **`FT_LWA_SMEM` (`fid 25`) fix (`dea363f52`) & live measurement (`KINGKONG_11`, `7.3.8-gbaaaa3604772`, `2026-12-18T12:13:18Z`, `--hs3-only` `fs_real_roots=1`):**
  - Removed the `MTK_CCCI_FEAT_NOT_SUPPORT` override in `mtk_md1_prepare_hs2_cfg()` (`mtk-md1-boot.c`) so AP negotiates `MUST_SUPPORT` `{0, 0}` (`8 B`) per GPL `ccci_modem.c:1455,1891-1896` & stock `ccci_md_all.ko:0x7698,0x8048->0x825c`; host tests `174/174` OK, `7` `.ko` built `0` warnings against `/proc/config.gz` (`vermagic=7.3.8-gbaaaa3604772`).
  - **Live result:** `HS1` + `HS2` (`sram=172, smem=864`) + `27` Q1 RPC (`rpc_unhandled=0`, `last_rpc=0x400e`) + `395` Q4 FS (`fs_denied=11`, `fs_unhandled=0`, `0` `seqerr`) → `+3.069 s` post-`last_rpc` `CCIF exception` (`rchnum=0x00018012`, `hs_rc=-71`, `fsm=WAIT_HS3`, `hs3=0`, `ex_type=0x50`, `lr=0x90f507d6`, `ccci_shm_bm.c:602`), `0` kernel faults, clean teardown (`boot_id` unchanged).
- **Exact blocker (`#96` remains OPEN):**
  - Both GPL (`ccci_hif.c:436-438`) and stock (`ccci_md_all.ko:0xeef0..0xf078` -> `ccci_dpmaif.ko:0x12cf8` `dpmaif_start.339`) start **`DPMAIF_HIF_ID` on `BOOT_WAITING_FOR_HS1` before HS1/HS2/HS3**, whereas `mtk-md1-boot.c:7777-7802` runs DPMAIF post-HS1 and `--hs3-only` (`allow_dpmaif_probe=0`) cannot enable DPMAIF because the running kernel `7.3.8-gbaaaa3604772` lacks `infracfg_ao` DPMAIF clock gates from `4f25cc23d` (`NO dpmaif clocks` in `clk_summary`; `mtk_md1_dpmaif_get_clks()` returns `-ENOENT`).
  - Two unproven/unlogged hypotheses also remain: proprietary `init_md_section_level(KR_MD1, va)` on `SMEM_USER_RAW_DBM` (`0x00`, `modem_sys1.c:715,728`, `ccci_md_all.ko:0xae84`) and `FT_MD_PHY_CAPTURE` (`fid 29`) if `md1_sib_info`/`md1_phy_cap` tags are non-zero on KK11.
  - **Narrowest next step:** Owner-authorized boot into a kernel built with `4f25cc23d` clock gates, then move `mtk_md1_setup_dpmaif()` to `BOOT_WAITING_FOR_HS1` (pre-HS1 release) and re-measure a single HS1–HS3 cycle.

---

### 23. Post-Reboot Pre-HS1 DPMAIF Live Cycle (`7.3.8-g0e1256c31112`) & Q4 `SEND_AGAIN` Boundary Fix (`#96`, `2026-12-18`)

- **Preflight & dry-run (`KINGKONG_11`, `7.3.8-g0e1256c31112`, commit `0e1256c31112`, `boot_id=3d0b05f1-42b3-4ee5-a2bf-3172b6077f42`):**
  - `uname -r == 7.3.8-g0e1256c31112` (includes `4f25cc23d` `infracfg_ao` gates and `53c8ae411` pre-HS1 DPMAIF start), `0` preloaded modem modules, `0` `/mnt/vendor/*` mounts, silent SHA-256 verification of all 3 recovery copies (`PASS`), `0` `clk`/`infracfg`/`dpmaif`/`ccif` errors in boot `dmesg`, all 3 DPMAIF + 6 CCIF `infracfg_ao` gates registered (`yes`), and `--dry-run` `12/12` `[PASS]`.
- **Single live cycle (`2026-12-18T14:21:10Z`, `--execute-live --allow-md1-release --allow-dpmaif-probe --sensitive-root-mode real --fs-mode-param fs_real_roots --confirm-live-probe CONFIRM --owner-decision issue96-pre-hs1-postreboot --observe-seconds 15`):**
  - **PHY_CAPTURE / SIB indicators:** `md1_sib_info=(tag=0,nz=0,size=0) md1_phy_cap=(tag=0,size=0) smem_phy_cap=(valid=0,size=0)` (eliminates the `FT_MD_PHY_CAPTURE` hypothesis on `KINGKONG_11`).
  - **Pre-HS1 DPMAIF v3 probe:** `DPMAIF v3 probe setup OK`: `cap=0x4`, `rst_ver=1`, `coda=0x20171111`, `infra=0x00001000`, `irq=(206,207)`, `bat=8192`, `pit=16384`, `l2_err=0`, `tx_err=0`, `net_reg=False` (non-fatal `alloc_workqueue("mtk_dpmaif_wq", WQ_MEM_RECLAIM, 0)` kernel 7.3 `WARN` emitted during setup).
  - **Handshake, Q1 RPC & Q4 FS:** `HS1` + `HS2` (`sram=172, smem=864`) + `27` Q1 RPC (`rpc_unhandled=0`, `last_rpc=0x400e`) + `377` Q4 FS ops (`seq=0..398`, `fs_denied=11`, `last_fs=0x1002`, `fs_st=24712`, `0` `seqerr`: `OPEN` x66, `SEEK` x46, `READ` x33, `WRITE` x35, `CLOSE` x64, `CREATEDIR` x1, `GETFILESIZE` x32, `GETDISKINFO` x1, `GETATTRIBUTES` x8, `CMPT_READ` x75, `GETFILEDETAIL` x16).
  - **Outcome (`+1.176 s` post-`LET_MD_GO`):** `hs3=False` (`0`), control channel not up, `hs_rc=-11` (`-EAGAIN`), `fsm=3 WAIT_HS3`, `fail=0 NONE`, `irq=(432,0)`, `wdt_irq=0`, `rchnum=0x00008012`, **`ccif_ex=False` / `v5=False`** (the `ccci_shm_bm.c:602` exception did not occur during the `1.176 s` window, though the cycle aborted mid-Q4 sync with `CCISM_0x13 Q4 rx=(r=2576 w=15688 len=0x5000)` and `rx_head dequeue rc=-28 len=3476`), `0` kernel faults, clean teardown (`MTCMOS OFF`, `flight_mode(1)`, `rmmod_ok=True`, `modules_remaining=[]`, `real_mounts_remaining_count=0`, `wwan0_after=False`, `same_boot=True`).
- **Proven root cause & fix (`mtk-md1-boot.c` + host test):**
  - `mtk_md1_handle_q4_fs()` (`drivers/soc/mediatek/mtk-md1-boot.c:3572-3575`) executed `if (rc == -EAGAIN) continue;` after `mtk_ccci_fs_rx_feed()` buffered a `SEND_AGAIN` fragment; when that landed on `i == max_poll_pkts - 1` (`15`), the loop exited with `rc == -11`, causing `mtk_md1_run_hs_sequence()` (`:1833-1841`) to abort with `hs_rc=-11` instead of continuing like GPL (`beryl-u-oss` `port_fs.c` / `ccci_fsd.c`).
  - Fixed (`rc = 0; continue;`) with regression test `test_hs_integration_q4_fs_rx_frag_poll_boundary` in [`tests/test_mtk_md1_boot.py`](tests/test_mtk_md1_boot.py) (`checkpatch.pl` `0` errors/`0` warnings).
  - **Next step:** Rebuild `out/modem-modules` against `7.3.8-g0e1256c31112` (no kernel reboot needed) and run ONE live cycle to verify Q4 FS completion, `ccci_shm_bm.c:602` status, and `HS3`.

---

### 24. Post-Fix Q4 Poll-Boundary Retest Cycle (`7.3.8-g0e1256c31112`, `#96`, `2026-12-18`)

- **Build, host tests, preflight & dry-run (`KINGKONG_11`, `7.3.8-g0e1256c31112`, `d796319e2` w/ `6d490acb2`, `boot_id=3d0b05f1-42b3-4ee5-a2bf-3172b6077f42`):**
  - Rebuilt all `7` `.ko` modules in `out/modem-modules/` (`LLVM=1 -j2 KERNELRELEASE=7.3.8-g0e1256c31112`, `0` warnings, `vermagic=7.3.8-g0e1256c31112`, no kernel rebuild/reboot).
  - Host suite: `175/177` passed (`1` skipped, `2` pre-existing unrelated PVR GPU timeouts).
  - Preflight & dry-run: `0` preloaded modem modules, `0` `/mnt/vendor/*` mounts, silent SHA-256 verification of all 3 recovery copies (`PASS`), `--dry-run` `12/12` `[PASS]`.
- **Single live cycle (`2026-12-18T14:37:51Z`, `--execute-live --allow-md1-release --allow-dpmaif-probe --sensitive-root-mode real --fs-mode-param fs_real_roots --confirm-live-probe CONFIRM --owner-decision issue96-q4-poll-boundary-retest --observe-seconds 30`):**
  - **PHY_CAPTURE / SIB indicators:** `md1_sib_info=(tag=0,nz=0,size=0) md1_phy_cap=(tag=0,size=0) smem_phy_cap=(valid=0,size=0)`.
  - **Pre-HS1 DPMAIF v3 probe:** `DPMAIF v3 probe setup OK`: `cap=0x4`, `rst_ver=1`, `coda=0x20171111`, `infra=0x00001000`, `irq=(206,207)`, `bat=8192`, `pit=16384`, `l2_err=0`, `tx_err=0`, `net_reg=False`.
  - **Handshake, Q1 RPC & Q4 FS:** `HS1` + `HS2` (`sram=172, smem=864`) + `27` Q1 RPC (`rpc_unhandled=0`, `last_rpc=0x400e`) + **`395` Q4 FS ops** (`seq=0..434`, `fs_denied=11`, `last_fs=0x1005`, `fs_st=0`, `0` `seqerr`; `-EAGAIN` abort GONE; tail `378..395`: `WRITE` x2, `CLOSE`, `CMPT_READ` x4, `OPEN/READ/CLOSE`, `OPEN/SEEK(64)/GETFILESIZE/WRITE x4/CLOSE`, all `0`/`1`/`64`). Full op counts in [`status-details.md`](status-details.md#2026-12-18--96-post-fix-q4-poll-boundary-retest-cycle-738-g0e1256c31112).
  - **Outcome (`+4.279 s` post-`LET_MD_GO`):** `hs3=False` (`0`), control channel **not up**, `hs_rc=-71`, `fsm=3 WAIT_HS3`, `fail=0 NONE`, `irq=(463,1)`, `wdt_irq=0`, `rchnum=0x00018012`, **`ccif_ex=True` / `ex_overview_v5=True`** (`MDSS EX_OVERVIEW v5`: `ex_type=0x50`, `lr=0x90f507d6`, `line=602`, `mcu/service/hif/ncccisrv/ccci_shm_bm/src/ccci_shm_bm.c`), `0` kernel faults, clean teardown (`MTCMOS OFF`, `flight_mode(1)`, `rmmod_ok=True`, `modules_remaining=[]`, `real_mounts_remaining_count=0`, `wwan0_after=False`, `same_boot=True`).

---

### 25. CCB ctrl SMEM Fix (`c36c66228`): `ccci_shm_bm.c:602` Cleared -> Next RPC `0x4014` (`7.3.8-g0e1256c31112`, `#96`, `2026-12-18`)

- **Proven root cause of `ccci_shm_bm.c:602` (`ex_type=0x50`, `lr=0x90f507d6`):**
  - Stock `ccci_md_all.ko` leaves `SMEM_USER_RAW_CCB_CTRL` (`0x04`) untouched in kernel (`SMF_NCLR_FIRST`), while `/vendor/bin/ccci_mdinit` (`0x2abec..0x2ac64`) calls `libccci_util.so` `ccci_ccb_init_users(0)` (`0x8228..0x83dc`) immediately after `CCCI_IOC_SEND_RUNTIME_DATA` (`0x4307`, before `HS3`/`READY`) to initialize all `20` `64 B` `struct buffer_header` entries matching `ccb_configs[]` (`18` `CCB_DHL`, `1` `CCB_MD_MONITOR`, `1` `CCB_META`; `port_smem.h:36-53`, `port_smem.c:29-123`, `ccci_md_all.ko` `.data+0x1165c`) with DL/UL page & buffer sizes and `0xEEFF0011` end guard bands.
  - `md1_dbginfo` + `md1rom` show `ccci_shm_srv_init` (`0x90f50742..0x90f50b0c`, shared assert `lr=0x90f507d6`) checking `dl_page_size != 0` at **line `602`** (`0x90f5088c..0x90f50896`) followed by UL/DL alignment, size, modulo, and `0xEEFF0011` checks (`lines 603..726`). With `SMEM_USER_RAW_CCB_CTRL` left zeroed (`mtk-md1-boot.c:736`), MD1 failed line `602` before `HS3`.
- **Implementation, tests & preflight (`799cffe39`, `c36c66228`, `boot_id=3d0b05f1-42b3-4ee5-a2bf-3172b6077f42`):**
  - Added `mtk_ccci_ccb_ctrl_init()` (`mtk-ccci-hs.c`, `mtk-ccci-hs.h`) + `mtk_md1_init_ccb_ctrl_smem()` (`mtk-md1-boot.c`), and `test_ccb_ctrl_init_gen97` (`tests/test_mtk_ccci_hs.py`), all `checkpatch.pl` `0` errors/`0` warnings; `test_mtk_ccci_hs.py` + `test_mtk_md1_boot.py` `53/53` OK after final code edit (`c36c66228`), rebuilt all `7` `.ko`s in `out/modem-modules/` (`vermagic=7.3.8-g0e1256c31112`).
  - Preflight (`uname -r == 7.3.8-g0e1256c31112`, `0` modem modules, `0` `/mnt/vendor/*` mounts, 3/3 recovery copies `PASS`, `--dry-run` `12/12` `[PASS]`).
- **Single live cycle (`2026-12-18T15:14:43Z`, `--execute-live --allow-md1-release --allow-dpmaif-probe --sensitive-root-mode real --fs-mode-param fs_real_roots --confirm-live-probe CONFIRM --owner-decision issue96-shm-bm-602-fix --observe-seconds 30 --evidence-dir /tmp/modem-probe-96`):**
  - **`CCB ctrl SMEM (0x04) init: 1280/4096 B (20 buffers, guard=0xeeff0011)`**; `DPMAIF v3 probe setup OK` (`coda=0x20171111`, `bat=8192`, `pit=16384`, `irq=(206,207)`, `l2_err=0`, `tx_err=0`).
  - **`ccci_shm_bm.c:602` GONE / `0` exceptions:** `ccif_ex=False`, `wdt_irq=0`, `ex_overview_v5=False` (`0x0d nz=307 head=00000000... v5=0`), `0` kernel faults.
  - **Handshake, Q1 RPC & Q4 FS:** `HS1` + `HS2` (`sram=172, smem=864`), `27` handled Q1 RPC replies (`seq=0..26`), and **`407` Q4 FS ops** (`seq=0..446`, `fs_denied=11`, `fs_unhandled=0`, `0` `seqerr`; `12` new `0x1022 CMPT_READ -> 0` ops beyond `395`). Full breakdown in [`status-details.md`](status-details.md#2026-12-18--96-ccb-ctrl-smem-root-cause-fix--retest-cycle-738-g0e1256c31112).
  - **Outcome (`+1.316 s` post-`LET_MD_GO`):** `hs3=False` (`0`), control channel **not up**, `hs_rc=-95` (`-EOPNOTSUPP`), `fsm=3 WAIT_HS3`, `fail=0 NONE`, `irq=(476,0)`, stopped cleanly on **next unimplemented Q1 RPC #28**: `op=0x4014` `para=1` `lens=(188,0,0)` (`MTK_CCCI_RPC_OP_AMMS_DRDI_CTRL`, `port_rpc.c:1461`), clean teardown (`MTCMOS OFF`, `flight_mode(1)`, `rmmod_ok=True`, `modules_remaining=[]`, `wwan0_after=False`, `same_boot=True`).
- **Next concrete step:** Implement stock-verified `MTK_CCCI_RPC_OP_AMMS_DRDI_CTRL` (`0x4014`) in the loadable modem modules and re-test one live cycle toward `HS3`.

---

### 26. Q1 RPC `0x4014` (`AMMS_DRDI_CTRL`) -> `HS3_READY` + `#97` Live `DPMAIF`/`wwan0` Cycle (`7.3.8-g0e1256c31112`, `#96`, `#97`, `2026-12-18`)

- **Implementation, drift guard, host checks & build (`ad11cff55`, `KINGKONG_11`, `7.3.8-g0e1256c31112`, `boot_id=3d0b05f1-42b3-4ee5-a2bf-3172b6077f42`):**
  - Derived `MTK_CCCI_RPC_OP_AMMS_DRDI_CTRL` (`0x4014`) request/reply layout from `beryl-u-oss` (`port_rpc.c:1320-1378,1461`), stock `ccci_rpcd` (`0x61bc..0x6750`, `0x7100..0x7250`, `0x7ad8..0x7b7c`), and `md1img_a` MKIMG headers (`md1drdi` `0x1fa4fa0+0x394a0`). Implemented `mtk_ccci_rpc_handle_amms_drdi()` (`mtk-ccci-hs.[ch]`), read-only `md1drdi` copy to `SMEM_USER_MD_DRDI` (`0x41`), numeric-only unhandled Q1 RPC drift guard (`mtk_md1_record_unhandled_rpc_op()` in `mtk-md1-boot.c`, `RE_Q1_RPC_ERR` in `kingkong-11-modem-probe`), and host tests.
  - `git diff --check` clean; `checkpatch.pl` `0` errors/`0` warnings; targeted tests `89/89` OK; full host suite `181` tests (`178` passed, `1` skipped, `2` pre-existing unrelated PVR GPU timeouts); rebuilt all `7` `.ko`s in `out/modem-modules/` (`vermagic=7.3.8-g0e1256c31112`).
- **Preflight & single live cycle (`2026-12-18T15:30:16Z`, `--execute-live --allow-md1-release --allow-dpmaif-probe --sensitive-root-mode real --fs-mode-param fs_real_roots --confirm-live-probe CONFIRM --owner-decision issue96-rpc-0x4014-drdi-ctrl --observe-seconds 30 --evidence-dir /tmp/modem-probe-96`):**
  - Preflight: `uname -r == 7.3.8-g0e1256c31112`, `0` modem modules, `0` `/mnt/vendor/*` mounts, 3/3 recovery copies `PASS`, `--dry-run` `12/12` `[PASS]`.
  - **Q1 RPC (`33`, `rpc_unhandled=0`, `rpc_unhandled_ops=[]`, `last_rpc=0x4014`):** `27` earlier boot requests + `6` `0x4014` replies (`seq=27..32`, `reply_len=44`, `ret=0`, `st=0x00`: `1` `cmd=1` INIT `sets=7` + `5` `cmd=2` COPY `sets=7` ending `is_last=1`).
  - **Q4 FS (`889`, `fs_denied=11`, `fs_unhandled=0`, `fs_pol_stop=0`, `last_fs=0x1022`, `fs_st=0`) & zero exceptions (`ccif_ex=False`, `wdt_irq=0`, `ex=0`, `v5=False`, `0` kernel faults; `ccci_shm_bm.c:602` GONE).**
  - **`#96` `HS3_READY` & control channel UP:** `HS1` + `HS2` (`172/864`) -> **`hs3=True` (`1`)**, `hs_rc=0`, `fsm=4 READY`, `fail=0 NONE`, `irq=(964,0)`, `rchnum=0x00008013`, `HS3 verified: data0=0xffffffff ch=0 seq=1 assert=1 boot_ready_id=0x00000000`, `CCISM_0x13 Q0 rx_head: ffffffff 00000000 80010000 00000000`, `CCISM_0x13 Q5 rx_head (len=59): ch=10` (`CCCI_UART2_RX`).
  - **`#97` Live `DPMAIF` v3 + `wwan0` OK:** `DPMAIF WWAN netdev & data path registered: links=1 max_links=22 txq=4 depth=2047 budget=128 mtu=1500..3000`, `ip link` observed `wwan0` `DOWN` for `30 s`, `l2_err=0`, `tx_err=0`, clean teardown (`MTCMOS OFF`, `flight_mode(1)`, `rmmod_ok=True`, `modules_remaining=[]`, `wwan0_after=False`, `same_boot=True`).
- **Next concrete step:** Implement Q5 `WWAN_PORT_AT` (`/dev/wwan0at0`, `CCCI_UART2` `10/12`) + `WWAN_PORT_MIPC` (`CCCI_MIPC0` `214/215`) and run one live cycle for AT/MIPC + SIM1 registration check, then PDP data call.
