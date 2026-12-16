/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the Art Book Next screen's pixel loops (gfx.c), one row at a time, in plain C and
 * in NEON (aarch64), and the full-frame copy to the panel its moving frames use.
 * The C and NEON versions give the same bytes: weights are 0..255 and every product is
 * divided by 255 with the same rounding, (t + 128 + ((t + 128) >> 8)) >> 8. Results keep the frame's
 * top byte at 0. pp_row_* is NEON on an aarch64 device build and C elsewhere (the host build, or
 * PP_GFX_C). */
#ifndef PP_GFX_ROWS_H
#define PP_GFX_ROWS_H

#include <stdint.h>

#include "pp.h"

/* d = s*op/255 over d; s premultiplied 0xAARRGGBB, op 0..255. */
void pp_row_over_c(uint32_t *d, const uint32_t *s, int n, unsigned op);
/* d = s with its colour times dim/255 (its alpha kept), times op/255, over d: a picture darkened and faded at once. */
void pp_row_over_dim_c(uint32_t *d, const uint32_t *s, int n, unsigned op, unsigned dim);
/* d = colour c at coverage cov*op/255 over d. */
void pp_row_glyph_c(uint32_t *d, const uint8_t *cov, int n, uint32_t c, unsigned op);
/* d[i] = s[i] | top, or s[n-1-i] | top (rev): a row to the panel, as blit.c copies it. */
void pp_row_copy_c(uint32_t *d, const uint32_t *s, int n, uint32_t top);
void pp_row_rev_c(uint32_t *d, const uint32_t *s, int n, uint32_t top);
/* d[i] = s[i] without its top byte: whole pixels of a picture into the frame (the same as pp_row_over with alpha 255). */
void pp_row_opaque_c(uint32_t *d, const uint32_t *s, int n);
/* d[i] = a[i] and b[i] mixed, b at k/255 (each channel (a (255 - k) + b k) / 255, rounded as above), top byte 0: one row
 * of a cross-fade between two opaque pictures. d may be a or b. */
void pp_row_mix_c(uint32_t *d, const uint32_t *a, const uint32_t *b, int n, unsigned k);

#if defined(__aarch64__)
#define PP_GFX_HAVE_NEON 1
void pp_row_over_neon(uint32_t *d, const uint32_t *s, int n, unsigned op);
void pp_row_over_dim_neon(uint32_t *d, const uint32_t *s, int n, unsigned op, unsigned dim);
void pp_row_glyph_neon(uint32_t *d, const uint8_t *cov, int n, uint32_t c, unsigned op);
void pp_row_copy_neon(uint32_t *d, const uint32_t *s, int n, uint32_t top);
void pp_row_rev_neon(uint32_t *d, const uint32_t *s, int n, uint32_t top);
void pp_row_opaque_neon(uint32_t *d, const uint32_t *s, int n);
void pp_row_mix_neon(uint32_t *d, const uint32_t *a, const uint32_t *b, int n, unsigned k);
#endif

#if defined(PP_GFX_HAVE_NEON) && !defined(PP_HOST) && !defined(PP_GFX_C)
#define pp_row_over pp_row_over_neon
#define pp_row_over_dim pp_row_over_dim_neon
#define pp_row_glyph pp_row_glyph_neon
#define pp_row_copy pp_row_copy_neon
#define pp_row_rev pp_row_rev_neon
#define pp_row_opaque pp_row_opaque_neon
#define pp_row_mix pp_row_mix_neon
#else
#define pp_row_over pp_row_over_c
#define pp_row_over_dim pp_row_over_dim_c
#define pp_row_glyph pp_row_glyph_c
#define pp_row_copy pp_row_copy_c
#define pp_row_rev pp_row_rev_c
#define pp_row_opaque pp_row_opaque_c
#define pp_row_mix pp_row_mix_c
#endif

/* The whole frame to the panel, as pp_blit(s, frame, 0, pp_screen.h) writes it (display.h: the same
 * bytes), XRGB8888 through the row loops above, any other format through pp_blit. For the frames of a
 * move on the Art Book Next screen, where every row changes. */
struct pp_scanout;
void pp_blit_full(const struct pp_scanout *s, const pp_px *frame);

#endif
