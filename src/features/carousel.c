/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: a carousel systems screen drawn from a theme folder (carousel.h), laid out
 * at run time and from the theme file.
 *
 * Every value of the look comes from the theme file (themefile.h), for the screen shape nearest to the
 * screen's: positions and sizes as fractions of the screen, the stripes across, colours, opacities, the
 * fonts and their sizes, the move and its timing, the file names. The theme's pictures are made per screen
 * size at build time (scripts/build_theme.py), so nothing is scaled here, and are in one pack per screen
 * size (themepack.h).
 *
 * The loader thread reads the theme file and the pack's index first; then from the pack the fonts, the
 * selected entry's pictures, the ones on screen, the rest. The pack stays open for the run (close-on-exec).
 * A picture fades in once it is in. The UI thread never waits: what is not in yet is not drawn (the screen
 * is black until the theme file is read). */
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "carousel.h"
#include "draw.h"
#include "gfx.h"
#include "hints.h"
#include "lang.h"
#include "testlog.h"
#include "themefile.h"
#include "themepack.h"

#define MAX_KEYS  40
#define MAX_FONTS 24
/* The face name of the Chinese atlases in the pack (scripts/build_theme.py CJK_FACE): the carousel's own texts' wide
 * characters at each role's size, read only while the language is Chinese. */
#define CJK_FACE "cjk"

static uint64_t now_us(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}
static uint64_t now_ms(void) { return now_us() / 1000; }

/* ---- what the loader thread fills: written there, read by the UI thread once its state is READY ---- */

enum { S_NEW, S_QUEUED, S_READY };
static struct tf_theme g_t;       /* the loader's until g_state is CR_READY, then read only */
static const struct tf_shape *g_sh;
static atomic_int g_state;        /* CR_* */
static char g_why[120];
static uint64_t g_theme_us;
static struct entry {
	char key[32];
	atomic_int state;
	struct pp_img art, logo;  /* art.px NULL: none (the fallback is drawn); logo.px NULL: the name instead */
	uint64_t ready_ms;
} g_ent[MAX_KEYS];
static int g_n_ent; /* UI thread only */
static struct font {
	char face[TF_STR_MAX];
	int px;
	atomic_int state;
	struct pp_aafont f;  /* f.cov NULL: missing (the menu's bitmap font instead) */
} g_font[MAX_FONTS];
static int g_n_font;

static char g_dir[512] = "";
static void (*g_wake)(void);
static int g_large;
/* The loader's queue: -1 the theme file, an entry's index, or MAX_KEYS + a font's. */
#define QMAX (MAX_KEYS + MAX_FONTS + 1)
static int g_q[QMAX], g_qlen, g_qhead;
static pthread_mutex_t g_qlock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_qcond = PTHREAD_COND_INITIALIZER;
static int g_thread; /* 0 not started, 1 running, -1 could not start: load on the UI thread */
static atomic_int g_items, g_missing;
static atomic_ullong g_item_bytes, g_load_us, g_held;
/* The pack for this screen's size, open for the run once the theme file is read (the loader's), and its name. */
static struct tp_pack g_pack = { .fd = -1 };
static char g_pack_rel[200];
static int g_theme_ok, g_pack_ok;  /* test boots' lines: the theme file read, the pack's index read */
static uint64_t g_pack_us;
/* The first screen (cr_shown): nothing but the background and the bars until the visible stripes are in;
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
uint64_t cr_theme_us(void) { return g_theme_us; }
void cr_text_size(int large) { g_large = large ? 1 : 0; }
static int ready_theme(void) { return cr_state() == CR_READY; }
int cr_move_ms(void) { return ready_theme() && g_t.g[TF_MOVE_KIND] == TF_MOVE_MIX ? g_t.g[TF_MOVE_MS] : 0; }
int cr_move_pile(void) { return ready_theme() ? g_t.g[TF_MOVE_PILE] : 1; }

float cr_ease(float t)
{
	if (t < 0) t = 0;
	if (t > 1) t = 1;
	if (ready_theme() && g_t.g[TF_MOVE_EASE] == TF_EASE_LINEAR) return t;
	t = 1 - t;
	return 1 - t * t * t; /* cubic-out */
}

