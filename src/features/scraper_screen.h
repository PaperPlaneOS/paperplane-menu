/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: Settings > Apps > Scraper (the scraper itself: scraper.h).
 *
 * Signed out, the screen is the sign-in form (signin_form.h), as RetroAchievements'; B goes back to Settings. Signed
 * in: Account (the name; A opens the form with the name in it, X signs out and goes back to Settings), Systems (All or
 * N selected; A opens the list of the systems with games, each On or Off, X all or none), Box art, Screenshot, Label,
 * Video, Rating, Synopsis (On or Off each), Overwrite (Off or On), Region (Auto, USA, Europe, Japan, World), then
 * Start, or Resume when a run was cut off or has stopped. The selected row's hint above the footer: the account's
 * requests today, the size of a clip, or where the data comes from; why the last run stopped until the first key. Start
 * without Wi-Fi opens the Wi-Fi screen, as File transfer does.
 *
 * While a run goes on the screen shows its progress: the system, the count and a bar, the game under way, the games
 * found, not found and failed, and why it waits when it does; X stops it (asked first), B leaves it running in the
 * background (the status area then shows it: ui.c). The choices are saved when the screen closes and at Start. Nothing
 * here runs before the first frame or while a game runs. */
#ifndef PP_SCRAPER_SCREEN_H
#define PP_SCRAPER_SCREEN_H

#include <stddef.h>
#include <stdint.h>

#include "pp.h"

enum { SSC_KEEP = 0, SSC_CLOSED, SSC_OPEN_WIFI };

void pp_ssc_open(uint64_t now);
int pp_ssc_active(void);
/* One press: SSC_KEEP, SSC_CLOSED (back to Settings), or SSC_OPEN_WIFI (closed: open the Wi-Fi screen). */
int pp_ssc_key(enum pp_btn b, int repeating, uint64_t now);
/* What its keys can move (ui.h pp_ui_move_sig): at most PP_NAV_MAX values into v; their count. */
int pp_ssc_nav(long long *v);
/* Reads the run's state and a sign-in's end when due. 1 when anything shown changed. */
int pp_ssc_poll(uint64_t now);
/* ms until pp_ssc_poll wants to run again; -1 when the screen is closed. */
int pp_ssc_timeout(uint64_t now);
const char *pp_ssc_title(void);
const char *pp_ssc_hints(void);
void pp_ssc_draw(void);
/* Closed from outside (the menu's exit; a sleep keeps it open). */
void pp_ssc_close(void);

/* A run in the background, on every pass of the main loop (cheap): its end (the notice "Scraping done" when its screen
 * is not open), its new pictures in the lists (the systems it changed read again, at most every PP_SSC_RENEW_MS and
 * at its end, never while a game list shows: then when it closes), and its count in the status area (read every
 * PP_SCR_BACK_MS). screen_off: nothing drawn. 1 when the status area or the screen needs drawing again. */
#define PP_SSC_RENEW_MS 60000
int pp_ssc_background(uint64_t now, int screen_off);

/* Host tests: this screen's layout rules at the screen's size (ui.c pp_ui_layout_check). */
int pp_ssc_layout_check(char *why, size_t whylen);

#endif
