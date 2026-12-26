/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: software drawing into the frame. */
#ifndef PP_DRAW_H
#define PP_DRAW_H

#include "pp.h"

struct pp_font {
	int w, h;            /* a character's cell as drawn (a wide character's: 2 w x h, from cjk.h) */
	const uint8_t *bits; /* cp 32..255, 2 bytes per row, MSB is the left pixel; h / scale rows of w / scale */
	int scale;           /* each pixel of bits drawn scale x scale */
	const uint8_t *aa;   /* a cell font's glyphs for this w x h cell (cellfont.h), NULL for bits */
	int bw, bh;          /* bits' glyphs when smaller than the cell (centred in it); 0: w / scale x h / scale */
};
/* The text size steps: step 1, body 12 x 24 and title 16 x 32 (Spleen); step 2, body 16 x 32 and title 24 x 48
 * (Spleen's 12 x 24 doubled); step 3, body 24 x 48 (12 x 24 doubled) and title 32 x 64 (16 x 32 doubled). The
 * device's base step (device_facts.h) is Settings > Text size's Normal; the step above it is Large.
 * [step][0] body, [step][1] title. */
enum { PP_STEP_1, PP_STEP_2, PP_STEP_3, PP_STEPS };
extern const struct pp_font pp_fonts[PP_STEPS][2];
/* The fonts in force: step 1's from the start (the first frame and everything before it), another
 * step's after pp_fonts_use. Drawing on the main thread only. */
extern struct pp_font pp_font_body, pp_font_title;
void pp_fonts_use(int step);
/* Settings > Appearance > Font: a cell font (cellfont.h enum pp_font_id, its file mapped now if it has not been tried)
 * draws the text from its glyphs, blended by their coverage over what is under it; PP_FONT_CLASSIC from Spleen's.
 * Returns the font in force (PP_FONT_CLASSIC for a missing or refused file). Main thread. */
int pp_fonts_select(int font);
/* The smaller text of List + preview's synopsis and year, beside the step's body font: 10 x 20 at step 1, 12 x 24 at
 * step 2, 20 x 40 at step 3, in the font in force (Classic: Spleen's 8 x 16 glyphs, doubled at step 3, centred in the
 * cell); a pixel font's (cellfont.h pixel) is the body font. Its cell's glyphs are looked up on the first call after a
 * change of step or font, never before. Main thread. */
const struct pp_font *pp_font_small(void);
/* The smaller text's cells by step, Classic's glyphs (pp_font_small adds the cell font's): 10 x 20 (Spleen's 8 x 16
 * centred in it), 12 x 24 (the first step's body font), 20 x 40 (Spleen's 8 x 16 doubled, centred). */
extern const struct pp_font pp_fonts_small[PP_STEPS];

/* pp_screen.w x pp_screen.h pixels, row by row (screen.c: allocated when the display opens). */
extern pp_px *pp_frame;

void pp_fill(int x, int y, int w, int h, pp_px c);
/* Draws up to max_cols columns of UTF-8 text, no ellipsis (a wide character that would cross max_cols is left out).
 * Returns where it stopped. */
const char *pp_text_n(const struct pp_font *f, int x, int y, int max_cols, const char *s, size_t bytes, pp_px c);
void pp_text(const struct pp_font *f, int x, int y, const char *s, pp_px c);
/* Ends with "..." if it does not fit in max_cols. Returns 1 if it was cut. */
int pp_text_fit(const struct pp_font *f, int x, int y, int max_cols, const char *s, size_t bytes, pp_px c);
/* Draws the text from x (left of x0 where it starts further left), only its pixels in x0..x1-1. */
void pp_text_clip(const struct pp_font *f, int x, int y, int x0, int x1, const char *s, size_t bytes, pp_px c);
/* Draws the text from (x, y) as pp_text does, only its pixels in rows y0..y1-1 (a line scrolled half out of a box). */
void pp_text_rows(const struct pp_font *f, int x, int y, int y0, int y1, const char *s, size_t bytes, pp_px c);
/* The columns UTF-8 text takes on screen: what every layout rule and centring counts (never strlen, which counts bytes:
 * an accented letter is two). One column a code point, two for a wide one (cjk.h pp_cp_wide: CJK), drawn or not.
 * pp_text_cols: of a NUL-terminated string. */
size_t pp_utf8_cols(const char *s, size_t bytes);
size_t pp_text_cols(const char *s);
/* Where text of bytes bytes breaks for a first line of at most cols columns: the bytes of that line, 0 when it cannot
 * break there; *next (when not NULL), where the second line starts. It breaks at the last space that leaves a line
 * that fits (the space dropped), or between two characters either of which is wide (Chinese has no spaces), unless
 * the second is a mark that may not start a line (，。、：！？）」 and the like) or the first one that may not end it
 * (（「 and the like). Text without wide characters breaks only at spaces. */
size_t pp_text_break(const char *s, size_t bytes, size_t cols, size_t *next);
/* Host tests: each distinct text drawn, once, as a line of the file PP_TEXT_TRACE names (tests/layout_tour.py
 * --untranslated). Not in a device build. */
#ifdef PP_HOST
void pp_text_trace(const char *s, size_t bytes);
#else
#define pp_text_trace(s, bytes) ((void)0)
#endif

/* A selected list row's name too long for its room (games, Files, Wi-Fi networks, a Settings value).
 * It shows cut as pp_text_fit does; after a second on it the name scrolls left a few columns a
 * second, rests a second at its end, comes back to the start, rests a second, and again. One row at
 * a time: the one drawn in the last full frame.
 *   pp_marquee_begin: a full frame starts at now; no row scrolls unless drawn again in it.
 *   pp_marquee_text: as pp_text_fit in the body font, on the row's colour bg; a cut name scrolls.
 *   pp_marquee_hide: something covers the row in this frame (a dialog): it stays still.
 *   pp_marquee_restart: a key: the name goes back to the start and waits a second again.
 *   pp_marquee_due: when the name next moves, UINT64_MAX when it does not.
 *   pp_marquee_step: at now, redraws only the name's area in pp_frame where it moved, and says where
 *   (1), or 0. Host: still at the start unless PP_FAKE_MARQUEE_MS gives a time on it, or is "real". */
void pp_marquee_begin(uint64_t now);
int pp_marquee_text(int x, int y, int cols, const char *s, size_t bytes, pp_px fg, pp_px bg);
void pp_marquee_hide(void);
void pp_marquee_restart(void);
uint64_t pp_marquee_due(void);
int pp_marquee_step(uint64_t now, int *x, int *y, int *w, int *h);
/* Whether the menu's fonts have every character of s (n bytes): a wide one is looked up in the glyph file (cjk.h). Any
 * thread. */
int pp_text_drawable(const char *s, size_t n);
/* Next code point. Bad bytes come back as '?', one byte at a time. */
uint32_t pp_utf8_next(const char **p, const char *end);

#endif
