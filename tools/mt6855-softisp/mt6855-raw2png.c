// SPDX-License-Identifier: BSD-3-Clause
/*
 * mt6855-raw2png.c — Offline raw Bayer/Y10 -> 8-bit PNG converter and
 *                    frame statistics tool for MediaTek MT6855 CAMSV captures.
 *
 * Copyright (c) 2026 Omnipha
 *
 * Honest scope:
 *   This is a minimal offline image converter (10-bit unpack -> uniform black
 *   level subtraction -> 3x3 bilinear demosaic -> static/gray-world WB gain ->
 *   scalar gain / percentile stretch -> sRGB/gamma/linear 8-bit quantization ->
 *   PNG encoding). It is NOT a full camera ISP or libcamera SoftISP pipeline
 *   (no LSC, CCM, denoising, defect pixel correction, or 3A control loop).
 *
 * Dependencies: standard C99 library, libm (-lm), and zlib (-lz).
 */

#define _POSIX_C_SOURCE 200809L

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <zlib.h>

enum raw_format {
	FMT_BA10,	/* SGRBG10 unpacked 16-bit LE */
	FMT_RG10,	/* SRGGB10 unpacked 16-bit LE */
	FMT_GB10,	/* SGBRG10 unpacked 16-bit LE */
	FMT_BG10,	/* SBGGR10 unpacked 16-bit LE */
	FMT_Y10,	/* Monochrome Y10 unpacked 16-bit LE */
	FMT_PRAA,	/* SRGGB10P packed 10-bit */
	FMT_PGAA,	/* SGRBG10P packed 10-bit */
	FMT_P_GBAA,	/* SGBRG10P packed 10-bit */
	FMT_PBAA,	/* SBGGR10P packed 10-bit */
	FMT_Y10P,	/* Monochrome Y10P packed 10-bit */
};

enum bayer_order {
	BAYER_MONO = 0,
	BAYER_GRBG,	/* BA10 */
	BAYER_RGGB,	/* RG10 */
	BAYER_GBRG,	/* GB10 */
	BAYER_BGGR,	/* BG10 */
};

enum pack_mode {
	PACK_MIPI = 0,	/* Standard MIPI CSI-2 RAW10 (4 MSB bytes + 1 LSB byte) */
	PACK_MTK,	/* Continuous 40-bit little-endian bitstream (4x10-bit) */
};

enum tone_mode {
	TONE_SRGB = 0,
	TONE_GAMMA,
	TONE_LINEAR,
};

struct options {
	const char *input_path;
	const char *output_path;
	enum raw_format fmt;
	const char *fmt_name;
	enum bayer_order bayer;
	bool packed;
	enum pack_mode pack_mode;
	uint32_t width;
	uint32_t height;
	uint32_t stride;
	uint32_t frame;
	int shift;		/* -1 = auto, 0..6 = explicit right shift */
	int black_level;	/* 10-bit pedestal [0..511] */
	double wb[3];		/* R, G, B static gains */
	bool gray_world;
	double gain;
	bool auto_stretch;
	double stretch_pct;	/* percentile for auto-stretch (default 99.5) */
	enum tone_mode tone;
	double gamma;
	uint32_t scale;		/* integer box-filter downscale factor >= 1 */
	bool force_rgb;		/* write RGB24 even for monochrome */
	bool stats_only;
};

static void usage(const char *prog)
{
	fprintf(stderr,
		"Usage: %s -i INPUT -w WIDTH -h HEIGHT -f FMT [-o OUTPUT.png] [OPTIONS]\n"
		"\n"
		"Offline MT6855 CAMSV raw Bayer/Y10 -> 8-bit PNG converter & stats tool.\n"
		"Algorithm: 10-bit unpack -> black subtraction -> 3x3 bilinear demosaic ->\n"
		"           WB/scalar gain -> sRGB/gamma/linear 8-bit -> PNG (zlib).\n"
		"\n"
		"Required:\n"
		"  -i PATH            Input raw capture file\n"
		"  -w WIDTH           Sensor frame width in pixels\n"
		"  -h HEIGHT          Sensor frame height in pixels\n"
		"  -f FMT             Pixel format: BA10, RG10, GB10, BG10, Y10,\n"
		"                                   pRAA, pGAA, pgAA, pBAA, Y10P\n"
		"\n"
		"Optional:\n"
		"  -o PATH            Output PNG path (required unless --stats-only)\n"
		"  --stats-only       Compute and print raw + processed stats without writing PNG\n"
		"  --stride BYTES     Bytes per line (default: 16-byte aligned CAMSV stride)\n"
		"  --frame N          0-based frame index in multi-frame capture (default: 0)\n"
		"  --shift auto|0|4   Right-shift for unpacked 16-bit container (default: auto;\n"
		"                     MT6855 CAMSV places 10-bit pixels in bits [13:4], shift=4)\n"
		"  --pack mipi|mtk    Packed 10-bit byte layout (default: mipi)\n"
		"  --black-level N    10-bit black pedestal to subtract (default: 64)\n"
		"  --wb R,G,B         Static white-balance gains (default: 1.0,1.0,1.0)\n"
		"  --gray-world       Estimate simple mean-based gray-world WB gains\n"
		"  --gain F           Linear exposure multiplier (default: 1.0)\n"
		"  --auto-stretch     Scale linear luminance so 99.5th percentile maps to 0.95\n"
		"  --tone MODE        Tone curve: srgb (default), gamma, linear\n"
		"  --gamma G          Gamma exponent when --tone gamma (default: 2.2)\n"
		"  --scale K          Integer box-filter downscale factor for output PNG (default: 1)\n"
		"  --rgb              Emit 8-bit RGB24 PNG even for monochrome Y10/Y10P\n",
		prog);
}

