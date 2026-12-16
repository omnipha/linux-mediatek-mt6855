# kingkong-11 display bring-up (issue #6)

Target: Cubot KingKong 11 (`KINGKONG_11`, `mb017`), MediaTek MT6855 / Dimensity 7025.
Milestone: first visible mainline output = **4 solid color rectangles (Red, Green, Blue, White)** painted onto the panel for owner visual/photo verification, before fbcon/text bring-up.

> All register maps, panel timings, GPIOs, I2C bias writes, and DCS sequences below are **binary-verified off-device** from this unit's backed-up `lk_a.bin`, `vendor_boot_a` DTB, `dtbo_a`, and stock `panel-hl-icnl9922c-vdo-hf.ko`, plus SoC driver reference from `No-22-Github/beryl-mainline-linux` (`commit 57ec1af`, patches `0022`/`0023`; see `BERYL-TRACEABILITY.md`).
>
> ### Measured vs Untested (2026-12-13, Cubot KingKong 11 `KINGKONG_11`)
> - **Measured (confirmed on-device, issues `#6`, `#10`, and `#11` CLOSED):**
>   - Stage 1 RGBW photo (`#6` closed): commit `61ef633ea` (`7.3.8-g61ef633eada4`, photo `Documentation/kingkong-11/images/rgbw-color-blocks-2026-12-13.jpg`).
>   - Stage 1 persistent `TER16x32` `fbcon` terminal (`#11` closed): commit `436aadeb5` (`7.3.8-g436aadeb5af6`, confirmed by owner).
>   - **Currently flashed on `boot_a` (`7.3.8-g279f568273c6`, commits `1bb1fc799` + `279f56827`):** Stage 2 native DRM/KMS/DSI/DSC + PWM backlight + DPMS + `#60` probe-order race fix (`#10`, `#16`, `#60` CLOSED) + **`#68` front backlight DRM connector reparenting (`1bb1fc799`, CLOSED)**: verified cold-boot `card0-DSI-1 connected` (`1080×2400 @ 60 Hz`), `14002000.disp_ovl0` and `14017000.dsi` bound in `/sys/kernel/debug/device_component/mediatek-drm.4.auto`, 10-bit `disp_pwm0` backlight (`/sys/class/backlight/lcd-backlight`, `0..1023`, `25.39 kHz`, parented under `card0-DSI-1`, webcam proofs `panel-backlight-dim-64-2026-12-13.jpg` vs `panel-backlight-max-1023-2026-12-13.jpg`), on-screen `deck` brightness slider driving `lcd-backlight` (`805 -> 14 -> 126 -> 799`) with rear `tiny-lcd-backlight` held at `12/16`, and clean DPMS off/on resume (`PowerSaveMode 0 -> 3 -> 0`, `dpms On -> Off -> On`, `bl_power 0 -> 4 -> 0`, bit-identical `dcs_read` `id=99 22 0c` / `err05=00` / `pwr0a=9c` / `d2_dcs=01`, zero `flip_done` timeouts, proof `panel-dpms-resume-2026-12-13.jpg`). `simplefb`/`fbcon` remains active early in boot as automatic fallback if DRM fails to bind or `nomodeset` is passed.
> - **Untested / next milestones:**
>   - `i2c_lcd_bias@3e` runtime toggling on I2C6 (`11db1000.i2c`, currently unused as bias PMIC retains default rails across DPMS).

## 1. Hardware Inventory (Verified from Stock Binaries)

### 1.1 MT6855 Display Pipeline (`vendor_boot_a` DTB)

| Block | Base Address | Interrupt (GIC SPI) | Compatible / Role |
|---|---|---|---|
| `dispsys_config` | `0x14000000` | — | `mediatek,mt6855-mmsys` (clock/routing/LARB) |
| `disp_ovl0` | `0x14002000` | 304 | Overlay 0 (reads linear FB from DRAM) |
| `disp_rdma0` | `0x14006000` | — | Read DMA 0 |
| `disp_dsc_wrap0` | `0x14015000` | — | VESA DSC 1.1 hardware encoder |
| `dsi0` | `0x14017000` | 325 (`0x145`) | `mediatek,mt6855-dsi` (MIPI DSI host) |
| `disp_wdma0` | `0x14018000` | 326 (`0x146`) | Write DMA 0 |
| `mipi_tx_config0` | `0x11e50000` | — | `mediatek,mt6855-mipi-tx` (4-lane D-PHY, up to 2500 Mbps/lane) |
| `disp_pwm0` | `0x1100e000` | 471 (`0x1d7`) | `mediatek,mt6855-disp-pwm` (backlight PWM) |

### 1.2 Board Wiring (`dtbo_a` `fragment@5..9` & `vendor_boot_a` DTB)

- **Panel node (`dtbo_a` `fragment@9/__overlay__/panel1@0`):**
  - Compatible: `hf,icnl9922c,dphy,vdo` (Chipone `ICNL9922C`, 1080x2400 FHD+ LCD, 4-lane D-PHY VDO mode)
  - `lk_a.bin` panel driver: `icnl9922c_fhdplus2400_dsi_vdo_boe_hf` (sole panel driver compiled into `lk_a.bin`)
  - `reset-gpios`: `[0]` = `GPIO 95` (`0x5f`, active-high LCM reset), `[1]` = `GPIO 3` (`0x03`, secondary/touch reset)
  - `bias-gpios`: `[0]` = `GPIO 161` (`0xa1`, AVDD/ENP), `[1]` = `GPIO 36` (`0x24`, AVEE/ENN)
  - `power-gpios`: `[0]` = `GPIO 106` (`0x6a`, VIO/VDD enable), `[1]` = `GPIO 107` (`0x6b`)
  - `gate-ic = <0>` (panel driver toggles `bias-gpios` directly rather than delegating to an external gate-ic driver)
  - TE pin (`lcm_dsi_te`): `GPIO 94` (`0x5e`, func 1)
