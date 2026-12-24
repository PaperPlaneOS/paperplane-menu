/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: display backends. */
#ifndef PP_DISPLAY_H
#define PP_DISPLAY_H

#include "pp.h"

enum pp_fmt { PP_FMT_XRGB8888, PP_FMT_XBGR8888, PP_FMT_RGB565 };

struct pp_scanout {
	uint8_t *base;   /* first visible byte */
	size_t stride;
	enum pp_fmt fmt;
	int rot180;      /* the panel is mounted upside down relative to memory */
	int turn;        /* 90 or 270 for a quarter-turned panel (turn.h): memory is pp_screen.h x pp_screen.w */
};

/* Copies rows y0..y1-1 of a pp_screen.w x pp_screen.h frame into scanout memory. Pure. */
void pp_blit(const struct pp_scanout *s, const pp_px *frame, int y0, int y1);
/* The rectangle x0..x1-1, y0..y1-1 only. Pure. */
void pp_blit_rect(const struct pp_scanout *s, const pp_px *frame, int x0, int y0, int x1, int y1);

struct pp_display;
struct pp_display *pp_display_open(int rot180, const char *which, char *why, size_t whylen);
const char *pp_display_name(const struct pp_display *d);
const struct pp_scanout *pp_display_scanout(const struct pp_display *d);
/* Where a turned panel's angle came from, for the log: "pp_rotate" or "connector". */
const char *pp_display_turn_from(void);
/* KMS dumb buffer only, for the hand-over before a game. */
struct pp_display *pp_display_open_kms(int rot180, char *why, size_t whylen);
int pp_display_is_kms(const struct pp_display *d);
/* Refresh rate of the mode on screen, in mHz, or 0 if not known (fb0). */
unsigned pp_display_refresh_mhz(const struct pp_display *d);
/* KMS: drop DRM master and keep the fd, the buffer and the mapping, so that the game can
 * become master and no lastclose happens while the menu runs. fb0: nothing to keep. */
int pp_display_release_for_game(struct pp_display *d);
/* KMS, while a game runs: 1 while the CRTC still shows the menu's buffer (the game has put up no picture of its own
 * yet), 0 once it shows another. 1 on fb0 or when the CRTC cannot be read. */
int pp_display_shown(const struct pp_display *d);
/* The menu's picture over a game that is still running (Recent games in a game, main.c quick_*). The game's CRTC and
 * its own frame are never touched: the menu's buffer goes on an overlay plane of the hardware above it, so the game
 * can stay paused, or save and quit, unseen underneath. KMS only.
 *
 * Only while every process of the game is stopped (SIGSTOP): a RetroArch whose page flip fails, as it does without
 * DRM master, leaks a buffer each time and crashes.
 *
 * pp_display_game_take: finds the game's DRM master among its processes' files (group 1: every process of the
 * process group pid) and copies the frame it shows into *pic, black bars left out, as a frame of the switcher's
 * (resume.h; px malloc'd, the caller's). 0, or -1 with why in report: no overlay plane, no master, a frame it cannot
 * read. pic->shown_w, shown_h on entry: the size the game is shown at, where known (0: not). pp_display_cover: the
 * menu's buffer on the plane, whatever it holds now. pp_display_uncover: the plane off, the game's frame seen again.
 * Both borrow DRM master from the game and give it back. 0 or -1. The plane goes on and off in the vertical blank
 * (up to a refresh's wait): in the middle of a frame the H700 shows the rest of it torn.
 * pp_display_cover_let_go: the copy of the game's file closed, so that the game's end is the kernel's too; for a game
 * about to quit under the cover. The next pp_display_take_back takes the plane off after its SETCRTC: the same buffer
 * on both, so nothing changes on screen.
 * pp_display_covered: 1 from a cover to its end; pp_display_shown is then 1. */
struct pp_resume_screen;
int pp_display_game_take(struct pp_display *d, int pid, int group, struct pp_resume_screen *pic, char *report, size_t len);
int pp_display_cover(struct pp_display *d, char *report, size_t len);
int pp_display_uncover(struct pp_display *d, char *report, size_t len);
void pp_display_cover_let_go(struct pp_display *d);
int pp_display_covered(const struct pp_display *d);
/* A screen's memory (s, 32 bits a pixel, in the XRGB order, or RGB565) copied as RGB565 the way it is seen: pp_blit's
 * inverse, the panel's mounting undone. Pure. */
