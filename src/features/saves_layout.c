/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: saves and states by system (saves_layout.h). */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "pp.h"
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

void pp_saves_path(const char *root, const struct pp_system *sys, char *out, size_t len)
{
	if (pp_system_saves_at_root(sys)) snprintf(out, len, "%s/Saves", root);
	else snprintf(out, len, "%s/Saves/%s", root, sys->folder);
}

int pp_rom_stem(const char *rom, const char **file)
{
	const char *name = strrchr(rom, '/');
	name = name ? name + 1 : rom;
	const char *dot = strrchr(name, '.');
	*file = name;
	return dot && dot > name ? (int)(dot - name) : (int)strlen(name);
}

int pp_saves_dirs(const char *root, const struct pp_system *sys, char *saves, size_t slen, char *states, size_t stlen)
{
	char p[PATH_CAP];
	snprintf(p, sizeof p, "%s/Screenshots", root);
	make_dir(p);
	if (!sys) return -1;
	snprintf(p, sizeof p, "%s/Saves", root);
	make_dir(p);
	snprintf(p, sizeof p, "%s/States", root);
	make_dir(p);
	pp_saves_path(root, sys, saves, slen);
	snprintf(states, stlen, "%s/States/%s", root, sys->folder);
	make_dir(saves);
	make_dir(states);
	return is_dir(saves) && is_dir(states) ? 0 : -1;
}

int pp_exit_state_path(const char *root, const struct pp_system *sys, const char *rom, int standalone, char *out,
                       size_t len)
{
	const char *name;
	const int stem = pp_rom_stem(rom, &name);
	const int n = standalone ? snprintf(out, len, "%s/Saves/PSP/PPSSPP_STATE/%.*s.auto.ppst", root, stem, name)
	                         : snprintf(out, len, "%s/States/%s/%.*s.state.auto", root, sys->folder, stem, name);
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
