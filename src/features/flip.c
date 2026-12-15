/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: Flip's geometry and the drawing of one cart (flip.h). */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "flip.h"
#include "gfx_rows.h"
#include "shelfv.h"

#define PI_F 3.14159265f

/* ---- the layout ---- */

static float side_angle(void) { return FLIP_ANGLE_DEG * PI_F / 180.0f; }

float flip_outer_x(float x, float w, float thick, int side)
{
	const float sgn = side < 0 ? -1.0f : 1.0f, turn = -sgn * side_angle(), c = cosf(turn), s = sinf(turn), P = FLIP_PERSPECTIVE;
	const float hw = w * FLIP_SIDE / 2;
	float best = sgn > 0 ? -1e9f : 1e9f;
	for (int k = 0; k < 2; k++) { /* the face's outer corner, the back of the thickness */
		const float z = k ? -thick * FLIP_SIDE : 0, xl = sgn * hw;
		const float x2 = xl * c + z * s, z2 = -xl * s + z * c, X = x + x2 * P / (P - z2);
		best = sgn > 0 ? fmaxf(best, X) : fminf(best, X);
	}
	return best;
}

/* One stack's centres from the screen's middle (positive outwards), its places 1..FLIP_REACH, at spread extra a
 * spacing. */
static void stack_x(const struct flip_dim *dim, int sgn, float spread, float *x)
{
	const float a = side_angle(), c0 = cosf(a), s0 = sinf(a);
	const struct flip_dim *m = &dim[FLIP_REACH];
	x[1] = m->w / 2 + FLIP_GAP + dim[FLIP_REACH + sgn].w * FLIP_SIDE * c0 / 2;
	for (int j = 1; j < FLIP_REACH; j++) {
		const struct flip_dim *front = &dim[FLIP_REACH + sgn * j], *back = &dim[FLIP_REACH + sgn * (j + 1)];
		const float least = fmaxf(FLIP_SPACING_MIN, front->thick * FLIP_SIDE * s0 + back->w * FLIP_SIDE * c0 * back->share);
		x[j + 1] = x[j] + least + spread;
	}
}

void flip_row_solve(struct flip_row *r, int screen_w, const struct flip_dim *dim)
{
	memset(r, 0, sizeof *r);
	const float half = (float)screen_w / 2, goal = half - FLIP_MARGIN; /* the outer edge's reach from the middle */
	for (int side = 0; side < 2; side++) {
		const int sgn = side ? 1 : -1;
		float x[FLIP_REACH + 1];
		/* how far out the outer edge of place j reaches, at a spread */
#define REACH_AT(j) (sgn * (flip_outer_x(half + sgn * x[j], dim[FLIP_REACH + sgn * (j)].w, dim[FLIP_REACH + sgn * (j)].thick, sgn) - half))
		int shown = FLIP_COUNT;
		float spread = 0;
		stack_x(dim, sgn, 0, x);
		if (REACH_AT(FLIP_COUNT) >= goal) { /* no room at the least spacing: fewer carts, not packed closer */
			while (shown > 1 && REACH_AT(shown) > goal) shown--;
		} else {
			float lo = 0, hi = 400;
			for (int it = 0; it < 40; it++) {
				spread = (lo + hi) / 2;
				stack_x(dim, sgn, spread, x);
				if (REACH_AT(FLIP_COUNT) > goal) hi = spread;
				else lo = spread;
			}
			spread = lo;
			stack_x(dim, sgn, spread, x);
		}
#undef REACH_AT
		r->shown[side] = shown;
		r->spread[side] = spread;
		for (int j = 1; j <= FLIP_REACH; j++) {
			r->x[FLIP_REACH + sgn * j] = (float)sgn * x[j];
			r->vis[FLIP_REACH + sgn * j] = j <= shown ? 1.0f : 0.0f;
		}
	}
	r->vis[FLIP_REACH] = 1;
}

void flip_pose_at(const struct flip_row *a, const struct flip_row *b, float t, int k, int screen_w, float cy, struct flip_pose *p)
{
	/* The cart is at k around s and at k - 1 around s + 1. */
	const int ia = FLIP_REACH + k, ib = FLIP_REACH + k - 1;
	const int ina = ia >= 0 && ia <= 2 * FLIP_REACH, inb = ib >= 0 && ib <= 2 * FLIP_REACH;
	const float xa = ina ? a->x[ia] : 0, xb = inb ? b->x[ib] : xa;
	const float va = ina ? a->vis[ia] : 0, vb = inb ? b->vis[ib] : 0;
	const float d = (float)k - t, ad = fabsf(d), sgn = d < 0 ? -1.0f : 1.0f;
	p->x = (float)screen_w / 2 + (ina ? xa : xb) * (1 - t) + xb * t;
	p->y = cy;
	p->vis = va * (1 - t) + vb * t;
	if (t <= 0) p->vis = va;
	const float m = fminf(1.0f, ad);
	p->turn = -sgn * m * side_angle();
	p->scale = 1 + (FLIP_SIDE - 1) * m;
	p->dim = fminf(FLIP_DIM_MAX, ad < 1 ? ad * FLIP_DIM : FLIP_DIM + (ad - 1) * FLIP_DIM_STEP);
}

