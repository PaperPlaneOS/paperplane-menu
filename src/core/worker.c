/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the worker thread.
 *
 * Starts after the first frame has been drawn, before main opens the input devices, and does,
 * in order: mount GAMES, read settings, find which systems have games, hardware setup (no card
 * access), then read every system's folder into memory so that opening one is instant. Nothing
 * on the input path ever waits for it. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#if defined(__linux__) && !defined(PP_HOST)
#include <sys/syscall.h>
#endif

#include "side_switch.h"
#include "condclock.h"
#include "device_facts.h"
#include "log_prune.h"
#include "net_mask.h"
#include "hotkeys.h"
#include "platform.h"
#include "psp_sa.h"
#include "emulators.h"
#include "recent.h"
#include "theme.h"
#include "themes_dir.h"
#include "tz.h"
#include "lang.h"
#include "cellfont.h"
#include "names.h"
#include "worker.h"
#include "readahead.h"
#include "testlog.h"
#include "diag_logs.h"
#include "power_hold.h"
#include "kernel_file.h"
#include "pico8.h"
#include "ports.h"
#include "gamescard.h"
#include "names_rename.h"
#include "saves_layout.h"
#include "netapps.h"

struct pp_startup pp_startup;

#define QUEUE_MAX 256

static pthread_mutex_t g_m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;
static pthread_cond_t g_done_cv = PTHREAD_COND_INITIALIZER;
static struct pp_dir *g_queue[QUEUE_MAX];
static int g_qlen;
/* Game counts the carousel asked for (pp_worker_count_games): after every folder read. */
#define COUNT_MAX 64
static struct pp_dir *g_count[COUNT_MAX];
static int g_ncount;
/* pp_worker_art_in: the systems' lists wait for the carousel's first pictures, until g_hold_until (ms). */
#define ART_HOLD_MS 1000
static int g_hold;
static uint64_t g_hold_until, g_hold_t0;
static int g_paused;
static int g_flush_wanted;
static int g_settings_dirty;
static struct pp_settings g_set;
static char g_ra_log[256];
static int g_ra_crashed;
static int g_copy_wanted;
static const char *g_kfile_why;
static int g_psplog_wanted;
static char g_port_log[512];
static int g_diag_wanted, g_diag_value;
static int g_phold_wanted, g_phold_on;
static int g_sync_wanted;
static int g_note_wanted;
static unsigned g_finish_seq, g_finish_done;
static int g_wake_fd = -1;
static int g_crash_no;
static unsigned g_reset_seq, g_reset_done;
static enum pp_card_job g_card_job;   /* under g_m, with the next three: asked for or under way */
static int g_card_ended;
static struct pp_card_done g_card;
static enum pp_gc_notice g_card_notice;
static int g_parked; /* the games card is unmounted for a sleep: no folder is read until it is back */
static int g_pass; /* a pass of the worker's loop under way (pp_worker_idle) */
static int g_reset_result;

const char *pp_games_root(void)
{
	return pp_env("PAPERPLANE_GAMES", "/mnt/games");
}

const char *pp_games_top(void)
{
	static _Thread_local char top[600];
	const char *card = pp_gc_root();
	if (!card) return pp_games_root();
	if (!atomic_load(&pp_roms_is_top)) return card;
	snprintf(top, sizeof top, "%s/Roms", pp_games_root());
	return top;
}

static pthread_mutex_t g_tree_m = PTHREAD_MUTEX_INITIALIZER;
static struct pp_media_tree g_tree; /* under g_tree_m */
static atomic_int g_tree_known;

void pp_worker_tree(struct pp_media_tree *out)
{
	pthread_mutex_lock(&g_tree_m);
	if (!atomic_exchange(&g_tree_known, 1)) {
		pp_media_tree_find(pp_games_top(), &g_tree);
		if (pp_testlog) pp_log_event("media_tree", "media=%s texts=%s", g_tree.media, g_tree.texts);
	}
	*out = g_tree;
	pthread_mutex_unlock(&g_tree_m);
}

void pp_worker_tree_again(void) { atomic_store(&g_tree_known, 0); }

static void wake_ui(void)
{
	char b = 1;
	if (g_wake_fd >= 0 && write(g_wake_fd, &b, 1) < 0) { /* pipe full: the UI is awake anyway */ }
}

void pp_worker_wake_ui(void) { wake_ui(); }

struct pp_dir *pp_dir_new(const char *path, const struct pp_system *sys)
{
	struct pp_dir *d = calloc(1, sizeof *d);
	if (!d) return NULL;
	d->path = strdup(path);
	d->sys = sys;
	atomic_store(&d->state, DIR_NEW);
	atomic_store(&d->games, GAMES_UNKNOWN);
	return d;
}

struct pp_dir *pp_dir_new_system(const struct pp_roms *roms, const struct pp_system *sys)
{
	static _Thread_local char path[PP_SOURCES_MAX][PP_FOLDER_PATH];
	const char *root = pp_games_root();
	const int n = pp_roms_paths(roms, root, sys, path, PP_SOURCES_MAX);
	if (!n) snprintf(path[0], sizeof path[0], "%s/Roms/%s", root, sys->folder);
	struct pp_dir *d = pp_dir_new(path[0], sys);
	if (!d) return NULL;
	d->whole = 1;
	d->more = n > 1 ? calloc((size_t)n - 1, sizeof *d->more) : NULL;
	for (int i = 1; d->more && i < n; i++)
		if ((d->more[d->n_more] = strdup(path[i]))) d->n_more++;
	return d;
}

void pp_dir_free(struct pp_dir *d)
{
	pp_listing_free(&d->list);
	pp_media_index_free(&d->media);
	for (int i = 0; i < d->n_more; i++) free(d->more[i]);
	free(d->more);
	free(d->path);
	free(d->keep);
	free(d);
}

const char *pp_dir_of(const struct pp_dir *d, size_t item)
{
	const unsigned src = item < d->list.count ? d->list.items[item].src : 0;
	return src && (int)src <= d->n_more ? d->more[src - 1] : d->path;
}

/* All the folders of its list. */
static int dir_paths(const struct pp_dir *d, const char *paths[PP_SOURCES_MAX])
{
	int n = 0;
	paths[n++] = d->path;
	for (int i = 0; i < d->n_more && n < PP_SOURCES_MAX; i++) paths[n++] = d->more[i];
	return n;
}

/* Front of the queue. Lower priority entries can fall off the end: they are read on demand. */
void pp_worker_request(struct pp_dir *d)
{
	int expected = DIR_NEW;
	if (!atomic_compare_exchange_strong(&d->state, &expected, DIR_QUEUED)) {
		if (expected != DIR_QUEUED) return;
		/* Already queued: move it up. */
		pthread_mutex_lock(&g_m);
		d->wanted = 1;
		for (int i = 0; i < g_qlen; i++) {
			if (g_queue[i] == d) {
				memmove(g_queue + 1, g_queue, (size_t)i * sizeof *g_queue);
				g_queue[0] = d;
				break;
			}
		}
		pthread_cond_signal(&g_cv); /* a held queue may go on now */
		pthread_mutex_unlock(&g_m);
		return;
	}
	pthread_mutex_lock(&g_m);
	d->wanted = 1;
	if (g_qlen == QUEUE_MAX) {
		struct pp_dir *dropped = g_queue[--g_qlen];
		atomic_store(&dropped->state, DIR_NEW);
	}
	memmove(g_queue + 1, g_queue, (size_t)g_qlen * sizeof *g_queue);
	g_queue[0] = d;
	g_qlen++;
	pthread_cond_signal(&g_cv);
	pthread_mutex_unlock(&g_m);
}

/* Back of the queue, for reading ahead. */
static void queue_background(struct pp_dir *d)
{
	int expected = DIR_NEW;
	if (!atomic_compare_exchange_strong(&d->state, &expected, DIR_QUEUED)) return;
	pthread_mutex_lock(&g_m);
	if (g_qlen < QUEUE_MAX) g_queue[g_qlen++] = d;
	else atomic_store(&d->state, DIR_NEW);
	pthread_mutex_unlock(&g_m);
}

