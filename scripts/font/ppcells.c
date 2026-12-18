/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu, build tool only (never shipped): a cell font file (src/core/cellfont.h, PPCELL2) from a monospaced
 * font, with FreeType.
 *
 *   ppcells smooth FONT OUT     anti-aliased (an outline font)
 *   ppcells pixel FONT OUT      crisp, at a whole multiple of the font's pixel grid (a pixel font)
 *
 * Code points 32..255 in six cells, 12 x 24, 16 x 32, 24 x 48 and 32 x 64 (the menu's text steps, src/core/draw.h),
 * then 10 x 20 and 20 x 40 (the smaller text beside the first and third steps' body font: List + preview's synopsis),
 * each drawn at its own size (not doubled), 4 bits a pixel. A code point the font lacks, and 127..159, get the glyph of
 * '?'. Every glyph must have the advance of 'M' (the tool fails on any other: not a fixed-width font's glyph).
 *
 * smooth: the font's size chosen so that 'H' is as tall as Spleen's capitals in the cell (15, 20, 30, 40 px; 12 and
 * 25 px in the smaller cells, in the same proportion), on Spleen's baseline (19, 26, 38, 52 px from the top; 16 and
 * 32); each glyph moved right by half the cell's width less the advance (centred, to the 1/64 pixel). Whatever falls outside the cell is cut (the top of a ring above a capital, as
 * in Å). Light hinting (FT_LOAD_TARGET_LIGHT); FreeType's coverage rounded to 4 bits.
 *
 * pixel: the font's grid (the greatest common divisor of its outline points, in font units) is one design pixel. The
 * font is drawn at k screen pixels a design pixel, unhinted, with the monochrome rasteriser (every pixel 0 or 15), the
 * advance centred to the whole pixel. A glyph taller than the room above the baseline (an accented capital) first
 * loses its empty design rows between the top of its ink and the baseline, from the top (the gap between É's accent
 * and its E), then is cut. k is the largest whole number for which the widest letter's ink fits the cell's width and
 * the rows from the top of É (so shortened) to the lowest descender fit its height; those rows are centred in the
 * cell. Needs FreeType (Homebrew on the Mac). */
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FIRST 32
#define COUNT 224
#define HEADER 64
#define NCELLS 6

static const struct { int w, h, cap, base; } g_cells[NCELLS] = {
	{ 12, 24, 15, 19 }, { 16, 32, 20, 26 }, { 24, 48, 30, 38 }, { 32, 64, 40, 52 }, { 10, 20, 12, 16 }, { 20, 40, 25, 32 }
};

static void put16(uint8_t *p, unsigned v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, v & 0xFFFF); put16(p + 2, v >> 16); }

static int g_pixel, g_k = 1;

/* cp drawn into out (w x h, 4 bits a pixel, high nibble left), every glyph of advance adv (26.6). 0, or -1 when the
 * font has no glyph for it. */
