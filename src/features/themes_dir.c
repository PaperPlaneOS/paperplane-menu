/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: community themes, their listing and their builds (themes_dir.h). */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#if defined(__linux__) && !defined(PP_HOST)
#include <sys/syscall.h>
#endif

#include "cjk.h"
#include "draw.h"
#include "pp.h"
#include "settings.h"
#include "shelfv.h"
#include "themes_dir.h"
#include "themev2.h"

#ifndef PP_THEMEC_ID
#error "PP_THEMEC_ID: the theme converter's checksum, from the Makefile"
#endif

extern char **environ;

#define LINE_MAX_BYTES 400       /* a longer line of theme.txt is ignored (DESIGN 3.2, the converter's MAX_LINE) */
#define STAMP_MAX (128 * 1024)   /* the converter's stamp: at most 256 files of a 255-byte path and two numbers */

/* ------------------------------------------------------------------------------------------------- pure --- */

static void trim(const char **s, const char **e)
{
	while (*s < *e && (**s == ' ' || **s == '\t')) (*s)++;
	while (*e > *s && ((*e)[-1] == ' ' || (*e)[-1] == '\t' || (*e)[-1] == '\r')) (*e)--;
}

/* cp as UTF-8 into out; its length (1..4). */
static size_t utf8_put(uint32_t cp, char *out)
{
	if (cp < 0x80) { out[0] = (char)cp; return 1; }
	if (cp < 0x800) { out[0] = (char)(0xC0 | (cp >> 6)); out[1] = (char)(0x80 | (cp & 0x3F)); return 2; }
	if (cp < 0x10000) {
		out[0] = (char)(0xE0 | (cp >> 12));
		out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
		out[2] = (char)(0x80 | (cp & 0x3F));
		return 3;
	}
	out[0] = (char)(0xF0 | (cp >> 18));
	out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
	out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
	out[3] = (char)(0x80 | (cp & 0x3F));
	return 4;
}

size_t pp_tdir_name_scan(const char *text, size_t len, char *out, size_t cap)
{
	const char *p = text, *end = text + len, *vs = NULL, *ve = NULL;
	int in_theme = 1; /* lines before any section belong to [theme] */
	if (cap) out[0] = 0;
	if (len >= 3 && !memcmp(p, "\xEF\xBB\xBF", 3)) p += 3; /* a byte order mark some editors write */
	while (p < end) {
		const char *nl = memchr(p, '\n', (size_t)(end - p));
		const char *s = p, *e = nl ? nl : end;
		p = nl ? nl + 1 : end;
		if (e - s > LINE_MAX_BYTES) continue;
		trim(&s, &e);
		if (s == e || *s == '#') continue;
		if (*s == '[') { /* [theme] again, or a size or shape section, whose theme.name the converter ignores */
			in_theme = e - s == 7 && !memcmp(s, "[theme]", 7);
			continue;
		}
		if (!in_theme) continue;
		const char *eq = memchr(s, '=', (size_t)(e - s));
		if (!eq) continue;
		const char *ks = s, *ke = eq, *v0 = eq + 1, *v1 = e;
		trim(&ks, &ke);
		trim(&v0, &v1);
		if (ke - ks == 10 && !memcmp(ks, "theme.name", 10)) {
			vs = v0;
			ve = v1;
		}
	}
	if (!vs || cap < 5) return 0;
	size_t n = 0, cols = 0;
	while (vs < ve) {
		uint32_t cp = pp_utf8_next(&vs, ve);
		if (cp < 0x20 || cp == 0x7F || (cp >= 0x80 && cp < 0xA0)) continue; /* control characters */
		size_t w = pp_cp_wide(cp) ? 2 : 1;
		char b[4];
		size_t bl = utf8_put(cp, b);
		if (cols + w > PP_TDIR_NAME_COLS || n + bl >= cap) break;
		memcpy(out + n, b, bl);
		n += bl;
		cols += w;
	}
	while (n && out[n - 1] == ' ') n--; /* a cut that ends on a space */
	out[n] = 0;
	return n;
}

