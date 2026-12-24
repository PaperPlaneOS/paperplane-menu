/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: an H700 handheld (Makefile PLATFORM=h700: the Anbernic RG SP and RG34XX) and what the mainline
 * kernel gives it: Linux 7.2 with ROCKNIX's H700 patch series, built by PaperPlane. Included by this chip's own
 * sources only (src/chip/h700/): the shared code reads the chip's values from its table (chip_h700.c, chip.h) at run
 * time, one pp-menu for every chip. What both 7.2 chips share is kernel_mainline.h, included below. */
#ifndef PP_KERNEL_H700_MAINLINE_H
#define PP_KERNEL_H700_MAINLINE_H

#include <sys/types.h>

/* ---- the panel ---- */

/* The menu reads the screen's size when the display opens (pp.h pp_screen); a device's image says which size to take
 * (pp_screen=WxH: the RG SP's and the RG34XX's 720x480, the RG40XXH's 640x480). PP_PANEL_W and PP_PANEL_H are only
 * the host build's stand-in (chip.h panel_w): the RG SP's 720x480. */
#define PP_PANEL_W 720
#define PP_PANEL_H 480

/* Rotation 0: /sys/class/graphics/fb0/rotate is 0. The V4's default is
 * 180 (main.c). */
#define PP_DEFAULT_ROT180 0

/* ---- screen ---- */

/* /dev/fb0 is DRM's fbdev emulation: name sun4i-drmdrmfb, 720x480, virtual 720x480 (one page:
 * nothing to pan), 32 bpp, stride 2880. The menu
 * draws its first frame through it as on the V4: open, two ioctls, mmap, no pan, no unblank.
 * Rotation 0 (above): read under Anbernic's kernel; the panel's table here is ROCKNIX's. */

/* The alpha byte, written in every pixel: 0xFF. Whether this fb0 needs it is not known;
 * opaque is safe whether the byte is ignored (XRGB) or used (ARGB). The V4 writes 0. */
#define PP_FB_ALPHA 0xFF000000u

/* KMS: the card whose DRM driver is "sun4i-drm" (the name in Linux 7.2's
 * drivers/gpu/drm/sun4i/sun4i_drv.c:52), found by DRM_IOCTL_VERSION on
 * /dev/dri/card0..7, never by its number. PaperPlane's kernel has the display built in and only card0;
 * the GPU, Panfrost ("panfrost", panfrost_drv.c:944), is a
 * module loaded after the first frame (below) and would be card1 and renderD128. On
 * ROCKNIX's kernel, with both built in, the order was the other way round: panfrost card0,
 * sun4i-drm card1. So
 * display_fb.c opens the display by that name, and the V4's hand-over before the first game runs
 * as on the V4 (main.c hand_over_to_kms): the menu's own dumb buffer on the display's CRTC, master
 * dropped while RetroArch runs and its fd kept, so the kernel's lastclose (and its fbdev restore,
 * drm_file.c:440-441 and 406-408) never runs; at exit RetroArch puts the CRTC it found back (the
 * menu's buffer), and the menu takes master back (drm_auth.c:233-278: the fd that was master, same
 * process). The first frame is drawn on fb0 as before. */
#define PP_KMS_DRIVER "sun4i-drm"

/* ---- HDMI ---- */

/* The HDMI output (hdmi.h, src/chip/h700/hdmi_h700.c): the connector's hot-plug watched from after the first systems screen
 * on a device whose card has the connector (pp_hdmi_find), the menu and its games on the TV while a cable is in, the
 * panel and its light off then (one output at a time). PP_HDMI: this chip has the code (chip.h hdmi); it runs on a
 * device whose fact PP_CAP_HDMI is 1 (hdmi.h pp_hdmi_on). */
#define PP_HDMI 1

/* ---- the GPU ---- */

