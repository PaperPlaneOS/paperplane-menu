/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: Recent games (switcher.h). */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/syscall.h>
#endif

#include "chrome.h"
#include "draw.h"
#include "layout.h"
#include "listing.h"
#include "pico8.h"
#include "switcher.h"
#include "ui.h"
#include "ui_colours.h"

#define LAY pp_layout

/* A picture as drawn: RGB565, w x h. */
struct sw_pic { int w, h; uint16_t *px; };

/* A neighbour is 3/4 as tall as the selected picture, so its size depends on which game is selected: each item keeps
 * its picture at up to SW_SIDES heights, made on the thread when the screen asks for them (the neighbours on show,
 * and the ones a move either way would show: SW_NEEDS at most). */
#define SW_SIDES 6
#define SW_NEEDS 6

struct sw_item {
	struct pp_recent_entry e;
	const struct pp_system *sys;
	char title[256];
	struct pp_resume_screen raw; /* the frame as read (raw.px: raw_px) */
	uint16_t *raw_px;
	struct sw_pic sel;           /* scaled to the selected size */
	struct sw_pic side[SW_SIDES]; /* as a neighbour: side[0 .. sides) ready */
	atomic_int sides;
	atomic_int pic;              /* 0 not read yet, 1 ready, 2 none (no frame, or a bad one) */
};

/* Recent games' and, in a game, the paused one, which is item 0. */
#define SW_ITEMS (PP_RECENT_MAX + 1)

struct sw_need { int item, h; };

struct sw_session {
	char root[600];
	void (*wake)(void);
	unsigned systems;            /* pp_sw_open's */
	pp_gc_key card;              /* the card whose games are shown (recent.h) */
	int game;                    /* in a game: item 0 is the paused one, whole from the start */
	int w, h, box_w, box_h;      /* the screen and the box at the opening */
	atomic_int listed;           /* -1 while the list is read; then the items' count */
	struct sw_item *items;       /* SW_ITEMS */
	atomic_int want;             /* the item on show: read first */
	atomic_int closed;
	pthread_mutex_t m;
	pthread_cond_t c;
	char forget[PP_RECENT_MAX][4096]; /* under m: games X took off, for the thread to write */
	int n_forget;
	struct sw_need need[SW_NEEDS];    /* under m: the neighbour pictures the screen wants */
	int n_need, need_gen;
	atomic_int read_all;               /* every frame read */
	uint64_t t0;
};

/* The UI thread's side: the session on show, and the items in the order shown (X takes one out). */
static struct sw_session *g_s;
static int g_order[SW_ITEMS], g_count, g_sel, g_ordered; /* g_ordered: the list's length it was made for, plus 1 */

/* The slide: at t0 the row stood `start` items short of g_sel; it eases to it over SW_SLIDE_MS. */
static struct { int active; float start; uint64_t t0; int moves; } g_slide;

struct sw_rect { int x, y, w, h; };

/* Leaving for a game (switcher.h pp_sw_exit_*). held: the row stays at off until the screen under the picture is
 * drawn; hide: that draw leaves the picture out. */
static struct {
	int held, hide, kind; /* kind: 1 zoom, 2 fade (a motion first, when motion_ms); hide: this place in the row + 1 */
	int entering;         /* the zoom backwards, into the row (pp_sw_enter_hold) */
	int motion_ms, dipped;  /* a launch's motion (pp_sw_exit_motion): its length; its last frame is under */
	void (*motion)(const pp_px *under, int elapsed_ms);
	int (*motion_rect)(int *x, int *y, int *w, int *h);
	int part;               /* the last frame drawn was a motion frame that changed only motion_rect's part */
	float off;
	const struct pp_resume_screen *pic;
	pp_px *under, border; /* the selected picture's border colour when the exit began */
	pp_px *over; /* a fade's end other than black (pp_sw_exit_fade_from), rows over_y0..over_y1-1 not black */
	int over_y0, over_y1;
	int w, h;
	struct sw_rect from, to;
	unsigned from_tint;
	uint64_t t0;
} g_exit;

/* The Resuming box's fade (switcher.h pp_sw_box_*): t0 0 when none is under way. */
static struct { uint64_t t0; } g_box;

static float ease(float t)
{
	if (t < 0) t = 0;
	if (t > 1) t = 1;
	t = 1 - t;
	return 1 - t * t * t; /* cubic-out */
}

/* Host tests: PP_ABN_FREEZE holds every slide at that point (ui.c ab_t). */
static const char *freeze(void)
{
#ifdef PP_HOST
	return getenv("PP_ABN_FREEZE");
#else
	return NULL;
#endif
}

/* How far the row is short of the selection now, in items; 0 at rest. A slide that has ended stops here. */
static float slide_off(void)
{
	if (g_exit.held) return g_exit.off;
	if (!g_slide.active) return 0;
	const char *f = freeze();
	float t = f ? (float)atof(f) : (float)(pp_now_ms() - g_slide.t0) / SW_SLIDE_MS;
	if (t >= 1 && !f) {
		g_slide.active = 0;
		return 0;
	}
	return g_slide.start * (1 - ease(t));
}

/* One item either way (dir): the slide goes on from where the row is now, at most SW_SLIDE_PILE behind. */
static void slide(int dir)
{
	float start = slide_off() + (float)dir;
	if (start > SW_SLIDE_PILE) start = SW_SLIDE_PILE;
	if (start < -SW_SLIDE_PILE) start = -SW_SLIDE_PILE;
	g_slide.start = start;
	g_slide.t0 = pp_now_ms();
	g_slide.active = 1;
	g_slide.moves++;
}

int pp_sw_animating(void)
{
	if (!g_s) return 0;
	slide_off();
	return g_slide.active;
}

int pp_sw_anim_moves(void)
{
	int n = g_slide.moves;
	g_slide.moves = 0;
	return n;
}

static void session_free(struct sw_session *s)
{
	for (int i = 0; i < SW_ITEMS; i++) {
		free(s->items[i].raw_px);
		free(s->items[i].sel.px);
		for (int k = 0; k < SW_SIDES; k++) free(s->items[i].side[k].px);
	}
	free(s->items);
	pthread_mutex_destroy(&s->m);
	pthread_cond_destroy(&s->c);
	free(s);
}

void pp_sw_box(int w, int h, int *bw, int *bh)
{
	*bw = (long long)w * 3 >= (long long)h * 4 ? w * 60 / 100 : w * 76 / 100;
	*bh = LAY.foot.y - LAY.title.h - 2 * SW_TOP_PAD - 2 * SW_BORDER - SW_NAME_GAP - 2 * LAY.lh - SW_LINE_GAP;
}

void pp_sw_fit(const struct pp_resume_screen *p, int w, int h, int bw, int bh, int *pw, int *ph)
{
	long long aw = 4, ah = 3;
	int shown = p && p->shown_w > 0 && p->shown_h > 0;
	if (shown) {
		aw = p->shown_w;
		ah = p->shown_h;
	} else if (p) {
		aw = p->w;
		ah = p->h;
	}
	long long ow = bw, oh = bh;
	if (aw * bh >= ah * bw) oh = ah * bw / aw;
	else ow = aw * bh / ah;
	if (shown) { /* never larger than the game was shown on this screen */
		int fw, fh;
		pp_resume_screen_fit(p, w, h, &fw, &fh);
		if (fw < ow || fh < oh) {
			ow = fw;
			oh = fh;
		}
	}
	*pw = ow < 1 ? 1 : (int)ow;
	*ph = oh < 1 ? 1 : (int)oh;
}

