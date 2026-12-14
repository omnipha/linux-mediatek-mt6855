# Cubot KingKong 11 · Audio Pipeline (`#27`)

> **Status:** Stock-DTB audit, board/SoC DTS wiring, `CONFIG_SND_*` modules, and live I2C3/I2C6 silicon probes complete on `7.3.8-gf63f3fcd3fd8` (`f63f3fcd3`, 2026-12-14): `HL1280` (`i2c-3 @ 0x42`, `DEV_ID=0x49`) and mono **`AW88395`** (`i2c-6 @ 0x35`, `CHIP_ID=0x2049` after `GPIO35` chardev release) confirmed on silicon. `/proc/asound/cards` remains empty and playback proof remains open pending `mt6855-afe` (`#27`).

## Stock Hardware Verification (`vendor_boot_a` DTB + `dtbo_a` + `lk_a.bin`)

Audited directly from the archived stock Cubot KingKong 11 (`KINGKONG_11`) `vendor_boot_a.bin` FDT (`0x1596040`, 233,283 bytes), `dtbo_a.bin` (32,064 bytes), `lk_a.bin`, and stock Android `vendor_dlkm` module list (do **not** assume `beryl` wiring):

| Component | Bus / Base / Addr | Stock IC & Compatible | Role on KingKong 11 | Mainline Tree Status |
|---|---|---|---|---|
| **Audio Front-End (AFE)** | MMIO `0x11050000` (8 KiB), GIC SPI `392` (`0x188`), PD `3` (`AUDIO`) | `mediatek,mt6855-sound` (`mt6855-afe-pcm@11050000`) + `mediatek,mt6855-afe` clock syscon (`0x11050000`, 4 KiB) + `mediatek,audio_sram` (`0x11052000`, 52 KiB) | SoC PCM DMA, I2S0–I2S5, MTKAIF/ADDA interface | DT nodes wired (`afe`, `audio_sram`) with `PERICFG_AO` audio clocks (`CLK_PERAO_AUDIO_SLV_PERI`, `MST`, `INTBUS`); no upstream `snd-soc-mt6855-afe` driver in `v7.3.8` yet |
| **Speaker Smart PA** | I2C6 (`0x11db1000`, SPI `406`) @ **`0x35`** | **Awinic AW883xx** (`awinic,aw883xx_smartpa`, stock `aw883xx_driver.ko`, `sound-channel = <0>`, `re-min = 1000`, `re-max = 40000`) | Mono bottom loudspeaker over I2S3 TX + I2S0 IV-sense RX | Wired in board DTS as `aw88395: audio-codec@35` (`awinic,aw88395`); `CONFIG_SND_SOC_AW88395=m` & `CONFIG_SND_SOC_AW88399=m` enabled (exact chip ID at reg `0x00` to be read on-device post-soak; requires vendor `*_acf.bin` tuning profile) |
| **PMIC Audio Codec & ACCDET** | SPMI (`0x1c804000`) USID **`0x5`** (`mt6369`) | **MT6369** (`mediatek,mt6369-sound`, `mediatek,mt6369-accdet`, stock `snd-soc-mt6369.ko`, `mt6369-accdet.ko`) | Earpiece receiver, analog microphones (`dmic-mode = 0`, `mic-type = <1 1 1>` ACC mode), analog headset DAC/ADC & jack detection (`AUXADC ch9` ACCDET, `ch12` HP offset cal, `VAUD28` / `VANT18`) | Child DT nodes wired under `&mt6369`; no upstream `snd-soc-mt6369` driver in `v7.3.8` yet (upstream stops at `mt6359`) |
| **PMIC Audio Clock Buffer** | SPMI (`0x1c804000`) USID **`0x9`** (`mt6685`) | **MT6685** (`mediatek,mt6685_audclk`, stock `mt6685-audclk.ko`) | Audio 26 MHz/32 kHz clock gate to MT6369 codec | Child DT node wired under `&mt6685` |
| **USB-C Analog Audio Switch** | I2C3 (`0x11db0000`, SPI `403`) @ **`0x42`** | **Halo Microelectronics HL1280 / HL5280** (`mediatek,hl1280-i2c`, FSA4480-compatible, stock `fsa4480_i2c.ko`) | Analog headset routing over USB-C SBU/D+/D− (IP68/IP69K rugged chassis has **no 3.5 mm jack**); pairs with `mt6369-accdet` + `tcpc_mt6375` | Documented; `i2c3` added (disabled) in `mt6855.dtsi`; USB-C **digital** DAC/headsets supported directly via `CONFIG_SND_USB_AUDIO=m` once `#25` OTG is live |
| **BT SCO / SCP Offload** | `0x18050000` (BT CVSD, SPI `130`); SCP (`snd_scp_ultra`) | `mediatek,mtk-btcvsd-snd`; `mediatek,snd_scp_ultra` (`dl=7`, `ul=15`) | BT SCO audio over CONNSYS; ultrasonic proximity via SCP (`scp_audio_mbox` and `snd_scp_audio` are `status = "disabled"` in stock DTB) | Deferred (Bluetooth deferred) |

