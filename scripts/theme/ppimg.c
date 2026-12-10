/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu, build tool only (never shipped): a PNG into the menu's picture file (src/features/gfx.h,
 * PPIMGZ1): 8-byte magic, u32 width, u32 height, u32 compressed bytes, then one LZ4 block (LZ4 HC,
 * level 12) of the pixels as premultiplied 0xAARRGGBB, little-endian.
 *
 *   ppimg IN.png OUT.ppz MAXW MAXH AMUL [PREVIEW.png]
 *
 * The picture is fitted inside MAXW x MAXH with its shape kept (larger or smaller): an area average
 * of the source pixels a target pixel covers going down, bilinear going up, both in premultiplied
 * space and in integer maths only, so the bytes are the same on any machine. Every alpha is then
 * multiplied by AMUL/255 (Art Book Next's systemArtColor ffffffdd: 221). PREVIEW, if given, is the
 * result as a straight-alpha PNG, to look at. Needs libpng and liblz4 (Homebrew on the Mac). */
#include <lz4hc.h>
#include <png.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t div255(uint32_t t) { return (t + 128 + ((t + 128) >> 8)) >> 8; }

static int write_preview(const char *path, const uint32_t *px, int w, int h)
{
	png_image im;
	memset(&im, 0, sizeof im);
	im.version = PNG_IMAGE_VERSION;
	im.width = (png_uint_32)w;
	im.height = (png_uint_32)h;
	im.format = PNG_FORMAT_RGBA;
	uint8_t *b = malloc((size_t)w * h * 4);
	if (!b) return -1;
	for (int i = 0; i < w * h; i++) {
		uint32_t p = px[i], a = p >> 24;
		b[4 * i + 0] = (uint8_t)(a ? ((p >> 16) & 255) * 255 / a : 0);
		b[4 * i + 1] = (uint8_t)(a ? ((p >> 8) & 255) * 255 / a : 0);
		b[4 * i + 2] = (uint8_t)(a ? (p & 255) * 255 / a : 0);
		b[4 * i + 3] = (uint8_t)a;
	}
	int ok = png_image_write_to_file(&im, path, 0, b, 0, NULL);
	free(b);
	return ok ? 0 : -1;
}

int main(int argc, char **argv)
{
	if (argc != 6 && argc != 7) {
		fprintf(stderr, "usage: ppimg IN.png OUT.ppz MAXW MAXH AMUL [PREVIEW.png]\n");
		return 2;
	}
	png_image im;
	memset(&im, 0, sizeof im);
	im.version = PNG_IMAGE_VERSION;
	if (!png_image_begin_read_from_file(&im, argv[1])) { fprintf(stderr, "%s: %s\n", argv[1], im.message); return 1; }
	im.format = PNG_FORMAT_RGBA;
	if (im.width < 1 || im.height < 1 || im.width > 8192 || im.height > 8192) { fprintf(stderr, "%s: size\n", argv[1]); return 1; }
	uint8_t *src = malloc(PNG_IMAGE_SIZE(im));
	if (!src || !png_image_finish_read(&im, NULL, src, 0, NULL)) { fprintf(stderr, "%s: %s\n", argv[1], im.message); return 1; }
	const int sw = (int)im.width, sh = (int)im.height, mw = atoi(argv[3]), mh = atoi(argv[4]), amul = atoi(argv[5]);
	if (mw < 1 || mh < 1 || mw > 4096 || mh > 4096 || amul < 0 || amul > 255) { fprintf(stderr, "bad arguments\n"); return 2; }
	/* The fit: the smaller of the two ratios, rounded to the nearest pixel (integer maths). */
	int dw, dh;
	if ((long long)mw * sh <= (long long)mh * sw) {
		dw = mw;
		dh = (int)(((long long)sh * mw * 2 + sw) / (2LL * sw));
	} else {
		dh = mh;
		dw = (int)(((long long)sw * mh * 2 + sh) / (2LL * sh));
	}
	if (dw < 1) dw = 1;
	if (dh < 1) dh = 1;
	/* Premultiplied source, 8-bit channels. */
	uint32_t *pm = malloc((size_t)sw * sh * 4);
	uint32_t *out = malloc((size_t)dw * dh * 4);
	if (!pm || !out) return 1;
	for (int i = 0; i < sw * sh; i++) {
		const uint8_t *p = src + (size_t)i * 4;
		uint32_t a = p[3];
		pm[i] = a << 24 | div255(p[0] * a) << 16 | div255(p[1] * a) << 8 | div255(p[2] * a);
	}
	const int up = dw > sw || dh > sh;
	for (int y = 0; y < dh; y++) {
		for (int x = 0; x < dw; x++) {
			uint32_t c[4] = { 0, 0, 0, 0 };
			if (!up) { /* area average of the source box under this pixel */
				int x0 = (int)((long long)x * sw / dw), x1 = (int)((long long)(x + 1) * sw / dw);
				int y0 = (int)((long long)y * sh / dh), y1 = (int)((long long)(y + 1) * sh / dh);
				if (x1 <= x0) x1 = x0 + 1;
				if (y1 <= y0) y1 = y0 + 1;
				uint64_t s[4] = { 0, 0, 0, 0 }, n = (uint64_t)(x1 - x0) * (uint64_t)(y1 - y0);
				for (int yy = y0; yy < y1; yy++)
					for (int xx = x0; xx < x1; xx++)
						for (int k = 0; k < 4; k++) s[k] += (pm[(size_t)yy * sw + xx] >> (8 * k)) & 255;
				for (int k = 0; k < 4; k++) c[k] = (uint32_t)((s[k] + n / 2) / n);
			} else { /* bilinear, pixel centres, 16.16 fixed point */
				int64_t fx = ((int64_t)(2 * x + 1) * sw * 65536) / (2LL * dw) - 32768;
				int64_t fy = ((int64_t)(2 * y + 1) * sh * 65536) / (2LL * dh) - 32768;
				if (fx < 0) fx = 0;
				if (fy < 0) fy = 0;
				int ix = (int)(fx >> 16), iy = (int)(fy >> 16);
				uint32_t wx = (uint32_t)(fx & 65535), wy = (uint32_t)(fy & 65535);
				int ix1 = ix + 1 < sw ? ix + 1 : sw - 1, iy1 = iy + 1 < sh ? iy + 1 : sh - 1;
				if (ix >= sw) ix = ix1 = sw - 1;
				if (iy >= sh) iy = iy1 = sh - 1;
				const uint32_t p00 = pm[(size_t)iy * sw + ix], p10 = pm[(size_t)iy * sw + ix1];
				const uint32_t p01 = pm[(size_t)iy1 * sw + ix], p11 = pm[(size_t)iy1 * sw + ix1];
				for (int k = 0; k < 4; k++) {
					uint64_t a0 = (p00 >> (8 * k)) & 255, a1 = (p10 >> (8 * k)) & 255;
					uint64_t b0 = (p01 >> (8 * k)) & 255, b1 = (p11 >> (8 * k)) & 255;
					uint64_t top = a0 * (65536 - wx) + a1 * wx, bot = b0 * (65536 - wx) + b1 * wx;
					uint64_t v = top * (65536 - wy) + bot * wy;
					c[k] = (uint32_t)((v + (1ULL << 31)) >> 32);
				}
			}
			for (int k = 0; k < 4; k++) c[k] = div255(c[k] * (uint32_t)amul);
			for (int k = 0; k < 3; k++)
				if (c[k] > c[3]) c[k] = c[3];
			out[(size_t)y * dw + x] = c[3] << 24 | c[2] << 16 | c[1] << 8 | c[0];
		}
	}
	const int n = dw * dh * 4, bound = LZ4_compressBound(n);
	char *z = malloc((size_t)bound);
	if (!z) return 1;
	int zn = LZ4_compress_HC((const char *)out, z, n, bound, 12);
	if (zn <= 0) { fprintf(stderr, "lz4\n"); return 1; }
	FILE *f = fopen(argv[2], "wb");
	if (!f) { perror(argv[2]); return 1; }
	uint32_t hdr[3] = { (uint32_t)dw, (uint32_t)dh, (uint32_t)zn };
	if (fwrite("PPIMGZ1\0", 1, 8, f) != 8 || fwrite(hdr, 4, 3, f) != 3 || fwrite(z, 1, (size_t)zn, f) != (size_t)zn || fclose(f)) {
		perror(argv[2]);
		return 1;
	}
	if (argc == 7 && write_preview(argv[6], out, dw, dh)) { fprintf(stderr, "%s: preview\n", argv[6]); return 1; }
	printf("%s %dx%d -> %dx%d, %d bytes\n", argv[1], sw, sh, dw, dh, zn + 20);
	return 0;
}
