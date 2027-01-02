/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: a theme's pack (themepack.h) and the home views drawn from it: artwork (Art Book Next: the systems'
 * artwork as a row of stripes, the selected one in the middle with its logo, a line with its name and game count) and
 * row (Pixel: a background picture, the systems' icons in a row, the selected one larger at a fixed place, its name
 * and count where the theme puts them); in both the clock, the status and the button help. Everything the look
 * chooses (the view, where, how big, opacities, fonts, the move and its timing) is the pack's values (themev2.h);
 * colours are the roles in force (ui_colours.h). This file holds no theme's values. Pure drawing into pp_frame from a
 * list of entries; the pack, its values, pictures and fonts are read on a thread of its own, so nothing here waits
 * for the card. Nothing here runs before the first frame, or at all with a Hangar theme. */
#ifndef PP_CAROUSEL_H
#define PP_CAROUSEL_H

#include <stddef.h>
#include <stdint.h>

#include "pp.h"
#include "themev2.h"

struct cr_item {
	const char *title; /* the system's name, or "Settings" */
	const char *key;   /* its picture files' name (the system's folder); NULL: the theme's Settings entry */
	const char *count; /* "3 games", or NULL (not known yet, or nothing to show) */
};

/* The status icons' colours where the theme gives them: fg the icons, dim an icon that is on but not connected,
 * paper the background under them. */
struct cr_ink { pp_px fg, dim, paper; };

/* What sits round the carousel. */
struct cr_chrome {
	const char *hints;   /* the footer's hints ("X Search    Start Settings    Select Recent"), or a message */
	const char *short_hints; /* drawn instead where hints do not fit the theme's place for them; NULL: none */
	int message;         /* hints is a message: one colour */
	const char *clock;   /* the clock, or a message in its place, or "" */
	int clock_message;   /* clock is a message */
	const char *status;  /* text in the status bar ("87%", "TEST  87%"), or "" */
	int icons_w, icons_h;  /* room right of the status text for icons drawn by icons() */
	/* At the room's top left; ink NULL: in the menu's own colours. */
	void (*icons)(int x, int y, const struct cr_ink *ink);
};

/* A move in progress: the selection before it, where the carousel started in steps right of rest (+1
 * after Right, -1 after Left, further where a key came during a move), and how far it is, 0..1. */
struct cr_move { int from; float start; float t; };

/* The theme's folder (its <W>x<H>.pack for this screen's size), and what to call (from the loader thread) when
 * something is in. Starts the loader on the pack and its values (a pack or values missing or refused refuses the
 * theme). instant: opened at boot, so the first screen's pictures show without a fade. Another folder than the one
 * open: that one is closed first (cr_close). */
void cr_open(const char *dir, void (*wake)(void), int instant);
/* Everything of the open theme goes: the loader's queue is dropped, the job it is on finished, the pictures and fonts
 * freed, the pack closed. UI thread; waits at most for one item's read and decode. */
void cr_close(void);
/* The folder open ("" when closed). */
const char *cr_dir(void);
enum { CR_CLOSED, CR_LOADING, CR_READY, CR_REFUSED };
/* Where the values are: not opened, being read, read, or refused (cr_why says why; draw Hangar - List). */
int cr_state(void);
const char *cr_why(void);
/* The pack's values once read (CR_READY), else NULL. */
const struct pp_thm *cr_values(void);
/* Settings > Background is not Theme: the home view's background picture is not drawn (nor read, if not in yet); the
 * background role's colour instead. UI thread, before cr_draw. */
void cr_plain_background(int plain);
/* The chrome's items (chrome.h), for every screen but the pack's own home views: the background picture or tile
 * ("bg") and the title bar's font (font.title_bar at the text size). cr_chrome_request asks for them, each next after
 * the job under way (the caller asks once the home view's first screen is up, or at once where another screen shows);
 * cr_chrome_ready: 1 when each the theme has is in (or known missing), or the values are not read. UI thread. */
void cr_chrome_request(void);
int cr_chrome_ready(void);
/* The title bar's font once in (asked for when not yet), else NULL: none in the theme (the menu's title font), not in
 * yet, or missing. It carries no wide characters (Chinese titles are drawn in the menu's font). *upper: the theme asks
 * for the title in capitals (font.title_bar.case). */
struct pp_aafont;
const struct pp_aafont *cr_title_font(int *upper);
/* The background picture or tile once in, Background at Theme: w x h pixels, 0x00RRGGBB (opaque), *tile 1 for a tile;
 * else NULL. Held until the pack closes (cr_close). */
const uint32_t *cr_background(int *w, int *h, int *tile);
/* The home view's own background picture ("home/bg", the screen's size) once in, Background at Theme (asked for when
 * not yet); else NULL. Held as cr_background's. */
const uint32_t *cr_home_background(int *w, int *h);
/* Per-system backgrounds (themebg.h), Background at Theme. cr_system_background: the picture a game list of system key
 * draws (home 0), or the home with entry key selected (home 1; key NULL: the Settings entry), the screen's size,
 * 0x00RRGGBB, asked for when not in (next after the job under way); NULL when the theme gives it none here (the
 * theme's own background applies: cr_home_background, cr_background) or it is not in yet (*waiting 1). Valid until the
 * next call of either function. cr_system_background_ahead: the same picture read ahead, behind the rest. UI thread. */
const uint32_t *cr_system_background(const char *key, int home, int *waiting);
void cr_system_background_ahead(const char *key, int home);
/* Host tests: 1 when no per-system picture is being read and (home 1) the home's last frame drew its selection's
 * background, no fade under way. */
int cr_bg_settled(int home);
/* Test boots: the home's background fades drawn since the last call (frames, their mixing in ms, the system faded to
 * last). */