/* ---- the cart's model ---- */

uint32_t flip_edge_colour(const struct pp_img *p, int side)
{
	const int w = p->w, h = p->h;
	int bw = (int)lroundf((float)w * 0.03f);
	if (bw < 2) bw = 2;
	const int in = (int)lroundf((float)w * 0.01f), x0 = side < 0 ? in : w - in - bw;
	const int y0 = (int)lroundf((float)h * 0.3f), bh = (int)lroundf((float)h * 0.4f);
	uint64_t r = 0, g = 0, b = 0, n = 0;
	for (int y = y0; y < y0 + bh && y < h; y++)
		for (int x = x0 < 0 ? 0 : x0; x < x0 + bw && x < w; x++) {
			const uint32_t c = p->px[(size_t)y * w + x];
			if ((c >> 24) <= 250) continue;
			r += (c >> 16) & 255, g += (c >> 8) & 255, b += c & 255, n++;
		}
	if (!n) return 0x787878u;
	return (uint32_t)((r + n / 2) / n) << 16 | (uint32_t)((g + n / 2) / n) << 8 | (uint32_t)((b + n / 2) / n);
}

void flip_row_colours(const struct pp_img *p, int side, uint32_t *out, int h)
{
	for (int oy = 0; oy < h; oy++) {
		const int y = p->h > 0 ? (int)((int64_t)oy * p->h / h) : 0;
		uint32_t r = 0, g = 0, b = 0, n = 0;
		for (int i = 0, x = side < 0 ? 0 : p->w - 1; i < p->w && n < 4; i++, x += side < 0 ? 1 : -1) {
			const uint32_t c = p->px[(size_t)y * p->w + x];
			if ((c >> 24) < 200) {
				if (n) break;
				continue;
			}
			r += (c >> 16) & 255, g += (c >> 8) & 255, b += c & 255, n++;
		}
		out[oy] = n ? (r / n) << 16 | (g / n) << 8 | (b / n) : 0;
	}
}

/* Whether face pixel (x, y) is in the recess: below the slanted line from the side's (0, y0) to (x1, y1), at either
 * side, out to the edge. */
static int in_recess(const struct flip_cart *c, int x, int y)
{
	if (!c->wall) return 0;
	const float fx = (float)x + 0.5f, fy = (float)y + 0.5f, w = (float)c->face.w;
	const float ex = fx < w / 2 ? fx : w - fx; /* in from the nearer side */
	if (ex >= c->recess_x1) return 0;
	return fy >= c->recess_y0 + (c->recess_y1 - c->recess_y0) * ex / c->recess_x1;
}

/* The outline's runs down each column (v 1: the recess cut out). 0, or -1. */
static int make_runs(struct flip_cart *c, int v)
{
	const int w = c->face.w, h = c->face.h;
	size_t n = 0;
	for (int pass = 0; pass < 2; pass++) {
		if (pass) {
			c->run_at[v] = malloc((size_t)(w + 1) * sizeof *c->run_at[v]);
			c->runs[v] = malloc((n ? n : 1) * 2 * sizeof *c->runs[v]);
			if (!c->run_at[v] || !c->runs[v] || n > 65535) return -1;
			n = 0;
		}
		for (int x = 0; x < w; x++) {
			if (pass) c->run_at[v][x] = (uint16_t)n;
			int y = 0;
			while (y < h) {
				while (y < h && ((c->face.px[(size_t)y * w + x] >> 24) < 128 || (v && in_recess(c, x, y)))) y++;
				if (y >= h) break;
				const int y0 = y;
				while (y < h && (c->face.px[(size_t)y * w + x] >> 24) >= 128 && !(v && in_recess(c, x, y))) y++;
				if (pass) {
					c->runs[v][2 * n] = (int16_t)y0;
					c->runs[v][2 * n + 1] = (int16_t)y;
				}
				n++;
			}
		}
		if (pass) c->run_at[v][w] = (uint16_t)n;
	}
	return 0;
}

void flip_cart_free(struct flip_cart *c)
{
	pp_img_free(&c->face);
	pp_img_free(&c->face_left);
	for (int v = 0; v < 2; v++) {
		free(c->rows[v]);
		free(c->run_at[v]);
		free(c->runs[v]);
	}
	memset(c, 0, sizeof *c);
}

