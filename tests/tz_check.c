/* SPDX-License-Identifier: GPL-3.0-or-later */
/* For tests/test_tz.py: reads "INDEX UTC" lines, prints "OFFSET" for each, from src/core/tz.c.
 * "-1 UTC POSIX" reads the rule from the line instead. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/core/tz.h"

int main(int argc, char **argv)
{
	char line[256];
	if (argc > 1 && !strcmp(argv[1], "befores")) {
		for (int i = 0; i < pp_zone_count; i++)
			if (pp_zones[i].before) printf("%s\t%lld\t%s\n", pp_zones[i].id, pp_zones[i].until, pp_zones[i].before);
		return 0;
	}
	if (argc > 1 && !strcmp(argv[1], "list")) {
		for (int i = 0; i < pp_zone_count; i++) printf("%s\t%s\t%s\n", pp_zones[i].id, pp_zones[i].posix, pp_zones[i].label);
		return 0;
	}
	while (fgets(line, sizeof line, stdin)) {
		int zone;
		long long utc;
		char posix[160] = "";
		if (sscanf(line, "%d %lld %159s", &zone, &utc, posix) < 2) continue;
		int off = 0, rc = 0;
		if (zone < 0) rc = pp_tz_offset(posix, utc, &off);
		else off = pp_zone_offset(zone, utc);
		printf("%d %d\n", rc, off);
	}
	return 0;
}
