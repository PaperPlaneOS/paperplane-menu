/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: Settings > Input test, a screen that shows every button and stick as the device reports them.
 *
 * Layout: L2 L1 and R1 R2 at the top, the d-pad on the left, X Y A B in a diamond on the right, the sticks' row, a row
 * of Select, F (PP_F_NAME), Start, L3 and R3, and a row of Vol + and Vol -; a button lights in the accent colour while
 * held. What shows is asked of the device when the screen opens (input.h): Select, F, Start and the volume keys only
 * where a node reports their codes (pp_input_has), a stick where the joypad reports both its axes and the device has
 * it (pp_input_sticks: no more sticks than the device's fact PP_CAP_STICKS), L3 and R3 only with their stick (the V4's
 * joypad registers both codes and has no sticks), on a one-stick device both with its stick. A row with nothing in it
 * is left out.
 *
 * Sticks: a circle per stick with a dot at the raw position, each axis mapped from its reported minimum to its maximum
 * (no scaling, no deadzone), a trail that fades in ITEST_TRAIL_MS and the raw values under it. While the screen is open
 * the axes go to it (pp_input_axis_sink) and the left stick moves nothing.
 *
 * Keys: every button but Power only lights here (pp_itest_takes). Power keeps its own: a tap sleeps, a hold asks to
 * power off. B held ITEST_HOLD_MS leaves. A sleep, or anything else that empties the input queues, lets go of every
 * button (pp_input_flushes). Frames: on a key, and at most one every ITEST_FRAME_MS while a stick moves or a trail
 * fades. On a test boot the log has each press and release, each moving stick's range once a second, and what the
 * screen found when it opened (input_test lines). */
#ifndef PP_INPUT_TEST_H
#define PP_INPUT_TEST_H

#include <stddef.h>
#include <stdint.h>

#include "input.h"
#include "pp.h"

#define ITEST_HOLD_MS 1000  /* B held this long leaves the screen */
#define ITEST_FRAME_MS 33   /* a moving stick's frames: about 30 a second */
#define ITEST_TRAIL_MS 400  /* a trail's segment fades out in this long */
#define ITEST_TRAIL_N 48    /* reports kept per stick for the trail: the kernel's at 100 a second and more */
#define ITEST_LOG_MS 1000   /* a test boot's stick lines: one per moving stick a second */

/* ---- pure parts (tests/unit/input_test_test.c) ---- */

/* The keys the screen takes while open: every button but Power. */
static inline int pp_itest_takes(enum pp_btn b) { return (int)b > BTN_NONE_ && (int)b < PP_BTN_ALL && b != B_POWER; }

/* An axis's raw value v, reported as min..max, as pixels from the circle's centre: -r at min, r at max, 0 at the
 * middle of the range, rounded to the nearest; outside the range clamped to -r..r. 0 for an empty range. */
static inline int pp_itest_axis_px(int v, int min, int max, int r)
{
	if (max <= min || r <= 0) return 0;
	long long num = (2LL * v - min - max) * r, den = (long long)max - min;
	long long q = num >= 0 ? (num + den / 2) / den : -((-num + den / 2) / den);
	return q > r ? r : q < -r ? -r : (int)q;
}

/* The largest n with n * n <= v. */
static inline long long pp_itest_isqrt(long long v)
{
	if (v <= 0) return 0;
	long long x = v, y = (x + 1) / 2;
	while (y < x) { x = y; y = (x + v / x) / 2; }
	return x;
}

/* A point dx, dy from the centre, pulled in along its line to the circle of radius r where it is outside it (the
 * corners of the axes' square). */
static inline void pp_itest_clamp(int *dx, int *dy, int r)
{
	long long d2 = (long long)*dx * *dx + (long long)*dy * *dy;
	if (r <= 0 || d2 <= (long long)r * r) return;
	long long d = pp_itest_isqrt(d2);
	if (d * d < d2) d++; /* rounded up: never outside */
	*dx = (int)((long long)*dx * r / d);
	*dy = (int)((long long)*dy * r / d);
}

/* B's hold: the time it went down, while it is down. */
struct pp_itest_hold { int down; uint64_t at; };
static inline void pp_itest_hold_key(struct pp_itest_hold *h, int pressed, uint64_t now)
{
	if (pressed && !h->down) h->at = now;
	h->down = pressed != 0;
}
/* ms until the hold leaves the screen, 0 when it is due, -1 when B is up. */
static inline int pp_itest_hold_left(const struct pp_itest_hold *h, uint64_t now)
{
	if (!h->down) return -1;
	return now >= h->at + ITEST_HOLD_MS ? 0 : (int)(h->at + ITEST_HOLD_MS - now);
}

/* ---- the screen ---- */

void pp_itest_open(uint64_t now);
int pp_itest_active(void);
/* A key the screen takes (pp_itest_takes), pressed or let go. */
void pp_itest_key(enum pp_btn b, int pressed, uint64_t now);
/* What is due: ITEST_REDRAW a frame, ITEST_USED a stick moved enough to count as use (main.c: the idle timers start
 * again), ITEST_CLOSED B was held long enough and the screen closed. 0 while closed. */
enum { ITEST_REDRAW = 1, ITEST_USED = 2, ITEST_CLOSED = 4 };
int pp_itest_poll(uint64_t now);
/* ms until pp_itest_poll has something due; -1 when nothing will be (and while closed). With the screen off no
 * stick frames, only B's hold and a test boot's line. */
int pp_itest_timeout(uint64_t now, int screen_off);
/* The screen between the title bar and the footer (ui.c draws those: "Input test", "Hold B  Back"). */
void pp_itest_draw(pp_px accent);
/* Host tests: this screen's layout at the screen's size and step, with both sticks, their widest values and every
 * button a device of this platform can have (ui.c pp_ui_layout_check). */
int pp_itest_layout_check(char *why, size_t whylen);

#endif
