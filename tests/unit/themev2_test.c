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
	t->v[THM_IV(TI_HOME_NAME, TIV_PLACED)] = 1;
	t->v[THM_IV(TI_HOME_NAME, TIV_X)] = 52;
	t->v[THM_IV(TI_HOME_NAME, TIV_Y)] = t->v[THM_IV(TI_HOME_NAME, TIV_Y_LARGE)] = 178;
	t->v[THM_IV(TI_HOME_NAME, TIV_W)] = 540;
	t->v[THM_IV(TI_HOME_HELP, TIV_BAR)] = 933300;
	t->v[THM_IV(TI_GAMES_PLACE, TIV_COLOUR)] = THM_COLOUR_ROLE | PR_TEXT_DIM;
	t->v[THM_IV(TI_GAMES_NAME, TIV_COLOUR)] = THM_COLOUR_RGB | 0x123456;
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
	for (int k = 0; k < 16; k++) {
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
		case 12: put32(d + THM_HEAD + 4 * THM_IV(TI_GAMES_PLACE, TIV_OX), THM_MILLION + 1); reseal(d); break; /* origin past 1 */
		case 13: put32(d + THM_HEAD + 4 * THM_IV(TI_HOME_CLOCK, TIV_ALIGN), THM_ALIGN_COUNT); reseal(d); break; /* no such align */
		case 14: put32(d + THM_HEAD + 4 * THM_IV(TI_GAMES_NAME, TIV_COLOUR), THM_COLOUR_ROLE | PP_ROLE_COUNT); reseal(d); break;
		case 15: put32(d + THM_HEAD + 4 * THM_IV(TI_HOME_STATUS, TIV_COLOUR), 0x03000000); reseal(d); break; /* no such kind */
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

/* A placed item's box: its point at pos, rounded down (home.info's across rounded up, as the line was always centred),
 * never left of the screen; the pad round the text; the text aligned in a wider box. */
void test_themev2_place(void)
{
	static struct pp_thm t;
	struct thm_box b;
	thm_hangar(&t, 0);
	int32_t *v = &t.v[THM_IV(TI_GAMES_PLACE, 0)];
	v[TIV_PLACED] = 1;
	v[TIV_X] = 698, v[TIV_Y] = 440, v[TIV_Y_LARGE] = 432;
	v[TIV_OX] = v[TIV_OY] = THM_MILLION; /* bottom right */
	thm_place(&t, TI_GAMES_PLACE, 0, 49, 24, &b);
	CHECK_EQ(b.x, 649);
	CHECK_EQ(b.y, 416);
	CHECK_EQ(b.w, 49);
	CHECK_EQ(b.h, 24);
	CHECK_EQ(b.tx, 649);
	CHECK_EQ(b.ty, 416);
	thm_place(&t, TI_GAMES_PLACE, 1, 49, 32, &b); /* Large: its own y */
	CHECK_EQ(b.y, 400);
	v[TIV_OX] = v[TIV_OY] = THM_MILLION / 2; /* centred: the offset rounded down */
	v[TIV_PAD_X] = 6, v[TIV_PAD_Y] = 3;
	thm_place(&t, TI_GAMES_PLACE, 0, 49, 24, &b);
	CHECK_EQ(b.w, 61);
	CHECK_EQ(b.h, 30);
	CHECK_EQ(b.x, 698 - 30);
	CHECK_EQ(b.y, 440 - 15);
	CHECK_EQ(b.tx, 698 - 30 + 6);
	CHECK_EQ(b.ty, 440 - 15 + 3);
	memcpy(&t.v[THM_IV(TI_HOME_INFO, 0)], v, sizeof(int32_t) * TIV_COUNT); /* home.info: rounded up across */
	thm_place(&t, TI_HOME_INFO, 0, 49, 24, &b);
	CHECK_EQ(b.x, 698 - 31);
	CHECK_EQ(b.y, 440 - 15);
	v[TIV_X] = 10; /* never left of the screen */
	thm_place(&t, TI_GAMES_PLACE, 0, 49, 24, &b);
	CHECK_EQ(b.x, 0);
	CHECK_EQ(b.tx, 6);
	/* A box wider than the text: the text left, centred or right in it, inside the pad. */
	v[TIV_X] = 100, v[TIV_OX] = v[TIV_OY] = 0, v[TIV_W] = 200;
	for (int a = 0; a < THM_ALIGN_COUNT; a++) {
		v[TIV_ALIGN] = a;
		thm_place(&t, TI_GAMES_PLACE, 0, 50, 24, &b);
		CHECK_EQ(b.w, 200);
		CHECK_EQ(b.tx, 100 + 6 + (a == THM_ALIGN_LEFT ? 0 : a == THM_ALIGN_CENTRE ? 69 : 138));
	}
	/* A text wider than the box: from the pad, whatever the alignment. */
	thm_place(&t, TI_GAMES_PLACE, 0, 400, 24, &b);
	CHECK_EQ(b.tx, 106);
	/* The help's and the info line's widest: their pads and margins; the help from its place to the margin with
	 * origin x 0. */
	t.v[THM_IV(TI_HOME_HELP, TIV_PAD_X)] = 10, t.v[THM_HOME_HELP_MARGIN] = 9, t.v[THM_IV(TI_HOME_HELP, TIV_X)] = 12;
	CHECK_EQ(thm_help_max(&t, 640), 640 - 12 - 10 - 9);
	t.v[THM_IV(TI_HOME_HELP, TIV_OX)] = THM_MILLION / 2;
	CHECK_EQ(thm_help_max(&t, 640), 640 - 20 - 18);
	t.v[THM_IV(TI_HOME_INFO, TIV_PAD_X)] = 16, t.v[THM_HOME_INFO_MARGIN] = 9;
	CHECK_EQ(thm_info_max(&t, 720), 720 - 32 - 18);
}

/* thm_home_check on a row view measured in cells (12 px a column, 24 px a line): each rule refuses with the items it
 * names; the view as set up passes. */
static int cell_w(void *u, int r, const char *s) { (void)u, (void)r; return 12 * (int)strlen(s); }
static int cell_h(void *u, int r) { (void)u, (void)r; return 24; }
static int cell_covers(void *u, int r, const char *s) { (void)u, (void)r; return !strchr(s, '~'); }
static int cell_help(void *u, const char *s, int max) { (void)max; return cell_w(u, 0, s); }

static void row_view(struct pp_thm *t)
{
	thm_hangar(t, 0);
	t->v[THM_VIEW_HOME] = HV_ROW;
	t->v[THM_HOME_STATUS_CLOCK] = THM_CLOCK_JOINED;
	t->v[THM_HOME_ROW_Y] = 352, t->v[THM_HOME_ROW_STEP] = 177, t->v[THM_HOME_ICON_SIZE] = 126, t->v[THM_HOME_ICON_SIZE_SELECTED] = 176;
	static const int32_t place[][TIV_COUNT] = { /* placed, visible, x, y, y large, ox, oy, w, align, colour, pad x, y, bar */
		[TI_HOME_NAME] = { 1, 1, 52, 178, 178, 0, 0, 540, 0, 0, 0, 0, 0 },
		[TI_HOME_COUNT] = { 1, 1, 52, 218, 218, 0, 0, 0, 0, 0, 0, 0, 0 },
		[TI_HOME_HELP] = { 1, 1, 12, 472, 472, 0, THM_MILLION, 0, 0, 0, 0, 0, 0 },
		[TI_HOME_STATUS] = { 1, 1, 628, 18, 18, THM_MILLION, THM_MILLION / 2, 0, 0, 0, 0, 0, 0 },
	};
	for (int i = 0; i <= TI_HOME_STATUS; i++)
		if (place[i][TIV_PLACED]) memcpy(&t->v[THM_IV(i, 0)], place[i], sizeof place[i]);
}

void test_themev2_home_check(void)
{
	static struct pp_thm t;
	char why[160];
	static const char *const titles[] = { "Game Boy Advance", "Settings" }, *const hints[] = { "X Search    Start Settings" };
	static const char *const clocks[] = { "12:59 pm" }, *const osd[] = { "Vol 100" };
	const struct thm_measure m = { NULL, cell_w, cell_h, cell_covers, cell_help };
	struct thm_texts x = { titles, 2, hints, 1, NULL, 0, "9999 games", clocks, 1, osd, 1, "%s - %s", 1 };
	row_view(&t);
	CHECK_EQ(thm_home_check(&t, 640, 480, 0, &m, &x, why, sizeof why), 0);
	/* The status's widest: "TEST  100%", the clock and the icons, from its place to the right. */
	t.v[THM_IV(TI_HOME_STATUS, TIV_X)] = 400;
	t.v[THM_IV(TI_HOME_STATUS, TIV_OX)] = 0;
	CHECK_EQ(thm_home_check(&t, 640, 480, 0, &m, &x, why, sizeof why), -1);
	CHECK_STR(why, "home.status is off the screen");
	/* Two items over each other. */
	row_view(&t);
	t.v[THM_IV(TI_HOME_COUNT, TIV_Y)] = 190;
	CHECK_EQ(thm_home_check(&t, 640, 480, 0, &m, &x, why, sizeof why), -1);
	CHECK_STR(why, "home.name reaches home.count");
	t.v[THM_IV(TI_HOME_COUNT, TIV_VISIBLE)] = 0; /* hidden: not checked */
	CHECK_EQ(thm_home_check(&t, 640, 480, 0, &m, &x, why, sizeof why), 0);
	/* Only Large's place in the way: at Large text only. */
	row_view(&t);
	t.v[THM_IV(TI_HOME_COUNT, TIV_Y_LARGE)] = 280;
	CHECK_EQ(thm_home_check(&t, 640, 480, 0, &m, &x, why, sizeof why), 0);
	CHECK_EQ(thm_home_check(&t, 640, 480, 1, &m, &x, why, sizeof why), -1);
	CHECK_STR(why, "home.count reaches the icons");
	/* A name wider than home.name's size. */
	row_view(&t);
	t.v[THM_IV(TI_HOME_NAME, TIV_W)] = 100;
	CHECK_EQ(thm_home_check(&t, 640, 480, 0, &m, &x, why, sizeof why), -1);
	CHECK_STR(why, "a name does not fit home.name's size");
	/* The help wider than its room: a line without Recent games' hint only (55 columns, 660 px). */
	row_view(&t);
	static const char *const wide[] = { "X Search    Start Settings                  Select Recent" };
	x.rhints = wide, x.nrhints = 1;
	CHECK_EQ(thm_home_check(&t, 640, 480, 0, &m, &x, why, sizeof why), 0);
	x.hints = wide;
	CHECK_EQ(thm_home_check(&t, 640, 480, 0, &m, &x, why, sizeof why), -1);
	CHECK_STR(why, "the help does not fit the screen");
	x.hints = hints;
	/* One with it that fits is clear of the other items too. */
	static const char *const recent[] = { "X Search    Start Settings    Select Recent" };
	x.rhints = recent;
	t.v[THM_IV(TI_HOME_COUNT, TIV_X)] = 400;
	t.v[THM_IV(TI_HOME_COUNT, TIV_Y)] = 448;
	CHECK_EQ(thm_home_check(&t, 640, 480, 0, &m, &x, why, sizeof why), -1);
	CHECK_STR(why, "home.count reaches home.help");
	x.nrhints = 0;
	CHECK_EQ(thm_home_check(&t, 640, 480, 0, &m, &x, why, sizeof why), 0);
	/* A character the help's atlas lacks, with need_cover only. */
	row_view(&t);
	static const char *const odd[] = { "A Open~" };
	x.hints = odd;
	CHECK_EQ(thm_home_check(&t, 640, 480, 0, &m, &x, why, sizeof why), -1);
	CHECK_STR(why, "the help has a character its atlas lacks");
	x.need_cover = 0;
	CHECK_EQ(thm_home_check(&t, 640, 480, 0, &m, &x, why, sizeof why), 0);
	/* The clock apart: its own box, apart from the status's. */
	t.v[THM_HOME_STATUS_CLOCK] = THM_CLOCK_APART;
	static const int32_t clock[TIV_COUNT] = { 1, 1, 560, 6, 6, 0, 0, 0, 0, 0, 0, 0, 0 };
	memcpy(&t.v[THM_IV(TI_HOME_CLOCK, 0)], clock, sizeof clock);
	CHECK_EQ(thm_home_check(&t, 640, 480, 0, &m, &x, why, sizeof why), -1);
	CHECK_STR(why, "home.clock is off the screen");
	t.v[THM_IV(TI_HOME_CLOCK, TIV_X)] = 400;
	CHECK_EQ(thm_home_check(&t, 640, 480, 0, &m, &x, why, sizeof why), -1);
	CHECK_STR(why, "home.status reaches home.clock");
	t.v[THM_IV(TI_HOME_CLOCK, TIV_X)] = 12;
	CHECK_EQ(thm_home_check(&t, 640, 480, 0, &m, &x, why, sizeof why), 0);
	/* List and grid homes: nothing of theirs here. */
	t.v[THM_VIEW_HOME] = HV_LIST;
	t.v[THM_IV(TI_HOME_CLOCK, TIV_X)] = 9000;
	CHECK_EQ(thm_home_check(&t, 640, 480, 0, &m, &x, why, sizeof why), 0);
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
		/* Every text item in the view's own place, shown but List + preview's name and place. */
		for (int i = 0; i < TI_COUNT; i++) {
			CHECK_EQ(t.v[THM_IV(i, TIV_PLACED)], 0);
			CHECK_EQ(t.v[THM_IV(i, TIV_VISIBLE)], i != TI_GAMES_NAME && i != TI_GAMES_PLACE);
		}
	}
}