/* p scaled to ow x oh, each pixel the source pixel under its centre (as ui.c's resume picture). */
static int scale(const struct pp_resume_screen *p, int ow, int oh, struct sw_pic *out)
{
	uint16_t *px = malloc((size_t)ow * (size_t)oh * 2);
	int *xs = malloc((size_t)ow * sizeof *xs);
	if (!px || !xs) {
		free(px);
		free(xs);
		return -1;
	}
	for (int x = 0; x < ow; x++) xs[x] = (int)(((long long)x * 2 + 1) * p->w / (2LL * ow));
	for (int y = 0; y < oh; y++) {
		const uint16_t *src = p->px + (size_t)((((long long)y * 2 + 1) * p->h) / (2LL * oh)) * (size_t)p->w;
		uint16_t *dst = px + (size_t)y * (size_t)ow;
		for (int x = 0; x < ow; x++) dst[x] = src[xs[x]];
	}
	free(xs);
	out->w = ow;
	out->h = oh;
	out->px = px;
	return 0;
}

/* One item's frame: read, checked (resume.h's header), scaled to both sizes. */
static int read_frame(struct sw_session *s, struct sw_item *it)
{
	char path[700];
	uint8_t head[PP_RESUME_SCREEN_HEAD];
	struct stat st;
	if (!it->e.frame[0]) return -1;
	snprintf(path, sizeof path, "%s/" PP_RECENT_DIR "/%s", s->root, it->e.frame);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	ssize_t got = read(fd, head, sizeof head);
	int ok = got > 0 && fstat(fd, &st) == 0 &&
	         pp_resume_screen_head(head, (size_t)got, (long long)st.st_size, &it->raw) == 0;
	size_t n = ok ? (size_t)it->raw.w * (size_t)it->raw.h * 2 : 0;
	ok = ok && (it->raw_px = malloc(n)) != NULL;
	for (size_t at = 0; ok && at < n;) {
		ssize_t r = read(fd, (uint8_t *)it->raw_px + at, n - at);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) ok = 0;
		else at += (size_t)r;
	}
	close(fd);
	if (!ok) return -1;
	it->raw.px = it->raw_px;
	int pw, ph;
	pp_sw_fit(&it->raw, s->w, s->h, s->box_w, s->box_h, &pw, &ph);
	return scale(&it->raw, pw, ph, &it->sel);
}

/* A neighbour's width at height h: the game's aspect, as the selected picture's. */
static int side_w(const struct sw_item *it, int h)
{
	const struct pp_resume_screen *p = &it->raw;
	int shown = p->shown_w > 0 && p->shown_h > 0;
	long long w = (long long)(shown ? p->shown_w : p->w) * h / (shown ? p->shown_h : p->h);
	return w < 1 ? 1 : (int)w;
}

/* The item's neighbour picture at height h, when made. */
static const struct sw_pic *side_at(const struct sw_item *it, int h)
{
	int n = atomic_load(&it->sides);
	for (int k = 0; k < n; k++)
		if (it->side[k].h == h) return &it->side[k];
	return NULL;
}

/* A neighbour picture the screen wants and nobody has made yet (under s->m). */
static int take_need(struct sw_session *s, struct sw_need *out)
{
	for (int i = 0; i < s->n_need; i++) {
		const struct sw_item *it = &s->items[s->need[i].item];
		if (atomic_load(&it->pic) == 1 && !side_at(it, s->need[i].h) && atomic_load(&it->sides) < SW_SIDES) {
			*out = s->need[i];
			return 1;
		}
	}
	return 0;
}

/* The removals X asked for, written (under recent.c's lock). */
static void write_forgets(struct sw_session *s)
{
	char rom[sizeof s->forget[0]];
	for (;;) {
		pthread_mutex_lock(&s->m);
		int have = s->n_forget > 0;
		if (have) {
			memcpy(rom, s->forget[0], sizeof rom);
			memmove(s->forget[0], s->forget[1], (size_t)(s->n_forget - 1) * sizeof s->forget[0]);
			s->n_forget--;
		}
		pthread_mutex_unlock(&s->m);
		if (!have) return;
		int rc = pp_recent_forget(s->root, rom, s->card);
		pp_log_event("switcher_remove", "ok=%d", rc == 0);
	}
}

/* The next item to read: the one on show, then outwards from it. -1 when every one is read. */
static int next_item(struct sw_session *s, int n)
{
	int want = atomic_load(&s->want);
	for (int d = 0; d < n; d++) {
		int a = want + d, b = want - d;
		if (a < n && !atomic_load(&s->items[a].pic)) return a;
		if (b >= 0 && b < n && !atomic_load(&s->items[b].pic)) return b;
	}
	return -1;
}

static void *session_main(void *arg)
{
	struct sw_session *s = arg;
	sigset_t set; /* the main thread takes the signals */
	sigfillset(&set);
	int sync_sigs[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT };
	for (size_t i = 0; i < sizeof sync_sigs / sizeof sync_sigs[0]; i++) sigdelset(&set, sync_sigs[i]);
	pthread_sigmask(SIG_BLOCK, &set, NULL);
#if defined(__linux__) && !defined(PP_HOST)
	setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 19);
	syscall(SYS_ioprio_set, 1, 0, 3 << 13); /* IOPRIO_WHO_PROCESS, this thread, IOPRIO_CLASS_IDLE (readahead.c) */
#endif
	struct pp_recent *l = malloc(sizeof *l);
	int n = s->game, frames = 0, p8 = -1; /* PICO-8's games run in PICO-8 itself (pico8.h); -1: not looked */
	if (l && pp_recent_load(s->root, l) != 0) pp_log_event("switcher_list", "bad=1");
	for (int i = 0; l && i < l->n; i++) {
		const struct pp_recent_entry *e = &l->e[i];
		const struct pp_system *sys = NULL;
		struct stat st;
		for (int k = 0; k < pp_system_count && k < 32; k++)
			if (!strcmp(pp_systems[k].key, e->system) && (s->systems & (1u << k))) sys = &pp_systems[k];
		if (e->card != s->card) continue;
		if (sys && !strcmp(sys->key, "PICO8")) { /* played in fake-08 before PICO-8 was installed: no state of its own there */
			if (p8 < 0) p8 = pp_pico8_native_now(sys);
			if (p8) continue;
		}
		/* gone from the card, a system this device lacks or one not shown: left out here, kept in the file */
		if (!sys || stat(e->rom, &st) != 0) continue;
		if (s->game && !strcasecmp(e->rom, s->items[0].e.rom)) continue; /* the paused game's own older entry */
		struct sw_item *it = &s->items[n++];
		it->e = *e;
		it->sys = sys;
		const char *base = strrchr(e->rom, '/');
		base = base ? base + 1 : e->rom;
		if (e->title[0]) snprintf(it->title, sizeof it->title, "%s", e->title);
		else snprintf(it->title, sizeof it->title, "%.*s", (int)pp_name_shown(base), base);
	}
	free(l);
	atomic_store(&s->listed, n);
	s->wake();
	/* In turn: X's removals; a neighbour picture the screen wants; the next frame, nearest the selected game first;
	 * else wait for a request. Closed: the removals still go to the card, then everything is freed. */
	int seen_gen = -1;
	for (;;) {
		write_forgets(s);
		struct sw_need nd;
		pthread_mutex_lock(&s->m);
		int closed = atomic_load(&s->closed), have = !closed && take_need(s, &nd);
		pthread_mutex_unlock(&s->m);
		if (closed) {
			pthread_mutex_lock(&s->m);
			int more = s->n_forget > 0;
			pthread_mutex_unlock(&s->m);
			if (more) continue;
			break;
		}
		if (have) {
			struct sw_item *it = &s->items[nd.item];
			int k = atomic_load(&it->sides);
			if (scale(&it->raw, side_w(it, nd.h), nd.h, &it->side[k]) == 0) atomic_store(&it->sides, k + 1);
			else atomic_store(&it->sides, SW_SIDES); /* no memory: no more of its neighbour pictures */
			s->wake();
			continue;
		}
		int i = next_item(s, n);
		if (i >= 0) {
			int ok = read_frame(s, &s->items[i]) == 0;
			frames += ok;
			atomic_store(&s->items[i].pic, ok ? 1 : 2);
			s->wake();
			continue;
		}
		if (!atomic_load(&s->read_all)) {
			atomic_store(&s->read_all, 1);
			pp_log_event("switcher_read", "games=%d frames=%d ms=%llu", n, frames, (unsigned long long)(pp_now_ms() - s->t0));
			s->wake();
		}
		pthread_mutex_lock(&s->m);
		while (!s->n_forget && !atomic_load(&s->closed) && s->need_gen == seen_gen) pthread_cond_wait(&s->c, &s->m);
		seen_gen = s->need_gen;
		pthread_mutex_unlock(&s->m);
	}
	session_free(s);
	return NULL;
}

