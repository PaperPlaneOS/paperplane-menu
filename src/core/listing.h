/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: reading and sorting a folder. No display, no threads. */
#ifndef PP_LISTING_H
#define PP_LISTING_H

#include <stdatomic.h>
#include "pp.h"

#define PP_LIST_DIRS 16 /* folders in one list at most */
struct pp_item {
	uint32_t off;      /* the file's name, in pool */
	uint32_t is_dir:1;
	uint32_t src:4;    /* which of the folders listed together it is in (pp_list_dirs) */
	uint32_t set:1;    /* an arcade set (PP_EXT_SETS): its game's name is behind the file's in pool */
	uint32_t first:1;  /* before every other entry, folders too (PP_EXT_SPLORE) */
	uint32_t stem:25;  /* its bytes without the extension: what its pictures and saves are named after */
	uint32_t name;     /* the name to show, in pool, and its bytes: the scraped one (names.h), else the stem, or an arcade set's
	                      (PP_EXT_SETS) */
	uint32_t shown;
	uint32_t place;    /* an arcade set's place among all sets by name, from 1; else 0, and in a list with scraped names */
};

/* Media folders seen while listing a folder. They are never listed. boxart and video first, then .media and
 * .videos, which are only read when the first two have nothing for a game. MD_PORT_DIRS: a Ports listing
 * (PP_EXT_NO_DIRS) saw a port's own folder, which may hold the port's pictures (port_art.h). MD_LABELS: labels, the
 * cartridges' and discs' label scans, for a theme's Shelf (shelfv.h SHF_SOURCE_*). MD_SHOTS: screenshots, the games'
 * screenshots the scraper fetches (scraper.h). */
enum pp_media_dir { MD_BOXART = 1, MD_VIDEO = 2, MD_MEDIA = 4, MD_VIDEOS = 8, MD_PORT_DIRS = 16, MD_LABELS = 32, MD_SHOTS = 64 };
#define MD_ART_DIRS (MD_BOXART | MD_MEDIA | MD_PORT_DIRS)
#define MD_VIDEO_DIRS (MD_VIDEO | MD_VIDEOS)

struct pp_listing {
	struct pp_item *items;
	size_t count;
	char *pool;
	unsigned media_dirs; /* enum pp_media_dir bits, of all the folders */
	unsigned char src_media[PP_LIST_DIRS]; /* ... of each */
	unsigned gamelist;   /* a bit for each folder with a gamelist.xml (any case): ratings and synopses (ppinfo.h) */
};

/* Which media folder a folder name is (any case, as FAT ignores it), or 0. */
unsigned pp_media_dir_kind(const char *name);

/* A list of extensions, lower case, no dot, NULL at the end. Folders named boxart or video
 * (any case, and the other media folders above) are never visible: they hold the art and clips for the games beside them. A list
 * whose first item is PP_EXT_NO_DIRS shows no folder at all (Ports: the scripts only); no
 * extension has a '/'. */
#define PP_EXT_NO_DIRS "/"
/* In a list of extensions, after the others: the files are arcade sets (setnames.h), listed and sorted by their games'
 * names, without those the core doesn't know. */
#define PP_EXT_SETS "/sets"
int pp_exts_sets(const char *const *exts);
/* Likewise (PICO-8's): the file PP_SPLORE_FILE, which opens Splore (pico8.h), is the list's first entry. */
#define PP_EXT_SPLORE "/splore"
#define PP_SPLORE_FILE "Splore.p8"
int pp_name_visible(const char *name, int is_dir, const char *const *exts);
/* A libretro core's own name, any case: RetroArch can keep saves in a folder of that name beside the games. Such a
 * folder is in no list while it holds no game. */
int pp_core_folder(const char *name);
/* Reads path. progress may be NULL. pause_check, if set, runs between entries and may block.
 * Returns 0, or -1 with errno set and nothing kept. */
int pp_list_dir(const char *path, const char *const *exts, struct pp_listing *out,
                atomic_uint *progress, void (*pause_check)(void));
/* Several folders as one list. -1 when none of them can be read. */
int pp_list_dirs(const char *const *paths, int n, const char *const *exts, struct pp_listing *out,
                 atomic_uint *progress, void (*pause_check)(void));
/* Stops at the first thing worth showing (any arcade set: the start doesn't read setnames.h's file). 1 if there is one,
 * 0 if not, -1 with errno set if the folder cannot be opened. */
int pp_dir_has_visible(const char *path, const char *const *exts);
/* The Art Book Next carousel's game count: the files the game list would show in path
 * and, folder by folder, in every visible folder under it (pp_list_dir's rules; folders themselves
 * are not counted), added to *games; *folders gets one per folder read. depth: path's depth below the
 * system's folder (1 for a folder in it); folders deeper than PP_COUNT_DEPTH_MAX are left out. stop,
 * if set, runs between entries: when it says 1 the count ends at once. Returns 0 (counted), 1
 * (stopped: the sums are partial) or -1 with errno set (path cannot be opened). A folder below path
 * that cannot be opened adds nothing, as its list would show nothing. */
#define PP_COUNT_DEPTH_MAX 16
int pp_count_games(const char *path, const char *const *exts, int depth, int (*stop)(void),
                   unsigned *games, unsigned *folders);
void pp_listing_free(struct pp_listing *l);
/* Folders first, then by the name shown, then by the file's. Any thread. */
void pp_listing_sort(struct pp_listing *l);
/* An item's name without a scraped one, *len bytes in pool from the offset returned: its file's without the extension, or
 * its arcade set's. */
uint32_t pp_item_own_name(const char *pool, const struct pp_item *it, uint32_t *len);
/* Case-insensitive, numbers in order: "Game 2" before "Game 10". */
int pp_name_cmp(const char *a, const char *b);
/* Bytes of a file's name without its extension. */
size_t pp_name_shown(const char *name);

#endif