void pp_worker_count_games(struct pp_dir *d)
{
	pthread_mutex_lock(&g_m);
	int known = 0;
	for (int i = 0; i < g_ncount; i++) known |= g_count[i] == d;
	if (!known && g_ncount < COUNT_MAX) {
		g_count[g_ncount++] = d;
		d->games_asked = 1;
		pthread_cond_signal(&g_cv);
	}
	pthread_mutex_unlock(&g_m);
}

void pp_worker_art_in(void)
{
	pthread_mutex_lock(&g_m);
	if (g_hold) {
		g_hold = 0;
		if (pp_testlog) pp_log_event("art_hold", "end=art held_ms=%llu queued=%d", (unsigned long long)(pp_now_ms() - g_hold_t0), g_qlen);
		pthread_cond_signal(&g_cv);
	}
	pthread_mutex_unlock(&g_m);
}

/* Under g_m: the hold ends by itself at its time. 1 while it holds. */
static int holding(void)
{
	if (g_hold && g_hold_until && pp_now_ms() >= g_hold_until) {
		g_hold = 0;
		if (pp_testlog) pp_log_event("art_hold", "end=time held_ms=%llu queued=%d", (unsigned long long)(pp_now_ms() - g_hold_t0), g_qlen);
	}
	return g_hold;
}

void pp_worker_pause(int paused)
{
	pthread_mutex_lock(&g_m);
	g_paused = paused;
	pthread_cond_broadcast(&g_cv);
	pthread_mutex_unlock(&g_m);
}

/* Called between directory entries, from the worker. */
static void pause_check(void)
{
	pthread_mutex_lock(&g_m);
	while (g_paused) pthread_cond_wait(&g_cv, &g_m);
	pthread_mutex_unlock(&g_m);
}

void pp_worker_flush_log(void)
{
	pthread_mutex_lock(&g_m);
	g_flush_wanted = 1;
	pthread_cond_signal(&g_cv);
	pthread_mutex_unlock(&g_m);
}

void pp_worker_save_settings(const struct pp_settings *set)
{
	pthread_mutex_lock(&g_m);
	g_settings_dirty = 1;
	g_set = *set;
	pthread_cond_signal(&g_cv);
	pthread_mutex_unlock(&g_m);
}

void pp_worker_copy_ra_log(const char *src, int crashed)
{
	pthread_mutex_lock(&g_m);
	snprintf(g_ra_log, sizeof g_ra_log, "%s", src);
	g_ra_crashed = crashed;
	g_copy_wanted = 1;
	pthread_cond_signal(&g_cv);
	pthread_mutex_unlock(&g_m);
}

/* The syncs asked for (bit 0 RetroArch's into PPSSPP's file, bit 1 a standalone game's changes back), under g_m. Both
 * waiting: the game's first, then RetroArch's, which then has its changes (the other way round, RetroArch's would be
 * written over them before they were taken). */
static int g_hk_wanted, g_hk_right;

void pp_worker_hotkeys(int from_ppsspp, int right_stick)
{
	pthread_mutex_lock(&g_m);
	g_hk_wanted |= from_ppsspp ? 2 : 1;
	g_hk_right = right_stick;
	pthread_cond_signal(&g_cv);
	pthread_mutex_unlock(&g_m);
}

void pp_worker_ppsspp_log(void)
{
	if (!pp_diag_on()) return;
	pthread_mutex_lock(&g_m);
	g_psplog_wanted = 1;
	pthread_cond_signal(&g_cv);
	pthread_mutex_unlock(&g_m);
}

void pp_worker_diag_logs(int on)
{
	pthread_mutex_lock(&g_m);
	g_diag_wanted = 1;
	g_diag_value = on;
	pthread_cond_signal(&g_cv);
	pthread_mutex_unlock(&g_m);
}

void pp_worker_power_hold(int on)
{
	pthread_mutex_lock(&g_m);
	g_phold_wanted = 1;
	g_phold_on = on;
	pthread_cond_signal(&g_cv);
	pthread_mutex_unlock(&g_m);
}

void pp_worker_kernel_file(const char *why)
{
	if (!pp_diag_or_test()) return;
	pthread_mutex_lock(&g_m);
	g_kfile_why = why;
	pthread_cond_signal(&g_cv);
	pthread_mutex_unlock(&g_m);
}

void pp_worker_port_log(const char *script)
{
	if (!pp_diag_or_test()) return;
	pthread_mutex_lock(&g_m);
	snprintf(g_port_log, sizeof g_port_log, "%s", script);
	pthread_cond_signal(&g_cv);
	pthread_mutex_unlock(&g_m);
}

void pp_worker_sync_games(void)
{
	pthread_mutex_lock(&g_m);
	g_sync_wanted = 1;
	pthread_cond_signal(&g_cv);
	pthread_mutex_unlock(&g_m);
}

void pp_worker_note_saves(void)
{
	pthread_mutex_lock(&g_m);
	g_note_wanted = 1;
	pthread_cond_signal(&g_cv);
	pthread_mutex_unlock(&g_m);
}

static pthread_once_t g_clock_once = PTHREAD_ONCE_INIT;
static void init_done_clock(void)
{
	pp_cond_init_clock(&g_done_cv);
	pp_cond_init_clock(&g_cv); /* the art hold's timed wait (pp_worker_art_in); before the worker starts */
}

/* On the monotonic clock (condclock.h): a step of the wall clock can't stretch these waits. */
static void deadline(struct timespec *ts, int timeout_ms)
{
	pthread_once(&g_clock_once, init_done_clock);
	pp_cond_deadline(ts, timeout_ms);
}

void pp_ra_saved_cfg_path(char *out, size_t len)
{
	snprintf(out, len, "%s/PaperPlane/retroarch.cfg", pp_games_root());
}

void pp_ra_folder_path(char *out, size_t len)
{
	snprintf(out, len, "%s/PaperPlane/retroarch", pp_games_root());
}

int pp_worker_reset_retroarch(int timeout_ms)
{
	struct timespec ts;
	deadline(&ts, timeout_ms);
	pthread_mutex_lock(&g_m);
	unsigned want = ++g_reset_seq;
	pthread_cond_broadcast(&g_cv);
	while (g_reset_done < want) {
		if (pthread_cond_timedwait(&g_done_cv, &g_m, &ts) != 0) break;
	}
	int r = g_reset_done >= want ? g_reset_result : -2;
	pthread_mutex_unlock(&g_m);
	return r;
}

void pp_worker_finish(int timeout_ms)
{
	struct timespec ts;
	deadline(&ts, timeout_ms);
	pthread_mutex_lock(&g_m);
	g_flush_wanted = 1;
	if (pp_diag_or_test()) g_kfile_why = "exit";
	g_paused = 0;
	unsigned want = ++g_finish_seq;
	pthread_cond_broadcast(&g_cv);
	while (g_finish_done < want) {
		if (pthread_cond_timedwait(&g_done_cv, &g_m, &ts) != 0) break;
	}
	pthread_mutex_unlock(&g_m);
}

void pp_worker_card(enum pp_card_job job)
{
	pthread_mutex_lock(&g_m);
	g_card_job = job;
	g_card_ended = 0;
	pthread_cond_broadcast(&g_cv);
	pthread_mutex_unlock(&g_m);
}

int pp_worker_card_done(struct pp_card_done *out)
{
	pthread_mutex_lock(&g_m);
	const int ended = g_card_ended;
	if (ended) *out = g_card;
	g_card_ended = 0;
	pthread_mutex_unlock(&g_m);
	return ended;
}

int pp_worker_card_wait(int ms)
{
	struct timespec ts;
	deadline(&ts, ms);
	pthread_mutex_lock(&g_m);
	while (g_card_job != CARD_JOB_NONE && pthread_cond_timedwait(&g_done_cv, &g_m, &ts) == 0) { }
	const int idle = g_card_job == CARD_JOB_NONE;
	pthread_mutex_unlock(&g_m);
	return idle;
}

int pp_worker_card_idle(void)
{
	pthread_mutex_lock(&g_m);
	const int idle = g_card_job == CARD_JOB_NONE && !g_card_ended;
	pthread_mutex_unlock(&g_m);
	return idle;
}

enum pp_gc_notice pp_worker_card_notice(void)
{
	pthread_mutex_lock(&g_m);
	const enum pp_gc_notice n = g_card_notice;
	g_card_notice = GC_N_NONE;
	pthread_mutex_unlock(&g_m);
	return n;
}

