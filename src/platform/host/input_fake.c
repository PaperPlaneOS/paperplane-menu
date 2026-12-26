/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: scripted buttons for host tests.
 *
 * PP_SCRIPT names a file, one command a line:
 *   press NAME          press and release
 *   down NAME / up NAME
 *   lost NAME           let go, and the release never reaches the menu
 *   wait                until the screen isn't loading and the status thread's first readings are in the menu (as
 *                       waitbattery)
 *   waitall             until every system's folder has been read and the status thread's first readings are
 *                       in the menu (as waitbattery: a snap after it has the title bar's battery and Wi-Fi icon)
 *   waitart             until the art area shows a picture or a clip frame
 *   waitclip            until a clip frame is on screen
 *   waitinfo            until the selected game's rating and synopsis are in, or known to be missing (gameinfo.h)
 *   waitfiles           until the Files screen has nothing running
 *   waitshelf           until the theme's values are in and, in the Shelf, its pictures in, the folder's media
 *                       index in, its covers read or made (shelf.h, covers.h) and nothing moving (at once on another
 *                       screen)
 *   waitswitcher        until Recent games is open with its list, frames and pictures in (switcher.h)
 *   waittheme           until the Art Book Next screen has every picture and font in and nothing moves, and
 *                       a theme's background picture and title font are in once wanted (ui.h)
 *                       (at once when nothing of a theme is waited for)
 *   waitlines N PATH    until the file PATH (relative to the working directory or absolute) has
 *                       N lines or more, as one a spawned command appends to; at most 10 s
 *   run CMD             runs CMD (the rest of the line) with sh and waits for it: a test's change to a stand-in's
 *                       file at this point of the script, not at a fixed time a loaded host can pass first
 *   waitbattery         until the status thread's first readings are in the menu (the title bar's
 *                       battery and Wi-Fi icon, the Wi-Fi row: read after the first frame, so a snap can
 *                       come before them); at most 10 s
 *   sleep MS
 *   idle S              PP_FAKE_IDLE=1 (main.c): the idle clock moves on S seconds (the screensaver, screen off and
 *                       sleep timers fire at it, in the menu's next pass)
 *   ingame idle S       the same while a game runs
 *   snap NAME           draw, write PP_FRAMES/NAME.fb
 *   ingame down|up NAME while a game runs
 *   ingame sleep MS     while a game runs, wait before the next ingame line
 *   ingame snap NAME    while a game runs, PP_FRAMES/NAME.fb with what the menu's buffer holds then
 *   ingame waitswitcher while a game runs, waitswitcher as in the menu, and the zoom into the view over
 *   ingame waitlog TEXT while a game runs, waitlog as in the menu (the game loop goes on meanwhile)
 *   ingame run CMD      while a game runs, run as in the menu (the game need not be up)
 *   waitsleep N         until N fake sleeps have been made (platform_host.c); at most 10 s
 *   waitlog TEXT        until the menu has logged TEXT since the last waitlog (the next one wants a later
 *                       line); at most 20 s
 *   waitcount N TEXT    until N lines the menu has logged since its start hold TEXT, in whatever order with other
 *                       lines (lines of two threads); at most 20 s
 *   lid 0|1             PLATFORM=h700: the lid opens or closes (the PP_FAKE_LID file, and its event)
 *   ingame lid 0|1      the same while a game runs; such lines in a row reach the game loop together
 *   hdmi 0|1            PLATFORM=h700 (hdmi.h): the HDMI cable out or in (the stand-in status file, and an event)
 *   ingame hdmi 0|1     the same while a game runs
 *   [ingame] hdmi 0|1 quiet  the status file only, no event (as when a game's loop took the event)
 *   card                the second SD slot's message: a card put in or taken out (gamescard.h); the test has changed the
 *                       stand-in's files (run) before it
 *   ingame card         the same while a game runs
 *   edid 0|1            PLATFORM=h700: the connector's edid file empty (the TV not answering yet) or one block
 *   hpd 0|1             PLATFORM=h700: the cable's line only, no event, the status as it was (a missed unplug)
 *   ingame hpd 0|1      the same while a game runs
 *   ingame probe        RetroArch's connector probe at its start: the line into the status, an event on a change
 *   quit                exit 0, as if PaperPlane had asked
 *   stick L|R X Y       Settings > Input test's sticks (input.h): both axes of that stick, as one report
 *   pad add|remove NAME PLATFORM=h700 (PP_BLUETOOTH): a controller's node made or removed, with the kernel's
 *                       name NAME (the rest of the line): pp_input_pads and pp_input_pad_changed as
 *                       input_evdev.c's watch has them (input.h)
 *   [ingame] jack 0|1   the headphone jack out or in, as its events would (PP_CAP_JACK_SPEAKER only)
 *
 * PP_FAKE_STICKS: "xmin,xmax,ymin,ymax" for a left stick and four more numbers for a right one, centred at the start
 * (unset: none, as on the V4); a stick line goes to the axis sink while one is set, else it is dropped. L3 and R3 exist
 * only with their stick; PP_FAKE_NO_BUTTONS names buttons the device lacks ("VOLUP,VOLDOWN").
 * PP_FAKE_LID (fact PP_CAP_LID only) names a file standing in for the lid switch, "1" closed; without the fact or the
 * variable the "lid" lines do nothing. PP_FAKE_JACK (fact PP_CAP_JACK_SPEAKER only): "1" in or "0" out at the start
 * (unset: no jack).
 * PP_FAKE_GAME_UP names a file the stand-in RetroArch writes once it is up: a game's "ingame" keys, lid and jack lines
 * wait for it (at most 10 s) so the game can answer them; it is removed then, and again back in the menu. An "ingame"
 * line the game loop did not reach before the game ended is dropped, with "script: ingame ...: gave up after the game
 * ended" on stderr. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "device_facts.h"
#include "files_screen.h"
#include "gameinfo.h"
#include "gamescard.h"
#include "hdmi.h"
#include "input_fake.h"
#include "media.h"
#include "platform.h"
#include "worker.h"
#include "switcher.h"
#include "ui.h"
#include "worker.h"

static FILE *g_f;
static char g_line[256];
static int g_have_line, g_quit;
static uint64_t g_sleep_until;
static uint64_t g_timers_now; /* when the loop's timers last ran: a sleep ends only once they have run at its end */
static uint64_t g_ingame_until; /* the end of an "ingame sleep" line still running */
static int g_held[PP_BTN_ALL];
static int g_pending_up;
static enum pp_btn g_pending_btn;
static int g_queued_power;
static uint64_t g_wait_deadline;
static int g_game_up = -1; /* PP_FAKE_GAME_UP: -1 in the menu, 0 a game not yet up, 1 up */
static int g_game_read;    /* a game loop has read the script since the menu last did */
static int g_after_game;   /* back from a game, no menu line read since: an "ingame" line now is left over */
static uint64_t g_up_deadline;
static int g_pads; /* "pad add" lines less "pad remove" lines */

int pp_input_pads(void) { return g_pads; }

/* How many lines the file has: 0 when it isn't there. */
static int lines_in(const char *path)
{
	FILE *f = fopen(path, "r");
	if (!f) return 0;
	int n = 0, c;
	while ((c = fgetc(f)) != EOF) n += c == '\n';
	fclose(f);
	return n;
}

static const struct { const char *n; enum pp_btn b; } g_names[] = {
	{ "UP", B_UP }, { "DOWN", B_DOWN }, { "LEFT", B_LEFT }, { "RIGHT", B_RIGHT },
	{ "A", B_A }, { "B", B_B }, { "X", B_X }, { "Y", B_Y },
	{ "L1", B_L1 }, { "R1", B_R1 }, { "L2", B_L2 }, { "R2", B_R2 },
	{ "SELECT", B_SELECT }, { "START", B_START }, { "F", B_F },
	{ "VOLUP", B_VOLUP }, { "VOLDOWN", B_VOLDOWN }, { "POWER", B_POWER }, { "L3", B_L3 }, { "R3", B_R3 },
};

/* The sticks (PP_FAKE_STICKS), read when first asked; the sink; the flushes. */
static struct pp_input_stick g_sticks[2];
static int g_sticks_read;
static pp_axis_sink g_sink;
static unsigned g_flushes;

static void sticks_read(void)
{
	if (g_sticks_read) return;
	g_sticks_read = 1;
	const char *s = getenv("PP_FAKE_STICKS");
	int v[8], n = s ? sscanf(s, "%d,%d,%d,%d,%d,%d,%d,%d", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]) : 0;
	for (int k = 0; k < 2 && n >= 4 * (k + 1); k++) {
		struct pp_input_stick *st = &g_sticks[k];
		const int *r = v + 4 * k;
		*st = (struct pp_input_stick){ 1, { r[0], r[2] }, { r[1], r[3] }, { (r[0] + r[1]) / 2, (r[2] + r[3]) / 2 } };
	}
}

int pp_input_sticks(struct pp_input_stick out[2])
{
	sticks_read();
	for (int k = 0; k < 2; k++) out[k] = pp_input_stick_allowed(k) ? g_sticks[k] : (struct pp_input_stick){ 0 };
	return out[0].present + out[1].present;
}

int pp_input_has(enum pp_btn b)
{
	sticks_read();
	if (b == B_L3 && !g_sticks[0].present) return 0;
	if (b == B_R3 && !g_sticks[1].present) return 0;
	const char *no = getenv("PP_FAKE_NO_BUTTONS");
	for (size_t i = 0; no && i < sizeof g_names / sizeof g_names[0]; i++) {
		if (g_names[i].b != b) continue;
		size_t n = strlen(g_names[i].n);
		for (const char *p = no; (p = strstr(p, g_names[i].n)) != NULL; p += n)
			if ((p == no || p[-1] == ',') && (p[n] == 0 || p[n] == ',')) return 0;
	}
	return (int)b > BTN_NONE_ && (int)b < PP_BTN_ALL;
}

void pp_input_axis_sink(pp_axis_sink fn) { g_sink = fn; }
unsigned pp_input_flushes(void) { return g_flushes; }

/* "stick L|R X Y": the stick's two axes and the report's end, to the sink while it is set. */
static void fake_stick(const char *line)
{
	char which[8] = "";
	int x = 0, y = 0;
	if (sscanf(line, "%*s %7s %d %d", which, &x, &y) != 3 || (strcmp(which, "L") && strcmp(which, "R"))) {
		fprintf(stderr, "script: bad line %s\n", line);
		exit(70);
	}
	int k = which[0] == 'R';
	sticks_read();
	if (!g_sticks[k].present) return;
	g_sticks[k].value[0] = x;
	g_sticks[k].value[1] = y;
	if (!g_sink || !pp_input_stick_allowed(k)) return; /* as the kernel's node: a stick the device lacks reaches no sink */
	g_sink(k ? PP_AXIS_RX : PP_AXIS_LX, x);
	g_sink(k ? PP_AXIS_RY : PP_AXIS_LY, y);
	g_sink(PP_AXIS_SYNC, 0);
}

static enum pp_btn lookup(const char *s)
{
	for (size_t i = 0; i < sizeof g_names / sizeof g_names[0]; i++) {
		if (!strcmp(g_names[i].n, s)) return g_names[i].b;
	}
	fprintf(stderr, "script: unknown button %s\n", s);
	exit(70);
}

static int fetch(void)
{
	if (g_have_line) return 1;
	if (!g_f) {
		const char *p = getenv("PP_SCRIPT");
		if (!p) return 0;
		g_f = fopen(p, "r");
		if (!g_f) { perror(p); exit(70); }
	}
	if (!fgets(g_line, sizeof g_line, g_f)) return 0;
	g_line[strcspn(g_line, "\n")] = 0;
	g_have_line = 1;
	return 1;
}

/* The lid's stand-in: the file PP_FAKE_LID ("1" closed; no variable, or the fact PP_CAP_LID 0: no
 * lid switch, as on a model without a lid), and its events: those of the script's lid lines, and
 * any change of the file seen when the menu next looks (a test's timer writing it), as the kernel
 * sends only changes. */
static int g_lid_seen = -1;    /* the state the menu was last given, by an event or an answer */
static int g_lid_q[16], g_lid_qn;

static const char *fake_lid_path(void) { return pp_cap.lid ? getenv("PP_FAKE_LID") : NULL; }

static int fake_lid_file(void)
{
	const char *p = fake_lid_path();
	FILE *f = p ? fopen(p, "r") : NULL;
	if (!f) return 0;
	int c = fgetc(f);
	fclose(f);
	return c == '1';
}

static void lid_queue(int v)
{
	if (g_lid_qn == 16) { pp_lid_dropped(g_lid_q[0]); memmove(g_lid_q, g_lid_q + 1, 15 * sizeof g_lid_q[0]); g_lid_qn--; }
	g_lid_q[g_lid_qn++] = v;
	g_lid_seen = v;
}

static void fake_lid_set(int closed)
{
	const char *p = fake_lid_path();
	FILE *f = p ? fopen(p, "w") : NULL;
	if (f) { fputs(closed ? "1\n" : "0\n", f); fclose(f); }
	if (p) lid_queue(closed);
}

/* A change of the file not yet given as an event: one now, as the kernel's queue would hold it. */
static void lid_look(void)
{
	if (!fake_lid_path()) return;
	int v = fake_lid_file();
	if (g_lid_seen < 0) g_lid_seen = v; /* the state at the start: not an event */
	else if (v != g_lid_seen) lid_queue(v);
}

static int g_fake_jack = -1;

static void fake_jack(int in)
{
	if (!pp_cap.jack_speaker || in == g_fake_jack) return; /* no fact: no jack, as input_evdev.c */
	g_fake_jack = in;
	pp_log_event("jack", "headphones=%d", in);
	pp_jack_changed(in);
}

int pp_log_host_seen(const char *text, size_t *from); /* src/core/log.c, host builds only */
int pp_log_host_count(const char *text);

/* "waitlog TEXT", in the menu or in a game: 1 once the menu has logged TEXT since the last waitlog, or once
 * 20 s have gone (with a line on stderr). */
static size_t g_log_from;
static int log_seen(const char *text)
{
	uint64_t now = pp_now_ms();
	if (!g_wait_deadline) g_wait_deadline = now + 20000;
	if (!pp_log_host_seen(text, &g_log_from)) {
		if (now < g_wait_deadline) return 0;
		fprintf(stderr, "script: waitlog %s: gave up after 20 s\n", text);
	}
	g_wait_deadline = 0;
	return 1;
}

/* For the waits for what the screen shows: 1 once ok, or once 20 s have gone, with a line on stderr naming what the
 * screen was still waiting for (ui.h pp_ui_settle_state), so a wait that never ends fails with its cause. */
static int settled(const char *what, int ok)
{
	uint64_t now = pp_now_ms();
	if (!g_wait_deadline) g_wait_deadline = now + 20000;
	if (!ok) {
		if (now < g_wait_deadline) return 0;
		char state[600];
		pp_ui_settle_state(state, sizeof state);
		fprintf(stderr, "script: %s: gave up after 20 s (%s)\n", what, state);
	}
	g_wait_deadline = 0;
	return 1;
}

/* For wait and waitall: 1 once the status thread's first readings are taken into the menu (as waitbattery: a snap
 * after it has the title bar's battery and Wi-Fi icon), or once 10 s have gone (with a line on stderr). */
static int status_in(const char *what)
{
	uint64_t now = pp_now_ms();
	if (!g_wait_deadline) g_wait_deadline = now + 10000;
	if (!pp_host_battery_taken()) {
		if (now < g_wait_deadline) return 0;
		fprintf(stderr, "script: %s: the status readings gave up after 10 s\n", what);
	}
	g_wait_deadline = 0;
	return 1;
}

int pp_fake_active(void) { return getenv("PP_SCRIPT") != NULL; }
int pp_fake_quit(void) { return g_quit; }

int pp_fake_next(struct pp_key_event *e, int *snap, char *name, size_t namelen)
{
	*snap = 0;
	if (g_game_up != -1) { /* back in the menu: a mark left by the game is not the next game's */
		const char *up = getenv("PP_FAKE_GAME_UP");
		if (up) unlink(up);
		g_game_up = -1;
	}
	if (g_game_read) {
		g_game_read = 0;
		g_after_game = 1;
	}
	if (g_pending_up) {
		g_pending_up = 0;
		g_held[g_pending_btn] = 0;
		e->btn = g_pending_btn;
		e->pressed = 0;
		return 1;
	}
	if (g_sleep_until) {
		/* Not before the timers have run at its end (pp_fake_timers_now): what falls due within the sleep has
		 * happened, nothing due after it has, however late the loop came round. */
		if (g_timers_now < g_sleep_until) return 0;
		g_sleep_until = 0;
	}
	if (!fetch()) return 0;
	char a[64] = "", b[64] = "";
	sscanf(g_line, "%63s %63s", a, b);
	if (strcmp(a, "ingame")) g_after_game = 0;
	else if (g_after_game) { /* the game ended before its loop reached this line */
		fprintf(stderr, "script: %s: gave up after the game ended\n", g_line);
		g_wait_deadline = 0; /* an "ingame waitlog" it had started */
		g_have_line = 0;
		return pp_fake_next(e, snap, name, namelen);
	}
	if (!strcmp(a, "wait")) {
		if (!atomic_load(&pp_startup.systems_ready) || pp_ui_is_loading() || !status_in("wait")) return 0;
		g_have_line = 0;
		return pp_fake_next(e, snap, name, namelen);
	}
	if (!strcmp(a, "waitall")) {
		if (!atomic_load(&pp_startup.systems_ready) || !pp_ui_systems_known()) return 0;
		for (int i = 0; i < pp_startup.n_systems; i++) {
			int st = atomic_load(&pp_startup.systems[i]->state);
			if (st != DIR_READY && st != DIR_FAILED) return 0;
		}
		if (!status_in("waitall")) return 0; /* the folders read: then the status thread's first readings */
		g_have_line = 0;
		return pp_fake_next(e, snap, name, namelen);
	}
	if (!strcmp(a, "waitart") || !strcmp(a, "waitclip")) {
		if (!settled(a, a[4] == 'a' ? pp_media_current() != NULL : pp_media_playing())) return 0;
		g_have_line = 0;
		return pp_fake_next(e, snap, name, namelen);
	}
	if (!strcmp(a, "waitinfo")) { /* the selected game's rating and synopsis in, or known to be missing (gameinfo.h) */
		pp_ui_info_want(); /* the game on show now, before it is next drawn */
		if (!settled(a, pp_gi_settled())) return 0;
		g_have_line = 0;
		return pp_fake_next(e, snap, name, namelen);
	}
	if (!strcmp(a, "waittheme")) { /* Art Book Next: every picture and font in, nothing moving (ui.h) */
		if (!settled(a, pp_ui_theme_settled())) return 0;
		g_have_line = 0;
		return pp_fake_next(e, snap, name, namelen);
	}
	if (!strcmp(a, "waitworker")) { /* the worker's writes (after a game: its log's copy, the flush, the sync) done */
		uint64_t now = pp_now_ms();
		if (!g_wait_deadline) g_wait_deadline = now + 20000;
		if (!pp_worker_idle()) {
			if (now < g_wait_deadline) return 0;
			fprintf(stderr, "script: waitworker: gave up after 20 s\n");
		}
		g_wait_deadline = 0;
		g_have_line = 0;
		return pp_fake_next(e, snap, name, namelen);
	}
	if (!strcmp(a, "waitshelf")) {
		if (!settled(a, pp_ui_shelf_settled())) return 0;
		g_have_line = 0;
		return pp_fake_next(e, snap, name, namelen);
	}
	if (!strcmp(a, "waitswitcher")) { /* Recent games: its list, frames and pictures in (switcher.h) */
		if (!settled(a, pp_sw_settled())) return 0;
		g_have_line = 0;
		return pp_fake_next(e, snap, name, namelen);
	}
	if (!strcmp(a, "waitfiles")) {
		if (pp_fsc_busy()) return 0;
		g_have_line = 0;
		return pp_fake_next(e, snap, name, namelen);
	}
	if (!strcmp(a, "waitlines")) {
		char path[sizeof g_line] = "";
		int want = 0;
		sscanf(g_line, "%*s %d %255s", &want, path);
		uint64_t now = pp_now_ms();
		if (!g_wait_deadline) g_wait_deadline = now + 10000;
		if (lines_in(path) < want) {
			if (now < g_wait_deadline) return 0;
			fprintf(stderr, "script: waitlines %d %s: gave up after 10 s\n", want, path);
		}
		g_wait_deadline = 0;
		g_have_line = 0;
		return pp_fake_next(e, snap, name, namelen);
	}
	if (!strcmp(a, "waitbattery")) { /* the status thread's first readings taken in: at most 10 s */
		uint64_t now = pp_now_ms();
		if (!g_wait_deadline) g_wait_deadline = now + 10000;
		if (!pp_host_battery_taken()) {
			if (now < g_wait_deadline) return 0;
			fprintf(stderr, "script: waitbattery: gave up after 10 s\n");
		}
		g_wait_deadline = 0;
		g_have_line = 0;
		return pp_fake_next(e, snap, name, namelen);
	}
	if (!strcmp(a, "waitlog")) { /* TEXT: the rest of the line */
		const char *text = g_line + strlen("waitlog");
		while (*text == ' ') text++;
		if (!log_seen(text)) return 0;
		g_have_line = 0;
		return pp_fake_next(e, snap, name, namelen);
	}
	if (!strcmp(a, "waitcount")) { /* N TEXT: TEXT the rest of the line */
		int want = 0, off = 0;
		sscanf(g_line, "%*s %d %n", &want, &off);
		const char *text = off ? g_line + off : "";
		uint64_t now = pp_now_ms();
		if (!g_wait_deadline) g_wait_deadline = now + 20000;
		if (!*text || pp_log_host_count(text) < want) {
			if (now < g_wait_deadline) return 0;
			fprintf(stderr, "script: waitcount %d %s: gave up after 20 s\n", want, text);
		}
		g_wait_deadline = 0;
		g_have_line = 0;
		return pp_fake_next(e, snap, name, namelen);
	}
	if (!strcmp(a, "waitsleep")) { /* until N fake sleeps have been made: at most 10 s */
		uint64_t now = pp_now_ms();
		if (!g_wait_deadline) g_wait_deadline = now + 10000;
		if (pp_fake_sleeps() < atoi(b)) {
			if (now < g_wait_deadline) return 0;
			fprintf(stderr, "script: waitsleep %s: gave up after 10 s\n", b);
		}
		g_wait_deadline = 0;
		g_have_line = 0;
		return pp_fake_next(e, snap, name, namelen);
	}
	if (!strcmp(a, "sleep")) {
		g_sleep_until = pp_now_ms() + (uint64_t)atoi(b);
		g_have_line = 0;
		return 0;
	}
	if (!strcmp(a, "idle")) { /* the timers' turn comes after this pass's input */
		pp_host_idle_advance((unsigned)atoi(b));
		pp_log("host idle %d", atoi(b)); /* tests see which advance a timer fired at */
		g_have_line = 0;
		return 0;
	}
	if (!strcmp(a, "logfill")) { /* N: about N bytes of filler lines, logged from the menu's thread */
		for (int done = 0; done < atoi(b); done += 100) pp_log("host fill %088d", done);
		g_have_line = 0;
		return 0;
	}
	if (!strcmp(a, "run")) { /* CMD: the rest of the line */
		const char *cmd = g_line + strlen("run");
		while (*cmd == ' ') cmd++;
		int rc = system(cmd);
		if (rc != 0) {
			fprintf(stderr, "script: run %s: exit status %d\n", cmd, rc);
			exit(70);
		}
		g_have_line = 0;
		return pp_fake_next(e, snap, name, namelen);
	}
	if (!strcmp(a, "jack")) {
		fake_jack(atoi(b) != 0);
		g_have_line = 0;
		return pp_fake_next(e, snap, name, namelen);
	}
	if (!strcmp(a, "lid")) { /* the switch's node changes: the file, and its event */
		fake_lid_set(atoi(b) != 0);
		g_have_line = 0;
		return pp_fake_next(e, snap, name, namelen);
	}
	if (!strcmp(a, "card")) {
		pp_gc_fake_event();
		g_have_line = 0;
		return pp_fake_next(e, snap, name, namelen);
	}
	if (!strcmp(a, "hdmi")) {
		char q[16] = "";
		sscanf(g_line, "%*s %*s %15s", q);
		if (!strcmp(q, "quiet")) pp_hdmi_fake_status(atoi(b) != 0);
		else pp_hdmi_fake_event(atoi(b) != 0);
		g_have_line = 0;
		return pp_fake_next(e, snap, name, namelen);
	}
	if (!strcmp(a, "edid")) {
		pp_hdmi_fake_edid(atoi(b) != 0);
		g_have_line = 0;
		return pp_fake_next(e, snap, name, namelen);
	}
	if (!strcmp(a, "hpd")) {
		pp_hdmi_fake_hpd(atoi(b) != 0);
		g_have_line = 0;
		return pp_fake_next(e, snap, name, namelen);
	}
	if (!strcmp(a, "stick")) {
		fake_stick(g_line);
		g_have_line = 0;
		return pp_fake_next(e, snap, name, namelen);
	}
	if (!strcmp(a, "pad")) { /* a controller's node made or removed (input.h) */
		int add = !strcmp(b, "add"), off = 0;
		sscanf(g_line, "%*s %*s %n", &off);
		g_pads += add ? 1 : g_pads > 0 ? -1 : 0;
		pp_log_event("input_node", "%s=fake controller=1", add ? "added" : "removed");
		pp_input_pad_changed(g_line + off, add);
		g_have_line = 0;
		return pp_fake_next(e, snap, name, namelen);
	}
	if (!strcmp(a, "quit")) {
		g_quit = 1;
		g_have_line = 0;
		return 0;
	}
	if (!strcmp(a, "snap")) {
		*snap = 1;
		snprintf(name, namelen, "%s", b);
		g_have_line = 0;
		return 1;
	}
	if (!strcmp(a, "ingame")) return 0; /* waits for the game loop (a game not yet started) */
	if (!strcmp(a, "press")) {
		g_pending_btn = lookup(b);
		g_pending_up = 1;
		g_held[g_pending_btn] = 1;
		e->btn = g_pending_btn;
		e->pressed = 1;
		g_have_line = 0;
		return 1;
	}
	if (!strcmp(a, "lost")) {
		g_held[lookup(b)] = 0;
		g_have_line = 0;
		return pp_fake_next(e, snap, name, namelen);
	}
	if (!strcmp(a, "down") || !strcmp(a, "up")) {
		e->btn = lookup(b);
		e->pressed = a[0] == 'd';
		g_held[e->btn] = e->pressed;
		g_have_line = 0;
		return 1;
	}
	fprintf(stderr, "script: bad line %s\n", g_line);
	exit(70);
}

/* PP_FAKE_GAME_UP (above): 1 once this game's stand-in is up, or with no such file named. */
static int game_up(void)
{
	const char *up = getenv("PP_FAKE_GAME_UP");
	if (!up || g_game_up == 1) return 1;
	uint64_t now = pp_now_ms();
	if (g_game_up == -1) {
		g_game_up = 0;
		g_up_deadline = now + 10000;
	}
	if (access(up, F_OK) == 0) unlink(up);
	else if (now < g_up_deadline) return 0;
	else fprintf(stderr, "script: the game's %s: not there after 10 s\n", up);
	g_game_up = 1;
	return 1;
}

uint64_t pp_fake_timers_now(uint64_t now, int ingame)
{
	const uint64_t until = ingame ? g_ingame_until : g_sleep_until;
	return until && now > until ? until : now;
}

void pp_fake_timers_ran(uint64_t now) { g_timers_now = now; }

static char g_ingame_snap[64];
const char *pp_fake_ingame_snap(void)
{
	static char name[64];
	if (!g_ingame_snap[0]) return NULL;
	snprintf(name, sizeof name, "%s", g_ingame_snap);
	g_ingame_snap[0] = 0;
	return name;
}

int pp_fake_ingame(enum pp_btn *btn, int *pressed)
{
	g_game_read = 1;
	if (g_ingame_snap[0]) return 0; /* not taken yet */
	/* Not before the game loop's timers have run at the sleep's end. */
	if (g_ingame_until && g_timers_now < g_ingame_until) return 0;
	g_ingame_until = 0;
	if (!fetch()) return 0;
	char a[64] = "", b[64] = "", c[64] = "";
	sscanf(g_line, "%63s %63s %63s", a, b, c);
	if (strcmp(a, "ingame")) return 0;
	if (!strcmp(b, "sleep")) {
		g_ingame_until = pp_now_ms() + (uint64_t)atoi(c);
		g_have_line = 0;
		return 0;
	}
	if (!strcmp(b, "idle")) {
		pp_host_idle_advance((unsigned)atoi(c));
		pp_log("host idle %d", atoi(c));
		g_have_line = 0;
		return 0;
	}
	if (!strcmp(b, "waitlog")) { /* TEXT: the rest of the line; the game need not be up */
		const char *text = strstr(g_line, "waitlog") + strlen("waitlog");
		while (*text == ' ') text++;
		if (!log_seen(text)) return 0;
		g_have_line = 0;
		return pp_fake_ingame(btn, pressed);
	}
	if (!strcmp(b, "run")) { /* CMD: the rest of the line, as the menu's "run"; the game need not be up */
		const char *cmd = strstr(g_line, "run") + strlen("run");
		while (*cmd == ' ') cmd++;
		int rc = system(cmd);
		if (rc != 0) {
			fprintf(stderr, "script: ingame run %s: exit status %d\n", cmd, rc);
			exit(70);
		}
		g_have_line = 0;
		return pp_fake_ingame(btn, pressed);
	}
	if (!game_up()) return 0; /* the line stays for the next turn */
	if (!strcmp(b, "snap")) {
		snprintf(g_ingame_snap, sizeof g_ingame_snap, "%s", c);
		g_have_line = 0;
		return 0;
	}
	if (!strcmp(b, "waitswitcher")) {
		if (!pp_sw_settled() || pp_sw_exit_running()) return 0;
		g_have_line = 0;
		return 0;
	}
	if (!strcmp(b, "jack")) { /* the game loop reads the jack's node: its event, as in the menu */
		fake_jack(atoi(c) != 0);
		g_have_line = 0;
		return 0;
	}
	if (!strcmp(b, "card")) {
		pp_gc_fake_event();
		g_have_line = 0;
		return 0;
	}
	if (!strcmp(b, "hdmi")) { /* the game loop watches the events too */
		char q[16] = "";
		sscanf(g_line, "%*s %*s %*s %15s", q);
		if (!strcmp(q, "quiet")) pp_hdmi_fake_status(atoi(c) != 0);
		else pp_hdmi_fake_event(atoi(c) != 0);
		g_have_line = 0;
		return 0;
	}
	if (!strcmp(b, "probe")) {
		pp_hdmi_fake_probe();
		g_have_line = 0;
		return 0;
	}
	if (!strcmp(b, "hpd")) {
		pp_hdmi_fake_hpd(atoi(c) != 0);
		g_have_line = 0;
		return 0;
	}
	if (!strcmp(b, "lid")) { /* the game loop reads the lid's node: its event, as in the menu; lid lines in a row come together */
		fake_lid_set(atoi(c) != 0);
		g_have_line = 0;
		return pp_fake_ingame(btn, pressed);
	}
	*btn = lookup(c);
	*pressed = !strcmp(b, "down");
	g_held[*btn] = *pressed;
	g_have_line = 0;
	return 1;
}

/* The input.h calls, with no devices. */
static int g_watching; /* pp_input_watching: decided once at the open, as input_evdev.c's */
int pp_input_watching(void) { return g_watching; }
int pp_input_open(void)
{
	g_watching = pp_input_hotplug();
	const char *j = getenv("PP_FAKE_JACK");
	if (j) fake_jack(atoi(j) != 0);
	return 0;
}
int pp_input_fds(int *out, int max, int while_game) { (void)out; (void)max; (void)while_game; return 0; }
int pp_input_read(int fd, struct pp_key_event *out, int max) { (void)fd; (void)out; (void)max; return 0; }
void pp_input_ended(int fd) { (void)fd; }
void pp_input_game_watch(enum pp_btn hold, enum pp_btn press, enum pp_btn own_press) { (void)hold; (void)press; (void)own_press; }
int pp_input_grab(int on)
{
	static int held;
	if (on != held) pp_log("host input_grab on=%d", on);
	held = on;
	return 1;
}
int pp_input_is_held(enum pp_btn b) { return g_held[b]; }
/* What a fake wake left in the queue: platform_host.c's pp_sleep. */
void pp_fake_queue_power(void) { g_queued_power = 1; }
static int g_jack_after_sleep = -1;
void pp_fake_sleep_events(int lid)
{
	if (lid >= 0) fake_lid_set(lid);
	const char *j = getenv("PP_FAKE_JACK_SLEEP");
	if (j) g_jack_after_sleep = atoi(j) != 0;
}
int pp_input_flush_saw(enum pp_btn b)
{
	int saw = b == B_POWER && g_queued_power;
	g_queued_power = 0;
	g_flushes++;
	if (pp_cap.lid) { /* as input_evdev.c's flush */
		lid_look();
		for (int i = 0; i < g_lid_qn; i++) pp_lid_dropped(g_lid_q[i]);
		g_lid_qn = 0;
		pp_lid_read();
	}
	if (g_jack_after_sleep >= 0) { /* the flush asks the jack, as input_evdev.c's jack_ask */
		if (g_fake_jack >= 0) fake_jack(g_jack_after_sleep);
		g_jack_after_sleep = -1;
	}
	return saw;
}
void pp_input_flush(void) { pp_input_flush_saw(BTN_NONE_); }
int pp_lid_read(void)
{
	int v = fake_lid_file();
	if (fake_lid_path()) g_lid_seen = v;
	return v;
}
int pp_lid_state(void) { return fake_lid_path() ? pp_lid_read() : -1; }
int pp_input_lid_closed(void) { return fake_lid_file(); }
int pp_input_lid_event(void)
{
	if (!g_lid_qn) lid_look();
	if (!g_lid_qn) return -1;
	int v = g_lid_q[0];
	memmove(g_lid_q, g_lid_q + 1, (size_t)(--g_lid_qn) * sizeof g_lid_q[0]);
	return v;
}
