/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: PaperPlane's network services, Tailscale (its ppts) and Syncthing (its ppsync): their switches,
 * and their freeze while a game runs.
 *
 * PaperPlane owns them (system/lib/paperplane/ppts, ppsync, ppnet and netapps.sh): they run only with their switch
 * and Wi-Fi on, after the clock's sync attempt, never at boot. The menu keeps them still for the whole of a game: before
 * the game starts it writes its pid to PaperPlane's hold file and stops each running service's process group
 * (SIGSTOP); after the game it removes the hold, continues them (SIGCONT) and runs "ppnet release" (a start the game
 * held back, Syncthing's rescan of the game's saves). A few file reads and kill() calls each way, no process unless one
 * runs or waits. Never on the first-frame path. The screens (netapps_screen.h) read the services' run files through
 * this file and start their commands here. */
#ifndef PP_NETAPPS_H
#define PP_NETAPPS_H

#include <stddef.h>

enum pp_netapp { PP_NET_TAILSCALE, PP_NET_SYNCTHING, PP_NET_COUNT };

/* The image has the service: Wi-Fi, PaperPlane's script and the program. Looked at once, then remembered. */
int pp_netapp_available(enum pp_netapp app);
/* Its switch as saved on GAMES (PaperPlane/tailscale/enabled, PaperPlane/sync/enabled): 1 only if it says 1 (off by
 * default). Reads the card: after the first frame. */
int pp_netapp_read(enum pp_netapp app);
/* Starts "ppts on|off" or "ppsync on|off", which saves the switch and starts or stops the service (it runs only while
 * Wi-Fi is on too). Does not wait. Returns 0 if it started. */
int pp_netapp_set(enum pp_netapp app, int on);
/* Syncthing's rescan of every folder now ("ppsync scan", not waited for). The pid (pp_netapp_done), or -1. */
long pp_sync_now(void);

/* ---- what the Settings rows and the screens show (netapps_screen.h), from PaperPlane's files only ---- */

/* A service's run state (ppts/ppsync status): off, on (its process runs), pending (a start waits for a game's end),
 * failed (error says why: no_games, unavailable, exited, ...). */
enum pp_net_state { PP_NS_OFF, PP_NS_ON, PP_NS_PENDING, PP_NS_FAILED };

/* Tailscale: run/ppts/state, error, summary (backend=, name=, address=; "ppts refresh" writes it), login_url. The
 * summary and the link only while tailscaled runs. */
struct pp_ts_status {
	int state;           /* enum pp_net_state; PP_NS_ON only while the pid file names tailscaled */
	char error[24];
	char backend[24];    /* Running, NeedsLogin, NeedsMachineAuth, Starting, NoState, Stopped; empty when unknown */
	char name[64];       /* its name on the tailnet */
	char address[48];    /* its tailnet IPv4 address, or empty */
	char login_url[200]; /* the sign-in link while one waits, or empty */
};
void pp_ts_read(struct pp_ts_status *out);

/* Syncthing's screen file (run/ppsync/screen, written by "ppsync screen" and after each "ppsync act"): lines of
 * key=value (pid, me, name, user, default_password, status) and of tab-separated records (folder, offer, device, asking). */
#define PP_SYNC_MAX 32   /* records of each kind kept; more are left out */
#define PP_SYNC_ID 128   /* a folder's or a device's ID; a longer one's record is left out */
#define PP_SYNC_TEXT 96  /* a label, a name or a path below GAMES (cut to fit) */
enum pp_sync_word { PP_SYNC_UNKNOWN, PP_SYNC_NODEVICES, PP_SYNC_NOTCONNECTED, PP_SYNC_SYNCING, PP_SYNC_UPTODATE };
struct pp_sync_folder { char id[PP_SYNC_ID], path[PP_SYNC_TEXT], label[PP_SYNC_TEXT]; int on; };
struct pp_sync_offer { char folder[PP_SYNC_ID], device[PP_SYNC_ID], label[PP_SYNC_TEXT], from[PP_SYNC_TEXT]; };
struct pp_sync_device { char id[PP_SYNC_ID], name[PP_SYNC_TEXT]; int connected; };
struct pp_sync_screen {
	int valid;           /* the file was read and names a Syncthing (pid) */
	long pid;
	char me[PP_SYNC_ID], name[PP_SYNC_TEXT], user[PP_SYNC_TEXT];
	int default_password; /* default_password=1: the web page's password is still the first start's, paperplane */
	int status;          /* enum pp_sync_word */
	int nfolders, noffers, ndevices, nasking;
	struct pp_sync_folder folders[PP_SYNC_MAX];
	struct pp_sync_offer offers[PP_SYNC_MAX];     /* by label */
	struct pp_sync_device devices[PP_SYNC_MAX];
	struct pp_sync_device asking[PP_SYNC_MAX];    /* devices that ask to pair, by name; connected 0 */
};
int pp_sync_parse_screen(const char *text, size_t len, struct pp_sync_screen *out);

/* Syncthing: run/ppsync/state, error and pid, and the screen file when it is the running Syncthing's. */
struct pp_sync_status {
	int state;           /* enum pp_net_state, as pp_ts_status */
	char error[24];
	long pid;            /* the running Syncthing's, or 0 */
	struct pp_sync_screen screen;
};
void pp_sync_read(struct pp_sync_status *out);

/* "ppts WORD" (refresh, login, logout) or "ppsync WORD [ARGS]" (screen, scan, act ...), not waited for: the pid to
 * look for with pp_netapp_done, or -1. Never logs an argument (names and IDs). */
long pp_netapp_command(enum pp_netapp app, const char *word, const char *a1, const char *a2, const char *a3);
/* The command has ended (reaped), or pid is not a command's (<= 0). */
int pp_netapp_done(long pid);
/* Reaps the commands that ended. Cheap; on any pass of the main loop. */
void pp_netapps_reap(void);

/* Before a game (RetroArch, a standalone emulator, a port): the hold, then SIGSTOP to each running service. */
void pp_netapps_hold(void);
/* After it, back in the menu: the hold removed, SIGCONT to each one held, then "ppnet release" when a service runs or
 * waits to start. */
void pp_netapps_release(void);
/* Around a change of the games card (gamescard.h), inside a hold: Syncthing never sees one card's folders turn into
 * another's. pp_netapps_card_stop: it is stopped, and gone when this returns (the worker's thread).
 * pp_netapps_card_follow, after the release: it starts again when it is on and Wi-Fi is there. */
void pp_netapps_card_stop(void);
void pp_netapps_card_follow(void);

#endif
