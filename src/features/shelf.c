/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the Shelf (shelf.h). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "carousel.h"
#include "covers.h"
#include "draw.h"
#include "gfx.h"
#include "gfx_rows.h"
#include "media.h"
#include "shelf.h"
#include "shelfv.h"
#include "theme.h"
#include "themev2.h"
#include "ui_colours.h"

#define LABEL_PAD 6       /* text inside a default label */
#define LABEL_LINES 3     /* the game's name on at most this many lines */

/* A move: the row's position slides from sel - start to sel (cr_move-like). */
static struct { int active; float start; uint64_t t0; int moves; } g_mv;
static uint64_t g_frame_ms;   /* this frame's time, every fade from it */
static int g_fading;          /* a cover or a picture drawn this frame is still fading in */
static int g_hide;            /* shelf_motion_hide */
static int g_pending;         /* a picture this frame asked for is not in yet */
static int g_stale = 1;       /* no frame drawn since the view or the selection changed */
static int g_no_text;         /* a cart crossing sizes, drawn at the size that is not the larger share: no text */

/* The cart a motion moves: where it is at rest and what it is made of. */
static struct motion {
	int on, kind, ms, ease, dir, distance;
	int x, y, w, h;           /* the cart at rest (frame, or window and border) */
	int wx, wy, ww, wh;       /* its cover window on screen */
	const struct shf_entry *e;
	const struct shf_values *sv;
	const struct pp_img *frame, *label, *cover, *overlay;
	const struct pp_img *back, *front, *plugged;
	int slot_y, slot_h, fit, border;
	char name[256], sys[32];
	int is_dir, label_name;
	int clip_top, clip_bottom; /* rows of the screen the cart may show in */
	/* The return motion: armed (1) at the launch, playing (2) from its start. */
	int ret, ret_ms;
	uint64_t ret_t0;
} g_mo;

static uint64_t ms_now(void) { return pp_now_ms(); }

float shelf_ease(int ease, float t)
{
	if (t < 0) t = 0;
	if (t > 1) t = 1;
	switch (ease) {
	case SHF_EASE_IN: return t * t;
	case SHF_EASE_OUT: return 1 - (1 - t) * (1 - t);
	case SHF_EASE_IN_OUT: return t < 0.5f ? 2 * t * t : 1 - 2 * (1 - t) * (1 - t);
	default: return t;
	}
}

static float move_ease(const struct shelf_view *v, float t)
{
	if (t < 0) t = 0;
	if (t > 1) t = 1;
	if (v->move_linear) return t;
	t = 1 - t;
	return 1 - t * t * t; /* cubic-out, as the home views */
}

static int op_of(int32_t millionths) { return (int)(((int64_t)millionths * 256 + THM_MILLION / 2) / THM_MILLION); }

/* ---- pictures ---- */

/* An opaque picture at full opacity: a copy of its rows (the frame's top byte stays 0); else a blend. Clipped to the
 * screen. */
static void put_img(const struct pp_img *img, int x, int y, int op)
{
	if (!img || !img->px || op <= 0) return;
	if (!img->opaque || op < 255) {
		pp_img_over(img, x, y, op);
		return;
	}
	const int W = pp_screen.w, H = pp_screen.h;
	int x0 = x < 0 ? 0 : x, x1 = x + img->w > W ? W : x + img->w;
	int y0 = y < 0 ? 0 : y, y1 = y + img->h > H ? H : y + img->h;
	for (int r = y0; r < y1; r++) {
		const uint32_t *s = img->px + (size_t)(r - y) * img->w + (x0 - x);
		pp_px *d = pp_frame + (size_t)r * W + x0;
		for (int i = 0; i < x1 - x0; i++) d[i] = s[i] & 0xFFFFFFu;
	}
}

static void put_fill(int x, int y, int w, int h, pp_px c, int op)
{
	if (op >= 255) pp_fill(x, y, w, h, c);
	else if (op > 0) pp_shade(x, y, w, h, c, op);
}

/* A frame's mask over its cover window as one run a row (the shape's first and last pixel at least half shown): what
 * the panel colour behind a cover and a clip are cut to, without a test per pixel. Kept for the last few windows. */
struct spans { const struct pp_img *mask; int x0, y0, w, h; int16_t *lo, *hi; };
static const struct spans *g_spans; /* the cart being drawn's, or NULL */

static const struct spans *spans_of(const struct pp_img *mask, int x0, int y0, int w, int h)
{
	static struct spans cache[4];
	static int next;
	if (!mask || w < 1 || h < 1 || x0 < 0 || y0 < 0 || x0 + w > mask->w || y0 + h > mask->h) return NULL;
	for (int i = 0; i < 4; i++)
		if (cache[i].mask == mask && cache[i].x0 == x0 && cache[i].y0 == y0 && cache[i].w == w && cache[i].h == h) return &cache[i];
	struct spans *sp = &cache[next];
	next = (next + 1) % 4;
	free(sp->lo);
	free(sp->hi);
	memset(sp, 0, sizeof *sp);
	sp->lo = malloc((size_t)h * sizeof *sp->lo);
	sp->hi = malloc((size_t)h * sizeof *sp->hi);
	if (!sp->lo || !sp->hi) {
		free(sp->lo);
		free(sp->hi);
		memset(sp, 0, sizeof *sp);
		return NULL;
	}
	for (int y = 0; y < h; y++) {
		const uint32_t *row = mask->px + (size_t)(y0 + y) * mask->w + x0;
		int lo = 0, hi = w;
		while (lo < hi && (row[lo] >> 24) < 128) lo++;
		while (hi > lo && (row[hi - 1] >> 24) < 128) hi--;
		sp->lo[y] = (int16_t)lo;
		sp->hi[y] = (int16_t)hi;
	}
	sp->mask = mask;
	sp->x0 = x0;
	sp->y0 = y0;
	sp->w = w;
	sp->h = h;
	return sp;
}

