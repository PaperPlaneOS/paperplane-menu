/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: a theme's pack and the home views drawn from it (carousel.h).
 *
 * Every value of the look comes from the pack's values (themev2.h), resolved for this screen's size by the theme
 * converter: the home view (artwork or row), positions and sizes in pixels, opacities, the fonts and their sizes,
 * the move and its timing. Colours are the roles in force (ui_colours.h ROLE). The pictures are made for this size by
 * the converter, so nothing is scaled here.
 *
 * The loader thread opens the pack (its header and index in one read) and reads its values first; then, as they are
 * asked for, the fonts, the home view's background picture, the selected entry's pictures, the ones on screen, the
 * rest. The pack stays open for the run (close-on-exec) or until another theme is opened. A picture fades in once it
 * is in. The UI thread never waits: what is not in yet is not drawn (the screen is black until the values are read). */
#include <limits.h>
#ifdef __GLIBC__
#include <malloc.h>
#endif
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "bands.h"
#include "carousel.h"
#include "chrome.h"
#include "covers.h"
#include "draw.h"
#include "gfx.h"
#include "gfx_rows.h"
#include "hints.h"
#include "lang.h"
#include "testlog.h"
#include "shelfv.h"
#include "themebg.h"
#include "themepack.h"
#include "ui_colours.h"

#define MAX_KEYS  40
#define MAX_FONTS 24
/* The Shelf's pictures by item name: every one a pack can hold, and its side copy. Each is kept until the pack closes:
 * the converter's limit on a size's decoded pictures, which counts the side copies, bounds them all. */
#define MAX_NAMED (2 * TP_MAX_ITEMS)

static uint64_t now_us(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}
static uint64_t now_ms(void) { return now_us() / 1000; }

/* ---- what the loader thread fills: written there, read by the UI thread once its state is READY ---- */

enum { S_NEW, S_QUEUED, S_READY };
static struct pp_thm g_t;         /* the values: the loader's until g_state is CR_READY, then read only */
static atomic_int g_state;        /* CR_* */
static char g_why[120];
static uint64_t g_theme_us;
static struct entry {
	char key[32];
	atomic_int state;
	/* Stripes: art (NULL px: the fallback's is drawn) and logo (NULL: the name instead). Row: the icon at its two
	 * sizes (NULL px: the fallback's). */
	struct pp_img art, logo, icon, icon_sel;
	uint64_t ready_ms;
	/* Row, home.cart.label = game (UI thread, cr_label): the cart with its game's label at the two sizes, drawn in place
	 * of the icon; label_ms when it came (0: no fade). */
	struct pp_img label, label_sel;
	uint64_t label_ms;
} g_ent[MAX_KEYS];
static int g_n_ent; /* UI thread only */
static struct font {
	char face[THM_FACE_NAME];
	int px;
	atomic_int state;
	struct pp_aafont f;  /* f.cov NULL: missing (the menu's bitmap font instead) */
} g_font[MAX_FONTS];
static int g_n_font;
/* The pack's pictures that are not an entry's, by enum pic: each read once, when first asked for (NULL px: missing).
 * Both are opaque, and are kept with each pixel's top byte 0, as the frame's: a screen copies them as they are. */
enum pic { PIC_HOME_BG, PIC_BG, PIC_COUNT };
static const char *const g_pic_item[PIC_COUNT] = { THM_ITEM_HOME_BG, THM_ITEM_BG };
static struct pp_img g_pic[PIC_COUNT];
static atomic_int g_pic_state[PIC_COUNT];
/* The Shelf (view.games = shelf): its values, read with the theme's (NULL-like g_shelf_ok 0: none, or refused), and
 * its pictures by item name (cr_picture), each read once, when first asked for. */
static struct shf_values g_shelf;
static int g_shelf_ok;
static char g_shelf_why[100];
static struct named {
	char name[TP_NAME];
	uint32_t hash;  /* FNV-1a of name: compared before it */
	atomic_int state;
	struct pp_img img;
	uint64_t ready_ms;
} g_named[MAX_NAMED];
static int g_n_named; /* UI thread only */
static int g_plain; /* Background is not Theme: no background picture (cr_plain_background). UI thread only */
/* Per-system backgrounds (themebg.h): the table, read with the values (g_tb_ok 0: none, or refused), and the ring of
 * decoded pictures, TBG_HELD slots, each read when first asked for (pic, set by the UI thread before the job is queued)
 * and let go only by the UI thread, least recently used first, never while pinned (on show or fading out). */
static struct tbg g_tb;
static int g_tb_ok;
static struct bgslot {
	struct tbg_slot s;   /* s.ready is the UI thread's copy of state == S_READY, for tbg_ring_slot */
	atomic_int state;
	struct pp_img img;   /* the screen's size, each pixel's top byte 0; NULL px: missing */
} g_bgs[TBG_HELD];
static uint64_t g_bg_tick;
static void bg_close(void);

static char g_dir[512] = "";
static void (*g_wake)(void);
static int g_large;
/* The loader's queue: JOB_VALUES (the pack and its values), an entry's index, MAX_KEYS + a font's, or PIC_JOB(a
 * picture). */
#define JOB_VALUES (-1)
#define PIC_JOB(p) (MAX_KEYS + MAX_FONTS + (p))
#define NAMED_JOB(k) (MAX_KEYS + MAX_FONTS + PIC_COUNT + (k))
#define BGS_JOB(k) (NAMED_JOB(MAX_NAMED) + (k))
#define QMAX (MAX_KEYS + MAX_FONTS + PIC_COUNT + MAX_NAMED + TBG_HELD + 1)
static int g_q[QMAX], g_qlen, g_qhead;
static int g_busy; /* the loader is on a job (g_qlock) */
static pthread_mutex_t g_qlock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_qcond = PTHREAD_COND_INITIALIZER, g_qidle = PTHREAD_COND_INITIALIZER;
static int g_thread; /* 0 not started, 1 running, -1 could not start: load on the UI thread */
static atomic_int g_items, g_missing;
static atomic_ullong g_item_bytes, g_load_us, g_held;
/* The pack for this screen's size (the loader's), and its name. */
static struct tp_pack g_pack = { .fd = -1 };
static char g_pack_rel[40];
static int g_pack_ok, g_values_ok;  /* test boots' lines: the pack's index read, its values read */
static uint64_t g_pack_us;
/* The first screen (cr_shown): nothing but the background and the bars until the visible pictures are in;
 * then, opened at boot (cr_open instant), every picture in by then shows at once, no fade; opened later, every picture
 * in by then fades in from that frame, however long it has been in. UI thread only. */
static int g_instant, g_shown;
static uint64_t g_open_ms;
/* The time of the last frame with the pictures, each picture's fade taken from it: a picture fades until a frame
 * has drawn it whole, so a fade always ends on a frame of its own, however late its frames come. UI thread only. */
static uint64_t g_frame_ms;
/* Test boots: when each job was queued (ms), and when the loader last finished one (us), for the step lines. */
static uint64_t g_queued_ms[QMAX + 1];
static uint64_t g_idle_since_us;

int cr_state(void) { return atomic_load_explicit(&g_state, memory_order_acquire); }
const char *cr_why(void) { return g_why; }
const char *cr_dir(void) { return g_dir; }
uint64_t cr_theme_us(void) { return g_theme_us; }
void cr_text_size(int large) { g_large = large ? 1 : 0; }
void cr_plain_background(int plain) { g_plain = plain ? 1 : 0; }
static int ready_theme(void) { return cr_state() == CR_READY; }
const struct pp_thm *cr_values(void) { return ready_theme() ? &g_t : NULL; }
static int row_layout(void) { return g_t.v[THM_VIEW_HOME] == HV_ROW; }
int cr_move_ms(void) { return ready_theme() && g_t.v[THM_MOVE_KIND] == THM_MOVE_SLIDE ? g_t.v[THM_MOVE_MS] : 0; }
int cr_move_pile(void) { return ready_theme() ? g_t.v[THM_MOVE_PILE] : 1; }

float cr_ease(float t)
{
	if (t < 0) t = 0;
	if (t > 1) t = 1;
	if (ready_theme() && g_t.v[THM_MOVE_EASE] == THM_EASE_LINEAR) return t;
	t = 1 - t;
	return 1 - t * t * t; /* cubic-out */
}

/* The pack for this screen's size (its header and index), then its values. Either refused: the theme is. */
static void load_values(void)
{
	char path[800], why[100];
	uint64_t t0 = now_us();
	snprintf(g_pack_rel, sizeof g_pack_rel, "%dx%d.pack", pp_screen.w, pp_screen.h);
	snprintf(path, sizeof path, "%s/%s", g_dir, g_pack_rel);
	int ok = g_pack_ok = tp_open(&g_pack, path, why, sizeof why) == 0;
	if (!ok) snprintf(g_why, sizeof g_why, "pack %.20s: %.80s", g_pack_rel, why);
	g_pack_us = now_us() - t0;
	if (ok) {
		const struct tp_item *it = tp_find(&g_pack, THM_ITEM_VALUES);
		uint8_t *b = tp_read(&g_pack, it);
		if (!b) snprintf(g_why, sizeof g_why, "values: none in the pack");
		ok = g_values_ok = b && thm_decode(&g_t, b, it->len, g_why, sizeof g_why) == 0;
		free(b);
	}
	g_shelf_ok = 0;
	g_shelf_why[0] = 0;
	if (ok && g_t.v[THM_VIEW_GAMES] == GV_SHELF) { /* the Shelf's values; refused: the list-preview view instead */
		const struct tp_item *it = tp_find(&g_pack, THM_ITEM_SHELF);
		uint8_t *b = tp_read(&g_pack, it);
		if (!b) snprintf(g_shelf_why, sizeof g_shelf_why, "shelf: none in the pack");
		g_shelf_ok = b && shf_decode(&g_shelf, b, it->len, g_shelf_why, sizeof g_shelf_why) == 0;
		free(b);
	}
	g_tb_ok = 0;
	const struct tp_item *bi = ok ? tp_find(&g_pack, TBG_ITEM) : NULL;
	if (bi) { /* per-system backgrounds; refused: the theme's single background everywhere */
		uint8_t *b = tp_read(&g_pack, bi);
		char tw[100];
		g_tb_ok = b && tbg_decode(&g_tb, b, bi->len, tw, sizeof tw) == 0;
		free(b);
		if (pp_testlog) pp_log_event("artbook_file", "kind=bgsys name=%s ok=%d entries=%d pictures=%d", TBG_ITEM, g_tb_ok, g_tb.n, g_tb.npics);
	}
	g_theme_us = now_us() - t0;
	atomic_store_explicit(&g_state, ok ? CR_READY : CR_REFUSED, memory_order_release);
}

/* One item from the pack, its name from fmt and arg (themev2.h THM_ITEM_*), decoded by into (pp_img_from or
 * pp_aafont_from); not in the pack or damaged: none (a missing picture or font). Test boots: one line an item, its
 * read and its decode apart. */
