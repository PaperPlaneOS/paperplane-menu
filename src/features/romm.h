/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the RomM downloader, pp-romm (src/romm/pp_romm.c), as the menu runs it.
 *
 * As the scraper (scraper.h): nothing runs before the RomM screen (romm_screen.h) asks for it, and never at boot. A run
 * lives in its own process group, stopped for each game, each sleep, a change of the games card and a low battery, and
 * goes on after. What is queued is a file a download in GAMES PaperPlane/romm/queue, written here and removed by pp-romm:
 * the queue outlives a power-off, a file taken out of it cancels that download. The pairing code goes to pp-romm on its
 * standard input; the menu reads only the account file's url= line. */
#ifndef PP_ROMM_H
#define PP_ROMM_H

#include <stddef.h>
#include <stdint.h>

#include "systems.h"

#define PP_ROMM_POLL_MS 500
#define PP_ROMM_BACK_MS 2000

/* The image has pp-romm, and Wi-Fi. */
int pp_romm_available(void);

/* ---- the server: GAMES PaperPlane/accounts/romm.txt (pp-romm writes it) ---- */

/* The server's address without its scheme into out: 1, or 0 when not signed in. */
int pp_romm_server(char *out, size_t cap);
void pp_romm_sign_out(void);
/* Starts "pp-romm signin" with the address and the pairing code on its standard input. 0, or -1. */
int pp_romm_sign_in(const char *address, const char *code);
/* A sign-in's end: 1 with its result (pp_romm.c), 0 while it runs, -1 when none runs. */
int pp_romm_sign_in_done(char *result, size_t cap);

/* Box art with the games (GAMES PaperPlane/romm/settings.txt), on at first. */
int pp_romm_boxart(void);
void pp_romm_set_boxart(int on);

/* ---- lists ---- */

enum pp_romm_kind { ROMM_SYSTEMS, ROMM_GAMES, ROMM_BIOS };
enum pp_romm_have { ROMM_NEW, ROMM_HERE, ROMM_CANNOT, ROMM_QUEUED, ROMM_OTHER }; /* OTHER: another file of its name */

struct pp_romm_row {
	long long id, size; /* size: bytes (-1: not known); a system's number of games */
	int have;           /* enum pp_romm_have */
	const struct pp_system *sys;
	const char *file, *check, *title;
	char *line; /* what the three point into */
};
struct pp_romm_list {
	enum pp_romm_kind kind;
	struct pp_romm_row *row;
	int n, cap, total;
	char result[16]; /* loading, ok, or an error */
	long at;         /* how much of the file has been read */
};
/* Asks the server for a list (of: the system's row, for its games). What l had is freed. 0, or -1. */
int pp_romm_list_start(struct pp_romm_list *l, enum pp_romm_kind kind, const struct pp_romm_row *of);
/* The rows that have come since. 1 when anything changed. */
int pp_romm_list_poll(struct pp_romm_list *l);
/* Ends the asking and frees the rows. */
void pp_romm_list_end(struct pp_romm_list *l);
/* Pure (unit tests): a line of list.tsv (kept: freed with the row) as a row. 0, or -1 (then freed). */
int pp_romm_row_parse(char *line, struct pp_romm_row *r);

/* ---- the queue ---- */

/* Queues r, or takes it out, by its have, which it changes. 0, or -1 (the card refused). */
int pp_romm_queue_toggle(enum pp_romm_kind kind, struct pp_romm_row *r);
/* A queued row that is no longer in the queue: on the card, or not. 1 when r changed. */
int pp_romm_row_follow(enum pp_romm_kind kind, struct pp_romm_row *r);
int pp_romm_queue_count(void);

/* ---- a run ---- */

enum pp_romm_run { ROMM_RUN_NONE, ROMM_RUN_RUNNING, ROMM_RUN_WAITING, ROMM_RUN_DONE, ROMM_RUN_STOPPED, ROMM_RUN_FAILED };

struct pp_romm_state {
	int run;         /* enum pp_romm_run */
	char reason[16]; /* why it waits or failed: pp_romm.c g_words, or "battery" */
	char system[16], name[256];
	int done, total, failed, gen; /* gen goes up with each game on the card */
	long long size, bytes;        /* of the download under way */
	char changed[200];            /* the keys of the systems with new games, comma-separated */
};
/* Pure (unit tests): the state file's text. */
void pp_romm_parse_state(const char *text, struct pp_romm_state *out);
void pp_romm_read_state(struct pp_romm_state *out);
int pp_romm_active(void);
/* Starts a run unless one goes on. 0, or -1. */
int pp_romm_start(void);
/* The queue dropped, a run ended. */
void pp_romm_stop(void);
/* A run ends keeping the queue (the menu's exit); and gone when this returns (the games card is about to change). */
void pp_romm_end(void);
void pp_romm_end_now(void);

/* The holds, as pp_scr_hold (the same bits, scraper.h). */
void pp_romm_hold(int why);
void pp_romm_release(int why);
void pp_romm_battery(int valid, int percent, int plugged);
/* A run that is not held keeps the device from sleeping on its own. */
int pp_romm_awake(void);
/* Reaps what has ended: 1 when a run has. */
int pp_romm_reap(void);
/* The run's count ("3/12") while one goes on: 1. */
int pp_romm_status(unsigned long long now, char *count, size_t cap);

#endif
