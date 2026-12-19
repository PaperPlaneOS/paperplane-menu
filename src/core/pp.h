/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: shared definitions. */
#ifndef PP_COMMON_H_
#define PP_COMMON_H_

#include <stddef.h>
#include <stdint.h>

/* The chip it runs on, found before the first frame (chip.h: one pp-menu for every chip), and what Linux 7.2
 * gives every chip (kernel_mainline.h). Each chip's own header is its sources' only. */
#include "chip.h"
#include "kernel_mainline.h"

typedef uint32_t pp_px; /* 0x00RRGGBB, the layout of DRM XRGB8888 */

/* The most values a screen with its own keys gives for what its keys can move (its pp_*_nav; ui.h pp_ui_move_sig). */
#define PP_NAV_MAX 8

/* The screen's size in pixels, read from the display when it opens (screen.c): 0 x 0 before,
 * then the same for the whole run. Everything that lays out or draws reads it, and runs after
 * the display has opened.
 *
 * The panel's size is the device's: pp_panel below, from the kernel command line's pp_screen=WxH. The display
 * backends take no other size than pp_panel's when it is known (display_fb.c: an fb0 of another size can be fbdev's
 * size shared with an external display; KMS then finds the built-in panel), and the fake display starts with it
 * (display_fake.c, PP_FAKE_SIZE). */
struct pp_screen { int w, h; };
extern struct pp_screen pp_screen;
/* The panel's size the display backends take before a display has opened (display_fb.c wanted_size, the fake
 * display's default): the kernel command line's pp_screen=WxH (main.c reads it before the display opens; PaperPlane
 * writes it on every image from the device data: 720x540 on the V4, 640x480 on the R36S and the RG40XXH, 720x480 on
 * the RG SP and the RG34XX). Without the word, or with one pp_panel_parse refuses, a device does not start (main.c);
 * the host takes the chip's stand-in panel_w x panel_h (chip.h). */
extern struct pp_screen pp_panel;
/* "WxH" as pp_screen= gives it: decimal, no sign or leading zero, a lower-case x, W 320 to 4096 and H 240
 * to 4096. 0 with *w, *h set, or -1 (malformed or out of range: nothing set). In memory only. */
int pp_panel_parse(const char *s, int *w, int *h);
/* The display backends, when a display has opened: the first call sets the size and allocates
 * pp_frame (draw.h); a later one accepts the same size only. 0, or -1 (another size, a size out
 * of range, or no memory). */
int pp_screen_set(int w, int h);
/* Host tests (ui.c pp_ui_layout_check): a rule of the layout that was a _Static_assert while the
 * size was fixed. For a function with `char *why, size_t whylen` that returns int. */
#define PP_LAYOUT_RULE(cond, text) \
	do { if (!(cond)) { snprintf(why, whylen, "%s", text); return -1; } } while (0)

/* Monotonic milliseconds. Same zero as /proc/uptime on this kernel. */
uint64_t pp_now_ms(void);

/* Buttons, after the mapping in input_evdev.c. */
enum pp_btn {
	BTN_NONE_ = 0,
	B_UP, B_DOWN, B_LEFT, B_RIGHT,
	B_A, B_B, B_X, B_Y,
	B_L1, B_R1, B_L2, B_R2,
	B_SELECT, B_START, B_F,
	B_VOLUP, B_VOLDOWN, B_POWER,
	B_COUNT
};

/* log.c: one line per event, to stdout (PaperPlane's frontend.log, on tmpfs) at once
 * and to a buffer that pp_log_flush_to_card() writes on GAMES. Never touches the
 * card itself, so it is safe before the first frame. */
void pp_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void pp_log_event(const char *event, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
int pp_log_flush_to_card(const char *games_root); /* worker thread only (PLATFORM=h700: locked, one flush at a time) */
/* A test boot (testlog.c): the lines kept for the card may take up to 32 MiB of memory instead of 256 KiB. */
void pp_log_test_room(int on);
/* With Diagnostic logs on, not on a test boot: 1 once the log's buffer is three quarters full, so the menu asks for a
 * flush, after which what is on the card leaves the buffer (otherwise lines past its 256 KiB are dropped). 0 otherwise.
 * Any thread. */
int pp_log_nearly_full(void);
/* The boot's log number (log.c next_boot_no: shared with PaperPlane's records; taken at the log's first flush, or now
 * if none has run): boot-<number>.txt. Waits for a flush under way or the number's lock: not for the main thread. */
int pp_log_boot_no(const char *games_root);

/* Paths and overrides. On the device the environment comes from PaperPlane's frontend
 * slot. PP_* exist for host tests. */
const char *pp_env(const char *name, const char *fallback);

/* rename(from, to) for a file or folder that must survive a power cut, then to itself and the folder that holds it
 * written to the card. On vfat the new directory entry has no cluster and size 0 until the renamed inode is written
 * back (up to about 30 s later): a sync of the file before the rename or of the folder after it does not fill it in,
 * and a cut meanwhile leaves an empty entry where both the old and the new contents were. 0, or -1 with errno. */
int pp_rename_synced(const char *from, const char *to);

#endif
