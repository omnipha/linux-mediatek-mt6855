# kingkong-11 display bring-up (issue #6)

Target: Cubot KingKong 11 (`KINGKONG_11`, `mb017`), MediaTek MT6855 / Dimensity 7025.
Milestone: first visible mainline output = **4 solid color rectangles (Red, Green, Blue, White)** painted onto the panel for owner visual/photo verification, before fbcon/text bring-up.

> All register maps, panel timings, GPIOs, I2C bias writes, and DCS sequences below are **binary-verified off-device** from this unit's backed-up `lk_a.bin`, `vendor_boot_a` DTB, `dtbo_a`, and stock `panel-hl-icnl9922c-vdo-hf.ko`, plus SoC driver reference from `No-22-Github/beryl-mainline-linux` (`commit 57ec1af`, patches `0022`/`0023`; see `BERYL-TRACEABILITY.md`).
>
> ### Measured vs Untested (2026-12-13, Cubot KingKong 11 `KINGKONG_11`)
> - **Measured (confirmed on-device & by owner photo `335fe4326`, issue `#6` closed):**
>   - Boot image that produced the photographed RGBW output: commit `61ef633ea` (`7.3.8-g61ef633eada4`).
>   - Currently flashed on `boot_a`: commit `436aadeb5` (`7.3.8-g436aadeb5af6`, `boot.img` SHA-256 `fbc0be1b5fdcba664b035bbce61711064e1593f9f453b65ae63bd2694cdda3b4`) — keeps `vtcon1` (`fbcon=font:TER16x32`, `67x75`, blanking disabled) persistently bound on `/dev/fb0` with `paint_rgbw_fb0()` gated behind `omnipha_rgbw_test=1` (issue `#11` awaiting owner photo).
>   - Panel `ICNL9922C` (`1080x2400`, LK-handover 4-lane DSI VDO/DSC stream kept alive across mainline boot) + `simple-framebuffer.0` (`/dev/fb0` at `0xfe0d0000`, `stride=4352`, `a8r8g8b8`) + `11e50000.mipi_tx_config` (`phy-mtk-mipi-dsi-mt6855.c`, probed OK in `93 usecs`).
>   - Owner observed a full readable `fbcon` terminal screen during early boot followed by four crisp solid quadrants (Red, Green, Blue, White) painted by `/init.omnipha` (`paint_rgbw_fb0()` at `0.894 s`, verified by pixel readback `TL_RED=00 00 ff ff`, `TR_GRN=00 ff 00 ff`, `BL_BLU=ff 00 00 ff`, `BR_WHT=ff ff ff ff`). Photo: `Documentation/kingkong-11/images/rgbw-color-blocks-2026-12-13.jpg`.
> - **Untested / next milestones:**
>   - Owner photo confirmation of the persistent `TER16x32` `fbcon` text console now running live on `436aadeb5` (issue `#11`).
>   - Stage 2 native kernel-owned DRM/KMS/MMSYS/OVL0/DSC0/DSI0 modeset without LK handover (`14017000.dsi` currently defers `-517` awaiting `dispsys` clocks/MMSYS/Mutex/OVL/DSC; tracked in issue `#10`, `beryl` patches `0026`–`0039`).
>   - Runtime PWM backlight dimming (`disp_pwm0@1100e000`), `i2c_lcd_bias@3e` runtime toggling on I2C6, panel power-off/re-init cycle, and touchscreen input.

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

### Stage 2: Native Mainline MT6855 DRM/DSI/MIPI-TX Pipeline (Independent of LK)

Required SoC + board pieces for full kernel-owned display modeset:

1. **MIPI D-PHY (`drivers/phy/mediatek/phy-mtk-mipi-dsi-mt6855.c`):** Directly reusable from `mt6855-beryl-mainline` patch `0022` (`mediatek,mt6855-mipi-tx`, `0x11e50000`, `MIPITX_PLL_CON4 = 0x00ff12e0`, `MIPITX_LANE_CON = 0x3fff0180 -> 0x3fff0080`, `RG_DSI_PLL_EN = BIT(4)`, `MIPITX_SW_CTRL_CON4`, up to `2500 Mbps/lane`).
2. **DSI host (`drivers/gpu/drm/mediatek/mtk_dsi.c`):** Directly reusable `mt6855_dsi_driver_data` from `mt6855-beryl-mainline` patch `0023` (`reg_cmdq_off = 0xd00`, `reg_vm_cmd_off = 0x200`, `reg_vm_cmd_data_off = 0x208`, `reg_shadow_dbg_off = 0xc00`, `has_shadow_ctl = false`, `has_size_ctl = true`, `max_data_rate_khz = 2500000`).
3. **MMSYS / Mutex / OVL0 / RDMA0 (`dispsys_config@14000000`):** MT6855 `mmsys` clock + path routing (`OVL0 -> RDMA0 -> [DSC_WRAP0] -> DSI0`), `mtk-mutex`, and `mtk-disp-ovl`/`mtk-disp-rdma` match entries.
4. **Panel driver (`panel-chipone-icnl9922c.c`) + I2C6 LCD bias (`i2c_lcd_bias@3e`) + `disp_pwm0`:** Implements the exact GPIO/I2C/DCS sequence from Section 2.
5. **DSC vs uncompressed link rate decision (must be verified on-device in Stage 2):**
   - With DSC enabled (`0xd2 = 0x01`, stock mode): `850 Mbps/lane`, requires programming `disp_dsc_wrap0@14015000` with the Section 1.4 PPS.
   - Without DSC (`0xd2 = 0x00`, uncompressed RGB888 @ 60 Hz): `336068 kHz * 24 / 4 = 2016.4 Mbps/lane` — within the MT6855 D-PHY `2500 Mbps/lane` limit, if `ICNL9922C` accepts non-DSC video input.