static int theme_cmp(const void *a, const void *b)
{
	const struct pp_tdir_theme *x = a, *y = b;
	int c = strcasecmp(x->name, y->name);
	return c ? c : strcmp(x->id, y->id);
}

void pp_tdir_sort(struct pp_tdir_theme *t, int n)
{
	if (n > 1) qsort(t, (size_t)n, sizeof *t, theme_cmp);
}

/* A stamp line's path: inside the folder (no "..", "." or empty part, no leading "/"). */
static int rel_ok(const char *s, size_t n)
{
	if (!n || s[0] == '/') return 0;
	for (size_t i = 0; i < n;) {
		size_t j = i;
		while (j < n && s[j] != '/') j++;
		size_t part = j - i;
		if (!part || (part == 1 && s[i] == '.') || (part == 2 && s[i] == '.' && s[i + 1] == '.')) return 0;
		i = j + 1;
		if (j == n - 1) return 0; /* a trailing "/" */
	}
	return 1;
}

/* A whole decimal number, at most 18 digits, then one space: its value, *p past the space; -1 when not. */
static long long number_then_space(const char **p, const char *e)
{
	const char *s = *p;
	long long v = 0;
	int digits = 0;
	while (s < e && *s >= '0' && *s <= '9' && digits < 18) v = v * 10 + (*s++ - '0'), digits++;
	if (!digits || s >= e || *s != ' ') return -1;
	*p = s + 1;
	return v;
}

const char *pp_tdir_stamp_head(void)
{
	static char head[96];
	if (!head[0]) snprintf(head, sizeof head, THM_STAMP_HEAD, THM_COUNT, SHF_COUNT, PP_THEMEC_ID);
	return head;
}

int pp_tdir_stamp_current(const char *stamp, size_t len, const char *src, pp_tdir_stat_fn st)
{
	const char *head = pp_tdir_stamp_head();
	const size_t hl = strlen(head);
	if (len < hl || memcmp(stamp, head, hl)) return 0; /* built by another converter */
	const char *p = stamp + hl, *end = stamp + len;
	int lines = 0;
	while (p < end) {
		const char *nl = memchr(p, '\n', (size_t)(end - p));
		const char *s = p, *e = nl ? nl : end;
		p = nl ? nl + 1 : end;
		if (s == e) continue;
		/* "- - <path>": a file the source names that was not there; current while it still is not. */
		const int absent = e - s >= 4 && !memcmp(s, "- - ", 4);
		long long size = -1, mtime = -1;
		if (absent) s += 4;
		else {
			size = number_then_space(&s, e);
			mtime = size < 0 ? -1 : number_then_space(&s, e);
			if (size < 0 || mtime < 0) return 0;
		}
		if (!rel_ok(s, (size_t)(e - s))) return 0;
		char path[1200];
		if ((size_t)snprintf(path, sizeof path, "%s/%.*s", src, (int)(e - s), s) >= sizeof path) return 0;
		long long fs, fm;
		const int there = st(path, &fs, &fm) == 0;
		if (absent ? there : !there || fs != size || fm != mtime) return 0;
		lines++;
	}
	return lines > 0;
}

static const char *const REASON_WORDS[TDIR_WHY_COUNT] = { "other", "format", "contrast", "layout", "size", "read", "damaged" };

int pp_tdir_reason_of(const char *text, size_t len)
{
	const char *nl = memchr(text, '\n', len);
	const size_t n = nl ? (size_t)(nl - text) : len;
	if (n < 8 || memcmp(text, "reason: ", 8)) return TDIR_WHY_OTHER;
	for (int i = TDIR_WHY_FORMAT; i < TDIR_WHY_DAMAGED; i++) /* "damaged" is the menu's own: a signal, not a line */
		if (strlen(REASON_WORDS[i]) == n - 8 && !memcmp(text + 8, REASON_WORDS[i], n - 8)) return i;
	return TDIR_WHY_OTHER;
}

