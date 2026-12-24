/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: Flip, a game-list style of the Shelf (shelf.h) for a theme that offers it (shelfv.h SHF_FLIP,
 * Settings > Game list > Flip). The selected cart faces front in the middle; the others stand in two stacks, one each
 * side, each cart turned towards the middle about its own centre in its own perspective, with its thickness behind
 * its face. A move turns the next cart out of its stack to face front while the old one turns into the other stack.
 *
 * This file is the geometry and the drawing of one cart, pure (no pack, no covers): the layout (where each cart stands
 * for its offset from the middle), the cart's model (its face, the outline it is extruded from, its sides' colours)
 * and its drawing at any pose. The Shelf (shelf.c) makes each cart's face from its pictures and keeps the pictures
 * of the carts at rest in the stacks.
 *
 * A turned cart is drawn column by column: a turn about the vertical axis keeps every column of the face upright, so
 * each screen column takes one column of the face scaled down its height (perspective), and the thickness is the
 * cart's outline repeated behind the face every FLIP_LAYER_PX of depth, nearest layer first, each filling only what
 * no nearer layer covers.
 *
 * A cart with a profile (shelfv.h SHF_E_PROFILE: an arcade cabinet) has a solid instead: its face is cut into bands,
 * each on its own plane between two points of the profile, and its two sides are flat panels with that outline. A band
 * at one depth is drawn as a face's column is; a sloping one is looked up pixel by pixel. */
#ifndef PP_FLIP_H
#define PP_FLIP_H

#include <stdint.h>

#include "gfx.h"
#include "pp.h"
#include "shelfv.h"

/* The look: side carts turned 60 degrees, at 0.65 of the middle cart's size, the first
 * 6 px from the middle cart; the stacks reach the screen's edges (6 px margin), their carts at least 10 px apart and
 * each showing its share of its face past the one in front (shelfv.h SHF_E_FLIP_SHOWN); at most 4 a stack; the middle
 * cart the Shelf's selected cart's size, at most 0.45 of the screen's width; side carts darker by 25 %, 7 % more for
 * each cart further back (at most 70 %); a perspective of 700 px. */
#define FLIP_ANGLE_DEG 60.0f
#define FLIP_SIDE 0.65f
#define FLIP_GAP 6.0f
#define FLIP_MARGIN 6.0f
#define FLIP_SPACING_MIN 10.0f
#define FLIP_COUNT 4
#define FLIP_MIDDLE 1.0f
#define FLIP_MIDDLE_MAX_W 0.45f
#define FLIP_DIM 0.25f
#define FLIP_DIM_STEP 0.07f
#define FLIP_DIM_MAX 0.7f
#define FLIP_PERSPECTIVE 700.0f
/* A cart with a profile: seen from FLIP_EYE of its face's widths, so its shape is the same at every size; smaller by up
 * to FLIP_FIT_MIN where its stacks then show one more (flip_fit_w). */
#define FLIP_EYE 4.0f
#define FLIP_FIT_MIN 0.94f
/* The thickness: a layer every FLIP_LAYER_PX of depth, at most FLIP_LAYERS_MAX. */
#define FLIP_LAYER_PX 0.8f
#define FLIP_LAYERS_MAX 48
/* A held direction steps at most every FLIP_REPEAT_SHARE of the move's time (the first step at the menu's repeat). */
#define FLIP_REPEAT_SHARE 0.6f

/* The places of the carts around a selection s: offsets k = -FLIP_REACH..FLIP_REACH from it (item s + k), each a
 * cart's size: its face's width at the middle size, its thickness (px) and the share of its face that shows past the
 * cart in front (shelfv.h SHF_E_FLIP_SHOWN); an offset past the list's ends takes the system's own. */
#define FLIP_REACH (FLIP_COUNT + 2)
struct flip_dim { float w, thick, share, eye; }; /* eye: its perspective, px (0: FLIP_PERSPECTIVE) */
/* x: each cart's centre from the screen's middle (0 the middle cart); vis 1 for the carts each stack shows, 0 past
 * them; shown: how many each stack shows (left, right); spread: what each stack's spacing has over the least. */
