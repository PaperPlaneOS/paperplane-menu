/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the RomM downloader, pp-romm, as the menu runs it (romm.h). */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "folders.h"
#include "helper.h"
#include "pp.h"
#include "romm.h"
#include "scraper.h"
#include "wifi.h"
#include "worker.h"

/* The program beside the menu (scripts/make_frontend.py bin/pp-romm); its run folder on tmpfs. */
#define ROMM_BIN "/frontend/paperplane/bin/pp-romm"
static const char *bin(void) { return pp_env("PP_ROMM", ROMM_BIN); }
static const char *run_dir(void) { return pp_env("PP_ROMM_RUN", "/run/ppromm"); }

int pp_romm_available(void)
{
	static int known = -1;
	if (known < 0) known = access(bin(), X_OK) == 0;
	return known && pp_wifi_available();
}

static void games_path(const char *rel, char *out, size_t cap) { snprintf(out, cap, "%s/%s", pp_games_root(), rel); }

static int line_value(const char *text, const char *key, char *out, size_t cap)
{
	size_t k = strlen(key);
	out[0] = 0;
	for (const char *l = text; l && *l;) {
		if (!strncmp(l, key, k) && l[k] == '=') {
			snprintf(out, cap, "%.*s", (int)strcspn(l + k + 1, "\r\n"), l + k + 1);
			return 1;
		}
		l = strchr(l, '\n');
		if (l) l++;
	}
	return 0;
}

static void read_text(const char *path, char *text, size_t cap)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	ssize_t n = fd >= 0 ? read(fd, text, cap - 1) : 0;
	text[n > 0 ? n : 0] = 0;
	if (fd >= 0) close(fd);
}

static void run_text(const char *name, char *text, size_t cap)
{
	char path[700];
	snprintf(path, sizeof path, "%s/%s", run_dir(), name);
	read_text(path, text, cap);
}

/* Written whole under another name first; the folder is there. */
static int put_text(const char *path, const char *text)
{
	char tmp[800];
	const size_t n = strlen(text);
	snprintf(tmp, sizeof tmp, "%s.pp-tmp", path);
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0) return -1;
	int ok = write(fd, text, n) == (ssize_t)n;
	close(fd);
	if (ok && !rename(tmp, path)) return 0;
	unlink(tmp);
	return -1;
}

static void make_folders(void)
{
	static const char *const rel[] = { "PaperPlane", "PaperPlane/romm", "PaperPlane/romm/queue" };
	char path[700];
	for (size_t i = 0; i < sizeof rel / sizeof rel[0]; i++) {
		games_path(rel[i], path, sizeof path);
		mkdir(path, 0755);
	}
}

/* ---- the server ---- */

int pp_romm_server(char *out, size_t cap)
{
	char path[700], text[1200], url[300];
	games_path("PaperPlane/accounts/romm.txt", path, sizeof path);
	read_text(path, text, sizeof text);
	const int got = line_value(text, "url", url, sizeof url) && url[0];
	memset(text, 0, sizeof text); /* the token's line too */
	const char *host = strstr(url, "://");
	snprintf(out, cap, "%s", got ? (host ? host + 3 : url) : "");
	return got;
}

void pp_romm_sign_out(void)
{
	char path[700];
	games_path("PaperPlane/accounts/romm.txt", path, sizeof path);
	unlink(path);
	pp_log_event("romm", "sign_out");
}

static pid_t g_signin, g_list, g_run;
static int g_signin_ended;

