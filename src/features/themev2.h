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
/* The theme's text roles drawn in its own faces: the title bar's text, and the home views' texts. */
enum thm_trole { TR_TITLE_BAR, TR_HOME_NAME, TR_HOME_COUNT, TR_HOME_INFO, TR_HOME_HELP, TR_HOME_STATUS, TR_COUNT };
extern const char *const thm_trole_names[TR_COUNT]; /* theme.txt: font.<name>.* */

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
enum { THM_ALIGN_CENTRE, THM_ALIGN_LEFT, THM_ALIGN_COUNT };
enum { THM_CLOCK_APART, THM_CLOCK_JOINED, THM_CLOCK_COUNT };   /* home.status.clock */
enum { THM_ICONS_AFTER, THM_ICONS_BEFORE, THM_ICONS_COUNT };   /* home.status.icons */
enum { THM_FIT_HEIGHT, THM_FIT_COUNT };                        /* home.art.fit */
enum { THM_CART_LABEL_NONE, THM_CART_LABEL_GAME, THM_CART_LABEL_COUNT }; /* home.cart.label */
extern const char *const thm_words_bars[THM_BARS_COUNT];
extern const char *const thm_words_line[THM_LINE_COUNT];
extern const char *const thm_words_row[THM_ROW_COUNT];
extern const char *const thm_words_scroll[THM_SCROLL_COUNT];
extern const char *const thm_words_move[THM_MOVE_COUNT];
extern const char *const thm_words_ease[THM_EASE_COUNT];
extern const char *const thm_words_tint[THM_TINT_COUNT];
extern const char *const thm_words_case[THM_CASE_COUNT];
extern const char *const thm_words_align[THM_ALIGN_COUNT];
extern const char *const thm_words_clock[THM_CLOCK_COUNT];
extern const char *const thm_words_icons[THM_ICONS_COUNT];
extern const char *const thm_words_fit[THM_FIT_COUNT];
extern const char *const thm_words_cart_label[THM_CART_LABEL_COUNT];
/* font.body's words: the menu's cell fonts, in cellfont.h enum pp_font_id's order. */
#define THM_BODY_FONTS 5
extern const char *const thm_body_fonts[THM_BODY_FONTS];

enum thm_v {
	THM_ROLE,                                  /* + enum pp_role_id: 0xRRGGBB, every role resolved */
	THM_FONT_BODY = THM_ROLE + PP_ROLE_COUNT,  /* cellfont.h enum pp_font_id: what Font = Theme uses */
	THM_VIEW_HOME, THM_VIEW_GAMES,             /* enum thm_home_view, thm_games_view: the views used */
	THM_VIEW_HOME_ASKED, THM_VIEW_GAMES_ASKED, /* THM_ASKED_* */
	/* Chrome. */
	THM_BARS,                                  /* title bar and footer: THM_BARS_* */
	THM_TITLE_LINE,                            /* THM_LINE_* */
	THM_TITLE_LINE_PX,                         /* 0: the layout's; else 1..16 */
	THM_ROW,                                   /* the selected row's shape: THM_ROW_* */
	THM_BORDER,                                /* 0..4 px round the art pane, dialogs, Recent's pictures */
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
	THM_HOME_BAR_OPACITY = THM_FONT_CASE + TR_COUNT, /* millionths */
	THM_HOME_STRIPE_OPACITY, THM_HOME_STRIPE_OPACITY_OTHER, THM_HOME_ICON_OPACITY_OTHER, THM_HOME_NAME_SHADOW, /* millionths */
	THM_HOME_HELP_ALIGN, THM_HOME_STATUS_CLOCK, THM_HOME_STATUS_ICONS, THM_HOME_ART_FIT,
	THM_HOME_CART_LABEL,                       /* THM_CART_LABEL_*: the row's carts show the game each list opens on */
	THM_HOME_STRIPES_VISIBLE,                  /* millionths: stripes across the screen */
	THM_HOME_LOGO_X, THM_HOME_LOGO_Y, THM_HOME_LOGO_W, THM_HOME_LOGO_H,
	THM_HOME_CLOCK_X, THM_HOME_CLOCK_Y, THM_HOME_CLOCK_PAD_X, THM_HOME_CLOCK_PAD_Y,
	THM_HOME_STATUS_RIGHT, THM_HOME_STATUS_Y, THM_HOME_STATUS_PAD_X, THM_HOME_STATUS_PAD_Y, THM_HOME_STATUS_GAP,
	THM_HOME_HELP_X, THM_HOME_HELP_BOTTOM, THM_HOME_HELP_PAD_X, THM_HOME_HELP_PAD_Y, THM_HOME_HELP_MARGIN,
	THM_HOME_INFO_Y, THM_HOME_INFO_PAD_X, THM_HOME_INFO_PAD_Y, THM_HOME_INFO_MARGIN,
	THM_HOME_ROW_X, THM_HOME_ROW_Y, THM_HOME_ROW_STEP, THM_HOME_ICON_SIZE, THM_HOME_ICON_SIZE_SELECTED,
	THM_HOME_NAME_X, THM_HOME_NAME_Y, THM_HOME_NAME_W, THM_HOME_COUNT_X, THM_HOME_COUNT_Y,
	THM_COUNT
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

#endif