- **I2C LCD Bias PMIC (`vendor_boot_a` DTB):**
  - Controller: `i2c@11db1000` (I2C6, SPI 406 `0x196`, DMA `0x11300480`)
  - Device: `i2c_lcd_bias@3e` (`compatible = "mediatek,i2c_lcd_bias"`, 7-bit address `0x3e`, TPS65132/SM5109-compatible register map)
- **Backlight (`dtbo_a` `fragment@5`):**
  - `mediatek,pwm-leds` -> `disp_pwm0@1100e000`, period `0x99d9` (`39385 ns`, ~25.4 kHz), `max-hw-brightness = 1023`, `led-bits = 8`

### 1.3 Verified Panel Modes (`panel-hl-icnl9922c-vdo-hf.ko` `.rodata`)

DSI parameters (`lcm_probe`): `lanes = 4`, `format = MIPI_DSI_FMT_RGB888`, `mode_flags = 0x0a05` (`MIPI_DSI_MODE_VIDEO | MIPI_DSI_MODE_VIDEO_SYNC_PULSE | MIPI_DSI_MODE_NO_EOT_PACKET | MIPI_DSI_MODE_LPM`).

| Mode | Pixel Clock | Hactive / HFP / HSA / HBP (Htotal) | Vactive / VFP / VSA / VBP (Vtotal) |
|---|---|---|---|
| 60 Hz (`default_mode`, `.rodata+0x8e0`) | `336068 kHz` | `1080 / 28 / 4 / 20` (`1132`) | `2400 / 2512 / 4 / 32` (`4948`) |
| 90 Hz (`performance_mode`, `.rodata+0x958`) | `336000 kHz` | `1080 / 28 / 4 / 20` (`1132`) | `2400 / 862 / 4 / 32` (`3298`) |
| 120 Hz (`performance_mode1`, `.rodata+0x9d0`) | `336068 kHz` | `1080 / 28 / 4 / 20` (`1132`) | `2400 / 38 / 4 / 32` (`2474`) |

### 1.4 VESA DSC 1.1 Configuration (`ext_params` `.data+0x1d8` & `lk_a.bin` `0xa783d`)

Both `lk_a.bin` and stock `panel-hl-icnl9922c-vdo-hf.ko` configure the panel in **3:1 VESA DSC 1.1 mode** (`pll_clk = 425 MHz` -> `850 Mbps/lane` on 4 lanes):

- `dsc_enable = 1`, `ver = 0x11` (DSC 1.1), `slice_mode = 1` (2 slices/line), `dsc_cfg = 34` (`0x22`), `rct_on = 1`
- `bpc = 8`, `line_buf_depth = 9`, `bp_enable = 1`, `bpp = 8.0` (`0x80` in 4.4 fixed point)
- `pic_width = 1080`, `pic_height = 2400`, `slice_width = 540`, `slice_height = 12`, `chunk_size = 540`
- `xmit_delay = 512`, `dec_delay = 526`, `scale_value = 32`, `increment_interval = 287`, `decrement_interval = 7`
- `line_bpg_offset = 12`, `nfl_bpg_offset = 2235` (`0x8bb`), `slice_bpg_offset = 2170` (`0x87a`)
- `initial_offset = 6144` (`0x1800`), `final_offset = 4336` (`0x10f0`), `rc_model_size = 8192` (`0x2000`)

## 2. Power, Bias, Reset, and DCS Init Sequence (`lcm_prepare`)

Decoded directly from `lcm_prepare` (`panel-hl-icnl9922c-vdo-hf.ko` `.text+0xaf4..0x101c`):

1. Set `reset-gpios[0]` (`GPIO 95`) = `0`.
2. Set `power-gpios[0]` (`GPIO 106`) = `1`; `msleep(5)`.
3. Because `gate-ic == 0`:
   - Set `bias-gpios[0]` (`GPIO 161`, ENP) = `1`; `udelay(2000)`.
   - Set `bias-gpios[1]` (`GPIO 36`, ENN) = `1`.
4. I2C writes to `i2c_lcd_bias@3e` (I2C6 `0x11db1000`):
   - `[0x00, 0x12]` -> AVDD = `+5.8 V`
   - `[0x01, 0x12]` -> AVEE = `-5.8 V`
5. Toggle `reset-gpios[1]` (`GPIO 3`): `1` -> `msleep(5)` -> `0` -> `msleep(5)` -> `1` -> `msleep(10)`.
6. Toggle `reset-gpios[0]` (`GPIO 95`): `1` -> `msleep(5)` -> `0` -> `msleep(5)` -> `1` -> `msleep(20)`.
7. Transmit the 55-entry `init_setting` table (`.rodata+0xa54`, identical to `lk_a.bin` @ `0xa61e8`):
   - Dispatch rule (`lcm_prepare+0xfd0`): `cmd == 0xfffc` -> `msleep(count)`; `cmd <= 0xaf` -> `mipi_dsi_dcs_write_buffer(dsi, [cmd, para...], count + 1)`; `cmd > 0xaf` -> `mipi_dsi_generic_write(dsi, [cmd, para...], count + 1)`.

