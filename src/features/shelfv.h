/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the Shelf's values (PPSHLF1), the "shelf" item of a theme's pack (themepack.h), present when the
 * theme's game-list view is the Shelf (themev2.h GV_SHELF). Pure: no I/O. Shared with the theme converter
 * (tools/themec), which resolves every key for one screen size and writes the item with shf_encode; the menu reads it
 * with shf_decode.
 *
 * The values hold what the Shelf draws with (sizes in pixels of the pack's screen, opacities and the cover's widest
 * shape in millionths, THM_MILLION) and one entry for every key the menu may ask for: each system the converter
 * knows (systems.h), "_default" (a system the converter did not know) and "_folder" (a folder in a game list). An
 * entry is resolved whole: its frame (its own, else "_default"'s), its cover window at the selected and the side size,
 * its fit and crop, its default label and its slot pictures, each naming the pack item it comes from.
 *
 * The item, little-endian:
 *   0    8                   "PPSHLF1\0"
 *   8    4                   SHF_COUNT, the number of values
 *   12   4                   n, the number of entries (1..SHF_MAX_ENTRIES)
 *   16   4                   FNV-1a (32 bit) of every byte after this field
 *   20   4 x SHF_COUNT       the values, int32, in enum shf_v's order
 *   then n entries of SHF_ENTRY_BYTES: key, frame_key, label_key, slot_key (SHF_KEY bytes each: 1..SHF_KEY-1 of
 *   A-Z a-z 0-9 _, then NULs; all NULs: none), then SHF_E_COUNT int32 in enum shf_e's order.
 * Refused whole: another magic, a count, the checksum, or a value out of its range (shf_check). */
#ifndef PP_SHELFV_H
#define PP_SHELFV_H

#include <stddef.h>
#include <stdint.h>

#define SHF_MAGIC "PPSHLF1\0"
#define SHF_KEY 16
#define SHF_MAX_ENTRIES 64
#define SHF_DEFAULT_KEY "_default"
#define SHF_FOLDER_KEY "_folder"

/* The pack's items of the Shelf (themepack.h). {key} an entry's frame_key, label_key or slot_key; {size} "sel" (the
 * selected cart) or "side" (the others, shf side scale). */
#define THM_ITEM_SHELF "shelf"
/* Frames, overlays, masks and labels are in the pack at the selected size only: the menu makes each side copy from it
 * when first asked for (shf_side_size, on the theme loader's thread). An upright picture is there at both, cut to its
 * own pixels at each. */
#define THM_ITEM_FRAME "frame/%s/%s"     /* PPIMGZ1 with alpha: the frame at the selected or the side size */
#define THM_ITEM_FRAME_COLOUR "frame/%s.%d/%s" /* the frame with its sides in their colour 1, 2, ... (shf_frame_item) */
#define THM_ITEM_UPRIGHT "upright/%s/%s" /* PPIMGZ1 with alpha: the frame's upright picture, over everything else */
#define THM_ITEM_LABEL "label/%s/%s"     /* PPIMGZ1: the default label, filling the cover window at that size */
#define THM_ITEM_OVERLAY "overlay/%s/%s" /* PPIMGZ1 with alpha: drawn over the cover (and a clip), the frame's size */
#define THM_ITEM_MASK "mask/%s/%s"       /* PPIMGZ1, the frame's size: its alpha is where the cover shows (the window's
                                            part of it cuts covers, labels and clips to a shape) */
#define THM_ITEM_SLOT "slot/%s"          /* "back", "front", "plugged": a strip as wide as the screen */
#define THM_ITEM_SLOT_KEY "slot/%s/%s"   /* {key}, then "back" or "front": a system's own slot */
#define SHF_SIZE_SEL "sel"
#define SHF_SIZE_SIDE "side"

/* The words of the Shelf's keys, each list in its enum's order (theme.txt values). */
/* shelf.cover.fit, frame.<SYS>.fit: fill (cropped to the window), fit (whole, the panel colour round it), natural
 * (bare covers: their own shape, as large as fits the window, standing on the row's floor), contain (whole, as large
 * as fits the window, placed by the anchor; the frame or what is under the cart shows round it). */
