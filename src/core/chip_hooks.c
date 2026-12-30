/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: platform.h's and kernel_mainline.h's hooks, each the chip's own (chip.h). Every build that links
 * both chips' code (the device's, the host's). */
#include "chip.h"
#include "kernel_mainline.h"
#include "platform.h"

/* ---- the hooks: the chip's own (chip.h) ---- */

#define H700 pp_on_allwinner() /* the A133P's too */
int pp_audio_setup(void) { return H700 ? pp_h700_audio_setup() : pp_rk3326_audio_setup(); }
int pp_volume_set(int level) { return H700 ? pp_h700_volume_set(level) : pp_rk3326_volume_set(level); }
void pp_audio_ensure(const char *why) { if (H700) pp_h700_audio_ensure(why); else pp_rk3326_audio_ensure(why); }
int pp_brightness_set(int level) { return H700 ? pp_h700_brightness_set(level) : pp_rk3326_brightness_set(level); }
int pp_brightness_get(void) { return H700 ? pp_h700_brightness_get() : pp_rk3326_brightness_get(); }
int pp_backlight_power(int on) { return H700 ? pp_h700_backlight_power(on) : pp_rk3326_backlight_power(on); }
int pp_rtc_wakealarm(long long at) { return pp_on_h700() ? pp_h700_rtc_wakealarm(at) : pp_rk3326_rtc_wakealarm(at); }
void pp_performance_on(void) { if (H700) pp_h700_performance_on(); else pp_rk3326_performance_on(); }
void pp_jack_changed(int headphones) { if (H700) pp_h700_jack_changed(headphones); }
void pp_mute_switch(int on) { if (H700) pp_h700_mute_switch(on); }
void pp_night_set(int warmth) { if (pp_on_a133p()) pp_a133p_night_set(warmth); }
int pp_chip_gpu_load(void) { return H700 ? pp_h700_gpu_load() : pp_rk3326_gpu_load(); }
void pp_chip_gpu_after(void) { if (H700) pp_h700_gpu_after(); else pp_rk3326_gpu_after(); }
void pp_gpu_game_log(const char *at) { if (H700) pp_h700_gpu_game_log(at); else pp_rk3326_gpu_game_log(at); }
void pp_gpu_game_top(int on) { if (H700) pp_h700_gpu_game_top(on); } /* the RK3326's: kernel_mainline.h */
