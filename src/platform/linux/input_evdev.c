/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: evdev input.
 *
 * Node numbers are never fixed. Each node is asked what keys it has. On the V4:
 * event0 rk8xx_pwrkey, event1 headphones (no buttons, skipped: the V4's PP_CAP_JACK_SPEAKER is 0,
 * device_facts.h, so its switch is never looked at), event2 GO-Super Gamepad,
 * event3 odroidgo3-keys.
 * Codes: the device tree's labels.
 * A, B, X, Y are as printed on the shell. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "device_facts.h"
#include "input.h"
#include "platform.h"
#include "stick.h"
#include "testlog.h"
#include <sys/inotify.h>

/* The device's own buttons: the chip's table (chip.h keys: the V4's and the R36S's, or the H700's, with their
 * evidence there), and the A button's code (key_a: a node with it is the joypad). */
#define keymap pp_keymap
#define g_map (pp_chip->keys)
#define MAP_N (pp_chip->nkeys)
#define PP_KEY_A (pp_chip->key_a)

/* Controllers that come and go (input.h pp_input_hotplug): every gamepad node but the device's own (by its name, the
 * device's fact PP_INPUT_JOYPAD: device_facts.h joypad) takes the standard gamepad codes, by position (Linux's
 * input-event-codes.h, BTN_SOUTH..BTN_THUMBR; hid-nintendo's Pro Controller sends them so: Linux 7.2
 * drivers/hid/hid-nintendo.c procon_button_mappings): A the east
 * button 305, B the south 304, X the north 307, Y the west 308, Select 314, Start 315, Home (BTN_MODE 316) the
 * device's Menu (B_F), the sticks' presses for Input test. Its D-pad: a hat (ABS_HAT0X/Y) or these four codes; its
 * left stick as the D-pad (stick.h), as the device's own. The device's table (g_map, above, with X and Y swapped as
 * its printed buttons are) stays on its own nodes. */
static const struct keymap g_std[] = {
	{ 544, B_UP }, { 545, B_DOWN }, { 546, B_LEFT }, { 547, B_RIGHT },
	{ 305, B_A }, { 304, B_B }, { 307, B_X }, { 308, B_Y },
	{ 310, B_L1 }, { 311, B_R1 }, { 312, B_L2 }, { 313, B_R2 },
	{ 314, B_SELECT }, { 315, B_START }, { 316, B_F },
	{ 317, B_L3 }, { 318, B_R3 },
};
#define STD_N ((int)(sizeof g_std / sizeof g_std[0]))
/* The nodes kept at most: with the watch's fd, one fewer than PP_MAX_INPUT_FDS, so main.c's poll sets (the wake and
 * signal pipes, these, the media helper's) keep their room. */
#define MAX_DEVS (PP_MAX_INPUT_FDS - 2)

#define BITS_PER_L (8 * (int)sizeof(unsigned long))
#define NLONGS(n) (((n) + BITS_PER_L - 1) / BITS_PER_L)
#define TEST_BIT(a, b) (((a)[(b) / BITS_PER_L] >> ((b) % BITS_PER_L)) & 1UL)

struct dev {
	int fd; int is_joypad; unsigned long keys[NLONGS(KEY_MAX + 1)];
	struct pp_stick stick; /* the joypad's left stick as a d-pad (stick.h); valid 0 without one */
	unsigned raw; /* while the axis sink is set (input.h): bit 0 its left stick, bit 1 its right, as pp_input_sticks found them */
	char name[64]; /* the kernel's name, for key_raw (test mode only) */
	int std;        /* a controller: the standard table (g_std), not the device's */
	int hat[2];     /* its hat's ABS_HAT0X and ABS_HAT0Y as last read: -1, 0 or 1 */
	char node[16];  /* "eventN": its name in /dev/input, for the watch's removal */
	char kname[64]; /* the kernel's name: the toast's */
	int grabbed;    /* pp_input_grab has it */
	int hold;       /* the hotkey button is down on it (pp_input_game_watch) */
	int state_fd;   /* keys_now's open of the node, -1 before the first question */
	unsigned long down[NLONGS(KEY_MAX + 1)]; /* the keys down by the events read, for resync */
};
static struct dev g_devs[PP_MAX_INPUT_FDS];
static int g_ndev;

/* The keys down now. EVIOCGKEY drops the key events still waiting on the fd it is asked on, a release among them, so
 * it has an open of its own, masked so that nothing queues there. */
static int keys_now(struct dev *dv, unsigned long *keys, size_t size)
{
	memset(keys, 0, size);
	if (dv->state_fd < 0) {
		char path[32];
		snprintf(path, sizeof path, "/dev/input/%s", dv->node);
		dv->state_fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (dv->state_fd < 0) return -1;
#ifdef EVIOCSMASK
		unsigned long none[NLONGS(EV_CNT)] = { 0 };
		struct input_mask m = { .type = 0, .codes_size = sizeof none, .codes_ptr = (uintptr_t)none };
		ioctl(dv->state_fd, EVIOCSMASK, &m);
#endif
	}
	return ioctl(dv->state_fd, EVIOCGKEY(size), keys) < 0 ? -1 : 0;
}

/* The lid's switch (input.h), only with the device's fact PP_CAP_LID: its node, and 1 closed, 0 open,
 * as last read. */
static int g_lid_fd = -1, g_lid;

