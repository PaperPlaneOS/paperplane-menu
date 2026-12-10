/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: PaperPlane's update installer (its ppupdate), its release file and the boot control record's
 * result, as the menu reads them. Pure: tests/unit/update_test.c.
 *
 * ppupdate's interface (PaperPlane's packages/ppupdate; its messages on stderr start "ppupdate: "):
 *   ppupdate check [GAMES_DIR]    one line: "found VERSION PATH" (PATH is the rest of the line and may hold spaces),
 *                                 "none", "current" (a file for this device, none newer), "invalid", "device" (another
 *                                 device) or "reflash" (this device, but the card needs a new image)
 *   ppupdate install PATH         "progress N" lines (0-100), then "ready" (the next start is the new system's trial),
 *                                 or "error invalid|device|reflash|none|failed"; progress lines may come before an error
 *   ppupdate online [GAMES_DIR]   one line: "available VERSION BYTES", "current" or "error connect|invalid|reflash"
 *   ppupdate download [GAMES_DIR] "progress N" lines (0-99, then 100 once the file is in place), then "done PATH",
 *                                 "current" or "error connect|nospace|invalid|reflash|failed". SIGTERM stops it: the
 *                                 partial file stays (the next download resumes it) and no result line comes.
 * /etc/paperplane-release holds KEY=VALUE lines; the menu reads VERSION.
 * $RUN_DIR/bootctl, written by PaperPlane's boot.sh after the first frame on a start with the kernel word pp_bc=:
 * ppbootctl boot's output ("result=ok action=good ..." or "result=ok action=failed ...", or a refusal or an error),
 * then "exit N". */
#ifndef PP_UPDATE_H
#define PP_UPDATE_H

#include <stddef.h>

#include "battery.h"

/* The battery an install needs: this percentage at least, or the charger. */
#define PP_UPD_BATTERY_MIN 30

enum pp_upd_check { UPD_CHECK_UNKNOWN, UPD_CHECK_FOUND, UPD_CHECK_NONE, UPD_CHECK_INVALID, UPD_CHECK_DEVICE, UPD_CHECK_CURRENT,
                    UPD_CHECK_REFLASH };
#define PP_UPD_VERSION_MAX 32
#define PP_UPD_PATH_MAX 1024
struct pp_upd_found {
	char version[PP_UPD_VERSION_MAX]; /* printable ASCII, no spaces */
	char path[PP_UPD_PATH_MAX];
};
/* One line of "ppupdate check" (a trailing newline allowed): an enum pp_upd_check. With UPD_CHECK_FOUND, out holds
 * the version and the path. A line in no known form, a version that is not printable ASCII without spaces or too
 * long, or a path empty or too long: UPD_CHECK_UNKNOWN. */
int pp_upd_parse_check(const char *line, struct pp_upd_found *out);

enum pp_upd_line { UPD_LINE_OTHER, UPD_LINE_PROGRESS, UPD_LINE_READY, UPD_LINE_ERROR };
/* What an install's error line says: its word. */
enum pp_upd_error { UPD_ERR_FAILED, UPD_ERR_INVALID, UPD_ERR_DEVICE, UPD_ERR_NONE, UPD_ERR_REFLASH };
/* One line of "ppupdate install": progress (*value 0-100), ready, or error (*value an enum pp_upd_error; an unknown
 * word is UPD_ERR_FAILED). Anything else is UPD_LINE_OTHER. */
int pp_upd_parse_install_line(const char *line, int *value);

enum pp_upd_online { UPD_ONLINE_UNKNOWN, UPD_ONLINE_AVAILABLE, UPD_ONLINE_CURRENT, UPD_ONLINE_CONNECT, UPD_ONLINE_INVALID,
                     UPD_ONLINE_REFLASH };
/* One line of "ppupdate online": an enum pp_upd_online. With UPD_ONLINE_AVAILABLE, version holds the version (its
 * size is checked, not kept). A line in no known form, a version as pp_upd_parse_check refuses it, or a size that is
 * not a decimal number: UPD_ONLINE_UNKNOWN. */
int pp_upd_parse_online(const char *line, char version[PP_UPD_VERSION_MAX]);

enum pp_upd_dl_line { UPD_DL_OTHER, UPD_DL_PROGRESS, UPD_DL_DONE, UPD_DL_CURRENT, UPD_DL_ERROR };
enum pp_upd_dl_error { UPD_DL_FAILED, UPD_DL_CONNECT, UPD_DL_NOSPACE, UPD_DL_INVALID, UPD_DL_REFLASH };
/* One line of "ppupdate download": progress (*value 0-100), done (a path after it), current, or error (*value an enum
 * pp_upd_dl_error; an unknown word is UPD_DL_FAILED). Anything else is UPD_DL_OTHER. */
int pp_upd_parse_download_line(const char *line, int *value);

/* What the Update screen says after a result: one message each. UPD_MSG_RECHECK: run "ppupdate check" again (a download
 * done: the file is on GAMES now). UPD_MSG_GO: nothing to say, the online check may start. */
enum pp_upd_msg {
	UPD_MSG_NO_FILE,     /* No update file */
	UPD_MSG_FOUND,       /* Update file found · VERSION */
	UPD_MSG_CURRENT,     /* Up to date */
	UPD_MSG_INVALID,     /* Update file not valid */
	UPD_MSG_DEVICE,      /* Not for this device */
	UPD_MSG_REFLASH,     /* the card needs a new image: one text for every such result */
	UPD_MSG_FAILED,      /* Update not installed */
	UPD_MSG_AVAILABLE,   /* Update available · VERSION */
	UPD_MSG_CONNECT,     /* Can't connect */
	UPD_MSG_NOSPACE,     /* Not enough space on GAMES */
	UPD_MSG_WIFI_OFF,    /* Wi-Fi is off */
	UPD_MSG_RECHECK,
	UPD_MSG_GO,
};
/* A check's answer (enum pp_upd_check); one in no known form says No update file. */
int pp_upd_check_msg(int check);
/* An install's error word (enum pp_upd_error). */
int pp_upd_install_msg(int error);
/* An online check's answer (enum pp_upd_online); one in no known form says Can't connect. */
int pp_upd_online_msg(int online);
/* How a download ended: its result line (enum pp_upd_dl_line: UPD_DL_DONE, UPD_DL_CURRENT, UPD_DL_ERROR with error an
 * enum pp_upd_dl_error, or UPD_DL_OTHER for no result line), when it was not stopped. No result: Update not installed. */
int pp_upd_download_msg(int line, int error);
struct pp_wifi_summary;
/* "Check for updates" pressed, with this Wi-Fi summary (wifi.h): Wi-Fi not on (or no summary): UPD_MSG_WIFI_OFF; on but
 * not connected: UPD_MSG_CONNECT; connected: UPD_MSG_GO. */
int pp_upd_wifi_msg(const struct pp_wifi_summary *w);

/* VERSION from the release file's text (KEY=VALUE lines; quotes and CR tolerated) into out: 0, or -1 when it has
 * none or the value is empty, too long or not printable ASCII without spaces (out then empty). */
int pp_upd_release_version(const char *text, size_t len, char *out, size_t cap);

enum pp_upd_notice { UPD_NOTICE_NONE, UPD_NOTICE_UPDATED, UPD_NOTICE_NOT_INSTALLED };
/* The notice for a start with pp_bc=bc (the word's value, "trial" or "fallback"), from the bootctl file's text: the
 * trial marked good ("result=ok action=good"): updated; the failed trial recorded ("result=ok action=failed"):
 * not installed. A fallback start whose record could not be written runs the old system all the same: not
 * installed. Anything else (a refusal, an error, a word not known): none. */
int pp_upd_bootctl_notice(const char *bc, const char *text);

/* An install may start: on the charger (battery.h pp_battery_plugged), or PP_UPD_BATTERY_MIN % or more read. No
 * reading and no charger: no. */
int pp_upd_battery_ok(const struct pp_battery *b);

#endif