static int load_item(const char *kind, const char *name, const char *rel, int (*into)(void *, const uint8_t *, size_t), void *dst)
{
	uint32_t bytes = 0;
	uint64_t t0 = now_us(), t1;
	int ok = 0;
	const struct tp_item *it = tp_find(&g_pack, rel);
	uint8_t *b = tp_read(&g_pack, it);
	t1 = now_us();
	if (b) {
		bytes = it->len;
		ok = into(dst, b, bytes) == 0;
		free(b);
	}
	uint64_t t2 = now_us();
	if (ok) {
		atomic_fetch_add(&g_items, 1);
		atomic_fetch_add(&g_item_bytes, bytes);
	}
	if (pp_testlog)
		pp_log_event("artbook_item", "kind=%s name=%s ok=%d bytes=%u read_us=%llu decode_us=%llu", kind, name, ok, ok ? (unsigned)bytes : 0,
		             (unsigned long long)(t1 - t0), (unsigned long long)(t2 - t1));
	return ok;
}

static int img_from(void *dst, const uint8_t *b, size_t len) { return pp_img_from(dst, b, len); }
static int font_from(void *dst, const uint8_t *b, size_t len) { return pp_aafont_from(dst, b, len); }
static uint64_t img_bytes(const struct pp_img *p) { return (uint64_t)p->w * (uint64_t)p->h * 4; }

/* A Shelf picture's side copy (shelfv.h shf_side_size), made from its selected one when the pack has no side item:
 * that picture as loaded already (asked for first, k > i), else read again. Test boots: one line, its time. */
static int shelf_side(struct named *k, int idx)
{
	if (!g_shelf_ok || tp_find(&g_pack, k->name)) return 0;
	char sel[TP_NAME];
	const size_t n = strlen(k->name), tail = strlen(SHF_SIZE_SIDE);
	if (n <= tail || strcmp(k->name + n - tail, SHF_SIZE_SIDE) || n - tail + strlen(SHF_SIZE_SEL) >= sizeof sel) return 0;
	snprintf(sel, sizeof sel, "%.*s%s", (int)(n - tail), k->name, SHF_SIZE_SEL);
	uint64_t t0 = now_us();
	const struct pp_img *src = NULL;
	struct pp_img own;
	memset(&own, 0, sizeof own);
	for (int i = 0; i < idx; i++)
		if (!strcmp(g_named[i].name, sel) && atomic_load_explicit(&g_named[i].state, memory_order_acquire) == S_READY && g_named[i].img.px)
			src = &g_named[i].img;
	if (!src && load_item("picture", sel, sel, img_from, &own)) src = &own;
	int w, h, ok = 0;
	if (src && shf_side_size(&g_shelf, k->name, src->w, src->h, &w, &h) == 0)
		ok = pp_img_scale(src, w, h, g_shelf.v[SHF_NEAREST], &k->img) == 0;
	pp_img_free(&own);
	if (pp_testlog)
		pp_log_event("shelf_side", "name=%s ok=%d w=%d h=%d us=%llu", k->name, ok, ok ? k->img.w : 0, ok ? k->img.h : 0,
		             (unsigned long long)(now_us() - t0));
	return 1;
}

static void load_entry(struct entry *e)
{
	char rel[TP_NAME + 8];
	if (row_layout()) {
		snprintf(rel, sizeof rel, THM_ITEM_ICON_SEL, e->key);
		load_item("icon", e->key, rel, img_from, &e->icon_sel);
		snprintf(rel, sizeof rel, THM_ITEM_ICON, e->key);
		load_item("icon", e->key, rel, img_from, &e->icon);
		if (!e->icon.px || !e->icon_sel.px) atomic_fetch_add(&g_missing, 1);
		atomic_fetch_add(&g_held, img_bytes(&e->icon) + img_bytes(&e->icon_sel));
		return;
	}
	snprintf(rel, sizeof rel, THM_ITEM_ART, e->key);
	load_item("art", e->key, rel, img_from, &e->art);
	if (!e->art.px) atomic_fetch_add(&g_missing, 1);
	if (strcmp(e->key, THM_DEFAULT_KEY)) {
		snprintf(rel, sizeof rel, THM_ITEM_LOGO, e->key);
		load_item("logo", e->key, rel, img_from, &e->logo);
	}
	atomic_fetch_add(&g_held, img_bytes(&e->art) + img_bytes(&e->logo));
}

static void load_font(struct font *f)
{
	char rel[TP_NAME + 8];
	snprintf(rel, sizeof rel, THM_ITEM_FONT, f->face, f->px);
	load_item("font", rel + 5, rel, font_from, &f->f); /* named without "font/" in the test lines */
	atomic_fetch_add(&g_held, f->f.cov_len);
}

static void run_job(int j)
{
	uint64_t t0 = now_us();
	if (pp_testlog) { /* the job's wait in the queue, and the loader's idle time before it */
		uint64_t q = g_queued_ms[j + 1];
		pp_log_event("artbook_job", "job=%d queued_ms=%llu idle_ms=%llu", j, (unsigned long long)(t0 / 1000 >= q ? t0 / 1000 - q : 0),
		             (unsigned long long)(g_idle_since_us && t0 > g_idle_since_us ? (t0 - g_idle_since_us) / 1000 : 0));
	}
	if (j == JOB_VALUES) {
		load_values();
		if (pp_testlog) { /* the pack's open and its one read of the header and index; then its values */
			pp_log_event("artbook_pack", "name=%s ok=%d items=%d bytes=%u open_read_us=%llu", g_pack_rel, g_pack_ok, g_pack.n,
			             (unsigned)g_pack.size, (unsigned long long)g_pack_us);
			if (g_pack_ok)
				pp_log_event("artbook_file", "kind=values name=values ok=%d read_decode_us=%llu", g_values_ok,
				             (unsigned long long)(g_theme_us - g_pack_us));
			if (g_values_ok && (g_t.v[THM_VIEW_HOME_ASKED] || g_t.v[THM_VIEW_GAMES_ASKED])) /* a view the menu has not */
				pp_log_event("theme_view", "fallback=%s%s%s", g_t.v[THM_VIEW_HOME_ASKED] ? "home" : "",
				             g_t.v[THM_VIEW_HOME_ASKED] && g_t.v[THM_VIEW_GAMES_ASKED] ? "," : "",
				             g_t.v[THM_VIEW_GAMES_ASKED] ? "games" : "");
		}
	} else if (j < MAX_KEYS) {
		load_entry(&g_ent[j]);
		g_ent[j].ready_ms = now_ms();
		atomic_store_explicit(&g_ent[j].state, S_READY, memory_order_release);
	} else if (j >= BGS_JOB(0)) {
		struct bgslot *b = &g_bgs[j - BGS_JOB(0)];
		char name[TP_NAME];
		snprintf(name, sizeof name, TBG_ITEM_PIC, b->s.pic);
		load_item("bgsys", name, name, img_from, &b->img);
		if (b->img.px && (b->img.w != pp_screen.w || b->img.h != pp_screen.h || !b->img.opaque)) pp_img_free(&b->img); /* not the screen's */
		const size_t n = (size_t)b->img.w * (size_t)b->img.h;
		for (size_t i = 0; b->img.px && i < n; i++) b->img.px[i] &= 0xFFFFFFu;
		atomic_fetch_add(&g_held, img_bytes(&b->img));
		atomic_store_explicit(&b->state, S_READY, memory_order_release);
	} else if (j >= NAMED_JOB(0)) {
		struct named *k = &g_named[j - NAMED_JOB(0)];
		if (!shelf_side(k, j - NAMED_JOB(0))) load_item("picture", k->name, k->name, img_from, &k->img);
		atomic_fetch_add(&g_held, img_bytes(&k->img));
		k->ready_ms = now_ms();
		atomic_store_explicit(&k->state, S_READY, memory_order_release);
	} else if (j >= PIC_JOB(0)) {
		const int p = j - PIC_JOB(0);
		load_item("picture", g_pic_item[p], g_pic_item[p], img_from, &g_pic[p]);
		const size_t n = (size_t)g_pic[p].w * (size_t)g_pic[p].h;
		for (size_t i = 0; g_pic[p].px && i < n; i++) g_pic[p].px[i] &= 0xFFFFFFu;
		atomic_fetch_add(&g_held, img_bytes(&g_pic[p]));
		atomic_store_explicit(&g_pic_state[p], S_READY, memory_order_release);
	} else {
		load_font(&g_font[j - MAX_KEYS]);
		atomic_store_explicit(&g_font[j - MAX_KEYS].state, S_READY, memory_order_release);
	}
	g_idle_since_us = now_us();
	atomic_fetch_add(&g_load_us, g_idle_since_us - t0);
}

static void *loader(void *arg)
{
	(void)arg;
	for (;;) {
		pthread_mutex_lock(&g_qlock);
		while (g_qhead == g_qlen) pthread_cond_wait(&g_qcond, &g_qlock);
		int j = g_q[g_qhead++];
		g_busy = 1;
		pthread_mutex_unlock(&g_qlock);
		run_job(j);
		pthread_mutex_lock(&g_qlock);
		g_busy = 0;
		pthread_cond_broadcast(&g_qidle);
		pthread_mutex_unlock(&g_qlock);
		if (g_wake) g_wake();
	}
	return NULL;
}

/* A job to the queue's end, or (front) next after the one under way. */
static void queue_at(int j, int front)
{
	if (!g_thread) {
		pthread_t t;
		pthread_attr_t at;
		pthread_attr_init(&at);
		pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
		g_thread = pthread_create(&t, &at, loader, NULL) == 0 ? 1 : -1;
		pthread_attr_destroy(&at);
	}
	if (g_thread < 0) { /* no thread: load here (never seen; a slow first screen rather than none) */
		run_job(j);
		return;
	}
	pthread_mutex_lock(&g_qlock);
	g_queued_ms[j + 1] = now_ms();
	if (front && g_qhead > 0) g_q[--g_qhead] = j;
	else if (g_qlen < QMAX) g_q[g_qlen++] = j;
	pthread_cond_signal(&g_qcond);
	pthread_mutex_unlock(&g_qlock);
}
static void queue(int j) { queue_at(j, 0); }