static int lid_ask(int fd)
{
	unsigned long sw[NLONGS(SW_MAX + 1)];
	memset(sw, 0, sizeof sw);
	if (ioctl(fd, EVIOCGSW(sizeof sw), sw) < 0) return -1;
	return (int)TEST_BIT(sw, SW_LID);
}

/* A node with no key the menu knows: is it the lid? Kept, and its state read, if so. */
static int lid_open(int fd)
{
	unsigned long sw[NLONGS(SW_MAX + 1)];
	memset(sw, 0, sizeof sw);
	if (g_lid_fd >= 0 || ioctl(fd, EVIOCGBIT(EV_SW, sizeof sw), sw) < 0 || !TEST_BIT(sw, SW_LID)) return 0;
	g_lid_fd = fd;
	int closed = lid_ask(fd);
	g_lid = closed == 1;
	if (pp_testlog) pp_log_event("lid_switch", "closed=%d", closed); /* test logging (kernel_h700_mainline.h) */
	return 1;
}

int pp_input_lid_closed(void) { return g_lid; }

int pp_lid_read(void)
{
	if (g_lid_fd < 0) return 0;
	int closed = lid_ask(g_lid_fd);
	if (closed >= 0) g_lid = closed;
	return g_lid;
}

int pp_lid_state(void)
{
	if (g_lid_fd < 0) return -1;
	int closed = lid_ask(g_lid_fd);
	if (closed >= 0) g_lid = closed;
	return closed;
}

/* The events read and not yet taken by main.c, oldest first. The kernel passes a switch's changes
 * only, so two or three at most come between two passes of the menu's loop; a full queue drops
 * its oldest (logged as dropped). */
#define LID_Q 16
static int g_lid_q[LID_Q], g_lid_qn;

static void lid_push(int value)
{
	if (g_lid_qn == LID_Q) {
		pp_lid_dropped(g_lid_q[0]);
		memmove(g_lid_q, g_lid_q + 1, (LID_Q - 1) * sizeof g_lid_q[0]);
		g_lid_qn--;
	}
	g_lid_q[g_lid_qn++] = value;
}

int pp_input_lid_event(void)
{
	if (!g_lid_qn) return -1;
	int v = g_lid_q[0];
	memmove(g_lid_q, g_lid_q + 1, (size_t)(--g_lid_qn) * sizeof g_lid_q[0]);
	return v;
}

/* The headphone jack's switch (kernel_h700_mainline.h), only with the device's fact
 * PP_CAP_JACK_SPEAKER, never because a node has the switch (the V4 has such a node and the fact 0):
 * its node, and 1 in, 0 out, -1 not known, as last read. Logged at the start and at every change,
 * and passed on (pp_jack_changed, platform.h: the speaker). Read in the menu's loop and in a game's
 * (run_game polls it: pp_input_fds leaves out only the joypad). */
static int g_jack_fd = -1, g_jack = -1;

static void jack_set(int in)
{
	if (in < 0 || in == g_jack) return;
	g_jack = in;
	pp_log_event("jack", "headphones=%d", in);
	pp_jack_changed(in);
}

static void jack_ask(void)
{
	unsigned long sw[NLONGS(SW_MAX + 1)];
	memset(sw, 0, sizeof sw);
	if (g_jack_fd < 0) return;
	if (ioctl(g_jack_fd, EVIOCGSW(sizeof sw), sw) < 0) {
		pp_log_event("jack_unknown", "error=%s", strerror(errno));
		return;
	}
	jack_set((int)TEST_BIT(sw, SW_HEADPHONE_INSERT));
}

/* A node with no key the menu knows and not the lid: is it the jack? Kept, and its state read, if so. */
static int jack_open(int fd)
{
	unsigned long sw[NLONGS(SW_MAX + 1)];
	memset(sw, 0, sizeof sw);
	if (g_jack_fd >= 0 || ioctl(fd, EVIOCGBIT(EV_SW, sizeof sw), sw) < 0 || !TEST_BIT(sw, SW_HEADPHONE_INSERT)) return 0;
	g_jack_fd = fd;
	jack_ask();
	return 1;
}

/* Test mode (chip.h hwtest): one line per key or switch event, as the kernel gave it. */
static void log_raw(int fd, const struct input_event *e)
{
	if (!pp_hwtest || (e->type != EV_KEY && e->type != EV_SW)) return;
	const char *name = "?";
	for (int i = 0; i < g_ndev; i++) {
		if (g_devs[i].fd == fd) name = g_devs[i].name;
	}
	pp_log_event("key_raw", "dev='%s' type=%d code=%d value=%d", name, e->type, e->code, e->value);
}

/* The joypad's left stick (stick.h): ABS_X and ABS_Y with their reported ranges, or none. The
 * right stick (ABS_RX, ABS_RY) is read only while Settings > Input test is open (pp_input_sticks). */
static void stick_open(struct dev *dv)
{
	unsigned long abs[NLONGS(ABS_MAX + 1)];
	struct input_absinfo x, y;
	memset(abs, 0, sizeof abs);
	dv->stick.valid = 0;
	dv->stick.held = BTN_NONE_;
	if (ioctl(dv->fd, EVIOCGBIT(EV_ABS, sizeof abs), abs) < 0 || !TEST_BIT(abs, ABS_X) || !TEST_BIT(abs, ABS_Y)) return;
	if (ioctl(dv->fd, EVIOCGABS(ABS_X), &x) < 0 || ioctl(dv->fd, EVIOCGABS(ABS_Y), &y) < 0) return;
	pp_stick_init(&dv->stick, x.minimum, x.maximum, x.flat, x.value, y.minimum, y.maximum, y.flat, y.value);
}

