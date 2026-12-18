/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: Settings > General > Diagnostic logs (diag_logs.h).
 *
 * Linked with the logs' code (Makefile SRC_LOGS): the worker runs it, never before the first frame. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "diag_logs.h"
#include "pp.h"
#include "testlog.h"

extern char **environ;

static int g_games; /* this menu's games so far: the <game> in a log's name */

int pp_diag_on(void) { return atomic_load(&pp_diag_flag); }

static void run_file(char *out, size_t len)
{
	snprintf(out, len, "%s/diag", pp_env("PAPERPLANE_RUN", "/run/paperplane"));
}

/* PaperPlane's "logger.sh wake diag": its logger started (in a session of its own) or woken, so the record is written
 * now. It returns at once; waited for here, so nothing is left to reap. 0, or an errno. */
static int wake_logger(void)
{
	char path[300];
	snprintf(path, sizeof path, "%s/logger.sh", pp_env("PAPERPLANE_LIB", "/lib/paperplane"));
	posix_spawn_file_actions_t fa;
	posix_spawn_file_actions_init(&fa);
	for (int fd = 0; fd < 3; fd++) posix_spawn_file_actions_addopen(&fa, fd, "/dev/null", O_RDWR, 0);
	char *argv[] = { path, (char *)"wake", (char *)"diag", NULL };
	pid_t pid;
	int err = posix_spawn(&pid, path, &fa, NULL, argv, environ);
	posix_spawn_file_actions_destroy(&fa);
	if (err) return err;
	while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
	return 0;
}

void pp_diag_apply(const char *games_root, int on, int wake)
{
	char path[300], tmp[320], line[24];
	on = on && !pp_testlog;
	run_file(path, sizeof path);
	if (!on) {
		if (atomic_exchange(&pp_diag_flag, 0)) {
			unlink(path);
			pp_log_event("diag_logs", "on=0");
		}
		return;
	}
	if (atomic_load(&pp_diag_flag)) return;
	/* Written whole under another name, then renamed: the logger never reads half a number. */
	int n = snprintf(line, sizeof line, "%d\n", pp_log_boot_no(games_root));
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	int ok = fd >= 0 && write(fd, line, (size_t)n) == n;
	if (fd >= 0) close(fd);
	if (!ok || rename(tmp, path) < 0) {
		pp_log_event("diag_logs", "on=1 run_file=failed errno=%d", errno);
		unlink(tmp);
		return;
	}
	atomic_store(&pp_diag_flag, 1);
	if (wake) pp_log_event("diag_logs", "on=1 wake_rc=%d", wake_logger());
	else pp_log_event("diag_logs", "on=1");
}

/* <emulator>-<boot>-<game>.txt with the two known emulators, each number up to 9 digits: sets *boot and *game. */
static int game_log_name(const char *name, unsigned long *boot, unsigned long *game)
{
	static const char *const emus[] = { "retroarch-", "ppsspp-" };
	const char *p = NULL;
	for (size_t i = 0; i < sizeof emus / sizeof emus[0] && !p; i++)
		if (!strncmp(name, emus[i], strlen(emus[i]))) p = name + strlen(emus[i]);
	if (!p) return 0;
	unsigned long v[2] = { 0, 0 };
	for (int k = 0; k < 2; k++) {
		int digits = 0;
		while (*p >= '0' && *p <= '9') {
			if (++digits > 9) return 0;
			v[k] = v[k] * 10 + (unsigned long)(*p++ - '0');
		}
		if (!digits || *p++ != (k ? '.' : '-')) return 0;
	}
	if (strcmp(p, "txt")) return 0;
	*boot = v[0];
	*game = v[1];
	return 1;
}

struct game_log {
	unsigned long boot, game;
	char name[48];
};

static int by_age(const void *a, const void *b)
{
	const struct game_log *x = a, *y = b;
	if (x->boot != y->boot) return x->boot < y->boot ? -1 : 1;
	return x->game < y->game ? -1 : x->game > y->game;
}

int pp_diag_prune_games(const char *dir, int keep)
{
	struct game_log *f = NULL;
	size_t n = 0, cap = 0;
	DIR *d = opendir(dir);
	if (!d) return -1;
	struct dirent *e;
	while ((e = readdir(d))) {
		unsigned long boot, game;
		if (strlen(e->d_name) >= sizeof f->name || !game_log_name(e->d_name, &boot, &game)) continue;
		if (n == cap) {
			size_t c = cap ? cap * 2 : 32;
			struct game_log *g = realloc(f, c * sizeof *f);
			if (!g) break;
			f = g;
			cap = c;
		}
		f[n].boot = boot;
		f[n].game = game;
		snprintf(f[n].name, sizeof f[n].name, "%s", e->d_name);
		n++;
	}
	closedir(d);
	int removed = 0;
	if (keep < 0) keep = 0;
	if (n > (size_t)keep) {
		char path[512];
		qsort(f, n, sizeof *f, by_age);
		for (size_t i = 0; i < n - (size_t)keep; i++) {
			snprintf(path, sizeof path, "%s/%s", dir, f[i].name);
			if (unlink(path) == 0) removed++;
		}
	}
	free(f);
	return removed;
}

