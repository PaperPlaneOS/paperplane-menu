/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: settings. */
#include "idle.h"
#include "lang.h"
#include "cellfont.h"
#include "settings.h"
#include "theme.h"
#include "tz.h"
#include "unit.h"

void test_settings(void)
{
	struct pp_settings s, t;
	char buf[512], v[64];
	pp_settings_defaults(&s);
	CHECK_EQ(s.volume, 14);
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
	               "background=charcoal\naccent=green\nfont=ubuntu\ntext_size=normal\nresume_game=on\ngame_switcher=on\nbutton_sounds=on\npsp_emulator=standalone\n"
	               "diagnostic_logs=off\nlanguage=en\nscreensaver_s=120\nscreensaver_sound=0\n");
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

	/* Keys this build does not know are read as unknown and never written back. */
	pp_settings_defaults(&s);
	parse(&s, "screen_off_s=60\nsleep=on\npoweroff_s=600\nutc_offset_min=330\nsystems_view=grid\n");
	CHECK_EQ(s.sleep_after_s, 60); CHECK_EQ(s.time_zone, pp_zone_utc()); CHECK_EQ(s.systems_view, VIEW_LIST);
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
	/* Times not among Power off delay's choices go to the nearest one, a tie to the shorter. */
	static const int from[][2] = { { 3600, 3600 }, { 21600, 14400 }, { 86400, 28800 }, { 7 * 86400, 28800 },
		{ 60, 300 }, { 450, 300 }, { 451, 600 }, { 5400, 3600 }, { 5401, 7200 }, { 20000, 14400 }, { 21601, 28800 } };
	for (size_t i = 0; i < sizeof from / sizeof from[0]; i++) {
		char line[48];
		pp_settings_defaults(&s);
		snprintf(line, sizeof line, "sleep_poweroff_s=%d\n", from[i][0]);
		parse(&s, line);
		CHECK_EQ(s.sleep_poweroff_s, from[i][1]);
	}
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
	CHECK_STR(pp_setting_label(SET_GAME_VIDEO), "Show game video");
	CHECK_STR(pp_setting_label(SET_GAME_VIDEO_AUDIO), "Game video audio");
	pp_settings_defaults(&s);
	pp_setting_value(&s, SET_GAME_VIDEO, v, sizeof v); CHECK_STR(v, "On");
	pp_setting_value(&s, SET_GAME_VIDEO_AUDIO, v, sizeof v); CHECK_STR(v, "On");
	CHECK(pp_setting_step(&s, SET_GAME_VIDEO, 1)); CHECK_EQ(s.game_video, 0);
	CHECK(pp_setting_step(&s, SET_GAME_VIDEO, -1)); CHECK_EQ(s.game_video, 1);
	CHECK(pp_setting_step(&s, SET_GAME_VIDEO_AUDIO, 1)); CHECK_EQ(s.game_video_audio, 0);
}

