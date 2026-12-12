/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: chrome (chrome.h): the selected row's shapes and the dotted line (pure), and what each part draws with
 * Hangar's values (plain fills, as the screens drew before) and with a theme's (no bars, a dotted title line, a
 * notched or rounded row, a border, no scroll bar, a tile and a picture under the screen). */
#include "chrome.h"
#include "draw.h"
#include "theme.h"
#include "themev2.h"
#include "ui_colours.h"
#include "unit.h"

static pp_px px_at(int x, int y) { return pp_frame[(size_t)y * (size_t)pp_screen.w + (size_t)x]; }

/* Every pixel of a rectangle is c. */
static int all_of(int x, int y, int w, int h, pp_px c)
{
	for (int j = y; j < y + h; j++)
		for (int i = x; i < x + w; i++)
			if (px_at(i, j) != c) return 0;
	return 1;
}

static void shapes(void)
{
	/* A bar covers every pixel. */
	for (int j = 0; j < 30; j++)
		for (int i = 0; i < 200; i++) CHECK_EQ(pp_chrome_row_cover(THM_ROW_BAR, 200, 30, i, j), 256);
	/* Notched: two 2-px steps at each corner, the same at the four. */
	static const int want[6][6] = {
		{ 0, 0, 0, 0, 256, 256 }, { 0, 0, 0, 0, 256, 256 }, { 0, 0, 256, 256, 256, 256 },
		{ 0, 0, 256, 256, 256, 256 }, { 256, 256, 256, 256, 256, 256 }, { 256, 256, 256, 256, 256, 256 },
	};
	const int w = 100, h = 30;
	for (int j = 0; j < 6; j++)
		for (int i = 0; i < 6; i++) {
			CHECK_EQ(pp_chrome_row_cover(THM_ROW_NOTCHED, w, h, i, j), want[j][i]);
			CHECK_EQ(pp_chrome_row_cover(THM_ROW_NOTCHED, w, h, w - 1 - i, j), want[j][i]);
			CHECK_EQ(pp_chrome_row_cover(THM_ROW_NOTCHED, w, h, i, h - 1 - j), want[j][i]);
			CHECK_EQ(pp_chrome_row_cover(THM_ROW_NOTCHED, w, h, w - 1 - i, h - 1 - j), want[j][i]);
		}
	CHECK_EQ(pp_chrome_row_cover(THM_ROW_NOTCHED, w, h, 50, 0), 256);
	/* Too small for its steps: a bar. */
	CHECK_EQ(pp_chrome_row_cover(THM_ROW_NOTCHED, 100, 7, 0, 0), 256);
	/* Rounded: radius a quarter of the height (8 at 32); the corner pixel out, the radius' end in, coverage falling
	 * towards the corner along the diagonal, the four corners alike, the edges' middles whole. */
	CHECK_EQ(pp_chrome_row_cover(THM_ROW_ROUNDED, 120, 32, 0, 0), 0);
	CHECK_EQ(pp_chrome_row_cover(THM_ROW_ROUNDED, 120, 32, 8, 0), 256);
	CHECK_EQ(pp_chrome_row_cover(THM_ROW_ROUNDED, 120, 32, 0, 8), 256);
	CHECK_EQ(pp_chrome_row_cover(THM_ROW_ROUNDED, 120, 32, 7, 7), 256);
	for (int d = 1; d < 8; d++)
		CHECK(pp_chrome_row_cover(THM_ROW_ROUNDED, 120, 32, d, d) >= pp_chrome_row_cover(THM_ROW_ROUNDED, 120, 32, d - 1, d - 1));
	int partial = 0;
	for (int j = 0; j < 8; j++)
		for (int i = 0; i < 8; i++) {
			int c = pp_chrome_row_cover(THM_ROW_ROUNDED, 120, 32, i, j);
			partial += c > 0 && c < 256;
			CHECK_EQ(pp_chrome_row_cover(THM_ROW_ROUNDED, 120, 32, 119 - i, 31 - j), c);
			CHECK_EQ(pp_chrome_row_cover(THM_ROW_ROUNDED, 120, 32, j, i), c); /* symmetric about the diagonal */
		}
	CHECK(partial > 0); /* anti-aliased */
	CHECK_EQ(pp_chrome_row_cover(THM_ROW_ROUNDED, 120, 32, 60, 0), 256);
	CHECK_EQ(pp_chrome_row_cover(THM_ROW_ROUNDED, 120, 32, -1, 5), 0);
	/* Dotted: squares of the line's height, as far apart, from its start. */
	static const int dots2[] = { 1, 1, 0, 0, 1, 1, 0, 0, 1 };
	for (int i = 0; i < 9; i++) CHECK_EQ(pp_chrome_dot(i, 2), dots2[i]);
	CHECK_EQ(pp_chrome_dot(2, 3), 1);
	CHECK_EQ(pp_chrome_dot(3, 3), 0);
	CHECK_EQ(pp_chrome_dot(6, 3), 1);
	CHECK_EQ(pp_chrome_dot(0, 0), 0);
}

