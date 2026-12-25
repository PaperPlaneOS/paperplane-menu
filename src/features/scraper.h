/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the scraper, pp-scrape (src/scrape/pp_scrape.c), as the menu runs it.
 *
 * The menu starts a run only from the Scraper screen (scraper_screen.h) and never at boot; nothing here reads the card
 * or starts a process before the first frame. A run lives in its own process group: the menu stops it (SIGSTOP) for
 * each game, each sleep and while the battery is low (under PP_SCR_LOW_PERCENT, not charging; again from
 * PP_SCR_OK_PERCENT or on the charger), and continues it after (SIGCONT). Stop ends it and drops its job (SIGUSR1);
 * the menu's own exit ends it keeping the job (SIGTERM), so the screen offers Resume after a power-off. The run's state
 * comes from its state file (run folder, tmpfs), read every PP_SCR_POLL_MS while the screen is open and every
 * PP_SCR_BACK_MS while a run goes on in the background. The ScreenScraper account's password goes to pp-scrape on its
 * standard input, never in a command line or a log; the menu reads only the account file's user= line. */
#ifndef PP_SCRAPER_H
#define PP_SCRAPER_H

#include <stddef.h>
#include <stdint.h>

#define PP_SCR_POLL_MS 500
#define PP_SCR_BACK_MS 2000
#define PP_SCR_LOW_PERCENT 15
#define PP_SCR_OK_PERCENT 20
#define PP_SCR_AWAKE_WAIT_S 900

/* The image has the scraper: Wi-Fi, the program, and a program built with a developer key (pp-scrape --has-key, run
 * once a boot by pp_scr_check, when Settings first opens). 0 until then. */
int pp_scr_available(void);
void pp_scr_check(void);

/* ---- the choices: GAMES PaperPlane/scraper/settings.txt ---- */

enum pp_scr_tick { SCR_T_BOX, SCR_T_SHOT, SCR_T_LABEL, SCR_T_VIDEO, SCR_T_RATING, SCR_T_SYNOPSIS, SCR_T_COUNT };
enum pp_scr_region { SCR_R_AUTO, SCR_R_US, SCR_R_EU, SCR_R_JP, SCR_R_WOR, SCR_R_COUNT };
#define PP_SCR_SYSTEMS_MAX 400

struct pp_scr_settings {
	int tick[SCR_T_COUNT]; /* default: box art, label, rating and synopsis on; screenshot and video off */
	int overwrite;         /* default off */
	int region;            /* enum pp_scr_region, default Auto */
	int all;               /* every system with games (the default), else those in systems */
	char systems[PP_SCR_SYSTEMS_MAX]; /* comma-separated systems' keys */
};
void pp_scr_settings_default(struct pp_scr_settings *s);
/* Pure (unit tests): the file's text into s (defaults for what it lacks), and s as the file's text. */
void pp_scr_settings_parse(const char *text, struct pp_scr_settings *s);
int pp_scr_settings_format(const struct pp_scr_settings *s, char *out, size_t cap);
void pp_scr_settings_read(struct pp_scr_settings *s);
int pp_scr_settings_write(const struct pp_scr_settings *s);
/* Whether a system (its key) is among the chosen (all: always). */
int pp_scr_system_chosen(const struct pp_scr_settings *s, const char *folder);
void pp_scr_system_set(struct pp_scr_settings *s, const char *folder, int on);

/* ---- the account: GAMES PaperPlane/accounts/screenscraper.txt (pp-scrape writes it) ---- */

/* The signed-in user's name into out: 1, or 0 when nobody is signed in. */
int pp_scr_account_user(char *out, size_t cap);
/* Signs out: the file removed. */
void pp_scr_sign_out(void);
/* Starts "pp-scrape signin" with the name and password on its standard input (both wiped here after). 0, or -1. */
int pp_scr_sign_in(const char *user, const char *password);
/* A sign-in's end: 1 when it has ended (result: ok, wrong, noconn, clock, busy, down, unavailable, update, daily,
 * failed; *today and *max the account's requests when known, else -1), 0 while it runs, -1 when none runs. */
int pp_scr_sign_in_done(char *result, size_t cap, long long *today, long long *max);

/* ---- a run ---- */

enum pp_scr_run { SCR_RUN_NONE, SCR_RUN_PREPARING, SCR_RUN_RUNNING, SCR_RUN_WAITING, SCR_RUN_DONE, SCR_RUN_STOPPED, SCR_RUN_FAILED };

struct pp_scr_state {
	int run;            /* enum pp_scr_run; NONE without a state file */
	char reason[16];    /* why it waits or stopped: wifi, noconn, clock, busy, down, daily, unavailable, update, login,
	                       full, noaccount, nokey; "battery" while the menu holds it for the battery */
	char system[16];    /* the key of the system under way */
	int done, total, found, notfound, failed, skipped;
	long long today, max; /* the account's requests today and its daily limit, -1 when not known */
	int gen;            /* goes up with every picture or clip written */
	char changed[200];  /* the keys of the systems with new pictures or clips, comma-separated */
};
/* Pure (unit tests): the state file's text. */
void pp_scr_parse_state(const char *text, struct pp_scr_state *out);
/* The state file now, with the menu's own battery hold in reason while it holds the run. */
void pp_scr_read_state(struct pp_scr_state *out);
/* A run of the menu's is under way (its process not ended). */
int pp_scr_active(void);
/* A job left from a run cut off (a power-off, a failure, the menu's exit): the screen's Start says Resume. */
int pp_scr_job_left(void);
/* Starts a run in the language in force (its code: en, es, pt, zh) with the saved choices. 0, or -1. */
int pp_scr_start(const char *lang);
/* Stop: the run ends and its job goes. */
void pp_scr_stop(void);
/* The menu's exit: the run ends keeping its job. */
void pp_scr_end(void);
/* The games card is about to change (gamescard.h): the same, and gone when this returns. Its job is that card's: Resume
 * is offered only while that card is in use, and a start with another drops it. */
void pp_scr_end_now(void);

/* The holds (each its own bit): the run stopped while any is on, continued when none is. */
enum { PP_SCR_HOLD_GAME = 1, PP_SCR_HOLD_SLEEP = 2, PP_SCR_HOLD_BATTERY = 4, PP_SCR_HOLD_CARD = 8 };
void pp_scr_hold(int why);
void pp_scr_release(int why);
/* The battery as the status bar reads it: holds or releases PP_SCR_HOLD_BATTERY. */
void pp_scr_battery(int valid, int percent, int plugged);

/* A run keeps the device from sleeping on its own (idle.h held), so Wi-Fi stays up: not while it is held, waits for
 * the daily limit, or has waited PP_SCR_AWAKE_WAIT_S in a row for anything else. now is the idle clock's; each change
 * is logged. pp_scr_keeps_awake is the pure part (unit tests); *why says why not. */
int pp_scr_awake(uint64_t now);
int pp_scr_keeps_awake(const struct pp_scr_state *s, uint64_t waited_ms, const char **why);

/* Reaps the run and a sign-in when they end. 1 when a run has just ended (its state file says how). Cheap; on any pass
 * of the main loop. */
int pp_scr_reap(void);

/* The background: the run's count ("14/150") while one goes on and its screen is not open. 1 when the status area
 * shows the scraper; the state is read at most every PP_SCR_BACK_MS. */
int pp_scr_status(unsigned long long now, char *count, size_t cap);

#endif