```text
[00] 0xf0 ( 3): 99 22 0c                                                  # ICNL9922C cmd2 unlock
[01] 0xb2 (32): 02 01 05 04 00 22 05 04 11 04 c8 00 00 00 00 00 00 00 00 00 00 00 00 00 00 55 55 05 10 20 11 00
[02] 0xb4 (32): 31 01 01 01 81 00 00 00 00 00 00 00 00 00 ea af c0 c0 00 00 ea af c0 00 00 00 ea a0 3f 00 03 ff
[03] 0xb6 (32): c1 82 82 82 82 82 e4 e3 e2 1e 1d 1c 00 0c 10 0f 0e 0d 28 00 00 00 00 00 fc 70 1f 00 00 00 3c 00
[04] 0xb7 (32): c1 82 82 82 82 82 e4 e3 e2 1e 1d 1c 00 0c 10 0f 0e 0d 28 00 00 00 00 00 fc 70 1f 00 00 00 00 00
[05] 0xb8 (32): 02 01 01 81 00 00 00 00 00 00 1f 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 ea a0 3f 00 03 ff
[06] 0xb9 (32): 12 33 21 12 33 21 12 33 21 12 33 21 12 33 21 12 33 21 12 33 21 12 33 21 ea a0 3f 00 03 ff 00 02
[07] 0xba (32): 00 ea a0 3f 00 00 00 ea a0 3f 00 00 00 ea a0 3f 00 00 00 ea a0 3f 00 00 00 00 00 00 00 00 00 00
[08] 0xbb (14): 01 02 03 0a 04 13 14 52 16 5c 00 15 16 00
[09] 0xbc (14): 00 00 00 00 04 00 ff f8 0b 11 50 5c 55 99
[10] 0xbd (12): a1 a2 52 2e 00 8f 0d 09 c1 04 01 ae
[11] 0xbe (14): 24 14 0b aa 43 35 33 2e 14 00 00 3a 00 00
[12] 0xc4 (18): 0c 93 a8 28 00 3c 02 00 00 0a 26 48 91 b3 75 00 f0 00
[13] 0xc0 (22): 40 93 ff ff ff 3f ff 00 ff 00 cc 14 12 35 67 89 a0 ff ff f0 0b 74
[14] 0xc7 (27): 77 77 77 77 77 76 54 32 10 77 77 77 77 77 76 54 32 10 33 00 01 ff ff 00 dc dc 00
[15] 0x80 (32): ff f9 ee e5 dd d7 d1 cc c7 b8 ac a3 9b 93 8d 82 78 70 68 67 60 5a 53 4c 48 44 3f 39 31 27 24 22
[16] 0x81 (32): ff f9 ee e5 dd d7 d1 cc c7 b8 ac a3 9b 93 8d 82 78 70 68 67 60 5a 53 4c 48 44 3f 39 31 27 24 22
[17] 0x82 (32): ff f9 ee e5 dd d7 d1 cc c7 b8 ac a3 9b 93 8d 82 78 70 68 67 60 5a 53 4c 48 44 3f 39 31 27 24 22
[18] 0x83 (32): 09 1e 1a 15 0f 05 00 1e 1a 15 0f 05 00 1e 1a 15 0f 05 00 09 07 05 03 01 00 09 07 05 03 01 00 09
[19] 0x84 (32): 07 05 03 01 00 c0 99 fd 35 d7 d9 80 6d a8 0c 09 9f d3 5d 7d 98 06 da 80 c0 99 fd 35 d7 d9 80 6d
[20] 0x85 (30): a8 0c 00 00 00 00 00 00 00 00 00 c0 00 00 00 00 00 00 00 00 0c 00 00 00 00 00 00 00 00 00
[21] 0x80 (32): ff f7 ea e0 d8 d1 ca c5 c0 b0 a4 9a 91 8a 84 79 6f 66 5f 5f 58 51 4a 42 3d 38 33 2c 24 1b 18 15
[22] 0x81 (32): ff f7 ea e0 d8 d1 ca c5 c0 b0 a4 9a 91 8a 84 79 6f 66 5f 5f 58 51 4a 42 3d 38 33 2c 24 1b 18 15
[23] 0x82 (32): ff f7 ea e0 d8 d1 ca c5 c0 b0 a4 9a 91 8a 84 79 6f 66 5f 5f 58 51 4a 42 3d 38 33 2c 24 1b 18 15
[24] 0x83 (32): 09 12 0e 0a 05 00 00 12 0e 0a 05 00 00 12 0e 0a 05 00 00 09 07 05 03 01 00 09 07 05 03 01 00 09
[25] 0x84 (32): 07 05 03 01 00 e9 0d 91 e0 74 66 f2 5a 1c 8e 90 d9 1e 07 46 6f 25 a1 c8 e9 0d 91 e0 74 66 f2 5a
[26] 0x85 (30): 1c 8c 00 00 00 00 00 00 00 00 00 c0 00 00 00 00 00 00 00 00 0c 00 00 00 00 00 00 00 00 00
[27] 0x80 (32): ff f8 ec e2 db d4 ce c9 c4 b4 a8 9f 96 8f 89 7e 74 6c 64 63 5d 56 50 48 44 3f 3a 33 2c 22 20 1c
[28] 0x81 (32): ff f8 ec e2 db d4 ce c9 c4 b4 a8 9f 96 8f 89 7e 74 6c 64 63 5d 56 50 48 44 3f 3a 33 2c 22 20 1c
[29] 0x82 (32): ff f8 ec e2 db d4 ce c9 c4 b4 a8 9f 96 8f 89 7e 74 6c 64 63 5d 56 50 48 44 3f 3a 33 2c 22 20 1c
[30] 0x83 (32): 09 19 15 10 0b 03 00 19 15 10 0b 03 00 19 15 10 0b 03 00 09 07 05 03 01 00 09 07 05 03 01 00 09
[31] 0x84 (32): 07 05 03 01 00 d7 29 bd e5 d7 32 63 73 58 8d 72 9b de 5d 73 26 37 35 88 d7 29 bd e5 d7 32 63 73
[32] 0x85 (30): 58 8c 00 00 00 00 00 00 00 00 00 c0 00 00 00 00 00 00 00 00 0c 00 00 00 00 00 00 00 00 00
[33] 0xc1 (21): 00 00 20 26 26 04 14 1c 04 60 19 22 50 05 15 07 01 84 a0 00 93
[34] 0xb3 (32): 40 02 01 03 81 04 00 00 5e 00 00 00 00 00 ea af c0 c0 00 00 ea af c0 00 00 00 ea a0 3f 00 03 ff
[35] 0xc3 (32): 00 00 00 00 00 00 1e 22 23 14 14 14 00 ff 40 50 2a 2a 2a 2a 2a 2a 2a 2a 00 18 00 00 00 00 00 00
[36] 0x9d (21): 00 00 00 16 24 3a 48 5e 50 60 68 78 80 90 00 00 00 00 00 00 00
[37] 0xc5 (26): 02 3c e8 a0 58 04 02 02 02 04 10 4f 05 08 00 20 0d 0a 06 12 80 ff 01 14 38 00
[38] 0xc6 (13): 68 08 26 46 46 20 3f 02 0d 0d 06 00 1c
[39] 0x99 (10): 91 b9 00 3f 00 7a 00 30 22 01
[40] 0x9a (11): 11 7c 00 00 ff 00 0a 00 17 00 22
[41] 0x70 (15): 41 12 00 05 00 5a 00 6f 00 77 00 31 02 00 20
[42] 0x71 (32): 11 00 00 89 30 80 09 60 04 38 00 0c 02 1c 02 1c 02 00 02 0e 00 20 01 1f 00 07 00 0c 08 bb 08 7a # DSC PPS[0..31]
[43] 0x72 (32): 18 00 10 f0 03 0c 20 00 06 0b 0b 33 0e 1c 2a 38 46 54 62 69 70 77 79 7b 7d 7e 01 02 01 00 09 40 # DSC PPS[32..63]
[44] 0x73 (24): 09 be 19 fc 19 fa 19 f8 1a 38 1a 78 1a b6 2a f6 2b 34 2b 74 3b 74 6b f4                         # DSC PPS[64..87]
[45] 0xd2 ( 1): 01                                                       # DSC enable
[46] 0x91 ( 2): f2 00
[47] 0xc2 ( 1): 00
[48] 0xf0 ( 3): 00 00 00                                                 # cmd2 lock
[49] 0x35 ( 2): 00 00                                                    # TE on
[50] 0x11 ( 2): 00 00                                                    # Sleep Out
[51] delay 120 ms
[52] 0x29 ( 2): 00 00                                                    # Display On
[53] delay 35 ms
[54] 0xac ( 2): 05 00
```

