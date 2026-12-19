/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the paper plane logo (logo.h). */
#include <math.h>

#include "draw.h"
#include "logo.h"

#define OUTLINE_ON_DARK  0x8B95A5u
#define OUTLINE_ON_LIGHT 0x2B1A55u

/* o outline, w paper, f the fold, s sparkles. */
static const char g_logo[PP_LOGO_H][PP_LOGO_W + 1] = {
	"...............oooo",
	".............oowwwo",
	"..........ooowwwfoo",
	".......ooowwwwwfwo.",
	"....ooowwwwwwffwwo.",
	"..oowwwwwwwfffwwo..",
	".owwwwwwwwfffwwwo..",
	".owwwwwwfffwwwwo...",
	"..oowwffffwwwwwo...",
	"....oofffwwwwwo....",
	".....offwwwwwwo....",
	".s...offoowwwo.....",
	"s.s..ofo..owwo.....",
	".s...oo....oo......",
	"...................",
	"...s...............",
	".s.................",
};

/* WCAG relative luminance. */
static double lum(pp_px c)
{
	double v[3];
	for (int k = 0; k < 3; k++) {
		double x = (double)((c >> (16 - 8 * k)) & 0xFF) / 255.0;
		v[k] = x <= 0.04045 ? x / 12.92 : pow((x + 0.055) / 1.055, 2.4);
	}
	return 0.2126 * v[0] + 0.7152 * v[1] + 0.0722 * v[2];
}

static double contrast(double a, double b) { return a > b ? (a + 0.05) / (b + 0.05) : (b + 0.05) / (a + 0.05); }

enum pp_logo_variant pp_logo_variant_for(pp_px bg)
{
	const double l = lum(bg);
	return contrast(l, lum(OUTLINE_ON_LIGHT)) > contrast(l, lum(OUTLINE_ON_DARK)) ? PP_LOGO_ON_LIGHT : PP_LOGO_ON_DARK;
}

int pp_logo_scale(int text_h, int room)
{
	int s = (text_h + PP_LOGO_H / 2) / PP_LOGO_H;
	while (s > 1 && PP_LOGO_H * s > room - 4) s--; /* 2 px clear above and below */
	return s < 1 ? 1 : s;
}

int pp_logo_cell(int i, int j, enum pp_logo_variant v, pp_px *c)
{
	if (i < 0 || i >= PP_LOGO_W || j < 0 || j >= PP_LOGO_H) return 0;
	switch (g_logo[j][i]) {
	case 'o': *c = v == PP_LOGO_ON_LIGHT ? OUTLINE_ON_LIGHT : OUTLINE_ON_DARK; return 1;
	case 'w': *c = 0xFFFFFFu; return 1;
	case 'f': *c = 0xFF7921u; return 1;
	case 's': *c = 0xFFB807u; return 1;
	default: return 0;
	}
}

void pp_logo_draw(int x, int y, int s, enum pp_logo_variant v)
{
	for (int j = 0; j < PP_LOGO_H; j++)
		for (int i = 0; i < PP_LOGO_W;) {
			pp_px c, d;
			if (!pp_logo_cell(i, j, v, &c)) {
				i++;
				continue;
			}
			int n = 1;
			while (pp_logo_cell(i + n, j, v, &d) && d == c) n++;
			pp_fill(x + i * s, y + j * s, n * s, s, c);
			i += n;
		}
}
