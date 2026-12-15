# `mt6855-raw2png` — Offline Raw Bayer / Y10 to PNG Converter

Minimal standalone userspace converter for raw frames captured from the
MediaTek MT6855 `mt6855-seninf` + `mt6855-camsv` V4L2 pipeline (`/dev/video0`).

## Scope & Honest Limitations

**This tool is a simple offline demosaic + scalar gain + tone-mapping converter,
NOT a full camera ISP or `libcamera` SoftISP pipeline.**

What it does:

1. Unpacks 10-bit raw frames (unpacked 16-bit LE containers or 10-bit packed
   5-byte groups), honoring `mt6855-camsv`'s 16-byte-aligned row stride.
2. Auto-detects MT6855 CAMSV's left-aligned unpacked 10-bit pixel placement
   (bits `[13:4]`, max `0x3ff0` = `1023 << 4`, right-shifted by `4`) versus
   standard LSB-aligned 10-bit (`shift=0`).
3. Subtracts a uniform 10-bit optical black pedestal (default `64`,
   configurable via `--black-level`).
4. Runs a 3×3 **bilinear demosaic** on Bayer inputs (or single-channel
   pass-through on monochrome `Y10`/`Y10P`).
5. Applies static (`--wb R,G,B`) or simple mean-based gray-world
   (`--gray-world`, clamped `[0.5, 4.0]`) white-balance gains, plus an optional
   scalar gain (`--gain F`) or 99.5th-percentile linear stretch
   (`--auto-stretch`).
6. Maps linear `[0.0, 1.0]` to 8-bit `[0..255]` using the IEC 61966-2-1 sRGB
   transfer curve (`--tone srgb`, default), a power-law gamma (`--tone gamma`),
   or linear quantization (`--tone linear`).
7. Reports full-resolution raw and 8-bit per-channel statistics (`min`, `max`,
   `spread`, `mean`, `p05`/`p50`/`p95`/`p99`, non-zero fraction) and encodes a
   lossless 8-bit PNG (Sub-filtered `zlib`) with optional integer box-filter
   downscaling (`--scale K`).

What it deliberately does **NOT** do:

- No lens shading correction (LSC) or vignetting roll-off compensation.
- No color correction matrix (CCM) or per-sensor spectral tuning.
- No noise reduction, hot/dead pixel correction, or sharpening.
- No real-time AWB/AE/AF statistics or closed-loop 3A control.
- No V4L2 streaming, DMA-BUF zero-copy, GPU acceleration, or `libcamera`
  integration.

## Supported Input Formats

| Format (`-f`) | V4L2 FourCC / Alias | Packing | Notes |
|---|---|---|---|
| `BA10` | `V4L2_PIX_FMT_SGRBG10` | 16-bit LE unpacked | KingKong 11 `s5khm2sp` (`4000×3000`), `s5kgd1sp` (`3280×2464`) |
| `RG10` | `V4L2_PIX_FMT_SRGGB10` | 16-bit LE unpacked | KingKong 11 `imx355` (`3280×2464`) |
| `GB10` | `V4L2_PIX_FMT_SGBRG10` | 16-bit LE unpacked | Generic 10-bit Bayer GBRG |
| `BG10` | `V4L2_PIX_FMT_SBGGR10` | 16-bit LE unpacked | Generic 10-bit Bayer BGGR |
| `Y10` / `Y10 ` | `V4L2_PIX_FMT_Y10` | 16-bit LE unpacked | KingKong 11 `imx350` monochrome (`2592×1936`) |
| `pRAA`, `pGAA`, `pgAA`, `pBAA`, `Y10P` | Packed 10-bit variants | 5 bytes / 4 pixels | Supports `--pack mipi` (CSI-2 RAW10, default) and `--pack mtk` (40-bit LE bitstream); note that `mt6855-camsv` currently captures unpacked modes (`BA10`/`RG10`/`Y10 `) reliably while packed CAMSV `PAK` mode is unverified |

## Build

Requires only `gcc`, `libc`, `libm`, and `zlib` (`-lz -lm`) — all present on
the KingKong 11 Debian rootfs (no `numpy`, no `PIL`/`Pillow`, no `libpng`):

```bash
make -C tools/mt6855-softisp
```

## Usage Examples

Convert a rear main `s5khm2sp` frame (`4000×3000 BA10`) with gray-world WB,
auto-stretch, and 4× downscale (`1000×750` preview PNG):

```bash
./mt6855-raw2png -i s5khm2sp.raw -w 4000 -h 3000 -f BA10 \
  --gray-world --auto-stretch --scale 4 -o s5khm2sp.png
```

Convert a monochrome `imx350` night-vision frame (`2592×1936 Y10`) as RGB24 PNG:

```bash
./mt6855-raw2png -i imx350.raw -w 2592 -h 1936 -f Y10 \
  --auto-stretch --scale 3 --rgb -o imx350.png
```

Inspect raw + processed statistics without writing a PNG (e.g., AE/gain sweep):

```bash
./mt6855-raw2png -i frame.raw -w 4000 -h 3000 -f BA10 --stats-only
```