## 3. Two-Stage Bring-Up Plan for the 4 RGBW Color Blocks

### Stage 1: Immediate 4-Block RGBW Scanout via LK Runtime `atag,videolfb`

Disassembly of `lk_a.bin` (`0x3e754`–`0x3e864`, `mt_disp_config_frame_buffer`) proves that although the static `vendor_boot_a` DTB contains no `simple-framebuffer` node, **LK dynamically injects big-endian `u32` properties into `/chosen` at runtime**:

- `/chosen/atag,videolfb-fb_base_h` (`0x00000000`)
- `/chosen/atag,videolfb-fb_base_l` (32-bit physical FB base)
- `/chosen/atag,videolfb-vramSize` (VRAM reservation size in bytes)
- `/chosen/atag,videolfb` (legacy struct/string record)

Because LK leaves `OVL0 -> RDMA0 -> DSC_WRAP0 -> DSI0` running continuously from that linear DRAM framebuffer (`OVL0` reads uncompressed 32-bpp pixels from DRAM and `DSC_WRAP0` compresses to VESA DSC 1.1 on the fly), our existing `drivers/soc/mediatek/mtk-videolfb.c` (`CONFIG_MTK_VIDEOLFB_SIMPLEFB=y`) + `arch/arm64/mm/init.c` memblock reservation already matches `lk_a.bin` byte-for-byte.

Once the kernel survives past init (diagnosed by the armed `d13b368d8` `ramoops@48090000` build):

1. Confirm `mtk-videolfb: registering simple-framebuffer at 0x...` in `pstore`/`dmesg` and verify exact LK stride (`vramSize` vs `1080*4` / `1088*4` and `OVL0` pitch).
2. Paint 4 solid quadrants directly to `/dev/fb0` from `/init.omnipha` (top-left Red `#ff0000`, top-right Green `#00ff00`, bottom-left Blue `#0000ff`, bottom-right White `#ffffff`; 2x2 grid of `540x1200` blocks) so the owner can photograph all 4 colors and immediately confirm pixel format, stride, and active scanout.

