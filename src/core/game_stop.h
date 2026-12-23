/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: a game paused whole (SIGSTOP), for Recent games over it (main.c quick_*). */
#ifndef PP_GAME_STOP_H
#define PP_GAME_STOP_H

#include <sys/types.h>

/* Stops the menu's child pid (group 1: every process of the process group pid) and waits until each of its threads has
 * stopped, at most max_ms. 0; or -1, the game then going on (SIGCONT). */
int pp_game_stop(pid_t pid, int group, int max_ms);
/* The process group of a process, 0 when it is gone. */
int pp_proc_group(int pid);

#endif
