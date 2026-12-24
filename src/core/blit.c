/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: frame to scanout copy, with the panel's 180 degree mount.
 *
 * Orientation: on this device the
 * scanout buffer's row 0 holds the logical bottom of the picture, and fbcon
 * runs with fbcon=rotate:2. So logical (x, y) is memory (W-1-x, H-1-y).
 *
 * Destination addresses always ascend, which suits write-combined memory. */
#include <stddef.h>
#include <string.h>

#include "display.h"
#include "resume.h"
#include "turn.h"

/* The top byte of a 32-bit pixel: the chip's (chip.h fb_alpha: 0 on the RK3326), read once a call into a local
 * named alpha, so the loops keep it in a register. */
#define OPAQUE(p) ((p) | alpha)

static inline uint16_t to565(pp_px p)
{
	return (uint16_t)(((p >> 8) & 0xF800) | ((p >> 5) & 0x07E0) | ((p >> 3) & 0x001F));
}

static inline uint32_t swap_rb(pp_px p)
{
	return (p & 0x0000FF00u) | ((p & 0xFFu) << 16) | ((p >> 16) & 0xFFu);
}

/* One row of XRGB8888. Inlined twice in pp_blit: with the width a constant 720 (the A10 Mini V4's and the RG SP's
 * panels), it compiles to a fixed-width loop; any other width takes the same copy with the width read at run
 * time. */
static inline __attribute__((always_inline)) void row_xrgb(uint32_t *d, const pp_px *src, int w, int rot180, uint32_t alpha)
{
	if (rot180) {
		for (int x = 0; x < w; x++) d[x] = OPAQUE(src[w - 1 - x]);
	} else {
		for (int x = 0; x < w; x++) d[x] = OPAQUE(src[x]);
	}
}

void pp_blit(const struct pp_scanout *s, const pp_px *frame, int y0, int y1)
{
	if (s->turn) {
		pp_blit_turned(s, frame, 0, y0, pp_screen.w, y1);
		return;
	}
	const int W = pp_screen.w, H = pp_screen.h; /* locals: a store to scanout memory could be an int's */
	const uint32_t alpha = pp_chip->fb_alpha;
	if (y0 < 0) y0 = 0;
	if (y1 > H) y1 = H;
	if (y0 >= y1) return;

	int first_row = s->rot180 ? H - y1 : y0;
	int last_row = s->rot180 ? H - 1 - y0 : y1 - 1;

	for (int row = first_row; row <= last_row; row++) {
		uint8_t *dst = s->base + (size_t)row * s->stride;
		int y = s->rot180 ? H - 1 - row : row;
		const pp_px *src = frame + (size_t)y * W;

		if (s->fmt == PP_FMT_XRGB8888) {
			if (W == 720) row_xrgb((uint32_t *)dst, src, 720, s->rot180, alpha);
			else row_xrgb((uint32_t *)dst, src, W, s->rot180, alpha);
		} else if (s->fmt == PP_FMT_XBGR8888) {
			uint32_t *d = (uint32_t *)dst;
			for (int x = 0; x < W; x++)
				d[x] = OPAQUE(swap_rb(src[s->rot180 ? W - 1 - x : x]));
		} else {
			uint16_t *d = (uint16_t *)dst;
			for (int x = 0; x < W; x++)
				d[x] = to565(src[s->rot180 ? W - 1 - x : x]);
		}
	}
}

/* Only the columns x0..x1-1 of rows y0..y1-1: a video frame in the art area, without
 * rewriting the list beside it. Same rotation and formats as pp_blit. */
