/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the systems page as a grid of icons. */
#ifndef PP_GRID_H
#define PP_GRID_H

#include <stddef.h>
#include "layout.h"
#include "pp.h"

/* The page: the layout's cells (layout.h pp_layout.grid_cols x grid_rows: as many as fit the
 * screen, 4 x 3 at 720x540 and 720x480). */
#define GRID_COLS (pp_layout.grid_cols)
#define GRID_ROWS (pp_layout.grid_rows)

/* Draws the n entries of the systems page (the systems, then Settings) as a grid, from the
 * row that holds *top, moved as far as needed to show sel. Logs the first draw's cost. */
void pp_grid_draw(int n, int sel, int *top, pp_px accent);

/* Host tests: this screen's layout rules at the screen's size (ui.c pp_ui_layout_check). */
int pp_grid_layout_check(char *why, size_t whylen);

#endif