/* The paused game as item 0, its picture made here: it is on show from the first frame. */
static int game_item(struct sw_session *s, const struct pp_recent_entry *cur, const struct pp_system *sys,
                     const char *title, const struct pp_resume_screen *pic)
{
	struct sw_item *it = &s->items[0];
	const size_t n = (size_t)pic->w * (size_t)pic->h * 2;
	int pw, ph;
	it->e = *cur;
	it->sys = sys;
	snprintf(it->title, sizeof it->title, "%s", title);
	if (!(it->raw_px = malloc(n))) return -1;
	memcpy(it->raw_px, pic->px, n);
	it->raw = *pic;
	it->raw.px = it->raw_px;
	pp_sw_fit(&it->raw, s->w, s->h, s->box_w, s->box_h, &pw, &ph);
	if (scale(&it->raw, pw, ph, &it->sel) != 0) return -1;
	atomic_store(&it->pic, 1);
	s->game = 1;
	return 0;
}

void pp_sw_open(const char *root, void (*wake)(void), unsigned systems)
{
	pp_sw_open_game(root, wake, systems, NULL, NULL, NULL, NULL);
}

void pp_sw_open_game(const char *root, void (*wake)(void), unsigned systems, const struct pp_recent_entry *cur,
                     const struct pp_system *sys, const char *title, const struct pp_resume_screen *pic)
{
	if (g_s) return;
	struct sw_session *s = calloc(1, sizeof *s);
	if (!s || !(s->items = calloc(SW_ITEMS, sizeof *s->items))) {
		free(s);
		return;
	}
	snprintf(s->root, sizeof s->root, "%s", root);
	s->wake = wake;
	s->systems = systems;
	s->card = pp_gc_card();
	s->w = pp_screen.w;
	s->h = pp_screen.h;
	pp_sw_box(s->w, s->h, &s->box_w, &s->box_h);
	pthread_mutex_init(&s->m, NULL);
	pthread_cond_init(&s->c, NULL);
	if (cur && game_item(s, cur, sys, title, pic) != 0) {
		session_free(s);
		return;
	}
	atomic_store(&s->listed, cur ? 1 : -1); /* in a game: that game alone until the list is read */
	s->t0 = pp_now_ms();
	pthread_t t;
	pthread_attr_t a;
	pthread_attr_init(&a);
	pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
	pthread_attr_setstacksize(&a, 256 * 1024);
	if (pthread_create(&t, &a, session_main, s) != 0) {
		pthread_attr_destroy(&a);
		session_free(s);
		return;
	}
	pthread_attr_destroy(&a);
	g_s = s;
	g_count = g_sel = g_ordered = 0;
	g_slide.active = 0;
	pp_log_event("switcher_open", "w=%d h=%d box=%dx%d%s", s->w, s->h, s->box_w, s->box_h, cur ? " in_game=1" : "");
}

void pp_sw_close(void)
{
	struct sw_session *s = g_s;
	if (!s) return;
	g_s = NULL;
	pthread_mutex_lock(&s->m);
	atomic_store(&s->closed, 1);
	pthread_cond_signal(&s->c);
	pthread_mutex_unlock(&s->m);
}

int pp_sw_active(void) { return g_s != NULL; }
int pp_sw_in_game(void) { return g_s && g_s->game; }

/* The items in their order, once the list is read; in a game twice: the paused one alone, then with the list (nothing
 * can have moved or gone between). */
static int listed(void)
{
	int n = g_s ? atomic_load(&g_s->listed) : -1;
	if (n >= 0 && g_ordered != n + 1) {
		for (int i = 0; i < n; i++) {
			g_order[i] = i;
			pp_ui_game_title(g_s->items[i].e.rom, g_s->items[i].title, sizeof g_s->items[i].title); /* as its list has it now */
		}
		g_count = n;
		g_sel = 0;
		g_ordered = n + 1;
	}
	return n;
}

int pp_sw_on_game(void) { return pp_sw_in_game() && listed() > 0 && g_count && g_order[g_sel] == 0; }

enum pp_sw_act pp_sw_key(enum pp_btn b)
{
	if (!g_s) return SW_NONE;
	listed();
	switch (b) {
	case B_B: return SW_CLOSE;
	case B_LEFT:
		if (g_sel > 0) {
			slide(-1);
			g_sel--;
		}
		break;
	case B_RIGHT:
		if (g_sel < g_count - 1) {
			slide(1);
			g_sel++;
		}
		break;
	case B_A: return g_count ? SW_RESUME : SW_NONE;
	case B_Y: return g_count ? SW_RESTART : SW_NONE;
	case B_X:
		if (!g_count || pp_sw_on_game()) break;
		pthread_mutex_lock(&g_s->m);
		if (g_s->n_forget < PP_RECENT_MAX) {
			memcpy(g_s->forget[g_s->n_forget++], g_s->items[g_order[g_sel]].e.rom, sizeof g_s->forget[0]);
			pthread_cond_signal(&g_s->c);
		}
		pthread_mutex_unlock(&g_s->m);
		memmove(&g_order[g_sel], &g_order[g_sel + 1], (size_t)(g_count - g_sel - 1) * sizeof g_order[0]);
		g_count--;
		g_slide.active = 0; /* the row closes up at once */
		if (g_sel >= g_count && g_sel > 0) g_sel--;
		break;
	default: break;
	}
	if (g_count) atomic_store(&g_s->want, g_order[g_sel]);
	return SW_NONE;
}

const char *pp_sw_hints(void)
{
	if (listed() <= 0 || !g_count) return T("B Back");
	return pp_tr(pp_sw_on_game() ? SW_GAME_HINTS : SW_HINTS);
}