int pp_romm_sign_in(const char *address, const char *code)
{
	int p[2];
	char path[700], text[300];
	if (g_signin > 0 || pipe(p)) return -1;
	fcntl(p[0], F_SETFD, FD_CLOEXEC); /* the child's copy is its standard input */
	fcntl(p[1], F_SETFD, FD_CLOEXEC);
	snprintf(path, sizeof path, "%s/signin", run_dir());
	unlink(path);
	char *argv[] = { (char *)bin(), "signin", NULL };
	pid_t pid = pp_helper_spawn(argv, p[0], -1);
	close(p[0]);
	if (pid > 0) { /* two short lines: far less than a pipe holds */
		int n = snprintf(text, sizeof text, "%s\n%s\n", address, code);
		if (write(p[1], text, (size_t)n) != n) {}
		memset(text, 0, sizeof text);
		g_signin = pid;
	}
	close(p[1]);
	pp_log_event("romm", "sign_in ok=%d", pid > 0);
	return pid > 0 ? 0 : -1;
}

int pp_romm_sign_in_done(char *result, size_t cap)
{
	char text[128];
	pp_romm_reap();
	if (g_signin > 0) return 0;
	if (!g_signin_ended) return -1;
	g_signin_ended = 0;
	run_text("signin", text, sizeof text);
	if (!line_value(text, "result", result, cap) || !result[0]) snprintf(result, cap, "failed");
	pp_log_event("romm", "sign_in result=%s", result);
	return 1;
}

int pp_romm_boxart(void)
{
	char path[700], text[200], v[8];
	games_path("PaperPlane/romm/settings.txt", path, sizeof path);
	read_text(path, text, sizeof text);
	return !line_value(text, "boxart", v, sizeof v) || strcmp(v, "off") != 0;
}

void pp_romm_set_boxart(int on)
{
	char path[700];
	make_folders();
	games_path("PaperPlane/romm/settings.txt", path, sizeof path);
	put_text(path, on ? "boxart=on\n" : "boxart=off\n");
}

/* ---- lists ---- */

int pp_romm_row_parse(char *line, struct pp_romm_row *r)
{
	char *f[7] = { line };
	int n = 1;
	for (char *p = line; *p && n < 7; p++)
		if (*p == '\t') {
			*p = 0;
			f[n++] = p + 1;
		}
	memset(r, 0, sizeof *r);
	if (n == 7) {
		r->id = atoll(f[0]);
		r->have = atoi(f[1]);
		r->size = atoll(f[2]);
		for (int i = 0; i < pp_system_count; i++)
			if (!strcmp(pp_systems[i].key, f[3])) r->sys = &pp_systems[i];
	}
	if (!r->sys || r->have < ROMM_NEW || r->have > ROMM_OTHER) {
		free(line);
		return -1;
	}
	r->file = f[4];
	r->check = f[5];
	r->title = f[6];
	r->line = line;
	return 0;
}

static void rows_free(struct pp_romm_list *l)
{
	for (int i = 0; i < l->n; i++) free(l->row[i].line);
	free(l->row);
	memset(l, 0, sizeof *l);
}

static void list_kill(void)
{
	if (g_list <= 0) return;
	kill(g_list, SIGTERM); /* it takes its curl along */
	while (waitpid(g_list, NULL, 0) < 0 && errno == EINTR) {}
	g_list = 0;
}

int pp_romm_list_start(struct pp_romm_list *l, enum pp_romm_kind kind, const struct pp_romm_row *of)
{
	static const char *const what[] = { "systems", "games", "bios" };
	char id[24] = "", key[16] = "", path[700];
	if (of) {
		snprintf(id, sizeof id, "%lld", of->id);
		snprintf(key, sizeof key, "%s", of->sys->key);
	}
	list_kill();
	rows_free(l);
	l->kind = kind;
	snprintf(l->result, sizeof l->result, "loading");
	snprintf(path, sizeof path, "%s/list", run_dir());
	unlink(path);
	char *argv[] = { (char *)bin(), "list", (char *)what[kind], of ? id : NULL, key, NULL };
	pid_t pid = pp_helper_spawn(argv, -1, -1);
	pp_log_event("romm", "list %s ok=%d", what[kind], pid > 0);
	if (pid <= 0) {
		snprintf(l->result, sizeof l->result, "failed");
		return -1;
	}
	g_list = pid;
	return 0;
}

