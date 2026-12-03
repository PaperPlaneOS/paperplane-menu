/* Unit tests: idle. GPL-2.0-only, see LICENSE. */
#include "idle.h"
#include "unit.h"

void test_idle(void)
{
	struct pp_idle st;
	uint64_t t = 100000;
	/* The chain: screen off at 60 s, sleep 60 s after that. */
	pp_idle_init(&st, t, 60, 60);
	CHECK_EQ(pp_idle_next_ms(&st, t, 0), t + 60000);
	CHECK_EQ(pp_idle_tick(&st, t + 59999, 0), IDLE_NOTHING);
	CHECK_EQ(pp_idle_tick(&st, t + 60000, 0), IDLE_SCREEN_OFF);
	CHECK(st.screen_off);
	CHECK_EQ(pp_idle_tick(&st, t + 61000, 0), IDLE_NOTHING);
	CHECK_EQ(pp_idle_next_ms(&st, t + 61000, 0), t + 120000);
	CHECK_EQ(pp_idle_tick(&st, t + 119999, 0), IDLE_NOTHING);
	CHECK_EQ(pp_idle_tick(&st, t + 120000, 0), IDLE_SLEEP);
	CHECK_EQ(pp_idle_tick(&st, t + 130000, 0), IDLE_NOTHING); /* once only */
	CHECK_EQ(pp_idle_next_ms(&st, t + 130000, 0), UINT64_MAX);
	/* The wake is a key: screen on, and the key is not passed on. The next key is. */
	CHECK_EQ(pp_idle_input(&st, t + 200000), IDLE_SCREEN_ON);
	CHECK(!st.screen_off);
	CHECK_EQ(pp_idle_input(&st, t + 200001), IDLE_NOTHING);
	t += 200001;
	/* A key while the screen is off cancels the sleep. */
	CHECK_EQ(pp_idle_tick(&st, t + 60000, 0), IDLE_SCREEN_OFF);
	CHECK_EQ(pp_idle_input(&st, t + 90000), IDLE_SCREEN_ON);
	CHECK_EQ(pp_idle_tick(&st, t + 120000, 0), IDLE_NOTHING);
	t += 90000;
	/* While charging: screen off as usual, no sleep; it waits for the charger to go. */
	CHECK_EQ(pp_idle_tick(&st, t + 60000, 1), IDLE_SCREEN_OFF);
	CHECK_EQ(pp_idle_tick(&st, t + 600000, 1), IDLE_NOTHING);
	CHECK_EQ(pp_idle_next_ms(&st, t + 600000, 1), UINT64_MAX);
	/* Pulling the charger restarts the count, without turning the screen on. */
	pp_idle_touch(&st, t + 700000);
	CHECK(st.screen_off);
	CHECK_EQ(pp_idle_next_ms(&st, t + 700000, 0), t + 760000);
	CHECK_EQ(pp_idle_tick(&st, t + 759999, 0), IDLE_NOTHING);
	CHECK_EQ(pp_idle_tick(&st, t + 760000, 0), IDLE_SLEEP);
	/* Immediately: the second tick at the same time sleeps. */
	pp_idle_init(&st, 0, 30, 0);
	CHECK_EQ(pp_idle_tick(&st, 30000, 0), IDLE_SCREEN_OFF);
	CHECK_EQ(pp_idle_tick(&st, 30000, 0), IDLE_SLEEP);
	/* Never sleep: the screen goes off and stays off. */
	pp_idle_init(&st, 0, 30, PP_IDLE_SLEEP_NEVER);
	CHECK_EQ(pp_idle_tick(&st, 30000, 0), IDLE_SCREEN_OFF);
	CHECK_EQ(pp_idle_next_ms(&st, 30000, 0), UINT64_MAX);
	CHECK_EQ(pp_idle_tick(&st, 1000000000, 0), IDLE_NOTHING);
	pp_idle_touch(&st, 40000);
	CHECK_EQ(pp_idle_tick(&st, 1000000000, 0), IDLE_NOTHING);
	/* Screen never off: nothing at all from the timers. */
	pp_idle_init(&st, 0, 0, 0);
	CHECK_EQ(pp_idle_next_ms(&st, 0, 0), UINT64_MAX);
	CHECK_EQ(pp_idle_tick(&st, 1000000000, 0), IDLE_NOTHING);
	/* A Power tap that can't sleep (charging): screen off now, sleep count as after the timer. */
	pp_idle_init(&st, 0, 600, 60);
	pp_idle_screen_off_now(&st, 5000);
	CHECK(st.screen_off);
	CHECK_EQ(pp_idle_tick(&st, 64999, 1), IDLE_NOTHING);
	CHECK_EQ(pp_idle_tick(&st, 65000, 1), IDLE_NOTHING);
	CHECK_EQ(pp_idle_tick(&st, 65000, 0), IDLE_SLEEP);
	/* The kernel refused: screen stays off, no retry until a key. */
	pp_idle_init(&st, 0, 30, 0);
	CHECK_EQ(pp_idle_tick(&st, 30000, 0), IDLE_SCREEN_OFF);
	CHECK_EQ(pp_idle_tick(&st, 30000, 0), IDLE_SLEEP);
	pp_idle_sleep_failed(&st);
	CHECK(st.screen_off);
	CHECK_EQ(pp_idle_next_ms(&st, 30000, 0), UINT64_MAX);
	CHECK_EQ(pp_idle_input(&st, 40000), IDLE_SCREEN_ON);
	/* Changing the settings moves the screen-off deadline at once. */
	pp_idle_init(&st, 0, 60, 60);
	pp_idle_configure(&st, 15, 0);
	CHECK_EQ(pp_idle_next_ms(&st, 0, 0), 15000);
	pp_idle_configure(&st, 15, -7);
	CHECK_EQ(st.sleep_after_s, PP_IDLE_SLEEP_NEVER);
}