### Stage 2: Native Mainline MT6855 DRM/DSI/DSC Pipeline (Independent of LK)

Live and visually verified on Cubot KingKong 11 as of commit `f7a03601f` (`7.3.8-gf7a03601f820`, 2026-12-13, issue `#10` closed), booting `boot_a` directly against the untouched stock `vendor_boot_a` + `dtbo_a` DTB.

#### Implemented & silicon-verified components (`omnipha_mt6855_defconfig`, all built-in)

1. **MIPI D-PHY (`drivers/phy/mediatek/phy-mtk-mipi-dsi-mt6855.c`):** `mediatek,mt6855-mipi-tx` (`0x11e50000`, `MIPITX_PLL_CON4 = 0x00ff12e0`, `MIPITX_LANE_CON = 0x3fff0180 -> 0x3fff0080`, `RG_DSI_PLL_EN = BIT(4)`, `MIPITX_SW_CTRL_CON4`, up to `2500 Mbps/lane`).
2. **Pinctrl + Dispsys/SCPSYS bridges (`pinctrl-mt6855.c`, `clk-mt6855-peri.c`, `mt6855-scpsys-ufs.c`):**
   - `pinctrl-mt6855` (ported from beryl patch `0003`, `CONFIG_PINCTRL_MT6855=y`) binds `10005000.pinctrl` and supplies panel reset/bias/power GPIOs (`95/3/161/36/106/107`).
   - `clk-mt6855-dispsys` registers 64 nominal 435 MHz fixed clocks on `/syscon@14000000` (`mediatek,mt6855-dispsys`) without claiming MMIO or touching LK's live CG gates.
   - `mt6855-scpsys-ufs` exposes always-on `MT6855_POWER_DOMAIN_DISP` (`id=12`) alongside `UFS0` (`id=2`) and marks unbound vendor `dvfsrc`/`iommu`/`gce`/`interconnect` `fw_devlink` edges initialized on stock `vendor_boot_a`.
3. **MMSYS + Mutex (`drivers/soc/mediatek/mt6855-mmsys.h`, `mtk-mmsys.c`, `mtk-mutex.c`):**
   - Routes `OVL0 -> MAIN_OVL_DISP_PQ0_SEL -> PQ0_SEL -> (LK pass-through RDMA0/PQ0 chain) -> PQ0_SOUT_SEL -> DSC_WRAP0_L_SEL -> DSC0 -> DSC_WRAP0_MOUT_EN -> MAIN0_SEL -> MAIN0_SOUT_SEL -> DSI0_SEL -> DSI0`, bypasses mux shadow (`0xf00 = 1`), and clears LK's `OVL1_2L_GO_BLEND` (`BIT(5)` on `0xf08`) + `MUTEX0_MOD0` `OVL1_2L` (`BIT(2)`).
   - `mt6855_mutex_driver_data` (`no_clk = true`, `MUTEX_SOF_DSI0 = 1 | (1 << 6)`, `DDP_COMPONENT_OVL0 = 0`, `DDP_COMPONENT_DSC0 = 19`, `DDP_COMPONENT_DSI0 = 22`).
4. **DRM / DDP / OVL0 / RDMA0 / DSC0 (`drivers/gpu/drm/mediatek/`):**
   - `mtk_drm_drv.c`: supports both OF-graph DDP discovery (`mt6855-cubot-kingkong-11.dtb`) and `mt6855_mtk_ddp_main = { OVL0, DSC0, DSI0 }` fallback (stock `vendor_boot_a`), maps `mediatek,disp_ovl1_2l` to `MTK_DISP_OVL_2L` so it never collides with `DDP_COMPONENT_OVL0`, and short-circuits self-lookup (`node == phandle`) in `mtk_drm_get_all_drm_priv()` (`354ae089e`, `#60`) so synchronous `mtk_drm_bind()` inside `device_add()` never fails `device_find_child()` when `disp_ovl0` and `dsi` probe before `dispsys_config`.
   - `mtk_disp_ovl.c` + `mtk_crtc.c`: masks bootloader-armed `OVL_INTEN` before `devm_request_irq()` and clears `OVL_BGCLR_SEL_IN` (`bgclr_in_off`) on `i == 0` so `OVL0` does not stall waiting on LK's cascaded `OVL1_2L`.
   - `mtk_disp_dsc_mt6855.c`: queries `mtk_dsi_get_dsc()` at CRTC HW init and programs `DISP_DSC0` (`0x14015000`, `DSC_CON=0x00014001`, `DSC_CFG_VALUE=34`, `PPS0..PPS19`), clearing `DSC_CON_EN` + shadow force-commit during config and enabling `DSC_CON_EN` before shadow force-commit on start.
