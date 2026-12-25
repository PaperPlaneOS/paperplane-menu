/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the one-time rename of the folders 0.1.0 made (Roms/PS, Saves/PS, States/PS) to the names systems.h
 * has now (psx). It moves names, never contents: nothing is copied or overwritten.
 *
 * - Not in a start with pp_bc= (PaperPlane's updater: a new system's first start, or the return to the old one): the old
 *   system must find its folders.
 * - States and Saves go before Roms, so while anything is left to do the read of Roms finds an old name (folders.h).
 *   Saves under an old name with none in Roms: one run on every card, noted in PP_RENAME_DONE.
 * - FAT and exFAT have no case: GBA becomes gba by way of gba.pp-rename. A name left like that by a power cut is finished
 *   at the next read of Roms (pp_rename_cuts), or by a launch before it.
 * - Both names there: what does not clash is moved; a file on both sides stays on both, with everything named after it.
 *   saves_layout.h says which one a game uses.
 * - A folder Syncthing has is left as it is: on a device without case in its names, Syncthing deletes a renamed folder's
 *   files before it fetches them again.
 * - A games card is renamed only when it is a copy of one of our own cards (pp_rename_our_card): other systems use the
 *   same names. There a name that differs in its case alone stays: FAT and exFAT find it either way. */
#ifndef PP_NAMES_RENAME_H
#define PP_NAMES_RENAME_H

#include <stdio.h>

#include "folders.h"

#define PP_RENAME_CUT ".pp-rename"
#define PP_RENAME_DONE "PaperPlane/names-done"

/* 1 when pp_rename_run has something to do now. roms: Roms as just read. */
int pp_rename_due(const char *root, const struct pp_roms *roms);
/* After a read of Roms that found an old name: a rename cut in the middle of a name, in Saves and States. */
void pp_rename_cuts(const char *root);
/* All of it, with nothing else using the folders. */
void pp_rename_run(const char *root);
/* The folders in use may hold games and saves under our old names: GAMES's own, or a games card with the menu's own files. */
int pp_rename_our_card(void);
/* parent/<own>.pp-rename becomes parent/<own>. 1 when it did. */
static inline int pp_rename_finish(const char *parent, const char *own)
{
	char cut[1400], to[1400];
	snprintf(cut, sizeof cut, "%s/%s" PP_RENAME_CUT, parent, own);
	snprintf(to, sizeof to, "%s/%s", parent, own);
	return rename(cut, to) == 0;
}

#endif
