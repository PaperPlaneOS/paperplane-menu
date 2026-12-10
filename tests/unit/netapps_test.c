/* SPDX-License-Identifier: GPL-3.0-or-later */
/* netapps.c: the network services' switches as saved on GAMES, and nothing without the services in the image. */
#include "netapps.h"
#include "unit.h"

/* ppsync's screen file: its lines, records cut or left out, the offers and the devices that ask in order. */
static void test_sync_screen(void)
{
	static struct pp_sync_screen s;
	char long_id[PP_SYNC_ID + 8];
	memset(long_id, 'x', sizeof long_id - 1);
	long_id[sizeof long_id - 1] = 0;
	char text[4096];
	snprintf(text, sizeof text,
	         "pid=58\nme=ME-ID\nname=paperplane-rg-sp\nuser=paperplane\ndefault_password=1\nstatus=syncing\n"
	         "folder\tpaperplane-saves\t1\tSaves\tSaves\n"
	         "folder\tpc-roms\t0\tRoms _GBA_\tRoms \"GBA\" <x>=y\n"
	         "folder\t%s\t1\tToo\tToo long an ID\n"
	         "offer\tf2\tDEV1\tzeta\tMacBook\n"
	         "offer\tf1\tDEV1\tAlpha\tMacBook\n"
	         "offer\tf3\n"
	         "device\tDEV1\t1\tMacBook\n"
	         "device\tDEV2\t0\tRG34XX\n"
	         "asking\tDEV4\tpixel 8\n"
	         "asking\tDEV3\tAndroid\n"
	         "bogus line\n",
	         long_id);
	CHECK_EQ(pp_sync_parse_screen(text, strlen(text), &s), 0);
	CHECK_EQ(s.valid, 1);
	CHECK_EQ(s.pid, 58);
	CHECK_STR(s.me, "ME-ID");
	CHECK_STR(s.name, "paperplane-rg-sp");
	CHECK_STR(s.user, "paperplane");
	CHECK_EQ(s.default_password, 1);
	CHECK_EQ(s.status, PP_SYNC_SYNCING);
	CHECK_EQ(s.nfolders, 2); /* the one with an ID too long to keep is left out, never cut */
	CHECK_STR(s.folders[0].id, "paperplane-saves");
	CHECK_EQ(s.folders[0].on, 1);
	CHECK_STR(s.folders[1].path, "Roms _GBA_");
	CHECK_STR(s.folders[1].label, "Roms \"GBA\" <x>=y"); /* an = in a record is the record's */
	CHECK_EQ(s.folders[1].on, 0);
	CHECK_EQ(s.noffers, 2); /* the one without its device is left out */
	CHECK_STR(s.offers[0].label, "Alpha");
	CHECK_STR(s.offers[0].folder, "f1");
	CHECK_STR(s.offers[1].from, "MacBook");
	CHECK_EQ(s.ndevices, 2);
	CHECK_EQ(s.devices[0].connected, 1);
	CHECK_STR(s.devices[1].name, "RG34XX");
	CHECK_EQ(s.nasking, 2);
	CHECK_STR(s.asking[0].name, "Android");
	CHECK_STR(s.asking[1].id, "DEV4");
	/* Each status word; no pid or no ID: not a screen file of a running Syncthing. */
	static const char *const words[] = { "nodevices", "notconnected", "uptodate", "other" };
	static const int want[] = { PP_SYNC_NODEVICES, PP_SYNC_NOTCONNECTED, PP_SYNC_UPTODATE, PP_SYNC_UNKNOWN };
	for (int i = 0; i < 4; i++) {
		snprintf(text, sizeof text, "pid=1\nme=A\nstatus=%s\n", words[i]);
		CHECK_EQ(pp_sync_parse_screen(text, strlen(text), &s), 0);
		CHECK_EQ(s.status, want[i]);
		CHECK_EQ(s.default_password, 0); /* no line: the password was changed */
	}
	snprintf(text, sizeof text, "me=A\nstatus=uptodate\n");
	CHECK_EQ(pp_sync_parse_screen(text, strlen(text), &s), -1);
	CHECK_EQ(s.valid, 0);
	CHECK_EQ(pp_sync_parse_screen("", 0, &s), -1);
}

void test_netapps(void)
{
	char prev[256];
	snprintf(prev, sizeof prev, "%s", g_dir);
	snprintf(g_dir, sizeof g_dir, "/tmp/pp-unit-netapps-%d", (int)getpid());
	mkdir(g_dir, 0755);
	setenv("PAPERPLANE_GAMES", g_dir, 1);
	/* Off by default: no file, an empty one, anything but 1. */
	CHECK_EQ(pp_netapp_read(PP_NET_TAILSCALE), 0);
	CHECK_EQ(pp_netapp_read(PP_NET_SYNCTHING), 0);
	puts_("PaperPlane/tailscale/enabled", "1\n");
	puts_("PaperPlane/sync/enabled", "0\n");
	CHECK_EQ(pp_netapp_read(PP_NET_TAILSCALE), 1);
	CHECK_EQ(pp_netapp_read(PP_NET_SYNCTHING), 0);
	puts_("PaperPlane/sync/enabled", "");
	CHECK_EQ(pp_netapp_read(PP_NET_SYNCTHING), 0);
	puts_("PaperPlane/sync/enabled", "1");
	CHECK_EQ(pp_netapp_read(PP_NET_SYNCTHING), 1);
	CHECK_EQ(pp_netapp_read(PP_NET_COUNT), 0);
	/* An image without the services (no Wi-Fi's device.conf here): never available, nothing started, no hold. */
	setenv("PP_PPWIFI_CONF", "/nonexistent/device.conf", 1);
	setenv("PP_PPNET_RUN", g_dir, 1);
	CHECK_EQ(pp_netapp_available(PP_NET_TAILSCALE), 0);
	CHECK_EQ(pp_netapp_available(PP_NET_SYNCTHING), 0);
	CHECK_EQ(pp_netapp_set(PP_NET_SYNCTHING, 1), -1);
	CHECK_EQ(pp_sync_now(), -1);
	pp_netapps_hold();
	char held[300];
	snprintf(held, sizeof held, "%s/held", g_dir);
	CHECK(access(held, F_OK) != 0);
	pp_netapps_release();
	CHECK_EQ(pp_netapp_command(PP_NET_TAILSCALE, "refresh", NULL, NULL, NULL), -1);
	CHECK_EQ(pp_netapp_done(-1), 1);
	struct pp_ts_status ts;
	pp_ts_read(&ts);
	CHECK_EQ(ts.state, PP_NS_OFF);
	unsetenv("PAPERPLANE_GAMES");
	unsetenv("PP_PPWIFI_CONF");
	unsetenv("PP_PPNET_RUN");
	snprintf(g_dir, sizeof g_dir, "%s", prev);
	test_sync_screen();
}
