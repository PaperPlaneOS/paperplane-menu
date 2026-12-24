/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: PaperPlane's network services around games, their switches, and what their screens read and
 * start. */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "netapps.h"
#include "pp.h"
#include "testlog.h"
#include "wifi.h"

/* Per service: its script in /lib/paperplane, its program, its run folder (pid file), its name in /proc/PID/stat and
 * its switch on GAMES. The run folders and /proc can be moved for the host tests. */
static const struct {
	const char *script, *program_env, *program, *run_env, *run, *comm, *games;
} g_app[PP_NET_COUNT] = {
	[PP_NET_TAILSCALE] = { "ppts", "PP_TAILSCALED", "/usr/sbin/tailscaled", "PP_PPTS_RUN", "/run/ppts", "tailscaled",
	                       "PaperPlane/tailscale/enabled" },
	[PP_NET_SYNCTHING] = { "ppsync", "PP_SYNCTHING", "/usr/sbin/syncthing", "PP_PPSYNC_RUN", "/run/ppsync", "syncthing",
	                       "PaperPlane/sync/enabled" },
};

extern char **environ;

static const char *net_run(void) { return pp_env("PP_PPNET_RUN", "/run/ppnet"); }

int pp_netapp_available(enum pp_netapp app)
{
	static atomic_int known[PP_NET_COUNT] = { -1, -1 };
	if ((unsigned)app >= PP_NET_COUNT) return 0;
	int k = atomic_load(&known[app]);
	if (k < 0) {
		char script[300];
		snprintf(script, sizeof script, "%s/%s", pp_env("PAPERPLANE_LIB", "/lib/paperplane"), g_app[app].script);
		k = pp_wifi_available() && access(script, X_OK) == 0 &&
		    access(pp_env(g_app[app].program_env, g_app[app].program), X_OK) == 0;
		atomic_store(&known[app], k);
	}
	return k;
}

int pp_netapp_read(enum pp_netapp app)
{
	if ((unsigned)app >= PP_NET_COUNT) return 0;
	char path[600], c = '0';
	snprintf(path, sizeof path, "%s/%s", pp_env("PAPERPLANE_GAMES", "/mnt/games"), g_app[app].games); /* pp_games_root */
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd >= 0) {
		if (read(fd, &c, 1) != 1) c = '0';
		close(fd);
	}
	return c == '1';
}

int pp_netapp_set(enum pp_netapp app, int on)
{
	if (!pp_netapp_available(app)) return -1;
	int err = pp_base_command(g_app[app].script, on ? "on" : "off", NULL);
	pp_log_event("netapp_cmd", "app=%s word=%s%s%s", g_app[app].script, on ? "on" : "off", err ? " spawn=" : "",
	             err ? strerror(err) : "");
	return err ? -1 : 0;
}

long pp_sync_now(void)
{
	if (!pp_netapp_available(PP_NET_SYNCTHING)) return -1;
	return pp_netapp_command(PP_NET_SYNCTHING, "scan", "sync_now", NULL, NULL);
}

/* The pid in a service's pid file when that process is still the service (its name in /proc/PID/stat), else 0. */
static pid_t service_pid(enum pp_netapp app)
{
	char path[400], buf[256];
	snprintf(path, sizeof path, "%s/pid", pp_env(g_app[app].run_env, g_app[app].run));
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return 0;
	ssize_t n = read(fd, buf, sizeof buf - 1);
	close(fd);
	if (n <= 0) return 0;
	buf[n] = 0;
	long pid = 0;
	for (char *p = buf; *p >= '0' && *p <= '9'; p++) {
		pid = pid * 10 + (*p - '0');
		if (pid > 4194304) return 0;
	}
	if (pid <= 1) return 0;
	snprintf(path, sizeof path, "%s/%ld/stat", pp_env("PP_PROC", "/proc"), pid);
	fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return 0;
	n = read(fd, buf, sizeof buf - 1);
	close(fd);
	if (n <= 0) return 0;
	buf[n] = 0;
	char want[40];
	snprintf(want, sizeof want, " (%s) ", g_app[app].comm);
	return strstr(buf, want) == strchr(buf, ' ') ? (pid_t)pid : 0;
}

