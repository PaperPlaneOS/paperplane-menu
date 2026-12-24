/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: stand-ins for host tests. Records calls in the log. */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "hdmi.h"
#include "input_fake.h"
#include "platform.h"

/* The RK3326's light, sound, rtc0 alarm and CPU as host stand-ins (chip.h pp_rk3326_*: chip.c calls them with the
 * RK3326 as the host's chip). With the H700, kernel_h700_mainline.c's own run against the stand-in /sys. */
static int g_bright = 5;


void pp_mark(const char *name) { pp_log("host mark %s", name); }
int pp_cmdline_word(const char *name, char *out, size_t len)
{
	const char *v = getenv(name);
	if (!v) return 0;
	snprintf(out, len, "%s", v);
	return 1;
}
int pp_mount_games(const char *games_root)
{
	pp_log("host mount %s", games_root);
	const char *gate = getenv("PP_FAKE_MOUNT_GATE"); /* a slow card: in once the script makes this file */
	while (gate && access(gate, F_OK) != 0) usleep(5000);
	return getenv("PP_FAKE_MOUNT_FAIL") ? -1 : 0;
}
int pp_rk3326_audio_setup(void)
{
	pp_sound_modules(); /* as platform_linux.c's: the sound set first (kernel_rk3326_mainline.h) */
	pp_log("host audio_setup");
	return 0;
}
void pp_rk3326_audio_ensure(const char *why) { pp_log("host audio_ensure why=%s", why); }
int pp_rk3326_volume_set(int level) { pp_log("host volume level=%d raw=%d", level, level <= 0 ? 0 : 255 - (20 - level) * 8); return 0; }
int pp_rk3326_brightness_set(int level) { g_bright = level; pp_log("host brightness %d", level); return 0; }
int pp_rk3326_brightness_get(void) { return g_bright; }
int pp_rk3326_backlight_power(int on) { pp_log("host backlight %s", on ? "on" : "off"); return 0; }
/* The RTC: PP_FAKE_RTC (default 2026-11-08) plus the time since start, plus whatever a fake
 * alarm wake skipped. PP_FAKE_SLEEP=1 sleeps and wakes by Power (a Power press and release
 * left in the queue); =alarm wakes by the alarm, that is at the alarm time, with nothing in
 * the queue; =other wakes at once with nothing in the queue. */
static long long g_rtc_skip, g_alarm;
int pp_rtc_now(long long *out)
{
	const char *base = getenv("PP_FAKE_RTC");
	if (base && !strcmp(base, "none")) return -1;
	*out = (base ? atoll(base) : 1794096000LL) + (long long)(pp_now_ms() / 1000u) + g_rtc_skip;
	return 0;
}
int pp_rk3326_rtc_wakealarm(long long at)
{
	pp_log("host wakealarm %lld", at);
	g_alarm = at;
	return 0;
}
/* The stand-in /sys (PP_SYSFS) across a fake sleep: the wakeup source PP_FAKE_WAKEUP (an entry of
 * class/wakeup) counts one event and one wakeup, PP_FAKE_WAKE_IRQ is written to power/pm_wakeup_irq,
 * power/suspend_stats/success counts one, and with `rtc1` the SoC's RTC reaches its wakealarm. */
static long long read_ll(const char *path)
{
	FILE *f = fopen(path, "r");
	long long v = -1;
	if (f) { if (fscanf(f, "%lld", &v) != 1) v = -1; fclose(f); }
	return v;
}
static void write_ll(const char *path, long long v)
{
	FILE *f = fopen(path, "w");
	if (f) { fprintf(f, "%lld\n", v); fclose(f); }
}
static void fake_sysfs_sleep(int rtc1)
{
	const char *sys = getenv("PP_SYSFS"), *src = getenv("PP_FAKE_WAKEUP"), *irq = getenv("PP_FAKE_WAKE_IRQ");
	char path[600];
	if (!sys) return;
	if (src) {
		const char *files[2] = { "event_count", "wakeup_count" };
		for (int i = 0; i < 2; i++) {
			snprintf(path, sizeof path, "%s/class/wakeup/%s/%s", sys, src, files[i]);
			long long v = read_ll(path);
			if (v >= 0) write_ll(path, v + 1);
		}
	}
	if (irq) {
		snprintf(path, sizeof path, "%s/power/pm_wakeup_irq", sys);
		FILE *f = fopen(path, "w");
		if (f) { fprintf(f, "%s\n", irq); fclose(f); }
	}
	snprintf(path, sizeof path, "%s/power/suspend_stats/success", sys);
	long long n = read_ll(path);
	if (n >= 0) write_ll(path, n + 1);
	const char *bl = getenv("PP_FAKE_SLEEP_BL"); /* bl_power as the kernel's resume leaves it (test marker) */
	if (bl) {
		snprintf(path, sizeof path, "%s/class/backlight/backlight/bl_power", sys); /* the H700's class (kernel_h700_mainline.h PP_BACKLIGHT) */
		write_ll(path, atoll(bl));
	}
	if (rtc1) {
		char at[600];
		snprintf(at, sizeof at, "%s/class/rtc/rtc1/wakealarm", sys);
		snprintf(path, sizeof path, "%s/class/rtc/rtc1/since_epoch", sys);
		long long a = read_ll(at);
		if (a > 0) write_ll(path, a);
	}
}

