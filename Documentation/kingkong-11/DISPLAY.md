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
>   - Stage 2 native kernel-owned DRM/KMS/MMSYS/OVL0/DSC0/DSI0 modeset without LK handover (compile-only groundwork landed in commit `7264ffab8`, `7.3.8-g7264ffab8d0d`, **not yet flashed or tested on-device**; tracked in issue `#10`).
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

### Stage 2: Native Mainline MT6855 DRM/DSI/DSC Pipeline (Independent of LK)

Compile-only groundwork landed in commit `7264ffab8` (`7.3.8-g7264ffab8d0d`, 2026-12-13); **not yet flashed or verified on-device**.

#### Implemented components (compiled cleanly, built-in via `omnipha_mt6855_defconfig`)

1. **MIPI D-PHY (`drivers/phy/mediatek/phy-mtk-mipi-dsi-mt6855.c`):** `mediatek,mt6855-mipi-tx` (`0x11e50000`, `MIPITX_PLL_CON4 = 0x00ff12e0`, `MIPITX_LANE_CON = 0x3fff0180 -> 0x3fff0080`, `RG_DSI_PLL_EN = BIT(4)`, `MIPITX_SW_CTRL_CON4`, up to `2500 Mbps/lane`). Already probed OK on-device (`93 usecs`).
2. **MMSYS + Mutex (`drivers/soc/mediatek/mt6855-mmsys.h`, `mtk-mmsys.c`, `mtk-mutex.c`):**
   - Routes `OVL0 -> MAIN_OVL_DISP_PQ0_SEL -> PQ0_SEL -> PQ0_SOUT_SEL -> DSC_WRAP0_L_SEL -> DSC0 -> DSC_WRAP0_MOUT_EN -> MAIN0_SEL -> MAIN0_SOUT_SEL -> DSI0_SEL -> DSI0` and bypasses mux shadow registers (`bypass_mux_shadow = 0xf00`).
   - `mt6855_mutex_driver_data` (`no_clk = true`, `MUTEX_SOF_DSI0 = 1 | (1 << 6)`, `DDP_COMPONENT_OVL0 = 0`, `DDP_COMPONENT_DSC0 = 19`, `DDP_COMPONENT_DSI0 = 22`).
3. **DRM / DDP / OVL0 / RDMA0 / DSC0 (`drivers/gpu/drm/mediatek/`):**
   - `mtk_drm_drv.c`: OF-graph DDP pipeline discovery (`dispsys_config` `port@0/endpoint@0` -> `disp_ovl0` -> `disp_dsc_wrap0` -> `dsi0` `port@2`), `max_width = 4096`.
   - `mtk_disp_ovl.c`: `mt6855_ovl_driver_data` (4 layers, `DISP_REG_OVL_ADDR_MT8173`, `gmc_bits = 10`, `smi_id_en = true`).
   - `mtk_disp_rdma.c`: `mt6855_rdma_driver_data` (`fifo_size = 49792`), kept `status = "disabled"` in DT while the DSC path runs `OVL0 -> DSC0 -> DSI0`.
   - `mtk_disp_dsc_mt6855.c` + `mtk_crtc.c` + `mtk_ddp_comp.c`: queries `mtk_dsi_get_dsc()` at CRTC HW init and programs `DISP_DSC0` (`0x14015000`) from the panel's `drm_dsc_config` (`DSC_CON_VER1 | DSC_CON_UFOE_SEL`, `DSC_CFG_VALUE = 34`, `PPS0..PPS7`, `DSC_SHADOW_FORCE_COMMIT` + `DSC_CON_EN`).
4. **DSI host (`drivers/gpu/drm/mediatek/mtk_dsi.c`):**
   - `mt6855_dsi_driver_data` (`reg_cmdq_off = 0xd00`, `reg_vm_cmd_off = 0x200`, `reg_vm_cmd_data_off = 0x208`, `reg_shadow_dbg_off = 0xc00`, `has_shadow_ctl = false`, `has_size_ctl = true`, `max_data_rate_khz = 2500000`).
   - Cold-init sequence (`mtk_dsi_stop()` -> `mtk_dsi_reset_engine()` -> `mtk_dsi_set_cmd_mode()` before reprogramming the D-PHY PLL), bounded `DSI_BUSY` IRQ wait (`1000 us` retry + engine reset fallback), VM command writes while streaming (saving/restoring `DSI_INTEN`), and DSC packet sizing (`PS_WC = 1080`, `PS_SEL = 5`, `SIZE_CON = 2400 x 360`).