/* SIGSTOP or SIGCONT to a service's process group (its own session: setsid), else to the process. */
static int signal_service(pid_t pid, int sig)
{
	return kill(-pid, sig) == 0 || kill(pid, sig) == 0;
}

static int g_held; /* the hold is ours: written before this game */

void pp_netapps_hold(void)
{
	if (!pp_netapp_available(PP_NET_TAILSCALE) && !pp_netapp_available(PP_NET_SYNCTHING)) return;
	char path[400], line[24];
	/* The hold first, then the pid files: a service that starts meanwhile freezes itself (netapps.sh). */
	mkdir(net_run(), 0700);
	snprintf(path, sizeof path, "%s/held", net_run());
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
	if (fd >= 0) {
		int n = snprintf(line, sizeof line, "%ld\n", (long)getpid());
		if (write(fd, line, (size_t)n) != n) n = -1;
		close(fd);
		g_held = n > 0;
	}
	int stopped[PP_NET_COUNT] = { 0, 0 };
	for (int a = 0; a < PP_NET_COUNT; a++) {
		pid_t pid = service_pid(a);
		if (pid > 0) stopped[a] = signal_service(pid, SIGSTOP);
	}
	if (stopped[0] || stopped[1] || pp_testlog)
		pp_log_event("netapps_hold", "held=%d tailscale=%d syncthing=%d", g_held, stopped[0], stopped[1]);
}

/* Something for "ppnet release" to do: a service runs (Syncthing rescans), or a start waits (ppnet's pending/). */
static int release_due(int running)
{
	if (running) return 1;
	char path[400];
	struct stat st;
	snprintf(path, sizeof path, "%s/pending", net_run());
	if (stat(path, &st) != 0) return 0;
	for (int a = 0; a < PP_NET_COUNT; a++) {
		snprintf(path, sizeof path, "%s/pending/%s", net_run(), a == PP_NET_TAILSCALE ? "ts" : "sync");
		if (access(path, F_OK) == 0) return 1;
	}
	return 0;
}

void pp_netapps_release(void)
{
	if (!pp_netapp_available(PP_NET_TAILSCALE) && !pp_netapp_available(PP_NET_SYNCTHING)) return;
	char path[400];
	snprintf(path, sizeof path, "%s/held", net_run());
	if (unlink(path) != 0 && errno != ENOENT) pp_log_event("netapps_release", "unlink=%s", strerror(errno));
	g_held = 0;
	int resumed[PP_NET_COUNT] = { 0, 0 }, running = 0;
	for (int a = 0; a < PP_NET_COUNT; a++) {
		pid_t pid = service_pid(a);
		if (pid > 0) {
			resumed[a] = signal_service(pid, SIGCONT);
			running = 1;
		}
	}
	int err = -1;
	if (release_due(running)) err = pp_base_command("ppnet", "release", NULL);
	if (running || err >= 0 || pp_testlog)
		pp_log_event("netapps_release", "tailscale=%d syncthing=%d release=%s", resumed[0], resumed[1],
		             err < 0 ? "none" : err ? strerror(err) : "started");
}

#define CARD_STOP_MS 6000 /* ppsync waits at most 3 s for another command of its own, then for the process to go */

void pp_netapps_card_stop(void)
{
	const char *run = pp_env(g_app[PP_NET_SYNCTHING].run_env, g_app[PP_NET_SYNCTHING].run);
	char path[300];
	pid_t pid = -1;
	int done = 0;
	if (!pp_netapp_available(PP_NET_SYNCTHING) || access(run, F_OK) != 0) return; /* never started */
	const uint64_t t0 = pp_now_ms();
	snprintf(path, sizeof path, "%s/%s", pp_env("PAPERPLANE_LIB", "/lib/paperplane"), g_app[PP_NET_SYNCTHING].script);
	char *argv[] = { path, (char *)"stop", (char *)"card", NULL };
	posix_spawn_file_actions_t fa;
	posix_spawn_file_actions_init(&fa);
	for (int fd = 0; fd < 3; fd++) posix_spawn_file_actions_addopen(&fa, fd, "/dev/null", O_RDWR, 0);
	const int err = posix_spawn(&pid, path, &fa, NULL, argv, environ);
	posix_spawn_file_actions_destroy(&fa);
	while (!err && !(done = waitpid(pid, NULL, WNOHANG) != 0) && pp_now_ms() - t0 < CARD_STOP_MS) usleep(10000);
	const pid_t left = service_pid(PP_NET_SYNCTHING);
	if (left > 0) signal_service(left, SIGKILL);
	pp_log_event("netapps_card", "stopped=%d killed=%d ms=%llu", done, left > 0, (unsigned long long)(pp_now_ms() - t0));
}

