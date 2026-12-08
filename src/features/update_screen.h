/* PaperPlane menu: Settings > Update, an update installed from a file on GAMES by PaperPlane's ppupdate (update.h),
 * About's Version, and the notice at the start after an update. GPL-2.0-only, see LICENSE.
 *
 * The screen: opening it runs "ppupdate check GAMES" in the background (the menu draws on; the body is empty until it
 * answers), then shows what it found. A on a file found checks the battery (update.h pp_upd_battery_ok, the reading
 * the status bar shows) and runs "ppupdate install PATH", showing its progress. While it runs the screen cannot be
 * left, the menu's keys and Power do nothing, the idle timers are held and nothing sleeps (src/core/main.c). On
 * "ready" it shows Restarting and main.c restarts through PaperPlane's reboot request. Nothing here runs before the
 * first frame, and on an image without ppupdate the row is not there.
 *
 * The notice: on a start whose kernel command line has pp_bc= (testlog.h pp_boot_control), the menu waits, off the
 * first frame's path, for PaperPlane's $RUN_DIR/bootctl (boot.sh writes it once the menu has drawn) for at most
 * USC_NOTICE_WAIT_MS, one stat every USC_NOTICE_POLL_MS, and shows "Updated to VERSION" or "Update not installed"
 * in the footer until a key (update.h pp_upd_bootctl_notice). Once a boot: the menu marks it in $RUN_DIR. A normal
 * start does none of it. */
#ifndef PP_UPDATE_SCREEN_H
#define PP_UPDATE_SCREEN_H

#include <stddef.h>
#include <stdint.h>

#include "battery.h"
#include "pp.h"

#define USC_POLL_MS 100           /* the helper's output, while one runs */
#define USC_NOTICE_POLL_MS 250
#define USC_NOTICE_WAIT_MS 30000  /* boot.sh writes the file about 2 s after the first frame, 10 s at the latest */

/* The image has ppupdate (/usr/sbin/ppupdate). Looked at once. */
int pp_update_available(void);
/* VERSION of /etc/paperplane-release into out: 0, or -1 when there is no such file or line (out then empty). */
int pp_update_release_version(char *out, size_t cap);

enum { USC_KEEP = 0, USC_CLOSED };
void pp_usc_open(uint64_t now);
int pp_usc_active(void);
/* Installing, or restarting after it: the screen stays, keys and Power do nothing, nothing sleeps. */
int pp_usc_busy(void);
/* What its keys can move (ui.h pp_ui_move_sig): at most PP_NAV_MAX values into v; their count. */
int pp_usc_nav(long long *v);
/* One press: USC_KEEP or USC_CLOSED (back to Settings). bat: the reading the status bar shows. */
int pp_usc_key(enum pp_btn b, const struct pp_battery *bat, uint64_t now);
/* The helper's output, when due. USC_REDRAW: what is shown changed; USC_RESTART: the install is ready, restart now. */
enum { USC_REDRAW = 1, USC_RESTART = 2 };
int pp_usc_poll(uint64_t now);
/* ms until pp_usc_poll wants to run again; -1 when nothing runs. */
int pp_usc_timeout(uint64_t now);
const char *pp_usc_title(void);
const char *pp_usc_hints(void);
void pp_usc_draw(pp_px accent);
/* The menu's end or a sleep: a running check stopped and the screen closed. An install is never stopped here. */
void pp_usc_stop(const char *why);

/* The notice: start the wait (main.c, after the command line was read, on a start with pp_bc= only). */
void pp_usc_notice_start(uint64_t now);
/* ms until pp_usc_notice_poll wants to run; -1 when it waits for nothing. */
int pp_usc_notice_timeout(uint64_t now);
/* 1 when the notice was put in the footer now. */
int pp_usc_notice_poll(uint64_t now);

/* Host tests: this screen's layout rules at the screen's size (ui.c pp_ui_layout_check). */
int pp_usc_layout_check(char *why, size_t whylen);

#endif
