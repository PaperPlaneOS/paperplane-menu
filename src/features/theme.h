/* PaperPlane menu: accent colour presets. Pure: no I/O. GPL-2.0-only, see LICENSE.
 *
 * One setting, "Accent colour", drives every accent use: the list's highlight bar, the
 * Settings page's highlight, the selected cell of the systems grid, the rule along the
 * bottom of the title bar, and the button names in hints (hints.h), which take a lighter tint
 * of it. Everything else keeps the plain dark colours. */
#ifndef PP_THEME_H
#define PP_THEME_H

#include "pp.h"

struct pp_theme {
	const char *key;  /* in settings.txt: accent=<key> */
	const char *name; /* on the Settings page, in English (lang.h: pp_tr where drawn) */
	pp_px accent;     /* white text on it has a contrast of at least 4.5:1 (tests/unit/theme_test.c) */
	pp_px hint;       /* button names in hints: the accent mixed towards white, at least 4.5:1 on
	                   * the footer bar (tests/unit/theme_test.c) */
};

#define PP_THEME_COUNT 6
#define PP_THEME_DEFAULT 0 /* Blue: the highlight's default colour */
extern const struct pp_theme pp_themes[PP_THEME_COUNT];

/* The preset's colour; the default's for an index out of range. */
pp_px pp_theme_accent(int index);

/* The colour of button names in hints for an accent: its preset's tint; any other colour (the
 * grey used before the settings are read) as it is. */
pp_px pp_theme_hint(pp_px accent);

#endif