/* PP_FAKE_SLEEP may list one way of waking per sleep, separated by commas, the last for every sleep
 * after (for example "1,lid"); after any of them /u0 or /u1 (the charger is pulled or plugged while
 * asleep: the file PP_FAKE_PLUG_FILE, a supply's online, gets 0 or 1). On PLATFORM=h700
 * (the H700 as the host's chip) also: lid (the lid opens: its event waits in the queue), lidclose (the lid
 * closes while asleep, its event waits, and Power wakes), rtc1 (rtc1's wake alarm, sleep_h700.h),
 * refused (the kernel refuses this one) and busy (the first write is refused as busy, counted in
 * suspend_stats/fail, the retry sleeps and Power wakes); and after any of them +N (the sleep lasted N seconds by rtc0).
 * With PP_HDMI, last: ~h0 or ~h1 (the HDMI cable out or in while asleep). */
static int g_sleeps;
int pp_fake_sleeps(void) { return g_sleeps; }
/* Nothing: the host's sync() waits for every disk of the computer, a card in its reader too. */
void pp_sleep_sync(void) { }
int pp_sleep(void)
{
	const char *list = getenv("PP_FAKE_SLEEP");
	char how[32] = "";
	if (pp_on_h700()) {
		{ /* PP_FAKE_GAME_PID_FILE: the game's state as ps shows it at the write ("T": stopped), one line */
			const char *pf = getenv("PP_FAKE_GAME_PID_FILE");
			FILE *f = pf ? fopen(pf, "r") : NULL;
			long pid = 0;
			if (f) {
				if (fscanf(f, "%ld", &pid) != 1) pid = 0;
				fclose(f);
			}
			if (pid > 0) {
				char cmd[64], st[16] = "";
				snprintf(cmd, sizeof cmd, "ps -o stat= -p %ld", pid);
				FILE *ps = popen(cmd, "r");
				if (ps) {
					if (!fgets(st, sizeof st, ps)) st[0] = 0;
					pclose(ps);
				}
				st[strcspn(st, " \n")] = 0;
				pp_log("host game_state %s", st[0] ? st : "-");
			}
		}
	}
	if (pp_chip->sleep_tests) {
		{ /* PP_FAKE_SLEEP_PEEK: files (the card's log, the sleep loop's files), separated by ":", each one's
		   * last line as it stands at the write of mem, one line each */
			const char *peek = getenv("PP_FAKE_SLEEP_PEEK");
			while (peek && *peek) {
				char path[600], line[1024], last[1024] = "";
				size_t n = strcspn(peek, ":");
				snprintf(path, sizeof path, "%.*s", (int)n, peek);
				peek += n + (peek[n] == ':');
				FILE *f = fopen(path, "r");
				while (f && fgets(line, sizeof line, f)) memcpy(last, line, sizeof last);
				if (f) fclose(f);
				last[strcspn(last, "\n")] = 0;
				pp_log("host peek %s", last);
			}
		}
	}
	pp_log("host sleep");
	if (!list) return 0;
	{ /* PP_FAKE_SLEEP_RUN: a command while asleep (a card changed), its argument the sleep's number from 1 */
		const char *run = getenv("PP_FAKE_SLEEP_RUN");
		char cmd[700];
		snprintf(cmd, sizeof cmd, "%s %d", run ? run : "", g_sleeps + 1);
		if (run && system(cmd) != 0) pp_log("host sleep_run failed");
	}
	{
		const char *p = list;
		for (int i = 0; i < g_sleeps && strchr(p, ','); i++) p = strchr(p, ',') + 1;
		snprintf(how, sizeof how, "%.*s", (int)strcspn(p, ","), p);
		g_sleeps++;
	}
	if (pp_chip->hdmi) {
		{ /* "~h0" / "~h1": the HDMI cable out or in while asleep (hdmi.h: the status file, and its event after the wake) */
			char *h = strstr(how, "~h");
			if (h) {
				pp_hdmi_fake_event(h[2] == '1');
				*h = 0;
			}
		}
	}
	{
		char *u = strchr(how, '/');
		if (u) {
			const char *f = getenv("PP_FAKE_PLUG_FILE");
			FILE *fh = f ? fopen(f, "w") : NULL;
			if (fh) { fprintf(fh, "%c\n", u[2] == '1' ? '1' : '0'); fclose(fh); }
			*u = 0;
		}
	}
	if (pp_on_h700()) {
		{
			char *plus;
			if ((plus = strchr(how, '+'))) {
				g_rtc_skip += atoll(plus + 1);
				*plus = 0;
			}
		}
		if (!strcmp(how, "refused")) return 0;
		if (!strcmp(how, "busy")) {
			char path[600];
			snprintf(path, sizeof path, "%s/power/suspend_stats/fail", getenv("PP_SYSFS") ? getenv("PP_SYSFS") : "");
			long long n = read_ll(path);
			if (n >= 0) write_ll(path, n + 1);
			pp_log("sleep: write mem: Resource busy");
			snprintf(how, sizeof how, "1");
		}
		fake_sysfs_sleep(!strcmp(how, "rtc1"));
		pp_fake_sleep_events(!strcmp(how, "lid") ? 0 : !strcmp(how, "lidclose") ? 1 : -1);
		if (!strcmp(how, "lid") || !strcmp(how, "rtc1")) return 1;
	}
	if (!strcmp(how, "alarm")) {
		long long now;
		pp_rtc_now(&now);
		if (g_alarm > now) g_rtc_skip += g_alarm - now;
	} else if (strcmp(how, "other")) {
		pp_fake_queue_power();
	}
	return 1;
}
#include "wifi_hook.h"
/* PP_FAKE_WIFI_SUSPEND_MS: as long as ppwifi's stop takes on the device. PP_FAKE_WIFI_PID: the pid _start returns.
 * PP_FAKE_WIFI_SUSPEND_UNTIL: a file the stop also waits for (one ppbt's stand-in makes as it starts). */
