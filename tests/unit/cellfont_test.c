/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: the cell fonts (cellfont.h), with Rounded's file name: the file's reader, drawing from it (anti-aliased, clipped, each step's cell),
 * and the Classic font again when it is set back. A missing file: tests/test_menu.py (the file is tried once a run). */
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include "draw.h"
#include "cellfont.h"
#include "unit.h"

static const int g_w[PP_CELLFONT_CELLS] = { 12, 16, 24, 32, 10, 20 }, g_h[PP_CELLFONT_CELLS] = { 24, 32, 48, 64, 20, 40 };

/* A glyph file in buf: every glyph empty but 'A' in the 12 x 24 cell, whose top row starts with coverage 15,
 * then 7. Its size. */
static size_t make_file(uint8_t *buf)
{
	size_t at = 64;
	memset(buf, 0, 64);
	memcpy(buf, "PPCELL2\0", 8);
	buf[12] = PP_CELLFONT_CELLS;
	for (int i = 0; i < PP_CELLFONT_CELLS; i++) {
		uint8_t *e = buf + 16 + i * 8;
		e[0] = (uint8_t)g_w[i];
		e[2] = (uint8_t)g_h[i];
		e[4] = (uint8_t)at;
		e[5] = (uint8_t)(at >> 8);
		e[6] = (uint8_t)(at >> 16);
		memset(buf + at, 0, (size_t)PP_CELLFONT_GLYPHS * (size_t)(g_w[i] * g_h[i] / 2));
		at += (size_t)PP_CELLFONT_GLYPHS * (size_t)(g_w[i] * g_h[i] / 2);
	}
	buf[8] = (uint8_t)at;
	buf[9] = (uint8_t)(at >> 8);
	buf[10] = (uint8_t)(at >> 16);
	buf[64 + ('A' - 32) * 144] = 0xF7;
	return at;
}

void test_cellfont(void)
{
	static uint8_t file[64 + 224 * (144 + 256 + 576 + 1024 + 100 + 400)];
	size_t size = make_file(file);
	CHECK_EQ(size, sizeof file);
	CHECK_EQ(pp_cellfont_check(file, size), 0);
	CHECK(pp_cellfont_find(file, 12, 24) == file + 64);
	CHECK(pp_cellfont_find(file, 16, 32) == file + 64 + 224 * 144);
	CHECK(pp_cellfont_find(file, 32, 64) == file + 64 + 224 * (144 + 256 + 576));
	CHECK(pp_cellfont_find(file, 10, 20) == file + 64 + 224 * (144 + 256 + 576 + 1024));
	CHECK(pp_cellfont_find(file, 20, 40) == file + 64 + 224 * (144 + 256 + 576 + 1024 + 100));
	CHECK(pp_cellfont_find(file, 12, 32) == NULL);
	CHECK_EQ(pp_cellfont_check(file, size - 1), -1); /* the size in the header */
	file[16] = 13;
	CHECK_EQ(pp_cellfont_check(file, size), -1); /* a cell not the menu's */
	file[16] = 12;
	file[0] = 'X';
	CHECK_EQ(pp_cellfont_check(file, size), -1);
	file[0] = 'P';

	/* Drawn from the file: full coverage the colour itself, partial coverage blended over what is there (also over a
	 * colour), clipped by pp_text_clip; each step's own cell (the 16 x 32 'A' is empty); Classic again with 0. */
	char dir[256], path[300];
	snprintf(dir, sizeof dir, "%s/pp-cellfont-%d", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp", (int)getpid());
	mkdir(dir, 0755);
	snprintf(path, sizeof path, "%s/%s", dir, pp_font_infos[PP_FONT_ROUNDED].file);
	FILE *f = fopen(path, "wb");
	CHECK(f && fwrite(file, 1, size, f) == size && !fclose(f));
	setenv("PP_FONT_DIR", dir, 1);
	pp_fonts_use(PP_STEP_1);
	static pp_px classic[720 * 24];
	memset(pp_frame, 0, FRAME_BYTES);
	pp_text(&pp_font_body, 0, 0, "A", 0xFFFFFF);
	memcpy(classic, pp_frame, sizeof classic);
	CHECK_EQ(pp_fonts_select(PP_FONT_RECURSIVE), PP_FONT_CLASSIC); /* no such file there: Classic */
	CHECK(pp_font_body.aa == NULL);
	CHECK_EQ(pp_fonts_select(PP_FONT_ROUNDED), PP_FONT_ROUNDED);
	CHECK(pp_font_body.aa != NULL && pp_font_title.aa != NULL);
	memset(pp_frame, 0, FRAME_BYTES);
	pp_text(&pp_font_body, 0, 0, "A", 0xFFFFFF);
	CHECK_EQ(pp_frame[0], 0xFFFFFF);
	CHECK_EQ(pp_frame[1], 0x767676);
	int others = 0;
	for (int y = 0; y < 24; y++)
		for (int x = 0; x < 12; x++)
			if ((y || x > 1) && pp_frame[y * pp_screen.w + x]) others++;
	CHECK_EQ(others, 0);
	pp_fill(0, 0, 12, 24, 0x204080);
	pp_text(&pp_font_body, 0, 0, "A", 0xFFFFFF);
	CHECK_EQ(pp_frame[0], 0xFFFFFF);
	CHECK_EQ(pp_frame[1], 0x8798BB);
	memset(pp_frame, 0, FRAME_BYTES);
	pp_text_clip(&pp_font_body, 0, 0, 1, 12, "A", 1, 0xFFFFFF);
	CHECK_EQ(pp_frame[0], 0);
	CHECK_EQ(pp_frame[1], 0x767676);
	pp_fonts_use(PP_STEP_2);
	CHECK(pp_font_body.aa == pp_cellfont_cell(PP_FONT_ROUNDED, 16, 32));
	memset(pp_frame, 0, FRAME_BYTES);
	pp_text(&pp_font_body, 0, 0, "A", 0xFFFFFF);
	CHECK_EQ(pp_frame[0], 0);
	/* The smaller text beside each step's body font, from the file's own cells. */
	static const int sw[PP_STEPS] = { 10, 12, 20 }, sh[PP_STEPS] = { 20, 24, 40 };
	for (int step = 0; step < PP_STEPS; step++) {
		pp_fonts_use(step);
		const struct pp_font *sm = pp_font_small();
		CHECK(sm->w == sw[step] && sm->h == sh[step] && sm->aa == pp_cellfont_cell(PP_FONT_ROUNDED, sw[step], sh[step]));
	}
	/* A pixel font (Departure): no smaller text than the body font's. */
	char dep[300];
	snprintf(dep, sizeof dep, "%s/%s", dir, pp_font_infos[PP_FONT_DEPARTURE].file);
	f = fopen(dep, "wb");
	CHECK(f && fwrite(file, 1, size, f) == size && !fclose(f));
	pp_fonts_use(PP_STEP_1);
	CHECK_EQ(pp_fonts_select(PP_FONT_DEPARTURE), PP_FONT_DEPARTURE);
	CHECK(pp_font_small() == &pp_font_body);
	unlink(dep);
	CHECK_EQ(pp_fonts_select(PP_FONT_CLASSIC), PP_FONT_CLASSIC);
	CHECK(pp_font_small()->aa == NULL && pp_font_small()->w == 10);
	/* Classic's: Spleen's 8 x 16 glyph centred in the 10 x 20 cell (doubled in the 20 x 40 one). */
	for (int step = PP_STEP_1; step <= PP_STEP_3; step += 2) {
		pp_fonts_use(step);
		const struct pp_font *sm = pp_font_small();
		memset(pp_frame, 0, FRAME_BYTES);
		pp_text(sm, 0, 0, "W", 0xFFFFFF);
		const int k = step == PP_STEP_1 ? 1 : 2;
		int x0 = 99, x1 = -1, y0 = 99, y1 = -1;
		for (int y = 0; y < 48; y++)
			for (int x = 0; x < 48; x++)
				if (pp_frame[y * pp_screen.w + x]) {
					if (x < x0) x0 = x;
					if (x > x1) x1 = x;
					if (y < y0) y0 = y;
					if (y > y1) y1 = y;
				}
		CHECK(x0 >= k && x1 < sm->w - k && y0 >= 2 * k && y1 < sm->h - 2 * k);
	}
	pp_fonts_use(PP_STEP_1);
	CHECK(pp_font_body.aa == NULL);
	memset(pp_frame, 0, FRAME_BYTES);
	pp_text(&pp_font_body, 0, 0, "A", 0xFFFFFF);
	CHECK(!memcmp(classic, pp_frame, sizeof classic));
	unlink(path);
	rmdir(dir);
}
