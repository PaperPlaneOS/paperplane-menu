/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: a theme's values (PPTHM2), the "values" item of its pack (themepack.h): every value the menu draws
 * a theme with, resolved by the theme converter (tools/themec) for one screen size. Pure: no I/O. Shared with the
 * converter, which writes the item with thm_encode; the menu reads it with thm_decode. Hangar - List and Hangar - Grid
 * are built in (thm_hangar), not packs.
 *
 * A theme picks one view per screen and styles it; it never changes layout or behaviour. Colours are roles
 * (theme.h), resolved with the settings at run time (pp_roles_resolve). Lengths are pixels of the pack's screen size.
 * Opacities and the stripes' count are millionths (THM_MILLION).
 *
 * The item, little-endian:
 *   0    8                "PPTHM2\0\0"
 *   8    4                THM_COUNT, the number of values
 *   12   4                THM_FACES, the number of face names
 *   16   4                FNV-1a (32 bit) of every byte after this field
 *   20   4 x THM_COUNT    the values, int32, in enum thm_v's order
 *   then THM_FACES x THM_FACE_NAME bytes: the theme's font faces' names (1..THM_FACE_NAME-1 of a-z 0-9 "-", then NULs;
 *   all NULs: no face), face 1 first.
 * Refused whole: another magic, size, count or checksum, or a value out of its range (thm_check). */
#ifndef PP_THEMEV2_H
#define PP_THEMEV2_H

#include <stddef.h>
#include <stdint.h>

#include "theme.h"

#define THM_MILLION 1000000
#define THM_FACES 8
#define THM_FACE_NAME 24
/* The text items a theme may move and style (theme.txt <screen>.<item>.*): home the systems page, games every game
 * list. Each has a place of its own (thm_place) or the view's, and its own colour, face, size and case. */
enum thm_item { TI_HOME_NAME, TI_HOME_COUNT, TI_HOME_INFO, TI_HOME_HELP, TI_HOME_CLOCK, TI_HOME_STATUS, TI_GAMES_NAME,
                TI_GAMES_PLACE, TI_GAMES_CLOCK, TI_GAMES_STATUS, TI_COUNT };
extern const char *const thm_item_names[TI_COUNT]; /* "home.name" ... */
/* The theme's text roles drawn in its own faces: the title bar's text, then each text item's (TR_ITEM). */
enum thm_trole { TR_TITLE_BAR, TR_HOME_NAME, TR_HOME_COUNT, TR_HOME_INFO, TR_HOME_HELP, TR_HOME_CLOCK, TR_HOME_STATUS,
                 TR_GAMES_NAME, TR_GAMES_PLACE, TR_GAMES_CLOCK, TR_GAMES_STATUS, TR_COUNT };
#define TR_ITEM(item) (1 + (item))
extern const char *const thm_trole_names[TR_COUNT]; /* "title_bar", then the items' names */

/* The views the menu has, each at version 1. A theme asking for another (or a later version) gets the screen's
 * default view (home list, games list-preview); THM_VIEW_*_ASKED records what it asked for. */
enum thm_home_view { HV_LIST, HV_GRID, HV_ARTWORK, HV_ROW, HV_COUNT };
enum thm_games_view { GV_LIST_PREVIEW, GV_SHELF, GV_COUNT }; /* GV_SHELF: the pack holds a "shelf" item (shelfv.h) */
extern const char *const thm_home_views[HV_COUNT];
extern const char *const thm_games_views[GV_COUNT];
/* THM_VIEW_*_ASKED: the asked view was used, or another was asked for (unknown name or version). */
enum { THM_ASKED_USED = 0, THM_ASKED_OTHER = 1 };

