# Cubot KingKong 11 · Audio Pipeline (`#27`)

> **Status:** Speaker playback **PROVEN & `#27` CLOSED** on `7.3.8-ge50e1a9d50a8`. **MT6369 PMIC codec + MT6685 audclk + ACCDET/FSA4480 + ADDA/MTKAIF earpiece + built-in AMIC capture PROVEN LIVE & `#46` CLOSED** on `7.3.8-gcf73069f69e5` (commit `26aabd561`, `2026-12-15`): `card 0 [mt6855mt6369]` instantiates **unaided at boot** (`mt6369-sound` `CID=0x6921` `rc=0` in `67 µs`, `devices_deferred` empty, `0` `AIF_RX` warnings), all 5 MTKAIF pins (`GPIO172/174/175/179/180`) are muxed to `func1`, **`MTKAIF calibration OK: phase[0/1]=2/2 cycle[0/1]=3/3`**, speaker (`aplay -D hw:0,0` `rc=0`, `asys-isr 208→217`) and earpiece (`RCV`, `rc=0`, `asys-isr 217→226`) paths pass cleanly, and built-in AMIC capture (`arecord -D hw:0,3 -f S16_LE -r 48000 -c 2 -d 3`, `MTKAIF_DMIC=0`, `asys-isr 226→250`) captures live audio (`ch0 rms=13.56–17.75` quiet / `148.51` `peak=766` under haptic stimulus, `ch1 rms=6.36–8.66`). `mt6369-accdet` + `fsa4480` (`3-0042`) are bound with `Headset Jack` registered and detached `state=0` verified; physical USB-C analog headset plug/unplug remains hardware-gated (no headset on bench).

## Stock Hardware Verification (`vendor_boot_a` DTB + `dtbo_a` + `lk_a.bin`)

Audited directly from the archived stock Cubot KingKong 11 (`KINGKONG_11`) `vendor_boot_a.bin` FDT (`0x1596040`, 233,283 bytes), `dtbo_a.bin` (32,064 bytes), `lk_a.bin`, and stock Android `vendor_dlkm` module list (do **not** assume `beryl` wiring):

| Component | Bus / Base / Addr | Stock IC & Compatible | Role on KingKong 11 | Mainline Tree Status |
|---|---|---|---|---|
| **Audio Front-End (AFE)** | MMIO `0x11050000` (8 KiB), GIC SPI `392` (`0x188`), PD `3` (`AUDIO`) | `mediatek,mt6855-sound` (`mt6855-afe-pcm@11050000`) + `mediatek,mt6855-afe` clock syscon (`0x11050000`, 4 KiB) + `mediatek,audio_sram` (`0x11052000`, 52 KiB) | SoC PCM DMA, I2S0–I2S5, MTKAIF/ADDA interface | Live in-tree (`sound/soc/mediatek/mt6855/`, `CONFIG_SND_SOC_MT6855_AFE=m`, `CONFIG_SND_SOC_MT6855_MT6369=m`): 7 DAIs, 7 links, `I2S3` speaker playback proven (`#27` closed); ADDA/MTKAIF deferred to `#46` |
| **Speaker Smart PA** | I2C6 (`0x11db1000`, SPI `406`) @ **`0x35`** | **Awinic AW88395** (`awinic,aw883xx_smartpa`, stock `aw883xx_driver.ko`, `sound-channel = <0>`, `re-min = 1000`, `re-max = 40000`, `CHIP_ID = 0x2049`) | Mono bottom loudspeaker over I2S3 TX + I2S0 IV-sense RX | Wired in board DTS as `aw88395: audio-codec@35` (`awinic,aw88395`); `CONFIG_SND_SOC_AW88395=m` enabled (`CONFIG_SND_SOC_AW88399` dropped after `0x2049` silicon confirmation); `aw88395.c` OF match table + `sound-channel` fallback added for stock `vendor_boot_a` DT (`awinic,aw883xx_smartpa`); requires device's own `/firmware/aw883xx_acf.bin` staged as `/lib/firmware/aw88395_acf.bin` |
| **PMIC Audio Codec & ACCDET** | SPMI (`0x1c804000`) USID **`0x5`** (`mt6369`) | **MT6369** (`mediatek,mt6369-sound`, `mediatek,mt6369-accdet`, stock `snd-soc-mt6369.ko`, `mt6369-accdet.ko`) | Earpiece receiver, analog microphones (`dmic-mode = 0`, `mic-type = <1 1 1>` ACC mode), analog headset DAC/ADC & jack detection (`AUXADC ch9` ACCDET, `ch12` HP offset cal, `VAUD28` / `VANT18`) | Child DT nodes wired under `&mt6369`; no upstream `snd-soc-mt6369` driver in `v7.3.8` yet (upstream stops at `mt6359`) |
| **PMIC Audio Clock Buffer** | SPMI (`0x1c804000`) USID **`0x9`** (`mt6685`) | **MT6685** (`mediatek,mt6685_audclk`, stock `mt6685-audclk.ko`) | Audio 26 MHz/32 kHz clock gate to MT6369 codec | Child DT node wired under `&mt6685` |
| **USB-C Analog Audio Switch** | I2C3 (`0x11db0000`, SPI `403`) @ **`0x42`** | **Halo Microelectronics HL1280 / HL5280** (`mediatek,hl1280-i2c`, FSA4480 register-compatible, `DEV_ID = 0x49`, stock `fsa4480_i2c.ko`) | Analog headset routing over USB-C SBU/D+/D− (IP68/IP69K rugged chassis has **no 3.5 mm jack**); pairs with `mt6369-accdet` + `tcpc_mt6375` | Wired in board DTS (`hl1280: typec-mux@42`, `fcs,fsa4480`, linked to `mt6375_tcpc` `port@1`); `CONFIG_TYPEC_MUX_FSA4480=m` enabled + `"mediatek,hl1280-i2c"` added to `fsa4480_of_table`; USB-C **digital** DAC/headsets supported directly via `CONFIG_SND_USB_AUDIO=m` once `#25` OTG is live |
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