/* Theme and Accent colour. */
void test_settings_view_accent(void)
{
	struct pp_settings s, t;
	char buf[512], v[64];
	pp_settings_defaults(&s);
	CHECK_EQ(s.systems_view, VIEW_LIST); /* the first frame and the systems page as before */
	CHECK_EQ(s.accent, PP_THEME_DEFAULT);
	CHECK_EQ(pp_theme_accent(s.accent), 0x15803D); /* Green */
	/* A settings file without Theme and Accent colour, word for word: everything kept, the two at their
	 * defaults. */
	const char *older = "volume=9\nbrightness=7\nscreen_off_s=120\nsleep_after_s=300\nsleep_poweroff_s=3600\n"
	                    "power_button=off\nclock=12\ntime_zone=Asia/Kolkata\ngame_video=off\ngame_video_audio=on\n";
	parse(&s, older);
	CHECK_EQ(s.volume, 9); CHECK_EQ(s.game_video, 0); CHECK_EQ(s.game_video_audio, 1);
	CHECK_EQ(s.systems_view, VIEW_LIST); CHECK_EQ(s.accent, PP_THEME_DEFAULT);
	/* Written back: those lines unchanged and in order, the new ones after them. */
	int n = pp_settings_format(&s, buf, sizeof buf);
	const char *older_out = "volume=9\nbrightness=7\nscreen_off_s=120\nsleep_after_s=300\nsleep_poweroff_s=3600\n"
	                        "power_button=off\nclock=12\ntime_zone=Asia/Kolkata\ngame_video=off\ngame_video_audio=on\n";
	CHECK(n > 0 && !strncmp(buf, older_out, strlen(older_out)));
	CHECK_STR(buf + strlen(older_out), "theme=hangar-list\nbackground=charcoal\naccent=green\nfont=ubuntu\ntext_size=normal\nresume_game=on\ngame_switcher=on\n"
	                                   "button_sounds=on\npsp_emulator=standalone\ndiagnostic_logs=off\nlanguage=en\nscreensaver_s=120\n"
	                                   "screensaver_sound=0\n");
	/* Every preset and every view round trip. */
	for (int a = 0; a < PP_THEME_COUNT; a++) {
		for (int view = VIEW_LIST; view < PP_VIEW_COUNT; view++) {
			s.accent = a; s.systems_view = view;
			n = pp_settings_format(&s, buf, sizeof buf);
			pp_settings_defaults(&t);
			pp_settings_parse(&t, buf, (size_t)n);
			CHECK(!memcmp(&s, &t, sizeof s));
		}
	}
	/* Unknown words leave the setting; spaces and CR after the word are fine. */
	pp_settings_defaults(&s);
	parse(&s, "systems_view=tiles\naccent=pink\naccent=\nsystems_view=gridx\naccent=Rose\n");
	CHECK_EQ(s.systems_view, VIEW_LIST); CHECK_EQ(s.accent, PP_THEME_DEFAULT);
	parse(&s, "theme=hangar-grid \r\naccent=violet\r\n");
	CHECK_EQ(s.systems_view, VIEW_GRID); CHECK_EQ(s.accent, 5);
	/* The page: "Theme", in place of the older "Systems view". */
	CHECK_STR(pp_setting_label(SET_THEME), "Theme");
	CHECK_STR(pp_setting_label(SET_ACCENT), "Accent colour");
	pp_settings_defaults(&s);
	pp_setting_value(&s, SET_THEME, v, sizeof v); CHECK_STR(v, "Hangar - List");
	pp_setting_value(&s, SET_ACCENT, v, sizeof v); CHECK_STR(v, "Green");
	CHECK(pp_setting_step(&s, SET_THEME, 1)); CHECK_EQ(s.systems_view, VIEW_GRID);
	pp_setting_value(&s, SET_THEME, v, sizeof v); CHECK_STR(v, "Hangar - Grid");
	CHECK(pp_setting_step(&s, SET_THEME, -1)); CHECK_EQ(s.systems_view, VIEW_LIST);
	/* Accent goes round the presets both ways. */
	const char *names[PP_THEME_COUNT] = { "Blue", "Teal", "Green", "Amber", "Rose", "Violet" };
	for (int i = 1; i <= PP_THEME_COUNT; i++) {
		CHECK(pp_setting_step(&s, SET_ACCENT, 1));
		pp_setting_value(&s, SET_ACCENT, v, sizeof v);
		CHECK_STR(v, names[(PP_THEME_DEFAULT + i) % PP_THEME_COUNT]);
	}
	CHECK(pp_setting_step(&s, SET_ACCENT, -1)); CHECK_EQ(s.accent, PP_THEME_DEFAULT - 1);
	/* An index out of range (never from a file) shows and saves as the default. */
	s.accent = 99;
	pp_setting_value(&s, SET_ACCENT, v, sizeof v); CHECK_STR(v, "Green");
	CHECK_EQ(pp_theme_accent(99), 0x15803D); CHECK_EQ(pp_theme_accent(-1), 0x15803D);

	/* Background: Charcoal by default; every palette's key round trips; unknown words leave it; the row goes round the
	 * six both ways and shows each palette's name. */
	pp_settings_defaults(&s);
	CHECK_EQ(s.background, PP_BG_DEFAULT);
	for (int b = 0; b < PP_BG_COUNT; b++) {
		s.background = b;
		n = pp_settings_format(&s, buf, sizeof buf);
		CHECK(strstr(buf, "\ntheme=hangar-list\nbackground=") != NULL);
		pp_settings_defaults(&t);
		pp_settings_parse(&t, buf, (size_t)n);
		CHECK_EQ(t.background, b);
	}
	pp_settings_defaults(&s);
	parse(&s, "background=slate \r\n");
	CHECK_EQ(s.background, 2);
	parse(&s, "background=grey\nbackground=\nbackground=White\n");
	CHECK_EQ(s.background, 2);
	parse(&s, "background=off-white\n"); /* no longer a background: left as it was */
	CHECK_EQ(s.background, 2);
	CHECK_STR(pp_setting_label(SET_BACKGROUND), "Background");
	const char *bg_names[PP_BG_COUNT] = { "Charcoal", "Black", "Slate", "White", "Beige", "Sand" };
	pp_settings_defaults(&s);
	pp_setting_value(&s, SET_BACKGROUND, v, sizeof v); CHECK_STR(v, "Charcoal");
	for (int i = 1; i <= PP_BG_COUNT; i++) {
		CHECK(pp_setting_step(&s, SET_BACKGROUND, 1));
		pp_setting_value(&s, SET_BACKGROUND, v, sizeof v);
		CHECK_STR(v, bg_names[i % PP_BG_COUNT]);
	}
	CHECK(pp_setting_step(&s, SET_BACKGROUND, -1)); CHECK_EQ(s.background, PP_BG_COUNT - 1);
	s.background = 99; /* out of range (never from a file): shows and saves as the default */
	pp_setting_value(&s, SET_BACKGROUND, v, sizeof v); CHECK_STR(v, "Charcoal");
	n = pp_settings_format(&s, buf, sizeof buf);
	CHECK(n > 0 && strstr(buf, "background=charcoal\n") != NULL);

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

	/* Font: Ubuntu by default, one of the fonts' words, anything else leaves it; it round trips, after accent, and
	 * goes round the five both ways, the fonts' own names shown untranslated. */
	pp_settings_defaults(&s);
	CHECK_EQ(s.font, PP_FONT_UBUNTU);
	pp_setting_value(&s, SET_FONT, v, sizeof v); CHECK_STR(v, "Ubuntu");
	parse(&s, "font=rounded\n");
	CHECK_EQ(s.font, 1);
	parse(&s, "font=round\nfont=\nfont=Classic\nfont=spleen\nfont=ubuntu-mono\n");
	CHECK_EQ(s.font, 1);
	parse(&s, "font=classic \r\n");
	CHECK_EQ(s.font, 0);
	s.font = 1; /* a file without the key: the current value kept */
	parse(&s, "volume=3\n");
	CHECK_EQ(s.font, 1);
	n = pp_settings_format(&s, buf, sizeof buf);
	const char *font_line = strstr(buf, "\nfont=rounded\ntext_size=");
	CHECK(n > 0 && font_line && strstr(buf, "\naccent=") && strstr(buf, "\naccent=") < font_line); /* after accent */
	pp_settings_defaults(&t);
	pp_settings_parse(&t, buf, (size_t)n);
	CHECK(!memcmp(&s, &t, sizeof s));
	CHECK_STR(pp_setting_label(SET_FONT), "Font");
	pp_setting_value(&s, SET_FONT, v, sizeof v); CHECK_STR(v, "Rounded");
	const char *fonts[] = { "Recursive", "Ubuntu", "Departure", "Classic", "Rounded" };
	const char *words[] = { "recursive", "ubuntu", "departure", "classic", "rounded" };
	for (int i = 0; i < 5; i++) {
		CHECK(pp_setting_step(&s, SET_FONT, 1));
		pp_setting_value(&s, SET_FONT, v, sizeof v);
		CHECK_STR(v, fonts[i]);
		n = pp_settings_format(&s, buf, sizeof buf);
		char want[32];
		snprintf(want, sizeof want, "\nfont=%s\n", words[i]);
		CHECK(n > 0 && strstr(buf, want) != NULL);
		pp_settings_defaults(&t);
		pp_settings_parse(&t, buf, (size_t)n);
		CHECK(!memcmp(&s, &t, sizeof s));
	}
	CHECK(pp_setting_step(&s, SET_FONT, -1)); CHECK_EQ(s.font, PP_FONT_CLASSIC);
	pp_setting_value(&s, SET_FONT, v, sizeof v); CHECK_STR(v, "Classic");
	CHECK(pp_setting_step(&s, SET_FONT, -1)); CHECK_EQ(s.font, PP_FONT_DEPARTURE);
}