const char *pp_tdir_reason_word(int reason) { return reason >= 0 && reason < TDIR_WHY_COUNT ? REASON_WORDS[reason] : REASON_WORDS[0]; }

/* ------------------------------------------------------------------------------------------------ listing --- */

struct known {
	struct pp_tdir_theme t;
	char build[512];
};
static struct known g_list[PP_TDIR_MAX];
static int g_n;
static int g_listed; /* a listing has been made: it alone says what is on the card */
static struct known g_saved;
static int g_saved_ok; /* the saved theme's source was there at the start */

static const char *games(void) { return pp_env("PAPERPLANE_GAMES", "/mnt/games"); } /* worker.h pp_games_root */

static void known_fill(struct known *k, const char *id, const char *name)
{
	snprintf(k->t.id, sizeof k->t.id, "%s", id);
	snprintf(k->t.name, sizeof k->t.name, "%s", name && *name ? name : id);
	snprintf(k->build, sizeof k->build, "%s/" PP_TDIR_BUILDS "/%s", games(), id);
}

void pp_tdir_saved(const char *id)
{
	g_saved_ok = 0;
	if (!pp_theme_id_ok(id) || pp_theme_is_builtin(id)) return;
	char path[600];
	struct stat st;
	snprintf(path, sizeof path, "%s/" PP_TDIR_SOURCES "/%s/theme.txt", games(), id);
	if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return;
	known_fill(&g_saved, id, NULL);
	g_saved_ok = 1;
}

void pp_tdir_list(void)
{
	char root[512];
	snprintf(root, sizeof root, "%s/" PP_TDIR_SOURCES, games());
	struct pp_tdir_theme t[PP_TDIR_MAX];
	int n = 0;
	DIR *d = opendir(root);
	struct dirent *e;
	static char text[PP_TDIR_TEXT_MAX];
	while (d && n < PP_TDIR_MAX && (e = readdir(d))) {
		if (!pp_theme_id_ok(e->d_name) || pp_theme_is_builtin(e->d_name)) continue; /* ".", "..", other names */
		char path[600];
		snprintf(path, sizeof path, "%s/%.32s/theme.txt", root, e->d_name); /* an id is at most 32 characters */
		int fd = open(path, O_RDONLY | O_CLOEXEC);
		if (fd < 0) continue;
		struct stat st;
		char name[sizeof t[0].name] = "";
		if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode)) {
			if (st.st_size <= PP_TDIR_TEXT_MAX) {
				size_t got = 0;
				while (got < (size_t)st.st_size) {
					ssize_t r = read(fd, text + got, (size_t)st.st_size - got);
					if (r < 0 && errno == EINTR) continue;
					if (r <= 0) break;
					got += (size_t)r;
				}
				pp_tdir_name_scan(text, got, name, sizeof name);
			}
			snprintf(t[n].id, sizeof t[n].id, "%.32s", e->d_name);
			snprintf(t[n].name, sizeof t[n].name, "%.*s", (int)sizeof t[n].name - 1, name[0] ? name : e->d_name);
			n++;
		}
		close(fd);
	}
	if (d) closedir(d);
	pp_tdir_sort(t, n);
	for (int i = 0; i < n; i++) known_fill(&g_list[i], t[i].id, t[i].name);
	g_n = n;
	g_listed = 1;
}

static const struct known *find(const char *id)
{
	if (g_listed) {
		for (int i = 0; i < g_n; i++)
			if (!strcmp(g_list[i].t.id, id)) return &g_list[i];
		return NULL;
	}
	return g_saved_ok && !strcmp(g_saved.t.id, id) ? &g_saved : NULL;
}

