/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the in-game saves a state goes with (save_note.h). */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "save_note.h"
#include "saves_layout.h"

#define PATH_CAP 4700
#define READ_NOW (512 * 1024)
#define CHUNK (64 * 1024)
/* RetroArch writes the .srm once more after the state, at its exit: a save this much later is not that one. */
#define SAVE_AFTER_STATE_S 60
#define FAT_TIME_S 2

/* ---- content ---- */

#define MIX 0x9e3779b97f4a7c15ULL

static uint64_t mix(uint64_t h, uint64_t w)
{
	h = (h ^ w) * MIX;
	return h ^ h >> 32;
}

static uint64_t text_hash(const char *s, size_t n)
{
	uint64_t h = mix(MIX, n);
	for (size_t i = 0; i < n; i++) h = mix(h, (unsigned char)s[i]);
	return h;
}

/* A file's content: its hash, never 0, and whether it is blank, all 00 or all FF (memory no game has written). */
static int read_file(const char *path, uint64_t *hash, int *blank)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	unsigned char *buf = fd >= 0 ? malloc(CHUNK) : NULL;
	uint64_t h = MIX, total = 0, first = 0, differ = 0;
	ssize_t got = -1;
	while (buf && (got = read(fd, buf, CHUNK)) > 0) {
		if (!total) memset(&first, buf[0], sizeof first);
		total += (uint64_t)got;
		memset(buf + got, buf[0], (size_t)(-got & 7));
		for (ssize_t i = 0; i < got; i += 8) {
			uint64_t w;
			memcpy(&w, buf + i, sizeof w);
			differ |= w ^ first;
			h = mix(h, w);
		}
	}
	free(buf);
	if (fd >= 0) close(fd);
	if (got != 0) return -1;
	h = mix(h, total);
	*hash = h ? h : 1;
	*blank = !differ && (!first || first == ~0ULL);
	return 0;
}

/* ---- the game's saves ---- */

struct save {
	char path[PATH_CAP];
	int folder;
	struct pp_sn_item it; /* hash 0 */
};
typedef void (*save_fn)(void *ctx, const struct save *s);

/* Hidden files, Syncthing's temporary files and its copies of the losing side. */
static int not_a_save(const char *name)
{
	return name[0] == '.' || name[0] == '~' || strstr(name, ".sync-conflict-") != NULL;
}

/* Each file of a PSP save folder into the item; with hash, its content too. */
static int read_folder(const char *path, struct pp_sn_item *it, uint64_t *hash)
{
	char file[PATH_CAP + 260];
	struct dirent *e;
	struct stat st;
	int files = 0, rc = 0;
	uint64_t sum = 0;
	DIR *d = opendir(path);
	if (!d) return -1;
	it->size = it->mtime = 0;
	while ((e = readdir(d))) {
		if (not_a_save(e->d_name)) continue;
		snprintf(file, sizeof file, "%s/%s", path, e->d_name);
		if (stat(file, &st) != 0 || !S_ISREG(st.st_mode)) continue;
		files++;
		it->size += (long long)st.st_size;
		if ((long long)st.st_mtime > it->mtime) it->mtime = (long long)st.st_mtime;
		if (hash) {
			uint64_t h;
			int blank;
			if (read_file(file, &h, &blank) != 0) rc = -1;
			else sum += mix(h, text_hash(e->d_name, strlen(e->d_name))); /* a sum: the folder's order is not the content */
		}
	}
	closedir(d);
	if (hash) *hash = sum ? sum : 1;
	return files ? rc : -1;
}

static void one(struct save *s, const char *name, save_fn fn, void *ctx)
{
	struct stat st;
	s->it.hash = 0;
	s->it.name = text_hash(name, strlen(name));
	if (s->folder) {
		if (read_folder(s->path, &s->it, NULL) != 0) return;
	} else {
		if (stat(s->path, &st) != 0 || !S_ISREG(st.st_mode)) return;
		s->it.size = (long long)st.st_size;
		s->it.mtime = (long long)st.st_mtime;
	}
	if (s->it.size > 0) fn(ctx, s);
}

/* The entries of dir named prefix...suffix. */
static void matching(struct save *s, const char *dir, const char *prefix, const char *suffix, save_fn fn, void *ctx)
{
	const size_t np = strlen(prefix), ns = strlen(suffix);
	struct dirent *e;
	DIR *d = opendir(dir);
	if (!d) return;
	while ((e = readdir(d))) {
		const size_t n = strlen(e->d_name);
		if (not_a_save(e->d_name) || n < np + ns || strncmp(e->d_name, prefix, np) || strcmp(e->d_name + n - ns, suffix)) continue;
		if (snprintf(s->path, sizeof s->path, "%s/%s", dir, e->d_name) < (int)sizeof s->path) one(s, e->d_name, fn, ctx);
	}
	closedir(d);
}

