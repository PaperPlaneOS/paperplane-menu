/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: tz. */
#include "settings.h"
#include "tz.h"
#include "unit.h"

/* Time zones (src/core/tz.c). tests/test_tz.py checks every zone against tzdata. */
void test_tz(void)
{
	char v[64];
	int off = 1;
	CHECK_STR(pp_zones[pp_zone_utc()].id, "Etc/UTC");
	CHECK_EQ(pp_zone_find("Europe/Paris") >= 0, 1);
	CHECK_EQ(pp_zone_find("Europe/Nowhere"), -1);
	/* 2026-07-01 and 2026-12-01, 12:00 UTC. */
	long long jul = 1782907200LL, dec = 1796126400LL;
	int lon = pp_zone_find("Europe/London"), syd = pp_zone_find("Australia/Sydney"), kol = pp_zone_find("Asia/Kolkata");
	CHECK_EQ(pp_zone_offset(lon, jul), 3600); CHECK_EQ(pp_zone_offset(lon, dec), 0);
	CHECK_EQ(pp_zone_offset(syd, jul), 36000); CHECK_EQ(pp_zone_offset(syd, dec), 39600);
	pp_zone_text(lon, jul, v, sizeof v); CHECK_STR(v, "UTC+1 London, Dublin");
	pp_zone_text(lon, dec, v, sizeof v); CHECK_STR(v, "UTC London, Dublin");
	pp_zone_text(kol, dec, v, sizeof v); CHECK_STR(v, "UTC+5:30 India, Sri Lanka");
	pp_zone_text(pp_zone_find("America/St_Johns"), dec, v, sizeof v); CHECK_STR(v, "UTC-3:30 St. John's");
	pp_zone_text(pp_zone_utc(), dec, v, sizeof v); CHECK_STR(v, "UTC");
	pp_zone_text(-5, dec, v, sizeof v); CHECK_STR(v, "UTC");
	/* London's change: 2026-03-29 01:00 UTC. */
	CHECK_EQ(pp_zone_offset(lon, 1774746000LL - 1), 0); CHECK_EQ(pp_zone_offset(lon, 1774746000LL), 3600);
	/* Havana keeps daylight time until 2027-11-07 05:00 UTC, then the footer's rule. */
	int hav = pp_zone_find("America/Havana");
	CHECK_EQ(pp_zone_offset(hav, dec), -14400);
	CHECK_STR(pp_zone_rule(hav, dec), "<-04>4");
	CHECK_EQ(pp_zone_offset(hav, 1825563600LL - 1), -14400);
	CHECK_EQ(pp_zone_offset(hav, 1825563600LL), -18000);
	CHECK_STR(pp_zone_rule(hav, 1825563600LL), "CST5CDT,M3.2.0/0,M11.1.0/1");
	CHECK_EQ(pp_tz_offset("nonsense", 0, &off), -1); CHECK_EQ(off, 0);
	/* Settings: time_zone by name; unknown names leave it. */
	struct pp_settings s;
	pp_settings_defaults(&s);
	CHECK_EQ(s.time_zone, pp_zone_utc());
	parse(&s, "time_zone=Asia/Tokyo \r\n");
	CHECK_STR(pp_zones[s.time_zone].id, "Asia/Tokyo");
	parse(&s, "time_zone=Mars/Olympus\ntime_zone=\n");
	CHECK_STR(pp_zones[s.time_zone].id, "Asia/Tokyo");
	pp_settings_defaults(&s);
	parse(&s, "time_zone=Europe/Athens\n");
	CHECK_STR(pp_zones[s.time_zone].id, "Europe/Athens");
	char buf[512];
	pp_settings_format(&s, buf, sizeof buf);
	CHECK(strstr(buf, "\ntime_zone=Europe/Athens\n"));
	CHECK_STR(pp_setting_label(SET_TIME_ZONE), "Time zone");
	s.time_zone = kol;
	pp_setting_value(&s, SET_TIME_ZONE, v, sizeof v); CHECK_STR(v, "UTC+5:30 India, Sri Lanka");
	/* The libc of this build reads the same strings the same way (RetroArch gets them as TZ):
	 * every zone, every 6 hours of 2026-11-07 to 2030. Linux only (musl in the Linux runner;
	 * tests/test_tz.py does glibc): macOS's libc takes a negative rule time (Nuuk's /-1) for a
	 * bad string and gives UTC, which glibc and musl don't. */
	int bad = 0;
#ifdef __linux__
	for (int z = 0; z < pp_zone_count && bad < 5; z++) {
		for (long long t = 1794009600LL; t < 1893456000LL; t += 6 * 3600) {
			setenv("TZ", pp_zone_rule(z, t), 1);
			tzset();
			time_t tt = (time_t)t;
			struct tm tm;
			localtime_r(&tt, &tm);
			if (tm.tm_gmtoff != pp_zone_offset(z, t)) {
				fprintf(stderr, "tz %s at %lld: libc %ld, pp_zone_offset %d\n", pp_zones[z].id, t, (long)tm.tm_gmtoff,
				        pp_zone_offset(z, t));
				bad++;
				break;
			}
		}
	}
	unsetenv("TZ");
	tzset();
#endif
	CHECK_EQ(bad, 0);
}
