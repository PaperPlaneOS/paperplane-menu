/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: a home cart with its game's label (themev2.h home.cart.label = game): the Shelf's selected cart for
 * one game, drawn as the Shelf draws it (its frame, the cover in its window, its overlay over it; a bare disc: the cover
 * at its own width), then scaled to the home row's two icon sizes. Pure: no I/O, no globals; any thread (the cover
 * cache's thread makes them, covers.h pp_covers_home_ask). */
#ifndef PP_HOMELABEL_H
#define PP_HOMELABEL_H

#include <stdint.h>

#include "gfx.h"

/* What a home cart is made of. The pictures are premultiplied, at the Shelf's selected size. */
struct hl_parts {
	const struct pp_img *frame;   /* the frame; NULL: a bare cart (its window is the cart) */
	const struct pp_img *overlay; /* drawn over the cover, the frame's size; NULL: none */
	const struct pp_img *upright; /* drawn last, its top left at (up_x, up_y) in the frame; NULL: none */
	int up_x, up_y;
	int win_x, win_y, win_w, win_h; /* the cover window in the frame (bare: at 0, 0) */
	int natural;                  /* a bare cart of fit natural: the cover at its own width */
	uint32_t panel;               /* 0x00RRGGBB under a fitted cover (fit "fit") */
	int w, h, sel_w, sel_h;       /* the home icon's two sizes: the cart is fitted into each, centred */
};

/* The cart with cover (fit and anchor: shelfv.h SHF_FIT_*, SHF_ANCHOR_*, as covers.h pp_cover keeps them; NULL: a framed
 * cart as it is) at the two icon sizes, each with its rows' spans and whole runs (gfx.h pp_img_core). 0, or -1 (no memory: both empty). */
int hl_compose(const struct hl_parts *p, const struct pp_img *cover, int fit, int anchor, struct pp_img *small,
               struct pp_img *big);

#endif
