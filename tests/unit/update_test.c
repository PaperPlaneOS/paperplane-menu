/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: ppupdate's output, what the Update screen says for each result, the release file, the boot control
 * result and the battery rule (update.h); the command line's other words (testlog.h). */
#include <string.h>

#include "testlog.h"
#include "unit.h"
#include "update.h"
#include "wifi.h"

static void test_check_lines(void)
{
	struct pp_upd_found f;
	CHECK(pp_upd_parse_check("none\n", &f) == UPD_CHECK_NONE);
	CHECK(pp_upd_parse_check("invalid", &f) == UPD_CHECK_INVALID);
	CHECK(pp_upd_parse_check("device\r\n", &f) == UPD_CHECK_DEVICE);
	CHECK(pp_upd_parse_check("current\n", &f) == UPD_CHECK_CURRENT);
	CHECK(pp_upd_parse_check("reflash", &f) == UPD_CHECK_REFLASH);
	CHECK(pp_upd_parse_check("current now", &f) == UPD_CHECK_UNKNOWN);
	CHECK(pp_upd_parse_check("reflash\n\n", &f) == UPD_CHECK_REFLASH);
	CHECK(pp_upd_parse_check("found 2026.12.1 /mnt/games/Update/paperplane-rg35xx-sp-2026.12.1.update\n", &f) == UPD_CHECK_FOUND);
	CHECK(!strcmp(f.version, "2026.12.1") && !strcmp(f.path, "/mnt/games/Update/paperplane-rg35xx-sp-2026.12.1.update"));
	/* The path is the rest of the line: a browser's "name (1).update", spaces kept. */
	CHECK(pp_upd_parse_check("found 0000.00.2 /mnt/games/Update/paperplane-v4 0000.00.2 (1).update", &f) == UPD_CHECK_FOUND);
	CHECK(!strcmp(f.version, "0000.00.2") && !strcmp(f.path, "/mnt/games/Update/paperplane-v4 0000.00.2 (1).update"));
	CHECK(pp_upd_parse_check("found 2026.12.1 /a  b ", &f) == UPD_CHECK_FOUND && !strcmp(f.path, "/a  b "));
	/* Not the forms ppupdate writes. */
	CHECK(pp_upd_parse_check("found 2026.12.1", &f) == UPD_CHECK_UNKNOWN && !f.version[0]);
	CHECK(pp_upd_parse_check("found 2026.12.1 ", &f) == UPD_CHECK_UNKNOWN);
	CHECK(pp_upd_parse_check("found  /x", &f) == UPD_CHECK_UNKNOWN);
	CHECK(pp_upd_parse_check("found 2026.12.\x01 /x", &f) == UPD_CHECK_UNKNOWN);
	CHECK(pp_upd_parse_check("found 0123456789012345678901234567890123 /x", &f) == UPD_CHECK_UNKNOWN);
	CHECK(pp_upd_parse_check("nonesuch", &f) == UPD_CHECK_UNKNOWN);
	CHECK(pp_upd_parse_check("ppupdate: GAMES/Update: no such folder", &f) == UPD_CHECK_UNKNOWN);
	CHECK(pp_upd_parse_check("", &f) == UPD_CHECK_UNKNOWN);
}

