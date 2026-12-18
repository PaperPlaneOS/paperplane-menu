/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the Linux 7.2 side of an RK3326 handheld (Makefile PLATFORM=rk3326): the sound's, the GPU's and the
 * DDR rate driver's modules, the GPU's and the DDR's governors, the random pool for the shader cache, and the test
 * boots' lines. The facts and their labels are in kernel_rk3326_mainline.h; what both 7.2 chips share (BusyBox's
 * modprobe, the GPU's thread, the display's card, the sleep's GPU wait) in kernel_mainline.c; the light, the codec's
 * controls, the CPU and rtc0 in platform_linux.c. Nothing here runs before the first frame. In the host build no
 * modprobe is run without $PP_GPU_MODPROBE (kernel_mainline.h). */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#ifndef PP_HOST
#include <sys/klog.h>
#include <sys/random.h>
#include <sys/syscall.h>
#include <sound/asound.h>
#endif

#include "platform.h"
#include "testlog.h"
#include "kernel_rk3326_mainline.h" /* this chip's own facts (chip.h: its sources only) */

/* ---- the modules (kernel_rk3326_mainline.h) ---- */

/* One modprobe for the set (kernel_mainline.h pp_modules_load: -a, in order, every name tried); its line on a test
 * boot, or when it failed. 0, or its exit status. */
static int load_set(const char *set, const char *const *names, int n)
{
	char out[200];
	uint64_t t0 = pp_now_ms();
	int rc = n == 1 ? pp_module_load(names[0], out, sizeof out) : pp_modules_load(names, n, out, sizeof out);
	if (pp_testlog || rc)
		pp_log_event("module_set", "set=%s rc=%d ms=%llu%s%s%s", set, rc, (unsigned long long)(pp_now_ms() - t0),
		             out[0] ? " out='" : "", out, out[0] ? "'" : "");
	return rc;
}
#define LOAD_SET(set, ...) \
	load_set((set), (const char *const[]){ __VA_ARGS__ }, (int)(sizeof (const char *const[]){ __VA_ARGS__ } / sizeof(char *)))

int pp_sound_modules(void)
{
	static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
	static int done, result;
	pthread_mutex_lock(&lock);
	if (!done) {
		result = LOAD_SET("sound", PP_SOUND_MODULES_LOAD);
		done = 1;
	}
	int r = result;
	pthread_mutex_unlock(&lock);
	return r;
}

static void read_word(const char *path, char *out, size_t len);

/* One devfreq device's governor to "performance" if it exists (kernel_rk3326_mainline.h), as pp_performance_on. */
static void devfreq_performance(const char *dev)
{
	char path[300];
	snprintf(path, sizeof path, "%s/%s/governor", pp_env("PP_SYSFS", "/sys"), dev);
	int fd = open(path, O_WRONLY | O_CLOEXEC);
	if (fd < 0) return;
	if (write(fd, "performance\n", 12) < 0) { /* the line below shows what it holds */ }
	close(fd);
}

/* "<governor>,<cur_freq>" of one devfreq device, or "-". */
static void devfreq_state(const char *dev, char *out, size_t len)
{
	char path[300], gov[32], cur[32];
	snprintf(path, sizeof path, "%s/%s/governor", pp_env("PP_SYSFS", "/sys"), dev);
	read_word(path, gov, sizeof gov);
	if (!strcmp(gov, "-")) { snprintf(out, len, "-"); return; }
	snprintf(path, sizeof path, "%s/%s/cur_freq", pp_env("PP_SYSFS", "/sys"), dev);
	read_word(path, cur, sizeof cur);
	snprintf(out, len, "%s,%s", gov, cur);
}

static void random_pool_fill(void);

/* The GPU's thread (kernel_mainline.h): Panfrost, then its governor; what follows, after a launch is let go. */
int pp_rk3326_gpu_load(void)
{
	int rc = LOAD_SET("gpu", PP_GPU_MODULES_LOAD);
	devfreq_performance(PP_GPU_DEVFREQ); /* first: see kernel_rk3326_mainline.h */
	return rc;
}

void pp_rk3326_gpu_after(void)
{
	uint64_t t0 = pp_now_ms();
	LOAD_SET("dmc", PP_DMC_MODULES_LOAD);
	devfreq_performance(PP_DMC_DEVFREQ);
	if (pp_testlog) { /* test boots only (kernel_rk3326_mainline.h) */
		char gpu[64], ddr[64];
		devfreq_state(PP_GPU_DEVFREQ, gpu, sizeof gpu);
		devfreq_state(PP_DMC_DEVFREQ, ddr, sizeof ddr);
		pp_log_event("devfreq", "gpu=%s ddr=%s ms=%llu", gpu, ddr, (unsigned long long)(pp_now_ms() - t0));
	}
	random_pool_fill(); /* last: the shader cache's random pool (kernel_rk3326_mainline.h) */
}

