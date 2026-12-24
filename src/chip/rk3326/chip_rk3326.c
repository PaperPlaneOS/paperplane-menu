/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the RK3326's table (chip.h): the A10 Mini V4 and the R36S on PaperPlane's Linux 7.2. Each value's
 * evidence is in kernel_rk3326_mainline.h, or with the comment here. */
#include "chip.h"
#include "input.h"
#include "kernel_rk3326_mainline.h"

/* The V4's buttons (its device tree, the odroidgo3-joypad driver's codes; the R36S's tree the same). */
static const struct pp_keymap g_keys[] = {
	{ 544, B_UP }, { 545, B_DOWN }, { 546, B_LEFT }, { 547, B_RIGHT },
	{ 305, B_A }, { 304, B_B }, { 307, B_X }, { 308, B_Y },
	{ 310, B_L1 }, { 311, B_R1 }, { 312, B_L2 }, { 313, B_R2 },
	{ 704, B_SELECT }, { 705, B_START }, { 708, B_F },
	{ 115, B_VOLUP }, { 114, B_VOLDOWN }, { 116, B_POWER },
	/* L3 and R3 (pressing a stick), BTN_TRIGGER_HAPPY3 and 4: joydev numbers them 14 and 15 (by code), RetroArch's
	 * input_player1_l3_btn and r3_btn (retroarch.cfg, frontend/chips/rk3326.json). The V4's device tree labels 706
	 * BTN_THUMBL and 707 BTN_THUMBR, as placeholders (no sticks); the R36S's the other way round
	 * (PaperPlane's rk3326-a10mini-v4-linux.dts and rk3326-r36s-panel0-linux.dts). Which the R36S sends is not known.
	 * Only Settings > Input test shows them, and only with their stick (input_test.h). */
	{ 706, B_L3 }, { 707, B_R3 },
};

const struct pp_chip pp_chip_rk3326 = {
	.id = PP_CHIP_ID_RK3326,
	.name = "rk3326",
	.compatible = "rockchip,rk3326", /* the last of every RK3326 tree's root compatible (PaperPlane's chips/rk3326/kernel/dts) */
	/* The host build's stand-in panel, the V4's 720x540 (a device's image gives pp_screen=WxH), and its mounting, a
	 * half turn (the R36S's command line has pp_rotate=0); fb0 written with the alpha byte 0. */
	.panel_w = 720, .panel_h = 540,
	.rot180 = 1,
	.fb_alpha = 0,
	.kms_driver = PP_KMS_DRIVER,
	.kms_early = PP_KMS_EARLY,
	.fb0_black = 1,
	.keys = g_keys, .nkeys = (int)(sizeof g_keys / sizeof g_keys[0]),
	.key_a = 305, /* BTN_EAST, the A button */
	.f_name = "F", /* the V4's and the R36S's: the button printed F */
	.thumbs = 1,
	.hwtest = 0,
	.gpu_device = PP_GPU_DEVICE,
	.ra_log_keep = PP_RA_LOG_KEEP,
	.ra_log_mesa = PP_RA_LOG_MESA,
	.game_wake_light_first = 0, /* the sound first, then the light */
	.wake_alarm_rtc1 = 0,
	.sleep_tests = 0,
	.hdmi = 0,
	.bluetooth = 0,
	.card_waiting = "devices/platform/ff380000.mmc/card_waiting", /* PaperPlane's kernel patch 1024 */
	.sound_lead_ms = PP_SOUND_LEAD_MS,
	.rot180_env = PP_PORTS_ROT180_ENV,
	.bat_capacity = PP_BAT_CAPACITY, .bat_status = PP_BAT_STATUS, .bat_voltage = PP_BAT_VOLTAGE,
	.bat_usb_online = PP_BAT_USB_ONLINE, .bat_ac_online = NULL,
};
