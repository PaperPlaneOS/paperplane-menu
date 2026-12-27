/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: Settings > Apps > Scraper (scraper_screen.h).
 *
 * Its wording. Rows: "Account" (the name), "Systems" ("All", "N selected"), "Box art", "Screenshot",
 * "Label", "Video", "Rating", "Synopsis" ("On", "Off"), "Overwrite" ("Off", "On"), "Region" ("Auto", "USA", "Europe",
 * "Japan", "World"), "Start" or "Resume". Hints: "Requests today: N / N", "About 3 MB a game", "Data: ScreenScraper.fr".
 * Signed out, and from Account: the sign-in form (signin_form.h) under the title "ScreenScraper". Progress: "N / N", "Found: N",
 * "Not found: N", "Failed: N", "Done", the question "Stop scraping?". The states and errors: "Waiting for Wi-Fi",
 * "Daily limit reached", "ScreenScraper is busy", "ScreenScraper is down", "Paused (low battery)", "Not enough space",
 * "Sign in first", "Wrong username or password", "No connection", "Clock not set", "Scraper unavailable",
 * "Update PaperPlane", "Card not ready". Footers: "A Open    B Back", "A Open    X Sign out    B Back",
 * "Left/Right Change    B Back", "A Start    B Back", "A Select    X All    B Back", "X Stop    B Back", "B Back";
 * the question's "A Yes     B No". */
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "chrome.h"
#include "draw.h"
#include "hints.h"
#include "listing.h"
#include "lang.h"
#include "layout.h"
#include "scraper.h"
#include "scraper_screen.h"
#include "signin_form.h"
#include "systems.h"
#include "theme.h"
#include "ui.h"
#include "ui_colours.h"
#include "wifi.h"
#include "worker.h"

#define LAY       pp_layout
#define TEXT_X    (LAY.margin)
#define CW        (LAY.cw)
#define ROW_H     (LAY.row_h)
#define FOOT_Y    (LAY.bottom)
#define LIST_Y    (LAY.list.y)
/* The main page's rows: from the list's top to the hint line above the footer. */
#define HINT_Y    (LAY.set.hint_y)
#define MAIN_ROWS ((HINT_Y - 4 - LIST_Y) / ROW_H)
#define HINT_COLS 3 /* the info icon (two columns) and a column's gap, as Settings' */
#define LIST_ROWS (LAY.rows)
#define ASK_COLS  ((LAY.dialog.w - 32) / pp_font_title.w < 30 ? (LAY.dialog.w - 32) / pp_font_title.w : 30)
#define YES_NO    N_("A Yes     B No")
#define PROGRESS_LINES 7 /* the system and the count, the bar, the game, found, not found, failed, the state */
#define USER_MAX  64
#define PASS_MAX  64
#define NAME_COLS 13 /* the account's name beside Account: room for this much of it */

enum row { R_ACCOUNT, R_SYSTEMS, R_BOX, R_SHOT, R_LABEL, R_VIDEO, R_RATING, R_SYNOPSIS, R_OVERWRITE, R_REGION, R_START, R_COUNT };
static const char *const g_labels[R_COUNT] = { N_("Account"), N_("Systems"), N_("Box art"), N_("Screenshot"), N_("Label"),
                                               N_("Video"), N_("Rating"), N_("Synopsis"), N_("Overwrite"), N_("Region"),
                                               N_("Start") };
static const char *const g_regions[SCR_R_COUNT] = { N_("Auto"), N_("USA"), N_("Europe"), N_("Japan"), N_("World") };
static const char *const g_footers[] = { N_("A Open    B Back"), N_("A Open    X Sign out    B Back"),
                                         N_("Left/Right Change    B Back"), N_("A Start    B Back"),
                                         N_("A Select    X All    B Back"), N_("X Stop    B Back"), N_("B Back"),
                                         N_("A Open    Left/Right Change    B Back"), N_("A Select    B Back") };
/* What a run's state or a sign-in's result says (pp_scr_state reason, sign-in results), in English. */
static const struct { const char *word, *text; } g_says[] = {
	{ "wifi", N_("Waiting for Wi-Fi") }, { "noconn", N_("No connection") }, { "clock", N_("Clock not set") },
	{ "busy", N_("ScreenScraper is busy") }, { "down", N_("ScreenScraper is down") }, { "daily", N_("Daily limit reached") },
	{ "battery", N_("Paused (low battery)") }, { "full", N_("Not enough space") }, { "unavailable", N_("Scraper unavailable") },
	{ "nokey", N_("Scraper unavailable") }, { "update", N_("Update PaperPlane") }, { "login", N_("Wrong username or password") },
	{ "wrong", N_("Wrong username or password") }, { "noaccount", N_("Sign in first") }, { "failed", N_("Card not ready") },
};

