/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the on-screen keyboard (keyboard.h). Written for this menu: its layout,
 * keys and drawing are original. */
#include <stdio.h>
#include <string.h>

#include "draw.h"
#include "hints.h"
#include "keyboard.h"
#include "lang.h"
#include "layout.h"
#include "theme.h"
#include "ui_colours.h"

/* Each printable ASCII character is on one layer: letters and digits, the same in capitals,
 * and the 32 symbols (some also on the letter layers, where they are most used). */
static const char *const g_layers[3][4] = {
	{ "1234567890-", "qwertyuiop@", "asdfghjkl._", "zxcvbnm,'!?" },
	{ "1234567890-", "QWERTYUIOP@", "ASDFGHJKL._", "ZXCVBNM,'!?" },
	{ "1234567890-", "!@#$%^&*()_", "=+[]{}\\|;:\"", "',.<>/?`~" },
};

/* Geometry, shared by drawing and the D-pad, so that up and down go to the key drawn above or
 * below: the layout's (layout.h pp_layout.kb), from the screen's size. The keys span the field's
 * width: 688 px at 720 wide, centred in the 16 px margins. */
#define KB        (pp_layout.kb)
#define KB_X      (KB.field.x)
#define KB_W      (KB.field.w)
#define KEY_W     (KB.key_w)
#define FIELD_Y   (KB.field.y)
#define FIELD_H   (KB.field.h)
#define MSG_Y     (KB.msg_y)
#define ROWS_Y    (KB.keys_y)
#define ROW_PITCH (KB.pitch)
#define KEY_H     (KB.key_h)
#define CW        (pp_layout.cw) /* pp_font_body's width */
#define FIELD_PAD 12 /* the field's text from its sides */

/* The bottom row's keys: their shares of the keyboard's width, 688 in all (at step 1 the widths at
 * its widest, 688 px at 720 wide); each key in proportion (bottom_x_of). At steps 2 and 3, the labels'
 * share is larger (Cancel's 6 columns of 16 px in its key at 640 wide, of 24 px at step 3), Space's
 * smaller. The table fits the English labels; a language whose labels do not fit it gets widths of
 * its own (bottom_widths). */
static const int g_bottom_special[] = { KS_SHIFT, KS_SYMBOLS, KS_SPACE, KS_DELETE, KS_SHOW, KS_CANCEL, KS_DONE };
static const int g_bottom_w[PP_STEPS][7] = {
	{ 96, 96, 160, 80, 80, 88, 88 },
	{ 100, 64, 180, 64, 82, 116, 82 },
	{ 110, 57, 153, 57, 95, 121, 95 },
};
#define BOTTOM_KEYS ((int)(sizeof g_bottom_special / sizeof g_bottom_special[0]))
#define BOTTOM_W  688 /* the widths' sum */
#define BOTTOM_SPACE 2 /* Space's place in the row: the first to give up width */
#define LABEL_PAD 4 /* a label's room in its key: the key less 2 px each side */

static const char *special_label(const struct pp_kb *kb, int sp);

/* The columns of key i's longest label in the language in force: Show or Hide, #+= or abc. */
static int label_cols(int i)
{
	static const struct pp_kb states[2] = { { .password = 1 }, { .password = 1, .hidden = 1, .symbols = 1 } };
	int cols = 0;
	for (int k = 0; k < 2; k++) {
		int c = (int)pp_text_cols(special_label(&states[k], g_bottom_special[i]));
		if (c > cols) cols = c;
	}
	return cols;
}

/* The bottom row's widths (688 in all) at the step in force: the table's while every label fits its key, as the
 * English labels do. Otherwise each key too narrow for its label grows to what its label needs at any position (its
 * pixels and LABEL_PAD in 688ths of the field), taken from Space first, then from the key with the most to spare,
 * none below its own label's need. 0, or -1 when the labels need more than the row: the table's widths then. */
