/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: colour roles, palettes, accent presets and their rules (theme.h). */
#include <math.h>

#include "lang.h"
#include "theme.h"

const char *const pp_role_names[PP_ROLE_COUNT] = {
	"background", "panel", "text", "text_dim", "line", "border", "warning", "status", "charging", "battery_low", "bolt",
	"toggle", "title_text", "selected_text", "accent", "selected_row", "title_line", "hint_key",
};

/* Green is the default. Every preset is dark enough for white text (4.5:1 or more, tests/unit/theme_test.c) and
 * bright enough to stand out on every background. */
const struct pp_accent pp_accents[PP_ACCENT_COUNT] = {
	{ "blue",   N_("Blue"),   0x2B5FB8u },
	{ "teal",   N_("Teal"),   0x0F766Eu },
	{ "green",  N_("Green"),  0x15803Du },
	{ "amber",  N_("Amber"),  0xB45309u },
	{ "rose",   N_("Rose"),   0xBE123Cu },
	{ "violet", N_("Violet"), 0x6D28D9u },
};

/* Charcoal is the menu's first look. The others keep its layout of greys: the panel a step off the background, the
 * secondary text half way to it. The border is the line's colour and the title text the text's. */
#define BASE(bg_, panel_, text_, dim_, line_, warn_, status_, charge_, low_, bolt_, toggle_)                            \
	{ .background = bg_, .panel = panel_, .text = text_, .text_dim = dim_, .line = line_, .border = line_,             \
	  .warning = warn_, .status = status_, .charging = charge_, .battery_low = low_, .bolt = bolt_, .toggle = toggle_, \
	  .title_text = text_, .selected_text = 0xFFFFFFu }
const struct pp_palette pp_palettes[PP_BG_COUNT] = {
	{ "charcoal", N_("Charcoal"), BASE(0x101419u, 0x1C232Cu, 0xE8EAEDu, 0x8A94A0u, 0x4A5563u, 0xF2C14Eu, 0xC8CDD3u, 0x4CC36Au,
	                                   0xE5534Bu, 0xFFFFFFu, 0x4A5563u) },
	{ "black", N_("Black"), BASE(0x000000u, 0x15181Cu, 0xE8EAEDu, 0x8A94A0u, 0x434B57u, 0xF2C14Eu, 0xC8CDD3u, 0x4CC36Au,
	                             0xE5534Bu, 0xFFFFFFu, 0x4A5563u) },
	{ "slate", N_("Slate"), BASE(0x1B2330u, 0x263040u, 0xEEF0F3u, 0x9AA4B0u, 0x556173u, 0xF2C14Eu, 0xCDD3DAu, 0x5ACF78u,
	                             0xF0645Cu, 0xFFFFFFu, 0x556173u) },
	{ "white", N_("White"), BASE(0xFFFFFFu, 0xECEEF1u, 0x1B1F24u, 0x59626Du, 0xA7AFB9u, 0x8F5B00u, 0x4D5560u, 0x1D7A35u,
	                             0xC0352Cu, 0x1B1F24u, 0x5F6B7Au) },
	{ "beige", N_("Beige"), BASE(0xF1E8D6u, 0xE2D6BEu, 0x2A231Au, 0x5E5446u, 0xA5987Bu, 0x7F4F00u, 0x52493Cu, 0x186A2Eu,
	                             0xB02F26u, 0x2A231Au, 0x6B5F4Bu) },
	{ "sand", N_("Sand"), BASE(0xDCC9A3u, 0xCAB996u, 0x2A231Au, 0x4A4237u, 0x8D8168u, 0x643E00u, 0x453D32u, 0x135424u,
	                           0x9D2A22u, 0x2A231Au, 0x6B5F4Bu) },
};
#undef BASE

static double lin(unsigned c)
{
	double x = c / 255.0;
	return x <= 0.03928 ? x / 12.92 : pow((x + 0.055) / 1.055, 2.4);
}

double pp_luminance(pp_px c) { return 0.2126 * lin((c >> 16) & 255) + 0.7152 * lin((c >> 8) & 255) + 0.0722 * lin(c & 255); }

double pp_contrast(pp_px a, pp_px b)
{
	double la = pp_luminance(a), lb = pp_luminance(b);
	return la > lb ? (la + 0.05) / (lb + 0.05) : (lb + 0.05) / (la + 0.05);
}

int pp_dark(pp_px c) { return pp_luminance(c) < 0.18; }

pp_px pp_mix(pp_px a, pp_px b, int permille)
{
	pp_px out = 0;
	for (int sh = 0; sh <= 16; sh += 8) {
		int x = (int)((a >> sh) & 255), y = (int)((b >> sh) & 255), d = (y - x) * permille;
		int v = x + (d >= -500 ? (d + 500) / 1000 : -((-d - 500 + 999) / 1000)); /* floor((d + 500) / 1000) */
		out |= (pp_px)(v < 0 ? 0 : v > 255 ? 255 : v) << sh;
	}
	return out;
}

pp_px pp_hint_key(pp_px accent, pp_px background, pp_px panel)
{
	const pp_px to = pp_dark(background) ? 0xFFFFFFu : 0x000000u;
	for (int s = 0; s <= 1000; s += 50) {
		pp_px c = pp_mix(accent, to, s);
		if (pp_contrast(c, background) >= 4.6 && pp_contrast(c, panel) >= 4.6) return c;
	}
	return to;
}

