/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane theme converter, the command (themec.h):
 *
 *   ppthemec [--size WxH]... [--strings FILE] [--cjk FONT --cjk-cps FILE] [--strict] [--report FILE]
 *            [--errors FILE] [--stamp] [--copy-texts] [--progress-fd N] SRC_DIR OUT_DIR
 *   ppthemec --picture IN OUT.ppz MAXW MAXH [AMUL]
 *   ppthemec --keys md|json | --systems json | --limits json
 *   ppthemec --version
 *
 * --progress-fd N: the share of the work done goes to file descriptor N as a percent a line, a few times a second
 * at most (the menu's "Preparing theme").
 *
 * Exit status: 0 built (some sizes may be refused: the report says so), 1 refused, 2 a usage or file error. */
#define _POSIX_C_SOURCE 200809L
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "themec.h"
#include "version.h"

/* pp_env (src/core/pp.h), which systems.c names: the converter reads no environment. */
const char *pp_env(const char *name, const char *fallback);
const char *pp_env(const char *name, const char *fallback)
{
	(void)name;
	return fallback;
}

static int usage(void)
{
	fputs("usage: ppthemec [--size WxH]... [--strings FILE] [--cjk FONT --cjk-cps FILE] [--strict] [--report FILE]\n"
	      "                [--errors FILE] [--stamp] [--copy-texts] [--progress-fd N] SRC_DIR OUT_DIR\n"
	      "       ppthemec --picture IN OUT.ppz MAXW MAXH [AMUL]\n"
	      "       ppthemec --keys md|json | --systems json | --limits json\n", stderr);
	return TC_USAGE;
}

static int number(const char *s, int lo, int hi)
{
	char *end;
	long v = strtol(s, &end, 10);
	return *s && !*end && v >= lo && v <= hi ? (int)v : -1;
}

int main(int argc, char **argv)
{
	if (argc == 2 && !strcmp(argv[1], "--version")) { /* the converter's format and the tree it is built from */
		printf("ppthemec %s (%s)\n", TC_VERSION, PP_VERSION_TEXT);
		return 0;
	}
	if (argc == 3 && (!strcmp(argv[1], "--keys") || !strcmp(argv[1], "--systems") || !strcmp(argv[1], "--limits"))) {
		const int rc = tc_reference(argv[1] + 2, argv[2]); /* the key reference (themec.h) */
		return rc == TC_USAGE ? usage() : rc;
	}
	if (argc >= 2 && !strcmp(argv[1], "--picture")) {
		if (argc != 6 && argc != 7) return usage();
		int mw = number(argv[4], 1, 4096), mh = number(argv[5], 1, 4096), amul = argc == 7 ? number(argv[6], 0, 255) : 255;
		if (mw < 0 || mh < 0 || amul < 0) return usage();
		return tc_picture(argv[2], argv[3], mw, mh, amul);
	}
	struct tc_opts o;
	memset(&o, 0, sizeof o);
	o.progress_fd = -1;
	const char *pos[2];
	int npos = 0;
	for (int i = 1; i < argc; i++) {
		const char *a = argv[i];
		const char *v = i + 1 < argc ? argv[i + 1] : NULL;
		if (!strcmp(a, "--size") && v) {
			int w, h;
			char x;
			if (o.nsizes == TC_MAX_SIZES || sscanf(v, "%d%c%d", &w, &x, &h) != 3 || x != 'x' || w < 160 || h < 120 || w > 4096 || h > 4096)
				return usage();
			o.size[o.nsizes][0] = w;
			o.size[o.nsizes][1] = h;
			o.nsizes++;
			i++;
		} else if (!strcmp(a, "--strings") && v) {
			o.strings = v;
			i++;
		} else if (!strcmp(a, "--cjk") && v) {
			o.cjk_font = v;
			i++;
		} else if (!strcmp(a, "--cjk-cps") && v) {
			o.cjk_cps = v;
			i++;
		} else if (!strcmp(a, "--report") && v) {
			o.report = v;
			i++;
		} else if (!strcmp(a, "--errors") && v) {
			o.errors = v;
			i++;
		} else if (!strcmp(a, "--strict")) {
			o.strict = 1;
		} else if (!strcmp(a, "--stamp")) {
			o.stamp = 1;
		} else if (!strcmp(a, "--copy-texts")) {
			o.copy_texts = 1;
		} else if (!strcmp(a, "--progress-fd") && v) {
			if ((o.progress_fd = number(v, 0, 1023)) < 0) return usage();
			i++;
		} else if (a[0] == '-' || npos == 2) {
			return usage();
		} else {
			pos[npos++] = a;
		}
	}
	if (npos != 2 || !o.nsizes || (o.cjk_font != NULL) != (o.cjk_cps != NULL)) return usage();
	if (o.progress_fd >= 0) signal(SIGPIPE, SIG_IGN); /* a reader gone: the write fails, the build goes on */
	return tc_build(pos[0], pos[1], &o);
}
