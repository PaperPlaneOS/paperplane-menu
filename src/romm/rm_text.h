/* SPDX-License-Identifier: GPL-3.0-or-later */
/* pp-romm: addresses, names and RomM's platforms. Pure (tests/unit/romm_test.c). */
#ifndef PP_RM_TEXT_H
#define PP_RM_TEXT_H

#include <stddef.h>

#include "systems.h"

#define RM_URL_MAX 200

/* A server's address as typed (blanks and slashes at its end taken off) into out, always with its scheme: what is given,
 * else http on the home network and https elsewhere (*guessed 1). 0, or -1 when it is not an address (a user name in
 * it, another scheme). */
int rm_url_read(const char *typed, char *out, size_t cap, int *guessed);
/* The host (without its port) and the port of an address with its scheme. 0, or -1. */
int rm_url_host(const char *url, char *host, size_t cap, int *port);
/* A host of the home network: a private, link-local, loopback or Tailscale IPv4 address, a name without a dot, or one
 * under a home network's suffix. Only there is plain HTTP taken. */
int rm_host_is_home(const char *host);

/* The system that plays a RomM platform's games, or NULL: by the names of its folder on the server and of its page. */
const struct pp_system *rm_system(const char *fs_slug, const char *slug);

/* A file name from the server as one that can be on the card: what FAT refuses as '_'. 0, or -1 for one that can't be
 * used (empty, hidden, too long). */
int rm_file_name(const char *name, char *out, size_t cap);
/* A BIOS file's name as the emulators look for it: known names in their own case ("SCPH-1001.BIN" is scph1001.bin). */
void rm_bios_name(const char *name, char *out, size_t cap);
/* Whether name has one of exts (NULL at the end), in any case. */
int rm_has_ext(const char *name, const char *const *exts);
/* Whether name is a disc's own file: with several in a game's folder, a playlist is made. */
int rm_is_disc(const char *name);

#endif
