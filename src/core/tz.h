/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: time zones. Pure: no I/O, no environment.
 *
 * The RTC and the system clock hold UTC. Local time is UTC plus the
 * offset that a zone's rule gives at that moment. Each zone carries its rule as a POSIX TZ
 * string (the footer of its tzdata file), so the same string can go to RetroArch as TZ, and
 * no zone files are needed on the card. tz.c has the list and where it came from. */
#ifndef PP_TZ_H
#define PP_TZ_H

#include <stddef.h>

struct pp_zone {
	const char *id;    /* the IANA name, as settings.txt stores it */
	const char *label; /* what Settings shows after the offset: a few places in the zone */
	const char *posix; /* its rule, a POSIX TZ string */
	/* Before this UTC time the zone follows `before` instead: tzdata has a change there that
	 * the footer alone does not give (Cuba keeps daylight time from March 2026 to November
	 * 2027). 0: none. */
	long long until;
	const char *before;
};

extern const struct pp_zone pp_zones[];
extern const int pp_zone_count;

/* The index of a zone by its IANA name, or -1. */
int pp_zone_find(const char *id);
/* Etc/UTC, the default. */
int pp_zone_utc(void);

/* The POSIX TZ string in force at utc for a zone (UTC's for an index out of range). */
const char *pp_zone_rule(int zone, long long utc);
/* Seconds east of UTC that the rule gives at the UTC time utc. Returns 0 for a string it can
 * read, -1 for one it can't (the offset is then 0: UTC). */
int pp_tz_offset(const char *posix, long long utc, int *offset_s);
/* The offset at utc, then the label (English): "UTC+1 Paris, Berlin", "UTC+5:30 India, Sri Lanka", "UTC".
 * pp_zone_offset_text: the offset alone ("UTC+1", "UTC"). Settings shows the label translated (settings.c). */
void pp_zone_text(int zone, long long utc, char *out, size_t len);
void pp_zone_offset_text(int zone, long long utc, char *out, size_t len);
/* Seconds east of UTC for a zone index; an index out of range is UTC. */
int pp_zone_offset(int zone, long long utc);

#endif
