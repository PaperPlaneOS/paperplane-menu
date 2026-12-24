/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the File transfer screen (xfer_screen.h). */
#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "draw.h"
#include "hints.h"
#include "lang.h"
#include "layout.h"
#include "qrcodegen.h"
#include "systems.h"
#include "theme.h"
#include "ui.h"
#include "ui_colours.h"
#include "wifi.h"
#include "worker.h"
#include "listing.h"
#include "xfer.h"
#include "xfer_screen.h"

extern char **environ;

/* The layout's (layout.h pp_layout.xfer). */
#define LAY      pp_layout
#define TEXT_X   (LAY.margin)
#define CW       (LAY.cw)  /* the body font's width */
/* The values' font: the title font at step 1, the body font at steps 2 and 3 (layout.h xfer.value_title). */
#define VALUE_FONT (LAY.xfer.value_title ? &pp_font_title : &pp_font_body)
#define QR_BOX   (LAY.xfer.qr.w)
#define QR_X     (LAY.xfer.qr.x)
#define QR_Y     (LAY.xfer.qr.y)
#define VALUES_Y (LAY.xfer.values_y)
#define LEFT_COLS (LAY.xfer.text_cols)
#define LINE_Y   (LAY.xfer.line_y)
#define FOOT_Y   (LAY.bottom)
/* The longest address the server gives: an IPv4 address and a port. */
#define LONGEST_URL "http://255.255.255.255:65535/"
/* The longest the QR code says: that address and the login token (xfer.h PP_XFER_TOKEN_LEN). */
#define LONGEST_QR LONGEST_URL "?k=0123456789abcdef"

/* A message's font: the title font, or the step below's where it does not fit that (layout.h pp_layout_line_font). */
static const struct pp_font *msg_font(const char *s)
{
	const int fits = (int)pp_text_cols(s) * pp_font_title.w <= pp_screen.w - 2 * TEXT_X;
	return fits || LAY.step == PP_STEP_1 ? &pp_font_title : &pp_fonts[LAY.step - 1][1];
}

int pp_xsc_layout_check(char *why, size_t whylen)
{
	PP_LAYOUT_RULE(QR_Y + QR_BOX <= LINE_Y && LINE_Y + LAY.xfer.upload_dy + LAY.xfer.size_dy + pp_font_body.h <= FOOT_Y,
	               "File transfer: the upload's lines reach the footer");
	/* The longest address, whole, beside a QR code of it and the login token with modules 3 px or more; the
	 * values' labels above them. */
	PP_LAYOUT_RULE((int)pp_text_cols(LONGEST_URL) - 1 <= LEFT_COLS, "File transfer: no room for the address");
	static const char *const labels[] = { N_("Address"), N_("Username"), N_("Password") };
	for (size_t i = 0; i < sizeof labels / sizeof labels[0]; i++)
		PP_LAYOUT_RULE(pp_layout_cols_fit(pp_tr(labels[i]), LEFT_COLS), "File transfer: a label does not fit");
	_Static_assert(sizeof LONGEST_QR == sizeof LONGEST_URL + 3 + PP_XFER_TOKEN_LEN, "LONGEST_QR: the token's length");
	uint8_t qr[qrcodegen_BUFFER_LEN_FOR_VERSION(10)], tmp[sizeof qr];
	PP_LAYOUT_RULE(qrcodegen_encodeText(LONGEST_QR, tmp, qr, qrcodegen_Ecc_MEDIUM, 1, 10, qrcodegen_Mask_AUTO, true) &&
	               QR_BOX / (qrcodegen_getSize(qr) + 8) >= 3, "File transfer: the QR code is too small");
	/* The messages, in the title font, and the hints. */
	static const char *const msgs[] = { N_("Failed to start file transfer"), N_("Card not ready"), N_("Wi-Fi not connected"),
	                                    N_("Starting..."), N_("Stopping...") };
	for (size_t i = 0; i < sizeof msgs / sizeof msgs[0]; i++)
		PP_LAYOUT_RULE(pp_layout_cols_fit(pp_tr(msgs[i]), (pp_screen.w - 2 * TEXT_X) / msg_font(pp_tr(msgs[i]))->w),
		               "File transfer: a message does not fit");
	PP_LAYOUT_RULE(pp_layout_hints_fit(T("A Open Wi-Fi    B Back")) && pp_layout_hints_fit(T("B Back")),
	               "File transfer: a message does not fit");
	/* The upload's line: 8 columns or more of its name after "Receiving ". */
	PP_LAYOUT_RULE((int)pp_text_cols(T("Receiving ")) + 8 <= (pp_screen.w - 2 * TEXT_X) / CW, "File transfer: no room for the upload's name");
	return 0;
}

