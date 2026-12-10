/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the screen's size, read when the display opens, the frame drawn at that
 * size (pp.h pp_screen, draw.h pp_frame) and the layout made for it (layout.h). */
#include <stdlib.h>

#include "draw.h"
#include "hdmi.h"
#include "layout.h"

/* Larger than any panel or TV mode a handheld drives; keeps w * h * 4 far from overflowing. */
#define SCREEN_MAX 4096

struct pp_screen pp_screen;
struct pp_screen pp_panel; /* pp_screen=WxH, set by main.c (pp.h); 0 x 0: no size known */
pp_px *pp_frame;

/* One side of pp_screen=WxH: 1 to 4 digits, no leading zero, lo to SCREEN_MAX; *end after it. -1 if not. */
static int side(const char *s, const char **end, int lo)
{
	int v = 0, n = 0;
	if (*s == '0') return -1;
	while (s[n] >= '0' && s[n] <= '9') {
		if (++n > 4) return -1;
		v = v * 10 + (s[n - 1] - '0');
	}
	if (!n || v < lo || v > SCREEN_MAX) return -1;
	*end = s + n;
	return v;
}

int pp_panel_parse(const char *s, int *w, int *h)
{
	const char *p;
	int pw = side(s, &p, 320);
	if (pw < 0 || *p != 'x') return -1;
	int ph = side(p + 1, &p, 240);
	if (ph < 0 || *p) return -1;
	*w = pw;
	*h = ph;
	return 0;
}

int pp_screen_set(int w, int h)
{
	if (pp_screen.w) return w == pp_screen.w && h == pp_screen.h ? 0 : -1;
	if (w <= 0 || h <= 0 || w > SCREEN_MAX || h > SCREEN_MAX) return -1;
	/* Zeroed pages, touched only as they are drawn: as the static frame was. */
	pp_frame = calloc((size_t)w * (size_t)h, sizeof *pp_frame);
	if (!pp_frame) return -1;
	pp_screen.w = w;
	pp_screen.h = h;
	pp_layout_set(w, h); /* once: drawing reads it, nothing lays out per frame */
	return 0;
}

/* The output changed (main.c, the TV or the panel again: hdmi.h): a frame of the new size, zeroed, and the layout for
 * it at the default style (the caller lays it out again for its text step, ui.h pp_ui_resized). The old frame goes. */
int pp_screen_resize(int w, int h)
{
	if (w <= 0 || h <= 0 || w > SCREEN_MAX || h > SCREEN_MAX) return -1;
	if (w == pp_screen.w && h == pp_screen.h) return 0;
	pp_px *f = calloc((size_t)w * (size_t)h, sizeof *f);
	if (!f) return -1;
	free(pp_frame);
	pp_frame = f;
	pp_screen.w = w;
	pp_screen.h = h;
	pp_layout_set(w, h);
	return 0;
}
