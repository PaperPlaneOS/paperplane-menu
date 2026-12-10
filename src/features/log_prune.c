/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: rotation of its own logs on GAMES (log_prune.h).
 *
 * Its own file, linked after the rest, so that log.c, which runs before the first frame, keeps
 * its bytes and its place in the binary. */
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "log_prune.h"
#include "pp.h"

/* boot-<digits>.txt, the whole name, up to 9 digits: sets *no. Anything else is not one of
 * the menu's logs and is never touched. */
static int log_name_no(const char *name, unsigned long *no)
{
	const char *p = name + 5;
	unsigned long v = 0;
	int digits = 0;
	if (strncmp(name, "boot-", 5)) return 0;
	while (*p >= '0' && *p <= '9') {
		if (++digits > 9) return 0;
		v = v * 10 + (unsigned long)(*p++ - '0');
	}
	if (!digits || strcmp(p, ".txt")) return 0;
	*no = v;
	return 1;
}

struct log_file {
	unsigned long no;
	char name[24];
};

static int by_no(const void *a, const void *b)
{
	unsigned long x = ((const struct log_file *)a)->no, y = ((const struct log_file *)b)->no;
	return x < y ? -1 : x > y;
}

int pp_log_prune_dir(const char *dir, long current, int keep, int max_remove)
{
	struct log_file *f = NULL;
	size_t n = 0, cap = 0;
	DIR *d = opendir(dir);
	if (!d) return -1;
	struct dirent *e;
	while ((e = readdir(d))) {
		unsigned long no;
		if (strlen(e->d_name) >= sizeof f->name || !log_name_no(e->d_name, &no)) continue;
		if (n == cap) {
			size_t c = cap ? cap * 2 : 256;
			struct log_file *g = realloc(f, c * sizeof *f);
			if (!g) break;
			f = g;
			cap = c;
		}
		f[n].no = no;
		snprintf(f[n].name, sizeof f[n].name, "%s", e->d_name);
		n++;
	}
	closedir(d);
	if (!n) { free(f); return 0; }
	qsort(f, n, sizeof *f, by_no);

	/* This boot's file is always kept and is one of the keep; of the others, the newest by
	 * number up to keep in all. floor_no: the lowest number kept; everything below it goes. */
	size_t distinct = 0, i, want = keep > 0 ? (size_t)keep : 0;
	int have_current = 0;
	for (i = 0; i < n; i++) have_current |= current >= 0 && f[i].no == (unsigned long)current;
	if (have_current && want) want--;
	unsigned long floor_no = 0;
	i = n;
	while (want && i-- > 0) {
		if (current >= 0 && f[i].no == (unsigned long)current) continue;
		if (i + 1 < n && f[i].no == f[i + 1].no) continue;
		if (++distinct == want) { floor_no = f[i].no; break; }
	}
	int removed = 0;
	if (want && distinct == want) {
		char path[512];
		for (i = 0; i < n && f[i].no < floor_no && removed < max_remove; i++) {
			if (current >= 0 && f[i].no == (unsigned long)current) continue;
			snprintf(path, sizeof path, "%s/%s", dir, f[i].name);
			if (unlink(path) == 0) removed++;
		}
	}
	free(f);
	return removed;
}

void pp_log_prune(const char *games_root)
{
	char dir[400], path[512], buf[32];
	long current = -1;
	uint64_t t0 = pp_now_ms();
	snprintf(dir, sizeof dir, "%s/PaperPlane/logs", games_root);
	/* This boot's number: log.c's next_boot_no wrote it there before this boot's first flush. */
	snprintf(path, sizeof path, "%s/boot_count.txt", dir);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd >= 0) {
		ssize_t r = read(fd, buf, sizeof buf - 1);
		close(fd);
		if (r > 0) { buf[r] = 0; current = atol(buf); }
	}
	if (current <= 0) current = -1;
	int removed = pp_log_prune_dir(dir, current, PP_LOG_KEEP, PP_LOG_PRUNE_MAX);
	pp_log_event("log_prune", "removed=%d keep=%d current=%ld ms=%llu", removed, PP_LOG_KEEP, current,
	             (unsigned long long)(pp_now_ms() - t0));
}
