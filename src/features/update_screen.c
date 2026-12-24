/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the Update screen, About's Version and the notice after an update (update_screen.h). */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "draw.h"
#include "lang.h"
#include "layout.h"
#include "testlog.h"
#include "ui.h"
#include "ui_colours.h"
#include "update.h"
#include "update_screen.h"
#include "wifi.h"
#include "worker.h"

extern char **environ;

#define LAY pp_layout
#define TEXT_X (LAY.margin)

/* The texts, in English: pp_tr where drawn. The version shown is at most "999.999.999"
 * (PaperPlane's MAJOR.MINOR.PATCH). */
#define TXT_CHECKING N_("Checking...")
#define TXT_FOUND N_("Update file found \xc2\xb7 %s")
#define TXT_NONE N_("No update file")
#define TXT_CURRENT N_("Up to date")
#define TXT_INVALID N_("Update file not valid")
#define TXT_DEVICE N_("Not for this device")
/* Every "reflash" result (check, install, online, download): the update is for this device, but the card needs a new
 * image. */
#define TXT_REFLASH N_("Reflash needed")
#define TXT_FAILED N_("Update not installed")
#define TXT_BATTERY N_("Battery low: connect the charger")
#define TXT_INSTALLING N_("Installing... %d%%")
#define TXT_RESTARTING N_("Restarting...")
#define TXT_UPDATED N_("Updated to %s")
#define TXT_AVAILABLE N_("Update available \xc2\xb7 %s")
#define TXT_DOWNLOADING N_("Downloading... %d%%")
#define TXT_WIFI_OFF N_("Wi-Fi is off")
#define TXT_CONNECT N_("Failed to connect")
#define TXT_NOSPACE N_("Not enough space on GAMES")
#define LONGEST_VERSION "999.999.999"
/* The Beta channel's word (Settings > Update channel's value), after the title's " · " (pp_usc_title). */
#define TXT_BETA N_("Beta")
#define HINT_CANCEL N_("B Cancel")

/* The screen's phases. A source of updates gives a result (none, found, not valid, not for this device), and found
 * offers its action on A; the action runs with its progress, then restarts or says why not. The check over the
 * network (X, where the image can) is the second source: its result (available) offers the download on A, which brings
 * the file to GAMES and then the first source's check again. Each phase is one entry of g_phase: its message, its
 * colour, its action, and whether X starts the check over the network there. */
