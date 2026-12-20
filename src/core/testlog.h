/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: a test boot, on every platform.
 *
 * A test boot has the word pp_testlog=1 on the kernel's command line: the last pp_testlog= word
 * decides, and it is on only for exactly pp_testlog=1 (as PaperPlane's testlog_on in its scripts:
 * one word for the whole system). The menu reads it once, after the first frame and before any
 * thread starts (main.c), never before; on the host from the environment's pp_testlog. With it,
 * one line testlog on=1, and the title bar shows TEST from the next redraw on (ui.c pp_ui_draw;
 * never on the first frame). On every platform the media helper then logs its test-boot lines
 * (src/features/media.c passes PP_MEDIA_TESTLOG=1 in the helper's own environment;
 * src/helper/pp_media.c). On the V4 that is all the word does. On PLATFORM=h700 it also turns on
 * that platform's test logging (kernel_h700_mainline.h, "test logging"). */
#ifndef PP_TESTLOG_H
#define PP_TESTLOG_H

#include <stdatomic.h>
#include <stddef.h>

/* 1 on a test boot, from pp_testlog_init (or h700's pp_hwtest_init) on; 0 before. */
extern int pp_testlog;
/* Set by pp_diag_apply; never on a test boot. */
extern atomic_int pp_diag_flag;
/* For logging that both test boots and Diagnostic logs want. */
static inline int pp_diag_or_test(void) { return pp_testlog || atomic_load(&pp_diag_flag); }
/* The same read gives two more words, set at the same time (on the host from the environment's words of the same
 * names). pp_ignore_power=1, a test image's word for power-cut tests: while an update installs, Power does not even
 * turn an unlit screen on (main.c handle_key; Power does nothing else then on any image), so a long hold reaches the
 * power chip; everywhere else Power works as usual. With it, one line ignore_power on=1. pp_bc=, PaperPlane's boot control word on a start after an update (trial or fallback,
 * update_screen.h's notice): its value, "" on a normal start. */
extern int pp_ignore_power;
/* pp_livelog=1 on a test boot: the log goes to the card every couple of seconds, so a hang or a forced power-off keeps
 * it. */
extern int pp_livelog;
/* With pp_livelog, once: PaperPlane's livelog.sh, left running beside the menu. */
void pp_livelog_start(void);
extern char pp_boot_control[16];

/* 1 if the last word of line that starts with key (key ends in '=') is key1 exactly. */
int pp_cmdline_is_1(const char *line, const char *key);
/* The value of the last word of line that starts with key (key ends in '='), cut to fit out: 1, or 0 when there is
 * no such word (out then ""). */
int pp_cmdline_value(const char *line, const char *key, char *out, size_t len);
/* 1 if that command line asks for a test boot. */
int pp_testlog_parse(const char *cmdline);
/* One read of /proc/cmdline (on the host, the environment's pp_testlog): sets pp_testlog (and the two words above) and
 * returns the line read, for other test words ("" if it could not be read; NULL on the host).
 * Logs nothing. */
const char *pp_testlog_read(void);
/* The line testlog on=1, on a test boot only; ignore_power on=1 with that word. */
void pp_testlog_note(void);
/* pp_testlog_read, then pp_testlog_note: the platforms without other test words. */
void pp_testlog_init(void);

#endif
