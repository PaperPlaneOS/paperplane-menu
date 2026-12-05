/* PaperPlane menu: the Wi-Fi screen (wifi_screen.h). GPL-2.0-only, see LICENSE. */
#include <stdio.h>
#ifdef PP_HOST
#include <stdlib.h>
#endif
#include <string.h>

#include "draw.h"
#include "hints.h"
#include "keyboard.h"
#include "layout.h"
#include "theme.h"
#include "ui_colours.h"
#include "wifi_screen.h"
#include "battery.h"

/* The layout's (layout.h pp_layout.wifi): the switch in the list's first row, the network and
 * status lines under it, the networks from the fourth row. */
#define LAY       pp_layout
#define TEXT_X    (LAY.margin)
#define CW        (LAY.cw) /* pp_font_body's width */
#define SWITCH_Y  (LAY.list.y)
#define ROW_H     (LAY.row_h)
#define INFO_Y    (LAY.wifi.info_y)
#define STATUS_Y  (LAY.wifi.status_y)
#define LIST_Y    (LAY.wifi.list_y)
#define LIST_ROWS (LAY.wifi.rows)
#define FOOT_Y    (LAY.foot.y)
#define BARS_W    18 /* draw_bars */
#define LOCK_H    10 /* g_lock */
#define TAG_COLS  13 /* "Not supported" */
#define TAG_X     (pp_screen.w - TEXT_X - LAY.scroll_room - TAG_COLS * CW)
#define LOCK_X    (TAG_X - 20)
#define NAME_X    (TEXT_X + BARS_W + 10)
#define NAME_COLS ((LOCK_X - 8 - NAME_X) / CW)
/* The Forget dialog's title, title-font columns: 30, fewer where the dialog is narrower (steps 2 and 3). */
#define FORGET_COLS ((LAY.dialog.w - 32) / pp_font_title.w < 30 ? (LAY.dialog.w - 32) / pp_font_title.w : 30)
#define FORGET_WHAT "It goes from the saved networks."
/* What was asked shows for this long at most, if ppwifi's files never catch up. */
#define PEND_MS   10000
#ifdef PP_HOST
/* Host tests: PP_WIFI_PEND_MS sets a shorter limit. */
static uint64_t pend_ms(void)
{
	const char *v = getenv("PP_WIFI_PEND_MS");
	return v ? strtoull(v, NULL, 10) : PEND_MS;
}
#define PEND_LIMIT pend_ms()
#else
#define PEND_LIMIT PEND_MS
#endif
int pp_wsc_layout_check(char *why, size_t whylen)
{
	PP_LAYOUT_RULE(LIST_Y + LIST_ROWS * ROW_H <= FOOT_Y, "Wi-Fi: the list reaches the footer");
	/* A row: bars, a name, the lock and the tag. The network line: 8 columns or more of its name
	 * beside the longest address. */
	PP_LAYOUT_RULE(NAME_COLS >= 16 && 8 + 2 + (int)strlen("255.255.255.255") <= (pp_screen.w - 2 * TEXT_X) / CW,
	               "Wi-Fi: no room for a network's name");
	/* The longest status lines and empty list's message, whole (at steps 2 and 3, in the smaller font
	 * where not in the body font: layout.h pp_layout_line_fits). */
	static const char *const msgs[] = { "Enterprise (802.1X) networks are not supported.", "Turn Wi-Fi on to see the networks in range.",
	                                    "The password must be 8 to 63 characters.", "Could not connect: no answer in time." };
	for (size_t i = 0; i < sizeof msgs / sizeof msgs[0]; i++)
		PP_LAYOUT_RULE(pp_layout_line_fits(msgs[i], (int)strlen(msgs[i]), pp_screen.w - 2 * TEXT_X), "Wi-Fi: a message does not fit");
	/* The Forget dialog (the question dialog) holds 30 columns of the title font (20 or more at steps
	 * 2 and 3: the name is cut sooner), and its line. */
	const struct pp_rect *d = &LAY.dialog;
	PP_LAYOUT_RULE(FORGET_COLS >= (LAY.step == PP_STEP_1 ? 30 : 20) && FORGET_COLS * pp_font_title.w + 32 <= d->w &&
	               pp_layout_line_fits(FORGET_WHAT, (int)sizeof FORGET_WHAT - 1, d->w - 32), "Wi-Fi: the Forget dialog's text does not fit");
	/* Every line of hints on one footer line (hints.h pp_hints_fit; layout.h pp_layout_hints_fit). */
	static const char *const hints[] = { "A Connect    X Rescan    Y Forget    B Back", "A Switch off    X Rescan    B Back" };
	for (size_t i = 0; i < sizeof hints / sizeof hints[0]; i++)
		PP_LAYOUT_RULE(pp_layout_hints_fit(hints[i]), "Wi-Fi: the hints do not fit the footer");
	return 0;
}