pp_px pp_synopsis_colour(pp_px text, pp_px background)
{
	for (int s = 200; s > 0; s -= 50) {
		const pp_px c = pp_mix(text, background, s);
		if (pp_contrast(c, background) >= 4.5) return c;
	}
	return text;
}

pp_px pp_rating_gold(pp_px background)
{
	const int dark = pp_dark(background);
	const pp_px gold = dark ? 0xF5C518u : 0xB07800u, to = dark ? 0xFFFFFFu : 0x000000u;
	for (int s = 0; s <= 1000; s += 50) {
		const pp_px c = pp_mix(gold, to, s);
		if (pp_contrast(c, background) >= 3.0) return c;
	}
	return to;
}

void pp_roles_hangar(struct pp_roles *out)
{
	*out = pp_palettes[PP_BG_DEFAULT].r;
	out->accent = out->selected_row = out->title_line = pp_accents[PP_ACCENT_DEFAULT].colour;
	out->hint_key = pp_hint_key(out->accent, out->background, out->panel);
}

void pp_roles_derive(struct pp_roles *r, unsigned given)
{
	struct pp_roles h;
	pp_roles_hangar(&h);
#define GIVEN(id) ((given >> (id)) & 1u)
	/* A role not given starts as Hangar's, so a rule's missing inputs are Hangar's. */
	for (int i = 0; i < PP_ROLE_COUNT; i++)
		if (!GIVEN(i)) pp_role_set(r, i, pp_role_get(&h, i));
	const int bt = GIVEN(PR_BACKGROUND) || GIVEN(PR_TEXT);
	if (!GIVEN(PR_PANEL) && bt) r->panel = pp_mix(r->background, r->text, 80);
	if (!GIVEN(PR_TEXT_DIM) && bt) {
		int s = 400;
		r->text_dim = pp_mix(r->text, r->background, s);
		while (s > 0 && (pp_contrast(r->text_dim, r->background) < 4.5 || pp_contrast(r->text_dim, r->panel) < 4.5)) {
			s -= 50;
			r->text_dim = pp_mix(r->text, r->background, s);
		}
	}
	if (!GIVEN(PR_LINE) && bt) r->line = pp_mix(r->text, r->background, 700);
	if (!GIVEN(PR_BORDER) && bt) r->border = pp_mix(r->text, r->background, 700);
	if (!GIVEN(PR_STATUS) && bt) r->status = pp_mix(r->text, r->background, 150);
	if (!GIVEN(PR_TITLE_TEXT)) r->title_text = r->text;
	if (GIVEN(PR_BACKGROUND)) {
		const struct pp_roles *p = &pp_palettes[pp_dark(r->background) ? PP_BG_DEFAULT : PP_BG_WHITE].r;
		static const int status_roles[] = { PR_WARNING, PR_CHARGING, PR_BATTERY_LOW, PR_BOLT, PR_TOGGLE };
		for (unsigned i = 0; i < sizeof status_roles / sizeof status_roles[0]; i++)
			if (!GIVEN(status_roles[i])) pp_role_set(r, status_roles[i], pp_role_get(p, status_roles[i]));
	}
	if (!GIVEN(PR_SELECTED_ROW)) r->selected_row = r->accent;
	if (!GIVEN(PR_TITLE_LINE)) r->title_line = r->accent;
	if (!GIVEN(PR_SELECTED_TEXT))
		r->selected_text = pp_contrast(0x000000u, r->selected_row) > pp_contrast(0xFFFFFFu, r->selected_row) ? 0x000000u : 0xFFFFFFu;
	if (!GIVEN(PR_HINT_KEY)) r->hint_key = pp_hint_key(r->accent, r->background, r->panel);
#undef GIVEN
}

void pp_roles_resolve(const struct pp_roles *theme, int background, int accent, struct pp_roles *out)
{
	struct pp_roles r = *theme;
	if (background != PP_SET_THEME) {
		const struct pp_roles *p = &pp_palettes[background >= 0 && background < PP_BG_COUNT ? background : PP_BG_DEFAULT].r;
		for (int i = 0; i < PP_ROLE_BASE; i++) pp_role_set(&r, i, pp_role_get(p, i));
	}
	if (accent != PP_SET_THEME) {
		pp_px c = pp_accents[accent >= 0 && accent < PP_ACCENT_COUNT ? accent : PP_ACCENT_DEFAULT].colour;
		r.accent = r.selected_row = r.title_line = c;
		r.selected_text = 0xFFFFFFu;
	}
	if (background != PP_SET_THEME || accent != PP_SET_THEME) r.hint_key = pp_hint_key(r.accent, r.background, r.panel);
	*out = r;
}

struct pp_roles pp_role = {
	.background = 0x101419u, .panel = 0x1C232Cu, .text = 0xE8EAEDu, .text_dim = 0x8A94A0u, .line = 0x4A5563u,
	.border = 0x4A5563u, .warning = 0xF2C14Eu, .status = 0xC8CDD3u, .charging = 0x4CC36Au, .battery_low = 0xE5534Bu,
	.bolt = 0xFFFFFFu, .toggle = 0x4A5563u, .title_text = 0xE8EAEDu, .selected_text = 0xFFFFFFu, .accent = 0x15803Du,
	.selected_row = 0x15803Du, .title_line = 0x15803Du, .hint_key = 0x50A06Eu,
};

void pp_roles_use(const struct pp_roles *r) { pp_role = *r; }
