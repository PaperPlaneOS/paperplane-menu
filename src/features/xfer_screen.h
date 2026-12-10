/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: File transfer, a screen in Settings: PaperPlane's Wi-Fi file server (its ppxfer
 * and ppxferd) runs while this screen is open, and only then.
 *
 * Opening it starts "ppxfer start" (it returns at once) when Wi-Fi has an address; otherwise it
 * offers the Wi-Fi screen. It shows the address (and a QR code of it), the user and the
 * password, read from PaperPlane's run/ppxfer files every XSC_POLL_MS, with the clients and the
 * upload under way. B runs "ppxfer stop" and waits for it up to XSC_STOP_MS, showing
 * "Stopping..."; then the game lists are read again (ui.h pp_ui_folders_changed). While it is
 * open the menu's idle timers are held (src/core/main.c); a sleep or the menu's end stops the
 * server first (pp_xsc_stop). Nothing here runs before the first frame, and on an image without
 * the server the row is not there. */
#ifndef PP_XFER_SCREEN_H
#define PP_XFER_SCREEN_H

#include <stddef.h>
#include <stdint.h>

#include "pp.h"

#define XSC_POLL_MS 500
#define XSC_STOP_MS 2000
#define XSC_START_MS 8000 /* "starting" this long: it failed */

#include "xfer.h"

/* The image has the server: Wi-Fi, /lib/paperplane/ppxfer and /usr/sbin/ppxferd. Looked at once. */
int pp_xfer_available(void);

enum { XSC_KEEP = 0, XSC_CLOSED, XSC_OPEN_WIFI };
void pp_xsc_open(uint64_t now);
int pp_xsc_active(void);
/* What its keys can move (the button sounds' test of a move, ui.h pp_ui_move_sig): at most PP_NAV_MAX values into v;
 * their count. */
int pp_xsc_nav(long long *v);
/* One press: XSC_KEEP, XSC_CLOSED (back to Settings), or XSC_OPEN_WIFI (closed: open the Wi-Fi
 * screen). */
int pp_xsc_key(enum pp_btn b, int repeating, uint64_t now);
/* Reads PaperPlane's files when due. Returns 1 if anything shown changed. */
int pp_xsc_poll(uint64_t now);
/* ms until pp_xsc_poll wants to run again; -1 when the screen is closed. */
int pp_xsc_timeout(uint64_t now);
const char *pp_xsc_title(void);
const char *pp_xsc_hints(void);
void pp_xsc_draw(pp_px accent);
/* A sleep, a power-off or the menu's end: the server stopped (waited for up to timeout_ms) and the
 * screen closed. Nothing when it is closed. */
void pp_xsc_stop(const char *why, int timeout_ms);

/* Host tests: this screen's layout rules at the screen's size (ui.c pp_ui_layout_check). */
int pp_xsc_layout_check(char *why, size_t whylen);

#endif