5. **DSI host + `ICNL9922C` panel (`mtk_dsi.c`, `mtk_crtc.c`, `panel-chipone-icnl9922c.c`):**
   - `mtk_dsi.c` + `mtk_crtc.c`: honors `device->hs_rate` (`850000000` Hz -> `850 Mbps/lane`, `pll_clk = 425 MHz`) in `mtk_dsi_poweron()` and `mode_valid()`; starts/quiesces DSI outputs before configuring upstream OVL0/DSC0; stops video (`DSI_START=0`), switches to CMD mode (`DSI_MODE_CTRL=0`), and waits for `VM_DONE_INT_FLAG` / `!DSI_BUSY` (pulsing `DSI_RACK` when `DSI_INTEN==0`) before `mtk_dsi_reset_engine()` so LK's active 120 Hz video frame reaches EOF cleanly without wedging `DISP_DSC0`'s output FIFO; moves `mtk_dsi_clk_hs_mode(dsi, 1)` into `mtk_output_dsi_enable()`; masks `DATA_1` for 1-byte short CMDQ packets; programs `PS_WC=1080`, `PS_SEL=5`, `SIZE_CON=2400x360`, `HSA/HBP/HFP=0x04/0x34/0x48`, `HSTX_CKL_WC_AUTO`, and LK D-PHY `TIMECON0..3`.
   - `panel-chipone-icnl9922c.c`: sets `prepare_prev_first = true`, `dsi->hs_rate = 850000000`, publishes binary-verified VESA DSC 1.1 `drm_dsc_config` (**2 slices/line `540x12`**, `scale_increment_interval=287`, `nfl_bpg_offset=2235`, `slice_bpg_offset=2170`), uses the stock 60 Hz mode (`336068 kHz`, `VFP=2512`, `vtotal=4948`), and exposes `/sys/kernel/debug/icnl9922c/dcs_read` for on-demand panel readback (`err05=00`, `pwr0a=9c`, `d2=01`, exact PPS).
6. **Memory & fallback (`omnipha_mt6855_defconfig`):**
   - `CONFIG_CMA=y`, `CONFIG_DMA_CMA=y`, `CONFIG_CMA_SIZE_MBYTES=64` (contiguous `< 4 GiB` scanout buffer at `0xF9500000`), `CONFIG_MTK_MMSYS=y`, `CONFIG_DRM_MEDIATEK=y`, `CONFIG_DRM_FBDEV_EMULATION=y`, `CONFIG_DRM_PANEL_CHIPONE_ICNL9922C=y`, `CONFIG_PINCTRL_MT6855=y`.
   - `simplefb`/`fbcon` initializes at `0.088 s` and stays active as fallback if DRM fails to bind or `nomodeset` is passed.

#### Front Brightness Slider Fix (`#68`, Verified Live on `7.3.8-g279f568273c6`, `2026-12-15`, Commit `1bb1fc799`)

- **Root cause:** Both backlights (`lcd-backlight` on `soc:mtk_leds`, `0..1023`, and rear `tiny-lcd-backlight` on `spi0.0`, `0..16`, default `12`) registered as `type=raw` without a DRM connector parent. `deck`'s `phosh_udev_manager_find_backlight()` searches `firmware` → `platform` → `raw` whose immediate udev parent is a `drm` connector matching the built-in output name (`card0-DSI-1`, `enabled == "enabled"`) → fallback first `raw` device in udev enumeration order. Because `11010000.spi0` sorted ahead of `soc:mtk_leds`, `deck` bound `tiny-lcd-backlight` instead of `lcd-backlight`, so the front brightness slider and idle dimming drove the rear tiny LCD instead of the front panel.
- **Kernel-only fix (`drivers/gpu/drm/panel/panel-chipone-icnl9922c.c`, `1bb1fc799`, 0 `W=1` warnings):** Inside `icnl9922c_get_modes()`, once `connector->kdev` (`card0-DSI-1`) is created, reparent `ctx->panel.backlight->dev` directly onto `connector->kdev` via `device_move(..., DPM_ORDER_DEV_AFTER_PARENT)` (saving `bl_orig_parent` and restoring it in `icnl9922c_remove()`). No udev rules were needed; `mtk-pwm-leds-bl` PWM range (`0..1023`) and rear `tiny-lcd-backlight` (`12/16`) default were left untouched.
- **Live verification (`7.3.8-g279f568273c6`):**
  - Sysfs topology: `/sys/class/backlight/lcd-backlight` → `../../devices/platform/soc/14000000.dispsys_config/mediatek-drm.4.auto/drm/card0/card0-DSI-1/lcd-backlight` (`dmesg`: `attached backlight lcd-backlight to DRM connector card0-DSI-1`); `/sys/class/backlight/tiny-lcd-backlight` remains under `spi0.0` (`12/16`).
  - `deck` D-Bus `org.gnome.Shell.Brightness`: `HasBrightnessControl=true`; `SetDimming(true)` drove `front=40, rear=12` (previously `front=805, rear=0`); `SetDimming(false)` restored `front=805, rear=12`.
  - Live on-screen slider drag (`65` sysfs samples at `50 ms` across 3 touch-drag strokes on `/dev/input/event6` along the open `deck` quick-settings slider at `y=190`, `x=855→300→600→855`): `lcd-backlight/brightness` stepped smoothly across `27` distinct values (`805 → 580 → 415 → 297 → 212 → 109 → 77 → 55 → 39 → 20 → 14 → 22 → … → 126 → … → 799`), while `tiny-lcd-backlight/brightness` held strictly `12` (`min=12, max=12, distinct=1`).
  - Independent rear path check: writing `6` → `12` to `/sys/class/backlight/tiny-lcd-backlight/brightness` changed `rear` (`12 → 6 → 12`) while leaving `lcd-backlight/brightness` untouched at `799`.
  - *(Note: direct physical brightness response of `lcd-backlight` PWM was previously webcam-verified in `#16`; a live slider visual spot-check on the physical screen remains optional for the owner.)*

#### Screen Idle Blank Service Fix (`#78`, Verified Live on `7.3.8-g15cebd2feb12`, `2026-12-16`)

