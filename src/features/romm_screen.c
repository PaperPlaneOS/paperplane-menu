/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: Settings > Apps > RomM (romm_screen.h). */
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "chrome.h"
#include "draw.h"
#include "files_screen.h"
#include "folders.h"
#include "hints.h"
#include "keyboard.h"
#include "lang.h"
#include "layout.h"
#include "romm.h"
#include "romm_screen.h"
#include "signin_form.h"
#include "theme.h"
#include "ui.h"
#include "ui_colours.h"
#include "wifi.h"
#include "worker.h"

#define LAY       pp_layout
#define TEXT_X    (LAY.margin)
#define CW        (LAY.cw)
#define ROW_H     (LAY.row_h)
#define LIST_Y    (LAY.list.y)
#define HINT_Y    (LAY.set.hint_y)
#define HINT_COLS 3 /* the info icon (two columns) and a column's gap, as Settings' */
#define LIST_ROWS (LAY.rows)
#define ASK_COLS  ((LAY.dialog.w - 32) / pp_font_title.w < 30 ? (LAY.dialog.w - 32) / pp_font_title.w : 30)
#define YES_NO    N_("A Yes     B No")
#define PROGRESS_LINES 6 /* the system and the count, the name, the bar, its bytes, failed, the state */
#define ADDRESS_MAX PP_SIF_USER_MAX
#define CODE_MAX  32
#define SEARCH_MAX 40

enum row { R_SERVER, R_GAMES, R_BIOS, R_DOWNLOADS, R_BOXART, R_COUNT };
static const char *const g_labels[R_COUNT] = { N_("Server"), N_("Games"), N_("BIOS files"), N_("Downloads"), N_("Box art") };
static const char *const g_fields[2] = { N_("Address"), N_("Pairing code") };
static const char *const g_have[] = { NULL, N_("On card"), N_("Not supported"), N_("Queued"), N_("Different") }; /* enum pp_romm_have */
static const char *const g_footers[] = { N_("A Open    X Sign out    B Back"), N_("A Open    B Back"), N_("Left/Right Change    B Back"),
                                         N_("A Download    X Search    B Back"), N_("A Cancel    X Search    B Back"), N_("X Search    B Back"),
                                         N_("A Download    X All    B Back"), N_("A Cancel    X All    B Back"), N_("X All    B Back"),
                                         N_("X Stop    B Back"), N_("A Resume    X Stop    B Back"), N_("B Back") };
/* What a list, a sign-in or a run ended with or waits for (pp_romm.c g_words and sign_in), in English. */
static const struct { const char *word, *text; } g_says[] = {
	{ "noconn", N_("No connection") }, { "wifi", N_("Waiting for Wi-Fi") }, { "clock", N_("Clock not set") },
	{ "cert", N_("Certificate not trusted") }, { "login", N_("Sign in again") }, { "denied", N_("No access in RomM") },
	{ "down", N_("RomM is not responding") }, { "gone", N_("No RomM server found") }, { "notromm", N_("No RomM server found") },
	{ "full", N_("Not enough space") }, { "address", N_("Address not valid") }, { "insecure", N_("Only https:// outside your network") },
	{ "wrong", N_("Wrong or expired code") }, { "battery", N_("Paused (low battery)") }, { "failed", N_("Card not ready") },
};

enum page { PG_MAIN, PG_SIGN_IN, PG_SYSTEMS, PG_GAMES, PG_SEARCH, PG_BIOS, PG_PROGRESS };

static struct {
	int open, page;
	int sel;              /* the main page's row */
	int lsel, ltop;       /* the list's on show */
	int ssel, stop_;      /* the systems' while a system's games show */
	char server[300];
	int signed_in, boxart;
	struct pp_signin_form form;
	const char *msg;      /* English, in the hint line until the next key */
	struct pp_romm_list systems, list; /* list: the games or the BIOS files */
	int *shown, nshown;   /* the rows of list that the search leaves */
	char search[SEARCH_MAX + 1];
	struct pp_kb kb;
	struct pp_romm_state st;
	int left;             /* downloads in the queue */
	int ask;
	uint64_t next_poll;
} c;

static const char *say(const char *word)
{
	for (size_t i = 0; i < sizeof g_says / sizeof g_says[0]; i++)
		if (!strcmp(g_says[i].word, word)) return g_says[i].text;
	return NULL;
}

