/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu and its media helper, pp-media: what they say to each other.
 *
 * The menu starts pp-media the first time something needs decoding, never before the first frame. Pictures arrive in
 * a shared file on tmpfs ($PAPERPLANE_RUN/pp-media.shm) of MEDIA_SLOTS slots; a line on a pipe says which slot holds
 * what, and the slot is the menu's until it sends "K <slot>" back, so a slot is never written while the menu reads it.
 *
 * Menu to helper, one line each:
 *   A <id> <w> <h> <urgent>\t<path>   a picture, scaled to fit w x h (aspect kept). urgent 1
 *                                     goes first in the queue, 0 last
 *   X                                 forget every picture not started yet
 *   V <gen> <w> <h> <audio> <once> <volume>\t<path>
 *                                     play a clip scaled to fit w x h, with its sound (audio 1) at volume percent of
 *                                     the file's, looped (once 0), or played once (once 1): then "e <gen> ended" at
 *                                     its end. Replaces any clip playing
 *   P <gen>                           open and prepare the PCM ahead of clip gen (PP_CAP_SPEAKER_WARMUP)
 *   S <gen>                           stop the clip (sound stops at once: the PCM is dropped)
 *   K <slot>                          the menu is done with that slot
 *   C <id> <w> <h> <fit> <anchor> [<alpha> <radius>]\t<src>\t<dst>[\t<mask>]
 *                                     a cover for the cover cache (covers.h): src decoded, scaled to w x h (area
 *                                     average down; fit "fill" cropped at anchor "centre" or "top", "fit" fitted,
 *                                     "contain" fitted (with a mask: placed on w x h by the anchor), "natural" h high
 *                                     at its own shape, at most w wide), made opaque (alpha 1: its transparency kept,
 *                                     premultiplied), its corners rounded by radius px (0 none; then clear), written
 *                                     as a .ppc (ppc.h, LZ4 HC) to <dst>.tmp and renamed to dst; dst's folders are made.
 *                                     One at a time on a thread of the helper's own at the lowest priority (nice 19,
 *                                     the idle I/O class), never while a clip plays (it waits for the clip's end).
 *                                     mask: a PPMASK1 file of w x h (ppc.h): the cover is cut by it (each pixel's
 *                                     channels times its alpha; fit is centred on a clear w x h first): the file is
 *                                     then exactly w x h and not opaque. fill, fit and contain only
 *   Q                                 exit
 * Helper to menu:
 *   R <version>                       ready
 *   a <id> <slot> <w> <h> <alpha> <ms>   picture in slot, 0xAARRGGBB words, w*h of them.
 *                                     alpha 1 if any pixel is not opaque. ms: decode time
 *   a <id> - 0 0 0 <ms> <reason>      no picture (missing, unsupported, damaged)
 *   i <gen> <w> <h> <fps_x100> <vcodec> <acodec> <sound>   a clip opened (sound: on, off,
 *                                     none in the file, or why the PCM failed)
 *   v <gen> <slot> <w> <h> <n> <dropped>   frame n of the clip in slot; dropped: its frames left out so far, late
 *   e <gen> <reason>                  the clip stopped by itself (cannot open, no video ...)
 *   c <id> ok|none|fail <ms> <bytes>  the cover asked for: written (ok), written as "no picture" (none: the source
 *                                     could not be decoded), or not written (fail: no room, a write error, a source
 *                                     that went away); ms the job's time, bytes the file's size (0 for fail)
 *   l <text>                          a line for the menu's log
 * The helper's stderr goes into the same pipe; a line that is not one of these is logged as
 * media_stderr. */
#ifndef PP_MEDIA_PROTO_H
#define PP_MEDIA_PROTO_H

#define MEDIA_SLOTS 3
/* The largest picture: the art area of the game list (ui.c), 4 bytes a pixel. */
#define MEDIA_MAX_W 300
#define MEDIA_MAX_H 416
/* The largest clip frame: the screensaver's (screensaver.h), the whole screen at the largest sizes the layout knows
 * (1280 x 720, 1024 x 768). A slot holds one. The file is on tmpfs: only the pages a frame writes take memory. */
#define MEDIA_FRAME_MAX_W 1280
#define MEDIA_FRAME_MAX_H 768
#define MEDIA_SLOT_BYTES (MEDIA_FRAME_MAX_W * MEDIA_FRAME_MAX_H * 4)
#define MEDIA_SHM_BYTES (MEDIA_SLOTS * MEDIA_SLOT_BYTES)
#define MEDIA_LINE_MAX 4600

#endif
