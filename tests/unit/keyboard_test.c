/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: keyboard. */
#include "keyboard.h"
#include "unit.h"

static int kb_type(struct pp_kb *kb, const char *s)
{
	/* Moves to each character the way the D-pad does, then A. Returns how many were typed. */
	int typed = 0;
	for (; *s; s++) {
		int found = 0;
		for (int layer = 0; layer < 3 && !found; layer++) {
			kb->symbols = layer == 2; kb->shift = layer == 1;
			for (int r = 0; r < 4 && !found; r++) {
				const char *row = pp_kb_row_chars(kb, r), *at = strchr(row, *s);
				if (at && *s) { kb->row = r; kb->col = (int)(at - row); found = 1; }
			}
		}
		if (*s == ' ') { kb->row = 4; kb->col = 2; found = 1; }
		if (!found) return -1;
		int before = kb->len;
		pp_kb_key(kb, B_A, 0);
		typed += kb->len > before;
	}
	return typed;
}

/* The text cursor: L1 and R1 move it a whole character, typing goes in at it, B deletes the
 * character before it. */
static void test_keyboard_cursor(void)
{
	struct pp_kb kb;
	pp_kb_open(&kb, "Rename", 1, 255, 0);
	CHECK_EQ(kb.cur, 0);
	pp_kb_key(&kb, B_L1, 0); CHECK_EQ(kb.cur, 0); /* nothing to the left of an empty text */
	pp_kb_key(&kb, B_R1, 0); CHECK_EQ(kb.cur, 0);
	pp_kb_key(&kb, B_B, 0); CHECK_EQ(kb.len, 0);
	CHECK_EQ(kb_type(&kb, "ac"), 2); CHECK_EQ(kb.cur, 2);
	pp_kb_key(&kb, B_L1, 0); CHECK_EQ(kb.cur, 1);
	CHECK_EQ(kb_type(&kb, "b"), 1); CHECK_STR(kb.text, "abc"); CHECK_EQ(kb.cur, 2); /* typed at the cursor */
	pp_kb_key(&kb, B_L1, 0); pp_kb_key(&kb, B_L1, 0); pp_kb_key(&kb, B_L1, 1); CHECK_EQ(kb.cur, 0); /* stops */
	CHECK_EQ(kb_type(&kb, "_"), 1); CHECK_STR(kb.text, "_abc"); CHECK_EQ(kb.cur, 1); /* at the start */
	pp_kb_key(&kb, B_B, 0); CHECK_STR(kb.text, "abc"); CHECK_EQ(kb.cur, 0); /* the first character */
	pp_kb_key(&kb, B_B, 0); CHECK_STR(kb.text, "abc"); CHECK_EQ(kb.cur, 0); /* nothing before the cursor */
	pp_kb_key(&kb, B_R1, 0); pp_kb_key(&kb, B_B, 0); CHECK_STR(kb.text, "bc"); CHECK_EQ(kb.cur, 0);
	for (int i = 0; i < 5; i++) pp_kb_key(&kb, B_R1, 1);
	CHECK_EQ(kb.cur, 2); /* stops at the end */
	pp_kb_key(&kb, B_B, 0); CHECK_STR(kb.text, "b"); CHECK_EQ(kb.len, 1); /* at the end */
	/* Keys that type nothing leave the cursor alone; the D-pad moves on the keys only. */
	pp_kb_key(&kb, B_X, 0); pp_kb_key(&kb, B_X, 0); pp_kb_key(&kb, B_LEFT, 0); pp_kb_key(&kb, B_DOWN, 0);
	CHECK_EQ(kb.cur, 1);

	/* UTF-8: a whole character at a time, never into the middle of one. */
	pp_kb_set_text(&kb, "Caf\xc3\xa9 \xe2\x98\x95.gba");
	CHECK_EQ(kb.len, 13); CHECK_EQ(kb.cur, 13); /* at the end */
	for (int i = 0; i < 4; i++) pp_kb_key(&kb, B_L1, 0);
	CHECK_EQ(kb.cur, 9); /* before ".gba", after the cup */
	pp_kb_key(&kb, B_L1, 0); CHECK_EQ(kb.cur, 6); /* over the three bytes of U+2615 */
	pp_kb_key(&kb, B_L1, 0); pp_kb_key(&kb, B_L1, 0); CHECK_EQ(kb.cur, 3); /* the space, the two of U+00E9 */
	pp_kb_key(&kb, B_R1, 0); CHECK_EQ(kb.cur, 5);
	CHECK_EQ(kb_type(&kb, "!"), 1); CHECK_STR(kb.text, "Caf\xc3\xa9! \xe2\x98\x95.gba"); CHECK_EQ(kb.cur, 6);
	pp_kb_key(&kb, B_B, 0); pp_kb_key(&kb, B_B, 0); CHECK_STR(kb.text, "Caf \xe2\x98\x95.gba"); CHECK_EQ(kb.cur, 3);
	pp_kb_key(&kb, B_R1, 0); pp_kb_key(&kb, B_R1, 0); CHECK_EQ(kb.cur, 7);
	pp_kb_key(&kb, B_B, 0); CHECK_STR(kb.text, "Caf .gba"); CHECK_EQ(kb.cur, 4);
	/* A bad byte is one character, as it is drawn ('?'): stepped over and deleted alone. */
	pp_kb_set_text(&kb, "a\x80\xc3" "b");
	CHECK_EQ(kb.cur, 4);
	pp_kb_key(&kb, B_L1, 0); CHECK_EQ(kb.cur, 3);
	pp_kb_key(&kb, B_L1, 0); CHECK_EQ(kb.cur, 2);
	pp_kb_key(&kb, B_B, 0); CHECK_EQ(kb.len, 3); CHECK_STR(kb.text, "a\xc3" "b"); CHECK_EQ(kb.cur, 1);
	/* The maximum still holds with the cursor inside: nothing typed, the text as it was. */
	pp_kb_open(&kb, "Name", 0, 4, 0);
	CHECK_EQ(kb_type(&kb, "wxyz"), 4);
	pp_kb_key(&kb, B_L1, 0); pp_kb_key(&kb, B_L1, 0);
	CHECK_EQ(kb_type(&kb, "q"), 0); CHECK_STR(kb.text, "wxyz"); CHECK_EQ(kb.cur, 2);
	CHECK_STR(kb.msg, "Name too long"); /* a name: Files */
	/* A long name: the field scrolls so that the cursor is always in it, with room for the bar. */
	char big[256];
	memset(big, 'n', 200); big[200] = 0;
	pp_kb_open(&kb, "Rename", 1, 255, 0);
	pp_kb_set_text(&kb, big);
	int cols = pp_kb_field_cols(&kb);
	CHECK(cols > 20 && cols < 60);
	CHECK_EQ(kb.view, 200 - (cols - 1)); /* the end in view */
	for (int i = 0; i < 200; i++) {
		pp_kb_key(&kb, B_L1, 1);
		CHECK(kb.view <= kb.cur && kb.cur - kb.view <= cols - 1);
	}
	CHECK_EQ(kb.cur, 0); CHECK_EQ(kb.view, 0);
	pp_kb_key(&kb, B_R1, 0); CHECK_EQ(kb.view, 0); /* no jump while it fits */
	/* Deleting from the end pulls the text back in, so the field stays full. */
	pp_kb_set_text(&kb, big);
	for (int i = 0; i < 150; i++) pp_kb_key(&kb, B_B, 0);
	CHECK_EQ(kb.len, 50); CHECK_EQ(kb.cur, 50); CHECK_EQ(50 - kb.view, cols - 1);
	pp_kb_clear(&kb); CHECK_EQ(kb.cur, 0); CHECK_EQ(kb.view, 0);
	/* A password: the cursor moves the same; text shown hidden or not is the same text. */
	pp_kb_open(&kb, "Password", 8, 63, 1);
	CHECK_EQ(kb_type(&kb, "secrt"), 5);
	pp_kb_key(&kb, B_L1, 0); pp_kb_key(&kb, B_L1, 0); pp_kb_key(&kb, B_Y, 0);
	CHECK_EQ(kb_type(&kb, "e"), 1); CHECK_STR(kb.text, "secert"); CHECK_EQ(kb.cur, 4);
	pp_kb_clear(&kb);
}

