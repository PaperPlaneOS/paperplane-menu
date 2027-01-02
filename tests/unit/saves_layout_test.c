/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: saves and states by system, and the options line a system keeps (src/features/saves_layout.h). */
#include <sys/time.h>
#include <time.h>

#include "saves_layout.h"
#include "systems.h"
#include "unit.h"

static const struct pp_system *sys_named(const char *key)
{
	for (int i = 0; i < pp_system_count; i++)
		if (!strcmp(pp_systems[i].key, key)) return &pp_systems[i];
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

static void mkdir_(const char *rel)
{
	char p[600];
	snprintf(p, sizeof p, "%s/%s", g_dir, rel);
	mkdir(p, 0755);
}

/* The file as if written so many seconds ago. */
static void age_(const char *rel, int s)
{
	char p[600];
	struct timeval t[2] = { { time(NULL) - s, 0 }, { time(NULL) - s, 0 } };
	snprintf(p, sizeof p, "%s/%s", g_dir, rel);
	utimes(p, t);
}

static void rm_tree(void)
{
	char cmd[400];
	snprintf(cmd, sizeof cmd, "rm -rf '%s'", g_dir);
	if (system(cmd) != 0) fprintf(stderr, "cleanup of %s failed\n", g_dir);
}

/* Each launch's folders: the system's own, PSP's saves at Saves' root, Screenshots; RetroArch's menu: none. */
void test_saves_dirs(void)
{
	char saves[600], states[600], want[600];
	snprintf(g_dir, sizeof g_dir, "/tmp/pp-unit-saves-%d", (int)getpid());
	rm_tree();
	mkdir(g_dir, 0755);
	const struct pp_emulator *gpsp = pp_emu_find("GBA", "gpsp"), *mgba = pp_emu_find("GBA", "mgba");
	CHECK(gpsp && mgba && mgba->core);
	CHECK_EQ(pp_saves_dirs(g_dir, sys_named("GBA"), gpsp, "Game.x", saves, sizeof saves, states, sizeof states), 0);
	snprintf(want, sizeof want, "%s/Saves/gba", g_dir); CHECK_STR(saves, want);
	/* The exit save's path, each emulator's; nothing made for it. */
	char exit_state[600];
	CHECK_EQ(pp_exit_state_path("/g", sys_named("GBA"), gpsp, "/g/Roms/GBA/Sub/Metroid (USA).gba", exit_state, sizeof exit_state), 0);
	CHECK_STR(exit_state, "/g/States/gba/gpSP/Metroid (USA).state.auto");
	CHECK_EQ(pp_exit_state_path("/g", sys_named("PSP"), pp_emu_find("PSP", "standalone"), "/g/Roms/PSP/Game.iso", exit_state, sizeof exit_state), 0);
	CHECK_STR(exit_state, "/g/Saves/PSP/PPSSPP_STATE/Game.auto.ppst");
	CHECK_EQ(pp_exit_state_path("/g", sys_named("GBA"), gpsp, "/g/Roms/GBA/.hidden", exit_state, sizeof exit_state), 0);
	CHECK_STR(exit_state, "/g/States/gba/gpSP/.hidden.state.auto");
	CHECK_EQ(pp_exit_state_path("/g", sys_named("GBA"), gpsp, "/g/Roms/GBA/Game.gba", exit_state, 10), -1);
	snprintf(want, sizeof want, "%s/States/gba/gpSP", g_dir); CHECK_STR(states, want);
	CHECK(is_dir_("Saves/gba") && is_dir_("States/gba/gpSP") && is_dir_("Screenshots"));
	CHECK_EQ(pp_saves_dirs(g_dir, sys_named("PSP"), NULL, "Game.x", saves, sizeof saves, states, sizeof states), 0);
	snprintf(want, sizeof want, "%s/Saves", g_dir); CHECK_STR(saves, want);
	snprintf(want, sizeof want, "%s/States/psp/PPSSPP", g_dir); CHECK_STR(states, want);
	CHECK(!is_dir_("Saves/PSP"));
	CHECK_EQ(pp_saves_dirs(g_dir, sys_named("DC"), NULL, "Game.x", saves, sizeof saves, states, sizeof states), 0);
	snprintf(want, sizeof want, "%s/Saves/dreamcast", g_dir); CHECK_STR(saves, want);
	/* Another core: its own states, the same in-game saves. */
	CHECK_EQ(pp_saves_dirs(g_dir, sys_named("GBA"), mgba, "/r/Game.gba", saves, sizeof saves, states, sizeof states), 0);
	snprintf(want, sizeof want, "%s/Saves/gba", g_dir); CHECK_STR(saves, want);
	snprintf(want, sizeof want, "%s/States/gba/mGBA", g_dir); CHECK_STR(states, want);
	CHECK(is_dir_("States/gba/mGBA"));
	CHECK_EQ(pp_exit_state_path(g_dir, sys_named("GBA"), mgba, "/r/Game.gba", exit_state, sizeof exit_state), 0);
	snprintf(want, sizeof want, "%s/States/gba/mGBA/Game.state.auto", g_dir); CHECK_STR(exit_state, want);
	CHECK(!pp_states_there(g_dir, sys_named("GBA"), "/r/Game.gba"));
	puts_("States/gba/mGBA/Game.state1", "state");
	CHECK(pp_states_there(g_dir, sys_named("GBA"), "/r/Game.gba"));
	/* The name from before: used while it is the only one; with both, the newer save's side, the states' by themselves. */
	rm_tree();
	mkdir(g_dir, 0755);
	puts_("Saves/PS/Other.srm", "save");
	CHECK_EQ(pp_saves_dirs(g_dir, sys_named("PS"), NULL, "/r/Game.cue", saves, sizeof saves, states, sizeof states), 0);
	snprintf(want, sizeof want, "%s/Saves/PS", g_dir); CHECK_STR(saves, want);
	snprintf(want, sizeof want, "%s/States/psx/PCSX-ReARMed", g_dir); CHECK_STR(states, want);
	puts_("Saves/PS/Game.srm", "old");
	mkdir_("Saves/psx");
	pp_saves_path(g_dir, sys_named("PS"), "/r/Game.cue", saves, sizeof saves);
	snprintf(want, sizeof want, "%s/Saves/PS", g_dir); CHECK_STR(saves, want);
	pp_saves_path(g_dir, sys_named("PS"), "/r/New.cue", saves, sizeof saves);
	snprintf(want, sizeof want, "%s/Saves/psx", g_dir); CHECK_STR(saves, want);
	puts_("Saves/psx/Game.srm", "new");
	age_("Saves/PS/Game.srm", 100);
	pp_saves_path(g_dir, sys_named("PS"), "/r/Game.cue", saves, sizeof saves);
	CHECK_STR(saves, want);
	age_("Saves/psx/Game.srm", 200);
	pp_saves_path(g_dir, sys_named("PS"), "/r/Game.cue", saves, sizeof saves);
	snprintf(want, sizeof want, "%s/Saves/PS", g_dir); CHECK_STR(saves, want);
	puts_("States/PS/Game.state.auto", "state");
	CHECK_EQ(pp_exit_state_path(g_dir, sys_named("PS"), NULL, "/r/Game.cue", exit_state, sizeof exit_state), 0);
	snprintf(want, sizeof want, "%s/States/PS/Game.state.auto", g_dir); CHECK_STR(exit_state, want);
	rm_tree();
	mkdir(g_dir, 0755);
	CHECK_EQ(pp_saves_dirs(g_dir, NULL, NULL, "Game.x", saves, sizeof saves, states, sizeof states), -1);
	CHECK(is_dir_("Screenshots") && !is_dir_("Saves") && !is_dir_("States"));
	/* A folder that cannot be made (a file in the way): none named. */
	puts_("Saves/snes", "a file");
	CHECK_EQ(pp_saves_dirs(g_dir, sys_named("SNES"), NULL, "Game.x", saves, sizeof saves, states, sizeof states), -1);
	for (int i = 0; i < pp_system_count; i++)
		CHECK_EQ(pp_system_saves_at_root(&pp_systems[i]), !strcmp(pp_systems[i].key, "PSP"));
	rm_tree();
}

static void check_states(const char *key, const struct pp_emulator *e, const char *want_rel)
{
	char saves[600], states[600], want[600];
	CHECK_EQ(pp_saves_dirs(g_dir, sys_named(key), e, "/r/Game.x", saves, sizeof saves, states, sizeof states), 0);
	snprintf(want, sizeof want, "%s/%s", g_dir, want_rel);
	CHECK_STR(states, want);
}

/* States loose in States/<system>, from a version before the cores' folders. */
void test_loose_states(void)
{
	static const struct { const char *name; size_t stem; } names[] = {
		{ "Game.state", 4 }, { "Game.state12", 4 }, { "Game.state.auto", 4 }, { "Game.state1.png", 4 }, { "Game.state.auto.png", 4 },
		{ "Game.state.auto.bak", 4 }, { "Game.state of play.state3", 18 }, { "A.b.state", 3 }, { "Game.stateful", 0 }, { "Game.srm", 0 },
		{ ".state", 0 }, { "._Game.state", 0 }, { "Game.state1x", 0 }, { "gpSP", 0 }, { "Game.replay1", 0 },
	};
	for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) CHECK_EQ(pp_state_stem(names[i].name), names[i].stem);

	const struct pp_emulator *gpsp = pp_emu_find("GBA", "gpsp"), *mgba = pp_emu_find("GBA", "mgba");
	char p[600], want[600];
	snprintf(g_dir, sizeof g_dir, "/tmp/pp-unit-loose-%d", (int)getpid());
	rm_tree();
	mkdir(g_dir, 0755);
	/* Another game's say nothing about this one. */
	puts_("States/gba/Game 2.state1", "x");
	check_states("GBA", gpsp, "States/gba/gpSP");
	/* Its own: gpSP's, and no other's. */
	puts_("States/gba/Game.state2", "slot");
	age_("States/gba/Game.state2", 50);
	CHECK(pp_states_there(g_dir, sys_named("GBA"), "/r/Game.x"));
	check_states("GBA", gpsp, "States/gba");
	check_states("GBA", mgba, "States/gba/mGBA");
	/* In both: the newer side. */
	puts_("States/gba/gpSP/Game.state2", "slot");
	age_("States/gba/gpSP/Game.state2", 100);
	check_states("GBA", gpsp, "States/gba");
	age_("States/gba/Game.state2", 200);
	check_states("GBA", gpsp, "States/gba/gpSP");
	/* One that did not load does not count as new. */
	puts_("States/gba/Game.state.auto.bak", "bad");
	check_states("GBA", gpsp, "States/gba/gpSP");
	/* A noted exit save: the newer of the two, or the one there is; never another core's. */
	puts_("States/gba/gpSP/Game.state.auto", "own");
	puts_("States/gba/Game.state.auto", "loose");
	age_("States/gba/gpSP/Game.state.auto", 100);
	snprintf(p, sizeof p, "%s/States/gba/gpSP/Game.state.auto", g_dir);
	snprintf(want, sizeof want, "%s/States/gba/Game.state.auto", g_dir);
	CHECK_EQ(pp_state_follow(g_dir, sys_named("GBA"), gpsp, p, sizeof p), 1); CHECK_STR(p, want);
	CHECK_EQ(pp_state_follow(g_dir, sys_named("GBA"), gpsp, p, sizeof p), 0);
	unlink(want);
	CHECK_EQ(pp_state_follow(g_dir, sys_named("GBA"), gpsp, p, sizeof p), 1);
	snprintf(want, sizeof want, "%s/States/gba/gpSP/Game.state.auto", g_dir); CHECK_STR(p, want);
	puts_("States/gba/Game.state.auto", "loose");
	snprintf(p, sizeof p, "%s/States/gba/mGBA/Game.state.auto", g_dir);
	CHECK_EQ(pp_state_follow(g_dir, sys_named("GBA"), mgba, p, sizeof p), 0);
	/* With the folder's name from before too, all three count. */
	puts_("States/PS/Game.state1", "oldest name");
	check_states("PS", NULL, "States/PS");
	puts_("States/psx/Game.state1", "loose");
	age_("States/PS/Game.state1", 100);
	check_states("PS", NULL, "States/psx");
	puts_("States/psx/PCSX-ReARMed/Game.state1", "own");
	age_("States/psx/Game.state1", 50);
	check_states("PS", NULL, "States/psx/PCSX-ReARMed");
	age_("States/psx/PCSX-ReARMed/Game.state1", 200);
	age_("States/psx/Game.state1", 300);
	check_states("PS", NULL, "States/PS");
	/* Only that folder, and no state in it: it keeps being the one, so that it can be renamed whole. */
	puts_("States/DC/Other.state1", "x");
	check_states("DC", NULL, "States/DC");
	/* A rename that the power cut in the middle: the states are found again first. */
	puts_("States/snes.pp-rename/Game.state1", "x");
	check_states("SNES", NULL, "States/snes");
	rm_tree();
}

