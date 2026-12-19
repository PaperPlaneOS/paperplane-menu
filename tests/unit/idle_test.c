/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: idle. */
#include "idle.h"
#include "unit.h"

void test_idle(void)
{
	struct pp_idle st;
	uint64_t t = 100000;
	/* The chain: screen off at 60 s, sleep 60 s after that. */
	pp_idle_init(&st, t, 60, 60, 0);
	CHECK_EQ(pp_idle_next_ms(&st, t, 0, 0), t + 60000);
	CHECK_EQ(pp_idle_tick(&st, t + 59999, 0, 0), IDLE_NOTHING);
	CHECK_EQ(pp_idle_tick(&st, t + 60000, 0, 0), IDLE_SCREEN_OFF);
	CHECK(st.screen_off);
	CHECK_EQ(pp_idle_tick(&st, t + 61000, 0, 0), IDLE_NOTHING);
	CHECK_EQ(pp_idle_next_ms(&st, t + 61000, 0, 0), t + 120000);
	CHECK_EQ(pp_idle_tick(&st, t + 119999, 0, 0), IDLE_NOTHING);
	CHECK_EQ(pp_idle_tick(&st, t + 120000, 0, 0), IDLE_SLEEP);
	CHECK_EQ(pp_idle_tick(&st, t + 130000, 0, 0), IDLE_NOTHING); /* once only */
	CHECK_EQ(pp_idle_next_ms(&st, t + 130000, 0, 0), UINT64_MAX);
	/* The wake is a key: screen on, and the key is not passed on. The next key is. */
	CHECK_EQ(pp_idle_input(&st, t + 200000), IDLE_SCREEN_ON);
	CHECK(!st.screen_off);
	CHECK_EQ(pp_idle_input(&st, t + 200001), IDLE_NOTHING);
	t += 200001;
	/* A key while the screen is off cancels the sleep. */
	CHECK_EQ(pp_idle_tick(&st, t + 60000, 0, 0), IDLE_SCREEN_OFF);
	CHECK_EQ(pp_idle_input(&st, t + 90000), IDLE_SCREEN_ON);
	CHECK_EQ(pp_idle_tick(&st, t + 120000, 0, 0), IDLE_NOTHING);
	t += 90000;
	/* While charging: screen off as usual, no sleep; it waits for the charger to go. */
	CHECK_EQ(pp_idle_tick(&st, t + 60000, 1, 0), IDLE_SCREEN_OFF);
	CHECK_EQ(pp_idle_tick(&st, t + 600000, 1, 0), IDLE_NOTHING);
	CHECK_EQ(pp_idle_next_ms(&st, t + 600000, 1, 0), UINT64_MAX);
	/* Pulling the charger restarts the count, without turning the screen on. */
	pp_idle_touch(&st, t + 700000);
	CHECK(st.screen_off);
	CHECK_EQ(pp_idle_next_ms(&st, t + 700000, 0, 0), t + 760000);
	CHECK_EQ(pp_idle_tick(&st, t + 759999, 0, 0), IDLE_NOTHING);
	CHECK_EQ(pp_idle_tick(&st, t + 760000, 0, 0), IDLE_SLEEP);
	/* A hold that ends (a scraper run): the sleep comes Sleep delay after its end, the screen still off. */
	pp_idle_init(&st, 0, 30, 60, 0);
	CHECK_EQ(pp_idle_tick(&st, 30000, 1, 0), IDLE_SCREEN_OFF);
	CHECK_EQ(pp_idle_tick(&st, 500000, 1, 0), IDLE_NOTHING);
	pp_idle_sleep_restart(&st, 500000);
	CHECK(st.screen_off);
	CHECK_EQ(pp_idle_next_ms(&st, 500000, 0, 0), 560000);
	CHECK_EQ(pp_idle_tick(&st, 559999, 0, 0), IDLE_NOTHING);
	CHECK_EQ(pp_idle_tick(&st, 560000, 0, 0), IDLE_SLEEP);
	/* Ended with the screen on: nothing changes; ended after a refused sleep: still no retry until a key. */
	pp_idle_init(&st, 0, 30, 60, 0);
	pp_idle_sleep_restart(&st, 10000);
	CHECK(!st.screen_off);
	CHECK_EQ(pp_idle_next_ms(&st, 10000, 0, 0), 30000);
	pp_idle_sleep_failed(&st);
	pp_idle_sleep_restart(&st, 20000);
	CHECK_EQ(pp_idle_next_ms(&st, 20000, 0, 0), UINT64_MAX);
	/* Immediately: the second tick at the same time sleeps. */
	pp_idle_init(&st, 0, 30, 0, 0);
	CHECK_EQ(pp_idle_tick(&st, 30000, 0, 0), IDLE_SCREEN_OFF);
	CHECK_EQ(pp_idle_tick(&st, 30000, 0, 0), IDLE_SLEEP);
	/* The longest sleep delay, 15 m: still a sleep once the screen has gone off. */
	pp_idle_init(&st, 0, 30, 900, 0);
	CHECK_EQ(pp_idle_tick(&st, 30000, 0, 0), IDLE_SCREEN_OFF);
	CHECK_EQ(pp_idle_next_ms(&st, 30000, 0, 0), 930000);
	CHECK_EQ(pp_idle_tick(&st, 930000, 0, 0), IDLE_SLEEP);
	/* Screen never off: nothing at all from the timers. */
	pp_idle_init(&st, 0, 0, 0, 0);
	CHECK_EQ(pp_idle_next_ms(&st, 0, 0, 0), UINT64_MAX);
	CHECK_EQ(pp_idle_tick(&st, 1000000000, 0, 0), IDLE_NOTHING);
	/* A Power tap that can't sleep (charging): screen off now, sleep count as after the timer. */
	pp_idle_init(&st, 0, 600, 60, 0);
	pp_idle_screen_off_now(&st, 5000);
	CHECK(st.screen_off);
	CHECK_EQ(pp_idle_tick(&st, 64999, 1, 0), IDLE_NOTHING);
	CHECK_EQ(pp_idle_tick(&st, 65000, 1, 0), IDLE_NOTHING);
	CHECK_EQ(pp_idle_tick(&st, 65000, 0, 0), IDLE_SLEEP);
	/* The kernel refused: screen stays off, no retry until a key. */
	pp_idle_init(&st, 0, 30, 0, 0);
	CHECK_EQ(pp_idle_tick(&st, 30000, 0, 0), IDLE_SCREEN_OFF);
	CHECK_EQ(pp_idle_tick(&st, 30000, 0, 0), IDLE_SLEEP);
	pp_idle_sleep_failed(&st);
	CHECK(st.screen_off);
	CHECK_EQ(pp_idle_next_ms(&st, 30000, 0, 0), UINT64_MAX);
	CHECK_EQ(pp_idle_input(&st, 40000), IDLE_SCREEN_ON);
	/* Changing the settings moves the screen-off deadline at once. */
	pp_idle_init(&st, 0, 60, 60, 0);
	pp_idle_configure(&st, 15, 0, 0);
	CHECK_EQ(pp_idle_next_ms(&st, 0, 0, 0), 15000);
	pp_idle_configure(&st, 15, -7, 0); /* no such value: at once */
	CHECK_EQ(st.sleep_after_s, 0);
}

