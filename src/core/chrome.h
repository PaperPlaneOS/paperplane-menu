/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: chrome, the parts every screen shares: the background (a theme's picture or tile, or the background
 * role's colour), the title bar and the footer, the title line along the bottom of the title bar, the selected row,
 * the border round List + preview's box art, dialogs and Recent games' pictures, and the scroll bar. Every screen draws them
 * through here, so one place reads a theme's chrome values (themev2.h THM_BARS, THM_TITLE_LINE, THM_TITLE_LINE_PX,
 * THM_ROW, THM_BORDER, THM_SCROLL). A theme styles chrome, never moves it: every part keeps the rectangle the screen
 * gives it. Hangar's values draw exactly what the screens drew before (plain fills). Colours are the roles in force
 * (ui_colours.h ROLE). Not used by the first frame, Starting, Resuming or the launch's fade. Main thread. */
#ifndef PP_CHROME_H
#define PP_CHROME_H

#include <stdint.h>

#include "pp.h"

struct pp_thm;

/* The chrome values in force: a theme's (its pack's values), or Hangar's (t NULL). Kept until the next call. */
void pp_chrome_use(const struct pp_thm *t);
/* The background picture in force: w x h pixels (0x00RRGGBB, opaque), a full-screen picture (tile 0: drawn only when
 * it is the screen's size) or a tile repeated from the top left (tile 1); px NULL: none, the background role's colour.
 * px stays the caller's and must live until the next call. */
void pp_chrome_background_use(const uint32_t *px, int w, int h, int tile);
/* 1 when a background picture or tile is in force (pp_chrome_background copies it). */
int pp_chrome_has_picture(void);
/* The background picture or tile in force (as pp_chrome_background_use gave it: w x h, *tile), or NULL. */
const uint32_t *pp_chrome_picture(int *w, int *h, int *tile);

/* The whole frame's first layer: the picture or tile, else the background role's colour. */
void pp_chrome_background(void);
/* The background again over a rectangle (clipped to the screen): what pp_chrome_background put there. */
void pp_chrome_restore(int x, int y, int w, int h);
/* The background's pixel at (x, y), inside the screen. */
pp_px pp_chrome_under(int x, int y);

/* A title bar or footer: the panel role's fill (chrome.bars filled), or nothing (none: text on the background). */
void pp_chrome_bar(int x, int y, int w, int h);
/* What a part of an icon on a bar shows as the bar's colour (the battery's inside): the panel role (filled), or the
 * background under it (none). */
void pp_chrome_bar_inside(int x, int y, int w, int h);
/* The bar's colour over a rectangle: the panel role (filled), or the background's mean under it (none). */
pp_px pp_chrome_bar_colour(int x, int y, int w, int h);
/* The title line's height: the theme's, or layout_h (the layout's accent rule) when the theme leaves it to the layout;
 * 0 when the theme has none. */
int pp_chrome_title_line_h(int layout_h);
/* The title line along the bottom of a title bar (x, y, w, h), in the title_line role: solid, dotted (squares of the
 * line's height, as far apart, from x) or none. layout_h: the layout's accent rule height. */
void pp_chrome_title_line(int x, int y, int w, int h, int layout_h);
/* The marker under Settings' tab on show, from x0 to x1 with its bottom at y1: the title line's style and height
 * (a theme without a title line keeps the marker solid: it says which tab shows). */
void pp_chrome_tab_line(int x0, int x1, int y1, int layout_h);
/* A selected row (lists, Settings, the pickers' rows, Files' actions) in the selected_row role: a bar, rounded
 * (radius a quarter of the row's height, anti-aliased over what is under it) or notched (its corner pixels cut in two
 * 2-px steps). */
void pp_chrome_row(int x, int y, int w, int h);
/* A scroll bar's thumb in the line role, or nothing (chrome.scroll none). */
void pp_chrome_scroll(int x, int y, int w, int h);
/* The theme's title.logo: THM_LOGO_*. */
int pp_chrome_logo(void);
/* The theme's border's width (chrome.border px, 0-4). */
int pp_chrome_border_px(void);
/* The theme's border (chrome.border px, 0-4) outside a rectangle, in the border role; nothing at 0. */
void pp_chrome_border(int x, int y, int w, int h);
/* A dialog's box: its border, then its panel fill. */
void pp_chrome_dialog(int x, int y, int w, int h);
/* c at share k (0..256) over each pixel of a rectangle's ring of t px outside it (Recent games' selection, fading in
 * over the background or the theme's border). */
void pp_chrome_ring_over(int x, int y, int w, int h, int t, pp_px c, unsigned k);

/* Pure, for tests. The coverage (0..256) of pixel (i, j) of a w x h selected row of shape (THM_ROW_*). */
int pp_chrome_row_cover(int shape, int w, int h, int i, int j);
/* Whether column i (from the line's start) of a dotted line of height h is inside one of its squares. */
int pp_chrome_dot(int i, int h);

#endif
