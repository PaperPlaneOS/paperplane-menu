/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: List + preview's right side (preview.h). */
#include <stdlib.h>
#include <string.h>

#include "chrome.h"
#include "cjk.h"
#include "draw.h"
#include "layout.h"
#include "media_proto.h"
#include "preview.h"
#include "themev2.h"
#include "ui_colours.h"

/* ---- the boxes ---- */

/* A colour value (themev2.h: 0 the view's, a role in force, or rrggbb). */
static pp_px colour_of(int32_t v, pp_px view)
{
	if ((v & ~0xFFFFFF) == THM_COLOUR_ROLE && (v & 0xFFFFFF) < PP_ROLE_COUNT) return pp_role_get(&ROLE, v & 0xFFFFFF);
	if ((v & ~0xFFFFFF) == THM_COLOUR_RGB) return (pp_px)(v & 0xFFFFFF);
	return view;
}

/* A placed box: x, y, w, h in millionths of the area. */
static struct pp_rect placed(const struct pp_rect *a, const int32_t *v)
{
	const long long ax = a->x, ay = a->y, aw = a->w, ah = a->h;
	struct pp_rect r = { (int)(ax + aw * v[0] / THM_MILLION), (int)(ay + ah * v[1] / THM_MILLION),
	                     (int)(aw * v[2] / THM_MILLION), (int)(ah * v[3] / THM_MILLION) };
	if (r.x + r.w > a->x + a->w) r.w = a->x + a->w - r.x; /* clipped to the area */
	if (r.y + r.h > a->y + a->h) r.h = a->y + a->h - r.y;
	if (r.w < 0) r.w = 0;
	if (r.h < 0) r.h = 0;
	return r;
}

void pv_boxes(const struct pp_layout *l, const struct pp_thm *t, pp_px text, pp_px line, struct pv_boxes *b)
{
	memset(b, 0, sizeof *b);
	b->area = l->preview;
	b->art = l->art;
	b->rating = l->rating;
	b->synopsis = l->synopsis;
	b->art_on = b->rating_on = b->synopsis_on = 1;
	b->rating_align = THM_ALIGN_LEFT;
	b->rating_on_colour = b->synopsis_colour = text;
	b->rating_off_colour = line;
	if (!t) return;
	const int32_t *v = t->v;
	b->art_on = v[THM_LP_ART_VISIBLE] != 0;
	b->rating_on = v[THM_LP_RATING_VISIBLE] != 0;
	b->synopsis_on = v[THM_LP_SYNOPSIS_VISIBLE] != 0;
	if (v[THM_LP_ART_PLACED]) {
		b->art = placed(&b->area, &v[THM_LP_ART_X]);
		if (b->art.w > MEDIA_MAX_W) { b->art.x += (b->art.w - MEDIA_MAX_W) / 2; b->art.w = MEDIA_MAX_W; }
		if (b->art.h > MEDIA_MAX_H) { b->art.y += (b->art.h - MEDIA_MAX_H) / 2; b->art.h = MEDIA_MAX_H; }
	}
	if (v[THM_LP_RATING_PLACED]) b->rating = placed(&b->area, &v[THM_LP_RATING_X]);
	if (v[THM_LP_SYNOPSIS_PLACED]) b->synopsis = placed(&b->area, &v[THM_LP_SYNOPSIS_X]);
	b->rating_align = v[THM_LP_RATING_ALIGN];
	b->rating_on_colour = colour_of(v[THM_LP_RATING_COLOUR], text);
	b->rating_off_colour = colour_of(v[THM_LP_RATING_COLOUR_EMPTY], line);
	b->synopsis_colour = colour_of(v[THM_LP_SYNOPSIS_COLOUR], text);
}

/* ---- the stars ---- */

/* A five-pointed star's ten corners, outer radius 1, centred on 0 0, a point up, as fixed-point 1/1024ths: the outer
 * corners at 90 + 72k degrees, the inner ones (radius 0.382, a regular star's) between them. */
static const int k_star[10][2] = {
	{ 0, -1024 }, { 230, -317 }, { 974, -316 }, { 372, 121 }, { 602, 828 },
	{ 0, 391 }, { -602, 828 }, { -372, 121 }, { -974, -316 }, { -230, -317 },
};

