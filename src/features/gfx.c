/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: drawing for the Art Book Next systems screen (gfx.h), sized
 * at run time. The pixel loops are gfx_rows.c's (C, or NEON on the device).
 * Opacities are 0..256; 256 and 255 both mean whole. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cjk.h"
#include "draw.h"
#include "gfx.h"
#include "gfx_rows.h"
#include "lz4_dec.h"

#define MAX_SIDE 4096
#define MAX_PACKED (64u << 20)

static uint32_t le32(const uint8_t *b) { return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24; }
static int16_t le16(const uint8_t *b) { return (int16_t)(uint16_t)(b[0] | b[1] << 8); }

int pp_aafont_from(struct pp_aafont *f, const uint8_t *b, size_t len)
{
	memset(f, 0, sizeof *f);
	if (!b || len > MAX_PACKED || len < 28) return -1;
	const int listed = !memcmp(b, "PPFONT2\0", 8);
	const uint32_t count = le32(b + 24);
	const size_t head = 8 + 5 * 4, entry = listed ? 18 : 14, table = (size_t)count * entry;
	if (listed ? count < 1 || count > PP_AA_MAX_LISTED : memcmp(b, "PPFONT1\0", 8) || count != PP_AA_COUNT) goto bad;
	if (len < head + table + 8) goto bad;
	f->px = (int)le32(b + 8);
	f->ascent = (int)le32(b + 12);
	f->descent = (int)le32(b + 16);
	f->line_h = (int)le32(b + 20);
	if (f->px < 1 || f->px > 512 || f->ascent < 0 || f->ascent > 1024 || f->descent < 0 || f->descent > 1024 || f->line_h < 1 ||
	    f->line_h > 2048)
		goto bad;
	const uint8_t *t = b + head;
	const uint8_t *z = t + table;
	uint32_t raw = le32(z), packed = le32(z + 4);
	if (raw > MAX_PACKED || packed > len - (head + table + 8)) goto bad;
	if (listed) {
		f->listed_cp = malloc(count * sizeof *f->listed_cp);
		f->listed = malloc(count * sizeof *f->listed);
		if (!f->listed_cp || !f->listed) goto bad;
		f->nlisted = (int)count;
	}
	for (uint32_t i = 0; i < count; i++, t += entry) {
		struct pp_aaglyph *g = listed ? &f->listed[i] : &f->g[i];
		if (listed) {
			f->listed_cp[i] = le32(t);
			if (i && f->listed_cp[i] <= f->listed_cp[i - 1]) goto bad;
			t += 4;
		}
		g->off = le32(t);
		g->w = le16(t + 4); g->h = le16(t + 6); g->bx = le16(t + 8); g->by = le16(t + 10); g->adv = le16(t + 12);
		if (g->w < 0 || g->h < 0 || g->w > 1024 || g->h > 1024 || g->adv < 0 || g->adv > 2048 ||
		    (uint64_t)g->off + (uint64_t)g->w * (uint64_t)g->h > raw)
			goto bad;
		if (listed) t -= 4;
	}
	f->cov = malloc(raw ? raw : 1);
	if (!f->cov || pp_lz4_decode(z + 8, (int)packed, f->cov, (int)raw) != (int)raw) goto bad;
	f->cov_len = raw;
	return 0;
bad:
	pp_aafont_free(f);
	return -1;
}

void pp_aafont_free(struct pp_aafont *f)
{
	free(f->cov);
	free(f->listed_cp);
	free(f->listed);
	memset(f, 0, sizeof *f);
}