enum { SHF_FIT_FILL, SHF_FIT_FIT, SHF_FIT_NATURAL, SHF_FIT_CONTAIN, SHF_FIT_COUNT };
enum { SHF_ANCHOR_CENTRE, SHF_ANCHOR_TOP, SHF_ANCHOR_COUNT };            /* shelf.cover.anchor, frame.<SYS>.anchor */
enum { SHF_LEDGE_LINE, SHF_LEDGE_NONE, SHF_LEDGE_COUNT };                /* shelf.ledge */
enum { SHF_MARKER_BAR, SHF_MARKER_NONE, SHF_MARKER_COUNT };              /* shelf.marker */
enum { SHF_LAUNCH_FADE, SHF_LAUNCH_INSERT, SHF_LAUNCH_ZOOM, SHF_LAUNCH_COUNT }; /* shelf.launch */
enum { SHF_DIR_DOWN, SHF_DIR_UP, SHF_DIR_COUNT };                        /* shelf.launch.dir */
enum { SHF_EASE_LINEAR, SHF_EASE_IN, SHF_EASE_OUT, SHF_EASE_IN_OUT, SHF_EASE_COUNT }; /* shelf.launch.ease */
enum { SHF_RETURN_NONE, SHF_RETURN_EJECT, SHF_RETURN_COUNT };            /* shelf.return */
/* shelf.open: how a game list opens from the home view: none (a cut), zoom (the home's selected cart grows into the
 * Shelf's selected cart while the rest of the screen cross-fades; ui.c). */
enum { SHF_OPEN_NONE, SHF_OPEN_ZOOM, SHF_OPEN_COUNT };
/* shelf.cover.source, frame.<SYS>.source: the pictures a cover is made from, in order of preference (the label scan
 * in labels/, the box art, the screenshot in screenshots/): one of shf_words_source's lists. A cover made from a label
 * scan is never cropped: it is made with shf_label_fit of the entry's fit. */
enum { SHF_SOURCE_BOXART, SHF_SOURCE_LABEL, SHF_SOURCE_LABEL_BOXART, SHF_SOURCE_BOXART_LABEL, SHF_SOURCE_SHOT, SHF_SOURCE_COUNT = 15 };
enum { SHF_PIC_NONE, SHF_PIC_BOXART, SHF_PIC_LABEL, SHF_PIC_SHOT };
/* The k-th picture (from 0) of a source's list, SHF_PIC_NONE after the last. Pure. */
int shf_source_pic(int source, int k);
extern const char *const shf_words_fit[SHF_FIT_COUNT];
extern const char *const shf_words_anchor[SHF_ANCHOR_COUNT];
extern const char *const shf_words_ledge[SHF_LEDGE_COUNT];
extern const char *const shf_words_marker[SHF_MARKER_COUNT];
extern const char *const shf_words_launch[SHF_LAUNCH_COUNT];
extern const char *const shf_words_dir[SHF_DIR_COUNT];
extern const char *const shf_words_ease[SHF_EASE_COUNT];
extern const char *const shf_words_return[SHF_RETURN_COUNT];
extern const char *const shf_words_open[SHF_OPEN_COUNT];
extern const char *const shf_words_source[SHF_SOURCE_COUNT];
/* A shelf.cover.source value ("label, boxart": the words with commas, spaces round them ignored): its SHF_SOURCE_*,
 * or -1. Pure. */
int shf_source_of(const char *value);
/* The fit a label scan's cover is made with: natural stays natural, anything else contain. Pure. */
int shf_label_fit(int fit);
/* Where a label scan's cover sits in its window: the entry's anchor where the label keeps the entry's fit (contain,
 * natural), else centred (the anchor of a fill or fit entry is its box art's crop). Pure. */
int shf_label_anchor(int fit, int anchor);
/* frame.<SYS>.label.align: the default label's text. */
enum { SHF_ALIGN_CENTRE, SHF_ALIGN_LEFT, SHF_ALIGN_COUNT };
extern const char *const shf_words_align[SHF_ALIGN_COUNT];
/* frame.<SYS>.label.text, SHF_E_LABEL_TEXT: 0 the text role or the background role, whichever reads better on the
 * label; SHF_TEXT_RGB | rrggbb a colour; SHF_TEXT_ROLE | n a colour role, shf_words_text_role[n]. */
