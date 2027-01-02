/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the Bluetooth screen (bt_screen.h).
 *
 * Its wording: the switch row "Bluetooth" On/Off, the status line ("Turning on...", "Turning off...", "Scanning...",
 * "Pairing...", "Connecting...", "Connected", "Failed to pair", "Failed to connect", "Restart needed"), the
 * empty list's "Put the device in pairing mode.", the dialog "Forget <name>?" with "It goes from the paired
 * devices.", the footer "A Pair  X Scan  Y Forget  B Back", and the rows' tags "Connected" and "Paired". Anything else
 * it might say is left unsaid. */
#include <stdio.h>
#include <string.h>

#include "bt_screen.h"
#include "chrome.h"
#include "draw.h"
#include "hints.h"
#include "input.h"
#include "lang.h"
#include "layout.h"
#include "theme.h"
#include "ui_colours.h"

/* The Wi-Fi screen's regions (layout.h pp_layout.wifi): the switch in the list's first row, the status line where
 * Wi-Fi has its network line, the devices from Wi-Fi's list row. */
#define LAY       pp_layout
#define TEXT_X    (LAY.margin)
#define CW        (LAY.cw)
#define SWITCH_Y  (LAY.list.y)
#define ROW_H     (LAY.row_h)
#define STATUS_Y  (LAY.wifi.info_y)
#define LIST_Y    (LAY.wifi.list_y)
#define LIST_ROWS (LAY.wifi.rows)
#define FOOT_Y    (LAY.bottom)
#define TAG_COLS  9 /* "Connected" */
#define TAG_X     (pp_screen.w - TEXT_X - LAY.scroll_room - TAG_COLS * CW)
#define NAME_X    (TEXT_X)
#define NAME_COLS ((TAG_X - 8 - NAME_X) / CW)
/* The Forget dialog's title, title-font columns: 30, fewer where the dialog is narrower (steps 2 and 3). */
#define FORGET_COLS ((LAY.dialog.w - 32) / pp_font_title.w < 30 ? (LAY.dialog.w - 32) / pp_font_title.w : 30)
#define HINTS     N_("A Pair  X Scan  Y Forget  B Back")
#define EMPTY     N_("Put the device in pairing mode.")
#define FORGET_WHAT N_("It goes from the paired devices.")
#define YES_NO    N_("A Yes     B No")
/* What was asked shows for this long at most, if ppbt's files never catch up (turning on takes a few
 * seconds). */
#define PEND_MS   10000
/* A command that waits for another one's end (start) is given up after this long. */
#define LATER_MS  40000
/* After a pairing or a connection: "Connecting..." until the controller's input node is there, at most this long
 * (the node comes a few hundred ms after BlueZ's connection). */
#define NODE_WAIT_MS 5000