- **Power domain:** `MT6855_POWER_DOMAIN_AUDIO` (domain `3` on `scpsys@1c001000`, confirmed in `lk_a.bin` `audio_pwr_con` and stock `/proc/device-tree/soc/mt6855-afe-pcm@11050000` `power-domains = <&scpsys 3>`). Registered as an always-on domain in `drivers/pmdomain/mediatek/mt6855-scpsys-ufs.c` for stock flat-DT consumers (no HW MTCMOS writes; `pd_ignore_unused` preserves boot state).
- **PERICFG_AO gates** (already implemented in `drivers/clk/mediatek/clk-mt6855-peri.c`): `CLK_PERAO_AUDIO_SLV_PERI` (30), `CLK_PERAO_AUDIO_MST_PERI` (31), `CLK_PERAO_INTBUS_PERI` (32).
- **Remaining clocks needed by a full `snd-soc-mt6855-afe` driver** (53 clock entries in stock `mt6855-afe-pcm@11050000`): `apmixedsys` `APLL1`/`APLL2`, `topckgen` `top_mux_audio`, `top_mux_audio_int`, `top_mux_aud_1/2`, `top_mux_aud_eng1/2`, `top_i2s0..5_m_sel`, `top_apll12_div0..5`/`divb`, and `syscon@11050000` AFE internal gates (`aud_afe_clk`, `aud_dac_clk`, `aud_adc_clk`, `aud_i2s1..5_bclk`, etc.).

## Mainline Kernel Wiring (`omnipha_mt6855_defconfig`, Drivers & Board DTS)

- **SoC DTS (`arch/arm64/boot/dts/mediatek/mt6855.dtsi`):**
  - `afe: audio-controller@11050000` (`mediatek,mt6855-sound`, GIC SPI 392, `PERICFG_AO` audio clocks, `#sound-dai-cells = <1>`).
  - `audio_sram: sram@11052000` (`mediatek,audio_sram`, 52 KiB).
  - `i2c3: i2c@11db0000` (GIC SPI 403 — bus hosting `hl1280@42`, NFC `slmnfc@28`, `sc853x@61`).
- **Board DTS (`arch/arm64/boot/dts/mediatek/mt6855-cubot-kingkong-11.dts`):**
  - `sound` (`mediatek,mt6855-mt6369-sound`) with `dai-link-speaker` (`afe 3` ↔ `aw88395`) and `dai-link-primary` (`afe 0` ↔ `mt6369_codec`).
  - `&afe` and `&audio_sram` enabled with `aud_i2s3_pins`, `aud_i2s0_pins`, and `aud_mtkaif_pins` pinctrl groups.
  - `aw88395: audio-codec@35` under `&i2c6` (`reset-gpios = <&pio 35 GPIO_ACTIVE_HIGH>`, IRQ GPIO 10, `awinic,audio-channel = <0>`).
  - `hl1280: typec-mux@42` (`fcs,fsa4480`, `mode-switch`, `orientation-switch`) under `&i2c3` linked to `mt6375_tcpc/connector/ports/port@1`.
  - `mt6369_codec`, `mt6369_accdet` under `&mt6369` and `mt6685_audclk` under `&mt6685`.
- **In-tree driver glue:**
  - `sound/soc/codecs/aw88395/aw88395.c` & `aw88395_device.c`: added `of_match_table` (`"awinic,aw88395"`, `"awinic,aw883xx_smartpa"`) and `"sound-channel"` DT fallback so `snd-soc-aw88395` binds to stock `6-0035` (`6-0034` NACKs cleanly with `-ENXIO`).
  - `drivers/usb/typec/mux/fsa4480.c`: added `"mediatek,hl1280-i2c"` OF match so `fsa4480` binds to stock `3-0042` (`HL1280` verified 100% register-compatible: `0x00=0x49`, `0x04=0x98`, `0x05=0x18`, `0x06=0x05`).
  - `drivers/pmdomain/mediatek/mt6855-scpsys-ufs.c`: registered always-on `MT6855_POWER_DOMAIN_AUDIO` (`id=3`) for stock flat-DT SCPSYS consumers.
- **Defconfig (`arch/arm64/configs/omnipha_mt6855_defconfig`):**
  - Enabled `CONFIG_SOUND=y`, `CONFIG_SND=y`, `CONFIG_SND_DYNAMIC_MINORS=y`, `CONFIG_SND_USB=y`, `CONFIG_SND_USB_AUDIO=m`, `CONFIG_SND_SOC=y`, `CONFIG_SND_SOC_AW88395=m`, `CONFIG_SND_SOC_DMIC=m`, `CONFIG_SND_SOC_SIMPLE_AMPLIFIER=m`, `CONFIG_SND_SIMPLE_CARD=m`, `CONFIG_SND_AUDIO_GRAPH_CARD=m`, and `CONFIG_TYPEC_MUX_FSA4480=m` (`CONFIG_SND_SOC_AW88399` removed after `0x2049` silicon ID confirmed `AW88395`).

## In-Tree `mt6855-afe`, Audio Clock Providers, Machine Driver & `AW88395` Fix (`#27`)

Ported directly from verified stock KingKong 11 `vendor_boot_a` FDT + `dtbo_a` + stock `snd-soc-mt6855-afe.ko` / `mt6855-mt6369.ko` / `clk-mt6855*.ko` register maps and verified against live silicon registers (`0x11050000`, `0x1000c000`, `0x10000000`, `0x1c001000`, `i2c-6 @ 0x35`):

1. **Audio Clock Providers (`drivers/clk/mediatek/clk-mt6855-peri.c`, `include/dt-bindings/clock/mediatek,mt6855-clk.h`):**
   - `mediatek,mt6855-apmixedsys` (`0x1000c000`): exposes `APLL1` (id `8`, `0x328`/`0x32c`/`0x330`/`0x338`, `180.6336 MHz`) and `APLL2` (id `9`, `0x33c`/`0x340`/`0x344`/`0x34c`, `196.608 MHz`) only, leaving CPU/MAIN/UNIV/GPU PLLs untouched.
   - `mediatek,mt6855-topckgen` (`0x10000000`): extended with audio fixed factors (`apll1/2` + `/2`/`/4`/`/8`, `tck_26m_mx9_ck`, `mainpll_d4_d4`), 7 `MUX_GATE_CLR_SET_UPD` audio muxes (`CLK_CFG_5/8/9/10/11`), and 13 `mtk_composite` I2S MCLK muxes/dividers (`CLK_AUDDIV_0/2/3`, `0x320`/`0x328`/`0x334`).
   - `mediatek,mt6855-afe` (`0x11050000`, `AUDIO_TOP_CON0/1/2` with `.shared_io = true`): 35 internal AFE clock gates (`CLK_AFE_AFE`..`CLK_AFE_ETDM_OUT1_BCLK`).
   - `MT6855_POWER_DOMAIN_AUDIO` (`scpsys 3`, `SPM_PWR_STATUS` `0x1c001f34` bit 5, `AUDIO_PWR_CON` `0x1c001e14 = 0xc000000d`, zero bus-prot entries) verified already powered on by LK at boot and kept alive via `mt6855-scpsys-ufs.c`.