static int bottom_widths(int *w)
{
	const int *t = g_bottom_w[pp_layout.step];
	int need[BOTTOM_KEYS], fits = 1, at = 0;
	for (int i = 0; i < BOTTOM_KEYS; i++) {
		int px = label_cols(i) * CW + LABEL_PAD, x0 = KB_X + at * KB_W / BOTTOM_W;
		at += t[i];
		w[i] = t[i];
		need[i] = (px * BOTTOM_W + KB_W - 1) / KB_W;
		if (KB_X + at * KB_W / BOTTOM_W - x0 < px) fits = 0;
	}
	if (fits) return 0;
	int extra = 0;
	for (int i = 0; i < BOTTOM_KEYS; i++) {
		if (w[i] < need[i]) { extra += need[i] - w[i]; w[i] = need[i]; }
	}
	int give = w[BOTTOM_SPACE] - need[BOTTOM_SPACE];
	if (give > extra) give = extra;
	if (give > 0) { w[BOTTOM_SPACE] -= give; extra -= give; }
	while (extra > 0) {
		int best = -1;
		for (int i = 0; i < BOTTOM_KEYS; i++) {
			if (w[i] > need[i] && (best < 0 || w[i] - need[i] > w[best] - need[best])) best = i;
		}
		if (best < 0) {
			memcpy(w, t, sizeof need);
			return -1;
		}
		w[best]--;
		extra--;
	}
	return 0;
}

/* The left edge of the bottom row's key i (i == BOTTOM_KEYS: the row's right edge), with the widths w. */
static int bottom_x_of(const int *w, int i)
{
	int at = 0;
	for (int k = 0; k < i; k++) at += w[k];
	return KB_X + at * KB_W / BOTTOM_W;
}

int pp_kb_layout_check(char *why, size_t whylen)
{
	for (int step = 0; step < PP_STEPS; step++) {
		int sum = 0;
		for (int i = 0; i < BOTTOM_KEYS; i++) sum += g_bottom_w[step][i];
		PP_LAYOUT_RULE(sum == BOTTOM_W && (step != PP_STEP_1 || BOTTOM_W == pp_layout_style_for(step)->kb_w),
		               "keyboard: the bottom row's widths");
	}
	/* Every key of a row of characters, and of the bottom row, inside the field's width; each
	 * label inside its key (the widest: Cancel, Shift). */
	for (int layer = 0; layer < 3; layer++) {
		struct pp_kb kb = { .symbols = layer == KB_SYMBOLS, .shift = layer == KB_UPPER };
		for (int r = 0; r < 4; r++)
			PP_LAYOUT_RULE((int)strlen(pp_kb_row_chars(&kb, r)) <= KB.cols, "keyboard: a row has more keys than the layout");
	}
	/* The bottom row's widths in the language in force: 688 in all, each label inside its key (the
	 * longest of its labels: Show or Hide, #+= or abc). */
	int w[BOTTOM_KEYS], sum = 0;
	PP_LAYOUT_RULE(bottom_widths(w) == 0, "keyboard: the bottom row's labels need more than its width");
	for (int i = 0; i < BOTTOM_KEYS; i++) sum += w[i];
	PP_LAYOUT_RULE(sum == BOTTOM_W, "keyboard: the bottom row's widths");
	PP_LAYOUT_RULE(KB.cols * KEY_W <= KB_W && bottom_x_of(w, BOTTOM_KEYS) <= KB_X + KB_W && KB.rows == PP_KB_ROWS,
	               "keyboard: the keys do not fit");
	for (int i = 0; i < BOTTOM_KEYS; i++)
		PP_LAYOUT_RULE(label_cols(i) * CW <= bottom_x_of(w, i + 1) - bottom_x_of(w, i) - LABEL_PAD, "keyboard: a key's label does not fit");
	/* The field: the count at its widest ("255/255"), and text beside it. */
	struct pp_kb kb = { .max_len = PP_KB_MAX };
	PP_LAYOUT_RULE(pp_kb_field_cols(&kb) >= 20, "keyboard: no room for text in the field");
	/* Its hints on one footer line (hints.h pp_hints_fit; a password's Y Hide or Y Show only where
	 * they fit). */
	for (int i = 0; i < 3; i++) {
		struct pp_kb h = { .password = i > 0, .hidden = i == 2 };
		PP_LAYOUT_RULE(pp_layout_hints_fit(pp_kb_hints(&h)), "keyboard: the hints do not fit the footer");
	}
	return 0;
}

