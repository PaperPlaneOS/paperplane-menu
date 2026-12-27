/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: what the menu can run.
 *
 * Extensions are a subset of each core's own valid_extensions (the pinned
 * source in third_party/pins.json), plus zip for cartridges, which RetroArch unpacks.
 * CD systems leave out .bin: a .cue names its .bin tracks, and listing both would show
 * every game twice. */
#include <stddef.h>
#include "listing.h"
#include "pp.h"
#include "systems.h"

static const char *const ex_gba[]  = { "gba", "bin", "agb", "zip", NULL };
static const char *const ex_gb[]   = { "gb", "gbc", "dmg", "zip", NULL };
static const char *const ex_sgb[]  = { "gb", "gbc", "sgb", "zip", NULL };
static const char *const ex_nes[]  = { "nes", "fds", "unf", "unif", "zip", NULL };
static const char *const ex_snes[] = { "sfc", "smc", "swc", "fig", "bs", "st", "zip", NULL };
static const char *const ex_md[]   = { "md", "gen", "smd", "bin", "68k", "sgd", "zip", NULL };
static const char *const ex_sms[]  = { "sms", "zip", NULL };
static const char *const ex_gg[]   = { "gg", "zip", NULL };
static const char *const ex_sg[]   = { "sg", "sc", "zip", NULL };
static const char *const ex_scd[]  = { "cue", "chd", "iso", "m3u", NULL };
static const char *const ex_32x[]  = { "32x", "zip", NULL };
static const char *const ex_ps[]   = { "cue", "chd", "pbp", "m3u", "img", "mdf", "toc", "cbn", "iso", "exe", NULL };
static const char *const ex_pce[]  = { "pce", "cue", "ccd", "chd", "toc", "m3u", "zip", NULL };
static const char *const ex_arcade[] = { "zip", "7z", PP_EXT_SETS, NULL };
static const char *const ex_ngp[]  = { "ngp", "zip", NULL };
static const char *const ex_ngpc[] = { "ngc", "ngpc", "npc", "ngp", "zip", NULL };
static const char *const ex_wsc[]  = { "wsc", "ws", "pc2", "zip", NULL };
static const char *const ex_ws[]   = { "ws", "zip", NULL };
static const char *const ex_supa[] = { "sv", "bin", "zip", NULL };
static const char *const ex_a2600[] = { "a26", "bin", "zip", NULL };
static const char *const ex_lynx[] = { "lnx", "zip", NULL };
static const char *const ex_pkm[]  = { "min", "zip", NULL };
static const char *const ex_p8[]   = { "p8", "png", PP_EXT_SPLORE, NULL };

/* mGBA's option names and values: its src/platform/libretro/libretro_core_options.h. */
static const char sgb_options[] =
	"mgba_gb_model = \"Super Game Boy\"\n"
	"mgba_sgb_borders = \"ON\"\n";

/* Every row ends with its flags (systems.h; 0 but for Ports). */
#define PP_SYS_NO_FLAGS , 0
/* The one table of every system: a row each, PP_SYS_<key>. A chip's list (systems.h) picks its rows, in
 * its order on screen. A row that is not in every chip's list keeps its extensions and options in the
 * row itself, so a chip without it has nothing of it. */
