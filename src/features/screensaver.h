/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the screensaver, Settings > General > Screensaver delay and Screensaver sound.
 *
 * After Screensaver delay with no key on a screen it may cover (ui.h pp_ui_calm), the game clips on the card play full
 * screen, one after another, each played once to its end; each pick is at random among them all, never the clip just
 * shown while there are others. The game's name and its system's show over the bottom of the picture. The clips are
 * the game lists' (media_index.h) of every system's own folder, which the worker lists with their clips at the start:
 * nothing here reads the card. A folder inside a system's folder is left out. A clip that ends without showing a frame
 * is not picked again until the game lists are read again (pp_saver_forget); after 16 such clips (screensaver.c
 * BAD_MAX), one more makes the screensaver give up for this boot. Without a clip it can play the screensaver does not
 * start (main.c: the timers as with Screensaver delay Off).
 *
 * main.c runs it: the timers (idle.h), its clips' end (media.h pp_media_ended) and its keys: A starts the game on show
 * as A in its list does, any other key closes it and does nothing else, Power as anywhere. UI thread only. */
#ifndef PP_SCREENSAVER_H
#define PP_SCREENSAVER_H

#include "media.h"
#include "ui.h"

/* Screensaver sound's loudness, percent of the file's: Off, then -12 dB, -6 dB, and 3 as the game list's clips. */
#define PP_SAVER_VOLUMES { 0, 25, 50, 100 }

/* The clips it may play now; 0: it cannot start. */
int pp_saver_clips(void);
/* Its first clip, picked. 0, or -1 with none. */
int pp_saver_start(void);
/* The clip on show has stopped by itself (pp_media_ended); played 0: it showed no frame. The next clip, picked: 0, or
 * -1 with none left. */
int pp_saver_next(int played);
/* What media.c plays (pp_media_want): the clip on show, at the screen's size, at Screensaver sound's loudness
 * (sound 0 to 3). */
void pp_saver_want(struct pp_media_want *w, int sound);
/* The game on show, as A in its list asks for it (ui.h ACT_LAUNCH). 0, or -1 when its folder is being read again. */
int pp_saver_game(struct pp_launch_req *out);
/* The whole screen: black, the clip's frame centred, the name band over the bottom. */
void pp_saver_draw(void);
/* A new frame of the clip on show, the rest as pp_saver_draw left it: only what changes in the frame's rectangle
 * (pp_saver_rect). */
void pp_saver_draw_frame(void);
/* Where a new frame of the clip changes the screen. */
void pp_saver_rect(int *x, int *y, int *w, int *h);
/* The game lists are being read again (ui.h pp_ui_folders_changed): the clips it kept out and the one on show were in
 * the old lists, so it forgets them. */
void pp_saver_forget(void);

#endif
