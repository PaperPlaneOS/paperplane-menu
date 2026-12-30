/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: settings. */
#include "gamepic.h"
#include "listing.h"
#include "idle.h"
#include "lang.h"
#include "cellfont.h"
#include "emulators.h"
#include "settings.h"
#include "systems.h"
#include "theme.h"
#include "tz.h"
#include "unit.h"

void test_settings(void)
{
	struct pp_settings s, t;
	char buf[512], v[64];
	pp_settings_defaults(&s);
	CHECK_EQ(s.volume, 14);
	CHECK_EQ(s.bt_volume, 10);           /* Bluetooth audio: 10 of 20 at first */
	CHECK_EQ(s.brightness, 7);
	CHECK_EQ(s.screen_off_s, 300);
	CHECK_EQ(s.sleep_after_s, 60);
	CHECK_EQ(s.sleep_poweroff_s, 900);   /* Power off delay: 15 m */
	CHECK_EQ(s.power_button, PWR_OFF_NOW);

	/* The first file format (volume and brightness only) still reads. */
	parse(&s, "volume=0\nbrightness=3\n");
	CHECK_EQ(s.volume, 0);
	CHECK_EQ(s.brightness, 3);
	CHECK_EQ(s.screen_off_s, 300);

	/* Round trip, with Never on the screen-off and power-off timers (the sleep has none). */
	s.screen_off_s = 60; s.sleep_after_s = 900; s.sleep_poweroff_s = 0; s.power_button = PWR_OFF_NOW;
	s.clock = CLOCK_12; s.time_zone = pp_zone_find("Asia/Kolkata");
	int n = pp_settings_format(&s, buf, sizeof buf);
	CHECK_STR(buf, "volume=0\nbrightness=3\nscreen_off_s=60\nsleep_after_s=900\nsleep_poweroff_s=0\npower_button=off\n"
	               "clock=12\ntime_zone=Asia/Kolkata\ngame_video=on\ngame_video_audio=on\ntheme=hangar-list\n"
	               "background=theme\naccent=theme\nfont=theme\ntext_size=normal\nresume_game=on\ngame_switcher=on\nbutton_sounds=on\n"
	               "language=en\nscreensaver_s=120\nscreensaver_sound=0\nbt_volume=10\nupdate_channel=stable\nfocus=off\nmenu_controls=on\ntap_to_power=on\n");
	pp_settings_defaults(&t);
	pp_settings_parse(&t, buf, (size_t)n);
	CHECK(!memcmp(&s, &t, sizeof s));
	s.sleep_after_s = 0; s.sleep_poweroff_s = 3600;
	n = pp_settings_format(&s, buf, sizeof buf);
	CHECK(strstr(buf, "sleep_after_s=0\nsleep_poweroff_s=3600\n") != NULL);
	pp_settings_defaults(&t);
	pp_settings_parse(&t, buf, (size_t)n);
	CHECK(!memcmp(&s, &t, sizeof s));
	CHECK_EQ(pp_settings_format(&s, buf, 10), -1);

	/* The Bluetooth level: read and written beside volume; Volume's row steps and shows it while Bluetooth is the
	 * output (pp_settings_volume_bt), the device's level untouched. */
	pp_settings_defaults(&s);
	parse(&s, "volume=5\nbt_volume=17\n");
	CHECK(s.volume == 5 && s.bt_volume == 17);
	parse(&s, "bt_volume=21\nbt_volume=-1\nbt_volume=x\n");
	CHECK_EQ(s.bt_volume, 17);
	n = pp_settings_format(&s, buf, sizeof buf);
	CHECK(strstr(buf, "volume=5\n") == buf && strstr(buf, "\nbt_volume=17\n"));
	pp_settings_volume_bt(1);
	CHECK(pp_setting_step(&s, SET_VOLUME, 1) && s.bt_volume == 18 && s.volume == 5);
	pp_setting_value(&s, SET_VOLUME, v, sizeof v);
	CHECK_STR(v, "18");
	pp_settings_volume_bt(0);
	CHECK(pp_setting_step(&s, SET_VOLUME, -1) && s.bt_volume == 18 && s.volume == 4);
	pp_setting_value(&s, SET_VOLUME, v, sizeof v);
	CHECK_STR(v, "4");

	/* Keys this build does not know are read as unknown and never written back. */
	pp_settings_defaults(&s);
	parse(&s, "screen_off_s=60\nsleep=on\npoweroff_s=600\nutc_offset_min=330\nsystems_view=grid\n");
	CHECK_EQ(s.sleep_after_s, 60); CHECK_EQ(s.time_zone, pp_zone_utc()); CHECK_STR(s.theme, "hangar-list");
	n = pp_settings_format(&s, buf, sizeof buf);
	CHECK(!strstr(buf, "poweroff_s=6") && !strstr(buf, "\nsleep=") && !strstr(buf, "utc_offset_min")
	      && !strstr(buf, "systems_view"));

	/* Bad values and damage leave what was there. */
	pp_settings_defaults(&s);
	parse(&s, "volume=999\nbrightness=0\nbrightness=-4\nscreen_off_s=2\nsleep_after_s=-1\nsleep_after_s=nevermore\n"
	          "sleep_after_s=86401\nsleep_poweroff_s=59\nsleep_poweroff_s=-5\npower_button=maybe\n"
	          "clock=25\nvolume=12abc\nvolume=\n=5\nnonsense\nfuture_key=1\n");
	CHECK_EQ(s.volume, 14);
	CHECK_EQ(s.brightness, 7);
	CHECK_EQ(s.screen_off_s, 300);
	CHECK_EQ(s.sleep_after_s, 60);
	CHECK_EQ(s.sleep_poweroff_s, 900);
	CHECK_EQ(s.power_button, PWR_OFF_NOW);
	CHECK_EQ(s.clock, CLOCK_24);
	CHECK_EQ(s.time_zone, pp_zone_utc());
	/* A NUL in a line (a card pulled mid-write) drops that line only. */
	const char damaged[] = "volume=3\nbright\0ness=9\nscreen_off_s=30\r\n";
	pp_settings_parse(&s, damaged, sizeof damaged - 1);
	CHECK_EQ(s.volume, 3);
	CHECK_EQ(s.brightness, 7);
	CHECK_EQ(s.screen_off_s, 30);
	/* No newline at the end, spaces after '=', a line too long to be a setting. */
	char longline[300];
	memset(longline, 'x', sizeof longline - 1);
	longline[sizeof longline - 1] = 0;
	parse(&s, longline);
	parse(&s, "time_zone= America/New_York");
	CHECK_STR(pp_zones[s.time_zone].id, "America/New_York");
	parse(&s, "time_zone=Asia/Kathmandu\nsleep_poweroff_s=1800");
	CHECK_STR(pp_zones[s.time_zone].id, "Asia/Kathmandu");
	CHECK_EQ(s.sleep_poweroff_s, 1800);
	/* A time from 1 minute to 7 days is taken as it is, as the other delays' (a hand-edited file). */
	static const int taken[] = { 60, 450, 3600, 21600, 7 * 86400 };
	for (size_t i = 0; i < sizeof taken / sizeof taken[0]; i++) {
		char line[48];
		pp_settings_defaults(&s);
		snprintf(line, sizeof line, "sleep_poweroff_s=%d\n", taken[i]);
		parse(&s, line);
		CHECK_EQ(s.sleep_poweroff_s, taken[i]);
	}
	pp_settings_defaults(&s);
	parse(&s, "sleep_poweroff_s=59\n"); /* under a minute: left as it was */
	CHECK_EQ(s.sleep_poweroff_s, 900);
	s.sleep_poweroff_s = 3600;
	parse(&s, "sleep_poweroff_s=0\n");
	CHECK_EQ(s.sleep_poweroff_s, 0);
	parse(&s, "sleep_poweroff_s=604801\n"); /* out of range: left as it was */
	CHECK_EQ(s.sleep_poweroff_s, 0);
	parse(&s, "sleep_after_s=300\r\n");
	CHECK_EQ(s.sleep_after_s, 300);
	parse(&s, "sleep_after_s=never\n"); /* Sleep delay has no Never: a bad value, left as it was */
	CHECK_EQ(s.sleep_after_s, 300);

	/* Stepping: screen 30 s, 1, 2, 5 m, never. */
	pp_settings_defaults(&s);
	s.screen_off_s = 60;
	CHECK(pp_setting_step(&s, SET_SCREEN_OFF, 1)); CHECK_EQ(s.screen_off_s, 120);
	CHECK(pp_setting_step(&s, SET_SCREEN_OFF, 1)); CHECK_EQ(s.screen_off_s, 300);
	CHECK(pp_setting_step(&s, SET_SCREEN_OFF, 1)); CHECK_EQ(s.screen_off_s, 0);
	CHECK(!pp_setting_step(&s, SET_SCREEN_OFF, 1)); CHECK_EQ(s.screen_off_s, 0);
	CHECK(pp_setting_step(&s, SET_SCREEN_OFF, -1)); CHECK_EQ(s.screen_off_s, 300);
	s.screen_off_s = 30;
	CHECK(!pp_setting_step(&s, SET_SCREEN_OFF, -1)); CHECK_EQ(s.screen_off_s, 30);
	s.screen_off_s = 45; /* hand-edited */
	CHECK(pp_setting_step(&s, SET_SCREEN_OFF, 1)); CHECK_EQ(s.screen_off_s, 60);
	s.screen_off_s = 45;
	CHECK(pp_setting_step(&s, SET_SCREEN_OFF, -1)); CHECK_EQ(s.screen_off_s, 30);
	/* Sleep delay: immediately, 1, 5, 15 m, stopping at the ends. */
	CHECK(pp_setting_step(&s, SET_SLEEP_AFTER, -1)); CHECK_EQ(s.sleep_after_s, 0);
	CHECK(!pp_setting_step(&s, SET_SLEEP_AFTER, -1)); CHECK_EQ(s.sleep_after_s, 0);
	CHECK(pp_setting_step(&s, SET_SLEEP_AFTER, 1)); CHECK_EQ(s.sleep_after_s, 60);
	CHECK(pp_setting_step(&s, SET_SLEEP_AFTER, 1)); CHECK_EQ(s.sleep_after_s, 300);
	CHECK(pp_setting_step(&s, SET_SLEEP_AFTER, 1)); CHECK_EQ(s.sleep_after_s, 900);
	CHECK(!pp_setting_step(&s, SET_SLEEP_AFTER, 1)); CHECK_EQ(s.sleep_after_s, 900);
	CHECK(pp_setting_step(&s, SET_SLEEP_AFTER, -1)); CHECK_EQ(s.sleep_after_s, 300);
	s.sleep_after_s = 900;
	/* Power off delay: Never, 5 m, 10 m, 15 m, 30 m, 1 h, 2 h, 4 h, 8 h. */
	CHECK_EQ(s.sleep_poweroff_s, 900);
	s.sleep_poweroff_s = 0;
	CHECK(!pp_setting_step(&s, SET_SLEEP_POWEROFF, -1)); CHECK_EQ(s.sleep_poweroff_s, 0);
	{
		static const int want[] = { 300, 600, 900, 1800, 3600, 7200, 14400, 28800 };
		for (size_t i = 0; i < sizeof want / sizeof want[0]; i++) {
			CHECK(pp_setting_step(&s, SET_SLEEP_POWEROFF, 1)); CHECK_EQ(s.sleep_poweroff_s, want[i]);
		}
	}
	CHECK(!pp_setting_step(&s, SET_SLEEP_POWEROFF, 1)); CHECK_EQ(s.sleep_poweroff_s, 28800);
	CHECK(pp_setting_step(&s, SET_SLEEP_POWEROFF, -1)); CHECK_EQ(s.sleep_poweroff_s, 14400);
	s.sleep_poweroff_s = 300;
	CHECK(pp_setting_step(&s, SET_SLEEP_POWEROFF, -1)); CHECK_EQ(s.sleep_poweroff_s, 0);
	s.volume = 20;
	CHECK(!pp_setting_step(&s, SET_VOLUME, 1));
	s.brightness = 1;
	CHECK(!pp_setting_step(&s, SET_BRIGHTNESS, -1)); CHECK_EQ(s.brightness, 1);
	CHECK(pp_setting_step(&s, SET_POWER_BUTTON, 1)); CHECK_EQ(s.power_button, PWR_ASK);
	CHECK(pp_setting_step(&s, SET_POWER_BUTTON, -1)); CHECK_EQ(s.power_button, PWR_OFF_NOW);
	CHECK(pp_setting_step(&s, SET_CLOCK, 1)); CHECK_EQ(s.clock, CLOCK_12);
	CHECK(pp_setting_step(&s, SET_CLOCK, -1)); CHECK_EQ(s.clock, CLOCK_24);
	CHECK(pp_setting_step(&s, SET_CLOCK, -1)); CHECK_EQ(s.clock, CLOCK_OFF);
	s.time_zone = pp_zone_count - 1;
	CHECK(!pp_setting_step(&s, SET_TIME_ZONE, 1));
	s.time_zone = 0;
	CHECK(!pp_setting_step(&s, SET_TIME_ZONE, -1));
	s.time_zone = pp_zone_find("Asia/Karachi");
	CHECK(pp_setting_step(&s, SET_TIME_ZONE, 1)); CHECK_STR(pp_zones[s.time_zone].id, "Asia/Tashkent");
	CHECK(pp_setting_step(&s, SET_TIME_ZONE, -1)); CHECK_STR(pp_zones[s.time_zone].id, "Asia/Karachi");

	/* What the page shows. */
	pp_settings_defaults(&s);
	CHECK_STR(pp_setting_label(SET_SCREEN_OFF), "Screen off delay");
	CHECK_STR(pp_setting_label(SET_SLEEP_AFTER), "Sleep delay");
	CHECK_STR(pp_setting_label(SET_SLEEP_POWEROFF), "Power off delay");
	pp_setting_value(&s, SET_SCREEN_OFF, v, sizeof v); CHECK_STR(v, "5 m");
	pp_setting_value(&s, SET_SLEEP_AFTER, v, sizeof v); CHECK_STR(v, "1 m");
	pp_setting_value(&s, SET_SLEEP_POWEROFF, v, sizeof v); CHECK_STR(v, "15 m");
	pp_setting_value(&s, SET_POWER_BUTTON, v, sizeof v); CHECK_STR(v, "Power off");
	s.power_button = PWR_ASK;
	s.screen_off_s = 30; pp_setting_value(&s, SET_SCREEN_OFF, v, sizeof v); CHECK_STR(v, "30 s");
	s.screen_off_s = 0; pp_setting_value(&s, SET_SCREEN_OFF, v, sizeof v); CHECK_STR(v, "Never");
	s.screen_off_s = 90; pp_setting_value(&s, SET_SCREEN_OFF, v, sizeof v); CHECK_STR(v, "1 m 30 s");
	s.sleep_after_s = 0; pp_setting_value(&s, SET_SLEEP_AFTER, v, sizeof v); CHECK_STR(v, "Immediately");
	s.sleep_after_s = 900; pp_setting_value(&s, SET_SLEEP_AFTER, v, sizeof v); CHECK_STR(v, "15 m");
	s.sleep_poweroff_s = 28800; pp_setting_value(&s, SET_SLEEP_POWEROFF, v, sizeof v); CHECK_STR(v, "8 h");
	s.sleep_poweroff_s = 300; pp_setting_value(&s, SET_SLEEP_POWEROFF, v, sizeof v); CHECK_STR(v, "5 m");
	s.sleep_poweroff_s = 0; pp_setting_value(&s, SET_SLEEP_POWEROFF, v, sizeof v); CHECK_STR(v, "Never");
	pp_setting_value(&s, SET_POWER_BUTTON, v, sizeof v); CHECK_STR(v, "Ask first");
	s.time_zone = pp_zone_find("Asia/Kolkata"); pp_setting_value(&s, SET_TIME_ZONE, v, sizeof v); CHECK_STR(v, "UTC+5:30 India, Sri Lanka");
	s.time_zone = pp_zone_find("Asia/Kabul"); pp_setting_value(&s, SET_TIME_ZONE, v, sizeof v); CHECK_STR(v, "UTC+4:30 Kabul");
	for (int i = 0; i < SET_COUNT; i++) {
		CHECK(pp_setting_label((enum pp_setting_id)i)[0]);
		CHECK(strlen(pp_setting_label((enum pp_setting_id)i)) <= 25); /* the label column is 26 */
	}
}