/* ---- the shader cache's random pool (kernel_rk3326_mainline.h) ---- */

/* On the GPU's thread, at its end: the kernel's pool made ready by its own jitter collector, at SCHED_IDLE. */
static void random_pool_fill(void)
{
	uint64_t t0 = pp_now_ms();
	int ready = pp_shader_cache_ready();
	if (!ready) {
#ifndef PP_HOST
		struct sched_param sp;
		memset(&sp, 0, sizeof sp);
		/* this thread only (tid 0 = the caller); musl's sched_setscheduler() is a stub, hence the system call */
		syscall(SYS_sched_setscheduler, 0, SCHED_IDLE, &sp);
		unsigned char b;
		ssize_t got;
		do got = getrandom(&b, 1, 0);
		while (got < 0 && errno == EINTR);
		ready = got == 1;
#endif
	}
	if (pp_diag_or_test()) pp_log_event("random_pool", "ready=%d ms=%llu", ready, (unsigned long long)(pp_now_ms() - t0));
}

/* ---- test boots: the GPU's state at a launch (kernel_rk3326_mainline.h) ---- */

/* The first line of a small file, without its newline: "-" with no file, "?" unreadable. */
static void read_word(const char *path, char *out, size_t len)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	ssize_t got = fd < 0 ? -1 : read(fd, out, len - 1);
	if (fd >= 0) close(fd);
	if (got <= 0) {
		snprintf(out, len, "%s", fd < 0 ? "-" : "?");
		return;
	}
	out[got] = 0;
	out[strcspn(out, "\n")] = 0;
}

/* Panfrost's job interrupts since boot, summed over the CPUs (/proc/interrupts' "panfrost-job" row), or -1. */
static long job_irqs(void)
{
	char path[300], line[512];
	snprintf(path, sizeof path, "%s/interrupts", pp_env("PP_PROC", "/proc"));
	FILE *f = fopen(path, "re");
	if (!f) return -1;
	long total = -1;
	while (fgets(line, sizeof line, f)) {
		if (!strstr(line, "panfrost-job")) continue;
		char *p = strchr(line, ':');
		if (!p) break;
		total = 0;
		for (p++;;) {
			char *end;
			long v = strtol(p, &end, 10);
			if (end == p) break; /* the counts end where the controller's name starts */
			total += v;
			p = end;
		}
		break;
	}
	fclose(f);
	return total;
}

/* The kernel log's power-domain and Panfrost error lines (device build; -1 on the host or unreadable). */
static void kernel_errors(int *pd, int *gpu)
{
	*pd = *gpu = -1;
#ifndef PP_HOST
	static char buf[128 * 1024]; /* main thread only (run_game) */
	int n = klogctl(3, buf, (int)sizeof buf - 1); /* SYSLOG_ACTION_READ_ALL */
	if (n < 0) return;
	buf[n] = 0;
	*pd = *gpu = 0;
	for (char *line = buf; line && *line;) {
		char *next = strchr(line, '\n');
		if (next) *next++ = 0;
		if (strstr(line, "rockchip-pm-domain") && strstr(line, "failed to")) (*pd)++;
		else if (strstr(line, "panfrost") && (strstr(line, "timeout") || strstr(line, "fault") || strstr(line, "fail")))
			(*gpu)++;
		line = next;
	}
#endif
}

/* A devfreq device's transitions since boot: trans_stat's "Total transition : N" line, or -1. */
static long devfreq_transitions(const char *dev)
{
	char path[300], line[256];
	snprintf(path, sizeof path, "%s/%s/trans_stat", pp_env("PP_SYSFS", "/sys"), dev);
	FILE *f = fopen(path, "re");
	if (!f) return -1;
	long total = -1;
	while (fgets(line, sizeof line, f)) {
		char *p = strstr(line, "Total transition");
		if (!p) continue;
		p = strchr(p, ':');
		if (p) total = strtol(p + 1, NULL, 10);
		break;
	}
	fclose(f);
	return total;
}

