/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the HDMI output of an H700 handheld (PLATFORM=h700, PP_HDMI in kernel_h700_mainline.h).
 *
 * - The kernel word video=HDMI-A-1:d keeps the connector forced off from boot, so fbdev never reads the TV's EDID or
 *   lights the TV before the first frame. Nothing here runs before the first frame.
 * - The connector is /sys/class/drm/card<N>-HDMI-A-1 (pp_hdmi_find); its status file answers without probing.
 * - pp_hdmi_probe_start writes "on" then "detect" (first = 1): "on" sets dw-hdmi's own force on, "detect" clears the
 *   connector's force and probes, so the status follows the cable and the PHY is powered whenever the HDMI CRTC is lit;
 *   "detect" alone would leave dw-hdmi forced off, with no picture. Each write is slow
 *   (it reads the EDID) under the card's mode_config lock, so it runs on a thread of its own and ends with one byte on
 *   the wake pipe. After a plug "detect" is written again (first = 0) before the modes are read.
 * - Hot-plug: the kernel's uevents (NETLINK_KOBJECT_UEVENT; no udev), SUBSYSTEM=drm with HOTPLUG=1 (one per unplug
 *   and plug). "on" raises one too, so events are ignored while a probe runs and the status is read at its end.
 * - On the TV (pp_hdmi_tv_set) the backlight's calls darken or light the TV's picture; the brightness is not written.
 * Host tests (PP_HOST): PP_SYSFS's class/drm/card0-HDMI-A-1/status is the status, the writes go to status.writes beside
 * it, and the events come from the script's "hdmi" lines (input_fake.c, pp_hdmi_fake_event). */
#ifndef PP_HDMI_H
#define PP_HDMI_H

#include "pp.h"
#include "device_facts.h"

/* The TV output's code runs only on a device that has one (its fact PP_CAP_HDMI) and a chip with that code (chip.h
 * hdmi: the H700). A run-time choice, not a build option: one pp-menu for every chip. */
static inline int pp_hdmi_on(void) { return pp_chip->hdmi && pp_cap.hdmi; }


#include <stddef.h>
#include <stdint.h>

#include "drm_abi.h"

/* The connector's name, as Linux names it (its sysfs folder card<N>-HDMI-A-1; SDL's SDL_KMSDRM_CONNECTOR, ports.c). */
#define PP_HDMI_CONNECTOR "HDMI-A-1"

/* The menu on a 1280x720 TV is 960x720 in its middle, 4:3 as the panel and a size every theme has a pack of: it looks as it
 * does on the device, its artwork too. Any other mode: the whole width. (Games have the whole TV.) */
#define PP_TV_MENU_W 960
static inline int pp_hdmi_menu_w(int w, int h) { return w == 1280 && h == 720 ? PP_TV_MENU_W : w; }

/* The status file's folder exists: 1 (its path kept), else 0. Read once (a few stat calls). */
int pp_hdmi_find(void);
/* The connector's sysfs folder once found (status, modes, edid in it), else NULL. */
const char *pp_hdmi_dir(void);
/* The cached status: 1 connected, 0 disconnected, -1 not found or unknown. */
int pp_hdmi_status(void);
/* The kernel's uevents, non-blocking: an fd for poll, or -1. */
int pp_hdmi_uevent_open(void);
/* Reads every message waiting: 1 if one was the display card's drm hot-plug (or messages were lost), else 0. */
int pp_hdmi_uevent_read(int fd);
/* One uevent message (NUL-separated KEY=value strings): 1 for SUBSYSTEM=drm with HOTPLUG=1 on dri/card<card>. Pure. */
int pp_hdmi_uevent_is_hotplug(const char *msg, size_t len, int card);

/* The probe (above), started unless one runs: first = 1 writes "on" then "detect", 0 "detect" only. "detect" again
 * every PP_HDMI_EDID_RETRY_MS while the cable is in and the connector's edid file is empty (the TV not answering yet:
 * the kernel then lists only its 5 modes without EDID, drm_probe_helper.c:651-653, and 640x480
 * is picked), at most PP_HDMI_EDID_WAIT_MS from the probe's start; then the list as
 * it is. tries: the "detect" writes; edid: the EDID's bytes at the end (-1 no edid file: the host tests). */