/* The two video switches, and files from before them. */
void test_settings_video(void)
{
	struct pp_settings s, t;
	char buf[512], v[64];
	pp_settings_defaults(&s);
	CHECK_EQ(s.game_video, 1);       /* on by default */
	CHECK_EQ(s.game_video_audio, 1); /* on by default */
	/* A settings file without the two video switches, word for word: everything kept, the two at their
	 * defaults. */
	parse(&s, "volume=9\nbrightness=7\nscreen_off_s=120\nsleep_after_s=300\nsleep_poweroff_s=3600\n"
	          "power_button=off\nclock=12\ntime_zone=Asia/Kolkata\n");
	CHECK_EQ(s.volume, 9); CHECK_EQ(s.brightness, 7); CHECK_EQ(s.screen_off_s, 120); CHECK_EQ(s.sleep_after_s, 300);
	CHECK_EQ(s.sleep_poweroff_s, 3600); CHECK_EQ(s.power_button, PWR_OFF_NOW); CHECK_EQ(s.clock, CLOCK_12);
	CHECK_STR(pp_zones[s.time_zone].id, "Asia/Kolkata"); CHECK_EQ(s.game_video, 1); CHECK_EQ(s.game_video_audio, 1);
	/* Round trip, both ways round. */
	s.game_video = 0; s.game_video_audio = 1;
	int n = pp_settings_format(&s, buf, sizeof buf);
	CHECK(strstr(buf, "\ngame_video=off\ngame_video_audio=on\n") != NULL);
	pp_settings_defaults(&t);
	pp_settings_parse(&t, buf, (size_t)n);
	CHECK(!memcmp(&s, &t, sizeof s));
	/* Only on and off; anything else leaves it. */
	pp_settings_defaults(&s);
	parse(&s, "game_video=yes\ngame_video_audio=1\ngame_video=\ngame_video_audio=onn\n");
	CHECK_EQ(s.game_video, 1); CHECK_EQ(s.game_video_audio, 1);
	parse(&s, "game_video=off \r\ngame_video_audio=on\r\n");
	CHECK_EQ(s.game_video, 0); CHECK_EQ(s.game_video_audio, 1);
	/* The page: the labels, On and Off, a press flips it. */
	CHECK_STR(pp_setting_label(SET_GAME_VIDEO), "Show preview video");
	CHECK_STR(pp_setting_label(SET_GAME_VIDEO_AUDIO), "Play preview audio");
	pp_settings_defaults(&s);
	pp_setting_value(&s, SET_GAME_VIDEO, v, sizeof v); CHECK_STR(v, "On");
	pp_setting_value(&s, SET_GAME_VIDEO_AUDIO, v, sizeof v); CHECK_STR(v, "On");
	CHECK(pp_setting_step(&s, SET_GAME_VIDEO, 1)); CHECK_EQ(s.game_video, 0);
	CHECK(pp_setting_step(&s, SET_GAME_VIDEO, -1)); CHECK_EQ(s.game_video, 1);
	CHECK(pp_setting_step(&s, SET_GAME_VIDEO_AUDIO, 1)); CHECK_EQ(s.game_video_audio, 0);
	/* Without the video its sound is dimmed: Off, no step; its value kept for when the video is On again. */
	CHECK(pp_setting_step(&s, SET_GAME_VIDEO_AUDIO, 1));
	CHECK(!pp_setting_locked(&s, SET_GAME_VIDEO_AUDIO));
	CHECK(pp_setting_step(&s, SET_GAME_VIDEO, 1));
	CHECK(pp_setting_locked(&s, SET_GAME_VIDEO_AUDIO));
	pp_setting_value(&s, SET_GAME_VIDEO_AUDIO, v, sizeof v); CHECK_STR(v, "Off");
	CHECK(!pp_setting_step(&s, SET_GAME_VIDEO_AUDIO, 1)); CHECK_EQ(s.game_video_audio, 1);
	CHECK(pp_setting_step(&s, SET_GAME_VIDEO, 1));
	pp_setting_value(&s, SET_GAME_VIDEO_AUDIO, v, sizeof v); CHECK_STR(v, "On");
}

/* Theme, Background, Accent colour and Font: Theme by default and the first value of each; a theme's own roles and
 * body font kept. */
