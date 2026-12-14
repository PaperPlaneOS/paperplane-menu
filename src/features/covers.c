/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the cover cache (covers.h). */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "covers.h"
#include "media.h"
#include "ppc.h"
#include "shelfv.h"
#include "testlog.h"
#include "worker.h"

#define REQ_MAX 32      /* reads asked for, newest first */
#define WANT_MAX 64     /* jobs found, waiting for the helper */
#define FAILS_STOP 3    /* failed jobs in a row: no more jobs for this folder */
#define USAGE_MAX 64    /* size folders in usage.txt */
#define USAGE_WRITE_MS 1000

static uint64_t now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

/* ---- the plan: one folder, a snapshot of its items (the UI's lists may be renewed under it) ---- */

struct plan {
	int gen;
	char sys[32];
	char folder[96];      /* the size folder (shf_cache_folder) */
	struct pp_cover_spec spec;
	int n;
	uint32_t *rel, *pic;  /* offsets in pool, 0: none (pic) */
	uint8_t *lab;         /* 1: the item's picture is a label scan (made with shf_label_fit, its transparency kept) */
	char *pool;
	size_t pool_len, pool_cap;
	uint8_t *mask;        /* spec.mask_hash: the window's alpha, win_w x win_h; written to mask_path by the thread */
	char mask_path[PP_MEDIA_PATH];
	atomic_int mask_ready;  /* 1 the file is written, 2 it could not be */
	uint8_t *checked;     /* the thread's: its .ppc looked at by the fill */
	uint8_t *failed;      /* the UI's: a job failed this time (not asked again) */
	const void *owner;
};

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cond = PTHREAD_COND_INITIALIZER;
static struct plan *g_plan;      /* under g_lock; the thread holds a reference through g_plan_gen */
static struct plan *g_building;  /* UI thread */
static struct plan *g_old_plans[4];
static int g_gen;
static atomic_int g_sel;
static atomic_int g_paused;      /* a game runs */
static atomic_int g_clip;        /* a clip plays (set by pp_covers_tick) */
static int g_thread;             /* 0 not started, 1 running, -1 none */
static atomic_int g_busy;        /* the thread is on a read, a check or a pass */
static int g_stop_jobs;          /* FAILS_STOP reached for this plan */
static int g_fails;

/* ---- the ring ---- */

enum { R_FREE, R_LOADING, R_READY, R_NONE, R_MISSING };
static struct ring {
	char key[PP_MEDIA_PATH];   /* the .ppc's full path */
	uint32_t hash;             /* FNV-1a of key: compared before it */
	atomic_int state;
	int gen, item;             /* the plan and item it was asked for */
	struct pp_cover c;
	uint64_t used;             /* UI: the frame it was last asked for */
	uint64_t shown;            /* UI: the frame it was last on screen (pp_covers_shown) */
	uint32_t pin;              /* UI: the folder (g_pin_seq) it was on screen in when that folder was left; 0 none */
} g_ring[PP_COVERS_RING];
static uint64_t g_frame;         /* UI: counts pp_covers_tick calls */
static uint64_t g_ask_frame;     /* UI: the frame of the last ask: its slots are in use */
static uint64_t g_shown_frame;   /* UI: the frame of the last pp_covers_shown */
static uint32_t g_pin_seq;       /* UI: folders left so far */
static void drop_requests(void);
static atomic_int g_news;        /* the thread put something in the ring */

static struct { int slot; } g_req[REQ_MAX];
static int g_nreq;

/* Jobs: found by the thread, sent by the UI. */
static struct want { int gen, item; long old_bytes; } g_want[WANT_MAX];
static int g_nwant;
static struct { int id, gen, item; long old_bytes; uint64_t t0; } g_out = { -1, 0, 0, 0, 0 };
static int g_next_id = 1;

/* usage.txt, in memory: under g_lock. */
static struct { char folder[64]; long long bytes; } g_usage[USAGE_MAX];
static int g_nusage, g_usage_loaded, g_usage_dirty, g_usage_scan;
static uint64_t g_usage_written;
static char g_forget[8][PP_MEDIA_PATH]; /* Files' changes waiting for the thread */
static int g_nforget;

static const char *cache_root(char *out, size_t len)
{
	snprintf(out, len, "%s/PaperPlane/Cache/Covers", pp_games_root());
	return out;
}

int pp_covers_rel(const char *folder, const char *sys, const char *rel, char *out, size_t len)
{
	const char *slash = strrchr(rel, '/'), *dot = strrchr(rel, '.');
	size_t keep = dot && (!slash || dot > slash) && dot != (slash ? slash + 1 : rel) ? (size_t)(dot - rel) : strlen(rel);
	int n = snprintf(out, len, "%s/%s/%.*s.ppc", folder, sys, (int)keep, rel);
	return n > 0 && (size_t)n < len ? 0 : -1;
}

int pp_covers_order(int sel, int n, int k)
{
	if (n <= 0 || sel < 0 || sel >= n || k < 0) return -1;
	/* k = 0 sel; then +1, -1, +2, -2 ...; past one end the other side goes on alone. */
	int up = n - 1 - sel, down = sel, both = up < down ? up : down;
	if (k == 0) return sel;
	if (k <= 2 * both) return k % 2 ? sel + (k + 1) / 2 : sel - k / 2;
	int rest = k - 2 * both;
	if (up > down) return sel + both + rest <= n - 1 ? sel + both + rest : -1;
	return sel - both - rest >= 0 ? sel - both - rest : -1;
}

int pp_covers_shrink(const struct pp_img *src, int dw, int dh, struct pp_img *dst) { return pp_img_scale(src, dw, dh, 0, dst); }

/* ---- plan building (UI thread) ---- */

static uint32_t pool_add(struct plan *p, const char *s)
{
	size_t n = strlen(s) + 1;
	if (p->pool_len + n > p->pool_cap) {
		size_t cap = p->pool_cap ? p->pool_cap : 4096;
		while (cap < p->pool_len + n) cap *= 2;
		char *more = realloc(p->pool, cap);
		if (!more) return 0;
		p->pool = more;
		p->pool_cap = cap;
	}
	uint32_t at = (uint32_t)p->pool_len;
	memcpy(p->pool + at, s, n);
	p->pool_len += n;
	return at + 1;
}