void pp_netapps_card_follow(void)
{
	if (pp_netapp_available(PP_NET_SYNCTHING) && pp_netapp_read(PP_NET_SYNCTHING))
		pp_netapp_command(PP_NET_SYNCTHING, "follow", "card", NULL, NULL);
}

/* ---- the screens' commands, and what they read ---- */

#define NET_CHILDREN 8
static pid_t g_children[NET_CHILDREN]; /* the commands started here and not reaped yet */

static void reap(void)
{
	for (int i = 0; i < NET_CHILDREN; i++)
		if (g_children[i] > 0 && waitpid(g_children[i], NULL, WNOHANG) != 0) g_children[i] = 0;
}

void pp_netapps_reap(void) { reap(); }

long pp_netapp_command(enum pp_netapp app, const char *word, const char *a1, const char *a2, const char *a3)
{
	if ((unsigned)app >= PP_NET_COUNT || !pp_netapp_available(app)) return -1;
	reap();
	int slot = -1;
	for (int i = 0; i < NET_CHILDREN && slot < 0; i++)
		if (g_children[i] <= 0) slot = i;
	if (slot < 0) { /* as many under way as are kept: a later poll asks again */
		pp_log_event("netapp_cmd", "app=%s word=%s busy=1", g_app[app].script, word);
		return -1;
	}
	char path[300];
	snprintf(path, sizeof path, "%s/%s", pp_env("PAPERPLANE_LIB", "/lib/paperplane"), g_app[app].script);
	posix_spawn_file_actions_t fa;
	posix_spawn_file_actions_init(&fa);
	for (int fd = 0; fd < 3; fd++) posix_spawn_file_actions_addopen(&fa, fd, "/dev/null", O_RDWR, 0);
	char *argv[] = { path, (char *)word, (char *)a1, (char *)a2, (char *)a3, NULL };
	pid_t pid;
	int err = posix_spawn(&pid, path, &fa, NULL, argv, environ);
	posix_spawn_file_actions_destroy(&fa);
	/* The refreshes come every few seconds while a screen is open: only on a test boot, and never their
	 * arguments (folder and device IDs, names). */
	int quiet = !strcmp(word, "refresh") || !strcmp(word, "screen");
	if (err || !quiet || pp_testlog)
		pp_log_event("netapp_cmd", "app=%s word=%s%s%s%s", g_app[app].script, word, a1 && !strcmp(word, "act") ? " change=" : "",
		             a1 && !strcmp(word, "act") ? a1 : "", err ? " spawn=failed" : "");
	if (err) return -1;
	g_children[slot] = pid;
	return pid;
}

int pp_netapp_done(long pid)
{
	if (pid <= 0) return 1;
	for (int i = 0; i < NET_CHILDREN; i++) {
		if (g_children[i] != (pid_t)pid) continue;
		if (waitpid(g_children[i], NULL, WNOHANG) == 0) return 0;
		g_children[i] = 0;
		return 1;
	}
	return 1;
}

/* A small file of a run folder (NAME under the folder ENV names, else DFLT), whole or cut to cap - 1 bytes; -1 when
 * it cannot be read. */
static ssize_t read_run(const char *env, const char *dflt, const char *name, char *buf, size_t cap)
{
	char path[400];
	snprintf(path, sizeof path, "%s/%s", pp_env(env, dflt), name);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	size_t got = 0;
	while (got < cap - 1) {
		ssize_t r = read(fd, buf + got, cap - 1 - got);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) break;
		got += (size_t)r;
	}
	close(fd);
	buf[got] = 0;
	return (ssize_t)got;
}

/* dst: the first line of text (no line break), cut to fit. */
static void first_line(char *dst, size_t cap, const char *text)
{
	size_t n = strcspn(text, "\r\n");
	if (n >= cap) n = cap - 1;
	memcpy(dst, text, n);
	dst[n] = 0;
}