static int run_live(void) { return pp_romm_active(); }

int pp_rsc_layout_check(char *why, size_t whylen)
{
	const int cols = (pp_screen.w - 2 * TEXT_X - LAY.scroll_room) / CW, w = pp_screen.w - 2 * TEXT_X;
	char line[96];
	for (int r = 0; r < R_COUNT; r++) {
		snprintf(line, sizeof line, r == R_BOXART ? "< %s >" : "%s", r == R_BOXART ? T("Off") : "9999");
		PP_LAYOUT_RULE((int)pp_text_cols(pp_tr(g_labels[r])) + 2 + (r == R_SERVER ? 13 : (int)pp_text_cols(line)) <= cols, "RomM: a row does not fit");
	}
	PP_LAYOUT_RULE(LIST_Y + R_COUNT * ROW_H <= HINT_Y && LIST_ROWS >= 3, "RomM: no room for its rows");
	for (size_t i = 1; i < sizeof g_have / sizeof g_have[0]; i++) /* beside a name of 12 columns or more */
		PP_LAYOUT_RULE(12 + 2 + (int)pp_text_cols(pp_tr(g_have[i])) <= cols, "RomM: a list's row does not fit");
	PP_LAYOUT_RULE(LIST_Y + PROGRESS_LINES * ROW_H <= LAY.bottom, "RomM: the downloads reach the footer");
	for (size_t i = 0; i < sizeof g_says / sizeof g_says[0]; i++)
		PP_LAYOUT_RULE(pp_layout_line_fits(pp_tr(g_says[i].text), (int)pp_text_cols(pp_tr(g_says[i].text)), w), "RomM: a message does not fit");
	const char *lines[] = { T("Loading..."), T("Nothing found"), T("No downloads"), T("Done") };
	for (size_t i = 0; i < sizeof lines / sizeof lines[0]; i++)
		PP_LAYOUT_RULE(pp_layout_line_fits(lines[i], (int)pp_text_cols(lines[i]), w), "RomM: a line does not fit");
	PP_LAYOUT_RULE(pp_layout_cols_fit(T("Stop downloads?"), ASK_COLS), "RomM: the question does not fit");
	for (size_t i = 0; i < sizeof g_footers / sizeof g_footers[0]; i++)
		PP_LAYOUT_RULE(pp_layout_hints_fit(pp_tr(g_footers[i])), "RomM: the hints do not fit the footer");
	return pp_sif_labels_check(g_fields[0], g_fields[1], why, whylen);
}

/* ---- state ---- */

static void log_shown(void)
{
#ifdef PP_HOST
	/* host tests only (script waitlog): what the screen shows, once per change (never a name) */
	static char last[240];
	char cur[240];
	const struct pp_romm_list *l = c.page == PG_SYSTEMS ? &c.systems : &c.list;
	snprintf(cur, sizeof cur, "page=%d sel=%d form=%d signed_in=%d list=%s rows=%d left=%d run=%d reason=%s done=%d total=%d failed=%d ask=%d msg=%s",
	         c.page, c.page == PG_SIGN_IN ? c.form.sel : c.page == PG_MAIN ? c.sel : c.lsel, c.form.page, c.signed_in, l->result,
	         c.page == PG_SYSTEMS ? l->n : c.nshown, c.left, c.st.run, c.st.reason, c.st.done, c.st.total, c.st.failed, c.ask,
	         c.msg ? c.msg : c.form.msg ? c.form.msg : "");
	if (strcmp(cur, last)) pp_log_event("romm_screen_host", "%s", cur);
	snprintf(last, sizeof last, "%s", cur);
#endif
}

static void open_form(void)
{
	pp_sif_open(&c.form, ADDRESS_MAX, CODE_MAX, c.server);
	c.form.labels[0] = g_fields[0];
	c.form.labels[1] = g_fields[1];
	if (c.server[0]) c.form.sel = 1;
	c.page = PG_SIGN_IN;
}

static void read_state(void)
{
	pp_romm_read_state(&c.st);
	c.left = pp_romm_queue_count();
}

void pp_rsc_open(uint64_t now)
{
	memset(&c, 0, sizeof c);
	c.open = 1;
	c.signed_in = pp_romm_server(c.server, sizeof c.server);
	c.boxart = pp_romm_boxart();
	read_state();
	if (!c.signed_in) open_form();
	c.next_poll = now + PP_ROMM_POLL_MS;
	pp_log_event("romm_screen", "open");
	log_shown();
}