int pp_tdir_count(void) { return g_listed ? g_n : g_saved_ok; }
const char *pp_tdir_at(int i)
{
	if (g_listed) return i >= 0 && i < g_n ? g_list[i].t.id : "";
	return i == 0 && g_saved_ok ? g_saved.t.id : "";
}
int pp_tdir_present(const char *id) { return find(id) != NULL; }
const char *pp_tdir_name(const char *id)
{
	const struct known *k = find(id);
	return k ? k->t.name : "";
}
const char *pp_tdir_build_dir(const char *id)
{
	const struct known *k = find(id);
	return k ? k->build : "";
}

/* ------------------------------------------------------------------------------------------------- builds --- */

struct job {
	char id[PP_THEME_ID_MAX + 1];
	char src[512], out[512], tmp[560], old[560];
	int w, h;
	void (*wake)(void);
};

static pthread_mutex_t g_m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;
static int g_thread;          /* 1 started, -1 could not be */
static struct job g_want;     /* the latest request, waiting (g_have_want) */
static int g_have_want;
static struct job g_cur;      /* the job under way (g_phase) */
static int g_phase;           /* 0 none, 1 checking, 2 the converter running */
static int g_cur_stop;        /* the job under way is to end */
static pid_t g_pid;           /* the converter, while it runs and is not reaped */
static int g_progress;        /* its progress while it runs, percent (0 before its first line) */
static char g_refused[PP_THEME_ID_MAX + 1];
static int g_refused_reason;  /* enum pp_tdir_reason, of g_refused */
#define DONE_MAX 8
static struct pp_tdir_done g_done[DONE_MAX];
static int g_done_head, g_done_n;

static uint64_t mono_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static int stat_file(const char *path, long long *size, long long *mtime)
{
	struct stat st;
	if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return -1;
	*size = (long long)st.st_size;
	*mtime = (long long)st.st_mtime;
	return 0;
}

