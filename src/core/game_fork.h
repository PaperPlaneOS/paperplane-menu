/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: a game's fork that never loses a stop (main.c spawn_game, ports.c, psp_sa.c).
 *
 * Between fork and execve the child still has the menu's own handlers (main.c on_signal): a SIGTERM there, a stop
 * asked for at once (the HDMI recheck at a launch's hand-over), ran that handler in the child, and the game started
 * anyway. pp_fork_game blocks SIGTERM in the calling thread over the fork; in the child, pp_child_signals, just before
 * execve, puts SIGTERM and SIGCHLD back to their default and the mask back as it was, so a stop that came meanwhile
 * ends the child there, as one ends RetroArch before its own handler. */
#ifndef PP_GAME_FORK_H_
#define PP_GAME_FORK_H_

#include <pthread.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>

/* fork with SIGTERM blocked in this thread over it; *old: the mask before (for pp_child_signals). */
static inline pid_t pp_fork_game(sigset_t *old)
{
	sigset_t term;
	sigemptyset(&term);
	sigaddset(&term, SIGTERM);
	pthread_sigmask(SIG_BLOCK, &term, old);
	pid_t pid = fork();
	if (pid != 0) pthread_sigmask(SIG_SETMASK, old, NULL);
	return pid;
}

/* In the child, last before execve (async-signal-safe calls only): a stop pending since the fork ends it here. */
static inline void pp_child_signals(const sigset_t *old)
{
	struct sigaction dfl;
	memset(&dfl, 0, sizeof dfl);
	dfl.sa_handler = SIG_DFL;
	sigaction(SIGTERM, &dfl, NULL);
	sigaction(SIGCHLD, &dfl, NULL);
	sigprocmask(SIG_SETMASK, old, NULL);
}

#endif