/* The theme file, then the pack for this screen's size (its header and index). Either refused: the theme is. */
static void load_theme(void)
{
	char path[800], why[100];
	uint64_t t0 = now_us();
	snprintf(path, sizeof path, "%s/theme.txt", g_dir);
	int ok = tf_load(&g_t, path, g_why, sizeof g_why) == 0;
	if (ok && !(g_sh = tf_shape_for(&g_t, pp_screen.w, pp_screen.h))) {
		snprintf(g_why, sizeof g_why, "no shape");
		ok = 0;
	}
	g_theme_us = now_us() - t0;
	g_theme_ok = ok;
	if (ok) {
		t0 = now_us();
		if (tf_path(g_t.s[TF_FILES_PACK], pp_screen.w, pp_screen.h, NULL, NULL, 0, g_pack_rel, sizeof g_pack_rel)) {
			snprintf(g_why, sizeof g_why, "pack: name too long");
			ok = 0;
		} else {
			snprintf(path, sizeof path, "%s/%s", g_dir, g_pack_rel);
			if (tp_open(&g_pack, path, why, sizeof why)) {
				snprintf(g_why, sizeof g_why, "pack %.48s: %.60s", g_pack_rel, why);
				ok = 0;
			}
		}
		g_pack_us = now_us() - t0;
		g_pack_ok = ok;
	}
	atomic_store_explicit(&g_state, ok ? CR_READY : CR_REFUSED, memory_order_release);
}

/* One item from the pack, named by pattern, decoded by into (pp_img_from or pp_aafont_from); not in the pack or
 * damaged: none (a missing picture or font). Test boots: one line an item, its read and its decode apart. */
static int load_item(const char *kind, const char *name, const char *pattern, const char *key, const char *face, int px,
                     int (*into)(void *, const uint8_t *, size_t), void *dst)
{
	char rel[200];
	uint32_t bytes = 0;
	uint64_t t0 = now_us(), t1 = t0;
	int ok = 0;
	if (tf_path(pattern, pp_screen.w, pp_screen.h, key, face, px, rel, sizeof rel) == 0) {
		const struct tp_item *it = tp_find(&g_pack, rel);
		uint8_t *b = tp_read(&g_pack, it);
		t1 = now_us();
		if (b) {
			bytes = it->len;
			ok = into(dst, b, bytes) == 0;
			free(b);
		}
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

static void load_entry(struct entry *e)
{
	load_item("art", e->key, g_t.s[TF_FILES_ART], e->key, NULL, 0, img_from, &e->art);
	if (!e->art.px) atomic_fetch_add(&g_missing, 1);
	if (strcmp(e->key, g_t.s[TF_FILES_FALLBACK]))
		load_item("logo", e->key, g_t.s[TF_FILES_LOGO], e->key, NULL, 0, img_from, &e->logo);
	atomic_fetch_add(&g_held, (uint64_t)e->art.w * e->art.h * 4 + (uint64_t)e->logo.w * e->logo.h * 4);
}

static void load_font(struct font *f)
{
	char name[TF_STR_MAX + 16];
	snprintf(name, sizeof name, "%s-%d", f->face, f->px);
	load_item("font", name, g_t.s[TF_FILES_FONT], NULL, f->face, f->px, font_from, &f->f);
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
	if (j < 0) {
		load_theme();
		if (pp_testlog) pp_log_event("artbook_file", "kind=theme name=theme.txt ok=%d read_parse_us=%llu", g_theme_ok,
		                             (unsigned long long)g_theme_us);
		if (pp_testlog && g_theme_ok) /* the pack's open and its one read of the header and index */
			pp_log_event("artbook_pack", "name=%s ok=%d items=%d bytes=%u open_read_us=%llu", g_pack_rel, g_pack_ok, g_pack.n,
			             (unsigned)g_pack.size, (unsigned long long)g_pack_us);
	} else if (j < MAX_KEYS) {
		load_entry(&g_ent[j]);
		g_ent[j].ready_ms = now_ms();
		atomic_store_explicit(&g_ent[j].state, S_READY, memory_order_release);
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
		pthread_mutex_unlock(&g_qlock);
		run_job(j);
		if (g_wake) g_wake();
	}
	return NULL;
}

static void queue(int j)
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
	if (g_qlen < QMAX) g_q[g_qlen++] = j;
	pthread_cond_signal(&g_qcond);
	pthread_mutex_unlock(&g_qlock);
}

void cr_open(const char *dir, void (*wake)(void), int instant)
{
	if (cr_state() != CR_CLOSED) return;
	snprintf(g_dir, sizeof g_dir, "%s", dir);
	g_wake = wake;
	g_instant = instant;
	g_open_ms = now_ms();
	atomic_store(&g_state, CR_LOADING);
	queue(-1);
}

/* The entry for an item, made and queued when new; its pictures may not be in yet. */
static const char *key_of(const struct cr_item *it) { return it->key ? it->key : g_t.s[TF_FILES_SETTINGS]; }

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

static int role_px(int role, int large, int h) { return tf_of(g_t.g[(large ? TF_FONT_SIZE_LARGE : TF_FONT_SIZE) + role], h); }

static struct font *slot_for(const char *face, int px)
{
	for (int i = 0; i < g_n_font; i++)
		if (g_font[i].px == px && !strcmp(g_font[i].face, face)) return &g_font[i];
	if (g_n_font == MAX_FONTS) return NULL;
	struct font *f = &g_font[g_n_font];
	snprintf(f->face, sizeof f->face, "%s", face);
	f->px = px;
	atomic_store(&f->state, S_QUEUED);
	queue(MAX_KEYS + g_n_font++);
	return f;
}

static struct font *font_slot(int role) { return slot_for(g_t.s[TF_FONT_FACE + role], role_px(role, g_large, pp_screen.h)); }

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
	struct font *w = pp_lang_current() == PP_LANG_ZH ? slot_for(CJK_FACE, role_px(role, g_large, pp_screen.h)) : NULL;
	f->f.wide = slot_ready(w) && w->f.nlisted ? &w->f : NULL;
	return &f->f;
}

