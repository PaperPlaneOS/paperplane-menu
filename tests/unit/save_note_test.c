/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: the in-game saves a state goes with, and a PSP game's disc id (src/features/save_note.h, psp_disc.h). */
#include <sys/time.h>

#include "psp_disc.h"
#include "save_note.h"
#include "unit.h"

#define T0 1794571200L

static struct pp_save_note g_n, g_m;
static const struct pp_system *g_sys;
static char g_rom[600], g_state[600];

static const struct pp_system *sys_named(const char *folder)
{
	for (int i = 0; i < pp_system_count; i++)
		if (!strcmp(pp_systems[i].key, folder)) return &pp_systems[i];
	return NULL;
}

static void at(const char *rel, long t)
{
	char p[700];
	struct timeval tv[2] = { { t, 0 }, { t, 0 } };
	snprintf(p, sizeof p, "%s/%s", g_dir, rel);
	CHECK_EQ(utimes(p, tv), 0);
}

static void file(const char *rel, const char *text, long t)
{
	puts_(rel, text);
	at(rel, t);
}

static void gone(const char *rel)
{
	char p[700];
	snprintf(p, sizeof p, "%s/%s", g_dir, rel);
	CHECK_EQ(unlink(p), 0);
}

static void clean(void)
{
	char cmd[400];
	snprintf(cmd, sizeof cmd, "rm -rf '%s'", g_dir);
	CHECK_EQ(system(cmd), 0);
	CHECK_EQ(mkdir(g_dir, 0755), 0);
}

/* A game with a state made at T0, an empty card otherwise. */
static void game(const char *folder, const char *rom)
{
	clean();
	g_sys = sys_named(folder);
	snprintf(g_rom, sizeof g_rom, "%s/Roms/%s/%s", g_dir, folder, rom);
	snprintf(g_state, sizeof g_state, "%s/state", g_dir);
	file("state", "a state", T0);
}

static int take(void) { return pp_sn_take(&g_n, g_dir, g_sys, g_rom, g_state, NULL); }
static const char *newer(const struct pp_save_note *n)
{
	const char *why = pp_sn_newer(n, g_dir, g_sys, g_rom, g_state);
	return why ? why : "resume";
}

/* The state as noted: the save decides, by its content where its time or size is another. */
static void noted_state(void)
{
	const char *const srm = "Saves/gba/Game (USA).srm";
	game("GBA", "Sub/Game (USA).gba");
	file(srm, "save one", T0 + 3);
	CHECK_EQ(take(), 0);
	CHECK_EQ(g_n.known, 1);
	CHECK_EQ(g_n.n, 1);
	CHECK_STR(newer(&g_n), "resume");
	/* Another time alone: 2 s, a time zone, a copy's; the state's own by FAT's 2 s. */
	at(srm, T0 + 1); CHECK_STR(newer(&g_n), "resume");
	at(srm, T0 + 5 * 3600); CHECK_STR(newer(&g_n), "resume");
	at(srm, T0 - 5 * 3600); CHECK_STR(newer(&g_n), "resume");
	at("state", T0 + 2); CHECK_STR(newer(&g_n), "resume");
	at("state", T0);
	/* Changed: the same size later or earlier, another size with the same time. */
	file(srm, "save two", T0 + 500); CHECK_STR(newer(&g_n), "save_changed");
	at(srm, T0 - 500); CHECK_STR(newer(&g_n), "save_changed");
	file(srm, "save three", T0 + 3); CHECK_STR(newer(&g_n), "save_changed");
	/* Gone, empty, or memory no game has written: the state has the only save left. */
	put(srm, "\xff\xff\xff\xff\xff\xff\xff\xff\xff", 9); CHECK_STR(newer(&g_n), "resume");
	put(srm, "\0\0\0", 3); CHECK_STR(newer(&g_n), "resume");
	put(srm, "", 0); CHECK_STR(newer(&g_n), "resume");
	gone(srm); CHECK_STR(newer(&g_n), "resume");
	/* The state itself gone: nothing to weigh. */
	file(srm, "save two", T0 + 500);
	gone("state");
	CHECK_STR(newer(&g_n), "resume");
}

/* A save where the game had none. */
static void new_save(void)
{
	game("GBA", "Game.gba");
	CHECK_EQ(take(), 0);
	CHECK_EQ(g_n.known, 1);
	CHECK_EQ(g_n.n, 0);
	CHECK_STR(newer(&g_n), "resume");
	file("Saves/gba/Game.srm", "save", T0 - 100);
	CHECK_STR(newer(&g_n), "save_new");
}