/* RGB565 to the frame's colour, times tint / 256, per channel. Slot 0 keeps 256; a slide asks for up to three
 * others a frame. */
struct sw_lut { pp_px r[32], g[64], b[32]; unsigned tint; };
#define SW_LUTS 4

static const struct sw_lut *lut(unsigned tint)
{
	static struct sw_lut l[SW_LUTS];
	static int next = 1;
	for (int i = 0; i < SW_LUTS; i++)
		if (l[i].tint == tint) return &l[i];
	struct sw_lut *t = &l[0];
	if (tint != 256) {
		t = &l[next];
		next = next + 1 < SW_LUTS ? next + 1 : 1;
	}
	for (int i = 0; i < 32; i++) {
		unsigned v = (unsigned)((i << 3) | (i >> 2)) * tint / 256;
		t->r[i] = (pp_px)v << 16;
		t->b[i] = v;
	}
	for (int i = 0; i < 64; i++) t->g[i] = (pp_px)((unsigned)((i << 2) | (i >> 4)) * tint / 256) << 8;
	t->tint = tint;
	return t;
}

/* A picture at x, y, cut by the screen's sides. */
static void blit(const struct sw_pic *p, int x, int y, unsigned tint)
{
	const struct sw_lut *t = lut(tint);
	int x0 = x < 0 ? -x : 0, x1 = x + p->w > pp_screen.w ? pp_screen.w - x : p->w;
	for (int r = 0; r < p->h; r++) {
		int yy = y + r;
		if (yy < 0 || yy >= pp_screen.h) continue;
		const uint16_t *src = p->px + (size_t)r * (size_t)p->w;
		pp_px *dst = pp_frame + (size_t)yy * (size_t)pp_screen.w + x;
		for (int c = x0; c < x1; c++) {
			uint16_t v = src[c];
			dst[c] = t->r[v >> 11] | t->g[(v >> 5) & 63] | t->b[v & 31];
		}
	}
}

/* A picture drawn w x h at x, y, cut by the screen's sides: each pixel the source pixel nearest its centre, in
 * 16.16 fixed point (a slide's frames; at its own size, blit). */
static void blit_scaled(const struct sw_pic *p, int x, int y, int w, int h, unsigned tint)
{
	static uint32_t *xs;
	static int xs_n;
	const int W = pp_screen.w, H = pp_screen.h;
	if (w == p->w && h == p->h) {
		blit(p, x, y, tint);
		return;
	}
	if (w < 1 || h < 1) return;
	int c0 = x < 0 ? -x : 0, c1 = x + w > W ? W - x : w, r0 = y < 0 ? -y : 0, r1 = y + h > H ? H - y : h;
	if (c1 <= c0 || r1 <= r0) return;
	if (xs_n < c1 - c0) {
		uint32_t *n = realloc(xs, (size_t)W * sizeof *xs);
		if (!n) return;
		xs = n;
		xs_n = W;
	}
	const struct sw_lut *t = lut(tint);
	const uint32_t sx = ((uint32_t)p->w << 16) / (uint32_t)w, sy = ((uint32_t)p->h << 16) / (uint32_t)h;
	const int n = c1 - c0;
	for (int c = 0; c < n; c++) xs[c] = ((uint32_t)(c + c0) * sx + sx / 2) >> 16;
	for (int r = r0; r < r1; r++) {
		const uint16_t *src = p->px + (size_t)(((uint32_t)r * sy + sy / 2) >> 16) * (size_t)p->w;
		pp_px *dst = pp_frame + (size_t)(y + r) * (size_t)W + x + c0;
		for (int c = 0; c < n; c++) {
			uint16_t v = src[xs[c]];
			dst[c] = t->r[v >> 11] | t->g[(v >> 5) & 63] | t->b[v & 31];
		}
	}
}

/* A box of the bar's colour where an item has no picture (yet), cut by the screen's sides. */
static void no_picture(int x, int y, int w, int h)
{
	int x0 = x < 0 ? 0 : x, x1 = x + w > pp_screen.w ? pp_screen.w : x + w;
	if (x1 > x0) pp_fill(x0, y, x1 - x0, h, ROLE.panel);
}

/* The selected size of an item: its picture's, or a 4:3 box when it has none (yet). */
static void sel_size(const struct sw_item *it, int *w, int *h)
{
	if (atomic_load(&it->pic) == 1) {
		*w = it->sel.w;
		*h = it->sel.h;
		return;
	}
	int bw, bh;
	pp_sw_box(pp_screen.w, pp_screen.h, &bw, &bh);
	pp_sw_fit(NULL, pp_screen.w, pp_screen.h, bw, bh, w, h);
}

/* The neighbour pictures the screen shows with order[sel] selected, and those a move either way would show, asked of
 * the thread when they change (it makes the missing ones). Returns 1 when every one shown now is ready. */
static int ask_sides(void)
{
	struct sw_need nd[SW_NEEDS];
	int n = 0, ready = 1;
	for (int d = 0; d <= 2; d++) { /* the selected game, then the one either side of it as if selected */
		int c = d == 0 ? g_sel : d == 1 ? g_sel + 1 : g_sel - 1;
		if (c < 0 || c >= g_count) continue;
		const struct sw_item *it = &g_s->items[g_order[c]];
		if (atomic_load(&it->pic) == 0) {
			if (d == 0) ready = 0;
			continue;
		}
		int w, h;
		sel_size(it, &w, &h);
		for (int side = -1; side <= 1; side += 2) {
			int k = c + side;
			if (k < 0 || k >= g_count) continue;
			const struct sw_item *nb = &g_s->items[g_order[k]];
			int pic = atomic_load(&nb->pic);
			if (d == 0 && (pic == 0 || (pic == 1 && !side_at(nb, h * 3 / 4)))) ready = 0;
			if (pic == 1 && n < SW_NEEDS) nd[n++] = (struct sw_need){ g_order[k], h * 3 / 4 };
		}
	}
	pthread_mutex_lock(&g_s->m);
	if (n != g_s->n_need || memcmp(nd, g_s->need, (size_t)n * sizeof nd[0])) {
		memcpy(g_s->need, nd, (size_t)n * sizeof nd[0]);
		g_s->n_need = n;
		g_s->need_gen++;
		pthread_cond_signal(&g_s->c);
	}
	pthread_mutex_unlock(&g_s->m);
	return ready;
}

/* A neighbour's width at height h: its picture's aspect, 4:3 while it has none. */
static int nb_w(const struct sw_item *it, int h) { return atomic_load(&it->pic) == 1 ? side_w(it, h) : h * 4 / 3; }

/* The row at rest with order[c] selected: r[2 + d] is where order[c + d] goes (|d| <= 2), *ny the name's line.
 * The selected picture centred, its block between the bars; d = +-1 a neighbour SW_SIDE_GAP px past the border, 3/4
 * of its height, centred on it; d = +-2 past that, and never on the screen, where a slide brings the next one from. */
