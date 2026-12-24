/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the Shelf (shelf.h). */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "bands.h"
#include "carousel.h"
#include "covers.h"
#include "draw.h"
#include "flip.h"
#include "gfx.h"
#include "gfx_rows.h"
#include "ppc.h"
#include "shelf.h"
#include "shelfv.h"
#include "testlog.h"
#include "theme.h"
#include "themev2.h"
#include "ui_colours.h"

#define LABEL_PAD 6       /* text inside a default label */
#define LABEL_LINES 3     /* the game's name on at most this many lines */

/* A move: the row's position slides from sel - start to sel over ms (cr_move-like). */
static struct { int active; float start; uint64_t t0; int ms, moves; } g_mv;
static uint64_t g_frame_ms;   /* this frame's time, every fade from it */
static int g_fading;          /* a cover or a picture drawn this frame is still fading in */
static int g_hide;            /* shelf_motion_hide */
static int g_pending;         /* a picture this frame asked for is not in yet */
static int g_stale = 1;       /* no frame drawn since the view or the selection changed */
static int g_fl_more;         /* Flip: a face or a stack picture is still to be made, another frame is wanted */
static int g_no_text;         /* a cart crossing sizes, drawn at the size that is not the larger share: no text */
static int g_bare;            /* a cart drawn without its cover or default label (the opening zoom's bare cart) */
static int g_flat_whole;      /* a cover drawn whole, whatever its fade (the opening zoom's labelled cart) */
static int g_no_upright;      /* a cart drawn without its upright picture (Flip stands it on the turning cart) */

/* The opening zoom (shelf.open = zoom, ui.c): what shelf_draw leaves out while it runs, and how its covers fade. */
static struct {
	int hide;              /* SHELF_OPEN_HIDE_ALL, SHELF_OPEN_HIDE_SEL or SHELF_OPEN_SHOW */
	int opening;           /* the zoom runs: pack pictures drawn whole; the selected cart bare under a cover not in or
	                          fading in (never its default label while a cover may still come) */
	uint64_t label_t0;     /* the selected cover's fade while it runs: from here (0: from when it came in) */
	int label_ms;          /* over this (shelf_open_begin) */
	uint64_t whole_before; /* the side carts' screen (and their flat pictures) last made: side covers in by then whole */
	uint64_t handover;     /* the hand-over: pack pictures and the selected cover in by then whole; a side cover that
	                          came after the side carts' screen fades in from here (it showed its default label) */
} g_open;
static int g_sel_cart;        /* the cart being drawn is the selected one at rest */
/* What the last shelf_draw drew with (shelf_open_drawn): every pack picture it asked for in, the selected cover's state
 * (covers.h PP_COVER_*; PP_COVER_WAIT when it drew no selected cart, as shelf_open_probe says). */
static struct { int pictures_in, sel_state; } g_drawn;

/* The cart a motion moves: where it is at rest and what it is made of. */
static struct motion {
	int on, kind, ms, ease, dir, distance;
	int x, y, w, h;           /* the cart at rest (frame, or window and border) */
	int wx, wy, ww, wh;       /* its cover window on screen */
	const struct shf_entry *e;
	const struct shf_values *sv;
	const struct pp_img *frame, *label, *cover, *overlay, *upright;
	struct pp_img face;       /* Flip: the middle cart's face as drawn (a copy), or empty */
	const struct pp_img *back, *front, *plugged;
	int slot_y, slot_h, fit, anchor, border;
	char name[256], sys[32];
	int is_dir, label_name;
	int clip_top, clip_bottom; /* rows of the screen the cart may show in */
	int px, py, pw, ph;       /* what the last motion frame drew of the cart (first: the cart at rest) */
	int dx0, dy0, dx1, dy1;   /* the part of the screen the last motion frame changed */
	pp_px *sprite;            /* zoom: the cart as the screen at rest shows it (w x h), and where it is the cart's */
	uint8_t *sprite_in;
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
		pp_row_opaque(pp_frame + (size_t)r * W + x0, img->px + (size_t)(r - y) * img->w + (x0 - x), x1 - x0);
	}
}

static void put_fill(int x, int y, int w, int h, pp_px c, int op)
{
	if (op >= 255) pp_fill(x, y, w, h, c);
	else if (op > 0) pp_shade(x, y, w, h, c, op);
}

/* A cover window's shape as one run a row: a frame's mask (the shape's first and last pixel at least half shown) and
 * rounded corners (the pixels whose centre is inside, ppc.h ppc_round_run), both where both are given: what the panel
 * colour of a default label or behind a fitted cover is cut to, without a test per pixel. Kept for the last few
 * windows. */
#define SPANS_KEPT 8
struct spans { const struct pp_img *mask; int x0, y0, w, h, radius; int16_t *lo, *hi; };
static const struct spans *g_spans; /* the cart being drawn's, or NULL */

static const struct spans *spans_of(const struct pp_img *mask, int x0, int y0, int w, int h, int radius)
{
	static struct spans cache[SPANS_KEPT];
	static int next;
	if (w < 1 || h < 1 || (!mask && radius <= 0)) return NULL;
	if (mask && (x0 < 0 || y0 < 0 || x0 + w > mask->w || y0 + h > mask->h)) return NULL;
	for (int i = 0; i < SPANS_KEPT; i++)
		if (cache[i].lo && cache[i].mask == mask && cache[i].x0 == x0 && cache[i].y0 == y0 && cache[i].w == w && cache[i].h == h &&
		    cache[i].radius == radius)
			return &cache[i];
	struct spans *sp = &cache[next];
	next = (next + 1) % SPANS_KEPT;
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
		int lo = 0, hi = w;
		if (radius > 0) ppc_round_run(radius, w, h, y, &lo, &hi);
		if (mask) {
			const uint32_t *row = mask->px + (size_t)(y0 + y) * mask->w + x0;
			while (lo < hi && (row[lo] >> 24) < 128) lo++;
			while (hi > lo && (row[hi - 1] >> 24) < 128) hi--;
		}
		sp->lo[y] = (int16_t)lo;
		sp->hi[y] = (int16_t)(hi > lo ? hi : lo);
	}
	sp->mask = mask;
	sp->x0 = x0;
	sp->y0 = y0;
	sp->w = w;
	sp->h = h;
	sp->radius = radius;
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

/* An entry's frame in one of its colours (shelfv.h shf_colour_of). */
static const struct pp_img *frame_pic(const struct shf_entry *e, int colour, const char *size, uint64_t *ready)
{
	char name[64];
	int in;
	if (!e->frame_key[0]) return NULL;
	shf_frame_item(e, colour, size, name, sizeof name);
	const struct pp_img *p = cr_picture(name, &in, ready);
	if (!in) g_pending = 1;
	return in == 1 ? p : NULL;
}

static const struct pp_img *upright_pic(const struct shf_entry *e, const char *size, uint64_t *ready)
{
	return e->e[SHF_E_FLAGS] & SHF_UPRIGHT ? pack_pic(THM_ITEM_UPRIGHT, e->frame_key, size, ready) : NULL;
}

/* How far something that came in at ready has faded in over ms, 0..256 (0 ready: in before, whole). */
static int fade_from(uint64_t ready, int ms)
{
	if (!ready || ms <= 0 || g_frame_ms >= ready + (uint64_t)ms) return 256;
	g_fading = 1;
	if (g_frame_ms <= ready) return 0; /* came in on the loader's thread after this frame's time was taken */
	return (int)((g_frame_ms - ready) * 256 / (uint64_t)ms);
}

/* A pack picture's fade: whole while the opening zoom runs and when in by its hand-over. */
static int fade(uint64_t ready, int ms) { return ready <= g_open.handover ? 256 : fade_from(ready, ms); }
static int pic_fade(uint64_t ready, int ms) { return g_open.opening ? 256 : fade(ready, ms); }

/* A cover's fade (ready: covers.h). The opening zoom's selected cover by the zoom's own timing (shelf_open_label),
 * whole once in by the hand-over; the side covers whole when in by the side carts' screen's last making, and one that
 * came between that and the hand-over from the hand-over (it showed its default label until then). */
static int cover_fade(const struct pp_cover *cv, int ms)
{
	uint64_t r = cv->ready_ms;
	if (!r) return 256;
	if (g_sel_cart && g_open.opening) return fade_from(g_open.label_t0 ? g_open.label_t0 : r, g_open.label_ms);
	if (g_sel_cart && r <= g_open.handover) return 256;
	if (r <= g_open.whole_before) return 256;
	if (r <= g_open.handover) r = g_open.handover;
	return fade_from(r, ms);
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
	int colour;                   /* its frame's (shelfv.h shf_colour_of) */
};

/* A w:h shape as large as fits the box bw x bh. */
static void shape_in(int sw, int sh, int bw, int bh, int *w, int *h)
{
	*w = bw;
	*h = bh;
	if ((int64_t)bw * sh > (int64_t)bh * sw) *w = (int)((int64_t)bh * sw / sh);
	else *h = (int)((int64_t)bw * sh / sw);
	if (*w < 1) *w = 1;
	if (*h < 1) *h = 1;
}

