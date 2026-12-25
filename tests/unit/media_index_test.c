/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: media_index. */
#include "media_index.h"
#include "unit.h"

static const char *ix_rel(const struct pp_media_index *ix, uint32_t v) { return v ? ix->pool + v - 1 : ""; }

static int item_named(const struct pp_listing *l, const char *name)
{
	for (size_t i = 0; i < l->count; i++)
		if (!strcmp(l->pool + l->items[i].off, name)) return (int)i;
	return -1;
}

static int count_stop_now(void) { return 1; }

/* Hidden media folders, and which game gets which file. */
void test_media_index(void)
{
	static const char *const gba[] = { "gba", "zip", NULL };
	snprintf(g_dir, sizeof g_dir, "/tmp/pp-unit-media-%d", (int)getpid());
	mkdir(g_dir, 0755);
	puts_("Roms/GBA/Advance Wars.gba", "x");
	puts_("Roms/GBA/Golden Sun.gba", "x");
	puts_("Roms/GBA/Metroid.zip", "x");
	puts_("Roms/GBA/Zelda.gba", "x");
	puts_("Roms/GBA/Ms. Pac-Man.gba", "x");
	puts_("Roms/GBA/No Art.gba", "x");
	puts_("Roms/GBA/video.gba", "x");              /* a file called video is a game */
	puts_("Roms/GBA/Hacks/Hack.gba", "x");          /* a subfolder stays listed */
	puts_("Roms/GBA/boxart/Advance Wars.png", "p");
	puts_("Roms/GBA/boxart/._Advance Wars.png", "mac"); /* macOS junk: ignored */
	puts_("Roms/GBA/boxart/golden sun.jpg", "j");  /* any case, as FAT */
	puts_("Roms/GBA/boxart/Zelda.jpeg", "j");
	puts_("Roms/GBA/boxart/Zelda.JPG", "j");        /* .jpg before .jpeg */
	puts_("Roms/GBA/boxart/Ms. Pac-Man.png", "p");  /* cut at the last dot only */
	puts_("Roms/GBA/boxart/notes.txt", "t");
	puts_("Roms/GBA/.media/Advance Wars.png", "p"); /* .media first */
	puts_("Roms/GBA/.media/Metroid.png", "p");      /* used when boxart/ has nothing */
	puts_("Roms/GBA/.media/Zelda.jpg", "j");        /* .media is .png only */
	puts_("Roms/GBA/video/Advance Wars.mp4", "v");
	puts_("Roms/GBA/video/Advance Wars.mkv", "v");  /* .mp4 only */
	puts_("Roms/GBA/.videos/Advance Wars.mp4", "v");
	puts_("Roms/GBA/.videos/Golden Sun.mp4", "v");
	puts_("Roms/GBA/labels/Advance Wars.png", "l");   /* label scans: their own column */
	puts_("Roms/GBA/labels/golden sun.jpeg", "l");
	puts_("Roms/GBA/labels/Golden Sun.jpg", "l");     /* .jpg before .jpeg */
	puts_("Roms/GBA/labels/No Art.png", "l");         /* a label without box art */
	puts_("Roms/GBA/labels/Zelda.gif", "l");          /* .png, .jpg, .jpeg only */
	puts_("Roms/GBA/screenshots/Zelda.jpg", "s");     /* screenshots: their own column */
	puts_("Roms/GBA/screenshots/zelda.png", "s");     /* .png first */
	puts_("Roms/GBA/screenshots/No Art.mp4", "s");

	CHECK(!pp_name_visible("boxart", 1, gba));
	CHECK(!pp_name_visible("Boxart", 1, gba));
	CHECK(!pp_name_visible("VIDEO", 1, gba));
	CHECK(!pp_name_visible(".media", 1, gba));
	CHECK(pp_name_visible("Hacks", 1, gba));
	CHECK(pp_name_visible("video.gba", 0, gba));
	{ /* Ports (systems.c): the scripts only, never a folder (PP_EXT_NO_DIRS) */
		static const char *const ports[] = { PP_EXT_NO_DIRS, "sh", NULL };
		CHECK(pp_name_visible("PortMaster.sh", 0, ports));
		CHECK(pp_name_visible("Game.SH", 0, ports));
		CHECK(!pp_name_visible("PortMaster", 1, ports));
		CHECK(!pp_name_visible("game.sh", 1, ports));
		CHECK(!pp_name_visible("notes.txt", 0, ports));
		CHECK(!pp_name_visible("._Game.sh", 0, ports));
	}
	CHECK_EQ(pp_media_dir_kind("Video"), MD_VIDEO);
	CHECK_EQ(pp_media_dir_kind(".Videos"), MD_VIDEOS);
	CHECK_EQ(pp_media_dir_kind("videos"), 0);
	CHECK_EQ(pp_media_dir_kind("Labels"), MD_LABELS);
	CHECK(!pp_name_visible("labels", 1, gba));
	CHECK_EQ(pp_media_dir_kind("Screenshots"), MD_SHOTS);
	CHECK(!pp_name_visible("screenshots", 1, gba));

	char dir[512];
	struct pp_listing l;
	struct pp_media_index ix;
	snprintf(dir, sizeof dir, "%s/Roms/GBA", g_dir);
	CHECK_EQ(pp_list_dir(dir, gba, &l, NULL, NULL), 0);
	CHECK_EQ(l.count, 8);
	CHECK_EQ(l.media_dirs, MD_BOXART | MD_VIDEO | MD_MEDIA | MD_VIDEOS | MD_LABELS | MD_SHOTS);
	CHECK_EQ(item_named(&l, "labels"), -1);
	CHECK_EQ(item_named(&l, "screenshots"), -1);
	CHECK_EQ(item_named(&l, "boxart"), -1);
	CHECK_EQ(item_named(&l, "video"), -1);
	CHECK(item_named(&l, "Hacks") >= 0);
	CHECK_EQ(pp_media_index_build((const char *const[]){ dir }, 1, &l, &ix), 0);
	CHECK_EQ(ix.count, l.count);
	CHECK_STR(ix_rel(&ix, ix.art[item_named(&l, "Advance Wars.gba")]), "boxart/Advance Wars.png");
	CHECK_STR(ix_rel(&ix, ix.art[item_named(&l, "Golden Sun.gba")]), "boxart/golden sun.jpg");
	CHECK_STR(ix_rel(&ix, ix.art[item_named(&l, "Zelda.gba")]), "boxart/Zelda.JPG");
	CHECK_STR(ix_rel(&ix, ix.art[item_named(&l, "Ms. Pac-Man.gba")]), "boxart/Ms. Pac-Man.png");
	CHECK_STR(ix_rel(&ix, ix.art[item_named(&l, "Metroid.zip")]), ".media/Metroid.png");
	CHECK_STR(ix_rel(&ix, ix.art[item_named(&l, "No Art.gba")]), "");
	CHECK_STR(ix_rel(&ix, ix.art[item_named(&l, "Hacks")]), "");
	CHECK_STR(ix_rel(&ix, ix.video[item_named(&l, "Advance Wars.gba")]), "video/Advance Wars.mp4");
	CHECK_STR(ix_rel(&ix, ix.video[item_named(&l, "Golden Sun.gba")]), ".videos/Golden Sun.mp4");
	CHECK_STR(ix_rel(&ix, ix.video[item_named(&l, "Zelda.gba")]), "");
	CHECK_EQ(ix.n_art, 5);
	CHECK_EQ(ix.n_video, 2);
	CHECK_STR(ix_rel(&ix, ix.label[item_named(&l, "Advance Wars.gba")]), "labels/Advance Wars.png");
	CHECK_STR(ix_rel(&ix, ix.label[item_named(&l, "Golden Sun.gba")]), "labels/Golden Sun.jpg");
	CHECK_STR(ix_rel(&ix, ix.label[item_named(&l, "No Art.gba")]), "labels/No Art.png");
	CHECK_STR(ix_rel(&ix, ix.art[item_named(&l, "No Art.gba")]), "");
	CHECK_STR(ix_rel(&ix, ix.label[item_named(&l, "Zelda.gba")]), "");
	CHECK_STR(ix_rel(&ix, ix.label[item_named(&l, "Hacks")]), "");
	CHECK_EQ(ix.n_label, 3);
	CHECK_STR(ix_rel(&ix, ix.shot[item_named(&l, "Zelda.gba")]), "screenshots/zelda.png");
	CHECK_STR(ix_rel(&ix, ix.shot[item_named(&l, "No Art.gba")]), "");
	CHECK_EQ(ix.n_shot, 1);
	CHECK_STR(ix_rel(&ix, ix.art[item_named(&l, "Zelda.gba")]), "boxart/Zelda.JPG"); /* never a screenshot */
	pp_media_index_free(&ix);
	pp_listing_free(&l);

	/* No media folders: nothing found and nothing read. Only .media: used. */
	snprintf(dir, sizeof dir, "%s/Roms/GBA/Hacks", g_dir);
	CHECK_EQ(pp_list_dir(dir, gba, &l, NULL, NULL), 0);
	CHECK_EQ(l.media_dirs, 0);
	pp_listing_free(&l);
	puts_("Roms/NES/Mario.nes", "x");
	puts_("Roms/NES/.media/Mario.png", "p");
	static const char *const nes[] = { "nes", NULL };
	snprintf(dir, sizeof dir, "%s/Roms/NES", g_dir);
	CHECK_EQ(pp_list_dir(dir, nes, &l, NULL, NULL), 0);
	CHECK_EQ(l.media_dirs, MD_MEDIA);
	CHECK_EQ(pp_media_index_build((const char *const[]){ dir }, 1, &l, &ix), 0);
	CHECK_STR(ix_rel(&ix, ix.art[0]), ".media/Mario.png");
	pp_media_index_free(&ix);
	pp_listing_free(&l);

	/* The carousel's game count (pp_count_games): the files the lists show, in every folder under it,
	 * not the folders; media folders, hidden names and other files left out. */
	puts_("Roms/GBA/Hacks/Deeper/Deepest/Last.gba", "x");
	puts_("Roms/GBA/Hacks/Deeper/notes.txt", "t");
	puts_("Roms/GBA/Hacks/boxart/Hack.png", "p");
	puts_("Roms/GBA/Hacks/.hidden.gba", "x");
	puts_("Roms/GBA/Hacks/Second.zip", "x");
	snprintf(dir, sizeof dir, "%s/Roms/GBA/Empty", g_dir);
	mkdir(dir, 0755);
	unsigned games = 0, folders = 0;
	snprintf(dir, sizeof dir, "%s/Roms/GBA", g_dir);
	CHECK_EQ(pp_count_games(dir, gba, 0, NULL, &games, &folders), 0);
	CHECK_EQ(games, 10); /* the 7 files here, Hack.gba, Second.zip, Last.gba */
	CHECK_EQ(folders, 5); /* GBA, Empty, Hacks, Deeper, Deepest: not boxart, video, .media, .videos */
	games = folders = 0;
	snprintf(dir, sizeof dir, "%s/Roms/GBA/Hacks", g_dir);
	CHECK_EQ(pp_count_games(dir, gba, PP_COUNT_DEPTH_MAX, NULL, &games, &folders), 0);
	CHECK_EQ(games, 2); /* the deepest level counted: the folders in it are left out */
	CHECK_EQ(folders, 1);
	games = folders = 0;
	CHECK_EQ(pp_count_games(dir, gba, 1, count_stop_now, &games, &folders), 1);
	games = folders = 0;
	snprintf(dir, sizeof dir, "%s/Roms/None", g_dir);
	CHECK_EQ(pp_count_games(dir, gba, 1, NULL, &games, &folders), -1);
	CHECK_EQ(games + folders, 0);

	char cmd[300];
	snprintf(cmd, sizeof cmd, "rm -rf '%s'", g_dir);
	if (system(cmd) != 0) fprintf(stderr, "cleanup failed\n");
}
