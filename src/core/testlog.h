/* PaperPlane menu: a test boot, on every platform. GPL-2.0-only, see LICENSE.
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

/* 1 on a test boot, from pp_testlog_init (or h700's pp_hwtest_init) on; 0 before. */
extern int pp_testlog;

/* 1 if the last word of line that starts with key (key ends in '=') is key1 exactly. */
int pp_cmdline_is_1(const char *line, const char *key);
/* 1 if that command line asks for a test boot. */
int pp_testlog_parse(const char *cmdline);
/* One read of /proc/cmdline (on the host, the environment's pp_testlog): sets pp_testlog and
 * returns the line read, for other test words ("" if it could not be read; NULL on the host).
 * Logs nothing. */
const char *pp_testlog_read(void);
/* The line testlog on=1, on a test boot only. */
void pp_testlog_note(void);
/* pp_testlog_read, then pp_testlog_note: the platforms without other test words. */
void pp_testlog_init(void);

#endif