int pp_bsc_layout_check(char *why, size_t whylen)
{
	PP_LAYOUT_RULE(LIST_Y + LIST_ROWS * ROW_H <= FOOT_Y, "Bluetooth: the list reaches the footer");
	PP_LAYOUT_RULE(STATUS_Y + LAY.lh <= LIST_Y - 5, "Bluetooth: the status line reaches the list");
	/* A row: 16 columns or more of a name beside the longest tag. */
	PP_LAYOUT_RULE(NAME_COLS >= 16, "Bluetooth: no room for a controller's name");
	/* The status lines and the empty list's message, whole (at steps 2 and 3, in the smaller font where not in the
	 * body font: layout.h pp_layout_line_fits). */
	static const char *const msgs[] = { EMPTY, N_("Restart needed"), N_("Turning on..."), N_("Turning off..."), N_("Scanning..."),
	                                    N_("Pairing..."), N_("Connecting..."), N_("Connected"), N_("Failed to pair"),
	                                    N_("Failed to connect") };
	for (size_t i = 0; i < sizeof msgs / sizeof msgs[0]; i++)
		PP_LAYOUT_RULE(pp_layout_line_fits(pp_tr(msgs[i]), (int)pp_text_cols(pp_tr(msgs[i])), pp_screen.w - 2 * TEXT_X),
		               "Bluetooth: a message does not fit");
	/* The switch row: its label and the widest value ("< Off >"). */
	const int on_cols = (int)pp_text_cols(T("On")), off_cols = (int)pp_text_cols(T("Off"));
	PP_LAYOUT_RULE((int)strlen("Bluetooth") + 2 + 4 + (on_cols > off_cols ? on_cols : off_cols) <= (pp_screen.w - 2 * TEXT_X) / CW,
	               "Bluetooth: the switch row does not fit");
	/* A row's tags. */
	PP_LAYOUT_RULE(pp_layout_cols_fit(T("Connected"), TAG_COLS) && pp_layout_cols_fit(T("Paired"), TAG_COLS),
	               "Bluetooth: a controller's tag does not fit");
	/* The Forget dialog holds 30 columns of the title font (20 or more at steps 2 and 3), and its answers. */
	const struct pp_rect *d = &LAY.dialog;
	PP_LAYOUT_RULE(FORGET_COLS >= (LAY.step == PP_STEP_1 ? 30 : 20) && FORGET_COLS * pp_font_title.w + 32 <= d->w &&
	               (int)pp_text_cols(pp_tr(YES_NO)) * CW + 32 <= d->w &&
	               pp_layout_line_fits(pp_tr(FORGET_WHAT), (int)pp_text_cols(pp_tr(FORGET_WHAT)), d->w - 32),
	               "Bluetooth: the Forget dialog's text does not fit");
	PP_LAYOUT_RULE(pp_layout_hints_fit(pp_tr(HINTS)), "Bluetooth: the hints do not fit the footer");
	return 0;
}

enum pend { PEND_NONE, PEND_ON, PEND_OFF, PEND_SCAN, PEND_PAIR, PEND_CONNECT, PEND_FORGET };

static struct {
	int open;
	struct pp_bt_summary sum;
	int was_on;
	struct pp_bt_dev devs[PP_BT_DEVS];
	int n;
	int sel, top;    /* 0: the switch; 1..n: the devices */
	char sel_id[16]; /* keeps the selection on its device when the list changes */
	int pend;
	uint64_t pend_at;
	char pend_gen[24];
	char target[16]; /* the device asked for last (pair or connect): its result shows */
	int target_op;   /* BT_OP_PAIR or BT_OP_CONNECT */
	char later[8], later_id[16]; /* a command that waits for the end of another one (start) */
	uint64_t ok_at;  /* when its result came: "Connected" once its node is there, or NODE_WAIT_MS on */
	int forget_ask;
	char forget[16];
	struct pp_bt_name forget_name;
	uint64_t next_poll;
} s;

static int bt_on(void) { return s.sum.bt == BT_ON; }

static void set_pend(int p, uint64_t now)
{
	s.pend = p;
	s.pend_at = now;
	snprintf(s.pend_gen, sizeof s.pend_gen, "%s", s.sum.gen);
}

static int start(const char *word, const char *arg, int pend, uint64_t now)
{
	s.later[0] = 0;
	/* ppbt does one thing at a time and refuses a second, and the menu may be calling a paired controller just now (bt.h
	 * pp_bt_call_tick, about 11 s for one that is off): what the person asked for goes out when that has ended (read_files).
	 * What already runs for the same device is not asked for again. */
	if (arg && s.sum.op_state == BT_OPS_RUNNING) {
		const int same = !strcmp(s.sum.op_id, arg) && s.sum.op == (pend == PEND_PAIR ? BT_OP_PAIR : pend == PEND_CONNECT ? BT_OP_CONNECT : -1);
		if (!same) {
			snprintf(s.later, sizeof s.later, "%s", word);
			snprintf(s.later_id, sizeof s.later_id, "%s", arg);
			set_pend(pend, now);
		}
		return 0;
	}
	if (pp_bt_command(word, arg) != 0) return -1;
	set_pend(pend, now);
	return 0;
}

static void scan(uint64_t now)
{
	if (s.sum.scan == BT_SCAN_RUNNING || s.pend == PEND_SCAN) return;
	start("scan", NULL, PEND_SCAN, now);
}

static const struct pp_bt_dev *selected(void)
{
	return s.sel >= 1 && s.sel <= s.n ? &s.devs[s.sel - 1] : NULL;
}

