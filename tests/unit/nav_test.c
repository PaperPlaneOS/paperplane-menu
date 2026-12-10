/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: nav. */
#include "icons.h"
#include "layout.h"
#include "nav.h"
#include "draw.h"
#include "unit.h"

/* Moving through the grid. 21 entries (20 systems and Settings), 4 x 3. */
void test_grid_nav(void)
{
	const int n = 21, c = 4, r = 3;
	/* Right and Left: one item; round the whole list at the ends, not while held. */
	CHECK_EQ(pp_grid_step(0, n, c, r, NAV_RIGHT, 1), 1);
	CHECK_EQ(pp_grid_step(3, n, c, r, NAV_RIGHT, 1), 4); /* end of a row: on to the next row */
	CHECK_EQ(pp_grid_step(20, n, c, r, NAV_RIGHT, 1), 0);
	CHECK_EQ(pp_grid_step(20, n, c, r, NAV_RIGHT, 0), 20);
	CHECK_EQ(pp_grid_step(0, n, c, r, NAV_LEFT, 1), 20);
	CHECK_EQ(pp_grid_step(0, n, c, r, NAV_LEFT, 0), 0);
	CHECK_EQ(pp_grid_step(4, n, c, r, NAV_LEFT, 1), 3);
	/* Down and Up: a row. 17 + 4 is past the end, but 17's row is not the last: to the last. */
	CHECK_EQ(pp_grid_step(1, n, c, r, NAV_DOWN, 1), 5);
	CHECK_EQ(pp_grid_step(16, n, c, r, NAV_DOWN, 1), 20);
	CHECK_EQ(pp_grid_step(17, n, c, r, NAV_DOWN, 1), 20);
	CHECK_EQ(pp_grid_step(17, n, c, r, NAV_DOWN, 0), 20);
	/* From the last row, Down goes round to the same column at the top. */
	CHECK_EQ(pp_grid_step(20, n, c, r, NAV_DOWN, 1), 0);
	CHECK_EQ(pp_grid_step(20, n, c, r, NAV_DOWN, 0), 20);
	/* From the top row, Up goes round to the same column in the last row, or the last item. */
	CHECK_EQ(pp_grid_step(0, n, c, r, NAV_UP, 1), 20);
	CHECK_EQ(pp_grid_step(2, n, c, r, NAV_UP, 1), 20);
	CHECK_EQ(pp_grid_step(2, n, c, r, NAV_UP, 0), 2);
	CHECK_EQ(pp_grid_step(9, n, c, r, NAV_UP, 1), 5);
	CHECK_EQ(pp_grid_step(1, 24, c, r, NAV_UP, 1), 21); /* a full last row */
	/* Pages: 12 at a time, stopping at the ends. */
	CHECK_EQ(pp_grid_step(5, n, c, r, NAV_PAGE_DOWN, 1), 17);
	CHECK_EQ(pp_grid_step(17, n, c, r, NAV_PAGE_DOWN, 1), 20);
	CHECK_EQ(pp_grid_step(20, n, c, r, NAV_PAGE_DOWN, 1), 20);
	CHECK_EQ(pp_grid_step(17, n, c, r, NAV_PAGE_UP, 1), 5);
	CHECK_EQ(pp_grid_step(5, n, c, r, NAV_PAGE_UP, 1), 0);
	CHECK_EQ(pp_grid_step(0, n, c, r, NAV_PAGE_UP, 1), 0);
	/* Odd cases: one item, nothing, a selection out of range. */
	CHECK_EQ(pp_grid_step(0, 1, c, r, NAV_RIGHT, 1), 0);
	CHECK_EQ(pp_grid_step(0, 1, c, r, NAV_DOWN, 1), 0);
	CHECK_EQ(pp_grid_step(0, 1, c, r, NAV_UP, 1), 0);
	CHECK_EQ(pp_grid_step(0, 0, c, r, NAV_RIGHT, 1), 0);
	CHECK_EQ(pp_grid_step(40, n, c, r, NAV_LEFT, 1), 19);
	CHECK_EQ(pp_grid_step(1, 3, c, r, NAV_DOWN, 1), 1); /* one row: Down stays in its column */
	/* The first item shown: whole rows, only as far as needed, no empty rows at the bottom. */
	CHECK_EQ(pp_grid_top(0, 0, n, c, r), 0);
	CHECK_EQ(pp_grid_top(11, 0, n, c, r), 0);
	CHECK_EQ(pp_grid_top(12, 0, n, c, r), 4);
	CHECK_EQ(pp_grid_top(20, 0, n, c, r), 12); /* rows 3-5: 12..20 */
	CHECK_EQ(pp_grid_top(13, 12, n, c, r), 12);
	CHECK_EQ(pp_grid_top(9, 12, n, c, r), 8);
	CHECK_EQ(pp_grid_top(0, 12, n, c, r), 0);
	CHECK_EQ(pp_grid_top(5, 7, n, c, r), 4);   /* a list's top, not a row start: to a row */
	CHECK_EQ(pp_grid_top(3, 50, 6, c, r), 0);  /* fewer than fit */
	CHECK_EQ(pp_grid_top(0, 0, 0, c, r), 0);

	/* As many cells as fit the screen (layout.c); 11 label columns at least; the one-line footer's room goes to
	 * the cells. */
	static const struct { int w, h, cols, rows, cell_w, cell_h; } sizes[] = {
		{ 720, 540, 4, 3, 178, 152 }, { 720, 480, 4, 3, 178, 132 }, { 640, 480, 4, 3, 158, 132 },
		{ 720, 720, 4, 5, 178, 127 }, { 854, 480, 5, 3, 169, 132 }, { 960, 720, 6, 5, 158, 127 },
		{ 1024, 768, 6, 5, 169, 137 },
	};
	for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
		struct pp_layout l;
		pp_layout_make(&pp_layout_style_default, sizes[i].w, sizes[i].h, &l);
		CHECK_EQ(l.grid_cols, sizes[i].cols);
		CHECK_EQ(l.grid_rows, sizes[i].rows);
		CHECK_EQ(l.icon_px, PP_ICON_PX);
		CHECK_EQ(l.cell_w, sizes[i].cell_w);
		CHECK_EQ(l.cell_h, sizes[i].cell_h);
	}
	/* Steps 2 and 3: 9 label columns; the icons step up with the text: the largest set the style allows (step 2 96,
	 * step 3 144: about three times the line) for which two rows of cells fit. Step 1 keeps 64 (above). */
	static const struct { int step, w, h, cols, rows, icon, label_cols; } steps[] = {
		{ PP_STEP_2, 640, 480, 4, 2, 96, 9 }, /* the narrow label margin (4 x 2) */ { PP_STEP_2, 720, 480, 4, 2, 96, 9 }, { PP_STEP_2, 854, 480, 5, 2, 96, 9 },
		{ PP_STEP_2, 720, 540, 4, 2, 96, 9 }, { PP_STEP_2, 720, 720, 4, 3, 96, 9 },
		{ PP_STEP_2, 960, 720, 5, 3, 96, 10 }, { PP_STEP_2, 1024, 768, 6, 3, 96, 9 },
		{ PP_STEP_3, 960, 720, 4, 2, 144, 9 }, { PP_STEP_3, 1024, 768, 4, 2, 144, 9 },
	};
	for (size_t i = 0; i < sizeof steps / sizeof steps[0]; i++) {
		struct pp_layout l;
		pp_layout_make(pp_layout_style_for(steps[i].step), steps[i].w, steps[i].h, &l);
		CHECK_EQ(l.step, steps[i].step);
		CHECK_EQ(l.grid_cols, steps[i].cols);
		CHECK_EQ(l.grid_rows, steps[i].rows);
		CHECK_EQ(l.icon_px, steps[i].icon);
		/* The block (icon, gap, two label lines) centred top to bottom in the cell. */
		int below = l.cell_h - (l.label_y + 2 * l.lh);
		CHECK(l.icon_y >= l.cell_pad_y && below - l.icon_y >= 0 && below - l.icon_y <= 1);
		CHECK_EQ(l.label_cols, steps[i].label_cols);
		CHECK_EQ(l.status_scale, steps[i].step == PP_STEP_3 ? 2 : 1);
	}
	/* Paging and moving with other counts. 5 x 4: 20 a page, Settings alone on the next. */
	CHECK_EQ(pp_grid_step(0, n, 5, 4, NAV_PAGE_DOWN, 1), 20);
	CHECK_EQ(pp_grid_step(20, n, 5, 4, NAV_PAGE_UP, 1), 0);
	CHECK_EQ(pp_grid_step(17, n, 5, 4, NAV_DOWN, 1), 20);  /* past the end, not the last row: to the last */
	CHECK_EQ(pp_grid_step(20, n, 5, 4, NAV_DOWN, 1), 0);
	CHECK_EQ(pp_grid_step(2, n, 5, 4, NAV_UP, 1), 20);     /* round to the last row: column 2 is past the end */
	CHECK_EQ(pp_grid_step(4, n, 5, 4, NAV_RIGHT, 1), 5);
	CHECK_EQ(pp_grid_top(20, 0, n, 5, 4), 5);               /* rows 1-4 */
	CHECK_EQ(pp_grid_top(0, 5, n, 5, 4), 0);
	/* 5 x 5: everything on one page. */
	CHECK_EQ(pp_grid_top(20, 0, n, 5, 5), 0);
	CHECK_EQ(pp_grid_step(3, n, 5, 5, NAV_PAGE_DOWN, 1), 20);
	CHECK_EQ(pp_grid_step(20, n, 5, 5, NAV_UP, 1), 15);
	/* 3 x 3: 9 a page. */
	CHECK_EQ(pp_grid_step(5, n, 3, 3, NAV_PAGE_DOWN, 1), 14);
	CHECK_EQ(pp_grid_top(14, 0, n, 3, 3), 6);              /* rows 2-4 */
	CHECK_EQ(pp_grid_top(20, 6, n, 3, 3), 12);             /* rows 4-6: 12..20 */
	CHECK_EQ(pp_grid_step(20, n, 3, 3, NAV_DOWN, 1), 2);    /* column 2 of the last row: round to the top */
}
