/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: a theme's values, PPTHM2 (themev2.h). */
#include "themev2.h"
#include "unit.h"

static void put32(uint8_t *b, uint32_t v) { b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); b[2] = (uint8_t)(v >> 16); b[3] = (uint8_t)(v >> 24); }

/* FNV-1a of the bytes after the header's checksum, as the item holds it. */
static void reseal(uint8_t *b)
{
	uint32_t h = 2166136261u;
	for (size_t i = THM_HEAD; i < THM_BYTES; i++) h = (h ^ b[i]) * 16777619u;
	put32(b + 16, h);
}

/* A theme with every kind of value set: the row view, two faces, Pixel-like lengths. */
static void sample(struct pp_thm *t)
{
	thm_hangar(t, 0);
	t->v[THM_VIEW_HOME] = HV_ROW;
	t->v[THM_ROLE + PR_BACKGROUND] = 0xF1E7D4;
	t->v[THM_FONT_BODY] = 4;
	t->v[THM_BARS] = THM_BARS_NONE;
	t->v[THM_TITLE_LINE] = THM_LINE_DOTTED;
	t->v[THM_TITLE_LINE_PX] = 2;
	t->v[THM_ROW] = THM_ROW_NOTCHED;
	t->v[THM_BORDER] = 2;
	t->v[THM_BG] = THM_BG_TILE;
	t->v[THM_HOME_BG] = 1;
	snprintf(t->face[0], THM_FACE_NAME, "title");
	snprintf(t->face[1], THM_FACE_NAME, "text");
	t->v[THM_FONT_FACE + TR_HOME_NAME] = 1;
	t->v[THM_FONT_PX + TR_HOME_NAME] = 37;
	t->v[THM_FONT_PX_LARGE + TR_HOME_NAME] = 37;
	t->v[THM_FONT_CASE + TR_HOME_NAME] = THM_CASE_UPPER;
	t->v[THM_FONT_FACE + TR_HOME_COUNT] = 2;
	t->v[THM_FONT_PX + TR_HOME_COUNT] = 25;
	t->v[THM_FONT_PX_LARGE + TR_HOME_COUNT] = 30;
	t->v[THM_HOME_ROW_X] = 144;
	t->v[THM_HOME_ROW_STEP] = 177;
	t->v[THM_HOME_NAME_W] = 540;
	t->v[THM_HOME_BAR_OPACITY] = 933300;
}