void cr_close(void)
{
	if (cr_state() == CR_CLOSED) return;
	pp_covers_home_cancel(); /* the home's carts under way are made from this pack's pictures: they end first */
	pthread_mutex_lock(&g_qlock); /* nothing more starts; the job under way ends */
	g_qhead = g_qlen = 0;
	while (g_busy) pthread_cond_wait(&g_qidle, &g_qlock);
	pthread_mutex_unlock(&g_qlock);
	for (int i = 0; i < g_n_ent; i++) {
		pp_img_free(&g_ent[i].art);
		pp_img_free(&g_ent[i].logo);
		pp_img_free(&g_ent[i].icon);
		pp_img_free(&g_ent[i].icon_sel);
		pp_img_free(&g_ent[i].label);
		pp_img_free(&g_ent[i].label_sel);
		g_ent[i].label_ms = 0;
		atomic_store(&g_ent[i].state, S_NEW);
		g_ent[i].ready_ms = 0;
	}
	for (int i = 0; i < g_n_font; i++) {
		pp_aafont_free(&g_font[i].f);
		atomic_store(&g_font[i].state, S_NEW);
	}
	g_n_ent = g_n_font = 0;
	for (int p = 0; p < PIC_COUNT; p++) {
		pp_img_free(&g_pic[p]);
		atomic_store(&g_pic_state[p], S_NEW);
	}
	for (int k = 0; k < g_n_named; k++) {
		pp_img_free(&g_named[k].img);
		atomic_store(&g_named[k].state, S_NEW);
		g_named[k].ready_ms = 0;
	}
	g_n_named = 0;
	g_shelf_ok = 0;
	memset(&g_shelf, 0, sizeof g_shelf);
	bg_close();
	tp_close(&g_pack);
	memset(&g_t, 0, sizeof g_t);
	g_pack_ok = g_values_ok = 0;
	g_shown = 0;
	g_dir[0] = 0;
	atomic_store(&g_items, 0);
	atomic_store(&g_missing, 0);
	atomic_store(&g_item_bytes, 0);
	atomic_store(&g_load_us, 0);
	atomic_store(&g_held, 0);
	atomic_store_explicit(&g_state, CR_CLOSED, memory_order_release);
#ifdef __GLIBC__
	malloc_trim(0); /* the pictures' memory is given back, not kept for later */
#endif
}

void cr_open(const char *dir, void (*wake)(void), int instant)
{
	if (cr_state() != CR_CLOSED && !strcmp(g_dir, dir)) return;
	cr_close();
	snprintf(g_dir, sizeof g_dir, "%s", dir);
	g_wake = wake;
	g_instant = instant;
	g_open_ms = now_ms();
	atomic_store(&g_state, CR_LOADING);
	queue(JOB_VALUES);
}

/* The entry for an item, made and queued when new; its pictures may not be in yet. */
static const char *key_of(const struct cr_item *it) { return it->key ? it->key : THM_SETTINGS_KEY; }

static struct entry *entry_of(const char *key)
{
	for (int i = 0; i < g_n_ent; i++)
		if (!strcmp(g_ent[i].key, key)) return &g_ent[i];
	if (g_n_ent == MAX_KEYS) return NULL;
	struct entry *e = &g_ent[g_n_ent];
	snprintf(e->key, sizeof e->key, "%s", key);
	atomic_store(&e->state, S_QUEUED);
	queue(g_n_ent++);
	return e;
}

static struct entry *ready(const char *key)
{
	struct entry *e = entry_of(key);
	return e && atomic_load_explicit(&e->state, memory_order_acquire) == S_READY ? e : NULL;
}

/* A picture: queued the first time it is asked for (front: next after the job under way); 1 once in (or known
 * missing). */
static int pic_in_at(int p, int front)
{
	int s = atomic_load_explicit(&g_pic_state[p], memory_order_acquire);
	if (s == S_NEW) {
		atomic_store(&g_pic_state[p], S_QUEUED);
		queue_at(PIC_JOB(p), front);
	}
	return s == S_READY;
}
static int pic_in(int p) { return pic_in_at(p, 0); }

/* The home view's background picture, where the theme has one and Background is Theme: 1 once in (or known missing),
 * and 1 where there is none to wait for. */
static int bg_in(void) { return !g_t.v[THM_HOME_BG] || g_plain ? 1 : pic_in(PIC_HOME_BG); }

/* The text roles each home view draws. */
static const int g_roles_artwork[] = { TR_HOME_NAME, TR_HOME_INFO, TR_HOME_HELP, TR_HOME_CLOCK, TR_HOME_STATUS };
static const int g_roles_row[] = { TR_HOME_NAME, TR_HOME_COUNT, TR_HOME_HELP, TR_HOME_CLOCK, TR_HOME_STATUS };
#define VIEW_ROLES 5
static const int *view_roles(void) { return row_layout() ? g_roles_row : g_roles_artwork; }

static int role_px(int role, int large) { return g_t.v[(large ? THM_FONT_PX_LARGE : THM_FONT_PX) + role]; }

/* The slot of a face at a size, made and queued when new (front: next after the job under way). */
static struct font *slot_for_at(const char *face, int px, int front)
{
	for (int i = 0; i < g_n_font; i++)
		if (g_font[i].px == px && !strcmp(g_font[i].face, face)) return &g_font[i];
	if (g_n_font == MAX_FONTS) return NULL;
	struct font *f = &g_font[g_n_font];
	snprintf(f->face, sizeof f->face, "%s", face);
	f->px = px;
	atomic_store(&f->state, S_QUEUED);
	queue_at(MAX_KEYS + g_n_font++, front);
	return f;
}
static struct font *slot_for(const char *face, int px) { return slot_for_at(face, px, 0); }

/* A role's font slot: NULL for a role in the menu's own font (no face), or when the slots are full. */
static struct font *font_slot(int role)
{
	const char *face = thm_face(&g_t, role);
	return face[0] ? slot_for(face, role_px(role, g_large)) : NULL;
}

static int slot_ready(const struct font *f)
{
	return f && atomic_load_explicit(&f->state, memory_order_acquire) == S_READY && f->f.cov;
}

/* A role's font at this screen and text size: NULL until it is in, or when it is missing. In Chinese, its wide
 * characters from the role's Chinese atlas once that is in too. */
static const struct pp_aafont *font(int role)
{
	struct font *f = font_slot(role);
	if (!slot_ready(f)) return NULL;
	struct font *w = pp_lang_current() == PP_LANG_ZH ? slot_for(THM_CJK_FACE, role_px(role, g_large)) : NULL;
	f->f.wide = slot_ready(w) && w->f.nlisted ? &w->f : NULL;
	return &f->f;
}

/* The role's font when it has every character of s, else NULL: s is drawn in the menu's bitmap font. */
static const struct pp_aafont *font_for(int role, const char *s)
{
	const struct pp_aafont *f = font(role);
	return f && pp_aa_covers(f, s) ? f : NULL;
}

static const char *in_case(int name_case, const char *s, char *buf, size_t len);

/* ---- the chrome's items: the background picture or tile, the title bar's font ---- */

/* The title bar's font slot at the text size (asked for when new, next after the job under way): NULL when the theme
 * draws the title in the menu's own font. */
static struct font *title_slot(void)
{
	const char *face = thm_face(&g_t, TR_TITLE_BAR);
	return face[0] ? slot_for_at(face, role_px(TR_TITLE_BAR, g_large), 1) : NULL;
}
static int title_in(void)
{
	struct font *f = title_slot();
	return !f || atomic_load_explicit(&f->state, memory_order_acquire) == S_READY;
}
/* The background picture or tile is drawn: the theme has one and Background is Theme. */
static int bg_used(void) { return g_t.v[THM_BG] != THM_BG_NONE && !g_plain; }

static int items_fonts_in(int front);

void cr_chrome_request(void)
{
	if (!ready_theme()) return;
	if (bg_used()) pic_in_at(PIC_BG, 1);
	title_slot();
	items_fonts_in(1);
}

int cr_chrome_ready(void)
{
	if (!ready_theme()) return 1;
	return (!bg_used() || pic_in_at(PIC_BG, 1)) && title_in() && items_fonts_in(1);
}

const struct pp_aafont *cr_title_font(int *upper)
{
	*upper = ready_theme() && g_t.v[THM_FONT_CASE + TR_TITLE_BAR] == THM_CASE_UPPER;
	if (!ready_theme()) return NULL;
	struct font *f = title_slot();
	if (!slot_ready(f)) return NULL;
	f->f.wide = NULL; /* the slot may be a home role's too, which sets its Chinese atlas before each use */
	return &f->f;
}

const uint32_t *cr_background(int *w, int *h, int *tile)
{
	if (!ready_theme() || !bg_used() || atomic_load_explicit(&g_pic_state[PIC_BG], memory_order_acquire) != S_READY ||
	    !g_pic[PIC_BG].px)
		return NULL;
	*w = g_pic[PIC_BG].w;
	*h = g_pic[PIC_BG].h;
	*tile = g_t.v[THM_BG] == THM_BG_TILE;
	return g_pic[PIC_BG].px;
}

const uint32_t *cr_home_background(int *w, int *h)
{
	if (!ready_theme() || !g_t.v[THM_HOME_BG] || g_plain || !pic_in(PIC_HOME_BG) || !g_pic[PIC_HOME_BG].px) return NULL;
	*w = g_pic[PIC_HOME_BG].w;
	*h = g_pic[PIC_HOME_BG].h;
	return g_pic[PIC_HOME_BG].px;
}

const char *cr_case(int trole, const char *s, char *buf, size_t len)
{
	return in_case(ready_theme() ? g_t.v[THM_FONT_CASE + trole] : THM_CASE_AS_IS, s, buf, len);
}

static int fade_of(const struct entry *e)
{
	const int ms = g_t.v[THM_FADE_IN_MS];
	if (!e->ready_ms) return 256; /* in for the first screen after boot: no fade */
	uint64_t age = g_frame_ms > e->ready_ms ? g_frame_ms - e->ready_ms : 0;
	return ms <= 0 || age >= (uint64_t)ms ? 256 : (int)(age * 256 / (uint64_t)ms);
}

static int wrap(int i, int n) { return ((i % n) + n) % n; }

/* A length of the values: pixels of this screen, across (X) or down (Y). */
#define X(k) ((int)g_t.v[k])
#define Y(k) ((int)g_t.v[k])

/* The distance between two entries: a stripe's width, or the row's step. */
static int step_px(void)
{
	int s = row_layout() ? X(THM_HOME_ROW_STEP) : (int)((int64_t)pp_screen.w * THM_MILLION / g_t.v[THM_HOME_STRIPES_VISIBLE]);
	return s > 0 ? s : 1;
}

/* The steps left and right of the selected entry's place that can show: the screen's edges, the larger picture's
 * half, and the furthest a move starts from. */
static void reach(int step, float start, int *left, int *right)
{
	int whole = (int)start, extra = whole + (start > (float)whole);
	if (row_layout()) {
		const int half = Y(THM_HOME_ICON_SIZE_SELECTED) / 2, at = X(THM_HOME_ROW_X);
		*left = (at + half + step - 1) / step + extra;
		*right = (pp_screen.w - at + half + step - 1) / step + extra;
		return;
	}
	*left = *right = (pp_screen.w / 2 + step - 1) / step + extra + 1;
}

/* Too few entries to fill the screen: each is drawn once, without going round the ends. From the reach at rest: with a
 * move's, an entry at an edge would come and go with the move's speed. */
static int each_once(int step, int n)
{
	int left, right;
	reach(step, 0, &left, &right);
	return n < left + right + 1;
}

