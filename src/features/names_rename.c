/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the one-time rename of 0.1.0's folders (names_rename.h). */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "gamescard.h"
#include "listing.h"
#include "names_rename.h"
#include "pp.h"
#include "resume.h"

#define PATH_CAP 1400
#define DEPTH_MAX 4

static struct { int moved, left, failed; } g;

static int there(const char *path)
{
	struct stat st;
	return lstat(path, &st) == 0;
}

static int is_dir(const char *path)
{
	struct stat st;
	return lstat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static int move(const char *from, const char *to)
{
#ifdef PP_HOST
	static int steps;
	const char *cut = getenv("PP_RENAME_STOP"); /* tests: the power goes before this move */
	if (cut && steps++ == atoi(cut)) _exit(77);
#endif
	if (rename(from, to) == 0) return 0;
	pp_log("rename %s: %s", from, strerror(errno));
	g.failed++;
	return -1;
}

/* ---- names in a folder ---- */

struct names {
	char **v;
	size_t n;
};

static void names_free(struct names *l)
{
	for (size_t i = 0; i < l->n; i++) free(l->v[i]);
	free(l->v);
	memset(l, 0, sizeof *l);
}

static void names_add(struct names *l, const char *s, size_t n)
{
	char **v = realloc(l->v, (l->n + 1) * sizeof *v), *c = v ? strndup(s, n) : NULL;
	if (v) l->v = v;
	if (c) l->v[l->n++] = c;
}

/* Before anything is renamed in it: a folder is not read and changed at once. */
static void names_read(const char *dir, struct names *l)
{
	struct dirent *e;
	DIR *d = opendir(dir);
	memset(l, 0, sizeof *l);
	if (!d) return;
	while ((e = readdir(d)))
		if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) names_add(l, e->d_name, strlen(e->d_name));
	closedir(d);
}

/* A name between its two renames: its end cut off, 1. */
static int is_cut(char *name)
{
	const size_t n = strlen(name), c = strlen(PP_RENAME_CUT);
	if (n <= c || strcmp(name + n - c, PP_RENAME_CUT)) return 0;
	name[n - c] = 0;
	return 1;
}

/* ---- both names there ---- */

/* A game's name in one of its files': "Game.srm", "Game.state1", "Game.state.auto", "Game.A1.bin". */
static size_t game_len(const char *name)
{
	size_t n = pp_name_shown(name);
	const char *dot = NULL;
	for (size_t i = 1; i < n; i++)
		if (name[i] == '.') dot = name + i;
	const size_t tail = dot ? n - (size_t)(dot - name) - 1 : 0;
	if (dot && ((tail >= 5 && !strncasecmp(dot + 1, "state", 5)) ||
	            (tail == 2 && strchr("ABCD", dot[1]) && strchr("12", dot[2]))))
		n = (size_t)(dot - name);
	return n;
}

static int held(const struct names *stay, const char *name)
{
	for (size_t i = 0; i < stay->n; i++)
		if (!strncasecmp(name, stay->v[i], strlen(stay->v[i]))) return 1;
	return 0;
}

/* What is in from and not in to goes there; without act, only whether there is anything. A game with a file on both sides
 * stays whole where it is, its pictures too (stay). */
static int merge(const char *from, const char *to, struct names *stay, int depth, int act)
{
	char a[PATH_CAP], b[PATH_CAP];
	struct names l;
	const size_t before = stay->n;
	int n = 0;
	/* Each folder's gamelist.xml has its own games' texts. */
	snprintf(a, sizeof a, "%s/gamelist.xml", from);
	snprintf(b, sizeof b, "%s/gamelist.xml", to);
	if (depth > DEPTH_MAX || (there(a) && there(b))) return 0;
	names_read(from, &l);
	for (int pass = 0; pass < 2; pass++)
		for (size_t i = 0; i < l.n; i++) {
			const char *name = l.v[i];
			if (snprintf(a, sizeof a, "%s/%s", from, name) >= (int)sizeof a || snprintf(b, sizeof b, "%s/%s", to, name) >= (int)sizeof b)
				continue;
			const int both = there(b), dirs = both && is_dir(a) && is_dir(b);
			if (!pass) {
				if (both && !dirs) names_add(stay, name, game_len(name));
			} else if (dirs) {
				n += merge(a, b, stay, depth + 1, act);
			} else if (!both && !held(stay, name)) {
				n += !act || move(a, b) == 0;
			}
			if (n && !act) pass = 2;
			if (pass == 2) break;
		}
	names_free(&l);
	while (depth && stay->n > before) free(stay->v[--stay->n]);
	if (act) rmdir(from);
	return n;
}

