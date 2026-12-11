/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: a carousel theme's file (theme.txt in its folder): every value a theme chooses for the carousel
 * screen (src/features/carousel.h), as data. The parser is small, strict and bounded: a file it does not take whole is
 * refused whole (the menu then draws Hangar - List). No code is ever loaded from a theme folder.
 *
 * Format: "key = value" lines, "# comment" lines and blank lines; "[all]" starts the keys for the whole theme,
 * "[shape W:H]" (W, H 1..64) those of one screen shape, "[size WxH]" (W, H 1..4096) those of one screen size, and a
 * per-shape key in [all] is every shape's and size's default. A screen of a listed size takes that section; any
 * other the nearest shape's.
 * Two layouts: "stripes" (the systems' artwork as full-height stripes, the selected one's logo in the middle) and
 * "row" (a background picture, the systems' icons in a row, the selected one larger at a fixed place, its name and
 * count where the theme puts them). Each key belongs to every layout or to one; a key of the other layout is refused.
 * The clock's own keys (clock.*) belong to themes that draw the clock apart from the status (status.clock = apart).
 * Refused: a file over TF_MAX_BYTES, cut short (no final line end), with a line over TF_MAX_LINE or a byte outside
 * printable ASCII and tab; an unknown section or key, a key twice in a section, a per-theme key in a shape's or a
 * size's; a key of the other layout (or a clock key with the clock joined); a value of the wrong kind or out of range;
 * a key missing (a per-shape one from its section and [all]); no shape or size, more than TF_MAX_SHAPES, one twice, or
 * a number of them other than the key shapes says; a format other than 1.
 * Values: decimals (up to 9 digits after the point, kept in millionths, rounded half up), whole numbers where the key
 * says ms or steps, colours as rrggbb, words from the key's list, and file name patterns (letters, digits, "_-./" and
 * the {w} {h} {key} {face} {px} fields; no "..", no leading "/"). In a [size] section a position or size may be
 * given in pixels ("52px"): kept as the same fraction of that size's width or height. */
#ifndef PP_THEMEFILE_H
#define PP_THEMEFILE_H

#include <stddef.h>
#include <stdint.h>

#define TF_MAX_BYTES 16384
#define TF_MAX_LINE 200
#define TF_MAX_SHAPES 12
#define TF_MILLION 1000000

/* The per-theme values. Fractions and numbers in millionths; ms and steps whole; colours 0xRRGGBB. */
enum tf_g {
	TF_FORMAT, TF_SHAPES, TF_LAYOUT, TF_BACKGROUND, TF_STRIPE_OPACITY, TF_STRIPE_OPACITY_OTHER, TF_FADE_IN_MS,
	TF_MOVE_KIND, TF_MOVE_EASE, TF_MOVE_MS, TF_MOVE_PILE,
	TF_BAR_COLOUR, TF_BAR_OPACITY, TF_TEXT_COLOUR, TF_HELP_TEXT_COLOUR, TF_HELP_BUTTON_COLOUR, TF_HELP_MESSAGE_COLOUR,
	TF_HELP_ALIGN, TF_STATUS_CLOCK, TF_STATUS_ICONS, TF_STATUS_ICON_COLOUR,
	TF_NAME_SHADOW, TF_NAME_CASE, TF_COUNT_COLOUR, TF_ART_FIT, TF_ART_OPACITY,
	TF_G_COUNT
};
/* The words. */
enum { TF_LAYOUT_STRIPES, TF_LAYOUT_ROW };
enum { TF_MOVE_MIX, TF_MOVE_CUT };
enum { TF_EASE_CUBIC_OUT, TF_EASE_LINEAR };
enum { TF_FIT_HEIGHT };
enum { TF_ALIGN_CENTRE, TF_ALIGN_LEFT };
enum { TF_CLOCK_APART, TF_CLOCK_JOINED };   /* status.clock: in a bar of its own, or first in the status bar */
enum { TF_ICONS_AFTER, TF_ICONS_BEFORE };   /* status.icons: after the status text, or before it */
enum { TF_CASE_AS_IS, TF_CASE_UPPER };
/* The text roles a carousel screen draws. */
enum { TF_ROLE_HELP, TF_ROLE_STATUS, TF_ROLE_INFO, TF_ROLE_NAME, TF_ROLES };
/* The per-theme strings. */
enum tf_str { TF_FONT_FACE, /* + role */ TF_FILES_ART = TF_FONT_FACE + 4, TF_FILES_LOGO, TF_FILES_ICON, TF_FILES_ICON_SELECTED,
              TF_FILES_BACKGROUND, TF_FILES_FONT, TF_FILES_FALLBACK, TF_FILES_SETTINGS, TF_FILES_PACK, TF_STR_COUNT };
#define TF_STR_MAX 48
/* The per-shape values, millionths. */
enum tf_s {
	TF_FONT_SIZE,                         /* + role: help, status, info, name */
	TF_FONT_SIZE_LARGE = TF_FONT_SIZE + 4,
	TF_VISIBLE = TF_FONT_SIZE_LARGE + 4, TF_LOGO_X, TF_LOGO_Y, TF_LOGO_W, TF_LOGO_H,
	TF_CLOCK_X, TF_CLOCK_Y, TF_CLOCK_PAD_X, TF_CLOCK_PAD_Y,
	TF_STATUS_RIGHT, TF_STATUS_Y, TF_STATUS_PAD_X, TF_STATUS_PAD_Y, TF_STATUS_GAP,
	TF_HELP_X, TF_HELP_BOTTOM, TF_HELP_PAD_X, TF_HELP_PAD_Y, TF_HELP_MARGIN,
	TF_INFO_Y, TF_INFO_PAD_X, TF_INFO_PAD_Y, TF_INFO_MARGIN,
	TF_ROW_X, TF_ROW_Y, TF_ROW_STEP, TF_ICON_SIZE, TF_ICON_SIZE_SELECTED,
	TF_NAME_X, TF_NAME_Y, TF_NAME_W, TF_COUNT_X, TF_COUNT_Y,
	TF_S_COUNT
};

/* A [shape W:H] section (exact 0), or a [size WxH] one (exact 1: that screen size only). */
struct tf_shape { int w, h, exact; int32_t v[TF_S_COUNT]; };
struct tf_theme {
	int32_t g[TF_G_COUNT];
	char s[TF_STR_COUNT][TF_STR_MAX];
	struct tf_shape shape[TF_MAX_SHAPES];
	int shapes;
};

/* Parses len bytes. 0, or -1 with *t cleared and why (with the line's number) set. Pure. */
int tf_parse(struct tf_theme *t, const char *text, size_t len, char *why, size_t whylen);
/* Reads and parses the file. 0, or -1 (also for a missing or unreadable file, or one over TF_MAX_BYTES). */
int tf_load(struct tf_theme *t, const char *path, char *why, size_t whylen);
/* The section for a w x h screen: its [size], else the shape nearest to it (the smallest difference of the ratios, in
 * thousandths); NULL when there is neither. */
const struct tf_shape *tf_shape_for(const struct tf_theme *t, int w, int h);
/* A file name from a pattern: {w} {h} {px} from the numbers, {key} {face} from the strings (NULL: ""). 0,
 * or -1 when it does not fit len. */
int tf_path(const char *pattern, int w, int h, const char *key, const char *face, int px, char *out, size_t len);
/* millionths of n, rounded: a fraction of the screen in pixels, a font's size. */
static inline int tf_of(int32_t millionths, int n) { return (int)(((int64_t)millionths * n + TF_MILLION / 2) / TF_MILLION); }

#endif
