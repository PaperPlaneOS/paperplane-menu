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
 * (hotkeys.h). Not part of it: the TV. With the menu's picture or sound on the TV, a PSP game runs in RetroArch (a
 * standalone state then starts the game fresh there, as a state that does not load), and a TV plugged in or out stops
 * a standalone game back to the menu. Main.c run_game decides per launch (psp_sa_wanted). */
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
/* 1 when the device's joypad has a right stick now (input.h pp_input_sticks): PPSSPP's controls give it the second
 * stick (hotkeys.h). The menu's thread. */
int pp_psp_sa_right_stick(void);

/* The launcher for rom in a process group of its own (the pid is the group's id), stdin /dev/null, its output into the
 * menu's log; env is the game's environment (NULL-terminated, built before fork), without MALLOC_ARENA_MAX (start.sh's,
 * for gpSP; PPSSPP's threads allocate in parallel) and with turn ("SDL_KMSDRM_ROTATION=180" for a panel mounted upside
 * down, PaperPlane's ppsspp-standalone patch 0002) when not NULL. The pid, or -1. */
pid_t pp_psp_sa_spawn(const char *rom, char **env, const char *turn);

#endif