static void plan_free(struct plan *p)
{
	if (!p) return;
	free(p->rel);
	free(p->pic);
	free(p->lab);
	free(p->pool);
	free(p->checked);
	free(p->failed);
	free(p->mask);
	free(p);
}

void pp_covers_plan_begin(const char *sys, const struct pp_cover_spec *spec, int n)
{
	plan_free(g_building);
	g_building = calloc(1, sizeof *g_building);
	if (!g_building) return;
	struct plan *p = g_building;
	snprintf(p->sys, sizeof p->sys, "%s", sys);
	p->spec = *spec;
	if (shf_cache_folder(spec->fit, spec->anchor, spec->win_w, spec->win_h, spec->max_aspect, spec->mask_hash, spec->radius,
	                     spec->alpha, spec->source, p->folder, sizeof p->folder))
		p->folder[0] = 0;
	p->n = n > 0 ? n : 0;
	p->rel = calloc((size_t)p->n + 1, sizeof *p->rel);
	p->pic = calloc((size_t)p->n + 1, sizeof *p->pic);
	p->lab = calloc((size_t)p->n + 1, 1);
	p->checked = calloc((size_t)p->n + 1, 1);
	p->failed = calloc((size_t)p->n + 1, 1);
	if (!p->rel || !p->pic || !p->lab || !p->checked || !p->failed) {
		plan_free(p);
		g_building = NULL;
	}
}

void pp_covers_plan_item(int i, const char *rel, const char *pic, int is_label)
{
	struct plan *p = g_building;
	if (!p || i < 0 || i >= p->n) return;
	p->rel[i] = pool_add(p, rel);
	p->pic[i] = pic && *pic ? pool_add(p, pic) : 0;
	p->lab[i] = p->pic[i] && is_label;
}

/* The fit item i's cover is made with: a label scan's, else the spec's. */
static int item_fit(const struct plan *p, int i) { return p->lab[i] ? shf_label_fit(p->spec.fit) : p->spec.fit; }
/* The anchor item i's cover is placed by: a label scan's, else the spec's. */
static int item_anchor(const struct plan *p, int i)
{
	return p->lab[i] ? shf_label_anchor(p->spec.fit, p->spec.anchor) : p->spec.anchor;
}

static void *thread_main(void *arg);

static void start_thread(void)
{
	if (g_thread) return;
	pthread_t t;
	pthread_attr_t at;
	pthread_attr_init(&at);
	pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
	g_thread = pthread_create(&t, &at, thread_main, NULL) == 0 ? 1 : -1;
	pthread_attr_destroy(&at);
}

void pp_covers_plan_owner(const void *owner)
{
	if (g_building) g_building->owner = owner;
}

void pp_covers_plan_mask(const uint8_t *alpha, int w, int h)
{
	struct plan *p = g_building;
	if (!p || !p->spec.mask_hash || w != p->spec.win_w || h != p->spec.win_h) return;
	p->mask = malloc((size_t)w * (size_t)h);
	if (p->mask) memcpy(p->mask, alpha, (size_t)w * (size_t)h);
	snprintf(p->mask_path, sizeof p->mask_path, "%s/pp-cover-mask-%08x", pp_env("PAPERPLANE_RUN", "/run/paperplane"),
	         (unsigned)p->spec.mask_hash);
}

/* The plan's mask as a PPMASK1 file on tmpfs (thread; once a plan). 0 written, -1 not. */
static int write_mask(struct plan *p)
{
	const int w = p->spec.win_w, h = p->spec.win_h;
	char tmp[PP_MEDIA_PATH + 8];
	snprintf(tmp, sizeof tmp, "%s.tmp", p->mask_path);
	FILE *f = fopen(tmp, "wb");
	if (!f) return -1;
	uint8_t head[PPC_MASK_HEAD];
	memcpy(head, PPC_MASK_MAGIC, 8);
	for (int i = 0; i < 4; i++) {
		head[8 + i] = (uint8_t)((unsigned)w >> (8 * i));
		head[12 + i] = (uint8_t)((unsigned)h >> (8 * i));
	}
	int ok = fwrite(head, 1, sizeof head, f) == sizeof head && fwrite(p->mask, 1, (size_t)w * (size_t)h, f) == (size_t)w * (size_t)h;
	ok = !fclose(f) && ok;
	if (!ok || rename(tmp, p->mask_path)) {
		unlink(tmp);
		return -1;
	}
	return 0;
}

void pp_covers_plan_end(void)
{
	struct plan *p = g_building;
	g_building = NULL;
	if (p && p->spec.mask_hash && !p->mask) { /* a mask without its pixels: no covers made for it, nor for the last folder */
		plan_free(p);
		pp_covers_drop();
		return;
	}
	if (!p || !p->folder[0]) {
		plan_free(p);
		return;
	}
	pthread_mutex_lock(&g_lock);
	p->gen = ++g_gen;
	/* The old plan may still be read by the thread's job under way: freed a few plans later. */
	plan_free(g_old_plans[3]);
	memmove(g_old_plans + 1, g_old_plans, 3 * sizeof *g_old_plans);
	g_old_plans[0] = g_plan;
	g_plan = p;
	g_nwant = 0;
	drop_requests();
	pthread_cond_signal(&g_cond);
	pthread_mutex_unlock(&g_lock);
	g_stop_jobs = 0;
	g_fails = 0;
	start_thread();
}

int pp_covers_plan_is(const char *sys, const struct pp_cover_spec *spec, int n, const void *owner)
{
	const struct plan *p = g_plan;
	return p && p->owner == owner && p->n == n && !strcmp(p->sys, sys) && !memcmp(&p->spec, spec, sizeof *spec);
}

void pp_covers_select(int sel) { atomic_store(&g_sel, sel); }

void pp_covers_drop(void)
{
	if (g_plan) { /* the covers on screen in the folder's last frame are kept for the next PP_COVERS_FOLDERS folders */
		g_pin_seq++;
		for (int k = 0; k < PP_COVERS_RING; k++)
			if (g_ring[k].shown == g_shown_frame && g_shown_frame && atomic_load(&g_ring[k].state) != R_FREE) g_ring[k].pin = g_pin_seq;
	}
	pthread_mutex_lock(&g_lock);
	if (g_plan) {
		plan_free(g_old_plans[3]);
		memmove(g_old_plans + 1, g_old_plans, 3 * sizeof *g_old_plans);
		g_old_plans[0] = g_plan;
		g_plan = NULL;
	}
	g_nwant = 0;
	drop_requests();
	pthread_mutex_unlock(&g_lock);
}