int flip_cart_make(struct flip_cart *c, struct pp_img *face, float thick, int edge, const uint32_t body[2], uint32_t *rows[2],
                   int mirror_w, float recess_y0, float recess_x1, float recess_y1, float wall_share)
{
	memset(c, 0, sizeof *c);
	c->face = *face;
	memset(face, 0, sizeof *face);
	c->rows[0] = rows ? rows[0] : NULL;
	c->rows[1] = rows ? rows[1] : NULL;
	c->body[0] = body[0];
	c->body[1] = body[1];
	c->edge = edge;
	c->thick = thick >= 0.5f ? thick : 0;
	if (c->thick > 0) {
		int n = (int)ceilf(c->thick / FLIP_LAYER_PX);
		c->layers = n < 2 ? 2 : n > FLIP_LAYERS_MAX ? FLIP_LAYERS_MAX : n;
	}
	if (wall_share > 0 && recess_x1 >= 1 && c->layers) {
		c->recess_y0 = recess_y0;
		c->recess_x1 = recess_x1;
		c->recess_y1 = recess_y1;
		int k = (int)lroundf((float)c->layers * wall_share);
		c->wall = k < 1 ? 1 : k;
	}
	if (!c->face.px || make_runs(c, 0) || (c->wall && make_runs(c, 1))) {
		flip_cart_free(c);
		return -1;
	}
	const int w = c->face.w, h = c->face.h;
	if (mirror_w > 0) { /* the left strip replaced by the right one, mirrored, but in the recess */
		c->mirror_w = mirror_w > w / 2 ? w / 2 : mirror_w;
		struct pp_img *m = &c->face_left;
		m->w = w, m->h = h, m->opaque = c->face.opaque;
		m->px = malloc((size_t)w * h * sizeof *m->px);
		if (!m->px) {
			flip_cart_free(c);
			return -1;
		}
		memcpy(m->px, c->face.px, (size_t)w * h * sizeof *m->px);
		for (int y = 0; y < h; y++)
			for (int x = 0; x < c->mirror_w; x++)
				if (!in_recess(c, x, y)) m->px[(size_t)y * w + x] = c->face.px[(size_t)y * w + (w - 1 - x)];
	}
	return 0;
}

/* ---- drawing ---- */

/* A layer's light (1 the body colour) and its width against the face's, for its depth f (0 the face, 1 the back). */
static void layer_look(const struct flip_cart *c, float f, float *light, float *sx)
{
	*light = 1;
	*sx = 1;
	if (c->edge == SHF_EDGE_ROUND) {
		/* The side leaves the face at its full width and curves in over the back 70 % (a quarter round); the light
		 * catches it just past the face and falls off. */
		const float g = fmaxf(0.0f, (f - 0.3f) / 0.7f);
		const float inset = c->thick * 0.6f * (1 - sqrtf(fmaxf(0.0f, 1 - g * g)));
		*sx = 1 - 2 * inset / (float)c->face.w;
		*light = roundf((1 + 0.07f * sinf(PI_F * fminf(1.0f, f / 0.45f)) - 0.28f * powf(g, 1.4f)) * 50) / 50;
	} else if (c->edge == SHF_EDGE_BAND) {
		/* A bright band just behind the face (its rounded front edge), a fine seam, then a plain, slightly shaded side. */
		const float l = f < 0.1f ? 1.1f - f * 1.2f : f < 0.14f ? 0.84f : 0.95f;
		*light = roundf(l * 50) / 50;
	}
}

static uint32_t shade(uint32_t rgb, int mul) /* mul 0..65536: 65536 = x1 */
{
	uint32_t out = 0;
	for (int k = 0; k < 3; k++) {
		uint32_t ch = ((rgb >> (8 * k)) & 255) * (uint32_t)mul >> 16;
		out |= (ch > 255 ? 255 : ch) << (8 * k);
	}
	return out;
}

static inline uint32_t blend_px(uint32_t d, uint32_t c, int op) /* opaque colour c at op 0..256 over d */
{
	if (op >= 256) return c;
	uint32_t out = 0;
	for (int k = 0; k < 3; k++) {
		const int dc = (int)((d >> (8 * k)) & 255), cc = (int)((c >> (8 * k)) & 255);
		out |= (uint32_t)(dc + (((cc - dc) * op) >> 8)) << (8 * k);
	}
	return out;
}

/* Up to MAX_IV covered row intervals in one column. */
#define MAX_IV 16
struct cover { int n; int a[MAX_IV], b[MAX_IV]; };

