/* PaperPlane menu: what the menu can run. GPL-2.0-only, see LICENSE. */
#ifndef PP_SYSTEMS_H
#define PP_SYSTEMS_H

struct pp_system {
	const char *folder;  /* under Roms/ on GAMES */
	const char *title;
	const char *core;    /* file name in the core folder */
	const char *const *exts;
	/* Core options this system needs, or NULL. When set, the system gets its own options
	 * file, PaperPlane/core-options-<folder>.cfg, written with these lines the first time. */
	const char *core_options;
	/* PP_SYS_F_PORTS: not a RetroArch system but Ports (ports.h): core NULL, each entry a script bash runs.
	 * PP_SYS_F_GPU_TOP: the GPU at its top clock while one of its games runs (kernel_mainline.h pp_gpu_game_top). A row
	 * without either has 0. */
	unsigned flags;
};
#define PP_SYS_F_PORTS 1u
#define PP_SYS_F_GPU_TOP 2u

/* The systems each chip ships, in their order on screen, each name a row of the table in systems.c (PP_SYS_<folder>;
 * its icon in art/icons/icons.py). Everything that depends on the set of systems follows the chip's list: the menu's
 * list (pp_systems), the icons compiled in (src/features/icons_data.h), the cores and GAMES folders packed
 * (scripts/make_frontend.py), the games README, the tests (scripts/systems_list.py reads these lines) and the folders
 * Files and the file transfer keep (pp_system_folders). Adding a system to a chip is one edit here, with its core build
 * and tests. Both lists name the same systems, Ports (PortMaster's games, ports.h) last; Nintendo 64, Dreamcast and PSP
 * use cores built for each chip (PaperPlane's libretro-* packages). A setting can still differ per chip (systems.c). */
#define PP_SYSTEMS_RK3326(X) X(GBA) X(GBC) X(GB) X(SGB) X(NES) X(SNES) X(N64) X(MD) X(SMS) X(GG) X(SG1000) \
	X(SEGACD) X(32X) X(DC) X(PS) X(PSP) X(PCE) X(NGP) X(NGPC) X(WSC) X(PKM) X(PICO8) X(PORTS)
#define PP_SYSTEMS_H700(X) X(GBA) X(GBC) X(GB) X(SGB) X(NES) X(SNES) X(N64) X(MD) X(SMS) X(GG) X(SG1000) \
	X(SEGACD) X(32X) X(DC) X(PS) X(PSP) X(PCE) X(NGP) X(NGPC) X(WSC) X(PKM) X(PICO8) X(PORTS)

/* One pp-menu for every chip: the binary has one list, so the chips' lists must be the same
 * (tests/test_h700_package.py TestOneMenu checks); a device's own selection would narrow it at run time. PP_CHIP_RK3326:
 * the list icons_data.h (art/icons/icons.py) picks the icons of, the same for every chip. */
#define PP_CHIP_SYSTEMS PP_SYSTEMS_RK3326
#define PP_CHIP_RK3326 1

extern const struct pp_system pp_systems[];
extern const int pp_system_count;
/* This chip's system folders, NULL at the end: the folders the file rules keep (fileops.h
 * pp_fo_system_folders, set when Files opens: files_screen.c). */
extern const char *const pp_system_folders[];
/* RetroArch settings this system's games get (lines of a .cfg file), or NULL: written into the launch's runtime
 * file (main.c write_runtime_cfg), read after retroarch.cfg and the protected settings and before
 * retroarch-append.cfg; a save from RetroArch's menu never keeps them (the trim drops what a later file sets).
 * systems.c. */
const char *pp_system_ra_settings(const struct pp_system *sys);

/* RetroArch's system folder for this system's games, or NULL: then Bios/<folder>/ if that folder exists, else Bios/
 * (main.c write_runtime_cfg). systems.c. */
const char *pp_system_dir(const struct pp_system *sys);

#define PP_MAX_SYSTEMS 32

#endif