int pp_romm_list_poll(struct pp_romm_list *l)
{
	char text[200], v[24], path[700];
	if (strcmp(l->result, "loading")) return 0;
	pp_romm_reap();
	const int ended = g_list <= 0;
	run_text("list", text, sizeof text);
	const int rows = line_value(text, "rows", v, sizeof v) ? atoi(v) : 0;
	const int total = line_value(text, "total", v, sizeof v) ? atoi(v) : 0;
	int changed = total != l->total;
	l->total = total;
	if (rows > l->n) {
		snprintf(path, sizeof path, "%s/list.tsv", run_dir());
		FILE *f = fopen(path, "re");
		char *line = NULL;
		size_t cap = 0;
		ssize_t n;
		int had = l->n;
		if (f && !fseek(f, l->at, SEEK_SET)) {
			while (had < rows && (n = getline(&line, &cap, f)) > 0 && line[n - 1] == '\n') {
				l->at += n;
				had++;
				line[n - 1] = 0;
				if (l->n == l->cap) {
					int want = l->cap ? l->cap * 2 : 128;
					struct pp_romm_row *more = realloc(l->row, (size_t)want * sizeof *more);
					if (!more) break;
					l->row = more;
					l->cap = want;
				}
				char *keep = strdup(line);
				if (keep && !pp_romm_row_parse(keep, &l->row[l->n])) l->n++;
			}
			changed = 1;
		}
		free(line);
		if (f) fclose(f);
	}
	if (line_value(text, "result", v, sizeof v) && strcmp(v, "loading")) snprintf(l->result, sizeof l->result, "%.15s", v);
	else if (ended) snprintf(l->result, sizeof l->result, "failed"); /* without its last word */
	if (strcmp(l->result, "loading")) {
		pp_log_event("romm", "list result=%s rows=%d", l->result, l->n);
		changed = 1;
	}
	return changed;
}

void pp_romm_list_end(struct pp_romm_list *l)
{
	list_kill();
	rows_free(l);
}

/* ---- the queue ---- */

static void job_path(enum pp_romm_kind kind, long long id, char *out, size_t cap)
{
	snprintf(out, cap, "%s/PaperPlane/romm/queue/%c%lld", pp_games_root(), kind == ROMM_BIOS ? 'b' : 'g', id);
}

int pp_romm_queue_toggle(enum pp_romm_kind kind, struct pp_romm_row *r)
{
	static unsigned long long last;
	char path[700], text[1600];
	job_path(kind, r->id, path, sizeof path);
	if (r->have == ROMM_QUEUED) {
		if (unlink(path) && errno != ENOENT) return -1;
		pp_romm_row_follow(kind, r);
		return 0;
	}
	if (r->have != ROMM_NEW && r->have != ROMM_OTHER) return 0;
	/* the order they were asked in, across restarts and whatever the clock says */
	if (!last) {
		char dir[700], v[32];
		games_path("PaperPlane/romm/queue", dir, sizeof dir);
		DIR *d = opendir(dir);
		struct dirent *e;
		while (d && (e = readdir(d))) {
			char p[1000];
			if (e->d_name[0] == '.') continue;
			snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
			read_text(p, text, sizeof text);
			line_value(text, "seq", v, sizeof v);
			if (strtoull(v, NULL, 10) > last) last = strtoull(v, NULL, 10);
		}
		if (d) closedir(d);
	}
	if (kind == ROMM_BIOS)
		snprintf(text, sizeof text, "seq=%llu\nsystem=%s\ntitle=%s\nname=%s\nfrom=%s\nsize=%lld\ncrc=%s\n", ++last, r->sys->key, r->file, r->file,
		         r->title, r->size, r->check);
	else
		snprintf(text, sizeof text, "seq=%llu\nsystem=%s\ntitle=%s\n", ++last, r->sys->key, r->title);
	make_folders();
	if (put_text(path, text)) return -1;
	r->have = ROMM_QUEUED;
	return 0;
}

