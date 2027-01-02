/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: PaperPlane's Bluetooth for game controllers and audio devices (headphones, speakers), as the menu
 * sees it.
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
#include <sys/types.h>
#include <stdint.h>

#define PP_BT_NAME_MAX 96 /* bytes kept of a name: more than any row shows */
#define PP_BT_DEVS 32     /* ppbt lists 32 at most */

enum pp_bt_state { BT_OFF, BT_STARTING, BT_ON, BT_STOPPING, BT_STUCK };
enum pp_bt_scan { BT_SCAN_IDLE, BT_SCAN_RUNNING, BT_SCAN_DONE, BT_SCAN_FAILED };
enum pp_bt_op { BT_OP_NONE, BT_OP_PAIR, BT_OP_CONNECT, BT_OP_DISCONNECT, BT_OP_FORGET };
enum pp_bt_op_state { BT_OPS_IDLE, BT_OPS_RUNNING, BT_OPS_OK, BT_OPS_FAILED };
/* A controller by what it says it is (ppbt: Class of Device, BlueZ's icon, LE appearance), an audio device
 * (headphones, a speaker: Class of Device major 0x04 or an "audio-*" icon), clearly something else (a computer, a
 * phone, video, a keyboard or a pointing device: hidden by the screen unless paired), or anything else / nothing said
 * (most LE advertisers). */
enum pp_bt_kind { BT_KIND_UNKNOWN, BT_KIND_PAD, BT_KIND_OTHER, BT_KIND_AUDIO };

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
	int input; /* paired devices connected with their input there (ppbt's input=; what "connected" means for a pad) */
	int audio; /* paired devices connected with their audio stream there (ppbt's audio=; "connected" for audio) */
	int audio_card; /* the loopback sound card the audio devices play through (audio_card=), -1 when none */
	/* The first controller with its input there, else the first device with its stream: the Settings row's value. */
	struct pp_bt_name connected_name;
};

