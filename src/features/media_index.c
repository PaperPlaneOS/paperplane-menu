/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: which game in a folder has box art, a clip, a label scan or a screenshot. */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "media_index.h"
#include "port_art.h"

#define MAX_MEDIA 200000u

struct cand {
	const char *base; /* in names, the file name cut at its last dot */
	size_t base_len;
	uint32_t rel;     /* offset in pool of "boxart/x.png" */
	int rank;         /* lower wins */
	unsigned src;     /* the folder it is in */
};

struct where {
	unsigned dir;
	const char *folder;
	const char *const exts[4];
	int kind; /* 0 picture, 1 clip, 2 label, 3 screenshot */
};

/* The order is the rule in media_index.h. rank = position here * 4 + the extension's place. */
static const struct where g_where[] = {
	{ MD_BOXART, "boxart", { "png", "jpg", "jpeg", NULL }, 0 },
	{ MD_MEDIA, ".media", { "png", NULL }, 0 },
	{ MD_VIDEO, "video", { "mp4", NULL }, 1 },
	{ MD_VIDEOS, ".videos", { "mp4", NULL }, 1 },
	{ MD_LABELS, "labels", { "png", "jpg", "jpeg", NULL }, 2 },
	{ MD_SHOTS, "screenshots", { "png", "jpg", "jpeg", NULL }, 3 },
};
#define KINDS 4

struct buf {
	char *p;
	size_t used, cap;
};

/* a/c, or a alone when c is NULL. */
static long buf_add(struct buf *b, const char *a, const char *c)
{
	size_t la = strlen(a), lc = c ? strlen(c) : 0, need = la + (c ? 1 + lc : 0) + 1;
	if (b->used + need > b->cap) {
		size_t cap = b->cap ? b->cap : 4096;
		while (b->used + need > cap) cap *= 2;
		char *n = realloc(b->p, cap);
		if (!n) return -1;
		b->p = n;
		b->cap = cap;
	}
	long at = (long)b->used;
	memcpy(b->p + b->used, a, la);
	if (c) {
		b->p[b->used + la] = '/';
		memcpy(b->p + b->used + la + 1, c, lc + 1);
	} else {
		b->p[b->used + la] = 0;
	}
	b->used += need;
	return at;
}

/* port_art.h's pictures, into the pool and the art column. */
struct port_found {
	struct buf *pool;
	struct pp_media_index *ix;
};

static int port_found(void *ctx, size_t item, const char *rel)
{
	struct port_found *pf = ctx;
	long at = buf_add(pf->pool, rel, NULL);
	if (at < 0) return -1;
	pf->ix->art[item] = (uint32_t)at + 1;
	pf->ix->n_art++;
	return 0;
}

/* Case-insensitive, then rank: equal names sort together, the winner first. */
static int key_cmp(const char *a, size_t la, const char *b, size_t lb)
{
	size_t n = la < lb ? la : lb;
	int r = strncasecmp(a, b, n);
	if (r) return r;
	return la < lb ? -1 : la > lb ? 1 : 0;
}

static int cand_cmp(const void *pa, const void *pb)
{
	const struct cand *a = pa, *b = pb;
	int r = key_cmp(a->base, a->base_len, b->base, b->base_len);
	if (!r) r = (int)a->src - (int)b->src;
	return r ? r : a->rank - b->rank;
}

struct list {
	struct cand *c;
	size_t n, cap;
};

static int add_cand(struct list *l, struct cand c)
{
	if (l->n == l->cap) {
		size_t cap = l->cap ? l->cap * 2 : 256;
		struct cand *n = realloc(l->c, cap * sizeof *n);
		if (!n) return -1;
		l->c = n;
		l->cap = cap;
	}
	l->c[l->n++] = c;
	return 0;
}

static int find_cmp(const struct cand *c, const char *key, size_t len, unsigned src)
{
	const int r = key_cmp(c->base, c->base_len, key, len);
	return r ? r : (int)c->src - (int)src;
}

/* The lowest-ranked candidate of that folder whose name is key, or NULL. */
static const struct cand *find(const struct list *l, const char *key, size_t len, unsigned src)
{
	size_t lo = 0, hi = l->n;
	while (lo < hi) {
		size_t mid = (lo + hi) / 2;
		if (find_cmp(&l->c[mid], key, len, src) < 0) lo = mid + 1;
		else hi = mid;
	}
	if (lo < l->n && !find_cmp(&l->c[lo], key, len, src)) return &l->c[lo];
	return NULL;
}

