/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: reading and sorting a folder.
 *
 * vfat gives the type in d_type without a stat (fs/fat/dir.c), so a listing of thousands
 * of files is one getdents stream with no per-file reads. */
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "listing.h"
#include "setnames.h"

#define MAX_ITEMS 200000u

static const char *ext_of(const char *name)
{
	const char *dot = strrchr(name, '.');
	return (dot && dot != name && dot[1]) ? dot + 1 : NULL;
}

size_t pp_name_shown(const char *name)
{
	const char *ext = ext_of(name);
	return ext ? (size_t)(ext - 1 - name) : strlen(name);
}

unsigned pp_media_dir_kind(const char *name)
{
	if (!strcasecmp(name, "boxart")) return MD_BOXART;
	if (!strcasecmp(name, "video")) return MD_VIDEO;
	if (!strcasecmp(name, ".media")) return MD_MEDIA;
	if (!strcasecmp(name, ".videos")) return MD_VIDEOS;
	if (!strcasecmp(name, "labels")) return MD_LABELS;
	if (!strcasecmp(name, "screenshots")) return MD_SHOTS;
	return 0;
}

int pp_name_visible(const char *name, int is_dir, const char *const *exts)
{
	if (name[0] == '.' || name[0] == 0) return 0; /* ".", "..", hidden, and macOS "._x" */
	if (is_dir) {
		if (exts && exts[0] && !strcmp(exts[0], PP_EXT_NO_DIRS)) return 0; /* a list of files only (Ports) */
		/* What a Mac or a PC leaves on a card, and the menu's own media folders */
		return strcmp(name, "System Volume Information") && strcmp(name, "__MACOSX") && !pp_media_dir_kind(name);
	}
	if (!exts) return 1;
	if (exts[0] && !strcmp(exts[0], PP_EXT_NO_DIRS)) exts++; /* folders were answered above: none */
	const char *e = ext_of(name);
	if (!e) return 0;
	for (; *exts; exts++) {
		if (!strcasecmp(e, *exts)) return 1;
	}
	return 0;
}

int pp_core_folder(const char *name)
{
	static const char *const names[] = {
		"armGBA", "Beetle GBA", "Beetle Lynx", "Beetle NeoPop", "Beetle PCE", "Beetle PCE Fast", "Beetle PSX", "Beetle PSX HW",
		"Beetle Supafaust", "Beetle SuperGrafx", "Beetle WonderSwan", "fake-08", "FCEUmm", "FinalBurn Neo", "Flycast", "Gambatte",
		"Gearsystem", "Genesis Plus GX", "gpSP", "Handy", "mGBA", "Mupen64Plus-Next", "Nestopia", "ParaLLEl N64", "PCSX-ReARMed",
		"PicoDrive", "PokeMini", "Potator", "PPSSPP", "QuickNES", "RACE", "SameBoy", "SMS Plus GX", "Snes9x", "Snes9x 2002",
		"Snes9x 2005", "Snes9x 2005 Plus", "Snes9x 2010", "Stella", "Stella 2014", "SwanStation", "VBA Next", "VBA-M",
	};
	for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
		if (!strcasecmp(name, names[i])) return 1;
	return 0;
}

int pp_name_cmp(const char *a, const char *b)
{
	const unsigned char *x = (const unsigned char *)a, *y = (const unsigned char *)b;
	for (;;) {
		if (isdigit(*x) && isdigit(*y)) {
			const unsigned char *xs = x, *ys = y;
			while (*xs == '0') xs++;
			while (*ys == '0') ys++;
			const unsigned char *xe = xs, *ye = ys;
			while (isdigit(*xe)) xe++;
			while (isdigit(*ye)) ye++;
			if (xe - xs != ye - ys) return (xe - xs) < (ye - ys) ? -1 : 1;
			for (; xs < xe; xs++, ys++) {
				if (*xs != *ys) return *xs < *ys ? -1 : 1;
			}
			x = xe;
			y = ye;
			continue;
		}
		int cx = tolower(*x), cy = tolower(*y);
		if (cx != cy) return cx < cy ? -1 : 1;
		if (!*x) return 0;
		x++;
		y++;
	}
}

static int exts_have(const char *const *exts, const char *what)
{
	for (; exts && *exts; exts++)
		if (!strcmp(*exts, what)) return 1;
	return 0;
}

int pp_exts_sets(const char *const *exts) { return exts_have(exts, PP_EXT_SETS); }

/* qsort takes no context argument, and qsort_r is not in every libc the menu is built with. */
static _Thread_local const char *t_pool;