struct pp_bt_dev {
	char id[16]; /* d<N>: the word ppbt's commands take */
	int kind;    /* enum pp_bt_kind */
	int paired, connected;
	int input; /* ppbt's input=1: the controller's input device is there (sysfs); "Connected" for a pad */
	int audio; /* ppbt's audio=1: the audio device's stream is there (BlueZ's A2DP transport); "Connected" for audio */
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
 * (kind=pad) first, then audio devices (kind=audio), then the other paired devices, then the rest, each in ppbt's order
 * (paired first, then by signal). Returns the count kept. */
int pp_bt_screen_list(struct pp_bt_dev *devs, int n);
/* A device the screen tags "Connected": a paired audio device with its stream there (audio=1), any other paired
 * device with its input there (input=1). */
int pp_bt_dev_connected(const struct pp_bt_dev *d);
/* The loopback card's number while a Bluetooth audio device is the sound output (Bluetooth on, an audio device with its
 * stream, the card there), else -1. */
int pp_bt_sound_card(const struct pp_bt_summary *s);
/* Hex (either case) to bytes, at most PP_BT_NAME_MAX of them (the rest cut). -1 for anything not hex. */
int pp_bt_name_from_hex(const char *hex, size_t len, struct pp_bt_name *out);
/* A name as text to draw: its bytes, a NUL as '?' (the font shows other bad bytes as '?'). Returns its length. */
size_t pp_bt_name_text(const struct pp_bt_name *n, char *out, size_t cap);
/* The Settings row's value in the language in force: "Off", "Turning on...", "On", the connected device's name
 * (connected_name; "<name> +1" with two connected, "+N" with more, counting controllers with their input and audio
 * devices with their stream; the name cut so that it fits name_len - 1 bytes), "Restart needed" (stuck off until a
 * restart). len: out's size. */
void pp_bt_row_value(const struct pp_bt_summary *s, char *out, size_t len, size_t name_len);
/* The status bar's icon (ui.c draw_bt_icon): none while off; the icon while on, also while turning on (the switch
 * took, as the row's "Turning on..."); green while a device is connected (a controller's input or an audio device's
 * stream there, as the row's name).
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
/* How many times the row's copy has been read (pp_bt_row_poll): a caller that acts on the copy (main.c's sound output)
 * looks again when this moved. */
unsigned pp_bt_row_reads(void);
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
/* The summary's changes without a timer, once Bluetooth is used this boot (as above; nothing before): an inotify watch
 * on ppbt's run folder for the summary's and the devices file's renames. pp_bt_summary_fd: the watch's fd for the main loop's poll, or -1
 * (none yet: made at the row's next read). pp_bt_summary_read: on the fd's POLLIN, its events taken; when either file
 * changed, the row's copy read again (pp_bt_row_poll). Returns 1 when the summary changed (*redraw 1 when the row's
 * value or the icon did). */
int pp_bt_summary_fd(void);
int pp_bt_summary_read(uint64_t now, int *redraw);
#ifdef __linux__
#define PP_BT_SUMMARY_STAT 0
#else
#define PP_BT_SUMMARY_STAT 1 /* no inotify: pp_bt_summary_read at each pass of the main loop compares the file instead */
#endif

/* ---- audio devices' toasts ---- */
/* "<name> connected" and "<name> disconnected" for audio devices, by their stream (audio=1 in the devices file; a
 * controller's toasts come from its input node instead, main.c pp_input_pad_changed). A stream that goes is held for
 * PP_BT_AUDIO_HOLD_MS first: back within it (a short drop), neither toast; Bluetooth off or turning off (a sleep's
 * suspend, a person's off) drops every hold and what was known without a toast, so the reconnect after a wake shows
 * one "connected" and nothing else. State per device by ppbt's id; names come from the devices file. */
#define PP_BT_AUDIO_HOLD_MS 3000
#define PP_BT_AUDIO_MAX 8
struct pp_bt_audio_state {
	int n;
	struct {
		char id[16];
		struct pp_bt_name name;
		uint64_t gone_at; /* 0: its stream is there; else when it went (a disconnect held) */
	} dev[PP_BT_AUDIO_MAX];
};
struct pp_bt_audio_toast {
	struct pp_bt_name name;
	int connected;
};
/* After a read of the summary s and the devices d (n of them): the toasts to show now (new streams: "connected"),
 * at most max into out; the streams gone start their hold. Returns the count. */
int pp_bt_audio_track(struct pp_bt_audio_state *st, const struct pp_bt_summary *s, const struct pp_bt_dev *d, int n,
                      uint64_t now, struct pp_bt_audio_toast *out, int max);
/* The holds that have run out by now: "disconnected", and forgotten. Returns the count put in out. */
int pp_bt_audio_due(struct pp_bt_audio_state *st, uint64_t now, struct pp_bt_audio_toast *out, int max);
/* ms until the next hold runs out, -1 when none. */
int pp_bt_audio_wait(const struct pp_bt_audio_state *st, uint64_t now);

/* ---- the sleep hook ---- */
/* Before the write of mem, while Bluetooth is on, starting or stopping: "ppbt suspend", which turns Bluetooth fully
 * off and returns once it is (at most its 5 s budget, then a 0.5 s try for each step left). _start starts it beside
 * ppwifi's suspend (WIFI_PID, 0 for none: ppbt releases the Wi-Fi host after it); _wait waits for it until it ends, at
 * most PP_BT_SUSPEND_WAIT_MS from its start; logged (bt_hook suspend rc= waited_ms=, gave_up=1 at the limit).
 * Why: a kernel suspend with a controller connected can spend over a minute in hid-nintendo's LED waits.
 * Both return 1 when it ran (the caller flushes the log again after _wait), 0 when Bluetooth was off. */
#define PP_BT_SUSPEND_WAIT_MS 6000
int pp_bt_suspend_start(pid_t wifi_pid);
int pp_bt_suspend_wait(void);
/* After every sleep pp_bt_suspend_start ran before (also a refused one): "ppbt resume", not waited for: Bluetooth on
 * again in the background when the suspend turned it off. */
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
/* The same for the controllers there now: the lowest jsN is the first controller, whatever its number (one that is left when
 * js1 went is player 1), the numbers without a controller come after, for those that connect in the game; last the ones that are
 * a controller's motion sensors (a DualSense's: bt.c is_motion). */
void pp_bt_port_map(const char *builtin, char *out, size_t len);
/* The lowest /dev/input/jsN whose device is not the built-in gamepad (sysfs class/input/jsN/device/name), or -1: a
 * controller connected at a launch (the menu's log line; a test boot's RetroArch debug lines). */
int pp_bt_pad_js(const char *builtin);

/* ---- Bluetooth left on at the last power-off ---- */
/* ppbt keeps the person's last choice on GAMES (PaperPlane/bluetooth/enabled, 1 or 0; written by its on and off).
 * After the menu's start (the systems shown, main.c), once a boot: when that says 1, "ppbt boot" starts Bluetooth
 * in the background (nice 10, as ppbt runs every on). Reads one small file on GAMES; starts nothing when it is not 1. */
void pp_bt_boot(void);

/* ---- the paired controllers called ---- */
/* A controller switched on before Bluetooth was up (about 6 s after a start) has called in vain and waits: for a minute after
 * a start, or a wake that brings Bluetooth back, the menu calls the paired ones that are not connected ("ppbt connect"), one
 * after the other, each at most PP_BT_CALLS times, with PP_BT_CALL_GAP_MS free before the first call and after each: a call to
 * one that is off takes about 11 s, and a controller's own call (its Home), or headphones', may be refused meanwhile. Not while the Bluetooth screen is open or
 * ppbt does something else. */
#define PP_BT_CALL_MS 60000
#define PP_BT_CALLS 1
#define PP_BT_CALL_GAP_MS 6000
void pp_bt_call_start(uint64_t now);
void pp_bt_call_tick(uint64_t now, int screen_open);
/* ms until the next look, -1 when there is none. */
int pp_bt_call_wait(uint64_t now);

#endif
