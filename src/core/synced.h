/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: a folder that survives a power cut on vfat (log.c). Not in pp.h: that is part of the theme converter's identity
 * (Makefile THEMEC_ID), and a change there has every community theme built again. */
#ifndef PP_SYNCED_H
#define PP_SYNCED_H

/* mkdir() for a folder that will hold a player's files. Linux's vfat writes a new folder's own entries with the folder above it only:
 * until that one is synced, a sync of the new folder writes none of them, and after a power cut a save in it is empty or not
 * there, however well it was synced itself (up to about 30 s). 0, or -1 with errno. */
int pp_mkdir_synced(const char *path);

#endif