void pp_covers_pause(int on)
{
	atomic_store(&g_paused, on ? 1 : 0);
	if (!on) {
		pthread_mutex_lock(&g_lock);
		pthread_cond_signal(&g_cond);
		pthread_mutex_unlock(&g_lock);
	}
}

static int item_path(const struct plan *p, int i, char *out, size_t len)
{
	if (!p || i < 0 || i >= p->n || !p->rel[i]) return -1;
	char root[PP_MEDIA_PATH], rel[PP_MEDIA_PATH];
	if (pp_covers_rel(p->folder, p->sys, p->pool + p->rel[i] - 1, rel, sizeof rel)) return -1;
	int k = snprintf(out, len, "%s/%s", cache_root(root, sizeof root), rel);
	return k > 0 && (size_t)k < len ? 0 : -1;
}

int pp_covers_path(int i, char *out, size_t len) { return item_path(g_plan, i, out, len); }

/* ---- the ring (UI side) ---- */

static void ring_free(struct ring *r);

/* Reads asked for and not taken by the thread yet are dropped (another folder): their slots are free again, never
 * left loading. UI thread, under g_lock. */
static void drop_requests(void)
{
	for (int q = 0; q < g_nreq; q++) ring_free(&g_ring[g_req[q].slot]);
	g_nreq = 0;
}

static void ring_free(struct ring *r)
{
	pp_img_free(&r->c.sel);
	pp_img_free(&r->c.side);
	memset(&r->c, 0, sizeof r->c);
	r->key[0] = 0;
	r->hash = 0;
	r->pin = 0;
	r->shown = 0;
	atomic_store(&r->state, R_FREE);
}

static uint32_t key_hash(const char *k) { return shf_fnv1a((const uint8_t *)k, strlen(k)); }

/* A pin of one of the last PP_COVERS_FOLDERS folders left. */
static int pin_live(uint32_t pin) { return pin && pin + PP_COVERS_FOLDERS > g_pin_seq; }

/* In use: asked for or shown by the last frame. */
static int in_use(const struct ring *r) { return (g_ask_frame && r->used == g_ask_frame) || (g_shown_frame && r->shown == g_shown_frame); }

/* The slot to let go (with_bytes: one holding pictures): never one loading or in use; a slot without a live pin first,
 * the least recently asked; then (pins too) the pinned ones, the oldest folder's first. NULL: none. */
static struct ring *ring_victim(int with_bytes, int pins)
{
	struct ring *best = NULL;
	int best_pinned = 0;
	for (int i = 0; i < PP_COVERS_RING; i++) {
		struct ring *r = &g_ring[i];
		const int st = atomic_load(&r->state);
		if (st == R_FREE || st == R_LOADING || (with_bytes && st != R_READY)) continue;
		if (in_use(r)) continue;
		const int pinned = pin_live(r->pin);
		if (pinned && !pins) continue;
		if (!best || pinned < best_pinned ||
		    (pinned == best_pinned && (pinned && r->pin != best->pin ? r->pin < best->pin : r->used < best->used))) {
			best = r;
			best_pinned = pinned;
		}
	}
	return best;
}

static size_t img_bytes(const struct pp_img *p) { return p->px ? (size_t)p->w * (size_t)p->h * 4 : 0; }

static size_t keep_bytes(void)
{
	size_t mb = PP_COVERS_KEEP_MB;
#ifdef PP_HOST
	const char *e = getenv("PP_COVERS_KEEP_MB");
	if (e && atoi(e) > 0) mb = (size_t)atoi(e);
#endif
	return mb << 20;
}

/* The decoded covers within keep_bytes: the slots ring_victim picks go until they are (UI thread). Pinned covers go
 * only to make that room: never while what is in use alone passes it. */
static void keep_budget(void)
{
	size_t held = 0, used = 0;
	for (int i = 0; i < PP_COVERS_RING; i++) {
		if (atomic_load_explicit(&g_ring[i].state, memory_order_acquire) != R_READY) continue;
		const size_t b = img_bytes(&g_ring[i].c.sel) + img_bytes(&g_ring[i].c.side);
		held += b;
		if (in_use(&g_ring[i])) used += b;
	}
	while (held > keep_bytes()) {
		struct ring *r = ring_victim(1, used < keep_bytes());
		if (!r) break; /* everything held is on screen now: over it until the screen changes */
		held -= img_bytes(&r->c.sel) + img_bytes(&r->c.side);
		ring_free(r);
	}
}

/* A slot for key: a free one, else the one ring_victim picks. */
static struct ring *ring_take(void)
{
	for (int i = 0; i < PP_COVERS_RING; i++)
		if (atomic_load(&g_ring[i].state) == R_FREE) return &g_ring[i];
	struct ring *best = ring_victim(0, 1);
	if (best) ring_free(best);
	return best;
}

void pp_covers_shown(const struct pp_cover *c)
{
	if (!c || (const void *)c < (const void *)g_ring || (const void *)c >= (const void *)(g_ring + PP_COVERS_RING)) return;
	struct ring *r = &g_ring[((const char *)c - (const char *)g_ring) / sizeof g_ring[0]];
	if (&r->c != c) return;
	r->shown = g_frame;
	g_shown_frame = g_frame;
}

