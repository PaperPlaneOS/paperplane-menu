/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: everything slow, off the input path. */
#ifndef PP_WORKER_H
#define PP_WORKER_H

#include <stdatomic.h>
#include "folders.h"
#include "gamescard.h"
#include "listing.h"
#include "media_index.h"
#include "resume.h"
#include "settings.h"
#include "systems.h"

enum pp_dir_state { DIR_NEW, DIR_QUEUED, DIR_READY, DIR_FAILED };

/* One folder. The worker writes list and then state. The UI thread reads list only after
 * it sees DIR_READY, and it alone uses sel and top. */
struct pp_dir {
	char *path;              /* a system's list: the first of its folders */
	char **more;             /* ... and the others (folders.h) */
	int n_more, whole;       /* whole: a system's list, not a folder in it */
	const struct pp_system *sys;
	atomic_int state;
	atomic_uint progress;
	struct pp_listing list;
	/* After DIR_READY, and only if list.media_dirs: the worker writes media, then sets
	 * media_ready. The UI reads media only after it sees media_ready. */
	atomic_int media_ready;
	struct pp_media_index media;
	/* The Art Book Next carousel's count: the games the list shows here and in the
	 * folders under it, folders not counted. GAMES_UNKNOWN until known: set with DIR_READY when the
	 * folder holds no folder (from the list, no read), else by the worker once the UI asks for it
	 * (pp_worker_count_games); GAMES_FAILED when it could not be read. games_asked: UI thread. */
	atomic_int games;
	int games_asked;
	int wanted; /* under the worker's lock: asked for by the UI (pp_worker_request), read even while the art waits */
	int sel, top;
	unsigned keep_src;
	char *keep; /* UI thread: the file sel was on in the listing this one replaces, until it is found (ui.c keep_sel) */
	struct pp_dir *next_known; /* UI thread: every folder seen so far */
};
#define GAMES_UNKNOWN (-1)
#define GAMES_FAILED (-2)

enum pp_card_state { CARD_UNKNOWN, CARD_MOUNT_FAILED, CARD_READY };

struct pp_startup {
	atomic_int card;             /* enum pp_card_state */
	atomic_int games_ready;      /* Roms, Saves, States, Screenshots and Bios are the games card's, or stay GAMES's
	                                (gamescard.h): before it nothing opens or starts a game. Set with settings_ready
	                                when there is no games card; 0 again while the card changes (main.c gc_*) */
	enum pp_gc_notice card_notice; /* what to say about the second slot, and whether the network services are held for
	                                  it; before games_ready */
	int card_held;
	atomic_int systems_ready;    /* then the two below may be read */
	struct pp_dir *systems[PP_MAX_SYSTEMS];
	int n_systems;
	struct pp_roms roms;         /* what they were made from */
	atomic_int rename_due;       /* names_rename.h: asked for once the lists are read */
	atomic_int settings_ready;   /* then settings and theme_saved may be read */
	struct pp_settings settings;
	int theme_saved;             /* the file had a theme line (settings.h PP_READ_THEME); 0: the theme picker shows */
	int language_saved;          /* the file had a language line (PP_READ_LANGUAGE); with neither, the language list
	                                shows first (ui.c) */
	int dev;                     /* pp_dev=1, set by main before the worker starts */
	/* The media helper's path, found by the worker (GAMES/PaperPlane/dev/pp-media first with
	 * pp_dev=1), so that the UI thread never touches the card for it. */
	atomic_int media_helper_ready;
	char media_helper[600];
	/* GAMES/PaperPlane/retroarch.cfg exists (settings saved from RetroArch's own menu). Set by
	 * the worker before settings_ready; then by the UI thread from RetroArch's log after a run,
	 * and to 0 by a reset. Read at launch, so that the launch never touches the card for it. */
	atomic_int ra_saved;
	/* The worker has queued the systems found at the start for reading: from then on only the
	 * UI thread touches systems and n_systems (Files changes them, ui.h pp_ui_folders_changed). */
	atomic_int systems_queued;
	/* The worker's sound set-up (hardware_setup and the volume) is done: from then on the button sounds may keep their
	 * device open (uisound.h pp_uisound_front). */
	atomic_int audio_ready;
	/* Resume into game (resume.h): with "Resume game" on and a valid marker (removed by then), the
	 * worker sets these before settings_ready, sets up the sound and the governors, and waits for
	 * pp_worker_resume_over before it reads the systems. The UI thread then launches that game first. */
	int resume;                         /* 1: launch resume_game now */
	struct pp_resume resume_game;
	const struct pp_system *resume_sys;
	int resume_state_kept;              /* a newer in-game save: the game starts fresh (has_state 0) and its state's
	                                       file stays */
};
extern struct pp_startup pp_startup;

/* wake_fd gets a byte whenever the UI should look again. */
void pp_worker_start(int wake_fd);
/* A byte on that fd, from any thread: the Files screen's thread when an operation ends. */
void pp_worker_wake_ui(void);
struct pp_dir *pp_dir_new(const char *path, const struct pp_system *sys);
/* A system's list: all of its folders in roms, or its own when it has none there. */
struct pp_dir *pp_dir_new_system(const struct pp_roms *roms, const struct pp_system *sys);
void pp_dir_free(struct pp_dir *d);
/* The folder an item is in, for its path and its pictures'. */
const char *pp_dir_of(const struct pp_dir *d, size_t item);
/* Front of the queue: the user is waiting for it. */
void pp_worker_request(struct pp_dir *d);
/* The UI thread: count d's games (d->games), after every folder read and only while no game runs; a
 * folder read asked for meanwhile goes first and the count starts again after it. d is DIR_READY. */
