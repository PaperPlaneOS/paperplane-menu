/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the scraper, pp-scrape, as the menu runs it (scraper.h). */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "gamescard.h"
#include "helper.h"
#include "pp.h"
#include "scraper.h"
#include "wifi.h"
#include "worker.h"

/* The program beside the menu (scripts/make_frontend.py bin/pp-scrape); its run folder on tmpfs. */
#define SCR_BIN "/frontend/paperplane/bin/pp-scrape"
static const char *bin(void) { return pp_env("PP_SCRAPE", SCR_BIN); }
static const char *run_dir(void) { return pp_env("PP_SCRAPE_RUN", "/run/ppscrape"); }

static atomic_int g_available = 0;
static int g_checked;

int pp_scr_available(void) { return atomic_load(&g_available); }

void pp_scr_check(void)
{
	if (g_checked) return;
	g_checked = 1;
	if (!pp_wifi_available() || access(bin(), X_OK)) return;
	char *argv[] = { (char *)bin(), "--has-key", NULL };
	pid_t pid = pp_helper_spawn(argv, -1, -1);
	int st = 0;
	if (pid > 0) {
		while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
	}
	int ok = pid > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0;
	atomic_store(&g_available, ok);
	pp_log_event("scraper", "available=%d", ok);
}

/* ---- the choices ---- */

static const char *const g_tick_key[SCR_T_COUNT] = { "boxart", "screenshot", "label", "video", "rating", "synopsis" };
static const char *const g_region_key[SCR_R_COUNT] = { "auto", "us", "eu", "jp", "wor" };

void pp_scr_settings_default(struct pp_scr_settings *s)
{
	static const int on[SCR_T_COUNT] = { 1, 0, 1, 0, 1, 1 };
	memset(s, 0, sizeof *s);
	memcpy(s->tick, on, sizeof on);
	s->region = SCR_R_AUTO;
	s->all = 1;
}

static int line_value(const char *text, const char *key, char *out, size_t cap)
{
	size_t k = strlen(key);
	out[0] = 0;
	for (const char *l = text; l && *l;) {
		if (!strncmp(l, key, k) && l[k] == '=') {
			size_t n = strcspn(l + k + 1, "\r\n");
			if (n >= cap) n = cap - 1;
			memcpy(out, l + k + 1, n);
			out[n] = 0;
			return 1;
		}
		l = strchr(l, '\n');
		if (l) l++;
	}
	return 0;
}

void pp_scr_settings_parse(const char *text, struct pp_scr_settings *s)
{
	char v[PP_SCR_SYSTEMS_MAX];
	pp_scr_settings_default(s);
	for (int t = 0; t < SCR_T_COUNT; t++)
		if (line_value(text, g_tick_key[t], v, sizeof v)) s->tick[t] = !strcmp(v, "on");
	if (line_value(text, "overwrite", v, sizeof v)) s->overwrite = !strcmp(v, "on");
	if (line_value(text, "region", v, sizeof v))
		for (int r = 0; r < SCR_R_COUNT; r++)
			if (!strcmp(v, g_region_key[r])) s->region = r;
	if (line_value(text, "systems", v, sizeof v) && strcmp(v, "all")) {
		s->all = 0;
		/* folders only: letters and digits, comma-separated */
		size_t o = 0;
		for (const char *p = v; *p && o + 1 < sizeof s->systems; p++)
			if ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == ',') s->systems[o++] = *p;
		s->systems[o] = 0;
	}
}

int pp_scr_settings_format(const struct pp_scr_settings *s, char *out, size_t cap)
{
	size_t o = 0;
	for (int t = 0; t < SCR_T_COUNT; t++) o += (size_t)snprintf(out + o, o < cap ? cap - o : 0, "%s=%s\n", g_tick_key[t], s->tick[t] ? "on" : "off");
	o += (size_t)snprintf(out + o, o < cap ? cap - o : 0, "overwrite=%s\nregion=%s\nsystems=%s\n", s->overwrite ? "on" : "off",
	                      g_region_key[s->region >= 0 && s->region < SCR_R_COUNT ? s->region : 0], s->all ? "all" : s->systems);
	return o < cap ? (int)o : -1;
}