static void cover_add(struct cover *cv, int a, int b)
{
	/* merged into the sorted list */
	int na[MAX_IV + 1], nb[MAX_IV + 1], n = 0, placed = 0;
	for (int i = 0; i < cv->n; i++) {
		if (cv->b[i] < a) {
			na[n] = cv->a[i], nb[n++] = cv->b[i];
		} else if (cv->a[i] > b) {
			if (!placed) na[n] = a, nb[n++] = b, placed = 1;
			na[n] = cv->a[i], nb[n++] = cv->b[i];
		} else {
			if (cv->a[i] < a) a = cv->a[i];
			if (cv->b[i] > b) b = cv->b[i];
		}
	}
	if (!placed) na[n] = a, nb[n++] = b;
	if (n > MAX_IV) { /* too many pieces: the last two joined, the rows between them counted as covered */
		n = MAX_IV;
		nb[MAX_IV - 1] = nb[MAX_IV];
	}
	cv->n = n;
	memcpy(cv->a, na, (size_t)n * sizeof *na);
	memcpy(cv->b, nb, (size_t)n * sizeof *nb);
}

struct cam { float cx, cy, c, s, sc, P; };

/* The face column (u) a screen column's centre dx from the centre shows at depth wd (screen px behind the face plane,
 * negative), and the vertical scale there (screen px a face row). 0 when the column is past the horizon. */
static int column_at(const struct cam *k, float dx, float wd, float *U, float *vs)
{
	const float den = dx * k->s - k->P * k->c;
	if (fabsf(den) < 1e-4f) return 0;
	*U = (wd * k->s * k->P - dx * (k->P - wd * k->c)) / den;
	const float z = -*U * k->s + wd * k->c;
	if (k->P - z <= 1) return 0;
	*vs = k->sc * k->P / (k->P - z);
	return 1;
}

/* Packed premultiplied pixels mixed: a at 256 - w, b at w (w 0..256), each channel to 8 bits. */
static inline uint32_t lerp_px(uint32_t a, uint32_t b, uint32_t w)
{
	const uint32_t iw = 256 - w;
	const uint32_t rb = (((a & 0xFF00FFu) * iw + (b & 0xFF00FFu) * w) >> 8) & 0xFF00FFu;
	const uint32_t ag = ((((a >> 8) & 0xFF00FFu) * iw + ((b >> 8) & 0xFF00FFu) * w)) & 0xFF00FF00u;
	return rb | ag;
}

/* A packed pixel's channels times m (0..256). */
static inline uint32_t scale_px(uint32_t p, uint32_t m)
{
	return ((((p & 0xFF00FFu) * m) >> 8) & 0xFF00FFu) | ((((p >> 8) & 0xFF00FFu) * m) & 0xFF00FF00u);
}

/* The face's columns [ua, ub) (face px, may reach past its edges: transparent there) averaged into col[1..h]
 * (premultiplied, packed; col[0] and col[h + 1] stay clear): an area average where the span is a column or more, else
 * a blend of the two nearest (quality 1: the nearest). */
static void face_column(const struct pp_img *f, float ua, float ub, int quality, uint32_t *col, uint32_t *acc)
{
	const int w = f->w, h = f->h;
	uint32_t *out = col + 1;
	if (ub - ua < 1) {
		const float m = (ua + ub) / 2 - 0.5f;
		int x0 = (int)floorf(m);
		uint32_t wt = (uint32_t)((m - (float)x0) * 256);
		if (quality < 2) {
			if (wt >= 128) x0++;
			wt = 0;
		}
		const int in0 = x0 >= 0 && x0 < w, in1 = wt && x0 + 1 >= 0 && x0 + 1 < w;
		const uint32_t *p0 = f->px + (in0 ? x0 : 0), *p1 = f->px + (in1 ? x0 + 1 : 0);
		for (int y = 0; y < h; y++, p0 += w, p1 += w) out[y] = lerp_px(in0 ? *p0 : 0, in1 ? *p1 : 0, wt);
		return;
	}
	/* The area average: each column's share of the span, the four channels summed apart. */
	memset(acc, 0, (size_t)h * 4 * sizeof *acc);
	const float span = ub - ua;
	uint32_t total = 0;
	for (int x = (int)floorf(ua); (float)x < ub; x++) {
		const float lo = fmaxf(ua, (float)x), hi = fminf(ub, (float)x + 1);
		if (hi <= lo) continue;
		const uint32_t wt = (uint32_t)((hi - lo) / span * 240 + 0.5f); /* the sum stays below 256: 16 bits a channel */
		total += wt;
		if (!wt || x < 0 || x >= w) continue;
		const uint32_t *p = f->px + x;
		for (int y = 0; y < h; y++, p += w) {
			if (!*p) continue;
			uint32_t *o = acc + 4 * y;
			o[0] += (*p & 0xFF00FFu) * wt;
			o[1] += ((*p >> 8) & 0xFF00FFu) * wt;
		}
	}
	if (!total) total = 1;
	for (int y = 0; y < h; y++) {
		const uint32_t *o = acc + 4 * y;
		/* per channel: (sum + total / 2) / total, the two channels of each word apart */
		const uint32_t r = ((o[0] >> 16) + total / 2) / total, b = ((o[0] & 0xFFFFu) + total / 2) / total;
		const uint32_t a = ((o[1] >> 16) + total / 2) / total, g = ((o[1] & 0xFFFFu) + total / 2) / total;
		out[y] = (a > 255 ? 255 : a) << 24 | (r > 255 ? 255 : r) << 16 | (g > 255 ? 255 : g) << 8 | (b > 255 ? 255 : b);
	}
}