#define SHF_TEXT_RGB 0x01000000
#define SHF_TEXT_ROLE 0x02000000
enum { SHF_ROLE_TEXT, SHF_ROLE_TEXT_DIM, SHF_ROLE_BACKGROUND, SHF_ROLE_PANEL, SHF_ROLE_ACCENT, SHF_ROLE_SELECTED_TEXT, SHF_ROLE_COUNT };
extern const char *const shf_words_text_role[SHF_ROLE_COUNT];
/* The largest corner radius, px (frame.<SYS>.label.radius, shelf.cover.radius). */
#define SHF_RADIUS_MAX 255

/* The launch motion's length, ms: the converter clamps shelf.launch.ms into this (it never delays a game: the motion
 * runs while the game starts, main.c). The return motion's. */
#define SHF_LAUNCH_MS_MIN 80
#define SHF_LAUNCH_MS_MAX 250
#define SHF_RETURN_MS_MIN 80
#define SHF_RETURN_MS_MAX 400
/* The opening zoom's motion (shelf.open.ms): its fixed shortest length. */
#define SHF_OPEN_MS_MIN 150
#define SHF_OPEN_MS_MAX 400
/* shelf.slot.* present (SHF_SLOT's bits), and an entry's own slot pictures (SHF_E_FLAGS). */
#define SHF_SLOT_BACK 1
#define SHF_SLOT_FRONT 2
#define SHF_SLOT_PLUGGED 4
/* SHF_E_FLAGS: the entry's frame has an overlay (frame.<SYS>.overlay: items THM_ITEM_OVERLAY under its frame_key). */
#define SHF_OVERLAY 8
/* SHF_E_FLAGS: the entry's frame has a mask (frame.<SYS>.mask: items THM_ITEM_MASK under its frame_key); its label
 * items are cut by it already, its covers are cut by the media helper (SHF_E_MASK_HASH names the cache folder). */
#define SHF_MASK 16
/* SHF_E_FLAGS: the entry's frame has an upright picture (frame.<SYS>.upright: items THM_ITEM_UPRIGHT under its frame_key,
 * at SHF_E_UPRIGHT_*). */
#define SHF_UPRIGHT 32
/* frame.<KEY>.sides.colours: at most this many. frame.<KEY>.flip.profile: 2 to SHF_PROFILE_MAX points. */
#define SHF_COLOURS_MAX 8
#define SHF_PROFILE_MAX 12
/* SHF_Y, SHF_LAUNCH_DISTANCE, SHF_SLOT_Y not given: the menu places them (shf_place). */
#define SHF_AUTO (-1)
/* SHF_SLOT_Y: shelf.slot.y = bottom, the slot strip right above the footer at each text size (shf_place). */
#define SHF_SLOT_BOTTOM (-2)

enum shf_v {
	SHF_FRAME_W,          /* shelf.frame.w: the selected frame's width (the converter scales frames to it) */
	SHF_COVER_W, SHF_COVER_H, /* shelf.cover.w/.h: a bare cover's window at the selected size */
	SHF_FIT, SHF_ANCHOR,  /* shelf.cover.fit/.anchor: SHF_FIT_*, SHF_ANCHOR_* (an entry holds its own, resolved) */
	SHF_MAX_ASPECT,       /* shelf.cover.max_aspect, millionths (natural covers) */
	SHF_BORDER,           /* shelf.cover.border: 0..4 px round bare covers, colour border */
	SHF_SIDE_SCALE,       /* shelf.side.scale, millionths: the side carts' size against the selected one */
	SHF_SIDE_OPACITY,     /* shelf.side.opacity, millionths */
	SHF_GAP,              /* shelf.gap: between carts, px */
	SHF_Y,                /* shelf.y: the selected cart's top, px; SHF_AUTO: centred (shf_place) */
	SHF_LEDGE, SHF_MARKER,    /* SHF_LEDGE_*, SHF_MARKER_* */
	SHF_NAME, SHF_POSITION, SHF_LABEL_NAME, /* shelf.name, shelf.position, shelf.label.name: 0 or 1 */
	SHF_LAUNCH, SHF_LAUNCH_DIR,               /* SHF_LAUNCH_*, SHF_DIR_* (an entry holds its own launch, resolved) */
	SHF_LAUNCH_DISTANCE,  /* shelf.launch.distance, px; SHF_AUTO: until the cover window is in the slot */
	SHF_LAUNCH_MS,        /* SHF_LAUNCH_MS_MIN..MAX */
	SHF_LAUNCH_EASE,      /* SHF_EASE_* */
	SHF_RETURN,           /* SHF_RETURN_* (an entry holds its own, resolved) */
	SHF_RETURN_MS,        /* SHF_RETURN_MS_MIN..MAX */
	SHF_SLOT_Y,           /* shelf.slot.y: the slot strip's top, px; SHF_AUTO: below the row; SHF_SLOT_BOTTOM: above
	                         the footer (shf_place) */
	SHF_SLOT,             /* SHF_SLOT_* bits: which of shelf.slot.back/.front/.plugged the pack holds */
	SHF_SLOT_H,           /* the tallest slot strip at this size, the systems' own included, px (0: none) */
	SHF_SOURCE,           /* shelf.cover.source: SHF_SOURCE_* (an entry holds its own, resolved) */
	SHF_NEAREST,          /* frame.scale = nearest: 1, the side pictures are made by the nearest pixel; 0 area average */
	SHF_OPEN,             /* shelf.open: SHF_OPEN_* */
	SHF_OPEN_MS,          /* shelf.open.ms: SHF_OPEN_MS_MIN..MAX */
	SHF_FLIP,             /* shelf.flip: SHF_FLIP_* (flip.h) */
	SHF_COUNT
};

