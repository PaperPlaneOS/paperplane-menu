/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the Linux 7.2 code every chip shares (kernel_mainline.h): the display's card by its driver's name,
 * BusyBox's modprobe, the GPU's thread, the GPU's idle wait before a sleep and the shader cache's check. Each chip's
 * own is kernel_<chip>_mainline.c. Built into the host tests too (PP_SYSFS stands in for /sys; no program is run
 * without $PP_GPU_MODPROBE). Nothing here runs before the first frame. */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#ifndef PP_HOST
#include <sys/random.h>
#include "drm_abi.h"
#endif

#include "condclock.h"
#include "platform.h"

extern char **environ;

/* ---- the display's card, by its driver's name (kernel_mainline.h) ---- */

int pp_drm_open_by_driver(const char *driver, char *seen, size_t len)
{
	int found = -1;
	size_t used = 0;
	if (len) seen[0] = 0;
#ifndef PP_HOST
	for (int i = 0; i < 8; i++) {
		char path[32], name[32];
		snprintf(path, sizeof path, "/dev/dri/card%d", i);
		int fd = open(path, O_RDWR | O_CLOEXEC);
		if (fd < 0) continue;
		struct drm_version v;
		memset(&v, 0, sizeof v);
		memset(name, 0, sizeof name);
		v.name = name;
		v.name_len = sizeof name - 1;
		if (ioctl(fd, DRM_IOCTL_VERSION, &v) < 0) snprintf(name, sizeof name, "?");
		if (used < len) {
			int n = snprintf(seen + used, len - used, "%scard%d=%s", used ? " " : "", i, name);
			if (n > 0) used += (size_t)n < len - used ? (size_t)n : len - used - 1;
		}
		if (found < 0 && driver && !strcmp(name, driver)) { found = fd; continue; }
		close(fd);
	}
#else
	(void)driver;
	(void)used;
#endif
	if (found < 0) errno = ENODEV;
	return found;
}

/* ---- BusyBox's modprobe (kernel_mainline.h) ---- */

/* prog modprobe <module>, or prog modprobe -a <module>... for more than one (in order, every one tried), its output
 * in out. The exit status, 128 + a signal, or -errno if it could not be started. */
#define MODPROBE_MAX 8
static int modprobe_exec(const char *prog, const char *const *modules, int n, char *out, size_t len)
{
	if (n < 1 || n > MODPROBE_MAX) return -EINVAL;
	if (len) out[0] = 0;
	int p[2];
	if (pipe(p) < 0) return -errno;
	fcntl(p[0], F_SETFD, FD_CLOEXEC);
	fcntl(p[1], F_SETFD, FD_CLOEXEC);
	posix_spawn_file_actions_t fa;
	posix_spawn_file_actions_init(&fa);
	posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
	posix_spawn_file_actions_adddup2(&fa, p[1], 1);
	posix_spawn_file_actions_adddup2(&fa, p[1], 2);
	/* The calling thread may block signals and the menu ignores SIGPIPE: the child gets neither. */
	posix_spawnattr_t at;
	posix_spawnattr_init(&at);
	sigset_t none, def;
	sigemptyset(&none);
	sigemptyset(&def);
	sigaddset(&def, SIGPIPE);
	posix_spawnattr_setsigmask(&at, &none);
	posix_spawnattr_setsigdefault(&at, &def);
	posix_spawnattr_setflags(&at, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);
	char *argv[MODPROBE_MAX + 4];
	int k = 0;
	argv[k++] = (char *)prog;
	argv[k++] = (char *)"modprobe";
	if (n > 1) argv[k++] = (char *)"-a";
	for (int i = 0; i < n; i++) argv[k++] = (char *)modules[i];
	argv[k] = NULL;
	pid_t pid;
	int err = posix_spawn(&pid, prog, &fa, &at, argv, environ);
	posix_spawnattr_destroy(&at);
	posix_spawn_file_actions_destroy(&fa);
	close(p[1]);
	if (err) { close(p[0]); return -err; }
	size_t used = 0;
	char buf[256];
	for (;;) {
		ssize_t n = read(p[0], buf, sizeof buf);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) break;
		for (ssize_t i = 0; i < n && used + 1 < len; i++) {
			char c = buf[i];
			out[used++] = c == '\n' || c == '\r' || c == '\t' ? ' ' : c == '\'' ? '?' : c;
		}
	}
	if (len) out[used < len ? used : len - 1] = 0;
	while (used && out[used - 1] == ' ') out[--used] = 0;
	close(p[0]);
	int st = 0;
	while (waitpid(pid, &st, 0) < 0)
		if (errno != EINTR) return -errno;
	return WIFEXITED(st) ? WEXITSTATUS(st) : WIFSIGNALED(st) ? 128 + WTERMSIG(st) : -1;
}

