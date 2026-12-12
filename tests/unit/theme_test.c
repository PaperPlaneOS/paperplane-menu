/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: colour roles, palettes, accent presets and their rules (theme.h). */
#include "theme.h"
#include "unit.h"

/* fg's contrast on both background and panel of a palette, at least min; the failing pair printed. */
static int reads(const struct pp_palette *p, const char *what, pp_px fg, double min)
{
	double on_bg = pp_contrast(fg, p->r.background), on_panel = pp_contrast(fg, p->r.panel);
	if (on_bg >= min && on_panel >= min) return 1;
	fprintf(stderr, "background %s: %s on background %.2f, on panel %.2f, want %.1f\n", p->key, what, on_bg, on_panel, min);
	return 0;
}

/* Every channel of a within 1 of b's. */
static int near(pp_px a, pp_px b)
{
	for (int sh = 0; sh <= 16; sh += 8) {
		int d = (int)((a >> sh) & 255) - (int)((b >> sh) & 255);
		if (d < -1 || d > 1) return 0;
	}
	return 1;
}

void test_themes(void)
{
	for (int i = 0; i < PP_ACCENT_COUNT; i++) {
		/* White text on every preset at 4.5:1 (a preset sets selected_text to white). */
		CHECK(pp_contrast(0xFFFFFFu, pp_accents[i].colour) >= 4.5);
		for (int j = 0; j < i; j++) {
			CHECK(strcmp(pp_accents[i].key, pp_accents[j].key) != 0);
			CHECK(pp_accents[i].colour != pp_accents[j].colour);
		}
	}
	CHECK_STR(pp_accents[PP_ACCENT_DEFAULT].key, "green");
	CHECK_EQ(PP_ROLE_COUNT, 18);
	CHECK_EQ(sizeof(struct pp_roles), PP_ROLE_COUNT * sizeof(pp_px));
	for (int i = 0; i < PP_ROLE_COUNT; i++)
		for (int j = 0; j < i; j++) CHECK(strcmp(pp_role_names[i], pp_role_names[j]) != 0);
	CHECK_STR(pp_role_names[PR_HINT_KEY], "hint_key");
	/* pp_mix: thousandths, each channel rounded half up, towards either end. */
	CHECK_EQ(pp_mix(0x000000u, 0xFFFFFFu, 500), 0x808080u);
	CHECK_EQ(pp_mix(0xFFFFFFu, 0x000000u, 500), 0x808080u);
	CHECK_EQ(pp_mix(0x123456u, 0xABCDEFu, 0), 0x123456u);
	CHECK_EQ(pp_mix(0x123456u, 0xABCDEFu, 1000), 0xABCDEFu);
}

/* Every palette: every text role reads on its background and panel at 4.5:1, every icon at 3:1, and each accent
 * works on it: the selected row with its text. */
