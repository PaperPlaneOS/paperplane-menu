/* PaperPlane menu: glyphs for the wide (CJK) characters the menu's Latin fonts lack, from a glyph file mapped on the
 * first one drawn. The glyph file and the built-in glyphs are bitmaps of Noto Sans SC (SIL Open Font License 1.1,
 * fonts/OFL-NotoSansSC.txt), made by scripts/build_cjk.py.
 *
 * A wide character takes two columns of the menu's text grid (draw.h pp_utf8_cols), with the file or without it. Its
 * glyph is a 24 x 24 cell beside the 12 x 24 font, a 32 x 32 cell beside the 16 x 32 font and a 20 x 20 cell beside the
 * 10 x 20 font (draw.h pp_font_small); the larger text steps double them as they double the Latin fonts.
 *
 * The file (PP_CJK_FONT), little-endian:
 *   0   8       "PPCJK2\0\0"
 *   8   4       n, the number of glyphs, 1..65535
 *   12  4       the glyphs' offset (a multiple of 4096)
 *   16  4       the file's size in bytes
 *   20  12      zero
 *   32  n x 4   the index, by code point: u16 code point, u16 record (each code point once)
 *   then zero bytes up to the glyphs' offset, then n records of PP_CJK_REC bytes: the 24 x 24 cell (24 rows of 3
 *   bytes), the 32 x 32 cell (32 rows of 4 bytes), then the 20 x 20 cell (20 rows of 3 bytes); the most significant
 *   bit is the left pixel.
 * The file is opened and mapped (mmap, read only) when the first wide character not built in is drawn, in any
 * language; only the pages drawn from are read. English text never reaches it. A file that is missing or refused
 * (header, sizes) is tried once; its characters then draw as '?'. */
#ifndef PP_CJK_H
#define PP_CJK_H

#include <stddef.h>
#include <stdint.h>

#define PP_CJK_FONT "/frontend/paperplane/fonts/cjk-sc.bin"
#define PP_CJK_REC 260
#define PP_CJK_AT_24 0   /* each cell's place in a record */
#define PP_CJK_AT_32 72
#define PP_CJK_AT_20 200

/* Whether cp is drawn two columns wide (East Asian Wide and Fullwidth: CJK ideographs, kana, Hangul, CJK and
 * full-width punctuation). Pure: no file is read. scripts/build_cjk.py WIDE holds the same ranges. */
int pp_cp_wide(uint32_t cp);

/* The glyph record of a wide cp: a built-in one (the language list's 简体中文), else the file's, the file mapped now
 * if it has not been tried. NULL when there is none. Any thread. */
const uint8_t *pp_cjk_glyph(uint32_t cp);

/* What the file has cost: 1 once mapped (-1 refused or missing, 0 not tried), its glyphs, and the distinct 4 KiB pages
 * of it read from so far (index and records). Test boots log it. */
struct pp_cjk_stats { int state; unsigned glyphs, pages; uint64_t map_us; };
void pp_cjk_stats(struct pp_cjk_stats *out);

/* Pure (unit tests): the record of cp in a glyph file held in memory (size bytes), or NULL; -1 when the file's header
 * is refused, else 0 (pp_cjk_check). */
int pp_cjk_check(const uint8_t *data, size_t size);
const uint8_t *pp_cjk_find(const uint8_t *data, uint32_t cp);

#endif
