/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: the folders under Roms and whose games are in them (src/core/folders.h). */
#include "folders.h"
#include "media_index.h"
#include "unit.h"

static const char *key_of(const char *name)
{
	const struct pp_system *s = pp_folder_system(name, strlen(name));
	return s ? s->key : "-";
}

static void clean(void)
{
	char cmd[400];
	snprintf(cmd, sizeof cmd, "rm -rf '%s'", g_dir);
	if (system(cmd) != 0) fprintf(stderr, "cleanup of %s failed\n", g_dir);
	mkdir(g_dir, 0755);
}

void test_folder_names(void)
{
	static const char *const names[][2] = {
		/* ours, now and before, in any case */
		{ "psx", "PS" }, { "PS", "PS" }, { "Psx", "PS" }, { "sg-1000", "SG1000" }, { "SG1000", "SG1000" }, { "SUPA", "SUPA" },
		/* ES-DE's other names */
		{ "genesis", "MD" }, { "megadrivejp", "MD" }, { "megacd", "SEGACD" }, { "famicom", "NES" }, { "sfc", "SNES" },
		{ "snesna", "SNES" }, { "tg16", "PCE" }, { "tg-cd", "PCE" }, { "mark3", "SMS" }, { "sega32xna", "32X" }, { "cps2", "ARCADE" },
		/* knulli's */
		{ "sg1000", "SG1000" }, { "lynx", "LYNX" }, { "wswan", "WS" }, { "wswanc", "WSC" }, { "pcenginecd", "PCE" }, { "fbneo", "ARCADE" },
		/* muOS's, as it reads them */
		{ "Game Boy Advance", "GBA" }, { "game-boy_color", "GBC" }, { "Super Nintendo", "SNES" }, { "PlayStation", "PS" },
		{ "Nintendo 64", "N64" }, { "Sega Mega Drive", "MD" }, { "Neo Geo Pocket Color", "NGPC" },
		/* NextUI's and MinUI's, by the tag */
		{ "Game Boy (GB)", "GB" }, { "Sega Genesis (MD)", "MD" }, { "Nintendo Entertainment System (FC)", "NES" },
		{ "Super Nintendo Entertainment System (SFC)", "SNES" }, { "Super Nintendo Entertainment System (SUPA)", "SNES" },
		{ "Arcade (FBN)", "ARCADE" }, { "Game Boy Advance (MGBA)", "GBA" }, { "Pico-8 (P8)", "PICO8" }, { "Hacks (GBA) (GBC)", "GBC" },
		{ "Sony PlayStation (PS)", "PS" },
		/* none: other systems', a meaning of its own in each, Ports by a tag, hidden */
		{ "mame", "-" }, { "pico", "-" }, { "saturn", "-" }, { "Native Games (PAK)", "-" }, { "Ports (PORTS)", "-" }, { "ports", "PORTS" },
		{ ".gba", "-" }, { "", "-" }, { "()", "-" }, { "(GB", "-" }, { " ", "-" }, { "Zelda (USA)", "-" }, { "n64dd", "-" },
	};
	for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
		if (strcmp(key_of(names[i][0]), names[i][1])) fprintf(stderr, "%s:\n", names[i][0]);
		CHECK_STR(key_of(names[i][0]), names[i][1]);
	}
	/* Every system by both of its names, and no name for two systems. */
	for (int i = 0; i < pp_system_count; i++) {
		const struct pp_system *s = &pp_systems[i];
		CHECK_STR(key_of(s->key), s->key);
		CHECK_STR(key_of(s->folder), s->key);
		CHECK_EQ(pp_folder_ours(s, s->folder, strlen(s->folder)), 1);
		CHECK_EQ(pp_folder_ours(s, s->key, strlen(s->key)), 2);
		CHECK_STR(pp_folder_id(s, s->folder), s->key);
		CHECK_STR(pp_folder_id(s, "Other"), "Other");
	}
}

static const struct pp_system *sys_named(const char *key)
{
	for (int i = 0; i < pp_system_count; i++)
		if (!strcmp(pp_systems[i].key, key)) return &pp_systems[i];
	return NULL;
}

