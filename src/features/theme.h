/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: accent colour presets and background palettes. Pure: no I/O.
 *
 * Two settings choose the menu's colours. "Accent colour" drives every accent use: the list's highlight bar, the
 * Settings page's highlight, the selected cell of the systems grid, the rule along the bottom of the title bar, and
 * the button names in hints (hints.h), which take a tint of it. "Background" chooses the palette every other colour
 * comes from (ui_colours.h PAL): three dark ones and three light ones, each with its own text, greys, bars and
 * status colours, and its own hint tint for each accent. Art Book Next's carousel keeps its theme's colours. */
#ifndef PP_THEME_H
#define PP_THEME_H

#include "pp.h"

struct pp_theme {
	const char *key;  /* in settings.txt: accent=<key> */
	const char *name; /* on the Settings page, in English (lang.h: pp_tr where drawn) */
	pp_px accent;     /* white text on it has a contrast of at least 4.5:1 (tests/unit/theme_test.c) */
};

#define PP_THEME_COUNT 6
#define PP_THEME_DEFAULT 2 /* Green: the highlight's default colour */
extern const struct pp_theme pp_themes[PP_THEME_COUNT];

/* A background's palette. Text colours have a contrast of at least 4.5:1 on both bg and bar, icons at least 3:1 on
 * bar (tests/unit/theme_test.c). */
struct pp_palette {
	const char *key;  /* in settings.txt: background=<key> */
	const char *name; /* on the Settings page, in English (lang.h: pp_tr where drawn) */
	int light;        /* dark text on a light background */
	pp_px bg;         /* the screen */
	pp_px bar;        /* the title and footer bars, dialogs, panes, keys, dividers */
	pp_px text;       /* text */
	pp_px dim;        /* secondary text, hints' actions */
	pp_px sel_text;   /* text and icons on the accent */
	pp_px warn;       /* warnings */
	pp_px thumb;      /* scroll bars, rules, disabled values, the Wi-Fi and Bluetooth icons while not connected */
	pp_px toggle;     /* a keyboard key that is on (Shift, symbols, hidden password): sel_text on it */
	pp_px batt;       /* the battery's frame and level, the connected Wi-Fi icon */
	pp_px bolt;       /* the charging bolt over the battery's empty part (bar) */
	pp_px charge;     /* the battery while charging; "Connected" */
	pp_px low;        /* the battery when low */
	/* Button names in hints, for each accent (pp_themes' order): the accent mixed towards white on a dark
	 * background, towards black on a light one, every channel by the same share, the smallest of 0%, 5%, 10%, ... that
	 * gives a contrast of 4.6:1 or more on bar and bg (4.5:1 with a little to spare). */
	pp_px hint[PP_THEME_COUNT];
};

#define PP_BG_COUNT 6
#define PP_BG_DEFAULT 0 /* Charcoal */
extern const struct pp_palette pp_palettes[PP_BG_COUNT];

/* The palette in force: pp_palettes[PP_BG_DEFAULT] until pp_palette_use. */
extern const struct pp_palette *pp_pal;
/* Puts background index's palette in force; the default's for an index out of range. */
void pp_palette_use(int index);

/* The preset's colour; the default's for an index out of range. */
pp_px pp_theme_accent(int index);

/* The colour of button names in hints for an accent: its preset's tint in the palette in force; any other colour (the
 * grey used before the settings are read) as it is. */
pp_px pp_theme_hint(pp_px accent);

#endif
