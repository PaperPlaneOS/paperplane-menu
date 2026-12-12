/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane theme converter: glyph atlases of a TrueType or OpenType font at one pixel size, in the menu's formats
 * (src/features/gfx.h):
 *
 *   PPFONT1: 8-byte magic "PPFONT1\0"; u32 px, ascent, descent, line height, glyph count (224, code points 32..255);
 *            then per glyph u32 offset into the coverage and i16 width, height, left bearing, top bearing, advance;
 *            then u32 coverage bytes, u32 compressed bytes and one LZ4 block (LZ4 HC, level 12) of the coverage,
 *            8 bits a pixel, row by row. Little-endian.
 *   PPFONT2: "PPFONT2\0", the same with only the code points listed, each entry starting with its u32 code point
 *            (rising): the wide characters beside a PPFONT1 atlas.
 *
 * Metrics as FreeType gives them for a scalable font: ascent rounded up, descent rounded up, line height rounded,
 * from the OS/2 typographic values when the font asks for them (USE_TYPO_METRICS), else hhea's. Glyphs unhinted; each
 * coverage through (c/255)^gamma. No kerning. Code points 127..159, and any the font lacks, are empty with a third of
 * the size as advance.
 *
 * A pixel font (grid_units > 0: its pixel is grid_units font units): when px is within a pixel of a whole multiple of
 * the grid's pixel, the glyphs are drawn 1-bit (coverage 0 or 255) at exactly that multiple, so every design pixel is
 * the same number of screen pixels; otherwise anti-aliased with a gamma of 1. The atlas's px is px either way. */
#ifndef TC_FONT_H
#define TC_FONT_H

#include <stddef.h>
#include <stdint.h>

#define TC_AA_FIRST 32
#define TC_AA_COUNT 224
#define TC_AA_MAX_LISTED 4096

struct tc_glyph { uint32_t off; int w, h, bx, by, adv; };
struct tc_font {
	int px, ascent, descent, line_h;
	int listed;          /* 1: PPFONT2 */
	int n;               /* glyphs: TC_AA_COUNT, or the listed count */
	uint32_t *cp;        /* PPFONT2: each glyph's code point, rising */
	struct tc_glyph *g;
	uint8_t *cov;
	size_t cov_len;
	int mono;            /* drawn 1-bit on the grid */
	int cell_w;          /* tc_font_cells: a fixed-cell stand-in, no glyphs */
	const struct tc_font *wide; /* layout checks: where a PPFONT1 atlas's wide characters come from */
};

/* The font file's data checked as a font (its first face). 0, or -1 with why set. */
int tc_font_probe(const uint8_t *data, size_t len, int *units_per_em, char *why, size_t whylen);
/* One atlas. gamma in millionths (1000000: none); grid_units 0 for an outline font; list NULL for PPFONT1, else the
 * nlist code points (rising) of a PPFONT2 (those the font lacks are left out and counted in *missing). 0, or -1. */
int tc_font_make(const uint8_t *data, size_t len, int px, int gamma, int grid_units, const uint32_t *list, int nlist,
                 struct tc_font *f, int *missing, char *why, size_t whylen);
void tc_font_free(struct tc_font *f);
/* The atlas's bytes (malloc'd, *len), or NULL. */
uint8_t *tc_font_encode(const struct tc_font *f, size_t *len);

/* The layout checks' sums, as the menu's (gfx.c): the width of UTF-8 text ("…" as '.', a wide character from
 * f->wide, anything else outside 32..255 as '?'), and whether every wide character has a glyph. */
int tc_font_width(const struct tc_font *f, const char *s);
int tc_font_covers(const struct tc_font *f, const char *s);
/* A stand-in for the menu's own cell font (a role in the menu's font): every character cell_w wide (a wide one
 * twice), cell_h high. */
void tc_font_cells(struct tc_font *f, int cell_w, int cell_h);

/* The next code point of UTF-8 text, as the menu decodes it (draw.c pp_utf8_next). */
uint32_t tc_utf8_next(const char **p, const char *end);
/* A wide (CJK) code point, as the menu's cjk.c pp_cp_wide. */
int tc_cp_wide(uint32_t cp);
/* Columns of UTF-8 text: one a code point, two for a wide one. */
int tc_utf8_cols(const char *s);

#endif