void test_settings_view_accent(void)
{
	struct pp_settings s, t;
	char buf[1024], v[64];
	pp_settings_defaults(&s);
	CHECK_STR(s.theme, "hangar-list"); /* the first frame and the systems page as before */
	CHECK_EQ(s.background, PP_SET_THEME);
	CHECK_EQ(s.accent, PP_SET_THEME);
	CHECK_EQ(s.font, PP_SET_THEME);
	CHECK_EQ(s.theme_roles_ok, 0);
	CHECK_EQ(s.theme_font, -1);
	CHECK_EQ(pp_settings_body_font(&s), PP_FONT_UBUNTU); /* Hangar's Theme values: Charcoal, Green and Ubuntu */
	/* A settings file without the theme's lines, word for word: everything kept, the theme's at their defaults. */
	const char *older = "volume=9\nbrightness=7\nscreen_off_s=120\nsleep_after_s=300\nsleep_poweroff_s=3600\n"
	                    "power_button=off\nclock=12\ntime_zone=Asia/Kolkata\ngame_video=off\ngame_video_audio=on\n";
	parse(&s, older);
	CHECK_EQ(s.volume, 9); CHECK_EQ(s.game_video, 0); CHECK_EQ(s.game_video_audio, 1);
	CHECK_STR(s.theme, "hangar-list"); CHECK_EQ(s.accent, PP_SET_THEME);
	/* Written back: those lines unchanged and in order, the new ones after them; Hangar: no theme_roles. */
	int n = pp_settings_format(&s, buf, sizeof buf);
	CHECK(n > 0 && !strncmp(buf, older, strlen(older)));
	CHECK_STR(buf + strlen(older), "theme=hangar-list\nbackground=theme\naccent=theme\nfont=theme\ntext_size=normal\nresume_game=on\ngame_switcher=on\n"
	                               "button_sounds=on\nlanguage=en\nscreensaver_s=120\n"
	                               "screensaver_sound=0\nbt_volume=10\nupdate_channel=stable\nfocus=off\nmenu_controls=on\ntap_to_power=on\n");
	/* Theme and every preset and palette round trip, with the theme's own roles where it is not Hangar. */
	static const char *const ids[] = { "hangar-list", "hangar-grid", "art-book-next", "pixel", "my-theme-2" };
	for (size_t k = 0; k < sizeof ids / sizeof ids[0]; k++)
		for (int a = PP_SET_THEME; a < PP_ACCENT_COUNT; a++) {
			pp_settings_defaults(&s);
			snprintf(s.theme, sizeof s.theme, "%s", ids[k]);
			s.accent = a;
			s.background = a < PP_BG_COUNT ? a : PP_SET_THEME;
			s.font = a < PP_FONT_COUNT ? a : PP_SET_THEME;
			if (k >= 2) {
				pp_roles_hangar(&s.theme_roles);
				s.theme_roles.background = 0xF1E7D4u + (unsigned)k;
				s.theme_roles_ok = 1;
				s.theme_font = PP_FONT_DEPARTURE;
			}
			n = pp_settings_format(&s, buf, sizeof buf);
			CHECK(n > 0);
			CHECK_EQ(strstr(buf, "\ntheme_roles=") != NULL, k >= 2);
			CHECK_EQ(strstr(buf, "\ntheme_font=departure\n") != NULL, k >= 2);
			pp_settings_defaults(&t);
			pp_settings_parse(&t, buf, (size_t)n);
			CHECK(!memcmp(&s, &t, sizeof s));
		}
	/* theme_roles: every role once, as rrggbb; anything else ignores the line. */
	pp_settings_defaults(&s);
	pp_settings_set_theme(&s, "pixel");
	pp_roles_hangar(&s.theme_roles);
	s.theme_roles_ok = 1;
	n = pp_settings_format(&s, buf, sizeof buf);
	CHECK(strstr(buf, "\ntheme=pixel\n") && strstr(buf, "\ntheme_roles=background:101419,panel:1c232c,text:e8eaed,") &&
	      strstr(buf, ",hint_key:50a06e\n"));
	CHECK(!strstr(buf, "theme_font=")); /* not known yet */
	char line[600];
	const char *roles = strstr(buf, "theme_roles=");
	snprintf(line, sizeof line, "%.*s", (int)(strchr(roles, '\n') - roles), roles);
	static const char *const bad[] = {
		"theme_roles=background:101419\n",                           /* roles missing */
		"theme_roles=\n",
		"theme_roles=background:10141\n",                            /* short */
		"theme_roles=backdrop:101419\n",                             /* no such role */
	};
	for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
		pp_settings_defaults(&t);
		parse(&t, bad[i]);
		CHECK_EQ(t.theme_roles_ok, 0);
	}
	pp_settings_defaults(&t);
	char twice[700];
	snprintf(twice, sizeof twice, "%s,text:000000\n", line); /* a role twice */
	parse(&t, twice);
	CHECK_EQ(t.theme_roles_ok, 0);
	snprintf(twice, sizeof twice, "%s\r\n", line); /* as written, with a CR */
	parse(&t, twice);
	CHECK_EQ(t.theme_roles_ok, 1);
	CHECK(!memcmp(&t.theme_roles, &s.theme_roles, sizeof s.theme_roles));
	parse(&t, "theme_font=departure\n"); CHECK_EQ(t.theme_font, PP_FONT_DEPARTURE);
	parse(&t, "theme_font=comic\n"); CHECK_EQ(t.theme_font, PP_FONT_DEPARTURE);
	/* Unknown words leave the setting; spaces and CR after the word are fine. */
	pp_settings_defaults(&s);
	parse(&s, "accent=pink\naccent=\naccent=Rose\nbackground=grey\nfont=round\n");
	CHECK_EQ(s.accent, PP_SET_THEME); CHECK_EQ(s.background, PP_SET_THEME); CHECK_EQ(s.font, PP_SET_THEME);
	parse(&s, "theme=hangar-grid \r\naccent=violet\r\nbackground=slate \r\nfont=classic\n");
	CHECK_STR(s.theme, "hangar-grid"); CHECK_EQ(s.accent, 5); CHECK_EQ(s.background, 2); CHECK_EQ(s.font, PP_FONT_CLASSIC);
	parse(&s, "accent=theme\nbackground=theme \r\nfont=theme\n");
	CHECK_EQ(s.accent, PP_SET_THEME); CHECK_EQ(s.background, PP_SET_THEME); CHECK_EQ(s.font, PP_SET_THEME);
	/* The rows: Theme first, then the presets, palettes and fonts, round both ways. */
	CHECK_STR(pp_setting_label(SET_THEME), "Theme");
	CHECK_STR(pp_setting_label(SET_ACCENT), "Accent colour");
	CHECK_STR(pp_setting_label(SET_BACKGROUND), "Background");
	CHECK_STR(pp_setting_label(SET_FONT), "Font");
	pp_settings_defaults(&s);
	pp_setting_value(&s, SET_THEME, v, sizeof v); CHECK_STR(v, "Hangar - List");
	static const char *const accents[] = { "Theme", "Blue", "Teal", "Green", "Amber", "Rose", "Violet" };
	static const char *const bgs[] = { "Theme", "Charcoal", "Black", "Slate", "White", "Beige", "Sand" };
	static const char *const fonts[] = { "Theme", "Classic", "Rounded", "Recursive", "Ubuntu", "Departure" };
	static const char *const font_words[] = { "theme", "classic", "rounded", "recursive", "ubuntu", "departure" };
	for (int i = 0; i <= 7; i++) {
		pp_setting_value(&s, SET_ACCENT, v, sizeof v); CHECK_STR(v, accents[i % 7]);
		pp_setting_value(&s, SET_BACKGROUND, v, sizeof v); CHECK_STR(v, bgs[i % 7]);
		pp_setting_value(&s, SET_FONT, v, sizeof v); CHECK_STR(v, fonts[i % 6]);
		n = pp_settings_format(&s, buf, sizeof buf);
		char want[40];
		snprintf(want, sizeof want, "\nfont=%s\n", font_words[i % 6]);
		CHECK(n > 0 && strstr(buf, want));
		CHECK(pp_setting_step(&s, SET_ACCENT, 1));
		CHECK(pp_setting_step(&s, SET_BACKGROUND, 1));
		CHECK(pp_setting_step(&s, SET_FONT, 1));
	}
	pp_settings_defaults(&s);
	CHECK(pp_setting_step(&s, SET_ACCENT, -1)); CHECK_EQ(s.accent, PP_ACCENT_COUNT - 1);
	CHECK(pp_setting_step(&s, SET_BACKGROUND, -1)); CHECK_EQ(s.background, PP_BG_COUNT - 1);
	CHECK(pp_setting_step(&s, SET_FONT, -1)); CHECK_EQ(s.font, PP_FONT_DEPARTURE);
	CHECK(pp_setting_step(&s, SET_FONT, 1)); CHECK_EQ(s.font, PP_SET_THEME);
	/* Out of range (never from a file): shown and saved as Theme. */
	s.accent = 99; s.background = 99; s.font = 99;
	pp_setting_value(&s, SET_ACCENT, v, sizeof v); CHECK_STR(v, "Theme");
	pp_setting_value(&s, SET_BACKGROUND, v, sizeof v); CHECK_STR(v, "Theme");
	n = pp_settings_format(&s, buf, sizeof buf);
	CHECK(n > 0 && strstr(buf, "\nbackground=theme\naccent=theme\nfont=theme\n"));
	/* The body font: Font's, else the theme's once known, else Ubuntu; Hangar's always Ubuntu. */
	pp_settings_defaults(&s);
	pp_settings_set_theme(&s, "pixel");
	CHECK_EQ(pp_settings_body_font(&s), PP_FONT_UBUNTU);
	s.theme_font = PP_FONT_DEPARTURE;
	CHECK_EQ(pp_settings_body_font(&s), PP_FONT_DEPARTURE);
	s.font = PP_FONT_ROUNDED;
	CHECK_EQ(pp_settings_body_font(&s), PP_FONT_ROUNDED);
	s.font = PP_SET_THEME;
	snprintf(s.theme, sizeof s.theme, "hangar-grid");
	CHECK_EQ(pp_settings_body_font(&s), PP_FONT_UBUNTU);

	/* Text size: Normal by default (the device's base step; Large one step more),
	 * normal | large, anything else leaves it; it round trips and steps both ways between the two. */
	pp_settings_defaults(&s);
	CHECK_EQ(s.text_size, 0);
	parse(&s, "text_size=large\n");
	CHECK_EQ(s.text_size, 1);
	parse(&s, "text_size=huge\ntext_size=\ntext_size=Large\n");
	CHECK_EQ(s.text_size, 1);
	parse(&s, "text_size=normal \r\n");
	CHECK_EQ(s.text_size, 0);
	s.text_size = 1; /* a file without the key: the current value kept */
	parse(&s, "volume=3\n");
	CHECK_EQ(s.text_size, 1);
	n = pp_settings_format(&s, buf, sizeof buf);
	CHECK(n > 0 && strstr(buf, "\ntext_size=large\n") != NULL);
	pp_settings_defaults(&t);
	pp_settings_parse(&t, buf, (size_t)n);
	CHECK(!memcmp(&s, &t, sizeof s));
	CHECK_STR(pp_setting_label(SET_TEXT_SIZE), "Text size");
	pp_setting_value(&s, SET_TEXT_SIZE, v, sizeof v); CHECK_STR(v, "Large");
	CHECK(pp_setting_step(&s, SET_TEXT_SIZE, 1)); CHECK_EQ(s.text_size, 0);
	pp_setting_value(&s, SET_TEXT_SIZE, v, sizeof v); CHECK_STR(v, "Normal");
	CHECK(pp_setting_step(&s, SET_TEXT_SIZE, -1)); CHECK_EQ(s.text_size, 1);
}