int pp_rsc_active(void) { return c.open; }

static void lists_end(void)
{
	pp_romm_list_end(&c.systems);
	pp_romm_list_end(&c.list);
	free(c.shown);
	c.shown = NULL;
	c.nshown = 0;
}

void pp_rsc_close(void)
{
	if (!c.open) return;
	lists_end();
	pp_sif_close(&c.form);
	pp_kb_clear(&c.kb);
	c.open = 0;
	pp_log_event("romm_screen", "close");
}

/* s has part, letters in any case (ASCII's). */
static int has_part(const char *s, const char *part)
{
	for (; *s; s++) {
		size_t i = 0;
		while (part[i] && (s[i] | (s[i] >= 'A' && s[i] <= 'Z' ? 32 : 0)) == (part[i] | (part[i] >= 'A' && part[i] <= 'Z' ? 32 : 0))) i++;
		if (!part[i]) return 1;
	}
	return !part[0];
}

static void search_apply(void)
{
	int *more = realloc(c.shown, sizeof *more * (size_t)(c.list.n + 1));
	c.nshown = 0;
	if (!more) return;
	c.shown = more;
	for (int i = 0; i < c.list.n; i++)
		if (has_part(c.list.row[i].title, c.search) || has_part(c.list.row[i].file, c.search)) c.shown[c.nshown++] = i;
	if (c.lsel >= c.nshown) c.lsel = c.nshown ? c.nshown - 1 : 0;
	if (c.ltop > c.lsel) c.ltop = c.lsel;
}

static struct pp_romm_row *selected(void)
{
	return (c.page == PG_GAMES || c.page == PG_BIOS) && c.lsel < c.nshown ? &c.list.row[c.shown[c.lsel]] : NULL;
}

int pp_rsc_poll(uint64_t now)
{
	if (!c.open || now < c.next_poll) return 0;
	const int loading = !strcmp((c.page == PG_SYSTEMS ? &c.systems : &c.list)->result, "loading");
	c.next_poll = now + (loading ? PP_ROMM_POLL_MS / 4 : PP_ROMM_POLL_MS);
	int dirty = 0;
	if (c.page == PG_SIGN_IN && c.form.page == SIF_CHECKING) {
		char result[24];
		const int r = pp_romm_sign_in_done(result, sizeof result);
		if (r > 0 && !strcmp(result, "ok")) {
			c.signed_in = pp_romm_server(c.server, sizeof c.server);
			pp_sif_close(&c.form);
			c.page = PG_MAIN;
			c.sel = R_GAMES;
		} else if (r) {
			c.form.msg = say(r < 0 ? "failed" : result);
			if (!c.form.msg) c.form.msg = say("failed");
			c.form.page = SIF_FORM;
		}
		dirty |= r != 0;
	}
	if (c.page == PG_SYSTEMS) dirty |= pp_romm_list_poll(&c.systems);
	if ((c.page == PG_GAMES || c.page == PG_SEARCH || c.page == PG_BIOS) && pp_romm_list_poll(&c.list)) {
		search_apply();
		dirty = 1;
	}
	if (c.page == PG_GAMES || c.page == PG_BIOS)
		for (int i = c.ltop; i < c.nshown && i < c.ltop + LIST_ROWS; i++) dirty |= pp_romm_row_follow(c.list.kind, &c.list.row[c.shown[i]]);
	const struct pp_romm_state was = c.st;
	const int left = c.left;
	read_state();
	if (c.ask && !run_live() && !c.left) c.ask = 0;
	log_shown();
	return dirty || left != c.left || memcmp(&was, &c.st, sizeof was);
}

int pp_rsc_timeout(uint64_t now)
{
	if (!c.open) return -1;
	return c.next_poll <= now ? 0 : (int)(c.next_poll - now);
}

/* ---- keys ---- */

