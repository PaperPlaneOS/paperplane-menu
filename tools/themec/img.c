/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane theme converter: pictures (tc_img.h). The scaling is the integer maths the menu's earlier build tool
 * used, so a picture comes out the same at the same size. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lz4hc.h"
#include "tc_img.h"
#include "tc_vendor.h"

static uint32_t div255(uint32_t t) { return (t + 128 + ((t + 128) >> 8)) >> 8; }

int tc_img_alloc(struct tc_img *img, int w, int h)
{
	img->w = w;
	img->h = h;
	img->px = calloc((size_t)w * (size_t)h, 4);
	return img->px ? 0 : -1;
}

void tc_img_free(struct tc_img *img)
{
	free(img->px);
	memset(img, 0, sizeof *img);
}

/* PNG: 1, 2, 4 or 8 bits a channel only; JPEG: baseline or extended sequential only (not progressive). 0, or -1. */
static int kind_ok(const uint8_t *b, size_t len, char *why, size_t whylen)
{
	if (len >= 33 && !memcmp(b, "\x89PNG\r\n\x1a\n", 8) && !memcmp(b + 12, "IHDR", 4)) {
		if (b[24] > 8) {
			snprintf(why, whylen, "a %d-bit PNG (8-bit only)", b[24]);
			return -1;
		}
		return 0;
	}
	if (len >= 4 && b[0] == 0xFF && b[1] == 0xD8) {
		size_t at = 2;
		while (at + 4 <= len) {
			if (b[at] != 0xFF) break;
			uint8_t m = b[at + 1];
			if (m == 0xFF) { at++; continue; }
			if (m == 0xC2 || m == 0xC6 || m == 0xCA || m == 0xCE) {
				snprintf(why, whylen, "a progressive JPEG (baseline only)");
				return -1;
			}
			if (m == 0xC0 || m == 0xC1 || m == 0xDA) return 0;
			at += 2 + ((size_t)b[at + 2] << 8 | b[at + 3]);
		}
		return 0; /* the decoder decides */
	}
	snprintf(why, whylen, "not a PNG or JPEG");
	return -1;
}

int tc_img_decode(const uint8_t *buf, size_t len, struct tc_img *out, char *why, size_t whylen)
{
	memset(out, 0, sizeof *out);
	if (len > (16u << 20) || kind_ok(buf, len, why, whylen)) {
		if (len > (16u << 20)) snprintf(why, whylen, "over 16 MB");
		return -1;
	}
	int w, h;
	uint8_t *rgba = tc_stbi_load(buf, (int)len, &w, &h);
	if (!rgba) {
		snprintf(why, whylen, "cannot be decoded (%s)", tc_stbi_why() ? tc_stbi_why() : "?");
		return -1;
	}
	if (w < 1 || h < 1 || w > TC_IMG_MAX_SIDE || h > TC_IMG_MAX_SIDE) {
		snprintf(why, whylen, "%dx%d (at most %dx%d)", w, h, TC_IMG_MAX_SIDE, TC_IMG_MAX_SIDE);
		tc_stbi_free(rgba);
		return -1;
	}
	if (tc_img_alloc(out, w, h)) {
		snprintf(why, whylen, "no memory");
		tc_stbi_free(rgba);
		return -1;
	}
	for (size_t i = 0; i < (size_t)w * (size_t)h; i++) {
		const uint8_t *p = rgba + i * 4;
		uint32_t a = p[3];
		out->px[i] = a << 24 | div255(p[0] * a) << 16 | div255(p[1] * a) << 8 | div255(p[2] * a);
	}
	tc_stbi_free(rgba);
	return 0;
}

void tc_img_fit(int sw, int sh, int mw, int mh, int *dw, int *dh)
{
	if ((long long)mw * sh <= (long long)mh * sw) {
		*dw = mw;
		*dh = (int)(((long long)sh * mw * 2 + sw) / (2LL * sw));
	} else {
		*dh = mh;
		*dw = (int)(((long long)sw * mh * 2 + sh) / (2LL * sh));
	}
	if (*dw < 1) *dw = 1;
	if (*dh < 1) *dh = 1;
}

void tc_img_cover_rect(int w, int h, int dw, int dh, int *x, int *y, int *cw, int *ch)
{
	if ((long long)w * dh > (long long)h * dw) { /* wider than the target: the sides cut */
		*ch = h;
		*cw = (int)(((long long)h * dw * 2 + dh) / (2LL * dh));
		if (*cw < 1) *cw = 1;
		if (*cw > w) *cw = w;
	} else {
		*cw = w;
		*ch = (int)(((long long)w * dh * 2 + dw) / (2LL * dw));
		if (*ch < 1) *ch = 1;
		if (*ch > h) *ch = h;
	}
	*x = (w - *cw) / 2;
	*y = (h - *ch) / 2;
}