static void games_path(const char *rel, char *out, size_t cap) { snprintf(out, cap, "%s/%s", pp_games_root(), rel); }

void pp_scr_settings_read(struct pp_scr_settings *s)
{
	char path[700], text[1200] = "";
	games_path("PaperPlane/scraper/settings.txt", path, sizeof path);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd >= 0) {
		ssize_t n = read(fd, text, sizeof text - 1);
		text[n > 0 ? n : 0] = 0;
		close(fd);
	}
	pp_scr_settings_parse(text, s);
}

int pp_scr_settings_write(const struct pp_scr_settings *s)
{
	char dir[700], path[760], tmp[780], text[1200];
	int n = pp_scr_settings_format(s, text, sizeof text);
	if (n < 0) return -1;
	games_path("PaperPlane/scraper", dir, sizeof dir);
	char parent[700];
	games_path("PaperPlane", parent, sizeof parent);
	mkdir(parent, 0755);
	mkdir(dir, 0755);
	snprintf(path, sizeof path, "%s/settings.txt", dir);
	snprintf(tmp, sizeof tmp, "%s/.pp-tmp-settings", dir);
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0) return -1;
	int ok = write(fd, text, (size_t)n) == n;
	close(fd);
	if (!ok || pp_rename_synced(tmp, path)) {
		unlink(tmp);
		return -1;
	}
	return 0;
}

int pp_scr_system_chosen(const struct pp_scr_settings *s, const char *folder)
{
	if (s->all) return 1;
	size_t n = strlen(folder);
	for (const char *p = s->systems; *p;) {
		size_t k = strcspn(p, ",");
		if (k == n && !strncasecmp(p, folder, n)) return 1;
		p += k + (p[k] == ',');
	}
	return 0;
}

void pp_scr_system_set(struct pp_scr_settings *s, const char *folder, int on)
{
	char out[PP_SCR_SYSTEMS_MAX] = "";
	size_t n = strlen(folder), o = 0;
	for (const char *p = s->systems; *p;) {
		size_t k = strcspn(p, ",");
		if (k && !(k == n && !strncasecmp(p, folder, n)) && o + k + 2 < sizeof out) {
			o += (size_t)snprintf(out + o, sizeof out - o, "%s%.*s", o ? "," : "", (int)k, p);
		}
		p += k + (p[k] == ',');
	}
	if (on && o + n + 2 < sizeof out) snprintf(out + o, sizeof out - o, "%s%s", o ? "," : "", folder);
	snprintf(s->systems, sizeof s->systems, "%s", out);
	s->all = 0;
}

/* ---- the account ---- */

int pp_scr_account_user(char *out, size_t cap)
{
	char path[700], text[600] = "";
	games_path("PaperPlane/accounts/screenscraper.txt", path, sizeof path);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) {
		out[0] = 0;
		return 0;
	}
	ssize_t n = read(fd, text, sizeof text - 1);
	close(fd);
	text[n > 0 ? n : 0] = 0;
	int got = line_value(text, "user", out, cap) && out[0];
	memset(text, 0, sizeof text); /* the password line too */
	return got;
}

void pp_scr_sign_out(void)
{
	char path[700];
	games_path("PaperPlane/accounts/screenscraper.txt", path, sizeof path);
	unlink(path);
	pp_log_event("scraper", "sign_out");
}

static pid_t g_signin;