enum page { PG_MAIN, PG_SYSTEMS, PG_SIGN_IN, PG_PROGRESS, PG_REGION };

static struct {
	int open, page;
	int sel, top;          /* the main page's row */
	int ssel, stop_;       /* the systems page's, the regions' */
	struct pp_scr_settings set;
	int set_changed;
	char user[USER_MAX + 2];
	int signed_in;
	long long today, max;  /* the account's requests today and its limit: -1 when not known */
	struct pp_signin_form form; /* PG_SIGN_IN */
	const char *msg;       /* for the main page (English), in the hint line until the next key: an error, or why the last run
	                          stopped */
	struct pp_scr_state st;
	int job_left;
	uint64_t next_poll;
	int ask;
	int nsys;
	const struct pp_system *sys[PP_MAX_SYSTEMS];
} c;

static const char *say(const char *word)
{
	for (size_t i = 0; i < sizeof g_says / sizeof g_says[0]; i++)
		if (!strcmp(g_says[i].word, word)) return g_says[i].text;
	return NULL;
}

static int run_live(void) { return c.st.run == SCR_RUN_PREPARING || c.st.run == SCR_RUN_RUNNING || c.st.run == SCR_RUN_WAITING; }

/* The widest value a main row shows, in columns, its arrows included where Left/Right change it (a name is cut to fit:
 * NAME_COLS of it at least). */
static int value_cols(int r)
{
	char n[64];
	int w = 0;
	switch (r) {
	case R_ACCOUNT: return NAME_COLS;
	case R_SYSTEMS:
		snprintf(n, sizeof n, TN("%d selected", "%d selected", 99), 99);
		w = (int)pp_text_cols(n);
		return (int)pp_text_cols(T("All")) > w ? (int)pp_text_cols(T("All")) : w;
	case R_REGION:
		for (int k = 0; k < SCR_R_COUNT; k++)
			if ((int)pp_text_cols(pp_tr(g_regions[k])) + 4 > w) w = (int)pp_text_cols(pp_tr(g_regions[k])) + 4;
		return w;
	case R_START: return 0;
	default:
		w = (int)pp_text_cols(T("On"));
		return 4 + ((int)pp_text_cols(T("Off")) > w ? (int)pp_text_cols(T("Off")) : w);
	}
}

static int label_cols(int r)
{
	int w = (int)pp_text_cols(pp_tr(g_labels[r]));
	if (r == R_START && (int)pp_text_cols(T("Resume")) > w) w = (int)pp_text_cols(T("Resume"));
	return w;
}

int pp_ssc_layout_check(char *why, size_t whylen)
{
	const int cols = (pp_screen.w - 2 * TEXT_X - LAY.scroll_room) / CW;
	PP_LAYOUT_RULE(MAIN_ROWS >= 4, "Scraper: no room for its rows");
	for (int r = 0; r < R_COUNT; r++)
		PP_LAYOUT_RULE(label_cols(r) + (value_cols(r) ? 2 + value_cols(r) : 0) <= cols, "Scraper: a row does not fit");
	/* the systems' rows: a name of 16 columns or more beside the widest switch */
	PP_LAYOUT_RULE(LIST_ROWS >= 3 && 16 + 2 + value_cols(R_BOX) <= cols, "Scraper: Systems does not fit");
	PP_LAYOUT_RULE(LIST_Y + PROGRESS_LINES * ROW_H <= FOOT_Y, "Scraper: its progress reaches the footer");
	char line[96];
	snprintf(line, sizeof line, T("Requests today: %lld / %lld"), 99999LL, 99999LL);
	const int hint_cols = (pp_screen.w - 2 * TEXT_X) / CW - HINT_COLS;
	PP_LAYOUT_RULE(pp_layout_cols_fit(line, hint_cols) && pp_layout_cols_fit(T("About 3 MB a game"), hint_cols) &&
	               pp_layout_cols_fit(T("Data: ScreenScraper.fr"), hint_cols), "Scraper: a hint does not fit");
	for (size_t i = 0; i < sizeof g_says / sizeof g_says[0]; i++)
		PP_LAYOUT_RULE(pp_layout_line_fits(pp_tr(g_says[i].text), (int)pp_text_cols(pp_tr(g_says[i].text)), pp_screen.w - 2 * TEXT_X),
		               "Scraper: a message does not fit");
	const char *counts[] = { T("Found: %d"), T("Not found: %d"), T("Failed: %d") };
	for (size_t i = 0; i < 3; i++) {
		snprintf(line, sizeof line, counts[i], 99999);
		PP_LAYOUT_RULE((int)pp_text_cols(line) <= cols, "Scraper: a count does not fit");
	}
	PP_LAYOUT_RULE((int)strlen("Watara SV") + 2 + (int)strlen("99999 / 99999") <= cols, "Scraper: the count line does not fit");
	PP_LAYOUT_RULE(pp_layout_line_fits(T("Done"), (int)pp_text_cols(T("Done")), pp_screen.w - 2 * TEXT_X),
	               "Scraper: a line does not fit");
	const struct pp_rect *d = &LAY.dialog;
	PP_LAYOUT_RULE(pp_layout_cols_fit(T("Stop scraping?"), ASK_COLS) && (int)pp_text_cols(pp_tr(YES_NO)) * CW + 32 <= d->w,
	               "Scraper: the question does not fit");
	for (size_t i = 0; i < sizeof g_footers / sizeof g_footers[0]; i++)
		PP_LAYOUT_RULE(pp_layout_hints_fit(pp_tr(g_footers[i])), "Scraper: the hints do not fit the footer");
	return pp_sif_layout_check(why, whylen);
}