/* Item i's cart at size z: its entry's frame, else its window and border; a natural cover's own size once in. */
static void cart_of(const struct shelf_view *v, int i, int z, struct cart *c)
{
	memset(c, 0, sizeof *c);
	c->name = v->name(v->u, i, &c->shown, &c->is_dir);
	c->e = shf_entry(v->sv, c->is_dir ? SHF_FOLDER_KEY : v->sys);
	c->z = z;
	if (!c->e) return;
	const int32_t *x = c->e->e;
	c->framed = c->e->frame_key[0] != 0;
	c->colour = shf_colour_of(c->e, c->name, c->shown);
	c->win_w = x[SHF_E_WIN_W + z];
	c->win_h = x[SHF_E_WIN_H + z];
	c->cover = c->is_dir ? NULL : pp_covers_get(i);
	if (!c->framed && x[SHF_E_FIT] == SHF_FIT_NATURAL) {
		/* Its own size once in; until then the default label's shape, else the system's, else square, in the box. */
		const struct pp_img *lab;
		if (c->cover && c->cover->state == PP_COVER_READY && !g_bare) {
			const struct pp_img *p = z ? &c->cover->side : &c->cover->sel;
			c->win_w = p->w;
			c->win_h = p->h;
		} else if (!c->is_dir && (lab = pack_pic(THM_ITEM_LABEL, c->e->label_key, z ? SHF_SIZE_SIDE : SHF_SIZE_SEL, NULL)) &&
		           lab->w <= c->win_w && lab->h <= c->win_h) {
			c->win_w = lab->w;
			c->win_h = lab->h;
		} else if (x[SHF_E_SHAPE_W]) {
			shape_in(x[SHF_E_SHAPE_W], x[SHF_E_SHAPE_H], c->win_w, c->win_h, &c->win_w, &c->win_h);
		} else {
			shape_in(1, 1, c->win_w, c->win_h, &c->win_w, &c->win_h);
		}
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

/* A colour role named by frame.<SYS>.label.text (shelfv.h SHF_ROLE_*). */
static pp_px role_of(int n)
{
	switch (n) {
	case SHF_ROLE_TEXT_DIM: return ROLE.text_dim;
	case SHF_ROLE_BACKGROUND: return ROLE.background;
	case SHF_ROLE_PANEL: return ROLE.panel;
	case SHF_ROLE_ACCENT: return ROLE.accent;
	case SHF_ROLE_SELECTED_TEXT: return ROLE.selected_text;
	default: return ROLE.text;
	}
}

/* Where a picture smaller than its window goes: centred across, at the top (anchor top) or centred down. */
static void place_in(const struct pp_img *img, int anchor, int wx, int wy, int ww, int wh, int *x, int *y)
{
	*x = wx + (ww - img->w) / 2;
	*y = anchor == SHF_ANCHOR_TOP ? wy : wy + (wh - img->h) / 2;
}

static void label_text(const struct shf_values *sv, const struct shf_entry *e, const char *sys, const char *name, size_t shown,
                       int is_dir, const struct pp_img *lab, int wx, int wy, int ww, int wh, int op);

/* The default label's picture (the theme's label picture, NULL: none or larger than the window) and its text area in
 * the window (wx, wy, ww, wh): the picture's area (frame.<SYS>.label.area) on it, else the whole window. */
static const struct pp_img *label_area(const struct shf_entry *e, int z, int is_dir, int *wx, int *wy, int *ww, int *wh)
{
	const struct pp_img *lab = e && !is_dir ? pack_pic(THM_ITEM_LABEL, e->label_key, z ? SHF_SIZE_SIDE : SHF_SIZE_SEL, NULL) : NULL;
	if (lab && (lab->w > *ww || lab->h > *wh)) lab = NULL;
	if (!lab) return NULL;
	int lx, ly;
	place_in(lab, e->e[SHF_E_ANCHOR], *wx, *wy, *ww, *wh, &lx, &ly);
	*wx = lx, *wy = ly, *ww = lab->w, *wh = lab->h;
	if (e->e[SHF_E_LABEL_AREA_W + z] > 0) {
		*wx += e->e[SHF_E_LABEL_AREA_X + z];
		*wy += e->e[SHF_E_LABEL_AREA_Y + z];
		*ww = e->e[SHF_E_LABEL_AREA_W + z];
		*wh = e->e[SHF_E_LABEL_AREA_H + z];
	}
	return lab;
}

/* The default label in the window (wx, wy, ww, wh): the theme's label picture (filling the window, or at its own shape
 * inside it), else the panel colour; on it the game's name (shelf.label.name), and the system's short name above it
 * where there is room (a folder: its name only), in the label's text area, colour and alignment (frame.<SYS>.label.*). */
static void draw_label(const struct shf_values *sv, const struct shf_entry *e, int z, const char *sys, const char *name,
                       size_t shown, int is_dir, int wx, int wy, int ww, int wh, int op)
{
	int ax = wx, ay = wy, aw = ww, ah = wh;
	const struct pp_img *lab = label_area(e, z, is_dir, &ax, &ay, &aw, &ah);
	if (lab) { /* the text goes on the picture, in its area */
		int lx, ly;
		place_in(lab, e->e[SHF_E_ANCHOR], wx, wy, ww, wh, &lx, &ly);
		put_img(lab, lx, ly, op);
	} else {
		window_fill(wx, wy, ww, wh, ROLE.panel, op);
	}
	label_text(sv, e, sys, name, shown, is_dir, lab, ax, ay, aw, ah, op);
}

/* The default label's text in its area (wx, wy, ww, wh), over the label picture lab (NULL: the panel colour). */
static void label_text(const struct shf_values *sv, const struct shf_entry *e, const char *sys, const char *name, size_t shown,
                       int is_dir, const struct pp_img *lab, int wx, int wy, int ww, int wh, int op)
{
	const struct pp_font *f = &pp_font_body;
	const int cols = (ww - 2 * LABEL_PAD) / f->w, room = (wh - 2 * LABEL_PAD) / f->h;
	if (cols < 1 || room < 1 || g_no_text) return;
	/* On the theme's label picture: the text role or the background role, whichever reads better on its average
	 * colour; on the panel colour, text and text_dim; frame.<SYS>.label.text instead where given. The text fades with
	 * the cart, towards what is under it. */
	pp_px under = ROLE.panel, fg = ROLE.text, fg_dim = ROLE.text_dim;
	if (lab) {
		under = label_average(lab);
		fg = pp_contrast(ROLE.background, under) > pp_contrast(ROLE.text, under) ? ROLE.background : ROLE.text;
		fg_dim = pp_mix(fg, under, 300);
	}
	const int32_t tv = e ? e->e[SHF_E_LABEL_TEXT] : 0;
	if (tv) {
		fg = (tv & ~0xFFFFFF) == SHF_TEXT_RGB ? (pp_px)(tv & 0xFFFFFF) : role_of(tv & 0xFFFFFF);
		fg_dim = pp_mix(fg, under, 300);
	}
	const int left = e && e->e[SHF_E_LABEL_ALIGN] == SHF_ALIGN_LEFT;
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
		pp_text_fit(f, left ? wx + LABEL_PAD : wx + (ww - n * f->w) / 2, y, cols, sys, strlen(sys), dim);
		y += f->h;
	}
	for (int k = 0; k < lines; k++, y += f->h) {
		int n = (int)pp_utf8_cols(line_at[k], line_len[k]);
		if (n > cols) n = cols;
		pp_text_fit(f, left ? wx + LABEL_PAD : wx + (ww - n * f->w) / 2, y, cols, line_at[k], line_len[k], text);
	}
}

/* A cover in its window: fill and natural exactly; fit centred over the panel colour; contain placed by the anchor,
 * what is under it showing round it. */
static void draw_cover_in(const struct pp_img *img, int fit, int anchor, int wx, int wy, int ww, int wh, int op)
{
	if (fit == SHF_FIT_CONTAIN && img->w <= ww && img->h <= wh) {
		int x, y;
		place_in(img, anchor, wx, wy, ww, wh, &x, &y);
		put_img(img, x, y, op);
		return;
	}
	if (fit == SHF_FIT_FIT || img->w != ww || img->h != wh) {
		window_fill(wx, wy, ww, wh, ROLE.panel, op); /* within the mask's runs where the frame has one */
		put_img(img, wx + (ww - img->w) / 2, wy + (wh - img->h) / 2, op);
		return;
	}
	put_img(img, wx, wy, op);
}

/* The runs of a cart's window ww x wh at size z: its frame's mask (framed) and its corners' radius (NULL with neither,
 * or while a mask is not in). */
static const struct spans *cart_spans(const struct shf_entry *e, int z, int framed, int ww, int wh)
{
	if (!e) return NULL;
	const int radius = e->e[SHF_E_RADIUS + z];
	if (framed && (e->e[SHF_E_FLAGS] & SHF_MASK)) {
		const struct pp_img *m = pack_pic(THM_ITEM_MASK, e->frame_key, z ? SHF_SIZE_SIDE : SHF_SIZE_SEL, NULL);
		return m ? spans_of(m, e->e[SHF_E_COVER_X + z], e->e[SHF_E_COVER_Y + z], ww, wh, radius) : NULL;
	}
	return spans_of(NULL, 0, 0, ww, wh, radius);
}

/* A cart's layers (frame, cover or default label, overlay, upright picture), each at opacity op. */
static void draw_layers(const struct shelf_view *v, const struct cart *c, int x, int y, int op)
{
	const struct shf_values *sv = v->sv;
	const int z = c->z, wx = x + c->win_x, wy = y + c->win_y;
	uint64_t fr = 0;
	if (c->framed) {
		const struct pp_img *f = frame_pic(c->e, c->colour, z ? SHF_SIZE_SIDE : SHF_SIZE_SEL, &fr);
		if (f) pp_img_over(f, x, y, op * pic_fade(fr, v->fade_in_ms) / 256);
	} else if (sv->v[SHF_BORDER]) {
		const int b = sv->v[SHF_BORDER];
		put_fill(x, y, c->w, b, ROLE.border, op);
		put_fill(x, y + c->h - b, c->w, b, ROLE.border, op);
		put_fill(x, y + b, b, c->h - 2 * b, ROLE.border, op);
		put_fill(x + c->w - b, y + b, b, c->h - 2 * b, ROLE.border, op);
	}
	g_spans = cart_spans(c->e, z, c->framed, c->win_w, c->win_h);
	const struct pp_cover *cv = c->cover;
	const int ready = cv && cv->state == PP_COVER_READY && !g_bare;
	const int f = !ready ? 0 : g_flat_whole ? 256 : cover_fade(cv, v->fade_in_ms);
	/* Bare: no default label under the cover (framed: the frame's own label area; a bare cart: its label picture
	 * without text). While the opening zoom runs, its selected game is drawn so while it may still get its cover. */
	const int bare = g_bare || (g_open.opening && g_sel_cart && cv && cv->state != PP_COVER_NONE);
	if (f < 256 && !bare) draw_label(sv, c->e, z, v->sys, c->name, c->shown, c->is_dir, wx, wy, c->win_w, c->win_h, op);
	else if (f < 256 && !c->framed) {
		const int keep = g_no_text;
		g_no_text = 1;
		draw_label(sv, c->e, z, v->sys, c->name, c->shown, c->is_dir, wx, wy, c->win_w, c->win_h, op);
		g_no_text = keep;
	}
	if (ready) draw_cover_in(z ? &cv->side : &cv->sel, cv->fit, cv->anchor, wx, wy, c->win_w, c->win_h, op * f / 256);
	g_spans = NULL;
	if (c->framed && (c->e->e[SHF_E_FLAGS] & SHF_OVERLAY)) { /* over the cover: a window's rim, a shine */
		const struct pp_img *o = pack_pic(THM_ITEM_OVERLAY, c->e->frame_key, z ? SHF_SIZE_SIDE : SHF_SIZE_SEL, &fr);
		if (o) pp_img_over(o, x, y, op * pic_fade(fr, v->fade_in_ms) / 256);
	}
	const struct pp_img *up = c->framed && !g_no_upright ? upright_pic(c->e, z ? SHF_SIZE_SIDE : SHF_SIZE_SEL, &fr) : NULL;
	if (up) pp_img_over(up, x + c->e->e[SHF_E_UPRIGHT_X + z], y + c->e->e[SHF_E_UPRIGHT_Y + z], op * pic_fade(fr, v->fade_in_ms) / 256);
}

/* A framed cart drawn translucent (a side cart, a cart crossing sizes) dims as one picture: its layers flattened
 * once into a premultiplied picture (drawn whole over black and over white: the difference is what shows through),
 * then blended at the cart's opacity. Layer by layer, the parts under an overlay or a cover would show less of what is
 * behind the cart than the frame alone. Kept for the last few carts, made only once every picture of the cart is in
 * and has faded in: any number in a frame at rest (and those the next move by one needs, made ahead), at most one in a
 * moving frame (until it is made a cart is drawn by layers). */
#define FLATS_KEPT 16
static struct flat {
	const struct shf_values *sv;
	const void *frame, *overlay, *cover;
	uint32_t key;     /* the system, the item, its name, the cover's state, the text flag */
	int w, h;
	uint64_t used;
	struct pp_img img;
} g_flats[FLATS_KEPT];
static uint64_t g_flat_tick;
static int g_flat_budget; /* flat pictures this frame may still make */

static void flats_drop(void)
{
	for (int k = 0; k < FLATS_KEPT; k++) {
		pp_img_free(&g_flats[k].img);
		memset(&g_flats[k], 0, sizeof g_flats[k]);
	}
}

static uint32_t fnv_add(uint32_t h, const void *p, size_t n)
{
	const uint8_t *b = p;
	for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 16777619u;
	return h;
}

/* c's flat picture at its size into dst (premultiplied, its rows' spans). 0, or -1 (no memory). */
/* flatten's last step in parts at once (bands.h), a share of the rows each: each pixel from the cart drawn over black
 * and over white. */
#define FLAT_PARTS 8
struct unflat_job {
	const pp_px *black, *white;
	struct pp_img *dst;
	int opaque[FLAT_PARTS];
};

static void unflat_part(void *arg, int part)
{
	struct unflat_job *j = arg;
	struct pp_img *dst = j->dst;
	int opaque = 1;
	for (int y = dst->h * part / FLAT_PARTS; y < dst->h * (part + 1) / FLAT_PARTS; y++) {
		uint32_t *row = dst->px + (size_t)y * dst->w;
		for (int x = 0; x < dst->w; x++) {
			const uint32_t b = j->black[(size_t)y * dst->w + x], w = j->white[(size_t)y * dst->w + x];
			int through = 0; /* how much of the background shows: the largest channel difference */
			for (int sh = 0; sh < 24; sh += 8) {
				const int d = (int)((w >> sh) & 255) - (int)((b >> sh) & 255);
				if (d > through) through = d;
			}
			const uint32_t a = 255u - (uint32_t)through;
			uint32_t px = a << 24;
			for (int sh = 0; sh < 24; sh += 8) {
				uint32_t ch = (b >> sh) & 255;
				px |= (ch > a ? a : ch) << sh;
			}
			row[x] = a ? px : 0;
			if (a != 255) opaque = 0;
		}
		int lo = 0, hi = dst->w;
		while (lo < hi && !row[lo]) lo++;
		while (hi > lo && !row[hi - 1]) hi--;
		dst->span[2 * y] = (int16_t)lo;
		dst->span[2 * y + 1] = (int16_t)hi;
	}
	j->opaque[part] = opaque;
}

static int flatten(const struct shelf_view *v, const struct cart *c, struct pp_img *dst)
{
	static pp_px *black, *white;
	static size_t have;
	const size_t n = (size_t)c->w * (size_t)c->h;
	memset(dst, 0, sizeof *dst);
	if (n > have) {
		free(black);
		free(white);
		black = malloc(n * sizeof *black);
		white = malloc(n * sizeof *white);
		have = black && white ? n : 0;
		if (!have) return -1;
	}
	dst->px = malloc(n * sizeof *dst->px);
	dst->span = malloc((size_t)c->h * 2 * sizeof *dst->span);
	if (!dst->px || !dst->span) {
		pp_img_free(dst);
		return -1;
	}
	pp_px *const keep = pp_frame;
	const struct pp_screen keep_size = pp_screen;
	pp_screen.w = c->w;
	pp_screen.h = c->h;
	memset(black, 0, n * sizeof *black);
	pp_frame = black;
	draw_layers(v, c, 0, 0, 256);
	for (size_t i = 0; i < n; i++) white[i] = 0xFFFFFFu;
	pp_frame = white;
	draw_layers(v, c, 0, 0, 256);
	pp_frame = keep;
	pp_screen = keep_size;
	dst->w = c->w;
	dst->h = c->h;
	struct unflat_job j = { black, white, dst, { 0 } };
	bands_run(unflat_part, &j, FLAT_PARTS);
	dst->opaque = 1;
	for (int i = 0; i < FLAT_PARTS; i++) dst->opaque &= j.opaque[i];
	return 0;
}

/* c's flat picture: kept, or made now when every picture it draws is in and whole; NULL (draw it by layers). */
static const struct pp_img *flat_of(const struct shelf_view *v, const struct cart *c)
{
	const int z = c->z;
	const char *size = z ? SHF_SIZE_SIDE : SHF_SIZE_SEL;
	const int pending = g_pending;
	g_pending = 0;
	uint64_t fr = 0, orr = 0, ur = 0;
	const struct pp_img *f = frame_pic(c->e, c->colour, size, &fr);
	const struct pp_img *up = upright_pic(c->e, size, &ur);
	const struct pp_img *o = (c->e->e[SHF_E_FLAGS] & SHF_OVERLAY) ? pack_pic(THM_ITEM_OVERLAY, c->e->frame_key, size, &orr) : NULL;
	if (c->e->e[SHF_E_FLAGS] & SHF_MASK) pack_pic(THM_ITEM_MASK, c->e->frame_key, size, NULL);
	const struct pp_cover *cv = c->cover;
	const int ready = cv && cv->state == PP_COVER_READY;
	if (!ready && !c->is_dir) pack_pic(THM_ITEM_LABEL, c->e->label_key, size, NULL);
	const int missing = g_pending;
	g_pending = pending | missing;
	if (missing || !f || pic_fade(fr, v->fade_in_ms) < 256 || (o && pic_fade(orr, v->fade_in_ms) < 256) ||
	    (up && pic_fade(ur, v->fade_in_ms) < 256) || (ready && cover_fade(cv, v->fade_in_ms) < 256))
		return NULL;
	const void *cover = ready ? (const void *)(z ? cv->side.px : cv->sel.px) : NULL;
	uint32_t key = fnv_add(2166136261u, v->sys, strlen(v->sys));
	const int words[4] = { z, ready ? 0 : g_no_text, cv ? cv->state : -1, c->is_dir }; /* text: on a default label only */
	key = fnv_add(key, words, sizeof words);
	key = fnv_add(key, c->name, c->shown);
	struct flat *best = &g_flats[0];
	for (int k = 0; k < FLATS_KEPT; k++) {
		struct flat *t = &g_flats[k];
		if (t->img.px && t->sv == v->sv && t->frame == f && t->overlay == o && t->cover == cover && t->key == key &&
		    t->w == c->w && t->h == c->h) {
			t->used = ++g_flat_tick;
			return &t->img;
		}
		if (t->used < best->used) best = t;
	}
	if (g_flat_budget <= 0) return NULL;
	g_flat_budget--;
	pp_img_free(&best->img);
	struct timespec t0, t1;
	if (pp_testlog) clock_gettime(CLOCK_MONOTONIC, &t0);
	const int failed = flatten(v, c, &best->img);
	if (pp_testlog) {
		clock_gettime(CLOCK_MONOTONIC, &t1);
		pp_log_event("shelf_flat", "w=%d h=%d z=%d ok=%d us=%ld", c->w, c->h, z, !failed,
		             (long)((t1.tv_sec - t0.tv_sec) * 1000000L + (t1.tv_nsec - t0.tv_nsec) / 1000));
	}
	if (failed) {
		best->used = 0;
		return NULL;
	}
	best->sv = v->sv;
	best->frame = f;
	best->overlay = o;
	best->cover = cover;
	best->key = key;
	best->w = c->w;
	best->h = c->h;
	best->used = ++g_flat_tick;
	return &best->img;
}

static void draw_cart(const struct shelf_view *v, const struct cart *c, int x, int y, int op)
{
	if (!c->e || op <= 0) return;
	if (c->framed && op < 255) {
		const struct pp_img *flat = flat_of(v, c);
		if (flat) {
			pp_img_over(flat, x, y, op);
			return;
		}
	}
	draw_layers(v, c, x, y, op);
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

/* How far the move is, 0..1 (PP_ABN_FREEZE on the host: held there). */
static float move_t(void)
{
	float t = g_mv.ms > 0 ? (float)(ms_now() - g_mv.t0) / (float)g_mv.ms : 1;
#ifdef PP_HOST
	const char *freeze = getenv("PP_ABN_FREEZE");
	if (freeze) t = (float)atof(freeze);
#endif
	return t;
}

static int move_frozen(void)
{
#ifdef PP_HOST
	return getenv("PP_ABN_FREEZE") != NULL;
#else
	return 0;
#endif
}

/* The row's position now: sel, or between two items during a move. */
static float position(const struct shelf_view *v)
{
	if (!g_mv.active) return (float)v->sel;
	const float t = move_t();
	if (t >= 1 && !move_frozen()) {
		g_mv.active = 0;
		return (float)v->sel;
	}
	return (float)v->sel - g_mv.start * (1 - move_ease(v, t));
}

/* A move from from to v->sel goes on from where the row still is (the share of the last move not yet gone), so a key
 * during a move never jumps. At most the theme's pile of steps behind, and the row jumps the rest. Flip's pressed move
 * may be up to a page behind and takes longer instead (move_ms for each pile of steps), so every cart is seen turning;
 * a held key's repeats keep to the pile, so the row comes to rest within move_ms of the key's release. */
void shelf_move(const struct shelf_view *v, int from, int wrapped, int held)
{
	g_stale = 1;
	if (wrapped || v->move_ms <= 0 || from == v->sel) {
		g_mv.active = 0;
		return;
	}
	float left = 0;
	if (g_mv.active) {
		const float t = move_t();
		if (t < 1 || move_frozen()) left = g_mv.start * (1 - move_ease(v, t));
	}
	float start = (float)(v->sel - from) + left;
	const float pile = (float)(v->move_pile > 0 ? v->move_pile : 1);
	const float most = v->flip && !held && (float)v->page > pile ? (float)v->page : pile;
	if (start > most) start = most;
	else if (start < -most) start = -most;
	g_mv.ms = v->move_ms;
	if (fabsf(start) > pile) g_mv.ms = (int)lroundf((float)v->move_ms * fabsf(start) / pile);
	g_mv.start = start;
	g_mv.t0 = ms_now();
	g_mv.active = 1;
	g_mv.moves++;
	if (pp_testlog) pp_log_event("shelf_move", "sys=%s start=%.3f ms=%d sel=%d of=%d", v->sys, start, g_mv.ms, v->sel, v->n);
}

int shelf_moves(void)
{
	int n = g_mv.moves;
	g_mv.moves = 0;
	return n;
}

static void flip_drop(void);

void shelf_reset(void)
{
	flats_drop();
	flip_drop();
	g_fl_more = 0;
	memset(&g_open, 0, sizeof g_open);
	g_stale = 1;
	g_mv.active = 0;
	g_mo.on = 0;
	g_mo.ret = 0;
}

int shelf_pictures_in(void) { return !g_pending && !g_stale; }

int shelf_animating(void) { return g_mv.active || g_fading || g_mo.ret == 2 || g_fl_more; }
int shelf_only_moving(void) { return g_mv.active && !g_fading && g_mo.ret != 2 && !g_fl_more; }

/* Where the selected cart is at rest. */
static void rest_cart(const struct shelf_view *v, struct cart *c, int *x, int *y)
{
	struct shf_geo g;
	geo(v, &g);
	cart_of(v, v->sel, 0, c);
	*x = pp_screen.w / 2 - c->w / 2;
	*y = g.cart_y + tallest(v) - c->h;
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

/* At rest, the flat pictures the next move by one draws: the selected cart and its neighbours crossing sizes, each
 * size with and without a default label's text (the move draws the size that is not the larger share without it).
 * one: stop once one is made (shelf_open_prepare). 1 when one was made. */
static int flats_ahead(const struct shelf_view *v, int one)
{
	struct cart c;
	int made = 0;
	for (int k = -1; k <= 1 && !(one && made); k++) {
		const int i = v->sel + k;
		if (i < 0 || i >= v->n) continue;
		for (int z = 0; z < 2 && !(one && made); z++) {
			if (k && z) continue; /* a neighbour's side size is on the screen already */
			cart_of(v, i, z, &c);
			if (!c.e || !c.framed) continue;
			for (int t = 0; t < 2 && !(one && made); t++) {
				const int budget = g_flat_budget;
				g_no_text = t;
				flat_of(v, &c);
				made |= g_flat_budget < budget;
			}
		}
	}
	g_no_text = 0;
	return made;
}

/* The system's and the folders' pictures at sizes 0..sizes - 1, asked for: the selected cart's frame first, the frame's
 * other colours last and not waited for (a cart drawn asks for its own). */
static void ask_pictures(const struct shelf_view *v, int sizes)
{
	const char *keys[2] = { v->sys, SHF_FOLDER_KEY };
	size_t shown;
	int is_dir;
	const char *name = v->name(v->u, v->sel, &shown, &is_dir);
	for (int k = 0; k < 2; k++) {
		const struct shf_entry *e = shf_entry(v->sv, keys[k]);
		for (int z = 0; e && z < sizes; z++) {
			const char *size = z ? SHF_SIZE_SIDE : SHF_SIZE_SEL;
			frame_pic(e, shf_colour_of(e, name, shown), size, NULL);
			pack_pic(THM_ITEM_LABEL, e->label_key, size, NULL);
			if (e->e[SHF_E_FLAGS] & SHF_OVERLAY) pack_pic(THM_ITEM_OVERLAY, e->frame_key, size, NULL);
			if (e->e[SHF_E_FLAGS] & SHF_MASK) pack_pic(THM_ITEM_MASK, e->frame_key, size, NULL);
			upright_pic(e, size, NULL);
		}
	}
	const int pending = g_pending;
	for (int k = 0; k < 2; k++) {
		const struct shf_entry *e = shf_entry(v->sv, keys[k]);
		for (int z = 0; e && z < sizes; z++)
			for (int i = 0; i < e->e[SHF_E_COLOURS]; i++) frame_pic(e, i, z ? SHF_SIZE_SIDE : SHF_SIZE_SEL, NULL);
	}
	g_pending = pending;
}

/* Under the row: the selected game's name and its place ("8/14"), in their colours and case; either where the theme
 * placed it instead (carousel.h cr_item_draw). */
static void draw_lines(const struct shelf_view *v, const struct shf_geo *g)
{
	const int W = pp_screen.w;
	const struct pp_font *fb = &pp_font_body;
	const int cols = (W - 2 * LABEL_PAD * 2) / fb->w;
	size_t shown;
	int is_dir;
	const char *name = v->name(v->u, v->sel, &shown, &is_dir);
	char line[512], cased[512], place[32];
	snprintf(line, sizeof line, "%.*s", (int)shown, name);
	snprintf(place, sizeof place, "%d/%d", v->sel + 1, v->n);
	if (g->name_y >= 0) {
		const char *s = cr_case(TR_GAMES_NAME, line, cased, sizeof cased);
		const size_t len = strlen(s);
		const pp_px c = cr_item_colour(TI_GAMES_NAME, ROLE.text);
		int n = (int)pp_utf8_cols(s, len);
		if (n > cols) n = cols;
		const int x = (W - n * fb->w) / 2;
		if (v->plain_bg) pp_marquee_text(x, g->name_y, cols, s, len, c, ROLE.background);
		else pp_text_fit(fb, x, g->name_y, cols, s, len, c);
	}
	if (g->place_y >= 0) pp_text(fb, (W - (int)strlen(place) * fb->w) / 2, g->place_y, place, cr_item_colour(TI_GAMES_PLACE, ROLE.text_dim));
	cr_item_draw(TI_GAMES_NAME, line, ROLE.text);
	cr_item_draw(TI_GAMES_PLACE, place, ROLE.text_dim);
}

static void flip_row(const struct shelf_view *v, const struct shf_geo *g);

void shelf_draw(const struct shelf_view *v)
{
	g_frame_ms = ms_now();
	if (g_open.hide == SHELF_OPEN_HIDE_SEL && g_open.opening) g_open.whole_before = g_frame_ms; /* the side carts' screen */
	g_flat_budget = g_mv.active || g_mo.ret == 2 ? 1 : FLATS_KEPT;
	g_fading = 0;
	g_pending = 0;
	g_stale = 0;
	g_fl_more = 0;
	g_drawn.pictures_in = 0;
	g_drawn.sel_state = PP_COVER_WAIT;
	if (!v->sv || v->n <= 0) return;
	const struct shf_values *sv = v->sv;
	struct shf_geo g;
	geo(v, &g);
	if (v->flip) { /* Flip: the stacks instead of the row */
		flip_row(v, &g);
		return;
	}
	const int floor = g.cart_y + tallest(v), W = pp_screen.w;
	const struct pp_img *back, *front, *plugged;
	slot_pics(v, &back, &front, &plugged);
	/* Armed: the cart is in the slot (the screen drawn while the game runs, and the menu's first frame after it). */
	ask_pictures(v, 2); /* at once: a move never waits for them */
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
					if (cx + c.w / 2 < 0 || cx - c.w / 2 > W) {
						/* At rest, a cart one step off the screen gets its flat picture now: a move brings it in. */
						if (!g_mv.active && !g_open.opening && c.e && c.framed && cx + c.w / 2 >= -c.w && cx - c.w / 2 <= W + c.w)
							flat_of(v, &c);
						continue;
					}
					pp_covers_shown(c.cover);
					if (g_open.hide == SHELF_OPEN_HIDE_ALL) continue; /* the opening zoom's screen without carts */
					g_no_text = big >= 0.5f;
					draw_cart(v, &c, cx - c.w / 2, floor - c.h, (int)((float)side_op * (1 - big) + 0.5f));
					g_no_text = 0;
				} else {
					if (big <= 0) continue;
					cart_of(v, i, 0, &c);
					if (i == v->sel) g_drawn.sel_state = c.cover ? c.cover->state : PP_COVER_NONE;
					if (big >= 0.5f) {
						sel_cx = cx;
						sel_w = c.w;
					}
					pp_covers_shown(c.cover);
					if (i == v->sel && g_hide) continue; /* a launch's motion draws it */
					if (g_open.hide == SHELF_OPEN_HIDE_ALL || (g_open.hide == SHELF_OPEN_HIDE_SEL && i == v->sel)) continue; /* the zoom's */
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
						draw_cart(v, &c, cx - c.w / 2, y, 256);
						if (save) restore_outside(save, cx - c.w / 2, c.w, g_mo.clip_top, g_mo.clip_bottom, y, y + c.h);
						continue;
					}
					g_no_text = big < 0.5f;
					g_sel_cart = i == v->sel && big >= 1;
					draw_cart(v, &c, cx - c.w / 2, floor - c.h, (int)(256 * big + 0.5f));
					g_sel_cart = 0;
					g_no_text = 0;
				}
			}
		}
	}
	if (front && !g_hide) put_img(front, slot_x(front), g.slot_y, 256);
	if (sv->v[SHF_MARKER] == SHF_MARKER_BAR && sel_w) pp_fill(sel_cx - sel_w / 4, g.ledge_y, sel_w / 2, SHF_LEDGE_PX, ROLE.accent);

	draw_lines(v, &g);
	if (!g_mv.active && !g_hide && !g_mo.ret && !g_open.hide && !g_open.opening) flats_ahead(v, 0);
	g_drawn.pictures_in = !g_pending;
}

