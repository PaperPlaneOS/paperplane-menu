/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane theme converter: glyph atlases (tc_font.h), rasterised with stb_truetype. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "stb_truetype.h"
#include "tc_font.h"
#include "tc_img.h"

static unsigned u16be(const uint8_t *p) { return (unsigned)p[0] << 8 | p[1]; }

/* FreeType's 16.16 sums (FT_DivFix, FT_MulFix), so the metrics round as FreeType's do. */
static long long div_fix(long long a, long long b) { return (a * 65536 + (b / 2)) / b; }
static long long mul_fix(long long a, long long b)
{
	long long p = a * b;
	return p >= 0 ? (p + 0x8000) >> 16 : -((-p + 0x8000) >> 16);
}

static int init(stbtt_fontinfo *info, const uint8_t *data, size_t len, int *upm, char *why, size_t whylen)
{
	if (len < 64 || len > (8u << 20)) {
		snprintf(why, whylen, len > (8u << 20) ? "over 8 MB" : "not a font");
		return -1;
	}
	int off = stbtt_GetFontOffsetForIndex(data, 0);
	if (off < 0 || (size_t)off >= len || !stbtt_InitFont(info, data, off) || !info->head ||
	    (size_t)info->head + 20 > len) {
		snprintf(why, whylen, "not a TrueType or OpenType font");
		return -1;
	}
	*upm = (int)u16be(data + info->head + 18);
	if (*upm < 16 || *upm > 16384) {
		snprintf(why, whylen, "units per em %d", *upm);
		return -1;
	}
	return 0;
}

int tc_font_probe(const uint8_t *data, size_t len, int *units_per_em, char *why, size_t whylen)
{
	stbtt_fontinfo info;
	return init(&info, data, len, units_per_em, why, whylen);
}

/* The font's vertical metrics in font units: OS/2's typographic ones when its fsSelection asks for them (bit 7),
 * else hhea's (as FreeType). */
static void vmetrics(const stbtt_fontinfo *info, int *asc, int *desc, int *gap)
{
	stbtt_GetFontVMetrics(info, asc, desc, gap);
	uint32_t os2 = 0;
	const uint8_t *d = info->data + info->fontstart;
	int n = (int)u16be(d + 4);
	for (int i = 0; i < n; i++) {
		const uint8_t *t = d + 12 + 16 * i;
		if (!memcmp(t, "OS/2", 4)) os2 = (uint32_t)t[8] << 24 | (uint32_t)t[9] << 16 | (uint32_t)t[10] << 8 | t[11];
	}
	int ta, td, tg;
	if (os2 && (u16be(info->data + os2 + 62) & 0x80) && stbtt_GetFontVMetricsOS2(info, &ta, &td, &tg)) {
		*asc = ta;
		*desc = td;
		*gap = tg;
	}
}