enum phase {
	US_CHECKING, US_NONE, US_FOUND, US_BATTERY, US_INVALID, US_DEVICE, US_INSTALLING, US_RESTARTING, US_FAILED,
	US_CURRENT, US_REFLASH, US_ONLINE, US_AVAILABLE, US_DOWNLOADING, US_CONNECT, US_NOSPACE, US_WIFI_OFF,
};
enum action { ACT_NOTHING, ACT_INSTALL, ACT_DOWNLOAD };
static const struct {
	const char *text;  /* NULL: the phase draws its own (found, available, installing, downloading) */
	int warn;          /* in the warning colour */
	int action;        /* what A does */
	int busy;          /* the screen cannot be left; nothing sleeps */
	int x;             /* X starts the check over the network */
	int net;           /* a check over the network or a download runs: B stops it, back to the phase before */
} g_phase[] = {
	[US_CHECKING] = { TXT_CHECKING, 0, ACT_NOTHING, 0, 0, 0 },
	[US_NONE] = { TXT_NONE, 0, ACT_NOTHING, 0, 1, 0 },
	[US_FOUND] = { NULL, 0, ACT_INSTALL, 0, 1, 0 },
	[US_BATTERY] = { NULL, 0, ACT_INSTALL, 0, 1, 0 }, /* found, and the battery line under it */
	[US_INVALID] = { TXT_INVALID, 1, ACT_NOTHING, 0, 1, 0 },
	[US_DEVICE] = { TXT_DEVICE, 1, ACT_NOTHING, 0, 1, 0 },
	[US_INSTALLING] = { NULL, 0, ACT_NOTHING, 1, 0, 0 },
	[US_RESTARTING] = { TXT_RESTARTING, 0, ACT_NOTHING, 1, 0, 0 },
	[US_FAILED] = { TXT_FAILED, 1, ACT_NOTHING, 0, 1, 0 },
	[US_CURRENT] = { TXT_CURRENT, 0, ACT_NOTHING, 0, 1, 0 },
	[US_REFLASH] = { TXT_REFLASH, 1, ACT_NOTHING, 0, 1, 0 },
	[US_ONLINE] = { TXT_CHECKING, 0, ACT_NOTHING, 0, 0, 1 },
	[US_AVAILABLE] = { NULL, 0, ACT_DOWNLOAD, 0, 1, 0 },
	[US_DOWNLOADING] = { NULL, 0, ACT_NOTHING, 0, 0, 1 },
	[US_CONNECT] = { TXT_CONNECT, 1, ACT_NOTHING, 0, 1, 0 },
	[US_NOSPACE] = { TXT_NOSPACE, 1, ACT_NOTHING, 0, 1, 0 },
	[US_WIFI_OFF] = { TXT_WIFI_OFF, 1, ACT_NOTHING, 0, 1, 0 },
};
/* The footer by A's action (enum action) and whether X starts the check over the network: A's, then X's, then B. */
static const char *const g_hints[][2] = {
	[ACT_NOTHING] = { N_("B Back"), N_("X Check for updates    B Back") },
	[ACT_INSTALL] = { N_("A Install    B Back"), N_("A Install    X Check for updates    B Back") },
	[ACT_DOWNLOAD] = { N_("A Download    B Back"), N_("A Download    X Check for updates    B Back") },
};
/* update.h's messages as phases. */
static const int g_msg_phase[] = {
	[UPD_MSG_NO_FILE] = US_NONE, [UPD_MSG_FOUND] = US_FOUND, [UPD_MSG_CURRENT] = US_CURRENT,
	[UPD_MSG_INVALID] = US_INVALID, [UPD_MSG_DEVICE] = US_DEVICE, [UPD_MSG_REFLASH] = US_REFLASH,
	[UPD_MSG_FAILED] = US_FAILED, [UPD_MSG_AVAILABLE] = US_AVAILABLE, [UPD_MSG_CONNECT] = US_CONNECT,
	[UPD_MSG_NOSPACE] = US_NOSPACE, [UPD_MSG_WIFI_OFF] = US_WIFI_OFF, [UPD_MSG_RECHECK] = US_CHECKING,
	[UPD_MSG_GO] = US_ONLINE,
};

/* A helper (ppupdate) running, its stdout and stderr on one pipe, read without blocking. */
struct helper {
	pid_t pid;
	int fd;
	int eof, exited, status;
	size_t len;
	char buf[2048];
};

enum job { JOB_NONE, JOB_CHECK, JOB_INSTALL, JOB_ONLINE, JOB_DOWNLOAD };

static struct {
	int open;
	int phase;
	int job;
	struct helper h;
	uint64_t next_poll, started;
	int check;            /* the check's answer (update.h enum pp_upd_check) */
	struct pp_upd_found found;
	int percent;          /* the install's or the download's last progress */
	int ready, error;     /* its ready line; its error line's word + 1, or 0 */
	int online;           /* the online check's answer (update.h enum pp_upd_online) */
	char available[PP_UPD_VERSION_MAX]; /* the version it offers */
	int dl_line, dl_error; /* the download's result line (update.h enum pp_upd_dl_line) and its error word */
	int back;             /* the phase a stopped online check or download goes back to */
	int beta;             /* the Beta channel (pp_usc_open): ppupdate's --channel beta, and the title says so */
	pid_t stray;          /* a helper stopped: reaped when it ends */
} u;
#ifdef PP_HOST
static char g_shown[192]; /* host tests: what the screen showed last (pp_usc_draw) */
#endif

/* ---- PaperPlane's files and ppupdate ---- */

static const char *ppupdate_path(void) { return pp_env("PP_PPUPDATE", "/usr/sbin/ppupdate"); }

int pp_update_available(void)
{
	static atomic_int known = -1;
	int k = atomic_load(&known);
	if (k < 0) {
		k = access(ppupdate_path(), X_OK) == 0;
		atomic_store(&known, k);
	}
	return k;
}

/* The check over the network can run: Wi-Fi on the device and the image (wifi.h) and PaperPlane's download program,
 * curl. Looked at once, when the screen first asks. */
static int online_possible(void)
{
	static atomic_int known = -1;
	int k = atomic_load(&known);
	if (k < 0) {
		k = pp_wifi_available() && access(pp_env("PP_CURL", "/usr/bin/curl"), X_OK) == 0;
		atomic_store(&known, k);
	}
	return k;
}

