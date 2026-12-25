/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: arcade folders, listed by their games' names (setnames.h, listing.h PP_EXT_SETS). */
#include "listing.h"
#include "media_index.h"
#include "setnames.h"
#include "unit.h"

static const char *shown(const struct pp_listing *l, size_t i) { return l->pool + l->items[i].name; }

void test_setnames(void)
{
	static const char *const exts[] = { "zip", "7z", PP_EXT_SETS, NULL }, *const plain[] = { "zip", NULL };
	char dir[512];
	struct pp_listing l;
	struct pp_media_index ix;
	unsigned games = 0, folders = 0;
	snprintf(g_dir, sizeof g_dir, "/tmp/pp-unit-sets-%d", (int)getpid());
	mkdir(g_dir, 0755);
	/* A set whose name starts another's, the first and the last line, places in another order than the sets. */
	puts_("system/fbneo/names.txt", "aa\t4\tZebra Run\nbb\t2\tStar 2\nbbj\t3\tStar 10 (Japan)\nzz\t1\tApple\n");
	snprintf(dir, sizeof dir, "%s/system", g_dir);
	setenv("PP_SYSTEM_FILES", dir, 1);
	CHECK(pp_exts_sets(exts) && !pp_exts_sets(plain) && !pp_exts_sets(NULL));

	static const char *const files[] = { "aa.zip", "bbj.7z", "bb.zip", "zz.zip", "zz.7z", "b.zip", "bbjj.zip", "zzz.zip", "AA2.zip",
	                                     "neogeo.zip", "aa.txt", "Hacks/bb.zip", "Hacks/nothing.zip", "boxart/bb.png",
	                                     "screenshots/zz.png" };
	for (size_t i = 0; i < sizeof files / sizeof files[0]; i++) {
		char rel[80];
		snprintf(rel, sizeof rel, "Roms/ARCADE/%s", files[i]);
		puts_(rel, "x");
	}
	snprintf(dir, sizeof dir, "%s/Roms/ARCADE", g_dir);
	CHECK_EQ(pp_list_dir(dir, exts, &l, NULL, NULL), 0);
	/* The folder, then the known sets by their names; the same set twice by file. */
	static const char *const want[] = { "Hacks", "Apple", "Apple", "Star 2", "Star 10 (Japan)", "Zebra Run" };
	CHECK_EQ(l.count, 6);
	for (size_t i = 0; i < 6 && l.count == 6; i++) {
		CHECK_STR(shown(&l, i), want[i]);
		CHECK_EQ(l.items[i].shown, strlen(want[i]));
	}
	CHECK_STR(l.pool + l.items[1].off, "zz.7z");
	CHECK_STR(l.pool + l.items[2].off, "zz.zip");
	/* The pictures are named after the file. */
	CHECK_EQ(pp_media_index_build((const char *const[]){ dir }, 1, &l, &ix), 0);
	CHECK(ix.art[3] && !ix.art[4] && ix.shot[1] && ix.shot[2] && ix.n_art == 1 && ix.n_shot == 2);
	pp_media_index_free(&ix);
	pp_listing_free(&l);
	CHECK_EQ(pp_count_games(dir, exts, 0, NULL, &games, &folders), 0);
	CHECK_EQ(games, 6); /* with Hacks/bb.zip */

	/* Any other system: the files' names. */
	CHECK_EQ(pp_list_dir(dir, plain, &l, NULL, NULL), 0);
	CHECK_EQ(l.count, 9);
	CHECK_EQ(l.items[1].name, l.items[1].off);
	pp_listing_free(&l);

	CHECK_EQ(pp_dir_has_visible(dir, exts), 1);
	puts_("Roms/NEOGEO/neogeo.zip", "x");
	snprintf(dir, sizeof dir, "%s/Roms/NEOGEO", g_dir);
	CHECK_EQ(pp_dir_has_visible(dir, exts), 0); /* the BIOS alone */
	unsetenv("PP_SYSTEM_FILES");

	char cmd[300];
	snprintf(cmd, sizeof cmd, "rm -rf '%s'", g_dir);
	if (system(cmd) != 0) fprintf(stderr, "cleanup failed\n");
}