/* What to load, in order: the fonts, the background, the selected entry, the fallback, the ones on screen, the rest. */
static void request(const struct cr_item *it, int n, int sel)
{
	for (int r = 0; r < VIEW_ROLES; r++) font_slot(view_roles()[r]);
	bg_in();
	entry_of(key_of(&it[sel]));
	entry_of(THM_DEFAULT_KEY);
	int left, right;
	reach(step_px(), 0, &left, &right);
	for (int k = 1; k <= (left > right ? left : right); k++) {
		if (k <= right) entry_of(key_of(&it[wrap(sel + k, n)]));
		if (k <= left) entry_of(key_of(&it[wrap(sel - k, n)]));
	}
	for (int i = 0; i < n; i++) entry_of(key_of(&it[i]));
}

int cr_ready(const struct cr_item *it, int n, int sel, int *all)
{
	*all = 0;
	if (cr_state() == CR_REFUSED) { *all = 1; return 1; }
	if (!ready_theme() || n <= 0) return 0;
	request(it, n, sel);
	int screen = bg_in();
	for (int r = 0; r < VIEW_ROLES; r++) {
		struct font *f = font_slot(view_roles()[r]);
		if (f && atomic_load(&f->state) != S_READY) screen = 0;
	}
	int left, right;
	reach(step_px(), 0, &left, &right);
	for (int k = -left; k <= right; k++)
		if (!ready(key_of(&it[wrap(sel + k, n)]))) screen = 0;
	int every = screen && ready(THM_DEFAULT_KEY) != NULL;
	for (int i = 0; i < n; i++)
		if (!ready(key_of(&it[i]))) every = 0;
	*all = every;
	return screen;
}

/* The first screen's pictures: every font, the background, the selected entry, the fallback, and each entry whose
 * picture shows at rest (stripes: its art, or the fallback's where it has none, reaching the screen, the selected
 * one's width standing for all, as the theme's are made the same height; row: its icon reaching the screen). 1 when
 * they are all in. */
static int visible_in(const struct cr_item *it, int n, int sel)
{
	for (int r = 0; r < VIEW_ROLES; r++) {
		struct font *f = font_slot(view_roles()[r]);
		if (f && atomic_load_explicit(&f->state, memory_order_acquire) != S_READY) return 0;
	}
	if (!bg_in()) return 0;
	struct entry *e = ready(key_of(&it[sel])), *d = ready(THM_DEFAULT_KEY);
	if (!e || !d) return 0;
	const int step = step_px();
	if (row_layout()) {
		const int half = Y(THM_HOME_ICON_SIZE) / 2, at = X(THM_HOME_ROW_X);
		for (int k = 1; k <= n / 2 + 1 && k < n; k++) {
			if (at + k * step - half < pp_screen.w && !ready(key_of(&it[wrap(sel + k, n)]))) return 0;
			if (at - k * step + half > 0 && !ready(key_of(&it[wrap(sel - k, n)]))) return 0;
		}
		return 1;
	}
	const struct pp_img *a = e->art.px ? &e->art : &d->art;
	const int half = a->px ? a->w / 2 : step / 2;
	for (int k = 1; k * step - half < pp_screen.w / 2 && k <= n / 2; k++)
		if (!ready(key_of(&it[wrap(sel + k, n)])) || !ready(key_of(&it[wrap(sel - k, n)]))) return 0;
	return 1;
}

int cr_shown(void) { return g_shown; }

int cr_row_reach(int *left, int *right)
{
	*left = *right = 0;
	if (!ready_theme() || !row_layout()) return 0;
	reach(step_px(), 0, left, right);
	return 1;
}

int cr_has_label(const char *key)
{
	for (int i = 0; i < g_n_ent; i++)
		if (!strcmp(g_ent[i].key, key)) return g_ent[i].label.px != NULL;
	return 0;
}

int cr_icon_sizes(const char *key, int *w, int *h, int *sel_w, int *sel_h)
{
	if (!ready_theme() || !row_layout()) return 0;
	struct entry *e = ready(key);
	if (!e || !e->icon.px || !e->icon_sel.px) return 0;
	*w = e->icon.w, *h = e->icon.h, *sel_w = e->icon_sel.w, *sel_h = e->icon_sel.h;
	return 1;
}

size_t cr_label(const char *key, struct pp_img *small, struct pp_img *big, int fade)
{
	struct entry *e = ready_theme() ? entry_of(key) : NULL;
	if (e) {
		pp_img_free(&e->label);
		pp_img_free(&e->label_sel);
		e->label_ms = 0;
		if (small && big && small->px && big->px) {
			e->label = *small;
			e->label_sel = *big;
			memset(small, 0, sizeof *small);
			memset(big, 0, sizeof *big);
			e->label_ms = fade ? now_ms() : 0;
		}
	}
	if (small) pp_img_free(small);
	if (big) pp_img_free(big);
	size_t held = 0;
	for (int i = 0; i < g_n_ent; i++)
		held += (size_t)g_ent[i].label.w * g_ent[i].label.h * 4 + (size_t)g_ent[i].label_sel.w * g_ent[i].label_sel.h * 4;
	return held;
}

static int bg_fading(void);

int cr_fading(void)
{
	if (!ready_theme() || !g_shown) return 0; /* before the first screen is up nothing is drawn to fade */
	if (bg_fading()) return 1;
	const int ms = g_t.v[THM_FADE_IN_MS];
	if (ms <= 0) return 0;
	for (int i = 0; i < g_n_ent; i++) /* not drawn whole yet: the last frame was before its fade's end */
		if (atomic_load(&g_ent[i].state) == S_READY && ((g_ent[i].ready_ms && g_frame_ms < g_ent[i].ready_ms + (uint64_t)ms) ||
		                                                 (g_ent[i].label_ms && g_frame_ms < g_ent[i].label_ms + (uint64_t)ms)))
			return 1;
	return 0;
}

void cr_stats(struct cr_stats *s)
{
	s->items = atomic_load(&g_items);
	s->item_bytes = (size_t)atomic_load(&g_item_bytes);
	s->load_us = atomic_load(&g_load_us);
	s->held_bytes = (size_t)atomic_load(&g_held);
	s->missing = atomic_load(&g_missing);
}

/* ---- drawing ---- */

static int op_of(int32_t millionths) { return (int)(((int64_t)millionths * 256 + THM_MILLION / 2) / THM_MILLION); }

/* Text in a role's font, or the menu's bitmap font while it is not in (or missing). */
static int text_w(int role, const char *s)
{
	const struct pp_aafont *f = font_for(role, s);
	return f ? pp_aa_width(f, s) : (int)pp_utf8_cols(s, strlen(s)) * pp_font_body.w;
}
static int text_h(int role, const char *s)
{
	const struct pp_aafont *f = font_for(role, s);
	return f ? f->ascent + f->descent : pp_font_body.h;
}
static void text(int role, int x, int y, int max_w, const char *s, pp_px c, int op, int shadow)
{
	const struct pp_aafont *f = font_for(role, s);
	if (f) {
		if (shadow && g_t.v[THM_HOME_NAME_SHADOW]) { /* a soft dark copy first, a sixteenth of the size down and right */
			int o = f->px / 16 > 1 ? f->px / 16 : 1;
			pp_aa_text_fit(f, x + o, y + o, max_w, s, 0x000000, op * op_of(g_t.v[THM_HOME_NAME_SHADOW]) / 256, 0);
		}
		pp_aa_text_fit(f, x, y, max_w, s, c, op, 0);
		return;
	}
	if (op < 128) return; /* the bitmap font has no opacity: half way through a fade, it changes */
	pp_text_fit(&pp_font_body, x, y, max_w / pp_font_body.w, s, strlen(s), c);
}

/* s in the case name.case asks for: as it is, or in capitals (a-z and the Latin-1 letters U+00E0..U+00FE but U+00F7
 * raised; everything else as it is). */
static const char *in_case(int name_case, const char *s, char *buf, size_t len)
{
	if (name_case != THM_CASE_UPPER) return s;
	size_t i = 0;
	for (; s[i] && i + 1 < len; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c >= 'a' && c <= 'z') c -= 32;
		else if (i > 0 && (unsigned char)s[i - 1] == 0xC3 && c >= 0xA0 && c <= 0xBE && c != 0xB7) c -= 0x20;
		buf[i] = (char)c;
	}
	buf[i] = 0;
	return buf;
}

/* One entry's artwork centred on cx, at opacity op (0..256). */
static void panel(const struct cr_item *item, int cx, int op)
{
	struct entry *e = ready(key_of(item)), *d;
	if (!e) return;
	const struct pp_img *a = &e->art;
	int fade = fade_of(e);
	if (!a->px) { /* none of its own: the theme's fallback */
		if (!(d = ready(THM_DEFAULT_KEY)) || !d->art.px) return;
		a = &d->art;
	}
	if (cx + a->w / 2 < 0 || cx - a->w / 2 > pp_screen.w) return;
	pp_img_over(a, cx - a->w / 2, (pp_screen.h - a->h) / 2, op * fade / 256);
}

/* Opacity by the distance from the middle: the selected one's there, the others' a step away and further. */
static int panel_op(int cx, int step)
{
	const int on = op_of(g_t.v[THM_HOME_STRIPE_OPACITY]), off = op_of(g_t.v[THM_HOME_STRIPE_OPACITY_OTHER]);
	int d = abs(cx - pp_screen.w / 2);
	return d >= step ? off : on - (on - off) * d / step;
}

/* The stripes with sel in the middle, moved right by off pixels. */
static void carousel(const struct cr_item *it, int n, int sel, int off, float start)
{
	const int step = step_px();
	const int once = each_once(step, n);
	int left, right;
	reach(step, start, &left, &right);
	for (int k = -left; k <= right; k++) {
		if (once && (sel + k < 0 || sel + k >= n)) continue;
		int cx = pp_screen.w / 2 + k * step + off;
		panel(&it[wrap(sel + k, n)], cx, panel_op(cx, step));
	}
}

/* How far an entry's labelled cart has faded in over its icon, 0..256. */
static int label_fade(const struct entry *e)
{
	const int ms = g_t.v[THM_FADE_IN_MS];
	if (!e->label_ms || ms <= 0 || g_frame_ms >= e->label_ms + (uint64_t)ms) return 256;
	return g_frame_ms <= e->label_ms ? 0 : (int)((g_frame_ms - e->label_ms) * 256 / (uint64_t)ms);
}

/* One entry's icon centred on (cx, cy): the selected size (big) or the other, at opacity op; its labelled cart over
 * it, fading in, where it has one (cr_label). */
