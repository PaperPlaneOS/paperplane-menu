/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: an on-screen keyboard for text entry, written for this menu (the Wi-Fi password, a name to rename).
 *
 * Printable ASCII only (32-126), which is also what a WPA2 passphrase may hold; text given to pp_kb_set_text may hold
 * more, and Delete then takes off a whole UTF-8 character (draw.c pp_utf8_next). Three layers: letters, the same with
 * Shift (a toggle), and symbols; a bottom row of Shift, symbols, Space, Delete, Show/Hide (passwords), Cancel, Done.
 * Buttons: the d-pad moves on the keys, A presses one, B deletes before the cursor, L1 and R1 move the cursor (held,
 * they repeat), Start is Done, Select Cancel, X Shift, Y shows or hides a password. Done refuses text shorter than the
 * minimum, and a key that would pass the maximum types nothing; both say why on the keyboard. The footer has no room
 * for L1 R1, so the line under the field says it.
 *
 * pp_kb_key is pure (tests/unit/keyboard_test.c); pp_kb_draw draws into pp_frame below the title bar. */
#ifndef PP_KEYBOARD_H
#define PP_KEYBOARD_H

#include "pp.h"

#define PP_KB_MAX 255 /* a FAT long name: Files (files_screen.h) */
#define PP_KB_ROWS 5   /* four rows of characters, then the row of special keys */
#define PP_KB_COLS 11

enum pp_kb_layer { KB_LOWER, KB_UPPER, KB_SYMBOLS };
enum pp_kb_special { KS_CHAR = 0, KS_SHIFT, KS_SYMBOLS, KS_SPACE, KS_DELETE, KS_SHOW, KS_CANCEL, KS_DONE };
enum pp_kb_result { KB_NONE, KB_DONE, KB_CANCEL };

struct pp_kb {
	char title[96];
	char text[PP_KB_MAX + 1];
	int len;
	int cur;  /* the text cursor: a byte offset, at a character's start (or len) */
	int view; /* the first byte shown in the field, at a character's start */
	int min_len, max_len;
	int password; /* a Show/Hide key; text shown as '*' while hidden */
	int hidden;
	int shift, symbols;
	int row, col;
	char msg[128]; /* why the last key did nothing, until the next key: in the language in force */
};

/* Text starts empty; the key selection on 'q' (row 1), Shift and symbols off, a password shown. title: as shown, in the
 * language in force (the caller's T()). */
void pp_kb_open(struct pp_kb *kb, const char *title, int min_len, int max_len, int password);
/* Text to start from, as for a rename: cut at the maximum, at a character's start. The cursor
 * goes to its end. */
void pp_kb_set_text(struct pp_kb *kb, const char *text);
/* The text is wiped (passwords). */
void pp_kb_clear(struct pp_kb *kb);
enum pp_kb_result pp_kb_key(struct pp_kb *kb, enum pp_btn b, int repeating);
/* The key selection, the text and its cursor and the layer as one number: a key that changes none leaves it. */
long long pp_kb_nav(const struct pp_kb *kb);
/* The key under the cursor: its character (0 for a special key) and which special key. */
int pp_kb_current(const struct pp_kb *kb, int *special);
/* The characters of a row in the current layer (rows 0-3), for drawing and tests. */
const char *pp_kb_row_chars(const struct pp_kb *kb, int row);
void pp_kb_draw(const struct pp_kb *kb, pp_px accent);
/* How many characters the field shows (tests). */
int pp_kb_field_cols(const struct pp_kb *kb);
const char *pp_kb_hints(const struct pp_kb *kb);

/* Host tests: this screen's layout rules at the screen's size (ui.c pp_ui_layout_check). */
int pp_kb_layout_check(char *why, size_t whylen);

#endif