static void test_install_lines(void)
{
	int v = -1;
	CHECK(pp_upd_parse_install_line("progress 0\n", &v) == UPD_LINE_PROGRESS && v == 0);
	CHECK(pp_upd_parse_install_line("progress 60", &v) == UPD_LINE_PROGRESS && v == 60);
	CHECK(pp_upd_parse_install_line("progress 100\n", &v) == UPD_LINE_PROGRESS && v == 100);
	CHECK(pp_upd_parse_install_line("progress 101", &v) == UPD_LINE_OTHER);
	CHECK(pp_upd_parse_install_line("progress 1000", &v) == UPD_LINE_OTHER);
	CHECK(pp_upd_parse_install_line("progress -1", &v) == UPD_LINE_OTHER);
	CHECK(pp_upd_parse_install_line("progress ", &v) == UPD_LINE_OTHER);
	CHECK(pp_upd_parse_install_line("ready\n", &v) == UPD_LINE_READY);
	CHECK(pp_upd_parse_install_line("ready now", &v) == UPD_LINE_OTHER);
	CHECK(pp_upd_parse_install_line("error invalid", &v) == UPD_LINE_ERROR && v == UPD_ERR_INVALID);
	CHECK(pp_upd_parse_install_line("error device\n", &v) == UPD_LINE_ERROR && v == UPD_ERR_DEVICE);
	CHECK(pp_upd_parse_install_line("error none", &v) == UPD_LINE_ERROR && v == UPD_ERR_NONE);
	CHECK(pp_upd_parse_install_line("error reflash\n", &v) == UPD_LINE_ERROR && v == UPD_ERR_REFLASH);
	CHECK(pp_upd_parse_install_line("error failed", &v) == UPD_LINE_ERROR && v == UPD_ERR_FAILED);
	CHECK(pp_upd_parse_install_line("error something", &v) == UPD_LINE_ERROR && v == UPD_ERR_FAILED);
	CHECK(pp_upd_parse_install_line("ppupdate: write: I/O error", &v) == UPD_LINE_OTHER);
}

static void test_online_lines(void)
{
	char v[PP_UPD_VERSION_MAX];
	CHECK(pp_upd_parse_online("available 2026.12.2 187654321\n", v) == UPD_ONLINE_AVAILABLE && !strcmp(v, "2026.12.2"));
	CHECK(pp_upd_parse_online("available 0000.00.3 0", v) == UPD_ONLINE_AVAILABLE && !strcmp(v, "0000.00.3"));
	CHECK(pp_upd_parse_online("available 2026.12.2 9999999999999999999", v) == UPD_ONLINE_AVAILABLE);
	CHECK(pp_upd_parse_online("current\n", v) == UPD_ONLINE_CURRENT && !v[0]);
	CHECK(pp_upd_parse_online("error connect", v) == UPD_ONLINE_CONNECT);
	CHECK(pp_upd_parse_online("error invalid\r\n", v) == UPD_ONLINE_INVALID);
	CHECK(pp_upd_parse_online("error reflash", v) == UPD_ONLINE_REFLASH);
	/* Not the forms ppupdate writes. */
	CHECK(pp_upd_parse_online("available 2026.12.2", v) == UPD_ONLINE_UNKNOWN && !v[0]);
	CHECK(pp_upd_parse_online("available 2026.12.2 ", v) == UPD_ONLINE_UNKNOWN);
	CHECK(pp_upd_parse_online("available 2026.12.2 12x", v) == UPD_ONLINE_UNKNOWN);
	CHECK(pp_upd_parse_online("available 2026.12.2 -1", v) == UPD_ONLINE_UNKNOWN);
	CHECK(pp_upd_parse_online("available 2026.12.2 99999999999999999999", v) == UPD_ONLINE_UNKNOWN);
	CHECK(pp_upd_parse_online("available  12", v) == UPD_ONLINE_UNKNOWN);
	CHECK(pp_upd_parse_online("available 0123456789012345678901234567890123 12", v) == UPD_ONLINE_UNKNOWN && !v[0]);
	CHECK(pp_upd_parse_online("available 2026.12.\x7f 12", v) == UPD_ONLINE_UNKNOWN);
	CHECK(pp_upd_parse_online("error", v) == UPD_ONLINE_UNKNOWN);
	CHECK(pp_upd_parse_online("error nospace", v) == UPD_ONLINE_UNKNOWN);
	CHECK(pp_upd_parse_online("ppupdate: https://example.org/paperplane.index: download ended with an error", v) == UPD_ONLINE_UNKNOWN);
	CHECK(pp_upd_parse_online("", v) == UPD_ONLINE_UNKNOWN);
}