static void hangar_parts(void)
{
	pp_chrome_use(NULL);
	pp_chrome_background_use(NULL, 0, 0, 0);
	CHECK(!pp_chrome_has_picture());
	pp_chrome_background();
	CHECK(all_of(0, 0, pp_screen.w, pp_screen.h, ROLE.background));
	CHECK_EQ(pp_chrome_under(10, 10), ROLE.background);
	pp_chrome_bar(0, 0, pp_screen.w, 48);
	CHECK(all_of(0, 0, pp_screen.w, 48, ROLE.panel));
	CHECK_EQ(pp_chrome_title_line_h(3), 3);
	pp_chrome_title_line(0, 0, pp_screen.w, 48, 3);
	CHECK(all_of(0, 45, pp_screen.w, 3, ROLE.title_line) && all_of(0, 0, pp_screen.w, 45, ROLE.panel));
	pp_chrome_row(10, 100, 300, 30);
	CHECK(all_of(10, 100, 300, 30, ROLE.selected_row));
	CHECK(px_at(9, 100) == ROLE.background && px_at(310, 100) == ROLE.background);
	pp_chrome_scroll(700, 100, 4, 50);
	CHECK(all_of(700, 100, 4, 50, ROLE.line));
	pp_chrome_dialog(200, 200, 100, 60); /* no border */
	CHECK(all_of(200, 200, 100, 60, ROLE.panel) && px_at(199, 199) == ROLE.background && px_at(300, 260) == ROLE.background);
	pp_chrome_bar_inside(20, 10, 5, 5);
	CHECK(all_of(20, 10, 5, 5, ROLE.panel));
	pp_chrome_tab_line(100, 160, 90, 3);
	CHECK(all_of(100, 87, 60, 3, ROLE.title_line) && px_at(99, 88) == ROLE.background && px_at(160, 88) == ROLE.background);
	/* Recent games' selection: the selected row's colour at a share over the background, as a mix of the two. */
	pp_chrome_background();
	pp_chrome_ring_over(100, 100, 50, 40, 3, ROLE.selected_row, 256);
	CHECK(all_of(97, 97, 56, 3, ROLE.selected_row) && all_of(97, 100, 3, 40, ROLE.selected_row) && px_at(100, 100) == ROLE.background);
	pp_chrome_background();
	pp_chrome_ring_over(100, 100, 50, 40, 3, 0xFFFFFF, 128);
	const pp_px b = ROLE.background, half = ((0xFF * 128 + ((b >> 16) & 0xFF) * 128) >> 8) << 16 |
	                                     ((0xFF * 128 + ((b >> 8) & 0xFF) * 128) >> 8) << 8 | ((0xFF * 128 + (b & 0xFF) * 128) >> 8);
	CHECK_EQ(px_at(98, 120), half);
}