/* The panel colour in the window (wx, wy, ww, wh): within the cart's mask where it has one. */
static void window_fill(int wx, int wy, int ww, int wh, pp_px c, int op)
{
	const struct spans *sp = g_spans;
	if (!sp || sp->w != ww || sp->h != wh) {
		put_fill(wx, wy, ww, wh, c, op);
		return;
	}
	for (int y = 0; y < wh; y++)
		if (sp->hi[y] > sp->lo[y]) put_fill(wx + sp->lo[y], wy + y, sp->hi[y] - sp->lo[y], 1, c, op);
}

static const struct pp_img *pack_pic(const char *fmt, const char *key, const char *size, uint64_t *ready)
{
	char name[64];
	int in;
	if (!key || !key[0]) return NULL;
	if (size) snprintf(name, sizeof name, fmt, key, size);
	else snprintf(name, sizeof name, fmt, key);
	const struct pp_img *p = cr_picture(name, &in, ready);
	if (!in) g_pending = 1;
	return in == 1 ? p : NULL;
}

/* How far a picture that came in at ready has faded in, 0..256 (0 ready: in before, whole). */
static int fade(uint64_t ready, int ms)
{
	if (!ready || ms <= 0 || g_frame_ms >= ready + (uint64_t)ms) return 256;
	g_fading = 1;
	if (g_frame_ms <= ready) return 0; /* came in on the loader's thread after this frame's time was taken */
	return (int)((g_frame_ms - ready) * 256 / (uint64_t)ms);
}

/* ---- one cart ---- */

struct cart {
	const struct shf_entry *e;
	int framed, z, w, h;        /* size z (0 selected, 1 side): the cart's box */
	int win_w, win_h, win_x, win_y; /* the window, from the cart's top left */
	const struct pp_cover *cover; /* NULL: none (a folder) */
	const char *name;
	size_t shown;
	int is_dir;
};

/* Item i's cart at size z: its entry's frame, else its window and border; a natural cover's own width once in. */
static void cart_of(const struct shelf_view *v, int i, int z, struct cart *c)
{
	memset(c, 0, sizeof *c);
	c->name = v->name(v->u, i, &c->shown, &c->is_dir);
	c->e = shf_entry(v->sv, c->is_dir ? SHF_FOLDER_KEY : v->sys);
	c->z = z;
	if (!c->e) return;
	const int32_t *x = c->e->e;
	c->framed = c->e->frame_key[0] != 0;
	c->win_w = x[SHF_E_WIN_W + z];
	c->win_h = x[SHF_E_WIN_H + z];
	c->cover = c->is_dir ? NULL : pp_covers_get(i);
	if (!c->framed && x[SHF_E_FIT] == SHF_FIT_NATURAL) {
		/* Its own width once in; until then the system's shape, else square. */
		if (c->cover && c->cover->state == PP_COVER_READY) c->win_w = z ? c->cover->side.w : c->cover->sel.w;
		else if (x[SHF_E_SHAPE_W]) c->win_w = c->win_h * x[SHF_E_SHAPE_W] / x[SHF_E_SHAPE_H];
		else c->win_w = c->win_h;
	}
	if (c->framed) {
		c->w = x[SHF_E_FRAME_W + z];
		c->h = x[SHF_E_FRAME_H + z];
		c->win_x = x[SHF_E_COVER_X + z];
		c->win_y = x[SHF_E_COVER_Y + z];
	} else {
		const int b = v->sv->v[SHF_BORDER];
		c->w = c->win_w + 2 * b;
		c->h = c->win_h + 2 * b;
		c->win_x = c->win_y = b;
	}
}

/* A label picture's average colour (opaque over the panel), kept for the last few pictures asked. */
static pp_px label_average(const struct pp_img *p)
{
	static struct { const struct pp_img *p; pp_px c; } seen[8];
	static int next;
	for (int i = 0; i < 8; i++)
		if (seen[i].p == p) return seen[i].c;
	uint64_t r = 0, g = 0, b = 0, n = (uint64_t)p->w * (uint64_t)p->h;
	for (uint64_t i = 0; i < n; i++) {
		const uint32_t c = p->px[i], a = c >> 24, q = 255 - a;
		r += ((c >> 16) & 255) + ((ROLE.panel >> 16) & 255) * q / 255;
		g += ((c >> 8) & 255) + ((ROLE.panel >> 8) & 255) * q / 255;
		b += (c & 255) + (ROLE.panel & 255) * q / 255;
	}
	pp_px avg = n ? (pp_px)((r / n) << 16 | (g / n) << 8 | (b / n)) : ROLE.panel;
	seen[next].p = p;
	seen[next].c = avg;
	next = (next + 1) % 8;
	return avg;
}

/* The default label in the window (wx, wy, ww, wh): the theme's label picture, else the panel colour; on it the game's
 * name (shelf.label.name), and the system's short name above it where there is room (a folder: its name only). */