const char *pp_kb_row_chars(const struct pp_kb *kb, int row)
{
	int layer = kb->symbols ? KB_SYMBOLS : kb->shift ? KB_UPPER : KB_LOWER;
	return row >= 0 && row < 4 ? g_layers[layer][row] : "";
}

static int row_keys(const struct pp_kb *kb, int row)
{
	return row == 4 ? BOTTOM_KEYS : (int)strlen(pp_kb_row_chars(kb, row));
}

static void key_rect(int row, int col, int *x, int *w)
{
	if (row < 4) { *x = KB_X + col * KEY_W; *w = KEY_W; return; }
	int bw[BOTTOM_KEYS];
	bottom_widths(bw);
	*x = bottom_x_of(bw, col);
	*w = bottom_x_of(bw, col + 1) - *x;
}

/* Character boundaries are where pp_utf8_next steps, from the start: a bad byte is a character
 * of its own, as it is drawn. The text is at most PP_KB_MAX bytes, so a scan is cheap. */
static int next_at(const struct pp_kb *kb, int at)
{
	if (at >= kb->len) return kb->len;
	const char *p = kb->text + at;
	pp_utf8_next(&p, kb->text + kb->len);
	return (int)(p - kb->text);
}

static int prev_at(const struct pp_kb *kb, int at)
{
	int prev = 0;
	for (int i = 0; i < at && i < kb->len; i = next_at(kb, i)) prev = i;
	return prev;
}

/* Characters, not bytes, between two boundaries. */
static int chars(const struct pp_kb *kb, int from, int to)
{
	return to > from ? (int)pp_utf8_cols(kb->text + from, (size_t)(to - from)) : 0;
}

/* Columns for the text in the field: the room left of the count at its widest ("255/255"). */
int pp_kb_field_cols(const struct pp_kb *kb)
{
	char count[24];
	snprintf(count, sizeof count, "%d/%d", kb->max_len, kb->max_len);
	return (KB_W - FIELD_PAD - (int)pp_text_cols(count) * CW - 24) / CW;
}

/* The first character shown: the cursor always in view with room for its bar, and as much
 * text as fits before it. */
static void scroll(struct pp_kb *kb)
{
	int room = pp_kb_field_cols(kb) - 1;
	if (kb->view > kb->cur) kb->view = kb->cur;
	while (kb->view < kb->cur && chars(kb, kb->view, kb->cur) > room) kb->view = next_at(kb, kb->view);
	while (kb->view > 0 && chars(kb, prev_at(kb, kb->view), kb->len) <= room) kb->view = prev_at(kb, kb->view);
}

void pp_kb_open(struct pp_kb *kb, const char *title, int min_len, int max_len, int password)
{
	memset(kb, 0, sizeof *kb);
	snprintf(kb->title, sizeof kb->title, "%s", title);
	kb->min_len = min_len < 0 ? 0 : min_len;
	kb->max_len = max_len <= 0 || max_len > PP_KB_MAX ? PP_KB_MAX : max_len;
	if (kb->min_len > kb->max_len) kb->min_len = kb->max_len;
	kb->password = password;
	kb->row = 1; /* on 'q', where the letters start */
}