static int move(int *sel, int *top, int rows, enum pp_btn b, int repeating)
{
	const int page = LIST_ROWS;
	if (b != B_UP && b != B_DOWN && b != B_L1 && b != B_R1) return 0;
	if (rows <= 0) return 1;
	if (b == B_UP) *sel = *sel > 0 ? *sel - 1 : repeating ? 0 : rows - 1;
	if (b == B_DOWN) *sel = *sel < rows - 1 ? *sel + 1 : repeating ? rows - 1 : 0;
	if (b == B_L1) *sel = *sel > page ? *sel - page : 0;
	if (b == B_R1) *sel = *sel + page < rows ? *sel + page : rows - 1;
	if (*sel < *top) *top = *sel;
	if (*sel >= *top + page) *top = *sel - page + 1;
	return 1;
}

static int closed(int why)
{
	pp_rsc_close();
	return why;
}

static void open_list(int page, enum pp_romm_kind kind, const struct pp_romm_row *of)
{
	c.page = page;
	c.lsel = c.ltop = 0;
	c.search[0] = 0;
	c.nshown = 0;
	pp_romm_list_start(page == PG_SYSTEMS ? &c.systems : &c.list, kind, of);
	c.next_poll = 0;
}

static int form_key(enum pp_btn b, int repeating)
{
	switch (pp_sif_key(&c.form, b, repeating)) {
	case SIF_BACK:
		if (c.form.page == SIF_CHECKING) break; /* the answer comes within the request's time limit */
		if (!c.signed_in) return closed(RSC_CLOSED);
		pp_sif_close(&c.form);
		c.page = PG_MAIN;
		break;
	case SIF_OPEN_WIFI: return closed(RSC_OPEN_WIFI);
	case SIF_SIGN_IN:
		if (pp_romm_sign_in(c.form.user, c.form.pass)) {
			c.form.msg = say("failed");
			break;
		}
		c.form.page = SIF_CHECKING;
		c.next_poll = 0;
		break;
	default: break;
	}
	return RSC_KEEP;
}

static int main_key(enum pp_btn b, int repeating)
{
	if (b == B_UP) c.sel = c.sel > 0 ? c.sel - 1 : repeating ? 0 : R_COUNT - 1;
	if (b == B_DOWN) c.sel = c.sel < R_COUNT - 1 ? c.sel + 1 : repeating ? c.sel : 0;
	if (b == B_B || b == B_START) return closed(RSC_CLOSED);
	if (c.sel == R_BOXART && (b == B_LEFT || b == B_RIGHT || b == B_A)) {
		c.boxart = !c.boxart;
		pp_romm_set_boxart(c.boxart);
	}
	if (c.sel == R_SERVER && b == B_X) {
		pp_romm_end(); /* what is queued stays, for the next sign-in */
		pp_romm_sign_out();
		if (!pp_romm_server(c.server, sizeof c.server)) return closed(RSC_CLOSED);
	}
	if (b != B_A) return RSC_KEEP;
	if (c.sel <= R_BIOS && !pp_wifi_connected()) return closed(RSC_OPEN_WIFI);
	if (c.sel == R_SERVER) open_form();
	if (c.sel == R_GAMES) open_list(PG_SYSTEMS, ROMM_SYSTEMS, NULL);
	if (c.sel == R_BIOS) open_list(PG_BIOS, ROMM_BIOS, NULL);
	if (c.sel == R_DOWNLOADS) c.page = PG_PROGRESS;
	return RSC_KEEP;
}

static void start_run(void)
{
	if (!c.left || pp_romm_start()) return;
	c.next_poll = 0;
}

static void queue_row(struct pp_romm_row *r)
{
	if (pp_romm_queue_toggle(c.list.kind, r)) c.msg = say("failed");
	c.left = pp_romm_queue_count();
	start_run();
}

static void list_key(enum pp_btn b, int repeating)
{
	if (move(&c.lsel, &c.ltop, c.nshown, b, repeating)) return;
	struct pp_romm_row *r = selected();
	if (b == B_A && r) queue_row(r);
	if (b == B_X && c.page == PG_GAMES) {
		pp_kb_open(&c.kb, T("Search"), 0, SEARCH_MAX, 0);
		pp_kb_set_text(&c.kb, c.search);
		c.page = PG_SEARCH;
	}
	if (b == B_X && c.page == PG_BIOS)
		for (int i = 0; i < c.list.n; i++)
			if (c.list.row[i].have == ROMM_NEW) queue_row(&c.list.row[i]);
	if (b != B_B && b != B_START) return;
	if (c.search[0]) { /* every game again, on the same one */
		const int at = c.nshown ? c.shown[c.lsel] : 0;
		c.search[0] = 0;
		search_apply();
		c.lsel = at < c.nshown ? at : 0;
		c.ltop = c.lsel < LIST_ROWS ? 0 : c.lsel - LIST_ROWS + 1;
		return;
	}
	pp_romm_list_end(&c.list);
	c.nshown = 0;
	c.page = c.page == PG_GAMES ? PG_SYSTEMS : PG_MAIN;
	c.lsel = c.ssel;
	c.ltop = c.stop_;
}