static void draw_label(const struct shf_values *sv, const struct shf_entry *e, int z, const char *sys, const char *name,
                       size_t shown, int is_dir, int wx, int wy, int ww, int wh, int op)
{
	const struct pp_img *lab = e && !is_dir ? pack_pic(THM_ITEM_LABEL, e->label_key, z ? SHF_SIZE_SIDE : SHF_SIZE_SEL, NULL) : NULL;
	if (lab && lab->w == ww && lab->h == wh) put_img(lab, wx, wy, op);
	else window_fill(wx, wy, ww, wh, ROLE.panel, op);
	const struct pp_font *f = &pp_font_body;
	const int cols = (ww - 2 * LABEL_PAD) / f->w, room = (wh - 2 * LABEL_PAD) / f->h;
	if (cols < 1 || room < 1 || g_no_text) return;
	/* On the theme's label picture: the text role or the background role, whichever reads better on its average
	 * colour; on the panel colour, text and text_dim. The text fades with the cart, towards what is under it. */
	pp_px under = ROLE.panel, fg = ROLE.text, fg_dim = ROLE.text_dim;
	if (lab && lab->w == ww && lab->h == wh) {
		under = label_average(lab);
		fg = pp_contrast(ROLE.background, under) > pp_contrast(ROLE.text, under) ? ROLE.background : ROLE.text;
		fg_dim = pp_mix(fg, under, 300);
	}
	const int mix = 1000 - op * 1000 / 256;
	const pp_px text = op >= 255 ? fg : pp_mix(fg, under, mix);
	const pp_px dim = op >= 255 ? fg_dim : pp_mix(fg_dim, under, mix);
	const char *line_at[LABEL_LINES];
	size_t line_len[LABEL_LINES];
	int lines = 0;
	if (is_dir || sv->v[SHF_LABEL_NAME]) {
		const char *s = name;
		size_t left = shown;
		const int max = room < LABEL_LINES ? room : LABEL_LINES;
		while (left && lines < max) {
			size_t next = left, n = pp_utf8_cols(s, left) <= (size_t)cols ? left : pp_text_break(s, left, (size_t)cols, &next);
			if (!n || lines == max - 1) { /* the last line: the rest, cut with "..." */
				n = left;
				next = left;
			}
			line_at[lines] = s;
			line_len[lines++] = n;
			s += next;
			left -= next;
		}
	}
	const int with_sys = !is_dir && sys && (lines == 0 || lines + 1 <= room);
	const int total = lines + (with_sys ? 1 : 0);
	int y = wy + (wh - total * f->h) / 2;
	if (with_sys) {
		const int n = (int)pp_text_cols(sys) < cols ? (int)pp_text_cols(sys) : cols;
		pp_text_fit(f, wx + (ww - n * f->w) / 2, y, cols, sys, strlen(sys), dim);
		y += f->h;
	}
	for (int k = 0; k < lines; k++, y += f->h) {
		int n = (int)pp_utf8_cols(line_at[k], line_len[k]);
		if (n > cols) n = cols;
		pp_text_fit(f, wx + (ww - n * f->w) / 2, y, cols, line_at[k], line_len[k], text);
	}
}

/* A cover in its window: fill and natural exactly; fit centred over the panel colour. */
static void draw_cover_in(const struct pp_img *img, int fit, int wx, int wy, int ww, int wh, int op)
{
	if (fit == SHF_FIT_FIT || img->w != ww || img->h != wh) {
		window_fill(wx, wy, ww, wh, ROLE.panel, op); /* within the mask's runs where the frame has one */
		put_img(img, wx + (ww - img->w) / 2, wy + (wh - img->h) / 2, op);
		return;
	}
	put_img(img, wx, wy, op);
}

/* A clip's frame fitted in the window over the panel colour. */
static void draw_clip(const struct pp_image *img, int wx, int wy, int ww, int wh)
{
	window_fill(wx, wy, ww, wh, ROLE.panel, 256);
	if (!img || img->w > ww || img->h > wh) return;
	const int x0 = wx + (ww - img->w) / 2, y0 = wy + (wh - img->h) / 2;
	const struct spans *sp = g_spans && g_spans->w == ww && g_spans->h == wh ? g_spans : NULL;
	for (int y = 0; y < img->h; y++) {
		/* The row's part inside the mask's run (in the window's columns), else all of it. */
		int a = 0, b = img->w;
		if (sp) {
			const int wy_row = y0 + y - wy, lo = sp->lo[wy_row] - (x0 - wx), hi = sp->hi[wy_row] - (x0 - wx);
			if (lo > a) a = lo;
			if (hi < b) b = hi;
		}
		const pp_px *s = img->px + (size_t)y * img->w;
		pp_px *d = pp_frame + (size_t)(y0 + y) * pp_screen.w + x0;
		for (int x = a; x < b; x++) d[x] = s[x] & 0xFFFFFFu;
	}
}

/* The cart's mask runs at size z (NULL without a mask, or while it is not in). */
static const struct spans *cart_spans(const struct shf_entry *e, int z)
{
	if (!e || !(e->e[SHF_E_FLAGS] & SHF_MASK)) return NULL;
	const struct pp_img *m = pack_pic(THM_ITEM_MASK, e->frame_key, z ? SHF_SIZE_SIDE : SHF_SIZE_SEL, NULL);
	return spans_of(m, e->e[SHF_E_COVER_X + z], e->e[SHF_E_COVER_Y + z], e->e[SHF_E_WIN_W + z], e->e[SHF_E_WIN_H + z]);
}

