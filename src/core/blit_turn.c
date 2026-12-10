/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the copy to a quarter-turned panel, a transpose. It writes bands of four memory rows in
 * ascending order, so write-combined memory sees four ascending streams, and transposes 4x4 tiles in registers. */
#include "chip.h"
#include "display.h"
#include "turn.h"

#include <string.h>

#if defined(__aarch64__)
#include <arm_neon.h>
#define PP_TURN_HAVE_NEON 1
#endif

int pp_turn_for(int mem_w, int mem_h, const char *orientation)
{
	if (!orientation || mem_h <= mem_w) return 0;
	if (!strcmp(orientation, PP_ORIENTATION_LEFT_UP)) return 270;
	if (!strcmp(orientation, PP_ORIENTATION_RIGHT_UP)) return 90;
	return 0;
}

static inline uint16_t to565(pp_px p)
{
	return (uint16_t)(((p >> 8) & 0xF800) | ((p >> 5) & 0x07E0) | ((p >> 3) & 0x001F));
}

static inline uint32_t swap_rb(pp_px p)
{
	return (p & 0x0000FF00u) | ((p & 0xFFu) << 16) | ((p >> 16) & 0xFFu);
}

static inline size_t src_of(int turn, int W, int H, int xm, int ym)
{
	return turn == 270 ? (size_t)xm * W + (size_t)(W - 1 - ym) : (size_t)(H - 1 - xm) * W + (size_t)ym;
}

/* Edges and the 16-bit and XBGR formats. */
static void pixels(const struct pp_scanout *s, const pp_px *frame, int W, int H, int xm0, int xm1, int ym0, int ym1,
                   uint32_t alpha)
{
	const int turn = s->turn;
	for (int ym = ym0; ym < ym1; ym++) {
		uint8_t *row = s->base + (size_t)ym * s->stride;
		for (int xm = xm0; xm < xm1; xm++) {
			pp_px p = frame[src_of(turn, W, H, xm, ym)];
			if (s->fmt == PP_FMT_XRGB8888) ((uint32_t *)row)[xm] = p | alpha;
			else if (s->fmt == PP_FMT_XBGR8888) ((uint32_t *)row)[xm] = swap_rb(p) | alpha;
			else ((uint16_t *)row)[xm] = to565(p);
		}
	}
}

static inline void tile_c(const struct pp_scanout *s, const pp_px *frame, int W, int H, int xm, int ym, uint32_t alpha)
{
	for (int i = 0; i < 4; i++) {
		uint32_t *d = (uint32_t *)(s->base + (size_t)(ym + i) * s->stride) + xm;
		for (int j = 0; j < 4; j++) d[j] = frame[src_of(s->turn, W, H, xm + j, ym + i)] | alpha;
	}
}

#ifdef PP_TURN_HAVE_NEON
/* At 270 memory row ym+i is lane 3-i of the four reads, at 90 lane i. */
static inline void tile_neon(const struct pp_scanout *s, const pp_px *frame, int W, int H, int xm, int ym,
                             uint32x4_t top)
{
	const pp_px *r[4];
	for (int k = 0; k < 4; k++)
		r[k] = s->turn == 270 ? frame + (size_t)(xm + k) * W + (size_t)(W - 4 - ym)
		                      : frame + (size_t)(H - 1 - xm - k) * W + (size_t)ym;
	uint32x4x2_t t01 = vtrnq_u32(vld1q_u32(r[0]), vld1q_u32(r[1]));
	uint32x4x2_t t23 = vtrnq_u32(vld1q_u32(r[2]), vld1q_u32(r[3]));
	uint32x4_t c[4] = {
		vcombine_u32(vget_low_u32(t01.val[0]), vget_low_u32(t23.val[0])),   /* lane 0 of the four reads */
		vcombine_u32(vget_low_u32(t01.val[1]), vget_low_u32(t23.val[1])),   /* lane 1 */
		vcombine_u32(vget_high_u32(t01.val[0]), vget_high_u32(t23.val[0])), /* lane 2 */
		vcombine_u32(vget_high_u32(t01.val[1]), vget_high_u32(t23.val[1])), /* lane 3 */
	};
	for (int i = 0; i < 4; i++) {
		uint32_t *d = (uint32_t *)(s->base + (size_t)(ym + i) * s->stride) + xm;
		vst1q_u32(d, vorrq_u32(c[s->turn == 270 ? 3 - i : i], top));
	}
}
#endif

void pp_turn_copy(const struct pp_scanout *s, const pp_px *frame, int W, int H, int x0, int y0, int x1, int y1,
                  uint32_t alpha, int neon)
{
	if (x0 < 0) x0 = 0;
	if (y0 < 0) y0 = 0;
	if (x1 > W) x1 = W;
	if (y1 > H) y1 = H;
	if (x0 >= x1 || y0 >= y1 || (s->turn != 90 && s->turn != 270)) return;
	int ym0, ym1, xm0, xm1;
	if (s->turn == 270) {
		ym0 = W - x1, ym1 = W - x0;
		xm0 = y0, xm1 = y1;
	} else {
		ym0 = x0, ym1 = x1;
		xm0 = H - y1, xm1 = H - y0;
	}
	if (s->fmt != PP_FMT_XRGB8888) {
		pixels(s, frame, W, H, xm0, xm1, ym0, ym1, alpha);
		return;
	}
	const int xt1 = xm0 + ((xm1 - xm0) & ~3); /* whole tiles: columns xm0..xt1-1 */
#ifdef PP_TURN_HAVE_NEON
	const uint32x4_t top = vdupq_n_u32(alpha);
#else
	neon = 0;
#endif
	int ym = ym0;
	for (; ym + 4 <= ym1; ym += 4) {
		for (int xm = xm0; xm < xt1; xm += 4) {
#ifdef PP_TURN_HAVE_NEON
			if (neon) {
				tile_neon(s, frame, W, H, xm, ym, top);
				continue;
			}
#endif
			tile_c(s, frame, W, H, xm, ym, alpha);
		}
		if (xt1 < xm1) pixels(s, frame, W, H, xt1, xm1, ym, ym + 4, alpha);
	}
	if (ym < ym1) pixels(s, frame, W, H, xm0, xm1, ym, ym1, alpha);
}

void pp_blit_turned(const struct pp_scanout *s, const pp_px *frame, int x0, int y0, int x1, int y1)
{
#if defined(PP_TURN_HAVE_NEON) && !defined(PP_HOST)
	const int neon = 1;
#else
	const int neon = 0; /* host build; the unit tests compare both paths */
#endif
	pp_turn_copy(s, frame, pp_screen.w, pp_screen.h, x0, y0, x1, y1, pp_chip->fb_alpha, neon);
}