void pp_kb_clear(struct pp_kb *kb)
{
	volatile char *t = kb->text; /* not optimised away: a password may have been here */
	for (size_t i = 0; i < sizeof kb->text; i++) t[i] = 0;
	kb->len = kb->cur = kb->view = 0;
}

int pp_kb_current(const struct pp_kb *kb, int *special)
{
	if (kb->row == 4) { *special = g_bottom_special[kb->col]; return 0; }
	*special = KS_CHAR;
	return (unsigned char)pp_kb_row_chars(kb, kb->row)[kb->col];
}

/* The column of the key in row `to` whose centre is nearest the current key's. */
static int nearest_col(const struct pp_kb *kb, int to)
{
	int x, w, best = 0, best_d = 1 << 30;
	key_rect(kb->row, kb->col, &x, &w);
	int c = x + w / 2;
	for (int i = 0; i < row_keys(kb, to); i++) {
		int kx, kw;
		key_rect(to, i, &kx, &kw);
		int d = kx + kw / 2 - c;
		if (d < 0) d = -d;
		if (d < best_d) { best_d = d; best = i; }
	}
	return best;
}

/* At the cursor, which moves past it. */
static void type_char(struct pp_kb *kb, int c)
{
	if (c < 32 || c > 126) return;
	if (kb->len >= kb->max_len) {
		/* A name (Files), or a password (Wi-Fi). */
		if (kb->password)
			snprintf(kb->msg, sizeof kb->msg, TN("At most %d character", "At most %d characters", (unsigned long)kb->max_len), kb->max_len);
		else snprintf(kb->msg, sizeof kb->msg, "%s", T("Name too long"));
		return;
	}
	memmove(kb->text + kb->cur + 1, kb->text + kb->cur, (size_t)(kb->len - kb->cur));
	kb->text[kb->cur++] = (char)c;
	kb->text[++kb->len] = 0;
}

/* The character before the cursor: one byte of ASCII, or all of a UTF-8 sequence from
 * pp_kb_set_text. Nothing at the start. */
static void delete_char(struct pp_kb *kb)
{
	if (kb->cur <= 0) return;
	int from = prev_at(kb, kb->cur), n = kb->cur - from;
	memmove(kb->text + from, kb->text + kb->cur, (size_t)(kb->len - kb->cur));
	kb->len -= n;
	memset(kb->text + kb->len, 0, (size_t)n);
	kb->cur = from;
}

void pp_kb_set_text(struct pp_kb *kb, const char *text)
{
	size_t n = strlen(text);
	if (n > (size_t)kb->max_len) {
		n = (size_t)kb->max_len;
		while (n > 0 && ((unsigned char)text[n] & 0xC0) == 0x80) n--;
	}
	memcpy(kb->text, text, n);
	kb->text[n] = 0;
	kb->len = kb->cur = (int)n; /* the cursor at the end */
	kb->view = 0;
	scroll(kb);
}

static void toggle_shift(struct pp_kb *kb)
{
	if (kb->symbols) { kb->symbols = 0; kb->shift = 1; }
	else kb->shift = !kb->shift;
}

static enum pp_kb_result done(struct pp_kb *kb)
{
	/* English says "characters" for 1 too (a name: "At least 1 characters"); other languages have their own forms. */
	if (kb->len < kb->min_len) {
		snprintf(kb->msg, sizeof kb->msg, TN("At least %d characters", "At least %d characters", (unsigned long)kb->min_len),
		         kb->min_len);
		return KB_NONE;
	}
	return KB_DONE;
}

