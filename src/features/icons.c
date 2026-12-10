/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: system icons. */
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "draw.h"
#include "icons.h"
#include "icons_data.h"

#if PP_ICON_SIZE != PP_ICON_PX
#error "src/features/icons_data.h does not match PP_ICON_PX: run art/icons/icons.py"
#endif
_Static_assert(sizeof (int[]){ PP_ICON_SIZES } / sizeof (int) == PP_ICON_SETS,
               "src/features/icons_data.h does not match PP_ICON_SIZES: run art/icons/icons.py");

/* Zero, and so not in the file and not in memory until written: bss. An icon's sets one after
 * another (pp_icon_sets[].at); only a set that is drawn is ever written. */
static uint8_t g_px[PP_ICON_COUNT][PP_ICON_ALL_PIXELS];
static signed char g_state[PP_ICON_SETS][PP_ICON_COUNT]; /* [set][icon]: 0 not yet, 1 decoded, -1 damaged */
static unsigned g_decoded, g_decode_us;

static uint64_t now_us(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

static int decode(const struct pp_icon_rle *src, uint8_t *out, size_t pixels)
{
	uint64_t t0 = now_us();
	const uint8_t *p = src->rle, *end = p + src->len;
	size_t at = 0;
	for (; p < end; p++) {
		size_t run = (size_t)(*p >> 4) + 1;
		uint8_t v = (uint8_t)((*p & 15) * 17);
		if (at + run > pixels) return -1;
		memset(&out[at], v, run);
		at += run;
	}
	g_decoded++;
	g_decode_us += (unsigned)(now_us() - t0);
	return at == pixels ? 1 : -1;
}

static const uint8_t *by_index(int set, int i)
{
	const struct pp_icon_set *ps = &pp_icon_sets[set];
	uint8_t *out = g_px[i] + ps->at;
	if (!g_state[set][i])
		g_state[set][i] = (signed char)decode(&ps->src[i], out, (size_t)ps->px * ps->px);
	return g_state[set][i] > 0 ? out : NULL;
}

const uint8_t *pp_icon_get_px(const char *key, int px)
{
	int set = 0;
	while (set < PP_ICON_SETS && pp_icon_sets[set].px != px) set++;
	if (set == PP_ICON_SETS) return NULL;
#ifdef PP_HOST
	/* Host tests: as if this system had no icon. */
	const char *none = getenv("PP_TEST_NO_ICON");
	if (none && !strcmp(none, key)) return NULL;
#endif
	for (int i = 0; i < PP_ICON_COUNT; i++) {
		if (!strcmp(pp_icon_sets[set].src[i].key, key)) return by_index(set, i);
	}
	return NULL;
}

const uint8_t *pp_icon_get(const char *key)
{
	return pp_icon_get_px(key, PP_ICON_PX);
}

const uint8_t *pp_icon_fallback_px(int px)
{
	static uint8_t blank[PP_ICON_MAX_SIZE * PP_ICON_MAX_SIZE]; /* bss, never written */
	const uint8_t *a = pp_icon_get_px("_fallback", px);
	return a ? a : blank;
}

const uint8_t *pp_icon_fallback(void)
{
	return pp_icon_fallback_px(PP_ICON_PX);
}

void pp_icon_draw(const uint8_t *alpha, int x, int y, pp_px c)
{
	pp_icon_draw_px(alpha, PP_ICON_PX, x, y, c);
}

void pp_icon_draw_px(const uint8_t *alpha, int px, int x, int y, pp_px c)
{
	const int W = pp_screen.w; /* a local: a store to the frame could otherwise be an int's */
	if (px < 1 || x < 0 || y < 0 || x + px > W || y + px > pp_screen.h) return;
	unsigned cr = (c >> 16) & 0xFF, cg = (c >> 8) & 0xFF, cb = c & 0xFF;
	for (int r = 0; r < px; r++) {
		const uint8_t *a = alpha + (size_t)r * px;
		pp_px *d = pp_frame + (size_t)(y + r) * W + x;
		for (int k = 0; k < px; k++) {
			unsigned v = a[k];
			if (!v) continue;
			if (v == 255) { d[k] = c; continue; }
			unsigned u = 255 - v;
			pp_px q = d[k];
			unsigned rr = (cr * v + ((q >> 16) & 0xFF) * u + 127) / 255;
			unsigned gg = (cg * v + ((q >> 8) & 0xFF) * u + 127) / 255;
			unsigned bb = (cb * v + (q & 0xFF) * u + 127) / 255;
			d[k] = (rr << 16) | (gg << 8) | bb;
		}
	}
}

unsigned pp_icon_decoded(unsigned *us)
{
	if (us) *us = g_decode_us;
	return g_decoded;
}
