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
