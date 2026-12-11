/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the first start's theme picker's previews. On a start whose settings have no theme line
 * (worker.h pp_startup.theme_saved: no file yet, or one without it), the menu shows "Choose a theme" before the home
 * screen: a picture of the home screen in each built-in theme, side by side (src/core/ui.c draws the screen and takes
 * its keys).
 *
 * The pictures are the home screen as the menu draws it at the device's screen size, with made-up content, made when
 * the frontend is built (scripts/build_previews.py) and packed one pack per screen size (themepack.h):
 * PP_PREVIEW_DIR/<W>x<H>.pack, an item a theme named by its word in settings.txt (settings.h pp_view_word), each a
 * PPIMGZ1 picture (gfx.h) at the picker's size for that screen. Nothing here is read on a start with a saved theme. */
#ifndef PP_THEME_PICKER_H
#define PP_THEME_PICKER_H

#include "gfx.h"

/* The previews' folder on the image (scripts/make_frontend.py); PP_THEME_PREVIEWS on the host. */
#define PP_PREVIEW_DIR "/frontend/paperplane/theme-previews"
#define TPK_MAX 4

/* The pack for a w x h screen from dir, and the pictures of the n themes in views (enum pp_view), in that order. 0
 * with each picture in (a theme the pack has none of has none: its box is drawn empty), or -1 with why set (no pack
 * for the size, or one refused): nothing held. Reads the pack once and closes it. */
int tpk_load(const char *dir, int w, int h, const int *views, int n, char *why, size_t whylen);
/* Theme i's picture as packed (NULL when it has none), and the same fitted inside w x h with its shape kept (smaller:
 * an area average; larger, on a TV: bilinear), made at the first call for that size and kept. */
const struct pp_img *tpk_picture(int i);
const struct pp_img *tpk_fitted(int i, int w, int h);
/* Everything held goes. */
void tpk_free(void);

/* Pure (unit tests): src (premultiplied 0xAARRGGBB, sw x sh) into dst (dw x dh). */
void tpk_scale(const uint32_t *src, int sw, int sh, uint32_t *dst, int dw, int dh);

#endif