/* A state that did not load is kept beside the game's next one. */
void test_state_keep(void)
{
	char state[600], other[600];
	struct stat st;
	snprintf(g_dir, sizeof g_dir, "/tmp/pp-unit-keep-%d", (int)getpid());
	rm_tree();
	mkdir(g_dir, 0755);
	puts_("Game.state.auto", "one");
	snprintf(state, sizeof state, "%s/Game.state.auto", g_dir);
	snprintf(other, sizeof other, "%s/resume.state", g_dir);
	CHECK_EQ(pp_state_keep(state, state), 0);
	CHECK_STR(text_of("Game.state.auto.bak"), "one");
	CHECK(stat(state, &st) != 0);
	CHECK_EQ(pp_state_keep(state, state), -1); /* none */
	/* One a game, the newest. */
	puts_("resume.state", "two");
	CHECK_EQ(pp_state_keep(other, state), 0);
	CHECK_STR(text_of("Game.state.auto.bak"), "two");
	puts_("Game.state.auto", "an older one");
	age_("Game.state.auto", 100);
	CHECK_EQ(pp_state_keep(state, state), 1);
	CHECK_STR(text_of("Game.state.auto.bak"), "two");
	CHECK_STR(text_of("Game.state.auto"), "an older one");
	/* From another filesystem, as with States on a games card (where there is one to test with). */
	struct stat here;
	if (stat("/dev/shm", &st) == 0 && stat(g_dir, &here) == 0 && st.st_dev != here.st_dev) {
		snprintf(other, sizeof other, "/dev/shm/pp-unit-keep-%d", (int)getpid());
		FILE *f = fopen(other, "wb");
		CHECK(f && fputs("three", f) >= 0 && fclose(f) == 0);
		CHECK_EQ(pp_state_keep(other, state), 0);
		CHECK_STR(text_of("Game.state.auto.bak"), "three");
		CHECK(stat(other, &st) != 0);
		f = fopen(other, "wb"); /* and a place that becomes the game's exit save, over the old one */
		CHECK(f && fputs("four", f) >= 0 && fclose(f) == 0);
		CHECK_EQ(pp_state_move(other, state), 0);
		CHECK_STR(text_of("Game.state.auto"), "four");
		CHECK(stat(other, &st) != 0);
		CHECK_EQ(pp_state_move(other, state), -1); /* none: the one there stays */
		CHECK_STR(text_of("Game.state.auto"), "four");
	}
	rm_tree();
}