static int item_cmp(const void *pa, const void *pb)
{
	const struct pp_item *a = pa, *b = pb;
	if (a->first != b->first) return a->first ? -1 : 1;
	if (a->is_dir != b->is_dir) return a->is_dir ? -1 : 1;
	if (a->place != b->place) return a->place < b->place ? -1 : 1;
	int c = a->name == a->off && b->name == b->off ? 0 : pp_name_cmp(t_pool + a->name, t_pool + b->name);
	if (!c) c = pp_name_cmp(t_pool + a->off, t_pool + b->off);
	return c ? c : (int)a->src - (int)b->src;
}

void pp_listing_sort(struct pp_listing *l)
{
	t_pool = l->pool;
	if (l->count) qsort(l->items, l->count, sizeof *l->items, item_cmp);
}

uint32_t pp_item_own_name(const char *pool, const struct pp_item *it, uint32_t *len)
{
	*len = it->stem;
	if (!it->set) return it->off;
	const uint32_t at = it->off + (uint32_t)strlen(pool + it->off) + 1; /* add_dir */
	*len = (uint32_t)strlen(pool + at);
	return at;
}

static int entry_is_dir(DIR *d, const struct dirent *e)
{
	if (e->d_type == DT_DIR) return 1;
	if (e->d_type != DT_UNKNOWN && e->d_type != DT_LNK) return 0;
	struct stat st;
	if (fstatat(dirfd(d), e->d_name, &st, 0) < 0) return 0;
	return S_ISDIR(st.st_mode);
}

static int holds_game(const char *dir, const char *name, const char *const *exts, int depth)
{
	char path[4096];
	struct dirent *e;
	int found = 0;
	if (depth > PP_COUNT_DEPTH_MAX || snprintf(path, sizeof path, "%s/%s", dir, name) >= (int)sizeof path) return 0;
	DIR *d = opendir(path);
	while (d && !found && (e = readdir(d))) {
		const int is_dir = entry_is_dir(d, e);
		if (pp_name_visible(e->d_name, is_dir, exts)) found = !is_dir || holds_game(path, e->d_name, exts, depth + 1);
	}
	if (d) closedir(d);
	return found;
}

static int entry_visible(const char *dir, const char *name, int is_dir, const char *const *exts)
{
	return pp_name_visible(name, is_dir, exts) && (!is_dir || !exts || !pp_core_folder(name) || holds_game(dir, name, exts, 1));
}

/* A list as it grows. */
struct growing {
	struct pp_listing l;
	size_t item_cap, pool_cap, pool_used;
	unsigned seen;
};

/* One folder more. 0, or -1 with errno set: ENOMEM, or why it cannot be read. */
static int add_dir(struct growing *g, const char *path, int src, const char *const *exts, atomic_uint *progress,
                   void (*pause_check)(void))
{
	struct pp_listing *l = &g->l;
	DIR *d = opendir(path);
	if (!d) return -1;
	struct dirent *e;
	int ports = exts && exts[0] && !strcmp(exts[0], PP_EXT_NO_DIRS);
	int sets = pp_exts_sets(exts) && pp_set_names(), splore = exts_have(exts, PP_EXT_SPLORE);
	while ((e = readdir(d))) {
		if ((++g->seen & 0xFF) == 0 && pause_check) pause_check();
		int is_dir = entry_is_dir(d, e);
		if (is_dir) { /* no extra read: it is in this stream */
			l->src_media[src] |= (unsigned char)pp_media_dir_kind(e->d_name);
			if (ports && pp_name_visible(e->d_name, 1, NULL)) l->src_media[src] |= MD_PORT_DIRS; /* a folder other lists show */
		}
		if (!is_dir && (e->d_name[0] | 0x20) == 'g' && !strcasecmp(e->d_name, "gamelist.xml")) l->gamelist |= 1u << src;
		if (!entry_visible(path, e->d_name, is_dir, exts)) continue;
		if (l->count >= MAX_ITEMS) break;
		size_t len = strlen(e->d_name), stem = is_dir ? len : pp_name_shown(e->d_name), named = 0;
		uint32_t place = 0;
		const char *name = sets && !is_dir ? pp_set_name(e->d_name, stem, &named, &place) : NULL;
		if (sets && !is_dir && !name) continue;
		if (l->count == g->item_cap) {
			g->item_cap = g->item_cap ? g->item_cap * 2 : 256;
			void *n = realloc(l->items, g->item_cap * sizeof *l->items);
			if (!n) goto oom;
			l->items = n;
		}
		const size_t need = len + 1 + (name ? named + 1 : 0);
		if (g->pool_used + need > g->pool_cap) {
			if (!g->pool_cap) g->pool_cap = 16384;
			while (g->pool_used + need > g->pool_cap) g->pool_cap *= 2;
			void *n = realloc(l->pool, g->pool_cap);
			if (!n) goto oom;
			l->pool = n;
		}
		memcpy(l->pool + g->pool_used, e->d_name, len + 1);
		struct pp_item *it = &l->items[l->count++];
		it->off = it->name = (uint32_t)g->pool_used;
		it->is_dir = (uint32_t)is_dir;
		it->src = (uint32_t)src & 15u;
		it->first = splore && !is_dir && !strcasecmp(e->d_name, PP_SPLORE_FILE);
		it->stem = (uint32_t)stem & 0x1FFFFFFu;
		it->shown = (uint32_t)stem;
		it->place = place;
		it->set = name != NULL;
		if (name) {
			it->name = (uint32_t)(g->pool_used + len + 1);
			it->shown = (uint32_t)named;
			memcpy(l->pool + it->name, name, named);
			l->pool[it->name + named] = 0;
		}
		g->pool_used += need;
		if (progress && (l->count & 0xFF) == 0) atomic_store(progress, (unsigned)l->count);
	}
	closedir(d);
	l->media_dirs |= l->src_media[src];
	return 0;
oom:
	closedir(d);
	errno = ENOMEM;
	return -1;
}

