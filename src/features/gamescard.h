/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: a card with games in the second SD slot.
 *
 * A card with a Roms folder there is the games card. It is mounted at PP_GC_DIR and its Roms, Saves, States and
 * Screenshots (and Bios, when it has one) are bind-mounted over GAMES's own, so every path stays /mnt/games/... and a
 * save is always on its game's card. GAMES keeps everything of the device: settings, logs, accounts, updates.
 *
 * Either all of those folders are the games card's or none. The card is first mounted read-only, so one that is not
 * for us is never written to. The menu's exit unmounts the folders with GAMES's other mounts (port_mounts.h) and
 * PaperPlane's shutdown.sh the card.
 *
 * All of it on the worker's thread, but pp_gc_checking. */
#ifndef PP_GAMESCARD_H
#define PP_GAMESCARD_H

/* 1 when there is a card in the slot or the last start used one: then pp_gc_start has something to do. Without either
 * it costs one access() and one open() of a missing file. root: GAMES's mount point. */
int pp_gc_expected(const char *root);
/* Finds, checks and mounts the games card, after waiting a moment for one the last start used. 1 when it is in use.
 * One games_card line in the log and in PaperPlane's record. */
int pp_gc_start(const char *root);
/* Notes on GAMES which card this start used, for the next one. Writes only a change. */
void pp_gc_remember(const char *root);
int pp_gc_in_use(void);
/* The last card used is not the one in use now: its games are missing, not gone. */
int pp_gc_away(void);
/* Missing system folders may be made: on GAMES, or on a card whose folder is named Roms as ours is ("roms" is another
 * firmware's). */
int pp_gc_makes_folders(void);
/* Everything written to the games card on it (syncfs), after GAMES's own. */
void pp_gc_sync(void);
/* A repair of the card's file system is under way (any thread). */
int pp_gc_checking(void);
/* Where the card itself is mounted. */
const char *pp_gc_dir(void);

/* What a partition's first sector says. */
enum pp_gc_fs { GC_FS_OTHER = 0, GC_FS_FAT, GC_FS_EXFAT };
struct pp_gc_volume {
	enum pp_gc_fs fs;
	unsigned serial;
	int dirty; /* not unmounted cleanly */
	unsigned long long bytes;
};
void pp_gc_volume_read(const unsigned char sector[512], struct pp_gc_volume *v);

#endif