int pp_scr_sign_in(const char *user, const char *password)
{
	if (g_signin > 0) return -1;
	int p[2];
	if (pipe(p)) return -1;
	fcntl(p[0], F_SETFD, FD_CLOEXEC); /* the child's copy is its standard input */
	fcntl(p[1], F_SETFD, FD_CLOEXEC);
	char *argv[] = { (char *)bin(), "signin", NULL };
	char sres[700];
	snprintf(sres, sizeof sres, "%s/signin", run_dir());
	unlink(sres);
	pid_t pid = pp_helper_spawn(argv, p[0], -1);
	close(p[0]);
	if (pid < 0) {
		close(p[1]);
		return -1;
	}
	/* two short lines: far less than a pipe holds, so the write never waits */
	char text[300];
	int n = snprintf(text, sizeof text, "%s\n%s\n", user, password);
	if (n > 0 && n < (int)sizeof text && write(p[1], text, (size_t)n) != n) n = -1;
	memset(text, 0, sizeof text);
	close(p[1]);
	g_signin = pid;
	pp_log_event("scraper", "sign_in");
	return 0;
}

static int g_signin_status = -1; /* the ended sign-in's exit status, until read */

int pp_scr_sign_in_done(char *result, size_t cap, long long *today, long long *max)
{
	pp_scr_reap();
	if (g_signin > 0) return 0;
	if (g_signin_status < 0) return -1;
	g_signin_status = -1;
	char path[700], text[256] = "", v[32];
	snprintf(path, sizeof path, "%s/signin", run_dir());
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd >= 0) {
		ssize_t n = read(fd, text, sizeof text - 1);
		text[n > 0 ? n : 0] = 0;
		close(fd);
	}
	if (!line_value(text, "result", result, cap) || !result[0]) snprintf(result, cap, "failed");
	*today = line_value(text, "today", v, sizeof v) && v[0] ? atoll(v) : -1;
	*max = line_value(text, "max", v, sizeof v) && v[0] && atoll(v) > 0 ? atoll(v) : -1;
	pp_log_event("scraper", "sign_in result=%s", result);
	return 1;
}

/* ---- a run ---- */

static pid_t g_run;
static int g_holds, g_stopped; /* the holds on; whether the run's group has been sent SIGSTOP */
static struct pp_scr_state g_back; /* the state as the background last read it (back_state) */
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
		pp_log_event("scraper", "hold why=%d", g_holds);
	} else if (!g_holds && g_stopped) {
		signal_run(SIGCONT);
		g_stopped = 0;
		pp_log_event("scraper", "release");
	}
}

void pp_scr_hold(int why)
{
	g_holds |= why;
	apply_holds();
}

void pp_scr_release(int why)
{
	g_holds &= ~why;
	apply_holds();
}

void pp_scr_battery(int valid, int percent, int plugged)
{
	if (!valid) return;
	if (!(g_holds & PP_SCR_HOLD_BATTERY) && !plugged && percent < PP_SCR_LOW_PERCENT) {
		pp_log_event("scraper", "hold battery=%d", percent);
		pp_scr_hold(PP_SCR_HOLD_BATTERY);
	} else if ((g_holds & PP_SCR_HOLD_BATTERY) && (plugged || percent >= PP_SCR_OK_PERCENT)) {
		pp_log_event("scraper", "release battery=%d plugged=%d", percent, plugged);
		pp_scr_release(PP_SCR_HOLD_BATTERY);
	}
}

int pp_scr_active(void) { return g_run > 0; }

/* The card of the job in the run folder: its key's text, "" for the system card (or no such file). */
static void job_card(char out[PP_GC_KEY_LEN + 1])
{
	char path[700];
	games_path("PaperPlane/scraper/run/card.txt", path, sizeof path);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	ssize_t n = fd >= 0 ? read(fd, out, PP_GC_KEY_LEN) : 0;
	if (fd >= 0) close(fd);
	out[n > 0 ? n : 0] = 0;
	out[strcspn(out, "\r\n")] = 0;
}

static int job_is_here(void)
{
	char of[PP_GC_KEY_LEN + 1], now[PP_GC_KEY_LEN];
	job_card(of);
	return !strcmp(of, pp_gc_key_text(pp_gc_card(), now));
}

int pp_scr_job_left(void)
{
	char path[700];
	games_path("PaperPlane/scraper/run/job.txt", path, sizeof path);
	return access(path, F_OK) == 0 && job_is_here();
}

