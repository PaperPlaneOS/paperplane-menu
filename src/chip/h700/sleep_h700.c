/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: what the sleep lines record on PLATFORM=h700, and its test words
 * (sleep_h700.h). */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "battery.h"
#include "condclock.h"
#include "platform.h"
#include "sleep_h700.h"
#include "kernel_h700_mainline.h" /* this chip's own facts (chip.h: its sources only) */

static const char *sysfs(void) { return pp_env("PP_SYSFS", "/sys"); }

/* The file's first line, its end trimmed: 0, -1 if it cannot be opened, -2 if the read failed. */
static int read_line(const char *path, char *out, size_t len)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	ssize_t n = read(fd, out, len - 1);
	close(fd);
	if (n < 0) {
		out[0] = 0;
		return -2;
	}
	out[n] = 0;
	out[strcspn(out, "\n")] = 0;
	return 0;
}

/* One value of a line: no spaces or the contract's separators; empty as `empty`. */
static void token(char *v, const char *empty, size_t len)
{
	for (char *c = v; *c; c++) {
		if (*c == ' ' || *c == '\t' || *c == ',' || *c == ':' || *c == '\'' || *c == '=') *c = '_';
	}
	if (!v[0]) snprintf(v, len, "%s", empty);
}

/* Appends to out at *used, never past len. */
static void add(char *out, size_t len, size_t *used, const char *fmt, ...) __attribute__((format(printf, 4, 5)));
static void add(char *out, size_t len, size_t *used, const char *fmt, ...)
{
	if (*used >= len) return;
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(out + *used, len - *used, fmt, ap);
	va_end(ap);
	if (n < 0) return;
	*used += (size_t)n < len - *used ? (size_t)n : len - *used - 1;
}

const char *pp_cnt_text(char *out, size_t len)
{
#if defined(__aarch64__) && !defined(PP_HOST)
	uint64_t v;
	__asm__ volatile("isb\n\tmrs %0, cntvct_el0" : "=r"(v) : : "memory");
	snprintf(out, len, "%llu", (unsigned long long)v);
#else
	snprintf(out, len, "?");
#endif
	return out;
}

void pp_sleep_battery(char *out, size_t len)
{
	static const char *const keys[3] = { "capacity", "voltage_now", "current_now" };
	const char *bat = pp_battery_supply();
	size_t used = 0;
	out[0] = 0;
	for (int i = 0; i < 3; i++) {
		char path[512], v[32] = "";
		if (bat[0]) {
			snprintf(path, sizeof path, "%s/class/power_supply/%s/%s", sysfs(), bat, keys[i]);
			if (read_line(path, v, sizeof v) < 0) v[0] = 0;
		}
		token(v, "?", sizeof v);
		add(out, len, &used, "%s%s=%s", i ? " " : "", keys[i], v);
	}
}

void pp_sleep_stats(char *out, size_t len, int dev, int step)
{
	static const char *const files[4] = { "success", "fail", "last_failed_dev", "last_failed_step" };
	static const char *const keys[4] = { "suspend_success", "suspend_fail", "last_failed_dev", "last_failed_step" };
	size_t used = 0;
	out[0] = 0;
	for (int i = 0; i < 4; i++) {
		if ((i == 2 && !dev) || (i == 3 && !step)) continue;
		char path[300], v[64];
		snprintf(path, sizeof path, "%s/power/suspend_stats/%s", sysfs(), files[i]);
		int rc = read_line(path, v, sizeof v);
		if (rc < 0) snprintf(v, sizeof v, "?");
		else token(v, i < 2 ? "?" : "-", sizeof v);
		add(out, len, &used, "%s%s=%s", used ? " " : "", keys[i], v);
	}
}

/* ---- wakeup sources ---- */

#define WK_MAX 64
struct wk {
	char dir[24];  /* wakeup<n> */
	char name[48];
	long long ev, wk; /* -1: not read */
};
static struct wk g_before[WK_MAX], g_after[WK_MAX];
static int g_nbefore = -1; /* -1: not listed */

static int by_dir(const void *a, const void *b)
{
	return strcmp(((const struct wk *)a)->dir, ((const struct wk *)b)->dir);
}

