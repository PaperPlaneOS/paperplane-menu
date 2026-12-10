/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: moving through a grid. Pure: no I/O, no drawing. */
#ifndef PP_NAV_H
#define PP_NAV_H

enum pp_nav { NAV_LEFT, NAV_RIGHT, NAV_UP, NAV_DOWN, NAV_PAGE_UP, NAV_PAGE_DOWN };

/* The new selection in a grid of n items, cols wide, rows on screen, filled row by row.
 *  Left, Right: one item; past either end of the whole list, round to the other end.
 *  Up, Down: one row, same column. Down from a row with nothing below that column goes to the
 *    last item; Down from the last row goes round to the first row, Up from the first row to
 *    the last row (the last item if that column is empty there).
 *  Page up, Page down: one screen (cols x rows), stopping at the ends, never round.
 * wrap 0 (a held key): nothing goes round; it stops at the end instead. */
int pp_grid_step(int sel, int n, int cols, int rows, enum pp_nav nav, int wrap);

/* The first item on screen: a whole row, moved only as far as needed to show sel, and never
 * leaving empty rows at the bottom when there are more items than fit. */
int pp_grid_top(int sel, int top, int n, int cols, int rows);

#endif
