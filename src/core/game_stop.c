/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: a game paused whole (game_stop.h). */
#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "game_stop.h"
#include "pp.h"

/* The state and the process group in a stat file of /proc, after the name's last ")". 0, or -1 when it is gone. */
static int stat_read(const char *path, char *state, int *group)
{
	char text[400];
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	ssize_t n = read(fd, text, sizeof text - 1);
	close(fd);
	text[n > 0 ? n : 0] = 0;
	const char *end = strrchr(text, ')');
	return end && sscanf(end + 1, " %c %*d %d", state, group) == 2 ? 0 : -1;
}

int pp_proc_group(int pid)
{
	char path[64], state;
	int group;
	snprintf(path, sizeof path, "/proc/%d/stat", pid);
	return stat_read(path, &state, &group) == 0 ? group : 0;
}

/* Every thread of the process stopped, or it has ended. */
static int threads_stopped(int pid)
{
	char dir[64], path[340], state;
	int all = 1, group;
	snprintf(dir, sizeof dir, "/proc/%d/task", pid);
	DIR *p = opendir(dir);
	struct dirent *e;
	while (p && all && (e = readdir(p))) {
		if (e->d_name[0] == '.') continue;
		snprintf(path, sizeof path, "%s/%s/stat", dir, e->d_name);
		if (stat_read(path, &state, &group) == 0) all = state == 'T' || state == 'Z' || state == 'X';
	}
	if (p) closedir(p);
	return all;
}

static int group_stopped(pid_t group)
{
	int all = 1;
	DIR *p = opendir("/proc");
	struct dirent *e;
	while (p && all && (e = readdir(p))) {
		int q = atoi(e->d_name);
		if (q > 0 && pp_proc_group(q) == group) all = threads_stopped(q);
	}
	if (p) closedir(p);
	return all;
}

int pp_game_stop(pid_t pid, int group, int max_ms)
{
	const uint64_t t0 = pp_now_ms();
	int child = 0;
	if (kill(group ? -pid : pid, SIGSTOP) < 0) return -1;
	for (;;) {
		if (!child) { /* the child's own stop: reported once each of its threads has stopped; an end is not taken here */
			siginfo_t si;
			memset(&si, 0, sizeof si);
			child = waitid(P_PID, (id_t)pid, &si, WSTOPPED | WNOHANG) == 0 && si.si_pid == pid;
		}
		if (child && (!group || group_stopped(pid))) return 0;
		if (pp_now_ms() - t0 >= (uint64_t)max_ms) break;
		struct timespec ts = { 0, 200000 };
		nanosleep(&ts, NULL); /* cut short by the stop's SIGCHLD */
	}
	kill(group ? -pid : pid, SIGCONT);
	return -1;
}
