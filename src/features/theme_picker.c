/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the first start's theme picker's previews (theme_picker.h). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "settings.h"
#include "theme_picker.h"
#include "themepack.h"

static struct pp_img g_pic[TPK_MAX], g_fit[TPK_MAX];
static int g_n;

int tpk_load(const char *dir, int w, int h, const int *views, int n, char *why, size_t whylen)
{
	char path[600], item_why[80];
	struct tp_pack p = { .fd = -1 };
	tpk_free();
	if (n < 1 || n > TPK_MAX) {
		snprintf(why, whylen, "%d themes", n);
		return -1;
	}
	snprintf(path, sizeof path, "%s/%dx%d.pack", dir, w, h);
	if (tp_open(&p, path, item_why, sizeof item_why)) {
		snprintf(why, whylen, "%dx%d.pack: %s", w, h, item_why);
		return -1;
	}
	for (int i = 0; i < n; i++) {
		const struct tp_item *it = tp_find(&p, pp_view_word(views[i]));
		uint8_t *b = it ? tp_read(&p, it) : NULL;
		if (b && pp_img_from(&g_pic[i], b, it->len)) memset(&g_pic[i], 0, sizeof g_pic[i]);
		free(b);
	}
	tp_close(&p);
	g_n = n;
	return 0;
}

const struct pp_img *tpk_picture(int i) { return i >= 0 && i < g_n && g_pic[i].px ? &g_pic[i] : NULL; }

void tpk_scale(const uint32_t *src, int sw, int sh, uint32_t *dst, int dw, int dh)
{
	for (int y = 0; y < dh; y++) {
		for (int x = 0; x < dw; x++) {
			uint32_t out = 0;
			for (int c = 0; c < 32; c += 8) {
				unsigned v;
				if (sw >= dw && sh >= dh) { /* the source pixels the target pixel covers, averaged */
					int x0 = x * sw / dw, x1 = (x + 1) * sw / dw, y0 = y * sh / dh, y1 = (y + 1) * sh / dh;
					if (x1 <= x0) x1 = x0 + 1;
					if (y1 <= y0) y1 = y0 + 1;
					unsigned long t = 0, k = 0;
					for (int yy = y0; yy < y1; yy++)
						for (int xx = x0; xx < x1; xx++, k++) t += src[(size_t)yy * sw + xx] >> c & 255;
					v = (unsigned)((t + k / 2) / k);
				} else { /* bilinear, pixel centres aligned, in 1/256 pixels */
					long fx = ((2L * x + 1) * sw * 256 / dw - 256) / 2, fy = ((2L * y + 1) * sh * 256 / dh - 256) / 2;
					if (fx < 0) fx = 0;
					if (fy < 0) fy = 0;
					int ix = (int)(fx >> 8), iy = (int)(fy >> 8), ax = (int)(fx & 255), ay = (int)(fy & 255);
					if (ix >= sw) ix = sw - 1;
					if (iy >= sh) iy = sh - 1;
					int ix1 = ix + 1 < sw ? ix + 1 : ix, iy1 = iy + 1 < sh ? iy + 1 : iy;
#define PX(xx, yy) (src[(size_t)(yy) * sw + (xx)] >> c & 255)
					unsigned top = PX(ix, iy) * (unsigned)(256 - ax) + PX(ix1, iy) * (unsigned)ax;
					unsigned bot = PX(ix, iy1) * (unsigned)(256 - ax) + PX(ix1, iy1) * (unsigned)ax;
#undef PX
					v = (top * (unsigned)(256 - ay) + bot * (unsigned)ay + 32768) >> 16;
				}
				out |= (uint32_t)v << c;
			}
			dst[(size_t)y * dw + x] = out;
		}
	}
}

const struct pp_img *tpk_fitted(int i, int w, int h)
{
	const struct pp_img *p = tpk_picture(i);
	if (!p || w < 1 || h < 1) return NULL;
	/* Inside w x h with the picture's shape: the smaller of the two ratios. */
	int fw = w, fh = (int)((long)p->h * w / p->w);
	if (fh > h) {
		fh = h;
		fw = (int)((long)p->w * h / p->h);
	}
	if (fw < 1) fw = 1;
	if (fh < 1) fh = 1;
	if (fw == p->w && fh == p->h) return p; /* the device's own size: as packed */
	struct pp_img *f = &g_fit[i];
	if (f->px && f->w == fw && f->h == fh) return f;
	pp_img_free(f);
	f->px = malloc((size_t)fw * fh * sizeof *f->px);
	f->span = malloc((size_t)fh * 2 * sizeof *f->span);
	if (!f->px || !f->span) {
		pp_img_free(f);
		return NULL;
	}
	f->w = fw;
	f->h = fh;
	tpk_scale(p->px, p->w, p->h, f->px, fw, fh);
	for (int y = 0; y < fh; y++) { /* opaque: every row whole */
		f->span[2 * y] = 0;
		f->span[2 * y + 1] = (int16_t)fw;
	}
	return f;
}

void tpk_free(void)
{
	for (int i = 0; i < TPK_MAX; i++) {
		pp_img_free(&g_pic[i]);
		pp_img_free(&g_fit[i]);
	}
	g_n = 0;
}
