/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: net_mask (the kernel log after a game on a test boot). */
#include "net_mask.h"
#include "unit.h"

/* The cases of PaperPlane's boot record test (its tests/behaviour/test_diag_shell.py MASK_CASES), the same rules:
 * stand-in values only. */
static const char *const CASES[][2] = {
	{ "ssid=Fake Cafe 5G", "ssid=set" },
	{ "bssid=0a:1b:2c:3d:4e:5f", "bssid=set" },
	{ "connect=ok ms=900 lease_ms=10 ssid_hex=46616b65", "connect=ok ms=900 lease_ms=10 ssid_hex=set" },
	{ "dns=198.51.100.53 192.0.2.1 203.0.113.7", "dns=set <ip> <ip>" },
	{ "udhcpc: dns 192.0.2.1 198.51.100.53", "udhcpc: dns <ip> <ip>" },
	{ "wlan0: Trying to associate with SSID 'Bob's Net'", "wlan0: Trying to associate with SSID '<ssid>'" },
	{ "wlan0: SME: Trying to authenticate with 02:00:00:aa:bb:01 (SSID='Fake Cafe 5G' freq=2437 MHz)",
	  "wlan0: SME: Trying to authenticate with <mac> (SSID '<ssid>' freq=2437 MHz)" },
	{ "CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"Fake \\\"Cafe\\\" 5G\" auth_failures=1 duration=10 reason=WRONG_KEY",
	  "CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"<ssid>\" auth_failures=1 duration=10 reason=WRONG_KEY" },
	{ "usb 1-1: RTL8188FU MAC: 0a:1b:2c:3d:4e:5f", "usb 1-1: RTL8188FU MAC: <mac>" },
	{ "hci0: controller 10-22-33-44-55-66 found", "hci0: controller <mac> found" },
	{ "bluealsad: /org/bluealsa/hci0/dev_10_22_33_44_55_66/a2dpsrc/sink", "bluealsad: /org/bluealsa/hci0/dev_<mac>/a2dpsrc/sink" },
	{ "udhcpc: broadcasting select for 192.0.2.20...", "udhcpc: broadcasting select for <ip>..." },
	{ "udhcpc: lease of 192.0.2.20 obtained from 192.0.2.1, lease time 600",
	  "udhcpc: lease of <ip> obtained from <ip>, lease time 600" },
	{ "wlan0: addr fe80::1234:5678:9abc:def0 and 2001:db8::1, also 2001:0db8:0000:0000:0000:ff00:0042:8329.",
	  "wlan0: addr <ip> and <ip>, also <ip>." },
	{ "dns6 fe80::1 fe80::2", "dns6 <ip> <ip>" },
	{ "lo ::1 mapped ::ffff:192.0.2.9", "lo <ip> mapped ::ffff:<ip>" },
	{ "Wed Dec  2 10:12:13 UTC 2026", "Wed Dec  2 10:12:13 UTC 2026" },
	{ "rtw88_8821cs mmc1:0001:1: Firmware version 24.11.0, H2C version 12",
	  "rtw88_8821cs mmc1:0001:1: Firmware version 24.11.0, H2C version 12" },
	{ "version 1.2.3.4.5 and 4.4.302 and 7.2.0-pp1", "version 1.2.3.4.5 and 4.4.302 and 7.2.0-pp1" },
	{ "[   10.867855] NET: Unregistered PF_BLUETOOTH protocol family",
	  "[   10.867855] NET: Unregistered PF_BLUETOOTH protocol family" },
	{ "std::vector ssid=none ip=none router=-", "std::vector ssid=none ip=none router=-" },
	/* The RK3326 SD tuning cache's word (the card's CID): /proc/cmdline, the kernel's and pstore's copies. */
	{ "console=ttyS2 pp_sdtune=5453505078000c00,1d00ffee5aa5c3d2,00000000fa6e5e71 quiet",
	  "console=ttyS2 pp_sdtune=set quiet" },
	{ "pp_sdtune=5453505078000c00,1d00ffee5aa5c3d2,00000000fa6e5e71", "pp_sdtune=set" },
	{ "<5>[    0.000000] Kernel command line: root=/dev/mmcblk0p2 pp_sdtune=5453505078000c00,1d00ffee5aa5c3d2",
	  "<5>[    0.000000] Kernel command line: root=/dev/mmcblk0p2 pp_sdtune=set" },
	/* The kernel's own pp_sdtune lines (no value), an empty word, and another word ending in it: they stay. */
	{ "[    1.5] pp_sdtune: scan bad_ms=0 slow_bad=0 short=0 phases=12",
	  "[    1.5] pp_sdtune: scan bad_ms=0 slow_bad=0 short=0 phases=12" },
	{ "console=ttyS2 pp_sdtune= quiet", "console=ttyS2 pp_sdtune= quiet" },
	{ "x_pp_sdtune=5a5a", "x_pp_sdtune=5a5a" },
	/* A ScreenScraper request (the scraper never logs one): its account details, the developer's ID too. */
	{ "GET /api2/jeuInfos.php?devid=FakeDevId&devpassword=FakeDevPw&softname=PaperPlane-1.0&output=json&ssid=FakeUser"
	  "&sspassword=Fake%40Pw1&crc=1A2B3C4D",
	  "GET /api2/jeuInfos.php?devid=set&devpassword=set&softname=PaperPlane-1.0&output=json&ssid=set"
	  "&sspassword=set&crc=1A2B3C4D" },
	{ "sspassword=FakePw2 kept", "sspassword=set kept" },
	{ "mydevid=x sspassword= devid=&ssid=", "mydevid=x sspassword= devid=&ssid=" },
	/* The kernel's own lines (the RG SP's and the V4's records). */
	{ "<6>[   12.5] wlan0: authenticate with 02:00:00:aa:bb:01 (local address=0a:1b:2c:3d:4e:5f)",
	  "<6>[   12.5] wlan0: authenticate with <mac> (local address=<mac>)" },
	{ "<6>[    7.0] nintendo 0005:057E:2009.0001: controller MAC = 10:22:33:44:55:66",
	  "<6>[    7.0] nintendo 0005:057E:2009.0001: controller MAC = <mac>" },
};