enum pend { PEND_NONE, PEND_ON, PEND_OFF, PEND_SCAN, PEND_CONNECT, PEND_FORGET };

static struct {
	int open;
	struct pp_wifi_summary sum;
	int was_on;
	struct pp_wifi_net nets[PP_WIFI_NETS];
	int n;
	int sel, top;            /* 0: the switch; 1..n: the networks */
	struct pp_ssid sel_ssid; /* keeps the selection on its network when the list changes */
	int pend;
	uint64_t pend_at;
	char pend_gen[24];
	struct pp_ssid target;   /* the network asked for last: its result shows */
	struct pp_ssid wrong_pw; /* its last result was a wrong password: A asks for one */
	char note[96];           /* until the next key */
	int forget_ask;
	struct pp_ssid forget;
	int kb_open;
	struct pp_kb kb;
	struct pp_ssid kb_target;
	uint64_t next_poll;
} w;

/* ---- pictures, original pixel drawings ---- */

static const char *const g_lock[] = {
	"  #####  ",
	" ##   ## ",
	" #     # ",
	" #     # ",
	"#########",
	"#########",
	"####.####",
	"#### ####",
	"#########",
	"#########",
};

static void pattern(const char *const *rows, int n, int x, int y, pp_px c)
{
	for (int r = 0; r < n; r++) {
		for (int i = 0; rows[r][i]; i++) {
			if (rows[r][i] == '#') pp_fill(x + i, y + r, 1, 1, c);
		}
	}
}

/* Four bars, 18 x 14, the lit ones in c. */
static void draw_bars(int bars, int x, int y, pp_px c)
{
	for (int i = 0; i < 4; i++) {
		int h = 4 + 3 * i;
		pp_fill(x + i * 5, y + 14 - h, 3, h, i < bars ? c : COL_THUMB);
	}
}

/* ---- text ---- */

/* A name as text to draw: its bytes, a NUL as '?' (the font shows other bad bytes as '?'). */
static size_t name_text(const struct pp_ssid *s, char *out, size_t cap)
{
	size_t n = (size_t)s->len < cap - 1 ? (size_t)s->len : cap - 1;
	for (size_t i = 0; i < n; i++) out[i] = s->b[i] ? (char)s->b[i] : '?';
	out[n] = 0;
	return n;
}

static const char *reason_text(const char *r)
{
	if (!strcmp(r, "wrong_password")) return "Wrong password.";
	if (!strcmp(r, "not_found")) return "Network not found.";
	if (!strcmp(r, "no_address")) return "No address (DHCP).";
	if (!strcmp(r, "refused")) return "The network refused the connection.";
	if (!strcmp(r, "timeout")) return "Could not connect: no answer in time.";
	if (!strcmp(r, "wifi_off")) return "Wi-Fi is off.";
	if (!strcmp(r, "bad_password")) return "The password must be 8 to 63 characters.";
	if (!strcmp(r, "bad_ssid")) return "This network's name can't be used.";
	if (!strcmp(r, "cancelled")) return "Connecting was interrupted.";
	return "Could not connect.";
}

void pp_wifi_row_value(const struct pp_wifi_summary *s, char *out, size_t len)
{
	if (!s->valid || s->wifi == WIFI_OFF) { snprintf(out, len, "Off"); return; }
	if (s->wifi == WIFI_STARTING) { snprintf(out, len, "Turning on..."); return; }
	if (s->wifi == WIFI_STOPPING) { snprintf(out, len, "Turning off..."); return; }
	if (s->wifi == WIFI_STUCK) { snprintf(out, len, "Restart needed"); return; }
	if (s->connected && s->ssid.len) { name_text(&s->ssid, out, len); return; }
	snprintf(out, len, "On");
}

/* ---- the model ---- */

static int wifi_on(void) { return w.sum.wifi == WIFI_ON; }