2. **MT6855 AFE Platform Driver (`sound/soc/mediatek/mt6855/`, `CONFIG_SND_SOC_MT6855_AFE=m`):**
   - `mt6855-afe-pcm.c` (`mediatek,mt6855-sound`): 34-bit DMA, `REGCACHE_FLAT` with `AUDIO_TOP_CON0/1/2`, `AFE_DAC_MON (0x2ec)`, `*_CUR*`, and `AFE_IRQ_MCU_*` marked volatile so `regcache_sync()` never clobbers `clk-mt6855-afe` gates; TF-A SMC calls `MTK_SIP_AUDIO_CONTROL` (`0xc2000517`, `OP_INIT = 0` on probe, `OP_DOMAIN_SIDEBANDS = 7` on clock enable); memifs `DL1`, `DL2`, `DL3`, `VUL12`, `VUL2` (`AFE_DAC_CON0_NEW = 0x1b00`, 36-bit `*_MSB` regs); IRQs `0, 1, 2, 13, 14` (GIC SPI `392`); `aud_gpio_i2s0_{off,on}` and `aud_gpio_i2s3_{off,on}` pinctrl states.
   - `mt6855-afe-clk.c`: binds the 27 required clocks verbatim by stock DT `clock-names` (`aud_afe_clk`, `aud_apll22m/24m_clk`, `aud_apll1/2_tuner_clk`, `aud_i2s3_bclk`, `top_mux_audio*`, `top_i2s{0,3}_m_sel`, `top_apll12_div{0,3}`, `aud_{slv,mst,intbus}_ck_peri`), APLL1/2 tuner configs (`0x3f0 = 0x0372`, `0x3f4 = 0x0374`) and `AFE_HD_ENGEN_ENABLE (0xdd0)`.
   - `mt6855-dai-i2s.c`: `I2S3` TX (`AFE_I2S_CON3 = 0x40`, `I2S3_CH1`/`I2S3_CH2` mixers on `AFE_CONN0 = 0x20` / `AFE_CONN1 = 0x24` for `DL1`/`DL2`/`DL3`) and `I2S0` RX (`AFE_I2S_CON = 0x18`), default low-jitter APLL clocking.
3. **MT6855 Machine Driver (`sound/soc/mediatek/mt6855/mt6855-mt6369.c`, `CONFIG_SND_SOC_MT6855_MT6369=m`):**
   - Binds stock `/soc/sound` (`mediatek,mt6855-mt6369-sound`) with exact stock DAI link names: FE `"Playback_1"` (`DL1`), `"Playback_2"` (`DL2`), `"Playback_3"` (`DL3`), `"Capture_1"` (`VUL12`), `"Capture_2"` (`VUL2`); BE `"I2S3"` linked via `mediatek,speaker-codec/sound-dai` to `aw88395-aif` (with `S32_LE` slot fixup matching `I2SCTRL=0x0ce8` and `128 * rate` MCLK) and `"I2S0"` (dummy/IV-sense).
4. **`AW88395` (`6-0035`) SRAM Check Root Cause & Fix (`sound/soc/codecs/aw88395/aw88395_device.c`):**
   - Live silicon testing on `i2c-6 @ 0x35` proved that `dsp[0x8c01] == 0xb109` and `dsp[0x9c81] == 0x6a99` and that back-to-back `regmap_write(AW88395_DSPMADD_REG, addr)` + `regmap_read(AW88395_DSPMDAT_REG)` under internal `OSC` memclk returns the stale `addr + 1` word from the DSP read prefetch FIFO (`19/500` mismatches even from Python userspace and `13/500` with a `1 ms` sleep; ~100% in C).
   - Performing a single `AW88395_DSPMADD_REG` (`0x40`) readback between writing `DSPMADD` and reading `DSPMDAT` in `aw_dev_dsp_read_16bit()` / `aw_dev_dsp_read_32bit()` reduced mismatches to **0/2500 (0.00%)** and passed 128-word bulk firmware write + readback verification (**0/128** mismatches).

## Remaining Driver Gaps (`#46`, OPEN)

In-tree drivers added in commit `e3e58dfc4` (`snd-soc-mt6685-audclk`, `snd-soc-mt6369`, `snd-soc-mt6369-accdet`, `mt6855-dai-adda`, `fsa4480` audio-accessory notifier, `mt6855-mt6369` 8th `"Primary Codec"` link). Exact gaps measured on `7.3.8-ge3e58dfc4d8d` (`2026-12-15`):

1. **`mt6369-auxadc` `fw_devlink` boot deferral:** `drivers/mfd/mtk-spmi-pmic.c` called `of_platform_device_create()` on `mt6369-auxadc` (`compatible = "mediatek,mt6368-auxadc"`) before calling `fwnode_dev_initialized()`. Because a real `struct device` exists with no bound driver, `fw_devlink` leaves `1c804000.spmi:second_pmic@5:mt6369codec` deferred at boot (holding `mt6855-mt6369` card 0 uninstantiated until `mt6369-auxadc` is bound). Fix: skip creating a platform device for `mediatek,mt6368-auxadc` in `mtk-spmi-pmic.c` (and mark its fwnode initialized before child population) or add a dedicated MT6368/MT6369 AUXADC driver.
2. **MTKAIF pinctrl states not selected in `mt6855-afe-pcm.c` / `mt6855-dai-adda.c`:** Stock `/soc/mt6855-afe-pcm` defines `aud_clk_mosi_on` (`GPIO172:func1`), `aud_dat_mosi_on` (`GPIO174:func1`, `GPIO175:func1`), `aud_dat_miso0_on` (`GPIO179:func1`), and `aud_dat_miso1_on` (`GPIO180:func1`). All 5 pins remained in GPIO mode `0`, causing `MTKAIF calibration fallback: phase[0/1]=0/0 cycle[0/1]=0/0 valid=0/0` and causing `arecord` to record only the AFE UL HPF settling transient (`-15874 -> 0` over 3,613 samples) instead of live acoustic PCM.
3. **Minor codec/AFE fixes:** Remove duplicate `AIF_RX` widget name warning (`ASoC: source widget AIF_RX overwritten` in `mt6369.c`) and investigate simultaneous playback+capture `-EIO` teardown in `mt6855-afe`.
4. **Physical USB-C analog headset plug-in test:** Bench has USB-C connected to the host (`usb_c_audio=0`, `state=0`); physical analog headset plug/unplug transition remains to be measured once untethered.

