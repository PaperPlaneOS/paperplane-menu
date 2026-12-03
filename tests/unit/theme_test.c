/* Unit tests: theme. GPL-2.0-only, see LICENSE. */
#include "theme.h"
#include "unit.h"

/* WCAG relative luminance, enough for a contrast check. */
static double lin(unsigned c) { double x = c / 255.0; return x <= 0.03928 ? x / 12.92 : __builtin_pow((x + 0.055) / 1.055, 2.4); }
static double lum(pp_px p) { return 0.2126 * lin((p >> 16) & 255) + 0.7152 * lin((p >> 8) & 255) + 0.0722 * lin(p & 255); }

void test_themes(void)
{
	for (int i = 0; i < PP_THEME_COUNT; i++) {
		double l = lum(pp_themes[i].accent);
		double white = 1.05 / (l + 0.05);              /* the selected text */
		double on_bg = (l + 0.05) / (lum(0x101419) + 0.05); /* the highlight against the background */
		if (white < 4.5 || on_bg < 1.8) fprintf(stderr, "preset %s: white %.2f, on background %.2f\n", pp_themes[i].key, white, on_bg);
		CHECK(white >= 4.5);
		CHECK(on_bg >= 1.8);
		/* The hint tint: text on the footer bar (and the darker background) at 4.5:1 or more; the
		 * accent mixed towards white, every channel by the same share (so the same hue), at most
		 * 40% of the way (still the accent, not near-white). */
		pp_px a = pp_themes[i].accent, h = pp_themes[i].hint;
		double hl = lum(h), on_bar = (hl + 0.05) / (lum(0x1C232C) + 0.05);
		if (on_bar < 4.5) fprintf(stderr, "preset %s: hint on the footer bar %.2f\n", pp_themes[i].key, on_bar);
		CHECK(on_bar >= 4.5);
		CHECK((hl + 0.05) / (lum(0x101419) + 0.05) >= 4.5);
		double share = -1;
		for (int sh = 0; sh <= 16; sh += 8) {
			int ca = (int)((a >> sh) & 255), ch = (int)((h >> sh) & 255);
			CHECK(ch >= ca);
			double p = (double)(ch - ca) / (255 - ca);
			if (share < 0) share = p;
			CHECK(p > share - 0.01 && p < share + 0.01);
		}
		CHECK(share >= 0.2 && share <= 0.4);
		CHECK_EQ(pp_theme_hint(a), h);
		for (int j = 0; j < i; j++) {
			CHECK(strcmp(pp_themes[i].key, pp_themes[j].key) != 0);
			CHECK(pp_themes[i].accent != pp_themes[j].accent);
			CHECK(pp_themes[i].hint != pp_themes[j].hint);
		}
	}
	/* Any other colour (the grey before the settings are read) stays as it is. */
	CHECK_EQ(pp_theme_hint(0x8A94A0), 0x8A94A0);
}
