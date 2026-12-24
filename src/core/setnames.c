/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the arcade sets (setnames.h). */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "pp.h"
#include "setnames.h"

static char *g_text;
static uint32_t *g_line; /* each line's start, and the end */
static size_t g_n;

static char *read_all(const char *path, size_t *len)
{
	struct stat st;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return NULL;
	char *t = fstat(fd, &st) == 0 && st.st_size > 0 && st.st_size < INT32_MAX ? malloc((size_t)st.st_size) : NULL;
	size_t at = 0;
	while (t && at < (size_t)st.st_size) {
		ssize_t r = read(fd, t + at, (size_t)st.st_size - at);
		if (r <= 0) {
			free(t);
			t = NULL;
			break;
		}
		at += (size_t)r;
	}
	close(fd);
	*len = at;
	return t;
}

int pp_set_names(void)
{
	static int tried;
	if (tried) return g_text != NULL;
	tried = 1;
	char path[600];
	size_t len, n = 0;
	snprintf(path, sizeof path, "%s/fbneo/names.txt", pp_env("PP_SYSTEM_FILES", "/frontend/paperplane/system"));
	char *t = read_all(path, &len);
	if (!t) return 0;
	for (size_t i = 0; i < len; i++) n += t[i] == '\n';
	uint32_t *line = malloc((n + 1) * sizeof *line);
	if (!line) {
		free(t);
		return 0;
	}
	line[0] = 0;
	n = 0;
	for (const char *p = t; (p = memchr(p, '\n', len - (size_t)(p - t)));) line[++n] = (uint32_t)(++p - t);
	g_text = t;
	g_line = line;
	g_n = n;
	return 1;
}

const char *pp_set_name(const char *set, size_t len, size_t *shown, uint32_t *place)
{
	size_t lo = 0, hi = g_n;
	while (lo < hi) {
		const size_t mid = (lo + hi) / 2, size = g_line[mid + 1] - g_line[mid];
		const char *l = g_text + g_line[mid];
		int r = memcmp(l, set, len < size ? len : size);
		if (!r && len < size && l[len] == '\t') {
			const char *end = l + size - 1;
			*place = 0;
			for (l += len + 1; l < end && *l != '\t'; l++) *place = *place * 10 + (uint32_t)(*l - '0');
			if (l == end) return NULL;
			*shown = (size_t)(end - ++l);
			return l;
		}
		if (r < 0) lo = mid + 1; /* a longer set that starts the same comes after */
		else hi = mid;
	}
	return NULL;
}
