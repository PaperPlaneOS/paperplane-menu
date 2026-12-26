/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: software drawing into the frame. */
#include <stdlib.h>
#include <string.h>
#ifdef PP_HOST
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <unistd.h>
#endif

#include "cjk.h"
#include "draw.h"
#include "font_data.h"
#include "cellfont.h"

const struct pp_font pp_fonts[PP_STEPS][2] = {
	{ { 12, 24, pp_font_12x24, 1, NULL, 0, 0 }, { 16, 32, pp_font_16x32, 1, NULL, 0, 0 } },
	{ { 16, 32, pp_font_16x32, 1, NULL, 0, 0 }, { 24, 48, pp_font_12x24, 2, NULL, 0, 0 } },
	{ { 24, 48, pp_font_12x24, 2, NULL, 0, 0 }, { 32, 64, pp_font_16x32, 2, NULL, 0, 0 } },
};
struct pp_font pp_font_body = { 12, 24, pp_font_12x24, 1, NULL, 0, 0 };
struct pp_font pp_font_title = { 16, 32, pp_font_16x32, 1, NULL, 0, 0 };
const struct pp_font pp_fonts_small[PP_STEPS] = {
	{ 10, 20, pp_font_8x16, 1, NULL, 8, 16 },
	{ 12, 24, pp_font_12x24, 1, NULL, 0, 0 },
	{ 20, 40, pp_font_8x16, 2, NULL, 8, 16 },
};
static struct pp_font g_small = { 10, 20, pp_font_8x16, 1, NULL, 8, 16 };
static int g_small_ready; /* g_small.aa looked up for the font and step in force */

/* Settings > Appearance > Font, when its file is mapped; PP_FONT_CLASSIC otherwise. */
static int g_font;

void pp_fonts_use(int step)
{
	if (step < 0 || step >= PP_STEPS) step = PP_STEP_1;
	pp_font_body = pp_fonts[step][0];
	pp_font_title = pp_fonts[step][1];
	pp_font_body.aa = pp_cellfont_cell(g_font, pp_font_body.w, pp_font_body.h);
	pp_font_title.aa = pp_cellfont_cell(g_font, pp_font_title.w, pp_font_title.h);
	g_small = pp_fonts_small[step];
	g_small_ready = 0;
}

int pp_fonts_select(int font)
{
	g_font = pp_cellfont_open(font) ? PP_FONT_CLASSIC : font;
	pp_font_body.aa = pp_cellfont_cell(g_font, pp_font_body.w, pp_font_body.h);
	pp_font_title.aa = pp_cellfont_cell(g_font, pp_font_title.w, pp_font_title.h);
	g_small_ready = 0;
	return g_font;
}

const struct pp_font *pp_font_small(void)
{
	if (!g_small_ready) { /* its cell asked for (and read ahead) only when first drawn */
		g_small.aa = pp_cellfont_cell(g_font, g_small.w, g_small.h);
		g_small_ready = 1;
	}
	return pp_font_infos[g_font].pixel ? &pp_font_body : &g_small;
}

/* A bitmap font's glyph: gw x gh bits, each drawn s x s, at (ox, oy) in the cell. */
static void bits_geom(const struct pp_font *f, int *gw, int *gh, int *ox, int *oy)
{
	const int s = f->scale;
	*gw = f->bw ? f->bw : f->w / s;
	*gh = f->bh ? f->bh : f->h / s;
	*ox = (f->w - *gw * s) / 2;
	*oy = (f->h - *gh * s) / 2;
}

/* A wide character's cell for a font h px high, drawn s x s a pixel: its rows in the glyph record (cjk.h), rb bytes
 * each, cell x cell bits; NULL when the record has none for that height. */
static const uint8_t *cjk_cell(const uint8_t *rec, const struct pp_font *f, int *cell, int *rb)
{
	*cell = f->h / f->scale;
	*rb = (*cell + 7) / 8;
	switch (*cell) {
	case 24: return rec + PP_CJK_AT_24;
	case 32: return rec + PP_CJK_AT_32;
	case 20: return rec + PP_CJK_AT_20;
	default: return NULL;
	}
}

/* c over d with coverage a (1..14 of 15), per channel. */
static inline pp_px blend(pp_px d, pp_px c, unsigned a)
{
	unsigned w = a * 17u;
	w += w >> 7; /* 0..255 onto 0..256 */
	const uint32_t rb = ((c & 0xFF00FFu) * w + (d & 0xFF00FFu) * (256u - w)) >> 8;
	const uint32_t g = ((c & 0x00FF00u) * w + (d & 0x00FF00u) * (256u - w)) >> 8;
	return (rb & 0xFF00FFu) | (g & 0x00FF00u);
}

