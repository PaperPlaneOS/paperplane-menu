/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: what Linux 7.2 gives every chip PaperPlane runs it on, the same way on each: the display's card by
 * its driver's name, the GPU's modules loaded with BusyBox's modprobe on a thread of their own after the first frame,
 * Panfrost's runtime PM waited on before a sleep, Mesa's shader cache on GAMES, RetroArch's lines in a test boot's
 * log. Included by each chip's header (kernel_rk3326_mainline.h: Makefile PLATFORM=rk3326, the A10 Mini V4 and the
 * R36S; kernel_h700_mainline.h: PLATFORM=h700, the Anbernic H700 handhelds) after its own names: PP_GPU_DEVICE, the
 * GPU's platform device. The code is kernel_mainline.c; each chip's own is kernel_<chip>_mainline.c. Nothing here runs
 * before the first frame.
 *
 * Kernel facts are from the pinned linux-7.2 tree. */
#ifndef PP_KERNEL_MAINLINE_H
#define PP_KERNEL_MAINLINE_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h> /* pid_t: pp_gpu_idle_wait */

/* The GPU's platform device: the chip's (chip.h gpu_device), from its header's PP_GPU_DEVICE. */

/* ---- the display's card ---- */

/* KMS: the card whose DRM driver is the chip's PP_KMS_DRIVER, found by DRM_IOCTL_VERSION on /dev/dri/card0..7, never
 * by its number: Panfrost ("panfrost", Linux 7.2 drivers/gpu/drm/panfrost/panfrost_drv.c) is a module loaded after the
 * first frame (below) and is then a second card, before or after the display's. display_fb.c opens the display by that
 * name; the hand-over before a game is main.c hand_over_to_kms. The first card whose driver is `driver`, opened
 * read-write, or -1 (errno ENODEV) with no such card; `seen` gets every card's name, as "card0=rockchip
 * card1=panfrost". */
int pp_drm_open_by_driver(const char *driver, char *seen, size_t len);

/* ---- kernel modules: BusyBox's modprobe ---- */

/* The GPU (both chips) and the RK3326's sound and DDR rate driver are modules on the root, under /lib/modules/<uname
 * -r>/ with a modules.dep (PaperPlane's image builder). The menu loads them with PaperPlane's command, BusyBox's
 * modprobe (PP_MODPROBE modprobe <name>): it reads modules.dep, loads each module's dependencies first, in
 * modules.dep's order, and exits 0 also when the module is loaded already (BusyBox 1.37 modutils/modprobe.c;
 * PaperPlane's pinned Debian busybox-static 1:1.37.0-6+b9, the root's /bin/busybox).
 * One program started per call, its output (stdout and stderr) kept for the log line: pp_module_load runs
 * PP_MODPROBE modprobe <module>; pp_modules_load, for a set of 2 to 8, PP_MODPROBE modprobe -a <module>..., which
 * loads them in the order given, each with its dependencies first, tries every one even after a failure and exits 1
 * if any failed (the pinned BusyBox with the RK3326 kernel's modules.dep in an arm64 container: a container run,
 * not a device; one process in place of one per name, about 1.1 ms each there). Both return the exit
 * status, 128 + a signal, or -errno if it could not be started; out gets what it printed (at most len - 1 bytes, one
 * line, quotes made '?'). On the host (tests) the program is $PP_GPU_MODPROBE, and with none set nothing is run
 * (rc 0). PP_MODPROBE is the program (the checks build with a stand-in); its arguments are fixed. */
#ifndef PP_MODPROBE
#define PP_MODPROBE "/bin/busybox"
#endif
int pp_module_load(const char *module, char *out, size_t len);
int pp_modules_load(const char *const *modules, int n, char *out, size_t len);
/* The same with the host's program from $<host_env>, and host_none_rc returned when it is not set (the H700's TV sound,
 * hdmi.h pp_modprobe: $PP_HDMI_MODPROBE, -ENOSYS). The device ignores both. */
int pp_modprobe_with(const char *host_env, int host_none_rc, const char *module, char *out, size_t len);

/* ---- the GPU's thread ---- */

/* The worker starts it right after the sound's set-up (worker.c hardware_setup: after the first frame and the systems
 * list; sound must be usable within 2 s of the menu), so neither the list nor the first sound waits for it.
 * Whether the menu loads it at all is the device's fact PP_GPU_MODULES (device_facts.h). A launch waits for it (main.c
 * run_game), at most PP_GPU_WAIT_MS: game_prepare gpu=<ready|failed|timeout> gpu_rc= gpu_wait_ms=
 * since_game_exit_ms=. After a failure or that time the game is started all the same; no retry.
 * pp_gpu_module_start and pp_gpu_module_wait: platform.h; the thread is kernel_mainline.c's, and what it runs is the
 * chip's:
 *   pp_chip_gpu_load   the GPU's modules and what a launch needs with them; its result is the wait's rc (0: ready).
 *   pp_chip_gpu_after  then, once a waiting launch has been let go: what no launch waits for. */
