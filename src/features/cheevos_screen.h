/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: Settings > Apps > RetroAchievements (what it changes: cheevos.h).
 *
 * Logged out: Username and Password (A opens the on-screen keyboard) and Login, which asks the server. Without Wi-Fi A
 * opens the Wi-Fi screen, as Scraper's. Logged in: Enable RetroAchievements, Enable Hardcore Mode and Enable Offline
 * Achievements (Left/Right, saved at once), then Logout. Turning Hardcore Mode or Offline Achievements on asks first,
 * and turns the other off. B goes back to Settings. Nothing here runs before the first frame or while a game runs. */
#ifndef PP_CHEEVOS_SCREEN_H
#define PP_CHEEVOS_SCREEN_H

#include <stddef.h>
#include <stdint.h>

#include "pp.h"

enum { CSC_KEEP = 0, CSC_CLOSED, CSC_OPEN_WIFI };

void pp_csc_open(uint64_t now);
int pp_csc_active(void);
/* One press: CSC_KEEP, CSC_CLOSED (back to Settings), or CSC_OPEN_WIFI (closed: open the Wi-Fi screen). */
int pp_csc_key(enum pp_btn b, int repeating, uint64_t now);
/* What its keys can move (ui.h pp_ui_move_sig): at most PP_NAV_MAX values into v; their count. */
int pp_csc_nav(long long *v);
/* A login's end taken when due. 1 when anything shown changed. */
int pp_csc_poll(uint64_t now);
/* ms until pp_csc_poll wants to run again; -1 when nothing is waited for. */
int pp_csc_timeout(uint64_t now);
const char *pp_csc_title(void);
const char *pp_csc_hints(void);
void pp_csc_draw(void);

/* Host tests: this screen's layout rules at the screen's size (ui.c pp_ui_layout_check). */
int pp_csc_layout_check(char *why, size_t whylen);

#endif