/* Whether (px, py), in 1/1024ths of the radius from the centre, is inside the star (even-odd). */
static int in_star(long px, long py)
{
	int in = 0;
	for (int i = 0, j = 9; i < 10; j = i++) {
		const long xi = k_star[i][0], yi = k_star[i][1], xj = k_star[j][0], yj = k_star[j][1];
		if ((yi > py) == (yj > py)) continue;
		/* px left of the edge's x at py: (px - xi) / (xj - xi) < (py - yi) / (yj - yi), multiplied out exactly */
		const long a = (px - xi) * (yj - yi), b = (xj - xi) * (py - yi);
		if (yj > yi ? a < b : a > b) in = !in;
	}
	return in;
}

int pv_star_cover(int size, int x, int y)
{
	if (size <= 0 || x < 0 || y < 0 || x >= size || y >= size) return 0;
	/* The star's width is 1.902 radii (from point to point across) and its height 1.809 (from the top point to the
	 * lower ones): the radius fits size across, the points' span centred top to bottom. 4 x 4 samples a pixel; lengths
	 * in 1/1024 px. */
	const long radius = (long)size * 1024 * 1000 / 1902, centre_x = (long)size * 1024 / 2;
	const long centre_y = (long)size * 1024 / 2 + radius * 955 / 10000; /* the span's middle is 0.0955 radii above the centre */
	int hits = 0;
	for (int sy = 0; sy < 4; sy++)
		for (int sx = 0; sx < 4; sx++) {
			const long qx = (long)x * 1024 + sx * 256 + 128 - centre_x, qy = (long)y * 1024 + sy * 256 + 128 - centre_y;
			hits += in_star(qx * 1024 / radius, qy * 1024 / radius);
		}
	return hits * 16;
}

/* The coverage of a star of one size, kept: made again for another size. */
static struct { int size; uint8_t *cover; } g_star;

static const uint8_t *star_mask(int size)
{
	if (g_star.size == size && g_star.cover) return g_star.cover;
	uint8_t *c = malloc((size_t)size * (size_t)size);
	if (!c) return NULL;
	for (int y = 0; y < size; y++)
		for (int x = 0; x < size; x++) {
			int a = pv_star_cover(size, x, y);
			c[(size_t)y * size + x] = (uint8_t)(a > 255 ? 255 : a);
		}
	free(g_star.cover);
	g_star.cover = c;
	g_star.size = size;
	return c;
}

static pp_px mix(pp_px d, pp_px c, unsigned a)
{
	const unsigned w = a + (a >> 7); /* 0..255 onto 0..256 */
	const uint32_t rb = ((c & 0xFF00FFu) * w + (d & 0xFF00FFu) * (256u - w)) >> 8;
	const uint32_t g = ((c & 0x00FF00u) * w + (d & 0x00FF00u) * (256u - w)) >> 8;
	return (rb & 0xFF00FFu) | (g & 0x00FF00u);
}

void pv_stars(const struct pp_rect *r, int half, int align, pp_px on, pp_px off)
{
	int size = r->h;
	/* five stars and four gaps of a quarter star: 5.75 stars across */
	if (size * 23 / 4 > r->w) size = r->w * 4 / 23;
	if (size < 4 || half < 0) return;
	if (size > 255) size = 255;
	const uint8_t *m = star_mask(size);
	if (!m) return;
	const int gap = size / 4, total = 5 * size + 4 * gap;
	int x0 = r->x;
	if (align == THM_ALIGN_CENTRE) x0 += (r->w - total) / 2;
	else if (align == THM_ALIGN_RIGHT) x0 += r->w - total;
	const int y0 = r->y + (r->h - size) / 2;
	for (int i = 0; i < 5; i++) {
		const int sx = x0 + i * (size + gap);
		const int filled = half >= 2 * (i + 1) ? size : half == 2 * i + 1 ? size / 2 : 0; /* columns in on */
		for (int y = 0; y < size; y++) {
			const int py = y0 + y;
			if (py < 0 || py >= pp_screen.h) continue;
			pp_px *d = pp_frame + (size_t)py * pp_screen.w;
			for (int x = 0; x < size; x++) {
				const unsigned a = m[(size_t)y * size + x];
				const int px = sx + x;
				if (!a || px < 0 || px >= pp_screen.w) continue;
				d[px] = mix(d[px], x < filled ? on : off, a);
			}
		}
	}
}

