/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: Settings > Apps > RetroAchievements (cheevos_screen.h).
 *
 * Its wording. Logged out: "Username", "Password", "Login"; the keyboard's titles are the first two; then
 * "Checking...". Logged in: "Enable RetroAchievements", "Enable Offline Achievements", "Enable Hardcore Mode" ("On",
 * "Off"), "Logout", and the hint "Logged in as NAME". The errors: "Wrong username or password", "No connection",
 * "Clock not set", "RetroAchievements is busy", "RetroAchievements is down", "Card not ready". The questions:
 * "Enable Offline Achievements?" and "Enable Hardcore Mode?", each with what it means (g_asks). Footers: "A Open    B
 * Back", "A Login    B Back", "Left/Right Change    B Back", "A Logout    B Back"; the questions' "A Yes     B No". */
#include <stdio.h>
#include <string.h>

#include "cheevos.h"
#include "cheevos_screen.h"
#include "chrome.h"
#include "draw.h"
#include "hints.h"
#include "keyboard.h"
#include "lang.h"
#include "layout.h"
#include "preview.h"
#include "theme.h"
#include "ui.h"
#include "ui_colours.h"
#include "wifi.h"

#define LAY       pp_layout
#define TEXT_X    (LAY.margin)
#define CW        (LAY.cw)
#define ROW_H     (LAY.row_h)
#define LIST_Y    (LAY.list.y)
#define HINT_Y    (LAY.set.hint_y)
#define HINT_COLS 3 /* the info icon (two columns) and a column's gap, as Settings' */
#define YES_NO    N_("A Yes     B No")
#define USER_MAX  63
#define PASS_MAX  127
#define ASK_LINES 12

enum { OUT_USER, OUT_PASS, OUT_LOGIN, OUT_COUNT };
enum { IN_ENABLE, IN_OFFLINE, IN_HARDCORE, IN_LOGOUT, IN_COUNT };
static const char *const g_out[OUT_COUNT] = { N_("Username"), N_("Password"), N_("Login") };
static const char *const g_in[IN_COUNT] = { N_("Enable RetroAchievements"), N_("Enable Offline Achievements"),
                                            N_("Enable Hardcore Mode"), N_("Logout") };
static const char *const g_footers[] = { N_("A Open    B Back"), N_("A Login    B Back"), N_("Left/Right Change    B Back"),
                                         N_("A Logout    B Back") };
/* The questions, by the mode they turn on (enum pp_chv_mode). */
static const struct { const char *title, *text; } g_asks[] = {
	[CHV_OFFLINE] = { N_("Enable Offline Achievements?"),
	                  N_("Enables achievements without internet, then uploads them whenever internet is enabled.\n"
	                     "Run a game once with internet to download the achievement set.\n"
	                     "Offline Achievements disables Hardcore Mode.") },
	[CHV_HARDCORE] = { N_("Enable Hardcore Mode?"),
	                   N_("Disables save states, quick resume, and cheats. Can't be used with Offline Achievements.") },
};
/* What a login's result says (cheevos.h pp_chv_login_done), in English. */
static const struct { const char *word, *text; } g_says[] = {
	{ "wrong", N_("Wrong username or password") }, { "noconn", N_("No connection") }, { "clock", N_("Clock not set") },
	{ "busy", N_("RetroAchievements is busy") }, { "down", N_("RetroAchievements is down") }, { "failed", N_("Card not ready") },
};

enum page { PG_MAIN, PG_KB_USER, PG_KB_PASS, PG_CHECKING };

static struct {
	int open, page, sel;
	struct pp_chv_account acc;
	struct pp_kb kb;
	char user[USER_MAX + 1], pass[PASS_MAX + 1];
	const char *msg; /* an error (English), in the hint line until the next key */
	int ask;         /* the mode asked about (enum pp_chv_mode), 0: no question */
	uint64_t next_poll;
} c;

static int logged_in(void) { return c.acc.user[0] != 0; }
static int on_keyboard(void) { return c.page == PG_KB_USER || c.page == PG_KB_PASS; }
static int rows(void) { return logged_in() ? IN_COUNT : OUT_COUNT; }