5. **Panel driver (`drivers/gpu/drm/panel/panel-chipone-icnl9922c.c`):**
   - Publishes the binary-verified KingKong 11 `ICNL9922C` `drm_dsc_config` via `dsi->dsc`: **DSC 1.1, 8 bpc, 8 bpp, 2 slices/line (`540x12`, NOT beryl's `540x40`), `chunk_size = 540`, `scale_increment_interval = 287`, `nfl_bpg_offset = 2235`, `slice_bpg_offset = 2170`**, matching the `0x71`/`0x72`/`0x73` PPS tables in `icnl9922c_init_seq[]`.
   - Advertises `1080x2400@60` with 120 Hz vertical blanking (`vtotal = 2474`, `clock = 168034 kHz`, yielding `1008.2 Mbps/lane` in `mtk_dsi_poweron` before DSC bpp rate scaling; stock `VFP=2512` `336068 kHz` would request `2016.4 Mbps/lane`).
6. **Memory & DT (`mt6855.dtsi`, `mt6855-cubot-kingkong-11.dts`, `omnipha_mt6855_defconfig`):**
   - `CONFIG_CMA=y`, `CONFIG_DMA_CMA=y`, `CONFIG_CMA_SIZE_MBYTES=64` (contiguous physical scanout buffers for `DRM_GEM_DMA_HELPER` without MT6855 IOMMU), `CONFIG_MTK_MMSYS=y`, `CONFIG_DRM_MEDIATEK=y`, `CONFIG_DRM_FBDEV_EMULATION=y`, `CONFIG_DRM_PANEL_CHIPONE_ICNL9922C=y`.
   - 435 MHz nominal DISP0 OPP2 `fixed-clock` stubs (`mm_disp_ovl0`, `mm_disp_rdma0`, `mm_disp_dsc`, `mm_disp_dsi0`, `mm_dsi`) while LK + `clk_ignore_unused` keep the real gates enabled.

#### Planned Stage 2 modeset sequence

1. `mtk-mmsys` (`14000000`) probes, writes `BYPASS_MUX_SHADOW` (`0xf00 = 1`), and spawns `mediatek-drm`.
2. `mediatek-drm` walks the OF graph (`dispsys_config -> disp_ovl0 -> disp_dsc_wrap0 -> dsi0`), collects `disp_ovl0`, `disp_dsc_wrap0`, `dsi0`, and `disp_mutex0`, and waits for all components to bind.
3. `dsi0` (`14017000`) probes (`mipi_tx0` PHY + `engine`/`digital`/`hs` clocks), registers the MIPI DSI host, and enumerates `panel@0` (`panel-chipone-icnl9922c`), which attaches `dsi->dsc = &ctx->dsc` and adds the `dsi0` DRM component.
4. Component master binds -> `/dev/dri/card0` registers with connector `DSI-1` (`1080x2400@60`) and `mediatekdrmfb` takes over `/dev/fb0`.
5. Atomic modeset (`mtk_crtc_ddp_hw_init` + `mtk_dsi_bridge_atomic_pre_enable`/`enable`):
   - `mtk_mmsys_ddp_connect()` programs `OVL0 -> DSC0 -> DSI0` muxes; `mtk_mutex_add_comp()` + `mtk_mutex_enable()` bind OVL0 (`bit 0`), DSC0 (`bit 19`), and DSI0 SOF (`1 | 1<<6`).
   - `mtk_disp_dsc_mt6855` programs `DISP_DSC0` (`0x14015000`) with the `540x12` DSC 1.1 PPS and commits shadow registers (`DSC_CON = 0x10081`).
   - `mtk_dsi_poweron()` stops/resets the LK DSI stream into command mode, locks the `mipi_tx0` D-PHY PLL, and configures `PS_WC=1080`, `PS_SEL=5`, `SIZE_CON=2400x360`, and VDO timings.
   - `icnl9922c_prepare()` transmits the 55-entry DCS/generic init sequence (`0x71..0x73` PPS, `0xd2=0x01`, `0x11`, `0x29`), then `mtk_output_dsi_enable()` switches DSI0 to video sync-pulse mode and starts continuous scanout from OVL0 CMA memory.

#### Still untested on-device (required before closing issue `#10`)

- **DTB delivery path:** Android boot header v4 boots using the DTB inside `vendor_boot_a` (not `boot_a`). Testing Stage 2 on-device requires either repacking `vendor_boot_a` with our compiled `mt6855-cubot-kingkong-11.dtb` (or an overlaid stock DTB carrying the DDP graph/stubs) or verifying whether LK accepts a header v2 `boot.img` carrying our DTB.
- **`fw_devlink` supplier edges on `panel@0`:** `mt6855-cubot-kingkong-11.dts` currently references `reset-gpios`/`bias-gpios`/`power-gpios` on `&pio` (`mediatek,mt6855-pinctrl`, not yet ported — beryl patch `0003`) and `backlight = <&backlight>` on `&disp_pwm0` (`CONFIG_PWM_MTK_DISP` not yet enabled / lacks clocks). On-device Stage 2 bring-up must either port `pinctrl-mt6855` + `disp_pwm0` clocks first, or temporarily omit those properties / boot with `fw_devlink=permissive` so `panel@0` does not defer on unbound suppliers while LK holds power/bias/backlight active.
- **On-device link rate & `ICNL9922C` re-init verification:** Confirm whether `ICNL9922C` locks cleanly at `168034 kHz` (`~1008 Mbps/lane`) or requires scaling `mtk_dsi_poweron()` `data_rate` by DSC bpp (`850 Mbps/lane` / `pll_clk = 425 MHz`) and/or a full GPIO hardware reset pulse (`GPIO 95`) before re-sending `icnl9922c_init_seq[]` after LK handover.
- **Visual & KMS acceptance:** Verify `/dev/dri/card0` (`DSI-1` connected `1080x2400`), visible atomic modeset / solid fill or `fbcon` on `mediatekdrmfb` (owner photo), no DMA/SMI hang without IOMMU, and zero regression on USB-C SSH (`172.16.42.1`), `ttyGS0`, UFS/`expdb`, and hands-free recovery.
