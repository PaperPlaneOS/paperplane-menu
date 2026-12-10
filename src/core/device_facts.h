/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the device's facts, read at run time.
 *
 * PaperPlane's builder writes /etc/paperplane-device on every image: PP_KEY='value' lines from the
 * device's devices/<name>/device.json (PaperPlane's image/common.py, DEVICE_FACT_KEYS; each
 * value checked against its key's pattern, and none holds a quote, $, a backquote, a backslash or a
 * control character). The menu reads that file itself, once, after the first frame and before any
 * thread starts (main.c), never before: until then, and wherever the file, a key or a good value is
 * missing (an older image, a host test), each fact is the menu's built-in value for its chip (chip.h: the values of
 * that chip's built-in device's device.json, set when the chip is found, before the first frame). So the first frame
 * and everything before it run on the built-in values. Nothing is logged about the read.
 *
 * What a fact turns on is code compiled into the one pp-menu, off on a device whose fact is 0. Each
 * chip's driver code runs on that chip only (chip.h): a fact never runs another chip's (a read-ahead list or
 * Speaker Switch on the RK3326). */
#ifndef PP_DEVICE_FACTS_H
#define PP_DEVICE_FACTS_H

struct pp_facts {
	int lid;              /* PP_CAP_LID: a lid; its switch is looked for (input_evdev.c) and acted on */
	int jack_speaker;     /* PP_CAP_JACK_SPEAKER: the headphone jack switches the speaker (pp_jack_changed).
	                         Never from finding a jack's node: the V4 has one and this is 0 there. */
	int sleep_on_charger; /* PP_CAP_SLEEP_ON_CHARGER: read, not used yet */
	int readahead;        /* PP_CAP_READAHEAD: the first game's read-ahead (readahead.h) */
	int speaker_warmup;   /* PP_CAP_SPEAKER_WARMUP: the helper opens the PCM in the wait before a clip (media.c) */
	int text_menu;        /* PP_CAP_TEXT_MENU: F+Start asks for PaperPlane's text menu, and its hint shows */
	int wifi;             /* PP_CAP_WIFI: the device has Wi-Fi. 0 hides everything of it whatever the image
	                         holds (wifi.h pp_wifi_available 0: no Wi-Fi, Set time automatically or File
	                         transfer row, no status bar icon), and a sleep never starts ppwifi (main.c).
	                         1 (both built-in devices): shown only on an image with PaperPlane's Wi-Fi, as
	                         before. */
	int hdmi;             /* PP_CAP_HDMI: a TV output (hdmi.h), on a chip with its code (chip.h hdmi) */
	int bluetooth;        /* PP_CAP_BLUETOOTH: Bluetooth controllers (bt.h), on a chip with its code (chip.h
	                         bluetooth); shown only on an image with PaperPlane's Bluetooth (pp_bt_available),
	                         as before. Controllers that come and go (input.h) are watched only then. */
	int sticks;           /* PP_CAP_STICKS '0'..'4': the analog sticks the device has; the menu takes no more of the
	                         joypad's (input.h pp_input_sticks: Settings > Input test, PPSSPP's sticks), so a joypad
	                         that reports a right stick's axes on a one-stick device shows one. -1, built in and with
	                         no value: as many as the joypad reports, as before. */
	int text_step;        /* PP_TEXT_SIZE '1', '2' or '3': PaperPlane text size step, index 0, 1 or 2 (draw.h
	                         PP_STEP_*): Settings > Text size's Normal, its Large one more. Step 1 until
	                         the read, so the first frame is step 1's on every device */
	char device_name[41]; /* PP_DEVICE_NAME: the name Settings > About shows ("A10 Mini V4") */
	char joypad[65];      /* PP_INPUT_JOYPAD: the device's own gamepad's input name ("gpio-keys-gamepad" on the RG SP,
	                         "H700 Gamepad" on the RG40XXH): the node that takes the chip's key table, never a
	                         controller's (input_evdev.c), and RetroArch's player 1 (main.c). Read before the input
	                         nodes are opened. An empty value is ignored (the built-in name stays). */
	/* The two word lists the menu needs only as "any" or "none" (their words are PaperPlane's record's):
	 * gpu_modules: PP_GPU_MODULES names a module, so the GPU's module (this platform's: platform.h) is
	 * loaded after the first frame and a launch waits for it; 0 with "". record_supplies:
	 * PP_RECORD_SUPPLIES lists fixed files, so the menu reads its own fixed supply files; 0 with "":
	 * the supplies by their type (battery.c). */
	int gpu_modules;
	int record_supplies;
};

/* The facts in force: the built-in values until pp_facts_read. Written only by pp_facts_read, before
 * any thread starts; read-only after that, from any thread. */
extern struct pp_facts pp_cap;

/* After the first frame, before any thread starts (main.c): one read of /etc/paperplane-device (on the
 * host, the file $PP_DEVICE_FACTS names, and no file without it), then pp_facts_parse into pp_cap. */
void pp_facts_read(void);
/* The built-in values for the chip it runs on (chip.h pp_chip). */
void pp_facts_default(struct pp_facts *f);
/* Applies text (the file, NUL-terminated) to f, which holds the values so far: each line
 * PP_KEY='value' exactly (a key of capitals, digits and _, no space, the value without a quote)
 * whose key is one the menu reads and whose value matches that key's pattern sets it; the last
 * such line of a key wins. Every other line (a comment, a key the menu does not read, a malformed
 * line, a bad value) is ignored. Returns how many lines set a fact. */
int pp_facts_parse(const char *text, struct pp_facts *f);
/* The supplies by their type file (PP_RECORD_SUPPLIES empty). */
static inline int pp_supplies_by_type(void) { return !pp_cap.record_supplies; }

#endif
