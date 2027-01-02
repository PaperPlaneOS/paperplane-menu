/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the sign-in form (signin_form.h).
 *
 * Its wording: "Username", "Password", "Sign in"; the keyboard's titles are the first two; then "Checking...". Footers:
 * "A Open    B Back", "A Sign in    B Back". */
#include <stdio.h>
#include <string.h>

#include "chrome.h"
#include "draw.h"
#include "lang.h"
#include "layout.h"
#include "signin_form.h"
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

enum { R_USER, R_PASS, R_SIGN_IN, R_COUNT };
static const char *const g_labels[R_COUNT] = { N_("Username"), N_("Password"), N_("Sign in") };
static const char *const g_footers[] = { N_("A Open    B Back"), N_("A Sign in    B Back") };

/* A row's name, in the language in force. */
static const char *label(const struct pp_signin_form *f, int i) { return pp_tr(i < R_SIGN_IN && f->labels[0] ? f->labels[i] : g_labels[i]); }

/* The wider of the two fields' labels, in columns. */
static int field_cols(const struct pp_signin_form *f)
{
	const int u = (int)pp_text_cols(label(f, R_USER)), p = (int)pp_text_cols(label(f, R_PASS));
	return u > p ? u : p;
}

int pp_sif_labels_check(const char *first, const char *second, char *why, size_t whylen)
{
	const struct pp_signin_form f = { .labels = { first, second } };
	PP_LAYOUT_RULE(field_cols(&f) + 2 + 17 <= (pp_screen.w - 2 * TEXT_X) / CW, "Sign in: a field does not fit");
	return 0;
}

int pp_sif_layout_check(char *why, size_t whylen)
{
	const int cols = (pp_screen.w - 2 * TEXT_X) / CW;
	PP_LAYOUT_RULE(LIST_Y + R_COUNT * ROW_H <= HINT_Y, "Sign in: no room for its rows");
	if (pp_sif_labels_check(NULL, NULL, why, whylen)) return -1;
	PP_LAYOUT_RULE((int)pp_text_cols(pp_tr(g_labels[R_SIGN_IN])) <= cols, "Sign in: a row does not fit");
	PP_LAYOUT_RULE(pp_layout_line_fits(T("Checking..."), (int)pp_text_cols(T("Checking...")), pp_screen.w - 2 * TEXT_X),
	               "Sign in: a line does not fit");
	for (size_t i = 0; i < sizeof g_footers / sizeof g_footers[0]; i++)
		PP_LAYOUT_RULE(pp_layout_hints_fit(pp_tr(g_footers[i])), "Sign in: the hints do not fit the footer");
	return 0;
}

void pp_sif_open(struct pp_signin_form *f, int user_max, int pass_max, const char *user)
{
	pp_sif_close(f);
	f->user_max = user_max < PP_SIF_USER_MAX ? user_max : PP_SIF_USER_MAX;
	f->pass_max = pass_max < PP_SIF_PASS_MAX ? pass_max : PP_SIF_PASS_MAX;
	snprintf(f->user, sizeof f->user, "%.*s", f->user_max, user);
}

void pp_sif_close(struct pp_signin_form *f)
{
	pp_kb_clear(&f->kb);
	memset(f, 0, sizeof *f);
}

/* ---- keys ---- */

int pp_sif_on_keyboard(const struct pp_signin_form *f) { return f->page == SIF_KB_USER || f->page == SIF_KB_PASS; }

static void open_keyboard(struct pp_signin_form *f, int password)
{
	pp_kb_open(&f->kb, label(f, password ? R_PASS : R_USER), 1, password ? f->pass_max : f->user_max, password && !f->labels[0]);
	pp_kb_set_text(&f->kb, password ? f->pass : f->user);
	f->page = password ? SIF_KB_PASS : SIF_KB_USER;
}

static void keyboard_key(struct pp_signin_form *f, enum pp_btn b, int repeating)
{
	enum pp_kb_result k = pp_kb_key(&f->kb, b, repeating);
	if (k == KB_NONE) return;
	if (k == KB_DONE) {
		if (f->page == SIF_KB_PASS) snprintf(f->pass, sizeof f->pass, "%.*s", f->pass_max, f->kb.text);
		else snprintf(f->user, sizeof f->user, "%.*s", f->user_max, f->kb.text);
		f->sel++; /* on to the next field, then Sign in */
	}
	pp_kb_clear(&f->kb);
	f->page = SIF_FORM;
}

