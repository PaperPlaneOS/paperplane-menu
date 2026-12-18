/* SPDX-License-Identifier: GPL-3.0-or-later */
/* List + preview's right side (src/features/preview.h): the boxes and their colours, the stars' shape, the year's and
 * the stars' row, the synopsis's lines and scroll. */
#include "draw.h"
#include "layout.h"
#include "media_proto.h"
#include "preview.h"
#include "theme.h"
#include "themev2.h"
#include "unit.h"

/* The lines of text wrapped to cols, joined with "|". */
static void wrapped(const char *text, int cols, char *out, size_t cap)
{
	uint32_t s[64], l[64];
	int n = pv_wrap(text, strlen(text), cols, s, l, 64);
	size_t o = 0;
	out[0] = 0;
	for (int i = 0; i < n && o < cap; i++) o += (size_t)snprintf(out + o, cap - o, "%s%.*s", i ? "|" : "", (int)l[i], text + s[i]);
}

void test_preview_wrap(void)
{
	char out[512];
	wrapped("A short one.", 20, out, sizeof out);
	CHECK_STR(out, "A short one.");
	wrapped("The quick brown fox jumps over the lazy dog.", 12, out, sizeof out);
	CHECK_STR(out, "The quick|brown fox|jumps over|the lazy|dog.");
	wrapped("One.\n\nTwo after an empty line.", 12, out, sizeof out);
	CHECK_STR(out, "One.||Two after an|empty line.");
	wrapped("Supercalifragilistic word", 8, out, sizeof out); /* no space to break at: cut at the columns */
	CHECK_STR(out, "Supercal|ifragili|stic|word");
	/* Chinese: two columns a character, a break between any two, never before a closing mark. */
	wrapped("\xe6\x9e\x97\xe5\x85\x8b\xe5\x9c\xa8\xe6\x97\x85\xe9\x80\x94\xe3\x80\x82\xe5\xa5\xbd", 10, out, sizeof out);
	CHECK_STR(out, "\xe6\x9e\x97\xe5\x85\x8b\xe5\x9c\xa8\xe6\x97\x85|\xe9\x80\x94\xe3\x80\x82\xe5\xa5\xbd");
	wrapped("", 10, out, sizeof out);
	CHECK_STR(out, "");
	uint32_t s[4], l[4];
	CHECK_EQ(pv_wrap("a b c d e f g h", 15, 1, s, l, 4), 4); /* at most max lines */
}

void test_preview_scroll(void)
{
	/* 48 px over at 16 px a second: 2 s at rest, 3 s scrolling, 2 s at the end, then again. */
	CHECK_EQ(pv_syn_offset(0, 48, 16), 0);
	CHECK_EQ(pv_syn_offset(PV_SYN_WAIT_MS - 1, 48, 16), 0);
	CHECK_EQ(pv_syn_offset(PV_SYN_WAIT_MS + 1000, 48, 16), 16);
	CHECK_EQ(pv_syn_offset(PV_SYN_WAIT_MS + 2999, 48, 16), 47);
	CHECK_EQ(pv_syn_offset(PV_SYN_WAIT_MS + 3000, 48, 16), 48);
	CHECK_EQ(pv_syn_offset(PV_SYN_WAIT_MS + 3000 + PV_SYN_END_MS - 1, 48, 16), 48);
	CHECK_EQ(pv_syn_offset(PV_SYN_WAIT_MS + 3000 + PV_SYN_END_MS, 48, 16), 0);
	CHECK_EQ(pv_syn_offset(2 * (PV_SYN_WAIT_MS + 3000 + PV_SYN_END_MS) + PV_SYN_WAIT_MS + 500, 48, 16), 8);
	CHECK_EQ(pv_syn_offset(100000, 0, 16), 0);  /* it fits: never moves */
	CHECK_EQ(pv_syn_offset(100000, -5, 16), 0);
}

void test_preview_star(void)
{
	/* An 18 px star: its top point on the middle column, its middle filled, its corners empty, symmetric. */
	CHECK(pv_star_cover(18, 8, 0) > 0 || pv_star_cover(18, 9, 0) > 0);
	CHECK_EQ(pv_star_cover(18, 9, 9), 256);
	CHECK_EQ(pv_star_cover(18, 0, 0), 0);
	CHECK_EQ(pv_star_cover(18, 17, 0), 0);
	CHECK_EQ(pv_star_cover(18, 9, 17), 0); /* between the lower points */
	CHECK(pv_star_cover(18, 0, 7) > 0 && pv_star_cover(18, 17, 7) > 0); /* the side points */
	for (int y = 0; y < 18; y++)
		for (int x = 0; x < 9; x++) CHECK_EQ(pv_star_cover(18, x, y), pv_star_cover(18, 17 - x, y));
	CHECK_EQ(pv_star_cover(18, -1, 5), 0);
	CHECK_EQ(pv_star_cover(18, 18, 5), 0);
}