/* What a core writes itself, after the game's name. */
static const struct own_saves {
	const char *core, *folder;
	const char *ends[9];
	int in_zip; /* a game in a zip: <zip>#<the file in it><end> */
} g_own[] = {
	{ "race_libretro.so", "", { ".ngf" }, 0 },
	{ "pokemini_libretro.so", "", { ".eep" }, 1 },
	{ "handy_libretro.so", "", { ".eeprom" }, 0 },
	{ "fbneo_libretro.so", "fbneo/", { ".memcard" }, 0 },
	{ "flycastvl_libretro.so", "", { ".A1.bin", ".A2.bin", ".B1.bin", ".B2.bin", ".C1.bin", ".C2.bin", ".D1.bin", ".D2.bin" }, 0 },
};

/* fn for each of the game's saves there is in base, its system's save folder. disc: PSP's id, or "". */
static void each_in(const char *base, const struct pp_system *sys, const char *rom, const char *disc, save_fn fn, void *ctx)
{
	static const char *const srm[] = { ".srm", NULL };
	struct save s;
	char dir[600], name[300];
	const char *file;
	const int stem = pp_rom_stem(rom, &file);
	snprintf(dir, sizeof dir, "%s", base);
	s.folder = pp_system_saves_at_root(sys);
	if (s.folder) {
		if (!disc[0]) return;
		snprintf(dir + strlen(dir), sizeof dir - strlen(dir), "/PSP/SAVEDATA");
		matching(&s, dir, disc, "", fn, ctx);
		return;
	}
	const struct own_saves *own = NULL;
	for (size_t i = 0; sys->core && i < sizeof g_own / sizeof g_own[0]; i++)
		if (!strcmp(sys->core, g_own[i].core)) own = &g_own[i];
	for (int part = 0; part < 1 + (own != NULL); part++) {
		const char *const *ends = part ? own->ends : srm;
		for (int i = 0; ends[i]; i++) {
			if (snprintf(name, sizeof name, "%s%.*s%s", part ? own->folder : "", stem, file, ends[i]) >= (int)sizeof name) continue;
			if (snprintf(s.path, sizeof s.path, "%s/%s", dir, name) < (int)sizeof s.path) one(&s, name, fn, ctx);
		}
	}
	if (own && own->in_zip && !strcasecmp(file + stem, ".zip") && snprintf(name, sizeof name, "%s#", file) < (int)sizeof name)
		matching(&s, dir, name, own->ends[0], fn, ctx);
}

static void each_save(const char *root, const struct pp_system *sys, const char *rom, const char *disc, save_fn fn, void *ctx)
{
	char dir[600];
	pp_saves_path(root, sys, rom, dir, sizeof dir);
	each_in(dir, sys, rom, disc, fn, ctx);
}

static void newest_one(void *ctx, const struct save *s)
{
	long long *best = ctx;
	if (s->it.mtime > *best) *best = s->it.mtime;
}

long long pp_sn_newest(const char *dir, const struct pp_system *sys, const char *rom)
{
	long long best = -1;
	each_in(dir, sys, rom, "", newest_one, &best);
	return best;
}

static int content(const struct save *s, uint64_t *hash, int *blank)
{
	struct pp_sn_item now;
	*blank = 0;
	return s->folder ? read_folder(s->path, &now, hash) : read_file(s->path, hash, blank);
}

static int noted(const struct pp_save_note *n) { return n && n->known == 1; }

static struct pp_sn_item *item(const struct pp_save_note *n, uint64_t name)
{
	for (int i = 0; noted(n) && i < n->n; i++)
		if (n->it[i].name == name) return (struct pp_sn_item *)&n->it[i];
	return NULL;
}

static int same_file(const struct pp_sn_item *a, const struct pp_sn_item *b) { return a->size == b->size && a->mtime == b->mtime; }

/* ---- the note ---- */

struct take {
	struct pp_save_note *n;
	const struct pp_save_note *before;
	long long budget;
	int left, over;
};

static void take_one(void *ctx, const struct save *s)
{
	struct take *t = ctx;
	int blank;
	if (t->n->n == PP_SN_MAX) {
		t->over = 1;
		return;
	}
	struct pp_sn_item *it = &t->n->it[t->n->n++];
	*it = s->it;
	const struct pp_sn_item *old = item(t->before, it->name);
	if (old && same_file(old, it)) it->hash = old->hash;
	if (it->hash) return;
	if (it->size > t->budget || content(s, &it->hash, &blank) != 0) {
		it->hash = 0;
		t->left = 1;
		return;
	}
	t->budget -= it->size;
}

int pp_sn_take(struct pp_save_note *n, const char *root, const struct pp_system *sys, const char *rom, const char *state,
               const struct pp_save_note *before)
{
	struct take t = { .n = n, .before = before, .budget = READ_NOW };
	struct stat st;
	memset(n, 0, sizeof *n);
	if (stat(state, &st) != 0) return 0;
	n->state_size = (long long)st.st_size;
	n->state_mtime = (long long)st.st_mtime;
	if (pp_system_saves_at_root(sys)) {
		if (noted(before) && before->disc[0]) memcpy(n->disc, before->disc, sizeof n->disc);
		else pp_psp_disc_id(rom, n->disc);
	}
	each_save(root, sys, rom, n->disc, take_one, &t);
	if (t.over) {
		memset(n, 0, sizeof *n);
		return 0;
	}
	n->known = 1;
	return t.left;
}