#define PP_SYS_GBA    { "GBA",    "gba",             "Game Boy Advance",            "gpsp_libretro.so",               ex_gba,  NULL PP_SYS_NO_FLAGS }
#define PP_SYS_GBC    { "GBC",    "gbc",             "Game Boy Color",              "gambatte_libretro.so",           ex_gb,   NULL PP_SYS_NO_FLAGS }
#define PP_SYS_GB     { "GB",     "gb",              "Game Boy",                    "gambatte_libretro.so",           ex_gb,   NULL PP_SYS_NO_FLAGS }
#define PP_SYS_SGB    { "SGB",    "sgb",             "Super Game Boy",              "mgba_libretro.so",               ex_sgb,  sgb_options PP_SYS_NO_FLAGS }
#define PP_SYS_NES    { "NES",    "nes",             "Nintendo (NES)",              "fceumm_libretro.so",             ex_nes,  NULL PP_SYS_NO_FLAGS }
#define PP_SYS_SNES   { "SNES",   "snes",            "Super Nintendo",              "snes9x_libretro.so",             ex_snes, NULL PP_SYS_NO_FLAGS }
#define PP_SYS_MD     { "MD",     "megadrive",       "Mega Drive",                  "picodrive_libretro.so",          ex_md,   NULL PP_SYS_NO_FLAGS }
#define PP_SYS_SMS    { "SMS",    "mastersystem",    "Master System",               "picodrive_libretro.so",          ex_sms,  NULL PP_SYS_NO_FLAGS }
#define PP_SYS_GG     { "GG",     "gamegear",        "Game Gear",                   "picodrive_libretro.so",          ex_gg,   NULL PP_SYS_NO_FLAGS }
#define PP_SYS_SG1000 { "SG1000", "sg-1000",         "SG-1000",                     "picodrive_libretro.so",          ex_sg,   NULL PP_SYS_NO_FLAGS }
#define PP_SYS_SEGACD { "SEGACD", "segacd",          "Mega-CD / Sega CD",           "picodrive_libretro.so",          ex_scd,  NULL PP_SYS_NO_FLAGS }
#define PP_SYS_32X    { "32X",    "sega32x",         "32X",                         "picodrive_libretro.so",          ex_32x,  NULL PP_SYS_NO_FLAGS }
#define PP_SYS_PS     { "PS",     "psx",             "PS1",                         "pcsx_rearmed_libretro.so",       ex_ps,   NULL, PP_SYS_F_STICK }
#define PP_SYS_PCE    { "PCE",    "pcengine",        "PC Engine",                   "mednafen_pce_fast_libretro.so",  ex_pce,  NULL PP_SYS_NO_FLAGS }
/* Arcade and Neo Geo: one core, which takes each game's zip whole. RetroAchievements' Hardcore mode is refused while the
 * core may load patched sets, its default (the option: src/burner/libretro/retro_common.cpp at the pin). */
#define PP_FBNEO_OPTIONS "fbneo-allow-patched-romsets = \"disabled\"\n"
#define PP_SYS_ARCADE { "ARCADE", "arcade",          "Arcade",                      "fbneo_libretro.so",              ex_arcade, PP_FBNEO_OPTIONS, PP_SYS_F_SLOW_START }
#define PP_SYS_NEOGEO { "NEOGEO", "neogeo",          "Neo Geo",                     "fbneo_libretro.so",              ex_arcade, PP_FBNEO_OPTIONS, PP_SYS_F_SLOW_START }
#define PP_SYS_NGP    { "NGP",    "ngp",             "Neo Geo Pocket",              "race_libretro.so",               ex_ngp,  NULL PP_SYS_NO_FLAGS }
#define PP_SYS_NGPC   { "NGPC",   "ngpc",            "Neo Geo Color",               "race_libretro.so",               ex_ngpc, NULL PP_SYS_NO_FLAGS }
#define PP_SYS_WSC    { "WSC",    "wonderswancolor", "WSC",                         "mednafen_wswan_libretro.so",     ex_wsc,  NULL PP_SYS_NO_FLAGS }
/* WonderSwan and Watara Supervision: short names, as WSC's, so that each fits a grid label whole at every text size
 * (grid.c pp_grid_layout_check: 9 columns at the larger steps; "WonderSwan" and "Supervision" are 10 and 11). */
#define PP_SYS_WS     { "WS",     "wonderswan",      "WS",                          "mednafen_wswan_libretro.so",     ex_ws,   NULL PP_SYS_NO_FLAGS }
#define PP_SYS_SUPA   { "SUPA",   "supervision",     "Watara SV",                   "potator_libretro.so",            ex_supa, NULL PP_SYS_NO_FLAGS }
#define PP_SYS_A2600  { "A2600",  "atari2600",       "Atari 2600",                  "stella_libretro.so",             ex_a2600, NULL PP_SYS_NO_FLAGS }
#define PP_SYS_LYNX   { "LYNX",   "atarilynx",       "Atari Lynx",                  "handy_libretro.so",              ex_lynx, NULL PP_SYS_NO_FLAGS }
#define PP_SYS_PKM    { "PKM",    "pokemini",        "Pok\xc3\xa9mon Mini",         "pokemini_libretro.so",           ex_pkm,  NULL PP_SYS_NO_FLAGS }
#define PP_SYS_PICO8  { "PICO8",  "pico8",           "PICO-8 (fake-08)",            "fake08_libretro.so",             ex_p8,   NULL, PP_SYS_F_NO_CHEEVOS }
/* Ports (ports.h): no core; each entry is a script at the top of Roms/ports, run by bash (main.c run_game), never a
 * folder (PortMaster's and the ports' own: listing.h PP_EXT_NO_DIRS). */
