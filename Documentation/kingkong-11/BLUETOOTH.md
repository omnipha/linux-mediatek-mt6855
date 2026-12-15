# Cubot KingKong 11 · Bluetooth Bring-Up Prep & CONNAC 1.x Stack Audit (`#34`)

> **Status:** Read-only stack audit, firmware inventory (read-only SSH from device `/vendor/firmware`), and repo-side `CONFIG_BT` / `CONFIG_BT_HCIUART` defconfig prep complete. **Soak gate active (`#22`/`#23`):** zero flashes, zero reboots, zero module loads, zero CONNSYS power-cycles, zero writes to the device. On-device BT power-on and `hci0` bring-up wait until after the 12 h soak finishes.

---

## 1. Measured & Audited State (2026-12-14)

- **Hardware architecture:** MT6855 N-die (`0x6855`) + MT6631 A-die (`0x6631`, `PRIMARY_ADIE`) CONNAC 1.x integrated CONNSYS, shared with live Wi-Fi (`wlan0`).
- **Live bus & DT nodes (read-only check on running `7.3.8-g4906f547ef70`, stock `vendor_boot_a` DTB):**
  - `/soc/btif@1100c000` (`compatible = "mediatek,btif"`): BTIF MMIO `0x1100c000` (4 KiB), APDMA TX `0x11300c00` (128 B), APDMA RX `0x11300c80` (128 B), IRQs GIC SPI `458` (BTIF), `437` (TX DMA), `438` (RX DMA), clocks `btifc` / `apdmac`. Bound to `btif_drv.ko`.
  - `/soc/consys@18002000` (`compatible = "mediatek,mt6855-consys"`): CONNSYS EMI reserved region `0x7b000000..0x7b4fffff` (5 MiB). Bound to `wmt_drv.ko`.
  - `uart1` (`serial@11002000`) is disabled in `mt6855.dtsi`, has no BT child node in `mt6855-cubot-kingkong-11.dts`, and is **not connected to MT6631 Bluetooth** — CONNAC 1.x uses the internal on-SoC BTIF + APDMA bus (`btif@1100c000`), not an external 8250 UART.
- **Loaded CONNSYS module stack (built via `scripts/build-mt6855-wifi.sh` from `~/github_repos/beryl-mainline-linux`):**
  - `btif_drv.ko`, `mtk_wifi_shim.ko`, `wmt_drv.ko`, `wmt_chrdev_wifi.ko`, `wlan_6855_axi.ko` (`wlan_drv_gen4m_6855.ko`).
  - Active char devices: `/dev/stpwmt` (`190:0`), `/dev/wmtWifi` (`242:0`), `/dev/wmtdetect` (`154:0`).
  - Missing: no `/dev/stpbt`, no `hci0`, no BT HCI/STP bridge module.
- **Key live boot observation (`journalctl -k -b`, read-only):**
  - During CONNSYS power-on for Wi-Fi, `wmt_drv` **already detects A-die `0x6631`, resolves `soc2_2_ram_bt_1b_1_hdr.bin` (`type=0`, `emiOff=0x170000`), and downloads the full 690,412-byte (`0xa88ec`) BT RAM patch into CONNSYS EMI (`0x7b170000`)** before releasing MCU reset (`mt6835.c:polling_consys_chipid` → `mtk_wcn_soc_rom_patch_dwn`), and opens `btif@1100c000` (`mtk_wcn_btif_open succeed`):
    ```text
    consys_adie_chipid_detect:A-die chip id = 6631
    wmt_ctrl_rom_patch_info_local:local patch info: soc2_2_ram_bt_1b_1_hdr.bin type=0 hdrType=0 emiOff=0x170000
    mtk_wcn_soc_rom_patch_dwn:[RomPatch]BTime=20240715113540,HVer=0x8a00,SVer=0x8a00,Platform=ALPS
    mtk_wcn_soc_rom_patch_dwn:[Rom Patch]Name=soc2_2_ram_bt_1b_1_hdr.bin,EmiOffset=0x170000,Size=0xa88ec
    mtk_wcn_btif_open:btif_open succeed
    ```
  - Dedicated `connsys_bt_a` partition is verified all-zero (8 MiB placeholder, same as `connsys_wifi_a` and `connsys_gnss_a`).

