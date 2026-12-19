/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: what happens when nobody presses anything. Pure: the caller passes the
 * time and the charging state, and acts on the answer.
 *
 * In the menu only. While a game runs the menu does not see the game's buttons, so the
 * caller restarts the clock with pp_idle_input() when the game ends.
 *
 *   screen on  --(saver_s with no key, the screensaver able to start)--> IDLE_SAVER_ON: the caller shows the
 *              screensaver (screensaver.h). A key ends it: IDLE_SAVER_OFF, the caller acts on that key itself.
 *   screen on  --(screen_off_s with no key, or after the screensaver started)--> screen off: backlight off. Any
 *              key wakes it, and that key does nothing else. With saver_s 0, or while the screensaver cannot
 *              start (saver_ok 0), it counts from the last key as without one.
 *   screen off --(sleep_after_s, nothing holding it)--> IDLE_SLEEP: the caller suspends to RAM.
 *              While held (the charger, a scraper run) the sleep waits; the hold's end restarts its
 *              count. sleep_after_s 0 sleeps at once. A Power tap or the lid is the caller's: it
 *              sleeps at once.
 *
 * The third timer, power off after sleeping, is an RTC alarm the caller sets before each
 * suspend: nothing runs while asleep. */
#ifndef PP_IDLE_H
#define PP_IDLE_H

#include <stdint.h>

enum pp_idle_action { IDLE_NOTHING, IDLE_SCREEN_OFF, IDLE_SCREEN_ON, IDLE_SLEEP, IDLE_SAVER_ON, IDLE_SAVER_OFF };

struct pp_idle {
	uint64_t last_input_ms;
	uint64_t saver_since_ms; /* while the screensaver shows: when it started */
	uint64_t sleep_due_ms; /* while the screen is off. UINT64_MAX: no sleep pending */
	int screen_off;        /* the backlight is off now */
	int saver;             /* the screensaver shows now (never with the screen off) */
	int screen_off_s;      /* 0: never */
	int sleep_after_s;     /* 0: at once */
	int saver_s;           /* 0: no screensaver */
};

void pp_idle_init(struct pp_idle *st, uint64_t now, int screen_off_s, int sleep_after_s, int saver_s);
void pp_idle_configure(struct pp_idle *st, int screen_off_s, int sleep_after_s, int saver_s);
/* A key. Returns IDLE_SCREEN_ON if the screen was off: the caller turns it on and swallows
 * the key. IDLE_SAVER_OFF if the screensaver showed: it has ended, and the key is the caller's to act on
 * (screensaver.h). Otherwise IDLE_NOTHING, and the key acts as usual. A wake from sleep is one too. */
enum pp_idle_action pp_idle_input(struct pp_idle *st, uint64_t now);
/* Call when the time from pp_idle_next_ms() is reached, or at any time. After
 * IDLE_SCREEN_OFF call it again: with sleep_after_s 0 it then says IDLE_SLEEP. held: the sleep waits (the charger, a
 * scraper run). saver_ok: the screensaver can start now (clips on the card, a screen it may cover); 0 counts the
 * screen-off time from the last key. */
enum pp_idle_action pp_idle_tick(struct pp_idle *st, uint64_t now, int held, int saver_ok);
/* The screensaver could not go on (no clip it can play): it ends as if it had not started, without a key. */
void pp_idle_saver_end(struct pp_idle *st);
/* The screen goes off now, not by the timer (a Power tap or the lid that cannot sleep, because of the
 * charger). The sleep count starts as if the timer had done it. */
void pp_idle_screen_off_now(struct pp_idle *st, uint64_t now);
/* The kernel refused to sleep: stay with the screen off, and don't try again until a key. */
void pp_idle_sleep_failed(struct pp_idle *st);
/* Plugging or unplugging the charger: restarts the clock without waking the screen or ending the screensaver, so
 * that pulling the charger from an idle device does not make it sleep at once. */
void pp_idle_touch(struct pp_idle *st, uint64_t now);
/* A hold has ended: a sleep count under way starts again now rather than sleeping at once. */
void pp_idle_sleep_restart(struct pp_idle *st, uint64_t now);
/* When the next tick is due, with pp_idle_tick's held and saver_ok. UINT64_MAX if never. While held, sleep is never
 * due. */
uint64_t pp_idle_next_ms(const struct pp_idle *st, uint64_t now, int held, int saver_ok);

#endif