/* The words of the per-theme keys, each list in its enum's order (theme.txt values). */
enum { THM_BARS_FILLED, THM_BARS_NONE, THM_BARS_COUNT };
enum { THM_LINE_SOLID, THM_LINE_DOTTED, THM_LINE_NONE, THM_LINE_COUNT };
enum { THM_ROW_BAR, THM_ROW_ROUNDED, THM_ROW_NOTCHED, THM_ROW_COUNT };
enum { THM_SCROLL_BAR, THM_SCROLL_NONE, THM_SCROLL_COUNT };
enum { THM_BG_NONE, THM_BG_PICTURE, THM_BG_TILE, THM_BG_COUNT };
enum { THM_MOVE_SLIDE, THM_MOVE_CUT, THM_MOVE_COUNT };
enum { THM_EASE_CUBIC_OUT, THM_EASE_LINEAR, THM_EASE_COUNT };
enum { THM_TINT_ROLE, THM_TINT_NONE, THM_TINT_COUNT };
enum { THM_CASE_AS_IS, THM_CASE_UPPER, THM_CASE_COUNT };
enum { THM_LOGO_ON, THM_LOGO_OFF, THM_LOGO_LIGHT, THM_LOGO_DARK, THM_LOGO_COUNT }; /* title.logo */
enum { THM_ALIGN_LEFT, THM_ALIGN_CENTRE, THM_ALIGN_RIGHT, THM_ALIGN_COUNT }; /* <item>.align */
enum { THM_AREA_SCREEN, THM_AREA_CONTENT, THM_AREA_COUNT };   /* <item>.area */
enum { THM_CLOCK_APART, THM_CLOCK_JOINED, THM_CLOCK_COUNT };   /* home.status.clock, games.status.clock */
enum { THM_ICONS_AFTER, THM_ICONS_BEFORE, THM_ICONS_COUNT };   /* home.status.icons, games.status.icons */
enum { THM_FIT_HEIGHT, THM_FIT_COUNT };                        /* home.art.fit */
enum { THM_CART_LABEL_NONE, THM_CART_LABEL_GAME, THM_CART_LABEL_COUNT }; /* home.cart.label */
/* theme.uses: its words, then labels in a theme whose Arcade cabinet shows screenshots first (themec.c). */
enum { THM_USES_NONE, THM_USES_LABELS, THM_USES_BOXART, THM_USES_WORDS, THM_USES_LABELS_ARCADE = THM_USES_WORDS, THM_USES_COUNT };
enum { THM_TEXT_SIZE_SMALL, THM_TEXT_SIZE_BODY, THM_TEXT_SIZE_COUNT };   /* games.synopsis.text_size */
extern const char *const thm_words_bars[THM_BARS_COUNT];
extern const char *const thm_words_line[THM_LINE_COUNT];
extern const char *const thm_words_row[THM_ROW_COUNT];
extern const char *const thm_words_scroll[THM_SCROLL_COUNT];
extern const char *const thm_words_move[THM_MOVE_COUNT];
extern const char *const thm_words_ease[THM_EASE_COUNT];
extern const char *const thm_words_tint[THM_TINT_COUNT];
extern const char *const thm_words_case[THM_CASE_COUNT];
extern const char *const thm_words_logo[THM_LOGO_COUNT];
extern const char *const thm_words_align[THM_ALIGN_COUNT];
extern const char *const thm_words_area[THM_AREA_COUNT];
extern const char *const thm_words_clock[THM_CLOCK_COUNT];
extern const char *const thm_words_icons[THM_ICONS_COUNT];
extern const char *const thm_words_fit[THM_FIT_COUNT];
extern const char *const thm_words_cart_label[THM_CART_LABEL_COUNT];
extern const char *const thm_words_uses[THM_USES_COUNT];
extern const char *const thm_words_text_size[THM_TEXT_SIZE_COUNT];
/* font.body's words: the menu's cell fonts, in cellfont.h enum pp_font_id's order. */
#define THM_BODY_FONTS 5
extern const char *const thm_body_fonts[THM_BODY_FONTS];

/* A text item's values. PLACED: drawn at its own place (X, Y, origin OX OY, box width W, PAD round the text), else in
 * the view's own (the title bar's clock and status, the Shelf's lines under the carts; list-preview has none for the
 * name and the place, which are then not drawn). On the artwork and row views every item the view draws is placed:
 * its place is the view's unless the theme gave one. X, Y: px of the screen, the point of the box OX OY (millionths of
 * its width and height) is at, at Normal (Y) and Large (Y_LARGE) text. W: 0 the box fits the text (cut at the screen's
 * edge), else the text is cut or aligned (ALIGN, THM_ALIGN_*) inside it. COLOUR: 0 the view's, THM_COLOUR_ROLE | a
 * colour role (theme.h enum pp_role_id), THM_COLOUR_RGB | rrggbb. BAR: millionths, a bar in panel under the box. */
