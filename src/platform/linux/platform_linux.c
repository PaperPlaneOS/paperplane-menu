/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: device side.
 *
 * Mixer access is by ioctl on /dev/snd/controlC0 rather than through amixer or libasound,
 * so that changing the volume reads nothing from the card. The RK3326's control names and volume
 * curve are Linux 7.2's (kernel_rk3326_mainline.h). */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/klog.h>
#include <linux/kd.h>
#include <sys/stat.h>
#include <unistd.h>
#include <sound/asound.h>
#include <linux/ioctl.h>

#include "platform.h"

/* The RK3326's light, sound, CPU and rtc0 alarm (chip.h: pp_rk3326_*, called on that chip only; the H700's are
 * kernel_h700_mainline.c's), with its codec's controls and volume curve (kernel_rk3326_mainline.h). */
#include "kernel_rk3326_mainline.h"
#define SYS_BL "/sys/class/backlight/backlight"
#define CPUFREQ "/sys/devices/system/cpu/cpufreq/policy0"
#define MAX_CPU_KHZ 1296000 /* never overclock */

static int write_str(const char *path, const char *s)
{
	int fd = open(path, O_WRONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	ssize_t n = write(fd, s, strlen(s));
	close(fd);
	return n < 0 ? -1 : 0;
}

static int read_str(const char *path, char *out, size_t len)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	ssize_t n = read(fd, out, len - 1);
	close(fd);
	if (n <= 0) return -1;
	out[n] = 0;
	out[strcspn(out, " \n")] = 0;
	return 0;
}

static long read_long(const char *path)
{
	char buf[32];
	if (read_str(path, buf, sizeof buf) < 0) return -1;
	return strtol(buf, NULL, 10);
}

void pp_mark(const char *name)
{
	char path[256], up[32];
	const char *run = pp_env("PAPERPLANE_RUN", "/run/paperplane");
	snprintf(path, sizeof path, "%s/%s", run, name);
	if (access(path, F_OK) == 0) return;
	if (read_str("/proc/uptime", up, sizeof up) < 0) return;
	size_t n = strlen(up);
	if (n + 1 < sizeof up) { up[n] = '\n'; up[n + 1] = 0; }
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd >= 0) { if (write(fd, up, strlen(up)) < 0) { /* best effort */ } close(fd); }
}

int pp_cmdline_word(const char *name, char *out, size_t len)
{
	static char line[1536];
	char *save = NULL;
	int found = 0;
	size_t nlen = strlen(name);
	int fd = open("/proc/cmdline", O_RDONLY | O_CLOEXEC);
	if (fd < 0) return 0;
	ssize_t n = read(fd, line, sizeof line - 1);
	close(fd);
	if (n <= 0) return 0;
	line[n] = 0;
	for (char *w = strtok_r(line, " \n", &save); w; w = strtok_r(NULL, " \n", &save)) {
		if (!strncmp(w, name, nlen) && w[nlen] == '=') {
			snprintf(out, len, "%s", w + nlen + 1);
			found = 1;
		}
	}
	return found;
}

/* As card_partition in PaperPlane's common.sh: partition 3 of the card that holds root=. */
static void games_device(char *out, size_t len)
{
	char root[64];
	if (pp_cmdline_word("root", root, sizeof root)) {
		char *p = strrchr(root, 'p');
		if (!strncmp(root, "/dev/", 5) && p && p[1] >= '0' && p[1] <= '9' && !p[2]) {
			p[1] = '3';
			snprintf(out, len, "%s", root);
			return;
		}
	}
	snprintf(out, len, "/dev/mmcblk0p3");
}

static int is_mounted(const char *where)
{
	static char buf[8192];
	char needle[280];
	int fd = open("/proc/mounts", O_RDONLY | O_CLOEXEC);
	if (fd < 0) return 0;
	ssize_t n = read(fd, buf, sizeof buf - 1);
	close(fd);
	if (n <= 0) return 0;
	buf[n] = 0;
	snprintf(needle, sizeof needle, " %s ", where);
	return strstr(buf, needle) != NULL;
}