static long long read_count(const char *dir, const char *entry, const char *file)
{
	char path[600], v[32], *end;
	snprintf(path, sizeof path, "%s/%s/%s", dir, entry, file);
	if (read_line(path, v, sizeof v) < 0) return -1;
	long long n = strtoll(v, &end, 10);
	return end == v || n < 0 ? -1 : n;
}

/* Every source, ordered by entry name; -1 if the folder cannot be listed. */
static int wk_read(struct wk *out, int max)
{
	char dir[300];
	snprintf(dir, sizeof dir, "%s/class/wakeup", sysfs());
	DIR *d = opendir(dir);
	if (!d) return -1;
	int n = 0;
	struct dirent *e;
	while (n < max && (e = readdir(d))) {
		if (e->d_name[0] == '.' || strlen(e->d_name) >= sizeof out[0].dir) continue;
		struct wk *w = &out[n++];
		char path[600];
		memcpy(w->dir, e->d_name, strlen(e->d_name) + 1); /* shorter than w->dir: above */
		snprintf(path, sizeof path, "%s/%s/name", dir, e->d_name);
		if (read_line(path, w->name, sizeof w->name) < 0) w->name[0] = 0;
		token(w->name, w->dir, sizeof w->name);
		w->ev = read_count(dir, e->d_name, "event_count");
		w->wk = read_count(dir, e->d_name, "wakeup_count");
	}
	closedir(d);
	qsort(out, (size_t)n, sizeof *out, by_dir);
	return n;
}

void pp_wakeup_before(void)
{
	g_nbefore = wk_read(g_before, WK_MAX);
}

void pp_wakeup_after(char *out, size_t len)
{
	int n = wk_read(g_after, WK_MAX);
	if (n < 0 || g_nbefore < 0) {
		snprintf(out, len, "unreadable");
		return;
	}
	size_t used = 0;
	out[0] = 0;
	for (int i = 0; i < n; i++) {
		const struct wk *a = &g_after[i], *b = NULL;
		for (int k = 0; k < g_nbefore && !b; k++) {
			if (!strcmp(g_before[k].dir, a->dir)) b = &g_before[k];
		}
		long long ev0 = b ? b->ev : 0, wk0 = b ? b->wk : 0; /* a source made during the sleep: from 0 */
		if (a->ev < 0 || a->wk < 0 || ev0 < 0 || wk0 < 0) continue; /* not read: no change known */
		if (a->ev == ev0 && a->wk == wk0) continue;
		char item[96];
		int k = snprintf(item, sizeof item, "%s%s:%lld/%lld", used ? "," : "", a->name, a->ev - ev0, a->wk - wk0);
		if (k < 0 || used + (size_t)k + 5 > len) { /* no room: the rest as one mark */
			add(out, len, &used, "%s", used ? ",..." : "...");
			break;
		}
		add(out, len, &used, "%s", item);
	}
	if (!used) snprintf(out, len, "none");
}

void pp_wake_irq(char *out, size_t len)
{
	char path[300];
	snprintf(path, sizeof path, "%s/power/pm_wakeup_irq", sysfs());
	if (access(path, F_OK) != 0) {
		snprintf(out, len, "absent");
		return;
	}
	if (read_line(path, out, len) < 0 || !out[0]) {
		snprintf(out, len, "none");
		return;
	}
	token(out, "none", len);
}

/* ---- rtc1 ---- */

int pp_rtc1_now(long long *out)
{
	char path[300], v[32], *end;
	snprintf(path, sizeof path, "%s/class/rtc/rtc1/since_epoch", sysfs());
	if (read_line(path, v, sizeof v) < 0) return -1;
	long long n = strtoll(v, &end, 10);
	if (end == v || n < 0) return -1;
	*out = n;
	return 0;
}

/* O_TRUNC as a shell's ">" does; sysfs ignores it. 0, or -errno. */
static int write_trunc(const char *path, const char *s)
{
	int fd = open(path, O_WRONLY | O_TRUNC | O_CLOEXEC);
	if (fd < 0) return -errno;
	ssize_t n = write(fd, s, strlen(s));
	int err = errno;
	close(fd);
	return n < 0 ? -err : 0;
}

