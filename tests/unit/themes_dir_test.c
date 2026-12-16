/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: community themes (themes_dir.h): theme.name, the order, the stamp, the listing and Settings' values. */
#include "draw.h"
#include "settings.h"
#include "shelfv.h"
#include "themes_dir.h"
#include "themev2.h"
#include "unit.h"

static size_t name_of(const char *text, char *out, size_t cap) { return pp_tdir_name_scan(text, strlen(text), out, cap); }

void test_tdir_name_scan(void)
{
	char n[4 * PP_TDIR_NAME_COLS + 1];
	CHECK_EQ(name_of("format = 2\ntheme.name = Mint\n", n, sizeof n), 4);
	CHECK_STR(n, "Mint");
	CHECK(name_of("theme.name=Mint\r\n", n, sizeof n) && !strcmp(n, "Mint")); /* CRLF, no spaces */
	CHECK(name_of("\xEF\xBB\xBFtheme.name = Mint", n, sizeof n) && !strcmp(n, "Mint")); /* a byte order mark */
	CHECK(name_of("theme.name = One\ntheme.name = Two\n", n, sizeof n) && !strcmp(n, "Two")); /* the last one */
	/* Only before any section or in [theme]: a size or shape section's, or an unknown section's, is not the name. */
	CHECK(name_of("theme.name = A\n[size 720x480]\ntheme.name = B\n", n, sizeof n) && !strcmp(n, "A"));
	CHECK(name_of("[shape 4:3]\ntheme.name = B\n[theme]\ntheme.name = C\n", n, sizeof n) && !strcmp(n, "C"));
	CHECK(name_of("[other]\ntheme.name = B\n", n, sizeof n) == 0);
	CHECK(name_of("# theme.name = B\n", n, sizeof n) == 0 && !strcmp(n, "")); /* a comment */
	CHECK(name_of("theme.names = B\ntheme.name.x = C\n", n, sizeof n) == 0);
	CHECK(name_of("theme.name =   \n", n, sizeof n) == 0); /* empty */
	CHECK(name_of("", n, sizeof n) == 0);
	/* Cut at 24 columns (a trailing space of the cut dropped); a wide character takes two. */
	CHECK(name_of("theme.name = abcdefghijklmnopqrstuvwxyz\n", n, sizeof n) && !strcmp(n, "abcdefghijklmnopqrstuvwx"));
	CHECK(name_of("theme.name = abcdefghijklmnopqrstuvw yz\n", n, sizeof n) && !strcmp(n, "abcdefghijklmnopqrstuvw"));
	CHECK(name_of("theme.name = \xe4\xb8\xbb\xe9\xa2\x98\xe4\xb8\xbb\xe9\xa2\x98\xe4\xb8\xbb\xe9\xa2\x98\xe4\xb8\xbb\xe9\xa2"
	              "\x98\xe4\xb8\xbb\xe9\xa2\x98\xe4\xb8\xbb\xe9\xa2\x98\xe4\xb8\xbb\n", n, sizeof n) == 36); /* 12 of 13 */
	CHECK_EQ(pp_utf8_cols(n, strlen(n)), 24);
	CHECK(name_of("theme.name = Caf\xc3\xa9 \xe2\x80\x94 n\xc2\xba 2\n", n, sizeof n) && !strcmp(n, "Caf\xc3\xa9 \xe2\x80\x94 n\xc2\xba 2"));
	/* Control characters dropped, bad UTF-8 as '?'. */
	CHECK(name_of("theme.name = a\tb\x01" "c\x7f" "d\n", n, sizeof n) && !strcmp(n, "abcd"));
	CHECK(name_of("theme.name = a\xff" "b\xc3\n", n, sizeof n) && !strcmp(n, "a?b?"));
	/* A line over 400 bytes is ignored, as the converter ignores it. */
	char big[600];
	snprintf(big, sizeof big, "theme.name = Short\ntheme.name = %0450d\n", 7);
	CHECK(name_of(big, n, sizeof n) && !strcmp(n, "Short"));
	/* A small buffer: cut where it ends, still whole characters. */
	char small[6];
	CHECK(name_of("theme.name = abcdefgh\n", small, sizeof small) == 5 && !strcmp(small, "abcde"));
	CHECK(name_of("theme.name = ab\xc3\xa9\xc3\xa9\n", small, sizeof small) == 4 && !strcmp(small, "ab\xc3\xa9"));
}