int pp_media_index_build(const char *const *dirs, int n, const struct pp_listing *l, struct pp_media_index *out)
{
	struct buf pool = { NULL, 0, 0 };
	struct list lists[KINDS] = { { NULL, 0, 0 }, { NULL, 0, 0 }, { NULL, 0, 0 }, { NULL, 0, 0 } };
	memset(out, 0, sizeof *out);
	out->count = l->count;
	out->art = calloc(l->count ? l->count : 1, sizeof *out->art);
	out->video = calloc(l->count ? l->count : 1, sizeof *out->video);
	out->label = calloc(l->count ? l->count : 1, sizeof *out->label);
	out->shot = calloc(l->count ? l->count : 1, sizeof *out->shot);
	if (!out->art || !out->video || !out->label || !out->shot) goto oom;

	/* Names first, so that the pool does not move once the candidates point into it. */
	struct { long rel; int kind, rank; unsigned src; } *seen = NULL;
	size_t n_seen = 0, cap_seen = 0;
	const size_t wheres = sizeof g_where / sizeof g_where[0];
	for (size_t k = 0; k < wheres * (size_t)n; k++) {
		const size_t w = k % wheres, src = k / wheres;
		if (!(l->src_media[src] & g_where[w].dir)) continue;
		char path[4096];
		if (snprintf(path, sizeof path, "%s/%s", dirs[src], g_where[w].folder) >= (int)sizeof path) continue;
		DIR *d = opendir(path);
		if (!d) continue;
		struct dirent *e;
		while ((e = readdir(d)) && n_seen < MAX_MEDIA) {
			if (e->d_name[0] == '.' || e->d_type == DT_DIR) continue; /* macOS "._x" too */
			const char *dot = strrchr(e->d_name, '.');
			if (!dot || dot == e->d_name) continue;
			int ext_rank = -1;
			for (int x = 0; g_where[w].exts[x]; x++)
				if (!strcasecmp(dot + 1, g_where[w].exts[x])) ext_rank = x;
			if (ext_rank < 0) continue;
			long at = buf_add(&pool, g_where[w].folder, e->d_name);
			if (at < 0) { closedir(d); free(seen); goto oom; }
			if (n_seen == cap_seen) {
				cap_seen = cap_seen ? cap_seen * 2 : 256;
				void *more = realloc(seen, cap_seen * sizeof *seen);
				if (!more) { closedir(d); free(seen); goto oom; }
				seen = more;
			}
			seen[n_seen].rel = at;
			seen[n_seen].kind = g_where[w].kind;
			seen[n_seen].rank = (int)w * 4 + ext_rank;
			seen[n_seen].src = (unsigned)src;
			n_seen++;
		}
		closedir(d);
	}
	for (size_t i = 0; i < n_seen; i++) {
		const char *rel = pool.p + seen[i].rel;
		const char *name = strchr(rel, '/') + 1;
		const char *dot = strrchr(name, '.');
		struct cand c = { name, (size_t)(dot - name), (uint32_t)seen[i].rel, seen[i].rank, seen[i].src };
		if (add_cand(&lists[seen[i].kind], c) < 0) { free(seen); goto oom; }
	}
	free(seen);
	for (int k = 0; k < KINDS; k++) if (lists[k].n) qsort(lists[k].c, lists[k].n, sizeof *lists[k].c, cand_cmp);

	for (size_t i = 0; i < l->count; i++) {
		const struct pp_item *it = &l->items[i];
		if (it->is_dir) continue;
		const char *name = l->pool + it->off;
		const struct cand *a = find(&lists[0], name, it->stem, it->src);
		const struct cand *v = find(&lists[1], name, it->stem, it->src);
		const struct cand *b = find(&lists[2], name, it->stem, it->src);
		const struct cand *sh = find(&lists[3], name, it->stem, it->src);
		if (a) { out->art[i] = a->rel + 1; out->n_art++; }
		if (v) { out->video[i] = v->rel + 1; out->n_video++; }
		if (b) { out->label[i] = b->rel + 1; out->n_label++; }
		if (sh) { out->shot[i] = sh->rel + 1; out->n_shot++; }
	}
	for (int k = 0; k < KINDS; k++) {
		free(lists[k].c);
		lists[k].c = NULL;
	}
	/* Ports: the scripts without a picture of the user's get their port's own (port_art.h). The candidates above
	 * point into the pool, so this comes after them: the pool may move now. */
	if (l->media_dirs & MD_PORT_DIRS) {
		struct port_found pf = { &pool, out };
		if (pp_port_art_find(dirs[0], l, out->art, port_found, &pf) < 0) goto oom;
	}
	out->pool = pool.p;
	return 0;
oom:
	for (int k = 0; k < KINDS; k++) free(lists[k].c);
	free(pool.p);
	free(out->art);
	free(out->video);
	free(out->label);
	free(out->shot);
	memset(out, 0, sizeof *out);
	return -1;
}

void pp_media_index_free(struct pp_media_index *ix)
{
	free(ix->art);
	free(ix->video);
	free(ix->label);
	free(ix->shot);
	free(ix->pool);
	memset(ix, 0, sizeof *ix);
}

void pp_media_index_path(const struct pp_media_index *ix, const char *dir, uint32_t rel, char *out, size_t len)
{
	out[0] = 0;
	if (!rel) return;
	int n = snprintf(out, len, "%s/%s", dir, ix->pool + rel - 1);
	if (n < 0 || (size_t)n >= len) out[0] = 0;
}
