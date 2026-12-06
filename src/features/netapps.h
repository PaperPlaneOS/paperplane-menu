/* PaperPlane menu: PaperPlane's network services, Tailscale (its ppts) and Syncthing (its ppsync): their switches,
 * and their freeze while a game runs. GPL-2.0-only, see LICENSE.
 *
 * PaperPlane owns them (system/lib/paperplane/ppts, ppsync, ppnet and netapps.sh): they run only with their switch
 * and Wi-Fi on, after the clock's sync attempt, never at boot. The menu keeps them still for the whole of a game: before
 * the game starts it writes its pid to PaperPlane's hold file and stops each running service's process group
 * (SIGSTOP); after the game it removes the hold, continues them (SIGCONT) and runs "ppnet release" (a start the game
 * held back, Syncthing's rescan of the game's saves). A few file reads and kill() calls each way, no process unless one
 * runs or waits. Never on the first-frame path. */
#ifndef PP_NETAPPS_H
#define PP_NETAPPS_H

enum pp_netapp { PP_NET_TAILSCALE, PP_NET_SYNCTHING, PP_NET_COUNT };

/* The image has the service: Wi-Fi, PaperPlane's script and the program. Looked at once, then remembered. */
int pp_netapp_available(enum pp_netapp app);
/* Its switch as saved on GAMES (PaperPlane/tailscale/enabled, PaperPlane/sync/enabled): 1 only if it says 1 (off by
 * default). Reads the card: after the first frame. */
int pp_netapp_read(enum pp_netapp app);
/* Starts "ppts on|off" or "ppsync on|off", which saves the switch and starts or stops the service (it runs only while
 * Wi-Fi is on too). Does not wait. Returns 0 if it started. */
int pp_netapp_set(enum pp_netapp app, int on);
/* Syncthing's rescan of every folder now ("ppsync scan", not waited for). Returns 0 if it started. */
int pp_sync_now(void);

/* Before a game (RetroArch, a standalone emulator, a port): the hold, then SIGSTOP to each running service. */
void pp_netapps_hold(void);
/* After it, back in the menu: the hold removed, SIGCONT to each one held, then "ppnet release" when a service runs or
 * waits to start. */
void pp_netapps_release(void);

#endif