int pp_romm_row_follow(enum pp_romm_kind kind, struct pp_romm_row *r)
{
	static struct pp_roms roms;
	char path[1200];
	if (r->have != ROMM_QUEUED) return 0;
	job_path(kind, r->id, path, sizeof path);
	if (access(path, F_OK) == 0) return 0;
	r->have = ROMM_NEW;
	if (kind == ROMM_BIOS) {
		snprintf(path, sizeof path, "%s/Bios/%s", pp_games_root(), r->file);
		if (access(path, F_OK) == 0) r->have = ROMM_HERE;
		return 1;
	}
	pp_roms_read(pp_games_root(), r->sys, &roms);
	for (int i = 0; i < roms.n && r->have == ROMM_NEW; i++) {
		snprintf(path, sizeof path, "%s/Roms/%s/%s", pp_games_root(), roms.dir[i].name, r->file);
		if (access(path, F_OK) == 0) r->have = ROMM_HERE;
	}
	return 1;
}

int pp_romm_queue_count(void)
{
	char dir[700];
	int n = 0;
	games_path("PaperPlane/romm/queue", dir, sizeof dir);
	DIR *d = opendir(dir);
	struct dirent *e;
	while (d && (e = readdir(d)))
		if ((e->d_name[0] == 'g' || e->d_name[0] == 'b') && !strchr(e->d_name, '.')) n++;
	if (d) closedir(d);
	return n;
}

/* ---- a run ---- */

static int g_holds, g_stopped; /* the holds on; whether the run's group has been sent SIGSTOP */
static struct pp_romm_state g_back;
static unsigned long long g_back_next;

static void signal_run(int sig)
{
	if (g_run > 0 && kill(-g_run, sig) != 0) kill(g_run, sig);
}

static void apply_holds(void)
{
	if (g_run <= 0) return;
	if (g_holds && !g_stopped) {
		signal_run(SIGSTOP);
		g_stopped = 1;
		pp_log_event("romm", "hold why=%d", g_holds);
	} else if (!g_holds && g_stopped) {
		signal_run(SIGCONT);
		g_stopped = 0;
		pp_log_event("romm", "release");
	}
}

void pp_romm_hold(int why)
{
	g_holds |= why;
	apply_holds();
}

void pp_romm_release(int why)
{
	g_holds &= ~why;
	apply_holds();
}

void pp_romm_battery(int valid, int percent, int plugged)
{
	if (!valid) return;
	if (!plugged && percent < PP_SCR_LOW_PERCENT) pp_romm_hold(PP_SCR_HOLD_BATTERY);
	else if (plugged || percent >= PP_SCR_OK_PERCENT) pp_romm_release(PP_SCR_HOLD_BATTERY);
}

int pp_romm_active(void) { return g_run > 0; }

int pp_romm_start(void)
{
	char path[700];
	if (g_run > 0) return 0;
	snprintf(path, sizeof path, "%s/state", run_dir());
	unlink(path); /* the last run's */
	char *argv[] = { (char *)bin(), "start", NULL };
	pid_t pid = pp_helper_spawn(argv, -1, -1);
	pp_log_event("romm", "start ok=%d", pid > 0);
	if (pid <= 0) return -1;
	g_run = pid;
	g_stopped = 0;
	g_back_next = 0;
	apply_holds(); /* the battery's: from the start */
	return 0;
}

static void end_run(int sig)
{
	signal_run(sig);
	if (g_stopped) signal_run(SIGCONT); /* a held run takes it now */
	g_stopped = 0;
}

void pp_romm_stop(void)
{
	pp_log_event("romm", "stop");
	if (g_run > 0) {
		end_run(SIGUSR1);
		return;
	}
	char dir[700], p[1000];
	games_path("PaperPlane/romm/queue", dir, sizeof dir);
	DIR *d = opendir(dir);
	struct dirent *e;
	while (d && (e = readdir(d))) {
		if (e->d_name[0] == '.') continue;
		snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
		unlink(p);
	}
	if (d) closedir(d);
}