/* The screensaver (screensaver.h): after saver_s with no key when it can start; Screen off delay then counts from its
 * start. Off, or unable to start (no clips, a screen it may not cover): the screen goes off from the last key. */
void test_idle_saver(void)
{
	struct pp_idle st;
	/* On: the screensaver at 5 m, the screen off 2 m after it, then sleep 1 m after that. */
	pp_idle_init(&st, 0, 120, 60, 300);
	CHECK_EQ(pp_idle_next_ms(&st, 0, 0, 1), 300000);
	CHECK_EQ(pp_idle_tick(&st, 120000, 0, 1), IDLE_NOTHING); /* not at Screen off delay from the key */
	CHECK_EQ(pp_idle_tick(&st, 299999, 0, 1), IDLE_NOTHING);
	CHECK_EQ(pp_idle_tick(&st, 300000, 0, 1), IDLE_SAVER_ON);
	CHECK(st.saver && !st.screen_off);
	CHECK_EQ(pp_idle_next_ms(&st, 300000, 0, 1), 420000);
	CHECK_EQ(pp_idle_next_ms(&st, 300000, 0, 0), 420000); /* showing: whatever saver_ok says now */
	CHECK_EQ(pp_idle_tick(&st, 419999, 0, 0), IDLE_NOTHING);
	CHECK_EQ(pp_idle_tick(&st, 420000, 0, 1), IDLE_SCREEN_OFF);
	CHECK(st.screen_off && !st.saver);
	CHECK_EQ(pp_idle_tick(&st, 479999, 0, 1), IDLE_NOTHING);
	CHECK_EQ(pp_idle_tick(&st, 480000, 0, 1), IDLE_SLEEP);
	/* The wake: the screen on, no screensaver; it comes again saver_s after that key. */
	CHECK_EQ(pp_idle_input(&st, 500000), IDLE_SCREEN_ON);
	CHECK(!st.saver);
	CHECK_EQ(pp_idle_next_ms(&st, 500000, 0, 1), 800000);
	/* A key while it shows ends it, and is the caller's: IDLE_SAVER_OFF; the next key is an ordinary one. */
	CHECK_EQ(pp_idle_tick(&st, 800000, 0, 1), IDLE_SAVER_ON);
	CHECK_EQ(pp_idle_input(&st, 810000), IDLE_SAVER_OFF);
	CHECK(!st.saver && !st.screen_off);
	CHECK_EQ(pp_idle_input(&st, 810001), IDLE_NOTHING);
	CHECK_EQ(pp_idle_next_ms(&st, 810001, 0, 1), 1110001);
	/* Unable to start (no clips, or a screen it may not cover): as without it, the screen off 2 m after the key. */
	pp_idle_init(&st, 0, 120, 60, 300);
	CHECK_EQ(pp_idle_next_ms(&st, 0, 0, 0), 120000);
	CHECK_EQ(pp_idle_tick(&st, 120000, 0, 0), IDLE_SCREEN_OFF);
	CHECK(!st.saver);
	/* Off: the same, whatever saver_ok says. */
	pp_idle_init(&st, 0, 120, 60, 0);
	CHECK_EQ(pp_idle_next_ms(&st, 0, 0, 1), 120000);
	CHECK_EQ(pp_idle_tick(&st, 119999, 0, 1), IDLE_NOTHING);
	CHECK_EQ(pp_idle_tick(&st, 120000, 0, 1), IDLE_SCREEN_OFF);
	/* Screen off delay Never: the screensaver plays on. */
	pp_idle_init(&st, 0, 0, 60, 60);
	CHECK_EQ(pp_idle_tick(&st, 60000, 0, 1), IDLE_SAVER_ON);
	CHECK_EQ(pp_idle_next_ms(&st, 60000, 0, 1), UINT64_MAX);
	CHECK_EQ(pp_idle_tick(&st, 1000000000, 0, 1), IDLE_NOTHING);
	CHECK(st.saver && !st.screen_off);
	/* A Power tap while it shows (screen off now): it ends with the screen. */
	pp_idle_init(&st, 0, 120, 60, 60);
	CHECK_EQ(pp_idle_tick(&st, 60000, 0, 1), IDLE_SAVER_ON);
	pp_idle_screen_off_now(&st, 70000);
	CHECK(st.screen_off && !st.saver);
	CHECK_EQ(pp_idle_input(&st, 80000), IDLE_SCREEN_ON);
	/* The charger while it shows: it stays, and Screen off delay counts from then. */
	pp_idle_init(&st, 0, 120, 60, 60);
	CHECK_EQ(pp_idle_tick(&st, 60000, 0, 1), IDLE_SAVER_ON);
	pp_idle_touch(&st, 100000);
	CHECK(st.saver);
	CHECK_EQ(pp_idle_next_ms(&st, 100000, 0, 1), 220000);
	/* No clip it can play: it ends without a key, and the screen goes off as without it (here at once). */
	pp_idle_init(&st, 0, 120, 60, 300);
	CHECK_EQ(pp_idle_tick(&st, 300000, 0, 1), IDLE_SAVER_ON);
	pp_idle_saver_end(&st);
	CHECK(!st.saver);
	CHECK_EQ(pp_idle_tick(&st, 300001, 0, 0), IDLE_SCREEN_OFF);
	/* Changing Screensaver delay moves its start at once. */
	pp_idle_init(&st, 0, 120, 60, 300);
	pp_idle_configure(&st, 120, 60, 60);
	CHECK_EQ(pp_idle_next_ms(&st, 0, 0, 1), 60000);
}
