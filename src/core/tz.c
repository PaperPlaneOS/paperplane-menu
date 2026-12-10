/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: time zones (tz.h). */
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "lang.h" /* N_ only: the labels are translated where shown */
#include "tz.h"

/* West to east by standard offset. Each rule is the POSIX TZ footer of the zone's file in
 * tzdata 2026f (the last line of a TZif version 2+ file), copied as it is. The footer applies
 * after the file's last listed change; where that change is still to come (only Havana, from
 * 7 November 2026 on), the time before it is in `before` and `until`. Zones whose rules
 * are the same have one entry, named after a few places that use it. Labels (English, translated where shown) are
 * ASCII, at most 18 characters, so "UTC+5:30 " and the label fit the Settings row; ui.c settings_check checks every
 * language's. */
#define Z(id, label, posix) { id, label, posix, 0, NULL }
const struct pp_zone pp_zones[] = {
	Z("Pacific/Pago_Pago", N_("Pago Pago"), "SST11"),
	Z("Pacific/Honolulu", N_("Honolulu"), "HST10"),
	Z("Pacific/Marquesas", N_("Marquesas"), "<-0930>9:30"),
	Z("America/Anchorage", N_("Anchorage"), "AKST9AKDT,M3.2.0,M11.1.0"),
	Z("America/Los_Angeles", N_("Los Angeles"), "PST8PDT,M3.2.0,M11.1.0"),
	Z("America/Denver", N_("Denver, Edmonton"), "MST7MDT,M3.2.0,M11.1.0"),
	Z("America/Phoenix", N_("Phoenix"), "MST7"),
	Z("America/Chicago", N_("Chicago, Winnipeg"), "CST6CDT,M3.2.0,M11.1.0"),
	Z("America/Mexico_City", N_("Mexico City"), "CST6"),
	Z("America/New_York", N_("New York, Toronto"), "EST5EDT,M3.2.0,M11.1.0"),
	/* tzdata 2026f: daylight time from 8 March 2026 to 7 November 2027, 05:00 UTC. */
	{ "America/Havana", N_("Havana"), "CST5CDT,M3.2.0/0,M11.1.0/1", 1825563600LL, "<-04>4" },
	Z("America/Bogota", N_("Bogota, Lima"), "<-05>5"),
	Z("America/Halifax", N_("Halifax"), "AST4ADT,M3.2.0,M11.1.0"),
	Z("America/Caracas", N_("Caracas, La Paz"), "<-04>4"),
	Z("America/Santiago", N_("Santiago"), "<-04>4<-03>,M9.1.6/24,M4.1.6/24"),
	Z("America/St_Johns", N_("St. John's"), "NST3:30NDT,M3.2.0,M11.1.0"),
	Z("America/Sao_Paulo", N_("Sao Paulo"), "<-03>3"),
	Z("America/Argentina/Buenos_Aires", N_("Buenos Aires"), "<-03>3"),
	Z("America/Nuuk", N_("Nuuk"), "<-02>2<-01>,M3.5.0/-1,M10.5.0/0"),
	Z("America/Noronha", N_("Noronha"), "<-02>2"),
	Z("Atlantic/Azores", N_("Azores"), "<-01>1<+00>,M3.5.0/0,M10.5.0/1"),
	Z("Atlantic/Cape_Verde", N_("Cape Verde"), "<-01>1"),
	Z("Etc/UTC", "", "UTC0"),
	Z("Europe/London", N_("London, Dublin"), "GMT0BST,M3.5.0/1,M10.5.0"),
	Z("Europe/Lisbon", N_("Lisbon, Canaries"), "WET0WEST,M3.5.0/1,M10.5.0"),
	Z("Africa/Abidjan", N_("Accra, Reykjavik"), "GMT0"),
	Z("Africa/Casablanca", N_("Casablanca"), "<+00>0"),
	Z("Europe/Paris", N_("Paris, Berlin"), "CET-1CEST,M3.5.0,M10.5.0/3"),
	Z("Africa/Lagos", N_("Lagos, Algiers"), "WAT-1"),
	Z("Europe/Athens", N_("Athens, Helsinki"), "EET-2EEST,M3.5.0/3,M10.5.0/4"),
	Z("Africa/Cairo", N_("Cairo"), "EET-2EEST,M4.5.5/0,M10.5.4/24"),
	Z("Africa/Johannesburg", N_("Johannesburg"), "SAST-2"),
	Z("Asia/Jerusalem", N_("Jerusalem"), "IST-2IDT,M3.4.4/26,M10.5.0"),
	Z("Asia/Beirut", N_("Beirut"), "EET-2EEST,M3.5.0/0,M10.5.0/0"),
	Z("Europe/Moscow", N_("Moscow, Minsk"), "MSK-3"),
	Z("Europe/Istanbul", N_("Istanbul"), "<+03>-3"),
	Z("Asia/Riyadh", N_("Riyadh, Baghdad"), "<+03>-3"),
	Z("Africa/Nairobi", N_("Nairobi"), "EAT-3"),
	Z("Asia/Tehran", N_("Tehran"), "<+0330>-3:30"),
	Z("Asia/Dubai", N_("Dubai, Baku"), "<+04>-4"),
	Z("Asia/Kabul", N_("Kabul"), "<+0430>-4:30"),
	Z("Asia/Karachi", N_("Karachi"), "PKT-5"),
	Z("Asia/Tashkent", N_("Tashkent, Almaty"), "<+05>-5"),
	Z("Asia/Kolkata", N_("India, Sri Lanka"), "IST-5:30"),
	Z("Asia/Kathmandu", N_("Kathmandu"), "<+0545>-5:45"),
	Z("Asia/Dhaka", N_("Dhaka"), "<+06>-6"),
	Z("Asia/Yangon", N_("Yangon"), "<+0630>-6:30"),
	Z("Asia/Bangkok", N_("Bangkok, Jakarta"), "<+07>-7"),
	Z("Asia/Shanghai", N_("Beijing, Hong Kong"), "CST-8"),
	Z("Asia/Singapore", N_("Singapore, Manila"), "<+08>-8"),
	Z("Australia/Perth", N_("Perth"), "AWST-8"),
	Z("Asia/Tokyo", N_("Tokyo, Seoul"), "JST-9"),
	Z("Australia/Darwin", N_("Darwin"), "ACST-9:30"),
	Z("Australia/Adelaide", N_("Adelaide"), "ACST-9:30ACDT,M10.1.0,M4.1.0/3"),
	Z("Australia/Brisbane", N_("Brisbane, Guam"), "AEST-10"),
	Z("Australia/Sydney", N_("Sydney, Melbourne"), "AEST-10AEDT,M10.1.0,M4.1.0/3"),
	Z("Australia/Lord_Howe", N_("Lord Howe"), "<+1030>-10:30<+11>-11,M10.1.0,M4.1.0"),
	Z("Pacific/Noumea", N_("Noumea, Solomons"), "<+11>-11"),
	Z("Pacific/Auckland", N_("Auckland"), "NZST-12NZDT,M9.5.0,M4.1.0/3"),
	Z("Pacific/Fiji", N_("Fiji"), "<+12>-12"),
	Z("Pacific/Chatham", N_("Chatham"), "<+1245>-12:45<+1345>,M9.5.0/2:45,M4.1.0/3:45"),
	Z("Pacific/Tongatapu", N_("Tonga, Samoa"), "<+13>-13"),
	Z("Pacific/Kiritimati", N_("Kiritimati"), "<+14>-14"),
};
#undef Z
const int pp_zone_count = (int)(sizeof pp_zones / sizeof pp_zones[0]);

