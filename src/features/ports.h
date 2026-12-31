/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: Ports, PortMaster's games (every platform).
 *
 * PaperPlane's builder stages what PortMaster needs (bash, Python, SDL2, loop and squashfs) when frontend.json says
 * "ports": true; PortMaster itself is on GAMES in Roms/ports/PortMaster, from its official release (copied there, or
 * installed by Settings > Install PortMaster: pm-install.py). The system "Ports" lists the .sh files at the top of
 * Roms/ports; a port runs as a game does (main.c run_game), with:
 *   - bash running the script in its own process group, so a Power hold stops the port and everything it started;
 *   - its working folder Roms/ports, HOME on GAMES (Saves/ports), PATH with the ports' own programs and /usr/bin
 *     (ports.c PORTS_PATH: an ln that binds what FAT cannot link), and the game's environment otherwise, without
 *     gpSP's MALLOC_ARENA_MAX;
 *   - its output in PaperPlane/logs/ports/<its name>.txt, new each launch;
 *   - before each port, PortMaster's controller database cut to this device's line (ports_controls: PortMaster's own
 *     is too big for the environment it is passed in) and its libgl_PaperPlane.txt written (desktop OpenGL, Mesa's,
 *     never gl4es);
 *   - before the first port of a boot (pp_ports_prepare), /dev/fd and /dev/std* (bash's process substitution;
 *     devtmpfs has none) and the loop and squashfs modules.
 * A libretro port runs "$raloc/retroarch" with raloc=/usr/bin: the overlay's /usr/bin/retroarch is the menu's
 * RetroArch with retroarch-ports.cfg. Sleep in a port is the system's sleep. An external controller connected at a
 * port's launch is player 1: the port's environment hides the device's own buttons from SDL
 * (SDL_GAMECONTROLLER_IGNORE_DEVICES), so the controller is SDL's and gptokeyb's only one; Power still leaves the port
 * (the menu reads it itself). */
#ifndef PP_PORTS_H
#define PP_PORTS_H

#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>

/* A port's end the menu shows as an error (its banner): bash failing to run the script (126, 127), or a signal
 * nobody asked for (a crash). A quit is no error: bash ended by SIGTERM, SIGKILL or SIGINT (PortMaster's gptokeyb
 * hotkey+Start runs pkill -f <the game's name>, which matches the script's own bash too: status 143), or by SIGPIPE
 * (the same pkill matches the tee of a script that sends its output through `exec > >(tee "$GAMEDIR/log.txt")`, as
 * PortMaster's scripts do, when the game's folder holds its name; bash's next line then writes into the closed pipe:
 * likely status 141 after a quit with the hotkey), and any exit code of the script's (128+N for a game that was
 * signalled among them). A stop the menu asked for (stop_asked) is never an error. status as waitpid gives it. */
static inline int pp_ports_exit_failed(int status, int stop_asked)
{
	if (stop_asked) return 0;
	if (WIFSIGNALED(status)) {
		int sig = WTERMSIG(status);
		return sig != SIGTERM && sig != SIGKILL && sig != SIGINT && sig != SIGPIPE;
	}
	if (WIFEXITED(status)) return WEXITSTATUS(status) == 126 || WEXITSTATUS(status) == 127;
	return 1;
}

/* A process's environment (NUL-separated, len bytes, as <proc>/<pid>/environ): 1 with *w and *h from PortMaster's
 * DISPLAY_WIDTH and DISPLAY_HEIGHT (pp_ports_pm_size_log), else 0 (-1 each). Pure. */
static inline int pp_ports_env_size(const char *env, size_t len, int *w, int *h)
{
	*w = *h = -1;
	for (size_t i = 0; i < len;) {
		const char *e = env + i;
		size_t n = 0;
		while (i + n < len && e[n]) n++;
		if (n > 14 && !strncmp(e, "DISPLAY_WIDTH=", 14)) *w = atoi(e + 14);
		else if (n > 15 && !strncmp(e, "DISPLAY_HEIGHT=", 15)) *h = atoi(e + 15);
		i += n + 1;
	}
	return *w > 0 && *h > 0;
}

/* Once per boot, before the first port (the main thread, before its fork): the links and modules
 * above, and GAMES/Saves/ports. Logs what it did (ports_prepare). */
void pp_ports_prepare(void);
/* base (the game's environment, NULL-terminated) with HOME and PATH for a port, the Ports-only library folder first on
 * LD_LIBRARY_PATH (ports.c PORTS_LIB_DIR) and without MALLOC_ARENA_MAX; a new array (free it), or base when out of
 * memory. Built before fork. */
char **pp_ports_environment(char **base);
/* The output for the ports launched from now on (main.c, before each port; hdmi.h). tv 1 while the menu's picture is on
 * the TV: the port's SDL takes the TV's connector only (SDL_KMSDRM_CONNECTOR) and keeps the panel's size, panel_w x
 * panel_h, scaled to the TV's mode with the aspect ratio kept (SDL_KMSDRM_SCALE_FROM; PaperPlane's
 * packages/sdl2/patches/0008), and RetroArch through usr/bin/retroarch (2048) the TV's connector
 * (video_monitor_index 2 in $PAPERPLANE_RUN/retroarch-ports-runtime.cfg, as main.c's runtime file for games; the file
 * is removed on the panel). On a test boot (pp_testlog) every port's SDL also logs its frames (SDL_KMSDRM_STATS=1:
 * "PP_SDL" lines in the port's log). */
