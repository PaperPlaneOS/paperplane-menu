/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: the side's slide switch and night mode (side_switch.h, settings.h, kernel_a133p_mainline.h). The hooks it
 * calls are the ones below. */
#include <string.h>

#include "chip.h"
#include "kernel_a133p_mainline.h"
#include "platform.h"
#include "settings.h"
#include "side_switch.h"
#include "unit.h"

static int g_mute, g_warm, g_light, g_calls;
void pp_mute_switch(int on) { g_mute = on; g_calls++; }
void pp_night_set(int warmth) { g_warm = warmth; g_calls++; }
int pp_brightness_set(int level) { g_light = level; g_calls++; return 0; }

static void fresh(struct pp_settings *s)
{
	pp_side_switch_reset();
	pp_settings_defaults(s);
	g_mute = g_warm = g_light = -1;
	g_calls = 0;
}

void test_side_switch(void)
{
	struct pp_settings s;
	char v[64];

	/* A device without the switch: nothing is done, no row. */
	fresh(&s);
	pp_side_switch_settings(&s);
	CHECK_EQ(g_calls, 0);
	CHECK(!pp_side_switch_present());

	/* Mute, the default. Slid before the settings are known: done once they are. */
	fresh(&s);
	pp_side_switch_event(1);
	CHECK_EQ(g_calls, 0);
	CHECK(pp_side_switch_present());
	pp_side_switch_settings(&s);
	CHECK_EQ(g_mute, 1);
	CHECK_EQ(g_warm, -1);
	CHECK_EQ(g_light, -1);
	pp_side_switch_event(0);
	CHECK_EQ(g_mute, 0);

	/* Night mode: warm, with its own brightness, and never mute. */
	fresh(&s);
	s.side_switch = PP_SWITCH_NIGHT;
	pp_side_switch_event(0);
	pp_side_switch_settings(&s);
	CHECK_EQ(g_mute, 0);
	CHECK_EQ(g_warm, -1);
	CHECK_EQ(pp_settings_light(&s), 7);
	pp_side_switch_event(1);
	CHECK_EQ(g_mute, 0);
	CHECK_EQ(g_warm, 6);
	CHECK_EQ(g_light, 2);
	CHECK_EQ(pp_settings_light(&s), 2);
	/* Brightness is night mode's while it is on; the day's is kept. */
	CHECK(pp_setting_step(&s, SET_BRIGHTNESS, 1));
	CHECK_EQ(s.night_brightness, 3);
	CHECK_EQ(s.brightness, 7);
	pp_setting_value(&s, SET_BRIGHTNESS, v, sizeof v); CHECK_STR(v, "3");
	pp_side_switch_settings(&s);
	CHECK_EQ(g_light, 3);
	/* The warmth changes the picture at once. */
	CHECK(pp_setting_step(&s, SET_NIGHT_WARMTH, 1));
	pp_side_switch_settings(&s);
	CHECK_EQ(g_warm, 7);
	const int calls = g_calls;
	pp_side_switch_settings(&s); /* nothing new: nothing done */
	CHECK_EQ(g_calls, calls);
	CHECK(pp_side_switch_changed());
	CHECK(!pp_side_switch_changed());
	/* Slid back: the day's colours and brightness. */
	pp_side_switch_event(0);
	CHECK_EQ(g_warm, 0);
	CHECK_EQ(g_light, 7);
	CHECK_EQ(pp_settings_light(&s), 7);

	/* Both; then back to Mute with the switch still down. */
	fresh(&s);
	s.side_switch = PP_SWITCH_BOTH;
	pp_side_switch_settings(&s);
	pp_side_switch_event(1);
	CHECK_EQ(g_mute, 1);
	CHECK_EQ(g_warm, 6);
	s.side_switch = PP_SWITCH_MUTE;
	pp_side_switch_settings(&s);
	CHECK_EQ(g_mute, 1);
	CHECK_EQ(g_warm, 0);
	CHECK_EQ(g_light, 7);
	pp_side_switch_reset();

	/* The rows and the file. A default is not written. */
	char text[4096];
	pp_settings_defaults(&s);
	CHECK_STR(pp_setting_label(SET_SIDE_SWITCH), "Side switch");
	CHECK_STR(pp_setting_label(SET_NIGHT_WARMTH), "Night warmth");
	CHECK(pp_setting_locked(&s, SET_NIGHT_WARMTH));
	CHECK(pp_settings_format(&s, text, sizeof text) > 0);
	CHECK(!strstr(text, "side_switch") && !strstr(text, "night_"));
	CHECK(pp_setting_step(&s, SET_SIDE_SWITCH, 1));
	pp_setting_value(&s, SET_SIDE_SWITCH, v, sizeof v); CHECK_STR(v, "Night mode");
	CHECK(!pp_setting_locked(&s, SET_NIGHT_WARMTH));
	CHECK(pp_setting_step(&s, SET_SIDE_SWITCH, 1));
	pp_setting_value(&s, SET_SIDE_SWITCH, v, sizeof v); CHECK_STR(v, "Both");
	s.night_warmth = 9;
	s.night_brightness = 1;
	const int n = pp_settings_format(&s, text, sizeof text);
	CHECK(n > 0);
	struct pp_settings back;
	pp_settings_defaults(&back);
	pp_settings_parse(&back, text, (size_t)n);
	CHECK_EQ(back.side_switch, PP_SWITCH_BOTH);
	CHECK_EQ(back.night_warmth, 9);
	CHECK_EQ(back.night_brightness, 1);
	static const char bad[] = "side_switch=loud\nnight_warmth=11\nnight_brightness=0\n";
	pp_settings_parse(&back, bad, sizeof bad - 1);
	CHECK_EQ(back.side_switch, PP_SWITCH_BOTH);
	CHECK_EQ(back.night_warmth, 9);
	CHECK_EQ(back.night_brightness, 1);

	/* The gains: none at 0, never more than 1, always warmer. */
	int before[3], gain[3];
	pp_a133p_night_gains(0, before);
	CHECK(before[0] == 256 && before[1] == 256 && before[2] == 256);
	for (int w = 1; w <= PP_NIGHT_WARMTH_MAX; w++) {
		pp_a133p_night_gains(w, gain);
		CHECK(gain[0] == 256 && gain[1] < before[1] && gain[2] < before[2] && gain[2] < gain[1] && gain[2] > 0);
		memcpy(before, gain, sizeof before);
	}
}
