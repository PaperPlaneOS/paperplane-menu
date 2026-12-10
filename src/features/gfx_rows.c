/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the Art Book Next screen's pixel loops in C and NEON, and the full-frame copy
 * (gfx_rows.h). */
#include <string.h>

#include "display.h"
#include "gfx_rows.h"
#include "turn.h"

/* The top byte of a pixel on the panel: the chip's (chip.h fb_alpha, as blit.c). */
#define TOP (pp_chip->fb_alpha)

static inline uint32_t div255(uint32_t t) { return (t + 128 + ((t + 128) >> 8)) >> 8; }

static inline uint32_t chan(uint32_t p, int k) { return (p >> (8 * k)) & 0xFF; }

void pp_row_over_c(uint32_t *d, const uint32_t *s, int n, unsigned op)
{
	for (int i = 0; i < n; i++) {
		uint32_t p = s[i];
		if (!p) continue;
		if (op != 255) {
			uint32_t q = 0;
			for (int k = 0; k < 4; k++) q |= div255(chan(p, k) * op) << (8 * k);
			p = q;
		}
		uint32_t ia = 255 - (p >> 24), dp = d[i], r = 0;
		for (int k = 0; k < 3; k++) r |= (chan(p, k) + div255(chan(dp, k) * ia)) << (8 * k);
		d[i] = r;
	}
}

void pp_row_over_dim_c(uint32_t *d, const uint32_t *s, int n, unsigned op, unsigned dim)
{
	for (int i = 0; i < n; i++) {
		uint32_t p = s[i];
		if (!p) continue;
		uint32_t q = p & 0xFF000000u;
		for (int k = 0; k < 3; k++) q |= div255(chan(p, k) * dim) << (8 * k);
		p = q;
		if (op != 255) {
			q = 0;
			for (int k = 0; k < 4; k++) q |= div255(chan(p, k) * op) << (8 * k);
			p = q;
		}
		uint32_t ia = 255 - (p >> 24), dp = d[i], r = 0;
		for (int k = 0; k < 3; k++) r |= (chan(p, k) + div255(chan(dp, k) * ia)) << (8 * k);
		d[i] = r;
	}
}

void pp_row_glyph_c(uint32_t *d, const uint8_t *cov, int n, uint32_t c, unsigned op)
{
	for (int i = 0; i < n; i++) {
		if (!cov[i]) continue;
		uint32_t a = op == 255 ? cov[i] : div255(cov[i] * op), ia = 255 - a, r = 0;
		for (int k = 0; k < 3; k++) r |= div255(chan(c, k) * a + chan(d[i], k) * ia) << (8 * k);
		d[i] = r;
	}
}

void pp_row_copy_c(uint32_t *d, const uint32_t *s, int n, uint32_t top)
{
	for (int i = 0; i < n; i++) d[i] = s[i] | top;
}

void pp_row_opaque_c(uint32_t *d, const uint32_t *s, int n)
{
	for (int i = 0; i < n; i++) d[i] = s[i] & 0xFFFFFFu;
}

void pp_row_rev_c(uint32_t *d, const uint32_t *s, int n, uint32_t top)
{
	for (int i = 0; i < n; i++) d[i] = s[n - 1 - i] | top;
}

void pp_row_mix_c(uint32_t *d, const uint32_t *a, const uint32_t *b, int n, unsigned k)
{
	const unsigned ik = 255 - k;
	for (int i = 0; i < n; i++) {
		const uint32_t pa = a[i], pb = b[i];
		uint32_t r = 0;
		for (int c = 0; c < 3; c++) r |= div255(chan(pa, c) * ik + chan(pb, c) * k) << (8 * c);
		d[i] = r;
	}
}

#ifdef PP_GFX_HAVE_NEON
#include <arm_neon.h>

/* (t + 128 + ((t + 128) >> 8)) >> 8 on eight 16-bit lanes, narrowed to bytes. */
static inline uint8x8_t div255n(uint16x8_t t) { return vraddhn_u16(t, vrshrq_n_u16(t, 8)); }

