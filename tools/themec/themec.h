/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane theme converter (ppthemec): a theme's source folder (theme.txt, PNG and JPEG pictures, TrueType and
 * OpenType fonts) into one pack per screen size (src/features/themepack.h, PPPACK2) holding its values
 * (src/features/themev2.h, PPTHM2), pictures and glyph atlases, after checking it. The same C everywhere: our build
 * (scripts/build_theme.py), the device (community themes) and, later, the web app.
 *
 * What it refuses (the theme cannot be chosen): a format above its own, a colour pair under the readability rules,
 * a size limit broken, a source it cannot read; per screen size, a home view whose parts do not fit or overlap, or
 * a Shelf whose carts, lines and slot strip do not fit between the bars or whose strip meets the lines (that size
 * only). Everything else degrades to defaults with a warning in the report: unknown keys, bad values, missing
 * pictures. */
#ifndef THEMEC_H
#define THEMEC_H

#include <stddef.h>

#define TC_VERSION "1"
#define TC_MAX_SIZES 16

enum { TC_BUILT = 0, TC_REFUSED = 1, TC_USAGE = 2 };

struct tc_opts {
	int nsizes;
	int size[TC_MAX_SIZES][2];  /* w, h */
	const char *strings;        /* the layout check's strings (ppthemec(1) --strings), or NULL: English */
	const char *cjk_font;       /* with cjk_cps: Chinese atlases (PPFONT2) of those code points */
	const char *cjk_cps;
	int strict;                 /* our build: author and licence required, every size, every system's art and frame */
	int stamp;                  /* OUT/stamp: the converter's line (themev2.h THM_STAMP_HEAD), then each file read, its
	                               size and modification time ("- -": named, not there) */
	int copy_texts;             /* OUT/theme.txt and the licence file */
	const char *report;         /* the report's file (NULL: standard output) */
	const char *errors;         /* written only when refused, removed otherwise */
	int progress_fd;            /* -1, or the file descriptor the progress goes to (ppthemec(1) --progress-fd) */
};

/* Builds src's packs into out. TC_BUILT (some sizes may be refused: the report says so), TC_REFUSED, or TC_USAGE
 * (an argument, or a file that could not be written). */
int tc_build(const char *src, const char *out, const struct tc_opts *o);

/* The key reference on standard output: what "keys" (format "md" or "json"; keys.h), "systems" or "limits" ("json").
 * 0, or TC_USAGE (an unknown request, or the output could not be written). */
int tc_reference(const char *what, const char *fmt);

/* One picture fitted inside maxw x maxh (its shape kept), its alpha times amul/255, as a PPIMGZ1 file. 0, or 1. */
int tc_picture(const char *in, const char *out, int maxw, int maxh, int amul);

#endif
