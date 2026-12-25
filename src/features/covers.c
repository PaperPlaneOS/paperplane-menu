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
#include "folders.h"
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
#define HOME_MAX 32     /* home carts asked for (one a system) */
#define HOME_DONE_MAX 64 /* home results waiting for the UI (a read's and a job's a cart) */
#define MASKS 32        /* cover windows' masks known for the home's jobs */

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
static int next_unchecked(const struct plan *p);
static atomic_int g_news;        /* the thread put something in the ring */

static struct { int slot; } g_req[REQ_MAX];
static int g_nreq;

/* Jobs: found by the thread, sent by the UI. */
static struct want { int gen, item; long old_bytes; } g_want[WANT_MAX];
static int g_nwant;
static struct { int id, gen, item; long old_bytes; uint64_t t0; int home; } g_out = { -1, 0, 0, 0, 0, 0 };
static int g_next_id = 1;

/* usage.txt, in memory: under g_lock. */
static struct { char folder[64]; long long bytes; } g_usage[USAGE_MAX];
static int g_nusage, g_usage_loaded, g_usage_dirty, g_usage_scan;
static uint64_t g_usage_written;
static char g_forget[8][PP_MEDIA_PATH]; /* Files' changes waiting for the thread */
static int g_nforget;

/* The home's carts (pp_covers_home_ask): reads asked and jobs found, each by prio (lowest first), the results; under
 * g_lock. */
static struct home_ask { struct pp_covers_home h; int prio; } g_home[HOME_MAX];
static int g_nhome;
static struct home_want { struct pp_covers_home h; int prio; long old_bytes; char folder[96]; } g_hwant[HOME_MAX];
static int g_nhwant;
static struct home_want g_hout;  /* the home's job under way (g_out.home) */
static struct home_done { struct pp_covers_home_done d; struct pp_cover c; char key[PP_MEDIA_PATH]; } g_home_done[HOME_DONE_MAX];
static int g_nhome_done;
static int g_home_running;       /* the thread is on one */
static uint32_t g_home_running_tag;
static int g_home_running_dropped; /* the read under way is for a cart no longer on screen (pp_covers_home_keep) */
static int g_home_fails, g_home_stop; /* UI: the home's failed jobs in a row; FAILS_STOP reached (until a list is left) */
static unsigned g_home_jobs;     /* UI, test boots: the home's jobs done */
static int g_home_waiting;       /* the boot's read-ahead waits for them (readahead.h) */
static pthread_cond_t g_home_cond = PTHREAD_COND_INITIALIZER;
static size_t g_home_bytes;      /* UI: the home's carts held (pp_covers_home_bytes) */
static void (*g_home_busy_hook)(int busy); /* pp_covers_home_hook */

/* Masks of cover windows for the home's jobs (pp_covers_mask_add), written once each on tmpfs; under g_lock. */
enum { M_FREE, M_WAIT, M_DONE, M_FAILED };
static struct mask_ent { uint32_t hash; int w, h, state; uint8_t *alpha; uint64_t added; } g_masks[MASKS];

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

/* A mask's file on tmpfs, named by its hash. */
static void mask_file(uint32_t hash, char *out, size_t len)
{
	snprintf(out, len, "%s/pp-cover-mask-%08x", pp_env("PAPERPLANE_RUN", "/run/paperplane"), (unsigned)hash);
}

void pp_covers_plan_mask(const uint8_t *alpha, int w, int h)
{
	struct plan *p = g_building;
	if (!p || !p->spec.mask_hash || w != p->spec.win_w || h != p->spec.win_h) return;
	p->mask = malloc((size_t)w * (size_t)h);
	if (p->mask) memcpy(p->mask, alpha, (size_t)w * (size_t)h);
	mask_file(p->spec.mask_hash, p->mask_path, sizeof p->mask_path);
}

