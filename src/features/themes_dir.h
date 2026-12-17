/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: community themes. A theme's source folder is GAMES/PaperPlane/themes/<id>/ (the converter's input:
 * theme.txt, its fonts and pictures), its id the folder's name (settings.h pp_theme_id_ok; a folder with another name,
 * or with a built-in theme's id, is skipped). Its build is GAMES/PaperPlane/Cache/Themes/<id>/: a <W>x<H>.pack for this
 * screen, the converter's stamp (one line a file it read: "<size> <mtime> <path in the source folder>", or "- - <path>" for a
 * file the source names that was not there, after a first line naming the converter: pp_tdir_stamp_head) and copies
 * of theme.txt and its licence. The menu reads only the pack, with themepack.c's checks; nothing in a theme folder runs.
 *
 * Listing (pp_tdir_list): when Settings opens, one read of the themes folder and, for each theme, one stat and one read
 * of its theme.txt for theme.name. Never at the start: the saved theme alone is looked at then (pp_tdir_saved, one
 * stat, on the worker thread after the settings are read).
 *
 * Builds (pp_tdir_prepare): one thread, started at the first build, at nice 19 in the idle I/O class, takes the latest
 * request: it compares the build's stamp with the source (a stat a line), and where the build is missing or differs
 * runs ppthemec (PP_THEMEC, else /frontend/paperplane/bin/ppthemec) as a separate process, which inherits the thread's
 * priorities, for this screen's size only, into GAMES/PaperPlane/Cache/Themes/.<id>.new, reading its progress lines
 * from a pipe meanwhile (pp_tdir_progress); a built theme is renamed into place (the old build removed), a refused
 * one leaves no build, and ppthemec writes errors.txt into the source folder saying why. The UI thread never waits for
 * it: pp_tdir_poll takes each job's end, and the thread wakes the UI through the wake function (worker.h
 * pp_worker_wake_ui) at each change and each larger percent. pp_tdir_stop ends a job (a game's launch, the menu's
 * exit): the converter is killed, its folder left for the next build to clear. */
#ifndef PP_THEMES_DIR_H
#define PP_THEMES_DIR_H

#include <stddef.h>

#include "settings.h"

#define PP_TDIR_SOURCES "PaperPlane/themes"       /* under GAMES */
#define PP_TDIR_BUILDS  "PaperPlane/Cache/Themes" /* under GAMES */
#define PP_TDIR_THEMEC  "/frontend/paperplane/bin/ppthemec"
#define PP_TDIR_MAX 64            /* community themes listed; more are left out (the first read, by name) */
#define PP_TDIR_NAME_COLS 24      /* theme.name as Settings shows it: cut to this many columns (draw.h pp_utf8_cols) */
#define PP_TDIR_TEXT_MAX (64 * 1024) /* a theme.txt larger than this is not read (DESIGN 3.2); its name is its id */
#define PP_TDIR_IDLE_MS 5000      /* a chosen theme's source is checked once the menu has had no key this long */

/* ---- pure ---- */

/* theme.name from a theme.txt's text (before any section or in [theme]; the last one wins), control characters
 * dropped, bad UTF-8 as '?', cut to PP_TDIR_NAME_COLS columns, into out (cap bytes, cap > 4 * PP_TDIR_NAME_COLS
 * holds any). Returns its length, 0 when there is none (or it is empty). */
size_t pp_tdir_name_scan(const char *text, size_t len, char *out, size_t cap);

struct pp_tdir_theme {
	char id[PP_THEME_ID_MAX + 1];
	char name[4 * PP_TDIR_NAME_COLS + 1]; /* theme.name, or the id without one */
};
/* By name (ASCII letters' case ignored), then by id. */
void pp_tdir_sort(struct pp_tdir_theme *t, int n);

/* A file's size and modification time (seconds); 0, or -1 when it cannot be read. */
typedef int (*pp_tdir_stat_fn)(const char *path, long long *size, long long *mtime);
/* The line a stamp starts with when this menu's converter wrote it (themev2.h THM_STAMP_HEAD), its "\n" included. */
const char *pp_tdir_stamp_head(void);
/* 1 when the stamp (len bytes) starts with pp_tdir_stamp_head and every line after it names a file of the source
 * folder src whose size and modification time are those written (an absent line: a file still not there); 0 for a
 * stamp from another converter, with no file line, a line not understood, a path leaving the folder, or a file that
 * differs or is gone. */