void pp_ports_output(int tv, int panel_w, int panel_h);
/* The sound for the ports launched from now on (main.c sound_route, before each port): ALSA's default PCM is pcm
 * (PP_ALSA_PCM: the frontend's asound.conf; pp_hdmi_mix on the TV, pp_bt_mix with a Bluetooth audio device), whatever
 * library the port plays through; NULL: the device's own (asound.conf's default). */
void pp_ports_sound(const char *pcm);
/* A test boot only (main.c, after a port's exit): SDL's frame lines ("PP_SDL ...") from the port's log on GAMES into the
 * menu's log (port_sdl line='...'), at most 40, so that the boot's record keeps them after the next launch of the same
 * port has written its log anew. */
void pp_ports_log_sdl_lines(const char *script);
/* The name the port's log file uses (ports/<name>.txt). */
void pp_ports_log_name(const char *script, char *out, size_t len);
/* PortMaster takes its display size from the first connected /sys/class/drm/card*-* in name order (its device_info.txt,
 * release 2026.11.17), and card0-HDMI-A-1 comes before the panel's card0-Unknown-1. So on the TV the
 * whole port runs in a mount namespace of its own in which the TV's connector reads "disconnected" with no modes
 * (stand-in files bound over them in the child before execve), and PortMaster keeps the panel's size. SDL, libdrm and
 * Mesa read the connectors by ioctl, never through sysfs, so they still find the TV. What the port
 * mounts goes with the namespace. A step that fails: the port starts as it is, and the log says which (port_tv_hidden
 * ok=0 step= err=). The proper fix is a PaperPlane entry in PortMaster's device_info.txt.
 * PP_FAKE_TV_HIDE (host tests): the step that fails, none when empty. */
/* A test boot logs the size PortMaster gave the port (port_pm_size size=WxH|- procs= why=), PP_PORTS_PM_SIZE_AT_MS
 * after the launch or at the port's end if sooner: DISPLAY_WIDTH and DISPLAY_HEIGHT from the environment of a process
 * in the port's group (<PP_PROC>/<pid>/environ). */
#define PP_PORTS_PM_SIZE_AT_MS 4000
void pp_ports_pm_size_log(pid_t group, const char *why);
/* bash running script (absolute) in its own process group, its folder as the working folder,
 * stdin /dev/null, stdout and stderr into PaperPlane/logs/ports/<name>.txt, after PortMaster's controller
 * database is made this device's (ports_controls) and its libgl_PaperPlane.txt written; env plus the hint that hides the device's buttons while an
 * external controller is connected (logged: port_players). The pid (the group's id), or -1. */
pid_t pp_ports_spawn(const char *script, char **env);
/* A program that is no port but runs as one (PICO-8: pico8.h): argv in dir, argv[0] its path or one relative to dir, with
 * env (pp_ports_environment's) and that hint, its own process group (the pid), stdin /dev/null, its output in
 * PaperPlane/logs/<log>. None of PortMaster's files, and the TV not hidden from /sys.
 * sh: the program that is /bin/sh for it and what it starts, for a program whose system() must find the PATH's commands
 * before BusyBox's own (BusyBox's sh runs its own whatever the PATH says). Bound over /bin/sh in a mount namespace of
 * its own, as the TV is hidden from a port, so nothing else sees it. A step that fails: it starts with the device's
 * /bin/sh, and the log says which (program_sh ok=0 step= err=). NULL: the device's.
 * PP_FAKE_OWN_SH (host tests, which bind nothing): the step that fails, none when empty. */
pid_t pp_ports_spawn_program(const char *dir, char *const argv[], char **env, const char *log, const char *sh);

/* After the port's bash has ended (main.c, before the menu takes the display back): the port's whole group gone
 * first, on every device with Ports (a game can still hold the DRM card just after its script's SIGTERM end;
 * the take-back then fails and the menu falls back to fb0). Nothing left (the usual end): no wait. Else what the
 * script left is asked to end (SIGTERM; after the menu's own stop, stopped, not again), waited for at most 2 s, then
 * SIGKILL and at most 0.5 s more. A test boot logs it: port_group_end left= stopped= waited_ms= killed= still= ms=. */
void pp_ports_group_end(pid_t group, int stopped);

/* The mounts a port leaves behind (port_mounts.h): noted before its fork; after its process group has ended
 * (SIGKILL sent), the port's ones unmounted and their loops freed (log: port_mounts); at the menu's exit, every
 * mount and loop on GAMES (log: games_mounts_exit), before PaperPlane unmounts GAMES. */
void pp_ports_mounts_before(void);
void pp_ports_mounts_after(pid_t group);
void pp_ports_mounts_exit(void);

/* Roms/ports/PortMaster.sh: 1 missing, 0 there (or no Python or installer on this image), -1 not
 * looked at yet (the card not ready). The Settings row "Install PortMaster" shows while it is 1, on an
 * image with Wi-Fi. pp_portmaster_check looks (one stat on GAMES: when Settings opens, after an install
 * and after a port). */
int pp_portmaster_missing(void);
void pp_portmaster_check(void);
/* python3 running pm-install.py for Roms/ports, in its own process group, its output in
 * PaperPlane/logs/portmaster-install.txt. The pid, or -1. */
pid_t pp_portmaster_install_start(void);
/* What it runs on, for PICO-8 too (pico8.h): the image's Python, its bash, and script run by that Python with arg in
 * its own process group, its output in PaperPlane/logs/<log>. The pid, or -1. */
const char *pp_ports_python(void);
const char *pp_ports_bash(void);
pid_t pp_ports_installer_start(const char *script, const char *arg, const char *log);
/* The banner for the installer's exit (pm-install.py's codes; -1: it could not start), in the language in force. */
const char *pp_portmaster_install_text(int rc);

#endif