int pp_rtc1_wakealarm(long long at)
{
	char path[300], buf[32];
	snprintf(path, sizeof path, "%s/class/rtc/rtc1/wakealarm", sysfs());
	int rc = write_trunc(path, "0\n"); /* the RTC class refuses a new alarm while one is set */
	if (rc < 0 || !at) return rc;
	snprintf(buf, sizeof buf, "%lld\n", at);
	return write_trunc(path, buf);
}

/* ---- Power off delay on rtc1 ---- */

/* -1 not looked at yet, 0 no (logged once), 1 yes. The UI thread (Settings) and the main loop's
 * sleep both ask; both are the main thread. */
static int g_apo = -1;

int pp_autopoweroff_available(void)
{
	if (g_apo < 0) {
		char at[300], now[300];
		snprintf(at, sizeof at, "%s/class/rtc/rtc1/wakealarm", sysfs());
		snprintf(now, sizeof now, "%s/class/rtc/rtc1/since_epoch", sysfs());
		g_apo = access(at, W_OK) == 0 && access(now, R_OK) == 0;
		if (!g_apo) pp_log_event("autopoweroff", "available=0 reason=no_rtc1 rc=%d", -errno);
	}
	return g_apo;
}

void pp_autopoweroff_refused(int rc)
{
	if (g_apo == 0) return;
	g_apo = 0;
	pp_log_event("autopoweroff", "available=0 reason=refused rc=%d", rc);
}

/* ---- the sleep loop's test word (pp_sleeploop) and the sound probe (sleep_h700.h) ---- */

int pp_sleeploop_word(void)
{
	char w[16], *end;
	if (!pp_cmdline_word("pp_sleeploop", w, sizeof w) || w[0] < '0' || w[0] > '9') return 0;
	long v = strtol(w, &end, 10);
	return *end || v < 1 || v > 200 ? 0 : (int)v;
}

/* The number after "<key>" and its colon on one of the status file's lines, or -1. */
static long long after_colon(const char *line)
{
	const char *c = strchr(line, ':');
	if (!c) return -1;
	char *end;
	long long v = strtoll(c + 1, &end, 10);
	return end == c + 1 ? -1 : v;
}

/* A DAPM widget's power from the first line of its debugfs file ("Speaker: Off  in 0 out 1"):
 * the word after ": ", or "-". The first file the pattern matches; nothing is mounted here. */
static void widget(const char *pattern, char *out, size_t len)
{
	glob_t g;
	char line[128];
	snprintf(out, len, "-");
	if (glob(pattern, 0, NULL, &g) != 0) return;
	if (g.gl_pathc && read_line(g.gl_pathv[0], line, sizeof line) == 0) {
		const char *c = strstr(line, ": ");
		if (c) {
			c += 2;
			size_t n = strcspn(c, " \t");
			if (n && n < len) snprintf(out, len, "%.*s", (int)n, c);
		}
	}
	globfree(&g);
}

void pp_snd_probe_read(struct pp_snd_probe *p)
{
	const char *proc = pp_env("PP_PROC", "/proc");
	char path[400], line[256];
	FILE *f;
	snprintf(p->state, sizeof p->state, "-");
	p->hw_ptr = p->appl_ptr = p->dma_irq = -1;
	snprintf(path, sizeof path, "%s/asound/card0/pcm0p/sub0/status", proc);
	if ((f = fopen(path, "re"))) { /* a read: the driver's pointer is fetched, nothing opened */
		while (fgets(line, sizeof line, f)) {
			if (!strncmp(line, "state:", 6)) {
				char w[24] = "";
				if (sscanf(line + 6, "%23s", w) == 1) snprintf(p->state, sizeof p->state, "%s", w);
			} else if (!strncmp(line, "hw_ptr", 6)) {
				p->hw_ptr = after_colon(line);
			} else if (!strncmp(line, "appl_ptr", 8)) {
				p->appl_ptr = after_colon(line);
			}
		}
		fclose(f);
	}
	snprintf(path, sizeof path, "%s/interrupts", proc);
	if ((f = fopen(path, "re"))) {
		while (fgets(line, sizeof line, f)) {
			line[strcspn(line, "\n")] = 0;
			size_t n = strlen(line);
			static const char name[] = "3002000.dma-controller";
			if (n < sizeof name - 1 || strcmp(line + n - (sizeof name - 1), name)) continue;
			p->dma_irq = after_colon(line); /* the first CPU column */
			break;
		}
		fclose(f);
	}
	snprintf(path, sizeof path, "%s/kernel/debug/asoc/*/dapm/Speaker", sysfs());
	widget(path, p->spk, sizeof p->spk);
	snprintf(path, sizeof path, "%s/kernel/debug/asoc/*/*/dapm/DAC Enable", sysfs());
	widget(path, p->dac, sizeof p->dac);
}