void test_themev2(void)
{
	static struct pp_thm t, back;
	static uint8_t b[THM_BYTES + 8], d[THM_BYTES + 8];
	char why[120];
	/* Round trip: every value and face back as written. */
	sample(&t);
	CHECK_EQ(thm_check(&t, why, sizeof why), 0);
	CHECK_EQ(thm_encode(&t, b, sizeof b, why, sizeof why), 0);
	CHECK(!memcmp(b, THM_MAGIC, 8));
	CHECK_EQ(thm_decode(&back, b, THM_BYTES, why, sizeof why), 0);
	CHECK(!memcmp(&t, &back, sizeof t));
	CHECK_STR(thm_face(&back, TR_HOME_NAME), "title");
	CHECK_STR(thm_face(&back, TR_HOME_COUNT), "text");
	CHECK_STR(thm_face(&back, TR_HOME_HELP), ""); /* the menu's own font */
	struct pp_roles r;
	thm_roles(&back, &r);
	CHECK_EQ(r.background, 0xF1E7D4u);
	/* Short room to encode into: refused. */
	CHECK_EQ(thm_encode(&t, b, THM_BYTES - 1, why, sizeof why), -1);
	/* Damage, one kind at a time: each refused whole, with a reason, the values cleared. */
	for (int k = 0; k < 12; k++) {
		size_t len = THM_BYTES;
		memcpy(d, b, THM_BYTES);
		switch (k) {
		case 0: d[5] = '1'; break;                                        /* another magic: PPTHM1 */
		case 1: len = THM_BYTES - 1; break;                               /* cut short */
		case 2: len = THM_BYTES + 4; break;                               /* longer than this menu's */
		case 3: put32(d + 8, THM_COUNT + 1); reseal(d); break;            /* another count of values */
		case 4: put32(d + 12, THM_FACES - 1); reseal(d); break;           /* another count of faces */
		case 5: d[THM_HEAD + 4 * THM_BORDER] ^= 1; break;                 /* a value changed: the checksum */
		case 6: put32(d + THM_HEAD + 4 * THM_BORDER, 5); reseal(d); break;            /* out of range, sealed */
		case 7: put32(d + THM_HEAD + 4 * (THM_ROLE + PR_TEXT), 0x1000000); reseal(d); break; /* a colour too big */
		case 8: put32(d + THM_HEAD + 4 * THM_VIEW_HOME, HV_COUNT); reseal(d); break;  /* no such view */
		case 9: d[THM_HEAD + 4 * THM_COUNT + 2] = 'X'; reseal(d); break;  /* a face name with a capital */
		case 10: put32(d + THM_HEAD + 4 * (THM_FONT_FACE + TR_HOME_HELP), 3); reseal(d); break; /* a face not named */
		case 11: put32(d + THM_HEAD + 4 * (THM_FONT_PX + TR_HOME_NAME), 2); reseal(d); break;   /* a face without a size */
		}
		why[0] = 0;
		memset(&back, 0x55, sizeof back);
		int rc = thm_decode(&back, d, len, why, sizeof why);
		if (rc == 0) fprintf(stderr, "values damage %d not refused\n", k);
		CHECK_EQ(rc, -1);
		CHECK(why[0] != 0);
		CHECK_EQ(back.v[THM_VIEW_HOME], 0);
		CHECK_EQ(back.face[0][0], 0);
	}
	/* The artwork view needs stripes across the screen. */
	sample(&t);
	t.v[THM_VIEW_HOME] = HV_ARTWORK;
	t.v[THM_HOME_STRIPES_VISIBLE] = 0;
	CHECK_EQ(thm_check(&t, why, sizeof why), -1);
	t.v[THM_HOME_STRIPES_VISIBLE] = 4150000;
	CHECK_EQ(thm_check(&t, why, sizeof why), 0);
	/* The word lists. */
	CHECK_EQ(thm_word(thm_home_views, HV_COUNT, "row"), HV_ROW);
	CHECK_EQ(thm_word(thm_home_views, HV_COUNT, "shelf"), -1);
	CHECK_EQ(thm_word(thm_body_fonts, THM_BODY_FONTS, "departure"), 4);
}

/* Hangar - List and Hangar - Grid: Hangar's roles, Ubuntu, filled bars, a solid title line of the layout's height, bar
 * rows, no border, scroll bars, no background picture; each valid as an item. */
void test_themev2_hangar(void)
{
	static struct pp_thm t;
	static uint8_t b[THM_BYTES];
	char why[120];
	struct pp_roles want, got;
	pp_roles_hangar(&want);
	for (int grid = 0; grid < 2; grid++) {
		thm_hangar(&t, grid);
		CHECK_EQ(thm_check(&t, why, sizeof why), 0);
		CHECK_EQ(thm_encode(&t, b, sizeof b, why, sizeof why), 0);
		CHECK_EQ(t.v[THM_VIEW_HOME], grid ? HV_GRID : HV_LIST);
		CHECK_EQ(t.v[THM_VIEW_GAMES], GV_LIST_PREVIEW);
		thm_roles(&t, &got);
		CHECK(!memcmp(&got, &want, sizeof got));
		CHECK_STR(thm_body_fonts[t.v[THM_FONT_BODY]], "ubuntu");
		CHECK_EQ(t.v[THM_BARS], THM_BARS_FILLED);
		CHECK_EQ(t.v[THM_TITLE_LINE], THM_LINE_SOLID);
		CHECK_EQ(t.v[THM_TITLE_LINE_PX], 0);
		CHECK_EQ(t.v[THM_ROW], THM_ROW_BAR);
		CHECK_EQ(t.v[THM_BORDER], 0);
		CHECK_EQ(t.v[THM_SCROLL], THM_SCROLL_BAR);
		CHECK_EQ(t.v[THM_BG], THM_BG_NONE);
		CHECK_EQ(t.v[THM_HOME_BG], 0);
		CHECK_EQ(t.v[THM_MOVE_MS], 220);
		for (int r = 0; r < TR_COUNT; r++) CHECK_STR(thm_face(&t, r), "");
	}
}