static const uint8_t ALPHA_IDX[16] = { 3, 3, 3, 3, 7, 7, 7, 7, 11, 11, 11, 11, 15, 15, 15, 15 };
static const uint8_t COV_IDX[16] = { 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3 };

static inline uint8x16_t mul255(uint8x16_t x, uint8x16_t y)
{
	return vcombine_u8(div255n(vmull_u8(vget_low_u8(x), vget_low_u8(y))), div255n(vmull_high_u8(x, y)));
}

void pp_row_over_neon(uint32_t *d, const uint32_t *s, int n, unsigned op)
{
	const uint8x16_t idx = vld1q_u8(ALPHA_IDX), opv = vdupq_n_u8((uint8_t)op);
	const uint32x4_t rgb = vdupq_n_u32(0x00FFFFFFu);
	int i = 0;
	for (; i + 4 <= n; i += 4) {
		uint8x16_t sv = vld1q_u8((const uint8_t *)(s + i));
		uint64x2_t z = vreinterpretq_u64_u8(sv);
		if ((vgetq_lane_u64(z, 0) | vgetq_lane_u64(z, 1)) == 0) continue; /* all transparent */
		if (op != 255) sv = mul255(sv, opv);
		uint8x16_t ia = vmvnq_u8(vqtbl1q_u8(sv, idx));
		uint8x16_t dv = vld1q_u8((const uint8_t *)(d + i));
		uint8x16_t r = vqaddq_u8(sv, mul255(dv, ia));
		vst1q_u32(d + i, vandq_u32(vreinterpretq_u32_u8(r), rgb));
	}
	if (i < n) pp_row_over_c(d + i, s + i, n - i, op);
}

void pp_row_over_dim_neon(uint32_t *d, const uint32_t *s, int n, unsigned op, unsigned dim)
{
	const uint8x16_t idx = vld1q_u8(ALPHA_IDX), opv = vdupq_n_u8((uint8_t)op);
	const uint8x16_t dimv = vreinterpretq_u8_u32(vdupq_n_u32(0xFF000000u | (dim & 255) * 0x010101u));
	const uint32x4_t rgb = vdupq_n_u32(0x00FFFFFFu);
	int i = 0;
	for (; i + 4 <= n; i += 4) {
		uint8x16_t sv = vld1q_u8((const uint8_t *)(s + i));
		uint64x2_t z = vreinterpretq_u64_u8(sv);
		if ((vgetq_lane_u64(z, 0) | vgetq_lane_u64(z, 1)) == 0) continue; /* all transparent */
		sv = mul255(sv, dimv); /* the alpha times 255: kept */
		if (op != 255) sv = mul255(sv, opv);
		uint8x16_t ia = vmvnq_u8(vqtbl1q_u8(sv, idx));
		uint8x16_t dv = vld1q_u8((const uint8_t *)(d + i));
		uint8x16_t r = vqaddq_u8(sv, mul255(dv, ia));
		vst1q_u32(d + i, vandq_u32(vreinterpretq_u32_u8(r), rgb));
	}
	if (i < n) pp_row_over_dim_c(d + i, s + i, n - i, op, dim);
}

