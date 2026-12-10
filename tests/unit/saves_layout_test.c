/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: saves and states by system, and the options line a system keeps (src/features/saves_layout.h). */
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

/* Each launch's folders: the system's own, PSP's saves at Saves' root, Screenshots; RetroArch's menu: none. */
void test_saves_dirs(void)
{
	char saves[600], states[600], want[600];
	snprintf(g_dir, sizeof g_dir, "/tmp/pp-unit-saves-%d", (int)getpid());
	rm_tree();
	mkdir(g_dir, 0755);
	CHECK_EQ(pp_saves_dirs(g_dir, sys_named("GBA"), saves, sizeof saves, states, sizeof states), 0);
	snprintf(want, sizeof want, "%s/Saves/GBA", g_dir); CHECK_STR(saves, want);
	/* The exit save's path, each emulator's; nothing made for it. */
	char exit_state[600];
	CHECK_EQ(pp_exit_state_path("/g", sys_named("GBA"), "/g/Roms/GBA/Sub/Metroid (USA).gba", 0, exit_state, sizeof exit_state), 0);
	CHECK_STR(exit_state, "/g/States/GBA/Metroid (USA).state.auto");
	CHECK_EQ(pp_exit_state_path("/g", sys_named("PSP"), "/g/Roms/PSP/Game.iso", 1, exit_state, sizeof exit_state), 0);
	CHECK_STR(exit_state, "/g/Saves/PSP/PPSSPP_STATE/Game.auto.ppst");
	CHECK_EQ(pp_exit_state_path("/g", sys_named("GBA"), "/g/Roms/GBA/.hidden", 0, exit_state, sizeof exit_state), 0);
	CHECK_STR(exit_state, "/g/States/GBA/.hidden.state.auto");
	CHECK_EQ(pp_exit_state_path("/g", sys_named("GBA"), "/g/Roms/GBA/Game.gba", 0, exit_state, 10), -1);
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
	/* Dreamcast alone has its system folder always Bios/DC (systems.h PP_SYS_F_BIOS_FOLDER). */
	for (int i = 0; i < pp_system_count; i++)
		CHECK_EQ((pp_systems[i].flags & PP_SYS_F_BIOS_FOLDER) != 0, !strcmp(pp_systems[i].folder, "DC"));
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
