/* PaperPlane menu: standalone PPSSPP, Settings > PSP emulator (every platform). GPL-2.0-only, see LICENSE.
 *
 * With "Standalone", a PSP game from the PSP list runs in PPSSPP's own program (PaperPlane's ppsspp-standalone
 * package, packed in PP_PSP_SA_DIR by scripts/make_frontend.py) in place of RetroArch with PPSSPP's core. The launcher,
 * run-ppsspp.sh beside the menu (frontend/shared/overlay), starts it with the game at once and comes back when it ends
 * (PPSSPP's --pause-menu-exit); it writes PPSSPP's settings and controls once, logs to PaperPlane/logs/ppsspp.txt, and
 * ends a PPSSPP that shows no frame (its watchdog). The menu runs it as a game, in its own process group like a port.
 *
 * Saved and resumed as a RetroArch game: PaperPlane's ppsspp-standalone patch 0008 takes the same requests as
 * RetroArch's patches 0003 and 0008 (the resume request at a Power hold or Auto power off, PP_SWITCHER_FRAME for the
 * game switcher's exit save, PP_RESUME_LOAD with its hold until the restored game) and writes the same result files,
 * so the resume boot and Recent games take it as they take RetroArch's. Its states are its own (PPSSPP's file, not
 * RetroArch's): a state resumes in the emulator that wrote it, whatever the setting (the resume marker's core is the
 * program, a Recent games entry says emulator=standalone). Settings > Hotkeys writes PPSSPP's controls.ini too
 * (hotkeys.h). On the TV as on the panel (pp_psp_sa_spawn's output): a TV plugged in or out saves the game and starts
 * it again from that state on the new output, behind the Resuming screen, as a RetroArch game. Main.c run_game decides
 * per launch (psp_sa_wanted). */
#ifndef PP_PSP_SA_H
#define PP_PSP_SA_H

#include <stddef.h>
#include <sys/types.h>

/* The program's folder (PP_PSP_DIR overrides it: host tests) and the launcher (PP_PSP_LAUNCHER). */
#define PP_PSP_SA_DIR "/frontend/paperplane/ppsspp"
#define PP_PSP_SA_LAUNCHER "/frontend/paperplane/run-ppsspp.sh"

/* 1 when the image has the program (<dir>/PPSSPPSDL, executable): the Settings row shows and the setting acts. Looked
 * at once, at the first call (one stat), and kept. */
int pp_psp_sa_available(void);
/* The program's path (the resume marker's core for a standalone state), and whether path is it. */
void pp_psp_sa_program(char *out, size_t len);
int pp_psp_sa_is_program(const char *path);
/* 1 when the device's joypad has a right stick now and the device has one (input.h pp_input_sticks): PPSSPP's controls
 * give it the second stick (hotkeys.h). The menu's thread. */
int pp_psp_sa_right_stick(void);
/* Standalone PPSSPP's exit save of rom, the game switcher's auto state (PaperPlane's ppsspp-standalone patch 0008): in
 * the memory stick's state folder (GAMES/Saves, run-ppsspp.sh), PSP/PPSSPP_STATE/<rom's file name without its
 * extension>.auto.ppst, games the GAMES root. Its path into out; 0 when the file is there, -1 when not. */
int pp_psp_sa_exit_state(const char *games, const char *rom, char *out, size_t len);

/* Where the game is shown and heard (main.c spawn_sa). turn: "SDL_KMSDRM_ROTATION=180" for a panel mounted upside down
 * (PaperPlane's ppsspp-standalone patch 0002), or NULL. tv 1 while the menu's picture is on the TV: SDL3 puts the TV's
 * connector first in its displays (SDL_VIDEO_DISPLAY_PRIORITY, upstream's KMSDRM_SortDisplays; the display's name is
 * Linux's, libdrm's drmModeGetConnectorTypeName and the type's number: PP_HDMI_CONNECTOR), and PPSSPP takes the first
 * display's mode for its window and opens it there (SDLMain.cpp: displayIDs[0], SDL_WINDOWPOS_UNDEFINED_DISPLAY(0)):
 * the TV's mode the menu left lit, so no mode change on the TV, and PPSSPP lays its picture out at that size itself
 * (its internal resolution as on the panel, ppsspp.ini's). sound_tv 1 while the TV plays the sound: SDL's default ALSA
 * device is pp_hdmi, the PCM RetroArch's audio_device names on the TV (main.c write_runtime_cfg). */
struct pp_psp_sa_output {
	const char *turn;
	int tv, sound_tv;
};
/* The launcher for rom in a process group of its own (the pid is the group's id), stdin /dev/null, its output into the
 * menu's log; env is the game's environment (NULL-terminated, built before fork), without MALLOC_ARENA_MAX (start.sh's,
 * for gpSP; PPSSPP's threads allocate in parallel) and with out's variables (above). The pid, or -1. */
pid_t pp_psp_sa_spawn(const char *rom, char **env, const struct pp_psp_sa_output *out);

#endif
