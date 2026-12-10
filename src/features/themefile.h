/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: a carousel theme's file (theme.txt in its folder): every value a theme chooses for the carousel
 * screen (src/features/carousel.h), as data. The parser is small, strict and bounded: a file it does not take whole is
 * refused whole (the menu then draws Hangar - List). No code is ever loaded from a theme folder.
 *
 * Format: "key = value" lines, "# comment" lines and blank lines; "[all]" starts the keys for the whole theme,
 * "[shape W:H]" (W, H 1..64) those of one screen shape, and a per-shape key in [all] is every shape's default.
 * Refused: a file over TF_MAX_BYTES, cut short (no final line end), with a line over TF_MAX_LINE or a byte outside
 * printable ASCII and tab; an unknown section or key, a key twice in a section, a per-theme key in a shape's; a value
 * of the wrong kind or out of range; a key missing (a per-shape one from its shape and [all]); no shape, more than
 * TF_MAX_SHAPES, a shape twice, or a number of shapes other than the key shapes says; a format other than 1.
 * Values: decimals (up to 9 digits after the point, kept in millionths, rounded half up), whole numbers where the key
 * says ms or steps, colours as rrggbb, words from the key's list, and file name patterns (letters, digits, "_-./" and
 * the {w} {h} {key} {face} {px} fields; no "..", no leading "/"). */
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
	TF_FORMAT, TF_SHAPES, TF_BACKGROUND, TF_STRIPE_OPACITY, TF_STRIPE_OPACITY_OTHER, TF_FADE_IN_MS,
	TF_MOVE_KIND, TF_MOVE_EASE, TF_MOVE_MS, TF_MOVE_PILE,
	TF_BAR_COLOUR, TF_BAR_OPACITY, TF_TEXT_COLOUR, TF_HELP_TEXT_COLOUR, TF_HELP_BUTTON_COLOUR, TF_HELP_MESSAGE_COLOUR,
	TF_NAME_SHADOW, TF_ART_FIT, TF_ART_OPACITY,
	TF_FONT_SIZE,                         /* + role: help, status, info, name */
	TF_FONT_SIZE_LARGE = TF_FONT_SIZE + 4,
	TF_G_COUNT = TF_FONT_SIZE_LARGE + 4
};
/* The words. */
enum { TF_MOVE_MIX, TF_MOVE_CUT };
enum { TF_EASE_CUBIC_OUT, TF_EASE_LINEAR };
enum { TF_FIT_HEIGHT };
/* The text roles a carousel screen draws. */
enum { TF_ROLE_HELP, TF_ROLE_STATUS, TF_ROLE_INFO, TF_ROLE_NAME, TF_ROLES };
/* The per-theme strings. */
enum tf_str { TF_FONT_FACE, /* + role */ TF_FILES_ART = TF_FONT_FACE + 4, TF_FILES_LOGO, TF_FILES_FONT, TF_FILES_FALLBACK,
              TF_FILES_SETTINGS, TF_FILES_PACK, TF_STR_COUNT };
#define TF_STR_MAX 48
/* The per-shape values, millionths. */
enum tf_s {
	TF_VISIBLE, TF_LOGO_X, TF_LOGO_Y, TF_LOGO_W, TF_LOGO_H,
	TF_CLOCK_X, TF_CLOCK_Y, TF_CLOCK_PAD_X, TF_CLOCK_PAD_Y,
	TF_STATUS_RIGHT, TF_STATUS_Y, TF_STATUS_PAD_X, TF_STATUS_PAD_Y, TF_STATUS_GAP,
	TF_HELP_X, TF_HELP_BOTTOM, TF_HELP_PAD_X, TF_HELP_PAD_Y, TF_HELP_MARGIN,
	TF_INFO_Y, TF_INFO_PAD_X, TF_INFO_PAD_Y, TF_INFO_MARGIN,
	TF_S_COUNT
};

struct tf_shape { int w, h; int32_t v[TF_S_COUNT]; };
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
/* The shape nearest to w x h (the smallest difference of the ratios, in thousandths). */
const struct tf_shape *tf_shape_for(const struct tf_theme *t, int w, int h);
/* A file name from a pattern: {w} {h} {px} from the numbers, {key} {face} from the strings (NULL: ""). 0,
 * or -1 when it does not fit len. */
int tf_path(const char *pattern, int w, int h, const char *key, const char *face, int px, char *out, size_t len);
/* millionths of n, rounded: a fraction of the screen in pixels, a font's size. */
static inline int tf_of(int32_t millionths, int n) { return (int)(((int64_t)millionths * n + TF_MILLION / 2) / TF_MILLION); }

#endif