---

## 2. Stack Audit: `btif_drv`, `wmt_drv`, and `wmt_chrdev_wifi`

Audited against the exact sources staged by `scripts/build-mt6855-wifi.sh` (`~/github_repos/beryl-mainline-linux/drivers/{btif_drv,wmt_drv,wmt_chrdev_wifi}`) and cross-checked against live `/proc/kallsyms` on KingKong 11.

### 2.1 Transport Layer (`btif_drv` + `wmt_drv/common_main/linux/stp_btif.c`)

- `btif_drv` (`common/mtk_btif.c`, `common/mtk_btif_exp.c`) drives `btif@1100c000` + APDMA TX/RX and exports `mtk_wcn_btif_open`, `mtk_wcn_btif_close`, `mtk_wcn_btif_write`, `mtk_wcn_btif_rx_cb_register`, `mtk_wcn_btif_wakeup_consys`, `mtk_wcn_btif_dpidle_ctrl`.
- `wmt_drv` (`stp_btif.c:75-103`) exclusively opens the single BTIF instance as `BTIF_OWNER_NAME = "CONSYS_STP"` and binds `mtk_wcn_consys_stp_btif_tx` to `STP_BTIF_IF_TX` (`wmt_core.c:905, 1798` selects `MTKSTP_BTIF_MAND_MODE`).
- **Implication:** Any BT HCI driver **must** sit above `wmt_drv`'s STP multiplexer on channel `BT_TASK_INDX` (`0`); opening `btif_drv` directly would collide with live WMT/STP traffic shared with Wi-Fi.
- `wmt_chrdev_wifi` (`wmt_cdev_wifi.c`, `wifi_pwr_on.c`) is strictly Wi-Fi (`/dev/wmtWifi`, `mtk_wcn_wlan_*`) and has no BT code paths.

### 2.2 Does WMT Expose BT Power-On? **Yes.**

- `CFG_FUNC_BT_SUPPORT` is compiled in as `1` (`wmt_drv/common_main/core/include/wmt_func.h:37`).
- `gpWmtFuncOps[WMTDRV_TYPE_BT]` (`WMTDRV_TYPE_BT = 0`) is registered to `wmt_func_bt_ops = { .func_on = wmt_func_bt_on, .func_off = wmt_func_bt_off }` (`wmt_core.c:53`, `wmt_func.c:69-73`).
- **Power-on call chain (`wmt_exp.c:193-224` → `wmt_core.c:1308-1368` → `wmt_func.c:300-355`):**
  1. `mtk_wcn_wmt_func_on(WMTDRV_TYPE_BT)` / `mtk_wcn_wmt_func_off(WMTDRV_TYPE_BT)` (both live-exported in `wmt_drv` `/proc/kallsyms`) queue `WMT_OPID_FUNC_ON` / `WMT_OPID_FUNC_OFF` on `WMTDRV_TYPE_BT (0)`.
  2. If CONNSYS is not yet powered, `opfunc_func_on` powers CONNSYS on first (`opfunc_pwr_on`, which downloads `soc2_2_ram_bt_1b_1_hdr.bin`, `wifi`, and `mcu` ROM patches into EMI).
  3. `wmt_func_bt_on` calls `wmt_core_ctrl(WMT_CTRL_SOC_PALDO_CTRL, BT_PALDO, PALDO_ON)` → `mt6835.c:consys_hw_bt_vcn33_ctrl()` (`lines 2173-2194`). For `PRIMARY_ADIE` (`0x6631`) this returns `0` immediately because `consys_hw_vcn18_ctrl()` (`mt6835.c:1788-1795`) already powers `MT6685` CONCK, `VRFIO18`, `VCN33_1`, and `VCN33_2` during CONNSYS power-on.
  4. `wmt_func_bt_on` then calls `wmt_core_func_ctrl_cmd(WMTDRV_TYPE_BT, MTK_WCN_BOOL_TRUE)` (`wmt_core.c:446-491`), transmitting WMT command `eType = WMT_PKT_TYPE_CMD (0x01)`, `eOpCode = OPCODE_FUNC_CTRL (0x06)`, `aucParam = { 0x00 /* BT */, 0x01 /* ON */ }` over STP `WMT_TASK_INDX (4)`, awaits the 5-byte WMT event, and sets `WMT_BT_ON` in `gBtWifiGpsState`.