/* A mask (w x h alpha bytes) as a PPMASK1 file at path (thread). 0 written, -1 not. */
static int write_mask_file(const char *path, const uint8_t *alpha, int w, int h)
{
	char tmp[PP_MEDIA_PATH + 8];
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	FILE *f = fopen(tmp, "wb");
	if (!f) return -1;
	uint8_t head[PPC_MASK_HEAD];
	memcpy(head, PPC_MASK_MAGIC, 8);
	for (int i = 0; i < 4; i++) {
		head[8 + i] = (uint8_t)((unsigned)w >> (8 * i));
		head[12 + i] = (uint8_t)((unsigned)h >> (8 * i));
	}
	int ok = fwrite(head, 1, sizeof head, f) == sizeof head && fwrite(alpha, 1, (size_t)w * (size_t)h, f) == (size_t)w * (size_t)h;
	ok = !fclose(f) && ok;
	if (!ok || rename(tmp, path)) {
		unlink(tmp);
		return -1;
	}
	return 0;
}

/* The plan's mask as a PPMASK1 file on tmpfs (thread; once a plan). 0 written, -1 not. */
static int write_mask(struct plan *p) { return write_mask_file(p->mask_path, p->mask, p->spec.win_w, p->spec.win_h); }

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
	g_home_fails = 0; /* the home's jobs may run again (FAILS_STOP) */
	g_home_stop = 0;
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

int pp_covers_key(const char *sys, const struct pp_cover_spec *spec, const char *rel, char *out, size_t len)
{
	char folder[96], root[PP_MEDIA_PATH], below[PP_MEDIA_PATH];
	if (shf_cache_folder(spec->fit, spec->anchor, spec->win_w, spec->win_h, spec->max_aspect, spec->mask_hash, spec->radius,
	                     spec->alpha, spec->source, folder, sizeof folder) ||
	    pp_covers_rel(folder, sys, rel, below, sizeof below))
		return -1;
	int k = snprintf(out, len, "%s/%s", cache_root(root, sizeof root), below);
	return k > 0 && (size_t)k < len ? 0 : -1;
}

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
	size_t held = g_home_bytes, used = 0;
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

/* The same for a home job's cover (key): a slot the Shelf asked for meanwhile is read again, or has none. */
static void ring_invalidate_key(const char *key, int none)
{
	const uint32_t hash = key_hash(key);
	for (int k = 0; k < PP_COVERS_RING; k++) {
		struct ring *r = &g_ring[k];
		if (r->hash != hash || atomic_load(&r->state) != R_MISSING || strcmp(r->key, key)) continue;
		if (none) atomic_store(&r->state, R_NONE);
		else ring_free(r);
	}
}

static void home_done_free(struct home_done *h)
{
	pp_img_free(&h->d.small);
	pp_img_free(&h->d.big);
	pp_img_free(&h->c.sel);
	pp_img_free(&h->c.side);
}

/* A home result with no pictures yet. */
static void home_done_init(struct home_done *h, uint32_t tag, const char *key, int result)
{
	memset(h, 0, sizeof *h);
	h->d.tag = tag;
	h->d.key_hash = key_hash(key);
	h->d.result = result;
	snprintf(h->key, sizeof h->key, "%s", key);
}

/* A home result for the UI (under g_lock). */
static void home_post(uint32_t tag, const char *key, int result)
{
	if (g_nhome_done < HOME_DONE_MAX) home_done_init(&g_home_done[g_nhome_done++], tag, key, result);
}