/* An entry's values. Sizes [0] are the selected cart's, [1] the side carts' (frame and window scaled by the side
 * scale, each rounded to the pixel). */
enum shf_e {
	SHF_E_FLAGS,          /* SHF_SLOT_BACK / SHF_SLOT_FRONT: the entry's slot_key pictures; SHF_OVERLAY */
	SHF_E_FIT, SHF_E_ANCHOR, /* resolved: frame.<SYS>.fit/.anchor, else shelf.cover.*; a frame: never natural */
	SHF_E_SHAPE_W, SHF_E_SHAPE_H, /* frame.<SYS>.shape = w:h, 0:0 none (ignored with a frame); natural: the default
	                                 label's shape in the window */
	SHF_E_WIN_W, SHF_E_WIN_H = SHF_E_WIN_W + 2,   /* the cover window [size]: natural, the box a cover fits in */
	SHF_E_FRAME_W = SHF_E_WIN_H + 2, SHF_E_FRAME_H = SHF_E_FRAME_W + 2, /* the frame picture [size]; 0: no frame */
	SHF_E_COVER_X = SHF_E_FRAME_H + 2, SHF_E_COVER_Y = SHF_E_COVER_X + 2, /* the window's place in the frame [size] */
	SHF_E_LAUNCH = SHF_E_COVER_Y + 2, /* resolved: frame.<SYS>.launch, else shelf.launch (SHF_LAUNCH_*) */
	SHF_E_RETURN,         /* resolved: frame.<SYS>.return, else shelf.return (SHF_RETURN_*) */
	SHF_E_SOURCE,         /* resolved: frame.<SYS>.source, else _default's with _default's frame, else shelf.cover.source */
	SHF_E_MASK_HASH,      /* SHF_MASK: FNV-1a (32 bit) of the mask's window part at the selected size (8-bit alpha, row
	                         by row): a changed mask makes a new cover cache folder; 0 without a mask */
	SHF_E_RADIUS,         /* [size] resolved: frame.<SYS>.label.radius scaled with the frame, else shelf.cover.radius: the
	                         rounding of the cover's, the default label's and a clip's corners, px, at most half the window's
	                         shorter side; 0 square */
	SHF_E_LABEL_TEXT = SHF_E_RADIUS + 2, /* the label entry's frame.<SYS>.label.text: 0, SHF_TEXT_RGB | rgb, SHF_TEXT_ROLE | n */
	SHF_E_LABEL_ALIGN,    /* the label entry's frame.<SYS>.label.align: SHF_ALIGN_* */
	SHF_E_LABEL_AREA_X,   /* [size] the label entry's frame.<SYS>.label.area: where the default label's text goes, in the
	                         window (px); w 0: the whole window */
	SHF_E_LABEL_AREA_Y = SHF_E_LABEL_AREA_X + 2, SHF_E_LABEL_AREA_W = SHF_E_LABEL_AREA_Y + 2,
	SHF_E_LABEL_AREA_H = SHF_E_LABEL_AREA_W + 2,
	/* Flip (flip.h): the entry's own frame.<KEY>.flip.*, else _default's with _default's frame, else the defaults. */
	SHF_E_FLIP_DEPTH = SHF_E_LABEL_AREA_H + 2, /* frame.<KEY>.flip.depth: the cart's thickness, millionths of its width */
	SHF_E_FLIP_EDGE,      /* frame.<KEY>.flip.edge: SHF_EDGE_* */
	SHF_E_FLIP_COLOUR,    /* frame.<KEY>.flip.colour: SHF_SIDES_* */
	SHF_E_FLIP_MIRROR,    /* frame.<KEY>.flip.mirror: millionths of the width, 0..THM_MILLION / 2 */
	SHF_E_FLIP_SHOWN,     /* frame.<KEY>.flip.shown: millionths of a stacked cart's face that shows past the one in front */
	SHF_E_FLIP_RECESS_Y0, SHF_E_FLIP_RECESS_X1, SHF_E_FLIP_RECESS_Y1, /* frame.<KEY>.flip.recess, in the selected frame's
	                         pixels (0 0 0 with depth 0: none) */
	SHF_E_FLIP_RECESS_DEPTH, /* millionths of the thickness the recess goes back */
	SHF_E_COLOURS,        /* frame.<KEY>.sides.colours: how many (0 none), then each, 0x00RRGGBB */
	SHF_E_COLOUR,
	SHF_E_UPRIGHT_X = SHF_E_COLOUR + SHF_COLOURS_MAX, /* [size] the upright picture's place in the frame (SHF_UPRIGHT) */
	SHF_E_UPRIGHT_Y = SHF_E_UPRIGHT_X + 2, SHF_E_UPRIGHT_W = SHF_E_UPRIGHT_Y + 2, SHF_E_UPRIGHT_H = SHF_E_UPRIGHT_W + 2,
	SHF_E_PROFILE = SHF_E_UPRIGHT_H + 2, /* frame.<KEY>.flip.profile: how many points (0 none), then each point's row
	                         (millionths of the face's height) and depth (millionths of its width) */
	SHF_E_PROFILE_AT,
	SHF_E_COUNT = SHF_E_PROFILE_AT + 2 * SHF_PROFILE_MAX
};
/* frame.<KEY>.flip.edge: how the cart's sides meet its face. flat: straight back, one colour; round: the side curves
 * in over the back 70% (a quarter round), lit just past the face; band: flat, a bright band just behind the face, a fine
 * seam, then a plain, slightly shaded side. */