/* ---- state ---- */

static void read_account(void)
{
	c.signed_in = pp_scr_account_user(c.user, sizeof c.user);
	if (!c.signed_in) c.today = c.max = -1;
}

/* The systems with games, Ports left out (they are never scraped). Single system mode lists one system: the others are looked
 * for here. */
static void read_systems(void)
{
	c.nsys = 0;
	if (!atomic_load(&pp_startup.systems_ready)) return;
	if (pp_ui_focused()) {
		static struct pp_roms roms;
		pp_roms_read(pp_games_root(), NULL, &roms);
		for (int i = 0; i < pp_system_count && c.nsys < PP_MAX_SYSTEMS; i++)
			if (roms.systems & 1u << i && !(pp_systems[i].flags & PP_SYS_F_PORTS)) c.sys[c.nsys++] = &pp_systems[i];
		return;
	}
	for (int i = 0; i < pp_startup.n_systems && c.nsys < PP_MAX_SYSTEMS; i++) {
		const struct pp_system *s = pp_startup.systems[i]->sys;
		if (s && !(s->flags & PP_SYS_F_PORTS)) c.sys[c.nsys++] = s;
	}
}

static int chosen(int i) { return pp_scr_system_chosen(&c.set, c.sys[i]->key); }

static int chosen_count(void)
{
	int n = 0;
	for (int i = 0; i < c.nsys; i++) n += chosen(i);
	return n;
}

static void read_state(void)
{
	pp_scr_read_state(&c.st);
	if (c.st.max > 0) {
		c.today = c.st.today;
		c.max = c.st.max;
	}
}

static void log_shown(void)
{
#ifdef PP_HOST
	/* host tests only (script waitlog): what the screen shows, once per change (never a name) */
	static char last[200];
	char cur[200];
	snprintf(cur, sizeof cur, "page=%d sel=%d form=%d signed_in=%d job=%d run=%d reason=%s done=%d total=%d ask=%d msg=%s",
	         c.page, c.page == PG_SIGN_IN ? c.form.sel : c.sel, c.form.page, c.signed_in, c.job_left, c.st.run, c.st.reason, c.st.done,
	         c.st.total, c.ask, c.msg ? c.msg : c.form.msg ? c.form.msg : "");
	if (strcmp(cur, last)) pp_log_event("scraper_screen_host", "%s", cur);
	snprintf(last, sizeof last, "%s", cur);
#endif
}

static void open_form(void)
{
	pp_sif_open(&c.form, USER_MAX, PASS_MAX, c.signed_in ? c.user : "");
	c.page = PG_SIGN_IN;
}

void pp_ssc_open(uint64_t now)
{
	memset(&c, 0, sizeof c);
	c.open = 1;
	c.today = c.max = -1;
	pp_scr_settings_read(&c.set);
	read_account();
	read_systems();
	read_state();
	c.job_left = pp_scr_job_left();
	c.page = pp_scr_active() ? PG_PROGRESS : PG_MAIN;
	if (c.page == PG_MAIN && !c.signed_in) open_form(); /* nothing else until signed in */
	else if (c.st.run == SCR_RUN_FAILED && c.job_left) c.msg = say(c.st.reason);
	c.next_poll = now + PP_SCR_POLL_MS;
	pp_log_event("scraper_screen", "open");
	log_shown();
}

