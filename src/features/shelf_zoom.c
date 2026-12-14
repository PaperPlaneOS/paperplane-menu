/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the frames of the Shelf's opening zoom (shelf_zoom.h). */
#include <stdlib.h>
#include <string.h>

#include "draw.h"
#include "gfx_rows.h"
#include "shelf_zoom.h"

/* Per row of p and q: the columns [lo, hi) where they differ (lo == hi: none); *y0, *y1 the rows with any. */
static int diff_spans(const pp_px *p, const pp_px *q, int16_t **plo, int16_t **phi, int *y0, int *y1)
{
	const int W = pp_screen.w, H = pp_screen.h;
	if (!*plo) *plo = malloc((size_t)H * sizeof **plo);
	if (!*phi) *phi = malloc((size_t)H * sizeof **phi);
	if (!*plo || !*phi) return -1;
	int16_t *los = *plo, *his = *phi;
	*y0 = H;
	*y1 = 0;
	for (int y = 0; y < H; y++) {
		const pp_px *a = p + (size_t)y * W, *b = q + (size_t)y * W;
		int lo = 0, hi = W;
		while (lo < W && a[lo] == b[lo]) lo++;
		while (hi > lo && a[hi - 1] == b[hi - 1]) hi--;
		los[y] = (int16_t)lo;
		his[y] = (int16_t)(hi > lo ? hi : lo);
		if (hi > lo) {
			if (y < *y0) *y0 = y;
			*y1 = y + 1;
		}
	}
	return 0;
}

int shelf_zoom_diff(struct shelf_zoom *z)
{
	if (diff_spans(z->a, z->b, &z->lo, &z->hi, &z->y0, &z->y1)) {
		shelf_zoom_free(z);
		return -1;
	}
	return 0;
}

int shelf_zoom_side_diff(struct shelf_zoom *z)
{
	if (!z->s || diff_spans(z->s, z->b, &z->slo, &z->shi, &z->sy0, &z->sy1)) {
		free(z->slo);
		free(z->shi);
		z->slo = z->shi = NULL;
		z->s = NULL;
		return -1;
	}
	return 0;
}

void shelf_zoom_free(struct shelf_zoom *z)
{
	free(z->lo);
	free(z->hi);
	free(z->slo);
	free(z->shi);
	z->lo = z->hi = z->slo = z->shi = NULL;
}

/* d = a (256 - k) + b k, over 256, a pixel's channels each in a lane of its own (the top byte stays 0). d may be a or b. */
static void mix_run(pp_px *d, const pp_px *a, const pp_px *b, int n, unsigned k)
{
	if (k >= 256) {
		if (d != b) memcpy(d, b, (size_t)n * sizeof *d);
		return;
	}
	if (!k) {
		if (d != a) memcpy(d, a, (size_t)n * sizeof *d);
		return;
	}
	const unsigned j = 256 - k;
	for (int i = 0; i < n; i++) {
		const uint32_t p = a[i], q = b[i];
		const uint32_t rb = (((p & 0xFF00FFu) * j + (q & 0xFF00FFu) * k) >> 8) & 0xFF00FFu;
		const uint32_t g = (((p & 0xFF00u) * j + (q & 0xFF00u) * k) >> 8) & 0xFF00u;
		d[i] = rb | g;
	}
}

/* One source of the sprite: a picture, its place on the screen this frame and its weight (0..256). */
struct src {
	const struct pp_img *img;
	int x0, y0, x1, y1, w;
	int *col; /* per column of the sprite's rectangle: the picture's column, -1 outside */
};

static int iround(float f)
{
	f += 0.5f;
	int i = (int)f;
	return (float)i > f ? i - 1 : i;
}

