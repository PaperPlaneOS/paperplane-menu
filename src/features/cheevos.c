/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: RetroAchievements, as the menu runs it (cheevos.h). */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include "cheevos.h"
#include "helper.h"
#include "pp.h"
#include "ss_util.h"
#include "systems.h"
#include "wifi.h"
#include "worker.h"

/* The program beside the menu (scripts/make_frontend.py bin/pp-raproxy); its run folder on tmpfs. */
#define CHV_BIN "/frontend/paperplane/bin/pp-raproxy"
#define CHV_FILE "PaperPlane/accounts/retroachievements.txt"
#define CHV_QUEUE "PaperPlane/achievements/queue"
#define PSP_FOLDER "Saves/PSP/SYSTEM"
#define PSP_TOKEN PSP_FOLDER "/ppsspp_retroachievements.dat"
/* The same port each time, so ppsspp.ini, which names it, is not written again for every game. */
#define CHV_PORT 47836
/* The server's address the menu gives the emulators; in ppsspp.ini it marks the login as the menu's. */
#define CHV_HOST "http://127.0.0.1:"

static const char *bin(void) { return pp_env("PP_RAPROXY", CHV_BIN); }
static const char *run_dir(void) { return pp_env("PP_RAPROXY_RUN", "/run/ppraproxy"); }
static void games_path(const char *rel, char *out, size_t cap) { snprintf(out, cap, "%s/%s", pp_games_root(), rel); }

int pp_chv_available(void)
{
	static int known = -1;
	if (known < 0) known = pp_wifi_available() && access(bin(), X_OK) == 0;
	return known;
}

/* ---- the account ---- */

/* key's value in text, whole: 0 when it is not there or fills out (cut short). */
static int value(const char *text, const char *key, char *out, size_t cap)
{
	return ss_kv(text, key, out, cap) && strlen(out) < cap - 1;
}

/* Fit for a line of RetroArch's or PPSSPP's settings: printable, and nothing that ends a quoted value. */
static int plain(const char *s)
{
	if (!*s) return 0;
	for (; *s; s++)
		if ((unsigned char)*s <= ' ' || *s == '"' || *s == '\\' || *s == 127) return 0;
	return 1;
}

void pp_chv_parse(const char *text, struct pp_chv_account *a)
{
	char v[16];
	memset(a, 0, sizeof *a);
	if (!value(text, "user", a->user, sizeof a->user) || !value(text, "token", a->token, sizeof a->token) ||
	    !plain(a->user) || !plain(a->token)) {
		memset(a, 0, sizeof *a);
		return;
	}
	a->enabled = !ss_kv(text, "enabled", v, sizeof v) || strcmp(v, "off") != 0;
	a->mode = !ss_kv(text, "mode", v, sizeof v) ? CHV_OFFLINE
	        : !strcmp(v, "hardcore") ? CHV_HARDCORE : !strcmp(v, "plain") ? CHV_PLAIN : CHV_OFFLINE;
}

int pp_chv_format(const struct pp_chv_account *a, char *out, size_t cap)
{
	static const char *const modes[] = { "plain", "offline", "hardcore" };
	int n = snprintf(out, cap, "user=%s\ntoken=%s\nenabled=%s\nmode=%s\n", a->user, a->token, a->enabled ? "on" : "off",
	                 modes[a->mode >= CHV_PLAIN && a->mode <= CHV_HARDCORE ? a->mode : CHV_OFFLINE]);
	return n < 0 || (size_t)n >= cap ? -1 : n;
}

int pp_chv_read(struct pp_chv_account *a)
{
	char path[700], text[600];
	games_path(CHV_FILE, path, sizeof path);
	ss_read_small(path, text, sizeof text); /* none: empty */
	pp_chv_parse(text, a);
	memset(text, 0, sizeof text);
	return a->user[0] != 0;
}

int pp_chv_write(const struct pp_chv_account *a)
{
	char path[700], text[600];
	int n = pp_chv_format(a, text, sizeof text);
	games_path(CHV_FILE, path, sizeof path);
	int r = n < 0 ? -1 : ss_write_file(path, text, (size_t)n);
	memset(text, 0, sizeof text);
	pp_log_event("cheevos", "set enabled=%d mode=%d ok=%d", a->enabled, a->mode, r == 0);
	return r;
}

