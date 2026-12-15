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
