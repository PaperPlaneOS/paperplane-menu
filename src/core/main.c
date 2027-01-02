/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: start, main loop, game launch.
 *
 * Order on purpose: the first frame goes out before anything reads the card. Scrolling only
 * touches memory: the worker thread does every read from the card, the status thread reads
 * the battery, and a folder that isn't in memory yet shows "Reading..." while the keys stay
 * live. */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "battery.h"
#include "carousel.h"
#include "device_facts.h"
#include "display.h"
#include "cjk.h"
#include "draw.h"
#include "files_screen.h"
#include "gfx_rows.h"
#include "idle.h"
#include "themes_dir.h"
#include "hotkeys.h"
#include "input.h"
#include "input_test.h"
#include "kernel_file.h"
#include "lang.h"
#include "layout.h"
#include "gameinfo.h"
#include "media.h"
#include "preview.h"
#include "covers.h"
#include "shelf.h"
#include "shelfv.h"
#include "netapps.h"
#include "openzoom.h"
#include "game_fork.h"
#include "game_stop.h"
#include "netapps_screen.h"
#include "platform.h"
#include "wifi.h"
#include "wifi_hook.h"
#include "xfer_screen.h"
#include "scraper.h"
#include "cheevos.h"
#include "cheevos_screen.h"
#include "scraper_screen.h"
#include "update_screen.h"
#include "version.h"
#include "wifi_screen.h"
#include "ra_config.h"
#include "resume.h"
#include "recent.h"
#include "saves_layout.h"
#include "save_fetch.h"
#include "save_note.h"
#include "screensaver.h"
#include "switcher.h"
#include "listing.h"
#include "settings.h"
#include "testlog.h"
#include "tz.h"
#include "ui.h"
#include "uisound.h"
#include "vsync.h"
#include "worker.h"
#include "readahead.h"
#include "pico8.h"
#include "pico8_screen.h"
#include "ports.h"
#include "psp_sa.h"
#include "emulators.h"
#include "emu_pick.h"
#include "drm_abi.h"
#include "hdmi.h"
#include "sleep_h700.h" /* the H700's rtc1 alarm, and the RG SP's test-only record and loop (chip.h) */
#ifdef PP_SHADER_CACHE_DIR
#define SC_ENV 1 /* one more variable for RetroArch: the shader cache's folder (game_environment) */
#else
#define SC_ENV 0
#endif

#ifdef PP_HOST
#include "input_fake.h"
#endif
#include "bt.h"
#include "bt_screen.h"

/* What differs between the chips here is the chip's table (chip.h), read at run time: a wake in a game the light
 * first, then the sound's set-up (game_wake_light_first 1: the H700), or the sound first, then the light (0: the
 * RK3326); Power off delay's alarm on rtc1 (wake_alarm_rtc1); the RG SP's test-only sleep record and loop
 * (sleep_tests), which need both of those (tests/unit/chip_test.c). */

#define OSD_MS 1500
#define SETTINGS_DEBOUNCE_MS 1500
#define FIRST_FLUSH_DELAY_MS 2000
#define REPEAT_FIRST_MS 280
#define REPEAT_MS 70
#define REPEAT_FAST_AFTER_MS 1200
#define REPEAT_FAST_MS 28
/* The volume keys' own repeat while held in the menu (volume, or brightness with F or Menu), on every device: the
 * first step VOL_REPEAT_FIRST_MS after the press, then one every VOL_REPEAT_MS, with no speed-up, each counted from
 * when the last step was made. So 8 -> 0 takes about 1.45 s and the whole range (20 steps) about 3.3 s; the
 * repeat above is much faster. Every other key
 * keeps the repeat above. The kernel's own repeats (value 2) never step anything (input_evdev.c). In a game a held
 * volume key repeats the same way (game_volume_key, before run_game). */
#define VOL_REPEAT_FIRST_MS 400
#define VOL_REPEAT_MS 150
static int vol_key(enum pp_btn b) { return b == B_VOLUP || b == B_VOLDOWN; }
#define POWER_HOLD_IN_GAME_MS 1000
#define POWER_HOLD_MENU_MS 1000      /* a tap sleeps, a hold is the power action */
#define IGNORE_POWER_AFTER_WAKE_MS 700
/* Asked to stop (SIGTERM: Power held, the power-off alarm, or PaperPlane powering off),
 * RetroArch closes as after F+Start: auto save state if turned on, the game's save, then exit
 * (drm_ctx check_window, RUNLOOP_TIME_TO_EXIT, retroarch_main_quit). A second
 * SIGTERM would make it exit(1) at once without saving, so it gets one; after this long it is
 * killed, so that a hung RetroArch cannot hang the device. */
#define KILL_AFTER_MS 5000
/* Resume into game: a stop that saves a resume state gets longer, so that a big state on a slow
 * card is not killed half written (a Dreamcast state is about 27 MB before compression). The game
 * switcher's exit save (g_sw_save) gets the same. */
#define KILL_AFTER_RESUME_MS 20000

/* PICO-8's own program (pico8.h) is gone about 0.2 s after Quit game's hotkey asks it to close: killed after this. */
#define KILL_P8_MS 1000

#define EXIT_CANNOT_START 78 /* FRONTEND_CANNOT_START in PaperPlane's common.sh */

extern char **environ;

static struct pp_display *g_display;
static pp_px *g_prev; /* the frame last copied to the panel: pp_screen's size, allocated in main */
static int g_prev_valid;
static int g_rot180 = 1; /* the chip's built-in mounting (chip.h rot180), set in main once the chip is found */
static int g_no_handover;
static int g_dev; /* pp_dev=1: cores and libraries may also come from GAMES/PaperPlane/dev */
static char g_display_word[16];

static int g_wake[2], g_sig[2];
static volatile sig_atomic_t g_got_term;

static struct pp_settings g_set;
static int g_settings_loaded;
static int g_kms_early; /* the early hand-over was tried (PP_KMS_EARLY) */
static uint64_t g_settings_due, g_osd_until;
static uint64_t g_flush_due, g_clock_due = UINT64_MAX;
#define LIVELOG_FLUSH_MS 2000

static struct pp_idle g_idle;
static uint64_t g_power_down_at;       /* when Power went down in the menu */
static uint64_t g_ignore_power_until;  /* the press that woke the device */
static int g_poweroff_after_game;      /* the game is being stopped to power off: a Power hold, or the power-off alarm */
static const char *g_poweroff_reason = "asleep"; /* power_off's reason then: hold, or asleep (the alarm) */
/* Resume into game (resume.h). */
static const struct pp_launch_req *g_game_req; /* the game run_game runs; NULL: none, or RetroArch's own menu */
static int g_resume_asked;      /* this stop asked RetroArch for the resume state (stop_to_power_off) */
static int g_resume_launch;     /* run_game: the resume boot's launch (resume_launch) */
static char g_resume_load[4200]; /* PP_RESUME_LOAD=<state> for that launch (game_environment), or "" */
/* This launch starts the game from its start (Y on a game list or on Recent games, a game whose exit save did not
 * load: launch_from_state, one with a newer in-game save: newer_save): no state loaded. RetroArch loads none unasked
 * (retroarch.cfg's savestate_auto_load is off); standalone PPSSPP gets PP_FRESH_START=1, which skips its own auto load
 * of the newest numbered state (run-ppsspp.sh, PaperPlane's ppsspp-standalone patch 0013). Kept for a relaunch after
 * an output change (switch_relaunch), which runs inside the launch. */
static int g_fresh_start;
/* Recent games (switcher.h, recent.h). g_sw_save: this launch saves at its exit, RetroArch's
 * 0008-game-switcher.patch, by PP_SWITCHER_FRAME and PP_SWITCHER_LABEL in its environment (switcher_prepare).
 * g_sw_resume: a launch from Recent games with the game's state (PP_RESUME_LOAD), behind the Resuming screen over
 * g_sw_pic. g_last_rc: the last game's exit code. */
static int g_sw_save, g_sw_resume, g_last_rc;
static char g_sw_frame[40], g_sw_frame_env[760], g_sw_label_env[400];
static const struct pp_resume_screen *g_sw_pic;
/* The way into this launch's game (switcher.h pp_sw_exit_*): 1 the zoom (A on Recent games), 2 the fade (Y on Recent
 * games, or a launch from a list: g_launch_fade), drawn by run_game's loop while the game starts (switcher_exit_tick); 0
 * none. g_sw_key_ms: when the key was pressed. g_swx: its frames, the frame after it drawn, the label (the Resuming box,
 * or the Starting screen after a fade) started, the label's frames. g_press_ms: when the last key was pressed
 * (handle_press), 0 once a launch has taken it. */
static int g_sw_exit, g_launch_fade;
/* The Shelf's launch motion drawn before the fade (shelfv.h SHF_LAUNCH_INSERT, _ZOOM), 0 none: its name in the launch's
 * line, for comparing launch-to-first-frame with and without it. */
static int g_launch_motion;
/* While a launch's motion and its fade are drawn, the menu's thread runs at this nice value, so that a CPU the game's
 * start wants goes to the game first; back to 0 when the fade ends. */
#define LAUNCH_NICE 10
static int g_launch_niced;
static uint64_t g_sw_key_ms, g_press_ms;
/* g_launch_slow: the fade is a cross-fade into the Starting screen, drawn whole at its end (a system whose games are
 * slow to start, PP_SYS_F_SLOW_START), not black with the Starting screen a second after the key. */
static int g_launch_slow;
/* RetroArch's game fades in from black over its first PP_GAME_FADE_IN_MS (patch 0010, PP_FADE_IN_MS in its
 * environment) after a start that ended in black: a fade or the Starting screen, never the Resuming screen, whose
 * picture goes on into the game's. It hides the blank frames many cores show first (the GBA's white, the NES's and the
 * PC Engine's grey). The brightness rises as the square of the time, so those first frames stay nearly black. */
#define PP_GAME_FADE_IN_MS "250"
static int g_fade_in;
static struct { int frames, after, label, box, held; } g_swx; /* held: over, but for the game that starts next (g_next) */

/* A or Y on Recent games: the game it starts (switcher_pick, switcher_start). */
struct sw_launch {
	struct pp_launch_req req;
	struct pp_recent_entry e;
	struct pp_resume_screen pic; /* its last frame, freed after the game; px NULL for none */
	int from_start;              /* no state at all: Y, or A with a newer in-game save */
	const char *why;             /* why it starts from its start; NULL: from its exit save */
};
/* Recent games in a game (Settings > Hotkeys, Switch game): before run_game. */
static void quick_close_now(pid_t pid, uint64_t *kill_at, const char *how);
static int quick_paused(void);
static void quick_slept(void);

/* A port (ports.h) runs in its own process group, the pid its id: a stop or kill goes to the whole group
 * (bash, gptokeyb, the game). RetroArch: its one pid, as before. A port has no resume state: a Power hold
 * leaves it for the menu, and a plug or unplug only stops it (the output changes in the menu). */
static pid_t g_game_group;
static void game_signal(pid_t pid, int sig) { kill(g_game_group ? -g_game_group : pid, sig); }
#define REQ_IS_PORT(r) ((r) && ((r)->sys->flags & PP_SYS_F_PORTS))
/* What runs the game (emulators.h), set by run_game for the launch. A PSP game in standalone PPSSPP (psp_sa.h) has its own
 * process group as a port, and is saved, resumed and moved between the panel and the TV as a RetroArch game (the same
 * requests and results). g_load_emu: what a launch from a state (g_resume_load) runs in whatever the setting, the
 * emulator that wrote it (resume_launch, launch_from_state), or a game started again after a switch of output, the one
 * it ran in (switch_relaunch). */
static const struct pp_emulator *g_game_emu, *g_load_emu;
/* A PICO-8 game or Splore in PICO-8's own program (pico8.h), set by run_game for the launch: its own process group as a
 * port, and as a port no state: a Power hold leaves it for the menu, a plug or unplug only stops it. */
static int g_game_p8;
#define REQ_NO_STATE(r) (REQ_IS_PORT(r) || ((r) && g_game_p8))
/* The test-only sleep loop's words (sleep_h700.h; nothing of it without them): the loop's rounds
 * (pp_sleeploop, 0 off) and the gap between rounds (pp_sleeploop_gap, ms; 0: the cycle g_loop_gaps). */
static int g_sleeploop_n, g_sleeploop_gap;
static int g_sleep_after_files;        /* a Power tap during a Files copy or delete: sleep when it ends */
/* A Power tap or a lid close on the charger that only turned the screen off (the charger rule, charger_keeps_awake):
 * 1 until the screen comes on; the charger pulled meanwhile sleeps at once (g_unplugged, the main loop). */
static int g_sleep_at_unplug;
static int g_unplugged; /* take_battery saw the charger go */
static struct pp_battery g_bat;
static unsigned g_kms_mhz;
static uint64_t g_last_game_exit; /* 0: no game yet this boot (the GPU module's line, PP_GPU_MODULES) */
static int g_tv; /* the menu's output is the TV (hdmi.h; the HDMI block below) */
/* Where the sound goes (sound_route): the previews, the button sounds, and the games launched now. SND_DEVICE: the
 * device's own (the speaker, or the headphone jack by its own rule); SND_TV: the TV's card; SND_BT: a Bluetooth audio
 * device, through the loopback card PaperPlane's relay reads (bt.h pp_bt_sound_card). g_snd_card: the card, -1 on the
 * device. */
enum { SND_DEVICE, SND_TV, SND_BT };
static int g_snd_out = SND_DEVICE, g_snd_card = -1;

static enum pp_btn g_repeat_btn;
static uint64_t g_repeat_next, g_repeat_since;
static int g_first_key_done;
/* Copies to the panel may wait for the blank (vsync_take): set at the first key, or when the screensaver starts before
 * any key (its clips play full screen, so it needs the wait as much as any moving frame). */
static int g_vsync_ok;
/* Key event read to the frame in scanout memory: what the player's thumb is waiting for. */
static uint64_t g_lat_max;
static unsigned g_lat_count;
static int g_lat_skip; /* that key started a game, a sleep, or woke the screen or the device:
                          not a screen update */
static unsigned g_lat_excluded; /* keys left out for that, since the last key_to_screen line */

#ifdef PP_HOST
/* Host tests only: idle timeouts in milliseconds instead of seconds, so that a test does not
 * wait minutes. PP_IDLE_MS_PER_S=10 makes "after 1 min" 600 ms.
 * PP_FAKE_IDLE=1 instead: the idle clock stands still but for the script's "idle S" lines (input_fake.c), each
 * moving it on S seconds, so the timers fire at the script's word and never because the host was slow. */
static uint64_t g_fake_idle = 1000000;
static int fake_idle(void)
{
	static int on = -1;
	if (on < 0) on = getenv("PP_FAKE_IDLE") != NULL;
	return on;
}
void pp_host_idle_advance(unsigned s) { g_fake_idle += (uint64_t)s * 1000u; }
static uint64_t idle_now(void)
{
	static long scale = -1;
	if (fake_idle()) return g_fake_idle;
	if (scale < 0) scale = atol(pp_env("PP_IDLE_MS_PER_S", "1000"));
	if (scale <= 0) scale = 1000;
	return pp_now_ms() * 1000u / (uint64_t)scale;
}
/* An idle time (idle.h's clock) as the menu's: due now (0) or never on the scripted clock. */
static uint64_t idle_to_ms(uint64_t idle_units)
{
	if (fake_idle()) return idle_units <= g_fake_idle ? 0 : UINT64_MAX;
	long scale = atol(pp_env("PP_IDLE_MS_PER_S", "1000"));
	if (scale <= 0) scale = 1000;
	return idle_units == UINT64_MAX ? UINT64_MAX : idle_units * (uint64_t)scale / 1000u + 1;
}
/* A length of idle time as the menu's milliseconds (never on the scripted clock: only the script moves it). */
static uint64_t idle_span_ms(uint64_t idle_units)
{
	if (fake_idle()) return UINT64_MAX / 2;
	long scale = atol(pp_env("PP_IDLE_MS_PER_S", "1000"));
	if (scale <= 0) scale = 1000;
	return idle_units * (uint64_t)scale / 1000u + 1;
}
#else
static uint64_t idle_now(void) { return pp_now_ms(); }
static uint64_t idle_to_ms(uint64_t t) { return t; }
static uint64_t idle_span_ms(uint64_t t) { return t; }
#endif

/* The key_to_screen line, with the count of keys left out at the end (excluded=): a sleep's key (the Power
 * tap, whose time spans the Wi-Fi stop and the suspend), the waking Power, a key
 * that only turned the screen on, a game's launch. */
static void log_latency(const char *when)
{
	if (!g_lat_count) { g_lat_excluded = 0; return; }
	pp_log_event("key_to_screen", "max_ms=%llu keys=%u at=%s excluded=%u", (unsigned long long)g_lat_max, g_lat_count,
	             when, g_lat_excluded);
	g_lat_max = 0;
	g_lat_count = 0;
	g_lat_excluded = 0;
}

static void present(void)
{
	const struct pp_scanout *s = pp_display_scanout(g_display);
	const int W = pp_screen.w, H = pp_screen.h;
	if (!g_prev_valid) {
		pp_blit(s, pp_frame, 0, H);
		memcpy(g_prev, pp_frame, (size_t)W * (size_t)H * sizeof(pp_px));
		g_prev_valid = 1;
		return;
	}
	/* Comparing rows in normal memory costs less than writing them to scanout memory,
	 * and a small change makes a small write, which tears less. */
	for (int y = 0; y < H;) {
		const size_t row = (size_t)W * sizeof(pp_px);
		if (!memcmp(&pp_frame[(size_t)y * W], &g_prev[(size_t)y * W], row)) { y++; continue; }
		int end = y + 1;
		while (end < H && memcmp(&pp_frame[(size_t)end * W], &g_prev[(size_t)end * W], row))
			end++;
		pp_blit(s, pp_frame, y, end);
		memcpy(&g_prev[(size_t)y * W], &pp_frame[(size_t)y * W], (size_t)(end - y) * row);
		y = end;
	}
}

/* Art Book Next and Recent games (ui.h pp_ui_animating): while the carousel moves, a picture fades in or the
 * switcher's row slides, a frame is due 16.667 ms after the last one started (or at once where that has passed), and each is
 * one whole copy to the panel (gfx_rows.h pp_blit_full: every row changes, so no row compare); the next
 * still frame copies the whole screen again. A test boot logs each run of such frames once it ends:
 * moves (0: a fade-in only), frames, frames a second, the drawing's and the copy's milliseconds (switcher_anim for
 * the switcher's, artbook_anim and artbook_fadein for Art Book Next's, shelf_anim for the Shelf's, flip_anim for Flip's,
 * followed by flip_frames: each frame's drawing, us).
 * With the panel's vertical blank (vsync.h, below) a moving frame is due at once after the last one's
 * copy, and waits for the blank after that copy's: one frame each refresh, timed by the panel. */
static struct {
	unsigned frames;
	uint64_t draw_sum, draw_max, copy_sum, copy_max, first, last;
	int open, close;
	char sys[32]; /* the Shelf's system folder at the run's first frame (its lines: whose list) */
} g_anim;
/* A Shelf's opening zoom or its exit (test boots): each frame's drawing, us, for the run's frames line. */
#define ANIM_EACH 64
static unsigned g_anim_each[ANIM_EACH];
static uint64_t g_next_frame_us;
/* A gap this long between moving frames ends a run (the frames came from different moves). */
#define ANIM_GAP_US 100000

static uint64_t mono_us(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

/* The panel's vertical blank (vsync.h): every copy to the panel after the first key or the screensaver's start
 * (g_vsync_ok) waits for it, then writes the rows in the order the panel scans them, ahead of the scan. Not before
 * either (the start's frames go at once: no boot-time cost), not for the first frame after the display opened or came
 * back, nor for "Starting" before a game (g_vsync_skip), nor a second time in one pass of the main loop (a clip frame
 * and a scrolling name together), nor with the screen off. Where there is no blank to wait for (the ioctl fails),
 * copies go at once.
 * Any copy waits for the next blank, but a moving frame right after a moving frame's copy follows that
 * copy's blank: it waits for the one after it, or goes at once if that has passed by less than a quarter
 * of a refresh (a frame that took 15 ms is shown a little late, not a whole refresh late: no fall to half
 * the rate); later than that, it waits for the next. */
static struct pp_vblank g_vbl;   /* the blank the last copy waited for */
static int g_vbl_valid;
static uint64_t g_vbl_period_us = 16667; /* measured between blanks; a refresh until then */
static int g_vsync_pass;         /* a wait in this pass of the main loop */
static int g_vsync_skip;         /* the next copy goes at once */
static int g_vsync_in_game;      /* a game runs: waits only on the card opened before it (never an open then) */
/* A test boot's summary of the copies, one line a second at most while they come (vsync_log). */
static struct {
	unsigned copies, late, repeats, nowait;
	uint64_t first, wait_sum, wait_max, start_max, copy_sum, copy_max, end_max, rows_sum, rows_max;
} g_vs;

/* Whether this copy waits for a blank (consumes g_vsync_skip). */
static int vsync_take(void)
{
	int skip = g_vsync_skip;
	g_vsync_skip = 0;
	if (skip || !g_vsync_ok || !g_display || g_idle.screen_off) return 0;
	if (g_vsync_in_game && !pp_vsync_is_open()) return 0;
	if (g_vsync_pass) {
		g_vs.nowait++;
		return 0;
	}
	return 1;
}

/* Waits for the blank (above); 1 when the copy that follows now is in step with one. *vbl_at: its time.
 * moving: a moving frame (redraw_moving), which may follow the last one's blank. */
static int g_vbl_moving; /* g_vbl was a moving frame's */
static int vsync_wait_now(uint64_t *vbl_at, int moving)
{
	g_vsync_pass = 1;
	uint64_t t0 = mono_us();
	int follow = moving && g_vbl_moving && g_vbl_valid && t0 < g_vbl.at_us + 2 * g_vbl_period_us;
	struct pp_vblank got;
	int rc = pp_vsync_wait(follow ? &g_vbl : NULL, &got);
	const char *opened = pp_vsync_opened();
	if (opened && pp_diag_or_test()) pp_log_event("vsync_open", "%s", opened);
	if (rc < 0) {
		g_vbl_valid = 0;
		g_vs.nowait++;
		return 0;
	}
	int late = got.at_us < t0; /* that blank came before the wait began */
	if (late && mono_us() > got.at_us + g_vbl_period_us / 4) {
		/* Too far into the scan: the next blank. */
		g_vs.repeats++;
		late = 0;
		if (pp_vsync_wait(NULL, &got) < 0) {
			g_vbl_valid = 0;
			g_vs.nowait++;
			return 0;
		}
	}
	if (g_vbl_valid && got.seq != g_vbl.seq && got.at_us > g_vbl.at_us) {
		uint64_t p = (got.at_us - g_vbl.at_us) / (got.seq - g_vbl.seq);
		if (p >= 8000 && p <= 50000) g_vbl_period_us = p;
	}
	g_vbl = got;
	g_vbl_valid = 1;
	g_vbl_moving = moving;
	uint64_t w = mono_us() - t0;
	if (!g_vs.copies) g_vs.first = t0;
	g_vs.copies++;
	g_vs.late += (unsigned)late;
	g_vs.wait_sum += w;
	if (w > g_vs.wait_max) g_vs.wait_max = w;
	*vbl_at = got.at_us;
	return 1;
}

/* The summary line, on a test boot: copies in step with a blank, of them late (after a passed blank),
 * repeats (one refresh shown twice), presents after the first key that went without a wait, the waits, the
 * copies' start and end after their blank, their length, the rows copied, the refresh. */
static void vsync_log(void)
{
	if (!g_vs.copies && !g_vs.nowait) return;
	if (pp_testlog) {
		unsigned n = g_vs.copies ? g_vs.copies : 1;
		pp_log_event("vsync_present",
		             "copies=%u late=%u repeats=%u nowait=%u wait_avg_ms=%.2f wait_max_ms=%.2f start_max_ms=%.2f copy_avg_ms=%.2f "
		             "copy_max_ms=%.2f end_max_ms=%.2f rows_avg=%llu rows_max=%llu refresh_ms=%.2f",
		             g_vs.copies, g_vs.late, g_vs.repeats, g_vs.nowait, g_vs.wait_sum / 1000.0 / n, g_vs.wait_max / 1000.0,
		             g_vs.start_max / 1000.0, g_vs.copy_sum / 1000.0 / n, g_vs.copy_max / 1000.0, g_vs.end_max / 1000.0,
		             (unsigned long long)(g_vs.rows_sum / n), (unsigned long long)g_vs.rows_max, g_vbl_period_us / 1000.0);
	}
	memset(&g_vs, 0, sizeof g_vs);
}

/* After a copy that waited: its numbers, and the line once a second. */
static void vsync_copied(uint64_t vbl_at, uint64_t t_start, uint64_t t_end, int rows)
{
	uint64_t start = t_start > vbl_at ? t_start - vbl_at : 0, end = t_end > vbl_at ? t_end - vbl_at : 0, c = t_end - t_start;
	if (start > g_vs.start_max) g_vs.start_max = start;
	if (end > g_vs.end_max) g_vs.end_max = end;
	g_vs.copy_sum += c;
	if (c > g_vs.copy_max) g_vs.copy_max = c;
	g_vs.rows_sum += (uint64_t)rows;
	if ((uint64_t)rows > g_vs.rows_max) g_vs.rows_max = (uint64_t)rows;
	if (t_end - g_vs.first >= 1000000) vsync_log();
}

/* Before a game: the card closed (vsync.h), and no blank to follow afterwards. */
static void vsync_stop(void)
{
	vsync_log();
	pp_vsync_close();
	g_vbl_valid = 0;
}

/* A frame after the first (present() above draws the first, and stays as it was): with a wait for the
 * blank (vsync_take), the rows that changed, found before the wait (none: no wait), copied in the order
 * the panel scans its memory, row 0 first, which is the frame's last row on a panel mounted upside down
 * (blit.c); pp_blit writes each run's memory rows in that order too. Without a wait, present(). */
static void present_frame(void)
{
	if (!vsync_take()) {
		present();
		return;
	}
	const struct pp_scanout *s = pp_display_scanout(g_display);
	const int W = pp_screen.w, H = pp_screen.h;
	const size_t row = (size_t)W * sizeof(pp_px);
	uint64_t vbl_at = 0;
	if (!g_prev_valid) {
		int synced = vsync_wait_now(&vbl_at, 0);
		uint64_t t = mono_us();
		present(); /* the whole frame: memory rows 0 to H-1 */
		if (synced) vsync_copied(vbl_at, t, mono_us(), H);
		return;
	}
#define SAME(y) (!memcmp(&pp_frame[(size_t)(y) * W], &g_prev[(size_t)(y) * W], row))
	int lo = 0, hi = H;
	while (lo < H && SAME(lo)) lo++;
	if (lo == H) return;
	while (SAME(hi - 1)) hi--;
	int synced = vsync_wait_now(&vbl_at, 0), rows = 0;
	uint64_t t = mono_us();
	if (s->turn) { /* changed rows are memory columns, so copy the band in one pass in scan order */
		pp_blit(s, pp_frame, lo, hi);
		memcpy(&g_prev[(size_t)lo * W], &pp_frame[(size_t)lo * W], (size_t)(hi - lo) * row);
		if (synced) vsync_copied(vbl_at, t, mono_us(), hi - lo);
		return;
	}
	for (int i = 0; i < hi - lo;) {
		int y = s->rot180 ? hi - 1 - i : lo + i; /* the next row in scan order */
		if (SAME(y)) { i++; continue; }
		int n = 1;
		while (i + n < hi - lo && !SAME(s->rot180 ? y - n : y + n)) n++;
		int y0 = s->rot180 ? y - n + 1 : y;
		pp_blit(s, pp_frame, y0, y0 + n);
		memcpy(&g_prev[(size_t)y0 * W], &pp_frame[(size_t)y0 * W], (size_t)n * row);
		rows += n;
		i += n;
	}
#undef SAME
	if (synced) vsync_copied(vbl_at, t, mono_us(), rows);
}

/* The run of moving frames is over: its line on a test boot (from its first frame's start to its last
 * frame's end, so idle time never counts), and a new run next. */
static void anim_end(void)
{
	if (!g_anim.frames) return;
	vsync_log(); /* the copies' line for the run, before its own */
	int sw = pp_sw_anim_moves(), moves = pp_ui_anim_moves(); /* Recent games' slides, or Art Book Next's moves */
	int ex = pp_sw_exit_kind(); /* or the way out of Recent games (one move) */
	const int shelf = pp_ui_shelf_anim_moves(); /* or the Shelf's moves (-1: not on show) */
	if (shelf >= 0 && !sw && !ex) moves = shelf;
	if (pp_testlog) {
		/* The home's per-system background faded in this run's frames (carousel.h): how many mixed, their time. */
		unsigned bg_frames;
		double bg_avg, bg_max;
		const char *bg_sys;
		char bg[96] = "";
		cr_bg_fade_stats(&bg_frames, &bg_avg, &bg_max, &bg_sys);
		if (bg_frames)
			snprintf(bg, sizeof bg, " bg_fade=%u bg_mix_avg_ms=%.2f bg_mix_max_ms=%.2f%s%s", bg_frames, bg_avg, bg_max,
			         g_anim.sys[0] ? "" : " sys=", g_anim.sys[0] ? "" : bg_sys);
		double wall_ms = (double)(g_anim.last - g_anim.first) / 1000.0;
		const int flip = shelf >= 0 && !ex && !sw && !g_anim.open && !g_anim.close && pp_ui_shelf_flip();
		const int zoom = !ex && !sw && (g_anim.open || g_anim.close);
		char stand[160] = "";
		if (flip) shelf_flip_counts(stand, sizeof stand); /* its carts drawn as stand-ins, left out, as quick faces */
		pp_log_event(ex == 1 ? (g_swx.label ? "switcher_box" : "switcher_zoom") : ex == 2 ? (g_launch_fade ? "launch_anim" : "switcher_fade") : sw ? "switcher_anim"
		             : g_anim.open ? "open_anim" : g_anim.close ? "close_anim" : flip ? "flip_anim" : shelf >= 0 ? "shelf_anim"
		             : moves ? "artbook_anim" : "artbook_fadein",
		             "moves=%d frames=%u fps=%.1f wall_ms=%.0f draw_avg_ms=%.2f draw_max_ms=%.2f copy_avg_ms=%.2f copy_max_ms=%.2f%s%s%s%s", ex ? 1 : sw ? sw : moves,
		             g_anim.frames, wall_ms > 0 ? g_anim.frames * 1000.0 / wall_ms : 0, wall_ms, g_anim.draw_sum / 1000.0 / g_anim.frames,
		             g_anim.draw_max / 1000.0, g_anim.copy_sum / 1000.0 / g_anim.frames, g_anim.copy_max / 1000.0,
		             stand, g_anim.sys[0] ? " sys=" : "", g_anim.sys, bg);
		if (zoom || flip) { /* each frame's drawing in the order drawn, us */
			char each[ANIM_EACH * 8] = "";
			size_t at = 0;
			for (unsigned i = 0; i < g_anim.frames && i < ANIM_EACH && at + 8 < sizeof each; i++)
				at += (size_t)snprintf(each + at, sizeof each - at, "%s%u", i ? "," : "", g_anim_each[i]);
			pp_log_event(flip ? "flip_frames" : g_anim.open ? "open_frames" : "close_frames", "%s%s%sdraw_us=%s", g_anim.sys[0] ? "sys=" : "", g_anim.sys,
			             g_anim.sys[0] ? " " : "", each);
		}
	}
	memset(&g_anim, 0, sizeof g_anim);
}

static void redraw_moving(void)
{
	uint64_t t0 = mono_us();
	if (g_anim.frames && t0 - g_anim.last > ANIM_GAP_US) anim_end(); /* left open by an earlier stop */
	if (!g_anim.frames) {
		g_anim.first = t0;
		if (pp_testlog) snprintf(g_anim.sys, sizeof g_anim.sys, "%s", pp_ui_shelf_sys());
	}
	if (oz_open_running()) g_anim.open = 1; /* a Shelf's opening zoom: its run's line (open_anim) */
	else if (oz_close_running()) g_anim.close = 1; /* its exit (close_anim) */
	pp_ui_draw();
	int rx, ry, rw, rh;
	int part = pp_sw_exit_rect(&rx, &ry, &rw, &rh); /* a launch's motion frame: only that part changed */
	if (!part) part = oz_rect(&rx, &ry, &rw, &rh); /* a Shelf's opening zoom or its exit: the same */
	uint64_t t1 = mono_us(), vbl_at = 0;
	const int none = part && (rw <= 0 || rh <= 0); /* nothing changed: no copy */
	int synced = !none && vsync_take() && vsync_wait_now(&vbl_at, 1);
	uint64_t t1c = synced ? mono_us() : t1;
	if (part && !none) pp_blit_rect(pp_display_scanout(g_display), pp_frame, rx, ry, rx + rw, ry + rh);
	else if (!part) pp_blit_full(pp_display_scanout(g_display), pp_frame);
	g_prev_valid = 0;
	uint64_t t2 = mono_us(), d = t1 - t0, c = t2 - t1c;
	if (synced) vsync_copied(vbl_at, t1c, t2, part ? rh : pp_screen.h);
	/* In step with the blank: the next frame at once, its copy at the next blank. Otherwise 16.667 ms after
	 * this one started, as before. */
	g_next_frame_us = synced ? t2 : t0 + 16667;
	if (g_anim.frames < ANIM_EACH) g_anim_each[g_anim.frames] = (unsigned)d;
	g_anim.frames++;
	g_anim.draw_sum += d;
	g_anim.copy_sum += c;
	if (d > g_anim.draw_max) g_anim.draw_max = d;
	if (c > g_anim.copy_max) g_anim.copy_max = c;
	g_anim.last = t2;
	if (pp_ui_animating()) return;
	anim_end();
}

/* Test boots: a held key's repeats (a list scrolled by holding Down) and the frames they drew, drawing and copy each,
 * logged as key_hold when the key is let go. */
static struct {
	enum pp_btn btn;
	unsigned moves, frames;
	uint64_t sum_us, max_us, since;
	int due; /* a repeat's frame not yet drawn */
} g_hold;

static void hold_end(void)
{
	if (pp_testlog && g_hold.moves)
		pp_log_event("key_hold", "btn=%d moves=%u frames=%u frame_avg_us=%llu frame_max_us=%llu ms=%llu", (int)g_hold.btn,
		             g_hold.moves, g_hold.frames, (unsigned long long)(g_hold.frames ? g_hold.sum_us / g_hold.frames : 0),
		             (unsigned long long)g_hold.max_us, (unsigned long long)(pp_now_ms() - g_hold.since));
	memset(&g_hold, 0, sizeof g_hold);
}

static void redraw_now(void);
static int g_home_drawn; /* a frame with the systems known */

static void redraw(void)
{
	const uint64_t t0 = g_hold.due ? mono_us() : 0;
	redraw_now();
	if (!g_home_drawn) g_home_drawn = pp_ui_systems_known();
	if (!t0) return;
	const uint64_t d = mono_us() - t0;
	g_hold.due = 0;
	g_hold.frames++;
	g_hold.sum_us += d;
	if (d > g_hold.max_us) g_hold.max_us = d;
}

static void redraw_now(void)
{
	if (g_idle.saver) { /* the screensaver: the whole screen (screensaver.h) */
		anim_end();
		pp_saver_draw();
		present_frame();
		return;
	}
	if (pp_ui_animating()) {
		redraw_moving();
		return;
	}
	anim_end(); /* a run that stopped without its last moving frame (another screen, a sleep) ends here */
	pp_ui_draw();
	present_frame();
}

/* A new clip frame, with nothing else to change. Only the art area is drawn and copied to the
 * panel, so a clip costs about 270 KB of copying a frame, not the screen. After the blank, as
 * every copy (present_frame); pp_blit_rect writes memory rows in the scan's order. */
static void present_rect(int x, int y, int w, int h)
{
	uint64_t vbl_at = 0;
	int synced = vsync_take() && vsync_wait_now(&vbl_at, 0);
	uint64_t t = synced ? mono_us() : 0;
	pp_blit_rect(pp_display_scanout(g_display), pp_frame, x, y, x + w, y + h);
	if (synced) vsync_copied(vbl_at, t, mono_us(), h);
	for (int r = y; r < y + h; r++)
		memcpy(&g_prev[(size_t)r * pp_screen.w + x], &pp_frame[(size_t)r * pp_screen.w + x], (size_t)w * sizeof(pp_px));
}

static void present_art(void)
{
	int x, y, w, h;
	if (!g_prev_valid) { redraw(); return; }
	if (g_idle.saver) {
		pp_saver_draw_frame();
		pp_saver_rect(&x, &y, &w, &h);
	} else {
		pp_ui_art_rect(&x, &y, &w, &h);
		pp_ui_draw_art();
	}
	present_rect(x, y, w, h);
}

/* A cut name scrolling in its row, with nothing else to change. Only its text
 * area is drawn and copied to the panel. */
static void present_marquee(uint64_t now)
{
	int x, y, w, h;
	if (g_prev_valid && pp_marquee_step(now, &x, &y, &w, &h)) present_rect(x, y, w, h);
}

/* A synopsis scrolling (preview.h), or one just read, with nothing else to change: only its box is drawn and copied to
 * the panel. */
static void present_synopsis(uint64_t now, int arrived)
{
	int x, y, w, h;
	if (!g_prev_valid) return;
	if (arrived ? pp_ui_synopsis_in(&x, &y, &w, &h) : pv_syn_step(now, &x, &y, &w, &h)) present_rect(x, y, w, h);
}

/* What the art area wants, or the screensaver, from memory only. Nothing while the screen is off. */
static void media_sync(uint64_t now)
{
	static struct pp_media_want w;
	if (!atomic_load(&pp_startup.games_ready)) return; /* what is on show stays: its files are out of reach (gc_*) */
	if (g_idle.saver) pp_saver_want(&w, g_set.screensaver_sound);
	else pp_ui_media_want(&w);
	if (g_idle.screen_off || !g_display) w.active = 0;
	pp_media_want(&w, now);
	if (!g_idle.saver) pp_ui_info_want();
}

static void on_signal(int sig)
{
	char b = (char)sig;
	int saved = errno;
	if (sig == SIGTERM) g_got_term = 1;
	if (write(g_sig[1], &b, 1) < 0) { /* full: a wake-up is pending anyway */ }
	errno = saved;
}

#ifndef PP_HOST
/* A crash: the text console back first, so PaperPlane's restart messages and its text menu
 * show, then the default action, so start.sh still sees the signal. */
static void on_crash(int sig)
{
	pp_console_text_from_signal();
	raise(sig);
}
#endif

static int make_pipe(int p[2])
{
	if (pipe(p) < 0) return -1;
	for (int i = 0; i < 2; i++) {
		fcntl(p[i], F_SETFD, FD_CLOEXEC);
		fcntl(p[i], F_SETFL, O_NONBLOCK);
	}
	return 0;
}

static void drain(int fd)
{
	char buf[64];
	while (read(fd, buf, sizeof buf) > 0) { /* empty */ }
}

static void log_base_markers(void)
{
	char path[256], t[32];
	const char *run = pp_env("PAPERPLANE_RUN", "/run/paperplane");
	const char *names[2] = { "t2", "t3" };
	for (int i = 0; i < 2; i++) {
		snprintf(path, sizeof path, "%s/%s", run, names[i]);
		int fd = open(path, O_RDONLY | O_CLOEXEC);
		if (fd < 0) continue;
		ssize_t n = read(fd, t, sizeof t - 1);
		close(fd);
		if (n <= 0) continue;
		t[n] = 0;
		t[strcspn(t, "\n")] = 0;
		pp_log_event("base_marker", "%s=%s uptime_seconds", names[i], t);
	}
}

static void show_osd(const char *fmt, int value) __attribute__((format(printf, 1, 0)));
static void show_osd(const char *fmt, int value)
{
	char text[32];
	snprintf(text, sizeof text, fmt, value);
	pp_ui_set_osd(text, 0);
	g_osd_until = pp_now_ms() + OSD_MS;
}

static void settings_changed(void)
{
	/* Nothing is saved while the theme picker is up: a file written then would have a theme line (the default's), and
	 * the picker would not come back at the next start. A theme taken there saves everything (ui.h pp_ui_picker_on). */
	if (pp_ui_picker_on()) return;
	g_settings_due = pp_now_ms() + SETTINGS_DEBOUNCE_MS;
}

/* The clock in the title bar: local time in the time zone set in Settings. The RTC and the system
 * clock hold UTC; the zone's rule (tz.h) gives
 * the offset at this moment, daylight time included. No time zone file is read. Before the
 * clock has been set, the year is far off and no clock is shown. */
static void update_clock(void)
{
	char text[32] = "";
	struct timespec ts;
	struct tm tm;
	g_clock_due = UINT64_MAX;
	int got = clock_gettime(CLOCK_REALTIME, &ts) == 0;
#ifdef PP_HOST
	/* Host tests: a fixed time, so that frames compare equal across a minute boundary. */
	if (getenv("PP_FAKE_TIME")) { ts.tv_sec = atol(getenv("PP_FAKE_TIME")); ts.tv_nsec = 0; }
#endif
	if (g_set.clock != CLOCK_OFF && got) {
		time_t t = ts.tv_sec + (time_t)pp_zone_offset(g_set.time_zone, (long long)ts.tv_sec);
		if (gmtime_r(&t, &tm) && tm.tm_year + 1900 >= 2025) {
			if (g_set.clock == CLOCK_12)
				snprintf(text, sizeof text, tm.tm_hour < 12 ? T("%d:%02d am") : T("%d:%02d pm"),
				         tm.tm_hour % 12 ? tm.tm_hour % 12 : 12, tm.tm_min);
			else
				snprintf(text, sizeof text, "%02d:%02d", tm.tm_hour, tm.tm_min);
			g_clock_due = pp_now_ms() + (uint64_t)(60 - tm.tm_sec) * 1000u - (uint64_t)(ts.tv_nsec / 1000000) + 20;
		}
	}
	pp_ui_set_clock(text);
}

static void update_display_info(void)
{
	char text[96];
	/* The size, and the refresh rate rounded to a whole Hz where it is known. */
	unsigned mhz = pp_display_refresh_mhz(g_display);
	if (!mhz) mhz = g_kms_mhz;
	if (!(pp_on_h700())) {
		if (!mhz) mhz = pp_status_dt_refresh_mhz();
	}
	if (mhz)
		snprintf(text, sizeof text, "%dx%d, %u Hz", pp_screen.w, pp_screen.h, (mhz + 500) / 1000);
	else
		snprintf(text, sizeof text, "%dx%d", pp_screen.w, pp_screen.h);
	pp_ui_set_display_info(text);
}

/* The volume level of the output in force: the Bluetooth level while a Bluetooth audio device plays (settings.h
 * bt_volume), else the device's. Button sounds are off at 0 (pp_uisound_configure). */
static int volume_now(void) { return g_snd_out == SND_BT ? g_set.bt_volume : g_set.volume; }

/* The Bluetooth level is handed to PaperPlane's relay (ppbt-audio) in its run folder's file "volume", one line "N";
 * the relay sets the headphones' own volume from it and writes their own changes back into it. */
static const char *bt_volume_path(void)
{
	static char path[600];
	snprintf(path, sizeof path, "%s/volume", pp_env("PP_PPBT_AUDIO_RUN", "/run/ppbt-audio"));
	return path;
}

/* Before a step: a level the relay wrote (the headphones' own buttons) becomes the setting. tmpfs; a missing or bad
 * file changes nothing. */
static void bt_volume_read(void)
{
	char text[16], *end;
	int fd = open(bt_volume_path(), O_RDONLY | O_CLOEXEC);
	if (fd < 0) return;
	ssize_t got = read(fd, text, sizeof text - 1);
	close(fd);
	if (got <= 0) return;
	text[got] = 0;
	long v = strtol(text, &end, 10);
	if (end == text || (*end && *end != '\n') || v < 0 || v > PP_VOLUME_MAX || v == g_set.bt_volume) return;
	g_set.bt_volume = (int)v;
	settings_changed();
}

/* The level for the relay: written whole (a temporary file, then a rename), so that it never reads half a line. The
 * folder exists while the relay runs; a failure is ignored (no relay, no Bluetooth sound to set). */
static void bt_volume_write(void)
{
	char tmp[640], text[16];
	int n = snprintf(text, sizeof text, "%d\n", g_set.bt_volume);
	snprintf(tmp, sizeof tmp, "%s.tmp", bt_volume_path());
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0) return;
	int ok = write(fd, text, (size_t)n) == n;
	close(fd);
	if (!ok || rename(tmp, bt_volume_path()) != 0) unlink(tmp);
}

/* Both work during a game too: nothing on screen changes then, only the sound or the light. While a Bluetooth audio
 * device is the output the volume keys step its own level (the device's codec untouched), read back from the relay
 * first. */
static void volume_key(enum pp_btn b, int in_game)
{
	int dir = b == B_VOLUP ? 1 : -1;
	if (g_tv && pp_input_is_held(B_F)) return; /* on the TV the brightness keys do nothing, and no OSD */
	if (g_snd_out == SND_TV && !pp_input_is_held(B_F)) return; /* the TV's sound: its own volume is Proposed; none here */
	if (pp_input_is_held(B_F)) {
		pp_setting_step(&g_set, SET_BRIGHTNESS, dir);
		pp_brightness_set(g_set.brightness);
		if (!in_game) show_osd(T("Brightness %d"), g_set.brightness);
	} else if (g_snd_out == SND_BT) {
		bt_volume_read();
		pp_setting_step(&g_set, SET_VOLUME, dir); /* the Bluetooth level (pp_settings_volume_bt) */
		bt_volume_write();
		pp_uisound_configure(g_set.button_sounds, g_set.bt_volume);
		if (!in_game) show_osd(T("Vol %d"), g_set.bt_volume);
	} else {
		pp_setting_step(&g_set, SET_VOLUME, dir);
		pp_volume_set(g_set.volume);
		pp_uisound_configure(g_set.button_sounds, g_set.volume);
		if (!in_game) show_osd(T("Vol %d"), g_set.volume);
	}
	settings_changed();
}

/* The text size step: the device's base step (device_facts.h), one more for Settings > Text size's
 * Large (step 3 at most). Laid out again, and the art area's pictures (made for its old size)
 * dropped; the next frame draws it all. */
static void text_size(int large)
{
	int step = pp_cap.text_step + (large ? 1 : 0);
	if (g_tv) step = PP_STEP_3; /* the TV: the largest fonts, Normal or Large */
	if (pp_ui_text_step(step < PP_STEPS ? step : PP_STEPS - 1)) pp_media_forget();
}

static void apply_setting(enum pp_setting_id id)
{
	switch (id) {
	case SET_VOLUME:
		if (g_snd_out == SND_BT) bt_volume_write(); /* the row stepped the Bluetooth level (pp_settings_volume_bt) */
		else pp_volume_set(g_set.volume);
		break;
	case SET_BRIGHTNESS: pp_brightness_set(g_set.brightness); break;
	case SET_SCREEN_OFF: case SET_SLEEP_AFTER: case SET_SCREENSAVER:
		pp_idle_configure(&g_idle, g_set.screen_off_s, g_set.sleep_after_s, g_set.screensaver_s);
		break;
	case SET_CLOCK: case SET_TIME_ZONE: update_clock(); break;
	case SET_GAME_VIDEO: case SET_GAME_VIDEO_AUDIO: case SET_VIDEO_DELAY:
		pp_media_configure(g_set.game_video, g_set.game_video_audio, g_set.video_delay_ms);
		break;
	case SET_TEXT_SIZE: text_size(g_set.text_size); break;
	case SET_FONT: case SET_THEME: /* the next frame, drawn whole, in the font (a new theme: Font is at Theme) */
		pp_fonts_select(pp_ui_body_font());
		break;
	case SET_DIAG_LOGS: pp_worker_diag_logs(pp_settings_diag_on(&g_set)); break;
	case SET_TAP_TO_POWER: pp_worker_power_hold(g_set.tap_to_power); break;
	case SET_UPDATE_CHANNEL: /* with no choice made, Diagnostic logs follows the channel */
		if (g_set.diag_choice < 0) pp_worker_diag_logs(pp_settings_diag_on(&g_set));
		break;
	case SET_LANGUAGE: /* at once: the catalogue, the layout's text rules (Settings a step smaller), the clock's words */
		pp_lang_use(g_set.language);
		pp_ui_language_changed();
		update_clock();
		break;
	default: break;
	}
	pp_uisound_configure(g_set.button_sounds, volume_now()); /* the setting, or the volume (0 is silent) */
	settings_changed();
}

static int repeats(enum pp_btn b)
{
	switch (b) {
	case B_UP: case B_DOWN: case B_LEFT: case B_RIGHT:
	case B_L1: case B_R1: case B_L2: case B_R2:
	case B_VOLUP: case B_VOLDOWN:
		return 1;
	case B_B: /* the search's keyboard deletes with it */
		return pp_ui_search_typing();
	default:
		return 0;
	}
}

static const char *ra_log_path(void)
{
	static char path[300];
	snprintf(path, sizeof path, "%s/retroarch.log", pp_env("PAPERPLANE_RUN", "/run/paperplane"));
	return path;
}

/* Reads the markers from RetroArch's patch 0001 (PaperPlane's packages/retroarch/patches), in the log on tmpfs
 * that is read here anyway. PP_CONFIG_SAVED: RetroArch saved its settings on GAMES, which every
 * launch from now on reads. */
#ifdef PP_RA_LOG_LINES
/* The key lines of RetroArch's log (at most PP_RA_LOG_LINES, kernel_mainline.h): drivers,
 * GL, sound, errors, the loader's, the shader preset it found; with pp_testlog only. The whole log is kept on GAMES
 * either way. */
static int ra_line_wanted(const char *line)
{
	static const char *const keys[] = { "[KMS]", "[DRM]", "[EGL]", "[GL] Vendor", "[GL] Version", "[ALSA]", "[ERROR]",
	                                   "error while loading shared libraries", "PP_EXEC_FAILED", "PP_RESUME",
	                                   "[Shaders] Specific shader preset found" };
	static const char *const mesa[] = { "MESA", "Mesa", "anfrost", "[GBM]" }; /* Mesa's own lines too (chip.h ra_log_mesa) */
	for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++)
		if (strstr(line, keys[i])) return 1;
	for (size_t i = 0; pp_chip->ra_log_mesa && i < sizeof mesa / sizeof mesa[0]; i++)
		if (strstr(line, mesa[i])) return 1;
	return 0;
}
#endif

static void log_ra_markers(void)
{
	char line[700], saved[600];
	FILE *f = fopen(ra_log_path(), "r");
	if (!f) return;
	pp_ra_saved_cfg_path(saved, sizeof saved);
#ifdef PP_RA_LOG_LINES
	int kept = 0, dropped = 0;
#endif
	while (fgets(line, sizeof line, f)) {
		char name[64];
		unsigned long long ms;
		if (sscanf(line, "PP_TIMING %63s %llu", name, &ms) == 2)
			pp_log_event(name, "ms=%llu from_retroarch", ms);
		else if (!strncmp(line, "PP_AUDIO ", 9)) { /* RetroArch's patch 0009: the game's sound stream, as it closed */
			line[strcspn(line, "\r\n")] = 0;
			line[300] = 0;
			pp_log_event("game_audio", "%s", line + 9);
		}
		else if (!strncmp(line, "PP_FRAMES ", 10)) { /* its patch 0014, on a test boot */
			line[strcspn(line, "\r\n")] = 0;
			line[300] = 0;
			pp_log_event("game_frames", "%s", line + 10);
		}
		else if (pp_ra_saved_line(line, saved)) {
			atomic_store(&pp_startup.ra_saved, 1);
			pp_log_event("ra_config_saved", "path=%s", saved);
		}
#ifdef PP_RA_LOG_LINES
		else if (pp_testlog && ra_line_wanted(line)) { /* test logging (kernel_h700_mainline.h) */
			if (kept == PP_RA_LOG_LINES) { dropped++; continue; }
			kept++;
			line[strcspn(line, "\r\n")] = 0;
			line[300] = 0; /* log.c's lines are 768 bytes */
			for (char *p = line; *p; p++)
				if (*p == '\'' || (unsigned char)*p < 32) *p = '?';
			pp_log_event("ra_log", "line='%s'", line);
		}
#endif
	}
#ifdef PP_RA_LOG_LINES
	if (dropped) pp_log_event("ra_log", "dropped=%d", dropped);
#endif
	fclose(f);
}

static void hdmi_lost_kms(void);
static void hdmi_kms_back(void);
/* After a game. KMS (the normal case from the first game on): become master again and set
 * the menu's buffer on the CRTC, whatever the game left. fb0 (only if the hand-over failed): open it
 * again and ask fbdev to restore itself. Exits for PaperPlane to restart the menu if neither works. */
static void take_display_back(void)
{
	char why[300] = "";
	uint64_t t0 = pp_now_ms();
	g_vsync_skip = 1; /* the first frame back goes at once */
	if (g_display && pp_display_is_kms(g_display)) {
		int rc = pp_display_take_back(g_display, why, sizeof why);
		pp_log_event("display_check", "path=kms %s ms=%llu", why, (unsigned long long)(pp_now_ms() - t0));
		if (rc == 0) { g_prev_valid = 0; return; }
		/* Not the menu's buffer on screen. One more try after a short wait, then fall back to fb0. */
		usleep(50000);
		rc = pp_display_take_back(g_display, why, sizeof why);
		pp_log_event("display_check", "path=kms retry %s", why);
		if (rc == 0) { g_prev_valid = 0; return; }
		hdmi_lost_kms(); /* fb0 is the panel's: the panel's size again */
		pp_display_close(g_display);
		g_display = NULL;
	}
	g_display = pp_display_open(g_rot180, g_display_word, why, sizeof why);
	if (!g_display) {
		pp_log("cannot take the display back: %s", why);
		pp_worker_finish(1000);
		pp_console_graphics(0);
		exit(1); /* PaperPlane restarts the menu, then shows its text menu */
	}
	pp_display_restore(g_display);
	pp_log_event("display_check", "path=%s restore_ms=%llu (not verifiable on fb0)", pp_display_name(g_display),
	             (unsigned long long)(pp_now_ms() - t0));
	g_prev_valid = 0;
}

/* Before the first game: from fb0 to the menu's own KMS buffer, kept for the rest of the session.
 * Then the game's own CRTC restore at exit puts the menu's buffer back, and since the menu keeps
 * its DRM fd open the kernel's lastclose, and its fbdev restore, never runs. */
static void hand_over_to_kms(void)
{
	char why[200] = "";
	if (pp_display_is_kms(g_display) || g_no_handover) return;
	uint64_t t0 = pp_now_ms();
	struct pp_display *k = pp_display_open_kms(g_rot180, why, sizeof why);
	if (!k) {
		pp_log_event("display_handover", "failed=\"%s\" staying_on=fb0", why);
		return;
	}
	/* Draw first, then put it on screen: the picture never goes black. */
	pp_blit(pp_display_scanout(k), pp_frame, 0, pp_screen.h);
	if (pp_display_take_back(k, why, sizeof why) < 0) {
		pp_log_event("display_handover", "failed %s staying_on=fb0", why);
		pp_display_close(k);
		return;
	}
	if (pp_chip->fb0_black) { /* fb0 is on screen again when the menu exits */
		pp_display_dark(g_display, 1);
		pp_display_snapshot(g_display, "fb0_left"); /* host tests only */
	}
	pp_display_close(g_display);
	g_display = k;
	g_prev_valid = 0;
	present();
	update_display_info(); /* About's refresh rate: the KMS display knows it (fb0 does not) */
	pp_display_snapshot(g_display, "handover"); /* host tests only */
	pp_log_event("display_handover", "to=kms %s ms=%llu cards='%s'", why, (unsigned long long)(pp_now_ms() - t0),
	             pp_display_kms_seen(k));
	/* A restarted menu must not start on fb0, which may be off screen now. */
	char path[256];
	snprintf(path, sizeof path, "%s/paperplane-kms", pp_env("PAPERPLANE_RUN", "/run/paperplane"));
	int fd = open(path, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
	if (fd >= 0) close(fd);
	hdmi_kms_back(); /* KMS again after a fall-back to fb0: the HDMI watch on again */
}

/* ---- HDMI (hdmi.h). One output at a time: with a cable in, the panel's CRTC and light off and the menu and its
 * games on the TV; out, the panel again. Started after the first systems screen on a device whose card has the
 * connector (hdmi_start): the KMS hand-over first (so that fbdev never lights the TV itself: it reacts to a hot-plug
 * only with no DRM master, Linux 7.2 drm_fb_helper.c), then the uevents and the first probe ("on" then
 * "detect"). ---- */
static int g_hdmi_fd = -1;       /* the kernel's uevents, once the watch runs */
static int g_hdmi_started;       /* 1 the watch runs, -1 not now (no connector, no KMS) */
static int g_hdmi_kms_lost;      /* the watch stopped for a fall-back to fb0 (hdmi_lost_kms): on again with KMS */
static int g_tv_refused;         /* the cable is in but no mode was taken, or the TV refused it: the panel until an unplug */
static int g_tv_modes_fresh;     /* the last probe ended with the cable in: the connector's list is the TV's */
static int g_panel_w, g_panel_h; /* the panel's size, as at the hand-over */
static struct { int asked, to_tv, resume; } g_switch; /* a game stopped for the output to change (stop_to_switch) */
static int g_switch_launch;      /* run_game: the game again after that change: 1 from its state, 2 from its start */
static void hdmi_lid_reset(void);
/* An unplug that dw-hdmi does not report (no uevent, the cached status still "connected"): only a probe ("detect":
 * the HPD line read again, an event on a change) finds it. One when the screen comes back (hdmi_recheck: a key after
 * screen off, the lid opened, a wake; in the menu and in a game), never at boot and never on a timer. On kernel h1
 * with patch 2019 dw-hdmi no longer stays forced after the first probe's "on" and "detect", which masked its RX_SENSE
 * interrupts and lost unplugs whose HPD interrupt still saw RX_SENSE high; the recheck stays for any other miss. */
static int g_hdmi_recheck_game; /* a recheck started in a game: the game loop takes its end (game_recheck_tick) */
/* The watch opened before a resume boot's game (hdmi_watch_for_resume) whose first probe ("on" then "detect") has not
 * run yet: the game loop starts it once the game is up (its state loaded), or the menu after the game; any probe asked
 * for meanwhile is that first one (hdmi_probe). */
static int g_hdmi_first_due;
/* A first probe running in a game: its "on" raises a uevent with a forced status, so the game loop reads the status at
 * the probe's end instead (game_recheck_tick), as the menu does (hdmi_event). */
static int g_hdmi_first_in_game;
static int g_game_loop; /* run_game's loop runs (a game, a port or RetroArch's own menu) */
static void hdmi_probe(int first);

/* The backlight's calls on the TV (pp_hdmi_tv_set): the TV's picture black, or the frame again. */
static void tv_dark(int dark)
{
	pp_display_dark(g_display, dark);
	if (!dark) {
		g_prev_valid = 0;
		present();
	}
}

/* $PAPERPLANE_RUN/output: "tv 1280x720" or "panel 720x480", for PaperPlane's logger and the tests. */
static void output_file(void)
{
	char path[256], text[48];
	snprintf(path, sizeof path, "%s/output", pp_env("PAPERPLANE_RUN", "/run/paperplane"));
	int n = snprintf(text, sizeof text, "%s %dx%d\n", g_tv ? "tv" : "panel", pp_screen.w, pp_screen.h);
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0) return;
	if (write(fd, text, (size_t)n) != n) { /* the logger reads what is there */ }
	close(fd);
}

/* The frame, the copy of the last one and the layout at w x h. 0, or -1 with nothing changed. */
static int resize_to(int w, int h)
{
	pp_px *prev = malloc((size_t)w * (size_t)h * sizeof *prev);
	if (!prev) return -1;
	if (pp_screen_resize(w, h) < 0) { free(prev); return -1; }
	free(g_prev);
	g_prev = prev;
	g_prev_valid = 0;
	return 0;
}

/* The text step for this output (text_size's rule) laid out at the new size; the art made for the old one dropped. */
static void relayout(void)
{
	int step = g_tv ? PP_STEP_3 : pp_cap.text_step + (g_set.text_size ? 1 : 0);
	pp_ui_resized(step < PP_STEPS ? step : PP_STEPS - 1, g_tv);
	if (g_settings_loaded) pp_fonts_select(pp_ui_body_font()); /* Font at Theme: Hangar's on the TV, the theme's on the panel */
	pp_media_forget();
}

/* The sound for the outputs there now, in this order: a Bluetooth audio device with its stream (ppbt's summary, the
 * row's copy: bt.h pp_bt_sound_card), the TV once its card is there (pp_hdmi_sound_start) while the picture is on it,
 * else the device's own sound. Elsewhere than the device, the previews (pp-media) and the button sounds go to that
 * card, the games launched from then on too (write_runtime_cfg, spawn_sa, spawn_port), and the speaker is switched off
 * so the codec stays idle. Bluetooth: its own volume level (volume_now), handed to the relay as it becomes the output.
 * Never called while a game runs: its sound stays where it started; a change meanwhile is taken after it (the
 * summary's events wait in their queue). Returns 1 when the output changed. */
static int sound_route(const char *why)
{
	struct pp_bt_summary bs;
	pp_bt_row_summary(&bs);
	const int bt = pp_bt_sound_card(&bs), tv = pp_hdmi_sound_card();
	const int out = bt >= 0 ? SND_BT : g_tv && tv >= 0 ? SND_TV : SND_DEVICE;
	const int card = out == SND_BT ? bt : out == SND_TV ? tv : -1;
	if (out == g_snd_out && card == g_snd_card) return 0;
	const int was = g_snd_out;
	g_snd_out = out;
	g_snd_card = card;
	char spec[16];
	snprintf(spec, sizeof spec, "%d,0", card);
	/* The TV's line as before; Bluetooth's own (the card only, never a device). Logged before the sound threads are
	 * told, so it comes before their lines for the new output (their open and close). */
	if (out == SND_TV || (out == SND_DEVICE && was == SND_TV))
		pp_log_event("hdmi_sound", "to=%s card=%d why=%s", out == SND_TV ? "tv" : "device", tv, why);
	else
		pp_log_event("bt_sound", "to=%s card=%d why=%s", out == SND_BT ? "bluetooth" : "device", card, why);
	pp_speaker_elsewhere(out != SND_DEVICE, out == SND_BT || (out == SND_DEVICE && was == SND_BT) ? "bluetooth" : "tv");
	pp_media_pcm(out != SND_DEVICE ? spec : NULL);
	pp_uisound_pcm(out != SND_DEVICE ? spec : NULL);
	pp_settings_volume_bt(out == SND_BT); /* Settings > Volume: the level of the output */
	if (out == SND_BT) bt_volume_write();
	if (g_settings_loaded) pp_uisound_configure(g_set.button_sounds, volume_now());
	return 1;
}

/* The audio hub's load ended (the wake pipe's "s"): its line once, then the sound for the output now. */
static void hdmi_sound_done(void)
{
	struct pp_hdmi_sound r;
	if (!pp_hdmi_sound_take(&r)) return;
	pp_log_event("hdmi_sound_load", "rc_hub=%d rc_card=%d card=%d load_ms=%u ms=%u%s%s%s", r.rc_hub, r.rc_card, r.card,
	             r.load_ms, r.ms, r.out[0] ? " out='" : "", r.out, r.out[0] ? "'" : "");
	sound_route("load");
}

/* To the TV: its mode (pp_hdmi_pick), its buffer drawn first, then the panel's light and CRTC off and the TV's lit. */
static void hdmi_to_tv(const char *why)
{
	struct drm_mode_modeinfo modes[64];
	char text[300] = "";
	int n = 0;
	uint64_t t0 = pp_now_ms();
	int conn = pp_display_tv_modes(g_display, modes, 64, &n);
	int k = conn == 1 ? pp_hdmi_pick(modes, n) : -1;
	if (k < 0) {
		g_tv_refused = 1;
		pp_log_event("hdmi_mode", "none connection=%d modes=%d why=%s", conn, n, why);
		return;
	}
	struct drm_mode_modeinfo m = modes[k];
	unsigned mhz = pp_hdmi_mode_mhz(&m);
	if (pp_display_tv_prepare(g_display, &m, text, sizeof text) < 0) {
		g_tv_refused = 1;
		pp_log_event("hdmi_switch", "to=tv failed=\"%s\"", text);
		return;
	}
	if (resize_to(m.hdisplay, m.vdisplay) < 0) {
		pp_display_panel_prepare(g_display);
		pp_display_panel_show(g_display, text, sizeof text);
		g_tv_refused = 1;
		pp_log_event("hdmi_switch", "to=tv failed=\"out of memory\"");
		return;
	}
	g_tv = 1;
	relayout();
	g_vsync_skip = 1;
	redraw(); /* into the TV's buffer, not shown yet */
	uint64_t t_drawn = pp_now_ms();
	pp_backlight_power(0); /* the panel's light, before the hook takes over */
	if (pp_display_tv_show(g_display, text, sizeof text) < 0) {
		g_tv = 0;
		g_tv_refused = 1;
		resize_to(g_panel_w, g_panel_h);
		relayout();
		g_vsync_skip = 1;
		redraw();
		if (!g_idle.screen_off) pp_backlight_power(1);
		pp_log_event("hdmi_switch", "to=tv failed %s", text);
		return;
	}
	pp_hdmi_tv_set(1, tv_dark);
	vsync_stop();
	pp_vsync_tv = 1;
	output_file();
	sound_route("tv");
	pp_log_event("hdmi_switch", "to=tv mode=%ux%u@%u.%03u pick=%d/%d why=%s draw_ms=%llu %s ms=%llu", m.hdisplay, m.vdisplay,
	             mhz / 1000, mhz % 1000, k, n, why, (unsigned long long)(t_drawn - t0), text,
	             (unsigned long long)(pp_now_ms() - t0));
	pp_display_snapshot(g_display, "tv"); /* host tests only */
	static int scale_probed;
	if (pp_testlog && !scale_probed) { /* test boots, once: can a plane be scaled on the TV (display.h)? */
		char probe[200];
		uint64_t t1 = pp_now_ms();
		scale_probed = 1;
		pp_display_tv_scale_probe(g_display, probe, sizeof probe);
		pp_log_event("hdmi_scale_probe", "%s ms=%llu", probe, (unsigned long long)(pp_now_ms() - t1));
	}
}

/* Back to the panel: its buffer drawn first, then the TV's CRTC off and the panel's lit (a full enable), its light on. */
static void hdmi_to_panel(const char *why)
{
	char text[300] = "";
	uint64_t t0 = pp_now_ms();
	pp_hdmi_tv_set(0, NULL);
	pp_display_panel_prepare(g_display);
	g_tv = 0;
	if (resize_to(g_panel_w, g_panel_h) < 0) pp_log_event("hdmi_switch", "to=panel resize=failed");
	relayout();
	g_vsync_skip = 1;
	redraw();
	uint64_t t_drawn = pp_now_ms();
	int rc = pp_display_panel_show(g_display, text, sizeof text);
	vsync_stop();
	pp_vsync_tv = 0;
	if (!g_idle.screen_off) {
		pp_backlight_power(1);
		pp_brightness_set(g_set.brightness);
	}
	hdmi_lid_reset();
	output_file();
	sound_route("panel");
	pp_log_event("hdmi_switch", "to=panel rc=%d why=%s draw_ms=%llu %s ms=%llu", rc, why, (unsigned long long)(t_drawn - t0), text,
	             (unsigned long long)(pp_now_ms() - t0));
	pp_display_snapshot(g_display, "panel"); /* host tests only */
}

/* The screensaver ends without a key (screensaver.h), for why: its line. Nothing when it does not show. */
static void saver_end(const char *why)
{
	if (!g_idle.saver) return;
	pp_idle_saver_end(&g_idle);
	pp_log_event("screensaver_end", "why=%s", why);
}

/* The output for the cable as its status st says (cached: nothing probed here). A cable in with no fresh list: the
 * probe first ("detect", on its thread), whose end comes back here. A change counts as use: the screen on. */
static void hdmi_sync_status(int st, const char *why)
{
	if (st == 0) {
		g_tv_modes_fresh = 0;
		g_tv_refused = 0;
	}
	if (st == 0 && g_tv) {
		saver_end("hdmi");
		pp_idle_input(&g_idle, idle_now());
		hdmi_to_panel(why);
	} else if (st == 1 && !g_tv && !g_tv_refused) {
		if (!g_tv_modes_fresh) {
			hdmi_probe(0);
			return;
		}
		saver_end("hdmi");
		pp_idle_input(&g_idle, idle_now());
		hdmi_to_tv(why);
	}
}

/* The output for the cable as its status says now. */
static void hdmi_sync(const char *why) { hdmi_sync_status(pp_hdmi_status(), why); }

/* A probe that has ended: its result taken and its line. 0 when none has ended. */
static int hdmi_probe_take(struct pp_hdmi_probe *p)
{
	if (!pp_hdmi_probe_take(p)) return 0;
	pp_log_event("hdmi_probe", "first=%d rc_on=%d rc_detect=%d status=%d tries=%d edid=%d ms=%u", p->first, p->rc_on,
	             p->rc_detect, p->status, p->tries, p->edid, p->ms);
	g_tv_modes_fresh = p->status == 1;
	if (p->status == 1) pp_hdmi_sound_start(g_wake[1]); /* the TV's sound card: loaded the first time a cable is in */
	return 1;
}

/* A probe that has ended (the thread wrote to the wake pipe): its line, then the output for the status now. */
static void hdmi_probe_done(void)
{
	struct pp_hdmi_probe p;
	if (!hdmi_probe_take(&p)) return;
	hdmi_sync("probe");
}

/* Uevents in the menu: while a probe runs they wait for its end (its "on" raises one with a forced status). */
static void hdmi_event(void)
{
	if (!pp_hdmi_uevent_read(g_hdmi_fd)) return;
	int st = pp_hdmi_status();
	pp_log_event("hdmi_event", "status=%d probing=%d tv=%d", st, pp_hdmi_probe_busy(), g_tv);
	if (pp_hdmi_probe_busy()) return;
	if (st == 1 && !g_tv) g_tv_modes_fresh = 0; /* a plug: the TV's list is read again */
	hdmi_sync("event");
}

/* A recheck (above): "detect" on the probe's thread, unless a probe runs already (it reads the line too). In the menu
 * its end comes back as any probe's (hdmi_probe_done); in a game the game loop takes it (game_recheck_tick). */
static void hdmi_recheck(const char *why, int in_game)
{
	if (g_hdmi_kms_lost && !in_game) { /* the menu on fb0 after a fall-back (hdmi_lost_kms): KMS again first */
		hand_over_to_kms(); /* which turns the watch on again (hdmi_kms_back) */
		return;
	}
	if (g_hdmi_started <= 0 || pp_hdmi_probe_busy()) return;
	pp_log_event("hdmi_recheck", "why=%s in_game=%d tv=%d", why, in_game, g_tv);
	hdmi_probe(0);
	g_hdmi_recheck_game = in_game;
}

/* A probe on its thread (hdmi.h), unless one runs: the first one ("on" then "detect") when first is 1 or while the
 * watch's first is still due (g_hdmi_first_due: a resume boot's watch); else "detect". */
static void hdmi_probe(int first)
{
	if (pp_hdmi_probe_busy()) return;
	if (g_hdmi_first_due) {
		first = 1;
		g_hdmi_first_due = 0;
	}
	if (first && g_game_loop) g_hdmi_first_in_game = 1;
	pp_hdmi_probe_start(first, g_wake[1]);
}

/* Once, after the first systems screen (main): on a device whose card has the connector. */
static void hdmi_start(void)
{
	if (g_hdmi_started) return;
	g_hdmi_started = -1;
	if (!pp_hdmi_find()) return;
	uint64_t t0 = pp_now_ms();
	hand_over_to_kms();
	if (!pp_display_is_kms(g_display)) {
		pp_log_event("hdmi_watch", "on=0 why=no_kms");
		return;
	}
	g_panel_w = pp_screen.w;
	g_panel_h = pp_screen.h;
	g_hdmi_fd = pp_hdmi_uevent_open();
	hdmi_probe(1);
	g_hdmi_started = 1;
	pp_log_event("hdmi_watch", "on=1 events=%d handover_ms=%llu", g_hdmi_fd >= 0, (unsigned long long)(pp_now_ms() - t0));
}

/* A resume boot's game runs before the menu's start, so before hdmi_start: without a watch, a cable plugged in
 * during the resumed game would do nothing until it ended. The launch (run_game, after its KMS hand-over)
 * opens the watch for it: the uevents only, nothing probed and nothing waited for (a resume boot without a TV is no
 * slower). Its first probe is due (g_hdmi_first_due): the game loop starts it once the game is up
 * (hdmi_first_due_now), so a TV already in at the start is found then and the game moves to it as for a plug
 * (game_hdmi_check); a plug before that is seen by its event. */
static void hdmi_watch_for_resume(void)
{
	if (!pp_hdmi_on() || g_hdmi_started || !pp_hdmi_find() || !pp_display_is_kms(g_display)) return;
	g_panel_w = pp_screen.w;
	g_panel_h = pp_screen.h;
	g_hdmi_fd = pp_hdmi_uevent_open();
	g_hdmi_started = 1;
	g_hdmi_first_due = 1;
	pp_log_event("hdmi_watch", "on=1 events=%d why=resume", g_hdmi_fd >= 0);
}

/* KMS lost after a game (take_display_back's fall-back to fb0): the panel's size, no TV, no watch. Only on a device with
 * a TV output (hdmi.h pp_hdmi_on): elsewhere nothing of the TV's code runs, so hdmi_kms_back never acts either. */
static void hdmi_lost_kms(void)
{
	if (!pp_hdmi_on()) return;
	if (g_tv) {
		pp_hdmi_tv_set(0, NULL);
		g_tv = 0;
		pp_vsync_tv = 0;
		resize_to(g_panel_w, g_panel_h);
		relayout();
		pp_backlight_power(1);
		sound_route("kms_lost");
	}
	if (g_hdmi_fd >= 0) close(g_hdmi_fd);
	g_hdmi_fd = -1;
	g_hdmi_started = -1;
	g_hdmi_kms_lost = 1;
	pp_log_event("hdmi_watch", "on=0 why=kms_lost");
}

/* KMS again after hdmi_lost_kms: the watch on again and the recheck, so the output follows the cable (a port that
 * still holds the card at its exit makes the menu fall back to fb0, and without this the watch would stay off for the
 * rest of the boot). Called by hand_over_to_kms, the one place KMS comes back: before a launch, or at a
 * recheck point in the menu (hdmi_recheck: a wake, the lid, a key after screen off). */
static void hdmi_kms_back(void)
{
	int in_game = g_game_req != NULL; /* a hand-over before a launch: the game loop takes the recheck's end */
	if (!g_hdmi_kms_lost || !pp_hdmi_on()) return;
	g_hdmi_kms_lost = 0;
	g_tv_modes_fresh = 0;
	g_tv_refused = 0;
	g_hdmi_fd = pp_hdmi_uevent_open();
	g_hdmi_started = 1;
	pp_log_event("hdmi_watch", "on=1 events=%d why=kms_back in_game=%d", g_hdmi_fd >= 0, in_game);
	hdmi_recheck("kms_back", in_game);
}

/* The resume request RetroArch reads at the quit (0003-resume-into-game.patch, saved by 0008-game-switcher.patch): the
 * state's path; with label, a second line naming the Saving label drawn now at this screen's layout
 * (pp_sw_saving_label), for a save on a screen that can be seen. 1 when written; *labelled: the label line is in. */
static int resume_request(const char *run, int label, int *labelled)
{
	char path[640], text[1400], lab[300];
	int x, y;
	*labelled = 0;
	/* One kept for another card's game (worker.c resume_check): its state is written over now. */
	snprintf(path, sizeof path, "%s/" PP_RESUME_MARKER, pp_games_root());
	unlink(path);
	int n = snprintf(text, sizeof text, "%s/" PP_RESUME_STATE "\n", pp_games_root());
	snprintf(lab, sizeof lab, "%s/saving-label", run);
	if (label && n > 0 && (size_t)n < sizeof text && pp_sw_saving_label(lab, &x, &y) == 0) {
		int k = snprintf(text + n, sizeof text - (size_t)n, "label=%d,%d,%s\n", x, y, lab);
		if (k > 0 && (size_t)(n + k) < sizeof text) {
			n += k;
			*labelled = 1;
		}
	}
	snprintf(path, sizeof path, "%s/resume-request", run);
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0) return 0;
	int ok = n > 0 && write(fd, text, (size_t)n) == n;
	close(fd);
	return ok;
}

/* A plug or unplug in a game: Resume game's stop without the power-off. The resume request (whatever the "Resume
 * game" setting: the state is for the relaunch only), one SIGTERM; after the exit the output changes and the game
 * starts again from its state (run_game). RetroArch's own menu: it only quits. A plug: the TV's list is read
 * meanwhile. */
static void stop_to_switch(pid_t pid, uint64_t *kill_at, int to_tv)
{
	char path[640];
	const char *run = pp_env("PAPERPLANE_RUN", "/run/paperplane");
	int label = 0;
	quick_close_now(pid, kill_at, "output");
	g_switch.asked = 1;
	g_switch.to_tv = to_tv;
	g_switch.resume = 0;
	if (g_game_req && !REQ_NO_STATE(g_game_req)) {
		snprintf(path, sizeof path, "%s/" PP_RESUME_DIR, pp_games_root());
		if (mkdir(path, 0755) != 0 && errno != EEXIST) pp_log("resume: %s: %s", path, strerror(errno));
		snprintf(path, sizeof path, "%s/resume-result", run);
		unlink(path);
		/* The Saving label on the panel, which shows the game until the switch to the TV; none for an unplug: the TV
		 * is gone and the panel stays off until the game has ended. */
		g_switch.resume = resume_request(run, to_tv, &label);
	}
	pp_log_event("game_stop_switch", "to=%s resume=%d label=%d", to_tv ? "tv" : "panel", g_switch.resume, label);
	game_signal(pid, SIGTERM);
	*kill_at = pp_now_ms() + (g_switch.resume || g_sw_save ? KILL_AFTER_RESUME_MS : KILL_AFTER_MS);
	if (to_tv) hdmi_probe(0);
}

/* A game launched from a resume state (PP_RESUME_LOAD: a relaunch after a switch, the resume boot) that has not
 * taken it yet: a stop now would save the game's fresh start over the state (RetroArch's resume patch saves what the
 * core holds at the quit) or fail before the core's first frame, and the progress would be lost. RetroArch's log
 * says when the load is over ("PP_RESUME load=ok|failed|hardcore", RetroArch's resume patch, on stderr: the menu's
 * $PAPERPLANE_RUN/retroarch.log). 1 while it has not, at most SWITCH_DEFER_MS after the launch. */
#define SWITCH_DEFER_MS 15000
static uint64_t g_game_t_launch;
static int g_switch_deferred;
/* The in-game saves as they were when that state was made: a Power hold's (resume_launch), a change of output's. */
static struct pp_save_note g_place_note;
static int resume_load_pending(void)
{
	if (!g_resume_load[0] || pp_now_ms() - g_game_t_launch >= SWITCH_DEFER_MS) return 0;
	if (pp_emu_standalone(g_game_emu)) { /* standalone PPSSPP: $PAPERPLANE_RUN/ppsspp-resume once the load is over (its patch 0008) */
		char path[640];
		snprintf(path, sizeof path, "%s/ppsspp-resume", pp_env("PAPERPLANE_RUN", "/run/paperplane"));
		return access(path, F_OK) != 0;
	}
	FILE *f = fopen(ra_log_path(), "r");
	if (!f) return 1;
	char line[300];
	int done = 0;
	while (!done && fgets(line, sizeof line, f)) done = !strncmp(line, "PP_RESUME load=", 15);
	fclose(f);
	return !done;
}

/* The game that just ended reached its first frame: RetroArch's log has its patch 0001's
 * "PP_TIMING ra_first_frame" (a game stopped before it has no such line, rc 143). No log: taken as started. */
static int ra_started(void)
{
	if (pp_emu_standalone(g_game_emu)) { /* standalone PPSSPP: its frame beat, written at its first frame and kept after its end (run-ppsspp.sh) */
		char path[640];
		snprintf(path, sizeof path, "%s/ppsspp-beat", pp_env("PAPERPLANE_RUN", "/run/paperplane"));
		return access(path, F_OK) == 0;
	}
	FILE *f = fopen(ra_log_path(), "r");
	if (!f) return 1;
	char line[300];
	int seen = 0;
	while (!seen && fgets(line, sizeof line, f)) seen = !strncmp(line, "PP_TIMING ra_first_frame ", 25);
	fclose(f);
	return seen;
}

/* In a game (an event, or after a wake): the cable's status against the output; a change stops the game for it,
 * once its resume state is in (resume_load_pending; the game loop asks again meanwhile). */
static void game_hdmi_check(pid_t pid, uint64_t *kill_at, const char *from)
{
	if (g_hdmi_started <= 0 || *kill_at) return;
	int st = pp_hdmi_status();
	if (st < 0) return;
	if (st == 0) g_tv_refused = 0;
	int want = st == 1 && !g_tv_refused;
	if (!g_switch_deferred) pp_log_event("hdmi_event", "status=%d in_game=1 from=%s tv=%d", st, from, g_tv);
	if (want == g_tv) { g_switch_deferred = 0; return; }
	if (resume_load_pending()) {
		if (!g_switch_deferred) pp_log_event("game_switch_deferred", "why=resume_load");
		g_switch_deferred = 1;
		return;
	}
	if (g_switch_deferred) pp_log_event("game_switch_deferred", "over_ms=%llu", (unsigned long long)(pp_now_ms() - g_game_t_launch));
	g_switch_deferred = 0;
	stop_to_switch(pid, kill_at, want);
}

/* The game loop: a recheck started in this game (hdmi_recheck) that has ended: its line, then the status against the
 * output as after an event (a change raises one too; whichever comes first stops the game, once). */
static void game_recheck_tick(pid_t pid, uint64_t *kill_at)
{
	struct pp_hdmi_probe p;
	if (!g_hdmi_recheck_game || pp_hdmi_probe_busy()) return;
	g_hdmi_recheck_game = 0;
	g_hdmi_first_in_game = 0;
	hdmi_probe_take(&p);
	game_hdmi_check(pid, kill_at, "recheck");
}

/* The watch's first probe in a resume boot's game (hdmi_watch_for_resume): due once the game is up, its state loaded
 * (resume_load_pending) and its first frame out (ra_started): the probe's "on" holds the card's lock for up to half a
 * second and is not run into RetroArch's start. Both read RetroArch's log: at most every HDMI_FIRST_POLL_MS. */
#define HDMI_FIRST_POLL_MS 100
static int hdmi_first_due_now(uint64_t now, uint64_t *next)
{
	if (!g_hdmi_first_due || pp_hdmi_probe_busy() || now < *next) return 0;
	*next = now + HDMI_FIRST_POLL_MS;
	return !resume_load_pending() && ra_started();
}

/* After that game's exit, the menu master again: RetroArch's result, then the output for the cable now (the TV's
 * list waited for, at most 1.5 s). 1 when the game goes on from a state (switch_relaunch); 2 when it had not reached
 * its first frame and left no state: it starts again from its start (nothing of it is lost). */
static int switch_after_game(const struct pp_launch_req *req, int rc)
{
	static struct pp_recent list;
	char path[640], text[240] = "";
	struct stat st;
	long long bytes = -1;
	int ok = 0, started = ra_started();
	g_switch.asked = 0;
	if (g_switch.resume) {
		snprintf(path, sizeof path, "%s/resume-result", pp_env("PAPERPLANE_RUN", "/run/paperplane"));
		FILE *f = fopen(path, "r");
		int had = f != NULL;
		if (f) {
			if (!fgets(text, sizeof text, f)) text[0] = 0;
			fclose(f);
			unlink(path);
		}
		text[strcspn(text, "\r\n")] = 0;
		char *scr = strstr(text, " screen=");
		if (scr) *scr = 0;
		snprintf(path, sizeof path, "%s/" PP_RESUME_STATE, pp_games_root());
		ok = rc == 0 && sscanf(text, "ok bytes=%lld", &bytes) == 1 && bytes > 0 && stat(path, &st) == 0 &&
		     (long long)st.st_size == bytes;
		/* No file: RetroArch wrote no result (a RetroArch without 0003-resume-into-game.patch), not its "none". */
		pp_log_event("switch_save", "result='%s' rc=%d state=%d started=%d", text[0] ? text : had ? "empty" : "missing", rc,
		             ok, started);
		if (ok && req) { /* as at a Power hold (resume_marker) */
			const int i = pp_recent_load(pp_games_root(), &list) == 0 ? pp_recent_find(&list, req->rom, pp_gc_card()) : -1;
			pp_sn_take(&g_place_note, pp_games_root(), req->sys, req->rom, path, i >= 0 ? &list.e[i].note : NULL);
		}
		if (!ok) {
			unlink(path);
			snprintf(path, sizeof path, "%s/" PP_RESUME_SCREEN, pp_games_root());
			unlink(path);
		}
	}
	if (pp_hdmi_probe_busy()) pp_hdmi_probe_wait(PP_HDMI_EDID_WAIT_MS + 500);
	hdmi_probe_done();
	hdmi_sync("game");
	if (!req || REQ_NO_STATE(req) || g_got_term || g_poweroff_after_game) return 0;
	return ok ? 1 : !started ? 2 : 0;
}

/* Outside a game: the cable's status against the output, one status read. Without it, an unplug in a game whose
 * relaunch from its state then fails (RetroArch dies without the TV, rc 139) loses the switch: the menu stays on the
 * absent TV with the panel off, and every launch goes to the TV again.
 * A probe that ended meanwhile (in the game: nobody took it) is taken first, for its list. A change switches as an
 * event would (hdmi_sync), but before a launch only a switch that needs no probe (to the panel, or to a TV whose list
 * is fresh): a probe then would run into the game's start. */
static void hdmi_check_output(const char *why, int may_probe)
{
	struct pp_hdmi_probe p;
	if (g_hdmi_started <= 0) return;
	if (!pp_hdmi_probe_busy()) hdmi_probe_take(&p);
	int st = pp_hdmi_status();
	if (!may_probe && st == 1 && !g_tv && !g_tv_modes_fresh) return;
	hdmi_sync_status(st, why);
}

/* After a game or port the menu did not stop for the output (run_game; switch_after_game takes the ones it did):
 * hdmi_check_output before the menu draws, unless PaperPlane powers off. A switch that was deferred for the game's
 * load (game_hdmi_check) is never lost: the output changes now, and when that game ended with an error before its
 * load was in (RetroArch died without the TV) it starts again from the same state on the new output. 1 then
 * (switch_relaunch from its state). */
static int hdmi_after_game(const struct pp_launch_req *req, int rc, int deferred)
{
	char path[640];
	if (g_got_term || g_poweroff_after_game) return 0;
	int was_tv = g_tv;
	hdmi_check_output("game_exit", 1);
	if (!deferred) return 0;
	snprintf(path, sizeof path, "%s/" PP_RESUME_STATE, pp_games_root());
	int again = g_tv != was_tv && req && !REQ_NO_STATE(req) && g_switch_launch == 1 && rc != 0 &&
	            rc != PP_RESUME_LOAD_FAILED && access(path, F_OK) == 0;
	pp_log_event("game_switch_deferred", "ended=1 rc=%d to=%s relaunch=%d", rc, g_tv ? "tv" : "panel", again);
	return again;
}

static void switch_relaunch(const struct pp_launch_req *req, int fresh);
#define SWITCH_LAUNCH g_switch_launch

static int is_dir(const char *path)
{
	struct stat st;
	return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static int emu_there(const struct pp_system *sys, const struct pp_emulator *emu)
{
	char path[700];
	return pp_emu_program(sys, emu, path, sizeof path) == 0;
}

/* The core options of a system, or of an emulator that needs others, written once with what they need. Later changes,
 * made in RetroArch or by RetroArch itself, are kept, but for the one line the system always keeps (systems.h
 * pp_system_kept_option), added to a file from before and put back after a change. An empty file is written again:
 * a power cut before a new file's delayed write-back leaves it empty on vfat. 0, or -1: neither needs any. */
static int core_options_file(const struct pp_system *sys, const struct pp_emulator *emu, char *out, size_t len)
{
	const int own = emu && emu->options;
	const char *options = own ? emu->options : sys->core_options;
	struct stat st;
	if (!options) return -1;
	snprintf(out, len, "%s/PaperPlane/core-options-%s%s%s.cfg", pp_games_root(), sys->key, own ? "-" : "", own ? emu->word : "");
	if (stat(out, &st) != 0 || !st.st_size) {
		const int fd = open(out, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
		if (fd < 0) { pp_log("core options %s: %s", out, strerror(errno)); return 0; }
		const size_t n = strlen(options);
		if (write(fd, options, n) != (ssize_t)n) pp_log("core options %s: short write", out);
		close(fd);
	}
	const char *kept = pp_system_kept_option(sys, emu ? emu->core : sys->core, pp_screen.w, pp_screen.h);
	if (kept && pp_options_keep(out, kept) < 0) pp_log("core options %s: %s", out, strerror(errno));
	return 0;
}

/* fd has nothing but the beginning of in: a copy that was cut off. */
static int is_beginning(int fd, int in)
{
	char a[4096], b[4096];
	ssize_t n;
	while ((n = read(fd, a, sizeof a)) > 0)
		if (read(in, b, (size_t)n) != n || memcmp(a, b, (size_t)n)) return 0;
	return n == 0;
}

/* The arcade core keeps high scores only with its hiscore.dat in the system folder's fbneo/: the image's copy (it comes
 * with the core), unless a whole one is there. */
static void hiscore_file(const char *system_dir)
{
	char src[700], dst[700], tmp[720], buf[16384];
	struct stat want, st;
	ssize_t n;
	snprintf(src, sizeof src, "%s/fbneo/hiscore.dat", pp_env("PP_SYSTEM_FILES", "/frontend/paperplane/system"));
	snprintf(dst, sizeof dst, "%s/fbneo", system_dir);
	const int in = open(src, O_RDONLY | O_CLOEXEC);
	if (in < 0) return;
	mkdir(system_dir, 0755);
	mkdir(dst, 0755);
	snprintf(dst, sizeof dst, "%s/fbneo/hiscore.dat", system_dir);
	snprintf(tmp, sizeof tmp, "%s.tmp", dst);
	const int old = open(dst, O_RDONLY | O_CLOEXEC);
	const int keep = old >= 0 && fstat(old, &st) == 0 && fstat(in, &want) == 0 && (st.st_size >= want.st_size || !is_beginning(old, in));
	if (old >= 0) close(old);
	if (keep || lseek(in, 0, SEEK_SET) != 0) {
		close(in);
		return;
	}
	const int out = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	int ok = out >= 0;
	while (ok && (n = read(in, buf, sizeof buf)) != 0) ok = n > 0 && write(out, buf, (size_t)n) == n;
	ok = ok && fsync(out) == 0;
	if (out >= 0) close(out);
	if (!ok || pp_rename_synced(tmp, dst) != 0) {
		pp_log("%s: %s", dst, strerror(errno));
		unlink(tmp);
	}
	close(in);
}

/* Settings that depend on this boot and this system, read by RetroArch after retroarch.cfg
 * (and the saved and protected settings) and before GAMES/PaperPlane/retroarch-append.cfg.
 * sys is NULL for RetroArch's own menu with no game: then Bios/ and the root's core options. */
#define RUNTIME_CFG_MAX 4096
/* The menu's own hotkeys in a game (hotkeys.h), looked at once a launch, three small files: the hotkey button held, then
 * the hotkey's button (Menu+Select and Menu+A unless changed, and when the files cannot be read).
 * g_keys_menu: the hotkey button is Menu, which no game uses. */
static int g_keys_menu;
static int hk_has(int b) { return pp_input_has((enum pp_btn)b); }

/* Switch game's (quick_*, below). g_quick_keys 0: it has none (pp_hk_usable). Quit game's button works in the view too
 * (BTN_NONE_: it has none). */
static int g_quick_keys;
static enum pp_btn g_quick_hold, g_quick_btn, g_quick_quit;

/* D-pad as stick: PaperPlane's kernel (packages/linux/patches/0007) turns the device's own D-pad into its left stick for
 * whatever reads the gamepad; the menu only switches it, and turns it off when the game ends. */
static struct {
	int armed;             /* the hotkey works in this game */
	enum pp_btn hold, btn;
	int code;              /* written for on: the key code of the button that gives the D-pad back while held */
	int on;                /* as the player has it; the kernel has it off under Recent games */
} g_dpad;

#define DPAD_ALWAYS 1 /* for code: KEY_ESC, which no gamepad has */

static int dpad_write(int on, const char *why)
{
	char text[16];
	const int code = on ? g_dpad.code : 0, n = snprintf(text, sizeof text, "%d\n", code);
	const int fd = open(pp_env("PP_DPAD_STICK", "/sys/module/pp_dpad/parameters/stick"), O_WRONLY | O_TRUNC | O_CLOEXEC);
	const int ok = fd >= 0 && write(fd, text, (size_t)n) == n;
	if (fd >= 0) close(fd);
	if (pp_testlog) pp_log_event("dpad_stick", "on=%d code=%d why=%s ok=%d", on, code, why, ok);
	return ok ? 0 : -1;
}

static void dpad_look(const struct pp_hk_set *s, const struct pp_system *sys)
{
	const int hold = s->value[PP_HK_HOTKEY];
	if (hold == B_UP || hold == B_DOWN || hold == B_LEFT || hold == B_RIGHT) return; /* it would go with the D-pad */
	g_dpad.armed = pp_hk_usable(s, PP_HK_DPAD);
	g_dpad.hold = (enum pp_btn)hold;
	g_dpad.btn = (enum pp_btn)s->value[PP_HK_DPAD];
	g_dpad.code = hold >= 0 ? pp_input_code((enum pp_btn)hold) : 0;
	if (!g_dpad.code) g_dpad.code = DPAD_ALWAYS;
	g_dpad.on = (sys->flags & PP_SYS_F_STICK_ON) && pp_cap.sticks == 0;
}

/* Quit game in PICO-8's own program (pico8.h), which has no hotkeys: the menu's, read as RetroArch reads it, the button
 * alone where no hotkey button is set. hold and quit: buttons, hold PP_HK_NOT_SET for none. */
static struct { int armed, hold, quit; uint64_t quit_at; } g_p8q;

static void p8_quit_look(void)
{
	static struct pp_hk_set s;
	static struct pp_hk_pad pad;
	if (pp_hk_load(&s, &pad, hk_has) != 0) pp_hk_usual(&s);
	g_p8q.hold = s.value[PP_HK_HOTKEY];
	g_p8q.quit = s.value[PP_HK_QUIT];
	g_p8q.armed = g_p8q.quit >= 0 && g_p8q.hold != PP_HK_OTHER && g_p8q.hold != g_p8q.quit;
}

static void game_keys_look(const struct pp_system *sys)
{
	static struct pp_hk_set s;
	static struct pp_hk_pad pad;
	const int quick = sys && !(sys->flags & PP_SYS_F_PORTS) && !g_game_p8 && g_set.game_switcher;
	const int stick = sys && (sys->flags & PP_SYS_F_STICK);
	g_keys_menu = g_quick_keys = 0;
	memset(&g_dpad, 0, sizeof g_dpad);
	memset(&g_p8q, 0, sizeof g_p8q);
	if (g_game_p8) p8_quit_look();
	if (quick || stick) {
		const int read = pp_hk_load(&s, &pad, hk_has) == 0;
		if (!read) pp_hk_usual(&s);
		g_keys_menu = read && s.value[PP_HK_HOTKEY] == B_F;
	}
	if (quick && pp_hk_usable(&s, PP_HK_SWITCH)) {
		g_quick_keys = 1;
		g_quick_hold = (enum pp_btn)s.value[PP_HK_HOTKEY];
		g_quick_btn = (enum pp_btn)s.value[PP_HK_SWITCH];
		g_quick_quit = s.value[PP_HK_QUIT] >= 0 ? (enum pp_btn)s.value[PP_HK_QUIT] : BTN_NONE_;
	}
	if (stick) dpad_look(&s, sys);
	/* Written for every game: a menu that died in one has left it as it was. */
	if (dpad_write(g_dpad.on, "launch") < 0) g_dpad.armed = g_dpad.on = 0;
}

/* This launch shares player 1 between the device's gamepad and the first Bluetooth controller (write_runtime_cfg, on
 * a device with Bluetooth; bt.h PP_BT_PORT_MAP): the game's environment then has PP_RA_PORT_MAP for RetroArch's
 * 0006-pad-port-map.patch and 0007-pad-hotkey.patch. Set before each launch. */
static int g_pad_shared;

static const char *write_runtime_cfg(const struct pp_launch_req *req)
{
	const struct pp_system *sys = req ? req->sys : NULL;
	static char path[300];
	char text[RUNTIME_CFG_MAX], dir[600];
	int n = 0;
	unsigned mhz = pp_display_refresh_mhz(g_display);
	if (mhz) g_kms_mhz = mhz;
	if (mhz)
		n += snprintf(text + n, sizeof text - (size_t)n, "video_refresh_rate = \"%u.%03u\"\n", mhz / 1000, mhz % 1000);
	else
		n += snprintf(text + n, sizeof text - (size_t)n, "# refresh rate unknown on fb0: retroarch.cfg's value stands\n");
	/* A system with files of its own on the image gets that folder (PSP's PPSSPP files). */
	const char *own = sys ? pp_system_dir(sys) : NULL;
	if (own) snprintf(dir, sizeof dir, "%s", own);
	else pp_bios_dir(pp_games_root(), sys, dir, sizeof dir);
	n += snprintf(text + n, sizeof text - (size_t)n, "system_directory = \"%s\"\n", dir);
	if (sys && pp_exts_sets(sys->exts)) hiscore_file(dir);
	/* Saves and states: the system's own folders (saves_layout.h), made now if missing; RetroArch's own menu with no
	 * game keeps retroarch.cfg's. The screenshots' folder is made for either. */
	{
		char saves[600], states[600];
		if (pp_saves_dirs(pp_games_root(), sys, g_game_emu, req ? req->rom : NULL, saves, sizeof saves, states, sizeof states) == 0)
			n += snprintf(text + n, sizeof text - (size_t)n, "savefile_directory = \"%s\"\nsavestate_directory = \"%s\"\n",
			              saves, states);
	}
	if (sys && core_options_file(sys, g_game_emu, dir, sizeof dir) == 0)
		n += snprintf(text + n, sizeof text - (size_t)n, "core_options_path = \"%s\"\n", dir);
	/* The system's own RetroArch settings (systems.c: Dreamcast's sound driver). */
	const char *sys_ra = sys ? pp_system_ra_settings(sys) : NULL;
	if (sys_ra) n += snprintf(text + n, sizeof text - (size_t)n, "%s", sys_ra);
	/* The panel's mounting, as the menu draws it (g_rot180: pp_rotate=0 on the kernel command line). The
	 * frontend's retroarch.cfg and retroarch-protected.cfg turn the picture for this platform's built-in
	 * mounting (chip.h rot180: the V4's video_rotation 2); a device whose word says otherwise (the
	 * R36S: pp_rotate=0) gets its own here, read after both and before retroarch-append.cfg.
	 * With the built-in mounting nothing is written. */
	if (g_rot180 != pp_chip->rot180)
		n += snprintf(text + n, sizeof text - (size_t)n, "video_rotation = \"%d\"\n", g_rot180 ? 2 : 0);
	/* A device with Bluetooth (bt.h PP_BT_PORT_MAP): the device's gamepad and the first controller both player 1 at
	 * every launch, whether a controller is connected now or comes later (PP_RA_PORT_MAP in the game's environment),
	 * and every player's device steers RetroArch's menu (upstream's all_users_control_menu; its default is false).
	 * With a controller at the launch (its jsN) the menu logs it, and a test boot (pp_testlog) asks RetroArch for its
	 * debug lines, which name the port and the profile each pad got ("[Autoconf]"); never without a controller. */
	if (pp_bt_available()) {
		g_pad_shared = 1;
		if (n < (int)sizeof text) n += snprintf(text + n, sizeof text - (size_t)n, "all_users_control_menu = \"true\"\n");
		int js = sys ? pp_bt_pad_js(pp_cap.joypad) : -1;
		if (js >= 1) {
			if (pp_testlog && n < (int)sizeof text) n += snprintf(text + n, sizeof text - (size_t)n, "frontend_log_level = \"0\"\n");
			pp_log_event("bt_players", "js=%d player1=shared", js);
		}
	}
	/* On the TV (hdmi.h): RetroArch's KMS context takes the n-th connected connector with modes, the panel first
	 * (RetroArch 1.22.2 gfx/common/drm_common.c drm_get_connector; the panel's connector is always
	 * connected, its CRTC off makes no difference), so 2 is the TV's. The menu's TV buffer stays lit on its CRTC at
	 * the launch, which drm_get_encoder needs (the connector's current encoder). On the panel nothing: as before. */
	if (g_tv) n += snprintf(text + n, sizeof text - (size_t)n, "video_monitor_index = \"2\"\n");
	/* The TV's sound (sound_route): asound.conf's pp_hdmi (frontend/templates), the TV's card by its id.
	 * Both of RetroArch's drivers here (alsa, alsathread for Dreamcast) open the name given (RetroArch 1.22.2
	 * audio/drivers/alsa.c:475, alsathread.c:753). */
	if (g_snd_out == SND_TV) n += snprintf(text + n, sizeof text - (size_t)n, "audio_device = \"pp_hdmi\"\n");
	/* A Bluetooth audio device's (sound_route): asound.conf's pp_bt, the loopback card PaperPlane's relay reads. */
	if (g_snd_out == SND_BT) n += snprintf(text + n, sizeof text - (size_t)n, "audio_device = \"pp_bt\"\n");
	/* Test boots only: a game on the TV shows RetroArch's own frame rate. */
	if (g_tv && pp_testlog && sys)
		n += snprintf(text + n, sizeof text - (size_t)n, "fps_show = \"true\"\nvideo_font_enable = \"true\"\n");
	/* Menu held keeps the game's buttons from the game at once, not after RetroArch's 5 frames (its default, for a hotkey
	 * button that is a game's too): the menu's own hotkeys, Menu+Select and Menu+A, are no Select or A in the game. */
	if (g_keys_menu && (g_quick_keys || g_dpad.armed) && n < (int)sizeof text) n += snprintf(text + n, sizeof text - (size_t)n, "input_hotkey_block_delay = \"0\"\n");
	if (n < (int)sizeof text) { /* RetroAchievements: the account and its mode (cheevos.h), run_game's pp_chv_game_prepare */
		int k = pp_chv_game_cfg(text + n, sizeof text - (size_t)n);
		n = k < 0 ? (int)sizeof text : n + k;
	}
	if (n >= (int)sizeof text) return NULL;
	snprintf(path, sizeof path, "%s/retroarch-runtime.cfg", pp_env("PAPERPLANE_RUN", "/run/paperplane"));
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600); /* the account's token is in it */
	if (fd < 0) return NULL;
	if (write(fd, text, (size_t)n) != n) { close(fd); return NULL; }
	close(fd);
	return path;
}

/* The environment for the game: the menu's, with TZ set to the time zone chosen in Settings (its POSIX
 * rule, tz.h), so RetroArch and the cores see local time (screenshot names, the clock in RGUI, games
 * with a clock) with no zone files on the card; the system clock stays UTC. With pp_dev on and
 * that folder there, dev/lib goes in front of LD_LIBRARY_PATH. Built before fork, because the
 * menu has threads and the child may only call async-signal-safe functions before exec. */
static char **game_environment(void)
{
	static char ld[1024], tz[96];
	char lib[600];
	int with_ld = 0;
	snprintf(tz, sizeof tz, "TZ=%s", pp_zone_rule(g_set.time_zone, (long long)time(NULL)));
	if (g_dev) {
		snprintf(lib, sizeof lib, "%s/PaperPlane/dev/lib", pp_games_root());
		if (is_dir(lib)) {
			const char *old = getenv("LD_LIBRARY_PATH");
			snprintf(ld, sizeof ld, "LD_LIBRARY_PATH=%s%s%s", lib, old && *old ? ":" : "", old ? old : "");
			with_ld = 1;
			pp_log("pp_dev: libraries from %s", lib);
		}
	}
#ifdef PP_SHADER_CACHE_DIR
	/* Mesa's shader cache on GAMES, once the kernel's random pool is ready (kernel_h700_mainline.h):
	 * start.sh's two variables that turn it off are left out and its folder is named. */
	static char cache[640];
	int with_cache = pp_shader_cache_ready();
	if (with_cache) snprintf(cache, sizeof cache, "MESA_SHADER_CACHE_DIR=%s/" PP_SHADER_CACHE_DIR, pp_games_root());
	if (pp_diag_or_test()) pp_log_event("shader_cache", "on=%d", with_cache);
#endif
	size_t n = 0;
	while (environ[n]) n++;
	char **env = calloc(n + 12 + SC_ENV, sizeof *env);
	if (!env) return environ;
	size_t k = 0;
	for (size_t i = 0; i < n; i++) {
		if (with_ld && !strncmp(environ[i], "LD_LIBRARY_PATH=", 16)) continue;
		if (!strncmp(environ[i], "TZ=", 3)) continue;
#ifdef PP_SHADER_CACHE_DIR
		if (with_cache && (!strncmp(environ[i], "MESA_SHADER_CACHE_DISABLE=", 26) ||
		                   !strncmp(environ[i], "MESA_DISK_CACHE_MULTI_FILE=", 27) ||
		                   !strncmp(environ[i], "MESA_SHADER_CACHE_DIR=", 22))) continue;
#endif
		if (!strncmp(environ[i], "PP_RESUME_LOAD=", 15) || !strncmp(environ[i], "PP_RESUME_TESTLOG=", 18)) continue;
		if (!strncmp(environ[i], "PP_RA_PORT_MAP=", 15)) continue;
		if (!strncmp(environ[i], "PP_SWITCHER_", 12)) continue;
		if (!strncmp(environ[i], "PP_FADE_IN_MS=", 14)) continue;
		if (!strncmp(environ[i], "PP_FRESH_START=", 15)) continue;
		if (!strncmp(environ[i], "PP_TURN_LOG=", 12) || !strncmp(environ[i], "PP_FRAME_LOG=", 13)) continue;
		env[k++] = environ[i];
	}
	/* Test boots only: RetroArch's turn timing drains the GPU twice a frame. */
	if (g_display && pp_display_scanout(g_display)->turn && pp_testlog) env[k++] = (char *)"PP_TURN_LOG=1";
	if (pp_testlog) env[k++] = (char *)"PP_FRAME_LOG=1"; /* PP_FRAMES lines (log_ra_markers) */
	if (g_fresh_start || pp_chv_game_hardcore()) env[k++] = (char *)"PP_FRESH_START=1"; /* standalone PPSSPP's (g_fresh_start) */
	if (g_fade_in) env[k++] = (char *)"PP_FADE_IN_MS=" PP_GAME_FADE_IN_MS;
	if (g_pad_shared) env[k++] = (char *)"PP_RA_PORT_MAP=" PP_BT_PORT_MAP; /* player 1 shared (bt.h) */
	if (with_ld) env[k++] = ld;
	env[k++] = tz;
	if (g_resume_load[0]) { /* the resume boot's launch: RetroArch's resume patch loads it; a test boot logs its parts */
		env[k++] = g_resume_load;
		if (pp_testlog) env[k++] = (char *)"PP_RESUME_TESTLOG=1";
	}
	if (g_sw_save) { /* Recent games' exit save (switcher_prepare) */
		env[k++] = g_sw_frame_env;
		if (g_sw_label_env[0]) env[k++] = g_sw_label_env;
	}
#ifdef PP_SHADER_CACHE_DIR
	if (with_cache) env[k++] = cache;
#endif
	env[k] = NULL;
	return env;
}

static const char *ra_cfg_path(void) { return pp_env("PP_RETROARCH_CFG", "/frontend/paperplane/retroarch.cfg"); }

/* req NULL: RetroArch's own menu with no game (--menu). Built before fork, as the environment. */
static pid_t spawn_game(const struct pp_launch_req *req, const char *core, const char *runtime_cfg)
{
	char append[2400], saved[600], user[600];
	const char *ra = pp_env("PP_RETROARCH", "/frontend/paperplane/retroarch");
	const char *cfg = ra_cfg_path();
	/* RetroArch reads several append files separated by '|', in order (ra_config.h). The saved
	 * and protected files only once RetroArch has saved settings: known in memory, so nothing
	 * on the card is looked at here, and with no saved settings the list is as before. */
	pp_ra_saved_cfg_path(saved, sizeof saved);
	snprintf(user, sizeof user, "%s/PaperPlane/retroarch-append.cfg", pp_games_root());
	if (pp_ra_append_chain(append, sizeof append, atomic_load(&pp_startup.ra_saved), saved,
	                       pp_env("PP_RETROARCH_PROTECTED", "/frontend/paperplane/retroarch-protected.cfg"),
	                       runtime_cfg, user) < 0)
		snprintf(append, sizeof append, "%s", user);
	char **env = game_environment();
	int log_fd = open(ra_log_path(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	sigset_t old_mask;
	pid_t pid = pp_fork_game(&old_mask);
	if (pid == 0) {
		/* LD_LIBRARY_PATH and MALLOC_ARENA_MAX=1 come from start.sh. */
		char *argv[] = { (char *)ra, (char *)"--verbose", (char *)"--config", (char *)cfg,
		                 (char *)"--appendconfig", append, (char *)"-L", (char *)core, req ? (char *)req->rom : NULL, NULL };
		if (!req) { argv[6] = (char *)"--menu"; argv[7] = NULL; }
		if (log_fd >= 0) { dup2(log_fd, 1); dup2(log_fd, 2); }
		pp_child_signals(&old_mask);
		execve(ra, argv, env);
		{
			/* Only when the exec failed (a launch that works never comes back from execve), every
			 * device: into RetroArch's log, kept on GAMES, so it says why (write only: the child of a
			 * process with threads). On the RG SP a test boot also copies it into the menu's log
			 * (ra_log, PP_RA_LOG_LINES). */
			char m[40] = "PP_EXEC_FAILED errno=", dig[12];
			int e = errno, k = 21, nd = 0;
			do { dig[nd++] = (char)('0' + e % 10); e /= 10; } while (e && nd < 11);
			while (nd) m[k++] = dig[--nd];
			m[k++] = '\n';
			if (write(2, m, (size_t)k) < 0) { /* nothing more to do */ }
		}
		_exit(127);
	}
	if (env != environ) free(env);
	if (log_fd >= 0) close(log_fd);
	return pid;
}

/* A volume key held in a game: the menu's volume repeat, on every
 * device: the press steps, then the first repeat VOL_REPEAT_FIRST_MS after it and one every
 * VOL_REPEAT_MS, each counted from when the last step was made, with no speed-up; nothing on screen
 * (volume_key's in_game). Its own state, not the menu's g_repeat_btn. Its release stops it, the other
 * volume key pressed takes over; any Power event, any lid change and any game sleep stop it
 * (game_repeat_stop), so nothing repeats across a sleep, and it ends with the game. Nothing to do
 * while no volume key is down: run_game's poll waits as before. */
static enum pp_btn g_game_rep_btn;
static uint64_t g_game_rep_next;

static void game_repeat_stop(void) { g_game_rep_btn = BTN_NONE_; }

static void game_volume_key(enum pp_btn b, int pressed)
{
	if (pressed) {
		volume_key(b, !quick_paused()); /* on Recent games the menu shows the level, as anywhere in it */
		g_game_rep_btn = b;
		g_game_rep_next = pp_now_ms() + VOL_REPEAT_FIRST_MS;
	} else if (b == g_game_rep_btn) {
		game_repeat_stop();
	}
}

/* The poll's wait for the next step: -1 while no volume key is held. */
static int game_repeat_wait(uint64_t now)
{
	if (!g_game_rep_btn) return -1;
	return now >= g_game_rep_next ? 0 : (int)(g_game_rep_next - now);
}

static void game_repeat_tick(void)
{
	uint64_t now = pp_now_ms();
	if (!g_game_rep_btn || now < g_game_rep_next) return;
	/* A release the reader never saw (events dropped): the key's state decides, one read per step. */
	if (!pp_input_is_held(g_game_rep_btn)) { game_repeat_stop(); return; }
	volume_key(g_game_rep_btn, !quick_paused());
	g_game_rep_next = pp_now_ms() + VOL_REPEAT_MS;
}

/* A port: bash running its script, with the game's environment made a port's (ports.h). */
static pid_t spawn_port(const struct pp_launch_req *req)
{
	pp_ports_prepare();
	pp_ports_mounts_before(); /* what is mounted now stays (ports.h) */
	if (pp_hdmi_on()) {
		/* on the TV: the port's too; the panel's size either way (ports.h) */
		pp_ports_output(g_tv, g_tv ? g_panel_w : pp_screen.w, g_tv ? g_panel_h : pp_screen.h);
	}
	pp_ports_sound(g_snd_out == SND_TV ? "pp_hdmi_mix" : g_snd_out == SND_BT ? "pp_bt_mix" : NULL); /* ports.h */
	char **base = game_environment();
	char **env = pp_ports_environment(base);
	pid_t pid = pp_ports_spawn(req->rom, env);
	if (env != base) free(env);
	if (base != environ) free(base);
	return pid;
}

/* What this launch runs in: a launch from a state (the resume boot, A on a list or on Recent games with an exit save) in
 * the emulator that wrote it, a game started again after a switch of output in the one it ran in, any other one (Y, a
 * game with no state) in the one Settings names (emu_pick.h). */
static const struct pp_emulator *emu_wanted(const struct pp_launch_req *req)
{
	if (!req) return NULL;
	if (g_resume_load[0] || g_switch_launch) return g_load_emu;
	return pp_emu_pick(req->sys, pp_settings_emulator(&g_set, req->sys->key), req->rom, emu_there);
}

/* The launcher with the game, in its own process group, with the game's environment and the output's (psp_sa.h
 * pp_psp_sa_spawn): the panel's turn for SDL where it is mounted upside down (chip.h rot180_env, the menu's own turn:
 * g_rot180); on the TV its connector first in SDL's displays, and the sound's PCM while the TV or a Bluetooth audio
 * device plays it (sound_route).
 * PPSSPP's controls (hotkeys.h), made with RetroArch's hotkeys where the file is missing (the first standalone game),
 * and kept as the game starts with them; standalone PPSSPP's load result and frame beat of an earlier game removed
 * (resume_load_pending, ra_started). */
static pid_t spawn_sa(const struct pp_launch_req *req)
{
	char path[640];
	const char *run = pp_env("PAPERPLANE_RUN", "/run/paperplane");
	pp_hk_ppsspp_before_game(hk_has, pp_psp_sa_right_stick());
	snprintf(path, sizeof path, "%s/ppsspp-resume", run);
	unlink(path);
	snprintf(path, sizeof path, "%s/ppsspp-beat", run);
	unlink(path);
	struct pp_psp_sa_output out = {
		.turn = pp_chip->rot180_env && g_rot180 ? pp_chip->rot180_env : NULL,
		.tv = g_tv,
		.sound_pcm = g_snd_out == SND_TV ? "pp_hdmi" : g_snd_out == SND_BT ? "pp_bt" : NULL,
	};
	char **env = game_environment();
	pid_t pid = pp_psp_sa_spawn(req->rom, env, &out);
	if (env != environ) free(env);
	return pid;
}

/* PICO-8's own program with the game, or Splore (pico8.h): the ports' environment, output and sound (spawn_port). */
static pid_t spawn_p8(const struct pp_launch_req *req)
{
	if (pp_hdmi_on()) pp_ports_output(g_tv, g_tv ? g_panel_w : pp_screen.w, g_tv ? g_panel_h : pp_screen.h);
	pp_ports_sound(g_snd_out == SND_TV ? "pp_hdmi_mix" : g_snd_out == SND_BT ? "pp_bt_mix" : NULL);
	char **base = game_environment();
	char **env = pp_ports_environment(base);
	pid_t pid = pp_pico8_spawn(req->rom, env);
	if (env != base) free(env);
	if (base != environ) free(base);
	return pid;
}

/* This launch of a PICO-8 game runs in PICO-8 itself: it is installed (looked at now), and no state of fake-08's is
 * loaded (a resume boot from before the install). */
static int p8_wanted(const struct pp_launch_req *req)
{
	if (!req || strcmp(req->sys->key, "PICO8") || g_resume_load[0]) return 0;
	pp_pico8_check();
	return pp_pico8_native(req->sys);
}

/* The Ports list after a port or an install (PortMaster adds and removes scripts): Roms/ports read
 * again, and Ports shown or not by whether it has a script now. The other systems as they are. */
static void ports_list_changed(void)
{
	static struct pp_roms roms;
	roms = pp_startup.roms;
	for (int i = 0; i < pp_system_count; i++)
		if (pp_systems[i].flags & PP_SYS_F_PORTS) pp_roms_again(pp_games_root(), &pp_systems[i], &roms);
	pp_ui_folders_changed("Roms/ports", "", &roms);
	pp_portmaster_check();
}

static void game_power(int pressed, pid_t pid, uint64_t *power_down_at, uint64_t *kill_at);
static void power_off(const char *why);

/* Resume into game. A Power hold in a game (not in RetroArch's own menu with no game), or the
 * power-off alarm's wake in a game: the screen dark at once (the only cue: the player lets go), then one SIGTERM, so
 * RetroArch writes the in-game saves as at any stop, and the device powers off once it has ended (run_game). With
 * "Resume game" on, the request before it: RetroArch (its resume patch) then writes the resume state, synced,
 * and its result in tmpfs, and gets KILL_AFTER_RESUME_MS. With it off, an old marker goes, so that it never comes
 * back. A hold mutes the sound after the SIGTERM (not saved); the alarm's wake does not: there a mixer write waits
 * for the sound card's resume (the RG SP: about 0.8 s, PP_GAME_WAKE_LIGHT_FIRST), which would only delay the stop. */
static void stop_to_power_off(pid_t pid, uint64_t *kill_at, const char *reason)
{
	char path[640];
	const char *run = pp_env("PAPERPLANE_RUN", "/run/paperplane");
	int label = 0;
	pp_backlight_power(0);
	quick_close_now(pid, kill_at, reason);
	g_poweroff_after_game = 1;
	g_poweroff_reason = reason;
	g_resume_asked = 0;
	if (REQ_NO_STATE(g_game_req)) {
		/* a port: no resume state, no marker (the power-off alarm's wake in a port) */
	} else if (g_game_req && g_set.resume_game) {
		snprintf(path, sizeof path, "%s/" PP_RESUME_DIR, pp_games_root());
		if (mkdir(path, 0755) != 0 && errno != EEXIST) pp_log("resume: %s: %s", path, strerror(errno));
		snprintf(path, sizeof path, "%s/resume-result", run);
		unlink(path);
		/* The Saving label only where the game is still seen: Power held on the TV (the panel's light is off now, and
		 * the power-off alarm's wake lights nothing). */
		g_resume_asked = resume_request(run, g_tv && !strcmp(reason, "hold"), &label);
		if (!g_resume_asked) pp_log("resume: %s/resume-request: %s", run, strerror(errno));
	} else if (g_game_req) {
		snprintf(path, sizeof path, "%s/" PP_RESUME_MARKER, pp_games_root());
		if (unlink(path) == 0) pp_log_event("resume_marker_removed", "why=off");
		snprintf(path, sizeof path, "%s/" PP_RESUME_SCREEN, pp_games_root());
		unlink(path); /* the screen picture goes with the marker */
	}
	pp_log("asking the game to stop: %s, then power off", !strcmp(reason, "hold") ? "Power held" : "asleep for the power-off time");
	pp_log_event("game_stop_poweroff", "reason=%s resume=%d label=%d", reason, g_resume_asked, label);
	game_signal(pid, SIGTERM);
	*kill_at = pp_now_ms() + (g_resume_asked || g_sw_save ? KILL_AFTER_RESUME_MS : KILL_AFTER_MS);
	if (!strcmp(reason, "hold")) pp_volume_set(0); /* not saved: the next start sets the saved volume */
}

/* The name req's game is shown by, when that is not its file's: kept with the game where no list is at hand (names.h). */
static void keep_title(const struct pp_launch_req *req, char *out, size_t len)
{
	const char *base = strrchr(req->rom, '/');
	base = base ? base + 1 : req->rom;
	const size_t n = pp_name_shown(base);
	const int file = strlen(req->title) == n && !strncmp(req->title, base, n);
	snprintf(out, len, "%s", file ? "" : req->title);
}

/* After that stop: RetroArch's result, and the marker the next start reads. A state ("ok", RetroArch ended with
 * 0, the file's size as it said) or hardcore ("fresh": the game starts again from its start) gives a marker,
 * written whole (a .tmp, synced, renamed, GAMES synced); anything else (no game, a core without states, a failed
 * write, a killed RetroArch) none: the next start is a normal one. Returns 1 with a marker. */
static int resume_marker(const struct pp_launch_req *req, const char *core, int rc, uint64_t stop_ms)
{
	static struct pp_recent list;
	char path[640], tmp[660], text[240] = "", buf[12000];
	struct pp_resume m;
	struct stat st;
	long long bytes = -1;
	int ok = 0;
	snprintf(path, sizeof path, "%s/resume-result", pp_env("PAPERPLANE_RUN", "/run/paperplane"));
	FILE *f = fopen(path, "r");
	if (f) {
		if (!fgets(text, sizeof text, f)) text[0] = 0;
		fclose(f);
		unlink(path);
	}
	text[strcspn(text, "\r\n")] = 0;
	/* The screen file's part (RetroArch's resume patch: " screen=<bytes> screen_ms=<ms> screen_from=<how>" after ok):
	 * a line of its own on a test boot only, never in resume_save's. */
	char *scr = strstr(text, " screen=");
	if (scr) {
		long long sb = 0, sms = 0;
		char from[24] = "";
		if (pp_testlog && sscanf(scr, " screen=%lld screen_ms=%lld screen_from=%23s", &sb, &sms, from) >= 2)
			pp_log_event("resume_screen_saved", "bytes=%lld ms=%lld from=%s", sb, sms, from);
		*scr = 0;
	}
	memset(&m, 0, sizeof m);
	snprintf(path, sizeof path, "%s/" PP_RESUME_STATE, pp_games_root());
	if (rc == 0 && sscanf(text, "ok bytes=%lld", &bytes) == 1 && bytes > 0 && stat(path, &st) == 0 && (long long)st.st_size == bytes) {
		m.has_state = 1;
		m.state_size = bytes;
		ok = 1;
	} else if (rc == 0 && !strcmp(text, "fresh")) {
		ok = 1;
	}
	if (ok) {
		snprintf(m.system, sizeof m.system, "%s", req->sys->key);
		snprintf(m.rom, sizeof m.rom, "%s", req->rom);
		snprintf(m.core, sizeof m.core, "%s", core);
		snprintf(m.why, sizeof m.why, "%s", !strcmp(g_poweroff_reason, "hold") ? "hold" : "autooff");
		m.saved_at = (long long)time(NULL);
		keep_title(req, m.title, sizeof m.title);
		m.card = pp_gc_card();
		ok = stat(req->rom, &st) == 0 && pp_resume_core_id(core, &m.core_size, m.core_id, sizeof m.core_id) == 0;
		m.rom_size = ok ? (long long)st.st_size : 0;
		m.rom_mtime = ok ? (long long)st.st_mtime : 0;
	}
	if (ok && m.has_state) {
		const int i = pp_recent_load(pp_games_root(), &list) == 0 ? pp_recent_find(&list, req->rom, m.card) : -1;
		snprintf(path, sizeof path, "%s/" PP_RESUME_STATE, pp_games_root());
		pp_sn_take(&m.note, pp_games_root(), req->sys, req->rom, path, i >= 0 ? &list.e[i].note : NULL);
	}
	int n = ok ? pp_resume_format(&m, buf, sizeof buf) : -1;
	if (n > 0) {
		snprintf(path, sizeof path, "%s/" PP_RESUME_MARKER, pp_games_root());
		snprintf(tmp, sizeof tmp, "%s.tmp", path);
		int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
		ok = fd >= 0 && write(fd, buf, (size_t)n) == n && fsync(fd) == 0;
		if (fd >= 0) close(fd);
		ok = ok && rename(tmp, path) == 0;
		if (!ok) unlink(tmp);
		pp_resume_sync_games(pp_games_root());
	} else {
		ok = 0;
	}
	if (!ok) { /* no marker: no screen picture either */
		snprintf(path, sizeof path, "%s/" PP_RESUME_SCREEN, pp_games_root());
		unlink(path);
	}
	pp_log_event("resume_save", "result='%s' rc=%d marker=%d stop_ms=%llu", text[0] ? text : "none", rc, ok,
	             (unsigned long long)stop_ms);
	return ok;
}
/* The exit save for this launch (switcher.h): every game (RetroArch's or standalone PPSSPP's; never a port or
 * RetroArch's own menu), with "Recent games" on or off (off only hides Recent games), gets PP_SWITCHER_FRAME, the
 * frame file's path under GAMES/PaperPlane/recent, and PP_SWITCHER_LABEL, the Saving label drawn now at this screen's
 * layout (tmpfs), so that the emulator saves its auto state and last frame at its quit (RetroArch's
 * 0008-game-switcher.patch, standalone PPSSPP's patch 0008): what A on Recent games and on a list resumes. An old
 * result goes first. */
static void switcher_prepare(const struct pp_launch_req *req)
{
	char dir[700], label[300], path[300];
	const char *run = pp_env("PAPERPLANE_RUN", "/run/paperplane");
	int x, y;
	g_sw_save = 0;
	if (!req || REQ_NO_STATE(req)) return;
	snprintf(dir, sizeof dir, "%s/" PP_RECENT_DIR, pp_games_root());
	if (mkdir(dir, 0755) != 0 && errno != EEXIST) {
		pp_log("switcher: %s: %s", dir, strerror(errno));
		return;
	}
	pp_recent_frame_name(req->rom, pp_gc_card(), g_sw_frame, sizeof g_sw_frame);
	snprintf(g_sw_frame_env, sizeof g_sw_frame_env, "PP_SWITCHER_FRAME=%s/%s", dir, g_sw_frame);
	snprintf(label, sizeof label, "%s/saving-label", run);
	g_sw_label_env[0] = 0;
	if (pp_sw_saving_label(label, &x, &y) == 0)
		snprintf(g_sw_label_env, sizeof g_sw_label_env, "PP_SWITCHER_LABEL=%d,%d,%s", x, y, label);
	snprintf(path, sizeof path, "%s/switcher-result", run);
	unlink(path);
	g_sw_save = 1;
}

/* The build of emu's program now (resume.h), "" when it can't be read. */
static void core_id(const struct pp_system *sys, const struct pp_emulator *emu, char *id, size_t len)
{
	char path[700];
	long long size;
	if (pp_emu_program(sys, emu, path, sizeof path) != 0 || pp_resume_core_id(path, &size, id, len) != 0) *id = 0;
}

/* A state that did not load: the build of the core that wrote it, and the one there is now. */
static void load_failed_log(const char *event, const char *why, const struct pp_launch_req *req, const struct pp_emulator *emu, const char *wrote)
{
	char now[PP_CORE_ID_LEN];
	core_id(req->sys, emu, now, sizeof now);
	pp_log_event(event, "%ssystem=%s written_by=%s core=%s", why, req->sys->key, *wrote ? wrote : "unknown", *now ? now : "unknown");
}

/* After that game: RetroArch's result, and the game at the front of Recent games (recent.h). "ok" with the state as
 * big as it said: the state and the frame; "fresh" (hardcore) or "unsupported": the frame alone, the game starts
 * fresh from the list; "failed": the game's entry as it was, at the front; no result (a resume request's stop, logged
 * as "resume_request": the game goes on from that state, a switch's relaunch or the resume boot, and its own exit
 * updates the list; a killed or crashed RetroArch) or "none" (no game): nothing changes. A frame RetroArch did not write goes.
 * Returns 1 when the game's state is saved, 0 when it has none to save (fresh, unsupported), -1 when it should have. */
static int switcher_after_game(const struct pp_launch_req *req, int rc, int resume_stop)
{
	static char text[4400];
	static struct pp_recent_entry e;
	static struct pp_recent list;
	char path[700];
	struct stat st;
	const char *root = pp_games_root(), *run = pp_env("PAPERPLANE_RUN", "/run/paperplane");
	long long bytes = -1, screen = 0;
	g_sw_save = 0;
	text[0] = 0;
	snprintf(path, sizeof path, "%s/switcher-result", run);
	FILE *f = fopen(path, "r");
	if (f) {
		if (!fgets(text, sizeof text, f)) text[0] = 0;
		fclose(f);
		unlink(path);
	}
	text[strcspn(text, "\r\n")] = 0;
	memset(&e, 0, sizeof e);
	char *state = strstr(text, " state=");
	if (state) {
		snprintf(e.state, sizeof e.state, "%s", state + 7);
		*state = 0; /* the log's line without the path */
	}
	const char *scr = strstr(text, " screen=");
	if (scr) screen = atoll(scr + 8);
	int ok = !strncmp(text, "ok ", 3) && sscanf(text, "ok bytes=%lld", &bytes) == 1 && e.state[0] == '/' &&
	         stat(e.state, &st) == 0 && (long long)st.st_size == bytes;
	int fresh = !strncmp(text, "fresh ", 6) || !strncmp(text, "unsupported ", 12);
	int failed = !ok && !fresh && text[0] && strcmp(text, "none");
	pp_log_event("switcher_save", "result='%s' rc=%d", text[0] ? text : resume_stop ? "resume_request" : "missing", rc);
	if (!ok && !fresh && !failed) return -1;
	snprintf(path, sizeof path, "%s/" PP_RECENT_DIR "/%s", root, g_sw_frame);
	if (failed) { /* the entry as it was, moved to the front */
		int i = pp_recent_load(root, &list) == 0 ? pp_recent_find(&list, req->rom, pp_gc_card()) : -1;
		if (i < 0) return -1;
		e = list.e[i];
	} else {
		if (!ok) e.state[0] = 0;
		else {
			/* Before Syncthing goes on: a save it brings now is not this game's. */
			const int i = pp_recent_load(root, &list) == 0 ? pp_recent_find(&list, req->rom, pp_gc_card()) : -1;
			if (pp_sn_take(&e.note, root, req->sys, req->rom, e.state, i >= 0 ? &list.e[i].note : NULL)) pp_worker_note_saves();
		}
		if (screen > 0) snprintf(e.frame, sizeof e.frame, "%s", g_sw_frame);
		else unlink(path);
		snprintf(e.rom, sizeof e.rom, "%s", req->rom);
		snprintf(e.system, sizeof e.system, "%s", req->sys->key);
		e.emu = ok ? g_game_emu : NULL;
		if (ok) core_id(req->sys, g_game_emu, e.core_id, sizeof e.core_id);
		e.no_states = !strncmp(text, "unsupported ", 12);
	}
	keep_title(req, e.title, sizeof e.title);
	e.card = pp_gc_card();
	e.played_at = (long long)time(NULL);
	if (pp_recent_played(root, &e) != 0) pp_log("switcher: the list could not be written");
	return failed ? -1 : ok;
}

static void game_lid_tick(pid_t pid, uint64_t *power_down_at, uint64_t *kill_at);
static void game_lid_back(void);
static void loop_begin(int game);
static int loop_wait_ms(uint64_t now);
static void loop_tick(pid_t pid, uint64_t *kill_at);
static void loop_end(const char *why);
static void ra_alsa_line(void);
/* The resume boot's screen picture when it was still being read at the launch's draw (worker.c): drawn once when the
 * read is over, under the same three lines, into the menu's own KMS buffer, which stays on the CRTC until RetroArch
 * puts up its own picture (RetroArch's resume patch holds that until the restored game). Plain writes into memory the
 * menu mapped before the launch, as its every frame on KMS (present()): no ioctl, no master, no mode set, no page
 * flip. Never on fb0 (closed at the launch), at most once, only while RetroArch runs and not after
 * RESUME_LATE_MAX_MS. Once RetroArch has put its own picture up, the menu's buffer is off screen: what is drawn there
 * is not seen, and nothing of RetroArch's is touched. While it is late, each pass of run_game's loop reads an atomic,
 * at least every RESUME_LATE_POLL_MS. Returns 1 while still waiting. A test boot logs resume_screen_late drawn=1, or
 * drawn=0 why=late|bad|none|no_kms (and game_ended, run_game). */
#define RESUME_LATE_POLL_MS 5
#define RESUME_LATE_MAX_MS 10000
static int resume_late_picture(const struct pp_launch_req *req, uint64_t t_launch)
{
	int st = pp_resume_screen_state();
	uint64_t since = pp_now_ms() - t_launch;
	if (st == 1 && since < RESUME_LATE_MAX_MS) return 1;
	const char *why = st == 1 ? "late" : st == 3 ? "bad" : st != 2 ? "none" : !pp_display_is_kms(g_display) ? "no_kms" : NULL;
	if (!why) {
		pp_ui_resuming(req->title, req->sys->title);
		pp_ui_resume_picture(pp_resume_screen_get());
		pp_ui_draw();
		present();
		pp_display_snapshot(g_display, "resume-late"); /* host tests only */
		pp_ui_resume_picture(NULL);
	}
	pp_resume_screen_drop();
	if (pp_testlog) pp_log_event("resume_screen_late", "drawn=%d why=%s since_launch_ms=%llu", !why, why ? why : "-",
	                             (unsigned long long)since);
	return 0;
}

/* The way into the game (g_sw_exit), in run_game's loop from the game's start: the zoom's or the fade's frames
 * (switcher.h) into the menu's KMS buffer, which stays on the CRTC until RetroArch puts up a picture of its own (for A,
 * after its resume hold: the restored game), as resume_late_picture's. Each frame a redraw (redraw_moving: in step
 * with the blank where the card was open at the launch). Then, after the zoom, the Resuming screen's picture alone
 * (pp_ui_resume_quiet: the zoom's last frame), at full brightness, and SW_LABEL_MS after A the Resuming box fading in
 * over it (pp_ui_resume_box), a frame each refresh; after the fade, black (pp_ui_launch_dark), and SW_LABEL_MS after
 * the key the Starting screen fading in from black over SW_FADE_MS, a frame each refresh; for a system slow to start
 * (g_launch_slow) the fade crosses into the Starting screen instead, drawn whole at its end. Otherwise a game up
 * within SW_LABEL_MS is never preceded by a label. The game starts before the first frame is drawn: nothing here is in
 * its way.
 * Each frame is drawn only after pp_display_shown has said the menu's buffer is still on the CRTC: nothing is drawn
 * once RetroArch's picture is up, or once the game has ended. Returns the ms to the next call, or -1 when it is over. */
#define SW_LABEL_MS 1000

/* After the launch, once the game's own picture is up (pp_display_shown: the menu's buffer off the CRTC), the menu's
 * screen as it will be after the game is drawn once into that buffer. RetroArch's CRTC restore at its exit puts the
 * buffer back on screen before the menu takes the display back (take_display_back), so that moment shows the menu,
 * never the launch's last frame (Starting, the zoom's picture, the Resuming box). Checked every GAME_UP_POLL_MS for
 * GAME_UP_MAX_MS after the launch; KMS only (fb0 is closed through the game), and not for the resume boot's launch (the
 * menu's start draws after that game). */
#define GAME_UP_POLL_MS 50
#define GAME_UP_MAX_MS 30000
static int g_up_watch;
static uint64_t g_up_next;

static void game_up_draw(void)
{
	g_up_watch = 0;
	pp_ui_launch_done();
	pp_ui_draw();
	g_prev_valid = 0;
	present();
	pp_display_snapshot(g_display, "game-up"); /* host tests only */
}

static void switcher_exit_end(const char *why);
/* Returns the ms to the next call, or -1 when the watch is over or the zoom's or the fade's frames check it themselves.
 * Leaving Recent games, the game up ends that (switcher_exit_end "shown", which draws the screen). */
static int game_up_tick(uint64_t t_launch)
{
	if (!g_up_watch || (g_sw_exit && pp_sw_exit_running())) return -1;
	uint64_t now = pp_now_ms();
	if (now - t_launch >= GAME_UP_MAX_MS) {
		g_up_watch = 0;
		return -1;
	}
	if (now < g_up_next) return (int)(g_up_next - now);
	if (pp_display_shown(g_display)) {
		g_up_next = now + GAME_UP_POLL_MS;
		return GAME_UP_POLL_MS;
	}
	if (g_sw_exit) switcher_exit_end("shown");
	else game_up_draw();
	return -1;
}

static void switcher_exit_end(const char *why)
{
	if (!g_sw_exit) return;
	anim_end(); /* a run cut short: its line, under the exit's name */
	pp_log_event(g_launch_fade ? "launch_fade" : "switcher_exit", "kind=%s frames=%d label=%d why=%s since_key_ms=%llu box_frames=%d",
	             g_sw_exit == 1 ? "zoom" : g_launch_motion == SHF_LAUNCH_INSERT ? "insert" : g_launch_motion == SHF_LAUNCH_ZOOM ? "cover_zoom" : "fade",
	             g_swx.frames, g_swx.label, why, (unsigned long long)(pp_now_ms() - g_sw_key_ms), g_swx.box);
	pp_sw_exit_end();
#ifdef __linux__
	if (g_launch_niced && setpriority(PRIO_PROCESS, 0, 0) < 0) pp_log("launch nice back: %s", strerror(errno));
#endif
	g_launch_niced = 0;
	g_sw_exit = g_launch_fade = g_launch_slow = g_launch_motion = 0;
	vsync_stop();
	/* RetroArch's picture is up: the menu's screen after the game into the menu's buffer, off screen now. */
	if (!strcmp(why, "shown") && g_up_watch) game_up_draw();
}

/* The way in begun over the game before (quick_leave) has the next one to wait for. */
static int quick_next_waits(void);
static int switcher_exit_done(void)
{
	if (quick_next_waits()) g_swx.held = 1;
	else switcher_exit_end("done");
	return -1;
}

/* Milliseconds to the next frame's time; 0: now. */
static int frame_wait(void)
{
	const uint64_t us = mono_us();
	return us + 500 >= g_next_frame_us ? 0 : (int)((g_next_frame_us - us + 999) / 1000);
}

static int switcher_exit_tick(void)
{
	if (!g_sw_exit) return -1;
	if (g_swx.held) return switcher_exit_done();
	if (pp_sw_exit_running()) {
		const int wait = frame_wait();
		if (wait) return wait;
		if (!pp_display_shown(g_display)) {
			switcher_exit_end("shown");
			return -1;
		}
		g_vsync_pass = 0;
		redraw();
		if (!g_swx.frames++) pp_display_snapshot(g_display, g_sw_exit == 1 ? "zoom" : "fade"); /* host tests only */
		const uint64_t us = mono_us();
		return us >= g_next_frame_us ? 0 : (int)((g_next_frame_us - us + 999) / 1000);
	}
	uint64_t now = pp_now_ms(), label_at = g_sw_key_ms + SW_LABEL_MS;
	if (g_swx.after && now < label_at) return (int)(label_at - now);
	if (g_swx.label) { /* the label's next frame, in step with the refresh as the zoom's */
		const int wait = frame_wait();
		if (wait) return wait;
	}
	if (!pp_display_shown(g_display)) {
		switcher_exit_end("shown");
		return -1;
	}
	g_vsync_pass = 0;
	if (!g_swx.after) { /* the zoom's last frame, or the fade's: black, or the Starting screen it crossed into */
		g_swx.after = 1;
		if (g_sw_exit == 2 && !g_launch_slow) pp_ui_launch_dark(1);
		redraw();
		pp_display_snapshot(g_display, g_sw_exit == 1 ? "resuming" : !g_launch_slow ? "faded"
		                               : g_launch_fade ? "launching" : "starting"); /* host tests only */
		if (g_launch_slow) {
			return switcher_exit_done();
		}
		return (int)(now < label_at ? label_at - now : 0);
	}
	if (!g_swx.label) { /* still loading: the Resuming box, or the Starting screen, fades in */
		g_swx.label = 1;
		pp_sw_box_start();
		if (g_sw_exit == 1) pp_ui_resume_box(1);
		else pp_ui_launch_dark(2);
		pp_log_event(g_launch_fade ? "launch_label" : "switcher_label", "since_key_ms=%llu",
		             (unsigned long long)(now - g_sw_key_ms));
	}
	const int last = !pp_sw_box_running(); /* faded in: this frame draws it whole */
	redraw();
#ifdef PP_HOST
	if (!g_swx.box && getenv("PP_BOX_FREEZE")) pp_display_snapshot(g_display, "box-fade"); /* the fade held part way */
#endif
	g_swx.box++;
	if (last) {
		pp_display_snapshot(g_display, g_sw_exit == 1 ? "resuming-box" : g_launch_fade ? "launching" : "starting"); /* host tests only */
		return switcher_exit_done();
	}
	uint64_t us = mono_us();
	return us >= g_next_frame_us ? 0 : (int)((g_next_frame_us - us + 999) / 1000);
}

/* ---- The games card while the menu runs (gamescard.h). ----
 *
 * The kernel's messages about the second slot only say "look" (g_gc.look): what to do follows from the slot itself
 * (pp_gc_next), in the menu's loop and at a game's end. For a change everything that writes under the games' folders is
 * stopped first (gc_quiet) and nothing starts until the worker is done (games_ready): Files, File transfer, the
 * scraper, Syncthing, the menu's own reads. In a game nothing changes but the return of the card it started from. */
static struct {
	int fd, look;
	int busy;          /* a job on the worker */
	int quiet;         /* gc_quiet's stops are in force */
	int waiting;       /* a card the slot holds back until a restart (pp_gc_waiting), as last seen */
	unsigned changes;
	int written;       /* something of the menu's wrote to the games' folders: synced when it ends */
	int want;          /* the card on (1) or off (0) as the user has just said, not done yet; else -1 */
} g_gc = { .fd = -1, .want = -1 };
#define GC_FILES_MS 1000 /* a Files operation cancelled, its partial file removed */
#define GC_LAUNCH_WAIT_MS 5000
#define GC_PARK_MS 3000

static void saver_end(const char *why);

static void gc_open(void)
{
	g_gc.fd = pp_gc_watch_open();
	g_gc.look = 1;
}

/* 0, or -1 while a Files operation still runs: tried again. sleep: the card may well be the same after it, so a scraper
 * run is only held. */
static int gc_quiet(int sleep)
{
	if (g_gc.quiet) return 0;
	if (pp_fsc_close(GC_FILES_MS) != 0) return -1;
	pp_xsc_stop("card", XSC_STOP_MS);
	if (sleep) pp_scr_hold(PP_SCR_HOLD_CARD);
	else pp_scr_end_now();
	g_gc.quiet = 1;
	atomic_store(&pp_startup.games_ready, 0);
	pp_netapps_hold();
	saver_end("card");
	pp_media_shutdown("card");
	pp_covers_pause(1);
	pp_gi_pause(1);
	return 0;
}

static void gc_loud(void)
{
	if (g_gc.quiet) {
		pp_covers_pause(0);
		pp_gi_pause(0);
	}
	g_gc.quiet = 0;
	atomic_store(&pp_startup.games_ready, 1);
	pp_scr_release(PP_SCR_HOLD_CARD);
	pp_netapps_release();
	pp_netapps_card_follow();
}

static void gc_notice(enum pp_gc_notice n)
{
	if (n == GC_N_REMOVED) pp_ui_toast(T("2nd SD card removed"));
	else if (n == GC_N_UNREADABLE) pp_ui_banner(T("Failed to read 2nd SD card"));
	else if (n == GC_N_READ_ONLY) pp_ui_banner(T("2nd SD card is read-only"));
}

static void gc_job(enum pp_card_job job)
{
	g_gc.busy = 1;
	pp_worker_card(job);
}

/* The worker's job, when it has ended. */
static int gc_take(void)
{
	struct pp_card_done d;
	if (!g_gc.busy || !pp_worker_card_done(&d)) return 0;
	g_gc.busy = 0;
	g_gc.look = 1; /* what has happened meanwhile */
	if (d.job == CARD_JOB_PARK && d.rc != 0) gc_loud(); /* in use somewhere: it stays as it is */
	if (d.job == CARD_JOB_REJOIN || d.job == CARD_JOB_PARK) return 0;
	pp_ui_card_switch(-1);
	if (!g_gc.quiet) return 1; /* no folder changed */
	if (d.news.change == GC_C_CARD) {
		g_gc.changes++;
		pp_scr_end_now(); /* one held through a sleep */
	}
	if (d.news.change != GC_C_NONE) {
		pp_ui_card_changed(d.news.change == GC_C_CARD, &d.roms);
		pp_portmaster_check();
		if (pp_psp_sa_available()) pp_worker_hotkeys(0, pp_psp_sa_right_stick()); /* as at the start: its PPSSPP file */
	}
	gc_loud();
	gc_notice(d.news.notice);
	return 1;
}

#define RENAME_QUIET_MS 2000
#define RENAME_WAIT_MS 15000 /* at most, for the home screen's pictures */
#define RENAME_POLL_MS 250
/* The one-time rename (names_rename.h), as a card's change: with nothing else using the folders, and no list on show that
 * would be read again. */
static int rename_tick(void)
{
	static uint64_t home_ms;
	const uint64_t now = pp_now_ms();
	if (!atomic_load(&pp_startup.rename_due) || !pp_ui_at_home() || g_idle.saver || pp_fsc_busy() || pp_xsc_active() || pp_usc_busy() || pp_scr_active()) {
		home_ms = 0;
		return 0;
	}
	if (!home_ms) home_ms = now;
	if (g_press_ms && now - g_press_ms < RENAME_QUIET_MS) return 0; /* a key meanwhile is lost */
	if (now - home_ms < RENAME_WAIT_MS && !pp_ui_home_settled()) return 0; /* its carts' pictures are asked for by their folders' names */
	if (gc_quiet(0) != 0) return 0;
	pp_startup.card_held = 0;
	gc_job(CARD_JOB_RENAME);
	return 1;
}

/* The card on or off (Settings, or the question's answer), as a card's change, once nothing uses the folders. */
static int gc_switch(void)
{
	const int on = g_gc.want;
	if (!pp_gc_offered()) { /* pulled meanwhile */
		g_gc.want = -1;
		pp_ui_card_switch(-1);
		return 1;
	}
	if (on != pp_gc_in_use()) {
		if (pp_fsc_busy() || pp_xsc_active() || pp_usc_busy() || gc_quiet(0) != 0) return 0;
		pp_startup.card_held = 0;
	}
	g_gc.want = -1;
	gc_job(on ? CARD_JOB_ON : CARD_JOB_OFF);
	return 1;
}

#define ASK_QUIET_MS 500   /* a key meant for the screen under it is no answer */
#define ASK_POLL_MS 100
#define ASK_WAIT_MS 15000  /* at most, for the home screen's pictures */
/* The question about an empty card (pp_gc_asks): over a screen with nothing loading, moving or on it. */
static int gc_ask(void)
{
	static uint64_t home_ms;
	const uint64_t now = pp_now_ms();
	const int ask = pp_gc_asks() && !g_gc.busy && !g_gc.look && g_gc.want < 0;
	if (pp_ui_card_asking()) {
		if (ask) return 0;
		pp_ui_card_ask(0);
		return 1;
	}
	if (!ask || !g_home_drawn || !pp_ui_can_ask() || g_idle.saver || g_idle.screen_off || pp_fsc_busy() || pp_xsc_active() ||
	    pp_usc_busy()) {
		home_ms = 0;
		return 0;
	}
	if (!home_ms) home_ms = now;
	if (g_repeat_btn || (g_press_ms && now - g_press_ms < ASK_QUIET_MS)) return 0;
	if (now - home_ms < ASK_WAIT_MS && pp_ui_at_home() && !pp_ui_home_settled()) return 0;
	home_ms = 0;
	pp_ui_card_ask(1);
	pp_log_event("games_card_ask", NULL);
	return 1;
}

/* The menu's loop, and before a launch. 1 when the screen may have changed. */
static int gc_tick(void)
{
	int dirty = gc_take();
	if (g_gc.busy || !g_settings_loaded || !atomic_load(&pp_startup.systems_queued)) return dirty;
	const enum pp_gc_notice n = pp_worker_card_notice();
	gc_notice(n);
	dirty |= n != GC_N_NONE;
	/* What the menu's own tools wrote goes on the card at their end, as after a game. */
	const int writing = pp_fsc_writing() || pp_xsc_active() || pp_scr_active();
	if (g_gc.written && !writing && pp_gc_in_use()) pp_worker_sync_games();
	g_gc.written = writing;
	if (!g_gc.look) return (g_gc.want >= 0 ? gc_switch() : rename_tick()) || dirty;
	struct pp_gc_slot s;
	pp_gc_slot(&s);
	const enum pp_gc_do what = pp_gc_next(&s, 0, pp_fsc_busy() || pp_xsc_active() || pp_usc_busy());
	if (what == GC_DO_SETTLE) {
		if (gc_quiet(0) != 0) return dirty;
		g_gc.want = -1; /* it was about the card before */
		pp_startup.card_held = 0;
		gc_job(CARD_JOB_SETTLE);
		return 1;
	}
	if (pp_startup.card_held) { /* the start's own look (worker.c card_start), or a game's end before the menu's start */
		pp_startup.card_held = 0;
		pp_netapps_release();
		pp_netapps_card_follow();
	}
	if (pp_startup.card_notice != GC_N_NONE) {
		gc_notice(pp_startup.card_notice);
		pp_startup.card_notice = GC_N_NONE;
		dirty = 1;
	}
	if (what == GC_DO_LATER) return dirty;
	g_gc.look = 0;
	const int waiting = pp_gc_waiting();
	if (waiting && !g_gc.waiting) {
		pp_log_event("games_card_waiting", NULL);
		pp_ui_banner(T("Restart to use 2nd SD card"));
		dirty = 1;
	}
	g_gc.waiting = waiting;
	return dirty;
}

/* A key asks for a game: only once the folders are settled, and not when they have become another card's. */
static int gc_ready(void)
{
	const unsigned before = g_gc.changes;
	const uint64_t until = pp_now_ms() + GC_LAUNCH_WAIT_MS;
	gc_tick();
	while (g_gc.busy && !pp_gc_checking() && pp_now_ms() < until) {
		pp_worker_card_wait(50);
		gc_tick();
	}
	return !g_gc.busy && !g_gc.quiet && g_gc.changes == before;
}

/* In a game, after a message. */
static void gc_in_game(void)
{
	struct pp_gc_slot s;
	g_gc.look = 1;
	gc_take();
	if (g_gc.busy) return;
	pp_gc_slot(&s);
	if (pp_gc_next(&s, 1, 0) == GC_DO_REJOIN) gc_job(CARD_JOB_REJOIN);
	else if (s.gone) pp_log_event("games_card_gone", "in_game=1");
}

/* The game's card is no longer there. */
static int gc_game_card_gone(void)
{
	struct pp_gc_slot s;
	if (g_gc.busy) pp_worker_card_wait(GC_LAUNCH_WAIT_MS);
	gc_take();
	if (g_gc.busy) return 1;
	pp_gc_slot(&s);
	return s.gone;
}

/* A game's end: a card that went or came back in it is settled before Syncthing goes on. 1: it does not go on here. */
static int gc_after_game(void)
{
	struct pp_gc_slot s;
	if (!g_gc.look && !g_gc.busy) return 0;
	if (g_gc.busy) pp_worker_card_wait(GC_LAUNCH_WAIT_MS);
	gc_take();
	pp_gc_slot(&s);
	if (!g_gc.busy && pp_gc_next(&s, 0, 0) != GC_DO_SETTLE) return 0;
	if (g_got_term || g_poweroff_after_game) return 1; /* the power-off ends Syncthing, held as it is, and the mounts */
	gc_tick();
	if (!g_gc.quiet) pp_startup.card_held = 1; /* the menu's start is not over: its first look */
	return 1;
}

/* A sleep in the menu: the card unmounted for it, so that it can be taken out, filled and put back. The wake's look
 * mounts it (gc_tick), with nothing of the wake waiting for it. */
static void gc_park(void)
{
	if (g_game_loop || !pp_gc_in_use() || g_gc.quiet || g_gc.busy || gc_quiet(1) != 0) return;
	gc_job(CARD_JOB_PARK);
	pp_worker_card_wait(GC_PARK_MS);
	gc_take();
	g_gc.look = 1;
}

static int take_battery(void);
static void take_wifi(void);
/* ---- Recent games in a game: Settings > Hotkeys, Switch game, Menu+Select unless changed ("quick switch"). ----
 *
 * The game is paused whole (SIGSTOP, game_stop.h) and the menu's buffer goes on a hardware plane above it, starting as
 * the very frame the game was on (display.h pp_display_cover), which then zooms out into Recent games with that game
 * first (switcher.h). B, Menu or A on it: the zoom back, the plane off, the game goes on (SIGCONT); its display, its
 * sound and its network sessions were never touched. A or Y on another game: that game's zoom or fade starts at once,
 * while the one under it goes on just to save and quit, unseen, as at any stop of the menu's (SIGTERM: 0008's exit
 * save); then the other one starts as from the menu's Recent games, its zoom going on meanwhile (g_next). Quit game's
 * hotkey ends the game the same way, and then the menu shows.
 *
 * Nothing of it runs until the keys come: while a game plays the menu sleeps in poll, and the joypads wake it for its
 * hotkeys alone (input.h pp_input_game_watch). Not for a port or RetroArch's own menu (nothing of them can be saved
 * or resumed), with "Recent games" off, before the game's picture is up, without KMS or a free plane, nor where one of
 * the other hotkeys has one of the two buttons (game_keys_look).
 *
 * The menu makes no sound here: the game keeps the sound card, and a paused one may hold the mixer's lock. */
enum quick_view { QV_NONE, QV_OPEN, QV_BACK /* zooming back into the game */, QV_LEAVE /* it saves and quits */ };
static struct {
	int armed;            /* this game can be switched from */
	enum quick_view view;
	int dirty;            /* something to draw */
	int grabbed;          /* the joypads are the menu's (pp_input_grab) */
	int menu_alone;       /* Menu went down here and nothing since: its release closes */
	int tries;            /* uncovers that failed */
	uint64_t osd;         /* g_osd_until as last drawn: a volume or light step shows */
	uint64_t btn_at;      /* the last press of Switch game's button */
	enum pp_btn rep_btn;  /* a held Left or Right */
	uint64_t rep_since, rep_next;
	struct pp_resume_screen pic; /* the frame it was paused on */
} g_quick;
/* The game to start once this one has ended (quick_leave), started by quick_next_run: outside run_game, so that
 * switching on and on never nests. carried: its way in (g_sw_exit) began in the game before. */
static struct { int set; struct sw_launch l; } g_next;
static int g_sw_carried;

#define QUICK_STOP_MS 150     /* the pause: a frame or two where a thread sits in the kernel */
#define QUICK_CHORD_MS 150    /* Switch game's button may come before the hotkey button by this much */
#define QUICK_UNCOVER_TRIES 5

static int quick_paused(void) { return g_quick.view == QV_OPEN || g_quick.view == QV_BACK; }

/* Quit game's hotkey in PICO-8's own program (g_p8q): it closes at once, whatever it shows. The two buttons in either
 * order, as Switch game's. */
static void p8_quit_event(enum pp_btn b, int pressed, pid_t pid, uint64_t *kill_at)
{
	const uint64_t now = pp_now_ms();
	if (!g_p8q.armed || !pressed || *kill_at) return;
	if (b == (enum pp_btn)g_p8q.quit) {
		g_p8q.quit_at = now;
		if (g_p8q.hold >= 0 && !pp_input_is_held((enum pp_btn)g_p8q.hold)) return;
	} else if (g_p8q.hold < 0 || b != (enum pp_btn)g_p8q.hold || now - g_p8q.quit_at > QUICK_CHORD_MS ||
	           !pp_input_is_held((enum pp_btn)g_p8q.quit)) {
		return;
	}
	pp_log_event("pico8_quit", "why=hotkey");
	game_signal(pid, SIGTERM);
	*kill_at = now + KILL_P8_MS;
}

/* The joypads' buttons that reach the menu while the game has them (input.h): its hotkeys' alone. */
static void game_watch(int on)
{
	if (on && g_p8q.armed) { /* with no hotkey button, every button: Quit game's may be any */
		const int hold = g_p8q.hold >= 0;
		pp_input_game_watch(hold ? (enum pp_btn)g_p8q.hold : BTN_NONE_, hold ? (enum pp_btn)g_p8q.quit : BTN_NONE_, BTN_NONE_);
		return;
	}
	const int q = on && g_quick.armed, d = on && g_dpad.armed;
	pp_input_game_watch(q ? g_quick_hold : d ? g_dpad.hold : BTN_NONE_, q ? g_quick_btn : BTN_NONE_, d ? g_dpad.btn : BTN_NONE_);
}

static void quick_arm(int on)
{
	memset(&g_quick, 0, sizeof g_quick);
	g_quick.armed = on;
}

static void dpad_event(enum pp_btn b, int pressed)
{
	if (!g_dpad.armed || g_quick.view || !pressed || b != g_dpad.btn || !pp_input_is_held(g_dpad.hold)) return;
	g_dpad.on = !g_dpad.on;
	dpad_write(g_dpad.on, "hotkey");
}

/* The game has ended, however it did. */
static void dpad_game_over(void)
{
	if (g_dpad.on) dpad_write(0, "game_ended");
	g_dpad.on = 0;
}

/* The game's own entry on Recent games, from before it started; NULL when it has none. */
static const struct pp_recent_entry *quick_entry(const struct pp_launch_req *req)
{
	static struct pp_recent list;
	const int i = pp_recent_load(pp_games_root(), &list) == 0 ? pp_recent_find(&list, req->rom, pp_gc_card()) : -1;
	return i >= 0 ? &list.e[i] : NULL;
}

/* The way out loses what the player has not saved in the game: Hardcore Mode, no exit save for this launch, or a core
 * that cannot save states, as the game's last exit found. */
static int quick_loses(const struct pp_recent_entry *e) { return !g_sw_save || pp_chv_game_hardcore() || (e && e->no_states); }

/* The size RetroArch showed the game at, from its last exit's frame (resume.h, the header alone). */
static void quick_shown_size(const struct pp_recent_entry *e, struct pp_resume_screen *pic)
{
	uint8_t head[PP_RESUME_SCREEN_HEAD];
	char path[1100];
	struct stat st;
	struct pp_resume_screen s;
	pic->shown_w = pic->shown_h = 0;
	if (!e || !e->frame[0]) return;
	snprintf(path, sizeof path, "%s/%s/%s", pp_games_root(), PP_RECENT_DIR, e->frame);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return;
	if (fstat(fd, &st) == 0 && read(fd, head, sizeof head) == (ssize_t)sizeof head &&
	    pp_resume_screen_head(head, sizeof head, (long long)st.st_size, &s) == 0 && s.shown_w > 0)
		pp_resume_screen_fit(&s, pp_screen.w, pp_screen.h, &pic->shown_w, &pic->shown_h);
	close(fd);
}

/* The menu's own parts back as a game has them (the view over, or never opened). */
static void quick_rest(void)
{
	pp_sw_exit_end();
	pp_ui_switcher_quit();
	vsync_stop();
	g_vsync_in_game = 1;
	pp_status_pause(1);
	pp_input_grab(0);
	pp_ui_osd_expired();
	g_osd_until = 0;
	free((void *)g_quick.pic.px);
	quick_arm(1);
	game_watch(1);
	if (g_dpad.on) dpad_write(1, "back"); /* after the grab's end: the game sees the change */
}

static void quick_open(pid_t pid, const uint64_t *kill_at)
{
	char why[200] = "";
	const uint64_t t0 = mono_us();
	const struct pp_launch_req *req = g_game_req;
	if (*kill_at || g_got_term) return;
	/* Paused before anything else is looked at: a frame it still ran could have the button pressed for the game itself. */
	const char *not = pp_game_stop(pid, g_game_group != 0, QUICK_STOP_MS) < 0 ? "stop" : NULL;
	if (!not) {
		not = !pp_display_is_kms(g_display) ? "no_kms"
		    : pp_display_shown(g_display) || resume_load_pending() ? "starting" : NULL;
		if (not) game_signal(pid, SIGCONT);
	}
	if (not) {
		pp_log_event("quick_open", "ok=0 why=%s", not);
		return;
	}
	if (g_sw_exit) switcher_exit_end("shown"); /* the way into this game, if its end has not been noticed yet */
	g_up_watch = 0;
	game_repeat_stop();
	const uint64_t t1 = mono_us();
	const struct pp_recent_entry *e = quick_entry(req);
	quick_shown_size(e, &g_quick.pic);
	if (pp_display_game_take(g_display, pid, g_game_group != 0, &g_quick.pic, why, sizeof why) < 0) {
		game_signal(pid, SIGCONT);
		pp_log_event("quick_open", "ok=0 why=take %s", why);
		return;
	}
	const uint64_t t2 = mono_us();
	pp_ui_launch_done();
	if (!pp_ui_settings_known()) { /* a resume boot's game: the menu's own start comes after it */
		text_size(g_set.text_size);
		pp_ui_settings_loaded();
	}
	g_vsync_ok = 1;
	g_vsync_in_game = 0;
	g_vbl_valid = 0;
	update_clock();
	take_battery();
	int ok = pp_ui_switcher_game(req, &g_quick.pic, quick_loses(e)) == 0;
	if (ok) { /* the zoom's first frame: the game's own */
		pp_sw_exit_start();
		pp_sw_exit_draw();
		g_prev_valid = 0;
		present();
	}
	const uint64_t t3 = mono_us();
	if (!ok || pp_display_cover(g_display, why, sizeof why) < 0) {
		quick_rest();
		pp_display_cover_let_go(g_display);
		game_signal(pid, SIGCONT);
		pp_log_event("quick_open", "ok=0 why=cover %s", why);
		return;
	}
	pp_sw_exit_start(); /* its clock from here */
	g_next_frame_us = 0;
	g_quick.view = QV_OPEN;
	game_watch(0);
	if (g_dpad.on) dpad_write(0, "recent_games");
	pp_status_pause(0); /* the battery and Wi-Fi as they are now */
	pp_log_event("quick_open", "ok=1 stop_us=%llu take_us=%llu draw_us=%llu cover_us=%llu frame=%dx%d %s",
	             (unsigned long long)(t1 - t0), (unsigned long long)(t2 - t1), (unsigned long long)(t3 - t2),
	             (unsigned long long)(mono_us() - t3), g_quick.pic.w, g_quick.pic.h, why);
	pp_display_snapshot(g_display, "quick-open"); /* host tests only */
}

/* The zoom out over, or cut short by a key. */
static void quick_entered(void)
{
	if (!pp_sw_exit_entering()) return;
	g_quick.dirty = 1;
	anim_end();
	pp_sw_exit_end();
}

/* The paused game asked to stop, under the view: it saves and quits as at any stop of the menu's. */
static void quick_end_game(pid_t pid, uint64_t *kill_at)
{
	pp_display_cover_let_go(g_display);
	game_signal(pid, SIGTERM);
	game_signal(pid, SIGCONT);
	*kill_at = pp_now_ms() + KILL_AFTER_RESUME_MS;
}

/* The game seen again and going on, whatever the view was showing. A plane that does not go: tried again at the next
 * frames, then the game is stopped as by a Power hold in the menu's sense (it saves; the display is then the menu's). */
static void quick_uncover(pid_t pid, uint64_t *kill_at, const char *how)
{
	char why[200] = "";
	const uint64_t t0 = mono_us();
	if (pp_display_uncover(g_display, why, sizeof why) < 0 && ++g_quick.tries < QUICK_UNCOVER_TRIES) {
		pp_log_event("quick_close", "ok=0 how=%s %s", how, why);
		usleep(5000);
		return;
	}
	const int stuck = pp_display_covered(g_display);
	quick_rest();
	if (stuck) quick_end_game(pid, kill_at);
	else game_signal(pid, SIGCONT);
	pp_log_event("quick_close", "ok=%d how=%s uncover_us=%llu %s", !stuck, how, (unsigned long long)(mono_us() - t0), why);
	/* The menu's buffer, off screen again: what the game's end is to show (game_up_draw). The resume boot's game: black,
	 * the menu's start draws after it. */
	if (g_resume_launch) {
		pp_fill(0, 0, pp_screen.w, pp_screen.h, 0x000000);
		g_prev_valid = 0;
		present();
	} else {
		game_up_draw();
	}
}

/* At once, for what does not wait: the game asked to stop for a power-off or the other output, PaperPlane's end. */
static void quick_close_now(pid_t pid, uint64_t *kill_at, const char *how)
{
	while (quick_paused()) quick_uncover(pid, kill_at, how);
}

/* B, Menu, or A on the game itself. */
static void quick_back(void)
{
	quick_entered();
	anim_end();
	if (pp_ui_switcher_back(&g_quick.pic) == 0) pp_sw_exit_start();
	g_quick.view = QV_BACK;
	g_next_frame_us = 0;
}

static int switcher_pick(struct sw_launch *l, const struct pp_launch_req *req, int resume);

/* A or Y on Recent games: the game in req next. This one saves and quits under the menu's picture. */
static void quick_leave(pid_t pid, uint64_t *kill_at, const struct pp_launch_req *req, int resume)
{
	quick_entered();
	if (switcher_pick(&g_next.l, req, resume) < 0) return;
	const struct sw_launch *l = &g_next.l;
	g_next.set = 1;
	g_quick.view = QV_LEAVE;
	quick_end_game(pid, kill_at); /* first: it saves while the zoom runs */
	/* What the zoom or the fade ends on: what run_game shows for that launch. */
	memset(&g_swx, 0, sizeof g_swx);
	if (g_sw_exit == 1) {
		pp_ui_resuming(l->req.title, l->req.sys->title);
		pp_ui_resume_picture(&g_next.l.pic);
		pp_ui_resume_quiet(1);
	} else {
		pp_ui_launching(l->req.title);
		if (g_sw_exit && (l->req.sys->flags & PP_SYS_F_SLOW_START)) {
			pp_sw_exit_over(pp_ui_drawn_apart());
			g_launch_slow = 1;
		}
	}
	if (g_sw_exit) pp_sw_exit_start();
	else redraw(); /* no room for it: the Starting screen at once */
	pp_log_event("quick_switch", "from=%s to=%s resume=%d", g_game_req->sys->key, l->req.sys->key, !l->why);
}

/* Quit game's keys on the view: the paused game saves and quits as from the game itself, under the view, which stays
 * until the menu's screen takes its place. */
static void quick_quit(pid_t pid, uint64_t *kill_at)
{
	if (!quick_paused() || *kill_at) return;
	anim_end();
	pp_sw_exit_end();
	pp_ui_switcher_quit();
	g_quick.view = QV_LEAVE;
	quick_end_game(pid, kill_at);
	pp_log_event("quick_quit", "system=%s", g_game_req->sys->key);
}

/* The next game is off: its way in ends, and the menu's screen is the menu again. */
static void quick_next_drop(const char *why)
{
	if (!g_next.set) return;
	pp_log_event("quick_switch", "dropped=%s", why);
	pp_ui_launch_done();
	pp_sw_exit_end();
	g_sw_exit = g_launch_slow = 0;
	free((void *)g_next.l.pic.px);
	memset(&g_next.l.pic, 0, sizeof g_next.l.pic);
	g_next.set = 0;
}

/* The way into the next game goes on through the end of this one and its own start: a frame, when one is due. */
static void quick_pump(void)
{
	if (quick_next_waits()) switcher_exit_tick();
}

/* A press or a release in a game or on the view (never Power or the volume keys: run_game has them). */
static void quick_press(enum pp_btn b, pid_t pid, uint64_t *kill_at)
{
	struct pp_launch_req req;
	enum pp_setting_id none = SET_COUNT;
	if (g_quick.view != QV_OPEN) return;
	quick_entered();
	g_quick.dirty = 1;
	pp_marquee_restart();
	const enum pp_action act = pp_ui_key(b, 0, &req, &none);
	if (act == ACT_SW_BACK) quick_back();
	else if (act == ACT_SW_RESUME || act == ACT_SW_RESTART) quick_leave(pid, kill_at, &req, act == ACT_SW_RESUME);
}

static void quick_event(enum pp_btn b, int pressed, pid_t pid, uint64_t *kill_at)
{
	const uint64_t now = pp_now_ms();
	if (!g_quick.armed) return;
	if (b == B_POWER || vol_key(b)) {
		g_quick.menu_alone = 0;
		return;
	}
	if (!g_quick.view) {
		if (!pressed) return;
		if (b == g_quick_btn) g_quick.btn_at = now;
		if ((b == g_quick_btn && pp_input_is_held(g_quick_hold)) ||
		    (b == g_quick_hold && pp_input_is_held(g_quick_btn) && now - g_quick.btn_at <= QUICK_CHORD_MS))
			quick_open(pid, kill_at);
		return;
	}
	if (!pressed) {
		if (b == g_quick.rep_btn) g_quick.rep_btn = BTN_NONE_;
		if (b != B_F || !g_quick.menu_alone) return;
		g_quick.menu_alone = 0;
		quick_press(B_B, pid, kill_at); /* Menu alone closes, as in the menu */
		return;
	}
	if (b == g_quick_quit && pp_input_is_held(g_quick_hold)) {
		quick_quit(pid, kill_at);
		return;
	}
	if (b == g_quick_btn && pp_input_is_held(g_quick_hold)) { /* the keys that opened it again: the same */
		g_quick.menu_alone = 0;
		quick_press(B_B, pid, kill_at);
		return;
	}
	g_quick.menu_alone = b == B_F;
	if (b == B_F || b == B_SELECT) return;
	quick_press(b, pid, kill_at);
	if (b == B_LEFT || b == B_RIGHT) {
		g_quick.rep_btn = b;
		g_quick.rep_since = now;
		g_quick.rep_next = now + REPEAT_FIRST_MS;
	}
}

/* The menu's wake pipe while the view is open: a picture is in, a reading came. */
static void quick_woke(void)
{
	drain(g_wake[0]);
	if (pp_status_clock_set()) update_clock();
	take_battery();
	if (pp_wifi_available()) take_wifi();
	g_quick.dirty = 1;
}

/* The view's part of a pass of run_game's loop. Returns the ms to the next one, or -1. */
static int quick_tick(pid_t pid, uint64_t *kill_at)
{
	if (!quick_paused()) return -1;
	if (!g_quick.grabbed) g_quick.grabbed = pp_input_grab(1);
	g_vsync_pass = 0;
	if (g_quick.view == QV_BACK) {
		if (pp_sw_exit_running()) {
			if (frame_wait() == 0) redraw();
			return frame_wait();
		}
		if (pp_sw_exit_kind()) { /* its last frame: the game's own again */
			anim_end();
			pp_sw_exit_draw();
			g_prev_valid = 0;
			present();
			pp_display_snapshot(g_display, "quick-back"); /* host tests only */
		}
		quick_uncover(pid, kill_at, "back");
		return quick_paused() ? 0 : -1;
	}
	uint64_t now = pp_now_ms();
	if (!pp_sw_exit_running()) quick_entered();
	if (g_quick.rep_btn && now >= g_quick.rep_next) {
		if (!pp_input_is_held(g_quick.rep_btn)) {
			g_quick.rep_btn = BTN_NONE_; /* its release was not seen */
		} else {
			quick_press(g_quick.rep_btn, pid, kill_at);
			g_quick.rep_next = now + (now - g_quick.rep_since > REPEAT_FAST_AFTER_MS ? REPEAT_FAST_MS : REPEAT_MS);
		}
	}
	if (g_osd_until && now >= g_osd_until) {
		pp_ui_osd_expired();
		g_osd_until = 0;
	}
	if (g_osd_until != g_quick.osd) {
		g_quick.osd = g_osd_until;
		g_quick.dirty = 1;
	}
	if (now >= g_clock_due) {
		update_clock();
		g_quick.dirty = 1;
	}
	if (pp_ui_animating()) {
		if (frame_wait() == 0) {
			/* Something new for the row while the zoom out is on: into the screen under it. */
			if (pp_sw_exit_entering() && g_quick.dirty) pp_ui_switcher_entering();
			g_quick.dirty = !pp_sw_exit_entering(); /* a slide's end is drawn too, at rest */
			redraw();
		}
		return frame_wait();
	}
	if (g_quick.dirty) {
		g_quick.dirty = 0;
		redraw();
	}
	uint64_t next = g_clock_due;
	if (g_osd_until && g_osd_until < next) next = g_osd_until;
	if (g_quick.rep_btn && g_quick.rep_next < next) next = g_quick.rep_next;
	if (!g_quick.grabbed && now + 20 < next) next = now + 20; /* a button of the two still down */
	if (next == UINT64_MAX) return -1;
	now = pp_now_ms();
	return next <= now ? 0 : next - now > 60000 ? 60000 : (int)(next - now);
}

/* A sleep over the view: what was held was let go in it, and the clock has moved on. */
static void quick_slept(void)
{
	if (!quick_paused()) return;
	g_quick.rep_btn = BTN_NONE_;
	g_quick.menu_alone = 0;
	g_quick.dirty = 1;
	g_vbl_valid = 0;
	update_clock();
}

/* The game has ended. The joypads are everybody's again; a view still open (the game died under it) closes. */
static void quick_game_over(void)
{
	if (!g_quick.armed) return;
	if (quick_paused()) {
		quick_rest();
		pp_display_cover_let_go(g_display); /* or the game's file, still open here, keeps DRM master */
		pp_log_event("quick_close", "ok=1 how=game_ended");
	}
	free((void *)g_quick.pic.px);
	pp_input_grab(0);
	quick_arm(0);
}

static int quick_next_waits(void) { return g_next.set || g_sw_carried; }

static int g_save_looked; /* switcher_pick has done it for the launch that comes now */

/* Before a game that starts from its start: another system's save, when it has none here (save_fetch.h). -1: it could
 * not be written. The game must not start then: the empty save it would make would keep the real one out. */
static int save_ready(const struct pp_launch_req *req)
{
	struct pp_gc_slot s;
	const enum pp_fetch r = pp_save_fetch(pp_games_root(), req->sys, req->rom);
	if (r == PP_FETCH_OK) return 0;
	pp_gc_slot(&s);
	if (s.gone) return 0; /* the start says what it always says without its card */
	pp_ui_banner(r == PP_FETCH_FULL ? T("Failed to copy save (Not enough space)") : T("Failed to copy save"));
	return -1;
}

/* The game that was started from a Power hold's state, or a change of output's, has it: 1; -1 it will not, 0 not yet. */
static int resume_loaded(void)
{
	char path[640], line[300];
	int r = 0;
	/* RetroArch's log; standalone PPSSPP's word (resume_load_pending) */
	snprintf(path, sizeof path, "%s/ppsspp-resume", pp_env("PAPERPLANE_RUN", "/run/paperplane"));
	const int sa = pp_emu_standalone(g_game_emu);
	FILE *f = fopen(sa ? path : ra_log_path(), "r");
	if (!f) return 0;
	while (!r && fgets(line, sizeof line, f)) {
		const char *load = sa || !strncmp(line, "PP_RESUME ", 10) ? strstr(line, "load=") : NULL;
		if (load) r = !strncmp(load, "load=ok", 7) ? 1 : -1;
	}
	fclose(f);
	return r;
}

/* The state a Power hold or a change of output saved becomes the game's exit save, in Recent games too, once the game has it.
 * Nothing else names it (a hold's marker is gone since the start, worker.c resume_check): after a crash or an empty battery
 * the older exit save was all that A had. An exit save that is newer is the resumed game's own, and stays. */
#define RESUME_PLACE_POLL_MS 500
static void resume_place_kept(const struct pp_launch_req *req)
{
	static char held[4096], state[4096], dir[4096];
	static struct pp_recent list;
	static struct pp_recent_entry e;
	const char *root = pp_games_root();
	struct stat a, b;
	snprintf(held, sizeof held, "%s/" PP_RESUME_STATE, root);
	if (stat(held, &a) != 0 || a.st_size == 0 || pp_exit_state_path(root, req->sys, g_game_emu, req->rom, state, sizeof state) != 0) return;
	if (stat(state, &b) == 0 && b.st_size > 0 && b.st_mtime >= a.st_mtime) return;
	snprintf(dir, sizeof dir, "%.*s", (int)(strrchr(state, '/') - state), state);
	mkdir(dir, 0755); /* there already but for a system never played */
	const int rc = rename(held, state);
	if (rc == 0) pp_resume_sync_games(root); /* or a power cut in the next half minute may leave neither of the two */
	pp_log_event("exit_state_resumed", "ok=%d system=%s", rc == 0, req->sys->key);
	if (rc != 0) {
		pp_log("resume: %s: %s", state, strerror(errno));
		return;
	}
	const int i = pp_recent_load(root, &list) == 0 ? pp_recent_find(&list, req->rom, pp_gc_card()) : -1;
	memset(&e, 0, sizeof e);
	if (i >= 0) e = list.e[i];
	snprintf(e.rom, sizeof e.rom, "%s", req->rom);
	snprintf(e.system, sizeof e.system, "%s", req->sys->key);
	snprintf(e.state, sizeof e.state, "%s", state);
	e.emu = g_game_emu;
	core_id(req->sys, g_game_emu, e.core_id, sizeof e.core_id);
	e.no_states = 0;
	keep_title(req, e.title, sizeof e.title);
	e.card = pp_gc_card();
	e.played_at = (long long)time(NULL);
	e.note = g_place_note;
	if (pp_recent_played(root, &e) != 0) pp_log("switcher: the list could not be written");
}

/* Back in the menu at the same place: the menu keeps running through the game, with its
 * lists in memory. It only gives up the display. req NULL: RetroArch's own menu, with no game
 * ("RetroArch settings"), run and ended the same way. */
static void run_game(const struct pp_launch_req *req)
{
	struct pollfd pfd[PP_MAX_INPUT_FDS + 4];
	int fds[PP_MAX_INPUT_FDS];
	struct pp_key_event ev[16];
	char core[700] = "";
	/* A port (ports.h): no core, no RetroArch settings, no read-ahead; the same hand-over and loop. A standalone PSP
	 * game (psp_sa.h): no core and no RetroArch settings either, and its own process group as a port's. */
	int port = 0;
	const int looked = g_save_looked;
	g_save_looked = 0; /* another game can be picked while this one runs */
	port = req && (req->sys->flags & PP_SYS_F_PORTS);
	g_game_emu = emu_wanted(req);
	const int sa = pp_emu_standalone(g_game_emu);
	const int p8 = g_game_p8 = p8_wanted(req); /* PICO-8 itself (pico8.h): likewise */
	const int own = port || sa || p8;

	if (pp_cap.readahead && !port && !p8) pp_readahead_launch_begins(); /* it reads on through the waits below, to the hand-over (readahead.h) */
	if (req && !port && !p8 && pp_emu_program(req->sys, g_game_emu, core, sizeof core) < 0) {
		char text[160];
		const char *file = strrchr(core, '/') ? strrchr(core, '/') + 1 : core;
		pp_log_event("game_no_core", "system=%s core=%s", req->sys->key, file);
		snprintf(text, sizeof text, T("No core for this system: %s"), file);
		if (!g_resume_launch) pp_ui_banner(text);
		return;
	}
	if (req && !own && !looked && !g_resume_load[0] && save_ready(req) < 0) return;
	hdmi_check_output("game_launch", 0); /* never a launch onto an absent TV (hdmi_check_output) */
	g_game_req = req;
	g_poweroff_after_game = 0;
	g_resume_asked = 0;
	int scr = 0; /* the resume launch's screen picture at its draw: pp_resume_screen_state */
	if (g_resume_launch) {
		/* The resume boot's launch (resume_launch): before the menu's start, no theme, no title bar; the text
		 * size only. "Resuming", the name, the system, over the game's last frame when it is read. Never waited
		 * for: where the launch waits for the GPU's module anyway (the RG SP, about 87 ms from here), the draw
		 * waits inside that wait for the picture or the module, whichever comes first; elsewhere at once. Still
		 * being read: drawn later (resume_late_picture). */
		text_size(g_set.text_size);
		if (pp_cap.gpu_modules) {
			int grc;
			uint64_t waited;
			while (pp_resume_screen_state() == 1 && !strcmp(pp_gpu_module_wait(2, &grc, &waited), "timeout")) {}
		}
#ifdef PP_HOST
		/* Host tests only (PP_FAKE_SCREEN_WAIT=1): the draw holds until the read is done (at most 5 s), so a test of
		 * a read picture (screen=ready or bad) never depends on the host's load. The device never waits here. */
		if (getenv("PP_FAKE_SCREEN_WAIT"))
			for (int i = 0; i < 5000 && pp_resume_screen_state() == 1; i++) usleep(1000);
#endif
		scr = pp_resume_screen_state();
		if (pp_startup.resume_state_kept) pp_ui_launching(req->title); /* from its start */
		else pp_ui_resuming(req->title, req->sys->title);
		pp_ui_resume_picture(pp_resume_screen_get());
	} else if (g_switch_launch == 1) {
		/* The game again after the output changed (switch_relaunch): Resuming, the name, the system, no picture. */
		pp_ui_resuming(req->title, req->sys->title);
		pp_ui_resume_picture(NULL);
	} else if (g_sw_resume) {
		/* A from Recent games (switcher_launch): Resuming, the name, the system, over the game's last frame. */
		pp_ui_resuming(req->title, req->sys->title);
		pp_ui_resume_picture(g_sw_pic);
	} else {
		pp_ui_launching(req ? req->title : T("RetroArch settings"));
	}
	/* The key's time: the label's clock for a fade (switcher_exit_tick) and the launch's line after the start. A launch
	 * no key asked for (the resume boot's, the game again after an output change) has none. */
	const uint64_t key_ms = g_resume_launch || g_switch_launch ? 0 : g_sw_exit ? g_sw_key_ms : g_press_ms;
	g_press_ms = 0;
	/* Leaving Recent games: its screen stays up to the game's start, then the zoom or the fade (switcher_exit_tick).
	 * Not where the output has changed since (the screen's size). */
	if (g_sw_exit && !pp_sw_exit_kind()) {
		pp_sw_exit_end();
		g_sw_exit = 0;
	}
	if (g_sw_exit == 1) pp_ui_resume_quiet(1);
	/* A launch from a list (a game, a port, RetroArch settings): the screen as it is stays up to the game's start, then
	 * fades to black as Y's fade, on KMS (decided after the hand-over below). The resume boot's launch and the game again
	 * after an output change: their Resuming screen at once. */
	int fade = !g_sw_exit && !g_resume_launch && !g_switch_launch && !g_sw_resume;
	/* N64, Dreamcast, PSP: the Starting screen fades in with the fade to black (g_launch_slow). */
	const int slow = req && (p8 || (req->sys->flags & PP_SYS_F_SLOW_START)); /* PICO-8's own start: about 4 s */
	/* A RetroArch game after a start that ends in black fades in (PP_GAME_FADE_IN_MS); not after the Resuming screen, and
	 * not from a state (PP_RESUME_LOAD: RetroArch holds the picture until the restored game, which has no blank first
	 * frames to hide, and the fade's clock would run out during the hold). */
	g_fade_in = req && !own && !g_resume_launch && !g_switch_launch && !g_sw_resume && !g_resume_load[0];
	if (!g_sw_exit && !fade) {
		g_vsync_skip = 1; /* "Resuming" at once: no wait on the way into a game */
		redraw();
		pp_display_snapshot(g_display, "launching");
	}
	int scr_late = g_resume_launch && scr == 1;
	if (g_resume_launch) {
		pp_ui_resume_picture(NULL);
		if (!scr_late) pp_resume_screen_drop();
	}
	if (g_sw_resume && !g_sw_exit) pp_ui_resume_picture(NULL);
	switcher_prepare(req);
	/* The button sounds give the PCM up too (a sound playing ends first), checked again right before the game starts.
	 * The helper goes first, and is waited for: RetroArch opens the same PCM. */
	pp_uisound_release_begin("game");
	pp_media_shutdown("game");
	pp_covers_pause(1); /* the cover cache reads and writes nothing while a game runs (covers.h) */
	pp_ui_themes_stop(); /* never a community theme's build while a game runs (themes_dir.h) */
	log_latency("game_launch");
	if (req) {
		char extra[40] = "";
		/* A test boot: the screen picture at the draw (ready, late: still being read, bad, none). */
		if (g_resume_launch && pp_testlog)
			snprintf(extra, sizeof extra, " resume=1 screen=%s", scr == 2 ? "ready" : scr == 1 ? "late" : scr == 3 ? "bad" : "none");
		else if (g_resume_launch)
			snprintf(extra, sizeof extra, " resume=1");
		else if (g_switch_launch)
			snprintf(extra, sizeof extra, " switch=1%s output=%s", g_switch_launch == 2 ? " fresh=1" : "", g_tv ? "tv" : "panel");
		else if (g_sw_resume)
			snprintf(extra, sizeof extra, " switcher=1");
		if (port) pp_log_event("port_launch", "script=%s", req->rom);
		else if (sa) pp_log_event("game_launch", "system=%s emulator=standalone rom=%s%s", req->sys->key, req->rom, extra);
		else if (p8) pp_log_event("game_launch", "system=%s emulator=pico8 splore=%d rom=%s%s", req->sys->key, pp_pico8_is_splore(req->rom), req->rom, extra);
		else pp_log_event("game_launch", "system=%s core=%s rom=%s%s", req->sys->key, core, req->rom, extra);
	}
	else pp_log_event("ra_menu_launch", "saved=%d", atomic_load(&pp_startup.ra_saved));
	if (pp_chip->sleep_tests) {
		loop_begin(req != NULL); /* the test-only sleep loop: 12 s from here */
	}
	if (g_settings_due) { pp_worker_save_settings(&g_set); g_settings_due = 0; }
	pp_worker_pause(1);
	pp_worker_flush_log();
	pp_gi_pause(1);
	pp_status_pause(1);
	pp_performance_on();
	if (pp_cap.gpu_modules) {
		/* The GPU's module (platform.h; a device whose fact PP_GPU_MODULES names one): loaded long
		 * before in practice; waited for, never for long. since_game_exit_ms: the speaker's wait
		 * (50 ms, kernel patch 2010) comes back after 5 s without sound. */
		int grc;
		uint64_t waited;
		const char *gpu = pp_gpu_module_wait(PP_GPU_WAIT_MS, &grc, &waited);
		pp_log_event("game_prepare", "gpu=%s gpu_rc=%d gpu_wait_ms=%llu since_game_exit_ms=%lld", gpu, grc,
		             (unsigned long long)waited, g_last_game_exit ? (long long)(pp_now_ms() - g_last_game_exit) : -1LL);
	}
	if (req && req->sys && (req->sys->flags & PP_SYS_F_GPU_TOP)) pp_gpu_game_top(1); /* kernel_mainline.h */
#ifdef PP_GPU_GAME_LOG
	pp_gpu_game_log("launch"); /* test boots, after the GPU's modules, whose devfreq device it reads (kernel_mainline.h) */
#endif

	/* On the TV with its sound card still loading (the first minute after the first plug): the game waits for it, at
	 * most PP_HDMI_SOUND_WAIT_MS, so that its sound goes to the TV. */
	if (g_tv && pp_hdmi_sound_busy()) {
		uint64_t t0 = pp_now_ms();
		int done = pp_hdmi_sound_wait(PP_HDMI_SOUND_WAIT_MS);
		pp_log_event("game_prepare", "hdmi_sound=%s wait_ms=%llu", done ? "ready" : "timeout",
		             (unsigned long long)(pp_now_ms() - t0));
	}
	hdmi_sound_done();
	hand_over_to_kms();
	if (g_resume_launch) hdmi_watch_for_resume(); /* the resumed game's plugs too (above) */
#ifdef PP_GPU_GAME_LOG
	pp_gpu_game_log("handover");
#endif
	quick_pump();
	if ((g_sw_exit || fade) && !pp_display_is_kms(g_display)) {
		/* fb0, closed at the launch: no drawing after it. The launch's own screen now, as before. */
		pp_sw_exit_end();
		g_sw_exit = fade = 0;
		pp_ui_resume_quiet(0);
		g_vsync_skip = 1;
		redraw();
		pp_display_snapshot(g_display, "launching");
		if (g_sw_resume) pp_ui_resume_picture(NULL);
	}
	/* After the hand-over: its KMS fd keeps the card open, so this close runs no lastclose. On the way into the game it
	 * stays open to the end of the zoom or the fade and its label; a card not open now is not opened in the game
	 * (vsync_take): an open then could take master before RetroArch's own open. */
	if (!g_sw_exit && !fade) vsync_stop();
	g_vsync_in_game = 1;
	g_pad_shared = 0; /* write_runtime_cfg says (a port or a standalone game: never) */
	if (!port) pp_chv_game_prepare(req ? req->sys : NULL, g_game_emu);
	game_keys_look(req ? req->sys : NULL);
	const char *runtime_cfg = own ? NULL : write_runtime_cfg(req);
	if (pp_display_is_kms(g_display)) {
		if (pp_display_release_for_game(g_display) < 0) pp_log("drop master: %s", strerror(errno));
	} else {
		pp_display_close(g_display);
		g_display = NULL;
	}
	drain(g_sig[0]);
	quick_pump();

	if (pp_cap.readahead && !port && !p8) pp_readahead_stop("launch"); /* the hand-over: the game reads what is left itself (readahead.h) */
	/* The PCM free before the game opens it: closed by now unless a sound was still playing, then cut (no wait). */
	pp_uisound_release("game", 0);
	pp_netapps_hold(); /* Tailscale and Syncthing still for the whole game (netapps.h) */
	pp_scr_hold(PP_SCR_HOLD_GAME); /* the scraper too (scraper.h) */
	uint64_t t_launch = pp_now_ms();
	pid_t pid;
	g_game_t_launch = t_launch;
	g_switch_deferred = 0;
	if (port) pid = spawn_port(req);
	else if (sa) pid = spawn_sa(req);
	else if (p8) pid = spawn_p8(req);
	else pid = spawn_game(req, core, runtime_cfg);
	g_fade_in = 0;
	if (pid < 0) pp_log("fork: %s", strerror(errno));
	/* The menu's key-to-start time: nothing is drawn between the key and here on KMS. -1: no key asked for it. */
	pp_log_event("game_spawn", "since_key_ms=%lld", key_ms ? (long long)(pp_now_ms() - key_ms) : -1LL);
	if (pid > 0) pp_chv_game_started(); /* beside the game, which may already be asking: the socket is open (cheevos.h) */
	g_up_watch = pid > 0 && pp_display_is_kms(g_display) && !g_resume_launch;
	g_up_next = 0;
	const int carried = g_sw_carried; /* the zoom or the fade began over the game before: it only goes on */
	g_sw_carried = 0;
	if (!carried) memset(&g_swx, 0, sizeof g_swx);
	if (fade && pid > 0) {
		/* The screen as it is (pp_frame: what the last copy put up), kept for the fade; copied after the start, so the
		 * game never waits for it. From the Shelf with a launch motion (insert, zoom): the screen without the selected
		 * cart instead, drawn now (after the start), the motion's frames over it, then the fade. */
		const size_t px = (size_t)pp_screen.w * (size_t)pp_screen.h;
		pp_px *under = malloc(px * sizeof *under);
		int motion_ms = 0;
		const int motion = req && !own ? pp_ui_shelf_motion(&motion_ms, under) : SHF_LAUNCH_FADE;
		if (under && motion == SHF_LAUNCH_FADE) memcpy(under, pp_frame, px * sizeof *under);
		pp_px *over = slow && under ? pp_ui_drawn_apart() : NULL;
		int held = motion != SHF_LAUNCH_FADE ? pp_sw_exit_motion(under, motion_ms, shelf_motion_draw, shelf_motion_rect, over)
		                                     : pp_sw_exit_fade_from(under, over);
		if (held == 0) {
			g_launch_motion = motion != SHF_LAUNCH_FADE ? motion : 0;
#ifdef __linux__
			/* The calling thread only (a thread's nice value on Linux): the menu's drawing yields to the game. */
			g_launch_niced = g_launch_motion && setpriority(PRIO_PROCESS, 0, LAUNCH_NICE) == 0;
#endif
			g_sw_exit = 2;
			g_launch_fade = 1;
			g_launch_slow = slow;
			g_sw_key_ms = key_ms ? key_ms : t_launch; /* a launch after a state that did not load: from now */
		} else {
			redraw(); /* no room for it: the Starting screen, as before */
			vsync_stop();
		}
	} else if (fade) {
		vsync_stop();
	} else if (g_sw_exit == 2 && slow && pid > 0 && !carried) { /* Y on Recent games: into the Starting screen as well */
		pp_sw_exit_over(pp_ui_drawn_apart());
		g_launch_slow = 1;
	}
	if (!g_sw_exit || pid <= 0) switcher_exit_end("no_game");
	else if (!carried) pp_sw_exit_start();
	g_game_group = own && pid > 0 ? pid : 0;
	quick_arm(pid > 0 && g_quick_keys && pp_display_is_kms(g_display));
	const int hotkeys = g_quick.armed || g_dpad.armed || g_p8q.armed;
	if (hotkeys) game_watch(1);

	int status = 0, reaped = pid < 0;
	uint64_t power_down_at = 0, kill_at = 0, stop_asked = 0, first_probe_at = 0;
	/* Test boots on the H700 only (ports.h). */
	uint64_t pm_size_at = pp_on_h700() && port && pp_testlog && pid > 0 ? t_launch + PP_PORTS_PM_SIZE_AT_MS : 0;
	int nfds = pp_input_fds(fds, PP_MAX_INPUT_FDS, !hotkeys);
	int place = (g_resume_launch || g_switch_launch) && g_resume_load[0]; /* until the game has it (resume_place_kept) */
	game_repeat_stop();
	g_game_loop = 1;
	while (!reaped) {
		if (scr_late) scr_late = resume_late_picture(req, t_launch);
		int n = 0;
		pfd[n].fd = g_sig[0]; pfd[n++].events = POLLIN;
		for (int i = 0; i < nfds; i++) { pfd[n].fd = fds[i]; pfd[n++].events = POLLIN; }
		int n_in = n, hdmi_i = -1; /* the HDMI uevents after the keys (hdmi.h) */
		if (g_hdmi_fd >= 0) { hdmi_i = n; pfd[n].fd = g_hdmi_fd; pfd[n++].events = POLLIN; }
		int card_i = -1;
		if (g_gc.fd >= 0) { card_i = n; pfd[n].fd = g_gc.fd; pfd[n++].events = POLLIN; }
		int wake_i = -1; /* the menu's own wake pipe, for Recent games over the game */
		if (quick_paused()) { wake_i = n; pfd[n].fd = g_wake[0]; pfd[n++].events = POLLIN; }
#define GAME_N_IN n_in
		uint64_t now = pp_now_ms();
		int timeout = -1;
		if (power_down_at) timeout = (int)(now >= power_down_at + POWER_HOLD_IN_GAME_MS ? 0 : power_down_at + POWER_HOLD_IN_GAME_MS - now);
		if (kill_at) timeout = 200;
		if (g_switch_deferred && (timeout < 0 || timeout > 100)) timeout = 100;
		if (g_hdmi_recheck_game && (timeout < 0 || timeout > 50)) timeout = 50; /* its end (game_recheck_tick) */
		if (g_hdmi_first_due && (timeout < 0 || timeout > HDMI_FIRST_POLL_MS)) timeout = HDMI_FIRST_POLL_MS;
		if (scr_late && (timeout < 0 || timeout > RESUME_LATE_POLL_MS)) timeout = RESUME_LATE_POLL_MS;
		const int loaded = place && !kill_at ? resume_loaded() : 0; /* however long the load takes; being stopped, it may save anew */
		if (loaded) {
			if (loaded > 0) resume_place_kept(req);
			place = 0;
		}
		if (place && (timeout < 0 || timeout > RESUME_PLACE_POLL_MS)) timeout = RESUME_PLACE_POLL_MS;
		if (pm_size_at) {
			int t = now >= pm_size_at ? 0 : (int)(pm_size_at - now);
			if (timeout < 0 || t < timeout) timeout = t;
		}
		if (pp_chip->sleep_tests) {
			{
				int t = loop_wait_ms(now); /* the sleep loop, test only: -1 without its word */
				if (t >= 0 && (timeout < 0 || t < timeout)) timeout = t;
			}
		}
		{
			int t = game_repeat_wait(now); /* a held volume key's next step: -1 while none is */
			if (t >= 0 && (timeout < 0 || t < timeout)) timeout = t;
		}
#ifdef PP_HOST
		timeout = 5;
		{
			enum pp_btn fb; int fp;
			while (pp_fake_ingame(&fb, &fp)) {
				if (vol_key(fb)) game_volume_key(fb, fp);
				if (fb == B_POWER) game_power(fp, pid, &power_down_at, &kill_at);
				dpad_event(fb, fp);
				quick_event(fb, fp, pid, &kill_at);
				p8_quit_event(fb, fp, pid, &kill_at);
			}
			const char *snap = pp_fake_ingame_snap();
			if (snap) pp_display_snapshot(g_display, snap);
		}
#endif
		if (g_sw_exit) { /* leaving Recent games: its next frame */
			int t = switcher_exit_tick();
			if (t >= 0 && (timeout < 0 || t < timeout)) timeout = t;
		}
		{
			int t = quick_tick(pid, &kill_at); /* Recent games over the game */
			if (t >= 0 && (timeout < 0 || t < timeout)) timeout = t;
		}
		{
			int t = game_up_tick(t_launch); /* the game's picture up: the menu's screen after it, off screen */
			if (t >= 0 && (timeout < 0 || t < timeout)) timeout = t;
		}
		/* Never leave this loop with RetroArch still running: a failed poll waits a little and
		 * goes round, and the stop and kill below still apply. */
		if (poll(pfd, (nfds_t)n, timeout) < 0) {
			if (errno != EINTR) usleep(10000);
			for (int i = 0; i < n; i++) pfd[i].revents = 0;
		}
		if (pfd[0].revents & POLLIN) drain(g_sig[0]);
		if (wake_i >= 0 && (pfd[wake_i].revents & POLLIN)) quick_woke();
		if (card_i >= 0 && (pfd[card_i].revents & POLLIN) && pp_gc_watch_read(g_gc.fd)) gc_in_game();
		if (hdmi_i >= 0 && (pfd[hdmi_i].revents & POLLIN) && pp_hdmi_uevent_read(g_hdmi_fd)) {
			if (g_hdmi_first_in_game && pp_hdmi_probe_busy()) g_hdmi_recheck_game = 1; /* the status at its end */
			else game_hdmi_check(pid, &kill_at, "event");
		} else if (g_switch_deferred) game_hdmi_check(pid, &kill_at, "deferred");
		game_recheck_tick(pid, &kill_at);
		if (!kill_at && hdmi_first_due_now(pp_now_ms(), &first_probe_at)) {
			pp_log_event("hdmi_first_probe", "in_game=1 after_launch_ms=%llu", (unsigned long long)(pp_now_ms() - t_launch));
			hdmi_probe(1);
			g_hdmi_recheck_game = 1; /* its end: game_recheck_tick */
		}
		int ended = 0;
		for (int i = 1; i < GAME_N_IN; i++) {
			if (!(pfd[i].revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL))) continue;
			int got = pfd[i].revents & POLLNVAL ? 0 : pp_input_read(pfd[i].fd, ev, 16);
			for (int k = 0; k < got; k++) {
				if (vol_key(ev[k].btn)) game_volume_key(ev[k].btn, ev[k].pressed);
				if (ev[k].btn == B_POWER) game_power(ev[k].pressed, pid, &power_down_at, &kill_at);
				dpad_event(ev[k].btn, ev[k].pressed);
				quick_event(ev[k].btn, ev[k].pressed, pid, &kill_at);
				p8_quit_event(ev[k].btn, ev[k].pressed, pid, &kill_at);
			}
			if (pfd[i].revents & (POLLHUP | POLLERR | POLLNVAL)) { pp_input_ended(pfd[i].fd); ended = 1; }
		}
		if (ended || hotkeys) nfds = pp_input_fds(fds, PP_MAX_INPUT_FDS, !hotkeys); /* a removed node (input.h pp_input_ended), or a controller's new one */
		{
			/* The lid (PP_CAP_LID): its events came with the keys, a close sleeps as a Power tap. */
			if (pp_cap.lid) game_lid_tick(pid, &power_down_at, &kill_at);
			if (pp_chip->sleep_tests) {
				loop_tick(pid, &kill_at); /* the sleep loop, test only */
			}
		}
		game_repeat_tick(); /* after the lid and the keys: a sleep or Power has stopped it */
		now = pp_now_ms();
#ifdef PP_HOST
		now = pp_fake_timers_now(now, 1);
		const uint64_t timers_at = now;
#endif
		if (pm_size_at && now >= pm_size_at) {
			pp_ports_pm_size_log(pid, "run");
			pm_size_at = 0;
		}
		if (power_down_at && now >= power_down_at + POWER_HOLD_IN_GAME_MS) {
			power_down_at = 0;
			if (!kill_at && req && !port && !p8) { /* a game: power off (resume into game) */
				stop_to_power_off(pid, &kill_at, "hold");
			} else if (!kill_at) { /* RetroArch's own menu, or a port: back to the menu. Already stopping: a second SIGTERM would lose the save */
				pp_log("asking the game to stop: Power held");
				quick_close_now(pid, &kill_at, "hold");
				game_signal(pid, SIGTERM); /* RetroArch writes the save on the way out */
				kill_at = now + KILL_AFTER_MS;
			}
		}
		/* PaperPlane signals the whole session at power-off, so RetroArch already has its
		 * SIGTERM. A second one would make it exit at once, without saving. */
		if (g_got_term && !kill_at) {
			quick_close_now(pid, &kill_at, "term"); /* its SIGTERM waits while it is paused */
			if (g_game_group) game_signal(pid, SIGTERM); /* a port's own group is not the session's */
			kill_at = now + KILL_AFTER_MS; /* PaperPlane's shutdown waits as long for a game (shutdown.sh), save or not */
		}
		if (kill_at && !stop_asked) stop_asked = now;
		if (kill_at && now >= kill_at) {
			pp_log("game did not stop, killing it");
			game_signal(pid, SIGKILL);
			kill_at = now + 60000;
		}
		pid_t r = waitpid(pid, &status, WNOHANG);
		if (r == pid) reaped = 1;
#ifdef PP_HOST
		pp_fake_timers_ran(timers_at);
#endif
	}
	if (scr_late) { /* RetroArch ended while the picture was still being read */
		pp_resume_screen_drop();
		if (pp_testlog) pp_log_event("resume_screen_late", "drawn=0 why=game_ended");
	}
	if (g_next.set && (g_got_term || g_poweroff_after_game)) quick_next_drop("stop");
	if (g_next.set && gc_game_card_gone()) quick_next_drop("games_card");
	int next = g_next.set; /* left for another game: its zoom or fade goes on through all that follows */
	dpad_game_over();
	quick_game_over();
	if (hotkeys) game_watch(0);
	if (!next) switcher_exit_end("ended");
	g_up_watch = 0;
	g_vsync_in_game = 0;
	game_repeat_stop(); /* nothing of it carries into the menu */
	g_hdmi_recheck_game = 0; /* a recheck still running: the menu takes its end (hdmi_probe_done) */
	g_hdmi_first_in_game = 0;
	g_game_loop = 0;
	if (pm_size_at && g_game_group) pp_ports_pm_size_log(g_game_group, "ended"); /* what is left of it (ports.h) */
	if (g_game_group) {
		/* What the port left running (gptokeyb, a daemon its game started): nothing outlives it. Then what it left
		 * mounted (a runtime's squashfs, a bind): GAMES free again (ports.h). */
		pid_t group = g_game_group;
		pp_ports_group_end(group, stop_asked != 0); /* gone before the display is taken back (ports.h) */
		g_game_group = 0;
		if (port) pp_ports_mounts_after(group);
	}

	uint64_t t_exit = pp_now_ms();
	g_last_game_exit = t_exit;
	pp_chv_game_ended();
	int rc = pid < 0 ? -1 : WIFEXITED(status) ? WEXITSTATUS(status)
	                     : WIFSIGNALED(status) ? 128 + WTERMSIG(status) : -1;
	/* How long RetroArch took to close after it was asked: on the device, the time its saves took. */
	if (stop_asked)
		pp_log_event("game_stop", "after_ms=%llu killed=%d", (unsigned long long)(t_exit - stop_asked),
		             WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL);
	pp_log_event(port ? "port_exit" : "game_exit", "rc=%d ran_ms=%llu", rc, (unsigned long long)(t_exit - t_launch));
#ifdef PP_GPU_GAME_LOG
	pp_gpu_game_log("exit");
#endif
	pp_gpu_game_top(0); /* what pp_gpu_game_top(1) changed, put back (kernel_mainline.h) */
	if (!own) log_ra_markers();
	else if (port && pp_on_h700() && pp_testlog) pp_ports_log_sdl_lines(req->rom); /* H700 test boots: SDL's frame lines (ports.h) */
	if (pp_chip->sleep_tests) {
		loop_end("game_exit"); /* the sleep loop, test only */
		ra_alsa_line();
	}
	/* A stop with a resume request (a power-off, a switch of output): RetroArch saved the resume state, not the
	 * switcher's (switcher_after_game). */
	int resume_stop = g_resume_asked || (g_switch.asked && g_switch.resume);
	int marker = g_resume_asked && resume_marker(req, core, rc, stop_asked ? t_exit - stop_asked : 0);
	/* The game ended before the loop above saw its place loaded; a new state (a marker, a switch of output) stays, and one that
	 * the game may start from again (hdmi_after_game). */
	if ((g_resume_launch || g_switch_launch) && g_resume_load[0] && !marker && !(g_switch.asked && g_switch.resume) && !g_switch_deferred &&
	    rc != PP_RESUME_LOAD_FAILED)
		resume_place_kept(req);
	g_resume_asked = 0;
	g_last_rc = rc;
	int sw_save = g_sw_save; /* the list after the redraw: switcher_after_game */
	g_sw_save = 0;
	g_game_req = NULL;
	if (g_resume_launch) {
		/* The resumed game has ended: the worker goes on with the start (no scan before a power-off), and the
		 * state goes unless a new one has taken its place (a power-off's marker, or a stop for the output: the game
		 * goes on from it on the new output, switch_relaunch). A state RetroArch could not load: the menu, silently. */
		const int bad = rc == PP_RESUME_LOAD_FAILED && g_resume_load[0];
		if (rc == PP_RESUME_LOAD_FAILED) load_failed_log("resume_failed", "why=load ", req, g_game_emu, pp_startup.resume_game.core_id);
		pp_worker_resume_over(!g_poweroff_after_game, marker || (g_switch.asked && g_switch.resume) ? 0 : bad ? PP_RESUME_KEEP : 1);
	}

	if (!next) pp_ui_launch_done();
	uint64_t t_back = pp_now_ms();
	take_display_back();
	uint64_t t_drawn = pp_now_ms();
	/* The game stopped for the output (stop_to_switch): the output changed now, and the game again after the rest. A
	 * stop the menu asked for is never shown as an error, whatever RetroArch's exit code. Any other end: the output
	 * for the cable now, a deferred switch included (hdmi_after_game); a game started again then shows no error. */
	int switch_asked = g_switch.asked, deferred = g_switch_deferred;
	g_switch_deferred = 0;
	int relaunch = switch_asked ? switch_after_game(req, rc) : hdmi_after_game(req, rc, deferred);
#define RELAUNCH relaunch
#define SWITCH_ASKED switch_asked
	/* On to another game only once this one is safely saved: if it should have been and was not, the menu, saying so. */
	const char *lost = NULL;
	if (next && relaunch) {
		quick_next_drop("output");
		next = 0;
	} else if (next && sw_save) {
		quick_pump();
		if (switcher_after_game(req, rc, resume_stop) < 0) {
			quick_next_drop("not_saved");
			lost = T("Failed to save the game. See PaperPlane/logs.");
			next = 0;
		}
		sw_save = 0;
	}
	pp_brightness_set(g_set.brightness); /* in case anything turned the light down */
	/* A power-off asked for by PaperPlane: no redraw. The resume boot's game: the menu's start draws next (main); a
	 * state RetroArch could not load is not an error to show. */
	/* A port's script often ends with its last command's status: only bash's own failures (126, 127) and a signal not
	 * asked for are errors there; a quit (SIGTERM, SIGKILL, SIGINT: gptokeyb's hotkey+Start) is not (ports.h). */
	/* A standalone game: the launcher's exit code is PPSSPP's (124 after its watchdog); a stop the menu asked for is no
	 * error there either. */
	int failed = port ? pp_ports_exit_failed(status, stop_asked != 0) : sa || p8 ? rc != 0 && !stop_asked : rc != 0;
#define GAME_FAILED failed
	if (lost) pp_ui_banner(lost);
	if (!g_got_term && !lost && !next && GAME_FAILED && !SWITCH_ASKED && !RELAUNCH &&
	    !(g_resume_load[0] && rc == PP_RESUME_LOAD_FAILED)) {
		char text[160];
		snprintf(text, sizeof text, T("The game stopped with an error (%d). See PaperPlane/logs."), rc);
		pp_ui_banner(text);
	}
#undef GAME_FAILED
	if (g_resume_launch || !g_got_term) update_display_info();
	/* A game from Recent games or a list whose state did not load: it starts again at once (launch_from_state), no menu
	 * between. */
	if (!g_resume_launch && !g_got_term && !next && !RELAUNCH && !(g_resume_load[0] && !SWITCH_LAUNCH && rc == PP_RESUME_LOAD_FAILED))
		redraw();
	pp_log_event("menu_back", "ms_since_exit=%llu take_back_ms=%llu draw_ms=%llu display=%s",
	             (unsigned long long)(pp_now_ms() - t_exit), (unsigned long long)(t_drawn - t_back),
	             (unsigned long long)(pp_now_ms() - t_drawn), pp_display_name(g_display));
	pp_display_snapshot(g_display, "back");
	if (sw_save) switcher_after_game(req, rc, resume_stop);

	pp_input_flush();
	if (pp_cap.lid) game_lid_back(); /* after the flush: a lid closed now is the menu's to act on (lid_tick) */
	g_repeat_btn = BTN_NONE_;
	g_lat_skip = 1;
	pp_idle_input(&g_idle, idle_now()); /* the game had the buttons: idle starts again now */
	pp_status_pause(0);
	pp_worker_pause(0);
	pp_gi_pause(0);
	pp_covers_pause(0);
	if (!next) pp_ui_shelf_return_start(); /* the menu's first frame is up: a return motion plays from here (shelf.h) */
	if (!gc_after_game()) pp_netapps_release(); /* the game's saves are written: Tailscale and Syncthing go on, Syncthing rescans (netapps.h) */
	pp_scr_release(PP_SCR_HOLD_GAME);
	if (!own) pp_worker_copy_ra_log(ra_log_path(), rc != 0); /* a port's and PPSSPP's output is on GAMES already */
	else if (sa) pp_worker_ppsspp_log(); /* with Diagnostic logs on, kept as this game's (diag_logs.h) */
	else if (port) pp_worker_port_log(req->rom);
	/* The hotkeys in step (hotkeys.h): a standalone game's changes into RetroArch's settings; after RetroArch (a game or
	 * its own menu), its values into PPSSPP's file, when it is there. */
	if (!port && pp_psp_sa_available()) pp_worker_hotkeys(sa, pp_psp_sa_right_stick());
	pp_worker_kernel_file("game");
	if (port && !g_got_term && !g_poweroff_after_game && !g_gc.quiet) ports_list_changed();
	pp_worker_flush_log();
	/* The game's saves and states on the card now rather than at the kernel's write-back; a power-off syncs at its
	 * GAMES unmount. */
	if (!g_poweroff_after_game) pp_worker_sync_games();
	quick_pump();
	if (g_poweroff_after_game) power_off(g_poweroff_reason);
	if (relaunch) switch_relaunch(req, relaunch == 2);
}

/* The game again on the new output, from the state it saved, behind the Resuming screen; the state is its exit save by the end
 * (resume_place_kept), or removed, and RetroArch's screen file with it, unless a power-off's marker now names it. fresh: no
 * state (stopped before its first frame): from its start, behind the Starting screen. */
static void switch_relaunch(const struct pp_launch_req *req, int fresh)
{
	static struct pp_launch_req again;
	char path[640];
	const struct pp_emulator *load_emu = g_load_emu;
	if (req != &again) again = *req;
	const struct pp_emulator *const emu = g_load_emu = g_game_emu;
	if (fresh) g_resume_load[0] = 0;
	else snprintf(g_resume_load, sizeof g_resume_load, "PP_RESUME_LOAD=%s/" PP_RESUME_STATE, pp_games_root());
	pp_log_event("game_relaunch", "system=%s to=%s%s", again.sys->key, g_tv ? "tv" : "panel", fresh ? " fresh=1" : "");
	g_switch_launch = fresh ? 2 : 1;
	int resumed = g_resume_launch; /* a resume boot's game moved to the TV: this launch is a switch's, not that boot's */
	g_resume_launch = 0;
	run_game(&again);
	g_resume_launch = resumed;
	g_switch_launch = 0;
	g_resume_load[0] = 0;
	g_load_emu = load_emu;
	snprintf(path, sizeof path, "%s/" PP_RESUME_MARKER, pp_games_root());
	if (access(path, F_OK) != 0) {
		snprintf(path, sizeof path, "%s/" PP_RESUME_STATE, pp_games_root());
		if (!fresh && g_last_rc == PP_RESUME_LOAD_FAILED) pp_worker_keep_resume_state(pp_games_root(), again.sys, emu, again.rom);
		else {
			if (!fresh) resume_place_kept(&again);
			unlink(path);
		}
		snprintf(path, sizeof path, "%s/" PP_RESUME_SCREEN, pp_games_root());
		unlink(path);
	}
}

/* Resume into game: the resume boot. The worker found a valid marker (worker.c resume_check) and
 * set up the sound; the settings are in g_set. The game is launched at once, before the menu's own start (no
 * theme; the launch screen with "Resuming" and the game's name as the list shows it), with PP_RESUME_LOAD naming
 * the state. None in hardcore, or with a newer in-game save (save_note.h): the game starts fresh, in the second case
 * behind the Starting screen. The menu's start runs after the game (main). */
static void resume_launch(void)
{
	static struct pp_launch_req req;
	const struct pp_resume *m = &pp_startup.resume_game;
	const char *base = strrchr(m->rom, '/');
	base = base ? base + 1 : m->rom;
	snprintf(req.rom, sizeof req.rom, "%s", m->rom);
	if (m->title[0]) snprintf(req.title, sizeof req.title, "%s", m->title);
	else snprintf(req.title, sizeof req.title, "%.*s", (int)pp_name_shown(base), base); /* as the list shows it */
	req.sys = pp_startup.resume_sys;
	g_resume_load[0] = 0;
	if (m->has_state) snprintf(g_resume_load, sizeof g_resume_load, "PP_RESUME_LOAD=%s/" PP_RESUME_STATE, pp_games_root());
	else g_fresh_start = 1; /* hardcore, or a newer in-game save: not standalone PPSSPP's auto load either */
	g_load_emu = m->has_state ? pp_startup.resume_emu : NULL;
	g_place_note = m->note;
	pp_log_event("resume_launch", "system=%s state=%d", m->system, m->has_state);
	g_resume_launch = 1;
	run_game(&req);
	g_resume_launch = 0;
	g_fresh_start = 0;
	g_resume_load[0] = 0;
	g_load_emu = NULL;
	pp_resume_screen_drop(); /* when run_game gave up before the draw */
	pp_worker_resume_over(1, 1); /* when run_game gave up before the game (no core): the start goes on */
}

/* At the menu's exit (power-off, restart, the text menu): the confirming key's sound (32 ms and its tail) may end. */
#define UISOUND_EXIT_GRACE_MS 100

static void finish(const char *request)
{
	vsync_log();
	if (pp_cap.readahead) pp_readahead_stop("exit");
	/* The file transfer first (its uploads under way removed by the server), then Files: a copy
	 * stops and its partial file goes, well inside PaperPlane's 2 s. */
	pp_xsc_stop("exit", XSC_STOP_MS);
	pp_scr_end(); /* a scraper run ends keeping its job: Resume next time (scraper.h) */
	pp_chv_end();
	pp_usc_stop("exit");
	pp_fsc_abort(1000);
	pp_media_shutdown("exit");
	pp_covers_flush(); /* the cover cache's usage.txt, when its last second's covers are not in it yet */
	pp_ui_themes_stop();
	pp_uisound_release("exit", UISOUND_EXIT_GRACE_MS); /* the A of Power off or Restart plays to its end */
	pp_ports_mounts_exit(); /* PaperPlane unmounts GAMES next: nothing of a port's left on it (ports.h) */
	if (pp_chip->sleep_tests) {
		pp_loop_files_stop(1000); /* the sleep loop, test only: its files synced and closed; nothing without a loop */
	}
	if (g_settings_due) pp_worker_save_settings(&g_set);
	if (pp_testlog) { /* what the Chinese glyphs cost this run: the 4 KiB pages of the file read from */
		struct pp_cjk_stats cs;
		pp_cjk_stats(&cs);
		if (cs.state) pp_log_event("cjk_font_use", "state=%d pages=%u map_us=%llu", cs.state, cs.pages,
		                           (unsigned long long)cs.map_us);
	}
	log_latency("menu_exit");
	pp_log_event("menu_exit", "request=%s", request ? request : "none");
	pp_worker_finish(1500);
	pp_console_graphics(0); /* PaperPlane writes to tty1 next, and its text menu is fbcon */
	if (request) pp_request(request);
	exit(0);
}

static void power_off(const char *why)
{
	pp_log_event("power_off", "reason=%s", why);
	pp_ui_powering_off();
	redraw();
#ifdef PP_HOST
	pp_display_snapshot(g_display, "poweroff"); /* host tests: the last screen */
#endif
	finish("poweroff");
}

/* An update installed (update_screen.h): PaperPlane's reboot request, with the Update screen's Restarting on show. */
static void update_restart(void)
{
	pp_log_event("restart", "reason=update");
	redraw();
#ifdef PP_HOST
	pp_display_snapshot(g_display, "restart"); /* host tests: the last screen */
#endif
	finish("reboot");
}

/* X in the power dialog (every device): PaperPlane's reboot request, after "Restarting..." as
 * power_off. */
static void restart(const char *why)
{
	pp_log_event("restart", "reason=%s", why);
	pp_ui_restarting();
	redraw();
#ifdef PP_HOST
	pp_display_snapshot(g_display, "restart"); /* host tests: the last screen */
#endif
	finish("reboot");
}

static void screen_on(const char *why)
{
	g_sleep_at_unplug = 0;
	pp_backlight_power(1);
	pp_brightness_set(g_set.brightness);
	pp_log_event("screen_on", "reason=%s", why);
}

enum sleep_result { SLEEP_REFUSED, SLEEP_WOKE, SLEEP_ALARM };

/* ---- The lid (input.h), on a device whose fact says it has one (PP_CAP_LID, device_facts.h): shared
 * code, and idle without the fact (no node is taken for the lid, so no event, no state, no line),
 * in the menu and in a game (game_lid_tick, below). */

/* The lid as the menu last acted on it (lid_tick): 1 closed. Put right after every sleep
 * (lid_sync), whatever started it and whatever woke it: during a sleep the kernel reports the
 * lid's opening, and the flush after the wake drops that event, so without this a quick second
 * close would look like no change and do nothing (every other close). */
static int g_lid_closed;

/* An event a flush dropped (input.h): logged, never acted on. */
static int g_lid_drops;    /* events flushes have dropped: the sleep loop tells a lid wake by them */
void pp_lid_dropped(int value)
{
	g_lid_drops++;
	if (pp_testlog) pp_log_event("lid_event", "value=%d g_lid=%d acted=none flushed=1", value, g_lid_closed);
}

/* Back on the panel (hdmi_to_panel): the lid as open, so that one still closed now acts as any close (lid_tick). */
static void hdmi_lid_reset(void) { g_lid_closed = 0; }

static void lid_sync(void)
{
	int before = g_lid_closed, after = pp_lid_state(); /* -1: no lid switch, or no answer */
	if (after >= 0) g_lid_closed = after;
	if (pp_testlog) pp_log_event("lid_sync", "before=%d after=%d", before, after); /* the read is the fix's */
}

/* rtc0's seconds asleep in the last sleep that was not refused (-1 unknown): lid_resleep's count. */
static long long g_last_asleep_s = -1;

/* ---- The sleep's lines, every device: sleep_enter right after the light goes off, with plugged= and
 * status= (one battery read: on the charger, pp_battery_plugged, and the battery's status word,
 * pp_battery_status_name); sleep_woke owed from the write's return until the picture is back
 * (woke_log), with its own battery read then, so the wake's picture never waits for it. A wake with
 * nothing to draw (the lid still closed, the alarm's) logs it at once, a game's wake once its light
 * and sound are back. The RG SP's test-boot record (pp_testlog=1: wakeup sources, suspend counts,
 * pm_wakeup_irq, the battery's voltage and current, the ARM counter, rtc1, woke_ms=: sleep_h700.h;
 * the keys are a format contract with PaperPlane's record tools) is that platform's only, never in
 * another platform's binary: there the lines are the same with the word or without. */
static struct {
	int pending;
	const char *by;
	long long asleep_s;
	int plugged; /* on the charger at the wake, read for the alarm's wake (-1: read when logged) */
	const char *status; /* the battery's status then (pp_battery_status_name) */
	/* The record's (test boots): rtc1 at the return, and the return's own moment in woke_ms= (menu
	 * clock) and woke_cnt= (the ARM counter); gpu: the GPU's wait (gpu_rec). */
	long long rtc1;
	int have_rtc1;
	uint64_t ms;
	char cnt[24];
	char gpu[64];
} g_woke;
/* No GPU job in flight at the write of mem (kernel_h700_mainline.h): g_sleep_game, the game a game's
 * sleep is for (game_sleep; 0 in the menu), is stopped for each write (suspend_once), and the GPU's
 * runtime PM waited on; g_gpu_state and g_gpu_wait_ms, the last wait's answer and length. */
static pid_t g_sleep_game;
static char g_gpu_state[16] = "-";
static int g_gpu_wait_ms;
/* The test boot's keys for it, after the line's others: " gpu_pm=<state> gpu_idle_ms=<ms>". */
static void gpu_rec(char *out, size_t len)
{
	out[0] = 0;
	snprintf(out, len, " gpu_pm=%s gpu_idle_ms=%d", g_gpu_state, g_gpu_wait_ms);
}
static int g_wifi_was_on;      /* Wi-Fi was on or starting as the sleep began (battery.h's watch) */
static long long g_alarm_rtc1; /* the alarm armed on rtc1 now (rtc1 seconds); 0: none */
static int g_alarm_poweroff;   /* that alarm is Power off delay's: its wake powers off */
/* The sleep under way is the loop's (game_loop_round): its own rtc1 alarm LOOP_ALARM_S ahead, never
 * Power off delay's (not armed, and its wake never powers off); g_loop_alarm_rc: that alarm's arming
 * failed (-errno). LOOP_ALARM_S: rtc1 counts whole seconds, so an alarm armed s ahead comes s-1 to s
 * seconds later; the suspend normally begins about 0.1 s after the arming (Wi-Fi not joined), and
 * right before the write of mem the alarm is armed again if fewer than LOOP_ALARM_MIN_S of rtc1's
 * seconds are left, so it is never already past when the unit suspends. */
#define LOOP_ALARM_S 5
#define LOOP_ALARM_MIN_S 3
static int g_loop_sleep, g_loop_alarm_rc;
/* The marks around the write of mem and after the
 * wake work (the loop's block below). */
static uint64_t loop_mark_before(void);
static void loop_mark_after(uint64_t sync_ms);
static void loop_mark_wake(const char *at, long long audio_ms);

/* Before a sleep (a run of lid re-sleeps counts as one): was Wi-Fi on or starting, as the status
 * thread last read it (no file read here)? After the wake the status thread then watches the
 * summary closely while ppwifi brings it back (pp_status_wifi_watch); with Wi-Fi off, nothing. */
static void wifi_note_before_sleep(void)
{
	struct pp_wifi_summary w;
	pp_wifi_status_get(&w);
	g_wifi_was_on = pp_wifi_available() && (w.wifi == WIFI_ON || w.wifi == WIFI_STARTING);
}

/* ppwifi resume, then the status thread's close watch if Wi-Fi was on before the sleep. After every
 * sleep, in the menu (enter_sleep) and in a game (game_sleep, at the end of its wake), also a refused
 * one; never after the Power off delay alarm (power off instead). In a game the status thread is
 * paused: its watch starts when the game ends, so the icon is right in the menu. Never on a device
 * without Wi-Fi (the fact PP_CAP_WIFI 0, device_facts.h), as pp_wifi_suspend_start before the sleep. */
static void wifi_resume_watched(void)
{
	if (pp_cap.wifi) pp_wifi_resume();
	if (g_wifi_was_on) pp_status_wifi_watch();
	g_wifi_was_on = 0;
	pp_bt_resume(); /* after every sleep pp_bt_suspend_start told ppbt of: ppbt resume, not waited for (bt.h) */
}

/* ---- THE CHARGER RULE: the one place that says which sleeps the charger still keeps from happening
 * (why: "button" a Power tap in the menu, "lid" the lid in the menu, "game" a Power tap in a game,
 * "game_lid" the lid in a game, "idle" the timed sleep after the screen went off, "unplug" the sleep of a tap or
 * a close that the charger kept to the screen off, once it is pulled).
 * A device that does not sleep on the charger (the fact PP_CAP_SLEEP_ON_CHARGER 0, device_facts.h:
 * the V4) never sleeps there, only its screen goes off (why: an instant wake
 * while plugged, the battery indicator kept up to date, and whether its power chip charges in suspend
 * is not known); in the menu, the charger pulled while that screen is still off sleeps at once. One that does (1:
 * the RG SP): every sleep a person asks for, the lid or a Power tap,
 * in the menu or in a game, happens on the charger too, and Power off delay waits there
 * (suspend_cycle); the idle timers' sleep still waits while on the charger. */
static int charger_keeps_awake(const char *why)
{
	return !pp_cap.sleep_on_charger || !strcmp(why, "idle");
}

/* On the charger now (pp_battery_plugged: a supply online, or the battery charging, full or not charging), read
 * from sysfs at once: the sleep lines' plugged= and a game's gate; with status, the battery's status
 * word as the battery reading has it (charging, discharging, full, not_charging, unknown). */
static struct pp_battery g_plug_bat; /* reused by bat_words, so the sleep lines cost no extra read */
static int plug_read(const char **status)
{
	struct pp_battery b;
	pp_battery_read(pp_env("PP_SYSFS", "/sys"), &b);
	g_plug_bat = b;
	if (status) *status = pp_battery_status_name(b.status);
	return pp_battery_plugged(&b);
}

static const char *bat_words(char *out, size_t len)
{
	out[0] = 0;
	if (pp_diag_or_test()) snprintf(out, len, " battery=%d mv=%d", g_plug_bat.valid ? g_plug_bat.percent : -1, g_plug_bat.mv);
	return out;
}

static int plugged_now(void) { return plug_read(NULL); }

static void woke_log(void)
{
	if (!g_woke.pending) return;
	g_woke.pending = 0;
	pp_worker_kernel_file("wake");
	int armed = g_alarm_rtc1 != 0;
	if (g_alarm_rtc1) { /* a wake before it: nothing left to fire */
		pp_rtc1_wakealarm(0);
		g_alarm_rtc1 = 0;
	}
	/* plugged=: on the charger at the wake (read here, after the picture, unless the alarm's wake
	 * already read it), always logged: whether the battery charges asleep and what a plug does. */
	const char *status = g_woke.status;
	int plugged = g_woke.plugged >= 0 ? g_woke.plugged : plug_read(&status);
	if (pp_chip->sleep_tests) {
		if (pp_testlog) { /* the RG SP's record: the reads below with the word only */
			char src[320], irq[24], bat[128], st[192], cnt[24], rtc1[24];
			pp_wakeup_after(src, sizeof src);
			pp_wake_irq(irq, sizeof irq);
			pp_sleep_battery(bat, sizeof bat);
			pp_sleep_stats(st, sizeof st, 1, 0);
			if (g_woke.have_rtc1) snprintf(rtc1, sizeof rtc1, "%lld", g_woke.rtc1);
			else snprintf(rtc1, sizeof rtc1, "%s", armed ? "?" : "-");
			pp_log_event("sleep_woke", "by=%s asleep_s=%lld wake_src=%s wake_irq=%s %s %s cnt=%s woke_ms=%llu woke_cnt=%s rtc1=%s plugged=%d status=%s%s",
			             g_woke.by, g_woke.asleep_s, src, irq, bat, st, pp_cnt_text(cnt, sizeof cnt),
			             (unsigned long long)g_woke.ms, g_woke.cnt, rtc1, plugged, status, g_woke.gpu);
			return;
		}
	}
	char bw[48];
	pp_log_event("sleep_woke", "by=%s asleep_s=%lld plugged=%d status=%s%s", g_woke.by, g_woke.asleep_s, plugged, status,
	             bat_words(bw, sizeof bw));
}

/* Suspend to RAM (pp_sleep) with Power off delay's wake alarm sleep_poweroff_s ahead: a wake at or after that time is
 * the alarm's (SLEEP_ALARM: the caller powers off), any earlier wake clears it. Times come from the RTC, since
 * CLOCK_MONOTONIC stops during suspend. Nothing here reads the card: the first card access after a wake may stall for
 * the SD re-init, and the worker takes that. The V4 arms rtc0 and clears it right after the return. The RG SP's rtc0
 * (the PCF8563) cannot wake the unit (kernel_h700_mainline.h), so the alarm goes on rtc1, armed and judged by rtc1's
 * own time (not the wall clock) and cleared once sleep_woke is written; if it never fires the unit stays asleep until
 * Power or the lid. The test-only sleep loop arms its own rtc1 alarm. Asleep seconds are rtc0's on both.
 * sleep_woke's label: alarm by the RTC time; power if the input queues, emptied just before the suspend, hold a Power
 * event from after it began, or Power is down (the kernel reports the waking press during the resume);
 * other otherwise. It changes nothing that follows. The lid's state is put right after the return
 * (lid_sync). suspend_cycle below adds Power off delay's rule on the charger. */
static enum sleep_result suspend_once(const char *why, uint64_t *took_ms)
{
	woke_log(); /* the last wake's, if nothing has written it yet */
	if (pp_cap.readahead) pp_readahead_sleep(1); /* held, not stopped: nothing of it near the card's suspend and resume */
	long long rtc0 = 0, rtc1 = 0, alarm_shown = 0;
	int have0 = pp_rtc_now(&rtc0) == 0;
	long long r1 = 0;
	int have_r1 = 0, apo = 0;
	const char *alarm_on = "none";
	if (pp_chip->wake_alarm_rtc1) { /* Power off delay's alarm on rtc1 (chip.h, sleep_h700.h) */
		pp_rtc_wakealarm(0); /* rtc0: no alarm on this platform (a no-op) */
		g_alarm_rtc1 = 0;
		g_alarm_poweroff = 0;
		apo = !g_loop_sleep && g_set.sleep_poweroff_s > 0 && pp_autopoweroff_available();
		g_loop_alarm_rc = 0;
		if (g_loop_sleep) { /* the RG SP's test-only loop (chip.h sleep_tests: its word read only there) */
			have_r1 = pp_rtc1_now(&r1) == 0;
			int rc = have_r1 ? pp_rtc1_wakealarm(r1 + LOOP_ALARM_S) : -ENODATA;
			if (rc == 0) {
				g_alarm_rtc1 = alarm_shown = r1 + LOOP_ALARM_S;
				alarm_on = "rtc1";
			} else {
				g_loop_alarm_rc = rc; /* sleeps anyway: Power wakes it, and the loop ends (alarm_failed) */
			}
		} else if (apo) {
			have_r1 = pp_rtc1_now(&r1) == 0;
			int s = g_set.sleep_poweroff_s;
			int rc = have_r1 ? pp_rtc1_wakealarm(r1 + s) : -ENODATA;
			if (rc == 0) {
				g_alarm_rtc1 = alarm_shown = r1 + s;
				g_alarm_poweroff = 1;
				alarm_on = "rtc1";
			} else {
				pp_autopoweroff_refused(rc); /* sleeps anyway, with no power-off */
			}
		}
	} else if (g_set.sleep_poweroff_s > 0 && have0) { /* rtc0's alarm (platform.h) */
		alarm_shown = rtc0 + g_set.sleep_poweroff_s;
		if (pp_rtc_wakealarm(alarm_shown) < 0) alarm_shown = 0; /* sleeps anyway, with no power-off */
	} else {
		pp_rtc_wakealarm(0); /* none left from an earlier sleep */
	}
	/* Dark at once: the Wi-Fi stop below can take seconds. pp_sleep turns it off again (a no-op), and
	 * every caller sets the screen after: on after a wake (and in a game after a refused sleep), off
	 * after a refused menu sleep and at the power-off alarm. Only the backlight: the display itself,
	 * KMS included, is left as it is. Then the battery's read and the line. */
	pp_backlight_power(0);
	const char *status;
	int plugged = plug_read(&status);
	if (pp_chip->sleep_tests && pp_testlog) { /* the RG SP's record */
		char bat[128], st[96], cnt[24], r1t[24];
		pp_sleep_battery(bat, sizeof bat);
		pp_sleep_stats(st, sizeof st, 0, 0);
		if (have_r1) snprintf(r1t, sizeof r1t, "%lld", r1);
		else snprintf(r1t, sizeof r1t, "%s", apo ? "?" : "-");
		pp_log_event("sleep_enter", "reason=%s poweroff_after_s=%d alarm_rtc=%lld rtc=%lld %s %s cnt=%s alarm_on=%s rtc1=%s alarm_then=%s plugged=%d status=%s",
		             why, g_set.sleep_poweroff_s, alarm_shown, rtc0, bat, st, pp_cnt_text(cnt, sizeof cnt), alarm_on, r1t,
		             !g_alarm_rtc1 ? "-" : g_alarm_poweroff ? "poweroff" : "wake", plugged, status);
	} else {
		char bw[48];
		pp_log_event("sleep_enter", "reason=%s poweroff_after_s=%d alarm_rtc=%lld rtc=%lld plugged=%d status=%s%s", why,
		             g_set.sleep_poweroff_s, alarm_shown, rtc0, plugged, status, bat_words(bw, sizeof bw));
	}
	if (g_settings_due) { pp_worker_save_settings(&g_set); g_settings_due = 0; }
	pp_worker_flush_log();
	/* Unsynced: pp_sleep syncs. */
	pp_kfile_checkpoint(pp_games_root(), "sleep", 0, 1);
	pp_input_flush(); /* what is there now is from before the sleep; a wake would drop it too */
	pp_media_shutdown("sleep"); /* no clip or PCM across a suspend; the art stays cached */
	pp_uisound_release("sleep", 0);
	/* The file transfer stops before Wi-Fi (an upload under way is removed by the server), and its
	 * screen closes: after the wake the menu is back in Settings. */
	pp_xsc_stop("sleep", XSC_STOP_MS);
	pp_usc_sleep(); /* an update's online check or download ends before Wi-Fi does; the next Download resumes */
	/* Wi-Fi (PaperPlane's ppwifi) and, while it is on, Bluetooth fully off before the write, side by side, with the
	 * screen already dark. Each is waited for (bounded) and logged; the sleep goes ahead either way, since staying
	 * awake with the screen off is worse. Not on a device without Wi-Fi (PP_CAP_WIFI 0): ppwifi is never started there.
	 * Bluetooth's line goes on the card too. */
	pid_t wifi_pid = pp_cap.wifi ? pp_wifi_suspend_start() : 0;
	pp_bt_suspend_start(wifi_pid);
	if (pp_cap.wifi) pp_wifi_suspend_wait();
	if (pp_bt_suspend_wait()) pp_worker_flush_log();
	gc_park(); /* after Syncthing's end, with Wi-Fi's */
	if (pp_chip->sleep_tests) {
		/* pp_sleep syncs first: done here, so that the wakeup sources are read right before the write
		 * of mem (its own sync then has nothing to write). */
		pp_sleep_sync();
		if (g_loop_sleep && g_alarm_rtc1) { /* never an alarm already past (LOOP_ALARM_MIN_S) */
			long long x;
			if (pp_rtc1_now(&x) == 0 && x + LOOP_ALARM_MIN_S > g_alarm_rtc1 && pp_rtc1_wakealarm(x + LOOP_ALARM_S) == 0)
				g_alarm_rtc1 = x + LOOP_ALARM_S;
		}
		if (pp_testlog) pp_wakeup_before();
	}
	uint64_t mark_ms = g_loop_sleep ? loop_mark_before() : 0; /* the loop, test only: on the card before the write */
	/* No GPU job in flight at the write (kernel_h700_mainline.h): a game stopped, then the GPU's runtime
	 * PM waited on, at most PP_GPU_IDLE_WAIT_MS; the game goes on right after the write's return. */
	g_gpu_wait_ms = pp_gpu_idle_wait(g_sleep_game, g_gpu_state, sizeof g_gpu_state);
	uint64_t t0 = pp_now_ms();
	int ok = pp_sleep();
	uint64_t t_ret = pp_now_ms();
	char wcnt[24] = "-";
	if (pp_chip->sleep_tests && pp_testlog) pp_cnt_text(wcnt, sizeof wcnt);
	if (g_sleep_game != 0) kill(g_sleep_game, SIGCONT); /* a port: its group (game_sleep) */
	if (g_loop_sleep) loop_mark_after(mark_ms); /* the loop, test only: the light as the kernel left it; queued */
	*took_ms = t_ret - t0;
	int power = ok && (pp_input_flush_saw(B_POWER) || pp_input_is_held(B_POWER));
	int have1 = pp_rtc_now(&rtc1) == 0;
	long long r1_after = 0;
	int have_r1a = 0;
	if (pp_chip->wake_alarm_rtc1) have_r1a = g_alarm_rtc1 && pp_rtc1_now(&r1_after) == 0; /* the SoC's RTC: no bus to wait for */
	else if (alarm_shown) pp_rtc_wakealarm(0);
	if (!ok) {
		if (g_alarm_rtc1) {
			pp_rtc1_wakealarm(0);
			g_alarm_rtc1 = 0;
		}
		g_alarm_poweroff = 0;
		if (pp_chip->sleep_tests && pp_testlog) { /* the RG SP's record */
			char st[192], cnt[24], gpu[64];
			pp_sleep_stats(st, sizeof st, 1, 1);
			gpu_rec(gpu, sizeof gpu);
			pp_log_event("sleep_failed", "reason=%s %s cnt=%s%s", why, st, pp_cnt_text(cnt, sizeof cnt), gpu);
		} else
			pp_log_event("sleep_failed", "reason=%s", why);
		if (pp_cap.lid) lid_sync();
		return SLEEP_REFUSED;
	}
	int by_alarm, poweroff;
	if (pp_chip->wake_alarm_rtc1) {
		/* At or past the alarm by rtc1's own time: its wake. rtc1 unread: an ordinary wake. */
		by_alarm = have_r1a && r1_after >= g_alarm_rtc1;
		poweroff = by_alarm && g_alarm_poweroff;
		g_alarm_poweroff = 0;
		if (pp_chip->sleep_tests) {
			g_woke.rtc1 = r1_after;
			g_woke.have_rtc1 = have_r1a;
			g_woke.ms = t_ret;
			snprintf(g_woke.cnt, sizeof g_woke.cnt, "%s", wcnt);
			gpu_rec(g_woke.gpu, sizeof g_woke.gpu);
		}
	} else {
		/* At or past the alarm by rtc0's time: its wake, which powers off. */
		by_alarm = alarm_shown && have1 && rtc1 >= alarm_shown;
		poweroff = by_alarm;
	}
	g_woke.by = by_alarm ? "alarm" : power ? "power" : "other";
	g_woke.asleep_s = g_last_asleep_s = have0 && have1 ? rtc1 - rtc0 : -1LL;
	g_woke.plugged = -1;
	g_woke.status = "unknown";
	g_woke.pending = 1;
	if (pp_cap.lid) lid_sync();
	return poweroff ? SLEEP_ALARM : SLEEP_WOKE;
}

/* A sleep, with Power off delay's rule on the charger. A device that sleeps on the charger
 * (PP_CAP_SLEEP_ON_CHARGER, charger_keeps_awake: the RG SP) never powers off while charging: the
 * alarm is armed as for any sleep, and its wake powers off only off the charger. On the charger the
 * unit goes back to sleep at once with the alarm armed again (a game stays frozen, the screen off):
 * power_off_deferred. A charger pulled during the sleep: the next alarm's wake powers off (asking a
 * game to stop first), or, if the unplug itself wakes the unit, that wake is an ordinary one. One that
 * does not (the V4): the alarm's wake powers off, as it always has. */
static enum sleep_result suspend_cycle(const char *why, uint64_t *took_ms)
{
	pp_scr_hold(PP_SCR_HOLD_SLEEP); /* the scraper still across the sleep, before Wi-Fi goes (scraper.h) */
	enum sleep_result r = suspend_once(why, took_ms);
	while (pp_cap.sleep_on_charger && r == SLEEP_ALARM && (g_woke.plugged = plug_read(&g_woke.status)) == 1) {
		woke_log();
		pp_log_event("power_off_deferred", "reason=charging");
		r = suspend_once(why, took_ms);
	}
	pp_scr_release(PP_SCR_HOLD_SLEEP);
	return r;
}


/* A sleep that lasted this long or more (rtc0's seconds) was a real one: the give-up count below
 * starts again after it. Shorter ones are the "wake that never ends" the count is there for. */
#define REAL_SLEEP_S 5

/* Woken with the lid still closed, in the menu or a game, whatever started the sleep and whatever
 * woke it (Power, the charger's plug or unplug, anything not the alarm): asleep again at once, the
 * screen still off, as reason why. A sleep the kernel refused with the lid closed (a wakeup event
 * during the suspend, such as a plug) is tried again the same way (`lid still_closed refused=1`),
 * so the unit is not left awake in a closed lid. Ten in a row are given up (`still_closed
 * giving_up=10`), so that a wake that never ends cannot keep it going; a wake after a real sleep
 * (REAL_SLEEP_S) starts the count again, so wakes far apart (a plug, later an unplug) never add up.
 * Returns 1 if given up. */
static int g_lid_resleeps; /* lid_resleep's sleeps, a running count (the sleep loop tells a lid wake by them) */
static int lid_resleep(enum sleep_result *r, uint64_t *took, const char *why)
{
	for (int quick = 0; (*r == SLEEP_WOKE || *r == SLEEP_REFUSED) && pp_lid_read() == 1;) {
		int refused = *r == SLEEP_REFUSED;
		quick = !refused && g_last_asleep_s >= REAL_SLEEP_S ? 1 : quick + 1;
		if (quick > 10) {
			pp_log_event("lid", "still_closed giving_up=10");
			return 1;
		}
		woke_log(); /* nothing to draw: this wake's line now, before the next sleep's */
		if (refused) pp_log_event("lid", "still_closed refused=1");
		else pp_log_event("lid", "still_closed");
		g_lid_resleeps++;
		*r = suspend_cycle(why, took);
	}
	return 0;
}

/* Sleep from the menu. After a wake: backlight, mixer and display back (the menu's buffer set on
 * the CRTC again on KMS), the waking Power press and release dropped, and a full redraw, so
 * nothing the kernel or fbcon did to the screen during the resume stays. After the alarm:
 * power off with the screen still off. Returns 1 if the device slept. If the kernel refused,
 * the screen stays off as the fallback, and any key turns it on. */
static int enter_sleep(const char *why)
{
	g_repeat_btn = BTN_NONE_;
	g_power_down_at = 0;
	g_lat_skip = 1; /* the key that slept, if a key did: its time is the sleep's */
	uint64_t took = 0;
	wifi_note_before_sleep();
	enum sleep_result r = suspend_cycle(why, &took);
	if (pp_cap.lid && lid_resleep(&r, &took, "lid")) r = SLEEP_REFUSED; /* given up: as a refused sleep, the screen off */
	if (r != SLEEP_WOKE) woke_log(); /* a run given up, or the alarm: no picture follows */
	if (r == SLEEP_REFUSED) {
		pp_log_event("sleep_fallback", "screen_off");
		pp_backlight_power(0);
		pp_idle_sleep_failed(&g_idle);
		wifi_resume_watched();
		if (pp_cap.readahead) pp_readahead_sleep(0); /* awake after all, the screen off */
		return 0;
	}
	uint64_t t1 = pp_now_ms();
	pp_input_flush();
	g_ignore_power_until = pp_now_ms() + IGNORE_POWER_AFTER_WAKE_MS;
	if (r == SLEEP_ALARM) power_off("asleep"); /* does not return */
	pp_audio_setup();
	pp_volume_set(g_set.volume);
	if (pp_display_is_kms(g_display)) take_display_back();
	g_prev_valid = 0;
	g_vsync_skip = 1; /* the first frame after a wake goes at once */
	screen_on("wake");
	pp_idle_input(&g_idle, idle_now());
	redraw();
	{
		/* The picture is back: restore_ms now (and on the RG SP's test boots redraw_cnt), then
		 * sleep_woke with its battery read (woke_log), then the line. CLOCK_MONOTONIC stops during
		 * suspend, so monotonic_ms is the time to suspend and resume, not the time asleep
		 * (sleep_woke has that, from the RTC). */
		uint64_t restore = pp_now_ms() - t1;
		char rcnt[24] = "-";
		if (pp_chip->sleep_tests && pp_testlog) pp_cnt_text(rcnt, sizeof rcnt);
		woke_log();
		if (pp_chip->sleep_tests && pp_testlog)
			pp_log_event("sleep_wake", "monotonic_ms=%llu restore_ms=%llu redraw_cnt=%s", (unsigned long long)took,
			             (unsigned long long)restore, rcnt);
		else
			pp_log_event("sleep_wake", "monotonic_ms=%llu restore_ms=%llu", (unsigned long long)took, (unsigned long long)restore);
	}
	update_clock();
	wifi_resume_watched(); /* after the redraw: ppwifi returns at once and works detached */
	if (pp_cap.readahead) pp_readahead_sleep(0); /* the read-ahead carries on where it was (readahead.h) */
	if (g_hdmi_started > 0) hdmi_sync("wake"); /* a cable in or out while asleep: the output follows it */
	hdmi_recheck("wake", 0); /* and one the kernel did not report: after the picture */
	return 1;
}

/* A Power tap or the lid: sleep. On the charger where the charger rule says so
 * (charger_keeps_awake: always on a device that does not sleep there) only the screen goes off, and the charger
 * pulled while it is still off sleeps at once ("unplug", the main loop); the sleep count runs meanwhile as after
 * the timer. */
static void sleep_or_screen_off(const char *why)
{
	saver_end(why); /* a lid close (a Power tap has ended it at its press) */
	/* The charger rule, on a fresh read where it can apply: the status thread's reading can be seconds old, and a
	 * charger plugged in since then still keeps the device awake. */
	int charging = charger_keeps_awake(why) && plugged_now();
	if (pp_usc_busy()) { /* an update installing: the screen goes dark (the lid), never a sleep */
		g_repeat_btn = BTN_NONE_;
		g_power_down_at = 0;
		if (!g_idle.screen_off) pp_backlight_power(0);
		pp_idle_screen_off_now(&g_idle, idle_now());
		pp_log_event("screen_off", "reason=%s no_sleep=update", why);
		return;
	}
	if (!charging) {
		if (pp_fsc_busy()) {
			/* Files is copying or deleting: the screen goes dark now, the sleep comes when it
			 * ends (the main loop). A key before then turns the screen on and calls it off. */
			g_repeat_btn = BTN_NONE_;
			g_power_down_at = 0;
			g_lat_skip = 1;
			g_sleep_after_files = 1;
			pp_backlight_power(0);
			pp_idle_screen_off_now(&g_idle, idle_now());
			pp_log_event("sleep_deferred", "reason=%s until=files_done", why);
			return;
		}
		enter_sleep(why);
		return;
	}
	g_repeat_btn = BTN_NONE_;
	g_power_down_at = 0;
	if (!g_idle.screen_off) pp_backlight_power(0);
	pp_idle_screen_off_now(&g_idle, idle_now());
	g_sleep_at_unplug = 1;
	pp_log_event("screen_off", "reason=%s no_sleep=charging", why);
}

/* The lid as an input switch (input.h), on a device whose fact says it has one (PP_CAP_LID; then
 * input_evdev.c takes the node with SW_LID, and none on a model without a lid: nothing here acts). Closed: sleep now,
 * as a Power tap does (the charger: its rule, charger_keeps_awake). Opened: the screen on, if it is off. */
static void lid_change(int closed)
{
	g_lid_closed = closed;
	if (g_tv) { /* on the TV the lid does nothing: a docked handheld with its lid shut */
		pp_log_event("lid", "%s tv=1", closed ? "closed" : "open");
		if (!closed) hdmi_recheck("lid", 0); /* the lid opened */
		return;
	}
	pp_log_event("lid", "%s", closed ? "closed" : "open");
	if (closed) {
		sleep_or_screen_off("lid");
	} else if (g_idle.screen_off) {
		pp_idle_input(&g_idle, idle_now());
		screen_on("lid");
		hdmi_recheck("lid", 0); /* the screen back */
	}
}

static void lid_tick(void)
{
	/* Every event, in order, logged before it is acted on (g_lid: the state before it). */
	for (int v; (v = pp_input_lid_event()) >= 0;) {
		int closed = v != 0, was = g_lid_closed;
		if (pp_testlog)
			pp_log_event("lid_event", "value=%d g_lid=%d acted=%s", v, was,
			             closed == was ? "none" : closed ? "sleep" : g_idle.screen_off ? "screen_on" : "none");
		if (closed != was) lid_change(closed);
	}
	/* A change known only from the kernel's answer (a flush after a game dropped its events). */
	int closed = pp_input_lid_closed();
	if (closed != g_lid_closed) lid_change(closed);
}

static int g_game_sleep_lid; /* the game sleep below is the lid's (game_lid_change), not a Power tap's */
static int g_game_dark;      /* in a game: re-sleeps given up with the lid closed, the light off until it opens */
static enum sleep_result g_game_sleep_r; /* the last game sleep's result (the sleep loop) */
static void loop_interrupted(const char *why);

/* What keeps a game's sleep from happening (game_sleep), for the lid (lid 1) or a Power tap: "charging" (on the
 * charger, where the charger rule says so: a device that does not sleep on the charger, PP_CAP_SLEEP_ON_CHARGER 0), or
 * NULL. The battery is read only where the charger could keep it awake. */
static const char *game_sleep_gate(int lid)
{
	return charger_keeps_awake(lid ? "game_lid" : "game") && plugged_now() ? "charging" : NULL;
}

/* After a game's wake, in the device's order (PP_GAME_WAKE_LIGHT_FIRST): the light, unless re-sleeps
 * were given up with the lid closed (it stays off until the lid opens, as the menu's screen does:
 * game_lid_change). */
static void game_wake_light(void)
{
	if (g_game_dark) return;
	pp_backlight_power(1);
	pp_brightness_set(g_set.brightness);
}

/* A Power tap during a game: the same suspend. RetroArch is frozen with everything else and
 * carries on after the wake (on the H700 also stopped for the write of mem, so that no GPU job is in
 * flight then: PP_GPU_RUNTIME_STATUS, kernel_h700_mainline.h); its ALSA driver recovers the suspended PCM (snd_pcm_recover on
 * -ESTRPIPE, in the pinned RetroArch). The game keeps the display: the
 * kernel's resume puts its last frame back. On the charger where the charger rule
 * says so, the tap does nothing in a game. After
 * the power-off alarm the game is asked to stop, so it saves, and the menu powers off once it has.
 * After a wake, the device's order (PP_GAME_WAKE_LIGHT_FIRST): the V4 sets up the sound, then the
 * light; the RG SP the light first, as the menu's own wake, because the mixer writes wait for the
 * sound card's resume, which with the game's stream open powers the speaker path first.
 * Then sleep_woke (woke_log), then game_wake, then
 * ppwifi resume (wifi_resume_watched), while the game runs. */
static void game_sleep(pid_t pid, uint64_t *kill_at)
{
	game_repeat_stop(); /* nothing repeats across a sleep: its key's release is flushed */
#ifdef PP_NO_GAME_SLEEP
	/* Not yet on this platform (pp.h): the tap does nothing; a hold still stops the game. */
	(void)pid;
	(void)kill_at;
	pp_log_event("game_sleep_skipped", "reason=later");
	return;
#endif
	/* by=: what asked for it, a Power tap or the lid (game_lid_change), on a device with a lid. The
	 * sleep loop's own sleeps (test only) are not gated: the word asks for them. */
	const char *gate = g_loop_sleep ? NULL : game_sleep_gate(g_game_sleep_lid);
	if (gate) {
		if (pp_cap.lid) pp_log_event("game_sleep_skipped", "reason=%s by=%s", gate, g_game_sleep_lid ? "lid" : "power");
		else pp_log_event("game_sleep_skipped", "reason=%s", gate);
		return;
	}
	uint64_t took = 0;
	wifi_note_before_sleep();
	g_sleep_game = quick_paused() ? 0 : g_game_group ? -g_game_group : pid; /* (paused already under Recent games: it stays so) stopped for each write of mem, below (suspend_once); a port: its group */
	/* The lid's sleep in a game is told apart in its line by its reason, game_lid (a Power tap's:
	 * game, as before); the sleep is the same. */
	enum sleep_result r = suspend_cycle(g_loop_sleep ? "game_loop" : g_game_sleep_lid ? "game_lid" : "game", &took);
	int gave_up = pp_cap.lid && lid_resleep(&r, &took, "game_lid"); /* RetroArch stays frozen until a wake with the lid open */
	g_sleep_game = 0;
	g_game_sleep_r = r;
	quick_slept();
	pp_input_flush();
	g_ignore_power_until = pp_now_ms() + IGNORE_POWER_AFTER_WAKE_MS;
	if (r == SLEEP_ALARM) {
		woke_log();
		if (g_game_req) {
			stop_to_power_off(pid, kill_at, "asleep"); /* resume into game: the same stop as a Power hold */
		} else { /* RetroArch's own menu */
			pp_log("asking the game to stop: asleep for the power-off time");
			g_poweroff_after_game = 1;
			g_poweroff_reason = "asleep";
			game_signal(pid, SIGTERM);
			*kill_at = pp_now_ms() + KILL_AFTER_MS;
		}
		return; /* screen stays off */
	}
	g_game_dark = gave_up;
	char cnt[24] = "-"; /* the RG SP's record (chip.h sleep_tests) */
	uint64_t t_audio = 0;
	if (pp_chip->game_wake_light_first) {
		game_wake_light();
		if (pp_chip->sleep_tests && pp_testlog) pp_cnt_text(cnt, sizeof cnt); /* the light is back */
		t_audio = pp_now_ms();
	}
	if (r == SLEEP_WOKE) {
		pp_audio_setup();
		pp_volume_set(g_set.volume);
	}
	uint64_t audio_ms = pp_now_ms() - t_audio;
	if (g_loop_sleep) loop_mark_wake("after_audio", (long long)audio_ms); /* the loop, test only: queued, no wait */
	if (!(pp_chip->game_wake_light_first)) {
		game_wake_light();
	}
	if (pp_cap.readahead) pp_readahead_sleep(0); /* stopped for good by the launch already: nothing */
	woke_log();
	if (pp_chip->sleep_tests && pp_testlog) /* the RG SP's record */
		pp_log_event("game_wake", "slept=%d monotonic_ms=%llu cnt=%s audio_ms=%llu", r == SLEEP_WOKE, (unsigned long long)took,
		             cnt, (unsigned long long)audio_ms);
	else
		pp_log_event("game_wake", "slept=%d monotonic_ms=%llu", r == SLEEP_WOKE, (unsigned long long)took);
	if (pp_chip->sleep_tests) {
		if (g_loop_sleep) loop_mark_wake("wake_done", -1); /* the loop, test only: the wake work done; queued */
		if (!g_loop_sleep) loop_interrupted(g_game_sleep_lid ? "woke_lid" : "woke_power"); /* the sleep loop is over */
	}
	/* Wi-Fi last, once the game's picture and sound are back: Wi-Fi comes back while the game runs,
	 * for RetroAchievements and Syncthing. The menu's own resume: ppwifi returns at once and works
	 * detached, reniced. */
	wifi_resume_watched();
	game_hdmi_check(pid, kill_at, "wake"); /* a cable in or out while asleep: the output follows it */
	if (!*kill_at) hdmi_recheck("wake", 1); /* and one the kernel did not report */
}

/* Power in a game: a tap sleeps, a hold of POWER_HOLD_IN_GAME_MS stops the game (the loop). */
static void game_power(int pressed, pid_t pid, uint64_t *power_down_at, uint64_t *kill_at)
{
	game_repeat_stop(); /* a held volume key steps no more */
	if (pp_now_ms() < g_ignore_power_until) { *power_down_at = 0; return; }
	if (pressed) { *power_down_at = pp_now_ms(); return; }
	int tap = *power_down_at && !*kill_at;
	*power_down_at = 0;
	if (tap) game_sleep(pid, kill_at);
}

/* The lid during a game, on a device whose fact says it has one
 * (PP_CAP_LID; run_game calls game_lid_tick and game_lid_back only then): a close is the Power tap's
 * game sleep (game_sleep: sleep_enter reason=game_lid), by its rules: on the charger where the charger rule says
 * so it is skipped (game_sleep_skipped reason=charging by=lid) and the game carries on; nothing while the game is being stopped,
 * as for a tap. An opening does nothing, except turn the light back on after re-sleeps given up with
 * the lid closed. The state is kept in g_lid_closed, as the menu's (put right after every sleep by
 * lid_sync), so a bounce sleeps once: the events behind the close are dropped by the sleep's flush
 * (logged), and the wake reads the kernel's answer. */
static void game_lid_change(int closed, pid_t pid, uint64_t *power_down_at, uint64_t *kill_at)
{
	g_lid_closed = closed;
	game_repeat_stop(); /* a held volume key steps no more */
	if (g_tv) { /* on the TV the lid does nothing */
		pp_log_event("lid", "%s tv=1 in_game=1", closed ? "closed" : "open");
		if (!closed && !*kill_at) hdmi_recheck("lid", 1); /* the lid opened */
		return;
	}
	if (closed && !*kill_at) {
		if (!game_sleep_gate(1)) *power_down_at = 0; /* Power held as it closed: no hold after the wake (its release is flushed) */
		g_game_sleep_lid = 1;
		game_sleep(pid, kill_at);
		g_game_sleep_lid = 0;
	} else if (!closed && g_game_dark) {
		g_game_dark = 0;
		screen_on("lid");
		if (!*kill_at) hdmi_recheck("lid", 1); /* the screen back */
	}
}

static void game_lid_tick(pid_t pid, uint64_t *power_down_at, uint64_t *kill_at)
{
	/* Every event, in order, logged before it is acted on (g_lid: the state before it), as lid_tick. */
	for (int v; (v = pp_input_lid_event()) >= 0;) {
		int closed = v != 0, was = g_lid_closed;
		if (pp_testlog)
			pp_log_event("lid_event", "value=%d g_lid=%d acted=%s", v, was,
			             closed == was ? "none"
			             : !closed ? (g_game_dark ? "screen_on" : "none")
			             : *kill_at ? "none" : game_sleep_gate(1) ? "skipped" : "game_sleep");
		if (closed != was) game_lid_change(closed, pid, power_down_at, kill_at);
	}
	/* A change known only from the kernel's answer (a flush around a sleep dropped its events). */
	int closed = pp_input_lid_closed();
	if (closed != g_lid_closed) game_lid_change(closed, pid, power_down_at, kill_at);
}

/* The game's end. The light back on if the game left it off (unless the power-off alarm's stop:
 * the screen stays off). The lid's remembered state "open", as the menu's screen is lit again: a lid
 * still closed now is acted on at once by the menu's loop as any close (lid_tick: sleep, or on the
 * charger the screen off), as when a game ignored the lid; one open, nothing. */
static void game_lid_back(void)
{
	if (g_game_dark && !g_poweroff_after_game) pp_backlight_power(1);
	g_game_dark = 0;
	g_lid_closed = 0;
}


/* ---- The sleep loop and the sound probe, test only: pp_sleeploop=<1..200> with pp_testlog=1; nothing of it otherwise.
 * 12 s after a game's game_launch, each round: probe pre, a game sleep (reason game_loop) woken by rtc1's alarm
 * LOOP_ALARM_S ahead, the usual wake work, probes post1 and post2 (1 and 2 s after the return), the round's line, then
 * play on for the round's gap (pp_sleeploop_gap ms, else the cycle g_loop_gaps) and go round. It ends after n rounds,
 * at the game's end, at a wake by anything but the alarm, at an ordinary sleep of the game's, if rtc1 cannot be read or
 * armed, or at the first stalled wake (dma_moved=0 at post2: why=stalled); after a stall or a full loop no further loop
 * starts in this boot. At 12 s and 13 s after every game's launch (5 s and 6 s on a later game that runs no loop), two
 * probes and a game_snd line.
 * The loop's two files (sleep_h700.h): the marks before_mem (synced before the write of mem), after_mem, after_audio
 * and wake_done (queued: nothing in this thread waits for the card from the write's return to the end of the wake
 * work); every snd_probe line in the data file, none in the log; sync_ms= on the wake line, dropped= on the end
 * line. */
#define LOOP_START_MS 12000
#define GAME_SND_LATER_MS 5000  /* game_snd's first probe on a game that runs no loop */
#define GAME_SND_SECOND_MS 1000 /* game_snd's second probe after its first */
static const int g_loop_gaps[4] = { 2000, 3000, 5000, 10000 };
static struct {
	int on, started;  /* armed for this game; its start line written */
	int i, stage;     /* the round; 0 next round at `at`, 1 post1 at `at`, 2 post2 at `at` */
	uint64_t at, woke;
	const char *by;
	int rounds, stalls;
	struct pp_snd_probe p1;
	uint64_t sync_ms; /* the round's before_mem (the queue written out, the mark written and synced) */
} g_loop;
static int g_loop_over;  /* a loop stalled or ran all its rounds this boot: no further loop */
static int g_loop_games; /* games started this boot with the words (game_snd n=) */
static struct {
	int on, stage;    /* stage 0: first probe at `at`; 1: the second and the line at `at` */
	uint64_t at, launch, a_ms; /* the launch, the first probe's ms after it (at_ms=) */
	struct pp_snd_probe a;
} g_gsnd;

static void loop_begin(int game)
{
	memset(&g_loop, 0, sizeof g_loop);
	memset(&g_gsnd, 0, sizeof g_gsnd);
	if (!g_sleeploop_n || !pp_testlog || !game) return;
	uint64_t start = g_loop_over ? GAME_SND_LATER_MS : LOOP_START_MS; /* 5 s on a game with no loop */
#ifdef PP_HOST
	if (!g_loop_over && getenv("PP_FAKE_LOOP_START_MS")) start = (uint64_t)atoi(getenv("PP_FAKE_LOOP_START_MS")); /* host tests */
#endif
	g_loop_games++;
	g_gsnd.on = 1;
	g_gsnd.launch = pp_now_ms();
	g_gsnd.at = g_gsnd.launch + start;
	if (g_loop_over) return;
	g_loop.on = 1;
	g_loop.at = g_gsnd.at + GAME_SND_SECOND_MS; /* game_snd first (loop_tick) */
}

static int loop_wait_ms(uint64_t now)
{
	int t = -1;
	if (g_gsnd.on) t = now >= g_gsnd.at ? 0 : (int)(g_gsnd.at - now);
	if (g_loop.on) {
		int l = now >= g_loop.at ? 0 : (int)(g_loop.at - now);
		if (t < 0 || l < t) t = l;
	}
	return t;
}

static void num_or_dash(char *out, size_t len, long long v)
{
	if (v < 0) snprintf(out, len, "-");
	else snprintf(out, len, "%lld", v);
}

static void loop_probe(const char *at, struct pp_snd_probe *out)
{
	struct pp_snd_probe p;
	char hw[24], ap[24], dma[24];
	pp_snd_probe_read(&p);
	num_or_dash(hw, sizeof hw, p.hw_ptr);
	num_or_dash(ap, sizeof ap, p.appl_ptr);
	num_or_dash(dma, sizeof dma, p.dma_irq);
	/* Into the loop's data file (queued), not the log */
	pp_loop_line(PP_LOOP_DATA, "snd_probe", "i=%d at=%s state=%s hw_ptr=%s appl_ptr=%s dma_irq=%s spk=%s dac=%s plugged=%d",
	             g_loop.i, at, p.state, hw, ap, dma, p.spk, p.dac, plugged_now());
	if (out) *out = p;
}

/* The marks file (sleep_h700.h). before_mem: here, after the queue is written out and the data
 * file synced (the round's pre lines are on the card before the unit sleeps), written and synced; its
 * time and counter right before its write. The ms it all took (the wake line's sync_ms=). */
static uint64_t loop_mark_before(void)
{
	uint64_t t = pp_now_ms();
	char cnt[24];
	pp_loop_files_drain();
	pp_cnt_text(cnt, sizeof cnt);
	pp_loop_mark_write("i=%d at=before_mem cnt=%s", g_loop.i, cnt);
	return pp_now_ms() - t;
}

/* Right after the write of mem returned (refused or not), before the menu touches the light:
 * bl_power as the kernel left it (0: its resume lit the backlight) and the ARM counter, taken now;
 * the line queued for the writer thread, which touches no file for PP_LOOP_CARD_HOLDOFF_MS from here. */
static void loop_mark_after(uint64_t sync_ms)
{
	char bl[24], cnt[24];
	g_loop.sync_ms = sync_ms;
	pp_loop_files_hold(); /* the writer touches no file for PP_LOOP_CARD_HOLDOFF_MS from now */
	num_or_dash(bl, sizeof bl, pp_backlight_power_read());
	pp_cnt_text(cnt, sizeof cnt);
	pp_loop_line(PP_LOOP_MARKS, "mark", "i=%d at=after_mem bl_power=%s cnt=%s", g_loop.i, bl, cnt);
}

/* after_audio (the wake's sound set-up has returned: audio_ms= as game_wake's) and wake_done (the wake
 * work is over, game_wake logged): taken now, queued. */
static void loop_mark_wake(const char *at, long long audio_ms)
{
	char cnt[24];
	pp_cnt_text(cnt, sizeof cnt);
	if (audio_ms >= 0) pp_loop_line(PP_LOOP_MARKS, "mark", "i=%d at=%s cnt=%s audio_ms=%lld", g_loop.i, at, cnt, audio_ms);
	else pp_loop_line(PP_LOOP_MARKS, "mark", "i=%d at=%s cnt=%s", g_loop.i, at, cnt);
}

/* 12 s and 13 s after a game's game_launch, two probes (no lines of their own) and one line. */
static void game_snd_tick(void)
{
	if (!g_gsnd.on || pp_now_ms() < g_gsnd.at) return;
	if (g_gsnd.stage == 0) {
		g_gsnd.a_ms = pp_now_ms() - g_gsnd.launch;
		pp_snd_probe_read(&g_gsnd.a);
		g_gsnd.stage = 1;
		g_gsnd.at += GAME_SND_SECOND_MS;
		return;
	}
	struct pp_snd_probe b, *a = &g_gsnd.a;
	uint64_t b_ms = pp_now_ms() - g_gsnd.launch;
	pp_snd_probe_read(&b);
	g_gsnd.on = 0;
	char h0[24], h1[24], d0[24], d1[24], mv[4], dm[4];
	num_or_dash(h0, sizeof h0, a->hw_ptr);
	num_or_dash(h1, sizeof h1, b.hw_ptr);
	num_or_dash(d0, sizeof d0, a->dma_irq);
	num_or_dash(d1, sizeof d1, b.dma_irq);
	num_or_dash(mv, sizeof mv, a->hw_ptr >= 0 && b.hw_ptr >= 0 ? b.hw_ptr > a->hw_ptr : -1);
	num_or_dash(dm, sizeof dm, a->dma_irq >= 0 && b.dma_irq >= 0 ? b.dma_irq > a->dma_irq : -1);
	pp_log_event("game_snd", "n=%d state=%s hw_ptr=%s,%s dma_irq=%s,%s moved=%s dma_moved=%s at_ms=%llu,%llu", g_loop_games,
	             b.state, h0, h1, d0, d1, mv, dm, (unsigned long long)g_gsnd.a_ms, (unsigned long long)b_ms);
}

static void loop_end(const char *why)
{
	if (!g_loop.on) return;
	g_loop.on = 0;
	if (!g_loop.started) return;
	pp_log_event("sleeploop", "end rounds=%d stalls=%d why=%s dropped=%d", g_loop.rounds, g_loop.stalls, why,
	             pp_loop_files_dropped());
	pp_loop_files_close(); /* synced and closed by the writer thread, no wait */
}

/* An ordinary sleep of the game's (a Power tap, the lid) after the loop began: over, after its wake. */
static void loop_interrupted(const char *why)
{
	if (g_loop.on && g_loop.started) loop_end(why);
}

static void loop_tick(pid_t pid, uint64_t *kill_at)
{
	if (*kill_at) return;
	if (g_gsnd.on) { /* before the loop's first round */
		game_snd_tick();
		return;
	}
	if (!g_loop.on || pp_now_ms() < g_loop.at) return;
	if (g_loop.stage == 0) {
		long long r1;
		if (!g_loop.started) {
			char gaps[48];
			g_loop.started = 1;
			pp_loop_files_open(pp_games_root()); /* the writer thread (once) and the loop's files */
			if (g_sleeploop_gap) snprintf(gaps, sizeof gaps, "%d", g_sleeploop_gap);
			else snprintf(gaps, sizeof gaps, "%d,%d,%d,%d", g_loop_gaps[0], g_loop_gaps[1], g_loop_gaps[2], g_loop_gaps[3]);
			pp_log_event("sleeploop", "start n=%d alarm_s=%d gaps_ms=%s", g_sleeploop_n, LOOP_ALARM_S, gaps);
		}
		if (pp_rtc1_now(&r1) != 0) { /* no alarm can be armed: no sleep that only Power could end */
			loop_end("alarm_failed");
			return;
		}
		g_loop.i++;
		loop_probe("pre", NULL);
		int drops = g_lid_drops, resleeps = g_lid_resleeps;
		g_loop_sleep = 1;
		game_sleep(pid, kill_at);
		g_loop_sleep = 0;
		int refused = g_game_sleep_r == SLEEP_REFUSED;
		g_loop.by = refused ? "other" : g_lid_resleeps != resleeps || g_lid_drops != drops ? "lid" : g_woke.by;
		g_loop.woke = refused ? pp_now_ms() : g_woke.ms;
		g_loop.stage = 1;
		g_loop.at = g_loop.woke + 1000;
		return;
	}
	if (g_loop.stage == 1) {
		loop_probe("post1", &g_loop.p1);
		g_loop.stage = 2;
		g_loop.at = g_loop.woke + 2000;
		return;
	}
	struct pp_snd_probe p2;
	char gap[16], moved[4], dma[4];
	loop_probe("post2", &p2);
	int mv = g_loop.p1.hw_ptr >= 0 && p2.hw_ptr >= 0 ? p2.hw_ptr > g_loop.p1.hw_ptr : -1;
	int dm = g_loop.p1.dma_irq >= 0 && p2.dma_irq >= 0 ? p2.dma_irq > g_loop.p1.dma_irq : -1;
	/* No DMA interrupt between post1 and post2 while the PCM is open (a state at both) */
	int stalled = dm == 0 && strcmp(g_loop.p1.state, "-") && strcmp(p2.state, "-");
	int last = stalled || strcmp(g_loop.by, "alarm") || g_loop_alarm_rc || g_loop.i >= g_sleeploop_n;
	int g = g_sleeploop_gap ? g_sleeploop_gap : g_loop_gaps[(g_loop.i - 1) % 4];
	if (last) snprintf(gap, sizeof gap, "-");
	else snprintf(gap, sizeof gap, "%d", g);
	num_or_dash(moved, sizeof moved, mv);
	num_or_dash(dma, sizeof dma, dm);
	pp_log_event("sleeploop", "wake i=%d by=%s gap_ms=%s moved=%s dma_moved=%s sync_ms=%llu", g_loop.i, g_loop.by, gap, moved,
	             dma, (unsigned long long)g_loop.sync_ms);
	g_loop.rounds++;
	if (mv == 0) g_loop.stalls++;
	if (stalled) { /* the first stalled wake ends it, and no loop starts again this boot */
		g_loop_over = 1;
		loop_end("stalled");
	} else if (g_loop_alarm_rc) {
		loop_end("alarm_failed");
	} else if (strcmp(g_loop.by, "alarm")) {
		char why[24];
		snprintf(why, sizeof why, "woke_%s", g_loop.by);
		loop_end(why);
	} else if (last) {
		g_loop_over = 1; /* all rounds done, no loop again this boot */
		loop_end("done");
	} else {
		g_loop.stage = 0;
		g_loop.at = g_loop.woke + (uint64_t)g;
	}
}

/* Test only (with pp_testlog=1, after every game): RetroArch's ALSA lines in its log this
 * run, counted (the lines are rate-limited: lines, not events): "recover where=" (and of them those
 * with state=SUSPENDED), "wait timeout", "gave up". Zeros when there are none or no log. */
static void ra_alsa_line(void)
{
	if (!pp_testlog) return;
	int rec = 0, rec_s = 0, to = 0, gu = 0;
	char line[700];
	FILE *f = fopen(ra_log_path(), "r");
	if (f) {
		while (fgets(line, sizeof line, f)) {
			const char *p = strstr(line, "[ALSA] PaperPlane: ");
			if (!p) continue;
			p += 19;
			if (!strncmp(p, "recover where=", 14)) {
				rec++;
				if (strstr(p, " state=SUSPENDED ")) rec_s++;
			} else if (!strncmp(p, "wait timeout", 12)) {
				to++;
			} else if (!strncmp(p, "gave up", 7)) {
				gu++;
			}
		}
		fclose(f);
	}
	pp_log_event("ra_alsa", "recovers=%d timeouts=%d gave_up=%d recovers_suspended=%d", rec, to, gu, rec_s);
}

/* "RetroArch settings": only once the card is in, since that is where anything saved goes. */
static void open_retroarch_menu(void)
{
	if (!atomic_load(&pp_startup.settings_ready) || !atomic_load(&pp_startup.games_ready) ||
	    atomic_load(&pp_startup.card) != CARD_READY) {
		pp_ui_banner(T("The card is not ready: RetroArch's menu needs GAMES."));
		return;
	}
	run_game(NULL);
}

/* "Reset RetroArch settings", once confirmed: the next launch has the root's settings. */
static void reset_retroarch(void)
{
	int r = pp_worker_reset_retroarch(3000);
	if (r >= 0) atomic_store(&pp_startup.ra_saved, 0);
	pp_ui_banner(r >= 0 ? T("RetroArch settings are back to the defaults.")
	             : r == -2 ? T("The card did not answer. Try the reset again.")
	             : T("Failed to remove some files. See PaperPlane/logs."));
}

static int card_ready_or_say(void)
{
	if (atomic_load(&pp_startup.systems_ready) && atomic_load(&pp_startup.card) == CARD_READY) return 1;
	pp_ui_banner(T("Card not ready"));
	return 0;
}

/* An installer (its process group pid) to its end, while the menu shows that it is installing (busy); name for the log.
 * Keys do nothing meanwhile but a Power hold, which stops it (SIGTERM to its group, SIGKILL after KILL_AFTER_MS), as in
 * a game; PaperPlane's own stop does the same (g_got_term). Its exit code, or INSTALL_STOPPED. */
#define INSTALL_STOPPED (-2)
static int installer_wait(pid_t pid, const char *name, const char *busy)
{
	pp_ui_busy(busy);
	redraw();
	uint64_t t0 = pp_now_ms(), power_down_at = 0, kill_at = 0;
	struct pollfd pfd[PP_MAX_INPUT_FDS + 1];
	int fds[PP_MAX_INPUT_FDS];
	struct pp_key_event ev[16];
	int nfds = pp_input_fds(fds, PP_MAX_INPUT_FDS, 1), status = 0;
	pp_log_event(name, "start");
	while (waitpid(pid, &status, WNOHANG) != pid) {
		int n = 0;
		pfd[n].fd = g_sig[0]; pfd[n++].events = POLLIN;
		for (int i = 0; i < nfds; i++) { pfd[n].fd = fds[i]; pfd[n++].events = POLLIN; }
		if (poll(pfd, (nfds_t)n, 200) < 0) {
			if (errno != EINTR) usleep(10000);
			for (int i = 0; i < n; i++) pfd[i].revents = 0;
		}
		if (pfd[0].revents & POLLIN) drain(g_sig[0]);
		int ended = 0;
		for (int i = 1; i < n; i++) {
			if (!(pfd[i].revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL))) continue;
			int got = pfd[i].revents & POLLNVAL ? 0 : pp_input_read(pfd[i].fd, ev, 16);
			for (int k = 0; k < got; k++)
				if (ev[k].btn == B_POWER) power_down_at = ev[k].pressed ? pp_now_ms() : 0;
			if (pfd[i].revents & (POLLHUP | POLLERR | POLLNVAL)) { pp_input_ended(pfd[i].fd); ended = 1; }
		}
		if (ended) nfds = pp_input_fds(fds, PP_MAX_INPUT_FDS, 1); /* a removed node (input.h pp_input_ended) */
		uint64_t now = pp_now_ms();
		if (!kill_at && ((power_down_at && now >= power_down_at + POWER_HOLD_IN_GAME_MS) || g_got_term)) {
			pp_log("%s: stopping it", name);
			kill(-pid, SIGTERM);
			kill_at = now + KILL_AFTER_MS;
		}
		if (kill_at && now >= kill_at) {
			kill(-pid, SIGKILL);
			kill_at = now + 60000;
		}
	}
	kill(-pid, SIGKILL); /* anything it left */
	int rc = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
	pp_log_event(name, "rc=%d ms=%llu stopped=%d", rc, (unsigned long long)(pp_now_ms() - t0), kill_at != 0);
	pp_input_flush();
	pp_ui_busy(NULL);
	return kill_at ? INSTALL_STOPPED : rc;
}

/* Settings > Install PortMaster (ports.h): pm-install.py downloads PortMaster's release into Roms/ports. Then the result
 * in the banner, and Ports in the list once it has its first script. */
static void install_portmaster(void)
{
	if (!card_ready_or_say()) return;
	pid_t pid = pp_portmaster_install_start();
	if (pid < 0) {
		pp_ui_banner(pp_portmaster_install_text(-1));
		return;
	}
	const int rc = installer_wait(pid, "portmaster_install", T("Installing PortMaster..."));
	if (g_got_term) return;
	pp_ui_banner(rc == INSTALL_STOPPED ? T("Install stopped") : pp_portmaster_install_text(rc));
	ports_list_changed();
	redraw();
}

/* A on Settings > Install PICO-8's screen (pico8_screen.h). Installed: back to Settings, its row gone, and the PICO-8
 * list read again (Splore). Not: the screen stays, with what went wrong. */
static void install_pico8(void)
{
	static struct pp_roms roms;
	if (!card_ready_or_say()) return;
	if (!pp_pico8_zips()) {
		pp_ui_banner(pp_pico8_install_text(PP_PICO8_NO_ZIP));
		return;
	}
	pid_t pid = pp_pico8_install_start();
	if (pid < 0) {
		pp_ui_banner(pp_pico8_install_text(-1));
		return;
	}
	const int rc = installer_wait(pid, "pico8_install", T("Installing PICO-8..."));
	if (g_got_term) return;
	pp_ui_banner(rc == INSTALL_STOPPED ? T("Install stopped") : pp_pico8_install_text(rc));
	if (rc == 0) {
		pp_p8s_close();
		pp_roms_read(pp_games_root(), NULL, &roms); /* all of it: PICO-8's games may be in other folders too */
		pp_ui_folders_changed("Roms/pico8", "", &roms);
	}
	redraw();
}

/* A game from a state (A on a list or on Recent games): PP_RESUME_LOAD=state in emu, the emulator that wrote it, which
 * holds its picture until the game is restored. A state that does not load (exit code PP_RESUME_LOAD_FAILED: the core
 * changed, a damaged file) is set aside (saves_layout.h pp_state_keep), and the game starts again at once from its
 * start, logged as failed_event with wrote, the core's build at the state's exit or "", with no error shown and no menu
 * between (run_game). Recent games' way into the game, if any, is over after the first start. */
static void launch_from_state(const struct pp_launch_req *req, const char *state, const struct pp_emulator *emu, const char *wrote,
                              const char *failed_event)
{
	snprintf(g_resume_load, sizeof g_resume_load, "PP_RESUME_LOAD=%s", state);
	g_load_emu = emu;
	run_game(req);
	const int failed = g_last_rc == PP_RESUME_LOAD_FAILED;
	g_resume_load[0] = 0;
	g_load_emu = NULL;
	if (!g_next.set) { /* not drawn: no game started */
		pp_sw_exit_end();
		g_sw_exit = 0;
	}
	g_sw_resume = 0;
	g_sw_pic = NULL;
	if (failed && !g_got_term && !g_poweroff_after_game) {
		load_failed_log(failed_event, "", req, emu, wrote);
		pp_state_keep(state, state);
		g_fresh_start = 1;
		run_game(req);
		g_fresh_start = 0;
	}
}

/* The entry's exit save where the newer one of it is now (saves_layout.h); that one's build is not known. */
static void exit_state_now(struct pp_recent_entry *e, const struct pp_system *sys)
{
	if (pp_state_follow(pp_games_root(), sys, e->emu, e->state, sizeof e->state)) e->core_id[0] = 0;
}

/* Why the game's in-game saves count more than its exit save (save_note.h), or NULL. */
static const char *newer_save(const struct pp_launch_req *req, const char *state, const struct pp_save_note *note)
{
	const char *why = pp_sn_newer(note, pp_games_root(), req->sys, req->rom, state);
	if (why) pp_log_event("exit_state_skipped", "system=%s why=%s", req->sys->key, why);
	return why;
}

/* The exit save A on a game in a list resumes (list_launch), as A on Recent games: when Recent games has an entry for
 * the game, the entry decides (its state when it names one that is there, of an emulator the image has; none for an
 * entry without one: hardcore, a core without states); with no entry (taken off with X, pushed out of the list), the
 * newest its system's emulators have written (saves_layout.h pp_exit_state_path), of two as old the one Settings names.
 * 1 with the path in out, its emulator in *emu and that one's build then, "" when not known, in id; 0: none; -1: one,
 * but the in-game save is newer. */
static int list_exit_state(const struct pp_launch_req *req, char *out, size_t len, const struct pp_emulator **emu, char id[PP_CORE_ID_LEN])
{
	static struct pp_recent list;
	static char path[4096];
	const char *root = pp_games_root();
	*emu = NULL;
	*id = 0;
	if (REQ_IS_PORT(req) || p8_wanted(req)) return 0;
	int i = pp_recent_load(root, &list) == 0 ? pp_recent_find(&list, req->rom, pp_gc_card()) : -1;
	if (i >= 0) {
		struct pp_recent_entry *e = &list.e[i];
		if (!e->state[0]) return 0;
		exit_state_now(e, req->sys);
		if (access(e->state, F_OK) != 0 || !emu_there(req->sys, e->emu) || pp_chv_hardcore(req->sys, e->emu)) return 0;
		snprintf(out, len, "%s", e->state);
		*emu = e->emu;
		memcpy(id, e->core_id, sizeof e->core_id);
		return newer_save(req, out, &e->note) ? -1 : 1;
	}
	const struct pp_emulator *e = pp_emu_row(req->sys->key, 0);
	const char *const chosen = pp_settings_emulator(&g_set, req->sys->key);
	struct stat st;
	time_t best = 0;
	int found = 0;
	for (int k = 0; e || !k; e = pp_emu_row(req->sys->key, ++k)) {
		if (pp_exit_state_path(root, req->sys, e, req->rom, path, sizeof path) != 0) continue;
		pp_state_follow(root, req->sys, e, path, sizeof path);
		if (stat(path, &st) != 0) continue;
		if (found && (st.st_mtime < best || (st.st_mtime == best && strcmp(e->word, chosen)))) continue;
		if (!emu_there(req->sys, e) || pp_chv_hardcore(req->sys, e)) continue;
		snprintf(out, len, "%s", path);
		*emu = e;
		best = st.st_mtime;
		found = 1;
	}
	if (!found) return 0;
	return newer_save(req, out, NULL) ? -1 : 1;
}

/* A on a game in a list: its exit save (list_exit_state) through launch_from_state, as A on Recent games; without one,
 * the emulator's own start (standalone PPSSPP: its auto load of the newest numbered state, run-ppsspp.sh); with a newer
 * in-game save, from its start. */
static void list_launch(const struct pp_launch_req *req)
{
	static char state[4096];
	char id[PP_CORE_ID_LEN];
	const struct pp_emulator *emu;
	const int have = list_exit_state(req, state, sizeof state, &emu, id);
	if (have <= 0) {
		g_fresh_start = have < 0;
		run_game(req);
		g_fresh_start = 0;
		return;
	}
	pp_log_event("list_resume", "system=%s emulator=%s", req->sys->key, emu ? emu->word : "retroarch");
	launch_from_state(req, state, emu, id, "list_resume_failed");
}

/* A or Y on Recent games (switcher.h): the selected game. A with its exit save there: launch_from_state, behind the
 * Resuming screen over its last frame; A without one (an entry with no state, a state gone, one of an
 * emulator the image does not have): the emulator's own start, as A on a list. A with a newer in-game save
 * (newer_save), and Y: from its start (g_fresh_start).
 * switcher_pick, at the key: the game into l, and Recent games closed with its way out held (g_sw_exit); -1 when no
 * game is selected or its save could not be copied. switcher_start: the game. Back in the menu, the home screen. */
static int switcher_pick(struct sw_launch *l, const struct pp_launch_req *req, int resume)
{
	const struct pp_system *sys;
	char title[256];
	g_sw_key_ms = pp_now_ms();
	anim_end(); /* a slide's run of frames ends at the key */
	memset(&l->pic, 0, sizeof l->pic);
	l->req = *req;
	const int have = pp_sw_selected(&l->e, &sys, title, sizeof title, resume ? &l->pic : NULL) == 0;
	const int gone = have && !emu_there(sys, l->e.emu);
	if (have && resume && l->e.state[0]) exit_state_now(&l->e, sys);
	const int hardcore = have && resume && pp_chv_hardcore(sys, l->e.emu); /* no states: from its start (cheevos.h) */
	l->why = !have ? "" : !resume ? "restart" : hardcore ? "hardcore" : !l->e.state[0] ? "no_state"
	       : access(l->e.state, F_OK) != 0 ? "state_missing" : gone ? "emulator" : newer_save(req, l->e.state, &l->e.note);
	l->from_start = !resume || (l->why && !strncmp(l->why, "save_", 5));
	if (have && l->why && save_ready(&l->req) < 0) { /* Recent games stays */
		free((void *)l->pic.px);
		l->pic.px = NULL;
		return -1;
	}
	/* The way out: the zoom into the Resuming screen for a resume, else the fade. */
	g_sw_exit = pp_ui_switcher_leave(!l->why, l->pic.px ? &l->pic : NULL) == 0 ? (!l->why ? 1 : 2) : 0;
	if (have) return 0;
	pp_sw_exit_end();
	g_sw_exit = 0;
	return -1;
}

static void switcher_start(struct sw_launch *l)
{
	pp_log_event("switcher_launch", "system=%s resume=%d%s%s", l->req.sys->key, !l->why, l->why ? " why=" : "", l->why ? l->why : "");
	g_save_looked = 1;
	if (!l->why) {
		g_sw_resume = 1;
		g_sw_pic = l->pic.px ? &l->pic : NULL;
		launch_from_state(&l->req, l->e.state, l->e.emu, l->e.core_id, "switcher_load_failed");
	} else {
		g_fresh_start = l->from_start;
		run_game(&l->req);
		g_fresh_start = 0;
		if (!g_next.set) { /* not drawn: no game started */
			pp_sw_exit_end();
			g_sw_exit = 0;
		}
	}
	free((void *)l->pic.px);
	l->pic.px = NULL;
}

static void switcher_launch(const struct pp_launch_req *req, int resume)
{
	static struct sw_launch l;
	if (switcher_pick(&l, req, resume) == 0) switcher_start(&l);
}

/* The game chosen on Recent games in the one that has just ended (quick_leave), and the one chosen in that one, and so
 * on: after every way into a game. Its frame goes on being shown while it starts. */
static void quick_next_run(void)
{
	static struct sw_launch l;
	while (g_next.set) {
		l = g_next.l;
		g_next.set = 0;
		g_sw_carried = 1;
		switcher_start(&l);
		g_sw_carried = 0; /* no game started */
		if (!g_next.set) pp_ui_launch_done();
	}
}

/* The button sounds' device (uisound.h) kept open while the menu is in front with the screen on, from the end of the
 * menu's start (after the first frame, the settings and the worker's sound set-up), so a first key finds the speaker
 * up; given up when the screen goes off. A game, a sleep and the exit give it up themselves, and the next pass of the
 * main loop after them keeps it again. Sounds Off or volume 0: nothing is opened (pp_uisound_configure). */
static void sounds_front(void)
{
	if (!g_settings_loaded || !atomic_load(&pp_startup.audio_ready)) return;
	int front = !g_idle.screen_off;
	if (front == pp_uisound_kept()) return;
	if (front) pp_uisound_front(1);
	else pp_uisound_release_begin("screen_off");
}

/* The held key that has already knocked at its list's end: one knock a hold, not one a repeat. */
static enum pp_btn g_bump_btn = BTN_NONE_;

/* The key's sound (uisound.h), from what it did: before and after are pp_ui_nav_sig around the key (0: a screen with
 * its own keys, whose A and B are not seen: every A or B there counts as acting), move_before and move_after
 * pp_ui_move_sig (which sees those screens' moves too). A and B sound when they act; a move key ticks when the
 * selection or a setting moved, and knocks once a hold when it could not. Volume, Power, Start, Select and Fn/Menu
 * make no sound. */
static void button_sound(enum pp_btn b, int repeat, enum pp_action act, unsigned long long before,
                         unsigned long long after, unsigned long long move_before, unsigned long long move_after)
{
	int acted = before == 0 || before != after || act != ACT_NONE;
	int moved = move_before == 0 || move_before != move_after || act != ACT_NONE;
	if (!repeat) g_bump_btn = BTN_NONE_;
	/* A that starts a game: only on a device already open. A first open would power the speaker up for 32 ms
	 * just before the game's own open, and the launch would wait for it at the hand-over (pp_uisound_release). */
	int launch = act == ACT_LAUNCH || act == ACT_RA_MENU || act == ACT_SW_RESUME || act == ACT_SW_RESTART;
	switch (b) {
	case B_A:
		if (launch) pp_uisound_play_warm(PP_SND_CONFIRM);
		else if (acted) pp_uisound_play(PP_SND_CONFIRM);
		break;
	case B_B: if (acted) pp_uisound_play(PP_SND_BACK); break;
	case B_UP: case B_DOWN: case B_LEFT: case B_RIGHT: case B_L1: case B_R1: case B_L2: case B_R2:
		if (moved) {
			g_bump_btn = BTN_NONE_;
			pp_uisound_play(PP_SND_MOVE);
		} else if (g_bump_btn != b) {
			g_bump_btn = b;
			pp_uisound_play(PP_SND_BUMP);
		}
		break;
	default: break;
	}
}

/* A key went down (handle_press, saver_key): its time, for the launch it may start (run_game's since_key_ms, the
 * Starting label's time), and the first key's mark. */
static void key_down(enum pp_btn b, int repeat)
{
	g_press_ms = pp_now_ms();
	if (!g_first_key_done && !repeat) {
		g_first_key_done = 1;
		g_vsync_ok = 1;
		pp_mark("first_input");
		pp_log_event("first_key", "btn=%d", (int)b);
	}
}

static void handle_press(enum pp_btn b, int repeat)
{
	struct pp_launch_req req;
	enum pp_setting_id changed = SET_COUNT;
	key_down(b, repeat);
	pp_marquee_restart(); /* a repeat too (draw.h) */
	if (b == B_VOLUP || b == B_VOLDOWN) { volume_key(b, 0); return; }
	/* Settings > Volume steps the Bluetooth level while it is the output: the relay's first (volume_key). */
	if (g_snd_out == SND_BT && (b == B_LEFT || b == B_RIGHT) && pp_ui_in_settings()) bt_volume_read();
	pp_ui_repeating(repeat);
	unsigned long long sig = pp_ui_nav_sig(), msig = pp_ui_move_sig();
	enum pp_action act = pp_ui_key(b, pp_input_is_held(B_F), &req, &changed);
	/* The sound is asked for before the action, which may be a game; a setting first, so that turning Button sounds
	 * on sounds and turning it off does not. */
	if (act == ACT_SETTING) {
		apply_setting(changed);
		button_sound(b, repeat, act, sig, pp_ui_nav_sig(), msig, pp_ui_move_sig());
		return;
	}
	button_sound(b, repeat, act, sig, pp_ui_nav_sig(), msig, pp_ui_move_sig());
	const int on_the_card = act == ACT_LAUNCH || act == ACT_LAUNCH_FRESH || act == ACT_RA_MENU || act == ACT_PM_INSTALL || act == ACT_P8_INSTALL ||
	                        act == ACT_SW_RESUME || act == ACT_SW_RESTART;
	if (on_the_card && atomic_load(&pp_startup.systems_queued) && !gc_ready()) return;
	if (act == ACT_LAUNCH || act == ACT_LAUNCH_FRESH) pp_path_follow(pp_games_root(), req.rom, sizeof req.rom); /* renamed while the key waited */
	if (act == ACT_LAUNCH) list_launch(&req);
	else if (act == ACT_CARD_ON || act == ACT_CARD_OFF) {
		if (g_gc.busy || g_gc.want >= 0) return;
		g_gc.want = act == ACT_CARD_ON;
		pp_ui_card_switch(g_gc.want);
		gc_tick();
	} else if (act == ACT_LAUNCH_FRESH) {
		g_fresh_start = 1;
		run_game(&req);
		g_fresh_start = 0;
	}
	else if (act == ACT_POWEROFF) power_off("button");
	else if (act == ACT_REBOOT) restart("button");
	else if (act == ACT_TEXT_MENU) finish("menu");
	else if (act == ACT_RA_MENU) open_retroarch_menu();
	else if (act == ACT_RA_RESET) reset_retroarch();
	else if (act == ACT_PM_INSTALL) install_portmaster();
	else if (act == ACT_P8_INSTALL) install_pico8();
	else if (act == ACT_SW_RESUME || act == ACT_SW_RESTART) switcher_launch(&req, act == ACT_SW_RESUME);
	quick_next_run();
}

/* A key while the screensaver showed (it has ended: idle.h IDLE_SAVER_OFF): A starts its game as A in the game's list
 * does, with that key's time, sound (button_sound, as for ACT_LAUNCH) and launch (list_launch); Recent games, when it
 * was under the screensaver, closes first, as for a launch from it. Any other key does nothing more. Power never comes
 * here (handle_key). */
static void saver_key(enum pp_btn b)
{
	struct pp_launch_req req;
	key_down(b, 0);
	g_repeat_btn = BTN_NONE_;
	g_lat_skip = 1;
	int launch = b == B_A && pp_saver_game(&req) == 0;
	pp_log_event("screensaver_end", "why=key launch=%d", launch);
	if (!launch) return;
	if (!gc_ready()) return;
	pp_path_follow(pp_games_root(), req.rom, sizeof req.rom);
	pp_ui_switcher_close();
	button_sound(b, 0, ACT_LAUNCH, 0, 0, 0, 0);
	list_launch(&req);
	quick_next_run();
}

/* Fn/Menu (B_F) is also a modifier (F+Vol, F+Start): it acts alone only when let go with no other key pressed since
 * it went down (pp_ui_f_released). */
static int g_f_alone;

static void handle_key(const struct pp_key_event *e)
{
	pp_marquee_restart(); /* any key: a scrolling name back to its start (draw.h) */
	if (e->pressed && e->btn != B_F) g_f_alone = 0;
	if (e->btn == B_POWER && pp_now_ms() < g_ignore_power_until) {
		g_lat_skip = 1; /* the press that woke the device */
		return;
	}
	/* Power does nothing while an update installs (update_screen.h), except that it turns an unlit screen on as any key
	 * does; on a test image with pp_ignore_power=1 (testlog.h) not even that, so that a long hold reaches the power
	 * chip. */
	if (e->btn == B_POWER && pp_usc_busy() && (pp_ignore_power || !g_idle.screen_off)) {
		g_lat_skip = 1;
		return;
	}
	/* Power: a tap sleeps, a hold is the usual power action. With the screen off, Power
	 * only turns it on, as any key does. */
	if (e->btn == B_POWER && !pp_ui_power_asking() && !g_idle.screen_off) {
		if (e->pressed) {
			saver_end("power");
			pp_idle_input(&g_idle, idle_now());
			g_power_down_at = pp_now_ms();
		} else if (g_power_down_at) {
			g_power_down_at = 0;
			sleep_or_screen_off("button");
		}
		return;
	}
	/* Settings > Input test (input_test.h): every key but Power, pressed or let go, only lights there (no volume,
	 * no light, no repeat); the power dialog over it has its keys as anywhere. */
	int itest = pp_itest_active() && pp_itest_takes(e->btn) && !pp_ui_power_asking();
	if (!e->pressed && e->btn == B_F && g_f_alone) {
		g_f_alone = 0;
		pp_ui_f_released();
		return;
	}
	if (e->pressed) {
		/* A key while the screen is off only turns it on; one while the screensaver shows is its (saver_key). */
		enum pp_idle_action ia = pp_idle_input(&g_idle, idle_now());
		if (ia == IDLE_SAVER_OFF) {
			saver_key(e->btn);
			return;
		}
		if (ia == IDLE_SCREEN_ON) {
			if (g_sleep_after_files) pp_log_event("sleep_deferred", "cancelled_by=key");
			g_sleep_after_files = 0;
			screen_on("key");
			hdmi_recheck("key", 0); /* an unplug the kernel did not report while the screen was off */
			g_repeat_btn = BTN_NONE_;
			g_lat_skip = 1;
			return;
		}
		if (itest) {
			g_repeat_btn = BTN_NONE_;
			pp_itest_key(e->btn, 1, pp_now_ms());
			return;
		}
		if (e->btn == B_F) g_f_alone = 1;
		const int again = repeats(e->btn); /* on the screen it was pressed on too: B out of the games found deletes no text */
		handle_press(e->btn, 0);
		if (again && repeats(e->btn)) {
			g_repeat_btn = e->btn;
			g_repeat_since = pp_now_ms();
			g_repeat_next = g_repeat_since + (vol_key(e->btn) ? VOL_REPEAT_FIRST_MS : REPEAT_FIRST_MS);
#ifdef PP_HOST
			pp_log("host repeat_first next_ms=%llu", (unsigned long long)(g_repeat_next - g_repeat_since));
#endif
		}
	} else if (itest) {
		pp_itest_key(e->btn, 0, pp_now_ms());
	} else if (e->btn == g_repeat_btn) {
		g_repeat_btn = BTN_NONE_;
		hold_end();
	}
}

/* A Bluetooth device's toast, "<name> connected" or "<name> disconnected" in the footer, for BT_TOAST_MS or until a
 * key: a controller's node made or removed (input.h), an audio device's stream there or gone (bt_audio_read). Its name
 * as the kernel or ppbt gives it, cut to BT_TOAST_NAME bytes; never logged. */
#define BT_TOAST_MS 3000
#define BT_TOAST_NAME 32
static uint64_t g_toast_until;
static char g_toast[BT_TOAST_NAME + 96];

static void bt_toast(const char *name, int connected)
{
	size_t n = strlen(name);
	char shown[BT_TOAST_NAME + 1];
	snprintf(shown, sizeof shown, "%.*s%s", n > BT_TOAST_NAME ? BT_TOAST_NAME - 3 : (int)n, name, n > BT_TOAST_NAME ? "..." : "");
	snprintf(g_toast, sizeof g_toast, connected ? T("%s connected") : T("%s disconnected"), shown);
	pp_ui_toast(g_toast);
	g_toast_until = pp_now_ms() + BT_TOAST_MS;
}

/* A removed controller's held button repeats no more. */
void pp_input_pad_changed(const char *name, int connected)
{
	if (!connected) g_repeat_btn = BTN_NONE_;
	if (!g_game_loop) bt_toast(name, connected); /* in a game nobody sees it, and it would be old news after */
	pp_log_event("controller", "connected=%d", connected);
	pp_bt_row_watch(pp_now_ms()); /* the status bar's Bluetooth icon: ppbt's count follows the node (bt.h) */
}

/* Audio devices' toasts (bt.h pp_bt_audio_track): their holds, and what the last read of ppbt's files says. Only the
 * main loop runs these, so nothing is shown in a game; a game's changes are read after it, as their end state. */
static struct pp_bt_audio_state g_bt_audio;
static int bt_audio_held(void) { return pp_bt_audio_wait(&g_bt_audio, 0) >= 0; }

static int bt_audio_show(const struct pp_bt_audio_toast *t, int n)
{
	char name[PP_BT_NAME_MAX + 1];
	for (int i = 0; i < n; i++) {
		pp_bt_name_text(&t[i].name, name, sizeof name);
		bt_toast(name, t[i].connected);
		pp_log_event("bt_audio", "connected=%d", t[i].connected); /* never the name */
	}
	return n > 0;
}

/* After a read of the row's copy: the devices file too while an audio device streams or one is known (tmpfs), then
 * the toasts that are due. Returns 1 when one shows. */
static int bt_audio_read(void)
{
	static struct pp_bt_dev devs[PP_BT_DEVS];
	struct pp_bt_summary s;
	struct pp_bt_audio_toast t[PP_BT_AUDIO_MAX];
	pp_bt_row_summary(&s);
	const int held = bt_audio_held();
	int nd = s.valid && s.bt == BT_ON && (s.audio > 0 || g_bt_audio.n) ? pp_bt_read_devices(devs, PP_BT_DEVS) : 0;
	int k = pp_bt_audio_track(&g_bt_audio, &s, devs, nd, pp_now_ms(), t, PP_BT_AUDIO_MAX);
	if (bt_audio_held() && !held) pp_log_event("bt_audio", "held=1"); /* a stream gone: its toast waits */
	else if (held && !bt_audio_held() && g_bt_audio.n) pp_log_event("bt_audio", "back=1"); /* back in time: none */
	return bt_audio_show(t, k);
}

/* PaperPlane's Wi-Fi, as the status thread read it (wifi.h). */
static void take_wifi(void)
{
	struct pp_wifi_summary w;
	pp_wifi_status_get(&w);
#ifdef PP_HOST
	{ /* host tests only (script waitlog): the state the title bar and the Settings row now show, once per change */
		static int last_w = -1, last_c = -1;
		if (w.wifi != last_w || w.connected != last_c) pp_log_event("wifi_shown_host", "wifi=%d connected=%d", w.wifi, w.connected);
		last_w = w.wifi, last_c = w.connected;
	}
#endif
	pp_ui_set_wifi(&w);
}

/* Battery and charger. Plugging or pulling the charger restarts the idle clock. */
static int take_battery(void)
{
	struct pp_battery b;
	pp_status_get(&b);
	if (pp_battery_same(&b, &g_bat) && b.mv == g_bat.mv) return 0;
	if (g_bat.valid && pp_battery_plugged(&b) != pp_battery_plugged(&g_bat)) {
		pp_idle_touch(&g_idle, idle_now());
		g_unplugged = !pp_battery_plugged(&b);
	}
	g_bat = b;
	pp_ui_set_battery(&b);
	pp_scr_battery(b.valid, b.percent, pp_battery_plugged(&b)); /* a scraper run waits below its level (scraper.h) */
	return 1;
}

#ifdef PP_HOST
/* The script's waitbattery (input_fake.c): once the status thread's first pass is done, what it read is
 * taken now, as the wake byte it sent would have it taken (the battery, the Wi-Fi summary, and About's size and
 * refresh rate: the status thread reads the panel's rate before its first reading), so a snap after it has them
 * all. 0 until then. */
int pp_host_battery_taken(void)
{
	if (!pp_status_read_host()) return 0;
	take_battery();
	if (pp_wifi_available()) take_wifi();
	update_display_info();
	return 1;
}
#endif

/* The screensaver may start now (idle.h saver_ok): Screensaver delay set, a clip it can play, a screen it may cover. */
static int saver_ok(void) { return g_set.screensaver_s && pp_ui_calm() && pp_saver_clips() > 0; }

static int g_scr_awake;

/* The idle sleep waits: the charger rule, or a scraper run (scraper.h pp_scr_awake). */
static int sleep_held(void) { return (pp_battery_plugged(&g_bat) && charger_keeps_awake("idle")) || g_scr_awake; }

static void idle_tick(void)
{
	const int awake = pp_scr_awake();
	if (g_scr_awake && !awake) pp_idle_sleep_restart(&g_idle, idle_now()); /* Sleep delay from now, not a sleep at once */
	g_scr_awake = awake;
	const int held = sleep_held();
	const int saver = g_idle.saver;
	enum pp_idle_action a = pp_idle_tick(&g_idle, idle_now(), held, saver_ok());
	if (a == IDLE_SAVER_ON) {
		if (pp_saver_start() < 0) pp_idle_saver_end(&g_idle);
		else {
			g_vsync_ok = 1;
			pp_log_event("screensaver_start", "after_s=%d clips=%d", g_set.screensaver_s, pp_saver_clips());
		}
		redraw();
		return;
	}
	if (a == IDLE_SCREEN_OFF) {
		if (saver) pp_log_event("screensaver_end", "why=screen_off");
		pp_log_event("screen_off", "after_s=%d", g_set.screen_off_s);
		pp_backlight_power(0);
		a = pp_idle_tick(&g_idle, idle_now(), held, 0); /* "Immediately" sleeps now */
	}
	if (a == IDLE_SLEEP) enter_sleep("idle");
}

/* The status bar's Bluetooth icon after a change (bt.h pp_bt_row_watch), also with the screen off, so that it is right
 * when the screen comes back; not while the Bluetooth screen is open, which reads ppbt's files itself. */
static int bt_icon_watch(uint64_t now) { return !pp_bsc_active() && pp_bt_row_watching(now); }

static int next_timeout(uint64_t now)
{
	uint64_t next = g_clock_due;
	uint64_t idle = idle_to_ms(pp_idle_next_ms(&g_idle, idle_now(), sleep_held(), saver_ok()));
	if (!g_settings_loaded) idle = UINT64_MAX;
	if (idle < next) next = idle;
	if (g_repeat_btn && g_repeat_next < next) next = g_repeat_next;
	if (g_power_down_at && g_power_down_at + POWER_HOLD_MENU_MS < next) next = g_power_down_at + POWER_HOLD_MENU_MS;
	if (g_settings_due && g_settings_due < next) next = g_settings_due;
	if (g_osd_until && g_osd_until < next) next = g_osd_until;
	if (g_flush_due && g_flush_due < next) next = g_flush_due;
	if (pp_ui_is_loading() && now + 100 < next) next = now + 100;
	if (g_settings_loaded && pp_ui_themes_idle_wanted()) { /* a chosen community theme's check, once idle */
		uint64_t t = idle_now(), due = g_idle.last_input_ms + PP_TDIR_IDLE_MS;
		uint64_t at = now + (due > t ? idle_span_ms(due - t) : 0);
		if (at < next) next = at;
	}
	if (!g_idle.screen_off && !g_idle.saver && pp_marquee_due() < next) next = pp_marquee_due(); /* a cut name scrolling (draw.h) */
	if (!g_idle.screen_off && !g_idle.saver && pv_syn_due() < next) next = pv_syn_due(); /* a synopsis scrolling (preview.h) */
	int media = pp_media_timeout(now);
	if (media >= 0 && now + (uint64_t)media < next) next = now + (uint64_t)media;
	int wsc = g_idle.screen_off ? -1 : pp_wsc_timeout(now); /* the Wi-Fi screen reads ppwifi's files while shown */
	if (wsc >= 0 && now + (uint64_t)wsc < next) next = now + (uint64_t)wsc;
	int bsc = g_idle.screen_off ? -1 : pp_bsc_timeout(now); /* the Bluetooth screen reads ppbt's files while shown */
	if (bsc >= 0 && now + (uint64_t)bsc < next) next = now + (uint64_t)bsc;
	int nsc = g_idle.screen_off ? -1 : pp_nsc_timeout(now); /* Tailscale and Syncthing: their files while shown */
	if (nsc >= 0 && now + (uint64_t)nsc < next) next = now + (uint64_t)nsc;
	int ssc = g_idle.screen_off ? -1 : pp_ssc_timeout(now); /* the Scraper screen: the run's state while shown */
	if (ssc >= 0 && now + (uint64_t)ssc < next) next = now + (uint64_t)ssc;
	if (pp_scr_active() && now + PP_SCR_BACK_MS < next) next = now + PP_SCR_BACK_MS; /* a run's count, its end */
	int csc = pp_csc_timeout(now); /* the RetroAchievements screen: a login's end */
	if (csc >= 0 && now + (uint64_t)csc < next) next = now + (uint64_t)csc;
	int chv = pp_chv_timeout(now); /* pp-raproxy's end, a later try for the unlocks left (cheevos.h) */
	if (chv >= 0 && now + (uint64_t)chv < next) next = now + (uint64_t)chv;
	if (!g_idle.screen_off && pp_ui_net_rows_shown() && now + NSC_ROW_POLL_MS < next) next = now + NSC_ROW_POLL_MS;
	if (!g_idle.screen_off && pp_ui_bt_row_shown() && now + PP_BT_ROW_POLL_MS < next) next = now + PP_BT_ROW_POLL_MS;
	if (bt_icon_watch(now) && now + PP_BT_ROW_POLL_MS < next) next = now + PP_BT_ROW_POLL_MS;
	if (g_toast_until && g_toast_until < next) next = g_toast_until;
	int bta = pp_bt_audio_wait(&g_bt_audio, now); /* an audio device's disconnect, held (bt.h) */
	if (bta >= 0 && now + (uint64_t)bta < next) next = now + (uint64_t)bta;
	int fsc = pp_fsc_timeout(now); /* Files: the progress, and the end of what it runs */
	if (fsc >= 0 && now + (uint64_t)fsc < next) next = now + (uint64_t)fsc;
	int xsc = pp_xsc_timeout(now); /* File transfer: the server's files, while it is open */
	if (xsc >= 0 && now + (uint64_t)xsc < next) next = now + (uint64_t)xsc;
	int usc = pp_usc_timeout(now); /* Update: ppupdate's output, while it runs */
	if (usc >= 0 && now + (uint64_t)usc < next) next = now + (uint64_t)usc;
	int unt = pp_usc_notice_timeout(now); /* a start after an update: its notice, while it waits */
	if (unt >= 0 && now + (uint64_t)unt < next) next = now + (uint64_t)unt;
	int its = pp_itest_timeout(now, g_idle.screen_off); /* Input test: B's hold, a moving stick's next frame */
	if (its >= 0 && now + (uint64_t)its < next) next = now + (uint64_t)its;
	int oz = g_idle.screen_off ? -1 : oz_timeout(now); /* a Shelf's opening zoom held: its end at the latest */
	if (oz >= 0 && now + (uint64_t)oz < next) next = now + (uint64_t)oz;
	if (!g_idle.screen_off && !g_idle.saver && pp_ui_animating()) { /* Art Book Next: the next frame of a move or a fade-in */
		uint64_t u = mono_us(), due = g_next_frame_us > u ? now + (g_next_frame_us - u) / 1000 : now;
		if (due < next) next = due;
	}
	if (atomic_load(&pp_startup.rename_due) && !g_idle.screen_off && pp_ui_at_home() && now + RENAME_POLL_MS < next) next = now + RENAME_POLL_MS;
	if (pp_gc_asks() && !pp_ui_card_asking() && !g_idle.screen_off && !g_idle.saver && pp_ui_can_ask() && now + ASK_POLL_MS < next)
		next = now + ASK_POLL_MS;
	if (next == UINT64_MAX) return -1;
	return next <= now ? 0 : next - now > 60000 ? 60000 : (int)(next - now);
}


int main(void)
{
	uint64_t t_start = pp_now_ms();
	char why[300] = "", word[16];

	/* The chip (chip.h): one read of the device tree's compatible, in memory, before anything that differs by chip.
	 * Then its built-in mounting and device facts (the file is read after the first frame). */
	int chip_known = pp_chip_find();
	pp_facts_default(&pp_cap);
	g_rot180 = pp_chip->rot180;
#ifdef PP_HOST
	/* The fake display's size without pp_screen (PP_FAKE_SIZE): the chip's stand-in (chip.h). */
	pp_panel.w = pp_chip->panel_w;
	pp_panel.h = pp_chip->panel_h;
#else
	/* On a device no size is assumed: the image's kernel command line gives it (pp_screen=WxH, required device data in
	 * PaperPlane); without it the menu does not start (below). */
	pp_panel.w = pp_panel.h = 0;
#endif

#ifdef PP_HOST
	if (getenv("PP_LAYOUT_CHECK")) return pp_ui_layout_check() < 0; /* host tests (tests/layout_tour.py) */
	if (getenv("PP_PICKER_SIZE")) return pp_ui_picker_size_query(getenv("PP_PICKER_SIZE")); /* scripts/build_previews.py */
#endif
	/* In memory, no card access. */
	if (pp_cmdline_word("pp_rotate", word, sizeof word) && !strcmp(word, "0")) g_rot180 = 0;
	if (!pp_cmdline_word("pp_display", g_display_word, sizeof g_display_word)) g_display_word[0] = 0;
	if (pp_cmdline_word("pp_handover", word, sizeof word) && !strcmp(word, "0")) g_no_handover = 1;
	/* The panel's size (pp.h pp_panel): pp_screen=WxH. With no word, or one pp_panel_parse refuses, a device does not
	 * start (PaperPlane shows its text menu) and the host takes the stand-in. Logged after the first frame. */
	char screen_word[24];
	int screen_given = pp_cmdline_word("pp_screen", screen_word, sizeof screen_word);
	int screen_used = screen_given && pp_panel_parse(screen_word, &pp_panel.w, &pp_panel.h) == 0;
#ifndef PP_HOST
	if (!screen_used) {
		if (screen_given) snprintf(why, sizeof why, "pp_screen=%s is not a panel size", screen_word);
		else snprintf(why, sizeof why, "no pp_screen word on the kernel command line");
		pp_log_event("screen_word", "pp_screen=%s used=0", screen_given ? screen_word : "none");
		pp_cannot_start(why);
		return EXIT_CANNOT_START;
	}
#endif
	{
		/* Restarted after the hand-over: fb0 may not be on screen any more. tmpfs, no card. */
		char path[256];
		snprintf(path, sizeof path, "%s/paperplane-kms", pp_env("PAPERPLANE_RUN", "/run/paperplane"));
		if (access(path, F_OK) == 0) snprintf(g_display_word, sizeof g_display_word, "kms");
	}

	/* The display first: it gives the screen's size (pp.h pp_screen), which the first frame is drawn at. */
	g_display = pp_display_open(g_rot180, g_display_word, why, sizeof why);
	if (g_display && !(g_prev = malloc((size_t)pp_screen.w * (size_t)pp_screen.h * sizeof *g_prev))) {
		pp_display_close(g_display);
		g_display = NULL;
		snprintf(why, sizeof why, "out of memory");
	}
	if (!g_display) {
		if (screen_given)
			pp_log_event("screen_word", "pp_screen=%s used=%d panel=%dx%d", screen_word, screen_used, pp_panel.w, pp_panel.h);
		pp_log_event("display_failed", "%s", why);
		pp_cannot_start(why);
		return EXIT_CANNOT_START;
	}
	pp_ui_first_frame();
	present();
	uint64_t t_first = pp_now_ms();

	pp_mark("menu_first_draw");
	pp_log_event("frontend_start", "at_ms=%llu", (unsigned long long)t_start);
	pp_log_event("first_frame", "ms_since_start=%llu display=%s rot180=%d",
	             (unsigned long long)(t_first - t_start), pp_display_name(g_display), g_rot180);
	pp_display_snapshot(g_display, "first");
	if (pp_display_scanout(g_display)->turn)
		pp_log_event("panel_turn", "angle=%d screen=%dx%d from=%s", pp_display_scanout(g_display)->turn, pp_screen.w, pp_screen.h,
		             pp_display_turn_from());
	if (screen_given)
		pp_log_event("screen_word", "pp_screen=%s used=%d panel=%dx%d", screen_word, screen_used, pp_panel.w, pp_panel.h);
	/* A size no device has run (the V4's 720x540 and the RG SP's 720x480 have). */
	if (pp_screen.w != 720 || (pp_screen.h != 540 && pp_screen.h != 480))
		pp_log_event("screen_untested", "size=%dx%d", pp_screen.w, pp_screen.h);

	/* Everything below is after the first frame. */
	pp_settings_defaults(&g_set);
	pp_ui_bind_settings(&g_set);
	g_dev = pp_cmdline_word("pp_dev", word, sizeof word) && !strcmp(word, "1");
	pp_startup.dev = g_dev;
	if (pp_chip->hwtest) {
		pp_hwtest_init(t_first); /* pp_hwtest=1 and pp_testlog=1 (kernel_h700_mainline.h, testlog.h): before any thread starts */
	} else {
		pp_testlog_init(); /* pp_testlog=1, a test boot (testlog.h): after the first frame, before any thread starts */
	}
	/* A start after an update (pp_bc=, read just now with the test words): its notice, once PaperPlane's result is in. */
	if (pp_boot_control[0]) pp_usc_notice_start(pp_now_ms());
	if (pp_chip->sleep_tests) {
		g_sleeploop_n = pp_sleeploop_word();
		if (g_sleeploop_n) g_sleeploop_gap = pp_sleeploop_gap_word(); /* read only with the loop's word */
	}
	if (pp_testlog || !chip_known) /* a test boot's line, or an unknown chip's (the RK3326's values kept) */
		pp_log_event("chip", "name=%s known=%d compatible='%s'", pp_chip->name, chip_known, pp_chip_seen());
	pp_facts_read(); /* the device's facts (device_facts.h): after the first frame, before any thread starts */
	pp_themes_look(); /* the built-in themes' folders there or not (settings.h): the Theme setting's values */
	if (pp_cap.text_step != PP_STEP_1) text_size(0); /* the device's base step, until the settings say */
	{
		char ver[96];
		const char *build = pp_env("PAPERPLANE_BUILD_ID", "");
		snprintf(ver, sizeof ver, "%s%s%s%s", PP_VERSION_TEXT, *build ? ", image " : "", build, g_dev ? ", pp_dev" : "");
		pp_ui_set_version_info(ver);
		pp_log_event("menu_version", "version=%s dev=%d", PP_VERSION_TEXT, g_dev);
	}

	if (make_pipe(g_wake) < 0 || make_pipe(g_sig) < 0) {
		pp_log("pipe: %s", strerror(errno));
		return 1;
	}
	struct sigaction sa;
	memset(&sa, 0, sizeof sa);
	sa.sa_handler = on_signal;
	sa.sa_flags = SA_RESTART;
	sigaction(SIGCHLD, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);

	/* For the patch in RetroArch: a save of the root's settings goes to GAMES. Before any thread
	 * starts; RetroArch inherits it. In memory only. */
	{
		char saved[600];
		pp_ra_saved_cfg_path(saved, sizeof saved);
		setenv("PP_RA_CONFIG_FROM", ra_cfg_path(), 1);
		setenv("PP_RA_CONFIG_SAVE", saved, 1);
		/* The trim after a save keeps only what differs from this file (the patch's
		 * pp_trim_saved_config). */
		setenv("PP_RA_CONFIG_DEFAULTS", pp_env("PP_RETROARCH_DEFAULTS", "/frontend/paperplane/retroarch-defaults.cfg"), 1);
	}
	/* Before the input devices: opening them takes 22-47 ms, and the worker has the card during
	 * that wait. */
	pp_worker_start(g_wake[1]);
	gc_open();

	int ndev = pp_input_open();
	pp_log_event("input_ready", "devices=%d ms_since_start=%llu", ndev, (unsigned long long)(pp_now_ms() - t_start));
	log_base_markers();

	pp_status_start(g_wake[1]);
	pp_log_event("threads_started", "ms_since_start=%llu", (unsigned long long)(pp_now_ms() - t_start));

	uint64_t now = pp_now_ms();
	pp_idle_init(&g_idle, idle_now(), g_set.screen_off_s, g_set.sleep_after_s, g_set.screensaver_s);

	/* fbcon off the screen: it would repaint fb0 over the menu after a resume. */
	pp_log_event("console", "mode=graphics rc=%d", pp_console_graphics(1));
#ifndef PP_HOST
	{
		struct sigaction crash;
		memset(&crash, 0, sizeof crash);
		crash.sa_handler = on_crash;
		crash.sa_flags = SA_RESETHAND;
		int sigs[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT };
		for (size_t i = 0; i < sizeof sigs / sizeof sigs[0]; i++) sigaction(sigs[i], &crash, NULL);
	}
#endif

	struct pollfd pfd[PP_MAX_INPUT_FDS + 7];
	int fds[PP_MAX_INPUT_FDS];
	struct pp_key_event ev[32];
	int systems_seen = 0;

	for (;;) {
		int nfds = pp_input_fds(fds, PP_MAX_INPUT_FDS, 0);
		int n = 0;
		pfd[n].fd = g_wake[0]; pfd[n++].events = POLLIN;
		pfd[n].fd = g_sig[0]; pfd[n++].events = POLLIN;
		for (int i = 0; i < nfds; i++) { pfd[n].fd = fds[i]; pfd[n++].events = POLLIN; }
		int n_keys = n, media_fd = pp_media_fd(); /* the helper's lines, last */
		int hdmi_i = -1; /* the HDMI uevents, between the keys and the helper */
		if (g_hdmi_fd >= 0) { hdmi_i = n; pfd[n].fd = g_hdmi_fd; pfd[n++].events = POLLIN; }
		int card_i = -1;
		if (g_gc.fd >= 0) { card_i = n; pfd[n].fd = g_gc.fd; pfd[n++].events = POLLIN; }
		int bt_i = -1, bt_fd = pp_bt_summary_fd(); /* ppbt's summary, once Bluetooth is used (bt.h) */
		if (bt_fd >= 0) { bt_i = n; pfd[n].fd = bt_fd; pfd[n++].events = POLLIN; }
		const int gi_fd = pp_gi_fd(); /* a game's rating and synopsis read (gameinfo.h): its own wake-up */
		if (gi_fd >= 0) { pfd[n].fd = gi_fd; pfd[n++].events = POLLIN; }
		if (media_fd >= 0) { pfd[n].fd = media_fd; pfd[n++].events = POLLIN; }

		now = pp_now_ms();
		int timeout = next_timeout(now);
#ifdef PP_HOST
		if (pp_fake_active() && (timeout > 5 || timeout < 0)) timeout = 5;
#endif
		if (poll(pfd, (nfds_t)n, timeout) < 0 && errno != EINTR) {
			pp_log("poll: %s", strerror(errno));
			return 1;
		}
		if (pfd[0].revents & POLLIN) drain(g_wake[0]);
		g_vsync_pass = 0;
		if (g_vs.copies && mono_us() - g_vs.first >= 1000000) vsync_log(); /* the copies' line, once a second at most */
		if (pfd[1].revents & POLLIN) drain(g_sig[0]);
		if (g_got_term) finish(NULL);

		int dirty = pp_ui_is_loading();
		if (!g_settings_loaded && atomic_load(&pp_startup.settings_ready)) {
			g_settings_loaded = 1;
			g_set = pp_startup.settings;
			if (g_snd_out == SND_BT) bt_volume_write(); /* Bluetooth became the output first: its saved level now */
			pp_fonts_select(pp_ui_body_font()); /* its file mapped by the worker (cellfont.h) */
			if (pp_startup.resume) resume_launch(); /* the menu's start below runs after the game */
			text_size(g_set.text_size);
			pp_ui_settings_loaded();
			pp_idle_configure(&g_idle, g_set.screen_off_s, g_set.sleep_after_s, g_set.screensaver_s);
			pp_media_configure(g_set.game_video, g_set.game_video_audio, g_set.video_delay_ms);
			pp_uisound_configure(g_set.button_sounds, volume_now());
			update_clock();
			quick_next_run(); /* a game chosen in the resumed one */
			dirty = 1;
		}
		if (!systems_seen && atomic_load(&pp_startup.systems_ready)) {
			systems_seen = 1;
			dirty = 1;
			g_flush_due = pp_now_ms() + FIRST_FLUSH_DELAY_MS;
#ifdef PP_HOST
			pp_log_event("first_flush", "at=%llu due=%llu", (unsigned long long)(g_flush_due - FIRST_FLUSH_DELAY_MS),
			             (unsigned long long)g_flush_due); /* host tests: the time the first flush counts from */
#endif
			pp_bt_boot(); /* Bluetooth left on at the last power-off: on again, in the background (bt.h) */
			/* PPSSPP's controls with RetroArch's hotkeys (hotkeys.h), in the background: a file from before (an earlier
			 * image's, or one a power cut left behind) never brings stale hotkeys back into RetroArch's. */
			if (pp_psp_sa_available()) pp_worker_hotkeys(0, pp_psp_sa_right_stick());
		}
		if (pfd[0].revents & POLLIN) { /* a folder, a battery or Wi-Fi reading, or the settings */
			dirty = 1;
			if (pp_status_clock_set()) update_clock(); /* set by PaperPlane's time sync */
			take_battery();
			if (pp_wifi_available()) take_wifi();
			update_display_info();
		}

		uint64_t t_key = 0;
		for (int i = 2; i < n_keys; i++) {
			/* With controllers that come and go (input.h) a removed node too: pp_input_read closes it. */
			if (!(pfd[i].revents & (pp_input_watching() ? (POLLIN | POLLHUP | POLLERR) : POLLIN))) continue;
			int got = pp_input_read(pfd[i].fd, ev, 32);
			if (got && !t_key) t_key = pp_now_ms();
			for (int k = 0; k < got; k++) { handle_key(&ev[k]); dirty = 1; }
		}
		if (g_hdmi_started > 0) {
			if (hdmi_i >= 0 && (pfd[hdmi_i].revents & POLLIN)) hdmi_event();
			hdmi_probe_done(); /* the probe's end comes through the wake pipe */
			hdmi_sound_done(); /* and the TV's sound card's */
		}
		if (card_i >= 0 && (pfd[card_i].revents & POLLIN) && pp_gc_watch_read(g_gc.fd)) g_gc.look = 1;
		if ((gc_tick() | gc_ask()) && !g_idle.screen_off) dirty = 1;
		if (g_settings_loaded && pp_cap.lid) lid_tick(); /* its events came with the keys (PP_CAP_LID) */
		sounds_front();
#ifdef PP_HOST
		{
			struct pp_key_event fe;
			int snap = 0;
			char snap_name[64];
			while (pp_fake_next(&fe, &snap, snap_name, sizeof snap_name)) {
				if (snap) { redraw(); pp_display_snapshot(g_display, snap_name); snap = 0; continue; }
				if (!t_key) t_key = pp_now_ms(); /* scripted keys count in key_to_screen too */
				handle_key(&fe);
				media_sync(pp_now_ms()); /* as after a real key, before anything is drawn */
				dirty = 1;
			}
			if (pp_fake_quit()) finish(NULL);
		}
#endif
		now = pp_now_ms();
#ifdef PP_HOST
		now = pp_fake_timers_now(now, 0);
		const uint64_t timers_at = now;
#endif
		if (g_repeat_btn && pp_itest_active()) g_repeat_btn = BTN_NONE_; /* held when Input test opened: it repeats nothing */
		if (g_repeat_btn && now >= g_repeat_next && !pp_input_is_held(g_repeat_btn)) { /* its release was not seen */
			g_repeat_btn = BTN_NONE_;
			hold_end();
		}
		if (g_repeat_btn && now >= g_repeat_next) {
			if (pp_testlog) {
				if (g_hold.btn != g_repeat_btn) {
					hold_end();
					g_hold.btn = g_repeat_btn;
					g_hold.since = g_repeat_since;
				}
				g_hold.moves++;
				g_hold.due = 1;
			}
			handle_press(g_repeat_btn, 1);
			now = pp_now_ms();
			if (vol_key(g_repeat_btn)) g_repeat_next = now + VOL_REPEAT_MS;
			else g_repeat_next = now + (now - g_repeat_since > REPEAT_FAST_AFTER_MS ? REPEAT_FAST_MS : REPEAT_MS);
#ifdef PP_HOST
			/* For host tests: the spacing as set; a busy host only delays the steps, never changes it. */
			pp_log("host repeat after_ms=%llu next_ms=%llu", (unsigned long long)(now - g_repeat_since),
			       (unsigned long long)(g_repeat_next - now));
			now = pp_fake_timers_now(now, 0);
#endif
			dirty = 1;
		}
		if (g_power_down_at && now >= g_power_down_at + POWER_HOLD_MENU_MS) {
			g_power_down_at = 0; /* held: the power action, as with sleep off */
			handle_press(B_POWER, 0);
			dirty = 1;
		}
		if (g_settings_due && now >= g_settings_due) {
			pp_worker_save_settings(&g_set);
			g_settings_due = 0;
		}
		if (pp_log_nearly_full()) pp_worker_flush_log();
		if (g_osd_until && now >= g_osd_until) {
			pp_ui_osd_expired();
			g_osd_until = 0;
			dirty = 1;
		}
		if (now >= g_clock_due) {
			update_clock();
			dirty = 1;
		}
		if (g_flush_due && now >= g_flush_due) {
			pp_worker_flush_log();
			pp_livelog_start(); /* after the first flush: GAMES is mounted and the log has its number */
			g_flush_due = pp_livelog ? now + LIVELOG_FLUSH_MS : 0;
		}
		/* A Files copy or delete counts as use: no screen-off, sleep or power-off timer runs
		 * while it does; they count from its end. */
		if (pp_fsc_poll(pp_now_ms()) && !g_idle.screen_off) dirty = 1;
		/* File transfer open: the same, for as long as it is. */
		if (pp_xsc_poll(pp_now_ms()) && !g_idle.screen_off) dirty = 1;
		/* Update: ppupdate's output; an install, an online check or a download holds the timers as Files does; an install
		 * ends in a restart. */
		{
			int upd = pp_usc_poll(pp_now_ms());
			if ((upd & USC_REDRAW) && !g_idle.screen_off) dirty = 1;
			if (upd & USC_RESTART) update_restart();
		}
		/* The notice in the language in force: once the settings (and their catalogue) are in, or the card failed. */
		if ((g_settings_loaded || atomic_load(&pp_startup.card) == CARD_MOUNT_FAILED) && pp_usc_notice_poll(pp_now_ms()) &&
		    !g_idle.screen_off)
			dirty = 1;
		if (g_unplugged) { /* a tap or a close the charger kept to the screen off: its sleep now */
			g_unplugged = 0;
			if (g_sleep_at_unplug && g_idle.screen_off) {
				g_sleep_at_unplug = 0;
				sleep_or_screen_off("unplug");
				dirty = 1;
			}
		}
		if (pp_fsc_busy() || pp_xsc_active() || pp_usc_holds_idle()) pp_idle_touch(&g_idle, idle_now());
		else if (g_sleep_after_files) {
			g_sleep_after_files = 0;
			if (g_idle.screen_off) enter_sleep("button_after_files");
			dirty = 1;
		} else if (g_settings_loaded) idle_tick();
		/* A chosen community theme's source compared with its build once the menu has been idle a while (themes_dir.h). */
		if (g_settings_loaded && pp_ui_themes_idle_wanted() && idle_now() - g_idle.last_input_ms >= PP_TDIR_IDLE_MS)
			pp_ui_themes_idle();
		if (pp_ui_themes_poll()) dirty = 1;
		if (!g_idle.screen_off && pp_wsc_poll(pp_now_ms())) dirty = 1;
		if (!g_idle.screen_off && pp_bsc_poll(pp_now_ms())) dirty = 1;
		if (!g_idle.screen_off && pp_nsc_poll(pp_now_ms())) dirty = 1;
		if (!g_idle.screen_off && pp_ssc_poll(pp_now_ms())) dirty = 1;
		if (pp_ssc_background(pp_now_ms(), g_idle.screen_off) && !g_idle.screen_off) dirty = 1; /* a scraper run (scraper.h) */
		if (pp_csc_poll(pp_now_ms()) && !g_idle.screen_off) dirty = 1;
		if (g_settings_loaded && atomic_load(&pp_startup.systems_ready) && pp_wifi_available()) {
			struct pp_wifi_summary w;
			pp_wifi_status_get(&w);
			pp_chv_background(pp_now_ms(), w.connected); /* unlocks waiting (cheevos.h) */
		}
		if (!g_idle.screen_off && pp_ui_net_rows_shown() && pp_nsc_row_poll(pp_now_ms(), 0)) dirty = 1; /* their Settings rows */
		pp_netapps_reap();
		if (!g_idle.screen_off && pp_ui_bt_row_shown() && pp_bt_row_poll(pp_now_ms(), 0)) dirty = 1; /* the Settings row */
		else if (bt_icon_watch(pp_now_ms()) && pp_bt_row_poll(pp_now_ms(), 0)) dirty = 1; /* the status bar's icon */
		if ((bt_i >= 0 && (pfd[bt_i].revents & POLLIN)) || PP_BT_SUMMARY_STAT) {
			int bt_redraw = 0;
			pp_bt_summary_read(pp_now_ms(), &bt_redraw);
			if (bt_redraw && !g_idle.screen_off) dirty = 1;
		}
		{ /* the sound's output after any read of the row's copy (above, or Settings'): nothing when it is where it was */
			static unsigned bt_reads;
			if (pp_bt_row_reads() != bt_reads) {
				bt_reads = pp_bt_row_reads();
				if (sound_route("bluetooth") && !g_idle.screen_off) dirty = 1;
				if (bt_audio_read()) dirty = 1;
			}
			struct pp_bt_audio_toast t[PP_BT_AUDIO_MAX]; /* a held disconnect run out */
			if (g_bt_audio.n && bt_audio_show(t, pp_bt_audio_due(&g_bt_audio, pp_now_ms(), t, PP_BT_AUDIO_MAX))) dirty = 1;
		}
		pp_bt_reap();
		if (g_toast_until && pp_now_ms() >= g_toast_until) {
			g_toast_until = 0;
			pp_ui_toast_expired(g_toast);
			dirty = 1;
		}
		{
			int it = pp_itest_poll(pp_now_ms()); /* Input test (input_test.h): 0 while closed */
			if ((it & ITEST_REDRAW) && !g_idle.screen_off) dirty = 1;
			if ((it & ITEST_USED) && !g_idle.screen_off) pp_idle_touch(&g_idle, idle_now()); /* a stick moved */
		}
		pp_wifi_reap();
		/* Media last: the selection is final for this pass. A frame never waits for a key. */
		int media = 0;
		if (media_fd >= 0 && (pfd[n - 1].revents & (POLLIN | POLLHUP | POLLERR))) media = pp_media_read();
		{ /* the screensaver's clip has ended: the next, or none left (it ends as if it had not started) */
			int played;
			if (g_idle.saver && pp_media_ended(&played) && pp_saver_next(played) < 0) {
				pp_idle_saver_end(&g_idle);
				pp_log_event("screensaver_end", "why=no_clip");
				dirty = 1;
			}
		}
		now = pp_now_ms();
		media_sync(now);
		pp_media_tick(now);
		if (media & PP_MEDIA_REDRAW) dirty = 1;
		/* The selected game's rating and synopsis (gameinfo.h): a table read draws the screen again, a synopsis only its
		 * box (below); with the screen off, the next screen is drawn whole anyway. */
		const int info = pp_gi_take() & (g_idle.screen_off ? 0 : ~0);
		if (info & PP_GI_TABLE) dirty = 1;
		if (pp_covers_tick() && !g_idle.screen_off) dirty = 1; /* a cover in, or a job to the helper */
		if (!g_idle.screen_off && !g_idle.saver && pp_ui_animating() && mono_us() + 500 >= g_next_frame_us) dirty = 1; /* a frame is due */
		if (!g_idle.screen_off && oz_timeout(pp_now_ms()) == 0) dirty = 1; /* a Shelf's opening zoom held to its end */
		if (dirty) redraw();
		else {
			if (media & PP_MEDIA_FRAME) present_art();
			if (!g_idle.screen_off && !g_idle.saver) {
				present_marquee(pp_now_ms());
				if (info & PP_GI_TEXT) present_synopsis(pp_now_ms(), 1);
				present_synopsis(pp_now_ms(), 0);
			}
		}
		/* The HDMI watch, once the first systems screen is up (hdmi_start): never before, so the start is as before. */
		if (pp_hdmi_on() && !g_hdmi_started && systems_seen && g_settings_loaded) hdmi_start(); /* a device with a TV output (hdmi.h) */
		else if (g_hdmi_first_due && g_hdmi_started > 0 && systems_seen && g_settings_loaded) hdmi_probe(1); /* a resume boot's watch */
		if (pp_chip->kms_early) {
			/* fb0 is not the screen on this kernel (kernel_rk3326_mainline.h PP_KMS_EARLY): the menu's KMS buffer once the first
			 * systems screen is up, as before a game; the blank's own fd opened again after it, as after a game. */
			if (!g_kms_early && systems_seen && g_settings_loaded) {
				g_kms_early = 1;
				hand_over_to_kms();
				if (pp_display_is_kms(g_display)) vsync_stop();
			}
		}
		if (t_key && !g_lat_skip) {
			uint64_t dt = pp_now_ms() - t_key;
			if (dt > g_lat_max) g_lat_max = dt;
			g_lat_count++;
		} else if (t_key) {
			g_lat_excluded++;
		}
		g_lat_skip = 0;
#ifdef PP_HOST
		pp_fake_timers_ran(timers_at);
#endif
	}
}