struct fill {
	struct pp_save_note *n;
	int (*stop)(void);
	int changed;
};

static void fill_one(void *ctx, const struct save *s)
{
	struct fill *f = ctx;
	struct pp_sn_item *it = item(f->n, s->it.name), now = s->it;
	struct stat st;
	uint64_t hash;
	int blank;
	if (!it || it->hash || !same_file(it, &s->it) || (f->stop && f->stop())) return;
	if (content(s, &hash, &blank) != 0) return;
	/* A write during the read. */
	if (s->folder) {
		if (read_folder(s->path, &now, NULL) != 0) return;
	} else {
		if (stat(s->path, &st) != 0) return;
		now.size = (long long)st.st_size;
		now.mtime = (long long)st.st_mtime;
	}
	if (!same_file(it, &now)) return;
	it->hash = hash;
	f->changed = 1;
}

int pp_sn_fill(struct pp_save_note *n, const char *root, const struct pp_system *sys, const char *rom, int (*stop)(void))
{
	struct fill f = { .n = n, .stop = stop };
	int left = 0;
	for (int i = 0; noted(n) && i < n->n; i++) left |= !n->it[i].hash;
	if (left) each_save(root, sys, rom, n->disc, fill_one, &f);
	return f.changed;
}

struct newer {
	const struct pp_save_note *n; /* NULL: by the times */
	long long state_mtime;
	const char *why;
};

static void newer_one(void *ctx, const struct save *s)
{
	struct newer *w = ctx;
	const struct pp_sn_item *it = item(w->n, s->it.name);
	uint64_t hash;
	int blank;
	if (w->why) return;
	if (w->n ? it && same_file(it, &s->it) : s->it.mtime <= w->state_mtime + SAVE_AFTER_STATE_S) return;
	if (content(s, &hash, &blank) != 0 || blank) return;
	if (it && it->size == s->it.size && it->hash == hash) return;
	w->why = !w->n ? "save_newer" : it ? "save_changed" : "save_new";
}

const char *pp_sn_newer(const struct pp_save_note *n, const char *root, const struct pp_system *sys, const char *rom,
                        const char *state)
{
	struct newer w = { 0 };
	struct stat st;
	char disc[PP_PSP_DISC_LEN] = "";
	if (stat(state, &st) != 0) return NULL;
	w.state_mtime = (long long)st.st_mtime;
	const long long off = noted(n) ? w.state_mtime - n->state_mtime : 0;
	if (noted(n) && n->state_size == (long long)st.st_size && off <= FAT_TIME_S && off >= -FAT_TIME_S) w.n = n;
	if (pp_system_saves_at_root(sys)) {
		if (noted(n) && n->disc[0]) memcpy(disc, n->disc, sizeof disc);
		else pp_psp_disc_id(rom, disc);
	}
	each_save(root, sys, rom, disc, newer_one, &w);
	return w.why;
}

/* ---- its lines ---- */

int pp_sn_format(const struct pp_save_note *n, char *out, size_t len)
{
	if (len) out[0] = 0;
	if (!noted(n)) return 0;
	size_t at = 0;
	int k = snprintf(out, len, "state_file=%lld %lld\n%s%s%s", n->state_size, n->state_mtime, n->disc[0] ? "disc=" : "", n->disc,
	                 n->disc[0] ? "\n" : "");
	if (k < 0 || (size_t)k >= len) return -1;
	at = (size_t)k;
	for (int i = 0; i < n->n; i++) {
		const struct pp_sn_item *it = &n->it[i];
		k = snprintf(out + at, len - at, "save=%016llx %lld %lld %016llx\n", (unsigned long long)it->name, it->size, it->mtime,
		             (unsigned long long)it->hash);
		if (k < 0 || (size_t)k >= len - at) return -1;
		at += (size_t)k;
	}
	return (int)at;
}

int pp_sn_parse(struct pp_save_note *n, const char *key, const char *value)
{
	int end = 0, ok = 0;
	if (!strcmp(key, "state_file")) {
		ok = !n->known && sscanf(value, "%lld %lld%n", &n->state_size, &n->state_mtime, &end) == 2 && !value[end];
		if (ok) n->known = 1;
	} else if (!strcmp(key, "disc")) {
		ok = strlen(value) == PP_PSP_DISC_LEN - 1;
		if (ok) memcpy(n->disc, value, PP_PSP_DISC_LEN);
	} else if (!strcmp(key, "save")) {
		unsigned long long name, hash;
		struct pp_sn_item *it = &n->it[n->n < PP_SN_MAX ? n->n : 0];
		ok = n->n < PP_SN_MAX && sscanf(value, "%16llx %lld %lld %16llx%n", &name, &it->size, &it->mtime, &hash, &end) == 4 && !value[end];
		if (ok) {
			it->name = name;
			it->hash = hash;
			n->n++;
		}
	} else {
		return 0;
	}
	if (!ok) n->known = -1;
	return 1;
}
