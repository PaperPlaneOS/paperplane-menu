/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the start of a program beside the menu (helper.h). */
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>

#include "helper.h"

extern char **environ;

pid_t pp_helper_spawn(char *const argv[], int in, int fd3)
{
	posix_spawn_file_actions_t fa;
	posix_spawnattr_t at;
	posix_spawn_file_actions_init(&fa);
	if (in >= 0) posix_spawn_file_actions_adddup2(&fa, in, 0);
	else posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
	posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0);
	posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
	if (fd3 >= 0) posix_spawn_file_actions_adddup2(&fa, fd3, 3);
	posix_spawnattr_init(&at);
	sigset_t none, dflt;
	sigemptyset(&none);
	sigemptyset(&dflt);
	sigaddset(&dflt, SIGPIPE);
	sigaddset(&dflt, SIGTERM);
	sigaddset(&dflt, SIGCHLD);
	sigaddset(&dflt, SIGUSR1);
	posix_spawnattr_setsigmask(&at, &none);
	posix_spawnattr_setsigdefault(&at, &dflt);
	posix_spawnattr_setflags(&at, (short)(POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF));
	pid_t pid;
	int err = posix_spawn(&pid, argv[0], &fa, &at, argv, environ);
	posix_spawnattr_destroy(&at);
	posix_spawn_file_actions_destroy(&fa);
	return err ? -1 : pid;
}