static const char *say(const char *word)
{
	for (size_t i = 0; i < sizeof g_says / sizeof g_says[0]; i++)
		if (!strcmp(g_says[i].word, word)) return g_says[i].text;
	return N_("Card not ready");
}

/* The wider of the two fields' labels, in columns. */
static int field_cols(void)
{
	const int u = (int)pp_text_cols(pp_tr(g_out[OUT_USER])), p = (int)pp_text_cols(pp_tr(g_out[OUT_PASS]));
	return u > p ? u : p;
}

/* The question's box: its title, its text wrapped, its keys, between the title bar and the footer. */
struct ask_box {
	struct pp_rect r;
	const struct pp_font *title;
	int up; /* the smaller title's height less: what is below it moves up */
	int cols, n; /* the text's columns and lines */
	uint32_t starts[ASK_LINES], lens[ASK_LINES];
};

static void ask_box(int mode, struct ask_box *b)
{
	const char *text = pp_tr(g_asks[mode].text);
	const struct pp_rect *d = &LAY.dialog;
	const int cols = (int)pp_text_cols(pp_tr(g_asks[mode].title)), most = pp_screen.w - 2 * TEXT_X;
	int w = d->w;
	/* a title too long for the screen (Large text): in the body font */
	b->title = cols * pp_font_title.w + 32 <= most ? &pp_font_title : &pp_font_body;
	if (cols * b->title->w + 32 > w) w = cols * b->title->w + 32;
	b->up = pp_font_title.h - b->title->h;
	int h;
	for (;; w = most) { /* as wide as the screen when it would be too tall (Large text) */
		if (w > most) w = most;
		b->cols = (w - 32) / CW;
		b->n = pv_wrap(text, strlen(text), b->cols, b->starts, b->lens, ASK_LINES);
		/* the question dialog's gaps, with this many lines in place of its one */
		h = d->h - b->up + (b->n - 1) * LAY.lh;
		if (w == most || h <= LAY.foot.y - LIST_Y) break;
	}
	b->r = (struct pp_rect){ (pp_screen.w - w) / 2, LIST_Y + (LAY.foot.y - LIST_Y - h) / 2, w, h };
}

int pp_csc_layout_check(char *why, size_t whylen)
{
	const int cols = (pp_screen.w - 2 * TEXT_X) / CW;
	int on = (int)pp_text_cols(T("On")), off = (int)pp_text_cols(T("Off"));
	const int value = 4 + (on > off ? on : off);
	PP_LAYOUT_RULE(LIST_Y + IN_COUNT * ROW_H <= HINT_Y, "RetroAchievements: no room for its rows");
	PP_LAYOUT_RULE(field_cols() + 2 + 17 <= cols, "RetroAchievements: a field does not fit");
	for (int r = 0; r < IN_COUNT; r++)
		PP_LAYOUT_RULE((int)pp_text_cols(pp_tr(g_in[r])) + (r < IN_LOGOUT ? 2 + value : 0) <= cols, "RetroAchievements: a row does not fit");
	for (size_t i = 0; i < sizeof g_says / sizeof g_says[0]; i++)
		PP_LAYOUT_RULE(pp_layout_cols_fit(pp_tr(g_says[i].text), cols - HINT_COLS), "RetroAchievements: a message does not fit");
	for (int m = CHV_OFFLINE; m <= CHV_HARDCORE; m++) {
		struct ask_box b;
		ask_box(m, &b);
		PP_LAYOUT_RULE((int)pp_text_cols(pp_tr(g_asks[m].title)) * b.title->w + 32 <= b.r.w && b.n < ASK_LINES && b.r.y >= LIST_Y &&
		               (int)pp_text_cols(pp_tr(YES_NO)) <= b.cols, "RetroAchievements: a question does not fit");
	}
	for (size_t i = 0; i < sizeof g_footers / sizeof g_footers[0]; i++)
		PP_LAYOUT_RULE(pp_layout_hints_fit(pp_tr(g_footers[i])), "RetroAchievements: the hints do not fit the footer");
	return 0;
}

