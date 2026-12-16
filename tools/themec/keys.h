/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane theme converter: every key theme.txt may hold, in one table. The parser takes exactly the keys listed here
 * (key_kind), the value functions take their words, ranges and defaults from the rows, and ppthemec --keys prints the
 * table as the key reference, so the reference and what the converter accepts are the same list.
 *
 * A row is a key, or a pattern with one placeholder: <SYS> (a system's folder name, _default or _settings), <KEY> (a
 * system's folder name, _default or _folder), <SYSTEM> (a system's folder name), <ENTRY> (a system's folder name or
 * _settings), <role> (a colour role), <trole> (a text role), <face> (a face's name, 1-23 of a-z 0-9 "-", not body or
 * cjk) or <N> (1..999). Rows that also match a pattern, such as home.art.scale beside home.art.<SYS>, are found
 * first. Included by themec.c only. */
#ifndef TC_KEYS_H
#define TC_KEYS_H

#include <stdint.h>

#include "shelfv.h"
#include "theme.h"
#include "themebg.h"
#include "themev2.h"

enum tk_kind { TK_THEME = 1, TK_SIZE, TK_BOTH }; /* allowed in [theme] only, in any section, in either */

enum tk_type {
	TT_TEXT,    /* any text */
	TT_PATH,    /* a file in the theme's folder */
	TT_COLOUR,  /* rrggbb */
	TT_WORD,    /* one of .words */
	TT_ONOFF,   /* on or off */
	TT_WHOLE,   /* a whole number .lo..hi */
	TT_DECIMAL, /* a decimal, millionths .lo..hi */
	TT_OPACITY, /* 0..1, millionths */
	TT_LENGTH,  /* "52px", or a fraction of the screen's side .axis; Shelf lengths at least .lo px */
	TT_MS,      /* milliseconds, kept within .lo..hi */
	TT_VIEW,    /* word@version, a word of .words */
	TT_OTHER,   /* a value of its own form, described by .what */
	TT_COUNT
};

/* The views a key changes (.views). */
#define TV_LIST    (1 << 0) /* view.home = list@1 */
#define TV_GRID    (1 << 1) /* view.home = grid@1 */
#define TV_ARTWORK (1 << 2) /* view.home = artwork@1 */
#define TV_ROW     (1 << 3) /* view.home = row@1 */
#define TV_LISTP   (1 << 4) /* view.games = list-preview@1 */
#define TV_SHELF   (1 << 5) /* view.games = shelf@1 */
#define TV_FLIP    (1 << 6) /* shelf.flip = on (Settings > Game list > Flip) */
#define TV_ALL     (1 << 7) /* every screen */
#define TV_HOMES   (TV_ARTWORK | TV_ROW)
#define TV_SHELVES (TV_SHELF | TV_FLIP)

enum tk_group { TG_INFO, TG_VIEWS, TG_COLOURS, TG_FONTS, TG_CHROME, TG_BACKGROUNDS, TG_MOVES, TG_ICONS, TG_HOME, TG_SHELF,
                TG_FRAMES, TG_FLIP, TG_COUNT };

struct tk_row {
	const char *key;
	int group, kind, type;
	int32_t lo, hi;              /* TT_WHOLE, TT_MS: the range; TT_DECIMAL: in millionths; TT_LENGTH: the least px (0 any) */
	const char *const *words;    /* TT_WORD, TT_VIEW; TT_OTHER: the words it also takes, for the reference */
	int nwords;
	int32_t def;                 /* the default the converter uses, in the value's own unit (a word's index, millionths,
	                                a length's millionths of its side); negative: none, or given elsewhere (.dtext) */
	int byview;                  /* the default depends on view.home: .vdef[HV_*] instead of .def */
	int32_t vdef[HV_COUNT];
	const char *dtext;           /* the default as the reference prints it, when it is not .def as written */
	int axis;                    /* TT_LENGTH: 0 a fraction of the width, 1 of the height */
	int thm;                     /* a home view length: the values slot it fills (enum thm_v), 0 none */
	int views;                   /* TV_* */
	const char *what;            /* a bad value's wording (TT_DECIMAL, TT_OTHER) */
	const char *meaning;
};

static const char *const tk_words_scale[] = { "area", "nearest" };

#define TK_WORDS(list, n) .words = (list), .nwords = (n)
#define TK_BYVIEW(list, grid, art, row) .byview = 1, .vdef = { (list), (grid), (art), (row) }
/* A home view length: per size, the values slot, the side a fraction is of, the artwork and row views' defaults
 * (millionths of that side; the list and grid views take the artwork view's) and the views that draw it. */
#define TK_HOME_LEN(slot, ax, art, row, v) .group = TG_HOME, .kind = TK_SIZE, .type = TT_LENGTH, .thm = (slot), .axis = (ax), \
	TK_BYVIEW(art, art, art, row), .views = (v)
#define TK_FRAME_DEF(text) .def = -1, .dtext = "_default's with _default's frame, else " text