int pp_zone_find(const char *id)
{
	for (int i = 0; i < pp_zone_count; i++) {
		if (!strcmp(pp_zones[i].id, id)) return i;
	}
	return -1;
}

int pp_zone_utc(void)
{
	static int utc = -1;
	if (utc < 0) utc = pp_zone_find("Etc/UTC");
	return utc;
}

/* ---- POSIX TZ strings: std offset [dst [offset] [,rule,rule]] ---- */

struct rule {
	char kind;   /* 'M' month.week.day, 'J' day 1-365 without Feb 29, 'D' day 0-365 */
	int m, w, d; /* M: month 1-12, week 1-5 (5 the last), day 0 Sunday-6; J and D: the day in d */
	int time;    /* seconds after local midnight, may be negative or past 24 h */
};

struct tzrule {
	int std, dst;  /* seconds east of UTC */
	int has_dst;
	struct rule start, end;
};

static const char *name(const char *p)
{
	if (*p == '<') {
		const char *e = strchr(p, '>');
		return e && e - p >= 2 ? e + 1 : NULL;
	}
	const char *s = p;
	while ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z')) p++;
	return p - s >= 3 ? p : NULL;
}

static const char *num(const char *p, int *v, int max)
{
	if (*p < '0' || *p > '9') return NULL;
	int n = 0;
	while (*p >= '0' && *p <= '9') {
		n = n * 10 + (*p++ - '0');
		if (n > max) return NULL;
	}
	*v = n;
	return p;
}

/* [+-]hh[:mm[:ss]], hours up to 167 (POSIX's extension for rule times). */
static const char *hms(const char *p, int *secs)
{
	int sign = 1, h = 0, m = 0, s = 0;
	if (*p == '+' || *p == '-') sign = *p++ == '-' ? -1 : 1;
	if (!(p = num(p, &h, 167))) return NULL;
	if (*p == ':') {
		if (!(p = num(p + 1, &m, 59))) return NULL;
		if (*p == ':' && !(p = num(p + 1, &s, 59))) return NULL;
	}
	*secs = sign * (h * 3600 + m * 60 + s);
	return p;
}

static const char *rule(const char *p, struct rule *r)
{
	r->time = 7200;
	if (*p == 'M') {
		r->kind = 'M';
		if (!(p = num(p + 1, &r->m, 12)) || r->m < 1 || *p != '.') return NULL;
		if (!(p = num(p + 1, &r->w, 5)) || r->w < 1 || *p != '.') return NULL;
		if (!(p = num(p + 1, &r->d, 6))) return NULL;
	} else if (*p == 'J') {
		r->kind = 'J';
		if (!(p = num(p + 1, &r->d, 365)) || r->d < 1) return NULL;
	} else {
		r->kind = 'D';
		if (!(p = num(p, &r->d, 365))) return NULL;
	}
	if (*p == '/' && !(p = hms(p + 1, &r->time))) return NULL;
	return p;
}