/* Another state than the noted one, or no note: the times, with room for the .srm RetroArch writes after the state. */
static void by_time(void)
{
	const char *const srm = "Saves/gba/Game.srm";
	game("GBA", "Game.gba");
	file(srm, "save one", T0 + 3);
	take();
	/* State and save from another device. */
	file("state", "another state", T0 + 9000);
	file(srm, "save two", T0 + 9010); CHECK_STR(newer(&g_n), "resume");
	at(srm, T0 + 9060); CHECK_STR(newer(&g_n), "resume");
	at(srm, T0 + 9061); CHECK_STR(newer(&g_n), "save_newer");
	at(srm, T0 - 9000); CHECK_STR(newer(&g_n), "resume"); /* the state alone came */
	memset(&g_m, 0, sizeof g_m);
	file("state", "a state", T0);
	const struct pp_save_note *none[] = { NULL, &g_m };
	for (int i = 0; i < 2; i++) {
		at(srm, T0 + 20); CHECK_STR(newer(none[i]), "resume");
		at(srm, T0 + 600); CHECK_STR(newer(none[i]), "save_newer");
	}
	put(srm, "\xff\xff\xff\xff", 4);
	at(srm, T0 + 600);
	CHECK_STR(newer(NULL), "resume");
}

/* Each core's own files, and the ones that never count. */
static void which_files(void)
{
	static const struct { const char *folder, *rom, *counts; } own[] = {
		{ "NGP", "Game.ngp", "Saves/ngp/Game.ngf" }, { "NGPC", "Game.zip", "Saves/ngpc/Game.ngf" },
		{ "PKM", "Game.min", "Saves/pokemini/Game.eep" }, { "PKM", "Game.zip", "Saves/pokemini/Game.zip#Inner (Japan).eep" },
		{ "LYNX", "Game.lnx", "Saves/atarilynx/Game.eeprom" }, { "NEOGEO", "mslug.zip", "Saves/neogeo/fbneo/mslug.memcard" },
		{ "DC", "Disc/Game.m3u", "Saves/dreamcast/Game.A1.bin" }, { "DC", "Disc/Game.m3u", "Saves/dreamcast/Game.D2.bin" },
		{ "N64", "Game.z64", "Saves/n64/Game.srm" }, { "PS", "Game.chd", "Saves/psx/Game.srm" },
	};
	static const struct { const char *folder, *rom, *file; } never[] = {
		{ "GBC", "Game.gbc", "Saves/gbc/Game.rtc" }, { "GBC", "Game.gbc", "Saves/gbc/Game 2.srm" },
		{ "GBC", "Game.gbc", "Saves/gbc/Game.sync-conflict-20261225-120000-ABCDEFG.srm" },
		{ "ARCADE", "dkong.zip", "Saves/arcade/fbneo/dkong.nv" }, { "ARCADE", "dkong.zip", "Saves/arcade/fbneo/dkong.hi" },
		{ "NEOGEO", "mslug.zip", "Saves/neogeo/fbneo/shared.memcard" }, { "PS", "Game.chd", "Saves/psx/pcsx-card2.mcd" },
		{ "PICO8", "Game.p8", "Saves/pico8/cdata/game.p8d.txt" }, { "PKM", "Game.zip", "Saves/pokemini/Game 2.zip#Inner.eep" },
		{ "DC", "Game.chd", "Saves/dreamcast/Other.A1.bin" },
	};
	for (size_t i = 0; i < sizeof own / sizeof own[0]; i++) {
		game(own[i].folder, own[i].rom);
		take();
		file(own[i].counts, "save", T0 + 600);
		CHECK_STR(newer(&g_n), "save_new");
		CHECK_STR(newer(NULL), "save_newer");
	}
	for (size_t i = 0; i < sizeof never / sizeof never[0]; i++) {
		game(never[i].folder, never[i].rom);
		take();
		file(never[i].file, "save", T0 + 600);
		CHECK_STR(newer(&g_n), "resume");
		CHECK_STR(newer(NULL), "resume");
	}
	/* One card of a Dreamcast game changed, another gone. */
	game("DC", "Game.chd");
	file("Saves/dreamcast/Game.A1.bin", "card a1", T0 - 50);
	file("Saves/dreamcast/Game.B1.bin", "card b1", T0 - 50);
	take();
	CHECK_EQ(g_n.n, 2);
	gone("Saves/dreamcast/Game.B1.bin");
	CHECK_STR(newer(&g_n), "resume");
	file("Saves/dreamcast/Game.A1.bin", "card A1", T0 - 40);
	CHECK_STR(newer(&g_n), "save_changed");
}

