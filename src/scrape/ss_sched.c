/* SPDX-License-Identifier: GPL-3.0-or-later */
/* pp-scrape: the pace of requests and the waits after refusals (ss_sched.h). */
#include "ss_sched.h"

uint64_t ss_pace_take(struct ss_pace *p, uint64_t *worker_next, int lookup, uint64_t now)
{
	uint64_t at = p->next_any;
	if (lookup && *worker_next > at) at = *worker_next;
	if (now < at) return at - now;
	p->next_any = now + (p->per_min > 0 ? (uint64_t)(60000 / p->per_min) : 0);
	if (lookup) *worker_next = now + (uint64_t)p->lookup_gap_ms;
	return 0;
}

/* Days since 1970-01-01 of a civil date (Howard Hinnant's days_from_civil). */
static long days_from_civil(long y, unsigned m, unsigned d)
{
	y -= m <= 2;
	long era = (y >= 0 ? y : y - 399) / 400;
	unsigned yoe = (unsigned)(y - era * 400);
	unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
	unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return era * 146097 + (long)doe - 719468;
}

/* The last Sunday of a month at 01:00 UTC, in seconds. */
static time_t last_sunday_0100(long y, unsigned m)
{
	static const unsigned mdays[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	long d = days_from_civil(y, m, mdays[m - 1]);
	long wd = (d + 4) % 7; /* 1970-01-01 was a Thursday; 0 is Sunday */
	if (wd < 0) wd += 7;
	return (time_t)((d - wd) * 86400L + 3600);
}

time_t ss_paris_next_0005(time_t t)
{
	struct tm u;
	gmtime_r(&t, &u);
	long y = u.tm_year + 1900;
	int summer = t >= last_sunday_0100(y, 3) && t < last_sunday_0100(y, 10);
	long off = summer ? 7200 : 3600;
	time_t local = t + off;
	long day = (long)(local / 86400);
	if (local < 0 && local % 86400) day--;
	time_t cand = (time_t)(day * 86400L + 300) - off;
	if (cand <= t) {
		/* tomorrow's, with tomorrow's offset */
		time_t next = (time_t)((day + 1) * 86400L + 300);
		time_t probe = next - off;
		struct tm v;
		gmtime_r(&probe, &v);
		long y2 = v.tm_year + 1900;
		int s2 = probe >= last_sunday_0100(y2, 3) && probe < last_sunday_0100(y2, 10);
		cand = next - (s2 ? 7200 : 3600);
	}
	return cand;
}

uint64_t ss_backoff(const uint64_t *steps, int nsteps, int n)
{
	if (n < 1) n = 1;
	return steps[n - 1 < nsteps ? n - 1 : nsteps - 1];
}