- **Whole-chip reset notification API (live-exported):** `mtk_wcn_wmt_msgcb_reg(WMTDRV_TYPE_BT, cb)` (`wmt_exp.c:379`, delivers `WMTMSG_TYPE_RESET` with `WMTRSTMSG_RESET_START` / `WMTRSTMSG_RESET_END`).
- **Userspace debug ioctl on `/dev/stpwmt` (`wmt_dev.c:103, 933-943`, active since `WMT_DBG_SUPPORT=1` in `wmt_drv/Kbuild:23`):**
  - `WMT_IOCTL_FUNC_ONOFF_CTRL` = `_IOW(0xa0, 6, int)`:
    - `arg = 0xBEEF0000` (`(0xBEEF000 << 4) | WMTDRV_TYPE_BT`) → `mtk_wcn_wmt_func_on(WMTDRV_TYPE_BT)`
    - `arg = 0xDEAD0000` (`(0xDEAD000 << 4) | WMTDRV_TYPE_BT`) → `mtk_wcn_wmt_func_off(WMTDRV_TYPE_BT)`

### 2.3 Does WMT/STP Expose an HCI-Consumable Transport Endpoint? **Yes (kernel API, 2 RX modes).**

Because `wmt_drv/Kbuild:17` defines `-DMTK_WCN_WMT_STP_EXP_SYMBOL_ABSTRACT`, `stp_exp.h:63` sets `STP_EXP_HID_API_EXPORT = 0`, and `wmt_drv` exports the complete STP channel API for `BT_TASK_INDX = 0` (every symbol below was verified present in live `/proc/kallsyms`):

| Symbol (`wmt_drv`) | Source | Role for a BT HCI Bridge (`BT_TASK_INDX = 0`) |
|---|---|---|
| `mtk_wcn_wmt_func_on(WMTDRV_TYPE_BT)` / `mtk_wcn_wmt_func_off(WMTDRV_TYPE_BT)` | `wmt_exp.c:193-224` | Power BT subsystem on/off inside CONNSYS (`WMTDRV_TYPE_BT = 0`). |
| `mtk_wcn_wmt_msgcb_reg(WMTDRV_TYPE_BT, cb)` | `wmt_exp.c:379` | Receive CONNSYS reset start/end notifications (`WMTRSTMSG_RESET_*`). |
| `mtk_wcn_stp_is_ready()` | `stp_core.c:3249` | Check whether STP link over BTIF is ready for traffic. |
| `mtk_wcn_stp_send_data(buf, len, BT_TASK_INDX)` | `stp_core.c:2595-2782` | TX: wraps H4 HCI packet (`[type_byte, payload...]`) in STP mandatory-mode header/CRC (`type = 0`), handles STP PSM wakeup/locks, transmits via `STP_BTIF_IF_TX`. |
| `mtk_wcn_stp_set_bluez(MTK_WCN_BOOL_TRUE)` + `mtk_wcn_stp_register_if_rx(rx_cb)` | `stp_core.c:3271`, `stp_exp.c:178` | **Direct BlueZ RX fast-path:** in both `stp_sdio_process_packet()` (`stp_core.c:265-273`, used by `MTKSTP_BTIF_MAND_MODE` at `stp_core.c:1930`) and `stp_process_packet()` (`stp_core.c:1334-1344`), demuxed `BT_TASK_INDX` payloads bypass the ring buffer and invoke `rx_cb(data, size)` directly. |
| `mtk_wcn_stp_register_event_cb(BT_TASK_INDX, cb)` + `mtk_wcn_stp_receive_data(buf, len, BT_TASK_INDX)` + `mtk_wcn_stp_is_rxqueue_empty(BT_TASK_INDX)` | `stp_exp.c:225`, `stp_core.c:2854-2947` | **Ring-buffer RX path (`bluez == FALSE`):** STP copies demuxed `BT_TASK_INDX` bytes into the 16 KiB `stp_core_ctx.ring[0]` and signals `cb`; consumer drains in workqueue/kthread or `/dev/stpbt` read path. |