/* Before a run: another card's job goes, and the new one is this card's. */
static void job_begin(void)
{
	static const char *const files[] = { "job.txt", "journal.txt" };
	char rel[80], path[700], key[PP_GC_KEY_LEN];
	if (job_is_here()) return;
	for (int i = 0; i < 2; i++) {
		snprintf(rel, sizeof rel, "PaperPlane/scraper/run/%s", files[i]);
		games_path(rel, path, sizeof path);
		unlink(path);
	}
	games_path("PaperPlane/scraper", path, sizeof path);
	mkdir(path, 0755);
	games_path("PaperPlane/scraper/run", path, sizeof path);
	mkdir(path, 0755);
	games_path("PaperPlane/scraper/run/card.txt", path, sizeof path);
	unlink(path);
	if (!pp_gc_key_text(pp_gc_card(), key)[0]) return;
	FILE *f = fopen(path, "we");
	if (!f) return;
	fprintf(f, "%s\n", key);
	fclose(f);
}

int pp_scr_start(const char *lang)
{
	if (g_run > 0) return -1;
	char *argv[] = { (char *)bin(), "start", "--lang", (char *)lang, NULL };
	char st[700];
	snprintf(st, sizeof st, "%s/state", run_dir());
	unlink(st); /* the last run's: the new one writes its own at once */
	job_begin();
	pid_t pid = pp_helper_spawn(argv, -1, -1);
	pp_log_event("scraper", "start lang=%s ok=%d", lang, pid > 0);
	if (pid < 0) return -1;
	g_run = pid;
	g_stopped = 0;
	g_back_next = 0;
	if (g_holds) apply_holds(); /* the battery's hold: from the start */
	return 0;
}

void pp_scr_stop(void)
{
	if (g_run <= 0) return;
	pp_log_event("scraper", "stop");
	signal_run(SIGUSR1);
	if (g_stopped) {
		signal_run(SIGCONT); /* a held run takes its stop now */
		g_stopped = 0;
	}
}

void pp_scr_end(void)
{
	if (g_run <= 0) return;
	pp_log_event("scraper", "end_run");
	signal_run(SIGTERM);
	if (g_stopped) signal_run(SIGCONT);
}

#define END_NOW_TRIES 50
#define END_NOW_STEP_US 20000

void pp_scr_end_now(void)
{
	pp_scr_end();
	for (int i = 0; g_run > 0 && i < 2 * END_NOW_TRIES; i++) {
		if (i == END_NOW_TRIES) signal_run(SIGKILL);
		if (waitpid(g_run, NULL, WNOHANG) == g_run) {
			g_run = 0;
			g_stopped = 0;
		} else {
			usleep(END_NOW_STEP_US);
		}
	}
}

int pp_scr_reap(void)
{
	int ended = 0, st;
	if (g_signin > 0 && waitpid(g_signin, &st, WNOHANG) == g_signin) {
		g_signin_status = WIFEXITED(st) ? WEXITSTATUS(st) : 255;
		g_signin = 0;
	}
	if (g_run > 0 && waitpid(g_run, &st, WNOHANG) == g_run) {
		pp_log_event("scraper", "ended status=%d", WIFEXITED(st) ? WEXITSTATUS(st) : -1);
		g_run = 0;
		g_stopped = 0;
		ended = 1;
	}
	return ended;
}