int pp_mount_games(const char *games_root)
{
	char dev[64];
	if (is_mounted(games_root)) return 0;
	pp_mark("t_games_start");
	games_device(dev, sizeof dev);
	/* No "flush" or "sync": see mount_games in PaperPlane's common.sh. "utf8,iocharset=ascii", as
	 * there: names stay UTF-8 and the kernel folds A-Z, so "Game.gba" and "GAME.GBA" are one
	 * name, as FAT means them (the default, iocharset=utf8, is case-sensitive). */
	int rc = mount(dev, games_root, "vfat", MS_NOATIME, "utf8,iocharset=ascii");
	pp_mark("t_games_end");
	if (rc < 0) pp_log("mount %s failed: %s", dev, strerror(errno));
	return rc;
}

/* ---- ALSA control, without libasound ---- */

static int ctl_open(void)
{
	return open("/dev/snd/controlC0", O_RDWR | O_CLOEXEC);
}

static int ctl_find(int fd, const char *name, struct snd_ctl_elem_info *info)
{
	memset(info, 0, sizeof *info);
	info->id.iface = SNDRV_CTL_ELEM_IFACE_MIXER;
	snprintf((char *)info->id.name, sizeof info->id.name, "%s", name);
	return ioctl(fd, SNDRV_CTL_IOCTL_ELEM_INFO, info);
}

int pp_rk3326_audio_setup(void)
{
	struct snd_ctl_elem_info info;
	struct snd_ctl_elem_value val;
	pp_sound_modules(); /* the sound modules, once: the card exists after them (kernel_rk3326_mainline.h) */
	int fd = ctl_open();
	if (fd < 0) { pp_log("audio: no control device: %s", strerror(errno)); return -1; }
	int rc = -1;
	if (ctl_find(fd, PP_AUDIO_PATH_CTL, &info) < 0) {
		pp_log("audio: no " PP_AUDIO_PATH_CTL ": %s", strerror(errno));
		goto out;
	}
	for (unsigned i = 0; i < info.value.enumerated.items; i++) {
		info.value.enumerated.item = i;
		if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_INFO, &info) < 0) break;
		if (!strcmp(info.value.enumerated.name, PP_AUDIO_PATH_ITEM)) {
			memset(&val, 0, sizeof val);
			val.id = info.id;
			val.value.enumerated.item[0] = i;
			rc = ioctl(fd, SNDRV_CTL_IOCTL_ELEM_WRITE, &val);
			if (rc < 0) pp_log("audio: path write: %s", strerror(errno));
			break;
		}
	}
	if (rc < 0) pp_log("audio: " PP_AUDIO_PATH_ITEM " not set");
out:
	close(fd);
	return rc < 0 ? -1 : 0;
}

static int g_volume_level = -1; /* the last level set, for pp_audio_ensure */

int pp_rk3326_volume_set(int level)
{
	struct snd_ctl_elem_info info;
	struct snd_ctl_elem_value val;
	if (level < 0) level = 0;
	if (level > 20) level = 20;
	__atomic_store_n(&g_volume_level, level, __ATOMIC_RELAXED);
	long raw = PP_VOLUME_RAW(level);
	int fd = ctl_open();
	if (fd < 0) return -1;
	int rc = ctl_find(fd, PP_AUDIO_VOLUME_CTL, &info);
	if (rc == 0) {
		memset(&val, 0, sizeof val);
		val.id = info.id;
		for (unsigned i = 0; i < info.count && i < 2; i++) val.value.integer.value[i] = raw;
		rc = ioctl(fd, SNDRV_CTL_IOCTL_ELEM_WRITE, &val);
	}
	if (rc < 0) pp_log("volume: %s", strerror(errno));
	close(fd);
	return rc;
}