static int render(FT_Face face, int w, int h, int baseline, FT_Pos adv, unsigned long cp, uint8_t *out)
{
	if ((cp >= 127 && cp <= 159) || !FT_Get_Char_Index(face, cp)) return -1;
	const FT_Int32 flags = g_pixel ? FT_LOAD_RENDER | FT_LOAD_NO_HINTING | FT_LOAD_TARGET_MONO | FT_LOAD_MONOCHROME
	                               : FT_LOAD_RENDER | FT_LOAD_TARGET_LIGHT;
	if (FT_Load_Char(face, cp, flags)) return -1;
	FT_GlyphSlot s = face->glyph;
	if (s->bitmap.pixel_mode != (g_pixel ? FT_PIXEL_MODE_MONO : FT_PIXEL_MODE_GRAY)) return -1;
	if (s->advance.x != adv) {
		fprintf(stderr, "U+%04lX: advance %ld/64, not 'M''s %ld/64 (not a fixed-width glyph)\n", cp, s->advance.x, adv);
		exit(1);
	}
	memset(out, 0, (size_t)w * h / 2);
	/* Pixel fonts: the rows of the bitmap to draw, top first; an empty band of k rows above the cell's top is skipped
	 * while the glyph crosses it (squeeze). */
	int skip[512], nrows = 0;
	for (unsigned r = 0; r < s->bitmap.rows && r < 512; r++) skip[r] = 0;
	if (g_pixel && s->bitmap_top > baseline) {
		int over = s->bitmap_top - baseline; /* rows above the cell's top */
		for (unsigned r = 0; over > 0 && r + g_k <= s->bitmap.rows && (int)r < s->bitmap_top; r += g_k) {
			int empty = 1;
			for (unsigned q = r; q < r + g_k && empty; q++)
				for (int b = 0; b < s->bitmap.pitch; b++)
					if (s->bitmap.buffer[q * s->bitmap.pitch + b]) { empty = 0; break; }
			if (empty && r > 0) {
				for (unsigned q = r; q < r + g_k; q++) skip[q] = 1;
				over -= g_k;
			}
		}
	}
	for (unsigned r = 0; r < s->bitmap.rows; r++) if (!skip[r]) nrows++;
	int y = baseline - s->bitmap_top + ((int)s->bitmap.rows - nrows) - 1;
	for (unsigned r = 0; r < s->bitmap.rows; r++) {
		if (skip[r]) continue;
		y++;
		if (y < 0 || y >= h) continue;
		const uint8_t *row = s->bitmap.buffer + r * s->bitmap.pitch;
		for (unsigned c = 0; c < s->bitmap.width; c++) {
			const int x = s->bitmap_left + (int)c;
			if (x < 0 || x >= w) continue;
			const unsigned v = g_pixel ? (row[c >> 3] & (0x80u >> (c & 7)) ? 15u : 0u) : (row[c] * 15u + 127u) / 255u;
			out[(y * w + x) / 2] |= (uint8_t)(x & 1 ? v : v << 4);
		}
	}
	return 0;
}

static long gcd(long a, long b)
{
	a = labs(a);
	b = labs(b);
	while (b) { long t = a % b; a = b; b = t; }
	return a;
}

/* The empty design rows of the glyph loaded (unscaled) between the top of its ink (ymax) and the baseline. */
static long empty_rows(FT_Face face, long unit, long ymax)
{
	long n = 0;
	const FT_Outline *o = &face->glyph->outline;
	for (long y = 0; y < ymax; y += unit) {
		/* A row is empty when no contour segment crosses its middle: an outline's points in the band say ink. */
		int ink = 0;
		for (int i = 0, start = 0; i < o->n_contours && !ink; start = o->contours[i] + 1, i++) {
			long lo = 1L << 30, hi = -(1L << 30);
			for (int p = start; p <= o->contours[i]; p++) {
				if (o->points[p].y < lo) lo = o->points[p].y;
				if (o->points[p].y > hi) hi = o->points[p].y;
			}
			if (lo <= y && hi >= y + unit) ink = 1;
		}
		if (!ink) n++;
	}
	return n;
}

/* The design pixel's size in font units, and in design pixels: the widest letter's ink, the top of É and the lowest
 * descender (below the baseline, positive). */