/* ---- the loop gap's test word (pp_sleeploop_gap) ---- */

int pp_sleeploop_gap_word(void)
{
	char w[16], *end;
	if (!pp_cmdline_word("pp_sleeploop_gap", w, sizeof w) || w[0] < '0' || w[0] > '9') return 0;
	long v = strtol(w, &end, 10);
	return *end || v < 500 || v > 60000 ? 0 : (int)v;
}


/* ---- the sleep loop's own files and their writer thread (sleep_h700.h) ---- */

#define LQ_MAX 64        /* slots; lines may take LQ_MAX - 2, so an open or close always fits */
#define LQ_LINE 768      /* as the log's line (log.c) */
enum { LQ_MARK, LQ_DATA, LQ_OPEN, LQ_CLOSE };
static struct lq_item {
	int what, len;
	char text[LQ_LINE];
} g_lq[LQ_MAX];
static pthread_mutex_t g_lq_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_lq_cond = PTHREAD_COND_INITIALIZER; /* the writer waits for work */
static pthread_cond_t g_lq_idle = PTHREAD_COND_INITIALIZER; /* waits for the writer (condclock.h) */
static int g_lq_head, g_lq_count, g_lq_cap = LQ_MAX - 2, g_lq_busy, g_lq_stop, g_lq_exited, g_lq_dropped;
static int g_lq_started; /* the thread runs (the main thread's; set and read there) */
static uint64_t g_lq_hold_until; /* the writer touches no file before this (the menu's clock): pp_loop_files_hold */
static pthread_t g_lq_thread;
/* The two files: one writer at a time (the writer thread, or the main thread's before_mem). */
static pthread_mutex_t g_lf_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_lf_fd[2] = { -1, -1 }; /* PP_LOOP_MARKS, PP_LOOP_DATA */
static char g_lf_root[400];
#ifdef PP_HOST
static int g_lf_fake_delay_ms; /* host tests: a slow card for the writer's marks */
#endif

static void write_all(int fd, const char *p, size_t n)
{
	while (n > 0) {
		ssize_t w = write(fd, p, n);
		if (w < 0 && errno == EINTR) continue;
		if (w <= 0) return; /* the card's problem: the line is lost, nothing waits on it */
		p += w;
		n -= (size_t)w;
	}
}

static void lf_open(void)
{
	static const char *const names[2] = { "loop-marks", "loop-data" };
	int boot = pp_log_boot_no(g_lf_root);
	for (int i = 0; i < 2; i++) {
		if (g_lf_fd[i] >= 0) continue;
		char path[512];
		snprintf(path, sizeof path, "%s/PaperPlane/logs/%s-%05d.txt", g_lf_root, names[i], boot);
		g_lf_fd[i] = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
	}
}

static void lf_close(void)
{
	int had = 0;
	for (int i = 0; i < 2; i++) {
		if (g_lf_fd[i] < 0) continue;
		fsync(g_lf_fd[i]);
		close(g_lf_fd[i]);
		g_lf_fd[i] = -1;
		had = 1;
	}
#ifdef PP_HOST
	if (had) pp_log("host loop files closed");
#else
	(void)had;
#endif
}