enum phase { XS_NO_WIFI, XS_STARTING, XS_ON, XS_FAILED, XS_STOPPING };

static struct {
	int open;
	int phase;
	struct pp_wifi_summary wifi;
	struct pp_xfer_summary sum;
	char pass[24];
	char token[PP_XFER_TOKEN_LEN + 1]; /* the QR code's login token, or empty */
	const char *failed;                /* why it failed: English (N_), translated where drawn */
	uint64_t next_poll, start_at, stop_deadline;
	pid_t stopper;
	char qr_for[128];                  /* what the QR code says: the address and the token */
	uint8_t qr[qrcodegen_BUFFER_LEN_FOR_VERSION(10)];
	int qr_ok;
	unsigned max_clients;
} x;

/* ---- PaperPlane's files and commands ---- */

static const char *run_dir(void) { return pp_env("PP_PPXFER_RUN", "/run/ppxfer"); }

int pp_xfer_available(void)
{
	static atomic_int known = -1;
	int k = atomic_load(&known);
	if (k < 0) {
		char path[300];
		snprintf(path, sizeof path, "%s/ppxfer", pp_env("PAPERPLANE_LIB", "/lib/paperplane"));
		k = pp_wifi_available() && access(path, X_OK) == 0 && access(pp_env("PP_XFERD", "/usr/sbin/ppxferd"), X_OK) == 0;
		atomic_store(&known, k);
	}
	return k;
}