/* ---- on the card ---- */

static void ensure_dir(const char *root, const char *rel)
{
	char p[512];
	snprintf(p, sizeof p, "%s/%s", root, rel);
	if (mkdir(p, 0755) < 0 && errno != EEXIST) pp_log("mkdir %s: %s", p, strerror(errno));
}

static int write_file_atomic(const char *path, const char *data, size_t len)
{
	char tmp[600];
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0) { pp_log("write %s: %s", tmp, strerror(errno)); return -1; }
	ssize_t n = write(fd, data, len);
	fsync(fd);
	close(fd);
	return n == (ssize_t)len && pp_rename_synced(tmp, path) == 0 ? 0 : -1;
}

/* Bad or missing lines leave the defaults: see pp_settings_parse(). Returns its PP_READ_* bits (0 without a file). */
static int load_settings(const char *root, struct pp_settings *set)
{
	char path[512], buf[2048];
	snprintf(path, sizeof path, "%s/PaperPlane/settings.txt", root);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return 0;
	ssize_t n = read(fd, buf, sizeof buf);
	close(fd);
	return n > 0 ? pp_settings_parse(set, buf, (size_t)n) : 0;
}

static void save_settings(const char *root, const struct pp_settings *set)
{
	char path[512], buf[2048];
	snprintf(path, sizeof path, "%s/PaperPlane/settings.txt", root);
	int n = pp_settings_format(set, buf, sizeof buf);
	if (n > 0 && write_file_atomic(path, buf, (size_t)n) == 0) pp_log_event("settings_saved", "bytes=%d", n);
}

/* So that RetroArch settings can be changed from a computer, with no rebuild. */
static void ensure_append_config(const char *root)
{
	static const char text[] =
		"# Added to RetroArch's settings at every game start. The base settings are on the\n"
		"# read-only root. Lines here override them. Example:\n"
		"# audio_latency = \"64\"\n";
	char path[512];
	snprintf(path, sizeof path, "%s/PaperPlane/retroarch-append.cfg", root);
	if (access(path, F_OK) == 0) return;
	write_file_atomic(path, text, sizeof text - 1);
}