**What is missing in the ported stack:** `wmt_drv/common_detect/drv_init/bluetooth_drv_init.c:24` contains only a weak no-op stub `mtk_wcn_stpbt_drv_init()` (`"Not implement mtk_wcn_stpbt_drv_init"`). Neither `beryl-mainline-linux` nor this repository provides an HCI/STP BT driver (`stpbt` or `hci_mtk_stp`).

---

## 3. Feasibility Verdict & First Concrete Blocker

| Approach | Feasibility | Evidence & First Concrete Blocker |
|---|---|---|
| **Reuse upstream `drivers/bluetooth/btmtkuart.c` / `serdev`** | **Not feasible** | **First concrete blocker — physical transport mismatch:** `btmtkuart.c` is strictly a `serdev_device_driver` for standard Linux `ttyS*` UARTs (`btmtkuart.c:992-1010`, matching only `mt7622`/`mt7663u`/`mt7668u`) and tries to own CONNSYS power/reset/FW download itself via vendor HCI opcode `0xfc6f` (`mtk_hci_wmt_sync`, `btmtkuart.c:90-123`). MT6855 + MT6631 BT is **not** wired to `uart1` (`0x11002000`) or any AP `ttyS*`; it runs over the internal on-SoC `btif@1100c000` + APDMA bus multiplexed with WMT/Wi-Fi inside `wmt_drv`. |
| **Thin custom `hci_mtk_stp` (or `stpbt`) kernel module over `wmt_drv`'s exported STP-over-BTIF API** | **Feasible (~250 LOC)** | **First concrete blocker — missing HCI-to-STP bridge module:** all lower layers (`btif_drv`, `wmt_drv`, BT ROM patch EMI download, `mtk_wcn_wmt_func_on/off`, and `mtk_wcn_stp_*` `BT_TASK_INDX` TX/RX symbols) are already live on KingKong 11. What is missing is a small out-of-tree kernel module registering `struct hci_dev` (`hci_alloc_dev` / `hci_register_dev`, `HCI_PRIMARY`) whose `.open`/`.close` call `mtk_wcn_wmt_func_on/off(WMTDRV_TYPE_BT)`, `.send` calls `mtk_wcn_stp_send_data(..., BT_TASK_INDX)` with 1-byte H4 packet type prefix, and RX feeds `h4_recv_buf()` (`CONFIG_BT_HCIUART_H4` / `bt_skb_alloc` + `hci_recv_frame`) from either the `set_bluez(TRUE)` + `register_if_rx` fast-path or the `register_event_cb(BT_TASK_INDX)` + `stp_receive_data` ring path. |

**Recommendation:** Write a minimal `hci_mtk_stp.ko` module directly bridging `struct hci_dev` ↔ `wmt_drv` STP `BT_TASK_INDX` (avoiding the Android `/dev/stpbt` char device + userspace `btattach` indirection, while keeping `CONFIG_BT_HCIUART=m` + `CONFIG_BT_HCIUART_H4=y` available for H4 helpers and fallback testing).

---

## 4. Stock Firmware Inventory (Device `/vendor/firmware`, Read-Only SSH)

Collected read-only on 2026-12-14 from `/vendor/firmware/` on `KINGKONG_11`. **Blobs stay on-device and never enter git.**

