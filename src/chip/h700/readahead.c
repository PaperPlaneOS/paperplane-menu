/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: read-ahead for the first game after a boot (readahead.h), run on the H700 only (the device's fact
 * PP_CAP_READAHEAD).
 *
 * Why: the first launch after a boot reads its programs from the card, about 2 s more than a later launch.
 * Those files are read here first,
 * from as soon as the GPU's module is loaded: RetroArch, the loader, the libraries it loads, Mesa's GBM backend,
 * RetroArch's settings files and ALSA's configuration (make_list). No
 * core: the menu keeps no last game between boots.
 *
 * How:
 * - pread() of PP_RA_CHUNK bytes at a time with POSIX_FADV_RANDOM: Linux 7.2 then reads exactly the piece asked for,
 *   so a stop leaves at most one read-ahead piece in the card's queue. readahead(2) and POSIX_FADV_WILLNEED would start
 *   the I/O and return, with no way to keep one piece in flight or to time it.
 * - The thread runs at nice 19 in the idle I/O class (ioprio_set on its own thread; no capability needed). The card's
 *   queue has one hardware queue, so its scheduler is mq-deadline unless the image changes it (PaperPlane does not),
 *   which holds idle-class requests back while a best-effort one waits, for up to 10 s; kyber and none ignore the
 *   class, so the end line logs the scheduler (sched=).
 * - It writes nothing and pins nothing: the pages are ordinary clean page cache. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#endif

#include "condclock.h"
#include "device_facts.h"
#include "platform.h"
#include "readahead.h"
#include "testlog.h"
#include "kernel_h700_mainline.h" /* this chip's own facts (chip.h: its sources only) */

/* No fixed wait after the first frame, nor after a wake: it starts once the sound set-up and the GPU
 * module's load are over and the worker's start-up reads have ended. Keys do not hold it. It waits
 * only while the menu's own card work runs (the worker's game lists, log writes and settings saves;
 * Files' jobs) or the menu reads covers (a Shelf's screen's, the home's carts' labels), and goes on
 * as soon as that ends, with no quiet time after it; pack pictures and clips never hold it. */
/* One piece: 128 KiB, the kernel's default read-ahead window (VM_READAHEAD_PAGES), about 5 ms at
 * the card's 24-25 MB/s. */
#ifndef PP_RA_CHUNK
#define PP_RA_CHUNK (128 * 1024)
#endif
#define RA_FILES 32

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cond = PTHREAD_COND_INITIALIZER;
static pthread_once_t g_once = PTHREAD_ONCE_INIT;
static int g_thread;
static const char *g_stop;                 /* why it stopped: "launch", "exit" */
static int g_card_busy = 1;                 /* the worker is busy until it first waits */
static int g_files_busy;                    /* Files' thread is on a job (files_screen.c) */
static int g_covers_busy;                   /* a Shelf reads the covers its screen shows (ui.c) */
static int g_labels_busy;                   /* the home row's carts' labels are read (covers.c) */
static int g_asleep, g_sleeps;              /* a sleep holds it; sleeps begun this boot */
static int g_sleeps_seen;                   /* sleeps the thread has accounted for (under g_lock) */
static long long g_bytes;                   /* read so far (the thread's own) */
static int g_pauses;                        /* holds after the start, and their total (the thread's own) */
static uint64_t g_paused_ms;
/* A launch's start (pp_readahead_launch_begins) and the stop at its hand-over, menu clock, 0 when
 * none; the bytes read when the thread first saw the start (-1 before), all under g_lock. */
static uint64_t g_launch_at, g_stop_at;
static long long g_launch_bytes0 = -1;

static struct { char path[600]; long long size; dev_t dev; ino_t ino; } g_files[RA_FILES];
static int g_nfiles;
static char g_buf[PP_RA_CHUNK];

static void cond_init(void) { pp_cond_init_clock(&g_cond); }

/* ms after the menu's first frame (menu clock), or -1 before it is known. */
static long long since_first_frame(uint64_t t)
{
	uint64_t ff = pp_h700_first_frame_ms();
	return ff ? (long long)(t - ff) : -1;
}