/* The last PP_DIAG_GAME_LOG_MAX bytes of src into dst, under a temporary name, then renamed and synced. 0 or -1. */
static int copy_tail(const char *src, const char *dst)
{
	static char buf[65536];
	char tmp[600];
	int in = open(src, O_RDONLY | O_CLOEXEC);
	if (in < 0) return -1;
	struct stat st;
	if (fstat(in, &st) == 0 && st.st_size > PP_DIAG_GAME_LOG_MAX) lseek(in, st.st_size - PP_DIAG_GAME_LOG_MAX, SEEK_SET);
	snprintf(tmp, sizeof tmp, "%s.tmp", dst);
	int out = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (out < 0) { close(in); return -1; }
	ssize_t r;
	int ok = 1;
	while ((r = read(in, buf, sizeof buf)) > 0)
		if (write(out, buf, (size_t)r) != r) { ok = 0; break; }
	if (r < 0) ok = 0;
	fsync(out);
	close(out);
	close(in);
	if (!ok || pp_rename_synced(tmp, dst) < 0) { unlink(tmp); return -1; }
	return 0;
}

/* ports/<name>-<boot>-<game>.txt: sets *boot and *game, the two numbers before ".txt" (a port's name may hold '-' and
 * digits), each up to 9 digits, the name at least one character. */
static int port_log_name(const char *name, unsigned long *boot, unsigned long *game)
{
	size_t n = strlen(name);
	if (n < 9 || strcmp(name + n - 4, ".txt")) return 0;
	const char *p = name + n - 4;
	unsigned long v[2];
	for (int k = 1; k >= 0; k--) {
		const char *end = p;
		while (p > name && p[-1] >= '0' && p[-1] <= '9') p--;
		if (p == end || end - p > 9 || p == name || p[-1] != '-') return 0;
		v[k] = strtoul(p, NULL, 10);
		p--;
	}
	if (p == name) return 0;
	*boot = v[0];
	*game = v[1];
	return 1;
}

int pp_diag_prune_ports(const char *dir, int keep)
{
	struct { unsigned long boot, game; char name[300]; } *f = NULL;
	size_t n = 0, cap = 0;
	DIR *d = opendir(dir);
	if (!d) return -1;
	struct dirent *e;
	while ((e = readdir(d))) {
		unsigned long boot, game;
		if (strlen(e->d_name) >= sizeof f->name || !port_log_name(e->d_name, &boot, &game)) continue;
		if (n == cap) {
			size_t c = cap ? cap * 2 : 32;
			void *g = realloc(f, c * sizeof *f);
			if (!g) break;
			f = g;
			cap = c;
		}
		f[n].boot = boot;
		f[n].game = game;
		snprintf(f[n].name, sizeof f[n].name, "%s", e->d_name);
		n++;
	}
	closedir(d);
	int removed = 0;
	if (keep < 0) keep = 0;
	while (n > (size_t)keep) { /* the oldest, by boot then game, one at a time: a few files at most */
		size_t o = 0;
		for (size_t i = 1; i < n; i++)
			if (f[i].boot < f[o].boot || (f[i].boot == f[o].boot && f[i].game < f[o].game)) o = i;
		char path[600];
		snprintf(path, sizeof path, "%s/%s", dir, f[o].name);
		if (unlink(path) == 0) removed++;
		f[o] = f[--n];
	}
	free(f);
	return removed;
}

void pp_diag_port_log(const char *games_root, const char *name)
{
	if (!pp_diag_or_test()) return;
	char dir[400], src[720], dst[760];
	uint64_t t0 = pp_now_ms();
	snprintf(dir, sizeof dir, "%s/PaperPlane/logs/ports", games_root);
	snprintf(src, sizeof src, "%s/%s.txt", dir, name);
	g_games++;
	snprintf(dst, sizeof dst, "%s/%s-%05d-%d.txt", dir, name, pp_log_boot_no(games_root), g_games);
	int rc = copy_tail(src, dst);
	int removed = pp_diag_prune_ports(dir, PP_DIAG_GAMES_KEEP);
	pp_log_event("diag_port_log", "game=%d rc=%d removed=%d ms=%llu", g_games, rc, removed,
	             (unsigned long long)(pp_now_ms() - t0));
}

void pp_diag_game_log(const char *games_root, const char *src, const char *emulator)
{
	if (!pp_diag_on()) return;
	char dir[400], dst[600];
	uint64_t t0 = pp_now_ms();
	snprintf(dir, sizeof dir, "%s/PaperPlane/logs", games_root);
	g_games++;
	snprintf(dst, sizeof dst, "%s/%s-%05d-%d.txt", dir, emulator, pp_log_boot_no(games_root), g_games);
	int rc = copy_tail(src, dst);
	int removed = pp_diag_prune_games(dir, PP_DIAG_GAMES_KEEP);
	pp_log_event("diag_game_log", "emulator=%s game=%d rc=%d removed=%d ms=%llu", emulator, g_games, rc, removed,
	             (unsigned long long)(pp_now_ms() - t0));
}
