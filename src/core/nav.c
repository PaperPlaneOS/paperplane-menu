/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: moving through a grid. */
#include "nav.h"

int pp_grid_step(int sel, int n, int cols, int rows, enum pp_nav nav, int wrap)
{
	if (n <= 0 || cols <= 0) return 0;
	if (sel < 0) sel = 0;
	if (sel >= n) sel = n - 1;
	int col = sel % cols, last_row = (n - 1) / cols, page = cols * (rows > 0 ? rows : 1);
	switch (nav) {
	case NAV_RIGHT:
		if (sel < n - 1) return sel + 1;
		return wrap ? 0 : sel;
	case NAV_LEFT:
		if (sel > 0) return sel - 1;
		return wrap ? n - 1 : sel;
	case NAV_DOWN:
		if (sel + cols < n) return sel + cols;
		if (sel / cols < last_row) return n - 1;
		return wrap ? col : sel;
	case NAV_UP: {
		if (sel - cols >= 0) return sel - cols;
		if (!wrap) return sel;
		int t = last_row * cols + col;
		return t < n ? t : n - 1;
	}
	case NAV_PAGE_DOWN:
		return sel + page < n ? sel + page : n - 1;
	case NAV_PAGE_UP:
		return sel - page > 0 ? sel - page : 0;
	}
	return sel;
}

int pp_grid_top(int sel, int top, int n, int cols, int rows)
{
	if (n <= 0 || cols <= 0 || rows <= 0) return 0;
	if (sel < 0) sel = 0;
	if (sel >= n) sel = n - 1;
	int top_row = top / cols, sel_row = sel / cols, n_rows = (n + cols - 1) / cols;
	if (sel_row < top_row) top_row = sel_row;
	if (sel_row >= top_row + rows) top_row = sel_row - rows + 1;
	if (top_row > n_rows - rows) top_row = n_rows - rows;
	if (top_row < 0) top_row = 0;
	return top_row * cols;
}
