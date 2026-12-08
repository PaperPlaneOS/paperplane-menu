/* PaperPlane menu: PaperPlane's update installer (its ppupdate), its release file and the boot control record's
 * result, as the menu reads them. Pure: tests/unit/update_test.c. GPL-2.0-only, see LICENSE.
 *
 * ppupdate's interface (PaperPlane's packages/ppupdate):
 *   ppupdate check [GAMES_DIR]  one line: "found VERSION PATH" (PATH is the rest of the line and may hold spaces),
 *                               "none", "invalid" or "device"
 *   ppupdate install PATH       "progress N" lines (0-100), then "ready" (the next start is the new system's trial),
 *                               or "error invalid|device|none|failed"; progress lines may come before an error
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

enum pp_upd_check { UPD_CHECK_UNKNOWN, UPD_CHECK_FOUND, UPD_CHECK_NONE, UPD_CHECK_INVALID, UPD_CHECK_DEVICE };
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
enum pp_upd_error { UPD_ERR_FAILED, UPD_ERR_INVALID, UPD_ERR_DEVICE, UPD_ERR_NONE };
/* One line of "ppupdate install": progress (*value 0-100), ready, or error (*value an enum pp_upd_error; an unknown
 * word is UPD_ERR_FAILED). Anything else is UPD_LINE_OTHER. */
int pp_upd_parse_install_line(const char *line, int *value);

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
