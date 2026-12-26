/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the names the game lists show (names.h). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "draw.h"
#include "folders.h"
#include "names.h"
#include "pp.h"
#include "systems.h"

/* ---- a listing's names ---- */

/* The listing's pool while names are added to it; l keeps its own until the end, so that a failure changes nothing. */
struct pool { char *p; size_t len, cap; };

/* Room for n bytes more: the pool may move. */
static int room(struct pool *b, size_t n)
{
	if (b->len + n <= b->cap) return 0;
	size_t cap = b->cap;
	while (b->len + n > cap) cap *= 2;
	if (cap > UINT32_MAX) return -1;
	char *p = realloc(b->p, cap);
	if (!p) return -1;
	b->p = p;
	b->cap = cap;
	return 0;
}

/* it's name: the a_len bytes at a in the pool, then those at b, if any, after a space or in brackets. */
static int set_title(struct pool *p, struct pp_item *it, uint32_t a, uint32_t a_len, uint32_t b, uint32_t b_len, int paren)
{
	const size_t max = (size_t)a_len + b_len + 4; /* " (", ")" and the end */
	if (room(p, max)) return -1;
	const char *open = !b_len ? "" : paren ? " (" : " ", *close = b_len && paren ? ")" : "";
	it->name = (uint32_t)p->len;
	it->shown = (uint32_t)snprintf(p->p + p->len, max, "%.*s%s%.*s%s", (int)a_len, p->p + a, open, (int)b_len, p->p + b, close);
	p->len += it->shown + 1;
	return 0;
}

/* Where a file's name (n bytes) has its tags, "(USA)", "[b1]": the first bracket after a space; n for none. */
static uint32_t tags_at(const char *s, uint32_t n)
{
	for (uint32_t i = 1; i < n; i++)
		if ((s[i] == '(' || s[i] == '[') && s[i - 1] == ' ') return i;
	return n;
}

static int same(const char *p, uint32_t a, uint32_t an, uint32_t b, uint32_t bn)
{
	return !ppi_cmp(p + a, an, p + b, bn);
}

#define GROUP_TAGS_MAX 64 /* games of one name compared with each other by their tags; more: the file names */

/* The games it[0..n), all shown as the same name, told apart (names.h). */
static int tell_apart(struct pool *p, struct pp_item *it, uint32_t n)
{
	int tags = n <= GROUP_TAGS_MAX;
	uint32_t al, bl;
	for (uint32_t i = 0; tags && i < n; i++) {
		const uint32_t a = pp_item_own_name(p->p, &it[i], &al), at = tags_at(p->p + a, al);
		for (uint32_t k = 0; tags && k < i; k++) {
			const uint32_t b = pp_item_own_name(p->p, &it[k], &bl), bt = tags_at(p->p + b, bl);
			tags = !same(p->p, a + at, al - at, b + bt, bl - bt);
		}
	}
	for (uint32_t i = 0; i < n; i++) {
		const uint32_t a = pp_item_own_name(p->p, &it[i], &al), at = tags_at(p->p + a, al);
		if (same(p->p, it[i].name, it[i].shown, a, al)) continue; /* its own name already */
		if (tags ? set_title(p, &it[i], it[i].name, it[i].shown, a + at, al - at, 0)
		         : set_title(p, &it[i], it[i].name, it[i].shown, it[i].off, it[i].stem, 1)) return -1;
	}
	return 0;
}

/* The record of the game file in the folder of, or NULL. *next: the one after the last found, looked at first, as a list
 * and an index are in nearly the same order. */
static const struct ppi_rec *record(const struct pp_names_src *of, const char *file, uint32_t *next)
{
	char rel[4096];
	const struct ppi_table *t = of->t;
	if (*of->sub) {
		if (snprintf(rel, sizeof rel, "%s/%s", of->sub, file) >= (int)sizeof rel) return NULL;
		file = rel;
	}
	const size_t len = strlen(file);
	int at = (int)*next;
	if (*next >= t->n || ppi_cmp(t->pool + t->rec[at].path_off, t->rec[at].path_len, file, len)) at = ppi_find(t, file, len);
	if (at < 0) return NULL;
	*next = (uint32_t)at + 1;
	return &t->rec[at];
}