/* The role's font when it has every character of s, else NULL: s is drawn in the menu's bitmap font. */
static const struct pp_aafont *font_for(int role, const char *s)
{
	const struct pp_aafont *f = font(role);
	return f && pp_aa_covers(f, s) ? f : NULL;
}

static int fade_of(const struct entry *e)
{
	const int ms = g_t.g[TF_FADE_IN_MS];
	if (!e->ready_ms) return 256; /* in for the first screen after boot: no fade */
	uint64_t age = g_frame_ms > e->ready_ms ? g_frame_ms - e->ready_ms : 0;
	return ms <= 0 || age >= (uint64_t)ms ? 256 : (int)(age * 256 / (uint64_t)ms);
}

static int wrap(int i, int n) { return ((i % n) + n) % n; }

static int step_px(void)
{
	int s = (int)((int64_t)pp_screen.w * TF_MILLION / g_sh->v[TF_VISIBLE]);
	return s > 0 ? s : 1;
}

/* How many entries either side of the middle can show: half the screen in steps, and the furthest a move
 * starts from. */
static int span(int step, float start)
{
	int whole = (int)start;
	return (pp_screen.w / 2 + step - 1) / step + whole + (start > (float)whole) + 1;
}

/* What to load, in order: the fonts, the selected entry, the fallback, the ones on screen, the rest. */
static void request(const struct cr_item *it, int n, int sel)
{
	for (int r = 0; r < TF_ROLES; r++) font_slot(r);
	entry_of(key_of(&it[sel]));
	entry_of(g_t.s[TF_FILES_FALLBACK]);
	const int k_max = span(step_px(), 0);
	for (int k = 1; k <= k_max; k++) {
		entry_of(key_of(&it[wrap(sel + k, n)]));
		entry_of(key_of(&it[wrap(sel - k, n)]));
	}
	for (int i = 0; i < n; i++) entry_of(key_of(&it[i]));
}

