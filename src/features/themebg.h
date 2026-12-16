/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: a theme's per-system backgrounds, the item "bg/systems" of its pack (themepack.h) and the pictures it
 * names. Pure: no I/O. Shared with the theme converter (tools/themec), which writes the item with tbg_encode; the menu
 * reads it with tbg_decode. A pack without the item has no per-system backgrounds.
 *
 * Each home entry (a system's folder name, or "_settings") names two pictures by number: the one its game lists use
 * (background.picture.<SYSTEM>, else background.system) and the one the home uses while it is selected
 * (home.background.picture.<ENTRY>, else home.background.system); 0 is none. Picture n is the pack's item "bg/<n>":
 * PPIMGZ1, opaque, the pack's screen size, background.dim baked in. Entries that name the same file share one picture.
 *
 * The item, little-endian:
 *   0    8                 "PPBGS1\0\0"
 *   8    4                 n, the number of entries, 1..TBG_MAX_ENTRIES
 *   12   4                 the number of pictures, 1..TBG_MAX_PICS
 *   16   4                 background.change: TBG_CHANGE_*
 *   20   4                 FNV-1a (32 bit) of every byte after this field
 *   24   n x TBG_ENTRY     an entry: its key (TBG_KEY bytes: 1..TBG_KEY-1 of A-Z a-z 0-9 _, then NULs), its game lists'
 *                          picture and its home picture (2 bytes each, 0..the number of pictures)
 * Refused whole: another magic, size or checksum, a count out of range, a key not as above or twice, a picture number
 * past the count, or no entry naming a picture. */
#ifndef PP_THEMEBG_H
#define PP_THEMEBG_H

#include <stddef.h>
#include <stdint.h>

#include "systems.h"

#define TBG_ITEM "bg/systems"
#define TBG_ITEM_PIC "bg/%d"           /* picture n, 1..TBG_MAX_PICS */
#define TBG_MAGIC "PPBGS1\0\0"
#define TBG_HEAD 24
#define TBG_KEY 16
#define TBG_ENTRY (TBG_KEY + 4)
#define TBG_MAX_ENTRIES (PP_MAX_SYSTEMS + 1) /* every system, and the Settings entry */
#define TBG_MAX_PICS 64
#define TBG_BYTES(n) (TBG_HEAD + (size_t)TBG_ENTRY * (size_t)(n))

/* The most per-system pictures the menu holds decoded at once (the selected entry's, its two neighbours', its game
 * lists' when that differs, the one fading out); the converter counts this many, and one screen-size buffer for a
 * fade a move interrupts, against a size's decoded limit, not every picture. */
#define TBG_HELD 5

/* background.change: the row and artwork homes cross-fade the background with a move, or cut. */
enum { TBG_CHANGE_FADE, TBG_CHANGE_CUT, TBG_CHANGE_COUNT };
extern const char *const tbg_words_change[TBG_CHANGE_COUNT];

struct tbg_entry {
	char key[TBG_KEY];
	uint16_t games, home; /* picture numbers, 0 none */
};
struct tbg {
	int n, npics, change;
	struct tbg_entry e[TBG_MAX_ENTRIES];
};

/* The item's bytes into out (at least TBG_BYTES(t->n)): their count, or -1 with why set (no room, or tbg_check refuses). */
long tbg_encode(const struct tbg *t, uint8_t *out, size_t len, char *why, size_t whylen);
/* The item read back: 0, or -1 with *t cleared and why set. */
int tbg_decode(struct tbg *t, const uint8_t *b, size_t len, char *why, size_t whylen);
/* 0 when the table is as the item's format says (above), else -1 with why set. */
int tbg_check(const struct tbg *t, char *why, size_t whylen);
/* The entry of key (a system's folder name or "_settings"), or NULL. */
const struct tbg_entry *tbg_find(const struct tbg *t, const char *key);

/* The menu's ring of decoded pictures: TBG_HELD slots, each free (pic 0), being read, or holding picture pic; used
 * counts up each time the slot is asked for; pinned slots (on show, or fading) are never let go. */
struct tbg_slot { int pic, ready, pinned; uint64_t used; };
/* The slot for picture pic: the one holding or reading it; else a free one; else the least recently used of those
 * that hold a picture and are not pinned; -1 when every slot is reading or pinned. Pure. */
int tbg_ring_slot(const struct tbg_slot *s, int n, int pic);

#endif
