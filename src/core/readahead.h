/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: read-ahead for the first game after a boot, on a device whose fact PP_CAP_READAHEAD says so (the
 * callers check it; the list is readahead.c's, the H700's).
 *
 * One low-priority thread reads, in small pieces, the files a launch reads from the card, so the first launch finds
 * them in the page cache as later launches do. It starts once the sound set-up, the GPU module's load and the worker's
 * start-up reads are over, with no fixed wait; keys never hold it. It pauses only while the menu's own card work runs
 * (the worker's, Files' jobs) and while the menu reads covers (the ones a Shelf's screen shows, the home row's carts'
 * labels), and stops for good at a launch's hand-over to the game or at the menu's exit; a launch's
 * own waits before the hand-over do not stop it. A sleep holds it, and after the wake it carries on from where it was.
 * It writes nothing and keeps nothing between boots. Lines: readahead start|pause|resume|restart (pp_testlog only),
 * end (always: what was read, how long, its pauses, why it stopped, the launch's wait) and skip (readahead.c). */
#ifndef PP_READAHEAD_H
#define PP_READAHEAD_H

#include <stdint.h>

/* The worker, after the sound set-up and the GPU module's start: the thread, once a boot. */
void pp_readahead_start(void);
/* The worker: its own card work (a game list, the log, the settings) begins (1) or ends (0). */
void pp_readahead_card(int busy);
/* Files' thread (files_screen.c): a job of its own on the card begins (1) or ends (0). */
void pp_readahead_files(int busy);
/* The Shelf (ui.c): the covers its screen shows are being read, from the press that opens it until they are all in
 * or its cap (1), or that is over (0). */
void pp_readahead_covers(int busy);
/* The cover cache's thread (covers.c): the home row's carts' labels are asked for or being read (1), or not (0). */
void pp_readahead_labels(int busy);
/* A launch begins (main.c run_game, right after the key): only noted, for the end line's
 * launch_wait_ms and launch_wait_bytes; it reads on. Never waits. */
void pp_readahead_launch_begins(void);
/* The launch's hand-over to the game ("launch", just before RetroArch is started), the menu's exit
 * ("exit"): stops at once, for good. Never waits: the piece being read, if any (at most one of
 * 128 KiB, about 5 ms of the card), ends by itself. */
void pp_readahead_stop(const char *why);
/* A sleep begins (1: held at once, the piece being read ends by itself) or the menu is back
 * after it (0: it may read again at once). Never waits. */
void pp_readahead_sleep(int asleep);

#endif