struct flip_row {
	float x[2 * FLIP_REACH + 1], vis[2 * FLIP_REACH + 1];
	int shown[2];
	float spread[2];
};
/* Each stack laid out apart: the first side cart FLIP_GAP from the middle one; between two carts the least spacing
 * that keeps the share of the face behind showing past the cart in front and its thickness (at least
 * FLIP_SPACING_MIN), each spacing then grown alike until the last cart's outer edge lands FLIP_MARGIN from the
 * screen's edge; where FLIP_COUNT carts do not fit at the least spacing, fewer. dim[FLIP_REACH + k] for offset k.
 * Pure. */
void flip_row_solve(struct flip_row *r, int screen_w, const struct flip_dim *dim);
/* A cart's pose at row position s + t (t 0..1 between the places around s, a, and around s + 1, b), the cart at
 * offset k from s: its centre on the screen (cy: the carts' centre line), its turn (radians; negative turns its right
 * edge towards the viewer: the right stack), its scale, how much darker (0..FLIP_DIM_MAX) and how much shown (0..1).
 * Pure. */
struct flip_pose { float x, y, turn, scale, dim, vis; };
void flip_pose_at(const struct flip_row *a, const struct flip_row *b, float t, int k, int screen_w, float cy, struct flip_pose *p);
/* Where the outer edge of a cart (its face's width w, its thickness, its eye as flip_dim's) at rest in a stack (side -1
 * left, 1 right) with its centre at x lands on the screen: its face's outer corner or the back of its thickness. Pure. */
float flip_outer_x(float x, float w, float thick, float eye, int side);
/* The width a cart with a profile gets (its face w px wide at most; depth and share as shares of its width): the widest
 * whole pixel, FLIP_FIT_MIN of w at least, at which each stack of such carts shows as many as at that least one. Pure. */
int flip_fit_w(int screen_w, int w, float depth, float share);

/* The shape of a cart with a profile, shared by every cart of that frame, colour and size: lengths in px of the face's
 * size, rows and depths from its top and its front. */
struct flip_solid {
	int n;                     /* the profile's points */
	float row[SHF_PROFILE_MAX], z[SHF_PROFILE_MAX];
	float depth, eye;
	struct pp_img side;        /* a side panel, lit: across from the front to the back, down from side_y (px from the
	                              face's middle) */
	float side_y;
	uint32_t *rim;             /* the panel's paint along the profile, one a row of the face */
	struct pp_img up;          /* the upright picture (px NULL: none), its place in the face, its foot in it */
	int up_x, up_y;
	float foot_x, foot_y;
};
/* The solid of a face w x h: profile n points, row (millionths of h) and depth (millionths of w) in turn; the thickness
 * depth (a share of w); the panels' colour (0x00RRGGBB); up (taken over: *up is emptied; NULL: none) at (up_x, up_y).
 * 0, or -1 (no memory: s empty). */
int flip_solid_make(struct flip_solid *s, int w, int h, const int32_t *profile, int n, float depth, uint32_t colour,
                    struct pp_img *up, int up_x, int up_y);
void flip_solid_free(struct flip_solid *s);

/* One cart, ready to turn: its face at the middle size (premultiplied), the outline it is extruded from (the face's
 * pixels at half opacity or more, as runs down each column: whole, and with the recess cut out), the thickness and
 * its layers, the sides' colours (one a side, or one a row a side). */