/* The GPU's platform device, 1800000.gpu, whose
 * runtime PM and devfreq device the shared code reads. Panfrost and the two modules it needs are on the root (PaperPlane's image builder,
 * /lib/modules), not built in, so nothing of them is read before the first frame. The GPU's thread (kernel_mainline.h)
 * loads them with one modprobe panfrost (BusyBox reads modules.dep and loads gpu-sched, drm_shmem_helper, then
 * panfrost); one line gpu_module name=panfrost rc= ms= (out='...' when it printed anything) on a test boot (pp_testlog), or
 * when the load failed (rc != 0), as the RK3326's module_set lines. In test mode it first logs
 * js0 (pp_h700_js0_log, below). Whether the menu loads it is the device's fact PP_GPU_MODULES (device_facts.h; this
 * device's built-in value below). */
#define PP_GPU_DEVICE "1800000.gpu"
#define PP_GPU_DEVFREQ "class/devfreq/" PP_GPU_DEVICE
#define PP_GPU_RUNTIME_STATUS "bus/platform/devices/" PP_GPU_DEVICE "/power/runtime_status"
#include "kernel_mainline.h"

/* ---- the GPU's clock in a game (test boots) ---- */

/* With a GPU table in the device tree (PaperPlane's H700 table, 420-696 MHz, in the RG SP's default tree),
 * Panfrost adds a devfreq device for the GPU, /sys/class/devfreq/1800000.gpu, with its own
 * governor, simple_ondemand (drivers/gpu/drm/panfrost/panfrost_devfreq.c; the name is the GPU's platform
 * device, drivers/devfreq/devfreq.c; Linux 7.2). The menu leaves it as it is, but for a heavy
 * system's game (below). PP_GPU_GAME_LOG (kernel_mainline.h): at=launch and at=exit each log one line (nothing at
 * at=handover), gpu_clock game=<1|0> governor=<name> cur_freq=<Hz or -1> gpu_temp=<the gpu-thermal zone
 * in millidegrees C, or -1> time_ms=<MHz>:<ms>,... trans=<n or -1>: the time at each step and the number
 * of changes since boot (devfreq's trans_stat; the difference between a game's two lines is that game's).
 * Without the table there is no such device and nothing is logged.
 * A heavy system's game (systems.h PP_SYS_F_GPU_TOP: PSP) runs with the governor "performance", which holds the GPU at
 * the table's top step, 696 MHz (kernel_mainline.h pp_gpu_game_top): set at the launch; the governor it had is put
 * back at the game's exit, also after RetroArch crashed. With no device (no table), or the governor already
 * "performance", nothing is written. A test boot logs gpu_top on=1 was=<governor> rc=<0 or -errno> at the launch and
 * gpu_top on=0 governor=<governor> rc= at the exit. */

/* ---- the GPU before a sleep, the shader cache ---- */

/* kernel_mainline.h: the same driver and the same code as on the RK3326. */

/* ---- games ---- */

/* RetroArch's log ($PAPERPLANE_RUN/retroarch.log, kept on GAMES as PaperPlane/logs/retroarch-last.txt): with
 * pp_testlog, after each game the lines a first test boot needs also go into the menu's log as ra_log line='...':
 * the video and context drivers' ([KMS], [DRM], [EGL]), the GL renderer and version, ALSA's, every [ERROR], the
 * loader's "error while loading shared libraries" and the resume patch's PP_RESUME lines, at most PP_RA_LOG_LINES
 * (kernel_mainline.h). An exec that fails writes PP_EXEC_FAILED errno=<n> there first, on every device. */
/* Sleep in a game, by the V4's rules (main.c game_sleep): a Power tap sleeps the unit and the game carries on after
 * the wake; not on the charger where the charger rule says so (game_sleep_skipped); a
 * hold still stops the game; a wake by Power off delay's alarm stops the game and powers off. The menu has dropped KMS
 * master and does not touch the display, so the kernel's DRM resume restores RetroArch's frame; its PCM is suspended
 * and recovered (PaperPlane's 0002-alsa-recover.patch). Unlike the V4: Panfrost is a module; after a headphone change
 * while asleep the speaker's power-up waits 50 ms (kernel patch 2010) holding DAPM, so RetroArch's PCM recovery waits
 * that long; Power off delay's alarm is on rtc1. The lid in a game: main.c game_lid_change (PP_CAP_LID). */