static void row_at(int c, struct sw_rect r[5], int *ny)
{
	const int W = pp_screen.w, gap = SW_BORDER + SW_SIDE_GAP;
	int pw, ph;
	sel_size(&g_s->items[g_order[c]], &pw, &ph);
	const int block = ph + 2 * SW_BORDER + SW_NAME_GAP + 2 * LAY.lh + SW_LINE_GAP;
	const int py = LAY.title.h + (LAY.foot.y - LAY.title.h - block) / 2 + SW_BORDER, px = (W - pw) / 2;
	const int nh = ph * 3 / 4, ny0 = py + ph / 2 - nh / 2;
	r[2] = (struct sw_rect){ px, py, pw, ph };
	int rx = px + pw + gap, lx = px - gap;
	for (int d = 1; d <= 2; d++) {
		int k = c + d, w = k < g_count ? nb_w(&g_s->items[g_order[k]], nh) : nh * 4 / 3;
		r[2 + d] = (struct sw_rect){ d == 2 && rx < W ? W : rx, ny0, w, nh };
		rx += w + gap;
		k = c - d;
		w = k >= 0 ? nb_w(&g_s->items[g_order[k]], nh) : nh * 4 / 3;
		lx -= w;
		r[2 - d] = (struct sw_rect){ d == 2 && lx > -w ? -w : lx, ny0, w, nh };
		lx -= gap;
	}
	*ny = py + ph + SW_BORDER + SW_NAME_GAP;
}

static int lerp(int a, int b, float f) { return a + (int)((float)(b - a) * f + (b >= a ? 0.5f : -0.5f)); }

/* order[k] in r, a its share of being selected (1 selected, 0 a neighbour): the theme's border round it (chrome.h),
 * then its selection border, the selected row's colour at that share over what is under it; its picture dimmed from
 * SW_SIDE_TINT at 0 to none at 1. The copy of its size where there is one (selected, or a neighbour's made on the
 * thread), else the selected-size copy scaled; no frame: a box of the bar's colour (one not read yet: only where it is
 * at all selected). */
static void draw_item(int k, struct sw_rect r, float a)
{
	const struct sw_item *it = &g_s->items[g_order[k]];
	const int edge = a > 0 ? SW_BORDER : 0;
	if (r.x - edge >= pp_screen.w || r.x + r.w + edge <= 0) return;
	pp_chrome_border(r.x, r.y, r.w, r.h);
	if (a > 0) pp_chrome_ring_over(r.x, r.y, r.w, r.h, SW_BORDER, ROLE.selected_row, (unsigned)(a * 256 + 0.5f));
	const unsigned tint = SW_SIDE_TINT + (unsigned)((256 - SW_SIDE_TINT) * a + 0.5f);
	const int pic = atomic_load(&it->pic);
	if (pic == 1) {
		const struct sw_pic *p = r.w == it->sel.w && r.h == it->sel.h ? &it->sel : side_at(it, r.h);
		if (p && p->w == r.w) blit(p, r.x, r.y, tint);
		else blit_scaled(&it->sel, r.x, r.y, r.w, r.h, tint);
	} else if (pic == 2 || a > 0) {
		no_picture(r.x, r.y, r.w, r.h);
	}
}

/* An item on show: order[k] in r, a its share of being selected. */
struct sw_drawn { int k; float a; struct sw_rect r; };

/* The items on show now, order[c0 - 1 .. c0 + 2], the least selected first (so that the selected one's border is on
 * top); *s the row's place in items (g_sel at rest; during a slide, between the layouts at c0 and c0 + 1), *ny the
 * name's line. Returns how many. */
static int row_now(struct sw_drawn d[4], float *s_out, int *ny)
{
	float s = (float)g_sel - slide_off();
	if (s < 0) s = 0;
	if (s > (float)(g_count - 1)) s = (float)(g_count - 1);
	const int c0 = (int)s;
	const float f = s - (float)c0;
	struct sw_rect a[5], b[5];
	int ny_a, ny_b = 0;
	row_at(c0, a, &ny_a);
	if (f > 0) row_at(c0 + 1, b, &ny_b);
	int n = 0;
	for (int k = c0 - 1; k <= c0 + 2; k++) {
		if (k < 0 || k >= g_count) continue;
		struct sw_rect r = a[k - c0 + 2];
		if (f > 0) {
			const struct sw_rect q = b[k - c0 + 1];
			r = (struct sw_rect){ lerp(r.x, q.x, f), lerp(r.y, q.y, f), lerp(r.w, q.w, f), lerp(r.h, q.h, f) };
		}
		float dist = (float)k - s, sel = 1 - (dist < 0 ? -dist : dist);
		int i = n++;
		for (; i > 0 && d[i - 1].a > sel; i--) d[i] = d[i - 1];
		d[i].k = k;
		d[i].a = sel < 0 ? 0 : sel;
		d[i].r = r;
	}
	*s_out = s;
	*ny = f > 0 ? lerp(ny_a, ny_b, f) : ny_a;
	return n;
}

void pp_sw_draw(void)
{
	if (listed() < 0) return; /* the list is being read: the bars alone, for a moment */
	const int W = pp_screen.w, cw = pp_font_body.w, lh = LAY.lh;
	if (!g_count) {
		const char *msg = pp_tr(SW_EMPTY);
		const int y = LAY.title.h + (LAY.foot.y - LAY.title.h - lh) / 2;
		pp_text(&pp_font_body, (W - (int)pp_text_cols(msg) * cw) / 2, y, msg, ROLE.text_dim);
		return;
	}
	ask_sides();
	struct sw_drawn d[4];
	float s;
	int ny;
	const int n = row_now(d, &s, &ny);
	for (int i = 0; i < n; i++)
		if (d[i].k + 1 != g_exit.hide) draw_item(d[i].k, d[i].r, d[i].a);
	/* The name, cut to the picture's width; the system and the place, whole where the line allows. Both change at
	 * the slide's midpoint. */
	const int m = (int)(s + 0.5f);
	const struct sw_item *it = &g_s->items[g_order[m]];
	int pw, ph;
	sel_size(it, &pw, &ph);
	const int cols = pw / cw;
	int len = (int)pp_utf8_cols(it->title, strlen(it->title)), shown = len < cols ? len : cols;
	pp_text_fit(&pp_font_body, (W - shown * cw) / 2, ny, cols, it->title, strlen(it->title), ROLE.text);
	char line[96];
	snprintf(line, sizeof line, "%s  %d/%d", it->sys->title, m + 1, g_count);
	len = (int)pp_utf8_cols(line, strlen(line));
	shown = len < LAY.foot_cols ? len : LAY.foot_cols;
	pp_text_fit(&pp_font_body, (W - shown * cw) / 2, ny + lh + SW_LINE_GAP, LAY.foot_cols, line, strlen(line), ROLE.text_dim);
}

/* Scaled up, a source row and a source pixel serve several on the screen: a row the one above repeats is copied from
 * it, and a wider row converts each source pixel once. */