static int is_file(const char *dir, const char *name)
{
	char path[700];
	struct stat st;
	snprintf(path, sizeof path, "%s/%s", dir, name);
	return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

/* Every file in a build folder (they are flat) removed, then the folder when gone too (rm_dir). */
static void clear_dir(const char *dir, int rm_dir)
{
	DIR *d = opendir(dir);
	if (!d) return;
	struct dirent *e;
	char path[800];
	while ((e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
		snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
		unlink(path);
	}
	closedir(d);
	if (rm_dir) rmdir(dir);
}

/* GAMES/PaperPlane/Cache/Themes and the folders above it. */
static void make_builds_dir(void)
{
	char path[512];
	const char *parts[] = { "PaperPlane", "PaperPlane/Cache", PP_TDIR_BUILDS };
	for (size_t i = 0; i < sizeof parts / sizeof parts[0]; i++) {
		snprintf(path, sizeof path, "%s/%s", games(), parts[i]);
		if (mkdir(path, 0755) != 0 && errno != EEXIST) return;
	}
}

/* The build is there and as its source: its pack for the size and a stamp whose every file is unchanged. */
static int stamp_current(const struct job *j);
static int build_current(const struct job *j)
{
	char pack[48];
	snprintf(pack, sizeof pack, "%dx%d.pack", j->w, j->h);
	return is_file(j->out, pack) && stamp_current(j);
}

/* The build there is of the source as it is now: its packs of other sizes (the panel's, the TV's) go into the new one. */
static void keep_sizes(const struct job *j)
{
	DIR *d = stamp_current(j) ? opendir(j->out) : NULL;
	struct dirent *e;
	char from[800], to[800];
	while (d && (e = readdir(d))) {
		const char *dot = strrchr(e->d_name, '.');
		if (!dot || strcmp(dot, ".pack") || is_file(j->tmp, e->d_name)) continue;
		snprintf(from, sizeof from, "%s/%s", j->out, e->d_name);
		snprintf(to, sizeof to, "%s/%s", j->tmp, e->d_name);
		if (rename(from, to) != 0) pp_log("themes: %s: %s", from, strerror(errno));
	}
	if (d) closedir(d);
}

static int stamp_current(const struct job *j)
{
	char path[600];
	snprintf(path, sizeof path, "%s/stamp", j->out);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return 0;
	char *b = malloc(STAMP_MAX);
	size_t got = 0;
	while (b && got < STAMP_MAX) {
		ssize_t r = read(fd, b + got, STAMP_MAX - got);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) break;
		got += (size_t)r;
	}
	close(fd);
	int ok = b && got < STAMP_MAX && pp_tdir_stamp_current(b, got, j->src, stat_file);
	free(b);
	return ok;
}

/* The converter for the job, into its temporary folder: its pid, or -1 (*err the reason). Its signals at their
 * defaults and none blocked; nothing on its standard files; its progress lines into progress (a pipe's end, given it
 * as file descriptor 3), unless that is -1. */
static pid_t spawn_themec(const struct job *j, int progress, int *err)
{
	const char *bin = pp_env("PP_THEMEC", PP_TDIR_THEMEC);
	const char *strings = pp_env("PP_THEME_STRINGS", PP_THEMES_DIR "/strings.txt");
	char size[24], errors[600];
	snprintf(size, sizeof size, "%dx%d", j->w, j->h);
	snprintf(errors, sizeof errors, "%s/errors.txt", j->src);
	char *argv[16];
	int a = 0;
	argv[a++] = (char *)bin;
	argv[a++] = "--size";
	argv[a++] = size;
	argv[a++] = "--stamp";
	argv[a++] = "--copy-texts";
	if (access(strings, R_OK) == 0) { /* the layout check's strings in every language (without: English) */
		argv[a++] = "--strings";
		argv[a++] = (char *)strings;
	}
	argv[a++] = "--errors";
	argv[a++] = errors;
	if (progress >= 0) {
		argv[a++] = "--progress-fd";
		argv[a++] = "3";
	}
	argv[a++] = (char *)j->src;
	argv[a++] = (char *)j->tmp;
	argv[a] = NULL;
	posix_spawn_file_actions_t fa;
	posix_spawnattr_t at;
	posix_spawn_file_actions_init(&fa);
	for (int fd = 0; fd < 3; fd++) posix_spawn_file_actions_addopen(&fa, fd, "/dev/null", O_RDWR, 0);
	if (progress >= 0) posix_spawn_file_actions_adddup2(&fa, progress, 3);
	posix_spawnattr_init(&at);
	sigset_t none, dflt;
	sigemptyset(&none);
	sigemptyset(&dflt);
	sigaddset(&dflt, SIGPIPE); /* ignored by the menu: back to its default */
	sigaddset(&dflt, SIGTERM);
	sigaddset(&dflt, SIGCHLD);
	posix_spawnattr_setsigmask(&at, &none);
	posix_spawnattr_setsigdefault(&at, &dflt);
	posix_spawnattr_setflags(&at, (short)(POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF));
	pid_t pid;
	*err = posix_spawn(&pid, bin, &fa, &at, argv, environ);
	posix_spawnattr_destroy(&at);
	posix_spawn_file_actions_destroy(&fa);
	return *err ? -1 : pid;
}

#define TC_EXIT_REFUSED 1 /* the converter's exit status for a refused theme (tools/themec/themec.h TC_REFUSED) */

/* The reason line of the errors.txt the converter wrote into the job's source folder (its first 64 bytes). */
static int errors_reason(const struct job *j)
{
	char path[600], b[64];
	snprintf(path, sizeof path, "%s/errors.txt", j->src);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return TDIR_WHY_OTHER;
	ssize_t n;
	while ((n = read(fd, b, sizeof b)) < 0 && errno == EINTR) {}
	close(fd);
	return n > 0 ? pp_tdir_reason_of(b, (size_t)n) : TDIR_WHY_OTHER;
}

/* The converter's progress lines ("42\n", tools/themec/main.c --progress-fd) until it ends: each larger percent kept in
 * g_progress, the UI woken. Its end is the pipe's, or, when the pipe stays quiet, the converter found ended: another
 * program started meanwhile may hold a copy of the write end. */
#define PROGRESS_QUIET_MS 500
static void read_progress(const struct job *j, pid_t pid, int fd)
{
	char b[64];
	size_t have = 0;
	for (;;) {
		struct pollfd pf = { .fd = fd, .events = POLLIN };
		const int r = poll(&pf, 1, PROGRESS_QUIET_MS);
		if (r < 0 && errno == EINTR) continue;
		if (r < 0) break;
		if (r == 0) {
			siginfo_t si;
			memset(&si, 0, sizeof si);
			if (waitid(P_PID, (id_t)pid, &si, WEXITED | WNOHANG | WNOWAIT) == 0 && si.si_pid == pid) break;
			continue;
		}
		ssize_t n = read(fd, b + have, sizeof b - 1 - have);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) break;
		have += (size_t)n;
		b[have] = 0;
		int pct = -1;
		char *line = b, *nl;
		while ((nl = strchr(line, '\n'))) {
			*nl = 0;
			pct = atoi(line);
			line = nl + 1;
		}
		have = strlen(line) < sizeof b - 1 ? strlen(line) : 0; /* a part line kept; a line too long dropped */
		memmove(b, line, have);
		if (pct < 1) continue;
		pthread_mutex_lock(&g_m);
		const int more = pct > g_progress;
		if (more) g_progress = pct > 100 ? 100 : pct;
		pthread_mutex_unlock(&g_m);
		if (more && j->wake) j->wake();
	}
}

