/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the Bluetooth screen in Settings (controllers and audio devices).
 *
 * The screen never waits: every action starts a ppbt command (bt.h) that returns at once, and the screen shows what
 * ppbt's files say, read every BSC_POLL_MS while it is open. What was asked shows at once ("Turning on...",
 * "Pairing..."), until the files catch up. bt_screen.c lists the wording.
 * Only PLATFORM=h700 links it (PP_BLUETOOTH). */
#ifndef PP_BT_SCREEN_H
#define PP_BT_SCREEN_H

#include <stddef.h>
#include <stdint.h>

#include "bt.h"
#include "pp.h"

#define BSC_POLL_MS 250

void pp_bsc_open(uint64_t now);
int pp_bsc_active(void);
/* What its keys can move (the button sounds' test of a move, ui.h pp_ui_move_sig): at most PP_NAV_MAX values into v;
 * their count. */
int pp_bsc_nav(long long *v);
/* One press. Returns 1 when the screen closed: back to Settings. */
int pp_bsc_key(enum pp_btn b, int repeating, uint64_t now);
/* Reads ppbt's files when its timer is due. Returns 1 if anything shown changed. */
int pp_bsc_poll(uint64_t now);
/* ms until pp_bsc_poll wants to run again; -1 when the screen is closed. */
int pp_bsc_timeout(uint64_t now);
const char *pp_bsc_title(void);
const char *pp_bsc_hints(void);
/* Everything between the title bar and the footer, and the Forget question over it. */
void pp_bsc_draw(void);
/* The newest summary the screen has read (only while it is open). */
int pp_bsc_summary(struct pp_bt_summary *out);
/* Closed from outside (a sleep is not one: the screen stays open across it). */
void pp_bsc_close(void);

/* Host tests: this screen's layout rules at the screen's size (ui.c pp_ui_layout_check). */
int pp_bsc_layout_check(char *why, size_t whylen);

#endif