static bool parse_format(const char *s, struct options *opt)
{
	/* Trim trailing spaces (e.g. "Y10 ") */
	char buf[16];
	size_t n = strlen(s);

	while (n > 0 && isspace((unsigned char)s[n - 1]))
		n--;
	if (n == 0 || n >= sizeof(buf))
		return false;
	memcpy(buf, s, n);
	buf[n] = '\0';

	if (strcmp(buf, "BA10") == 0 || strcasecmp(buf, "SGRBG10") == 0) {
		opt->fmt = FMT_BA10;
		opt->fmt_name = "BA10";
		opt->bayer = BAYER_GRBG;
		opt->packed = false;
	} else if (strcmp(buf, "RG10") == 0 || strcasecmp(buf, "SRGGB10") == 0) {
		opt->fmt = FMT_RG10;
		opt->fmt_name = "RG10";
		opt->bayer = BAYER_RGGB;
		opt->packed = false;
	} else if (strcmp(buf, "GB10") == 0 || strcasecmp(buf, "SGBRG10") == 0) {
		opt->fmt = FMT_GB10;
		opt->fmt_name = "GB10";
		opt->bayer = BAYER_GBRG;
		opt->packed = false;
	} else if (strcmp(buf, "BG10") == 0 || strcasecmp(buf, "SBGGR10") == 0) {
		opt->fmt = FMT_BG10;
		opt->fmt_name = "BG10";
		opt->bayer = BAYER_BGGR;
		opt->packed = false;
	} else if (strcasecmp(buf, "Y10") == 0) {
		opt->fmt = FMT_Y10;
		opt->fmt_name = "Y10";
		opt->bayer = BAYER_MONO;
		opt->packed = false;
	} else if (strcmp(buf, "pRAA") == 0 || strcasecmp(buf, "SRGGB10P") == 0) {
		opt->fmt = FMT_PRAA;
		opt->fmt_name = "pRAA";
		opt->bayer = BAYER_RGGB;
		opt->packed = true;
	} else if (strcmp(buf, "pGAA") == 0 || strcasecmp(buf, "SGRBG10P") == 0) {
		opt->fmt = FMT_PGAA;
		opt->fmt_name = "pGAA";
		opt->bayer = BAYER_GRBG;
		opt->packed = true;
	} else if (strcmp(buf, "pgAA") == 0 || strcasecmp(buf, "SGBRG10P") == 0) {
		opt->fmt = FMT_P_GBAA;
		opt->fmt_name = "pgAA";
		opt->bayer = BAYER_GBRG;
		opt->packed = true;
	} else if (strcmp(buf, "pBAA") == 0 || strcasecmp(buf, "SBGGR10P") == 0) {
		opt->fmt = FMT_PBAA;
		opt->fmt_name = "pBAA";
		opt->bayer = BAYER_BGGR;
		opt->packed = true;
	} else if (strcasecmp(buf, "Y10P") == 0) {
		opt->fmt = FMT_Y10P;
		opt->fmt_name = "Y10P";
		opt->bayer = BAYER_MONO;
		opt->packed = true;
	} else {
		return false;
	}
	return true;
}

static inline uint32_t align_up(uint32_t v, uint32_t a)
{
	return (v + a - 1U) & ~(a - 1U);
}