int shelf_zoom_draw(struct shelf_zoom *z, float e, int bg, int side, int icon_w, int label_w, int *ox, int *oy, int *ow, int *oh)
{
	const int W = pp_screen.w, H = pp_screen.h;
	*ox = *oy = *ow = *oh = 0;
	if (e < 0) e = 0;
	if (e > 1) e = 1;
	if (bg < 0) bg = 0;
	if (bg > 256) bg = 256;
	if (!z->s || side < 0) side = 0;
	if (side > 256) side = 256;
	/* The weights: the icon's share, the rest the cart's (labelled by label_w, else bare); a picture not made yet
	 * gives its share to the others. */
	const struct pp_img *icon = z->icon && z->icon->px ? z->icon : NULL;
	const struct pp_img *bare = z->bare && z->bare->px ? z->bare : NULL, *label = z->label && z->label->px ? z->label : NULL;
	int cart = icon ? 256 - icon_w : 256;
	if (!bare && !label) cart = 0;
	if (cart < 0) cart = 0;
	if (cart > 256) cart = 256;
	const int lw = !label ? 0 : !bare ? 256 : label_w < 0 ? 0 : label_w > 256 ? 256 : label_w;
	const int wl = cart * lw / 256, wb = cart - wl, wi = icon ? 256 - cart : 0;
	/* The motion: the bare cart's box at rest is scaled about its centre from the icon's rectangle to itself; every
	 * picture keeps its place in that box. */
	const float iw = icon ? (float)icon->w : (float)z->rw, ih = icon ? (float)icon->h : (float)z->rh;
	const float icx = icon ? (float)z->ix + iw / 2 : (float)z->rx + (float)z->rw / 2, icy = icon ? (float)z->iy + ih / 2 : (float)z->ry + (float)z->rh / 2;
	const float rcx = (float)z->rx + (float)z->rw / 2, rcy = (float)z->ry + (float)z->rh / 2;
	const float sx0 = z->rw > 0 ? iw / (float)z->rw : 1, sy0 = z->rh > 0 ? ih / (float)z->rh : 1;
	const float sx = sx0 + (1 - sx0) * e, sy = sy0 + (1 - sy0) * e;
	const float cx = icx + (rcx - icx) * e, cy = icy + (rcy - icy) * e;
	struct src s[3];
	int ns = 0;
	const struct { const struct pp_img *img; int x, y, w; } in[3] = {
		{ icon, z->rx, z->ry, wi }, { bare, z->bx, z->by, wb }, { label, z->lx, z->ly, wl } };
	int ux0 = W, uy0 = H, ux1 = 0, uy1 = 0;
	for (int k = 0; k < 3; k++) {
		if (!in[k].img || in[k].w <= 0) continue;
		const int rw = k ? in[k].img->w : z->rw, rh = k ? in[k].img->h : z->rh; /* the icon stands for the bare box */
		struct src *t = &s[ns++];
		t->img = in[k].img;
		t->w = in[k].w;
		t->x0 = iround(cx + ((float)in[k].x - rcx) * sx);
		t->y0 = iround(cy + ((float)in[k].y - rcy) * sy);
		t->x1 = iround(cx + ((float)(in[k].x + rw) - rcx) * sx);
		t->y1 = iround(cy + ((float)(in[k].y + rh) - rcy) * sy);
		if (t->x1 <= t->x0) t->x1 = t->x0 + 1;
		if (t->y1 <= t->y0) t->y1 = t->y0 + 1;
		if (t->x0 < ux0) ux0 = t->x0;
		if (t->y0 < uy0) uy0 = t->y0;
		if (t->x1 > ux1) ux1 = t->x1;
		if (t->y1 > uy1) uy1 = t->y1;
	}
	if (ux0 < 0) ux0 = 0;
	if (uy0 < 0) uy0 = 0;
	if (ux1 > W) ux1 = W;
	if (uy1 > H) uy1 = H;
	if (ux1 <= ux0 || uy1 <= uy0) ux0 = uy0 = ux1 = uy1 = 0;

	/* The background: b where the screens agree (only where a sprite was or is), the cross-fade where they differ:
	 * a into b, or, with the side carts showing, a into b with s mixed in by their share over s's columns (the
	 * cross-fade then runs over both spans: a and b agree between them). The first frame every row (pp_frame holds the
	 * home with its icon). */
	const int ry0 = z->whole ? 0 : z->y0, ry1 = z->whole ? H : z->y1;
	int dx0 = W, dy0 = H, dx1 = 0, dy1 = 0;
	for (int y = 0; y < H; y++) {
		int c0 = W, c1 = 0;
		if (z->whole) c0 = 0, c1 = W;
		if (y >= z->py0 && y < z->py1) {
			if (z->px0 < c0) c0 = z->px0;
			if (z->px1 > c1) c1 = z->px1;
		}
		if (y >= uy0 && y < uy1) {
			if (ux0 < c0) c0 = ux0;
			if (ux1 > c1) c1 = ux1;
		}
		int lo = W, hi = 0;
		if (y >= ry0 && y < ry1 && z->lo[y] < z->hi[y]) lo = z->lo[y], hi = z->hi[y];
		const int sides = z->s && (side || z->side_was) && y >= z->sy0 && y < z->sy1 && z->slo[y] < z->shi[y];
		if (c0 < 0) c0 = 0;
		if (c1 > W) c1 = W;
		if (c1 <= c0 && hi <= lo && !sides) continue;
		pp_px *row = pp_frame + (size_t)y * W;
		const pp_px *ar = z->a + (size_t)y * W, *br = z->b + (size_t)y * W;
		if (c1 > c0) memcpy(row + c0, br + c0, (size_t)(c1 - c0) * sizeof *row);
		int d0 = c1 > c0 ? c0 : W, d1 = c1 > c0 ? c1 : 0;
		if (sides) {
			const int slo = z->slo[y], shi = z->shi[y];
			if (slo < lo) lo = slo;
			if (shi > hi) hi = shi;
			memcpy(row + lo, br + lo, (size_t)(hi - lo) * sizeof *row);
			mix_run(row + slo, br + slo, z->s + (size_t)y * W + slo, shi - slo, (unsigned)side);
			mix_run(row + lo, ar + lo, row + lo, hi - lo, (unsigned)bg);
		} else if (hi > lo) {
			mix_run(row + lo, ar + lo, br + lo, hi - lo, (unsigned)bg);
		}
		if (hi > lo) {
			if (lo < d0) d0 = lo;
			if (hi > d1) d1 = hi;
		}
		if (d0 < dx0) dx0 = d0;
		if (d1 > dx1) dx1 = d1;
		if (y < dy0) dy0 = y;
		dy1 = y + 1;
	}

	/* The sprite: each source sampled by the nearest pixel, mixed by weight (premultiplied, a lane a channel), then
	 * blended over the background. */
	if (ux1 > ux0 && ns) {
		static int *cols;
		static uint32_t *line;
		static int have;
		const int n = ux1 - ux0;
		if (have < n) {
			free(cols);
			free(line);
			cols = malloc((size_t)n * 3 * sizeof *cols);
			line = malloc((size_t)n * sizeof *line);
			have = cols && line ? n : 0;
		}
		if (have >= n) {
			for (int k = 0; k < ns; k++) {
				struct src *t = &s[k];
				t->col = cols + (size_t)k * n;
				const int span = t->x1 - t->x0;
				for (int x = ux0; x < ux1; x++)
					t->col[x - ux0] = x >= t->x0 && x < t->x1 ? (int)((int64_t)(x - t->x0) * t->img->w / span) : -1;
			}
			for (int y = uy0; y < uy1; y++) {
				const uint32_t *srow[3];
				int any = 0;
				for (int k = 0; k < ns; k++) {
					const struct src *t = &s[k];
					srow[k] = NULL;
					if (y < t->y0 || y >= t->y1) continue;
					srow[k] = t->img->px + (size_t)((int64_t)(y - t->y0) * t->img->h / (t->y1 - t->y0)) * t->img->w;
					any = 1;
				}
				if (!any) continue;
				for (int i = 0; i < n; i++) {
					uint32_t ag = 0, rb = 0;
					for (int k = 0; k < ns; k++) {
						const int c = s[k].col[i];
						if (!srow[k] || c < 0) continue;
						const uint32_t p = srow[k][c], w = (uint32_t)s[k].w;
						ag += ((p >> 8) & 0x00FF00FFu) * w;
						rb += (p & 0x00FF00FFu) * w;
					}
					line[i] = (((ag >> 8) & 0x00FF00FFu) << 8) | ((rb >> 8) & 0x00FF00FFu);
				}
				pp_row_over(pp_frame + (size_t)y * W + ux0, line, n, 255);
			}
		}
		if (ux0 < dx0) dx0 = ux0;
		if (ux1 > dx1) dx1 = ux1;
		if (uy0 < dy0) dy0 = uy0;
		if (uy1 > dy1) dy1 = uy1;
	}
	z->px0 = ux0, z->py0 = uy0, z->px1 = ux1, z->py1 = uy1;
	z->whole = 0;
	z->side_was = side;
	if (dx1 <= dx0 || dy1 <= dy0) return 0;
	*ox = dx0, *oy = dy0, *ow = dx1 - dx0, *oh = dy1 - dy0;
	return 1;
}