static void draw_at(const struct flip_cart *c, const struct cam *k, float dim, float vis, const struct flip_target *t, int left_mix,
                    int quality)
{
	const int w = c->face.w, h = c->face.h, side = k->s > 0 ? 0 : 1; /* turned right edge away: the left stack */
	const int dimmul = (int)((1 - dim) * 65536 + 0.5f), op = (int)(vis * 256 + 0.5f);
	if (op <= 0 || !c->face.px) return;
	int bx, bw, bh;
	{
		/* the columns to look at: the cart's box from its centre */
		struct cam kk = *k;
		float minx = 1e9f, maxx = -1e9f;
		const int n = c->layers;
		for (int i = 0; i <= n; i++) {
			float light, sx;
			layer_look(c, n ? (float)i / (float)n : 0, &light, &sx);
			const float wd = n ? -kk.sc * c->thick * (float)i / (float)n : 0;
			for (int e = -1; e <= 1; e += 2) {
				const float U = kk.sc * sx * (float)e * (float)w / 2;
				const float x2 = U * kk.c + wd * kk.s, z2 = -U * kk.s + wd * kk.c;
				const float X = x2 * kk.P / (kk.P - z2);
				minx = fminf(minx, X), maxx = fmaxf(maxx, X);
			}
			if (!n) break;
		}
		bx = (int)floorf(k->cx + minx) - 1;
		bw = (int)ceilf(k->cx + maxx) + 1 - bx;
		bh = t->y1 - t->y0;
	}
	int x0 = bx < t->x0 ? t->x0 : bx, x1 = bx + bw > t->x1 ? t->x1 : bx + bw;
	if (x1 <= x0 || bh <= 0) return;
	static uint32_t *colbuf, *colbuf2, *acc;
	static int colcap;
	if (h + 2 > colcap) {
		free(colbuf);
		free(colbuf2);
		free(acc);
		colbuf = calloc((size_t)(h + 2), sizeof *colbuf);
		colbuf2 = calloc((size_t)(h + 2), sizeof *colbuf2);
		acc = malloc((size_t)h * 4 * sizeof *acc);
		colcap = colbuf && colbuf2 && acc ? h + 2 : 0;
		if (!colcap) return;
	}
	colbuf[0] = colbuf2[0] = colbuf[h + 1] = colbuf2[h + 1] = 0;
	const int n = c->layers;
	float lights[FLIP_LAYERS_MAX + 1], sxs[FLIP_LAYERS_MAX + 1];
	for (int i = 1; i <= n; i++) layer_look(c, (float)i / (float)n, &lights[i], &sxs[i]);
	const int strip = left_mix > 0 && c->face_left.px && c->mirror_w > 0;
	for (int X = x0; X < x1; X++) {
		pp_px *colp = t->px + X;
		const float dx = (float)X + 0.5f - k->cx;
		/* The thickness: the layers nearest first, each where none nearer covers. */
		struct cover cv = { 0 };
		for (int i = 1; i <= n; i++) {
			const float wd = -k->sc * c->thick * (float)i / (float)n;
			float U, vs;
			if (!column_at(k, dx, wd, &U, &vs)) continue;
			const float u = U / (k->sc * sxs[i]) + (float)w / 2;
			const int col = (int)floorf(u);
			if (col < 0 || col >= w) continue;
			const int v = c->wall && i < c->wall ? 1 : 0;
			const int light = (int)(lights[i] * 65536 + 0.5f);
			uint32_t flat = c->rows[side] ? 0 : shade(shade(c->body[side], light), dimmul);
			const int wall = c->wall && i == c->wall;
			for (int r = c->run_at[v][col]; r < c->run_at[v][col + 1]; r++) {
				const float r0 = c->runs[v][2 * r], r1 = c->runs[v][2 * r + 1];
				int ya = (int)ceilf(k->cy + (r0 - (float)h / 2) * vs - 0.5f), yb = (int)ceilf(k->cy + (r1 - (float)h / 2) * vs - 0.5f);
				if (ya < t->y0) ya = t->y0;
				if (yb > t->y1) yb = t->y1;
				if (yb <= ya) continue;
				/* the parts of [ya, yb) no nearer layer covers */
				int at = ya;
				for (int j = 0; j <= cv.n && at < yb; j++) {
					const int end = j < cv.n ? (cv.a[j] < yb ? cv.a[j] : yb) : yb;
					for (int y = at; y < end; y++) {
						uint32_t px = flat;
						if (c->rows[side] || wall) {
							int sr = (int)floorf(((float)y + 0.5f - k->cy) / vs + (float)h / 2);
							sr = sr < 0 ? 0 : sr >= h ? h - 1 : sr;
							uint32_t base = c->rows[side] ? c->rows[side][sr] : c->body[side];
							int mul = light;
							if (wall && in_recess(c, col, sr)) mul = (int)((int64_t)mul * 92 / 100); /* the wall in shade */
							px = shade(shade(base, mul), dimmul);
						}
						pp_px *d = colp + (size_t)y * t->stride;
						*d = t->premul ? (op >= 256 ? px | 0xFF000000u : lerp_px(*d, px | 0xFF000000u, (uint32_t)op)) : blend_px(*d, px, op);
					}
					if (j < cv.n && cv.b[j] > at) at = cv.b[j];
				}
				cover_add(&cv, ya, yb);
			}
		}
		/* The face over it: its columns under this screen column averaged, then down the column. */
		float Ua, Ub, vsa, vsb, vs;
		if (!column_at(k, (float)X - k->cx, 0, &Ua, &vsa) || !column_at(k, (float)X + 1 - k->cx, 0, &Ub, &vsb)) continue;
		float ua = Ua / k->sc + (float)w / 2, ub = Ub / k->sc + (float)w / 2;
		if (ua > ub) {
			const float tmp = ua;
			ua = ub, ub = tmp;
		}
		if (ub <= -1 || ua >= (float)w + 1) continue;
		if (!column_at(k, dx, 0, &Ua, &vs)) continue;
		face_column(&c->face, ua, ub, quality, colbuf, acc);
		const int mix = strip && ua < (float)c->mirror_w ? left_mix : 0;
		if (mix) face_column(&c->face_left, ua, ub, quality, colbuf2, acc);
		const float top = k->cy - (float)h / 2 * vs, bot = k->cy + (float)h / 2 * vs;
		int ya = (int)floorf(top - 0.5f), yb = (int)ceilf(bot + 0.5f);
		if (ya < t->y0) ya = t->y0;
		if (yb > t->y1) yb = t->y1;
		/* Down the column in 16.16 steps: rows of colbuf from 1 (0 and h + 1 clear: the top and bottom edges blend out). */
		const uint32_t dmul = (uint32_t)(dimmul >> 8), omul = (uint32_t)(op > 256 ? 256 : op); /* 0..256 */
		const float inv = 1 / vs;
		int32_t fy = (int32_t)((((float)ya + 0.5f - k->cy) * inv + (float)h / 2 + 0.5f) * 65536);
		const int32_t step = (int32_t)(inv * 65536);
		pp_px *d = colp + (size_t)ya * t->stride;
		for (int y = ya; y < yb; y++, fy += step, d += t->stride) {
			const int32_t r = fy >> 16;
			if (r < 0 || r > h) continue;
			const uint32_t wy = (uint32_t)(fy >> 8) & 255;
			uint32_t px = lerp_px(colbuf[r], colbuf[r + 1], wy);
			if (mix) px = lerp_px(px, lerp_px(colbuf2[r], colbuf2[r + 1], wy), (uint32_t)mix);
			if (!(px >> 24)) continue;
			/* premultiplied: the colour darker by dim, all at op, over the frame */
			if (dmul < 256) px = (px & 0xFF000000u) | (scale_px(px, dmul) & 0xFFFFFFu);
			if (omul < 256) px = scale_px(px, omul);
			const uint32_t ia = 255 - (px >> 24);
			if (!ia) {
				*d = t->premul ? px : px & 0xFFFFFFu;
				continue;
			}
			if (t->premul) { /* the alpha too: src + dst * (1 - src alpha) on every channel */
				const uint32_t dp = *d;
				uint32_t rb = (dp & 0xFF00FFu) * ia + 0x800080u, ag = ((dp >> 8) & 0xFF00FFu) * ia + 0x800080u;
				rb = ((rb + ((rb >> 8) & 0xFF00FFu)) >> 8) & 0xFF00FFu;
				ag = ((ag + ((ag >> 8) & 0xFF00FFu)) >> 8) & 0xFF00FFu;
				*d = px + (rb | ag << 8);
				continue;
			}
			/* d * ia / 255, both channel pairs at once (rounded as (t + 128 + ((t + 128) >> 8)) >> 8) */
			const uint32_t dp = *d;
			uint32_t rb = (dp & 0xFF00FFu) * ia + 0x800080u;
			rb = ((rb + ((rb >> 8) & 0xFF00FFu)) >> 8) & 0xFF00FFu;
			uint32_t g = (dp & 0xFF00u) * ia + 0x8000u;
			g = ((g + ((g >> 8) & 0xFF00u)) >> 8) & 0xFF00u;
			uint32_t o = (px & 0xFFFFFFu) + (rb | g);
			*d = o; /* premultiplied colour + the rest never passes 255 a channel */
		}
	}
}

