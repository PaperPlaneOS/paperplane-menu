/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: chrome (chrome.h). */
#include <string.h>

#include "chrome.h"
#include "draw.h"
#include "themev2.h"
#include "ui_colours.h"

/* The notched row's steps: two, each NOTCH_STEP px in and NOTCH_STEP px down. */
#define NOTCH_STEP 2
/* The rounded row's corners: SUB x SUB samples a pixel. */
#define SUB 4

static struct {
	int bars, line, line_px, row, border, scroll, logo;
} g_c = { THM_BARS_FILLED, THM_LINE_SOLID, 0, THM_ROW_BAR, 0, THM_SCROLL_BAR, THM_LOGO_ON };

static const uint32_t *g_bg;
static int g_bg_w, g_bg_h, g_bg_tile;

void pp_chrome_use(const struct pp_thm *t)
{
	static struct pp_thm hangar;
	static int have;
	if (!t) {
		if (!have) {
			thm_hangar(&hangar, 0);
			have = 1;
		}
		t = &hangar;
	}
	g_c.bars = t->v[THM_BARS];
	g_c.line = t->v[THM_TITLE_LINE];
	g_c.line_px = t->v[THM_TITLE_LINE_PX];
	g_c.row = t->v[THM_ROW];
	g_c.border = t->v[THM_BORDER];
	g_c.scroll = t->v[THM_SCROLL];
	g_c.logo = t->v[THM_TITLE_LOGO];
}

void pp_chrome_background_use(const uint32_t *px, int w, int h, int tile)
{
	/* A picture of another size than the screen's is not drawn (the converter makes it the screen's). */
	if (px && (w <= 0 || h <= 0 || (!tile && (w != pp_screen.w || h != pp_screen.h)))) px = NULL;
	g_bg = px;
	g_bg_w = px ? w : 0;
	g_bg_h = px ? h : 0;
	g_bg_tile = px ? tile != 0 : 0;
}

int pp_chrome_has_picture(void) { return g_bg != NULL; }

const uint32_t *pp_chrome_picture(int *w, int *h, int *tile)
{
	*w = g_bg_w;
	*h = g_bg_h;
	*tile = g_bg_tile;
	return g_bg;
}

/* Row y's pixels x .. x + w - 1 of the background into d (all inside the screen). */
static void bg_span(pp_px *d, int x, int y, int w)
{
	if (!g_bg) {
		const pp_px c = ROLE.background;
		for (int i = 0; i < w; i++) d[i] = c;
		return;
	}
	if (!g_bg_tile) {
		memcpy(d, g_bg + (size_t)y * (size_t)g_bg_w + (size_t)x, (size_t)w * sizeof *d);
		return;
	}
	const uint32_t *row = g_bg + (size_t)(y % g_bg_h) * (size_t)g_bg_w;
	int tx = x % g_bg_w;
	while (w > 0) {
		int n = g_bg_w - tx < w ? g_bg_w - tx : w;
		memcpy(d, row + tx, (size_t)n * sizeof *d);
		d += n;
		w -= n;
		tx = 0;
	}
}

void pp_chrome_background(void)
{
	const int W = pp_screen.w, H = pp_screen.h;
	if (!g_bg) {
		pp_fill(0, 0, W, H, ROLE.background);
		return;
	}
	if (!g_bg_tile) { /* the screen's size: one copy */
		memcpy(pp_frame, g_bg, (size_t)W * (size_t)H * sizeof *pp_frame);
		return;
	}
	/* A tile: its first rows across the screen once, then whole tile-high bands copied from them. */
	const int band = g_bg_h < H ? g_bg_h : H;
	for (int y = 0; y < band; y++) bg_span(pp_frame + (size_t)y * (size_t)W, 0, y, W);
	for (int y = band; y < H; y += band) {
		int n = H - y < band ? H - y : band;
		memcpy(pp_frame + (size_t)y * (size_t)W, pp_frame, (size_t)n * (size_t)W * sizeof *pp_frame);
	}
}

void pp_chrome_restore(int x, int y, int w, int h)
{
	const int W = pp_screen.w, H = pp_screen.h;
	if (x < 0) { w += x; x = 0; }
	if (y < 0) { h += y; y = 0; }
	if (x + w > W) w = W - x;
	if (y + h > H) h = H - y;
	if (w <= 0 || h <= 0) return;
	if (!g_bg) {
		pp_fill(x, y, w, h, ROLE.background);
		return;
	}
	for (int r = y; r < y + h; r++) bg_span(pp_frame + (size_t)r * (size_t)W + x, x, r, w);
}

