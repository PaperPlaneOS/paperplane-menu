/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: box art and preview clips, through the helper pp-media.
 *
 * UI thread only. Nothing here waits for a decode: pictures and frames arrive on a pipe that
 * the main loop polls, and are drawn from memory. Nothing here runs before the first frame:
 * the helper starts the first time the screen wants a picture or a clip. Made to be reused
 * for system icons and theme pictures later: a want names files and a box, and gets back a
 * scaled picture from the cache. */
#ifndef PP_MEDIA_H
#define PP_MEDIA_H

#include "pp.h"

struct pp_image {
	int w, h;
	int alpha;  /* any pixel not opaque */
	pp_px *px;  /* 0xAARRGGBB, w * h */
};

#define PP_MEDIA_PATH 1024
#define PP_MEDIA_DWELL_MS 800 /* the selection rests this long before a clip starts */

/* What the screen shows now. dir and index only identify the entry. */
struct pp_media_want {
	int active;                 /* 0: no art area on screen */
	const void *dir;
	int index;
	char art[PP_MEDIA_PATH];    /* full paths, "" for none */
	char video[PP_MEDIA_PATH];
	char near_art[2][PP_MEDIA_PATH]; /* the entries above and below, decoded after it */
	/* Pictures and clips are scaled to fit box_w x box_h: the art area's (another size drops the pictures made for the
	 * last), or the screensaver's. saver 1: the screensaver's clip (screensaver.h), not the art area's: asked for at
	 * once (no dwell), played once to its end (pp_media_ended), whatever "Show preview video" and "Play preview audio" say,
	 * its sound at volume percent of the file's (0: none). volume is unused with saver 0. */
	int saver, box_w, box_h, volume;
};

enum { PP_MEDIA_REDRAW = 1, PP_MEDIA_FRAME = 2 };

/* "Show preview video" and "Play preview audio". A change stops a clip that is playing. */
void pp_media_configure(int video_on, int audio_on);
/* Call after anything that can change the selection. Cheap when nothing changed. A new entry
 * stops the clip at once, shows its art if the cache has it (else asks for it), and starts
 * the dwell for its clip. */
void pp_media_want(const struct pp_media_want *w, uint64_t now);
/* Starts what is due: the clip after the dwell, a picture that could not be asked for yet. */
void pp_media_tick(uint64_t now);
/* Milliseconds until pp_media_tick has something to do, or -1. */
int pp_media_timeout(uint64_t now);
/* The helper's output for poll, or -1. */
int pp_media_fd(void);
/* Reads what the helper sent. PP_MEDIA_REDRAW: the art area should be drawn again with the
 * rest; PP_MEDIA_FRAME: only a new clip frame. */
int pp_media_read(void);
/* 1 while a clip's frames are on screen. */
int pp_media_playing(void);
/* The screensaver's clip has stopped by itself (its end, or it could not play): 1, with *played 1 when it showed a
 * frame. 0 while it plays or waits, and for the art area's clips. */
int pp_media_ended(int *played);
/* 0 when no clip can play this session: the helper is missing, or has crashed too often. */
int pp_media_available(void);
/* What the art area shows: the clip's frame, else the entry's art, else NULL. */
const struct pp_image *pp_media_current(void);
/* Files changed something under Roms: every decoded picture is dropped, and a clip the helper
 * failed on may be tried again, so that a picture replaced under the same name shows anew. */
void pp_media_forget(void);
/* Ends the helper and waits for it, so that the sound device is free: before a game, before
 * sleep, at exit. The next want starts it again. */
void pp_media_shutdown(const char *why);
/* The cover cache's jobs (covers.h; the helper's "C" request, media_proto.h), one at a time. pp_media_cover_ask: 0
 * when sent (the helper started if it is not running), -1 when not now: a job is out, the helper cannot run, or a clip
 * is asked for or plays (pp_media_cover_paused). The result comes to the hook given with pp_media_cover_hook, from
 * pp_media_read: PP_COVER_JOB_OK (bytes: the file's size), _NONE (written as "no picture"), _FAIL (not written), or
 * _LOST (the helper stopped first: ask again later). fit and anchor are the request's words; alpha 1 keeps the
 * picture's transparency, radius rounds its corners (px); mask a PPMASK1 file (ppc.h) or NULL. */
enum { PP_COVER_JOB_OK, PP_COVER_JOB_NONE, PP_COVER_JOB_FAIL, PP_COVER_JOB_LOST };
void pp_media_cover_hook(void (*done)(int id, int result, unsigned ms, unsigned long bytes));
int pp_media_cover_ask(int id, int w, int h, const char *fit, const char *anchor, int alpha, int radius, const char *src,
                       const char *dst, const char *mask);
int pp_media_cover_busy(void);
/* 1 while a clip is asked for or plays: the cover cache waits. */
int pp_media_cover_paused(void);

/* The helper's sound card (hdmi.h, the TV's sound): "card,device" as its PP_MEDIA_PCM, NULL or "" the default (the
 * device's codec). A change stops a running helper; the next want starts it with the new card. */
void pp_media_pcm(const char *spec);

#endif
