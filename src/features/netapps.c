/* PaperPlane menu: PaperPlane's network services around games, and their switches. GPL-2.0-only, see LICENSE. */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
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

int pp_sync_now(void)
{
	if (!pp_netapp_available(PP_NET_SYNCTHING)) return -1;
	int err = pp_base_command("ppsync", "scan", "sync_now");
	pp_log_event("netapp_cmd", "app=ppsync word=scan%s%s", err ? " spawn=" : "", err ? strerror(err) : "");
	return err ? -1 : 0;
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