/* ---- the login ---- */

static pid_t g_login; /* until its result is taken */

int pp_chv_login(const char *user, const char *password)
{
	int p[2];
	char path[700], text[400];
	if (g_login > 0) return -1;
	int n = snprintf(text, sizeof text, "%s\n%s\n", user, password);
	if (n < 0 || n >= (int)sizeof text || pipe(p)) {
		memset(text, 0, sizeof text);
		return -1;
	}
	fcntl(p[0], F_SETFD, FD_CLOEXEC); /* the child's copy is its standard input */
	fcntl(p[1], F_SETFD, FD_CLOEXEC);
	snprintf(path, sizeof path, "%s/login", run_dir());
	unlink(path);
	char *argv[] = { (char *)bin(), "login", NULL };
	pid_t pid = pp_helper_spawn(argv, p[0], -1);
	close(p[0]);
	/* two short lines: far less than a pipe holds, so the write never waits */
	if (pid > 0 && write(p[1], text, (size_t)n) != n) pp_log("cheevos: login: %s", strerror(errno));
	memset(text, 0, sizeof text);
	close(p[1]);
	pp_log_event("cheevos", "login started=%d", pid > 0);
	if (pid < 0) return -1;
	g_login = pid;
	return 0;
}

static int g_look = 1; /* whether anything waits is not known: at the start, after a login or a game */

int pp_chv_login_done(char *result, size_t cap)
{
	int st;
	char path[700], text[256];
	if (g_login > 0 && waitpid(g_login, &st, WNOHANG) == 0) return 0;
	g_login = 0;
	snprintf(path, sizeof path, "%s/login", run_dir());
	if (ss_read_small(path, text, sizeof text) < 0 || !ss_kv(text, "result", result, cap) || !result[0]) snprintf(result, cap, "failed");
	if (!strcmp(result, "ok")) g_look = 1; /* what this account left waiting */
	pp_log_event("cheevos", "login result=%s", result);
	return 1;
}

void pp_chv_login_cancel(void)
{
	int st;
	char path[700];
	if (g_login <= 0) return;
	kill(g_login, SIGTERM); /* at once; the account's file, if it is being written, is finished and goes below */
	while (waitpid(g_login, &st, 0) < 0 && errno == EINTR) {}
	g_login = 0;
	games_path(CHV_FILE, path, sizeof path);
	unlink(path);
	pp_log_event("cheevos", "login cancelled");
}

/* ---- what each game gets ---- */

int pp_chv_cfg(const struct pp_chv_account *a, int port, char *out, size_t cap)
{
	int n;
	out[0] = 0;
	if (!a->user[0]) return 0;
	if (!a->enabled) {
		n = snprintf(out, cap, "cheevos_enable = \"false\"\n");
	} else {
		char host[40] = "";
		if (a->mode == CHV_OFFLINE && port) snprintf(host, sizeof host, CHV_HOST "%d", port);
		n = snprintf(out, cap, "cheevos_enable = \"true\"\ncheevos_username = \"%s\"\ncheevos_password = \"\"\ncheevos_token = \"%s\"\n"
		             "cheevos_hardcore_mode_enable = \"%s\"\ncheevos_custom_host = \"%s\"\n", a->user, a->token,
		             a->mode == CHV_HARDCORE ? "true" : "false", host);
	}
	return n < 0 || (size_t)n >= cap ? -1 : n;
}

enum { INI_KEYS = 5 };
static const char *const g_ini_key[INI_KEYS] = { "AchievementsEnable", "AchievementsUserName", "AchievementsHost",
                                                 "AchievementsChallengeMode", "AchievementsSaveStateInHardcoreMode" };

/* The keys not yet had, written to out: the length. */
static size_t ini_missing(char *out, const int had[INI_KEYS], const char *const val[INI_KEYS])
{
	size_t o = 0;
	for (int k = 0; k < INI_KEYS; k++)
		if (!had[k]) o += (size_t)sprintf(out + o, "%s = %s\n", g_ini_key[k], val[k]);
	return o;
}