/* The system's folder under another name: the note holds. */
static void renamed_folder(void)
{
	char from[400], to[400];
	game("GBA", "Game.gba");
	file("Saves/gba/Game.srm", "save one", T0);
	take();
	snprintf(from, sizeof from, "%s/Saves/gba", g_dir);
	snprintf(to, sizeof to, "%s/Saves/gbc", g_dir);
	CHECK_EQ(rename(from, to), 0);
	g_sys = sys_named("GBC");
	CHECK_STR(newer(&g_n), "resume");
	file("Saves/gbc/Game.srm", "save two", T0 + 5);
	CHECK_STR(newer(&g_n), "save_changed");
}

/* A large save is left for pp_sn_fill; the next note takes over the hashes of what has not changed. */
static int g_asked;
static int stop_now(void) { g_asked++; return 1; }

static void large_saves(void)
{
	const size_t len = 600 * 1024;
	char *big = calloc(1, len);
	game("DC", "Game.chd");
	big[len - 1] = 1;
	put("Saves/dreamcast/Game.A1.bin", big, len);
	at("Saves/dreamcast/Game.A1.bin", T0);
	file("Saves/dreamcast/Game.B1.bin", "small", T0);
	CHECK_EQ(take(), 1);
	CHECK_EQ(g_n.n, 2);
	CHECK(g_n.it[0].hash == 0 && g_n.it[1].hash != 0);
	g_m = g_n;
	CHECK_EQ(pp_sn_fill(&g_m, g_dir, g_sys, g_rom, stop_now), 0);
	CHECK_EQ(g_asked, 1);
	/* No hash: a time alone cannot be told from a change. */
	at("Saves/dreamcast/Game.A1.bin", T0 + 60);
	CHECK_STR(newer(&g_n), "save_changed");
	CHECK_EQ(pp_sn_fill(&g_m, g_dir, g_sys, g_rom, NULL), 0); /* not as noted any more */
	at("Saves/dreamcast/Game.A1.bin", T0);
	CHECK_EQ(pp_sn_fill(&g_m, g_dir, g_sys, g_rom, NULL), 1);
	CHECK(g_m.it[0].hash != 0);
	at("Saves/dreamcast/Game.A1.bin", T0 + 60);
	CHECK_STR(newer(&g_m), "resume");
	at("Saves/dreamcast/Game.A1.bin", T0);
	CHECK_EQ(pp_sn_take(&g_n, g_dir, g_sys, g_rom, g_state, &g_m), 0);
	CHECK(g_n.it[0].hash == g_m.it[0].hash);
	/* The last byte counts, and the length of a run of the same bytes. */
	big[len - 1] = 2;
	put("Saves/dreamcast/Game.A1.bin", big, len);
	CHECK_STR(newer(&g_n), "save_changed");
	free(big);
}

/* ---- PSP ---- */

static void le(uint8_t *p, uint32_t v, int bytes)
{
	for (int i = 0; i < bytes; i++) p[i] = (uint8_t)(v >> (8 * i));
}

static size_t sfo(uint8_t *p, const char *id)
{
	memset(p, 0, 128);
	memcpy(p, "\0PSF\1\1", 6);
	le(p + 8, 52, 4);  /* the keys */
	le(p + 12, 80, 4); /* the values */
	le(p + 16, 2, 4);
	le(p + 20, 0, 2); le(p + 24, 2, 4); le(p + 28, 4, 4); le(p + 32, 0, 4);
	le(p + 36, 9, 2); le(p + 40, (uint32_t)strlen(id) + 1, 4); le(p + 44, 16, 4); le(p + 48, 4, 4);
	memcpy(p + 52, "CATEGORY\0DISC_ID", 17);
	memcpy(p + 80, "UG", 3);
	memcpy(p + 84, id, strlen(id) + 1);
	return 100;
}

static size_t entry(uint8_t *p, const char *name, uint32_t lba, uint32_t len)
{
	const size_t n = strlen(name), size = (33 + n + 1) & ~(size_t)1;
	p[0] = (uint8_t)size;
	le(p + 2, lba, 4);
	le(p + 10, len, 4);
	p[32] = (uint8_t)n;
	memcpy(p + 33, name, n);
	return size;
}

