/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: what the menu can run. */
#ifndef PP_SYSTEMS_H
#define PP_SYSTEMS_H

struct pp_system {
	/* Its name in themes, settings, logs and what PaperPlane keeps about its games. The folders had this name too
	 * before they got ES-DE's (folders.h). */
	const char *key;
	const char *folder;  /* its own under Roms/, Saves/ and States/, ES-DE's name */
	const char *title;
	const char *core;    /* file name in the core folder */
	const char *const *exts;
	/* Core options this system needs, or NULL. When set, the system gets its own options
	 * file, PaperPlane/core-options-<key>.cfg, written with these lines the first time. */
	const char *core_options;
	/* PP_SYS_F_PORTS: not a RetroArch system but Ports (ports.h): core NULL, each entry a script bash runs.
	 * PP_SYS_F_GPU_TOP: the GPU at its top clock while one of its games runs (kernel_mainline.h pp_gpu_game_top).
	 * PP_SYS_F_GAME_CARDS: Dreamcast's memory cards, one set per game in the save folder (systems.c PP_DC_CARDS, the
	 * line its options file keeps: pp_system_kept_option).
	 * PP_SYS_F_BIOS_FOLDER: RetroArch's system folder is always Bios/<key>, made when missing (main.c
	 * write_runtime_cfg), never Bios/: its core keeps its files in a folder of its own under the system folder
	 * (Flycast VL: dc/), and on vfat, whose names have no case, a Bios/dc made with Bios/ as the system folder would
	 * then be taken for Bios/DC.
	 * PP_SYS_F_SLOW_START: its games take a second or more to start (Nintendo 64, Dreamcast, PSP, Arcade, Neo Geo): the launch's Starting
	 * screen fades in with the fade to black, not a second after the key (main.c run_game). A row without any has 0.
	 * PP_SYS_F_NO_CHEEVOS: its core has no RetroAchievements (src/features/cheevos.h).
	 * PP_SYS_F_STICK: its games may read a left stick, so the D-pad can be one (main.c dpad_*); in any other system the
	 * hotkey does nothing, or a slip would leave a game without its D-pad.
	 * PP_SYS_F_STICK_ON: they need it: on from the start where the device has no stick. */
	unsigned flags;
};
#define PP_SYS_F_PORTS 1u
#define PP_SYS_F_GPU_TOP 2u
#define PP_SYS_F_GAME_CARDS 4u
#define PP_SYS_F_BIOS_FOLDER 8u
#define PP_SYS_F_SLOW_START 16u
#define PP_SYS_F_NO_CHEEVOS 32u
#define PP_SYS_F_STICK 64u
#define PP_SYS_F_STICK_ON 128u

/* The systems each chip ships, in their order on screen, each name a row of the table in systems.c (PP_SYS_<key>;
 * its icon in art/icons/icons.py). Everything that depends on the set of systems follows the chip's list: the menu's
 * list (pp_systems), the icons compiled in (src/features/icons_data.h), the cores and GAMES folders packed
 * (scripts/make_frontend.py), the games README, the tests (scripts/systems_list.py reads these lines) and the folders
 * Files and the file transfer keep (folders.h pp_system_folders). Adding a system to a chip is one edit here, with its core build
 * and tests. Both lists name the same systems, Ports (PortMaster's games, ports.h) last; Nintendo 64, Dreamcast and PSP
 * use cores built for each chip (PaperPlane's libretro-* packages). A setting can still differ per chip (systems.c). */
#define PP_SYSTEMS_RK3326(X) X(GBA) X(GBC) X(GB) X(SGB) X(NES) X(SNES) X(N64) X(MD) X(SMS) X(GG) X(SG1000) \
	X(SEGACD) X(32X) X(DC) X(PS) X(PSP) X(PCE) X(ARCADE) X(NEOGEO) X(NGP) X(NGPC) X(WSC) X(WS) \
	X(SUPA) X(A2600) X(LYNX) X(PKM) X(PICO8) X(PORTS)
#define PP_SYSTEMS_H700(X) X(GBA) X(GBC) X(GB) X(SGB) X(NES) X(SNES) X(N64) X(MD) X(SMS) X(GG) X(SG1000) \
	X(SEGACD) X(32X) X(DC) X(PS) X(PSP) X(PCE) X(ARCADE) X(NEOGEO) X(NGP) X(NGPC) X(WSC) X(WS) \
	X(SUPA) X(A2600) X(LYNX) X(PKM) X(PICO8) X(PORTS)

/* One pp-menu for every chip: the binary has one list, so the chips' lists must be the same
 * (tests/test_h700_package.py TestOneMenu checks); a device's own selection would narrow it at run time. PP_CHIP_RK3326:
 * the list icons_data.h (art/icons/icons.py) picks the icons of, the same for every chip. */
#define PP_CHIP_SYSTEMS PP_SYSTEMS_RK3326
#define PP_CHIP_RK3326 1

extern const struct pp_system pp_systems[];
extern const int pp_system_count;
/* RetroArch settings this system's games get (lines of a .cfg file), or NULL: written into the launch's runtime
 * file (main.c write_runtime_cfg), read after retroarch.cfg and the protected settings and before
 * retroarch-append.cfg; a save from RetroArch's menu never keeps them (the trim drops what a later file sets).
 * systems.c. */
const char *pp_system_ra_settings(const struct pp_system *sys);

/* RetroArch's system folder for this system's games, or NULL: then Bios/<key>/ if that folder exists, else Bios/
 * (main.c write_runtime_cfg). systems.c. */
const char *pp_system_dir(const struct pp_system *sys);

/* 1 when RetroArch's save folder for this system's games is GAMES/Saves itself rather than Saves/<folder>/
 * (saves_layout.h): PSP, whose core keeps its memory stick there. systems.c. */
int pp_system_saves_at_root(const struct pp_system *sys);

/* A line of core_options this system's options file must always have, or NULL: added to a file written before it,
 * and put back when RetroArch has changed it (main.c core_options_file, saves_layout.h pp_options_keep). Dreamcast:
 * its memory cards per game in its save folder (systems.c PP_DC_CARDS). systems.c. */
const char *pp_system_kept_option(const struct pp_system *sys);

#define PP_MAX_SYSTEMS 32

#endif