pp_px pp_chrome_under(int x, int y)
{
	if (!g_bg) return ROLE.background;
	if (g_bg_tile) return g_bg[(size_t)(y % g_bg_h) * (size_t)g_bg_w + (size_t)(x % g_bg_w)] & 0xFFFFFFu;
	return g_bg[(size_t)y * (size_t)g_bg_w + (size_t)x] & 0xFFFFFFu;
}

void pp_chrome_bar(int x, int y, int w, int h)
{
	if (g_c.bars == THM_BARS_FILLED) pp_fill(x, y, w, h, ROLE.panel);
}

void pp_chrome_bar_inside(int x, int y, int w, int h)
{
	if (g_c.bars == THM_BARS_FILLED) pp_fill(x, y, w, h, ROLE.panel);
	else pp_chrome_restore(x, y, w, h);
}

pp_px pp_chrome_bar_colour(int x, int y, int w, int h)
{
	if (g_c.bars == THM_BARS_FILLED) return ROLE.panel;
	int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y, x1 = x + w > pp_screen.w ? pp_screen.w : x + w, y1 = y + h > pp_screen.h ? pp_screen.h : y + h;
	if (x0 >= x1 || y0 >= y1) return ROLE.background;
	uint64_t sum[3] = { 0, 0, 0 };
	for (int j = y0; j < y1; j++)
		for (int i = x0; i < x1; i++) {
			pp_px c = pp_chrome_under(i, j);
			sum[0] += c >> 16 & 0xFF;
			sum[1] += c >> 8 & 0xFF;
			sum[2] += c & 0xFF;
		}
	const uint64_t n = (uint64_t)(x1 - x0) * (uint64_t)(y1 - y0);
	return (pp_px)(sum[0] / n << 16 | sum[1] / n << 8 | sum[2] / n);
}

/* The line's height, drawn or not. */
static int line_h(int layout_h) { return g_c.line_px > 0 ? g_c.line_px : layout_h; }

int pp_chrome_border_px(void) { return g_c.border; }

int pp_chrome_logo(void) { return g_c.logo; }

int pp_chrome_title_line_h(int layout_h) { return g_c.line == THM_LINE_NONE ? 0 : line_h(layout_h); }

int pp_chrome_dot(int i, int h) { return h > 0 && i >= 0 && i % (2 * h) < h; }

/* A line from x0 to x1 (exclusive), rows y .. y + h - 1: solid, or dotted from x0 (whole squares only). */
static void line(int x0, int x1, int y, int h, int dotted)
{
	if (x1 <= x0 || h <= 0) return;
	if (!dotted) {
		pp_fill(x0, y, x1 - x0, h, ROLE.title_line);
		return;
	}
	for (int x = x0; x + h <= x1; x += 2 * h) pp_fill(x, y, h, h, ROLE.title_line);
}

void pp_chrome_title_line(int x, int y, int w, int h, int layout_h)
{
	if (g_c.line == THM_LINE_NONE) return;
	const int lh = line_h(layout_h);
	line(x, x + w, y + h - lh, lh, g_c.line == THM_LINE_DOTTED);
}

void pp_chrome_tab_line(int x0, int x1, int y1, int layout_h)
{
	const int lh = line_h(layout_h);
	line(x0, x1, y1 - lh, lh, g_c.line == THM_LINE_DOTTED);
}

/* The rounded row's corner: the coverage of pixel (i, j) of a corner r x r square, (0, 0) its outer corner, by a
 * quarter circle of radius r centred on (r, r). */
static int corner_cover(int r, int i, int j)
{
	int in = 0;
	for (int sy = 0; sy < SUB; sy++)
		for (int sx = 0; sx < SUB; sx++) {
			/* The sample's distance from the centre, in 1/(2 SUB) pixel units. */
			int dx = 2 * SUB * r - (2 * SUB * i + 2 * sx + 1), dy = 2 * SUB * r - (2 * SUB * j + 2 * sy + 1);
			if ((long)dx * dx + (long)dy * dy <= (long)(2 * SUB * r) * (2 * SUB * r)) in++;
		}
	return in * 256 / (SUB * SUB);
}

static int radius(int w, int h)
{
	int r = h / 4;
	return r > w / 2 ? w / 2 : r;
}

