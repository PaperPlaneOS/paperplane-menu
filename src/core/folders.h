/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the folders under Roms, and whose games are in them.
 *
 * A system's own folder has ES-DE's name (systems.h). Its games are also read where other systems keep them: under
 * ES-DE's regional names, knulli's and muOS's names, a NextUI or MinUI folder by the tag in its last brackets ("Game Boy
 * (GB)"), and the names PaperPlane gave its folders before (pp_system.key). All of a system's folders are one list.
 * Names are compared in any case, a plain one without blanks, "-", "_" and "+", as muOS does. */
#ifndef PP_FOLDERS_H
#define PP_FOLDERS_H

#include <stdatomic.h>
#include <stddef.h>

#include "listing.h"
#include "systems.h"

#define PP_FOLDER_NAME 128  /* a longer name is not read */
#define PP_FOLDERS_MAX 64
#define PP_SOURCES_MAX PP_LIST_DIRS /* one system's folders */

/* The system a folder of this name under Roms belongs to (n bytes), or NULL. */
const struct pp_system *pp_folder_system(const char *name, size_t n);
/* The name of our own that a folder has: 1 its own, 2 the one from before; 0 another. */
int pp_folder_ours(const struct pp_system *sys, const char *name, size_t n);
/* The own and the earlier name differ in more than their case: on the card they are two folders. */
int pp_folder_moved(const struct pp_system *sys);

/* What PaperPlane keeps about a folder's games (info index, covers, lookups) is under this name: the system's key for
 * our own folders, so that a rename changes nothing, else the folder's. */
const char *pp_folder_id(const struct pp_system *sys, const char *folder);

/* Roms is the top folder of another system's card (gamescard.h): its ports, made for that system, are left out. */
extern atomic_int pp_roms_is_top;

/* The systems' own names, NULL at the end: the folders Files and the file transfer keep (fileops.h). */
const char *const *pp_system_folders(void);

/* The known folders under Roms that have something to show, from one read of Roms. */
struct pp_roms {
	int n;
	struct { unsigned char sys; char name[PP_FOLDER_NAME]; } dir[PP_FOLDERS_MAX]; /* sys: its place in pp_systems */
	unsigned systems;  /* a bit for each system with something to show */
	unsigned there;    /* ... with a folder, empty or not */
	unsigned renames;  /* ... with a folder of ours that has not its own name */
};
/* 0, or -1 with errno set: Roms cannot be read (nothing found then). only: that system's alone are opened (NULL: all).
 * Logs the names it does not know, once each boot. */
int pp_roms_read(const char *root, const struct pp_system *only, struct pp_roms *out);
/* The system's own folder looked at again, the rest as it was. */
void pp_roms_again(const char *root, const struct pp_system *sys, struct pp_roms *r);
/* The system's folders, its own first, then by name: their full paths into path (each PP_FOLDER_PATH). Their number. */
#define PP_FOLDER_PATH 700
int pp_roms_paths(const struct pp_roms *r, const char *root, const struct pp_system *sys, char path[][PP_FOLDER_PATH], int max);

/* root/Roms/<folder>/<rest> in path: the folder's name (*n bytes) and what is below it ("" for the folder itself), or
 * NULL when path is not in a folder under Roms. */
const char *pp_roms_split(const char *root, const char *path, size_t *n, const char **rest);

/* A path noted before a folder of ours was renamed (in Roms or States): made the one the file has now, when it is no
 * longer where it was. 1 when it changed. */
int pp_path_follow(const char *root, char *path, size_t len);

#endif
