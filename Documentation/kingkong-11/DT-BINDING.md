# Cubot KingKong 11 · Stock-FDT Binding & Boot-Time DT Overlay (`#48`)

> **Status:** VERIFIED LIVE on `7.3.8-g2ef2115ca73d` (`0be2afa6f` + `2ef2115ca`, 2026-12-14, `boot_a`-only flash, stock `vendor_boot_a` + `dtbo_a` untouched). All five previously unbound subsystems (`#32` sensors, `#33` flash/torch/IR LED, `#35` microSD, `#36` vibrator, `#40` rugged key) bind cleanly at runtime with zero regressions to boot survival, display handover, UFS, Wi-Fi, GPU, audio, or watchdog.

## Why LK Passes the Stock FDT

Cubot KingKong 11 (`KINGKONG_11`, MT6855) boots with **Android Boot Image Header v4** (`boot_a` = 64 MiB AVB 1.0 hash footer, `vendor_boot_a` = 64 MiB, `dtbo_a` = 8 MiB):

- Header v4 has **no DTB slot in `boot.img`** — the base DTB lives in `vendor_boot_a` (`dt_table` @ `0x1596040`, 233,283 B, `model = "MT6855"`, `compatible = "mediatek,MT6855"`) and board overlays live in `dtbo_a` (32,064 B).
- At boot, MediaTek LK (`lk_a`) loads the `vendor_boot_a` DTB, applies `dtbo_a` entry 0, and **dynamically patches** the live FDT before jumping to Linux:
  - `/chosen`: `atag,videolfb`, `atag,videolfb-fb_base_h`, `atag,videolfb-fb_base_l`, `atag,videolfb-vramSize`, `atag,boot`, `atag,chipid`, `atag,devinfo`, `atag,masp`, `bootargs`, `kaslr-seed`, `linux,initrd-{start,end}`, `log_store`, `mrdump,*`, `ram_console`.
  - `/memory`: `reg` (15.2 GiB DRAM) and `mblock_info` (22,552 B).
  - `/reserved-memory`: 38 `mblock-*` regions (including `mblock-10-pstore`, `mblock-13-framebuffer`, `mblock-16-BL31-reserved`, `mblock-19/20-tee-*`, `mblock-32-me_GPUEB_SHARED`, `mblock-37-consys_emi_reserved`, `mblock-38-shared-dma-pool_wifi-reserve-memory_dma`).
- Importantly, the stock `vendor_boot_a` + `dtbo_a` FDT retains `/__symbols__` (**591 symbols**, including `pio`, `i2c1`, `spi2`, `mmc1`, `leds`, `mt6369_vibr`).

## Mechanism Comparison

| Option | `boot_a`-only? | Preserves LK `/chosen` & 38 `mblock-*`? | Unblocks `#32` AP sensor remux? | Upstream cleanliness & risk | Verdict |
|---|---|---|---|---|---|
| **A. Appended/embedded full mainline DTB** (replacing stock FDT early in `arch/arm64`) | Yes (inside `Image`) | Requires custom early-FDT merger to copy `/chosen/*`, `mblock_info`, 38 `mblock-*` | Yes | High boot-survival risk; breaks out-of-tree `wmt_drv` (CONNSYS) & `pvrsrvkm_mt6855` (GPU) stock DT consumers | Rejected |
| **B. Built-in compiled DTBO overlay (`of_overlay_fdt_apply()` at `postcore_initcall`)** | **Yes** (embedded in `Image` via Kbuild `%.dtbo.o`) | **100% preserved untouched** | **Yes** (adds `i2c1`/`spi2` pinctrl & children) | Follows upstream Linux (`imx8mp-hdmi-tx-connector-fixup.c`); zero driver hacks; board-gated no-op on other MT6855 phones | **Chosen** |
| **C. Direct stock-FDT compat bindings in subsystem drivers** | Yes | Yes | **No** (stock FDT lacks AP sensor children & keeps pins on SCP) | Pollutes 4+ upstream drivers (`mtk-sd`, `regulator-haptic`, custom `sgm3140`/`yft_customkey` drivers) | Rejected |