/* RetroArch's log names the pads it opens: a Bluetooth pad's name is the person's to choose. */
static void copy_file(const char *src, const char *dst)
{
	int in = open(src, O_RDONLY | O_CLOEXEC);
	if (in < 0) return;
	int out = open(dst, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (out < 0) { close(in); return; }
	pp_log_mask_copy(in, out, pp_cap.joypad);
	fsync(out);
	close(out);
	close(in);
}

/* What a game left in the page cache on GAMES (RetroArch's saves, states, settings and the switcher's state; PPSSPP's
 * saves and settings; a port's files), written to the card with one syncfs (pp_worker_sync_games). Without it they
 * reach the card at the kernel's write-back, up to about 30 s later. */
static void sync_games(const char *root)
{
	uint64_t t0 = pp_now_ms();
	pp_resume_sync_games(root);
	const enum pp_gc_notice notice = pp_gc_sync(root);
	if (notice != GC_N_NONE) {
		pthread_mutex_lock(&g_m);
		g_card_notice = notice;
		pthread_mutex_unlock(&g_m);
		wake_ui();
	}
	if (pp_testlog) pp_log_event("games_sync", "ms=%llu", (unsigned long long)(pp_now_ms() - t0));
}

static void copy_ra_log(const char *root, const char *src, int crashed)
{
	char dst[600];
	snprintf(dst, sizeof dst, "%s/PaperPlane/logs/retroarch-last.txt", root);
	copy_file(src, dst);
	if (crashed) {
		/* Numbered within the boot, overwriting at 5 so that a crash loop cannot fill GAMES. */
		snprintf(dst, sizeof dst, "%s/PaperPlane/logs/retroarch-crash-%d.txt", root, g_crash_no % 5);
		g_crash_no++;
		copy_file(src, dst);
	}
	if (pp_chip->ra_log_keep) {
		/* A game resumed at power-on can end before any flush took the log number; pp_log_boot_no takes it then. */
		if (pp_testlog) {
			static int games;
			if (games < pp_chip->ra_log_keep) games++;
			snprintf(dst, sizeof dst, "%s/PaperPlane/logs/retroarch-%05d-%d.txt", root, pp_log_boot_no(root), games);
			copy_file(src, dst);
		}
	}
	pp_diag_game_log(root, src, "retroarch");
}

/* Everything under path, then path itself. lstat: a link is removed, never followed (FAT has
 * none anyway). Counts what went in *removed; returns -1 if anything stayed. */
static int remove_tree(const char *path, int depth, int *removed)
{
	struct stat st;
	if (lstat(path, &st) < 0) return errno == ENOENT ? 0 : -1;
	int rc = 0;
	if (S_ISDIR(st.st_mode)) {
		DIR *d = depth < 16 ? opendir(path) : NULL;
		if (!d) return -1;
		struct dirent *e;
		char child[1024];
		while ((e = readdir(d))) {
			if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
			int n = snprintf(child, sizeof child, "%s/%s", path, e->d_name);
			if (n < 0 || (size_t)n >= sizeof child) { rc = -1; continue; }
			if (remove_tree(child, depth + 1, removed) < 0) rc = -1;
		}
		closedir(d);
		if (rmdir(path) < 0) return -1;
	} else if (unlink(path) < 0) {
		return -1;
	}
	(*removed)++;
	return rc;
}

/* "Reset RetroArch settings": the next launch has the root's settings only. */
static int reset_retroarch(void)
{
	char cfg[600], dir[600];
	int removed = 0, rc = 0;
	uint64_t t0 = pp_now_ms();
	pp_ra_saved_cfg_path(cfg, sizeof cfg);
	pp_ra_folder_path(dir, sizeof dir);
	if (unlink(cfg) == 0) removed++;
	else if (errno != ENOENT) { pp_log("reset %s: %s", cfg, strerror(errno)); rc = -1; }
	if (remove_tree(dir, 0, &removed) < 0) { pp_log("reset %s: not all removed", dir); rc = -1; }
	pp_resume_sync_games(pp_games_root()); /* GAMES only: sync() would also wait for every other disk's writes */
	pp_log_event("ra_reset", "removed=%d ok=%d ms=%llu", removed, rc == 0, (unsigned long long)(pp_now_ms() - t0));
	return rc < 0 ? -1 : removed;
}

/* The systems' folders whose last listing saw media folders that the folders below them use too (listing.h pp_media_place
 * top): a folder below one looks for none itself. The worker's alone. */
static struct { char *path; unsigned dirs; } g_tops[PP_FOLDERS_MAX];
static int g_ntops;

/* 1 when they are others than before. */
static int note_top(const char *path, unsigned media)
{
	const unsigned dirs = media & pp_media_top_dirs();
	int i = 0;
	while (i < g_ntops && strcmp(g_tops[i].path, path)) i++;
	if (i == g_ntops) {
		if (!dirs || i == PP_FOLDERS_MAX || !(g_tops[i].path = strdup(path))) return 0;
		g_ntops++;
	}
	const int other = g_tops[i].dirs != dirs;
	g_tops[i].dirs = dirs;
	return other;
}

/* For a folder below a system's: those of the system's folder, its path into top. */
static unsigned top_media(const struct pp_dir *d, char *top, size_t len)
{
	size_t n;
	const char *rest, *name = d->whole || !g_ntops ? NULL : pp_roms_split(pp_games_root(), d->path, &n, &rest);
	if (!name || snprintf(top, len, "%.*s", (int)(name + n - d->path), d->path) >= (int)len) return 0;
	for (int i = 0; i < g_ntops; i++)
		if (!strcmp(g_tops[i].path, top)) return g_tops[i].dirs;
	return 0;
}

/* The media folders that a list's games have and that are not beside them, in order. */
struct elsewhere {
	int n;
	struct pp_media_more at[1 + PP_SOURCES_MAX];
	char path[1 + PP_SOURCES_MAX][PP_TREE_PATH];
};

static unsigned look_elsewhere(struct pp_dir *d, const char *const *paths, int n, const struct pp_media_tree *tree,
                               struct elsewhere *e)
{
	unsigned all = d->top_dirs = top_media(d, e->path[0], sizeof e->path[0]);
	e->n = 0;
	if (all) e->at[e->n++] = (struct pp_media_more){ pp_media_places, all, 0, e->path[0], "" };
	for (int i = 0; tree->media[0] && i < n; i++) {
		size_t len;
		const char *sub, *name = pp_roms_split(pp_games_root(), paths[i], &len, &sub);
		const unsigned dirs = name ? pp_media_tree_dirs(tree, name, len, e->path[e->n], sizeof e->path[0]) : 0;
		if (!dirs) continue;
		e->at[e->n] = (struct pp_media_more){ pp_media_tree_places, dirs, i, e->path[e->n], sub };
		e->n++;
		all |= dirs;
	}
	return all;
}

/* Which games have a picture or a clip. After the list is out, so that the list comes no
 * later than without it; only for a folder that has media folders. */
static void index_media(struct pp_dir *d, const struct elsewhere *e)
{
	uint64_t t0 = pp_now_ms();
	const char *paths[PP_SOURCES_MAX];
	if (pp_media_index_build(paths, dir_paths(d, paths), e->at, e->n, &d->list, &d->media) < 0) {
		pp_log("media index %s: no memory", d->path);
		return;
	}
	atomic_store(&d->media_ready, 1);
	pp_log_event("media_index", "art=%u video=%u dirs=0x%x ms=%llu path=%s", d->media.n_art, d->media.n_video,
	             d->list.media_dirs, (unsigned long long)(pp_now_ms() - t0), d->path);
	wake_ui();
}

static void do_scan(struct pp_dir *d)
{
	uint64_t t0 = pp_now_ms();
	struct pp_listing l;
	const char *paths[PP_SOURCES_MAX];
	const int n = dir_paths(d, paths);
#ifdef PP_HOST
	static int lists; /* host tests: a slow card, its first list read and the others once the script makes this file */
	const char *gate = lists++ ? getenv("PP_FAKE_LISTS_GATE") : NULL;
	while (gate && access(gate, F_OK) != 0) usleep(5000);
#endif
	int rc = pp_list_dirs(paths, n, d->sys ? d->sys->exts : NULL, &l, &d->progress, pause_check);
	if (rc == 0) {
		struct pp_media_tree tree;
		struct elsewhere more;
		int tops = 0;
		pp_worker_tree(&tree);
		for (int i = 0; d->whole && i < n; i++) tops |= note_top(paths[i], l.src_media[i]);
		l.media_dirs |= look_elsewhere(d, paths, n, &tree, &more);
		pause_check();
		/* before the UI sees it */
		struct pp_names_save *names = d->sys ? pp_names_list(pp_games_root(), tree.texts, d->sys, paths, n, &l) : NULL;
		d->list = l;
		/* The carousel's count, when no folder is in it: its files (folders come first in the list). */
		if (!l.count || !l.items[0].is_dir) atomic_store(&d->games, (int)(l.count > INT32_MAX ? INT32_MAX : l.count));
		atomic_store(&d->state, DIR_READY);
		if (tops) atomic_store(&pp_startup.tops_changed, 1);
		uint64_t dt = pp_now_ms() - t0;
		pp_log_event("folder_read", "items=%zu ms=%llu%s path=%s", l.count, (unsigned long long)dt, d->n_more ? " more=1" : "", d->path);
		if (l.media_dirs) {
			wake_ui();
			index_media(d, &more);
		}
		if (names) {
			wake_ui();
			pp_names_save(names);
		}
	} else {
		pp_log("cannot read %s: %s", d->path, strerror(errno));
		atomic_store(&d->state, DIR_FAILED);
	}
	wake_ui();
}

/* A count stops for a folder read asked for, and for a game: it starts again after them. */
static int count_stop(void)
{
	pthread_mutex_lock(&g_m);
	int stop = g_qlen > 0 || g_paused;
	pthread_mutex_unlock(&g_m);
	return stop;
}

static int lists_read(void)
{
	pthread_mutex_lock(&g_m);
	const int read = !g_qlen && !g_ncount && !g_paused;
	pthread_mutex_unlock(&g_m);
	return read;
}

/* While saves are read for a note: a game or the menu's exit goes first, and the rest is read after it. */
static int note_stop(void)
{
	pthread_mutex_lock(&g_m);
	const int stop = g_paused || g_parked || g_finish_seq != g_finish_done;
	if (stop) g_note_wanted = 1;
	pthread_mutex_unlock(&g_m);
	return stop;
}

/* d's games: its list's files, then every folder in it read for its games (listing.h pp_count_games). */
static void do_count(struct pp_dir *d)
{
	uint64_t t0 = pp_now_ms();
	unsigned games = 0, folders = 0;
	int rc = 0;
	char path[4096];
	for (size_t i = 0; i < d->list.count && rc <= 0; i++) {
		const struct pp_item *it = &d->list.items[i];
		if (!it->is_dir) { games++; continue; }
		if (snprintf(path, sizeof path, "%s/%s", pp_dir_of(d, i), d->list.pool + it->off) >= (int)sizeof path) continue;
		if (count_stop()) { rc = 1; break; }
		int r = pp_count_games(path, d->sys ? d->sys->exts : NULL, 1, count_stop, &games, &folders);
		if (r > 0) rc = 1;
	}
	if (rc > 0) { /* again, after what stopped it */
		pthread_mutex_lock(&g_m);
		if (g_ncount < COUNT_MAX) g_count[g_ncount++] = d;
		else atomic_store(&d->games, GAMES_FAILED);
		pthread_mutex_unlock(&g_m);
		if (pp_testlog) pp_log_event("games_count_stopped", "folders=%u ms=%llu path=%s", folders,
		                             (unsigned long long)(pp_now_ms() - t0), d->path);
		return;
	}
	atomic_store(&d->games, (int)(games > INT32_MAX ? INT32_MAX : games));
	if (pp_testlog) pp_log_event("games_counted", "games=%u folders=%u ms=%llu path=%s", games, folders,
	                             (unsigned long long)(pp_now_ms() - t0), d->path);
	wake_ui();
}

/* The governors and the audio path. Neither reads the card. After the systems are known: the
 * list on screen should not wait for it. */
static void hardware_setup(void)
{
	uint64_t t0 = pp_now_ms();
	pp_performance_on();
	uint64_t t1 = pp_now_ms();
	pp_audio_setup();
	pp_log_event("hardware_setup", "performance_ms=%llu audio_ms=%llu",
	             (unsigned long long)(t1 - t0), (unsigned long long)(pp_now_ms() - t1));
}

/* Resume into game (resume.h). The marker is read once, with "Resume game" on, right after the
 * settings: a missing one costs one open() in a folder just read (and one access() at the mount, worker_main). Whatever it says, it is removed and the removal
 * synced before anything is launched, so a game that hangs the device is not resumed again. A valid one (its system
 * known; the game, the core and the state as they were) goes to pp_startup for the UI thread's launch. */
static int g_resume_over, g_resume_scan, g_resume_remove; /* under g_m */

void pp_worker_resume_over(int scan, int remove_state)
{
	pthread_mutex_lock(&g_m);
	if (!g_resume_over) {
		g_resume_over = 1;
		g_resume_scan = scan;
		g_resume_remove = remove_state;
		pthread_cond_broadcast(&g_cv);
	}
	pthread_mutex_unlock(&g_m);
}

/* ---- the resume boot's screen picture (worker.h pp_resume_screen_*) ----
 * Read whole into memory on a thread of its own, started at the mount when the marker is there, so the worker's own
 * steps never wait for it; nice 19 and the idle I/O class (as readahead.c's thread: mq-deadline keeps its pieces
 * behind any best-effort read, the GPU module's among them), 64 KiB at a time (one piece in flight at most). */
#define SCREEN_PIECE (64 * 1024)
static pthread_mutex_t g_scr_m = PTHREAD_MUTEX_INITIALIZER;
static atomic_int g_scr_state;  /* worker.h: 0 none, 1 reading, 2 valid, 3 not valid */
static int g_scr_dropped;       /* under g_scr_m: the main thread is done with it */
static uint16_t *g_scr_buf;     /* under g_scr_m */
static struct pp_resume_screen g_scr;

static void *screen_main(void *arg)
{
	int fd = (int)(intptr_t)arg;
	sigset_t set; /* the main thread takes the signals */
	sigfillset(&set);
	int sync_sigs[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT };
	for (size_t i = 0; i < sizeof sync_sigs / sizeof sync_sigs[0]; i++) sigdelset(&set, sync_sigs[i]);
	pthread_sigmask(SIG_BLOCK, &set, NULL);
	uint64_t t0 = pp_now_ms();
#if defined(__linux__) && !defined(PP_HOST)
	setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 19);
	syscall(SYS_ioprio_set, 1, 0, 3 << 13); /* IOPRIO_WHO_PROCESS, this thread, IOPRIO_CLASS_IDLE (readahead.c) */
	posix_fadvise(fd, 0, 0, POSIX_FADV_RANDOM); /* exactly the pieces asked for */
#endif
#ifdef PP_HOST
	if (getenv("PP_FAKE_SCREEN_MS")) usleep((useconds_t)atoi(getenv("PP_FAKE_SCREEN_MS")) * 1000); /* host tests: a slow read */
	const char *gate = getenv("PP_FAKE_SCREEN_GATE"); /* host tests: the read ends only once this file is there */
	for (int i = 0; gate && i < 10000 && access(gate, F_OK) != 0; i++) usleep(1000); /* hang guard: 10 s */
#endif
	uint8_t head[PP_RESUME_SCREEN_HEAD];
	struct pp_resume_screen pic = { 0 };
	struct stat st;
	uint16_t *buf = NULL;
	ssize_t got = pread(fd, head, sizeof head, 0);
	int ok = got > 0 && fstat(fd, &st) == 0 && pp_resume_screen_head(head, (size_t)got, (long long)st.st_size, &pic) == 0;
	size_t n = ok ? (size_t)pic.w * (size_t)pic.h * 2 : 0;
	ok = ok && (buf = malloc(n)) != NULL;
	for (size_t at = 0; ok && at < n;) {
		size_t want = n - at < SCREEN_PIECE ? n - at : SCREEN_PIECE;
		ssize_t r = pread(fd, (uint8_t *)buf + at, want, (off_t)(PP_RESUME_SCREEN_HEAD + at));
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) ok = 0;
		else at += (size_t)r;
	}
	close(fd);
	if (pp_testlog) pp_log_event("resume_screen_read", "ok=%d w=%d h=%d shown=%dx%d in=%dx%d ms=%llu", ok, pic.w, pic.h,
	                             pic.shown_w, pic.shown_h, pic.scr_w, pic.scr_h, (unsigned long long)(pp_now_ms() - t0));
	pthread_mutex_lock(&g_scr_m);
	if (!ok || g_scr_dropped) {
		free(buf);
		buf = NULL;
	}
	g_scr_buf = buf;
	g_scr = pic;
	g_scr.px = buf;
	atomic_store(&g_scr_state, g_scr_dropped ? 0 : ok ? 2 : 3);
	pthread_mutex_unlock(&g_scr_m);
	return NULL;
}