static const struct pp_bt_dev *find(const char *id)
{
	for (int i = 0; i < s.n; i++)
		if (!strcmp(s.devs[i].id, id)) return &s.devs[i];
	return NULL;
}

static void clamp_sel(void)
{
	int rows = s.n + 1;
	if (s.sel < 0) s.sel = 0;
	if (s.sel >= rows) s.sel = rows - 1;
	if (s.sel >= 1) {
		if (s.sel - 1 < s.top) s.top = s.sel - 1;
		if (s.sel - 1 >= s.top + LIST_ROWS) s.top = s.sel - LIST_ROWS;
	}
	if (s.top > s.n - LIST_ROWS) s.top = s.n - LIST_ROWS;
	if (s.top < 0) s.top = 0;
	const struct pp_bt_dev *d = selected();
	snprintf(s.sel_id, sizeof s.sel_id, "%s", d ? d->id : "");
}

/* The target's operation in the summary: running, ok or failed, or -1 when the summary is about another. */
static int target_state(void)
{
	if (!s.target[0] || s.sum.op != s.target_op || strcmp(s.sum.op_id, s.target)) return -1;
	return s.sum.op_state;
}

static void read_files(uint64_t now)
{
	pp_bt_read_summary(&s.sum);
	s.n = bt_on() ? pp_bt_screen_list(s.devs, pp_bt_read_devices(s.devs, PP_BT_DEVS)) : 0; /* bt.h: what is hidden, the order */
	if (s.sel >= 1 && s.sel_id[0]) { /* the same device stays selected */
		for (int i = 0; i < s.n; i++)
			if (!strcmp(s.devs[i].id, s.sel_id)) { s.sel = i + 1; break; }
	}
	clamp_sel();
	if (s.later[0] && (!bt_on() || now - s.pend_at > LATER_MS)) { s.later[0] = 0; s.pend = PEND_NONE; }
	if (s.later[0] && s.sum.op_state != BT_OPS_RUNNING) {
		char word[sizeof s.later], id[sizeof s.later_id];
		memcpy(word, s.later, sizeof word);
		memcpy(id, s.later_id, sizeof id);
		if (start(word, id, s.pend, now) != 0) s.pend = PEND_NONE;
	}
	int gen_moved = strcmp(s.sum.gen, s.pend_gen) != 0;
	switch (s.later[0] ? PEND_NONE : s.pend) {
	case PEND_ON: if (s.sum.bt == BT_STARTING || s.sum.bt == BT_ON || s.sum.bt == BT_STUCK) s.pend = PEND_NONE; break;
	case PEND_OFF: if (s.sum.bt == BT_STOPPING || s.sum.bt == BT_OFF || s.sum.bt == BT_STUCK) s.pend = PEND_NONE; break;
	case PEND_SCAN: if (gen_moved && s.sum.scan != BT_SCAN_IDLE) s.pend = PEND_NONE; break;
	case PEND_PAIR: case PEND_CONNECT:
		if (gen_moved && target_state() >= BT_OPS_RUNNING) s.pend = PEND_NONE;
		break;
	case PEND_FORGET: {
		const struct pp_bt_dev *d = find(s.forget);
		if (!d || !d->paired) s.pend = PEND_NONE;
		break;
	}
	default: break;
	}
	if (s.pend != PEND_NONE && !s.later[0] && now - s.pend_at > PEND_MS) s.pend = PEND_NONE; /* nothing came: the files say what is */
	if (target_state() == BT_OPS_OK && !s.ok_at) s.ok_at = now ? now : 1;
	/* Just on (here, at boot or after a wake): a fresh list. */
	if (bt_on() && !s.was_on) scan(now);
	s.was_on = bt_on();
#ifdef PP_HOST
	{ /* host tests only (script waitlog): what the screen now has, once per change (ids and names never) */
		static int last[10] = { -1 };
		static char last_gen[sizeof s.sum.gen];
		int cur[10] = { s.sum.bt, s.sum.scan, s.n, s.sum.op, s.sum.op_state, s.sum.paired, s.sum.input, s.pend, s.ok_at != 0,
		                s.sum.audio };
		if (memcmp(cur, last, sizeof last) || strcmp(s.sum.gen, last_gen))
			pp_log_event("bt_screen_host", "bt=%d scan=%d n=%d op=%d op_state=%d paired=%d input=%d pend=%d ok=%d audio=%d gen=%s",
			             cur[0], cur[1], cur[2], cur[3], cur[4], cur[5], cur[6], cur[7], cur[8], cur[9], s.sum.gen);
		memcpy(last, cur, sizeof last);
		snprintf(last_gen, sizeof last_gen, "%s", s.sum.gen);
	}
#endif
}

