/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the Shelf's opening zoom and its exit back to the home (shelfv.h SHF_OPEN_ZOOM), and what a Shelf
 * folder's opening does besides: its covers read first (the boot's read-ahead waits, readahead.h) and its test-boot
 * lines. Their state and frames: the screens they are made from are drawn by the menu's own drawing (ui.h pp_ui_draw)
 * and the Shelf (shelf.h), the frames put together by shelf_zoom.h.
 *
 * ui.c calls in (below) and gives what this needs of its state (oz_host_*, ui.c). main.c asks for the part of the
 * screen a frame changed and when the next one is due. UI thread. */
#ifndef PP_OPENZOOM_H
#define PP_OPENZOOM_H

#include <stdint.h>

#include "gfx.h"
#include "shelf.h"
#include "worker.h"

/* A on a system (d) in the row home view (pp_ui_key, any zoom or exit ended first): the zoom begins when the theme's
 * game lists are the Shelf with shelf.open = zoom and d's list is read; else nothing (the list opens as before). */
void oz_open_begin(struct pp_dir *d);
/* B in system d's Shelf (its top folder), the home it goes back to the row view (pp_ui_key, before the home is shown):
 * the exit begins with shelf.open = zoom. */
void oz_close_begin(struct pp_dir *d);
/* Any key: a zoom or an exit ends at once (the screen it goes to, why in its line), then the key acts. */
void oz_end(const char *why);
/* In pp_ui_draw, first: 1 when a frame of the zoom or the exit was drawn into pp_frame (nothing else to draw). */
int oz_draw(void);
/* -1: none; else 1 while its frames move, 0 while the zoom holds for its cover. */
int oz_open_animating(void);
int oz_close_animating(void);
/* Host tests: the zoom held (PP_OPEN_FREEZE_MS) with everything its frame shows in. */
int oz_open_settled(void);
/* Host tests: the zoom's state as one line (a wait that gave up names what it was waiting for). */
void oz_open_state(char *buf, size_t len);
/* Host tests: a zoom or exit ended on a frame of its own and the screen it went to is not drawn yet (oz_timeout's 0). */
int oz_redraw_due(void);
/* The home's drawing (draw_artbook): while the home is captured (1) it gives the selected icon it drew and its centre. */
int oz_capturing(void);
void oz_captured(const struct pp_img *icon, int cx, int cy);
/* A Shelf folder's frame (draw_shelf), before its drawing asks for anything (plan_made: its plan is the folder's) and
 * after it (plan_ok: made from its media index); the Shelf left (another screen). */
void oz_shelf_before(const struct shelf_view *v, const struct pp_dir *d, int plan_made);
void oz_shelf_after(const struct shelf_view *v, const struct pp_dir *d, int plan_ok);
void oz_shelf_left(void);

/* main.c: oz_rect, after pp_ui_draw drew a frame of the zoom or the exit, gives the part of the screen it changed (1;
 * *w or *h 0: nothing), else 0 (copy the whole). oz_open_running, oz_close_running: they run (a test boot's line for
 * their frames). oz_timeout: ms until the zoom ends at the latest, or until the covers a Shelf's screen shows stop being
 * read first (given up here at that time), 0 also once after a zoom or exit ended on a frame of its own (the screen it
 * went to drawn as usual next); -1: none. */
int oz_rect(int *x, int *y, int *w, int *h);
int oz_open_running(void);
int oz_close_running(void);
int oz_timeout(uint64_t now);

/* Given by ui.c. oz_host_view: the Shelf's view of the folder on show. oz_host_plan_ok: the cover plan is d's, made
 * from its media index. oz_host_shelf: the system whose Shelf shows its top folder, else NULL. oz_host_home_row: the
 * row home view is on show. oz_host_home_icon: the home's selected icon at rest and its centre, or NULL.
 * oz_host_home_label: system d's home cart made from the cover of the game its list was left on (fit, anchor: shelfv.h),
 * unless it shows that game already (make 0: only whether it is to be made, 1; make 1: made, 1). */
void oz_host_view(struct shelf_view *v);
int oz_host_plan_ok(const struct pp_dir *d);
const struct pp_dir *oz_host_shelf(void);
int oz_host_home_row(void);
const struct pp_img *oz_host_home_icon(int *cx, int *cy);
int oz_host_home_label(struct pp_dir *d, const struct pp_img *cover, int fit, int anchor, int make);

#endif