void pp_sw_frame_draw(const struct pp_resume_screen *p, int x, int y, int w, int h, unsigned tint)
{
	static uint32_t *xs;
	static pp_px *conv;
	static int xs_n, conv_n;
	const int W = pp_screen.w, H = pp_screen.h;
	if (!p || !p->px || p->w <= 0 || p->h <= 0 || w < 1 || h < 1) return;
	int c0 = x < 0 ? -x : 0, c1 = x + w > W ? W - x : w, r0 = y < 0 ? -y : 0, r1 = y + h > H ? H - y : h;
	if (c1 <= c0 || r1 <= r0) return;
	if (xs_n < c1 - c0) {
		uint32_t *nx = realloc(xs, (size_t)W * sizeof *xs);
		if (!nx) return;
		xs = nx;
		xs_n = W;
	}
	const struct sw_lut *t = lut(tint);
	const int n = c1 - c0;
	for (int c = 0; c < n; c++) xs[c] = (uint32_t)(((long long)(c + c0) * 2 + 1) * p->w / (2LL * w));
	const uint32_t s0 = xs[0], sn = xs[n - 1] + 1 - s0; /* the source columns used */
	int once = (int)sn < n;
	if (once && conv_n < (int)sn) {
		pp_px *nc = realloc(conv, (size_t)sn * sizeof *conv);
		if (nc) {
			conv = nc;
			conv_n = (int)sn;
		} else {
			once = 0;
		}
	}
	const uint16_t *last = NULL;
	for (int r = r0; r < r1; r++) {
		const uint16_t *src = p->px + (size_t)((((long long)r * 2 + 1) * p->h) / (2LL * h)) * (size_t)p->w;
		pp_px *dst = pp_frame + (size_t)(y + r) * (size_t)W + x + c0;
		if (src == last) {
			memcpy(dst, dst - W, (size_t)n * sizeof *dst);
			continue;
		}
		last = src;
		if (once) {
			for (uint32_t c = 0; c < sn; c++) {
				uint16_t v = src[s0 + c];
				conv[c] = t->r[v >> 11] | t->g[(v >> 5) & 63] | t->b[v & 31];
			}
			for (int c = 0; c < n; c++) dst[c] = conv[xs[c] - s0];
			continue;
		}
		for (int c = 0; c < n; c++) {
			uint16_t v = src[xs[c]];
			dst[c] = t->r[v >> 11] | t->g[(v >> 5) & 63] | t->b[v & 31];
		}
	}
}

void pp_sw_exit_end(void)
{
	free(g_exit.under);
	free(g_exit.over);
	memset(&g_exit, 0, sizeof g_exit);
	g_box.t0 = 0;
}

/* The row held as it is; for a zoom (pic) order[k]'s picture left out of the next draw, and where it is. */
static void hold(int k, int zoom, const struct pp_resume_screen *pic)
{
	pp_sw_exit_end();
	if (!g_s || listed() <= 0 || !g_count) return;
	g_exit.off = slide_off();
	g_exit.held = 1;
	g_exit.kind = zoom ? 1 : 2;
	if (!zoom || !pic || !pic->px) return;
	g_exit.pic = pic;
	g_exit.hide = k + 1;
	/* Where the picture is drawn now. Off the screen: the selected one (during a fast slide) at its place at rest,
	 * another (the paused game, always the row's first) past the screen's left side, as a slide would bring it in. */
	struct sw_drawn d[4];
	float s;
	int ny;
	const int n = row_now(d, &s, &ny);
	for (int i = 0; i < n; i++)
		if (d[i].k == k) {
			g_exit.from = d[i].r;
			g_exit.from_tint = SW_SIDE_TINT + (unsigned)((256 - SW_SIDE_TINT) * d[i].a + 0.5f);
			return;
		}
	struct sw_rect r[5];
	row_at(g_sel, r, &ny);
	g_exit.from = r[k == g_sel ? 2 : 0];
	g_exit.from_tint = k == g_sel ? 256 : SW_SIDE_TINT;
}

void pp_sw_exit_hold(int zoom, const struct pp_resume_screen *pic) { hold(g_sel, zoom, pic); }

void pp_sw_exit_hold_game(const struct pp_resume_screen *pic)
{
	if (pp_sw_in_game()) hold(0, 1, pic);
}

void pp_sw_enter_hold(const struct pp_resume_screen *pic)
{
	if (!pp_sw_in_game()) return;
	hold(0, 1, pic);
	g_exit.entering = 1;
}

int pp_sw_exit_entering(void) { return g_exit.entering; }

void pp_sw_enter_redraw(pp_px *(*draw)(void))
{
	const uint64_t t0 = g_exit.t0;
	g_exit.t0 = 0; /* not running: the draw is the screen itself */
	g_exit.held = 1;
	pp_px *under = draw();
	g_exit.t0 = t0;
	g_exit.held = 0;
	if (!under) return;
	free(g_exit.under);
	g_exit.under = under;
}

int pp_sw_exit_take(pp_px *under)
{
	if (!g_exit.held || !under) {
		free(under);
		pp_sw_exit_end();
		return -1;
	}
	g_exit.held = 0;
	g_exit.under = under;
	g_exit.border = ROLE.selected_row;
	g_exit.w = pp_screen.w;
	g_exit.h = pp_screen.h;
	if (g_exit.hide) {
		int ow, oh;
		pp_resume_screen_fit(g_exit.pic, g_exit.w, g_exit.h, &ow, &oh);
		g_exit.to = (struct sw_rect){ (g_exit.w - ow) / 2, (g_exit.h - oh) / 2, ow, oh };
	}
	return 0;
}

int pp_sw_exit_fade_from(pp_px *under, pp_px *over)
{
	pp_sw_exit_end();
	if (!under) {
		free(over);
		return -1;
	}
	g_exit.kind = 2;
	g_exit.under = under;
	g_exit.w = pp_screen.w;
	g_exit.h = pp_screen.h;
	pp_sw_exit_over(over);
	return 0;
}

void pp_sw_exit_over(pp_px *over)
{
	free(g_exit.over);
	g_exit.over = NULL;
	if (over && (g_exit.kind != 2 || !g_exit.under)) {
		free(over);
		return;
	}
	if (over) {
		const size_t W = (size_t)g_exit.w;
		int y0 = 0, y1 = g_exit.h;
		for (; y0 < y1; y0++) {
			size_t x = 0;
			while (x < W && !(over[(size_t)y0 * W + x] & 0xFFFFFFu)) x++;
			if (x < W) break;
		}
		for (; y1 > y0; y1--) {
			size_t x = 0;
			while (x < W && !(over[(size_t)(y1 - 1) * W + x] & 0xFFFFFFu)) x++;
			if (x < W) break;
		}
		g_exit.over = over;
		g_exit.over_y0 = y0;
		g_exit.over_y1 = y1;
	}
}

void pp_sw_exit_start(void)
{
	if (g_exit.under) g_exit.t0 = pp_now_ms();
}

int pp_sw_exit_kind(void)
{
	return g_exit.under && g_exit.w == pp_screen.w && g_exit.h == pp_screen.h ? g_exit.kind : 0;
}

/* Milliseconds since the start (a motion's frames: held at PP_MOTION_FREEZE_MS on the host). */
static int exit_elapsed(void)
{
#ifdef PP_HOST
	const char *f = getenv("PP_MOTION_FREEZE_MS");
	if (f && g_exit.motion_ms) return atoi(f);
#endif
	return (int)(pp_now_ms() - g_exit.t0);
}

/* How far it is, 0..1 (held by PP_ABN_FREEZE on the host); after a motion, how far its dip is. */
static float exit_t(void)
{
	const char *f = freeze();
	if (f && !g_exit.motion_ms) return (float)atof(f);
	if (g_exit.motion_ms) return (float)(exit_elapsed() - g_exit.motion_ms) / SW_FADE_MS;
	return (float)(pp_now_ms() - g_exit.t0) / (g_exit.kind == 1 ? SW_ZOOM_MS : SW_FADE_MS);
}