enum thm_iv { TIV_PLACED, TIV_VISIBLE, TIV_X, TIV_Y, TIV_Y_LARGE, TIV_OX, TIV_OY, TIV_W, TIV_ALIGN, TIV_COLOUR, TIV_PAD_X,
              TIV_PAD_Y, TIV_BAR, TIV_COUNT };
#define THM_ITEM_N 130 /* TI_COUNT * TIV_COUNT */
#define THM_IV(item, v) (THM_ITEM + (item) * TIV_COUNT + (v))
#define THM_COLOUR_ROLE 0x01000000
#define THM_COLOUR_RGB 0x02000000

enum thm_v {
	THM_ROLE,                                  /* + enum pp_role_id: 0xRRGGBB, every role resolved */
	THM_FONT_BODY = THM_ROLE + PP_ROLE_COUNT,  /* cellfont.h enum pp_font_id: what Font = Theme uses */
	THM_VIEW_HOME, THM_VIEW_GAMES,             /* enum thm_home_view, thm_games_view: the views used */
	THM_VIEW_HOME_ASKED, THM_VIEW_GAMES_ASKED, /* THM_ASKED_* */
	THM_USES,                                  /* THM_USES_*: the scraped artwork the theme works best with */
	/* Chrome. */
	THM_BARS,                                  /* title bar and footer: THM_BARS_* */
	THM_TITLE_LINE,                            /* THM_LINE_* */
	THM_TITLE_LINE_PX,                         /* 0: the layout's; else 1..16 */
	THM_TITLE_LOGO,                            /* THM_LOGO_*: the logo before the home's title */
	THM_ROW,                                   /* the selected row's shape: THM_ROW_* */
	THM_BORDER,                                /* 0..4 px round List + preview's box art, dialogs, Recent's pictures */
	THM_SCROLL,                                /* THM_SCROLL_* */
	/* Backgrounds (pictures in the pack: "bg", "home/bg"). */
	THM_BG,                                    /* THM_BG_*: what "bg" is (a full-screen picture or a tile) */
	THM_HOME_BG,                               /* 1: "home/bg", the home view's own full-screen picture */
	/* Animation. */
	THM_MOVE_KIND, THM_MOVE_MS, THM_MOVE_EASE, THM_MOVE_PILE, THM_FADE_IN_MS,
	THM_ICON_TINT,                             /* THM_TINT_* */
	/* Text roles: face (0 the menu's own font, 1..THM_FACES a face), pixel size at Normal and Large text, case. */
	THM_FONT_FACE,
	THM_FONT_PX = THM_FONT_FACE + TR_COUNT,
	THM_FONT_PX_LARGE = THM_FONT_PX + TR_COUNT,
	THM_FONT_CASE = THM_FONT_PX_LARGE + TR_COUNT,
	/* The home views' values: artwork (stripes) and row. */
	THM_HOME_STRIPE_OPACITY = THM_FONT_CASE + TR_COUNT, /* millionths */
	THM_HOME_STRIPE_OPACITY_OTHER, THM_HOME_ICON_OPACITY_OTHER, THM_HOME_NAME_SHADOW, /* millionths */
	THM_HOME_STATUS_CLOCK, THM_HOME_STATUS_ICONS, THM_HOME_ART_FIT,
	THM_HOME_CART_LABEL,                       /* THM_CART_LABEL_*: the row's carts show the game each list opens on */
	THM_HOME_STRIPES_VISIBLE,                  /* millionths: stripes across the screen */
	THM_HOME_LOGO_X, THM_HOME_LOGO_Y, THM_HOME_LOGO_W, THM_HOME_LOGO_H,
	THM_HOME_ROW_X, THM_HOME_ROW_Y, THM_HOME_ROW_STEP, THM_HOME_ICON_SIZE, THM_HOME_ICON_SIZE_SELECTED,
	/* The text items' extras: the status's gap (px), and its clock and icons (THM_CLOCK_*, THM_ICONS_*) for the game
	 * lists; the least room between the help's and the info line's bars and the screen's edges (px). */
	THM_HOME_STATUS_GAP, THM_GAMES_STATUS_GAP, THM_GAMES_STATUS_CLOCK, THM_GAMES_STATUS_ICONS,
	THM_HOME_HELP_MARGIN, THM_HOME_INFO_MARGIN,
	/* List + preview's right side (games.art.*, games.rating.*, games.synopsis.*, games.year.*; preview.h): each part
	 * drawn (1) or not (0); placed (1) or in the view's own box (0: layout.h pp_layout.art, .rating, .synopsis); a
	 * placed box's x, y, w and h in millionths of the preview's (layout.h pp_layout.preview); the year's and the
	 * stars' alignment in their row (THM_ALIGN_*); the filled and empty stars', the synopsis's and the year's colours
	 * as a text item's (0: the view's); the synopsis's and the year's text size (THM_TEXT_SIZE_*). The year shares
	 * the stars' row. */
	THM_LP_ART_VISIBLE, THM_LP_ART_PLACED, THM_LP_ART_X, THM_LP_ART_Y, THM_LP_ART_W, THM_LP_ART_H,
	THM_LP_RATING_VISIBLE, THM_LP_RATING_PLACED, THM_LP_RATING_X, THM_LP_RATING_Y, THM_LP_RATING_W, THM_LP_RATING_H,
	THM_LP_RATING_ALIGN, THM_LP_RATING_COLOUR, THM_LP_RATING_COLOUR_EMPTY,
	THM_LP_SYNOPSIS_VISIBLE, THM_LP_SYNOPSIS_PLACED, THM_LP_SYNOPSIS_X, THM_LP_SYNOPSIS_Y, THM_LP_SYNOPSIS_W,
	THM_LP_SYNOPSIS_H, THM_LP_SYNOPSIS_COLOUR, THM_LP_SYNOPSIS_SIZE, THM_LP_YEAR_VISIBLE, THM_LP_YEAR_COLOUR,
	/* The text items: TIV_COUNT values each, THM_IV(item, TIV_*). */
	THM_ITEM,
	THM_COUNT = THM_ITEM + THM_ITEM_N
};