/* An anti-aliased glyph (f->aa, cp 32..255), its pixels in x0..x1-1 only. */
static void aa_glyph(const struct pp_font *f, int x, int y, uint32_t cp, pp_px c, int x0, int x1)
{
	const int W = pp_screen.w, w = f->w;
	if (x0 < x) x0 = x;
	if (x1 > x + w) x1 = x + w;
	if (x0 < 0) x0 = 0;
	if (x1 > W) x1 = W;
	if (x0 >= x1 || y < 0 || y + f->h > pp_screen.h) return;
	const uint8_t *g = f->aa + (size_t)(cp - 32) * (size_t)(w * f->h / 2);
	for (int row = 0; row < f->h; row++, g += w / 2) {
		pp_px *d = pp_frame + (size_t)(y + row) * W + x;
		for (int col = x0 - x; col < x1 - x; col++) {
			const unsigned a = col & 1 ? g[col >> 1] & 15u : g[col >> 1] >> 4;
			if (a == 15) d[col] = c;
			else if (a) d[col] = blend(d[col], c, a);
		}
	}
}

/* The size in locals: a store to the frame (uint32_t) could otherwise be an int's, and the
 * compiler would read pp_screen again for every pixel. */
void pp_fill(int x, int y, int w, int h, pp_px c)
{
	const int W = pp_screen.w, H = pp_screen.h;
	if (x < 0) { w += x; x = 0; }
	if (y < 0) { h += y; y = 0; }
	if (x + w > W) w = W - x;
	if (y + h > H) h = H - y;
	if (w <= 0 || h <= 0) return;
	pp_px *d = pp_frame + (size_t)y * W + x;
	for (int row = 0; row < h; row++, d += W)
		for (int i = 0; i < w; i++) d[i] = c;
}

/* Typography a filename may hold, mapped onto what the font has. */
static uint32_t simplify(uint32_t cp)
{
	switch (cp) {
	case 0x2018: case 0x2019: case 0x201A: case 0x2032: return '\'';
	case 0x201C: case 0x201D: case 0x201E: case 0x2033: return '"';
	case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2014: case 0x2015: case 0x2212: return '-';
	case 0x2122: return 0xAE; /* no TM glyph */
	case 0x2026: return '.';
	default: return cp;
	}
}