/* ---- Flip (flip.h): the selected cart in the middle, the others in two turned stacks ---- */

/* Each cart's face at Flip's middle size, its model and its pictures at rest in a stack, kept for the last few carts
 * (an item's look: its name, its cover or default label). Made when first wanted, as a frame's time allows
 * (flip_job_may): a face in two steps (flattened, then scaled and modelled), a stack picture at the screen's pixels
 * while carts move and 2 x 2 finer at rest. What a frame must draw is always made: in a frame at rest the faces it
 * shows (a cart is never left out), and a stack picture at the screen's pixels for a cart at rest in a stack (drawn
 * turned instead it would cost as much); a face for a moving frame waits for room (meanwhile the cart shows its
 * system's stand-in, in the middle place with its label put on, or its face from before its cover came). Then what
 * the next moves need, made ahead as room allows. */
#define FLIP_KEPT 24
static struct fitem {
	const struct shf_values *sv;
	uint32_t key;
	uint64_t used;
	struct flip_cart cart;
	struct pp_img rest[2];   /* at rest in the left and the right stack */
	int rx[2], ry[2];        /* their top left from the cart's centre */
	int rq[2];               /* how finely each was drawn: FLIP_REST_FAST, FLIP_REST_FINE (-1: it could not be made) */
	char sys[16];            /* its list's system folder (the test boot's lines) */
	int cw, ch;              /* a stand-in's cart at the Shelf's selected size (the carts it stands in for share it) */
	struct pp_img over;      /* a bare stand-in's overlay at the face's size (frame.<SYS>.overlay; px NULL: none) */
} g_fl[FLIP_KEPT];
static uint64_t g_fl_tick;
/* A system's stand-in: its cart with a blank label (no name, no cover), drawn for any of its carts whose own face is
 * not made yet, so a frame never leaves a cart out. One a system, kind (game or folder) and colour, made once and kept;
 * for a framed game cart also its bare stand-in (the frame without a label, flip_quick's ground for a cover). A frame's
 * draws point into them, so there is room for every one a frame can ask for. */
#define FLIP_STANDS (2 * SHF_COLOURS_MAX + 2)
static struct fitem g_stand[FLIP_STANDS];
/* The solids of the carts with a profile (flip.h), one a frame, colour and size, shared by the faces kept above: those of
 * the system on show and of its folders, dropped with them. */
#define FLIP_SOLIDS (2 * SHF_COLOURS_MAX)
static struct solid {
	const struct shf_values *sv;
	char frame_key[SHF_KEY];
	int colour, w, h;
	struct flip_solid s;
} g_solid[FLIP_SOLIDS];
/* A quick face (flip_quick): a cart in the middle place whose own face is not made yet, drawn as its system's
 * stand-in with its cover or its name put on flat; the stand-in's model is shared (base), only the face is its own.
 * Kept for the last few carts. */
#define FLIP_QUICK 4
static struct fquick {
	struct fitem it;         /* it.cart: the base's model with this cart's face (and the left stack's, from it) */
	const struct fitem *base;
} g_quick[FLIP_QUICK];
static unsigned g_stood[2], g_left_out, g_quicks, g_quick_missed; /* carts drawn as a stand-in (among the middle three,
                                          * further out), left out, drawn as a quick face, and drawn as a stand-in in
                                          * the middle place though their label is known, since the last
                                          * shelf_flip_counts */
static int g_fl_must;        /* a face asked for now is made whatever the frame's time (the frame shows it at rest) */
static int g_look_before;    /* flip_look gave the face from before the cover came (the cover's not made yet) */
/* A stack picture drawn while carts move: at the screen's pixels; at rest it is drawn again 2 x 2 finer, averaged
 * down (smooth edges along the thickness). */
enum { FLIP_REST_FAST = 1, FLIP_REST_FINE = 2 };

/* A face half made (its first step done): the cart flattened at the Shelf's selected size and what its model takes
 * from the pack's pictures, until a frame has room for the rest. One at a time. */
static struct {
	const struct shf_values *sv;
	uint32_t key;
	uint64_t asked;          /* the frame that last asked for it (g_job.frame) */
	struct pp_img flat;
	int mw, mh, nearest, framed, cw, flat_us;
	int own_edges;           /* no frame or default label picture: the sides' colours from the face, once scaled */
	uint32_t body[2], *rows[2];
	int32_t e[SHF_E_COUNT];
	int colour;
	char sys[16], frame_key[SHF_KEY];
} g_wip;

/* The frame's time for Flip's making (shelf_frame_begin and _end, flip_job_may): a job is done only where the frame's
 * drawing stays within FLIP_FRAME_US with it, from what each kind has cost (us a pixel, the last jobs' measure) and
 * what the last frame drew besides its jobs; after FLIP_STARVE frames in a row that put a job off and did none, one is
 * done anyway, so everything is made in the end. */
#define FLIP_FRAME_US 12000
#define FLIP_STARVE 3
enum { FJ_FLAT, FJ_FACE, FJ_FINE, FJ_FAST, FJ_KINDS };
static struct {
	int depth;               /* shelf_frame_begin calls not yet ended */
	uint64_t t0, frame;      /* the frame's start (us; 0: not in a frame), its count */
	uint32_t jobs_us;        /* this frame's jobs so far */
	uint32_t base_us;        /* the last frame's drawing less its jobs */
	float per_px[FJ_KINDS];  /* each kind's cost, us a pixel (0: not yet measured) */
	int refused, done;       /* this frame: a job was put off; one was done */
	unsigned jobs;           /* jobs done, ever (flip_ahead's count) */
	int starved;             /* frames in a row that put one off and did none */
} g_job;