int cr_ready(const struct cr_item *it, int n, int sel, int *all)
{
	*all = 0;
	if (cr_state() == CR_REFUSED) { *all = 1; return 1; }
	if (!ready_theme() || n <= 0) return 0;
	request(it, n, sel);
	int screen = 1;
	for (int r = 0; r < TF_ROLES; r++) {
		struct font *f = font_slot(r);
		if (f && atomic_load(&f->state) != S_READY) screen = 0;
	}
	const int k_max = span(step_px(), 0);
	for (int k = -k_max; k <= k_max; k++)
		if (!ready(key_of(&it[wrap(sel + k, n)]))) screen = 0;
	int every = screen && ready(g_t.s[TF_FILES_FALLBACK]) != NULL;
	for (int i = 0; i < n; i++)
		if (!ready(key_of(&it[i]))) every = 0;
	*all = every;
	return screen;
}

/* The first screen's pictures: every font, the selected entry, and each entry whose stripe shows at rest (its
 * art, or the fallback's where it has none, reaching the screen: the selected one's width stands for all, as
 * the theme's are made the same height). 1 when they are all in. */
static int visible_in(const struct cr_item *it, int n, int sel)
{
	for (int r = 0; r < TF_ROLES; r++) {
		struct font *f = font_slot(r);
		if (f && atomic_load_explicit(&f->state, memory_order_acquire) != S_READY) return 0;
	}
	struct entry *e = ready(key_of(&it[sel])), *d = ready(g_t.s[TF_FILES_FALLBACK]);
	if (!e || !d) return 0;
	const struct pp_img *a = e->art.px ? &e->art : &d->art;
	const int step = step_px(), half = a->px ? a->w / 2 : step / 2;
	for (int k = 1; k * step - half < pp_screen.w / 2 && k <= n / 2; k++)
		if (!ready(key_of(&it[wrap(sel + k, n)])) || !ready(key_of(&it[wrap(sel - k, n)]))) return 0;
	return 1;
}

int cr_shown(void) { return g_shown; }

int cr_fading(void)
{
	if (!ready_theme() || !g_shown) return 0; /* before the first screen is up nothing is drawn to fade */
	const int ms = g_t.g[TF_FADE_IN_MS];
	if (ms <= 0) return 0;
	for (int i = 0; i < g_n_ent; i++) /* not drawn whole yet: the last frame was before its fade's end */
		if (atomic_load(&g_ent[i].state) == S_READY && g_ent[i].ready_ms && g_frame_ms < g_ent[i].ready_ms + (uint64_t)ms)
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

#define X(k) tf_of(g_sh->v[k], pp_screen.w)
#define Y(k) tf_of(g_sh->v[k], pp_screen.h)
static int op_of(int32_t millionths) { return (int)(((int64_t)millionths * 256 + TF_MILLION / 2) / TF_MILLION); }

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
		if (shadow) { /* a soft dark copy first, a sixteenth of the size down and right */
			int o = f->px / 16 > 1 ? f->px / 16 : 1;
			pp_aa_text_fit(f, x + o, y + o, max_w, s, 0x000000, op * op_of(g_t.g[TF_NAME_SHADOW]) / 256, 0);
		}
		pp_aa_text_fit(f, x, y, max_w, s, c, op, 0);
		return;
	}
	if (op < 128) return; /* the bitmap font has no opacity: half way through a fade, it changes */
	pp_text_fit(&pp_font_body, x, y, max_w / pp_font_body.w, s, strlen(s), c);
}

/* One entry's artwork centred on cx, at opacity op (0..256). */
static void panel(const struct cr_item *item, int cx, int op)
{
	struct entry *e = ready(key_of(item)), *d;
	if (!e) return;
	const struct pp_img *a = &e->art;
	int fade = fade_of(e);
	if (!a->px) { /* none of its own: the theme's fallback */
		if (!(d = ready(g_t.s[TF_FILES_FALLBACK])) || !d->art.px) return;
		a = &d->art;
	}
	if (cx + a->w / 2 < 0 || cx - a->w / 2 > pp_screen.w) return;
	pp_img_over(a, cx - a->w / 2, (pp_screen.h - a->h) / 2, op * fade / 256);
}

/* Opacity by the distance from the middle: the selected one's there, the others' a step away and further. */
static int panel_op(int cx, int step)
{
	const int on = op_of(g_t.g[TF_STRIPE_OPACITY]), off = op_of(g_t.g[TF_STRIPE_OPACITY_OTHER]);
	int d = abs(cx - pp_screen.w / 2);
	return d >= step ? off : on - (on - off) * d / step;
}