void test_palettes(void)
{
	/* Charcoal, the default, is the menu's first look. */
	const struct pp_palette *d = &pp_palettes[PP_BG_DEFAULT];
	CHECK_STR(d->key, "charcoal");
	CHECK_EQ(d->r.background, 0x101419); CHECK_EQ(d->r.panel, 0x1C232C); CHECK_EQ(d->r.text, 0xE8EAED); CHECK_EQ(d->r.text_dim, 0x8A94A0);
	CHECK_STR(pp_palettes[PP_BG_WHITE].key, "white");
	int light = 0;
	for (int b = 0; b < PP_BG_COUNT; b++) {
		const struct pp_palette *p = &pp_palettes[b];
		const struct pp_roles *r = &p->r;
		for (int j = 0; j < b; j++) CHECK(strcmp(p->key, pp_palettes[j].key) != 0);
		light += !pp_dark(r->background);
		/* Light: dark text on a lighter screen; dark the other way round. The panel a step off the screen. */
		CHECK_EQ(!pp_dark(r->background), pp_luminance(r->background) > pp_luminance(r->text));
		CHECK(r->panel != r->background && pp_contrast(r->panel, r->background) < 1.5);
		/* Text: titles, rows, values, hints' actions, warnings, "Connected", on the screen and on the bars and dialogs. */
		CHECK(reads(p, "text", r->text, 4.5));
		CHECK(reads(p, "title_text", r->title_text, 4.5));
		CHECK(reads(p, "text_dim", r->text_dim, 4.5));
		CHECK(reads(p, "warning", r->warning, 4.5));
		CHECK(reads(p, "charging", r->charging, 4.5));
		/* Icons on the title bar: the battery's frame and level (and the Wi-Fi fan, also on the screen in Wi-Fi's
		 * list), low and charging, the bolt over the empty part. */
		CHECK(reads(p, "status", r->status, 3));
		CHECK(pp_contrast(r->battery_low, r->panel) >= 3);
		CHECK(pp_contrast(r->charging, r->panel) >= 3);
		CHECK(pp_contrast(r->bolt, r->panel) >= 3);
		/* The line marks inactive things (scroll bars, rules, locked values, a radio on but not connected): it stands
		 * off the screen and the panel as much as the default's does, and no more than the dim text. The border is the
		 * line's colour, the title text the text's. */
		CHECK(pp_contrast(r->line, r->background) >= 1.8 && pp_contrast(r->line, r->panel) >= 1.8);
		CHECK(pp_contrast(r->line, r->background) < pp_contrast(r->text_dim, r->background));
		CHECK_EQ(r->border, r->line);
		CHECK_EQ(r->title_text, r->text);
		/* A key that is on: its label in selected_text. */
		CHECK(pp_contrast(r->selected_text, r->toggle) >= 4.5);
		for (int i = 0; i < PP_ACCENT_COUNT; i++) {
			const pp_px a = pp_accents[i].colour;
			/* The selected row: its text at 4.5:1, the row itself standing off the screen. */
			double sel = pp_contrast(r->selected_text, a), on_bg = pp_contrast(a, r->background);
			if (sel < 4.5 || on_bg < 1.8)
				fprintf(stderr, "background %s, accent %s: text on it %.2f, on the screen %.2f\n", p->key, pp_accents[i].key, sel, on_bg);
			CHECK(sel >= 4.5);
			CHECK(on_bg >= 1.8);
		}
	}
	CHECK_EQ(light, 3); /* three light, three dark */
}

/* The hint rule (theme.h pp_hint_key) gives the tables it replaced: the six presets on the six Backgrounds, each
 * within 1 per channel of its hand-made tint, which read 4.5:1 on background and panel. */
void test_hint_rule(void)
{
	/* The tables as they were, pp_palettes' then pp_accents' order. */
	static const pp_px table[PP_BG_COUNT][PP_ACCENT_COUNT] = {
		{ 0x6A8FCDu, 0x4B9892u, 0x50A06Eu, 0xC77E47u, 0xD8708Au, 0xA77EE8u }, /* Charcoal */
		{ 0x6087CAu, 0x3F918Bu, 0x38935Au, 0xBF6D2Eu, 0xD25977u, 0x9969E4u }, /* Black */
		{ 0x809FD4u, 0x63A6A1u, 0x67AC81u, 0xCE8F5Fu, 0xDB7D94u, 0xAF89EAu }, /* Slate */
		{ 0x2B5FB8u, 0x0F766Eu, 0x147A3Au, 0xAB4F09u, 0xBE123Cu, 0x6D28D9u }, /* White */
		{ 0x2756A6u, 0x0D645Eu, 0x116631u, 0x904207u, 0xB51139u, 0x6D28D9u }, /* Beige */
		{ 0x20478Au, 0x0B534Du, 0x0E5328u, 0x753606u, 0x8F0E2Du, 0x5720AEu }, /* Sand */
	};
	int moved = 0;
	for (int b = 0; b < PP_BG_COUNT; b++) {
		const struct pp_roles *r = &pp_palettes[b].r;
		for (int i = 0; i < PP_ACCENT_COUNT; i++) {
			pp_px h = pp_hint_key(pp_accents[i].colour, r->background, r->panel);
			if (!near(h, table[b][i]))
				fprintf(stderr, "background %s, accent %s: hint %06X, table %06X\n", pp_palettes[b].key, pp_accents[i].key, h, table[b][i]);
			CHECK(near(h, table[b][i]));
			CHECK(reads(&pp_palettes[b], pp_accents[i].key, h, 4.5));
			moved += h != table[b][i];
			/* Through pp_roles_resolve: any theme's roles with a palette and a preset give the same. */
			struct pp_roles theme, out;
			pp_roles_hangar(&theme);
			pp_roles_resolve(&theme, b, i, &out);
			CHECK_EQ(out.hint_key, h);
		}
	}
	CHECK(moved <= 2); /* rounding: Charcoal's Blue and Rose move by 1 in one channel */
	/* No mix reads: full white on a dark background, black on a light one. */
	CHECK_EQ(pp_hint_key(0x808080u, 0x777777u, 0x7A7A7Au), 0x000000u);
}