static uint64_t us_now(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

void shelf_frame_begin(void)
{
	if (g_job.depth++) return;
	g_job.t0 = us_now();
	g_job.frame++;
	g_job.jobs_us = 0;
	g_job.refused = g_job.done = 0;
}

void shelf_frame_end(void)
{
	if (!g_job.depth || --g_job.depth) return;
	const uint64_t d = us_now() - g_job.t0;
	g_job.base_us = d > g_job.jobs_us ? (uint32_t)(d - g_job.jobs_us) : 0;
	g_job.starved = g_job.refused && !g_job.done ? g_job.starved + 1 : 0;
	g_job.t0 = 0;
}

/* Whether a job of a kind over px pixels may be done now (must: whatever the time). Outside a frame, always. */
static int flip_job_may(int kind, int px, int must)
{
	if (must || !g_job.t0) return 1;
	const uint64_t now = us_now(), spent = now - g_job.t0, drawn = spent > g_job.jobs_us ? spent - g_job.jobs_us : 0;
	uint64_t est = (uint64_t)(g_job.per_px[kind] * (float)px);
	const uint64_t base = drawn > g_job.base_us ? drawn : g_job.base_us;
#ifdef PP_HOST
	if (getenv("PP_FLIP_SLOW")) est += FLIP_FRAME_US; /* host tests: each job as if it took a frame, as on a slow device */
#endif
	if (g_job.jobs_us + est + base <= FLIP_FRAME_US || (g_job.starved >= FLIP_STARVE && !g_job.done)) return 1;
	g_job.refused = 1;
	g_fl_more = 1; /* in a frame that follows */
	return 0;
}

/* A job done: its time counted in the frame's, and its kind's cost a pixel learnt. */
static void flip_job_done(int kind, int px, uint64_t us)
{
	g_job.jobs_us += (uint32_t)us;
	g_job.done = 1;
	g_job.jobs++;
	if (px <= 0) return;
	const float v = (float)us / (float)px, was = g_job.per_px[kind];
	g_job.per_px[kind] = was > 0 ? was * 0.75f + v * 0.25f : v;
}

static void flip_wip_drop(void)
{
	pp_img_free(&g_wip.flat);
	free(g_wip.rows[0]);
	free(g_wip.rows[1]);
	memset(&g_wip, 0, sizeof g_wip);
}

static void fitem_free(struct fitem *it)
{
	flip_cart_free(&it->cart);
	for (int s = 0; s < 2; s++) pp_img_free(&it->rest[s]);
	pp_img_free(&it->over);
	memset(it, 0, sizeof *it);
}

/* A quick face let go: only its own faces (its model is its base's). */
static void quick_free(struct fquick *q)
{
	pp_img_free(&q->it.cart.face);
	pp_img_free(&q->it.cart.face_left);
	memset(q, 0, sizeof *q);
}

/* A stand-in let go, and the quick faces made on it. */
static void stand_free(struct fitem *it)
{
	for (int k = 0; k < FLIP_QUICK; k++)
		if (g_quick[k].base == it) quick_free(&g_quick[k]);
	fitem_free(it);
}

static void flip_drop(void)
{
	for (int k = 0; k < FLIP_KEPT; k++) fitem_free(&g_fl[k]);
	for (int k = 0; k < FLIP_STANDS; k++) stand_free(&g_stand[k]);
	for (int k = 0; k < FLIP_SOLIDS; k++) {
		flip_solid_free(&g_solid[k].s);
		memset(&g_solid[k], 0, sizeof g_solid[k]);
	}
	flip_wip_drop();
}

/* The width a system's carts are laid out by: its frame's, else its window's (natural: its default label's shape,
 * else the system's, else square, in the box), border included. */
static int flip_nominal_w(const struct shelf_view *v, const struct shf_entry *e)
{
	const int32_t *x = e->e;
	if (e->frame_key[0]) return x[SHF_E_FRAME_W];
	int w = x[SHF_E_WIN_W], h;
	if (x[SHF_E_FIT] == SHF_FIT_NATURAL) {
		const struct pp_img *lab = pack_pic(THM_ITEM_LABEL, e->label_key, SHF_SIZE_SEL, NULL);
		if (lab && lab->w <= x[SHF_E_WIN_W] && lab->h <= x[SHF_E_WIN_H]) w = lab->w;
		else if (x[SHF_E_SHAPE_W]) shape_in(x[SHF_E_SHAPE_W], x[SHF_E_SHAPE_H], x[SHF_E_WIN_W], x[SHF_E_WIN_H], &w, &h);
		else shape_in(1, 1, x[SHF_E_WIN_W], x[SHF_E_WIN_H], &w, &h);
	} else if (x[SHF_E_SHAPE_W]) {
		w = x[SHF_E_WIN_H] * x[SHF_E_SHAPE_W] / x[SHF_E_SHAPE_H];
	}
	return w + 2 * v->sv->v[SHF_BORDER];
}

/* Flip's middle size against the Shelf's selected one: FLIP_MIDDLE, the width at most FLIP_MIDDLE_MAX_W of the
 * screen's; a cart with a profile fitted to its stacks (flip_fit_w). */
static float flip_scale_of(const struct shf_entry *e, int sel_w)
{
	const float cap = FLIP_MIDDLE_MAX_W * (float)pp_screen.w;
	const float k = FLIP_MIDDLE * ((float)sel_w > cap ? cap / (float)sel_w : 1.0f);
	if (!e || !e->e[SHF_E_PROFILE]) return k;
	static struct { int screen, w, depth, shown, fit; } last;
	const int w = (int)lroundf((float)sel_w * k), depth = e->e[SHF_E_FLIP_DEPTH], shown = e->e[SHF_E_FLIP_SHOWN];
	if (last.screen != pp_screen.w || last.w != w || last.depth != depth || last.shown != shown) {
		last.screen = pp_screen.w, last.w = w, last.depth = depth, last.shown = shown;
		last.fit = flip_fit_w(pp_screen.w, w, (float)depth / THM_MILLION, (float)shown / THM_MILLION);
	}
	return (float)last.fit / (float)sel_w;
}

/* The carts' centre line: the middle of the room between the title bar and the name. */
static float flip_cy(const struct shelf_view *v, const struct shf_geo *g)
{
	const int bottom = g->name_y >= 0 ? g->name_y : g->place_y >= 0 ? g->place_y : g->slot_y > v->top ? g->slot_y : v->bottom;
	return (float)(v->top + bottom) / 2;
}

/* The carts' places around selection sel: each cart's size at Flip's middle size (an offset past the list's ends
 * the system's own). */
static void flip_solve(const struct shelf_view *v, int sel, struct flip_row *r)
{
	struct flip_dim dim[2 * FLIP_REACH + 1];
	const struct shf_entry *e = shf_entry(v->sv, v->sys);
	const int nw = e ? flip_nominal_w(v, e) : pp_screen.w / 3;
	const float nmid = (float)nw * flip_scale_of(e, nw);
	for (int k = -FLIP_REACH; k <= FLIP_REACH; k++) {
		struct flip_dim *d = &dim[FLIP_REACH + k];
		const int i = sel + k;
		const struct shf_entry *x = e;
		float w = nmid;
		if (i >= 0 && i < v->n) {
			struct cart c;
			cart_of(v, i, 0, &c);
			if (c.e) {
				x = c.e;
				w = (float)lroundf((float)c.w * flip_scale_of(c.e, c.w));
			}
		}
		d->w = w;
		d->thick = x ? w * (float)x->e[SHF_E_FLIP_DEPTH] / THM_MILLION : 0;
		d->eye = x && x->e[SHF_E_PROFILE] ? w * FLIP_EYE : 0;
		d->share = x ? (float)x->e[SHF_E_FLIP_SHOWN] / THM_MILLION : SHF_FLIP_SHOWN_DEFAULT / (float)THM_MILLION;
	}
	flip_row_solve(r, pp_screen.w, dim);
}

/* The cache's key of a cart's look (as flat_of's). */
static uint32_t flip_key(const struct shelf_view *v, const struct cart *c, int with_cover)
{
	const struct pp_cover *cv = c->cover;
	uint32_t key = fnv_add(2166136261u, v->sys, strlen(v->sys));
	const int words[5] = { with_cover, c->is_dir, c->w, c->h, c->colour };
	key = fnv_add(key, words, sizeof words);
	if (with_cover) {
		const void *px = cv->sel.px;
		key = fnv_add(key, &px, sizeof px);
		key = fnv_add(key, &cv->ready_ms, sizeof cv->ready_ms);
	}
	return fnv_add(key, c->name, c->shown);
}

static struct fitem *flip_find(const struct shelf_view *v, uint32_t key)
{
	for (int k = 0; k < FLIP_KEPT; k++)
		if (g_fl[k].cart.face.px && g_fl[k].sv == v->sv && g_fl[k].key == key) {
			g_fl[k].used = ++g_fl_tick;
			return &g_fl[k];
		}
	return NULL;
}

/* A face's first step: the cart's layers flattened at the Shelf's selected size, and its sides' colours (from its
 * frame, else its default label; else from the face in the second step) taken while the pack's pictures are at hand.
 * 0, or -1 (not now: a picture not in yet, no room in the frame, or no memory). */
static int flip_make_flat(const struct shelf_view *v, const struct cart *c, uint32_t key)
{
	const int pending = g_pending;
	g_pending = 0;
	const struct pp_img *fr = c->framed ? frame_pic(c->e, c->colour, SHF_SIZE_SEL, NULL) : NULL;
	if (c->framed) upright_pic(c->e, SHF_SIZE_SEL, NULL);
	if (c->framed && (c->e->e[SHF_E_FLAGS] & SHF_OVERLAY)) pack_pic(THM_ITEM_OVERLAY, c->e->frame_key, SHF_SIZE_SEL, NULL);
	if (c->framed && (c->e->e[SHF_E_FLAGS] & SHF_MASK)) pack_pic(THM_ITEM_MASK, c->e->frame_key, SHF_SIZE_SEL, NULL);
	const struct pp_img *lab = !c->is_dir ? pack_pic(THM_ITEM_LABEL, c->e->label_key, SHF_SIZE_SEL, NULL) : NULL;
	const int missing = g_pending;
	g_pending = pending | missing;
	if (missing || (c->framed && !fr)) return -1;
	if (!flip_job_may(FJ_FLAT, c->w * c->h, g_fl_must)) return -1;
	const uint64_t t0 = us_now();
	flip_wip_drop();
	const int keep_open = g_open.opening, keep_whole = g_flat_whole, keep_sel = g_sel_cart;
	g_open.opening = 1; /* pack pictures whole */
	g_flat_whole = 1;   /* and the cover */
	g_sel_cart = 0;     /* its default label under a cover not in */
	g_no_upright = c->e->e[SHF_E_PROFILE] > 0;
	const int failed = flatten(v, c, &g_wip.flat);
	g_no_upright = 0;
	g_open.opening = keep_open;
	g_flat_whole = keep_whole;
	g_sel_cart = keep_sel;
	const float k = flip_scale_of(c->e, c->w);
	g_wip.mw = (int)lroundf((float)c->w * k), g_wip.mh = (int)lroundf((float)c->h * k);
	if (g_wip.mw < 1) g_wip.mw = 1;
	if (g_wip.mh < 1) g_wip.mh = 1;
	g_wip.body[0] = g_wip.body[1] = 0x787878u;
	const struct pp_img *src = fr ? fr : lab;
	memcpy(g_wip.e, c->e->e, sizeof g_wip.e);
	if (!failed && src) {
		for (int sd = 0; sd < 2; sd++) g_wip.body[sd] = flip_edge_colour(src, sd ? 1 : -1);
		if (g_wip.e[SHF_E_FLIP_COLOUR] == SHF_SIDES_ROWS)
			for (int sd = 0; sd < 2; sd++) {
				g_wip.rows[sd] = malloc((size_t)g_wip.mh * sizeof *g_wip.rows[sd]);
				if (g_wip.rows[sd]) flip_row_colours(src, sd ? 1 : -1, g_wip.rows[sd], g_wip.mh);
			}
	}
	g_wip.own_edges = !src;
	g_wip.sv = v->sv;
	g_wip.key = key;
	g_wip.nearest = v->sv->v[SHF_NEAREST];
	g_wip.framed = c->framed;
	g_wip.cw = c->w;
	g_wip.colour = c->colour;
	memcpy(g_wip.frame_key, c->e->frame_key, sizeof g_wip.frame_key);
	snprintf(g_wip.sys, sizeof g_wip.sys, "%s", v->sys);
	const uint64_t us = us_now() - t0;
	g_wip.flat_us = (int)us;
	flip_job_done(FJ_FLAT, c->w * c->h, us);
	if (failed) {
		flip_wip_drop();
		return -1;
	}
	return 0;
}

/* The solid of the face being made (g_wip), kept or made now. NULL: no memory. */
static const struct flip_solid *flip_solid_of(int w, int h)
{
	struct solid *t = g_solid;
	for (; t < g_solid + FLIP_SOLIDS && t->sv; t++)
		if (t->sv == g_wip.sv && !strcmp(t->frame_key, g_wip.frame_key) && t->colour == g_wip.colour && t->w == w && t->h == h) return &t->s;
	if (t == g_solid + FLIP_SOLIDS) return NULL;
	const int32_t *x = g_wip.e;
	const float k = (float)w / (float)g_wip.cw;
	struct pp_img up = { 0 };
	const struct pp_img *src = x[SHF_E_FLAGS] & SHF_UPRIGHT ? pack_pic(THM_ITEM_UPRIGHT, g_wip.frame_key, SHF_SIZE_SEL, NULL) : NULL;
	const int x0 = (int)lroundf((float)x[SHF_E_UPRIGHT_X] * k), y0 = (int)lroundf((float)x[SHF_E_UPRIGHT_Y] * k);
	if (src) {
		const int uw = (int)lroundf((float)(x[SHF_E_UPRIGHT_X] + src->w) * k) - x0, uh = (int)lroundf((float)(x[SHF_E_UPRIGHT_Y] + src->h) * k) - y0;
		if (uw > 0 && uh > 0 && pp_img_scale(src, uw, uh, g_wip.nearest, &up)) return NULL;
	}
	const uint32_t colour = x[SHF_E_COLOURS] ? (uint32_t)x[SHF_E_COLOUR + g_wip.colour] : g_wip.body[0];
	if (flip_solid_make(&t->s, w, h, &x[SHF_E_PROFILE_AT], x[SHF_E_PROFILE], (float)x[SHF_E_FLIP_DEPTH] / THM_MILLION, colour, &up, x0, y0))
		return NULL;
	t->sv = g_wip.sv, t->colour = g_wip.colour, t->w = w, t->h = h;
	memcpy(t->frame_key, g_wip.frame_key, sizeof t->frame_key);
	return &t->s;
}

/* A face's second step: the flattened cart scaled to Flip's middle size and modelled, with its thickness, its sides'
 * colours and its recess; kept in place of the item least lately used. NULL: not now (no room in the frame), or it
 * failed. */
static struct fitem *flip_make_face(void)
{
	if (!flip_job_may(FJ_FACE, g_wip.flat.w * g_wip.flat.h, g_fl_must)) return NULL;
	const uint64_t t0 = us_now();
	struct fitem *best = &g_fl[0];
	for (int k = 0; k < FLIP_KEPT; k++)
		if (g_fl[k].used < best->used) best = &g_fl[k];
	flip_cart_free(&best->cart);
	for (int s = 0; s < 2; s++) pp_img_free(&best->rest[s]);
	memset(best, 0, sizeof *best);
	const int mw = g_wip.mw, mh = g_wip.mh, flat_px = g_wip.flat.w * g_wip.flat.h;
	struct pp_img face;
	int failed = g_wip.nearest || mw > g_wip.flat.w || mh > g_wip.flat.h ? pp_img_scale(&g_wip.flat, mw, mh, g_wip.nearest, &face)
	                                                                       : flip_scale_down(&g_wip.flat, mw, mh, &face);
	const int32_t *x = g_wip.e;
	uint32_t *rows[2] = { g_wip.rows[0], g_wip.rows[1] };
	g_wip.rows[0] = g_wip.rows[1] = NULL;
	if (!failed && g_wip.own_edges) { /* no frame or default label picture: the face's own edges */
		for (int sd = 0; sd < 2; sd++) g_wip.body[sd] = flip_edge_colour(&face, sd ? 1 : -1);
		if (x[SHF_E_FLIP_COLOUR] == SHF_SIDES_ROWS)
			for (int sd = 0; sd < 2; sd++) {
				rows[sd] = malloc((size_t)mh * sizeof *rows[sd]);
				if (rows[sd]) flip_row_colours(&face, sd ? 1 : -1, rows[sd], mh);
			}
	}
	if (!failed && x[SHF_E_PROFILE]) {
		const struct flip_solid *s = flip_solid_of(mw, mh);
		failed = !s || flip_cart_make(&best->cart, &face, 0, SHF_EDGE_FLAT, g_wip.body, NULL, 0, 0, 0, 0, 0);
		best->cart.solid = s;
		free(rows[0]);
		free(rows[1]);
	} else if (!failed) {
		const float fk = (float)mw / (float)g_wip.cw; /* the selected frame's pixels to the face's */
		const float rd = (float)x[SHF_E_FLIP_RECESS_DEPTH] / THM_MILLION;
		failed = flip_cart_make(&best->cart, &face, (float)mw * (float)x[SHF_E_FLIP_DEPTH] / THM_MILLION, x[SHF_E_FLIP_EDGE], g_wip.body,
		                        rows[0] && rows[1] ? rows : NULL, (int)lroundf((float)mw * (float)x[SHF_E_FLIP_MIRROR] / THM_MILLION),
		                        (float)x[SHF_E_FLIP_RECESS_Y0] * fk, (float)x[SHF_E_FLIP_RECESS_X1] * fk,
		                        (float)x[SHF_E_FLIP_RECESS_Y1] * fk, g_wip.framed ? rd : 0);
		if (!(rows[0] && rows[1])) {
			free(rows[0]);
			free(rows[1]);
		}
	} else {
		free(rows[0]);
		free(rows[1]);
	}
	pp_img_free(&face);
	const uint64_t us = us_now() - t0;
	flip_job_done(FJ_FACE, flat_px, us);
	if (pp_testlog)
		pp_log_event("flip_face", "sys=%s w=%d h=%d layers=%d ok=%d us=%ld flat_us=%d", g_wip.sys, mw, mh, failed ? 0 : best->cart.layers,
		             !failed, (long)us + g_wip.flat_us, g_wip.flat_us);
	if (failed) {
		flip_wip_drop();
		return NULL;
	}
	best->sv = g_wip.sv;
	best->key = g_wip.key;
	memcpy(best->sys, g_wip.sys, sizeof best->sys);
	best->used = ++g_fl_tick;
	flip_wip_drop();
	return best;
}

/* A cart's face made, both steps as the frame's time allows (the second in a frame that follows when the first took
 * the room). Another cart's half-made face waits for its second step while a frame still asks for it. NULL: not (yet)
 * made. */
static struct fitem *flip_make(const struct shelf_view *v, const struct cart *c, uint32_t key)
{
#ifdef PP_HOST
	if (getenv("PP_FLIP_NO_FACES")) return NULL; /* host tests: no cart's own face, only stand-ins and quick faces */
#endif
	if (!(g_wip.flat.px && g_wip.sv == v->sv && g_wip.key == key)) {
		if (g_wip.flat.px && g_wip.asked + 1 >= g_job.frame && !g_fl_must) { /* another's, still wanted */
			g_fl_more = 1;
			return NULL;
		}
		if (flip_make_flat(v, c, key)) return NULL;
	}
	g_wip.asked = g_job.frame;
	return flip_make_face();
}

/* Item i's look now: its cart at the selected size (c), its face, and while its cover fades in the face it had
 * before (its default label, when kept) with how far the cover has come (0..256); until its cover's face is made, the
 * one before. NULL: none made (yet). */
static struct fitem *flip_look(const struct shelf_view *v, int i, struct cart *c, struct fitem **under, int *f)
{
	*under = NULL;
	*f = 256;
	cart_of(v, i, 0, c);
	if (!c->e) return NULL;
	const struct pp_cover *cv = c->cover;
	const int ready = cv && cv->state == PP_COVER_READY && !g_bare;
	const uint32_t key = flip_key(v, c, ready);
	struct fitem *it = flip_find(v, key);
	if (ready) {
		const int fd = g_flat_whole ? 256 : cover_fade(cv, v->fade_in_ms);
		if (fd < 256 && (*under = flip_find(v, flip_key(v, c, 0)))) *f = fd;
	}
	if (!it) it = flip_make(v, c, key);
	g_look_before = 0;
	if (!it && ready && !*under && (it = flip_find(v, flip_key(v, c, 0)))) g_look_before = 1; /* its cover's face not made
	                                                                                             * yet: the one before */
	return it;
}

/* The stand-in of item i's system, for its kind (game or folder) and colour (-1: the item's own), made at once the first
 * time whatever the frame's time; bare: its bare stand-in (framed: the frame and its overlay without a label; else as
 * the stand-in), with its overlay at the face's size. NULL: not now (a pack picture not in yet, or no memory). */
static struct fitem *flip_stand_in(const struct shelf_view *v, int i, int bare, int colour)
{
	struct cart c;
	g_bare = 1; /* the system's own shape, whatever the cover */
	cart_of(v, i, 0, &c);
	g_bare = 0;
	if (!c.e) return NULL;
	c.cover = NULL;
	c.name = "";
	c.shown = 0;
	if (colour >= 0) c.colour = colour;
	bare = bare && c.framed;
	const uint32_t key = fnv_add(flip_key(v, &c, 0), bare ? "bare" : "stand-in", bare ? 4 : 8);
	struct fitem *slot = &g_stand[0];
	for (int k = 0; k < FLIP_STANDS; k++) {
		if (g_stand[k].cart.face.px && g_stand[k].sv == v->sv && g_stand[k].key == key) {
			g_stand[k].used = ++g_fl_tick;
			return &g_stand[k];
		}
		if (g_stand[k].used < slot->used) slot = &g_stand[k];
	}
	const int keep_must = g_fl_must, keep_text = g_no_text;
	g_fl_must = 1;
	g_no_text = 1; /* a blank label */
	g_bare = bare;
	struct fitem *it = flip_make_flat(v, &c, key) ? NULL : flip_make_face();
	g_bare = 0;
	g_fl_must = keep_must;
	g_no_text = keep_text;
	if (!it) return NULL;
	stand_free(slot);
	*slot = *it; /* moved out of the faces kept, so it is never let go for another */
	memset(it, 0, sizeof *it);
	slot->used = ++g_fl_tick;
	slot->cw = c.w;
	slot->ch = c.h;
	const struct pp_img *o = bare && (c.e->e[SHF_E_FLAGS] & SHF_OVERLAY) ? pack_pic(THM_ITEM_OVERLAY, c.e->frame_key, SHF_SIZE_SEL, NULL) : NULL;
	if (o) { /* as the face: the cart's pixels scaled to the face's */
		const int ow = (int)lroundf((float)o->w * (float)slot->cart.face.w / (float)c.w);
		const int oh = (int)lroundf((float)o->h * (float)slot->cart.face.h / (float)c.h);
		if (pp_img_scale(o, ow, oh, 0, &slot->over)) {
			stand_free(slot);
			return NULL;
		}
	}
	return slot;
}

static int img_copy(const struct pp_img *src, struct pp_img *dst);

/* src (a stand-in's face, premultiplied) with c's label drawn on it at the face's scale k: its cover (cover: scaled to
 * the face, NULL: none) placed in its window as draw_layers places it, the base's overlay over it, else its name on
 * the default label (label_text). What is drawn stays only within the cover's place (the window where it fills it or
 * the panel colour is under it), where src is opaque: src's pixels elsewhere. Into out: 0, or -1 (no memory). */
static int quick_paint(const struct shelf_view *v, const struct cart *c, const struct fitem *base, const struct pp_img *src,
                       const struct pp_img *cover, float k, struct pp_img *out)
{
	if (img_copy(src, out)) return -1;
	const int w = out->w, h = out->h;
	int x0 = (int)lroundf((float)c->win_x * k), y0 = (int)lroundf((float)c->win_y * k);
	int x1 = (int)lroundf((float)(c->win_x + c->win_w) * k), y1 = (int)lroundf((float)(c->win_y + c->win_h) * k);
	pp_px *const keep = pp_frame;
	const struct pp_screen keep_size = pp_screen;
	pp_frame = out->px; /* drawn as onto the screen: opaque pixels, the top byte not kept (put back below) */
	pp_screen.w = w;
	pp_screen.h = h;
	if (cover) {
		const struct pp_cover *cv = c->cover;
		if (cv->fit == SHF_FIT_CONTAIN && cover->w <= x1 - x0 && cover->h <= y1 - y0) {
			int px, py;
			place_in(cover, cv->anchor, x0, y0, x1 - x0, y1 - y0, &px, &py);
			x0 = px, y0 = py, x1 = px + cover->w, y1 = py + cover->h;
		}
		draw_cover_in(cover, cv->fit, cv->anchor, x0, y0, x1 - x0, y1 - y0, 256);
		if (base->over.px) pp_img_over(&base->over, 0, 0, 256);
	} else {
		int ax = c->win_x, ay = c->win_y, aw = c->win_w, ah = c->win_h; /* the text's area in the Shelf's pixels */
		const struct pp_img *lab = label_area(c->e, 0, c->is_dir, &ax, &ay, &aw, &ah);
		const int fx = (int)lroundf((float)ax * k), fy = (int)lroundf((float)ay * k);
		const int fw = (int)lroundf((float)(ax + aw) * k) - fx, fh = (int)lroundf((float)(ay + ah) * k) - fy;
		if (fw == aw && fh == ah) {
			label_text(v->sv, c->e, v->sys, c->name, c->shown, c->is_dir, lab, fx, fy, aw, ah, 256);
		} else if (fw > 0 && fh > 0 && fx >= 0 && fy >= 0 && fx + fw <= w && fy + fh <= h) {
			/* the text at the Shelf's size, as the face has it: drawn over the face's pixels there (the nearest),
			 * then averaged down into the face */
			struct pp_img big = { .w = aw, .h = ah, .opaque = 1 }, small;
			big.px = malloc((size_t)aw * ah * sizeof *big.px);
			if (big.px) {
				for (int y = 0; y < ah; y++)
					for (int x = 0; x < aw; x++)
						big.px[(size_t)y * aw + x] = out->px[(size_t)(fy + y * fh / ah) * w + fx + x * fw / aw];
				pp_frame = big.px;
				pp_screen.w = aw;
				pp_screen.h = ah;
				label_text(v->sv, c->e, v->sys, c->name, c->shown, c->is_dir, lab, 0, 0, aw, ah, 256);
				for (size_t n = 0; n < (size_t)aw * ah; n++) big.px[n] |= 0xFF000000u;
				if (!flip_scale_down(&big, fw, fh, &small)) {
					for (int y = 0; y < fh; y++) memcpy(out->px + (size_t)(fy + y) * w + fx, small.px + (size_t)y * fw, (size_t)fw * sizeof *small.px);
					pp_img_free(&small);
				}
				pp_img_free(&big);
			}
		}
	}
	pp_frame = keep;
	pp_screen = keep_size;
	if (x0 < 0) x0 = 0;
	if (y0 < 0) y0 = 0;
	if (x1 > w) x1 = w;
	if (y1 > h) y1 = h;
	/* drawn past the cover's place (the overlay, over the whole face; a cover larger than its window): put back there */
	const int all = cover && (base->over.px || cover->w > x1 - x0 || cover->h > y1 - y0);
	for (int y = 0; y < h; y++) {
		uint32_t *d = out->px + (size_t)y * w;
		const uint32_t *b = src->px + (size_t)y * w;
		if (y < y0 || y >= y1 || x0 >= x1) {
			if (all) memcpy(d, b, (size_t)w * sizeof *d);
			continue;
		}
		if (all) memcpy(d, b, (size_t)x0 * sizeof *d);
		for (int x = x0; x < x1; x++) d[x] = b[x] >> 24 == 255 ? d[x] | 0xFF000000u : b[x];
		if (all) memcpy(d + x1, b + x1, (size_t)(w - x1) * sizeof *d);
	}
	return 0;
}

/* Item i's quick face (c: its cart at the selected size), made now when not kept: for a cart whose own face is not made
 * yet in the middle place, its label at once (a share of a face's making: no flattening, no scaling but the cover's,
 * no model), until its face is made. Its cover once read (on the bare stand-in: the frame, the cover, the overlay),
 * else its name (on the stand-in). NULL: none (its cover not read yet, a cart of another size than its stand-in's, or
 * no memory). */
static struct fitem *flip_quick(const struct shelf_view *v, int i, const struct cart *c)
{
	const struct pp_cover *cv = c->cover;
	const int ready = cv && cv->state == PP_COVER_READY;
	if (cv && !ready && cv->state != PP_COVER_NONE) return NULL;
	const uint32_t key = flip_key(v, c, ready);
	struct fquick *slot = &g_quick[0];
	for (int q = 0; q < FLIP_QUICK; q++) {
		struct fquick *x = &g_quick[q];
		if (x->it.cart.face.px && x->it.sv == v->sv && x->it.key == key) {
			x->it.used = ++g_fl_tick;
			return &x->it;
		}
		if (x->it.used < slot->it.used) slot = x;
	}
	const struct fitem *base = flip_stand_in(v, i, ready, -1);
	if (!base || base->cw != c->w || base->ch != c->h) return NULL;
	const uint64_t t0 = us_now();
	const float k = (float)base->cart.face.w / (float)c->w;
	struct pp_img scaled = { 0 };
	const struct pp_img *cover = NULL;
	if (ready) {
		cover = &cv->sel;
		const int ww = (int)lroundf((float)(c->win_x + c->win_w) * k) - (int)lroundf((float)c->win_x * k);
		const int wh = (int)lroundf((float)(c->win_y + c->win_h) * k) - (int)lroundf((float)c->win_y * k);
		const int sw = cv->sel.w == c->win_w ? ww : (int)lroundf((float)cv->sel.w * k);
		const int sh = cv->sel.h == c->win_h ? wh : (int)lroundf((float)cv->sel.h * k);
		if (sw != cv->sel.w || sh != cv->sel.h) { /* the nearest pixel: cheap, and the face it stands in for comes soon */
			if (pp_img_scale(&cv->sel, sw, sh, 1, &scaled)) return NULL;
			cover = &scaled;
		}
	}
	quick_free(slot);
	struct fitem *it = &slot->it;
	it->cart = base->cart; /* the base's model; its faces replaced below */
	memset(&it->cart.face, 0, sizeof it->cart.face);
	memset(&it->cart.face_left, 0, sizeof it->cart.face_left);
	int failed = quick_paint(v, c, base, &base->cart.face, cover, k, &it->cart.face);
	if (!failed && base->cart.face_left.px) failed = flip_cart_mirror(&it->cart);
	pp_img_free(&scaled);
	if (failed) {
		quick_free(slot);
		return NULL;
	}
	slot->base = base;
	it->sv = v->sv;
	it->key = key;
	it->used = ++g_fl_tick;
	it->rq[0] = it->rq[1] = -1; /* never at rest in a stack: no stack pictures */
	memcpy(it->sys, base->sys, sizeof it->sys);
	g_job.jobs_us += (uint32_t)(us_now() - t0); /* in the frame's time, not a job of the gate's (flip_job_done) */
	return it;
}

void shelf_flip_counts(char *buf, size_t n)
{
	snprintf(buf, n, " stand_ins=%u stand_ins_mid=%u stand_ins_side=%u left_out=%u quick=%u quick_missed=%u", g_stood[0] + g_stood[1],
	         g_stood[0], g_stood[1], g_left_out, g_quicks, g_quick_missed);
	g_stood[0] = g_stood[1] = g_left_out = g_quicks = g_quick_missed = 0;
}

/* The cart's picture at rest in a stack (left 1), drawn at least as finely as want when the frame's time allows (else
 * as it is). drawn: the frame draws it now; a cart with none then gets one at the screen's pixels whatever the time
 * (it would be drawn turned instead, at the same cost). NULL: none (yet). */
static const struct pp_img *flip_rest(struct fitem *it, int left, int want, int drawn)
{
	if (it->rest[left].px && it->rq[left] >= want) return &it->rest[left];
	if (it->rq[left] < 0) return it->rest[left].px ? &it->rest[left] : NULL; /* could not be made: not tried again */
	int q = want;
	const int px = it->cart.face.w * it->cart.face.h;
	if (q == FLIP_REST_FINE && !flip_job_may(FJ_FINE, px, 0)) {
		if (it->rest[left].px || !drawn) return it->rest[left].px ? &it->rest[left] : NULL;
		q = FLIP_REST_FAST; /* the finer one in a frame that follows */
	}
	const uint64_t t0 = us_now();
	struct pp_img img;
	int x, y;
	const int failed = flip_render_rest(&it->cart, left, q, &img, &x, &y);
	const uint64_t us = us_now() - t0;
	flip_job_done(q == FLIP_REST_FINE ? FJ_FINE : FJ_FAST, px, us);
	if (pp_testlog)
		pp_log_event("flip_rest", "sys=%s w=%d h=%d fine=%d ok=%d us=%ld", it->sys, img.w, img.h, q == FLIP_REST_FINE, !failed, (long)us);
	if (failed) {
		it->rq[left] = -1;
		return it->rest[left].px ? &it->rest[left] : NULL;
	}
	pp_img_free(&it->rest[left]);
	it->rest[left] = img;
	it->rx[left] = x, it->ry[left] = y, it->rq[left] = q;
	return &it->rest[left];
}

/* A frame's carts as a list of draws in the order drawn (farthest first), run at the end in column parts at once
 * (bands.h): a picture darker by dim at opacity op (a face facing front, a cart at rest in a stack), or a turned cart.
 * Each draw keeps to its part's columns, so the frame is the same bytes as drawn in one go. */
enum { FLIP_OP_PIC, FLIP_OP_TURN };
#define FLIP_OPS (2 * (2 * FLIP_REACH + 1) + 2) /* the front cart's upright picture is a draw of its own */
static struct flip_op {
	int kind;
	const struct pp_img *img;  /* FLIP_OP_PIC: the picture, its top left, darker by dim, at opacity op (0..256) */
	int x, y, op;
	float dim;
	const struct flip_cart *cart; /* FLIP_OP_TURN: the cart at its pose, the left stack's face mixed in by mix */
	struct flip_pose pose;
	int mix;
} g_ops[FLIP_OPS];
static int g_nops, g_op_turns;

/* A picture darker by dim (0..1) at opacity op (0..256), its top left at (x, y), in columns [cx0, cx1) of the screen. */
static void put_dim(const struct pp_img *img, int x, int y, float dim, int op, int cx0, int cx1)
{
	const int W = pp_screen.w, H = pp_screen.h;
	const unsigned d = (unsigned)lroundf((1 - dim) * 255), o = op >= 256 ? 255 : (unsigned)(op < 0 ? 0 : op);
	if (!o) return;
	if (d >= 255) {
		pp_img_over_cols(img, x, y, op, cx0, cx1);
		return;
	}
	for (int r = y < 0 ? -y : 0; r < img->h && y + r < H; r++) {
		int a = img->span ? img->span[2 * r] : 0, b = img->span ? img->span[2 * r + 1] : img->w;
		if (x + a < cx0) a = cx0 - x;
		if (x + b > cx1) b = cx1 - x;
		(void)W;
		if (b > a) pp_row_over_dim(pp_frame + (size_t)(y + r) * W + x + a, img->px + (size_t)r * img->w + a, b - a, o, d);
	}
}

static void flip_op_pic(const struct pp_img *img, int x, int y, float dim, int op)
{
	if (g_nops >= FLIP_OPS) return;
	struct flip_op *o = &g_ops[g_nops++];
	o->kind = FLIP_OP_PIC, o->img = img, o->x = x, o->y = y, o->dim = dim, o->op = op;
}

/* The draws of part i of the screen's columns (parts of 16 px multiples). */
#define FLIP_PARTS 12
static void flip_ops_part(void *unused, int i)
{
	(void)unused;
	const int W = pp_screen.w, step = ((W + FLIP_PARTS - 1) / FLIP_PARTS + 15) / 16 * 16;
	const int x0 = i * step, x1 = x0 + step < W ? x0 + step : W;
	if (x0 >= x1) return;
	for (int k = 0; k < g_nops; k++) {
		const struct flip_op *o = &g_ops[k];
		if (o->kind == FLIP_OP_PIC) {
			put_dim(o->img, o->x, o->y, o->dim, o->op, x0, x1);
			continue;
		}
		struct flip_target tg = { pp_frame, W, pp_screen.h, W, x0, 0, x1, pp_screen.h, 0 };
		flip_draw(o->cart, &o->pose, &tg, o->mix, FLIP_Q_MOVING); /* a turned cart is a moving one */
	}
}

/* The list's draws done: at once in parts when a turned cart is among them, else in one go. */
static void flip_ops_run(void)
{
	if (g_op_turns) bands_run(flip_ops_part, NULL, FLIP_PARTS);
	else
		for (int k = 0; k < g_nops; k++) {
			const struct flip_op *o = &g_ops[k];
			put_dim(o->img, o->x, o->y, o->dim, o->op, 0, pp_screen.w);
		}
	g_nops = g_op_turns = 0;
}

/* One cart of the stacks or the middle at offset k from a (row position a + t; its look it, and under/f while its
 * cover fades in): its draws added to the list. */
static void flip_cart_at(const struct flip_row *ra, const struct flip_row *rb, float t, int k, float cy, struct fitem *it,
                         struct fitem *under, int f, int at_rest)
{
	struct flip_pose p;
	flip_pose_at(ra, rb, t, k, pp_screen.w, cy, &p);
	if (p.vis <= 0) return;
	p.x = roundf(p.x);
	p.y = roundf(p.y);
	const int op = (int)lroundf(p.vis * 256);
	const float d = (float)k - t, a = fabsf(d);
	for (int layer = under ? 0 : 1; layer < 2; layer++) {
		struct fitem *c = layer ? it : under;
		const int lop = layer && under ? op * f / 256 : op;
		if (a < 0.0005f) { /* facing front at its own size: the face as made */
			const int x = (int)p.x - c->cart.face.w / 2, y = (int)p.y - c->cart.face.h / 2;
			const struct flip_solid *s = c->cart.solid;
			flip_op_pic(&c->cart.face, x, y, 0, lop);
			if (s && s->up.px) flip_op_pic(&s->up, x + s->up_x, y + s->up_y, 0, lop);
			continue;
		}
		const int left = d < 0;
		const struct pp_img *rest = a >= 0.9995f ? flip_rest(c, left, at_rest ? FLIP_REST_FINE : FLIP_REST_FAST, 1) : NULL;
		if (rest) {
			flip_op_pic(rest, (int)p.x + c->rx[left], (int)p.y + c->ry[left], p.dim, lop);
			continue;
		}
		if (g_nops >= FLIP_OPS) continue;
		struct flip_op *o = &g_ops[g_nops++];
		o->kind = FLIP_OP_TURN;
		o->cart = &c->cart;
		o->pose = p;
		o->pose.vis = (float)lop / 256;
		o->mix = left ? (int)lroundf(fminf(1.0f, a) * 256) : 0;
		g_op_turns++;
	}
}

/* The carts around row position a + t that show (each side the stack's carts, and the one fading in or out),
 * farthest first: their offsets from a into out (at most 2 * FLIP_REACH + 1), how many. */
static int flip_order(const struct shelf_view *v, const struct flip_row *ra, const struct flip_row *rb, int a, float t, int *out)
{
	int n = 0;
	for (int k = -FLIP_REACH; k <= FLIP_REACH; k++) {
		const int i = a + k, ia = FLIP_REACH + k, ib = ia - 1;
		if (i < 0 || i >= v->n) continue;
		const float va = ra->vis[ia], vb = ib >= 0 ? rb->vis[ib] : 0;
		if (va <= 0 && (t <= 0 || vb <= 0)) continue;
		out[n++] = k;
	}
	for (int x = 1; x < n; x++) /* farthest first */
		for (int y = x; y > 0 && fabsf((float)out[y] - t) > fabsf((float)out[y - 1] - t); y--) {
			const int tmp = out[y];
			out[y] = out[y - 1];
			out[y - 1] = tmp;
		}
	return n;
}

/* What the next moves draw, made as the frame's time allows: at rest (dir 0), the faces one place past each stack and
 * the stack pictures of the carts a move by one turns (the selected cart's in both stacks); moving (dir: the way the
 * carts come from, 1 the right stack), the faces of the carts the move brings in past that stack's end and their
 * pictures there. one: stop once one is made. 1 when one was made, or one was put off for a frame that follows. */
static int flip_ahead(const struct shelf_view *v, const struct flip_row *r, int one, int dir)
{
	struct cart c;
	struct fitem *under;
	int f;
	const unsigned jobs = g_job.jobs;
	const int refused = g_job.refused;
	g_job.refused = 0;
#define FLIP_AHEAD_DONE (one && (g_job.jobs != jobs || g_job.refused))
	for (int dd = dir ? 1 : 0; dd <= FLIP_REACH && !FLIP_AHEAD_DONE; dd++)
		for (int sgn = -1; sgn <= 1 && !FLIP_AHEAD_DONE; sgn += 2) {
			if (dir && sgn != dir) continue;
			const int i = v->sel + sgn * dd;
			if (dd > r->shown[sgn > 0] + 1 || (dd == 0 && sgn > 0) || i < 0 || i >= v->n) continue;
			struct fitem *it = flip_look(v, i, &c, &under, &f);
			if (!it) continue;
			if (dd == 0) {
				flip_rest(it, 0, FLIP_REST_FINE, 0);
				if (!FLIP_AHEAD_DONE) flip_rest(it, 1, FLIP_REST_FINE, 0);
			} else if (dir) { /* at the screen's pixels: the move draws it so */
				if (!it->rest[sgn < 0].px && flip_job_may(FJ_FAST, it->cart.face.w * it->cart.face.h, 0))
					flip_rest(it, sgn < 0, FLIP_REST_FAST, 1);
			} else {
				flip_rest(it, sgn < 0, FLIP_REST_FINE, 0);
			}
		}
#undef FLIP_AHEAD_DONE
	/* Then the stand-ins of a system whose carts have colours: there is one to make for each. */
	const struct shf_entry *e = shf_entry(v->sv, v->sys);
	size_t shown;
	int is_dir;
	v->name(v->u, v->sel, &shown, &is_dir);
	for (int k = 0; !one && !dir && !is_dir && e && e->e[SHF_E_COLOURS] > 1 && k < 2 * e->e[SHF_E_COLOURS] && !g_job.refused; k++) {
		const int px = e->e[SHF_E_FRAME_W] * e->e[SHF_E_FRAME_H];
		if (flip_job_may(FJ_FLAT, px, 0) && flip_job_may(FJ_FACE, px, 0)) flip_stand_in(v, v->sel, k & 1, k / 2);
	}
	const int any = g_job.jobs != jobs || g_job.refused;
	g_job.refused |= refused;
	return any;
}

static void flip_row(const struct shelf_view *v, const struct shf_geo *g)
{
	const int W = pp_screen.w;
	const struct pp_img *back, *front, *plugged;
	slot_pics(v, &back, &front, &plugged);
	ask_pictures(v, 1);
	const int ret_dy = g_mo.ret == 1 ? (g_mo.dir == SHF_DIR_UP ? -g_mo.distance : g_mo.distance) : return_offset();
	if (back) put_img(back, slot_x(back), g->slot_y, 256);
	const float p = position(v), cy = flip_cy(v, g);
	int a = (int)floorf(p);
	float t = p - (float)a;
	if (t < 0.0005f) t = 0;
	struct flip_row ra, rb;
	flip_solve(v, a, &ra);
	if (t > 0) flip_solve(v, a + 1, &rb);
	else rb = ra;
	const int at_rest = !g_mv.active && !g_mo.ret;
	g_fl_more = 0;
	int order[2 * FLIP_REACH + 1];
	const int n = flip_order(v, &ra, &rb, a, t, order);
	const int mx = W / 2, my = (int)roundf(cy);
	if (!at_rest && !g_hide && !g_open.hide) { /* moving: the selected cart's face first, then the middle one's, before
	                                             * the stacks' take the frame's time */
		const int first[2] = { v->sel, (int)lroundf(p) };
		for (int q = 0; q < 2; q++) {
			const int i = first[q];
			if ((q && i == v->sel) || i < 0 || i >= v->n || abs(i - a) > FLIP_REACH) continue;
			struct cart c;
			struct fitem *under;
			int f;
			flip_look(v, i, &c, &under, &f);
		}
	}
	for (int q = 0; q < n; q++) {
		const int k = order[q], i = a + k;
		const float d = (float)k - t;
		struct cart c;
		struct fitem *under;
		int f;
		if (g_open.hide == SHELF_OPEN_HIDE_ALL) { /* the opening zoom's screen without carts: their covers asked only */
			cart_of(v, i, 0, &c);
			if (i == v->sel) g_drawn.sel_state = c.cover ? c.cover->state : PP_COVER_NONE;
			pp_covers_shown(c.cover);
			continue;
		}
		g_sel_cart = i == v->sel && !g_mv.active;
		g_fl_must = at_rest; /* at rest every face this frame shows: a cart is never left out */
		struct fitem *it = flip_look(v, i, &c, &under, &f);
		g_fl_must = 0;
		g_sel_cart = 0;
		if (i == v->sel) g_drawn.sel_state = c.cover ? c.cover->state : PP_COVER_NONE;
		pp_covers_shown(c.cover);
		if (i == v->sel && (g_hide || g_open.hide == SHELF_OPEN_HIDE_SEL)) continue; /* a motion or the zoom draws it */
		if (c.e && fabsf(d) < 0.9995f && (!it || g_look_before)) {
			/* the middle place (facing front, or turning between it and a stack) without its own face: its label
			 * put on its stand-in meanwhile */
			struct fitem *q = flip_quick(v, i, &c);
			if (q) {
				it = q;
				under = NULL;
				f = 256;
				g_quicks++;
			} else if (!it && (!c.cover || c.cover->state != PP_COVER_WAIT)) {
				g_quick_missed++;
			}
		}
		if (!it && c.e) { /* its face not made yet: its system's stand-in meanwhile */
			under = NULL;
			f = 256;
			it = flip_stand_in(v, i, 0, -1);
			if (it) g_stood[fabsf(d) < 1.5f ? 0 : 1]++;
			else g_left_out++;
		}
		if (!it) continue;
		if (i == v->sel && fabsf(d) < 0.0005f && ret_dy) { /* the return motion: the cart shows only on the slot's side */
			flip_ops_run(); /* the carts behind it first */
			static pp_px *save;
			static size_t save_n;
			const size_t npx = (size_t)W * (size_t)pp_screen.h;
			if (save_n != npx) {
				free(save);
				save = malloc(npx * sizeof *save);
				save_n = save ? npx : 0;
			}
			if (save) memcpy(save, pp_frame, npx * sizeof *save);
			const int w = it->cart.face.w, h = it->cart.face.h, x = mx - w / 2, y = my - h / 2 + ret_dy;
			pp_img_over(&it->cart.face, x, y, 256);
			if (it->cart.solid && it->cart.solid->up.px) pp_img_over(&it->cart.solid->up, x + it->cart.solid->up_x, y + it->cart.solid->up_y, 256);
			if (save) restore_outside(save, x, w, g_mo.clip_top, g_mo.clip_bottom, y, y + h);
			continue;
		}
		flip_cart_at(&ra, &rb, t, k, cy, it, under, f, at_rest);
	}
	flip_ops_run();
	if (front && !g_hide) put_img(front, slot_x(front), g->slot_y, 256);
	draw_lines(v, g);
	if (!g_hide && !g_open.hide && !g_open.opening && !g_mo.ret) /* the next moves' faces and pictures, as room allows */
		flip_ahead(v, &ra, 0, at_rest ? 0 : g_mv.start > 0 ? 1 : -1);
	g_drawn.pictures_in = !g_pending;
}

/* Flip's middle cart at rest: its cart at the selected size (bare: as without its cover), its face's size and its
 * top left. */
static void flip_mid(const struct shelf_view *v, int bare, struct cart *c, int *x, int *y, int *w, int *h)
{
	struct shf_geo g;
	geo(v, &g);
	g_bare = bare;
	cart_of(v, v->sel, 0, c);
	g_bare = 0;
	const float k = flip_scale_of(c->e, c->w);
	*w = (int)lroundf((float)c->w * k);
	*h = (int)lroundf((float)c->h * k);
	if (*w < 1) *w = 1;
	if (*h < 1) *h = 1;
	*x = pp_screen.w / 2 - *w / 2;
	*y = (int)roundf(flip_cy(v, &g)) - *h / 2;
}

/* A copy of a cart's face as it faces front. 0, or -1 (no memory: dst empty). */
static int front_copy(const struct flip_cart *c, struct pp_img *dst) { return c->solid ? flip_front(c, dst) : img_copy(&c->face, dst); }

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
	pp_img_free(&m->face);
	if (v->flip) { /* Flip's middle cart: its face as drawn, in its place */
		int fw, fh;
		flip_mid(v, 0, &c, &x, &y, &fw, &fh);
		struct fitem *under;
		int f;
		struct cart cc;
		g_fl_must = 1;
		struct fitem *it = flip_look(v, v->sel, &cc, &under, &f);
		g_fl_must = 0;
		if (it && front_copy(&it->cart, &m->face) == 0) fw = m->face.w, fh = m->face.h;
		const float k = (float)fw / (float)(c.w > 0 ? c.w : 1);
		m->e = c.e;
		m->sv = v->sv;
		m->x = x, m->y = y, m->w = fw, m->h = fh;
		m->wx = x + (int)lroundf((float)c.win_x * k);
		m->wy = y + (int)lroundf((float)c.win_y * k);
		m->ww = (int)lroundf((float)c.win_w * k);
		m->wh = (int)lroundf((float)c.win_h * k);
		m->frame = m->overlay = m->upright = m->cover = NULL;
		m->fit = c.e ? c.e->e[SHF_E_FIT] : SHF_FIT_FILL;
		m->anchor = c.e ? c.e->e[SHF_E_ANCHOR] : SHF_ANCHOR_CENTRE;
		m->border = 0;
	} else {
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
	m->frame = c.framed ? frame_pic(c.e, c.colour, SHF_SIZE_SEL, NULL) : NULL;
	m->upright = c.framed ? upright_pic(c.e, SHF_SIZE_SEL, NULL) : NULL;
	m->overlay = c.framed && (c.e->e[SHF_E_FLAGS] & SHF_OVERLAY) ? pack_pic(THM_ITEM_OVERLAY, c.e->frame_key, SHF_SIZE_SEL, NULL) : NULL;
	m->cover = c.cover && c.cover->state == PP_COVER_READY ? &c.cover->sel : NULL;
	m->fit = m->cover ? c.cover->fit : c.e ? c.e->e[SHF_E_FIT] : SHF_FIT_FILL;
	m->anchor = m->cover ? c.cover->anchor : c.e ? c.e->e[SHF_E_ANCHOR] : SHF_ANCHOR_CENTRE;
	m->border = c.framed ? 0 : v->sv->v[SHF_BORDER];
	}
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
	if (d == SHF_AUTO && m->dir == SHF_DIR_DOWN && m->front) {
		/* Down into a slot with a front lip: until the cart is seated, its bottom edge a third of the way from the
		 * lip's top edge (the strip's first row drawn at half opacity or more) to the strip's bottom. */
		int lip = 0;
		while (lip < m->front->h) {
			const uint32_t *row = m->front->px + (size_t)lip * m->front->w;
			int x = 0;
			while (x < m->front->w && (row[x] >> 24) < 128) x++;
			if (x < m->front->w) break;
			lip++;
		}
		d = m->slot_y + lip + (m->front->h - lip) / 3 - (m->y + m->h);
	} else if (d == SHF_AUTO) { /* until its cover window is past the slot's mouth */
		d = m->dir == SHF_DIR_DOWN ? m->clip_bottom - m->wy : m->wy + m->wh - m->clip_top;
	}
	m->distance = d > 0 ? d : 0;
}

