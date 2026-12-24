/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: a home cart with its game's label (homelabel.h). */
#include <stdlib.h>
#include <string.h>

#include "homelabel.h"
#include "shelfv.h"

/* s over d, both premultiplied 0xAARRGGBB. */
static uint32_t over_px(uint32_t d, uint32_t s)
{
	const uint32_t sa = s >> 24;
	if (sa == 255 || !d) return s;
	if (!sa && !(s & 0xFFFFFFu)) return d;
	const uint32_t k = 255 - sa;
	uint32_t out = 0;
	for (int sh = 0; sh < 32; sh += 8) {
		uint32_t c = ((s >> sh) & 255) + (((d >> sh) & 255) * k + 127) / 255;
		out |= (c > 255 ? 255 : c) << sh;
	}
	return out;
}

/* img over the canvas at (x, y), clipped. */
static void put(struct pp_img *cv, const struct pp_img *img, int x, int y)
{
	for (int r = 0; r < img->h; r++) {
		const int cy = y + r;
		if (cy < 0 || cy >= cv->h) continue;
		const uint32_t *s = img->px + (size_t)r * img->w;
		uint32_t *d = cv->px + (size_t)cy * cv->w;
		for (int c = 0; c < img->w; c++) {
			const int cx = x + c;
			if (cx >= 0 && cx < cv->w) d[cx] = over_px(d[cx], s[c]);
		}
	}
}

/* Each row's span of pixels drawn at all, for pp_img_over. */
static int spans(struct pp_img *img)
{
	img->span = malloc((size_t)img->h * 2 * sizeof *img->span);
	if (!img->span) return -1;
	img->opaque = 1;
	for (int y = 0; y < img->h; y++) {
		const uint32_t *row = img->px + (size_t)y * img->w;
		int lo = 0, hi = img->w;
		while (lo < hi && !row[lo]) lo++;
		while (hi > lo && !row[hi - 1]) hi--;
		img->span[2 * y] = (int16_t)lo;
		img->span[2 * y + 1] = (int16_t)hi;
		for (int x = 0; x < img->w && img->opaque; x++)
			if ((row[x] >> 24) != 255) img->opaque = 0;
	}
	return 0;
}

/* The cart (canvas) fitted into w x h, centred, the rest clear. */
static int fit_into(const struct pp_img *cart, int w, int h, struct pp_img *out)
{
	memset(out, 0, sizeof *out);
	if (w < 1 || h < 1) return -1;
	int dw = w, dh = (int)(((int64_t)cart->h * w * 2 + cart->w) / (2 * cart->w));
	if (dh > h) {
		dh = h;
		dw = (int)(((int64_t)cart->w * h * 2 + cart->h) / (2 * cart->h));
	}
	if (dw < 1) dw = 1;
	if (dh < 1) dh = 1;
	struct pp_img scaled;
	if (pp_img_scale(cart, dw, dh, 0, &scaled)) return -1;
	out->w = w;
	out->h = h;
	out->px = calloc((size_t)w * (size_t)h, sizeof *out->px);
	if (!out->px) {
		pp_img_free(&scaled);
		return -1;
	}
	const int x0 = (w - dw) / 2, y0 = (h - dh) / 2;
	for (int y = 0; y < dh; y++) memcpy(out->px + (size_t)(y0 + y) * w + x0, scaled.px + (size_t)y * dw, (size_t)dw * 4);
	pp_img_free(&scaled);
	if (spans(out)) {
		pp_img_free(out);
		return -1;
	}
	pp_img_core(out);
	return 0;
}

int hl_compose(const struct hl_parts *p, const struct pp_img *cover, int fit, int anchor, struct pp_img *small,
               struct pp_img *big)
{
	memset(small, 0, sizeof *small);
	memset(big, 0, sizeof *big);
	const int bare = !cover && p->frame && p->frame->px;
	if (!bare && (!cover || !cover->px)) return -1;
	struct pp_img cv;
	memset(&cv, 0, sizeof cv);
	if (p->frame && p->frame->px) cv.w = p->frame->w, cv.h = p->frame->h;
	else if (p->natural) cv.w = cover->w, cv.h = cover->h;
	else cv.w = p->win_w, cv.h = p->win_h;
	if (cv.w < 1 || cv.h < 1) return -1;
	cv.px = calloc((size_t)cv.w * (size_t)cv.h, sizeof *cv.px);
	if (!cv.px) return -1;
	if (p->frame && p->frame->px) memcpy(cv.px, p->frame->px, (size_t)cv.w * (size_t)cv.h * 4);
	/* The cover in its window, as the Shelf's draw_cover_in: contain placed by the anchor (what is under it showing),
	 * fit centred over the panel colour, fill and natural exactly. */
	const int wx = p->frame ? p->win_x : 0, wy = p->frame ? p->win_y : 0;
	const int ww = p->natural && !p->frame ? cover->w : p->win_w, wh = p->natural && !p->frame ? cover->h : p->win_h;
	if (bare) {
		/* the frame's own label area */
	} else if (fit == SHF_FIT_CONTAIN && cover->w <= ww && cover->h <= wh) {
		put(&cv, cover, wx + (ww - cover->w) / 2, anchor == SHF_ANCHOR_TOP ? wy : wy + (wh - cover->h) / 2);
	} else if (fit == SHF_FIT_FIT || cover->w != ww || cover->h != wh) {
		const uint32_t panel = 0xFF000000u | (p->panel & 0xFFFFFFu);
		for (int y = wy < 0 ? 0 : wy; y < wy + wh && y < cv.h; y++)
			for (int x = wx < 0 ? 0 : wx; x < wx + ww && x < cv.w; x++) cv.px[(size_t)y * cv.w + x] = panel;
		put(&cv, cover, wx + (ww - cover->w) / 2, wy + (wh - cover->h) / 2);
	} else {
		put(&cv, cover, wx, wy);
	}
	if (p->overlay && p->overlay->px) put(&cv, p->overlay, 0, 0);
	if (p->upright && p->upright->px) put(&cv, p->upright, p->up_x, p->up_y);
	int rc = fit_into(&cv, p->w, p->h, small) || fit_into(&cv, p->sel_w, p->sel_h, big) ? -1 : 0;
	free(cv.px);
	if (rc) {
		pp_img_free(small);
		pp_img_free(big);
	}
	return rc;
}
