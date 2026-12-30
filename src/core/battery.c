/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: battery, charger and panel timing, read off the input path. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "battery.h"
#include "condclock.h"
#include "device_facts.h"
#include "pp.h"
#include "testlog.h"
#include "wifi.h"

#define STATUS_EVERY_MS 5000

/* The files under class/power_supply: the platform's fixed ones (pp.h: kernel_rk3326_mainline.h),
 * or, where the device's facts give no fixed files (PP_RECORD_SUPPLIES empty:
 * pp_supplies_by_type, device_facts.h), the ones pp_battery_read puts together from find_supplies. The
 * fact only chooses: the fixed names are the menu's own, the chip's (chip.h bat_*: the H700's, whose devices' facts
 * give none, are the class's usual files, for a facts file that lists fixed files). */

static int read_text(const char *path, char *out, size_t len)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	ssize_t n = read(fd, out, len - 1);
	close(fd);
	if (n <= 0) return -1;
	out[n] = 0;
	out[strcspn(out, "\n")] = 0;
	return 0;
}

static int read_num(const char *root, const char *rel, long *v)
{
	char path[512], buf[32], *end;
	snprintf(path, sizeof path, "%s/class/power_supply/%s", root, rel);
	if (read_text(path, buf, sizeof buf) < 0) return -1;
	long n = strtol(buf, &end, 10);
	if (end == buf) return -1;
	*v = n;
	return 0;
}

/* The battery and the chargers by their "type" (pp.h), found once: the first name in order of
 * each, so the choice does not depend on the order the directory is read in. Every name and type
 * seen is logged. An empty name means none: its files are then not read. */
enum { SUP_BATTERY, SUP_USB, SUP_MAINS };
static char g_sup[3][64];
static pthread_once_t g_sup_once = PTHREAD_ONCE_INIT;

static void find_supplies(void)
{
	static const char *const types[3] = { "Battery", "USB", "Mains" };
	char dir[300], path[600], type[32], seen[400] = "";
	size_t used = 0;
	snprintf(dir, sizeof dir, "%s/class/power_supply", pp_env("PP_SYSFS", "/sys"));
	DIR *d = opendir(dir);
	struct dirent *e;
	while (d && (e = readdir(d))) {
		if (e->d_name[0] == '.' || strlen(e->d_name) >= sizeof g_sup[0]) continue;
		snprintf(path, sizeof path, "%s/%s/type", dir, e->d_name);
		if (read_text(path, type, sizeof type) < 0) snprintf(type, sizeof type, "?");
		int n = snprintf(seen + used, sizeof seen - used, "%s%s:%s", used ? "," : "", e->d_name, type);
		if (n > 0 && (size_t)n < sizeof seen - used) used += (size_t)n;
		for (int t = 0; t < 3; t++) {
			if (!strcmp(type, types[t]) && (!g_sup[t][0] || strcmp(e->d_name, g_sup[t]) < 0))
				memcpy(g_sup[t], e->d_name, strlen(e->d_name) + 1); /* shorter than g_sup[t]: above */
		}
	}
	if (d) closedir(d);
	if (!pp_testlog) return; /* test logging only (kernel_h700_mainline.h); the reads above are needed */
	pp_log_event("power_supplies", "found=%s battery=%s usb=%s mains=%s", used ? seen : "none",
	             g_sup[SUP_BATTERY][0] ? g_sup[SUP_BATTERY] : "none", g_sup[SUP_USB][0] ? g_sup[SUP_USB] : "none",
	             g_sup[SUP_MAINS][0] ? g_sup[SUP_MAINS] : "none");
}

/* "<name>/<file>", or "" (never a file) for a supply not found. */
static void sup_file(char *out, size_t len, int which, const char *file)
{
	if (g_sup[which][0]) snprintf(out, len, "%s/%s", g_sup[which], file);
	else out[0] = 0;
}

const char *pp_battery_supply(void)
{
	pthread_once(&g_sup_once, find_supplies);
	return g_sup[SUP_BATTERY];
}