struct pp_thm {
	int32_t v[THM_COUNT];
	char face[THM_FACES][THM_FACE_NAME]; /* face[i] is face i + 1 */
};

#define THM_MAGIC "PPTHM2\0\0"
#define THM_HEAD 20
#define THM_BYTES (THM_HEAD + 4 * THM_COUNT + THM_FACES * THM_FACE_NAME)

/* The pack's item names (themepack.h). {SYS} is a system's folder name (systems.h), "_default" (any system without
 * a picture of its own) or "_settings" (the Settings entry); {face} a face's name, "cjk" the Chinese atlases. */
#define THM_ITEM_VALUES "values"         /* this file */
#define THM_ITEM_META "meta"             /* text: name, id, version, author, licence, views, the converter's version */
#define THM_ITEM_BG "bg"                 /* PPIMGZ1, opaque: the screen-size picture or the tile */
#define THM_ITEM_HOME_BG "home/bg"       /* PPIMGZ1, opaque, the screen's size */
#define THM_ITEM_ART "home/art/%s"       /* artwork: as tall as the screen */
#define THM_ITEM_LOGO "home/logo/%s"     /* artwork's logo, fitted to the logo box */
#define THM_ITEM_ICON "home/icon/%s"     /* row: the icon at home.icon.size */
#define THM_ITEM_ICON_SEL "home/icon-sel/%s" /* row: the icon at home.icon.size_selected */
#define THM_ITEM_FONT "font/%s-%d"       /* PPFONT1 ("cjk": PPFONT2) at that pixel size */
#define THM_DEFAULT_KEY "_default"
#define THM_SETTINGS_KEY "_settings"
#define THM_CJK_FACE "cjk"

/* A community theme's stamp (themes_dir.h) starts with this line, naming the converter that built it: the count of
 * values, the count of Shelf values (shelfv.h SHF_COUNT) and PP_THEMEC_ID, the Makefile's checksum of the converter's
 * sources. The menu takes a build whose stamp starts with another line as stale and builds it again. */