int tc_img_scale(const struct tc_img *src, int ox, int oy, int sw, int sh, int dw, int dh, int nearest, struct tc_img *dst)
{
	if (tc_img_alloc(dst, dw, dh)) return -1;
	const uint32_t *pm = src->px;
	const int stride = src->w;
#define SRC(xx, yy) pm[(size_t)(oy + (yy)) * stride + (size_t)(ox + (xx))]
	const int up = dw > sw || dh > sh;
	for (int y = 0; y < dh; y++) {
		for (int x = 0; x < dw; x++) {
			uint32_t c[4] = { 0, 0, 0, 0 };
			if (nearest) { /* the source pixel under this pixel's centre */
				int sx = (int)(((long long)(2 * x + 1) * sw) / (2LL * dw)), sy = (int)(((long long)(2 * y + 1) * sh) / (2LL * dh));
				uint32_t p = SRC(sx, sy);
				for (int k = 0; k < 4; k++) c[k] = (p >> (8 * k)) & 255;
			} else if (!up) { /* area average of the source box under this pixel */
				int x0 = (int)((long long)x * sw / dw), x1 = (int)((long long)(x + 1) * sw / dw);
				int y0 = (int)((long long)y * sh / dh), y1 = (int)((long long)(y + 1) * sh / dh);
				if (x1 <= x0) x1 = x0 + 1;
				if (y1 <= y0) y1 = y0 + 1;
				uint64_t s[4] = { 0, 0, 0, 0 }, n = (uint64_t)(x1 - x0) * (uint64_t)(y1 - y0);
				for (int yy = y0; yy < y1; yy++)
					for (int xx = x0; xx < x1; xx++)
						for (int k = 0; k < 4; k++) s[k] += (SRC(xx, yy) >> (8 * k)) & 255;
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
				const uint32_t p00 = SRC(ix, iy), p10 = SRC(ix1, iy), p01 = SRC(ix, iy1), p11 = SRC(ix1, iy1);
				for (int k = 0; k < 4; k++) {
					uint64_t a0 = (p00 >> (8 * k)) & 255, a1 = (p10 >> (8 * k)) & 255;
					uint64_t b0 = (p01 >> (8 * k)) & 255, b1 = (p11 >> (8 * k)) & 255;
					uint64_t top = a0 * (65536 - wx) + a1 * wx, bot = b0 * (65536 - wx) + b1 * wx;
					uint64_t v = top * (65536 - wy) + bot * wy;
					c[k] = (uint32_t)((v + (1ULL << 31)) >> 32);
				}
			}
			dst->px[(size_t)y * dw + x] = c[3] << 24 | c[2] << 16 | c[1] << 8 | c[0];
		}
	}
#undef SRC
	return 0;
}

void tc_img_amul(struct tc_img *img, int amul)
{
	for (size_t i = 0; i < (size_t)img->w * (size_t)img->h; i++) {
		uint32_t p = img->px[i], c[4];
		for (int k = 0; k < 4; k++) c[k] = div255(((p >> (8 * k)) & 255) * (uint32_t)amul);
		for (int k = 0; k < 3; k++)
			if (c[k] > c[3]) c[k] = c[3];
		img->px[i] = c[3] << 24 | c[2] << 16 | c[1] << 8 | c[0];
	}
}

void tc_img_flatten(struct tc_img *img, uint32_t bg, int dim)
{
	for (size_t i = 0; i < (size_t)img->w * (size_t)img->h; i++) {
		uint32_t p = img->px[i], a = p >> 24, out = 0xFF000000u;
		for (int k = 0; k < 3; k++) {
			int b = (int)((bg >> (8 * k)) & 255);
			int v = (int)((p >> (8 * k)) & 255) + (int)div255((uint32_t)b * (255 - a));
			if (v > 255) v = 255;
			long long d = (long long)(b - v) * dim; /* towards bg, rounded half away from zero */
			v += (int)(d >= 0 ? (d + 500000) / 1000000 : -((-d + 500000) / 1000000));
			out |= (uint32_t)(v < 0 ? 0 : v > 255 ? 255 : v) << (8 * k);
		}
		img->px[i] = out;
	}
}

int tc_img_copy(const struct tc_img *src, struct tc_img *dst)
{
	if (tc_img_alloc(dst, src->w, src->h)) return -1;
	memcpy(dst->px, src->px, (size_t)src->w * (size_t)src->h * 4);
	return 0;
}

char *tc_lz4(const void *src, int n, int *zn)
{
	const int bound = LZ4_compressBound(n);
	char *z = malloc((size_t)(bound > 0 ? bound : 1));
	if (!z) return NULL;
	*zn = n ? LZ4_compress_HC((const char *)src, z, n, bound, 12) : 0;
	if (n && *zn <= 0) {
		free(z);
		return NULL;
	}
	return z;
}

static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

uint8_t *tc_img_raw(const struct tc_img *img)
{
	uint8_t *raw = malloc((size_t)img->w * img->h * 4);
	if (!raw) return NULL;
	for (int i = 0; i < img->w * img->h; i++) put32(raw + 4 * i, img->px[i]);
	return raw;
}

uint8_t *tc_img_pack(const uint8_t *raw, int w, int h, size_t *len)
{
	int zn;
	char *z = tc_lz4(raw, w * h * 4, &zn);
	if (!z) return NULL;
	uint8_t *out = malloc(20 + (size_t)zn);
	if (out) {
		memcpy(out, "PPIMGZ1\0", 8);
		put32(out + 8, (uint32_t)w);
		put32(out + 12, (uint32_t)h);
		put32(out + 16, (uint32_t)zn);
		memcpy(out + 20, z, (size_t)zn);
		*len = 20 + (size_t)zn;
	}
	free(z);
	return out;
}

uint8_t *tc_img_encode(const struct tc_img *img, size_t *len)
{
	uint8_t *raw = tc_img_raw(img);
	uint8_t *out = raw ? tc_img_pack(raw, img->w, img->h, len) : NULL;
	free(raw);
	return out;
}