static void draw_cart(const struct shelf_view *v, const struct cart *c, int x, int y, int op, int clip)
{
	if (!c->e || op <= 0) return;
	const struct shf_values *sv = v->sv;
	const int z = c->z, wx = x + c->win_x, wy = y + c->win_y;
	uint64_t fr = 0;
	if (c->framed) {
		const struct pp_img *f = pack_pic(THM_ITEM_FRAME, c->e->frame_key, z ? SHF_SIZE_SIDE : SHF_SIZE_SEL, &fr);
		if (f) pp_img_over(f, x, y, op * fade(fr, v->fade_in_ms) / 256);
	} else if (sv->v[SHF_BORDER]) {
		const int b = sv->v[SHF_BORDER];
		put_fill(x, y, c->w, b, ROLE.border, op);
		put_fill(x, y + c->h - b, c->w, b, ROLE.border, op);
		put_fill(x, y + b, b, c->h - 2 * b, ROLE.border, op);
		put_fill(x + c->w - b, y + b, b, c->h - 2 * b, ROLE.border, op);
	}
	g_spans = c->framed ? cart_spans(c->e, z) : NULL;
	if (clip) {
		draw_clip(pp_media_current(), wx, wy, c->win_w, c->win_h);
	} else {
		const struct pp_cover *cv = c->cover;
		const int ready = cv && cv->state == PP_COVER_READY;
		const int f = ready ? fade(cv->ready_ms, v->fade_in_ms) : 0;
		if (f < 256) draw_label(sv, c->e, z, v->sys, c->name, c->shown, c->is_dir, wx, wy, c->win_w, c->win_h, op);
		if (ready) draw_cover_in(z ? &cv->side : &cv->sel, c->e->e[SHF_E_FIT], wx, wy, c->win_w, c->win_h, op * f / 256);
	}
	g_spans = NULL;
	if (c->framed && (c->e->e[SHF_E_FLAGS] & SHF_OVERLAY)) { /* over the cover and the clip: a window's rim, a shine */
		const struct pp_img *o = pack_pic(THM_ITEM_OVERLAY, c->e->frame_key, z ? SHF_SIZE_SIDE : SHF_SIZE_SEL, &fr);
		if (o) pp_img_over(o, x, y, op * fade(fr, v->fade_in_ms) / 256);
	}
}

/* ---- the row ---- */

#define REACH 24 /* items each side looked at, at most */
#define LAYOUT_FAR (1 << 20) /* an item not laid out: off the screen in any layout near it */

/* The tallest selected cart of the view's entries: the floor the carts stand on is the same for the whole row. */
static int tallest(const struct shelf_view *v)
{
	int t = 1;
	const char *keys[2] = { v->sys, SHF_FOLDER_KEY };
	for (int k = 0; k < 2; k++) {
		const struct shf_entry *e = shf_entry(v->sv, keys[k]);
		if (!e) continue;
		int h = e->frame_key[0] ? e->e[SHF_E_FRAME_H] : e->e[SHF_E_WIN_H] + 2 * v->sv->v[SHF_BORDER];
		if (h > t) t = h;
	}
	return t;
}

static void geo(const struct shelf_view *v, struct shf_geo *g)
{
	shf_place(v->sv, pp_screen.w, pp_screen.h, v->top, v->bottom, pp_font_body.h, tallest(v), g);
}

/* The centres of the items around s when s is selected: cx[REACH + k] for item s + k. */
static void layout(const struct shelf_view *v, int s, int *cx, int *w0, int *w1)
{
	const int gap = v->sv->v[SHF_GAP], W = pp_screen.w;
	struct cart c;
	for (int k = -REACH; k <= REACH; k++) {
		w0[REACH + k] = w1[REACH + k] = 0;
		cx[REACH + k] = k < 0 ? -LAYOUT_FAR : LAYOUT_FAR;
	}
	for (int k = -1; k <= 1; k++) { /* the neighbours can be the selected one in the other layout */
		if (s + k < 0 || s + k >= v->n) continue;
		cart_of(v, s + k, 0, &c);
		w0[REACH + k] = c.w;
	}
	cx[REACH] = W / 2;
	if (s >= 0 && s < v->n) {
		cart_of(v, s, 1, &c);
		w1[REACH] = c.w;
	}
	/* Outwards each way while on the screen, and two items past its edge (a move brings one in): the items further
	 * out are not looked at, so their covers are not asked for. */
	for (int sgn = -1; sgn <= 1; sgn += 2) {
		int past = 0;
		for (int d = 1; d <= REACH && past < 3; d++) {
			const int k = d * sgn, i = s + k;
			if (i < 0 || i >= v->n) break;
			cart_of(v, i, 1, &c);
			w1[REACH + k] = c.w;
			const int prev = d == 1 ? w0[REACH] : w1[REACH + k - sgn];
			if (sgn > 0) cx[REACH + k] = cx[REACH + k - 1] + prev / 2 + gap + (c.w + 1) / 2;
			else cx[REACH + k] = cx[REACH + k + 1] - (prev + 1) / 2 - gap - c.w / 2;
			if (sgn > 0 ? cx[REACH + k] - c.w / 2 > W : cx[REACH + k] + c.w / 2 < 0) past++;
		}
	}
}

/* The row's position now: sel, or between two items during a move. */
static float position(const struct shelf_view *v)
{
	if (!g_mv.active) return (float)v->sel;
	const int ms = v->move_ms;
	float t = ms > 0 ? (float)(ms_now() - g_mv.t0) / (float)ms : 1;
#ifdef PP_HOST
	const char *freeze = getenv("PP_ABN_FREEZE");
	if (freeze) t = (float)atof(freeze);
#endif
	if (t >= 1 && !(0
#ifdef PP_HOST
	                || getenv("PP_ABN_FREEZE")
#endif
	                    )) {
		g_mv.active = 0;
		return (float)v->sel;
	}
	return (float)v->sel - g_mv.start * (1 - move_ease(v, t));
}