void test_preview_boxes(void)
{
	struct pp_layout l;
	pp_layout_make(&pp_layout_style_default, 720, 480, &l);
	struct pv_boxes b;
	struct pp_roles roles;
	pp_roles_hangar(&roles);
	pp_fonts_use(PP_STEP_1);
	pv_boxes(&l, NULL, &roles, &b);
	/* The view's own: the art in the preview's top half, the stars under it, the synopsis to the bottom. */
	CHECK(b.art.x == l.art.x && b.art.y == l.art.y && b.art.w == l.art.w && b.art.h == l.art.h);
	CHECK(b.art_on && b.rating_on && b.year_on && b.synopsis_on);
	CHECK(b.text == pp_font_small() && b.text->h == 20 && l.rating.h == 20); /* the smaller text, its row one line of it */
	CHECK_EQ(l.preview.x, 412);
	CHECK_EQ(l.preview.w, 300);
	CHECK_EQ(l.art.h, l.preview.h / 2);
	CHECK(l.rating.y >= l.art.y + l.art.h && l.synopsis.y >= l.rating.y + l.rating.h);
	CHECK_EQ(l.synopsis.y + l.synopsis.h, l.preview.y + l.preview.h);
	/* The view's colours: gold stars, empty ones in line, the synopsis and the year a fifth of the way from text to
	 * background; each readable (4.5:1 text, 3:1 stars) on every Background palette and a light and a dark theme. */
	CHECK(b.rating_on_colour == 0xF5C518 && b.rating_off_colour == roles.line);
	CHECK(b.synopsis_colour == pp_mix(roles.text, roles.background, 200) && b.year_colour == b.synopsis_colour);
	CHECK_EQ(pp_rating_gold(0xFFFFFF), 0xB07800);
	for (int i = 0; i < PP_BG_COUNT + 2; i++) {
		const struct pp_roles *p = i < PP_BG_COUNT ? &pp_palettes[i].r : NULL;
		const pp_px bg = p ? p->background : i == PP_BG_COUNT ? 0xF1E7D4 : 0xBAB3AC;
		const pp_px text = p ? p->text : i == PP_BG_COUNT ? 0x1D1916 : 0x2B2520;
		CHECK(pp_contrast(pp_rating_gold(bg), bg) >= 3.0);
		CHECK(pp_contrast(pp_synopsis_colour(text, bg), bg) >= 4.5 && pp_synopsis_colour(text, bg) != text);
	}
	/* Placed by a theme: shares of the preview; the art at most the helper's picture, centred; rgb colours. */
	struct pp_thm t;
	thm_hangar(&t, 0);
	t.v[THM_LP_ART_PLACED] = 1;
	t.v[THM_LP_ART_X] = 0;
	t.v[THM_LP_ART_Y] = 0;
	t.v[THM_LP_ART_W] = THM_MILLION;
	t.v[THM_LP_ART_H] = THM_MILLION;
	t.v[THM_LP_SYNOPSIS_PLACED] = 1;
	t.v[THM_LP_SYNOPSIS_X] = 500000;
	t.v[THM_LP_SYNOPSIS_Y] = 250000;
	t.v[THM_LP_SYNOPSIS_W] = 500000;
	t.v[THM_LP_SYNOPSIS_H] = 750000;
	t.v[THM_LP_RATING_VISIBLE] = 0;
	t.v[THM_LP_SYNOPSIS_COLOUR] = THM_COLOUR_RGB | 0x123456;
	pp_layout_make(&pp_layout_style_default, 960, 720, &l);
	pv_boxes(&l, &t, &roles, &b);
	CHECK_EQ(b.art.w, MEDIA_MAX_W);
	CHECK_EQ(b.art.h, MEDIA_MAX_H);
	CHECK_EQ(b.art.x, l.preview.x + (l.preview.w - MEDIA_MAX_W) / 2);
	CHECK_EQ(b.synopsis.x, l.preview.x + l.preview.w / 2);
	CHECK_EQ(b.synopsis.y, l.preview.y + l.preview.h / 4);
	CHECK(b.synopsis.y + b.synopsis.h <= l.preview.y + l.preview.h);
	CHECK(!b.rating_on && b.synopsis_colour == 0x123456);
	/* The body font for the synopsis and the year: the view's row a body line high, the synopsis that much lower. */
	thm_hangar(&t, 0);
	t.v[THM_LP_SYNOPSIS_SIZE] = THM_TEXT_SIZE_BODY;
	t.v[THM_LP_YEAR_VISIBLE] = 0;
	t.v[THM_LP_YEAR_COLOUR] = THM_COLOUR_RGB | 0x654321;
	pp_layout_make(&pp_layout_style_default, 720, 480, &l);
	pv_boxes(&l, &t, &roles, &b);
	CHECK(b.text == &pp_font_body && b.rating.h == 24 && b.synopsis.y == l.synopsis.y + 4);
	CHECK(b.synopsis.y + b.synopsis.h == l.synopsis.y + l.synopsis.h);
	CHECK(!b.year_on && b.year_colour == 0x654321);
}