/* The rows, in the reference's order. K(ID, fields): ID names the row (TK_<ID>). */
#define TK_ROWS(K) \
	/* ---- theme information ---- */ \
	K(FORMAT, .key = "format", .group = TG_INFO, .kind = TK_THEME, .type = TT_WHOLE, .lo = 1, .hi = 1000000, .def = 2, .views = TV_ALL, \
	  .meaning = "The format's major version. A format above the converter's is refused.") \
	K(THEME_NAME, .key = "theme.name", .group = TG_INFO, .kind = TK_THEME, .type = TT_TEXT, .def = -1, .dtext = "the folder's name", \
	  .views = TV_ALL, .meaning = "The name Settings > Theme shows (24 columns; not translated).") \
	K(THEME_VERSION, .key = "theme.version", .group = TG_INFO, .kind = TK_THEME, .type = TT_TEXT, .def = -1, .dtext = "1", .views = TV_ALL, \
	  .meaning = "The author's version of the theme.") \
	K(THEME_AUTHOR, .key = "theme.author", .group = TG_INFO, .kind = TK_THEME, .type = TT_TEXT, .def = -1, .views = TV_ALL, \
	  .meaning = "The author.") \
	K(THEME_LICENCE, .key = "theme.licence", .group = TG_INFO, .kind = TK_THEME, .type = TT_TEXT, .def = -1, .dtext = "unknown", \
	  .views = TV_ALL, .meaning = "An SPDX licence expression (MIT, CC-BY-4.0, CC-BY-NC-SA-4.0 AND OFL-1.1) or custom.") \
	K(THEME_LICENCE_FILE, .key = "theme.licence_file", .group = TG_INFO, .kind = TK_THEME, .type = TT_PATH, .def = -1, .views = TV_ALL, \
	  .meaning = "The licence's text, copied into every build. Needed with theme.licence = custom.") \
	K(THEME_NONCOMMERCIAL, .key = "theme.noncommercial", .group = TG_INFO, .kind = TK_THEME, .type = TT_ONOFF, .def = -1, \
	  .dtext = "on when theme.licence has -NC", .views = TV_ALL, .meaning = "The theme may not be used commercially.") \
	K(THEME_SOURCE, .key = "theme.source", .group = TG_INFO, .kind = TK_THEME, .type = TT_TEXT, .def = -1, .views = TV_ALL, \
	  .meaning = "Where the theme comes from (a URL).") \
	K(THEME_CREDITS, .key = "theme.credits.<N>", .group = TG_INFO, .kind = TK_THEME, .type = TT_TEXT, .def = -1, .views = TV_ALL, \
	  .meaning = "Credit lines, numbered from 1: fonts, art, the theme it is based on.") \
	K(THEME_DESCRIPTION, .key = "theme.description", .group = TG_INFO, .kind = TK_THEME, .type = TT_TEXT, .def = -1, .views = TV_ALL, \
	  .meaning = "A description of the theme; not shown on the device.") \
	/* ---- views ---- */ \
	K(VIEW_HOME, .key = "view.home", .group = TG_VIEWS, .kind = TK_THEME, .type = TT_VIEW, TK_WORDS(thm_home_views, HV_COUNT), \
	  .def = HV_LIST, .views = TV_ALL, .meaning = "The systems page: list@1, grid@1, artwork@1 or row@1.") \
	K(VIEW_GAMES, .key = "view.games", .group = TG_VIEWS, .kind = TK_THEME, .type = TT_VIEW, TK_WORDS(thm_games_views, GV_COUNT), \
	  .def = GV_LIST_PREVIEW, .views = TV_ALL, .meaning = "Every game list: list-preview@1 or shelf@1.") \
	/* ---- colours ---- */ \
	K(COLOUR, .key = "colour.<role>", .group = TG_COLOURS, .kind = TK_THEME, .type = TT_COLOUR, .def = -1, \
	  .dtext = "Hangar's, or worked out from the colours given", .views = TV_ALL, \
	  .meaning = "A colour role. colour.hint_key may also be auto (from the accent).") \
	/* ---- fonts ---- */ \
	K(FONT_BODY, .key = "font.body", .group = TG_FONTS, .kind = TK_THEME, .type = TT_WORD, TK_WORDS(thm_body_fonts, THM_BODY_FONTS), \
	  .def = 3, .views = TV_ALL, .meaning = "The list, Settings and every body text: one of the menu's cell fonts.") \
	K(FACE_FILE, .key = "face.<face>.file", .group = TG_FONTS, .kind = TK_THEME, .type = TT_PATH, .def = -1, .views = TV_ALL, \
	  .meaning = "A TrueType or OpenType font, given the name the text roles use (face.title.file = fonts/title.ttf).") \
	K(FACE_GRID, .key = "face.<face>.grid", .group = TG_FONTS, .kind = TK_THEME, .type = TT_OTHER, .def = -1, .views = TV_ALL, \
	  .what = "U/E: a pixel's font units of an E-unit em", \
	  .meaning = "A pixel font: drawn 1-bit at whole multiples of its pixel when the size is within a pixel of one.") \
	K(FACE_GAMMA, .key = "face.<face>.gamma", .group = TG_FONTS, .kind = TK_THEME, .type = TT_DECIMAL, .lo = 100000, .hi = 3000000, \
	  .def = 1000000, .views = TV_ALL, .what = "a gamma 0.1..3", .meaning = "The face's coverage curve: below 1 bolder, above 1 lighter.") \
	K(FONT_FACE, .key = "font.<trole>.face", .group = TG_FONTS, .kind = TK_THEME, .type = TT_OTHER, .def = -1, .dtext = "body", \
	  .views = TV_ALL, .what = "body or a face's name", \
	  .meaning = "A text role's face: title_bar (every screen), home_name, home_count, home_info, home_help, home_status (home views).") \
	K(FONT_CASE, .key = "font.<trole>.case", .group = TG_FONTS, .kind = TK_THEME, .type = TT_WORD, TK_WORDS(thm_words_case, THM_CASE_COUNT), \
	  .def = THM_CASE_AS_IS, .views = TV_ALL, .meaning = "A text role's letter case.") \
	K(FONT_SIZE, .key = "font.<trole>.size", .group = TG_FONTS, .kind = TK_SIZE, .type = TT_LENGTH, .axis = 1, .def = -1, \
	  .dtext = "none: the menu's font", .views = TV_ALL, .meaning = "A text role's size at Text size Normal, 6..200 px; needed with a face.") \
	K(FONT_SIZE_LARGE, .key = "font.<trole>.size_large", .group = TG_FONTS, .kind = TK_SIZE, .type = TT_LENGTH, .axis = 1, .def = -1, \
	  .dtext = "its size", .views = TV_ALL, .meaning = "A text role's size at Text size Large, 6..200 px.") \
	/* ---- chrome ---- */ \
	K(CHROME_BARS, .key = "chrome.bars", .group = TG_CHROME, .kind = TK_THEME, .type = TT_WORD, TK_WORDS(thm_words_bars, THM_BARS_COUNT), \
	  .def = THM_BARS_FILLED, .views = TV_ALL, .meaning = "The title bar and footer: filled (in panel) or none (on the background).") \
	K(CHROME_TITLE_LINE, .key = "chrome.title_line", .group = TG_CHROME, .kind = TK_THEME, .type = TT_WORD, \
	  TK_WORDS(thm_words_line, THM_LINE_COUNT), .def = THM_LINE_SOLID, .views = TV_ALL, \
	  .meaning = "The line along the title bar's bottom, in title_line.") \
	K(CHROME_TITLE_LINE_PX, .key = "chrome.title_line.px", .group = TG_CHROME, .kind = TK_SIZE, .type = TT_WHOLE, .lo = 1, .hi = 16, \
	  .def = -1, .dtext = "the layout's", .views = TV_ALL, .meaning = "The title line's height in pixels.") \
	K(CHROME_ROW, .key = "chrome.row", .group = TG_CHROME, .kind = TK_THEME, .type = TT_WORD, TK_WORDS(thm_words_row, THM_ROW_COUNT), \
	  .def = THM_ROW_BAR, .views = TV_ALL, .meaning = "The selected row's shape in lists and Settings, in selected_row.") \
	K(CHROME_BORDER, .key = "chrome.border", .group = TG_CHROME, .kind = TK_THEME, .type = TT_WHOLE, .lo = 0, .hi = 4, .def = 0, \
	  .views = TV_ALL, .meaning = "A border round the art pane, dialogs and Recent's pictures, in border, in pixels.") \
	K(CHROME_SCROLL, .key = "chrome.scroll", .group = TG_CHROME, .kind = TK_THEME, .type = TT_WORD, \
	  TK_WORDS(thm_words_scroll, THM_SCROLL_COUNT), .def = THM_SCROLL_BAR, .views = TV_ALL, .meaning = "Scroll bars.") \
	/* ---- backgrounds ---- */ \
	K(BACKGROUND_PICTURE, .key = "background.picture", .group = TG_BACKGROUNDS, .kind = TK_BOTH, .type = TT_PATH, .def = -1, \
	  .views = TV_ALL, .meaning = "A picture under every screen, scaled to cover it. In a size section: made for that size, used as it is.") \
	K(BACKGROUND_TILE, .key = "background.tile", .group = TG_BACKGROUNDS, .kind = TK_THEME, .type = TT_PATH, .def = -1, .views = TV_ALL, \
	  .meaning = "Or a tile repeated from the top left, never scaled. With both, the picture wins.") \
	K(BACKGROUND_DIM, .key = "background.dim", .group = TG_BACKGROUNDS, .kind = TK_THEME, .type = TT_OPACITY, .def = 0, .views = TV_ALL, \
	  .meaning = "Mixes the picture or tile towards the background colour by this much.") \
	K(BACKGROUND_SCALE, .key = "background.scale", .group = TG_BACKGROUNDS, .kind = TK_THEME, .type = TT_WORD, \
	  TK_WORDS(tk_words_scale, 2), .def = 0, .views = TV_ALL, .meaning = "How the picture is scaled: area, or nearest for pixel art.") \
	K(HOME_BACKGROUND_PICTURE, .key = "home.background.picture", .group = TG_BACKGROUNDS, .kind = TK_SIZE, .type = TT_PATH, .def = -1, \
	  .views = TV_HOMES, .meaning = "The home view's own background, in place of background.* on the systems page.") \
	K(BACKGROUND_SYSTEM, .key = "background.system", .group = TG_BACKGROUNDS, .kind = TK_BOTH, .type = TT_PATH, .def = -1, \
	  .views = TV_ALL, .meaning = "A picture for every system: a path with ${system} (GBA), ${system.theme} (gba, megadrive: " \
	  "--systems) or ${size} (720x540), the file's name matched in any case. On the system's game lists, and on the home while " \
	  "it is selected; systems without one use background.picture or .tile. In a size section: made for that size, used as it is.") \
	K(BACKGROUND_PICTURE_SYSTEM, .key = "background.picture.<SYSTEM>", .group = TG_BACKGROUNDS, .kind = TK_BOTH, .type = TT_PATH, \
	  .def = -1, .views = TV_ALL, .meaning = "One system's own picture, in place of background.system's.") \
	K(HOME_BACKGROUND_SYSTEM, .key = "home.background.system", .group = TG_BACKGROUNDS, .kind = TK_SIZE, .type = TT_PATH, .def = -1, \
	  .views = TV_HOMES, .meaning = "The home view's own picture for every system, as background.system; before the game lists' " \
	  "pictures there.") \
	K(HOME_BACKGROUND_PICTURE_ENTRY, .key = "home.background.picture.<ENTRY>", .group = TG_BACKGROUNDS, .kind = TK_SIZE, \
	  .type = TT_PATH, .def = -1, .views = TV_HOMES, .meaning = "One home entry's own picture, in place of home.background.system's.") \
	K(BACKGROUND_CHANGE, .key = "background.change", .group = TG_BACKGROUNDS, .kind = TK_THEME, .type = TT_WORD, \
	  TK_WORDS(tbg_words_change, TBG_CHANGE_COUNT), TK_BYVIEW(TBG_CHANGE_CUT, TBG_CHANGE_CUT, TBG_CHANGE_CUT, TBG_CHANGE_FADE), \
	  .views = TV_HOMES, .meaning = "The home's per-system picture changing with a move: fade (a cross-fade with the move) or cut.") \
	/* ---- moves ---- */ \
	K(MOVE_KIND, .key = "move.kind", .group = TG_MOVES, .kind = TK_THEME, .type = TT_WORD, TK_WORDS(thm_words_move, THM_MOVE_COUNT), \
	  .def = THM_MOVE_SLIDE, .views = TV_HOMES | TV_SHELVES, .meaning = "Home and Shelf moves: slide (with a cross-fade) or cut.") \
	K(MOVE_MS, .key = "move.ms", .group = TG_MOVES, .kind = TK_THEME, .type = TT_WHOLE, .lo = 0, .hi = 600, .def = 220, \
	  .views = TV_HOMES | TV_SHELVES, .meaning = "A move's length in milliseconds.") \
	K(MOVE_EASE, .key = "move.ease", .group = TG_MOVES, .kind = TK_THEME, .type = TT_WORD, TK_WORDS(thm_words_ease, THM_EASE_COUNT), \
	  .def = THM_EASE_CUBIC_OUT, .views = TV_HOMES | TV_SHELVES, .meaning = "A move's easing.") \
	K(MOVE_PILE, .key = "move.pile", .group = TG_MOVES, .kind = TK_THEME, .type = TT_WHOLE, .lo = 1, .hi = 16, .def = 3, \
	  .views = TV_HOMES | TV_SHELVES, .meaning = "The steps a held key may run ahead of the picture.") \
	K(FADE_IN_MS, .key = "fade_in_ms", .group = TG_MOVES, .kind = TK_THEME, .type = TT_WHOLE, .lo = 0, .hi = 2000, .def = 150, \
	  .views = TV_ALL, .meaning = "Pictures that arrive after the screen is up fade in this long, in milliseconds; 0 none.") \
	/* ---- icons ---- */ \
	K(ICON, .key = "icon.<SYS>", .group = TG_ICONS, .kind = TK_THEME, .type = TT_PATH, .def = -1, .dtext = "the menu's own icon", \
	  .views = TV_ROW, .meaning = "A system's icon; _settings the Settings entry, _default a system without one.") \
	K(ICON_TINT, .key = "icon.tint", .group = TG_ICONS, .kind = TK_THEME, .type = TT_WORD, TK_WORDS(thm_words_tint, THM_TINT_COUNT), \
	  .def = THM_TINT_ROLE, .views = TV_GRID | TV_ROW, .meaning = "The menu's own icons: in text (role) or in their own colours (none).") \
	K(ICON_SCALE, .key = "icon.scale", .group = TG_ICONS, .kind = TK_THEME, .type = TT_WORD, TK_WORDS(tk_words_scale, 2), .def = 0, \
	  .views = TV_ROW, .meaning = "How icons are scaled: area, or nearest for pixel art.") \
	/* ---- home views ---- */ \
	K(HOME_ART, .key = "home.art.<SYS>", .group = TG_HOME, .kind = TK_THEME, .type = TT_PATH, .def = -1, .views = TV_ARTWORK, \
	  .meaning = "A system's artwork, scaled to the screen's height; _settings the Settings entry, _default a system without one.") \
	K(HOME_ART_SCALE, .key = "home.art.scale", .group = TG_HOME, .kind = TK_THEME, .type = TT_WORD, TK_WORDS(tk_words_scale, 2), \
	  .def = 0, .views = TV_ARTWORK, .meaning = "How artwork is scaled: area, or nearest for pixel art.") \
	K(HOME_ART_OPACITY, .key = "home.art.opacity", .group = TG_HOME, .kind = TK_THEME, .type = TT_OPACITY, .def = 1000000, \
	  .views = TV_ARTWORK, .meaning = "The artwork's opacity.") \
	K(HOME_ART_FIT, .key = "home.art.fit", .group = TG_HOME, .kind = TK_THEME, .type = TT_WORD, TK_WORDS(thm_words_fit, THM_FIT_COUNT), \
	  .def = THM_FIT_HEIGHT, .views = TV_ARTWORK, .meaning = "How artwork fits its stripe.") \
	K(HOME_LOGO, .key = "home.logo.<SYS>", .group = TG_HOME, .kind = TK_THEME, .type = TT_PATH, .def = -1, .dtext = "the system's name", \
	  .views = TV_ARTWORK, .meaning = "A system's logo, fitted into the logo box.") \
	K(HOME_STRIPE_OPACITY, .key = "home.stripe.opacity", .group = TG_HOME, .kind = TK_THEME, .type = TT_OPACITY, .def = 1000000, \
	  .views = TV_ARTWORK, .meaning = "The selected stripe's opacity.") \
	K(HOME_STRIPE_OPACITY_OTHER, .key = "home.stripe.opacity_other", .group = TG_HOME, .kind = TK_THEME, .type = TT_OPACITY, \
	  .def = 500000, .views = TV_ARTWORK, .meaning = "The other stripes' opacity.") \
	K(HOME_STRIPES_VISIBLE, .key = "home.stripes.visible", .group = TG_HOME, .kind = TK_SIZE, .type = TT_DECIMAL, .lo = 250000, \
	  .hi = 64000000, .def = -1, .dtext = "4.15 at 4:3, in proportion to the screen's shape", .views = TV_ARTWORK, \
	  .what = "stripes 0.25..64", .meaning = "How many stripes cross the screen.") \
	K(HOME_ICON_OPACITY_OTHER, .key = "home.icon.opacity_other", .group = TG_HOME, .kind = TK_THEME, .type = TT_OPACITY, .def = 1000000, \
	  .views = TV_ROW, .meaning = "The other icons' opacity.") \
	K(HOME_BAR_OPACITY, .key = "home.bar.opacity", .group = TG_HOME, .kind = TK_THEME, .type = TT_OPACITY, \
	  TK_BYVIEW(0, 0, 930000, 0), .views = TV_HOMES, .meaning = "The bars under the clock, status, name and help, in panel.") \
	K(HOME_NAME_SHADOW, .key = "home.name.shadow", .group = TG_HOME, .kind = TK_THEME, .type = TT_OTHER, TK_BYVIEW(0, 0, 550000, 0), \
	  .views = TV_HOMES, .what = "on, off or an opacity 0..1", .meaning = "A soft shadow under the system's name; on is 0.55.") \
	K(HOME_HELP_ALIGN, .key = "home.help.align", .group = TG_HOME, .kind = TK_THEME, .type = TT_WORD, \
	  TK_WORDS(thm_words_align, THM_ALIGN_COUNT), TK_BYVIEW(THM_ALIGN_CENTRE, THM_ALIGN_CENTRE, THM_ALIGN_CENTRE, THM_ALIGN_LEFT), \
	  .views = TV_HOMES, .meaning = "The button help: centred on home.help.x, or from it to the right.") \
	K(HOME_STATUS_CLOCK, .key = "home.status.clock", .group = TG_HOME, .kind = TK_THEME, .type = TT_WORD, \
	  TK_WORDS(thm_words_clock, THM_CLOCK_COUNT), TK_BYVIEW(THM_CLOCK_APART, THM_CLOCK_APART, THM_CLOCK_APART, THM_CLOCK_JOINED), \
	  .views = TV_HOMES, .meaning = "The clock apart (at home.clock.x/y) or joined to the status.") \
	K(HOME_STATUS_ICONS, .key = "home.status.icons", .group = TG_HOME, .kind = TK_THEME, .type = TT_WORD, \
	  TK_WORDS(thm_words_icons, THM_ICONS_COUNT), TK_BYVIEW(THM_ICONS_AFTER, THM_ICONS_AFTER, THM_ICONS_AFTER, THM_ICONS_BEFORE), \
	  .views = TV_HOMES, .meaning = "The Wi-Fi and Bluetooth icons after or before the battery.") \
	K(HOME_CART_LABEL, .key = "home.cart.label", .group = TG_HOME, .kind = TK_THEME, .type = TT_WORD, \
	  TK_WORDS(thm_words_cart_label, THM_CART_LABEL_COUNT), .def = THM_CART_LABEL_NONE, .views = TV_ROW, \
	  .meaning = "With the Shelf: each cart shows the label of the game its list opens on (game).") \
	K(HOME_LOGO_X, .key = "home.logo.x", TK_HOME_LEN(THM_HOME_LOGO_X, 0, 500000, 500000, TV_ARTWORK), .meaning = "The logo box's centre.") \
	K(HOME_LOGO_Y, .key = "home.logo.y", TK_HOME_LEN(THM_HOME_LOGO_Y, 1, 500000, 500000, TV_ARTWORK), .meaning = "The logo box's centre.") \
	K(HOME_LOGO_W, .key = "home.logo.w", TK_HOME_LEN(THM_HOME_LOGO_W, 0, 600000, 600000, TV_ARTWORK), .meaning = "The logo box's width.") \
	K(HOME_LOGO_H, .key = "home.logo.h", TK_HOME_LEN(THM_HOME_LOGO_H, 1, 350000, 350000, TV_ARTWORK), .meaning = "The logo box's height.") \
	K(HOME_CLOCK_X, .key = "home.clock.x", TK_HOME_LEN(THM_HOME_CLOCK_X, 0, 35938, 35938, TV_HOMES), .meaning = "The clock's left edge.") \
	K(HOME_CLOCK_Y, .key = "home.clock.y", TK_HOME_LEN(THM_HOME_CLOCK_Y, 1, 47917, 47917, TV_HOMES), .meaning = "The clock's top.") \
	K(HOME_CLOCK_PAD_X, .key = "home.clock.pad_x", TK_HOME_LEN(THM_HOME_CLOCK_PAD_X, 0, 10938, 10938, TV_HOMES), \
	  .meaning = "Room left and right of the clock in its bar.") \
	K(HOME_CLOCK_PAD_Y, .key = "home.clock.pad_y", TK_HOME_LEN(THM_HOME_CLOCK_PAD_Y, 1, 16667, 16667, TV_HOMES), \
	  .meaning = "Room above and below the clock in its bar.") \
	K(HOME_STATUS_RIGHT, .key = "home.status.right", TK_HOME_LEN(THM_HOME_STATUS_RIGHT, 0, 968750, 981250, TV_HOMES), \
	  .meaning = "The status's right edge (battery, Wi-Fi and Bluetooth icons).") \
	K(HOME_STATUS_Y, .key = "home.status.y", TK_HOME_LEN(THM_HOME_STATUS_Y, 1, 62500, 37500, TV_HOMES), .meaning = "The status's centre line.") \
	K(HOME_STATUS_PAD_X, .key = "home.status.pad_x", TK_HOME_LEN(THM_HOME_STATUS_PAD_X, 0, 10938, 0, TV_HOMES), \
	  .meaning = "Room left and right of the status in its bar.") \
	K(HOME_STATUS_PAD_Y, .key = "home.status.pad_y", TK_HOME_LEN(THM_HOME_STATUS_PAD_Y, 1, 10417, 0, TV_HOMES), \
	  .meaning = "Room above and below the status in its bar.") \
	K(HOME_STATUS_GAP, .key = "home.status.gap", TK_HOME_LEN(THM_HOME_STATUS_GAP, 0, 9400, 15625, TV_HOMES), \
	  .meaning = "Between the clock and the status when joined.") \
	K(HOME_HELP_X, .key = "home.help.x", TK_HOME_LEN(THM_HOME_HELP_X, 0, 500000, 18750, TV_HOMES), \
	  .meaning = "The button help's centre, or its left edge with home.help.align = left.") \
	K(HOME_HELP_BOTTOM, .key = "home.help.bottom", TK_HOME_LEN(THM_HOME_HELP_BOTTOM, 1, 937500, 983333, TV_HOMES), \
	  .meaning = "The button help's bottom edge.") \
	K(HOME_HELP_PAD_X, .key = "home.help.pad_x", TK_HOME_LEN(THM_HOME_HELP_PAD_X, 0, 15625, 0, TV_HOMES), \
	  .meaning = "Room left and right of the help in its bar.") \
	K(HOME_HELP_PAD_Y, .key = "home.help.pad_y", TK_HOME_LEN(THM_HOME_HELP_PAD_Y, 1, 14583, 0, TV_HOMES), \
	  .meaning = "Room above and below the help in its bar.") \
	K(HOME_HELP_MARGIN, .key = "home.help.margin", TK_HOME_LEN(THM_HOME_HELP_MARGIN, 0, 12500, 18750, TV_HOMES), \
	  .meaning = "The least room between the help and the screen's edges.") \
	K(HOME_INFO_Y, .key = "home.info.y", TK_HOME_LEN(THM_HOME_INFO_Y, 1, 720000, 720000, TV_ARTWORK), \
	  .meaning = "The system's name and game count line, its top.") \
	K(HOME_INFO_PAD_X, .key = "home.info.pad_x", TK_HOME_LEN(THM_HOME_INFO_PAD_X, 0, 21900, 21900, TV_ARTWORK), \
	  .meaning = "Room left and right of the name and count in its bar.") \
	K(HOME_INFO_PAD_Y, .key = "home.info.pad_y", TK_HOME_LEN(THM_HOME_INFO_PAD_Y, 1, 12500, 12500, TV_ARTWORK), \
	  .meaning = "Room above and below the name and count in its bar.") \
	K(HOME_INFO_MARGIN, .key = "home.info.margin", TK_HOME_LEN(THM_HOME_INFO_MARGIN, 0, 12500, 12500, TV_ARTWORK), \
	  .meaning = "The least room between the name and count's bar and the screen's edges.") \
	K(HOME_ROW_X, .key = "home.row.x", TK_HOME_LEN(THM_HOME_ROW_X, 0, 225000, 225000, TV_ROW), .meaning = "The selected icon's centre.") \
	K(HOME_ROW_Y, .key = "home.row.y", TK_HOME_LEN(THM_HOME_ROW_Y, 1, 733000, 733000, TV_ROW), .meaning = "The icons' centre line.") \
	K(HOME_ROW_STEP, .key = "home.row.step", TK_HOME_LEN(THM_HOME_ROW_STEP, 0, 277000, 277000, TV_ROW), .meaning = "From one icon to the next.") \
	K(HOME_ICON_SIZE, .key = "home.icon.size", TK_HOME_LEN(THM_HOME_ICON_SIZE, 1, 260000, 260000, TV_ROW), .meaning = "The other icons' size.") \
	K(HOME_ICON_SIZE_SELECTED, .key = "home.icon.size_selected", TK_HOME_LEN(THM_HOME_ICON_SIZE_SELECTED, 1, 370000, 370000, TV_ROW), \
	  .meaning = "The selected icon's size.") \
	K(HOME_NAME_X, .key = "home.name.x", TK_HOME_LEN(THM_HOME_NAME_X, 0, 81250, 81250, TV_ROW), .meaning = "The system's name, its left edge.") \
	K(HOME_NAME_Y, .key = "home.name.y", TK_HOME_LEN(THM_HOME_NAME_Y, 1, 370833, 370833, TV_ROW), .meaning = "The system's name, its top.") \
	K(HOME_NAME_W, .key = "home.name.w", TK_HOME_LEN(THM_HOME_NAME_W, 0, 843750, 843750, TV_ROW), .meaning = "The system's name, its widest.") \
	K(HOME_COUNT_X, .key = "home.count.x", TK_HOME_LEN(THM_HOME_COUNT_X, 0, 81250, 81250, TV_ROW), .meaning = "The game count, its left edge.") \
	K(HOME_COUNT_Y, .key = "home.count.y", TK_HOME_LEN(THM_HOME_COUNT_Y, 1, 454167, 454167, TV_ROW), .meaning = "The game count, its top.") \
	/* ---- the Shelf ---- */ \
	K(SHELF_FRAME_W, .key = "shelf.frame.w", .group = TG_SHELF, .kind = TK_SIZE, .type = TT_LENGTH, .lo = 16, .axis = 0, .def = 500000, \
	  .views = TV_SHELVES, .meaning = "The selected frame's width (its height from the frame's shape).") \
	K(SHELF_FRAME_H, .key = "shelf.frame.h", .group = TG_SHELF, .kind = TK_SIZE, .type = TT_LENGTH, .lo = 16, .axis = 1, .def = 0, \
	  .dtext = "none", .views = TV_SHELVES, .meaning = "With it, each frame fits the box shelf.frame.w x shelf.frame.h, its shape kept.") \
	K(SHELF_COVER_W, .key = "shelf.cover.w", .group = TG_SHELF, .kind = TK_SIZE, .type = TT_LENGTH, .lo = 1, .axis = 0, .def = 400000, \
	  .views = TV_SHELVES, .meaning = "The selected bare cover's width.") \
	K(SHELF_COVER_H, .key = "shelf.cover.h", .group = TG_SHELF, .kind = TK_SIZE, .type = TT_LENGTH, .lo = 1, .axis = 1, .def = 420000, \
	  .views = TV_SHELVES, .meaning = "The selected bare cover's height.") \
	K(SHELF_COVER_FIT, .key = "shelf.cover.fit", .group = TG_SHELF, .kind = TK_THEME, .type = TT_WORD, TK_WORDS(shf_words_fit, SHF_FIT_COUNT), \
	  .def = SHF_FIT_FILL, .views = TV_SHELVES, \
	  .meaning = "A cover in its window: fill (cropped), fit (whole, panel round it), contain (whole, as large as fits) or natural (bare covers keep their shape).") \
	K(SHELF_COVER_ANCHOR, .key = "shelf.cover.anchor", .group = TG_SHELF, .kind = TK_THEME, .type = TT_WORD, \
	  TK_WORDS(shf_words_anchor, SHF_ANCHOR_COUNT), .def = SHF_ANCHOR_CENTRE, .views = TV_SHELVES, \
	  .meaning = "Where fill crops and contain places a cover.") \
	K(SHELF_COVER_MAX_ASPECT, .key = "shelf.cover.max_aspect", .group = TG_SHELF, .kind = TK_THEME, .type = TT_DECIMAL, \
	  .lo = THM_MILLION / 4, .hi = 8 * THM_MILLION, .def = 1800000, .views = TV_SHELVES, .what = "a width / height 0.25..8", \
	  .meaning = "natural: the widest a cover may be, as width / height.") \
	K(SHELF_COVER_BORDER, .key = "shelf.cover.border", .group = TG_SHELF, .kind = TK_THEME, .type = TT_WHOLE, .lo = 0, .hi = 4, .def = 0, \
	  .views = TV_SHELVES, .meaning = "A border round bare covers, in border, in pixels.") \
	K(SHELF_COVER_RADIUS, .key = "shelf.cover.radius", .group = TG_SHELF, .kind = TK_SIZE, .type = TT_LENGTH, .lo = 0, .axis = 0, .def = 0, \
	  .views = TV_SHELVES, .meaning = "Rounded corners of covers and default labels without frame.<KEY>.label.radius, in pixels at the selected size.") \
	K(SHELF_COVER_SOURCE, .key = "shelf.cover.source", .group = TG_SHELF, .kind = TK_THEME, .type = TT_OTHER, \
	  TK_WORDS(shf_words_source, SHF_SOURCE_COUNT), .def = SHF_SOURCE_BOXART, .views = TV_SHELVES, \
	  .what = "label, boxart or both, in order of preference", \
	  .meaning = "Which picture goes in the cover window: the label scan (Roms/<SYS>/labels), the box art, or both in order of preference.") \
	K(SHELF_SIDE_SCALE, .key = "shelf.side.scale", .group = TG_SHELF, .kind = TK_THEME, .type = TT_DECIMAL, .lo = THM_MILLION / 10, \
	  .hi = THM_MILLION, .def = 700000, .views = TV_SHELF, .what = "a scale 0.1..1", .meaning = "The side carts' size against the selected one.") \
	K(SHELF_SIDE_OPACITY, .key = "shelf.side.opacity", .group = TG_SHELF, .kind = TK_THEME, .type = TT_OPACITY, .def = 600000, \
	  .views = TV_SHELF, .meaning = "The side carts' opacity.") \
	K(SHELF_GAP, .key = "shelf.gap", .group = TG_SHELF, .kind = TK_SIZE, .type = TT_LENGTH, .lo = 0, .axis = 0, .def = 25000, \
	  .views = TV_SHELF, .meaning = "Between carts.") \
	K(SHELF_Y, .key = "shelf.y", .group = TG_SHELF, .kind = TK_SIZE, .type = TT_LENGTH, .lo = 0, .axis = 1, .def = SHF_AUTO, \
	  .dtext = "the cart, ledge and lines centred between the bars", .views = TV_SHELF, .meaning = "The selected cart's top.") \
	K(SHELF_LEDGE, .key = "shelf.ledge", .group = TG_SHELF, .kind = TK_THEME, .type = TT_WORD, TK_WORDS(shf_words_ledge, SHF_LEDGE_COUNT), \
	  .def = SHF_LEDGE_LINE, .views = TV_SHELF, .meaning = "A 3-pixel line under the row, in line.") \
	K(SHELF_MARKER, .key = "shelf.marker", .group = TG_SHELF, .kind = TK_THEME, .type = TT_WORD, TK_WORDS(shf_words_marker, SHF_MARKER_COUNT), \
	  .def = SHF_MARKER_BAR, .views = TV_SHELF, .meaning = "A bar under the selected cart, in accent.") \
	K(SHELF_NAME, .key = "shelf.name", .group = TG_SHELF, .kind = TK_THEME, .type = TT_ONOFF, .def = 1, .views = TV_SHELVES, \
	  .meaning = "The game's name under the row.") \
	K(SHELF_POSITION, .key = "shelf.position", .group = TG_SHELF, .kind = TK_THEME, .type = TT_ONOFF, .def = 1, .views = TV_SHELVES, \
	  .meaning = "The game's place (5/11) under its name, in text_dim.") \
	K(SHELF_LABEL_NAME, .key = "shelf.label.name", .group = TG_SHELF, .kind = TK_THEME, .type = TT_ONOFF, .def = 1, .views = TV_SHELVES, \
	  .meaning = "The game's name on a default label.") \
	K(FRAME_SCALE, .key = "frame.scale", .group = TG_SHELF, .kind = TK_THEME, .type = TT_WORD, TK_WORDS(tk_words_scale, 2), .def = 0, \
	  .views = TV_SHELVES, .meaning = "How frames, labels and slots are scaled: area, or nearest for pixel art.") \
	K(SHELF_LAUNCH, .key = "shelf.launch", .group = TG_SHELF, .kind = TK_THEME, .type = TT_WORD, TK_WORDS(shf_words_launch, SHF_LAUNCH_COUNT), \
	  .def = SHF_LAUNCH_FADE, .views = TV_SHELVES, \
	  .meaning = "Starting a game: fade, insert (the cart slides into the slot) or zoom (the cover fills the screen).") \
	K(SHELF_LAUNCH_DIR, .key = "shelf.launch.dir", .group = TG_SHELF, .kind = TK_THEME, .type = TT_WORD, TK_WORDS(shf_words_dir, SHF_DIR_COUNT), \
	  .def = SHF_DIR_DOWN, .views = TV_SHELVES, .meaning = "insert: the way the cart goes.") \
	K(SHELF_LAUNCH_DISTANCE, .key = "shelf.launch.distance", .group = TG_SHELF, .kind = TK_SIZE, .type = TT_LENGTH, .lo = 0, .axis = 1, \
	  .def = SHF_AUTO, .dtext = "until the cover window is in the slot", .views = TV_SHELVES, .meaning = "insert: how far the cart goes.") \
	K(SHELF_LAUNCH_MS, .key = "shelf.launch.ms", .group = TG_SHELF, .kind = TK_THEME, .type = TT_MS, .lo = SHF_LAUNCH_MS_MIN, \
	  .hi = SHF_LAUNCH_MS_MAX, .def = 200, .views = TV_SHELVES, .meaning = "The launch motion's length in milliseconds.") \
	K(SHELF_LAUNCH_EASE, .key = "shelf.launch.ease", .group = TG_SHELF, .kind = TK_THEME, .type = TT_WORD, TK_WORDS(shf_words_ease, SHF_EASE_COUNT), \
	  .def = SHF_EASE_IN, .views = TV_SHELVES, .meaning = "The launch motion's easing.") \
	K(SHELF_RETURN, .key = "shelf.return", .group = TG_SHELF, .kind = TK_THEME, .type = TT_WORD, TK_WORDS(shf_words_return, SHF_RETURN_COUNT), \
	  .def = SHF_RETURN_NONE, .views = TV_SHELVES, .meaning = "Coming back from a game: none, or eject (the cart rises out of the slot).") \
	K(SHELF_RETURN_MS, .key = "shelf.return.ms", .group = TG_SHELF, .kind = TK_THEME, .type = TT_MS, .lo = SHF_RETURN_MS_MIN, \
	  .hi = SHF_RETURN_MS_MAX, .def = 220, .views = TV_SHELVES, .meaning = "The return motion's length in milliseconds.") \
	K(SHELF_SLOT_BACK, .key = "shelf.slot.back", .group = TG_SHELF, .kind = TK_BOTH, .type = TT_PATH, .def = -1, .views = TV_SHELVES, \
	  .meaning = "The slot strip drawn under the cart. In a size section: made for that screen's width.") \
	K(SHELF_SLOT_FRONT, .key = "shelf.slot.front", .group = TG_SHELF, .kind = TK_BOTH, .type = TT_PATH, .def = -1, .views = TV_SHELVES, \
	  .meaning = "The slot's lip, drawn over the cart.") \
	K(SHELF_SLOT_PLUGGED, .key = "shelf.slot.plugged", .group = TG_SHELF, .kind = TK_BOTH, .type = TT_PATH, .def = -1, .views = TV_SHELVES, \
	  .meaning = "Drawn while the cart is in, before the fade.") \
	K(SHELF_SLOT_Y, .key = "shelf.slot.y", .group = TG_SHELF, .kind = TK_SIZE, .type = TT_OTHER, .lo = 0, .axis = 1, .def = SHF_AUTO, \
	  .dtext = "under the lines", .views = TV_SHELVES, .what = "a length, or bottom (on the footer)", .meaning = "The slot strip's top.") \
	K(SHELF_OPEN, .key = "shelf.open", .group = TG_SHELF, .kind = TK_THEME, .type = TT_WORD, TK_WORDS(shf_words_open, SHF_OPEN_COUNT), \
	  .def = SHF_OPEN_NONE, .views = TV_ROW | TV_SHELVES, \
	  .meaning = "Opening a game list from the row home view: none, or zoom (the home's cart grows into the Shelf's).") \
	K(SHELF_OPEN_MS, .key = "shelf.open.ms", .group = TG_SHELF, .kind = TK_THEME, .type = TT_MS, .lo = SHF_OPEN_MS_MIN, \
	  .hi = SHF_OPEN_MS_MAX, .def = 250, .views = TV_ROW | TV_SHELVES, .meaning = "zoom: the opening's length in milliseconds.") \
	/* ---- frames: KEY a system, _default (systems without their own) or _folder ---- */ \
	K(FRAME_PICTURE, .key = "frame.<KEY>.picture", .group = TG_FRAMES, .kind = TK_THEME, .type = TT_PATH, .def = -1, .views = TV_SHELVES, \
	  .meaning = "The cart's picture, with frame.<KEY>.cover.") \
	K(FRAME_COVER, .key = "frame.<KEY>.cover", .group = TG_FRAMES, .kind = TK_THEME, .type = TT_OTHER, .def = -1, .views = TV_SHELVES, \
	  .what = "x y w h, whole numbers", .meaning = "The cover window in the picture's pixels, at least 16 x 16.") \
	K(FRAME_LABEL, .key = "frame.<KEY>.label", .group = TG_FRAMES, .kind = TK_THEME, .type = TT_PATH, .def = -1, \
	  .dtext = "the window in panel", .views = TV_SHELVES, .meaning = "The default label: a picture filling the window.") \
	K(FRAME_FIT, .key = "frame.<KEY>.fit", .group = TG_FRAMES, .kind = TK_THEME, .type = TT_WORD, TK_WORDS(shf_words_fit, SHF_FIT_COUNT), \
	  TK_FRAME_DEF("shelf.cover.fit"), .views = TV_SHELVES, .meaning = "The key's own shelf.cover.fit.") \
	K(FRAME_ANCHOR, .key = "frame.<KEY>.anchor", .group = TG_FRAMES, .kind = TK_THEME, .type = TT_WORD, \
	  TK_WORDS(shf_words_anchor, SHF_ANCHOR_COUNT), TK_FRAME_DEF("shelf.cover.anchor"), .views = TV_SHELVES, \
	  .meaning = "The key's own shelf.cover.anchor.") \
	K(FRAME_SHAPE, .key = "frame.<KEY>.shape", .group = TG_FRAMES, .kind = TK_THEME, .type = TT_OTHER, .def = -1, .views = TV_SHELVES, \
	  .what = "w:h, whole numbers 1..64", .meaning = "A bare window's shape for a key without a frame picture.") \
	K(FRAME_SLOT_BACK, .key = "frame.<KEY>.slot.back", .group = TG_FRAMES, .kind = TK_THEME, .type = TT_PATH, .def = -1, \
	  .dtext = "shelf.slot.back", .views = TV_SHELVES, .meaning = "The key's own slot strip under the cart.") \
	K(FRAME_SLOT_FRONT, .key = "frame.<KEY>.slot.front", .group = TG_FRAMES, .kind = TK_THEME, .type = TT_PATH, .def = -1, \
	  .dtext = "shelf.slot.front", .views = TV_SHELVES, .meaning = "The key's own slot lip over the cart.") \
	K(FRAME_LAUNCH, .key = "frame.<KEY>.launch", .group = TG_FRAMES, .kind = TK_THEME, .type = TT_WORD, \
	  TK_WORDS(shf_words_launch, SHF_LAUNCH_COUNT), TK_FRAME_DEF("shelf.launch"), .views = TV_SHELVES, \
	  .meaning = "The key's own launch motion.") \
	K(FRAME_RETURN, .key = "frame.<KEY>.return", .group = TG_FRAMES, .kind = TK_THEME, .type = TT_WORD, \
	  TK_WORDS(shf_words_return, SHF_RETURN_COUNT), TK_FRAME_DEF("shelf.return"), .views = TV_SHELVES, \
	  .meaning = "The key's own return motion.") \
	K(FRAME_OVERLAY, .key = "frame.<KEY>.overlay", .group = TG_FRAMES, .kind = TK_THEME, .type = TT_PATH, .def = -1, .views = TV_SHELVES, \
	  .meaning = "A picture of the frame's size drawn over the cover, untinted.") \
	K(FRAME_TINT, .key = "frame.<KEY>.tint", .group = TG_FRAMES, .kind = TK_THEME, .type = TT_COLOUR, .def = -1, .views = TV_SHELVES, \
	  .what = "a colour rrggbb (the frame is not tinted)", \
	  .meaning = "Tints the frame picture (mid grey takes the colour; highlights and shadows stay).") \
	K(FRAME_MASK, .key = "frame.<KEY>.mask", .group = TG_FRAMES, .kind = TK_THEME, .type = TT_PATH, .def = -1, .views = TV_SHELVES, \
	  .meaning = "A picture of the frame's size whose alpha is where the cover shows.") \
	K(FRAME_SOURCE, .key = "frame.<KEY>.source", .group = TG_FRAMES, .kind = TK_THEME, .type = TT_OTHER, \
	  TK_WORDS(shf_words_source, SHF_SOURCE_COUNT), TK_FRAME_DEF("shelf.cover.source"), .views = TV_SHELVES, \
	  .what = "label, boxart or both, in order of preference", .meaning = "The key's own shelf.cover.source.") \
	K(FRAME_LABEL_RADIUS, .key = "frame.<KEY>.label.radius", .group = TG_FRAMES, .kind = TK_THEME, .type = TT_WHOLE, .lo = 0, \
	  .hi = SHF_RADIUS_MAX, TK_FRAME_DEF("shelf.cover.radius"), .views = TV_SHELVES, \
	  .meaning = "The label window's corner radius in the frame picture's pixels; at most half the cover window.") \
	K(FRAME_LABEL_TEXT, .key = "frame.<KEY>.label.text", .group = TG_FRAMES, .kind = TK_THEME, .type = TT_OTHER, \
	  TK_WORDS(shf_words_text_role, SHF_ROLE_COUNT), .def = -1, .dtext = "auto", .views = TV_SHELVES, \
	  .what = "auto, a colour rrggbb or a colour role (text, text_dim, background, panel, accent, selected_text)", \
	  .meaning = "The default label's text colour: auto (text or background, whichever reads better), rrggbb or a role.") \
	K(FRAME_LABEL_ALIGN, .key = "frame.<KEY>.label.align", .group = TG_FRAMES, .kind = TK_THEME, .type = TT_WORD, \
	  TK_WORDS(shf_words_align, SHF_ALIGN_COUNT), TK_FRAME_DEF("centre"), .views = TV_SHELVES, .meaning = "The default label's text alignment.") \
	K(FRAME_LABEL_AREA, .key = "frame.<KEY>.label.area", .group = TG_FRAMES, .kind = TK_THEME, .type = TT_OTHER, .def = -1, \
	  .dtext = "the whole label", .views = TV_SHELVES, .what = "x y w h in the label picture's pixels", \
	  .meaning = "Where the game's name goes on the default label picture.") \
	/* ---- Flip ---- */ \
	K(SHELF_FLIP, .key = "shelf.flip", .group = TG_FLIP, .kind = TK_THEME, .type = TT_ONOFF, .def = 0, .views = TV_SHELF, \
	  .meaning = "The theme offers Flip (Settings > Game list).") \
	K(FRAME_FLIP_DEPTH, .key = "frame.<KEY>.flip.depth", .group = TG_FLIP, .kind = TK_THEME, .type = TT_DECIMAL, .lo = 0, .hi = THM_MILLION, \
	  TK_FRAME_DEF("0"), .views = TV_FLIP, .what = "a share of the cart's width 0..1", .meaning = "The cart's thickness as a share of its width.") \
	K(FRAME_FLIP_EDGE, .key = "frame.<KEY>.flip.edge", .group = TG_FLIP, .kind = TK_THEME, .type = TT_WORD, \
	  TK_WORDS(shf_words_edge, SHF_EDGE_COUNT), TK_FRAME_DEF("flat"), .views = TV_FLIP, .meaning = "The side's shape.") \
	K(FRAME_FLIP_COLOUR, .key = "frame.<KEY>.flip.colour", .group = TG_FLIP, .kind = TK_THEME, .type = TT_WORD, \
	  TK_WORDS(shf_words_sides, SHF_SIDES_COUNT), TK_FRAME_DEF("edge"), .views = TV_FLIP, \
	  .meaning = "The side's colour: the face's edge, or row by row from it.") \
	K(FRAME_FLIP_MIRROR, .key = "frame.<KEY>.flip.mirror", .group = TG_FLIP, .kind = TK_THEME, .type = TT_DECIMAL, .lo = 0, \
	  .hi = THM_MILLION / 2, TK_FRAME_DEF("0"), .views = TV_FLIP, .what = "a share of the cart's width 0..0.5", \
	  .meaning = "In the left stack the face's left strip shows its right strip mirrored, this share of the width.") \
	K(FRAME_FLIP_SHOWN, .key = "frame.<KEY>.flip.shown", .group = TG_FLIP, .kind = TK_THEME, .type = TT_DECIMAL, .lo = 0, .hi = THM_MILLION, \
	  TK_FRAME_DEF("0.1"), .views = TV_FLIP, .what = "a share of the face 0..1", \
	  .meaning = "The share of a stacked cart's face shown past the cart in front.") \
	K(FRAME_FLIP_RECESS, .key = "frame.<KEY>.flip.recess", .group = TG_FLIP, .kind = TK_THEME, .type = TT_OTHER, TK_FRAME_DEF("none"), \
	  .views = TV_FLIP, .what = "y0 x1 y1 inside the frame picture, then a share of the thickness 0..1", \
	  .meaning = "A slot at each lower corner of the side, in the frame picture's pixels, its depth a share of the thickness.")