size_t pp_names_apply(struct pp_listing *l, const struct pp_names_src *src, int n_src)
{
	size_t named = 0, first = 0;
	uint32_t next[PP_LIST_DIRS] = { 0 };
	if (!l->count) return 0;
	struct pool p = { NULL, 0, 0 };
	struct pp_item *items = malloc(l->count * sizeof *items);
	if (!items) return 0;
	memcpy(items, l->items, l->count * sizeof *items);
	/* The pool's bytes: up to the end of the last name in it, whichever item has it (never before its file's). */
	for (size_t i = 0; i < l->count; i++) {
		const size_t end = items[i].name + strlen(l->pool + items[i].name) + 1;
		if (end > p.len) p.len = end;
	}
	p.cap = p.len * 2;
	if (!(p.p = malloc(p.cap))) goto fail;
	memcpy(p.p, l->pool, p.len);
	while (first < l->count && items[first].is_dir) first++;
	for (size_t i = first; i < l->count; i++) {
		struct pp_item *it = &items[i];
		const struct pp_names_src *of = it->src < (unsigned)n_src ? &src[it->src] : NULL;
		const struct ppi_rec *r = NULL;
		it->place = 0; /* by name from here on */
		if (of && of->t) r = record(of, l->pool + it->off, &next[it->src]);
		const char *name = r ? of->t->pool + r->path_off + r->path_len : NULL;
		if (r && r->name_len && pp_text_drawable(name, r->name_len)) {
			if (room(&p, (size_t)r->name_len + 1)) goto fail;
			memcpy(p.p + p.len, name, r->name_len);
			p.p[p.len + r->name_len] = 0;
			it->name = (uint32_t)p.len;
			it->shown = r->name_len;
			p.len += (size_t)r->name_len + 1;
			named++;
		} else if (!it->set) { /* without its extension here too: it is sorted among the names */
			if (set_title(&p, it, it->off, it->stem, 0, 0, 0)) goto fail;
		}
	}
	if (!named) goto fail;
	struct pp_listing n = { .items = items, .count = l->count, .pool = p.p };
	pp_listing_sort(&n);
	int again = 0;
	for (size_t i = first, e; i < l->count; i = e) {
		for (e = i + 1; e < l->count && same(p.p, items[i].name, items[i].shown, items[e].name, items[e].shown);) e++;
		if (e - i < 2) continue;
		if (tell_apart(&p, items + i, (uint32_t)(e - i))) goto fail;
		again = 1;
	}
	if (again) {
		n.pool = p.p;
		pp_listing_sort(&n);
	}
	free(l->items);
	free(l->pool);
	l->items = items;
	l->pool = p.p;
	return named;
fail:
	free(items);
	free(p.p);
	return 0;
}

/* ---- the folders' indexes ---- */

struct made { uint8_t *b; size_t len; char path[700]; };
struct pp_names_save { int n; struct made m[PP_LIST_DIRS]; };

/* The index of the gamelist src, made in memory: its table into t and its bytes into m. 0, or -1. */
static int make(const char *src, const struct ppi_stamp *st, struct ppi_table *t, struct made *m)
{
	struct gamelist g;
	if (gl_load(&g, src)) return -1;
	m->b = ppi_make(&g, st, &m->len);
	gl_free(&g);
	if (m->b && ppi_parse(m->b, m->len, m->len, t) == 0) return 0;
	free(m->b);
	return -1;
}

/* The index on the card at path, when it is the gamelist's of the stamp st: into t. */
static int current(const char *path, const struct ppi_stamp *st, struct ppi_table *t)
{
	int fd;
	if (!ppi_read_current(path, st, t, &fd)) return 0;
	close(fd);
	return 1;
}