/* The line an options file keeps (systems.h pp_system_kept_option): added, a changed value put back, a second line of
 * the key dropped, the other lines as they were; a file that has it exactly is not written. */
void test_options_keep(void)
{
	char path[600];
	const char *line = pp_system_kept_option(sys_named("DC"), "", 640, 480);
	snprintf(g_dir, sizeof g_dir, "/tmp/pp-unit-saves-%d", (int)getpid());
	rm_tree();
	mkdir(g_dir, 0755);
	CHECK_STR(line, "reicast_per_content_vmus = \"All VMUs\"\n");
	CHECK(strstr(sys_named("DC")->core_options, line) != NULL); /* a new file has it */
	CHECK(!pp_system_kept_option(sys_named("GBA"), "", 640, 480) && !pp_system_kept_option(sys_named("PSP"), "", 640, 480));
	static const struct { int w, h; const char *shape; } screens[] = {
		{ 640, 480, "4:3" }, { 720, 540, "4:3" }, { 1024, 768, "4:3" }, { 720, 480, "3:2" }, { 1280, 720, "3:2" }, { 720, 720, "1:1" },
	};
	for (size_t i = 0; i < sizeof screens / sizeof screens[0]; i++) {
		char want[2][40];
		snprintf(want[0], sizeof want[0], "dsperate_shape = \"%s\"\n", screens[i].shape);
		snprintf(want[1], sizeof want[1], "arq_nds_shape = \"%s\"\n", screens[i].shape);
		for (int k = 0; k < 2; k++)
			CHECK_STR(pp_system_kept_option(sys_named("NDS"), pp_emu_row("NDS", k)->core, screens[i].w, screens[i].h), want[k]);
	}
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
