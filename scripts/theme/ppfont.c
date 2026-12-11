/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu, build tool only (never shipped): one pixel size of a TrueType font into the menu's
 * glyph atlas file (src/features/gfx.h, PPFONT1), code points 32..255.
 *
 *   ppfont FONT.ttf PX OUT.ppf GAMMA_X1000|mono@UNITS [CPS]
 *
 * File: 8-byte magic "PPFONT1\0"; u32 px, ascent, descent, line height (FreeType's size metrics,
 * rounded down to whole pixels), glyph count (224); then per glyph u32 offset into the coverage and
 * i16 width, height, left bearing, top bearing, advance; then u32 coverage bytes, u32 compressed bytes and
 * one LZ4 block (LZ4 HC, level 12) of the coverage, 8 bits a pixel, row by row. Little-endian. Light hinting (FT_LOAD_TARGET_LIGHT); each
 * coverage passed through (c/255)^(GAMMA/1000) (below 1000 thickens light text on dark a little). No
 * kerning. mono@UNITS, for a pixel font drawn on a grid of UNITS font units: when PX is within a pixel of a whole
 * multiple of the grid's pixel (unitsPerEm / UNITS), the glyphs are rendered 1-bit (coverage 0 or 255, no hinting) at
 * exactly that multiple, so every design pixel is the same number of screen pixels; otherwise as with a gamma of 1000.
 * The file's px is PX either way. Code points 127..159, and any the font lacks, are empty with a third of the size as
 * advance.
 * With CPS (a file of code points, decimal, one a line, rising): "PPFONT2\0" with only those glyphs, each entry
 * starting with its u32 code point (gfx.h: the wide characters beside a PPFONT1 atlas); a code point the font lacks
 * fails. Needs FreeType and liblz4 (Homebrew on the Mac). */
#include <lz4hc.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FIRST 32
#define COUNT 224
#define MAX_LIST 4096

static void put32(FILE *f, uint32_t v) { uint8_t b[4] = { v, v >> 8, v >> 16, v >> 24 }; fwrite(b, 1, 4, f); }
static void put16(FILE *f, int v) { uint16_t u = (uint16_t)(int16_t)v; uint8_t b[2] = { u, u >> 8 }; fwrite(b, 1, 2, f); }