static int cur_stopped(void)
{
	pthread_mutex_lock(&g_m);
	int s = g_cur_stop;
	pthread_mutex_unlock(&g_m);
	return s;
}

static void run_job(const struct job *j, struct pp_tdir_done *d)
{
	const uint64_t t0 = mono_ms();
	snprintf(d->id, sizeof d->id, "%s", j->id);
	d->exit = 0;
	d->reason = TDIR_WHY_OTHER;
	d->result = TDIR_STOPPED;
	if (build_current(j)) {
		d->result = TDIR_CURRENT;
		goto out;
	}
	if (cur_stopped()) goto out;
	make_builds_dir();
	clear_dir(j->tmp, 0); /* what a build ended part way left */
	clear_dir(j->old, 1);
	int err = 0, p[2] = { -1, -1 };
	if (pipe(p) == 0) { /* its write end above 3, so that it is never the descriptor it is given as */
		fcntl(p[0], F_SETFD, FD_CLOEXEC);
		const int w = fcntl(p[1], F_DUPFD_CLOEXEC, 10);
		close(p[1]);
		p[1] = w;
		if (w < 0) {
			close(p[0]);
			p[0] = -1;
		}
	}
	pid_t pid = spawn_themec(j, p[1], &err); /* not under the lock: the UI asks about the job while the program loads */
	if (p[1] >= 0) close(p[1]);
	if (pid < 0) {
		if (p[0] >= 0) close(p[0]);
		d->exit = -1000;
		d->result = TDIR_REFUSED;
		goto out;
	}
	pthread_mutex_lock(&g_m);
	g_pid = pid;
	g_phase = 2;
	g_progress = 0;
	if (g_cur_stop) kill(pid, SIGKILL); /* stopped while it started */
	pthread_mutex_unlock(&g_m);
	if (j->wake) j->wake(); /* the converter runs: "Preparing..." */
	if (p[0] >= 0) {
		read_progress(j, pid, p[0]);
		close(p[0]);
	}
	/* Its end, not reaped yet (so its pid is not given to another process while pp_tdir_stop may signal it). */
	siginfo_t si;
	memset(&si, 0, sizeof si);
	while (waitid(P_PID, (id_t)pid, &si, WEXITED | WNOWAIT) != 0 && errno == EINTR) {}
	pthread_mutex_lock(&g_m);
	g_pid = 0;
	int stopped = g_cur_stop;
	pthread_mutex_unlock(&g_m);
	int status = 0;
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
	d->exit = WIFEXITED(status) ? WEXITSTATUS(status) : WIFSIGNALED(status) ? -WTERMSIG(status) : -1;
	if (stopped) {
		clear_dir(j->tmp, 1);
		goto out;
	}
	char pack[48];
	snprintf(pack, sizeof pack, "%dx%d.pack", j->w, j->h);
	if (d->exit == 0 && is_file(j->tmp, pack) && is_file(j->tmp, "stamp")) {
		/* The new build into place: the old one aside, the new one renamed, the old one removed. A reader of the
		 * old pack keeps its open file. */
		keep_sizes(j);
		rename(j->out, j->old);
		if (rename(j->tmp, j->out) == 0) {
			clear_dir(j->old, 1);
			d->result = TDIR_BUILT;
			goto out;
		}
		rename(j->old, j->out);
		d->exit = -1001;
	}
	/* Refused (or no pack for this size): no build is left, so a later start shows Hangar - List as now; but one of the same
	 * source for the other screen (the panel's, the TV's) stays. Why: the reason line of the converter's errors.txt, or a
	 * signal. */
	clear_dir(j->tmp, 1);
	if (!stamp_current(j)) clear_dir(j->out, 1);
	d->result = TDIR_REFUSED;
	if (d->exit == TC_EXIT_REFUSED) d->reason = errors_reason(j);
	else if (d->exit < 0 && d->exit > -1000) d->reason = TDIR_WHY_DAMAGED;
out:
	d->ms = (int)(mono_ms() - t0);
}

