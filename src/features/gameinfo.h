/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the selected game's rating, year and synopsis for List + preview, from its system's info index (ppinfo.h).
 *
 * The UI thread names the system on show and the selected game at every pass (pp_gi_want). The index's table (its
 * head, records and paths: a few KB a hundred games) is read whole on a thread of this module's own when a system's
 * list is first shown, and kept for one folder at a time; the game is then found in memory on the UI thread, so its
 * rating is known with the key. Its synopsis alone is read on the thread (one pread), the latest game's only. The
 * index is as a rule current: the worker made it again, where it had to, for the list's names (names.h). Else (the
 * gamelist changed since) it is made here from the folder's gamelist.xml first, on a second thread at nice 19 and the
 * idle I/O class. Nothing is read on the UI thread, nothing before the first game list
 * with an art area, nothing while a game runs. */
#ifndef PP_GAMEINFO_H
#define PP_GAMEINFO_H

#include <stddef.h>

#include "systems.h"

enum { PP_GI_WAIT, PP_GI_NONE, PP_GI_OK };
/* What pp_gi_take saw arrive: the table (the whole list's look may change) or the selected game's synopsis. */
enum { PP_GI_TABLE = 1, PP_GI_TEXT = 2 };

/* sys, folder: the system and the folder of its under Roms with the selection (NULL: no list on show); rel: the selected
 * game's path below it (NULL: no game selected, such as a folder). Cheap when nothing changed. */
void pp_gi_want(const struct pp_system *sys, const char *folder, const char *rel);
/* The game last wanted: PP_GI_WAIT while its table is read; PP_GI_NONE when nothing is known of it (no index, not in
 * it); PP_GI_OK with *rating (half stars 0..10, -1 for none), *year (its release year, 0 for none) and *text, *len (its
 * synopsis; NULL and 0 while it is read or when it has none; *text_wait 1 while it is read). text stays valid until a
 * call brings another game's. */
int pp_gi_get(int *rating, int *year, const char **text, size_t *len, int *text_wait);
/* The UI's wake-up for poll (a byte when something arrives), or -1 before the first want. */
int pp_gi_fd(void);
/* What arrived since the last call (PP_GI_* bits), for the game wanted now; 0 for nothing. Empties pp_gi_fd. */
int pp_gi_take(void);
/* Files or the scraper changed something under Roms: the index is looked at again (its stamp) at the next want. */
void pp_gi_forget(void);
/* A game runs (1) or has ended (0): no card reads meanwhile; what is under way waits. */
void pp_gi_pause(int paused);
/* Host tests: the table and the wanted game's synopsis are in, or known to be missing, and taken (pp_gi_take). */
int pp_gi_settled(void);

#endif