/* A home job's result (UI thread): made (the cart asks again and reads it), none or failed (the plain icon). */
static void home_job_done(int result, unsigned ms, unsigned long bytes)
{
	const struct home_want w = g_hout;
	g_out.id = -1;
	g_out.home = 0;
	if (result != PP_COVER_JOB_LOST) g_home_jobs++;
	if (pp_testlog || result == PP_COVER_JOB_FAIL)
		pp_log_event("cover_cache", "result=%s ms=%u bytes=%lu home=1 n=%u path=%s",
		             result == PP_COVER_JOB_OK ? "ok" : result == PP_COVER_JOB_NONE ? "none" : result == PP_COVER_JOB_FAIL ? "fail" : "lost",
		             ms, bytes, g_home_jobs, w.h.key);
	pthread_mutex_lock(&g_lock);
	if (result == PP_COVER_JOB_LOST) { /* asked again later, unless its cart has gone or been asked again */
		int again = g_nhwant < HOME_MAX;
		for (int i = 0; i < g_nhwant && again; i++) again = g_hwant[i].h.tag != w.h.tag;
		if (again) {
			memmove(g_hwant + 1, g_hwant, (size_t)g_nhwant * sizeof *g_hwant);
			g_hwant[0] = w;
			g_nhwant++;
		}
		pthread_mutex_unlock(&g_lock);
		return;
	}
	if (result == PP_COVER_JOB_FAIL) {
		home_post(w.h.tag, w.h.key, PP_HOME_PLAIN);
		pthread_mutex_unlock(&g_lock);
		ring_invalidate_key(w.h.key, 1);
		if (++g_home_fails >= FAILS_STOP && !g_home_stop) {
			g_home_stop = 1;
			pp_log_event("cover_cache_stop", "fails=%d home=1", g_home_fails);
		}
		atomic_store(&g_news, 1);
		return;
	}
	g_home_fails = 0;
	usage_add(w.folder, (long long)bytes - w.old_bytes);
	home_post(w.h.tag, w.h.key, result == PP_COVER_JOB_OK ? PP_HOME_MADE : PP_HOME_PLAIN);
	pthread_cond_signal(&g_cond);
	pthread_mutex_unlock(&g_lock);
	ring_invalidate_key(w.h.key, result == PP_COVER_JOB_NONE);
	atomic_store(&g_news, 1);
}