enum tk_id {
#define TK_ENUM(id, ...) TK_##id,
	TK_ROWS(TK_ENUM)
#undef TK_ENUM
	TK_COUNT
};

static const struct tk_row tk_rows[TK_COUNT] = {
#define TK_ROW(id, ...) { __VA_ARGS__ },
	TK_ROWS(TK_ROW)
#undef TK_ROW
};

static const char *const tk_group_names[TG_COUNT] = {
	"Theme information", "Views", "Colours", "Fonts", "Chrome", "Backgrounds", "Moves", "Icons", "Home views", "Shelf",
	"Frames", "Flip",
};

/* ES-DE's theme name of each system (its es_systems.xml <theme>), for ${system.theme} in paths: a theme made for ES-DE
 * can bring its per-system pictures under their own names. Every system of systems.h has one (tests/test_themec.py). */
#define TK_SYSTEM_THEMES(X) X("GBA", "gba") X("GBC", "gbc") X("GB", "gb") X("SGB", "sgb") X("NES", "nes") X("SNES", "snes") \
	X("N64", "n64") X("MD", "megadrive") X("SMS", "mastersystem") X("GG", "gamegear") X("SG1000", "sg-1000") \
	X("SEGACD", "segacd") X("32X", "sega32x") X("DC", "dreamcast") X("PS", "psx") X("PSP", "psp") X("PCE", "pcengine") \
	X("NGP", "ngp") X("NGPC", "ngpc") X("WSC", "wonderswancolor") X("WS", "wonderswan") X("SUPA", "supervision") \
	X("PKM", "pokemini") X("PICO8", "pico8") X("PORTS", "ports")

#endif
