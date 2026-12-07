/* Unit tests: saves and states by system, and the move from the earlier layout (src/features/saves_layout.h).
 * GPL-2.0-only, see LICENSE. */
#include <dirent.h>

#include "recent.h"
#include "saves_layout.h"
#include "systems.h"
#include "unit.h"

static const struct pp_system *sys_named(const char *folder)
{
	for (int i = 0; i < pp_system_count; i++)
		if (!strcmp(pp_systems[i].folder, folder)) return &pp_systems[i];
	return NULL;
}

static int is_dir_(const char *rel)
{
	char p[600];
	struct stat st;
	snprintf(p, sizeof p, "%s/%s", g_dir, rel);
	return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

/* A file's text under g_dir, or "-" when there is none. */
static const char *text_of(const char *rel)
{
	static char buf[4096];
	char p[600];
	snprintf(p, sizeof p, "%s/%s", g_dir, rel);
	FILE *f = fopen(p, "rb");
	if (!f) return "-";
	size_t n = fread(buf, 1, sizeof buf - 1, f);
	fclose(f);
	buf[n] = 0;
	return buf;
}

static void rm_tree(void)
{
	char cmd[400];
	snprintf(cmd, sizeof cmd, "rm -rf '%s'", g_dir);
	if (system(cmd) != 0) fprintf(stderr, "cleanup of %s failed\n", g_dir);
}

/* Every file under g_dir with its text, one line each, sorted: the card's whole state. */
struct snap { char *lines[256]; int n; };

static void snap_walk(struct snap *s, const char *rel)
{
	char p[600];
	snprintf(p, sizeof p, "%s%s%s", g_dir, *rel ? "/" : "", rel);
	DIR *d = opendir(p);
	struct dirent *e;
	while (d && (e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
		char sub[600], line[5000];
		snprintf(sub, sizeof sub, "%s%s%s", rel, *rel ? "/" : "", e->d_name);
		if (is_dir_(sub)) {
			snprintf(line, sizeof line, "%s/", sub);
			snap_walk(s, sub);
		} else {
			snprintf(line, sizeof line, "%s = %s", sub, text_of(sub));
		}
		if (s->n < 256) s->lines[s->n++] = strdup(line);
	}
	if (d) closedir(d);
}

static int cmp_line(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static char *snapshot(void)
{
	struct snap s = { .n = 0 };
	snap_walk(&s, "");
	qsort(s.lines, (size_t)s.n, sizeof s.lines[0], cmp_line);
	size_t len = 1;
	for (int i = 0; i < s.n; i++) len += strlen(s.lines[i]) + 1;
	char *out = calloc(1, len);
	for (int i = 0; i < s.n; i++) { strcat(out, s.lines[i]); strcat(out, "\n"); free(s.lines[i]); }
	return out;
}

/* A card from the earlier layout: every save and state at the top of Saves/ and States/. */
static void earlier_card(void)
{
	rm_tree();
	mkdir(g_dir, 0755);
	static const char *const games[] = {
		"Roms/GBA/Metroid.gba", "Roms/GBA/Japan/Zelda (J).gba", "Roms/GBA/Dr. Mario.gba", "Roms/GBA/Conflict.gba",
		"Roms/GBA/boxart/Art.png",              /* the box art folder: no game */
		"Roms/SNES/Mario.sfc", "Roms/SNES/Aero.sfc", "Roms/MD/Aero.md",   /* the same name on two systems */
		"Roms/PS/Final Fantasy VII/FF7.m3u", "Roms/PS/Final Fantasy VII/FF7 (Disc 1).cue",
		"Roms/PSP/Game.iso", "Roms/PORTS/Port.sh", "Roms/DC/Crazy.chd", "Roms/GB/Tetris.zip", NULL };
	for (int i = 0; games[i]; i++) puts_(games[i], "rom");
	static const char *const files[] = {
		"Saves/Metroid.srm", "Saves/Metroid.rtc", "Saves/Zelda (J).srm", "Saves/Aero.srm", "Saves/Gone.srm",
		"Saves/Game.srm", "Saves/Port.srm", "Saves/Crazy.A1.bin", "Saves/Dr. Mario.srm", "Saves/._Metroid.srm",
		"Saves/mario.srm", "Saves/Art.srm", "Saves/Tetris.srm", "Saves/Metroid.srm.bak copy",
		"Saves/PSP/SAVEDATA/ULUS10000/DATA.BIN", "Saves/PSP/SYSTEM/ppsspp.ini", "Saves/PORTS/.config/port.cfg",
		"States/Metroid.state.auto", "States/Metroid.state1", "States/Metroid.state1.png", "States/Aero.state.auto",
		"States/FF7.state.auto", "States/Game.state.auto", "States/Conflict.state", "States/Gone.state.auto", NULL };
	for (int i = 0; files[i]; i++) {
		const char *name = strrchr(files[i], '/') + 1;
		puts_(files[i], name); /* each file's text: its own name */
	}
	puts_("States/GBA/Conflict.state", "newer");
	char recent[3000];
	snprintf(recent, sizeof recent,
	         "version=1\n"
	         "game=%s/Roms/GBA/Metroid.gba\nsystem=GBA\nstate=%s/States/Metroid.state.auto\nframe=none\nplayed_at=5\n"
	         "game=%s/Roms/SNES/Aero.sfc\nsystem=SNES\nstate=%s/States/Aero.state.auto\nframe=none\nplayed_at=4\n"
	         "game=%s/Roms/GBA/Gone.gba\nsystem=GBA\nstate=%s/States/Gone.state.auto\nframe=none\nplayed_at=3\n"
	         "game=%s/Roms/PSP/Game.iso\nsystem=PSP\nstate=%s/Saves/PSP/PPSSPP_STATE/Game.ppst\nframe=none\n"
	         "emulator=standalone\nplayed_at=2\n"
	         "game=%s/Roms/GBA/Dr. Mario.gba\nsystem=GBA\nstate=none\nframe=none\nplayed_at=1\n",
	         g_dir, g_dir, g_dir, g_dir, g_dir, g_dir, g_dir, g_dir, g_dir);
	puts_(PP_RECENT_LIST, recent);
}

static int run(int stop_at, struct pp_saves_layout_result *r)
{
	pp_saves_stop_at = stop_at;
	int rc = pp_saves_layout_move(g_dir, pp_systems, pp_system_count, r);
	pp_saves_stop_at = -1;
	return rc;
}

/* Each launch's folders: the system's own, PSP's saves at Saves' root, Screenshots; RetroArch's menu: none. */
void test_saves_dirs(void)
{
	char saves[600], states[600], want[600];
	snprintf(g_dir, sizeof g_dir, "/tmp/pp-unit-saves-%d", (int)getpid());
	rm_tree();
	mkdir(g_dir, 0755);
	CHECK_EQ(pp_saves_dirs(g_dir, sys_named("GBA"), saves, sizeof saves, states, sizeof states), 0);
	snprintf(want, sizeof want, "%s/Saves/GBA", g_dir); CHECK_STR(saves, want);
	snprintf(want, sizeof want, "%s/States/GBA", g_dir); CHECK_STR(states, want);
	CHECK(is_dir_("Saves/GBA") && is_dir_("States/GBA") && is_dir_("Screenshots"));
	CHECK_EQ(pp_saves_dirs(g_dir, sys_named("PSP"), saves, sizeof saves, states, sizeof states), 0);
	snprintf(want, sizeof want, "%s/Saves", g_dir); CHECK_STR(saves, want);
	snprintf(want, sizeof want, "%s/States/PSP", g_dir); CHECK_STR(states, want);
	CHECK(!is_dir_("Saves/PSP"));
	CHECK_EQ(pp_saves_dirs(g_dir, sys_named("DC"), saves, sizeof saves, states, sizeof states), 0);
	snprintf(want, sizeof want, "%s/Saves/DC", g_dir); CHECK_STR(saves, want);
	rm_tree();
	mkdir(g_dir, 0755);
	CHECK_EQ(pp_saves_dirs(g_dir, NULL, saves, sizeof saves, states, sizeof states), -1);
	CHECK(is_dir_("Screenshots") && !is_dir_("Saves") && !is_dir_("States"));
	/* A folder that cannot be made (a file in the way): none named. */
	puts_("Saves/SNES", "a file");
	CHECK_EQ(pp_saves_dirs(g_dir, sys_named("SNES"), saves, sizeof saves, states, sizeof states), -1);
	for (int i = 0; i < pp_system_count; i++)
		CHECK_EQ(pp_system_saves_at_root(&pp_systems[i]), !strcmp(pp_systems[i].folder, "PSP"));
	rm_tree();
}

/* The move: one system renamed, several copied, none kept; PSP's saves, Ports, folders and hidden files untouched;
 * nothing replaced, nothing deleted; the game switcher's list follows; once only. */
void test_saves_layout_move(void)
{
	struct pp_saves_layout_result r;
	char want[1200];
	snprintf(g_dir, sizeof g_dir, "/tmp/pp-unit-saves-%d", (int)getpid());
	earlier_card();
	CHECK_EQ(run(-1, &r), 0);
	CHECK_EQ(r.ran, 1);
	/* One system: renamed into its folder, the text it had. */
	static const char *const moved[][2] = {
		{ "Saves/GBA/Metroid.srm", "Metroid.srm" }, { "Saves/GBA/Metroid.rtc", "Metroid.rtc" },
		{ "Saves/GBA/Zelda (J).srm", "Zelda (J).srm" },            /* a game in a subfolder */
		{ "Saves/GBA/Dr. Mario.srm", "Dr. Mario.srm" },            /* a '.' in the name */
		{ "Saves/SNES/mario.srm", "mario.srm" },                   /* another case */
		{ "Saves/DC/Crazy.A1.bin", "Crazy.A1.bin" },               /* Flycast's VMU of one game */
		{ "Saves/GB/Tetris.srm", "Tetris.srm" },                   /* a zipped game */
		{ "States/GBA/Metroid.state.auto", "Metroid.state.auto" }, { "States/GBA/Metroid.state1", "Metroid.state1" },
		{ "States/GBA/Metroid.state1.png", "Metroid.state1.png" },
		{ "States/PS/FF7.state.auto", "FF7.state.auto" },          /* a game in its own folder */
		{ "States/PSP/Game.state.auto", "Game.state.auto" },       /* PSP's RetroArch states: States/PSP */
	};
	for (size_t i = 0; i < sizeof moved / sizeof moved[0]; i++) {
		CHECK_STR(text_of(moved[i][0]), moved[i][1]);
		snprintf(want, sizeof want, "%s/%s", strncmp(moved[i][0], "Saves", 5) ? "States" : "Saves", moved[i][1]);
		CHECK_STR(text_of(want), "-");
	}
	/* Several systems: a copy in each, the file still at the top. */
	CHECK_STR(text_of("Saves/SNES/Aero.srm"), "Aero.srm");
	CHECK_STR(text_of("Saves/MD/Aero.srm"), "Aero.srm");
	CHECK_STR(text_of("Saves/Aero.srm"), "Aero.srm");
	CHECK_STR(text_of("States/SNES/Aero.state.auto"), "Aero.state.auto");
	CHECK_STR(text_of("States/MD/Aero.state.auto"), "Aero.state.auto");
	CHECK_STR(text_of("States/Aero.state.auto"), "Aero.state.auto");
	/* Kept where they were: no game, PSP's save, a port, hidden, not an extension, the box art folder's name. */
	static const char *const kept[] = { "Saves/Gone.srm", "Saves/Game.srm", "Saves/Port.srm", "Saves/._Metroid.srm",
	                                    "Saves/Metroid.srm.bak copy", "Saves/Art.srm", "States/Gone.state.auto", NULL };
	for (int i = 0; kept[i]; i++) CHECK_STR(text_of(kept[i]), strrchr(kept[i], '/') + 1);
	CHECK(!is_dir_("Saves/PSP/PSP") && !is_dir_("Saves/PORTS/PORTS") && !is_dir_("Saves/PSP/GBA"));
	CHECK_STR(text_of("Saves/PSP/SAVEDATA/ULUS10000/DATA.BIN"), "DATA.BIN");
	CHECK_STR(text_of("Saves/PORTS/.config/port.cfg"), "port.cfg");
	/* The system's folder had that name: neither replaced nor removed. */
	CHECK_STR(text_of("States/GBA/Conflict.state"), "newer");
	CHECK_STR(text_of("States/Conflict.state"), "Conflict.state");
	CHECK_EQ(r.moved, 12);
	CHECK_EQ(r.copied, 4);
	CHECK_EQ(r.kept, 9); /* the 6 above not hidden, Aero's two, Conflict.state */
	CHECK_EQ(r.failed, 0);
	/* The list: the states that moved at their new place; the others as they were. */
	struct pp_recent l;
	CHECK_EQ(pp_recent_load(g_dir, &l), 0);
	CHECK_EQ(l.n, 5);
	CHECK_EQ(r.recent, 2);
	snprintf(want, sizeof want, "%s/States/GBA/Metroid.state.auto", g_dir); CHECK_STR(l.e[0].state, want);
	snprintf(want, sizeof want, "%s/States/SNES/Aero.state.auto", g_dir); CHECK_STR(l.e[1].state, want);
	snprintf(want, sizeof want, "%s/States/Gone.state.auto", g_dir); CHECK_STR(l.e[2].state, want);
	snprintf(want, sizeof want, "%s/Saves/PSP/PPSSPP_STATE/Game.ppst", g_dir); CHECK_STR(l.e[3].state, want);
	CHECK(l.e[3].standalone);
	CHECK_STR(l.e[4].state, "");
	CHECK_STR(text_of(PP_SAVES_LAYOUT_DONE), "version=1\n");
	CHECK(is_dir_("Screenshots"));
	/* Once only: with the file there, files at the top stay. */
	char *before = snapshot();
	puts_("Saves/Metroid.srm", "a new one");
	CHECK_EQ(run(-1, &r), 0);
	CHECK_EQ(r.ran, 0);
	CHECK_STR(text_of("Saves/Metroid.srm"), "a new one");
	unlink(strcat(strcpy(want, g_dir), "/Saves/Metroid.srm"));
	char *after = snapshot();
	CHECK_STR(after, before);
	free(after);
	/* The file removed (by hand): a second run changes nothing it made, and replaces nothing. */
	unlink(strcat(strcpy(want, g_dir), "/" PP_SAVES_LAYOUT_DONE));
	CHECK_EQ(run(-1, &r), 0);
	CHECK_EQ(r.ran, 1);
	CHECK_EQ(r.moved + r.copied, 0);
	after = snapshot();
	CHECK_STR(after, before);
	free(after);
	free(before);

	/* A card with nothing at the top: no games read, only the file. */
	rm_tree();
	mkdir(g_dir, 0755);
	puts_("PaperPlane/settings.txt", "");
	puts_("Saves/GBA/Metroid.srm", "x");
	puts_("Roms/GBA/Metroid.gba", "rom");
	CHECK_EQ(run(-1, &r), 0);
	CHECK(r.ran && !r.moved && !r.kept);
	CHECK_STR(text_of(PP_SAVES_LAYOUT_DONE), "version=1\n");
	rm_tree();
}

/* Cut short at every step, as at a power cut, then run again: the same card as a run never cut. A temporary file
 * left half written is written again. */
void test_saves_layout_cut(void)
{
	struct pp_saves_layout_result r;
	snprintf(g_dir, sizeof g_dir, "/tmp/pp-unit-saves-%d", (int)getpid());
	earlier_card();
	CHECK_EQ(run(-1, &r), 0);
	int steps = pp_saves_steps;
	CHECK(steps >= 12 + 4 * 2 + 2); /* renames, each copy's two steps, the list and the file */
	char *want = snapshot();
	for (int k = 0; k < steps; k++) {
		earlier_card();
		CHECK_EQ(run(k, &r), -1);
		CHECK_STR(text_of(PP_SAVES_LAYOUT_DONE), "-");
		/* A temporary file part written: more in it before the next run. */
		static const char *const dirs[] = { "Saves/SNES", "Saves/MD", "States/SNES", "States/MD", NULL };
		for (int i = 0; dirs[i]; i++) {
			char p[600];
			snprintf(p, sizeof p, "%s/%s", g_dir, dirs[i]);
			DIR *d = opendir(p);
			struct dirent *e;
			while (d && (e = readdir(d))) {
				if (strncmp(e->d_name, ".pp-tmp-", 8)) continue;
				char t[700];
				snprintf(t, sizeof t, "%s/%s", p, e->d_name);
				FILE *f = fopen(t, "ab");
				if (f) { fputs(" and the rest of a longer file", f); fclose(f); }
			}
			if (d) closedir(d);
		}
		CHECK_EQ(run(-1, &r), 0);
		char *got = snapshot();
		if (strcmp(got, want)) fprintf(stderr, "cut before step %d:\n%s\nwant:\n%s\n", k, got, want);
		CHECK_STR(got, want);
		free(got);
	}
	free(want);
	rm_tree();
}

/* The line an options file keeps (systems.h pp_system_kept_option): added, a changed value put back, a second line of
 * the key dropped, the other lines as they were; a file that has it exactly is not written. */
void test_options_keep(void)
{
	char path[600];
	const char *line = pp_system_kept_option(sys_named("DC"));
	snprintf(g_dir, sizeof g_dir, "/tmp/pp-unit-saves-%d", (int)getpid());
	rm_tree();
	mkdir(g_dir, 0755);
	CHECK_STR(line, "reicast_per_content_vmus = \"All VMUs\"\n");
	CHECK(strstr(sys_named("DC")->core_options, line) != NULL); /* a new file has it */
	CHECK(pp_system_kept_option(sys_named("GBA")) == NULL && pp_system_kept_option(sys_named("PSP")) == NULL);
	snprintf(path, sizeof path, "%s/core-options-DC.cfg", g_dir);
	puts_("core-options-DC.cfg", "reicast_language = \"English\"\nreicast_enable_dsp = \"disabled\"");
	CHECK_EQ(pp_options_keep(path, line), 1);
	CHECK_STR(text_of("core-options-DC.cfg"), "reicast_language = \"English\"\nreicast_enable_dsp = \"disabled\"\n"
	                                          "reicast_per_content_vmus = \"All VMUs\"\n");
	struct stat a, b;
	stat(path, &a);
	CHECK_EQ(pp_options_keep(path, line), 0);
	stat(path, &b);
	CHECK_EQ(a.st_ino, b.st_ino); /* not written again */
	puts_("core-options-DC.cfg", "reicast_per_content_vmus = \"VMU A1\"\nreicast_language = \"English\"\n"
	                             "reicast_per_content_vmus_x = \"1\"\nreicast_per_content_vmus=\"disabled\"\n");
	CHECK_EQ(pp_options_keep(path, line), 1);
	CHECK_STR(text_of("core-options-DC.cfg"), "reicast_language = \"English\"\nreicast_per_content_vmus_x = \"1\"\n"
	                                          "reicast_per_content_vmus = \"All VMUs\"\n");
	puts_("core-options-DC.cfg", "reicast_per_content_vmus = \"All VMUs\"\nreicast_per_content_vmus = \"All VMUs\"\n");
	CHECK_EQ(pp_options_keep(path, line), 1);
	CHECK_STR(text_of("core-options-DC.cfg"), "reicast_per_content_vmus = \"All VMUs\"\n");
	CHECK_STR(text_of("core-options-DC.cfg.tmp"), "-");
	snprintf(path, sizeof path, "%s/missing.cfg", g_dir);
	CHECK_EQ(pp_options_keep(path, line), -1);
	rm_tree();
}

/* Dreamcast's cards per game: each port's new card a copy of the shared one; a card there never replaced; no shared
 * card, no copy; an .m3u's name; the shared cards untouched. */
void test_cards_seed(void)
{
	char saves[600], sys[600], bios[600];
	const char *from[] = { sys, NULL, NULL };
	snprintf(g_dir, sizeof g_dir, "/tmp/pp-unit-saves-%d", (int)getpid());
	rm_tree();
	mkdir(g_dir, 0755);
	snprintf(saves, sizeof saves, "%s/Saves/DC", g_dir);
	snprintf(sys, sizeof sys, "%s/Bios/DC", g_dir);
	puts_("Bios/DC/dc/vmu_save_A1.bin", "shared A1");
	puts_("Saves/DC/.keep", "");
	/* One port (the RK3326's A1): the first launch copies it, the next one does not. */
	CHECK_EQ(pp_cards_seed(saves, from, "/mnt/games/Roms/DC/Crazy Taxi (USA).chd"), 1);
	CHECK_STR(text_of("Saves/DC/Crazy Taxi (USA).A1.bin"), "shared A1");
	CHECK_STR(text_of("Saves/DC/Crazy Taxi (USA).B1.bin"), "-");
	puts_("Saves/DC/Crazy Taxi (USA).A1.bin", "played since");
	CHECK_EQ(pp_cards_seed(saves, from, "/mnt/games/Roms/DC/Crazy Taxi (USA).chd"), 0);
	CHECK_STR(text_of("Saves/DC/Crazy Taxi (USA).A1.bin"), "played since");
	/* Four ports (the H700's A1 to D1), a playlist: its own name; a card already there kept. */
	puts_("Bios/DC/dc/vmu_save_B1.bin", "shared B1");
	puts_("Bios/DC/dc/vmu_save_C1.bin", "shared C1");
	puts_("Bios/DC/dc/vmu_save_D1.bin", "shared D1");
	puts_("Saves/DC/Shenmue.C1.bin", "its own C1");
	CHECK_EQ(pp_cards_seed(saves, from, "/mnt/games/Roms/DC/Shenmue/Shenmue.m3u"), 3);
	CHECK_STR(text_of("Saves/DC/Shenmue.A1.bin"), "shared A1");
	CHECK_STR(text_of("Saves/DC/Shenmue.B1.bin"), "shared B1");
	CHECK_STR(text_of("Saves/DC/Shenmue.C1.bin"), "its own C1");
	CHECK_STR(text_of("Saves/DC/Shenmue.D1.bin"), "shared D1");
	CHECK_STR(text_of("Saves/DC/Shenmue (Disc 1).A1.bin"), "-");
	CHECK_STR(text_of("Bios/DC/dc/vmu_save_A1.bin"), "shared A1");
	/* Bios/DC's dc/ has none: Bios/dc/'s (Flycast's folder when it was given Bios/). */
	snprintf(sys, sizeof sys, "%s/Bios/Other", g_dir);
	snprintf(bios, sizeof bios, "%s/Bios", g_dir);
	from[1] = bios;
	puts_("Bios/dc/vmu_save_A1.bin", "Bios' own A1");
	CHECK_EQ(pp_cards_seed(saves, from, "/mnt/games/Roms/DC/Rez.cdi"), 1);
	CHECK_STR(text_of("Saves/DC/Rez.A1.bin"), "Bios' own A1");
	/* No shared card: nothing (the core makes an empty one). */
	from[1] = NULL;
	CHECK_EQ(pp_cards_seed(saves, from, "/mnt/games/Roms/DC/Soul Calibur.gdi"), 0);
	CHECK_STR(text_of("Saves/DC/Soul Calibur.A1.bin"), "-");
	/* No temporary file left. */
	DIR *d = opendir(saves);
	struct dirent *e;
	int temps = 0;
	while (d && (e = readdir(d))) temps += !strncmp(e->d_name, ".pp-tmp-", 8);
	if (d) closedir(d);
	CHECK_EQ(temps, 0);
	rm_tree();
}
