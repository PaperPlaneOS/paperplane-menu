/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: battery. */
#include "battery.h"
#include "unit.h"

void test_battery(void)
{
	struct pp_battery b, c;
	snprintf(g_dir, sizeof g_dir, "/tmp/pp-unit-%d", (int)getpid());
	mkdir(g_dir, 0755);

	/* Nothing there. */
	pp_battery_read(g_dir, &b);
	CHECK(!b.valid);
	CHECK_EQ(b.status, BAT_UNKNOWN);
	CHECK_EQ(b.ac, -1);
	CHECK(!pp_battery_plugged(&b));

	/* As Linux 7.2 gives it (battery and rk817-charger, no AC supply): discharging. */
	puts_("class/power_supply/battery/capacity", "99\n");
	puts_("class/power_supply/battery/status", "Discharging\n");
	puts_("class/power_supply/battery/voltage_avg", "3987000\n");
	puts_("class/power_supply/rk817-charger/online", "0\n");
	pp_battery_read(g_dir, &b);
	CHECK(b.valid);
	CHECK_EQ(b.percent, 99);
	CHECK_EQ(b.status, BAT_DISCHARGING);
	CHECK_EQ(b.mv, 3987);
	CHECK_EQ(b.ac, -1); /* no AC file on this kernel */
	CHECK_EQ(b.usb, 0);
	CHECK(!pp_battery_plugged(&b));

	/* On the charger: Charging with rk817-charger/online=1. */
	puts_("class/power_supply/battery/status", "Charging\n");
	puts_("class/power_supply/rk817-charger/online", "1\n");
	pp_battery_read(g_dir, &c);
	CHECK_EQ(c.status, BAT_CHARGING);
	CHECK(pp_battery_plugged(&c));
	CHECK(!pp_battery_same(&b, &c));
	CHECK_STR(pp_battery_status_name(c.status), "charging");

	/* Full, or only the charger online, still counts as plugged in. */
	puts_("class/power_supply/battery/status", "Full\n");
	puts_("class/power_supply/rk817-charger/online", "0\n");
	pp_battery_read(g_dir, &c);
	CHECK_EQ(c.status, BAT_FULL);
	CHECK(pp_battery_plugged(&c));
	puts_("class/power_supply/battery/status", "Not charging\n");
	puts_("class/power_supply/rk817-charger/online", "1\n");
	pp_battery_read(g_dir, &c);
	CHECK_EQ(c.status, BAT_NOT_CHARGING);
	CHECK(pp_battery_plugged(&c));
	/* On the V4: plugged in while running, "Not charging" and the charger's online
	 * still 0 (7.2's plug-in interrupt never fires). The driver gives "Not charging" only with the battery's current
	 * at zero or above (rk817_charger.c:447-454): on the charger, without the bolt (ui.c draws it for Charging). */
	puts_("class/power_supply/rk817-charger/online", "0\n");
	puts_("class/power_supply/battery/voltage_avg", "4015000\n");
	pp_battery_read(g_dir, &c);
	CHECK_EQ(c.status, BAT_NOT_CHARGING);
	CHECK_EQ(c.usb, 0);
	CHECK(pp_battery_plugged(&c));
	CHECK(!pp_battery_same(&b, &c));
	puts_("class/power_supply/battery/voltage_avg", "3987000\n");

	/* Voltage alone changing is not a change on screen. */
	puts_("class/power_supply/battery/status", "Discharging\n");
	puts_("class/power_supply/rk817-charger/online", "0\n");
	puts_("class/power_supply/battery/voltage_avg", "3900000\n");
	pp_battery_read(g_dir, &c);
	CHECK(pp_battery_same(&b, &c));

	/* Garbage. */
	puts_("class/power_supply/battery/capacity", "lots\n");
	pp_battery_read(g_dir, &c);
	CHECK(!c.valid);
	puts_("class/power_supply/battery/capacity", "140\n");
	pp_battery_read(g_dir, &c);
	CHECK(!c.valid);
	puts_("class/power_supply/battery/capacity", "0\n");
	pp_battery_read(g_dir, &c);
	CHECK(c.valid);
	CHECK_EQ(c.percent, 0);

	/* The panel's mode from the device tree: the two DTBs' native timings (dtc). */
	const char *t = "dsi@ff450000/panel@0/display-timings";
	char rel[256];
	snprintf(rel, sizeof rel, "dt/%s/native-mode", t); be32(rel, 0x9f);
	const char *names[] = { "hactive", "hfront-porch", "hsync-len", "hback-porch", "vactive", "vfront-porch",
	                        "vsync-len", "vback-porch" };
	const uint32_t orig[] = { 720, 32, 40, 32, 540, 10, 20, 20 };
	const uint32_t adj[] = { 720, 32, 40, 32, 540, 10, 20, 38 };
	for (int i = 0; i < 8; i++) {
		snprintf(rel, sizeof rel, "dt/%s/original/%s", t, names[i]); be32(rel, orig[i]);
		snprintf(rel, sizeof rel, "dt/%s/adjust/%s", t, names[i]); be32(rel, adj[i]);
	}
	snprintf(rel, sizeof rel, "dt/%s/original/phandle", t); be32(rel, 0x9f);
	snprintf(rel, sizeof rel, "dt/%s/adjust/phandle", t); be32(rel, 0x10d);
	snprintf(rel, sizeof rel, "dt/%s/adjust/clock-frequency", t); be32(rel, 0x1c9c380);
	char dt[300];
	snprintf(dt, sizeof dt, "%s/dt", g_dir);
	snprintf(rel, sizeof rel, "dt/%s/original/clock-frequency", t); be32(rel, 0x1bd17c0); /* 60 Hz DTB */
	CHECK_EQ(pp_dt_refresh_mhz(dt), 60000);
	snprintf(rel, sizeof rel, "dt/%s/original/clock-frequency", t); be32(rel, 0x1c9c380); /* stock */
	CHECK_EQ(pp_dt_refresh_mhz(dt), 61708);
	CHECK_EQ(pp_dt_refresh_mhz("/nonexistent"), 0);

	char cmd[300];
	snprintf(cmd, sizeof cmd, "rm -rf '%s'", g_dir);
	if (system(cmd) != 0) fprintf(stderr, "cleanup failed\n");
}
