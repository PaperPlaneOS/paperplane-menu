/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: PaperPlane's Wi-Fi sleep hook, on the device.
 * posix_spawn (vfork in musl), so a large menu process costs nothing to copy. The wait
 * polls; a ppwifi that outlives it is left running and reaped on a later call. */
#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "device_facts.h"
#include "pp.h"
#include "wifi_hook.h"

extern char **environ;
static pid_t g_left;
static pid_t g_suspend;
static uint64_t g_suspend_t0;

/* Returns the child's pid, 0 when there is no ppwifi to run, -1 when it could not be started. */
static pid_t spawn_ppwifi(const char *word)
{
	if (g_left > 0 && waitpid(g_left, NULL, WNOHANG) != 0) g_left = 0;
	if (!pp_cap.wifi) return 0; /* main.c never calls it then (device_facts.h PP_CAP_WIFI); kept here as well */
	if (access(pp_env("PP_PPWIFI_CONF", "/etc/ppwifi/device.conf"), F_OK) != 0) return 0;
	char path[300];
	snprintf(path, sizeof path, "%s/ppwifi", pp_env("PAPERPLANE_LIB", "/lib/paperplane"));
	posix_spawn_file_actions_t fa;
	posix_spawn_file_actions_init(&fa);
	for (int fd = 0; fd < 3; fd++) posix_spawn_file_actions_addopen(&fa, fd, "/dev/null", O_RDWR, 0);
	char *argv[] = { path, (char *)word, NULL };
	pid_t pid;
	int err = posix_spawn(&pid, path, &fa, NULL, argv, environ);
	posix_spawn_file_actions_destroy(&fa);
	if (err) {
		pp_log_event("wifi_hook", "word=%s spawn=%s", word, strerror(err));
		return -1;
	}
	return pid;
}

static int wait_ppwifi(const char *word, pid_t pid, uint64_t t0, int wait_ms)
{
	int status = 0;
	for (;;) {
		pid_t r = waitpid(pid, &status, WNOHANG);
		if (r == pid) break;
		if (r < 0 && errno != EINTR) { status = -1; break; }
		if (pp_now_ms() - t0 >= (uint64_t)wait_ms) {
			g_left = pid;
			pp_log_event("wifi_hook", "word=%s rc=timeout wait_ms=%d", word, wait_ms);
			return -1;
		}
		usleep(20000);
	}
	int rc = status >= 0 && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
	pp_log_event("wifi_hook", "word=%s rc=%d ms=%llu", word, rc, (unsigned long long)(pp_now_ms() - t0));
	return rc;
}

pid_t pp_wifi_suspend_start(void)
{
	g_suspend_t0 = pp_now_ms();
	g_suspend = spawn_ppwifi("suspend");
	return g_suspend > 0 ? g_suspend : 0;
}

int pp_wifi_suspend_wait(void)
{
	pid_t pid = g_suspend;
	g_suspend = 0;
	if (pid <= 0) return pid;
	return wait_ppwifi("suspend", pid, g_suspend_t0, PP_WIFI_SUSPEND_WAIT_MS);
}

void pp_wifi_resume(void)
{
	uint64_t t0 = pp_now_ms();
	pid_t pid = spawn_ppwifi("resume");
	if (pid > 0) wait_ppwifi("resume", pid, t0, 3000);
}