const struct pp_cover *pp_covers_get(int i)
{
	static struct pp_cover none = { PP_COVER_NONE, { 0 }, { 0 }, 0, 0, 0 }, wait = { PP_COVER_WAIT, { 0 }, { 0 }, 0, 0, 0 };
	struct plan *p = g_plan;
	if (!p || i < 0 || i >= p->n) return &none;
	if (!p->pic[i]) return &none;
	char key[PP_MEDIA_PATH];
	if (item_path(p, i, key, sizeof key)) return &none;
	const uint32_t hash = key_hash(key);
	g_ask_frame = g_frame;
	for (int k = 0; k < PP_COVERS_RING; k++) {
		struct ring *r = &g_ring[k];
		if (r->hash != hash || atomic_load_explicit(&r->state, memory_order_acquire) == R_FREE || strcmp(r->key, key)) continue;
		r->used = g_frame;
		switch (atomic_load_explicit(&r->state, memory_order_acquire)) {
		case R_READY: return &r->c;
		case R_NONE: return &none;
		case R_LOADING: /* still waiting to be read: to the front, the last asked is read first (the selected) */
			pthread_mutex_lock(&g_lock);
			for (int q = 0; q < g_nreq - 1; q++)
				if (g_req[q].slot == k) {
					memmove(g_req + q, g_req + q + 1, (size_t)(g_nreq - 1 - q) * sizeof *g_req);
					g_req[g_nreq - 1].slot = k;
					break;
				}
			pthread_mutex_unlock(&g_lock);
			return &wait;
		default: return &wait; /* missing until its job is done */
		}
	}
	if (atomic_load(&g_paused)) return &wait;
	struct ring *r = ring_take();
	if (!r) return &wait;
	snprintf(r->key, sizeof r->key, "%s", key);
	r->hash = hash;
	r->gen = p->gen;
	r->item = i;
	r->used = g_frame;
	atomic_store(&r->state, R_LOADING);
	pthread_mutex_lock(&g_lock);
	if (g_nreq == REQ_MAX) { /* the oldest ask goes: its slot is free again */
		ring_free(&g_ring[g_req[0].slot]);
		memmove(g_req, g_req + 1, (REQ_MAX - 1) * sizeof *g_req);
		g_nreq--;
	}
	g_req[g_nreq++].slot = (int)(r - g_ring);
	pthread_cond_signal(&g_cond);
	pthread_mutex_unlock(&g_lock);
	start_thread();
	return &wait;
}

/* ---- usage.txt ---- */

static long long usage_sum(void)
{
	long long t = 0;
	for (int i = 0; i < g_nusage; i++) t += g_usage[i].bytes;
	return t;
}

static void usage_add(const char *folder, long long bytes)
{
	int k = -1;
	for (int i = 0; i < g_nusage; i++)
		if (!strcmp(g_usage[i].folder, folder)) k = i;
	if (k < 0 && g_nusage < USAGE_MAX) {
		k = g_nusage++;
		snprintf(g_usage[k].folder, sizeof g_usage[k].folder, "%s", folder);
		g_usage[k].bytes = 0;
	}
	if (k < 0) return;
	g_usage[k].bytes += bytes;
	if (g_usage[k].bytes < 0) g_usage[k].bytes = 0;
	g_usage_dirty = 1;
}

static long long limit_bytes(void)
{
	long long mb = PP_COVERS_LIMIT_MB;
#ifdef PP_HOST
	const char *e = getenv("PP_COVERS_LIMIT_MB");
	if (e && atoll(e) > 0) mb = atoll(e);
#endif
	return mb << 20;
}

/* Host tests: PP_COVERS_HOLD holds every job (the cache filling, with default labels). Never on a device. */
static int held(void)
{
#ifdef PP_HOST
	return getenv("PP_COVERS_HOLD") != NULL;
#else
	return 0;
#endif
}

/* ---- the job's result (UI thread, from pp_media_read) ---- */

static void ring_invalidate(int gen, int item, int none)
{
	for (int k = 0; k < PP_COVERS_RING; k++) {
		struct ring *r = &g_ring[k];
		if (r->gen != gen || r->item != item || atomic_load(&r->state) != R_MISSING) continue;
		if (none) atomic_store(&r->state, R_NONE);
		else ring_free(r); /* asked again at the next frame: read from the new file */
	}
}

static void cover_done(int id, int result, unsigned ms, unsigned long bytes)
{
	if (id != g_out.id) return;
	const int gen = g_out.gen, item = g_out.item;
	const long old = g_out.old_bytes;
	g_out.id = -1;
	struct plan *p = g_plan;
	if (pp_testlog || result == PP_COVER_JOB_FAIL) {
		char path[PP_MEDIA_PATH] = "";
		if (p && p->gen == gen) item_path(p, item, path, sizeof path);
		pp_log_event("cover_cache", "result=%s ms=%u bytes=%lu path=%s",
		             result == PP_COVER_JOB_OK ? "ok" : result == PP_COVER_JOB_NONE ? "none" : result == PP_COVER_JOB_FAIL ? "fail" : "lost",
		             ms, bytes, path);
	}
	if (result == PP_COVER_JOB_LOST) { /* asked again later */
		pthread_mutex_lock(&g_lock);
		if (p && p->gen == gen && g_nwant < WANT_MAX) g_want[g_nwant++] = (struct want){ gen, item, old };
		pthread_mutex_unlock(&g_lock);
		return;
	}
	if (result == PP_COVER_JOB_FAIL) {
		if (p && p->gen == gen) p->failed[item] = 1;
		ring_invalidate(gen, item, 1);
		if (++g_fails >= FAILS_STOP && !g_stop_jobs) {
			g_stop_jobs = 1;
			pp_log_event("cover_cache_stop", "fails=%d", g_fails);
		}
		return;
	}
	g_fails = 0;
	if (p && p->gen == gen) {
		pthread_mutex_lock(&g_lock);
		usage_add(p->folder, (long long)bytes - old);
		pthread_cond_signal(&g_cond);
		pthread_mutex_unlock(&g_lock);
	}
	ring_invalidate(gen, item, result == PP_COVER_JOB_NONE);
	atomic_store(&g_news, 1); /* drawn again: the new cover is asked for */
}