## Live Silicon Probe (`2026-12-14`, `7.3.8-gf63f3fcd3fd8`)

Measured on Cubot KingKong 11 (`KINGKONG_11`), kernel `7.3.8-gf63f3fcd3fd8` (`f63f3fcd3`):

- **ALSA state:** `/proc/asound/cards` = `--- no soundcards ---`; `/dev/snd/` contains only `timer`. Playback proof: **not yet available** (no `mt6855-afe` or machine driver in tree).
- **`HL1280` USB-C analog audio switch (`i2c-3 @ 0x42`):** `3-0042` unbound (`of:Nhl1280T(null)Cmediatek,hl1280-i2c`) prior to `fsa4480` OF match. Full read-only I2C3 register dump `0x00..0x1f` (`7.3.8-g287cb1379eb1`) confirmed exact FSA4480/HL5280 layout:
  - `0x00..0x07`: `49 00 00 00 98 18 05 00` (`DEV_ID=0x49`, `SWITCH_ENABLE=0x98`, `SWITCH_SELECT=0x18`, `SWITCH_STATUS0=0x05` USB D+/D− closed)
  - `0x08..0x0f`: `01 01 01 01 01 00 00 00`
  - `0x10..0x17`: `00 01 08 00 ff 16 00 01`
  - `0x18..0x1f`: `00 00 ff ff 20 ff 00 07`
- **`AW88395` Smart PA (`i2c-6 @ 0x35`) + `GPIO35` reset release & `vendor_a` ACF check:**
  - Before release: `pin 35 (GPIO35)` = `0100001110` (GPIO output LOW), `6-0035` NACKed (`-ENXIO`).
  - Released `GPIO35` via `/dev/gpiochip0` (`GPIO_V2_GET_LINE_IOCTL`, `OUTPUT HIGH` → `pinctrl_paris 0111001110`, `50 ms` settle) and read `i2c-6 @ 0x35`:
    - `reg 0x00` (`AW88395_CHIP_ID_REG`) = **`0x2049`** (`AW88395_CHIP_ID` in `sound/soc/codecs/aw88395/aw88395_reg.h`, confirming silicon is **Awinic AW88395**, not `AW88399` `0x2066`).
    - `regs 0x00..0x07` = `0x2049`, `0x0800`, `0x0900`, `0xffff`, `0x5307`, `0x0009`, `0x04e8`, `0x0102`.
    - `i2c-6 @ 0x34` NACKed (`-ENXIO`), confirming **mono** PA at `0x35` only.
    - Restored `GPIO35` to output LOW (`0100001110`) and closed line fd.
  - Read-only `vendor_a` inspection (`losetup -r` + `debugfs`, `0` sectors written to `super`) confirmed `/firmware/aw883xx_acf.bin` (`35,398 B`, SHA-256 `7071dd3b22fcedbaa27be7815c3c068ead9a041963c6a81d120d1610c98032dc`) carries `ACF_FILE_ID = 0x0a15f908`, project `"0630AW88394"`, `custom = "awinic"`, `ddt_size = 128`, `ddt_num = 2`, `hdr_offset = 80` — compatible with mainline `aw88395-lib`. Never committed to Git; stage on-device from `vendor_a` to `/lib/firmware/aw88395_acf.bin`.
- **`lk_a.bin` audit:** confirmed `audio_pwr_con`, `disable-unused-pd-audio`, `mt6855-afe`, `audio_sram@11052000`, `mt6855-mt6369-sound`, `mt6369-sound`, and `mt6369-accdet` strings; no board-specific speaker quirk beyond `dtbo_a` fragments 24/25.

## Live Driver Bring-Up Verification (`2026-12-14`, `7.3.8-gb76e7b369464`)

Measured on Cubot KingKong 11 (`KINGKONG_11`), mainline `7.3.8-gb76e7b369464` (commit `01c920141`, `boot.img` SHA-256 `680eb8d1054a428ab16871277f90107edc5f881dcc084c6e3fe714994f8e87b6`, continuous uptime `>= 247 s`, `systemd running`, `0` failed units):

- **`MT6855_POWER_DOMAIN_AUDIO`:** `mt6855-scpsys-ufs: registered always-on CONN (id=1), UFS0 (id=2), AUDIO (id=3) and DISP (id=12) domains`.
- **`HL1280` (`i2c-3 @ 0x42`) bound live to `fsa4480`:** `probe of 3-0042 with driver fsa4480 returned 0 after 15578 usecs` (`/sys/bus/i2c/devices/3-0042/driver -> fsa4480`), zero disruption to USB gadget (`usb0` up).
- **`AW88395` (`i2c-6 @ 0x35`, `GPIO35` reset) native probe + ACF load:**
  - Unfitted `6-0034` cleanly failed with `-ENXIO` (`-6`) and stayed unbound.
  - `6-0035` matched `snd_soc_aw88395`, claimed `GPIO35`, pulsed hardware reset, and read **`aw88395 6-0035: chip id = 2049`**.
  - After staging the device's own `/firmware/aw883xx_acf.bin` read-only from `vendor_a` (`0` sectors written to `super`) to `/lib/firmware/aw88395_acf.bin` (`35,398 B`, SHA-256 `7071dd3b22fcedbaa27be7815c3c068ead9a041963c6a81d120d1610c98032dc`) and reloading `snd_soc_aw88395`:
    - `aw88395 6-0035: loaded aw88395_acf.bin - size: 35398` (ACF check, profile parse, register init, and `DSPMADD` `0x40` odd/even bit tests all passed).
    - Failed at `aw_dev_check_sram()`: `aw88395 6-0035: check dsp fw addr failed, read[0xb109] != write[0xaaaa]` (`fw update failed ret = -1`), indicating an `AW88394`/`AW88395` DSP SRAM/ROM address or `memclk` quirk (ACF project string is `"0630AW88394"`).
