/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the chip it runs on, found at the start (one pp-menu for every chip). Each chip's
 * values come from its own header (src/chip/rk3326/kernel_rk3326_mainline.h, src/chip/h700/kernel_h700_mainline.h,
 * where their evidence is), into the chip's table (chip_rk3326.c, chip_h700.c); the shared code reads them here at run
 * time, and each chip's driver code (src/chip/<chip>/) is linked into every binary and runs only on its chip
 * (pp_chip_* hooks in platform.h dispatch). What differs between the devices of one chip stays the device's facts
 * (device_facts.h). */
#ifndef PP_CHIP_H
#define PP_CHIP_H

#include <stddef.h>
#include <stdint.h>

enum pp_chip_id { PP_CHIP_ID_RK3326, PP_CHIP_ID_H700, PP_CHIP_ID_A133P };

/* A key code and the button it is (enum pp_btn, pp.h; input.h's L3 and R3). */
struct pp_keymap { int code; int btn; };

struct pp_chip {
	enum pp_chip_id id;
	const char *name;          /* "rk3326", "h700", "a133p": the chip line after the first frame */
	const char *compatible;    /* the device tree's root compatible this chip's devices end with */
	/* Before the first frame. */
	int panel_w, panel_h;      /* the host build's stand-in panel without pp_screen= (pp.h pp_panel); never a device's */
	int rot180;                /* the built-in panel's mounting as the menu draws it: 1 a half turn (the V4's) */
	uint32_t fb_alpha;         /* the alpha byte written in every pixel (blit.c, gfx_rows.c) */
	const char *kms_driver;    /* the display's DRM driver (kernel_mainline.h pp_drm_open_by_driver) */
	int kms_early;             /* the menu on its own KMS buffer from the first systems screen (main.c, vsync.h) */
	int fb0_black;             /* the text console takes fb0 only at its first text, so the hand-over leaves it black */
	/* Buttons (input_evdev.c, input_test.c). */
	const struct pp_keymap *keys;
	int nkeys;
	int key_a;                 /* the A button's code: a node with it is the joypad */
	const char *f_name;        /* the button mapped to B_F, by its printed name (Settings > Input test) */
	int thumbs;                /* the table has L3 and R3 (Input test's widest row) */
	int hwtest;                /* the test mode pp_hwtest=1 (kernel_h700_mainline.h) */
	/* Games and sleep. */
	const char *gpu_device;    /* the GPU's platform device (kernel_mainline.h) */
	const char *gpu_module;    /* its kernel module; NULL: panfrost */
	int ra_log_keep;           /* test boots: every game's RetroArch log kept, at most this many a boot; 0 none */
	int ra_log_mesa;           /* test boots: the ra_log lines carry Mesa's too */
	int game_wake_light_first; /* after a wake in a game the light first, then the sound */
	int wake_alarm_rtc1;       /* Power off delay's alarm on rtc1 (sleep_h700.h); 0: rtc0, platform.h */
	int sleep_tests;           /* the RG SP's test-only sleep record and loop (sleep_h700.h):
	                              on test boots or with their own words only */
	int hdmi;                  /* the TV output's code (hdmi.h); the device's fact PP_CAP_HDMI says whether it runs */
	int bluetooth;             /* Bluetooth controllers' code (bt.h); the device's fact PP_CAP_BLUETOOTH says whether */
	const char *card_waiting;  /* the second SD slot's "a card waits for a restart" file, below /sys (gamescard.h); NULL: none */
	int sound_lead_ms;         /* button sounds: silence before the first sound after the speaker powered up (uisound.h) */
	/* Ports (ports.c): the device's gamepad as SDL maps it is PaperPlane's file (SDL_GAMECONTROLLERCONFIG_FILE). */
	const char *rot180_env;    /* a port's SDL hint for a panel turned half a turn; NULL: none */
	/* The supplies' fixed files (battery.c), read when the device's fact PP_RECORD_SUPPLIES lists files; else they are
	 * found by their type. ac NULL: none. */
	const char *bat_capacity, *bat_status, *bat_voltage, *bat_usb_online, *bat_ac_online;
};

/* The chip this runs on: pp_chip_find's answer, the RK3326's until then. Written once, before the first frame and any
 * thread; read-only after that. */
extern const struct pp_chip *pp_chip;
extern const struct pp_chip pp_chip_rk3326, pp_chip_h700, pp_chip_a133p;

/* Before the first frame (main.c): the device tree's root compatible (/proc/device-tree/compatible, in memory) names
 * the chip; one read. On the host: $PP_CHIP ("rk3326", "h700" or "a133p"), else the build's (Makefile PLATFORM). An unknown
 * answer keeps the RK3326's (pp_chip_seen says what was read, for the log after the first frame: main.c's chip line,
 * on a test boot or when unknown). */
int pp_chip_find(void); /* 1: known; 0: the RK3326's kept */
const char *pp_chip_seen(void);

static inline int pp_on_h700(void) { return pp_chip->id == PP_CHIP_ID_H700; }
static inline int pp_on_a133p(void) { return pp_chip->id == PP_CHIP_ID_A133P; }
/* Allwinner's: the light, the sound and the display's code of kernel_h700_mainline.c. */
static inline int pp_on_allwinner(void) { return pp_on_h700() || pp_on_a133p(); }

/* Each chip's side of platform.h's hooks (the light, the sound, rtc0's alarm, the CPU) and of kernel_mainline.h's GPU
 * hooks: chip.c's pp_audio_setup and the rest call the chip's. The RK3326's are platform_linux.c's (on the host
 * platform_host.c's stand-ins) and kernel_rk3326_mainline.c's; the H700's are kernel_h700_mainline.c's, on the host
 * too (against a stand-in /sys, as before). pp_jack_changed: the H700's; nothing on the RK3326. */
int pp_rk3326_audio_setup(void);
int pp_rk3326_volume_set(int level);
void pp_rk3326_audio_ensure(const char *why);
int pp_rk3326_brightness_set(int level);
int pp_rk3326_brightness_get(void);
int pp_rk3326_backlight_power(int on);
int pp_rk3326_rtc_wakealarm(long long at);
void pp_rk3326_performance_on(void);
int pp_rk3326_gpu_load(void);
void pp_rk3326_gpu_after(void);
void pp_rk3326_gpu_game_log(const char *at);
int pp_sound_modules(void); /* the RK3326's sound modules (kernel_rk3326_mainline.h) */
int pp_h700_audio_setup(void);
int pp_h700_volume_set(int level);
void pp_h700_audio_ensure(const char *why);
int pp_h700_brightness_set(int level);
int pp_h700_brightness_get(void);
int pp_h700_backlight_power(int on);
int pp_h700_rtc_wakealarm(long long at);
void pp_h700_performance_on(void);
int pp_h700_gpu_load(void);
void pp_h700_gpu_after(void);
void pp_h700_gpu_game_log(const char *at);
void pp_h700_gpu_game_top(int on);
void pp_h700_jack_changed(int headphones);
void pp_h700_mute_switch(int on);
void pp_a133p_night_set(int warmth);
/* The H700's own, called by the shared code on that chip only (kernel_h700_mainline.h): the test words' read after the
 * first frame (pp_hwtest, pp_testlog), and bl_power as the class reads it (the RG SP's test-only sleep record). */
void pp_hwtest_init(uint64_t first_frame_ms);
long pp_backlight_power_read(void);

#endif