static int progress_key(enum pp_btn b)
{
	if (c.ask) {
		if (b == B_A) {
			pp_romm_stop();
			c.next_poll = 0;
		}
		if (b == B_A || b == B_B) c.ask = 0;
		return RSC_KEEP;
	}
	if (b == B_X && (run_live() || c.left)) c.ask = 1;
	if (b == B_A && !run_live() && c.left) {
		if (!pp_wifi_connected()) return closed(RSC_OPEN_WIFI);
		start_run();
	}
	if (b == B_B || b == B_START) c.page = PG_MAIN;
	return RSC_KEEP;
}

int pp_rsc_key(enum pp_btn b, int repeating, uint64_t now)
{
	(void)now;
	int r = RSC_KEEP;
	if (!c.open) return r;
	c.msg = NULL;
	switch (c.page) {
	case PG_MAIN: r = main_key(b, repeating); break;
	case PG_SIGN_IN: r = form_key(b, repeating); break;
	case PG_SYSTEMS:
		if (move(&c.lsel, &c.ltop, c.systems.n, b, repeating)) break;
		if (b == B_A && c.lsel < c.systems.n) {
			const struct pp_romm_row of = c.systems.row[c.lsel];
			c.ssel = c.lsel;
			c.stop_ = c.ltop;
			open_list(PG_GAMES, ROMM_GAMES, &of);
		}
		if (b == B_B || b == B_START) {
			lists_end();
			c.ssel = c.stop_ = 0;
			c.page = PG_MAIN;
		}
		break;
	case PG_GAMES: case PG_BIOS: list_key(b, repeating); break;
	case PG_SEARCH: {
		const enum pp_kb_result k = pp_kb_key(&c.kb, b, repeating);
		if (k == KB_NONE) break;
		if (k == KB_DONE) {
			snprintf(c.search, sizeof c.search, "%.*s", SEARCH_MAX, c.kb.text);
			c.lsel = c.ltop = 0;
			search_apply();
		}
		pp_kb_clear(&c.kb);
		c.page = PG_GAMES;
		break;
	}
	case PG_PROGRESS: r = progress_key(b); break;
	default: break;
	}
	if (c.open) log_shown();
	return r;
}

int pp_rsc_nav(long long *v)
{
	v[0] = c.page;
	v[1] = c.page == PG_MAIN ? c.sel : c.page == PG_SIGN_IN ? c.form.sel : c.lsel;
	v[2] = c.ask;
	v[3] = c.page == PG_SEARCH ? pp_kb_nav(&c.kb) : pp_sif_on_keyboard(&c.form) ? pp_kb_nav(&c.form.kb) : 0;
	v[4] = c.form.page;
	return 5;
}

const char *pp_rsc_title(void)
{
	switch (c.page) {
	case PG_SIGN_IN: return pp_sif_on_keyboard(&c.form) ? c.form.kb.title : "RomM"; /* a name */
	case PG_SYSTEMS: return T("Games");
	case PG_GAMES: return c.ssel < c.systems.n ? c.systems.row[c.ssel].title : T("Games");
	case PG_SEARCH: return c.kb.title;
	case PG_BIOS: return T("BIOS files");
	case PG_PROGRESS: return T("Downloads");
	default: return "RomM";
	}
}