/* The path control's item name and the volume's two values, or -1. */
static int audio_read(char *path, size_t len, long vol[2])
{
	struct snd_ctl_elem_info info;
	struct snd_ctl_elem_value val;
	snprintf(path, len, "?");
	vol[0] = vol[1] = -1;
	int fd = ctl_open();
	if (fd < 0) return -1;
	if (ctl_find(fd, PP_AUDIO_PATH_CTL, &info) == 0) {
		memset(&val, 0, sizeof val);
		val.id = info.id;
		if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_READ, &val) == 0) {
			info.value.enumerated.item = val.value.enumerated.item[0];
			if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_INFO, &info) == 0) snprintf(path, len, "%s", info.value.enumerated.name);
			else snprintf(path, len, "#%u", val.value.enumerated.item[0]);
		}
	}
	if (ctl_find(fd, PP_AUDIO_VOLUME_CTL, &info) == 0) {
		memset(&val, 0, sizeof val);
		val.id = info.id;
		if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_READ, &val) == 0) {
			vol[0] = val.value.integer.value[0];
			vol[1] = info.count > 1 ? val.value.integer.value[1] : vol[0];
		}
	}
	close(fd);
	return 0;
}

void pp_rk3326_audio_ensure(const char *why)
{
	char path[64], was[64] = "";
	long vol[2];
	int level = __atomic_load_n(&g_volume_level, __ATOMIC_RELAXED);
	if (audio_read(path, sizeof path, vol) < 0) {
		pp_log_event("audio_check", "why=%s error=no_control_device", why);
		return;
	}
	if (strcmp(path, PP_AUDIO_PATH_ITEM)) {
		snprintf(was, sizeof was, "%s", path);
		pp_audio_setup();
		if (level >= 0) pp_volume_set(level);
		audio_read(path, sizeof path, vol);
	}
	pp_log_event("audio_check", "why=%s path=%s%s%s volume=%ld,%ld level=%d", why, path, was[0] ? " was=" : "", was,
	             vol[0], vol[1], level);
}

/* The backlight's max is 160. */
int pp_rk3326_brightness_set(int level)
{
	char buf[32];
	if (level < 1) level = 1;
	if (level > 10) level = 10;
	long max = read_long(SYS_BL "/max_brightness");
	if (max <= 0) return -1;
	long v = max * level / 10;
	if (v < 1) v = 1;
	snprintf(buf, sizeof buf, "%ld\n", v);
	return write_str(SYS_BL "/brightness", buf);
}

int pp_rk3326_brightness_get(void)
{
	long max = read_long(SYS_BL "/max_brightness");
	long cur = read_long(SYS_BL "/brightness");
	if (max <= 0 || cur < 0) return 5;
	int level = (int)((cur * 10 + max / 2) / max);
	return level < 1 ? 1 : level > 10 ? 10 : level;
}

int pp_rk3326_backlight_power(int on)
{
	return write_str(SYS_BL "/bl_power", on ? "0\n" : "4\n");
}

void pp_sleep_sync(void) { sync(); }

int pp_sleep(void)
{
	pp_backlight_power(0);
	sync();
	for (int attempt = 0; attempt < 2; attempt++) {
		int fd = open("/sys/power/state", O_WRONLY | O_CLOEXEC);
		if (fd < 0) { pp_log("sleep: open /sys/power/state: %s", strerror(errno)); return 0; }
		ssize_t n = write(fd, "mem\n", 4); /* blocks until the wake */
		int err = errno;
		close(fd);
		if (n == 4) return 1;
		pp_log("sleep: write mem: %s", strerror(err));
		if (err != EBUSY) return 0;
		usleep(1500000);
	}
	return 0;
}

#define RTC "/sys/class/rtc/rtc0"

int pp_rtc_now(long long *out)
{
	char buf[32];
	if (read_str(RTC "/since_epoch", buf, sizeof buf) < 0) return -1;
	char *end;
	long long v = strtoll(buf, &end, 10);
	if (end == buf || v <= 0) return -1;
	*out = v;
	return 0;
}

/* O_TRUNC as a shell's ">" does; sysfs ignores it. */
static int write_trunc(const char *path, const char *s)
{
	int fd = open(path, O_WRONLY | O_TRUNC | O_CLOEXEC);
	if (fd < 0) return -1;
	ssize_t n = write(fd, s, strlen(s));
	int err = errno;
	close(fd);
	errno = err;
	return n < 0 ? -1 : 0;
}