static void pixel_grid(FT_Face face, long *unit, long *ink, long *top, long *desc)
{
	*unit = 0;
	*ink = *top = *desc = 0;
	for (unsigned long cp = FIRST; cp < FIRST + COUNT; cp++) {
		if ((cp >= 127 && cp <= 159) || !FT_Get_Char_Index(face, cp) || FT_Load_Char(face, cp, FT_LOAD_NO_SCALE)) continue;
		const FT_Outline *o = &face->glyph->outline;
		for (int i = 0; i < o->n_points; i++) *unit = gcd(gcd(*unit, o->points[i].x), o->points[i].y);
	}
	for (unsigned long cp = FIRST; cp < FIRST + COUNT; cp++) {
		if (cp > 127 && cp != 0xC9) continue;
		if (!FT_Get_Char_Index(face, cp) || FT_Load_Char(face, cp, FT_LOAD_NO_SCALE)) continue;
		FT_BBox b;
		FT_Outline_Get_CBox(&face->glyph->outline, &b);
		if (((cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z')) && (b.xMax - b.xMin) / *unit > *ink)
			*ink = (b.xMax - b.xMin) / *unit;
		if (cp == 0xC9) *top = b.yMax / *unit - empty_rows(face, *unit, b.yMax);
		if (((cp >= 'a' && cp <= 'z') || cp == 'Q') && -b.yMin / *unit > *desc) *desc = -b.yMin / *unit;
	}
}

int main(int argc, char **argv)
{
	if (argc != 4 || (strcmp(argv[1], "smooth") && strcmp(argv[1], "pixel"))) {
		fprintf(stderr, "usage: ppcells smooth|pixel FONT OUT\n");
		return 2;
	}
	g_pixel = !strcmp(argv[1], "pixel");
	FT_Library lib;
	FT_Face face;
	if (FT_Init_FreeType(&lib) || FT_New_Face(lib, argv[2], 0, &face)) { fprintf(stderr, "%s: cannot open\n", argv[2]); return 1; }
	long unit = 0, ink = 0, top = 0, desc = 0;
	if (g_pixel) {
		pixel_grid(face, &unit, &ink, &top, &desc);
		if (!unit || !ink || !top) { fprintf(stderr, "%s: no pixel grid\n", argv[2]); return 1; }
	}
	size_t size = HEADER;
	uint32_t off[NCELLS];
	for (int i = 0; i < NCELLS; i++) {
		off[i] = (uint32_t)size;
		size += (size_t)COUNT * g_cells[i].w * g_cells[i].h / 2;
	}
	uint8_t *file = calloc(size, 1);
	if (!file) return 1;
	memcpy(file, "PPCELL2\0", 8);
	put32(file + 8, (uint32_t)size);
	put32(file + 12, NCELLS);
	int missing = 0;
	for (int i = 0; i < NCELLS; i++) {
		const int w = g_cells[i].w, h = g_cells[i].h, rec = w * h / 2;
		put16(file + 16 + i * 8, (unsigned)w);
		put16(file + 18 + i * 8, (unsigned)h);
		put32(file + 20 + i * 8, off[i]);
		int em = h, baseline = g_cells[i].base, k = 0;
		if (g_pixel) {
			for (k = 1; ink * (k + 1) <= w && (top + desc) * (k + 1) <= h; k++) {}
			g_k = k;
			em = (int)(face->units_per_EM / unit) * k;
			baseline = h - (int)desc * k - (h - (int)(top + desc) * k) / 2;
		} else {
			int best = 1 << 30;
			for (int e = 6; e <= 3 * h; e++) {
				FT_Set_Transform(face, NULL, NULL);
				if (FT_Set_Pixel_Sizes(face, 0, (FT_UInt)e) || FT_Load_Char(face, 'H', FT_LOAD_RENDER | FT_LOAD_TARGET_LIGHT))
					continue;
				const int d = abs((int)face->glyph->bitmap_top - g_cells[i].cap);
				if (d < best) { best = d; em = e; }
			}
		}
		FT_Set_Transform(face, NULL, NULL);
		if (FT_Set_Pixel_Sizes(face, 0, (FT_UInt)em)) { fprintf(stderr, "size %d\n", em); return 1; }
		if (FT_Load_Char(face, 'M', g_pixel ? FT_LOAD_NO_HINTING : FT_LOAD_TARGET_LIGHT)) { fprintf(stderr, "no 'M'\n"); return 1; }
		const FT_Pos adv = face->glyph->advance.x;
		FT_Vector shift = { g_pixel ? (FT_Pos)floor((w * 64.0 - adv) / 128.0) * 64 : (w * 64 - adv) / 2, 0 };
		FT_Set_Transform(face, NULL, &shift);
		if (g_pixel) printf("%dx%d: %ld design px wide ink, k %d, em %d px, baseline %d\n", w, h, ink, k, em, baseline);
		else printf("%dx%d: em %d px\n", w, h, em);
		uint8_t *q = file + off[i] + (size_t)('?' - FIRST) * rec;
		if (render(face, w, h, baseline, adv, '?', q)) { fprintf(stderr, "no '?'\n"); return 1; }
		for (int c = 0; c < COUNT; c++) {
			uint8_t *g = file + off[i] + (size_t)c * rec;
			if (render(face, w, h, baseline, adv, FIRST + (unsigned long)c, g)) {
				memcpy(g, q, (size_t)rec);
				if (!i) missing++;
			}
		}
	}
	FILE *f = fopen(argv[3], "wb");
	if (!f || fwrite(file, 1, size, f) != size || fclose(f)) { perror(argv[3]); return 1; }
	printf("%zu bytes, %d code points as '?'\n", size, missing);
	return 0;
}