static uint64_t now_us(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

/* ---- what the menu tells it ---- */

void pp_readahead_card(int busy)
{
	pthread_once(&g_once, cond_init);
	pthread_mutex_lock(&g_lock);
	if (g_card_busy && !busy) pthread_cond_broadcast(&g_cond); /* on at once: no quiet time */
	g_card_busy = busy != 0;
	pthread_mutex_unlock(&g_lock);
}

void pp_readahead_files(int busy)
{
	pthread_once(&g_once, cond_init);
	pthread_mutex_lock(&g_lock);
	if (g_files_busy && !busy) pthread_cond_broadcast(&g_cond);
	g_files_busy = busy != 0;
	pthread_mutex_unlock(&g_lock);
}

void pp_readahead_covers(int busy)
{
	pthread_once(&g_once, cond_init);
	pthread_mutex_lock(&g_lock);
	if (g_covers_busy && !busy) pthread_cond_broadcast(&g_cond);
	g_covers_busy = busy != 0;
	pthread_mutex_unlock(&g_lock);
}

void pp_readahead_labels(int busy)
{
	pthread_once(&g_once, cond_init);
	pthread_mutex_lock(&g_lock);
	if (g_labels_busy && !busy) pthread_cond_broadcast(&g_cond);
	g_labels_busy = busy != 0;
	pthread_mutex_unlock(&g_lock);
}

void pp_readahead_launch_begins(void)
{
	pthread_once(&g_once, cond_init);
	pthread_mutex_lock(&g_lock);
	if (!g_stop) { /* a launch that gave up before its hand-over (no core) left an older start: this one counts */
		g_launch_at = pp_now_ms();
		g_launch_bytes0 = -1;
	}
	pthread_mutex_unlock(&g_lock);
}

void pp_readahead_stop(const char *why)
{
	pthread_once(&g_once, cond_init);
	pthread_mutex_lock(&g_lock);
	if (!g_stop) {
		g_stop = why;
		g_stop_at = pp_now_ms();
	}
	pthread_cond_broadcast(&g_cond);
	pthread_mutex_unlock(&g_lock);
}

/* The end line's last two keys: from a launch's start to its hand-over (launch_wait_ms) and what was
 * read in that time (launch_wait_bytes, to within the one piece in flight at the start), or "-" for
 * both when it did not end at a launch, or when it ended before one. bytes: what the thread read. */
static void launch_keys(char *out, size_t len, const char *stop, long long bytes)
{
	pthread_mutex_lock(&g_lock);
	uint64_t at = g_launch_at, stop_at = g_stop_at;
	long long b0 = g_launch_bytes0;
	pthread_mutex_unlock(&g_lock);
	if (stop && !strcmp(stop, "launch") && at && stop_at >= at)
		snprintf(out, len, "launch_wait_ms=%llu launch_wait_bytes=%lld", (unsigned long long)(stop_at - at),
		         b0 >= 0 && bytes >= b0 ? bytes - b0 : 0);
	else
		snprintf(out, len, "launch_wait_ms=- launch_wait_bytes=-");
}

void pp_readahead_sleep(int asleep)
{
	pthread_once(&g_once, cond_init);
	pthread_mutex_lock(&g_lock);
	if (asleep && !g_asleep) g_sleeps++;
	g_asleep = asleep != 0;
	pthread_cond_broadcast(&g_cond);
	pthread_mutex_unlock(&g_lock);
}

/* ---- the thread ---- */

/* With g_lock held: NULL when it may read now, else what holds it ("sleep", "card" for the worker's reads, "files" for
 * Files' jobs, "covers" for the covers a Shelf's screen shows, "labels" for the home's carts' labels, or "boot" before
 * the first frame's time is known) and in *until when to look again (0: when told). Keys, pack pictures and clips never
 * hold it, and nothing waits a fixed time after the first frame, a wake or the menu's card work (readahead.h). */
static const char *held(uint64_t now, uint64_t *until)
{
	*until = 0;
	if (g_asleep) return "sleep";
	if (g_card_busy) return "card";
	if (g_files_busy) return "files";
	if (g_covers_busy) return "covers";
	if (g_labels_busy) return "labels";
	/* Never before the first frame: the worker starts the thread after it anyway (main.c). */
	if (!pp_h700_first_frame_ms()) { *until = now + 50; return "boot"; }
	return NULL;
}

/* Waits until it may read. NULL then, or why it was stopped. With log (once started): a pause line
 * when it has to wait, and a resume line after; a restart line instead when a sleep came in the
 * wait (*restarts counts those, for the end line, with or without the lines). The three lines only
 * on a test boot or with Diagnostic logs on (testlog.h pp_diag_or_test; kernel_h700_mainline.h). */
static const char *wait_turn(int log, int *restarts)
{
	const char *paused = NULL, *stop;
	uint64_t t0 = 0;
	pthread_mutex_lock(&g_lock);
	for (;;) {
		if (g_launch_at && g_launch_bytes0 < 0) g_launch_bytes0 = g_bytes; /* a launch has begun: read from here on */
		uint64_t now = pp_now_ms(), until = 0;
		const char *r = g_stop ? NULL : held(now, &until);
		if (g_stop || !r) break;
		if (log && !paused) {
			paused = r;
			t0 = now;
			pthread_mutex_unlock(&g_lock);
			if (pp_diag_or_test()) pp_log_event("readahead", "pause reason=%s", r);
			pthread_mutex_lock(&g_lock);
			continue; /* asked again: it may have changed while the line went out */
		}
		if (until) {
			struct timespec ts;
			pp_cond_deadline(&ts, (int)(until - now));
			pthread_cond_timedwait(&g_cond, &g_lock, &ts);
		} else {
			pthread_cond_wait(&g_cond, &g_lock);
		}
	}
	stop = g_stop;
	int slept = g_sleeps - g_sleeps_seen; /* also one begun while a piece was being read */
	g_sleeps_seen = g_sleeps;
	pthread_mutex_unlock(&g_lock);
	if (paused) { /* for the end line, with or without the pause lines */
		g_pauses++;
		g_paused_ms += pp_now_ms() - t0;
	}
	if (log && !stop && slept) {
		(*restarts)++;
		if (pp_diag_or_test())
			pp_log_event("readahead", "restart after=sleep sleeps=%d bytes_before=%lld paused_ms=%llu", slept, g_bytes,
			             (unsigned long long)(paused ? pp_now_ms() - t0 : 0));
	} else if (paused && !stop && pp_diag_or_test()) {
		pp_log_event("readahead", "resume reason=%s paused_ms=%llu", paused, (unsigned long long)(pp_now_ms() - t0));
	}
	return stop;
}

static void add(const char *path, int *missing)
{
	struct stat st;
	if (g_nfiles == RA_FILES) return;
	if (stat(path, &st) < 0 || !S_ISREG(st.st_mode)) {
		(*missing)++;
		pp_log_event("readahead", "skip path='%s' error=%s", path, errno ? strerror(errno) : "not a file");
		return;
	}
	for (int i = 0; i < g_nfiles; i++)
		if (g_files[i].dev == st.st_dev && g_files[i].ino == st.st_ino) return; /* a second name */
	snprintf(g_files[g_nfiles].path, sizeof g_files[0].path, "%s", path);
	g_files[g_nfiles].size = (long long)st.st_size;
	g_files[g_nfiles].dev = st.st_dev;
	g_files[g_nfiles].ino = st.st_ino;
	g_nfiles++;
}

/* The list, in the order a launch reads it. PP_READAHEAD_ROOT (tests) goes in front of the image's
 * own paths. */
static void make_list(int *missing)
{
	static const char *const before[] = {
		/* the loader, then RetroArch's DT_NEEDED in its order */
		"ld-linux-aarch64.so.1", "libasound.so.2", "libgbm.so.1", "libdrm.so.2", "libGLESv2.so.2", "libEGL.so.1",
		/* glvnd's dispatch and Mesa's EGL vendor library (Mesa is built with glvnd: libEGL.so.1 and
		 * libGLESv2.so.2 are glvnd's and load these) */
		"libGLdispatch.so.0", "libEGL_mesa.so.0",
		"libstdc++.so.6", "libm.so.6", "libmvec.so.1", "libgcc_s.so.1", "libc.so.6",
	};
	static const char *const after[] = { "libz.so.1", "gbm/dri_gbm.so" };
	const char *root = pp_env("PP_READAHEAD_ROOT", "");
	char lib[300], path[600];
	errno = 0;
	snprintf(lib, sizeof lib, "%s/usr/lib/aarch64-linux-gnu", root);
	add(pp_env("PP_RETROARCH", "/frontend/paperplane/retroarch"), missing);
	for (size_t i = 0; i < sizeof before / sizeof before[0]; i++) {
		snprintf(path, sizeof path, "%s/%s", lib, before[i]);
		errno = 0;
		add(path, missing);
	}
	/* Mesa's libgallium-<version>.so, the one name with a version in it: as the folder has it. */
	DIR *d = opendir(lib);
	int gallium = 0;
	for (struct dirent *e; d && (e = readdir(d));) {
		size_t n = strlen(e->d_name);
		if (strncmp(e->d_name, "libgallium-", 11) || n < 14 || strcmp(e->d_name + n - 3, ".so")) continue;
		snprintf(path, sizeof path, "%s/%s", lib, e->d_name);
		errno = 0;
		add(path, missing);
		gallium++;
	}
	if (d) closedir(d);
	if (!gallium) {
		(*missing)++;
		pp_log_event("readahead", "skip path='%s/libgallium-*.so' error=not found", lib);
	}
	for (size_t i = 0; i < sizeof after / sizeof after[0]; i++) {
		snprintf(path, sizeof path, "%s/%s", lib, after[i]);
		errno = 0;
		add(path, missing);
	}
	const char *cfgs[] = { pp_env("PP_RETROARCH_CFG", "/frontend/paperplane/retroarch.cfg"),
		                   pp_env("PP_RETROARCH_PROTECTED", "/frontend/paperplane/retroarch-protected.cfg") };
	for (size_t i = 0; i < 2; i++) { errno = 0; add(cfgs[i], missing); }
	snprintf(path, sizeof path, "%s/etc/asound.conf", root);
	errno = 0;
	add(path, missing);
	snprintf(path, sizeof path, "%s/usr/share/alsa/alsa.conf", root);
	errno = 0;
	add(path, missing);
}

/* Bytes of the files already in the page cache (cachestat(2), Linux 6.5 and later; this kernel
 * has CONFIG_CACHESTAT_SYSCALL), or -1. */
static long long cached_bytes(void)
{
#if defined(__linux__) && !defined(PP_HOST)
#ifndef SYS_cachestat
#define SYS_cachestat 451 /* include/uapi/asm-generic/unistd.h, arm64's table */
#endif
	struct { uint64_t off, len; } range = { 0, 0 }; /* len 0: to the end of the file */
	struct { uint64_t nr_cache, nr_dirty, nr_writeback, nr_evicted, nr_recently_evicted; } cs;
	long long total = 0;
	long page = sysconf(_SC_PAGESIZE);
	for (int i = 0; i < g_nfiles; i++) {
		int fd = open(g_files[i].path, O_RDONLY | O_CLOEXEC);
		if (fd < 0) continue;
		memset(&cs, 0, sizeof cs);
		long r = syscall(SYS_cachestat, fd, &range, &cs, 0);
		close(fd);
		if (r < 0) return -1;
		total += (long long)cs.nr_cache * page;
	}
	return total;
#else
	return -1;
#endif
}

/* The scheduler and read_ahead_kb of the queue a file's device sits on, from sysfs (memory). */
static void queue_info(char *sched, size_t len, long *ra_kb)
{
	snprintf(sched, len, "-");
	*ra_kb = -1;
#if defined(__linux__) && !defined(PP_HOST)
	if (!g_nfiles) return;
	for (int up = 0; up < 2; up++) {
		char p[128], buf[160];
		const char *rel = up ? "../" : "";
		snprintf(p, sizeof p, "/sys/dev/block/%u:%u/%squeue/scheduler", major(g_files[0].dev), minor(g_files[0].dev), rel);
		int fd = open(p, O_RDONLY | O_CLOEXEC);
		if (fd < 0) continue;
		ssize_t n = read(fd, buf, sizeof buf - 1);
		close(fd);
		if (n <= 0) continue;
		buf[n] = 0;
		buf[strcspn(buf, "\n")] = 0;
		snprintf(sched, len, "%s", buf);
		snprintf(p, sizeof p, "/sys/dev/block/%u:%u/%squeue/read_ahead_kb", major(g_files[0].dev), minor(g_files[0].dev), rel);
		fd = open(p, O_RDONLY | O_CLOEXEC);
		if (fd >= 0) {
			n = read(fd, buf, sizeof buf - 1);
			close(fd);
			if (n > 0) { buf[n] = 0; *ra_kb = strtol(buf, NULL, 10); }
		}
		return;
	}
#endif
}

/* nice 19 and the idle I/O class for this thread only. 0, or -errno each; 1 not tried (host). */
static void lower_priority(int *nice_rc, int *ioprio_rc)
{
	*nice_rc = *ioprio_rc = 1;
#if defined(__linux__) && !defined(PP_HOST)
	pid_t tid = (pid_t)syscall(SYS_gettid);
	*nice_rc = setpriority(PRIO_PROCESS, (id_t)tid, 19) < 0 ? -errno : 0;
	/* IOPRIO_WHO_PROCESS 1, who 0 = this thread, IOPRIO_CLASS_IDLE 3 << IOPRIO_CLASS_SHIFT 13
	 * (include/uapi/linux/ioprio.h) */
	*ioprio_rc = syscall(SYS_ioprio_set, 1, 0, 3 << 13) < 0 ? -errno : 0;
#endif
}

static void *ra_main(void *arg)
{
	(void)arg;
	sigset_t set; /* the main thread takes the signals; faults still reach the crash handler */
	sigfillset(&set);
	int sync_sigs[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT };
	for (size_t i = 0; i < sizeof sync_sigs / sizeof sync_sigs[0]; i++) sigdelset(&set, sync_sigs[i]);
	pthread_sigmask(SIG_BLOCK, &set, NULL);
	uint64_t t_thread = pp_now_ms();

	int nice_rc, ioprio_rc;
	lower_priority(&nice_rc, &ioprio_rc);

	/* The GPU's module: the worker started it after the sound set-up, so once it is over both are. */
	const char *stop = NULL;
	while (pp_cap.gpu_modules) { /* PP_GPU_MODULES (device_facts.h): none, nothing to wait for */
		int rc;
		uint64_t waited;
		if (strcmp(pp_gpu_module_wait(500, &rc, &waited), "timeout")) break;
		pthread_mutex_lock(&g_lock);
		stop = g_stop;
		pthread_mutex_unlock(&g_lock);
		if (stop) break;
	}
	int restarts = 0;
	if (!stop) stop = wait_turn(0, &restarts);
	if (stop) {
		char lk[80];
		launch_keys(lk, sizeof lk, stop, 0);
		pp_log_event("readahead", "end files=0 bytes=0 ms=0 read_ms=0 stopped=%s restarts=0 bytes_after_restart=- "
		             "start_ms=- end_ms=%lld pauses=0 paused_ms=0 %s", stop, since_first_frame(pp_now_ms()), lk);
		return NULL;
	}
	pthread_mutex_lock(&g_lock);
	g_sleeps_seen = g_sleeps; /* a sleep before the start is no restart */
	pthread_mutex_unlock(&g_lock);

	int missing = 0;
	make_list(&missing);
	uint64_t t0 = pp_now_ms();
	if (pp_testlog) { /* the start line and the reads made only for it (cachestat, the queue's files) */
		long long total = 0;
		for (int i = 0; i < g_nfiles; i++) total += g_files[i].size;
		char sched[160];
		long ra_kb;
		queue_info(sched, sizeof sched, &ra_kb);
		t0 = pp_now_ms();
		pp_log_event("readahead", "start files=%d bytes=%lld cached=%lld missing=%d after_first_frame_ms=%llu waited_ms=%llu "
		             "chunk=%d nice_rc=%d ioprio_rc=%d sched='%s' read_ahead_kb=%ld",
		             g_nfiles, total, cached_bytes(), missing, (unsigned long long)(t0 - pp_h700_first_frame_ms()),
		             (unsigned long long)(t0 - t_thread), PP_RA_CHUNK, nice_rc, ioprio_rc, sched, ra_kb);
	}

	int done = 0;
	long long bytes_at_restart = 0;
	uint64_t read_us = 0;
	for (int i = 0; i < g_nfiles && !stop; i++) {
		int r0 = restarts;
		stop = wait_turn(1, &restarts);
		if (restarts != r0) bytes_at_restart = g_bytes;
		if (stop) break;
		int fd = open(g_files[i].path, O_RDONLY | O_CLOEXEC);
		if (fd < 0) continue;
#ifdef __linux__
		posix_fadvise(fd, 0, 0, POSIX_FADV_RANDOM); /* exactly the pieces asked for */
#endif
		off_t off = 0;
		ssize_t n = 0;
		for (;;) {
			if (off) {
				int r0 = restarts;
				stop = wait_turn(1, &restarts);
				if (restarts != r0) bytes_at_restart = g_bytes;
				if (stop) break;
			}
			uint64_t a = now_us();
			n = pread(fd, g_buf, sizeof g_buf, off);
			read_us += now_us() - a;
			if (n < 0 && errno == EINTR) continue;
			if (n <= 0) break;
			g_bytes += n;
			off += n;
#ifdef PP_RA_TEST_DELAY_US
			usleep(PP_RA_TEST_DELAY_US); /* tests only: a card slow enough to stop in the middle */
#elif defined(PP_HOST)
			if (getenv("PP_RA_DELAY_US")) usleep((useconds_t)atoi(getenv("PP_RA_DELAY_US")));
#endif
		}
		close(fd);
		if (!stop && n == 0) done++;
	}
	char after[24];
	if (restarts) snprintf(after, sizeof after, "%lld", g_bytes - bytes_at_restart);
	else snprintf(after, sizeof after, "-");
	/* One line, always (no pp_testlog): enough to say how long it took on any boot. ms from its
	 * start to here; read_ms the reads' own time; start_ms and end_ms after the first frame;
	 * pauses and paused_ms the holds after the start (card work, Files, a Shelf's covers, a sleep's awake part);
	 * launch_wait_ms and launch_wait_bytes the launch's time from its start to the hand-over and what was read in it.
	 * All on the menu clock (CLOCK_MONOTONIC, which stops while the device sleeps). */
	uint64_t t_end = pp_now_ms();
	char lk[80];
	launch_keys(lk, sizeof lk, stop, g_bytes);
	pp_log_event("readahead", "end files=%d bytes=%lld ms=%llu read_ms=%llu stopped=%s restarts=%d bytes_after_restart=%s "
	             "start_ms=%lld end_ms=%lld pauses=%d paused_ms=%llu %s", done, g_bytes, (unsigned long long)(t_end - t0),
	             (unsigned long long)(read_us / 1000), stop ? stop : "done", restarts, after, since_first_frame(t0),
	             since_first_frame(t_end), g_pauses, (unsigned long long)g_paused_ms, lk);
	return NULL;
}

void pp_readahead_start(void)
{
	if (!pp_on_h700()) return; /* its list is the H700's files (chip.h): never another chip's, whatever the fact */
	pthread_once(&g_once, cond_init);
	pthread_mutex_lock(&g_lock);
	if (g_thread) { pthread_mutex_unlock(&g_lock); return; }
	g_thread = 1;
	pthread_mutex_unlock(&g_lock);
	pthread_t t;
	pthread_attr_t a;
	pthread_attr_init(&a);
	pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
	pthread_attr_setstacksize(&a, 64 * 1024);
	int err = pthread_create(&t, &a, ra_main, NULL);
	pthread_attr_destroy(&a);
	if (err)
		pp_log_event("readahead", "end files=0 bytes=0 ms=0 read_ms=0 stopped=thread_error_%d restarts=0 bytes_after_restart=- "
		             "start_ms=- end_ms=%lld pauses=0 paused_ms=0 launch_wait_ms=- launch_wait_bytes=-", err,
		             since_first_frame(pp_now_ms()));
}
