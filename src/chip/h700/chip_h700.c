/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the H700's table (chip.h): the Anbernic RG SP, RG34XX and RG40XXH on PaperPlane's Linux 7.2. Each
 * value's evidence is in kernel_h700_mainline.h. */
#include "chip.h"
#include "input.h"
#include "kernel_h700_mainline.h"

static const struct pp_keymap g_keys[] = { PP_KEY_MAP };

const struct pp_chip pp_chip_h700 = {
	.id = PP_CHIP_ID_H700,
	.name = "h700",
	.compatible = "allwinner,sun50i-h700", /* the last of the RG SP's and the RG34XX's root compatible (their trees) */
	.panel_w = PP_PANEL_W, .panel_h = PP_PANEL_H,
	.rot180 = PP_DEFAULT_ROT180,
	.fb_alpha = PP_FB_ALPHA,
	.kms_driver = PP_KMS_DRIVER,
	.kms_early = 0,
	.fb0_black = 1,
	.keys = g_keys, .nkeys = (int)(sizeof g_keys / sizeof g_keys[0]),
	.key_a = PP_KEY_A,
	.f_name = PP_F_NAME,
	.thumbs = 1, /* L3 and R3, on a model with sticks */
	.hwtest = PP_HWTEST_MODE,
	.gpu_device = PP_GPU_DEVICE,
	.ra_log_keep = 0,
	.ra_log_mesa = 0,
	.game_wake_light_first = PP_GAME_WAKE_LIGHT_FIRST,
	.wake_alarm_rtc1 = PP_WAKE_ALARM_RTC1,
	.sleep_tests = PP_SLEEP_TESTS,
	.hdmi = PP_HDMI,
	.bluetooth = PP_BLUETOOTH,
	.sound_lead_ms = PP_SOUND_LEAD_MS,
	.rot180_env = NULL,
	/* The power supply class's usual files, read only when the device's fact PP_RECORD_SUPPLIES lists fixed files (the
	 * RG SP's and the RG34XX's is empty: the supplies by their type, battery.c). */
	.bat_capacity = "battery/capacity", .bat_status = "battery/status", .bat_voltage = "battery/voltage_now",
	.bat_usb_online = "usb/online", .bat_ac_online = "ac/online",
};