int main(int argc, char **argv)
{
	if (argc != 5 && argc != 6) { fprintf(stderr, "usage: ppfont FONT.ttf PX OUT.ppf GAMMA_X1000|mono@UNITS [CPS]\n"); return 2; }
	static unsigned long list[MAX_LIST];
	int count = COUNT, listed = argc == 6;
	if (listed) {
		FILE *in = fopen(argv[5], "r");
		if (!in) { perror(argv[5]); return 1; }
		count = 0;
		while (count < MAX_LIST && fscanf(in, "%lu", &list[count]) == 1) {
			if (count && list[count] <= list[count - 1]) { fprintf(stderr, "%s: not rising\n", argv[5]); return 1; }
			count++;
		}
		fclose(in);
		if (!count) { fprintf(stderr, "%s: no code points\n", argv[5]); return 1; }
	}
	const int px = atoi(argv[2]), units = !strncmp(argv[4], "mono@", 5) ? atoi(argv[4] + 5) : 0;
	int gamma = units ? 1000 : atoi(argv[4]);
	if (px < 6 || px > 200 || gamma < 100 || gamma > 3000 || (!strncmp(argv[4], "mono@", 5) && units < 1)) {
		fprintf(stderr, "bad arguments\n");
		return 2;
	}
	FT_Library lib;
	FT_Face face;
	if (FT_Init_FreeType(&lib) || FT_New_Face(lib, argv[1], 0, &face)) { fprintf(stderr, "%s: cannot open\n", argv[1]); return 1; }
	/* Pixel mode: the size in 64ths of a pixel that is a whole number of the grid's pixels nearest PX. */
	long mono64 = 0;
	if (units) {
		const long upm = face->units_per_EM, k = ((long)px * units * 2 + upm) / (2 * upm);
		const long size64 = (k * upm * 64 * 2 + units) / (2 * units);
		if (k >= 1 && labs(size64 - (long)px * 64) < 64) mono64 = size64;
	}
	if (mono64 ? FT_Set_Char_Size(face, 0, mono64, 72, 72) : FT_Set_Pixel_Sizes(face, 0, (FT_UInt)px)) {
		fprintf(stderr, "size\n");
		return 1;
	}
	const FT_Int32 load = mono64 ? FT_LOAD_RENDER | FT_LOAD_TARGET_MONO | FT_LOAD_NO_HINTING : FT_LOAD_RENDER | FT_LOAD_TARGET_LIGHT;
	/* The coverage curve, a table of whole numbers made once (the same table gives the same bytes). */
	uint8_t lut[256];
	for (int i = 0; i < 256; i++) lut[i] = (uint8_t)lround(255.0 * pow(i / 255.0, gamma / 1000.0));
	static struct { uint32_t off; int w, h, bx, by, adv; } g[MAX_LIST];
	size_t cap = 1 << 16, used = 0;
	uint8_t *cov = malloc(cap);
	if (!cov) return 1;
	for (int i = 0; i < count; i++) {
		const unsigned long cp = listed ? list[i] : (unsigned long)(FIRST + i);
		g[i].off = (uint32_t)used;
		g[i].w = g[i].h = g[i].bx = g[i].by = 0;
		g[i].adv = px / 3;
		if ((!listed && cp >= 127 && cp < 160) || !FT_Get_Char_Index(face, (FT_ULong)cp) ||
		    FT_Load_Char(face, (FT_ULong)cp, load)) {
			if (listed) { fprintf(stderr, "U+%04lX: not in %s\n", cp, argv[1]); return 1; }
			continue;
		}
		FT_GlyphSlot s = face->glyph;
		g[i].w = (int)s->bitmap.width;
		g[i].h = (int)s->bitmap.rows;
		g[i].bx = s->bitmap_left;
		g[i].by = s->bitmap_top;
		g[i].adv = (int)((s->advance.x + 32) >> 6);
		size_t need = (size_t)g[i].w * (size_t)g[i].h;
		while (used + need > cap) {
			cap *= 2;
			cov = realloc(cov, cap);
			if (!cov) return 1;
		}
		for (int y = 0; y < g[i].h; y++)
			for (int x = 0; x < g[i].w; x++) {
				const uint8_t *row = s->bitmap.buffer + y * s->bitmap.pitch;
				cov[used + (size_t)y * g[i].w + x] = s->bitmap.pixel_mode == FT_PIXEL_MODE_MONO ? (row[x >> 3] >> (7 - (x & 7)) & 1) * 255
				                                                                               : lut[row[x]];
			}
		used += need;
	}
	FILE *f = fopen(argv[3], "wb");
	if (!f) { perror(argv[3]); return 1; }
	fwrite(listed ? "PPFONT2\0" : "PPFONT1\0", 1, 8, f);
	put32(f, (uint32_t)px);
	put32(f, (uint32_t)(face->size->metrics.ascender >> 6));
	put32(f, (uint32_t)(-face->size->metrics.descender >> 6));
	put32(f, (uint32_t)(face->size->metrics.height >> 6));
	put32(f, (uint32_t)count);
	for (int i = 0; i < count; i++) {
		if (listed) put32(f, (uint32_t)list[i]);
		put32(f, g[i].off);
		put16(f, g[i].w);
		put16(f, g[i].h);
		put16(f, g[i].bx);
		put16(f, g[i].by);
		put16(f, g[i].adv);
	}
	const int bound = LZ4_compressBound((int)used);
	char *z = malloc((size_t)bound);
	int zn = z ? LZ4_compress_HC((const char *)cov, z, (int)used, bound, 12) : 0;
	if (zn <= 0) { fprintf(stderr, "lz4\n"); return 1; }
	put32(f, (uint32_t)used);
	put32(f, (uint32_t)zn);
	fwrite(z, 1, (size_t)zn, f);
	if (fclose(f)) { perror(argv[3]); return 1; }
	printf("%s %d px: ascent %ld descent %ld line %ld, %zu coverage bytes\n", argv[1], px, face->size->metrics.ascender >> 6,
	       -face->size->metrics.descender >> 6, face->size->metrics.height >> 6, used);
	return 0;
}
