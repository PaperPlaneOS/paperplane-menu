/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the panel's vertical blank. A frame is copied to the scanned-out buffer right after the blank, ahead
 * of the scan: no second buffer, no page flip.
 *
 * DRM_IOCTL_WAIT_VBLANK on a second fd of the display's card, for the panel's CRTC. It needs no master, and the fd
 * drops the master it gets on open (Linux 7.2). While it is open the kernel's lastclose (its fbdev
 * restore) cannot run, so it is closed before every game (pp_vsync_close) and opened again at the next wait. The buffer
 * drawn into is the one scanned out (fb0 on the H700, the menu's own KMS buffer on the RK3326, whose fb0 is a shadow:
 * PP_KMS_EARLY), row 0 is scanned first, and blit.c writes rows in ascending order; the panels are expected
 * to show each row as it arrives. The blank's event comes before the first row by 1.10 ms on the V4 and 0.40 ms on
 * the R36S (the VOP's frame-start interrupt, as Rockchip's 4.4 BSP driver had it) and on the RG SP by
 * at least 0.62 ms, 1.66 ms if it comes at the blank's start. A frame's copy
 * is about ten times faster than the scan, so a copy started at the blank stays ahead
 * of the scan to the last row.
 * The host build waits for a clock of its own only with PP_FAKE_VSYNC_US (tests). */
#ifndef PP_VSYNC_H
#define PP_VSYNC_H

#include <stdint.h>

/* A vertical blank: the kernel's count, and when it came (CLOCK_MONOTONIC, microseconds). */
struct pp_vblank { unsigned seq; uint64_t at_us; };

/* Waits for a vertical blank of the panel: with after, the one after *after, at once when that has passed
 * (*got is then the latest one); without, the next one. Opens the card on the first call. 0 with *got set,
 * or -1 having not waited: no card or CRTC, the kernel refused (no more waits until pp_vsync_close), or a
 * signal came. */
int pp_vsync_wait(const struct pp_vblank *after, struct pp_vblank *got);
/* Closes the card before a game (the kernel's lastclose, above); the next wait opens it again. */
void pp_vsync_close(void);
/* The card is open and waits work: a wait now opens nothing. */
int pp_vsync_is_open(void);
/* The TV is the output (hdmi.h): the next open waits on the HDMI connector's CRTC, not the panel's (main.c closes the
 * card at each switch, so the next wait opens it again). */
extern int pp_vsync_tv;
/* Once after each opening: what it found, for one test-boot line ("card=... crtc_index=N open_ms=..." or
 * "off why=..."); NULL otherwise. */
const char *pp_vsync_opened(void);

#endif