| Filename | Size (B) | SHA-256 | Header Metadata (`wmt_rom_patch`) / Notes |
|---|---|---|---|
| `soc2_2_ram_bt_1b_1_hdr.bin` | 690,460 | `e8120b4f214ab490245db6bc9e5eca88b56b9a39636b4c3c3811145f998bd7b6` | **Active (`1b`):** `BTime=20240715113540`, `ALPS`, `HVer=0x8a00`, `SVer=0x8a00`, `emiOff=0x170000`, payload `0xa88ec` B — **already loaded into EMI `0x7b170000` by `wmt_drv` on boot** |
| `soc2_2_ram_bt_1c_1_hdr.bin` | 692,156 | `eeaf96ad2eac13e2fe5eb1ab3bb6ff909ebd1005d5a0addb20abe2bc0533d350` | Alternate `1c` revision (`BTime=20240715113538`, `HVer=0x8a00`, `SVer=0x8a00`, `emiOff=0x170000`); unused on this unit (`1b` is required for RF cal) |
| `soc2_2_ram_mcu_1b_1_hdr.bin` | 186,984 | `23d4c2577b261138531ebda3b8266715c5802cbb823f3ba93505cc584c5efde6` | **Active (`1b`):** CONNSYS MCU ROM patch (`BTime=2407151130010000`, `emiOff=0x0`, payload `0x2da38` B) — loaded by `wmt_drv` on boot |
| `soc2_2_ram_mcu_1c_1_hdr.bin` | 186,380 | `45d596d9c6270c5dca43de0ff447a8beedac36019498842fab9815c6e3ab2ab6` | Alternate `1c` MCU patch (unused) |
| `soc2_2_ram_wifi_1b_1_hdr.bin` | 241,524 | `46be4b4af807e041b1663101c6245eed6c656d7aa73b6c988f3ca35022792b07` | **Active (`1b`):** Wi-Fi ROM patch (`emiOff=0x2a0000`, payload `0x3af44` B) — loaded by `wmt_drv` on boot |
| `soc2_2_ram_wifi_1c_1_hdr.bin` | 243,608 | `350e2e871907e2c2b26a3a84dd130743368773ae5ec1a14d710515752fc15179` | Alternate `1c` Wi-Fi patch (unused) |
| `WMT_SOC.cfg` | 194 | `fb00b4bcd09c48a06616eb4803919d74f38067ded909e035fbc2e6ba65a279a2` | Static CONNSYS coex/RF config (`coex_wmt_ant_mode=1`, `co_clock_flag=1`, `bt_tssi_from_wifi=3`, `bt_tssi_target=3776`) |

> Note: `connsys_bt_a` partition (8 MiB) is all-zero. Factory BT `BD_ADDR` calibration (if stored in stock `nvram` alongside Wi-Fi calibration) stays off-git and will be checked post-soak without committing any device address.

---

## 5. Repo-Side Kconfig Prep (`omnipha_mt6855_defconfig`)

Added minimal, module-only Bluetooth core + HCI UART/H4 symbols to `arch/arm64/configs/omnipha_mt6855_defconfig`:

- `CONFIG_BT=m` (produces `bluetooth.ko`, selects `CRC16`, `CRYPTO_ECDH`)
- `CONFIG_BT_BREDR=y`, `CONFIG_BT_LE=y`
- `CONFIG_BT_RFCOMM=m`, `CONFIG_BT_RFCOMM_TTY=y` (`rfcomm.ko`)
- `CONFIG_BT_HIDP=m` (`hidp.ko`)
- `CONFIG_BT_HCIUART=m`, `CONFIG_BT_HCIUART_H4=y` (`hci_uart.ko`, `BT_HCIUART_SERDEV=y` auto-selected via `CONFIG_SERIAL_DEV_BUS=y`)

`make O=out ARCH=arm64 LLVM=1 Image modules mediatek/mt6855-cubot-kingkong-11.dtb` builds cleanly with 0 new warnings.

---

## 6. Next Steps (Gated on 12 h Soak Completion)

1. Install rebuilt `Image` + `bluetooth.ko` / `rfcomm.ko` / `hidp.ko` / `hci_uart.ko` modules on KingKong 11 after the soak harvest completes.
2. **CONNSYS BT power-on smoke test:** issue `WMT_IOCTL_FUNC_ONOFF_CTRL` (`0xBEEF0000` on / `0xDEAD0000` off) on `/dev/stpwmt` while `wlan0` is active and verify `wmt_func_bt_on` returns `0` with zero Wi-Fi regression.
3. **Implement `hci_mtk_stp.ko`:** add a thin out-of-tree `hci_dev` ↔ `wmt_drv` STP `BT_TASK_INDX` bridge module built alongside the CONNSYS stack in `scripts/build-mt6855-wifi.sh`.
4. **On-device verification:** `hciconfig hci0 up`, `btmgmt info` (confirm HCI version, MT6631 LMP/firmware version, BD_ADDR), BR/EDR + BLE inquiry/scan, and Wi-Fi + BT coexistence check; record measurements in `status-details.md` and update `STATUS.md`.

