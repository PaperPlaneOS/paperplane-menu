/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: Settings > Apps > Install PICO-8 (pico8.h).
 *
 * How to get PICO-8 onto the card, in steps, and under them that there is no zip yet. A
 * installs (main.c install_pico8), B goes back to Settings. After an install it closes: the row has gone with it. */
#ifndef PP_PICO8_SCREEN_H
#define PP_PICO8_SCREEN_H

#include <stddef.h>

#include "pp.h"

enum { P8S_KEEP = 0, P8S_CLOSED, P8S_INSTALL };

void pp_p8s_open(void);
void pp_p8s_close(void);
int pp_p8s_active(void);
/* One press: P8S_KEEP, P8S_CLOSED (back to Settings) or P8S_INSTALL. */
int pp_p8s_key(enum pp_btn b, int repeating);
const char *pp_p8s_title(void);
const char *pp_p8s_hints(void);
void pp_p8s_draw(void);

/* Host tests: this screen's layout rules at the screen's size (ui.c pp_ui_layout_check). */
int pp_p8s_layout_check(char *why, size_t whylen);

#endif
