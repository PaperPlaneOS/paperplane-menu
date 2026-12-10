/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: device_facts. */
#include "battery.h"
#include "device_facts.h"
#include "wifi.h"
#include "unit.h"

/* The device's facts file (device_facts.h): the built-in values (this build is the V4's), and the
 * parser's strict lines. Then the supplies by their type when PP_RECORD_SUPPLIES is empty. */
void test_device_facts(void)
{
	struct pp_facts f, d;
	pp_facts_default(&d);
	/* The RK3326's built-in values, as the V4's device.json on Linux 7.2, and in force. */
	CHECK_EQ(d.lid, 0);
	CHECK_EQ(d.jack_speaker, 0);
	CHECK_EQ(d.sleep_on_charger, 0);
	CHECK_EQ(d.readahead, 0);
	CHECK_EQ(d.speaker_warmup, 0);
	CHECK_EQ(d.text_menu, 0);       /* off on every device */
	CHECK_EQ(d.wifi, 1);            /* shown on an image with PaperPlane's Wi-Fi, as before */
	CHECK_EQ(d.gpu_modules, 1);     /* "panfrost gpu_sched drm_shmem_helper" */
	CHECK_EQ(d.record_supplies, 1); /* the four fixed files of 7.2 */
	CHECK_EQ(d.text_step, 0);       /* "1" */
	CHECK_EQ(d.sticks, -1);         /* as many as the joypad reports, whatever the built-in device's data */
	CHECK_STR(d.device_name, "A10 Mini V4");
	CHECK(!memcmp(&pp_cap, &d, sizeof d));
	CHECK(!pp_supplies_by_type());

	/* No text, or nothing the menu reads: every value stays. */
	f = d;
	CHECK_EQ(pp_facts_parse("", &f), 0);
	CHECK_EQ(pp_facts_parse("# a comment\n\nPP_DEVICE='a10mini-v4'\nPP_TITLE='A10 MINI V4'\n", &f), 0);
	CHECK(!memcmp(&f, &d, sizeof d));

	/* Each capability on, then off; the RG SP's file's values. */
	static const char *const keys[] = { "PP_CAP_LID", "PP_CAP_JACK_SPEAKER", "PP_CAP_SLEEP_ON_CHARGER", "PP_CAP_READAHEAD",
		                                "PP_CAP_SPEAKER_WARMUP", "PP_CAP_TEXT_MENU", "PP_CAP_WIFI" };
	int *field[] = { &f.lid, &f.jack_speaker, &f.sleep_on_charger, &f.readahead, &f.speaker_warmup, &f.text_menu, &f.wifi };
	for (int i = 0; i < 7; i++) {
		for (int on = 1; on >= 0; on--) {
			char line[64];
			f = d;
			*field[i] = !on;
			snprintf(line, sizeof line, "%s='%d'\n", keys[i], on);
			CHECK_EQ(pp_facts_parse(line, &f), 1);
			CHECK_EQ(*field[i], on);
			*field[i] = *(const int *)((const char *)&d + ((char *)field[i] - (char *)&f));
			CHECK(!memcmp(&f, &d, sizeof d)); /* nothing else moved */
		}
	}
	f = d;
	CHECK_EQ(pp_facts_parse("# Written by tools/build_image.py\nPP_DEVICE='rg-sp'\nPP_CAP_LID='1'\nPP_CAP_JACK_SPEAKER='1'\n"
	                        "PP_CAP_SLEEP_ON_CHARGER='1'\nPP_CAP_READAHEAD='1'\nPP_CAP_SPEAKER_WARMUP='1'\nPP_CAP_TEXT_MENU='0'\n"
	                        "PP_GPU_MODULES='panfrost gpu_sched drm_shmem_helper'\nPP_RECORD_SUPPLIES=''\n", &f), 8);
	CHECK(f.lid && f.jack_speaker && f.sleep_on_charger && f.readahead && f.speaker_warmup && !f.text_menu);
	CHECK_EQ(f.gpu_modules, 1);
	CHECK_EQ(f.record_supplies, 0);
	/* A missing key keeps its value; the last good line of a key wins; a last line with no newline counts. */
	f = d;
	CHECK_EQ(pp_facts_parse("PP_CAP_LID='1'\nPP_CAP_LID='0'\nPP_CAP_READAHEAD='1'", &f), 3);
	CHECK_EQ(f.lid, 0);
	CHECK_EQ(f.readahead, 1);
	CHECK_EQ(f.text_menu, 0);

	/* Malformed lines and bad values: ignored, the value before stays (here the built-in one). */
	static const char *const bad[] = {
		"PP_CAP_LID=1", "PP_CAP_LID=\"1\"", "PP_CAP_LID='1", "PP_CAP_LID=1'", "PP_CAP_LID ='1'", " PP_CAP_LID='1'",
		"PP_CAP_LID='1' ", "PP_CAP_LID='1'\r", "export PP_CAP_LID='1'", "pp_cap_lid='1'", "PP_CAP_LID='1'#x",
		"PP_CAP_LID='2'", "PP_CAP_LID='01'", "PP_CAP_LID=''", "PP_CAP_LID='yes'", "PP_CAP_LID='1''1'", "PP_CAP_LIDX='1'",
		"PP_CAP_LI='1'", "PP_CAP_LID", "PP_CAP_LID=", "PP_CAP_LID='", "PP_GPU_MODULES='Panfrost'", "PP_GPU_MODULES=' panfrost'",
		"PP_GPU_MODULES='panfrost '", "PP_GPU_MODULES='a  b'", "PP_GPU_MODULES='a-b'", "PP_GPU_MODULES='$x'",
		"PP_GPU_MODULES='a b c d e f g h i j k l m n o p q'",
		"PP_GPU_MODULES='aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa'", "PP_RECORD_SUPPLIES='battery'",
		"PP_RECORD_SUPPLIES='battery/'", "PP_RECORD_SUPPLIES='/capacity'", "PP_RECORD_SUPPLIES='battery/Capacity'",
		"PP_RECORD_SUPPLIES='battery/capacity/x'", "PP_RECORD_SUPPLIES='battery/capacity '", "PP_RECORD_SUPPLIES='bat tery/capacity'",
	};
	for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
		char text[200];
		snprintf(text, sizeof text, "%s\n", bad[i]);
		f = d;
		f.gpu_modules = 7; /* neither 0 nor 1: any write would show */
		CHECK_EQ(pp_facts_parse(text, &f), 0);
		CHECK_EQ(f.lid, 0);
		CHECK_EQ(f.gpu_modules, 7);
		CHECK_EQ(f.record_supplies, 1);
	}
	/* A bad line among good ones changes only itself. */
	f = d;
	CHECK_EQ(pp_facts_parse("PP_CAP_TEXT_MENU='1'\nPP_CAP_TEXT_MENU='x'\ngarbage\nPP_CAP_LID='1'\n", &f), 2);
	CHECK_EQ(f.text_menu, 1);
	CHECK_EQ(f.lid, 1);
	/* The patterns' limits: 16 words of 40, a supply's entry of 40 and file of 32. */
	f = d;
	CHECK_EQ(pp_facts_parse("PP_GPU_MODULES='a b c d e f g h i j k l m n o p'\n", &f), 1);
	CHECK_EQ(f.gpu_modules, 1);
	CHECK_EQ(pp_facts_parse("PP_GPU_MODULES=''\n", &f), 1);
	CHECK_EQ(f.gpu_modules, 0);
	CHECK_EQ(pp_facts_parse("PP_GPU_MODULES='aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa'\n", &f), 1);
	CHECK_EQ(pp_facts_parse("PP_RECORD_SUPPLIES='axp20x-usb/online Ab.c:d_e-f/voltage_now'\n", &f), 1);
	CHECK_EQ(f.record_supplies, 1);
	CHECK_EQ(pp_facts_parse("PP_RECORD_SUPPLIES='aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa/bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb'\n", &f), 1);
	CHECK_EQ(pp_facts_parse("PP_RECORD_SUPPLIES='aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa/b'\n", &f), 0);
	CHECK_EQ(pp_facts_parse("PP_RECORD_SUPPLIES='a/bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb'\n", &f), 0);
	CHECK_EQ(pp_facts_parse("PP_RECORD_SUPPLIES=''\n", &f), 1);
	CHECK_EQ(f.record_supplies, 0);

	/* PaperPlane text size step: 1, 2 or 3 (index 0, 1, 2), nothing else. */
	f = d;
	CHECK_EQ(pp_facts_parse("PP_TEXT_SIZE='2'\n", &f), 1);
	CHECK_EQ(f.text_step, 1);
	CHECK_EQ(pp_facts_parse("PP_TEXT_SIZE='3'\n", &f), 1);
	CHECK_EQ(f.text_step, 2);
	CHECK_EQ(pp_facts_parse("PP_TEXT_SIZE='1'\n", &f), 1);
	CHECK_EQ(f.text_step, 0);
	static const char *const bad_size[] = { "PP_TEXT_SIZE='large'", "PP_TEXT_SIZE=''", "PP_TEXT_SIZE='0'", "PP_TEXT_SIZE='4'",
	                                        "PP_TEXT_SIZE='1 '", "PP_TEXT_SIZE='12'", "PP_TEXT_SIZE=2", "PP_TEXT_SIZE='normal'" };
	for (size_t i = 0; i < sizeof bad_size / sizeof bad_size[0]; i++) {
		char text[64];
		snprintf(text, sizeof text, "%s\n", bad_size[i]);
		f = d;
		f.text_step = 1;
		CHECK_EQ(pp_facts_parse(text, &f), 0);
		CHECK_EQ(f.text_step, 1);
	}
	CHECK_EQ(pp_facts_parse("PP_TEXT_SIZE='2'\nPP_TEXT_SIZE='1'\n", &f), 2);
	CHECK_EQ(f.text_step, 0);

	/* The analog sticks: 0 to 4; "" (no value in the device data) and anything else leave the value. */
	f = d;
	for (int n = 0; n <= 4; n++) {
		char text[32];
		snprintf(text, sizeof text, "PP_CAP_STICKS='%d'\n", n);
		CHECK_EQ(pp_facts_parse(text, &f), 1);
		CHECK_EQ(f.sticks, n);
	}
	static const char *const bad_sticks[] = { "PP_CAP_STICKS=''", "PP_CAP_STICKS='5'", "PP_CAP_STICKS='-1'",
	                                          "PP_CAP_STICKS='01'", "PP_CAP_STICKS='one'", "PP_CAP_STICKS=1" };
	for (size_t i = 0; i < sizeof bad_sticks / sizeof bad_sticks[0]; i++) {
		char text[64];
		snprintf(text, sizeof text, "%s\n", bad_sticks[i]);
		f = d;
		CHECK_EQ(pp_facts_parse(text, &f), 0);
		CHECK_EQ(f.sticks, -1);
	}

	/* The device's name (Settings > About): [A-Za-z0-9][A-Za-z0-9 .+-]{0,39}, nothing else. */
	f = d;
	CHECK_EQ(pp_facts_parse("PP_DEVICE_NAME='Anbernic RG SP'\n", &f), 1);
	CHECK_STR(f.device_name, "Anbernic RG SP");
	CHECK_EQ(pp_facts_parse("PP_DEVICE_NAME='A 0123456789012345678901234567890123456X'\n", &f), 1);
	CHECK_EQ((int)strlen(f.device_name), 40);
	static const char *const bad_name[] = { "PP_DEVICE_NAME=''", "PP_DEVICE_NAME=' RG'", "PP_DEVICE_NAME='-RG'",
	                                        "PP_DEVICE_NAME='A 0123456789012345678901234567890123456XY'", "PP_DEVICE_NAME='RG/SP'",
	                                        "PP_DEVICE_NAME='RG_SP'", "PP_DEVICE_NAME=RG" };
	for (size_t i = 0; i < sizeof bad_name / sizeof bad_name[0]; i++) {
		char text[96];
		snprintf(text, sizeof text, "%s\n", bad_name[i]);
		f = d;
		CHECK_EQ(pp_facts_parse(text, &f), 0);
		CHECK_STR(f.device_name, "A10 Mini V4");
	}

	/* The device's own gamepad's name: [A-Za-z0-9_][A-Za-z0-9 _.,:+-]{0,63}; empty or anything else keeps the
	 * built-in one. */
	CHECK_STR(d.joypad, "GO-Super Gamepad");
	f = d;
	CHECK_EQ(pp_facts_parse("PP_INPUT_JOYPAD='H700 Gamepad'\n", &f), 1);
	CHECK_STR(f.joypad, "H700 Gamepad");
	CHECK_EQ(pp_facts_parse("PP_INPUT_JOYPAD='gpio-keys-gamepad'\n", &f), 1);
	CHECK_STR(f.joypad, "gpio-keys-gamepad");
	CHECK_EQ(pp_facts_parse("PP_INPUT_JOYPAD='_0123456789012345678901234567890123456789012345678901234567890:X'\n", &f), 1);
	CHECK_EQ((int)strlen(f.joypad), 64);
	static const char *const bad_pad[] = { "PP_INPUT_JOYPAD=''", "PP_INPUT_JOYPAD=' pad'", "PP_INPUT_JOYPAD='-pad'",
	                                       "PP_INPUT_JOYPAD='_0123456789012345678901234567890123456789012345678901234567890:XY'",
	                                       "PP_INPUT_JOYPAD='pad/1'", "PP_INPUT_JOYPAD='pad(1)'", "PP_INPUT_JOYPAD=pad" };
	for (size_t i = 0; i < sizeof bad_pad / sizeof bad_pad[0]; i++) {
		char text[128];
		snprintf(text, sizeof text, "%s\n", bad_pad[i]);
		f = d;
		CHECK_EQ(pp_facts_parse(text, &f), 0);
		CHECK_STR(f.joypad, "GO-Super Gamepad");
	}

	/* The supplies by their type (the RG SP's way) when the fact gives none: the battery and a USB
	 * supply found by their type files, under any name. The fixed names are not read then. */
	char dir[300], prev[256];
	snprintf(prev, sizeof prev, "%s", g_dir);
	snprintf(g_dir, sizeof g_dir, "/tmp/pp-unit-facts-%d", (int)getpid());
	mkdir(g_dir, 0755);
	puts_("class/power_supply/axp-bat/type", "Battery\n");
	puts_("class/power_supply/axp-bat/capacity", "42\n");
	puts_("class/power_supply/axp-bat/status", "Charging\n");
	puts_("class/power_supply/axp-bat/voltage_now", "3900000\n");
	puts_("class/power_supply/axp-usb/type", "USB\n");
	puts_("class/power_supply/axp-usb/online", "1\n");
	puts_("class/power_supply/battery/capacity", "99\n"); /* the V4's names, no type: not read */
	struct pp_battery b;
	pp_battery_read(g_dir, &b);
	CHECK_EQ(b.percent, 99); /* the built-in fixed names first */
	setenv("PP_SYSFS", g_dir, 1);
	pp_cap.record_supplies = 0;
	CHECK(pp_supplies_by_type());
	pp_battery_read(g_dir, &b);
	CHECK(b.valid);
	CHECK_EQ(b.percent, 42);
	CHECK_EQ(b.status, BAT_CHARGING);
	CHECK_EQ(b.mv, 3900);
	CHECK_EQ(b.usb, 1);
	CHECK_EQ(b.ac, -1); /* no Mains */
	pp_cap = d;
	unsetenv("PP_SYSFS");
	snprintf(dir, sizeof dir, "rm -rf '%s'", g_dir);
	if (system(dir) != 0) fprintf(stderr, "cleanup failed\n");
	snprintf(g_dir, sizeof g_dir, "%s", prev);
}