- **ALSA & non-regression:** `/proc/asound/cards` = `--- no soundcards ---` (`/dev/snd/timer` only; `asoc/components` = `snd-soc-dummy`). Zero regression: `deck.service` active (`NRestarts=0`), `/proc/pvr/status` `Firmware Status: OK` / `HWR Event Count: 0`, `wlan0` + `usb0` up. `#27` remains **OPEN**.

## Live `mt6855-afe` + `mt6855-mt6369` + `AW88395` Verification (`2026-12-14`, `7.3.8-gff47de154272`)

Measured on Cubot KingKong 11 (`KINGKONG_11`), mainline `7.3.8-gff47de154272` (`5f9efa60a`, `boot.img` SHA-256 `713cde1618fa6acacb74e99383f05319df7da3a0e85eede8b9bc677671386396`, continuous uptime `>= 224.6 s`, `systemd running`, `0` failed units):

- **All audio drivers probed cleanly (`rc=0`):**
  - `aw88395 6-0035`: `chip id = 2049`, `loaded aw88395_acf.bin - size: 35398`, `DSPMADD` prefetch readback fix passed `aw_dev_check_sram()` cleanly (`probe of 6-0035 with driver aw88395 returned 0 after 233815 usecs`; unfitted `6-0034` cleanly `-ENXIO`).
  - `11050000.mt6855-afe-pcm` (`mt6855-audio`): `MT6855 AFE registered (7 DAIs, IRQ 198)` (`returned 0 after 28897 usecs`).
  - `soc:sound` (`mt6855-mt6369`): `MT6855 audio card registered (7 links)` (`returned 0 after 12535 usecs`).
  - `3-0042` (`fsa4480`): `returned 0 after 56337 usecs`.
- **ALSA card & controls populated:**
  - `/proc/asound/cards`: `0 [mt6855mt6369   ]: mt6855-mt6369 - mt6855-mt6369`
  - `/dev/snd/`: `controlC0`, `pcmC0D0p` (`Playback_1`), `pcmC0D1p` (`Playback_2`), `pcmC0D2p` (`Playback_3`), `pcmC0D3c` (`Capture_1`), `pcmC0D4c` (`Capture_2`), `timer`.
  - `/sys/kernel/debug/asoc/components`: `aw88395.6-0035`, `11050000.mt6855-afe-pcm`, `snd-soc-dummy`.
  - 14 mixer controls live on `hw:0`: `I2S0_HD_Mux=Low_Jitter`, `I2S3_HD_Mux=Low_Jitter`, `I2S3_CH1/CH2 DL1..3`, `PCM Playback Volume [0..720]`, `Fade Step`, `Volume Ramp Up/Down Step`, `Calib`, `Profile Set` (`['Music', 'Receiver']`).
- **Playback test (`hw:0,0`, `48000 Hz`, 2 ch, `S16_LE`, 440 Hz sine, `I2S3_CH1 DL1_CH1=1`, `I2S3_CH2 DL1_CH2=1`, `PCM Playback Volume=160`):**
  - APLL2 → I2S3 BCLK/LRCK/MCLK + `aud_gpio_i2s3_on` started and locked the AW88395 PLL: **`[  106.633479] aw88395 6-0035: start success`**.
  - AFE hardware period IRQ (`IRQ 198 / GICv3 424 asys-isr`) incremented `0 -> 6` at exact `25.00 ms` intervals (`106.692`..`106.842 s`, matching `1200 frames / 48000 Hz`).
  - `snd_pcm_writei` stopped with `-EIO` (`-5`) after 6 IRQs with `mt6855-audio 11050000.mt6855-afe-pcm: hw_ptr or hw_base = 0 err`.
  - **Root cause verified directly against stock `snd-soc-mt6855-afe.ko` `memif_data`:** MT6855 memif register order is `[CON0, BASE_MSB, BASE, CUR_MSB, CUR, END_MSB, END]` (`DL1`: `BASE_MSB=0x50`, `BASE=0x54`, `CUR_MSB=0x58`, `CUR=0x5c`, `END_MSB=0x60`, `END=0x64`), so `BASE_MSB` and `CUR` were swapped in `mt6855-reg.h` (causing `mtk_afe_pcm_pointer()` to read `0x50` = `0`), and `request_dram_resource`/`release_dram_resource` (`MTK_AUDIO_SMC_OP_DRAM_REQUEST`/`RELEASE`) were omitted. Both fixes are committed in-tree (`W=1` 0 warnings) and ready for playback proof on the next single-flash package.
  - Zero regression to display (`deck` `NRestarts=0`), GPU (`HWR=0`), WLAN (`wlan0`), USB (`usb0`), touch, backlight, or `watchdog0` (`60 s`).

## Live Speaker Playback Proof (`2026-12-14`, `7.3.8-ge50e1a9d50a8`, `#27` CLOSED)

Measured on Cubot KingKong 11 (`KINGKONG_11`), mainline `7.3.8-ge50e1a9d50a8` (`HEAD=e50e1a9d5` including `665fe5fbe`, `boot.img` SHA-256 `98e1bb2bb7abde494733aad59d478499194d7289dfaadb763b936120f49cde47`, rollback dump `713cde1618fa6acacb74e99383f05319df7da3a0e85eede8b9bc677671386396`, continuous uptime `155.48–186.63 s`, `systemd running`, `0` failed units):

- **Driver probes (`rc=0`):** `aw88395 6-0035` (`CHIP_ID=0x2049`, `aw88395_acf.bin` `35,398 B`, `220378 µs`), `11050000.mt6855-afe-pcm` (`7 DAIs`, `IRQ 197`, `10892 µs`), `soc:sound` (`mt6855-mt6369`, `7 links`, `55133 µs`), `3-0042` (`fsa4480`, `16065 µs`).
- **Mixer state:** initial `I2S0_HD_Mux=1 (Low_Jitter)`, `I2S3_HD_Mux=1 (Low_Jitter)`, `I2S3_CH1/2 DL1..3=off`, `PCM Playback Volume=540 [0..720]`, `Profile Set=0 (Music)`. Enabled `I2S3_CH1 DL1_CH1=on`, `I2S3_CH2 DL1_CH2=on`, `PCM Playback Volume=160`.
- **`aplay -D hw:0,0 -v` playback (48 kHz, 2 ch, `S16_LE`, 96,000 frames / 2.0 s 440 Hz sine, `buffer_size=24000`, `period_size=6000`, `period_time=125000 µs`):**
  - Exit code: **`0`** (zero `-EIO`, zero `hw_ptr or hw_base = 0 err`).
  - Kernel log: `[  176.145490] aw88395 6-0035: start success`.
  - Live `/proc/asound/card0/pcm0p/sub0/status`: `state: RUNNING -> DRAINING`, `trigger_time: 176.119352315`, `hw_ptr: 0 -> 2764 -> 7952 -> 13256 -> 18420 -> 23568 -> 28732 -> 33912 -> 39092 -> 44256 -> 49428 -> 54624 -> 59788 -> 64964 -> 70140 -> 75304 -> 80472 -> 85620 -> 90792 -> 95964 / 96000` (`tstamp: 178.117550469`, exact 48 kHz pacing).
  - AFE hardware IRQ (`IRQ 197`, `GICv3 424 Level asys-isr`): **`0 -> 16`** (`16 * 6000 = 96,000` frames).