/* The columns of row y between x0 and x1 that are not c. */
static int inked_cols(int y0, int y1, int x0, int x1, pp_px c, int *first, int *last)
{
	int n = 0;
	*first = -1;
	*last = -1;
	for (int x = x0; x < x1; x++) {
		int ink = 0;
		for (int y = y0; y < y1 && !ink; y++) ink = pp_frame[y * pp_screen.w + x] != c;
		if (!ink) continue;
		if (*first < 0) *first = x;
		*last = x;
		n++;
	}
	return n;
}

void test_preview_rating_row(void)
{
	struct pp_layout l;
	struct pp_roles roles;
	struct pv_boxes b;
	pp_roles_hangar(&roles);
	pp_fonts_use(PP_STEP_1);
	pp_layout_make(&pp_layout_style_default, 720, 480, &l);
	pv_boxes(&l, NULL, &roles, &b);
	const struct pp_rect *r = &b.rating;
	const int y0 = r->y, y1 = r->y + r->h, x0 = r->x, x1 = r->x + r->w;
	int first, last;
	/* Stars alone: from the row's left, nine tenths of its height; gold where filled. */
	pp_fill(0, 0, pp_screen.w, pp_screen.h, 0);
	pv_rating_row(&b, 0, 10);
	CHECK(inked_cols(y0, y1, x0, x1, 0, &first, &last) > 0);
	CHECK(first >= x0 && first <= x0 + 1 && last - first + 1 <= pv_stars_w(18));
	const int stars_only = last;
	/* The year alone: four digits of the smaller text, nothing after them. */
	pp_fill(0, 0, pp_screen.w, pp_screen.h, 0);
	pv_rating_row(&b, 1995, -1);
	CHECK(inked_cols(y0, y1, x0, x1, 0, &first, &last) > 0);
	CHECK(first >= x0 && last < x0 + 4 * b.text->w);
	/* Both: the year, a dot a column after it, the stars a column after the dot; the whole row wider. */
	pp_fill(0, 0, pp_screen.w, pp_screen.h, 0);
	pv_rating_row(&b, 1995, 7);
	inked_cols(y0, y1, x0, x1, 0, &first, &last);
	CHECK(last > stars_only);
	int f2, l2;
	CHECK_EQ(inked_cols(y0, y1, x0 + 4 * b.text->w, x0 + 5 * b.text->w, 0, &f2, &l2), 0); /* the space before the dot */
	CHECK(inked_cols(y0, y1, x0 + 5 * b.text->w, x0 + 5 * b.text->w + 4, 0, &f2, &l2) > 0); /* the dot */
	CHECK_EQ(inked_cols(y0, y1, x0 + 5 * b.text->w + 4, x0 + 6 * b.text->w + 4, 0, &f2, &l2), 0); /* the space after it */
	/* Neither: nothing; a hidden year: the stars alone. */
	pp_fill(0, 0, pp_screen.w, pp_screen.h, 0);
	pv_rating_row(&b, 0, -1);
	CHECK_EQ(inked_cols(y0, y1, x0, x1, 0, &first, &last), 0);
	b.year_on = 0;
	pv_rating_row(&b, 1995, 10);
	inked_cols(y0, y1, x0, x1, 0, &first, &last);
	CHECK_EQ(last, stars_only);
	/* Right-aligned: the row ends at the box's right. */
	b.year_on = 1;
	b.rating_align = THM_ALIGN_RIGHT;
	pp_fill(0, 0, pp_screen.w, pp_screen.h, 0);
	pv_rating_row(&b, 1995, 10);
	inked_cols(y0, y1, x0, x1, 0, &first, &last);
	CHECK(last >= x1 - 2 && last < x1);
}