/* The zoom's picture of the cart: its rows as pp_frame holds them now (the screen at rest: frame, cover or label,
 * overlay), and which of its pixels are the cart's (the frame's or its overlay's at half opacity
 * or more, and the cover window; a bare cover: all). Nothing is read or decoded. */
static void zoom_sprite(struct motion *m)
{
	const int W = pp_screen.w, H = pp_screen.h;
	if (m->w < 1 || m->h < 1 || m->x < 0 || m->y < 0 || m->x + m->w > W || m->y + m->h > H) return;
	m->sprite = malloc((size_t)m->w * (size_t)m->h * sizeof *m->sprite);
	m->sprite_in = malloc((size_t)m->w * (size_t)m->h);
	if (!m->sprite || !m->sprite_in) {
		free(m->sprite);
		free(m->sprite_in);
		m->sprite = NULL;
		m->sprite_in = NULL;
		return;
	}
	const struct pp_img *f = m->frame && m->frame->w == m->w && m->frame->h == m->h ? m->frame : NULL;
	const struct pp_img *o = m->overlay && m->overlay->w == m->w && m->overlay->h == m->h ? m->overlay : NULL;
	/* A bare cart: the picture in its window where it keeps its transparency and nothing is drawn round it (a disc, a
	 * contained label: its pixels at half opacity or more), else the window within its runs (rounded corners). */
	const struct pp_img *pic = NULL;
	int px = 0, py = 0;
	const struct spans *sp = NULL;
	if (!m->frame) {
		const struct pp_img *lab = m->e && !m->is_dir ? pack_pic(THM_ITEM_LABEL, m->e->label_key, SHF_SIZE_SEL, NULL) : NULL;
		const struct pp_img *c = m->cover ? m->cover : lab;
		if (c && !c->opaque && c->w <= m->ww && c->h <= m->wh && (!m->cover || m->fit == SHF_FIT_CONTAIN || (c->w == m->ww && c->h == m->wh))) {
			pic = c;
			place_in(c, m->anchor, m->wx, m->wy, m->ww, m->wh, &px, &py);
			if (m->cover && m->fit != SHF_FIT_CONTAIN) px = m->wx, py = m->wy;
		}
		sp = cart_spans(m->e, 0, 0, m->ww, m->wh);
	}
	for (int y = 0; y < m->h; y++) {
		memcpy(m->sprite + (size_t)y * m->w, pp_frame + (size_t)(m->y + y) * W + m->x, (size_t)m->w * sizeof *m->sprite);
		for (int x = 0; x < m->w; x++) {
			const size_t i = (size_t)y * m->w + x;
			const int wxr = x - (m->wx - m->x), wyr = y - (m->wy - m->y);
			const int in_window = wxr >= 0 && wxr < m->ww && wyr >= 0 && wyr < m->wh;
			int in;
			if (m->face.px && m->face.w == m->w && m->face.h == m->h) {
				in = (m->face.px[i] >> 24) >= 128;
			} else if (m->frame) {
				in = in_window || (f && (f->px[i] >> 24) >= 128) || (o && (o->px[i] >> 24) >= 128);
			} else if (pic) {
				const int qx = m->x + x - px, qy = m->y + y - py;
				in = qx >= 0 && qy >= 0 && qx < pic->w && qy < pic->h && (pic->px[(size_t)qy * pic->w + qx] >> 24) >= 128;
			} else {
				in = !in_window || !sp || (wxr >= sp->lo[wyr] && wxr < sp->hi[wyr]);
			}
			m->sprite_in[i] = (uint8_t)in;
		}
	}
}

