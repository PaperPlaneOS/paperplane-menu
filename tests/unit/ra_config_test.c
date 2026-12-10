/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: ra_config. */
#include "ra_config.h"
#include "unit.h"

/* RetroArch's append list and the saved-settings line. */
void test_ra_config(void)
{
	char out[256], small[40];
	CHECK_EQ(pp_ra_append_chain(out, sizeof out, 0, "/g/s.cfg", "/r/p.cfg", "/run/rt.cfg", "/g/a.cfg"), 20);
	CHECK_STR(out, "/run/rt.cfg|/g/a.cfg"); /* as before this change */
	pp_ra_append_chain(out, sizeof out, 0, "/g/s.cfg", "/r/p.cfg", NULL, "/g/a.cfg");
	CHECK_STR(out, "/g/a.cfg");
	pp_ra_append_chain(out, sizeof out, 1, "/g/s.cfg", "/r/p.cfg", "/run/rt.cfg", "/g/a.cfg");
	CHECK_STR(out, "/g/s.cfg|/r/p.cfg|/run/rt.cfg|/g/a.cfg"); /* saved, protected, runtime, the user's append file */
	pp_ra_append_chain(out, sizeof out, 1, "/g/s.cfg", "/r/p.cfg", NULL, "/g/a.cfg");
	CHECK_STR(out, "/g/s.cfg|/r/p.cfg|/g/a.cfg");
	CHECK_EQ(pp_ra_append_chain(small, 20, 1, "/g/s.cfg", "/r/p.cfg", "/run/rt.cfg", "/g/a.cfg"), -1);
	CHECK_STR(small, "");
	CHECK_EQ(pp_ra_append_chain(small, 0, 0, "", "", NULL, ""), -1);
	CHECK_EQ(pp_ra_saved_line("PP_CONFIG_SAVED /mnt/games/PaperPlane/retroarch.cfg\n", "/mnt/games/PaperPlane/retroarch.cfg"), 1);
	CHECK_EQ(pp_ra_saved_line("PP_CONFIG_SAVED /mnt/games/PaperPlane/retroarch.cfg", "/mnt/games/PaperPlane/retroarch.cfg"), 1);
	CHECK_EQ(pp_ra_saved_line("PP_CONFIG_SAVED /mnt/games/PaperPlane/retroarch.cfg.bak\n", "/mnt/games/PaperPlane/retroarch.cfg"), 0);
	CHECK_EQ(pp_ra_saved_line("PP_CONFIG_SAVED /tmp/other.cfg\n", "/mnt/games/PaperPlane/retroarch.cfg"), 0);
	CHECK_EQ(pp_ra_saved_line("[Config] PP_CONFIG_SAVED /mnt/games/PaperPlane/retroarch.cfg\n", "/mnt/games/PaperPlane/retroarch.cfg"), 0);
	CHECK_EQ(pp_ra_saved_line("PP_TIMING ra_main 1\n", "/mnt/games/PaperPlane/retroarch.cfg"), 0);
}
