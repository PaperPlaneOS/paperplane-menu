/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: icons. */
#include "draw.h"
#include "icons.h"
#include "systems.h"
#include "unit.h"

/* Icons: one for every system, Settings, a fallback; all decode to 64 x 64. */
void test_icons(void)
{
	for (int i = 0; i < pp_system_count; i++) {
		const uint8_t *a = pp_icon_get(pp_systems[i].folder);
		CHECK(a != NULL);
		if (!a) { fprintf(stderr, "no icon for %s\n", pp_systems[i].folder); continue; }
		/* A real drawing: some full coverage, mostly empty, some edge pixels. */
		int full = 0, none = 0, edge = 0;
		for (int k = 0; k < PP_ICON_PX * PP_ICON_PX; k++) {
			if (a[k] == 255) full++; else if (a[k] == 0) none++; else edge++;
		}
		CHECK(full > 600 && none > 1000 && edge > 20);
		/* Within the margin: nothing on the outermost pixel ring. */
		for (int k = 0; k < PP_ICON_PX; k++) {
			CHECK_EQ(a[k] | a[(PP_ICON_PX - 1) * PP_ICON_PX + k] | a[k * PP_ICON_PX] | a[k * PP_ICON_PX + PP_ICON_PX - 1], 0);
		}
	}
	unsigned us, before = pp_icon_decoded(&us);
	CHECK_EQ(before, (unsigned)pp_system_count);
	/* Asked again: no second decode. */
	CHECK(pp_icon_get("GBA") == pp_icon_get("GBA"));
	CHECK_EQ(pp_icon_decoded(&us), before);
	/* Different systems, different pictures (no copy-paste slips). */
	for (int i = 0; i < pp_system_count; i++)
		for (int j = 0; j < i; j++)
			CHECK(memcmp(pp_icon_get(pp_systems[i].folder), pp_icon_get(pp_systems[j].folder), PP_ICON_PX * PP_ICON_PX) != 0);
	CHECK(pp_icon_get("_settings") != NULL);
	CHECK(pp_icon_get("NOSUCH") == NULL);
	CHECK(pp_icon_get("") == NULL);
	CHECK(pp_icon_fallback() != NULL);
	CHECK(pp_icon_fallback() == pp_icon_get("_fallback"));
	/* Drawing: full coverage is the colour, none leaves the background, an edge is between. */
	pp_fill(0, 0, 64, 64, 0x000000);
	const uint8_t *a = pp_icon_get("GBA");
	pp_icon_draw(a, 0, 0, 0xFFFFFF);
	for (int k = 0; k < 64 * 64; k++) {
		pp_px p = pp_frame[(k / 64) * pp_screen.w + k % 64];
		if (a[k] == 255) CHECK_EQ(p, 0xFFFFFF);
		else if (a[k] == 0) CHECK_EQ(p, 0);
		else CHECK_EQ(p, (pp_px)(a[k] * 0x010101u));
	}
	/* Off the screen: not drawn at all. */
	pp_fill(0, 0, pp_screen.w, pp_screen.h, 0x123456);
	pp_icon_draw(a, pp_screen.w - 10, 0, 0xFFFFFF);
	pp_icon_draw(a, -1, 0, 0xFFFFFF);
	CHECK_EQ(pp_frame[pp_screen.w - 5 + 30 * pp_screen.w], 0x123456);
	/* The bigger sets (PP_ICON_SIZES): every icon there, its outermost ring empty, about as much ink
	 * for its area as the 64 px one; each set decoded on its own, only when asked for. */
	static const int sizes[] = { PP_ICON_SIZES };
	CHECK_EQ(sizes[0], PP_ICON_PX);
	for (size_t s = 1; s < sizeof sizes / sizeof sizes[0]; s++) {
		const int B = sizes[s];
		CHECK(B > sizes[s - 1]);
		unsigned before_set = pp_icon_decoded(&us);
		for (int i = 0; i < pp_system_count; i++) {
			const uint8_t *b = pp_icon_get_px(pp_systems[i].folder, B);
			CHECK(b != NULL && b != pp_icon_get(pp_systems[i].folder));
			if (!b) continue;
			for (int k = 0; k < B; k++) CHECK_EQ(b[k] | b[(B - 1) * B + k] | b[k * B] | b[k * B + B - 1], 0);
			long ink = 0, ink64 = 0;
			const uint8_t *a64 = pp_icon_get(pp_systems[i].folder);
			for (int k = 0; k < B * B; k++) ink += b[k];
			for (int k = 0; k < PP_ICON_PX * PP_ICON_PX; k++) ink64 += a64[k];
			/* ink / B^2 against ink64 / 64^2, within 5 %. */
			long lhs = ink * PP_ICON_PX * PP_ICON_PX, rhs = ink64 * B * B;
			CHECK(lhs * 20 > rhs * 19 && lhs * 20 < rhs * 21);
		}
		CHECK_EQ(pp_icon_decoded(&us), before_set + (unsigned)pp_system_count);
		CHECK(pp_icon_get_px("GBA", B) == pp_icon_get_px("GBA", B));
		CHECK(pp_icon_fallback_px(B) == pp_icon_get_px("_fallback", B));
	}
	CHECK(pp_icon_get_px("GBA", 100) == NULL);
}