### Unused Reference / Board-Variant Nodes in Stock DTBO

Stock `dtbo_a` fragment 24 also declares two unreferenced nodes on `i2c6` and one legacy interrupt node:

- `aw883xx@34` (`#sound-dai-cells = <1>`, no reset/IRQ GPIOs) — **unreferenced** by `sound`.
- `speaker_amp@5c` (`richtek,rt5512`, `sound-name-prefix = "Left"`) — **unreferenced** by `sound`.
- `smart_pa` (`fragment@34`, IRQ on GPIO 46) — **EVB leftover**; GPIO 46 is physically wired to the ICNL9922C touchscreen reset (`touch,reset-gpio = <&pio 46 0>`).

Only **`aw883xx@35`** (`phandle 0x29`) is referenced by `dtbo_a` fragment 25 (`sound/mediatek,speaker-codec { sound-dai = <0x29>; }`), confirming a **mono** AW883xx speaker amplifier at I2C6 `0x35`.

## DAI Links, Clocks, and GPIO / Pinmux Wiring

### Machine & DAI Links (Stock `sound` + DTBO Fragment 25)

- Machine compatible: `mediatek,mt6855-mt6369-sound`
- Platform: `mediatek,platform = <&afe>` (`mt6855-afe-pcm@11050000`)
- Headset codec: `mediatek,headset-codec = <&mt6369_accdet>`
- Speaker I2S pair: `mediatek,spk-i2s = <3 0>` (overrides base DTB `mtk_spk_i2s_out = <3>`, `mtk_spk_i2s_in = <9>`)
  - **TX (playback to AW883xx):** AFE **I2S3**
  - **RX (IV-sense feedback from AW883xx):** AFE **I2S0**
- Primary codec link: AFE **ADDA / MTKAIF** ↔ **MT6369** (`mt6369codec`)

### Verified GPIO & Pinmux Table (`pinctrl-mtk-mt6855.h` + Stock DTB/DTBO)

| Signal | GPIO | Pinmux Function | Direction / Notes |
|---|---|---|---|
| `AW883xx RSTN` | **GPIO 35** (`0x23`) | `GPIO35` (func 0) | Reset control (`reset-gpios = <&pio 35 GPIO_ACTIVE_HIGH>`, `aw88395_hw_reset` pulses `0 -> 1`) |
| `AW883xx IRQ` | **GPIO 10** (`0x0a`) | `GPIO10` (func 0, EINT 10) | Interrupt from Smart PA |
| `I2S3_BCK` | **GPIO 47** (`0x2f`) | func 1 (`PINMUX_GPIO47__FUNC_I2S3_BCK`) | Speaker bit clock |
| `I2S3_LRCK` | **GPIO 48** (`0x30`) | func 1 (`PINMUX_GPIO48__FUNC_I2S3_LRCK`) | Speaker frame clock |
| `I2S3_DO` | **GPIO 49** (`0x31`) | func 1 (`PINMUX_GPIO49__FUNC_I2S3_DO`) | Speaker PCM data out |
| `I2S0_DI` | **GPIO 50** (`0x32`) | func 3 (`PINMUX_GPIO50__FUNC_I2S0_DI`) | Speaker IV-sense feedback in |
| `AUD_CLK_MOSI` | **GPIO 172** (`0xac`) | func 1 (`PINMUX_GPIO172__FUNC_AUD_CLK_MOSI`) | AP → MT6369 MTKAIF clock |
| `AUD_DAT_MOSI0` | **GPIO 174** (`0xae`) | func 1 (`PINMUX_GPIO174__FUNC_AUD_DAT_MOSI0`) | AP → MT6369 MTKAIF data 0 |
| `AUD_DAT_MOSI1` | **GPIO 175** (`0xaf`) | func 1 (`PINMUX_GPIO175__FUNC_AUD_DAT_MOSI1`) | AP → MT6369 MTKAIF data 1 |
| `AUD_NLE_MOSI0` | **GPIO 177** (`0xb1`) | func 1 (`PINMUX_GPIO177__FUNC_AUD_NLE_MOSI0`) | MT6369 NLE control 0 |
| `AUD_NLE_MOSI1` | **GPIO 178** (`0xb2`) | func 1 (`PINMUX_GPIO178__FUNC_AUD_NLE_MOSI1`) | MT6369 NLE control 1 |
| `AUD_DAT_MISO0` | **GPIO 179** (`0xb3`) | func 1 (`PINMUX_GPIO179__FUNC_AUD_DAT_MISO0`) | MT6369 → AP MTKAIF capture 0 |
| `AUD_DAT_MISO1` | **GPIO 180** (`0xb4`) | func 1 (`PINMUX_GPIO180__FUNC_AUD_DAT_MISO1`) | MT6369 → AP MTKAIF capture 1 |
| `AUD_DAT_MISO2` | **GPIO 181** (`0xb5`) | func 1 (`PINMUX_GPIO181__FUNC_AUD_DAT_MISO2`) | MT6369 → AP MTKAIF capture 2 |

