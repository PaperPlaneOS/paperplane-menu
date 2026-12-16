/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the Shelf's opening zoom and its exit back to the home (openzoom.h). */
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "carousel.h"
#include "covers.h"
#include "device_facts.h"
#include "draw.h"
#include "openzoom.h"
#include "pp.h"
#include "readahead.h"
#include "shelf_zoom.h"
#include "shelfv.h"
#include "testlog.h"
#include "ui.h"

/* The zoom and the exit draw screens into their buffers with pp_ui_draw: no frame of theirs meanwhile
 * (g_zoom_drawing). A capture of the home (home_capture) notes the selected icon drawn, and where. */
static int g_zoom_drawing;
/* A zoom or exit has ended on a frame of its own: the screen it went to is drawn once more as usual next. */
static int g_zoom_redraw;
static struct { int on, x, y; const struct pp_img *icon; } g_home_cap;

int oz_capturing(void) { return g_home_cap.on; }

void oz_captured(const struct pp_img *icon, int cx, int cy)
{
	g_home_cap.icon = icon;
	g_home_cap.x = cx;
	g_home_cap.y = cy;
}

/* Test boots: a Shelf open's line (shelf_open, shelf_open_late) still waiting for its covers. */
static struct { const struct pp_dir *d; uint64_t t0; int kind, on_screen, in_first, pending; } g_ol;

/* The covers a Shelf's screen shows, read first: from the press that opens it (a folder's first frame without the
 * zoom) until they are all in, at most OPEN_CAP_MS, the boot's read-ahead waits (readahead.h). */
#define OPEN_CAP_MS 600
static struct { const struct pp_dir *d; uint64_t t0; int on; } g_cf;

static void covers_first(const struct pp_dir *d, int on, uint64_t now, const char *why)
{
	if (on) {
		if (g_cf.d == d) return;
		g_cf.d = d;
		g_cf.t0 = now;
	} else if (!g_cf.on) {
		return;
	}
	if (g_cf.on == on) return;
	g_cf.on = on;
	if (pp_cap.readahead) pp_readahead_covers(on);
	if (pp_testlog) {
		if (on) pp_log_event("covers_first", "on");
		else pp_log_event("covers_first", "off ms=%llu why=%s", (unsigned long long)(now - g_cf.t0), why);
	}
}

