/* PaperPlane menu: the fonts Settings > Appearance > Font offers besides Classic (Spleen, font_data.h, built in), each
 * from its own glyph file, mapped when the font is chosen; Ubuntu is the default. Each glyph file holds rasterised
 * glyphs of its font, under that font's licence (fonts/, THIRD_PARTY.md), made by scripts/build_fonts.py.
 *
 * Every font is fixed-width with the Classic font's cells: 12 x 24 and 16 x 32, and their doubles 24 x 48 and 32 x 64
 * drawn at that size (not doubled pixels), so every layout rule is the same in every font; and the smaller cells 10 x 20
 * and 20 x 40 of List + preview's synopsis (draw.h pp_font_small). Wide characters (cjk.h) keep their own glyphs.
 *
 * A glyph file, little-endian:
 *   0   8       "PPCELL2\0"
 *   8   4       the file's size in bytes
 *   12  4       the number of cells, 6
 *   16  6 x 8   per cell: u16 width, u16 height, u32 offset of its glyphs; the cells 12 x 24, 16 x 32, 24 x 48,
 *               32 x 64, 10 x 20 and 20 x 40, in that order
 *   then per cell 224 glyphs, code points 32..255, each width x height pixels row by row, 4 bits a pixel (the
 *   coverage, 0 none to 15 full), the high nibble the left pixel.
 * A font's file is opened and mapped (mmap, read only) once, when the font is chosen: from the settings file at the
 * start, or when the setting changes to it. Classic opens none. A file that is missing or refused (header, sizes) is
 * tried once; the text then draws in the Classic font. */
#ifndef PP_CELLFONT_H
#define PP_CELLFONT_H

#include <stddef.h>
#include <stdint.h>

/* The glyph files' folder on the image (PP_FONT_DIR on the host). */
#define PP_FONT_DIR "/frontend/paperplane/fonts"
#define PP_CELLFONT_GLYPHS 224
#define PP_CELLFONT_CELLS 6

/* Settings > Appearance > Font's values, in its order. */
enum pp_font_id { PP_FONT_CLASSIC, PP_FONT_ROUNDED, PP_FONT_RECURSIVE, PP_FONT_UBUNTU, PP_FONT_DEPARTURE, PP_FONT_COUNT };
struct pp_font_info {
	const char *word; /* settings.txt font= */
	const char *name; /* as Settings shows it: a font's own name, not translated (Classic's is, settings.c) */
	const char *file; /* its glyph file in PP_FONT_DIR; NULL for Classic */
	int pixel;        /* drawn at whole multiples of its design pixel: no text smaller than the body's (draw.h
	                     pp_font_small), as its smaller cells would halve it */
};
extern const struct pp_font_info pp_font_infos[PP_FONT_COUNT];

/* Maps font's file if it has not been tried. 0 when it is mapped, -1 when it is missing or refused, or Classic. Any
 * thread. */
int pp_cellfont_open(int font);
/* The glyphs of font's w x h cell (code point 32 first, w * h / 2 bytes each), NULL when its file is not mapped or has
 * no such cell. The first call for a cell asks the kernel to read its glyphs ahead. Main thread. */
const uint8_t *pp_cellfont_cell(int font, int w, int h);

/* Pure (unit tests): -1 when the header of a file held in memory (size bytes) is refused, else 0; the glyphs of the
 * w x h cell in it, or NULL. */
int pp_cellfont_check(const uint8_t *data, size_t size);
const uint8_t *pp_cellfont_find(const uint8_t *data, int w, int h);

#endif