void test_preview_synopsis_timing(void)
{
	/* A box of 10 columns and two lines; five lines of text: 3 lines (72 px) over, at 16 px a second. */
	const struct pp_rect r = { 20, 20, 10 * pp_font_body.w, 2 * pp_font_body.h };
	const char *text = "aaaa bbbb cccc dddd eeee ffff gggg hhhh iiii"; /* five lines of 10 columns */
	static const int dir_a, dir_b;
	int x, y, w, h;
	CHECK_EQ(pp_font_body.h, 24);
	pv_syn_begin(1000);
	pv_syn_draw(&r, &pp_font_body, &dir_a, 0, text, strlen(text), 0xFFFFFF);
	CHECK_EQ(pv_syn_due(), 1000 + PV_SYN_WAIT_MS); /* at rest after the selection's move */
	CHECK_EQ(pv_syn_step(2999, &x, &y, &w, &h), 0);
	CHECK_EQ(pv_syn_step(1000 + PV_SYN_WAIT_MS + 63, &x, &y, &w, &h), 1); /* the first pixel up */
	CHECK(x == r.x && y == r.y && w == r.w && h == r.h);
	/* Drawn again with the same selection: the scroll goes on. */
	pv_syn_begin(3100);
	pv_syn_draw(&r, &pp_font_body, &dir_a, 0, text, strlen(text), 0xFFFFFF);
	CHECK(pv_syn_due() > 3100 && pv_syn_due() < 3100 + PV_SYN_WAIT_MS);
	/* The selection moved: at rest again, from the top. */
	pv_syn_begin(3200);
	pv_syn_draw(&r, &pp_font_body, &dir_a, 1, text, strlen(text), 0xFFFFFF);
	CHECK_EQ(pv_syn_due(), 3200 + PV_SYN_WAIT_MS);
	pv_syn_begin(3300);
	pv_syn_draw(&r, &pp_font_body, &dir_b, 1, text, strlen(text), 0xFFFFFF); /* another folder, the same place */
	CHECK_EQ(pv_syn_due(), 3300 + PV_SYN_WAIT_MS);
	/* Its end after 4.5 s of scrolling, a rest there, then the top again and the rest before it. */
	const uint64_t end = 3300 + PV_SYN_WAIT_MS + 4500;
	CHECK_EQ(pv_syn_step(end, &x, &y, &w, &h), 1);
	CHECK_EQ(pv_syn_due(), end + PV_SYN_END_MS);
	CHECK_EQ(pv_syn_step(end + PV_SYN_END_MS - 1, &x, &y, &w, &h), 0);
	CHECK_EQ(pv_syn_step(end + PV_SYN_END_MS, &x, &y, &w, &h), 1);
	CHECK_EQ(pv_syn_due(), end + PV_SYN_END_MS + PV_SYN_WAIT_MS);
	/* Covered by a dialog: still; a text that fits: never moves; none: nothing. */
	pv_syn_hide();
	CHECK_EQ(pv_syn_due(), UINT64_MAX);
	CHECK_EQ(pv_syn_step(UINT64_MAX - 1, &x, &y, &w, &h), 0);
	pv_syn_begin(20000);
	pv_syn_draw(&r, &pp_font_body, &dir_a, 2, "short", 5, 0xFFFFFF);
	CHECK_EQ(pv_syn_due(), UINT64_MAX);
	pv_syn_begin(21000);
	pv_syn_draw(&r, &pp_font_body, &dir_a, 3, NULL, 0, 0xFFFFFF);
	CHECK_EQ(pv_syn_due(), UINT64_MAX);
	/* Its text arriving later: only its box drawn. */
	CHECK_EQ(pv_syn_redraw(text, strlen(text), &x, &y, &w, &h), 1);
	CHECK(x == r.x && y == r.y && w == r.w && h == r.h);
	CHECK_EQ(pv_syn_due(), 21000 + PV_SYN_WAIT_MS);
	pv_syn_hide();
	CHECK_EQ(pv_syn_redraw(text, strlen(text), &x, &y, &w, &h), 0);
}
