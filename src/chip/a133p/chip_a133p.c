/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the A133P's table (chip.h): the TrimUI Brick on PaperPlane's Linux 7.2. The facts are in
 * kernel_a133p_mainline.h. */
#include "chip.h"
#include "input.h"
#include "kernel_a133p_mainline.h"

static const struct pp_keymap g_keys[] = { PP_A133P_KEY_MAP };

const struct pp_chip pp_chip_a133p = {
	.id = PP_CHIP_ID_A133P,
	.name = "a133p",
	.compatible = "allwinner,sun50i-a100",
	.panel_w = PP_A133P_PANEL_W, .panel_h = PP_A133P_PANEL_H,
	.rot180 = 0,
	.fb_alpha = 0xFF000000u,
	.kms_driver = "sun4i-drm",
	.kms_early = 0,
	.fb0_black = 1,
	.keys = g_keys, .nkeys = (int)(sizeof g_keys / sizeof g_keys[0]),
	.key_a = 305,
	.f_name = "Menu",
	.thumbs = 0,
	.hwtest = 1,
	.gpu_device = PP_A133P_GPU_DEVICE,
	.gpu_module = PP_A133P_GPU_MODULE,
	.ra_log_keep = 0,
	.ra_log_mesa = 1,
	.game_wake_light_first = 1,
	.wake_alarm_rtc1 = 0, /* the SoC's RTC is rtc0, the only one */
	.sleep_tests = 0,
	.hdmi = 0,
	.bluetooth = 1,
	.sound_lead_ms = 60,
	.rot180_env = NULL,
	.bat_capacity = "battery/capacity", .bat_status = "battery/status", .bat_voltage = "battery/voltage_now",
	.bat_usb_online = "usb/online", .bat_ac_online = "ac/online",
};
