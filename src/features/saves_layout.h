/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: saves and states by system, and the BIOS files' folder.
 *
 * RetroArch keeps a game's in-game saves in GAMES/Saves/<system>/, one for all of a system's cores, and its states in
 * GAMES/States/<system>/<core>/, as no core loads another's: <system> is the system's own folder name (systems.h),
 * whatever folder under Roms the game is in, <core> the core's name (emulators.h pp_core_name).
 * A state loose in GAMES/States/<system>/ is of the core the system had before the cores had folders (pp_loose_core).
 * names_rename.h moves it, but a device on a version from before may send more at any time (Syncthing), so it counts for
 * good. While a game has files in two places, a folder with the name from before (names_rename.h) being one too, it uses
 * the one with its newer files, saves and states each for themselves.
 * The menu names both folders in each launch's runtime file
 * (main.c write_runtime_cfg, pp_saves_dirs). PSP's saves stay in Saves itself, PPSSPP's memory stick root
 * (systems.h pp_system_saves_at_root). Screenshots go to GAMES/Screenshots, flat (retroarch.cfg). RetroArch's own menu
 * with no game keeps retroarch.cfg's Saves and States.
 * Dreamcast's memory cards are per game (systems.c PP_DC_CARDS, kept in its options file by pp_options_keep). */
#ifndef PP_SAVES_LAYOUT_H
#define PP_SAVES_LAYOUT_H

#include <stddef.h>

#include "emulators.h"
#include "systems.h"

/* A launch of one of sys's games in emu: its folders for RetroArch's saves and states (absolute, under GAMES), made when
 * missing, as RetroArch ignores a folder that is not there; GAMES/Screenshots too. 0, or -1 when either is not a
 * folder (then neither is named, and retroarch.cfg's stand). sys NULL: only Screenshots, and -1. states NULL: not
 * looked for. */
int pp_saves_dirs(const char *root, const struct pp_system *sys, const struct pp_emulator *emu, const char *rom, char *saves,
                  size_t slen, char *states, size_t stlen);

/* The save folder alone, nothing made: what RetroArch has as savefile_directory. */
void pp_saves_path(const char *root, const struct pp_system *sys, const char *rom, char *out, size_t len);

/* 1 when rom has a save (an empty file too), or a state of any of sys's cores, in either folder. */
int pp_saves_there(const char *root, const struct pp_system *sys, const char *rom);
int pp_states_there(const char *root, const struct pp_system *sys, const char *rom);

/* RetroArch's system folder for sys's games: Bios, with every system's files; or while it has files, the system's own
 * (systems.h pp_system_bios_folder) or Bios/<key>, where 0.1.0 and MinUI look for them (names_rename.h moves 0.1.0's).
 * sys NULL: Bios. */
void pp_bios_dir(const char *root, const struct pp_system *sys, char *out, size_t len);
/* That folder in out. 1 when it has files for sys's games. */
int pp_bios_own(const char *root, const struct pp_system *sys, char *out, size_t len);

/* The file's name in rom's path into *file, and the length of it without its extension: the name of its saves and
 * states. */
int pp_rom_stem(const char *rom, const char **file);

/* The exit save a quit of rom (a game of sys, in emu) writes, Recent games' auto state, named by rom's file name without
 * its extension, <name>: RetroArch's <name>.state.auto in the game's states' folder (its savestate name with ".auto",
 * RetroArch's 0008-game-switcher.patch), standalone PPSSPP's
 * GAMES/Saves/PSP/PPSSPP_STATE/<name>.auto.ppst (PaperPlane's ppsspp-standalone patch 0008; its memory stick is
 * GAMES/Saves, run-ppsspp.sh). Nothing is made. 0, or -1 when it does not fit. */
int pp_exit_state_path(const char *root, const struct pp_system *sys, const struct pp_emulator *emu, const char *rom, char *out,
                       size_t len);

/* An exit save noted at path, by emu: the newer one where the same state is in another of the places above, or the one
 * there is. 1 when path changed. */
int pp_state_follow(const char *root, const struct pp_system *sys, const struct pp_emulator *emu, char *path, size_t len);

/* The length of the game's name in a state's file name, or its picture's or another file's that goes with it:
 * "Game.state", "Game.state1.png", "Game.state.auto"; 0 for any other. */
size_t pp_state_stem(const char *name);

/* A state to another place: renamed, or, as from PP_RESUME_STATE to the States of a games card, which is another disk, copied with its
 * time, synced and then removed. 0, or -1 with errno and the state where it was. */
int pp_state_move(const char *from, const char *to);

/* A state that did not load, set aside from the game's next exit save: as <exit_state>.bak, no name of a slot's, the
 * newest one a game. 0, 1 when a newer one is there already, or -1 on an error; the state is then where it was. */
#define PP_STATE_KEPT ".bak"
int pp_state_keep(const char *state, const char *exit_state);

/* An options file (RetroArch's key = "value" lines) with this line (systems.h pp_system_kept_option): when the file
 * has no line of that key, or one with another value, every line of that key goes and the line is added at the end
 * (a temporary file, flushed, renamed). 1 when the file changed, 0 when it already had the line, -1 on an error. */
int pp_options_keep(const char *path, const char *line);

#endif