enum pp_kb_result pp_kb_key(struct pp_kb *kb, enum pp_btn b, int repeating)
{
	kb->msg[0] = 0;
	int n = row_keys(kb, kb->row);
	switch (b) {
	case B_LEFT:
		if (kb->col > 0) kb->col--;
		else if (!repeating) kb->col = n - 1;
		break;
	case B_RIGHT:
		if (kb->col < n - 1) kb->col++;
		else if (!repeating) kb->col = 0;
		break;
	case B_UP: {
		int to = kb->row > 0 ? kb->row - 1 : repeating ? 0 : PP_KB_ROWS - 1;
		if (to != kb->row) { kb->col = nearest_col(kb, to); kb->row = to; }
		break;
	}
	case B_DOWN: {
		int to = kb->row < PP_KB_ROWS - 1 ? kb->row + 1 : repeating ? kb->row : 0;
		if (to != kb->row) { kb->col = nearest_col(kb, to); kb->row = to; }
		break;
	}
	case B_A: {
		int sp, c = pp_kb_current(kb, &sp);
		switch (sp) {
		case KS_CHAR: type_char(kb, c); break;
		case KS_SHIFT: toggle_shift(kb); break;
		case KS_SYMBOLS: kb->symbols = !kb->symbols; break;
		case KS_SPACE: type_char(kb, ' '); break;
		case KS_DELETE: delete_char(kb); break;
		case KS_SHOW: if (kb->password) kb->hidden = !kb->hidden; break;
		case KS_CANCEL: return KB_CANCEL;
		case KS_DONE: return done(kb);
		default: break;
		}
		break;
	}
	case B_B: delete_char(kb); break;
	case B_L1: if (kb->cur > 0) kb->cur = prev_at(kb, kb->cur); break;
	case B_R1: kb->cur = next_at(kb, kb->cur); break;
	case B_X: toggle_shift(kb); break;
	case B_Y: if (kb->password) kb->hidden = !kb->hidden; break;
	case B_START: return done(kb);
	case B_SELECT: return KB_CANCEL;
	default: break;
	}
	/* A layer with fewer keys in this row (symbols' last row): stay on a key that exists. */
	n = row_keys(kb, kb->row);
	if (kb->col >= n) kb->col = n - 1;
	scroll(kb);
	return KB_NONE;
}

const char *pp_kb_hints(const struct pp_kb *kb)
{
	const char *base = T("A Type  B Del  Start Done  Select Cancel  X Shift");
	if (!kb->password) return base;
	/* A password's Y Hide or Y Show, where the line still fits the footer (not at 640 wide; at steps
	 * 2 and 3, in the font the footer draws it in: layout.h pp_layout_hints_fit). */
	const char *all = kb->hidden ? T("A Type  B Del  Start Done  Select Cancel  X Shift  Y Show")
	                             : T("A Type  B Del  Start Done  Select Cancel  X Shift  Y Hide");
	return pp_hints_fit(all, pp_layout.foot_cols, NULL, 0) || (pp_layout.step != PP_STEP_1 &&
	       pp_hints_fit(base, pp_layout.foot_cols, NULL, 0) == 0 && pp_layout_hints_fit(all)) ? all : base;
}

static const char *special_label(const struct pp_kb *kb, int sp)
{
	switch (sp) {
	case KS_SHIFT: return T("Shift");
	case KS_SYMBOLS: return kb->symbols ? "abc" : "#+="; /* the layers' own characters: not words */
	case KS_SPACE: return T("Space");
	case KS_DELETE: return T("Del");
	case KS_SHOW: return kb->password ? (kb->hidden ? T("Show") : T("Hide")) : "";
	case KS_CANCEL: return T("Cancel");
	case KS_DONE: return T("Done");
	default: return "";
	}
}