int pp_sw_exit_running(void)
{
	if (!g_exit.under || !g_exit.t0 || g_exit.w != pp_screen.w || g_exit.h != pp_screen.h) return 0;
#ifdef PP_HOST
	if (g_exit.motion_ms && getenv("PP_MOTION_FREEZE_MS")) return 1;
#endif
	return (freeze() && !g_exit.motion_ms) || exit_t() < 1;
}

int pp_sw_exit_motion(pp_px *under, int ms, void (*draw)(const pp_px *under, int elapsed_ms),
                      int (*rect)(int *x, int *y, int *w, int *h), pp_px *over)
{
	if (pp_sw_exit_fade_from(under, over)) return -1;
	g_exit.motion_ms = ms > 0 ? ms : 1;
	g_exit.motion = draw;
	g_exit.motion_rect = rect;
	return 0;
}

int pp_sw_exit_rect(int *x, int *y, int *w, int *h)
{
	return g_exit.part && g_exit.motion_rect && g_exit.motion_rect(x, y, w, h);
}

/* c at k / 256 of its brightness. */
static pp_px dim(pp_px c, unsigned k)
{
	return ((((c & 0xFF00FFu) * k) >> 8) & 0xFF00FFu) | ((((c & 0xFF00u) * k) >> 8) & 0xFF00u);
}

/* Row y of the held screen, columns [x0, x1), at k / 256 into pp_frame: two pixels a step, each channel in a 16-bit lane
 * of its own (255 * 256 fits), as dim(). */
static void dim_run(int y, int x0, int x1, unsigned k)
{
	const size_t at = (size_t)y * (size_t)g_exit.w;
	const pp_px *src = g_exit.under + at;
	pp_px *dst = pp_frame + at;
	if (x1 <= x0) return;
	if (k >= 256) {
		memcpy(dst + x0, src + x0, (size_t)(x1 - x0) * sizeof *dst);
		return;
	}
	if (!k) {
		memset(dst + x0, 0, (size_t)(x1 - x0) * sizeof *dst);
		return;
	}
	int x = x0;
	for (; x + 1 < x1; x += 2) {
		uint64_t v, rb, g;
		memcpy(&v, src + x, sizeof v);
		rb = (((v & 0x00FF00FF00FF00FFull) * k) >> 8) & 0x00FF00FF00FF00FFull;
		g = (((v >> 8) & 0x000000FF000000FFull) * k) & 0x0000FF000000FF00ull;
		v = rb | g;
		memcpy(dst + x, &v, sizeof v);
	}
	if (x < x1) dst[x] = dim(src[x], k);
}

void pp_sw_exit_draw(void)
{
	g_exit.part = 0;
	if (!g_exit.under) return;
	if (g_exit.motion_ms && !g_exit.dipped) {
		const int el = exit_elapsed();
		if (el < g_exit.motion_ms) { /* the motion's frame */
			g_exit.motion(g_exit.under, el);
			g_exit.part = 1;
			return;
		}
		/* Its last frame, which the dip then fades from. */
		g_exit.motion(g_exit.under, g_exit.motion_ms);
		memcpy(g_exit.under, pp_frame, (size_t)g_exit.w * (size_t)g_exit.h * sizeof *pp_frame);
		g_exit.dipped = 1;
	}
	const int W = g_exit.w, H = g_exit.h, B = SW_BORDER;
	const float e = g_exit.entering ? 1 - ease(exit_t()) : ease(exit_t());
	const unsigned k = (unsigned)((1 - e) * 256 + 0.5f);
	struct sw_rect r = { 0, 0, 0, 0 };
	if (g_exit.hide) {
		const struct sw_rect a = g_exit.from, b = g_exit.to;
		r = (struct sw_rect){ lerp(a.x, b.x, e), lerp(a.y, b.y, e), lerp(a.w, b.w, e), lerp(a.h, b.h, e) };
	}
	if (g_exit.over) { /* to a picture of its own: each pixel (under * k + over * (256 - k)) / 256 */
		const unsigned j = 256 - k;
		for (int y = 0; y < H; y++) {
			if (y < g_exit.over_y0 || y >= g_exit.over_y1) {
				dim_run(y, 0, W, k);
				continue;
			}
			const pp_px *u = g_exit.under + (size_t)y * (size_t)W, *v = g_exit.over + (size_t)y * (size_t)W;
			pp_px *d = pp_frame + (size_t)y * (size_t)W;
			for (int x = 0; x < W; x++)
				d[x] = ((((u[x] & 0xFF00FFu) * k + (v[x] & 0xFF00FFu) * j) >> 8) & 0xFF00FFu) |
				       ((((u[x] & 0xFF00u) * k + (v[x] & 0xFF00u) * j) >> 8) & 0xFF00u);
		}
		return;
	}
	/* The screen under the picture fades to black; the picture's own pixels are drawn over, so skipped here. */
	const int px0 = r.x < 0 ? 0 : r.x > W ? W : r.x, px1 = r.x + r.w < 0 ? 0 : r.x + r.w > W ? W : r.x + r.w;
	for (int y = 0; y < H; y++) {
		if (y >= r.y && y < r.y + r.h && px1 > px0) {
			dim_run(y, 0, px0, k);
			dim_run(y, px1, W, k);
		} else {
			dim_run(y, 0, W, k);
		}
	}
	if (!g_exit.hide) return;
	if (k) { /* the border, fading with the rest */
		const pp_px c = dim(g_exit.border, k);
		pp_fill(r.x - B, r.y - B, r.w + 2 * B, B, c);
		pp_fill(r.x - B, r.y + r.h, r.w + 2 * B, B, c);
		pp_fill(r.x - B, r.y, B, r.h, c);
		pp_fill(r.x + r.w, r.y, B, r.h, c);
	}
	const unsigned tint = g_exit.from_tint + (unsigned)((float)(256 - g_exit.from_tint) * e + 0.5f);
	pp_sw_frame_draw(g_exit.pic, r.x, r.y, r.w, r.h, tint);
}

int pp_sw_settled(void)
{
	if (!g_s || listed() < 0) return 0;
	if (!g_count) return 1;
	return atomic_load(&g_s->read_all) && ask_sides() && (!pp_sw_animating() || freeze());
}

int pp_sw_selected(struct pp_recent_entry *e, const struct pp_system **sys, char *title, size_t tlen,
                   struct pp_resume_screen *frame)
{
	if (frame) memset(frame, 0, sizeof *frame);
	if (!g_s || listed() <= 0 || !g_count) return -1;
	const struct sw_item *it = &g_s->items[g_order[g_sel]];
	*e = it->e;
	*sys = it->sys;
	snprintf(title, tlen, "%s", it->title);
	if (frame && atomic_load(&it->pic) == 1) {
		size_t n = (size_t)it->raw.w * (size_t)it->raw.h * 2;
		uint16_t *px = malloc(n);
		if (px) {
			memcpy(px, it->raw_px, n);
			*frame = it->raw;
			frame->px = px;
		}
	}
	return 0;
}

/* A label as RetroArch's Saving screen shows it (SW_SAVE_*): word in the body font on the bar's colour, the margin
 * either side, SW_SAVE_PAD_Y above and below; its size, and where it goes on this screen: centred, SW_SAVE_GAP px
 * above the bottom. word is in the language in force. */
