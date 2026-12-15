/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: drawing split into parts run at once (bands.h). */
#include <pthread.h>
#include <stdatomic.h>
#include <unistd.h>

#include "bands.h"

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_go = PTHREAD_COND_INITIALIZER, g_done = PTHREAD_COND_INITIALIZER;
static void (*g_fn)(void *arg, int part);
static void *g_arg;
static int g_parts;
static atomic_int g_next;     /* the next part to take */
static unsigned g_gen;        /* one more for each run; a helper works once for each */
static int g_helpers = -1;    /* started (-1: not yet tried) */
static int g_back;            /* helpers done with this run */

static void take_parts(void (*fn)(void *, int), void *arg, int parts)
{
	for (int i; (i = atomic_fetch_add(&g_next, 1)) < parts;) fn(arg, i);
}

static void *helper(void *unused)
{
	(void)unused;
	unsigned seen = 0;
	pthread_mutex_lock(&g_lock);
	for (;;) {
		while (g_gen == seen) pthread_cond_wait(&g_go, &g_lock);
		seen = g_gen;
		void (*fn)(void *, int) = g_fn;
		void *arg = g_arg;
		const int parts = g_parts;
		pthread_mutex_unlock(&g_lock);
		take_parts(fn, arg, parts);
		pthread_mutex_lock(&g_lock);
		/* The caller waits for every helper of this run, so none can come late to the next one with this one's fn. */
		if (++g_back == g_helpers) pthread_cond_signal(&g_done);
	}
	return NULL;
}

static void start_helpers(void)
{
	long cores = sysconf(_SC_NPROCESSORS_ONLN);
	int want = cores > BANDS_MAX ? BANDS_MAX - 1 : cores > 1 ? (int)cores - 1 : 0;
	g_helpers = 0;
	for (int i = 0; i < want; i++) {
		pthread_t t;
		pthread_attr_t at;
		pthread_attr_init(&at);
		pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
		const int ok = pthread_create(&t, &at, helper, NULL) == 0;
		pthread_attr_destroy(&at);
		if (!ok) break;
		pthread_mutex_lock(&g_lock);
		g_helpers++; /* counted under the lock: a helper reads it when it is done with a run */
		pthread_mutex_unlock(&g_lock);
	}
}

void bands_run(void (*fn)(void *arg, int part), void *arg, int parts)
{
	if (g_helpers < 0) start_helpers();
	if (g_helpers == 0 || parts <= 1) {
		for (int i = 0; i < parts; i++) fn(arg, i);
		return;
	}
	pthread_mutex_lock(&g_lock);
	g_fn = fn;
	g_arg = arg;
	g_parts = parts;
	atomic_store(&g_next, 0);
	g_back = 0;
	g_gen++;
	pthread_cond_broadcast(&g_go);
	pthread_mutex_unlock(&g_lock);
	take_parts(fn, arg, parts);
	pthread_mutex_lock(&g_lock);
	while (g_back < g_helpers) pthread_cond_wait(&g_done, &g_lock);
	pthread_mutex_unlock(&g_lock);
}