/* After a wake in a game the light first, then the sound (main.c game_sleep): this platform's order;
 * the V4 keeps the sound first. */
#define PP_GAME_WAKE_LIGHT_FIRST 1

/* ---- buttons ---- */

/* The upstream gamepad node, gpio-keys-gamepad, with the device tree sun50i-h700-anbernic-rg35xx-2024.dts
 * lines 34-157 (in linux-79eb6679ef6a; the RG SP's tree includes it through rg35xx-plus.dts), used unchanged.
 * Which button sends which code:
 * Up 544, Down 545, Left 546, Right 547, A 305, B 304, X 308, Y 307, L1 310, R1 311, L2 312,
 * R2 313, Select 314, Start 315, Menu 316, Volume up 115, Volume down 114 (gpio-keys-volume),
 * Power 116 (axp20x-pek). The tree's labels have X BTN_NORTH 307 and Y BTN_WEST 308: the button
 * printed X sends 308 and the one printed Y 307, so the table maps 308 to X and 307 to Y, and every
 * screen's X and Y (the power dialog's X Restart among them) are the buttons printed so.
 * Menu does the V4's F: Menu + volume is brightness. gpio-keys-volume repeats
 * by itself (autorepeat in the tree); the menu ignores the kernel's repeats (value 2). */
#define PP_KEY_MAP \
	{ 544, B_UP }, { 545, B_DOWN }, { 546, B_LEFT }, { 547, B_RIGHT }, \
	{ 305, B_A }, { 304, B_B }, { 308, B_X }, { 307, B_Y }, \
	{ 310, B_L1 }, { 311, B_R1 }, { 312, B_L2 }, { 313, B_R2 }, \
	{ 314, B_SELECT }, { 315, B_START }, { 316, B_F }, \
	{ 115, B_VOLUP }, { 114, B_VOLDOWN }, { 116, B_POWER }, \
	{ 317, B_L3 }, { 318, B_R3 },
/* L3 and R3 (pressing a stick), BTN_THUMBL and BTN_THUMBR: only on a model with sticks. The RG40XXH's gamepad is
 * ROCKNIX's rocknix-singleadc-joypad driver ("H700 Gamepad", PaperPlane's kernel patch 2018), its buttons on the RG
 * SP's pins with the same codes plus these two (PE8, PE9) and four stick axes, ABS_X, ABS_Y, ABS_RX, ABS_RY,
 * -1800..1800. Its left
 * stick moves the menu as the D-pad (stick.h); Input test shows both sticks, L3 and R3 (input_test.h). Not on the RG
 * SP or the RG34XX, whose gamepad registers neither code. */
/* The A button's code, BTN_EAST, as on the V4: a node with it is the joypad (input.h). */
#define PP_KEY_A 305
/* The button the table maps to B_F, by the name printed on it: Settings > Input test's label (input_test.h). */
#define PP_F_NAME "Menu"

/* ---- controllers (Bluetooth) ---- */

/* Nodes made and removed while the menu runs: input_evdev.c watches /dev/input (inotify) and opens a controller's
 * node when it appears, closes it when it goes (input.h pp_input_pad_changed: the toasts), with the standard
 * gamepad table (input_evdev.c g_std). The table above stays on the device's own nodes: the gamepad by its name,
 * the device's fact PP_INPUT_JOYPAD (device_facts.h joypad; read before the nodes are opened): gpio-keys-gamepad on
 * the RG SP and the RG34XX, H700 Gamepad on the RG40XXH;
 * and the nodes without a gamepad's buttons (volume, Power, lid, jack). On a device whose fact
 * PP_CAP_BLUETOOTH is 1 (input.h pp_input_hotplug). */
/* PaperPlane's Bluetooth for controllers (bt.h, bt_screen.h): the Settings row, the
 * screen, the sleep hook, Bluetooth left on at the last power-off. PP_BLUETOOTH: this chip has the code (chip.h
 * bluetooth); shown on a device whose fact PP_CAP_BLUETOOTH is 1 and an image that has it (/etc/ppbt/device.conf). */