static uint64_t g_wifi_suspend_t0;
pid_t pp_wifi_suspend_start(void)
{
	pp_log("host wifi suspend");
	g_wifi_suspend_t0 = pp_now_ms();
	const char *pid = getenv("PP_FAKE_WIFI_PID");
	return pid ? (pid_t)atoi(pid) : 0;
}
int pp_wifi_suspend_wait(void)
{
	const char *ms = getenv("PP_FAKE_WIFI_SUSPEND_MS"), *until = getenv("PP_FAKE_WIFI_SUSPEND_UNTIL");
	uint64_t end = g_wifi_suspend_t0 + (ms ? (uint64_t)atoi(ms) : 0);
	while (pp_now_ms() < end) usleep(5000);
	int seen = 0;
	for (int i = 0; until && i < 2000 && !(seen = access(until, F_OK) == 0); i++) usleep(5000); /* hang guard: 10 s */
	pp_log("host wifi off%s", until ? (seen ? " until=1" : " until=0") : "");
	return 0;
}
void pp_wifi_resume(void) { pp_log("host wifi resume"); }
int pp_console_graphics(int on) { pp_log("host console %s", on ? "graphics" : "text"); return 0; }
void pp_console_text_from_signal(void) { }
void pp_rk3326_performance_on(void) { pp_log("host performance_on"); }
void pp_request(const char *what)
{
	const char *p = getenv("PAPERPLANE_REQUEST");
	pp_log("host request %s", what);
	if (p) { FILE *f = fopen(p, "w"); if (f) { fprintf(f, "%s\n", what); fclose(f); } }
}
void pp_cannot_start(const char *reason) { pp_log("host cannot_start %s", reason); }
/* PP_FAKE_KMSG: one /dev/kmsg record per line, which a test may append to; a line "EPIPE" stands for lost records. */
int pp_kmsg_open(void)
{
	const char *p = getenv("PP_FAKE_KMSG");
	return p ? open(p, O_RDONLY | O_CLOEXEC) : -1;
}

int pp_kmsg_read(int fd, char *buf, int len)
{
	int n = 0;
	char c;
	while (n < len - 1 && read(fd, &c, 1) == 1) {
		buf[n++] = c;
		if (c == '\n') break;
	}
	if (n == 6 && !memcmp(buf, "EPIPE\n", 6)) return -2;
	return n;
}

/* PP_FAKE_KERNEL_LOG: a file the tests' kernel log is read from (its last LEN bytes, as the device's). */
int pp_kernel_log(char *buf, int len)
{
	const char *p = getenv("PP_FAKE_KERNEL_LOG");
	if (!p) return snprintf(buf, (size_t)len, "host: no kernel log\n");
	FILE *f = fopen(p, "rb");
	if (!f) return -1;
	int n = (int)fread(buf, 1, (size_t)len, f);
	fclose(f);
	return n;
}