/* After a flush: nothing held (its releases went with the queue), the axes as they are now. */
static void stick_reset(struct dev *dv)
{
	struct input_absinfo a;
	if (!dv->stick.valid) return;
	dv->stick.held = BTN_NONE_;
	if (ioctl(dv->fd, EVIOCGABS(ABS_X), &a) == 0) dv->stick.ax[0].value = a.value;
	if (ioctl(dv->fd, EVIOCGABS(ABS_Y), &a) == 0) dv->stick.ax[1].value = a.value;
}

/* Settings > Input test's (input.h): the sink, and the flushes so far. */
static pp_axis_sink g_sink;
static unsigned g_flushes;
static int g_stick_fd = -1; /* while the sink is set: the node whose sticks go to it, the last one with a stick moved; -1 the first */

/* One stick of a node: present when both axes are reported with a usable range (stick.h). */
static int stick_ask(int fd, const unsigned long *abs, int cx, int cy, struct pp_input_stick *out)
{
	struct input_absinfo x, y;
	if (!TEST_BIT(abs, cx) || !TEST_BIT(abs, cy)) return 0;
	if (ioctl(fd, EVIOCGABS(cx), &x) < 0 || ioctl(fd, EVIOCGABS(cy), &y) < 0) return 0;
	if (!pp_stick_axis_ok(x.minimum, x.maximum) || !pp_stick_axis_ok(y.minimum, y.maximum)) return 0;
	*out = (struct pp_input_stick){ 1, { x.minimum, y.minimum }, { x.maximum, y.maximum }, { x.value, y.value } };
	return 1;
}

int pp_input_sticks(struct pp_input_stick out[2])
{
	int only = 0;
	memset(out, 0, 2 * sizeof *out);
	for (int i = 0; i < g_ndev; i++) only |= g_stick_fd >= 0 && g_devs[i].fd == g_stick_fd;
	for (int i = 0; i < g_ndev; i++) {
		struct dev *dv = &g_devs[i];
		unsigned long abs[NLONGS(ABS_MAX + 1)];
		dv->raw = 0;
		memset(abs, 0, sizeof abs);
		if (only && dv->fd != g_stick_fd) continue;
		if (!dv->is_joypad || ioctl(dv->fd, EVIOCGBIT(EV_ABS, sizeof abs), abs) < 0) continue;
		if (!out[0].present && pp_input_stick_allowed(0) && stick_ask(dv->fd, abs, ABS_X, ABS_Y, &out[0])) dv->raw |= 1;
		if (!out[1].present && pp_input_stick_allowed(1)) {
			/* A controller with triggers as buttons and no ABS_RX (Android's layout): its right stick is ABS_Z, ABS_RZ. */
			const int z = dv->std && !TEST_BIT(abs, ABS_RX) && TEST_BIT(dv->keys, BTN_TL2);
			if (stick_ask(dv->fd, abs, z ? ABS_Z : ABS_RX, z ? ABS_RZ : ABS_RY, &out[1])) dv->raw |= z ? 6 : 2;
		}
	}
	return out[0].present + out[1].present;
}

/* A node's table: the standard one for a controller, the device's for its own nodes (std is set only with
 * controllers that come and go: open_node). */
static const struct keymap *dev_map(const struct dev *dv, int *n)
{
	if (dv->std) { *n = STD_N; return g_std; }
	*n = MAP_N;
	return g_map;
}

static enum pp_btn dev_code(const struct dev *dv, int code)
{
	int n;
	const struct keymap *m = dev_map(dv, &n);
	for (int i = 0; i < n; i++)
		if (m[i].code == code) return m[i].btn;
	return BTN_NONE_;
}

int pp_input_has(enum pp_btn btn)
{
	for (int i = 0; i < g_ndev; i++) {
		int n;
		const struct keymap *m = dev_map(&g_devs[i], &n);
		for (int k = 0; k < n; k++)
			if (m[k].btn == (int)btn && TEST_BIT(g_devs[i].keys, m[k].code)) return 1;
	}
	return 0;
}

void pp_input_axis_sink(pp_axis_sink fn)
{
	if (fn && !g_sink) {
		struct pp_input_stick s[2];
		pp_input_sticks(s); /* which node's axes go to it */
	}
	g_sink = fn;
	if (fn) return;
	g_stick_fd = -1;
	for (int i = 0; i < g_ndev; i++) {
		g_devs[i].raw = 0;
		stick_reset(&g_devs[i]); /* the d-pad again from where the stick is, nothing held */
	}
}

unsigned pp_input_flushes(void) { return g_flushes; }

