/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: the title bar's logo (logo.h): its outline for a bar's colour, its scale beside a title font, what it
 * draws at a scale, and the bar's colour under it (chrome.h pp_chrome_bar_colour) with filled bars and with none. */
#include "chrome.h"
#include "draw.h"
#include "logo.h"
#include "themev2.h"
#include "ui_colours.h"
#include "unit.h"

static pp_px px_at(int x, int y) { return pp_frame[(size_t)y * (size_t)pp_screen.w + (size_t)x]; }

static void variants(void)
{
	/* Hangar's and Art Book Next's bars, black: the grey outline; Pixel's and Cart's backgrounds, white: indigo. */
	CHECK_EQ(pp_logo_variant_for(0x1B1F27), PP_LOGO_ON_DARK);
	CHECK_EQ(pp_logo_variant_for(0x111111), PP_LOGO_ON_DARK);
	CHECK_EQ(pp_logo_variant_for(0x000000), PP_LOGO_ON_DARK);
	CHECK_EQ(pp_logo_variant_for(0xF1E7D4), PP_LOGO_ON_LIGHT);
	CHECK_EQ(pp_logo_variant_for(0xBAB3AC), PP_LOGO_ON_LIGHT);
	CHECK_EQ(pp_logo_variant_for(0xFFFFFF), PP_LOGO_ON_LIGHT);
	/* Mid grey: the indigo outline stands out more. */
	CHECK_EQ(pp_logo_variant_for(0x808080), PP_LOGO_ON_LIGHT);
}

static void scales(void)
{
	/* The cell title fonts in their bars (above the title line): steps 1, 2 and 3. */
	CHECK_EQ(pp_logo_scale(32, 45), 2);
	CHECK_EQ(pp_logo_scale(48, 61), 3);
	CHECK_EQ(pp_logo_scale(64, 77), 4);
	/* A small theme font: 1. A bar too low for the font's scale: the scale that leaves 2 px above and below. */
	CHECK_EQ(pp_logo_scale(12, 45), 1);
	CHECK_EQ(pp_logo_scale(64, 40), 2);
	CHECK_EQ(pp_logo_scale(64, 10), 1);
}

static void drawing(void)
{
	pp_fill(0, 0, pp_screen.w, pp_screen.h, 0x123456);
	pp_logo_draw(10, 20, 2, PP_LOGO_ON_LIGHT);
	int drawn = 0, ok = 1;
	for (int j = 0; j < PP_LOGO_H; j++)
		for (int i = 0; i < PP_LOGO_W; i++) {
			pp_px c;
			const int on = pp_logo_cell(i, j, PP_LOGO_ON_LIGHT, &c);
			drawn += on;
			for (int k = 0; k < 4; k++) ok &= px_at(10 + 2 * i + k % 2, 20 + 2 * j + k / 2) == (on ? c : 0x123456);
		}
	CHECK(ok);
	CHECK(drawn > 0);
	/* Its top right is the outline, in each variant's colour. */
	pp_px c;
	CHECK(pp_logo_cell(PP_LOGO_W - 1, 0, PP_LOGO_ON_LIGHT, &c) && c == 0x2B1A55);
	CHECK(pp_logo_cell(PP_LOGO_W - 1, 0, PP_LOGO_ON_DARK, &c) && c == 0x8B95A5);
	CHECK(!pp_logo_cell(0, 0, PP_LOGO_ON_DARK, &c) && !pp_logo_cell(PP_LOGO_W, 0, PP_LOGO_ON_DARK, &c));
	CHECK(px_at(10 + 2 * PP_LOGO_W, 20) == 0x123456);
}

static void bar_colour(void)
{
	struct pp_thm t;
	thm_hangar(&t, 0);
	pp_chrome_use(&t);
	CHECK_EQ(pp_chrome_logo(), THM_LOGO_ON);
	CHECK_EQ(pp_chrome_bar_colour(0, 0, 40, 34), ROLE.panel);
	/* No bars: the background's mean under the rectangle (a 2 x 1 tile of black and white columns). */
	t.v[THM_BARS] = THM_BARS_NONE;
	t.v[THM_TITLE_LOGO] = THM_LOGO_DARK;
	pp_chrome_use(&t);
	CHECK_EQ(pp_chrome_logo(), THM_LOGO_DARK);
	static uint32_t tile[2] = { 0x000000, 0xFEFEFE };
	pp_chrome_background_use(tile, 2, 1, 1);
	CHECK_EQ(pp_chrome_bar_colour(0, 0, 40, 34), (pp_px)0x7F7F7F);
	/* Clipped to the screen. */
	CHECK_EQ(pp_chrome_bar_colour(pp_screen.w - 1, 0, 40, 34), (pp_px)0xFEFEFE);
	pp_chrome_background_use(NULL, 0, 0, 0);
	CHECK_EQ(pp_chrome_bar_colour(0, 0, 40, 34), ROLE.background);
	pp_chrome_use(NULL);
}

void test_logo(void)
{
	variants();
	scales();
	drawing();
	bar_colour();
}