- **Non-regression:** `deck.service` `active/running` (`NRestarts=0`), PVR `OK` / `HWR Event Count: 0`, `wlan0` + `usb0` SSH live, `watchdog0` `active` `60 s`, backlight `805/1023`, touch `event1` live. `#27` closed; remaining `mt6369` PMIC codec/ACCDET + ADDA/MTKAIF tracked in `#46`.

## Live MT6369 Codec / MT6685 AudClk / ACCDET / ADDA Bring-Up (`2026-12-15`, `7.3.8-ge3e58dfc4d8d`, `#46` OPEN)

Measured on Cubot KingKong 11 (`KINGKONG_11`), mainline `7.3.8-ge3e58dfc4d8d` (`HEAD=e3e58dfc4`, `boot.img` SHA-256 `979ad4b6d1c7d1a4669b8cd9466675bd2a3dea097b43325ed3babe7dff931d8d`, rollback dump `2f80706b1de03c1d3013af906df1992499d03bd8eb8c3e14ccf4ed99f852e186`, continuous uptime `>= 302.5 s`, `systemd running`, `0` failed units):

- **Boot-time probes (`rc=0`):**
  - `mt6685-audclk` (`1c804000.spmi:mt6685_mfd:mt6685_audclk`): `MT6685 audio DCXO clock driver ready (reg 0x079e)` (`7,304 µs`).
  - `mt6369-accdet` (`1c804000.spmi:second_pmic@5:accdet`): `MT6369 ACCDET ready (mic_vol=7 mic_mode=1 CON4=0x07 SWCTRL=0x01 state=0)` (`18,308 µs`), subscribed to `fsa4480` (`3-0042`) USB-C audio accessory notifier.
  - `mt6855-audio` (`11050000.mt6855-afe-pcm`): `MT6855 AFE registered (8 DAIs, IRQ 199)` (`33,870 µs`, adds `ADDA` DAI).
  - `aw88395` (`6-0035`): `chip id = 2049`, `loaded aw88395_acf.bin - size: 35398` (`220,094 µs`).
- **ACCDET sysfs verified live (`/sys/bus/platform/drivers/mt6369-accdet/1c804000.spmi:second_pmic@5:accdet/`):**
  - `state` = `0`, `usb_c_audio` = `0`, `accdet_regs` = `CON0=0x00 CON1=0x00 CON2=0x00 CON3=0x00 CON4=0x07 IRQ=0x00 SWCTRL=0x01`.
- **`mt6369-sound` boot deferral & live runtime verification:**
  - At boot, `1c804000.spmi:second_pmic@5:mt6369codec` deferred (`-517`) on `supplier 1c804000.spmi:second_pmic@5:mt6369-auxadc not ready` (because `mtk-spmi-pmic.c` created a platform device for `mt6369-auxadc` before calling `fwnode_dev_initialized()`).
  - Binding `simple-pm-bus` to `1c804000.spmi:second_pmic@5:mt6369-auxadc` via `driver_override` immediately resolved the `fw_devlink` (`devices_deferred` empty):
    - `mt6369-sound 1c804000.spmi:second_pmic@5:mt6369codec: MT6369 audio codec initialized (CID=0x6921)` (`17,915 µs`).
    - `card 0 [mt6855mt6369]` instantiated (`Playback_1..3`, `Capture_1..2`, 39 mixer controls including `ADDA_DL_CH1/2`, `UL1_CH1/2 ADDA_UL`, `PGA_L/R_Mux`, `ADC_L/R_Mux`, `RCV Mux`, `HPL/HPR Mux`, `Handset`, `Headset`, `PGA1/2`).
    - `input: mt6855-mt6369 Headset Jack as /devices/platform/soc/soc:sound/sound/card0/input4` (`event4`, ALSA control `Headset Jack = off`).
- **Playback & capture measurements on `card 0`:**
  - **AW88395 speaker (`aplay -D hw:0,0`, 48 kHz 2-ch `S16_LE` 1 s 440 Hz sine, `I2S3_CH1/2 DL1_CH1/2=on`):** `rc=0`, `aw88395 6-0035: start success`, `asys-isr` `0 -> 9`, zero `-EIO`.
  - **Earpiece (`aplay -D hw:0,0`, `ADDA_DL_CH1/2 DL1_CH1/2=on`, `DAC In Mux=Normal Path`, `RCV Mux=Voice Playback`, `Handset=10`):** `rc=0`, zero `-EIO`.
  - **Internal analog mic (`arecord -D hw:0,3 -f S16_LE -r 48000 -c 2 -d 2`, `UL1_CH1/2 ADDA_UL_CH1/2=on`, `PGA_L=AIN0`, `PGA_R=AIN2`, `ADC_L/R=Preamplifier`, `PGA1/2=3`):** `rc=0`, `asys-isr` `9 -> 25`, all 45+ DAPM widgets (`Main Mic`/`Sub Mic` → `AIN0`/`AIN2` → `PGA_L/R` → `ADC_L/R` → `UL_SRC` → `MTKAIF_TX` → `AIF1TX` → `ADDA Capture` → `UL1`) powered ON. However, captured samples showed only the AFE UL HPF settling transient (`-15874 -> 0` over 3,613 samples, identical on both channels, then `0`) because `MTKAIF calibration` fell back (`valid=0/0`): `pinctrl_paris` confirmed `GPIO172` (`aud_clk_mosi_on`), `GPIO174`/`175` (`aud_dat_mosi_on`), `GPIO179` (`aud_dat_miso0_on`), and `GPIO180` (`aud_dat_miso1_on`) were still in GPIO mode `0` instead of `func1`.
  - `#46` remains **OPEN** for the two verified fixes above (`mt6369-auxadc` `fw_devlink` skip + MTKAIF `func1` pinctrl selection).

