/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: input_test. */
#include "input_test.h"
#include "unit.h"

/* Settings > Input test's pure parts (src/features/input_test.h): which keys it takes, an axis's raw value on the circle, the
 * corners pulled in, and B's hold. */
void test_input_test(void)
{
	/* Keys: every button but Power, so the volume keys (and F with them) only light while it is open. */
	CHECK(pp_itest_takes(B_VOLUP)); CHECK(pp_itest_takes(B_VOLDOWN)); CHECK(pp_itest_takes(B_F));
	CHECK(pp_itest_takes(B_START)); CHECK(pp_itest_takes(B_B)); CHECK(pp_itest_takes(B_L3)); CHECK(pp_itest_takes(B_R3));
	CHECK(!pp_itest_takes(B_POWER)); CHECK(!pp_itest_takes(BTN_NONE_)); CHECK(!pp_itest_takes((enum pp_btn)PP_BTN_ALL));
	/* The R36S's range, -1800..1800, on a circle of radius 50: the raw value, no deadzone, ends at the edge. */
	CHECK_EQ(pp_itest_axis_px(-1800, -1800, 1800, 50), -50);
	CHECK_EQ(pp_itest_axis_px(1800, -1800, 1800, 50), 50);
	CHECK_EQ(pp_itest_axis_px(0, -1800, 1800, 50), 0);
	CHECK_EQ(pp_itest_axis_px(18, -1800, 1800, 50), 1);    /* 36 counts a pixel: 0.5 rounds away from 0 */
	CHECK_EQ(pp_itest_axis_px(17, -1800, 1800, 50), 0);
	CHECK_EQ(pp_itest_axis_px(-18, -1800, 1800, 50), -1);
	CHECK_EQ(pp_itest_axis_px(900, -1800, 1800, 50), 25);
	CHECK_EQ(pp_itest_axis_px(2500, -1800, 1800, 50), 50); /* past the reported range: clamped */
	CHECK_EQ(pp_itest_axis_px(-9999, -1800, 1800, 50), -50);
	/* A range not centred on 0: 0..4095, its middle 2047.5. */
	CHECK_EQ(pp_itest_axis_px(0, 0, 4095, 40), -40);
	CHECK_EQ(pp_itest_axis_px(4095, 0, 4095, 40), 40);
	CHECK_EQ(pp_itest_axis_px(2048, 0, 4095, 40), 0);
	CHECK_EQ(pp_itest_axis_px(3072, 0, 4095, 40), 20);
	/* 16-bit and an empty range. */
	CHECK_EQ(pp_itest_axis_px(-32768, -32768, 32767, 100), -100);
	CHECK_EQ(pp_itest_axis_px(32767, -32768, 32767, 100), 100);
	CHECK_EQ(pp_itest_axis_px(5, 3, 3, 50), 0);
	CHECK_EQ(pp_itest_axis_px(5, -10, 10, 0), 0);
	/* The square's corners pulled in to the circle along their line; inside it nothing moves. */
	{
		int x = 50, y = -50;
		pp_itest_clamp(&x, &y, 50);
		CHECK(x * x + y * y <= 50 * 50); CHECK_EQ(x, 35); CHECK_EQ(y, -35);
		x = 30; y = 40; pp_itest_clamp(&x, &y, 50); CHECK_EQ(x, 30); CHECK_EQ(y, 40); /* on the circle */
		x = 50; y = 0; pp_itest_clamp(&x, &y, 50); CHECK_EQ(x, 50); CHECK_EQ(y, 0);
		x = -10; y = 7; pp_itest_clamp(&x, &y, 50); CHECK_EQ(x, -10); CHECK_EQ(y, 7);
		for (int dx = -60; dx <= 60; dx += 7)
			for (int dy = -60; dy <= 60; dy += 5) {
				x = dx; y = dy;
				pp_itest_clamp(&x, &y, 47);
				CHECK(x * x + y * y <= 47 * 47);
			}
		CHECK_EQ(pp_itest_isqrt(0), 0); CHECK_EQ(pp_itest_isqrt(1), 1); CHECK_EQ(pp_itest_isqrt(24), 4);
		CHECK_EQ(pp_itest_isqrt(25), 5); CHECK_EQ(pp_itest_isqrt(2147395600LL), 46340);
	}
	/* B's hold: leaves after a second held; a short press does not; the time is from the press, not a second
	 * press while down; let go, nothing is due. */
	{
		struct pp_itest_hold h = { 0, 0 };
		CHECK_EQ(pp_itest_hold_left(&h, 5000), -1);
		pp_itest_hold_key(&h, 1, 1000);
		CHECK_EQ(pp_itest_hold_left(&h, 1000), ITEST_HOLD_MS);
		CHECK_EQ(pp_itest_hold_left(&h, 1999), 1);
		CHECK_EQ(pp_itest_hold_left(&h, 2000), 0);
		CHECK_EQ(pp_itest_hold_left(&h, 2500), 0);
		pp_itest_hold_key(&h, 1, 1500); /* a press while down (none comes from the kernel): the first counts */
		CHECK_EQ(pp_itest_hold_left(&h, 1999), 1);
		pp_itest_hold_key(&h, 0, 1400);
		CHECK_EQ(pp_itest_hold_left(&h, 3000), -1);
		pp_itest_hold_key(&h, 1, 4000); /* a short press: let go after 999 ms, nothing */
		CHECK_EQ(pp_itest_hold_left(&h, 4999), 1);
		pp_itest_hold_key(&h, 0, 4999);
		CHECK_EQ(pp_itest_hold_left(&h, 6000), -1);
	}
}