void shelf_move(const struct shelf_view *v, int from, int wrapped)
{
	g_stale = 1;
	if (wrapped || v->move_ms <= 0 || from == v->sel) {
		g_mv.active = 0;
		return;
	}
	float left = 0;
	if (g_mv.active) left = (float)from - position(v) ; /* where the row still is, short of from */
	float start = (float)(v->sel - from) + left;
	const float pile = (float)(v->move_pile > 0 ? v->move_pile : 1);
	if (start > pile) start = pile;
	if (start < -pile) start = -pile;
	g_mv.start = start;
	g_mv.t0 = ms_now();
	g_mv.active = 1;
	g_mv.moves++;
}

int shelf_moves(void)
{
	int n = g_mv.moves;
	g_mv.moves = 0;
	return n;
}

void shelf_reset(void)
{
	g_stale = 1;
	g_mv.active = 0;
	g_mo.on = 0;
	g_mo.ret = 0;
}

int shelf_pictures_in(void) { return !g_pending && !g_stale; }

int shelf_animating(void) { return g_mv.active || g_fading || g_mo.ret == 2; }

/* Where the selected cart is at rest. */
static void rest_cart(const struct shelf_view *v, struct cart *c, int *x, int *y)
{
	struct shf_geo g;
	geo(v, &g);
	cart_of(v, v->sel, 0, c);
	*x = pp_screen.w / 2 - c->w / 2;
	*y = g.cart_y + tallest(v) - c->h;
}

int shelf_window(const struct shelf_view *v, int *x, int *y, int *w, int *h)
{
	if (!v->sv || v->n <= 0) return -1;
	struct cart c;
	int cx, cy;
	rest_cart(v, &c, &cx, &cy);
	if (!c.e || c.is_dir) return -1;
	*x = cx + c.win_x;
	*y = cy + c.win_y;
	*w = c.win_w;
	*h = c.win_h;
	return 0;
}

/* The slot pictures of the view's system: its own, else the theme's. */
static void slot_pics(const struct shelf_view *v, const struct pp_img **back, const struct pp_img **front, const struct pp_img **plugged)
{
	const struct shf_entry *e = shf_entry(v->sv, v->sys);
	*back = *front = *plugged = NULL;
	if (e && (e->e[SHF_E_FLAGS] & SHF_SLOT_BACK)) *back = pack_pic(THM_ITEM_SLOT_KEY, e->slot_key, "back", NULL);
	else if (v->sv->v[SHF_SLOT] & SHF_SLOT_BACK) *back = pack_pic(THM_ITEM_SLOT, "back", NULL, NULL);
	if (e && (e->e[SHF_E_FLAGS] & SHF_SLOT_FRONT)) *front = pack_pic(THM_ITEM_SLOT_KEY, e->slot_key, "front", NULL);
	else if (v->sv->v[SHF_SLOT] & SHF_SLOT_FRONT) *front = pack_pic(THM_ITEM_SLOT, "front", NULL, NULL);
	if (v->sv->v[SHF_SLOT] & SHF_SLOT_PLUGGED) *plugged = pack_pic(THM_ITEM_SLOT, "plugged", NULL, NULL);
}

static int slot_x(const struct pp_img *p) { return (pp_screen.w - p->w) / 2; }
static void restore_outside(const pp_px *under, int x, int w, int top, int bottom, int y0, int y1);

/* The return motion's offset of the selected cart now (0 at rest), and its clip; 0 when none plays. */
static int return_offset(void)
{
	if (g_mo.ret != 2) return 0;
	float t = g_mo.ret_ms > 0 ? (float)(ms_now() - g_mo.ret_t0) / (float)g_mo.ret_ms : 1;
#ifdef PP_HOST
	const char *freeze = getenv("PP_EJECT_FREEZE");
	if (freeze) t = (float)atof(freeze);
#endif
	if (t >= 1) {
		g_mo.ret = 0;
		return 0;
	}
	const float e = shelf_ease(SHF_EASE_OUT, t);
	const int d = (int)((float)g_mo.distance * (1 - e) + 0.5f);
	return g_mo.dir == SHF_DIR_UP ? -d : d;
}