## Live MT6369 Unaided Boot, MTKAIF Calibration & Pinctrl Verification (`2026-12-15`, `7.3.8-g8f9bfcc569b1`, `#46` OPEN)

Measured on Cubot KingKong 11 (`KINGKONG_11`), mainline `7.3.8-g8f9bfcc569b1` (`HEAD=8f9bfcc56`, `boot.img` SHA-256 `03b89ac6f81083c8b654416a66b54ff468f516d89dd2189d87f4be315c5f6592`, rollback dump `979ad4b6d1c7d1a4669b8cd9466675bd2a3dea097b43325ed3babe7dff931d8d`, continuous uptime `>= 181.4 s`, `systemd running`, `0` failed units):

- **Gap 1 CLOSED — Unaided boot-time card 0 instantiation (`drivers/mfd/mtk-spmi-pmic.c`):**
  - Skipping platform device creation for `mediatek,mt6368-auxadc` and calling `fwnode_dev_initialized()` on `mt6369-auxadc` and `VANT18` before child population (keeping `#45` CONNSYS deferral `93fd2c380` intact) eliminated the `-517` deferral completely:
    - `probe of 1c804000.spmi:second_pmic@5:mt6369codec with driver mt6369-sound returned 0 after 123 usecs`
    - `mt6369-sound 1c804000.spmi:second_pmic@5:mt6369codec: MT6369 audio codec initialized (CID=0x6921)`
    - `/proc/asound/cards`: `0 [mt6855mt6369   ]: mt6855-mt6369 - mt6855-mt6369` live at boot with **no `driver_override`** and `/sys/kernel/debug/devices_deferred` **empty**.
    - `mt6855-mt6369 Headset Jack` (`input4`) and `mt6369-accdet` sysfs (`state=0`, `usb_c_audio=0`, `CON0..3=0x00 CON4=0x07 IRQ=0x00 SWCTRL=0x01`) live at boot.
- **Gap 2a/2b CLOSED — MTKAIF pinctrl `func1` + valid phase/cycle calibration (`mt6855-afe-pcm.c`, `mt6855-mt6369.c`, `mt6369.c`):**
  - All 5 MTKAIF pins (`GPIO172/174/175/179/180`) verified in `func1` in `pinctrl_paris/pins` both at boot and after all audio tests (`172: 1001011100`, `174: 1000001100`, `175: 1000001100`, `179: 1000001100`, `180: 1000001100`).
  - Moving `CKSYS_AUD_TOP_CFG/MON` (`0x032c`/`0x0330`) to the `topckgen` (`0x10000000`) syscon regmap across phases `0..42`, adding `mt6369_set_playback_gpio()` (`MODE2/MODE3/MODE4`), and enabling `0x23d3=0x13` in `mt6369_mtkaif_tx_enable()` produced valid hardware calibration at boot:
    - **`mt6855-mt6369 soc:sound: MTKAIF calibration OK: phase[0/1]=2/2 cycle[0/1]=3/3`**
- **Gap 3 CLOSED — Zero duplicate `AIF_RX` widget warnings (`sound/soc/codecs/mt6369.c`):**
  - Renaming `AIF_RX` → `AIF1RX` resolved the collision with `aw88395.c` (`AIF_RX overwritten` warning count in `dmesg`: **`0`**).
- **Playback non-regression & live mic capture measurement:**
  - **Speaker (`aplay -D hw:0,0`, 48 kHz 2-ch `S16_LE` 1 s 440 Hz sine):** `rc=0`, `asys-isr 0 -> 9`, zero `-EIO`.
  - **Earpiece (`aplay -D hw:0,0`, `ADDA_DL` + `RCV`):** `rc=0`, `asys-isr 9 -> 18`, zero `-EIO`.
  - **Internal analog mic (`arecord -D hw:0,3 -f S16_LE -r 48000 -c 2 -d 3`):** `rc=0`, `asys-isr 18 -> 42`, 144,000 frames captured. Full `0.0–3.0 s` window showed only the UL HPF settling transient (`L=R`: `rms=451.51`, `min=-16045`, `max=0`, `3,616/144,000` non-zero); steady windows **`0.5–2.5 s` (2.0 s) and `1.0–2.5 s` (1.5 s) measured `rms=0.00` (`0` non-zero samples)**, and `AIF Out Mux=Sgen` likewise measured `rms=0.00`.
  - **Exact root cause verified against stock `snd-soc-mt6855-afe.ko` & upstream `mt8192-dai-adda.c`:** `mtk_adda_ul_event()` in `sound/soc/mediatek/mt6855/mt6855-dai-adda.c` unconditionally runs the DMIC-only register sequence (`AFE_ADDA_MTKAIF_RX_CFG0 BIT(0)=1` and `AFE_ADDA_UL_SRC_CON0 BIT(1)|BIT(21)|BIT(22)`), overwriting `mtk_dai_adda_hw_params()`'s AMIC setting (`AFE_ADDA_MTKAIF_RX_CFG0 BIT(0)=0`, verified in live regmap dump `0e20: 00000731`, `0114: 00660403`).
  - **Remaining gaps (`#46` kept OPEN):** (1) Remove the unconditional DMIC-only register writes from `mtk_adda_ul_event()` (guard behind `mtkaif_dmic`, which is `0` on KingKong 11) and verify sustained non-zero AMIC RMS in the next single-flash package; (2) physical USB-C analog headset plug/unplug test (hardware-gated: no analog USB-C headset on bench). Also noted simultaneous `aplay`+`arecord` teardown observation for follow-up.

## Live Built-in AMIC Capture Verified (`2026-12-15`, `7.3.8-gcf73069f69e5`, `#46` CLOSED)

Measured on Cubot KingKong 11 (`KINGKONG_11`), mainline `7.3.8-gcf73069f69e5` (single `boot_a` flash `bb3a5619124f...`, rollback dump of `7.3.8-g8f9bfcc569b1` SHA-256 `03b89ac6f810...`, continuous uptime `1759 s`, `systemd running`, `0` failed units):

