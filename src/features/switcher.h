/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the game switcher, Recent games. Fn/Menu on a home screen or a system's game list opens it (ui.c):
 * a row of the recently played games (recent.h), newest first, each with the frame it exited on. A resumes the
 * selected game from its auto state, Y starts it fresh, X takes it off the list (its state stays), B or Fn/Menu
 * closes (the screen under it as it was), Left/Right move.
 *
 * Layout, from the menu's layout in force (title bar, footer, body font): the selected picture fits a box as wide as
 * 60 % of the screen (76 % where the screen is narrower than 4:3) and as tall as the room between the title bar and
 * the two text lines under it allows (SW_TOP_PAD above the block and below it); the game's aspect (its shown size's,
 * where known), never larger than it was shown on this screen; a SW_BORDER px border in the selected row's colour. Its neighbours: 3/4 of
 * its height, their own aspect, at SW_SIDE_TINT / 256 of their brightness, SW_SIDE_GAP px from the border, cut by the
 * screen's sides.
 * Under it the name (cut with "..." to the picture's width) and "<system>  <n>/<total>" in grey; the block centred
 * between the bars.
 *
 * Moving: the row slides over SW_SLIDE_MS (cubic-out, as Art Book Next's moves). Each picture's place, size, border
 * and dimming follow the row's position between the two layouts: the incoming one grows from a neighbour's size to
 * the selected size and brightens, its border fading in, while the outgoing one does the opposite; each frame scales
 * the selected-size copy in memory (nearest pixel). The name and its line change at the slide's midpoint. A move
 * during a slide goes on from where the row is, at most SW_SLIDE_PILE items behind.
 *
 * Leaving for a game: A zooms the selected picture over SW_ZOOM_MS (cubic-out) from its place to the place and size
 * the Resuming screen draws the game's frame at (resume.h pp_resume_screen_fit, centred: where RetroArch shows the
 * game), its dimming lifting, while the rest of the screen fades to black and the border fades with it; its last
 * frame is the Resuming screen without its lines (pp_sw_frame_draw at full brightness). Y fades the whole screen to
 * black over SW_FADE_MS. Both run while RetroArch starts (main.c), each frame scaled from the game's frame in memory.
 * A resume still loading a second after A: the Resuming box fades in over that last frame (pp_sw_box_*).
 *
 * In a game (Settings > Hotkeys, Switch Game: Menu+Select unless changed; main.c quick_*): the same row over the paused game, which comes first, with the frame it
 * was paused on; an older entry of it is left out, and X does nothing on it. Its picture zooms out of the full screen to
 * its place, the row and the bars coming up from black round it: A's zoom played backwards. B, Menu or A on it zooms it
 * back, from wherever it is in the row. A on another game leaves as from the menu.
 *
 * Reading: the list and the frames are read and scaled on a thread of its own (nice 19, idle I/O class), the
 * selected game's first, then outwards, and the neighbours' pictures at the heights the screen asks for; the screen
 * draws what is ready (a game whose frame is not: a box of the bar's colour). The thread also writes X's removals.
 * Closing hands the session to the thread, which frees it. */
#ifndef PP_SWITCHER_H
#define PP_SWITCHER_H

#include <stddef.h>

#include "lang.h"
#include "pp.h"
#include "recent.h"
#include "resume.h"
#include "systems.h"

#define SW_TOP_PAD 20
#define SW_BORDER 3
#define SW_NAME_GAP 14
#define SW_LINE_GAP 4
#define SW_SIDE_GAP 24
#define SW_SIDE_TINT 102 /* 0.40 */
#define SW_SLIDE_MS 180
#define SW_SLIDE_PILE 3
#define SW_ZOOM_MS 250
#define SW_FADE_MS 150
/* The texts in English (lang.h: pp_tr where drawn). */
#define SW_TITLE N_("Recent games")
#define SW_HINTS N_("A Resume    Y Restart    X Remove    B Back")
#define SW_GAME_HINTS N_("A Continue    Y Restart    B Back") /* on the paused game */
#define SW_EMPTY N_("No recent games")
/* The Saving label (RetroArch's Saving screen): the body font, the margin either side, SW_SAVE_PAD_Y above and below,
 * centred, SW_SAVE_GAP px above the screen's bottom. */
#define SW_SAVING N_("Saving...")
#define SW_SAVE_PAD_Y 8
#define SW_SAVE_GAP 24
/* The Resuming box (a resume still loading a second after A, main.c): as the Saving label, drawn and placed alike. */
#define SW_RESUMING N_("Resuming...")

enum pp_sw_act { SW_NONE, SW_CLOSE, SW_RESUME, SW_RESTART };

/* Opens it: the list read from GAMES (root) on the session's thread, only the games of the systems in systems (bit i
 * for pp_systems[i]; PP_SW_ALL every one); wake is called whenever something new is ready to draw. pp_sw_close:
 * closed, its pictures freed once the thread is done. */
#define PP_SW_ALL (~0u)
void pp_sw_open(const char *root, void (*wake)(void), unsigned systems);
void pp_sw_close(void);
int pp_sw_active(void);
/* The same over a paused game: cur its entry (rom, system), its system, its name as shown and the frame it was paused
 * on (copied). pp_sw_in_game: open that way; pp_sw_on_game: and the paused game is the one selected. */
void pp_sw_open_game(const char *root, void (*wake)(void), unsigned systems, const struct pp_recent_entry *cur,
                     const struct pp_system *sys, const char *title, const struct pp_resume_screen *pic);
int pp_sw_in_game(void);
int pp_sw_on_game(void);
/* What its keys can move (the button sounds' test of a move, ui.h pp_ui_move_sig): at most PP_NAV_MAX values into v;
 * their count. */
int pp_sw_nav(long long *v);
enum pp_sw_act pp_sw_key(enum pp_btn b);
/* Between the title bar and the footer, in pp_frame. */
void pp_sw_draw(void);
const char *pp_sw_hints(void);
/* The selected game, for a launch: its entry, its system, its name as shown and a copy of its frame (frame->px
 * allocated, the caller frees it; NULL when there is none; frame NULL: no copy). 0, or -1 when no game is selected. */
int pp_sw_selected(struct pp_recent_entry *e, const struct pp_system **sys, char *title, size_t tlen,
                   struct pp_resume_screen *frame);
/* The selected picture's box at the layout in force, the screen w x h (the rule above). */
void pp_sw_box(int w, int h, int *bw, int *bh);
/* The picture's size in the box: the game's aspect, at most the size it was shown at on a w x h screen. A NULL p: a
 * 4:3 box. */
void pp_sw_fit(const struct pp_resume_screen *p, int w, int h, int bw, int bh, int *pw, int *ph);
/* RetroArch's Saving label: SW_SAVING in the language in force, drawn at the layout in force, written to path as a
 * frame file (resume.h's format: RGB565; its screen size this screen's), and where it goes on this screen. 0 or -1. */
int pp_sw_saving_label(const char *path, int *x, int *y);
/* A slide is under way: a frame is due (ui.h pp_ui_animating). */
int pp_sw_animating(void);
/* The moves since the last call (main.c's test log of a run of moving frames). */
int pp_sw_anim_moves(void);
/* Host tests: Recent games is open with its list and every frame read, every picture it shows made, and nothing
 * sliding (PP_ABN_FREEZE: a slide held part way counts as still). */
int pp_sw_settled(void);
/* Leaving for a game (main.c, ui.c). pp_sw_exit_hold, at A or Y with Recent games still open: the row held where it
 * is; zoom (A) with pic (the game's frame, the caller's until pp_sw_exit_end) leaves the selected picture out of the
 * next draw. The caller then draws the screen into a buffer of the screen's size and hands it to pp_sw_exit_take,
 * which keeps it (freed by pp_sw_exit_end) and notes where the picture starts; -1 when nothing is held. Then Recent
 * games closes. pp_sw_exit_start: the clock starts (the first frame). pp_sw_exit_running: started and not over (host
 * tests: PP_ABN_FREEZE holds it at that point, never over); 0 too when the screen's size has changed since the hold.
 * pp_sw_exit_draw: the frame now into pp_frame. pp_sw_exit_kind: 1 zoom, 2 fade, 0 none (or the screen's size has
 * changed since the hold). */
void pp_sw_exit_hold(int zoom, const struct pp_resume_screen *pic);
/* In a game: the zoom back into it (pic: its frame), from where it is in the row, or from the row's left end when it is
 * off the screen. pp_sw_enter_hold: the way in, the same zoom backwards, right after pp_sw_open_game; then the draw and
 * pp_sw_exit_take, as for a way out. pp_sw_exit_entering: that one is on. While it is, the screen under the picture can
 * be drawn again, as the row's other pictures come in: pp_sw_enter_again before that draw, pp_sw_enter_under after it
 * (under kept as pp_sw_exit_take's; NULL: the one before stays). */
void pp_sw_exit_hold_game(const struct pp_resume_screen *pic);
void pp_sw_enter_hold(const struct pp_resume_screen *pic);
int pp_sw_exit_entering(void);
void pp_sw_enter_again(void);
void pp_sw_enter_under(pp_px *under);
int pp_sw_exit_take(pp_px *under);
void pp_sw_exit_start(void);
int pp_sw_exit_running(void);
void pp_sw_exit_draw(void);
int pp_sw_exit_kind(void);
void pp_sw_exit_end(void);
/* A fade over SW_FADE_MS from a screen the caller drew (a launch from a list, main.c): under, of the screen's size, is
 * kept as pp_sw_exit_take keeps it (freed by pp_sw_exit_end); then pp_sw_exit_start and the rest as above, kind 2. It
 * fades to black, or with over (of the screen's size, kept and freed alike; NULL for none) to that picture: a
 * cross-fade. -1 (both freed) when there is no under. */
int pp_sw_exit_fade_from(pp_px *under, pp_px *over);
/* A launch's motion first (the Shelf's insert or zoom, shelf.h), then the fade: draw(under, elapsed) makes each
 * frame for ms, then the fade runs from its last frame over SW_FADE_MS, to black or to over. under is kept and
 * freed as pp_sw_exit_fade_from's. draw changes pp_frame (the last frame shown) only where something moves, and
 * rect (NULL: the whole screen) says where. Host tests: PP_MOTION_FREEZE_MS holds it at that many ms. */
int pp_sw_exit_motion(pp_px *under, int ms, void (*draw)(const pp_px *under, int elapsed_ms),
                      int (*rect)(int *x, int *y, int *w, int *h), pp_px *over);
/* After pp_sw_exit_draw: 1 with the part of the screen that frame changed when it was a motion's frame that changed
 * only part of it (the copy to the panel can be that part), else 0. */
int pp_sw_exit_rect(int *x, int *y, int *w, int *h);
/* The fade's picture to end on (as pp_sw_exit_fade_from's over) for a fade already held (Y on Recent games); freed at
 * once when no fade is held. */
void pp_sw_exit_over(pp_px *over);
/* The Resuming box over the game's frame (ui.c's Resuming screen, quiet), fading in over SW_FADE_MS (cubic-out).
 * pp_sw_box_start: its fade starts now. pp_sw_box_running: started and not faded in yet (host tests: PP_BOX_FREEZE
 * holds the fade at that point, never over). pp_sw_box_draw: the box over pp_frame, as far as it has faded in; whole
 * when no fade is under way. pp_sw_exit_end ends the fade. */
void pp_sw_box_start(void);
int pp_sw_box_running(void);
void pp_sw_box_draw(void);
/* The Starting screen in pp_frame fading in from black on the box's clock: each pixel at the box's share. */
void pp_sw_box_fade_screen(void);
/* p scaled to w x h at x, y (cut by the screen's sides), each pixel the source pixel under its centre, at tint / 256
 * of its brightness: the switcher's pictures' mapping, and the Resuming screen's (ui.c). */
void pp_sw_frame_draw(const struct pp_resume_screen *p, int x, int y, int w, int h, unsigned tint);
/* Host tests: its regions and texts at the layout in force. 0, or -1 and why. */
int pp_sw_layout_check(char *why, size_t whylen);

#endif
