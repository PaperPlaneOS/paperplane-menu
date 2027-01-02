/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the side's slide switch (side_switch.h). */
#include "side_switch.h"

#include <pthread.h>
#include <stdlib.h>

#include "platform.h"
#include "pp.h"
#include "settings.h"

/* The worker reads the settings while the main thread reads the switch: one lock over both. */
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_pos = -1;                     /* -1: no switch seen */
static int g_known, g_use, g_warmth, g_day, g_night; /* the settings, once known */
static int g_changed;
static int g_mute = -1, g_warm = -1, g_light = -1;   /* as last done; -1 nothing yet */

static void apply(void)
{
	if (!g_known || g_pos < 0) return;
	const int mute = g_pos && g_use != PP_SWITCH_NIGHT, night = g_pos && g_use != PP_SWITCH_MUTE;
	const int warm = night ? g_warmth : 0, light = night ? g_night : g_day;
	if (mute != g_mute) {
		g_mute = mute;
		pp_mute_switch(mute);
	}
	if (warm != g_warm) {
		/* The first time only when it is on: a device starts with its own colours. */
		if (warm || g_warm > 0) pp_night_set(warm);
		g_warm = warm;
	}
	pp_settings_night(night);
	if (light != g_light) {
		if (g_light >= 0 || night) {
			pp_brightness_set(light);
			g_changed = 1;
		}
		g_light = light;
	}
}

void pp_side_switch_event(int on)
{
	pthread_mutex_lock(&g_lock);
	g_pos = on != 0;
	apply();
	pthread_mutex_unlock(&g_lock);
}

void pp_side_switch_settings(const struct pp_settings *s)
{
	pthread_mutex_lock(&g_lock);
	g_use = s->side_switch;
	g_warmth = s->night_warmth;
	g_day = s->brightness;
	g_night = s->night_brightness;
	g_known = 1;
	apply();
	pthread_mutex_unlock(&g_lock);
}

int pp_side_switch_changed(void)
{
	pthread_mutex_lock(&g_lock);
	const int was = g_changed;
	g_changed = 0;
	pthread_mutex_unlock(&g_lock);
	return was;
}

int pp_side_switch_present(void)
{
#ifdef PP_HOST
	if (getenv("PP_SIDE_SWITCH")) return 1;
#endif
	pthread_mutex_lock(&g_lock);
	const int have = g_pos >= 0;
	pthread_mutex_unlock(&g_lock);
	return have;
}

void pp_side_switch_reset(void)
{
	g_pos = g_mute = g_warm = g_light = -1;
	g_known = g_changed = 0;
	pp_settings_night(0);
}