void cr_bg_fade_stats(unsigned *frames, double *avg_ms, double *max_ms, const char **sys);
/* s in the case a text role asks for (themev2.h enum thm_trole): s itself, or its capitals in buf. */
const char *cr_case(int trole, const char *s, char *buf, size_t len);
/* The Shelf's values (shelfv.h) once the theme's are read, for a theme whose game-list view is the Shelf; else NULL
 * (why: "" none asked for, else why the item was refused: then the list-preview view is drawn). */
struct shf_values;
const struct shf_values *cr_shelf(const char **why);
/* A picture of the pack by its item name (the Shelf's frames, labels, slots: shelfv.h THM_ITEM_*), asked for the first
 * time it is named; NULL until it is in. *in: 0 not in yet, 1 in, -1 missing (not in the pack, or damaged).
 * *ready_ms (may be NULL): when it came in, for a fade. Held until the pack closes. UI thread. */
struct pp_img;
const struct pp_img *cr_picture(const char *name, int *in, uint64_t *ready_ms);
/* Microseconds the pack's open and its values took. */
uint64_t cr_theme_us(void);
/* The theme's move: its length in ms (0: none), the most steps a held key piles up, and its easing. */
int cr_move_ms(void);
int cr_move_pile(void);
float cr_ease(float t);
/* The text size: 0 Normal, 1 Large (Settings > Text size). */
void cr_text_size(int large);
/* The screen with it[sel] selected (the values' artwork or row view), at rest (mv NULL) or moving; black while the
 * values are read; the background and the clock and status bars only until the first screen's visible pictures are
 * in (cr_shown). */
void cr_draw(const struct cr_item *it, int n, int sel, const struct cr_move *mv, const struct cr_chrome *ch);
/* The row view (a Shelf's opening zoom, ui.c): cr_hide_selected(1) leaves the selected entry's icon out of cr_draw;
 * cr_selected_icon gives that icon at its selected size as it is drawn with it[sel] selected at rest (mv NULL) or in a
 * move, and its centre (*cx, *cy), or NULL (another view, or not in or still fading in). UI thread. */
struct pp_img;
void cr_hide_selected(int on);
const struct pp_img *cr_selected_icon(const struct cr_item *it, int n, int sel, const struct cr_move *mv, int *cx, int *cy);
/* 1 when every picture and font sel's screen shows is in (or known missing); *all when every entry's is. */
int cr_ready(const struct cr_item *it, int n, int sel, int *all);
/* The first screen is up: its visible pictures were in (before, cr_draw draws the background and bars only;
 * with n 0, while the systems are not known, the same, and the fonts start loading). */
int cr_shown(void);
/* Row view, home.cart.label = game (ui.c): an entry's icon sizes once its icons are in (1; else 0). cr_label: its cart
 * with its game's label at those sizes, drawn in place of its icon (fading in over it with fade, else at once), taken
 * over (small and big are emptied); NULL or empty: none, its icon again. Returns the bytes of every entry's held. UI
 * thread; they go with the pack (cr_close). */
int cr_icon_sizes(const char *key, int *w, int *h, int *sel_w, int *sel_h);
size_t cr_label(const char *key, struct pp_img *small, struct pp_img *big, int fade);
int cr_has_label(const char *key); /* 1: an entry with its labelled cart (the pack's own: none after it closed) */
/* Row view: the steps left and right of the selected entry's place whose icons can reach the screen at rest (1); 0
 * not the row view. */
int cr_row_reach(int *left, int *right);
/* 1 while a picture that has just arrived is still fading in: until a frame has drawn it whole. */
int cr_fading(void);

/* The text items (themev2.h enum thm_item) on the game lists (games 1) and the list and grid homes (games 0), from the
 * values once read; UI thread. cr_item_placed: the theme gives the item a place of its own on that screen and shows it
 * (the title bar then leaves it out; the Shelf's lines under the carts likewise). cr_item_hidden: visible = off.
 * cr_item_colour: its own colour, else def. cr_item_draw: a placed item's text s (in its case, face and colour, def
 * where it has none) in its box. cr_items_status: the placed clock and status of that screen, from ch as the home
 * views draw them (def: the texts' colour where the items have none). Their fonts come with the chrome's
 * (cr_chrome_request). */
int cr_item_placed(int item, int games);
int cr_items_placed(int games); /* how many items are placed on that screen */
int cr_item_hidden(int item);
pp_px cr_item_colour(int item, pp_px def);
void cr_item_draw(int item, const char *s, pp_px def);
void cr_items_status(const struct cr_chrome *ch, int games, pp_px def);
/* The leftmost x of the boxes of the items placed on that screen that reach into the title bar (title_h high), for
 * the clock and status in ch and a game list's name and place (INT_MAX: none): the title ends before it. */
int cr_items_title_left(int games, int title_h, const struct cr_chrome *ch, const char *name, const char *place);

/* What loading cost so far: items read from the pack, their bytes, microseconds on the loader thread (the pack's
 * index and values included), decoded bytes held, and entries with no picture of their own. */
struct cr_stats { int items; size_t item_bytes; uint64_t load_us; size_t held_bytes; int missing; };
void cr_stats(struct cr_stats *s);

/* Host tests (ui.c pp_ui_layout_check): the pack for w x h, its values and fonts read now from the folder; for the
 * artwork and row views, in a text size, themev2.h thm_home_check with the menu's texts (list and grid: nothing here).
 * 0, or -1 and why. */
int cr_layout_check(const char *dir, int w, int h, int large, const char *const *titles, int ntitles,
                    const char *const *hints, int nhints, const char *const *rhints, int nrhints, char *why, size_t whylen);

#endif
