/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: Settings > Hotkeys, RetroArch's hotkeys as its settings files hold them.
 *
 * Every hotkey is the hotkey button held, then the action's button. The values live in RetroArch's own files, read
 * in RetroArch's order: the root's retroarch.cfg (the image's defaults), the saved settings on GAMES
 * (PaperPlane/retroarch.cfg, which RetroArch's "Save Current Configuration" writes) and retroarch-append.cfg on
 * GAMES, which wins over both. The menu writes only the saved settings, and only the lines of the hotkeys it changes:
 * a change made in RetroArch's menu and saved there shows here, and a change made here is what RetroArch reads at the
 * next launch. A file of the menu's own would not do: RetroArch's save keeps out of the saved file every key another
 * file in its list sets (PaperPlane's RetroArch patch 0001), so its own hotkey changes would be lost.
 *
 * A button is RetroArch's joypad number on the device's gamepad: the root's input_player1_<name>_btn lines give each
 * button's, and its input_enable_hotkey_btn F's (Menu on the H700 handhelds). The parsing and the new file's text are
 * pure; pp_hk_load and pp_hk_store do the I/O, one at a time (a lock: the worker syncs after a game). Standalone
 * PPSSPP's controls.ini has the same hotkeys (below).
 *
 * Switch game (main.c quick_*: Recent games over the game) and D-pad as stick (main.c dpad_*) are the menu's own, their
 * lines input_switch_game_btn and input_dpad_stick_btn in the same files, so that no two hotkeys share a button and one
 * reset puts all back. RetroArch has no such settings: it does nothing with the lines and keeps them in its saves. */
#ifndef PP_HOTKEYS_H
#define PP_HOTKEYS_H

#include <stddef.h>

#include "input.h"

/* Settings > Hotkeys' rows, in order: the hotkey button, then the actions. */
enum pp_hk {
	PP_HK_HOTKEY, PP_HK_FF_HOLD, PP_HK_FF_TOGGLE, PP_HK_SAVE, PP_HK_LOAD, PP_HK_SLOT_MINUS, PP_HK_SLOT_PLUS, PP_HK_FPS,
	PP_HK_SCREENSHOT, PP_HK_MENU, PP_HK_QUIT, PP_HK_SWITCH, PP_HK_DPAD,
	PP_HK_COUNT
};
/* A value: a button (enum pp_btn, B_L3 and B_R3 included), or one of these. */
#define PP_HK_NOT_SET (-1) /* "nul" or nothing: no button */
#define PP_HK_OTHER   (-2) /* a bind the menu can't show: a stick, a hat, a mouse button, a number not on the device */

const char *pp_hk_label(enum pp_hk hk);   /* "Save state", in the language in force */
const char *pp_hk_key(enum pp_hk hk);     /* RetroArch's name, "save_state" (input_save_state_btn) */
/* A value as shown, in the language in force: "L2", "Not set", "Other"; F by its printed name (chip.h f_name). */
const char *pp_hk_value_name(int value);

/* The device's buttons: RetroArch's joypad number of each, -1 for a button it has none for. */
struct pp_hk_pad { int num[PP_BTN_ALL]; };
void pp_hk_pad_parse(struct pp_hk_pad *pad, const char *root);
int pp_hk_pad_button(const struct pp_hk_pad *pad, long num); /* the button with that number, or PP_HK_OTHER */

struct pp_hk_set {
	int value[PP_HK_COUNT];  /* what RetroArch uses at the next launch */
	int dflt[PP_HK_COUNT];   /* the root's: Reset to defaults */
	unsigned locked;         /* bit hk: retroarch-append.cfg sets it, so a change here would not be used */
	unsigned root_extra;     /* bit hk: the root sets its _axis or _mbtn (no PaperPlane root does): a change writes them "nul" */
};
/* From the files' texts, NULL for a file that is not there. has: whether the device has a button (input.h
 * pp_input_has; NULL: every button in the pad). */
void pp_hk_read(struct pp_hk_set *s, const struct pp_hk_pad *pad, const char *root, const char *saved, const char *append,
                int (*has)(int btn));
/* The saved file's new text in a malloc'd string: every line of saved (NULL: none) but the lines of the hotkeys in
 * changed (bit hk) and of no others, then for each of those a line where its value differs from the root's
 * (Not set: "nul"). An Other value is never written: its lines stay. NULL when out of memory. */
char *pp_hk_merge(const char *saved, const struct pp_hk_set *s, const struct pp_hk_pad *pad, unsigned changed);
/* The hotkey other than self that has button btn, or -1. */
int pp_hk_user(const struct pp_hk_set *s, int btn, int self);
/* The menu can go by hotkey hk: it and the hotkey button have a button each, and no other hotkey has either one (theirs
 * goes first). */
int pp_hk_usable(const struct pp_hk_set *s, enum pp_hk hk);
/* The image's usual buttons (scripts/render_frontend.py), for when its files cannot be read. */
void pp_hk_usual(struct pp_hk_set *s);

/* I/O: the three files (paths: the root's from $PP_RETROARCH_CFG, else /frontend/paperplane/retroarch.cfg; the
 * others on GAMES). pp_hk_load: 0, or -1 when the root's can't be read (the tab then shows nothing to change).
 * pp_hk_store: writes the saved file (beside it, fsync'd, renamed) with s's values for the hotkeys in changed;
 * 0 or -1. */
int pp_hk_load(struct pp_hk_set *s, struct pp_hk_pad *pad, int (*has)(int btn));
int pp_hk_store(const struct pp_hk_set *s, const struct pp_hk_pad *pad, unsigned changed);

/* ---- Standalone PPSSPP's controls (psp_sa.h): Saves/PSP/SYSTEM/controls.ini on GAMES, its [ControlMapping].
 * Each action PPSSPP has is the same hotkey as RetroArch's: the hotkey button held, then the action's button, a
 * combination of the device's pad, "10-<hotkey's code>:10-<button's code>" (PPSSPP's codes for SDL's buttons, its
 * axis numbers for L2 and R2; with no hotkey button, the button alone, as RetroArch's hotkeys then are). Fast forward
 * (toggle) is PPSSPP's SpeedToggle (its alternative speed, unlimited unless set), RetroArch menu its pause menu; Show
 * FPS, Switch game and D-pad as stick have none (PPSSPP has no such action), nor does the hotkey button (only the
 * combinations have it). The file is the
 * menu's to create: the PSP's buttons by their places, the left stick the analog stick, on a device with a right
 * stick that stick PPSSPP's second stick (games patched for one: the camera), then the hotkeys. The menu keeps the two
 * in step: a change on the Hotkeys tab goes to both; RetroArch's values go to PPSSPP's file when the tab is entered
 * and after a RetroArch game (RetroArch's own menu may have saved new ones); PPSSPP's own changes go to RetroArch's
 * saved settings after a standalone game. */
const char *pp_hk_ppsspp_action(enum pp_hk hk); /* "Save State", or NULL */
int pp_hk_ppsspp_code(int btn);                 /* a button's code, or -1 */
/* The file is read as PPSSPP reads it (its IniFile: a byte order mark, CR line ends, the first [ControlMapping] and a
 * key's first line in it, names in any case). pp_hk_ppsspp_read: the file's values as the menu's (a button, Not set or
 * Other) for each action PPSSPP has, read with hotkey as the hotkey button, the others' left as they are in value; 0,
 * or -1 (value untouched) when PPSSPP reads no controls from it (no [ControlMapping] with a setting: PPSSPP then takes
 * its own defaults). pp_hk_ppsspp_diff: the actions (bit hk) whose value differs between two texts of the file, 0
 * when either is such a file. */
int pp_hk_ppsspp_read(int value[PP_HK_COUNT], const char *ini, int hotkey);
unsigned pp_hk_ppsspp_diff(const char *before, const char *after, int hotkey);
/* The file's new text, malloc'd (NULL when out of memory). ini NULL: the whole file, made new. Else every line as it
 * was, but the lines of the changed actions (bit hk; PP_HK_HOTKEY's bit: every action's) and, with right_stick, the
 * second stick's empty ones, which are written again with s's values (an Other value: its line stays). A file PPSSPP
 * reads no controls from gets its [ControlMapping] whole, as a new file's. */
char *pp_hk_ppsspp_merge(const char *ini, const struct pp_hk_set *s, unsigned changed, int right_stick);
/* I/O (with the program on the image). pp_hk_ppsspp_store: the file with s's values for the changed hotkeys, made
 * whole where it is missing. pp_hk_ppsspp_before_game: before a standalone game, the file made where it is missing
 * (RetroArch's hotkeys) and its text kept for the sync after the game. pp_hk_sync: from_ppsspp 1 (after a standalone
 * game): the values of the actions whose line the game changed (PPSSPP writes the whole file at every end) into
 * RetroArch's saved settings, where they differ from RetroArch's (a hotkey retroarch-append.cfg sets excepted; a
 * button another hotkey has swaps the two, as the Hotkeys tab does, in both files); nothing
 * from a file PPSSPP reads no controls from (it gets RetroArch's), nor without the text from the game's start; 0:
 * RetroArch's values into the file (create 0: only when it is there). 0, or -1 when a file could not be read or
 * written. */
int pp_hk_ppsspp_store(const struct pp_hk_set *s, unsigned changed, int right_stick);
void pp_hk_ppsspp_before_game(int (*has)(int btn), int right_stick);
int pp_hk_sync(int from_ppsspp, int create, int (*has)(int btn), int right_stick);

#endif