static void log_shown(void)
{
#ifdef PP_HOST
	/* host tests only (script waitlog): what the screen shows, once per change (never a name or a password) */
	static char last[200];
	char cur[200];
	snprintf(cur, sizeof cur, "page=%d in=%d sel=%d user=%d pass=%d enabled=%d mode=%d ask=%d msg=%s", c.page, logged_in(), c.sel,
	         (int)strlen(c.user), (int)strlen(c.pass), c.acc.enabled, c.acc.mode, c.ask, c.msg ? c.msg : "");
	if (strcmp(cur, last)) pp_log_event("cheevos_screen_host", "%s", cur);
	snprintf(last, sizeof last, "%s", cur);
#endif
}

static void wipe(void)
{
	pp_kb_clear(&c.kb);
	memset(c.pass, 0, sizeof c.pass);
}

void pp_csc_open(uint64_t now)
{
	(void)now;
	memset(&c, 0, sizeof c);
	c.open = 1;
	pp_chv_read(&c.acc);
	pp_log_event("cheevos_screen", "open");
	log_shown();
}

int pp_csc_active(void) { return c.open; }

static int close_as(int how)
{
	wipe();
	if (c.page == PG_CHECKING) pp_chv_login_cancel();
	c.open = 0;
	pp_log_event("cheevos_screen", "close");
	return how;
}

int pp_csc_poll(uint64_t now)
{
	char result[16];
	if (!c.open || c.page != PG_CHECKING || now < c.next_poll) return 0;
	c.next_poll = now + PP_CHV_POLL_MS / 5;
	if (!pp_chv_login_done(result, sizeof result)) return 0;
	c.page = PG_MAIN;
	if (!strcmp(result, "ok") && pp_chv_read(&c.acc)) {
		wipe();
		c.user[0] = 0;
		c.sel = 0;
	} else {
		c.msg = say(result);
	}
	log_shown();
	return 1;
}

int pp_csc_timeout(uint64_t now)
{
	if (!c.open || c.page != PG_CHECKING) return -1;
	return c.next_poll <= now ? 0 : (int)(c.next_poll - now);
}

/* ---- keys ---- */

static void open_keyboard(int password)
{
	pp_kb_open(&c.kb, password ? T("Password") : T("Username"), 1, password ? PASS_MAX : USER_MAX, password);
	pp_kb_set_text(&c.kb, password ? c.pass : c.user);
	c.page = password ? PG_KB_PASS : PG_KB_USER;
}

static void keyboard_key(enum pp_btn b, int repeating)
{
	const int password = c.page == PG_KB_PASS;
	enum pp_kb_result k = pp_kb_key(&c.kb, b, repeating);
	if (k == KB_NONE) return;
	if (k == KB_DONE) {
		if (password) snprintf(c.pass, sizeof c.pass, "%.*s", PASS_MAX, c.kb.text);
		else snprintf(c.user, sizeof c.user, "%.*s", USER_MAX, c.kb.text);
		c.sel++; /* on to the next field, then Login */
	}
	pp_kb_clear(&c.kb);
	c.page = PG_MAIN;
}

static int out_key(enum pp_btn b)
{
	if (b != B_A) return CSC_KEEP;
	if (c.sel != OUT_LOGIN || !c.user[0] || !c.pass[0]) {
		/* before anything is typed, so nothing typed is lost to the Wi-Fi screen */
		if (!c.user[0] && !c.pass[0] && !pp_wifi_connected()) return close_as(CSC_OPEN_WIFI);
		if (c.sel == OUT_LOGIN) c.sel = c.user[0] ? OUT_PASS : OUT_USER;
		open_keyboard(c.sel == OUT_PASS);
		return CSC_KEEP;
	}
	if (pp_chv_login(c.user, c.pass)) {
		c.msg = say("failed");
		return CSC_KEEP;
	}
	c.page = PG_CHECKING;
	c.next_poll = 0;
	return CSC_KEEP;
}

/* a saved and shown; an error where the card did not take it. */
static void set(const struct pp_chv_account *a)
{
	if (pp_chv_write(a)) c.msg = say("failed");
	else c.acc = *a;
}

