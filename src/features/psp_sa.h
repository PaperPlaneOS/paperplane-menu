/* PaperPlane menu: standalone PPSSPP, Settings > PSP emulator (every platform). GPL-2.0-only, see LICENSE.
 *
 * With "Standalone", a PSP game from the PSP list runs in PPSSPP's own program (PaperPlane's ppsspp-standalone
 * package, packed in PP_PSP_SA_DIR by scripts/make_frontend.py) in place of RetroArch with PPSSPP's core. The launcher,
 * run-ppsspp.sh beside the menu (frontend/shared/overlay), starts it with the game at once and comes back when it ends
 * (PPSSPP's --pause-menu-exit); it writes PPSSPP's settings and controls once, logs to PaperPlane/logs/ppsspp.txt, and
 * ends a PPSSPP that shows no frame (its watchdog). The menu runs it as a game, in its own process group like a port:
 * Power held stops the group, then the device powers off; a TV plugged in or out stops it back to the menu.
 *
 * Not part of a standalone game yet: no resume state at a power-off and no Resuming at the next start, no entry in
 * Recent games (the game switcher's exit save is RetroArch's), Settings > Hotkeys (RetroArch's: PPSSPP has its own
 * combinations, the launcher's controls.ini), and the TV: with the menu's picture or sound on the TV, a PSP game runs
 * in RetroArch as before. A game the menu resumes (the resume boot, Recent games with a state, a switch of output)
 * runs in RetroArch too: its state is RetroArch's. Main.c run_game decides per launch (pp_psp_sa_wanted). */
#ifndef PP_PSP_SA_H
#define PP_PSP_SA_H

#include <sys/types.h>

/* The program's folder (PP_PSP_DIR overrides it: host tests) and the launcher (PP_PSP_LAUNCHER). */
#define PP_PSP_SA_DIR "/frontend/paperplane/ppsspp"
#define PP_PSP_SA_LAUNCHER "/frontend/paperplane/run-ppsspp.sh"

/* 1 when the image has the program (<dir>/PPSSPPSDL, executable): the Settings row shows and the setting acts. Looked
 * at once, at the first call (one stat), and kept. */
int pp_psp_sa_available(void);

/* The launcher for rom in a process group of its own (the pid is the group's id), stdin /dev/null, its output into the
 * menu's log; env is the game's environment (NULL-terminated, built before fork), without MALLOC_ARENA_MAX (start.sh's,
 * for gpSP; PPSSPP's threads allocate in parallel) and with turn ("SDL_KMSDRM_ROTATION=180" for a panel mounted upside
 * down, PaperPlane's ppsspp-standalone patch 0002) when not NULL. The pid, or -1. */
pid_t pp_psp_sa_spawn(const char *rom, char **env, const char *turn);

#endif
