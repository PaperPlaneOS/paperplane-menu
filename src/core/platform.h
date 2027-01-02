/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: what touches the device. platform_linux.c on the device,
 * platform_host.c in host tests. */
#ifndef PP_PLATFORM_H
#define PP_PLATFORM_H

#include "pp.h"

/* Same as PaperPlane's `mark`: the first /proc/uptime field in $PAPERPLANE_RUN/<name>, once a boot.
 * No card access, so safe on the first-frame path. */
void pp_mark(const char *name);
/* The last NAME=value word on the kernel command line, in out. In memory, no card access. */
int pp_cmdline_word(const char *name, char *out, size_t len);

/* Mounts p3 on games_root if it is not mounted. Same options as PaperPlane's mount_games.
 * 0 on success. Worker thread only. */
int pp_mount_games(const char *games_root);

/* Sets the rk817 "Playback Path" so that the speaker is on. Worker thread only. */
int pp_audio_setup(void);
/* level 0..20. Level 0 is raw 0, otherwise raw = 255 - (20-level)*8. */
int pp_volume_set(int level);
/* Before a clip with sound (UI thread, a few ioctls, no card access): reads the Playback
 * Path and Playback Volume and logs them as audio_check. A path other than SPK_HP is set
 * back to SPK_HP and the last level given to pp_volume_set() applied again, since the codec
 * resets the volume when the path changes (rk817_playback_path_put). */
void pp_audio_ensure(const char *why);
/* level 1..10 of the backlight's range. Never 0, which is a black screen. */
int pp_brightness_set(int level);
int pp_brightness_get(void);
/* Backlight on or off by the backlight class's bl_power (0 on, 4 off), which keeps the
 * brightness level for when it comes back. pwm_bl turns the PWM off at 4
 * (Linux's drivers/video/backlight/pwm_bl.c and backlight.c). */
int pp_backlight_power(int on);
/* Suspend to RAM: backlight off, sync,
 * write "mem" to /sys/power/state, which returns after the wake. EBUSY (a wake event was pending)
 * is tried once more after 1.5 s.
 * Returns 1 after a sleep and a wake, 0 if the kernel would not sleep: the caller then keeps
 * the screen off as the fallback. The menu plays no sound itself, so there is no PCM to close.
 * The caller restores the backlight, mixer and display and drops the waking key. */
int pp_sleep(void);
/* sync(), for a caller that syncs before pp_sleep. */
void pp_sleep_sync(void);
/* The RTC's time, UTC seconds (/sys/class/rtc/rtc0/since_epoch, rk808-rtc). 0 on success. */
int pp_rtc_now(long long *out);
/* Wake alarm at RTC time `at` (UTC seconds), or none with 0. Clears any old one first, as
 * the RTC class refuses a new alarm while one is set. 0 on success. */
int pp_rtc_wakealarm(long long at);
/* The text console (tty1, where PaperPlane writes) in KD_GRAPHICS (on 1) or KD_TEXT (0). In
 * KD_GRAPHICS fbcon draws nothing, so its repaint of fb0 after a resume can't cover the menu
 * (fbcon_is_inactive, redraw_screen). Keeps the tty open after the first
 * call, so that pp_console_text_from_signal() needs no open. 0 on success. */
int pp_console_graphics(int on);
/* KD_TEXT again from a crash signal handler: only ioctl on the open fd. */
void pp_console_text_from_signal(void);
/* Performance governor, ceiling from cpuinfo_max_freq and never above 1296 MHz. */
void pp_performance_on(void);

/* The kernel's ring buffer, the newest part if it doesn't fit. Bytes, or -1. */
int pp_kernel_log(char *buf, int len);
/* /dev/kmsg, non-blocking. pp_kmsg_read returns one record's bytes, 0 when there is nothing new, -2 when records were
 * overwritten before they were read (the next read gives the oldest left), -1 on other errors. */
int pp_kmsg_open(void);
int pp_kmsg_read(int fd, char *buf, int len);

/* Hooks for a device's features that its facts turn on (device_facts.h), each defined by the
 * device's own driver code, chosen at link time (Makefile PLATFORM): the RG SP's in
 * kernel_h700_mainline.c; the RK3326 none (chip_hooks.c: they do nothing there (the V4's facts are 0,
 * and its binary has none of that code). Shared code calls them only with the fact on.
 * pp_jack_changed: the headphone jack's state as the input code reads it, 1 in, 0 out
 * (PP_CAP_JACK_SPEAKER; the RG SP: Speaker Switch). pp_gpu_module_start: starts the GPU module's
 * load once, after the first frame (PP_GPU_MODULES non-empty). pp_gpu_module_wait: waits for it,
 * starting it if nothing has: "ready" (*rc 0), "failed" (*rc the exit status, 128 + a signal, or
 * -errno if it could not be started) or "timeout"; *waited_ms the wait. A launch waits at most
 * PP_GPU_WAIT_MS. */
void pp_jack_changed(int headphones);
/* Mute by the side's slide switch (side_switch.h), 1 on: silence, whatever the volume, until it is off again. */
void pp_mute_switch(int on);
/* Night mode's warmth, 0 none to 10 (settings.h PP_NIGHT_WARMTH_MAX): on the whole screen, in games too, where the chip's
 * panel output can (the A133P's: kernel_a133p_mainline.h); elsewhere nothing. */
void pp_night_set(int warmth);
void pp_gpu_module_start(void);
const char *pp_gpu_module_wait(int timeout_ms, int *rc, uint64_t *waited_ms);
#define PP_GPU_WAIT_MS 3000

/* Base request: "poweroff", "reboot" or "menu" for the text menu. */
void pp_request(const char *what);
void pp_cannot_start(const char *reason);

#endif