/* pp_roles_derive (theme.h): DESIGN's smallest theme, Mint, from three colours. */
void test_roles_derive(void)
{
	struct pp_roles r;
	memset(&r, 0, sizeof r);
	r.background = 0x0F1F1Au;
	r.text = 0xE6F2EEu;
	r.accent = 0x1F7A5Cu;
	pp_roles_derive(&r, 1u << PR_BACKGROUND | 1u << PR_TEXT | 1u << PR_ACCENT);
	CHECK_EQ(r.panel, 0x20302Bu);
	CHECK_EQ(r.text_dim, 0x909E99u);
	CHECK_EQ(r.line, 0x505E5Au);
	CHECK_EQ(r.border, 0x505E5Au);
	CHECK_EQ(r.status, 0xC6D2CEu);
	CHECK_EQ(r.title_text, 0xE6F2EEu);
	CHECK_EQ(r.selected_row, 0x1F7A5Cu);
	CHECK_EQ(r.title_line, 0x1F7A5Cu);
	CHECK_EQ(r.selected_text, 0xFFFFFFu);
	CHECK_EQ(r.hint_key, 0x62A28Du);
	/* A dark background: Charcoal's status colours. */
	const struct pp_roles *c = &pp_palettes[PP_BG_DEFAULT].r;
	CHECK_EQ(r.warning, c->warning); CHECK_EQ(r.charging, c->charging); CHECK_EQ(r.battery_low, c->battery_low);
	CHECK_EQ(r.bolt, c->bolt); CHECK_EQ(r.toggle, c->toggle);
	/* A light background: White's; dark text on a light accent. */
	memset(&r, 0, sizeof r);
	r.background = 0xF4F0E6u;
	r.text = 0x202020u;
	r.accent = 0xF2C14Eu;
	pp_roles_derive(&r, 1u << PR_BACKGROUND | 1u << PR_TEXT | 1u << PR_ACCENT);
	const struct pp_roles *w = &pp_palettes[PP_BG_WHITE].r;
	CHECK_EQ(r.warning, w->warning); CHECK_EQ(r.bolt, w->bolt);
	CHECK_EQ(r.selected_text, 0x000000u);
	CHECK(pp_contrast(r.text_dim, r.background) >= 4.5 && pp_contrast(r.text_dim, r.panel) >= 4.5);
	/* Nothing given: Hangar's roles. */
	struct pp_roles h;
	pp_roles_hangar(&h);
	memset(&r, 0, sizeof r);
	pp_roles_derive(&r, 0);
	CHECK(!memcmp(&r, &h, sizeof r));
	/* Given roles stay as given. */
	memset(&r, 0, sizeof r);
	r.background = 0x0F1F1Au;
	r.hint_key = 0x123456u;
	pp_roles_derive(&r, 1u << PR_BACKGROUND | 1u << PR_HINT_KEY);
	CHECK_EQ(r.hint_key, 0x123456u);
	CHECK_EQ(r.background, 0x0F1F1Au);
}