uint32_t pp_utf8_next(const char **pp, const char *end)
{
	const unsigned char *p = (const unsigned char *)*pp;
	uint32_t c = *p;
	int more = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : -1;
	*pp = (const char *)(p + 1); /* a bad sequence costs one byte and one '?' */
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

int pp_text_drawable(const char *s, size_t n)
{
	for (const char *p = s, *end = s + n; p < end;) {
		if ((unsigned char)*p < 0x80) {
			p++;
			continue;
		}
		const uint32_t cp = pp_utf8_next(&p, end);
		if (cp == '?' || (pp_cp_wide(cp) ? !pp_cjk_glyph(cp) : simplify(cp) > 255)) return 0;
	}
	return 1;
}

/* A wide character's glyph for f (its 24 or 32 cell, doubled as f is), its pixels in x0..x1-1 only. 0, or -1 when it
 * has none: then the caller draws a narrow stand-in in its first column. */
static int wide_glyph(const struct pp_font *f, int x, int y, uint32_t cp, pp_px c, int x0, int x1)
{
	const uint8_t *rec = pp_cjk_glyph(cp);
	if (!rec) return -1;
	const int s = f->scale, W = pp_screen.w;
	int cell, rb;
	const uint8_t *g = cjk_cell(rec, f, &cell, &rb);
	if (!g) return -1;
	if (x0 < 0) x0 = 0;
	if (x1 > W) x1 = W;
	if (y < 0 || y + f->h > pp_screen.h) return 0;
	for (int row = 0; row < cell; row++, g += rb) {
		uint32_t bits = (uint32_t)g[0] << 24 | (uint32_t)g[1] << 16 | (uint32_t)g[2] << 8 | (rb == 4 ? g[3] : 0);
		for (int col = 0; bits && col < cell; col++, bits <<= 1) {
			if (!(bits & 0x80000000u)) continue;
			for (int dx = 0; dx < s; dx++) {
				int px = x + col * s + dx;
				if (px < x0 || px >= x1) continue;
				for (int dy = 0; dy < s; dy++) pp_frame[(size_t)(y + row * s + dy) * W + px] = c;
			}
		}
	}
	return 0;
}

/* A wide character with no glyph: full-width ! and : as their ASCII forms, anything else '?'. */
static uint32_t wide_stand_in(uint32_t cp) { return cp == 0xFF01 ? '!' : cp == 0xFF1A ? ':' : '?'; }

static void glyph(const struct pp_font *f, int x, int y, uint32_t cp, pp_px c)
{
	if (pp_cp_wide(cp)) {
		if (x < 0 || x + 2 * f->w > pp_screen.w) return;
		if (!wide_glyph(f, x, y, cp, c, x, x + 2 * f->w)) return;
		cp = wide_stand_in(cp);
	}
	cp = simplify(cp);
	if (cp < 32 || cp > 255) cp = '?';
	const int W = pp_screen.w;
	if (x < 0 || y < 0 || x + f->w > W || y + f->h > pp_screen.h) return;
	if (f->aa) {
		aa_glyph(f, x, y, cp, c, x, x + f->w);
		return;
	}
	int gw, gh, ox, oy;
	bits_geom(f, &gw, &gh, &ox, &oy);
	x += ox;
	y += oy;
	const uint8_t *g = f->bits + (size_t)(cp - 32) * (size_t)gh * 2;
	if (f->scale > 1) {
		/* A doubled font: each of the glyph's pixels a scale x scale block. */
		const int s = f->scale;
		for (int row = 0; row < gh; row++) {
			unsigned bits = ((unsigned)g[row * 2] << 8) | g[row * 2 + 1];
			if (!bits) continue;
			for (int col = 0; col < gw; col++) {
				if (!(bits & (0x8000u >> col))) continue;
				pp_px *d = pp_frame + (size_t)(y + row * s) * W + x + col * s;
				for (int dy = 0; dy < s; dy++, d += W)
					for (int dx = 0; dx < s; dx++) d[dx] = c;
			}
		}
		return;
	}
	for (int row = 0; row < gh; row++) {
		unsigned bits = ((unsigned)g[row * 2] << 8) | g[row * 2 + 1];
		if (!bits) continue;
		pp_px *d = pp_frame + (size_t)(y + row) * W + x;
		for (int col = 0; col < gw; col++) {
			if (bits & (0x8000u >> col)) d[col] = c;
		}
	}
}

#ifdef PP_HOST
void pp_text_trace(const char *s, size_t bytes)
{
	static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
	static int fd = -2;
	static uint64_t seen[8192];
	size_t n = strnlen(s, bytes);
	if (n == 0 || n > 400) return;
	uint64_t h = 1469598103934665603ull; /* FNV-1a, 0 kept for an empty slot */
	for (size_t i = 0; i < n; i++) h = (h ^ (unsigned char)s[i]) * 1099511628211ull;
	if (!h) h = 1;
	pthread_mutex_lock(&m);
	if (fd == -2) {
		const char *path = getenv("PP_TEXT_TRACE");
		fd = path && *path ? open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644) : -1;
	}
	size_t k = (size_t)h & 8191;
	int fresh = 0;
	if (fd >= 0) {
		for (size_t probe = 0; probe < 8192; probe++, k = (k + 1) & 8191) {
			if (seen[k] == h) break;
			if (!seen[k]) { seen[k] = h; fresh = 1; break; }
		}
	}
	if (fresh) {
		char line[402];
		memcpy(line, s, n);
		line[n] = '\n';
		if (write(fd, line, n + 1) < 0) { /* a test's file: nothing to do on a failed write */ }
	}
	pthread_mutex_unlock(&m);
}
#endif

const char *pp_text_n(const struct pp_font *f, int x, int y, int max_cols, const char *s, size_t bytes, pp_px c)
{
	pp_text_trace(s, bytes);
	const char *end = s + bytes;
	for (int col = 0; col < max_cols && s < end && *s;) {
		const char *at = s;
		uint32_t cp = pp_utf8_next(&s, end);
		int w = pp_cp_wide(cp) ? 2 : 1;
		if (col + w > max_cols) return at;
		glyph(f, x + col * f->w, y, cp, c);
		col += w;
	}
	return s;
}

void pp_text(const struct pp_font *f, int x, int y, const char *s, pp_px c)
{
	pp_text_n(f, x, y, pp_screen.w, s, strlen(s), c);
}