void test_tdir_sort(void)
{
	struct pp_tdir_theme t[4] = { { "zed", "zed" }, { "b2", "Beta" }, { "b1", "beta" }, { "alpha", "Alpha" } };
	pp_tdir_sort(t, 4);
	CHECK_STR(t[0].id, "alpha");
	CHECK_STR(t[1].id, "b1"); /* "beta" and "Beta" the same name: by id */
	CHECK_STR(t[2].id, "b2");
	CHECK_STR(t[3].id, "zed");
}

/* A stand-in stat: the files of a source folder "S" and their sizes and times. */
static int fake_stat(const char *path, long long *size, long long *mtime)
{
	static const struct { const char *path; long long size, mtime; } files[] = {
		{ "S/theme.txt", 120, 1794571200 }, { "S/art/bg one.png", 5000, 1794571000 }, { "S/fonts/a.ttf", 70000, 17 },
	};
	for (size_t i = 0; i < sizeof files / sizeof files[0]; i++)
		if (!strcmp(files[i].path, path)) {
			*size = files[i].size;
			*mtime = files[i].mtime;
			return 0;
		}
	return -1;
}

/* A stamp after this menu's converter line. */
static int stamp_ok(const char *lines)
{
	char stamp[512];
	snprintf(stamp, sizeof stamp, "%s%s", pp_tdir_stamp_head(), lines);
	return pp_tdir_stamp_current(stamp, strlen(stamp), "S", fake_stat);
}

static int raw_ok(const char *stamp) { return pp_tdir_stamp_current(stamp, strlen(stamp), "S", fake_stat); }

void test_tdir_stamp(void)
{
	/* The converter's line: its counts and checksum (themev2.h THM_STAMP_HEAD). Without it, or another one, the build
	 * is stale: a menu with another converter builds it again. */
	char head[96], other[96];
	snprintf(head, sizeof head, "ppthemec %d.%d %s\n", THM_COUNT, SHF_COUNT, PP_THEMEC_ID);
	CHECK(!strcmp(pp_tdir_stamp_head(), head));
	CHECK(!raw_ok("120 1794571200 theme.txt\n")); /* no converter line: an older build */
	snprintf(other, sizeof other, "ppthemec %d.%d %s\n120 1794571200 theme.txt\n", THM_COUNT + 1, SHF_COUNT, PP_THEMEC_ID);
	CHECK(!raw_ok(other)); /* more values */
	snprintf(other, sizeof other, "ppthemec %d.%d %sx\n120 1794571200 theme.txt\n", THM_COUNT, SHF_COUNT, PP_THEMEC_ID);
	CHECK(!raw_ok(other)); /* another converter's checksum */
	CHECK(!raw_ok(head)); /* the line alone: no file */
	CHECK(!stamp_ok(""));
	CHECK(stamp_ok("120 1794571200 theme.txt\n5000 1794571000 art/bg one.png\n70000 17 fonts/a.ttf\n"));
	CHECK(stamp_ok("120 1794571200 theme.txt")); /* no last line end */
	CHECK(stamp_ok("120 1794571200 theme.txt\n\n")); /* an empty line */
	CHECK(!stamp_ok("")); /* nothing in it */
	CHECK(!stamp_ok("121 1794571200 theme.txt\n")); /* a size changed */
	CHECK(!stamp_ok("120 1794571201 theme.txt\n")); /* a time changed */
	CHECK(!stamp_ok("120 1794571200 theme.txt\n10 10 art/gone.png\n")); /* a file gone */
	CHECK(!stamp_ok("120 1794571200 theme.txt\nx 10 art/bg one.png\n")); /* not understood */
	CHECK(!stamp_ok("120  1794571200 theme.txt\n"));
	CHECK(!stamp_ok("-120 1794571200 theme.txt\n"));
	CHECK(!stamp_ok("120 1794571200\n"));
	CHECK(!stamp_ok("120 1794571200 \n"));
	/* Paths outside the folder are never followed. */
	CHECK(!stamp_ok("120 1794571200 ../S/theme.txt\n"));
	CHECK(!stamp_ok("120 1794571200 /S/theme.txt\n"));
	CHECK(!stamp_ok("120 1794571200 ./theme.txt\n"));
	CHECK(!stamp_ok("120 1794571200 art//bg one.png\n"));
	CHECK(!stamp_ok("120 1794571200 art/\n"));
	CHECK(!stamp_ok("1234567890123456789 1 theme.txt\n")); /* more digits than a file has */
	/* A file named but not there when built: current while it is still not there. */
	CHECK(stamp_ok("120 1794571200 theme.txt\n- - art/gba.png\n"));
	CHECK(!stamp_ok("120 1794571200 theme.txt\n- - fonts/a.ttf\n")); /* added since */
	CHECK(!stamp_ok("120 1794571200 theme.txt\n- - ../x.png\n"));
	CHECK(!stamp_ok("120 1794571200 theme.txt\n- -art/gba.png\n"));
}

