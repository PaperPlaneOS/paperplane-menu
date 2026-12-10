/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: what Linux 7.2 gives an RK3326 handheld (Makefile PLATFORM=rk3326: the A10 Mini V4 and the R36S
 * V30 on PaperPlane's Linux 7.2 kernel). Included by pp.h when PP_KERNEL_RK3326_MAINLINE is
 * defined; what both 7.2 chips share is kernel_mainline.h, included below. The rest of this platform's device code
 * (the light, the codec's two controls, the CPU, rtc0) is platform_linux.c; the first frame is on fb0 with the panel's
 * built-in values (pp.h).
 *
 * Kernel facts are from the pinned linux-7.2 tree and PaperPlane's RK3326 kernel
 * (tools/build_kernel.sh rk3326, chips/rk3326/kernel/linux.config). */
#ifndef PP_KERNEL_RK3326_MAINLINE_H
#define PP_KERNEL_RK3326_MAINLINE_H

#include <stddef.h>

/* ---- the display ---- */

/* KMS: the card whose DRM driver is "rockchip" (Linux 7.2 drivers/gpu/drm/rockchip/rockchip_drm_drv.c:41 and 239),
 * found by its name (kernel_mainline.h pp_drm_open_by_driver). The first frame is on fb0. */
#define PP_KMS_DRIVER "rockchip"
/* The menu on its own KMS buffer from the first systems screen on, not only from the first game (main.c,
 * hand_over_to_kms): on this kernel fb0 is not the buffer on screen. Rockchip's framebuffers have a dirty callback
 * (rockchip_drm_fb.c: drm_atomic_helper_dirtyfb), so the fbdev emulation gives fb0 a shadow in system memory with
 * deferred I/O, which a worker copies to the screen at most every HZ / 20 = 50 ms (drm_fbdev_dma.c
 * drm_fbdev_dma_driver_fbdev_probe_tail_shadowed; Linux 7.2). So the menu's 60 frames a second
 * would reach the panel as about 20.
 * The first frame stays on fb0; the hand-over's line (display_handover) says when and how
 * long. */
#define PP_KMS_EARLY 1

/* ---- the GPU ---- */

/* Mali-G31 on Panfrost, the platform device ff400000.gpu, a module. The GPU's thread
 * (kernel_mainline.h) runs, in order:
 *   1. modprobe panfrost;
 *   2. the GPU's devfreq governor to "performance" (PP_GPU_DEVFREQ);
 *   then a waiting launch is let go, and after it:
 *   3. the DDR rate driver: modprobe -a rockchip_dfi px30_dmc (ROCKNIX's PX30 DMC driver and its DFI event source,
 *      PaperPlane's kernel patches 1012, 1013 and 1015; the DFI first, since px30_dmc's probe waits for it), and its
 *      governor to "performance" (PP_DMC_DEVFREQ);
 *   4. on a test boot, one devfreq line; 5. the random pool (the shader cache, below).
 * GPU first because vdd_logic feeds both: with the GPU at its 200 MHz idle step (950 mV) the DDR's 666 MHz (at least
 * 1050 mV) could not be set; with the GPU at its top step first, it can. The menu writes governors only; the steps and
 * their voltages are the device tree's. One module_set line per set (set= rc= ms= [out=]) on a test boot, or when it
 * failed. */
#define PP_GPU_DEVICE "ff400000.gpu"
#define PP_GPU_DEVFREQ "class/devfreq/" PP_GPU_DEVICE
#define PP_GPU_RUNTIME_STATUS "bus/platform/devices/" PP_GPU_DEVICE "/power/runtime_status"
#define PP_GPU_MODULES_LOAD "panfrost"
#define PP_DMC_MODULES_LOAD "rockchip_dfi", "px30_dmc"
#define PP_DMC_DEVFREQ "class/devfreq/dmc"
#include "kernel_mainline.h"

/* ---- sound: the modules ---- */

/* All of sound is modules too (SND, SND_SOC =m). The first sound set-up (worker.c hardware_setup, after the first frame
 * and the systems list: sound usable within 2 s of the menu) loads them, once, before it opens the
 * card: modprobe -a snd_soc_rockchip_i2s snd_soc_rk817 snd_soc_simple_card, in that order; modules.dep brings the rest
 * first (soundcore, snd, snd-timer, snd-pcm, snd-pcm-dmaengine, snd-soc-core; snd-soc-simple-card-utils), so the
 * kernel gets 10 modules. Its line: module_set set=sound rc= ms=
 * [out=], as above. Later calls return the first result at once. The GPU's thread starts after it (worker.c), so the
 * GPU's set never delays the first sound. */
#define PP_SOUND_MODULES_LOAD "snd_soc_rockchip_i2s", "snd_soc_rk817", "snd_soc_simple_card"
int pp_sound_modules(void);

/* ---- the shader cache's random pool ---- */

/* The shader cache (kernel_mainline.h) waits for the kernel's random pool, and nothing fills it early on this kernel:
 * Linux 7.2 has no hardware RNG node for the PX30 (rockchip-rng.c knows the RK3568, RK3576 and RK3588 only) and the
 * loader gives no seed, so the pool can take more than 30 s after boot.
 * So the GPU's thread, at its end, asks for one byte with a blocking getrandom
 * at the lowest priority (SCHED_IDLE: it runs only when nothing else wants a CPU): the kernel then runs its own
 * timing-jitter collector until the pool is ready (Linux 7.2 drivers/char/random.c wait_for_random_bytes,
 * try_to_generate_entropy). On a test boot one line when the wait ends: random_pool ready=<1|0>
 * ms=<the wait> (ms=0: ready already). */

/* ---- Ports (ports.h) ---- */

/* PortMaster's userland on the root, the H700's set (PaperPlane's image builder, for frontend.json "ports": true).
 * Before the first port of a boot the menu loads loop and squashfs (ports.c pp_ports_prepare, as the H700's: BusyBox's
 * modprobe; squashfs brings its decompressors by modules.dep), for the
 * ports that mount their own runtimes (Godot's squashfs). Nothing of it before a port. */
/* This device's controller as SDL maps it (hidden from a port while an external controller is connected, and the line
 * PortMaster's database gets): PaperPlane's file, SDL_GAMECONTROLLERCONFIG_FILE (PaperPlane's image/ports.py
 * gamepad_line, from the device data: "GO-Super Gamepad", bus 0x19, 484b:1100 version 0x100, the
 * V4's). */
/* The panel's mounting for a port: SDL draws the panel's way up, so on a panel mounted upside down (the V4's built-in
 * mounting, as the menu draws it: no pp_rotate=0 on the command line; the R36S's command line has pp_rotate=0) the port's
 * environment gets PaperPlane's SDL hint for the turn (its packages/sdl2/patches/0007). */
#define PP_PORTS_ROT180_ENV "SDL_KMSDRM_ROTATION=180"

/* The device's facts built in (the A10 Mini V4's): src/core/device_facts_default.h, made from PaperPlane's data. */

/* ---- the battery: Linux 7.2's rk817 charger driver ---- */

/* Linux 7.2's gauge (drivers/power/supply/rk817_charger.c, its battery named "battery" by PaperPlane's pp-0005) has
 * capacity, status and the voltage as voltage_avg (no voltage_now), and its charger is "rk817-charger" (type USB) with
 * online; there is no ac/ or usb/ supply. These are the
 * files the menu reads (battery.c); the device's record lists the same (PP_RECORD_SUPPLIES). No AC file: ac = -1. */
#define PP_BAT_CAPACITY "battery/capacity"
#define PP_BAT_STATUS "battery/status"
#define PP_BAT_VOLTAGE "battery/voltage_avg"
#define PP_BAT_USB_ONLINE "rk817-charger/online"

/* ---- Wi-Fi ---- */

/* PaperPlane's ppwifi loads the modules its device file names (/etc/ppwifi/device.conf, written by PaperPlane's image
 * builder for this kernel: mainline's rtl8xxxu for the V4's RTL8188FU 0bda:f179 and the R36S's RTL8188EUS 0bda:8179,
 * the firmware under /lib/firmware). The menu loads nothing for it. */

/* ---- sound: the RK817 codec on 7.2 ---- */

/* Linux 7.2 sound/soc/codecs/rk817_codec.c:90-110: "Master Playback Volume", 0-255 per channel,
 * register inverted (255 = 0 dB, 0 = -95 dB, 0.375 dB a step), and the virtual enum "Playback Mux" with items "HP"
 * (index 0, the default) and "SPK".
 * The mux is on HP, for the speaker too. With the mux on SPK games are silent, though the
 * whole SPK path is powered (SPK DAC, Class D, Speaker on) and RetroArch plays into ALSA
 * without an error. Cause: both device trees' codec node says
 * use-ext-amplifier (and no spk-ctl GPIO): the speaker's amplifier is outside the RK817 and is fed from the headphone
 * output. 7.2's SPK powers only the class D (SPKO), which drives nothing on these boards. HP powers DAC L/R, the charge
 * pump (AHP_CP bit 4 on, bit 3 off: 0x09 -> 0x11) and both headphone stages (AHP_CFG0 bits 6, 5 off: 0xe0 -> 0x80):
 * the register values the vendor 4.4 kernel's SPK_HP path set (its rk817_codec.c rk817_playback_path_put). The mux
 * feeds SPKO, HPOL and HPOR alike (the driver's routes), and the card's Speaker pin on SPKO is never switched off
 * (only the Headphones pin follows the jack), so HP plays whether a jack is in or not.
 * ROCKNIX's R36S quirk file sets the same: DEVICE_PLAYBACK_PATH_SPK="HP". */
#define PP_AUDIO_PATH_CTL "Playback Mux"
/* The silence before the first button sound after the codec's path powered up (uisound.h). Linux 7.2's rk817 codec
 * waits nowhere when DAPM powers the DAC, the charge pump and the headphone stages up, and the
 * external amplifier behind them has an unknown start-up time; the vendor 4.4 tree of the A10 Mini V4 gives the codec
 * spk-mute-delay-ms = <50> (used there only with an amplifier GPIO, which this board lacks). 100 ms:
 * twice the vendor's wait, for the charge pump's settling on top. Without it the first sound after a
 * power-up can come late or not at all on the A10 Mini V4. */
#define PP_SOUND_LEAD_MS 100
#define PP_AUDIO_PATH_ITEM "HP"
#define PP_AUDIO_VOLUME_CTL "Master Playback Volume"
/* The menu's 0-20 level as a register value, on the curve the menu had under the vendor 4.4 kernel, so a level sounds
 * as loud as there and never louder than that ceiling. There (its rk817_codec.c:137-185 with
 * CONFIG_ARCH_ROCKCHIP_ODROIDGOA=y, volume-min-db = <72> in both 4.4 trees)
 * the menu wrote u = 0 or 255 - (20 - level) * 8 and the driver wrote register 192 - u * 174 / 255: 18 (-6.75 dB) at
 * level 20 and 192 (-72 dB) at 0. 7.2 writes register 255 - value, so value = 255 - that register. */
#define PP_VOLUME_RAW(level) \
	(255L - (192L - (long)((level) == 0 ? 0 : 255 - (20 - (level)) * 8) * 174L / 255L))

/* ---- test boots only (pp_testlog) ---- */

/* PP_GPU_GAME_LOG (kernel_mainline.h), this chip's lines. Why: if the GPU's power domain does not
 * come back on at a launch ("failed to get ack on domain 'gpu'"), the failed runtime resume is sticky and Panfrost runs
 * no job until power-off, so every game runs without a picture. PaperPlane's kernel patch 1011 keeps the domain on;
 * these lines show that it held. At launch, handover (the card scan opens Panfrost's card, whose close resumes the GPU)
 * and exit:
 *   gpu_state at= runtime=<runtime_status> pd=<genpd's "gpu" state, or -> job_irqs=<Panfrost's job interrupts, or -1>
 *     pd_errors= gpu_errors=<kernel log lines> gpu_freq= gpu_gov= gpu_trans= ddr_freq= ddr_gov= ddr_trans=
 *     clk_gpu= npll= ms=
 * runtime=error is that failure; job_irqs that do not grow over a game mean the GPU ran nothing. At launch and exit a
 * mixer line with every control of sound card 0; at handover, last before the exec, ra_page_cache (how much of
 * RetroArch and its libraries is in the page cache). */
/* PP_RA_LOG_KEEP: with pp_testlog only, every game's RetroArch log is kept too, as
 * PaperPlane/logs/retroarch-<boot number>-<game of the boot>.txt, at most this many a boot (later games overwrite the
 * last). The log rotation never touches them (log_prune.h). */
#define PP_RA_LOG_KEEP 12
/* PP_RA_LOG_MESA: the ra_log lines (kernel_mainline.h) carry Mesa's lines too. */
#define PP_RA_LOG_MESA 1

#endif