void pp_worker_count_games(struct pp_dir *d);
/* Art Book Next at boot: the worker holds its reading of the systems' lists (and so the game counts and the
 * read-ahead after them) until the carousel's first screen has its visible pictures in, so that they have the
 * card to themselves; a list the UI asks for is read at once. Set by the worker when the settings say Art Book
 * Next; ended by the UI (any thread) with this, or after ART_HOLD_MS from the systems' discovery. Never with Hangar. */
void pp_worker_art_in(void);
/* The resumed game has ended (any thread, any number of times: the first counts): the worker goes on with its
 * start, reading the systems (scan 1) or not (scan 0: the menu powers off now), and removes the state it was
 * launched with (remove_state 1; 0 when a new one has been saved in its place). */
void pp_worker_resume_over(int scan, int remove_state);
/* The resume boot's screen picture (resume.h PP_RESUME_SCREEN), read on a thread of its own from the moment GAMES is
 * mounted and the marker is there (nice 19, idle I/O class), never waited for; dropped unless the marker is valid and
 * keeps a state (resume_check), so it is only ever drawn with its own marker. pp_resume_screen_state: 0 none, 1 still
 * reading, 2 read and valid, 3 read and not valid. pp_resume_screen_get: the picture once 2, else NULL; valid until
 * pp_resume_screen_drop (any thread), which frees it, or has the reading thread free it when it ends. */
int pp_resume_screen_state(void);
const struct pp_resume_screen *pp_resume_screen_get(void);
void pp_resume_screen_drop(void);
/* While a game runs the worker does not read the card. */
void pp_worker_pause(int paused);
void pp_worker_flush_log(void);
/* Blocks until the log and settings are on the card, or timeout. For power-off. */
void pp_worker_finish(int timeout_ms);
void pp_worker_save_settings(const struct pp_settings *s);
/* RetroArch's log after a game: PaperPlane/logs/retroarch-last.txt (and retroarch-crash-<n>.txt), and with Diagnostic
 * logs on the game's own copy (diag_logs.h pp_diag_game_log). */
void pp_worker_copy_ra_log(const char *src, int crashed);
/* After a standalone PPSSPP game, with Diagnostic logs on: its log (PaperPlane/logs/ppsspp.txt) kept as that game's
 * (diag_logs.h pp_diag_game_log). */
void pp_worker_ppsspp_log(void);
/* Both do nothing unless pp_diag_or_test. */
void pp_worker_kernel_file(const char *why);
void pp_worker_port_log(const char *script);
/* Settings > Diagnostic logs changed: the worker applies it (diag_logs.h pp_diag_apply, the record now when on). */
void pp_worker_diag_logs(int on);
/* After a game, with standalone PPSSPP on the image: the hotkeys in step (hotkeys.h pp_hk_sync; from_ppsspp after a
 * standalone game), right_stick as the menu's thread found it. */
void pp_worker_hotkeys(int from_ppsspp, int right_stick);
/* After a game whose saves were not all read at its end: the rest, once no game runs (recent.h pp_recent_fill_notes). */
void pp_worker_note_saves(void);
/* After a game, a port or standalone PPSSPP has ended and the menu is drawn again: GAMES synced to the card (syncfs),
 * after the worker's other steps already asked for. The log line games_sync ms= on a test boot only. */
void pp_worker_sync_games(void);
const char *pp_games_root(void);
/* RetroArch's saved settings on GAMES: PaperPlane/retroarch.cfg, and the folder of its overrides
 * and remaps, PaperPlane/retroarch. */
void pp_ra_saved_cfg_path(char *out, size_t len);
void pp_ra_folder_path(char *out, size_t len);
/* Removes both, on the worker, and waits for it. Returns the number of files and folders
 * removed, -1 if something could not be removed, -2 if the worker did not finish in time. */
int pp_worker_reset_retroarch(int timeout_ms);
/* The games card (gamescard.h), one job at a time: pp_gc_settle, pp_gc_rejoin or pp_gc_park on the worker, after what it
 * was asked to write before; or pp_gc_use (ON, OFF); or the folders' rename (names_rename.h), whose result says GC_C_FILES.
 * Where the folders change the caller has stopped everything of the menu's that writes under them; the worker stops
 * Syncthing. pp_worker_card_done: 1 once when it has ended, with the result (roms:
 * the folders now, when the change is not GC_C_NONE); pp_worker_card_wait: at most ms, 1 when none is
 * under way. A card the kernel made read-only is found after a game's sync: pp_worker_card_notice, once. */
enum pp_card_job { CARD_JOB_NONE, CARD_JOB_SETTLE, CARD_JOB_REJOIN, CARD_JOB_PARK, CARD_JOB_RENAME, CARD_JOB_ON, CARD_JOB_OFF };
struct pp_card_done { enum pp_card_job job; int rc; struct pp_gc_news news; struct pp_roms roms; };
void pp_worker_card(enum pp_card_job job);
int pp_worker_card_done(struct pp_card_done *out);
int pp_worker_card_wait(int ms);
enum pp_gc_notice pp_worker_card_notice(void);
/* Nothing under way or due on the worker (host scripts' waitworker: the writes after a game done). */
int pp_worker_idle(void);

#endif