int pp_ssc_active(void) { return c.open; }

static void save(void)
{
	if (!c.set_changed) return;
	if (pp_scr_settings_write(&c.set) == 0) c.set_changed = 0;
}

void pp_ssc_close(void)
{
	if (!c.open) return;
	save();
	pp_sif_close(&c.form);
	c.open = 0;
	pp_log_event("scraper_screen", "close");
}

int pp_ssc_poll(uint64_t now)
{
	if (!c.open || now < c.next_poll) return 0;
	c.next_poll = now + PP_SCR_POLL_MS;
	struct pp_scr_state was = c.st;
	int page = c.page, form = c.form.page, ask = c.ask;
	const char *msg = c.msg;
	if (c.page == PG_SIGN_IN && c.form.page == SIF_CHECKING) {
		char result[24];
		long long today, max;
		int r = pp_scr_sign_in_done(result, sizeof result, &today, &max);
		if (r != 0) {
			read_account();
			if (r > 0 && (!strcmp(result, "ok") || !strcmp(result, "daily"))) { /* signed in: back to Account */
				c.today = today;
				c.max = max;
				c.msg = !strcmp(result, "ok") ? NULL : say(result);
				pp_sif_close(&c.form);
				c.page = PG_MAIN;
			} else {
				c.form.msg = say(r < 0 ? "failed" : result);
				if (!c.form.msg) c.form.msg = say("failed");
				c.form.page = SIF_FORM;
			}
		}
	}
	read_state();
	if (c.page == PG_PROGRESS && !pp_scr_active() && !run_live()) c.ask = 0;
	c.job_left = !pp_scr_active() && pp_scr_job_left();
	log_shown();
	return memcmp(&was, &c.st, sizeof was) || page != c.page || form != c.form.page || ask != c.ask || msg != c.msg;
}

int pp_ssc_timeout(uint64_t now)
{
	if (!c.open) return -1;
	return c.next_poll <= now ? 0 : (int)(c.next_poll - now);
}

/* ---- keys ---- */

static int move(int *sel, int *top, int rows, int page, enum pp_btn b, int repeating)
{
	if (rows <= 0) return 0;
	switch (b) {
	case B_UP: *sel = *sel > 0 ? *sel - 1 : repeating ? 0 : rows - 1; break;
	case B_DOWN: *sel = *sel < rows - 1 ? *sel + 1 : repeating ? rows - 1 : 0; break;
	case B_L1: *sel = *sel > page ? *sel - page : 0; break;
	case B_R1: *sel = *sel + page < rows ? *sel + page : rows - 1; break;
	default: return 0;
	}
	if (*sel < *top) *top = *sel;
	if (*sel >= *top + page) *top = *sel - page + 1;
	return 1;
}

static int form_key(enum pp_btn b, int repeating)
{
	switch (pp_sif_key(&c.form, b, repeating)) {
	case SIF_BACK:
		if (c.form.page == SIF_CHECKING) break; /* the answer comes within the request's time limit */
		if (!c.signed_in) {
			pp_ssc_close();
			return SSC_CLOSED;
		}
		pp_sif_close(&c.form);
		c.page = PG_MAIN;
		break;
	case SIF_OPEN_WIFI:
		pp_ssc_close();
		return SSC_OPEN_WIFI;
	case SIF_SIGN_IN:
		if (pp_scr_sign_in(c.form.user, c.form.pass)) {
			c.form.msg = say("failed");
			break;
		}
		c.form.page = SIF_CHECKING;
		c.next_poll = 0;
		break;
	default: break;
	}
	return SSC_KEEP;
}

static int start(void)
{
	if (!c.signed_in) {
		c.msg = say("noaccount");
		return SSC_KEEP;
	}
	if (!chosen_count()) return SSC_KEEP;
	if (!pp_wifi_connected()) {
		pp_ssc_close();
		return SSC_OPEN_WIFI;
	}
	c.set_changed = 1;
	save();
	const char *lang = pp_langs[pp_lang_current()].code;
	if (pp_scr_start(lang)) return SSC_KEEP;
	memset(&c.st, 0, sizeof c.st);
	c.st.run = SCR_RUN_PREPARING;
	c.page = PG_PROGRESS;
	c.next_poll = 0;
	return SSC_KEEP;
}

static void toggle_all(void)
{
	int all = chosen_count() == c.nsys;
	c.set.all = 0;
	c.set.systems[0] = 0;
	if (!all) c.set.all = 1;
	c.set_changed = 1;
}