/* ---- the synopsis ---- */

#define SYN_LINES 512
static struct {
	int armed;                 /* drawn in the last full frame, nothing over it */
	struct pp_rect r;
	pp_px c;
	const void *dir;
	int index;
	uint64_t t0, now, next;    /* the selection's last move; the frame's time; the next move */
	int drawn;                 /* the offset in pp_frame */
	/* its lines: of text (a copy), in the font and columns they were made for */
	char *text;
	size_t len;
	int font_w, font_h, cols;
	uint32_t starts[SYN_LINES], lens[SYN_LINES];
	int n;
} sy = { .drawn = -1 };

int pv_wrap(const char *text, size_t len, int cols, uint32_t *starts, uint32_t *lens, int max)
{
	int n = 0;
	if (cols < 1) return 0;
	for (size_t at = 0; at < len && n < max;) {
		/* one paragraph: up to the next line end */
		const char *nl = memchr(text + at, '\n', len - at);
		const size_t end = nl ? (size_t)(nl - text) : len;
		size_t p = at;
		if (p == end) { /* an empty line */
			starts[n] = (uint32_t)p;
			lens[n++] = 0;
		}
		while (p < end && n < max) {
			size_t rest = end - p, take, next;
			if (pp_utf8_cols(text + p, rest) <= (size_t)cols) {
				take = next = rest;
			} else {
				take = pp_text_break(text + p, rest, (size_t)cols, &next);
				if (!take) { /* no place to break: as many characters as fit, at least one */
					const char *q = text + p, *e = text + end;
					size_t c = 0;
					while (q < e) {
						const char *before = q;
						uint32_t cp = pp_utf8_next(&q, e);
						size_t w = pp_cp_wide(cp) ? 2 : 1;
						if (c + w > (size_t)cols && before > text + p) { q = before; break; }
						c += w;
					}
					take = next = (size_t)(q - (text + p));
				}
			}
			starts[n] = (uint32_t)p;
			lens[n++] = (uint32_t)take;
			p += next;
		}
		at = end + (nl ? 1 : 0);
	}
	return n;
}

int pv_syn_offset(uint64_t elapsed, int over, int speed)
{
	if (over <= 0 || speed <= 0) return 0;
	const uint64_t scroll = ((uint64_t)over * 1000u + (uint64_t)speed - 1) / (uint64_t)speed;
	const uint64_t cycle = PV_SYN_WAIT_MS + scroll + PV_SYN_END_MS, e = elapsed % cycle;
	if (e < PV_SYN_WAIT_MS) return 0;
	if (e < PV_SYN_WAIT_MS + scroll) {
		const uint64_t px = (e - PV_SYN_WAIT_MS) * (uint64_t)speed / 1000u;
		return (int)(px < (uint64_t)over ? px : (uint64_t)over);
	}
	return over;
}

static uint64_t syn_elapsed(uint64_t now)
{
#ifdef PP_HOST
	const char *v = getenv("PP_FAKE_SYNOPSIS_MS"); /* host tests: the synopsis this long after the selection moved */
	if (!v) return 0;
	if (strcmp(v, "real")) return (uint64_t)strtoull(v, NULL, 10);
#endif
	return now - sy.t0;
}

static int syn_speed(void) { return sy.font_h * 2 / 3; }
static int syn_over(void) { return sy.n * sy.font_h - sy.r.h; }

/* The offset at now; sy.next, when it changes. */
static int syn_at(uint64_t now)
{
	const int over = syn_over(), speed = syn_speed();
	if (over <= 0) {
		sy.next = UINT64_MAX;
		return 0;
	}
	const uint64_t e = syn_elapsed(now);
	const int off = pv_syn_offset(e, over, speed);
	/* the next change: the scroll's next pixel, or its start, or the start again after the rest at the end */
	const uint64_t scroll = ((uint64_t)over * 1000u + (uint64_t)speed - 1) / (uint64_t)speed;
	const uint64_t cycle = PV_SYN_WAIT_MS + scroll + PV_SYN_END_MS, in = e % cycle, base = now - in;
	if (in < PV_SYN_WAIT_MS) sy.next = base + PV_SYN_WAIT_MS;
	else if (in < PV_SYN_WAIT_MS + scroll) sy.next = base + PV_SYN_WAIT_MS + (((uint64_t)off + 1) * 1000u + (uint64_t)speed - 1) / (uint64_t)speed;
	else sy.next = base + cycle;
	return off;
}

