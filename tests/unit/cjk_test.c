/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: wide characters (cjk.h) in the text grid: their columns, line breaks, drawing with and without the glyph
 * file, and the file's reader. */
#include "cjk.h"
#include "draw.h"
#include "unit.h"

/* Whether the cell of cols columns at column col of the first text row (24 rows, 12 x 24 font) has any pixel. */
static int inked(int col, int cols)
{
	for (int y = 0; y < 24; y++)
		for (int x = col * 12; x < (col + cols) * 12; x++)
			if (pp_frame[y * pp_screen.w + x]) return 1;
	return 0;
}

static int same_rows(const pp_px *a, int rows)
{
	return !memcmp(a, pp_frame, (size_t)pp_screen.w * (size_t)rows * sizeof *pp_frame);
}

/* A glyph file of two glyphs, U+4E00 (its record all set) and U+4E8C (record 0, empty), in buf. Its size. */
static size_t make_file(uint8_t *buf)
{
	memset(buf, 0, 4096 + 2 * PP_CJK_REC);
	memcpy(buf, "PPCJK2\0\0", 8);
	buf[8] = 2;
	buf[13] = 4096 >> 8;
	const uint32_t size = 4096 + 2 * PP_CJK_REC;
	buf[16] = (uint8_t)size;
	buf[17] = (uint8_t)(size >> 8);
	/* index by code point: U+4E00 -> record 1, U+4E8C -> record 0 */
	buf[32] = 0x00; buf[33] = 0x4E; buf[34] = 1;
	buf[36] = 0x8C; buf[37] = 0x4E; buf[38] = 0;
	memset(buf + 4096 + PP_CJK_REC, 0xFF, PP_CJK_REC);
	return size;
}