int pp_img_from(struct pp_img *img, const uint8_t *b, size_t len)
{
	memset(img, 0, sizeof *img);
	if (!b || len > MAX_PACKED) return -1;
	if (len < 20 || memcmp(b, "PPIMGZ1\0", 8)) goto bad;
	uint32_t w = le32(b + 8), h = le32(b + 12), packed = le32(b + 16);
	if (w < 1 || h < 1 || w > MAX_SIDE || h > MAX_SIDE || packed > len - 20) goto bad;
	size_t bytes = (size_t)w * h * 4;
	img->w = (int)w;
	img->h = (int)h;
	img->px = malloc(bytes);
	img->span = malloc((size_t)h * 2 * sizeof *img->span);
	if (!img->px || !img->span || pp_lz4_decode(b + 20, (int)packed, img->px, (int)bytes) != (int)bytes) goto bad;
	/* Each row's first and last pixel that is not wholly transparent: blends skip the rest. */
	img->opaque = 1;
	for (int y = 0; y < img->h; y++) {
		const uint32_t *r = img->px + (size_t)y * img->w;
		for (int x = 0; x < img->w && img->opaque; x++)
			if (r[x] >> 24 != 255) img->opaque = 0;
		int a = 0, e = img->w;
		while (a < e && !r[a]) a++;
		while (e > a && !r[e - 1]) e--;
		img->span[2 * y] = (int16_t)a;
		img->span[2 * y + 1] = (int16_t)e;
	}
	return 0;
bad:
	pp_img_free(img);
	return -1;
}

void pp_img_free(struct pp_img *img)
{
	free(img->px);
	free(img->span);
	memset(img, 0, sizeof *img);
}

static unsigned op8(int opacity) { return opacity >= 255 ? 255u : opacity <= 0 ? 0u : (unsigned)opacity; }

void pp_img_over(const struct pp_img *img, int x, int y, int opacity)
{
	const int W = pp_screen.w, H = pp_screen.h;
	if (!img->px || opacity <= 0) return;
	unsigned op = op8(opacity);
	int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
	int x1 = x + img->w > W ? W : x + img->w, y1 = y + img->h > H ? H : y + img->h;
	for (int row = y0; row < y1; row++) {
		int a = x0, b = x1;
		int sa = x + img->span[2 * (row - y)], sb = x + img->span[2 * (row - y) + 1];
		if (sa > a) a = sa;
		if (sb < b) b = sb;
		if (a >= b) continue;
		pp_row_over(pp_frame + (size_t)row * W + a, img->px + (size_t)(row - y) * img->w + (a - x), b - a, op);
	}
}

int pp_img_cover(const struct pp_img *img)
{
	if (!img->px || !img->opaque || img->w != pp_screen.w || img->h != pp_screen.h) return -1;
	const size_t n = (size_t)img->w * (size_t)img->h;
	for (size_t i = 0; i < n; i++) pp_frame[i] = img->px[i] & 0xFFFFFFu; /* the frame's top byte stays 0 */
	return 0;
}

void pp_shade(int x, int y, int w, int h, pp_px c, int opacity)
{
	const int W = pp_screen.w, H = pp_screen.h;
	if (x < 0) { w += x; x = 0; }
	if (y < 0) { h += y; y = 0; }
	if (x + w > W) w = W - x;
	if (y + h > H) h = H - y;
	if (w <= 0 || h <= 0 || opacity <= 0) return;
	static uint32_t row[MAX_SIDE];
	unsigned op = op8(opacity);
	/* The colour at that opacity, premultiplied, as one row of a picture. */
	uint32_t s = (uint32_t)op << 24 | (((c >> 16 & 255) * op + 127) / 255) << 16 | (((c >> 8 & 255) * op + 127) / 255) << 8 |
	             ((c & 255) * op + 127) / 255;
	for (int i = 0; i < w; i++) row[i] = s;
	for (int r = y; r < y + h; r++) pp_row_over(pp_frame + (size_t)r * W + x, row, w, 255);
}

static uint32_t cp_of(const char **p, const char *end)
{
	uint32_t cp = pp_utf8_next(p, end);
	return cp == 0x2026 ? '.' : cp;
}

/* The listed glyph of cp in a PPFONT2 atlas, or NULL. */
static const struct pp_aaglyph *listed(const struct pp_aafont *w, uint32_t cp)
{
	int lo = 0, hi = w ? w->nlisted : 0;
	while (lo < hi) {
		int mid = lo + (hi - lo) / 2;
		if (w->listed_cp[mid] < cp) lo = mid + 1;
		else if (w->listed_cp[mid] > cp) hi = mid;
		else return &w->listed[mid];
	}
	return NULL;
}

