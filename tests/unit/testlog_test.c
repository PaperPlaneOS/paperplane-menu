/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: testlog. */
#include "testlog.h"
#include "unit.h"

/* A test boot (src/core/testlog.h): the last pp_testlog= word decides, on only for exactly pp_testlog=1, as
 * PaperPlane's testlog_on. */
void test_testlog(void)
{
	static const struct { const char *line; int on; } cases[] = {
		{ "root=/dev/mmcblk0p2 ro frontend=paperplane pp_testlog=1 quiet", 1 },
		{ "root=/dev/mmcblk0p2 pp_testlog=1\n", 1 },
		{ "a\tpp_testlog=1\tb", 1 },
		{ "pp_testlog=0 pp_testlog=1", 1 },
		{ "pp_testlog=1 pp_testlog=0", 0 },
		{ "pp_testlog=1 pp_testlog=", 0 },
		{ "pp_testlog=10", 0 },
		{ "pp_testlog=", 0 },
		{ "pp_testlog", 0 },
		{ "xpp_testlog=1", 0 },
		{ "pp_testlog=yes", 0 },
		{ "pp_hwtest=1", 0 },
		{ "", 0 },
	};
	for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) CHECK(pp_testlog_parse(cases[i].line) == cases[i].on);
	CHECK(pp_cmdline_is_1("pp_hwtest=0 pp_hwtest=1", "pp_hwtest=") == 1);
	CHECK(pp_testlog == 0); /* nothing read before pp_testlog_init */
}