static void *lq_main(void *arg)
{
	(void)arg;
	sigset_t set; /* the main thread takes the signals; faults still reach the crash handler */
	sigfillset(&set);
	int sync_sigs[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT };
	for (size_t i = 0; i < sizeof sync_sigs / sizeof sync_sigs[0]; i++) sigdelset(&set, sync_sigs[i]);
	pthread_sigmask(SIG_BLOCK, &set, NULL);
	pthread_mutex_lock(&g_lq_lock);
	for (;;) {
		while (!g_lq_count && !g_lq_stop) pthread_cond_wait(&g_lq_cond, &g_lq_lock);
		for (;;) { /* the hold-off after a wake: nothing on the card yet (a stop at the menu's exit ends it) */
			uint64_t now = pp_now_ms();
			if (g_lq_stop || now >= g_lq_hold_until) break;
			struct timespec ts;
			pp_cond_deadline(&ts, (int)(g_lq_hold_until - now));
			pthread_cond_timedwait(&g_lq_cond, &g_lq_lock, &ts);
		}
		if (!g_lq_count) break; /* asked to stop, and everything is written */
		struct lq_item *it = &g_lq[g_lq_head]; /* its slot stays this thread's until the count goes down */
		g_lq_busy = 1;
		pthread_mutex_unlock(&g_lq_lock);
		pthread_mutex_lock(&g_lf_lock);
		if (it->what == LQ_OPEN) {
			lf_open();
		} else if (it->what == LQ_CLOSE) {
			lf_close();
		} else {
			int fd = g_lf_fd[it->what == LQ_MARK ? 0 : 1];
#ifdef PP_HOST
			if (it->what == LQ_MARK && g_lf_fake_delay_ms) usleep((useconds_t)g_lf_fake_delay_ms * 1000u);
#endif
			if (fd >= 0) {
				write_all(fd, it->text, (size_t)it->len);
				if (it->what == LQ_MARK) fsync(fd); /* on the card as soon as the card answers */
			}
#ifdef PP_HOST
			pp_log("host loop wrote %s taken=%.*s", it->what == LQ_MARK ? "marks" : "data", (int)strcspn(it->text, " "),
			       it->text); /* host tests: when each line reached its file */
#endif
		}
		pthread_mutex_unlock(&g_lf_lock);
		pthread_mutex_lock(&g_lq_lock);
		g_lq_head = (g_lq_head + 1) % LQ_MAX;
		g_lq_count--;
		g_lq_busy = 0;
		if (!g_lq_count) pthread_cond_broadcast(&g_lq_idle);
	}
	pthread_mutex_unlock(&g_lq_lock);
	pthread_mutex_lock(&g_lf_lock);
	lf_close();
	pthread_mutex_unlock(&g_lf_lock);
	pthread_mutex_lock(&g_lq_lock);
	g_lq_exited = 1;
	pthread_cond_broadcast(&g_lq_idle);
	pthread_mutex_unlock(&g_lq_lock);
	return NULL;
}

/* A line (len > 0) or a command into the queue; never waits for the writer. A line that finds the
 * queue full is dropped and counted. */
static void lq_push(int what, const char *text, int len)
{
	int line = what == LQ_MARK || what == LQ_DATA;
	pthread_mutex_lock(&g_lq_lock);
	if (!g_lq_stop && !g_lq_exited && g_lq_count < (line ? g_lq_cap : LQ_MAX)) {
		struct lq_item *it = &g_lq[(g_lq_head + g_lq_count) % LQ_MAX];
		it->what = what;
		it->len = len;
		if (len > 0) memcpy(it->text, text, (size_t)len);
		g_lq_count++;
		pthread_cond_signal(&g_lq_cond);
	} else if (line) {
		g_lq_dropped++;
	}
	pthread_mutex_unlock(&g_lq_lock);
}

/* "<ms> <event> <fmt...>\n" as the log's lines (log.c), cut the same way at LQ_LINE. */
static int lq_format(char *line, const char *event, const char *fmt, va_list ap)
{
	int n = snprintf(line, LQ_LINE, "%llu %s", (unsigned long long)pp_now_ms(), event);
	if (fmt && *fmt) {
		line[n++] = ' ';
		int m = vsnprintf(line + n, LQ_LINE - (size_t)n - 1, fmt, ap);
		if (m > 0) n += m >= LQ_LINE - n - 1 ? LQ_LINE - n - 2 : m;
	}
	line[n++] = '\n';
	return n;
}