/* ---- Syncthing's folders ---- */

static struct names g_sync;

static void sync_path(const char *root, char *p)
{
	char *w = p, path[PATH_CAP];
	static const struct { const char *esc; char c; } ent[] = { { "&amp;", '&' }, { "&lt;", '<' }, { "&gt;", '>' }, { "&#34;", '"' }, { "&#39;", '\'' } };
	for (const char *r = p; *r;) {
		size_t k = 0;
		while (k < sizeof ent / sizeof ent[0] && strncmp(r, ent[k].esc, strlen(ent[k].esc))) k++;
		if (k < sizeof ent / sizeof ent[0]) {
			*w++ = ent[k].c;
			r += strlen(ent[k].esc);
		} else if (*r == '/' && (r[1] == '/' || !r[1]) && w > p) {
			r++;
		} else {
			*w++ = *r++;
		}
	}
	*w = 0;
	const char *card = pp_gc_dir();
	/* One that cannot be told may be anywhere. */
	if (p[0] != '/' || strstr(p, "/../") || strstr(p, "/./")) snprintf(path, sizeof path, "%s", root);
	else if (!strncasecmp(p, card, strlen(card))) snprintf(path, sizeof path, "%s%s", root, p + strlen(card));
	else snprintf(path, sizeof path, "%s", p);
	names_add(&g_sync, path, strlen(path));
}

/* The paths in Syncthing's configuration, whether it runs or not. */
static void sync_read(const char *root)
{
	char path[PATH_CAP], *line = NULL;
	size_t cap = 0;
	names_free(&g_sync);
	snprintf(path, sizeof path, "%s/PaperPlane/sync/config.xml", root);
	FILE *f = fopen(path, "re");
	if (!f) return;
	while (getline(&line, &cap, f) > 0) {
		char *id = strstr(line, "<folder id=\""), *p = id ? strstr(id, " path=\"") : NULL, *end = p ? strchr(p + 7, '"') : NULL;
		if (!end || id[12] == '"') continue; /* no id: what a new one starts with */
		*end = 0;
		sync_path(root, p + 7);
	}
	free(line);
	fclose(f);
}

static int in(const char *path, const char *top)
{
	const size_t n = strlen(top);
	return !strncasecmp(path, top, n) && (!path[n] || path[n] == '/');
}

static int synced(const char *path)
{
	for (size_t i = 0; i < g_sync.n; i++)
		if (in(path, g_sync.v[i]) || in(g_sync.v[i], path)) return 1;
	return 0;
}

/* ---- the folders ---- */

/* RetroArch's settings for one folder of games are files with the folder's name. */
static void retroarch_files(const char *root, const struct pp_system *sys)
{
	static const char *const dirs[] = { "config", "remaps" }, *const exts[] = { "cfg", "opt", "slangp", "glslp", "cgp", "rmp" };
	char dir[PATH_CAP], a[PATH_CAP + 340], b[PATH_CAP + 340];
	for (size_t t = 0; t < 2; t++) {
		struct names cores;
		snprintf(dir, sizeof dir, "%s/PaperPlane/retroarch/%s", root, dirs[t]);
		names_read(dir, &cores);
		for (size_t c = 0; c < cores.n; c++)
			for (size_t x = 0; x < sizeof exts / sizeof exts[0]; x++) {
				snprintf(a, sizeof a, "%s/%s/%s.%s", dir, cores.v[c], sys->key, exts[x]);
				snprintf(b, sizeof b, "%s/%s/%s.%s", dir, cores.v[c], sys->folder, exts[x]);
				if (there(a) && !there(b)) move(a, b);
			}
		names_free(&cores);
	}
}

/* One folder of parent, by the name it has now, to its own. Returns what there was to do. */
static int one(const char *root, const char *parent, const char *name, const struct pp_system *sys, int act)
{
	char from[PATH_CAP], cut[PATH_CAP], to[PATH_CAP];
	snprintf(from, sizeof from, "%s/%s", parent, name);
	snprintf(to, sizeof to, "%s/%s", parent, sys->folder);
	if (synced(from) || synced(to)) {
		g.left += act;
		return 0;
	}
	const int roms = !strcasecmp(strrchr(parent, '/'), "/Roms");
	if (!strcasecmp(name, sys->folder)) {
		if (!act) return 1;
		snprintf(cut, sizeof cut, "%s/%s" PP_RENAME_CUT, parent, sys->folder);
		if (move(from, cut) == 0) {
			if (move(cut, to) == 0) g.moved++;
			else move(cut, from);
		}
		return 1;
	}
	struct names stay = { 0 };
	const int both = there(to);
	struct names l;
	names_read(from, &l);
	int n = !both || !l.n || merge(from, to, &stay, 0, 0);
	names_free(&l);
	names_free(&stay);
	if (!act) return n;
	if (n && roms) retroarch_files(root, sys);
	if (both && rmdir(to) != 0) merge(from, to, &stay, 0, 1);
	else move(from, to);
	names_free(&stay);
	if (!there(from)) {
		g.moved++;
	} else {
		g.left++;
		pp_log("%s: some of it is in %s too and stays", from, sys->folder);
	}
	return n;
}