static int parse(const char *p, struct tzrule *z)
{
	int off;
	memset(z, 0, sizeof *z);
	if (!p || !(p = name(p)) || !(p = hms(p, &off))) return -1;
	z->std = -off; /* POSIX gives the time to add to local time to get UTC */
	if (!*p) return 0;
	if (!(p = name(p))) return -1;
	z->has_dst = 1;
	z->dst = z->std + 3600;
	if (*p && *p != ',') {
		if (!(p = hms(p, &off))) return -1;
		z->dst = -off;
	}
	if (!*p) { /* no rule: the US one, as glibc and musl take it */
		z->start = (struct rule){ 'M', 3, 2, 0, 7200 };
		z->end = (struct rule){ 'M', 11, 1, 0, 7200 };
		return 0;
	}
	if (*p != ',' || !(p = rule(p + 1, &z->start)) || *p != ',' || !(p = rule(p + 1, &z->end)) || *p) return -1;
	return 0;
}

static int leap(long long y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }

/* Days from 1970-01-01 to y-m-d (proleptic Gregorian). */
static long long days_from_civil(long long y, int m, int d)
{
	y -= m <= 2;
	long long era = (y >= 0 ? y : y - 399) / 400;
	long long yoe = y - era * 400;
	long long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
	long long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return era * 146097 + doe - 719468;
}

static long long year_of(long long days)
{
	long long z = days + 719468;
	long long era = (z >= 0 ? z : z - 146096) / 146097;
	long long doe = z - era * 146097;
	long long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	long long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	long long mp = (5 * doy + 2) / 153;
	int m = (int)(mp < 10 ? mp + 3 : mp - 9);
	return yoe + era * 400 + (m <= 2);
}

/* The rule's day in year y, as days since 1970-01-01. */
static long long rule_day(const struct rule *r, long long y)
{
	static const int mdays[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	long long jan1 = days_from_civil(y, 1, 1);
	if (r->kind == 'J') return jan1 + r->d - 1 + (leap(y) && r->d >= 60);
	if (r->kind == 'D') return jan1 + r->d;
	long long first = days_from_civil(y, r->m, 1);
	int wday = (int)(((first + 4) % 7 + 7) % 7); /* 1970-01-01 was a Thursday */
	int day = 1 + (r->d - wday + 7) % 7 + (r->w - 1) * 7;
	int len = mdays[r->m - 1] + (r->m == 2 && leap(y));
	while (day > len) day -= 7;
	return first + day - 1;
}

int pp_tz_offset(const char *posix, long long utc, int *offset_s)
{
	struct tzrule z;
	*offset_s = 0;
	if (parse(posix, &z) < 0) return -1;
	*offset_s = z.std;
	if (!z.has_dst) return 0;
	long long local = utc + z.std;
	long long days = local >= 0 ? local / 86400 : -((-local + 86399) / 86400);
	long long y = year_of(days);
	/* The start is in standard time, the end in daylight time (POSIX). */
	long long start = rule_day(&z.start, y) * 86400 + z.start.time - z.std;
	long long end = rule_day(&z.end, y) * 86400 + z.end.time - z.dst;
	int in_dst = start < end ? (utc >= start && utc < end) : !(utc >= end && utc < start);
	if (in_dst) *offset_s = z.dst;
	return 0;
}

const char *pp_zone_rule(int zone, long long utc)
{
	if (zone < 0 || zone >= pp_zone_count) zone = pp_zone_utc();
	const struct pp_zone *z = &pp_zones[zone];
	return z->before && utc < z->until ? z->before : z->posix;
}

int pp_zone_offset(int zone, long long utc)
{
	int off = 0;
	pp_tz_offset(pp_zone_rule(zone, utc), utc, &off);
	return off;
}

void pp_zone_offset_text(int zone, long long utc, char *out, size_t len)
{
	if (zone < 0 || zone >= pp_zone_count) zone = pp_zone_utc();
	int off = pp_zone_offset(zone, utc);
	int a = off < 0 ? -off : off;
	if (a % 3600) snprintf(out, len, "UTC%c%d:%02d", off < 0 ? '-' : '+', a / 3600, a % 3600 / 60);
	else if (a) snprintf(out, len, "UTC%c%d", off < 0 ? '-' : '+', a / 3600);
	else snprintf(out, len, "UTC");
}

void pp_zone_text(int zone, long long utc, char *out, size_t len)
{
	if (zone < 0 || zone >= pp_zone_count) zone = pp_zone_utc();
	char o[16];
	pp_zone_offset_text(zone, utc, o, sizeof o);
	if (pp_zones[zone].label[0]) snprintf(out, len, "%s %s", o, pp_zones[zone].label);
	else snprintf(out, len, "%s", o);
}
