/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: hints. */
#include "hints.h"
#include "keyboard.h"
#include "layout.h"
#include "unit.h"

/* Footers: the button names in the accent, the rest in the text colour. */
static void hints_cells(const char *hints, int max_cols, pp_px *cells)
{
	/* The colour of each column's drawn pixels (0: none), on a cleared frame. */
	memset(pp_frame, 0, FRAME_BYTES);
	pp_hints_draw(&pp_font_body, 0, 0, max_cols, hints, 1, 2);
	for (int c = 0; c < 60; c++) {
		cells[c] = 0;
		for (int y = 0; y < 24; y++)
			for (int x = 0; x < 12; x++)
				if (pp_frame[y * pp_screen.w + c * 12 + x]) cells[c] = pp_frame[y * pp_screen.w + c * 12 + x];
	}
}

void test_hints(void)
{
	CHECK(pp_hints_is_button("A", 1)); CHECK(pp_hints_is_button("Select", 6)); CHECK(pp_hints_is_button("L1", 2));
	CHECK(pp_hints_is_button("Left/Right", 10)); CHECK(pp_hints_is_button("F+Start", 7));
	CHECK(!pp_hints_is_button("Open", 4)); CHECK(!pp_hints_is_button("3", 1)); CHECK(!pp_hints_is_button("Selected", 8));
	pp_px c[60];
	/* "A Open    B Back": A and B in the accent (1), the actions in the text colour (2). */
	hints_cells("A Open    B Back", 57, c);
	CHECK_EQ(c[0], 1); CHECK_EQ(c[1], 0); CHECK_EQ(c[2], 2); CHECK_EQ(c[5], 2); CHECK_EQ(c[10], 1); CHECK_EQ(c[12], 2);
	/* Two buttons in one pair; a pair with no button; an action that starts with a button's name. */
	hints_cells("L1 R1 Cursor  3 selected  Power Off  Start Paste here", 57, c);
	CHECK_EQ(c[0], 1); CHECK_EQ(c[3], 1); CHECK_EQ(c[6], 2);
	CHECK_EQ(c[14], 2); CHECK_EQ(c[16], 2);           /* "3 selected" */
	CHECK_EQ(c[26], 2); CHECK_EQ(c[32], 2);           /* "Power Off": no hint names Power any more */
	CHECK_EQ(c[37], 1); CHECK_EQ(c[43], 2); CHECK_EQ(c[49], 2); /* "Start Paste here": "here" too */
	/* Recent games' button, F or Menu: a button as a pair's first word only. */
	CHECK(pp_hints_word_is_button("Menu", 4, 1)); CHECK(pp_hints_word_is_button("F", 1, 1));
	CHECK(!pp_hints_word_is_button("Menu", 4, 0)); CHECK(!pp_hints_is_button("Menu", 4));
	CHECK(pp_hints_word_is_button("Start", 5, 0));
	CHECK(pp_hints_word_is_button("Select", 6, 1)); CHECK(!pp_hints_word_is_button("Select", 6, 0)); /* "Select Mark", "A Select" */
	hints_cells("Start Settings    Menu Recent", 57, c);
	CHECK_EQ(c[18], 1); CHECK_EQ(c[21], 1); CHECK_EQ(c[23], 2);
	hints_cells("F+Start Menu texto    F Recent", 57, c);
	CHECK_EQ(c[0], 1); CHECK_EQ(c[8], 2); CHECK_EQ(c[13], 2); CHECK_EQ(c[22], 1); CHECK_EQ(c[24], 2);
	/* Input test's footer: "Hold B" in the accent, "Back" in the text colour. */
	CHECK(pp_hints_is_button("Hold", 4));
	hints_cells("Hold B  Back", 57, c);
	CHECK_EQ(c[0], 1); CHECK_EQ(c[3], 1); CHECK_EQ(c[4], 0); CHECK_EQ(c[5], 1); CHECK_EQ(c[8], 2); CHECK_EQ(c[11], 2);
	/* Exactly the pixels pp_text_fit draws, cut or not: only the colours differ. */
	static const char *const lines[] = { "A Open    Start Settings    Menu Recent", "A Yes     B No",
	                                     "A Type  B Del  Start Done  Select Cancel  X Shift  Y Show",
	                                     "Left/Right Change    B Back", "Cancelling...", "" };
	static pp_px want[720 * 24]; /* the V4's width: main sets the screen */
	for (int i = 0; i < 6; i++) {
		for (int cols = 57; cols >= 2; cols -= 11) {
			memset(pp_frame, 0, FRAME_BYTES);
			int cut = pp_text_fit(&pp_font_body, 0, 0, cols, lines[i], strlen(lines[i]), 1);
			memcpy(want, pp_frame, sizeof want);
			memset(pp_frame, 0, FRAME_BYTES);
			CHECK_EQ(pp_hints_draw(&pp_font_body, 0, 0, cols, lines[i], 1, 3), cut);
			int same = 1;
			for (int k = 0; k < pp_screen.w * 24; k++) same &= !want[k] == !pp_frame[k];
			CHECK(same);
		}
	}
	/* The keyboard's footers fit the 57 columns of a 720 px footer, uncut. */
	struct pp_kb kb;
	memset(&kb, 0, sizeof kb);
	pp_kb_open(&kb, "Name", 1, 255, 0);
	CHECK(strlen(pp_kb_hints(&kb)) <= 57);
	pp_kb_open(&kb, "Password", 8, 63, 1);
	CHECK(strlen(pp_kb_hints(&kb)) <= 57);
	pp_kb_key(&kb, B_Y, 0);
	CHECK(strlen(pp_kb_hints(&kb)) <= 57);
	CHECK(strstr(pp_kb_hints(&kb), "Y Show") != NULL);
	/* One footer line. Longer hints: the gaps narrower, the widest first, only as
	 * much as needed, never below two spaces. */
	char line[160];
	CHECK(pp_hints_fit("A Open    B Back", 57, line, sizeof line) && !strcmp(line, "A Open    B Back"));
	CHECK(pp_hints_fit("999 selected    Start Paste    Y Actions    B Close", 50, line, sizeof line));
	CHECK(!strcmp(line, "999 selected   Start Paste    Y Actions    B Close"));
	CHECK(pp_hints_fit("999 selected    Start Paste    Y Actions    B Close", 48, line, sizeof line));
	CHECK(!strcmp(line, "999 selected   Start Paste   Y Actions   B Close"));
	CHECK(!pp_hints_fit("999 selected    Start Paste    Y Actions    B Close", 44, line, sizeof line));
	CHECK(!strcmp(line, "999 selected  Start Paste  Y Actions  B Close"));
	/* At 640 wide (50 columns) a password's Y Show goes; the rest stays. */
	struct pp_layout keep = pp_layout;
	pp_layout_make(&pp_layout_style_default, 640, 480, &pp_layout);
	CHECK_EQ(pp_layout.foot_cols, 50);
	CHECK(!strcmp(pp_kb_hints(&kb), "A Type  B Del  Start Done  Select Cancel  X Shift"));
	pp_layout = keep;
	pp_kb_clear(&kb);
}