static void theme_parts(void)
{
	struct pp_thm t;
	thm_hangar(&t, 0);
	t.v[THM_BARS] = THM_BARS_NONE;
	t.v[THM_TITLE_LINE] = THM_LINE_DOTTED;
	t.v[THM_TITLE_LINE_PX] = 2;
	t.v[THM_ROW] = THM_ROW_NOTCHED;
	t.v[THM_BORDER] = 2;
	t.v[THM_SCROLL] = THM_SCROLL_NONE;
	pp_chrome_use(&t);
	/* A 4 x 3 tile of distinct pixels, repeated from the top left. */
	static uint32_t tile[12];
	for (int i = 0; i < 12; i++) tile[i] = 0x100000u * (uint32_t)i + 0x000101u * (uint32_t)(i + 1);
	pp_chrome_background_use(tile, 4, 3, 1);
	CHECK(pp_chrome_has_picture());
	pp_chrome_background();
	int ok = 1;
	for (int y = 0; y < pp_screen.h; y += 7)
		for (int x = 0; x < pp_screen.w; x += 5) ok &= px_at(x, y) == tile[(y % 3) * 4 + x % 4];
	CHECK(ok);
	CHECK_EQ(px_at(pp_screen.w - 1, pp_screen.h - 1), tile[((pp_screen.h - 1) % 3) * 4 + (pp_screen.w - 1) % 4]);
	CHECK_EQ(pp_chrome_under(5, 4), tile[1 * 4 + 1]);
	/* No bars: nothing drawn; the battery's inside shows the background. */
	pp_chrome_bar(0, 0, pp_screen.w, 48);
	CHECK_EQ(px_at(1, 1), tile[1 * 4 + 1]);
	pp_fill(20, 10, 5, 5, 0x123456);
	pp_chrome_bar_inside(20, 10, 5, 5);
	CHECK_EQ(px_at(21, 11), tile[(11 % 3) * 4 + 21 % 4]);
	/* Dotted, 2 px: 2 x 2 squares 2 px apart along the bar's bottom. */
	CHECK_EQ(pp_chrome_title_line_h(3), 2);
	pp_chrome_title_line(0, 0, 40, 48, 3);
	CHECK(px_at(0, 46) == ROLE.title_line && px_at(1, 47) == ROLE.title_line && px_at(2, 46) != ROLE.title_line &&
	      px_at(4, 47) == ROLE.title_line && px_at(0, 45) != ROLE.title_line);
	/* The tab marker in the same style. */
	pp_chrome_background();
	pp_chrome_tab_line(100, 120, 90, 3);
	CHECK(px_at(100, 88) == ROLE.title_line && px_at(102, 88) != ROLE.title_line && px_at(104, 89) == ROLE.title_line);
	/* Notched row: the corners show what was under them. */
	pp_chrome_background();
	pp_chrome_row(10, 100, 300, 30);
	CHECK(px_at(10, 100) == tile[(100 % 3) * 4 + 10 % 4] && px_at(14, 100) == ROLE.selected_row &&
	      px_at(12, 102) == ROLE.selected_row && px_at(11, 102) != ROLE.selected_row && px_at(10, 104) == ROLE.selected_row);
	CHECK(all_of(10, 104, 300, 22, ROLE.selected_row));
	/* No scroll bar. */
	pp_chrome_scroll(700, 100, 4, 50);
	CHECK_EQ(px_at(701, 120), tile[(120 % 3) * 4 + 701 % 4]);
	/* A border of 2 px outside a dialog, in the border role. */
	pp_chrome_dialog(200, 200, 100, 60);
	CHECK(all_of(198, 198, 104, 2, ROLE.border) && all_of(198, 260, 104, 2, ROLE.border) && all_of(198, 200, 2, 60, ROLE.border) &&
	      all_of(300, 200, 2, 60, ROLE.border) && all_of(200, 200, 100, 60, ROLE.panel));
	/* Restoring a part. */
	pp_chrome_restore(198, 198, 10, 10);
	CHECK_EQ(px_at(199, 205), tile[(205 % 3) * 4 + 199 % 4]);
	/* Rounded: an anti-aliased corner over the background, the middle rows whole. */
	t.v[THM_ROW] = THM_ROW_ROUNDED;
	pp_chrome_use(&t);
	pp_fill(0, 300, 200, 40, 0x000000);
	pp_chrome_row(0, 300, 200, 32);
	CHECK(px_at(0, 300) == 0x000000 && all_of(0, 308, 200, 16, ROLE.selected_row) && px_at(100, 300) == ROLE.selected_row);
	/* A picture of the screen's size: one copy; another size is not drawn. */
	static uint32_t pic[720 * 540];
	CHECK(pp_screen.w * pp_screen.h <= 720 * 540);
	for (int i = 0; i < pp_screen.w * pp_screen.h; i++) pic[i] = (uint32_t)i & 0xFFFFFFu;
	t.v[THM_ROW] = THM_ROW_BAR;
	pp_chrome_use(&t);
	pp_chrome_background_use(pic, pp_screen.w, pp_screen.h, 0);
	pp_chrome_background();
	CHECK(px_at(0, 0) == 0 && px_at(5, 1) == (pp_px)(pp_screen.w + 5) && pp_chrome_under(5, 1) == (pp_px)(pp_screen.w + 5));
	pp_chrome_background_use(pic, pp_screen.w - 1, pp_screen.h, 0);
	CHECK(!pp_chrome_has_picture());
	pp_chrome_background();
	CHECK(all_of(0, 0, 10, 10, ROLE.background));
	pp_chrome_use(NULL);
}

void test_chrome(void)
{
	struct pp_roles r;
	pp_roles_hangar(&r);
	r.border = 0xA0B0C0; /* apart from line, so a border shows as itself */
	pp_roles_use(&r);
	shapes();
	hangar_parts();
	theme_parts();
	pp_roles_hangar(&r);
	pp_roles_use(&r);
}