/* pp_screen=WxH (pp.h pp_panel_parse): the panel's size before the display opens; anything else is refused and
 * sets nothing. Then PP_CAP_WIFI 0: no Wi-Fi whatever the image holds (wifi.h pp_wifi_available). */
void test_panel_and_wifi_fact(void)
{
	CHECK_EQ(pp_panel.w, 0); /* no size assumed until main sets it (the word, or the host's stand-in) */
	CHECK_EQ(pp_panel.h, 0);
	static const struct { const char *s; int w, h; } good[] = {
		{ "640x480", 640, 480 }, { "720x540", 720, 540 }, { "320x240", 320, 240 }, { "4096x4096", 4096, 4096 },
		{ "1024x768", 1024, 768 }, { "480x640", 480, 640 },
	};
	for (size_t i = 0; i < sizeof good / sizeof good[0]; i++) {
		int w = -1, h = -1;
		CHECK_EQ(pp_panel_parse(good[i].s, &w, &h), 0);
		CHECK_EQ(w, good[i].w);
		CHECK_EQ(h, good[i].h);
	}
	static const char *const bad[] = { "", "x", "640", "640x", "x480", "640X480", "640*480", "640x480 ", " 640x480",
		                               "640x480x", "0640x480", "640x0480", "-640x480", "+640x480", "640x-480",
		                               "319x480", "640x239", "4097x480", "640x4097", "10000x480", "640x10000",
		                               "0x0", "640x480p", "640,480", "6 40x480", "640x48O" };
	for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
		int w = 7, h = 9;
		CHECK_EQ(pp_panel_parse(bad[i], &w, &h), -1);
		if (w != 7 || h != 9) fprintf(stderr, "pp_panel_parse(\"%s\") set the size\n", bad[i]);
		CHECK(w == 7 && h == 9);
	}

	/* The Wi-Fi fact: 0 hides Wi-Fi on an image that has it; 1 (built in) shows it there, as before. */
	char conf[300];
	snprintf(conf, sizeof conf, "/tmp/pp-unit-wifi-%d.conf", (int)getpid());
	FILE *fh = fopen(conf, "w");
	CHECK(fh != NULL);
	if (fh) fclose(fh);
	setenv("PP_PPWIFI_CONF", conf, 1);
	struct pp_facts keep = pp_cap;
	CHECK_EQ(pp_facts_parse("PP_CAP_WIFI='0'\n", &pp_cap), 1);
	CHECK_EQ(pp_wifi_available(), 0);
	CHECK_EQ(pp_time_auto_available(), 0);
	pp_cap = keep;
	CHECK_EQ(pp_wifi_available(), 1);
	CHECK_EQ(pp_facts_parse("PP_CAP_WIFI='0'\n", &pp_cap), 1);
	CHECK_EQ(pp_wifi_available(), 0); /* after an earlier answer too */
	pp_cap = keep;
	unsetenv("PP_PPWIFI_CONF");
	unlink(conf);
}