/* The stripes with sel in the middle, moved right by off pixels. */
static void carousel(const struct cr_item *it, int n, int sel, int off, float start)
{
	const int step = step_px(), k_max = span(step, start);
	for (int k = -k_max; k <= k_max; k++) {
		if (n < 2 * k_max + 1 && (sel + k < 0 || sel + k >= n)) continue; /* few entries: each once */
		int cx = pp_screen.w / 2 + k * step + off;
		panel(&it[wrap(sel + k, n)], cx, panel_op(cx, step));
	}
}

static void bar(int x, int y, int w, int h, int op)
{
	pp_shade(x, y, w, h, (pp_px)g_t.g[TF_BAR_COLOUR], op_of(g_t.g[TF_BAR_OPACITY]) * op / 256);
}

/* The entry's logo (or its name where it has none), and the line under it, at opacity op. */
static void info(const struct cr_item *item, int op)
{
	struct entry *e = ready(key_of(item));
	const pp_px white = (pp_px)g_t.g[TF_TEXT_COLOUR];
	const int cx = X(TF_LOGO_X), cy = Y(TF_LOGO_Y), box_w = X(TF_LOGO_W);
	int has_logo = e && e->logo.px;
	if (has_logo) {
		pp_img_over(&e->logo, cx - e->logo.w / 2, cy - e->logo.h / 2, op * fade_of(e) / 256);
	} else if (e) { /* loaded, no logo: the name in the name font, in the info line's where wider than the box */
		int role = text_w(TF_ROLE_NAME, item->title) <= box_w ? TF_ROLE_NAME : TF_ROLE_INFO;
		int w = text_w(role, item->title);
		if (w > box_w) w = box_w;
		text(role, cx - w / 2, cy - text_h(role, item->title) / 2, box_w, item->title, white, op * fade_of(e) / 256, 1);
	}
	char line[200];
	if (has_logo && item->count) snprintf(line, sizeof line, T("%s \xc2\xb7 %s"), item->title, item->count);
	else if (has_logo) snprintf(line, sizeof line, "%s", item->title);
	else if (item->count) snprintf(line, sizeof line, "%s", item->count);
	else return; /* the name is the logo, and nothing to add */
	const int padx = X(TF_INFO_PAD_X), pady = Y(TF_INFO_PAD_Y), max = pp_screen.w - 2 * padx - 2 * X(TF_INFO_MARGIN);
	int w = text_w(TF_ROLE_INFO, line), y = Y(TF_INFO_Y);
	if (w > max) w = max;
	int x = (pp_screen.w - w) / 2;
	bar(x - padx, y - pady, w + 2 * padx, text_h(TF_ROLE_INFO, line) + 2 * pady, op);
	text(TF_ROLE_INFO, x, y, max, line, white, op, 0);
}

/* Hints wider than max px in f (NULL: the bitmap font): the gaps between pairs narrower, as on the footer line
 * (hints.h pp_hints_fit), until they fit or every gap is two spaces (the narrowest, still too wide: drawn cut). The
 * line to draw: hints itself, or buf. */
static const char *help_fit(const struct pp_aafont *f, const char *hints, int max, char *buf, size_t len)
{
#define HELP_W(t) (f ? pp_aa_width(f, t) : (int)pp_utf8_cols(t, strlen(t)) * pp_font_body.w)
	if (HELP_W(hints) <= max) return hints;
	for (int cols = (int)pp_utf8_cols(hints, strlen(hints)) - 1; cols > 0; cols--) {
		int fits = pp_hints_fit(hints, cols, buf, len);
		if (HELP_W(buf) <= max) return buf;
		if (!fits) return buf; /* every gap at two spaces */
	}
	return hints;
#undef HELP_W
}