void pp_kb_draw(const struct pp_kb *kb)
{
	char shown[PP_KB_MAX + 1], count[24];
	/* The text from kb->view, and a bar at the cursor, between two characters. A hidden
	 * password is a '*' for each character. */
	pp_fill(KB_X, FIELD_Y, KB_W, FIELD_H, ROLE.panel);
	snprintf(count, sizeof count, "%d/%d", kb->len, kb->max_len);
	int count_x = KB_X + KB_W - FIELD_PAD - (int)pp_text_cols(count) * CW;
	int cols = pp_kb_field_cols(kb);
	int n, at = chars(kb, kb->view, kb->cur);
	if (kb->password && kb->hidden) {
		n = chars(kb, kb->view, kb->len);
		memset(shown, '*', (size_t)n);
	} else {
		n = kb->len - kb->view;
		memcpy(shown, kb->text + kb->view, (size_t)n);
	}
	shown[n] = 0;
	pp_text_n(&pp_font_body, KB_X + FIELD_PAD, FIELD_Y + KB.text_y, cols, shown, (size_t)n, ROLE.text);
	pp_fill(KB_X + FIELD_PAD + at * CW - 1, FIELD_Y + KB.text_y - 1, 2, pp_font_body.h + 2, ROLE.accent);
	pp_text(&pp_font_body, count_x, FIELD_Y + KB.text_y, count,
	        kb->len < kb->min_len ? ROLE.warning : ROLE.text_dim);
	memset(shown, 0, sizeof shown);
	/* Why the last key did nothing, or the limits. */
	int msg_cols = 0;
	if (kb->msg[0]) {
		pp_text(&pp_font_body, KB_X, MSG_Y, kb->msg, ROLE.warning);
		msg_cols = (int)pp_text_cols(kb->msg);
	} else if (kb->min_len > 0) {
		char lim[96];
		snprintf(lim, sizeof lim, TN("%d to %d character", "%d to %d characters", (unsigned long)kb->max_len), kb->min_len, kb->max_len);
		pp_text(&pp_font_body, KB_X, MSG_Y, lim, ROLE.text_dim);
		msg_cols = (int)pp_text_cols(lim);
	}
	/* The cursor's buttons: the footer has no room left for them. */
	const char *cursor_hint = T("L1 R1 Cursor");
	int hint_cols = (int)pp_text_cols(cursor_hint);
	if (msg_cols + 2 + hint_cols <= KB_W / CW)
		pp_hints_draw(&pp_font_body, KB_X + KB_W - hint_cols * CW, MSG_Y, hint_cols, cursor_hint, ROLE.hint_key, ROLE.text_dim);
	for (int r = 0; r < PP_KB_ROWS; r++) {
		int y = ROWS_Y + r * ROW_PITCH;
		for (int c = 0; c < row_keys(kb, r); c++) {
			int x, w;
			key_rect(r, c, &x, &w);
			int sel = r == kb->row && c == kb->col;
			int sp = r == 4 ? g_bottom_special[c] : KS_CHAR;
			int on = (sp == KS_SHIFT && kb->shift && !kb->symbols) || (sp == KS_SYMBOLS && kb->symbols) ||
			         (sp == KS_SHOW && kb->password && kb->hidden);
			pp_fill(x + 2, y, w - 4, KEY_H, sel ? ROLE.selected_row : on ? ROLE.toggle : ROLE.panel);
			pp_px col = sel ? ROLE.selected_text : r == 4 ? ROLE.text_dim : ROLE.text;
			if (r < 4) {
				char ch[2] = { pp_kb_row_chars(kb, r)[c], 0 };
				pp_text(&pp_font_body, x + (w - CW) / 2, y + KB.key_text_y, ch, col);
			} else {
				const char *l = special_label(kb, sp);
				pp_text(&pp_font_body, x + (w - (int)pp_text_cols(l) * CW) / 2, y + KB.key_text_y, l, sel || on ? ROLE.selected_text : col);
			}
		}
	}
}

long long pp_kb_nav(const struct pp_kb *kb)
{
	unsigned long long h = 1469598103934665603ull;
	long long v[] = { kb->row, kb->col, kb->cur, kb->len, kb->view, kb->shift, kb->symbols, kb->hidden };
	for (size_t i = 0; i < sizeof v / sizeof v[0]; i++) h = (h ^ (unsigned long long)v[i]) * 1099511628211ull;
	return (long long)h;
}