int pp_list_dirs(const char *const *paths, int n, const char *const *exts, struct pp_listing *out,
                 atomic_uint *progress, void (*pause_check)(void))
{
	struct growing g;
	int read = 0, err = ENOENT;
	memset(&g, 0, sizeof g);
	for (int i = 0; i < n && i < PP_LIST_DIRS; i++) {
		if (add_dir(&g, paths[i], i, exts, progress, pause_check) == 0) {
			read++;
			continue;
		}
		if (!read || errno == ENOMEM) err = errno;
		if (errno == ENOMEM) {
			read = 0;
			break;
		}
	}
	if (!read) {
		pp_listing_free(&g.l);
		errno = err;
		return -1;
	}
	pp_listing_sort(&g.l);
	if (progress) atomic_store(progress, (unsigned)g.l.count);
	*out = g.l;
	return 0;
}

int pp_list_dir(const char *path, const char *const *exts, struct pp_listing *out,
                atomic_uint *progress, void (*pause_check)(void))
{
	return pp_list_dirs(&path, 1, exts, out, progress, pause_check);
}

int pp_dir_has_visible(const char *path, const char *const *exts)
{
	DIR *d = opendir(path);
	if (!d) return -1;
	struct dirent *e;
	int found = 0;
	const int sets = pp_exts_sets(exts);
	while (!found && (e = readdir(d))) {
		if (sets && !strncmp(e->d_name, "neogeo.", 7)) continue; /* the BIOS beside no game */
		found = entry_visible(path, e->d_name, entry_is_dir(d, e), exts);
	}
	closedir(d);
	return found;
}

/* pp_count_games in path[0..len), one buffer for every depth: a folder's name is added after len and
 * cut off again. */
static int count_in(char *path, size_t len, size_t cap, const char *const *exts, int depth, int (*stop)(void),
                    unsigned *games, unsigned *folders)
{
	if (depth > PP_COUNT_DEPTH_MAX) return 0;
	DIR *d = opendir(path);
	if (!d) return -1;
	(*folders)++;
	struct dirent *e;
	const int sets = pp_exts_sets(exts) && pp_set_names();
	unsigned seen = 0;
	int rc = 0;
	while ((e = readdir(d))) {
		if ((++seen & 0x3F) == 0 && stop && stop()) { rc = 1; break; }
		int is_dir = entry_is_dir(d, e);
		if (!pp_name_visible(e->d_name, is_dir, exts)) continue;
		if (!is_dir) {
			size_t shown;
			uint32_t place;
			if (!sets || pp_set_name(e->d_name, pp_name_shown(e->d_name), &shown, &place)) (*games)++;
			continue;
		}
		size_t n = strlen(e->d_name);
		if (len + 1 + n + 1 > cap) continue; /* a path longer than any list opens */
		path[len] = '/';
		memcpy(path + len + 1, e->d_name, n + 1);
		int r = count_in(path, len + 1 + n, cap, exts, depth + 1, stop, games, folders);
		path[len] = 0;
		if (r > 0 || (stop && stop())) { rc = 1; break; }
	}
	closedir(d);
	return rc;
}

int pp_count_games(const char *path, const char *const *exts, int depth, int (*stop)(void),
                   unsigned *games, unsigned *folders)
{
	char buf[4096];
	size_t len = strlen(path);
	if (len >= sizeof buf) { errno = ENAMETOOLONG; return -1; }
	memcpy(buf, path, len + 1);
	return count_in(buf, len, sizeof buf, exts, depth, stop, games, folders);
}

void pp_listing_free(struct pp_listing *l)
{
	free(l->items);
	free(l->pool);
	memset(l, 0, sizeof *l);
}