static void *builder(void *arg)
{
	(void)arg;
	sigset_t set; /* the main thread takes the signals */
	sigfillset(&set);
	int sync_sigs[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT };
	for (size_t i = 0; i < sizeof sync_sigs / sizeof sync_sigs[0]; i++) sigdelset(&set, sync_sigs[i]);
	pthread_sigmask(SIG_BLOCK, &set, NULL);
#if defined(__linux__) && !defined(PP_HOST)
	/* nice 19 and the idle I/O class for this thread, and so for the converter it starts, which inherits both
	 * (IOPRIO_WHO_PROCESS 1, who 0 = this thread, IOPRIO_CLASS_IDLE 3 << 13: include/uapi/linux/ioprio.h) */
	setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 19);
	syscall(SYS_ioprio_set, 1, 0, 3 << 13);
#endif
	for (;;) {
		pthread_mutex_lock(&g_m);
		while (!g_have_want) pthread_cond_wait(&g_cv, &g_m);
		g_cur = g_want;
		g_have_want = 0;
		g_phase = 1;
		g_cur_stop = 0;
		pthread_mutex_unlock(&g_m);
		struct pp_tdir_done d;
		run_job(&g_cur, &d);
		pthread_mutex_lock(&g_m);
		g_phase = 0;
		if (d.result == TDIR_REFUSED) {
			snprintf(g_refused, sizeof g_refused, "%s", d.id);
			g_refused_reason = d.reason;
		}
		if (g_done_n == DONE_MAX) { /* the UI has not taken them: the oldest goes */
			g_done_head = (g_done_head + 1) % DONE_MAX;
			g_done_n--;
		}
		g_done[(g_done_head + g_done_n++) % DONE_MAX] = d;
		pthread_mutex_unlock(&g_m);
		if (g_cur.wake) g_cur.wake();
	}
	return NULL;
}