/* A glyph's pixels in x0..x1-1 only. */
static void glyph_clip(const struct pp_font *f, int x, int y, uint32_t cp, pp_px c, int x0, int x1)
{
	const int gw_px = (pp_cp_wide(cp) ? 2 : 1) * f->w;
	if (x >= x0 && x + gw_px <= x1) { glyph(f, x, y, cp, c); return; }
	if (x + gw_px <= x0 || x >= x1) return;
	if (pp_cp_wide(cp)) {
		if (!wide_glyph(f, x, y, cp, c, x0, x1)) return;
		cp = wide_stand_in(cp);
	}
	cp = simplify(cp);
	if (cp < 32 || cp > 255) cp = '?';
	if (f->aa) {
		aa_glyph(f, x, y, cp, c, x0, x1);
		return;
	}
	const int W = pp_screen.w, s = f->scale;
	int gw, gh, ox, oy;
	bits_geom(f, &gw, &gh, &ox, &oy);
	if (x0 < 0) x0 = 0;
	if (x1 > W) x1 = W;
	if (y < 0 || y + f->h > pp_screen.h) return;
	x += ox;
	y += oy;
	const uint8_t *g = f->bits + (size_t)(cp - 32) * (size_t)gh * 2;
	for (int row = 0; row < gh; row++) {
		unsigned bits = ((unsigned)g[row * 2] << 8) | g[row * 2 + 1];
		for (int col = 0; bits && col < gw; col++) {
			if (!(bits & (0x8000u >> col))) continue;
			for (int dx = 0; dx < s; dx++) {
				int px = x + col * s + dx;
				if (px < x0 || px >= x1) continue;
				for (int dy = 0; dy < s; dy++) pp_frame[(size_t)(y + row * s + dy) * W + px] = c;
			}
		}
	}
}

void pp_text_clip(const struct pp_font *f, int x, int y, int x0, int x1, const char *s, size_t bytes, pp_px c)
{
	pp_text_trace(s, bytes);
	const char *end = s + bytes;
	for (int gx = x; s < end && *s && gx < x1;) {
		uint32_t cp = pp_utf8_next(&s, end);
		glyph_clip(f, gx, y, cp, c, x0, x1);
		gx += (pp_cp_wide(cp) ? 2 : 1) * f->w;
	}
}