const char *pp_rsc_hints(void)
{
	const struct pp_romm_row *r = selected();
	const int can = r && (r->have == ROMM_NEW || r->have == ROMM_OTHER), queued = r && r->have == ROMM_QUEUED;
	switch (c.page) {
	case PG_MAIN: return c.sel == R_SERVER ? T("A Open    X Sign out    B Back") : c.sel == R_BOXART ? T("Left/Right Change    B Back") : T("A Open    B Back");
	case PG_SIGN_IN: return c.form.page == SIF_CHECKING ? "" : pp_sif_hints(&c.form);
	case PG_SYSTEMS: return c.systems.n ? T("A Open    B Back") : T("B Back");
	case PG_GAMES: return can ? T("A Download    X Search    B Back") : queued ? T("A Cancel    X Search    B Back") : T("X Search    B Back");
	case PG_SEARCH: return pp_kb_hints(&c.kb);
	case PG_BIOS: return !c.list.n ? T("B Back") : can ? T("A Download    X All    B Back") : queued ? T("A Cancel    X All    B Back") : T("X All    B Back");
	case PG_PROGRESS: return c.ask ? "" : run_live() ? T("X Stop    B Back") : c.left ? T("A Resume    X Stop    B Back") : T("B Back");
	default: return T("B Back");
	}
}

/* ---- drawing ---- */

/* A row: the label left, the value right, whole; the label is cut, and scrolls when selected. keep_label: the other way
 * round (the server's address). */
static void draw_row(int y, const char *label, const char *value, int sel, int keep_label, pp_px vcol)
{
	const int room = pp_screen.w - LAY.scroll_room, total = (room - 2 * TEXT_X) / CW;
	const pp_px fg = sel ? ROLE.selected_text : ROLE.text;
	int vcols = (int)pp_utf8_cols(value, strlen(value));
	if (sel) pp_chrome_row(0, y, room, ROW_H);
	if (keep_label && vcols > total - (int)pp_text_cols(label) - 2) vcols = total - (int)pp_text_cols(label) - 2;
	const int lcols = total - (vcols ? vcols + 2 : 0);
	if (sel) pp_marquee_text(TEXT_X, y + LAY.row_text_y, lcols, label, strlen(label), fg, ROLE.selected_row);
	else pp_text_fit(&pp_font_body, TEXT_X, y + LAY.row_text_y, lcols, label, strlen(label), fg);
	if (vcols) pp_text_fit(&pp_font_body, room - TEXT_X - vcols * CW, y + LAY.row_text_y, vcols, value, strlen(value), sel ? ROLE.selected_text : vcol);
}

static void draw_scroll(int rows, int top)
{
	if (rows <= LIST_ROWS) return;
	int area = LIST_ROWS * ROW_H, bar_h = area * LIST_ROWS / rows;
	if (bar_h < LAY.scroll_min) bar_h = LAY.scroll_min;
	pp_chrome_scroll(pp_screen.w - LAY.scroll_right, LIST_Y + (int)((long long)(area - bar_h) * top / (rows - LIST_ROWS)), LAY.scroll_w, bar_h);
}

static void draw_message(const char *s, int warn)
{
	const struct pp_font *f = pp_layout_line_font((int)pp_text_cols(s), pp_screen.w - 2 * TEXT_X);
	pp_text(f, (pp_screen.w - (int)pp_text_cols(s) * f->w) / 2, LAY.msg_y, s, warn ? ROLE.warning : ROLE.text_dim);
}

static void draw_main(void)
{
	for (int r = 0; r < R_COUNT; r++) {
		char v[320] = "";
		const int sel = r == c.sel;
		if (r == R_SERVER) snprintf(v, sizeof v, "%s", c.server);
		if (r == R_DOWNLOADS && c.left) snprintf(v, sizeof v, "%d", c.left);
		if (r == R_BOXART) snprintf(v, sizeof v, sel ? "< %s >" : "%s", c.boxart ? T("On") : T("Off"));
		draw_row(LIST_Y + r * ROW_H, pp_tr(g_labels[r]), v, sel, r == R_SERVER, ROLE.text_dim);
	}
	const char *why = c.msg ? c.msg : c.left && c.st.run == ROMM_RUN_FAILED ? say(c.st.reason) : NULL;
	if (!why) return;
	pp_ui_info_icon(TEXT_X, HINT_Y, LAY.lh, ROLE.warning);
	const char *t = pp_tr(why);
	pp_text_fit(&pp_font_body, TEXT_X + HINT_COLS * CW, HINT_Y, (pp_screen.w - 2 * TEXT_X) / CW - HINT_COLS, t, strlen(t), ROLE.warning);
}