static void toggle_system(int i)
{
	if (i < 0 || i >= c.nsys) return;
	if (c.set.all) { /* every system with games, written out, then this one changed */
		c.set.all = 0;
		c.set.systems[0] = 0;
		for (int k = 0; k < c.nsys; k++) pp_scr_system_set(&c.set, c.sys[k]->key, 1);
	}
	pp_scr_system_set(&c.set, c.sys[i]->key, !chosen(i));
	if (chosen_count() == c.nsys) {
		c.set.all = 1;
		c.set.systems[0] = 0;
	}
	c.set_changed = 1;
}

static int main_key(enum pp_btn b, int repeating)
{
	if (move(&c.sel, &c.top, R_COUNT, MAIN_ROWS, b, repeating)) return SSC_KEEP;
	if (b == B_B || b == B_START) {
		pp_ssc_close();
		return SSC_CLOSED;
	}
	int dir = b == B_LEFT ? -1 : b == B_RIGHT || b == B_A ? 1 : 0;
	switch (c.sel) {
	case R_ACCOUNT:
		if (b == B_A) {
			if (!pp_wifi_connected()) {
				pp_ssc_close();
				return SSC_OPEN_WIFI;
			}
			open_form();
		} else if (b == B_X) { /* back to Settings; still signed in where the card refused */
			pp_scr_sign_out();
			read_account();
			if (c.signed_in) break;
			pp_ssc_close();
			return SSC_CLOSED;
		}
		break;
	case R_SYSTEMS:
		if (b == B_A) {
			read_systems();
			c.page = PG_SYSTEMS;
			c.ssel = c.stop_ = 0;
		}
		break;
	case R_OVERWRITE:
		if (dir) {
			c.set.overwrite = !c.set.overwrite;
			c.set_changed = 1;
		}
		break;
	case R_REGION:
		if (b == B_A) { /* every region, on the one in force */
			c.page = PG_REGION;
			c.ssel = c.set.region;
			c.stop_ = c.ssel < LIST_ROWS ? 0 : c.ssel - LIST_ROWS + 1;
		} else if (dir) {
			c.set.region = (c.set.region + dir + SCR_R_COUNT) % SCR_R_COUNT;
			c.set_changed = 1;
		}
		break;
	case R_START:
		if (b == B_A) return start();
		break;
	default:
		if (dir) {
			int t = c.sel - R_BOX;
			c.set.tick[t] = !c.set.tick[t];
			c.set_changed = 1;
		}
		break;
	}
	return SSC_KEEP;
}

int pp_ssc_key(enum pp_btn b, int repeating, uint64_t now)
{
	(void)now;
	if (!c.open) return SSC_KEEP;
	int r = SSC_KEEP;
	c.msg = NULL;
	switch (c.page) {
	case PG_MAIN: r = main_key(b, repeating); break;
	case PG_SYSTEMS:
		if (move(&c.ssel, &c.stop_, c.nsys, LIST_ROWS, b, repeating)) break;
		if (b == B_A || b == B_LEFT || b == B_RIGHT) toggle_system(c.ssel);
		else if (b == B_X) toggle_all();
		else if (b == B_B || b == B_START) c.page = PG_MAIN;
		break;
	case PG_REGION:
		if (move(&c.ssel, &c.stop_, SCR_R_COUNT, LIST_ROWS, b, repeating)) break;
		if (b == B_A && c.set.region != c.ssel) {
			c.set.region = c.ssel;
			c.set_changed = 1;
		}
		if (b == B_A || b == B_B || b == B_START) c.page = PG_MAIN;
		break;
	case PG_SIGN_IN: r = form_key(b, repeating); break;
	case PG_PROGRESS:
		if (c.ask) {
			if (b == B_A) pp_scr_stop();
			if (b == B_A || b == B_B) c.ask = 0;
			break;
		}
		if (b == B_X && pp_scr_active()) c.ask = 1;
		else if (b == B_B || b == B_START) {
			pp_ssc_close();
			r = SSC_CLOSED;
		}
		break;
	default: break;
	}
	if (c.open) log_shown();
	return r;
}

int pp_ssc_nav(long long *v)
{
	v[0] = c.page;
	v[1] = c.page == PG_SYSTEMS || c.page == PG_REGION ? c.ssel : c.page == PG_SIGN_IN ? c.form.sel : c.sel;
	v[2] = c.ask;
	v[3] = pp_sif_on_keyboard(&c.form) ? pp_kb_nav(&c.form.kb) : 0;
	v[4] = c.form.page;
	return 5;
}