enum { SHF_EDGE_FLAT, SHF_EDGE_ROUND, SHF_EDGE_BAND, SHF_EDGE_COUNT };
/* frame.<KEY>.flip.colour: the sides' colour: edge (the face's body colour just inside that edge) or rows (row by row
 * from that edge, so stripes and lids run along the sides). */
enum { SHF_SIDES_EDGE, SHF_SIDES_ROWS, SHF_SIDES_COUNT };
extern const char *const shf_words_edge[SHF_EDGE_COUNT];
extern const char *const shf_words_sides[SHF_SIDES_COUNT];
/* shelf.flip: off, on (offered in Settings > Game list) or default (offered, and the theme's own choice there). */
enum { SHF_FLIP_OFF, SHF_FLIP_ON, SHF_FLIP_DEFAULT, SHF_FLIP_COUNT };
extern const char *const shf_words_flip[SHF_FLIP_COUNT];
/* frame.<KEY>.flip.shown when not given: a tenth of each stacked face. */
#define SHF_FLIP_SHOWN_DEFAULT 100000

struct shf_entry {
	char key[SHF_KEY];       /* the system's folder name, SHF_DEFAULT_KEY or SHF_FOLDER_KEY */
	char frame_key[SHF_KEY]; /* the frame's items (THM_ITEM_FRAME), "" none */
	char label_key[SHF_KEY]; /* the default label's items (THM_ITEM_LABEL), "" none: the menu draws one */
	char slot_key[SHF_KEY];  /* its own slot's items (THM_ITEM_SLOT_KEY), "" none: the theme's slot */
	int32_t e[SHF_E_COUNT];
};

struct shf_values {
	int32_t v[SHF_COUNT];
	int n;
	struct shf_entry ent[SHF_MAX_ENTRIES];
};

#define SHF_HEAD 20
#define SHF_ENTRY_BYTES (4 * SHF_KEY + 4 * SHF_E_COUNT)
#define SHF_BYTES(n) (SHF_HEAD + 4 * SHF_COUNT + (size_t)(n) * SHF_ENTRY_BYTES)

