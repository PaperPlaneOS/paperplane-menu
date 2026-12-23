/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: RetroAchievements, as the menu runs it: the account and its switches, what each game gets of them,
 * and pp-raproxy (src/raproxy/pp_raproxy.c), the PaperPlane port of RAOfflineProxy.
 *
 * One small file holds the account and the switches: GAMES PaperPlane/accounts/retroachievements.txt (user=, token=
 * by pp-raproxy's login; enabled= and mode= by the menu). A login writes it without the switches: RetroAchievements on
 * with Offline achievements. Hardcore mode and Offline achievements are one setting (mode=), so never both on. The
 * password goes to pp-raproxy on its standard input and is never kept.
 *
 * Nothing here runs before the first frame or at the boot: the file is read when a game starts and when the screen
 * opens. RetroArch gets its settings in the menu's runtime file (main.c write_runtime_cfg). With Offline achievements it
 * talks to pp-raproxy on 127.0.0.1, else to the server itself. Standalone PPSSPP's build has no HTTPS: it always talks
 * to pp-raproxy, which without Offline achievements passes everything on as it is. The menu opens the listening
 * socket, so the game never waits for pp-raproxy, started right after it and ended after it. */
#ifndef PP_CHEEVOS_H
#define PP_CHEEVOS_H

#include <stddef.h>
#include <stdint.h>

struct pp_system;

enum pp_chv_mode { CHV_PLAIN, CHV_OFFLINE, CHV_HARDCORE };

struct pp_chv_account {
	char user[64], token[96]; /* both empty: nobody is logged in */
	int enabled;
	int mode; /* enum pp_chv_mode */
};

/* The image has pp-raproxy and the device has Wi-Fi. Looked at once, when first asked. */
int pp_chv_available(void);

/* Pure (unit tests): the file's text into a (a name or token that would not go into a settings file: logged out), and a
 * as the file's text (its length, or -1). */
void pp_chv_parse(const char *text, struct pp_chv_account *a);
int pp_chv_format(const struct pp_chv_account *a, char *out, size_t cap);
/* The file; 1 when somebody is logged in. */
int pp_chv_read(struct pp_chv_account *a);
int pp_chv_write(const struct pp_chv_account *a);
/* The file and what PPSSPP was given go. Unlocks not yet sent stay for this account's next login. */
void pp_chv_logout(void);

/* Starts "pp-raproxy login" with the name and password on its standard input. 0, or -1. */
int pp_chv_login(const char *user, const char *password);
/* 1 when it has ended (result: ok, wrong, noconn, clock, busy, down, failed), 0 while it runs. */
int pp_chv_login_done(char *result, size_t cap);
/* The screen closed over a login under way: it ends, and its account goes. */
void pp_chv_login_cancel(void);

/* ---- a game ---- */

/* Whether sys's games get RetroAchievements at all: not Ports or PICO-8. NULL (RetroArch's own menu): yes. */
int pp_chv_system(const struct pp_system *sys);
/* Hardcore mode is on for sys's games: they always start fresh. Reads the file. */
int pp_chv_hardcore(const struct pp_system *sys);
/* Before a game: the file read, a waiting unlock's sending stopped, and the socket opened when the game needs it (sa:
 * standalone PPSSPP, whose settings are brought up to date too). */
void pp_chv_game_prepare(const struct pp_system *sys, int sa);
/* The prepared game is in Hardcore mode: no saved state, PPSSPP's auto load included (main.c game_environment). */
int pp_chv_game_hardcore(void);
/* RetroArch's settings for the prepared game into out: the length, 0 for none (nobody logged in: RetroArch's own stand),
 * -1 when they do not fit. */
int pp_chv_game_cfg(char *out, size_t cap);
/* Right after the game's start: pp-raproxy, when the game needs it. After its end: pp-raproxy told to end. */
void pp_chv_game_started(void);
void pp_chv_game_ended(void);
/* Pure (unit tests): the settings for a, with pp-raproxy on port (0: none). */
int pp_chv_cfg(const struct pp_chv_account *a, int port, char *out, size_t cap);
/* Pure (unit tests): PPSSPP's settings file text with [Achievements] set for a (NULL: off, with no name) and port, the
 * rest as it was. malloc'd; NULL when text has them already. */
char *pp_chv_ini(const char *text, const struct pp_chv_account *a, int port);
/* Pure (unit tests): the login in PPSSPP's settings file text is the menu's (pp_chv_ini's address), not one made inside
 * PPSSPP. */
int pp_chv_ini_ours(const char *text);

/* ---- the unlocks waiting ---- */

#define PP_CHV_POLL_MS 500
#define PP_CHV_RETRY_MS 600000

/* On every pass of the main loop, once the card and the settings are in (cheap): pp-raproxy's end taken,
 * and "pp-raproxy flush" run when unlocks wait and Wi-Fi is connected: at the start, after a game, when Wi-Fi comes
 * back, and PP_CHV_RETRY_MS after a try that left some. */
void pp_chv_background(uint64_t now, int connected);
/* ms until pp_chv_background wants to run again, or -1. */
int pp_chv_timeout(uint64_t now);
/* The menu's exit: whatever runs ends. */
void pp_chv_end(void);

#endif
