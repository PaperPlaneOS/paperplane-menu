/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: resume into game. The marker GAMES/PaperPlane/resume/resume.txt, written by
 * the menu once RetroArch has saved the resume state (its resume patch, PaperPlane's 0003) at a Power hold or
 * at Power off delay in a game, read and removed at the next start. */
#ifndef PP_RESUME_H
#define PP_RESUME_H

#include <stddef.h>
#include <stdint.h>

#include "gamescard.h"
#include "save_note.h"

#define PP_RESUME_DIR    "PaperPlane/resume"
#define PP_RESUME_MARKER "PaperPlane/resume/resume.txt"
#define PP_RESUME_STATE  "PaperPlane/resume/game.state"
/* The game's last frame, for the Resuming screen's background: written by RetroArch just before the state
 * (its resume patch), removed whenever the marker is. Raw, little-endian, a PP_RESUME_SCREEN_HEAD-byte header:
 * "PPSC", u16 version 2, u16 format 1 = RGB565, u16 width, u16 height, u32 pixel bytes, u16 shown width, u16 shown
 * height (the game's viewport: the size it was shown at), u16 screen width, u16 screen height (RetroArch's video
 * size; 0 when not known); then the pixels row by row, top down. */
#define PP_RESUME_SCREEN "PaperPlane/resume/screen"
#define PP_RESUME_SCREEN_HEAD 24
#define PP_RESUME_SCREEN_MAX 4096 /* width and height at most */
/* RetroArch's exit when PP_RESUME_LOAD's state could not be loaded (the patch's PP_RESUME_EXIT_FAILED): nothing of
 * that run was written, and the menu shows its own screen, with no message. */
#define PP_RESUME_LOAD_FAILED 75

/* One marker: key=value lines. */
struct pp_resume {
	int version;          /* 1 */
	char system[32];      /* the system's folder under Roms/ (systems.h) */
	char rom[4096];       /* the game's path, as launched (pp_launch_req) */
	long long rom_size, rom_mtime;
	char core[700];       /* the core's path, as find_core gave it */
	long long core_size;
	char core_id[80];     /* the core's GNU build id in hex ("build:<hex>"), or "mtime:<seconds>" without one */
	int has_state;        /* state=game.state: 1; state=none (hardcore: the game starts fresh): 0 */
	long long state_size; /* the state file's size, when has_state */
	char why[16];         /* what powered off: hold (Power held) or autooff (Power off delay) */
	long long saved_at;   /* the clock's seconds then (logged only) */
	char title[256];      /* the name the lists show, where that is not the file's (listing.h PP_EXT_SETS); else "" */
	pp_gc_key card;       /* the card the game is on (gamescard.h); no card= line: the system card */
	struct pp_save_note note; /* the game's saves then, with a state */
};

/* The whole file. Returns its length, or -1 if it does not fit. */
int pp_resume_format(const struct pp_resume *r, char *out, size_t len);
/* 0, or -1 when a key (but title) is missing, a value is bad or the version is not 1. Unknown keys are ignored. */
int pp_resume_parse(struct pp_resume *r, const char *text, size_t len);
/* The core's identity for the marker: its size, and its GNU build id read from the ELF file's notes (a few small
 * reads at the file's start), else its modification time. 0, or -1 when it cannot be read. */
int pp_resume_core_id(const char *path, long long *size, char *id, size_t idlen);
/* Everything written to GAMES (root: its mount point) on the card: syncfs. */
void pp_resume_sync_games(const char *root);

/* The screen file's picture (worker.h pp_resume_screen_get). */
struct pp_resume_screen {
	int w, h;
	int shown_w, shown_h; /* the size the game was shown at (0: not known) */
	int scr_w, scr_h;     /* in a video size of (0: not known) */
	const uint16_t *px;   /* RGB565, w * h, row by row */
};
/* The screen file's header (len bytes of it, the file file_size bytes long): its sizes into s (px NULL). 0, or -1
 * when it is not a version 2 RGB565 file whose size matches its header. */
int pp_resume_screen_head(const uint8_t *head, size_t len, long long file_size, struct pp_resume_screen *s);
/* The picture's size on a W x H screen: the size the game was shown at (scaled with the screen when RetroArch's
 * video size was another); without it, the largest whole multiple of the picture that fits; fitted, aspect kept,
 * when larger than the screen. */
void pp_resume_screen_fit(const struct pp_resume_screen *s, int W, int H, int *ow, int *oh);

#endif