/* An event for the sink: a present stick's axis, or the end of a report of a node that has one. */
static int sink_event(const struct dev *dv, const struct input_event *e)
{
	if (!g_sink || !dv) return 0;
	if (!dv->raw) { /* another pad's stick past a quarter of its range from the middle: the sink has that pad's from now on */
		struct input_absinfo a;
		if (!dv->is_joypad || e->type != EV_ABS || (e->code != ABS_X && e->code != ABS_Y && e->code != ABS_RX && e->code != ABS_RY)) return 0; /* a trigger's ABS_Z does not take it */
		if (ioctl(dv->fd, EVIOCGABS(e->code), &a) < 0 || !pp_stick_axis_ok(a.minimum, a.maximum)) return 1;
		const long long off = 2LL * e->value - a.minimum - a.maximum;
		if ((off < 0 ? -off : off) * 2 < (long long)a.maximum - a.minimum) return 1;
		g_stick_fd = dv->fd;
		g_sink(PP_AXIS_PAD, 0);
		return 1;
	}
	if (e->type == EV_SYN && e->code == SYN_REPORT) {
		g_sink(PP_AXIS_SYNC, 0);
		return 1;
	}
	if (e->type != EV_ABS) return 0;
	const int z = dv->raw & 4; /* its right stick on ABS_Z, ABS_RZ (pp_input_sticks) */
	int axis = e->code == ABS_X ? PP_AXIS_LX : e->code == ABS_Y ? PP_AXIS_LY : e->code == (z ? ABS_Z : ABS_RX) ? PP_AXIS_RX
	         : e->code == (z ? ABS_RZ : ABS_RY) ? PP_AXIS_RY : -2;
	if (axis < 0 || !(dv->raw & (axis < PP_AXIS_RX ? 1u : 2u))) return 0;
	g_sink(axis, e->value);
	return 1;
}

/* The menu's hotkeys in a game (input.h pp_input_game_watch, pp_input_grab). */
enum { GW_HOLD, GW_PRESS, GW_OWN_PRESS, GW_COUNT };
static enum pp_btn g_game_watch[GW_COUNT]; /* GW_HOLD BTN_NONE_: no watch */
static int is_pad(const struct dev *dv) { return dv->is_joypad || dv->std; }

/* The axis of a controller's hat a D-pad button is on, or -1. */
static int hat_axis(enum pp_btn b)
{
	return b == B_LEFT || b == B_RIGHT ? ABS_HAT0X : b == B_UP || b == B_DOWN ? ABS_HAT0Y : -1;
}

/* The event mask of this open alone (EVIOCSMASK, Linux 4.4 on; refused by an older kernel: every event then comes, and
 * the game loop looks only at its hotkeys). Its type 0 is the mask of the types themselves. */
static void pad_mask(struct dev *dv)
{
#ifdef EVIOCSMASK
	const int few = g_game_watch[GW_HOLD] != BTN_NONE_;
	unsigned long types[NLONGS(EV_CNT)], keys[NLONGS(KEY_CNT)], abs[NLONGS(ABS_CNT)];
	memset(types, few ? 0 : 0xff, sizeof types);
	memset(keys, few ? 0 : 0xff, sizeof keys);
	memset(abs, few ? 0 : 0xff, sizeof abs);
	if (few) {
		int n;
		const struct keymap *m = dev_map(dv, &n);
		types[0] = 1ul << EV_SYN | 1ul << EV_KEY;
		for (int w = 0; w < GW_COUNT; w++) {
			if (w == GW_OWN_PRESS && (dv->std || !dv->hold)) continue;
			const int hat = dv->std ? hat_axis(g_game_watch[w]) : -1;
			for (int i = 0; i < n; i++)
				if (m[i].btn == (int)g_game_watch[w]) keys[m[i].code / BITS_PER_L] |= 1ul << (m[i].code % BITS_PER_L);
			if (hat < 0) continue;
			types[0] |= 1ul << EV_ABS;
			abs[hat / BITS_PER_L] |= 1ul << (hat % BITS_PER_L);
		}
	}
	struct input_mask t = { .type = 0, .codes_size = sizeof types, .codes_ptr = (uintptr_t)types };
	struct input_mask k = { .type = EV_KEY, .codes_size = sizeof keys, .codes_ptr = (uintptr_t)keys };
	struct input_mask a = { .type = EV_ABS, .codes_size = sizeof abs, .codes_ptr = (uintptr_t)abs };
	if (ioctl(dv->fd, EVIOCSMASK, &t) < 0) return;
	ioctl(dv->fd, EVIOCSMASK, &k);
	if (dv->std) ioctl(dv->fd, EVIOCSMASK, &a); /* the device's own D-pad is keys */
#else
	(void)dv;
#endif
}

/* A button of the node is down now. */
static int key_down(struct dev *dv, enum pp_btn btn)
{
	unsigned long keys[NLONGS(KEY_MAX + 1)];
	int n;
	const struct keymap *m = dev_map(dv, &n);
	if (keys_now(dv, keys, sizeof keys) < 0) return 0;
	for (int i = 0; i < n; i++)
		if (m[i].btn == (int)btn && TEST_BIT(keys, m[i].code)) return 1;
	return 0;
}

void pp_input_game_watch(enum pp_btn hold, enum pp_btn press, enum pp_btn own_press)
{
	const int on = hold != BTN_NONE_;
	g_game_watch[GW_HOLD] = hold;
	g_game_watch[GW_PRESS] = press;
	g_game_watch[GW_OWN_PRESS] = own_press;
	for (int i = 0; i < g_ndev; i++) {
		if (!is_pad(&g_devs[i])) continue;
		g_devs[i].hold = on && key_down(&g_devs[i], hold);
		pad_mask(&g_devs[i]);
		if (!on) { /* the axes, the hat and the keys as they are now: their events were left out until here */
			stick_reset(&g_devs[i]);
			g_devs[i].hat[0] = g_devs[i].hat[1] = 0;
			keys_now(&g_devs[i], g_devs[i].down, sizeof g_devs[i].down);
		}
	}
}