int pp_covers_tick(void)
{
	static int hooked;
	if (!hooked) {
		pp_media_cover_hook(cover_done);
		hooked = 1;
	}
	g_frame++;
	keep_budget();
	atomic_store(&g_clip, pp_media_cover_paused());
	int news = atomic_exchange(&g_news, 0);
	struct plan *p = g_plan;
	if (!p || g_stop_jobs || atomic_load(&g_paused) || g_out.id >= 0 || pp_media_cover_busy() || pp_media_cover_paused()) return news;
	if (held()) return news; /* host tests: the cache filling, held (default labels) */
	/* The wanted job nearest the selection. */
	pthread_mutex_lock(&g_lock);
	int best = -1, sel = atomic_load(&g_sel), bestd = 0;
	for (int i = 0; i < g_nwant; i++) {
		if (g_want[i].gen != p->gen) continue;
		int d = abs(g_want[i].item - sel);
		if (best < 0 || d < bestd) best = i, bestd = d;
	}
	struct want w = { 0, 0, 0 };
	if (best >= 0) {
		w = g_want[best];
		g_want[best] = g_want[--g_nwant];
	}
	pthread_mutex_unlock(&g_lock);
	if (best < 0 || p->failed[w.item] || !p->pic[w.item]) return news;
	char dst[PP_MEDIA_PATH];
	if (item_path(p, w.item, dst, sizeof dst)) return news;
	const struct pp_cover_spec *s = &p->spec;
	const int id = g_next_id++;
	if (s->mask_hash && atomic_load(&p->mask_ready) == 2) return news; /* no mask file: no covers this time */
	if (s->mask_hash && !atomic_load(&p->mask_ready)) { /* its mask file not written yet: asked again later */
		pthread_mutex_lock(&g_lock);
		if (g_nwant < WANT_MAX) g_want[g_nwant++] = w;
		pthread_mutex_unlock(&g_lock);
		return news;
	}
	if (pp_media_cover_ask(id, s->win_w, s->win_h, shf_words_fit[item_fit(p, w.item)], shf_words_anchor[item_anchor(p, w.item)],
	                       s->alpha || p->lab[w.item], s->radius, p->pool + p->pic[w.item] - 1, dst,
	                       s->mask_hash ? p->mask_path : NULL) == 0) {
		g_out.id = id;
		g_out.gen = w.gen;
		g_out.item = w.item;
		g_out.old_bytes = w.old_bytes;
		g_out.t0 = now_ms();
	} else {
		pthread_mutex_lock(&g_lock); /* not now: kept */
		if (g_nwant < WANT_MAX) g_want[g_nwant++] = w;
		pthread_mutex_unlock(&g_lock);
	}
	return news;
}

void pp_covers_forget(const char *rel)
{
	if (strncmp(rel, "Roms/", 5) || !strchr(rel + 5, '/')) return; /* a system's folder or Roms itself: kept */
	pthread_mutex_lock(&g_lock);
	if (g_nforget < 8) snprintf(g_forget[g_nforget++], sizeof g_forget[0], "%s", rel + 5);
	pthread_cond_signal(&g_cond);
	pthread_mutex_unlock(&g_lock);
	start_thread();
	/* What is in memory of that game goes too. */
	for (int k = 0; k < PP_COVERS_RING; k++)
		if (atomic_load(&g_ring[k].state) != R_LOADING && g_ring[k].key[0]) ring_free(&g_ring[k]);
}

/* ---- the thread ---- */

/* The whole file, at most PPC_MAX_BYTES; NULL when missing or unreadable (*size its size, -1 when missing). */
static uint8_t *read_ppc(const char *path, long *size)
{
	*size = -1;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return NULL;
	struct stat st;
	if (fstat(fd, &st) || !S_ISREG(st.st_mode)) {
		close(fd);
		return NULL;
	}
	*size = (long)st.st_size;
	if (st.st_size < PPC_HEAD || st.st_size > PPC_MAX_BYTES) {
		close(fd);
		return NULL;
	}
	uint8_t *b = malloc((size_t)st.st_size);
	size_t got = 0;
	while (b && got < (size_t)st.st_size) {
		ssize_t r = read(fd, b + got, (size_t)st.st_size - got);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) break;
		got += (size_t)r;
	}
	close(fd);
	if (!b || got != (size_t)st.st_size) {
		free(b);
		return NULL;
	}
	return b;
}

/* The header's stamp against the source: 1 current, 0 not. */
static int stamp_ok(const struct ppc_head *h, const char *src)
{
	struct stat st;
	return src && !stat(src, &st) && (uint64_t)st.st_size == h->src_size && (uint64_t)st.st_mtime == h->src_mtime;
}

/* Only the header (the fill's check): 1 current, 0 stale or missing (*size: the old file's, -1 none). */
static int check_ppc(const char *path, const char *src, long *size)
{
	*size = -1;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return 0;
	struct stat st;
	uint8_t b[PPC_HEAD];
	int ok = !fstat(fd, &st) && read(fd, b, sizeof b) == (ssize_t)sizeof b;
	close(fd);
	if (!ok) return 0;
	*size = (long)st.st_size;
	struct ppc_head h;
	if (ppc_head_read(b, (b[24] & PPC_NONE) ? PPC_HEAD : (uint64_t)st.st_size, &h)) return 0;
	return stamp_ok(&h, src);
}

static void want_job(int gen, int item, long old)
{
	for (int i = 0; i < g_nwant; i++)
		if (g_want[i].gen == gen && g_want[i].item == item) return;
	if (g_out.id >= 0 && g_out.gen == gen && g_out.item == item) return;
	if (g_nwant < WANT_MAX) g_want[g_nwant++] = (struct want){ gen, item, old };
}