/* pp_roles_resolve (theme.h): the theme's roles with Background and Accent colour. */
void test_roles_resolve(void)
{
	struct pp_roles h, t, out;
	pp_roles_hangar(&h);
	/* Hangar's roles: Charcoal with Green, the hint as the table had it. */
	CHECK_EQ(h.background, 0x101419u); CHECK_EQ(h.accent, 0x15803Du); CHECK_EQ(h.selected_row, 0x15803Du);
	CHECK_EQ(h.title_line, 0x15803Du); CHECK_EQ(h.hint_key, 0x50A06Eu); CHECK_EQ(h.selected_text, 0xFFFFFFu);
	CHECK(!memcmp(&pp_role, &h, sizeof h)); /* in force before pp_roles_use */
	/* Hangar at Theme, Theme: Hangar's roles; at Charcoal, Green: the same (a Hangar user sees no difference). */
	pp_roles_resolve(&h, PP_SET_THEME, PP_SET_THEME, &out);
	CHECK(!memcmp(&out, &h, sizeof h));
	pp_roles_resolve(&h, PP_BG_DEFAULT, PP_ACCENT_DEFAULT, &out);
	CHECK(!memcmp(&out, &h, sizeof h));
	/* A theme of its own (Pixel's colours). */
	memset(&t, 0, sizeof t);
	t.background = 0xF1E7D4u; t.panel = 0xE5D1ACu; t.text = 0x1D1916u; t.text_dim = 0x5E5446u; t.line = 0x8D7F66u;
	t.border = 0x1D1916u; t.status = 0x1D1916u; t.warning = 0x8F2F1Fu; t.charging = 0x186A2Eu; t.battery_low = 0xB02F26u;
	t.accent = 0x7A6250u; t.selected_text = 0xF7F3F0u; t.title_line = 0x57392Du; t.hint_key = 0x57392Du;
	pp_roles_derive(&t, 1u << PR_BACKGROUND | 1u << PR_PANEL | 1u << PR_TEXT | 1u << PR_TEXT_DIM | 1u << PR_LINE | 1u << PR_BORDER |
	                    1u << PR_STATUS | 1u << PR_WARNING | 1u << PR_CHARGING | 1u << PR_BATTERY_LOW | 1u << PR_ACCENT |
	                    1u << PR_SELECTED_TEXT | 1u << PR_TITLE_LINE | 1u << PR_HINT_KEY);
	/* Theme, Theme: the theme's own, its hint_key kept. */
	pp_roles_resolve(&t, PP_SET_THEME, PP_SET_THEME, &out);
	CHECK(!memcmp(&out, &t, sizeof t));
	CHECK_EQ(out.hint_key, 0x57392Du);
	/* Theme, Blue: the base roles the theme's; the accent family Blue's, white text on it, the hint derived on the
	 * theme's background and panel. */
	pp_roles_resolve(&t, PP_SET_THEME, 0, &out);
	CHECK_EQ(out.background, t.background); CHECK_EQ(out.panel, t.panel); CHECK_EQ(out.text_dim, t.text_dim);
	CHECK_EQ(out.accent, pp_accents[0].colour); CHECK_EQ(out.selected_row, pp_accents[0].colour);
	CHECK_EQ(out.title_line, pp_accents[0].colour); CHECK_EQ(out.selected_text, 0xFFFFFFu);
	CHECK_EQ(out.hint_key, pp_hint_key(pp_accents[0].colour, t.background, t.panel));
	/* Slate, Theme: the base roles Slate's (selected_text too, a base role), the accent family the theme's, the hint
	 * derived for the theme's accent on Slate. */
	const struct pp_roles *sl = &pp_palettes[2].r;
	pp_roles_resolve(&t, 2, PP_SET_THEME, &out);
	CHECK_EQ(out.background, sl->background); CHECK_EQ(out.text, sl->text); CHECK_EQ(out.title_text, sl->title_text);
	CHECK_EQ(out.selected_text, sl->selected_text);
	CHECK_EQ(out.accent, t.accent); CHECK_EQ(out.selected_row, t.selected_row); CHECK_EQ(out.title_line, t.title_line);
	CHECK_EQ(out.hint_key, pp_hint_key(t.accent, sl->background, sl->panel));
	/* White, Rose: neither the theme's. */
	pp_roles_resolve(&t, PP_BG_WHITE, 4, &out);
	CHECK_EQ(out.background, 0xFFFFFFu); CHECK_EQ(out.accent, pp_accents[4].colour);
	CHECK_EQ(out.hint_key, pp_hint_key(pp_accents[4].colour, 0xFFFFFFu, pp_palettes[PP_BG_WHITE].r.panel));
	/* Out of range: the default palette and preset. */
	pp_roles_resolve(&t, PP_BG_COUNT, -7, &out);
	CHECK_EQ(out.background, pp_palettes[PP_BG_DEFAULT].r.background);
	CHECK_EQ(out.accent, pp_accents[PP_ACCENT_DEFAULT].colour);
	/* pp_roles_use puts roles in force. */
	struct pp_roles keep = pp_role;
	pp_roles_use(&t);
	CHECK_EQ(pp_role.background, t.background);
	pp_roles_use(&keep);
}