/* The help, its bar's bottom at help.bottom, centred on help.x; button names and the rest in two colours. */
static void help(const struct cr_chrome *ch)
{
	if (!ch->hints || !ch->hints[0]) return;
	const int padx = X(TF_HELP_PAD_X), pady = Y(TF_HELP_PAD_Y), h = text_h(TF_ROLE_HELP, ch->hints);
	const int max = pp_screen.w - 2 * padx - 2 * X(TF_HELP_MARGIN);
	char fitted[256];
	const struct pp_aafont *f = font_for(TF_ROLE_HELP, ch->hints); /* the font it is drawn in (NULL: the bitmap font) */
	const char *hints = ch->message ? ch->hints : help_fit(f, ch->hints, max, fitted, sizeof fitted);
	int w = text_w(TF_ROLE_HELP, hints);
	if (w > max) w = max;
	int x = X(TF_HELP_X) - w / 2, y = Y(TF_HELP_BOTTOM) - pady - h;
	if (x < padx) x = padx;
	bar(x - padx, y - pady, w + 2 * padx, h + 2 * pady, 256);
	if (ch->message || !f) {
		text(TF_ROLE_HELP, x, y, max, hints, (pp_px)g_t.g[ch->message ? TF_HELP_MESSAGE_COLOUR : TF_HELP_TEXT_COLOUR], 256, 0);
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
		x = pp_aa_text(f, x, y, word, (pp_px)g_t.g[pp_hints_word_is_button(s, n, first) ? TF_HELP_BUTTON_COLOUR : TF_HELP_TEXT_COLOUR], 256);
		first = 0;
		s += n;
	}
}

/* The clock's bar from its top left (clock.x, clock.y); the status bar's right edge at status.right,
 * centred on status.y. */
static void bars(const struct cr_chrome *ch)
{
	const int h = text_h(TF_ROLE_STATUS, ch->status ? ch->status : "");
	if (ch->clock && ch->clock[0]) {
		int w = text_w(TF_ROLE_STATUS, ch->clock), px = X(TF_CLOCK_PAD_X), py = Y(TF_CLOCK_PAD_Y);
		const int clock_h = text_h(TF_ROLE_STATUS, ch->clock);
		int x = X(TF_CLOCK_X) + px, y = Y(TF_CLOCK_Y) + py;
		bar(x - px, y - py, w + 2 * px, clock_h + 2 * py, 256);
		text(TF_ROLE_STATUS, x, y, w, ch->clock, (pp_px)g_t.g[ch->clock_message ? TF_HELP_MESSAGE_COLOUR : TF_TEXT_COLOUR], 256, 0);
	}
	const int tw = ch->status && ch->status[0] ? text_w(TF_ROLE_STATUS, ch->status) : 0;
	const int gap = tw && ch->icons_w ? X(TF_STATUS_GAP) : 0, bh = h > ch->icons_h ? h : ch->icons_h;
	const int w = tw + gap + ch->icons_w, px = X(TF_STATUS_PAD_X), py = Y(TF_STATUS_PAD_Y);
	if (!w) return;
	int x = X(TF_STATUS_RIGHT) - px - w, y = Y(TF_STATUS_Y) - bh / 2;
	bar(x - px, y - py, w + 2 * px, bh + 2 * py, 256);
	if (tw) text(TF_ROLE_STATUS, x, y + (bh - h) / 2, tw, ch->status, (pp_px)g_t.g[TF_TEXT_COLOUR], 256, 0);
	if (ch->icons_w && ch->icons) ch->icons(x + tw + gap, y + (bh - ch->icons_h) / 2);
}