/* What a list without rows on show says. 1 when it has rows. */
static int list_has_rows(const struct pp_romm_list *l, int shown)
{
	if (shown) return 1;
	const int loading = !strcmp(l->result, "loading"), ok = !strcmp(l->result, "ok");
	const char *t = loading || ok ? NULL : say(l->result);
	draw_message(loading ? T("Loading...") : ok ? T("Nothing found") : pp_tr(t ? t : say("down")), !loading && !ok);
	return 0;
}

static void draw_systems(void)
{
	if (!list_has_rows(&c.systems, c.systems.n)) return;
	for (int i = c.ltop; i < c.systems.n && i < c.ltop + LIST_ROWS; i++) {
		char v[24] = "";
		if (c.systems.row[i].size >= 0) snprintf(v, sizeof v, "%lld", c.systems.row[i].size);
		draw_row(LIST_Y + (i - c.ltop) * ROW_H, c.systems.row[i].title, v, i == c.lsel, 0, ROLE.text_dim);
	}
	draw_scroll(c.systems.n, c.ltop);
}

static void draw_rows(void)
{
	if (!list_has_rows(&c.list, c.nshown)) return;
	for (int i = c.ltop; i < c.nshown && i < c.ltop + LIST_ROWS; i++) {
		const struct pp_romm_row *r = &c.list.row[c.shown[i]];
		char v[64] = "";
		if (g_have[r->have]) snprintf(v, sizeof v, "%s", pp_tr(g_have[r->have]));
		else if (r->size >= 0) pp_fsc_size((uint64_t)r->size, v, sizeof v);
		draw_row(LIST_Y + (i - c.ltop) * ROW_H, c.page == PG_BIOS ? r->file : r->title, v, i == c.lsel, 0,
		         r->have == ROMM_HERE ? ROLE.charging : r->have == ROMM_OTHER ? ROLE.warning : ROLE.text_dim);
	}
	draw_scroll(c.nshown, c.ltop);
}

static void draw_progress(void)
{
	const int x = TEXT_X, w = pp_screen.w - 2 * TEXT_X;
	const struct pp_romm_state *s = &c.st;
	const int row_y = LAY.row_text_y;
	char line[96], a[24], b[24];
	if (!run_live() && !c.left && s->run == ROMM_RUN_NONE) {
		draw_message(T("No downloads"), 0);
		return;
	}
	snprintf(line, sizeof line, "%d / %d", s->done, run_live() || !c.left ? s->total : s->done + c.left);
	const int ncols = (int)strlen(line);
	pp_text(&pp_font_body, x + w - ncols * CW, LIST_Y + row_y, line, ROLE.text);
	if (run_live()) {
		const char *sys = "";
		for (int i = 0; i < pp_system_count; i++)
			if (!strcmp(pp_systems[i].key, s->system)) sys = pp_system_title(&pp_systems[i]);
		pp_text_fit(&pp_font_body, x, LIST_Y + row_y, w / CW - ncols - 2, sys, strlen(sys), ROLE.text);
		pp_text_fit(&pp_font_body, x, LIST_Y + ROW_H + row_y, w / CW, s->name, strlen(s->name), ROLE.text_dim);
		const int bar_y = LIST_Y + 2 * ROW_H + (ROW_H - LAY.files.bar_h) / 2;
		pp_fill(x, bar_y, w, LAY.files.bar_h, ROLE.line);
		if (s->size > 0) {
			pp_fill(x, bar_y, (int)((double)w * (double)(s->bytes < s->size ? s->bytes : s->size) / (double)s->size), LAY.files.bar_h, ROLE.accent);
			pp_fsc_size((uint64_t)s->bytes, a, sizeof a);
			pp_fsc_size((uint64_t)s->size, b, sizeof b);
			snprintf(line, sizeof line, "%s / %s", a, b);
			pp_text(&pp_font_body, x, LIST_Y + 3 * ROW_H + row_y, line, ROLE.text_dim);
		}
	}
	if (s->failed) {
		snprintf(line, sizeof line, T("Failed: %d"), s->failed);
		pp_text(&pp_font_body, x, LIST_Y + 4 * ROW_H + row_y, line, ROLE.warning);
	}
	const char *t = s->reason[0] && (s->run == ROMM_RUN_WAITING || s->run == ROMM_RUN_FAILED) ? say(s->reason) : NULL;
	const int done = s->run == ROMM_RUN_DONE && !c.left;
	if (!t && !done) return;
	const char *state = done ? T("Done") : pp_tr(t);
	pp_text(pp_layout_line_font((int)pp_text_cols(state), w), x, LIST_Y + 5 * ROW_H + row_y, state, done ? ROLE.charging : ROLE.warning);
}

