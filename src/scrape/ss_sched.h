/* SPDX-License-Identifier: GPL-3.0-or-later */
/* pp-scrape: the pace of requests and the waits after ScreenScraper's refusals.
 *
 * Pace: every request to ScreenScraper keeps at least 60 s / maxrequestspermin after the one before it (all workers
 * together), and each worker's game lookups (jeuInfos, jeuRecherche) at least SS_LOOKUP_GAP_MS apart (Skyscraper's
 * agreed pace). The account's daily limit ends at midnight in Paris; the run waits until 00:05 there. */
#ifndef PP_SS_SCHED_H
#define PP_SS_SCHED_H

#include <stdint.h>
#include <time.h>

#define SS_LOOKUP_GAP_MS 1200

struct ss_pace {
	uint64_t next_any; /* no request before this (ms) */
	int per_min;       /* the account's maxrequestspermin; 0: unknown */
	int lookup_gap_ms; /* SS_LOOKUP_GAP_MS (tests may lower it) */
};

/* A request at now (ms) by a worker whose next lookup may start at *worker_next: 0 when it may go now (the pace taken:
 * next_any and, for a lookup, *worker_next moved on), else the ms to wait first. */
uint64_t ss_pace_take(struct ss_pace *p, uint64_t *worker_next, int lookup, uint64_t now);

/* The next 00:05 in Paris (CET, CEST from the last Sunday of March to the last Sunday of October, 01:00 UTC) after t. */
time_t ss_paris_next_0005(time_t t);

/* The wait after the n-th refusal in a row (n >= 1) from steps (ms, ascending), the last step repeated. */
uint64_t ss_backoff(const uint64_t *steps, int nsteps, int n);

#endif