static void icon(const struct cr_item *item, int cx, int cy, int big, int op)
{
	struct entry *e = ready(key_of(item)), *d;
	if (!e || op <= 0) return;
	const struct pp_img *lab = big ? &e->label_sel : &e->label;
	if (lab->px) {
		const int lf = label_fade(e), o = op * fade_of(e) / 256;
		if (lf < 256) { /* fading in over its icon */
			const struct pp_img *a = big ? &e->icon_sel : &e->icon;
			if (a->px) pp_img_over(a, cx - a->w / 2, cy - a->h / 2, o);
		} else if (cx + lab->w / 2 < 0 || cx - lab->w / 2 > pp_screen.w) {
			return;
		}
		pp_img_over(lab, cx - lab->w / 2, cy - lab->h / 2, o * lf / 256);
		return;
	}
	const struct pp_img *a = big ? &e->icon_sel : &e->icon;
	int fade = fade_of(e);
	if (!a->px) { /* none of its own: the theme's fallback */
		if (!(d = ready(THM_DEFAULT_KEY))) return;
		a = big ? &d->icon_sel : &d->icon;
		if (!a->px) return;
	}
	if (cx + a->w / 2 < 0 || cx - a->w / 2 > pp_screen.w) return;
	pp_img_over(a, cx - a->w / 2, cy - a->h / 2, op * fade / 256);
}

/* The row with sel at its place, moved right by off pixels: each entry's icon at the selected size as far as it is
 * at that place (a step away or more: none), at the other size for the rest; the larger ones drawn last. */
static int g_hide_sel; /* cr_hide_selected */

static void row(const struct cr_item *it, int n, int sel, int off, float start)
{
	const int step = step_px(), at = X(THM_HOME_ROW_X), cy = Y(THM_HOME_ROW_Y);
	const int once = each_once(step, n);
	int left, right;
	reach(step, start, &left, &right);
	for (int pass = 0; pass < 2; pass++)
		for (int k = -left; k <= right; k++) {
			if (once && (sel + k < 0 || sel + k >= n)) continue;
			if (k == 0 && g_hide_sel) continue;
			int cx = at + k * step + off, d = abs(cx - at);
			int big = d >= step ? 0 : 256 - d * 256 / step; /* how much of the selected size */
			if (pass == 0) icon(&it[wrap(sel + k, n)], cx, cy, 0, 256 - big);
			else if (big) icon(&it[wrap(sel + k, n)], cx, cy, 1, big);
		}
}

/* An item's value (themev2.h enum thm_iv). */
#define IV(item, k) (g_t.v[THM_IV(item, k)])

/* An item's box's bar: the panel's colour at the item's opacity, times op. */
static void bar(int item, const struct thm_box *b, int op)
{
	pp_shade(b->x, b->y, b->w, b->h, ROLE.panel, op_of(IV(item, TIV_BAR)) * op / 256);
}

/* An item's colour: its own (a role in force, or rrggbb), else def, the view's. */
static pp_px colour_of(int item, pp_px def)
{
	const int32_t c = IV(item, TIV_COLOUR);
	if ((c & ~0xFFFFFF) == THM_COLOUR_ROLE) return pp_role_get(&ROLE, c & 0xFFFFFF);
	if ((c & ~0xFFFFFF) == THM_COLOUR_RGB) return (pp_px)(c & 0xFFFFFF);
	return def;
}

/* An item drawn: shown and at a place of its own (the view's included). */
static int placed(int item) { return IV(item, TIV_PLACED) && IV(item, TIV_VISIBLE); }

/* Stripes: the entry's logo (or its name where it has none), and the line under it, at opacity op. */
static void info(const struct cr_item *item, int op)
{
	struct entry *e = ready(key_of(item));
	const pp_px white = ROLE.text;
	const int cx = X(THM_HOME_LOGO_X), cy = Y(THM_HOME_LOGO_Y), box_w = X(THM_HOME_LOGO_W);
	int has_logo = e && e->logo.px;
	if (has_logo) {
		pp_img_over(&e->logo, cx - e->logo.w / 2, cy - e->logo.h / 2, op * fade_of(e) / 256);
	} else if (e) { /* loaded, no logo: the name in the name font, in the info line's where wider than the box */
		int role = text_w(TR_HOME_NAME, item->title) <= box_w ? TR_HOME_NAME : TR_HOME_INFO;
		int w = text_w(role, item->title);
		if (w > box_w) w = box_w;
		text(role, cx - w / 2, cy - text_h(role, item->title) / 2, box_w, item->title, white, op * fade_of(e) / 256, 1);
	}
	char line[200];
	if (has_logo && item->count) snprintf(line, sizeof line, T("%s \xc2\xb7 %s"), item->title, item->count);
	else if (has_logo) snprintf(line, sizeof line, "%s", item->title);
	else if (item->count) snprintf(line, sizeof line, "%s", item->count);
	else return; /* the name is the logo, and nothing to add */
	if (!placed(TI_HOME_INFO)) return;
	char up[200];
	const char *shown = in_case(g_t.v[THM_FONT_CASE + TR_HOME_INFO], line, up, sizeof up);
	const int max = thm_info_max(&g_t, pp_screen.w);
	int w = text_w(TR_HOME_INFO, shown);
	if (w > max) w = max;
	struct thm_box b;
	thm_place(&g_t, TI_HOME_INFO, g_large, w, text_h(TR_HOME_INFO, shown), &b);
	bar(TI_HOME_INFO, &b, op);
	text(TR_HOME_INFO, b.tx, b.ty, max, shown, colour_of(TI_HOME_INFO, white), op, 0);
}

/* A placed item's text s (in its case) in its box at opacity op, its bar under it: the box's width, or the text cut at
 * the screen's edge. shadow: the name's. */
static void item_text(int item, const char *s, pp_px def, int op, int shadow)
{
	char up[160];
	const int role = TR_ITEM(item);
	const char *shown = in_case(g_t.v[THM_FONT_CASE + role], s, up, sizeof up);
	struct thm_box b;
	thm_place(&g_t, item, g_large, text_w(role, shown), text_h(role, shown), &b);
	bar(item, &b, op);
	const int inner = b.w - 2 * IV(item, TIV_PAD_X), max = IV(item, TIV_W) ? inner : pp_screen.w - b.tx;
	text(role, b.tx, b.ty, max, shown, colour_of(item, def), op, shadow);
}

/* Row: the entry's name (in the theme's case) and its count, where the theme puts them, at opacity op. */
static void name_count(const struct cr_item *item, int op)
{
	if (placed(TI_HOME_NAME)) item_text(TI_HOME_NAME, item->title, ROLE.text, op, 1);
	if (item->count && placed(TI_HOME_COUNT)) item_text(TI_HOME_COUNT, item->count, ROLE.text_dim, op, 0);
}

/* The width of s in f (NULL: the bitmap font). */
static int width_in(const struct pp_aafont *f, const char *s)
{
	return f ? pp_aa_width(f, s) : (int)pp_utf8_cols(s, strlen(s)) * pp_font_body.w;
}

/* Hints wider than max px in f (NULL: the bitmap font): the gaps between pairs narrower, as on the footer line
 * (hints.h pp_hints_fit), until they fit or every gap is two spaces (the narrowest, still too wide: drawn cut). The
 * line to draw: hints itself, or buf. */
static const char *help_fit(const struct pp_aafont *f, const char *hints, int max, char *buf, size_t len)
{
	if (width_in(f, hints) <= max) return hints;
	for (int cols = (int)pp_utf8_cols(hints, strlen(hints)) - 1; cols > 0; cols--) {
		int fits = pp_hints_fit(hints, cols, buf, len);
		if (width_in(f, buf) <= max) return buf;
		if (!fits) return buf; /* every gap at two spaces */
	}
	return hints;
}

/* The help in its box (themev2.h thm_place: its pos, centred on it, from it or to it by its origin), fitted to
 * thm_help_max, or the short hints where they do not fit; button names in hint_key, the rest in its colour (a message in
 * warning). */
static void help(const struct cr_chrome *ch)
{
	if (!ch->hints || !ch->hints[0] || !placed(TI_HOME_HELP)) return;
	const int max = thm_help_max(&g_t, pp_screen.w);
	char fitted[256];
	const struct pp_aafont *f = font_for(TR_HOME_HELP, ch->hints); /* the font it is drawn in (NULL: the bitmap font) */
	const char *hints = ch->message ? ch->hints : help_fit(f, ch->hints, max, fitted, sizeof fitted);
	if (!ch->message && ch->short_hints && width_in(f, hints) > max) {
		f = font_for(TR_HOME_HELP, ch->short_hints);
		hints = help_fit(f, ch->short_hints, max, fitted, sizeof fitted);
	}
	const int h = text_h(TR_HOME_HELP, hints);
	int w = text_w(TR_HOME_HELP, hints);
	if (w > max) w = max;
	struct thm_box b;
	thm_place(&g_t, TI_HOME_HELP, g_large, w, h, &b);
	bar(TI_HOME_HELP, &b, 256);
	int x = b.tx;
	const int y = b.ty;
	const pp_px dim = colour_of(TI_HOME_HELP, ROLE.text_dim);
	if (ch->message || !f) {
		text(TR_HOME_HELP, x, y, max, hints, ch->message ? ROLE.warning : dim, 256, 0);
		return;
	}
	const char *s = hints;
	const int space = f->g[' ' - PP_AA_FIRST].adv;
	char word[64];
	int first = 1; /* the next word starts a pair (hints.h: pairs apart by two spaces or more) */
	while (*s) {
		if (*s == ' ') {
			if (s[1] == ' ') first = 1;
			x += space;
			s++;
			continue;
		}
		size_t n = strcspn(s, " ");
		if (n >= sizeof word) n = sizeof word - 1;
		memcpy(word, s, n);
		word[n] = 0;
		if (x + pp_aa_width(f, word) > b.tx + max) return;
		x = pp_aa_text(f, x, y, word, pp_hints_word_is_button(s, n, first) ? ROLE.hint_key : dim, 256);
		first = 0;
		s += n;
	}
}

/* The clock and the status of the home (TI_HOME_*) or the game lists (TI_GAMES_*), each in its box where placed
 * (lists: only those the theme moved out of the title bar). The status: the clock first when joined, then the text and
 * the icons in the theme's order, its gap apart. def: the texts' colour where the item has none of its own; ink the
 * icons' (NULL: the menu's own). With title_h: nothing drawn; the leftmost of their boxes that reach into the top
 * title_h px (INT_MAX: none). */
