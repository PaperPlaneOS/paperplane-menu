/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the Tailscale and Syncthing screens in Settings > Network, and their rows' values.
 *
 * Tailscale: the switch, a status line, then the sign-in QR code and link while not signed in, or the name and the
 * address on the tailnet; X signs out (asked first). Syncthing: the switch, a status line, then Sync now, Folders,
 * Devices and Web page, each of the last three a screen of its own: Folders lists the device's usual folders (Saves,
 * States, Screenshots), every folder Syncthing has, each with its switch, and the folders paired devices offer (A
 * accepts, asked first; Y declines); Devices lists the paired devices and those asking to pair (A pairs, Y forgets,
 * each asked first; X shows this device's ID and its QR code); Web page shows Syncthing's own settings page's address,
 * its QR code and the user.
 *
 * The screens never wait: every change starts a ppts or ppsync command (netapps.h) that the screen does not wait for,
 * and they show what PaperPlane's files say, read every NSC_POLL_MS while open; ppts refresh and ppsync screen rewrite
 * those files every NSC_REFRESH_MS. What was asked shows at once until the files catch up. Nothing runs before the
 * first frame, nothing while a game runs (the screens are closed then), and on an image without a service its row is
 * not there. netapps_screen.c lists the wording. */
#ifndef PP_NETAPPS_SCREEN_H
#define PP_NETAPPS_SCREEN_H

#include <stddef.h>
#include <stdint.h>

#include "netapps.h"
#include "pp.h"

#define NSC_POLL_MS 500
#define NSC_REFRESH_MS 3000
/* The Settings rows' values: the files read this often while Settings > Network shows, the services asked to
 * rewrite them this often. */
#define NSC_ROW_POLL_MS 1000
#define NSC_ROW_REFRESH_MS 5000

enum { NSC_KEEP = 0, NSC_CLOSED, NSC_OPEN_WIFI };
void pp_nsc_open(enum pp_netapp app, uint64_t now);
int pp_nsc_active(void);
/* What its keys can move (the button sounds' test of a move, ui.h pp_ui_move_sig): at most PP_NAV_MAX values into v;
 * their count. */
int pp_nsc_nav(long long *v);
/* One press: NSC_KEEP, NSC_CLOSED (back to Settings), or NSC_OPEN_WIFI (closed: open the Wi-Fi screen). */
int pp_nsc_key(enum pp_btn b, int repeating, uint64_t now);
/* Reads PaperPlane's files when due. Returns 1 if anything shown changed. */
int pp_nsc_poll(uint64_t now);
/* ms until pp_nsc_poll wants to run again; -1 when the screen is closed. */
int pp_nsc_timeout(uint64_t now);
const char *pp_nsc_title(void);
const char *pp_nsc_hints(void);
/* Everything between the title bar and the footer, and a question over it. */
void pp_nsc_draw(pp_px accent);
/* Closed from outside (a sleep is not one: the screen stays open across it). */
void pp_nsc_close(void);

/* The Settings rows. pp_nsc_row_poll reads the files (force: now, with the switches on GAMES; else every
 * NSC_ROW_POLL_MS) and, in the polls that are not forced (main.c: while the rows show), asks the services for fresh
 * ones every NSC_ROW_REFRESH_MS, the first at once; returns 1 when a row's value or hint changed. Value, in the
 * language in force: "Off", "On", "Sign in" (Tailscale on, not signed in), "Syncing..." (Syncthing). Hint: Tailscale's
 * name and address while connected, else empty. */
int pp_nsc_row_poll(uint64_t now, int force);
void pp_nsc_row_value(enum pp_netapp app, char *out, size_t len);
void pp_nsc_row_hint(enum pp_netapp app, char *out, size_t len);
/* Tailscale's tailnet address while it is connected (the rows' last poll), else NULL. */
const char *pp_nsc_ts_address(void);

/* Host tests: these screens' layout rules at the screen's size (ui.c pp_ui_layout_check). */
int pp_nsc_layout_check(char *why, size_t whylen);

#endif
