/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the Shelf, a game-list view (themev2.h GV_SHELF): a row of covers, the selected one in the middle
 * at its large size, the others at the side size and opacity, each in its system's frame (or bare, with a border);
 * under the row a ledge, a marker under the selected cart, the game's name and its place ("8/14"). Everything the
 * look chooses is the pack's "shelf" item (shelfv.h); colours are the roles in force (ui_colours.h). A frame's
 * overlay goes over its cover. The Shelf plays no game clips (Show preview video is for List + preview).
 *
 * Covers come from the cover cache (covers.h); until a cover is in, its frame shows the default label (the theme's
 * label picture, or the panel colour with the system's short name), with the game's name printed on it. Pictures are
 * the pack's, read by its loader (carousel.h cr_picture). Drawing never waits for the card.
 *
 * Launch and return motions: insert (the selected cart slides into the slot until it is seated), zoom (the whole
 * cart, as the screen at rest shows it, grows to at most 1.5 times its size) and eject (the cart rises from the slot to its place after a game). The
 * launch's motion is drawn while the game starts (main.c): the screen without the selected cart is drawn once into a
 * buffer, then each frame changes only what moves: the rows the cart left and covers now, copied back from that buffer,
 * the cart and the slot's front over its columns (or the growing cart), and says where (shelf_motion_rect). */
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
	int flip;              /* Flip (flip.h): the theme offers it and Settings > Game list chose it */
	int page;              /* the items a page key moves (Flip's pressed move turns through up to this many) */
};

/* The whole row, the ledge, the marker, the lines and the slot, into pp_frame. */
void shelf_draw(const struct shelf_view *v);
/* Around every frame the menu draws (ui.c pp_ui_draw; nested calls count once): Flip makes its faces and pictures in
 * the time the frame leaves, measured from here. */
void shelf_frame_begin(void);
void shelf_frame_end(void);
/* A move: the selection went from `from` to v->sel (wrapped: round an end: a cut, no slide; held: a held key's
 * repeat). */
void shelf_move(const struct shelf_view *v, int from, int wrapped, int held);
/* 1 while the row slides, a cover fades in or the return motion plays (the screen wants frames). */
int shelf_animating(void);
/* Only a move between games runs (no fade, no other motion; Flip: every face and stack picture made): what host tests
 * hold part way (PP_ABN_FREEZE). */
int shelf_only_moving(void);
/* Every pack picture the last frame drew (frames, labels, slots) was in (host tests' waits). */
int shelf_pictures_in(void);
/* The moves since the last call (a test boot's line for a run of moving frames). */
int shelf_moves(void);
/* Flip: since the last call, as the fields of a test boot's flip_anim line into buf: the carts drawn as their system's
 * stand-in (their own face not made yet) in all, among the middle three places and further out, those left out, those
 * in the middle place drawn as a quick face (their label put on their stand-in) and those there drawn as a stand-in
 * though their label was known. */
void shelf_flip_counts(char *buf, size_t n);
/* The view has changed (another folder or theme): moves and motions stop. */
void shelf_reset(void);

/* The launch's motion for the selected item (shelfv.h SHF_LAUNCH_*: fade, insert or zoom) and its length. */
int shelf_launch_kind(const struct shelf_view *v, int *ms);
/* pp_frame (a buffer of the screen's size, swapped in by the caller) is drawn without the selected cart and the
 * slot's front; the cart's place is kept for shelf_motion_draw. 1 while that draw is under way (shelf_draw leaves
 * them out). */
void shelf_motion_hide(int on);
void shelf_motion_begin(const struct shelf_view *v);
/* A frame of the launch's motion at elapsed ms (0..its length) into pp_frame, which holds the last frame shown (the
 * first: the screen at rest); under is the screen without the cart and the slot's front. shelf_motion_rect: the part
 * of the screen that frame changed (0: nothing). */
void shelf_motion_draw(const pp_px *under, int elapsed_ms);
int shelf_motion_rect(int *x, int *y, int *w, int *h);
/* The return motion after a game (shelf.return = eject): armed at the launch, started by the menu's first frame
 * after the game; any key ends it (shelf_return_end). */
void shelf_return_arm(const struct shelf_view *v);
void shelf_return_end(void);
void shelf_return_start(void);

/* The opening zoom (shelfv.h SHF_OPEN_ZOOM; ui.c runs it, and the exit back to the home): the home's selected cart
 * grows into the Shelf's selected cart while the rest of the screen cross-fades and, around the landing, the side
 * carts fade in. shelf_open_hide: what shelf_draw leaves out (every cart: the screen the zoom fades to; the selected
 * cart: the side carts' screen, its side covers in by then drawn whole from then on). shelf_open_begin: the zoom runs
 * (pack pictures drawn whole; the selected cart bare, without its default label, while its cover may still come; its
 * cover's fade over label_ms). shelf_open_label: that fade from t0 (0, as at the begin: from when the cover came in).
 * shelf_open_prepare: the flat pictures of the side carts the landing frame shows (SHELF_PREP_SIDES), or of what the
 * Shelf at rest makes ahead for a move (SHELF_PREP_AHEAD), one a call (1: one made, 0: none left to make), so the
 * landing frame's drawing has none to make. shelf_open_end: the hand-over (landed: the last frame was the landing
 * frame, made from the side carts' screen; else the Shelf is drawn now): pack pictures and the selected cover in by now
 * drawn whole, the side covers as the side carts' screen showed them, one that came after it fading in from now; 1
 * when one did (landed: the Shelf to be drawn next for its fade). */
enum { SHELF_OPEN_SHOW, SHELF_OPEN_HIDE_ALL, SHELF_OPEN_HIDE_SEL };
enum { SHELF_PREP_SIDES, SHELF_PREP_AHEAD };
void shelf_open_hide(int what);
void shelf_open_begin(int label_ms);
void shelf_open_label(uint64_t t0);
int shelf_open_prepare(const struct shelf_view *v, int what);
int shelf_open_end(int landed);
/* What the Shelf's first frame needs, asked for now (no drawing): the carts reaching the screen at rest, how many
 * have their cover in or none to wait for, the selected one's cover state (covers.h PP_COVER_*; a folder NONE) and
 * when it came in, and whether every pack picture the view draws is in. */
struct shelf_open_probe { int on_screen, in, sel_state; uint64_t sel_ready_ms; int pictures_in; };
void shelf_open_probe(const struct shelf_view *v, struct shelf_open_probe *p);
/* What the last shelf_draw drew with, as shelf_open_probe says it: every pack picture it asked for in, the selected
 * cover's state. A screen drawn with these is out of date once the probe says otherwise. */
void shelf_open_drawn(int *pictures_in, int *sel_state);
/* The selected cart at rest: its box (bare: as without its cover, a natural cover's own width not taken). */
void shelf_open_rest(const struct shelf_view *v, int bare, int *x, int *y, int *w, int *h);
/* The selected cart as one premultiplied picture at its rest place (*x, *y): bare, or with its cover (or its default
 * label for a game without one) whole. 0, or -1: a picture it draws is not in yet, its cover may still come, or no
 * memory. */
struct pp_img;
int shelf_open_flat(const struct shelf_view *v, int bare, struct pp_img *out, int *x, int *y);

/* Pure, for the tests: the easing of shelf.launch.ease (shelfv.h SHF_EASE_*) at t in 0..1. */
float shelf_ease(int ease, float t);

#endif