/* gpu_freq= ... npll= (kernel_rk3326_mainline.h). */
static void clock_fields(char *out, size_t len)
{
	char path[300], gfreq[32], ggov[32], dfreq[32], dgov[32], cgpu[32], npll[32];
	const char *sys = pp_env("PP_SYSFS", "/sys");
	snprintf(path, sizeof path, "%s/" PP_GPU_DEVFREQ "/cur_freq", sys);
	read_word(path, gfreq, sizeof gfreq);
	snprintf(path, sizeof path, "%s/" PP_GPU_DEVFREQ "/governor", sys);
	read_word(path, ggov, sizeof ggov);
	snprintf(path, sizeof path, "%s/" PP_DMC_DEVFREQ "/cur_freq", sys);
	read_word(path, dfreq, sizeof dfreq);
	snprintf(path, sizeof path, "%s/" PP_DMC_DEVFREQ "/governor", sys);
	read_word(path, dgov, sizeof dgov);
	snprintf(path, sizeof path, "%s/kernel/debug/clk/clk_gpu/clk_rate", sys);
	read_word(path, cgpu, sizeof cgpu);
	snprintf(path, sizeof path, "%s/kernel/debug/clk/npll/clk_rate", sys);
	read_word(path, npll, sizeof npll);
	snprintf(out, len, "gpu_freq=%s gpu_gov=%s gpu_trans=%ld ddr_freq=%s ddr_gov=%s ddr_trans=%ld clk_gpu=%s npll=%s",
	         gfreq, ggov, devfreq_transitions(PP_GPU_DEVFREQ), dfreq, dgov, devfreq_transitions(PP_DMC_DEVFREQ),
	         cgpu, npll);
}

/* mixer at=<at> '<name>'=<value>... : every control of card 0 by its own name (device build; "-" otherwise). */
static void mixer_log(const char *at)
{
	char line[600];
	size_t used = 0;
	line[0] = 0;
#ifndef PP_HOST
	int fd = open("/dev/snd/controlC0", O_RDONLY | O_CLOEXEC);
	if (fd >= 0) {
		struct snd_ctl_elem_id ids[48];
		struct snd_ctl_elem_list list;
		memset(&list, 0, sizeof list);
		memset(ids, 0, sizeof ids);
		list.space = sizeof ids / sizeof ids[0];
		list.pids = ids;
		if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_LIST, &list) == 0) {
			for (unsigned i = 0; i < list.used; i++) {
				struct snd_ctl_elem_info info;
				struct snd_ctl_elem_value val;
				char v[96];
				memset(&info, 0, sizeof info);
				info.id = ids[i];
				if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_INFO, &info) < 0) continue;
				memset(&val, 0, sizeof val);
				val.id = ids[i];
				if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_READ, &val) < 0) snprintf(v, sizeof v, "?");
				else if (info.type == SNDRV_CTL_ELEM_TYPE_ENUMERATED) {
					info.value.enumerated.item = val.value.enumerated.item[0];
					if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_INFO, &info) == 0)
						snprintf(v, sizeof v, "%s", info.value.enumerated.name);
					else snprintf(v, sizeof v, "#%u", val.value.enumerated.item[0]);
				} else if (info.type == SNDRV_CTL_ELEM_TYPE_BOOLEAN)
					snprintf(v, sizeof v, "%s%s%s", val.value.integer.value[0] ? "on" : "off", info.count > 1 ? "," : "",
					         info.count > 1 ? (val.value.integer.value[1] ? "on" : "off") : "");
				else if (info.type == SNDRV_CTL_ELEM_TYPE_INTEGER && info.count > 1)
					snprintf(v, sizeof v, "%ld,%ld", val.value.integer.value[0], val.value.integer.value[1]);
				else if (info.type == SNDRV_CTL_ELEM_TYPE_INTEGER)
					snprintf(v, sizeof v, "%ld", val.value.integer.value[0]);
				else snprintf(v, sizeof v, "type%d", (int)info.type);
				int n = snprintf(line + used, sizeof line - used, "%s'%s'=%s", used ? " " : "", (const char *)ids[i].name, v);
				if (n < 0 || used + (size_t)n >= sizeof line) break;
				used += (size_t)n;
			}
		}
		close(fd);
	}
#endif
	pp_log_event("mixer", "at=%s %s", at, used ? line : "-");
}

/* Test-only (kernel_rk3326_mainline.h): how much of what the loader maps before RetroArch's main (PP_TIMING ra_main)
 * is already in the page cache at the hand-over, the last point before the exec. The first launch of every boot spends
 * much longer there than later ones.
 * One line: ra_page_cache cached_kib=<sum> size_kib=<sum> <key>=<cached KiB>/<size KiB>|- ... ms=<the line's time>,
 * from cachestat(2) (Linux 6.5 and later; the 7.2 configs have CONFIG_CACHESTAT_SYSCALL=y), "-" for a missing file.
 * The files: RetroArch and its DT_NEEDED closure on the root (Debian's paths, as the H700's), glvnd's dispatch and
 * Mesa's EGL vendor and GBM backend. A boot's second launch shows what its first launch read. */