static ssize_t read_run(const char *name, char *buf, size_t cap)
{
	char path[300];
	snprintf(path, sizeof path, "%s/%s", run_dir(), name);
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

static void read_summary(void)
{
	char buf[2048];
	ssize_t n = read_run("summary", buf, sizeof buf);
	if (n < 0) { memset(&x.sum, 0, sizeof x.sum); return; }
	pp_xfer_parse_summary(buf, (size_t)n, &x.sum);
}

/* run/ppxfer/NAME's first line into dst (cut to fit), or empty. */
static void read_secret(const char *name, char *dst, size_t cap)
{
	char buf[64];
	dst[0] = 0;
	if (read_run(name, buf, sizeof buf) <= 0) return;
	size_t n = strcspn(buf, "\r\n");
	if (n >= cap) n = cap - 1;
	memcpy(dst, buf, n);
	dst[n] = 0;
	memset(buf, 0, sizeof buf);
}

/* The password, and the login token beside it (never logged: only drawn, in the QR code). */
static void read_pass(void)
{
	read_secret("pass", x.pass, sizeof x.pass);
	read_secret("token", x.token, sizeof x.token);
}

static void forget_secrets(void)
{
	memset(x.pass, 0, sizeof x.pass);
	memset(x.token, 0, sizeof x.token);
	memset(x.qr_for, 0, sizeof x.qr_for);
	memset(x.qr, 0, sizeof x.qr);
	x.qr_ok = 0;
}

/* "ppxfer WORD", not waited for here. The pid, or -1. */
static pid_t spawn_ppxfer(const char *word)
{
	char path[300];
	snprintf(path, sizeof path, "%s/ppxfer", pp_env("PAPERPLANE_LIB", "/lib/paperplane"));
	posix_spawn_file_actions_t fa;
	posix_spawn_file_actions_init(&fa);
	for (int fd = 0; fd < 3; fd++) posix_spawn_file_actions_addopen(&fa, fd, "/dev/null", O_RDWR, 0);
	char *argv[] = { path, (char *)word, NULL };
	pid_t pid;
	int err = posix_spawn(&pid, path, &fa, NULL, argv, environ);
	posix_spawn_file_actions_destroy(&fa);
	if (err) {
		pp_log_event("xfer_cmd", "word=%s spawn=%s", word, strerror(err));
		return -1;
	}
	pp_log_event("xfer_cmd", "word=%s", word);
	return pid;
}

static pid_t g_starter;

static void reap(void)
{
	if (g_starter > 0 && waitpid(g_starter, NULL, WNOHANG) != 0) g_starter = 0;
}

/* Which systems have a game to show now, after the server may have changed Roms. */
static unsigned systems_now(void)
{
	char path[600];
	unsigned mask = 0;
	for (int i = 0; i < pp_system_count && i < 32; i++) {
		snprintf(path, sizeof path, "%s/Roms/%s", pp_games_root(), pp_systems[i].folder);
		if (pp_dir_has_visible(path, pp_systems[i].exts) > 0) mask |= 1u << i;
	}
	return mask;
}

static void closed(const char *why)
{
	pp_log_event("xfer_screen", "close why=%s uploads=%u clients_max=%u", why, x.sum.uploads, x.max_clients);
	x.open = 0;
	x.stopper = 0;
	forget_secrets();
	/* Anything on GAMES may have changed: every list under Roms is read again when next shown. */
	pp_ui_folders_changed("Roms", "", systems_now());
}

/* ---- the screen ---- */

static void start(uint64_t now)
{
	reap();
	g_starter = spawn_ppxfer("start");
	x.phase = g_starter > 0 ? XS_STARTING : XS_FAILED;
	if (g_starter <= 0) x.failed = N_("Failed to start file transfer");
	x.start_at = now;
	x.next_poll = now + 150;
}

void pp_xsc_open(uint64_t now)
{
	memset(&x.sum, 0, sizeof x.sum);
	x.open = 1;
	forget_secrets();
	x.failed = NULL;
	x.max_clients = 0;
	pp_wifi_read_summary(&x.wifi);
	pp_log_event("xfer_screen", "open wifi_connected=%d", x.wifi.connected);
	if (!x.wifi.connected) {
		x.phase = XS_NO_WIFI;
		x.next_poll = now + XSC_POLL_MS;
		return;
	}
	start(now);
}

int pp_xsc_active(void) { return x.open; }

static void begin_stop(uint64_t now)
{
	x.phase = XS_STOPPING;
	x.stopper = spawn_ppxfer("stop");
	x.stop_deadline = now + XSC_STOP_MS;
	x.next_poll = now + 20;
}

int pp_xsc_key(enum pp_btn b, int repeating, uint64_t now)
{
	(void)repeating;
	if (!x.open || x.phase == XS_STOPPING) return XSC_KEEP;
	if (x.phase == XS_NO_WIFI && b == B_A) {
		/* Nothing runs yet: straight to the Wi-Fi screen. */
		pp_log_event("xfer_screen", "close why=wifi_screen");
		x.open = 0;
		return XSC_OPEN_WIFI;
	}
	if (b == B_B || b == B_START) {
		begin_stop(now);
		return XSC_KEEP;
	}
	return XSC_KEEP;
}

static void set_failed(const char *error)
{
	if (!strcmp(error, "no_wifi")) {
		x.phase = XS_NO_WIFI;
		return;
	}
	x.phase = XS_FAILED;
	x.failed = !strcmp(error, "no_games") ? N_("Card not ready") : N_("Failed to start file transfer");
	pp_log_event("xfer_screen", "failed error=%s", error[0] ? error : "unknown");
}

int pp_xsc_poll(uint64_t now)
{
	if (!x.open || now < x.next_poll) return 0;
	reap();
	if (x.phase == XS_STOPPING) {
		int status;
		if (x.stopper > 0 && waitpid(x.stopper, &status, WNOHANG) == 0 && now < x.stop_deadline) {
			x.next_poll = now + 20;
			return 0;
		}
		if (x.stopper > 0 && now >= x.stop_deadline) pp_log_event("xfer_screen", "stop rc=timeout");
		closed("back");
		return 1;
	}
	struct pp_xfer_summary old = x.sum;
	int old_phase = x.phase;
	char old_pass[sizeof x.pass], old_token[sizeof x.token];
	memcpy(old_pass, x.pass, sizeof old_pass);
	memcpy(old_token, x.token, sizeof old_token);
	struct pp_wifi_summary w = x.wifi;
	pp_wifi_read_summary(&x.wifi);
	read_summary();
	if (x.sum.state == XFER_ON && (unsigned)x.sum.clients > x.max_clients) x.max_clients = (unsigned)x.sum.clients;
	x.next_poll = now + XSC_POLL_MS;
	switch (x.phase) {
	case XS_NO_WIFI:
		/* Wi-Fi back (it reconnects by itself after a drop): start again. */
		if (x.wifi.connected) start(now);
		break;
	case XS_STARTING:
		x.next_poll = now + 150;
		if (x.sum.state == XFER_ON) {
			x.phase = XS_ON;
			read_pass();
			/* The address is on the screen, never in the log (copied into the boot record). */
			pp_log_event("xfer_screen", "on url=%s token=%d", x.sum.url[0] ? "set" : "none",
			             (int)(strlen(x.token) == PP_XFER_TOKEN_LEN));
		} else if ((x.sum.state == XFER_OFF || x.sum.state == XFER_FAILED) && x.sum.error[0]) {
			set_failed(x.sum.error);
		} else if (now - x.start_at > XSC_START_MS) {
			set_failed(x.sum.state == XFER_FAILED ? "bind" : "timeout");
		}
		break;
	case XS_ON:
		if (x.sum.state == XFER_ON) {
			if (strcmp(old.url, x.sum.url)) read_pass(); /* a new address: the same password, read again */
			if (x.sum.uploading) x.next_poll = now + 250;
		} else if (x.sum.state == XFER_STARTING) {
			x.phase = XS_STARTING; /* restarted on a new address */
			x.start_at = now;
		} else {
			set_failed(x.sum.error[0] ? x.sum.error : x.wifi.connected ? "stopped" : "no_wifi");
		}
		break;
	default:
		break;
	}
	int changed = x.phase != old_phase || memcmp(&old, &x.sum, sizeof old) || strcmp(old_pass, x.pass) ||
	              strcmp(old_token, x.token) || w.connected != x.wifi.connected;
	memset(old_pass, 0, sizeof old_pass);
	memset(old_token, 0, sizeof old_token);
	return changed;
}

int pp_xsc_timeout(uint64_t now)
{
	if (!x.open) return -1;
	return x.next_poll <= now ? 0 : (int)(x.next_poll - now);
}

void pp_xsc_stop(const char *why, int timeout_ms)
{
	if (!x.open) return;
	pid_t pid = x.stopper > 0 ? x.stopper : spawn_ppxfer("stop");
	uint64_t t0 = pp_now_ms();
	while (pid > 0) {
		pid_t r = waitpid(pid, NULL, WNOHANG);
		if (r == pid || (r < 0 && errno != EINTR)) break;
		if (pp_now_ms() - t0 >= (uint64_t)timeout_ms) {
			pp_log_event("xfer_screen", "stop rc=timeout why=%s", why);
			break;
		}
		usleep(20000);
	}
	pp_log_event("xfer_screen", "close why=%s uploads=%u clients_max=%u ms=%llu", why, x.sum.uploads, x.max_clients,
	             (unsigned long long)(pp_now_ms() - t0));
	x.open = 0;
	x.stopper = 0;
	forget_secrets();
}

const char *pp_xsc_title(void) { return T("File transfer"); }

const char *pp_xsc_hints(void)
{
	if (x.phase == XS_STOPPING) return "";
	if (x.phase == XS_NO_WIFI) return T("A Open Wi-Fi    B Back");
	return T("B Back");
}

/* ---- drawing ---- */

/* 512 B, 1.5 KB, 12.3 MB, 123 MB, 1.2 GB: units of 1024, as Files. */
static void fmt_size(unsigned long long n, char *out, size_t len)
{
	static const char *const unit[] = { "KB", "MB", "GB", "TB" };
	if (n < 1024) { snprintf(out, len, "%u B", (unsigned)n); return; }
	double v = (double)n / 1024.0;
	int u = 0;
	while (v >= 1024.0 && u < 3) { v /= 1024.0; u++; }
	if (v < 100.0) snprintf(out, len, "%.1f %s", v, unit[u]);
	else snprintf(out, len, "%.0f %s", v, unit[u]);
}

static void centred(const struct pp_font *f, int y, const char *s, pp_px c)
{
	int cols = (int)pp_utf8_cols(s, strlen(s));
	pp_text(f, (pp_screen.w - cols * f->w) / 2, y, s, c);
}

/* The address as shown: without the trailing '/'. */
static void address(char *out, size_t len)
{
	snprintf(out, len, "%s", x.sum.url);
	size_t n = strlen(out);
	if (n > 8 && out[n - 1] == '/') out[n - 1] = 0;
}

/* The QR code: the address and the login token (xfer.h pp_xfer_qr_text), so a phone that scans it
 * is logged in; typed by hand, the address asks for the user and password. */
static void draw_qr(void)
{
	char text[sizeof x.qr_for];
	if (pp_xfer_qr_text(x.sum.url, x.token, text, sizeof text) < 0) text[0] = 0;
	if (strcmp(x.qr_for, text)) {
		uint8_t tmp[sizeof x.qr];
		memcpy(x.qr_for, text, sizeof x.qr_for);
		x.qr_ok = text[0] && qrcodegen_encodeText(text, tmp, x.qr, qrcodegen_Ecc_MEDIUM, 1, 10, qrcodegen_Mask_AUTO, true);
		memset(tmp, 0, sizeof tmp);
	}
	memset(text, 0, sizeof text);
	if (!x.qr_ok) return;
	int size = qrcodegen_getSize(x.qr), quiet = 4;
	int scale = QR_BOX / (size + 2 * quiet);
	if (scale < 1) return;
	int side = (size + 2 * quiet) * scale, ox = QR_X + (QR_BOX - side) / 2, oy = QR_Y + (QR_BOX - side) / 2;
	pp_fill(ox, oy, side, side, 0xFFFFFFu);
	for (int r = 0; r < size; r++) {
		for (int c = 0; c < size; c++) {
			if (qrcodegen_getModule(x.qr, c, r)) pp_fill(ox + (quiet + c) * scale, oy + (quiet + r) * scale, scale, scale, 0x000000u);
		}
	}
}

void pp_xsc_draw(void)
{
	char text[320], a[24], b[24];
	switch (x.phase) {
	case XS_NO_WIFI:
		centred(&pp_font_title, LAY.xfer.msg_y, T("Wi-Fi not connected"), ROLE.text);
		return;
	case XS_STARTING:
		centred(&pp_font_title, LAY.xfer.msg_y, T("Starting..."), ROLE.text);
		return;
	case XS_STOPPING:
		centred(&pp_font_title, LAY.xfer.msg_y, T("Stopping..."), ROLE.text);
		return;
	case XS_FAILED:
		if (x.failed) centred(msg_font(pp_tr(x.failed)), LAY.xfer.msg_y, pp_tr(x.failed), ROLE.warning);
		return;
	default:
		break;
	}
	/* Address, user and password, large, and the QR code of the address beside them. */
	address(text, sizeof text);
	pp_text(&pp_font_body, TEXT_X, VALUES_Y, T("Address"), ROLE.text_dim);
	pp_text_fit(VALUE_FONT, TEXT_X, VALUES_Y + LAY.xfer.value_dy, LEFT_COLS, text, strlen(text), ROLE.text);
	pp_text(&pp_font_body, TEXT_X, VALUES_Y + LAY.xfer.row_pitch, T("Username"), ROLE.text_dim);
	pp_text_fit(VALUE_FONT, TEXT_X, VALUES_Y + LAY.xfer.row_pitch + LAY.xfer.value_dy, LEFT_COLS, x.sum.user, strlen(x.sum.user), ROLE.text);
	pp_text(&pp_font_body, TEXT_X, VALUES_Y + 2 * LAY.xfer.row_pitch, T("Password"), ROLE.text_dim);
	pp_text_fit(VALUE_FONT, TEXT_X, VALUES_Y + 2 * LAY.xfer.row_pitch + LAY.xfer.value_dy, LEFT_COLS, x.pass, strlen(x.pass), ROLE.hint_key);
	draw_qr();
	pp_fill(TEXT_X, LINE_Y, pp_screen.w - 2 * TEXT_X, 1, ROLE.line);
	/* Who is there, and what is coming in. */
	snprintf(text, sizeof text, T("Connected: %d"), x.sum.clients);
	pp_text(&pp_font_body, TEXT_X, LINE_Y + LAY.xfer.status_dy, text, ROLE.text);
	if (x.sum.uploads) {
		snprintf(text, sizeof text, T("Received: %u"), x.sum.uploads);
		pp_text(&pp_font_body, pp_screen.w - TEXT_X - (int)pp_text_cols(text) * CW, LINE_Y + LAY.xfer.status_dy, text, ROLE.text_dim);
	}
	if (x.sum.uploading) {
		/* "Receiving " and the name after it, dimmed. */
		const char *receiving = T("Receiving ");
		int y = LINE_Y + LAY.xfer.upload_dy, k = (int)pp_text_cols(receiving);
		pp_text(&pp_font_body, TEXT_X, y, receiving, ROLE.text);
		pp_text_fit(&pp_font_body, TEXT_X + k * CW, y, (pp_screen.w - 2 * TEXT_X) / CW - k, x.sum.upload_name,
		            strlen(x.sum.upload_name), ROLE.text_dim);
		int bar_w = pp_screen.w - 2 * TEXT_X;
		pp_fill(TEXT_X, y + LAY.xfer.bar_dy, bar_w, LAY.xfer.bar_h, ROLE.line);
		fmt_size(x.sum.upload_done, a, sizeof a);
		if (x.sum.upload_total) {
			unsigned long long t = x.sum.upload_total, d = x.sum.upload_done > t ? t : x.sum.upload_done;
			pp_fill(TEXT_X, y + LAY.xfer.bar_dy, (int)((unsigned long long)bar_w * d / t), LAY.xfer.bar_h, ROLE.accent);
			fmt_size(t, b, sizeof b);
			snprintf(text, sizeof text, T("%s of %s"), a, b);
			pp_text(&pp_font_body, TEXT_X, y + LAY.xfer.size_dy, text, ROLE.text_dim);
			snprintf(text, sizeof text, "%llu%%", d * 100 / t);
			pp_text(&pp_font_body, pp_screen.w - TEXT_X - (int)pp_text_cols(text) * CW, y + LAY.xfer.size_dy, text, ROLE.text_dim);
		} else {
			pp_text(&pp_font_body, TEXT_X, y + LAY.xfer.size_dy, a, ROLE.text_dim);
		}
	}
}

int pp_xsc_nav(long long *v)
{
	v[0] = x.phase;
	return 1;
}
