/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: timed waits that a step of the wall clock can't stretch.
 *
 * PaperPlane's time sync steps CLOCK_REALTIME, by hours if the RTC was wrong.
 * pthread_cond_timedwait times out on the condition's clock, CLOCK_REALTIME unless set, so a
 * step back would stall a wait for as long as the step. On Linux the conditions here wait on
 * CLOCK_MONOTONIC instead. macOS (the host tests) has no pthread_condattr_setclock: there they
 * stay on the wall clock, which nothing steps during a test. */
#ifndef PP_CONDCLOCK_H
#define PP_CONDCLOCK_H

#include <pthread.h>
#include <time.h>

#if defined(__linux__)
#define PP_COND_CLOCK CLOCK_MONOTONIC
#else
#define PP_COND_CLOCK CLOCK_REALTIME
#endif

/* Before any thread waits on c. */
static inline void pp_cond_init_clock(pthread_cond_t *c)
{
#if defined(__linux__)
	pthread_condattr_t a;
	pthread_condattr_init(&a);
	pthread_condattr_setclock(&a, CLOCK_MONOTONIC);
	pthread_cond_init(c, &a);
	pthread_condattr_destroy(&a);
#else
	(void)c;
#endif
}

/* now + ms on the conditions' clock. */
static inline void pp_cond_deadline(struct timespec *ts, int ms)
{
	clock_gettime(PP_COND_CLOCK, ts);
	ts->tv_sec += ms / 1000;
	ts->tv_nsec += (long)(ms % 1000) * 1000000L;
	if (ts->tv_nsec >= 1000000000L) { ts->tv_sec++; ts->tv_nsec -= 1000000000L; }
}

#endif
