/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the chip it runs on (chip.h). */
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "chip.h"

#ifndef PP_HOST_CHIP
#define PP_HOST_CHIP pp_chip_rk3326 /* the host build's chip without $PP_CHIP (Makefile PLATFORM) */
#endif

const struct pp_chip *pp_chip = &pp_chip_rk3326;
static char g_seen[96];

const char *pp_chip_seen(void) { return g_seen; }

#ifndef PP_HOST
/* The device tree's compatible is a list of NUL-terminated strings; the root's last names the SoC. */
static int has(const char *list, size_t n, const char *want)
{
	for (size_t i = 0; i < n; i += strlen(list + i) + 1)
		if (!strcmp(list + i, want)) return 1;
	return 0;
}
#endif

int pp_chip_find(void)
{
#ifdef PP_HOST
	const char *word = getenv("PP_CHIP");
	if (!word || !*word) pp_chip = &PP_HOST_CHIP;
	else if (!strcmp(word, "h700")) pp_chip = &pp_chip_h700;
	else if (!strcmp(word, "a133p")) pp_chip = &pp_chip_a133p;
	else pp_chip = &pp_chip_rk3326;
	strncpy(g_seen, pp_chip->compatible, sizeof g_seen - 1);
	return 1;
#else
	char buf[256];
	ssize_t n = -1;
	int fd = open("/proc/device-tree/compatible", O_RDONLY | O_CLOEXEC);
	if (fd >= 0) {
		n = read(fd, buf, sizeof buf - 1);
		close(fd);
	}
	if (n <= 0) {
		strncpy(g_seen, "-", sizeof g_seen - 1);
		return 0;
	}
	buf[n] = 0;
	int known = 1;
	if (has(buf, (size_t)n, pp_chip_h700.compatible)) pp_chip = &pp_chip_h700;
	else if (has(buf, (size_t)n, pp_chip_a133p.compatible)) pp_chip = &pp_chip_a133p;
	else if (has(buf, (size_t)n, pp_chip_rk3326.compatible)) pp_chip = &pp_chip_rk3326;
	else known = 0;
	for (ssize_t i = 0; i < n; i++) /* for the log: the strings joined by commas */
		if (!buf[i]) buf[i] = ',';
	if (n && buf[n - 1] == ',') buf[n - 1] = 0;
	strncpy(g_seen, buf, sizeof g_seen - 1);
	return known;
#endif
}

