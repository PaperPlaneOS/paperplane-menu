/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: PaperPlane's Bluetooth for game controllers, as the menu sees it.
 *
 * PaperPlane owns Bluetooth: its /lib/paperplane/ppbt. The menu
 * reads ppbt's small files under /run/ppbt and starts ppbt's commands, which return at once and work detached; it
 * never waits for one, except "ppbt suspend" before a sleep (bounded, PP_BT_SUSPEND_WAIT_MS). On an image without
 * Bluetooth (/etc/ppbt/device.conf missing) none of this does anything. Never on the first-frame path.
 * Only PLATFORM=h700 links this file (Makefile; PP_BLUETOOTH, kernel_h700_mainline.h), and the unit tests its parsers.
 *
 * No address is ever in ppbt's files; names come in hex (name_hex). The menu logs ids and kinds, never a name. */
#ifndef PP_BT_H
#define PP_BT_H

#include <stddef.h>
#include <stdint.h>

#define PP_BT_NAME_MAX 96 /* bytes kept of a name: more than any row shows */
#define PP_BT_DEVS 32     /* ppbt lists 32 at most */

enum pp_bt_state { BT_OFF, BT_STARTING, BT_ON, BT_STOPPING, BT_STUCK };
enum pp_bt_scan { BT_SCAN_IDLE, BT_SCAN_RUNNING, BT_SCAN_DONE, BT_SCAN_FAILED };
enum pp_bt_op { BT_OP_NONE, BT_OP_PAIR, BT_OP_CONNECT, BT_OP_DISCONNECT, BT_OP_FORGET };
enum pp_bt_op_state { BT_OPS_IDLE, BT_OPS_RUNNING, BT_OPS_OK, BT_OPS_FAILED };
/* A controller by what it says it is (ppbt: Class of Device, BlueZ's icon, LE appearance), clearly something else
 * (a computer, a phone, audio or video, a keyboard or a pointing device: hidden by the screen unless paired), or
 * anything else / nothing said (most LE advertisers). */
enum pp_bt_kind { BT_KIND_UNKNOWN, BT_KIND_PAD, BT_KIND_OTHER };

struct pp_bt_name {
	uint8_t b[PP_BT_NAME_MAX];
	int len;
};

/* run/ppbt/summary. valid 0: no file (Bluetooth not used this boot), which reads as off. */
struct pp_bt_summary {
	int valid;
	char gen[24];
	int bt;       /* enum pp_bt_state */
	int scan;     /* enum pp_bt_scan */
	int found;
	int op;       /* enum pp_bt_op: the last operation */
	char op_id[16];
	int op_state; /* enum pp_bt_op_state */
	char op_reason[24];
	int paired, connected;
	int input; /* paired devices connected with their input there (ppbt's input=; what "connected" means here) */
	struct pp_bt_name connected_name; /* the first controller with its input there: the Settings row's value */
};

struct pp_bt_dev {
	char id[16]; /* d<N>: the word ppbt's commands take */
	int kind;    /* enum pp_bt_kind */
	int paired, connected;
	int input; /* ppbt's input=1: the controller's input device is there (sysfs); "Connected" on the screen */
	int le;
	struct pp_bt_name name;
};

/* ---- pure ---- */
int pp_bt_parse_summary(const char *text, size_t len, struct pp_bt_summary *out);
/* The devices file: one device a line, in ppbt's order (paired first). Lines without a good id are left out.
 * Returns the count. */
int pp_bt_parse_devices(const char *text, size_t len, struct pp_bt_dev *out, int max);
/* The screen's list: hidden only what clearly says it is something else (kind=other) and
 * what has no name, never by a name; a paired device always stays, so that it can be forgotten. Order: controllers
 * (kind=pad) first, then the other paired devices, then the rest, each in ppbt's order (paired first, then by
 * signal). Returns the count kept. */
int pp_bt_screen_list(struct pp_bt_dev *devs, int n);
/* Hex (either case) to bytes, at most PP_BT_NAME_MAX of them (the rest cut). -1 for anything not hex. */
int pp_bt_name_from_hex(const char *hex, size_t len, struct pp_bt_name *out);
/* A name as text to draw: its bytes, a NUL as '?' (the font shows other bad bytes as '?'). Returns its length. */
size_t pp_bt_name_text(const struct pp_bt_name *n, char *out, size_t cap);
/* The Settings row's value in the language in force: "Off", "Turning on...", "On", the connected controller's name
 * ("<name> +1" with two connected, "+N" with more; the name cut so that it fits name_len - 1 bytes), "Restart needed"
 * (stuck off until a restart). len: out's size. */
void pp_bt_row_value(const struct pp_bt_summary *s, char *out, size_t len, size_t name_len);
/* The status bar's icon (ui.c draw_bt_icon): none while off; the icon while on, also while turning on (the switch
 * took, as the row's "Turning on..."); green while a controller is connected (its input there, as the row's name).
 * None while turning off (the row says "Off" then) and when stuck off until a restart ("Restart needed"). */