static int clock_status(const struct cr_chrome *ch, int games, pp_px def, const struct cr_ink *ink, int title_h)
{
	const int ci = games ? TI_GAMES_CLOCK : TI_HOME_CLOCK, si = games ? TI_GAMES_STATUS : TI_HOME_STATUS;
	const int cr = TR_ITEM(ci), sr = TR_ITEM(si);
	const int joined = g_t.v[games ? THM_GAMES_STATUS_CLOCK : THM_HOME_STATUS_CLOCK] == THM_CLOCK_JOINED && placed(si);
	const int has_clock = ch->clock && ch->clock[0];
	const pp_px clock_c = ch->clock_message ? ROLE.warning : colour_of(joined ? si : ci, def);
	char up[40];
	const char *clock = has_clock ? in_case(g_t.v[THM_FONT_CASE + (joined ? sr : cr)], ch->clock, up, sizeof up) : "";
	int left = INT_MAX;
	if (has_clock && !joined && placed(ci)) {
		const int w = text_w(cr, clock);
		struct thm_box b;
		thm_place(&g_t, ci, g_large, w, text_h(cr, clock), &b);
		if (title_h && b.y < title_h) left = b.x;
		if (!title_h) {
			bar(ci, &b, 256);
			text(cr, b.tx, b.ty, w, clock, clock_c, 256, 0);
		}
	}
	if (!placed(si)) return left;
	char sup[40];
	const char *status = ch->status ? in_case(g_t.v[THM_FONT_CASE + sr], ch->status, sup, sizeof sup) : "";
	const int h = text_h(sr, status);
	const int tw = status[0] ? text_w(sr, status) : 0;
	const int cw = joined && has_clock ? text_w(sr, clock) : 0, gap = g_t.v[games ? THM_GAMES_STATUS_GAP : THM_HOME_STATUS_GAP];
	const int parts = (cw > 0) + (tw > 0) + (ch->icons_w > 0);
	const int bh = h > ch->icons_h ? h : ch->icons_h;
	const int w = cw + tw + ch->icons_w + (parts > 1 ? (parts - 1) * gap : 0);
	if (!w) return left;
	struct thm_box b;
	thm_place(&g_t, si, g_large, w, bh, &b);
	if (title_h) return b.y < title_h && b.x < left ? b.x : left;
	bar(si, &b, 256);
	int x = b.tx;
	const int y = b.ty;
	if (cw) {
		text(sr, x, y + (bh - text_h(sr, clock)) / 2, cw, clock, clock_c, 256, 0);
		x += cw + gap;
	}
	const int before = g_t.v[games ? THM_GAMES_STATUS_ICONS : THM_HOME_STATUS_ICONS] == THM_ICONS_BEFORE;
	for (int i = 0; i < 2; i++) {
		const int icons_now = (i == 0) == before;
		if (icons_now && ch->icons_w) {
			if (ch->icons) ch->icons(x, y + (bh - ch->icons_h) / 2, ink);
			x += ch->icons_w + gap;
		} else if (!icons_now && tw) {
			text(sr, x, y + (bh - h) / 2, tw, status, colour_of(si, def), 256, 0);
			x += tw + gap;
		}
	}
	return left;
}

/* The home view's clock and status. Row: the icons in the status role, dim in the line role, the battery's inside the
 * background (no bar under them); artwork: the menu's own (on its bar). */
static void bars(const struct cr_chrome *ch)
{
	const struct cr_ink ink = { ROLE.status, ROLE.line, ROLE.background };
	clock_status(ch, 0, ROLE.text, row_layout() ? &ink : NULL, 0);
}

/* The frame's first layer: the home view's background picture once it is in (Background at Theme), else the
 * theme's background under every screen (chrome.h) when it has one, else the background role's colour. */
static void background(void)
{
	if (!g_plain && g_t.v[THM_HOME_BG] && atomic_load_explicit(&g_pic_state[PIC_HOME_BG], memory_order_acquire) == S_READY &&
	    pp_img_cover(&g_pic[PIC_HOME_BG]) == 0)
		return;
	if (!g_plain && !g_t.v[THM_HOME_BG] && pp_chrome_has_picture()) {
		pp_chrome_background();
		return;
	}
	const size_t px = (size_t)pp_screen.w * (size_t)pp_screen.h;
	const pp_px bg = ROLE.background;
	if (!bg) memset(pp_frame, 0, sizeof(pp_px) * px);
	else for (size_t i = 0; i < px; i++) pp_frame[i] = bg;
}

static void bg_frame(const struct cr_item *it, int n, int sel, const struct cr_move *mv);

/* The status's and the clock's fonts are in (or in the menu's own font). */
static int status_font_in(void)
{
	return (!thm_face(&g_t, TR_HOME_STATUS)[0] || font(TR_HOME_STATUS)) && (!thm_face(&g_t, TR_HOME_CLOCK)[0] || font(TR_HOME_CLOCK));
}

void cr_draw(const struct cr_item *it, int n, int sel, const struct cr_move *mv, const struct cr_chrome *ch)
{
	if (!ready_theme()) { /* still reading the values (a refused theme is never drawn: ui.c) */
		memset(pp_frame, 0, sizeof(pp_px) * (size_t)pp_screen.w * (size_t)pp_screen.h);
		return;
	}
	if (n <= 0) { /* the systems not known yet: the fonts, the background and the fallback start loading; the bars only */
		for (int r = 0; r < VIEW_ROLES; r++) font_slot(view_roles()[r]);
		bg_in();
		entry_of(THM_DEFAULT_KEY);
		background();
		if (status_font_in()) bars(ch); /* in the theme's font, never the menu's first */
		return;
	}
	request(it, n, sel);
	g_frame_ms = now_ms();
	if (!g_shown) { /* the first screen: the bars only until its visible pictures are in, then all at once */
		if (!visible_in(it, n, sel)) {
			background();
			if (status_font_in()) bars(ch);
			return;
		}
		g_shown = 1;
		int now_in = 0;
		for (int i = 0; i < g_n_ent; i++) {
			if (atomic_load_explicit(&g_ent[i].state, memory_order_acquire) != S_READY) continue;
			now_in++;
			g_ent[i].ready_ms = g_instant ? 0 : g_frame_ms; /* at boot no fade for what is in now; later all fade from here */
		}
		if (pp_testlog) pp_log_event("artbook_visible", "after_open_ms=%llu entries_in=%d of=%d instant=%d",
		                             (unsigned long long)(now_ms() - g_open_ms), now_in, g_n_ent, g_instant);
	}
	if (g_tb_ok && !g_plain) bg_frame(it, n, sel, mv);
	else background();
	void (*pictures)(const struct cr_item *, int, int, int, float) = row_layout() ? row : carousel;
	void (*words)(const struct cr_item *, int) = row_layout() ? name_count : info;
	if (mv) { /* the pictures, still this far from rest; the old words out, the new in */
		float p = cr_ease(mv->t), f = (float)step_px() * mv->start * (1 - p);
		int off = (int)(f + (f >= 0 ? 0.5f : -0.5f));
		pictures(it, n, sel, off, mv->start < 0 ? -mv->start : mv->start);
		words(&it[wrap(mv->from, n)], (int)(256 * (1 - p)));
		words(&it[sel], (int)(256 * p));
	} else {
		pictures(it, n, sel, 0, 0);
		words(&it[sel], 256);
	}
	help(ch);
	bars(ch);
}

void cr_hide_selected(int on) { g_hide_sel = on ? 1 : 0; }

/* ---- the text items on the game lists and the list and grid homes ---- */

/* The items a screen may have placed: the home's clock and status (list and grid views), every game list's. */
static int on_screen(int item, int games) { return games ? item >= TI_GAMES_NAME : item == TI_HOME_CLOCK || item == TI_HOME_STATUS; }

static int movable(int item, int games)
{
	return ready_theme() && on_screen(item, games) && (games || g_t.v[THM_VIEW_HOME] == HV_LIST || g_t.v[THM_VIEW_HOME] == HV_GRID);
}

int cr_item_placed(int item, int games) { return movable(item, games) && placed(item); }

int cr_items_placed(int games)
{
	int n = 0;
	for (int i = 0; i < TI_COUNT; i++) n += cr_item_placed(i, games);
	return n;
}

int cr_item_hidden(int item) { return ready_theme() && !IV(item, TIV_VISIBLE); }

pp_px cr_item_colour(int item, pp_px def) { return ready_theme() ? colour_of(item, def) : def; }

void cr_item_draw(int item, const char *s, pp_px def)
{
	if (cr_item_placed(item, item >= TI_GAMES_NAME)) item_text(item, s, def, 256, 0);
}

void cr_items_status(const struct cr_chrome *ch, int games, pp_px def)
{
	if (!ready_theme() || (!cr_item_placed(games ? TI_GAMES_CLOCK : TI_HOME_CLOCK, games) &&
	                       !cr_item_placed(games ? TI_GAMES_STATUS : TI_HOME_STATUS, games)))
		return;
	clock_status(ch, games, def, NULL, 0);
}

/* A placed item's box for its text s (in its case). */
static void item_box(int item, const char *s, struct thm_box *b)
{
	char up[160];
	const int role = TR_ITEM(item);
	const char *shown = in_case(g_t.v[THM_FONT_CASE + role], s, up, sizeof up);
	thm_place(&g_t, item, g_large, text_w(role, shown), text_h(role, shown), b);
}

int cr_items_title_left(int games, int title_h, const struct cr_chrome *ch, const char *name, const char *place)
{
	if (!ready_theme()) return INT_MAX;
	const int moved = cr_item_placed(games ? TI_GAMES_CLOCK : TI_HOME_CLOCK, games) || cr_item_placed(games ? TI_GAMES_STATUS : TI_HOME_STATUS, games);
	int left = moved ? clock_status(ch, games, 0, NULL, title_h) : INT_MAX;
	for (int i = TI_GAMES_NAME; games && i <= TI_GAMES_PLACE; i++) {
		struct thm_box b;
		if (!cr_item_placed(i, 1)) continue;
		item_box(i, i == TI_GAMES_NAME ? name : place, &b);
		if (b.y < title_h && b.x < left) left = b.x;
	}
	return left;
}

/* The fonts of the items placed on the game lists and the list and grid homes: asked for with the chrome's. */
static int items_fonts_in(int front)
{
	int in = 1;
	for (int i = 0; i < TI_COUNT; i++) {
		if (!cr_item_placed(i, 0) && !cr_item_placed(i, 1)) continue;
		const char *face = thm_face(&g_t, TR_ITEM(i));
		if (!face[0]) continue;
		struct font *f = slot_for_at(face, role_px(TR_ITEM(i), g_large), front);
		in &= !f || atomic_load_explicit(&f->state, memory_order_acquire) == S_READY;
	}
	return in;
}

const struct pp_img *cr_selected_icon(const struct cr_item *it, int n, int sel, const struct cr_move *mv, int *cx, int *cy)
{
	if (!ready_theme() || !row_layout() || n <= 0 || sel < 0 || sel >= n || !g_shown) return NULL;
	struct entry *e = ready(key_of(&it[sel])), *d;
	if (!e || fade_of(e) < 256) return NULL;
	const struct pp_img *a = e->label_sel.px && label_fade(e) >= 256 ? &e->label_sel : &e->icon_sel;
	if (!a->px) { /* none of its own: the theme's fallback, as row() draws it */
		if (!(d = ready(THM_DEFAULT_KEY)) || !d->icon_sel.px) return NULL;
		a = &d->icon_sel;
	}
	int off = 0;
	if (mv) {
		float p = cr_ease(mv->t), f = (float)step_px() * mv->start * (1 - p);
		off = (int)(f + (f >= 0 ? 0.5f : -0.5f));
	}
	*cx = X(THM_HOME_ROW_X) + off;
	*cy = Y(THM_HOME_ROW_Y);
	return a;
}

/* ---- host tests ---- */

