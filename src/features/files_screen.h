/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: Files, a screen in Settings for the GAMES partition: browse it, see sizes and the free space; copy,
 * move, rename, delete and make folders.
 *
 * The rules for paths, names and protection are fileops.h's. Every operation, a folder read included, runs on the
 * screen's own thread, started the first time Files opens; the screen never waits for one. One runs at a time: a copy
 * or a delete shows its progress, and B cancels it. Each opening first removes what an interrupted copy left
 * (pp_fo_cleanup). While an operation runs pp_fsc_busy() is 1, and the main loop holds the idle timers and a Power
 * tap's sleep until it ends. pp_fsc_abort() is for the menu's end: it cancels and waits for the partial file to go.
 * After a change under Roms or in a media tree (listing.h pp_media_tree) the game lists, box art and systems list are
 * read again (ui.h pp_ui_folders_changed). */
#ifndef PP_FILES_SCREEN_H
#define PP_FILES_SCREEN_H

#include <stdint.h>

#include "pp.h"

#define FSC_PROGRESS_MS 100 /* the progress is drawn again this often while an operation runs */

struct pp_settings;
/* set: the time zone and clock, for the dates Info shows; kept, not copied. */
void pp_fsc_open(uint64_t now, const struct pp_settings *set);
int pp_fsc_active(void);
/* What its keys can move (the button sounds' test of a move, ui.h pp_ui_move_sig): at most PP_NAV_MAX values into v;
 * their count. */
int pp_fsc_nav(long long *v);
/* One press. Returns 1 when the screen closed: back to Settings. */
int pp_fsc_key(enum pp_btn b, int repeating, uint64_t now);
/* Takes a finished operation's results. Returns 1 if anything shown changed: a result, or the
 * progress every FSC_PROGRESS_MS while an operation runs. */
int pp_fsc_poll(uint64_t now);
/* ms until pp_fsc_poll wants to run again; -1 when nothing runs. */
int pp_fsc_timeout(uint64_t now);
/* An operation is running; one that changes something. */
int pp_fsc_busy(void);
int pp_fsc_writing(void);
/* The menu is ending: cancel what runs, and wait up to timeout_ms for it to stop and remove
 * its partial file. Logged as files_abort. */
void pp_fsc_abort(int timeout_ms);
/* The games card is about to change (gamescard.h): the same, and the screen closed. -1: the operation still runs. */
int pp_fsc_close(int timeout_ms);
/* A size as text: "512 B", "12.3 MB". */
void pp_fsc_size(uint64_t n, char *out, size_t len);
const char *pp_fsc_title(void);
const char *pp_fsc_hints(void);
/* Everything between the title bar and the footer, and any dialog over it. */
void pp_fsc_draw(void);

/* Host tests: this screen's layout rules at the screen's size (ui.c pp_ui_layout_check). */
int pp_fsc_layout_check(char *why, size_t whylen);
/* Host tests: its footer's hints fit one line at the screen's size (a rule already, though Files
 * is not yet on the layout). */
int pp_fsc_hints_check(char *why, size_t whylen);

#endif