static void resume_screen_start(int fd)
{
	pthread_t t;
	pthread_attr_t a;
	pthread_attr_init(&a);
	pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
	pthread_attr_setstacksize(&a, 64 * 1024);
	atomic_store(&g_scr_state, 1);
	if (pthread_create(&t, &a, screen_main, (void *)(intptr_t)fd) != 0) {
		atomic_store(&g_scr_state, 0);
		close(fd);
	}
	pthread_attr_destroy(&a);
}

int pp_resume_screen_state(void) { return atomic_load(&g_scr_state); }

const struct pp_resume_screen *pp_resume_screen_get(void)
{
	return atomic_load(&g_scr_state) == 2 ? &g_scr : NULL;
}

void pp_resume_screen_drop(void)
{
	pthread_mutex_lock(&g_scr_m);
	g_scr_dropped = 1;
	free(g_scr_buf);
	g_scr_buf = NULL;
	g_scr.px = NULL;
	if (atomic_load(&g_scr_state) != 1) atomic_store(&g_scr_state, 0); /* still reading: the thread frees it */
	pthread_mutex_unlock(&g_scr_m);
}

int pp_emu_program(const struct pp_system *sys, const struct pp_emulator *emu, char *out, size_t len)
{
	struct stat st;
	if (pp_emu_standalone(emu)) {
		pp_psp_sa_program(out, len);
		return pp_psp_sa_available() ? 0 : -1;
	}
	const char *core = emu ? emu->core : sys->core;
	if (!core) return -1;
	if (pp_startup.dev) {
		snprintf(out, len, "%s/PaperPlane/dev/cores/%s", pp_games_root(), core);
		if (stat(out, &st) == 0) return 0;
	}
	snprintf(out, len, "%s/%s", pp_env("PP_CORES", "/frontend/paperplane/cores"), core);
	return stat(out, &st) == 0 ? 0 : -1;
}

/* The emulator of sys whose program is at path, into *emu. 0, or -1: none of them now. */
static int emu_of_program(const struct pp_system *sys, const char *path, const struct pp_emulator **emu)
{
	char own[700];
	*emu = pp_emu_row(sys->key, 0);
	for (int i = 1;; i++) {
		if (pp_emu_program(sys, *emu, own, sizeof own) == 0 && !strcmp(own, path)) return 0;
		if (!*emu || !(*emu = pp_emu_row(sys->key, i))) return -1;
	}
}

void pp_worker_keep_resume_state(const char *root, const struct pp_system *sys, const struct pp_emulator *emu, const char *rom)
{
	static char state[600], own[4700];
	snprintf(state, sizeof state, "%s/" PP_RESUME_STATE, root);
	if (access(state, F_OK) != 0) return;
	const int r = pp_exit_state_path(root, sys, emu, rom, own, sizeof own) == 0 ? pp_state_keep(state, own) : -1;
	if (r == 1) unlink(state);
	pp_log_event("state_kept", "system=%s result=%s", sys->key, !r ? "kept" : r == 1 ? "older" : "failed");
}

static int resume_marker(const char *root)
{
	char marker[600];
	snprintf(marker, sizeof marker, "%s/" PP_RESUME_MARKER, root);
	return access(marker, F_OK) == 0;
}

#define RESUME_TEXT_MAX 12000

static int resume_check(const char *root)
{
	uint64_t t0 = pp_now_ms();
	char marker[600], state[600], screen[600], text[RESUME_TEXT_MAX], id[80];
	struct pp_resume *r = &pp_startup.resume_game;
	const struct pp_system *sys = NULL;
	const struct pp_emulator *emu = NULL;
	const char *why = NULL;
	struct stat st;
	long long size;
	snprintf(marker, sizeof marker, "%s/" PP_RESUME_MARKER, root);
	snprintf(state, sizeof state, "%s/" PP_RESUME_STATE, root);
	snprintf(screen, sizeof screen, "%s/" PP_RESUME_SCREEN, root);
	int fd = open(marker, O_RDONLY | O_CLOEXEC);
	if (fd < 0) {
		if (pp_testlog) pp_log_event("resume_check", "found=0 ms=%llu", (unsigned long long)(pp_now_ms() - t0));
		return 0;
	}
	ssize_t n = read(fd, text, sizeof text);
	close(fd);
	if (n <= 0 || n == (ssize_t)sizeof text || pp_resume_parse(r, text, (size_t)n) != 0) why = "marker";
	if (!why) {
		for (int i = 0; i < pp_system_count && !sys; i++)
			if (!strcmp(pp_systems[i].key, r->system)) sys = &pp_systems[i];
		if (!sys) why = "system";
	}
	if (!why && r->card == pp_gc_card()) pp_path_follow(root, r->rom, sizeof r->rom);
	if (!why && (stat(r->rom, &st) != 0 || !S_ISREG(st.st_mode) || (long long)st.st_size != r->rom_size ||
	             (long long)st.st_mtime != r->rom_mtime))
		why = "game";
	/* Any of the system's emulators, whatever the setting: the state resumes in the one that wrote it. */
	if (!why && (emu_of_program(sys, r->core, &emu) != 0 || pp_resume_core_id(r->core, &size, id, sizeof id) != 0 ||
	             size != r->core_size || strcmp(id, r->core_id)))
		why = "core";
	if (!why && r->has_state && (stat(state, &st) != 0 || (long long)st.st_size != r->state_size)) why = "state";
	/* A game of another card: the place in it is kept for that card's return. */
	if ((!why || !strcmp(why, "game")) && r->card != pp_gc_card()) {
		pp_resume_screen_drop();
		pp_log_event("resume_skipped", "why=games_card ms=%llu", (unsigned long long)(pp_now_ms() - t0));
		return 0;
	}
	/* One-shot: gone before the game starts, whatever it said; the state too when it is not used; the screen
	 * picture always (its thread reads it from its own descriptor). The picture is dropped with a bad marker, and
	 * with no state (hardcore at the power-off: the game starts again from its start, so no picture of where it
	 * was). */
	unlink(marker);
	unlink(screen);
	if (why) unlink(state);
	const char *newer = !why && r->has_state ? pp_sn_newer(&r->note, root, sys, r->rom, state) : NULL;
	if (newer) {
		r->has_state = 0;
		pp_startup.resume_state_kept = 1;
		pp_log_event("resume_state_skipped", "why=%s", newer);
	}
	pp_resume_sync_games(root);
	if (why || !r->has_state) pp_resume_screen_drop();
	if (why) {
		pp_log_event("resume_skipped", "why=%s ms=%llu", why, (unsigned long long)(pp_now_ms() - t0));
		return 0;
	}
	pp_startup.resume_sys = sys;
	pp_startup.resume_emu = emu;
	pp_startup.resume = 1;
	pp_log_event("resume_found", "system=%s state=%s state_size=%lld why=%s saved_at=%lld ms=%llu rom=%s", r->system,
	             r->has_state ? "game.state" : "none", r->state_size, r->why, r->saved_at,
	             (unsigned long long)(pp_now_ms() - t0), r->rom);
	return 1;
}

