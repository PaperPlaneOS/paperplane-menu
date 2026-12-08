/* PaperPlane menu: the Update screen, About's Version and the notice after an update (update_screen.h).
 * GPL-2.0-only, see LICENSE. */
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
#include "layout.h"
#include "testlog.h"
#include "ui.h"
#include "ui_colours.h"
#include "update.h"
#include "update_screen.h"
#include "worker.h"

extern char **environ;

#define LAY pp_layout
#define TEXT_X (LAY.margin)

/* The texts. The version shown is at most "9999.12.999" (PaperPlane's YYYY.MM.N). */
#define TXT_FOUND "Update file found \xc2\xb7 "
#define TXT_NONE "No update file"
#define TXT_INVALID "Update file not valid"
#define TXT_DEVICE "Not for this device"
#define TXT_FAILED "Update not installed"
#define TXT_BATTERY "Battery low: connect the charger"
#define TXT_INSTALLING "Installing... "
#define TXT_RESTARTING "Restarting"
#define TXT_UPDATED "Updated to "
#define LONGEST_VERSION "9999.12.999"

/* The screen's phases. A source of updates gives a result (none, found, not valid, not for this device), and found
 * offers its action on A; the action runs with its progress, then restarts or says why not. Each phase is one entry of
 * g_phase: its message, its colour, its second line, its hints and its action. Another source (a check over the
 * network) adds its own phases and actions here, and rows above the message for what the user can start (a check),
 * without changing these. */
enum phase { US_CHECKING, US_NONE, US_FOUND, US_BATTERY, US_INVALID, US_DEVICE, US_INSTALLING, US_RESTARTING, US_FAILED };
enum action { ACT_NOTHING, ACT_INSTALL };
static const struct {
	const char *text;  /* NULL: the phase draws its own (found, installing) or nothing (checking) */
	int warn;          /* in the warning colour */
	const char *hints;
	int action;        /* what A does */
	int busy;          /* the screen cannot be left; nothing sleeps */
} g_phase[] = {
	[US_CHECKING] = { NULL, 0, "B Back", ACT_NOTHING, 0 },
	[US_NONE] = { TXT_NONE, 0, "B Back", ACT_NOTHING, 0 },
	[US_FOUND] = { NULL, 0, "A Install    B Back", ACT_INSTALL, 0 },
	[US_BATTERY] = { NULL, 0, "A Install    B Back", ACT_INSTALL, 0 }, /* found, and the battery line under it */
	[US_INVALID] = { TXT_INVALID, 1, "B Back", ACT_NOTHING, 0 },
	[US_DEVICE] = { TXT_DEVICE, 1, "B Back", ACT_NOTHING, 0 },
	[US_INSTALLING] = { NULL, 0, "", ACT_NOTHING, 1 },
	[US_RESTARTING] = { TXT_RESTARTING, 0, "", ACT_NOTHING, 1 },
	[US_FAILED] = { TXT_FAILED, 1, "B Back", ACT_NOTHING, 0 },
};

/* A helper (ppupdate) running, its stdout and stderr on one pipe, read without blocking. */
struct helper {
	pid_t pid;
	int fd;
	int eof, exited, status;
	size_t len;
	char buf[2048];
};

enum job { JOB_NONE, JOB_CHECK, JOB_INSTALL };

static struct {
	int open;
	int phase;
	int job;
	struct helper h;
	uint64_t next_poll, started;
	int check;            /* the check's answer (update.h enum pp_upd_check) */
	struct pp_upd_found found;
	int percent;          /* the install's last progress */
	int ready, error;     /* its ready line; its error line's word + 1, or 0 */
	pid_t stray;          /* a check stopped by B: reaped when it ends */
} u;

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

void pp_usc_open(uint64_t now)
{
	u.open = 1;
	pp_log_event("update_screen", "open");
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
	return USC_KEEP;
}

int pp_usc_poll(uint64_t now)
{
	reap_stray();
	if (!u.open || u.job == JOB_NONE || now < u.next_poll) return 0;
	int old_percent = u.percent;
	helper_pump(&u.h, u.job == JOB_CHECK ? on_check_line : on_install_line);
	u.next_poll = now + USC_POLL_MS;
#ifdef PP_HOST
	if (u.percent != old_percent) pp_log_event("update_progress_host", "percent=%d", u.percent); /* host tests: what shows */
#endif
	if (!(u.h.eof && u.h.exited)) return u.percent != old_percent ? USC_REDRAW : 0;
	int rc = helper_rc(&u.h), ms = (int)(now - u.started);
	int job = u.job;
	u.job = JOB_NONE;
	if (job == JOB_CHECK) {
		static const int to_phase[] = { [UPD_CHECK_UNKNOWN] = US_NONE, [UPD_CHECK_FOUND] = US_FOUND, [UPD_CHECK_NONE] = US_NONE,
		                                [UPD_CHECK_INVALID] = US_INVALID, [UPD_CHECK_DEVICE] = US_DEVICE };
		static const char *const names[] = { "unknown", "found", "none", "invalid", "device" };
		u.phase = to_phase[u.check];
		pp_log_event("update_check", "result=%s version=%s rc=%d ms=%d", names[u.check], u.found.version[0] ? u.found.version : "-",
		             rc, ms);
		return USC_REDRAW;
	}
	static const char *const err_names[] = { "none", "failed", "invalid", "device", "none" };
	if (u.ready && !u.error && rc == 0) {
		u.phase = US_RESTARTING;
		pp_log_event("update_install", "result=ready version=%s ms=%d", u.found.version, ms);
		return USC_REDRAW | USC_RESTART;
	}
	static const int err_phase[] = { [UPD_ERR_FAILED] = US_FAILED, [UPD_ERR_INVALID] = US_INVALID,
	                                 [UPD_ERR_DEVICE] = US_DEVICE, [UPD_ERR_NONE] = US_NONE };
	u.phase = u.error ? err_phase[u.error - 1] : US_FAILED;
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
	u.open = 0;
	pp_log_event("update_screen", "close why=%s", why);
}

