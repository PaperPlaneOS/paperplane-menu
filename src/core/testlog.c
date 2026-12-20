/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: a test boot, on every platform (testlog.h). */
#include <fcntl.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "pp.h"
#include "testlog.h"

int pp_testlog;
atomic_int pp_diag_flag;
int pp_ignore_power;
int pp_livelog;
char pp_boot_control[16];

int pp_cmdline_is_1(const char *line, const char *key)
{
	int on = 0;
	size_t k = strlen(key);
	const char *p = line;
	while (p && *p) {
		while (*p == ' ' || *p == '\t' || *p == '\n') p++;
		const char *w = p;
		while (*p && *p != ' ' && *p != '\t' && *p != '\n') p++;
		size_t n = (size_t)(p - w);
		if (n >= k && !strncmp(w, key, k)) on = n == k + 1 && w[k] == '1';
	}
	return on;
}

int pp_testlog_parse(const char *line) { return pp_cmdline_is_1(line, "pp_testlog="); }

int pp_cmdline_value(const char *line, const char *key, char *out, size_t len)
{
	int found = 0;
	size_t k = strlen(key);
	const char *p = line;
	out[0] = 0;
	while (p && *p) {
		while (*p == ' ' || *p == '\t' || *p == '\n') p++;
		const char *w = p;
		while (*p && *p != ' ' && *p != '\t' && *p != '\n') p++;
		size_t n = (size_t)(p - w);
		if (n >= k && !strncmp(w, key, k)) {
			size_t v = n - k < len - 1 ? n - k : len - 1;
			memcpy(out, w + k, v);
			out[v] = 0;
			found = 1;
		}
	}
	return found;
}

#ifndef PP_HOST
/* The other words of the same line: pp_ignore_power=1 (a test image's) and pp_bc= (a start after an update). */
static void other_words(const char *line)
{
	pp_ignore_power = pp_cmdline_is_1(line, "pp_ignore_power=");
	pp_livelog = pp_testlog && pp_cmdline_is_1(line, "pp_livelog=");
	pp_cmdline_value(line, "pp_bc=", pp_boot_control, sizeof pp_boot_control);
}
#endif

const char *pp_testlog_read(void)
{
#ifdef PP_HOST
	const char *v = getenv("pp_testlog"); /* platform_host.c's pp_cmdline_word: the environment */
	pp_testlog = v && !strcmp(v, "1");
	pp_log_test_room(pp_testlog);
	v = getenv("pp_ignore_power");
	pp_ignore_power = v && !strcmp(v, "1");
	v = getenv("pp_livelog");
	pp_livelog = pp_testlog && v && !strcmp(v, "1");
	v = getenv("pp_bc");
	snprintf(pp_boot_control, sizeof pp_boot_control, "%s", v ? v : "");
	return NULL;
#else
	static char line[4096];
	int fd = open("/proc/cmdline", O_RDONLY | O_CLOEXEC);
	ssize_t n = fd >= 0 ? read(fd, line, sizeof line - 1) : -1;
	if (fd >= 0) close(fd);
	line[n > 0 ? n : 0] = 0;
	pp_testlog = pp_testlog_parse(line);
	pp_log_test_room(pp_testlog);
	other_words(line);
	return line;
#endif
}

void pp_testlog_note(void)
{
	if (pp_testlog) pp_log_event("testlog", "on=1");
	if (pp_ignore_power) pp_log_event("ignore_power", "on=1");
	if (pp_livelog) pp_log_event("livelog", "on=1");
}

void pp_testlog_init(void)
{
	pp_testlog_read();
	pp_testlog_note();
}

extern char **environ;

void pp_livelog_start(void)
{
	static int started;
	if (!pp_livelog || started) return;
	started = 1;
	char path[300];
	snprintf(path, sizeof path, "%s/livelog.sh", pp_env("PAPERPLANE_LIB", "/lib/paperplane"));
	posix_spawn_file_actions_t fa;
	posix_spawn_file_actions_init(&fa);
	for (int fd = 0; fd < 3; fd++) posix_spawn_file_actions_addopen(&fa, fd, "/dev/null", O_RDWR, 0);
	char *argv[] = { path, NULL };
	pid_t pid;
	int err = posix_spawn(&pid, path, &fa, NULL, argv, environ);
	posix_spawn_file_actions_destroy(&fa);
	pp_log_event("livelog", "start rc=%d", err);
}