### Clocks & Power Domain (Stock DTB)

- **Power domain:** `MT6855_POWER_DOMAIN_AUDIO` (domain `3` on `scpsys@1c001000`). Not yet wired in `mt6855-scpsys`; `pd_ignore_unused` currently preserves boot state.
- **PERICFG_AO gates** (already implemented in `drivers/clk/mediatek/clk-mt6855-peri.c`): `CLK_PERAO_AUDIO_SLV_PERI` (30), `CLK_PERAO_AUDIO_MST_PERI` (31), `CLK_PERAO_INTBUS_PERI` (32).
- **Remaining clocks needed by a full `snd-soc-mt6855-afe` driver:** `apmixedsys` `APLL1`/`APLL2`, `topckgen` audio/I2S muxes & `apll12_div0..5`, and `syscon@11050000` AFE internal gates (`aud_afe_clk`, `aud_dac_clk`, `aud_adc_clk`, `aud_i2s1..5_bclk`, etc.).

## Mainline Kernel Wiring (`omnipha_mt6855_defconfig` & Board DTS)

- **SoC DTS (`arch/arm64/boot/dts/mediatek/mt6855.dtsi`):**
  - Added `afe: audio-controller@11050000` (`mediatek,mt6855-sound`, GIC SPI 392, `PERICFG_AO` audio clocks, `#sound-dai-cells = <1>`).
  - Added `audio_sram: sram@11052000` (`mediatek,audio_sram`, 52 KiB).
  - Added `i2c3: i2c@11db0000` (`status = "disabled"`, GIC SPI 403 — bus hosting `hl1280@42` USB-C audio switch, NFC, SC853x).
- **Board DTS (`arch/arm64/boot/dts/mediatek/mt6855-cubot-kingkong-11.dts`):**
  - Wired `sound` (`mediatek,mt6855-mt6369-sound`) with `dai-link-speaker` (`afe 3` ↔ `aw88395`) and `dai-link-primary` (`afe 0` ↔ `mt6369_codec`).
  - Enabled `&afe` and `&audio_sram` with `aud_i2s3_pins`, `aud_i2s0_pins`, and `aud_mtkaif_pins` pinctrl groups.
  - Wired `aw88395: audio-codec@35` under `&i2c6` (`reset-gpios = <&pio 35 GPIO_ACTIVE_HIGH>`, IRQ GPIO 10, `awinic,audio-channel = <0>`).
  - Wired `mt6369_codec`, `mt6369_accdet` under `&mt6369` and `mt6685_audclk` under `&mt6685`.