static void set_pend(int p, uint64_t now)
{
	w.pend = p;
	w.pend_at = now;
	snprintf(w.pend_gen, sizeof w.pend_gen, "%s", w.sum.gen);
}

static void start(const char *word, const char *a1, const char *a2, int pend, uint64_t now)
{
	if (pp_wifi_command(word, a1, a2) == 0) {
		set_pend(pend, now);
		/* The status bar's icon follows closely while it connects (battery.h). */
		if (!strcmp(word, "on") || !strcmp(word, "connect_hex")) pp_status_wifi_watch();
	} else {
		snprintf(w.note, sizeof w.note, "Could not start ppwifi. See PaperPlane/logs.");
	}
}

static void scan(uint64_t now)
{
	if (w.sum.scan == SCAN_RUNNING || w.pend == PEND_SCAN) return;
	start("scan", NULL, NULL, PEND_SCAN, now);
}

static void connect_to(const struct pp_ssid *s, const char *psk, uint64_t now)
{
	char hex[2 * PP_SSID_MAX + 1];
	pp_ssid_hex(s, hex);
	w.target = *s;
	if (pp_ssid_eq(&w.wrong_pw, s)) w.wrong_pw.len = 0;
	start("connect_hex", hex, psk, PEND_CONNECT, now);
}

static const struct pp_wifi_net *selected(void)
{
	return w.sel >= 1 && w.sel <= w.n ? &w.nets[w.sel - 1] : NULL;
}

static void clamp_sel(void)
{
	int rows = w.n + 1;
	if (w.sel < 0) w.sel = 0;
	if (w.sel >= rows) w.sel = rows - 1;
	/* The list shows networks 1..n in LIST_ROWS rows from top. */
	if (w.sel >= 1) {
		if (w.sel - 1 < w.top) w.top = w.sel - 1;
		if (w.sel - 1 >= w.top + LIST_ROWS) w.top = w.sel - LIST_ROWS;
	}
	if (w.top > w.n - LIST_ROWS) w.top = w.n - LIST_ROWS;
	if (w.top < 0) w.top = 0;
	const struct pp_wifi_net *n = selected();
	if (n) w.sel_ssid = n->ssid;
	else w.sel_ssid.len = 0;
}

static void read_files(uint64_t now)
{
	pp_wifi_read_summary(&w.sum);
	w.n = wifi_on() ? pp_wifi_read_networks(w.nets, PP_WIFI_NETS) : 0;
#ifdef PP_HOST
	{ /* host tests only (script waitlog): what the screen now has, once per change of the list's length or of the
	   * summary (its gen moves with every change ppwifi writes) */
		static int last_n = -1, last_c = -1, last_s = -1, last_conn = -1, last_w = -1;
		static char last_gen[sizeof w.sum.gen];
		if (w.n != last_n || w.sum.connect != last_c || w.sum.scan != last_s || w.sum.connected != last_conn ||
		    w.sum.wifi != last_w || strcmp(w.sum.gen, last_gen))
			pp_log_event("wifi_screen_host", "networks=%d scan=%d connect=%d connected=%d gen=%s wifi=%d", w.n, w.sum.scan,
			             w.sum.connect, w.sum.connected, w.sum.gen, w.sum.wifi);
		last_n = w.n, last_c = w.sum.connect, last_s = w.sum.scan, last_conn = w.sum.connected, last_w = w.sum.wifi;
		snprintf(last_gen, sizeof last_gen, "%s", w.sum.gen);
	}
#endif
	if (w.sel >= 1) { /* the same network stays selected */
		int at = -1;
		for (int i = 0; i < w.n; i++) {
			if (pp_ssid_eq(&w.nets[i].ssid, &w.sel_ssid)) { at = i; break; }
		}
		if (at >= 0) w.sel = at + 1;
	}
	clamp_sel();
	/* What was asked, until the files show it. */
	int gen_moved = strcmp(w.sum.gen, w.pend_gen) != 0;
	switch (w.pend) {
	case PEND_ON: if (w.sum.wifi == WIFI_STARTING || w.sum.wifi == WIFI_ON) w.pend = PEND_NONE; break;
	case PEND_OFF: if (w.sum.wifi == WIFI_STOPPING || w.sum.wifi == WIFI_OFF) w.pend = PEND_NONE; break;
	case PEND_SCAN: if (gen_moved && w.sum.scan != SCAN_IDLE) w.pend = PEND_NONE; break;
	case PEND_CONNECT:
		if (gen_moved && pp_ssid_eq(&w.sum.connect_ssid, &w.target) && w.sum.connect != CONN_IDLE) w.pend = PEND_NONE;
		break;
	case PEND_FORGET: {
		int still = 0;
		for (int i = 0; i < w.n; i++) {
			if (pp_ssid_eq(&w.nets[i].ssid, &w.forget) && w.nets[i].saved) still = 1;
		}
		if (!still) w.pend = PEND_NONE;
		break;
	}
	default: break;
	}
	if (w.pend != PEND_NONE && now - w.pend_at > PEND_LIMIT) {
		static const char *const why[] = { "", "Wi-Fi did not turn on. See the boot log.", "Wi-Fi did not turn off.",
		                                   "The scan did not start.", "ppwifi did not answer.", "" };
		snprintf(w.note, sizeof w.note, "%s", why[w.pend]);
#ifdef PP_HOST
		/* host tests only (script waitlog): the screen gave up waiting for ppwifi */
		pp_log_event("wifi_screen_host", "gave_up pend=%d after_ms=%llu", (int)w.pend, (unsigned long long)(now - w.pend_at));
#endif
		w.pend = PEND_NONE;
	}
	if (w.target.len && pp_ssid_eq(&w.sum.connect_ssid, &w.target) && w.sum.connect == CONN_FAILED &&
	    !strcmp(w.sum.reason, "wrong_password") && w.pend != PEND_CONNECT)
		w.wrong_pw = w.target;
	/* Just on (here, at boot or after a wake): a fresh list. */
	if (wifi_on() && !w.was_on) scan(now);
	w.was_on = wifi_on();
}