int pp_chip_gpu_load(void);
void pp_chip_gpu_after(void);

/* ---- the GPU's state in a game (test boots) ---- */

/* PP_GPU_GAME_LOG: with pp_testlog only, run_game (main.c) calls pp_gpu_game_log("launch") once the GPU's modules are
 * ready, before the display's hand-over, pp_gpu_game_log("handover") after it, the last point before RetroArch's exec,
 * and pp_gpu_game_log("exit") once RetroArch has exited. Each chip logs its own lines (its header says which). */
#define PP_GPU_GAME_LOG 1
void pp_gpu_game_log(const char *at);

/* ---- the GPU's clock in a heavy system's game ---- */

/* pp_gpu_game_top(1): run_game (main.c), for a system with PP_SYS_F_GPU_TOP (systems.h), once the GPU's modules are
 * ready and before pp_gpu_game_log("launch"); pp_gpu_game_top(0) after every game's exit, after its "exit" line, which
 * puts back what (1) changed (nothing when it changed nothing), also after RetroArch crashed. Each chip's own:
 *   H700    the GPU's devfreq governor to "performance" (its top step) for the game, the one it had put back after
 *           (kernel_h700_mainline.h).
 *   RK3326  nothing: the GPU's and the memory's governors are "performance" for every game and the menu already
 *           (kernel_rk3326_mainline.h, platform.h pp_performance_on). */
void pp_gpu_game_top(int on);

/* ---- the GPU before a sleep ---- */

/* Panfrost refuses a system sleep while a GPU job is in flight: its suspend (pm_runtime_force_suspend) returns
 * -EBUSY unless no job is running, and a device already runtime-suspended (50 ms after its last job) is left alone
 * (Linux 7.2). The GPU's suspend comes about 1 ms after the tasks are frozen, so a game's frame in
 * flight then fails the sleep (last_failed_dev=1800000.gpu, "returns -16"). So right
 * before the write of mem (main.c suspend_once), pp_gpu_idle_wait stops a running game (SIGSTOP: no new jobs; the
 * freezer takes a stopped task; game < 0: a port's process group), waits for its stop (at most PP_GAME_STOP_WAIT_MS)
 * and one PP_GPU_IDLE_POLL_MS more, then reads the GPU's power/runtime_status every PP_GPU_IDLE_POLL_MS until
 * "suspended", at most PP_GPU_IDLE_WAIT_MS. "active", "suspending" and "resuming" are waited on; any other answer ends
 * the wait. The game stays stopped across the write and its retry; main.c then continues it. Returns the ms from the
 * stop (or the call) to the end; state gets the last answer (both in a test boot's sleep_woke and sleep_failed
 * lines). */
/* The GPU's runtime_status file under $PP_SYSFS (/sys) for the chip it runs on (its header's PP_GPU_RUNTIME_STATUS). */
void pp_gpu_runtime_status(char *out, size_t len);
#define PP_GPU_IDLE_WAIT_MS 300
#define PP_GPU_IDLE_POLL_MS 5
#define PP_GAME_STOP_WAIT_MS 20
int pp_gpu_idle_wait(pid_t game, char *state, size_t len);

/* ---- the shader cache ---- */

/* Mesa's shader cache, kept on GAMES (PP_SHADER_CACHE_DIR under the GAMES root; Mesa makes the folder and its
 * mesa_shader_cache/ inside: src/util/disk_cache_os.c, Mesa 26.2.4), so a shader compiled once is
 * read back in later sessions. start.sh turns the cache off for everything it starts (its comment: making a cache
 * seeds a number from /dev/urandom, and before the kernel's random pool is ready that read waits).
 * game_environment (main.c) turns it on for a game only when pp_shader_cache_ready() says
 * the pool is ready (getrandom with GRND_NONBLOCK gives a byte), so no game start waits for it; a game started before
 * then runs without the cache. On a test boot one line each launch: shader_cache on=<1|0>. */
#define PP_SHADER_CACHE_DIR "PaperPlane/shader-cache"
int pp_shader_cache_ready(void);

/* ---- RetroArch's log (test boots) ---- */

/* RetroArch's log (main.c, $PAPERPLANE_RUN/retroarch.log, kept on GAMES as PaperPlane/logs/retroarch-last.txt): after
 * each game its key lines go into the menu's own log too, as ra_log line='...': the video and context
 * drivers' lines ([KMS], [DRM], [EGL]), the GL renderer and version, ALSA's, every [ERROR] line, the dynamic loader's
 * "error while loading shared libraries", the resume patch's PP_RESUME lines and the shader preset RetroArch found
 * (and Mesa's own on a chip with PP_RA_LOG_MESA), at most PP_RA_LOG_LINES of them, with pp_testlog only. */
#define PP_RA_LOG_LINES 40

#endif
