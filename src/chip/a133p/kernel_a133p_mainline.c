/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the A133P's own code (kernel_a133p_mainline.h): night mode's colours. The rest of what it does is the
 * H700's (kernel_h700_mainline.c). */
#include "kernel_a133p_mainline.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>

#include "chip.h"
#include "pp.h"

void pp_a133p_night_gains(int warmth, int gain[3])
{
	/* Light 1 - 0.045 w for green, 1 - 0.088 w for blue; the values sent are its 1/2.2nd power, in 1/256. */
	static const short green[] = { 256, 251, 245, 240, 234, 228, 222, 216, 209, 202, 195 };
	static const short blue[] = { 256, 246, 234, 223, 210, 197, 182, 166, 147, 125, 98 };
	if (warmth < 0) warmth = 0;
	if (warmth > 10) warmth = 10;
	gain[0] = 256;
	gain[1] = green[warmth];
	gain[2] = blue[warmth];
}

void pp_a133p_night_set(int warmth)
{
	int gain[3], rc = 0;
	char text[32];
	pp_a133p_night_gains(warmth, gain);
	const int n = snprintf(text, sizeof text, "%d %d %d\n", gain[0], gain[1], gain[2]);
#ifndef PP_HOST
	const int fd = open(PP_A133P_GAMMA_GAIN, O_WRONLY | O_CLOEXEC);
	if (fd < 0 || write(fd, text, (size_t)n) != n) rc = -errno;
	if (fd >= 0) close(fd);
#endif
	pp_log_event("night", "warmth=%d gains='%.*s' rc=%d", warmth, n - 1, text, rc);
}