int pp_rk3326_rtc_wakealarm(long long at)
{
	char buf[32];
	if (write_trunc(RTC "/wakealarm", "0\n") < 0) {
		pp_log("rtc: clear wakealarm: %s", strerror(errno));
		return -1;
	}
	if (!at) return 0;
	snprintf(buf, sizeof buf, "%lld\n", at);
	if (write_trunc(RTC "/wakealarm", buf) < 0) {
		pp_log("rtc: set wakealarm %lld: %s", at, strerror(errno));
		return -1;
	}
	return 0;
}

static int g_tty_fd = -1;

int pp_console_graphics(int on)
{
	if (g_tty_fd < 0) g_tty_fd = open("/dev/tty1", O_RDWR | O_NOCTTY | O_CLOEXEC);
	if (g_tty_fd < 0) { pp_log("console: open /dev/tty1: %s", strerror(errno)); return -1; }
	if (ioctl(g_tty_fd, KDSETMODE, on ? KD_GRAPHICS : KD_TEXT) < 0) {
		pp_log("console: KDSETMODE %s: %s", on ? "graphics" : "text", strerror(errno));
		return -1;
	}
	return 0;
}

void pp_console_text_from_signal(void)
{
	if (g_tty_fd >= 0) ioctl(g_tty_fd, KDSETMODE, KD_TEXT);
}

void pp_rk3326_performance_on(void)
{
	char buf[32];
	long max = read_long(CPUFREQ "/cpuinfo_max_freq");
	if (max <= 0 || max > MAX_CPU_KHZ) max = MAX_CPU_KHZ;
	write_str(CPUFREQ "/scaling_governor", "performance\n");
	snprintf(buf, sizeof buf, "%ld\n", max);
	write_str(CPUFREQ "/scaling_max_freq", buf);

	/* GPU and memory: the performance governor, as for the CPU above. Their ceilings come
	 * from the device tree's OPP tables; nothing here changes them. */
	DIR *d = opendir("/sys/class/devfreq");
	if (!d) return;
	struct dirent *e;
	while ((e = readdir(d))) {
		size_t n = strlen(e->d_name);
		if (strcmp(e->d_name, "dmc") && !(n > 4 && !strcmp(e->d_name + n - 4, ".gpu"))) continue;
		char path[300];
		snprintf(path, sizeof path, "/sys/class/devfreq/%s/governor", e->d_name);
		write_str(path, "performance\n");
	}
	closedir(d);
}

void pp_request(const char *what)
{
	char buf[32];
	const char *path = pp_env("PAPERPLANE_REQUEST", "/run/paperplane/frontend_request");
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0) { pp_log("request %s: %s", what, strerror(errno)); return; }
	int n = snprintf(buf, sizeof buf, "%s\n", what);
	if (write(fd, buf, (size_t)n) < 0) pp_log("request %s: %s", what, strerror(errno));
	close(fd);
}

void pp_cannot_start(const char *reason)
{
	char path[256];
	const char *run = pp_env("PAPERPLANE_RUN", "/run/paperplane");
	snprintf(path, sizeof path, "%s/frontend_reason", run);
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0) return;
	if (write(fd, reason, strlen(reason)) < 0) { /* PaperPlane shows "no reason given" */ }
	close(fd);
}

int pp_kmsg_open(void)
{
	return open("/dev/kmsg", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
}

int pp_kmsg_read(int fd, char *buf, int len)
{
	for (;;) {
		ssize_t n = read(fd, buf, (size_t)len);
		if (n >= 0) return (int)n;
		if (errno == EINTR) continue;
		if (errno == EAGAIN) return 0;
		return errno == EPIPE ? -2 : -1;
	}
}

int pp_kernel_log(char *buf, int len)
{
	static char all[256 * 1024];
	int n = klogctl(3, all, (int)sizeof all); /* SYSLOG_ACTION_READ_ALL, no fork */
	if (n <= 0) return -1;
	int start = n > len ? n - len : 0;
	memcpy(buf, all + start, (size_t)(n - start));
	return n - start;
}