/* A system with no folder at all on GAMES (deleted on a computer, say) gets its own again, so that it is clear where games
 * go. A games card's are gamescard.h's. */
static void folders_make(const char *root, const struct pp_roms *roms, const struct pp_system *only)
{
	char path[512];
	int made = 0;
	if (pp_gc_in_use()) return;
	for (int i = 0; i < pp_system_count; i++) {
		if (roms->there & 1u << i || (only && only != &pp_systems[i])) continue;
		if (!made) ensure_dir(root, "Roms");
		snprintf(path, sizeof path, "%s/Roms/%s", root, pp_systems[i].folder);
		made += mkdir(path, 0755) == 0;
	}
	if (made) pp_log_event("folders_created", "count=%d", made);
}

/* The folders after a card's change, or after the rename. */
static void roms_now(const char *root, struct pp_roms *roms)
{
	if (pp_roms_read(root, NULL, roms) != 0) pp_log("cannot read Roms: %s", strerror(errno));
	if (roms->renames) pp_rename_cuts(root);
	folders_make(root, roms, NULL);
	atomic_store(&pp_startup.rename_due, pp_rename_due(root, roms));
}

/* The card job asked for, if any. On the worker, never under g_m. */
static void card_job(const char *root)
{
	struct pp_card_done d;
	memset(&d, 0, sizeof d);
	pthread_mutex_lock(&g_m);
	d.job = g_card_job;
	pthread_mutex_unlock(&g_m);
	if (d.job == CARD_JOB_NONE) return;
	const uint64_t t0 = pp_now_ms();
	if (d.job == CARD_JOB_REJOIN) d.rc = pp_gc_rejoin(root);
	else if (d.job == CARD_JOB_PARK) d.rc = pp_gc_park(root);
	else if (d.job == CARD_JOB_RENAME) {
		pp_rename_run(root);
		d.news.change = GC_C_FILES;
		roms_now(root, &d.roms);
		atomic_store(&pp_startup.rename_due, 0);
		pp_gc_sync(root);
	}
	else {
		const int on = d.job == CARD_JOB_ON;
		if (d.job == CARD_JOB_SETTLE || on != pp_gc_in_use()) pp_netapps_card_stop();
		if (d.job == CARD_JOB_SETTLE) pp_gc_settle(root, &d.news);
		else pp_gc_use(root, on, &d.news);
		if (d.news.change != GC_C_NONE) {
			roms_now(root, &d.roms);
			pp_gc_sync(root);
		}
		pp_log_event("games_card_change", "change=%d notice=%d systems=%x ms=%llu", d.news.change, d.news.notice, d.roms.systems,
		             (unsigned long long)(pp_now_ms() - t0));
	}
	pthread_mutex_lock(&g_m);
	if (d.job == CARD_JOB_PARK || d.job == CARD_JOB_SETTLE) g_parked = d.job == CARD_JOB_PARK && d.rc == 0;
	g_card = d;
	g_card_ended = 1;
	g_card_job = CARD_JOB_NONE;
	pthread_cond_broadcast(&g_done_cv);
	pthread_mutex_unlock(&g_m);
	wake_ui();
}

/* The start's: before the UI may open or start anything on the card. The UI ends the hold (main.c gc_tick). */
static void card_start(const char *root)
{
	struct pp_gc_news news;
	pp_netapps_hold();
	pp_netapps_card_stop();
	pp_gc_start(root, &news);
	pp_startup.card_notice = news.notice;
	pp_startup.card_held = 1;
}

/* Under g_m: something for the worker's next pass (a write asked for, a reset, a list or count not held back, the
 * menu's finish). */
static int due_locked(void)
{
	if (g_flush_wanted || g_settings_dirty || g_copy_wanted || g_kfile_why || g_hk_wanted || g_sync_wanted ||
	    g_psplog_wanted || g_diag_wanted || g_phold_wanted || g_port_log[0])
		return 1;
	if (g_reset_seq != g_reset_done || g_card_job != CARD_JOB_NONE) return 1;
	if (g_note_wanted && !g_paused && !g_parked) return 1;
	const int held = holding();
	if (g_qlen && !g_paused && !g_parked && (!held || g_queue[0]->wanted)) return 1;
	if (g_ncount && !g_paused && !g_parked && !held) return 1;
	return g_finish_seq != g_finish_done;
}

int pp_worker_idle(void)
{
	pthread_mutex_lock(&g_m);
	const int idle = !g_pass && !due_locked();
	pthread_mutex_unlock(&g_m);
	return idle;
}

