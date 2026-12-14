/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the frames of the Shelf's opening zoom and of its exit back to the home (shelfv.h SHF_OPEN_ZOOM;
 * ui.c runs them, shelf.h gives their pictures). Pure drawing into pp_frame, which holds the last frame shown.
 *
 * Three screens are held: a, the home without its selected icon, b, the Shelf without its carts, and s, the Shelf
 * without its selected cart (its side carts over b). A frame cross-fades a into b, with s mixed into b by the side
 * carts' share, only over the columns where they differ (found once a pair, a span a row), and draws the sprite over
 * it: the home's icon at its place growing into the Shelf's selected cart at rest, a mix of the icon and the cart
 * (itself a mix of the bare cart and the labelled one), each picture scaled by the nearest pixel. The exit runs the
 * same frames backwards. Only the rows and columns that change are drawn, and the rectangle they cover is given for
 * the copy to the panel. */
#ifndef PP_SHELF_ZOOM_H
#define PP_SHELF_ZOOM_H

#include <stdint.h>

#include "gfx.h"
#include "pp.h"

struct shelf_zoom {
	const pp_px *a, *b;          /* the two screens, pp_screen's size */
	int16_t *lo, *hi;            /* per row: the columns [lo, hi) where a and b differ (lo == hi: none); shelf_zoom_diff */
	int y0, y1;                  /* the rows with a span */
	const pp_px *s;              /* the side carts' screen (NULL: none yet) */
	int16_t *slo, *shi;          /* per row: the columns where s and b differ; shelf_zoom_side_diff */
	int sy0, sy1;
	int side_was;                /* the last frame's side share (its rows are drawn again when it falls to 0) */
	const struct pp_img *icon;   /* the home's icon (premultiplied), its top left at (ix, iy) */
	int ix, iy;
	int rx, ry, rw, rh;          /* the Shelf's selected cart at rest, bare: where the icon lands */
	const struct pp_img *bare;   /* the bare cart (NULL: not made yet), its top left at rest (bx, by) */
	int bx, by;
	const struct pp_img *label;  /* the labelled cart (NULL: not made yet), at rest (lx, ly) */
	int lx, ly;
	int px0, py0, px1, py1;      /* what the last frame's sprite covered (first: the icon's rectangle) */
	int whole;                   /* the next frame draws every row (the first: pp_frame holds the home with its icon) */
};

/* The spans where a and b differ, into z->lo/hi (allocated here: pp_screen.h each; shelf_zoom_free). 0, or -1. */
int shelf_zoom_diff(struct shelf_zoom *z);
/* The same for s and b, into z->slo/shi. 0, or -1. */
int shelf_zoom_side_diff(struct shelf_zoom *z);
void shelf_zoom_free(struct shelf_zoom *z);
/* A frame: e the motion's progress 0..1 (eased), bg the cross-fade 0..256 (256: b), side the side carts' share 0..256
 * (s mixed into b by it; 0 or no s: none), icon_w the icon's share of the sprite 0..256 (the rest the cart's),
 * label_w the labelled cart's share of the cart 0..256. *x..*h: the part of the screen changed (0: none). */
int shelf_zoom_draw(struct shelf_zoom *z, float e, int bg, int side, int icon_w, int label_w, int *x, int *y, int *w, int *h);

#endif
