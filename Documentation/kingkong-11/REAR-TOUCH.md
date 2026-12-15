# Cubot KingKong 11 · Rear Touchscreen (`#57`)

> **Status:** 🟡 **Bound & live at boot on `7.3.8-g8f9bfcc569b1` (`5774d2b0d`, `2026-12-15`, `#57` OPEN for physical finger-touch coordinates & `SPI-1` interaction):** `hynitron-cst816x` binds `6-0015` on `i2c-6` (`rc=0`, `202,485 µs`, zero `-EIO`, `Chip ID 0xb7`, `ProjID 0x22`, `FwVer 0x02`), registers `/dev/input/event2` (`Hynitron CST816x Series Touchscreen`, `ABS_X`/`ABS_Y` `0..359`, `BTN_TOUCH`, `INPUT_PROP_DIRECT`, `mt-eint 123 Edge`), is opened by `keel` alongside `/dev/dri/card2` (`SPI-1`, `360×360`), and is tagged `WL_OUTPUT=SPI-1` via udev. Physical rear-glass touch coordinates and live cursor/window movement on `SPI-1` remain hardware-gated (unattended bench unit).

## Hardware & I2C Address Resolution (`0x15` vs `0x5a`)

Stock `vendor_boot_a` + `dtbo_a` declares `/i2c@11db1000/cst8xx@15` with legacy MediaTek properties (`compatible = "hyn,8xxt"`, `reg = <0x5a>`, `irq-gpio = <&pio 123 0>`, `reset-gpio = <&pio 134 0>`, `display-coords = <0 0 0x168 0x168>`).

Live I2C6 (`11db1000.i2c`, `/dev/i2c-6`) probing on Cubot KingKong 11 (`KINGKONG_11`) on `2026-12-15` resolved the `0x15` vs `0x5a` mismatch explicitly:

| State of `GPIO134` (reset) | `i2c-6 @ 0x15` (`0xA7..0xA9`) | `i2c-6 @ 0x5a` (`0xA7..0xA9`) |
|---|---|---|
| Baseline (boot default, `pinctrl_paris`: func `3` `GPS_L5_ELNA_EN`, input low) | NACK (`-ENXIO`) | NACK (`-ENXIO`) |
| Driven LOW (`50 ms`, reset asserted) | NACK (`-ENXIO`) | NACK (`-ENXIO`) |
| Driven HIGH (`100 ms` settle, reset deasserted) | **ACK: `b7 22 02`** (`Chip ID=0xB7`, `ProjID=0x22`, `FwVer=0x02`); `0x00..0x06` = `00..00` | NACK (`-ENXIO`) |
| Driven HIGH (`+500 ms` idle) | **ACK: `b7 22 02`** | NACK (`-ENXIO`) |
| Released (line fd closed, pin stays HIGH) | **ACK: `b7 22 02`** (`0xFE=0x01`) | NACK (`-ENXIO`) |

- **Root cause of the mismatch:** The live operating I2C address of the CST8xx controller is **`0x15`** (matching the stock DT node name `cst8xx@15`), whereas `reg = <0x5a>` in stock DT is a placeholder overridden inside the downstream `hyn_8xxt` Android driver.
- **Pinmux requirement:** At stock boot, `GPIO123` (IRQ) was muxed to func `1` (`BPI_BUS18`, `1000011100`) and `GPIO134` (reset) to func `3` (`GPS_L5_ELNA_EN`, `3000001110`). Both pins must be muxed to func `0` (`GPIO123` input + pull-up, `GPIO134` output).

## Mainline Driver, Overlay & Compositor Wiring (`5774d2b0d`)

