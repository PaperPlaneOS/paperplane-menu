/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: timing and event log.
 *
 * Every line goes to stdout at once. PaperPlane sends a frontend's stdout to
 * /run/paperplane/frontend.log, on tmpfs, and copies its last 64 KiB into its boot record. Lines also collect in
 * memory, and the worker copies them to GAMES/PaperPlane/logs/boot-NNNNN.txt, numbered like PaperPlane's records: up
 * to 256 KiB, and on a test boot (pp_testlog=1) up to LOG_TEST_MAX, the memory taken as the lines come. */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "pp.h"
#include "synced.h"
#include "testlog.h"

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
#define LOG_TEST_MAX (32u * 1024 * 1024)
static char g_buf0[256 * 1024];
static char *g_buf = g_buf0;
static size_t g_cap = sizeof g_buf0;
static size_t g_used;
static int g_test_room;  /* a test boot: the buffer grows up to LOG_TEST_MAX */
static size_t g_written;
static size_t g_base; /* bytes dropped from the front, so host offsets stay valid */

/* Weak: some checks link this file without testlog.c. */
extern atomic_int pp_diag_flag __attribute__((weak));
static int diag_on(void) { return &pp_diag_flag != NULL && atomic_load(&pp_diag_flag); }
static int g_boot_no = -1;

uint64_t pp_now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

const char *pp_env(const char *name, const char *fallback)
{
	const char *v = getenv(name);
	return v && *v ? v : fallback;
}

static int sync_path(const char *path)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	int r = fsync(fd);
	int e = errno;
	close(fd);
	errno = e;
	return r;
}

int pp_rename_synced(const char *from, const char *to)
{
	char dir[1024];
	const char *slash = strrchr(to, '/');
	if (rename(from, to) < 0) return -1;
	if (!slash) snprintf(dir, sizeof dir, ".");
	else if ((size_t)(slash - to) >= sizeof dir) { errno = ENAMETOOLONG; return -1; }
	else snprintf(dir, sizeof dir, "%.*s", slash == to ? 1 : (int)(slash - to), to);
	return sync_path(to) < 0 || sync_path(dir) < 0 ? -1 : 0;
}

int pp_mkdir_synced(const char *path)
{
	char parent[4200];
	const char *slash = strrchr(path, '/');
	if (mkdir(path, 0755) < 0) return -1;
	snprintf(parent, sizeof parent, "%.*s", slash ? (int)(slash - path) : 1, slash ? path : ".");
	sync_path(parent);
	return 0;
}

static void emit(const char *line, size_t n)
{
	if (write(1, line, n) < 0) { /* stdout gone: the buffer still has it */ }
	pthread_mutex_lock(&g_lock);
	if (g_used + n > g_cap && g_test_room && g_cap < LOG_TEST_MAX) { /* a test boot: twice the room, up to its most */
		const size_t cap = g_cap * 2 < LOG_TEST_MAX ? g_cap * 2 : LOG_TEST_MAX;
		char *buf = malloc(cap);
		if (buf) {
			memcpy(buf, g_buf, g_used);
			if (g_buf != g_buf0) free(g_buf);
			g_buf = buf;
			g_cap = cap;
		}
	}
	if (g_used + n <= g_cap) {
		memcpy(g_buf + g_used, line, n);
		g_used += n;
	}
	pthread_mutex_unlock(&g_lock);
}

void pp_log(const char *fmt, ...)
{
	char line[768];
	va_list ap;
	int n = snprintf(line, sizeof line, "%llu note ", (unsigned long long)pp_now_ms());
	va_start(ap, fmt);
	int m = vsnprintf(line + n, sizeof line - (size_t)n - 1, fmt, ap);
	va_end(ap);
	if (m < 0) return;
	n += m >= (int)sizeof line - n - 1 ? (int)sizeof line - n - 2 : m;
	line[n++] = '\n';
	emit(line, (size_t)n);
}

