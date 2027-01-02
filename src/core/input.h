/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: buttons. */
#ifndef PP_INPUT_H
#define PP_INPUT_H

#include "pp.h"

struct pp_key_event { enum pp_btn btn; int pressed; };

/* The sticks' own buttons (pressing a stick), on a device whose key map has them (input_evdev.c): only Settings >
 * Input test shows them (input_test.h); every other screen does nothing with them. Numbered after pp.h's buttons,
 * so that pp.h stayed as it was while the first frame's source was pinned.
 * PP_BTN_ALL: the size of a table of every button. */
#define B_L3 ((enum pp_btn)(B_COUNT + 0))
#define B_R3 ((enum pp_btn)(B_COUNT + 1))
#define PP_BTN_ALL (B_COUNT + 2)

/* Room for the device's own nodes and several Bluetooth ones: controllers, and headphones' media keys. */
#define PP_MAX_INPUT_FDS 16

/* Controllers that come and go (Bluetooth's): /dev/input watched while the menu runs, a controller's
 * node opened when it appears (the toasts, pp_input_pad_changed), with the standard gamepad codes. On a device with
 * Bluetooth (its fact PP_CAP_BLUETOOTH) on a chip with its code (chip.h bluetooth); without, the device's own nodes are
 * opened once, as on the RK3326 always. A run-time choice, not a build option: one pp-menu for every chip. */
#include "device_facts.h"
static inline int pp_input_hotplug(void) { return pp_chip->bluetooth && pp_cap.bluetooth; }
/* pp_input_hotplug's answer as pp_input_open took it (before the facts file: the chip's built-in value), kept for the
 * run: the watch, a removed node's close and the menu's poll mask all follow this one answer, whatever the file says
 * later. */
int pp_input_watching(void);
/* pp_hwtest=1's test mode (kernel_h700_mainline.h; chip.h hwtest): one key_raw line per event. 0 on the RK3326. */
extern int pp_hwtest;

/* The device's own button as Linux numbers it (its key table), or 0. */
static inline int pp_input_code(enum pp_btn btn)
{
	for (int i = 0; i < pp_chip->nkeys; i++)
		if (pp_chip->keys[i].btn == (int)btn) return pp_chip->keys[i].code;
	return 0;
}

/* Opens every event node that has a button the menu knows. Returns how many. */
int pp_input_open(void);
/* The fds to poll. while_game leaves out the joypad, whose queue nobody reads during a game; not for a game that can be
 * watched for the menu's hotkeys (pp_input_game_watch), which has every one, as the menu. */
int pp_input_fds(int *out, int max, int while_game);
/* The menu's own hotkeys in a game (main.c quick_*, dpad_*). pp_input_game_watch: from the joypads (the device's and
 * controllers) only these buttons (hotkeys.h: the hotkey button, Switch game's, D-pad as stick's) reach the menu, so that
 * playing never wakes it for another; hold BTN_NONE_: everything again. own_press is a button games use, so it comes only
 * while hold is down, and from the device's own joypad alone. The game reads them as always.
 * pp_input_grab(1): the joypads for the menu alone (EVIOCGRAB), the paused game's own queues left as they are: each one
 * once nothing on it is held, so that the game has seen every release first. 1 when it has them all, else call it
 * again. pp_input_grab(0): the game has them back. */
void pp_input_game_watch(enum pp_btn hold, enum pp_btn press, enum pp_btn own_press);
int pp_input_grab(int on);
/* Reads what is pending on fd. Returns the number of events put in out. */
int pp_input_read(int fd, struct pp_key_event *out, int max);
/* Is it held right now, on a key, a controller's hat or the left stick as a D-pad? Asks the kernel: the queue is not
 * read, and nothing in it is lost. */
int pp_input_is_held(enum pp_btn btn);
/* Empties the queues after a game, so its button presses do nothing in the menu. */
void pp_input_flush(void);
/* The same, and says whether btn was among the events it dropped (pressed or released). */
int pp_input_flush_saw(enum pp_btn btn);
/* A lid that is an input switch (pp.h), only on a device whose fact says it has a lid (PP_CAP_LID,
 * device_facts.h): its node is opened with the keys, its state read then, and its events taken by
 * pp_input_read (which returns no key for them); a flush asks the kernel again. Without the fact no
 * node is taken for it, and every call below answers as with no switch. pp_input_lid_closed: 1 if
 * closed as last read. pp_lid_read: 1 if closed now, asking the kernel. Both 0 when there is no
 * such switch. */