/* Nothing on the pad is held: no key, no hat, no stick past a quarter of its range from the middle. */
static int pad_at_rest(struct dev *dv)
{
	static const int axes[] = { ABS_X, ABS_Y, ABS_RX, ABS_RY, ABS_HAT0X, ABS_HAT0Y };
	unsigned long keys[NLONGS(KEY_MAX + 1)], abs[NLONGS(ABS_MAX + 1)];
	memset(abs, 0, sizeof abs);
	if (keys_now(dv, keys, sizeof keys) == 0)
		for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++)
			if (keys[i]) return 0;
	if (ioctl(dv->fd, EVIOCGBIT(EV_ABS, sizeof abs), abs) < 0) return 1;
	for (size_t i = 0; i < sizeof axes / sizeof axes[0]; i++) {
		struct input_absinfo a;
		if (!TEST_BIT(abs, axes[i]) || ioctl(dv->fd, EVIOCGABS(axes[i]), &a) < 0 || a.maximum <= a.minimum) continue;
		const long long off = 2LL * a.value - a.minimum - a.maximum, range = (long long)a.maximum - a.minimum;
		if ((off < 0 ? -off : off) * 2 > range) return 0;
	}
	return 1;
}

int pp_input_grab(int on)
{
	int all = 1;
	for (int i = 0; i < g_ndev; i++) {
		struct dev *dv = &g_devs[i];
		if (!is_pad(dv) || dv->grabbed == on) continue;
		if (on && !pad_at_rest(dv)) { all = 0; continue; }
		if (ioctl(dv->fd, EVIOCGRAB, on ? 1 : 0) < 0 && on) pp_log_event("input_grab", "failed=%s", strerror(errno));
		dv->grabbed = on; /* one that cannot be taken is not asked again */
	}
	return all;
}

/* The watch on /dev/input (inotify): a node made or removed while the menu runs. -1 without one (and always without
 * controllers that come and go: input.h pp_input_hotplug). */
static int g_watch = -1;

static struct dev *dev_by_node(const char *node)
{
	for (int i = 0; i < g_ndev; i++)
		if (!strcmp(g_devs[i].node, node)) return &g_devs[i];
	return NULL;
}

/* Opens /dev/input/<node> and keeps it if it has a button the menu knows (or is the lid or the jack, at the start).
 * Returns 1 when kept. hot: made while the menu runs (a controller's toast). */
static int open_node(const char *node, int hot)
{
	char path[300];
	if (strncmp(node, "event", 5) || strlen(node) >= sizeof g_devs[0].node || dev_by_node(node) || g_ndev >= MAX_DEVS) return 0;
	snprintf(path, sizeof path, "/dev/input/%s", node);
	int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0) return 0; /* not ready yet: its IN_ATTRIB comes next */
	struct dev *dv = &g_devs[g_ndev];
	memset(dv, 0, sizeof *dv);
	dv->state_fd = -1;
	if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof dv->keys), dv->keys) < 0) { close(fd); return 0; }
	if (ioctl(fd, EVIOCGNAME(sizeof dv->kname - 1), dv->kname) < 0) dv->kname[0] = 0;
	dv->kname[sizeof dv->kname - 1] = 0;
	/* A controller: a gamepad's south button (BTN_SOUTH, BTN_GAMEPAD) on a node that is not the device's own. */
	dv->std = (int)TEST_BIT(dv->keys, 304) && strcmp(dv->kname, pp_cap.joypad) != 0;
	int n, known = 0;
	const struct keymap *m = dev_map(dv, &n);
	for (int i = 0; i < n; i++) known += (int)TEST_BIT(dv->keys, m[i].code);
	if (!known && !hot && pp_cap.lid && lid_open(fd)) known = 1; /* polled with the keys; it has none */
	if (!known && !hot && pp_cap.jack_speaker && jack_open(fd)) known = 1; /* the same */
	if (!known) { close(fd); return 0; }
	dv->fd = fd;
	memcpy(dv->node, node, strlen(node) + 1); /* its length checked above */
	dv->is_joypad = (int)TEST_BIT(dv->keys, PP_KEY_A);
	if (dv->is_joypad) stick_open(dv);
	if (pp_hwtest) {
		memcpy(dv->name, dv->kname, sizeof dv->name); /* the same size, NUL-ended */
		for (char *c = dv->name; *c; c++) if (*c == '\'') *c = '?'; /* the log line still splits */
	}
	g_ndev++;
	if (g_game_watch[GW_HOLD] != BTN_NONE_ && is_pad(dv)) pad_mask(dv);
	if (hot) pp_log_event("input_node", "added=%s controller=%d", node, dv->std); /* never the name */
	if (hot && dv->std && dv->is_joypad) pp_input_pad_changed(dv->kname, 1);
	return 1;
}