#define PP_BLUETOOTH 1

/* ---- Ports (ports.h) ---- */

/* The built-in buttons as SDL maps them (hidden from a port while an external controller is connected, and the line
 * PortMaster's database gets): PaperPlane's file, SDL_GAMECONTROLLERCONFIG_FILE (PaperPlane's image/ports.py
 * gamepad_line, from the device data: gpio-keys-gamepad, bus 0x19, 0001:0001 version 0x100, the RG SP's
 * /proc/bus/input/devices). */

/* ---- lid ---- */

/* An input switch, not a file: node gpio-keys-lid with EV_SW and SW_LID only (EV=21,
 * SW=1). input_evdev.c reads its state at the start (EVIOCGSW), its events after, and asks the kernel again after
 * every sleep: without that, an opening during a sleep is dropped by the flush after the wake and the next close does
 * nothing. Closed is the switch set: SW_LID is "set = lid shut" (input-event-codes.h), gpio-keys
 * reports the GPIO's active state and the RG SP's tree marks the lid's GPIO PE7 active low, so a closed
 * lid reads 1. Closed sleeps (a Power tap's rule: on the charger the screen only goes
 * off), and a wake with the lid still closed sleeps again; opening wakes the unit (the tree's wake source on
 * EV_ACT_DEASSERTED). With pp_testlog every event, that answer and the state at the start are
 * logged (lid_event, lid_sync, lid_switch).
 * Not every H700 model has a lid: the menu looks for the switch only with the device's fact PP_CAP_LID
 * (device_facts.h; 1 here, built in below). With it 0, or no such node, nothing acts on a lid and sleep is Power and
 * the idle timers only (lid_sync logs after=-1). The handling is shared code (main.c lid_tick, lid_sync,
 * game_lid_tick; the charger rule PP_CAP_SLEEP_ON_CHARGER). */

/* ---- battery and charger ---- */

/* The supplies' names depend on the kernel: ROCKNIX's patch 0124 names the battery "battery" (else
 * "axp20x-battery"), and the USB supply's name is not known.
 * So battery.c finds them once by their "type" file:
 * "Battery" for capacity, status and voltage_now, "USB" and "Mains" for online, and logs every
 * name and type it saw (power_supplies). The type strings are the class's own
 * (PaperPlane's 4.4 drivers/power/power_supply_sysfs.c:45-47; "type" is read from the driver's
 * description, not the hardware, lines 76-77). When no charger is found, the battery's status is
 * the truth (Charging or Full counts as plugged in). */
/* Found by type when the device's fact PP_RECORD_SUPPLIES is empty (device_facts.h; empty here,
 * built in below); the V4's lists its fixed files. */

/* ---- light ---- */

/* The backlight class: /sys/class/backlight/backlight, max_brightness 2499, brightness 1249,
 * bl_power 0 (pwm-backlight). Levels 1..10
 * are max_brightness * level / 10, max_brightness read at run time (the V4's rule).
 * Screen off is bl_power 4, which keeps the level, as on the V4 (pwm_bl puts out 0 while bl_power
 * is not 0: PaperPlane's 4.4 drivers/video/backlight/pwm_bl.c:101-102; 7.2 not
 * read). kernel_h700_mainline.c; PP_SYSFS stands in for /sys in tests. */
#define PP_BACKLIGHT "class/backlight/backlight"
/* bl_power as the class reads it now (0 on, 4 off), -1 if unreadable. A test-only marker after the
 * write of mem (main.c): whether the kernel's resume lit the light before the menu did. */
long pp_backlight_power_read(void);

/* ---- sound ---- */