- **Root cause:** The previous inline `kingkong11-screen-idle` script used `select.select()` on `/dev/input/event*` descriptors, set `last = time.monotonic()` before reading, swallowed `OSError` (`ENODEV`) without closing disconnected FDs, and skipped reopening any path still present in `fds`. After touchscreen (`spi3.0`, `/dev/input/event3`) rebinds, the deleted `evdev` FD returned readable immediately on every loop iteration, spinning at `99.99%` CPU (`8h 21m 57s` CPU over `8h 30m 37s` wall time) and preventing the `300 s` idle blank from ever triggering.
- **Fix ([`Documentation/kingkong-11/kingkong11-screen-idle`](kingkong11-screen-idle), installed by [`kingkong-11-rootfs-sync`](kingkong-11-rootfs-sync)):** Moved the script into a standalone versioned file keeping `/sys/class/backlight/lcd-backlight`, `KINGKONG11_SCREEN_IDLE_S=300`, `SIGUSR1` unblank, and `SIGTERM`/`SIGINT` brightness restoration unchanged. Switched to `select.poll()`, track `(st_dev, st_ino, st_rdev)` per `/dev/input/event*` node, immediately close and drop FDs on `POLLHUP | POLLERR | POLLNVAL`, EOF, `ENODEV`, node removal, or inode change (preventing reopening a still-unlinking dead inode), open recreated nodes within one `1.0 s` poll cycle, and parse `struct input_event` so only non-`EV_SYN` events count as activity.
- **Live verification (`7.3.8-g15cebd2feb12`, `2026-12-16`):**
  - **Before (PID `1224`):** `98.3%` avg / `99.99%` instantaneous CPU (`200/200` ticks over `2.0 s`), `fd=6 -> /dev/input/event3 (deleted)` while `/dev/input/event3` was inode `2221`, backlight stuck at `195`.
  - **`SIGTERM` restore (`KINGKONG11_SCREEN_IDLE_S=2`):** blanked `195 → 0`, `SIGTERM` exited `rc=0` and restored `0 → 195`.
  - **Live `spi3.0` (`chipone-icnl9922c`) unbind/rebind (PID `23692`, default `300 s`):** unbind closed stale `fd=6` (`ino=2221`) in `26.3 ms` (`0` deleted FDs); rebind created `ino=2226` and the service opened `fd=6 -> ino=2226` in `0.994 s` (`1.008 s` from bind, within one `1.0 s` poll cycle); post-rebind `5 s` CPU `0.20%` (`1` tick).
  - **Default `300 s` idle blank & real-input wake:** blanked at `300.007 s` (`09:05:12.704 → 09:10:12.711`, unaffected by the `09:05:34` rebind, `brightness=0`, `362 ms` total CPU over `340 s` = `0.1%`); `EV_SYN`-only write on `/dev/uinput` did not wake (`bl=0`); real `EV_KEY` `KEY_F24` event woke in `5.9 ms` (`brightness=195`); destroying the virtual device closed `fd=10` in `28.5 ms`; post-test `5 s` CPU `0.20%` (`0.1%` overall, `STAT=Ss`, `0` deleted FDs).

#### Remaining items after clean native DRM/DSI/DSC bring-up

- **Backlight & DPMS follow-ups:** `disp_pwm0` (`CONFIG_PWM_MTK_DISP` + clock wiring), I2C6 `i2c_lcd_bias@3e` (`i2c-mt65xx` MT6855 support), and runtime display-off/re-init (DPMS) testing.
- **Mainline DTB migration:** When `vendor_boot_a` is eventually replaced with our standalone `mt6855-cubot-kingkong-11.dtb`, the OF-graph DDP path (`dispsys_config -> disp_ovl0 -> disp_dsc_wrap0 -> dsi0`) is already wired and compiles with zero `dtc` warnings.

## Rear Tiny LCD (`spi0`) & IR Blaster (`irtx_pwm`)

### Presence Verdict (Silicon-Verified `2026-12-14`, Cubot KingKong 11 `KINGKONG_11`)

- **Rear 360×360 tiny LCD module: PHYSICALLY FITTED (confirmed on silicon).**
  - `GPIO102` (`tiny_lcd,lcd_id-gpio`) reads **`1` (HIGH)** across no-bias, pull-down, and pull-up inputs (`pinctrl_paris`: `102: 0001001100`).
  - Releasing rear touch reset `GPIO134` (`0x86`, `cst8xx@15`) HIGH brings **`0x15`** online on `i2c-6` (`11db1000.i2c`), reading Hynitron CST8xx Chip ID **`0xB7`** (`0xA7..0xAA = b7 22 02 ff`, `ProjID=0x22`, `FwVer=0x02`); `0x15` disappears again when `GPIO134` is returned LOW.
  - Stock `vendor_boot_a` ramdisk contains `spi_tiny_lcd_gc9c01.ko` (SHA-256 `796fdfc975eaff87f43dfdb53c3d983fdba863dba62f6a898e0aa9756b3bb164`) and stock ROM properties confirm `ro.hxy_miniscreen_size_w/h = 360`, `ro.hxy_support_tinylcd = tlsc6x_touch,hyn_ts`, `com.hxy.miniscreen`.