void test_cjk(void)
{
	/* Wide: ideographs, kana, Hangul, CJK and full-width punctuation; not Latin, not Greek, not the middle dot. */
	CHECK(pp_cp_wide(0x4E2D) && pp_cp_wide(0x3002) && pp_cp_wide(0xFF01) && pp_cp_wide(0x30A2) && pp_cp_wide(0xAC00));
	CHECK(!pp_cp_wide('A') && !pp_cp_wide(0xE9) && !pp_cp_wide(0xB7) && !pp_cp_wide(0x3B1) && !pp_cp_wide(0x2026));
	CHECK(!pp_cp_wide(0x303F) && !pp_cp_wide(0xFF61) && pp_cp_wide(0x20000));
	CHECK_EQ(pp_text_cols("a中b"), 4);
	CHECK_EQ(pp_text_cols("设置"), 4);
	CHECK_EQ(pp_text_cols("Ñandú"), 5);

	/* Breaks: English at spaces only, as before; Chinese between characters, never before ，or after （. */
	size_t next = 99;
	CHECK_EQ(pp_text_break("Hello there world", 17, 11, &next), 11);
	CHECK_EQ(next, 12);
	CHECK_EQ(pp_text_break("Helloworld", 10, 6, &next), 0);
	const char *zh = "设置已保存，请重启";
	CHECK_EQ(pp_text_break(zh, strlen(zh), 10, &next), 12); /* "设置已保" (8 columns): "，" may not start a line */
	CHECK_EQ(next, 12);
	CHECK_EQ(pp_text_break(zh, strlen(zh), 12, &next), 18); /* "设置已保存，" */
	const char *paren = "游戏（测试）";
	CHECK_EQ(pp_text_break(paren, strlen(paren), 7, &next), 6); /* "游戏": a line may not end with "（" */
	const char *mixed = "RetroArch设置";
	CHECK_EQ(pp_text_break(mixed, strlen(mixed), 10, &next), 9); /* between a Latin word and a hanzi */
	CHECK_EQ(next, 9);

	/* The file's reader. */
	static uint8_t file[4096 + 2 * PP_CJK_REC];
	size_t size = make_file(file);
	CHECK_EQ(pp_cjk_check(file, size), 0);
	CHECK(pp_cjk_find(file, 0x4E00) == file + 4096 + PP_CJK_REC);
	CHECK(pp_cjk_find(file, 0x4E8C) == file + 4096);
	CHECK(pp_cjk_find(file, 0x4E01) == NULL && pp_cjk_find(file, 0x1F600) == NULL);
	CHECK_EQ(pp_cjk_check(file, size - 1), -1); /* the size in the header */
	file[12] = 1;
	CHECK_EQ(pp_cjk_check(file, size), -1); /* glyphs not page-aligned */
	file[12] = 0;
	file[0] = 'X';
	CHECK_EQ(pp_cjk_check(file, size), -1);

	/* Drawing with no glyph file: the language list's name from the built-in glyphs; any other wide character a '?'
	 * in its first column, two columns taken; full-width ！ as '!'. The file is tried once. */
	setenv("PP_CJK_FONT", "/nonexistent/cjk-sc.bin", 1);
	pp_fonts_use(PP_STEP_1);
	static pp_px want[720 * 24];
	memset(pp_frame, 0, FRAME_BYTES);
	pp_text(&pp_font_body, 0, 0, "简体中文", 0xFFFFFF);
	CHECK(inked(0, 2) && inked(2, 2) && inked(4, 2) && inked(6, 2) && !inked(8, 1));
	struct pp_cjk_stats st;
	pp_cjk_stats(&st);
	CHECK_EQ(st.state, 0); /* built in: the file not tried */
	memset(pp_frame, 0, FRAME_BYTES);
	pp_text(&pp_font_body, 0, 0, "?x", 0xFFFFFF);
	memcpy(want, pp_frame, sizeof want);
	memset(pp_frame, 0, FRAME_BYTES);
	pp_text(&pp_font_body, 0, 0, "设x", 0xFFFFFF);
	CHECK(!inked(1, 1) && inked(2, 1));
	memset(pp_frame, 0, FRAME_BYTES);
	pp_text(&pp_font_body, 0, 0, "?", 0xFFFFFF);
	memcpy(want, pp_frame, sizeof want);
	memset(pp_frame, 0, FRAME_BYTES);
	pp_text(&pp_font_body, 0, 0, "设", 0xFFFFFF);
	CHECK(same_rows(want, 24));
	pp_cjk_stats(&st);
	CHECK_EQ(st.state, -1);
	memset(pp_frame, 0, FRAME_BYTES);
	pp_text(&pp_font_body, 0, 0, "!", 0xFFFFFF);
	memcpy(want, pp_frame, sizeof want);
	memset(pp_frame, 0, FRAME_BYTES);
	pp_text(&pp_font_body, 0, 0, "！", 0xFFFFFF);
	CHECK(same_rows(want, 24));

	/* The smaller text (draw.h pp_font_small): a wide character in its own 20 x 20 cell at step 1, doubled to 40 x 40
	 * at step 3; nothing outside it. */
	for (int step = PP_STEP_1; step <= PP_STEP_3; step += 2) {
		pp_fonts_use(step);
		const struct pp_font *sm = pp_font_small();
		const int cell = step == PP_STEP_1 ? 20 : 40;
		CHECK_EQ(sm->h, cell);
		memset(pp_frame, 0, FRAME_BYTES);
		pp_text(sm, 0, 0, "简", 0xFFFFFF);
		int in = 0, out = 0;
		for (int y = 0; y < cell + 8; y++)
			for (int x = 0; x < cell + 8; x++)
				if (pp_frame[y * pp_screen.w + x]) *(x < cell && y < cell ? &in : &out) += 1;
		CHECK(in > 20 && out == 0);
	}

	/* Columns: a wide character that would cross the room is left out; "..." follows what was drawn. */
	const char *s = "ab中";
	CHECK(pp_text_n(&pp_font_body, 0, 0, 3, s, strlen(s), 0xFFFFFF) == s + 2);
	CHECK(pp_text_n(&pp_font_body, 0, 0, 4, s, strlen(s), 0xFFFFFF) == s + strlen(s));
	memset(pp_frame, 0, FRAME_BYTES);
	CHECK_EQ(pp_text_fit(&pp_font_body, 0, 0, 6, "简体中文", strlen("简体中文"), 0xFFFFFF), 1);
	CHECK(inked(0, 2) && inked(2, 3) && !inked(5, 1)); /* "简" and "..." (columns 2-4) */
	pp_fonts_use(PP_STEP_1);
}