static void test_download_lines(void)
{
	int v = -1;
	CHECK(pp_upd_parse_download_line("progress 0\n", &v) == UPD_DL_PROGRESS && v == 0);
	CHECK(pp_upd_parse_download_line("progress 45", &v) == UPD_DL_PROGRESS && v == 45);
	CHECK(pp_upd_parse_download_line("progress 100", &v) == UPD_DL_PROGRESS && v == 100);
	CHECK(pp_upd_parse_download_line("progress 101", &v) == UPD_DL_OTHER);
	CHECK(pp_upd_parse_download_line("done /mnt/games/Update/paperplane-rg35xx-sp-2026.12.2.update\n", &v) == UPD_DL_DONE);
	CHECK(pp_upd_parse_download_line("done ", &v) == UPD_DL_OTHER);
	CHECK(pp_upd_parse_download_line("done", &v) == UPD_DL_OTHER);
	CHECK(pp_upd_parse_download_line("current", &v) == UPD_DL_CURRENT);
	CHECK(pp_upd_parse_download_line("error connect", &v) == UPD_DL_ERROR && v == UPD_DL_CONNECT);
	CHECK(pp_upd_parse_download_line("error nospace\n", &v) == UPD_DL_ERROR && v == UPD_DL_NOSPACE);
	CHECK(pp_upd_parse_download_line("error invalid", &v) == UPD_DL_ERROR && v == UPD_DL_INVALID);
	CHECK(pp_upd_parse_download_line("error reflash", &v) == UPD_DL_ERROR && v == UPD_DL_REFLASH);
	CHECK(pp_upd_parse_download_line("error failed", &v) == UPD_DL_ERROR && v == UPD_DL_FAILED);
	CHECK(pp_upd_parse_download_line("error other", &v) == UPD_DL_ERROR && v == UPD_DL_FAILED);
	CHECK(pp_upd_parse_download_line("ready", &v) == UPD_DL_OTHER);
	CHECK(pp_upd_parse_download_line("ppupdate: GAMES/Update: 12 MiB free", &v) == UPD_DL_OTHER);
}

static void test_messages(void)
{
	/* A check's answers. */
	CHECK(pp_upd_check_msg(UPD_CHECK_FOUND) == UPD_MSG_FOUND);
	CHECK(pp_upd_check_msg(UPD_CHECK_NONE) == UPD_MSG_NO_FILE);
	CHECK(pp_upd_check_msg(UPD_CHECK_UNKNOWN) == UPD_MSG_NO_FILE);
	CHECK(pp_upd_check_msg(UPD_CHECK_CURRENT) == UPD_MSG_CURRENT);
	CHECK(pp_upd_check_msg(UPD_CHECK_INVALID) == UPD_MSG_INVALID);
	CHECK(pp_upd_check_msg(UPD_CHECK_DEVICE) == UPD_MSG_DEVICE);
	CHECK(pp_upd_check_msg(UPD_CHECK_REFLASH) == UPD_MSG_REFLASH);
	/* An install's errors. */
	CHECK(pp_upd_install_msg(UPD_ERR_FAILED) == UPD_MSG_FAILED);
	CHECK(pp_upd_install_msg(UPD_ERR_INVALID) == UPD_MSG_INVALID);
	CHECK(pp_upd_install_msg(UPD_ERR_DEVICE) == UPD_MSG_DEVICE);
	CHECK(pp_upd_install_msg(UPD_ERR_REFLASH) == UPD_MSG_REFLASH);
	CHECK(pp_upd_install_msg(UPD_ERR_NONE) == UPD_MSG_NO_FILE);
	/* An online check's answers. */
	CHECK(pp_upd_online_msg(UPD_ONLINE_AVAILABLE) == UPD_MSG_AVAILABLE);
	CHECK(pp_upd_online_msg(UPD_ONLINE_CURRENT) == UPD_MSG_CURRENT);
	CHECK(pp_upd_online_msg(UPD_ONLINE_CONNECT) == UPD_MSG_CONNECT);
	CHECK(pp_upd_online_msg(UPD_ONLINE_INVALID) == UPD_MSG_INVALID);
	CHECK(pp_upd_online_msg(UPD_ONLINE_REFLASH) == UPD_MSG_REFLASH);
	CHECK(pp_upd_online_msg(UPD_ONLINE_UNKNOWN) == UPD_MSG_CONNECT);
	/* How a download ended. */
	CHECK(pp_upd_download_msg(UPD_DL_DONE, 0) == UPD_MSG_RECHECK);
	CHECK(pp_upd_download_msg(UPD_DL_CURRENT, 0) == UPD_MSG_CURRENT);
	CHECK(pp_upd_download_msg(UPD_DL_ERROR, UPD_DL_CONNECT) == UPD_MSG_CONNECT);
	CHECK(pp_upd_download_msg(UPD_DL_ERROR, UPD_DL_NOSPACE) == UPD_MSG_NOSPACE);
	CHECK(pp_upd_download_msg(UPD_DL_ERROR, UPD_DL_INVALID) == UPD_MSG_INVALID);
	CHECK(pp_upd_download_msg(UPD_DL_ERROR, UPD_DL_REFLASH) == UPD_MSG_REFLASH);
	CHECK(pp_upd_download_msg(UPD_DL_ERROR, UPD_DL_FAILED) == UPD_MSG_FAILED);
	CHECK(pp_upd_download_msg(UPD_DL_OTHER, 0) == UPD_MSG_FAILED);
	/* Check for updates pressed. */
	struct pp_wifi_summary w;
	memset(&w, 0, sizeof w);
	CHECK(pp_upd_wifi_msg(&w) == UPD_MSG_WIFI_OFF); /* no summary: Wi-Fi not used this boot */
	w.valid = 1;
	w.wifi = WIFI_STARTING;
	CHECK(pp_upd_wifi_msg(&w) == UPD_MSG_WIFI_OFF);
	w.wifi = WIFI_STUCK;
	CHECK(pp_upd_wifi_msg(&w) == UPD_MSG_WIFI_OFF);
	w.wifi = WIFI_ON;
	CHECK(pp_upd_wifi_msg(&w) == UPD_MSG_CONNECT);
	w.connected = 1;
	CHECK(pp_upd_wifi_msg(&w) == UPD_MSG_GO);
	w.wifi = WIFI_OFF;
	CHECK(pp_upd_wifi_msg(&w) == UPD_MSG_WIFI_OFF);
}

