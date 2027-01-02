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
#include "gamescard.h"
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

size_t pp_state_stem(const char *name)
{
	size_t stem = 0;
	for (const char *p = name; name[0] != '.' && (p = strstr(p, ".state")); p += 6) {
		const char *end = p + 6;
		while (*end >= '0' && *end <= '9') end++;
		if (!*end || *end == '.') stem = (size_t)(p - name);
	}
	return stem;
}

static int is_kept(const char *name)
{
	const size_t n = strlen(name), k = strlen(PP_STATE_KEPT);
	return n > k && !strcmp(name + n - k, PP_STATE_KEPT);
}

/* The time of the game's newest state in dir; 0 with only one that did not load, -1: none. */
static long long newest_state(const char *dir, const char *rom)
{
	const char *file;
	char name[1024];
	const size_t stem = (size_t)pp_rom_stem(rom, &file);
	long long best = -1;
	struct dirent *e;
	struct stat st;
	DIR *d = opendir(dir);
	if (!d) return -1;
	while ((e = readdir(d))) {
		if (strncasecmp(e->d_name, file, stem) || pp_state_stem(e->d_name) != stem) continue;
		/* By the game's own spelling: on ext4 a name in another case is another game's. */
		if (snprintf(name, sizeof name, "%.*s%s", (int)stem, file, e->d_name + stem) >= (int)sizeof name || fstatat(dirfd(d), name, &st, 0) != 0) continue;
		const long long t = is_kept(e->d_name) ? 0 : (long long)st.st_mtime;
		if (t > best) best = t;
	}
	closedir(d);
	return best;
}

/* sys's own folder in Saves or States into own, the one from before into old: 1 while that one is there and ours. On an
 * ext4 games card GBA is another folder than gba. */
static int both_folders(const char *root, int states, const struct pp_system *sys, char *own, size_t len, char old[PATH_CAP])
{
	const char *parent = states ? "States" : "Saves";
	snprintf(own, len, "%s/%s/%s", root, parent, sys->folder);
	const int moved = pp_folder_moved(sys);
	if (!moved && !pp_gc_in_use()) return 0;
	snprintf(old, PATH_CAP, "%s/%s/%s", root, parent, sys->key);
	return access(old, F_OK) == 0 && (moved || !pp_same_file(own, old)) && pp_rename_our_card();
}

int pp_saves_there(const char *root, const struct pp_system *sys, const char *rom)
{
	char own[PATH_CAP], old[PATH_CAP];
	const int both = both_folders(root, 0, sys, own, sizeof own, old);
	return pp_sn_there(own, sys, rom) || (both && pp_sn_there(old, sys, rom));
}

static const char *core_of(const struct pp_system *sys, const struct pp_emulator *emu) { return emu && emu->core ? emu->core : sys->core; }

/* The folder of core's states, and the ones where they may be loose, the one from before the last: their number. */
#define LOOSE_MAX 2
static int state_folders(const char *root, const struct pp_system *sys, const char *core, char *own, size_t len, char loose[LOOSE_MAX][PATH_CAP])
{
	const char *was = pp_loose_core(sys->key);
	int n = 0;
	snprintf(own, len, "%s/States/%s/%s", root, sys->folder, pp_core_name(core));
	if (core && was && !strcmp(core, was)) n = 1 + both_folders(root, 1, sys, loose[0], PATH_CAP, loose[1]);
	return n;
}

int pp_states_there(const char *root, const struct pp_system *sys, const char *rom)
{
	char dir[PATH_CAP], loose[LOOSE_MAX][PATH_CAP];
	const struct pp_emulator *e = pp_emu_row(sys->key, 0);
	const int n = state_folders(root, sys, pp_loose_core(sys->key), dir, sizeof dir, loose);
	for (int i = 0; i < n; i++)
		if (newest_state(loose[i], rom) >= 0) return 1;
	if (newest_state(dir, rom) >= 0) return 1;
	for (int i = 0; e || !i; e = pp_emu_row(sys->key, ++i)) {
		state_folders(root, sys, core_of(sys, e), dir, sizeof dir, loose);
		if (newest_state(dir, rom) >= 0) return 1;
	}
	return 0;
}

/* The states of rom in core: its folder, or while the game's newest is loose, where that one is. */
static void states_path(const char *root, const struct pp_system *sys, const char *core, const char *rom, char *out, size_t len)
{
	char loose[LOOSE_MAX][PATH_CAP];
	const int n = state_folders(root, sys, core, out, len, loose);
	long long best = 0;
	int at = -1;
	for (int i = 0; rom && i < n; i++) {
		const long long t = newest_state(loose[i], rom);
		if (t <= best) continue;
		best = t;
		at = i;
	}
	if (at >= 0 && best > newest_state(out, rom)) snprintf(out, len, "%s", loose[at]);
	/* No state yet, and only the folder from before: it is renamed whole, which it can't be once the other is there. */
	else if (at < 0 && n == 2 && access(loose[0], F_OK) != 0) snprintf(out, len, "%s", loose[1]);
}