void shelf_motion_begin(const struct shelf_view *v)
{
	g_mv.active = 0;
	motion_from(v, &g_mo);
	g_mo.kind = shelf_launch_kind(v, &g_mo.ms);
	g_mo.label_name = v->sv->v[SHF_LABEL_NAME];
	/* The first motion frame starts from the screen at rest: the cart where it stands. */
	g_mo.px = g_mo.x, g_mo.py = g_mo.y, g_mo.pw = g_mo.w, g_mo.ph = g_mo.h;
	free(g_mo.sprite);
	free(g_mo.sprite_in);
	g_mo.sprite = NULL;
	g_mo.sprite_in = NULL;
	if (g_mo.kind == SHF_LAUNCH_ZOOM) zoom_sprite(&g_mo);
	g_mo.on = 1;
}

/* The cart (frame, then its cover or default label) with its top left at (x, y). */
static void motion_cart(int x, int y)
{
	const struct motion *m = &g_mo;
	const int dx = x - m->x, dy = y - m->y;
	if (m->face.px) { /* Flip's face, as drawn at rest */
		pp_img_over(&m->face, x, y, 256);
		return;
	}
	if (m->frame) pp_img_over(m->frame, x, y, 256);
	else if (m->border) {
		const int b = m->border;
		pp_fill(x, y, m->w, b, ROLE.border);
		pp_fill(x, y + m->h - b, m->w, b, ROLE.border);
		pp_fill(x, y + b, b, m->h - 2 * b, ROLE.border);
		pp_fill(x + m->w - b, y + b, b, m->h - 2 * b, ROLE.border);
	}
	g_spans = cart_spans(m->e, 0, m->frame != NULL, m->ww, m->wh);
	if (m->cover) draw_cover_in(m->cover, m->fit, m->anchor, m->wx + dx, m->wy + dy, m->ww, m->wh, 256);
	else draw_label(m->sv, m->e, 0, m->sys, m->name, strlen(m->name), m->is_dir, m->wx + dx, m->wy + dy, m->ww, m->wh, 256);
	g_spans = NULL;
	if (m->overlay) pp_img_over(m->overlay, x, y, 256);
	if (m->upright) pp_img_over(m->upright, x + m->e->e[SHF_E_UPRIGHT_X], y + m->e->e[SHF_E_UPRIGHT_Y], 256);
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

/* The zoom grows the cart to at most this many times its selected size (and never past the screen): its pictures are
 * held at that size, and much beyond it a nearest-pixel enlargement turns coarse. */
#define ZOOM_MAX_NUM 3
#define ZOOM_MAX_DEN 2

/* Columns [c0, c1) of a strip picture at (x, y), blended over pp_frame. */
static void strip_cols(const struct pp_img *img, int x, int y, int c0, int c1)
{
	const int W = pp_screen.w, H = pp_screen.h;
	if (!img || !img->px) return;
	if (c0 < x) c0 = x;
	if (c1 > x + img->w) c1 = x + img->w;
	if (c0 < 0) c0 = 0;
	if (c1 > W) c1 = W;
	for (int r = y < 0 ? 0 : y; r < y + img->h && r < H; r++) {
		int a = c0, b = c1;
		const int sa = x + img->span[2 * (r - y)], sb = x + img->span[2 * (r - y) + 1];
		if (sa > a) a = sa;
		if (sb < b) b = sb;
		if (a < b) pp_row_over(pp_frame + (size_t)r * W + a, img->px + (size_t)(r - y) * img->w + (a - x), b - a, 255);
	}
}

/* Rows [y0, y1) x columns [x0, x1) of under back into pp_frame. */
static void restore_rect(const pp_px *under, int x0, int y0, int x1, int y1)
{
	const int W = pp_screen.w, H = pp_screen.h;
	if (x0 < 0) x0 = 0;
	if (y0 < 0) y0 = 0;
	if (x1 > W) x1 = W;
	if (y1 > H) y1 = H;
	for (int r = y0; r < y1 && x1 > x0; r++)
		memcpy(pp_frame + (size_t)r * W + x0, under + (size_t)r * W + x0, (size_t)(x1 - x0) * sizeof *pp_frame);
}

static void dirty_add(int x0, int y0, int x1, int y1)
{
	struct motion *m = &g_mo;
	if (x1 <= x0 || y1 <= y0) return;
	if (m->dx1 <= m->dx0) {
		m->dx0 = x0, m->dy0 = y0, m->dx1 = x1, m->dy1 = y1;
		return;
	}
	if (x0 < m->dx0) m->dx0 = x0;
	if (y0 < m->dy0) m->dy0 = y0;
	if (x1 > m->dx1) m->dx1 = x1;
	if (y1 > m->dy1) m->dy1 = y1;
}

/* A frame of the launch's motion. pp_frame holds the last frame shown (at first the screen at rest), so only what
 * moves is drawn: the part the cart left and the part it covers now, copied back from under, then the cart over it
 * (insert: in its columns down to the slot strip, with the slot's front over them; zoom: the cart as it was at rest,
 * enlarged). */
void shelf_motion_draw(const pp_px *under, int elapsed)
{
	struct motion *m = &g_mo;
	const int W = pp_screen.w, H = pp_screen.h;
	m->dx0 = m->dy0 = m->dx1 = m->dy1 = 0;
	if (!m->on) {
		memcpy(pp_frame, under, (size_t)W * (size_t)H * sizeof *pp_frame);
		dirty_add(0, 0, W, H);
		return;
	}
	float t = m->ms > 0 ? (float)elapsed / (float)m->ms : 1;
	if (t > 1) t = 1;
	if (t < 0) t = 0;
	const float e = shelf_ease(m->ease, t);
	if (m->kind == SHF_LAUNCH_ZOOM) {
		/* The whole cart grows about its centre, to ZOOM_MAX times its size or as far as the screen allows, moved
		 * back onto the screen where it would leave it. */
		if (!m->sprite) return;
		int kw = m->w * ZOOM_MAX_NUM / ZOOM_MAX_DEN, kh = m->h * ZOOM_MAX_NUM / ZOOM_MAX_DEN;
		if (kw > W) {
			kh = (int)((int64_t)kh * W / kw);
			kw = W;
		}
		if (kh > H) {
			kw = (int)((int64_t)kw * H / kh);
			kh = H;
		}
		if (kw < m->w || kh < m->h) kw = m->w, kh = m->h;
		const int cw = (int)(m->w + (kw - m->w) * e + 0.5f), ch = (int)(m->h + (kh - m->h) * e + 0.5f);
		int x = m->x + m->w / 2 - cw / 2, y = m->y + m->h / 2 - ch / 2;
		if (x < 0) x = 0;
		if (y < 0) y = 0;
		if (x + cw > W) x = W - cw;
		if (y + ch > H) y = H - ch;
		/* Back from under: where the cart was and is now, and the slot strip's rows below them (its front then drawn
		 * again over those columns). */
		const int x0 = x < m->px ? x : m->px, y0 = y < m->py ? y : m->py;
		const int x1 = x + cw > m->px + m->pw ? x + cw : m->px + m->pw, y1 = y + ch > m->py + m->ph ? y + ch : m->py + m->ph;
		restore_rect(under, x0, y0, x1, y1);
		dirty_add(x0, y0, x1, y1);
		if (m->front && y1 > m->slot_y && y0 < m->slot_y + m->front->h) {
			restore_rect(under, x0, m->slot_y, x1, m->slot_y + m->front->h);
			dirty_add(x0, m->slot_y, x1, m->slot_y + m->front->h);
			strip_cols(m->front, slot_x(m->front), m->slot_y, x0, x1);
		}
		for (int r = y < 0 ? 0 : y; r < y + ch && r < H; r++) { /* nearest pixel, the cart's pixels only */
			const int sy = (int)((int64_t)(r - y) * m->h / ch);
			const pp_px *src = m->sprite + (size_t)sy * m->w;
			const uint8_t *in = m->sprite_in + (size_t)sy * m->w;
			pp_px *d = pp_frame + (size_t)r * W;
			for (int c = x < 0 ? 0 : x; c < x + cw && c < W; c++) {
				const int sx = (int)((int64_t)(c - x) * m->w / cw);
				if (in[sx]) d[c] = src[sx];
			}
		}
		m->px = x, m->py = y, m->pw = cw, m->ph = ch;
		return;
	}
	/* insert: the cart slides by the distance, into the slot; seated, the plugged picture in the front's place. */
	const int d = (int)((float)m->distance * e + 0.5f);
	const int y = m->y + (m->dir == SHF_DIR_UP ? -d : d);
	const struct pp_img *front = t >= 1 && m->plugged ? m->plugged : m->front;
	int y0 = y < m->py ? y : m->py, y1 = y + m->h > m->py + m->ph ? y + m->h : m->py + m->ph;
	if (y0 < m->clip_top) y0 = m->clip_top;
	if (y1 > m->clip_bottom) y1 = m->clip_bottom;
	/* Back from under (the screen without the cart and the slot's front): the rows the cart was and is in, and the
	 * strip's rows under the front drawn again (all of the strip when the plugged picture replaces the front). */
	const int all = front && front == m->plugged && front != m->front;
	const int c0 = all ? 0 : m->x, c1 = all ? W : m->x + m->w;
	restore_rect(under, m->x, y0, m->x + m->w, y1);
	dirty_add(m->x, y0, m->x + m->w, y1);
	if (front) {
		restore_rect(under, c0, m->slot_y, c1, m->slot_y + front->h);
		dirty_add(c0, m->slot_y, c1, m->slot_y + front->h);
	}
	motion_cart(m->x, y);
	restore_outside(under, m->x, m->w, m->clip_top, m->clip_bottom, y, y + m->h);
	if (front) strip_cols(front, slot_x(front), m->slot_y, c0, c1);
	m->py = y, m->ph = m->h;
}

int shelf_motion_rect(int *x, int *y, int *w, int *h)
{
	const struct motion *m = &g_mo;
	int x0 = m->dx0 < 0 ? 0 : m->dx0, y0 = m->dy0 < 0 ? 0 : m->dy0;
	int x1 = m->dx1 > pp_screen.w ? pp_screen.w : m->dx1, y1 = m->dy1 > pp_screen.h ? pp_screen.h : m->dy1;
	if (x1 <= x0 || y1 <= y0) return 0;
	*x = x0, *y = y0, *w = x1 - x0, *h = y1 - y0;
	return 1;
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
	pp_img_free(&m.face);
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

/* ---- the opening zoom (shelf.h) ---- */

void shelf_open_hide(int what) { g_open.hide = what; }

void shelf_open_begin(int label_ms)
{
	memset(&g_open, 0, sizeof g_open);
	g_open.opening = 1;
	g_open.label_ms = label_ms;
}

void shelf_open_label(uint64_t t0) { g_open.label_t0 = t0; }

int shelf_open_end(int landed)
{
	g_open.opening = 0;
	g_open.hide = SHELF_OPEN_SHOW;
	g_open.handover = ms_now();
	if (!landed) { /* the Shelf drawn now: everything in by now whole */
		g_open.whole_before = g_open.handover;
		g_stale = 1;
		return 0;
	}
	/* A cover in after the side carts' screen was made: the landing frame showed its default label, and it fades in
	 * from now, which only a frame drawn next shows. */
	return pp_covers_in_since(g_open.whole_before);
}

/* The flat pictures the carts of what (shelf.h SHELF_PREP_*) are drawn with, made one a call: 1 when one was made, 0
 * when each is kept or cannot be made yet (the Shelf draws that cart by layers, as it would). */
int shelf_open_prepare(const struct shelf_view *v, int what)
{
	if (!v->sv || v->n <= 0) return 0;
	g_frame_ms = ms_now();
	/* Covers in by now are drawn whole in the side carts' screen to come; one that comes after that screen fades in
	 * from the hand-over (the landing frame showed its default label). */
	if (what == SHELF_PREP_SIDES) g_open.whole_before = g_frame_ms;
	if (v->flip) { /* Flip: the stacks' faces and pictures at rest, or what the next move draws: one job a call, as the
	                * frame's time allows (1 also when one is put off) */
		struct flip_row r;
		flip_solve(v, v->sel, &r);
		if (what != SHELF_PREP_SIDES) return flip_ahead(v, &r, 1, 0);
		const unsigned jobs = g_job.jobs;
		const int refused = g_job.refused;
		g_job.refused = 0;
		for (int k = -FLIP_REACH; k <= FLIP_REACH && g_job.jobs == jobs && !g_job.refused; k++) {
			const int i = v->sel + k;
			if (!k || i < 0 || i >= v->n || r.vis[FLIP_REACH + k] <= 0) continue;
			struct cart c;
			struct fitem *under;
			int f;
			struct fitem *it = flip_look(v, i, &c, &under, &f);
			if (it) flip_rest(it, k < 0, FLIP_REST_FINE, 0);
		}
		const int any = g_job.jobs != jobs || g_job.refused;
		g_job.refused |= refused;
		return any;
	}
	const int W = pp_screen.w, side_op = op_of(v->sv->v[SHF_SIDE_OPACITY]);
	int cx[2 * REACH + 1], w0[2 * REACH + 1], w1[2 * REACH + 1];
	layout(v, v->sel, cx, w0, w1);
	struct cart c;
	int made = 0;
	g_flat_budget = 1;
	if (what == SHELF_PREP_SIDES) { /* the side carts the landing frame shows (shelf_draw's first pass, at rest) */
		for (int k = -REACH; k <= REACH && !made; k++) {
			const int i = v->sel + k;
			if (!k || i < 0 || i >= v->n || cx[REACH + k] > W + LAYOUT_FAR / 4 || cx[REACH + k] < -LAYOUT_FAR / 4) continue;
			cart_of(v, i, 1, &c);
			if (cx[REACH + k] + c.w / 2 < 0 || cx[REACH + k] - c.w / 2 > W || !c.e || !c.framed || side_op >= 255) continue;
			flat_of(v, &c);
			made = !g_flat_budget;
		}
	} else { /* what the Shelf at rest makes ahead: a cart one step off the screen, and those a move by one draws */
		for (int k = -REACH; k <= REACH && !made; k++) {
			const int i = v->sel + k;
			if (!k || i < 0 || i >= v->n || cx[REACH + k] > W + LAYOUT_FAR / 4 || cx[REACH + k] < -LAYOUT_FAR / 4) continue;
			cart_of(v, i, 1, &c);
			const int x = cx[REACH + k];
			if ((x + c.w / 2 < 0 || x - c.w / 2 > W) && c.e && c.framed && x + c.w / 2 >= -c.w && x - c.w / 2 <= W + c.w) {
				flat_of(v, &c);
				made = !g_flat_budget;
			}
		}
		if (!made) made = flats_ahead(v, 1);
	}
	g_flat_budget = 0;
	return made;
}

void shelf_open_drawn(int *pictures_in, int *sel_state)
{
	*pictures_in = g_drawn.pictures_in;
	*sel_state = g_drawn.sel_state;
}

void shelf_open_probe(const struct shelf_view *v, struct shelf_open_probe *p)
{
	memset(p, 0, sizeof *p);
	if (!v->sv || v->n <= 0) return;
	const int pending = g_pending, W = pp_screen.w;
	g_pending = 0;
	ask_pictures(v, 2); /* the pictures shelf_draw asks for */
	const struct pp_img *back, *front, *plugged;
	slot_pics(v, &back, &front, &plugged);
	/* The carts the Shelf's first frame shows at rest: each whose box reaches the screen. */
	struct cart c;
	if (v->flip) { /* Flip: the carts the stacks and the middle show at rest */
		struct flip_row r;
		flip_solve(v, v->sel, &r);
		for (int k = -FLIP_REACH; k <= FLIP_REACH; k++) {
			const int i = v->sel + k;
			if (i < 0 || i >= v->n || r.vis[FLIP_REACH + k] <= 0) continue;
			cart_of(v, i, 0, &c);
			const int st = c.cover ? c.cover->state : PP_COVER_NONE;
			pp_covers_shown(c.cover);
			p->on_screen++;
			if (st != PP_COVER_WAIT) p->in++;
			if (!k) {
				p->sel_state = st;
				p->sel_ready_ms = st == PP_COVER_READY ? c.cover->ready_ms : 0;
			}
		}
		p->pictures_in = !g_pending;
		g_pending = pending | g_pending;
		return;
	}
	int cx[2 * REACH + 1], w0[2 * REACH + 1], w1[2 * REACH + 1];
	layout(v, v->sel, cx, w0, w1);
	for (int k = -REACH; k <= REACH; k++) {
		const int i = v->sel + k, w = k ? w1[REACH + k] : w0[REACH];
		if (i < 0 || i >= v->n || cx[REACH + k] > W + LAYOUT_FAR / 4 || cx[REACH + k] < -LAYOUT_FAR / 4) continue;
		if (cx[REACH + k] + w / 2 < 0 || cx[REACH + k] - w / 2 > W) continue;
		cart_of(v, i, k ? 1 : 0, &c);
		const int st = c.cover ? c.cover->state : PP_COVER_NONE; /* a folder: no cover to wait for */
		pp_covers_shown(c.cover);
		p->on_screen++;
		if (st != PP_COVER_WAIT) p->in++;
		if (!k) {
			p->sel_state = st;
			p->sel_ready_ms = st == PP_COVER_READY ? c.cover->ready_ms : 0;
		}
	}
	p->pictures_in = !g_pending;
	g_pending = pending | g_pending;
}

void shelf_open_rest(const struct shelf_view *v, int bare, int *x, int *y, int *w, int *h)
{
	struct cart c;
	if (v->flip) {
		flip_mid(v, bare, &c, x, y, w, h);
		return;
	}
	g_bare = bare;
	rest_cart(v, &c, x, y);
	g_bare = 0;
	*w = c.w;
	*h = c.h;
}

/* A copy of src (its pixels, rows' spans and whole runs). 0, or -1 (no memory: dst empty). */
static int img_copy(const struct pp_img *src, struct pp_img *dst)
{
	memset(dst, 0, sizeof *dst);
	const size_t n = (size_t)src->w * (size_t)src->h;
	dst->px = malloc(n * sizeof *dst->px);
	dst->span = src->span ? malloc((size_t)src->h * 2 * sizeof *dst->span) : NULL;
	dst->core = src->core ? malloc((size_t)src->h * 2 * sizeof *dst->core) : NULL;
	if (!dst->px || (src->span && !dst->span) || (src->core && !dst->core)) {
		pp_img_free(dst);
		return -1;
	}
	memcpy(dst->px, src->px, n * sizeof *dst->px);
	if (src->span) memcpy(dst->span, src->span, (size_t)src->h * 2 * sizeof *dst->span);
	if (src->core) memcpy(dst->core, src->core, (size_t)src->h * 2 * sizeof *dst->core);
	dst->w = src->w, dst->h = src->h, dst->opaque = src->opaque;
	return 0;
}

/* Flip's middle cart as one picture in its place: its face as drawn (bare: frame and overlay only, made now). */
static int flip_open_flat(const struct shelf_view *v, int bare, struct pp_img *out, int *x, int *y)
{
	struct cart c;
	int w, h;
	flip_mid(v, bare, &c, x, y, &w, &h);
	if (!c.e) return -1;
	const int pending = g_pending;
	g_pending = 0;
	if (c.framed) {
		frame_pic(c.e, c.colour, SHF_SIZE_SEL, NULL);
		upright_pic(c.e, SHF_SIZE_SEL, NULL);
		if (c.e->e[SHF_E_FLAGS] & SHF_OVERLAY) pack_pic(THM_ITEM_OVERLAY, c.e->frame_key, SHF_SIZE_SEL, NULL);
		if (c.e->e[SHF_E_FLAGS] & SHF_MASK) pack_pic(THM_ITEM_MASK, c.e->frame_key, SHF_SIZE_SEL, NULL);
	}
	if (!c.is_dir) pack_pic(THM_ITEM_LABEL, c.e->label_key, SHF_SIZE_SEL, NULL);
	const int missing = g_pending;
	g_pending = pending | missing;
	if (missing || (!bare && c.cover && c.cover->state == PP_COVER_WAIT)) return -1;
	if (!bare) { /* the face as the Flip draws it: kept, or made now */
		struct fitem *under;
		int f;
		struct cart cc;
		g_frame_ms = ms_now();
		g_fl_must = 1;
		struct fitem *it = flip_look(v, v->sel, &cc, &under, &f);
		g_fl_must = 0;
		return it ? front_copy(&it->cart, out) : -1;
	}
	struct pp_img flat;
	const int keep_open = g_open.opening;
	g_open.opening = 1; /* pack pictures whole */
	g_bare = 1;
	int rc = flatten(v, &c, &flat);
	g_bare = 0;
	g_open.opening = keep_open;
	if (!rc) rc = pp_img_scale(&flat, w, h, v->sv->v[SHF_NEAREST], out);
	pp_img_free(&flat);
	return rc;
}

int shelf_open_flat(const struct shelf_view *v, int bare, struct pp_img *out, int *x, int *y)
{
	memset(out, 0, sizeof *out);
	if (!v->sv || v->n <= 0) return -1;
	struct cart c;
	if (v->flip) return flip_open_flat(v, bare, out, x, y);
	g_bare = bare;
	rest_cart(v, &c, x, y);
	int rc = -1;
	if (c.e && c.w > 0 && c.h > 0) {
		/* Every picture the cart draws in first: a flat picture is never made without one. */
		const int pending = g_pending;
		g_pending = 0;
		if (c.framed) {
			frame_pic(c.e, c.colour, SHF_SIZE_SEL, NULL);
			upright_pic(c.e, SHF_SIZE_SEL, NULL);
			if (c.e->e[SHF_E_FLAGS] & SHF_OVERLAY) pack_pic(THM_ITEM_OVERLAY, c.e->frame_key, SHF_SIZE_SEL, NULL);
			if (c.e->e[SHF_E_FLAGS] & SHF_MASK) pack_pic(THM_ITEM_MASK, c.e->frame_key, SHF_SIZE_SEL, NULL);
		}
		if (!c.is_dir) pack_pic(THM_ITEM_LABEL, c.e->label_key, SHF_SIZE_SEL, NULL);
		const int missing = g_pending;
		g_pending = pending | missing;
		const int waiting = !bare && c.cover && c.cover->state == PP_COVER_WAIT;
		const struct pp_img *kept = NULL;
		if (!missing && !waiting && !bare && c.framed && !g_open.opening) { /* at rest: the flat picture kept for a move */
			g_frame_ms = ms_now();
			g_flat_budget = 0;
			kept = flat_of(v, &c);
		}
		if (kept && img_copy(kept, out) == 0) {
			rc = 0;
		} else if (!missing && !waiting) {
			const int keep_open = g_open.opening;
			g_open.opening = 1; /* pack pictures whole */
			g_flat_whole = 1;
			rc = flatten(v, &c, out);
			g_flat_whole = 0;
			g_open.opening = keep_open;
		}
	}
	g_bare = 0;
	return rc;
}
