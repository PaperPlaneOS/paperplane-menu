/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: PICO-8's own program (every platform).
 *
 * PICO-8 is sold by Lexaloffle; nothing of it is in the image. Its owner copies the Raspberry Pi zip into Roms/pico8,
 * and Settings > Install PICO-8 (pico8_screen.h) takes the 64-bit program out of it (pico8-install.py). While pico8_64
 * and pico8.dat are in Roms/pico8, every game of the PICO-8 list runs in it in place of fake-08, whichever of the
 * system's folders it is in, and Splore.p8, which the installer puts first in the list (listing.h PP_EXT_SPLORE), opens
 * Splore, PICO-8's browser of carts.
 *
 * It runs as a port does (ports.h pp_ports_spawn_program: its own process group, SDL's output, sound and controllers),
 * with its settings, saves and downloads in Saves/pico8/pico-8 and its output in PaperPlane/logs/pico8.txt.
 *
 * Splore downloads with system("wget ..."). /bin/sh is BusyBox, which runs its own wget, and that one cannot read the
 * certificate the BBS has (a P-384 key): "could not connect to bbs" at every cart. So PICO-8 has bash as its /bin/sh
 * (ports.h pp_ports_spawn_program) and a PATH that starts with pico8-bin, whose wget is the image's curl. An image
 * without bash, curl or that wget: BusyBox's, as before.
 *
 * It has no states: no resume, no Recent games, no Switch game. Quit game's hotkey is the menu's (main.c p8_quit_event):
 * SIGTERM, which SDL gives PICO-8 as a closed window, then SIGKILL. */
#ifndef PP_PICO8_H
#define PP_PICO8_H

#include <stddef.h>
#include <sys/types.h>

struct pp_system;

/* Looks whether it is installed (two access on the card): when the systems are read (worker.c, with PICO-8 among them),
 * when Settings, the PICO-8 list or a game of it is opened, and after a change in Files, a file transfer or an install
 * (ui.h pp_ui_folders_changed). Its name on the screens follows (systems.h pp_system_title). Any thread.
 * pp_pico8_native: 1 when sys's games run in it, as last looked. */
void pp_pico8_check(void);
int pp_pico8_native(const struct pp_system *sys);
/* The same, looked at now, for a thread of its own (Recent games' list): nothing kept. */
int pp_pico8_native_now(const struct pp_system *sys);
/* The Settings row shows: not installed as last looked, on an image with the installer and Python. */
int pp_pico8_offered(void);

/* 1 when Roms/pico8 has a zip, whatever its name: the installer looks inside each. */
int pp_pico8_zips(void);

/* The installer, in a process group of its own, its output in PaperPlane/logs/pico8-install.txt: it tries every zip there
 * until one is PICO-8's for the Raspberry Pi. The pid, or -1. */
pid_t pp_pico8_install_start(void);
/* The banner for its exit code (PP_PICO8_NO_ZIP: no zip to install from; -1: it could not start), in the language in
 * force. */
#define PP_PICO8_NO_ZIP 2
const char *pp_pico8_install_text(int rc);

/* PICO-8 with rom, or Splore for its entry, env the ports' (ports.h pp_ports_environment). The pid (the group's id), or
 * -1. */
int pp_pico8_is_splore(const char *rom);
pid_t pp_pico8_spawn(const char *rom, char **env);

#endif