void pp_blit_rect(const struct pp_scanout *s, const pp_px *frame, int x0, int y0, int x1, int y1)
{
	if (s->turn) {
		pp_blit_turned(s, frame, x0, y0, x1, y1);
		return;
	}
	const int W = pp_screen.w, H = pp_screen.h;
	const uint32_t alpha = pp_chip->fb_alpha;
	if (x0 < 0) x0 = 0;
	if (y0 < 0) y0 = 0;
	if (x1 > W) x1 = W;
	if (y1 > H) y1 = H;
	if (x0 >= x1 || y0 >= y1) return;
	int first_row = s->rot180 ? H - y1 : y0;
	int last_row = s->rot180 ? H - 1 - y0 : y1 - 1;
	int c0 = s->rot180 ? W - x1 : x0, c1 = s->rot180 ? W - x0 : x1; /* memory columns c0..c1-1 */
	for (int row = first_row; row <= last_row; row++) {
		uint8_t *dst = s->base + (size_t)row * s->stride;
		int y = s->rot180 ? H - 1 - row : row;
		const pp_px *src = frame + (size_t)y * W;
		for (int c = c0; c < c1; c++) {
			pp_px p = src[s->rot180 ? W - 1 - c : c];
			if (s->fmt == PP_FMT_XRGB8888) ((uint32_t *)dst)[c] = OPAQUE(p);
			else if (s->fmt == PP_FMT_XBGR8888) ((uint32_t *)dst)[c] = OPAQUE(swap_rb(p));
			else ((uint16_t *)dst)[c] = to565(p);
		}
	}
}

void pp_unblit_565(const struct pp_scanout *s, uint16_t *out, int W, int H)
{
	const ptrdiff_t px = s->fmt == PP_FMT_RGB565 ? 2 : 4, line = (ptrdiff_t)s->stride;
	for (int y = 0; y < H; y++, out += W) {
		/* turn.h: the memory pixel that shows frame pixel (0, y), and the step to the next one along the row. */
		const uint8_t *p = s->base + y * line;
		ptrdiff_t step = px;
		if (s->turn == 270) { p = s->base + (W - 1) * line + y * px; step = -line; }
		else if (s->turn == 90) { p = s->base + (H - 1 - y) * px; step = line; }
		else if (s->rot180) { p = s->base + (H - 1 - y) * line + (W - 1) * px; step = -px; }
		if (px == 2) {
			for (int x = 0; x < W; x++, p += step) out[x] = *(const uint16_t *)(const void *)p;
			continue;
		}
		for (int x = 0; x < W; x++, p += step) out[x] = to565(*(const pp_px *)(const void *)p);
	}
}

void pp_picture_bars(const uint16_t *px, int W, int H, int *x, int *y, int *w, int *h)
{
	int top = 0, left = 0;
#define DARK(c, r) (!px[(size_t)(r) * (size_t)W + (size_t)(c)])
	for (; top < H / 2; top++) {
		int c = 0;
		while (c < W && DARK(c, top) && DARK(c, H - 1 - top)) c++;
		if (c < W) break;
	}
	for (; left < W / 2; left++) {
		int r = 0;
		while (r < H && DARK(left, r) && DARK(W - 1 - left, r)) r++;
		if (r < H) break;
	}
#undef DARK
	const int kx = (W - *w) / 2, ky = (H - *h) / 2;
	if (*w > 0 && *h > 0 && kx >= 0 && ky >= 0 && kx <= left && ky <= top) {
		left = kx;
		top = ky;
	} else if (top && left) { /* a scaled picture reaches two of the screen's sides: this one is a dark scene */
		left = top = 0;
	}
	if (top > H / 4) top = 0;
	if (left > W / 4) left = 0;
	*x = left;
	*y = top;
	*w = W - 2 * left;
	*h = H - 2 * top;
}

void pp_picture_crop(uint16_t *px, int W, int H, struct pp_resume_screen *pic)
{
	int x, y, w = pic->shown_w, h = pic->shown_h;
	pp_picture_bars(px, W, H, &x, &y, &w, &h);
	for (int r = 0; r < h; r++) memmove(px + (size_t)r * (size_t)w, px + (size_t)(y + r) * (size_t)W + x, (size_t)w * 2);
	*pic = (struct pp_resume_screen){ .w = w, .h = h, .shown_w = w, .shown_h = h, .scr_w = W, .scr_h = H, .px = px };
}