/* The state and error files common to both services, and whether the process runs. */
static void read_state(enum pp_netapp app, int *state, char *error, size_t errcap, long *pid)
{
	char buf[64];
	*pid = service_pid(app);
	*state = PP_NS_OFF;
	if (read_run(g_app[app].run_env, g_app[app].run, "state", buf, sizeof buf) > 0) {
		if (!strncmp(buf, "on", 2) && *pid > 0) *state = PP_NS_ON;
		else if (!strncmp(buf, "pending", 7)) *state = PP_NS_PENDING;
		else if (!strncmp(buf, "failed", 6)) *state = PP_NS_FAILED;
	}
	error[0] = 0;
	if (*state == PP_NS_FAILED && read_run(g_app[app].run_env, g_app[app].run, "error", buf, sizeof buf) > 0)
		first_line(error, errcap, buf);
}

void pp_ts_read(struct pp_ts_status *out)
{
	long pid;
	memset(out, 0, sizeof *out);
	if (!pp_netapp_available(PP_NET_TAILSCALE)) return;
	read_state(PP_NET_TAILSCALE, &out->state, out->error, sizeof out->error, &pid);
	if (out->state != PP_NS_ON) return;
	char buf[512];
	ssize_t n = read_run(g_app[PP_NET_TAILSCALE].run_env, g_app[PP_NET_TAILSCALE].run, "summary", buf, sizeof buf);
	for (const char *p = buf; n > 0 && *p; ) {
		const char *nl = strchr(p, '\n');
		size_t len = nl ? (size_t)(nl - p) : strlen(p);
		char line[200];
		if (len >= sizeof line) len = sizeof line - 1;
		memcpy(line, p, len);
		line[len] = 0;
		if (!strncmp(line, "backend=", 8)) snprintf(out->backend, sizeof out->backend, "%s", line + 8);
		else if (!strncmp(line, "name=", 5)) snprintf(out->name, sizeof out->name, "%s", line + 5);
		else if (!strncmp(line, "address=", 8)) snprintf(out->address, sizeof out->address, "%s", line + 8);
		if (!nl) break;
		p = nl + 1;
	}
	if (!strcmp(out->backend, "unknown")) out->backend[0] = 0;
	/* The link only as Tailscale gives it: https://login.tailscale.com/... (ppts copies nothing else there). */
	if (read_run(g_app[PP_NET_TAILSCALE].run_env, g_app[PP_NET_TAILSCALE].run, "login_url", buf, sizeof buf) > 0) {
		first_line(out->login_url, sizeof out->login_url, buf);
		if (strncmp(out->login_url, "https://login.tailscale.com/", 28)) out->login_url[0] = 0;
	}
	memset(buf, 0, sizeof buf);
}

/* One tab-separated field of a record into dst (cut to fit; -1 when it does not fit and must not be cut). Moves *p past
 * it. */
static int field(const char **p, const char *end, char *dst, size_t cap, int whole)
{
	const char *t = memchr(*p, '\t', (size_t)(end - *p));
	const char *fe = t ? t : end;
	size_t n = (size_t)(fe - *p);
	int ok = 0;
	if (n >= cap) {
		if (whole) ok = -1;
		n = cap - 1;
	}
	memcpy(dst, *p, n);
	dst[n] = 0;
	*p = t ? t + 1 : end;
	return ok;
}

static int by_label(const void *a, const void *b)
{
	return strcasecmp(((const struct pp_sync_offer *)a)->label, ((const struct pp_sync_offer *)b)->label);
}

static int by_name(const void *a, const void *b)
{
	return strcasecmp(((const struct pp_sync_device *)a)->name, ((const struct pp_sync_device *)b)->name);
}

