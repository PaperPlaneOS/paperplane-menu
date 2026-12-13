/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: the systems the menu runs (systems.h), the rows added after the first ones. */
#include "listing.h"
#include "systems.h"
#include "unit.h"

static const struct pp_system *find(const char *folder)
{
	for (int i = 0; i < pp_system_count; i++)
		if (!strcmp(pp_systems[i].folder, folder)) return &pp_systems[i];
	return NULL;
}

void test_systems(void)
{
	const struct pp_system *wsc = find("WSC"), *ws = find("WS"), *supa = find("SUPA");
	CHECK(wsc && ws && supa);
	if (!wsc || !ws || !supa) return;
	/* WonderSwan: WonderSwan Color's core, its own folder and name; .ws games, zipped or not. */
	CHECK_STR(ws->title, "WS");
	CHECK_STR(ws->core, wsc->core);
	CHECK(pp_name_visible("Gunpey.ws", 0, ws->exts) && pp_name_visible("Gunpey.zip", 0, ws->exts));
	CHECK(!pp_name_visible("Judgement Silversword.wsc", 0, ws->exts));
	/* Watara Supervision: the Potator core, .sv and .bin games, zipped or not. */
	CHECK_STR(supa->title, "Watara SV");
	CHECK_STR(supa->core, "potator_libretro.so");
	CHECK(pp_name_visible("Crystball.sv", 0, supa->exts) && pp_name_visible("Crystball.bin", 0, supa->exts) &&
	      pp_name_visible("Crystball.zip", 0, supa->exts));
	CHECK(!pp_name_visible("Crystball.ws", 0, supa->exts));
	CHECK_EQ(ws->flags | supa->flags, 0u);
	/* Right after WonderSwan Color, in that order. */
	CHECK(ws == wsc + 1 && supa == ws + 1);
}
