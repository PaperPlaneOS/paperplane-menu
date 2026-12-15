/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: drawing for the Art Book Next systems screen (src/features/carousel.h): anti-aliased text from
 * glyph atlases, premultiplied pictures, translucent bars. Everything draws into pp_frame at the
 * screen's size (pp.h pp_screen); nothing here runs before the first frame, or at all with a Hangar
 * theme. The files are made at build time (scripts/build_theme.py; formats in scripts/theme/). */
#ifndef PP_GFX_H
#define PP_GFX_H

#include <stddef.h>
#include <stdint.h>

#include "pp.h"

/* Code points 32..255 (a PPFONT1 atlas), and the wide characters of a PPFONT2 atlas given as its wide (the carousel's
 * Chinese texts); anything else draws as '?' ("…" as '.'). */
#define PP_AA_FIRST 32
#define PP_AA_COUNT 224
#define PP_AA_MAX_LISTED 4096

struct pp_aaglyph { uint32_t off; int16_t w, h, bx, by, adv; };
struct pp_aafont {
	int px, ascent, descent, line_h;
	struct pp_aaglyph g[PP_AA_COUNT]; /* PPFONT1's; all empty in a PPFONT2 atlas */
	uint8_t *cov;     /* coverage, 8 bits a pixel */
	size_t cov_len;
	int nlisted;      /* PPFONT2: its glyphs, by rising code point */
	uint32_t *listed_cp;
	struct pp_aaglyph *listed;
	const struct pp_aafont *wide; /* set by the user of a PPFONT1 atlas: where its text's wide characters come from */
};

/* A picture: premultiplied 0xAARRGGBB, w x h, with each row's first and last visible pixel; opaque: every pixel's
 * alpha 255 (pp_img_from). core: NULL, or each row's run of whole pixels (pp_img_core), copied without a blend. */
struct pp_img { int w, h; uint32_t *px; int16_t *span; int opaque; int16_t *core; };

/* A PPFONT1, PPFONT2 or PPIMGZ1 item's len bytes (scripts/theme/ppfont.c, ppimg.c; read from the theme's pack,
 * themepack.h) decoded. 0, or -1 (none, damaged, too big): then nothing is held. b stays the caller's.
 * Any thread. */
int pp_aafont_from(struct pp_aafont *f, const uint8_t *b, size_t len);
void pp_aafont_free(struct pp_aafont *f);
int pp_img_from(struct pp_img *img, const uint8_t *b, size_t len);
void pp_img_free(struct pp_img *img);
/* src scaled down to dw x dh: an area average (premultiplied: every channel alike; an opaque picture stays opaque), or
 * with nearest the nearest pixel; its rows' spans as pp_img_from keeps them. 0, or -1 (no memory: dst empty). */
int pp_img_scale(const struct pp_img *src, int dw, int dh, int nearest, struct pp_img *dst);
/* For a picture with alpha drawn often at full opacity (a cover with clear corners, a disc): each row's run of whole
 * pixels from the first one (lo..hi, hi exclusive; lo == hi none), so that pp_img_over copies it and blends only the
 * rest of the row. Nothing for an opaque picture. 0, or -1 (no memory: the picture is unchanged). */
int pp_img_core(struct pp_img *img);

/* Source-over at (x, y) with an overall opacity 0..256 (256 and 255 both whole). Clipped to the screen. */
void pp_img_over(const struct pp_img *img, int x, int y, int opacity);
/* The same in columns [cx0, cx1) of the screen only (pp_img_over: all of them); any thread, for parts drawn at once
 * (bands.h). */
void pp_img_over_cols(const struct pp_img *img, int x, int y, int opacity, int cx0, int cx1);
/* An opaque picture of the screen's size as the whole frame (a copy, no blend): 0, or -1 (another size, or not
 * opaque: nothing drawn). */
int pp_img_cover(const struct pp_img *img);
/* A rectangle of colour c at opacity 0..256 over the frame. */
void pp_shade(int x, int y, int w, int h, pp_px c, int opacity);

/* Whether every character of s has a glyph: a wide one (cjk.h pp_cp_wide) only from f->wide. Text that is not is
 * drawn in the menu's bitmap font instead (carousel.c), which has every wide character. */
int pp_aa_covers(const struct pp_aafont *f, const char *s);
/* Width in pixels of UTF-8 text. */
int pp_aa_width(const struct pp_aafont *f, const char *s);
/* Text with its top at y (the font's ascent below it). Opacity 0..256. Returns the end x. */
int pp_aa_text(const struct pp_aafont *f, int x, int y, const char *s, pp_px c, int opacity);
/* The same with a soft dark shadow first, for text over pictures. */
int pp_aa_text_shadow(const struct pp_aafont *f, int x, int y, const char *s, pp_px c, int opacity);
/* Ends with "..." where wider than max_w. Returns the end x. */
int pp_aa_text_fit(const struct pp_aafont *f, int x, int y, int max_w, const char *s, pp_px c, int opacity, int shadow);

#endif