void pp_log_event(const char *event, const char *fmt, ...)
{
	char line[768];
	va_list ap;
	int n = snprintf(line, sizeof line, "%llu %s", (unsigned long long)pp_now_ms(), event);
	if (fmt && *fmt) {
		line[n++] = ' ';
		va_start(ap, fmt);
		int m = vsnprintf(line + n, sizeof line - (size_t)n - 1, fmt, ap);
		va_end(ap);
		if (m > 0) n += m >= (int)sizeof line - n - 1 ? (int)sizeof line - n - 2 : m;
	}
	line[n++] = '\n';
	emit(line, (size_t)n);
}

void pp_log_test_room(int on)
{
	pthread_mutex_lock(&g_lock);
	g_test_room = on;
	pthread_mutex_unlock(&g_lock);
}

static int read_run_no(const char *path)
{
	char buf[32];
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	ssize_t n = read(fd, buf, sizeof buf - 1);
	close(fd);
	if (n <= 0) return -1;
	buf[n] = 0;
	char *end;
	long v = strtol(buf, &end, 10);
	if (end == buf || (*end && *end != '\n') || v < 1 || v > 99999) return -1;
	return (int)v;
}

/* One number per boot, shared with PaperPlane's logger: logger.sh log_number must take it the same way. It is kept in
 * the run folder so a restarted menu goes on with the same file. The lock is a directory because mkdir is atomic; a
 * lock left by a dead process is passed after LOG_NO_LOCK_TRIES. A damaged counter, as after a pulled card, counts as
 * 0: a number is reused, nothing breaks. May wait, so never on the main thread. */
#define LOG_NO_LOCK_TRIES 50
static int next_boot_no(const char *dir)
{
	char run[300], lock[320], tmp[320], path[512], buf[32];
	snprintf(run, sizeof run, "%s/log_no", pp_env("PAPERPLANE_RUN", "/run/paperplane"));
	int no = read_run_no(run);
	if (no > 0) return no;
	snprintf(lock, sizeof lock, "%s.lock", run);
	int held = 0;
	for (int i = 0; i < LOG_NO_LOCK_TRIES; i++) {
		if (mkdir(lock, 0755) == 0) { held = 1; break; }
		if (errno != EEXIST) break;
		usleep(100000);
	}
	no = read_run_no(run);
	if (no < 0) {
		no = 0;
		snprintf(path, sizeof path, "%s/boot_count.txt", dir);
		int fd = open(path, O_RDONLY | O_CLOEXEC);
		if (fd >= 0) {
			ssize_t n = read(fd, buf, sizeof buf - 1);
			close(fd);
			if (n > 0) { buf[n] = 0; no = atoi(buf); }
		}
		no = no < 0 || no > 99998 ? 0 : no;
		no++;
		int n = snprintf(buf, sizeof buf, "%d\n", no);
		fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
		if (fd >= 0) {
			if (write(fd, buf, (size_t)n) < 0) { /* next boot reuses a number */ }
			close(fd);
		}
		snprintf(tmp, sizeof tmp, "%s.tmp", run);
		fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
		if (fd >= 0) {
			int ok = write(fd, buf, (size_t)n) == n;
			close(fd);
			if (!ok || rename(tmp, run) < 0) unlink(tmp);
		}
	}
	if (held) rmdir(lock);
	return no;
}

/* With Diagnostic logs on, written lines leave the buffer once it is three quarters full, so a long boot keeps its
 * later lines. used is the size the flush saw: lines added while it wrote wait for the next flush instead of setting
 * off a drop of almost nothing. A test boot's buffer grows instead (pp_log_test_room). */
static void drop_written(size_t used)
{
	if (!diag_on()) return;
	size_t dropped = 0, kept = 0;
	pthread_mutex_lock(&g_lock);
	if (!g_test_room && g_written && used > g_cap / 4 * 3) {
		dropped = g_written;
		memmove(g_buf, g_buf + g_written, g_used - g_written);
		g_used -= g_written;
		g_base += g_written;
		g_written = 0;
		kept = g_used;
	}
	pthread_mutex_unlock(&g_lock);
	if (dropped) pp_log_event("log_buffer", "dropped=%zu kept=%zu", dropped, kept);
}

/* On this platform one flush at a time, and the boot number under the same lock (the test-only markers are
 * flushed from the main thread; the sleep loop's files take the number: pp_log_boot_no). */