/* Test boots: a key's work for the zoom or its exit, us. */
static uint64_t key_us(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

/* ---- The Shelf's opening zoom (shelfv.h SHF_OPEN_ZOOM; shelf.h, shelf_zoom.h) ----
 * A on a system in the home view's row, in a theme whose game lists are the Shelf with shelf.open = zoom, the
 * system's list read: the home's selected cart grows into the Shelf's selected cart while the home cross-fades into
 * the Shelf without its carts, over shelf.open.ms (cubic-out); the side carts fade in over OPEN_SIDE_MS (cubic-out)
 * from just before the motion's end to OPEN_SIDE_AFTER_MS after it, each with its cover if in, else its default label,
 * as the Shelf draws them. Its first frame asks for what the Shelf's first frame needs (its covers at the restored
 * place, the system's pictures): the screen it fades to is drawn by the Shelf then. The selected game's cover, once in,
 * cross-fades onto the growing cart over OPEN_LABEL_MS (until then the cart as the home shows it: its frame, the label
 * window empty). What the landing frame needs is made ahead, one costly part a frame (the side carts' flat pictures,
 * the side carts' screen, where it differs), so the landing frame is put together from it, the Shelf's first frame
 * pixel for pixel, and no frame draws the whole Shelf. If the cover is not in by the motion's end, the cart is held at
 * rest until it is, at most OPEN_CAP_MS from the press; then the Shelf (its default label). Any key ends it at once. */
/* A cart made later than this after the press (its pictures not in yet) takes over from the icon over OPEN_LABEL_MS. */
#define OPEN_TARGET_LATE_MS 60
/* The selected cover's cross-fade onto the cart (and a late cart's take-over from the icon). */
#define OPEN_LABEL_MS 100
/* The side carts' fade-in, ending this long after the motion. */
#define OPEN_SIDE_MS 150
#define OPEN_SIDE_AFTER_MS 90
/* The side carts' screen is made once their covers are in, at the latest from this long before their fade begins. */
#define OPEN_SIDE_PREP_MS 100
static struct {
	int on;
	struct pp_dir *d;
	uint64_t press_ms, t0;     /* the press; the motion's clock (one refresh back: the next frame already moves) */
	int ms;                    /* the motion's length */
	int w, h;                  /* the screen's size it was begun at */
	struct shelf_zoom z;
	struct pp_img bare, label; /* the Shelf's selected cart, bare and labelled (shelf_open_flat) */
	uint64_t target_ms;        /* when the first of them was made (the icon's cross-fade waits for one) */
	uint64_t label_t0;         /* the labelled cart's cross-fade began (0: none, its cover was in before the press) */
	int b_drawn;               /* b drawn */
	int b_media, b_pictures, b_sel; /* what it was drawn with (open_zoom_b) */
	int sides_flat;            /* the side carts' flat pictures made (shelf_open_prepare) */
	int s_state;               /* the side carts' screen: 0 not drawn, 1 drawn, 2 its differences found (in use) */
	int s_el;                  /* the motion's time it was ready at */
	int ahead_done;            /* what the Shelf at rest makes ahead, made */
	int part, rx, ry, rw, rh;  /* the last frame: drawn by parts (shelf_zoom_draw) and what changed */
	int all_in, label_done;    /* the Shelf's first frame has its covers and pictures in; the cart labelled */
	int moving;                /* the last frame was in the motion or the side carts' fade */
	int want_job;              /* a screen or a cart picture is to be made at the next frame */
	uint64_t all_in_at;        /* when the first frame's covers and pictures were all in (0: not yet) */
	uint64_t label_at, label_done_at; /* test boots: the cross-fade began, ended (0: not yet) */
	uint64_t s_at;             /* when the side carts' screen was ready (0: not yet) */
	unsigned key_us;           /* test boots: the press's work (the home's capture) */
} g_oz;

#ifdef PP_HOST
/* Host tests: PP_OPEN_FREEZE_MS holds the zoom at that time (its end frame from shelf.open.ms + OPEN_SIDE_AFTER_MS on);
 * keys still end it. PP_CLOSE_FREEZE_MS the same for the exit. */
static const char *open_freeze(void) { return getenv("PP_OPEN_FREEZE_MS"); }
static const char *close_freeze(void) { return getenv("PP_CLOSE_FREEZE_MS"); }
/* PP_OPEN_CAP_MS: the cap instead of OPEN_CAP_MS, so that a test of covers read late is not cut at the cap by a slow
 * host; the cap itself is tested with covers that never come (PP_COVERS_HOLD). */
static uint64_t open_cap_ms(void)
{
	const char *v = getenv("PP_OPEN_CAP_MS");
	return v && *v ? (uint64_t)atoi(v) : OPEN_CAP_MS;
}
#else
static const char *open_freeze(void) { return NULL; }
static const char *close_freeze(void) { return NULL; }
static uint64_t open_cap_ms(void) { return OPEN_CAP_MS; }
#endif

/* The three screens (shelf_zoom.h a, b and s: the home without its selected icon, the Shelf without its carts, without
 * its selected one), kept from one zoom (or exit) to the next at the same screen size: a new buffer's first drawing
 * faults its pages in, a few ms of a frame on the device. */
static struct { pp_px *a, *b, *s; size_t n; } g_oz_bufs;

static int open_zoom_bufs(void)
{
	const size_t n = (size_t)pp_screen.w * (size_t)pp_screen.h;
	if (g_oz_bufs.n != n) {
		free(g_oz_bufs.a);
		free(g_oz_bufs.b);
		free(g_oz_bufs.s);
		g_oz_bufs.a = malloc(n * sizeof *g_oz_bufs.a);
		g_oz_bufs.b = malloc(n * sizeof *g_oz_bufs.b);
		g_oz_bufs.s = malloc(n * sizeof *g_oz_bufs.s);
		g_oz_bufs.n = g_oz_bufs.a && g_oz_bufs.b && g_oz_bufs.s ? n : 0;
	}
	return g_oz_bufs.n ? 0 : -1;
}

static void open_zoom_free(void)
{
	shelf_zoom_free(&g_oz.z);
	pp_img_free(&g_oz.bare);
	pp_img_free(&g_oz.label);
}

static int open_zoom_elapsed(uint64_t now)
{
	const char *f = open_freeze();
	if (f) return atoi(f);
	return (int)(now - g_oz.t0);
}

/* The home's selected icon (centred on cx, cy) as the sprite's icon of z. */
static void zoom_icon(struct shelf_zoom *z, const struct pp_img *icon, int cx, int cy)
{
	z->icon = icon;
	z->ix = cx - icon->w / 2;
	z->iy = cy - icon->h / 2;
}

/* The home as on screen without its selected icon (a move held where it is) into buf; that icon and its place into z.
 * 0, or -1 (no icon). */
static int home_capture(pp_px *buf, struct shelf_zoom *z)
{
	g_home_cap.on = 1;
	g_home_cap.icon = NULL;
	cr_hide_selected(1);
	pp_px *keep = pp_frame;
	pp_frame = buf;
	pp_ui_draw();
	pp_frame = keep;
	cr_hide_selected(0);
	g_home_cap.on = 0;
	if (!g_home_cap.icon) return -1;
	zoom_icon(z, g_home_cap.icon, g_home_cap.x, g_home_cap.y);
	return 0;
}

void oz_open_begin(struct pp_dir *d)
{
	if (!oz_host_home_row() || !d) return;
	const struct shf_values *sv = cr_shelf(NULL);
	if (!sv || sv->v[SHF_OPEN] != SHF_OPEN_ZOOM) return;
	if (atomic_load(&d->state) != DIR_READY || d->list.count == 0) return; /* not read yet: the folder's own screen, as before */
	const uint64_t k0 = pp_testlog ? key_us() : 0;
	memset(&g_oz, 0, sizeof g_oz);
	if (open_zoom_bufs()) return;
	if (home_capture(g_oz_bufs.a, &g_oz.z)) return;
	const uint64_t now = pp_now_ms();
	g_oz.on = 1;
	g_oz.d = d;
	g_oz.press_ms = now;
	g_oz.t0 = now - 16;
	g_oz.ms = sv->v[SHF_OPEN_MS];
	g_oz.w = pp_screen.w;
	g_oz.h = pp_screen.h;
	g_oz.z.a = g_oz_bufs.a;
	g_oz.z.b = g_oz_bufs.b;
	g_oz.z.px0 = g_oz.z.ix, g_oz.z.py0 = g_oz.z.iy;
	g_oz.z.px1 = g_oz.z.ix + g_oz.z.icon->w, g_oz.z.py1 = g_oz.z.iy + g_oz.z.icon->h;
	g_oz.z.whole = 1;
	shelf_open_begin(OPEN_LABEL_MS);
	covers_first(d, 1, now, NULL); /* the covers its screen shows first (readahead.h) */
	if (pp_testlog) g_oz.key_us = (unsigned)(key_us() - k0);
}

static void open_zoom_stop(const char *why, int landed)
{
	if (!g_oz.on) return;
	const uint64_t now = pp_now_ms();
	if (pp_testlog) {
		const int el = (int)(now - g_oz.t0), end = g_oz.ms + OPEN_SIDE_AFTER_MS;
		const int known = g_ol.d == g_oz.d; /* its first frame's covers, counted before it asked for them (open_log_first) */
		pp_log_event("shelf_open", "kind=zoom on_screen=%d in_memory=%d all_in_ms=%lld end_ms=%llu held_ms=%d why=%s "
		             "label_ms=%lld label_done_ms=%lld sides_ms=%lld landed=%d key_us=%u",
		             known ? g_ol.on_screen : -1, known ? g_ol.in_first : -1,
		             g_oz.all_in_at ? (long long)(g_oz.all_in_at - g_oz.press_ms) : -1LL, (unsigned long long)(now - g_oz.press_ms),
		             el > end ? el - end : 0, why, g_oz.label_at ? (long long)(g_oz.label_at - g_oz.press_ms) : -1LL,
		             g_oz.label_done_at ? (long long)(g_oz.label_done_at - g_oz.press_ms) : -1LL,
		             g_oz.s_at ? (long long)(g_oz.s_at - g_oz.press_ms) : -1LL, landed, g_oz.key_us);
		/* The rest of its covers, when they come (shelf_open_late). */
		g_ol.d = g_oz.d;
		g_ol.t0 = g_oz.press_ms;
		g_ol.kind = SHF_OPEN_ZOOM;
		g_ol.pending = !g_oz.all_in_at;
	}
	g_oz.on = 0;
	open_zoom_free();
	if (shelf_open_end(landed)) g_zoom_redraw = 1;
}

static void open_zoom_end(const char *why) { open_zoom_stop(why, 0); }

/* The folder's media index as its plan is made from it (none: 0). */
static int open_zoom_media(const struct pp_dir *d) { return d->list.media_dirs ? atomic_load(&d->media_ready) : 0; }

/* A screen of the Shelf drawn into buf, leaving out what hide says (shelf.h SHELF_OPEN_*). */
static void open_zoom_screen(pp_px *buf, int hide)
{
	pp_px *keep = pp_frame;
	g_zoom_drawing = 1;
	shelf_open_hide(hide);
	pp_frame = buf;
	pp_ui_draw();
	pp_frame = keep;
	shelf_open_hide(SHELF_OPEN_SHOW);
	g_zoom_drawing = 0;
}

/* The Shelf without its carts (b) drawn, and where it differs from the home (a): 0, or -1 (no memory: the zoom ended). */
static int open_zoom_b(void)
{
	/* What it is drawn with, from its own drawing (the media index read before it, so a plan made from an older one is
	 * never taken for current): a picture, the media index or the selected cover that comes in after it differs from
	 * these, and b is drawn again (open_zoom_frame). */
	g_oz.b_media = open_zoom_media(g_oz.d);
	open_zoom_screen(g_oz_bufs.b, SHELF_OPEN_HIDE_ALL);
	shelf_open_drawn(&g_oz.b_pictures, &g_oz.b_sel);
	g_oz.b_drawn = 1;
	if (shelf_zoom_diff(&g_oz.z)) {
		open_zoom_end("memory");
		return -1;
	}
	g_oz.z.whole = 1;
	return 0;
}

static float clamp01(float f) { return f < 0 ? 0 : f > 1 ? 1 : f; }
static float cubic_out(float t) { t = clamp01(t); return 1 - (1 - t) * (1 - t) * (1 - t); }

/* A frame of the zoom into pp_frame: 1 drawn, 0 none (it has ended: the Shelf is drawn as usual). At most one of the
 * costly parts a frame, the first frame's b aside: b again, a cart picture, a side cart's flat picture, the side
 * carts' screen or its differences, a flat picture the Shelf makes ahead. */
static int open_zoom_frame(void)
{
	if (g_zoom_drawing) return 0;
	if (!g_oz.on) {
		g_oz.part = 0;
		return 0;
	}
	if (oz_host_shelf() != g_oz.d || pp_screen.w != g_oz.w || pp_screen.h != g_oz.h) {
		open_zoom_end("left");
		g_oz.part = 0;
		return 0;
	}
	struct shelf_view v;
	oz_host_view(&v);
	const struct pp_dir *d = g_oz.d;
	const uint64_t now = pp_now_ms();
	const int first = !g_oz.b_drawn;
	int job = first;
	if (first && open_zoom_b()) return 0; /* its plan made and every cover its first frame shows asked for */
#ifdef PP_HOST
	/* Host tests: time for pictures asked by b's drawing to come in before what it shows is looked at. */
	if (first && getenv("PP_OPEN_PROBE_WAIT_MS")) usleep((useconds_t)atoi(getenv("PP_OPEN_PROBE_WAIT_MS")) * 1000);
#endif
	struct shelf_open_probe p;
	shelf_open_probe(&v, &p);
	const int plan_ok = oz_host_plan_ok(d);
	const int el = open_zoom_elapsed(now);
	if (!first && (open_zoom_media(d) != g_oz.b_media || p.pictures_in != g_oz.b_pictures || p.sel_state != g_oz.b_sel)) {
		if (open_zoom_b()) return 0; /* b again: a picture, the media index or the selected cover came in */
		if (g_oz.s_state) { /* the side carts' screen is over this b: made again */
			g_oz.s_state = 0;
			g_oz.z.s = NULL;
		}
		job = 1;
	}
	/* The cart the icon turns into: labelled once its cover is in or it has none; bare meanwhile (frame and overlay:
	 * what the icon shows). The labelled cart cross-fades in from when it is made, unless its cover was in before the
	 * press (then it is the cart from the first). */
	const int final = plan_ok && p.sel_state != PP_COVER_WAIT;
	if (!job && p.pictures_in) {
		if (final && !g_oz.label.px) {
			if (shelf_open_flat(&v, 0, &g_oz.label, &g_oz.z.lx, &g_oz.z.ly) == 0) {
				g_oz.z.label = &g_oz.label;
				const int before = p.sel_state != PP_COVER_READY || !p.sel_ready_ms || p.sel_ready_ms <= g_oz.press_ms;
				g_oz.label_t0 = before ? 0 : now;
				shelf_open_label(g_oz.label_t0);
				g_oz.label_at = now;
			}
			job = 1;
		} else if (!final && !g_oz.bare.px && !g_oz.label.px) {
			if (shelf_open_flat(&v, 1, &g_oz.bare, &g_oz.z.bx, &g_oz.z.by) == 0) g_oz.z.bare = &g_oz.bare;
			job = 1;
		}
		if (!g_oz.target_ms && (g_oz.label.px || g_oz.bare.px)) g_oz.target_ms = now;
	}
	g_oz.all_in = plan_ok && p.pictures_in && p.in == p.on_screen;
	/* The side carts' screen, made ahead: once the covers on screen are in, or late enough (not while held: host
	 * tests), first their flat pictures, then the screen, then where it differs from b; then what the Shelf at rest
	 * makes ahead for a move. */
	const int side_from = g_oz.ms + OPEN_SIDE_AFTER_MS - OPEN_SIDE_MS;
	const int sides_due = plan_ok && p.pictures_in && (g_oz.label.px || g_oz.bare.px) &&
	                      (g_oz.all_in || (!open_freeze() && el >= side_from - OPEN_SIDE_PREP_MS));
	if (!job && sides_due && g_oz.s_state < 2) {
		if (!g_oz.sides_flat) {
			if (shelf_open_prepare(&v, SHELF_PREP_SIDES)) job = 1;
			else g_oz.sides_flat = 1;
		}
		if (!job && g_oz.sides_flat && !g_oz.s_state) {
			open_zoom_screen(g_oz_bufs.s, SHELF_OPEN_HIDE_SEL);
			g_oz.s_state = 1;
			job = 1;
		} else if (!job && g_oz.s_state == 1) {
			g_oz.z.s = g_oz_bufs.s;
			if (shelf_zoom_side_diff(&g_oz.z)) {
				open_zoom_end("memory");
				return 0;
			}
			g_oz.s_state = 2;
			g_oz.s_el = el;
			g_oz.s_at = now;
			job = 1;
		}
	}
	if (!job && g_oz.s_state == 2 && !g_oz.ahead_done && !open_freeze()) {
		if (shelf_open_prepare(&v, SHELF_PREP_AHEAD)) job = 1;
		else g_oz.ahead_done = 1;
	}
	shelf_open_rest(&v, 1, &g_oz.z.rx, &g_oz.z.ry, &g_oz.z.rw, &g_oz.z.rh);
	/* The labelled cart's share of the cart, and the cart's of the sprite when it was made late (the icon until then). */
	float ramp = 1;
	if (!g_oz.target_ms) ramp = 0;
	else if (g_oz.target_ms > g_oz.press_ms + OPEN_TARGET_LATE_MS && !open_freeze())
		ramp = clamp01((float)(now - g_oz.target_ms) / (float)OPEN_LABEL_MS);
	const int label_w = !g_oz.label.px ? 0 : !g_oz.label_t0 ? 256 : (int)(256 * clamp01((float)(now - g_oz.label_t0) / (float)OPEN_LABEL_MS) + 0.5f);
	g_oz.label_done = g_oz.label.px && label_w >= 256 && ramp >= 1;
	const int cart_due = final ? !g_oz.label.px : !g_oz.bare.px && !g_oz.label.px;
	g_oz.want_job = (plan_ok && p.pictures_in && cart_due) || (sides_due && g_oz.s_state < 2) ||
	                (g_oz.s_state == 2 && !g_oz.ahead_done && !open_freeze());
	if (g_oz.all_in && !g_oz.all_in_at) g_oz.all_in_at = now;
	if (g_oz.all_in) covers_first(d, 0, now, "all_in");
	else if (now >= g_oz.press_ms + open_cap_ms()) covers_first(d, 0, now, "cap");
	if (g_oz.label_done && !g_oz.label_done_at) g_oz.label_done_at = now;
	const int done = g_oz.label_done;
	/* The side carts' share: from side_from (or when their screen was ready, if later) over OPEN_SIDE_MS. */
	int side = 0, sides_done = 0;
	if (g_oz.s_state == 2) {
		const int from = open_freeze() || g_oz.s_el < side_from ? side_from : g_oz.s_el;
		const int sel = el - from;
		side = el < from ? 0 : (int)(256 * cubic_out((float)sel / (float)OPEN_SIDE_MS) + 0.5f);
		sides_done = sel + 8 >= OPEN_SIDE_MS; /* within half a refresh of its end: the end */
		if (sides_done) side = 256;
	}
	if (!open_freeze() && now >= g_oz.press_ms + open_cap_ms() && el + 8 >= g_oz.ms && !(done && sides_done)) {
		open_zoom_end(done ? "sides" : "cap");
		return 0; /* the Shelf drawn now as usual */
	}
	const int landing = el + 8 >= g_oz.ms && done && sides_done;
	g_oz.moving = el < g_oz.ms || (g_oz.s_state == 2 && !sides_done);
	/* The motion (cubic-out, as the theme's moves; held at its end while the cart waits for its label). The icon
	 * gives way to the cart from the first frame, or as soon as the cart is made (over OPEN_LABEL_MS) when its
	 * pictures came later. Within half a refresh of the motion's end its frame is the end frame. */
	const float e = el + 8 >= g_oz.ms ? 1 : cubic_out((float)el / (float)(g_oz.ms > 0 ? g_oz.ms : 1));
	const int icon_w = 256 - (int)(256 * e * ramp + 0.5f), bg = (int)(256 * e + 0.5f);
	shelf_zoom_draw(&g_oz.z, e, bg, side, icon_w, label_w, &g_oz.rx, &g_oz.ry, &g_oz.rw, &g_oz.rh);
	g_oz.part = 1;
	if (landing && !open_freeze()) { /* this frame is the Shelf's first: the zoom ends here */
		/* A side cover in after the side carts' screen was made shows its default label here: the Shelf is drawn
		 * next, and the cover fades in from now. */
		if (!g_oz.all_in_at || g_oz.all_in_at > g_oz.s_at) g_zoom_redraw = 1;
		open_zoom_stop("ready", 1);
	}
	return 1;
}

/* -1: no zoom; else 1 while its frames move (the motion, the cart's cross-fades, the side carts' fade, a screen or
 * picture to make), 0 while it holds for its cover. */
int oz_open_animating(void)
{
	if (!g_oz.on) return -1;
	if ((g_oz.label.px && !g_oz.label_done) || g_oz.want_job) return 1;
	return !open_freeze() && g_oz.moving;
}

/* ---- The exit back to the home (shelf.open = zoom) ----
 * B from a system's Shelf (its top folder) back to the home view's row: the opening zoom backwards. The side carts
 * fade out over CLOSE_SIDE_MS while the selected cart shrinks back to its place in the home's row and the home fades
 * in, over the motion's length (shelf.open.ms * 4 / 5, cubic-out). The home's cart for the system shows the game the
 * list was left on: when that game's cover is in memory and the cart does not show it yet, its labelled cart is made
 * from it then, so nothing changes on the cart when it lands. Its screens are made at the key (the Shelf without its
 * carts and without its selected one, where they differ, the selected cart's picture) and at the first frame (the
 * home without its selected icon, where it differs); every frame after is put together from them, and the last is the
 * home's own frame, pixel for pixel. Any key ends it at once, then acts. */
#define CLOSE_SIDE_MS 100
static struct {
	int on;
	struct pp_dir *d;          /* the system left */
	uint64_t press_ms, t0;     /* the key; the motion's clock (one refresh back: the next frame already moves) */
	int ms, w, h;
	struct shelf_zoom z;
	struct pp_img label;       /* the Shelf's selected cart as shown (shelf_open_flat) */
	struct pp_img cover;       /* the selected game's cover (its selected size), for the home's cart; none: not made */
	int cover_fit, cover_anchor;
	int a_drawn;               /* the home without its selected icon drawn (the first frame) */
	int label_due;             /* the home's cart is to be made from the cover (the second frame); the icon waits */
	int part, rx, ry, rw, rh;  /* the last frame's part changed */
	int frames;
	unsigned key_us;           /* test boots: the key's work (the Shelf's screens) */
} g_cz;

static void close_zoom_free(void)
{
	shelf_zoom_free(&g_cz.z);
	pp_img_free(&g_cz.label);
	pp_img_free(&g_cz.cover);
}

static void close_zoom_end(const char *why)
{
	if (!g_cz.on) return;
	if (pp_testlog)
		pp_log_event("shelf_close", "kind=zoom ms=%d end_ms=%llu frames=%d why=%s key_us=%u", g_cz.ms,
		             (unsigned long long)(pp_now_ms() - g_cz.press_ms), g_cz.frames, why, g_cz.key_us);
	g_cz.on = 0;
	g_zoom_redraw = 1; /* the home drawn once more as usual (its labels' results taken in, the row kept) */
	close_zoom_free();
}

void oz_close_begin(struct pp_dir *d)
{
	const struct shf_values *sv = cr_shelf(NULL);
	if (!sv || sv->v[SHF_OPEN] != SHF_OPEN_ZOOM || !cr_shown() || open_zoom_bufs()) return;
	struct shelf_view v;
	oz_host_view(&v);
	if (v.n <= 0) return;
	const uint64_t k0 = pp_testlog ? key_us() : 0;
	memset(&g_cz, 0, sizeof g_cz);
	g_cz.d = d;
	g_cz.w = pp_screen.w;
	g_cz.h = pp_screen.h;
	g_cz.z.a = g_oz_bufs.a;
	g_cz.z.b = g_oz_bufs.b;
	g_cz.z.s = g_oz_bufs.s;
	/* The Shelf as on screen in parts: without its carts (b), without its selected one (s), that cart's picture. */
	open_zoom_screen(g_oz_bufs.b, SHELF_OPEN_HIDE_ALL);
	open_zoom_screen(g_oz_bufs.s, SHELF_OPEN_HIDE_SEL);
	if (shelf_open_flat(&v, 0, &g_cz.label, &g_cz.z.lx, &g_cz.z.ly) || shelf_zoom_side_diff(&g_cz.z)) {
		close_zoom_free();
		return;
	}
	g_cz.z.label = &g_cz.label;
	shelf_open_rest(&v, 1, &g_cz.z.rx, &g_cz.z.ry, &g_cz.z.rw, &g_cz.z.rh);
	/* The game left on: its cover, for the home's cart (made at the first frame). */
	const struct pp_cover *cv = pp_covers_get(v.sel);
	if (cv && cv->state == PP_COVER_READY) {
		const struct pp_img *src = &cv->sel;
		const size_t n = (size_t)src->w * (size_t)src->h;
		g_cz.cover.px = malloc(n * sizeof *g_cz.cover.px);
		if (g_cz.cover.px) {
			memcpy(g_cz.cover.px, src->px, n * sizeof *g_cz.cover.px);
			g_cz.cover.w = src->w, g_cz.cover.h = src->h, g_cz.cover.opaque = src->opaque;
			g_cz.cover_fit = cv->fit;
			g_cz.cover_anchor = cv->anchor;
		}
	}
	const uint64_t now = pp_now_ms();
	g_cz.on = 1;
	g_cz.press_ms = now;
	g_cz.t0 = now - 16;
	g_cz.ms = sv->v[SHF_OPEN_MS] * 4 / 5;
	g_cz.z.whole = 1;
	if (pp_testlog) g_cz.key_us = (unsigned)(key_us() - k0);
}

/* The home's cart for the system left, from the cover kept at the key (oz_host_home_label). */
static int close_zoom_label(int make)
{
	return oz_host_home_label(g_cz.d, &g_cz.cover, g_cz.cover_fit, g_cz.cover_anchor, make);
}

/* The home's selected icon as it lands, and its place; 0 none. */
static int close_zoom_icon(void)
{
	int cx, cy;
	const struct pp_img *icon = oz_host_home_icon(&cx, &cy);
	if (!icon) return 0;
	zoom_icon(&g_cz.z, icon, cx, cy);
	return 1;
}

static int close_zoom_elapsed(uint64_t now)
{
	const char *f = close_freeze();
	if (f) return atoi(f);
	return (int)(now - g_cz.t0);
}

/* A frame of the exit into pp_frame: 1 drawn, 0 none (ended: the home is drawn as usual). */
static int close_zoom_frame(void)
{
	if (g_zoom_drawing) return 0;
	if (!g_cz.on) {
		g_cz.part = 0;
		return 0;
	}
	if (!oz_host_home_row() || pp_screen.w != g_cz.w || pp_screen.h != g_cz.h) {
		close_zoom_end("left");
		g_cz.part = 0;
		return 0;
	}
	const uint64_t now = pp_now_ms();
	int job = 0;
	if (!g_cz.a_drawn) { /* the home without its selected cart and where it is (its cart made at the next frame) */
		g_cz.label_due = close_zoom_label(0);
		job = 1;
		g_zoom_drawing = 1; /* the exit runs: no frame of it in this drawing */
		const int no_icon = home_capture(g_oz_bufs.a, &g_cz.z);
		g_zoom_drawing = 0;
		g_cz.a_drawn = 1;
		if (no_icon || shelf_zoom_diff(&g_cz.z)) {
			close_zoom_end("memory");
			g_cz.part = 0;
			return 0;
		}
		g_cz.z.px0 = g_cz.z.rx, g_cz.z.py0 = g_cz.z.ry; /* the sprite was the cart at rest */
		g_cz.z.px1 = g_cz.z.rx + g_cz.z.rw, g_cz.z.py1 = g_cz.z.ry + g_cz.z.rh;
	}
	if (!job && g_cz.label_due) { /* the home's cart with the game left on: the sprite shrinks into it from now */
		g_cz.label_due = 0;
		if (close_zoom_label(1) && !close_zoom_icon()) {
			close_zoom_end("memory");
			g_cz.part = 0;
			return 0;
		}
	}
	const int el = close_zoom_elapsed(now);
	const int end = el + 8 >= g_cz.ms; /* within half a refresh of its end: the end frame, the home's */
	const float p = end ? 1 : cubic_out((float)el / (float)(g_cz.ms > 0 ? g_cz.ms : 1));
	const int side = el + 8 >= CLOSE_SIDE_MS ? 0 : 256 - (int)(256 * cubic_out((float)el / (float)CLOSE_SIDE_MS) + 0.5f);
	const int toward = (int)(256 * p + 0.5f);
	/* While the home's cart is still to be made, the sprite is the Shelf's cart alone (the two show the same game). */
	shelf_zoom_draw(&g_cz.z, 1 - p, 256 - toward, side, g_cz.label_due ? 0 : toward, 256, &g_cz.rx, &g_cz.ry, &g_cz.rw, &g_cz.rh);
	g_cz.part = 1;
	g_cz.frames++;
	if (end && !close_freeze()) close_zoom_end("ready"); /* this frame is the home's: the exit ends here */
	return 1;
}

/* -1: no exit; else 1 while its frames move (held on the host: until its first frames are drawn). */
int oz_close_animating(void)
{
	if (!g_cz.on) return -1;
	return close_freeze() ? !g_cz.a_drawn || g_cz.label_due : 1;
}

int oz_rect(int *x, int *y, int *w, int *h)
{
	const int open = g_oz.part, close = !open && g_cz.part;
	if (!open && !close) return 0;
	const int rx = open ? g_oz.rx : g_cz.rx, ry = open ? g_oz.ry : g_cz.ry, rw = open ? g_oz.rw : g_cz.rw, rh = open ? g_oz.rh : g_cz.rh;
	/* Much of the screen (the cross-fade's rows reach from the title bar to the footer): the whole-frame copy's row
	 * loops are quicker than a rectangle's. */
	if ((int64_t)rw * rh * 5 > (int64_t)pp_screen.w * pp_screen.h * 2) return 0;
	*x = rx, *y = ry, *w = rw, *h = rh;
	return 1;
}

int oz_open_running(void) { return g_oz.on; }

int oz_close_running(void) { return g_cz.on; }

/* Held by PP_OPEN_FREEZE_MS with everything its frame shows in and nothing fading (host tests' waits): from the side
 * carts' fade on, their screen made. */
int oz_open_settled(void)
{
	if (!open_freeze() || !g_oz.all_in || !g_oz.label_done || !cr_chrome_ready()) return 0;
	return atoi(open_freeze()) < g_oz.ms + OPEN_SIDE_AFTER_MS - OPEN_SIDE_MS || g_oz.s_state == 2;
}

#ifdef PP_HOST
void oz_open_state(char *buf, size_t len)
{
	snprintf(buf, len, "zoom on=%d freeze=%s all_in=%d label_done=%d label=%d chrome=%d s_state=%d want_job=%d moving=%d redraw=%d",
	         g_oz.on, open_freeze() ? open_freeze() : "-", g_oz.all_in, g_oz.label_done, g_oz.label.px != NULL,
	         cr_chrome_ready(), g_oz.s_state, g_oz.want_job, g_oz.moving, g_zoom_redraw);
}
#endif

int oz_redraw_due(void) { return g_zoom_redraw; }

int oz_timeout(uint64_t now)
{
	int t = -1;
	if (g_cf.on) { /* the covers read first: given up at the cap, here when no frame came to do it (the main loop) */
		const uint64_t at = g_cf.t0 + open_cap_ms();
		if (at > now) t = (int)(at - now);
		else covers_first(g_cf.d, 0, now, "cap");
	}
	if (g_zoom_redraw) return 0; /* the screen it ended on drawn as usual next */
	if (g_oz.on && !open_freeze()) {
		const uint64_t at = g_oz.press_ms + open_cap_ms();
		const int z = at > now ? (int)(at - now) : 0;
		if (t < 0 || z < t) t = z;
	}
	return t;
}

/* Test boots: a Shelf open's line. open_log_first, at a folder's first frame before its drawing asks for anything:
 * the covers that frame shows and how many are in memory (a folder whose plan waits for its mask: none); open_log after
 * each frame: without the zoom, when they are all in (shelf_open kind=none); after the zoom, when the rest came
 * (shelf_open_late). From oz_shelf_before and oz_shelf_after. */
static void open_log_first(const struct shelf_view *v, const struct pp_dir *d, int plan_made)
{
	if (g_ol.d == d) return;
	struct shelf_open_probe p;
	shelf_open_probe(v, &p);
	g_ol.d = d;
	g_ol.t0 = g_oz.on ? g_oz.press_ms : pp_now_ms();
	g_ol.kind = g_oz.on ? SHF_OPEN_ZOOM : SHF_OPEN_NONE;
	g_ol.on_screen = p.on_screen;
	g_ol.in_first = plan_made ? p.in : 0;
	g_ol.pending = !g_oz.on; /* the zoom says its own (open_zoom_end) */
}

static void open_log(const struct shelf_view *v, const struct pp_dir *d)
{
	if (!g_ol.pending || g_ol.d != d || g_oz.on) return;
	struct shelf_open_probe p;
	shelf_open_probe(v, &p);
	if (p.in < p.on_screen || !p.pictures_in) return;
	g_ol.pending = 0;
	if (g_ol.kind == SHF_OPEN_ZOOM)
		pp_log_event("shelf_open_late", "all_in_ms=%llu", (unsigned long long)(pp_now_ms() - g_ol.t0));
	else
		pp_log_event("shelf_open", "kind=none on_screen=%d in_memory=%d all_in_ms=%llu", g_ol.on_screen, g_ol.in_first,
		             (unsigned long long)(pp_now_ms() - g_ol.t0));
}

void oz_end(const char *why)
{
	open_zoom_end(why);
	close_zoom_end(why);
}

int oz_draw(void)
{
	if (open_zoom_frame()) return 1; /* the zoom (its end falls through: the Shelf) */
	if (close_zoom_frame()) return 1; /* the exit from a Shelf to the home */
	if (!g_zoom_drawing) g_zoom_redraw = 0;
	return 0;
}

void oz_shelf_before(const struct shelf_view *v, const struct pp_dir *d, int plan_made)
{
	if (pp_testlog) open_log_first(v, d, plan_made); /* before the drawing asks for anything */
}

void oz_shelf_after(const struct shelf_view *v, const struct pp_dir *d, int plan_ok)
{
	if (pp_testlog) open_log(v, d);
	const uint64_t now = pp_now_ms();
	covers_first(d, 1, now, NULL); /* a folder's first frame (the zoom began it at the press) */
	if (g_cf.on && !g_oz.on) {
		struct shelf_open_probe p;
		shelf_open_probe(v, &p);
		if (plan_ok && p.in == p.on_screen) covers_first(d, 0, now, "all_in");
		else if (now >= g_cf.t0 + open_cap_ms()) covers_first(d, 0, now, "cap");
	}
}

void oz_shelf_left(void)
{
	g_ol.d = NULL;
	g_ol.pending = 0;
	covers_first(NULL, 0, pp_now_ms(), "left");
	g_cf.d = NULL;
}