static void draw_ask(void)
{
	const struct pp_rect *d = &LAY.dialog;
	const char *title = T("Stop downloads?"), *yes_no = pp_tr(YES_NO);
	const int yn = (int)pp_text_cols(yes_no);
	int cols = (int)pp_text_cols(title);
	if (cols > ASK_COLS) cols = ASK_COLS;
	pp_marquee_hide();
	pp_chrome_dialog(d->x, d->y, d->w, d->h);
	pp_text_fit(&pp_font_title, d->x + (d->w - cols * pp_font_title.w) / 2, d->y + LAY.dialog_row_y[0], ASK_COLS, title, strlen(title), ROLE.text);
	pp_hints_draw(&pp_font_body, d->x + (d->w - yn * CW) / 2, d->y + LAY.dialog_row_y[2], yn, yes_no, ROLE.hint_key, ROLE.text_dim);
}

void pp_rsc_draw(void)
{
	switch (c.page) {
	case PG_MAIN: draw_main(); break;
	case PG_SIGN_IN: pp_sif_draw(&c.form); break;
	case PG_SYSTEMS: draw_systems(); break;
	case PG_GAMES: case PG_BIOS: draw_rows(); break;
	case PG_SEARCH: pp_kb_draw(&c.kb); break;
	case PG_PROGRESS:
		draw_progress();
		if (c.ask) draw_ask();
		break;
	default: break;
	}
}

/* ---- the background ---- */

/* The systems with new games (the state's changed=) listed again; a system's first game brings it into the home list. */
static void renew(const char *changed)
{
	static struct pp_roms roms;
	if (pp_roms_read(pp_games_root(), NULL, &roms)) return;
	for (const char *p = changed; *p;) {
		const size_t k = strcspn(p, ",");
		for (int i = 0; i < roms.n; i++) {
			const char *key = pp_systems[roms.dir[i].sys].key;
			char rel[PP_FOLDER_NAME + 8];
			if (strlen(key) != k || strncmp(p, key, k)) continue;
			snprintf(rel, sizeof rel, "Roms/%s", roms.dir[i].name);
			pp_ui_folders_changed(rel, "", &roms);
		}
		p += k + (p[k] == ',');
	}
}

int pp_rsc_background(uint64_t now, int screen_off)
{
	static char shown[24], changed[200];
	static int seen_gen;
	static uint64_t next_look, renewed_at;
	struct pp_romm_state s;
	int dirty = 0;
	const int ended = pp_romm_reap();
	if (ended || (pp_romm_active() && now >= next_look)) {
		next_look = now + PP_ROMM_BACK_MS;
		pp_romm_read_state(&s);
		if (s.gen < seen_gen) seen_gen = 0; /* a new run */
		if (s.gen > seen_gen) snprintf(changed, sizeof changed, "%s", s.changed);
		seen_gen = s.gen;
	}
	if (ended) {
		pp_log_event("romm", "end run=%d reason=%s done=%d failed=%d", s.run, s.reason, s.done, s.failed);
		seen_gen = 0;
		renewed_at = 0;
		dirty = 1;
		if (c.open) c.next_poll = 0;
		if (s.run == ROMM_RUN_DONE && pp_romm_queue_count()) pp_romm_start(); /* queued as it ended */
		else if (!c.open && s.run == ROMM_RUN_DONE) pp_ui_banner(T("Downloads done"));
		else if (!c.open && s.run == ROMM_RUN_FAILED && say(s.reason)) pp_ui_banner(pp_tr(say(s.reason)));
	}
	char count[24] = "";
	if (!c.open) pp_romm_status(now, count, sizeof count);
	if (!screen_off && strcmp(count, shown)) {
		snprintf(shown, sizeof shown, "%s", count);
		dirty = 1;
	}
	if (changed[0] && now >= renewed_at + (renewed_at ? PP_RSC_RENEW_MS : 0) && !pp_ui_in_list()) {
		renew(changed);
		changed[0] = 0;
		renewed_at = now;
		dirty = 1;
	}
	return dirty;
}