void pp_bsc_open(uint64_t now)
{
	memset(&s, 0, sizeof s);
	s.open = 1;
	pp_log_event("bt_screen", "open");
	read_files(now); /* also scans if Bluetooth is on */
	s.next_poll = now + BSC_POLL_MS;
}

int pp_bsc_active(void) { return s.open; }

int pp_bsc_summary(struct pp_bt_summary *out)
{
	if (!s.open) return 0;
	*out = s.sum;
	return 1;
}

void pp_bsc_close(void)
{
	if (!s.open) return;
	/* A scan left running would slow a connected controller (discovery shares the radio): it ends with the screen. */
	if (s.sum.scan == BT_SCAN_RUNNING || s.pend == PEND_SCAN) pp_bt_command("scan_stop", NULL);
	s.open = 0;
	pp_bt_row_watch(pp_now_ms()); /* the status bar's icon goes on from the row's copy: read it again (bt.h) */
	pp_log_event("bt_screen", "close");
}

int pp_bsc_poll(uint64_t now)
{
	if (!s.open || now < s.next_poll) return 0;
	s.next_poll = now + BSC_POLL_MS;
	struct pp_bt_summary before = s.sum;
	int n = s.n, pend = s.pend, sel = s.sel, had = s.ok_at != 0;
	static struct pp_bt_dev devs[PP_BT_DEVS];
	memcpy(devs, s.devs, sizeof devs);
	read_files(now);
	/* "Connecting..." turns to "Connected" when the node comes, or after NODE_WAIT_MS: a redraw then too. */
	int waiting = s.ok_at && now - s.ok_at <= NODE_WAIT_MS + BSC_POLL_MS;
	return memcmp(&before, &s.sum, sizeof before) || n != s.n || pend != s.pend || sel != s.sel || had != (s.ok_at != 0) ||
	       waiting || memcmp(devs, s.devs, sizeof devs);
}

int pp_bsc_timeout(uint64_t now)
{
	if (!s.open) return -1;
	return s.next_poll <= now ? 0 : (int)(s.next_poll - now);
}

static int shown_on(void)
{
	return s.pend == PEND_ON || (s.pend != PEND_OFF && (s.sum.bt == BT_ON || s.sum.bt == BT_STARTING));
}

static void toggle(uint64_t now)
{
	if (s.sum.bt == BT_STUCK) return; /* the status line says it: "Restart needed" */
	int on = shown_on();
	s.target[0] = 0;
	s.later[0] = 0;
	s.ok_at = 0;
	start(on ? "off" : "on", NULL, on ? PEND_OFF : PEND_ON, now);
}

static void choose(const struct pp_bt_dev *d, uint64_t now)
{
	if (pp_bt_dev_connected(d)) return; /* the row says Connected */
	int pair = !d->paired;
	if (start(pair ? "pair" : "connect", d->id, pair ? PEND_PAIR : PEND_CONNECT, now) == 0) {
		snprintf(s.target, sizeof s.target, "%s", d->id);
		s.target_op = pair ? BT_OP_PAIR : BT_OP_CONNECT;
		s.ok_at = 0;
	}
}

