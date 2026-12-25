/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: saves and states by system, and the BIOS files' folder.
 *
 * RetroArch keeps a game's in-game saves in GAMES/Saves/<system>/ and its states in GAMES/States/<system>/, <system>
 * being the system's own folder name (systems.h), whatever folder under Roms the game is in. While a folder with the
 * name from before is still there (names_rename.h) a game uses the one with its newer files, saves and states each for
 * themselves; with nothing of it in either, the old one as long as it is the only one. The menu names both in each launch's runtime file
 * (main.c write_runtime_cfg, pp_saves_dirs). PSP's saves stay in Saves itself, PPSSPP's memory stick root
 * (systems.h pp_system_saves_at_root). Screenshots go to GAMES/Screenshots, flat (retroarch.cfg). RetroArch's own menu
 * with no game keeps retroarch.cfg's Saves and States. Dreamcast's memory cards are per game (systems.c
 * PP_DC_CARDS, kept in its options file by pp_options_keep). */
#ifndef PP_SAVES_LAYOUT_H
#define PP_SAVES_LAYOUT_H

#include <stddef.h>

#include "systems.h"

/* A launch of one of sys's games: its folders for RetroArch's saves and states (absolute, under GAMES), made when
 * missing, as RetroArch ignores a folder that is not there; GAMES/Screenshots too. 0, or -1 when either is not a
 * folder (then neither is named, and retroarch.cfg's stand). sys NULL: only Screenshots, and -1. */
int pp_saves_dirs(const char *root, const struct pp_system *sys, const char *rom, char *saves, size_t slen, char *states,
                  size_t stlen);

/* The save folder alone, nothing made: what RetroArch has as savefile_directory. */
void pp_saves_path(const char *root, const struct pp_system *sys, const char *rom, char *out, size_t len);

/* RetroArch's system folder for sys's games: Bios, with every system's files; or Bios/<key> while it has files, where
 * 0.1.0 and MinUI look for them (names_rename.h moves 0.1.0's). sys NULL: Bios. */
void pp_bios_dir(const char *root, const struct pp_system *sys, char *out, size_t len);
/* root/Bios/<key> in out. 1 when it has files for sys's games. */
int pp_bios_own(const char *root, const struct pp_system *sys, char *out, size_t len);

/* The file's name in rom's path into *file, and the length of it without its extension: the name of its saves and
 * states. */
int pp_rom_stem(const char *rom, const char **file);

/* The exit save a quit of rom (a game of sys) writes, Recent games' auto state, named by rom's file name without
 * its extension, <name>: RetroArch's GAMES/States/<system>/<name>.state.auto (its savestate name with ".auto",
 * RetroArch's 0008-game-switcher.patch; retroarch.cfg keeps States flat per system), standalone PPSSPP's
 * GAMES/Saves/PSP/PPSSPP_STATE/<name>.auto.ppst (PaperPlane's ppsspp-standalone patch 0008; its memory stick is
 * GAMES/Saves, run-ppsspp.sh). Nothing is made. 0, or -1 when it does not fit. */
int pp_exit_state_path(const char *root, const struct pp_system *sys, const char *rom, int standalone, char *out,
                       size_t len);

/* An options file (RetroArch's key = "value" lines) with this line (systems.h pp_system_kept_option): when the file
 * has no line of that key, or one with another value, every line of that key goes and the line is added at the end
 * (a temporary file, flushed, renamed). 1 when the file changed, 0 when it already had the line, -1 on an error. */
int pp_options_keep(const char *path, const char *line);

#endif
