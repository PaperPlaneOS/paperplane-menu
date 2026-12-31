/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: Settings > Apps > RomM (the downloader itself: romm.h).
 *
 * Signed out, the screen is the sign-in form (signin_form.h) with the server's address and a pairing code from RomM's
 * page. Signed in: Server (A opens the form, X signs out), Games (the server's systems that play here, then a system's
 * games), BIOS files, Downloads (how many are left; A shows them) and Box art (On or Off). In a list A queues the
 * selected row and starts the downloads, or takes it out of the queue; X searches the games by a part of their name, or
 * queues every BIOS file that is missing. A row says its size, or that it is on the card, queued, not for this device,
 * or that the card has another file of its name.
 *
 * Downloads: the count, the one under way with a bar, how many failed and why it waits. X stops them all (asked first), B
 * leaves them running in the background (the status area shows them: ui.c). Without Wi-Fi what needs the server opens the
 * Wi-Fi screen. Nothing here runs before the first frame or while a game runs. */
#ifndef PP_ROMM_SCREEN_H
#define PP_ROMM_SCREEN_H

#include <stddef.h>
#include <stdint.h>

#include "pp.h"

enum { RSC_KEEP = 0, RSC_CLOSED, RSC_OPEN_WIFI };

/* As the Scraper screen's (scraper_screen.h). */
void pp_rsc_open(uint64_t now);
int pp_rsc_active(void);
int pp_rsc_key(enum pp_btn b, int repeating, uint64_t now);
int pp_rsc_nav(long long *v);
int pp_rsc_poll(uint64_t now);
int pp_rsc_timeout(uint64_t now);
const char *pp_rsc_title(void);
const char *pp_rsc_hints(void);
void pp_rsc_draw(void);
void pp_rsc_close(void);

/* A run in the background, on every pass of the main loop: its end (the notice "Downloads done" when this screen is not
 * open; the queue gone on with when more came meanwhile), its new games in the lists (every PP_RSC_RENEW_MS and at its
 * end, never while a game list shows) and its count. 1 when something needs drawing again. */
#define PP_RSC_RENEW_MS 10000
int pp_rsc_background(uint64_t now, int screen_off);

int pp_rsc_layout_check(char *why, size_t whylen);

#endif