- **Two panel variants decoded from stock `spi_tiny_lcd_gc9c01.ko` (`initial_gc9c01`):**
  - `lcd_id == 0`: **GalaxyCore GC9C01** (360×360, RGB565 big-endian, 47 commands / 146 data bytes).
  - `lcd_id == 1` *(fitted on this unit)*: **Sitronix ST77916** (360×360, RGB565 big-endian, 191 commands / 223 data bytes, `0x3a 0x05`, `0x36 0xc0`, `0x21` INVON).

### Mainline Driver & Wiring (`hxytech-spi-lcd`, `CONFIG_TINYDRM_HXYTECH_SPI_LCD=m`)

- **Driver:** [`drivers/gpu/drm/tiny/hxytech-spi-lcd.c`](../../drivers/gpu/drm/tiny/hxytech-spi-lcd.c) (reuses upstream `drm_mipi_dbi` Type C Option 3 infrastructure, write-only 8-bit byte-swapped RGB565 + XRGB8888, 0 warnings under `W=1`).
- **DT binding:** [`Documentation/devicetree/bindings/display/panel/hxytech,spi-tiny-lcd.yaml`](../../Documentation/devicetree/bindings/display/panel/hxytech,spi-tiny-lcd.yaml).
- **DTS wiring:** `spi0@11010000` (GIC SPI `459`, `CLK_PERAO_SPI0_BCLK`) added to `mt6855.dtsi`; `spi0_pins` (GPIO61..63 func 1 `SPI0_CLK/CSB/MO` **only** — GPIO64 excluded from SPI0 pinmux because it is the panel D/C GPIO), `tiny_lcd_pins`, and `tiny_lcd@0` wired in `mt6855-cubot-kingkong-11.dts`.
- **Stock-FDT compatibility:** binds directly against the untouched stock `dtbo_a` node `/soc/spi0@11010000/tiny_lcd@0` (`compatible = "hxytech, spi_tiny_lcd"` with space, plus clean `"hxytech,spi_tiny_lcd"`, and legacy `tiny_lcd,*-gpio` property names):
  - `GPIO109` (`tiny_lcd,reset-gpio`, `GPIO_ACTIVE_HIGH` in DT: `0` = reset asserted LOW, `1` = normal operation HIGH; reset pulse `1 -> 50 ms -> 0 -> 50 ms -> 1 -> 120 ms`).
  - `GPIO64` (`tiny_lcd,dc_ctrl-gpio`, func 0 GPIO output: `0` = command, `1` = data; no SPI0 MISO line).
  - `GPIO37` (`tiny_lcd,en_12v-gpio`): 1-wire 16-step LED boost backlight dimmer registered as `/sys/class/backlight/tiny-lcd-backlight` (`0` = OFF, `1..16` = 15..0 × 5 µs pulses after 2 ms reset / 35 µs init HIGH; `16` = max).
  - `GPIO102` (`tiny_lcd,lcd_id-gpio`, input): selects GC9C01 (`0`) vs ST77916 (`1`).

### Live Verification (`2026-12-14`, `7.3.8-g016264d726b3`, `boot.img` SHA-256 `a2117e276dcb...`)

- **Auto-bind at boot (`16.3 s`):** `hxytech-spi-lcd` bound `/sys/bus/spi/drivers/hxytech-spi-lcd/spi0.0` (`rc=0`, `61,814 µs`); sysfs `panel_id = 1`, `panel_name = st77916` (`24 MHz`).
- **DRM & fbdev (front `card0`/`fb0` untouched):**
  - `card0-DSI-1`: `connected/enabled` `1080x2400` (`/dev/fb0`, `mediatek-drm`, `lcd-backlight` `805/1023`).
  - **`card1-SPI-1`**: `connected/enabled` `360x360` (`/dev/fb1` `hxytech-spi-lcd` `360,360` 16 bpp stride `720`, `tiny-lcd-backlight` `12/16`, verified `12 -> 16 -> 12`).
  - `card2` / `renderD128`: `pvrsrvkm` (`OK`, `HWR=0`).
- **SPI0 & GPIO live state:** `GPIO61..63` func 1 (`SPI0_CLK/CSB/MO`), `GPIO64` remuxed to func 0 output (`tiny_lcd,dc_ctrl`), `GPIO37` out hi (`tiny_lcd,en_12v`), `GPIO109` out hi (`tiny_lcd,reset`), `GPIO102` in hi (`tiny_lcd,lcd_id`); **`7,784` SPI0 IRQs** (`11010000.spi0`, `0` errors).
- **Compositor scanout:** `keel` (`deck.service` `NRestarts=0`) automatically scanned out a `360x360` `XR24` framebuffer (`fb=43`) onto `SPI-1`; screenshot captured via `grim -o SPI-1`: [`images/rear-tiny-lcd-spi1-compositor-2026-12-14.png`](images/rear-tiny-lcd-spi1-compositor-2026-12-14.png).
- **Remaining:** physical visual check of the rear glass by owner (brightness/colors/orientation) and rear touchscreen (`cst8xx@15` on `i2c-6`) driver wiring.

### IR Blaster (`irtx_pwm`, `#41` Repo-Side Audit)

- `irtx_pwm` (`compatible = "mediatek,irtx-pwm"`, `pwm_ch = <0>`, `pwm-supply = "mt6369_vio28"`) exists only in base `vendor_boot_a`; **no DTBO fragment** consumes or configures pins for it (`irtx_pwm` unused in `dtbo_a`), no IR-blaster app is present in the stock vendor manifest, and upstream `v7.3.8` has no `mediatek,irtx-pwm` driver. Remaining: owner physical presence check for IR emitter.