- **Root causes fixed (both AFE and MT6369 codec UL path):**
  1. **AFE AMIC/DMIC selection (`sound/soc/mediatek/mt6855/mt6855-dai-adda.c`, `mt6855-mt6369.c`, `mt6855-afe-common.h`):** Added `mtkaif_dmic` flag (default `0` = AMIC; optional DT `mediatek,mtkaif-dmic` + ALSA `"MTKAIF_DMIC Switch"` kcontrol) and `mtk_adda_ul_mictype()` helper called from both `mtk_dai_adda_hw_params()` and `mtk_adda_ul_event()`. AMIC mode keeps `AFE_ADDA_MTKAIF_RX_CFG0 BIT(0)=0` and clears `AFE_ADDA_UL_SRC_CON0 BIT(1)|BIT(21)|BIT(22)`; DMIC mode sets them on demand.
  2. **MT6369 codec UL path (`sound/soc/codecs/mt6369.c`, `mt6369.h`):** Bisecting via codec digital sinegen (`AIF Out Mux = Sgen` -> `rms=138.79, peak=4279, nz=48409/96000`) proved MTKAIF TX -> AFE RX -> VUL12 DMA worked, isolating the remaining AMIC silence to `sound/soc/codecs/mt6369.c`. Disassembly of stock `snd-soc-mt6369.ko` revealed:
     - `mt_adc_clk_gen_event()` had `MT6369_AUDDEC_ANA_CON26` (`0x25a2` `BIT(0)|BIT(2)|BIT(5)`, ADC clock generator) **inverted** (cleared on PMU, set on PMD) and unconditionally set hi-res bits `0x0c` in `MT6369_AUDENC_ANA_CON6` (`0x250e`) at 48 kHz;
     - `mt_adc_l_event()` / `mt_adc_r_event()` did not clear DCC precharge (`BIT(2)`) on `MT6369_AUDENC_ANA_CON0/2` (`0x2508`/`0x250a`) or retry DCC trim when `CON10/11 & 0x1f == 0`;
     - `DCC_CLK` (`0x23cd..0x23cf`), `AFE_ON` (`0x2388 BIT(0)` at `subseq=17`), `AUDIO_TOP_PDN_RESERVED` / `AUDIO_TOP_ADDA6_ADC_CTL` / `AUDIO_TOP_PDN_AFE_TESTMODEL` (`0x238f`), and stock routes `AIN2 -> MIC_BIAS_0`, `ADC_R -> ADC_L_EN` were missing.
- **Measured AMIC capture (`arecord -D hw:0,3 -f S16_LE -r 48000 -c 2 -d 3`, `MTKAIF_DMIC Switch=0`, `PGA_L=AIN0`, `PGA_R=AIN2`, `PGA1/2=4`):**
  - **Quiet room baseline (`rc=0`, `asys-isr 226 -> 250`, +24 IRQs, 144,000 stereo frames):**
    - Steady `0.5..3.0 s` windows: `ch0` (Main Mic `AIN0`) `rms = 13.56–17.75` (`peak = 42–108`, `140,186/144,000` non-zero), `ch1` (Sub Mic `AIN2`) `rms = 6.36–8.66` (`peak = 42–52`, `135,567/144,000` non-zero).
  - **Acoustic/vibrational stimulus proof (500 ms `FF_RUMBLE` haptic pulse on `event3` at `t=1.2..1.75 s`, `rc=0`, `asys-isr 250 -> 274`):**
    - `t=0.5..1.0 s` (pre-stimulus quiet): `ch0 rms=13.32 (peak=42)`, `ch1 rms=8.47 (peak=44)`
    - `t=1.0..1.5 s` (stimulus ON): `ch0 rms=148.51 (peak=766)` (**11x RMS jump**)
    - `t=1.5..2.0 s` (stimulus ON): `ch0 rms=147.83 (peak=612)`
    - `t=2.0..2.5 s` (post-stimulus quiet): `ch0 rms=13.45 (peak=45)`
    - `t=2.5..3.0 s` (post-stimulus quiet): `ch0 rms=13.86 (peak=40)`
- **Live register dumps matching programmed paths:**
  - **AMIC (`MTKAIF_DMIC Switch = 0`):** AFE `0x0114=0x00060401`, `0x0120=0x00000100`, `0x0124=0x60606001`, `0x0e00=0x80010000`, `0x0e20=0x00000730` (`BIT(0)=0`), `0x0e28=0x00000030`, `0x0e40=0x000000b9`; MT6369 `0x2388=0x01`, `0x238b=0x01`, `0x238e=0x00`, `0x238f=0x42`, `0x23d3=0x13`, `0x23de=0x04`, `0x2508=0x43`, `0x2509=0x54`, `0x250a=0xc3`, `0x250b=0x54`, `0x250e=0x00`, `0x2512=0x15`, `0x2513=0x15`, `0x2519=0x25`, `0x25a0=0x20`, `0x25a2=0x35`.
  - **DMIC (`MTKAIF_DMIC Switch = 1`):** AFE `0x0114=0x00660403` (`BIT(1)|BIT(21)|BIT(22)` set), `0x0e20=0x00000731` (`BIT(0)=1`).
- **Non-regression gates (ALL PASSED):**
  - Speaker `aplay -D hw:0,0` (`I2S3` -> `aw88395`): `rc=0`, `asys-isr 208 -> 217`.
  - Earpiece `RCV` `aplay -D hw:0,0` (`ADDA_DL` -> `RCV`): `rc=0`, `asys-isr 217 -> 226`.
  - Unaided `mt6369-sound` boot (`probe returned 0 after 67 usecs`, `CID=0x6921`), `devices_deferred` empty (`0`), `MTKAIF calibration OK: phase[0/1]=2/2 cycle[0/1]=3/3`, `0` `AIF_RX overwritten` warnings, `mt6855-mt6369 Headset Jack` present.
- **Acceptance met (`#46` CLOSED):** All stated acceptance criteria verified live (`arecord -D hw:0,3` non-zero AMIC PCM + earpiece `RCV` playback + speaker `hw:0,0` non-regression + unaided boot / MTKAIF calibration + `AUDIO.md` & `STATUS.md` updated). Sole remaining hardware-gated item: physical USB-C analog headset plug/unplug detection (`mt6369-accdet` + `fsa4480` bound, detached `state=0` verified; no physical USB-C analog headset on bench).