int pp_bsc_key(enum pp_btn b, int repeating, uint64_t now)
{
	if (s.forget_ask) {
		if (b == B_A) {
			if (!strcmp(s.target, s.forget)) s.target[0] = 0;
			start("forget", s.forget, PEND_FORGET, now);
			s.forget_ask = 0;
		} else if (b == B_B) {
			s.forget_ask = 0;
		}
		return 0;
	}
	const struct pp_bt_dev *d = selected();
	switch (b) {
	case B_UP: s.sel = s.sel > 0 ? s.sel - 1 : repeating ? 0 : s.n; break;
	case B_DOWN: s.sel = s.sel < s.n ? s.sel + 1 : repeating ? s.n : 0; break;
	case B_L1: s.sel = s.sel > LIST_ROWS ? s.sel - LIST_ROWS : 0; break;
	case B_R1: s.sel = s.sel + LIST_ROWS <= s.n ? s.sel + LIST_ROWS : s.n; break;
	case B_LEFT: case B_RIGHT: if (s.sel == 0) toggle(now); break;
	case B_A:
		if (s.sel == 0) toggle(now);
		else if (d) choose(d, now);
		break;
	case B_X:
		if (bt_on()) scan(now);
		break;
	case B_Y:
		if (d && d->paired) {
			s.forget_ask = 1;
			snprintf(s.forget, sizeof s.forget, "%s", d->id);
			s.forget_name = d->name;
		}
		break;
	case B_B: case B_START:
		pp_bsc_close();
		return 1;
	default: break;
	}
	clamp_sel();
	return 0;
}

const char *pp_bsc_title(void) { return "Bluetooth"; }

const char *pp_bsc_hints(void) { return s.forget_ask ? "" : pp_tr(HINTS); }

/* The line under the switch: what is happening, or why it failed (*warn 1). Empty when there is nothing to say. */
static const char *status_line(int *warn)
{
	*warn = 0;
	if (s.sum.bt == BT_STUCK) { *warn = 1; return T("Restart needed"); }
	if (s.pend == PEND_ON || (s.sum.bt == BT_STARTING && s.pend != PEND_OFF)) return T("Turning on...");
	if (s.pend == PEND_OFF || s.sum.bt == BT_STOPPING) return T("Turning off...");
	if (!bt_on()) return "";
	int t = target_state();
	if (s.pend == PEND_PAIR || (s.target_op == BT_OP_PAIR && t == BT_OPS_RUNNING)) return T("Pairing...");
	if (s.pend == PEND_CONNECT || (s.target_op == BT_OP_CONNECT && t == BT_OPS_RUNNING)) return T("Connecting...");
	if (s.target_op == BT_OP_PAIR && t == BT_OPS_FAILED) { *warn = 1; return T("Failed to pair"); }
	if (s.target_op == BT_OP_CONNECT && t == BT_OPS_FAILED) { *warn = 1; return T("Failed to connect"); }
	if (t == BT_OPS_OK) {
		const struct pp_bt_dev *d = find(s.target);
		if (d && d->kind == BT_KIND_AUDIO && d->audio) return T("Connected"); /* its stream is there: no node to wait for */
		if (d && d->input) {
			/* ppbt's ok comes once the controller's input is in sysfs (input=1); the menu's own open of its node
			 * follows by inotify: until then, still connecting. */
			if (!pp_input_pads() && s.ok_at && pp_now_ms() - s.ok_at < NODE_WAIT_MS) return T("Connecting...");
			return T("Connected");
		}
	}
	if (s.pend == PEND_SCAN || s.sum.scan == BT_SCAN_RUNNING) return T("Scanning...");
	return "";
}