static int reason_of(const char *text) { return pp_tdir_reason_of(text, strlen(text)); }

void test_tdir_reason(void)
{
	/* The first line of the converter's errors.txt; a word of its own or none: the plain hint. */
	CHECK(reason_of("reason: format\nppthemec 1: x\nrefused: format 3 needs a newer PaperPlane\n") == TDIR_WHY_FORMAT);
	CHECK(reason_of("reason: contrast\n") == TDIR_WHY_CONTRAST);
	CHECK(reason_of("reason: layout\n") == TDIR_WHY_LAYOUT);
	CHECK(reason_of("reason: size\n") == TDIR_WHY_SIZE);
	CHECK(reason_of("reason: read") == TDIR_WHY_READ); /* the 64 bytes read may end the line */
	CHECK(reason_of("reason: other\n") == TDIR_WHY_OTHER);
	CHECK(reason_of("reason: damaged\n") == TDIR_WHY_OTHER); /* a signal's, never a line's */
	CHECK(reason_of("reason: sizes\n") == TDIR_WHY_OTHER);
	CHECK(reason_of("reason: siz\n") == TDIR_WHY_OTHER);
	CHECK(reason_of("Reason: size\n") == TDIR_WHY_OTHER);
	CHECK(reason_of("ppthemec 1: x\nreason: size\n") == TDIR_WHY_OTHER); /* only the first line */
	CHECK(reason_of("") == TDIR_WHY_OTHER);
	CHECK(pp_tdir_reason_of("reason: layout\n", 13) == TDIR_WHY_OTHER); /* cut short: "reason: layou" */
	CHECK(!strcmp(pp_tdir_reason_word(TDIR_WHY_DAMAGED), "damaged") && !strcmp(pp_tdir_reason_word(99), "other"));
}

