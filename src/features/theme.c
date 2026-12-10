/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: accent colour presets and background palettes. */
#include "lang.h"
#include "theme.h"

/* Green is the default highlight (PP_THEME_DEFAULT). Every preset is dark enough for white
 * text (contrast 4.5:1 or more, checked in tests/unit/theme_test.c) and bright enough to stand
 * out on every background. */
const struct pp_theme pp_themes[PP_THEME_COUNT] = {
	{ "blue",   N_("Blue"),   0x2B5FB8u },
	{ "teal",   N_("Teal"),   0x0F766Eu },
	{ "green",  N_("Green"),  0x15803Du },
	{ "amber",  N_("Amber"),  0xB45309u },
	{ "rose",   N_("Rose"),   0xBE123Cu },
	{ "violet", N_("Violet"), 0x6D28D9u },
};

/* Charcoal is the menu's first look. The others keep its layout of greys: the bars a step off the background, the
 * secondary text half way to it. Hint tints (theme.h) as shares of the way to white or black, in pp_themes' order,
 * each channel rounded. */
const struct pp_palette pp_palettes[PP_BG_COUNT] = {
	{ "charcoal", N_("Charcoal"), 0,
	  .bg = 0x101419u, .bar = 0x1C232Cu, .text = 0xE8EAEDu, .dim = 0x8A94A0u, .sel_text = 0xFFFFFFu, .warn = 0xF2C14Eu,
	  .thumb = 0x4A5563u, .toggle = 0x4A5563u, .batt = 0xC8CDD3u, .bolt = 0xFFFFFFu, .charge = 0x4CC36Au, .low = 0xE5534Bu,
	  /* 30%, 25%, 25%, 25%, 40%, 40% */
	  .hint = { 0x6A8FCDu, 0x4B9892u, 0x50A06Eu, 0xC77E47u, 0xD8708Au, 0xA77EE8u } },
	{ "black", N_("Black"), 0,
	  .bg = 0x000000u, .bar = 0x15181Cu, .text = 0xE8EAEDu, .dim = 0x8A94A0u, .sel_text = 0xFFFFFFu, .warn = 0xF2C14Eu,
	  .thumb = 0x434B57u, .toggle = 0x4A5563u, .batt = 0xC8CDD3u, .bolt = 0xFFFFFFu, .charge = 0x4CC36Au, .low = 0xE5534Bu,
	  /* 25%, 20%, 15%, 15%, 30%, 30% */
	  .hint = { 0x6087CAu, 0x3F918Bu, 0x38935Au, 0xBF6D2Eu, 0xD25977u, 0x9969E4u } },
	{ "slate", N_("Slate"), 0,
	  .bg = 0x1B2330u, .bar = 0x263040u, .text = 0xEEF0F3u, .dim = 0x9AA4B0u, .sel_text = 0xFFFFFFu, .warn = 0xF2C14Eu,
	  .thumb = 0x556173u, .toggle = 0x556173u, .batt = 0xCDD3DAu, .bolt = 0xFFFFFFu, .charge = 0x5ACF78u, .low = 0xF0645Cu,
	  /* 40%, 35%, 35%, 35%, 45%, 45% */
	  .hint = { 0x809FD4u, 0x63A6A1u, 0x67AC81u, 0xCE8F5Fu, 0xDB7D94u, 0xAF89EAu } },
	{ "white", N_("White"), 1,
	  .bg = 0xFFFFFFu, .bar = 0xECEEF1u, .text = 0x1B1F24u, .dim = 0x59626Du, .sel_text = 0xFFFFFFu, .warn = 0x8F5B00u,
	  .thumb = 0xA7AFB9u, .toggle = 0x5F6B7Au, .batt = 0x4D5560u, .bolt = 0x1B1F24u, .charge = 0x1D7A35u, .low = 0xC0352Cu,
	  /* 0%, 0%, 5%, 5%, 0%, 0% */
	  .hint = { 0x2B5FB8u, 0x0F766Eu, 0x147A3Au, 0xAB4F09u, 0xBE123Cu, 0x6D28D9u } },
	{ "off-white", N_("Off-white"), 1,
	  .bg = 0xF5F4F0u, .bar = 0xE6E4DEu, .text = 0x1D1F22u, .dim = 0x575B61u, .sel_text = 0xFFFFFFu, .warn = 0x8A5700u,
	  .thumb = 0xA6A39Au, .toggle = 0x625F57u, .batt = 0x4F535Au, .bolt = 0x1D1F22u, .charge = 0x1C7533u, .low = 0xBA332Au,
	  /* 0%, 5%, 10%, 10%, 0%, 0% */
	  .hint = { 0x2B5FB8u, 0x0E7069u, 0x137337u, 0xA24B08u, 0xBE123Cu, 0x6D28D9u } },
	{ "beige", N_("Beige"), 1,
	  .bg = 0xF1E8D6u, .bar = 0xE2D6BEu, .text = 0x2A231Au, .dim = 0x5E5446u, .sel_text = 0xFFFFFFu, .warn = 0x7F4F00u,
	  .thumb = 0xA5987Bu, .toggle = 0x6B5F4Bu, .batt = 0x52493Cu, .bolt = 0x2A231Au, .charge = 0x186A2Eu, .low = 0xB02F26u,
	  /* 10%, 15%, 20%, 20%, 5%, 0% */
	  .hint = { 0x2756A6u, 0x0D645Eu, 0x116631u, 0x904207u, 0xB51139u, 0x6D28D9u } },
};

const struct pp_palette *pp_pal = &pp_palettes[PP_BG_DEFAULT];

void pp_palette_use(int index)
{
	if (index < 0 || index >= PP_BG_COUNT) index = PP_BG_DEFAULT;
	pp_pal = &pp_palettes[index];
}

pp_px pp_theme_accent(int index)
{
	if (index < 0 || index >= PP_THEME_COUNT) index = PP_THEME_DEFAULT;
	return pp_themes[index].accent;
}

pp_px pp_theme_hint(pp_px accent)
{
	for (int i = 0; i < PP_THEME_COUNT; i++) {
		if (pp_themes[i].accent == accent) return pp_pal->hint[i];
	}
	return accent;
}
