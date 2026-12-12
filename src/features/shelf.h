/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the Shelf, a game-list view (themev2.h GV_SHELF): a row of covers, the selected one in the middle
 * at its large size, the others at the side size and opacity, each in its system's frame (or bare, with a border);
 * under the row a ledge, a marker under the selected cart, the game's name and its place ("8/14"). Everything the
 * look chooses is the pack's "shelf" item (shelfv.h); colours are the roles in force (ui_colours.h). A frame's
 * overlay goes over its cover and over a clip playing in it.
 *
 * Covers come from the cover cache (covers.h); until a cover is in, its frame shows the default label (the theme's
 * label picture, or the panel colour with the system's short name), with the game's name printed on it. Pictures are
 * the pack's, read by its loader (carousel.h cr_picture). Drawing never waits for the card.
 *
 * Launch and return motions: insert (the selected cart slides into the slot), zoom (its cover grows to fill the
 * screen) and eject (the cart rises from the slot to its place after a game). The launch's motion is drawn while the
 * game starts (main.c): the screen without the selected cart is drawn once into a buffer (shelf_motion_under), then
 * each frame copies it and draws the cart and the slot's front over it (shelf_motion_draw). */
#ifndef PP_SHELF_H
#define PP_SHELF_H

#include <stddef.h>
#include <stdint.h>

#include "pp.h"

struct shf_values;

/* What the Shelf shows: the system (its folder name: the entry's key and the default label's short name), the
 * items, the selection, and the room between the bars. name(): item i's name, its shown bytes and whether it is a
 * folder; cover(): item i's cover (covers.h), or NULL for none. */
struct shelf_view {
	const struct shf_values *sv;
	const char *sys;
	int n, sel;
	const char *(*name)(void *u, int i, size_t *shown, int *is_dir);
	void *u;
	int top, bottom;       /* the title bar's bottom, the footer's top */
	int plain_bg;          /* the background is a plain colour (the name's marquee may repaint it) */
	int fade_in_ms;        /* the theme's fade_in_ms */
	int move_ms, move_pile, move_linear; /* the theme's move */
};

/* The whole row, the ledge, the marker, the lines and the slot, into pp_frame. */
void shelf_draw(const struct shelf_view *v);
/* A move: the selection went from `from` to v->sel (wrapped: round an end: a cut, no slide). */
void shelf_move(const struct shelf_view *v, int from, int wrapped);
/* 1 while the row slides, a cover fades in or the return motion plays (the screen wants frames). */
int shelf_animating(void);
/* Every pack picture the last frame drew (frames, labels, slots) was in (host tests' waits). */
int shelf_pictures_in(void);
/* The selected cover's window on screen at rest (the clip's box): 0, or -1 when there is none. */
int shelf_window(const struct shelf_view *v, int *x, int *y, int *w, int *h);
/* The clip's frame in the selected cover's window (a new frame with nothing else to change). */
void shelf_draw_clip(const struct shelf_view *v);
/* The moves since the last call (a test boot's line for a run of moving frames). */
int shelf_moves(void);
/* The view has changed (another folder or theme): moves and motions stop. */
void shelf_reset(void);

/* The launch's motion for the selected item (shelfv.h SHF_LAUNCH_*: fade, insert or zoom) and its length. */
int shelf_launch_kind(const struct shelf_view *v, int *ms);
/* pp_frame (a buffer of the screen's size, swapped in by the caller) is drawn without the selected cart and the
 * slot's front; the cart's place is kept for shelf_motion_draw. 1 while that draw is under way (shelf_draw leaves
 * them out). */
void shelf_motion_hide(int on);
void shelf_motion_begin(const struct shelf_view *v);
/* A frame of the launch's motion at elapsed ms (0..its length) over under (the screen without the cart), into pp_frame. */
void shelf_motion_draw(const pp_px *under, int elapsed_ms);
/* The return motion after a game (shelf.return = eject): armed at the launch, started by the menu's first frame
 * after the game; any key ends it (shelf_return_end). */
void shelf_return_arm(const struct shelf_view *v);
void shelf_return_end(void);
void shelf_return_start(void);

/* Pure, for the tests: the easing of shelf.launch.ease (shelfv.h SHF_EASE_*) at t in 0..1. */
float shelf_ease(int ease, float t);

#endif
