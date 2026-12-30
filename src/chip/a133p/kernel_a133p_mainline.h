/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: an A133P handheld (the TrimUI Brick) and what the mainline kernel gives it: PaperPlane's Linux 7.2 with
 * the chip's own series (paperplane's chips/a133p). Included by this chip's sources only; the shared code reads the
 * chip's table (chip_a133p.c, chip.h).
 *
 * It is the H700's sibling: the same display driver (sun4i-drm), PWM light, power chip (AXP717) and sound driver, so
 * the light, the sound and the rest run the H700's code (kernel_h700_mainline.c) with what differs here. */
#ifndef PP_KERNEL_A133P_MAINLINE_H
#define PP_KERNEL_A133P_MAINLINE_H

/* The host build's stand-in panel; a device's image says its own (pp_screen=1024x768). */
#define PP_A133P_PANEL_W 1024
#define PP_A133P_PANEL_H 768

/* The Brick's device tree has the codes the buttons' names have: X BTN_NORTH 307, Y BTN_WEST 308, the other way round
 * than the H700 models'. Checked on a Brick with the text menu's Input test. F1 and F2 (704, 705) are not used. */
#define PP_A133P_KEY_MAP \
	{ 544, B_UP }, { 545, B_DOWN }, { 546, B_LEFT }, { 547, B_RIGHT }, \
	{ 305, B_A }, { 304, B_B }, { 307, B_X }, { 308, B_Y }, \
	{ 310, B_L1 }, { 311, B_R1 }, { 312, B_L2 }, { 313, B_R2 }, \
	{ 314, B_SELECT }, { 315, B_START }, { 316, B_F }, \
	{ 115, B_VOLUP }, { 114, B_VOLDOWN }, { 116, B_POWER },

/* The GPU, a PowerVR GE8300: the powervr module takes it only with exp_hw_support=1 (the image's modprobe.d). */
#define PP_A133P_GPU_DEVICE "1800000.gpu"
#define PP_A133P_GPU_MODULE "powervr"

/* ---- night mode ---- */

/* The panel output's gain of red, green and blue, each 0 to 256 (PaperPlane's kernel patch 3100: the TCON's gamma
 * table, after the display engine, so games have it too). It holds until it is written again. */
#define PP_A133P_GAMMA_GAIN "/sys/bus/platform/devices/6511000.lcd-controller/gamma_gain"
/* The gains for warmth 0 to 10 (clamped): less green and much less blue, to 55% and 12% of their light at 10. */
void pp_a133p_night_gains(int warmth, int gain[3]);

/* ---- sound ---- */

/* The A100 codec: speaker and headphones both hang off its headphone output, Line Out is not wired. The level is the
 * DAC's (0..63, 1.16 dB a step, 63 = 0 dB), the headphone stage's gain (0..7, 6 dB a step) follows the jack: 0 dB for
 * the speaker, -18 dB for headphones, as the vendor's system has them. */
#define PP_A133P_GAIN_SPEAKER 7
#define PP_A133P_GAIN_HEADPHONES 4
/* The DAC's raw value for volume level 0..20 (clamped): 0, or -28.5..0 dB as the H700's levels. */
int pp_a133p_dac_raw(int level);

#endif