/* themev2.h thm_measure on the roles' atlases (struct pp_aafont[TR_COUNT]): a role without one in the menu's body
 * font. */
static int m_width(void *u, int r, const char *s)
{
	const struct pp_aafont *f = &((const struct pp_aafont *)u)[r];
	return f->cov ? pp_aa_width(f, s) : (int)pp_utf8_cols(s, strlen(s)) * pp_font_body.w;
}
static int m_height(void *u, int r)
{
	const struct pp_aafont *f = &((const struct pp_aafont *)u)[r];
	return f->cov ? f->ascent + f->descent : pp_font_body.h;
}
static int m_covers(void *u, int r, const char *s)
{
	const struct pp_aafont *f = &((const struct pp_aafont *)u)[r];
	return !f->cov || pp_aa_covers(f, s);
}
static int m_help_width(void *u, const char *hints, int max)
{
	const struct pp_aafont *f = &((const struct pp_aafont *)u)[TR_HOME_HELP];
	char fitted[256];
	const char *s = help_fit(f->cov ? f : NULL, hints, max, fitted, sizeof fitted);
	return m_width(u, TR_HOME_HELP, s);
}

int cr_layout_check(const char *dir, int w, int h, int large, const char *const *titles, int ntitles,
                    const char *const *hints, int nhints, const char *const *rhints, int nrhints, char *why, size_t whylen)
{
	struct pp_thm t;
	struct tp_pack pk = { .fd = -1 };
	struct pp_aafont f[TR_COUNT], wide[TR_COUNT];
	char path[800], rel[TP_NAME + 8], tw[160];
	int bad = 0;
	const int zh = pp_lang_current() == PP_LANG_ZH;
	memset(f, 0, sizeof f);
	memset(wide, 0, sizeof wide);
	snprintf(path, sizeof path, "%s/%dx%d.pack", dir, w, h);
	if (tp_open(&pk, path, tw, sizeof tw)) {
		snprintf(why, whylen, "theme pack %s refused: %s", path, tw);
		return -1;
	}
	const struct tp_item *vi = tp_find(&pk, THM_ITEM_VALUES);
	uint8_t *vb = tp_read(&pk, vi);
	const int have = vb != NULL, vok = have && thm_decode(&t, vb, vi->len, tw, sizeof tw) == 0;
	free(vb);
	if (!vok) {
		snprintf(why, whylen, "theme pack %s: %s", path, have ? tw : "no values");
		tp_close(&pk);
		return -1;
	}
	const int row = t.v[THM_VIEW_HOME] == HV_ROW;
	if (!row && t.v[THM_VIEW_HOME] != HV_ARTWORK) { /* list or grid: Hangar's own screens, checked with them */
		tp_close(&pk);
		return 0;
	}
	const int *roles = row ? g_roles_row : g_roles_artwork;
	for (int k = 0; k < VIEW_ROLES && !bad; k++) {
		const int r = roles[k];
		const char *face = thm_face(&t, r);
		if (!face[0]) continue; /* the menu's own font: measured in its cells */
		int px = t.v[(large ? THM_FONT_PX_LARGE : THM_FONT_PX) + r];
		snprintf(rel, sizeof rel, THM_ITEM_FONT, face, px);
		const struct tp_item *it = tp_find(&pk, rel);
		uint8_t *b = tp_read(&pk, it);
		if (!b || pp_aafont_from(&f[r], b, it->len)) {
			snprintf(why, whylen, "carousel: no font %s in %s", rel, path);
			bad = 1;
		}
		free(b);
		if (!zh || bad) continue;
		/* Chinese: the role's atlas of the home views' own wide characters (THM_CJK_FACE). */
		snprintf(rel, sizeof rel, THM_ITEM_FONT, THM_CJK_FACE, px);
		it = tp_find(&pk, rel);
		b = tp_read(&pk, it);
		if (!b || pp_aafont_from(&wide[r], b, it->len) || !wide[r].nlisted) {
			snprintf(why, whylen, "carousel: no font %s in %s", rel, path);
			bad = 1;
		}
		free(b);
		f[r].wide = &wide[r];
	}
	tp_close(&pk);
	if (!bad) {
		char count[64], clock[2][40], osd[2][40], lw[160];
		snprintf(count, sizeof count, TN("%d game", "%d games", 9999), 9999); /* ui.c's count */
		/* Every text of the home views' own has its glyphs in the role's atlases (Chinese: THM_CJK_FACE's, made from the
		 * catalogue's translations of these texts by our build); other texts, a message in the help bar, fall back to
		 * the bitmap font. */
		snprintf(clock[0], sizeof clock[0], T("%d:%02d am"), 12, 59);
		snprintf(clock[1], sizeof clock[1], T("%d:%02d pm"), 12, 59);
		snprintf(osd[0], sizeof osd[0], T("Vol %d"), 100);
		snprintf(osd[1], sizeof osd[1], T("Brightness %d"), 10);
		const char *const clocks[2] = { clock[0], clock[1] }, *const osds[2] = { osd[0], osd[1] };
		const struct thm_measure m = { f, m_width, m_height, m_covers, m_help_width };
		const struct thm_texts x = { titles, ntitles, hints, nhints, rhints, nrhints, count, clocks, 2, osds, 2, T("%s \xc2\xb7 %s"), 1 };
		if (thm_home_check(&t, w, h, large, &m, &x, lw, sizeof lw)) {
			snprintf(why, whylen, "carousel: %s", lw);
			bad = 1;
		}
	}
	for (int r = 0; r < TR_COUNT; r++) {
		pp_aafont_free(&f[r]);
		pp_aafont_free(&wide[r]);
	}
	return bad ? -1 : 0;
}

const struct shf_values *cr_shelf(const char **why)
{
	if (why) *why = g_shelf_why;
	return ready_theme() && g_shelf_ok ? &g_shelf : NULL;
}

const struct pp_img *cr_picture(const char *name, int *in, uint64_t *ready_ms)
{
	*in = 0;
	if (ready_ms) *ready_ms = 0;
	if (!ready_theme() || !name[0]) {
		*in = -1;
		return NULL;
	}
	struct named *k = NULL;
	const uint32_t hash = shf_fnv1a((const uint8_t *)name, strlen(name));
	for (int i = 0; i < g_n_named && !k; i++)
		if (g_named[i].hash == hash && !strcmp(g_named[i].name, name)) k = &g_named[i];
	if (!k) {
		if (g_n_named == MAX_NAMED || strlen(name) >= TP_NAME) {
			*in = -1;
			return NULL;
		}
		k = &g_named[g_n_named];
		snprintf(k->name, sizeof k->name, "%s", name);
		k->hash = hash;
		atomic_store(&k->state, S_QUEUED);
		queue(NAMED_JOB(g_n_named++));
		return NULL;
	}
	if (atomic_load_explicit(&k->state, memory_order_acquire) != S_READY) return NULL;
	*in = k->img.px ? 1 : -1;
	if (ready_ms) *ready_ms = k->ready_ms;
	return k->img.px ? &k->img : NULL;
}

/* ---- per-system backgrounds (themebg.h) ---- */

/* What a home entry or a game list draws under it, by number: a per-system picture (1..), the theme's single
 * background (picture, tile or the background role's colour: BG_SINGLE), the home view's own picture (BG_HOME), or
 * the fade buffer (BG_BUF, the fade's own). */
#define BG_SINGLE 0
#define BG_HOME (-1)
#define BG_BUF (-2)
#define BG_NONE (-3)
/* The fade's rows go in this many parts at once on the cores (bands.h). */
#define BG_PARTS 8

/* key's picture on the home (home 1: home.background.* first, then the home view's own picture) or on its game lists;
 * Background other than Theme: the single one (which then is the colour). */
static int bg_id(const char *key, int home)
{
	if (!g_tb_ok || g_plain) return BG_SINGLE;
	const struct tbg_entry *e = tbg_find(&g_tb, key ? key : THM_SETTINGS_KEY);
	if (home && e && e->home) return e->home;
	if (home && g_t.v[THM_HOME_BG]) return BG_HOME;
	return e ? e->games : BG_SINGLE;
}

/* The slot of picture pic, asked for now (front: next after the job under way, else at the queue's end) when it is
 * not held or being read: a free slot, else the least recently used picture let go (tbg_ring_slot); NULL when every
 * slot is being read or pinned. Counts as a use. UI thread. */
static struct bgslot *bg_ask(int pic, int front)
{
	struct tbg_slot s[TBG_HELD];
	for (int i = 0; i < TBG_HELD; i++) {
		s[i] = g_bgs[i].s;
		s[i].ready = atomic_load_explicit(&g_bgs[i].state, memory_order_acquire) == S_READY;
	}
	const int k = tbg_ring_slot(s, TBG_HELD, pic);
	if (k < 0) return NULL;
	struct bgslot *b = &g_bgs[k];
	b->s.used = ++g_bg_tick;
	if (b->s.pic == pic) return b;
	if (b->s.pic) { /* let go: read and not pinned */
		atomic_fetch_sub(&g_held, img_bytes(&b->img));
		pp_img_free(&b->img);
	}
	b->s.pic = pic;
	atomic_store(&b->state, S_QUEUED);
	queue_at(BGS_JOB(k), front);
	return b;
}

/* Picture pic's pixels once read (asked for when not), else NULL (*in 0 being read, -1 missing). */
static const uint32_t *bg_pixels(int pic, int front, int *in)
{
	struct bgslot *b = bg_ask(pic, front);
	*in = 0;
	if (!b || atomic_load_explicit(&b->state, memory_order_acquire) != S_READY) return NULL;
	*in = b->img.px ? 1 : -1;
	return b->img.px;
}

const uint32_t *cr_system_background(const char *key, int home, int *waiting)
{
	*waiting = 0;
	if (!ready_theme()) return NULL;
	const int id = bg_id(key, home);
	if (id <= 0) return NULL;
	int in;
	const uint32_t *px = bg_pixels(id, 1, &in);
	*waiting = in == 0;
	return px;
}

void cr_system_background_ahead(const char *key, int home)
{
	if (!ready_theme()) return;
	const int id = bg_id(key, home);
	int in;
	if (id > 0) bg_pixels(id, 0, &in);
}

/* A layer of the background: a picture of the screen's size, a tile from the top left, or a colour. */
struct layer { const uint32_t *px; int w, h, tile; pp_px c; };

/* The home's fade between two backgrounds, with a move (by_move: as the move's easing, the move held part way held
 * too) or over fade_in_ms (a picture that came in after its move). A move that comes while a fade is under way copies
 * the fade as it is into the buffer, and the next fade starts from there. UI thread. */