enum pp_sif_act pp_sif_key(struct pp_signin_form *f, enum pp_btn b, int repeating)
{
	f->msg = NULL;
	if (pp_sif_on_keyboard(f)) {
		keyboard_key(f, b, repeating);
		return SIF_KEEP;
	}
	if (b == B_B || b == B_START) return SIF_BACK;
	if (f->page == SIF_CHECKING) return SIF_KEEP;
	if (b == B_UP) f->sel = f->sel > 0 ? f->sel - 1 : repeating ? 0 : R_COUNT - 1;
	if (b == B_DOWN) f->sel = f->sel < R_COUNT - 1 ? f->sel + 1 : repeating ? f->sel : 0;
	if (b != B_A) return SIF_KEEP;
	if (f->sel == R_SIGN_IN && f->user[0] && f->pass[0]) return SIF_SIGN_IN;
	/* before anything is typed, so nothing typed is lost to the Wi-Fi screen */
	if (!f->user[0] && !f->pass[0] && !pp_wifi_connected()) return SIF_OPEN_WIFI;
	if (f->sel == R_SIGN_IN) f->sel = f->user[0] ? R_PASS : R_USER;
	open_keyboard(f, f->sel == R_PASS);
	return SIF_KEEP;
}

const char *pp_sif_hints(const struct pp_signin_form *f)
{
	if (pp_sif_on_keyboard(f)) return pp_kb_hints(&f->kb);
	if (f->page == SIF_CHECKING) return T("B Back");
	return f->sel == R_SIGN_IN ? T("A Sign in    B Back") : T("A Open    B Back");
}

/* ---- drawing ---- */

static void draw_label(const struct pp_signin_form *f, int i)
{
	const int y = LIST_Y + i * ROW_H, sel = i == f->sel;
	if (sel) pp_chrome_row(0, y, pp_screen.w, ROW_H);
	pp_text(&pp_font_body, TEXT_X, y + LAY.row_text_y, label(f, i), sel ? ROLE.selected_text : ROLE.text);
}

/* A field: its label, then a box with its text, both boxes from the same column. */
static void draw_field(const struct pp_signin_form *f, int i, const char *value)
{
	const int y = LIST_Y + i * ROW_H, sel = i == f->sel, gap = ROW_H / 12 + 1;
	const pp_px edge = sel ? ROLE.selected_text : ROLE.line;
	draw_label(f, i);
	const int x = TEXT_X + (field_cols(f) + 2) * CW, w = pp_screen.w - TEXT_X - x, h = ROW_H - 2 * gap;
	pp_fill(x, y + gap, w, 1, edge);
	pp_fill(x, y + gap + h - 1, w, 1, edge);
	pp_fill(x, y + gap, 1, h, edge);
	pp_fill(x + w - 1, y + gap, 1, h, edge);
	pp_text_fit(&pp_font_body, x + CW / 2, y + LAY.row_text_y, w / CW - 1, value, strlen(value), sel ? ROLE.selected_text : ROLE.text);
}

void pp_sif_draw(const struct pp_signin_form *f)
{
	if (pp_sif_on_keyboard(f)) {
		pp_kb_draw(&f->kb);
		return;
	}
	if (f->page == SIF_CHECKING) {
		const char *s = T("Checking...");
		const struct pp_font *font = pp_layout_line_font((int)pp_text_cols(s), pp_screen.w - 2 * TEXT_X);
		pp_text(font, (pp_screen.w - (int)pp_text_cols(s) * font->w) / 2, LAY.msg_y, s, ROLE.text);
		return;
	}
	char stars[17];
	size_t n = strlen(f->pass);
	if (n > sizeof stars - 1) n = sizeof stars - 1;
	memset(stars, '*', n);
	stars[n] = 0;
	draw_field(f, R_USER, f->user);
	draw_field(f, R_PASS, f->labels[0] ? f->pass : stars);
	draw_label(f, R_SIGN_IN);
	if (!f->msg) return;
	const char *msg = pp_tr(f->msg);
	pp_ui_info_icon(TEXT_X, HINT_Y, LAY.lh, ROLE.warning);
	pp_text_fit(&pp_font_body, TEXT_X + HINT_COLS * CW, HINT_Y, (pp_screen.w - 2 * TEXT_X) / CW - HINT_COLS, msg, strlen(msg), ROLE.warning);
}