void pp_battery_read(const char *root, struct pp_battery *b)
{
	char path[512], buf[32];
	long v;
	const char *capacity = pp_chip->bat_capacity, *status = pp_chip->bat_status, *voltage = pp_chip->bat_voltage,
	           *usb = pp_chip->bat_usb_online, *ac = pp_chip->bat_ac_online; /* the chip's fixed files (chip.h) */
	char sup_capacity[96], sup_status[96], sup_voltage[96], sup_ac[96], sup_usb[96];
	if (pp_supplies_by_type()) {
		pthread_once(&g_sup_once, find_supplies);
		sup_file(sup_capacity, sizeof sup_capacity, SUP_BATTERY, "capacity");
		sup_file(sup_status, sizeof sup_status, SUP_BATTERY, "status");
		sup_file(sup_voltage, sizeof sup_voltage, SUP_BATTERY, "voltage_now");
		sup_file(sup_ac, sizeof sup_ac, SUP_MAINS, "online");
		sup_file(sup_usb, sizeof sup_usb, SUP_USB, "online");
		capacity = sup_capacity;
		status = sup_status;
		voltage = sup_voltage;
		ac = sup_ac;
		usb = sup_usb;
	}
	memset(b, 0, sizeof *b);
	b->mv = -1;
	b->ac = b->usb = -1;
	if (read_num(root, capacity, &v) == 0 && v >= 0 && v <= 100) {
		b->valid = 1;
		b->percent = (int)v;
	}
	snprintf(path, sizeof path, "%s/class/power_supply/%s", root, status);
	b->status = BAT_UNKNOWN;
	if (read_text(path, buf, sizeof buf) == 0) {
		if (!strcmp(buf, "Charging")) b->status = BAT_CHARGING;
		else if (!strcmp(buf, "Discharging")) b->status = BAT_DISCHARGING;
		else if (!strcmp(buf, "Full")) b->status = BAT_FULL;
		else if (!strcmp(buf, "Not charging")) b->status = BAT_NOT_CHARGING;
	}
	if (read_num(root, voltage, &v) == 0 && v > 0) b->mv = (int)(v / 1000);
	if (ac && read_num(root, ac, &v) == 0) b->ac = v != 0;
	if (read_num(root, usb, &v) == 0) b->usb = v != 0;
}

/* On a charger: a supply online, or the battery's status other than Discharging (and not unknown). "Not charging"
 * counts too: neither driver gives it to a battery the device runs on. Linux 7.2's rk817 driver reports Discharging
 * whenever the battery's average current is below zero and "Not charging" only with it at zero or above, its charger
 * register saying off (drivers/power/supply/rk817_charger.c:447-454, rk817_bat_get_prop); the H700's AXP717 driver
 * gives "Not charging" for the battery on standby (axp20x_battery.c:453-454, axp717_battery_get_prop). On the
 * RK3326 the charger's online file stays at its value from the driver's probe: its plug-in and plug-out interrupts
 * never fire on 7.2, so it alone misses a charger
 * plugged in while the device runs ("Not charging" with rk817-charger/online=0). The bolt
 * stays the battery's Charging alone (ui.c). */
int pp_battery_plugged(const struct pp_battery *b)
{
	return b->status == BAT_CHARGING || b->status == BAT_FULL || b->status == BAT_NOT_CHARGING || b->ac == 1
	       || b->usb == 1;
}

const char *pp_battery_status_name(int status)
{
	switch (status) {
	case BAT_DISCHARGING: return "discharging";
	case BAT_CHARGING: return "charging";
	case BAT_FULL: return "full";
	case BAT_NOT_CHARGING: return "not_charging";
	default: return "unknown";
	}
}

/* What the screen shows: the voltage moves all the time and is only shown in Settings, so
 * it does not count. */
int pp_battery_same(const struct pp_battery *a, const struct pp_battery *b)
{
	return a->valid == b->valid && a->percent == b->percent && a->status == b->status
	       && pp_battery_plugged(a) == pp_battery_plugged(b);
}

/* ---- the panel's refresh rate, from the device tree ---- */

static int dt_u32(const char *dir, const char *name, uint32_t *v)
{
	char path[512];
	unsigned char b[4];
	snprintf(path, sizeof path, "%s/%s", dir, name);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	ssize_t n = read(fd, b, 4);
	close(fd);
	if (n != 4) return -1;
	*v = (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3];
	return 0;
}