#define PP_HDMI_EDID_WAIT_MS 1500
#define PP_HDMI_EDID_RETRY_MS 150
void pp_hdmi_probe_start(int first, int wake_fd);
int pp_hdmi_probe_busy(void);
struct pp_hdmi_probe { int first, rc_on, rc_detect, status, tries, edid; unsigned ms; };
/* The probe that ended since the last call: 1 and *out, once; else 0. */
int pp_hdmi_probe_take(struct pp_hdmi_probe *out);
/* Waits for a running probe, at most ms. 1 when none runs at the end. */
int pp_hdmi_probe_wait(int ms);

/* The TV's sound. The audio hub's three modules are on an image whose kernel has them (PaperPlane's
 * chips/h700/chip.json, the kernel's hdmi_audio set), never loaded at boot: pp_hdmi_sound_start, the first time a
 * cable is found in, loads them on a thread of its own (BusyBox's modprobe snd_soc_sunxi_ahub, then
 * snd_soc_sunxi_machine) and waits for the ALSA card whose id is
 * HDMI, at most PP_HDMI_SOUND_WAIT_MS from its start; its end writes "s" to the wake pipe. Once per boot: a failure
 * (no modules) leaves the sound on the device. pp_hdmi_sound_card: the card's number once done,
 * else -1. pp_modprobe: kernel_h700_mainline.c (on the host $PP_HDMI_MODPROBE; none: nothing run, -ENOSYS). */
#define PP_HDMI_SOUND_WAIT_MS 3000
struct pp_hdmi_sound { int rc_hub, rc_card, card; unsigned load_ms, ms; char out[160]; };
void pp_hdmi_sound_start(int wake_fd);
int pp_hdmi_sound_busy(void);
int pp_hdmi_sound_card(void);
/* The load that ended: 1 and *out, once per boot; else 0. */
int pp_hdmi_sound_take(struct pp_hdmi_sound *out);
/* Waits for a running load, at most ms. 1 when none runs at the end. */
int pp_hdmi_sound_wait(int ms);
/* <proc>/asound/cards: the number of the card with the id HDMI, or -1. */
int pp_hdmi_sound_lookup(void);
int pp_modprobe(const char *module, char *out, size_t len);
/* kernel_h700_mainline.c: the speaker off while the sound goes elsewhere (1: the TV, a Bluetooth audio device), the
 * headphone jack's rule again (0); why ("tv", "bluetooth"): the log reason of the write. */
void pp_speaker_elsewhere(int elsewhere, const char *why);

/* The TV's mode: 1280x720 with the refresh rate nearest 60.000 Hz, else 640x480 nearest 60 Hz; never interlaced
 * or double-scanned, never another size (nothing larger: CMA). The index in modes, or -1. Pure. */
int pp_hdmi_pick(const struct drm_mode_modeinfo *modes, int n);
/* A mode's refresh rate in mHz (0 when its totals are 0). Pure. */
unsigned pp_hdmi_mode_mhz(const struct drm_mode_modeinfo *m);

/* The output is the TV (main.c's switch): the backlight's calls become dark(1)/lit(0) through the hook. */
void pp_hdmi_tv_set(int on, void (*dark)(int dark));
int pp_hdmi_on_tv(void);
/* kernel_h700_mainline.c's pp_backlight_power: on the TV, the hook instead, and 1; else 0. */
int pp_hdmi_backlight(int on);

/* screen.c: the frame and the layout at another size (pp.h pp_screen), after the output changed. 0 or -1. */
int pp_screen_resize(int w, int h);

#ifdef PP_HOST
/* input_fake.c's "hdmi 0|1": the status file, then an event. */
void pp_hdmi_fake_event(int connected);
/* input_fake.c's "hdmi 0|1 quiet": the status file (and the line) only, no event: as a change whose event a game's loop
 * took (the deferred unplug). */
void pp_hdmi_fake_status(int connected);
/* input_fake.c's "edid 0|1": the connector's edid file empty, or one block of 128 bytes. */
void pp_hdmi_fake_edid(int present);
/* input_fake.c's "hpd 0|1": the cable's line only (the file hpd beside status); the status and the events stay as
 * they were, as when the kernel misses an unplug (dw-hdmi.c:3144-3161 with RX_SENSE still high). */
void pp_hdmi_fake_hpd(int connected);
/* A probe as the kernel makes one (a "detect" write; RetroArch's GETCONNECTOR, input_fake.c's "ingame probe"): with an
 * hpd file, its line becomes the status, and a change raises an event (drm_probe_helper.c:615-631). */
void pp_hdmi_fake_probe(void);
#endif

#endif
