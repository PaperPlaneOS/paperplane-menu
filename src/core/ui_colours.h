/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the colours in force.
 *
 * Every colour the menu draws but pictures is a role (theme.h struct pp_roles): ROLE.text, ROLE.panel,
 * ROLE.selected_row, ... The roles in force come from the theme and Settings > Background and Accent colour
 * (pp_roles_resolve, put in force by ui.c pp_ui_draw). The screens that lead into a game (Starting, Resuming, the
 * launch's fade) stay black with Hangar's text. */
#ifndef PP_UI_COLOURS_H
#define PP_UI_COLOURS_H

#include "theme.h"

#define ROLE pp_role

#endif
