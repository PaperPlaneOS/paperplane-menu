/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the left stick as a d-pad.
 *
 * On every device whose joypad reports a left stick (ABS_X and ABS_Y with a range; the R36S: -1800..1800, flat 32)
 * the stick moves the menu as the d-pad does; the right stick does nothing. A device without stick
 * axes (the A10 Mini V4) never gets here. Each axis uses its own reported range: the centre is its
 * middle, and a deflection is a fraction of the half range on its side, in thousandths. Press past STICK_PRESS and
 * outside flat; release below STICK_RELEASE or inside flat. The larger axis wins, and the other takes over only once
 * larger by STICK_SWITCH, so a stick held near 45 degrees does not flicker. The result is presses and releases of
 * B_UP/B_DOWN/B_LEFT/B_RIGHT, so main.c's hold-repeat applies; up is the axis's minimum. Pure logic, no I/O
 * (input_evdev.c feeds it, tests/unit/stick_test.c checks it). */
#ifndef PP_STICK_H
#define PP_STICK_H

#include "input.h"

#define STICK_PRESS 500
#define STICK_RELEASE 250
#define STICK_SWITCH 125

struct pp_stick_axis { int min, max, flat, value; };
struct pp_stick { int valid; struct pp_stick_axis ax[2]; /* 0 ABS_X, 1 ABS_Y */ enum pp_btn held; };

/* An axis is usable when its range has room for the thresholds (at least 8 steps). */
static inline int pp_stick_axis_ok(int min, int max) { return (long long)max - min >= 8; }

/* Sets up the stick from the two axes' ranges and current values; valid only if both are usable. */
static inline void pp_stick_init(struct pp_stick *s, int xmin, int xmax, int xflat, int xval,
                                 int ymin, int ymax, int yflat, int yval)
{
	s->ax[0] = (struct pp_stick_axis){ xmin, xmax, xflat < 0 ? 0 : xflat, xval };
	s->ax[1] = (struct pp_stick_axis){ ymin, ymax, yflat < 0 ? 0 : yflat, yval };
	s->valid = pp_stick_axis_ok(xmin, xmax) && pp_stick_axis_ok(ymin, ymax);
	s->held = BTN_NONE_;
}

/* The deflection of one axis: *sign -1 towards min, 1 towards max, 0 inside flat; returns
 * thousandths of the half range on that side (0..1000, clamped). */
static inline int pp_stick_deflection(const struct pp_stick_axis *a, int *sign)
{
	long long lo = a->min, hi = a->max, v = a->value;
	/* Twice the distance from the centre, against twice the half range (the range): no rounding. */
	long long twice_d = 2 * v - (lo + hi), d = twice_d < 0 ? -twice_d : twice_d;
	*sign = 0;
	if (d <= 2LL * a->flat || hi <= lo) return 0;
	*sign = twice_d < 0 ? -1 : 1;
	long long f = d * 1000 / (hi - lo);
	return f > 1000 ? 1000 : (int)f;
}

static inline enum pp_btn pp_stick_dir(int axis, int sign)
{
	if (!sign) return BTN_NONE_;
	return axis ? (sign < 0 ? B_UP : B_DOWN) : (sign < 0 ? B_LEFT : B_RIGHT);
}

/* One axis event (axis 0 X, 1 Y). Writes at most two key events to out (the release of the
 * direction held, then the press of the new one) and returns how many. */
static inline int pp_stick_event(struct pp_stick *s, int axis, int value, struct pp_key_event *out, int room)
{
	if (!s->valid || axis < 0 || axis > 1) return 0;
	s->ax[axis].value = value;
	int sg[2], f[2];
	f[0] = pp_stick_deflection(&s->ax[0], &sg[0]);
	f[1] = pp_stick_deflection(&s->ax[1], &sg[1]);
	/* The candidate: the larger axis past the press threshold (on a tie, Y: menus are lists). */
	int c = f[1] >= f[0] ? 1 : 0;
	enum pp_btn want = f[c] >= STICK_PRESS ? pp_stick_dir(c, sg[c]) : BTN_NONE_;
	if (s->held != BTN_NONE_) {
		int ha = (s->held == B_UP || s->held == B_DOWN) ? 1 : 0;
		int keep = pp_stick_dir(ha, sg[ha]) == s->held && f[ha] >= STICK_RELEASE;
		/* The other axis takes over only when clearly larger. */
		if (keep && f[!ha] >= STICK_PRESS && f[!ha] >= f[ha] + STICK_SWITCH) keep = 0;
		if (keep) return 0;
	}
	int n = 0;
	if (s->held != BTN_NONE_ && s->held != want && n < room) {
		out[n].btn = s->held;
		out[n++].pressed = 0;
		s->held = BTN_NONE_;
	}
	if (want != BTN_NONE_ && s->held == BTN_NONE_ && n < room) {
		out[n].btn = want;
		out[n++].pressed = 1;
		s->held = want;
	}
	return n;
}

#endif
