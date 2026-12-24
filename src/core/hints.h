/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: button hints in two colours.
 *
 * A hint line is pairs of a button and what it does, "A Open    B Back", the pairs apart by two
 * spaces or more. Each button's name is drawn in the button colour, its action in the line's own
 * colour. Callers pass the hint_key role (theme.h pp_hint_key: the accent, lighter on a dark background and darker
 * on a light one, so that it reads on the footer bar). A pair's button is its leading words
 * that name a button ("L1 R1 Cursor": L1 and R1), and F or Menu (the button that opens Recent games, chip.h f_name) as its first
 * word only; a pair with none, "3 selected" or "Cancelling...", is all in the
 * line's colour. Layout, the cut and the "..." are pp_text_fit's: only the colours differ.
 *
 * Not on the first frame's path: that footer is an empty bar (pp_ui_first_frame). */
#ifndef PP_HINTS_H
#define PP_HINTS_H

#include <stddef.h>

#include "draw.h"

/* Whether the n bytes at s are one of the menu's button names: A, B, X, Y, Select, Start, L1, R1,
 * L2, R2, L/R, L2/R2, Left/Right, Up/Down, F+Start, and Hold, for a held button ("Hold B"); the last three
 * also as the language in force reads them (one word each: "Izq./Der.", "Mantener"). */
int pp_hints_is_button(const char *s, size_t n);
/* The same for a word of a hint line, first when it is its pair's first word: also F or Menu there (the names printed
 * on the button that opens Recent games, chip.h f_name), which are words too elsewhere ("F+Start Menu texto"), and Select
 * only there ("A Select" says what A does). */
int pp_hints_word_is_button(const char *s, size_t n, int first);

/* Hints on one line of max_cols columns: where they are longer, the gaps between pairs narrower,
 * the widest first, one space at a time, only as much as needed and never below two spaces. The
 * line to draw goes to out (outlen bytes; out may be NULL). 1 when it fits max_cols, 0 when it
 * does not even with every gap at two (drawn, it is cut with "..."). */
int pp_hints_fit(const char *hints, int max_cols, char *out, size_t outlen);

/* Draws hints at x, y in at most max_cols columns, as pp_text_fit would; returns 1 if cut. */
int pp_hints_draw(const struct pp_font *f, int x, int y, int max_cols, const char *hints, pp_px button, pp_px text);

#endif