---

## 7. Live Bring-Up Verification (`2026-12-15`, `7.3.8-gcf73069f69e5`, `#47` CLOSED)

Measured on Cubot KingKong 11 (`KINGKONG_11`), mainline `7.3.8-gcf73069f69e5` (`93fd2c380` CONNSYS PMIC deferral intact — zero CONNSYS/RF rails touched, `wmt_drv` RF calibration ordering untouched):

- **Kernel-owned driver & DT binding (zero userspace hacks, no `hci_vhci`):**
  - Added `drivers/bluetooth/hci_mtk_stp/hci_mtk_stp.c` (`hci_mtk_stp.ko`, built with `LLVM=1 W=1` 0 warnings via `scripts/build-mt6855-wifi.sh` against `wmt_drv/Module.symvers`).
  - Added `mt6631-bt` (`compatible = "mediatek,mt6631-bt"`) to `drivers/soc/mediatek/mt6855-cubot-kingkong-11-overlay.dtso` and `arch/arm64/boot/dts/mediatek/mt6855-cubot-kingkong-11.dts`.
  - Uses `wmt_drv` exported kernel APIs directly: `mtk_wcn_wmt_func_on(WMTDRV_TYPE_BT)` / `mtk_wcn_wmt_func_off`, `mtk_wcn_wmt_msgcb_reg(WMTDRV_TYPE_BT, ...)` (reset notification), `mtk_wcn_stp_register_event_cb(BT_TASK_INDX, ...)` + `mtk_wcn_stp_receive_data()` -> `h4_recv_skb()`, and `mtk_wcn_stp_send_data(..., BT_TASK_INDX)`.
  - MT6631 (`PRIMARY_ADIE`) requires no extra PMIC rails (`consys_hw_bt_vcn33_ctrl` is a no-op returning 0); `wmt_drv` already loads `soc2_2_ram_bt_1b_1_hdr.bin` and completes BT RF calibration (`Calibration end` + `Backup success`) at boot.
  - Added `HCI_QUIRK_BROKEN_LOCAL_EXT_FEATURES_PAGE_2` because MT6631 advertises `LMP_SYNC_TRAIN` in extended features page 2 while rejecting `HCI_OP_READ_SYNC_TRAIN_PARAMS` (`0x0c77`) with status `0x01` (`-EOPNOTSUPP` / `-56`).
- **Live measurements on device (`bluez 5.88-1+b1`):**
  - Probe: `probe of mt6631-bt with driver hci-mtk-stp returned 0 after 521 usecs`.
  - `hciconfig -a`:
    - `hci0: Type: Primary  Bus: SMD`, `UP RUNNING`
    - `HCI Version: 5.4 (0xd) Revision: 0x1511`, `LMP Version: 5.4 (0xd) Subversion: 0x2407`, `Manufacturer: MediaTek, Inc. (70)`
    - `ACL MTU: 1021:6`, `SCO MTU: 184:1`
    - `RX bytes: 6898 events: 191 errors: 0`, `TX bytes: 3523 commands: 68 errors: 0`
  - `btmgmt --index 0 power on`: `hci0 Set Powered complete`.
  - `btmgmt --index 0 info`: `Index list with 1 item`, `version 13`, `manufacturer 70`, `current settings: powered ssp br/edr le secure-conn ll-privacy` (BD_ADDR redacted).
  - `btmgmt --index 0 find -l`: discovered 9+ nearby BLE devices (`RSSI -47` to `-100 dBm`, valid AD payloads; device MACs/names redacted).
  - Coexistence & stability: `0` `[STP] <ASSERT>`, `0` SError/Oops/panic, `wlan0` SSH uninterrupted, CONNSYS RF cal intact, `93fd2c380` PMIC deferral intact (`mt6685_consys`/`mt6363-consys`/`mt6369-consys` skipped), continuous uptime `1759 s`.