/* cp's glyph and the atlas whose coverage it is in: f's own, a wide one from f->wide, or f's '?'. */
static const struct pp_aaglyph *glyph_of(const struct pp_aafont *f, uint32_t cp, const struct pp_aafont **from)
{
	*from = f;
	if (cp >= PP_AA_FIRST && cp < PP_AA_FIRST + PP_AA_COUNT) return &f->g[cp - PP_AA_FIRST];
	const struct pp_aaglyph *g = cp > 255 ? listed(f->wide, cp) : NULL;
	if (g) {
		*from = f->wide;
		return g;
	}
	return &f->g['?' - PP_AA_FIRST];
}

int pp_aa_covers(const struct pp_aafont *f, const char *s)
{
	const char *end = s + strlen(s);
	while (s < end) {
		uint32_t cp = cp_of(&s, end);
		if (pp_cp_wide(cp) && !listed(f->wide, cp)) return 0;
	}
	return 1;
}

int pp_aa_width(const struct pp_aafont *f, const char *s)
{
	const char *end = s + strlen(s);
	int w = 0;
	while (s < end) {
		const struct pp_aafont *src;
		w += glyph_of(f, cp_of(&s, end), &src)->adv;
	}
	return w;
}

static void glyph(const struct pp_aafont *f, int x, int base, uint32_t cp, uint32_t c, unsigned op)
{
	const int W = pp_screen.w, H = pp_screen.h;
	const struct pp_aaglyph *g = glyph_of(f, cp, &f);
	const uint8_t *a = f->cov + g->off;
	int gx = x + g->bx, gy = base - g->by;
	int k0 = gx < 0 ? -gx : 0, k1 = gx + g->w > W ? W - gx : g->w;
	if (k0 >= k1) return;
	for (int r = 0; r < g->h; r++) {
		int y = gy + r;
		if (y < 0 || y >= H) continue;
		pp_row_glyph(pp_frame + (size_t)y * W + gx + k0, a + r * g->w + k0, k1 - k0, c, op);
	}
}

int pp_aa_text(const struct pp_aafont *f, int x, int y, const char *s, pp_px c, int opacity)
{
	if (opacity <= 0) return x + pp_aa_width(f, s);
	pp_text_trace(s, strlen(s));
	unsigned op = op8(opacity);
	const char *end = s + strlen(s);
	int base = y + f->ascent;
	while (s < end) {
		uint32_t cp = cp_of(&s, end);
		const struct pp_aafont *src;
		glyph(f, x, base, cp, c, op);
		x += glyph_of(f, cp, &src)->adv;
	}
	return x;
}

int pp_aa_text_shadow(const struct pp_aafont *f, int x, int y, const char *s, pp_px c, int opacity)
{
	int o = f->px >= 32 ? 2 : 1;
	pp_aa_text(f, x + o, y + o, s, 0x000000, opacity * 140 / 256);
	return pp_aa_text(f, x, y, s, c, opacity);
}

int pp_aa_text_fit(const struct pp_aafont *f, int x, int y, int max_w, const char *s, pp_px c, int opacity, int shadow)
{
	if (pp_aa_width(f, s) <= max_w)
		return shadow ? pp_aa_text_shadow(f, x, y, s, c, opacity) : pp_aa_text(f, x, y, s, c, opacity);
	char buf[512];
	size_t n = strlen(s);
	if (n > sizeof buf - 4) n = sizeof buf - 4;
	int dots = pp_aa_width(f, "...");
	while (n > 0) {
		memcpy(buf, s, n);
		buf[n] = 0;
		while (n > 0 && ((unsigned char)buf[n - 1] & 0xC0) == 0x80) buf[--n] = 0; /* whole code points */
		if (n > 0 && (unsigned char)buf[n - 1] >= 0xC0) buf[--n] = 0;
		if (pp_aa_width(f, buf) + dots <= max_w) break;
		n--;
	}
	memcpy(buf + n, "...", 4);
	return shadow ? pp_aa_text_shadow(f, x, y, buf, c, opacity) : pp_aa_text(f, x, y, buf, c, opacity);
}
