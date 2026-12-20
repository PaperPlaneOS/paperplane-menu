/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: box art and preview clips, through the helper pp-media.
 * The protocol is in media_proto.h. */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include "device_facts.h"
#include "diag_logs.h"
#include "layout.h"
#include "media.h"
#include "media_proto.h"
#include "platform.h"
#include "ui.h"
#include "uisound.h"
#include "worker.h"
#include "testlog.h" /* pp_testlog: the helper's test-boot lines (helper_ensure) */

extern char **environ;

#define ART_CACHE 12   /* at most 12 x 300 x 416 x 4 bytes, 6 MB */
#define CRASH_LIMIT 3  /* the helper died this often by itself: no media this session */
#define STATS_EVERY 25
#define STDERR_LINES 50 /* lines that are not the protocol (the helper's stderr) logged per run */

enum art_state { ART_FREE, ART_PENDING, ART_READY, ART_NONE };

struct art {
	int state;
	int id;
	char path[PP_MEDIA_PATH];
	struct pp_image img;
	uint64_t used;
};

static struct art g_art[ART_CACHE];
static int g_next_id = 1;

static pid_t g_pid = -1;
static int g_to = -1, g_from = -1;  /* the helper's stdin and stdout, the menu's ends */
static uint8_t *g_shm;
static int g_crashes, g_disabled, g_ready;
static uint64_t g_started_at;
static char g_rbuf[MEDIA_LINE_MAX * 4];
static size_t g_rlen;
static int g_stderr_lines;

static int g_video_on = 1, g_audio_on;
static struct pp_media_want g_cur;
static int g_have_cur;

enum vstate { V_IDLE, V_ARMED, V_ASKED, V_PLAYING, V_FAILED };
static int g_vstate, g_gen;
static uint64_t g_dwell_at;
static pp_px g_frame_px[MEDIA_FRAME_MAX_W * MEDIA_FRAME_MAX_H];
static struct pp_image g_frame = { 0, 0, 0, g_frame_px };
static char g_bad_video[PP_MEDIA_PATH]; /* the helper died on it: not tried again this session */
/* The clip asked for (gen g_gen): its frames on screen, the first's and the last's time, the helper's count of frames
 * it left out and the file's frame rate (the 'i' line), for the screensaver's line with Diagnostic logs on
 * (clip_stats). */
static struct { unsigned frames, dropped, fps_x100; uint64_t first_ms, last_ms; int w, h; } g_clip;
static int g_played; /* the clip asked for has shown a frame (pp_media_ended) */

static struct { unsigned shown, none, total_ms, max_ms; int first_done; } g_stats;
/* The cover job out (pp_media_cover_ask), its id; -1 none. */
static int g_cover_id = -1;
static void (*g_cover_done)(int id, int result, unsigned ms, unsigned long bytes);
static char g_pcm[24]; /* pp_media_pcm: "card,device" for the helper, "" its default (the codec) */

static void log_stats(const char *when)
{
	if (!g_stats.shown && !g_stats.none) return;
	pp_log_event("art_stats", "decoded=%u none=%u avg_ms=%u max_ms=%u at=%s", g_stats.shown, g_stats.none,
	             g_stats.shown ? g_stats.total_ms / g_stats.shown : 0, g_stats.max_ms, when);
	memset(&g_stats, 0, sizeof g_stats);
	g_stats.first_done = 1;
}

/* Diagnostic logs on (diag_logs.h): how a screensaver clip played, once it has stopped. */
static void clip_stats(const char *why)
{
	if (g_cur.saver && pp_diag_on()) {
		uint64_t span = g_clip.last_ms - g_clip.first_ms;
		pp_log_event("screensaver_clip", "shown=%u dropped=%u fps=%.1f clip_fps=%.1f size=%dx%d why=%s", g_clip.frames,
		             g_clip.dropped, g_clip.frames > 1 && span ? (g_clip.frames - 1) * 1000.0 / (double)span : 0.0,
		             g_clip.fps_x100 / 100.0, g_clip.w, g_clip.h, why);
	}
	memset(&g_clip, 0, sizeof g_clip);
}

/* The clip's loudness: the screensaver's own, else "Game video audio"'s. */
static int clip_volume(void) { return g_cur.saver ? g_cur.volume : g_audio_on ? 100 : 0; }

