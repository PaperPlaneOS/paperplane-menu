/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: saves and states by system (saves_layout.h). */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "folders.h"
#include "names_rename.h"
#include "pp.h"
#include "save_note.h"
#include "saves_layout.h"

#define PATH_CAP 4096

static int is_dir(const char *path)
{
	struct stat st;
	return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static void make_dir(const char *path)
{
	if (mkdir(path, 0755) != 0 && errno != EEXIST) pp_log("mkdir %s: %s", path, strerror(errno));
}

int pp_rom_stem(const char *rom, const char **file)
{
	const char *name = strrchr(rom, '/');
	name = name ? name + 1 : rom;
	const char *dot = strrchr(name, '.');
	*file = name;
	return dot && dot > name ? (int)(dot - name) : (int)strlen(name);
}

/* The time of the game's newest state in dir, or -1: none. */
static long long newest_state(const char *dir, const char *rom)
{
	const char *file;
	const size_t stem = (size_t)pp_rom_stem(rom, &file);
	long long best = -1;
	struct dirent *e;
	struct stat st;
	DIR *d = opendir(dir);
	if (!d) return -1;
	while ((e = readdir(d)))
		if (!strncasecmp(e->d_name, file, stem) && !strncmp(e->d_name + stem, ".state", 6) &&
		    fstatat(dirfd(d), e->d_name, &st, 0) == 0 && (long long)st.st_mtime > best)
			best = (long long)st.st_mtime;
	closedir(d);
	return best;
}

/* sys's own folder in Saves or States into own, the one from before into old: 1 while that one is there and ours. */
static int both_folders(const char *root, int states, const struct pp_system *sys, char *own, size_t len, char old[PATH_CAP])
{
	const char *parent = states ? "States" : "Saves";
	if (sys == &pp_supafaust) {
		snprintf(own, len, "%s/%s/" PP_SUPA_DIR, root, parent);
		return 0; /* Never migrate an old Snes9x folder into Supafaust. */
	}
	snprintf(own, len, "%s/%s/%s", root, parent, sys->folder);
	if (!pp_folder_moved(sys)) return 0;
	snprintf(old, PATH_CAP, "%s/%s/%s", root, parent, sys->key);
	return access(old, F_OK) == 0 && pp_rename_our_card();
}

int pp_saves_there(const char *root, const struct pp_system *sys, const char *rom)
{
	char own[PATH_CAP], old[PATH_CAP];
	const int both = both_folders(root, 0, sys, own, sizeof own, old);
	return pp_sn_there(own, sys, rom) || (both && pp_sn_there(old, sys, rom));
}

int pp_states_there(const char *root, const struct pp_system *sys, const char *rom)
{
	char own[PATH_CAP], old[PATH_CAP];
	const int both = both_folders(root, 1, sys, own, sizeof own, old);
	return newest_state(own, rom) >= 0 || (both && newest_state(old, rom) >= 0);
}

/* sys's folder in Saves or States for one of its games: its own; while the one from before is there
 * too, the one with the newer files of this game, so a save on both sides is never lost to the older. */
static void folder_for(const char *root, int states, const struct pp_system *sys, const char *rom, char *out, size_t len)
{
	char old[PATH_CAP];
	if (!both_folders(root, states, sys, out, len, old)) return;
	const long long a = !rom ? -1 : states ? newest_state(old, rom) : pp_sn_newest(old, sys, rom);
	const long long b = !rom ? -1 : states ? newest_state(out, rom) : pp_sn_newest(out, sys, rom);
	/* A game with nothing on either side: where the rest is, so that a return to the version before finds it too. */
	if (a > b || (a < 0 && b < 0 && access(out, F_OK) != 0 && (states || pp_rename_holds_ours(old)))) snprintf(out, len, "%s", old);
}

void pp_saves_path(const char *root, const struct pp_system *sys, const char *rom, char *out, size_t len)
{
	if (pp_system_saves_at_root(sys)) snprintf(out, len, "%s/Saves", root);
	else folder_for(root, 0, sys, rom, out, len);
}

int pp_saves_dirs(const char *root, const struct pp_system *sys, const char *rom, char *saves, size_t slen, char *states,
                  size_t stlen)
{
	char p[PATH_CAP];
	snprintf(p, sizeof p, "%s/Screenshots", root);
	make_dir(p);
	if (!sys) return -1;
	pp_saves_path(root, sys, rom, saves, slen);
	folder_for(root, 1, sys, rom, states, stlen);
	for (int i = 0; i < 2; i++) {
		const char *dir = i ? states : saves;
		if (is_dir(dir)) continue;
		snprintf(p, sizeof p, "%s/%s", root, i ? "States" : "Saves");
		make_dir(p);
		if (sys != &pp_supafaust && (!pp_system_saves_at_root(sys) || i)) pp_rename_finish(p, sys->folder);
		make_dir(dir);
		if (!is_dir(dir)) return -1;
	}
	return 0;
}

int pp_bios_own(const char *root, const struct pp_system *sys, char *out, size_t len)
{
	char dir[PATH_CAP];
	struct dirent *e;
	int files = 0;
	snprintf(out, len, "%s/Bios/%s", root, sys->key);
	/* The Dreamcast core's own Bios/dc is the same folder as Bios/DC on FAT and exFAT. */
	snprintf(dir, sizeof dir, "%s%s", out, strcmp(sys->key, "DC") ? "" : "/dc");
	DIR *d = opendir(dir);
	if (!d) return 0;
	while (!files && (e = readdir(d))) files = e->d_name[0] != '.';
	closedir(d);
	return files;
}

void pp_bios_dir(const char *root, const struct pp_system *sys, char *out, size_t len)
{
	if (sys) pp_rename_bios_finish(root, sys);
	if (!sys || !pp_bios_own(root, sys, out, len)) snprintf(out, len, "%s/Bios", root);
}

int pp_exit_state_path(const char *root, const struct pp_system *sys, const char *rom, int standalone, char *out,
                       size_t len)
{
	const char *name;
	char dir[PATH_CAP];
	const int stem = pp_rom_stem(rom, &name);
	if (!standalone) folder_for(root, 1, sys, rom, dir, sizeof dir);
	const int n = standalone ? snprintf(out, len, "%s/Saves/PSP/PPSSPP_STATE/%.*s.auto.ppst", root, stem, name)
	                         : snprintf(out, len, "%s/%.*s.state.auto", dir, stem, name);
	return n > 0 && (size_t)n < len ? 0 : -1;
}

/* ---- options files ---- */

/* The key of a "key = value" line: its length, or 0. */
static size_t key_len(const char *line, size_t n)
{
	size_t k = 0;
	while (k < n && line[k] != ' ' && line[k] != '=' && line[k] != '\t') k++;
	size_t e = k;
	while (e < n && (line[e] == ' ' || line[e] == '\t')) e++;
	return k && e < n && line[e] == '=' ? k : 0;
}

int pp_options_keep(const char *path, const char *line)
{
	size_t ln = strlen(line), lk = key_len(line, ln);
	if (!lk || line[ln - 1] != '\n') return -1;
	FILE *f = fopen(path, "rb");
	if (!f) return -1;
	char *text = NULL, *out = NULL;
	size_t len = 0, cap = 0;
	for (;;) {
		if (len + 4096 + 1 > cap) {
			cap = cap ? cap * 2 : 8192;
			char *t = realloc(text, cap);
			if (!t) { free(text); fclose(f); return -1; }
			text = t;
		}
		size_t n = fread(text + len, 1, cap - len - 1, f);
		len += n;
		if (n == 0) break;
	}
	int bad = ferror(f);
	fclose(f);
	if (bad) { free(text); return -1; }
	text[len] = 0;
	/* Every line of the key: kept when it is this line exactly and the only one. */
	int same = 0, other = 0;
	for (size_t at = 0; at < len;) {
		size_t end = at;
		while (end < len && text[end] != '\n') end++;
		size_t k = key_len(text + at, end - at);
		if (k == lk && !strncmp(text + at, line, lk)) {
			if (end - at == ln - 1 && !strncmp(text + at, line, ln - 1)) same++;
			else other++;
		}
		at = end + 1;
	}
	if (same == 1 && !other) { free(text); return 0; }
	out = malloc(len + ln + 2);
	if (!out) { free(text); return -1; }
	size_t o = 0;
	for (size_t at = 0; at < len;) {
		size_t end = at;
		while (end < len && text[end] != '\n') end++;
		size_t k = key_len(text + at, end - at);
		if (!(k == lk && !strncmp(text + at, line, lk))) {
			memcpy(out + o, text + at, end - at);
			o += end - at;
			out[o++] = '\n';
		}
		at = end + 1;
	}
	memcpy(out + o, line, ln);
	o += ln;
	free(text);
	char tmp[PATH_CAP];
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644), ok = fd >= 0;
	ok = ok && write(fd, out, o) == (ssize_t)o && fsync(fd) == 0;
	if (fd >= 0) close(fd);
	free(out);
	if (!ok || pp_rename_synced(tmp, path) != 0) { unlink(tmp); return -1; }
	return 1;
}