/* display-timings under the DSI panel, as in PaperPlane's DTBs (dtc of
 * rk3326-pp-a10mini-v4-g7.dtb and the 4.4 trees before it): native-mode names a child
 * by phandle, and the child has clock-frequency and the porches. */
unsigned pp_dt_refresh_mhz(const char *dt_root)
{
	char base[400], child[700];
	uint32_t native, ph;
	snprintf(base, sizeof base, "%s/dsi@ff450000/panel@0/display-timings", dt_root);
	if (dt_u32(base, "native-mode", &native) < 0) return 0;
	DIR *d = opendir(base);
	if (!d) return 0;
	struct dirent *e;
	unsigned mhz = 0;
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.') continue;
		snprintf(child, sizeof child, "%s/%s", base, e->d_name);
		if (dt_u32(child, "phandle", &ph) < 0 || ph != native) continue;
		static const char *const h[] = { "hactive", "hfront-porch", "hsync-len", "hback-porch" };
		static const char *const vv[] = { "vactive", "vfront-porch", "vsync-len", "vback-porch" };
		uint32_t clk, x, ht = 0, vt = 0;
		int ok = dt_u32(child, "clock-frequency", &clk) == 0;
		for (int i = 0; i < 4 && ok; i++) {
			ok = dt_u32(child, h[i], &x) == 0; ht += x;
			ok = ok && dt_u32(child, vv[i], &x) == 0; vt += x;
		}
		if (ok && ht && vt) mhz = (unsigned)((uint64_t)clk * 1000u / ((uint64_t)ht * vt));
		break;
	}
	closedir(d);
	return mhz;
}

/* ---- the status thread ---- */

static pthread_mutex_t g_m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;
static struct pp_battery g_bat;
static int g_paused;
static int g_wake = -1;
static unsigned g_dt_mhz;
static atomic_int g_clock_set;


void pp_status_get(struct pp_battery *out)
{
	pthread_mutex_lock(&g_m);
	*out = g_bat;
	pthread_mutex_unlock(&g_m);
}

#ifdef PP_HOST
static int g_host_read; /* the first pass is done: the battery in g_bat (g_m), the Wi-Fi summary in wifi.c's copy */

int pp_status_read_host(void)
{
	pthread_mutex_lock(&g_m);
	int r = g_host_read;
	pthread_mutex_unlock(&g_m);
	return r;
}
#endif

unsigned pp_status_dt_refresh_mhz(void)
{
	pthread_mutex_lock(&g_m);
	unsigned v = g_dt_mhz;
	pthread_mutex_unlock(&g_m);
	return v;
}

void pp_status_pause(int paused)
{
	pthread_mutex_lock(&g_m);
	g_paused = paused;
	pthread_cond_signal(&g_cv);
	pthread_mutex_unlock(&g_m);
}

static void log_reading(const char *event, const struct pp_battery *b, uint64_t ms)
{
	pp_log_event(event, "pct=%d status=%s ac=%d usb=%d mv=%d read_ms=%llu", b->valid ? b->percent : -1,
	             pp_battery_status_name(b->status), b->ac, b->usb, b->mv, (unsigned long long)ms);
}

/* Seconds: the wall clock minus the clock since boot (with sleep, where there is one). */
static long long wall_minus_boot(void)
{
	struct timespec w, b;
	clock_gettime(CLOCK_REALTIME, &w);
#ifdef CLOCK_BOOTTIME
	clock_gettime(CLOCK_BOOTTIME, &b);
#else
	clock_gettime(CLOCK_MONOTONIC, &b);
#endif
	return (long long)w.tv_sec - (long long)b.tv_sec;
}

int pp_status_clock_set(void)
{
	return atomic_exchange(&g_clock_set, 0);
}

/* The Wi-Fi icon without the 5 s lag (battery.h), every device. Without it the icon can come
 * up to 5 s after the lease. Cost while it applies: one open,
 * read and close of the summary (about 200 bytes on tmpfs) and its parse, twice a second, for at
 * most 30 s per connect; nothing otherwise. */