static void *worker_main(void *arg)
{
	static struct pp_roms found; /* pp_startup's changes on the menu's thread */
	(void)arg;
	const char *root = pp_games_root();
	struct pp_settings set;
	pp_settings_defaults(&set);
	pp_log_event("worker_start", NULL);

	uint64_t t0 = pp_now_ms();
	if (pp_mount_games(root) != 0) {
		atomic_store(&pp_startup.card, CARD_MOUNT_FAILED);
		pp_log_event("games_mount_failed", "ms=%llu", (unsigned long long)(pp_now_ms() - t0));
		atomic_store(&pp_startup.systems_ready, 1);
		wake_ui();
		hardware_setup();
		for (;;) pause();
	}
	pp_log_event("games_mounted", "ms=%llu", (unsigned long long)(pp_now_ms() - t0));
	atomic_store(&pp_startup.card, CARD_READY);
	/* Resume into game: the screen picture's read starts as soon as the marker can be seen, before the settings and
	 * the marker's checks (dropped below unless the marker is valid and "Resume game" is on). */
	{
		char marker[600], screen[600];
		snprintf(marker, sizeof marker, "%s/" PP_RESUME_MARKER, root);
		snprintf(screen, sizeof screen, "%s/" PP_RESUME_SCREEN, root);
		int sfd = access(marker, F_OK) == 0 ? open(screen, O_RDONLY | O_CLOEXEC) : -1;
		if (sfd >= 0) resume_screen_start(sfd); /* never waited for (main.c run_game) */
	}

	ensure_dir(root, "PaperPlane");
	ensure_dir(root, "PaperPlane/logs");
	ensure_dir(root, "Bios");
	ensure_append_config(root);
	/* RetroArch's settings saved on GAMES: known now, so that a launch reads nothing for it. */
	{
		char cfg[600];
		pp_ra_saved_cfg_path(cfg, sizeof cfg);
		atomic_store(&pp_startup.ra_saved, access(cfg, F_OK) == 0);
	}

	uint64_t t_set = pp_now_ms();
	int read = load_settings(root, &set);
	if (!pp_theme_is_builtin(set.theme)) pp_tdir_saved(set.theme); /* a community theme: its source there or not */
	pp_startup.theme_saved = (read & PP_READ_THEME) != 0;
	pp_startup.language_saved = (read & PP_READ_LANGUAGE) != 0;
	/* The language's catalogue before the first screen with text (lang.h): English reads nothing. */
	if (set.language != PP_LANG_EN) pp_lang_use(set.language); /* unreadable: English, the setting kept */
	/* The chosen font's file mapped before the first screen with text (cellfont.h): Classic opens nothing. */
	if (pp_settings_body_font(&set) != PP_FONT_CLASSIC) pp_cellfont_open(pp_settings_body_font(&set)); /* missing or refused: Classic, the setting kept */
	pp_side_switch_settings(&set); /* before the light: night mode has its own */
	pp_brightness_set(pp_settings_light(&set));
	pp_startup.settings = set;
	/* Before a game resumed at power-on can start, so that a crash in it is logged too. */
	if (pp_settings_diag_on(&set)) pp_diag_apply(root, 1, 0);
	/* A games card's folders are over GAMES's before anything reads or launches a game. A resume has to see them; without
	 * one the settings go first, and the UI starts nothing on the card until games_ready. */
	struct timespec look0, look1;
	clock_gettime(CLOCK_MONOTONIC, &look0);
	int games_card = pp_gc_expected(root);
	clock_gettime(CLOCK_MONOTONIC, &look1);
	if (pp_testlog)
		pp_log_event("games_card_look", "expected=%d us=%lld", games_card,
		             (look1.tv_sec - look0.tv_sec) * 1000000LL + (look1.tv_nsec - look0.tv_nsec) / 1000);
	if (games_card && set.resume_game && resume_marker(root)) {
		card_start(root);
		games_card = 0;
	}
	/* Resume into game: the game's sound and governors before the UI thread sees the settings and launches it. */
	int resume = set.resume_game && resume_check(root);
	if (!resume) pp_resume_screen_drop();
	if (resume) {
		hardware_setup();
		pp_volume_set(set.volume);
		if (pp_cap.gpu_modules) pp_gpu_module_start();
	}
	atomic_store(&pp_startup.games_ready, !games_card);
	atomic_store(&pp_startup.settings_ready, 1);
	/* The media helper: GAMES/PaperPlane/dev/pp-media with pp_dev=1 if it is there, else the
	 * root's. One stat, only with pp_dev. */
	{
		struct stat st;
		snprintf(pp_startup.media_helper, sizeof pp_startup.media_helper, "%s/PaperPlane/dev/pp-media", root);
		if (!pp_startup.dev || stat(pp_startup.media_helper, &st) != 0)
			snprintf(pp_startup.media_helper, sizeof pp_startup.media_helper, "%s",
			         pp_env("PP_MEDIA_HELPER", "/frontend/paperplane/pp-media"));
		atomic_store(&pp_startup.media_helper_ready, 1);
	}
	pp_log_event("settings_loaded", "ms=%llu volume=%d brightness=%d screen_off_s=%d sleep_after_s=%d sleep_poweroff_s=%d power_button=%s game_video=%d game_video_audio=%d theme=%s background=%s accent=%s clock=%s time_zone=%s text_size=%s resume_game=%d game_switcher=%d font=%s",
	             (unsigned long long)(pp_now_ms() - t_set), set.volume, set.brightness, set.screen_off_s,
	             set.sleep_after_s, set.sleep_poweroff_s, set.power_button == PWR_OFF_NOW ? "off" : "ask",
	             set.game_video, set.game_video_audio, set.theme,
	             set.background >= 0 ? pp_palettes[set.background].key : "theme", set.accent >= 0 ? pp_accents[set.accent].key : "theme",
	             set.clock == CLOCK_12 ? "12" : set.clock == CLOCK_OFF ? "off" : "24",
	             pp_zones[set.time_zone].id, set.text_size ? "large" : "normal", set.resume_game,
	             set.game_switcher, set.font >= 0 ? pp_font_infos[set.font].word : "theme");
	pp_log_event("ra_config", "saved=%d", atomic_load(&pp_startup.ra_saved));
	wake_ui();
	if (games_card) {
		card_start(root);
		atomic_store(&pp_startup.games_ready, 1);
	}

	/* Resume into game: the rest of the start waits for the game's end (pp_worker_resume_over). */
	if (resume) {
		pthread_mutex_lock(&g_m);
		while (!g_resume_over) {
			if (g_card_job == CARD_JOB_REJOIN) { /* the resumed game's card is back */
				pthread_mutex_unlock(&g_m);
				card_job(root);
				pthread_mutex_lock(&g_m);
				continue;
			}
			pthread_cond_wait(&g_cv, &g_m);
		}
		int scan = g_resume_scan, remove_state = g_resume_remove;
		pthread_mutex_unlock(&g_m);
		if (remove_state && !pp_startup.resume_state_kept) {
			char state[600];
			snprintf(state, sizeof state, "%s/" PP_RESUME_STATE, root);
			if (remove_state == PP_RESUME_KEEP) pp_worker_keep_resume_state(root, pp_startup.resume_sys, pp_startup.resume_emu, pp_startup.resume_game.rom);
			else if (unlink(state) == 0) pp_log_event("resume_state_removed", NULL);
		}
		if (!scan) goto loop; /* the menu powers off now: its log and settings only */
	}

	/* A theme with a pack: the systems' lists wait for its home view's first pictures (pp_worker_art_in; released at
	 * once where the home view is not the pack's own). Single system mode has no home view. */
	const struct pp_system *focus = pp_focus_system(&set);
	if (!pp_theme_is_hangar(set.theme) && !focus) {
		pthread_mutex_lock(&g_m);
		g_hold = 1;
		g_hold_t0 = pp_now_ms();
		pthread_mutex_unlock(&g_m);
	}
#ifdef PP_HOST
	const char *gate = getenv("PP_FAKE_SYSTEMS_GATE"); /* host tests: a slow scan, done once the script makes this file */
	while (gate && access(gate, F_OK) != 0) usleep(5000);
#endif
	/* Which systems have anything to show. Reads only as far as the first game in each. */
	t0 = pp_now_ms();
	struct pp_roms *roms = &pp_startup.roms;
	clock_gettime(CLOCK_MONOTONIC, &look0);
	if (pp_roms_read(root, focus, roms) != 0 && errno != ENOENT) pp_log("cannot read Roms: %s", strerror(errno));
	clock_gettime(CLOCK_MONOTONIC, &look1);
	if (pp_testlog)
		pp_log_event("roms_read", "folders=%d systems=%x there=%x renames=%x us=%lld", roms->n, roms->systems, roms->there, roms->renames,
		             (look1.tv_sec - look0.tv_sec) * 1000000LL + (look1.tv_nsec - look0.tv_nsec) / 1000);
	if (roms->renames) pp_rename_cuts(root);
	found = *roms;
	if (focus) pp_startup.systems[pp_startup.n_systems++] = pp_dir_new_system(roms, focus); /* games or not */
	for (int i = 0; !focus && i < pp_system_count && pp_startup.n_systems < PP_MAX_SYSTEMS; i++)
		if (roms->systems & 1u << i) pp_startup.systems[pp_startup.n_systems++] = pp_dir_new_system(roms, &pp_systems[i]);
	for (int i = 0; i < pp_startup.n_systems; i++)
		if (!strcmp(pp_startup.systems[i]->sys->key, "PICO8")) pp_pico8_check(); /* its name on the home screen */
	pthread_mutex_lock(&g_m);
	if (g_hold) g_hold_until = pp_now_ms() + ART_HOLD_MS;
	pthread_mutex_unlock(&g_m);
	atomic_store(&pp_startup.systems_ready, 1);
	pp_log_event("systems_ready", "count=%d ms=%llu%s%s", pp_startup.n_systems, (unsigned long long)(pp_now_ms() - t0),
	             focus ? " focus=" : "", focus ? focus->key : "");
	wake_ui();

	folders_make(root, roms, focus);
	ensure_dir(root, "Saves");
	ensure_dir(root, "States");
	for (int i = 0; i < pp_system_count; i++) {
		const char *folder = pp_system_bios_folder(&pp_systems[i]);
		char rel[64];
		if (folder && snprintf(rel, sizeof rel, "Bios/%s", folder) < (int)sizeof rel) ensure_dir(root, rel);
	}

	pp_gc_remember(root);
	if (pp_gc_in_use()) pp_gc_sync(root); /* the folders made on it: pulled from here on it needs no repair */

	for (int i = 0; i < pp_startup.n_systems; i++) queue_background(pp_startup.systems[i]);
	atomic_store(&pp_startup.systems_queued, 1);

	/* The volume after the audio path: the codec resets it when the path changes (platform.h). Done before the
	 * game on a resume. */
	if (!resume) {
		hardware_setup();
		pp_volume_set(set.volume);
	}
	atomic_store(&pp_startup.audio_ready, 1);
	/* The GPU's module, on a device whose fact names one (PP_GPU_MODULES, device_facts.h), on a
	 * thread of its own (platform.h): after the list and the sound set-up, so neither waits for it;
	 * a launch waits for it. */
	if (pp_cap.gpu_modules && !resume) pp_gpu_module_start();
	/* The read-ahead for the first game (readahead.h), on a device whose fact says so
	 * (PP_CAP_READAHEAD): its thread waits for the GPU's module and for the lists below (this
	 * thread's first wait) before it reads anything. */
	if (pp_cap.readahead && !resume) pp_readahead_start(); /* after a resumed game its files are read already */

loop:;
	/* Log rotation (pp_log_prune), once per boot, after a flush has written this boot's file. Not
	 * while a game starts or runs (paused) and not in the menu's exit (a finish pending): the
	 * next flush does it, or the next boot. */
	int pruned = 0, kfile_started = 0, rename_asked = 0;
	for (;;) {
		int do_flush, do_save, do_copy, crashed, do_reset, quiet;
		unsigned reset;
		struct pp_settings set_copy;
		unsigned finish;
		char ra[256];
		struct pp_dir *d = NULL, *count = NULL;

		pthread_mutex_lock(&g_m);
		g_pass = 0;
		for (;;) {
			if (due_locked()) break;
			if (g_hold) { /* as due_locked found it: the lists wait for the carousel's pictures, the read-ahead too */
				struct timespec ts;
				uint64_t now = pp_now_ms();
				deadline(&ts, g_hold_until > now ? (int)(g_hold_until - now) : ART_HOLD_MS);
				pthread_cond_timedwait(&g_cv, &g_m, &ts);
				continue;
			}
			if (pp_cap.readahead) pp_readahead_card(0); /* nothing of the menu's on the card now */
			pthread_cond_wait(&g_cv, &g_m);
		}
		g_pass = 1;
#ifdef PP_HOST
		const char *hold = getenv("PP_FAKE_WORKER_HOLD"); /* host tests: nothing is taken from the queue while this file is there */
		while (hold && access(hold, F_OK) == 0) {
			pthread_mutex_unlock(&g_m);
			usleep(1000);
			pthread_mutex_lock(&g_m);
		}
#endif
		if (pp_cap.readahead) pp_readahead_card(1);
		do_flush = g_flush_wanted; g_flush_wanted = 0;
		do_save = g_settings_dirty; g_settings_dirty = 0;
		do_copy = g_copy_wanted; g_copy_wanted = 0;
		const char *kfile_why = g_kfile_why; g_kfile_why = NULL;
		/* The first kernel checkpoint waits for the log's first flush, so it never competes with the lists. */
		if (do_flush && !kfile_started && pp_diag_or_test()) {
			kfile_started = 1;
			if (!kfile_why) kfile_why = "start";
		}
		int do_psplog = g_psplog_wanted; g_psplog_wanted = 0;
		char port_log[sizeof g_port_log];
		memcpy(port_log, g_port_log, sizeof port_log); g_port_log[0] = 0;
		int do_diag = g_diag_wanted, diag_value = g_diag_value;
		g_diag_wanted = 0;
		int do_phold = g_phold_wanted, phold_on = g_phold_on;
		g_phold_wanted = 0;
		int do_sync = g_sync_wanted; g_sync_wanted = 0;
		int do_hk = g_hk_wanted, hk_right = g_hk_right;
		g_hk_wanted = 0;
		set_copy = g_set; crashed = g_ra_crashed;
		memcpy(ra, g_ra_log, sizeof ra);
		finish = g_finish_seq;
		reset = g_reset_seq;
		do_reset = reset != g_reset_done;
		quiet = !g_paused && finish == g_finish_done;
		const int may_read = !g_paused && !g_parked && g_card_job == CARD_JOB_NONE;
		const int do_note = g_note_wanted && may_read;
		if (do_note) g_note_wanted = 0;
		if (g_qlen && may_read && !do_flush && !do_save && !do_copy && !do_reset && (!holding() || g_queue[0]->wanted)) {
			d = g_queue[0];
			memmove(g_queue, g_queue + 1, (size_t)(--g_qlen) * sizeof *g_queue);
		} else if (g_ncount && !g_qlen && may_read && !holding() && !do_flush && !do_save && !do_copy && !do_reset) {
			count = g_count[0];
			memmove(g_count, g_count + 1, (size_t)(--g_ncount) * sizeof *g_count);
		}
		pthread_mutex_unlock(&g_m);

		if (do_phold) pp_power_hold_apply(phold_on);
		if (do_save) save_settings(root, &set_copy);
		if (do_copy) copy_ra_log(root, ra, crashed);
		if (do_diag) {
			pp_diag_apply(root, diag_value, 1);
			if (diag_value) pp_kfile_checkpoint(root, "on", 1, 0);
		}
		if (do_psplog) {
			char psp[600];
			snprintf(psp, sizeof psp, "%s/PaperPlane/logs/ppsspp.txt", root);
			pp_diag_game_log(root, psp, "ppsspp");
		}
		if (port_log[0]) {
			char name[300];
			pp_ports_log_name(port_log, name, sizeof name);
			pp_diag_port_log(root, name);
		}
		if (kfile_why) pp_kfile_checkpoint(root, kfile_why, 1, 0);
		/* The buttons the device lacks are not asked here (the input list is the menu thread's): NULL, every one. */
		if (do_hk & 2) pp_hk_sync(1, 0, NULL, hk_right);
		if (do_hk & 1) pp_hk_sync(0, 0, NULL, hk_right);
		if (do_flush && pp_log_flush_to_card(root) == 0 && !pruned && quiet) {
			pp_log_prune(root);
			pruned = 1;
		}
		if (do_note) pp_recent_fill_notes(root, pp_gc_card(), note_stop);
		/* Last in the pass: what the steps above wrote is on the card with the game's files. */
		if (do_sync) sync_games(root);
		card_job(root);
		if (d) do_scan(d);
		if (count) do_count(count);
		if (!rename_asked && quiet && lists_read()) {
			rename_asked = 1;
			atomic_store(&pp_startup.rename_due, pp_rename_due(root, &found));
			if (atomic_load(&pp_startup.rename_due)) wake_ui();
		}
		if (do_reset) {
			int r = reset_retroarch();
			pthread_mutex_lock(&g_m);
			g_reset_result = r;
			g_reset_done = reset;
			pthread_cond_broadcast(&g_done_cv);
			pthread_mutex_unlock(&g_m);
		}

		pthread_mutex_lock(&g_m);
		if (!do_flush && !do_save && !do_copy && !d && !count) { /* nothing was due */ }
		if (finish != g_finish_done && !g_flush_wanted && !g_settings_dirty && !g_copy_wanted && !g_hk_wanted &&
		    !g_kfile_why && !g_port_log[0]) {
			g_finish_done = finish;
			pthread_cond_broadcast(&g_done_cv);
		}
		pthread_mutex_unlock(&g_m);
	}
	return NULL;
}

void pp_worker_start(int wake_fd)
{
	pthread_once(&g_clock_once, init_done_clock);
	pthread_t t;
	pthread_attr_t a;
	g_wake_fd = wake_fd;
	pthread_attr_init(&a);
	pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
	pthread_attr_setstacksize(&a, 256 * 1024);
	if (pthread_create(&t, &a, worker_main, NULL) != 0) {
		pp_log("cannot start the worker thread");
		atomic_store(&pp_startup.card, CARD_MOUNT_FAILED);
		atomic_store(&pp_startup.systems_ready, 1);
		wake_ui();
	}
	pthread_attr_destroy(&a);
}