void pp_unblit_565(const struct pp_scanout *s, uint16_t *out, int W, int H);
/* The part of a W x H RGB565 picture inside its black bars, centred as an emulator centres its picture. *w, *h: the
 * game's picture's size where it is known (0: not), taken when all round it is black; else the largest bars that are
 * the same on both sides, in one direction alone, that leave at least half (a dark scene has more black than its
 * bars). Pure. */
void pp_picture_bars(const uint16_t *px, int W, int H, int *x, int *y, int *w, int *h);
/* The whole screen px, cut in place to the game's picture (pp_picture_bars, with pic's shown size), into *pic. */
void pp_picture_crop(uint16_t *px, int W, int H, struct pp_resume_screen *pic);

/* KMS: become master again and put the menu's buffer on the CRTC with SETCRTC, whatever the game
 * left there. Writes what it saw and did into report, for the log. 0 when the CRTC shows the menu's
 * buffer afterwards. */
int pp_display_take_back(struct pp_display *d, char *report, size_t len);
/* fb0, after a game that ended without restoring it. */
void pp_display_restore(struct pp_display *d);
/* Releases everything. */
void pp_display_close(struct pp_display *d);
/* Host tests: writes scanout memory to a file. No-op on the device. */
void pp_display_snapshot(const struct pp_display *d, const char *name);
/* KMS by driver name (pp.h): every card's driver, as seen when the display's card was opened. */
const char *pp_display_kms_seen(const struct pp_display *d);
/* The TV (hdmi.h; KMS only, after the hand-over). One output at a time: the panel's CRTC off while the TV's is lit.
 * pp_display_tv_modes: the HDMI connector's modes as its last probe left them (never probed here), *n of them (0 when
 * more than max), and its connection (1 connected), or -1. pp_display_tv_prepare: a buffer of m's size for the HDMI
 * CRTC, made the target of every draw (not on screen yet); the caller resizes the screen and draws, then
 * pp_display_tv_show: the panel's CRTC off, the HDMI CRTC lit with it (-1: the panel lit again as before, the TV's
 * buffer gone). pp_display_panel_prepare: the panel's buffer the target again (the TV still lit); after the frame,
 * pp_display_panel_show: the HDMI CRTC off, the panel's CRTC lit (a full enable: its clock set again), the TV's
 * buffer freed. pp_display_dark: the picture black and every draw into a buffer off screen (1), or the target the
 * buffer on screen again (0; the caller presents a whole frame); 1 on fb0 too, before it is closed. */
struct drm_mode_modeinfo;
int pp_display_tv_modes(struct pp_display *d, struct drm_mode_modeinfo *modes, int max, int *n);
int pp_display_tv_prepare(struct pp_display *d, const struct drm_mode_modeinfo *m, char *why, size_t len);
int pp_display_tv_show(struct pp_display *d, char *report, size_t len);
void pp_display_panel_prepare(struct pp_display *d);
int pp_display_panel_show(struct pp_display *d, char *report, size_t len);
int pp_display_on_tv(const struct pp_display *d);
void pp_display_dark(struct pp_display *d, int dark);
/* Test boots only (main.c with pp_testlog, once, on the TV): whether a plane on the TV's CRTC can be scaled, for
 * mirroring the panel on the TV. Each overlay plane free for that CRTC gets a 720x480 part of the TV's own buffer,
 * first where it already is (unscaled: no change on screen), then the same part at 1.5 times its size (1080x720);
 * each one taken is taken off again at once. The answers in report: "planes=<n> p<id>=<unscaled rc>/<scaled rc> ..."
 * (0 or -errno). Linux 7.2 with PaperPlane's H700 series (chips/h700/kernel/patches/) refuses the
 * scaled one (-ERANGE: sun50i_planes.c scaler_mask 0). */
void pp_display_tv_scale_probe(struct pp_display *d, char *report, size_t len);

#endif