/* The Theme setting, and an old file's Systems view as its Hangar choice. */
void test_settings_theme(void)
{
	struct pp_settings s;
	char buf[512], v[64];
	pp_settings_defaults(&s);
	CHECK_EQ(s.systems_view, VIEW_LIST); /* "Hangar - List" stays the default */
	/* Round the four both ways, from the default. */
	static const char *const names[] = { "Hangar - List", "Hangar - Grid", "Art Book Next", "Pixel" };
	for (int i = 1; i <= 4; i++) {
		CHECK(pp_setting_step(&s, SET_THEME, 1));
		pp_setting_value(&s, SET_THEME, v, sizeof v);
		CHECK_STR(v, names[i % 4]);
	}
	CHECK(pp_setting_step(&s, SET_THEME, -1)); CHECK_EQ(s.systems_view, VIEW_PIXEL);
	/* Folders missing (pp_themes_look: a stat of each under PP_THEMES_DIR): those themes skipped both ways; a saved
	 * one shows as Hangar - List and steps from there; the setting itself is kept as read. */
	char root[300], dir[400];
	snprintf(root, sizeof root, "%s/pp-unit-themes-%d", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp", (int)getpid());
	snprintf(dir, sizeof dir, "%s/art-book-next", root);
	mkdir(root, 0700);
	mkdir(dir, 0700);
	setenv("PP_THEMES_DIR", root, 1);
	pp_themes_look(); /* Art Book Next there, Pixel not */
	CHECK(!pp_view_absent(VIEW_ARTBOOK) && pp_view_absent(VIEW_PIXEL) && !pp_view_absent(VIEW_LIST));
	CHECK_STR(pp_view_dir(VIEW_ARTBOOK), dir);
	CHECK_STR(pp_view_dir(VIEW_LIST), "");
	pp_setting_value(&s, SET_THEME, v, sizeof v); CHECK_STR(v, "Hangar - List");
	CHECK_EQ(s.systems_view, VIEW_PIXEL);
	CHECK(pp_setting_step(&s, SET_THEME, 1)); CHECK_EQ(s.systems_view, VIEW_GRID);
	CHECK(pp_setting_step(&s, SET_THEME, 1)); CHECK_EQ(s.systems_view, VIEW_ARTBOOK);
	CHECK(pp_setting_step(&s, SET_THEME, 1)); CHECK_EQ(s.systems_view, VIEW_LIST);
	CHECK(pp_setting_step(&s, SET_THEME, -1)); CHECK_EQ(s.systems_view, VIEW_ARTBOOK);
	rmdir(dir);
	pp_themes_look(); /* neither: the two Hangar values only */
	CHECK(pp_view_absent(VIEW_ARTBOOK) && pp_view_absent(VIEW_PIXEL));
	pp_setting_value(&s, SET_THEME, v, sizeof v); CHECK_STR(v, "Hangar - List");
	CHECK(pp_setting_step(&s, SET_THEME, 1)); CHECK_EQ(s.systems_view, VIEW_GRID);
	CHECK(pp_setting_step(&s, SET_THEME, 1)); CHECK_EQ(s.systems_view, VIEW_LIST);
	CHECK(pp_setting_step(&s, SET_THEME, -1)); CHECK_EQ(s.systems_view, VIEW_GRID);
	CHECK(pp_setting_step(&s, SET_THEME, -1)); CHECK_EQ(s.systems_view, VIEW_LIST);
	s.systems_view = VIEW_ARTBOOK;
	CHECK(pp_setting_step(&s, SET_THEME, -1)); CHECK_EQ(s.systems_view, VIEW_GRID);
	char dir2[400];
	snprintf(dir2, sizeof dir2, "%s/pixel", root);
	mkdir(dir, 0700);
	mkdir(dir2, 0700);
	pp_themes_look(); /* both there: every theme offered */
	CHECK(!pp_view_absent(VIEW_ARTBOOK) && !pp_view_absent(VIEW_PIXEL));
	rmdir(dir);
	rmdir(dir2);
	rmdir(root);
	unsetenv("PP_THEMES_DIR");
	/* The words. */
	parse(&s, "theme=hangar-grid\n"); CHECK_EQ(s.systems_view, VIEW_GRID);
	parse(&s, "theme=art-book-next \r\n"); CHECK_EQ(s.systems_view, VIEW_ARTBOOK);
	parse(&s, "theme=pixel\n"); CHECK_EQ(s.systems_view, VIEW_PIXEL);
	parse(&s, "theme=hangar-list\n"); CHECK_EQ(s.systems_view, VIEW_LIST);
	parse(&s, "theme=art-book\ntheme=Hangar-grid\ntheme=\n"); CHECK_EQ(s.systems_view, VIEW_LIST); /* unknown words: kept */
	pp_settings_defaults(&s);
	s.systems_view = 7; /* out of range: written as the default */
	int n = pp_settings_format(&s, buf, sizeof buf);
	CHECK(n > 0 && strstr(buf, "theme=hangar-list\n"));
	CHECK_STR(pp_view_word(VIEW_ARTBOOK), "art-book-next");
	CHECK_STR(pp_view_word(VIEW_PIXEL), "pixel");
	CHECK(pp_view_carousel(VIEW_ARTBOOK) && pp_view_carousel(VIEW_PIXEL) && !pp_view_carousel(VIEW_LIST) && !pp_view_carousel(VIEW_GRID));
}

/* PP_READ_THEME: a theme line with one of the four words only (the first start's theme picker, theme_picker.h). */
void test_settings_theme_saved(void)
{
	struct pp_settings s;
	char buf[512];
	pp_settings_defaults(&s);
	CHECK_EQ(pp_settings_parse(&s, "", 0), 0);
	const char *t = "volume=10\naccent=teal\ntext_size=large\n";
	CHECK_EQ(pp_settings_parse(&s, t, strlen(t)), 0); /* a file without a theme line */
	t = "theme=art-book\ntheme=\ntheme=Hangar-grid\n";
	CHECK_EQ(pp_settings_parse(&s, t, strlen(t)), 0); /* none of the words */
	t = "volume=3\ntheme=hangar-list\n";
	CHECK_EQ(pp_settings_parse(&s, t, strlen(t)), PP_READ_THEME);
	t = "theme=art-book-next\r\n";
	CHECK_EQ(pp_settings_parse(&s, t, strlen(t)), PP_READ_THEME);
	CHECK_EQ(s.systems_view, VIEW_ARTBOOK);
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

/* Settings > Diagnostic logs (diag_logs.h): Off by default and for a file without the line; on and off kept through a
 * write and a read, a word that is neither leaves it; Left and Right flip it, "On" and "Off" as shown. */
void test_settings_diag_logs(void)
{
	struct pp_settings s, t;
	char buf[512], v[64];
	pp_settings_defaults(&s);
	CHECK_EQ(s.diag_logs, 0);
	parse(&s, "volume=3\nbutton_sounds=off\npsp_emulator=retroarch\n"); /* a file from before: Off */
	CHECK_EQ(s.diag_logs, 0);
	parse(&s, "diagnostic_logs=on\n");
	CHECK_EQ(s.diag_logs, 1);
	parse(&s, "diagnostic_logs=yes\n"); /* not a value: left as it was */
	CHECK_EQ(s.diag_logs, 1);
	parse(&s, "diagnostic_logs=on \r\n");
	CHECK_EQ(s.diag_logs, 1);
	int n = pp_settings_format(&s, buf, sizeof buf);
	CHECK(n > 0 && strstr(buf, "\npsp_emulator=retroarch\ndiagnostic_logs=on\n"));
	pp_settings_defaults(&t);
	pp_settings_parse(&t, buf, (size_t)n);
	CHECK(!memcmp(&s, &t, sizeof s));
	parse(&s, "diagnostic_logs=off\n");
	CHECK_EQ(s.diag_logs, 0);
	CHECK_STR(pp_setting_label(SET_DIAG_LOGS), "Diagnostic logs");
	pp_setting_value(&s, SET_DIAG_LOGS, v, sizeof v); CHECK_STR(v, "Off");
	CHECK(pp_setting_step(&s, SET_DIAG_LOGS, 1)); CHECK_EQ(s.diag_logs, 1);
	pp_setting_value(&s, SET_DIAG_LOGS, v, sizeof v); CHECK_STR(v, "On");
	CHECK(pp_setting_step(&s, SET_DIAG_LOGS, -1)); CHECK_EQ(s.diag_logs, 0);
	/* The longest file still fits the worker's buffer (worker.c save_settings: 512 bytes). */
	pp_settings_defaults(&s);
	s.sleep_after_s = 900; s.diag_logs = 1; s.psp_emulator = PSP_RETROARCH;
	s.time_zone = pp_zone_find("America/Argentina/Buenos_Aires") >= 0 ? pp_zone_find("America/Argentina/Buenos_Aires") : s.time_zone;
	CHECK(pp_settings_format(&s, buf, 512) > 0);
}

/* Settings > PSP emulator (psp_sa.h): Standalone by default and for a file without the line; the word kept through a
 * write and a read; the row after "Game switcher"; Left and Right flip it. */
void test_settings_psp_emulator(void)
{
	struct pp_settings s, t;
	char buf[1024], v[32];
	pp_settings_defaults(&s);
	CHECK_EQ(s.psp_emulator, PSP_STANDALONE);
	parse(&s, "volume=3\nbutton_sounds=off\n"); /* a file without the line: Standalone */
	CHECK_EQ(s.psp_emulator, PSP_STANDALONE);
	parse(&s, "psp_emulator=retroarch\n");
	CHECK_EQ(s.psp_emulator, PSP_RETROARCH);
	parse(&s, "psp_emulator=standalone\n");
	CHECK_EQ(s.psp_emulator, PSP_STANDALONE);
	parse(&s, "psp_emulator=fast\n"); /* not a value: left as it was */
	CHECK_EQ(s.psp_emulator, PSP_STANDALONE);
	int n = pp_settings_format(&s, buf, sizeof buf);
	CHECK(n > 0 && strstr(buf, "\nbutton_sounds=off\npsp_emulator=standalone\n"));
	pp_settings_defaults(&t);
	pp_settings_parse(&t, buf, (size_t)n);
	CHECK_EQ(t.psp_emulator, PSP_STANDALONE);
	CHECK(!memcmp(&s, &t, sizeof s));
	parse(&s, "psp_emulator=retroarch\n");
	CHECK_EQ(s.psp_emulator, PSP_RETROARCH);
	CHECK_STR(pp_setting_label(SET_PSP_EMULATOR), "PSP emulator");
	CHECK_EQ(SET_PSP_EMULATOR, SET_GAME_SWITCHER + 1);
	pp_setting_value(&s, SET_PSP_EMULATOR, v, sizeof v); CHECK_STR(v, "RetroArch");
	CHECK(pp_setting_step(&s, SET_PSP_EMULATOR, 1)); CHECK_EQ(s.psp_emulator, PSP_STANDALONE);
	pp_setting_value(&s, SET_PSP_EMULATOR, v, sizeof v); CHECK_STR(v, "Standalone");
	CHECK(pp_setting_step(&s, SET_PSP_EMULATOR, -1)); CHECK_EQ(s.psp_emulator, PSP_RETROARCH);
	CHECK(pp_setting_step(&s, SET_PSP_EMULATOR, -1)); CHECK_EQ(s.psp_emulator, PSP_STANDALONE);
	pp_settings_defaults(&t);
	parse(&t, "volume=3\npsp_emulator=\n"); /* the line damaged: the default, as any setting's bad line */
	CHECK_EQ(t.psp_emulator, PSP_STANDALONE);
}

/* Sleep delay while Screen off delay is Never: shown as a dimmed Never and not stepped, its own value kept for when
 * Screen off delay gets a time again. Power off delay is never dimmed: any sleep starts it. */
void test_settings_locked_timers(void)
{
	struct pp_settings s;
	char v[64];
	pp_settings_defaults(&s);
	for (int i = 0; i < SET_COUNT; i++) CHECK(!pp_setting_locked(&s, (enum pp_setting_id)i)); /* the defaults: none */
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
