/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the kernel's log per boot on GAMES (kernel_file.h).
 *
 * Linked with the logs' code (Makefile SRC_LOGS). */
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "kernel_file.h"
#include "net_mask.h"
#include "platform.h"
#include "pp.h"
#include "testlog.h"

/* Formatted lines are masked and written in pieces of about this size. */
#define CHUNK (32 * 1024)

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_kmsg = -2;          /* /dev/kmsg: -2 not opened yet, -1 not available */
static char g_path[512];         /* the file, named at the first checkpoint off the menu's thread */
static long long g_bytes = -1;   /* the file's size, read at its first open */
static long long g_seq = -1;     /* the last record written (kernel_seq) */
static int g_full;

static void seq_file(char *out, size_t len)
{
	snprintf(out, len, "%s/kernel_seq", pp_env("PAPERPLANE_RUN", "/run/paperplane"));
}

static void seq_load(void)
{
	char path[320], buf[32];
	seq_file(path, sizeof path);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return;
	ssize_t n = read(fd, buf, sizeof buf - 1);
	close(fd);
	if (n > 0) {
		buf[n] = 0;
		g_seq = strtoll(buf, NULL, 10);
	}
}

static void seq_save(void)
{
	char path[320], tmp[340], buf[32];
	seq_file(path, sizeof path);
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	int n = snprintf(buf, sizeof buf, "%lld\n", g_seq);
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0) return;
	int ok = write(fd, buf, (size_t)n) == n;
	close(fd);
	if (!ok || rename(tmp, path) < 0) unlink(tmp);
}

/* One record ("level,seq,usec,flags;text", then continuation lines) as "<level>[seconds] text\n" into out: its bytes,
 * 0 for a record already written (its number at or below g_seq) or one that does not read as a record. */
static size_t format_record(char *rec, size_t n, char *out, size_t cap)
{
	rec[n] = 0;
	char *semi = memchr(rec, ';', n);
	if (!semi) return 0;
	*semi = 0;
	char *text = semi + 1, *end = strchr(text, '\n');
	size_t tlen = end ? (size_t)(end - text) : strlen(text);
	unsigned long long level = 0, usec = 0;
	long long seq = -1;
	if (sscanf(rec, "%llu,%lld,%llu", &level, &seq, &usec) != 3) return 0;
	if (seq <= g_seq) return 0;
	g_seq = seq;
	int m = snprintf(out, cap, "<%llu>[%5llu.%06llu] %.*s\n", level, usec / 1000000, usec % 1000000, (int)tlen, text);
	return m < 0 ? 0 : (size_t)m >= cap ? cap - 1 : (size_t)m;
}

/* Writes the formatted lines masked; counts the bytes in *total. Stops at PP_KFILE_MAX with its line. */
static void put_masked(int fd, const char *in, size_t n, size_t *total)
{
	static char masked[2 * (CHUNK + 8448) + 256];
	if (g_full || !n) return;
	size_t m = pp_net_mask(in, n, masked, sizeof masked);
	if (g_bytes + (long long)m > PP_KFILE_MAX) {
		static const char full[] = "[kernel: file full]\n";
		if (write(fd, full, sizeof full - 1) > 0) { g_bytes += (long long)sizeof full - 1; *total += sizeof full - 1; }
		g_full = 1;
		return;
	}
	ssize_t w = write(fd, masked, m);
	if (w > 0) {
		g_bytes += w;
		*total += (size_t)w;
	}
}

/* The boot's log number if it is taken already (the run folder's log_no, as log.c keeps it), else -1: no wait. */
static int log_no_now(void)
{
	char path[320], buf[32];
	snprintf(path, sizeof path, "%s/log_no", pp_env("PAPERPLANE_RUN", "/run/paperplane"));
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	ssize_t n = read(fd, buf, sizeof buf - 1);
	close(fd);
	if (n <= 0) return -1;
	buf[n] = 0;
	long v = strtol(buf, NULL, 10);
	return v >= 1 && v <= 99999 ? (int)v : -1;
}

void pp_kfile_checkpoint(const char *games_root, const char *why, int sync, int main)
{
	static char rec[8192], lines[CHUNK + 8448];
	if (!pp_diag_or_test()) return;
	pthread_mutex_lock(&g_lock);
	if (main && !g_path[0]) {
		int no = log_no_now();
		if (no > 0) snprintf(g_path, sizeof g_path, "%s/PaperPlane/logs/kernel-%05d.txt", games_root, no);
	}
	if ((main && !g_path[0]) || g_full) {
		pthread_mutex_unlock(&g_lock);
		return;
	}
	uint64_t t0 = pp_now_ms();
	if (g_kmsg == -2) {
		g_kmsg = pp_kmsg_open();
		seq_load();
	}
	if (!g_path[0])
		snprintf(g_path, sizeof g_path, "%s/PaperPlane/logs/kernel-%05d.txt", games_root, pp_log_boot_no(games_root));
	int fd = g_kmsg < 0 ? -1 : open(g_path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
	if (fd < 0) {
		pthread_mutex_unlock(&g_lock);
		return;
	}
	if (g_bytes < 0) {
		struct stat st;
		g_bytes = fstat(fd, &st) == 0 ? (long long)st.st_size : 0;
	}
	size_t used = 0, total = 0;
	int lost = 0;
	for (;;) {
		int n = pp_kmsg_read(g_kmsg, rec, (int)sizeof rec - 1);
		if (n == -2) {
			static const char gap[] = "[kernel: lines lost]\n";
			memcpy(lines + used, gap, sizeof gap - 1);
			used += sizeof gap - 1;
			lost++;
		} else if (n <= 0) {
			break;
		} else {
			used += format_record(rec, (size_t)n, lines + used, sizeof lines - used);
		}
		if (used >= CHUNK) {
			put_masked(fd, lines, used, &total);
			used = 0;
			if (g_full) break;
		}
	}
	put_masked(fd, lines, used, &total);
	if (sync) fsync(fd);
	close(fd);
	seq_save();
	pp_log_event("kernel_file", "why=%s bytes=%zu lost=%d ms=%llu", why, total, lost, (unsigned long long)(pp_now_ms() - t0));
	pthread_mutex_unlock(&g_lock);
}
