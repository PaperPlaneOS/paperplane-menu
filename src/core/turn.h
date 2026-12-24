/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: a panel mounted a quarter turn. The menu draws a landscape frame and the copy turns it into the
 * portrait scanout memory. The turn is the kernel command line's pp_rotate=90 or 270 for the first frame, else the
 * connector's "panel orientation", for a portrait panel only.
 *
 * 270 (Left Side Up): memory (xm, ym) shows frame (W-1-ym, xm).
 * 90 (Right Side Up): memory (xm, ym) shows frame (ym, H-1-xm). */
#ifndef PP_TURN_H
#define PP_TURN_H

#include <stdint.h>

#include "pp.h"

#define PP_ORIENTATION_LEFT_UP  "Left Side Up"
#define PP_ORIENTATION_RIGHT_UP "Right Side Up"

int pp_turn_for(int mem_w, int mem_h, const char *orientation);

/* neon selects the NEON tiles where the build has them; both paths give the same bytes. */
struct pp_scanout;
void pp_turn_copy(const struct pp_scanout *s, const pp_px *frame, int W, int H, int x0, int y0, int x1, int y1,
                  uint32_t alpha, int neon);
void pp_blit_turned(const struct pp_scanout *s, const pp_px *frame, int x0, int y0, int x1, int y1);

#endif