void shelf_draw(const struct shelf_view *v)
{
	g_frame_ms = ms_now();
	g_fading = 0;
	g_pending = 0;
	g_stale = 0;
	if (!v->sv || v->n <= 0) return;
	const struct shf_values *sv = v->sv;
	struct shf_geo g;
	geo(v, &g);
	const int floor = g.cart_y + tallest(v), W = pp_screen.w;
	const struct pp_img *back, *front, *plugged;
	slot_pics(v, &back, &front, &plugged);
	/* Armed: the cart is in the slot (the screen drawn while the game runs, and the menu's first frame after it). */
	{ /* the system's and the folders' pictures at both sizes, asked for at once: a move never waits for them */
		const char *keys[2] = { v->sys, SHF_FOLDER_KEY };
		for (int k = 0; k < 2; k++) {
			const struct shf_entry *e = shf_entry(sv, keys[k]);
			for (int z = 0; e && z < 2; z++) {
				pack_pic(THM_ITEM_FRAME, e->frame_key, z ? SHF_SIZE_SIDE : SHF_SIZE_SEL, NULL);
				pack_pic(THM_ITEM_LABEL, e->label_key, z ? SHF_SIZE_SIDE : SHF_SIZE_SEL, NULL);
				if (e->e[SHF_E_FLAGS] & SHF_OVERLAY) pack_pic(THM_ITEM_OVERLAY, e->frame_key, z ? SHF_SIZE_SIDE : SHF_SIZE_SEL, NULL);
				if (e->e[SHF_E_FLAGS] & SHF_MASK) pack_pic(THM_ITEM_MASK, e->frame_key, z ? SHF_SIZE_SIDE : SHF_SIZE_SEL, NULL);
			}
		}
	}
	const int ret_dy = g_mo.ret == 1 ? (g_mo.dir == SHF_DIR_UP ? -g_mo.distance : g_mo.distance) : return_offset();
	if (back) put_img(back, slot_x(back), g.slot_y, 256);
	if (sv->v[SHF_LEDGE] == SHF_LEDGE_LINE) pp_fill(0, g.ledge_y, W, SHF_LEDGE_PX, ROLE.panel);

	/* The row at its position p: between the layouts of a and a + 1. */
	const float p = position(v);
	int a = (int)p;
	if ((float)a > p) a--;
	const float f = p - (float)a;
	int cxa[2 * REACH + 1], w0a[2 * REACH + 1], w1a[2 * REACH + 1], cxb[2 * REACH + 1], w0b[2 * REACH + 1], w1b[2 * REACH + 1];
	layout(v, a, cxa, w0a, w1a);
	if (f > 0) layout(v, a + 1, cxb, w0b, w1b);
	const int side_op = op_of(sv->v[SHF_SIDE_OPACITY]);
	int sel_cx = W / 2, sel_w = 0;
	struct cart c;
	/* Two passes: the side sizes (from the outside in), then the larger ones. */
	for (int pass = 0; pass < 2; pass++) {
		for (int d = REACH; d >= 0; d--) {
			for (int sgn = -1; sgn <= 1; sgn += 2) {
				if (d == 0 && sgn > 0) continue;
				const int k = d * sgn, i = a + k;
				if (i < 0 || i >= v->n) continue;
				int cx = cxa[REACH + k];
				if (f > 0) {
					const int kb = k - 1;
					if (kb < -REACH || kb > REACH) continue;
					cx = (int)((float)cxa[REACH + k] * (1 - f) + (float)cxb[REACH + kb] * f + 0.5f);
				}
				/* How much of the selected size: 1 at a (1 - f), at a + 1 (f). */
				const float big = (k == 0 ? 1 - f : 0) + (k == 1 ? f : 0);
				if (cx > W + LAYOUT_FAR / 4 || cx < -LAYOUT_FAR / 4) continue; /* not laid out: far off the screen */
				if (pass == 0) {
					if (big >= 1) continue;
					cart_of(v, i, 1, &c);
					if (cx + c.w / 2 < 0 || cx - c.w / 2 > W) continue;
					g_no_text = big >= 0.5f;
					draw_cart(v, &c, cx - c.w / 2, floor - c.h, (int)((float)side_op * (1 - big) + 0.5f), 0);
					g_no_text = 0;
				} else {
					if (big <= 0) continue;
					cart_of(v, i, 0, &c);
					if (big >= 0.5f) {
						sel_cx = cx;
						sel_w = c.w;
					}
					if (i == v->sel && g_hide) continue; /* a launch's motion draws it */
					const int at_rest = i == v->sel && big >= 1 && !g_mv.active;
					const int clip = at_rest && !ret_dy && pp_media_playing() && !c.is_dir;
					if (i == v->sel && ret_dy) { /* the return motion: the cart shows only on the slot's side of its mouth */
						static pp_px *save;
						static size_t save_n;
						const size_t npx = (size_t)W * (size_t)pp_screen.h;
						if (save_n != npx) {
							free(save);
							save = malloc(npx * sizeof *save);
							save_n = save ? npx : 0;
						}
						if (save) memcpy(save, pp_frame, npx * sizeof *save);
						const int y = floor - c.h + ret_dy;
						draw_cart(v, &c, cx - c.w / 2, y, 256, 0);
						if (save) restore_outside(save, cx - c.w / 2, c.w, g_mo.clip_top, g_mo.clip_bottom, y, y + c.h);
						continue;
					}
					g_no_text = big < 0.5f;
					draw_cart(v, &c, cx - c.w / 2, floor - c.h, (int)(256 * big + 0.5f), clip);
					g_no_text = 0;
				}
			}
		}
	}
	if (front && !g_hide) put_img(front, slot_x(front), g.slot_y, 256);
	if (sv->v[SHF_MARKER] == SHF_MARKER_BAR && sel_w) pp_fill(sel_cx - sel_w / 4, g.ledge_y, sel_w / 2, SHF_LEDGE_PX, ROLE.accent);

	/* The name and the place. */
	const struct pp_font *fb = &pp_font_body;
	const int cols = (W - 2 * LABEL_PAD * 2) / fb->w;
	if (g.name_y >= 0) {
		size_t shown;
		int is_dir;
		const char *name = v->name(v->u, v->sel, &shown, &is_dir);
		int n = (int)pp_utf8_cols(name, shown);
		if (n > cols) n = cols;
		const int x = (W - n * fb->w) / 2;
		if (v->plain_bg) pp_marquee_text(x, g.name_y, cols, name, shown, ROLE.text, ROLE.background);
		else pp_text_fit(fb, x, g.name_y, cols, name, shown, ROLE.text);
	}
	if (g.place_y >= 0) {
		char place[32];
		snprintf(place, sizeof place, "%d/%d", v->sel + 1, v->n);
		pp_text(fb, (W - (int)strlen(place) * fb->w) / 2, g.place_y, place, ROLE.text_dim);
	}
}

