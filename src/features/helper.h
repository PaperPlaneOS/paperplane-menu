/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the start of a program beside the menu (pp-scrape, pp-raproxy). */
#ifndef PP_HELPER_H
#define PP_HELPER_H

#include <sys/types.h>

/* posix_spawn of argv[0] with in as its standard input and fd3 as its descriptor 3 (-1: /dev/null; none), its output to
 * /dev/null, its signals at their defaults and none blocked (the menu ignores some and blocks others on its threads).
 * The pid, or -1. */
pid_t pp_helper_spawn(char *const argv[], int in, int fd3);

#endif