/* A glyph's pixels in rows y0..y1-1 only (both inside the screen), as glyph draws it. */
static void glyph_rows(const struct pp_font *f, int x, int y, uint32_t cp, pp_px c, int y0, int y1)
{
	if (y >= y0 && y + f->h <= y1) { glyph(f, x, y, cp, c); return; }
	if (y + f->h <= y0 || y >= y1) return;
	const int W = pp_screen.w, s = f->scale;
	const int r0 = y0 > y ? y0 - y : 0, r1 = y1 < y + f->h ? y1 - y : f->h; /* the glyph's rows drawn */
	if (pp_cp_wide(cp)) {
		const uint8_t *rec = pp_cjk_glyph(cp);
		int cell, rb;
		const uint8_t *g = rec ? cjk_cell(rec, f, &cell, &rb) : NULL;
		if (g && x >= 0 && x + 2 * f->w <= W) {
			for (int row = r0; row < r1; row++) {
				const uint8_t *b = g + (row / s) * rb;
				uint32_t bits = (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | (rb == 4 ? b[3] : 0);
				pp_px *d = pp_frame + (size_t)(y + row) * W + x;
				for (int col = 0; bits && col < cell; col++, bits <<= 1)
					if (bits & 0x80000000u)
						for (int dx = 0; dx < s; dx++) d[col * s + dx] = c;
			}
			return;
		}
		if (rec) return;
		cp = wide_stand_in(cp);
	}
	cp = simplify(cp);
	if (cp < 32 || cp > 255) cp = '?';
	if (x < 0 || x + f->w > W) return;
	if (f->aa) {
		const uint8_t *g = f->aa + (size_t)(cp - 32) * (size_t)(f->w * f->h / 2);
		for (int row = r0; row < r1; row++) {
			const uint8_t *gr = g + (size_t)row * (size_t)(f->w / 2);
			pp_px *d = pp_frame + (size_t)(y + row) * W + x;
			for (int col = 0; col < f->w; col++) {
				const unsigned a = col & 1 ? gr[col >> 1] & 15u : gr[col >> 1] >> 4;
				if (a == 15) d[col] = c;
				else if (a) d[col] = blend(d[col], c, a);
			}
		}
		return;
	}
	int gw, gh, ox, oy;
	bits_geom(f, &gw, &gh, &ox, &oy);
	const uint8_t *g = f->bits + (size_t)(cp - 32) * (size_t)gh * 2;
	for (int row = r0; row < r1; row++) {
		if (row < oy || row >= oy + gh * s) continue;
		const int br = (row - oy) / s;
		unsigned bits = ((unsigned)g[br * 2] << 8) | g[br * 2 + 1];
		pp_px *d = pp_frame + (size_t)(y + row) * W + x + ox;
		for (int col = 0; bits && col < gw; col++)
			if (bits & (0x8000u >> col))
				for (int dx = 0; dx < s; dx++) d[col * s + dx] = c;
	}
}

void pp_text_rows(const struct pp_font *f, int x, int y, int y0, int y1, const char *s, size_t bytes, pp_px c)
{
	pp_text_trace(s, bytes);
	if (y0 < 0) y0 = 0;
	if (y1 > pp_screen.h) y1 = pp_screen.h;
	const char *end = s + bytes;
	for (int gx = x; s < end && *s;) {
		uint32_t cp = pp_utf8_next(&s, end);
		glyph_rows(f, gx, y, cp, c, y0, y1);
		gx += (pp_cp_wide(cp) ? 2 : 1) * f->w;
	}
}

size_t pp_utf8_cols(const char *s, size_t bytes)
{
	const char *end = s + bytes;
	size_t n = 0;
	while (s < end && *s) n += pp_cp_wide(pp_utf8_next(&s, end)) ? 2 : 1;
	return n;
}

size_t pp_text_cols(const char *s) { return pp_utf8_cols(s, strlen(s)); }

/* Characters a line may not start with (closing marks and punctuation), and may not end with (opening marks). */
static int no_line_start(uint32_t cp)
{
	static const uint32_t set[] = { ',', '.', ';', ':', '!', '?', ')', ']', '}', '%', 0x00B7, 0x2019, 0x201D, 0x2026,
	                                0x3001, 0x3002, 0x3009, 0x300B, 0x300D, 0x300F, 0x3011, 0x3015, 0x30FC, 0xFF01,
	                                0xFF09, 0xFF0C, 0xFF0E, 0xFF1A, 0xFF1B, 0xFF1F, 0xFF3D, 0xFF5D };
	for (size_t i = 0; i < sizeof set / sizeof set[0]; i++)
		if (set[i] == cp) return 1;
	return 0;
}

static int no_line_end(uint32_t cp)
{
	static const uint32_t set[] = { '(', '[', '{', 0x2018, 0x201C, 0x3008, 0x300A, 0x300C, 0x300E, 0x3010, 0x3014,
	                                0xFF08, 0xFF3B, 0xFF5B };
	for (size_t i = 0; i < sizeof set / sizeof set[0]; i++)
		if (set[i] == cp) return 1;
	return 0;
}

size_t pp_text_break(const char *s, size_t bytes, size_t cols, size_t *next)
{
	const char *p = s, *end = s + bytes;
	size_t best = 0, best_next = 0, c = 0;
	uint32_t prev = 0;
	while (p < end && *p) {
		const size_t at = (size_t)(p - s);
		const uint32_t cp = pp_utf8_next(&p, end);
		if (at && c <= cols) {
			if (cp == ' ') {
				best = at;
				best_next = at + 1;
			} else if (prev != ' ' && (pp_cp_wide(cp) || pp_cp_wide(prev)) && !no_line_start(cp) && !no_line_end(prev)) {
				best = at;
				best_next = at;
			}
		}
		c += pp_cp_wide(cp) ? 2 : 1;
		prev = cp;
	}
	if (next) *next = best_next;
	return best;
}

int pp_text_fit(const struct pp_font *f, int x, int y, int max_cols, const char *s, size_t bytes, pp_px c)
{
	if (max_cols <= 0) return 1;
	if (pp_utf8_cols(s, bytes) <= (size_t)max_cols) {
		pp_text_n(f, x, y, max_cols, s, bytes, c);
		return 0;
	}
	if (max_cols <= 3) { pp_text_n(f, x, y, max_cols, "...", 3, c); return 1; }
	const char *cut = pp_text_n(f, x, y, max_cols - 3, s, bytes, c);
	pp_text_n(f, x + (int)pp_utf8_cols(s, (size_t)(cut - s)) * f->w, y, 3, "...", 3, c);
	return 1;
}

/* ---- a cut name that scrolls ---- */

#define MQ_REST_MS 1000u    /* still at the start, and at the end */
#define MQ_COLS_PER_S 4u    /* 48 px a second at step 1, 64 at step 2, 96 at step 3 */

static struct {
	int armed;               /* a row was drawn cut in the last full frame */
	int x, y, cols;          /* its text area */
	struct pp_font f;
	pp_px fg, bg;
	char text[512];
	size_t bytes;
	int restart;             /* a key since: back to the start */
	uint64_t t0, now, next;  /* at the start since; the frame's time; the next move */
	int drawn;               /* what is in pp_frame: -1 cut at the start, else the pixels scrolled */
} mq;

static uint64_t mq_elapsed(uint64_t now)
{
#ifdef PP_HOST
	const char *v = getenv("PP_FAKE_MARQUEE_MS");
	if (!v) return 0;
	if (strcmp(v, "real")) return (uint64_t)strtoull(v, NULL, 10);
#endif
	return now - mq.t0;
}

/* The pixels scrolled at now, -1 at the start (cut with "..."); mq.next, when that changes. */
static int mq_offset(uint64_t now)
{
	const uint64_t over = ((uint64_t)pp_utf8_cols(mq.text, mq.bytes) - (uint64_t)mq.cols) * (uint64_t)mq.f.w;
	const uint64_t speed = MQ_COLS_PER_S * (uint64_t)mq.f.w, scroll = (over * 1000u + speed - 1) / speed;
	const uint64_t cycle = 2 * MQ_REST_MS + scroll, e = mq_elapsed(now) % cycle, base = now - e;
	if (e < MQ_REST_MS) {
		mq.next = base + MQ_REST_MS;
		return -1;
	}
	if (e < MQ_REST_MS + scroll) {
		uint64_t px = (e - MQ_REST_MS) * speed / 1000u;
		mq.next = base + MQ_REST_MS + ((px + 1) * 1000u + speed - 1) / speed;
		return (int)(px < over ? px : over);
	}
	mq.next = base + cycle;
	return (int)over;
}

static void mq_draw(int off)
{
	pp_fill(mq.x, mq.y, mq.cols * mq.f.w, mq.f.h, mq.bg);
	if (off < 0) pp_text_fit(&mq.f, mq.x, mq.y, mq.cols, mq.text, mq.bytes, mq.fg);
	else pp_text_clip(&mq.f, mq.x - off, mq.y, mq.x, mq.x + mq.cols * mq.f.w, mq.text, mq.bytes, mq.fg);
	mq.drawn = off;
}

void pp_marquee_begin(uint64_t now)
{
	mq.armed = 0;
	mq.now = now;
}

int pp_marquee_text(int x, int y, int cols, const char *s, size_t bytes, pp_px fg, pp_px bg)
{
	if (cols <= 3 || pp_utf8_cols(s, bytes) <= (size_t)cols) return pp_text_fit(&pp_font_body, x, y, cols, s, bytes, fg);
	if (bytes >= sizeof mq.text) bytes = sizeof mq.text - 1;
	if (mq.restart || x != mq.x || y != mq.y || cols != mq.cols || bytes != mq.bytes || pp_font_body.w != mq.f.w ||
	    memcmp(s, mq.text, bytes)) {
		memcpy(mq.text, s, bytes);
		mq.text[bytes] = 0;
		mq.bytes = bytes;
		mq.x = x;
		mq.y = y;
		mq.cols = cols;
		mq.t0 = mq.now;
		mq.restart = 0;
	}
	mq.f = pp_font_body;
	mq.fg = fg;
	mq.bg = bg;
	mq.armed = 1;
	mq_draw(mq_offset(mq.now));
	return 1;
}

void pp_marquee_hide(void) { mq.armed = 0; }

void pp_marquee_restart(void) { mq.restart = 1; }

uint64_t pp_marquee_due(void)
{
#ifdef PP_HOST
	const char *v = getenv("PP_FAKE_MARQUEE_MS");
	if (!v || strcmp(v, "real")) return UINT64_MAX;
#endif
	return mq.armed && !mq.restart ? mq.next : UINT64_MAX;
}

int pp_marquee_step(uint64_t now, int *x, int *y, int *w, int *h)
{
	if (!mq.armed || mq.restart || now < mq.next) return 0;
	int off = mq_offset(now);
	if (off == mq.drawn) return 0;
	mq_draw(off);
	*x = mq.x;
	*y = mq.y;
	*w = mq.cols * mq.f.w;
	*h = mq.f.h;
	return 1;
}
