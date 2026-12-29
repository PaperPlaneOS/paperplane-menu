/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the game search. Its button (Settings > Hotkeys > Search games: X unless changed) opens it over a home
 * screen or a game list (ui.c): a text field, the games found and a keyboard of letters and digits under them.
 *
 * Every letter typed finds at once, in every system's games (search.h: the matching and the order), from the lists the
 * worker keeps in memory: nothing is read from the card. The folders in a system's folder are asked for as the search
 * opens and join in when read. Among equals the games of the system whose list it was opened on come first.
 *
 * Typing: the D-pad moves on the keys, A types, B deletes (with no text left it closes), X is a space, Select closes.
 * Start or Done, or Up from the first row of keys, goes to the games: the keyboard makes room for the whole list, drawn
 * as a game list with the selected game's preview beside it (ui.c). There Up and Down move, Left, Right, L1 and R1 a
 * page, A plays, Y restarts, X or B goes back to the keyboard. A game started from it comes back to it.
 *
 * The games found are held by their folder's list (struct pp_dir) and place: pp_fnd_forget before a list goes. */
#ifndef PP_SEARCH_SCREEN_H
#define PP_SEARCH_SCREEN_H

#include <stddef.h>

#include "pp.h"

struct pp_dir;
struct pp_system;

enum pp_fnd_act { FND_NONE, FND_CLOSE, FND_PLAY, FND_FRESH };

/* near: the system whose list it opens on, or NULL. Starts empty each time. */
void pp_fnd_open(const struct pp_system *near_sys);
void pp_fnd_close(void);
int pp_fnd_active(void);
/* The games have the screen, not the keyboard. */
int pp_fnd_listing(void);
/* The lists to find in, read or not yet, before every key and frame while it is open. 1 when they are not the last
 * call's or more of them have been read: the games found are up to date with them now. */
int pp_fnd_sync(struct pp_dir *const *dirs, int n);
/* The lists are about to be replaced: nothing of them is kept. */
void pp_fnd_forget(void);
enum pp_fnd_act pp_fnd_key(enum pp_btn b, int repeating);
/* The games found, the one selected while listing, and game i's list and place in it: 0, or -1 for none. */
int pp_fnd_count(void);
int pp_fnd_sel(void);
int pp_fnd_at(int i, struct pp_dir **d, int *item);
/* Between the title bar and the footer; list_w: the width of the field and the games while listing. */
void pp_fnd_draw(int list_w);
const char *pp_fnd_hints(void);
/* What its keys can move (ui.h pp_ui_nav_sig): at most FND_NAV values into v; their count. */
#define FND_NAV 7
int pp_fnd_nav(long long *v);
/* Host tests: this screen's layout rules at the screen's size (ui.c pp_ui_layout_check). */
int pp_fnd_layout_check(char *why, size_t whylen);

#endif