#define THM_STAMP_HEAD "ppthemec %d.%d %s\n" /* THM_COUNT, SHF_COUNT, PP_THEMEC_ID */

/* Hangar's values: List (grid 0) or Grid (grid 1): Hangar's roles, Ubuntu, filled bars, a solid title line of the
 * layout's height, bar rows, no border, scroll bars, no background picture. */
void thm_hangar(struct pp_thm *t, int grid);
/* The theme's roles, as given (before the settings). */
void thm_roles(const struct pp_thm *t, struct pp_roles *out);
/* The face name of a text role ("" for the menu's own font). */
const char *thm_face(const struct pp_thm *t, int trole);
/* 0 when every value is in its range and every face a text role names exists, else -1 with why set. Pure. */
int thm_check(const struct pp_thm *t, char *why, size_t whylen);
/* The item's bytes (THM_BYTES into out, len at least that): 0, or -1 when len is short or thm_check refuses. */
int thm_encode(const struct pp_thm *t, uint8_t *out, size_t len, char *why, size_t whylen);
/* The item read back: 0, or -1 with *t cleared and why set. */
int thm_decode(struct pp_thm *t, const uint8_t *b, size_t len, char *why, size_t whylen);
/* The index of word in a list of n, or -1. */
int thm_word(const char *const *list, int n, const char *word);

/* A placed text item's box (its bar) and its text's top left inside it. */
struct thm_box { int x, y, w, h, tx, ty; };
/* Where a placed item goes at Text size large (0 Normal, 1 Large), for content cw x ch px (its text; the status: its
 * texts and icons): the box is W wide (0: cw and the pad), ch and the pad high, its point OX OY at X, Y (the offsets
 * rounded down; home.info's across rounded up, as that line was always centred), its left edge never left of the
 * screen's; the text at the pad, aligned in a wider box. Pure: the menu draws with it, the converter checks layouts
 * with it. */
void thm_place(const struct pp_thm *t, int item, int large, int cw, int ch, struct thm_box *b);
/* The artwork and row views' layout check (the converter's and the host tests'): every item the view draws on the
 * screen and clear of the others, of the logo or the icons; the names inside home.name's box (row) or the logo box
 * (artwork); the info line and the help within their margins; with need_cover, every text in its role's atlas.
 * Measured by the caller: a text's width in a role's font (the menu's where it lacks a character), a role's line,
 * whether a role's atlas has every character of a text (1 for a role in the menu's own font), the help's width once its
 * gaps are narrowed to fit. 0, or -1 with why. */
struct thm_measure {
	void *u;
	int (*width)(void *u, int trole, const char *s);
	int (*height)(void *u, int trole);
	int (*covers)(void *u, int trole, const char *s);
	int (*help_width)(void *u, const char *hints, int max); /* the help line fitted to max as the view draws it */
};
struct thm_texts {
	const char *const *titles; /* every system's name and "Settings" */
	int ntitles;
	const char *const *hints;  /* the help's lines */
	int nhints;
	const char *count;         /* the widest count: "9999 games" */
	const char *const *clocks; /* the widest clocks: "12:59 am", "12:59 pm" */
	int nclocks;
	const char *const *osd;    /* the messages in the clock's place: "Vol 100", "Brightness 10" */
	int nosd;
	const char *join;          /* the info line's form: the name, a dot, the count */
	int need_cover;
};
/* The status's widest content: "TEST  100%", the gap, the battery's, Wi-Fi's and Bluetooth's icons (52 px at 1x) and
 * the icons' height. */
#define THM_STATUS_TEXT "TEST  100%"
#define THM_STATUS_ICONS_W 52
#define THM_STATUS_ICONS_H 14
int thm_home_check(const struct pp_thm *t, int w, int h, int large, const struct thm_measure *m, const struct thm_texts *x,
                   char *why, size_t whylen);
/* The info line's and the help's widest text: the screen less their pads and margins (help with origin x 0: from its
 * place to the margin). */
int thm_info_max(const struct pp_thm *t, int sw);
int thm_help_max(const struct pp_thm *t, int sw);

#endif