void test_keyboard(void)
{
	struct pp_kb kb;
	int sp;
	pp_kb_open(&kb, "Password for Home", 8, 63, 1);
	CHECK_EQ(kb.row, 1); CHECK_EQ(kb.col, 0); CHECK_EQ(pp_kb_current(&kb, &sp), 'q'); CHECK_EQ(sp, KS_CHAR);
	CHECK_EQ(kb.hidden, 0); /* shown until Y or Show: typing on a D-pad goes wrong easily */
	CHECK_EQ(pp_kb_key(&kb, B_A, 0), KB_NONE); CHECK_STR(kb.text, "q");
	pp_kb_key(&kb, B_RIGHT, 0); pp_kb_key(&kb, B_A, 0); CHECK_STR(kb.text, "qw");
	pp_kb_key(&kb, B_X, 0); CHECK_EQ(kb.shift, 1); pp_kb_key(&kb, B_A, 0); CHECK_STR(kb.text, "qwW");
	pp_kb_key(&kb, B_X, 0); CHECK_EQ(kb.shift, 0); /* a toggle, as Caps Lock */
	pp_kb_key(&kb, B_B, 0); CHECK_STR(kb.text, "qw");
	/* Every printable ASCII character is somewhere, and nothing else. */
	char seen[128] = { 0 };
	for (int layer = 0; layer < 3; layer++) {
		kb.symbols = layer == 2; kb.shift = layer == 1;
		for (int r = 0; r < 4; r++) {
			for (const char *c = pp_kb_row_chars(&kb, r); *c; c++) {
				CHECK(*c > 32 && *c < 127);
				seen[(int)*c] = 1;
			}
		}
	}
	for (int c = 33; c < 127; c++) CHECK(seen[c]);
	kb.symbols = kb.shift = 0;
	/* Limits: 63 at most, 8 at least, Start is Done. */
	pp_kb_clear(&kb);
	CHECK_EQ(kb_type(&kb, "a b!C\"d#e$"), 10); CHECK_STR(kb.text, "a b!C\"d#e$");
	pp_kb_clear(&kb); CHECK_EQ(kb.len, 0); CHECK_STR(kb.text, "");
	CHECK_EQ(kb_type(&kb, "1234567"), 7);
	CHECK_EQ(pp_kb_key(&kb, B_START, 0), KB_NONE); CHECK(strstr(kb.msg, "At least 8") != NULL);
	CHECK_EQ(kb_type(&kb, "8"), 1);
	CHECK_EQ(pp_kb_key(&kb, B_START, 0), KB_DONE); CHECK_STR(kb.text, "12345678");
	pp_kb_clear(&kb);
	char longer[80];
	memset(longer, 'z', 70); longer[70] = 0;
	CHECK_EQ(kb_type(&kb, longer), 63); CHECK_EQ(kb.len, 63); CHECK(strstr(kb.msg, "At most 63") != NULL);
	pp_kb_key(&kb, B_B, 0); CHECK_EQ(kb.len, 62); CHECK_STR(kb.msg, "");
	/* Done and Cancel keys, Select. */
	kb.row = 4; kb.col = 6; pp_kb_current(&kb, &sp); CHECK_EQ(sp, KS_DONE);
	CHECK_EQ(pp_kb_key(&kb, B_A, 0), KB_DONE);
	kb.col = 5; pp_kb_current(&kb, &sp); CHECK_EQ(sp, KS_CANCEL); CHECK_EQ(pp_kb_key(&kb, B_A, 0), KB_CANCEL);
	CHECK_EQ(pp_kb_key(&kb, B_SELECT, 0), KB_CANCEL);
	/* Show and Hide: Y, or the key; nothing for text that isn't a password. */
	pp_kb_key(&kb, B_Y, 0); CHECK_EQ(kb.hidden, 1);
	kb.row = 4; kb.col = 4; pp_kb_key(&kb, B_A, 0); CHECK_EQ(kb.hidden, 0);
	/* Delete key and B on empty text. */
	pp_kb_clear(&kb); kb.row = 4; kb.col = 3; pp_kb_key(&kb, B_A, 0); CHECK_EQ(kb.len, 0);
	pp_kb_key(&kb, B_B, 0); CHECK_EQ(kb.len, 0);
	/* The D-pad: round the row, down to the key below, the bottom row by position. */
	kb.row = 1; kb.col = 0; pp_kb_key(&kb, B_LEFT, 0); CHECK_EQ(kb.col, 10);
	pp_kb_key(&kb, B_RIGHT, 0); CHECK_EQ(kb.col, 0);
	pp_kb_key(&kb, B_LEFT, 1); CHECK_EQ(kb.col, 0); /* held: stops at the end */
	kb.row = 3; kb.col = 9; pp_kb_key(&kb, B_DOWN, 0); CHECK_EQ(kb.row, 4); CHECK_EQ(kb.col, 5); /* '?' to Cancel */
	pp_kb_key(&kb, B_UP, 0); CHECK_EQ(kb.row, 3); CHECK_EQ(kb.col, 8); /* the key nearest Cancel's middle */
	kb.row = 4; kb.col = 2; pp_kb_key(&kb, B_UP, 0); CHECK_EQ(kb.row, 3); CHECK_EQ(kb.col, 4); /* Space to 'b' */
	kb.row = 0; pp_kb_key(&kb, B_UP, 0); CHECK_EQ(kb.row, 4);
	pp_kb_key(&kb, B_DOWN, 0); CHECK_EQ(kb.row, 0);
	pp_kb_key(&kb, B_UP, 1); CHECK_EQ(kb.row, 0);
	/* Files: a name to start from, any UTF-8 in it deleted a character at a time; 255 at most. */
	pp_kb_open(&kb, "Rename", 1, 255, 0);
	pp_kb_set_text(&kb, "Caf\xc3\xa9 \xe2\x98\x95.gba");
	CHECK_EQ(kb.len, 13);
	for (int i = 0; i < 4; i++) pp_kb_key(&kb, B_B, 0);
	CHECK_STR(kb.text, "Caf\xc3\xa9 \xe2\x98\x95");
	pp_kb_key(&kb, B_B, 0); CHECK_STR(kb.text, "Caf\xc3\xa9 ");
	pp_kb_key(&kb, B_B, 0); pp_kb_key(&kb, B_B, 0); CHECK_STR(kb.text, "Caf");
	CHECK_EQ(pp_kb_key(&kb, B_START, 0), KB_DONE);
	char big[400];
	memset(big, 'n', 300); big[300] = 0;
	pp_kb_set_text(&kb, big); CHECK_EQ(kb.len, 255);
	memcpy(big + 254, "\xc3\xa9", 2);
	pp_kb_set_text(&kb, big); CHECK_EQ(kb.len, 254); /* not half a character */
	pp_kb_clear(&kb);
	/* Symbols: the last row is shorter; the cursor stays on a key. */
	kb.row = 3; kb.col = 10; kb.symbols = 0;
	kb.row = 4; kb.col = 1; pp_kb_key(&kb, B_A, 0); CHECK_EQ(kb.symbols, 1);
	kb.row = 3; kb.col = 10; pp_kb_key(&kb, B_RIGHT, 1); CHECK_EQ(kb.col, 8);
	CHECK_STR(pp_kb_row_chars(&kb, 1), "!@#$%^&*()_");
	pp_kb_key(&kb, B_X, 0); CHECK_EQ(kb.symbols, 0); CHECK_EQ(kb.shift, 1); /* Shift from symbols: capitals */
	/* Text that isn't a password: no Show/Hide, no minimum. */
	pp_kb_open(&kb, "Name", 0, 10, 0);
	pp_kb_key(&kb, B_Y, 0); CHECK_EQ(kb.hidden, 0);
	CHECK_EQ(pp_kb_key(&kb, B_START, 0), KB_DONE);
	CHECK_EQ(kb_type(&kb, "abcdefghijkl"), 10);
	pp_kb_open(&kb, "x", 5, 500, 0); CHECK_EQ(kb.max_len, PP_KB_MAX);
	test_keyboard_cursor();
}