const char *pp_ssc_title(void)
{
	switch (c.page) {
	case PG_SYSTEMS: return T("Systems");
	case PG_REGION: return T("Region");
	case PG_SIGN_IN: return pp_sif_on_keyboard(&c.form) ? c.form.kb.title : "ScreenScraper"; /* a name */
	default: return T("Scraper");
	}
}

const char *pp_ssc_hints(void)
{
	switch (c.page) {
	case PG_MAIN:
		if (c.sel == R_ACCOUNT) return T("A Open    X Sign out    B Back");
		if (c.sel == R_SYSTEMS) return T("A Open    B Back");
		if (c.sel == R_START) return T("A Start    B Back");
		if (c.sel == R_REGION) return T("A Open    Left/Right Change    B Back");
		return T("Left/Right Change    B Back");
	case PG_SYSTEMS: return T("A Select    X All    B Back");
	case PG_REGION: return T("A Select    B Back");
	case PG_SIGN_IN: return c.form.page == SIF_CHECKING ? "" : pp_sif_hints(&c.form);
	case PG_PROGRESS: return c.ask ? "" : pp_scr_active() ? T("X Stop    B Back") : T("B Back");
	default: return T("B Back");
	}
}

/* ---- drawing ---- */

/* A row: the label left, the value right. keep_label: the label whole and a value that does not fit cut (the account's
 * name); otherwise the value whole and the label cut (a system's title). */
static void draw_row(int y, const char *label, const char *value, int sel, int keep_label)
{
	const int room = pp_screen.w - LAY.scroll_room, total = (room - 2 * TEXT_X) / CW;
	if (sel) pp_chrome_row(0, y, room, ROW_H);
	pp_px fg = sel ? ROLE.selected_text : ROLE.text;
	int vcols = value && value[0] ? (int)pp_utf8_cols(value, strlen(value)) : 0;
	if (keep_label && vcols > total - (int)pp_text_cols(label) - 2) vcols = total - (int)pp_text_cols(label) - 2;
	if (vcols < 0) vcols = 0;
	int lcols = total - (vcols ? vcols + 2 : 0);
	if (sel) pp_marquee_text(TEXT_X, y + LAY.row_text_y, lcols, label, strlen(label), fg, ROLE.selected_row);
	else pp_text_fit(&pp_font_body, TEXT_X, y + LAY.row_text_y, lcols, label, strlen(label), fg);
	if (vcols)
		pp_text_fit(&pp_font_body, room - TEXT_X - vcols * CW, y + LAY.row_text_y, vcols, value, strlen(value),
		            sel ? ROLE.selected_text : ROLE.text_dim);
}

static void draw_scroll(int rows, int shown, int top, int y0)
{
	if (rows <= shown) return;
	int area = shown * ROW_H, bar_h = area * shown / rows;
	if (bar_h < LAY.scroll_min) bar_h = LAY.scroll_min;
	int bar_y = y0 + (area - bar_h) * top / (rows - shown);
	pp_chrome_scroll(pp_screen.w - LAY.scroll_right, bar_y, LAY.scroll_w, bar_h);
}

static void main_value(int r, char *out, size_t cap, int sel)
{
	const char *v = NULL;
	char n[64];
	out[0] = 0;
	switch (r) {
	case R_ACCOUNT: v = c.user; break;
	case R_SYSTEMS:
		if (c.set.all || chosen_count() == c.nsys) v = T("All");
		else {
			int k = chosen_count();
			snprintf(n, sizeof n, TN("%d selected", "%d selected", k), k);
			v = n;
		}
		break;
	case R_OVERWRITE: v = c.set.overwrite ? T("On") : T("Off"); break;
	case R_REGION: v = pp_tr(g_regions[c.set.region]); break;
	case R_START: return;
	default: v = c.set.tick[r - R_BOX] ? T("On") : T("Off"); break;
	}
	int arrows = sel && r >= R_BOX && r <= R_REGION;
	snprintf(out, cap, arrows ? "< %s >" : "%s", v);
}

/* The selected row's hint above the footer, as Settings' (the info icon, a column's gap); an error in its place. */
static void draw_hint(const char *text, int warn)
{
	if (!text || !text[0]) return;
	const int cols = (pp_screen.w - 2 * TEXT_X) / CW - HINT_COLS;
	pp_px col = warn ? ROLE.warning : ROLE.text_dim;
	pp_ui_info_icon(TEXT_X, HINT_Y, LAY.lh, col);
	pp_text_fit(&pp_font_body, TEXT_X + HINT_COLS * CW, HINT_Y, cols, text, strlen(text), col);
}