void pp_row_glyph_neon(uint32_t *d, const uint8_t *cov, int n, uint32_t c, unsigned op)
{
	const uint8x16_t idx = vld1q_u8(COV_IDX), opv = vdupq_n_u8((uint8_t)op);
	const uint8x16_t cv = vreinterpretq_u8_u32(vdupq_n_u32(c));
	const uint32x4_t rgb = vdupq_n_u32(0x00FFFFFFu);
	int i = 0;
	for (; i + 4 <= n; i += 4) {
		uint32_t c4;
		memcpy(&c4, cov + i, 4);
		if (!c4) continue;
		uint8x16_t a = vqtbl1q_u8(vreinterpretq_u8_u32(vdupq_n_u32(c4)), idx);
		if (op != 255) a = mul255(a, opv);
		uint8x16_t ia = vmvnq_u8(a), dv = vld1q_u8((const uint8_t *)(d + i));
		uint16x8_t lo = vmlal_u8(vmull_u8(vget_low_u8(cv), vget_low_u8(a)), vget_low_u8(dv), vget_low_u8(ia));
		uint16x8_t hi = vmlal_high_u8(vmull_high_u8(cv, a), dv, ia);
		uint32x4_t r = vandq_u32(vreinterpretq_u32_u8(vcombine_u8(div255n(lo), div255n(hi))), rgb);
		/* a zero coverage keeps d as it is (the C path skips it): the same bytes, since div255(d*255) = d */
		vst1q_u32(d + i, r);
	}
	if (i < n) pp_row_glyph_c(d + i, cov + i, n - i, c, op);
}

void pp_row_copy_neon(uint32_t *d, const uint32_t *s, int n, uint32_t top)
{
	const uint32x4_t t = vdupq_n_u32(top);
	int i = 0;
	for (; i + 4 <= n; i += 4) vst1q_u32(d + i, vorrq_u32(vld1q_u32(s + i), t));
	for (; i < n; i++) d[i] = s[i] | top;
}

void pp_row_opaque_neon(uint32_t *d, const uint32_t *s, int n)
{
	const uint32x4_t rgb = vdupq_n_u32(0x00FFFFFFu);
	int i = 0;
	for (; i + 4 <= n; i += 4) vst1q_u32(d + i, vandq_u32(vld1q_u32(s + i), rgb));
	for (; i < n; i++) d[i] = s[i] & 0xFFFFFFu;
}

void pp_row_mix_neon(uint32_t *d, const uint32_t *a, const uint32_t *b, int n, unsigned k)
{
	const uint8x16_t kv = vdupq_n_u8((uint8_t)k), ikv = vdupq_n_u8((uint8_t)(255 - k));
	const uint32x4_t rgb = vdupq_n_u32(0x00FFFFFFu);
	int i = 0;
	for (; i + 4 <= n; i += 4) {
		const uint8x16_t av = vld1q_u8((const uint8_t *)(a + i)), bv = vld1q_u8((const uint8_t *)(b + i));
		const uint16x8_t lo = vmlal_u8(vmull_u8(vget_low_u8(av), vget_low_u8(ikv)), vget_low_u8(bv), vget_low_u8(kv));
		const uint16x8_t hi = vmlal_high_u8(vmull_high_u8(av, ikv), bv, kv);
		vst1q_u32(d + i, vandq_u32(vreinterpretq_u32_u8(vcombine_u8(div255n(lo), div255n(hi))), rgb));
	}
	if (i < n) pp_row_mix_c(d + i, a + i, b + i, n - i, k);
}

void pp_row_rev_neon(uint32_t *d, const uint32_t *s, int n, uint32_t top)
{
	const uint32x4_t t = vdupq_n_u32(top);
	int i = 0;
	for (; i + 4 <= n; i += 4) {
		uint32x4_t v = vrev64q_u32(vld1q_u32(s + n - 4 - i));
		vst1q_u32(d + i, vorrq_u32(vextq_u32(v, v, 2), t));
	}
	for (; i < n; i++) d[i] = s[n - 1 - i] | top;
}
#endif

void pp_blit_full(const struct pp_scanout *s, const pp_px *frame)
{
	const int W = pp_screen.w, H = pp_screen.h;
	if (s->turn) {
		pp_blit_turned(s, frame, 0, 0, W, H);
		return;
	}
	if (s->fmt != PP_FMT_XRGB8888) {
		pp_blit(s, frame, 0, H);
		return;
	}
	for (int row = 0; row < H; row++) {
		uint32_t *d = (uint32_t *)(s->base + (size_t)row * s->stride);
		if (s->rot180) pp_row_rev(d, frame + (size_t)(H - 1 - row) * W, W, TOP);
		else pp_row_copy(d, frame + (size_t)row * W, W, TOP);
	}
}
