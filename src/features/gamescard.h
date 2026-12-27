/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: a card with games in the second SD slot.
 *
 * The games card is mounted at PP_GC_DIR and its Roms, Saves, States and Screenshots (and Bios, when it has a BIOS file)
 * are bind-mounted over GAMES's own, so every path stays /mnt/games/... and a save is always on its game's card. GAMES
 * keeps everything of the device: settings, logs, accounts, updates.
 *
 * What is on a card decides whether it is used (gamescard.c content_of):
 * - a system's folder in Roms, whatever its name (folders.h), or an empty Roms and nothing that is not ours: used;
 * - no Roms, but three systems' folders at the top, as ArkOS has them: used, the top folder itself over Roms;
 * - empty: the user is asked (pp_gc_asks);
 * - anything else, or a volume another system starts from: not used and never written to.
 * A choice of the user's (pp_gc_use) comes before that. It is kept on GAMES by the volume's serial and size. A card with
 * no system's folder gets one for each when it is first used; any other card's are left as they are.
 *
 * Nothing may ever write a game's save to the other card:
 * - all of those folders are the games card's or none;
 * - under them, over GAMES's own, lies an empty folder that cannot be written to. While the card changes, a late write
 *   fails there; GAMES's own come back only at the end, with everything that writes stopped (main.c gc_*);
 * - a game keeps the folders it started with. When its card is pulled, its writes fail; the same card put back is
 *   mounted over them again.
 *
 * The card is first mounted read-only, so one that is not for us is never written to. The menu's exit unmounts the
 * folders with GAMES's other mounts (port_mounts.h) and PaperPlane's shutdown.sh the card.
 *
 * The functions that mount run on the worker's thread. */
#ifndef PP_GAMESCARD_H
#define PP_GAMESCARD_H

#include <stddef.h>

/* What the user is told (main.c). */
enum pp_gc_notice { GC_N_NONE, GC_N_REMOVED, GC_N_UNREADABLE, GC_N_READ_ONLY };
enum pp_gc_change {
	GC_C_NONE,
	GC_C_FILES, /* the same card, with other files perhaps */
	GC_C_CARD   /* another card's folders */
};
struct pp_gc_news {
	enum pp_gc_change change;
	enum pp_gc_notice notice;
};

/* ---- at the start ---- */

/* 1 when there is a card in the slot, the last start used one or this boot has mounted one: then pp_gc_start has
 * something to do. Otherwise it costs two access() and one open() of missing files. root: GAMES's mount point. */
int pp_gc_expected(const char *root);
/* Finds, checks and mounts the games card, after waiting a moment for one the last start used. 1 when it is in use.
 * One games_card line in the log and in PaperPlane's record. */
int pp_gc_start(const char *root, struct pp_gc_news *news);
/* Notes on GAMES which card was used last, for the next start. Writes only a change. */
void pp_gc_remember(const char *root);

/* ---- while running ---- */

/* The kernel's messages about the slot: a descriptor for poll, or -1. pp_gc_watch_read takes the ones waiting: 1 when
 * one was about the slot, or some were lost. pp_gc_uevent: one message (NUL-separated KEY=value strings). Pure. */
int pp_gc_watch_open(void);
int pp_gc_watch_read(int fd);
int pp_gc_uevent(const char *msg, size_t len);

/* Host tests: such a message. */
void pp_gc_fake_event(void);

/* The slot now against the card in use, from its device node alone; a card that has gone is no longer offered. For the
 * thread that asks for the changes, while none is under way. */
struct pp_gc_slot {
	int gone;     /* the card in use is no longer there */
	int fresh;    /* a card is there that has not been looked at since it was put in */
	int again;    /* the card in use was pulled in a game and put back: its folders want mounting afresh */
	int parked;   /* unmounted for a sleep */
	int refused;  /* in a game: the card there is not the one that was pulled */
};
void pp_gc_slot(struct pp_gc_slot *s);
/* The RK3326's second slot holds back a card put in while the boot card's signals are at 1.8 V, until the next
 * restart. */
int pp_gc_waiting(void);

/* What to do about it. Pure. */
enum pp_gc_do {
	GC_DO_NOTHING,
	GC_DO_SETTLE, /* pp_gc_settle, with everything that writes stopped */
	GC_DO_REJOIN, /* pp_gc_rejoin, under the running game */
	GC_DO_LATER   /* when Files or File transfer has ended */
};
enum pp_gc_do pp_gc_next(const struct pp_gc_slot *s, int in_game, int busy);

/* The card in the slot used from now on, or not, as the user says, with everything that writes stopped; kept for its next
 * time. The card has to be the one pp_gc_offered is about. When it cannot be used the choice stays what it was. */
void pp_gc_use(const char *root, int on, struct pp_gc_news *news);
/* Makes the folders what the slot says: a card that has gone let go, one that is there checked and mounted, else
 * GAMES's own. After pp_gc_park it waits a moment for the card. */
void pp_gc_settle(const char *root, struct pp_gc_news *news);
/* In a game: the card that was pulled is back, so mounted again over the same folders. 0, or -1: not that card. */
int pp_gc_rejoin(const char *root);
/* Before a sleep in the menu: the card unmounted, so that it can be taken out, changed and put back. 0, or -1: still
 * in use somewhere, and left as it is. */
int pp_gc_park(const char *root);
/* Everything written to the games card on it, after GAMES's own, and its "not unmounted" mark taken off (exFAT).
 * GC_N_READ_ONLY the first time the kernel is found to have made it read-only, which it does at damage. */
enum pp_gc_notice pp_gc_sync(const char *root);

/* ---- any thread ---- */

/* Which card the folders are: 0 GAMES's own, else a value of that games card's alone (its volume serial). For what is
 * kept about games on GAMES: Recent games, the resume marker, a scraper's job. */
typedef unsigned long long pp_gc_key;
pp_gc_key pp_gc_card(void);
#define PP_GC_KEY(serial) (1ULL << 32 | (serial))
/* The key as text for a file ("1234ABCD"), "" for 0; and back, 0 for anything else. */
#define PP_GC_KEY_LEN 9
const char *pp_gc_key_text(pp_gc_key key, char out[PP_GC_KEY_LEN]);
pp_gc_key pp_gc_key_parse(const char *text);

int pp_gc_in_use(void);
/* There is a card in the slot that is the games card or could be (pp_gc_use); and it is empty and wants the question. */
int pp_gc_offered(void);
int pp_gc_asks(void);
/* A repair of the card's file system is under way. */
int pp_gc_checking(void);
/* Where the card itself is mounted; and whether point is that, or one of the folders of games that it may be over. */
const char *pp_gc_dir(void);
/* The card in use, whole, or NULL. */
const char *pp_gc_root(void);
int pp_gc_is_mount_point(const char *games, const char *point);

/* What a partition's first sector (FAT, exFAT) or ext4 superblock says. */
enum pp_gc_fs { GC_FS_OTHER = 0, GC_FS_FAT, GC_FS_EXFAT, GC_FS_EXT4 };
struct pp_gc_volume {
	enum pp_gc_fs fs;
	unsigned serial; /* ext4: the first 32 bits of its UUID */
	int dirty; /* not unmounted cleanly */
	unsigned long long bytes;
	unsigned info; /* FAT32: the sector that holds its free space, else 0 */
};
void pp_gc_volume_read(const unsigned char sector[512], struct pp_gc_volume *v);
void pp_gc_ext4_read(const unsigned char super[1024], struct pp_gc_volume *v);

#endif
