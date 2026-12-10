/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: RetroArch's settings files. */
#include <stdio.h>
#include <string.h>

#include "ra_config.h"

int pp_ra_append_chain(char *out, size_t len, int saved, const char *saved_cfg, const char *protected_cfg,
                       const char *runtime_cfg, const char *user_append)
{
	int n;
	if (!len) return -1;
	if (saved)
		n = snprintf(out, len, "%s|%s|%s%s%s", saved_cfg, protected_cfg, runtime_cfg ? runtime_cfg : "",
		             runtime_cfg ? "|" : "", user_append);
	else
		n = snprintf(out, len, "%s%s%s", runtime_cfg ? runtime_cfg : "", runtime_cfg ? "|" : "", user_append);
	if (n < 0 || (size_t)n >= len) { out[0] = 0; return -1; }
	return n;
}

int pp_ra_saved_line(const char *line, const char *path)
{
	static const char tag[] = "PP_CONFIG_SAVED ";
	if (strncmp(line, tag, sizeof tag - 1)) return 0;
	line += sizeof tag - 1;
	size_t n = strlen(path);
	if (strncmp(line, path, n)) return 0;
	line += n;
	return *line == 0 || *line == '\n' || *line == '\r';
}