/* Card 0 `Codec` (sun4i-codec, H616 Audio Codec), built into the kernel: /dev/snd/controlC0 and pcmC0D0p, 8 controls.
 * Ranges from Linux 7.2 sound/soc/sunxi/sun4i-codec.c: `DAC Playback Volume`
 * 0-63, inverted, 63 = 0 dB, 1.16 dB steps; `Line Out Playback Volume` 0-31, 0-1 mute, 2-31 = -43.5..0 dB in 1.5 dB
 * steps; `Line Out Playback Switch` and `DAC Playback Switch` two values, 0-1. The latter is a DAPM mixer switch on the
 * only playback path (the DACs, the mixers, Line Out, LINEOUT, then the board's Speaker and Headphone). It is 0,0 at
 * boot, so DAPM powers nothing and a write times out with -EIO; ROCKNIX switches it on at boot too
 * (its alsa-ucm-conf patch H700/0002). The speaker's amplifier (the `Speaker` widget) sleeps at every power-up, in the
 * PCM's prepare: 700 ms upstream, 50 ms with PaperPlane's kernel patch 2010. It powers down 5 s after the last sound.
 *
 * After the first frame, at each pp_audio_setup (worker.c hardware_setup), the menu writes Line Out's switch on, the
 * DAC at 63 and `DAC Playback Switch` on, with no stream open, so nothing powers up and nothing can pop; the worker
 * then writes the level on Line Out (pp_h700_lineout_raw: 0 mute, 1..20 = raw 11 + level, -28.5..0 dB). Writing a value
 * a control already has changes nothing in DAPM, so a wake's set-up powers nothing either. Each control is written only
 * if the kernel describes it as above. A missing control or a failed write is always logged (audio_setup) and the menu
 * goes on; with pp_testlog every control is logged once before any write (audio_control), and each set-up's results. */
#define PP_SND_CTL "/dev/snd/controlC0"
#define PP_SND_PCM "/dev/snd/pcmC0D0p"
/* Line Out's raw value for volume level 0..20 (clamped). */
int pp_h700_lineout_raw(int level);

/* ---- headphone jack ---- */

/* An input switch, `H616 Audio Codec Headphone Jack`, EV_SW with SW_HEADPHONE_INSERT only (SW=4; the
 * codec's jack, sun4i-codec.c). input_evdev.c opens it by that switch, logs its state at the start and
 * at every change (jack headphones=0|1) and tells pp_jack_changed, in the menu and in a game (main.c run_game polls
 * every node but the joypad).
 *
 * The speaker while headphones are in: `Speaker Switch` (bool, 1 at boot), the DAPM pin switch of
 * the board's Speaker, is written 0 while headphones are in and 1 while they are out: at each pp_audio_setup
 * (why=start) and at every change after that (why=jack). A set-up's write is made in place (no stream is open, so it
 * returns at once); a change's on a thread of its own, so neither the menu nor a game waits for it. Every write is
 * logged (speaker_switch on= why= rc= ms=; a successful why=start one with pp_testlog only); a failure never stops the
 * menu.
 * What the kernel does then (Linux 7.2):
 * - In: the jack enables the Headphone pin, then sends the event; the menu's write powers the speaker down (PA GPIO
 *   low, no wait). A running stream keeps its path through the Headphone. Until that write the speaker plays too.
 * - Out: the jack disables the Headphone pin; with the Speaker pin still off DAPM powers the whole path down, and a
 *   running stream's DMA stalls until the menu's write enables the Speaker. That write powers the path
 *   up, then runs the speaker's event: PA GPIO high and a 50 ms msleep with DAPM's mutex and the card's controls lock
 *   held, so a volume write during it waits up to 50 ms in the kernel. Not worked around.
 * One Line Out level drives both outputs (the board's 74HC4052D mux after LINEOUT).
 * All of it only with the device's fact PP_CAP_JACK_SPEAKER (device_facts.h; 1 here, built in below): with it
 * 0 no node is taken for the jack and Speaker Switch is never written. */

/* ---- test mode ---- */

/* Only with the word pp_hwtest=1 on the kernel's command line (the last pp_hwtest= word decides),
 * read once after the first frame. Then: one key_raw line per key or switch event, light_set and
 * volume_set lines for every write, the controls again after the first set-up, and a 0.3 s tone
 * after the first volume write and after each change of level (tone lines with their timings, and
 * a tone_pcm line with the PCM's own figures at its end or failure). Nothing on screen. Off in
 * every other image.
 * pp_hwtest_parse: 1 if that command line asks for it. pp_hwtest_init: reads /proc/cmdline (on
 * the host, the environment's pp_hwtest, as platform_host.c's pp_cmdline_word) and keeps the
 * first frame's time for the tone lines. */
