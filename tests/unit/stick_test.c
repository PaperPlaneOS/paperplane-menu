/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: stick. */
#include "stick.h"
#include "unit.h"

/* The left stick as a d-pad (src/core/stick.h): one axis event, the key events it gives as "U+" (press) or
 * "U-" (release), in order, "" for none. */
static const char *stick_feed(struct pp_stick *s, int axis, int value)
{
	static char buf[16];
	struct pp_key_event ev[4];
	int n = pp_stick_event(s, axis, value, ev, 4);
	buf[0] = 0;
	for (int i = 0; i < n; i++) {
		static const char names[] = "?UDLR";
		size_t l = strlen(buf);
		buf[l] = ev[i].btn >= B_UP && ev[i].btn <= B_RIGHT ? names[ev[i].btn] : '?';
		buf[l + 1] = ev[i].pressed ? '+' : '-';
		buf[l + 2] = 0;
	}
	return buf;
}

void test_stick(void)
{
	struct pp_stick s;
	/* The R36S's left stick: -1800..1800, flat 32 (its kernel log). Half = 900, a quarter = 450. */
	pp_stick_init(&s, -1800, 1800, 32, 0, -1800, 1800, 32, 0);
	CHECK(s.valid);
	CHECK(!strcmp(stick_feed(&s, 1, -899), ""));    /* just under half: nothing */
	CHECK(!strcmp(stick_feed(&s, 1, -900), "U+"));  /* half: up pressed */
	CHECK(!strcmp(stick_feed(&s, 1, -1800), ""));   /* further: still held, main.c repeats */
	CHECK(!strcmp(stick_feed(&s, 1, -460), ""));    /* above a quarter: held (hysteresis) */
	CHECK(!strcmp(stick_feed(&s, 1, -449), "U-"));  /* below a quarter: released */
	CHECK(!strcmp(stick_feed(&s, 1, -800), ""));    /* back past a quarter but not half: nothing */
	CHECK(!strcmp(stick_feed(&s, 1, 1800), "D+"));  /* down */
	CHECK(!strcmp(stick_feed(&s, 1, -1800), "D-U+")); /* straight across: release, then press */
	CHECK(!strcmp(stick_feed(&s, 1, 0), "U-"));
	CHECK(!strcmp(stick_feed(&s, 0, -1000), "L+")); /* X: left and right */
	CHECK(!strcmp(stick_feed(&s, 0, 0), "L-"));
	CHECK(!strcmp(stick_feed(&s, 0, 1000), "R+"));
	CHECK(!strcmp(stick_feed(&s, 0, 0), "R-"));
	/* Diagonals: the larger axis wins; the other takes over only when larger by an eighth. */
	CHECK(!strcmp(stick_feed(&s, 1, -1300), "U+"));  /* 722 */
	CHECK(!strcmp(stick_feed(&s, 0, 1400), ""));     /* 777: not enough larger */
	CHECK(!strcmp(stick_feed(&s, 0, 1530), "U-R+")); /* 850 >= 722 + 125: right */
	CHECK(!strcmp(stick_feed(&s, 1, -1500), ""));    /* 833 against 850: right stays */
	CHECK(!strcmp(stick_feed(&s, 0, 0), "R-U+"));    /* right let go: up again */
	CHECK(!strcmp(stick_feed(&s, 1, 0), "U-"));
	pp_stick_init(&s, -1800, 1800, 32, 0, -1800, 1800, 32, 0);
	CHECK(!strcmp(stick_feed(&s, 0, -1800), "L+"));
	pp_stick_init(&s, -1800, 1800, 32, -1800, -1800, 1800, 32, 0);
	CHECK(!strcmp(stick_feed(&s, 1, -1800), "U+")); /* a tie from rest: Y */
	/* Flat: inside it nothing, even past half of a small range. */
	pp_stick_init(&s, -100, 100, 60, 0, -100, 100, 60, 0);
	CHECK(!strcmp(stick_feed(&s, 1, -60), ""));
	CHECK(!strcmp(stick_feed(&s, 1, -61), "U+"));
	CHECK(!strcmp(stick_feed(&s, 1, -59), "U-"));   /* back inside flat: released, though above a quarter */
	/* Another range, not centred on 0: 0..4095 (centre 2047.5), up at the minimum. */
	pp_stick_init(&s, 0, 4095, 0, 2048, 0, 4095, 0, 2048);
	CHECK(!strcmp(stick_feed(&s, 1, 1000), "U+"));  /* 511 */
	CHECK(!strcmp(stick_feed(&s, 1, 2048), "U-"));
	CHECK(!strcmp(stick_feed(&s, 0, 4095), "R+"));
	CHECK(!strcmp(stick_feed(&s, 0, 2048), "R-"));
	/* No usable range (an axis with min == max): no stick at all. The right stick is never fed. */
	pp_stick_init(&s, 0, 0, 0, 0, -1800, 1800, 32, 0);
	CHECK(!s.valid);
	CHECK(!strcmp(stick_feed(&s, 1, -1800), ""));
	pp_stick_init(&s, -1800, 1800, 32, 0, -1800, 1800, 32, 0);
	CHECK(!strcmp(stick_feed(&s, 2, -1800), ""));
	/* Room for one event only: the release; the press waits for the next event. */
	{
		struct pp_key_event ev[1];
		CHECK_EQ(pp_stick_event(&s, 1, 1800, ev, 1), 1);
		CHECK(ev[0].btn == B_DOWN && ev[0].pressed);
		CHECK_EQ(pp_stick_event(&s, 1, -1800, ev, 1), 1);
		CHECK(ev[0].btn == B_DOWN && !ev[0].pressed);
		CHECK(!strcmp(stick_feed(&s, 1, -1801), "U+"));
	}
}