static void syn_paint(int off, int restore)
{
	const struct pp_rect *r = &sy.r;
	if (restore) pp_chrome_restore(r->x, r->y, r->w, r->h);
	const int lh = sy.font_h;
	const int first = off / lh;
	for (int i = first; i < sy.n; i++) {
		const int y = r->y + i * lh - off;
		if (y >= r->y + r->h) break;
		pp_text_rows(&pp_font_body, r->x, y, r->y, r->y + r->h, sy.text + sy.starts[i], sy.lens[i], sy.c);
	}
	sy.drawn = off;
}

/* The text's lines for the font and box in force: made again when either, or the text, changed. */
static void syn_lines(const char *text, size_t len)
{
	const int cols = sy.r.w / pp_font_body.w;
	if (sy.text && len == sy.len && !memcmp(text, sy.text, len) && cols == sy.cols && pp_font_body.w == sy.font_w &&
	    pp_font_body.h == sy.font_h)
		return;
	if (!sy.text || len != sy.len || memcmp(text, sy.text, len)) {
		free(sy.text);
		sy.text = malloc(len + 1);
		if (!sy.text) {
			sy.len = 0;
			sy.n = 0;
			return;
		}
		memcpy(sy.text, text, len);
		sy.text[len] = 0;
		sy.len = len;
	}
	sy.cols = cols;
	sy.font_w = pp_font_body.w;
	sy.font_h = pp_font_body.h;
	sy.n = pv_wrap(sy.text, sy.len, cols, sy.starts, sy.lens, SYN_LINES);
}

void pv_syn_begin(uint64_t now)
{
	sy.armed = 0;
	sy.now = now;
}

void pv_syn_draw(const struct pp_rect *r, const void *dir, int index, const char *text, size_t len, pp_px c)
{
	if (dir != sy.dir || index != sy.index) { /* the selection moved: the wait starts again */
		sy.dir = dir;
		sy.index = index;
		sy.t0 = sy.now;
	}
	sy.r = *r;
	sy.c = c;
	if (!text || !len || r->w < pp_font_body.w || r->h <= 0) {
		free(sy.text);
		sy.text = NULL;
		sy.len = 0;
		sy.n = 0;
		sy.armed = 1; /* its text may come (pv_syn_redraw) */
		sy.drawn = 0;
		return;
	}
	syn_lines(text, len);
	syn_paint(syn_at(sy.now), 0);
	sy.armed = 1;
}

void pv_syn_hide(void) { sy.armed = 0; }

uint64_t pv_syn_due(void)
{
#ifdef PP_HOST
	const char *v = getenv("PP_FAKE_SYNOPSIS_MS");
	if (!v || strcmp(v, "real")) return UINT64_MAX;
#endif
	return sy.armed && sy.n ? sy.next : UINT64_MAX;
}

int pv_syn_step(uint64_t now, int *x, int *y, int *w, int *h)
{
	if (!sy.armed || !sy.n || now < sy.next) return 0;
	const int off = syn_at(now);
	if (off == sy.drawn) return 0;
	syn_paint(off, 1);
	*x = sy.r.x;
	*y = sy.r.y;
	*w = sy.r.w;
	*h = sy.r.h;
	return 1;
}

int pv_syn_redraw(const char *text, size_t len, int *x, int *y, int *w, int *h)
{
	if (!sy.armed) return 0;
	if (text && len && sy.r.w >= pp_font_body.w && sy.r.h > 0) {
		syn_lines(text, len);
		syn_paint(syn_at(sy.now), 1);
	} else {
		pp_chrome_restore(sy.r.x, sy.r.y, sy.r.w, sy.r.h);
		free(sy.text);
		sy.text = NULL;
		sy.len = 0;
		sy.n = 0;
	}
	*x = sy.r.x;
	*y = sy.r.y;
	*w = sy.r.w;
	*h = sy.r.h;
	return 1;
}