enum pp_bt_icon { BT_ICON_NONE, BT_ICON_ON, BT_ICON_CONNECTED };
enum pp_bt_icon pp_bt_icon_for(const struct pp_bt_summary *s);

/* ---- files and commands ---- */
/* /etc/ppbt/device.conf exists. Looked at once, then remembered. */
int pp_bt_available(void);
/* Reads run/ppbt/summary. Returns 1 if it changed since the last read into *s. */
int pp_bt_read_summary(struct pp_bt_summary *s);
/* Reads run/ppbt/devices. Returns the count. */
int pp_bt_read_devices(struct pp_bt_dev *out, int max);
/* Starts "ppbt WORD [ARG]" with posix_spawn and does not wait. Returns 0 if it started. */
int pp_bt_command(const char *word, const char *arg);
/* Reaps finished commands. Cheap. */
void pp_bt_reap(void);

/* The Settings row's copy, read again at most every PP_BT_ROW_POLL_MS while the row shows (pp_bt_row_poll; ui.c
 * asks): returns 1 when what the row shows changed. pp_bt_row_summary: the copy. */
#define PP_BT_ROW_POLL_MS 500
int pp_bt_row_poll(uint64_t now, int force);
void pp_bt_row_summary(struct pp_bt_summary *out);
/* The same copy for the status bar's icon on every screen, without a timer of its own: read again at the same
 * PP_BT_ROW_POLL_MS only for PP_BT_WATCH_MS after something that changes it (a ppbt command the menu started, the
 * Bluetooth screen closed, a controller's node made or removed: main.c), and on while ppbt says it is turning on or
 * off or a link waits for its input, at most PP_BT_WATCH_MAX_MS after that. Nothing before Bluetooth is used this
 * boot (no command started, no summary seen): a controller's node then reads nothing. pp_bt_row_watching: the main
 * loop reads (pp_bt_row_poll) while it says 1. pp_bt_row_poll's 1 also means the icon changed. */
#define PP_BT_WATCH_MS 5000
#define PP_BT_WATCH_MAX_MS 20000
void pp_bt_row_watch(uint64_t now);
int pp_bt_row_watching(uint64_t now);

/* ---- the sleep hook ---- */
/* Before the write of mem, while Bluetooth is on, starting or stopping: "ppbt suspend", which turns Bluetooth fully
 * off and returns once it is (about 1 s; at most its 5 s budget, then a 0.5 s try for each step left). Waited for
 * until it ends, at most PP_BT_SUSPEND_WAIT_MS; logged (bt_hook suspend rc= waited_ms=, gave_up=1 at the limit).
 * Why: a kernel suspend with a controller connected can spend over a minute in hid-nintendo's LED waits.
 * Returns 1 when it ran (the caller flushes the log again), 0 when Bluetooth was off. */
#define PP_BT_SUSPEND_WAIT_MS 6000
int pp_bt_suspend(void);
/* After every sleep pp_bt_suspend ran before (also a refused one): "ppbt resume", not waited for: Bluetooth on again
 * in the background when the suspend turned it off. */
void pp_bt_resume(void);

/* ---- RetroArch's players ---- */
/* The device's own gamepad and the first Bluetooth controller are both player 1: nothing switches when a controller
 * comes or goes. At a game's launch on a device with Bluetooth the menu puts PP_RA_PORT_MAP=PP_BT_PORT_MAP in
 * RetroArch's environment: each RetroArch user's core port ("Mapped Port"), from user 1 on. RetroArch's linuxraw
 * numbers its pads by /dev/input/jsN (js0 the device's gamepad, js1 the first controller, js2 the second), so user 1
 * and user 2 are both player 1, user 3 (a second controller) player 2.
 * RetroArch reads it through PaperPlane's packages/retroarch/patches/0006-pad-port-map.patch (upstream reads the
 * mapped ports only from remap files; a person's own remap files still win), and 0007-pad-hotkey.patch takes the
 * hotkeys from whichever of player 1's devices holds its hotkey button (Menu on the device, Home on a controller). */
#define PP_BT_PORT_MAP "0,0,1,2"
/* The lowest /dev/input/jsN whose device is not the built-in gamepad (sysfs class/input/jsN/device/name), or -1: a
 * controller connected at a launch (the menu's log line; a test boot's RetroArch debug lines). */
int pp_bt_pad_js(const char *builtin);

/* ---- Bluetooth left on at the last power-off ---- */
/* ppbt keeps the person's last choice on GAMES (PaperPlane/bluetooth/enabled, 1 or 0; written by its on and off).
 * After the menu's start (the systems shown, main.c), once a boot: when that says 1, "ppbt boot" starts Bluetooth
 * in the background (nice 10, as ppbt runs every on). Reads one small file on GAMES; starts nothing when it is not 1. */
void pp_bt_boot(void);

#endif
