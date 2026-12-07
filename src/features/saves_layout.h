/* PaperPlane menu: saves and states by system. GPL-2.0-only, see LICENSE.
 *
 * RetroArch keeps a game's in-game saves in GAMES/Saves/<system>/ and its states in GAMES/States/<system>/, <system>
 * being the folder the game's system has under Roms/ (systems.h). The menu names both in each launch's runtime file
 * (main.c write_runtime_cfg, pp_saves_dirs). PSP's saves stay in Saves itself, PPSSPP's memory stick root
 * (systems.h pp_system_saves_at_root). Screenshots go to GAMES/Screenshots, flat (retroarch.cfg). RetroArch's own menu
 * with no game keeps retroarch.cfg's Saves and States. Dreamcast's memory cards are per game in Saves/DC, each new
 * one a copy of the shared card the core used before (pp_cards_seed; systems.c PP_DC_CARDS).
 *
 * The earlier layout kept every save and state at the top of Saves/ and States/. pp_saves_layout_move moves those
 * files into the system folders once per card, at the menu's start, before anything can launch a game:
 *   - a file's game is the longest name, ending where the file name has a '.', that a game under Roms/<system>/ has
 *     (its file name without the extension, any case, subfolders included, as the game list shows them), followed only
 *     by short extension-like parts: "Game.srm", "Game.state3", "Game.state.auto.png", "Game.A1.bin";
 *   - one system: the file is renamed into that system's folder;
 *   - several systems: the file is copied into each (a hidden temporary file, flushed, then renamed) and stays where
 *     it is;
 *   - no system (no such game on the card, or Ports): the file stays where it is;
 *   - a file already in the system's folder under that name is never replaced: the file at the top then stays too;
 *   - Saves/ files of a system whose saves are at Saves' root (PSP) stay; folders at the top (Saves/PSP, Saves/PORTS,
 *     system folders) are never touched; nothing is deleted.
 * Then the game switcher's list (recent.h) names each state at its new place (an entry whose state was at the top of
 * States/ and is now in States/<its system>/), the card is synced, and GAMES/PaperPlane/saves-layout.txt is written.
 * With that file there, nothing runs. A run cut short (a power cut) leaves no file; the next start goes on from where
 * it was, and every step can run again: a file that has moved is not at the top any more, a copy already made is not
 * made again, a temporary file is written again from its start. */
#ifndef PP_SAVES_LAYOUT_H
#define PP_SAVES_LAYOUT_H

#include <stddef.h>

#include "systems.h"

#define PP_SAVES_LAYOUT_DONE "PaperPlane/saves-layout.txt"

struct pp_saves_layout_result {
	int ran;      /* 0: the file said it was done */
	int moved;    /* files renamed into a system's folder */
	int copied;   /* copies made (a file of several systems: one per system) */
	int kept;     /* files left at the top: no system, PSP's saves, or the system's folder had that name */
	int failed;   /* files a step failed for (left where they were) */
	int recent;   /* the game switcher's entries now naming the new place */
};

/* The move (above), under GAMES (root), with the chip's systems. 0, or -1 when it did not finish (no file written: the
 * next start runs it again). */
int pp_saves_layout_move(const char *root, const struct pp_system *systems, int n_systems,
                         struct pp_saves_layout_result *r);

/* A launch of one of sys's games: its folders for RetroArch's saves and states (absolute, under GAMES), made when
 * missing, as RetroArch ignores a folder that is not there; GAMES/Screenshots too. 0, or -1 when either is not a
 * folder (then neither is named, and retroarch.cfg's stand). sys NULL: only Screenshots, and -1. */
int pp_saves_dirs(const char *root, const struct pp_system *sys, char *saves, size_t slen, char *states, size_t stlen);

/* An options file (RetroArch's key = "value" lines) with this line (systems.h pp_system_kept_option): when the file
 * has no line of that key, or one with another value, every line of that key goes and the line is added at the end
 * (a temporary file, flushed, renamed). 1 when the file changed, 0 when it already had the line, -1 on an error. */
int pp_options_keep(const char *path, const char *line);

/* Dreamcast's memory cards per game (systems.c PP_DC_CARDS): before a launch of rom, each card of the game's that is
 * not in saves yet, <content>.<port>.bin (content: rom's file name without its extension; ports A1 to D1), becomes
 * a copy of the shared card of that port, <system>/dc/vmu_save_<port>.bin, from the first of the system folders
 * (NULL at the end) that has one (a temporary file, flushed, renamed). A card already there is never replaced; the
 * shared cards are only read. Without a shared card the core makes a new, empty card itself. Returns the cards
 * copied. */
int pp_cards_seed(const char *saves, const char *const *systems, const char *rom);

#ifdef PP_SAVES_TEST_HOOKS
/* Tests: the move stops (as at a power cut: it returns -1 at once) before its step number pp_saves_stop_at (0 the
 * first), counting every rename, every copy's temporary file and its rename, the list's save and the done file. -1:
 * never. pp_saves_steps: the steps the last run took. */
extern int pp_saves_stop_at, pp_saves_steps;
#endif

#endif