void pp_wsc_open(uint64_t now)
{
	memset(&w, 0, sizeof w);
	w.open = 1;
	pp_log_event("wifi_screen", "open");
	read_files(now); /* also scans if Wi-Fi is on */
	w.next_poll = now + WSC_POLL_MS;
}

int pp_wsc_active(void) { return w.open; }

int pp_wsc_summary(struct pp_wifi_summary *out)
{
	if (!w.open) return 0;
	*out = w.sum;
	return 1;
}

int pp_wsc_poll(uint64_t now)
{
	if (!w.open || now < w.next_poll) return 0;
	w.next_poll = now + WSC_POLL_MS;
	struct pp_wifi_summary before = w.sum;
	int n = w.n, pend = w.pend, sel = w.sel;
	struct pp_wifi_net nets[PP_WIFI_NETS];
	memcpy(nets, w.nets, sizeof nets);
	read_files(now);
	return memcmp(&before, &w.sum, sizeof before) || n != w.n || pend != w.pend || sel != w.sel ||
	       memcmp(nets, w.nets, sizeof nets);
}

int pp_wsc_timeout(uint64_t now)
{
	if (!w.open) return -1;
	return w.next_poll <= now ? 0 : (int)(w.next_poll - now);
}

static void toggle(uint64_t now)
{
	if (w.sum.wifi == WIFI_STUCK) {
		snprintf(w.note, sizeof w.note, "Wi-Fi error. Restart to use Wi-Fi");
		return;
	}
	int on = w.pend == PEND_ON || (w.pend != PEND_OFF && (w.sum.wifi == WIFI_ON || w.sum.wifi == WIFI_STARTING));
	w.target.len = 0;
	start(on ? "off" : "on", NULL, NULL, on ? PEND_OFF : PEND_ON, now);
}

static void open_keyboard(const struct pp_ssid *s)
{
	char name[PP_SSID_MAX + 1], title[96];
	name_text(s, name, sizeof name);
	snprintf(title, sizeof title, "Password for %s", name);
	pp_kb_open(&w.kb, title, 8, 63, 1);
	w.kb_target = *s;
	w.kb_open = 1;
}

static void choose(const struct pp_wifi_net *n, uint64_t now)
{
	static const char *const unsupported[] = { "", "", "WPA3-only networks are not supported.",
		"Enterprise (802.1X) networks are not supported.", "WEP networks are not supported.",
		"This network's security is not supported." };
	if (n->sec != SEC_OPEN && n->sec != SEC_PSK) {
		snprintf(w.note, sizeof w.note, "%s", unsupported[n->sec]);
		return;
	}
	if (w.sum.connected && pp_ssid_eq(&w.sum.ssid, &n->ssid)) {
		snprintf(w.note, sizeof w.note, "Already connected.");
		return;
	}
	if (n->sec == SEC_PSK && (!n->saved || pp_ssid_eq(&w.wrong_pw, &n->ssid))) {
		open_keyboard(&n->ssid);
		return;
	}
	connect_to(&n->ssid, NULL, now);
}