- **Defconfig (`arch/arm64/configs/omnipha_mt6855_defconfig`):**
  - Enabled `CONFIG_SOUND=y`, `CONFIG_SND=y`, `CONFIG_SND_DYNAMIC_MINORS=y`, `CONFIG_SND_USB=y`, `CONFIG_SND_USB_AUDIO=m`, `CONFIG_SND_SOC=y`, `CONFIG_SND_SOC_AW88395=m`, `CONFIG_SND_SOC_AW88399=m`, `CONFIG_SND_SOC_DMIC=m`, `CONFIG_SND_SOC_SIMPLE_AMPLIFIER=m`, `CONFIG_SND_SIMPLE_CARD=m`, `CONFIG_SND_AUDIO_GRAPH_CARD=m`.

## Pending On-Device Verification & Bring-Up Steps (Post-Soak)

1. Cold-boot the kernel containing `#26`+`#24`+`#25`+`#27` and sync `/lib/modules`.
2. Verify `snd-soc-aw88395` probes I2C6 `0x35` and read the silicon chip ID from `dmesg` (`chip id = XXXX`, confirming whether the part is `0x2049` AW88395 or `0x2066` AW88399/AW88166).
3. Extract `aw883xx_acf.bin` read-only from the device's own `/vendor/firmware` into `/lib/firmware/aw88395_acf.bin` (never commit vendor blobs to Git) to confirm full Smart PA component registration.
4. For `/proc/asound/cards` + `aplay`/`speaker-test` on the built-in speaker: implement the missing MT6855 AFE platform/I2S3 driver (`snd-soc-mt6855-afe`), `MT6855_POWER_DOMAIN_AUDIO` (`scpsys` domain 3), and APLL1/APLL2 + `clk-mt6855-aud` clock gates (and optionally `snd-soc-mt6369` for earpiece/mics). In parallel, USB-C digital audio DACs can be tested directly over `snd-usb-audio` once `#25` OTG host mode is verified.

## Live Silicon Probe (`2026-12-14`, `7.3.8-gf63f3fcd3fd8`)

Measured on Cubot KingKong 11 (`KINGKONG_11`), kernel `7.3.8-gf63f3fcd3fd8` (`f63f3fcd3`):

- **ALSA state:** `/proc/asound/cards` = `--- no soundcards ---`; `/dev/snd/` contains only `timer`. Playback proof: **not yet available** (no `mt6855-afe` or machine driver in tree).
- **`HL1280` USB-C analog audio switch (`i2c-3 @ 0x42`):** `3-0042` unbound (`of:Nhl1280T(null)Cmediatek,hl1280-i2c`). Direct I2C3 read confirmed `regs 0x00..0x07 = 49 00 00 00 98 18 05 00` (`DEV_ID = 0x49`).
- **`AW88395` Smart PA (`i2c-6 @ 0x35`) + `GPIO35` reset release without DT change:**
  - Before release: `pin 35 (GPIO35)` = `0100001110` (GPIO output LOW), `6-0035` NACKed (`-ENXIO`).
  - Released `GPIO35` via `/dev/gpiochip0` (`GPIO_V2_GET_LINE_IOCTL`, `OUTPUT HIGH` → `pinctrl_paris 0111001110`), waited `50 ms`, and read `i2c-6 @ 0x35`:
    - `reg 0x00` (`AW88395_CHIP_ID_REG`) = **`0x2049`** (`AW88395_CHIP_ID` in `sound/soc/codecs/aw88395/aw88395_reg.h`, confirming silicon is **Awinic AW88395**, not `AW88399` `0x2066`).
    - `regs 0x00..0x07` = `0x2049`, `0x0800`, `0x0900`, `0xffff`, `0x5307`, `0x0009`, `0x04e8`, `0x0102`.
    - `i2c-6 @ 0x34` NACKed (`-ENXIO`), confirming **mono** PA at `0x35` only.
    - Restored `GPIO35` to output LOW (`0100001110`) and closed line fd.
- **Stock-DT binding gap:** `snd-soc-aw88395.ko` and `snd-soc-aw88395-lib.ko` are built and installed in `/lib/modules/7.3.8-gf63f3fcd3fd8/kernel/sound/soc/codecs/`, but `6-0035` stays unbound on stock `vendor_boot_a` DT because stock DT uses `compatible = "awinic,aw883xx_smartpa"` and `reset-gpio` (singular) whereas mainline `aw88395.c` matches `"awinic,aw88395"` and requests `reset-gpios` (plural), and an ALSA card still requires `mt6855-afe` + `MT6855_POWER_DOMAIN_AUDIO` + APLL clocks + machine driver. `#27` remains **OPEN**.