int pp_sync_parse_screen(const char *text, size_t len, struct pp_sync_screen *out)
{
	memset(out, 0, sizeof *out);
	const char *p = text, *end = text + len;
	while (p < end) {
		const char *nl = memchr(p, '\n', (size_t)(end - p));
		const char *le = nl ? nl : end;
		char word[16];
		const char *f = p;
		int bad = 0;
		if (field(&f, le, word, sizeof word, 0) == 0 && f <= le) {
			if (!strcmp(word, "folder") && out->nfolders < PP_SYNC_MAX) {
				struct pp_sync_folder *d = &out->folders[out->nfolders];
				char on[4];
				bad |= field(&f, le, d->id, sizeof d->id, 1);
				field(&f, le, on, sizeof on, 0);
				field(&f, le, d->path, sizeof d->path, 0);
				field(&f, le, d->label, sizeof d->label, 0);
				d->on = on[0] == '1';
				if (!bad && d->id[0]) out->nfolders++;
			} else if (!strcmp(word, "offer") && out->noffers < PP_SYNC_MAX) {
				struct pp_sync_offer *o = &out->offers[out->noffers];
				bad |= field(&f, le, o->folder, sizeof o->folder, 1);
				bad |= field(&f, le, o->device, sizeof o->device, 1);
				field(&f, le, o->label, sizeof o->label, 0);
				field(&f, le, o->from, sizeof o->from, 0);
				if (!bad && o->folder[0] && o->device[0]) out->noffers++;
			} else if ((!strcmp(word, "device") && out->ndevices < PP_SYNC_MAX) ||
			           (!strcmp(word, "asking") && out->nasking < PP_SYNC_MAX)) {
				int asking = word[0] == 'a';
				struct pp_sync_device *d = asking ? &out->asking[out->nasking] : &out->devices[out->ndevices];
				char c[4] = "0";
				bad |= field(&f, le, d->id, sizeof d->id, 1);
				if (!asking) field(&f, le, c, sizeof c, 0);
				field(&f, le, d->name, sizeof d->name, 0);
				d->connected = c[0] == '1';
				if (!bad && d->id[0]) {
					if (asking) out->nasking++;
					else out->ndevices++;
				}
			}
		}
		const char *eq = memchr(p, '=', (size_t)(le - p));
		if (eq && !memchr(p, '\t', (size_t)(eq - p))) {
			size_t kl = (size_t)(eq - p);
			char val[PP_SYNC_ID];
			size_t vl = (size_t)(le - eq - 1);
			if (vl >= sizeof val) vl = sizeof val - 1;
			memcpy(val, eq + 1, vl);
			val[vl] = 0;
#define KEY(k) (kl == sizeof(k) - 1 && !memcmp(p, k, kl))
			if (KEY("pid")) out->pid = strtol(val, NULL, 10);
			else if (KEY("me")) snprintf(out->me, sizeof out->me, "%s", val);
			else if (KEY("name")) snprintf(out->name, sizeof out->name, "%s", val);
			else if (KEY("user")) snprintf(out->user, sizeof out->user, "%s", val);
			else if (KEY("default_password")) out->default_password = !strcmp(val, "1");
			else if (KEY("status"))
				out->status = !strcmp(val, "nodevices") ? PP_SYNC_NODEVICES : !strcmp(val, "notconnected") ? PP_SYNC_NOTCONNECTED
				            : !strcmp(val, "syncing") ? PP_SYNC_SYNCING : !strcmp(val, "uptodate") ? PP_SYNC_UPTODATE
				            : PP_SYNC_UNKNOWN;
#undef KEY
		}
		p = nl ? nl + 1 : end;
	}
	qsort(out->offers, (size_t)out->noffers, sizeof out->offers[0], by_label);
	qsort(out->asking, (size_t)out->nasking, sizeof out->asking[0], by_name);
	out->valid = out->pid > 0 && out->me[0];
	return out->valid ? 0 : -1;
}

void pp_sync_read(struct pp_sync_status *out)
{
	static char buf[32768];
	memset(out, 0, sizeof *out);
	if (!pp_netapp_available(PP_NET_SYNCTHING)) return;
	read_state(PP_NET_SYNCTHING, &out->state, out->error, sizeof out->error, &out->pid);
	if (out->state != PP_NS_ON) return;
	ssize_t n = read_run(g_app[PP_NET_SYNCTHING].run_env, g_app[PP_NET_SYNCTHING].run, "screen", buf, sizeof buf);
	/* Another Syncthing's file (from before a restart) says nothing about this one. */
	if (n > 0 && pp_sync_parse_screen(buf, (size_t)n, &out->screen) == 0 && out->screen.pid != out->pid)
		memset(&out->screen, 0, sizeof out->screen);
}