char *pp_chv_ini(const char *text, const struct pp_chv_account *a, int port)
{
	char host[40] = "";
	const char *val[INI_KEYS] = { a ? "True" : "False", a ? a->user : "", host, a && a->mode == CHV_HARDCORE ? "True" : "False", "False" };
	int had[INI_KEYS] = { 0 }, in = 0, seen = 0, changed = 0;
	size_t o = 0, more;
	char *out = malloc(strlen(text) + 512);
	if (!out) return NULL;
	if (a) snprintf(host, sizeof host, CHV_HOST "%d", port);
	for (const char *l = text; *l;) {
		size_t n = strcspn(l, "\n"), len = n + (l[n] == '\n');
		const char *s = l == text && !strncmp(l, "\xef\xbb\xbf", 3) ? l + 3 : l; /* PPSSPP's byte order mark */
		if (*s == '[') {
			if (in && (more = ini_missing(out + o, had, val)) > 0) {
				o += more;
				changed = 1;
				for (int k = 0; k < INI_KEYS; k++) had[k] = 1;
			}
			in = !strncmp(s, "[Achievements]", 14);
			seen |= in;
		} else if (in) {
			size_t kl = strcspn(s, " =\r\n");
			int k = 0;
			while (k < INI_KEYS && !(strlen(g_ini_key[k]) == kl && !strncmp(s, g_ini_key[k], kl))) k++;
			if (k < INI_KEYS) {
				const char *v = s + kl + strspn(s + kl, " =");
				size_t vl = strcspn(v, "\r\n");
				if (had[k] || vl != strlen(val[k]) || strncmp(v, val[k], vl)) {
					changed = 1;
					if (!had[k]) o += (size_t)sprintf(out + o, "%s = %s\n", g_ini_key[k], val[k]);
					had[k] = 1;
					l += len;
					continue;
				}
				had[k] = 1;
			}
		}
		memcpy(out + o, l, len);
		o += len;
		if (!l[n]) out[o++] = '\n'; /* the last line, cut short */
		l += len;
	}
	if (!seen) o += (size_t)sprintf(out + o, "[Achievements]\n");
	more = in || !seen ? ini_missing(out + o, had, val) : 0;
	out[o + more] = 0;
	if (changed || more) return out;
	free(out);
	return NULL;
}

int pp_chv_ini_ours(const char *text)
{
	static const char key[] = "AchievementsHost";
	int in = 0;
	for (const char *l = text; *l; l += strcspn(l, "\n"), l += *l == '\n') {
		const char *s = l == text && !strncmp(l, "\xef\xbb\xbf", 3) ? l + 3 : l;
		if (*s == '[') in = !strncmp(s, "[Achievements]", 14);
		if (!in || strncmp(s, key, sizeof key - 1)) continue;
		s += sizeof key - 1;
		s += strspn(s, " =");
		return !strncmp(s, CHV_HOST, sizeof CHV_HOST - 1);
	}
	return 0;
}

/* PPSSPP's ppsspp.ini and token file brought up to date for a, or cleared (a NULL) of what the menu wrote (a login made
 * inside PPSSPP stays): each written only when it changes. No ppsspp.ini yet: its lines in the run folder, which
 * run-ppsspp.sh adds to the one it writes. */