struct flip_cart {
	const struct flip_solid *solid; /* its shape (the caller's); NULL: the face pushed straight back, as below. With one the
	                              face is without the upright picture */
	struct pp_img face;
	struct pp_img face_left;   /* the face as the left stack shows it (shelfv.h SHF_E_FLIP_MIRROR), px NULL: none */
	int mirror_w;              /* its strip's width, px */
	float thick;               /* px at this size; 0: none */
	int edge;                  /* shelfv.h SHF_EDGE_* */
	int layers;                /* behind the face */
	int wall;                  /* the recess's back wall: layers in front of it are cut (0: no recess) */
	uint32_t body[2];          /* the sides' colour, left and right (0x00RRGGBB) */
	uint32_t *rows[2];         /* NULL, or a colour a row, left and right side */
	/* The outline as runs: run_at[v][x]..run_at[v][x + 1] index runs[v] (pairs of rows, top inclusive, bottom
	 * exclusive), v 0 whole, 1 with the recess cut out. */
	uint16_t *run_at[2];
	int16_t *runs[2];
	float recess_y0, recess_x1, recess_y1; /* the recess's slanted top, face px (wall 0: none) */
	float run_y0, run_y1;      /* the outline's top and bottom rows (bottom exclusive) */
	float light[FLIP_LAYERS_MAX + 1], sx[FLIP_LAYERS_MAX + 1]; /* each layer's light and width against the face's (0: the face) */
};
/* The model of face (taken over: *face is emptied) for a cart thick px deep (shelfv.h depth x its width), its edge,
 * its sides' colours (body: left, right; rows: NULL or a colour a row of the face for each side, taken over), its
 * mirrored strip (px, 0 none) and its recess (wall_share 0: none). 0, or -1 (no memory: c empty). */
int flip_cart_make(struct flip_cart *c, struct pp_img *face, float thick, int edge, const uint32_t body[2], uint32_t *rows[2],
                   int mirror_w, float recess_y0, float recess_x1, float recess_y1, float wall_share);
void flip_cart_free(struct flip_cart *c);
/* c's left stack's face (face_left, taken as empty) made from its face: its left mirror_w columns replaced by its right
 * ones, mirrored, but in the recess. 0, or -1 (no memory). */
int flip_cart_mirror(struct flip_cart *c);
/* The body colour just inside an edge of a picture (side -1 left, 1 right): its pixels at full opacity in a band 1 to 4 %
 * in from that edge, over its middle 40 % of rows, averaged; grey without any. The colour of each row from that edge
 * (the first four opaque pixels in, averaged): rows h colours into out, 0 for a row without any. Pure. */
uint32_t flip_edge_colour(const struct pp_img *p, int side);
void flip_row_colours(const struct pp_img *p, int side, uint32_t *out, int h);

/* Draws c at pose p into dst (w x h pixels, stride px; the pose's centre in dst's coordinates), columns [x0, x1) and
 * rows [y0, y1) only: its thickness, then its face (the left stack's face cross-faded in by left_mix 0..256, the
 * mirrored strip only), darker by p->dim and at opacity p->vis, its sides coloured as the stack it is nearest to
 * (left when p->turn > 0). quality 1: the face's nearest columns; 2: blended columns. Each column is drawn apart, so
 * calls for different columns may run at once on different threads (bands.h) and give the same bytes. */
struct flip_target { pp_px *px; int w, h, stride, x0, y0, x1, y1, premul; }; /* premul: a picture with alpha, kept
                                                                                  premultiplied (else the frame) */
void flip_draw(const struct flip_cart *c, const struct flip_pose *p, const struct flip_target *t, int left_mix, int quality);
/* c's face with its upright picture on it, as it faces front: a copy. 0, or -1 (no memory: out empty). */
int flip_front(const struct flip_cart *c, struct pp_img *out);
/* flip_draw's quality for a frame that moves: a layer for each FLIP_LAYER_PX of the thickness as the screen shows it,
 * and two face columns blended where up to two fall in a screen column (an area average past that). */
#define FLIP_Q_MOVING 3
/* The box (x, y, w, h) a pose of c covers, relative to its centre's pixel. */
void flip_bounds(const struct flip_cart *c, float turn, float scale, int *x, int *y, int *w, int *h);
/* c turned and scaled as at rest in a stack (left: the left stack), drawn ss x ss larger and averaged down: a
 * premultiplied picture, its top left at (*ox, *oy) from the pose's centre pixel. Drawn in parts at once (bands.h).
 * UI thread. 0, or -1 (no memory). */
int flip_render_rest(const struct flip_cart *c, int left, int ss, struct pp_img *out, int *ox, int *oy);
/* src averaged down to dw x dh (no larger than src): each pixel the area it covers. In parts at once (bands.h). UI
 * thread. 0, or -1 (no memory). */
int flip_scale_down(const struct pp_img *src, int dw, int dh, struct pp_img *dst);

#endif