#define PP_SYS_PORTS  { "PORTS",  "ports",           "Ports",                       NULL, \
	(const char *const[]){ PP_EXT_NO_DIRS, "sh", NULL }, NULL, PP_SYS_F_PORTS | PP_SYS_F_STICK }
/* Nintendo 64 and Dreamcast, with settings tested on the H700, written once into the system's own
 * options file, so a change made in RetroArch is kept. Names and values: ParaLLEl N64's
 * libretro/libretro_core_options.h (CORE_NAME "parallel-n64") and Flycast VL's
 * core/libretro/libretro_core_options.h (CORE_OPTION_NAME "reicast"), at their pins. N64's screen size
 * is 640x480 on both chips (tested on the H700 and on the R36S). */
#define PP_N64_SCREENSIZE "640x480"
#define PP_SYS_N64    { "N64",    "n64",             "Nintendo 64",                 "parallel_n64_libretro.so", \
	(const char *const[]){ "z64", "n64", "v64", "zip", NULL }, \
	"parallel-n64-gfxplugin = \"gln64\"\n" \
	"parallel-n64-screensize = \"" PP_N64_SCREENSIZE "\"\n" \
	"parallel-n64-gfxplugin-accuracy = \"veryhigh\"\n" \
	"parallel-n64-pak1 = \"memory\"\n", PP_SYS_F_SLOW_START | PP_SYS_F_STICK | PP_SYS_F_STICK_ON }
/* Dreamcast's language: English, on every chip. With the core's "Default" a fresh flash, or the HLE BIOS's,
 * keeps language 0, Japanese (core/hw/holly/sb_mem.cpp FixUpFlash at the pin writes the option's language only
 * when one is chosen). Written with the other lines the first time the system's options file is made: a card
 * that already has one keeps what it says. */
#define PP_DC_LANGUAGE "reicast_language = \"English\"\n"
/* Dreamcast's memory cards: one set per game, <game>.A1.bin ... D1.bin in its save folder, the content's
 * name being the launched file's without its extension (an .m3u's for a playlist), in place of the shared
 * <system folder>/dc/vmu_save_A1.bin ... (Flycast VL's reicast_per_content_vmus, core/stdclass.cpp
 * get_writable_vmu_path at the pin). A new card starts formatted and empty (the core's own). A line every options
 * file keeps (pp_system_kept_option): a file from before gets it, and a change made in RetroArch is put back at the
 * next launch. */
#define PP_DC_CARDS "reicast_per_content_vmus = \"All VMUs\"\n"
#define PP_SYS_DC     { "DC",     "dreamcast",       "Dreamcast",                   "flycastvl_libretro.so", \
	(const char *const[]){ "chd", "cdi", "gdi", "cue", "m3u", NULL }, \
	"reicast_synchronous_rendering = \"disabled\"\n" \
	"reicast_enable_dsp = \"disabled\"\n" \
	"reicast_anisotropic_filtering = \"off\"\n" \
	"reicast_cable_type = \"TV (Composite)\"\n" \
	PP_DC_LANGUAGE \
	PP_DC_CARDS, PP_SYS_F_GAME_CARDS | PP_SYS_F_SLOW_START | PP_SYS_F_STICK }

/* PSP, on every chip: PPSSPP with its emulated resolution (1x), its JIT and fast memory (its defaults, written so the
 * file says them), and speed settings: frames skipped only when the game falls behind (auto frameskip, which a
 * frameskip of 1 turns on, counted in frames), buffer effects drawn (PPSSPP's default: many games need them, and with
 * them skipped PPSSPP turns auto frameskip off) at a lower resolution, no GPU read-backs, no texture scaling,
 * deposterizing or anisotropic filtering, PPSSPP's automatic texture filtering, and no frame shown twice.
 * Skip buffer effects stays one of the core's options in RetroArch's menu, for the system or a single game.
 * Names and values: PPSSPP's libretro/libretro_core_options.h at the pin. Written once, as for Nintendo 64: a file
 * from an older core keeps its lines, and the core ignores the options it no longer has. The GPU at its top clock
 * while a game runs (PP_SYS_F_GPU_TOP). */