void test_folders_read(void)
{
	static struct pp_roms r;
	static char path[PP_SOURCES_MAX][PP_FOLDER_PATH];
	char want[600], p[600], before[sizeof g_dir];
	memcpy(before, g_dir, sizeof before);
	const struct pp_system *ps = sys_named("PS"), *gba = sys_named("GBA");
	snprintf(g_dir, sizeof g_dir, "/tmp/pp-unit-folders-%d", (int)getpid());
	clean();
	CHECK_EQ(pp_roms_read(g_dir, NULL, &r), -1);
	CHECK_EQ(r.n, 0);
	/* One system in three folders, one in an empty folder, names of no system, a file. */
	puts_("Roms/Sony PlayStation (PS)/B.cue", "");
	puts_("Roms/Sony PlayStation (PS)/boxart/B.png", "x");
	puts_("Roms/PS/A.cue", "");
	puts_("Roms/PS/boxart/A.png", "x");
	puts_("Roms/PS/gamelist.xml", "");
	puts_("Roms/psx/A.cue", "");
	puts_("Roms/psx/C.cue", "");
	puts_("Roms/saturn/D.cue", "");
	puts_("Roms/gba/readme.txt", "");
	puts_("Roms/snes", "a file");
	CHECK_EQ(pp_roms_read(g_dir, NULL, &r), 0);
	CHECK_EQ(r.n, 3);
	CHECK_EQ(r.systems, 1u << (ps - pp_systems));
	CHECK_EQ(r.there, 1u << (ps - pp_systems) | 1u << (gba - pp_systems));
	CHECK_EQ(r.renames, 1u << (ps - pp_systems));
	CHECK_EQ(pp_roms_paths(&r, g_dir, ps, path, PP_SOURCES_MAX), 3);
	snprintf(want, sizeof want, "%s/Roms/psx", g_dir); CHECK_STR(path[0], want);
	snprintf(want, sizeof want, "%s/Roms/PS", g_dir); CHECK_STR(path[1], want);
	snprintf(want, sizeof want, "%s/Roms/Sony PlayStation (PS)", g_dir); CHECK_STR(path[2], want);
	CHECK_EQ(pp_roms_paths(&r, g_dir, gba, path + 3, 1), 0);

	/* As one list: a game in two folders twice, each with the pictures beside it. */
	const char *dirs[] = { path[0], path[1], path[2] };
	struct pp_listing l;
	struct pp_media_index ix;
	CHECK_EQ(pp_list_dirs(dirs, 3, ps->exts, &l, NULL, NULL), 0);
	CHECK_EQ(l.count, 4);
	static const struct { const char *name; unsigned src; int art; } item[] = { { "A.cue", 0, 0 }, { "A.cue", 1, 1 }, { "B.cue", 2, 1 }, { "C.cue", 0, 0 } };
	CHECK_EQ(pp_media_index_build(dirs, 3, &l, &ix), 0);
	for (size_t i = 0; i < 4 && l.count == 4; i++) {
		CHECK_STR(l.pool + l.items[i].off, item[i].name);
		CHECK_EQ(l.items[i].src, item[i].src);
		CHECK_EQ(ix.art[i] != 0, item[i].art);
	}
	CHECK_EQ(l.gamelist, 2u);
	pp_media_index_path(&ix, dirs[2], ix.art[2], p, sizeof p);
	snprintf(want, sizeof want, "%s/boxart/B.png", path[2]); CHECK_STR(p, want);
	pp_media_index_free(&ix);
	pp_listing_free(&l);

	/* One system alone opened; the rest only named. */
	CHECK_EQ(pp_roms_read(g_dir, gba, &r), 0);
	CHECK_EQ(r.n, 0);
	CHECK_EQ(r.there, 1u << (ps - pp_systems) | 1u << (gba - pp_systems));
	puts_("Roms/gba/New.gba", "");
	pp_roms_again(g_dir, gba, &r);
	CHECK_EQ(r.systems, 1u << (gba - pp_systems));

	const char *rest;
	size_t n;
	snprintf(p, sizeof p, "%s/Roms/Game Boy (GB)/Sub/X.gb", g_dir);
	const char *f = pp_roms_split(g_dir, p, &n, &rest);
	CHECK(f && n == 13 && !strncmp(f, "Game Boy (GB)", n));
	CHECK_STR(rest, "Sub/X.gb");
	CHECK(!pp_roms_split(g_dir, "/elsewhere/Roms/gb/X.gb", &n, &rest));

	/* A path noted before the folder got its new name. */
	snprintf(p, sizeof p, "%s/Roms/PS/C.cue", g_dir);
	CHECK_EQ(pp_path_follow(g_dir, p, sizeof p), 1);
	snprintf(want, sizeof want, "%s/Roms/psx/C.cue", g_dir); CHECK_STR(p, want);
	CHECK_EQ(pp_path_follow(g_dir, p, sizeof p), 0);
	snprintf(p, sizeof p, "%s/Roms/PS/A.cue", g_dir); /* still there */
	CHECK_EQ(pp_path_follow(g_dir, p, sizeof p), 0);
	snprintf(p, sizeof p, "%s/Roms/PS/None.cue", g_dir);
	CHECK_EQ(pp_path_follow(g_dir, p, sizeof p), 0);
	clean();
	rmdir(g_dir);
	memcpy(g_dir, before, sizeof g_dir);
}
