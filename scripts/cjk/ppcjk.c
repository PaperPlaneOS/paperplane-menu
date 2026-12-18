/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu, build tool only (never shipped): the menu's 1-bit CJK glyph file (src/core/cjk.h, PPCJK2) from an
 * OpenType font, with FreeType's monochrome rasteriser.
 *
 *   ppcjk cmap FONT              every code point of the font's Unicode cmap, one decimal a line
 *   ppcjk build FONT CPS OUT     the glyph file for the code points listed in CPS (decimal, one a line), its
 *                                records in that order; a code point the font lacks, or one listed twice, fails
 *
 * Each glyph is drawn three times: 22 px in a 24 x 24 cell, 30 px in a 32 x 32 cell and 18 px in a 20 x 20 cell (the
 * cells of two columns of the menu's 12 x 24, 16 x 32 and 10 x 20 fonts). The em box is centred in the cell with the baseline at 0.88 em below its top, and
 * the glyph is centred on its advance. Hinted, FT_LOAD_TARGET_MONO. Needs FreeType (Homebrew on the Mac). */
#include <ft2build.h>
#include FT_FREETYPE_H
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define REC 260
#define PAGE 4096

static const struct { int cell, px, row_bytes, at; } g_cells[3] = { { 24, 22, 3, 0 }, { 32, 30, 4, 72 }, { 20, 18, 3, 200 } };

static void put16(uint8_t *p, unsigned v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, v & 0xFFFF); put16(p + 2, v >> 16); }

/* Code point cp in cell c of the record at rec. 0, or -1 when the font has no glyph for it. */
static int render(FT_Face face, int c, unsigned long cp, uint8_t *rec)
{
	const int cell = g_cells[c].cell, px = g_cells[c].px, rb = g_cells[c].row_bytes;
	if (FT_Set_Pixel_Sizes(face, 0, (FT_UInt)px)) return -1;
	if (!FT_Get_Char_Index(face, cp) || FT_Load_Char(face, cp, FT_LOAD_RENDER | FT_LOAD_TARGET_MONO | FT_LOAD_MONOCHROME))
		return -1;
	FT_GlyphSlot s = face->glyph;
	if (s->bitmap.pixel_mode != FT_PIXEL_MODE_MONO) return -1;
	const int top = (cell - px) / 2, baseline = top + (px * 88 + 50) / 100;
	const int x0 = (cell - (int)(s->advance.x >> 6)) / 2 + s->bitmap_left;
	uint8_t *out = rec + g_cells[c].at;
	for (unsigned r = 0; r < s->bitmap.rows; r++) {
		const int y = baseline - s->bitmap_top + (int)r;
		if (y < 0 || y >= cell) continue;
		const unsigned char *b = s->bitmap.buffer + (long)r * s->bitmap.pitch;
		for (unsigned x = 0; x < s->bitmap.width; x++) {
			const int cx = x0 + (int)x;
			if (cx < 0 || cx >= cell || !(b[x >> 3] & (0x80 >> (x & 7)))) continue;
			out[y * rb + cx / 8] |= (uint8_t)(0x80 >> (cx & 7));
		}
	}
	return 0;
}

static int cmp_entry(const void *a, const void *b)
{
	const uint8_t *x = a, *y = b;
	return (int)(x[0] | x[1] << 8) - (int)(y[0] | y[1] << 8);
}

int main(int argc, char **argv)
{
	FT_Library lib;
	FT_Face face;
	if (argc < 3 || (strcmp(argv[1], "cmap") || argc != 3) && (strcmp(argv[1], "build") || argc != 5)) {
		fprintf(stderr, "usage: ppcjk cmap FONT | ppcjk build FONT CPS OUT\n");
		return 2;
	}
	if (FT_Init_FreeType(&lib) || FT_New_Face(lib, argv[2], 0, &face)) {
		fprintf(stderr, "%s: cannot open\n", argv[2]);
		return 1;
	}
	if (!strcmp(argv[1], "cmap")) {
		FT_UInt gi;
		for (FT_ULong cp = FT_Get_First_Char(face, &gi); gi; cp = FT_Get_Next_Char(face, cp, &gi)) printf("%lu\n", cp);
		return 0;
	}
	FILE *in = fopen(argv[3], "r");
	if (!in) { perror(argv[3]); return 1; }
	unsigned long *cps = NULL, cp;
	size_t n = 0, cap = 0;
	while (fscanf(in, "%lu", &cp) == 1) {
		if (cp > 0xFFFF || n >= 0xFFFF) { fprintf(stderr, "U+%04lX: outside the format\n", cp); return 1; }
		if (n == cap && !(cps = realloc(cps, (cap = cap ? cap * 2 : 1024) * sizeof *cps))) return 1;
		cps[n++] = cp;
	}
	fclose(in);
	if (!n) { fprintf(stderr, "no code points\n"); return 1; }
	const size_t index = 32 + n * 4, glyphs = (index + PAGE - 1) / PAGE * PAGE, size = glyphs + n * REC;
	uint8_t *f = calloc(1, size);
	if (!f) return 1;
	memcpy(f, "PPCJK2\0\0", 8);
	put32(f + 8, (uint32_t)n);
	put32(f + 12, (uint32_t)glyphs);
	put32(f + 16, (uint32_t)size);
	for (size_t i = 0; i < n; i++) {
		put16(f + 32 + i * 4, (unsigned)cps[i]);
		put16(f + 32 + i * 4 + 2, (unsigned)i);
		for (int c = 0; c < 3; c++) {
			if (render(face, c, cps[i], f + glyphs + i * REC)) {
				fprintf(stderr, "U+%04lX: no glyph in %s\n", cps[i], argv[2]);
				return 1;
			}
		}
	}
	qsort(f + 32, n, 4, cmp_entry);
	for (size_t i = 1; i < n; i++)
		if (!cmp_entry(f + 32 + (i - 1) * 4, f + 32 + i * 4)) { fprintf(stderr, "a code point listed twice\n"); return 1; }
	FILE *o = fopen(argv[4], "wb");
	if (!o || fwrite(f, 1, size, o) != size || fclose(o)) { perror(argv[4]); return 1; }
	printf("%s: %zu glyphs, %zu bytes\n", argv[4], n, size);
	return 0;
}