void test_tdir_list(void)
{
	char prev[256], games[300];
	snprintf(prev, sizeof prev, "%s", g_dir);
	snprintf(g_dir, sizeof g_dir, "/tmp/pp-unit-tdir-%d", (int)getpid());
	snprintf(games, sizeof games, "%s/games", g_dir);
	mkdir(g_dir, 0755);
	setenv("PAPERPLANE_GAMES", games, 1);
	/* No themes folder: none listed; before any listing the saved theme alone, when its source is there. */
	pp_tdir_saved("mint");
	CHECK(!pp_tdir_present("mint") && pp_theme_absent("mint"));
	puts_("games/PaperPlane/themes/mint/theme.txt", "format = 2\ntheme.name = Mint\ncolour.background = 0f1f1a\n");
	pp_tdir_saved("pixel"); /* a built-in theme is never a community one */
	CHECK(!pp_tdir_present("pixel") && pp_tdir_count() == 0);
	pp_tdir_saved("mint");
	CHECK(pp_tdir_present("mint") && !pp_theme_absent("mint") && pp_tdir_count() == 1);
	CHECK_STR(pp_theme_name("mint"), "mint"); /* its name is read when Settings lists the themes */
	char want[400];
	snprintf(want, sizeof want, "%s/PaperPlane/Cache/Themes/mint", games);
	CHECK_STR(pp_theme_dir("mint"), want);
	CHECK_EQ(pp_theme_count(), 6);
	CHECK_STR(pp_theme_at(5), "mint");
	CHECK(pp_theme_absent("zed") && !pp_tdir_present("zed"));

	puts_("games/PaperPlane/themes/zed/theme.txt", "format = 2\n"); /* no theme.name: its id */
	puts_("games/PaperPlane/themes/amber-2/theme.txt", "theme.name = Amber two\n");
	puts_("games/PaperPlane/themes/Upper/theme.txt", "theme.name = Upper\n"); /* not an id */
	puts_("games/PaperPlane/themes/a_b/theme.txt", "theme.name = Underscore\n");
	puts_("games/PaperPlane/themes/pixel/theme.txt", "theme.name = Not Pixel\n"); /* a built-in theme's id */
	puts_("games/PaperPlane/themes/no-text/README.txt", "no theme.txt\n");
	puts_("games/PaperPlane/themes/abcdefghijklmnopqrstuvwxyz0123456/theme.txt", "theme.name = Too long id\n");
	puts_("games/PaperPlane/themes/loose.txt", "a file, not a folder\n");
	char *text = malloc(PP_TDIR_TEXT_MAX + 2);
	memset(text, '#', PP_TDIR_TEXT_MAX + 1);
	memcpy(text, "theme.name = Big\n", 17);
	put("games/PaperPlane/themes/big/theme.txt", text, PP_TDIR_TEXT_MAX + 1); /* over 64 KB: not read, its id */
	free(text);
	char dir[400];
	snprintf(dir, sizeof dir, "%s/PaperPlane/themes/folder-text", games);
	mkdir(dir, 0755);
	snprintf(dir, sizeof dir, "%s/PaperPlane/themes/folder-text/theme.txt", games);
	mkdir(dir, 0755); /* theme.txt a folder */
	pp_tdir_list();
	static const char *const ids[] = { "amber-2", "big", "mint", "zed" };
	static const char *const names[] = { "Amber two", "big", "Mint", "zed" };
	CHECK_EQ(pp_tdir_count(), 4);
	for (int i = 0; i < 4 && i < pp_tdir_count(); i++) {
		CHECK_STR(pp_tdir_at(i), ids[i]);
		CHECK_STR(pp_theme_name(ids[i]), names[i]);
		CHECK(!pp_theme_absent(ids[i]));
	}
	CHECK_STR(pp_tdir_at(4), "");
	/* Settings: the built-in themes, then these by name; stepping goes round all of them. */
	CHECK_EQ(pp_theme_count(), 9);
	CHECK_STR(pp_theme_at(3), "pixel");
	CHECK_STR(pp_theme_at(4), "cart");
	CHECK_STR(pp_theme_at(5), "amber-2");
	CHECK_STR(pp_theme_at(8), "zed");
	struct pp_settings s;
	pp_settings_defaults(&s);
	CHECK(pp_setting_step(&s, SET_THEME, -1));
	CHECK_STR(s.theme, "zed");
	CHECK(pp_setting_step(&s, SET_THEME, -1) && pp_setting_step(&s, SET_THEME, -1));
	CHECK_STR(s.theme, "big");
	char v[64];
	pp_setting_value(&s, SET_THEME, v, sizeof v);
	CHECK_STR(v, "big");
	CHECK(pp_setting_step(&s, SET_THEME, -1));
	pp_setting_value(&s, SET_THEME, v, sizeof v);
	CHECK_STR(v, "Amber two");
	CHECK(!pp_tdir_present("pixel") && pp_theme_absent("upper"));
	/* The theme removed from the card: absent at the next listing, shown as Hangar - List, kept in the setting. */
	snprintf(dir, sizeof dir, "%s/PaperPlane/themes/amber-2/theme.txt", games);
	unlink(dir);
	pp_tdir_list();
	CHECK(pp_theme_absent("amber-2") && pp_tdir_count() == 3);
	CHECK_STR(pp_theme_shown(&s), "hangar-list");
	CHECK_STR(s.theme, "amber-2");
	pp_setting_value(&s, SET_THEME, v, sizeof v);
	CHECK_STR(v, "Hangar - List");
	CHECK_STR(pp_theme_dir("amber-2"), "");
	/* Nothing of a build: nothing to poll. */
	struct pp_tdir_done d;
	CHECK(!pp_tdir_poll(&d) && !pp_tdir_preparing("mint") && !pp_tdir_building("mint") && !pp_tdir_refused("mint"));
	/* Back to none listed, for the tests after these. */
	setenv("PAPERPLANE_GAMES", g_dir, 1);
	pp_tdir_list();
	CHECK_EQ(pp_theme_count(), 5);
	char cmd[400];
	snprintf(cmd, sizeof cmd, "rm -rf '%s'", g_dir);
	CHECK(system(cmd) == 0);
	unsetenv("PAPERPLANE_GAMES");
	snprintf(g_dir, sizeof g_dir, "%s", prev);
}