static void draw_main(void)
{
	char v[96];
	int rows = MAIN_ROWS;
	if (c.sel >= c.top + rows) c.top = c.sel - rows + 1;
	if (c.top > c.sel) c.top = c.sel;
	for (int i = 0; i < rows && c.top + i < R_COUNT; i++) {
		int r = c.top + i, sel = r == c.sel;
		main_value(r, v, sizeof v, sel);
		const char *label = r == R_START && c.job_left ? T("Resume") : pp_tr(g_labels[r]);
		draw_row(LIST_Y + i * ROW_H, label, v, sel, 1);
	}
	draw_scroll(R_COUNT, rows, c.top, LIST_Y);
	if (c.msg) {
		draw_hint(pp_tr(c.msg), 1);
		return;
	}
	char hint[96];
	if (c.sel == R_ACCOUNT && c.max > 0 && c.today >= 0)
		snprintf(hint, sizeof hint, T("Requests today: %lld / %lld"), c.today, c.max);
	else if (c.sel == R_VIDEO)
		snprintf(hint, sizeof hint, "%s", T("About 3 MB a game"));
	else
		snprintf(hint, sizeof hint, "%s", T("Data: ScreenScraper.fr"));
	draw_hint(hint, 0);
}

static void draw_systems(void)
{
	if (c.ssel >= c.nsys) c.ssel = c.nsys ? c.nsys - 1 : 0;
	for (int i = 0; i < LIST_ROWS && c.stop_ + i < c.nsys; i++) {
		int k = c.stop_ + i, sel = k == c.ssel;
		char v[48];
		snprintf(v, sizeof v, sel ? "< %s >" : "%s", chosen(k) ? T("On") : T("Off"));
		draw_row(LIST_Y + i * ROW_H, c.sys[k]->title, v, sel, 0);
	}
	draw_scroll(c.nsys, LIST_ROWS, c.stop_, LIST_Y);
}

static void draw_regions(void)
{
	for (int i = 0; i < LIST_ROWS && c.stop_ + i < SCR_R_COUNT; i++)
		draw_row(LIST_Y + i * ROW_H, pp_tr(g_regions[c.stop_ + i]), "", c.stop_ + i == c.ssel, 0);
	draw_scroll(SCR_R_COUNT, LIST_ROWS, c.stop_, LIST_Y);
}

static const char *system_title(const char *folder)
{
	for (int i = 0; i < pp_system_count; i++)
		if (!strcasecmp(pp_systems[i].key, folder)) return pp_system_title(&pp_systems[i]);
	return "";
}

static void draw_progress(void)
{
	const int x = TEXT_X, w = pp_screen.w - 2 * TEXT_X;
	int y = LIST_Y + LAY.row_text_y;
	char line[96];
	const struct pp_scr_state *s = &c.st;
	snprintf(line, sizeof line, "%d / %d", s->done, s->total);
	int ncols = (int)strlen(line);
	pp_text(&pp_font_body, x + w - ncols * CW, y, line, ROLE.text);
	const char *name = s->system[0] ? system_title(s->system) : "";
	pp_text_fit(&pp_font_body, x, y, w / CW - ncols - 2, name, strlen(name), ROLE.text);
	int bar_y = LIST_Y + ROW_H + (ROW_H - LAY.files.bar_h) / 2;
	int fill = s->total > 0 ? (int)((long long)w * (s->done > s->total ? s->total : s->done) / s->total) : 0;
	pp_fill(x, bar_y, w, LAY.files.bar_h, ROLE.line);
	pp_fill(x, bar_y, fill, LAY.files.bar_h, ROLE.accent);
	if (run_live())
		pp_text_fit(&pp_font_body, x, LIST_Y + 2 * ROW_H + LAY.row_text_y, w / CW, s->name, strlen(s->name), ROLE.text_dim);
	const char *fmt[3] = { T("Found: %d"), T("Not found: %d"), T("Failed: %d") };
	const int n[3] = { s->found, s->notfound, s->failed };
	for (int i = 0; i < 3; i++) {
		snprintf(line, sizeof line, fmt[i], n[i]);
		pp_text(&pp_font_body, x, LIST_Y + (3 + i) * ROW_H + LAY.row_text_y, line, i == 2 && n[i] ? ROLE.warning : ROLE.text_dim);
	}
	const char *state = NULL;
	int warn = 1;
	if (s->run == SCR_RUN_DONE) {
		state = T("Done");
		warn = 0;
	} else if (s->reason[0] && (run_live() || s->run == SCR_RUN_FAILED)) {
		const char *t = say(s->reason);
		state = t ? pp_tr(t) : NULL;
	}
	if (state) {
		const struct pp_font *f = pp_layout_line_font((int)pp_text_cols(state), w);
		pp_text(f, x, LIST_Y + 6 * ROW_H + LAY.row_text_y, state, warn ? ROLE.warning : ROLE.charging);
	}
}

