/* netapps.c: the network services' switches as saved on GAMES, and nothing without the services in the image.
 * GPL-2.0-only, see LICENSE. */
#include "netapps.h"
#include "unit.h"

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
	unsetenv("PAPERPLANE_GAMES");
	unsetenv("PP_PPWIFI_CONF");
	unsetenv("PP_PPNET_RUN");
	snprintf(g_dir, sizeof g_dir, "%s", prev);
}