static void in_key(enum pp_btn b)
{
	struct pp_chv_account a = c.acc;
	if (c.sel == IN_LOGOUT) {
		if (b != B_A) return;
		pp_chv_logout();
		memset(&c.acc, 0, sizeof c.acc);
		c.sel = 0;
		return;
	}
	if (b != B_A && b != B_LEFT && b != B_RIGHT) return;
	if (c.sel == IN_ENABLE) {
		a.enabled = !a.enabled;
	} else {
		const int mode = c.sel == IN_HARDCORE ? CHV_HARDCORE : CHV_OFFLINE;
		if (a.mode != mode) {
			c.ask = mode;
			return;
		}
		a.mode = CHV_PLAIN;
	}
	set(&a);
}

int pp_csc_key(enum pp_btn b, int repeating, uint64_t now)
{
	(void)now;
	int r = CSC_KEEP;
	if (!c.open) return r;
	c.msg = NULL;
	if (on_keyboard()) {
		keyboard_key(b, repeating);
	} else if (c.ask) {
		if (b == B_A) {
			struct pp_chv_account a = c.acc;
			a.mode = c.ask;
			set(&a);
		}
		if (b == B_A || b == B_B) c.ask = 0;
	} else if (b == B_B || b == B_START) {
		return close_as(CSC_CLOSED);
	} else if (c.page == PG_CHECKING) {
		return r;
	} else if (b == B_UP) {
		c.sel = c.sel > 0 ? c.sel - 1 : repeating ? 0 : rows() - 1;
	} else if (b == B_DOWN) {
		c.sel = c.sel < rows() - 1 ? c.sel + 1 : repeating ? c.sel : 0;
	} else if (logged_in()) {
		if (!repeating) in_key(b); /* each change is written to the card */
	} else {
		r = out_key(b);
	}
	if (c.open) log_shown();
	return r;
}

int pp_csc_nav(long long *v)
{
	v[0] = c.page;
	v[1] = c.sel;
	v[2] = c.ask;
	v[3] = on_keyboard() ? pp_kb_nav(&c.kb) : 0;
	v[4] = c.acc.enabled * 4 + c.acc.mode;
	return 5;
}

const char *pp_csc_title(void) { return on_keyboard() ? c.kb.title : "RetroAchievements"; }

const char *pp_csc_hints(void)
{
	if (on_keyboard()) return pp_kb_hints(&c.kb);
	if (c.ask) return "";
	if (c.page == PG_CHECKING) return T("B Back");
	if (!logged_in()) return c.sel == OUT_LOGIN ? T("A Login    B Back") : T("A Open    B Back");
	return c.sel == IN_LOGOUT ? T("A Logout    B Back") : T("Left/Right Change    B Back");
}

/* ---- drawing ---- */

/* A row: the label left, whole; the value right, cut to what the label leaves. */
static void draw_row(int i, const char *label, const char *value)
{
	const int y = LIST_Y + i * ROW_H, sel = i == c.sel, total = (pp_screen.w - 2 * TEXT_X) / CW;
	if (sel) pp_chrome_row(0, y, pp_screen.w, ROW_H);
	pp_text(&pp_font_body, TEXT_X, y + LAY.row_text_y, label, sel ? ROLE.selected_text : ROLE.text);
	const int room = total - (int)pp_text_cols(label) - 2;
	int vcols = (int)pp_text_cols(value);
	if (vcols > room) vcols = room;
	if (vcols > 0)
		pp_text_fit(&pp_font_body, pp_screen.w - TEXT_X - vcols * CW, y + LAY.row_text_y, vcols, value, strlen(value),
		            sel ? ROLE.selected_text : ROLE.text_dim);
}