/* A small file whole into buf (NUL-terminated): its length, or -1. */
static ssize_t read_small(const char *path, char *buf, size_t cap)
{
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

int pp_update_release_version(char *out, size_t cap)
{
	char buf[2048];
	ssize_t n = read_small(pp_env("PP_PAPERPLANE_RELEASE", "/etc/paperplane-release"), buf, sizeof buf);
	out[0] = 0;
	return n < 0 ? -1 : pp_upd_release_version(buf, (size_t)n, out, cap);
}

/* ppupdate with these arguments, stdin from /dev/null, stdout and stderr into a pipe. 0, or -1. */
static int helper_start(struct helper *h, char *const argv[])
{
	int p[2];
	memset(h, 0, sizeof *h);
	h->fd = -1;
	if (pipe(p) < 0) return -1;
	fcntl(p[0], F_SETFD, FD_CLOEXEC);
	fcntl(p[0], F_SETFL, fcntl(p[0], F_GETFL) | O_NONBLOCK);
	posix_spawn_file_actions_t fa;
	posix_spawn_file_actions_init(&fa);
	posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
	posix_spawn_file_actions_adddup2(&fa, p[1], 1);
	posix_spawn_file_actions_adddup2(&fa, p[1], 2);
	posix_spawn_file_actions_addclose(&fa, p[1]);
	posix_spawn_file_actions_addclose(&fa, p[0]);
	int err = posix_spawn(&h->pid, argv[0], &fa, NULL, argv, environ);
	posix_spawn_file_actions_destroy(&fa);
	close(p[1]);
	if (err) {
		close(p[0]);
		h->pid = 0;
		pp_log_event("update_cmd", "word=%s spawn=%s", argv[1], strerror(err));
		return -1;
	}
	h->fd = p[0];
	pp_log_event("update_cmd", "word=%s", argv[1]);
	return 0;
}

/* Reads what the helper wrote; each whole line to on_line. Then whether it has ended. */
static void helper_pump(struct helper *h, void (*on_line)(const char *line))
{
	while (h->fd >= 0) {
		ssize_t r = read(h->fd, h->buf + h->len, sizeof h->buf - 1 - h->len);
		if (r < 0 && errno == EINTR) continue;
		if (r < 0) break; /* EAGAIN: nothing more now */
		if (r == 0) {
			if (h->len) { /* a last line without its newline */
				h->buf[h->len] = 0;
				on_line(h->buf);
				h->len = 0;
			}
			close(h->fd);
			h->fd = -1;
			h->eof = 1;
			break;
		}
		h->len += (size_t)r;
		h->buf[h->len] = 0;
		char *s = h->buf, *nl;
		while ((nl = memchr(s, '\n', h->len - (size_t)(s - h->buf)))) {
			*nl = 0;
			on_line(s);
			s = nl + 1;
		}
		h->len -= (size_t)(s - h->buf);
		memmove(h->buf, s, h->len);
		if (h->len == sizeof h->buf - 1) h->len = 0; /* a line longer than the buffer: dropped */
	}
	if (h->pid > 0 && !h->exited && waitpid(h->pid, &h->status, WNOHANG) == h->pid) h->exited = 1;
}

static int helper_rc(const struct helper *h)
{
	return WIFEXITED(h->status) ? WEXITSTATUS(h->status) : 128 + (WIFSIGNALED(h->status) ? WTERMSIG(h->status) : 0);
}

/* ppupdate's messages (stderr, "ppupdate: ..."): into the log, for the boot record. */
static int message(const char *line)
{
	if (strncmp(line, "ppupdate: ", 10)) return 0;
	pp_log_event("update_msg", "%.200s", line + 10);
	return 1;
}

/* ---- the screen ---- */

static void on_check_line(const char *line)
{
	if (message(line) || u.check != UPD_CHECK_UNKNOWN) return;
	u.check = pp_upd_parse_check(line, &u.found);
}

static void on_install_line(const char *line)
{
	int v = 0;
	if (message(line)) return;
	switch (pp_upd_parse_install_line(line, &v)) {
	case UPD_LINE_PROGRESS:
		if (v > u.percent) u.percent = v;
		break;
	case UPD_LINE_READY:
		u.ready = 1;
		break;
	case UPD_LINE_ERROR:
		u.error = v + 1;
		break;
	default:
		break;
	}
}

static void on_online_line(const char *line)
{
	char version[PP_UPD_VERSION_MAX];
	if (message(line) || u.online != UPD_ONLINE_UNKNOWN) return;
	u.online = pp_upd_parse_online(line, version);
	if (u.online == UPD_ONLINE_AVAILABLE) memcpy(u.available, version, sizeof version);
}

static void on_download_line(const char *line)
{
	int v = 0;
	if (message(line)) return;
	int kind = pp_upd_parse_download_line(line, &v);
	if (kind == UPD_DL_PROGRESS) {
		if (v > u.percent) u.percent = v;
	} else if (kind != UPD_DL_OTHER && u.dl_line == UPD_DL_OTHER) {
		u.dl_line = kind;
		u.dl_error = v;
	}
}

static void start_check(uint64_t now)
{
	char games[600];
	snprintf(games, sizeof games, "%s", pp_games_root());
	char *argv[] = { (char *)ppupdate_path(), "check", games, NULL };
	u.check = UPD_CHECK_UNKNOWN;
	memset(&u.found, 0, sizeof u.found);
	u.phase = US_CHECKING;
	u.started = now;
	if (helper_start(&u.h, argv) < 0) {
		u.phase = US_NONE;
		u.job = JOB_NONE;
		return;
	}
	u.job = JOB_CHECK;
	u.next_poll = now + 20;
}

void pp_usc_open(uint64_t now, int beta)
{
	u.open = 1;
	u.beta = beta && online_possible();
#ifdef PP_HOST
	g_shown[0] = 0;
	pp_log_event("update_title_host", "%s", u.beta ? "Update \xc2\xb7 Beta" : "Update");
#endif
	pp_log_event("update_screen", "open channel=%s", u.beta ? "beta" : "stable");
	start_check(now);
}

int pp_usc_active(void) { return u.open; }
int pp_usc_busy(void) { return u.open && g_phase[u.phase].busy; }

static void start_install(uint64_t now)
{
	char *argv[] = { (char *)ppupdate_path(), "install", u.found.path, NULL };
	u.percent = 0;
	u.ready = u.error = 0;
	u.started = now;
	pp_log_event("update_install", "start version=%s", u.found.version);
	if (helper_start(&u.h, argv) < 0) {
		u.phase = US_FAILED;
		return;
	}
	u.job = JOB_INSTALL;
	u.phase = US_INSTALLING;
	u.next_poll = now + 20;
}

/* "ppupdate online --channel stable|beta GAMES" or "ppupdate download --channel stable|beta GAMES" (beta when the
 * screen opened on the Beta channel): phase shows it running; B or a sleep goes back to the phase it started from. */
static void start_net(uint64_t now, int job, int phase)
{
	char games[600];
	snprintf(games, sizeof games, "%s", pp_games_root());
	char *argv[] = { (char *)ppupdate_path(), job == JOB_ONLINE ? "online" : "download", "--channel",
	                 u.beta ? "beta" : "stable", games, NULL };
	u.back = u.phase;
	u.online = UPD_ONLINE_UNKNOWN;
	u.dl_line = UPD_DL_OTHER;
	u.dl_error = 0;
	u.percent = 0;
	u.started = now;
	if (job == JOB_DOWNLOAD) pp_log_event("update_download", "start version=%s", u.available);
	if (helper_start(&u.h, argv) < 0) {
		u.phase = job == JOB_ONLINE ? US_CONNECT : US_FAILED;
		return;
	}
	u.job = job;
	u.phase = phase;
	u.next_poll = now + 20;
}

/* X: the check over the network, when Wi-Fi is connected; otherwise why not, and nothing runs. The summary is read
 * now (ppwifi's small file on tmpfs), so that Wi-Fi just turned on counts. */
static void press_check(uint64_t now)
{
	struct pp_wifi_summary w;
	memset(&w, 0, sizeof w);
	pp_wifi_read_summary(&w);
	int msg = pp_upd_wifi_msg(&w);
	if (msg != UPD_MSG_GO) {
		u.phase = g_msg_phase[msg];
		pp_log_event("update_online", "refused why=%s", msg == UPD_MSG_WIFI_OFF ? "wifi_off" : "not_connected");
		return;
	}
	start_net(now, JOB_ONLINE, US_ONLINE);
}

/* An online check or a download stopped (B, a sleep, the menu's end): SIGTERM, on which ppupdate ends curl, keeps the
 * partial file and ends itself; waited for up to USC_STOP_MS, then killed. The screen goes back to the phase before. */
static void stop_net(const char *why)
{
	if (u.job != JOB_ONLINE && u.job != JOB_DOWNLOAD) return;
	const char *what = u.job == JOB_ONLINE ? "update_online" : "update_download";
	int waited = 0, killed = 0;
	if (u.h.pid > 0 && !u.h.exited) {
		kill(u.h.pid, SIGTERM);
		for (;;) {
			pid_t r = waitpid(u.h.pid, NULL, WNOHANG);
			if (r < 0 && errno == EINTR) continue;
			if (r != 0) break;
			if (waited >= USC_STOP_MS) {
				kill(u.h.pid, SIGKILL);
				killed = 1;
				if (waitpid(u.h.pid, NULL, WNOHANG) == 0) u.stray = u.h.pid;
				break;
			}
			usleep(USC_STOP_STEP_MS * 1000);
			waited += USC_STOP_STEP_MS;
		}
	}
	if (u.h.fd >= 0) close(u.h.fd);
	memset(&u.h, 0, sizeof u.h);
	u.h.fd = -1;
	u.job = JOB_NONE;
	u.phase = u.back;
	pp_log_event(what, "stopped why=%s progress=%d waited_ms=%d killed=%d", why, u.percent, waited, killed);
}

/* A check stopped (B, a sleep, the menu's end): killed, reaped now or later. */
static void drop_check(void)
{
	if (u.job != JOB_CHECK) return;
	if (u.h.fd >= 0) close(u.h.fd);
	if (u.h.pid > 0 && !u.h.exited) {
		kill(u.h.pid, SIGKILL);
		if (waitpid(u.h.pid, NULL, WNOHANG) == 0) u.stray = u.h.pid;
	}
	memset(&u.h, 0, sizeof u.h);
	u.h.fd = -1;
	u.job = JOB_NONE;
}

static void reap_stray(void)
{
	if (u.stray > 0 && waitpid(u.stray, NULL, WNOHANG) != 0) u.stray = 0;
}

int pp_usc_key(enum pp_btn b, const struct pp_battery *bat, uint64_t now)
{
	if (!u.open || g_phase[u.phase].busy) return USC_KEEP;
	if (g_phase[u.phase].net) { /* an online check or a download: B stops it, nothing else */
		if (b == B_B || b == B_START) stop_net("back");
		return USC_KEEP;
	}
	if (b == B_B || b == B_START) {
		drop_check();
		u.open = 0;
		pp_log_event("update_screen", "close why=back");
		return USC_CLOSED;
	}
	if (b == B_A && g_phase[u.phase].action == ACT_INSTALL) {
		if (!pp_upd_battery_ok(bat)) {
			u.phase = US_BATTERY;
			pp_log_event("update_install", "refused why=battery percent=%d valid=%d plugged=%d", bat->percent, bat->valid,
			             pp_battery_plugged(bat));
			return USC_KEEP;
		}
		start_install(now);
	}
	if (b == B_A && g_phase[u.phase].action == ACT_DOWNLOAD) start_net(now, JOB_DOWNLOAD, US_DOWNLOADING);
	if (b == B_X && g_phase[u.phase].x && online_possible()) press_check(now);
	return USC_KEEP;
}

int pp_usc_poll(uint64_t now)
{
	reap_stray();
	if (!u.open || u.job == JOB_NONE || now < u.next_poll) return 0;
	int old_percent = u.percent;
	helper_pump(&u.h, u.job == JOB_CHECK ? on_check_line : u.job == JOB_INSTALL ? on_install_line
	                  : u.job == JOB_ONLINE ? on_online_line : on_download_line);
	u.next_poll = now + USC_POLL_MS;
#ifdef PP_HOST
	if (u.percent != old_percent) pp_log_event("update_progress_host", "percent=%d", u.percent); /* host tests: what shows */
#endif
	if (!(u.h.eof && u.h.exited)) return u.percent != old_percent ? USC_REDRAW : 0;
	int rc = helper_rc(&u.h), ms = (int)(now - u.started);
	int job = u.job;
	u.job = JOB_NONE;
	if (job == JOB_CHECK) {
		static const char *const names[] = { "unknown", "found", "none", "invalid", "device", "current", "reflash" };
		u.phase = g_msg_phase[pp_upd_check_msg(u.check)];
		pp_log_event("update_check", "result=%s version=%s rc=%d ms=%d", names[u.check], u.found.version[0] ? u.found.version : "-",
		             rc, ms);
		return USC_REDRAW;
	}
	if (job == JOB_ONLINE) {
		static const char *const names[] = { "unknown", "available", "current", "connect", "invalid", "reflash" };
		int msg = pp_upd_online_msg(u.online);
		/* Nothing newer over the network, while a file newer than the system is on GAMES: that file stays on offer. */
		if (msg == UPD_MSG_CURRENT && (u.back == US_FOUND || u.back == US_BATTERY)) u.phase = US_FOUND;
		else u.phase = g_msg_phase[msg];
		pp_log_event("update_online", "result=%s version=%s rc=%d ms=%d", names[u.online],
		             u.online == UPD_ONLINE_AVAILABLE ? u.available : "-", rc, ms);
		return USC_REDRAW;
	}
	if (job == JOB_DOWNLOAD) {
		static const char *const lines[] = { "end", "progress", "done", "current", "error" };
		static const char *const errs[] = { "failed", "connect", "nospace", "invalid", "reflash" };
		int msg = pp_upd_download_msg(u.dl_line, u.dl_error);
		pp_log_event("update_download", "result=%s error=%s rc=%d progress=%d ms=%d", lines[u.dl_line],
		             u.dl_line == UPD_DL_ERROR ? errs[u.dl_error] : "-", rc, u.percent, ms);
		if (msg == UPD_MSG_RECHECK) start_check(now); /* the file is on GAMES: the check finds it, verified */
		else u.phase = g_msg_phase[msg];
		return USC_REDRAW;
	}
	static const char *const err_names[] = { "none", "failed", "invalid", "device", "none", "reflash" };
	if (u.ready && !u.error && rc == 0) {
		u.phase = US_RESTARTING;
		pp_log_event("update_install", "result=ready version=%s ms=%d", u.found.version, ms);
		return USC_REDRAW | USC_RESTART;
	}
	u.phase = u.error ? g_msg_phase[pp_upd_install_msg(u.error - 1)] : US_FAILED;
	pp_log_event("update_install", "result=error error=%s ready=%d rc=%d progress=%d ms=%d", u.error ? err_names[u.error] : "end", u.ready,
	             rc, u.percent, ms);
	return USC_REDRAW;
}

int pp_usc_timeout(uint64_t now)
{
	if (!u.open || u.job == JOB_NONE) return u.stray > 0 ? USC_POLL_MS : -1;
	return u.next_poll <= now ? 0 : (int)(u.next_poll - now);
}

void pp_usc_stop(const char *why)
{
	reap_stray();
	if (!u.open || g_phase[u.phase].busy) return;
	drop_check();
	stop_net(why);
	u.open = 0;
	pp_log_event("update_screen", "close why=%s", why);
}

void pp_usc_sleep(void)
{
	if (u.open) stop_net("sleep");
}

int pp_usc_holds_idle(void) { return u.open && (g_phase[u.phase].busy || g_phase[u.phase].net); }

int pp_update_online_available(void) { return online_possible(); }

const char *pp_usc_beta_title(void)
{
	static char title[96];
	snprintf(title, sizeof title, "%s \xc2\xb7 %s", T("Update"), pp_tr(TXT_BETA));
	return title;
}

const char *pp_usc_title(void) { return u.beta ? pp_usc_beta_title() : T("Update"); }

/* A text in the language in force, or in English (en: the host tests' log); "" stays "". */
__attribute__((format_arg(2))) static const char *in(int en, const char *s) { return en || !s[0] ? s : pp_tr(s); }

/* The footer of a phase, in English: A's action, X where the check over the network can run, B; B Cancel while one
 * runs. */
static const char *hints_for(int phase, int x)
{
	if (g_phase[phase].busy) return "";
	if (g_phase[phase].net) return HINT_CANCEL;
	return g_hints[g_phase[phase].action][x && g_phase[phase].x];
}

const char *pp_usc_hints(void) { return in(0, hints_for(u.phase, online_possible())); }

int pp_usc_nav(long long *v)
{
	v[0] = u.phase;
	return 1;
}

/* ---- drawing ---- */

/* The first line's font: the title font where it fits across the screen, else the step below's title font, else the
 * body font, else the smaller body font (layout.h pp_layout_line_font). */
static const struct pp_font *line1_font(const char *s)
{
	int cols = (int)pp_utf8_cols(s, strlen(s)), room = pp_screen.w - 2 * TEXT_X;
	if (cols * pp_font_title.w <= room) return &pp_font_title;
	const struct pp_font *below = LAY.step > PP_STEP_1 ? &pp_fonts[LAY.step - 1][1] : &pp_font_title;
	if (cols * below->w <= room) return below;
	return pp_layout_line_font(cols, room);
}

/* A line centred across the screen, at y for a line of height h (smaller fonts centred in it). */
static void centred(const struct pp_font *f, int y, int h, const char *s, pp_px c)
{
	int cols = (int)pp_utf8_cols(s, strlen(s)), max = (pp_screen.w - 2 * TEXT_X) / f->w;
	if (cols > max) cols = max;
	pp_text_fit(f, (pp_screen.w - cols * f->w) / 2, y + (h - f->h) / 2, max, s, strlen(s), c);
}

/* The second line: under the first, half a body line apart. */
static int line2_y(void) { return LAY.xfer.msg_y + pp_font_title.h + LAY.lh / 2; }

/* The first line of the phase shown, in English (en) or in the language in force, made in buf; NULL when there is
 * none. */
static const char *first_line(int en, char *buf, size_t cap)
{
	switch (u.phase) {
	case US_FOUND: case US_BATTERY: snprintf(buf, cap, in(en, TXT_FOUND), u.found.version); return buf;
	case US_AVAILABLE: snprintf(buf, cap, in(en, TXT_AVAILABLE), u.available); return buf;
	case US_INSTALLING: snprintf(buf, cap, in(en, TXT_INSTALLING), u.percent); return buf;
	case US_DOWNLOADING: snprintf(buf, cap, in(en, TXT_DOWNLOADING), u.percent); return buf;
	default: return g_phase[u.phase].text ? in(en, g_phase[u.phase].text) : NULL;
	}
}

void pp_usc_draw(void)
{
	char text[96];
	const char *s = first_line(0, text, sizeof text);
	if (!s) return;
#ifdef PP_HOST
	{ /* host tests: what the screen says and its footer, in English, each time that changes */
		char now[sizeof g_shown], en[96];
		snprintf(now, sizeof now, "text=%s hints=%s", first_line(1, en, sizeof en), hints_for(u.phase, online_possible()));
		if (strcmp(now, g_shown)) {
			snprintf(g_shown, sizeof g_shown, "%s", now);
			pp_log_event("update_shows_host", "%s", now);
		}
	}
#endif
	centred(line1_font(s), LAY.xfer.msg_y, pp_font_title.h, s, g_phase[u.phase].warn ? ROLE.warning : ROLE.text);
	if (u.phase == US_BATTERY) {
		const char *battery = pp_tr(TXT_BATTERY);
		centred(pp_layout_line_font((int)pp_text_cols(battery), pp_screen.w - 2 * TEXT_X), line2_y(), LAY.lh, battery, ROLE.warning);
	} else if (u.phase == US_INSTALLING || u.phase == US_DOWNLOADING) {
		int w = pp_screen.w - 2 * TEXT_X, y = line2_y() + (LAY.lh - LAY.xfer.bar_h) / 2;
		pp_fill(TEXT_X, y, w, LAY.xfer.bar_h, ROLE.line);
		pp_fill(TEXT_X, y, w * u.percent / 100, LAY.xfer.bar_h, ROLE.accent);
	}
}

int pp_usc_layout_check(char *why, size_t whylen)
{
	static const char *const lines[] = { TXT_NONE, TXT_INVALID, TXT_DEVICE, TXT_FAILED, TXT_RESTARTING, TXT_CHECKING, TXT_CURRENT,
	                                     TXT_REFLASH, TXT_WIFI_OFF, TXT_CONNECT, TXT_NOSPACE };
	const int room = pp_screen.w - 2 * TEXT_X;
	char made[4][96];
	snprintf(made[0], sizeof made[0], pp_tr(TXT_FOUND), LONGEST_VERSION);
	snprintf(made[1], sizeof made[1], pp_tr(TXT_AVAILABLE), LONGEST_VERSION);
	snprintf(made[2], sizeof made[2], pp_tr(TXT_INSTALLING), 100);
	snprintf(made[3], sizeof made[3], pp_tr(TXT_DOWNLOADING), 100);
	const size_t n_lines = sizeof lines / sizeof lines[0];
	for (size_t i = 0; i < n_lines + 4; i++) {
		const char *s = i < n_lines ? pp_tr(lines[i]) : made[i - n_lines];
		PP_LAYOUT_RULE((int)pp_text_cols(s) * line1_font(s)->w <= room, "Update: a message does not fit");
	}
	const char *battery = pp_tr(TXT_BATTERY), *failed = pp_tr(TXT_FAILED);
	PP_LAYOUT_RULE(pp_layout_line_fits(battery, (int)pp_text_cols(battery), room), "Update: a message does not fit");
	PP_LAYOUT_RULE(LAY.xfer.msg_y >= LAY.title.y + LAY.title.h && line2_y() + LAY.lh <= LAY.bottom,
	               "Update: its two lines do not fit between the bars");
	/* The notices in the footer. */
	char updated[96];
	snprintf(updated, sizeof updated, pp_tr(TXT_UPDATED), LONGEST_VERSION);
	PP_LAYOUT_RULE(pp_layout_line_fits(updated, (int)pp_text_cols(updated), LAY.foot.w - 2 * TEXT_X) &&
	               pp_layout_line_fits(failed, (int)pp_text_cols(failed), LAY.foot.w - 2 * TEXT_X),
	               "Update: a notice does not fit the footer");
	/* Every phase's footer, with X and without. */
	for (int x = 0; x < 2; x++)
		for (int p = 0; p < (int)(sizeof g_phase / sizeof g_phase[0]); p++)
			PP_LAYOUT_RULE(pp_layout_hints_fit(in(0, hints_for(p, x))), "Update: the hints do not fit the footer");
	return 0;
}

/* ---- the notice after an update ---- */

static struct {
	int waiting;
	uint64_t next, until;
} n;

static void run_path(char *out, size_t len, const char *name)
{
	snprintf(out, len, "%s/%s", pp_env("PAPERPLANE_RUN", "/run/paperplane"), name);
}

void pp_usc_notice_start(uint64_t now)
{
	char path[300];
	run_path(path, sizeof path, "update-notice"); /* shown already this boot (the menu started again) */
	if (access(path, F_OK) == 0) return;
	n.waiting = 1;
	n.next = now;
	n.until = now + USC_NOTICE_WAIT_MS;
	pp_log_event("update_notice", "wait bc=%s", pp_boot_control);
}

int pp_usc_notice_timeout(uint64_t now)
{
	if (!n.waiting) return -1;
	return n.next <= now ? 0 : (int)(n.next - now);
}

int pp_usc_notice_poll(uint64_t now)
{
	if (!n.waiting || now < n.next) return 0;
	char path[300], text[1024];
	run_path(path, sizeof path, "bootctl");
	ssize_t len = read_small(path, text, sizeof text);
	if (len < 0) {
		if (now >= n.until) {
			n.waiting = 0;
			pp_log_event("update_notice", "none why=timeout");
		} else {
			n.next = now + USC_NOTICE_POLL_MS;
		}
		return 0;
	}
	n.waiting = 0;
	int kind = pp_upd_bootctl_notice(pp_boot_control, text);
	char version[PP_UPD_VERSION_MAX], notice[96];
	if (kind == UPD_NOTICE_UPDATED && pp_update_release_version(version, sizeof version) < 0) {
		pp_log_event("update_notice", "none why=no_version");
		return 0;
	}
	run_path(path, sizeof path, "update-notice");
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd >= 0) close(fd);
	if (kind == UPD_NOTICE_UPDATED) {
		snprintf(notice, sizeof notice, pp_tr(TXT_UPDATED), version);
		pp_ui_toast(notice); /* news, in the text colour, until a key */
		pp_log_event("update_notice", "kind=updated version=%s", version);
		return 1;
	}
	if (kind == UPD_NOTICE_NOT_INSTALLED) {
		pp_ui_banner(pp_tr(TXT_FAILED));
		pp_log_event("update_notice", "kind=not_installed");
		return 1;
	}
	pp_log_event("update_notice", "none why=result");
	return 0;
}