## Chosen Implementation (`0be2afa6f`)

- **Overlay source:** [`drivers/soc/mediatek/mt6855-cubot-kingkong-11-overlay.dtso`](../../drivers/soc/mediatek/mt6855-cubot-kingkong-11-overlay.dtso) (compiled via Kbuild `scripts/Makefile.dtbs` into `mt6855-cubot-kingkong-11-overlay.dtbo`, `4,025 B`, SHA-256 `3cb40df88a98066d6cbd049e4a673e2c6a5d678834c2f99e304f18112cd41c58`, embedded as `.rodata`).
- **Loader:** [`drivers/soc/mediatek/mt6855-cubot-kingkong-11-overlay.c`](../../drivers/soc/mediatek/mt6855-cubot-kingkong-11-overlay.c), enabled by `CONFIG_MTK_MT6855_CUBOT_KINGKONG_11_STOCK_OVERLAY=y` (`CONFIG_OF_OVERLAY=y`).
- **Initcall timing:** `postcore_initcall` — runs **after** `driver_init()` → `of_core_init()` (live tree + `/sys/firmware/devicetree/base` kobjects ready) and **before** `arch_initcall_sync` → `of_platform_default_populate_init()` (no platform devices created or probed yet).
- **Board isolation guard:** applies **only** when:
  1. `!of_machine_is_compatible("cubot,kingkong-11")` (skips mainline DTB boots),
  2. `of_machine_is_compatible("mediatek,MT6855")`, AND
  3. KingKong 11 stock DTBO signature nodes `/yft_customkey_f1` (`mediatek,yft_customkey`) and `/i2c@11db1000/sgm3140@63` (`mediatek,sgm3140`) are present.
  Other MT6855 boards (e.g. Redmi Note 14 5G `beryl`) are untouched.
- **Error safety:** if `of_overlay_fdt_apply()` ever fails, the loader logs `pr_err`, cleans up any partial changeset via `of_overlay_remove()`, and returns `0` so boot continues without panic.
- **LK handover & `93fd2c380` deferral:** zero nodes under `/chosen`, `/memory`, `/reserved-memory`, `spmi@1c804000`, `consys`, `13000000.rgx`, display/DSI, touch, UFS, or audio are modified. `mt6363-consys`, `mt6369-consys`, `mt6685_consys`, `VRFIO18`, `VCN13`, `VCN33_1/2`, `VDIGRF`, and `VANT18` remain deferred.

## Rollback Procedure

Because stock `vendor_boot_a` and `dtbo_a` are never modified, rolling back requires only restoring `boot_a` (`/dev/sdc30`):

1. **Before flashing:** dump live `boot_a` on the build host and record its SHA-256:
   ```bash
   ssh root@172.16.42.1 "dd if=/dev/disk/by-partlabel/boot_a bs=1M status=none" \
     > /home/gregor/firmware/cubot-kingkong-11/rollback/boot_a-<krel>.img
   sha256sum /home/gregor/firmware/cubot-kingkong-11/rollback/boot_a-<krel>.img
   ```
   `kingkong-11-kernel-update` also saves an on-device copy at `/var/backups/kingkong11-ota/boot_a.prev.img`.
2. **Online rollback (SSH live):**
   ```bash
   kingkong-11-kernel-update --boot /var/backups/kingkong11-ota/boot_a.prev.img --reboot
   ```
3. **Offline rollback (Preloader `0e8d:2000`):** hold Power 10 s to enter Preloader and flash the host rollback image to `boot_a` via `antumbra -b libusb`.

## Measured Results (`2026-12-14`, `7.3.8-g2ef2115ca73d`)