#define STATUS_WIFI_FAST_MS 500
#define STATUS_WIFI_FAST_FOR_MS 30000
#define STATUS_WIFI_WATCH_MS 3000
static int g_wifi_watch;                /* under g_m: pp_status_wifi_watch asked */
static uint64_t g_wifi_pending_since;   /* the status thread's: on and not connected since; 0 not */
static uint64_t g_wifi_watch_until;     /* the status thread's: read closely until */
static int g_wifi_icon = -1;            /* the status thread's: the icon at the last read (wifi_icon) */

void pp_status_wifi_watch(void)
{
	pthread_mutex_lock(&g_m);
	g_wifi_watch = 1;
	pthread_cond_signal(&g_cv);
	pthread_mutex_unlock(&g_m);
}

/* After every read of the summary: the state it is in, and on the RG SP with pp_testlog a line when
 * the icon changed, with how long after ppwifi wrote the summary (its gen, uptime ms) that was (the
 * RG SP's test-boot record; not on the V4). */
static void wifi_track(int fast)
{
	struct pp_wifi_summary w;
	pp_wifi_status_get(&w);
	uint64_t now = pp_now_ms();
	int pending = (w.wifi == WIFI_ON || w.wifi == WIFI_STARTING) && !w.connected;
	if (!pending) g_wifi_pending_since = 0;
	else if (!g_wifi_pending_since) g_wifi_pending_since = now;
	if (pp_chip->sleep_tests) {
		int icon = (int)pp_wifi_icon_for(&w);
		if (icon != g_wifi_icon && g_wifi_icon >= 0 && pp_testlog) {
			struct timespec b;
#ifdef CLOCK_BOOTTIME
			clock_gettime(CLOCK_BOOTTIME, &b); /* /proc/uptime's clock, which gen is on */
#else
			clock_gettime(CLOCK_MONOTONIC, &b); /* host tests */
#endif
			long long up = (long long)b.tv_sec * 1000 + b.tv_nsec / 1000000, gen = strtoll(w.gen, NULL, 10);
			char lag[24];
			if (gen > 0) snprintf(lag, sizeof lag, "%lld", up - gen);
			else snprintf(lag, sizeof lag, "?");
			pp_log_event("wifi_icon", "icon=%s fast=%d lag_ms=%s", icon == ICON_CONNECTED ? "connected" : icon == ICON_ON ? "on" : "none",
			             fast, lag);
		}
		g_wifi_icon = icon;
	} else {
		(void)fast;
	}
}

static uint64_t fast_for_ms(void)
{
#ifdef PP_HOST
	const char *v = getenv("PP_WIFI_FAST_FOR_MS"); /* host tests: a shorter bound */
	if (v) return strtoull(v, NULL, 10);
#endif
	return STATUS_WIFI_FAST_FOR_MS;
}

static int wifi_fast(uint64_t now)
{
	if (now < g_wifi_watch_until) return 1;
	return g_wifi_pending_since && now - g_wifi_pending_since < fast_for_ms();
}

static void wifi_fast_read(long long since_pending_ms)
{
#ifdef PP_HOST
	/* Since the pending start, at the time the read was decided: what the fast window limits (the read can run later). */
	pp_log("host wifi_fast_read since_pending_ms=%lld", since_pending_ms);
#else
	(void)since_pending_ms;
#endif
	if (pp_wifi_status_poll() && g_wake >= 0) {
		char c = 1;
		if (write(g_wake, &c, 1) < 0) { /* pipe full: the UI is awake anyway */ }
	}
	wifi_track(1);
}

/* Until the next full reading (STATUS_EVERY_MS from now), a pause, or a game's end: the Wi-Fi
 * summary alone at STATUS_WIFI_FAST_MS while wifi_fast says so. g_m held on entry and exit. */
static void wifi_wait(void)
{
	uint64_t next = pp_now_ms() + STATUS_EVERY_MS;
	for (;;) {
		uint64_t now = pp_now_ms();
		if (g_paused || now >= next) return;
		if (g_wifi_watch) {
			g_wifi_watch = 0;
			if (!pp_wifi_available()) continue;
			g_wifi_watch_until = now + STATUS_WIFI_WATCH_MS;
			g_wifi_pending_since = 0; /* the 30 s start again from what comes now */
			pthread_mutex_unlock(&g_m);
			wifi_fast_read(-1);
			pthread_mutex_lock(&g_m);
			continue;
		}
		uint64_t until = next;
		if (pp_wifi_available() && wifi_fast(now) && now + STATUS_WIFI_FAST_MS < next) until = now + STATUS_WIFI_FAST_MS;
		const long long since = g_wifi_pending_since ? (long long)(now - g_wifi_pending_since) : -1;
		struct timespec ts;
		pp_cond_deadline(&ts, (int)(until - now));
		int r = pthread_cond_timedwait(&g_cv, &g_m, &ts);
		if (r == ETIMEDOUT && until < next && !g_paused && !g_wifi_watch) {
			pthread_mutex_unlock(&g_m);
			wifi_fast_read(since);
			pthread_mutex_lock(&g_m);
		}
	}
}