static void ra_cache_log(void)
{
	uint64_t t0 = pp_now_ms();
	static const char *const files[][2] = {
		{ "gles", "libGLESv2.so.2" }, { "egl", "libEGL.so.1" }, { "gbm", "libgbm.so.1" }, { "glvnd", "libGLdispatch.so.0" },
		{ "egl_mesa", "libEGL_mesa.so.0" }, { "gallium", "libgallium-26.2.4.so" }, { "dri_gbm", "gbm/dri_gbm.so" },
		{ "ld", "ld-linux-aarch64.so.1" }, { "c", "libc.so.6" }, { "stdcxx", "libstdc++.so.6" }, { "m", "libm.so.6" },
		{ "asound", "libasound.so.2" }, { "drm", "libdrm.so.2" }, { "z", "libz.so.1" },
	};
	char line[800], path[600];
	size_t used = 0;
	long long cached_sum = 0, size_sum = 0;
	for (int i = -1; i < (int)(sizeof files / sizeof files[0]); i++) {
		const char *key = i < 0 ? "ra" : files[i][0];
		if (i < 0) snprintf(path, sizeof path, "%s", pp_env("PP_RETROARCH", "/frontend/paperplane/retroarch"));
		else snprintf(path, sizeof path, "/usr/lib/aarch64-linux-gnu/%s", files[i][1]);
		long long cached = -1, size = -1;
#ifndef PP_HOST
#ifndef SYS_cachestat
#define SYS_cachestat 451 /* include/uapi/asm-generic/unistd.h, arm64's table */
#endif
		int fd = open(path, O_RDONLY | O_CLOEXEC);
		if (fd >= 0) {
			struct { uint64_t off, len; } range = { 0, 0 }; /* len 0: to the end of the file */
			struct { uint64_t nr_cache, nr_dirty, nr_writeback, nr_evicted, nr_recently_evicted; } cs;
			memset(&cs, 0, sizeof cs);
			off_t end = lseek(fd, 0, SEEK_END);
			if (syscall(SYS_cachestat, fd, &range, &cs, 0) == 0 && end >= 0) {
				cached = (long long)cs.nr_cache * sysconf(_SC_PAGESIZE) / 1024;
				size = (long long)end / 1024;
			}
			close(fd);
		}
#endif
		int n = cached < 0 ? snprintf(line + used, sizeof line - used, "%s%s=-", used ? " " : "", key)
		                   : snprintf(line + used, sizeof line - used, "%s%s=%lld/%lld", used ? " " : "", key, cached, size);
		if (n < 0 || used + (size_t)n >= sizeof line) break;
		used += (size_t)n;
		if (cached >= 0) { cached_sum += cached; size_sum += size; }
	}
	pp_log_event("ra_page_cache", "cached_kib=%lld size_kib=%lld %s ms=%llu", cached_sum, size_sum, used ? line : "-",
	             (unsigned long long)(pp_now_ms() - t0));
}

void pp_rk3326_gpu_game_log(const char *at)
{
	if (!pp_testlog) return;
	uint64_t t0 = pp_now_ms();
	char path[300], runtime[32], pd[32], clocks[300];
	snprintf(path, sizeof path, "%s/" PP_GPU_RUNTIME_STATUS, pp_env("PP_SYSFS", "/sys"));
	read_word(path, runtime, sizeof runtime);
	snprintf(path, sizeof path, "%s/kernel/debug/pm_genpd/gpu/current_state", pp_env("PP_SYSFS", "/sys"));
	read_word(path, pd, sizeof pd);
	for (char *p = pd; *p; p++)
		if (*p == ' ' || *p == '\t') *p = '_';
	int pd_errors, gpu_errors;
	kernel_errors(&pd_errors, &gpu_errors);
	clock_fields(clocks, sizeof clocks);
	pp_log_event("gpu_state", "at=%s runtime=%s pd=%s job_irqs=%ld pd_errors=%d gpu_errors=%d %s ms=%llu", at, runtime, pd,
	             job_irqs(), pd_errors, gpu_errors, clocks, (unsigned long long)(pp_now_ms() - t0));
	if (strcmp(at, "handover")) mixer_log(at);
	else ra_cache_log(); /* the hand-over: the last line before the exec */
}