#define PP_SYS_PSP    { "PSP",    "psp",             "PSP",                         "ppsspp_libretro.so", \
	(const char *const[]){ "iso", "cso", "chd", "pbp", NULL }, \
	"ppsspp_internal_resolution = \"480x272\"\n" \
	"ppsspp_cpu_core = \"JIT\"\n" \
	"ppsspp_fast_memory = \"enabled\"\n" \
	"ppsspp_auto_frameskip = \"enabled\"\n" \
	"ppsspp_frameskip = \"1\"\n" \
	"ppsspp_frameskiptype = \"Number of frames\"\n" \
	"ppsspp_skip_buffer_effects = \"disabled\"\n" \
	"ppsspp_lower_resolution_for_effects = \"Aggressive\"\n" \
	"ppsspp_skip_gpu_readbacks = \"enabled\"\n" \
	"ppsspp_texture_scaling_level = \"disabled\"\n" \
	"ppsspp_texture_deposterize = \"disabled\"\n" \
	"ppsspp_texture_anisotropic_filtering = \"disabled\"\n" \
	"ppsspp_texture_filtering = \"Auto\"\n" \
	"ppsspp_frame_duplication = \"disabled\"\n", PP_SYS_F_GPU_TOP | PP_SYS_F_SLOW_START | PP_SYS_F_STICK }

/* This chip's systems, in its order on screen. A folder with nothing to show is left off the list. */
#define PP_SYS_ROW(name) PP_SYS_##name,
const struct pp_system pp_systems[] = {
	PP_CHIP_SYSTEMS(PP_SYS_ROW)
};
const int pp_system_count = (int)(sizeof pp_systems / sizeof pp_systems[0]);

#include <string.h>
atomic_int pp_pico8_installed;
const char *pp_system_title(const struct pp_system *sys)
{
	return atomic_load(&pp_pico8_installed) && !strcmp(sys->key, "PICO8") ? "PICO-8" : sys->title;
}

/* RetroArch settings of one system's games (systems.h). Dreamcast, on every chip: the threaded ALSA driver, as
 * knulli has it (Flycast VL's emulation thread hands its sound to RetroArch, and with "alsa" it waits in the
 * blocking ALSA write; alsathread's own thread writes instead), with 0004-alsathread-recover.patch in every chip's
 * RetroArch. Its sleep and wake: tests/run_h700_ra_alsa_sleep.sh, thread-* cases (the H700's model).
 * audio_latency stays retroarch.cfg's.
 * PSP, on every chip: a sound buffer of 128 ms in place of retroarch.cfg's 64 (3072 frames, 70 ms).
 * PPSSPP hands over a whole game frame's sound at a time, 33 ms for a game drawn at 30 frames a second, and with a
 * GL context it mixes on its own thread, so one heavy frame plus a wait for the display can run a buffer
 * of 46 ms dry (choppy sound in heavy 3D games). The sound lags the picture by up to 128 ms. */
const char *pp_system_ra_settings(const struct pp_system *sys)
{
	if (!strcmp(sys->key, "DC")) return "audio_driver = \"alsathread\"\n";
	if (!strcmp(sys->key, "PSP")) return "audio_latency = \"128\"\n";
	return NULL;
}

/* RetroArch's system folder for one system's games (systems.h), or NULL for the BIOS folder. PSP: the image's PPSSPP
 * files (/frontend/paperplane/system/PPSSPP: PaperPlane's libretro-ppsspp ppsspp-system.tar, packed by
 * scripts/make_frontend.py), which PPSSPP reads from the system folder's PPSSPP/ (libretro/libretro.cpp at the pin);
 * it needs no BIOS and writes nothing there. */
const char *pp_system_dir(const struct pp_system *sys)
{
	if (!strcmp(sys->key, "PSP")) return pp_env("PP_SYSTEM_FILES", "/frontend/paperplane/system");
	return NULL;
}

/* PSP's saves (systems.h): PPSSPP's memory stick is the save folder RetroArch gives the core (libretro/libretro.cpp at
 * the pin), and standalone PPSSPP's --memstick is GAMES/Saves too (run-ppsspp.sh), so both keep PSP/SAVEDATA,
 * PSP/PPSSPP_STATE and PSP/SYSTEM in GAMES/Saves/PSP. A save folder of Saves/PSP would make that Saves/PSP/PSP. */
int pp_system_saves_at_root(const struct pp_system *sys)
{
	return !strcmp(sys->key, "PSP");
}

/* A line this system's options file keeps (systems.h): Dreamcast's cards per game. */
const char *pp_system_kept_option(const struct pp_system *sys)
{
	return (sys->flags & PP_SYS_F_GAME_CARDS) ? PP_DC_CARDS : NULL;
}