int pp_input_lid_closed(void);
int pp_lid_read(void);
/* Every lid event, in order, for main.c (its lid_event lines): the next value read (the event's
 * value, 1 closed), or -1 when none is waiting. pp_input_read keeps them; a flush drops them, and
 * the ones it reads itself, telling pp_lid_dropped of each (main.c), then asks the kernel. */
int pp_input_lid_event(void);
void pp_lid_dropped(int value);
/* The kernel's answer now: 1 closed, 0 open, -1 with no lid switch or when it cannot be asked
 * (then the state kept is unchanged). */
int pp_lid_state(void);

/* For Settings > Input test (input_test.h), and only while it is open: nothing here is asked at the
 * menu's start.
 * pp_input_has: a node reports a code the key map gives this button (the kernel's capability list; a
 * code a device tree registers for a button the device does not have counts too).
 * pp_input_sticks: the joypad's sticks, asked of the kernel now: [0] the left (ABS_X, ABS_Y), [1] the
 * right (ABS_RX, ABS_RY), each present when both its axes are there with a usable range (stick.h
 * pp_stick_axis_ok) and the device has that stick (pp_input_stick_allowed), with their reported minimum, maximum
 * and value now. Returns how many are present.
 * pp_input_axis_sink: while set, every axis event of a stick that is present goes to it as the kernel
 * gave it (PP_AXIS_LX..PP_AXIS_RY, the value), and so does the end of each report of that node
 * (PP_AXIS_SYNC); a stick of another pad moved well away from its middle gives the sink that pad's sticks
 * instead (PP_AXIS_PAD, also when a pad that had them goes: ask pp_input_sticks again); the left stick then
 * moves nothing (stick.h). Set to NULL again: the left stick is the
 * d-pad again from where it is, nothing held.
 * pp_input_flushes: how many flushes so far (a sleep, a game): what was held was let go in the queue. */
enum { PP_AXIS_PAD = -2, PP_AXIS_SYNC = -1, PP_AXIS_LX, PP_AXIS_LY, PP_AXIS_RX, PP_AXIS_RY };
struct pp_input_stick { int present; int min[2], max[2], value[2]; /* [0] X, [1] Y */ };
typedef void (*pp_axis_sink)(int axis, int value);
int pp_input_has(enum pp_btn btn);
int pp_input_sticks(struct pp_input_stick out[2]);
/* Stick k (0 the left, 1 the right) on this device: within the device's fact PP_CAP_STICKS (device_facts.h; a
 * one-stick device whose joypad also reports a right stick's axes has the left one only), or any stick without it. */
static inline int pp_input_stick_allowed(int k) { return pp_cap.sticks < 0 || k < pp_cap.sticks; }
void pp_input_axis_sink(pp_axis_sink fn);
unsigned pp_input_flushes(void);

/* Controllers that come and go (pp_input_hotplug, above; Bluetooth): pp_input_fds also
 * gives the watch on /dev/input (not in a game), whose events pp_input_read takes (no key from them); a controller's
 * node is opened when it is made and closed when it goes (or reads ENODEV), and each time pp_input_pad_changed
 * (main.c) is told, with the kernel's name for the node. pp_input_pads: controllers' nodes open now (the device's
 * own gamepad is not one). */
int pp_input_pads(void);
void pp_input_pad_changed(const char *name, int connected);
/* An input fd that reported its end (POLLHUP, POLLERR or POLLNVAL: evdev's answer for a removed device, at every poll
 * from then on), after the caller's pp_input_read of it: its node closed and forgotten if the read has not done so
 * already (why=ended), so that pp_input_fds no longer lists it. A loop with a fixed poll set (a game's, the PortMaster
 * install's) makes its set again after this; a node left in it would wake its poll at once, again and again. */
void pp_input_ended(int fd);

#endif
