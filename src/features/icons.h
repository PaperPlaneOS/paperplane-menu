/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: system icons, original artwork (art/icons/icons.py).
 *
 * The icons are in the binary, run-length coded (src/features/icons_data.h): one set per size in
 * PP_ICON_SIZES, all drawn from the same shapes. An icon is decoded the first time it is asked for
 * at a size, into memory that is only touched then: list view never asks, so it never pays for
 * them, and a set the grid does not draw is never decoded. */
#ifndef PP_ICONS_H
#define PP_ICONS_H

#include <stdint.h>
#include "pp.h"

#define PP_ICON_PX 64
/* Every set's size, smallest first, the first PP_ICON_PX: the grid draws the largest its style
 * allows and its cells have room for (layout.c). The one place to change them: art/icons/icons.py
 * reads this line; then run it to regenerate the sets. */
#define PP_ICON_SIZES 64, 96, 144

/* 64 x 64 coverage, 0-255, for the system folder ("GBA") or one of the menu's own ("_settings"),
 * or NULL if there is no icon by that name. */
const uint8_t *pp_icon_get(const char *key);
/* The plain cartridge drawn for a system with no icon of its own. Never NULL. */
const uint8_t *pp_icon_fallback(void);
/* As the two above at px x px, px one of PP_ICON_SIZES (another px: as if no icon). */
const uint8_t *pp_icon_get_px(const char *key, int px);
const uint8_t *pp_icon_fallback_px(int px);
/* Blends colour c through the coverage onto pp_frame, top left at x, y; _px: an icon of px x px. */
void pp_icon_draw(const uint8_t *alpha, int x, int y, pp_px c);
void pp_icon_draw_px(const uint8_t *alpha, int px, int x, int y, pp_px c);
/* How many icons have been decoded so far, and the time that took, in microseconds. */
unsigned pp_icon_decoded(unsigned *us);

#endif
