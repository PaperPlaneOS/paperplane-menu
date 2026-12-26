/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: Recent games' list, GAMES/PaperPlane/recent/recent.txt, and the
 * frame each game exited on beside it (RetroArch's 0008-game-switcher.patch writes the frame and the auto state at
 * the game's quit; main.c adds the game here after it).
 *
 * The file: key=value lines, "version=1" first; then one entry per game, newest first, each starting with its game=
 * line: game=<the game's path, as launched>, system=<its system's key, systems.h>, state=<the auto state's path>
 * or none (hardcore, a core without states: the game starts fresh), frame=<the frame file's name in this folder> or
 * none, emulator=standalone for a state standalone PPSSPP wrote (psp_sa.h; no line: RetroArch's), states=no for a game
 * whose core cannot save one, title=<the name the lists show> where that is not the file's (names.h, listing.h PP_EXT_SETS),
 * card=<the games card's key, gamescard.h> for a game on one (no line: the system card's), played_at=<the clock's
 * seconds at its exit>, and the note of the game's saves that goes with a state (save_note.h: state_file=, disc=,
 * save=). Written whole: a .tmp, synced, renamed.
 *
 * A path from before its folder was renamed is read as the one the file has now (folders.h pp_path_follow).
 *
 * A game is its path and its card: the same path on two cards is two games, each shown while its card's folders are the
 * ones in use. */
#ifndef PP_RECENT_H
#define PP_RECENT_H

#include <stddef.h>

#include "gamescard.h"
#include "save_note.h"

#define PP_RECENT_DIR  "PaperPlane/recent"
#define PP_RECENT_LIST "PaperPlane/recent/recent.txt"
#define PP_RECENT_MAX  20

struct pp_recent_entry {
	char rom[4096];
	char system[32];
	char state[4096]; /* "" for none */
	char frame[40];   /* "" for none */
	int standalone;   /* the state is standalone PPSSPP's (psp_sa.h): A resumes it there */
	char title[256];  /* "" for the file's name */
	pp_gc_key card;   /* the card it is on */
	int no_states;    /* its core cannot save states: leaving it always loses what is not saved in the game */
	long long played_at;
	struct pp_save_note note; /* the game's saves at that exit; none without a state */
};

struct pp_recent {
	int n;
	struct pp_recent_entry e[PP_RECENT_MAX];
};

/* The whole file. Returns its length, or -1 if it does not fit. */
int pp_recent_format(const struct pp_recent *l, char *out, size_t len);
/* 0, or -1 (an empty list) when the version is not 1 or the text is damaged. An entry with a key missing or a bad
 * value is left out; unknown keys are ignored; after PP_RECENT_MAX entries the rest are left out. */
int pp_recent_parse(struct pp_recent *l, const char *text, size_t len);
/* The game at the front: an older entry of the same game goes; at most PP_RECENT_MAX entries, the oldest pushed out
 * (copied to *out when out is not NULL). Returns 1 when one was pushed out. */
int pp_recent_add(struct pp_recent *l, const struct pp_recent_entry *e, struct pp_recent_entry *out);
/* Entry i out of the list. 0, or -1 when there is none. */
int pp_recent_remove(struct pp_recent *l, int i);
/* The entry of that game, or -1. */
int pp_recent_find(const struct pp_recent *l, const char *rom, pp_gc_key card);
/* The frame file's name for a game: the FNV-1a hash of its path, on from its games card's key, in hex, ".screen". */
void pp_recent_frame_name(const char *rom, pp_gc_key card, char *out, size_t len);

/* The file under GAMES (root: its mount point). pp_recent_load: a missing file is an empty list (0); -1 when it cannot
 * be read or is damaged (the list then empty). pp_recent_save: .tmp, fsync'd, renamed, the folder fsync'd; 0 or -1.
 * Both hold one lock, so a save from another thread never interleaves with them. */
int pp_recent_load(const char *root, struct pp_recent *l);
int pp_recent_save(const char *root, const struct pp_recent *l);
/* A game's exit: added at the front and saved; the frame of an entry pushed out is removed (the state stays: the
 * user's). 0 or -1. */
int pp_recent_played(const char *root, const struct pp_recent_entry *e);
/* The notes' missing hashes (save_note.h pp_sn_fill) of the games on this card. The saves are read outside the lock; an
 * entry that has changed meanwhile keeps its own note. */
void pp_recent_fill_notes(const char *root, pp_gc_key card, int (*stop)(void));
/* X on Recent games: the game's entry out of the list on the card, and its frame removed (the state stays). 0 or -1. */
int pp_recent_forget(const char *root, const char *rom, pp_gc_key card);

#endif