int pp_chrome_row_cover(int shape, int w, int h, int i, int j)
{
	if (i < 0 || j < 0 || i >= w || j >= h) return 0;
	/* Distances from the nearest side, across and down. */
	const int ci = i < w - 1 - i ? i : w - 1 - i, cj = j < h - 1 - j ? j : h - 1 - j;
	if (shape == THM_ROW_NOTCHED && w >= 4 * NOTCH_STEP && h >= 4 * NOTCH_STEP) {
		const int cut = cj < NOTCH_STEP ? 2 * NOTCH_STEP : cj < 2 * NOTCH_STEP ? NOTCH_STEP : 0;
		return ci < cut ? 0 : 256;
	}
	if (shape == THM_ROW_ROUNDED) {
		const int r = radius(w, h);
		if (r > 0 && ci < r && cj < r) return corner_cover(r, ci, cj);
	}
	return 256;
}

/* c at coverage k (0..256) over the frame's pixel p. */
static pp_px over(pp_px p, pp_px c, unsigned k)
{
	pp_px out = 0;
	for (int sh = 0; sh <= 16; sh += 8)
		out |= ((((c >> sh) & 0xFF) * k + ((p >> sh) & 0xFF) * (256 - k)) >> 8) << sh;
	return out;
}

void pp_chrome_row(int x, int y, int w, int h)
{
	const pp_px c = ROLE.selected_row;
	if (g_c.row == THM_ROW_BAR || w <= 0 || h <= 0) {
		pp_fill(x, y, w, h, c);
		return;
	}
	/* The corners' rows pixel by pixel, the rows between them as one fill. */
	const int band = g_c.row == THM_ROW_NOTCHED ? 2 * NOTCH_STEP : radius(w, h);
	const int W = pp_screen.w, H = pp_screen.h;
	for (int j = 0; j < h; j++) {
		if (j == band && h - band > band) {
			pp_fill(x, y + band, w, h - 2 * band, c);
			j = h - band - 1;
			continue;
		}
		const int yy = y + j;
		if (yy < 0 || yy >= H) continue;
		for (int i = 0; i < w; i++) {
			const int xx = x + i;
			if (xx < 0 || xx >= W) continue;
			const int k = pp_chrome_row_cover(g_c.row, w, h, i, j);
			pp_px *p = &pp_frame[(size_t)yy * (size_t)W + (size_t)xx];
			if (k >= 256) *p = c;
			else if (k > 0) *p = over(*p, c, (unsigned)k);
		}
	}
}

void pp_chrome_scroll(int x, int y, int w, int h)
{
	if (g_c.scroll == THM_SCROLL_BAR) pp_fill(x, y, w, h, ROLE.line);
}

void pp_chrome_border(int x, int y, int w, int h)
{
	const int b = g_c.border;
	if (b <= 0) return;
	const pp_px c = ROLE.border;
	pp_fill(x - b, y - b, w + 2 * b, b, c);
	pp_fill(x - b, y + h, w + 2 * b, b, c);
	pp_fill(x - b, y, b, h, c);
	pp_fill(x + w, y, b, h, c);
}

void pp_chrome_dialog(int x, int y, int w, int h)
{
	pp_chrome_border(x, y, w, h);
	pp_fill(x, y, w, h, ROLE.panel);
}

/* c at share k over the frame in a rectangle, clipped to the screen. */
static void fill_over(int x, int y, int w, int h, pp_px c, unsigned k)
{
	const int W = pp_screen.w, H = pp_screen.h;
	if (x < 0) { w += x; x = 0; }
	if (y < 0) { h += y; y = 0; }
	if (x + w > W) w = W - x;
	if (y + h > H) h = H - y;
	if (w <= 0 || h <= 0) return;
	for (int r = y; r < y + h; r++) {
		pp_px *p = pp_frame + (size_t)r * (size_t)W + x;
		for (int i = 0; i < w; i++) p[i] = over(p[i], c, k);
	}
}

void pp_chrome_ring_over(int x, int y, int w, int h, int t, pp_px c, unsigned k)
{
	if (t <= 0) return;
	if (k > 256) k = 256;
	fill_over(x - t, y - t, w + 2 * t, t, c, k);
	fill_over(x - t, y + h, w + 2 * t, t, c, k);
	fill_over(x - t, y, t, h, c, k);
	fill_over(x + w, y, t, h, c, k);
}
