/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the names the game lists show: a game's scraped name (its folder's gamelist.xml, by way of the
 * folder's info index, ppinfo.h) where it has one, else its file's without the extension, or an arcade set's
 * (setnames.h).
 *
 * The worker puts them into a listing right after reading it and before the UI sees it, so a list is sorted by what it
 * shows and never changes under the cursor. With a current index that is one read of its table. An index that is
 * missing or older than its gamelist (one from a computer, or an earlier version's) is made again first, in memory, and
 * written to the card only once the list is out. Without a gamelist a system's list costs nothing more, a folder in it
 * one stat. */
#ifndef PP_NAMES_H
#define PP_NAMES_H

#include <stddef.h>

#include "listing.h"
#include "ppinfo.h"
#include "systems.h"

struct pp_names_save; /* made indexes still to be written */

/* Worker thread only. The names of l, the listing of the n folders paths (pp_list_dirs), each sys's under games/Roms or
 * a folder in one. What had to be made, to be given to pp_names_save once l is out, or NULL. */
struct pp_names_save *pp_names_list(const char *games, const struct pp_system *sys, const char *const *paths, int n,
                                    struct pp_listing *l);
void pp_names_save(struct pp_names_save *w);

/* One of the folders listed: its index, or NULL, and where it is below its system's folder ("" for that folder). */
struct pp_names_src { const struct ppi_table *t; const char *sub; };
/* The names of l's games, src[] by the items' src; how many have one. One the menu's fonts cannot write does not count.
 * Games of one name (discs, regions, clones) are told apart by what their own names have after the title, "(Disc 1)",
 * or by the whole file name. Without a name for any of them, or without memory, l stays as it is. */
size_t pp_names_apply(struct pp_listing *l, const struct pp_names_src *src, int n);

#endif