static void draw_list(void)
{
	char name[PP_BT_NAME_MAX + 1];
	if (!bt_on() || s.pend == PEND_OFF) return;
	if (s.n == 0) {
		const char *msg = pp_tr(EMPTY);
		int cols = (int)pp_text_cols(msg);
		const struct pp_font *f = pp_layout_line_font(cols, pp_screen.w - 2 * TEXT_X);
		pp_text(f, (pp_screen.w - cols * f->w) / 2, LAY.wifi.msg_y, msg, ROLE.text_dim);
		return;
	}
	for (int r = 0; r < LIST_ROWS && s.top + r < s.n; r++) {
		const struct pp_bt_dev *d = &s.devs[s.top + r];
		int y = LIST_Y + r * ROW_H;
		int sel = s.sel == s.top + r + 1;
		if (sel) pp_chrome_row(0, y, pp_screen.w - LAY.scroll_room, ROW_H);
		pp_px fg = sel ? ROLE.selected_text : ROLE.text;
		size_t nb = pp_bt_name_text(&d->name, name, sizeof name);
		if (sel) pp_marquee_text(NAME_X, y + LAY.row_text_y, NAME_COLS, name, nb, fg, ROLE.selected_row);
		else pp_text_fit(&pp_font_body, NAME_X, y + LAY.row_text_y, NAME_COLS, name, nb, fg);
		const char *tag = "";
		pp_px tc = sel ? ROLE.selected_text : ROLE.text_dim;
		if (pp_bt_dev_connected(d)) { tag = T("Connected"); if (!sel) tc = ROLE.charging; }
		else if (d->paired) tag = T("Paired");
		pp_text(&pp_font_body, pp_screen.w - TEXT_X - LAY.scroll_room - (int)pp_text_cols(tag) * CW, y + LAY.row_text_y, tag, tc);
	}
	if (s.n > LIST_ROWS) {
		int area = LIST_ROWS * ROW_H, bar_h = area * LIST_ROWS / s.n;
		if (bar_h < LAY.scroll_min) bar_h = LAY.scroll_min;
		int bar_y = LIST_Y + (area - bar_h) * s.top / (s.n - LIST_ROWS);
		pp_chrome_scroll(pp_screen.w - LAY.scroll_right, bar_y, LAY.scroll_w, bar_h);
	}
}

void pp_bsc_draw(void)
{
	char text[128], name[PP_BT_NAME_MAX + 1];
	/* The switch. */
	int sel = s.sel == 0;
	if (sel) pp_chrome_row(0, SWITCH_Y, pp_screen.w, ROW_H);
	pp_text(&pp_font_body, TEXT_X, SWITCH_Y + LAY.row_text_y, "Bluetooth", sel ? ROLE.selected_text : ROLE.text);
	snprintf(text, sizeof text, sel ? "< %s >" : "%s", shown_on() ? T("On") : T("Off"));
	pp_text(&pp_font_body, pp_screen.w - TEXT_X - (int)pp_text_cols(text) * CW, SWITCH_Y + LAY.row_text_y, text, sel ? ROLE.selected_text : ROLE.text_dim);
	int warn;
	const char *line = status_line(&warn);
	if (line[0]) {
		const struct pp_font *f = pp_layout_line_font((int)pp_text_cols(line), pp_screen.w - 2 * TEXT_X);
		pp_text(f, TEXT_X, STATUS_Y, line, warn ? ROLE.warning : ROLE.text);
	}
	pp_fill(TEXT_X, LIST_Y - 5, pp_screen.w - 2 * TEXT_X, 1, ROLE.line);
	draw_list();
	if (s.forget_ask) { /* the question dialog (layout.h), as Wi-Fi's */
		const struct pp_rect *d = &LAY.dialog;
		pp_marquee_hide();
		size_t nb = pp_bt_name_text(&s.forget_name, name, sizeof name);
		pp_chrome_dialog(d->x, d->y, d->w, d->h);
		snprintf(text, sizeof text, T("Forget %.*s?"), (int)nb, name);
		int cols = (int)pp_utf8_cols(text, strlen(text));
		if (cols > FORGET_COLS) cols = FORGET_COLS;
		pp_text_fit(&pp_font_title, d->x + (d->w - cols * pp_font_title.w) / 2, d->y + LAY.dialog_row_y[0], FORGET_COLS, text,
		            strlen(text), ROLE.text);
		const char *what = pp_tr(FORGET_WHAT), *yes_no = pp_tr(YES_NO);
		const int what_cols = (int)pp_text_cols(what), yn_cols = (int)pp_text_cols(yes_no);
		const struct pp_font *lf = pp_layout_line_font(what_cols, d->w - 32);
		pp_text(lf, d->x + (d->w - what_cols * lf->w) / 2, d->y + LAY.dialog_row_y[1], what, ROLE.text_dim);
		pp_hints_draw(&pp_font_body, d->x + (d->w - yn_cols * CW) / 2, d->y + LAY.dialog_row_y[2], yn_cols, yes_no,
		              ROLE.hint_key, ROLE.text_dim);
	}
}

int pp_bsc_nav(long long *v)
{
	v[0] = s.sel;
	v[1] = s.pend;
	v[2] = s.forget_ask;
	return 3;
}
