/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: wifi. */
#include "wifi.h"
#include "unit.h"

void test_wifi_parse(void)
{
	struct pp_wifi_summary w;
	struct pp_ssid id, id2;
	char hex[2 * PP_SSID_MAX + 1];
	const char *t = "gen=12345\nwifi=on\nlink=COMPLETED\nssid_hex=4361666520e2989520\nip=192.0.2.20/24\nconnected=1\n"
	                "scan=done\nscan_count=7\nconnect=failed\nconnect_ssid_hex=6162\nconnect_reason=wrong_password\nfuture=1\n";
	pp_wifi_parse_summary(t, strlen(t), &w);
	CHECK_EQ(w.valid, 1); CHECK_STR(w.gen, "12345"); CHECK_EQ(w.wifi, WIFI_ON); CHECK_STR(w.link, "COMPLETED");
	CHECK_EQ(w.ssid.len, 9); CHECK(!memcmp(w.ssid.b, "Cafe \xe2\x98\x95 ", 9));
	CHECK_STR(w.ip, "192.0.2.20/24"); CHECK_EQ(w.connected, 1);
	CHECK_EQ(w.scan, SCAN_DONE); CHECK_EQ(w.scan_count, 7);
	CHECK_EQ(w.connect, CONN_FAILED); CHECK_EQ(w.connect_ssid.len, 2); CHECK_STR(w.reason, "wrong_password");
	CHECK_EQ(pp_wifi_icon_for(&w), ICON_CONNECTED);
	/* Not on: nothing connected, whatever a line says. */
	t = "wifi=stopping\nconnected=1\nip=192.0.2.20/24\nssid_hex=41\n";
	pp_wifi_parse_summary(t, strlen(t), &w);
	CHECK_EQ(w.wifi, WIFI_STOPPING); CHECK_EQ(w.connected, 0); CHECK_EQ(w.ssid.len, 0); CHECK_STR(w.ip, "");
	CHECK_EQ(pp_wifi_icon_for(&w), ICON_ON);
	t = "wifi=on\nconnected=0\nlink=SCANNING";
	pp_wifi_parse_summary(t, strlen(t), &w);
	CHECK_EQ(pp_wifi_icon_for(&w), ICON_ON);
	t = "wifi=off\n";
	pp_wifi_parse_summary(t, strlen(t), &w);
	CHECK_EQ(pp_wifi_icon_for(&w), ICON_NONE);
	t = "wifi=stuck\n";
	pp_wifi_parse_summary(t, strlen(t), &w);
	CHECK_EQ(w.wifi, WIFI_STUCK); CHECK_EQ(pp_wifi_icon_for(&w), ICON_NONE);
	memset(&w, 0, sizeof w); /* no file: Wi-Fi not used this boot */
	CHECK_EQ(pp_wifi_icon_for(&w), ICON_NONE);
	t = "wifi=bogus\nscan_count=12x\nconnect=maybe\n=x\nnoequals\n";
	pp_wifi_parse_summary(t, strlen(t), &w);
	CHECK_EQ(w.wifi, WIFI_OFF); CHECK_EQ(w.scan_count, 0); CHECK_EQ(w.connect, CONN_IDLE);

	/* Names as hex, any bytes. */
	CHECK_EQ(pp_ssid_from_hex("00ff0a", 6, &id), 0); CHECK_EQ(id.len, 3); CHECK_EQ(id.b[1], 0xff);
	pp_ssid_hex(&id, hex); CHECK_STR(hex, "00ff0a");
	CHECK_EQ(pp_ssid_from_hex("ABcd", 4, &id), 0); pp_ssid_hex(&id, hex); CHECK_STR(hex, "abcd");
	CHECK_EQ(pp_ssid_from_hex("", 0, &id), -1);
	CHECK_EQ(pp_ssid_from_hex("abc", 3, &id), -1);
	CHECK_EQ(pp_ssid_from_hex("zz", 2, &id), -1);
	CHECK_EQ(pp_ssid_from_hex("0000000000000000000000000000000000000000000000000000000000000000", 64, &id), 0);
	CHECK_EQ(id.len, 32); CHECK(pp_ssid_hidden(&id));
	CHECK_EQ(pp_ssid_from_hex("000000000000000000000000000000000000000000000000000000000000000000", 66, &id), -1);

	/* printf_encode undone. */
	const char *e = "Caf\\xc3\\xa9 \\\"q\\\" \\\\ \\t\\n\\r\\e";
	CHECK_EQ(pp_ssid_unescape(e, strlen(e), &id), 0);
	CHECK_EQ(id.len, 16); CHECK(!memcmp(id.b, "Caf\xc3\xa9 \"q\" \\ \t\n\r\033", 16));
	CHECK_EQ(pp_ssid_unescape("a\\q", 3, &id), -1);
	CHECK_EQ(pp_ssid_unescape("a\\x4", 4, &id), -1);
	CHECK_EQ(pp_ssid_unescape("a\\", 2, &id), -1);
	CHECK_EQ(pp_ssid_unescape("abcdefghijklmnopqrstuvwxyz0123456", 33, &id), -1);
	CHECK_EQ(pp_ssid_unescape("", 0, &id), 0); CHECK(pp_ssid_hidden(&id));

	/* Security from the flags, wpa_supplicant 2.12's format. */
	CHECK_EQ(pp_wifi_security("[ESS]"), SEC_OPEN);
	CHECK_EQ(pp_wifi_security(""), SEC_OPEN);
	CHECK_EQ(pp_wifi_security("[WPA2-PSK-CCMP][ESS]"), SEC_PSK);
	CHECK_EQ(pp_wifi_security("[WPA-PSK-TKIP][WPA2-PSK-CCMP][WPS][ESS]"), SEC_PSK);
	CHECK_EQ(pp_wifi_security("[WPA2-PSK+SAE-CCMP][SAE-H2E][ESS]"), SEC_PSK); /* WPA3 transition: PSK works */
	CHECK_EQ(pp_wifi_security("[WPA2-SAE-CCMP][SAE-H2E][ESS]"), SEC_SAE_ONLY);
	CHECK_EQ(pp_wifi_security("[WPA2-SAE+SAE-EXT-KEY-CCMP][ESS]"), SEC_SAE_ONLY);
	CHECK_EQ(pp_wifi_security("[WPA2-FT/SAE-CCMP][ESS]"), SEC_SAE_ONLY);
	CHECK_EQ(pp_wifi_security("[WPA2-PSK-SHA256-CCMP][ESS]"), SEC_PSK);
	CHECK_EQ(pp_wifi_security("[WPA2-EAP-CCMP][ESS]"), SEC_EAP);
	CHECK_EQ(pp_wifi_security("[WEP][ESS]"), SEC_WEP);
	CHECK_EQ(pp_wifi_security("[WPA2-OWE-CCMP][ESS]"), SEC_OTHER);
	CHECK_EQ(pp_wifi_security("[OWE-TRANS-OPEN][ESS]"), SEC_OPEN);
	CHECK_EQ(pp_wifi_bars(-40), 4); CHECK_EQ(pp_wifi_bars(-55), 4); CHECK_EQ(pp_wifi_bars(-56), 3);
	CHECK_EQ(pp_wifi_bars(-70), 2); CHECK_EQ(pp_wifi_bars(-80), 1); CHECK_EQ(pp_wifi_bars(-95), 0);

	/* The list: one row per name at its strongest, strongest first, hidden left out. */
	struct pp_wifi_net n[PP_WIFI_NETS];
	const char *scan =
		"02:00:00:00:00:01\t2412\t-70\t[WPA2-PSK-CCMP][ESS]\tHome\n"
		"02:00:00:00:00:02\t2437\t-45\t[WPA2-PSK-CCMP][ESS]\tHome\n"
		"02:00:00:00:00:03\t2462\t-60\t[ESS]\tCaf\\xc3\\xa9\\tFree\n"
		"02:00:00:00:00:04\t2412\t-30\t[WPA2-PSK-CCMP][ESS]\t\n"
		"02:00:00:00:00:05\t2412\t-31\t[ESS]\t\\x00\\x00\n"
		"02:00:00:00:00:06\t5180\t-80\t[WPA2-SAE-CCMP][ESS]\tNew \\\"3\\\"\n"
		"garbage line\n"
		"02:00:00:00:00:07\t2412\t-50\t[ESS]\tbad\\q\n"
		"02:00:00:00:00:08\t2412\tx\t[ESS]\tNoSignal";
	const char *saved = "486f6d65\n4E6577205c\nnothex\n";
	int k = pp_wifi_parse_networks(scan, strlen(scan), saved, strlen(saved), n, PP_WIFI_NETS);
	CHECK_EQ(k, 4);
	CHECK_EQ(n[0].ssid.len, 4); CHECK(!memcmp(n[0].ssid.b, "Home", 4)); CHECK_EQ(n[0].signal, -45);
	CHECK_EQ(n[0].sec, SEC_PSK); CHECK_EQ(n[0].saved, 1);
	CHECK_EQ(n[1].ssid.len, 10); CHECK(!memcmp(n[1].ssid.b, "Caf\xc3\xa9\tFree", 10)); CHECK_EQ(n[1].sec, SEC_OPEN);
	CHECK_EQ(n[1].saved, 0);
	CHECK(!memcmp(n[2].ssid.b, "New \"3\"", 7)); CHECK_EQ(n[2].sec, SEC_SAE_ONLY); CHECK_EQ(n[2].signal, -80);
	CHECK(!memcmp(n[3].ssid.b, "NoSignal", 8)); CHECK_EQ(n[3].signal, -100);
	/* Full: the weakest makes room for a stronger one. */
	k = pp_wifi_parse_networks(scan, strlen(scan), "", 0, n, 2);
	CHECK_EQ(k, 2); CHECK_EQ(n[0].signal, -45); CHECK_EQ(n[1].signal, -60);
	id2 = n[0].ssid;
	CHECK(pp_ssid_eq(&id2, &n[0].ssid)); CHECK(!pp_ssid_eq(&id2, &n[1].ssid));
	CHECK_EQ(pp_wifi_parse_networks("", 0, "", 0, n, PP_WIFI_NETS), 0);
}