int tc_font_make(const uint8_t *data, size_t len, int px, int gamma, int grid_units, const uint32_t *list, int nlist,
                 struct tc_font *f, int *missing, char *why, size_t whylen)
{
	memset(f, 0, sizeof *f);
	if (missing) *missing = 0;
	stbtt_fontinfo info;
	int upm;
	if (init(&info, data, len, &upm, why, whylen)) return -1;
	if (px < 6 || px > 256 || gamma < 100000 || gamma > 3000000 || (list && (nlist < 1 || nlist > TC_AA_MAX_LISTED))) {
		snprintf(why, whylen, "bad size or gamma");
		return -1;
	}
	/* A pixel font: the size, in 64ths of a pixel, that is a whole number of the grid's pixels nearest px. */
	long long ppem64 = (long long)px * 64;
	if (grid_units > 0) {
		const long long k = ((long long)px * grid_units * 2 + upm) / (2LL * upm);
		const long long size64 = (k * upm * 64 * 2 + grid_units) / (2LL * grid_units);
		if (k >= 1 && llabs(size64 - (long long)px * 64) < 64) {
			ppem64 = size64;
			f->mono = 1;
		}
	}
	const float scale = (float)((double)ppem64 / 64.0 / upm);
	const long long yscale = div_fix(ppem64, upm);
	int asc, desc, gap;
	vmetrics(&info, &asc, &desc, &gap);
	long long a64 = mul_fix(asc, yscale), d64 = mul_fix(desc, yscale), h64 = mul_fix((long long)asc - desc + gap, yscale);
	f->px = px;
	f->ascent = (int)(((a64 + 63) & ~63LL) >> 6);
	f->descent = (int)(-(d64 & ~63LL) >> 6);
	f->line_h = (int)(((h64 + 32) & ~63LL) >> 6);
	if (f->line_h < 1) f->line_h = 1;
	f->listed = list != NULL;
	f->n = list ? nlist : TC_AA_COUNT;
	f->g = calloc((size_t)f->n, sizeof *f->g);
	if (list) f->cp = calloc((size_t)f->n, sizeof *f->cp);
	size_t cap = 1 << 16, used = 0;
	uint8_t *cov = malloc(cap), *buf = NULL;
	if (!f->g || (list && !f->cp) || !cov) goto nomem;
	/* The coverage curve, a table of whole numbers made once. */
	uint8_t lut[256];
	for (int i = 0; i < 256; i++) lut[i] = (uint8_t)lround(255.0 * pow(i / 255.0, gamma / 1000000.0));
	int out = 0;
	for (int i = 0; i < f->n; i++) {
		const uint32_t cp = list ? list[i] : (uint32_t)(TC_AA_FIRST + i);
		const int gi = (list || cp < 127 || cp >= 160) ? stbtt_FindGlyphIndex(&info, (int)cp) : 0;
		if (list && !gi) {
			if (missing) (*missing)++;
			continue;
		}
		struct tc_glyph *g = &f->g[out];
		if (list) f->cp[out] = cp;
		out++;
		g->off = (uint32_t)used;
		g->adv = px / 3;
		if (!gi) continue;
		int adv_units, lsb;
		stbtt_GetGlyphHMetrics(&info, gi, &adv_units, &lsb);
		g->adv = (int)((mul_fix(adv_units, div_fix(ppem64, upm)) + 32) >> 6);
		int x0, y0, x1, y1;
		stbtt_GetGlyphBitmapBox(&info, gi, scale, scale, &x0, &y0, &x1, &y1);
		if (x1 <= x0 || y1 <= y0 || x1 - x0 > 1024 || y1 - y0 > 1024) continue; /* no outline: a space */
		g->w = x1 - x0;
		g->h = y1 - y0;
		g->bx = x0;
		g->by = -y0;
		const size_t need = (size_t)g->w * (size_t)g->h;
		while (used + need > cap) {
			uint8_t *more = realloc(cov, cap * 2);
			if (!more) goto nomem;
			cov = more;
			cap *= 2;
		}
		buf = calloc(need, 1);
		if (!buf) goto nomem;
		stbtt_MakeGlyphBitmap(&info, buf, g->w, g->h, g->w, scale, scale, gi);
		for (size_t k = 0; k < need; k++) cov[used + k] = f->mono ? (buf[k] >= 128 ? 255 : 0) : lut[buf[k]];
		free(buf);
		buf = NULL;
		used += need;
	}
	f->n = out;
	if (list && !out) {
		snprintf(why, whylen, "none of the listed characters");
		free(cov);
		tc_font_free(f);
		return -1;
	}
	f->cov = cov;
	f->cov_len = used;
	return 0;
nomem:
	free(buf);
	free(cov);
	tc_font_free(f);
	snprintf(why, whylen, "no memory");
	return -1;
}

void tc_font_free(struct tc_font *f)
{
	free(f->g);
	free(f->cp);
	free(f->cov);
	memset(f, 0, sizeof *f);
}

static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static void put16(uint8_t *p, int v) { uint16_t u = (uint16_t)(int16_t)v; p[0] = (uint8_t)u; p[1] = (uint8_t)(u >> 8); }

uint8_t *tc_font_encode(const struct tc_font *f, size_t *len)
{
	int zn;
	char *z = tc_lz4(f->cov, (int)f->cov_len, &zn);
	if (!z) return NULL;
	const size_t entry = f->listed ? 18 : 14, head = 28, total = head + entry * (size_t)f->n + 8 + (size_t)zn;
	uint8_t *b = malloc(total), *p;
	if (!b) {
		free(z);
		return NULL;
	}
	memcpy(b, f->listed ? "PPFONT2\0" : "PPFONT1\0", 8);
	put32(b + 8, (uint32_t)f->px);
	put32(b + 12, (uint32_t)f->ascent);
	put32(b + 16, (uint32_t)f->descent);
	put32(b + 20, (uint32_t)f->line_h);
	put32(b + 24, (uint32_t)f->n);
	p = b + head;
	for (int i = 0; i < f->n; i++, p += entry) {
		uint8_t *q = p;
		if (f->listed) {
			put32(q, f->cp[i]);
			q += 4;
		}
		put32(q, f->g[i].off);
		put16(q + 4, f->g[i].w);
		put16(q + 6, f->g[i].h);
		put16(q + 8, f->g[i].bx);
		put16(q + 10, f->g[i].by);
		put16(q + 12, f->g[i].adv);
	}
	put32(p, (uint32_t)f->cov_len);
	put32(p + 4, (uint32_t)zn);
	memcpy(p + 8, z, (size_t)zn);
	free(z);
	*len = total;
	return b;
}