static void cam_of(const struct flip_pose *p, float P, float ss, struct cam *k)
{
	k->cx = p->x;
	k->cy = p->y;
	k->c = cosf(p->turn);
	k->s = sinf(p->turn);
	k->sc = p->scale * ss;
	k->P = P * ss;
}

void flip_draw(const struct flip_cart *c, const struct flip_pose *p, const struct flip_target *t, int left_mix, int quality)
{
	struct cam k;
	cam_of(p, FLIP_PERSPECTIVE, 1, &k);
	draw_at(c, &k, p->dim, p->vis, t, left_mix, quality);
}

void flip_bounds(const struct flip_cart *c, float turn, float scale, int *x, int *y, int *w, int *h)
{
	const float cs = cosf(turn), sn = sinf(turn), P = FLIP_PERSPECTIVE;
	float minx = 1e9f, maxx = -1e9f, maxk = 0;
	const int n = c->layers;
	for (int i = 0; i <= n; i++) {
		float light, sx;
		layer_look(c, n ? (float)i / (float)n : 0, &light, &sx);
		const float wd = n ? -scale * c->thick * (float)i / (float)n : 0;
		for (int e = -1; e <= 1; e += 2) {
			const float U = scale * sx * (float)e * (float)c->face.w / 2;
			const float x2 = U * cs + wd * sn, z2 = -U * sn + wd * cs, kk = P / (P - z2);
			minx = fminf(minx, x2 * kk), maxx = fmaxf(maxx, x2 * kk), maxk = fmaxf(maxk, kk);
		}
		if (!n) break;
	}
	const float hh = (float)c->face.h / 2 * scale * maxk;
	*x = (int)floorf(minx) - 1;
	*w = (int)ceilf(maxx) + 1 - *x;
	*y = (int)floorf(-hh) - 1;
	*h = (int)ceilf(hh) + 1 - *y;
}