/* The table of the folder dir (its name under games/Roms, len bytes) into t: 1, or 0 for none. An index that had to be
 * made is put in *w, and the lock then stays held until pp_names_save. */
static int table_of(const char *games, const struct pp_system *sys, const char *dir, int len, struct ppi_table *t,
                    struct pp_names_save **w)
{
	/* The gamelists no index can be made from, by their stamp: not read again for each folder. */
	static struct { char id[PP_FOLDER_NAME]; struct ppi_stamp st; } bad[PP_MAX_SYSTEMS];
	static unsigned n_bad;
	char folder[PP_FOLDER_NAME], src[900], path[700];
	struct ppi_stamp st;
	if (len >= (int)sizeof folder) return 0;
	snprintf(folder, sizeof folder, "%.*s", len, dir);
	const char *id = pp_folder_id(sys, folder);
	snprintf(src, sizeof src, "%s/Roms/%s/gamelist.xml", games, folder);
	ppi_path(games, id, path, sizeof path);
	if (ppi_stamp_of(src, &st)) return 0;
	for (unsigned i = 0; i < n_bad && i < PP_MAX_SYSTEMS; i++)
		if (!strcmp(bad[i].id, id) && ppi_same_stamp(&bad[i].st, &st)) return 0;
	if (current(path, &st, t)) return 1;
	if (!*w) {
		ppi_lock(); /* another thread may be making it: looked at again */
		if (current(path, &st, t)) {
			ppi_unlock();
			return 1;
		}
		if (!(*w = calloc(1, sizeof **w))) {
			ppi_unlock();
			return 0;
		}
	}
	struct made *m = &(*w)->m[(*w)->n];
	if (make(src, &st, t, m) == 0) {
		snprintf(m->path, sizeof m->path, "%s", path);
		(*w)->n++;
		return 1;
	}
	snprintf(bad[n_bad % PP_MAX_SYSTEMS].id, sizeof bad[0].id, "%s", id);
	bad[n_bad++ % PP_MAX_SYSTEMS].st = st;
	pp_log_event("names", "system=%s state=failed", id);
	return 0;
}

struct pp_names_save *pp_names_list(const char *games, const struct pp_system *sys, const char *const *paths, int n,
                                    struct pp_listing *l)
{
	const uint64_t t0 = pp_now_ms();
	struct pp_names_save *w = NULL;
	struct ppi_table t[PP_LIST_DIRS];
	struct pp_names_src src[PP_LIST_DIRS];
	int any = 0;
	if (n > PP_LIST_DIRS) n = PP_LIST_DIRS;
	memset(t, 0, sizeof t);
	memset(src, 0, sizeof src);
	for (int i = 0; l->count && i < n; i++) {
		size_t len;
		const char *rest, *folder = pp_roms_split(games, paths[i], &len, &rest);
		if (!folder || (!*rest && !(l->gamelist >> i & 1u))) continue; /* a system's folder: its listing saw none */
		if (!table_of(games, sys, folder, (int)len, &t[i], &w)) continue;
		src[i].t = &t[i];
		src[i].sub = rest;
		any = 1;
	}
	if (any) {
		const size_t named = pp_names_apply(l, src, n);
		pp_log_event("names", "system=%s state=%s names=%zu ms=%llu", sys->key, w && w->n ? "made" : "read", named,
		             (unsigned long long)(pp_now_ms() - t0));
	}
	for (int i = 0; i < n; i++) if (src[i].t) ppi_table_free(&t[i]);
	if (w && !w->n) { /* what was to be made could not be */
		pp_names_save(w);
		w = NULL;
	}
	return w;
}

void pp_names_save(struct pp_names_save *w)
{
	if (!w) return;
	for (int i = 0; i < w->n; i++) {
		if (ppi_save(w->m[i].path, w->m[i].b, w->m[i].len)) pp_log("%s not written", w->m[i].path);
		free(w->m[i].b);
	}
	free(w);
	ppi_unlock();
}