int pp_wsc_key(enum pp_btn b, int repeating, uint64_t now)
{
	w.note[0] = 0;
	if (w.kb_open) {
		enum pp_kb_result r = pp_kb_key(&w.kb, b, repeating);
		if (r == KB_DONE) connect_to(&w.kb_target, w.kb.text, now);
		if (r != KB_NONE) { pp_kb_clear(&w.kb); w.kb_open = 0; }
		return 0;
	}
	if (w.forget_ask) {
		if (b == B_A) {
			char hex[2 * PP_SSID_MAX + 1];
			pp_ssid_hex(&w.forget, hex);
			if (pp_ssid_eq(&w.target, &w.forget)) w.target.len = 0;
			start("forget_hex", hex, NULL, PEND_FORGET, now);
			w.forget_ask = 0;
		} else if (b == B_B) {
			w.forget_ask = 0;
		}
		return 0;
	}
	const struct pp_wifi_net *n = selected();
	switch (b) {
	case B_UP: w.sel = w.sel > 0 ? w.sel - 1 : repeating ? 0 : w.n; break;
	case B_DOWN: w.sel = w.sel < w.n ? w.sel + 1 : repeating ? w.n : 0; break;
	case B_L1: w.sel = w.sel > LIST_ROWS ? w.sel - LIST_ROWS : 0; break;
	case B_R1: w.sel = w.sel + LIST_ROWS <= w.n ? w.sel + LIST_ROWS : w.n; break;
	case B_LEFT: case B_RIGHT: if (w.sel == 0) toggle(now); break;
	case B_A:
		if (w.sel == 0) toggle(now);
		else if (n) choose(n, now);
		break;
	case B_X:
		if (wifi_on()) scan(now);
		else snprintf(w.note, sizeof w.note, "Wi-Fi is off.");
		break;
	case B_Y:
		if (n && n->saved) { w.forget_ask = 1; w.forget = n->ssid; }
		break;
	case B_B: case B_START:
		if (w.kb_open) pp_kb_clear(&w.kb);
		w.open = 0;
		pp_log_event("wifi_screen", "close");
		return 1;
	default: break;
	}
	clamp_sel();
	return 0;
}

const char *pp_wsc_title(void) { return w.kb_open ? w.kb.title : "Wi-Fi"; }

const char *pp_wsc_hints(void)
{
	if (w.kb_open) return pp_kb_hints(&w.kb);
	if (w.forget_ask) return "";
	const struct pp_wifi_net *n = selected();
	int on = w.pend == PEND_ON || (w.pend != PEND_OFF && w.sum.wifi != WIFI_OFF && w.sum.wifi != WIFI_STUCK);
	if (!n) return !on ? "A Switch on    B Back" : wifi_on() ? "A Switch off    X Rescan    B Back" : "A Switch off    B Back";
	return n->saved ? "A Connect    X Rescan    Y Forget    B Back" : "A Connect    X Rescan    B Back";
}

/* The line under the connected network: what is happening, or why it failed. *warn 1 for a
 * failure. Empty when there is nothing to say. */
