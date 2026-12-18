/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: Settings > General > Diagnostic logs.
 *
 * Off by default; local only: nothing is sent anywhere. While it is on (and never on a test boot, which keeps its own
 * logs whatever the setting says):
 *   - the menu keeps $PAPERPLANE_RUN/diag, one line, the boot's log number (log.c, boot-<n>.txt on GAMES; its presence
 *     is what PaperPlane's logger reads). The logger then writes its full boot record, a test boot's, masked, to
 *     GAMES as PaperPlane/logs/system-<n>.txt and .csv, the newest 20 boots kept (PaperPlane's logger.sh
 *     write_record). It starts with the next record: the settled one about 10 s into a boot, or at once when the row
 *     is turned on (pp_diag_apply runs PaperPlane's "logger.sh wake diag");
 *   - each game's emulator log (RetroArch's, standalone PPSSPP's) is kept as PaperPlane/logs/<emulator>-<n>-<game of
 *     the boot>.txt, its last PP_DIAG_GAME_LOG_MAX bytes, the newest PP_DIAG_GAMES_KEEP games kept;
 * and, as on a test boot (testlog.h pp_diag_or_test):
 *   - each port's run kept as PaperPlane/logs/ports/<name>-<n>-<game>.txt (pp_diag_port_log);
 *   - the kernel's log per boot, masked: PaperPlane/logs/kernel-<n>.txt (kernel_file.h);
 *   - the sleep's lines with the battery's charge and voltage, and the test boot's log lines that cost no read or
 *     write of their own (the read-ahead's pauses, the panel's vsync, the shader cache, the random pool, the button
 *     sounds' device).
 * The menu's own boot-<n>.txt, retroarch-last.txt and the ports' logs are written on every boot, setting or not.
 * Turned off: the file goes, nothing more is written; what is on GAMES stays for the user to send or delete.
 *
 * Off costs nothing at the menu's start or a game's: the setting is one line of settings.txt, read with the others,
 * and every step here is behind it. Worker thread only, after the first frame; pp_diag_on from any thread. */
#ifndef PP_DIAG_LOGS_H_
#define PP_DIAG_LOGS_H_

#define PP_DIAG_GAMES_KEEP 10
#define PP_DIAG_GAME_LOG_MAX (512 * 1024)

/* 1 while the setting is on and this is not a test boot. */
int pp_diag_on(void);
/* The setting's value, at the start (wake 0: PaperPlane's settled timer starts its logger) or after a change (wake 1:
 * the record now). Writes or removes the run file; logs diag_logs on=<0|1> once a change. */
void pp_diag_apply(const char *games_root, int on, int wake);
/* After a game: its emulator's log (src, emulator "retroarch" or "ppsspp") kept on GAMES, then the oldest beyond
 * PP_DIAG_GAMES_KEEP removed. Nothing unless pp_diag_on. */
void pp_diag_game_log(const char *games_root, const char *src, const char *emulator);
/* After a port, on a test boot or with Diagnostic logs on: its log (PaperPlane/logs/ports/<name>.txt, written anew at
 * each start) kept as ports/<name>-<boot>-<game>.txt, its last PP_DIAG_GAME_LOG_MAX bytes, the newest
 * PP_DIAG_GAMES_KEEP of every port's kept (pp_diag_prune_ports). name: the port's (ports.h pp_ports_log_name). */
void pp_diag_port_log(const char *games_root, const char *name);
/* The rotation of ports/: <name>-<boot>-<game>.txt (the two numbers last), the newest keep by boot then game; a port's
 * own log and anything else never touched. Returns how many it removed, -1 if the folder can't be read. */
int pp_diag_prune_ports(const char *dir, int keep);
/* The rotation on one folder: <emulator>-<boot>-<game>.txt (retroarch or ppsspp, digits), the newest keep by boot
 * then game; anything else is never touched. Returns how many it removed, -1 if the folder can't be read. */
int pp_diag_prune_games(const char *dir, int keep);

#endif