void pp_tdir_prepare(const char *id, int w, int h, void (*wake)(void))
{
	const char *out = pp_tdir_build_dir(id);
	if (!*out) return;
	pthread_mutex_lock(&g_m);
	if (g_phase && !g_cur_stop && !strcmp(g_cur.id, id) && g_cur.w == w && g_cur.h == h) { /* already on it */
		g_have_want = 0;
		pthread_mutex_unlock(&g_m);
		return;
	}
	struct job *j = &g_want;
	memset(j, 0, sizeof *j);
	snprintf(j->id, sizeof j->id, "%s", id);
	snprintf(j->src, sizeof j->src, "%s/" PP_TDIR_SOURCES "/%s", games(), id);
	snprintf(j->out, sizeof j->out, "%s", out);
	snprintf(j->tmp, sizeof j->tmp, "%s/" PP_TDIR_BUILDS "/.%s.new", games(), id);
	snprintf(j->old, sizeof j->old, "%s/" PP_TDIR_BUILDS "/.%s.old", games(), id);
	j->w = w;
	j->h = h;
	j->wake = wake;
	g_have_want = 1;
	if (!strcmp(g_refused, id)) g_refused[0] = 0;
	if (g_phase) { /* another theme's job ends first */
		g_cur_stop = 1;
		if (g_pid > 0) kill(g_pid, SIGKILL);
	}
	if (!g_thread) {
		pthread_t t;
		pthread_attr_t at;
		pthread_attr_init(&at);
		pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
		pthread_attr_setstacksize(&at, 256 * 1024);
		g_thread = pthread_create(&t, &at, builder, NULL) == 0 ? 1 : -1;
		pthread_attr_destroy(&at);
	}
	if (g_thread < 0) g_have_want = 0;
	pthread_cond_signal(&g_cv);
	pthread_mutex_unlock(&g_m);
}

int pp_tdir_preparing(const char *id)
{
	pthread_mutex_lock(&g_m);
	int r = (g_phase && !g_cur_stop && !strcmp(g_cur.id, id)) || (g_have_want && !strcmp(g_want.id, id));
	for (int i = 0; i < g_done_n && !r; i++) { /* ended, its end not taken yet (pp_tdir_poll) */
		const struct pp_tdir_done *d = &g_done[(g_done_head + i) % DONE_MAX];
		r = d->result != TDIR_STOPPED && !strcmp(d->id, id);
	}
	pthread_mutex_unlock(&g_m);
	return r;
}

int pp_tdir_building(const char *id)
{
	pthread_mutex_lock(&g_m);
	int r = g_phase == 2 && !g_cur_stop && !strcmp(g_cur.id, id);
	pthread_mutex_unlock(&g_m);
	return r;
}

int pp_tdir_progress(const char *id)
{
	pthread_mutex_lock(&g_m);
	int r = g_phase == 2 && !g_cur_stop && !strcmp(g_cur.id, id) ? g_progress : -1;
	pthread_mutex_unlock(&g_m);
	return r;
}

int pp_tdir_refused(const char *id)
{
	pthread_mutex_lock(&g_m);
	int r = g_refused[0] && !strcmp(g_refused, id);
	pthread_mutex_unlock(&g_m);
	return r;
}

int pp_tdir_refused_reason(const char *id)
{
	pthread_mutex_lock(&g_m);
	int r = g_refused[0] && !strcmp(g_refused, id) ? g_refused_reason : TDIR_WHY_OTHER;
	pthread_mutex_unlock(&g_m);
	return r;
}

int pp_tdir_poll(struct pp_tdir_done *d)
{
	pthread_mutex_lock(&g_m);
	int r = g_done_n > 0;
	if (r) {
		*d = g_done[g_done_head];
		g_done_head = (g_done_head + 1) % DONE_MAX;
		g_done_n--;
	}
	pthread_mutex_unlock(&g_m);
	return r;
}

void pp_tdir_stop(void)
{
	pthread_mutex_lock(&g_m);
	g_have_want = 0;
	if (g_phase) {
		g_cur_stop = 1;
		if (g_pid > 0) kill(g_pid, SIGKILL);
	}
	pthread_mutex_unlock(&g_m);
}