const char *pp_usc_title(void) { return "Update"; }
const char *pp_usc_hints(void) { return g_phase[u.phase].hints; }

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

void pp_usc_draw(pp_px accent)
{
	char text[96];
	const char *s = g_phase[u.phase].text;
	if (u.phase == US_FOUND || u.phase == US_BATTERY) {
		snprintf(text, sizeof text, TXT_FOUND "%s", u.found.version);
		s = text;
	} else if (u.phase == US_INSTALLING) {
		snprintf(text, sizeof text, TXT_INSTALLING "%d%%", u.percent);
		s = text;
	}
	if (!s) return; /* checking: nothing until it answers */
	centred(line1_font(s), LAY.xfer.msg_y, pp_font_title.h, s, g_phase[u.phase].warn ? COL_WARN : COL_TEXT);
	if (u.phase == US_BATTERY) {
		int cols = (int)strlen(TXT_BATTERY);
		centred(pp_layout_line_font(cols, pp_screen.w - 2 * TEXT_X), line2_y(), LAY.lh, TXT_BATTERY, COL_WARN);
	} else if (u.phase == US_INSTALLING) {
		int w = pp_screen.w - 2 * TEXT_X, y = line2_y() + (LAY.lh - LAY.xfer.bar_h) / 2;
		pp_fill(TEXT_X, y, w, LAY.xfer.bar_h, COL_THUMB);
		pp_fill(TEXT_X, y, w * u.percent / 100, LAY.xfer.bar_h, accent);
	}
}

int pp_usc_layout_check(char *why, size_t whylen)
{
	static const char *const lines[] = { TXT_FOUND LONGEST_VERSION, TXT_NONE, TXT_INVALID, TXT_DEVICE, TXT_FAILED,
	                                     TXT_INSTALLING "100%", TXT_RESTARTING };
	const int room = pp_screen.w - 2 * TEXT_X;
	for (size_t i = 0; i < sizeof lines / sizeof lines[0]; i++) {
		int cols = (int)pp_utf8_cols(lines[i], strlen(lines[i]));
		PP_LAYOUT_RULE(cols * line1_font(lines[i])->w <= room, "Update: a message does not fit");
	}
	PP_LAYOUT_RULE(pp_layout_line_fits(TXT_BATTERY, (int)strlen(TXT_BATTERY), room), "Update: a message does not fit");
	PP_LAYOUT_RULE(LAY.xfer.msg_y >= LAY.title.y + LAY.title.h && line2_y() + LAY.lh <= LAY.foot.y,
	               "Update: its two lines do not fit between the bars");
	/* The notices in the footer. */
	static const char updated[] = TXT_UPDATED LONGEST_VERSION;
	PP_LAYOUT_RULE(pp_layout_line_fits(updated, (int)sizeof updated - 1, LAY.foot.w - 2 * TEXT_X) &&
	               pp_layout_line_fits(TXT_FAILED, (int)strlen(TXT_FAILED), LAY.foot.w - 2 * TEXT_X),
	               "Update: a notice does not fit the footer");
	return pp_layout_hints_fit("A Install    B Back") ? 0 : -1;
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
	char version[PP_UPD_VERSION_MAX], notice[64];
	if (kind == UPD_NOTICE_UPDATED && pp_update_release_version(version, sizeof version) < 0) {
		pp_log_event("update_notice", "none why=no_version");
		return 0;
	}
	run_path(path, sizeof path, "update-notice");
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd >= 0) close(fd);
	if (kind == UPD_NOTICE_UPDATED) {
		snprintf(notice, sizeof notice, TXT_UPDATED "%s", version);
		pp_ui_toast(notice); /* news, in the text colour, until a key */
		pp_log_event("update_notice", "kind=updated version=%s", version);
		return 1;
	}
	if (kind == UPD_NOTICE_NOT_INSTALLED) {
		pp_ui_banner(TXT_FAILED);
		pp_log_event("update_notice", "kind=not_installed");
		return 1;
	}
	pp_log_event("update_notice", "none why=result");
	return 0;
}