- **Pre-flash rollback backup:** `/home/gregor/firmware/cubot-kingkong-11/rollback/boot_a-7.3.8-ge50e1a9d50a8.img` (`SHA-256 98e1bb2bb7abde494733aad59d478499194d7289dfaadb763b936120f49cde47`).
- **Flashed `boot_a`:** `boot.img` `SHA-256 4ab111c7b60629f76c128ffd31817d8ce046da1d361abe8debf2056aef109b7c` (readback-verified).
- **Boot survival (`uptime >= 398 s`):** `0` `[STP] <ASSERT>` / SError / `Kernel panic`; CONNSYS RF cal pass (`CONSYS-HW-PWR-ON finish(0)`, `tx/rx done iRet=0`, `wmt call wlan probe ok`); `ufshcd-mtk` `rc=0`; rootfs `/dev/sdc66 ext4 rw`; `systemd running` (`0` failed units); SSH live over `wlan0` and `usb0`; `deck` `active/running` (`NRestarts=0`); `/proc/pvr/status` `OK` (`HWR Event Count: 0`); `watchdog0` `active` `60 s`; `card0-DSI-1` `connected` `1080x2400`, `atag,videolfb*` & `mblock-13-framebuffer` intact, `lcd-backlight` `805/1023`, touch `event3` live, audio card `0 [mt6855mt6369]` intact, zero CONNSYS/RF rails owned by kernel.
- **Overlaid subsystem binding summary:**
  - `#32` sensors: `GPIO139/140` → mode `1` (`SCL1`/`SDA1`), `GPIO69..72` → mode `2` (`SPI2_*`), `mmc5633_i2c` bound `1-0030` (`iio:device1` `mmc5603`, ID `0x12`), `spi2.0` `sh5001` WHO_AM_I `0xA1`, `i2c-1 @ 0x46` (`stk3a5x`) `-ENXIO`.
  - `#33` flash/torch/IR LED: `sgm3140` bound (`white:flash`), `leds-gpio` bound (`ir:torch`, `red`), default-OFF and 100 ms pulse toggles verified (`GPIO4`, `GPIO20`/`GPIO21`).
  - `#35` microSD: `mtk-msdc` bound `11240000.mmc` (`rc=0`), `/sys/class/mmc_host/mmc0` registered, `cd-gpios` `GPIO14` active-low (`in hi` = absent), `mt6369_vmch`/`mt6369_vmc` linked.
  - `#36` vibrator: `regulator-haptic` bound (`rc=0`), `/dev/input/event2` (`EV_FF`/`FF_RUMBLE`), `mt6369_vibr` `use_count 0 -> 1 -> 0` (`2800 -> 3000 -> 2800 mV`) proven.
  - `#40` rugged key: `gpio-keys` bound (`rc=0`), `/dev/input/event0` (`KEY_F1`); note `GPIO60` reads `in lo` under `bias-disable` (needs `bias-pull-up` in a follow-up for `#40` press proof).

## Front TDDI Touchscreen `drm_panel_follower` Binding (`#76`)

- **Mainline board DTS (`arch/arm64/boot/dts/mediatek/mt6855-cubot-kingkong-11.dts`):**
  - `&dsi0 / front_panel: panel@0` (`hf,icnl9922c,dphy,vdo`, `chipone,icnl9922c`) is referenced by `&spi3 / touch@0` via the standard mainline `panel = <&front_panel>;` property, and `touch@0` uses `interrupts = <22 IRQ_TYPE_EDGE_FALLING>;` matching the ICNL9922C active-low INT output on `GPIO22` (`mt-eint 22`).
- **Stock `vendor_boot_a` + `dtbo_a` FDT boots:**
  - Stock `dtbo_a` defines `/soc/dsi@14017000/panel1@0` without a `phandle` property, and upstream `drivers/of/overlay.c` skips adding new `"phandle"` properties onto pre-existing live-tree nodes.
  - When `panel` is absent on `touch@0`, `chipone_icnl9922c` resolves the partner TDDI DSI panel node (`compatible = "hf,icnl9922c,dphy,vdo"`) via `of_drm_find_panel()` and attaches its `drm_panel_follower` via `devm_drm_panel_add_follower_by_panel()`, ensuring DPMS Off→On cycles suspend IRQs before `icnl9922c_unprepare()` and reload volatile SRAM firmware asynchronously after `icnl9922c_prepare()`.