static void *status_main(void *arg)
{
	(void)arg;
	const char *root = pp_env("PP_SYSFS", "/sys");
	/* The V4's panel node; nothing to read on the H700 and the A133P. */
	unsigned mhz = pp_on_allwinner() ? 0 : pp_dt_refresh_mhz(pp_env("PP_DEVICE_TREE", "/proc/device-tree"));
	pp_log_event("panel_dt_refresh", "mhz=%u", mhz);
	pthread_mutex_lock(&g_m);
	g_dt_mhz = mhz;
	pthread_mutex_unlock(&g_m);

	int first = 1, have_wall = 0;
	long long last_wall = 0;
#ifdef PP_HOST
	/* Host tests only (PP_FAKE_STATUS_LATE_MS): the first readings that long late, as a busy machine can have them. */
	if (getenv("PP_FAKE_STATUS_LATE_MS")) usleep((useconds_t)atoi(getenv("PP_FAKE_STATUS_LATE_MS")) * 1000u);
#endif
	for (;;) {
		struct pp_battery b;
		uint64_t t0 = pp_now_ms();
		pp_battery_read(root, &b);
		uint64_t dt = pp_now_ms() - t0;
		pthread_mutex_lock(&g_m);
		int changed = !pp_battery_same(&b, &g_bat);
		g_bat = b;
		pthread_mutex_unlock(&g_m);
		if (first) log_reading("battery_first", &b, dt);
		else if (changed) log_reading("battery", &b, dt);
		first = 0;
		/* PaperPlane's Wi-Fi summary for the status bar (wifi.h): one small tmpfs file on this
		 * same timer, nothing at all on an image without Wi-Fi. */
		if (pp_wifi_available() && pp_wifi_status_poll()) changed = 1;
		if (pp_wifi_available()) wifi_track(0);
#ifdef PP_HOST
		pthread_mutex_lock(&g_m);
		g_host_read = 1; /* host tests only (script waitbattery): the battery's and the Wi-Fi summary's readings are in */
		pthread_mutex_unlock(&g_m);
#endif

		/* The wall clock against the boot clock: a change means the clock was set (PaperPlane's
		 * time sync), and the title bar's clock is redrawn now rather than at
		 * the next minute. The boot clock counts sleep, so a wake is not a change. */
		long long wall = wall_minus_boot();
		if (have_wall && (wall - last_wall > 1 || last_wall - wall > 1)) {
			pp_log_event("clock_set", "by_s=%lld", wall - last_wall);
			atomic_store(&g_clock_set, 1);
			changed = 1;
		}
		last_wall = wall;
		have_wall = 1;
		if (changed && g_wake >= 0) {
			char c = 1;
			if (write(g_wake, &c, 1) < 0) { /* pipe full: the UI is awake anyway */ }
		}

		/* On the monotonic clock (condclock.h): the wall clock can be stepped now. */
		pthread_mutex_lock(&g_m);
		wifi_wait();
		while (g_paused) pthread_cond_wait(&g_cv, &g_m); /* a game: read again as soon as it ends */
		pthread_mutex_unlock(&g_m);
	}
	return NULL;
}

void pp_status_start(int wake_fd)
{
	pthread_t t;
	pthread_attr_t a;
	g_wake = wake_fd;
	pp_cond_init_clock(&g_cv);
	pthread_attr_init(&a);
	pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
	pthread_attr_setstacksize(&a, 64 * 1024);
	if (pthread_create(&t, &a, status_main, NULL) != 0) pp_log("cannot start the status thread");
	pthread_attr_destroy(&a);
}