static void draw_ask(void)
{
	struct ask_box b;
	const char *title = pp_tr(g_asks[c.ask].title), *text = pp_tr(g_asks[c.ask].text), *keys = pp_tr(YES_NO);
	ask_box(c.ask, &b);
	pp_marquee_hide();
	pp_chrome_dialog(b.r.x, b.r.y, b.r.w, b.r.h);
	pp_text(b.title, b.r.x + (b.r.w - (int)pp_text_cols(title) * b.title->w) / 2, b.r.y + LAY.dialog_row_y[0], title, ROLE.text);
	for (int i = 0; i < b.n; i++)
		pp_text_fit(&pp_font_body, b.r.x + (b.r.w - b.cols * CW) / 2, b.r.y + LAY.dialog_row_y[1] - b.up + i * LAY.lh, b.cols, text + b.starts[i],
		            b.lens[i], ROLE.text_dim);
	const int kcols = (int)pp_text_cols(keys);
	pp_hints_draw(&pp_font_body, b.r.x + (b.r.w - kcols * CW) / 2, b.r.y + LAY.dialog_row_y[2] - b.up + (b.n - 1) * LAY.lh, kcols, keys,
	              ROLE.hint_key, ROLE.text_dim);
}

/* A field: its label, then a box with its text, both boxes from the same column. */
static void draw_field(int i, const char *value)
{
	const int y = LIST_Y + i * ROW_H, sel = i == c.sel, gap = ROW_H / 12 + 1;
	const pp_px edge = sel ? ROLE.selected_text : ROLE.line;
	draw_row(i, pp_tr(g_out[i]), "");
	const int x = TEXT_X + (field_cols() + 2) * CW, w = pp_screen.w - TEXT_X - x, h = ROW_H - 2 * gap;
	pp_fill(x, y + gap, w, 1, edge);
	pp_fill(x, y + gap + h - 1, w, 1, edge);
	pp_fill(x, y + gap, 1, h, edge);
	pp_fill(x + w - 1, y + gap, 1, h, edge);
	pp_text_fit(&pp_font_body, x + CW / 2, y + LAY.row_text_y, w / CW - 1, value, strlen(value), sel ? ROLE.selected_text : ROLE.text);
}

static void draw_out(void)
{
	char stars[17];
	size_t n = strlen(c.pass);
	if (n > sizeof stars - 1) n = sizeof stars - 1;
	memset(stars, '*', n);
	stars[n] = 0;
	draw_field(OUT_USER, c.user);
	draw_field(OUT_PASS, stars);
	draw_row(OUT_LOGIN, pp_tr(g_out[OUT_LOGIN]), "");
}

static void draw_in(void)
{
	const int on[IN_LOGOUT] = { c.acc.enabled, c.acc.mode == CHV_OFFLINE, c.acc.mode == CHV_HARDCORE };
	for (int i = 0; i < IN_COUNT; i++) {
		char v[48] = "";
		if (i < IN_LOGOUT) snprintf(v, sizeof v, i == c.sel ? "< %s >" : "%s", on[i] ? T("On") : T("Off"));
		draw_row(i, pp_tr(g_in[i]), v);
	}
}

void pp_csc_draw(void)
{
	if (on_keyboard()) {
		pp_kb_draw(&c.kb);
		return;
	}
	if (c.page == PG_CHECKING) {
		const char *s = T("Checking...");
		const struct pp_font *f = pp_layout_line_font((int)pp_text_cols(s), pp_screen.w - 2 * TEXT_X);
		pp_text(f, (pp_screen.w - (int)pp_text_cols(s) * f->w) / 2, LAY.msg_y, s, ROLE.text);
		return;
	}
	if (logged_in()) draw_in();
	else draw_out();
	char hint[128] = "";
	if (c.msg) snprintf(hint, sizeof hint, "%s", pp_tr(c.msg));
	else if (logged_in()) snprintf(hint, sizeof hint, T("Logged in as %s"), c.acc.user);
	if (hint[0]) {
		const pp_px col = c.msg ? ROLE.warning : ROLE.text_dim;
		pp_ui_info_icon(TEXT_X, HINT_Y, LAY.lh, col);
		pp_text_fit(&pp_font_body, TEXT_X + HINT_COLS * CW, HINT_Y, (pp_screen.w - 2 * TEXT_X) / CW - HINT_COLS, hint, strlen(hint), col);
	}
	if (c.ask) draw_ask();
}