static void one(const char *in, const char *want)
{
	char out[512];
	size_t n = pp_net_mask(in, strlen(in), out, sizeof out - 1);
	out[n] = 0;
	CHECK_STR(out, want);
}

void test_net_mask(void)
{
	for (size_t i = 0; i < sizeof CASES / sizeof CASES[0]; i++) one(CASES[i][0], CASES[i][1]);
	/* Lines as a log has them: each masked, the newlines kept, a last line without one too. */
	static const char log[] = "a 192.0.2.1\nb 0a:1b:2c:3d:4e:5f\n\nc";
	char out[128];
	size_t n = pp_net_mask(log, strlen(log), out, sizeof out - 1);
	out[n] = 0;
	CHECK_STR(out, "a <ip>\nb <mac>\n\nc");
	/* Room for the first line only: the output ends after it, never in the middle of a line. */
	n = pp_net_mask(log, strlen(log), out, 9);
	out[n] = 0;
	CHECK_STR(out, "a <ip>\n");
	CHECK_EQ(pp_net_mask(log, strlen(log), out, 3), 0);
	/* A name that grows (an empty one): room for it. */
	one("SSID ''", "SSID '<ssid>'");
	/* A line over 2 KiB is cut there; the next line is masked as usual. */
	static char lng[3000 + 16], lout[2048 + 16];
	memset(lng, 'x', 3000);
	memcpy(lng + 3000, "\nb 192.0.2.1", 12);
	n = pp_net_mask(lng, 3012, lout, sizeof lout);
	CHECK_EQ(n, (size_t)2048 + 7);
	CHECK_EQ(lout[2047] == 'x' && lout[2048] == '\n', 1);
	CHECK_EQ(memcmp(lout + 2049, "b <ip>", 6), 0);
}
