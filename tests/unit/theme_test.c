/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: theme. */
#include "theme.h"
#include "unit.h"

/* WCAG relative luminance and contrast ratio, enough for a contrast check. */
static double lin(unsigned c) { double x = c / 255.0; return x <= 0.03928 ? x / 12.92 : __builtin_pow((x + 0.055) / 1.055, 2.4); }
static double lum(pp_px p) { return 0.2126 * lin((p >> 16) & 255) + 0.7152 * lin((p >> 8) & 255) + 0.0722 * lin(p & 255); }
static double contrast(pp_px a, pp_px b)
{
	double la = lum(a), lb = lum(b);
	return la > lb ? (la + 0.05) / (lb + 0.05) : (lb + 0.05) / (la + 0.05);
}

/* fg's contrast on both bg and bar of a palette, at least min; the failing pair printed. */
static int reads(const struct pp_palette *p, const char *what, pp_px fg, double min)
{
	double on_bg = contrast(fg, p->bg), on_bar = contrast(fg, p->bar);
	if (on_bg >= min && on_bar >= min) return 1;
	fprintf(stderr, "background %s: %s on bg %.2f, on bar %.2f, want %.1f\n", p->key, what, on_bg, on_bar, min);
	return 0;
}

/* c moved share percent of the way to white (light 0) or black (light 1), each channel rounded. */
static pp_px mix(pp_px c, int share, int light)
{
	pp_px out = 0;
	for (int sh = 0; sh <= 16; sh += 8) {
		double v = (c >> sh) & 255;
		v = light ? v - v * share / 100.0 : v + (255 - v) * share / 100.0;
		out |= (pp_px)(v + 0.5) << sh;
	}
	return out;
}

/* The share (0, 5, ... 100) that gives h from c, every channel within 1 of it; -1 when none does. */
static int share_of(pp_px c, pp_px h, int light)
{
	for (int s = 0; s <= 100; s += 5) {
		pp_px m = mix(c, s, light);
		int ok = 1;
		for (int sh = 0; sh <= 16; sh += 8) {
			int d = (int)((m >> sh) & 255) - (int)((h >> sh) & 255);
			if (d < -1 || d > 1) ok = 0;
		}
		if (ok) return s;
	}
	return -1;
}

void test_themes(void)
{
	for (int i = 0; i < PP_THEME_COUNT; i++) {
		for (int j = 0; j < i; j++) {
			CHECK(strcmp(pp_themes[i].key, pp_themes[j].key) != 0);
			CHECK(pp_themes[i].accent != pp_themes[j].accent);
		}
	}
	CHECK_EQ(pp_theme_accent(PP_THEME_COUNT), pp_themes[PP_THEME_DEFAULT].accent);
	CHECK_EQ(pp_theme_accent(-1), pp_themes[PP_THEME_DEFAULT].accent);
}

/* Every palette: every text colour reads on its background and bars at 4.5:1, every icon at 3:1, and each accent
 * works on it: the highlight with its text, and the hints' button names on the footer. */
void test_palettes(void)
{
	/* Charcoal, the default, is the menu's first look. */
	const struct pp_palette *d = &pp_palettes[PP_BG_DEFAULT];
	CHECK_STR(d->key, "charcoal");
	CHECK_EQ(d->bg, 0x101419); CHECK_EQ(d->bar, 0x1C232C); CHECK_EQ(d->text, 0xE8EAED); CHECK_EQ(d->dim, 0x8A94A0);
	CHECK_EQ(pp_pal, d);
	int light = 0;
	for (int b = 0; b < PP_BG_COUNT; b++) {
		const struct pp_palette *p = &pp_palettes[b];
		for (int j = 0; j < b; j++) CHECK(strcmp(p->key, pp_palettes[j].key) != 0);
		light += p->light;
		/* Light: dark text on a lighter screen; dark the other way round. The bars a step off the screen. */
		CHECK_EQ(p->light, lum(p->bg) > lum(p->text));
		CHECK(p->bar != p->bg && contrast(p->bar, p->bg) < 1.5);
		/* Text: titles, rows, values, hints' actions, warnings, "Connected", on the screen and on the bars and dialogs. */
		CHECK(reads(p, "text", p->text, 4.5));
		CHECK(reads(p, "dim", p->dim, 4.5));
		CHECK(reads(p, "warn", p->warn, 4.5));
		CHECK(reads(p, "charge", p->charge, 4.5));
		/* Icons on the title bar: the battery's frame and level (and the Wi-Fi fan, also on the screen in Wi-Fi's
		 * list), low and charging, the bolt over the empty part. */
		CHECK(reads(p, "batt", p->batt, 3));
		CHECK(contrast(p->low, p->bar) >= 3);
		CHECK(contrast(p->charge, p->bar) >= 3);
		CHECK(contrast(p->bolt, p->bar) >= 3);
		/* The thumb marks inactive things (scroll bars, rules, disabled values, a radio on but not connected): it
		 * stands off the screen and the bars as much as the default's does, and no more than the dim text. */
		CHECK(contrast(p->thumb, p->bg) >= 1.8 && contrast(p->thumb, p->bar) >= 1.8);
		CHECK(contrast(p->thumb, p->bg) < contrast(p->dim, p->bg));
		/* A key that is on: its label in sel_text. */
		CHECK(contrast(p->sel_text, p->toggle) >= 4.5);
		pp_palette_use(b);
		CHECK_EQ(pp_pal, p);
		for (int i = 0; i < PP_THEME_COUNT; i++) {
			const pp_px a = pp_themes[i].accent, h = p->hint[i];
			/* The highlight: its text at 4.5:1, the bar itself standing off the screen. */
			double sel = contrast(p->sel_text, a), on_bg = contrast(a, p->bg);
			if (sel < 4.5 || on_bg < 1.8)
				fprintf(stderr, "background %s, accent %s: text on it %.2f, on the screen %.2f\n", p->key, pp_themes[i].key, sel, on_bg);
			CHECK(sel >= 4.5);
			CHECK(on_bg >= 1.8);
			/* The hint tint: text on the footer bar (and the screen, the tab bar's) at 4.5:1; the accent mixed towards
			 * white on a dark palette, towards black on a light one, every channel by the same share (the same hue),
			 * at most half way (still the accent), and the smallest 5% step that gives 4.6:1. */
			CHECK(reads(p, pp_themes[i].key, h, 4.5));
			int s = share_of(a, h, p->light);
			if (s < 0 || s > 50) fprintf(stderr, "background %s, accent %s: hint %06X is no mix of %06X\n", p->key, pp_themes[i].key, h, a);
			CHECK(s >= 0 && s <= 50);
			if (s > 0) {
				pp_px less = mix(a, s - 5, p->light);
				double c = contrast(less, p->bg) < contrast(less, p->bar) ? contrast(less, p->bg) : contrast(less, p->bar);
				if (c >= 4.6) fprintf(stderr, "background %s, accent %s: %d%% would do\n", p->key, pp_themes[i].key, s - 5);
				CHECK(c < 4.6);
			}
			CHECK_EQ(pp_theme_hint(a), h);
			for (int j = 0; j < i; j++) CHECK(p->hint[i] != p->hint[j]);
		}
		/* Any other colour (the grey before the settings are read) stays as it is. */
		CHECK_EQ(pp_theme_hint(p->dim), p->dim);
	}
	CHECK_EQ(light, 3); /* three light, three dark */
	pp_palette_use(PP_BG_COUNT);
	CHECK_EQ(pp_pal, d);
	pp_palette_use(-1);
	CHECK_EQ(pp_pal, d);
}