static void forget_pending(void)
{
	for (int i = 0; i < ART_CACHE; i++)
		if (g_art[i].state == ART_PENDING) g_art[i].state = ART_FREE;
}

static void close_fds(void)
{
	if (g_to >= 0) close(g_to);
	if (g_from >= 0) close(g_from);
	g_to = g_from = -1;
	g_rlen = 0;
}

/* 1 from the moment a clip with sound is due until it stops: the button sounds keep off the PCM (uisound.h), whose
 * one stream the helper's clip takes. */
static int g_snd_hold;
static void sound_hold(int on)
{
	if (on == g_snd_hold) return;
	g_snd_hold = on;
	pp_uisound_clip(on);
}

/* After the helper has gone, whatever the reason. */
static void lost(int status, int asked)
{
	int crashed = !asked && !(WIFEXITED(status) && WEXITSTATUS(status) == 0);
	pp_log_event(asked ? "media_helper_stop" : "media_helper_exit", "status=%s%d ran_ms=%llu",
	             WIFSIGNALED(status) ? "signal_" : "", WIFSIGNALED(status) ? WTERMSIG(status) : WEXITSTATUS(status),
	             (unsigned long long)(pp_now_ms() - g_started_at));
	g_pid = -1;
	g_ready = 0;
	forget_pending();
	if (g_cover_id >= 0) { /* its job never answered: asked again later */
		int id = g_cover_id;
		g_cover_id = -1;
		if (g_cover_done) g_cover_done(id, PP_COVER_JOB_LOST, 0, 0);
	}
	if (g_vstate == V_ASKED || g_vstate == V_PLAYING) {
		if (crashed) snprintf(g_bad_video, sizeof g_bad_video, "%s", g_cur.video);
		g_vstate = crashed ? V_FAILED : V_IDLE;
		clip_stats(crashed ? "helper" : "stop");
	}
	sound_hold(0); /* its PCM closed with it */
	if (crashed && ++g_crashes >= CRASH_LIMIT) {
		g_disabled = 1;
		pp_log_event("media_disabled", "crashes=%d", g_crashes);
	}
}

void pp_media_shutdown(const char *why)
{
	log_stats(why);
	if (g_pid > 0) {
		uint64_t t0 = pp_now_ms();
		int status = 0;
		kill(g_pid, SIGKILL); /* nothing in it to save; the kernel closes its PCM */
#ifdef PP_HOST
		/* Host tests only (the H700): a helper that takes this long to be gone, as one killed inside the
		 * speaker's power-up is on the RG SP. */
		if (pp_on_h700() && getenv("PP_FAKE_HELPER_STOP_MS")) /* a loop: the helper's SIGCHLD cuts a sleep short */
			for (uint64_t until = t0 + (uint64_t)atoi(getenv("PP_FAKE_HELPER_STOP_MS")); pp_now_ms() < until;) usleep(1000);
#endif
		close_fds();
		while (waitpid(g_pid, &status, 0) < 0 && errno == EINTR) { }
		pp_log_event("media_helper_stopped", "why=%s wait_ms=%llu", why, (unsigned long long)(pp_now_ms() - t0));
		lost(status, 1);
	}
	g_vstate = V_IDLE;
	sound_hold(0);
	g_have_cur = 0; /* the next want starts afresh */
	memset(&g_cur, 0, sizeof g_cur);
}

void pp_media_pcm(const char *spec)
{
	const char *want = spec ? spec : "";
	if (!strcmp(want, g_pcm)) return;
	snprintf(g_pcm, sizeof g_pcm, "%s", want);
	pp_log_event("media_pcm", "pcm=%s", g_pcm[0] ? g_pcm : "default");
	if (g_pid > 0) pp_media_shutdown("output"); /* the next want starts it on the new card */
}