int flip_render_rest(const struct flip_cart *c, int left, int ss, struct pp_img *out, int *ox, int *oy)
{
	memset(out, 0, sizeof *out);
	const float turn = (left ? 1.0f : -1.0f) * side_angle();
	int bx, by, bw, bh;
	flip_bounds(c, turn, FLIP_SIDE, &bx, &by, &bw, &bh);
	if (bw < 1 || bh < 1) return -1;
	if (ss < 1) ss = 1;
	const int W = bw * ss, H = bh * ss;
	/* Drawn into a clear picture that keeps its alpha (premultiplied), ss x ss larger, then averaged down. */
	pp_px *big = ss > 1 ? calloc((size_t)W * H, sizeof *big) : NULL;
	out->px = calloc((size_t)bw * bh, sizeof *out->px);
	out->span = malloc((size_t)bh * 2 * sizeof *out->span);
	if ((ss > 1 && !big) || !out->px || !out->span) {
		free(big);
		pp_img_free(out);
		return -1;
	}
	struct flip_pose p = { (float)(-bx * ss), (float)(-by * ss), turn, FLIP_SIDE, 0, 1 };
	struct cam k;
	cam_of(&p, FLIP_PERSPECTIVE, (float)ss, &k);
	struct flip_target tg = { big ? big : out->px, W, H, W, 0, 0, W, H, 1 };
	draw_at(c, &k, 0, 1, &tg, left ? 256 : 0, 2);
	out->w = bw;
	out->h = bh;
	out->opaque = 0;
	if (big) {
		const uint32_t n = (uint32_t)(ss * ss);
		for (int y = 0; y < bh; y++)
			for (int x = 0; x < bw; x++) {
				uint32_t rb = 0, ag = 0;
				for (int j = 0; j < ss; j++)
					for (int i = 0; i < ss; i++) {
						const uint32_t q = big[(size_t)(y * ss + j) * W + (size_t)(x * ss + i)];
						rb += q & 0xFF00FFu; /* at most 16 samples: no carry between the halves */
						ag += (q >> 8) & 0xFF00FFu;
					}
				const uint32_t r = ((rb >> 16) + n / 2) / n, b = ((rb & 0xFFFFu) + n / 2) / n;
				const uint32_t a = ((ag >> 16) + n / 2) / n, g = ((ag & 0xFFFFu) + n / 2) / n;
				out->px[(size_t)y * bw + x] = a << 24 | r << 16 | g << 8 | b;
			}
		free(big);
	}
	for (int y = 0; y < bh; y++) {
		const uint32_t *row = out->px + (size_t)y * bw;
		int lo = 0, hi = bw;
		while (lo < hi && !row[lo]) lo++;
		while (hi > lo && !row[hi - 1]) hi--;
		out->span[2 * y] = (int16_t)lo;
		out->span[2 * y + 1] = (int16_t)hi;
	}
	*ox = bx;
	*oy = by;
	return 0;
}

/* src averaged down to dw x dh (each target pixel the source pixels it covers, by the area covered): a row pass
 * into a column of sums, then down. 0, or -1 (no memory: dst empty). */
