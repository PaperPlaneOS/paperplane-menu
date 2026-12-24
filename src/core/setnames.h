/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the arcade sets. An arcade game's file has its set's name (sf2.zip), the only name its core finds it
 * by. The sets the core knows and the names to show for them come with the core (PaperPlane's packages/libretro-fbneo),
 * one line a set, sorted by set: set, tab, the name's place in pp_name_cmp's order (sorting thousands of names here
 * takes longer than all the rest of a list), tab, name. */
#ifndef PP_SETNAMES_H
#define PP_SETNAMES_H

#include <stddef.h>
#include <stdint.h>

/* Reads the file the first time: 1 when it is there. Not at the start, and never on two threads at once. */
int pp_set_names(void);
/* A known set's name to show, its bytes (not terminated) and its place, or NULL. After pp_set_names said 1. */
const char *pp_set_name(const char *set, size_t len, size_t *shown, uint32_t *place);

#endif
