/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: which games a search finds (search_screen.h), and which come first. Pure: names in, a rank out.
 *
 * Names and the text typed are compared folded: lower case, accents off (Pokémon is pokemon), an apostrophe dropped
 * (Kirby's is kirbys), every other mark a space. Each word typed has to be found: at the start of a word of the name,
 * where it may go on over the spaces after it ("megaman" finds Mega Man), or inside one. A number is found as one
 * ("3" is not in 1943) and as a Roman numeral ("final fantasy 7" finds Final Fantasy VII, and "vii" Final Fantasy 7).
 * A word that is a system's short name asks for that system ("tetris gb"). */
#ifndef PP_SEARCH_H
#define PP_SEARCH_H

#include <stddef.h>

#define PP_FIND_MAX 32   /* characters typed at most */
#define PP_FIND_WORDS 8  /* words of them */

/* The text typed, folded, and its words. */
struct pp_find_query {
	int n;
	char word[PP_FIND_WORDS][PP_FIND_MAX + 1];
};

/* s (len bytes of UTF-8) folded into out, NUL-terminated, cut at cap: words of a-z and 0-9, one space between. Returns
 * its bytes. */
size_t pp_find_fold(const char *s, size_t len, char *out, size_t cap);
void pp_find_query(const char *text, struct pp_find_query *q);
/* How well a game answers q, 0 the best: the name starts with the text (after its The, too), a word of it does, every word typed starts one
 * of its words, some are inside one, or only the file's name has them (file, NULL for none). -1: not found. name and
 * file are folded; sys: the system's short names, lower case, a space before, between and after them. */
#define PP_FIND_RANKS 5
int pp_find_rank(const struct pp_find_query *q, const char *name, const char *file, const char *sys);

#endif