/* One read for the ring (slot: LOADING, the thread's until its state changes). */
static void do_read(struct ring *r, const struct plan *p)
{
	uint64_t t0 = now_ms();
#ifdef PP_HOST
	if (getenv("PP_FAKE_COVER_READ_MS")) usleep((useconds_t)atoi(getenv("PP_FAKE_COVER_READ_MS")) * 1000); /* a slow card */
#endif
	long size;
	uint8_t *b = read_ppc(r->key, &size);
	const char *src = p && p->gen == r->gen && r->item < p->n && p->pic[r->item] ? p->pool + p->pic[r->item] - 1 : NULL;
	struct ppc_head h;
	int state = R_MISSING;
	if (b && !ppc_head_read(b, (uint64_t)size, &h) && stamp_ok(&h, src)) {
		if (h.flags & PPC_NONE) {
			state = R_NONE;
		} else if (!pp_img_from(&r->c.sel, b + PPC_HEAD, (size_t)size - PPC_HEAD) &&
		           (r->c.sel.opaque || p->spec.mask_hash || p->spec.alpha || (r->item < p->n && p->lab[r->item]))) {
			const struct pp_cover_spec *s = &p->spec;
			const int fit = r->item < p->n ? item_fit(p, r->item) : s->fit;
			int dh = s->side_h, dw = s->side_w;
			r->c.fit = fit;
			r->c.anchor = r->item < p->n ? item_anchor(p, r->item) : s->anchor;
			if (fit == SHF_FIT_NATURAL) dw = (int)(((int64_t)r->c.sel.w * dh * 2 + r->c.sel.h) / (2 * r->c.sel.h));
			else if (fit == SHF_FIT_FIT || fit == SHF_FIT_CONTAIN) { /* the fitted picture at the side scale */
				dw = (int)(((int64_t)r->c.sel.w * s->side_w * 2 + s->win_w) / (2 * s->win_w));
				dh = (int)(((int64_t)r->c.sel.h * s->side_h * 2 + s->win_h) / (2 * s->win_h));
			}
			if (dw < 1) dw = 1;
			if (dh < 1) dh = 1;
			if (!pp_covers_shrink(&r->c.sel, dw, dh, &r->c.side) && pp_img_core(&r->c.sel) == 0 && pp_img_core(&r->c.side) == 0) {
				state = R_READY;
				r->c.state = PP_COVER_READY;
				r->c.ready_ms = now_ms();
			} else {
				pp_img_free(&r->c.sel);
				pp_img_free(&r->c.side);
			}
		} else {
			pp_img_free(&r->c.sel);
		}
	}
	free(b);
	if (pp_testlog)
		pp_log_event("cover_read", "ok=%d state=%s bytes=%ld ms=%llu path=%s", state == R_READY, state == R_READY ? "ready" : state == R_NONE ? "none" : "missing",
		             size, (unsigned long long)(now_ms() - t0), r->key);
	if (state == R_MISSING && src) {
		pthread_mutex_lock(&g_lock);
		want_job(r->gen, r->item, size > 0 ? size : 0);
		if (p && p->gen == r->gen) p->checked[r->item] = 1;
		pthread_mutex_unlock(&g_lock);
	} else if (state == R_MISSING) {
		state = R_NONE;
	} else if (p && p->gen == r->gen) {
		p->checked[r->item] = 1;
	}
	atomic_store_explicit(&r->state, state, memory_order_release);
	atomic_store(&g_news, 1);
	pp_worker_wake_ui();
}

/* The next item of the folder to look at, in the fill's order; -1 when every one has been. */
static int next_unchecked(const struct plan *p)
{
	const int sel = atomic_load(&g_sel);
	for (int k = 0;; k++) {
		int i = pp_covers_order(sel < p->n ? sel : 0, p->n, k);
		if (i < 0) return -1;
		if (!p->checked[i] && p->pic[i]) return i;
	}
}

static int rm_tree(const char *path)
{
	struct stat st;
	if (lstat(path, &st)) return 0;
	if (!S_ISDIR(st.st_mode)) return unlink(path);
	DIR *d = opendir(path);
	if (d) {
		struct dirent *e;
		char sub[PP_MEDIA_PATH];
		while ((e = readdir(d))) {
			if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
			snprintf(sub, sizeof sub, "%s/%s", path, e->d_name);
			rm_tree(sub);
		}
		closedir(d);
	}
	return rmdir(path);
}

/* Bytes under path, stray .tmp files removed on the way. */
static long long tree_bytes(const char *path)
{
	struct stat st;
	if (lstat(path, &st)) return 0;
	if (!S_ISDIR(st.st_mode)) {
		size_t n = strlen(path);
		if (n > 4 && !strcmp(path + n - 4, ".tmp")) {
			unlink(path);
			return 0;
		}
		return (long long)st.st_size;
	}
	long long t = 0;
	DIR *d = opendir(path);
	if (!d) return 0;
	struct dirent *e;
	char sub[PP_MEDIA_PATH];
	while ((e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
		snprintf(sub, sizeof sub, "%s/%s", path, e->d_name);
		t += tree_bytes(sub);
	}
	closedir(d);
	return t;
}

static void usage_load(void)
{
	char root[PP_MEDIA_PATH], path[PP_MEDIA_PATH + 16];
	snprintf(path, sizeof path, "%s/usage.txt", cache_root(root, sizeof root));
	FILE *f = fopen(path, "r");
	int bad = 0;
	g_nusage = 0;
	if (f) {
		char line[200], folder[64];
		long long bytes;
		while (fgets(line, sizeof line, f)) {
			if (sscanf(line, "%lld %63s", &bytes, folder) != 2 || bytes < 0) {
				bad = 1;
				break;
			}
			usage_add(folder, bytes);
		}
		fclose(f);
	} else {
		struct stat st;
		bad = !stat(root, &st); /* a cache without its usage file: counted again */
	}
	g_usage_loaded = 1;
	g_usage_dirty = 0;
	if (bad) {
		g_nusage = 0;
		g_usage_scan = 1;
	}
}

static void usage_scan(void)
{
	char root[PP_MEDIA_PATH], sub[PP_MEDIA_PATH];
	cache_root(root, sizeof root);
	g_nusage = 0;
	DIR *d = opendir(root);
	if (d) {
		struct dirent *e;
		while ((e = readdir(d))) {
			if (e->d_name[0] == '.' || !strcmp(e->d_name, "usage.txt")) continue;
			if (snprintf(sub, sizeof sub, "%s/%s", root, e->d_name) >= (int)sizeof sub) continue;
			struct stat st;
			if (lstat(sub, &st) || !S_ISDIR(st.st_mode)) continue;
			usage_add(e->d_name, tree_bytes(sub));
		}
		closedir(d);
	}
	g_usage_scan = 0;
	g_usage_dirty = 1;
	pp_log_event("cover_usage_scan", "folders=%d bytes=%lld", g_nusage, usage_sum());
}

static void usage_write(void)
{
	char root[PP_MEDIA_PATH], path[PP_MEDIA_PATH + 16], tmp[PP_MEDIA_PATH + 24];
	cache_root(root, sizeof root);
	snprintf(path, sizeof path, "%s/usage.txt", root);
	snprintf(tmp, sizeof tmp, "%s/.usage.txt.tmp", root);
	FILE *f = fopen(tmp, "w");
	if (!f) return; /* the folder is made with the first cover */
	for (int i = 0; i < g_nusage; i++) fprintf(f, "%lld %s\n", g_usage[i].bytes, g_usage[i].folder);
	if (fclose(f) == 0 && rename(tmp, path) == 0) g_usage_dirty = 0;
	else unlink(tmp);
	g_usage_written = now_ms();
	if (pp_testlog) pp_log_event("cover_usage_write", "folders=%d bytes=%lld ok=%d", g_nusage, usage_sum(), !g_usage_dirty);
}

/* The newest "opened" time under a size folder (0: none). */
static time_t folder_opened(const char *dir)
{
	time_t best = 0;
	DIR *d = opendir(dir);
	if (!d) return 0;
	struct dirent *e;
	char path[PP_MEDIA_PATH];
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.') continue;
		if (snprintf(path, sizeof path, "%s/%s/opened", dir, e->d_name) >= (int)sizeof path) continue;
		struct stat st;
		if (!stat(path, &st) && st.st_mtime > best) best = st.st_mtime;
	}
	closedir(d);
	return best;
}