/* ---- the layout checks' sums ---- */

uint32_t tc_utf8_next(const char **pp, const char *end)
{
	const unsigned char *p = (const unsigned char *)*pp;
	uint32_t c = *p;
	int more = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : -1;
	*pp = (const char *)(p + 1);
	if (more == 0) return c;
	if (more < 0 || (const char *)p + more >= end) return '?';
	c &= 0x3Fu >> more;
	for (int i = 1; i <= more; i++) {
		if ((p[i] & 0xC0) != 0x80) return '?';
		c = (c << 6) | (p[i] & 0x3F);
	}
	*pp = (const char *)(p + more + 1);
	return c;
}

int tc_cp_wide(uint32_t cp)
{
	if (cp < 0x1100) return 0;
	return cp <= 0x115F || (cp >= 0x2E80 && cp <= 0x303E) || (cp >= 0x3041 && cp <= 0x33FF) ||
	       (cp >= 0x3400 && cp <= 0x4DBF) || (cp >= 0x4E00 && cp <= 0x9FFF) || (cp >= 0xA000 && cp <= 0xA4CF) ||
	       (cp >= 0xAC00 && cp <= 0xD7A3) || (cp >= 0xF900 && cp <= 0xFAFF) || (cp >= 0xFE30 && cp <= 0xFE4F) ||
	       (cp >= 0xFF01 && cp <= 0xFF60) || (cp >= 0xFFE0 && cp <= 0xFFE6) || (cp >= 0x20000 && cp <= 0x3FFFD);
}

int tc_utf8_cols(const char *s)
{
	const char *end = s + strlen(s);
	int n = 0;
	while (s < end && *s) n += tc_cp_wide(tc_utf8_next(&s, end)) ? 2 : 1;
	return n;
}

static const struct tc_glyph *listed(const struct tc_font *w, uint32_t cp)
{
	int lo = 0, hi = w && w->listed ? w->n : 0;
	while (lo < hi) {
		int mid = lo + (hi - lo) / 2;
		if (w->cp[mid] < cp) lo = mid + 1;
		else if (w->cp[mid] > cp) hi = mid;
		else return &w->g[mid];
	}
	return NULL;
}

static uint32_t cp_of(const char **p, const char *end)
{
	uint32_t cp = tc_utf8_next(p, end);
	return cp == 0x2026 ? '.' : cp;
}

static int adv_of(const struct tc_font *f, uint32_t cp)
{
	if (cp >= TC_AA_FIRST && cp < TC_AA_FIRST + TC_AA_COUNT) return f->g[cp - TC_AA_FIRST].adv;
	const struct tc_glyph *g = cp > 255 ? listed(f->wide, cp) : NULL;
	return g ? g->adv : f->g['?' - TC_AA_FIRST].adv;
}

int tc_font_width(const struct tc_font *f, const char *s)
{
	if (f->cell_w) return tc_utf8_cols(s) * f->cell_w;
	const char *end = s + strlen(s);
	int w = 0;
	while (s < end) w += adv_of(f, cp_of(&s, end));
	return w;
}

int tc_font_covers(const struct tc_font *f, const char *s)
{
	if (f->cell_w) return 1;
	const char *end = s + strlen(s);
	while (s < end) {
		uint32_t cp = cp_of(&s, end);
		if (tc_cp_wide(cp) && !listed(f->wide, cp)) return 0;
	}
	return 1;
}

void tc_font_cells(struct tc_font *f, int cell_w, int cell_h)
{
	memset(f, 0, sizeof *f);
	f->cell_w = cell_w;
	f->px = cell_h;
	f->ascent = cell_h;
	f->line_h = cell_h;
}