static int modprobe_with(const char *host_env, int host_none_rc, const char *const *modules, int n, char *out, size_t len)
{
	const char *prog = PP_MODPROBE;
#ifdef PP_HOST
	prog = pp_env(host_env, "");
	if (!*prog) {
		if (len) out[0] = 0;
		return host_none_rc;
	}
#else
	(void)host_env;
	(void)host_none_rc;
#endif
	return modprobe_exec(prog, modules, n, out, len);
}

int pp_modprobe_with(const char *host_env, int host_none_rc, const char *module, char *out, size_t len)
{
	return modprobe_with(host_env, host_none_rc, &module, 1, out, len);
}

int pp_module_load(const char *module, char *out, size_t len)
{
	return modprobe_with("PP_GPU_MODPROBE", 0, &module, 1, out, len);
}

int pp_modules_load(const char *const *modules, int n, char *out, size_t len)
{
	return modprobe_with("PP_GPU_MODPROBE", 0, modules, n, out, len);
}

/* ---- the GPU's thread (kernel_mainline.h) ---- */

static pthread_mutex_t g_gpu_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_gpu_cond = PTHREAD_COND_INITIALIZER; /* the host's (macOS); Linux: gpu_cond_init's clock */
static pthread_once_t g_gpu_once = PTHREAD_ONCE_INIT;
static int g_gpu_started, g_gpu_done, g_gpu_rc;

static void gpu_cond_init(void) { pp_cond_init_clock(&g_gpu_cond); }

static void *gpu_main(void *arg)
{
	(void)arg;
	sigset_t set; /* the main thread takes the signals; faults still reach the crash handler */
	sigfillset(&set);
	int sync_sigs[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT };
	for (size_t i = 0; i < sizeof sync_sigs / sizeof sync_sigs[0]; i++) sigdelset(&set, sync_sigs[i]);
	pthread_sigmask(SIG_BLOCK, &set, NULL);
	int rc = pp_chip_gpu_load();
	pthread_mutex_lock(&g_gpu_lock);
	g_gpu_rc = rc;
	g_gpu_done = 1;
	pthread_cond_broadcast(&g_gpu_cond);
	pthread_mutex_unlock(&g_gpu_lock);
	pp_chip_gpu_after(); /* after the broadcast: a launch never waits for it */
	return NULL;
}

void pp_gpu_module_start(void)
{
	pthread_once(&g_gpu_once, gpu_cond_init);
	pthread_mutex_lock(&g_gpu_lock);
	if (g_gpu_started) { pthread_mutex_unlock(&g_gpu_lock); return; }
	g_gpu_started = 1;
	pthread_t t;
	pthread_attr_t a;
	pthread_attr_init(&a);
	pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
	pthread_attr_setstacksize(&a, 64 * 1024);
	int err = pthread_create(&t, &a, gpu_main, NULL);
	pthread_attr_destroy(&a);
	if (err) {
		g_gpu_rc = -err;
		g_gpu_done = 1;
		pp_log_event("gpu_thread", "rc=%d", -err);
	}
	pthread_mutex_unlock(&g_gpu_lock);
}