static void status_line(char *out, size_t len, int *warn)
{
	char name[PP_SSID_MAX + 1];
	const struct pp_wifi_summary *s = &w.sum;
	int for_target = w.target.len && pp_ssid_eq(&s->connect_ssid, &w.target);
	*warn = 0;
	out[0] = 0;
	if (w.note[0]) { snprintf(out, len, "%s", w.note); *warn = 1; return; }
	if (s->wifi == WIFI_STUCK) { snprintf(out, len, "Wi-Fi error. Restart to use Wi-Fi"); *warn = 1; return; }
	if (w.pend == PEND_ON || (s->wifi == WIFI_STARTING && w.pend != PEND_OFF)) { snprintf(out, len, "Turning on..."); return; }
	if (w.pend == PEND_OFF || s->wifi == WIFI_STOPPING) { snprintf(out, len, "Turning off..."); return; }
	if (s->wifi != WIFI_ON) return;
	name_text(&w.target, name, sizeof name);
	if (w.pend == PEND_CONNECT || (for_target && s->connect == CONN_RUNNING)) {
		snprintf(out, len, "Connecting to %s...", name);
		return;
	}
	if (for_target && s->connect == CONN_ASSOCIATED) { snprintf(out, len, "Getting an address..."); return; }
	if (for_target && s->connect == CONN_FAILED) { snprintf(out, len, "%s", reason_text(s->reason)); *warn = 1; return; }
	if (w.pend == PEND_FORGET) { snprintf(out, len, "Forgetting..."); return; }
	if (w.pend == PEND_SCAN || s->scan == SCAN_RUNNING) { snprintf(out, len, "Scanning..."); return; }
	if (for_target && s->connect == CONN_OK && s->connected) { snprintf(out, len, "Connected."); return; }
}

static void draw_list(pp_px accent)
{
	char name[PP_SSID_MAX + 1];
	const struct pp_wifi_summary *s = &w.sum;
	if (!wifi_on() || w.n == 0) {
		const char *msg = !wifi_on() ? (w.pend == PEND_ON || s->wifi == WIFI_STARTING ? "" : "Turn Wi-Fi on to see the networks in range.")
		                  : (w.pend == PEND_SCAN || s->scan == SCAN_RUNNING) ? "Looking for networks..."
		                  : "No networks found. X looks again.";
		int cols = (int)strlen(msg);
		const struct pp_font *f = pp_layout_line_font(cols, pp_screen.w - 2 * TEXT_X);
		pp_text(f, (pp_screen.w - cols * f->w) / 2, LAY.wifi.msg_y, msg, COL_DIM);
		return;
	}
	for (int r = 0; r < LIST_ROWS && w.top + r < w.n; r++) {
		const struct pp_wifi_net *n = &w.nets[w.top + r];
		int y = LIST_Y + r * ROW_H;
		int sel = w.sel == w.top + r + 1;
		if (sel) pp_fill(0, y, pp_screen.w - LAY.scroll_room, ROW_H, accent);
		pp_px fg = sel ? COL_SELTEXT : COL_TEXT;
		int supported = n->sec == SEC_OPEN || n->sec == SEC_PSK;
		draw_bars(pp_wifi_bars(n->signal), TEXT_X, y + (ROW_H - 14) / 2, sel ? COL_SELTEXT : COL_BATT);
		size_t nb = name_text(&n->ssid, name, sizeof name);
		pp_px nc = supported ? fg : (sel ? COL_SELTEXT : COL_DIM);
		if (sel) pp_marquee_text(NAME_X, y + LAY.row_text_y, NAME_COLS, name, nb, nc, accent);
		else pp_text_fit(&pp_font_body, NAME_X, y + LAY.row_text_y, NAME_COLS, name, nb, nc);
		if (n->sec != SEC_OPEN) pattern(g_lock, (int)(sizeof g_lock / sizeof g_lock[0]), LOCK_X, y + (ROW_H - LOCK_H) / 2, sel ? COL_SELTEXT : COL_DIM);
		const char *tag = "";
		pp_px tc = sel ? COL_SELTEXT : COL_DIM;
		int connecting = w.target.len && pp_ssid_eq(&n->ssid, &w.target) &&
		                 (w.pend == PEND_CONNECT || (pp_ssid_eq(&s->connect_ssid, &w.target) &&
		                                             (s->connect == CONN_RUNNING || s->connect == CONN_ASSOCIATED)));
		if (!supported) tag = "Not supported";
		else if (s->connected && pp_ssid_eq(&s->ssid, &n->ssid)) { tag = "Connected"; if (!sel) tc = COL_CHARGE; }
		else if (connecting) tag = "Connecting";
		else if (n->saved) tag = "Saved";
		pp_text(&pp_font_body, pp_screen.w - TEXT_X - LAY.scroll_room - (int)strlen(tag) * CW, y + LAY.row_text_y, tag, tc);
	}
	if (w.n > LIST_ROWS) {
		int area = LIST_ROWS * ROW_H, bar_h = area * LIST_ROWS / w.n;
		if (bar_h < LAY.scroll_min) bar_h = LAY.scroll_min;
		int bar_y = LIST_Y + (area - bar_h) * w.top / (w.n - LIST_ROWS);
		pp_fill(pp_screen.w - LAY.scroll_right, bar_y, LAY.scroll_w, bar_h, COL_THUMB);
	}
}