1. **Generic CST816x driver (`drivers/input/touchscreen/hynitron-cst816x.c`, `CONFIG_TOUCHSCREEN_HYNITRON_CST816X=m`):**
   - Uses `touchscreen_parse_properties()` and `touchscreen_report_pos()` so DT `touchscreen-size-x`/`touchscreen-size-y` (and optional invert/swap flags) configure the `ABS_X`/`ABS_Y` range (`0..359` for `360×360`), keeping `240×240` defaults for boards without DT size properties.
   - Sets `INPUT_PROP_DIRECT` so `udev` / `libinput` / `keel` classify the device as a direct touchscreen (`ID_INPUT_TOUCHSCREEN=1`).
   - Reads and logs Chip ID / ProjID / FwVer (`0xA7..0xA9`) after reset during probe so I2C failures fail cleanly instead of silently registering a dead input node.
2. **Boot-time DTBO overlay (`drivers/soc/mediatek/mt6855-cubot-kingkong-11-overlay.dtso`, stock `vendor_boot_a`/`dtbo_a` untouched) & board DTS (`arch/arm64/boot/dts/mediatek/mt6855-cubot-kingkong-11.dts`):**
   - Disables legacy `/i2c@11db1000/cst8xx@15` (`6-005a` removed).
   - Adds `&i2c6/touchscreen@15` (`compatible = "hynitron,cst816s"`, `reg = <0x15>`, `pinctrl-0 = <&kk11_rear_touch_pins>`, `interrupt-parent = <&pio>`, `interrupts = <123 IRQ_TYPE_EDGE_FALLING>`, `reset-gpios = <&pio 134 GPIO_ACTIVE_LOW>`, `touchscreen-size-x = <360>`, `touchscreen-size-y = <360>`).
   - Preserves LK `/chosen/atag,videolfb` and all 38 `/reserved-memory/mblock-*` handover nodes.
3. **Output mapping on-device (`/etc/udev/rules.d/61-kingkong11-touch-output.rules`):**
   - Sets `ENV{WL_OUTPUT}="SPI-1"` on `Hynitron CST816x Series Touchscreen` and `ENV{WL_OUTPUT}="DSI-1"` on `Chipone ICNL9922C Touchscreen` for wlroots/`keel` (`get_output_from_wlroots()`).

## Live Measurement (`2026-12-15`, `7.3.8-g8f9bfcc569b1`)

- **Probe (`dmesg`):**
  - `cst816x 6-0015: CST816x chip ID 0xb7, proj 0x22, fw 0x02`
  - `input: Hynitron CST816x Series Touchscreen as /devices/platform/11db1000.i2c/i2c-6/6-0015/input/input2`
  - `probe of 6-0015 with driver cst816x returned 0 after 202485 usecs` (zero `-EIO`)
- **GPIO / IRQ / pinmux:**
  - `pin 123 (GPIO123)`: `0001011111` (func `0`, `in hi IRQ`, pull-up)
  - `pin 134 (GPIO134)`: `0111001110` (func `0`, `out hi ACTIVE LOW`)
  - `/proc/interrupts`: `IRQ 138` `mt-eint 123 Edge cst816x`
- **`evtest /dev/input/event2` capabilities:**
  - `EV_KEY`: `BTN_TOUCH` (330)
  - `EV_ABS`: `ABS_X` (`min=0, max=359`), `ABS_Y` (`min=0, max=359`)
  - `Properties`: `INPUT_PROP_DIRECT`
- **Userspace / compositor (`libinput` & `keel`):**
  - `libinput list-devices`: `Hynitron CST816x Series Touchscreen` (`/dev/input/event2`, `Capabilities: touch`).
  - `udevadm info --name=/dev/input/event2`: `ID_INPUT=1`, `ID_INPUT_TOUCHSCREEN=1`, `WL_OUTPUT=SPI-1`.
  - `keel` holds `/dev/input/event2` open alongside `/dev/dri/card2` (`SPI-1` `360×360`), `/dev/dri/card0` (`DSI-1` `1080×2400`), and front touch `/dev/input/event5` (`Chipone ICNL9922C Touchscreen`, `0..1079 × 0..2399`, `10 slots`, `WL_OUTPUT=DSI-1`, non-regression verified).
- **Remaining gap (`#57` kept OPEN):** Physical finger touch on the rear glass (`evtest /dev/input/event2` raw coordinate capture + visual cursor/window interaction on `card2-SPI-1`) requires physical presence on the phone.