const char *pp_gpu_module_wait(int timeout_ms, int *rc, uint64_t *waited_ms)
{
	uint64_t t0 = pp_now_ms();
	pp_gpu_module_start();
	struct timespec ts;
	clock_gettime(PP_COND_CLOCK, &ts);
	ts.tv_sec += timeout_ms / 1000;
	ts.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
	if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
	pthread_mutex_lock(&g_gpu_lock);
	while (!g_gpu_done)
		if (pthread_cond_timedwait(&g_gpu_cond, &g_gpu_lock, &ts) == ETIMEDOUT) break;
	int done = g_gpu_done;
	*rc = done ? g_gpu_rc : 0;
	pthread_mutex_unlock(&g_gpu_lock);
	*waited_ms = pp_now_ms() - t0;
	return !done ? "timeout" : *rc == 0 ? "ready" : "failed";
}

/* ---- the GPU before a sleep (kernel_mainline.h) ---- */

void pp_gpu_runtime_status(char *out, size_t len)
{
	snprintf(out, len, "%s/bus/platform/devices/%s/power/runtime_status", pp_env("PP_SYSFS", "/sys"), pp_chip->gpu_device);
}

/* The GPU's runtime-PM state into out ("-" with no file, "?" unreadable). 1 if it is one to wait on. */
static int gpu_runtime_busy(char *out, size_t len)
{
	char path[300];
	pp_gpu_runtime_status(path, sizeof path);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	ssize_t got = fd < 0 ? -1 : read(fd, out, len - 1);
	if (fd >= 0) close(fd);
	if (got <= 0) {
		snprintf(out, len, "%s", fd < 0 ? "-" : "?");
		return 0;
	}
	out[got] = 0;
	out[strcspn(out, "\n")] = 0;
	return !strcmp(out, "active") || !strcmp(out, "suspending") || !strcmp(out, "resuming");
}

static void sleep_ms(int ms)
{
	struct timespec ts = { 0, ms * 1000000L };
	nanosleep(&ts, NULL); /* a signal cuts it short: the callers read the clock again */
}

int pp_gpu_idle_wait(pid_t game, char *state, size_t len)
{
	uint64_t t0 = pp_now_ms();
	/* game < 0: a port's process group (main.c game_sleep), stopped whole; its leader (bash, the menu's child)
	 * reports the stop. */
	pid_t child = game < 0 ? -game : game;
	if (game != 0 && kill(game, SIGSTOP) == 0) {
		/* Every thread stopped: the group stop's report, at most PP_GAME_STOP_WAIT_MS. WSTOPPED alone: an exit
		 * is neither reported nor reaped here (the game's loop reaps it). */
		for (;;) {
			siginfo_t si;
			memset(&si, 0, sizeof si);
			if (waitid(P_PID, (id_t)child, &si, WSTOPPED | WNOHANG) < 0 || si.si_pid == child) break;
			if (pp_now_ms() - t0 >= PP_GAME_STOP_WAIT_MS) break;
			sleep_ms(1);
		}
		sleep_ms(PP_GPU_IDLE_POLL_MS); /* a job asked for just before the stop: on the GPU's queue by now */
	}
	uint64_t t1 = pp_now_ms();
#ifdef PP_HOST
	/* Host tests: PP_FAKE_GPU_IDLE_MS=<n>, the stand-in file says "suspended" once n ms of the wait have passed. */
	const char *fake = getenv("PP_FAKE_GPU_IDLE_MS");
#endif
	while (gpu_runtime_busy(state, len)) {
		uint64_t waited = pp_now_ms() - t1;
		if (waited >= PP_GPU_IDLE_WAIT_MS) break;
#ifdef PP_HOST
		if (fake && waited >= (uint64_t)atoi(fake)) {
			char path[300];
			pp_gpu_runtime_status(path, sizeof path);
			FILE *f = fopen(path, "w");
			if (f) { fputs("suspended\n", f); fclose(f); }
			continue;
		}
#endif
		sleep_ms(PP_GPU_IDLE_POLL_MS);
	}
	return (int)(pp_now_ms() - t0);
}

/* ---- the shader cache (kernel_mainline.h) ---- */

int pp_shader_cache_ready(void)
{
#ifdef PP_HOST
	return strcmp(pp_env("PP_FAKE_RANDOM_POOL", "ready"), "ready") == 0;
#else
	unsigned char b;
	return getrandom(&b, 1, GRND_NONBLOCK) == 1;
#endif
}