/* A node gone (its removal, or ENODEV on a read): closed and forgotten, its held buttons with it. */
static void drop_dev(struct dev *dv, const char *why)
{
	int i = (int)(dv - g_devs);
	char kname[sizeof dv->kname];
	int pad = dv->std && dv->is_joypad, sticks = g_stick_fd >= 0 && dv->fd == g_stick_fd;
	snprintf(kname, sizeof kname, "%s", dv->kname);
	pp_log_event("input_node", "removed=%s controller=%d why=%s", dv->node, dv->std, why);
	close(dv->fd);
	if (dv->state_fd >= 0) close(dv->state_fd);
	memmove(&g_devs[i], &g_devs[i + 1], (size_t)(g_ndev - i - 1) * sizeof g_devs[0]);
	g_ndev--;
	if (sticks) {
		g_stick_fd = -1;
		if (g_sink) g_sink(PP_AXIS_PAD, 0);
	}
	if (pad) pp_input_pad_changed(kname, 0);
}

static void scan_dir(int hot)
{
	DIR *d = opendir("/dev/input"); /* devtmpfs: in memory */
	if (!d) return;
	struct dirent *e;
	while ((e = readdir(d))) open_node(e->d_name, hot);
	closedir(d);
}

/* An open node whose device is gone: evdev reports POLLHUP and POLLERR on it from then on (Linux 7.2
 * drivers/input/evdev.c evdev_poll). */
static int node_ended(int fd)
{
	struct pollfd p = { .fd = fd, .events = POLLIN };
	return poll(&p, 1, 0) > 0 && (p.revents & (POLLHUP | POLLERR | POLLNVAL));
}

/* What the watch read: nodes made (IN_CREATE, or IN_ATTRIB when the first open was too early) are opened; removed
 * ones closed. A full queue (IN_Q_OVERFLOW): the folder is read again. The queue can hold events from long ago (a
 * game, during which the watch is not read): the node of a removal is closed only when its device is gone, so a node
 * made again since (and already opened from a creation read before) stays; a creation for a node whose device is gone
 * closes it and opens the new one. */
static void watch_read(void)
{
	char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
	ssize_t got;
	while ((got = read(g_watch, buf, sizeof buf)) > 0) {
		for (char *p = buf; p < buf + got;) {
			const struct inotify_event *ev = (const struct inotify_event *)p;
			p += sizeof *ev + ev->len;
			if (ev->mask & IN_Q_OVERFLOW) { scan_dir(1); continue; }
			if (!ev->len) continue;
			if (ev->mask & IN_DELETE) {
				struct dev *dv = dev_by_node(ev->name);
				if (dv && node_ended(dv->fd)) drop_dev(dv, "deleted");
			} else if (ev->mask & (IN_CREATE | IN_ATTRIB)) {
				struct dev *dv = dev_by_node(ev->name);
				if (dv && node_ended(dv->fd)) drop_dev(dv, "replaced");
				open_node(ev->name, 1);
			}
		}
	}
}

static int open_hotplug(void)
{
	/* The watch first, so that a node made while the folder is read is not missed (open_node keeps one once). */
	g_watch = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (g_watch >= 0 && inotify_add_watch(g_watch, "/dev/input", IN_CREATE | IN_ATTRIB | IN_DELETE) < 0) {
		close(g_watch);
		g_watch = -1;
	}
	scan_dir(0);
	return g_ndev;
}

int pp_input_fds(int *out, int max, int while_game)
{
	int n = 0;
	/* Not in a game: the watch, and every controller (std), not only one with BTN_EAST (is_joypad): a controller's node
	 * is RetroArch's then. A node in the game's set that ends during the game: pp_input_ended. */
	if (!while_game && g_watch >= 0 && n < max) out[n++] = g_watch;
	for (int i = 0; i < g_ndev && n < max; i++) {
		if (while_game && is_pad(&g_devs[i])) continue;
		out[n++] = g_devs[i].fd;
	}
	return n;
}

void pp_input_ended(int fd)
{
	if (g_watch >= 0 && fd == g_watch) return;
	for (int i = 0; i < g_ndev; i++)
		if (g_devs[i].fd == fd) { drop_dev(&g_devs[i], "ended"); return; }
}

int pp_input_pads(void)
{
	int n = 0;
	for (int i = 0; i < g_ndev; i++) n += g_devs[i].std && g_devs[i].is_joypad;
	return n;
}

/* A controller's hat (ABS_HAT0X, ABS_HAT0Y) as the D-pad: a change releases the direction it held and presses the
 * new one, as two key events. */
static int std_hat(struct dev *dv, const struct input_event *e, struct pp_key_event *out, int room)
{
	static const enum pp_btn dirs[2][2] = { { B_LEFT, B_RIGHT }, { B_UP, B_DOWN } };
	int axis = e->code == ABS_HAT0X ? 0 : 1;
	int v = e->value < 0 ? -1 : e->value > 0 ? 1 : 0, n = 0;
	if (v == dv->hat[axis]) return 0;
	if (dv->hat[axis] && n < room) {
		out[n].btn = dirs[axis][dv->hat[axis] > 0];
		out[n++].pressed = 0;
	}
	if (v && n < room) {
		out[n].btn = dirs[axis][v > 0];
		out[n++].pressed = 1;
	}
	dv->hat[axis] = v;
	return n;
}