void pp_rename_cuts(const char *root)
{
	char parent[PATH_CAP];
	for (int t = 0; t < 2; t++) {
		struct names l;
		snprintf(parent, sizeof parent, "%s/%s", root, t ? "Saves" : "States");
		names_read(parent, &l);
		for (size_t i = 0; i < l.n; i++)
			if (is_cut(l.v[i])) pp_rename_finish(parent, l.v[i]);
		names_free(&l);
	}
}

int pp_rename_our_card(void)
{
	char path[PATH_CAP];
	const char *card = pp_gc_root();
	if (!card) return 1;
	snprintf(path, sizeof path, "%s/PaperPlane/retroarch-append.cfg", card); /* made at every start without one */
	return access(path, F_OK) == 0;
}

static int go(const char *root, int act)
{
	static const char *const tops[] = { "States", "Saves", "Roms" };
	const int card = pp_gc_in_use();
	char parent[PATH_CAP];
	struct names l;
	int n = 0;
	sync_read(root);
	for (size_t t = 0; t < 3 && !(n && !act); t++) {
		snprintf(parent, sizeof parent, "%s/%s", root, tops[t]);
		names_read(parent, &l);
		for (size_t i = 0; i < l.n && !(n && !act); i++) {
			if (is_cut(l.v[i])) {
				n += !act || pp_rename_finish(parent, l.v[i]);
				continue;
			}
			for (int s = 0; s < pp_system_count; s++) {
				const struct pp_system *sys = &pp_systems[s];
				if (pp_folder_ours(sys, l.v[i], strlen(l.v[i])) != 2 || (card && !pp_folder_moved(sys))) continue;
				if (t == 1 && pp_system_saves_at_root(sys)) continue; /* Saves/PSP: PPSSPP's own name for it */
				n += one(root, parent, l.v[i], sys, act);
			}
		}
		names_free(&l);
		if (act) pp_resume_sync_games(parent);
	}
	names_free(&g_sync);
	return n;
}

/* ---- when ---- */

static int trial_start(void)
{
	char line[4096];
	const int fd = open(pp_env("PP_CMDLINE", "/proc/cmdline"), O_RDONLY | O_CLOEXEC);
	if (fd < 0) return 0;
	const ssize_t n = read(fd, line, sizeof line - 1);
	close(fd);
	line[n > 0 ? n : 0] = 0;
	return !strncmp(line, "pp_bc=", 6) || strstr(line, " pp_bc=") != NULL;
}

static void note_done(const char *root)
{
	char path[PATH_CAP];
	snprintf(path, sizeof path, "%s/" PP_RENAME_DONE, root);
	const int fd = open(path, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
	if (fd < 0) return;
	fsync(fd);
	close(fd);
}

int pp_rename_due(const char *root, const struct pp_roms *roms)
{
	char path[PATH_CAP];
	const int card = pp_gc_in_use();
	unsigned old = roms->renames;
	for (int i = 0; card && i < pp_system_count; i++)
		if (!pp_folder_moved(&pp_systems[i])) old &= ~(1u << i);
	snprintf(path, sizeof path, "%s/" PP_RENAME_DONE, root);
	if (!old && (card || access(path, F_OK) == 0)) return 0;
	if (trial_start() || !pp_rename_our_card()) return 0;
	if (go(root, 0)) return 1;
	if (!card && access(path, F_OK) != 0) note_done(root);
	return 0;
}

void pp_rename_run(const char *root)
{
	const uint64_t t0 = pp_now_ms();
	memset(&g, 0, sizeof g);
	go(root, 1);
	if (!g.failed && !pp_gc_in_use()) note_done(root);
	pp_log_event("names_rename", "moved=%d left=%d failed=%d ms=%llu", g.moved, g.left, g.failed, (unsigned long long)(pp_now_ms() - t0));
}
