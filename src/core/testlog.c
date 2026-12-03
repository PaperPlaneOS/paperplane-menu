/* PaperPlane menu: a test boot, on every platform (testlog.h). GPL-2.0-only, see LICENSE. */
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "pp.h"
#include "testlog.h"

int pp_testlog;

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

const char *pp_testlog_read(void)
{
#ifdef PP_HOST
	const char *v = getenv("pp_testlog"); /* platform_host.c's pp_cmdline_word: the environment */
	pp_testlog = v && !strcmp(v, "1");
	return NULL;
#else
	static char line[4096];
	int fd = open("/proc/cmdline", O_RDONLY | O_CLOEXEC);
	ssize_t n = fd >= 0 ? read(fd, line, sizeof line - 1) : -1;
	if (fd >= 0) close(fd);
	line[n > 0 ? n : 0] = 0;
	pp_testlog = pp_testlog_parse(line);
	return line;
#endif
}

void pp_testlog_note(void)
{
	if (pp_testlog) pp_log_event("testlog", "on=1");
}

void pp_testlog_init(void)
{
	pp_testlog_read();
	pp_testlog_note();
}