static struct {
	int set;              /* the first frame with the table drawn */
	int to, from;         /* the backgrounds (BG_*, or a picture), from only while active */
	int active, by_move;
	float k;              /* the share of to */
	uint64_t t0;          /* a timed fade's start */
	int sel;              /* the selection at the last frame */
	int want;             /* its background, drawn or not yet in */
	int moved;            /* a move came since the pack opened: a late picture fades in, not cut */
	int want_late;        /* test boots: the picture wanted but not in yet, and since when */
	uint64_t want_since;
	unsigned frames;      /* test boots: frames that mixed, their mixing time, and the system faded to */
	uint64_t mix_sum, mix_max;
	char sys[TBG_KEY];
} g_bf;
static uint32_t *g_bf_buf; /* the screen's size: a fade copied as it was when a move came */

static int bg_fading(void) { return g_tb_ok && g_bf.active && !g_bf.by_move; }

/* The layer for a background; 0 when it is a per-system picture not in yet. */
static int layer_of(int id, struct layer *l, int front)
{
	memset(l, 0, sizeof *l);
	l->c = ROLE.background;
	if (id > 0) {
		int in;
		l->px = bg_pixels(id, front, &in);
		if (in < 0) return layer_of(BG_SINGLE, l, front); /* missing or damaged: the theme's single background */
		l->w = pp_screen.w, l->h = pp_screen.h;
		return l->px != NULL;
	}
	if (id == BG_BUF) {
		l->px = g_bf_buf, l->w = pp_screen.w, l->h = pp_screen.h;
		return 1;
	}
	if (id == BG_HOME) { /* the home view's own picture once in, else the colour (background()) */
		const struct pp_img *p = &g_pic[PIC_HOME_BG];
		if (atomic_load_explicit(&g_pic_state[PIC_HOME_BG], memory_order_acquire) == S_READY && p->px && p->w == pp_screen.w &&
		    p->h == pp_screen.h)
			l->px = p->px, l->w = p->w, l->h = p->h;
		return 1;
	}
	if (!g_plain && !g_t.v[THM_HOME_BG]) l->px = pp_chrome_picture(&l->w, &l->h, &l->tile); /* the theme's own, as chrome draws it */
	return 1;
}

/* Row y of a layer: the picture's own row, or the tile's or the colour's in tmp (the screen's width). */
static const uint32_t *layer_row(const struct layer *l, int y, uint32_t *tmp)
{
	const int W = pp_screen.w;
	if (l->px && !l->tile) return l->px + (size_t)y * (size_t)l->w;
	if (l->px) {
		const uint32_t *row = l->px + (size_t)(y % l->h) * (size_t)l->w;
		for (int x = 0; x < W;) {
			const int n = l->w < W - x ? l->w : W - x;
			memcpy(tmp + x, row, (size_t)n * sizeof *tmp);
			x += n;
		}
		return tmp;
	}
	for (int x = 0; x < W; x++) tmp[x] = l->c;
	return tmp;
}

/* The two layers mixed into dst (the screen's size), b at k/255: parts of the rows at once on the cores. */
struct mix_job { const struct layer *a, *b; uint32_t *dst; unsigned k; uint32_t *tmp; };

static void mix_part(void *arg, int part)
{
	const struct mix_job *j = arg;
	const int W = pp_screen.w, H = pp_screen.h, y0 = H * part / BG_PARTS, y1 = H * (part + 1) / BG_PARTS;
	uint32_t *ta = j->tmp + (size_t)part * 2 * (size_t)W, *tb = ta + W;
	for (int y = y0; y < y1; y++)
		pp_row_mix(j->dst + (size_t)y * (size_t)W, layer_row(j->a, y, ta), layer_row(j->b, y, tb), W, j->k);
}

static void mix(const struct layer *a, const struct layer *b, unsigned k, uint32_t *dst)
{
	static uint32_t *tmp;
	static int tmp_w;
	if (tmp_w != pp_screen.w) { /* two rows a part for tiles and colours */
		free(tmp);
		tmp = malloc((size_t)pp_screen.w * 2 * BG_PARTS * sizeof *tmp);
		tmp_w = tmp ? pp_screen.w : 0;
	}
	if (!tmp) { /* no memory: the fade's end at once (a tile as its colour) */
		const size_t px = (size_t)pp_screen.w * (size_t)pp_screen.h;
		if (b->px && !b->tile) memcpy(dst, b->px, px * sizeof *dst);
		else for (size_t i = 0; i < px; i++) dst[i] = b->c;
		return;
	}
	struct mix_job j = { a, b, dst, k, tmp };
	bands_run(mix_part, &j, BG_PARTS);
}

/* One layer as the whole frame. */
static void draw_layer(const struct layer *l)
{
	const size_t px = (size_t)pp_screen.w * (size_t)pp_screen.h;
	if (l->tile) pp_chrome_background(); /* the theme's tile (the only one), as every screen draws it */
	else if (l->px) memcpy(pp_frame, l->px, px * sizeof *pp_frame);
	else if (!l->c) memset(pp_frame, 0, px * sizeof *pp_frame);
	else for (size_t i = 0; i < px; i++) pp_frame[i] = l->c;
}

/* A fade from what is on show now to `to`: when one is under way, it is copied as it is into the buffer first. */
static void bg_start(int to, int by_move)
{
	if (g_bf.active) {
		struct layer a, b;
		if (!g_bf_buf) g_bf_buf = malloc((size_t)pp_screen.w * (size_t)pp_screen.h * sizeof *g_bf_buf);
		if (g_bf_buf && layer_of(g_bf.from, &a, 0) && layer_of(g_bf.to, &b, 0)) {
			mix(&a, &b, (unsigned)(g_bf.k * 255 + 0.5f), g_bf_buf);
			g_bf.from = BG_BUF;
		} else {
			g_bf.from = g_bf.to; /* no memory: from the old picture again */
		}
	} else {
		g_bf.from = g_bf.to;
	}
	g_bf.to = to;
	g_bf.active = 1;
	g_bf.by_move = by_move;
	g_bf.k = 0;
	g_bf.t0 = now_ms();
}

/* The home's background with it[sel] selected: its picture (asked for first), cut or faded to as background.change
 * says when the selection's changes it; until a picture is in, the one on show stays. At rest, the neighbours' pictures
 * and the selection's game lists' are read ahead. */
static void bg_frame(const struct cr_item *it, int n, int sel, const struct cr_move *mv)
{
	const int want = bg_id(key_of(&it[sel]), 1), moved = sel != g_bf.sel;
	struct layer w;
	const int have = layer_of(want, &w, 1);
	g_bf.sel = sel;
	g_bf.want = want;
	if (moved && mv) g_bf.moved = 1;
	if (pp_testlog) { /* a picture wanted that was not in memory: when it comes */
		if (!have && g_bf.want_late != want) g_bf.want_late = want, g_bf.want_since = now_ms();
		else if (have && g_bf.want_late == want && want > 0) {
			pp_log_event("bg_late", "sys=%s pic=%d wait_ms=%llu", key_of(&it[sel]), want, (unsigned long long)(now_ms() - g_bf.want_since));
			g_bf.want_late = BG_NONE;
		}
	}
	if (!g_bf.set) {
		g_bf.set = 1;
		g_bf.to = have ? want : g_t.v[THM_HOME_BG] ? BG_HOME : BG_SINGLE;
		g_bf.active = 0;
	} else if (have && want != g_bf.to) {
		const int fade = g_tb.change == TBG_CHANGE_FADE && g_shown;
		if (fade && moved && mv) bg_start(want, 1);
		else if (fade && g_bf.moved && g_t.v[THM_FADE_IN_MS] > 0) bg_start(want, 0);
		else g_bf.to = want, g_bf.active = 0;
		snprintf(g_bf.sys, sizeof g_bf.sys, "%s", key_of(&it[sel]));
	} else if (moved && mv && g_bf.active && g_bf.by_move) {
		bg_start(g_bf.to, 1); /* a new move during the fade: on from where it is, with this move */
	}
	if (g_bf.active) {
		if (g_bf.by_move) g_bf.k = mv ? cr_ease(mv->t) : 1;
		else {
			const uint64_t ms = (uint64_t)g_t.v[THM_FADE_IN_MS], age = g_frame_ms > g_bf.t0 ? g_frame_ms - g_bf.t0 : 0;
			g_bf.k = age >= ms ? 1 : (float)age / (float)ms;
		}
		if (g_bf.k >= 1) g_bf.active = 0;
	}
	for (int i = 0; i < TBG_HELD; i++) /* on show, and fading out */
		g_bgs[i].s.pinned = g_bgs[i].s.pic && (g_bgs[i].s.pic == g_bf.to || (g_bf.active && g_bgs[i].s.pic == g_bf.from));
	struct layer a, b;
	layer_of(g_bf.to, &b, 1);
	const unsigned k = (unsigned)(g_bf.k * 255 + 0.5f);
	if (g_bf.active && k > 0 && layer_of(g_bf.from, &a, 0)) {
		const uint64_t t0 = now_us();
		mix(&a, &b, k, pp_frame);
		const uint64_t us = now_us() - t0;
		g_bf.frames++;
		g_bf.mix_sum += us;
		if (us > g_bf.mix_max) g_bf.mix_max = us;
	} else if (g_bf.active) {
		layer_of(g_bf.from, &a, 0);
		draw_layer(&a);
	} else {
		draw_layer(&b);
	}
	if (!mv && !g_bf.active) { /* at rest: what a move by one and the A key need next, behind the rest */
		const int ahead[3] = { bg_id(key_of(&it[wrap(sel + 1, n)]), 1), bg_id(key_of(&it[wrap(sel - 1, n)]), 1), bg_id(key_of(&it[sel]), 0) };
		for (int i = 0; i < 3; i++) {
			int in;
			if (ahead[i] > 0) bg_pixels(ahead[i], 0, &in);
		}
	}
}

int cr_bg_settled(int home)
{
	if (!ready_theme() || !g_tb_ok) return 1;
	for (int i = 0; i < TBG_HELD; i++)
		if (atomic_load_explicit(&g_bgs[i].state, memory_order_acquire) == S_QUEUED) return 0;
	return !home || !g_bf.set || (!g_bf.active && g_bf.to == g_bf.want);
}

void cr_bg_fade_stats(unsigned *frames, double *avg_ms, double *max_ms, const char **sys)
{
	*frames = g_bf.frames;
	*avg_ms = g_bf.frames ? g_bf.mix_sum / 1000.0 / g_bf.frames : 0;
	*max_ms = g_bf.mix_max / 1000.0;
	*sys = g_bf.sys;
	g_bf.frames = 0;
	g_bf.mix_sum = g_bf.mix_max = 0;
}

/* Everything of the per-system backgrounds goes with the pack (cr_close, the loader idle). */
static void bg_close(void)
{
	for (int i = 0; i < TBG_HELD; i++) {
		pp_img_free(&g_bgs[i].img);
		memset(&g_bgs[i].s, 0, sizeof g_bgs[i].s);
		atomic_store(&g_bgs[i].state, S_NEW);
	}
	free(g_bf_buf);
	g_bf_buf = NULL;
	memset(&g_bf, 0, sizeof g_bf);
	g_bf.want_late = BG_NONE;
	g_tb_ok = 0;
	memset(&g_tb, 0, sizeof g_tb);
}