static void test_release(void)
{
	char v[PP_UPD_VERSION_MAX];
	static const char file[] = "VERSION=2026.12.1\nSEQUENCE=202612001\nDEVICE=rg35xx-sp\nCHIP=h700\nLAYOUT=1\nLOADER=ppslot\n";
	CHECK(pp_upd_release_version(file, sizeof file - 1, v, sizeof v) == 0 && !strcmp(v, "2026.12.1"));
	static const char quoted[] = "DEVICE='a10-mini-v4'\r\nVERSION=\"0000.00.1\"\r\n";
	CHECK(pp_upd_release_version(quoted, sizeof quoted - 1, v, sizeof v) == 0 && !strcmp(v, "0000.00.1"));
	static const char none[] = "SEQUENCE=1\nXVERSION=1\n";
	CHECK(pp_upd_release_version(none, sizeof none - 1, v, sizeof v) == -1 && !v[0]);
	static const char empty[] = "VERSION=\n";
	CHECK(pp_upd_release_version(empty, sizeof empty - 1, v, sizeof v) == -1 && !v[0]);
	static const char spaced[] = "VERSION=2026 12\n";
	CHECK(pp_upd_release_version(spaced, sizeof spaced - 1, v, sizeof v) == -1);
	static const char last[] = "VERSION=1\nVERSION=2026.12.2";
	CHECK(pp_upd_release_version(last, sizeof last - 1, v, sizeof v) == 0 && !strcmp(v, "2026.12.2"));
	char small[4];
	CHECK(pp_upd_release_version(file, sizeof file - 1, small, sizeof small) == -1 && !small[0]);
}