static int flush_to_card(const char *games_root);
static pthread_mutex_t g_flush_lock = PTHREAD_MUTEX_INITIALIZER;
int pp_log_flush_to_card(const char *games_root)
{
	pthread_mutex_lock(&g_flush_lock);
	int rc = flush_to_card(games_root);
	pthread_mutex_unlock(&g_flush_lock);
	return rc;
}
static int flush_to_card(const char *games_root)
{
	static char copy[sizeof g_buf0];
	char dir[400], path[512];

	snprintf(dir, sizeof dir, "%s/PaperPlane/logs", games_root);
	if (g_boot_no < 0) g_boot_no = next_boot_no(dir);
	pthread_mutex_lock(&g_lock);
	const size_t used = g_used;
	pthread_mutex_unlock(&g_lock);
	if (used == g_written) {
		drop_written(used); /* a full buffer already on the card gets no new line to trigger the drop */
		return 0;
	}

	/* Appended, not rewritten: a pulled card keeps what was already flushed. What is new goes in parts of the copy's
	 * size, each copied out under the lock. */
	snprintf(path, sizeof path, "%s/boot-%05d.txt", dir, g_boot_no);
	int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
	if (fd < 0) return -1;
	ssize_t n = 0;
	while (g_written < used) {
		const size_t part = used - g_written < sizeof copy ? used - g_written : sizeof copy;
		pthread_mutex_lock(&g_lock);
		memcpy(copy, g_buf + g_written, part);
		pthread_mutex_unlock(&g_lock);
		n = write(fd, copy, part);
		if (n <= 0) break;
		g_written += (size_t)n;
	}
	fsync(fd);
	close(fd);
	drop_written(used);
	return n < 0 ? -1 : 0;
}

int pp_log_nearly_full(void)
{
	if (!diag_on()) return 0;
	pthread_mutex_lock(&g_lock);
	int full = !g_test_room && g_used > g_cap / 4 * 3;
	pthread_mutex_unlock(&g_lock);
	return full;
}

/* The test-only sleep loop's files (sleep_h700.h) and Diagnostic logs' files (diag_logs.h) take the log's number: its
 * first flush's, or, if no flush has run yet, the next one, taken here. Their writer threads ask, never the main
 * thread. */
int pp_log_boot_no(const char *games_root)
{
	pthread_mutex_lock(&g_flush_lock);
	if (g_boot_no < 0) {
		char dir[400];
		snprintf(dir, sizeof dir, "%s/PaperPlane/logs", games_root);
		g_boot_no = next_boot_no(dir);
	}
	int n = g_boot_no;
	pthread_mutex_unlock(&g_flush_lock);
	return n;
}

#ifdef PP_HOST
/* Host tests only (src/platform/host/input_fake.c, the script's "waitlog TEXT"): 1 once TEXT is in what has been
 * logged from byte *from on, and *from then past the end of its line, so that waits in a row each want a later line
 * (not more of the same line). */
int pp_log_host_seen(const char *text, size_t *from)
{
	size_t n = strlen(text);
	int found = 0;
	pthread_mutex_lock(&g_lock);
	for (size_t i = *from > g_base ? *from - g_base : 0; n && i + n <= g_used; i++) {
		if (!memcmp(g_buf + i, text, n)) {
			size_t end = i + n;
			while (end < g_used && g_buf[end - 1] != '\n') end++;
			*from = g_base + end;
			found = 1;
			break;
		}
	}
	pthread_mutex_unlock(&g_lock);
	return found;
}

/* Host tests only (the script's "waitcount N TEXT"): how many lines logged so far hold TEXT, wherever they are. */
int pp_log_host_count(const char *text)
{
	size_t n = strlen(text);
	int count = 0;
	pthread_mutex_lock(&g_lock);
	for (size_t i = 0; n && i + n <= g_used; i++) {
		if (memcmp(g_buf + i, text, n)) continue;
		count++;
		while (i < g_used && g_buf[i] != '\n') i++; /* the rest of its line */
	}
	pthread_mutex_unlock(&g_lock);
	return count;
}
#endif