void pp_wsc_draw(pp_px accent)
{
	char text[128], name[PP_SSID_MAX + 1];
	if (w.kb_open) { pp_kb_draw(&w.kb, accent); return; }
	const struct pp_wifi_summary *s = &w.sum;
	/* The switch. */
	int sel = w.sel == 0;
	if (sel) pp_fill(0, SWITCH_Y, pp_screen.w, ROW_H, accent);
	pp_text(&pp_font_body, TEXT_X, SWITCH_Y + LAY.row_text_y, "Wi-Fi", sel ? COL_SELTEXT : COL_TEXT);
	int on = w.pend == PEND_ON || (w.pend != PEND_OFF && s->wifi != WIFI_OFF && s->wifi != WIFI_STUCK);
	snprintf(text, sizeof text, sel ? "< %s >" : "%s", on ? "On" : "Off");
	pp_text(&pp_font_body, pp_screen.w - TEXT_X - (int)strlen(text) * CW, SWITCH_Y + LAY.row_text_y, text, sel ? COL_SELTEXT : COL_DIM);
	/* The network it is on, and its address. */
	if (s->wifi == WIFI_ON) {
		if (s->ssid.len && !strcmp(s->link, "COMPLETED")) {
			size_t nb = name_text(&s->ssid, name, sizeof name);
			int ip_cols = s->ip[0] ? (int)strlen(s->ip) : 10;
			pp_text_fit(&pp_font_body, TEXT_X, INFO_Y, (pp_screen.w - 2 * TEXT_X) / CW - ip_cols - 2, name, nb,
			            s->connected ? COL_CHARGE : COL_TEXT);
			const char *ip = s->ip[0] ? s->ip : "No address";
			pp_text(&pp_font_body, pp_screen.w - TEXT_X - (int)strlen(ip) * CW, INFO_Y, ip, COL_DIM);
		} else {
			pp_text(&pp_font_body, TEXT_X, INFO_Y, "Not connected", COL_DIM);
		}
	}
	int warn;
	status_line(text, sizeof text, &warn);
	if (text[0]) {
		const struct pp_font *f = pp_layout_line_font((int)pp_utf8_cols(text, strlen(text)), pp_screen.w - 2 * TEXT_X);
		pp_text_fit(f, TEXT_X, STATUS_Y, (pp_screen.w - 2 * TEXT_X) / f->w, text, strlen(text), warn ? COL_WARN : COL_TEXT);
	}
	pp_fill(TEXT_X, LIST_Y - 5, pp_screen.w - 2 * TEXT_X, 1, COL_THUMB);
	draw_list(accent);
	if (w.forget_ask) { /* the question dialog (layout.h) */
		const struct pp_rect *d = &LAY.dialog;
		pp_marquee_hide();
		size_t nb = name_text(&w.forget, name, sizeof name);
		pp_fill(d->x, d->y, d->w, d->h, COL_BAR);
		snprintf(text, sizeof text, "Forget %.*s?", (int)nb, name);
		int cols = (int)pp_utf8_cols(text, strlen(text));
		if (cols > FORGET_COLS) cols = FORGET_COLS;
		pp_text_fit(&pp_font_title, d->x + (d->w - cols * pp_font_title.w) / 2, d->y + LAY.dialog_row_y[0], FORGET_COLS, text,
		            strlen(text), COL_TEXT);
		const struct pp_font *lf = pp_layout_line_font((int)sizeof FORGET_WHAT - 1, d->w - 32);
		pp_text(lf, d->x + (d->w - (int)(sizeof FORGET_WHAT - 1) * lf->w) / 2, d->y + LAY.dialog_row_y[1], FORGET_WHAT, COL_DIM);
		pp_hints_draw(&pp_font_body, d->x + (d->w - 14 * CW) / 2, d->y + LAY.dialog_row_y[2], 14, "A Yes     B No",
		              pp_theme_hint(accent), COL_DIM);
	}
}

int pp_wsc_nav(long long *v)
{
	v[0] = w.sel;
	v[1] = w.pend;
	v[2] = w.forget_ask;
	v[3] = w.kb_open;
	v[4] = w.kb_open ? pp_kb_nav(&w.kb) : 0;
	return 5;
}