/* The entry of key, else SHF_DEFAULT_KEY's, else NULL (a pack without entries is refused by shf_check). */
const struct shf_entry *shf_entry(const struct shf_values *s, const char *key);
/* The colour of e's sides for a game: its place in the entry's list by the name's n bytes, the same for the same name
 * wherever it is drawn; 0 where the entry has fewer than two. Pure. */
int shf_colour_of(const struct shf_entry *e, const char *name, size_t n);
/* The name of e's frame picture in a colour (shf_colour_of) at a size (SHF_SIZE_*), into out. Pure. */
void shf_frame_item(const struct shf_entry *e, int colour, const char *size, char *out, size_t len);
/* 0 when every value and entry is in range, else -1 with why set. Pure. */
int shf_check(const struct shf_values *s, char *why, size_t whylen);
/* The item's bytes into out (SHF_BYTES(s->n), len at least that): its length, or -1 when short or refused. */
long shf_encode(const struct shf_values *s, uint8_t *out, size_t len, char *why, size_t whylen);
/* The item read back: 0, or -1 with *s cleared and why set. */
int shf_decode(struct shf_values *s, const uint8_t *b, size_t len, char *why, size_t whylen);

/* The screen's bars and body line for the Shelf's placement, at a text size step (draw.h PP_STEP_*): the menu's
 * layout (layout.c pp_layout_make) for that step. The converter checks the Shelf against these; the menu's unit tests
 * check them against pp_layout_make. */
struct shf_bars { int title_h, foot_h, line_h; };
extern const struct shf_bars shf_bars_at_step[3];

/* Where the Shelf's parts go on a w x h screen between the bars (top: the title bar's bottom, bottom: the footer's
 * top), the body font's line line_h, for carts of the tallest selected height tall (frame or window, border
 * included): the selected cart's top, the ledge's line, the name's and the place's lines (each line_h high; -1 when
 * not drawn), the slot strip's top. Values given win (SHF_Y, SHF_SLOT_Y); otherwise the cart, the ledge and the two
 * lines are centred between the bars, and the slot goes right under the lines; with SHF_SLOT_BOTTOM the slot strip
 * (SHF_SLOT_H high) sits on the footer and the rest is centred between the title bar and the strip. Pure. */
struct shf_geo { int cart_y, ledge_y, name_y, place_y, slot_y, bottom; };
void shf_place(const struct shf_values *s, int w, int h, int top, int bottom, int line_h, int tall, struct shf_geo *out);
/* The ledge's height (SHF_LEDGE_LINE) and the gaps the placement uses, px. */
#define SHF_LEDGE_PX 3
#define SHF_LINE_GAP 8

/* The cover cache's size folder for an entry's selected window (covers.c, the media helper's request): e.g.
 * "259x146-fill-centre", "natural-202-1.8", with a mask "200x200-fill-centre-m1a2b3c4d" (mask_hash, 0 none), with
 * rounded corners "-r8" (radius), with covers keeping their pictures' transparency "-a" (alpha), with a source other
 * than the box art alone "259x146-fill-top-label-contain-centre-boxart" (covers from other pictures never share a
 * folder; the label scans' fit and placement, shf_label_fit and shf_label_anchor, named where they are not the
 * folder's). 0, or -1 when out does not hold it. */
int shf_cache_folder(int fit, int anchor, int win_w, int win_h, int32_t max_aspect, uint32_t mask_hash, int radius, int alpha,
                     int source, char *out, size_t len);
/* Whether an entry's covers keep their pictures' transparency (premultiplied alpha in the cache): bare covers, masked
 * ones, contain and rounded ones (what is under the cart shows round them); else they are made opaque (over black).
 * Covers made from label scans always keep it. Pure. */
int shf_cover_alpha(const struct shf_entry *e);
/* The side size of a Shelf picture made on the device from its selected one: name a "frame/", "overlay/", "mask/" or
 * "label/" item ending "/side", sel_w x sel_h the selected picture's size. Frames, overlays and masks: the side frame
 * of an entry drawing that frame; labels: the side window of an entry drawing that label (natural: the selected
 * label's shape at the side window's height). 0 with *w, *h set, or -1 (not such an item, or no entry uses it). Pure. */
int shf_side_size(const struct shf_values *s, const char *name, int sel_w, int sel_h, int *w, int *h);
/* FNV-1a (32 bit) of n bytes: SHF_E_MASK_HASH. */
uint32_t shf_fnv1a(const uint8_t *b, size_t n);

#endif
