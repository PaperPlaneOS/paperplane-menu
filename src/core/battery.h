/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: battery and charger, from /sys/class/power_supply.
 *
 * On this device: battery/capacity,
 * battery/status ("Discharging", and "Charging" with ac/online=1 on the charger),
 * battery/voltage_now in microvolts, usb/online and ac/online. The percentage is what the
 * kernel's rk817 driver reports. */
#ifndef PP_BATTERY_H
#define PP_BATTERY_H

#include "pp.h"

enum pp_bat_status { BAT_UNKNOWN, BAT_DISCHARGING, BAT_CHARGING, BAT_FULL, BAT_NOT_CHARGING };

struct pp_battery {
	int valid;    /* capacity was read */
	int percent;  /* 0..100 */
	int status;   /* enum pp_bat_status */
	int mv;       /* -1 if unknown */
	int ac, usb;  /* online: 1, offline: 0, unknown: -1 */
};

/* Reads the files under root, normally "/sys". Each file is opened, read once and closed. */
void pp_battery_read(const char *root, struct pp_battery *b);
/* On a charger: charging, full, not charging, or a supply online (battery.c). */
int pp_battery_plugged(const struct pp_battery *b);
const char *pp_battery_status_name(int status);
int pp_battery_same(const struct pp_battery *a, const struct pp_battery *b);
/* The battery's name in /sys/class/power_supply, found by its type as pp_battery_read does; ""
 * when none was found. For the RG SP's test-boot sleep record (sleep_h700.h). */
const char *pp_battery_supply(void);

/* The status thread: reads every few seconds, after the first frame, never on the input
 * path. wake_fd gets a byte when what is shown changes. */
void pp_status_start(int wake_fd);
/* 1 once after the status thread saw the wall clock set (a step of more than a second against
 * the boot clock); then 0 until the next. The UI redraws its clock. */
int pp_status_clock_set(void);
/* The latest reading. valid is 0 until the first one. */
void pp_status_get(struct pp_battery *out);
#ifdef PP_HOST
/* Host tests: 1 once the first reading is in pp_status_get's (valid or not). */
int pp_status_read_host(void);
#endif
/* While a game runs nothing is shown, so nothing is read. */
void pp_status_pause(int paused);
/* The Wi-Fi icon without the 5 s lag (every device): while PaperPlane's Wi-Fi summary says on (or
 * starting) and not yet connected, the status thread reads only that file every
 * STATUS_WIFI_FAST_MS, for at most STATUS_WIFI_FAST_FOR_MS from when it first saw that state, then
 * goes back to its 5 s readings; off or connected, nothing extra. pp_status_wifi_watch: ppwifi was
 * just asked to bring Wi-Fi back (after a wake with Wi-Fi on, or the Wi-Fi screen's on): read it
 * now and closely for STATUS_WIFI_WATCH_MS even while it still says off, as ppwifi gets going. */
void pp_status_wifi_watch(void);
/* Refresh rate of the panel's native mode in the DTB, in mHz, or 0. From /proc/device-tree,
 * in memory. Read once by the status thread. */
unsigned pp_status_dt_refresh_mhz(void);
/* The same, from a device tree at dt_root ("/proc/device-tree" on the device). */
unsigned pp_dt_refresh_mhz(const char *dt_root);

#endif
