/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane theme converter: pictures. Decoded into premultiplied 0xAARRGGBB, scaled in integer maths only (so the
 * bytes are the same on any machine), and written as the menu's picture item (src/features/gfx.h, PPIMGZ1):
 * 8-byte magic "PPIMGZ1\0", u32 width, u32 height, u32 compressed bytes, then one LZ4 block (LZ4 HC, level 12) of the
 * pixels, little-endian. */
#ifndef TC_IMG_H
#define TC_IMG_H

#include <stddef.h>
#include <stdint.h>

struct tc_img {
	int w, h;
	uint32_t *px; /* premultiplied 0xAARRGGBB */
};

/* The largest side the converter takes from a source picture (DESIGN 8.3: 4096 x 4096). */
#define TC_IMG_MAX_SIDE 4096

/* A PNG (8-bit or less a channel) or baseline JPEG in memory, premultiplied. 0, or -1 with why set. */
int tc_img_decode(const uint8_t *buf, size_t len, struct tc_img *out, char *why, size_t whylen);
void tc_img_free(struct tc_img *img);
int tc_img_alloc(struct tc_img *img, int w, int h);

/* The size of a w x h picture fitted inside mw x mh with its shape kept (larger or smaller), each side rounded to the
 * nearest pixel and at least 1. */
void tc_img_fit(int w, int h, int mw, int mh, int *dw, int *dh);
/* The rectangle (x, y, w, h) of src that is the largest centred crop of dw:dh's shape. */
void tc_img_cover_rect(int w, int h, int dw, int dh, int *x, int *y, int *cw, int *ch);
/* The crop (sx, sy, sw, sh) of src scaled to dw x dh into dst: an area average of the source pixels a target pixel
 * covers going down, bilinear going up (either side larger), nearest (centre sample) when nearest is set; all in
 * premultiplied space. 0, or -1 (no memory). */
int tc_img_scale(const struct tc_img *src, int sx, int sy, int sw, int sh, int dw, int dh, int nearest, struct tc_img *dst);
/* Every channel multiplied by amul/255 (an overall opacity), colours kept at most the alpha. */
void tc_img_amul(struct tc_img *img, int amul);
/* Made opaque over the colour bg (0xRRGGBB), then mixed towards bg by dim millionths. */
void tc_img_flatten(struct tc_img *img, uint32_t bg, int dim);
/* A copy of src, w x h. */
int tc_img_copy(const struct tc_img *src, struct tc_img *dst);

/* The PPIMGZ1 bytes (malloc'd, *len of them), or NULL: tc_img_pack of tc_img_raw. */
uint8_t *tc_img_encode(const struct tc_img *img, size_t *len);
/* The picture's pixels as PPIMGZ1 holds them before compression, little-endian (malloc'd, w x h x 4 bytes), or NULL. */
uint8_t *tc_img_raw(const struct tc_img *img);
/* Those pixels of a w x h picture compressed into PPIMGZ1 bytes (malloc'd, *len of them), or NULL. */
uint8_t *tc_img_pack(const uint8_t *raw, int w, int h, size_t *len);

/* LZ4 HC level 12 of n bytes: a malloc'd block, *zn bytes, or NULL. */
char *tc_lz4(const void *src, int n, int *zn);

#endif