void pp_loop_files_open(const char *games_root)
{
	if (!g_lq_started) {
#ifdef PP_HOST
		const char *q = getenv("PP_FAKE_LOOP_QUEUE"), *d = getenv("PP_FAKE_LOOP_MARK_DELAY_MS");
		if (q && atoi(q) > 0 && atoi(q) < LQ_MAX - 2) g_lq_cap = atoi(q);
		if (d) g_lf_fake_delay_ms = atoi(d);
#endif
		pp_cond_init_clock(&g_lq_idle);
		pp_cond_init_clock(&g_lq_cond); /* timed now too: the hold-off */
		pthread_attr_t a;
		pthread_attr_init(&a);
		pthread_attr_setstacksize(&a, 64 * 1024);
		int err = pthread_create(&g_lq_thread, &a, lq_main, NULL);
		pthread_attr_destroy(&a);
		if (err) {
			pp_log("loop files: no writer thread (%d)", err);
			return;
		}
		g_lq_started = 1;
	}
	snprintf(g_lf_root, sizeof g_lf_root, "%s", games_root); /* read by the writer after the push below */
	pthread_mutex_lock(&g_lq_lock);
	g_lq_dropped = 0;
	pthread_mutex_unlock(&g_lq_lock);
	lq_push(LQ_OPEN, NULL, 0);
}

void pp_loop_line(enum pp_loop_file file, const char *event, const char *fmt, ...)
{
	if (!g_lq_started) return;
	char line[LQ_LINE];
	va_list ap;
	va_start(ap, fmt);
	int n = lq_format(line, event, fmt, ap);
	va_end(ap);
	lq_push(file == PP_LOOP_MARKS ? LQ_MARK : LQ_DATA, line, n);
}

void pp_loop_files_drain(void)
{
	if (!g_lq_started) return;
	uint64_t end = pp_now_ms() + 5000;
	pthread_mutex_lock(&g_lq_lock); /* bounded: a card that never answers */
	while ((g_lq_count || g_lq_busy) && !g_lq_exited) {
		uint64_t now = pp_now_ms();
		if (now >= end) break;
		struct timespec ts;
		pp_cond_deadline(&ts, (int)(end - now));
		pthread_cond_timedwait(&g_lq_idle, &g_lq_lock, &ts);
	}
	pthread_mutex_unlock(&g_lq_lock);
	pthread_mutex_lock(&g_lf_lock);
	if (g_lf_fd[1] >= 0) fsync(g_lf_fd[1]);
	pthread_mutex_unlock(&g_lf_lock);
}

void pp_loop_mark_write(const char *fmt, ...)
{
	if (!g_lq_started) return;
	char line[LQ_LINE];
	va_list ap;
	va_start(ap, fmt);
	int n = lq_format(line, "mark", fmt, ap); /* its time: now */
	va_end(ap);
	pthread_mutex_lock(&g_lf_lock);
	if (g_lf_fd[0] >= 0) {
		write_all(g_lf_fd[0], line, (size_t)n);
		fsync(g_lf_fd[0]);
	}
	pthread_mutex_unlock(&g_lf_lock);
}

void pp_loop_files_hold(void)
{
	if (!g_lq_started) return;
	pthread_mutex_lock(&g_lq_lock);
	g_lq_hold_until = pp_now_ms() + PP_LOOP_CARD_HOLDOFF_MS;
	pthread_mutex_unlock(&g_lq_lock);
}

void pp_loop_files_close(void)
{
	if (g_lq_started) lq_push(LQ_CLOSE, NULL, 0);
}

int pp_loop_files_dropped(void)
{
	pthread_mutex_lock(&g_lq_lock);
	int n = g_lq_dropped;
	pthread_mutex_unlock(&g_lq_lock);
	return n;
}

void pp_loop_files_stop(int wait_ms)
{
	if (!g_lq_started) return;
	uint64_t end = pp_now_ms() + (uint64_t)wait_ms;
	pthread_mutex_lock(&g_lq_lock);
	g_lq_stop = 1;
	pthread_cond_signal(&g_lq_cond);
	while (!g_lq_exited) {
		uint64_t now = pp_now_ms();
		if (now >= end) break;
		struct timespec ts;
		pp_cond_deadline(&ts, (int)(end - now));
		pthread_cond_timedwait(&g_lq_idle, &g_lq_lock, &ts);
	}
	int done = g_lq_exited;
	pthread_mutex_unlock(&g_lq_lock);
	if (done) pthread_join(g_lq_thread, NULL);
	else pthread_detach(g_lq_thread); /* still on the card: exit goes ahead, the kernel has what was written */
	g_lq_started = 0;
#ifdef PP_HOST
	pp_log("host loop files stopped exited=%d", done);
#endif
}
