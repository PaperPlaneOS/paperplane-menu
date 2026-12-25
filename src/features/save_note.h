/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the in-game saves a state goes with.
 *
 * A state holds the game's save memory too. Resumed after a newer in-game save came from another device or a computer,
 * the game would write its old save over that one. So a game's end notes its saves and the state (recent.h,
 * resume.h), and every way into a state asks pp_sn_newer first: a save that changed since makes the start fresh. The
 * state's file stays until the game's next exit writes a new one.
 *
 * A game's saves, by its file's name in its system's save folder: RetroArch's .srm, the file its core writes itself (Neo
 * Geo Pocket, Pokemon Mini, Atari Lynx, a Neo Geo memory card of its own), Dreamcast's cards, PSP's save folders by the
 * disc's id. Left out, as they change without the player saving or belong to many games: the .rtc clock, high scores and
 * NVRAM, PICO-8's cartdata, a memory card games share.
 *
 * A note's names are hashes, without the folder: it holds when a folder gets another name. */
#ifndef PP_SAVE_NOTE_H
#define PP_SAVE_NOTE_H

#include <stddef.h>
#include <stdint.h>

#include "psp_disc.h"
#include "systems.h"

#define PP_SN_MAX 48

struct pp_sn_item {
	uint64_t name;
	long long size, mtime; /* a PSP folder: its files' sum, and the newest */
	uint64_t hash;         /* of the content; 0: not read yet */
};

struct pp_save_note {
	int known; /* 1: a note; 0: none; -1: a damaged one */
	long long state_size, state_mtime;
	char disc[PP_PSP_DISC_LEN]; /* PSP: the game's disc id, "" when it could not be read */
	int n;
	struct pp_sn_item it[PP_SN_MAX];
};

/* The note of rom's saves now, beside its state file: right after the game's end, before anything else may write the
 * saves. before: the game's last note or NULL, whose hashes stand for what has not changed. What is left to read is
 * read up to a size that takes no time (it was written a moment ago, so it is in memory); returns 1 when more is left
 * for pp_sn_fill. No note when the state is not there or the saves are more than PP_SN_MAX. */
int pp_sn_take(struct pp_save_note *n, const char *root, const struct pp_system *sys, const char *rom, const char *state,
               const struct pp_save_note *before);
/* The hashes still missing, of saves that are still as noted. stop (asked between files): 1 ends it. Returns 1 when the
 * note changed. */
int pp_sn_fill(struct pp_save_note *n, const char *root, const struct pp_system *sys, const char *rom, int (*stop)(void));

/* NULL when the state may be resumed, or why the game's saves count more than it. With the noted state: "save_changed"
 * or "save_new" (a time alone is no change: the content decides). With another state or no note: "save_newer", by the
 * files' times. A save that is gone, empty or blank never counts: the state has the only copy left. */
const char *pp_sn_newer(const struct pp_save_note *n, const char *root, const struct pp_system *sys, const char *rom,
                        const char *state);

/* The time of rom's newest save in dir, one of its system's save folders, or -1: none there. */
long long pp_sn_newest(const char *dir, const struct pp_system *sys, const char *rom);

/* The note's key=value lines ("" for none): the length, or -1 when they do not fit. */
int pp_sn_format(const struct pp_save_note *n, char *out, size_t len);
/* One line into the note: 1 when the key is a note's. A bad value leaves no note. */
int pp_sn_parse(struct pp_save_note *n, const char *key, const char *value);

#endif