static void test_bootctl(void)
{
	static const char good[] = "result=ok action=good valid=1 copy=9 good=4 trial=0 tries=0 last=passed seq=5\nexit 0\n";
	static const char failed[] = "result=ok action=failed valid=1 copy=8 good=2 trial=0 tries=0 last=failed seq=6\nexit 0\n";
	static const char refused[] = "result=refused action=good valid=1 copy=8 good=2 trial=0 tries=0 last=none seq=4\nexit 2\n";
	static const char io[] = "ppbootctl: /dev/mmcblk0: Input/output error\nexit 3\n";
	CHECK(pp_upd_bootctl_notice("trial", good) == UPD_NOTICE_UPDATED);
	CHECK(pp_upd_bootctl_notice("fallback", failed) == UPD_NOTICE_NOT_INSTALLED);
	CHECK(pp_upd_bootctl_notice("trial", refused) == UPD_NOTICE_NONE);
	CHECK(pp_upd_bootctl_notice("trial", io) == UPD_NOTICE_NONE);
	CHECK(pp_upd_bootctl_notice("trial", failed) == UPD_NOTICE_NONE);   /* not this start's result */
	CHECK(pp_upd_bootctl_notice("fallback", good) == UPD_NOTICE_NOT_INSTALLED); /* the old system runs all the same */
	CHECK(pp_upd_bootctl_notice("fallback", io) == UPD_NOTICE_NOT_INSTALLED);
	CHECK(pp_upd_bootctl_notice("", good) == UPD_NOTICE_NONE);
	CHECK(pp_upd_bootctl_notice("other", good) == UPD_NOTICE_NONE);
	CHECK(pp_upd_bootctl_notice("trial", "result=none\nexit 0\n") == UPD_NOTICE_NONE);
	CHECK(pp_upd_bootctl_notice("trial", "result=okay action=good\n") == UPD_NOTICE_NONE);
}

static void test_battery_rule(void)
{
	struct pp_battery b = { .valid = 1, .percent = 30, .status = BAT_DISCHARGING, .mv = -1, .ac = 0, .usb = 0 };
	CHECK(pp_upd_battery_ok(&b));
	b.percent = 29;
	CHECK(!pp_upd_battery_ok(&b));
	b.status = BAT_CHARGING;
	CHECK(pp_upd_battery_ok(&b));
	b.status = BAT_UNKNOWN;
	b.usb = 1;
	CHECK(pp_upd_battery_ok(&b));
	struct pp_battery none = { .valid = 0, .percent = 0, .status = BAT_UNKNOWN, .mv = -1, .ac = -1, .usb = -1 };
	CHECK(!pp_upd_battery_ok(&none));
	none.ac = 1;
	CHECK(pp_upd_battery_ok(&none));
}

static void test_cmdline_value(void)
{
	char v[16];
	CHECK(pp_cmdline_value("root=/dev/mmcblk0p4 pp_bc=trial panic=5", "pp_bc=", v, sizeof v) == 1 && !strcmp(v, "trial"));
	CHECK(pp_cmdline_value("pp_bc=fallback\n", "pp_bc=", v, sizeof v) == 1 && !strcmp(v, "fallback"));
	CHECK(pp_cmdline_value("root=/dev/mmcblk0p2 quiet", "pp_bc=", v, sizeof v) == 0 && !v[0]);
	CHECK(pp_cmdline_value("xpp_bc=trial", "pp_bc=", v, sizeof v) == 0);
	CHECK(pp_cmdline_value("pp_bc=a pp_bc=fallback", "pp_bc=", v, sizeof v) == 1 && !strcmp(v, "fallback"));
	CHECK(pp_cmdline_value("pp_bc=0123456789abcdefXYZ", "pp_bc=", v, sizeof v) == 1 && strlen(v) == 15);
	CHECK(pp_cmdline_is_1("quiet pp_ignore_power=1", "pp_ignore_power=") == 1);
	CHECK(pp_cmdline_is_1("pp_ignore_power=0", "pp_ignore_power=") == 0);
	CHECK(pp_ignore_power == 0 && pp_boot_control[0] == 0); /* nothing read before pp_testlog_read */
}

void test_update(void)
{
	test_check_lines();
	test_install_lines();
	test_online_lines();
	test_download_lines();
	test_messages();
	test_release();
	test_bootctl();
	test_battery_rule();
	test_cmdline_value();
}
