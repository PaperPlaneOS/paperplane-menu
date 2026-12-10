/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the colours in force.
 *
 * Every colour the menu draws, but the accent (theme.h pp_theme_accent), its hint tint and pictures, comes from the
 * palette of Settings > Background: PAL.text, PAL.bar, ... (theme.h struct pp_palette). The screens that lead into a
 * game (Starting, Resuming, the launch's fade) stay black with the default palette's text (ui.c pp_ui_draw). */
#ifndef PP_UI_COLOURS_H
#define PP_UI_COLOURS_H

#include "theme.h"

#define PAL (*pp_pal)

#endif