void pp_scr_parse_state(const char *text, struct pp_scr_state *out)
{
	static const char *const runs[] = { "", "preparing", "running", "waiting", "done", "stopped", "failed" };
	char v[200];
	memset(out, 0, sizeof *out);
	out->today = out->max = -1;
	if (line_value(text, "state", v, sizeof v))
		for (int i = 1; i < (int)(sizeof runs / sizeof runs[0]); i++)
			if (!strcmp(v, runs[i])) out->run = i;
	line_value(text, "reason", out->reason, sizeof out->reason);
	line_value(text, "system", out->system, sizeof out->system);
	line_value(text, "changed", out->changed, sizeof out->changed);
	static const struct { const char *key; size_t off; } nums[] = {
		{ "done", offsetof(struct pp_scr_state, done) }, { "total", offsetof(struct pp_scr_state, total) },
		{ "found", offsetof(struct pp_scr_state, found) }, { "notfound", offsetof(struct pp_scr_state, notfound) },
		{ "failed", offsetof(struct pp_scr_state, failed) }, { "skipped", offsetof(struct pp_scr_state, skipped) },
		{ "gen", offsetof(struct pp_scr_state, gen) },
	};
	for (size_t i = 0; i < sizeof nums / sizeof nums[0]; i++) {
		if (!line_value(text, nums[i].key, v, sizeof v)) continue;
		long x = strtol(v, NULL, 10);
		*(int *)((char *)out + nums[i].off) = x < 0 ? 0 : x > 10000000 ? 10000000 : (int)x;
	}
	if (line_value(text, "today", v, sizeof v) && v[0]) out->today = atoll(v);
	if (line_value(text, "max", v, sizeof v) && atoll(v) > 0) out->max = atoll(v);
}

void pp_scr_read_state(struct pp_scr_state *out)
{
	char path[700], text[1024] = "";
	snprintf(path, sizeof path, "%s/state", run_dir());
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd >= 0) {
		ssize_t n = read(fd, text, sizeof text - 1);
		text[n > 0 ? n : 0] = 0;
		close(fd);
	}
	pp_scr_parse_state(text, out);
	/* a run the menu no longer has (ended without its last word, or another menu's): not under way */
	if (g_run <= 0 && (out->run == SCR_RUN_PREPARING || out->run == SCR_RUN_RUNNING || out->run == SCR_RUN_WAITING))
		out->run = SCR_RUN_STOPPED;
	if (g_run > 0 && (g_holds & PP_SCR_HOLD_BATTERY)) {
		out->run = SCR_RUN_WAITING;
		snprintf(out->reason, sizeof out->reason, "battery");
	}
}

static const struct pp_scr_state *back_state(unsigned long long now)
{
	if (now >= g_back_next) {
		pp_scr_read_state(&g_back);
		if (g_back.run != SCR_RUN_NONE) g_back_next = now + PP_SCR_BACK_MS; /* a just-started run's first state soon */
	}
	return &g_back;
}

int pp_scr_status(unsigned long long now, char *count, size_t cap)
{
	if (g_run <= 0) return 0;
	const struct pp_scr_state *s = back_state(now);
	snprintf(count, cap, "%d/%d", s->done, s->total);
	return 1;
}

int pp_scr_keeps_awake(const struct pp_scr_state *s, uint64_t waited_ms, const char **why)
{
	switch (s->run) {
	case SCR_RUN_PREPARING:
	case SCR_RUN_RUNNING: return 1;
	case SCR_RUN_WAITING:
		if (!strcmp(s->reason, "daily")) {
			*why = "daily";
			return 0;
		}
		if (waited_ms < (uint64_t)PP_SCR_AWAKE_WAIT_S * 1000u) return 1;
		*why = "waited";
		return 0;
	default: *why = "ended"; return 0;
	}
}

int pp_scr_awake(uint64_t now)
{
	static int was, waiting;
	static uint64_t wait_since;
	const char *why = g_run > 0 && g_holds ? "held" : "ended";
	int on = 0;
	if (g_run > 0 && !g_holds) {
		const struct pp_scr_state *s = back_state(pp_now_ms());
		if (s->run == SCR_RUN_WAITING && !waiting) wait_since = now;
		waiting = s->run == SCR_RUN_WAITING;
		on = pp_scr_keeps_awake(s, waiting ? now - wait_since : 0, &why);
	} else waiting = 0;
	if (on != was) {
		if (on) pp_log_event("scraper", "awake=1");
		else pp_log_event("scraper", "awake=0 why=%s", why);
		was = on;
	}
	return on;
}