static void label_place(const char *word, int *w, int *h, int *x, int *y)
{
	*w = (int)pp_text_cols(word) * pp_font_body.w + 2 * LAY.margin;
	*h = pp_font_body.h + 2 * SW_SAVE_PAD_Y;
	*x = (pp_screen.w - *w) / 2;
	*y = pp_screen.h - SW_SAVE_GAP - *h;
}

/* The label drawn with the menu's own text code into buf, w x h. It goes over a game's picture, as the screens that
 * lead into a game: in the default palette's roles whatever the theme and Background. */
static void label_paint(const char *word, pp_px *buf, int w, int h)
{
	pp_px *keep = pp_frame;
	struct pp_screen keep_screen = pp_screen;
	const struct pp_roles *pal = &pp_palettes[PP_BG_DEFAULT].r;
	pp_frame = buf;
	pp_screen.w = w;
	pp_screen.h = h;
	pp_fill(0, 0, w, h, pal->panel);
	pp_text(&pp_font_body, LAY.margin, SW_SAVE_PAD_Y, word, pal->text);
	pp_frame = keep;
	pp_screen = keep_screen;
}

int pp_sw_saving_label(const char *path, int *x, int *y)
{
	int w, h;
	const char *saving = pp_tr(SW_SAVING);
	label_place(saving, &w, &h, x, y);
	pp_px *buf = malloc((size_t)w * (size_t)h * sizeof *buf);
	uint8_t *file = malloc(PP_RESUME_SCREEN_HEAD + (size_t)w * (size_t)h * 2);
	if (!buf || !file) {
		free(buf);
		free(file);
		return -1;
	}
	label_paint(saving, buf, w, h);
	size_t n = (size_t)w * (size_t)h * 2;
	uint8_t *p = file;
	memcpy(p, "PPSC", 4);
	const unsigned head[10] = { 2, 1, (unsigned)w, (unsigned)h, (unsigned)(n & 0xFFFF), (unsigned)(n >> 16), 0, 0,
	                            (unsigned)pp_screen.w, (unsigned)pp_screen.h };
	for (int i = 0; i < 10; i++) {
		p[4 + 2 * i] = (uint8_t)(head[i] & 0xFF);
		p[5 + 2 * i] = (uint8_t)(head[i] >> 8);
	}
	for (size_t i = 0; i < (size_t)w * (size_t)h; i++) {
		pp_px c = buf[i];
		unsigned v = ((c >> 19) & 31) << 11 | ((c >> 10) & 63) << 5 | ((c >> 3) & 31);
		file[PP_RESUME_SCREEN_HEAD + 2 * i] = (uint8_t)(v & 0xFF);
		file[PP_RESUME_SCREEN_HEAD + 2 * i + 1] = (uint8_t)(v >> 8);
	}
	free(buf);
	char tmp[700];
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	size_t total = PP_RESUME_SCREEN_HEAD + n;
	int ok = fd >= 0 && write(fd, file, total) == (ssize_t)total;
	if (fd >= 0 && close(fd) != 0) ok = 0;
	ok = ok && rename(tmp, path) == 0;
	if (!ok) unlink(tmp);
	free(file);
	return ok ? 0 : -1;
}

/* Host tests: PP_BOX_FREEZE holds the Resuming box's fade at that point. */
static const char *box_freeze(void)
{
#ifdef PP_HOST
	return getenv("PP_BOX_FREEZE");
#else
	return NULL;
#endif
}

void pp_sw_box_start(void)
{
	g_box.t0 = pp_now_ms();
	if (!g_box.t0) g_box.t0 = 1;
}

int pp_sw_box_running(void)
{
	return g_box.t0 && (box_freeze() || pp_now_ms() - g_box.t0 < SW_FADE_MS);
}

/* The box's share now, 0..256 (cubic-out over SW_FADE_MS; held by PP_BOX_FREEZE on the host). */
static unsigned box_alpha(void)
{
	const char *f = box_freeze();
	float t = !g_box.t0 ? 1 : f ? (float)atof(f) : (float)(pp_now_ms() - g_box.t0) / SW_FADE_MS;
	return (unsigned)(ease(t) * 256 + 0.5f);
}

void pp_sw_box_fade_screen(void)
{
	const unsigned a = box_alpha();
	const int W = pp_screen.w;
	if (a >= 256) return;
	for (int y = 0; y < pp_screen.h; y++) {
		pp_px *row = pp_frame + (size_t)y * (size_t)W;
		for (int x = 0; x < W; x++) row[x] = dim(row[x], a);
	}
}

void pp_sw_box_draw(void)
{
	int w, h, x, y;
	const char *resuming = pp_tr(SW_RESUMING);
	label_place(resuming, &w, &h, &x, &y);
	if (x < 0 || y < 0) return;
	const unsigned a = box_alpha();
	pp_px *buf = malloc((size_t)w * (size_t)h * sizeof *buf);
	if (!buf) return;
	label_paint(resuming, buf, w, h);
	/* over what is under it at a / 256: each channel (under * (256 - a) + box * a) / 256 */
	for (int r = 0; r < h; r++) {
		pp_px *d = pp_frame + (size_t)(y + r) * (size_t)pp_screen.w + x;
		const pp_px *b = buf + (size_t)r * (size_t)w;
		for (int c = 0; c < w; c++) {
			const pp_px u = d[c], v = b[c];
			d[c] = ((((u & 0xFF00FFu) * (256 - a) + (v & 0xFF00FFu) * a) >> 8) & 0xFF00FFu) |
			       ((((u & 0xFF00u) * (256 - a) + (v & 0xFF00u) * a) >> 8) & 0xFF00u);
		}
	}
	free(buf);
}

int pp_sw_layout_check(char *why, size_t whylen)
{
	int bw, bh, pw, ph;
	pp_sw_box(pp_screen.w, pp_screen.h, &bw, &bh);
	pp_sw_fit(NULL, pp_screen.w, pp_screen.h, bw, bh, &pw, &ph);
	PP_LAYOUT_RULE(bh >= 4 * LAY.lh && pw >= 12 * pp_font_body.w, "Recent games: no room for the picture");
	PP_LAYOUT_RULE(pp_layout_cols_fit(pp_tr(SW_EMPTY), LAY.foot_cols), "Recent games: its empty line does not fit");
	PP_LAYOUT_RULE(pp_layout_hints_fit(pp_tr(SW_HINTS)) && pp_layout_hints_fit(pp_tr(SW_GAME_HINTS)) && pp_layout_hints_fit(T("B Back")),
	               "Recent games: the hints do not fit the footer");
	const int label_w = (int)pp_text_cols(pp_tr(SW_SAVING)) * pp_font_body.w + 2 * LAY.margin;
	const int label_h = LAY.lh + 2 * SW_SAVE_PAD_Y;
	PP_LAYOUT_RULE(label_w <= pp_screen.w && label_h + SW_SAVE_GAP <= pp_screen.h,
	               "Recent games: the Saving label does not fit");
	const int box_w = (int)pp_text_cols(pp_tr(SW_RESUMING)) * pp_font_body.w + 2 * LAY.margin;
	PP_LAYOUT_RULE(box_w <= pp_screen.w && label_h + SW_SAVE_GAP <= pp_screen.h,
	               "Recent games: the Resuming box does not fit");
	return 0;
}

int pp_sw_nav(long long *v)
{
	v[0] = g_sel;
	v[1] = g_count;
	return 2;
}
