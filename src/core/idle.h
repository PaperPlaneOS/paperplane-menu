/* PaperPlane menu: what happens when nobody presses anything. Pure: the caller passes the
 * time and the charging state, and acts on the answer. GPL-2.0-only, see LICENSE.
 *
 * In the menu only. While a game runs the menu does not see the game's buttons, so the
 * caller restarts the clock with pp_idle_input() when the game ends.
 *
 *   screen on  --(screen_off_s with no key)--> screen off: backlight off. Any key wakes it,
 *                                              and that key does nothing else.
 *   screen off --(sleep_after_s, not charging)--> IDLE_SLEEP: the caller suspends to RAM.
 *              While charging the sleep waits; unplugging restarts its
 *              count. sleep_after_s 0 sleeps at once, PP_IDLE_SLEEP_NEVER never.
 *
 * The third timer, power off after sleeping, is an RTC alarm the caller sets before each
 * suspend: nothing runs while asleep. */
#ifndef PP_IDLE_H
#define PP_IDLE_H

#include <stdint.h>

#define PP_IDLE_SLEEP_NEVER (-1)

enum pp_idle_action { IDLE_NOTHING, IDLE_SCREEN_OFF, IDLE_SCREEN_ON, IDLE_SLEEP };

struct pp_idle {
	uint64_t last_input_ms;
	uint64_t sleep_due_ms; /* while the screen is off. UINT64_MAX: no sleep pending */
	int screen_off;        /* the backlight is off now */
	int screen_off_s;      /* 0: never */
	int sleep_after_s;     /* PP_IDLE_SLEEP_NEVER: never; 0: at once */
};

void pp_idle_init(struct pp_idle *st, uint64_t now, int screen_off_s, int sleep_after_s);
void pp_idle_configure(struct pp_idle *st, int screen_off_s, int sleep_after_s);
/* A key. Returns IDLE_SCREEN_ON if the screen was off: the caller turns it on and swallows
 * the key. Otherwise IDLE_NOTHING, and the key acts as usual. A wake from sleep is one too. */
enum pp_idle_action pp_idle_input(struct pp_idle *st, uint64_t now);
/* Call when the time from pp_idle_next_ms() is reached, or at any time. After
 * IDLE_SCREEN_OFF call it again: with sleep_after_s 0 it then says IDLE_SLEEP. */
enum pp_idle_action pp_idle_tick(struct pp_idle *st, uint64_t now, int charging);
/* The screen goes off now, not by the timer (a Power tap that cannot sleep, because of the
 * charger or "never"). The sleep count starts as if the timer had done it. */
void pp_idle_screen_off_now(struct pp_idle *st, uint64_t now);
/* The kernel refused to sleep: stay with the screen off, and don't try again until a key. */
void pp_idle_sleep_failed(struct pp_idle *st);
/* Plugging or unplugging the charger: restarts the clock without waking the screen, so that
 * pulling the charger from an idle device does not make it sleep at once. */
void pp_idle_touch(struct pp_idle *st, uint64_t now);
/* When the next tick is due. UINT64_MAX if never. While charging, sleep is never due. */
uint64_t pp_idle_next_ms(const struct pp_idle *st, uint64_t now, int charging);

#endif
