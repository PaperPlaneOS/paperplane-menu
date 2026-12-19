/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: idle timers. */
#include "idle.h"

void pp_idle_init(struct pp_idle *st, uint64_t now, int screen_off_s, int sleep_after_s, int saver_s)
{
	st->last_input_ms = now;
	st->sleep_due_ms = UINT64_MAX;
	st->screen_off = 0;
	st->saver = 0;
	pp_idle_configure(st, screen_off_s, sleep_after_s, saver_s);
}

void pp_idle_configure(struct pp_idle *st, int screen_off_s, int sleep_after_s, int saver_s)
{
	st->screen_off_s = screen_off_s < 0 ? 0 : screen_off_s;
	st->sleep_after_s = sleep_after_s < 0 ? 0 : sleep_after_s;
	st->saver_s = saver_s < 0 ? 0 : saver_s;
}

static uint64_t after(uint64_t from, int seconds)
{
	return from + (uint64_t)seconds * 1000u;
}

static void start_sleep_count(struct pp_idle *st, uint64_t now)
{
	st->sleep_due_ms = after(now, st->sleep_after_s);
}

enum pp_idle_action pp_idle_input(struct pp_idle *st, uint64_t now)
{
	st->last_input_ms = now;
	st->sleep_due_ms = UINT64_MAX;
	if (st->screen_off) {
		st->screen_off = 0;
		return IDLE_SCREEN_ON;
	}
	if (st->saver) {
		st->saver = 0;
		return IDLE_SAVER_OFF;
	}
	return IDLE_NOTHING;
}

void pp_idle_touch(struct pp_idle *st, uint64_t now)
{
	st->last_input_ms = now;
	if (st->saver) st->saver_since_ms = now;
	if (st->screen_off && st->sleep_due_ms != UINT64_MAX) start_sleep_count(st, now);
}

void pp_idle_sleep_restart(struct pp_idle *st, uint64_t now)
{
	if (st->screen_off && st->sleep_due_ms != UINT64_MAX) start_sleep_count(st, now);
}

void pp_idle_screen_off_now(struct pp_idle *st, uint64_t now)
{
	st->screen_off = 1;
	st->saver = 0;
	start_sleep_count(st, now);
}

void pp_idle_sleep_failed(struct pp_idle *st)
{
	st->screen_off = 1;
	st->saver = 0;
	st->sleep_due_ms = UINT64_MAX;
}

void pp_idle_saver_end(struct pp_idle *st) { st->saver = 0; }

/* While the screen is on: when the screensaver starts, or else when the screen goes off. */
static uint64_t screen_due(const struct pp_idle *st, int saver_ok)
{
	if (st->saver) return st->screen_off_s ? after(st->saver_since_ms, st->screen_off_s) : UINT64_MAX;
	if (st->saver_s && saver_ok) return after(st->last_input_ms, st->saver_s);
	return st->screen_off_s ? after(st->last_input_ms, st->screen_off_s) : UINT64_MAX;
}

enum pp_idle_action pp_idle_tick(struct pp_idle *st, uint64_t now, int held, int saver_ok)
{
	if (!st->screen_off) {
		if (now < screen_due(st, saver_ok)) return IDLE_NOTHING;
		if (!st->saver && st->saver_s && saver_ok) {
			st->saver = 1;
			st->saver_since_ms = now;
			return IDLE_SAVER_ON;
		}
		pp_idle_screen_off_now(st, now);
		return IDLE_SCREEN_OFF;
	}
	if (st->sleep_due_ms != UINT64_MAX && !held && now >= st->sleep_due_ms) {
		st->sleep_due_ms = UINT64_MAX; /* once: a wake is a key, which starts again */
		return IDLE_SLEEP;
	}
	return IDLE_NOTHING;
}

uint64_t pp_idle_next_ms(const struct pp_idle *st, uint64_t now, int held, int saver_ok)
{
	(void)now;
	if (!st->screen_off) return screen_due(st, saver_ok);
	return held ? UINT64_MAX : st->sleep_due_ms;
}
