/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: Flip's geometry and the drawing of one cart (flip.h). */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "bands.h"
#include "flip.h"
#include "gfx_rows.h"
#include "shelfv.h"
#include "themev2.h"

#define PI_F 3.14159265f
/* The per-pixel helpers inlined at the device build's -Os too: a call a pixel costs more than the work. */
#define HOT static inline __attribute__((always_inline))

/* ---- the layout ---- */

static float side_angle(void) { return FLIP_ANGLE_DEG * PI_F / 180.0f; }

float flip_outer_x(float x, float w, float thick, float eye, int side)
{
	const float sgn = side < 0 ? -1.0f : 1.0f, turn = -sgn * side_angle(), c = cosf(turn), s = sinf(turn);
	const float P = eye > 0 ? eye : FLIP_PERSPECTIVE;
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

/* How far from the screen's middle the outer edge of a stack's cart at place j lands. */
static float reach_at(int screen_w, const struct flip_dim *dim, int sgn, const float *x, int j)
{
	const struct flip_dim *d = &dim[FLIP_REACH + sgn * j];
	const float half = (float)screen_w / 2;
	return (float)sgn * (flip_outer_x(half + (float)sgn * x[j], d->w, d->thick, d->eye, sgn) - half);
}

int flip_fit_w(int screen_w, int w, float depth, float share)
{
	const int least = (int)ceilf((float)w * FLIP_FIT_MIN);
	int most = 0;
	for (int at = least, pass = 0;; at = pass++ ? at - 1 : w) { /* the least width first, for how many it shows */
		struct flip_dim dim[2 * FLIP_REACH + 1];
		float x[FLIP_REACH + 1];
		int shown = 0;
		for (int k = 0; k <= 2 * FLIP_REACH; k++)
			dim[k] = (struct flip_dim){ (float)at, (float)at * depth, share, (float)at * FLIP_EYE };
		stack_x(dim, 1, 0, x);
		while (shown < FLIP_COUNT && reach_at(screen_w, dim, 1, x, shown + 1) <= (float)screen_w / 2 - FLIP_MARGIN) shown++;
		if (!pass) most = shown;
		else if (shown >= most || at <= least) return at;
	}
}

void flip_row_solve(struct flip_row *r, int screen_w, const struct flip_dim *dim)
{
	memset(r, 0, sizeof *r);
	const float half = (float)screen_w / 2, goal = half - FLIP_MARGIN; /* the outer edge's reach from the middle */
	for (int side = 0; side < 2; side++) {
		const int sgn = side ? 1 : -1;
		float x[FLIP_REACH + 1];
		int shown = FLIP_COUNT;
		float spread = 0;
		stack_x(dim, sgn, 0, x);
		if (reach_at(screen_w, dim, sgn, x, FLIP_COUNT) >= goal) { /* no room at the least spacing: fewer carts, not packed closer */
			while (shown > 1 && reach_at(screen_w, dim, sgn, x, shown) > goal) shown--;
		} else {
			float lo = 0, hi = 400;
			for (int it = 0; it < 40; it++) {
				spread = (lo + hi) / 2;
				stack_x(dim, sgn, spread, x);
				if (reach_at(screen_w, dim, sgn, x, FLIP_COUNT) > goal) hi = spread;
				else lo = spread;
			}
			spread = lo;
			stack_x(dim, sgn, spread, x);
		}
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
HOT int in_recess(const struct flip_cart *c, int x, int y)
{
	if (!c->wall) return 0;
	const float fx = (float)x + 0.5f, fy = (float)y + 0.5f, w = (float)c->face.w;
	const float ex = fx < w / 2 ? fx : w - fx; /* in from the nearer side */
	if (ex >= c->recess_x1) return 0;
	return fy >= c->recess_y0 + (c->recess_y1 - c->recess_y0) * ex / c->recess_x1;
}

static void layer_look(const struct flip_cart *c, float f, float *light, float *sx);

/* The first row of column x in the recess (h: none); in_recess holds from there down. */
static int recess_from(const struct flip_cart *c, int x)
{
	const int h = c->face.h;
	if (!c->wall) return h;
	const float fx = (float)x + 0.5f, w = (float)c->face.w, ex = fx < w / 2 ? fx : w - fx;
	if (ex >= c->recess_x1) return h;
	int y = (int)ceilf(c->recess_y0 + (c->recess_y1 - c->recess_y0) * ex / c->recess_x1 - 0.5f);
	y = y < 0 ? 0 : y > h ? h : y;
	while (y > 0 && in_recess(c, x, y - 1)) y--;
	while (y < h && !in_recess(c, x, y)) y++;
	return y;
}

/* The outline's runs down each column, whole (v 0) and with the recess cut out (v 1), in parts at once (bands.h): each
 * column's runs counted, then (each column's first run known) written. */
#define RUN_PARTS 8
struct runs_job {
	struct flip_cart *c;
	int nv, pass;
	int *end[2];       /* the rows each column's runs end by: h, or where the recess starts */
	uint16_t *count[2];
};

static void runs_part(void *arg, int part)
{
	struct runs_job *j = arg;
	struct flip_cart *c = j->c;
	const int w = c->face.w, h = c->face.h;
	for (int x = w * part / RUN_PARTS; x < w * (part + 1) / RUN_PARTS; x++) {
		if (!j->pass) j->end[1][x] = j->nv > 1 ? recess_from(c, x) : h;
		const uint32_t *col = c->face.px + x;
		for (int v = 0; v < j->nv; v++) {
			const int end = j->end[v][x];
			int y = 0, n = 0;
			while (y < end) {
				while (y < end && (col[(size_t)y * w] >> 24) < 128) y++;
				if (y >= end) break;
				const int y0 = y;
				while (y < end && (col[(size_t)y * w] >> 24) >= 128) y++;
				if (j->pass) {
					const size_t r = (size_t)c->run_at[v][x] + (size_t)n;
					c->runs[v][2 * r] = (int16_t)y0;
					c->runs[v][2 * r + 1] = (int16_t)y;
				}
				n++;
			}
			if (!j->pass) j->count[v][x] = (uint16_t)(n > 65535 ? 65535 : n);
		}
	}
}

/* 0, or -1 (no memory, or too many runs). */
static int make_runs(struct flip_cart *c)
{
	const int w = c->face.w, h = c->face.h;
	struct runs_job j = { c, c->wall ? 2 : 1, 0, { NULL, NULL }, { NULL, NULL } };
	int *ends = malloc((size_t)w * 2 * sizeof *ends);
	uint16_t *counts = malloc((size_t)w * 2 * sizeof *counts);
	int failed = !ends || !counts;
	if (!failed) {
		j.end[0] = ends, j.end[1] = ends + w, j.count[0] = counts, j.count[1] = counts + w;
		for (int x = 0; x < w; x++) j.end[0][x] = h;
		bands_run(runs_part, &j, RUN_PARTS);
		for (int v = 0; v < j.nv && !failed; v++) {
			size_t n = 0;
			c->run_at[v] = malloc((size_t)(w + 1) * sizeof *c->run_at[v]);
			for (int x = 0; c->run_at[v] && x < w; x++) {
				c->run_at[v][x] = (uint16_t)n;
				n += j.count[v][x];
			}
			if (!c->run_at[v] || n > 65535) {
				failed = 1;
				break;
			}
			c->run_at[v][w] = (uint16_t)n;
			c->runs[v] = malloc((n ? n : 1) * 2 * sizeof *c->runs[v]);
			failed = !c->runs[v];
		}
		if (!failed) {
			j.pass = 1;
			bands_run(runs_part, &j, RUN_PARTS);
		}
	}
	free(ends);
	free(counts);
	return failed ? -1 : 0;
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
	for (int i = 0; i <= c->layers; i++) layer_look(c, c->layers ? (float)i / (float)c->layers : 0, &c->light[i], &c->sx[i]);
	if (!c->face.px || make_runs(c)) {
		flip_cart_free(c);
		return -1;
	}
	const int w = c->face.w, h = c->face.h;
	c->run_y0 = (float)h, c->run_y1 = 0;
	for (int r = 0; r < c->run_at[0][w]; r++) {
		c->run_y0 = fminf(c->run_y0, c->runs[0][2 * r]);
		c->run_y1 = fmaxf(c->run_y1, c->runs[0][2 * r + 1]);
	}
	if (mirror_w > 0) {
		c->mirror_w = mirror_w > w / 2 ? w / 2 : mirror_w;
		if (flip_cart_mirror(c)) {
			flip_cart_free(c);
			return -1;
		}
	}
	return 0;
}

int flip_cart_mirror(struct flip_cart *c)
{
	const int w = c->face.w, h = c->face.h;
	struct pp_img *m = &c->face_left; /* the left strip replaced by the right one, mirrored, but in the recess */
	memset(m, 0, sizeof *m);
	m->w = w, m->h = h, m->opaque = c->face.opaque;
	m->px = malloc((size_t)w * h * sizeof *m->px);
	if (!m->px) return -1;
	memcpy(m->px, c->face.px, (size_t)w * h * sizeof *m->px);
	for (int x = 0; x < c->mirror_w; x++)
		for (int y = 0, end = recess_from(c, x); y < end; y++) m->px[(size_t)y * w + x] = c->face.px[(size_t)y * w + (w - 1 - x)];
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

HOT uint32_t shade(uint32_t rgb, int mul) /* mul 0..65536: 65536 = x1 */
{
	uint32_t out = 0;
	for (int k = 0; k < 3; k++) {
		uint32_t ch = ((rgb >> (8 * k)) & 255) * (uint32_t)mul >> 16;
		out |= (ch > 255 ? 255 : ch) << (8 * k);
	}
	return out;
}

HOT uint32_t blend_px(uint32_t d, uint32_t c, int op) /* opaque colour c at op 0..256 over d */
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
	/* merged into the sorted list in place: those before it kept, those it meets joined to it, those after moved up */
	int i0 = 0;
	while (i0 < cv->n && cv->b[i0] < a) i0++;
	int i1 = i0;
	while (i1 < cv->n && cv->a[i1] <= b) {
		if (cv->a[i1] < a) a = cv->a[i1];
		if (cv->b[i1] > b) b = cv->b[i1];
		i1++;
	}
	if (i1 == i0 && cv->n == MAX_IV) { /* one piece too many: the last two joined, the rows between them counted as covered */
		if (i0 == MAX_IV) {
			cv->b[MAX_IV - 1] = b;
			return;
		}
		const int last_b = cv->b[MAX_IV - 1];
		for (int i = MAX_IV - 1; i > i0; i--) cv->a[i] = cv->a[i - 1], cv->b[i] = cv->b[i - 1];
		cv->a[i0] = a, cv->b[i0] = b;
		cv->b[MAX_IV - 1] = last_b;
		return;
	}
	const int after = cv->n - i1;
	if (i1 == i0) /* inserted: the ones after move up one */
		for (int i = cv->n; i > i0; i--) cv->a[i] = cv->a[i - 1], cv->b[i] = cv->b[i - 1];
	else if (i1 > i0 + 1) /* joined several: the ones after move down */
		for (int i = 0; i < after; i++) cv->a[i0 + 1 + i] = cv->a[i1 + i], cv->b[i0 + 1 + i] = cv->b[i1 + i];
	cv->a[i0] = a, cv->b[i0] = b;
	cv->n = i0 + 1 + after;
}

struct cam { float cx, cy, c, s, sc, P; };

/* The face column (u) a screen column's centre dx from the centre shows at depth wd (screen px behind the face plane,
 * negative), and the vertical scale there (screen px a face row). 0 when the column is past the horizon. */
HOT int column_at(const struct cam *k, float dx, float wd, float *U, float *vs)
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
HOT uint32_t lerp_px(uint32_t a, uint32_t b, uint32_t w)
{
	const uint32_t iw = 256 - w;
	const uint32_t rb = (((a & 0xFF00FFu) * iw + (b & 0xFF00FFu) * w) >> 8) & 0xFF00FFu;
	const uint32_t ag = ((((a >> 8) & 0xFF00FFu) * iw + ((b >> 8) & 0xFF00FFu) * w)) & 0xFF00FF00u;
	return rb | ag;
}

/* A packed pixel's channels times m (0..256). */
HOT uint32_t scale_px(uint32_t p, uint32_t m)
{
	return ((((p & 0xFF00FFu) * m) >> 8) & 0xFF00FFu) | ((((p >> 8) & 0xFF00FFu) * m) & 0xFF00FF00u);
}

/* The face's columns [ua, ub) (face px, may reach past its edges: transparent there) averaged into col[1..h]
 * (premultiplied, packed; col[0] and col[h + 1] stay clear): an area average where the span is a column or more, else
 * a blend of the two nearest (quality 1: the nearest). Rows [top, h) only. */
static void face_column(const struct pp_img *f, float ua, float ub, int quality, uint32_t *col, uint32_t *acc, int top, int h)
{
	const int w = f->w;
	const uint32_t *const px = f->px + (size_t)top * w;
	uint32_t *out = col + 1 + top;
	h -= top;
	if (ub - ua < (quality == FLIP_Q_MOVING ? 2 : 1)) {
		const float m = (ua + ub) / 2 - 0.5f;
		int x0 = (int)floorf(m);
		uint32_t wt = (uint32_t)((m - (float)x0) * 256);
		if (quality == 1) {
			if (wt >= 128) x0++;
			wt = 0;
		}
		const int in0 = x0 >= 0 && x0 < w, in1 = wt && x0 + 1 >= 0 && x0 + 1 < w;
		const uint32_t *p0 = px + (in0 ? x0 : 0), *p1 = px + (in1 ? x0 + 1 : 0);
		for (int y = 0; y < h; y++, p0 += w, p1 += w) out[y] = lerp_px(in0 ? *p0 : 0, in1 ? *p1 : 0, wt);
		return;
	}
	/* The area average: each column's share of the span, the four channels summed apart (the first column's products
	 * set, the others added). */
	const float span = ub - ua;
	uint32_t total = 0;
	int first = 1;
	for (int x = (int)floorf(ua); (float)x < ub; x++) {
		const float lo = fmaxf(ua, (float)x), hi = fminf(ub, (float)x + 1);
		if (hi <= lo) continue;
		const uint32_t wt = (uint32_t)((hi - lo) / span * 240 + 0.5f); /* the sum stays below 256: 16 bits a channel */
		total += wt;
		if (!wt || x < 0 || x >= w) continue;
		const uint32_t *p = px + x;
		uint32_t *o = acc;
		if (first)
			for (int y = 0; y < h; y++, p += w, o += 2) {
				o[0] = (*p & 0xFF00FFu) * wt;
				o[1] = ((*p >> 8) & 0xFF00FFu) * wt;
			}
		else
			for (int y = 0; y < h; y++, p += w, o += 2) {
				if (!*p) continue;
				o[0] += (*p & 0xFF00FFu) * wt;
				o[1] += ((*p >> 8) & 0xFF00FFu) * wt;
			}
		first = 0;
	}
	if (first) {
		memset(out, 0, (size_t)h * sizeof *out);
		return;
	}
	if (!total) total = 1;
	/* (sum + total / 2) / total as a multiply: with m = ceil(2^32 / total) the quotient is exact for sums below 2^18
	 * and totals to 1024 (each channel's sum is at most 255 x 256 here) */
	const uint64_t m = (0x100000000ull + total - 1) / total;
	const uint32_t half = total / 2;
#define DIV(s) ((uint32_t)(((uint64_t)((s) + half) * m) >> 32))
	for (int y = 0; y < h; y++) {
		const uint32_t *o = acc + 2 * y;
		/* per channel, the two channels of each word apart */
		const uint32_t r = DIV(o[0] >> 16), b = DIV(o[0] & 0xFFFFu), a = DIV(o[1] >> 16), g = DIV(o[1] & 0xFFFFu);
		out[y] = (a > 255 ? 255 : a) << 24 | (r > 255 ? 255 : r) << 16 | (g > 255 ? 255 : g) << 8 | (b > 255 ? 255 : b);
	}
#undef DIV
}

/* A picture's pixel onto the frame: its colour darker by dmul, all of it at omul (0..256). */
HOT void put_px(pp_px *d, uint32_t px, uint32_t dmul, uint32_t omul, int premul)
{
	if (!(px >> 24)) return;
	/* premultiplied: the colour darker by dim, all at op, over the frame */
	if (dmul < 256) px = (px & 0xFF000000u) | (scale_px(px, dmul) & 0xFFFFFFu);
	if (omul < 256) px = scale_px(px, omul);
	const uint32_t ia = 255 - (px >> 24);
	if (!ia) {
		*d = premul ? px : px & 0xFFFFFFu;
		return;
	}
	if (premul) { /* the alpha too: src + dst * (1 - src alpha) on every channel */
		const uint32_t dp = *d;
		uint32_t rb = (dp & 0xFF00FFu) * ia + 0x800080u, ag = ((dp >> 8) & 0xFF00FFu) * ia + 0x800080u;
		rb = ((rb + ((rb >> 8) & 0xFF00FFu)) >> 8) & 0xFF00FFu;
		ag = ((ag + ((ag >> 8) & 0xFF00FFu)) >> 8) & 0xFF00FFu;
		*d = px + (rb | ag << 8);
		return;
	}
	/* d * ia / 255, both channel pairs at once (rounded as (t + 128 + ((t + 128) >> 8)) >> 8) */
	const uint32_t dp = *d;
	uint32_t rb = (dp & 0xFF00FFu) * ia + 0x800080u;
	rb = ((rb + ((rb >> 8) & 0xFF00FFu)) >> 8) & 0xFF00FFu;
	uint32_t g = (dp & 0xFF00u) * ia + 0x8000u;
	g = ((g + ((g >> 8) & 0xFF00u)) >> 8) & 0xFF00u;
	*d = (px & 0xFFFFFFu) + (rb | g); /* premultiplied colour + the rest never passes 255 a channel */
}

/* Columns of pixels for the thread drawing (draw_at runs on several at once, flip.h): two of h + 2 rows, the first and
 * last clear, and acc. 0, or -1 (no memory). */
struct columns { uint32_t *a, *b, *acc; };
static int columns_of(int h, struct columns *o)
{
	static _Thread_local struct columns kept;
	static _Thread_local int cap;
	if (h + 2 > cap) {
		free(kept.a);
		free(kept.b);
		free(kept.acc);
		kept.a = calloc((size_t)(h + 2), sizeof *kept.a);
		kept.b = calloc((size_t)(h + 2), sizeof *kept.b);
		kept.acc = malloc((size_t)h * 4 * sizeof *kept.acc);
		cap = kept.a && kept.b && kept.acc ? h + 2 : 0;
		if (!cap) return -1;
	}
	kept.a[0] = kept.b[0] = kept.a[h + 1] = kept.b[h + 1] = 0;
	*o = kept;
	return 0;
}

static void draw_solid(const struct flip_cart *c, const struct cam *k, float dim, float vis, const struct flip_target *t, int quality);

static void draw_at(const struct flip_cart *c, const struct cam *k, float dim, float vis, const struct flip_target *t, int left_mix,
                    int quality)
{
	if (c->solid) {
		draw_solid(c, k, dim, vis, t, quality);
		return;
	}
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
			const float sx = c->sx[i];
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
	struct columns cols;
	if (columns_of(h, &cols)) return;
	uint32_t *const colbuf = cols.a, *const colbuf2 = cols.b, *const acc = cols.acc;
	const int n = c->layers;
	const float *lights = c->light, *sxs = c->sx;
	/* Moving: a layer for each FLIP_LAYER_PX of the thickness as the screen shows it (less for a cart nearly facing
	 * front), each standing for the nearest of the full set. */
	int ne = n;
	if (quality == FLIP_Q_MOVING && n > 2) {
		const float shown = c->thick * k->sc * fabsf(k->s) / FLIP_LAYER_PX;
		ne = shown >= (float)n ? n : shown <= 2 ? 2 : (int)ceilf(shown);
	}
	const int strip = left_mix > 0 && c->face_left.px && c->mirror_w > 0;
	for (int X = x0; X < x1; X++) {
		pp_px *colp = t->px + X;
		const float dx = (float)X + 0.5f - k->cx;
		/* The face's column first: its columns under this screen column averaged, and where it lands down the column. */
		float Ua, Ub, vsa, vsb, vs = 0;
		int face = column_at(k, (float)X - k->cx, 0, &Ua, &vsa) && column_at(k, (float)X + 1 - k->cx, 0, &Ub, &vsb);
		float ua = 0, ub = 0;
		if (face) {
			ua = Ua / k->sc + (float)w / 2, ub = Ub / k->sc + (float)w / 2;
			if (ua > ub) {
				const float tmp = ua;
				ua = ub, ub = tmp;
			}
			face = !(ub <= -1 || ua >= (float)w + 1) && column_at(k, dx, 0, &Ua, &vs);
		}
		int mix = 0, ya = 0, yb = 0;
		int32_t fy0 = 0, step = 0;
		struct cover fo = { 0 }; /* the rows the face covers whole: no layer shows there */
		if (face) {
			face_column(&c->face, ua, ub, quality, colbuf, acc, 0, h);
			mix = strip && ua < (float)c->mirror_w ? left_mix : 0;
			if (mix) face_column(&c->face_left, ua, ub, quality, colbuf2, acc, 0, h);
			const float top = k->cy - (float)h / 2 * vs, bot = k->cy + (float)h / 2 * vs;
			ya = (int)floorf(top - 0.5f), yb = (int)ceilf(bot + 0.5f);
			if (ya < t->y0) ya = t->y0;
			if (yb > t->y1) yb = t->y1;
			const float inv = 1 / vs;
			fy0 = (int32_t)((((float)ya + 0.5f - k->cy) * inv + (float)h / 2 + 0.5f) * 65536);
			step = (int32_t)(inv * 65536);
			if (n && op >= 256) /* a row whose two face rows are both whole is whole after the blend between them */
				for (int y = ya, fy = fy0, run = -1; y <= yb; y++, fy += step) {
					const int32_t r = fy >> 16;
					const int whole = y < yb && r >= 0 && r < h && (colbuf[r] >> 24) == 255 && (colbuf[r + 1] >> 24) == 255 &&
					                  (!mix || ((colbuf2[r] >> 24) == 255 && (colbuf2[r + 1] >> 24) == 255));
					if (whole && run < 0) run = y;
					if (!whole && run >= 0) {
						if (fo.n < MAX_IV) fo.a[fo.n] = run, fo.b[fo.n++] = y;
						run = -1;
					}
				}
		}
		/* The thickness: the layers nearest first, each where none nearer covers and the face does not cover whole.
		 * Every layer seen through a column of the face lies behind it on the same line of sight, so no larger down the
		 * column: where the face covers the rows its outline's extent takes at the face's scale, none shows. */
		int layers = ne;
		if (layers && face && fo.n) {
			int ba = (int)ceilf(k->cy + (fminf(c->run_y0, (float)h / 2) - (float)h / 2) * vs - 0.5f) - 1;
			int bb = (int)ceilf(k->cy + (fmaxf(c->run_y1, (float)h / 2) - (float)h / 2) * vs - 0.5f) + 1;
			if (ba < t->y0) ba = t->y0;
			if (bb > t->y1) bb = t->y1;
			for (int q = 0; q < fo.n; q++)
				if (fo.a[q] <= ba && fo.b[q] >= bb) layers = 0;
		}
		struct cover cv = { 0 };
		for (int s = 1, prev = 0; s <= layers; s++) {
			const int i = ne == n ? s : (s * n + ne / 2) / ne; /* the layer of the full set this one stands for */
			const int first_past_wall = c->wall && i >= c->wall && prev < c->wall;
			prev = i;
			const float wd = -k->sc * c->thick * (float)i / (float)n;
			float U, vsl;
			if (!column_at(k, dx, wd, &U, &vsl)) continue;
			const float u = U / (k->sc * sxs[i]) + (float)w / 2;
			const int col = (int)floorf(u);
			if (col < 0 || col >= w) continue;
			const int v = c->wall && i < c->wall ? 1 : 0;
			const int light = (int)(lights[i] * 65536 + 0.5f);
			uint32_t flat = c->rows[side] ? 0 : shade(shade(c->body[side], light), dimmul);
			const int wall = ne == n ? c->wall && i == c->wall : first_past_wall;
			for (int r = c->run_at[v][col]; r < c->run_at[v][col + 1]; r++) {
				const float r0 = c->runs[v][2 * r], r1 = c->runs[v][2 * r + 1];
				int la = (int)ceilf(k->cy + (r0 - (float)h / 2) * vsl - 0.5f), lb = (int)ceilf(k->cy + (r1 - (float)h / 2) * vsl - 0.5f);
				if (la < t->y0) la = t->y0;
				if (lb > t->y1) lb = t->y1;
				if (lb <= la) continue;
				/* the parts of [la, lb) no nearer layer covers, less the face's whole rows */
				int at = la;
				for (int j = 0; j <= cv.n && at < lb; j++) {
					const int end = j < cv.n ? (cv.a[j] < lb ? cv.a[j] : lb) : lb;
					for (int s = at, q = 0; s < end; q++) {
						const int e = q < fo.n ? (fo.a[q] < end ? fo.a[q] : end) : end;
						for (int y = s; y < e; y++) {
							uint32_t px = flat;
							if (c->rows[side] || wall) {
								int sr = (int)floorf(((float)y + 0.5f - k->cy) / vsl + (float)h / 2);
								sr = sr < 0 ? 0 : sr >= h ? h - 1 : sr;
								uint32_t base = c->rows[side] ? c->rows[side][sr] : c->body[side];
								int mul = light;
								if (wall && in_recess(c, col, sr)) mul = (int)((int64_t)mul * 92 / 100); /* the wall in shade */
								px = shade(shade(base, mul), dimmul);
							}
							pp_px *d = colp + (size_t)y * t->stride;
							*d = t->premul ? (op >= 256 ? px | 0xFF000000u : lerp_px(*d, px | 0xFF000000u, (uint32_t)op)) : blend_px(*d, px, op);
						}
						if (q >= fo.n) break;
						if (fo.b[q] > s) s = fo.b[q];
					}
					if (j < cv.n && cv.b[j] > at) at = cv.b[j];
				}
				cover_add(&cv, la, lb);
			}
		}
		if (!face) continue;
		/* The face over it, down the column in 16.16 steps: rows of colbuf from 1 (0 and h + 1 clear: the top and bottom
		 * edges blend out). */
		const uint32_t dmul = (uint32_t)(dimmul >> 8), omul = (uint32_t)(op > 256 ? 256 : op); /* 0..256 */
		int32_t fy = fy0;
		pp_px *d = colp + (size_t)ya * t->stride;
		for (int y = ya; y < yb; y++, fy += step, d += t->stride) {
			const int32_t r = fy >> 16;
			if (r < 0 || r > h) continue;
			const uint32_t wy = (uint32_t)(fy >> 8) & 255;
			uint32_t px = lerp_px(colbuf[r], colbuf[r + 1], wy);
			if (mix) px = lerp_px(px, lerp_px(colbuf2[r], colbuf2[r + 1], wy), (uint32_t)mix);
			put_px(d, px, dmul, omul, t->premul);
		}
	}
}

/* ---- a cart with a profile ---- */

/* The profile's depth at a row of the face (the nearer one where it steps). */
static float depth_at(const struct flip_solid *s, float row)
{
	float z = s->z[s->n - 1];
	for (int i = 0; i + 1 < s->n; i++) {
		const float a = s->row[i], b = s->row[i + 1];
		if (row < a || row > b) continue;
		const float at = b > a ? s->z[i] + (s->z[i + 1] - s->z[i]) * (row - a) / (b - a) : fminf(s->z[i], s->z[i + 1]);
		z = row == a && i ? fminf(z, at) : at;
	}
	return z;
}

/* The face is projected onto the profile from the eye in front of it, so a point of it at depth z is this much further
 * from the middle; facing front the drawing is then the face itself. */
HOT float spread_at(const struct flip_solid *s, float z) { return 1 + z / s->eye; }

HOT uint32_t lit(uint32_t rgb, float k)
{
	uint32_t out = 0;
	for (int b = 0; b < 24; b += 8) out |= (uint32_t)fminf(255.0f, (float)(rgb >> b & 255) * k) << b;
	return out;
}

/* The panel's paint: lighter at the top, a thin bright line along its outline and a darker one inside that. */
static float panel_light(const struct flip_solid *s, float w, float y, float in)
{
	const float k = 1.08f - 0.26f * (y - s->side_y) / (float)s->side.h;
	return in < 0.008f * w ? k * 1.35f : in < 0.014f * w ? k * 0.8f : k;
}

/* A side panel's picture: the profile's outline closed at the back, its edges smooth. */
static int make_panel(struct flip_solid *s, int w, int h, uint32_t colour)
{
	enum { EDGES = SHF_PROFILE_MAX + 2 };
	const int n = s->n + 2;
	float py[EDGES], pz[EDGES], top = 1e9f, bottom = -1e9f;
	for (int i = 0; i < s->n; i++) {
		pz[i] = s->z[i], py[i] = (s->row[i] - (float)h / 2) * spread_at(s, s->z[i]);
		top = fminf(top, py[i]), bottom = fmaxf(bottom, py[i]);
	}
	pz[s->n] = pz[s->n + 1] = s->depth, py[s->n] = py[s->n - 1], py[s->n + 1] = py[0];
	struct pp_img *p = &s->side;
	s->side_y = floorf(top);
	p->w = (int)ceilf(s->depth), p->h = (int)ceilf(bottom) - (int)s->side_y;
	p->px = malloc((size_t)p->w * p->h * sizeof *p->px);
	/* How far each pixel is from the outline, squared: past reach the outline neither lights nor cuts it. */
	const float reach = 0.014f * (float)w + 1;
	float *d2 = malloc((size_t)p->w * p->h * sizeof *d2);
	if (!p->px || !d2) {
		free(d2);
		return -1;
	}
	for (int i = 0; i < p->w * p->h; i++) d2[i] = reach * reach;
	for (int i = 0, j = n - 1; i < n; j = i++) {
		const float ey = py[i] - py[j], ez = pz[i] - pz[j], len = ey * ey + ez * ez;
		const int y0 = (int)fmaxf(0, fminf(py[i], py[j]) - reach - s->side_y), y1 = (int)fminf((float)p->h, fmaxf(py[i], py[j]) + reach + 1 - s->side_y);
		const int x0 = (int)fmaxf(0, fminf(pz[i], pz[j]) - reach), x1 = (int)fminf((float)p->w, fmaxf(pz[i], pz[j]) + reach + 1);
		if (len <= 0) continue;
		for (int y = y0; y < y1; y++)
			for (int x = x0; x < x1; x++) {
				const float dy = s->side_y + (float)y + 0.5f - py[j], dz = (float)x + 0.5f - pz[j];
				float t = (dy * ey + dz * ez) / len;
				t = t < 0 ? 0 : t > 1 ? 1 : t;
				const float qy = dy - t * ey, qz = dz - t * ez, q = qy * qy + qz * qz;
				if (q < d2[y * p->w + x]) d2[y * p->w + x] = q;
			}
	}
	for (int x = 0; x < p->w; x++) {
		/* Down the column it is in the panel past an odd number of the outline's crossings. */
		float cross[EDGES];
		int nc = 0, at = 0;
		for (int i = 0, j = n - 1; i < n; j = i++) {
			const float Z = (float)x + 0.5f;
			if ((pz[i] > Z) == (pz[j] > Z)) continue;
			int k = nc++;
			const float y = (py[i] - py[j]) * (Z - pz[j]) / (pz[i] - pz[j]) + py[j];
			for (; k > 0 && cross[k - 1] > y; k--) cross[k] = cross[k - 1];
			cross[k] = y;
		}
		for (int y = 0; y < p->h; y++) {
			const float Y = s->side_y + (float)y + 0.5f, q = d2[y * p->w + x], d = q < reach * reach ? sqrtf(q) : reach;
			while (at < nc && cross[at] < Y) at++;
			const int in = at & 1;
			const uint32_t a = (uint32_t)(fminf(1.0f, fmaxf(0.0f, in ? 0.5f + d : 0.5f - d)) * 255 + 0.5f);
			uint32_t px = 0;
			if (a) {
				const uint32_t rgb = lit(colour, panel_light(s, (float)w, Y, in ? d : 0));
				px = a == 255 ? 0xFF000000u | rgb : a << 24 | (scale_px(rgb, a + (a >> 7)) & 0xFFFFFFu);
			}
			p->px[(size_t)y * p->w + x] = px;
		}
	}
	free(d2);
	return 0;
}

int flip_solid_make(struct flip_solid *s, int w, int h, const int32_t *profile, int n, float depth, uint32_t colour,
                    struct pp_img *up, int up_x, int up_y)
{
	memset(s, 0, sizeof *s);
	if (up) {
		s->up = *up;
		memset(up, 0, sizeof *up);
	}
	s->n = n;
	s->depth = fmaxf(1.0f, depth * (float)w);
	s->eye = FLIP_EYE * (float)w;
	for (int i = 0; i < n; i++) {
		s->row[i] = (float)profile[2 * i] / THM_MILLION * (float)h;
		s->z[i] = (float)profile[2 * i + 1] / THM_MILLION * (float)w;
	}
	s->rim = malloc((size_t)h * sizeof *s->rim);
	if (!s->rim || make_panel(s, w, h, colour)) {
		flip_solid_free(s);
		return -1;
	}
	for (int r = 0; r < h; r++) {
		const float row = (float)r + 0.5f, y = (row - (float)h / 2) * spread_at(s, depth_at(s, row));
		s->rim[r] = 0xFF000000u | lit(colour, panel_light(s, (float)w, y, 0));
	}
	s->up_x = up_x, s->up_y = up_y;
	s->foot_x = (float)s->up.w / 2, s->foot_y = (float)s->up.h;
	for (int y = s->up.h - 1, sum = 0; y >= 0 && !sum; y--) { /* it stands on the middle of its lowest row mostly there */
		float at = 0;
		for (int x = 0; x < s->up.w; x++) {
			const int a = (int)(s->up.px[(size_t)y * s->up.w + x] >> 24);
			if (a >= 128) sum += a, at += (float)a * ((float)x + 0.5f);
		}
		if (sum) s->foot_x = at / (float)sum, s->foot_y = (float)y + 1;
	}
	return 0;
}

void flip_solid_free(struct flip_solid *s)
{
	pp_img_free(&s->side);
	pp_img_free(&s->up);
	free(s->rim);
	memset(s, 0, sizeof *s);
}

int flip_front(const struct flip_cart *c, struct pp_img *out)
{
	const struct pp_img *f = &c->face, *up = c->solid ? &c->solid->up : NULL;
	memset(out, 0, sizeof *out);
	out->px = malloc((size_t)f->w * f->h * sizeof *out->px);
	out->span = f->span ? malloc((size_t)f->h * 2 * sizeof *out->span) : NULL;
	if (!out->px || (f->span && !out->span)) {
		pp_img_free(out);
		return -1;
	}
	memcpy(out->px, f->px, (size_t)f->w * f->h * sizeof *out->px);
	if (f->span) memcpy(out->span, f->span, (size_t)f->h * 2 * sizeof *out->span);
	out->w = f->w, out->h = f->h, out->opaque = f->opaque;
	for (int y = 0; up && up->px && y < up->h; y++) {
		const int Y = c->solid->up_y + y;
		if (Y < 0 || Y >= f->h) continue;
		for (int x = 0; x < up->w; x++) {
			const int X = c->solid->up_x + x;
			if (X < 0 || X >= f->w) continue;
			put_px(&out->px[(size_t)Y * f->w + X], up->px[(size_t)y * up->w + x], 256, 256, 1);
			if (!out->span || !out->px[(size_t)Y * f->w + X]) continue;
			if (out->span[2 * Y] >= out->span[2 * Y + 1]) out->span[2 * Y] = (int16_t)X, out->span[2 * Y + 1] = (int16_t)(X + 1);
			if (X < out->span[2 * Y]) out->span[2 * Y] = (int16_t)X;
			if (X >= out->span[2 * Y + 1]) out->span[2 * Y + 1] = (int16_t)(X + 1);
		}
	}
	return 0;
}

/* Where the upright picture stands on the screen: its foot, and its pixels' size. */
struct standing { float x, y, m; };
static struct standing stand_at(const struct flip_cart *c, const struct cam *k)
{
	const struct flip_solid *s = c->solid;
	const float row = (float)s->up_y + s->foot_y, z = depth_at(s, row), g = spread_at(s, z);
	const float U = ((float)s->up_x + s->foot_x - (float)c->face.w / 2) * g * k->sc, wd = -z * k->sc;
	const float kk = k->P / (k->P - (-U * k->s + wd * k->c));
	return (struct standing){ k->cx + (U * k->c + wd * k->s) * kk, k->cy + (row - (float)c->face.h / 2) * g * k->sc * kk, g * k->sc * kk };
}

/* The box a pose of a cart with a profile covers on the screen. */
static void solid_box(const struct flip_cart *c, const struct cam *k, float *x0, float *y0, float *x1, float *y1)
{
	const struct flip_solid *s = c->solid;
	*x0 = *y0 = 1e9f, *x1 = *y1 = -1e9f;
	for (int i = 0; i <= s->n; i++) {
		const float z = i < s->n ? s->z[i] : s->depth, g = i < s->n ? spread_at(s, z) : 1, wd = -z * k->sc;
		const float yt = i < s->n ? (s->row[i] - (float)c->face.h / 2) * g : s->side_y;
		const float yb = i < s->n ? yt : s->side_y + (float)s->side.h;
		for (int e = -1; e <= 1; e += 2) {
			const float U = (float)(e * c->face.w) / 2 * g * k->sc, kk = k->P / (k->P - (-U * k->s + wd * k->c));
			const float X = k->cx + (U * k->c + wd * k->s) * kk;
			*x0 = fminf(*x0, X), *x1 = fmaxf(*x1, X);
			*y0 = fminf(*y0, k->cy + yt * k->sc * kk), *y1 = fmaxf(*y1, k->cy + yb * k->sc * kk);
		}
	}
	if (s->up.px) {
		const struct standing a = stand_at(c, k);
		*x0 = fminf(*x0, a.x - s->foot_x * a.m), *x1 = fmaxf(*x1, a.x + ((float)s->up.w - s->foot_x) * a.m);
		*y0 = fminf(*y0, a.y - s->foot_y * a.m), *y1 = fmaxf(*y1, a.y + ((float)s->up.h - s->foot_y) * a.m);
	}
}

/* One screen column of the frame: rows [y0, y1), and how its pixels go in. */
struct strip { pp_px *px; int stride, y0, y1, premul; uint32_t dmul, omul; };

/* col's rows [0, h) (col[1..h], clear above and below) down the screen from top, vs px a row, within [ya, yb). */
HOT void put_column(const struct strip *st, const uint32_t *col, int h, float top, float vs, int ya, int yb)
{
	if (ya < st->y0) ya = st->y0;
	if (yb > st->y1) yb = st->y1;
	const float inv = 1 / vs;
	int32_t fy = (int32_t)((((float)ya + 0.5f - top) * inv + 0.5f) * 65536);
	const int32_t step = (int32_t)(inv * 65536);
	pp_px *d = st->px + (size_t)ya * st->stride;
	for (int y = ya; y < yb; y++, fy += step, d += st->stride) {
		const int32_t r = fy >> 16;
		if (r < 0 || r > h) continue;
		put_px(d, lerp_px(col[r], col[r + 1], (uint32_t)(fy >> 8) & 255), st->dmul, st->omul, st->premul);
	}
}

/* The face around (u, r) (16.16 px): the span sp from u0 on averaged (q: 2^32 / sp, at most 2^16), the two nearest rows
 * blended. */
HOT uint32_t face_box(const struct pp_img *f, int32_t u0, int32_t sp, uint32_t q, int32_t r)
{
	const int32_t rf = r - 32768, u1 = u0 + sp;
	const int y0 = rf >> 16, last = f->h - 1;
	const uint32_t *a = f->px + (size_t)(y0 < 0 ? 0 : y0 > last ? last : y0) * f->w;
	const uint32_t *b = f->px + (size_t)(y0 < 0 ? 0 : y0 >= last ? last : y0 + 1) * f->w;
	uint32_t arb = 0, aag = 0, brb = 0, bag = 0, left = 256;
	for (int32_t x = u0 >> 16, at = u0; at < u1; x++) {
		const int32_t next = (x + 1) * 65536;
		uint32_t w = next < u1 ? (uint32_t)(((uint64_t)(uint32_t)(next - at) * q) >> 24) : left; /* the shares are 256 in all */
		at = next;
		left -= w;
		if (x < 0 || x >= f->w) continue;
		arb += (a[x] & 0xFF00FFu) * w, aag += (a[x] >> 8 & 0xFF00FFu) * w;
		brb += (b[x] & 0xFF00FFu) * w, bag += (b[x] >> 8 & 0xFF00FFu) * w;
	}
	return lerp_px((arb >> 8 & 0xFF00FFu) | (aag & 0xFF00FF00u), (brb >> 8 & 0xFF00FFu) | (bag & 0xFF00FF00u), (uint32_t)(rf >> 8) & 255);
}

/* A pixel of the face at the edge that meets the side panel: past is the share of it beyond that edge, below 1 (the
 * panel's paint), and where the picture is not whole there the paint shows too. */
HOT uint32_t with_rim(uint32_t px, uint32_t rim, float past)
{
	if (past > 0) px = lerp_px(px, rim, (uint32_t)(past * 256));
	const uint32_t ia = 255 - (px >> 24);
	return ia ? px + scale_px(rim, ia + (ia >> 7)) : px;
}

/* A cart with a profile being drawn: what is the same in every column. */
struct solid_draw {
	const struct pp_img *face;
	const struct flip_solid *s;
	const struct cam *k;
	float hw, hh;     /* half the face */
	float near;       /* the side turned to the viewer: -1 left, 1 right */
	int panel;        /* its panel shows */
	int quality;
	float g[SHF_PROFILE_MAX];   /* spread_at each point */
	float inv[SHF_PROFILE_MAX]; /* the face's px a screen px at each point's depth, straight on */
	float lim[SHF_PROFILE_MAX]; /* the face's column at the panel's edge */
	struct strip st;
	struct columns cols;
	/* The column at hand, at each point of the profile: the face's column on the screen column's right edge (from the
	 * face's middle) and in its middle, how much of the face it spans, its scale, and where the point lands. */
	float right[SHF_PROFILE_MAX], u[SHF_PROFILE_MAX], span[SHF_PROFILE_MAX], sc[SHF_PROFILE_MAX], py[SHF_PROFILE_MAX];
};

/* The next column's points (on: the last one was the column before it). 0 when nothing of the face can be in it. */
static int next_column(struct solid_draw *o, int X, int *on)
{
	const struct flip_solid *s = o->s;
	const struct cam *k = o->k;
	int any = 0;
	for (int i = 0; i < s->n; i++) {
		if (i && s->z[i] == s->z[i - 1]) {
			o->right[i] = o->right[i - 1], o->u[i] = o->u[i - 1], o->span[i] = o->span[i - 1], o->sc[i] = o->sc[i - 1];
		} else {
			const float wd = -s->z[i] * k->sc, left = o->right[i];
			float ua = 0, ub, um, vs;
			if ((!*on && !column_at(k, (float)X - k->cx, wd, &ua, &vs)) || !column_at(k, (float)(X + 1) - k->cx, wd, &ub, &vs) ||
			    !column_at(k, (float)X + 0.5f - k->cx, wd, &um, &vs))
				return *on = 0;
			const float a = *on ? left : ua * o->inv[i], b = ub * o->inv[i];
			o->right[i] = b;
			o->u[i] = (a + b) / 2 + o->hw, o->span[i] = fmaxf(1.0f, fabsf(b - a));
			o->sc[i] = vs * o->g[i];
		}
		o->py[i] = k->cy + (s->row[i] - o->hh) * o->sc[i];
		any |= o->u[i] + o->span[i] > 0 && o->u[i] - o->span[i] < (float)o->face->w;
	}
	*on = 1;
	return any;
}

/* How far column u of the face at a point is past the panel's edge, and whether the band from i on meets that edge. */
HOT float past_edge(const struct solid_draw *o, int i) { return o->near * (o->u[i] - o->lim[i]); }
#define RIM_W 0.04f /* the picture's rounded edge is within this share of the width */
static int at_edge(const struct solid_draw *o, int i)
{
	const float in = -RIM_W * (float)o->face->w;
	return past_edge(o, i) + o->span[i] > in || past_edge(o, i + 1) + o->span[i + 1] > in;
}

/* The band from point i to the next, both at one depth, rows [a, b) of the column (first, last: the face's own top or
 * bottom, which blends out). Rows past the band's own (a step's) repeat its end. */
static void flat_band(struct solid_draw *o, int i, int half, int a, int b, int first, int last)
{
	const struct strip *st = &o->st;
	const int h = o->face->h;
	const float r0 = o->s->row[i], r1 = o->s->row[i + 1];
	const float ua = o->u[i] - o->span[i] / 2, ub = o->u[i] + o->span[i] / 2, past = (past_edge(o, i) + o->span[i] / 2) / o->span[i];
	if (ub <= -1 || ua >= (float)o->face->w + 1 || past >= 1) return;
	const int top = (int)fmaxf(0, floorf(half ? fmaxf(r0, o->hh) : r0) - 1);
	const int end = (int)fminf((float)h, ceilf(half ? r1 : fminf(r1, o->hh)) + 1);
	uint32_t *const col = o->cols.a;
	col[h + 1] = 0;
	face_column(o->face, ua, ub, o->quality, col, o->cols.acc, top, end);
	if (o->panel && at_edge(o, i))
		for (int r = top; r < end; r++) col[r + 1] = with_rim(col[r + 1], o->s->rim[r], past);
	const uint32_t up_to = col[top + 1], down_to = col[end];
	const int ra = first ? a : (int)fmaxf((float)a, ceilf(o->py[i] - 0.5f));
	const int rb = last ? b : (int)fminf((float)b, ceilf(o->py[i + 1] - 0.5f));
	for (int y = a < st->y0 ? st->y0 : a; y < ra && y < st->y1; y++) put_px(st->px + (size_t)y * st->stride, up_to, st->dmul, st->omul, st->premul);
	put_column(st, col, h, o->k->cy - o->hh * o->sc[i], o->sc[i], ra, rb);
	for (int y = rb < st->y0 ? st->y0 : rb; y < b && y < st->y1; y++) put_px(st->px + (size_t)y * st->stride, down_to, st->dmul, st->omul, st->premul);
}

/* A sloping band: along the column the face's place is a ratio of two straight lines, taken every SLOPE_STEP rows and
 * evenly between. */
#define SLOPE_STEP 8
static void sloping_band(struct solid_draw *o, int i, int a, int b)
{
	const struct strip *st = &o->st;
	const float r0 = o->s->row[i], r1 = o->s->row[i + 1], u0 = o->u[i], u1 = o->u[i + 1], sp = (o->span[i] + o->span[i + 1]) / 2;
	const int w = o->face->w, h = o->face->h, edge = at_edge(o, i);
	if (fmaxf(u0 + o->span[i], u1 + o->span[i + 1]) <= 0 || fminf(u0 - o->span[i], u1 - o->span[i + 1]) >= (float)w) return;
	const float qa = 1 / o->sc[i], qb = 1 / o->sc[i + 1];
	const int32_t isp = (int32_t)(sp * 65536), w16 = w * 65536;
	const uint32_t q = (uint32_t)(4294967296.0f / (sp * 65536));
	const int ye = b > st->y1 ? st->y1 : b;
	for (int y = a < st->y0 ? st->y0 : a; y < ye;) {
		const int yn = y + SLOPE_STEP < ye ? y + SLOPE_STEP : ye;
		float at[2];
		for (int e = 0; e < 2; e++) {
			const float m = (float)(e ? yn : y) + 0.5f - o->k->cy, den = (r1 - r0) - m * (qb - qa);
			at[e] = den != 0 ? fminf(1.0f, fmaxf(0.0f, (m * qa - (r0 - o->hh)) / den)) : 0;
		}
		const float each = 65536 / (float)(yn - y);
		int32_t uu = (int32_t)((u0 + (u1 - u0) * at[0] - sp / 2) * 65536), rr = (int32_t)((r0 + (r1 - r0) * at[0]) * 65536);
		const int32_t du = (int32_t)((u1 - u0) * (at[1] - at[0]) * each), dr = (int32_t)((r1 - r0) * (at[1] - at[0]) * each);
		for (pp_px *d = st->px + (size_t)y * st->stride; y < yn; y++, d += st->stride, uu += du, rr += dr) {
			uint32_t px = uu + isp <= 0 || uu >= w16 ? 0 : face_box(o->face, uu, isp, q, rr);
			if (edge) {
				const float r = (float)rr / 65536, l = o->lim[i] + (o->lim[i + 1] - o->lim[i]) * (r - r0) / (r1 - r0);
				const float in = o->near * ((float)uu / 65536 + sp / 2 - l);
				if (in >= sp / 2) continue;
				if (o->panel && in + sp > -RIM_W * (float)w) px = with_rim(px, o->s->rim[(int)r < h ? (int)r : h - 1], (in + sp / 2) / sp);
			}
			put_px(d, px, st->dmul, st->omul, st->premul);
		}
	}
}

/* The bands from the eye's height outwards, up and down: a nearer band's end hides what starts behind it, and a step
 * towards the viewer shows its edge's row drawn on. */
static void bands_column(struct solid_draw *o)
{
	const struct flip_solid *s = o->s;
	for (int half = 0; half < 2; half++) {
		float from = o->k->cy;
		for (int j = 0; j < s->n - 1; j++) {
			const int i = half ? j : s->n - 2 - j;
			const float r0 = s->row[i], r1 = s->row[i + 1];
			if (r1 <= r0 || (half ? r1 <= o->hh : r0 >= o->hh)) continue;
			const float ya = half ? from : fminf(o->py[i], from), yb = half ? fmaxf(o->py[i + 1], from) : from;
			if (yb <= ya) continue;
			from = half ? yb : ya;
			const int flat = s->z[i] == s->z[i + 1], first = flat && i == 0 && !half, last = flat && i == s->n - 2 && half;
			const int a = first ? (int)floorf(ya - 0.5f) : (int)ceilf(ya - 0.5f), b = last ? (int)ceilf(yb + 0.5f) : (int)ceilf(yb - 0.5f);
			if (flat) flat_band(o, i, half, a, b, first, last);
			else sloping_band(o, i, a, b);
		}
	}
}

/* A flat picture's columns [ua, ub) down the screen column from top, vs px a row. */
static void picture_column(struct solid_draw *o, const struct pp_img *p, float ua, float ub, float top, float vs)
{
	if (ub <= -1 || ua >= (float)p->w + 1) return;
	face_column(p, ua, ub, o->quality, o->cols.a, o->cols.acc, 0, p->h);
	o->cols.a[p->h + 1] = 0;
	put_column(&o->st, o->cols.a, p->h, top, vs, (int)floorf(top - 0.5f), (int)ceilf(top + (float)p->h * vs + 0.5f));
}

/* The side panel: its plane crosses a column at one depth. */
static void panel_column(struct solid_draw *o, int X)
{
	const struct cam *k = o->k;
	const float U = o->near * o->hw * k->sc;
	float d[2], um, vs;
	for (int e = 0; e < 2; e++) {
		const float dx = (float)(X + e) - k->cx;
		d[e] = -(U * (dx * k->s - k->P * k->c) + dx * k->P) / ((k->s * k->P + dx * k->c) * k->sc);
	}
	const float d0 = fminf(d[0], d[1]), d1 = fmaxf(d[0], d[1]), mid = fminf(o->s->depth, fmaxf(0.0f, (d0 + d1) / 2));
	if (d1 <= 0 || d0 >= o->s->depth || !column_at(k, (float)X + 0.5f - k->cx, -mid * k->sc, &um, &vs)) return;
	picture_column(o, &o->s->side, d0, d1, k->cy + o->s->side_y * vs, vs);
}

static void draw_solid(const struct flip_cart *c, const struct cam *k, float dim, float vis, const struct flip_target *t, int quality)
{
	const struct flip_solid *s = c->solid;
	const int h = c->face.h, op = (int)(vis * 256 + 0.5f);
	if (op <= 0 || !c->face.px) return;
	float bx0, by0, bx1, by1;
	solid_box(c, k, &bx0, &by0, &bx1, &by1);
	const int x0 = (int)fmaxf((float)t->x0, floorf(bx0) - 1), x1 = (int)fminf((float)t->x1, ceilf(bx1) + 1);
	struct solid_draw o = { .face = &c->face, .s = s, .k = k, .hw = (float)c->face.w / 2, .hh = (float)h / 2, .quality = quality };
	if (x1 <= x0 || t->y1 <= t->y0 || columns_of(h > s->side.h ? h : s->side.h, &o.cols)) return;
	o.st = (struct strip){ NULL, t->stride, t->y0, t->y1, t->premul, (uint32_t)((int)((1 - dim) * 65536 + 0.5f) >> 8), (uint32_t)op };
	/* The panel shows once the eye is past its plane (inward 1); before that the face's front edge hides what is behind
	 * it by as much as the eye has moved over. */
	const float inward = fminf(1.0f, k->P / k->sc * fabsf(k->s) / o.hw);
	o.near = k->s > 0 ? -1.0f : 1.0f;
	o.panel = inward >= 1;
	for (int i = 0; i < s->n; i++) {
		o.g[i] = spread_at(s, s->z[i]);
		o.inv[i] = 1 / (k->sc * o.g[i]);
		o.lim[i] = o.hw + o.near * o.hw * (1 + (1 - inward) * s->z[i] / s->eye) / o.g[i];
	}
	const struct standing up = s->up.px ? stand_at(c, k) : (struct standing){ 0, 0, 0 };
	for (int X = x0, on = 0; X < x1; X++) {
		o.st.px = t->px + X;
		if (next_column(&o, X, &on)) bands_column(&o);
		if (o.panel) panel_column(&o, X);
		if (up.m > 0) {
			const float ua = ((float)X - up.x) / up.m + s->foot_x;
			picture_column(&o, &s->up, ua, ua + 1 / up.m, up.y - s->foot_y * up.m, up.m);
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

static float eye_of(const struct flip_cart *c) { return c->solid ? c->solid->eye : FLIP_PERSPECTIVE; }

void flip_draw(const struct flip_cart *c, const struct flip_pose *p, const struct flip_target *t, int left_mix, int quality)
{
	struct cam k;
	cam_of(p, eye_of(c), 1, &k);
	draw_at(c, &k, p->dim, p->vis, t, left_mix, quality);
}

void flip_bounds(const struct flip_cart *c, float turn, float scale, int *x, int *y, int *w, int *h)
{
	if (c->solid) {
		const struct flip_pose p = { 0, 0, turn, scale, 0, 1 };
		struct cam k;
		float x0, y0, x1, y1;
		cam_of(&p, c->solid->eye, 1, &k);
		solid_box(c, &k, &x0, &y0, &x1, &y1);
		*x = (int)floorf(x0) - 1, *w = (int)ceilf(x1) + 1 - *x;
		*y = (int)floorf(y0) - 1, *h = (int)ceilf(y1) + 1 - *y;
		return;
	}
	const float cs = cosf(turn), sn = sinf(turn), P = FLIP_PERSPECTIVE;
	float minx = 1e9f, maxx = -1e9f, maxk = 0;
	const int n = c->layers;
	for (int i = 0; i <= n; i++) {
		const float sx = c->sx[i];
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

/* Working buffers kept from call to call (UI thread only): a fresh large block each time would cost its pages'
 * first touches again. At least n words, the old contents left; NULL: no memory. */
enum { SCRATCH_BIG, SCRATCH_TMP, SCRATCH_SUM, SCRATCH_COUNT };
static uint32_t *scratch(int which, size_t n)
{
	static uint32_t *buf[SCRATCH_COUNT];
	static size_t cap[SCRATCH_COUNT];
	if (n > cap[which]) {
		free(buf[which]);
		buf[which] = malloc(n * sizeof *buf[which]);
		cap[which] = buf[which] ? n : 0;
	}
	return buf[which];
}

/* flip_render_rest's work in parts at once (bands.h): the cart drawn in columns, then the picture averaged down in rows. */
#define REST_PARTS 8
struct rest_job {
	const struct flip_cart *c;
	const struct cam *k;
	const struct flip_target *tg;
	int left, ss, W, bw, bh;
	pp_px *big;
	struct pp_img *out;
};

static void rest_draw_part(void *arg, int i)
{
	const struct rest_job *j = arg;
	struct flip_target tg = *j->tg;
	tg.x0 = j->W * i / REST_PARTS;
	tg.x1 = j->W * (i + 1) / REST_PARTS;
	draw_at(j->c, j->k, 0, 1, &tg, j->left ? 256 : 0, 2);
}

static void rest_average_part(void *arg, int i)
{
	const struct rest_job *j = arg;
	const int ss = j->ss, bw = j->bw, W = j->W;
	const uint32_t n = (uint32_t)(ss * ss);
	for (int y = j->bh * i / REST_PARTS; y < j->bh * (i + 1) / REST_PARTS; y++)
		for (int x = 0; x < bw; x++) {
			uint32_t rb = 0, ag = 0;
			for (int jj = 0; jj < ss; jj++)
				for (int ii = 0; ii < ss; ii++) {
					const uint32_t q = j->big[(size_t)(y * ss + jj) * W + (size_t)(x * ss + ii)];
					rb += q & 0xFF00FFu; /* at most 16 samples: no carry between the halves */
					ag += (q >> 8) & 0xFF00FFu;
				}
			const uint32_t r = ((rb >> 16) + n / 2) / n, b = ((rb & 0xFFFFu) + n / 2) / n;
			const uint32_t a = ((ag >> 16) + n / 2) / n, g = ((ag & 0xFFFFu) + n / 2) / n;
			j->out->px[(size_t)y * bw + x] = a << 24 | r << 16 | g << 8 | b;
		}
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
	pp_px *big = ss > 1 ? scratch(SCRATCH_BIG, (size_t)W * H) : NULL;
	if (big) memset(big, 0, (size_t)W * H * sizeof *big);
	out->px = calloc((size_t)bw * bh, sizeof *out->px);
	out->span = malloc((size_t)bh * 2 * sizeof *out->span);
	if ((ss > 1 && !big) || !out->px || !out->span) {
		pp_img_free(out);
		return -1;
	}
	struct flip_pose p = { (float)(-bx * ss), (float)(-by * ss), turn, FLIP_SIDE, 0, 1 };
	struct cam k;
	cam_of(&p, eye_of(c), (float)ss, &k);
	struct flip_target tg = { big ? big : out->px, W, H, W, 0, 0, W, H, 1 };
	struct rest_job job = { c, &k, &tg, left, ss, W, bw, bh, big, out };
	bands_run(rest_draw_part, &job, REST_PARTS);
	out->w = bw;
	out->h = bh;
	out->opaque = 0;
	if (big) bands_run(rest_average_part, &job, REST_PARTS);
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

/* flip_scale_down's two passes in parts at once (bands.h): source rows, then target rows (each part its own sums). */
#define SCALE_PARTS 8
struct scale_job {
	const struct pp_img *src;
	struct pp_img *dst;
	const int *xw, *yw;
	int nx, ny;
	uint32_t *tmp, *sum;
};

/* tmp[y][x] = the weights times the source pixels (16 bits a channel: weights sum to 256, channels to 255) */
static void scale_rows_part(void *arg, int part)
{
	const struct scale_job *j = arg;
	const int sw = j->src->w, sh = j->src->h, dw = j->dst->w;
	for (int y = sh * part / SCALE_PARTS; y < sh * (part + 1) / SCALE_PARTS; y++) {
		const uint32_t *row = j->src->px + (size_t)y * sw;
		uint32_t *t = j->tmp + (size_t)y * dw * 2;
		memset(t, 0, (size_t)dw * 2 * sizeof *t);
		for (int i = 0; i < j->nx; i++) {
			const uint32_t p = row[j->xw[3 * i + 1]], wt = (uint32_t)j->xw[3 * i + 2];
			uint32_t *q = t + 2 * j->xw[3 * i];
			q[0] += (p & 0xFF00FFu) * wt;
			q[1] += ((p >> 8) & 0xFF00FFu) * wt;
		}
	}
}

/* down: each target row the source rows it covers, a row at a time; the pairs split before summing (no carry: each
 * channel's row sum is below 2^16 and the weights sum to 256, so 32 bits hold the column sums) */
static void scale_down_part(void *arg, int part)
{
	const struct scale_job *j = arg;
	const int dw = j->dst->w, dh = j->dst->h, y0 = dh * part / SCALE_PARTS, y1 = dh * (part + 1) / SCALE_PARTS;
	uint32_t *sum = j->sum + (size_t)dw * 4 * part;
	int i = 0;
	while (i < j->ny && j->yw[3 * i] < y0) i++;
	for (int y = y0; y < y1; y++) {
		uint32_t *o = j->dst->px + (size_t)y * dw;
		memset(sum, 0, (size_t)dw * 4 * sizeof *sum);
		for (; i < j->ny && j->yw[3 * i] == y; i++) {
			const uint32_t *q = j->tmp + (size_t)j->yw[3 * i + 1] * dw * 2, wt = (uint32_t)j->yw[3 * i + 2];
			uint32_t *s = sum;
			for (int x = 0; x < dw; x++, q += 2, s += 4) {
				s[0] += (q[0] >> 16) * wt, s[1] += (q[0] & 0xFFFFu) * wt;
				s[2] += (q[1] >> 16) * wt, s[3] += (q[1] & 0xFFFFu) * wt;
			}
		}
		const uint32_t *s = sum;
		for (int x = 0; x < dw; x++, s += 4) {
			const uint32_t R = (s[0] + 32768) >> 16, B = (s[1] + 32768) >> 16, A = (s[2] + 32768) >> 16, G = (s[3] + 32768) >> 16;
			o[x] = (A > 255 ? 255 : A) << 24 | (R > 255 ? 255 : R) << 16 | (G > 255 ? 255 : G) << 8 | (B > 255 ? 255 : B);
		}
		int lo = 0, hi = dw;
		while (lo < hi && !o[lo]) lo++;
		while (hi > lo && !o[hi - 1]) hi--;
		j->dst->span[2 * y] = (int16_t)lo;
		j->dst->span[2 * y + 1] = (int16_t)hi;
	}
}

/* src averaged down to dw x dh (each target pixel the source pixels it covers, by the area covered): a row pass
 * into a column of sums, then down. 0, or -1 (no memory: dst empty). */
int flip_scale_down(const struct pp_img *src, int dw, int dh, struct pp_img *dst)
{
	memset(dst, 0, sizeof *dst);
	const int sw = src->w, sh = src->h;
	if (!src->px || dw < 1 || dh < 1 || dw > sw || dh > sh) return -1;
	if (dw == sw && dh == sh) { /* the same size: each pixel its own (what the sums below give) */
		dst->px = malloc((size_t)dw * dh * sizeof *dst->px);
		dst->span = malloc((size_t)dh * 2 * sizeof *dst->span);
		if (!dst->px || !dst->span) {
			pp_img_free(dst);
			return -1;
		}
		memcpy(dst->px, src->px, (size_t)dw * dh * sizeof *dst->px);
		for (int y = 0; y < dh; y++) {
			const uint32_t *o = dst->px + (size_t)y * dw;
			int lo = 0, hi = dw;
			while (lo < hi && !o[lo]) lo++;
			while (hi > lo && !o[hi - 1]) hi--;
			dst->span[2 * y] = (int16_t)lo;
			dst->span[2 * y + 1] = (int16_t)hi;
		}
		dst->w = dw, dst->h = dh, dst->opaque = src->opaque;
		return 0;
	}
	/* Each target column (row) as source columns (rows) with weights in 1/256 of the target pixel, summing to 256. */
	int *xw = malloc((size_t)(sw + dw) * 3 * sizeof *xw), *yw = malloc((size_t)(sh + dh) * 3 * sizeof *yw);
	uint32_t *tmp = scratch(SCRATCH_TMP, (size_t)dw * sh * 2); /* two channel pairs a pixel */
	dst->px = malloc((size_t)dw * dh * sizeof *dst->px);
	dst->span = malloc((size_t)dh * 2 * sizeof *dst->span);
	if (!xw || !yw || !tmp || !dst->px || !dst->span) {
		free(xw);
		free(yw);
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
	dst->w = dw;
	dst->h = dh;
	struct scale_job job = { src, dst, xw, yw, nw[0], nw[1], tmp, NULL };
	job.sum = scratch(SCRATCH_SUM, (size_t)dw * 4 * SCALE_PARTS);
	if (!job.sum) {
		free(xw);
		free(yw);
		pp_img_free(dst);
		return -1;
	}
	bands_run(scale_rows_part, &job, SCALE_PARTS);
	bands_run(scale_down_part, &job, SCALE_PARTS);
	dst->w = dw;
	dst->h = dh;
	dst->opaque = src->opaque;
	free(xw);
	free(yw);
	return 0;
}
