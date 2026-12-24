/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: scripted buttons for host tests. */
#ifndef PP_INPUT_FAKE_H
#define PP_INPUT_FAKE_H

#include "input.h"

int pp_fake_active(void);
/* Next event from the script. *snap set: draw and save a frame with this name instead. */
int pp_fake_next(struct pp_key_event *e, int *snap, char *name, size_t namelen);
/* "ingame BTN up|down" lines, consumed while a game runs. */
int pp_fake_ingame(enum pp_btn *b, int *pressed);
const char *pp_fake_ingame_snap(void); /* "ingame snap NAME": the name, once; else NULL */
int pp_fake_quit(void);
/* A loop's timers (the menu's, or with ingame the game's) never run past a script sleep's end: pp_fake_timers_now
 * gives the time they go by, and pp_fake_timers_ran says they ran at it; the line after the sleep comes only then.
 * So a hold of the sleep's length is a hold however late the loop comes round. */
uint64_t pp_fake_timers_now(uint64_t now, int ingame);
void pp_fake_timers_ran(uint64_t now);
/* A Power press and release in the queue, as the kernel leaves after a Power wake. */
void pp_fake_queue_power(void);
/* How many fake sleeps there have been (platform_host.c): the script's "waitsleep N". */
int pp_fake_sleeps(void);
/* The script's "waitbattery" (main.c): 1 once the status thread's first reading is in the menu. */
int pp_host_battery_taken(void);
/* The script's "idle S" (main.c, PP_FAKE_IDLE=1): the idle clock S seconds on. */
void pp_host_idle_advance(unsigned s);
/* What happens to the lid and the jack while a fake sleep lasts (platform_host.c's pp_sleep): with
 * lid 0 the lid opens, with 1 it closes (-1: neither), and its event waits in the queue, as the kernel
 * reports it during the resume; PP_FAKE_JACK_SLEEP (0 or 1) is the jack's state after the sleep,
 * found by the flush. */
void pp_fake_sleep_events(int lid);

#endif
