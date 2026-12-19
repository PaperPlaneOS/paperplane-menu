/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the paper plane logo before the PaperPlane title in the title bar. Pixel art, drawn at whole-pixel
 * scale only. */
#ifndef PP_LOGO_H
#define PP_LOGO_H

#include "pp.h"

#define PP_LOGO_W 19
#define PP_LOGO_H 17

/* The outline for a dark background (slate grey) or a light one (indigo). */
enum pp_logo_variant { PP_LOGO_ON_DARK, PP_LOGO_ON_LIGHT };

/* The variant whose outline stands out more from bg. */
enum pp_logo_variant pp_logo_variant_for(pp_px bg);
/* The scale beside a title font text_h px high in a bar room px high: about the font's height, 1 at least. */
int pp_logo_scale(int text_h, int room);
/* Whether the logo's cell (i, j) is drawn, and its colour in variant v. */
int pp_logo_cell(int i, int j, enum pp_logo_variant v, pp_px *c);
/* The logo with its top left at (x, y), each cell s x s px. */
void pp_logo_draw(int x, int y, int s, enum pp_logo_variant v);

#endif