extern int pp_hwtest;
/* This platform has the test mode: input_evdev.c keeps each node's name for key_raw. */
#define PP_HWTEST_MODE 1
int pp_hwtest_parse(const char *cmdline);
void pp_hwtest_init(uint64_t first_frame_ms);

/* ---- test logging ---- */

/* Only with the word pp_testlog=1 on the kernel's command line (the last pp_testlog= word decides;
 * one word for the whole system: PaperPlane's overlay reads the same word), read in the same pass as
 * pp_hwtest and as early (pp_hwtest_init: after the first frame, before any thread starts; the
 * reading is shared with the V4, testlog.h, as is the title bar's TEST mark); on the
 * host, the environment's pp_testlog. With it, the measurement lines and the reads made only for
 * them (one line testlog on=1 says so): the sleep lines' added
 * keys (battery, suspend counts, wakeup sources, pm_wakeup_irq, the ARM counter: sleep_h700.h),
 * lid_switch, lid_event, lid_sync, power_supplies, audio_controls and audio_control (with
 * their reads), audio_setup and speaker_switch why=start when they succeed, readahead start (with
 * its reads), pause, resume and restart, wifi_icon, and RetroArch's lines in the menu's log (ra_log).
 * Without it the menu logs what the V4's does, the first frame's line, and this platform's own lines
 * for what happened (jack, speaker_switch why=jack, a failed gpu_module, game_prepare, readahead end and
 * skip, autopoweroff, every failure). Nothing else changes either way. pp_hwtest neither implies it nor
 * needs it. pp_testlog and pp_testlog_parse: testlog.h. */
#include "testlog.h"
/* Test mode, once a boot, on the GPU module's thread (after the first frame): /dev/input/js0 as
 * joydev numbers it for RetroArch, js0 name='...' axes=<n> buttons=<n> btnmap=<code,...>
 * axmap=<code,...> (JSIOCGNAME, JSIOCGAXES, JSIOCGBUTTONS, JSIOCGBTNMAP, JSIOCGAXMAP; Linux 7.2
 * drivers/input/joydev.c:536-590): button n is the n-th code of btnmap. The h700 retroarch.cfg's
 * numbers are from joydev's order (joydev.c:953-965: codes from BTN_JOYSTICK up, ascending, then
 * BTN_MISC's) applied to the keys above. */
void pp_h700_js0_log(void);
/* The first frame's time, as pp_hwtest_init kept it (readahead.c). */
uint64_t pp_h700_first_frame_ms(void);

/* ---- read-ahead for the first game ---- */

/* After a boot the first launch reads RetroArch, Mesa and the libraries from the card, so it is
 * much slower than later launches. readahead.c fills the page cache with those files in the
 * background from as soon as the GPU's module is loaded, and stops at a launch (readahead.h). */
/* Only with the device's fact PP_CAP_READAHEAD (device_facts.h; 1 here, built in below). The list
 * of files is this platform's (readahead.c), linked into this platform's binary only. */

/* ---- box art and clips ---- */

/* The previews (media.h) as on the V4, with this platform's build of pp-media: it opens hw:0,0 alone and writes no
 * mixer control. Every speaker power-up waits 50 ms in the PCM's prepare (above), so the helper prepares on its own
 * sound thread (the picture never waits) and, with "Play preview audio" on, the menu sends "P <gen>" when the 0.8 s wait
 * before a clip starts: the helper prepares the PCM then, and closes it if no clip follows within 2 s. Like a game, the
 * helper is killed and waited for before a launch and a sleep, so the PCM is free for RetroArch's dmix; a kill during a
 * power-up takes effect when the prepare returns (up to about 50 ms, Proposed from the source).
 * The "P" warm-up only with the device's fact PP_CAP_SPEAKER_WARMUP (device_facts.h; 1 here, built in below). */

