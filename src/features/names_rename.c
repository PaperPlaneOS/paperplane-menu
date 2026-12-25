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
#include "netapps.h"
#include "pp.h"
#include "resume.h"
#include "saves_layout.h"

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

static void step(void)
{
#ifdef PP_HOST
	static int steps;
	const char *cut = getenv("PP_RENAME_STOP"); /* tests: the power goes before this one */
	if (cut && steps++ == atoi(cut)) _exit(77);
#endif
}

static int move(const char *from, const char *to)
{
	step();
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
	char from[PATH_CAP], cut[PATH_CAP + 20], to[PATH_CAP], to_marker[PATH_CAP + 40];
	snprintf(from, sizeof from, "%s/%s", parent, name);
	snprintf(to, sizeof to, "%s/%s", parent, sys->folder);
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
	if (both && rmdir(to) != 0) {
		/* A folder Syncthing shares by itself: without its marker it stops, else what leaves it counts as deleted. */
		snprintf(cut, sizeof cut, "%s/.stfolder", from);
		snprintf(to_marker, sizeof to_marker, "%s/.stfolder" PP_RENAME_CUT, from);
		if (there(cut)) move(cut, to_marker);
		merge(from, to, &stay, 0, 1);
	} else {
		move(from, to);
	}
	names_free(&stay);
	if (!there(from)) {
		g.moved++;
	} else {
		g.left++;
		pp_log("%s: some of it is in %s too and stays", from, sys->folder);
	}
	return n;
}

/* ---- Bios ---- */

static int equal(const char *a, const char *b)
{
	char x[4096], y[4096];
	size_t n = 1;
	FILE *f = fopen(a, "re"), *h = fopen(b, "re");
	int same = f && h;
	while (same && n) {
		n = fread(x, 1, sizeof x, f);
		same = fread(y, 1, sizeof y, h) == n && !memcmp(x, y, n) && !ferror(f) && !ferror(h);
	}
	if (f) fclose(f);
	if (h) fclose(h);
	return same;
}

/* 1 when something in from is in to as well, and not the same. drop: what is the same goes. */
static int differs(const char *from, const char *to, int depth, int drop)
{
	char a[PATH_CAP], b[PATH_CAP];
	struct stat self, sa, sb;
	struct names l;
	int d = 0;
	if (lstat(from, &self) != 0) return 0;
	names_read(from, &l);
	for (size_t i = 0; i < l.n && (drop || !d); i++) {
		if (snprintf(a, sizeof a, "%s/%s", from, l.v[i]) >= (int)sizeof a || snprintf(b, sizeof b, "%s/%s", to, l.v[i]) >= (int)sizeof b) {
			d = 1;
			continue;
		}
		if (lstat(a, &sa) != 0 || lstat(b, &sb) != 0) continue;
		if (S_ISDIR(sa.st_mode) && S_ISDIR(sb.st_mode)) {
			/* Bios/DC/dc's place, Bios/dc, is Bios/DC on FAT and exFAT. */
			if (sb.st_ino != self.st_ino || sb.st_dev != self.st_dev) d |= depth == DEPTH_MAX || differs(a, b, depth + 1, drop);
		} else if (l.v[i][0] != '.' /* a computer's .DS_Store */ &&
		           (!S_ISREG(sa.st_mode) || !S_ISREG(sb.st_mode) || sa.st_size != sb.st_size || !equal(a, b))) {
			d = 1;
		} else if (drop) {
			step();
			unlink(a);
		}
	}
	names_free(&l);
	return d;
}

static void bios_cut(const char *root, const struct pp_system *sys, char *cut, size_t len)
{
	snprintf(cut, len, "%s/Bios/%s" PP_RENAME_CUT, root, sys->key);
}

static void bios_up(const char *root, const char *cut)
{
	char top[PATH_CAP];
	struct names stay = { 0 };
	snprintf(top, sizeof top, "%s/Bios", root);
	differs(cut, top, 0, 1);
	merge(cut, top, &stay, 0, 1);
	names_free(&stay);
}

void pp_rename_bios_finish(const char *root, const struct pp_system *sys)
{
	char cut[PATH_CAP];
	bios_cut(root, sys, cut, sizeof cut);
	if (there(cut)) bios_up(root, cut);
}

static int bios(const char *root, int act)
{
	char top[PATH_CAP], from[PATH_CAP], cut[PATH_CAP];
	struct names l, stay = { 0 };
	int n = 0;
	snprintf(top, sizeof top, "%s/Bios", root);
	names_read(top, &l);
	for (size_t i = 0; i < l.n && !(n && !act); i++) {
		const int was_cut = is_cut(l.v[i]);
		const struct pp_system *sys = pp_systems;
		while (sys < pp_systems + pp_system_count && strcasecmp(l.v[i], sys->key)) sys++;
		if (sys == pp_systems + pp_system_count || !sys->core || pp_system_dir(sys)) continue;
		bios_cut(root, sys, cut, sizeof cut);
		if (was_cut) {
			/* A file put in Bios since keeps its namesake here, for good. */
			if (!act) n += merge(cut, top, &stay, 0, 0) || !differs(cut, top, 0, 0);
			else bios_up(root, cut);
			names_free(&stay);
			continue;
		}
		if (!pp_bios_own(root, sys, from, sizeof from)) continue;
		if (differs(from, top, 0, 0)) {
			g.left += act;
			pp_log("%s: a file differs from the one in Bios: the folder stays in use", from);
			continue;
		}
		n++;
		if (!act || move(from, cut) != 0) continue;
		pp_resume_sync_games(top); /* before a file leaves it */
		bios_up(root, cut);
		g.moved++;
	}
	names_free(&l);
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
	for (size_t t = 0; t < 3 && !(n && !act); t++) {
		if (t == 2 && (n += bios(root, act)) && !act) break;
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
	if (trial_start() || pp_netapp_read(PP_NET_SYNCTHING) || !pp_rename_our_card()) return 0;
	if (go(root, 0)) return 1;
	if (!card && access(path, F_OK) != 0) note_done(root);
	return 0;
}

void pp_rename_run(const char *root)
{
	const uint64_t t0 = pp_now_ms();
	/* A start of it from here on waits for the hold's end (netapps.h). */
	pp_netapps_card_stop();
	if (pp_netapp_read(PP_NET_SYNCTHING)) return;
	memset(&g, 0, sizeof g);
	go(root, 1);
	if (!g.failed && !pp_gc_in_use()) note_done(root);
	pp_log_event("names_rename", "moved=%d left=%d failed=%d ms=%llu", g.moved, g.left, g.failed, (unsigned long long)(pp_now_ms() - t0));
}
