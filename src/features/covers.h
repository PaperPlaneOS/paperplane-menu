/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the cover cache, for the Shelf (shelf.h).
 *
 * Covers scaled to exactly the size the Shelf draws, kept on GAMES:
 *   PaperPlane/Cache/Covers/usage.txt                 bytes per size folder ("<bytes> <folder>" lines)
 *   PaperPlane/Cache/Covers/<size folder>/<SYS>/opened   its time: when that system's folder was last shown
 *   PaperPlane/Cache/Covers/<size folder>/<SYS>/<path below Roms/<SYS>, extension .ppc>
 * (size folder: shelfv.h shf_cache_folder; the file: ppc.h). The media helper makes them (media.h
 * pp_media_cover_ask), one at a time, for the folder the Shelf shows only: the selected game, then outwards both ways,
 * then the rest of the folder; leaving the folder drops its queue.
 *
 * A thread of its own reads the .ppc files of the covers on screen (one open and one read each, the source's stat
 * against the file's stamp), decodes them and makes the side size by an area average; covers stay in a ring in
 * memory, within PP_COVERS_KEEP_MB, the ones on screen when a folder was left kept for the last PP_COVERS_FOLDERS
 * folders. The same thread checks the rest of the folder (each .ppc's header and its source's stat), writes usage.txt
 * (at most once a second), keeps the cache under its limit (PP_COVERS_LIMIT_MB) and deletes what Files made stale.
 * Nothing runs before the Shelf first asks (after the first frame), while a game runs (pp_covers_pause) or while a
 * clip plays (media.h pp_media_cover_paused). The UI thread never waits for the card: a cover not in memory is a
 * default label. */
#ifndef PP_COVERS_H
#define PP_COVERS_H

#include <stddef.h>
#include <stdint.h>

#include "gfx.h"

#define PP_COVERS_LIMIT_MB 256
/* Covers in memory: at most this many slots and this many MB of decoded pictures (the selected and the side size),
 * more only for what the screen asks for at once. Over it the oldest asked go first; the covers that were on screen
 * when a folder was left are kept for the last PP_COVERS_FOLDERS folders, so going back to one shows them at once. */
#define PP_COVERS_RING 160
#define PP_COVERS_KEEP_MB 20
#define PP_COVERS_FOLDERS 8

/* The covers of one folder: their window at the selected size (natural: the widest) and at the side size, the fit,
 * crop and widest shape (shelfv.h SHF_FIT_*, SHF_ANCHOR_*, millionths), the mask's hash, the pictures they are made
 * from (SHF_SOURCE_*: each item's picture is the caller's choice; the source names the size folder), the corners'
 * radius at the selected size (px) and whether covers keep their pictures' transparency (shelfv.h shf_cover_alpha;
 * label scans' covers always do). */
struct pp_cover_spec {
	int fit, anchor, win_w, win_h, side_w, side_h;
	int32_t max_aspect;
	uint32_t mask_hash;
	int source, radius, alpha;
};

enum { PP_COVER_WAIT, PP_COVER_READY, PP_COVER_NONE };
struct pp_cover {
	int state;           /* PP_COVER_*: NONE, no picture (none in the folder, or it cannot be decoded) */
	struct pp_img sel;   /* READY: the selected size (natural: h high, its own width); opaque, or with alpha (the spec's,
	                        a label scan's), then with its rows' opaque runs (gfx.h pp_img_core) */
	struct pp_img side;  /* READY: the side size */
	uint64_t ready_ms;   /* when it came into memory; 0: in before the folder showed (no fade) */
	int fit;             /* READY: the fit it was made with (SHF_FIT_*: a label scan's is shf_label_fit of the spec's) */
	int anchor;          /* READY: where it sits in its window (SHF_ANCHOR_*: a label scan's is shf_label_anchor) */
};

/* A folder to show: the system's folder name, the covers' spec, n items. Then each item: its path below Roms/<SYS>
 * (a game's file, or a folder: no cover), its picture's full path ("" none) and whether that picture is a label scan. pp_covers_plan_end hands it over; the
 * same folder again keeps what is known of it. UI thread. */
void pp_covers_plan_begin(const char *sys, const struct pp_cover_spec *spec, int n);
void pp_covers_plan_item(int i, const char *rel, const char *pic, int is_label);
void pp_covers_plan_end(void);
/* With a spec's mask_hash: the mask over the selected window (win_w x win_h alpha bytes), before pp_covers_plan_end:
 * the media helper cuts each cover by it (the thread writes it once on tmpfs as a PPMASK1 file, ppc.h). */
void pp_covers_plan_mask(const uint8_t *alpha, int w, int h);
/* The plan in force is for this folder and spec (1), so the caller need not make it again. */
int pp_covers_plan_is(const char *sys, const struct pp_cover_spec *spec, int n, const void *owner);
void pp_covers_plan_owner(const void *owner);
/* The selection, for the queue's order. */
void pp_covers_select(int sel);
/* The folder is left: its queue goes (the covers in memory stay; those on screen in its last frame are kept). */
void pp_covers_drop(void);
/* Item i's cover: asked for when not in memory (WAIT meanwhile). UI thread, no I/O. */
const struct pp_cover *pp_covers_get(int i);
/* A cover pp_covers_get gave is on screen in this frame: when the folder is left, the covers on screen in its last
 * frame are kept for the last PP_COVERS_FOLDERS folders. UI thread. */
void pp_covers_shown(const struct pp_cover *c);
/* Each pass of the main loop: a job to the helper when one is due; the thread's results taken in. 1 when a cover
 * came in (redraw). */
int pp_covers_tick(void);
/* Nothing to read, check or make for the folder on show (host tests' waits; PP_COVERS_HOLD: jobs held). */
int pp_covers_settled(void);
/* A game runs (1): nothing of the cache reads or writes until 0. */
void pp_covers_pause(int on);
/* At the menu's exit: usage.txt written now when it is behind. */
void pp_covers_flush(void);
/* Files changed rel (below GAMES): the covers of that game, picture or folder go. */
void pp_covers_forget(const char *rel);
/* The full path of an item's .ppc (tests). */
int pp_covers_path(int i, char *out, size_t len);

/* Pure, for the tests: the .ppc's path below the cache for a game at rel below Roms/<SYS> ("Hacks/Foo.gba" ->
 * "<folder>/<SYS>/Hacks/Foo.ppc"); -1 when it does not fit. */
int pp_covers_rel(const char *folder, const char *sys, const char *rel, char *out, size_t len);
/* The order the folder fills in: the k-th item from sel (sel, sel+1, sel-1, sel+2, ...), -1 past both ends. */
int pp_covers_order(int sel, int n, int k);
/* An area average of a picture to dw x dh (premultiplied 0xAARRGGBB; an opaque one stays opaque): 0, or -1. */
int pp_covers_shrink(const struct pp_img *src, int dw, int dh, struct pp_img *dst);

#endif
