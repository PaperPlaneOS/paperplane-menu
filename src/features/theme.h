/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: colour roles, the Background palettes, the Accent colour presets and the rules that combine them
 * with a theme's colours. Pure: no I/O. Shared with the theme converter (tools/themec), so both compute the same
 * colours.
 *
 * Every screen draws with roles only (ui_colours.h ROLE): eighteen named colours. The first fourteen are the base
 * roles, which Settings > Background replaces with one of its palettes; the last four are the accent family, which
 * Settings > Accent colour replaces with a preset. A theme gives all eighteen (the converter derives the ones its
 * source leaves out, pp_roles_derive). pp_roles_resolve combines the theme's roles with the two settings. */
#ifndef PP_THEME_H
#define PP_THEME_H

#include "pp.h"

enum pp_role_id {
	PR_BACKGROUND,    /* every screen's fill, under any background picture */
	PR_PANEL,         /* title bar and footer (filled bars), dialogs, keyboard keys, empty boxes */
	PR_TEXT,          /* names, labels, titles */
	PR_TEXT_DIM,      /* secondary text: values, hint actions, the clock, counts */
	PR_LINE,          /* scroll bars, rules, locked values, the Wi-Fi and Bluetooth icons while not connected */
	PR_BORDER,        /* the border round panes and dialogs (chrome.border) */
	PR_WARNING,       /* warnings, messages in the clock's place */
	PR_STATUS,        /* the battery's frame and level, the connected Wi-Fi icon */
	PR_CHARGING,      /* the battery while charging; "Connected" */
	PR_BATTERY_LOW,   /* the battery when low */
	PR_BOLT,          /* the charging bolt */
	PR_TOGGLE,        /* a keyboard key that is on (Shift, symbols, hidden password) */
	PR_TITLE_TEXT,    /* the title bar's text */
	PR_SELECTED_TEXT, /* text and icons on the selected row */
	PR_ACCENT,        /* the grid's selected cell, the marquee's background */
	PR_SELECTED_ROW,  /* the selected row in lists, Settings and the pickers */
	PR_TITLE_LINE,    /* the line under the title bar, the current Settings tab's line */
	PR_HINT_KEY,      /* button names in hints and footers */
	PP_ROLE_COUNT
};
/* The base roles are those before the accent family. */
#define PP_ROLE_BASE PR_ACCENT

/* The roles by name, in enum pp_role_id's order: every field a pp_px, so the struct is also an array of
 * PP_ROLE_COUNT colours (pp_role_get). */
struct pp_roles {
	pp_px background, panel, text, text_dim, line, border, warning, status, charging, battery_low, bolt, toggle,
	      title_text, selected_text, accent, selected_row, title_line, hint_key;
};
static inline pp_px pp_role_get(const struct pp_roles *r, int id) { return ((const pp_px *)r)[id]; }
static inline void pp_role_set(struct pp_roles *r, int id, pp_px v) { ((pp_px *)r)[id] = v; }
/* The roles' names, as theme.txt writes them after "colour." and settings.txt in theme_roles. */
extern const char *const pp_role_names[PP_ROLE_COUNT];

/* Settings > Accent colour's presets. */
struct pp_accent {
	const char *key;  /* in settings.txt: accent=<key> */
	const char *name; /* on the Settings page, in English (lang.h: pp_tr where drawn) */
	pp_px colour;     /* white text on it has a contrast of at least 4.5:1 (tests/unit/theme_test.c) */
};
#define PP_ACCENT_COUNT 6
#define PP_ACCENT_DEFAULT 2 /* Green */
extern const struct pp_accent pp_accents[PP_ACCENT_COUNT];

/* Settings > Background's palettes: base roles (the accent family in them is unused). Text roles have a contrast of
 * at least 4.5:1 on both background and panel, icons at least 3:1 (tests/unit/theme_test.c). */
struct pp_palette {
	const char *key;  /* in settings.txt: background=<key> */
	const char *name; /* on the Settings page, in English (lang.h: pp_tr where drawn) */
	struct pp_roles r;
};
#define PP_BG_COUNT 6
#define PP_BG_DEFAULT 0 /* Charcoal */
#define PP_BG_WHITE 3   /* the light palette whose status colours light themes derive (pp_roles_derive) */
extern const struct pp_palette pp_palettes[PP_BG_COUNT];

/* The value "Theme" of Settings > Background, Accent colour and Font: the theme's own. */
#define PP_SET_THEME (-1)

/* Hangar's roles: Charcoal with Green, the menu's first look and every role's fallback. */
void pp_roles_hangar(struct pp_roles *out);

/* WCAG 2 relative luminance (0..1) and contrast ratio (1..21). */
double pp_luminance(pp_px c);
double pp_contrast(pp_px a, pp_px b);
/* A dark colour: relative luminance under 0.18. */
int pp_dark(pp_px c);
/* a moved permille thousandths of the way to b, each channel rounded half up. */
pp_px pp_mix(pp_px a, pp_px b, int permille);

/* The button-name colour for an accent on a background and panel: the accent mixed towards white on a dark
 * background, black on a light one, by the smallest of 0, 5 %, 10 %, ... that gives a contrast of 4.6:1 or more on
 * both; full white or black when none does. */
pp_px pp_hint_key(pp_px accent, pp_px background, pp_px panel);

/* List + preview's own colours where the theme leaves them to the view (preview.h):
 *   pp_synopsis_colour  the synopsis and the year: text a fifth of the way to background, then 5 % steps back
 *                       towards text until 4.5:1 on background;
 *   pp_rating_gold      the filled stars: gold, f5c518 on a dark background and b07800 on a light one, then 5 % steps
 *                       towards white (dark) or black (light) until 3:1 on background. */
pp_px pp_synopsis_colour(pp_px text, pp_px background);
pp_px pp_rating_gold(pp_px background);

/* The roles a theme's source leaves out, derived from those it gives (given: bit (1u << role) for each given role),
 * in this order, each rule from given roles or roles derived before it, Hangar's value where a rule has none of its
 * inputs given:
 *   panel            mix(background, text, 0.08)
 *   text_dim         mix(text, background, 0.40), then 5 % steps back towards text until 4.5:1 on background and panel
 *   line, border     mix(text, background, 0.70)
 *   status           mix(text, background, 0.15)
 *   title_text       text
 *   warning, charging, battery_low, bolt, toggle   Charcoal's on a dark background, White's on a light one
 *   selected_row, title_line   accent
 *   selected_text    ffffff or 000000, whichever has the higher contrast on selected_row (white on a tie)
 *   hint_key         pp_hint_key(accent, background, panel) */
void pp_roles_derive(struct pp_roles *r, unsigned given);

/* The roles in force: base roles from the theme (background PP_SET_THEME) or the palette, the accent family from the
 * theme (accent PP_SET_THEME) or the preset. A preset sets accent, selected_row and title_line to its colour and
 * selected_text to white. hint_key: the theme's while both are the theme's, else pp_hint_key of the accent in force
 * on the background and panel in force. An index out of range counts as the default palette or preset. */
void pp_roles_resolve(const struct pp_roles *theme, int background, int accent, struct pp_roles *out);

/* The roles every screen draws with (ui_colours.h ROLE): Hangar's until pp_roles_use. */
extern struct pp_roles pp_role;
void pp_roles_use(const struct pp_roles *r);

#endif