/* Over the limit: whole size folders not in use, oldest first; then in the folder in use, whole system folders by
 * their oldest "opened", never the one open. Called with g_lock held; unlocks while deleting. */
static void enforce_limit(const char *in_use, const char *open_sys)
{
	char root[PP_MEDIA_PATH], path[PP_MEDIA_PATH];
	cache_root(root, sizeof root);
	while (usage_sum() > limit_bytes()) {
		int oldest = -1;
		time_t when = 0;
		for (int i = 0; i < g_nusage; i++) {
			if (in_use && !strcmp(g_usage[i].folder, in_use)) continue;
			if (snprintf(path, sizeof path, "%s/%s", root, g_usage[i].folder) >= (int)sizeof path) path[0] = 0; /* too long: nothing there */
			time_t t = folder_opened(path);
			if (oldest < 0 || t < when) oldest = i, when = t;
		}
		if (oldest >= 0) {
			char folder[64];
			snprintf(folder, sizeof folder, "%s", g_usage[oldest].folder);
			g_usage[oldest] = g_usage[--g_nusage];
			g_usage_dirty = 1;
			if (snprintf(path, sizeof path, "%s/%s", root, folder) >= (int)sizeof path) continue; /* counted out, nothing there */
			pthread_mutex_unlock(&g_lock);
			rm_tree(path);
			pthread_mutex_lock(&g_lock);
			pp_log_event("cover_cache_limit", "removed=%s", folder);
			continue;
		}
		if (!in_use) break;
		/* The folder in use: its oldest system folder that is not open. */
		char dir[PP_MEDIA_PATH], victim[64] = "";
		if (snprintf(dir, sizeof dir, "%s/%s", root, in_use) >= (int)sizeof dir) break;
		DIR *d = opendir(dir);
		if (!d) break;
		struct dirent *e;
		time_t vt = 0;
		while ((e = readdir(d))) {
			if (e->d_name[0] == '.' || (open_sys && !strcmp(e->d_name, open_sys))) continue;
			if (snprintf(path, sizeof path, "%s/%s/opened", dir, e->d_name) >= (int)sizeof path) continue;
			struct stat st;
			time_t t = stat(path, &st) ? 0 : st.st_mtime;
			if (!victim[0] || t < vt) {
				if (snprintf(victim, sizeof victim, "%s", e->d_name) >= (int)sizeof victim) continue;
				vt = t;
			}
		}
		closedir(d);
		if (!victim[0]) break;
		if (snprintf(path, sizeof path, "%s/%s", dir, victim) >= (int)sizeof path) break;
		pthread_mutex_unlock(&g_lock);
		long long freed = tree_bytes(path);
		rm_tree(path);
		pthread_mutex_lock(&g_lock);
		usage_add(in_use, -freed);
		pp_log_event("cover_cache_limit", "removed=%s/%s", in_use, victim);
	}
}

/* Files' change below Roms: rel is "<SYS>/<path>". The game's .ppc (a picture in boxart/, .media/ or labels/: its
 * game's), or a folder's, in every size folder. */
static void forget_now(const char *rel)
{
	char game[PP_MEDIA_PATH], root[PP_MEDIA_PATH], path[PP_MEDIA_PATH * 2];
	snprintf(game, sizeof game, "%s", rel);
	char *media = strstr(game, "/boxart/");
	if (!media) media = strstr(game, "/.media/");
	if (!media) media = strstr(game, "/labels/");
	if (media) memmove(media, strchr(media + 1, '/'), strlen(strchr(media + 1, '/')) + 1);
	cache_root(root, sizeof root);
	DIR *d = opendir(root);
	if (!d) return;
	struct dirent *e;
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.' || !strcmp(e->d_name, "usage.txt")) continue;
		char sys[32], *slash = strchr(game, '/');
		if (!slash) continue;
		snprintf(sys, sizeof sys, "%.*s", (int)(slash - game), game);
		char ppc[PP_MEDIA_PATH];
		if (pp_covers_rel(e->d_name, sys, slash + 1, ppc, sizeof ppc)) continue;
		snprintf(path, sizeof path, "%s/%s", root, ppc);
		struct stat st;
		if (!stat(path, &st)) {
			pthread_mutex_lock(&g_lock);
			usage_add(e->d_name, -(long long)st.st_size);
			pthread_mutex_unlock(&g_lock);
			unlink(path);
		}
		if (snprintf(path, sizeof path, "%s/%s/%s", root, e->d_name, game) >= (int)sizeof path) continue; /* a folder of games */
		if (!lstat(path, &st) && S_ISDIR(st.st_mode)) {
			long long b = tree_bytes(path);
			rm_tree(path);
			pthread_mutex_lock(&g_lock);
			usage_add(e->d_name, -b);
			pthread_mutex_unlock(&g_lock);
		}
	}
	closedir(d);
}

/* Each missing folder of path's parent, from the top. */
static void make_parents(char *path)
{
	for (char *s = strchr(path + 1, '/'); s; s = strchr(s + 1, '/')) {
		*s = 0;
		mkdir(path, 0755);
		*s = '/';
	}
}

/* The system's "opened" now. Its folder is made here when the folder has a picture to make covers of: a system first
 * opened has its time from the start, so the size limit never takes it for the oldest. */