#define ISO_SECTORS 21
/* A disc image of the folders and the PARAM.SFO alone. */
static uint8_t *iso(const char *id)
{
	uint8_t *d = calloc(ISO_SECTORS, 2048), *pvd = d + 16 * 2048, *root = d + 18 * 2048, *game_dir = d + 19 * 2048;
	memcpy(pvd, "\1CD001\1", 7);
	entry(pvd + 156, "\1", 18, 2048);
	root += entry(root, "\1", 18, 2048);
	root += entry(root, "PSP_GAME_X", 1, 2048);
	entry(root, "PSP_GAME", 19, 2048);
	game_dir += entry(game_dir, "ICON0.PNG;1", 1, 9);
	entry(game_dir, "PARAM.SFO;1", 20, (uint32_t)sfo(d + 20 * 2048, id));
	return d;
}

void test_psp_disc(void)
{
	char path[600], id[PP_PSP_DISC_LEN];
	snprintf(g_dir, sizeof g_dir, "/tmp/pp-unit-disc-%d", (int)getpid());
	clean();
	uint8_t *d = iso("ULUS10041");
	put("g.iso", (char *)d, ISO_SECTORS * 2048);
	snprintf(path, sizeof path, "%s/g.iso", g_dir);
	CHECK_EQ(pp_psp_disc_id(path, id), 0);
	CHECK_STR(id, "ULUS10041");
	put("g.iso", (char *)d, 19 * 2048); /* cut short */
	CHECK_EQ(pp_psp_disc_id(path, id), -1);
	CHECK_STR(id, "");
	/* A .cso: its sectors as they are, but the PARAM.SFO's as one stored deflate block. */
	const uint32_t table = 24 + (ISO_SECTORS + 1) * 4;
	const size_t cap = table + ISO_SECTORS * 2053;
	uint8_t *c = calloc(1, cap);
	size_t at_ = table;
	memcpy(c, "CISO", 4);
	le(c + 8, ISO_SECTORS * 2048, 4);
	le(c + 16, 2048, 4);
	c[20] = 1;
	for (uint32_t i = 0; i < ISO_SECTORS; i++) {
		const int packed = i == 20;
		le(c + 24 + i * 4, (uint32_t)at_ | (packed ? 0 : 0x80000000u), 4);
		if (packed) {
			memcpy(c + at_, "\1\0\10\377\367", 5);
			at_ += 5;
		}
		memcpy(c + at_, d + i * 2048, 2048);
		at_ += 2048;
	}
	le(c + 24 + ISO_SECTORS * 4, (uint32_t)at_, 4);
	put("g.cso", (char *)c, at_);
	snprintf(path, sizeof path, "%s/g.cso", g_dir);
	CHECK_EQ(pp_psp_disc_id(path, id), 0);
	CHECK_STR(id, "ULUS10041");
	c[at_ - 2048 - 5] = 7; /* damaged */
	put("g.cso", (char *)c, at_);
	CHECK_EQ(pp_psp_disc_id(path, id), -1);
	/* A .pbp: the PARAM.SFO between its first two offsets; an id that is none. */
	uint8_t pbp[40 + 128] = { 0 };
	memcpy(pbp, "\0PBP", 4);
	le(pbp + 8, 40, 4);
	le(pbp + 12, 40 + (uint32_t)sfo(pbp + 40, "NPUH10002"), 4);
	put("g.pbp", (char *)pbp, sizeof pbp);
	snprintf(path, sizeof path, "%s/g.pbp", g_dir);
	CHECK_EQ(pp_psp_disc_id(path, id), 0);
	CHECK_STR(id, "NPUH10002");
	sfo(pbp + 40, "homebrew1");
	put("g.pbp", (char *)pbp, sizeof pbp);
	CHECK_EQ(pp_psp_disc_id(path, id), -1);
	/* Another format, no file. */
	puts_("g.chd", "MComprHD and the rest of a header, forty bytes and more");
	snprintf(path, sizeof path, "%s/g.chd", g_dir);
	CHECK_EQ(pp_psp_disc_id(path, id), -1);
	CHECK_EQ(pp_psp_disc_id("/not/there.iso", id), -1);
	free(c);
	free(d);
	clean();
	rmdir(g_dir);
}