int pp_tdir_stamp_current(const char *stamp, size_t len, const char *src, pp_tdir_stat_fn st);

/* Why the converter refused a theme, as the Theme row's hint says it: the first line of the errors.txt it wrote,
 * "reason: <word>" (the converter's R_* words: format, contrast, layout, size, read), or that it ended on a signal (a
 * picture it could not decode safely). TDIR_WHY_OTHER: anything else (no line, another word, no start). */
enum pp_tdir_reason { TDIR_WHY_OTHER, TDIR_WHY_FORMAT, TDIR_WHY_CONTRAST, TDIR_WHY_LAYOUT, TDIR_WHY_SIZE, TDIR_WHY_READ,
                      TDIR_WHY_DAMAGED, TDIR_WHY_COUNT };
/* The reason in the first len bytes of an errors.txt (its first line, "reason: <word>"). */
int pp_tdir_reason_of(const char *text, size_t len);
/* The reason as a word, for the log: "other", "format" ... "damaged". */
const char *pp_tdir_reason_word(int reason);

/* ---- listing ---- */

/* Settings opens: the community themes on the card, sorted (pp_tdir_sort). */
void pp_tdir_list(void);
/* At the start (worker thread, before the settings are handed over): the saved theme's theme.txt there or not, for a
 * theme that is not built in. Until the first listing it is the one community theme known. */
void pp_tdir_saved(const char *id);
/* The themes listed (the saved one alone before the first listing, when its source is there): how many, the i-th id. */
int pp_tdir_count(void);
const char *pp_tdir_at(int i);
/* 1 for a community theme known to be on the card. */
int pp_tdir_present(const char *id);
/* Its name (pp_tdir_theme.name; the id until the first listing), its build folder; "" for a theme not known. */
const char *pp_tdir_name(const char *id);
const char *pp_tdir_build_dir(const char *id);

/* ---- builds ---- */

enum pp_tdir_result {
	TDIR_CURRENT, /* the build was there and as its source: nothing made */
	TDIR_BUILT,   /* made and in place */
	TDIR_REFUSED, /* the converter refused it, ended with an error or a signal, or made no pack for this size: no build */
	TDIR_STOPPED, /* ended by pp_tdir_stop or by a later request */
};
struct pp_tdir_done {
	char id[PP_THEME_ID_MAX + 1];
	int result; /* enum pp_tdir_result */
	int exit;   /* the converter's exit status, -signal for a signal, -1000 when it could not start; 0 when not run */
	int reason; /* TDIR_REFUSED: enum pp_tdir_reason */
	int ms;     /* from the job's start to its end */
};
/* The build of a community theme at w x h: checked and, where needed, made. A request for another theme ends the job
 * under way; one for the theme already being worked on changes nothing. wake: called from the thread at each change. */
void pp_tdir_prepare(const char *id, int w, int h, void (*wake)(void));
/* 1 while a request for the theme is waiting or worked on (being checked or built), or its job has ended and that end
 * is not taken yet (pp_tdir_poll). */
int pp_tdir_preparing(const char *id);
/* 1 while the converter runs for the theme. */
int pp_tdir_building(const char *id);
/* While the converter runs for the theme: its progress, percent (0 before it says any); else -1. */
int pp_tdir_progress(const char *id);
/* 1 when the theme's last build this run was refused, until it is prepared again. */
int pp_tdir_refused(const char *id);
/* Why it was (enum pp_tdir_reason); TDIR_WHY_OTHER when it was not. */
int pp_tdir_refused_reason(const char *id);
/* A job's end, oldest first: 1 with *d filled, 0 when none is waiting. UI thread. */
int pp_tdir_poll(struct pp_tdir_done *d);
/* Any job under way ends (the converter killed) and a request waiting is dropped. Never waits. */
void pp_tdir_stop(void);

#endif