/* The Theme setting: theme ids, choosing one, and themes whose folder is missing. */
void test_settings_theme(void)
{
	struct pp_settings s;
	char buf[1024], v[64];
	pp_settings_defaults(&s);
	CHECK_STR(s.theme, "hangar-list"); /* "Hangar - List" stays the default */
	/* Round the five both ways, from the default; each step chooses the theme: the three rows back to Theme, its own
	 * roles and body font not known yet. */
	static const char *const names[] = { "Hangar - List", "Hangar - Grid", "Art Book Next", "Pixel", "Cart" };
	static const char *const ids[] = { "hangar-list", "hangar-grid", "art-book-next", "pixel", "cart" };
	for (int i = 1; i <= 5; i++) {
		s.background = 3; s.accent = 1; s.font = PP_FONT_CLASSIC;
		pp_roles_hangar(&s.theme_roles);
		s.theme_roles_ok = 1;
		s.theme_font = PP_FONT_ROUNDED;
		CHECK(pp_setting_step(&s, SET_THEME, 1));
		pp_setting_value(&s, SET_THEME, v, sizeof v);
		CHECK_STR(v, names[i % 5]);
		CHECK_STR(s.theme, ids[i % 5]);
		CHECK_EQ(s.background, PP_SET_THEME); CHECK_EQ(s.accent, PP_SET_THEME); CHECK_EQ(s.font, PP_SET_THEME);
		CHECK_EQ(s.theme_roles_ok, 0); CHECK_EQ(s.theme_font, -1);
	}
	CHECK(pp_setting_step(&s, SET_THEME, -1)); CHECK_STR(s.theme, "cart");
	CHECK_EQ(pp_theme_count(), 5);
	for (int i = 0; i < 5; i++) CHECK_STR(pp_theme_at(i), ids[i]);
	CHECK(pp_theme_is_hangar("hangar-list") && pp_theme_is_hangar("hangar-grid") && !pp_theme_is_hangar("pixel") &&
	      !pp_theme_is_hangar("my-theme"));
	CHECK_STR(pp_theme_name("my-theme"), ""); /* not a built-in theme: none known yet */
	CHECK(pp_theme_absent("my-theme") && !pp_theme_absent("pixel") && !pp_theme_absent("hangar-list"));
	CHECK_STR(pp_theme_dir("hangar-list"), "");
	CHECK_STR(pp_theme_dir("my-theme"), "");
	/* Folders missing (pp_themes_look: a stat of each under PP_THEMES_DIR): those themes skipped both ways; a saved
	 * one shows as Hangar - List and steps from there; the setting itself is kept as read. */
	char root[300], dir[400];
	snprintf(root, sizeof root, "%s/pp-unit-themes-%d", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp", (int)getpid());
	snprintf(dir, sizeof dir, "%s/art-book-next", root);
	mkdir(root, 0700);
	mkdir(dir, 0700);
	setenv("PP_THEMES_DIR", root, 1);
	pp_themes_look(); /* Art Book Next there, Pixel and Cart not */
	CHECK(!pp_theme_absent("art-book-next") && pp_theme_absent("pixel") && pp_theme_absent("cart") && !pp_theme_absent("hangar-list"));
	CHECK_STR(pp_theme_dir("art-book-next"), dir);
	CHECK_EQ(pp_theme_count(), 3);
	pp_setting_value(&s, SET_THEME, v, sizeof v); CHECK_STR(v, "Hangar - List");
	CHECK_STR(pp_theme_shown(&s), "hangar-list");
	CHECK_STR(s.theme, "cart");
	CHECK(pp_setting_step(&s, SET_THEME, 1)); CHECK_STR(s.theme, "hangar-grid");
	CHECK(pp_setting_step(&s, SET_THEME, 1)); CHECK_STR(s.theme, "art-book-next");
	CHECK(pp_setting_step(&s, SET_THEME, 1)); CHECK_STR(s.theme, "hangar-list");
	CHECK(pp_setting_step(&s, SET_THEME, -1)); CHECK_STR(s.theme, "art-book-next");
	rmdir(dir);
	pp_themes_look(); /* neither: the two Hangar values only */
	CHECK(pp_theme_absent("art-book-next") && pp_theme_absent("pixel"));
	pp_setting_value(&s, SET_THEME, v, sizeof v); CHECK_STR(v, "Hangar - List");
	CHECK(pp_setting_step(&s, SET_THEME, 1)); CHECK_STR(s.theme, "hangar-grid");
	CHECK(pp_setting_step(&s, SET_THEME, 1)); CHECK_STR(s.theme, "hangar-list");
	CHECK(pp_setting_step(&s, SET_THEME, -1)); CHECK_STR(s.theme, "hangar-grid");
	CHECK(pp_setting_step(&s, SET_THEME, -1)); CHECK_STR(s.theme, "hangar-list");
	snprintf(s.theme, sizeof s.theme, "art-book-next");
	CHECK(pp_setting_step(&s, SET_THEME, -1)); CHECK_STR(s.theme, "hangar-grid");
	char dir2[400], dir3[400];
	snprintf(dir2, sizeof dir2, "%s/pixel", root);
	snprintf(dir3, sizeof dir3, "%s/cart", root);
	mkdir(dir, 0700);
	mkdir(dir2, 0700);
	mkdir(dir3, 0700);
	pp_themes_look(); /* all there: every theme offered */
	CHECK(!pp_theme_absent("art-book-next") && !pp_theme_absent("pixel") && !pp_theme_absent("cart"));
	CHECK_EQ(pp_theme_count(), 5);
	rmdir(dir);
	rmdir(dir2);
	rmdir(dir3);
	rmdir(root);
	unsetenv("PP_THEMES_DIR");
	/* The ids: any of a-z 0-9 "-", 1 to 32 of them; anything else leaves the setting. */
	parse(&s, "theme=hangar-grid\n"); CHECK_STR(s.theme, "hangar-grid");
	parse(&s, "theme=art-book-next \r\n"); CHECK_STR(s.theme, "art-book-next");
	parse(&s, "theme=pixel\n"); CHECK_STR(s.theme, "pixel");
	parse(&s, "theme=my-theme-2\n"); CHECK_STR(s.theme, "my-theme-2"); /* a theme the menu may not have: kept */
	pp_setting_value(&s, SET_THEME, v, sizeof v); CHECK_STR(v, "Hangar - List");
	parse(&s, "theme=Hangar-grid\ntheme=\ntheme=a b\ntheme=../x\ntheme=abcdefghijklmnopqrstuvwxyz0123456\n");
	CHECK_STR(s.theme, "my-theme-2");
	parse(&s, "theme=abcdefghijklmnopqrstuvwxyz012345\n"); CHECK_STR(s.theme, "abcdefghijklmnopqrstuvwxyz012345");
	CHECK(pp_theme_id_ok("a") && !pp_theme_id_ok("") && !pp_theme_id_ok("A") && !pp_theme_id_ok("a_b"));
	pp_settings_defaults(&s);
	snprintf(s.theme, sizeof s.theme, "Bad"); /* never from a file: written as the default */
	int n = pp_settings_format(&s, buf, sizeof buf);
	CHECK(n > 0 && strstr(buf, "theme=hangar-list\n"));
	/* Choosing a theme directly (the first start's picker). */
	pp_settings_defaults(&s);
	s.background = 1; s.accent = 2; s.font = 3;
	pp_settings_set_theme(&s, "art-book-next");
	CHECK_STR(s.theme, "art-book-next");
	CHECK_EQ(s.background, PP_SET_THEME); CHECK_EQ(s.accent, PP_SET_THEME); CHECK_EQ(s.font, PP_SET_THEME);
	pp_settings_set_theme(&s, "Not an id");
	CHECK_STR(s.theme, "hangar-list");
}

/* PP_READ_THEME: a theme line with a theme id (the first start's theme picker, theme_picker.h). */
void test_settings_theme_saved(void)
{
	struct pp_settings s;
	char buf[1024];
	pp_settings_defaults(&s);
	CHECK_EQ(pp_settings_parse(&s, "", 0), 0);
	const char *t = "volume=10\naccent=teal\ntext_size=large\n";
	CHECK_EQ(pp_settings_parse(&s, t, strlen(t)), 0); /* a file without a theme line */
	t = "theme=Art-book\ntheme=\ntheme=a b\n";
	CHECK_EQ(pp_settings_parse(&s, t, strlen(t)), 0); /* none an id */
	t = "volume=3\ntheme=hangar-list\n";
	CHECK_EQ(pp_settings_parse(&s, t, strlen(t)), PP_READ_THEME);
	t = "theme=art-book-next\r\n";
	CHECK_EQ(pp_settings_parse(&s, t, strlen(t)), PP_READ_THEME);
	CHECK_STR(s.theme, "art-book-next");
	t = "theme=someone-elses\n";
	CHECK_EQ(pp_settings_parse(&s, t, strlen(t)), PP_READ_THEME);
	/* Every written file has its theme line. */
	pp_settings_defaults(&s);
	int n = pp_settings_format(&s, buf, sizeof buf);
	CHECK(n > 0);
	CHECK_EQ(pp_settings_parse(&s, buf, (size_t)n), PP_READ_THEME | PP_READ_LANGUAGE);
}

/* Language (lang.h): English by default and for a file without the line; en | es | pt; an unknown code leaves it; the
 * row rounds the languages; the value is the language's own name; a written file has its line. */
void test_settings_language(void)
{
	struct pp_settings s;
	char buf[512], v[64];
	pp_settings_defaults(&s);
	CHECK_EQ(s.language, PP_LANG_EN);
	const char *t = "volume=3\ntheme=hangar-list\n";
	CHECK_EQ(pp_settings_parse(&s, t, strlen(t)), PP_READ_THEME);
	CHECK_EQ(s.language, PP_LANG_EN);
	t = "language=es\r\n";
	CHECK_EQ(pp_settings_parse(&s, t, strlen(t)), PP_READ_LANGUAGE);
	CHECK_EQ(s.language, PP_LANG_ES);
	t = "language=zz\nlanguage=\nlanguage=ES\n";
	CHECK_EQ(pp_settings_parse(&s, t, strlen(t)), 0);
	CHECK_EQ(s.language, PP_LANG_ES);
	pp_setting_value(&s, SET_LANGUAGE, v, sizeof v);
	CHECK_STR(v, "Español");
	CHECK(pp_setting_step(&s, SET_LANGUAGE, 1)); CHECK_EQ(s.language, PP_LANG_PT);
	CHECK(pp_setting_step(&s, SET_LANGUAGE, 1)); CHECK_EQ(s.language, PP_LANG_ZH);
	pp_setting_value(&s, SET_LANGUAGE, v, sizeof v);
	CHECK_STR(v, "简体中文");
	CHECK(pp_setting_step(&s, SET_LANGUAGE, 1)); CHECK_EQ(s.language, PP_LANG_EN);
	CHECK(pp_setting_step(&s, SET_LANGUAGE, -1)); CHECK_EQ(s.language, PP_LANG_ZH);
	CHECK(pp_setting_step(&s, SET_LANGUAGE, -1)); CHECK_EQ(s.language, PP_LANG_PT);
	CHECK_STR(pp_setting_label(SET_LANGUAGE), "Language");
	int n = pp_settings_format(&s, buf, sizeof buf);
	CHECK(n > 0 && strstr(buf, "\nlanguage=pt\n"));
	struct pp_settings back;
	pp_settings_defaults(&back);
	CHECK_EQ(pp_settings_parse(&back, buf, (size_t)n), PP_READ_THEME | PP_READ_LANGUAGE);
	CHECK(!memcmp(&s, &back, sizeof s));
	/* The clock's default is 24-hour whatever the language: choosing one never changes a setting. */
	pp_settings_defaults(&s);
	CHECK_EQ(s.clock, CLOCK_24);
}

/* Button sounds (src/features/uisound.h): On by default and for a file from before; on | off; the row's text. */
void test_settings_button_sounds(void)
{
	struct pp_settings s, t;
	char buf[512], v[64];
	pp_settings_defaults(&s);
	CHECK_EQ(s.button_sounds, 1);
	parse(&s, "volume=3\ngame_switcher=off\n"); /* a file from before: On */
	CHECK_EQ(s.button_sounds, 1);
	parse(&s, "button_sounds=off\n");
	CHECK_EQ(s.button_sounds, 0);
	parse(&s, "button_sounds=loud\n"); /* not a value: left as it was */
	CHECK_EQ(s.button_sounds, 0);
	int n = pp_settings_format(&s, buf, sizeof buf);
	CHECK(n > 0 && strstr(buf, "\ngame_switcher=off\nbutton_sounds=off\n"));
	pp_settings_defaults(&t);
	pp_settings_parse(&t, buf, (size_t)n);
	CHECK(!memcmp(&s, &t, sizeof s));
	CHECK_STR(pp_setting_label(SET_BUTTON_SOUNDS), "Button sounds");
	pp_setting_value(&s, SET_BUTTON_SOUNDS, v, sizeof v); CHECK_STR(v, "Off");
	CHECK(pp_setting_step(&s, SET_BUTTON_SOUNDS, 1)); CHECK_EQ(s.button_sounds, 1);
	pp_setting_value(&s, SET_BUTTON_SOUNDS, v, sizeof v); CHECK_STR(v, "On");
	CHECK(pp_setting_step(&s, SET_BUTTON_SOUNDS, -1)); CHECK_EQ(s.button_sounds, 0);
}

void test_settings_diag_logs(void)
{
	struct pp_settings s, t;
	char buf[1024], v[64];
	pp_settings_defaults(&s);
	CHECK_EQ(s.diag_choice, -1);
	CHECK_EQ(pp_settings_diag_on(&s), 0); /* Stable */
	parse(&s, "volume=3\nbutton_sounds=off\npsp_emulator=retroarch\ndiagnostic_logs=on\n"); /* an older file */
	CHECK_EQ(s.diag_choice, -1);
	CHECK_EQ(pp_settings_diag_on(&s), 0);
	int n = pp_settings_format(&s, buf, sizeof buf);
	CHECK(n > 0 && !strstr(buf, "diag") && strstr(buf, "\ntap_to_power=on\npsp_emulator=retroarch\n"));
	/* No choice: the channel decides, on the row too. */
	s.update_channel = PP_UPDATE_BETA;
	CHECK_EQ(pp_settings_diag_on(&s), 1);
	pp_setting_value(&s, SET_DIAG_LOGS, v, sizeof v); CHECK_STR(v, "On");
	s.update_channel = PP_UPDATE_STABLE;
	pp_setting_value(&s, SET_DIAG_LOGS, v, sizeof v); CHECK_STR(v, "Off");
	/* A choice wins over the channel, either way. */
	parse(&s, "diag_logs=on\n");
	CHECK_EQ(s.diag_choice, 1);
	CHECK_EQ(pp_settings_diag_on(&s), 1);
	parse(&s, "diag_logs=yes\n"); /* not a value: left as it was */
	CHECK_EQ(s.diag_choice, 1);
	parse(&s, "diag_logs=off \r\n");
	CHECK_EQ(s.diag_choice, 0);
	s.update_channel = PP_UPDATE_BETA;
	CHECK_EQ(pp_settings_diag_on(&s), 0);
	pp_setting_value(&s, SET_DIAG_LOGS, v, sizeof v); CHECK_STR(v, "Off");
	n = pp_settings_format(&s, buf, sizeof buf);
	CHECK(n > 0 && strstr(buf, "\nbutton_sounds=off\ndiag_logs=off\nlanguage=en\n"));
	pp_settings_defaults(&t);
	pp_settings_parse(&t, buf, (size_t)n);
	CHECK(!memcmp(&s, &t, sizeof s));
	CHECK_STR(pp_setting_label(SET_DIAG_LOGS), "Diagnostic logs");
	/* With no choice on Beta (shown On), either key chooses Off. */
	CHECK(pp_setting_step(&s, SET_DIAG_LOGS, 1)); CHECK_EQ(s.diag_choice, 1);
	pp_setting_value(&s, SET_DIAG_LOGS, v, sizeof v); CHECK_STR(v, "On");
	CHECK(pp_setting_step(&s, SET_DIAG_LOGS, -1)); CHECK_EQ(s.diag_choice, 0);
	s.diag_choice = -1;
	CHECK(pp_setting_step(&s, SET_DIAG_LOGS, 1)); CHECK_EQ(s.diag_choice, 0);
	n = pp_settings_format(&s, buf, sizeof buf);
	CHECK(n > 0 && strstr(buf, "\ndiag_logs=off\n"));
	/* The longest file still fits the worker's buffer (worker.c save_settings). */
	pp_settings_defaults(&s);
	s.sleep_after_s = 900; s.diag_choice = 1;
	for (int k = 0; k < PP_EMU_SYSTEMS; k++) pp_setting_choose(&s, SET_EMULATOR + k, 1);
	s.time_zone = pp_zone_find("America/Argentina/Buenos_Aires") >= 0 ? pp_zone_find("America/Argentina/Buenos_Aires") : s.time_zone;
	CHECK(pp_settings_format(&s, buf, sizeof buf) > 0);
}

/* Settings > Update channel (update_screen.h): Stable by default and for a file without the line; the word kept through
 * a write and a read, a word that is neither leaves it; Left and Right flip it, "Stable" and "Beta" as shown. */
void test_settings_update_channel(void)
{
	struct pp_settings s, t;
	char buf[1024], v[32];
	pp_settings_defaults(&s);
	CHECK_EQ(s.update_channel, PP_UPDATE_STABLE);
	parse(&s, "volume=3\nbt_volume=10\n"); /* a file without the line: Stable */
	CHECK_EQ(s.update_channel, PP_UPDATE_STABLE);
	parse(&s, "update_channel=beta\n");
	CHECK_EQ(s.update_channel, PP_UPDATE_BETA);
	parse(&s, "update_channel=nightly\nupdate_channel=Stable\nupdate_channel=\n"); /* not values: left as it was */
	CHECK_EQ(s.update_channel, PP_UPDATE_BETA);
	int n = pp_settings_format(&s, buf, sizeof buf);
	CHECK(n > 0 && strstr(buf, "\nbt_volume=10\nupdate_channel=beta\n"));
	pp_settings_defaults(&t);
	pp_settings_parse(&t, buf, (size_t)n);
	CHECK_EQ(t.update_channel, PP_UPDATE_BETA);
	CHECK(!memcmp(&s, &t, sizeof s));
	parse(&s, "update_channel=stable \r\n");
	CHECK_EQ(s.update_channel, PP_UPDATE_STABLE);
	CHECK_STR(pp_setting_label(SET_UPDATE_CHANNEL), "Update channel");
	pp_setting_value(&s, SET_UPDATE_CHANNEL, v, sizeof v); CHECK_STR(v, "Stable");
	CHECK(pp_setting_step(&s, SET_UPDATE_CHANNEL, 1)); CHECK_EQ(s.update_channel, PP_UPDATE_BETA);
	pp_setting_value(&s, SET_UPDATE_CHANNEL, v, sizeof v); CHECK_STR(v, "Beta");
	CHECK(pp_setting_step(&s, SET_UPDATE_CHANNEL, 1)); CHECK_EQ(s.update_channel, PP_UPDATE_STABLE);
	CHECK(pp_setting_step(&s, SET_UPDATE_CHANNEL, -1)); CHECK_EQ(s.update_channel, PP_UPDATE_BETA);
}

static int every_one(const struct pp_emulator *e) { return e != NULL; }
static int is_there(const struct pp_emulator *e) { return strcmp(e->word, "supafaust") && strcmp(e->word, "standalone"); }

/* Settings > Emulators: each system's default until one is chosen, and no line in the file until then. */
void test_settings_emulators(void)
{
	struct pp_settings s, t;
	char buf[1024], v[32], line[64];
	pp_settings_defaults(&s);
	for (int k = 0; k < PP_EMU_SYSTEMS; k++) {
		const char *system = pp_emu_system(k);
		const enum pp_setting_id id = (enum pp_setting_id)(SET_EMULATOR + k);
		CHECK_STR(pp_settings_emulator(&s, system), "");
		pp_setting_value(&s, id, v, sizeof v); CHECK_STR(v, pp_emu_row(system, 0)->name);
		CHECK(!strstr(pp_setting_label(id), "emulator") && *pp_setting_label(id));
		CHECK(pp_settings_format(&s, buf, sizeof buf) > 0 && !strstr(buf, "_emulator"));
		const int n = pp_setting_choices(&s, id);
		CHECK(n > 1);
		for (int i = 0; i < n; i++) { /* every word through a write and a read */
			const struct pp_emulator *e = pp_emu_row(system, i);
			pp_setting_choose(&s, id, i);
			CHECK_STR(pp_settings_emulator(&s, system), e->word);
			CHECK_EQ(pp_setting_choice(&s, id), i);
			pp_setting_value(&s, id, v, sizeof v); CHECK_STR(v, e->name);
			int len = pp_settings_format(&s, buf, sizeof buf);
			static const char *const lower[] = { "gba", "snes", "n64", "psp", "amiga", "nds" };
			snprintf(line, sizeof line, "\n%s_emulator=%s\n", lower[k], e->word);
			CHECK(len > 0 && strstr(buf, line));
			pp_settings_defaults(&t);
			pp_settings_parse(&t, buf, (size_t)len);
			CHECK(!memcmp(&s, &t, sizeof s));
		}
		pp_settings_defaults(&s);
		for (int i = 1; i <= n; i++) { /* round, back to the first */
			CHECK(pp_setting_step(&s, id, 1));
			CHECK_EQ(pp_setting_choice(&s, id), i % n);
		}
		CHECK(pp_setting_step(&s, id, -1));
		CHECK_EQ(pp_setting_choice(&s, id), n - 1);
		pp_settings_defaults(&s);
	}
	CHECK_STR(pp_settings_emulator(&s, "SGB"), "");
	parse(&s, "psp_emulator=retroarch\n"); /* every file of a version from before has the line */
	pp_setting_value(&s, SET_EMULATOR + 3, v, sizeof v); CHECK_STR(v, "PPSSPP (RetroArch)");
	parse(&s, "psp_emulator=standalone\n");
	pp_setting_value(&s, SET_EMULATOR + 3, v, sizeof v); CHECK_STR(v, "PPSSPP");
	/* A word of another version's: the default, and it stays in the file. Not a word: left as it was. */
	parse(&s, "gba_emulator=newcore-2\nsnes_emulator=arqsnes\nsnes_emulator=\nsnes_emulator=a b\nsnes_emulator=waytoolongtobeaword\n");
	pp_setting_value(&s, SET_EMULATOR, v, sizeof v); CHECK_STR(v, "mGBA");
	CHECK(pp_settings_format(&s, buf, sizeof buf) > 0 && strstr(buf, "\ngba_emulator=newcore-2\nsnes_emulator=arqsnes\n"));
	CHECK(pp_setting_step(&s, SET_EMULATOR, 1));
	pp_setting_value(&s, SET_EMULATOR, v, sizeof v); CHECK_STR(v, "gpSP");
	/* Only what the image has is offered. */
	pp_emu_look(is_there);
	CHECK_EQ(pp_setting_choices(&s, SET_EMULATOR + 1), 2);
	pp_setting_value(&s, SET_EMULATOR + 1, v, sizeof v); CHECK_STR(v, "arqSNES");
	CHECK(pp_setting_step(&s, SET_EMULATOR + 1, 1));
	CHECK_STR(pp_settings_emulator(&s, "SNES"), "snes9x");
	CHECK_EQ(pp_setting_choices(&s, SET_EMULATOR + 3), 1);
	pp_setting_value(&s, SET_EMULATOR + 3, v, sizeof v); CHECK_STR(v, "PPSSPP (RetroArch)");
	CHECK_STR(pp_settings_emulator(&s, "PSP"), "standalone"); /* kept for an image with it */
	pp_emu_look(every_one);
}

/* Sleep delay while Screen off delay is Never: shown as a dimmed Never and not stepped, its own value kept for when
 * Screen off delay gets a time again. Power off delay is never dimmed: any sleep starts it. */
void test_settings_locked_timers(void)
{
	struct pp_settings s;
	char v[64];
	pp_settings_defaults(&s);
	for (int i = 0; i < SET_COUNT; i++) CHECK_EQ(pp_setting_locked(&s, (enum pp_setting_id)i), i == SET_NIGHT_WARMTH); /* the defaults: only night mode's */
	s.sleep_after_s = 300;
	s.sleep_poweroff_s = 3600;
	s.screen_off_s = 0;
	CHECK(!pp_setting_locked(&s, SET_SCREEN_OFF));
	CHECK(pp_setting_locked(&s, SET_SLEEP_AFTER));
	CHECK(!pp_setting_locked(&s, SET_SLEEP_POWEROFF));
	pp_setting_value(&s, SET_SLEEP_AFTER, v, sizeof v); CHECK_STR(v, "Never");
	pp_setting_value(&s, SET_SLEEP_POWEROFF, v, sizeof v); CHECK_STR(v, "1 h");
	CHECK(!pp_setting_step(&s, SET_SLEEP_AFTER, 1));
	CHECK(!pp_setting_step(&s, SET_SLEEP_AFTER, -1));
	CHECK_EQ(s.sleep_after_s, 300);
	CHECK(pp_setting_step(&s, SET_SLEEP_POWEROFF, 1)); CHECK_EQ(s.sleep_poweroff_s, 7200);
	/* Saved and read back as they were. */
	{
		char buf[1024];
		struct pp_settings t;
		CHECK(pp_settings_format(&s, buf, sizeof buf) > 0);
		pp_settings_defaults(&t);
		pp_settings_parse(&t, buf, strlen(buf));
		CHECK_EQ(t.screen_off_s, 0);
		CHECK_EQ(t.sleep_after_s, 300);
	}
	/* A time again: its value back, and it steps. */
	CHECK(pp_setting_step(&s, SET_SCREEN_OFF, -1)); CHECK_EQ(s.screen_off_s, 300);
	CHECK(!pp_setting_locked(&s, SET_SLEEP_AFTER));
	pp_setting_value(&s, SET_SLEEP_AFTER, v, sizeof v); CHECK_STR(v, "5 m");
	CHECK(pp_setting_step(&s, SET_SLEEP_AFTER, 1)); CHECK_EQ(s.sleep_after_s, 900);
	/* Power off delay's own Never shows as itself, and steps. */
	s.sleep_poweroff_s = 0;
	pp_setting_value(&s, SET_SLEEP_POWEROFF, v, sizeof v); CHECK_STR(v, "Never");
	CHECK(pp_setting_step(&s, SET_SLEEP_POWEROFF, 1)); CHECK_EQ(s.sleep_poweroff_s, 300);
}

/* Screensaver delay and Screensaver sound: their keys, defaults, values and steps; the sound dimmed while the delay is
 * Off, its value kept. */
void test_settings_screensaver(void)
{
	struct pp_settings s;
	char buf[1024], v[64];
	pp_settings_defaults(&s);
	CHECK_EQ(s.screensaver_s, 120);
	CHECK_EQ(s.screensaver_sound, 0);
	CHECK_STR(pp_setting_label(SET_SCREENSAVER), "Screensaver delay");
	CHECK_STR(pp_setting_label(SET_SCREENSAVER_SOUND), "Screensaver sound");
	pp_setting_value(&s, SET_SCREENSAVER, v, sizeof v); CHECK_STR(v, "2 m");
	pp_setting_value(&s, SET_SCREENSAVER_SOUND, v, sizeof v); CHECK_STR(v, "Off");
	/* In the file, and read back; a file without them has the defaults. */
	s.screensaver_s = 600;
	s.screensaver_sound = 2;
	CHECK(pp_settings_format(&s, buf, sizeof buf) > 0);
	CHECK(strstr(buf, "screensaver_s=600\n") != NULL);
	CHECK(strstr(buf, "screensaver_sound=2\n") != NULL);
	{
		struct pp_settings t;
		pp_settings_defaults(&t);
		pp_settings_parse(&t, buf, strlen(buf));
		CHECK_EQ(t.screensaver_s, 600);
		CHECK_EQ(t.screensaver_sound, 2);
		pp_settings_defaults(&t);
		parse(&t, "volume=3\n");
		CHECK_EQ(t.screensaver_s, 120);
		CHECK_EQ(t.screensaver_sound, 0);
		parse(&t, "screensaver_s=0\nscreensaver_sound=3\n");
		CHECK_EQ(t.screensaver_s, 0);
		CHECK_EQ(t.screensaver_sound, 3);
		parse(&t, "screensaver_s=-5\nscreensaver_sound=4\n"); /* out of range: left as they were */
		CHECK_EQ(t.screensaver_s, 0);
		CHECK_EQ(t.screensaver_sound, 3);
	}
	/* Delay: Off, 1 m, 2 m, 5 m, 10 m, stopping at the ends. */
	s.screensaver_s = 0;
	pp_setting_value(&s, SET_SCREENSAVER, v, sizeof v); CHECK_STR(v, "Off");
	CHECK(!pp_setting_step(&s, SET_SCREENSAVER, -1));
	{
		static const int want[] = { 60, 120, 300, 600 };
		for (size_t i = 0; i < sizeof want / sizeof want[0]; i++) {
			CHECK(pp_setting_step(&s, SET_SCREENSAVER, 1)); CHECK_EQ(s.screensaver_s, want[i]);
		}
	}
	CHECK(!pp_setting_step(&s, SET_SCREENSAVER, 1));
	pp_setting_value(&s, SET_SCREENSAVER, v, sizeof v); CHECK_STR(v, "10 m");
	/* Sound: Off, 1, 2, 3, stopping at the ends. */
	s.screensaver_sound = 0;
	CHECK(!pp_setting_step(&s, SET_SCREENSAVER_SOUND, -1));
	CHECK(pp_setting_step(&s, SET_SCREENSAVER_SOUND, 1)); pp_setting_value(&s, SET_SCREENSAVER_SOUND, v, sizeof v); CHECK_STR(v, "1");
	CHECK(pp_setting_step(&s, SET_SCREENSAVER_SOUND, 1));
	CHECK(pp_setting_step(&s, SET_SCREENSAVER_SOUND, 1)); pp_setting_value(&s, SET_SCREENSAVER_SOUND, v, sizeof v); CHECK_STR(v, "3");
	CHECK(!pp_setting_step(&s, SET_SCREENSAVER_SOUND, 1));
	/* Delay Off: the sound shows a dimmed Off, does not step, and keeps its 3. */
	s.screensaver_s = 0;
	CHECK(pp_setting_locked(&s, SET_SCREENSAVER_SOUND));
	CHECK(!pp_setting_locked(&s, SET_SCREENSAVER));
	pp_setting_value(&s, SET_SCREENSAVER_SOUND, v, sizeof v); CHECK_STR(v, "Off");
	CHECK(!pp_setting_step(&s, SET_SCREENSAVER_SOUND, -1));
	CHECK_EQ(s.screensaver_sound, 3);
	CHECK(pp_setting_step(&s, SET_SCREENSAVER, 1));
	CHECK(!pp_setting_locked(&s, SET_SCREENSAVER_SOUND));
	pp_setting_value(&s, SET_SCREENSAVER_SOUND, v, sizeof v); CHECK_STR(v, "3");
}

/* Settings > Single system mode: Off by default; a system's folder from the chip's list (by name, case aside), a folder the chip
 * lacks counts as Off but is kept; Left and Right round Off and every system. */
void test_settings_focus(void)
{
	struct pp_settings s, t;
	char buf[1024], v[64];
	pp_settings_defaults(&s);
	CHECK(pp_focus_system(&s) == NULL);
	parse(&s, "volume=3\n"); /* a file without the line: Off */
	CHECK(pp_focus_system(&s) == NULL);
	parse(&s, "focus=GBA\n");
	CHECK(pp_focus_system(&s) == &pp_systems[0]);
	parse(&s, "focus=Roms/NES\nfocus=\nfocus=ABCDEFGHIJKLMNOPQ\n"); /* not a folder name: left as it was */
	CHECK_STR(s.focus, "GBA");
	parse(&s, "focus=nes \r\n");
	CHECK_STR(pp_focus_system(&s)->key, "NES");
	parse(&s, "focus=XYZ\n"); /* not on this chip: Off, the line kept */
	CHECK(pp_focus_system(&s) == NULL);
	pp_setting_value(&s, SET_FOCUS, v, sizeof v); CHECK_STR(v, "Off");
	int n = pp_settings_format(&s, buf, sizeof buf);
	CHECK(n > 0 && strstr(buf, "\nupdate_channel=stable\nfocus=XYZ\n"));
	parse(&s, "focus=off\n");
	CHECK_STR(s.focus, "");
	n = pp_settings_format(&s, buf, sizeof buf);
	CHECK(n > 0 && strstr(buf, "\nfocus=off\n"));
	CHECK_STR(pp_setting_label(SET_FOCUS), "Single system mode");
	/* Round both ways: Off, the systems in the chip's order, Off again. */
	CHECK(pp_setting_step(&s, SET_FOCUS, 1)); CHECK_STR(s.focus, pp_systems[0].key);
	pp_setting_value(&s, SET_FOCUS, v, sizeof v); CHECK_STR(v, pp_systems[0].title);
	CHECK(pp_setting_step(&s, SET_FOCUS, -1)); CHECK_STR(s.focus, "");
	CHECK(pp_setting_step(&s, SET_FOCUS, -1)); CHECK_STR(s.focus, pp_systems[pp_system_count - 1].key);
	/* PICO-8's name, by what plays its games (systems.h pp_system_title), and no other's. */
	for (int on = 0; on < 2; on++) {
		atomic_store(&pp_pico8_installed, on);
		for (int i = 0; i < pp_system_count; i++) {
			const int p8 = !strcmp(pp_systems[i].key, "PICO8");
			CHECK_STR(pp_system_title(&pp_systems[i]), !p8 ? pp_systems[i].title : on ? "PICO-8" : "PICO-8 (fake-08)");
		}
	}
	atomic_store(&pp_pico8_installed, 0);
	for (int i = 0; i < pp_system_count; i++) pp_setting_step(&s, SET_FOCUS, 1);
	CHECK_STR(s.focus, pp_systems[pp_system_count - 2].key);
	CHECK(pp_setting_step(&s, SET_FOCUS, 1)); CHECK(pp_setting_step(&s, SET_FOCUS, 1));
	CHECK_STR(s.focus, "");
	parse(&s, "focus=XYZ\n"); /* from a folder the chip lacks: as from Off */
	CHECK(pp_setting_step(&s, SET_FOCUS, 1)); CHECK_STR(s.focus, pp_systems[0].key);
	/* Round trip, the whole settings. */
	pp_settings_set_focus(&s, "SEGACD");
	pp_settings_set_focus(&s, "GB");
	n = pp_settings_format(&s, buf, sizeof buf);
	pp_settings_defaults(&t);
	pp_settings_parse(&t, buf, (size_t)n);
	CHECK(!memcmp(&s, &t, sizeof s));
}

/* Show menu controls: On by default and for a file without the line; on | off; the row's text. */
void test_settings_menu_controls(void)
{
	struct pp_settings s, t;
	char buf[1024], v[32];
	pp_settings_defaults(&s);
	parse(&s, "volume=3\nfocus=off\n");
	CHECK_EQ(s.menu_controls, 1);
	parse(&s, "menu_controls=no\nmenu_controls=\n"); /* not values: left as it was */
	CHECK_EQ(s.menu_controls, 1);
	parse(&s, "menu_controls=off \r\n");
	CHECK_EQ(s.menu_controls, 0);
	int n = pp_settings_format(&s, buf, sizeof buf);
	CHECK(n > 0 && strstr(buf, "\nfocus=off\nmenu_controls=off\n"));
	pp_settings_defaults(&t);
	pp_settings_parse(&t, buf, (size_t)n);
	CHECK(!memcmp(&s, &t, sizeof s));
	CHECK_STR(pp_setting_label(SET_MENU_CONTROLS), "Show menu controls");
	pp_setting_value(&s, SET_MENU_CONTROLS, v, sizeof v); CHECK_STR(v, "Off");
	CHECK(pp_setting_step(&s, SET_MENU_CONTROLS, 1)); CHECK_EQ(s.menu_controls, 1);
	pp_setting_value(&s, SET_MENU_CONTROLS, v, sizeof v); CHECK_STR(v, "On");
	CHECK(pp_setting_step(&s, SET_MENU_CONTROLS, -1)); CHECK_EQ(s.menu_controls, 0);
}

/* Tap to power: On by default and for a file without the line (one from before it); on | off; the row's text. */
void test_settings_tap_to_power(void)
{
	struct pp_settings s, t;
	char buf[1024], v[32];
	pp_settings_defaults(&s);
	CHECK_EQ(s.tap_to_power, 1);
	parse(&s, "volume=3\npower_button=off\nmenu_controls=on\n");
	CHECK_EQ(s.tap_to_power, 1);
	parse(&s, "tap_to_power=no\ntap_to_power=\n"); /* not values: left as it was */
	CHECK_EQ(s.tap_to_power, 1);
	parse(&s, "tap_to_power=  off \t\r\n");
	CHECK_EQ(s.tap_to_power, 0);
	int n = pp_settings_format(&s, buf, sizeof buf);
	CHECK(n > 0 && strstr(buf, "\nmenu_controls=on\ntap_to_power=off\n"));
	pp_settings_defaults(&t);
	pp_settings_parse(&t, buf, (size_t)n);
	CHECK(!memcmp(&s, &t, sizeof s));
	CHECK_STR(pp_setting_label(SET_TAP_TO_POWER), "Tap to power");
	pp_setting_value(&s, SET_TAP_TO_POWER, v, sizeof v); CHECK_STR(v, "Off");
	CHECK(pp_setting_step(&s, SET_TAP_TO_POWER, 1)); CHECK_EQ(s.tap_to_power, 1);
	pp_setting_value(&s, SET_TAP_TO_POWER, v, sizeof v); CHECK_STR(v, "On");
	CHECK(pp_setting_step(&s, SET_TAP_TO_POWER, -1)); CHECK_EQ(s.tap_to_power, 0);
	CHECK(!pp_setting_locked(&s, SET_TAP_TO_POWER));
}

/* Settings > Hotkeys > Search games: X, Select, Off, round; a line in the file only once it is not X. */
void test_settings_search_button(void)
{
	struct pp_settings s, t;
	char buf[1024], v[32];
	pp_settings_defaults(&s);
	CHECK_EQ(s.search_button, SEARCH_X);
	CHECK_STR(pp_setting_label(SET_SEARCH_BUTTON), "Search games");
	pp_setting_value(&s, SET_SEARCH_BUTTON, v, sizeof v); CHECK_STR(v, "X");
	CHECK(pp_settings_format(&s, buf, sizeof buf) > 0 && !strstr(buf, "search_button"));
	CHECK(pp_setting_step(&s, SET_SEARCH_BUTTON, 1)); CHECK_EQ(s.search_button, SEARCH_SELECT);
	pp_setting_value(&s, SET_SEARCH_BUTTON, v, sizeof v); CHECK_STR(v, "Select");
	CHECK(pp_settings_format(&s, buf, sizeof buf) > 0 && strstr(buf, "\nsearch_button=select\n"));
	CHECK(pp_setting_step(&s, SET_SEARCH_BUTTON, 1)); CHECK_EQ(s.search_button, SEARCH_OFF);
	pp_setting_value(&s, SET_SEARCH_BUTTON, v, sizeof v); CHECK_STR(v, "Off");
	int n = pp_settings_format(&s, buf, sizeof buf);
	CHECK(n > 0 && strstr(buf, "\nsearch_button=off\n"));
	pp_settings_defaults(&t);
	pp_settings_parse(&t, buf, (size_t)n);
	CHECK(!memcmp(&s, &t, sizeof s));
	parse(&s, "search_button=l3\n"); CHECK_EQ(s.search_button, SEARCH_OFF); /* not a value: left as it was */
	parse(&s, "search_button=x\n"); CHECK_EQ(s.search_button, SEARCH_X);
	CHECK(pp_setting_step(&s, SET_SEARCH_BUTTON, -1)); CHECK_EQ(s.search_button, SEARCH_OFF);
	CHECK(pp_setting_step(&s, SET_SEARCH_BUTTON, 1)); CHECK_EQ(s.search_button, SEARCH_X);
}

/* A setting's choices (the list A opens): from each, Right goes to the next and Left to the one before, by the value
 * shown; the lists that stop at their ends do. On and Off and the numbers have none. */
void test_settings_choices(void)
{
	static const enum pp_setting_id none[] = { SET_VOLUME, SET_BRIGHTNESS, SET_NIGHT_WARMTH, SET_SCREENSAVER_SOUND, SET_RESUME_GAME, SET_GAME_SWITCHER,
		SET_BUTTON_SOUNDS, SET_DIAG_LOGS, SET_GAME_VIDEO, SET_GAME_VIDEO_AUDIO, SET_MENU_CONTROLS, SET_TAP_TO_POWER };
	struct pp_settings s, t;
	char v[96], w[96];
	int lists = 0;
	pp_settings_defaults(&s);
	for (size_t i = 0; i < sizeof none / sizeof none[0]; i++) CHECK_EQ(pp_setting_choices(&s, none[i]), 0);
	for (int k = 0; k < SET_COUNT; k++) {
		const enum pp_setting_id id = (enum pp_setting_id)k;
		const int n = pp_setting_choices(&s, id);
		const int ends = id == SET_TIME_ZONE || id == SET_SCREEN_OFF || id == SET_SLEEP_AFTER || id == SET_SLEEP_POWEROFF || id == SET_SCREENSAVER || id == SET_VIDEO_DELAY;
		if (!n) continue;
		lists++;
		CHECK(n >= 2);
		for (int i = 0; i < n; i++) {
			for (int dir = -1; dir <= 1; dir += 2) {
				const int next = i + dir;
				pp_settings_defaults(&s);
				pp_setting_choose(&s, id, i);
				CHECK_EQ(pp_setting_choice(&s, id), i);
				if (ends && (next < 0 || next >= n)) {
					CHECK(!pp_setting_step(&s, id, dir));
					CHECK_EQ(pp_setting_choice(&s, id), i);
					continue;
				}
				CHECK(pp_setting_step(&s, id, dir));
				t = s;
				pp_setting_choose(&t, id, (next + n) % n);
				pp_setting_value(&s, id, v, sizeof v);
				pp_setting_value(&t, id, w, sizeof w);
				CHECK_STR(v, w);
				CHECK(!memcmp(&s, &t, sizeof s));
			}
		}
	}
	CHECK_EQ(lists + (int)(sizeof none / sizeof none[0]), SET_COUNT);
	/* A hand-edited time that is not a choice: the list opens beside it. */
	pp_settings_defaults(&s);
	parse(&s, "screen_off_s=70\n");
	pp_setting_choose(&s, SET_SCREEN_OFF, pp_setting_choice(&s, SET_SCREEN_OFF));
	CHECK_EQ(s.screen_off_s, 60);
}

/* Settings > Game list (flip.h): the theme's own choice until one is made (no line saved), then Shelf or Flip from
 * game_list=shelf|flip; a step from the theme's choice goes to the other value; choosing a theme goes back to its own. */
void test_settings_game_list(void)
{
	struct pp_settings s, t;
	char buf[1024], v[32];
	pp_settings_defaults(&s);
	CHECK_EQ(s.game_list, PP_SET_THEME);
	parse(&s, "volume=3\n"); /* a file without the line: the theme's */
	CHECK_EQ(s.game_list, PP_SET_THEME);
	int n = pp_settings_format(&s, buf, sizeof buf);
	CHECK(n > 0 && !strstr(buf, "game_list"));
	pp_setting_value(&s, SET_GAME_LIST, v, sizeof v); CHECK_STR(v, "Shelf");
	s.theme_flip = 1; /* a theme whose own is Flip */
	pp_setting_value(&s, SET_GAME_LIST, v, sizeof v); CHECK_STR(v, "Flip");
	CHECK(pp_settings_flip(&s, s.theme_flip));
	CHECK(pp_setting_step(&s, SET_GAME_LIST, 1)); CHECK_EQ(s.game_list, PP_GAME_LIST_SHELF);
	pp_setting_value(&s, SET_GAME_LIST, v, sizeof v); CHECK_STR(v, "Shelf");
	CHECK(!pp_settings_flip(&s, s.theme_flip));
	n = pp_settings_format(&s, buf, sizeof buf);
	CHECK(n > 0 && strstr(buf, "\nscreensaver_sound=0\ngame_list=shelf\nbt_volume=10\n"));
	CHECK(pp_setting_step(&s, SET_GAME_LIST, -1)); CHECK_EQ(s.game_list, PP_GAME_LIST_FLIP);
	pp_setting_value(&s, SET_GAME_LIST, v, sizeof v); CHECK_STR(v, "Flip");
	parse(&s, "game_list=theme\n"); /* not a value: left as it was */
	CHECK_EQ(s.game_list, PP_GAME_LIST_FLIP);
	n = pp_settings_format(&s, buf, sizeof buf);
	CHECK(n > 0 && strstr(buf, "\nscreensaver_sound=0\ngame_list=flip\nbt_volume=10\n"));
	pp_settings_defaults(&t);
	pp_settings_parse(&t, buf, (size_t)n);
	t.theme_flip = s.theme_flip;
	CHECK(!memcmp(&s, &t, sizeof s));
	parse(&s, "game_list=shelf\n");
	CHECK_EQ(s.game_list, PP_GAME_LIST_SHELF);
	CHECK_STR(pp_setting_label(SET_GAME_LIST), "Game list");
	pp_settings_set_theme(&s, "pixel");
	CHECK_EQ(s.game_list, PP_SET_THEME);
	CHECK_EQ(s.theme_flip, 0);
	/* With a theme whose own is Shelf, a step goes to Flip. */
	CHECK(pp_setting_step(&s, SET_GAME_LIST, 1)); CHECK_EQ(s.game_list, PP_GAME_LIST_FLIP);
}

/* Preview video delay and Game picture: the values, the file (written only when not the default) and which of a
 * game's pictures are shown (gamepic.h). */
void test_settings_picture(void)
{
	struct pp_settings s, t;
	char v[96], buf[2048], out[256];
	pp_settings_defaults(&s);
	CHECK_EQ(s.video_delay_ms, 800); CHECK_EQ(s.game_picture, GP_BOXART);
	CHECK(pp_settings_format(&s, buf, sizeof buf) > 0);
	CHECK(!strstr(buf, "video_delay_ms") && !strstr(buf, "game_picture"));
	pp_setting_value(&s, SET_VIDEO_DELAY, v, sizeof v); CHECK_STR(v, "0.8 s");
	pp_setting_value(&s, SET_GAME_PICTURE, v, sizeof v); CHECK_STR(v, "Box art");
	CHECK(pp_setting_step(&s, SET_VIDEO_DELAY, 1)); CHECK_EQ(s.video_delay_ms, 1000);
	CHECK(pp_setting_step(&s, SET_VIDEO_DELAY, 1));
	pp_setting_value(&s, SET_VIDEO_DELAY, v, sizeof v); CHECK_STR(v, "2 s");
	CHECK(pp_setting_step(&s, SET_GAME_PICTURE, -1)); CHECK_EQ(s.game_picture, GP_MIX_SHOT_LOGO);
	pp_setting_value(&s, SET_GAME_PICTURE, v, sizeof v); CHECK_STR(v, "Screenshot and logo");
	CHECK(pp_setting_step(&s, SET_GAME_PICTURE, -1)); CHECK_EQ(s.game_picture, GP_MIX_TITLE);
	int n = pp_settings_format(&s, buf, sizeof buf);
	CHECK(strstr(buf, "\nvideo_delay_ms=2000\ngame_picture=mix-title\n") != NULL);
	pp_settings_defaults(&t);
	pp_settings_parse(&t, buf, (size_t)n);
	CHECK(!memcmp(&s, &t, sizeof s));
	parse(&t, "video_delay_ms=499\nvideo_delay_ms=10001\nvideo_delay_ms=2s\ngame_picture=mix\ngame_picture=\n");
	CHECK_EQ(t.video_delay_ms, 2000); CHECK_EQ(t.game_picture, GP_MIX_TITLE);
	for (int i = 0; i < n; i++) CHECK_EQ(pp_settings_format(&s, buf, (size_t)i), -1); /* never past a short buffer */
	s.game_video = 0;
	CHECK(pp_setting_locked(&s, SET_VIDEO_DELAY) && !pp_setting_step(&s, SET_VIDEO_DELAY, 1));
	CHECK(!pp_setting_locked(&s, SET_GAME_PICTURE));

	static const char *const all[GP_KINDS] = { "art", "3d", "shot", "title", "logo" }, *const none[GP_KINDS] = { "", "", "", "", "" };
	static const char *const want[GP_COUNT] = { "art", "3d", "shot", "title", "logo", "\x1f" "shot\x1f" "3d\x1f" "logo", "\x1f" "title\x1f" "3d\x1f",
		"\x1f" "shot\x1f\x1f" "logo" };
	for (int i = 0; i < GP_COUNT; i++) {
		gp_choose(i, all, out, sizeof out); CHECK_STR(out, want[i]);
		gp_choose(i, none, out, sizeof out); CHECK_STR(out, "");
		if (i >= GP_KINDS) continue;
		/* nothing stands in for a missing picture */
		const char *others[GP_KINDS];
		for (int k = 0; k < GP_KINDS; k++) others[k] = k == i ? "" : all[k];
		gp_choose(i, others, out, sizeof out); CHECK_STR(out, "");
	}
	/* A mix without a piece: its place marked, the box art no 3D box, the title screen no screenshot. */
	static const char *const some[GP_KINDS] = { "art", "", "", "title", "logo" }, *const art[GP_KINDS] = { "art", "", "", "", "" };
	gp_choose(GP_MIX_SHOT, some, out, sizeof out); CHECK_STR(out, "\x1f/\x1f/\x1f" "logo");
	gp_choose(GP_MIX_TITLE, some, out, sizeof out); CHECK_STR(out, "\x1f" "title\x1f/\x1f");
	gp_choose(GP_MIX_SHOT_LOGO, some, out, sizeof out); CHECK_STR(out, "\x1f/\x1f\x1f" "logo");
	for (int i = GP_MIX_SHOT; i < GP_COUNT; i++) { gp_choose(i, art, out, sizeof out); CHECK_STR(out, ""); }
	CHECK_EQ(gp_dirs(GP_BOXART), MD_BOXART | MD_MEDIA | MD_PORT_DIRS | MD_ES_IMAGES | MD_IMGS | MD_T_COVERS); CHECK_EQ(gp_dirs(-1), gp_dirs(GP_BOXART));
	CHECK_EQ(gp_dirs(GP_BOX3D), MD_BOX3D | MD_T_3DBOXES); CHECK_EQ(gp_dirs(GP_LOGO), MD_LOGOS | MD_ES_IMAGES | MD_T_MARQUEES);
	CHECK_EQ(gp_dirs(GP_MIX_SHOT), MD_SHOTS | MD_BOX3D | MD_LOGOS | MD_ES_IMAGES | MD_T_SHOTS | MD_T_3DBOXES | MD_T_MARQUEES);
	CHECK_EQ(gp_dirs(GP_MIX_TITLE), MD_TITLES | MD_BOX3D | MD_ES_IMAGES | MD_T_TITLES | MD_T_3DBOXES);
	gp_choose(GP_MIX_SHOT, all, out, 8); CHECK_STR(out, "");
}
