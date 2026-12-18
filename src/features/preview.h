/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: List + preview's right side, the preview (layout.h pp_layout.preview), after Art Book Next: on the
 * screen's background, no pane of its own; the box art or the clip in the art area, then one row with the release year,
 * a dot and the rating as five stars ("1995 · ★★★★★"), then the synopsis. A theme may hide each part or place it in the
 * preview (themev2.h THM_LP_*); the parts' boxes are worked out here from the layout in force and the theme's values.
 * The year and the synopsis are in the smaller text (draw.h pp_font_small) unless the theme asks for the body font.
 *
 * The synopsis is wrapped to its box (pp_text_break: spaces, and between wide characters). One too
 * long for its box scrolls by itself: it rests PV_SYN_WAIT_MS after the selection last moved, scrolls up at
 * two thirds of a line a second until its last line is at the box's bottom, rests PV_SYN_END_MS there, and starts
 * again from the top; a selection that moves starts it again. Between full frames only its box is drawn again
 * (pv_syn_step), as the marquee does for a cut name (draw.h). Main thread. */
#ifndef PP_PREVIEW_H
#define PP_PREVIEW_H

#include <stddef.h>
#include <stdint.h>

#include "pp.h"

struct pp_font;
struct pp_layout;
struct pp_roles;
struct pp_thm;

#define PV_SYN_WAIT_MS 2000
#define PV_SYN_END_MS 2000

/* The parts' boxes, and which are shown. */
struct pv_boxes {
	struct pp_rect area, art, rating, synopsis;
	int art_on, rating_on, year_on, synopsis_on;
	int rating_align;            /* THM_ALIGN_*: the year and the stars in their row */
	pp_px rating_on_colour, rating_off_colour, year_colour, synopsis_colour;
	const struct pp_font *text;  /* the year's and the synopsis's */
};
/* The boxes for layout l and the theme's values t (NULL: the view's own everywhere), with the roles in force r for the
 * colours the theme leaves to the view: filled stars gold (theme.h pp_rating_gold), empty ones in line, the synopsis
 * and the year in a dimmer text (pp_synopsis_colour). A placed box is clipped to the preview; the art area to the
 * helper's largest picture too. */
void pv_boxes(const struct pp_layout *l, const struct pp_thm *t, const struct pp_roles *r, struct pv_boxes *b);

/* The rating's row in b's rating box: the year (0: none) in b's text, a dot, then five stars for half (0..10 half stars,
 * -1: none), each nine tenths as high as the box (less where they would not fit its width), a quarter of a star apart;
 * the whole aligned in the box. The dot only between a year and stars; a part the theme hides is left out. */
void pv_rating_row(const struct pv_boxes *b, int year, int half);
/* Five stars for half (0..10 half stars) of size px from (x, y): a quarter of a star apart; filled ones in on, empty
 * ones in off, a half star's left half filled. Anti-aliased over what is there. */
void pv_stars(int x, int y, int size, int half, pp_px on, pp_px off);
/* The width of five stars of size px and their gaps. */
int pv_stars_w(int size);
/* The coverage (0..256) of pixel (x, y) of a star size x size px. Pure. */
int pv_star_cover(int size, int x, int y);

/* A full frame starts at now: no synopsis steps unless one is drawn again in it. */
void pv_syn_begin(uint64_t now);
/* The selected game's synopsis (text, len bytes; NULL for none) in box r, font f and colour c, for the selection key
 * (the folder and the entry: a change starts its wait again). Drawn at its place at now. */
void pv_syn_draw(const struct pp_rect *r, const struct pp_font *f, const void *dir, int index, const char *text, size_t len,
                 pp_px c);
/* Something covers the synopsis in this frame (a dialog): it stays still. */
void pv_syn_hide(void);
/* When the synopsis next moves, UINT64_MAX when it does not. */
uint64_t pv_syn_due(void);
/* At now, draws only the synopsis's box again where it moved, and says where (1), or 0. */
int pv_syn_step(uint64_t now, int *x, int *y, int *w, int *h);
/* The synopsis's box is drawn again as it is now (its text arrived): where (1), or 0 when none is on screen. */
int pv_syn_redraw(const char *text, size_t len, int *x, int *y, int *w, int *h);
/* The scroll's offset in px at elapsed ms since the selection moved, for a text over px taller than its box and a
 * speed of speed px a second. Pure. */
int pv_syn_offset(uint64_t elapsed, int over, int speed);
/* The lines text wraps to in cols columns: each line's start and bytes into starts and lens (at most max), their
 * count. Pure. */
int pv_wrap(const char *text, size_t len, int cols, uint32_t *starts, uint32_t *lens, int max);

#endif