void pp_romm_end(void)
{
	list_kill();
	if (g_run <= 0) return;
	pp_log_event("romm", "end_run");
	end_run(SIGTERM);
}

#define END_NOW_TRIES 50
#define END_NOW_STEP_US 20000

void pp_romm_end_now(void)
{
	pp_romm_end();
	for (int i = 0; g_run > 0 && i < 2 * END_NOW_TRIES; i++) {
		if (i == END_NOW_TRIES) signal_run(SIGKILL);
		if (waitpid(g_run, NULL, WNOHANG) == g_run) g_run = 0;
		else usleep(END_NOW_STEP_US);
	}
}

int pp_romm_reap(void)
{
	int ended = 0, st;
	if (g_signin > 0 && waitpid(g_signin, &st, WNOHANG) == g_signin) {
		g_signin = 0;
		g_signin_ended = 1;
	}
	if (g_list > 0 && waitpid(g_list, &st, WNOHANG) == g_list) g_list = 0;
	if (g_run > 0 && waitpid(g_run, &st, WNOHANG) == g_run) {
		pp_log_event("romm", "ended status=%d", WIFEXITED(st) ? WEXITSTATUS(st) : -1);
		g_run = 0;
		g_stopped = 0;
		ended = 1;
	}
	return ended;
}

void pp_romm_parse_state(const char *text, struct pp_romm_state *out)
{
	static const char *const runs[] = { "", "running", "waiting", "done", "stopped", "failed" };
	static const struct { const char *key; size_t off; } nums[] = {
		{ "done", offsetof(struct pp_romm_state, done) }, { "total", offsetof(struct pp_romm_state, total) },
		{ "failed", offsetof(struct pp_romm_state, failed) }, { "gen", offsetof(struct pp_romm_state, gen) },
	};
	char v[32];
	memset(out, 0, sizeof *out);
	line_value(text, "state", v, sizeof v);
	for (int i = 1; i < (int)(sizeof runs / sizeof runs[0]); i++)
		if (!strcmp(v, runs[i])) out->run = i;
	line_value(text, "reason", out->reason, sizeof out->reason);
	line_value(text, "system", out->system, sizeof out->system);
	line_value(text, "name", out->name, sizeof out->name);
	line_value(text, "changed", out->changed, sizeof out->changed);
	for (size_t i = 0; i < sizeof nums / sizeof nums[0]; i++) {
		line_value(text, nums[i].key, v, sizeof v);
		const long x = strtol(v, NULL, 10);
		*(int *)((char *)out + nums[i].off) = x < 0 ? 0 : x > 10000000 ? 10000000 : (int)x;
	}
	if (line_value(text, "size", v, sizeof v) && atoll(v) > 0) out->size = atoll(v);
	if (line_value(text, "bytes", v, sizeof v) && atoll(v) > 0) out->bytes = atoll(v);
}

void pp_romm_read_state(struct pp_romm_state *out)
{
	char text[1200];
	run_text("state", text, sizeof text);
	pp_romm_parse_state(text, out);
	/* a run the menu no longer has (ended without its last word): not under way */
	if (g_run <= 0 && (out->run == ROMM_RUN_RUNNING || out->run == ROMM_RUN_WAITING)) out->run = ROMM_RUN_STOPPED;
	if (g_run > 0 && (g_holds & PP_SCR_HOLD_BATTERY)) {
		out->run = ROMM_RUN_WAITING;
		snprintf(out->reason, sizeof out->reason, "battery");
	}
}

int pp_romm_status(unsigned long long now, char *count, size_t cap)
{
	if (g_run <= 0) return 0;
	if (now >= g_back_next) {
		pp_romm_read_state(&g_back);
		if (g_back.run != ROMM_RUN_NONE) g_back_next = now + PP_ROMM_BACK_MS;
	}
	snprintf(count, cap, "%d/%d", g_back.done, g_back.total);
	return 1;
}

int pp_romm_awake(void) { return g_run > 0 && !g_holds; }