static int open_shm(void)
{
	char path[300];
	snprintf(path, sizeof path, "%s/pp-media.shm", pp_env("PAPERPLANE_RUN", "/run/paperplane"));
	int fd = open(path, O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
	if (fd < 0) { pp_log("media: %s: %s", path, strerror(errno)); return -1; }
	if (ftruncate(fd, MEDIA_SHM_BYTES) < 0) { pp_log("media: ftruncate: %s", strerror(errno)); close(fd); return -1; }
	void *m = mmap(NULL, MEDIA_SHM_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	close(fd);
	if (m == MAP_FAILED) { pp_log("media: mmap: %s", strerror(errno)); return -1; }
	g_shm = m;
	return 0;
}

/* 0 when the helper runs (or has just been started), -1 if it cannot run now. */
static int helper_ensure(void)
{
	if (g_pid > 0) return 0;
	if (g_disabled || !atomic_load(&pp_startup.media_helper_ready)) return -1;
	if (!g_shm && open_shm() < 0) { g_disabled = 1; return -1; }
	int to[2], from[2];
	if (pipe(to) < 0) return -1;
	if (pipe(from) < 0) { close(to[0]); close(to[1]); return -1; }
	for (int i = 0; i < 2; i++) { fcntl(to[i], F_SETFD, FD_CLOEXEC); fcntl(from[i], F_SETFD, FD_CLOEXEC); }
	char shm_path[300];
	snprintf(shm_path, sizeof shm_path, "%s/pp-media.shm", pp_env("PAPERPLANE_RUN", "/run/paperplane"));
	char *argv[] = { pp_startup.media_helper, (char *)"--serve", shm_path, NULL };
	posix_spawn_file_actions_t fa;
	posix_spawn_file_actions_init(&fa);
	posix_spawn_file_actions_adddup2(&fa, to[0], 0);
	posix_spawn_file_actions_adddup2(&fa, from[1], 1);
	/* Its stderr into the same pipe: whatever is not the protocol is logged as media_stderr. */
	posix_spawn_file_actions_adddup2(&fa, from[1], 2);
	uint64_t t0 = pp_now_ms();
	pid_t pid;
	/* The helper's test-boot lines with pp_testlog=1 only (src/helper/pp_media.c), every
	 * platform: told in its own environment, so that nothing else
	 * (a game) gets the variable. */
	char **env = environ;
	static char *env_testlog[256];
	/* The TV's sound card (pp_media_pcm): PP_MEDIA_PCM in its environment instead of the menu's. */
	static char pcm_var[40];
	if (pp_testlog || g_pcm[0]) {
		size_t n = 0;
		snprintf(pcm_var, sizeof pcm_var, "PP_MEDIA_PCM=%s", g_pcm);
		for (char **e = environ; *e && n < sizeof env_testlog / sizeof env_testlog[0] - 3; e++)
			if (strncmp(*e, "PP_MEDIA_TESTLOG=", 17) && (!g_pcm[0] || strncmp(*e, "PP_MEDIA_PCM=", 13)))
				env_testlog[n++] = *e;
		if (pp_testlog) env_testlog[n++] = (char *)"PP_MEDIA_TESTLOG=1";
		if (g_pcm[0]) env_testlog[n++] = pcm_var;
		env_testlog[n] = NULL;
		env = env_testlog;
	}
	int rc = posix_spawn(&pid, pp_startup.media_helper, &fa, NULL, argv, env);
	posix_spawn_file_actions_destroy(&fa);
	close(to[0]);
	close(from[1]);
	if (rc != 0) {
		close(to[1]);
		close(from[0]);
		pp_log_event("media_helper_missing", "path=%s error=%s", pp_startup.media_helper, strerror(rc));
		g_disabled = 1;
		return -1;
	}
	g_pid = pid;
	g_to = to[1];
	g_from = from[0];
	fcntl(g_to, F_SETFL, O_NONBLOCK);
	fcntl(g_from, F_SETFL, O_NONBLOCK);
	g_started_at = pp_now_ms();
	g_stderr_lines = 0;
	pp_log_event("media_helper_start", "pid=%d spawn_ms=%llu path=%s", (int)pid, (unsigned long long)(g_started_at - t0),
	             pp_startup.media_helper);
	return 0;
}

/* One line to the helper. A helper that has stopped reading is killed: it is started again
 * the next time something is wanted. */
static int say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static int say(const char *fmt, ...)
{
	char line[MEDIA_LINE_MAX];
	if (g_pid <= 0) return -1;
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(line, sizeof line - 1, fmt, ap);
	va_end(ap);
	if (n < 0 || n >= (int)sizeof line - 1) return -1;
	line[n++] = '\n';
	ssize_t w = write(g_to, line, (size_t)n);
	if (w == n) return 0;
	pp_log("media: helper not reading (%s): stopping it", w < 0 ? strerror(errno) : "short write");
	pp_media_shutdown("stuck");
	return -1;
}

static int path_ok(const char *p)
{
	return *p && !strchr(p, '\n') && !strchr(p, '\t');
}

static struct art *find_art(const char *path)
{
	for (int i = 0; i < ART_CACHE; i++)
		if (g_art[i].state != ART_FREE && !strcmp(g_art[i].path, path)) return &g_art[i];
	return NULL;
}

static struct art *find_id(int id)
{
	for (int i = 0; i < ART_CACHE; i++)
		if (g_art[i].state == ART_PENDING && g_art[i].id == id) return &g_art[i];
	return NULL;
}

/* A free entry, else the least recently used one that is not pending and not on screen. */
static struct art *take_entry(void)
{
	struct art *best = NULL;
	for (int i = 0; i < ART_CACHE; i++) {
		struct art *a = &g_art[i];
		if (a->state == ART_FREE) return a;
		if (a->state == ART_PENDING) continue;
		if (g_have_cur && !strcmp(a->path, g_cur.art)) continue;
		if (!best || a->used < best->used) best = a;
	}
	if (best) {
		free(best->img.px);
		memset(&best->img, 0, sizeof best->img);
		best->state = ART_FREE;
	}
	return best;
}

/* The art area the pictures are made for (the want's box_w x box_h): another drops them. */
static int g_art_w, g_art_h;

static void ask_art(const char *path, int urgent, uint64_t now)
{
	if (!path_ok(path)) return;
	struct art *a = find_art(path);
	if (a) { a->used = now; return; }
	if (helper_ensure() < 0) return; /* pp_media_tick asks again */
	a = take_entry();
	if (!a) return;
	a->id = g_next_id++;
	snprintf(a->path, sizeof a->path, "%s", path);
	a->used = now;
	a->state = ART_PENDING;
	if (say("A %d %d %d %d\t%s", a->id, g_art_w, g_art_h, urgent, path) < 0) a->state = ART_FREE;
}

static void stop_clip(void)
{
	if (g_vstate == V_ASKED || g_vstate == V_PLAYING) {
		say("S %d", g_gen);
		clip_stats("stop");
	}
	g_vstate = V_IDLE;
	sound_hold(0);
}

void pp_media_configure(int video_on, int audio_on)
{
	if (video_on == g_video_on && audio_on == g_audio_on) return;
	g_video_on = video_on;
	g_audio_on = audio_on;
	stop_clip();
	g_have_cur = 0; /* armed again, with the new settings, at the next want */
}

void pp_media_forget(void)
{
	for (int i = 0; i < ART_CACHE; i++) {
		free(g_art[i].img.px);
		memset(&g_art[i].img, 0, sizeof g_art[i].img);
		g_art[i].state = ART_FREE; /* a pending reply finds no entry, and only gives its slot back */
	}
	g_bad_video[0] = 0;
	stop_clip();
	g_have_cur = 0;
	memset(&g_cur, 0, sizeof g_cur);
}

void pp_media_want(const struct pp_media_want *w, uint64_t now)
{
	if (g_have_cur && w->active == g_cur.active &&
	    (!w->active || (w->dir == g_cur.dir && w->index == g_cur.index && !strcmp(w->art, g_cur.art) &&
	                    !strcmp(w->video, g_cur.video) && w->box_w == g_cur.box_w && w->box_h == g_cur.box_h)))
		return;
	stop_clip();
	if (w->active && !w->saver && (w->box_w != g_art_w || w->box_h != g_art_h)) { /* pictures of another size */
		pp_media_forget();
		g_art_w = w->box_w;
		g_art_h = w->box_h;
	}
	g_cur = *w;
	g_have_cur = 1;
	if (!w->active) return;
	if (w->art[0]) {
		struct art *a = find_art(w->art);
		if (!a) {
			say("X"); /* what was queued for the last entry can wait */
			ask_art(w->art, 1, now);
		} else {
			a->used = now;
		}
	}
	for (int i = 0; i < 2; i++) if (w->near_art[i][0]) ask_art(w->near_art[i], 0, now);
	if (w->saver) { /* at once; a clip that cannot be asked for has ended for the screensaver */
		int ok = path_ok(w->video) && strcmp(w->video, g_bad_video) && !g_disabled;
		g_vstate = ok ? V_ARMED : V_FAILED;
		g_played = 0;
		g_dwell_at = now;
		return;
	}
	if (w->video[0] && g_video_on && strcmp(w->video, g_bad_video) && !g_disabled) {
		g_vstate = V_ARMED;
		g_dwell_at = now + PP_MEDIA_DWELL_MS;
#ifdef PP_HOST
		/* The time the dwell counts from, not the line's own stamp: that one comes later on a busy host. */
		pp_log_event("video_armed", "index=%d at=%llu due=%llu", w->index, (unsigned long long)now,
		             (unsigned long long)g_dwell_at);
#endif
		/* With sound on, on a device whose fact says so (PP_CAP_SPEAKER_WARMUP, device_facts.h): the
		 * helper opens the sound device now, so that the speaker's power-up falls in the wait
		 * (kernel_h700_mainline.h). Starts the helper if it is not running. Not while the button sounds keep the
		 * speaker up (uisound.h): the key's own sound has powered it up, and the device stays theirs until the
		 * clip is due. */
		if (pp_cap.speaker_warmup && g_audio_on && !pp_uisound_speaker_warm() && helper_ensure() == 0) say("P %d", g_gen + 1);
	}
}

void pp_media_tick(uint64_t now)
{
	if (!g_have_cur || !g_cur.active) return;
	if (g_cur.saver && g_vstate == V_ARMED && g_disabled) g_vstate = V_FAILED; /* the helper cannot run: no clip */
	if (g_cur.art[0] && !find_art(g_cur.art)) ask_art(g_cur.art, 1, now);
	if (g_vstate == V_ARMED && now >= g_dwell_at && path_ok(g_cur.video) && helper_ensure() == 0) {
		const int volume = clip_volume();
		/* With sound: the button sounds give the PCM up first (a sound playing ends); looked at again shortly. */
		if (volume) {
			sound_hold(1);
			if (!pp_uisound_closed()) return;
		}
		g_gen++;
		/* The speaker path and volume as the games have them, in case something changed them
		 * since the menu set them: a few ioctls, logged as audio_check. */
		if (volume) pp_audio_ensure("clip");
		const int w = g_cur.box_w, h = g_cur.box_h;
		if (say("V %d %d %d %d %d %d\t%s", g_gen, w, h, volume > 0, g_cur.saver, volume, g_cur.video) == 0) {
			g_vstate = V_ASKED;
			g_played = 0;
			memset(&g_clip, 0, sizeof g_clip);
			pp_log_event("video_ask", "gen=%d audio=%d volume=%d path=%s", g_gen, volume > 0, volume, g_cur.video);
		}
	}
}

int pp_media_timeout(uint64_t now)
{
	if (!g_have_cur || !g_cur.active) return -1;
	int t = -1;
	if (g_vstate == V_ARMED) t = now >= g_dwell_at ? 0 : (int)(g_dwell_at - now);
	if (g_vstate == V_ARMED && g_pid <= 0 && now >= g_dwell_at) t = 100; /* waiting for the worker */
	if (g_vstate == V_ARMED && g_snd_hold && now >= g_dwell_at && !pp_uisound_closed()) t = 5; /* the sounds' PCM */
	if (g_cur.saver) return t; /* no picture */
	if (g_cur.art[0] && !find_art(g_cur.art) && !g_disabled && (t < 0 || t > 100)) t = 100;
	return t;
}

int pp_media_fd(void) { return g_pid > 0 ? g_from : -1; }

static void copy_slot(int slot, pp_px *dst, int w, int h)
{
	memcpy(dst, g_shm + (size_t)slot * MEDIA_SLOT_BYTES, (size_t)w * (size_t)h * sizeof *dst);
}

static int valid_slot(int s, int w, int h, int maxw, int maxh)
{
	return s >= 0 && s < MEDIA_SLOTS && w > 0 && h > 0 && w <= maxw && h <= maxh;
}

static int on_line(char *line)
{
	int id, slot, w, h, alpha, n;
	unsigned ms;
	char word[64], rest[MEDIA_LINE_MAX];
	/* A protocol line is one letter, then a space or nothing. */
	if (line[0] && (line[1] == ' ' || !line[1])) switch (line[0]) {
	case 'R':
		g_ready = 1;
		pp_log_event("media_helper_ready", "ms=%llu version=%s", (unsigned long long)(pp_now_ms() - g_started_at), line + 2);
		return 0;
	case 'a': {
		if (sscanf(line + 1, "%d %63s %d %d %d %u", &id, word, &w, &h, &alpha, &ms) != 6) return 0;
		struct art *a = find_id(id);
		if (word[0] == '-') {
			const char *why = strrchr(line, ' ');
			why = why ? why + 1 : "?";
			if (!a) return 0;
			/* Dropped from the queue: may be asked again. Anything else: nothing to show. */
			if (!strcmp(why, "dropped") || !strcmp(why, "queue_full")) { a->state = ART_FREE; return 0; }
			a->state = ART_NONE;
			g_stats.none++;
			pp_log_event("art_none", "why=%s path=%s", why, a->path);
			return g_have_cur && !strcmp(a->path, g_cur.art) ? PP_MEDIA_REDRAW : 0;
		}
		slot = atoi(word);
		if (!valid_slot(slot, w, h, MEDIA_MAX_W, MEDIA_MAX_H)) return 0;
		if (a) {
			a->img.px = malloc((size_t)w * (size_t)h * sizeof(pp_px));
			if (a->img.px) {
				copy_slot(slot, a->img.px, w, h);
				a->img.w = w;
				a->img.h = h;
				a->img.alpha = alpha;
				a->state = ART_READY;
			} else {
				a->state = ART_NONE;
			}
		}
		say("K %d", slot);
		if (!a) return 0;
		g_stats.shown++;
		g_stats.total_ms += ms;
		if (ms > g_stats.max_ms) g_stats.max_ms = ms;
		if (!g_stats.first_done) {
			g_stats.first_done = 1;
			pp_log_event("art_first", "decode_ms=%u size=%dx%d path=%s", ms, w, h, a->path);
		}
		if (g_stats.shown + g_stats.none >= STATS_EVERY) log_stats("count");
		return g_have_cur && !strcmp(a->path, g_cur.art) ? PP_MEDIA_REDRAW : 0;
	}
	case 'v': {
		unsigned dropped;
		if (sscanf(line + 1, "%d %d %d %d %d %u", &id, &slot, &w, &h, &n, &dropped) != 6 ||
		    !valid_slot(slot, w, h, MEDIA_FRAME_MAX_W, MEDIA_FRAME_MAX_H))
			return 0;
		if (id == g_gen && (g_vstate == V_ASKED || g_vstate == V_PLAYING) && g_have_cur && g_cur.active) {
			copy_slot(slot, g_frame_px, w, h);
			g_played = 1;
			g_clip.last_ms = pp_now_ms();
			if (!g_clip.frames++) g_clip.first_ms = g_clip.last_ms;
			g_clip.dropped = dropped;
			g_clip.w = w;
			g_clip.h = h;
			int first = g_vstate == V_ASKED || g_frame.w != w || g_frame.h != h;
			g_frame.w = w;
			g_frame.h = h;
			g_vstate = V_PLAYING;
			say("K %d", slot);
			return first ? PP_MEDIA_REDRAW : PP_MEDIA_FRAME;
		}
		say("K %d", slot);
		return 0;
	}
	case 'i':
		if (sscanf(line + 1, "%d %*d %*d %u", &id, &g_clip.fps_x100) != 2 || id != g_gen) g_clip.fps_x100 = 0;
		pp_log_event("video_open", "%s", line + 2);
		return 0;
	case 'e':
		if (sscanf(line + 1, "%d %63s", &id, word) != 2) return 0;
		pp_log_event("video_end", "gen=%d why=%s", id, word);
		if (id == g_gen && (g_vstate == V_ASKED || g_vstate == V_PLAYING)) {
			g_vstate = V_FAILED;
			sound_hold(0);
			clip_stats(word);
			return PP_MEDIA_REDRAW; /* the art again, or the screensaver's next clip */
		}
		return 0;
	case 'c': {
		unsigned long bytes = 0;
		if (sscanf(line + 1, "%d %63s %u %lu", &id, word, &ms, &bytes) != 4) return 0;
		if (id != g_cover_id) return 0;
		g_cover_id = -1;
		int result = !strcmp(word, "ok") ? PP_COVER_JOB_OK : !strcmp(word, "none") ? PP_COVER_JOB_NONE : PP_COVER_JOB_FAIL;
		if (g_cover_done) g_cover_done(id, result, ms, bytes);
		return 0;
	}
	case 'l':
		if (line[1] && sscanf(line + 2, "%63s %[^\n]", word, rest) >= 1) {
			pp_log_event(word, "%s", strchr(line + 2, ' ') ? rest : "");
			return 0;
		}
		break;
	default:
		break;
	}
	/* Not the protocol: the helper's stderr (or a line this menu does not know). */
	if (*line && g_stderr_lines < STDERR_LINES) {
		if (++g_stderr_lines == STDERR_LINES) pp_log_event("media_stderr", "(more lines not logged) %.200s", line);
		else pp_log_event("media_stderr", "%.300s", line);
	}
	return 0;
}

int pp_media_read(void)
{
	int what = 0;
	if (g_from < 0) return 0;
	for (;;) {
		ssize_t n = read(g_from, g_rbuf + g_rlen, sizeof g_rbuf - 1 - g_rlen);
		if (n < 0 && errno == EINTR) continue;
		if (n < 0) break; /* EAGAIN: all read */
		if (n == 0) { /* the helper has gone by itself */
			int status = 0;
			close_fds();
			while (waitpid(g_pid, &status, 0) < 0 && errno == EINTR) { }
			lost(status, 0);
			return what | PP_MEDIA_REDRAW;
		}
		g_rlen += (size_t)n;
		char *start = g_rbuf, *nl;
		while ((nl = memchr(start, '\n', (size_t)(g_rbuf + g_rlen - start)))) {
			*nl = 0;
			what |= on_line(start);
			if (g_from < 0) return what | PP_MEDIA_REDRAW; /* stopped while handling it */
			start = nl + 1;
		}
		g_rlen = (size_t)(g_rbuf + g_rlen - start);
		memmove(g_rbuf, start, g_rlen);
		if (g_rlen == sizeof g_rbuf - 1) g_rlen = 0;
	}
	return what;
}

int pp_media_playing(void) { return g_have_cur && g_cur.active && g_vstate == V_PLAYING && g_frame.w; }

int pp_media_ended(int *played)
{
	if (!g_have_cur || !g_cur.active || !g_cur.saver || g_vstate != V_FAILED) return 0;
	*played = g_played;
	return 1;
}

int pp_media_available(void) { return !g_disabled; }

const struct pp_image *pp_media_current(void)
{
	if (!g_have_cur || !g_cur.active) return NULL;
	if (g_vstate == V_PLAYING && g_frame.w) return &g_frame;
	if (!g_cur.art[0]) return NULL;
	struct art *a = find_art(g_cur.art);
	return a && a->state == ART_READY ? &a->img : NULL;
}

void pp_media_cover_hook(void (*done)(int id, int result, unsigned ms, unsigned long bytes)) { g_cover_done = done; }

int pp_media_cover_busy(void) { return g_cover_id >= 0; }

int pp_media_cover_paused(void)
{
	return g_have_cur && g_cur.active && (g_vstate == V_ASKED || g_vstate == V_PLAYING);
}

int pp_media_cover_ask(int id, int w, int h, const char *fit, const char *anchor, int alpha, int radius, const char *src,
                       const char *dst, const char *mask)
{
	if (g_cover_id >= 0 || pp_media_cover_paused() || !path_ok(src) || !path_ok(dst) || (mask && !path_ok(mask))) return -1;
	if (helper_ensure() < 0) return -1;
	if ((mask ? say("C %d %d %d %s %s %d %d\t%s\t%s\t%s", id, w, h, fit, anchor, alpha ? 1 : 0, radius, src, dst, mask)
	          : say("C %d %d %d %s %s %d %d\t%s\t%s", id, w, h, fit, anchor, alpha ? 1 : 0, radius, src, dst)) < 0)
		return -1;
	g_cover_id = id;
#ifdef PP_HOST
	pp_log("host cover_ask %s", src); /* a job under way, for scripts to wait on */
#endif
	return 0;
}