int flip_scale_down(const struct pp_img *src, int dw, int dh, struct pp_img *dst)
{
	memset(dst, 0, sizeof *dst);
	const int sw = src->w, sh = src->h;
	if (!src->px || dw < 1 || dh < 1 || dw > sw || dh > sh) return -1;
	/* Each target column (row) as source columns (rows) with weights in 1/256 of the target pixel, summing to 256. */
	int *xw = malloc((size_t)(sw + dw) * 3 * sizeof *xw), *yw = malloc((size_t)(sh + dh) * 3 * sizeof *yw);
	uint32_t *tmp = malloc((size_t)dw * sh * 2 * sizeof *tmp); /* two channel pairs a pixel */
	dst->px = malloc((size_t)dw * dh * sizeof *dst->px);
	dst->span = malloc((size_t)dh * 2 * sizeof *dst->span);
	if (!xw || !yw || !tmp || !dst->px || !dst->span) {
		free(xw);
		free(yw);
		free(tmp);
		pp_img_free(dst);
		return -1;
	}
	int *wl[2] = { xw, yw }, nw[2] = { 0, 0 };
	const int sn[2] = { sw, sh }, dn[2] = { dw, dh };
	for (int axis = 0; axis < 2; axis++) { /* triples: target, source, weight */
		int *o = wl[axis];
		for (int d = 0; d < dn[axis]; d++) {
			const int64_t a = (int64_t)d * sn[axis] * 256 / dn[axis], b = (int64_t)(d + 1) * sn[axis] * 256 / dn[axis];
			int sum = 0, last = -1;
			for (int64_t sidx = a >> 8; sidx * 256 < b; sidx++) {
				const int64_t lo = sidx * 256 > a ? sidx * 256 : a, hi = (sidx + 1) * 256 < b ? (sidx + 1) * 256 : b;
				const int wt = (int)((hi - lo) * 256 / (b - a));
				if (wt <= 0) continue;
				o[3 * nw[axis]] = d, o[3 * nw[axis] + 1] = (int)sidx, o[3 * nw[axis] + 2] = wt;
				last = nw[axis]++;
				sum += wt;
			}
			if (last >= 0) o[3 * last + 2] += 256 - sum; /* exactly 256 */
		}
	}
	/* rows: tmp[y][x] = sum of weights x source pixels (16 bits a channel: weights sum to 256, channels to 255) */
	for (int y = 0; y < sh; y++) {
		const uint32_t *row = src->px + (size_t)y * sw;
		uint32_t *t = tmp + (size_t)y * dw * 2;
		memset(t, 0, (size_t)dw * 2 * sizeof *t);
		for (int i = 0; i < nw[0]; i++) {
			const uint32_t p = row[xw[3 * i + 1]], wt = (uint32_t)xw[3 * i + 2];
			uint32_t *q = t + 2 * xw[3 * i];
			q[0] += (p & 0xFF00FFu) * wt;
			q[1] += ((p >> 8) & 0xFF00FFu) * wt;
		}
	}
	/* down: each target row the source rows it covers; the pairs split before summing (no carry) */
	for (int y = 0, i = 0; y < dh; y++) {
		uint32_t *o = dst->px + (size_t)y * dw;
		for (int x = 0; x < dw; x++) {
			uint64_t r = 0, b = 0, a = 0, g = 0;
			for (int j = i; j < nw[1] && yw[3 * j] == y; j++) {
				const uint32_t *q = tmp + (size_t)yw[3 * j + 1] * dw * 2 + 2 * x, wt = (uint32_t)yw[3 * j + 2];
				r += (uint64_t)(q[0] >> 16) * wt, b += (uint64_t)(q[0] & 0xFFFFu) * wt;
				a += (uint64_t)(q[1] >> 16) * wt, g += (uint64_t)(q[1] & 0xFFFFu) * wt;
			}
			const uint32_t R = (uint32_t)((r + 32768) >> 16), B = (uint32_t)((b + 32768) >> 16);
			const uint32_t A = (uint32_t)((a + 32768) >> 16), G = (uint32_t)((g + 32768) >> 16);
			o[x] = (A > 255 ? 255 : A) << 24 | (R > 255 ? 255 : R) << 16 | (G > 255 ? 255 : G) << 8 | (B > 255 ? 255 : B);
		}
		while (i < nw[1] && yw[3 * i] == y) i++;
		int lo = 0, hi = dw;
		while (lo < hi && !o[lo]) lo++;
		while (hi > lo && !o[hi - 1]) hi--;
		dst->span[2 * y] = (int16_t)lo;
		dst->span[2 * y + 1] = (int16_t)hi;
	}
	dst->w = dw;
	dst->h = dh;
	dst->opaque = src->opaque;
	free(xw);
	free(yw);
	free(tmp);
	return 0;
}