/* Without controllers that come and go: the device's own nodes, opened once (the RK3326's way). */
static int open_fixed(void)
{
	DIR *d = opendir("/dev/input"); /* devtmpfs: in memory */
	if (!d) return 0;
	struct dirent *e;
	while ((e = readdir(d)) && g_ndev < PP_MAX_INPUT_FDS) {
		char path[300];
		if (strncmp(e->d_name, "event", 5) || strlen(e->d_name) >= sizeof g_devs[0].node) continue;
		snprintf(path, sizeof path, "/dev/input/%s", e->d_name);
		int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0) continue;
		struct dev *dv = &g_devs[g_ndev];
		memset(dv, 0, sizeof *dv);
		dv->state_fd = -1;
		memcpy(dv->node, e->d_name, strlen(e->d_name) + 1); /* its length checked above */
		if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof dv->keys), dv->keys) < 0) { close(fd); continue; }
		int known = 0;
		for (int i = 0; i < MAP_N; i++) known += (int)TEST_BIT(dv->keys, g_map[i].code);
		if (!known && pp_cap.lid && lid_open(fd)) known = 1; /* polled with the keys; it has none */
		if (!known && pp_cap.jack_speaker && jack_open(fd)) known = 1; /* the same */
		if (!known) { close(fd); continue; }
		dv->fd = fd;
		dv->is_joypad = (int)TEST_BIT(dv->keys, PP_KEY_A);
		if (dv->is_joypad) stick_open(dv);
		if (pp_hwtest && ioctl(fd, EVIOCGNAME(sizeof dv->name - 1), dv->name) < 0) dv->name[0] = 0;
		dv->name[sizeof dv->name - 1] = 0;
		for (char *c = dv->name; *c; c++) if (*c == '\'') *c = '?'; /* the log line still splits */
		g_ndev++;
	}
	closedir(d);
	return g_ndev;
}

static int g_watching; /* pp_input_watching (input.h): decided once, here */
int pp_input_watching(void) { return g_watching; }
int pp_input_open(void)
{
	g_watching = pp_input_hotplug();
	return g_watching ? open_hotplug() : open_fixed();
}

static void key_seen(struct dev *dv, const struct input_event *e)
{
	const unsigned long bit = 1ul << (e->code % BITS_PER_L);
	if (e->value) dv->down[e->code / BITS_PER_L] |= bit;
	else dv->down[e->code / BITS_PER_L] &= ~bit;
}

/* The kernel dropped events (SYN_DROPPED): what is left in the queue goes too, and the changes since the last event read
 * come from the state now, releases first. EVIOCGKEY on the queue's own fd here: what it drops is in its answer. */
static int resync(struct dev *dv, struct pp_key_event *out, int room)
{
	struct input_event ev[32];
	unsigned long keys[NLONGS(KEY_MAX + 1)];
	struct input_absinfo a;
	int count = 0, n;
	while (read(dv->fd, ev, sizeof ev) > 0) {}
	if (pp_testlog) pp_log_event("input_dropped", "node=%s", dv->node);
	if (dv->fd == g_lid_fd) {
		const int was = g_lid;
		if (pp_lid_read() != was) lid_push(g_lid);
	}
	if (dv->fd == g_jack_fd) jack_ask();
	memset(keys, 0, sizeof keys);
	if (ioctl(dv->fd, EVIOCGKEY(sizeof keys), keys) >= 0) {
		const struct keymap *m = dev_map(dv, &n);
		for (int press = 0; press < 2; press++)
			for (int i = 0; i < n && count < room; i++) {
				if ((int)TEST_BIT(keys, m[i].code) != press || (int)TEST_BIT(dv->down, m[i].code) == press) continue;
				out[count].btn = m[i].btn;
				out[count++].pressed = press;
			}
		memcpy(dv->down, keys, sizeof dv->down);
	}
	if (dv->std)
		for (int code = ABS_HAT0X; code <= ABS_HAT0Y; code++)
			if (ioctl(dv->fd, EVIOCGABS(code), &a) == 0)
				count += std_hat(dv, &(struct input_event){ .type = EV_ABS, .code = (unsigned short)code, .value = a.value },
				                 out + count, room - count);
	if (g_sink && dv->raw) {
		static const int axes[] = { ABS_X, ABS_Y, ABS_RX, ABS_RY };
		for (int i = 0; i < 4; i++)
			if (ioctl(dv->fd, EVIOCGABS(axes[i]), &a) == 0)
				sink_event(dv, &(struct input_event){ .type = EV_ABS, .code = (unsigned short)axes[i], .value = a.value });
		sink_event(dv, &(struct input_event){ .type = EV_SYN, .code = SYN_REPORT });
	} else if (dv->stick.valid && !g_sink) {
		if (ioctl(dv->fd, EVIOCGABS(ABS_X), &a) == 0) dv->stick.ax[0].value = a.value;
		if (ioctl(dv->fd, EVIOCGABS(ABS_Y), &a) == 0)
			count += pp_stick_event(&dv->stick, 1, a.value, out + count, room - count);
	}
	return count;
}