static void psp(void)
{
	uint8_t *d = iso("ULUS10041");
	game("PSP", "Game.iso");
	put("Roms/PSP/Game.iso", (char *)d, ISO_SECTORS * 2048);
	free(d);
	file("Saves/PSP/SAVEDATA/ULUS10041S0/DATA.BIN", "slot 0", T0 - 50);
	file("Saves/PSP/SAVEDATA/ULUS10041S0/PARAM.SFO", "about 0", T0 - 50);
	file("Saves/PSP/SAVEDATA/ULES00001S0/DATA.BIN", "another game's", T0 - 50);
	CHECK_EQ(take(), 0);
	CHECK_STR(g_n.disc, "ULUS10041");
	CHECK_EQ(g_n.n, 1);
	/* Another game's save, a hidden file, the losing side of a sync. */
	file("Saves/PSP/SAVEDATA/ULES00001S0/DATA.BIN", "another game's, newer", T0 + 600);
	puts_("Saves/PSP/SAVEDATA/ULUS10041S0/._DATA.BIN", "x");
	puts_("Saves/PSP/SAVEDATA/ULUS10041S0/DATA.sync-conflict-20261225-120000-ABCDEFG.BIN", "x");
	CHECK_STR(newer(&g_n), "resume");
	CHECK_STR(newer(NULL), "resume");
	at("Saves/PSP/SAVEDATA/ULUS10041S0/DATA.BIN", T0 + 3600);
	CHECK_STR(newer(&g_n), "resume");
	CHECK_STR(newer(NULL), "save_newer");
	file("Saves/PSP/SAVEDATA/ULUS10041S0/DATA.BIN", "slot 1", T0 + 3600);
	CHECK_STR(newer(&g_n), "save_changed");
	file("Saves/PSP/SAVEDATA/ULUS10041S0/DATA.BIN", "slot 0", T0 - 50);
	file("Saves/PSP/SAVEDATA/ULUS10041S1/DATA.BIN", "slot 1", T0 - 20);
	CHECK_STR(newer(&g_n), "save_new");
	/* More save folders than a note holds: none, so the times. */
	for (int i = 0; i < PP_SN_MAX; i++) {
		char rel[100];
		snprintf(rel, sizeof rel, "Saves/PSP/SAVEDATA/ULUS10041X%02d/DATA.BIN", i);
		file(rel, "slot", T0);
	}
	CHECK_EQ(take(), 0);
	CHECK_EQ(g_n.known, 0);
	CHECK_STR(newer(&g_n), "resume");
	/* A disc whose id cannot be read: as with no saves. */
	puts_("Roms/PSP/Game.iso", "MComprHD and the rest of a header, forty bytes and more");
	take();
	CHECK_STR(g_n.disc, "");
	CHECK_EQ(g_n.n, 0);
	CHECK_STR(newer(&g_n), "resume");
}

static void lines(void)
{
	char text[PP_SN_MAX * 80 + 80];
	game("DC", "Game.chd");
	file("Saves/dreamcast/Game.A1.bin", "one", T0);
	file("Saves/dreamcast/Game.B1.bin", "two", T0);
	take();
	memcpy(g_n.disc, "ULUS10041", PP_PSP_DISC_LEN);
	CHECK(pp_sn_format(&g_n, text, sizeof text) > 0);
	CHECK_EQ(pp_sn_format(&g_n, text, 60), -1);
	pp_sn_format(&g_n, text, sizeof text);
	memset(&g_m, 0, sizeof g_m);
	for (char *l = strtok(text, "\n"); l; l = strtok(NULL, "\n")) {
		char *eq = strchr(l, '=');
		*eq = 0;
		CHECK_EQ(pp_sn_parse(&g_m, l, eq + 1), 1);
	}
	CHECK_EQ(memcmp(&g_m, &g_n, sizeof g_n), 0);
	CHECK_EQ(pp_sn_parse(&g_m, "system", "GBA"), 0);
	/* A bad value: no note, and none written. */
	static const char *const bad[][2] = { { "state_file", "1 2" }, { "save", "1 2 3" }, { "save", "1 2 3 4 5" }, { "disc", "X" } };
	for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
		struct pp_save_note n = g_n;
		CHECK_EQ(pp_sn_parse(&n, bad[i][0], bad[i][1]), 1);
		CHECK_EQ(pp_sn_format(&n, text, sizeof text), 0);
		CHECK_STR(text, "");
		file("Saves/dreamcast/Game.A1.bin", "ONE", T0 + 5); /* by the times */
		CHECK_STR(newer(&n), "resume");
	}
}

void test_save_note(void)
{
	snprintf(g_dir, sizeof g_dir, "/tmp/pp-unit-note-%d", (int)getpid());
	noted_state();
	new_save();
	by_time();
	which_files();
	renamed_folder();
	large_saves();
	psp();
	lines();
	clean();
	rmdir(g_dir);
}