static void cover_done(int id, int result, unsigned ms, unsigned long bytes)
{
	if (id != g_out.id) return;
	if (g_out.home) {
		home_job_done(result, ms, bytes);
		return;
	}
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

/* The open folder's next job to the helper: 1 when the folder still has work of its own (a job sent or waiting, or
 * its items not all looked at), so the home's jobs wait; 0 when it has none now. */
static int plan_job(struct plan *p)
{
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
	const int filling = best < 0 && next_unchecked(p) >= 0;
	pthread_mutex_unlock(&g_lock);
	if (best < 0) return filling;
	if (p->failed[w.item] || !p->pic[w.item]) return 1;
	char dst[PP_MEDIA_PATH];
	if (item_path(p, w.item, dst, sizeof dst)) return 1;
	const struct pp_cover_spec *s = &p->spec;
	const int id = g_next_id++;
	if (s->mask_hash && atomic_load(&p->mask_ready) == 2) return 0; /* no mask file: no covers this time */
	if (s->mask_hash && !atomic_load(&p->mask_ready)) { /* its mask file not written yet: asked again later */
		pthread_mutex_lock(&g_lock);
		if (g_nwant < WANT_MAX) g_want[g_nwant++] = w;
		pthread_mutex_unlock(&g_lock);
		return 1;
	}
	if (pp_media_cover_ask(id, s->win_w, s->win_h, shf_words_fit[item_fit(p, w.item)], shf_words_anchor[item_anchor(p, w.item)],
	                       s->alpha || p->lab[w.item], s->radius, p->pool + p->pic[w.item] - 1, dst,
	                       s->mask_hash ? p->mask_path : NULL) == 0) {
		g_out.id = id;
		g_out.gen = w.gen;
		g_out.item = w.item;
		g_out.old_bytes = w.old_bytes;
		g_out.t0 = now_ms();
		g_out.home = 0;
	} else {
		pthread_mutex_lock(&g_lock); /* not now: kept */
		if (g_nwant < WANT_MAX) g_want[g_nwant++] = w;
		pthread_mutex_unlock(&g_lock);
	}
	return 1;
}

static int mask_state(uint32_t hash)
{
	for (int i = 0; i < MASKS; i++)
		if (g_masks[i].state != M_FREE && g_masks[i].hash == hash) return g_masks[i].state;
	return M_FREE;
}

/* The home's next job to the helper: the first cart's (selected first). A cart of the open folder's system is that
 * folder's to make (its job goes; the cart reads it again after the visit). */
static void home_job(const struct plan *p)
{
	pthread_mutex_lock(&g_lock);
	if (g_home_stop || held()) { /* no jobs now: the carts waiting for one keep their plain icons */
		for (int i = 0; i < g_nhwant; i++) home_post(g_hwant[i].h.tag, g_hwant[i].h.key, PP_HOME_PLAIN);
		if (g_nhwant) atomic_store(&g_news, 1);
		g_nhwant = 0;
		pthread_mutex_unlock(&g_lock);
		return;
	}
	if (!g_nhwant) {
		pthread_mutex_unlock(&g_lock);
		return;
	}
	struct home_want w = g_hwant[0];
	const int mask = w.h.spec.mask_hash ? mask_state(w.h.spec.mask_hash) : M_DONE;
	if (mask == M_WAIT) { /* its mask file not written yet */
		pthread_mutex_unlock(&g_lock);
		return;
	}
	memmove(g_hwant, g_hwant + 1, (size_t)--g_nhwant * sizeof *g_hwant);
	if ((p && !strcmp(p->sys, w.h.sys) && !strcmp(p->folder, w.folder)) || mask != M_DONE) {
		home_post(w.h.tag, w.h.key, PP_HOME_PLAIN);
		pthread_mutex_unlock(&g_lock);
		atomic_store(&g_news, 1);
		return;
	}
	const struct pp_cover_spec *s = &w.h.spec;
	char mpath[PP_MEDIA_PATH];
	if (s->mask_hash) mask_file(s->mask_hash, mpath, sizeof mpath);
	const int id = g_next_id++;
	g_hout = w;
	if (pp_media_cover_ask(id, s->win_w, s->win_h, shf_words_fit[w.h.fit], shf_words_anchor[w.h.anchor], s->alpha || w.h.lab,
	                       s->radius, w.h.src, w.h.key, s->mask_hash ? mpath : NULL) == 0) {
		g_out.id = id;
		g_out.home = 1;
		g_out.t0 = now_ms();
	} else if (g_nhwant < HOME_MAX) { /* not now: kept, first */
		memmove(g_hwant + 1, g_hwant, (size_t)g_nhwant * sizeof *g_hwant);
		g_hwant[0] = w;
		g_nhwant++;
	}
	pthread_mutex_unlock(&g_lock);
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
	if (atomic_load(&g_paused) || g_out.id >= 0 || pp_media_cover_busy() || pp_media_cover_paused()) return news;
	if (!held() && p && !g_stop_jobs && plan_job(p)) return news; /* the open folder's own jobs first (held: host tests) */
	home_job(p);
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
	if (g_out.id >= 0 && !g_out.home && g_out.gen == gen && g_out.item == item) return;
	if (g_out.id >= 0 && g_out.home && g_plan && g_plan->gen == gen) { /* the home's job under way makes it */
		char path[PP_MEDIA_PATH];
		if (!item_path(g_plan, item, path, sizeof path) && !strcmp(path, g_hout.h.key)) return;
	}
	if (g_nwant < WANT_MAX) g_want[g_nwant++] = (struct want){ gen, item, old };
}

/* One .ppc read and decoded into c (its selected and side size, fit and anchor): R_READY, R_NONE (the source has no
 * picture to show) or R_MISSING (none, stale or not readable: a job's business). *size: the file's bytes (-1 none). */
static int read_cover(const char *key, const char *src, const struct pp_cover_spec *s, int lab, int fit, int anchor,
                      struct pp_cover *c, long *size)
{
#ifdef PP_HOST
	if (getenv("PP_FAKE_COVER_READ_MS")) usleep((useconds_t)atoi(getenv("PP_FAKE_COVER_READ_MS")) * 1000); /* a slow card */
#endif
	uint8_t *b = read_ppc(key, size);
	struct ppc_head h;
	int state = R_MISSING;
	if (b && !ppc_head_read(b, (uint64_t)*size, &h) && stamp_ok(&h, src)) {
		if (h.flags & PPC_NONE) {
			state = R_NONE;
		} else if (!pp_img_from(&c->sel, b + PPC_HEAD, (size_t)*size - PPC_HEAD) &&
		           (c->sel.opaque || s->mask_hash || s->alpha || lab)) {
			int dh = s->side_h, dw = s->side_w;
			c->fit = fit;
			c->anchor = anchor;
			if (fit == SHF_FIT_NATURAL) { /* its own shape, scaled as the window's height (a wide one is shorter) */
				dh = (int)(((int64_t)c->sel.h * s->side_h * 2 + s->win_h) / (2 * s->win_h));
				dw = (int)(((int64_t)c->sel.w * s->side_h * 2 + s->win_h) / (2 * s->win_h));
			} else if (fit == SHF_FIT_FIT || fit == SHF_FIT_CONTAIN) { /* the fitted picture at the side scale */
				dw = (int)(((int64_t)c->sel.w * s->side_w * 2 + s->win_w) / (2 * s->win_w));
				dh = (int)(((int64_t)c->sel.h * s->side_h * 2 + s->win_h) / (2 * s->win_h));
			}
			if (dw < 1) dw = 1;
			if (dh < 1) dh = 1;
			if (!pp_covers_shrink(&c->sel, dw, dh, &c->side) && pp_img_core(&c->sel) == 0 && pp_img_core(&c->side) == 0) {
				state = R_READY;
				c->state = PP_COVER_READY;
				c->ready_ms = now_ms();
			} else {
				pp_img_free(&c->sel);
				pp_img_free(&c->side);
			}
		} else {
			pp_img_free(&c->sel);
		}
	}
	free(b);
	return state;
}

/* One read for the ring (slot: LOADING, the thread's until its state changes). */
static void do_read(struct ring *r, const struct plan *p)
{
	uint64_t t0 = now_ms();
	long size;
	const char *src = p && p->gen == r->gen && r->item < p->n && p->pic[r->item] ? p->pool + p->pic[r->item] - 1 : NULL;
	int state = R_MISSING;
	if (p && r->item < p->n)
		state = read_cover(r->key, src, &p->spec, p->lab[r->item], item_fit(p, r->item), item_anchor(p, r->item), &r->c, &size);
	else
		size = -1;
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

/* Files' change below Roms: rel is "<folder>/<path>". The game's .ppc (for a picture in boxart/, .media/, labels/ or
 * screenshots/, its game's), or a folder's, in every size folder. */
static void forget_now(const char *rel)
{
	char game[PP_MEDIA_PATH], root[PP_MEDIA_PATH], path[PP_MEDIA_PATH * 2];
	const size_t n = strcspn(rel, "/");
	const struct pp_system *of = pp_folder_system(rel, n);
	if (!of) return;
	snprintf(game, sizeof game, "%s/%s", of->key, pp_folder_ours(of, rel, n) ? rel + n + (rel[n] == '/') : rel);
	char *media = strstr(game, "/boxart/");
	if (!media) media = strstr(game, "/.media/");
	if (!media) media = strstr(game, "/labels/");
	if (!media) media = strstr(game, "/screenshots/");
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
static void touch_sys(const char *folder, const char *sys, int any)
{
	char root[PP_MEDIA_PATH], path[PP_MEDIA_PATH * 2];
	snprintf(path, sizeof path, "%s/%s/%s/opened", cache_root(root, sizeof root), folder, sys);
	int fd = open(path, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
	if (fd < 0 && errno == ENOENT) {
		if (!any) return;
		make_parents(path);
		fd = open(path, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
	}
	if (fd < 0) return;
	futimens(fd, NULL);
	close(fd);
}

static void touch_opened(const struct plan *p)
{
	int any = 0;
	for (int i = 0; i < p->n && !any; i++) any = p->pic[i] != 0;
	touch_sys(p->folder, p->sys, any);
}

/* ---- the home's carts (pp_covers_home_ask) ---- */

/* The boot's read-ahead waits while home carts are asked for or under way (thread or UI, under g_lock). */
static void home_readahead(void)
{
	const int want = g_nhome > 0 || g_home_running;
	if (want == g_home_waiting) return;
	g_home_waiting = want;
	if (g_home_busy_hook) g_home_busy_hook(want);
}

/* The home's reads and jobs in prio order (under g_lock). */
static void home_sort(void)
{
	for (int i = 1; i < g_nhome; i++)
		for (int j = i; j > 0 && g_home[j - 1].prio > g_home[j].prio; j--) {
			struct home_ask t = g_home[j];
			g_home[j] = g_home[j - 1];
			g_home[j - 1] = t;
		}
	for (int i = 1; i < g_nhwant; i++)
		for (int j = i; j > 0 && g_hwant[j - 1].prio > g_hwant[j].prio; j--) {
			struct home_want t = g_hwant[j];
			g_hwant[j] = g_hwant[j - 1];
			g_hwant[j - 1] = t;
		}
}

/* One home cart (thread): its .ppc read as the Shelf reads it, then the cart made with it. *missing: the .ppc is
 * missing or stale (a job's business). */
static void do_home(const struct pp_covers_home *h, struct home_done *out, int *missing, long *size)
{
	uint64_t t0 = now_ms();
	*size = -1;
	home_done_init(out, h->tag, h->key, PP_HOME_PLAIN);
	const int state = h->src[0] ? read_cover(h->key, h->src, &h->spec, h->lab, h->fit, h->anchor, &out->c, size) : R_NONE;
	*missing = state == R_MISSING;
	if ((state == R_READY || !h->src[0]) &&
	    hl_compose(&h->parts, h->src[0] ? &out->c.sel : NULL, out->c.fit, out->c.anchor, &out->d.small, &out->d.big) == 0)
		out->d.result = PP_HOME_LABEL;
	out->d.read_ms = now_ms() - t0;
	if (pp_testlog && h->src[0])
		pp_log_event("cover_read", "ok=%d state=%s bytes=%ld ms=%llu home=1 path=%s", state == R_READY,
		             state == R_READY ? "ready" : state == R_NONE ? "none" : "missing", *size, (unsigned long long)out->d.read_ms, h->key);
}

/* A home cart's cover to make (thread, under g_lock): its job waits with the cart's prio; a job waiting for the same
 * cart is replaced. Its size folder into folder ("" when none waits: no room). */
static void home_want(const struct pp_covers_home *h, int prio, long old, char *folder, size_t len)
{
	int at = -1;
	for (int i = 0; i < g_nhwant && at < 0; i++)
		if (g_hwant[i].h.tag == h->tag) at = i;
	if (at < 0 && g_nhwant == HOME_MAX) return;
	if (at < 0) at = g_nhwant++;
	struct home_want *w = &g_hwant[at];
	w->h = *h;
	memset(&w->h.parts, 0, sizeof w->h.parts); /* a job needs none of the cart's pictures */
	w->prio = prio;
	w->old_bytes = old > 0 ? old : 0;
	const struct pp_cover_spec *s = &h->spec;
	if (shf_cache_folder(s->fit, s->anchor, s->win_w, s->win_h, s->max_aspect, s->mask_hash, s->radius, s->alpha, s->source,
	                     w->folder, sizeof w->folder))
		w->folder[0] = 0;
	snprintf(folder, len, "%s", w->folder);
	home_sort();
}

int pp_covers_home_ask(const struct pp_covers_home *h, int prio)
{
	pthread_mutex_lock(&g_lock);
	int at = -1;
	for (int i = 0; i < g_nhome && at < 0; i++)
		if (g_home[i].h.tag == h->tag) at = i;
	if (at < 0 && g_nhome == HOME_MAX) {
		pthread_mutex_unlock(&g_lock);
		return -1;
	}
	if (at < 0) at = g_nhome++;
	g_home[at].h = *h;
	g_home[at].prio = prio;
	for (int i = 0; i < g_nhwant; i++) /* its job, if one waits: the read finds what is wanted now */
		if (g_hwant[i].h.tag == h->tag) {
			memmove(g_hwant + i, g_hwant + i + 1, (size_t)(g_nhwant - 1 - i) * sizeof *g_hwant);
			g_nhwant--;
			break;
		}
	if (g_home_running && g_home_running_tag == h->tag) g_home_running_dropped = 1; /* the read under way is the old ask's */
	home_sort();
	home_readahead();
	pthread_cond_signal(&g_cond);
	pthread_mutex_unlock(&g_lock);
	start_thread();
	return 0;
}

/* Index of tag in tags, -1 none. */
static int tag_at(const uint32_t *tags, int n, uint32_t tag)
{
	for (int j = 0; j < n; j++)
		if (tags[j] == tag) return j;
	return -1;
}

void pp_covers_home_keep(const uint32_t *tags, int n)
{
	pthread_mutex_lock(&g_lock);
	int k = 0;
	for (int i = 0; i < g_nhome; i++) {
		const int at = tag_at(tags, n, g_home[i].h.tag);
		if (at < 0) continue;
		g_home[i].prio = at;
		g_home[k++] = g_home[i];
	}
	g_nhome = k;
	k = 0;
	for (int i = 0; i < g_nhwant; i++) {
		const int at = tag_at(tags, n, g_hwant[i].h.tag);
		if (at < 0) continue;
		g_hwant[i].prio = at;
		g_hwant[k++] = g_hwant[i];
	}
	g_nhwant = k;
	if (g_home_running && tag_at(tags, n, g_home_running_tag) < 0) g_home_running_dropped = 1;
	home_sort();
	home_readahead();
	pthread_mutex_unlock(&g_lock);
}

uint32_t pp_covers_key_hash(const char *key) { return key_hash(key); }

int pp_covers_mask_known(uint32_t hash)
{
	pthread_mutex_lock(&g_lock);
	const int known = mask_state(hash) != M_FREE;
	pthread_mutex_unlock(&g_lock);
	return known;
}

void pp_covers_mask_add(uint32_t hash, const uint8_t *alpha, int w, int h)
{
	if (!hash || !alpha || w <= 0 || h <= 0) return;
	pthread_mutex_lock(&g_lock);
	struct mask_ent *m = NULL;
	for (int i = 0; i < MASKS && mask_state(hash) == M_FREE; i++) { /* a free one, else the oldest written */
		struct mask_ent *t = &g_masks[i];
		if (t->state == M_FREE) {
			m = t;
			break;
		}
		if (t->state != M_WAIT && (!m || t->added < m->added)) m = t;
	}
	uint8_t *copy = m ? malloc((size_t)w * (size_t)h) : NULL;
	if (copy) {
		memcpy(copy, alpha, (size_t)w * (size_t)h);
		free(m->alpha);
		*m = (struct mask_ent){ hash, w, h, M_WAIT, copy, now_ms() };
		pthread_cond_signal(&g_cond);
	}
	pthread_mutex_unlock(&g_lock);
	if (copy) start_thread();
}

/* A cover read for the home into the ring as the Shelf's (UI): in before any folder shows it, so drawn whole. */
static void home_to_ring(struct home_done *h)
{
	const uint32_t hash = key_hash(h->key);
	for (int k = 0; k < PP_COVERS_RING; k++)
		if (g_ring[k].hash == hash && atomic_load(&g_ring[k].state) != R_FREE && !strcmp(g_ring[k].key, h->key)) return;
	struct ring *r = ring_take();
	if (!r) return;
	snprintf(r->key, sizeof r->key, "%s", h->key);
	r->hash = hash;
	r->gen = -1;
	r->item = -1;
	r->c = h->c;
	r->c.ready_ms = 0;
	memset(&h->c, 0, sizeof h->c);
	r->used = 0;
	r->shown = 0;
	r->pin = 0;
	atomic_store_explicit(&r->state, R_READY, memory_order_release);
}

int pp_covers_home_take(struct pp_covers_home_done *out)
{
	pthread_mutex_lock(&g_lock);
	if (!g_nhome_done) {
		pthread_mutex_unlock(&g_lock);
		return 0;
	}
	struct home_done h = g_home_done[0];
	memmove(g_home_done, g_home_done + 1, (size_t)--g_nhome_done * sizeof *g_home_done);
	pthread_mutex_unlock(&g_lock);
	if (h.c.state == PP_COVER_READY) home_to_ring(&h);
	pp_img_free(&h.c.sel);
	pp_img_free(&h.c.side);
	*out = h.d;
	return 1;
}

void pp_covers_home_cancel(void)
{
	pthread_mutex_lock(&g_lock);
	g_nhome = 0;
	g_nhwant = 0;
	while (g_home_running) pthread_cond_wait(&g_home_cond, &g_lock);
	for (int i = 0; i < g_nhome_done; i++) home_done_free(&g_home_done[i]);
	g_nhome_done = 0;
	home_readahead();
	pthread_mutex_unlock(&g_lock);
}

int pp_covers_home_busy(void)
{
	pthread_mutex_lock(&g_lock);
	const int jobs = g_nhwant || (g_out.id >= 0 && g_out.home); /* to make, or under way */
	const int busy = g_nhome || g_home_running || g_nhome_done || jobs;
	pthread_mutex_unlock(&g_lock);
	return busy;
}

#ifdef PP_HOST
void pp_covers_home_state(char *buf, size_t len)
{
	pthread_mutex_lock(&g_lock);
	snprintf(buf, len, "want=%d out=%d home=%d nhome=%d running=%d done=%d stop=%d held=%d paused=%d helper_busy=%d helper_paused=%d",
	         g_nhwant, g_out.id, g_out.home, g_nhome, g_home_running, g_nhome_done, g_home_stop, held(),
	         atomic_load(&g_paused), pp_media_cover_busy(), pp_media_cover_paused());
	pthread_mutex_unlock(&g_lock);
}
#endif

void pp_covers_home_bytes(size_t bytes) { g_home_bytes = bytes; }

void pp_covers_home_hook(void (*busy)(int busy)) { g_home_busy_hook = busy; }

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
		if (!idle && g_nhome && g_nhome_done < HOME_DONE_MAX) { /* the home's carts: after the Shelf's reads */
			static struct home_ask h;
			static struct home_done done;
			h = g_home[0];
			memmove(g_home, g_home + 1, (size_t)--g_nhome * sizeof *g_home);
			g_home_running = 1;
			g_home_running_tag = h.h.tag;
			g_home_running_dropped = 0;
			pthread_mutex_unlock(&g_lock);
			int missing;
			long size;
			do_home(&h.h, &done, &missing, &size);
			pthread_mutex_lock(&g_lock);
			g_home_running = 0;
			/* A read for a cart that has left the screen or been asked again since: its result goes. */
			const int dropped = g_home_running_dropped, job = !dropped && missing && h.h.src[0];
			char folder[96] = "";
			if (job) home_want(&h.h, h.prio, size, folder, sizeof folder); /* made by a job, then read again */
			else if (!dropped) g_home_done[g_nhome_done++] = done;
			home_readahead();
			if (dropped) home_done_free(&done);
			if (job && folder[0]) { /* its system's time in the cache (the size limit's order), as a folder shown */
				pthread_mutex_unlock(&g_lock);
				touch_sys(folder, h.h.sys, 1);
				pthread_mutex_lock(&g_lock);
			}
			pthread_cond_broadcast(&g_home_cond);
			atomic_store(&g_news, 1);
			pthread_mutex_unlock(&g_lock);
			pp_worker_wake_ui();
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
		struct mask_ent *m = NULL;
		for (int i = 0; i < MASKS && !idle && !m; i++)
			if (g_masks[i].state == M_WAIT) m = &g_masks[i];
		if (m) { /* a home job's mask (pp_covers_mask_add): its slot is the thread's while it waits */
			char path[PP_MEDIA_PATH];
			mask_file(m->hash, path, sizeof path);
			pthread_mutex_unlock(&g_lock);
			const int ok = write_mask_file(path, m->alpha, m->w, m->h) == 0;
			pthread_mutex_lock(&g_lock);
			m->state = ok ? M_DONE : M_FAILED;
			free(m->alpha);
			m->alpha = NULL;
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

int pp_covers_in_since(uint64_t t)
{
	for (int k = 0; k < PP_COVERS_RING; k++)
		if (atomic_load_explicit(&g_ring[k].state, memory_order_acquire) == R_READY && g_ring[k].c.ready_ms > t) return 1;
	return 0;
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