int pp_input_read(int fd, struct pp_key_event *out, int max)
{
	struct input_event ev[32];
	int count = 0;
	struct pp_stick *st = NULL;
	struct dev *from = NULL;
	if (g_watch >= 0 && fd == g_watch) { watch_read(); return 0; }
	ssize_t got = read(fd, ev, sizeof ev);
	if (got <= 0) {
		/* A node removed while open (ENODEV), or a pipe's end in the host checks: closed now, before its removal's event
		 * (with controllers that come and go only, as before). */
		if (g_watching && (got == 0 || errno == ENODEV))
			for (int i = 0; i < g_ndev; i++)
				if (g_devs[i].fd == fd) { drop_dev(&g_devs[i], "read"); break; }
		return 0;
	}
	for (int i = 0; i < g_ndev; i++) {
		if (g_devs[i].fd != fd) continue;
		from = &g_devs[i];
		if (g_devs[i].stick.valid && !g_sink) st = &g_devs[i].stick; /* the sink has the axes: no d-pad from the stick */
	}
	for (size_t i = 0; i < (size_t)got / sizeof ev[0] && count < max; i++) {
		if (pp_chip->hwtest) log_raw(fd, &ev[i]);
		if (from && ev[i].type == EV_SYN && ev[i].code == SYN_DROPPED) return count + resync(from, out + count, max - count);
		if (pp_cap.jack_speaker && ev[i].type == EV_SW && ev[i].code == SW_HEADPHONE_INSERT) { jack_set(ev[i].value != 0); continue; }
		if (sink_event(from, &ev[i])) continue;
		if (st && ev[i].type == EV_ABS && (ev[i].code == ABS_X || ev[i].code == ABS_Y)) {
			count += pp_stick_event(st, ev[i].code == ABS_Y, ev[i].value, out + count, max - count);
			continue;
		}
		if (from && from->std && ev[i].type == EV_ABS && (ev[i].code == ABS_HAT0X || ev[i].code == ABS_HAT0Y)) {
			count += std_hat(from, &ev[i], out + count, max - count);
			continue;
		}
		if (pp_cap.lid && ev[i].type == EV_SW && ev[i].code == SW_LID) {
			g_lid = ev[i].value != 0;
			lid_push(ev[i].value);
			continue;
		}
		if (ev[i].type != EV_KEY || ev[i].value == 2) continue; /* the menu's own repeat, in main.c */
		enum pp_btn b = from ? dev_code(from, ev[i].code) : BTN_NONE_;
		if (b == BTN_NONE_) continue;
		key_seen(from, &ev[i]);
		if (b == g_game_watch[GW_HOLD]) {
			from->hold = ev[i].value;
			if (g_game_watch[GW_OWN_PRESS] != BTN_NONE_) pad_mask(from);
		}
		out[count].btn = b;
		out[count].pressed = ev[i].value != 0;
		count++;
	}
	return count;
}

/* The direction the left stick gives is still held: by the axes now, with the stick's own release threshold. */
static int stick_held(const struct dev *dv, enum pp_btn btn)
{
	struct pp_stick s = dv->stick;
	struct pp_key_event ev[2];
	struct input_absinfo x, y;
	if (!s.valid || g_sink || s.held != btn) return 0;
	if (ioctl(dv->fd, EVIOCGABS(ABS_X), &x) < 0 || ioctl(dv->fd, EVIOCGABS(ABS_Y), &y) < 0) return 0;
	s.ax[0].value = x.value;
	pp_stick_event(&s, 1, y.value, ev, 2);
	return s.held == btn;
}

int pp_input_is_held(enum pp_btn btn)
{
	const int hat = hat_axis(btn);
	for (int i = 0; i < g_ndev; i++) {
		struct input_absinfo a;
		if (hat >= 0 && stick_held(&g_devs[i], btn)) return 1;
		if (hat >= 0 && g_devs[i].std && ioctl(g_devs[i].fd, EVIOCGABS(hat), &a) == 0 &&
		    (btn == B_LEFT || btn == B_UP ? a.value < 0 : a.value > 0)) return 1;
		int n;
		const struct keymap *m = dev_map(&g_devs[i], &n);
		for (int k = 0; k < n; k++) {
			unsigned long state[NLONGS(KEY_MAX + 1)];
			if (m[k].btn != (int)btn || !TEST_BIT(g_devs[i].keys, m[k].code)) continue;
			if (keys_now(&g_devs[i], state, sizeof state) < 0) continue;
			if (TEST_BIT(state, m[k].code)) return 1;
		}
	}
	return 0;
}

int pp_input_flush_saw(enum pp_btn btn)
{
	struct input_event ev[64];
	int saw = 0;
	if (pp_cap.lid)
		for (int v; (v = pp_input_lid_event()) >= 0;) pp_lid_dropped(v); /* read before, not yet taken */
	for (int i = 0; i < g_ndev; i++) {
		ssize_t got;
		while ((got = read(g_devs[i].fd, ev, sizeof ev)) > 0) {
			for (size_t k = 0; k < (size_t)got / sizeof ev[0]; k++) {
				if (pp_chip->hwtest) log_raw(g_devs[i].fd, &ev[k]);
				if (pp_cap.lid && ev[k].type == EV_SW && ev[k].code == SW_LID) pp_lid_dropped(ev[k].value);
				if (btn != BTN_NONE_ && ev[k].type == EV_KEY && dev_code(&g_devs[i], ev[k].code) == btn) saw = 1;
			}
		}
	}
	for (int i = 0; i < g_ndev; i++) stick_reset(&g_devs[i]);
	for (int i = 0; i < g_ndev; i++) {
		g_devs[i].hat[0] = g_devs[i].hat[1] = 0; /* their releases went with the queue */
		keys_now(&g_devs[i], g_devs[i].down, sizeof g_devs[i].down);
	}
	g_flushes++;
	if (pp_cap.lid) pp_lid_read(); /* its events went with the queue too */
	if (pp_cap.jack_speaker) jack_ask(); /* and the jack's: a change while the queue was not read is logged here */
	return saw;
}

void pp_input_flush(void)
{
	pp_input_flush_saw(BTN_NONE_);
}