static void touch_opened(const struct plan *p)
{
	char root[PP_MEDIA_PATH], path[PP_MEDIA_PATH * 2];
	snprintf(path, sizeof path, "%s/%s/%s/opened", cache_root(root, sizeof root), p->folder, p->sys);
	int fd = open(path, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
	if (fd < 0 && errno == ENOENT) {
		int any = 0;
		for (int i = 0; i < p->n && !any; i++) any = p->pic[i] != 0;
		if (!any) return;
		make_parents(path);
		fd = open(path, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
	}
	if (fd < 0) return;
	futimens(fd, NULL);
	close(fd);
}

static void *thread_main(void *arg)
{
	(void)arg;
	int touched_gen = 0;
	/* Over the limit with nothing left to remove (the open system's folder alone is over it): not tried again until
	 * the total or the folder on show changes. */
	long long stuck_sum = -1;
	int stuck_gen = -1;
	pthread_mutex_lock(&g_lock);
	for (;;) {
		struct plan *p = g_plan;
		int idle = atomic_load(&g_paused) || atomic_load(&g_clip);
		atomic_store(&g_busy, 1);
		if (!idle && g_nforget) {
			char rel[PP_MEDIA_PATH];
			snprintf(rel, sizeof rel, "%s", g_forget[0]);
			memmove(g_forget, g_forget + 1, (size_t)--g_nforget * sizeof g_forget[0]);
			pthread_mutex_unlock(&g_lock);
			if (!g_usage_loaded) usage_load();
			forget_now(rel);
			pthread_mutex_lock(&g_lock);
			continue;
		}
		if (!idle && g_nreq) { /* the newest ask first: what is on screen now */
			struct ring *r = &g_ring[g_req[--g_nreq].slot];
			pthread_mutex_unlock(&g_lock);
			do_read(r, p);
			pthread_mutex_lock(&g_lock);
			continue;
		}
		if (!idle && p && !g_usage_loaded) {
			pthread_mutex_unlock(&g_lock);
			usage_load();
			pthread_mutex_lock(&g_lock);
			continue;
		}
		if (!idle && p && touched_gen != p->gen) {
			touched_gen = p->gen;
			pthread_mutex_unlock(&g_lock);
			touch_opened(p);
			pthread_mutex_lock(&g_lock);
			continue;
		}
		if (!idle && p && p->mask && !atomic_load(&p->mask_ready)) {
			pthread_mutex_unlock(&g_lock);
			atomic_store(&p->mask_ready, write_mask(p) == 0 ? 1 : 2);
			pthread_mutex_lock(&g_lock);
			continue;
		}
		if (!idle && g_usage_loaded && usage_sum() > limit_bytes() && (usage_sum() != stuck_sum || (p ? p->gen : 0) != stuck_gen)) {
			enforce_limit(p ? p->folder : NULL, p ? p->sys : NULL);
			if (usage_sum() > limit_bytes()) {
				stuck_sum = usage_sum();
				stuck_gen = p ? p->gen : 0;
				pp_log_event("cover_cache_full", "bytes=%lld limit=%lld", stuck_sum, limit_bytes());
			}
			continue;
		}
		if (!idle && g_usage_dirty && now_ms() >= g_usage_written + USAGE_WRITE_MS) {
			pthread_mutex_unlock(&g_lock);
			usage_write();
			pthread_mutex_lock(&g_lock);
			continue;
		}
		int item = !idle && p && g_nwant < WANT_MAX / 2 ? next_unchecked(p) : -1;
		if (item >= 0) { /* the fill: one header and one stat */
			char path[PP_MEDIA_PATH];
			p->checked[item] = 1;
			const int gen = p->gen;
			const char *src = p->pool + p->pic[item] - 1;
			int have = !item_path(p, item, path, sizeof path);
			pthread_mutex_unlock(&g_lock);
			long size = -1;
			int current = have && check_ppc(path, src, &size);
			pthread_mutex_lock(&g_lock);
			if (have && !current && g_plan && g_plan->gen == gen) want_job(gen, item, size > 0 ? size : 0);
			continue;
		}
		if (!idle && g_usage_scan) {
			pthread_mutex_unlock(&g_lock);
			usage_scan();
			pthread_mutex_lock(&g_lock);
			continue;
		}
		if (g_usage_dirty && !idle) { /* a write due later */
			struct timespec ts;
			clock_gettime(CLOCK_REALTIME, &ts);
			ts.tv_nsec += 200 * 1000000L;
			if (ts.tv_nsec >= 1000000000L) {
				ts.tv_sec++;
				ts.tv_nsec -= 1000000000L;
			}
			atomic_store(&g_busy, 0);
			pthread_cond_timedwait(&g_cond, &g_lock, &ts);
			continue;
		}
		if (idle) { /* a clip or a game: looked at again shortly (a clip's end is not signalled) */
			struct timespec ts;
			clock_gettime(CLOCK_REALTIME, &ts);
			ts.tv_sec += 1;
			atomic_store(&g_busy, 0);
			pthread_cond_timedwait(&g_cond, &g_lock, &ts);
			continue;
		}
		atomic_store(&g_busy, 0);
		pthread_cond_wait(&g_cond, &g_lock);
	}
	return NULL;
}

int pp_covers_settled(void)
{
	if (!g_plan) return 1;
	pthread_mutex_lock(&g_lock);
	int busy = g_nreq || g_nforget || atomic_load(&g_busy) || next_unchecked(g_plan) >= 0;
	int jobs = g_nwant > 0 || g_out.id >= 0;
	pthread_mutex_unlock(&g_lock);
	if (held() || g_stop_jobs) jobs = 0; /* held, or stopped after failures: nothing more will be made */
	for (int k = 0; k < PP_COVERS_RING && !busy; k++) {
		int st = atomic_load(&g_ring[k].state);
		if (st == R_LOADING || (st == R_MISSING && !held() && !g_stop_jobs)) busy = 1;
	}
	return !busy && !jobs && !atomic_load(&g_news);
}

void pp_covers_flush(void)
{
	if (!g_thread) return;
	pthread_mutex_lock(&g_lock); /* the thread waits meanwhile */
	if (g_usage_loaded && g_usage_dirty) usage_write();
	pthread_mutex_unlock(&g_lock);
}