static void ppsspp_files(const struct pp_chv_account *a, int port)
{
	enum { INI_MAX = 256 * 1024 };
	char ini[700], dat[700], first[700], token[128];
	games_path(PSP_FOLDER "/ppsspp.ini", ini, sizeof ini);
	games_path(PSP_TOKEN, dat, sizeof dat);
	snprintf(first, sizeof first, "%s/ppsspp-achievements", pp_env("PAPERPLANE_RUN", "/run/paperplane"));
	unlink(first);
	const int had = ss_read_small(dat, token, sizeof token) >= 0;
	if (!a && !had) return;
	size_t n = 0;
	char *text = ss_read_file(ini, INI_MAX, &n), *now = NULL;
	if (!a && text && !pp_chv_ini_ours(text)) {
		free(text);
		memset(token, 0, sizeof token);
		return;
	}
	if (n > 0 && (now = pp_chv_ini(text, a, port))) {
		int ok = ss_write_file(ini, now, strlen(now)) == 0;
		pp_log_event("cheevos", "ppsspp_ini on=%d ok=%d", a != NULL, ok);
	} else if (n == 0 && a && (now = pp_chv_ini("", a, port))) {
		int fd = open(first, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
		if (fd >= 0) {
			if (write(fd, now, strlen(now)) < 0) pp_log("cheevos: %s: %s", first, strerror(errno));
			close(fd);
		}
	}
	free(now);
	free(text);
	if (!a) {
		unlink(dat);
	} else if (!had || strcmp(token, a->token)) {
		char dir[700];
		games_path(PSP_FOLDER, dir, sizeof dir);
		ss_mkdirs(dir);
		if (ss_write_file(dat, a->token, strlen(a->token))) pp_log("cheevos: %s: %s", dat, strerror(errno));
	}
	memset(token, 0, sizeof token);
}

void pp_chv_logout(void)
{
	char path[700];
	games_path(CHV_FILE, path, sizeof path);
	unlink(path);
	ppsspp_files(NULL, 0);
	pp_log_event("cheevos", "logout");
}

/* ---- a game ---- */

static struct pp_chv_account g_acc; /* the prepared game's, enabled 0 when it gets none */
static int g_sock = -1, g_port;
static pid_t g_serve, g_flush;
static pid_t g_old[4]; /* pp-raproxys told to end: each may take 2 s over an unlock it was sending */
static int reap_old(void);

int pp_chv_system(const struct pp_system *sys)
{
	return !sys || !(sys->flags & (PP_SYS_F_PORTS | PP_SYS_F_NO_CHEEVOS));
}

int pp_chv_hardcore(const struct pp_system *sys)
{
	struct pp_chv_account a;
	if (!pp_chv_system(sys) || !pp_chv_available()) return 0;
	return pp_chv_read(&a) && a.enabled && a.mode == CHV_HARDCORE;
}

/* The loopback interface up (PaperPlane leaves it down until something needs it: its netapps.sh na_loopback). */
static void loopback_up(int s)
{
#ifdef __linux__
	struct ifreq r;
	memset(&r, 0, sizeof r);
	snprintf(r.ifr_name, sizeof r.ifr_name, "lo");
	if (ioctl(s, SIOCGIFFLAGS, &r) || (r.ifr_flags & IFF_UP)) return;
	r.ifr_flags |= IFF_UP;
	if (ioctl(s, SIOCSIFFLAGS, &r)) pp_log("cheevos: lo: %s", strerror(errno));
#else
	(void)s;
#endif
}

/* The listening socket on 127.0.0.1: CHV_PORT, or any port when that one is taken. */
static void open_socket(void)
{
	struct sockaddr_in at;
	socklen_t len = sizeof at;
	int one = 1, s = socket(AF_INET, SOCK_STREAM, 0);
	g_port = 0;
	if (s < 0) return;
	fcntl(s, F_SETFD, FD_CLOEXEC);
	loopback_up(s);
	setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
	memset(&at, 0, sizeof at);
	at.sin_family = AF_INET;
	at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	at.sin_port = htons((uint16_t)atoi(pp_env("PP_RAPROXY_PORT", "0")));
	if (!at.sin_port) at.sin_port = htons(CHV_PORT);
	if (bind(s, (struct sockaddr *)&at, sizeof at)) {
		at.sin_port = 0;
		if (bind(s, (struct sockaddr *)&at, sizeof at)) goto no;
	}
	if (listen(s, 16) || getsockname(s, (struct sockaddr *)&at, &len)) goto no;
	g_sock = s;
	g_port = ntohs(at.sin_port);
	return;
no:
	pp_log("cheevos: listen: %s", strerror(errno));
	close(s);
}

void pp_chv_game_prepare(const struct pp_system *sys, int sa)
{
	memset(&g_acc, 0, sizeof g_acc);
	g_port = 0;
	if (!pp_chv_available()) return;
	reap_old(); /* from game to game (main.c quick_*) the main loop, which does it, does not run */
	const int in = pp_chv_read(&g_acc);
	if (!pp_chv_system(sys)) g_acc.enabled = 0;
	const int on = in && g_acc.enabled;
	if (g_flush > 0) kill(g_flush, SIGTERM); /* the unlocks left go after the game */
	if (on && (sa || g_acc.mode == CHV_OFFLINE)) open_socket();
	if (sa) ppsspp_files(on && g_port ? &g_acc : NULL, g_port);
	if (in) pp_log_event("cheevos", "game enabled=%d mode=%d proxy=%d", on, g_acc.mode, g_port != 0);
}

int pp_chv_game_hardcore(void) { return g_acc.enabled && g_acc.mode == CHV_HARDCORE; }

int pp_chv_game_cfg(char *out, size_t cap) { return pp_chv_cfg(&g_acc, g_port, out, cap); }

void pp_chv_game_started(void)
{
	if (g_sock < 0) return;
	char *argv[] = { (char *)bin(), "serve", g_acc.mode == CHV_OFFLINE ? "offline" : "pass", "3", NULL };
	g_serve = pp_helper_spawn(argv, -1, g_sock);
	if (g_serve < 0) pp_log("cheevos: %s: %s", bin(), strerror(errno));
	close(g_sock);
	g_sock = -1;
}

void pp_chv_game_ended(void)
{
	if (g_sock >= 0) { /* no game started */
		close(g_sock);
		g_sock = -1;
	}
	if (g_serve > 0) {
		kill(g_serve, SIGTERM); /* it closes its port at once: the next game's is free */
		for (size_t i = 0; i < sizeof g_old / sizeof g_old[0]; i++) {
			if (g_old[i] > 0) continue;
			g_old[i] = g_serve;
			break;
		}
		g_serve = 0;
	}
	if (g_acc.user[0]) g_look = 1;
	memset(&g_acc, 0, sizeof g_acc);
}

/* ---- the unlocks waiting ---- */

/* The pp-raproxys told to end, reaped; how many are left. */
static int reap_old(void)
{
	int st, left = 0;
	for (size_t i = 0; i < sizeof g_old / sizeof g_old[0]; i++) {
		if (g_old[i] > 0 && waitpid(g_old[i], &st, WNOHANG) != 0) g_old[i] = 0;
		left += g_old[i] > 0;
	}
	return left;
}

static int g_connected;
static uint64_t g_retry; /* 0: none due */

void pp_chv_background(uint64_t now, int connected)
{
	int st;
	const int old = reap_old();
	if (g_flush > 0 && waitpid(g_flush, &st, WNOHANG) == g_flush) {
		int rc = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
		g_flush = 0;
		/* a refused login: nothing goes before the next one */
		g_retry = rc == 0 || rc == 2 ? 0 : now + PP_CHV_RETRY_MS;
		pp_log_event("cheevos", "flush rc=%d", rc);
	}
	if (connected && !g_connected) g_look = 1;
	g_connected = connected;
	if (!connected || g_flush > 0 || old || g_login > 0 || !(g_look || (g_retry && now >= g_retry))) return;
	g_look = 0;
	g_retry = 0;
	char path[700];
	games_path(CHV_QUEUE, path, sizeof path); /* there only while something waits */
	if (access(path, F_OK)) return;
	games_path(CHV_FILE, path, sizeof path);
	if (access(path, F_OK) || !pp_chv_available()) return;
	char *argv[] = { (char *)bin(), "flush", NULL };
	g_flush = pp_helper_spawn(argv, -1, -1);
	pp_log_event("cheevos", "flush started=%d", g_flush > 0);
}

int pp_chv_timeout(uint64_t now)
{
	if (g_flush > 0 || reap_old()) return PP_CHV_POLL_MS;
	if (g_retry && g_connected) return g_retry <= now ? 0 : (int)(g_retry - now);
	return -1;
}

void pp_chv_end(void)
{
	pp_chv_login_cancel();
	if (g_flush > 0) kill(g_flush, SIGTERM);
}