/* ---- button sounds ---- */

/* The silence before the first button sound after the speaker powered up (uisound.h): the PCM's prepare already
 * waits 50 ms after the amplifier's enable GPIO (kernel patch 2010); the vendor's kernel waits 100 ms on every H700
 * model (pa_pin_msleep_0 = <100> in the RG SP, RG35XX SP, RG34XX and RG40XX H trees of knulli's vendor-kernel
 * image). 60 ms more starts the sound 110 ms after the enable. The RG SP's amplifier is up within 50 ms;
 * the RG40XXH's start-up time is not known. */
#define PP_SOUND_LEAD_MS 60

/* ---- CPU and wake alarm ---- */

/* CPU frequency is left to the kernel: nothing written. rtc0 is the PCF8563 and rtc1 the SoC's RTC (sun6i-rtc
 * 7000000.rtc). rtc0 has no interrupt in the device tree, so its alarm cannot wake the unit;
 * rtc1's can. rtc1 takes alarms, keeps counting while asleep and its alarm wakes the unit.
 * So pp_rtc_wakealarm (rtc0) refuses any alarm, and Power off delay arms rtc1,
 * relative to rtc1's own time; if the alarm never fires, the unit stays asleep. The test-only sleep loop
 * (pp_sleeploop, sleep_h700.h) arms rtc1 for its own wakes.
 * PP_WAKE_ALARM_RTC1 (chip.h wake_alarm_rtc1): the shared code (main.c suspend_once and woke_log, ui.c's Settings
 * rows) arms, judges and clears Power off delay's alarm on rtc1, and shows its row only when rtc1's wakealarm exists.
 * Without it (the RK3326, platform_linux.c) the alarm is rtc0's, armed at rtc0's time and cleared right after the
 * return. */
#define PP_WAKE_ALARM_RTC1 1

/* ---- host tests ---- */

/* This file's code (kernel_h700_mainline.c: light, sound, CPU, rtc0) runs in the host build too with the H700 as the
 * host's chip (chip.h: $PP_CHIP, or the build's PLATFORM), against a stand-in /sys (PP_SYSFS) and mixer; the
 * RK3326's are then platform_host.c's stand-ins, and its fake sleep also acts on that stand-in /sys (wakeup sources,
 * rtc1), on the lid and on the jack (input_fake.c). */

/* ---- the RG SP's test-only code ---- */

/* PP_SLEEP_TESTS (chip.h sleep_tests, a run-time check: one pp-menu for every chip) marks, in the shared sources,
 * the code that runs only for the RG SP's test boots, never on another chip: the sleep record (the testlog keys of
 * sleep_enter, sleep_woke, sleep_failed, sleep_wake and game_wake, with the wakeup sources, suspend
 * counts, pm_wakeup_irq, the battery's voltage and current, rtc1 and the ARM counter cnt=: sleep_h700.h),
 * the sleep loop (pp_sleeploop, pp_sleeploop_gap, its rtc1 alarm, sound probes, its files
 * and marks, pp_log_boot_no), ra_alsa_line, wifi_icon and ra_log (at most PP_RA_LOG_LINES lines,
 * above). Not behind it, on every platform, and kept for good: the media helper's test-boot lines
 * (audio_mixer, audio_probe, the kernel's sound lines, TSAY: src/helper/pp_media.c) and the menu's
 * PP_MEDIA_TESTLOG pass (src/features/media.c). Most of it runs only with pp_testlog=1 or its own word. It stays
 * until the RG SP's soak retires it: then every block behind this one name goes. It needs this platform's rtc1
 * alarm and wake order (main.c checks). log.c's two blocks for the loop are behind it too (log.c is a first-frame
 * source, pinned in tests/test_menu.py); their lock is every chip's (one flush at a time). */
#define PP_SLEEP_TESTS 1

/* The device's facts built in (the RG SP's): src/core/device_facts_default.h, made from PaperPlane's data. */

#endif