static void draw_ask(void)
{
	const struct pp_rect *d = &LAY.dialog;
	const char *title = T("Stop scraping?");
	pp_marquee_hide();
	pp_chrome_dialog(d->x, d->y, d->w, d->h);
	int cols = (int)pp_text_cols(title);
	if (cols > ASK_COLS) cols = ASK_COLS;
	pp_text_fit(&pp_font_title, d->x + (d->w - cols * pp_font_title.w) / 2, d->y + LAY.dialog_row_y[0], ASK_COLS, title, strlen(title),
	            ROLE.text);
	const char *yes_no = pp_tr(YES_NO);
	const int yn_cols = (int)pp_text_cols(yes_no);
	pp_hints_draw(&pp_font_body, d->x + (d->w - yn_cols * CW) / 2, d->y + LAY.dialog_row_y[2], yn_cols, yes_no, ROLE.hint_key,
	              ROLE.text_dim);
}

void pp_ssc_draw(void)
{
	switch (c.page) {
	case PG_MAIN: draw_main(); break;
	case PG_SYSTEMS: draw_systems(); break;
	case PG_REGION: draw_regions(); break;
	case PG_SIGN_IN: pp_sif_draw(&c.form); break;
	case PG_PROGRESS:
		draw_progress();
		if (c.ask) draw_ask();
		break;
	default: break;
	}
}

/* ---- the background ---- */

/* The systems the run changed (its state's changed=), read again when next shown. */
static void renew(const char *changed)
{
	for (const char *p = changed; *p;) {
		size_t k = strcspn(p, ",");
		for (int i = 0; i < pp_startup.roms.n; i++) {
			const char *name = pp_startup.roms.dir[i].name, *key = pp_systems[pp_startup.roms.dir[i].sys].key;
			char rel[PP_FOLDER_NAME + 8];
			if (strlen(key) != k || strncmp(p, key, k)) continue;
			snprintf(rel, sizeof rel, "Roms/%s", name);
			pp_ui_folders_changed(rel, "", &pp_startup.roms);
		}
		p += k + (p[k] == ',');
	}
}

int pp_ssc_background(uint64_t now, int screen_off)
{
	static char shown[24];
	static int renewed_gen, due, was_active;
	static uint64_t renewed_at, next_look;
	int dirty = 0;
	struct pp_scr_state s;
	if (pp_scr_active() && !was_active) { /* a new run: its generations start again */
		renewed_gen = 0;
		due = 0;
		renewed_at = now;
	}
	was_active = pp_scr_active();
	if (pp_scr_reap()) {
		pp_scr_read_state(&s);
		if (s.run == SCR_RUN_DONE && !c.open) {
			pp_ui_banner(T("Scraping done"));
			pp_log_event("scraper", "notice done");
		}
		if (s.gen != renewed_gen) due = 1;
		pp_log_event("scraper", "end run=%d reason=%s done=%d found=%d", s.run, s.reason, s.done, s.found);
		dirty = 1;
		was_active = 0;
		renewed_at = 0; /* the end: its pictures now */
		if (c.open) c.next_poll = 0;
	}
	char count[24] = "";
	int on = !c.open && pp_scr_status(now, count, sizeof count);
	if (!screen_off && strcmp(count, shown)) {
		snprintf(shown, sizeof shown, "%s", on ? count : "");
		dirty = 1;
	}
	/* new pictures: the run's state says which systems, its generation when */
	if (pp_scr_active() && now >= renewed_at + PP_SSC_RENEW_MS && now >= next_look) {
		next_look = now + PP_SCR_BACK_MS;
		pp_scr_read_state(&s);
		if (s.gen != renewed_gen) due = 1;
	}
	if (due && (renewed_at == 0 || now >= renewed_at + PP_SSC_RENEW_MS) && !pp_ui_in_list()) {
		pp_scr_read_state(&s);
		if (s.changed[0]) renew(s.changed);
		renewed_gen = s.gen;
		renewed_at = now;
		due = 0;
		dirty = 1;
	}
	return dirty;
}