int pp_state_follow(const char *root, const struct pp_system *sys, const struct pp_emulator *emu, char *path, size_t len)
{
	char dir[LOOSE_MAX + 1][PATH_CAP], now[PATH_CAP];
	struct stat st;
	const char *core = core_of(sys, emu), *was = pp_loose_core(sys->key), *file = strrchr(path, '/');
	if (pp_emu_standalone(emu) || !core || !was || strcmp(core, was) || !file) return 0;
	const size_t at = (size_t)(file - path);
	const int n = 1 + state_folders(root, sys, core, dir[0], PATH_CAP, dir + 1);
	long long best = stat(path, &st) == 0 ? (long long)st.st_mtime : -1;
	int found = -1;
	for (int i = 0; i < n; i++) {
		if (strlen(dir[i]) == at && !strncmp(dir[i], path, at)) continue;
		if (snprintf(now, sizeof now, "%s%s", dir[i], file) >= (int)sizeof now || stat(now, &st) != 0 || (long long)st.st_mtime <= best) continue;
		best = (long long)st.st_mtime;
		found = i;
	}
	if (found < 0 || snprintf(now, sizeof now, "%s%s", dir[found], file) >= (int)len) return 0;
	memcpy(path, now, strlen(now) + 1);
	return 1;
}

/* sys's save folder for one of its games: its own; while the one from before is there too, the one with the newer files
 * of this game, so a save on both sides is never lost to the older. */
void pp_saves_path(const char *root, const struct pp_system *sys, const char *rom, char *out, size_t len)
{
	char old[PATH_CAP];
	if (pp_system_saves_at_root(sys)) {
		snprintf(out, len, "%s/Saves", root);
		return;
	}
	if (!both_folders(root, 0, sys, out, len, old)) return;
	const long long a = rom ? pp_sn_newest(old, sys, rom) : -1, b = rom ? pp_sn_newest(out, sys, rom) : -1;
	/* A game with nothing on either side: where the rest is, so that a return to the version before finds it too. */
	if (a > b || (a < 0 && b < 0 && access(out, F_OK) != 0 && pp_rename_holds_ours(old))) snprintf(out, len, "%s", old);
}

int pp_saves_dirs(const char *root, const struct pp_system *sys, const struct pp_emulator *emu, const char *rom, char *saves,
                  size_t slen, char *states, size_t stlen)
{
	char p[PATH_CAP];
	snprintf(p, sizeof p, "%s/Screenshots", root);
	make_dir(p);
	if (!sys) return -1;
	pp_saves_path(root, sys, rom, saves, slen);
	if (states) states_path(root, sys, core_of(sys, emu), rom, states, stlen);
	for (int i = 0; i < 1 + (states != NULL); i++) {
		const char *dir = i ? states : saves;
		if (is_dir(dir)) continue;
		snprintf(p, sizeof p, "%s/%s", root, i ? "States" : "Saves");
		make_dir(p);
		if ((!pp_system_saves_at_root(sys) || i) && pp_rename_finish(p, sys->folder) && i) states_path(root, sys, core_of(sys, emu), rom, states, stlen);
		if (i) {
			snprintf(p, sizeof p, "%s/States/%s", root, sys->folder);
			make_dir(p);
		}
		make_dir(dir);
		if (!is_dir(dir)) return -1;
	}
	return 0;
}

int pp_bios_own(const char *root, const struct pp_system *sys, char *out, size_t len)
{
	char dir[PATH_CAP];
	struct dirent *e;
	const char *folder = pp_system_bios_folder(sys);
	int files = 0;
	snprintf(out, len, "%s/Bios/%s", root, folder ? folder : sys->key);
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

int pp_exit_state_path(const char *root, const struct pp_system *sys, const struct pp_emulator *emu, const char *rom, char *out,
                       size_t len)
{
	const char *name;
	char dir[PATH_CAP];
	const int stem = pp_rom_stem(rom, &name), standalone = pp_emu_standalone(emu);
	if (!standalone) states_path(root, sys, core_of(sys, emu), rom, dir, sizeof dir);
	const int n = standalone ? snprintf(out, len, "%s/Saves/PSP/PPSSPP_STATE/%.*s.auto.ppst", root, stem, name)
	                         : snprintf(out, len, "%s/%.*s.state.auto", dir, stem, name);
	return n > 0 && (size_t)n < len ? 0 : -1;
}

/* from as to on another filesystem, with its time. */
static int copy_state(const char *from, const char *to, const struct stat *st)
{
	char tmp[PATH_CAP], buf[16 * 1024];
	const struct timespec times[2] = { { .tv_sec = st->st_mtime }, { .tv_sec = st->st_mtime } };
	ssize_t n = -1;
	if (snprintf(tmp, sizeof tmp, "%s.tmp", to) >= (int)sizeof tmp) return -1;
	const int in = open(from, O_RDONLY | O_CLOEXEC), out = in >= 0 ? open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644) : -1;
	while (out >= 0 && (n = read(in, buf, sizeof buf)) > 0)
		if (write(out, buf, (size_t)n) != n) {
			n = -1;
			break;
		}
	int ok = n == 0;
	if (in >= 0) close(in);
	if (out < 0) return -1;
	ok = ok && futimens(out, times) == 0 && fsync(out) == 0;
	if (close(out) != 0) ok = 0;
	if (ok && pp_rename_synced(tmp, to) == 0) return unlink(from);
	unlink(tmp);
	return -1;
}

int pp_state_move(const char *from, const char *to)
{
	struct stat st;
	if (rename(from, to) == 0) return 0;
	return errno == EXDEV && stat(from, &st) == 0 ? copy_state(from, to, &st) : -1;
}

int pp_state_keep(const char *state, const char *exit_state)
{
	char to[PATH_CAP];
	struct stat st, kept;
	if (snprintf(to, sizeof to, "%s" PP_STATE_KEPT, exit_state) >= (int)sizeof to || stat(state, &st) != 0) return -1;
	if (stat(to, &kept) == 0 && kept.st_mtime > st.st_mtime) return 1;
	if (pp_state_move(state, to) == 0) return 0;
	pp_log("keep %s: %s", to, strerror(errno));
	return -1;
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