void cr_draw(const struct cr_item *it, int n, int sel, const struct cr_move *mv, const struct cr_chrome *ch)
{
	const size_t px = (size_t)pp_screen.w * (size_t)pp_screen.h;
	if (!ready_theme()) { /* still reading the theme file (a refused one is never drawn: ui.c) */
		memset(pp_frame, 0, sizeof(pp_px) * px);
		return;
	}
	const pp_px bg = (pp_px)g_t.g[TF_BACKGROUND];
	if (!bg) memset(pp_frame, 0, sizeof(pp_px) * px);
	else for (size_t i = 0; i < px; i++) pp_frame[i] = bg;
	if (n <= 0) { /* the systems not known yet: the fonts and the fallback start loading; the bars only */
		for (int r = 0; r < TF_ROLES; r++) font_slot(r);
		entry_of(g_t.s[TF_FILES_FALLBACK]);
		if (font(TF_ROLE_STATUS)) bars(ch); /* in the theme's font, never the menu's first */
		return;
	}
	request(it, n, sel);
	g_frame_ms = now_ms();
	if (!g_shown) { /* the first screen: the bars only until its visible stripes are in, then all at once */
		if (!visible_in(it, n, sel)) {
			if (font(TF_ROLE_STATUS)) bars(ch);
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
	if (mv) { /* the stripes, centred on sel, still this far from rest; the old logo out, the new in */
		float p = cr_ease(mv->t), f = (float)step_px() * mv->start * (1 - p);
		int off = (int)(f + (f >= 0 ? 0.5f : -0.5f));
		carousel(it, n, sel, off, mv->start < 0 ? -mv->start : mv->start);
		info(&it[wrap(mv->from, n)], (int)(256 * (1 - p)));
		info(&it[sel], (int)(256 * p));
	} else {
		carousel(it, n, sel, 0, 0);
		info(&it[sel], 256);
	}
	help(ch);
	bars(ch);
}

/* ---- host tests ---- */

int cr_layout_check(const char *dir, int w, int h, int large, const char *const *titles, int ntitles,
                    const char *const *hints, int nhints, char *why, size_t whylen)
{
	struct tf_theme t;
	struct tp_pack pk;
	struct pp_aafont f[TF_ROLES], wide[TF_ROLES];
	char path[800], rel[200], tw[160];
	int bad = 0;
	const int zh = pp_lang_current() == PP_LANG_ZH;
	memset(f, 0, sizeof f);
	memset(wide, 0, sizeof wide);
	snprintf(path, sizeof path, "%s/theme.txt", dir);
	if (tf_load(&t, path, tw, sizeof tw)) {
		snprintf(why, whylen, "carousel theme %s refused: %s", path, tw);
		return -1;
	}
	const struct tf_shape *sh = tf_shape_for(&t, w, h);
	tf_path(t.s[TF_FILES_PACK], w, h, NULL, NULL, 0, rel, sizeof rel);
	snprintf(path, sizeof path, "%s/%s", dir, rel);
	if (tp_open(&pk, path, tw, sizeof tw)) {
		snprintf(why, whylen, "carousel pack %s refused: %s", path, tw);
		return -1;
	}
	for (int r = 0; r < TF_ROLES && !bad; r++) {
		int px = tf_of(t.g[(large ? TF_FONT_SIZE_LARGE : TF_FONT_SIZE) + r], h);
		tf_path(t.s[TF_FILES_FONT], w, h, NULL, t.s[TF_FONT_FACE + r], px, rel, sizeof rel);
		const struct tp_item *it = tp_find(&pk, rel);
		uint8_t *b = tp_read(&pk, it);
		if (!b || pp_aafont_from(&f[r], b, it->len)) {
			snprintf(why, whylen, "carousel: no font %s in %s", rel, path);
			bad = 1;
		}
		free(b);
		if (!zh || bad) continue;
		/* Chinese: the role's atlas of the carousel's own wide characters (CJK_FACE). */
		tf_path(t.s[TF_FILES_FONT], w, h, NULL, CJK_FACE, px, rel, sizeof rel);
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
#define RULE(cond, text) do { if (!bad && !(cond)) { snprintf(why, whylen, "carousel: %s", text); bad = 1; } } while (0)
#define SX(k) tf_of(sh->v[k], w)
#define SY(k) tf_of(sh->v[k], h)
	if (!bad) {
		const int lh = f[TF_ROLE_STATUS].ascent + f[TF_ROLE_STATUS].descent, icons = 14;
		const int clock_bottom = SY(TF_CLOCK_Y) + 2 * SY(TF_CLOCK_PAD_Y) + lh;
		const int status_bottom = SY(TF_STATUS_Y) + (lh > icons ? lh : icons) / 2 + SY(TF_STATUS_PAD_Y);
		const int logo_top = SY(TF_LOGO_Y) - SY(TF_LOGO_H) / 2, logo_bottom = logo_top + SY(TF_LOGO_H);
		const int info_top = SY(TF_INFO_Y) - SY(TF_INFO_PAD_Y);
		const int info_bottom = SY(TF_INFO_Y) + f[TF_ROLE_INFO].ascent + f[TF_ROLE_INFO].descent + SY(TF_INFO_PAD_Y);
		const int help_bottom = SY(TF_HELP_BOTTOM);
		const int help_top = help_bottom - f[TF_ROLE_HELP].ascent - f[TF_ROLE_HELP].descent - 2 * SY(TF_HELP_PAD_Y);
		RULE(clock_bottom <= logo_top && status_bottom <= logo_top, "the clock or the status reaches the logo");
		RULE(logo_bottom <= info_top, "the logo reaches the name and count");
		RULE(info_bottom <= help_top, "the name and count reach the help");
		RULE(help_bottom <= h && logo_top >= 0, "off the screen");
		/* Across: the clock ("12:59 pm") and the widest status ("TEST  100%", the two icons: 52 px) apart. */
		int clock_right = SX(TF_CLOCK_X) + 2 * SX(TF_CLOCK_PAD_X) + pp_aa_width(&f[TF_ROLE_STATUS], "12:59 pm");
		int status_left = SX(TF_STATUS_RIGHT) - 2 * SX(TF_STATUS_PAD_X) - pp_aa_width(&f[TF_ROLE_STATUS], "TEST  100%") -
		                  SX(TF_STATUS_GAP) - 52;
		RULE(clock_right + 8 <= status_left, "the clock and the status bars meet");
		char count[64];
		snprintf(count, sizeof count, TN("%d game", "%d games", 9999), 9999); /* ui.c's count */
		/* Every text of the carousel's own has its glyphs in the role's atlases (Chinese: CJK_FACE's, made from the
		 * catalogue's translations of these texts, scripts/build_theme.py CAROUSEL_TEXTS); other texts, a message
		 * in the help bar, fall back to the bitmap font. */
		char clock[2][40], osd[2][40];
		snprintf(clock[0], sizeof clock[0], T("%d:%02d am"), 12, 59);
		snprintf(clock[1], sizeof clock[1], T("%d:%02d pm"), 12, 59);
		snprintf(osd[0], sizeof osd[0], T("Vol %d"), 100);
		snprintf(osd[1], sizeof osd[1], T("Light %d"), 10);
		RULE(pp_aa_covers(&f[TF_ROLE_INFO], count), "the count has a character its atlas lacks");
		for (int i = 0; i < 2; i++)
			RULE(pp_aa_covers(&f[TF_ROLE_STATUS], clock[i]) && pp_aa_covers(&f[TF_ROLE_STATUS], osd[i]),
			     "the clock has a character its atlas lacks");
		for (int i = 0; i < nhints; i++) RULE(pp_aa_covers(&f[TF_ROLE_HELP], hints[i]), "the help has a character its atlas lacks");
		for (int i = 0; i < ntitles && !bad; i++) {
			char line[200];
			snprintf(line, sizeof line, T("%s \xc2\xb7 %s"), titles[i], count);
			RULE(pp_aa_width(&f[TF_ROLE_INFO], line) <= w - 2 * SX(TF_INFO_PAD_X) - 2 * SX(TF_INFO_MARGIN),
			     "a name and count do not fit their line");
			RULE(pp_aa_width(&f[TF_ROLE_NAME], titles[i]) <= SX(TF_LOGO_W) || pp_aa_width(&f[TF_ROLE_INFO], titles[i]) <= SX(TF_LOGO_W),
			     "a name does not fit the logo box");
			RULE(pp_aa_covers(&f[TF_ROLE_NAME], titles[i]) && pp_aa_covers(&f[TF_ROLE_INFO], titles[i]),
			     "a name has a character its atlas lacks");
		}
		const int help_max = w - 2 * SX(TF_HELP_PAD_X) - 2 * SX(TF_HELP_MARGIN);
		for (int i = 0; i < nhints && !bad; i++) {
			char fitted[256];
			RULE(pp_aa_width(&f[TF_ROLE_HELP], help_fit(&f[TF_ROLE_HELP], hints[i], help_max, fitted, sizeof fitted)) <= help_max,
			     "the help does not fit the screen");
		}
	}
#undef RULE
#undef SX
#undef SY
	for (int r = 0; r < TF_ROLES; r++) {
		pp_aafont_free(&f[r]);
		pp_aafont_free(&wide[r]);
	}
	return bad ? -1 : 0;
}
