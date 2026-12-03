/* PaperPlane menu: idle timers. GPL-2.0-only, see LICENSE. */
#include "idle.h"

void pp_idle_init(struct pp_idle *st, uint64_t now, int screen_off_s, int sleep_after_s)
{
	st->last_input_ms = now;
	st->sleep_due_ms = UINT64_MAX;
	st->screen_off = 0;
	pp_idle_configure(st, screen_off_s, sleep_after_s);
}

void pp_idle_configure(struct pp_idle *st, int screen_off_s, int sleep_after_s)
{
	st->screen_off_s = screen_off_s < 0 ? 0 : screen_off_s;
	st->sleep_after_s = sleep_after_s < 0 ? PP_IDLE_SLEEP_NEVER : sleep_after_s;
}

static uint64_t after(uint64_t from, int seconds)
{
	return from + (uint64_t)seconds * 1000u;
}

static void start_sleep_count(struct pp_idle *st, uint64_t now)
{
	st->sleep_due_ms = st->sleep_after_s < 0 ? UINT64_MAX : after(now, st->sleep_after_s);
}

enum pp_idle_action pp_idle_input(struct pp_idle *st, uint64_t now)
{
	st->last_input_ms = now;
	st->sleep_due_ms = UINT64_MAX;
	if (st->screen_off) {
		st->screen_off = 0;
		return IDLE_SCREEN_ON;
	}
	return IDLE_NOTHING;
}

void pp_idle_touch(struct pp_idle *st, uint64_t now)
{
	st->last_input_ms = now;
	if (st->screen_off && st->sleep_due_ms != UINT64_MAX) start_sleep_count(st, now);
}

void pp_idle_screen_off_now(struct pp_idle *st, uint64_t now)
{
	st->screen_off = 1;
	start_sleep_count(st, now);
}

void pp_idle_sleep_failed(struct pp_idle *st)
{
	st->screen_off = 1;
	st->sleep_due_ms = UINT64_MAX;
}

enum pp_idle_action pp_idle_tick(struct pp_idle *st, uint64_t now, int charging)
{
	if (!st->screen_off) {
		if (st->screen_off_s && now >= after(st->last_input_ms, st->screen_off_s)) {
			pp_idle_screen_off_now(st, now);
			return IDLE_SCREEN_OFF;
		}
		return IDLE_NOTHING;
	}
	if (st->sleep_due_ms != UINT64_MAX && !charging && now >= st->sleep_due_ms) {
		st->sleep_due_ms = UINT64_MAX; /* once: a wake is a key, which starts again */
		return IDLE_SLEEP;
	}
	return IDLE_NOTHING;
}

uint64_t pp_idle_next_ms(const struct pp_idle *st, uint64_t now, int charging)
{
	(void)now;
	if (!st->screen_off) return st->screen_off_s ? after(st->last_input_ms, st->screen_off_s) : UINT64_MAX;
	return charging ? UINT64_MAX : st->sleep_due_ms;
}