/* ---- motions ---- */

int shelf_launch_kind(const struct shelf_view *v, int *ms)
{
	*ms = 0;
	if (!v->sv || v->n <= 0) return SHF_LAUNCH_FADE;
	size_t shown;
	int is_dir;
	v->name(v->u, v->sel, &shown, &is_dir);
	const struct shf_entry *e = shf_entry(v->sv, v->sys);
	const int kind = e ? e->e[SHF_E_LAUNCH] : v->sv->v[SHF_LAUNCH];
	*ms = v->sv->v[SHF_LAUNCH_MS];
	return is_dir ? SHF_LAUNCH_FADE : kind;
}

void shelf_motion_hide(int on) { g_hide = on; }

/* The motion's cart and slot from the view as it is now (the selected cart at rest). */
static void motion_from(const struct shelf_view *v, struct motion *m)
{
	struct cart c;
	int x, y;
	struct shf_geo g;
	geo(v, &g);
	rest_cart(v, &c, &x, &y);
	m->e = c.e;
	m->sv = v->sv;
	m->x = x;
	m->y = y;
	m->w = c.w;
	m->h = c.h;
	m->wx = x + c.win_x;
	m->wy = y + c.win_y;
	m->ww = c.win_w;
	m->wh = c.win_h;
	m->frame = c.framed ? pack_pic(THM_ITEM_FRAME, c.e->frame_key, SHF_SIZE_SEL, NULL) : NULL;
	m->overlay = c.framed && (c.e->e[SHF_E_FLAGS] & SHF_OVERLAY) ? pack_pic(THM_ITEM_OVERLAY, c.e->frame_key, SHF_SIZE_SEL, NULL) : NULL;
	m->cover = c.cover && c.cover->state == PP_COVER_READY ? &c.cover->sel : NULL;
	m->fit = c.e ? c.e->e[SHF_E_FIT] : SHF_FIT_FILL;
	m->border = c.framed ? 0 : v->sv->v[SHF_BORDER];
	snprintf(m->name, sizeof m->name, "%.*s", (int)c.shown, c.name);
	snprintf(m->sys, sizeof m->sys, "%s", v->sys);
	m->is_dir = c.is_dir;
	slot_pics(v, &m->back, &m->front, &m->plugged);
	m->slot_y = g.slot_y;
	m->slot_h = m->front ? m->front->h : m->back ? m->back->h : 0;
	m->dir = v->sv->v[SHF_LAUNCH_DIR];
	m->ease = v->sv->v[SHF_LAUNCH_EASE];
	/* Where the cart may show: above the slot strip's bottom (down) or below its top (up); without a slot, between
	 * the bars (it slides under the footer, or the title bar). */
	if (m->dir == SHF_DIR_DOWN) {
		m->clip_top = 0;
		m->clip_bottom = m->slot_h ? m->slot_y + m->slot_h : v->bottom;
	} else {
		m->clip_top = m->slot_h ? m->slot_y : v->top;
		m->clip_bottom = pp_screen.h;
	}
	int d = v->sv->v[SHF_LAUNCH_DISTANCE];
	if (d == SHF_AUTO) /* until its cover window is past the slot's mouth */
		d = m->dir == SHF_DIR_DOWN ? m->clip_bottom - m->wy : m->wy + m->wh - m->clip_top;
	m->distance = d > 0 ? d : 0;
}

void shelf_motion_begin(const struct shelf_view *v)
{
	g_mv.active = 0;
	motion_from(v, &g_mo);
	g_mo.kind = shelf_launch_kind(v, &g_mo.ms);
	g_mo.label_name = v->sv->v[SHF_LABEL_NAME];
	g_mo.on = 1;
}

/* The cart (frame, then its cover or default label) with its top left at (x, y). */
static void motion_cart(int x, int y)
{
	const struct motion *m = &g_mo;
	const int dx = x - m->x, dy = y - m->y;
	if (m->frame) pp_img_over(m->frame, x, y, 256);
	else if (m->border) {
		const int b = m->border;
		pp_fill(x, y, m->w, b, ROLE.border);
		pp_fill(x, y + m->h - b, m->w, b, ROLE.border);
		pp_fill(x, y + b, b, m->h - 2 * b, ROLE.border);
		pp_fill(x + m->w - b, y + b, b, m->h - 2 * b, ROLE.border);
	}
	g_spans = m->frame ? cart_spans(m->e, 0) : NULL;
	if (m->cover) draw_cover_in(m->cover, m->fit, m->wx + dx, m->wy + dy, m->ww, m->wh, 256);
	else draw_label(m->sv, m->e, 0, m->sys, m->name, strlen(m->name), m->is_dir, m->wx + dx, m->wy + dy, m->ww, m->wh, 256);
	g_spans = NULL;
	if (m->overlay) pp_img_over(m->overlay, x, y, 256);
}

/* Rows of the cart's columns outside [top, bottom) back from under: the cart goes into the slot, not over it. */
static void restore_outside(const pp_px *under, int x, int w, int top, int bottom, int y0, int y1)
{
	const int W = pp_screen.w, H = pp_screen.h;
	int x0 = x < 0 ? 0 : x, x1 = x + w > W ? W : x + w;
	if (x1 <= x0) return;
	for (int r = y0 < 0 ? 0 : y0; r < y1 && r < H; r++)
		if (r < top || r >= bottom) memcpy(pp_frame + (size_t)r * W + x0, under + (size_t)r * W + x0, (size_t)(x1 - x0) * sizeof *pp_frame);
}

