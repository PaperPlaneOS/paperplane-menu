/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the Wi-Fi screen in Settings, and the Settings row's value.
 *
 * The screen never waits: every action starts a ppwifi command (wifi.h) that returns at once,
 * and the screen shows what ppwifi's files say, read every WSC_POLL_MS while it is open. What
 * was asked shows at once ("Turning on...", "Connecting to X..."), until the files catch up. */
#ifndef PP_WIFI_SCREEN_H
#define PP_WIFI_SCREEN_H

#include <stddef.h>
#include <stdint.h>

#include "pp.h"
#include "wifi.h"

#define WSC_POLL_MS 250

void pp_wsc_open(uint64_t now);
int pp_wsc_active(void);
/* What its keys can move (the button sounds' test of a move, ui.h pp_ui_move_sig): at most PP_NAV_MAX values into v;
 * their count. */
int pp_wsc_nav(long long *v);
/* One press. Returns 1 when the screen closed: back to Settings. */
int pp_wsc_key(enum pp_btn b, int repeating, uint64_t now);
/* Reads ppwifi's files when its timer is due. Returns 1 if anything shown changed. */
int pp_wsc_poll(uint64_t now);
/* ms until pp_wsc_poll wants to run again; -1 when the screen is closed. */
int pp_wsc_timeout(uint64_t now);
const char *pp_wsc_title(void);
const char *pp_wsc_hints(void);
/* Everything between the title bar and the footer, and the Forget question over it. */
void pp_wsc_draw(pp_px accent);
/* The newest summary the screen has read (only while it is open). */
int pp_wsc_summary(struct pp_wifi_summary *out);

/* The Settings row's value, in the language in force: "Off", "Turning on...", "On", or the network's name. */
void pp_wifi_row_value(const struct pp_wifi_summary *s, char *out, size_t len);

/* Host tests: this screen's layout rules at the screen's size (ui.c pp_ui_layout_check). */
int pp_wsc_layout_check(char *why, size_t whylen);

#endif