static inline uint16_t read_u16_le(const uint8_t *p)
{
	return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

/*
 * Return Bayer site class at (x, y):
 *   0 = R
 *   1 = Gr (green on R row: horizontal neighbors are R, vertical are B)
 *   2 = Gb (green on B row: horizontal neighbors are B, vertical are R)
 *   3 = B
 */
static inline int bayer_site(enum bayer_order order, uint32_t x, uint32_t y)
{
	static const int lut[5][4] = {
		/* index = ((y & 1) << 1) | (x & 1) */
		[BAYER_MONO] = { 1, 1, 1, 1 },
		[BAYER_GRBG] = { 1, 0, 3, 2 }, /* row0: Gr R ; row1: B Gb */
		[BAYER_RGGB] = { 0, 1, 2, 3 }, /* row0: R Gr ; row1: Gb B */
		[BAYER_GBRG] = { 2, 3, 0, 1 }, /* row0: Gb B ; row1: R Gr */
		[BAYER_BGGR] = { 3, 2, 1, 0 }, /* row0: B Gb ; row1: Gr R */
	};
	return lut[order][((y & 1U) << 1) | (x & 1U)];
}

static uint32_t hist_percentile(const uint64_t *hist, uint32_t bins,
				uint64_t total, double pct)
{
	uint64_t target = (uint64_t)((pct / 100.0) * (double)total);
	uint64_t acc = 0;

	if (target >= total && total > 0)
		target = total - 1;
	for (uint32_t i = 0; i < bins; i++) {
		acc += hist[i];
		if (acc > target)
			return i;
	}
	return bins - 1;
}

static inline float tone_map(float x, enum tone_mode mode, double gamma)
{
	if (x <= 0.0f)
		return 0.0f;
	if (x >= 1.0f)
		return 1.0f;
	if (mode == TONE_LINEAR)
		return x;
	if (mode == TONE_GAMMA)
		return (float)pow((double)x, 1.0 / gamma);
	/* IEC 61966-2-1 sRGB transfer function */
	if (x <= 0.0031308f)
		return 12.92f * x;
	return (float)(1.055 * pow((double)x, 1.0 / 2.4) - 0.055);
}

static inline uint8_t f32_to_u8(float v)
{
	int iv = (int)lroundf(v * 255.0f);

	if (iv < 0)
		return 0;
	if (iv > 255)
		return 255;
	return (uint8_t)iv;
}

static void write_be32(uint8_t *dst, uint32_t v)
{
	dst[0] = (uint8_t)((v >> 24) & 0xffU);
	dst[1] = (uint8_t)((v >> 16) & 0xffU);
	dst[2] = (uint8_t)((v >> 8) & 0xffU);
	dst[3] = (uint8_t)(v & 0xffU);
}

static int write_png_chunk(FILE *fp, const char type[4],
			   const uint8_t *data, uint32_t len)
{
	uint8_t hdr[8];
	uint8_t crc_buf[4];
	uLong crc;

	write_be32(hdr, len);
	memcpy(hdr + 4, type, 4);
	if (fwrite(hdr, 1, 8, fp) != 8)
		return -1;
	if (len > 0 && fwrite(data, 1, len, fp) != len)
		return -1;

	crc = crc32(0L, Z_NULL, 0);
	crc = crc32(crc, (const Bytef *)type, 4);
	if (len > 0)
		crc = crc32(crc, data, len);
	write_be32(crc_buf, (uint32_t)crc);
	if (fwrite(crc_buf, 1, 4, fp) != 4)
		return -1;
	return 0;
}

/* Write 8-bit PNG (channels=3 -> RGB24 color type 2; channels=1 -> Gray color type 0) */
static int write_png(const char *path, const uint8_t *img,
		     uint32_t width, uint32_t height, uint32_t channels,
		     size_t *out_bytes)
{
	static const uint8_t png_sig[8] = {
		0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'
	};
	size_t row_bytes = (size_t)width * channels;
	size_t raw_size = (size_t)height * (row_bytes + 1);
	uint8_t *filtered = malloc(raw_size);
	uLongf comp_bound = compressBound((uLong)raw_size);
	uint8_t *comp = malloc(comp_bound);
	uint8_t ihdr[13];
	FILE *fp = NULL;
	int ret = -1;

	if (!filtered || !comp) {
		fprintf(stderr, "error: out of memory encoding PNG\n");
		goto out;
	}

	/* Apply PNG Sub filter (type 1) per scanline for compact lossless output */
	for (uint32_t y = 0; y < height; y++) {
		const uint8_t *src = img + (size_t)y * row_bytes;
		uint8_t *dst = filtered + (size_t)y * (row_bytes + 1);

		dst[0] = 1; /* Sub filter */
		for (size_t i = 0; i < row_bytes; i++) {
			uint8_t left = (i >= channels) ? src[i - channels] : 0;

			dst[1 + i] = (uint8_t)(src[i] - left);
		}
	}

	if (compress2(comp, &comp_bound, filtered, (uLong)raw_size,
		      Z_DEFAULT_COMPRESSION) != Z_OK) {
		fprintf(stderr, "error: zlib compress2 failed\n");
		goto out;
	}

	fp = fopen(path, "wb");
	if (!fp) {
		fprintf(stderr, "error: cannot open '%s' for writing: %s\n",
			path, strerror(errno));
		goto out;
	}

	if (fwrite(png_sig, 1, 8, fp) != 8)
		goto out;

	write_be32(ihdr + 0, width);
	write_be32(ihdr + 4, height);
	ihdr[8] = 8; /* bit depth */
	ihdr[9] = (channels == 3) ? 2 : 0; /* 2=RGB, 0=Grayscale */
	ihdr[10] = 0; /* deflate */
	ihdr[11] = 0; /* adaptive filtering */
	ihdr[12] = 0; /* non-interlaced */

	if (write_png_chunk(fp, "IHDR", ihdr, 13) != 0)
		goto out;
	if (write_png_chunk(fp, "IDAT", comp, (uint32_t)comp_bound) != 0)
		goto out;
	if (write_png_chunk(fp, "IEND", NULL, 0) != 0)
		goto out;

	if (fflush(fp) != 0)
		goto out;

	if (out_bytes) {
		long pos = ftell(fp);

		*out_bytes = (pos > 0) ? (size_t)pos : 0;
	}
	ret = 0;

out:
	if (fp)
		fclose(fp);
	free(comp);
	free(filtered);
	return ret;
}

static void print_u8_channel_stats(const char *label, const uint64_t hist[256],
				   uint64_t total, uint64_t sum, uint64_t nz)
{
	uint32_t vmin = 255, vmax = 0;

	for (uint32_t i = 0; i < 256; i++) {
		if (hist[i] > 0) {
			if (i < vmin)
				vmin = i;
			if (i > vmax)
				vmax = i;
		}
	}
	printf("%s: min=%u max=%u spread=%u mean=%.2f p05=%u p50=%u p95=%u p99=%u nz=%.2f%%\n",
	       label, vmin, vmax, (vmax >= vmin) ? (vmax - vmin) : 0U,
	       total ? ((double)sum / (double)total) : 0.0,
	       hist_percentile(hist, 256, total, 5.0),
	       hist_percentile(hist, 256, total, 50.0),
	       hist_percentile(hist, 256, total, 95.0),
	       hist_percentile(hist, 256, total, 99.0),
	       total ? (100.0 * (double)nz / (double)total) : 0.0);
}

int main(int argc, char **argv)
{
	struct options opt = {
		.shift = -1,
		.black_level = 64,
		.wb = { 1.0, 1.0, 1.0 },
		.gain = 1.0,
		.stretch_pct = 99.5,
		.tone = TONE_SRGB,
		.gamma = 2.2,
		.scale = 1,
	};
	bool has_fmt = false;

	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "-i") == 0 && i + 1 < argc) {
			opt.input_path = argv[++i];
		} else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
			opt.output_path = argv[++i];
		} else if (strcmp(argv[i], "-w") == 0 && i + 1 < argc) {
			opt.width = (uint32_t)strtoul(argv[++i], NULL, 10);
		} else if (strcmp(argv[i], "-h") == 0 && i + 1 < argc) {
			opt.height = (uint32_t)strtoul(argv[++i], NULL, 10);
		} else if (strcmp(argv[i], "-f") == 0 && i + 1 < argc) {
			has_fmt = parse_format(argv[++i], &opt);
			if (!has_fmt) {
				fprintf(stderr, "error: unsupported format '%s'\n", argv[i]);
				return 1;
			}
		} else if (strcmp(argv[i], "--stride") == 0 && i + 1 < argc) {
			opt.stride = (uint32_t)strtoul(argv[++i], NULL, 10);
		} else if (strcmp(argv[i], "--frame") == 0 && i + 1 < argc) {
			opt.frame = (uint32_t)strtoul(argv[++i], NULL, 10);
		} else if (strcmp(argv[i], "--shift") == 0 && i + 1 < argc) {
			const char *v = argv[++i];

			if (strcmp(v, "auto") == 0) {
				opt.shift = -1;
			} else {
				opt.shift = (int)strtol(v, NULL, 10);
				if (opt.shift < 0 || opt.shift > 6) {
					fprintf(stderr, "error: --shift must be auto or 0..6\n");
					return 1;
				}
			}
		} else if (strcmp(argv[i], "--pack") == 0 && i + 1 < argc) {
			const char *v = argv[++i];

			if (strcmp(v, "mipi") == 0) {
				opt.pack_mode = PACK_MIPI;
			} else if (strcmp(v, "mtk") == 0) {
				opt.pack_mode = PACK_MTK;
			} else {
				fprintf(stderr, "error: --pack must be mipi or mtk\n");
				return 1;
			}
		} else if (strcmp(argv[i], "--black-level") == 0 && i + 1 < argc) {
			opt.black_level = (int)strtol(argv[++i], NULL, 10);
			if (opt.black_level < 0 || opt.black_level > 511) {
				fprintf(stderr, "error: --black-level must be 0..511\n");
				return 1;
			}
		} else if (strcmp(argv[i], "--wb") == 0 && i + 1 < argc) {
			if (sscanf(argv[++i], "%lf,%lf,%lf",
				   &opt.wb[0], &opt.wb[1], &opt.wb[2]) != 3) {
				fprintf(stderr, "error: --wb expects R,G,B floats\n");
				return 1;
			}
		} else if (strcmp(argv[i], "--gray-world") == 0) {
			opt.gray_world = true;
		} else if (strcmp(argv[i], "--gain") == 0 && i + 1 < argc) {
			opt.gain = strtod(argv[++i], NULL);
			if (opt.gain <= 0.0) {
				fprintf(stderr, "error: --gain must be > 0\n");
				return 1;
			}
		} else if (strcmp(argv[i], "--auto-stretch") == 0) {
			opt.auto_stretch = true;
		} else if (strcmp(argv[i], "--tone") == 0 && i + 1 < argc) {
			const char *v = argv[++i];

			if (strcmp(v, "srgb") == 0) {
				opt.tone = TONE_SRGB;
			} else if (strcmp(v, "gamma") == 0) {
				opt.tone = TONE_GAMMA;
			} else if (strcmp(v, "linear") == 0) {
				opt.tone = TONE_LINEAR;
			} else {
				fprintf(stderr, "error: --tone must be srgb, gamma, or linear\n");
				return 1;
			}
		} else if (strcmp(argv[i], "--gamma") == 0 && i + 1 < argc) {
			opt.gamma = strtod(argv[++i], NULL);
			if (opt.gamma <= 0.0) {
				fprintf(stderr, "error: --gamma must be > 0\n");
				return 1;
			}
		} else if (strcmp(argv[i], "--scale") == 0 && i + 1 < argc) {
			opt.scale = (uint32_t)strtoul(argv[++i], NULL, 10);
			if (opt.scale < 1) {
				fprintf(stderr, "error: --scale must be >= 1\n");
				return 1;
			}
		} else if (strcmp(argv[i], "--rgb") == 0) {
			opt.force_rgb = true;
		} else if (strcmp(argv[i], "--stats-only") == 0) {
			opt.stats_only = true;
		} else if (strcmp(argv[i], "--help") == 0) {
			usage(argv[0]);
			return 0;
		} else {
			fprintf(stderr, "error: unknown option '%s'\n", argv[i]);
			usage(argv[0]);
			return 1;
		}
	}

	if (!opt.input_path || !has_fmt || opt.width < 2 || opt.height < 2) {
		usage(argv[0]);
		return 1;
	}
	if (!opt.stats_only && !opt.output_path) {
		fprintf(stderr, "error: specify -o OUTPUT.png or --stats-only\n");
		return 1;
	}

	uint32_t min_bpl = opt.packed ?
		((opt.width * 10U + 7U) / 8U) : (opt.width * 2U);
	if (opt.stride == 0)
		opt.stride = align_up(min_bpl, 16U);
	if (opt.stride < min_bpl) {
		fprintf(stderr, "error: stride %u < minimum bytes/line %u\n",
			opt.stride, min_bpl);
		return 1;
	}

	size_t frame_bytes = (size_t)opt.stride * opt.height;
	uint8_t *raw_buf = malloc(frame_bytes);
	if (!raw_buf) {
		fprintf(stderr, "error: failed to allocate %zu bytes\n", frame_bytes);
		return 1;
	}

	FILE *fp = fopen(opt.input_path, "rb");
	if (!fp) {
		fprintf(stderr, "error: cannot open '%s': %s\n",
			opt.input_path, strerror(errno));
		free(raw_buf);
		return 1;
	}
	if (opt.frame > 0) {
		if (fseeko(fp, (off_t)opt.frame * (off_t)frame_bytes, SEEK_SET) != 0) {
			fprintf(stderr, "error: failed to seek to frame %u\n", opt.frame);
			fclose(fp);
			free(raw_buf);
			return 1;
		}
	}
	size_t nread = fread(raw_buf, 1, frame_bytes, fp);
	fclose(fp);
	if (nread != frame_bytes) {
		fprintf(stderr, "error: short read on frame %u: got %zu of %zu bytes\n",
			opt.frame, nread, frame_bytes);
		free(raw_buf);
		return 1;
	}

	/* Auto-detect right shift for unpacked 16-bit container */
	int shift = opt.shift;
	if (opt.packed) {
		shift = 0;
	} else if (shift < 0) {
		uint16_t or_all = 0;

		for (uint32_t y = 0; y < opt.height; y++) {
			const uint8_t *row = raw_buf + (size_t)y * opt.stride;

			for (uint32_t x = 0; x < opt.width; x++)
				or_all |= read_u16_le(row + (size_t)x * 2U);
		}
		if (or_all > 0x03ffU && (or_all & 0x000fU) == 0)
			shift = 4;
		else
			shift = 0;
	}

	uint64_t npix = (uint64_t)opt.width * opt.height;
	uint16_t *plane = malloc((size_t)npix * sizeof(uint16_t));
	if (!plane) {
		fprintf(stderr, "error: failed to allocate pixel plane\n");
		free(raw_buf);
		return 1;
	}

	/* Unpack to 10-bit [0..1023] and collect raw statistics */
	uint64_t raw_hist[1024] = { 0 };
	uint64_t raw_nz = 0;
	uint64_t raw_sum = 0;
	uint64_t raw_u16_sum = 0;
	uint32_t raw_min = 1023, raw_max = 0;
	uint64_t site_sum[4] = { 0 };
	uint64_t site_cnt[4] = { 0 };

	for (uint32_t y = 0; y < opt.height; y++) {
		const uint8_t *row = raw_buf + (size_t)y * opt.stride;
		uint16_t *dst = plane + (size_t)y * opt.width;

		if (!opt.packed) {
			for (uint32_t x = 0; x < opt.width; x++) {
				uint16_t u16 = read_u16_le(row + (size_t)x * 2U);
				uint16_t v = (uint16_t)(u16 >> shift);

				if (v > 1023U)
					v = 1023U;
				dst[x] = v;
				raw_u16_sum += u16;
			}
		} else if (opt.pack_mode == PACK_MIPI) {
			for (uint32_t x = 0; x < opt.width; x += 4) {
				const uint8_t *g = row + ((size_t)x / 4U) * 5U;
				uint8_t lsbs = g[4];

				for (uint32_t k = 0; k < 4 && (x + k) < opt.width; k++) {
					uint16_t v = ((uint16_t)g[k] << 2) |
						     ((lsbs >> (k * 2U)) & 0x3U);
					dst[x + k] = v;
					raw_u16_sum += v;
				}
			}
		} else {
			for (uint32_t x = 0; x < opt.width; x += 4) {
				const uint8_t *g = row + ((size_t)x / 4U) * 5U;
				uint64_t w40 = (uint64_t)g[0] |
					       ((uint64_t)g[1] << 8) |
					       ((uint64_t)g[2] << 16) |
					       ((uint64_t)g[3] << 24) |
					       ((uint64_t)g[4] << 32);

				for (uint32_t k = 0; k < 4 && (x + k) < opt.width; k++) {
					uint16_t v = (uint16_t)((w40 >> (k * 10U)) & 0x3ffU);
					dst[x + k] = v;
					raw_u16_sum += v;
				}
			}
		}

		for (uint32_t x = 0; x < opt.width; x++) {
			uint16_t v = dst[x];

			raw_hist[v]++;
			raw_sum += v;
			if (v > 0)
				raw_nz++;
			if (v < raw_min)
				raw_min = v;
			if (v > raw_max)
				raw_max = v;
			if (opt.bayer != BAYER_MONO) {
				int s = bayer_site(opt.bayer, x, y);

				site_sum[s] += v;
				site_cnt[s]++;
			}
		}
	}
	free(raw_buf);

	/* Optional simple gray-world WB estimated from black-subtracted Bayer site means */
	double wb[3] = { opt.wb[0], opt.wb[1], opt.wb[2] };
	if (opt.gray_world && opt.bayer != BAYER_MONO) {
		double mr = site_cnt[0] ? ((double)site_sum[0] / (double)site_cnt[0] - opt.black_level) : 0.0;
		double mgr = site_cnt[1] ? ((double)site_sum[1] / (double)site_cnt[1] - opt.black_level) : 0.0;
		double mgb = site_cnt[2] ? ((double)site_sum[2] / (double)site_cnt[2] - opt.black_level) : 0.0;
		double mb = site_cnt[3] ? ((double)site_sum[3] / (double)site_cnt[3] - opt.black_level) : 0.0;
		double mg = 0.5 * (mgr + mgb);

		if (mr > 0.2 && mg > 0.2 && mb > 0.2) {
			wb[0] = mg / mr;
			wb[1] = 1.0;
			wb[2] = mg / mb;
			for (int c = 0; c < 3; c++) {
				if (wb[c] < 0.5)
					wb[c] = 0.5;
				if (wb[c] > 4.0)
					wb[c] = 4.0;
			}
		}
	}

	/* Black-level subtract and normalize to linear float [0.0, 1.0] */
	float inv_range = 1.0f / (float)(1023 - opt.black_level);
	float *lin = malloc((size_t)npix * sizeof(float));
	if (!lin) {
		fprintf(stderr, "error: out of memory allocating linear plane\n");
		free(plane);
		return 1;
	}
	for (uint64_t i = 0; i < npix; i++) {
		int v = (int)plane[i] - opt.black_level;

		lin[i] = (v > 0) ? ((float)v * inv_range) : 0.0f;
	}
	free(plane);

	/* Compute auto-stretch gain from black-subtracted raw 99.5th percentile if requested */
	double gain = opt.gain;
	if (opt.auto_stretch) {
		uint32_t p_raw = hist_percentile(raw_hist, 1024, npix, opt.stretch_pct);
		double p_lin = (p_raw > (uint32_t)opt.black_level) ?
			((double)(p_raw - (uint32_t)opt.black_level) * (double)inv_range) : 0.0;

		if (p_lin > 0.002) {
			gain = 0.95 / p_lin;
			if (gain < 1.0)
				gain = 1.0;
			if (gain > 64.0)
				gain = 64.0;
		}
	}

	/* Full-resolution demosaic (or mono pass-through) + tone map -> 8-bit */
	uint32_t out_ch = (opt.bayer != BAYER_MONO || opt.force_rgb) ? 3U : 1U;
	uint8_t *full_img = malloc((size_t)npix * out_ch);
	if (!full_img) {
		fprintf(stderr, "error: out of memory allocating 8-bit image\n");
		free(lin);
		return 1;
	}

	uint64_t ch_hist[3][256] = { { 0 } };
	uint64_t ch_sum[3] = { 0 };
	uint64_t ch_nz[3] = { 0 };
	const uint32_t W = opt.width;
	const uint32_t H = opt.height;

	if (opt.bayer == BAYER_MONO) {
		for (uint64_t i = 0; i < npix; i++) {
			float yv = lin[i] * (float)gain;
			uint8_t u = f32_to_u8(tone_map(yv, opt.tone, opt.gamma));

			ch_hist[0][u]++;
			ch_sum[0] += u;
			if (u > 0)
				ch_nz[0]++;

			if (out_ch == 3) {
				full_img[i * 3 + 0] = u;
				full_img[i * 3 + 1] = u;
				full_img[i * 3 + 2] = u;
			} else {
				full_img[i] = u;
			}
		}
	} else {
		for (uint32_t y = 0; y < H; y++) {
			uint32_t ym = (y > 0) ? (y - 1) : 0;
			uint32_t yp = (y + 1 < H) ? (y + 1) : (H - 1);
			const float *row_m = lin + (size_t)ym * W;
			const float *row_c = lin + (size_t)y * W;
			const float *row_p = lin + (size_t)yp * W;
			uint8_t *dst = full_img + (size_t)y * W * 3U;

			for (uint32_t x = 0; x < W; x++) {
				uint32_t xm = (x > 0) ? (x - 1) : 0;
				uint32_t xp = (x + 1 < W) ? (x + 1) : (W - 1);
				int site = bayer_site(opt.bayer, x, y);
				float r, g, b;

				switch (site) {
				case 0: /* R */
					r = row_c[x];
					g = 0.25f * (row_c[xm] + row_c[xp] +
						     row_m[x] + row_p[x]);
					b = 0.25f * (row_m[xm] + row_m[xp] +
						     row_p[xm] + row_p[xp]);
					break;
				case 1: /* Gr: horizontal R, vertical B */
					g = row_c[x];
					r = 0.5f * (row_c[xm] + row_c[xp]);
					b = 0.5f * (row_m[x] + row_p[x]);
					break;
				case 2: /* Gb: horizontal B, vertical R */
					g = row_c[x];
					b = 0.5f * (row_c[xm] + row_c[xp]);
					r = 0.5f * (row_m[x] + row_p[x]);
					break;
				default: /* B */
					b = row_c[x];
					g = 0.25f * (row_c[xm] + row_c[xp] +
						     row_m[x] + row_p[x]);
					r = 0.25f * (row_m[xm] + row_m[xp] +
						     row_p[xm] + row_p[xp]);
					break;
				}

				r *= (float)(wb[0] * gain);
				g *= (float)(wb[1] * gain);
				b *= (float)(wb[2] * gain);

				uint8_t ru = f32_to_u8(tone_map(r, opt.tone, opt.gamma));
				uint8_t gu = f32_to_u8(tone_map(g, opt.tone, opt.gamma));
				uint8_t bu = f32_to_u8(tone_map(b, opt.tone, opt.gamma));

				dst[x * 3 + 0] = ru;
				dst[x * 3 + 1] = gu;
				dst[x * 3 + 2] = bu;

				ch_hist[0][ru]++;
				ch_hist[1][gu]++;
				ch_hist[2][bu]++;
				ch_sum[0] += ru;
				ch_sum[1] += gu;
				ch_sum[2] += bu;
				if (ru > 0)
					ch_nz[0]++;
				if (gu > 0)
					ch_nz[1]++;
				if (bu > 0)
					ch_nz[2]++;
			}
		}
	}
	free(lin);

	/* Print grep-able statistics */
	printf("input=%s fmt=%s sensor_dims=%ux%u stride=%u frame=%u shift=%d\n",
	       opt.input_path, opt.fmt_name, W, H, opt.stride, opt.frame, shift);
	printf("raw10: nz_pixels=%llu/%llu (%.2f%%) min=%u max=%u spread=%u mean=%.2f u16_mean=%.2f p01=%u p50=%u p99=%u\n",
	       (unsigned long long)raw_nz, (unsigned long long)npix,
	       100.0 * (double)raw_nz / (double)npix,
	       raw_min, raw_max, raw_max - raw_min,
	       (double)raw_sum / (double)npix,
	       (double)raw_u16_sum / (double)npix,
	       hist_percentile(raw_hist, 1024, npix, 1.0),
	       hist_percentile(raw_hist, 1024, npix, 50.0),
	       hist_percentile(raw_hist, 1024, npix, 99.0));
	if (opt.bayer != BAYER_MONO) {
		printf("raw10_bayer_mean: R=%.2f Gr=%.2f Gb=%.2f B=%.2f\n",
		       site_cnt[0] ? (double)site_sum[0] / (double)site_cnt[0] : 0.0,
		       site_cnt[1] ? (double)site_sum[1] / (double)site_cnt[1] : 0.0,
		       site_cnt[2] ? (double)site_sum[2] / (double)site_cnt[2] : 0.0,
		       site_cnt[3] ? (double)site_sum[3] / (double)site_cnt[3] : 0.0);
	}
	printf("processing: black_level=%d wb=%.3f,%.3f,%.3f gain=%.3f tone=%s\n",
	       opt.black_level, wb[0], wb[1], wb[2], gain,
	       opt.tone == TONE_SRGB ? "srgb" :
	       (opt.tone == TONE_GAMMA ? "gamma" : "linear"));

	if (opt.bayer == BAYER_MONO) {
		print_u8_channel_stats("mono8_Y", ch_hist[0], npix, ch_sum[0], ch_nz[0]);
	} else {
		print_u8_channel_stats("rgb8_R", ch_hist[0], npix, ch_sum[0], ch_nz[0]);
		print_u8_channel_stats("rgb8_G", ch_hist[1], npix, ch_sum[1], ch_nz[1]);
		print_u8_channel_stats("rgb8_B", ch_hist[2], npix, ch_sum[2], ch_nz[2]);
	}

	int rc = 0;
	if (!opt.stats_only) {
		uint32_t out_w = W / opt.scale;
		uint32_t out_h = H / opt.scale;
		uint8_t *out_img = full_img;
		uint8_t *scaled = NULL;
		size_t png_bytes = 0;

		if (out_w < 1 || out_h < 1) {
			fprintf(stderr, "error: --scale %u too large for %ux%u\n",
				opt.scale, W, H);
			free(full_img);
			return 1;
		}
		if (opt.scale > 1) {
			uint32_t k = opt.scale;
			uint32_t area = k * k;

			scaled = malloc((size_t)out_w * out_h * out_ch);
			if (!scaled) {
				fprintf(stderr, "error: out of memory scaling image\n");
				free(full_img);
				return 1;
			}
			for (uint32_t oy = 0; oy < out_h; oy++) {
				for (uint32_t ox = 0; ox < out_w; ox++) {
					uint32_t acc[3] = { 0, 0, 0 };

					for (uint32_t dy = 0; dy < k; dy++) {
						const uint8_t *srow = full_img +
							((size_t)(oy * k + dy) * W + ox * k) * out_ch;

						for (uint32_t dx = 0; dx < k; dx++) {
							for (uint32_t c = 0; c < out_ch; c++)
								acc[c] += srow[dx * out_ch + c];
						}
					}
					uint8_t *dp = scaled + ((size_t)oy * out_w + ox) * out_ch;

					for (uint32_t c = 0; c < out_ch; c++)
						dp[c] = (uint8_t)((acc[c] + area / 2U) / area);
				}
			}
			out_img = scaled;
		}

		rc = write_png(opt.output_path, out_img, out_w, out_h, out_ch, &png_bytes);
		if (rc == 0) {
			printf("output=%s out_dims=%ux%u scale=%u color_type=%s bytes=%zu\n",
			       opt.output_path, out_w, out_h, opt.scale,
			       out_ch == 3 ? "RGB8" : "GRAY8", png_bytes);
		}
		free(scaled);
	}

	free(full_img);
	return rc ? 1 : 0;
}