/* A cover (or the panel colour) scaled to w x h at (x, y), nearest pixel. */
static void scaled(const struct pp_img *img, int x, int y, int w, int h)
{
	const int W = pp_screen.w, H = pp_screen.h;
	if (w <= 0 || h <= 0) return;
	for (int r = y < 0 ? 0 : y; r < y + h && r < H; r++) {
		pp_px *d = pp_frame + (size_t)r * W;
		if (!img || !img->px) {
			for (int c = x < 0 ? 0 : x; c < x + w && c < W; c++) d[c] = ROLE.panel;
			continue;
		}
		const uint32_t *s = img->px + (size_t)((int64_t)(r - y) * img->h / h) * img->w;
		for (int c = x < 0 ? 0 : x; c < x + w && c < W; c++) d[c] = s[(int64_t)(c - x) * img->w / w] & 0xFFFFFFu;
	}
}

void shelf_motion_draw(const pp_px *under, int elapsed)
{
	const struct motion *m = &g_mo;
	const size_t px = (size_t)pp_screen.w * (size_t)pp_screen.h;
	memcpy(pp_frame, under, px * sizeof *pp_frame);
	if (!m->on) return;
	float t = m->ms > 0 ? (float)elapsed / (float)m->ms : 1;
	if (t > 1) t = 1;
	if (t < 0) t = 0;
	const float e = shelf_ease(m->ease, t);
	if (m->kind == SHF_LAUNCH_ZOOM) {
		/* The screen under it dims as the cover grows from its window to fill the screen (its shape kept). */
		const unsigned k = (unsigned)((1 - e) * 256 + 0.5f);
		for (size_t i = 0; i < px; i++) {
			const pp_px c = pp_frame[i];
			pp_frame[i] = ((((c & 0xFF00FFu) * k) >> 8) & 0xFF00FFu) | ((((c & 0xFF00u) * k) >> 8) & 0xFF00u);
		}
		const struct pp_img *img = m->cover;
		const int sw = img ? img->w : m->ww, sh = img ? img->h : m->wh;
		int tw = pp_screen.w, th = (int)((int64_t)sh * tw / sw);
		if (th > pp_screen.h) {
			th = pp_screen.h;
			tw = (int)((int64_t)sw * th / sh);
		}
		const int x0 = m->wx + (m->ww - sw) / 2, y0 = m->wy + (m->wh - sh) / 2;
		const int x1 = (pp_screen.w - tw) / 2, y1 = (pp_screen.h - th) / 2;
		scaled(img, (int)(x0 + (x1 - x0) * e), (int)(y0 + (y1 - y0) * e), (int)(sw + (tw - sw) * e), (int)(sh + (th - sh) * e));
		return;
	}
	/* insert: the cart slides by the distance, into the slot; seated, the plugged picture shows. */
	const int d = (int)((float)m->distance * e + 0.5f);
	const int y = m->y + (m->dir == SHF_DIR_UP ? -d : d);
	if (t >= 1 && m->plugged) {
		put_img(m->plugged, slot_x(m->plugged), m->slot_y, 256);
		return;
	}
	motion_cart(m->x, y);
	restore_outside(under, m->x, m->w, m->clip_top, m->clip_bottom, y, y + m->h);
	if (m->front) put_img(m->front, slot_x(m->front), m->slot_y, 256);
}

void shelf_return_arm(const struct shelf_view *v)
{
	g_mo.ret = 0;
	if (!v->sv || v->n <= 0) return;
	const struct shf_entry *e = shf_entry(v->sv, v->sys);
	const int kind = e ? e->e[SHF_E_RETURN] : v->sv->v[SHF_RETURN];
	size_t shown;
	int is_dir;
	v->name(v->u, v->sel, &shown, &is_dir);
	if (kind != SHF_RETURN_EJECT || is_dir) return;
	struct motion m;
	memset(&m, 0, sizeof m);
	motion_from(v, &m);
	g_mo.distance = m.distance;
	g_mo.dir = m.dir;
	g_mo.clip_top = m.clip_top;
	g_mo.clip_bottom = m.clip_bottom;
	g_mo.ret_ms = v->sv->v[SHF_RETURN_MS];
	g_mo.ret = 1;
}

void shelf_return_end(void) { g_mo.ret = 0; }

void shelf_return_start(void)
{
	if (g_mo.ret != 1) return;
	g_mo.ret = 2;
	g_mo.ret_t0 = ms_now();
}

void shelf_draw_clip(const struct shelf_view *v)
{
	int x, y, w, h;
	if (shelf_window(v, &x, &y, &w, &h)) return;
	struct cart c;
	int cx, cy;
	rest_cart(v, &c, &cx, &cy);
	g_spans = c.framed ? cart_spans(c.e, 0) : NULL;
	draw_clip(pp_media_current(), x, y, w, h);
	g_spans = NULL;
	if (c.framed && (c.e->e[SHF_E_FLAGS] & SHF_OVERLAY)) { /* the overlay over the new frame too */
		const struct pp_img *o = pack_pic(THM_ITEM_OVERLAY, c.e->frame_key, SHF_SIZE_SEL, NULL);
		if (o) pp_img_over(o, cx, cy, 256);
	}
}
