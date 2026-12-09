/* PaperPlane menu: accent colour presets. GPL-2.0-only, see LICENSE. */
#include "lang.h"
#include "theme.h"

/* Blue is the default highlight, the menu's first colour. The others are dark enough for white
 * text (contrast 4.5:1 or more, checked in tests/unit/theme_test.c) and bright enough to stand
 * out on the background.
 * The hint tint is the accent mixed towards white, each channel c + (255 - c) * p, p the smallest
 * of 5%, 10%, ... that gives text a contrast of 4.6:1 or more on the footer bar (#1C232C): 4.5:1
 * with a little to spare. Same hue, as light as needed and no lighter. */
const struct pp_theme pp_themes[PP_THEME_COUNT] = {
	{ "blue",   N_("Blue"),   0x2B5FB8u, 0x6A8FCDu }, /* 30%: 4.84:1 */
	{ "teal",   N_("Teal"),   0x0F766Eu, 0x4B9892u }, /* 25%: 4.68:1 */
	{ "green",  N_("Green"),  0x15803Du, 0x50A06Eu }, /* 25%: 4.97:1 */
	{ "amber",  N_("Amber"),  0xB45309u, 0xC77E47u }, /* 25%: 4.90:1 */
	{ "rose",   N_("Rose"),   0xBE123Cu, 0xD8708Au }, /* 40%: 4.98:1 */
	{ "violet", N_("Violet"), 0x6D28D9u, 0xA77EE8u }, /* 40%: 5.12:1 */
};

pp_px pp_theme_accent(int index)
{
	if (index < 0 || index >= PP_THEME_COUNT) index = PP_THEME_DEFAULT;
	return pp_themes[index].accent;
}

pp_px pp_theme_hint(pp_px accent)
{
	for (int i = 0; i < PP_THEME_COUNT; i++) {
		if (pp_themes[i].accent == accent) return pp_themes[i].hint;
	}
	return accent;
}
