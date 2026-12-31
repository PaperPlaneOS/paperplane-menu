/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PLATFORM=h700's device code (src/platform/linux/input_evdev.c with the gpio-keys table, the lid switch and the
 * headphone jack, src/chip/h700/kernel_h700_mainline.c, src/platform/linux/display_fb.c and src/core/blit.c) against a
 * stand-in mainline kernel: open, opendir and ioctl are wrapped (-Wl,--wrap), so the input nodes, fb0, the mixer, the
 * PCM and /proc/cmdline are answered here, and the backlight is stand-in files under PP_SYSFS. The mixer is the
 * RG SP's eight controls with Linux 7.2's types and ranges (sun4i-codec.c:1083-1090, 1888-1922) and their
 * values at boot, before any write. The PCM answers as
 * Linux 7.2's core does for the calls the tone makes; one child stalls it as the codec does with its DAC switch off.
 * The nodes are the RG SP's under ROCKNIX, with the upstream gamepad node in
 * place of ROCKNIX's joypad (src/chip/h700/kernel_h700_mainline.h). Linux only: make h700-mainline-check, run by
 * tests/run_tests_linux.sh. Exits 0 when every check passes. */
#include <dirent.h>
#include <poll.h>
#include <pthread.h>
#include <sys/wait.h>
#include <time.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <linux/ioctl.h>
#include <sound/asound.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "device_facts.h"
#include "display.h"
#include "drm_abi.h"
#include "input.h"
#include "platform.h"
#include "readahead.h"
#include "hdmi.h"
#include "kernel_h700_mainline.h" /* the H700's own (only its sources include it) */

static int g_fail, g_checks;
#define CHECK(c) do { g_checks++; if (!(c)) { fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); g_fail = 1; } } while (0)

/* What the code under test links against. pp_log_event lines are kept for the checks (the tone's
 * thread logs too, hence the lock). */
static char g_events[65536];
static pthread_mutex_t g_ev_lock = PTHREAD_MUTEX_INITIALIZER;
void pp_log(const char *fmt, ...) { (void)fmt; }
void pp_log_test_room(int on) { (void)on; }
/* main.c's: the lid events a flush dropped, in order. */
static int g_dropped[32], g_ndropped;
void pp_lid_dropped(int value) { if (g_ndropped < 32) g_dropped[g_ndropped++] = value; }
/* main.c's: a controller's node made or removed (input.h pp_input_hotplug), as told. */
static char g_pad_told[256];
void pp_input_pad_changed(const char *name, int connected)
{
	size_t n = strlen(g_pad_told);
	snprintf(g_pad_told + n, sizeof g_pad_told - n, "%s%s=%d", n ? "," : "", name, connected);
}
void pp_log_event(const char *event, const char *fmt, ...)
{
	char line[1024];
	va_list ap;
	va_start(ap, fmt);
	int n = snprintf(line, sizeof line, "%s ", event);
	vsnprintf(line + n, sizeof line - (size_t)n, fmt, ap);
	va_end(ap);
	pthread_mutex_lock(&g_ev_lock);
	strncat(g_events, line, sizeof g_events - strlen(g_events) - 2);
	strcat(g_events, "\n");
	pthread_mutex_unlock(&g_ev_lock);
}
const char *pp_env(const char *name, const char *fallback) { const char *v = getenv(name); return v ? v : fallback; }
/* ra_testlog_off's watch: once set, the clock's first reading by the read-ahead thread (the one
 * thread at nice 19, readahead.c lower_priority) is kept. After a hold has begun, that reading is
 * the one its wait_turn takes on seeing the hold: the start of its paused_ms. */
static int g_ra_watch;
static uint64_t g_ra_held_at;
uint64_t pp_now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	uint64_t ms = (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
	if (__atomic_load_n(&g_ra_watch, __ATOMIC_ACQUIRE) && !__atomic_load_n(&g_ra_held_at, __ATOMIC_ACQUIRE) &&
	    (pid_t)syscall(SYS_gettid) != getpid() && getpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid)) == 19)
		__atomic_store_n(&g_ra_held_at, ms, __ATOMIC_RELEASE);
	return ms;
}
static int has(const char *text)
{
	pthread_mutex_lock(&g_ev_lock);
	int r = strstr(g_events, text) != NULL;
	pthread_mutex_unlock(&g_ev_lock);
	return r;
}
static int count(const char *text)
{
	int n = 0;
	pthread_mutex_lock(&g_ev_lock);
	for (const char *p = g_events; (p = strstr(p, text)); p++) n++;
	pthread_mutex_unlock(&g_ev_lock);
	return n;
}
/* Waits up to 3 s for a line the tone's thread writes. */
static int wait_for(const char *text)
{
	for (int i = 0; i < 300; i++) {
		if (has(text)) return 1;
		usleep(10000);
	}
	return 0;
}
/* The same, for the n-th such line. */
static int wait_count(const char *text, int n)
{
	for (int i = 0; i < 300; i++) {
		if (count(text) >= n) return 1;
		usleep(10000);
	}
	return 0;
}

/* ---- the stand-in kernel ---- */

#define BIT(a, b) ((a)[(b) / (8 * sizeof(unsigned long))] |= 1UL << ((b) % (8 * sizeof(unsigned long))))
#define LONGS(n) (((n) + 8 * sizeof(unsigned long) - 1) / (8 * sizeof(unsigned long)))

/* The input nodes: event0 axp20x-pek, event1 the headphone jack (a switch, not the lid), event2
 * gpio-keys-volume, event3 gpio-keys-lid, event4 gpio-keys-gamepad; their files are there at the start
 * (N_BOOT_NODES). event5 and event6: a Bluetooth controller in PC mode as hid-nintendo makes it
 * (its key list, both sticks and the hat at -32767..32767 and -1..1, flat 500), and its IMU
 * node (axes only); their files are made by the hotplug check. abs: the node has the pad's axes. event7: a
 * controller with BTN_SOUTH but no BTN_EAST (not a joypad by the menu's PP_KEY_A), made by check_hotplug_in_game.
 * event8: Bluetooth headphones' AVRCP node as BlueZ's uinput makes it (volume and media keys, no gamepad button),
 * made by check_hotplug_ended_in_game. */
enum { N_NODES = 9, N_BOOT_NODES = 5 };
static struct node { int rfd, wfd; int keys[20]; int sw; const char *name; int abs; } g_node[N_NODES] = {
	{ -1, -1, { 116, 0 }, -1, "axp20x-pek", 0 },
	{ -1, -1, { 0 }, SW_HEADPHONE_INSERT, "H616 Audio Codec Headphone Jack", 0 },
	{ -1, -1, { 114, 115, 0 }, -1, "gpio-keys-volume", 0 },
	{ -1, -1, { 0 }, SW_LID, "gpio-keys-lid", 0 },
	{ -1, -1, { 304, 305, 307, 308, 310, 311, 312, 313, 314, 315, 316, 544, 545, 546, 547, 0 }, -1, "gpio-keys-gamepad", 0 },
	{ -1, -1, { 304, 305, 307, 308, 309, 310, 311, 312, 313, 314, 315, 316, 317, 318, 0 }, -1, "Pro Controller", 1 },
	{ -1, -1, { 0 }, -1, "Pro Controller (IMU)", 1 },
	{ -1, -1, { 304, 307, 308, 310, 311, 314, 315, 0 }, -1, "South Pad", 0 },
	{ -1, -1, { 114, 115, 163, 164, 165, 166, 200, 201, 0 }, -1, "Headphones (AVRCP)", 0 },
};
static int g_lid_state = 1; /* closed at the start */
static int g_jack_state;    /* no headphones at the start */

/* The mixer: numid i + 1. */
enum { N_CTL = 8 };
static struct ctl { const char *name; int type; unsigned count; long min, max; long value[2]; int writes; } g_ctls[N_CTL] = {
	{ "DAC Playback Volume", SNDRV_CTL_ELEM_TYPE_INTEGER, 1, 0, 63, { 63 }, 0 },
	{ "Line Out Playback Volume", SNDRV_CTL_ELEM_TYPE_INTEGER, 1, 0, 31, { 0 }, 0 },
	{ "Line Out Playback Switch", SNDRV_CTL_ELEM_TYPE_BOOLEAN, 2, 0, 1, { 0, 0 }, 0 },
	{ "Headphone Jack", SNDRV_CTL_ELEM_TYPE_BOOLEAN, 1, 0, 1, { 0 }, 0 },
	{ "Speaker Switch", SNDRV_CTL_ELEM_TYPE_BOOLEAN, 1, 0, 1, { 1 }, 0 },
	{ "DAC Playback Switch", SNDRV_CTL_ELEM_TYPE_BOOLEAN, 2, 0, 1, { 0, 0 }, 0 },
	{ "DAC Reversed Playback Switch", SNDRV_CTL_ELEM_TYPE_BOOLEAN, 2, 0, 1, { 0, 0 }, 0 },
	{ "Line Out Source Playback Route", SNDRV_CTL_ELEM_TYPE_ENUMERATED, 2, 0, 1, { 0, 0 }, 0 },
};
enum { CTL_DAC_VOL, CTL_LINE_VOL, CTL_LINE_SW, CTL_JACK, CTL_SPK, CTL_DAC_SW, CTL_DAC_REV, CTL_ROUTE };
static const char *const g_route_items[2] = { "Stereo", "Mono Differential" };
static int g_ctl_missing = -1; /* a control the stand-in leaves out, for one check */
static int g_ctl_open_fails;
static char g_ctl_order[64];   /* the numids written, in order */
static int g_spk_slow_ms;      /* the Speaker's power-up in a write, as with a stream running */
static pthread_mutex_t g_ctl_lock = PTHREAD_MUTEX_INITIALIZER;

/* The PCM: what the tone asked for and wrote, and its state as the kernel would report it. */
static int g_pcm_fd = -1, g_pcm_bad_params, g_pcm_bad_sw, g_pcm_prepares, g_pcm_drains, g_pcm_opens;
static long g_pcm_frames;
static int g_pcm_peak;
#define PCM_KEEP 32768 /* frames kept of what the tones wrote, from the first: the samples' checks */
static int16_t g_pcm_buf[PCM_KEEP * 2];
static int g_pcm_state, g_pcm_writes, g_pcm_stall, g_pcm_sw_refuse, g_pcm_sw_calls, g_pcm_missing;
static unsigned long g_pcm_appl, g_pcm_hw;
/* With pp_testlog=1, as on a test boot: most checks read the lines it adds (the testlog_*
 * children run without it). */
static char g_cmdline[256] = "root=/dev/mmcblk0p2 ro frontend=paperplane pp_testlog=1\n";
/* platform_linux.c's pp_cmdline_word, on the stand-in command line: the last NAME= word decides. */
int pp_cmdline_word(const char *name, char *out, size_t len)
{
	char line[sizeof g_cmdline], *save = NULL;
	size_t nlen = strlen(name);
	int found = 0;
	snprintf(line, sizeof line, "%s", g_cmdline);
	for (char *w = strtok_r(line, " \n", &save); w; w = strtok_r(NULL, " \n", &save)) {
		if (!strncmp(w, name, nlen) && w[nlen] == '=') {
			snprintf(out, len, "%s", w + nlen + 1);
			found = 1;
		}
	}
	return found;
}
static char g_input_dir[64];
/* What the code under test asked for, for the testlog_* children: mixer descriptions, values and
 * the card's name; files opened under a folder; the block queue's sysfs files (the read-ahead). */
static int g_ctl_infos, g_ctl_reads, g_card_infos, g_prefix_opens, g_sysblock_opens;
static char g_open_prefix[96];
static int g_fb_fd = -1, g_ctl_writes, g_ctl_rw_opens, g_fb_pans, g_fb_blanks;
/* The mixer: each open of controlC0 is a descriptor of its own on one stand-in file, held open from
 * the first open on (so its inode never comes back for another file), and told by that inode. The
 * set-up's open and the speaker thread's own (spk_write with -1) can be open at once, as in the
 * kernel; one remembered descriptor made the older one's writes -ENOTTY. */
static int g_ctl_hold = -1;
static struct stat g_ctl_st;
static pthread_once_t g_ctl_once = PTHREAD_ONCE_INIT;
static void ctl_hold_make(void)
{
	char tmp[] = "/tmp/h700m-ctl-XXXXXX";
	int fd = mkstemp(tmp);
	if (fd < 0) return;
	unlink(tmp);
	if (fstat(fd, &g_ctl_st) < 0) { close(fd); return; }
	g_ctl_hold = fd;
}
static int is_ctl(int fd)
{
	struct stat st;
	return g_ctl_hold >= 0 && fstat(fd, &st) == 0 && st.st_ino == g_ctl_st.st_ino && st.st_dev == g_ctl_st.st_dev;
}
static int g_fb_missing;

/* DRM: /dev/dri/card<i> is g_drm_names[i] for i < g_drm_count. PaperPlane's kernel has the display built in
 * (card0) and the GPU as a module loaded later (card1, Proposed); ROCKNIX's had them the other way
 * round (src/chip/h700/kernel_h700_mainline.h). The display answers the mode-setting calls the menu makes,
 * with the panel's mode: 720x480, 26 MHz, 813 x 533 in all (about 60.0006 Hz). Panfrost has no KMS: any mode call
 * on it is a failure here. A card is told by the inode of the file that stands in for it. */
enum { DRM_MAX = 4, CRTC_ID = 40, CONN_ID = 50, ENC_ID = 45, FBDEV_FB = 10, OUR_FB = 77, GAME_FB = 123 };
static const char *g_drm_names[DRM_MAX] = { "sun4i-drm", "panfrost" };
static int g_drm_count;                    /* no card until a check says */
static struct { dev_t dev; ino_t ino; int card; } g_drm_files[64];
static int g_drm_nfiles, g_drm_opens, g_drm_bad, g_drm_master, g_drm_setcrtc, g_drm_rmfb, g_drm_destroy, g_drm_last_fd = -1;
static uint32_t g_crtc_fb = FBDEV_FB;
/* HDMI connected, listed before the panel, with a 720x480 mode of its own (CEA 480p: 858 x 525 in
 * all): never picked (display_fb.c builtin_type). On the device the panel comes first (pp_display). */
enum { HDMI_CONN_ID = 52 };
static int g_hdmi_first;
/* g_orient is the enum value (0 Normal, 2 Left Side Up, 3 Right Side Up). */
static int g_portrait, g_orient, g_prop_reads, g_prop_fail;
/* HDMI (src/core/hdmi.h): the RG SP's TV set-up: the panel's CRTC and the TCON TV's,
 * the HDMI connector after the panel with one encoder that can drive either CRTC, and a TV's list (17 modes; the
 * 1280x720 ones and the preferred 1920x1200 from a real TV's list, the rest of the list made up here). The
 * kernel copies a list only into a buffer that holds it all (drm_connector.c); a call with count_modes 0 would
 * probe (the EDID read): counted, and never wanted. Each CRTC's state is kept: lit (fb, connector, mode) or off. */
enum { TV_CRTC_ID = 41, TV_ENC_ID = 46, TV_FB = 78 };
static int g_tv_rig, g_tv_connected, g_hdmi_probes, g_tv_bad, g_tv_dumb_w, g_planes_set;
static struct { uint32_t fb, conn; struct drm_mode_modeinfo mode; int lit; } g_crtc_state[2]; /* panel, TV */
static char g_crtc_order[64]; /* "P0" panel off, "P1" on, "T0", "T1": the SETCRTCs in order */
static struct drm_mode_modeinfo tv_mode(int w, int h, int clock, int ht, int vt, int flags, int type)
{
	struct drm_mode_modeinfo m;
	memset(&m, 0, sizeof m);
	m.hdisplay = (uint16_t)w;
	m.vdisplay = (uint16_t)h;
	m.clock = (uint32_t)clock;
	m.htotal = (uint16_t)ht;
	m.vtotal = (uint16_t)vt;
	m.flags = (uint32_t)flags;
	m.type = (uint32_t)type;
	snprintf(m.name, sizeof m.name, "%dx%d", w, h);
	return m;
}
static int tv_modes(struct drm_mode_modeinfo *out)
{
	int n = 0;
	out[n++] = tv_mode(1920, 1200, 154000, 2080, 1235, 0x9, 0x48);
	out[n++] = tv_mode(1920, 1080, 148500, 2200, 1125, 0x5, 0x40);
	out[n++] = tv_mode(1920, 1080, 74250, 2200, 1125, 0x15, 0x40); /* interlaced */
	out[n++] = tv_mode(1600, 1200, 162000, 2160, 1250, 0x5, 0x40);
	out[n++] = tv_mode(1280, 1024, 108000, 1688, 1066, 0x5, 0x40);
	out[n++] = tv_mode(1280, 720, 74250, 1980, 750, 0x5, 0x40);   /* 50 Hz */
	out[n++] = tv_mode(1280, 720, 74176, 1650, 750, 0x5, 0x40);   /* 59.94 Hz */
	out[n++] = tv_mode(1280, 720, 74250, 1650, 750, 0x5, 0x40);   /* 60.000 Hz: pp_hdmi_pick's choice */
	out[n++] = tv_mode(1024, 768, 65000, 1344, 806, 0xa, 0x40);
	out[n++] = tv_mode(800, 600, 40000, 1056, 628, 0x5, 0x40);
	out[n++] = tv_mode(720, 576, 27000, 864, 625, 0xa, 0x40);
	out[n++] = tv_mode(720, 480, 27000, 858, 525, 0xa, 0x40);
	out[n++] = tv_mode(640, 480, 25175, 800, 525, 0xa, 0x40);
	out[n++] = tv_mode(640, 480, 25200, 800, 525, 0xa, 0x40);
	out[n++] = tv_mode(640, 480, 31500, 832, 520, 0xa, 0x40);
	out[n++] = tv_mode(1440, 900, 106500, 1904, 932, 0x6, 0x40);
	out[n++] = tv_mode(1680, 1050, 146250, 2240, 1089, 0x6, 0x40);
	return n;
}
static struct drm_mode_modeinfo panel_mode(void)
{
	struct drm_mode_modeinfo m;
	memset(&m, 0, sizeof m);
	if (g_portrait) { /* the RG28XX's table: 27 MHz, 625x720 */
		m.clock = 27000;
		m.hdisplay = 480;
		m.htotal = 625;
		m.vdisplay = 640;
		m.vtotal = 720;
		m.type = DRM_MODE_TYPE_PREFERRED;
		snprintf(m.name, sizeof m.name, "480x640");
		return m;
	}
	m.clock = 26000;
	m.hdisplay = 720;
	m.htotal = 813;
	m.vdisplay = 480;
	m.vtotal = 533;
	m.type = DRM_MODE_TYPE_PREFERRED;
	snprintf(m.name, sizeof m.name, "720x480");
	return m;
}
/* The panel's first mode set holds the lock that a card's open takes: while it runs, an open waits. */
static pthread_mutex_t g_mode_set_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_mode_set_cond = PTHREAD_COND_INITIALIZER;
static int g_mode_set_runs, g_mode_set_waiters;
static void mode_set_wait(void)
{
	pthread_mutex_lock(&g_mode_set_lock);
	g_mode_set_waiters++;
	pthread_cond_broadcast(&g_mode_set_cond);
	while (g_mode_set_runs) pthread_cond_wait(&g_mode_set_cond, &g_mode_set_lock);
	g_mode_set_waiters--;
	pthread_mutex_unlock(&g_mode_set_lock);
}
static int drm_card_of(int fd)
{
	struct stat st;
	if (fstat(fd, &st) < 0) return -1;
	for (int i = g_drm_nfiles - 1; i >= 0; i--) /* the newest: a closed file's inode comes back */
		if (g_drm_files[i].ino == st.st_ino && g_drm_files[i].dev == st.st_dev) return g_drm_files[i].card;
	return -1;
}

/* js0: joydev's numbering of the gamepad's keys (Linux 7.2 drivers/input/joydev.c:953-965: the
 * codes from BTN_JOYSTICK up to KEY_MAX ascending, then BTN_MISC up to BTN_JOYSTICK). */
static int g_js_fd = -1, g_js_missing;

DIR *__real_opendir(const char *path);
DIR *__wrap_opendir(const char *path)
{
	return __real_opendir(!strcmp(path, "/dev/input") ? g_input_dir : path);
}
int __real_inotify_add_watch(int fd, const char *path, uint32_t mask);
int __wrap_inotify_add_watch(int fd, const char *path, uint32_t mask)
{
	return __real_inotify_add_watch(fd, !strcmp(path, "/dev/input") ? g_input_dir : path, mask);
}

/* evdev gives every open a queue of its own. A node's first open has the pipe; a later one gets no event here. */
int __real_open(const char *path, int flags, ...);
static const char *g_status_kept; /* the connector's status file: what is written to it goes nowhere, as in the kernel's */
static int g_queue_fd[N_NODES], g_later_fd[N_NODES];
static int queue_open(int k)
{
	struct stat a, b;
	const int fd = g_queue_fd[k];
	if (!fd || fd == g_node[k].rfd || fd == g_node[k].wfd) return 0; /* closed, its number a new pipe's */
	return fstat(fd, &a) == 0 && fstat(g_node[k].rfd, &b) == 0 && a.st_ino == b.st_ino && a.st_dev == b.st_dev;
}

static int node_open(int k)
{
	if (queue_open(k)) return g_later_fd[k] = __real_open("/dev/null", O_RDONLY);
	return g_queue_fd[k] = dup(g_node[k].rfd);
}

int __wrap_open(const char *path, int flags, ...)
{
	va_list ap;
	va_start(ap, flags);
	int mode = va_arg(ap, int);
	va_end(ap);
	int k;
	if (g_open_prefix[0] && !strncmp(path, g_open_prefix, strlen(g_open_prefix))) g_prefix_opens++;
	if (!strncmp(path, "/sys/dev/block/", 15)) g_sysblock_opens++;
	if (g_status_kept && (flags & O_ACCMODE) != O_RDONLY && !strcmp(path, g_status_kept)) path = "/dev/null";
	if (sscanf(path, "/dev/input/event%d", &k) == 1 && k >= 0 && k < N_NODES) return node_open(k);
	if (sscanf(path, "/dev/dri/card%d", &k) == 1) {
		if (k < 0 || k >= g_drm_count || k >= DRM_MAX) { errno = ENOENT; return -1; }
		mode_set_wait();
		char tmp[] = "/tmp/h700m-drm-XXXXXX";
		int fd = mkstemp(tmp);
		unlink(tmp);
		struct stat st;
		if (fd < 0 || ftruncate(fd, g_tv_rig ? 1280 * 720 * 4 : 720 * 480 * 4) < 0 || fstat(fd, &st) < 0 || g_drm_nfiles == 64)
			return -1;
		g_drm_files[g_drm_nfiles].dev = st.st_dev;
		g_drm_files[g_drm_nfiles].ino = st.st_ino;
		g_drm_files[g_drm_nfiles++].card = k;
		g_drm_opens++;
		g_drm_last_fd = fd;
		return fd;
	}
	if (!strcmp(path, "/dev/input/js0")) {
		if (g_js_missing) { errno = ENOENT; return -1; }
		return g_js_fd = __real_open("/dev/zero", O_RDONLY);
	}
	if (!strcmp(path, "/dev/fb0")) {
		if (g_fb_missing) { errno = ENOENT; return -1; }
		char tmp[] = "/tmp/h700m-fb-XXXXXX";
		g_fb_fd = mkstemp(tmp);
		unlink(tmp);
		if (ftruncate(g_fb_fd, 720 * 480 * 4) < 0) return -1;
		struct stat st; /* a new file can reuse a closed card's inode */
		if (fstat(g_fb_fd, &st) == 0)
			for (int i = 0; i < g_drm_nfiles; i++)
				if (g_drm_files[i].ino == st.st_ino && g_drm_files[i].dev == st.st_dev) g_drm_files[i].ino = 0;
		return g_fb_fd;
	}
	if (!strcmp(path, "/dev/snd/controlC0")) {
		if (g_ctl_open_fails) { errno = ENOENT; return -1; }
		if ((flags & O_ACCMODE) != O_RDONLY) g_ctl_rw_opens++;
		pthread_once(&g_ctl_once, ctl_hold_make);
		return g_ctl_hold < 0 ? -1 : dup(g_ctl_hold);
	}
	if (!strcmp(path, "/dev/snd/pcmC0D0p")) {
		if (g_pcm_missing) { errno = ENOENT; return -1; }
		g_pcm_opens++;
		g_pcm_state = SNDRV_PCM_STATE_OPEN;
		g_pcm_appl = g_pcm_hw = 0;
		g_pcm_writes = 0;
		CHECK((flags & O_ACCMODE) == O_WRONLY && (flags & O_NONBLOCK));
		return g_pcm_fd = __real_open("/dev/null", O_WRONLY);
	}
	if (!strcmp(path, "/proc/cmdline")) {
		char tmp[] = "/tmp/h700m-cmdline-XXXXXX";
		int fd = mkstemp(tmp);
		unlink(tmp);
		if (write(fd, g_cmdline, strlen(g_cmdline)) < 0 || lseek(fd, 0, SEEK_SET) < 0) return -1;
		return fd;
	}
	return __real_open(path, flags, mode);
}

/* What Recent games in a game asks of each node (input.h pp_input_game_watch, pp_input_grab): the event mask of the
 * types (EVIOCSMASK type 0) and of the keys, the grab, and the keys held (EVIOCGKEY). */
static struct { unsigned long types, keys[KEY_CNT / (8 * sizeof(long)) + 1], abs[ABS_CNT / (8 * sizeof(long)) + 1]; int masks, grabbed, held, hat_y, stick_y; } g_ask[N_NODES];
#define ASKED_KEY(k, c) (g_ask[k].keys[(c) / (8 * sizeof(long))] >> ((c) % (8 * sizeof(long))) & 1)

/* As Linux 7.2's evdev_handle_get_val: the answer takes the queue's waiting key events with it. */
static void drop_queued_keys(struct node *n)
{
	struct input_event e[32], keep[32];
	int kept = 0;
	ssize_t got = read(n->rfd, e, sizeof e);
	for (ssize_t i = 0; i < got / (ssize_t)sizeof e[0]; i++)
		if (e[i].type != EV_KEY) keep[kept++] = e[i];
	if (kept && write(n->wfd, keep, (size_t)kept * sizeof keep[0]) < 0) CHECK(0);
}

int __real_ioctl(int fd, unsigned long req, ...);
int __wrap_ioctl(int fd, unsigned long req, ...)
{
	va_list ap;
	va_start(ap, req);
	void *arg = va_arg(ap, void *);
	va_end(ap);
	/* An input node: dup'd fds share the pipe, so compare by the pipe's inode. */
	struct stat st, nst;
	struct node *n = NULL;
	int later = 0;
	if (fstat(fd, &st) == 0) {
		for (int i = 0; i < N_NODES; i++)
			if (g_later_fd[i] == fd && fd && S_ISCHR(st.st_mode)) { n = &g_node[i]; later = 1; }
		for (int i = 0; i < N_NODES; i++)
			if (fstat(g_node[i].rfd, &nst) == 0 && nst.st_ino == st.st_ino && nst.st_dev == st.st_dev) n = &g_node[i];
	}
	if (n) {
		unsigned size = _IOC_SIZE(req);
		if (_IOC_TYPE(req) == 'E' && _IOC_NR(req) == 0x20 + EV_KEY) { /* EVIOCGBIT(EV_KEY) */
			memset(arg, 0, size);
			for (int i = 0; n->keys[i]; i++) BIT((unsigned long *)arg, n->keys[i]);
			return 0;
		}
		if (_IOC_TYPE(req) == 'E' && _IOC_NR(req) == 0x20 + EV_SW) { /* EVIOCGBIT(EV_SW) */
			memset(arg, 0, size);
			if (n->sw >= 0) BIT((unsigned long *)arg, n->sw);
			return 0;
		}
		if (_IOC_TYPE(req) == 'E' && _IOC_NR(req) == 0x1b) { /* EVIOCGSW */
			memset(arg, 0, size);
			if (n->sw == SW_LID && g_lid_state) BIT((unsigned long *)arg, SW_LID);
			if (n->sw == SW_HEADPHONE_INSERT && g_jack_state) BIT((unsigned long *)arg, SW_HEADPHONE_INSERT);
			return 0;
		}
		if (_IOC_TYPE(req) == 'E' && _IOC_NR(req) == 0x06) { /* EVIOCGNAME */
			snprintf(arg, size, "%s", n->name);
			return (int)strlen(n->name) + 1;
		}
		const int k = (int)(n - g_node);
		if (_IOC_TYPE(req) == 'E' && _IOC_NR(req) == 0x18) { /* EVIOCGKEY */
			memset(arg, 0, size);
			if (g_ask[k].held) BIT((unsigned long *)arg, g_ask[k].held);
			if (!later) drop_queued_keys(n);
			return 0;
		}
		if (_IOC_TYPE(req) == 'E' && _IOC_NR(req) == 0x90) { /* EVIOCGRAB: its argument is the value */
			g_ask[k].grabbed = arg != NULL;
			return 0;
		}
		if (_IOC_TYPE(req) == 'E' && _IOC_NR(req) == 0x93) { /* EVIOCSMASK */
			const struct input_mask *m = arg;
			if (later) return 0;
			const void *codes = (const void *)(uintptr_t)m->codes_ptr;
			g_ask[k].masks++;
			if (m->type == 0) memcpy(&g_ask[k].types, codes, sizeof g_ask[k].types);
			else if (m->type == EV_KEY) memcpy(g_ask[k].keys, codes, m->codes_size < sizeof g_ask[k].keys ? m->codes_size : sizeof g_ask[k].keys);
			else if (m->type == EV_ABS) memcpy(g_ask[k].abs, codes, m->codes_size < sizeof g_ask[k].abs ? m->codes_size : sizeof g_ask[k].abs);
			return 0;
		}
		if (_IOC_TYPE(req) == 'E' && _IOC_NR(req) == 0x20 + EV_ABS) { /* EVIOCGBIT(EV_ABS) */
			memset(arg, 0, size);
			static const int axes[] = { ABS_X, ABS_Y, ABS_RX, ABS_RY, ABS_HAT0X, ABS_HAT0Y };
			if (n->abs)
				for (int a = 0; a < 6; a++) BIT((unsigned long *)arg, axes[a]);
			return 0;
		}
		if (_IOC_TYPE(req) == 'E' && _IOC_NR(req) >= 0x40 && _IOC_NR(req) < 0x40 + ABS_CNT && n->abs) { /* EVIOCGABS */
			struct input_absinfo *ai = arg;
			int a = (int)_IOC_NR(req) - 0x40, hat = a == ABS_HAT0X || a == ABS_HAT0Y;
			memset(ai, 0, sizeof *ai);
			ai->minimum = hat ? -1 : -32767;
			ai->maximum = hat ? 1 : 32767;
			ai->flat = hat ? 0 : 500;
			if (a == ABS_HAT0Y) ai->value = g_ask[k].hat_y;
			if (a == ABS_Y) ai->value = g_ask[k].stick_y;
			return 0;
		}
		errno = EINVAL;
		return -1;
	}
	int card = drm_card_of(fd);
	if (card >= 0) {
		if (req == DRM_IOCTL_VERSION) {
			struct drm_version *v = arg;
			size_t len = strlen(g_drm_names[card]);
			memcpy(v->name, g_drm_names[card], v->name_len < len ? v->name_len : len);
			v->name_len = len;
			return 0;
		}
		if (strcmp(g_drm_names[card], "sun4i-drm")) { g_drm_bad++; errno = EOPNOTSUPP; return -1; } /* no KMS */
		if (req == DRM_IOCTL_SET_MASTER) { if (g_drm_master < 0) { errno = EBUSY; return -1; } g_drm_master = 1; return 0; }
		if (req == DRM_IOCTL_DROP_MASTER) { g_drm_master = 0; return 0; }
		if (g_tv_rig) { /* the HDMI TV rig (above) */
			/* The overlay planes (no universal planes asked: no primary listed), as Linux 7.2 with PaperPlane's
			 * 0002-* answers: any plane whose size changes is refused, -ERANGE (sun50i_planes.c scaler_mask 0). */
			if (_IOC_NR(req) == 0xB5) { /* GETPLANERESOURCES: 3 overlays */
				struct { uint64_t ptr; uint32_t n; } *pr = arg;
				if (pr->ptr && pr->n >= 3) { uint32_t *ids = (uint32_t *)(uintptr_t)pr->ptr; ids[0] = 90; ids[1] = 91; ids[2] = 92; }
				pr->n = 3;
				return 0;
			}
			if (_IOC_NR(req) == 0xB6) { /* GETPLANE: 90 the panel's, 91 the TV's (free), 92 the TV's (in use) */
				uint32_t *gp = arg; /* plane_id, crtc_id, fb_id, possible_crtcs, ... */
				if (gp[0] < 90 || gp[0] > 92) { errno = ENOENT; return -1; }
				gp[1] = gp[0] == 92 ? TV_CRTC_ID : 0;
				gp[2] = gp[0] == 92 ? 99 : 0;
				gp[3] = gp[0] == 90 ? 1 : 2;
				return 0;
			}
			if (_IOC_NR(req) == 0xB7) { /* SETPLANE */
				uint32_t *sp = arg; /* plane, crtc, fb, flags, x, y, w, h, src x, y, h, w */
				g_planes_set++;
				if (sp[0] != 91) { g_tv_bad++; errno = EINVAL; return -1; }
				if (!sp[2]) return 0;
				if (sp[1] != TV_CRTC_ID || sp[2] != TV_FB) g_tv_bad++;
				if (sp[6] != sp[11] >> 16 || sp[7] != sp[10] >> 16) { errno = ERANGE; return -1; }
				return 0;
			}
			if (req == DRM_IOCTL_MODE_GETRESOURCES) {
				struct drm_mode_card_res *r = arg;
				uint32_t *ids = (uint32_t *)(uintptr_t)r->connector_id_ptr, *crtcs = (uint32_t *)(uintptr_t)r->crtc_id_ptr;
				if (ids && r->count_connectors >= 2) { ids[0] = CONN_ID; ids[1] = HDMI_CONN_ID; }
				if (crtcs && r->count_crtcs >= 2) { crtcs[0] = CRTC_ID; crtcs[1] = TV_CRTC_ID; }
				r->count_connectors = r->count_crtcs = r->count_encoders = 2;
				r->count_fbs = 0;
				return 0;
			}
			if (req == DRM_IOCTL_MODE_GETCONNECTOR) {
				struct drm_mode_get_connector *c = arg;
				if (c->connector_id == HDMI_CONN_ID) {
					struct drm_mode_modeinfo all[32];
					int n = g_tv_connected ? tv_modes(all) : 0;
					if (c->count_modes == 0) g_hdmi_probes++;
					if (c->modes_ptr && c->count_modes >= (uint32_t)n)
						memcpy((void *)(uintptr_t)c->modes_ptr, all, (size_t)n * sizeof all[0]);
					if (c->encoders_ptr && c->count_encoders >= 1) *(uint32_t *)(uintptr_t)c->encoders_ptr = TV_ENC_ID;
					c->count_modes = (uint32_t)n;
					c->count_encoders = 1;
					c->connection = g_tv_connected ? 1 : 2;
					c->connector_type = 11;
					c->encoder_id = g_crtc_state[1].lit ? TV_ENC_ID : 0;
					return 0;
				}
				if (c->connector_id != CONN_ID) { errno = ENOENT; return -1; }
				if (c->modes_ptr && c->count_modes >= 1) *(struct drm_mode_modeinfo *)(uintptr_t)c->modes_ptr = panel_mode();
				if (c->encoders_ptr && c->count_encoders >= 1) *(uint32_t *)(uintptr_t)c->encoders_ptr = ENC_ID;
				c->count_modes = 1;
				c->count_encoders = 1;
				c->connection = 1; /* the panel: always connected, lit or not */
				c->connector_type = 0;
				c->encoder_id = g_crtc_state[0].lit ? ENC_ID : 0;
				return 0;
			}
			if (req == DRM_IOCTL_MODE_GETENCODER) {
				struct drm_mode_get_encoder *e = arg;
				if (e->encoder_id == ENC_ID) { e->crtc_id = g_crtc_state[0].lit ? CRTC_ID : 0; e->possible_crtcs = 1; return 0; }
				if (e->encoder_id == TV_ENC_ID) { e->crtc_id = g_crtc_state[1].lit ? TV_CRTC_ID : 0; e->possible_crtcs = 3; return 0; }
				errno = ENOENT;
				return -1;
			}
			if (req == DRM_IOCTL_MODE_GETCRTC) {
				struct drm_mode_crtc *c = arg;
				int k = c->crtc_id == CRTC_ID ? 0 : c->crtc_id == TV_CRTC_ID ? 1 : -1;
				if (k < 0) { errno = ENOENT; return -1; }
				c->fb_id = g_crtc_state[k].lit ? g_crtc_state[k].fb : 0;
				c->mode_valid = (uint32_t)g_crtc_state[k].lit;
				c->mode = g_crtc_state[k].mode;
				return 0;
			}
			if (req == DRM_IOCTL_MODE_CREATE_DUMB) {
				struct drm_mode_create_dumb *d = arg;
				if (!((d->width == 720 && d->height == 480) || (d->width == 1280 && d->height == 720)) || d->bpp != 32) g_tv_bad++;
				d->handle = d->width == 1280 ? 2 : 1;
				d->pitch = d->width * 4;
				d->size = (uint64_t)d->pitch * d->height;
				if (d->width == 1280) g_tv_dumb_w = 1280;
				return 0;
			}
			if (req == DRM_IOCTL_MODE_ADDFB) {
				struct drm_mode_fb_cmd *f = arg;
				f->fb_id = f->handle == 2 ? TV_FB : OUR_FB;
				return 0;
			}
			if (req == DRM_IOCTL_MODE_MAP_DUMB) { ((struct drm_mode_map_dumb *)arg)->offset = 0; return 0; }
			if (req == DRM_IOCTL_MODE_SETCRTC) {
				struct drm_mode_crtc *c = arg;
				if (g_drm_master != 1) { errno = EACCES; return -1; }
				int k = c->crtc_id == CRTC_ID ? 0 : c->crtc_id == TV_CRTC_ID ? 1 : -1;
				if (k < 0) { g_tv_bad++; errno = EINVAL; return -1; }
				int on = c->fb_id != 0;
				if (on) {
					uint32_t conn = c->count_connectors == 1 ? *(uint32_t *)(uintptr_t)c->set_connectors_ptr : 0;
					/* The panel's CRTC with the panel and its own mode; the TV's with HDMI, a mode of the TV's list. */
					if (!c->mode_valid || (k == 0 && (conn != CONN_ID || c->mode.htotal != 813)) ||
					    (k == 1 && (conn != HDMI_CONN_ID || !g_tv_connected)))
						g_tv_bad++;
					/* One output at a time: never both lit. */
					if (g_crtc_state[!k].lit) g_tv_bad++;
					g_crtc_state[k].fb = c->fb_id;
					g_crtc_state[k].conn = conn;
					g_crtc_state[k].mode = c->mode;
				} else if (c->count_connectors || c->mode_valid) {
					g_tv_bad++;
				}
				g_crtc_state[k].lit = on;
				size_t used = strlen(g_crtc_order);
				if (used + 3 < sizeof g_crtc_order) snprintf(g_crtc_order + used, sizeof g_crtc_order - used, "%c%d", k ? 'T' : 'P', on);
				g_drm_setcrtc++;
				return 0;
			}
			if (req == DRM_IOCTL_MODE_RMFB) { g_drm_rmfb++; return 0; }
			if (req == DRM_IOCTL_MODE_DESTROY_DUMB) { g_drm_destroy++; return 0; }
			g_tv_bad++;
			errno = EINVAL;
			return -1;
		}
		if (req == DRM_IOCTL_MODE_OBJ_GETPROPERTIES) { /* the panel's connector: DPMS (41) and panel orientation (42) */
			struct drm_mode_obj_get_properties *op = arg;
			g_prop_reads++;
			if (g_prop_fail) { errno = EIO; return -1; }
			if (op->obj_type != PP_DRM_MODE_OBJECT_CONNECTOR || op->obj_id != CONN_ID) { g_drm_bad++; errno = EINVAL; return -1; }
			if (op->count_props >= 2 && op->props_ptr && op->prop_values_ptr) {
				uint32_t *ids = (uint32_t *)(uintptr_t)op->props_ptr;
				uint64_t *vals = (uint64_t *)(uintptr_t)op->prop_values_ptr;
				ids[0] = 41, vals[0] = 0;
				ids[1] = 42, vals[1] = (uint64_t)g_orient;
			}
			op->count_props = 2;
			return 0;
		}
		if (req == DRM_IOCTL_MODE_GETPROPERTY) {
			static const char *const orient[] = { "Normal", "Upside Down", "Left Side Up", "Right Side Up" };
			struct drm_mode_get_property *gp = arg;
			g_prop_reads++;
			if (gp->prop_id != 41 && gp->prop_id != 42) { g_drm_bad++; errno = ENOENT; return -1; }
			uint32_t n = gp->prop_id == 41 ? 1 : 4;
			snprintf(gp->name, sizeof gp->name, "%s", gp->prop_id == 41 ? "DPMS" : "panel orientation");
			if (gp->enum_blob_ptr && gp->count_enum_blobs >= n) {
				struct drm_mode_property_enum *en = (struct drm_mode_property_enum *)(uintptr_t)gp->enum_blob_ptr;
				for (uint32_t k = 0; k < n; k++) {
					en[k].value = k;
					snprintf(en[k].name, sizeof en[k].name, "%s", gp->prop_id == 41 ? "On" : orient[k]);
				}
			}
			gp->count_enum_blobs = n;
			gp->count_values = 0;
			return 0;
		}
		if (req == DRM_IOCTL_MODE_GETRESOURCES) {
			struct drm_mode_card_res *r = arg;
			uint32_t *ids = (uint32_t *)(uintptr_t)r->connector_id_ptr;
			if (g_hdmi_first) {
				if (ids && r->count_connectors >= 2) { ids[0] = HDMI_CONN_ID; ids[1] = CONN_ID; }
			} else if (ids && r->count_connectors >= 1) {
				ids[0] = CONN_ID;
			}
			if (r->crtc_id_ptr && r->count_crtcs >= 1) *(uint32_t *)(uintptr_t)r->crtc_id_ptr = CRTC_ID;
			r->count_connectors = g_hdmi_first ? 2 : 1;
			r->count_crtcs = r->count_encoders = 1;
			r->count_fbs = 0;
			return 0;
		}
		if (req == DRM_IOCTL_MODE_GETCONNECTOR) {
			struct drm_mode_get_connector *c = arg;
			if (g_hdmi_first && c->connector_id == HDMI_CONN_ID) {
				struct drm_mode_modeinfo m = panel_mode();
				m.clock = 27000; m.htotal = 858; m.vtotal = 525;
				if (c->modes_ptr && c->count_modes >= 1) *(struct drm_mode_modeinfo *)(uintptr_t)c->modes_ptr = m;
				c->count_modes = 1;
				c->connection = 1;
				c->connector_type = 11; /* DRM_MODE_CONNECTOR_HDMIA, dw-hdmi.c */
				c->encoder_id = ENC_ID + 1;
				return 0;
			}
			if (c->connector_id != CONN_ID) { errno = ENOENT; return -1; }
			if (c->modes_ptr && c->count_modes >= 1) *(struct drm_mode_modeinfo *)(uintptr_t)c->modes_ptr = panel_mode();
			c->count_modes = 1;
			c->connection = 1;
			c->connector_type = 0; /* DRM_MODE_CONNECTOR_Unknown: the panel on the TCON's RGB output, sun4i_rgb.c */
			c->encoder_id = ENC_ID;
			return 0;
		}
		if (req == DRM_IOCTL_MODE_GETENCODER) {
			struct drm_mode_get_encoder *e = arg;
			if (e->encoder_id != ENC_ID) { errno = ENOENT; return -1; }
			e->crtc_id = CRTC_ID;
			return 0;
		}
		if (req == DRM_IOCTL_MODE_GETCRTC) {
			struct drm_mode_crtc *c = arg;
			if (c->crtc_id != CRTC_ID) { errno = ENOENT; return -1; }
			c->fb_id = g_crtc_fb;
			c->mode_valid = 1;
			c->mode = panel_mode();
			return 0;
		}
		if (req == DRM_IOCTL_MODE_CREATE_DUMB) {
			struct drm_mode_create_dumb *d = arg;
			struct drm_mode_modeinfo pm = panel_mode();
			if (d->width != pm.hdisplay || d->height != pm.vdisplay || d->bpp != 32) g_drm_bad++;
			d->handle = 1;
			d->pitch = pm.hdisplay * 4u;
			d->size = (uint64_t)pm.hdisplay * pm.vdisplay * 4;
			return 0;
		}
		if (req == DRM_IOCTL_MODE_ADDFB) {
			struct drm_mode_fb_cmd *f = arg;
			if (f->depth != 24 || f->bpp != 32 || f->pitch != panel_mode().hdisplay * 4u || f->handle != 1) g_drm_bad++;
			f->fb_id = OUR_FB;
			return 0;
		}
		if (req == DRM_IOCTL_MODE_MAP_DUMB) { ((struct drm_mode_map_dumb *)arg)->offset = 0; return 0; }
		if (req == DRM_IOCTL_MODE_SETCRTC) {
			struct drm_mode_crtc *c = arg;
			if (g_drm_master != 1) { errno = EACCES; return -1; } /* a master's call */
			if (c->crtc_id != CRTC_ID || c->count_connectors != 1 || *(uint32_t *)(uintptr_t)c->set_connectors_ptr != CONN_ID
			    || !c->mode_valid || c->mode.htotal != panel_mode().htotal)
				g_drm_bad++;
			g_crtc_fb = c->fb_id;
			g_drm_setcrtc++;
			return 0;
		}
		if (req == DRM_IOCTL_MODE_RMFB) { g_drm_rmfb++; return 0; }
		if (req == DRM_IOCTL_MODE_DESTROY_DUMB) { g_drm_destroy++; return 0; }
		g_drm_bad++;
		errno = EINVAL;
		return -1;
	}
	if (fd == g_js_fd && _IOC_TYPE(req) == 'j') {
		const int *keys = g_node[4].keys; /* gpio-keys-gamepad */
		uint16_t map[KEY_MAX - BTN_MISC + 1];
		int n = 0;
		for (int code = BTN_JOYSTICK; code <= KEY_MAX; code++)
			for (int i = 0; keys[i]; i++) if (keys[i] == code) map[n++] = (uint16_t)code;
		for (int code = BTN_MISC; code < BTN_JOYSTICK; code++)
			for (int i = 0; keys[i]; i++) if (keys[i] == code) map[n++] = (uint16_t)code;
		unsigned size = _IOC_SIZE(req);
		switch (_IOC_NR(req)) {
		case 0x13: snprintf(arg, size, "gpio-keys-gamepad"); return (int)strlen("gpio-keys-gamepad") + 1; /* JSIOCGNAME */
		case 0x11: *(uint8_t *)arg = 0; return 0;                                                       /* JSIOCGAXES */
		case 0x12: *(uint8_t *)arg = (uint8_t)n; return 0;                                              /* JSIOCGBUTTONS */
		case 0x34: memset(arg, 0, size); memcpy(arg, map, (size_t)n * 2 < size ? (size_t)n * 2 : size); return (int)size;
		case 0x32: memset(arg, 0, size); return (int)size;                                              /* JSIOCGAXMAP */
		}
		errno = EINVAL;
		return -1;
	}
	if (fd == g_fb_fd && req == FBIOGET_VSCREENINFO) { /* the RG SP's fb0: 720x480, virtual 720x480, 32 bpp; 480x640 when portrait */
		struct fb_var_screeninfo *v = arg;
		memset(v, 0, sizeof *v);
		v->xres = v->xres_virtual = g_portrait ? 480 : 720;
		v->yres = v->yres_virtual = g_portrait ? 640 : 480;
		v->bits_per_pixel = 32;
		v->red.offset = 16; v->red.length = 8;
		v->green.offset = 8; v->green.length = 8;
		v->blue.offset = 0; v->blue.length = 8;
		return 0;
	}
	if (fd == g_fb_fd && req == FBIOGET_FSCREENINFO) {
		struct fb_fix_screeninfo *f = arg;
		memset(f, 0, sizeof *f);
		f->line_length = g_portrait ? 1920 : 2880;
		f->smem_len = g_portrait ? 480 * 640 * 4 : 720 * 480 * 4;
		return 0;
	}
	if (fd == g_fb_fd && req == FBIOPAN_DISPLAY) { g_fb_pans++; return 0; }
	if (fd == g_fb_fd && req == FBIOBLANK) { g_fb_blanks++; return 0; }
	if (is_ctl(fd) && req == SNDRV_CTL_IOCTL_CARD_INFO) {
		g_card_infos++;
		struct snd_ctl_card_info *c = arg;
		memset(c, 0, sizeof *c);
		snprintf((char *)c->id, sizeof c->id, "Codec");
		return 0;
	}
	if (is_ctl(fd) && req == SNDRV_CTL_IOCTL_ELEM_LIST) {
		struct snd_ctl_elem_list *l = arg;
		unsigned used = 0;
		for (int i = 0; i < N_CTL && used < l->space; i++) {
			if (i == g_ctl_missing) continue;
			memset(&l->pids[used], 0, sizeof l->pids[used]);
			l->pids[used].numid = (unsigned)i + 1;
			l->pids[used].iface = SNDRV_CTL_ELEM_IFACE_MIXER;
			snprintf((char *)l->pids[used].name, sizeof l->pids[used].name, "%s", g_ctls[i].name);
			used++;
		}
		l->count = l->used = used;
		return 0;
	}
	if (is_ctl(fd) && (req == SNDRV_CTL_IOCTL_ELEM_INFO || req == SNDRV_CTL_IOCTL_ELEM_READ
	                       || req == SNDRV_CTL_IOCTL_ELEM_WRITE)) {
		struct snd_ctl_elem_id *id = arg; /* first in all three */
		if (id->numid < 1 || id->numid > N_CTL || (int)id->numid - 1 == g_ctl_missing) { errno = ENOENT; return -1; }
		struct ctl *c = &g_ctls[id->numid - 1];
		if (req == SNDRV_CTL_IOCTL_ELEM_INFO) {
			g_ctl_infos++;
			struct snd_ctl_elem_info *in = arg;
			unsigned item = in->value.enumerated.item;
			memset(&in->value, 0, sizeof in->value);
			snprintf((char *)in->id.name, sizeof in->id.name, "%s", c->name);
			in->type = c->type;
			in->count = c->count;
			if (c->type == SNDRV_CTL_ELEM_TYPE_INTEGER) { in->value.integer.min = c->min; in->value.integer.max = c->max; }
			if (c->type == SNDRV_CTL_ELEM_TYPE_ENUMERATED) {
				in->value.enumerated.items = 2;
				in->value.enumerated.item = item;
				if (item >= 2) { errno = EINVAL; return -1; }
				snprintf(in->value.enumerated.name, sizeof in->value.enumerated.name, "%s", g_route_items[item]);
			}
			return 0;
		}
		struct snd_ctl_elem_value *v = arg;
		if (req == SNDRV_CTL_IOCTL_ELEM_READ) {
			g_ctl_reads++;
			for (unsigned i = 0; i < c->count; i++) {
				if (c->type == SNDRV_CTL_ELEM_TYPE_ENUMERATED) v->value.enumerated.item[i] = (unsigned)c->value[i];
				else v->value.integer.value[i] = c->value[i];
			}
			return 0;
		}
		/* With a stream running, the Speaker's power-up runs its event's msleep(700) inside this
		 * write (sun4i-codec.c:1663-1680 through the pin switch's DAPM sync): stood in, shorter. */
		if ((int)id->numid - 1 == CTL_SPK && g_spk_slow_ms && !c->value[0] && v->value.integer.value[0])
			usleep((useconds_t)g_spk_slow_ms * 1000);
		pthread_mutex_lock(&g_ctl_lock); /* the speaker's thread writes too */
		g_ctl_writes++;
		c->writes++;
		size_t o = strlen(g_ctl_order);
		if (o + 1 < sizeof g_ctl_order) { g_ctl_order[o] = (char)('0' + id->numid); g_ctl_order[o + 1] = 0; }
		for (unsigned i = 0; i < c->count; i++) c->value[i] = v->value.integer.value[i];
		pthread_mutex_unlock(&g_ctl_lock);
		return 0;
	}
	if (fd == g_pcm_fd && req == SNDRV_PCM_IOCTL_HW_PARAMS) {
		struct snd_pcm_hw_params *p = arg;
		struct snd_interval *iv = p->intervals;
		const struct snd_interval *ch = &iv[SNDRV_PCM_HW_PARAM_CHANNELS - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL];
		const struct snd_interval *rate = &iv[SNDRV_PCM_HW_PARAM_RATE - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL];
		const struct snd_interval *per = &iv[SNDRV_PCM_HW_PARAM_PERIOD_SIZE - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL];
		const struct snd_interval *pers = &iv[SNDRV_PCM_HW_PARAM_PERIODS - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL];
		const struct snd_mask *fmt = &p->masks[SNDRV_PCM_HW_PARAM_FORMAT - SNDRV_PCM_HW_PARAM_FIRST_MASK];
		const struct snd_mask *acc = &p->masks[SNDRV_PCM_HW_PARAM_ACCESS - SNDRV_PCM_HW_PARAM_FIRST_MASK];
		if (ch->min != 2 || ch->max != 2 || rate->min != 48000 || rate->max != 48000 || per->min != 1024
		    || per->max != 1024 || pers->min != 4 || pers->max != 4
		    || fmt->bits[0] != 1u << SNDRV_PCM_FORMAT_S16_LE || acc->bits[0] != 1u << SNDRV_PCM_ACCESS_RW_INTERLEAVED)
			g_pcm_bad_params++;
		/* The kernel writes the chosen parameters back: one value each. */
		struct snd_interval *buf = &iv[SNDRV_PCM_HW_PARAM_BUFFER_SIZE - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL];
		buf->min = buf->max = 4096;
		buf->integer = 1;
		g_pcm_state = SNDRV_PCM_STATE_SETUP;
		return 0;
	}
	if (fd == g_pcm_fd && req == SNDRV_PCM_IOCTL_SW_PARAMS) {
		struct snd_pcm_sw_params *p = arg;
		g_pcm_sw_calls++;
		if (g_pcm_sw_refuse) { errno = EINVAL; return -1; }
		/* The kernel's own defaults after hw_params (pcm_native.c:868-875), nothing else. */
		if (p->tstamp_mode != SNDRV_PCM_TSTAMP_NONE || p->period_step != 1 || p->avail_min != 1024 || p->start_threshold != 1
		    || p->stop_threshold != 4096 || p->silence_threshold || p->silence_size || p->proto)
			g_pcm_bad_sw++;
		p->boundary = 4096UL << 20;
		return 0;
	}
	if (fd == g_pcm_fd && req == SNDRV_PCM_IOCTL_PREPARE) {
		g_pcm_prepares++;
		g_pcm_state = SNDRV_PCM_STATE_PREPARED;
		usleep(20000);
		return 0;
	}
	if (fd == g_pcm_fd && req == SNDRV_PCM_IOCTL_WRITEI_FRAMES) {
		struct snd_xferi *x = arg;
		const int16_t *s = x->buf;
		for (unsigned long i = 0; i < x->frames * 2; i++) if (abs(s[i]) > g_pcm_peak) g_pcm_peak = abs(s[i]);
		g_pcm_writes++;
		g_pcm_state = SNDRV_PCM_STATE_RUNNING;
		unsigned long n = x->frames > 4096 ? 4096 : x->frames; /* a buffer's worth at a time, as the kernel */
		if (g_pcm_stall) {
			/* The card: the buffer filled, the pointer moved by a FIFO's worth once, then nothing;
			 * the kernel hands back what it moved before each 100 ms wait, then -EIO. */
			if (g_pcm_writes == 1) n = 4096;
			else if (g_pcm_writes == 2) { g_pcm_hw = 64; n = 64; }
			else { errno = EIO; return -1; }
		} else g_pcm_hw = g_pcm_appl + n > 4096 ? g_pcm_appl + n - 4096 : 0;
		for (unsigned long i = 0; i < n && g_pcm_frames + (long)i < PCM_KEEP; i++) {
			g_pcm_buf[2 * (g_pcm_frames + (long)i)] = s[2 * i];
			g_pcm_buf[2 * (g_pcm_frames + (long)i) + 1] = s[2 * i + 1];
		}
		x->result = (long)n;
		g_pcm_frames += (long)n;
		g_pcm_appl += n;
		return 0;
	}
	if (fd == g_pcm_fd && req == SNDRV_PCM_IOCTL_DRAIN) {
		g_pcm_drains++;
		/* As Linux 7.2: the drain ends at the first period interrupt with hw_ptr at or past appl_ptr
		 * (hw_ptr=15360 for appl_ptr=14400). */
		g_pcm_hw = (g_pcm_appl + 1023) / 1024 * 1024;
		g_pcm_state = SNDRV_PCM_STATE_SETUP;
		return 0;
	}
	if (fd == g_pcm_fd && req == SNDRV_PCM_IOCTL_STATUS) {
		struct snd_pcm_status *st = arg;
		memset(st, 0, sizeof *st);
		st->state = (snd_pcm_state_t)g_pcm_state;
		st->appl_ptr = g_pcm_appl;
		st->hw_ptr = g_pcm_hw;
		st->delay = (snd_pcm_sframes_t)(g_pcm_appl - g_pcm_hw);
		st->avail = 4096 - (g_pcm_appl - g_pcm_hw);
		return 0;
	}
	return __real_ioctl(fd, req, arg);
}

/* One event and its report, left in the node's queue. */
static void queue(struct node *n, int type, int code, int value)
{
	struct input_event e[2];
	memset(e, 0, sizeof e);
	e[0].type = (unsigned short)type;
	e[0].code = (unsigned short)code;
	e[0].value = value;
	e[1].type = EV_SYN;
	CHECK(write(n->wfd, e, sizeof e) == (ssize_t)sizeof e);
}

static int take(struct node *n, struct pp_key_event *out, int max)
{
	int fds[PP_MAX_INPUT_FDS], nf = pp_input_fds(fds, PP_MAX_INPUT_FDS, 0), got = 0;
	struct stat a, b;
	fstat(n->rfd, &a);
	for (int i = 0; i < nf; i++)
		if (fstat(fds[i], &b) == 0 && a.st_ino == b.st_ino) got += pp_input_read(fds[i], out + got, max - got);
	return got;
}

static int feed(struct node *n, int type, int code, int value, struct pp_key_event *out, int max)
{
	queue(n, type, code, value);
	return take(n, out, max);
}

/* ---- keys and the lid ---- */

static void make_nodes(void)
{
	snprintf(g_input_dir, sizeof g_input_dir, "/tmp/h700m-input-XXXXXX");
	CHECK(mkdtemp(g_input_dir) != NULL);
	for (int i = 0; i < N_NODES; i++) {
		int p[2];
		CHECK(pipe(p) == 0);
		fcntl(p[0], F_SETFL, O_NONBLOCK);
		g_node[i].rfd = p[0];
		g_node[i].wfd = p[1];
		if (i >= N_BOOT_NODES) continue; /* made later, as a controller connects (check_hotplug) */
		char path[128];
		snprintf(path, sizeof path, "%s/event%d", g_input_dir, i);
		int fd = __real_open(path, O_WRONLY | O_CREAT, 0644);
		close(fd);
	}
}

/* The watch's events read, as main.c's loop would on its poll: returns how many fds had something. */
static int watch_pass(void)
{
	int fds[PP_MAX_INPUT_FDS], nf = pp_input_fds(fds, PP_MAX_INPUT_FDS, 0), had = 0;
	struct pollfd p[PP_MAX_INPUT_FDS];
	struct pp_key_event ev[8];
	for (int i = 0; i < nf; i++) p[i] = (struct pollfd){ .fd = fds[i], .events = POLLIN };
	if (poll(p, (nfds_t)nf, 200) <= 0) return 0;
	for (int i = 0; i < nf; i++)
		if (p[i].revents & (POLLIN | POLLHUP | POLLERR)) { had++; pp_input_read(p[i].fd, ev, 8); }
	return had;
}

static void node_file(int k, int make)
{
	char path[128];
	snprintf(path, sizeof path, "%s/event%d", g_input_dir, k);
	if (make) close(__real_open(path, O_WRONLY | O_CREAT, 0644));
	else unlink(path);
}

/* A controller's node made while the menu runs is opened with the standard table, its IMU node is not (no button),
 * the device's own gamepad keeps its table; the hat and the left stick are the D-pad; in a game the watch and the
 * controller are not polled; its removal (the file, or a read that ends) closes it; never a name in the log. */
static void check_hotplug(void)
{
	CHECK(pp_input_open() == 5);
	int fds[PP_MAX_INPUT_FDS];
	CHECK(pp_input_fds(fds, PP_MAX_INPUT_FDS, 0) == 6); /* the watch, then the five */
	CHECK(pp_input_fds(fds, PP_MAX_INPUT_FDS, 1) == 4); /* in a game: no watch, no joypad */
	CHECK(pp_input_pads() == 0);
	/* The controller on a pipe of its own: this process holds its only write end, so closing it ends the node. */
	int own[2];
	CHECK(pipe(own) == 0);
	fcntl(own[0], F_SETFL, O_NONBLOCK);
	g_node[5].rfd = own[0];
	g_node[5].wfd = own[1];
	node_file(5, 1);
	node_file(6, 1);
	CHECK(watch_pass() >= 1);
	CHECK(pp_input_pads() == 1);
	CHECK(!strcmp(g_pad_told, "Pro Controller=1"));
	CHECK(has("input_node added=event5 controller=1\n") && !has("added=event6"));
	CHECK(pp_input_fds(fds, PP_MAX_INPUT_FDS, 0) == 7 && pp_input_fds(fds, PP_MAX_INPUT_FDS, 1) == 4);
	struct pp_key_event ev[8];
	struct node *pro = &g_node[5], *pad = &g_node[4];
	static const struct { int code; enum pp_btn btn; } keys[] = {
		{ 305, B_A }, { 304, B_B }, { 307, B_X }, { 308, B_Y }, { 310, B_L1 }, { 311, B_R1 }, { 312, B_L2 },
		{ 313, B_R2 }, { 314, B_SELECT }, { 315, B_START }, { 316, B_F }, { 317, B_L3 }, { 318, B_R3 },
	};
	for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++) {
		int n = feed(pro, EV_KEY, keys[i].code, 1, ev, 8);
		CHECK(n == 1 && ev[0].btn == keys[i].btn && ev[0].pressed);
		if (n != 1 || ev[0].btn != keys[i].btn) fprintf(stderr, "  controller code %d\n", keys[i].code);
		feed(pro, EV_KEY, keys[i].code, 0, ev, 8);
	}
	CHECK(feed(pro, EV_KEY, 309, 1, ev, 8) == 0); /* Capture: nothing */
	/* The device's own gamepad as before: the printed X sends 308. */
	CHECK(feed(pad, EV_KEY, 308, 1, ev, 8) == 1 && ev[0].btn == B_X);
	feed(pad, EV_KEY, 308, 0, ev, 8);
	/* The hat: up, released; right then left as two events. */
	int n = feed(pro, EV_ABS, ABS_HAT0Y, -1, ev, 8);
	CHECK(n == 1 && ev[0].btn == B_UP && ev[0].pressed);
	n = feed(pro, EV_ABS, ABS_HAT0Y, 0, ev, 8);
	CHECK(n == 1 && ev[0].btn == B_UP && !ev[0].pressed);
	CHECK(feed(pro, EV_ABS, ABS_HAT0X, 1, ev, 8) == 1 && ev[0].btn == B_RIGHT && ev[0].pressed);
	n = feed(pro, EV_ABS, ABS_HAT0X, -1, ev, 8);
	CHECK(n == 2 && ev[0].btn == B_RIGHT && !ev[0].pressed && ev[1].btn == B_LEFT && ev[1].pressed);
	feed(pro, EV_ABS, ABS_HAT0X, 0, ev, 8);
	/* The left stick pushed down all the way: the D-pad's Down (stick.h). */
	n = feed(pro, EV_ABS, ABS_Y, 32767, ev, 8);
	CHECK(n == 1 && ev[0].btn == B_DOWN && ev[0].pressed);
	feed(pro, EV_ABS, ABS_Y, 0, ev, 8);
	CHECK(pp_input_has(B_L3) && pp_input_has(B_X));
	/* Removed (a disconnection): its device ends and its file goes; told, closed, not polled again. */
	close(pro->wfd);
	node_file(6, 0);
	node_file(5, 0);
	CHECK(watch_pass() >= 1);
	CHECK(pp_input_pads() == 0 && !strcmp(g_pad_told, "Pro Controller=1,Pro Controller=0"));
	CHECK(has("input_node removed=event5 controller=1 why=deleted\n"));
	CHECK(pp_input_fds(fds, PP_MAX_INPUT_FDS, 0) == 6);
	/* Back (Home after a sleep), on a pipe of its own, then its node ends under the menu (ENODEV on the device; the
	 * pipe's end here: this process holds its only write end). */
	int p[2];
	CHECK(pipe(p) == 0);
	fcntl(p[0], F_SETFL, O_NONBLOCK);
	pro->rfd = p[0];
	pro->wfd = p[1];
	node_file(5, 1);
	CHECK(watch_pass() >= 1 && pp_input_pads() == 1);
	close(pro->wfd);
	CHECK(watch_pass() >= 1);
	CHECK(pp_input_pads() == 0 && has("why=read\n"));
	CHECK(!has("Pro Controller")); /* no name in the log */
	node_file(5, 0); /* the parent's checks see the five again */
}

/* A controller without BTN_EAST (event7: not a joypad by PP_KEY_A) made while the menu runs and removed during a game:
 * the game's poll set (pp_input_fds while_game) does not hold it, as a controller is RetroArch's during a game, so its
 * end (POLLHUP without POLLIN, as evdev reports a removed device) never wakes that poll. After the game the menu's loop
 * closes it (POLLHUP, pp_input_read). */
static void check_hotplug_in_game(void)
{
	CHECK(pp_input_open() == 5);
	int fds[PP_MAX_INPUT_FDS], pp[2];
	/* On a pipe of its own: this process holds its only write end, so closing it ends the node (as check_hotplug). */
	CHECK(pipe(pp) == 0);
	fcntl(pp[0], F_SETFL, O_NONBLOCK);
	g_node[7].rfd = pp[0];
	g_node[7].wfd = pp[1];
	node_file(7, 1);
	CHECK(watch_pass() >= 1);
	CHECK(has("input_node added=event7 controller=1\n"));
	CHECK(pp_input_fds(fds, PP_MAX_INPUT_FDS, 0) == 7);
	int nf = pp_input_fds(fds, PP_MAX_INPUT_FDS, 1);
	struct stat a, b;
	fstat(g_node[7].rfd, &a);
	int in_game = 0;
	for (int i = 0; i < nf; i++)
		if (fstat(fds[i], &b) == 0 && a.st_ino == b.st_ino) in_game = 1;
	CHECK(!in_game); /* the controller is RetroArch's during a game */
	CHECK(nf == 4);
	/* Removed mid-game (the node's end): the game's poll set as main.c builds it stays quiet. */
	close(g_node[7].wfd);
	struct pollfd p[PP_MAX_INPUT_FDS];
	for (int i = 0; i < nf; i++) p[i] = (struct pollfd){ .fd = fds[i], .events = POLLIN };
	int woke = 0;
	for (int round = 0; round < 3; round++) woke += poll(p, (nfds_t)nf, 0) > 0;
	CHECK(woke == 0);
	if (woke) fprintf(stderr, "  the game's poll woke %d of 3 times with nothing to read\n", woke);
	/* Back in the menu: its loop sees the end and closes the node. */
	CHECK(watch_pass() >= 1);
	CHECK(has("input_node removed=event7 controller=1 why=read\n"));
	CHECK(pp_input_fds(fds, PP_MAX_INPUT_FDS, 0) == 6);
	node_file(7, 0);
}

/* The game loop's step for its input fds, as main.c run_game: a fd that reported POLLIN, POLLHUP or POLLERR is read;
 * one that reported its end (POLLHUP, POLLERR, POLLNVAL) is closed (pp_input_ended) and the set made again. Returns the
 * keys read into ev; *nf the set's new count. */
static int game_input_step(struct pollfd *p, int *fds, int *nf, struct pp_key_event *ev, int max)
{
	int got = 0, ended = 0;
	for (int i = 0; i < *nf; i++) {
		if (!(p[i].revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL))) continue;
		if (!(p[i].revents & POLLNVAL)) got += pp_input_read(p[i].fd, ev + got, max - got);
		if (p[i].revents & (POLLHUP | POLLERR | POLLNVAL)) { pp_input_ended(p[i].fd); ended = 1; }
	}
	if (ended) *nf = pp_input_fds(fds, PP_MAX_INPUT_FDS, 1);
	return got;
}

/* A node that is no controller (event8: headphones' AVRCP node, volume keys only) made while the menu runs is in the
 * game's poll set (its volume keys work in a game). Removed during the game (Bluetooth off for a sleep, the headphones
 * gone), its end wakes the game's poll once: the game loop's step closes it and makes the set again, and the poll
 * then stays quiet (left in the set, its POLLHUP would wake the poll at once, again and again, until the game ends). */
static void check_hotplug_ended_in_game(void)
{
	CHECK(pp_input_open() == 5);
	int fds[PP_MAX_INPUT_FDS], pp[2];
	CHECK(pipe(pp) == 0);
	fcntl(pp[0], F_SETFL, O_NONBLOCK);
	g_node[8].rfd = pp[0];
	g_node[8].wfd = pp[1];
	node_file(8, 1);
	CHECK(watch_pass() >= 1);
	CHECK(has("input_node added=event8 controller=0\n"));
	CHECK(pp_input_pads() == 0 && !g_pad_told[0]); /* no controller: no toast */
	int nf = pp_input_fds(fds, PP_MAX_INPUT_FDS, 1);
	CHECK(nf == 5); /* in a game: the four and the headphones' node */
	struct pp_key_event ev[16];
	CHECK(feed(&g_node[8], EV_KEY, 115, 1, ev, 16) == 1 && ev[0].btn == B_VOLUP && ev[0].pressed);
	feed(&g_node[8], EV_KEY, 115, 0, ev, 16);
	/* Removed mid-game: one wake, the step closes it, then nothing. */
	close(g_node[8].wfd);
	struct pollfd p[PP_MAX_INPUT_FDS];
	for (int i = 0; i < nf; i++) p[i] = (struct pollfd){ .fd = fds[i], .events = POLLIN };
	CHECK(poll(p, (nfds_t)nf, 0) == 1);
	CHECK(game_input_step(p, fds, &nf, ev, 16) == 0);
	CHECK(nf == 4);
	CHECK(has("input_node removed=event8 controller=0 why=read\n"));
	for (int i = 0; i < nf; i++) p[i] = (struct pollfd){ .fd = fds[i], .events = POLLIN };
	int woke = 0;
	for (int round = 0; round < 3; round++) woke += poll(p, (nfds_t)nf, 0) > 0;
	CHECK(woke == 0);
	if (woke) fprintf(stderr, "  the game's poll woke %d of 3 times with nothing to read\n", woke);
	CHECK(pp_input_fds(fds, PP_MAX_INPUT_FDS, 0) == 6); /* the menu's set: the watch and the five */
	/* A node that ended but reads no end (POLLHUP with data still queued): closed by pp_input_ended itself. */
	CHECK(pipe(pp) == 0);
	fcntl(pp[0], F_SETFL, O_NONBLOCK);
	g_node[8].rfd = pp[0];
	g_node[8].wfd = pp[1];
	node_file(8, 0);
	node_file(8, 1);
	CHECK(watch_pass() >= 1 && pp_input_fds(fds, PP_MAX_INPUT_FDS, 1) == 5);
	nf = 5;
	struct input_event many[40];
	memset(many, 0, sizeof many);
	for (int i = 0; i < 40; i++) { many[i].type = EV_KEY; many[i].code = 114; many[i].value = i % 2 == 0; }
	CHECK(write(g_node[8].wfd, many, sizeof many) == (ssize_t)sizeof many);
	close(g_node[8].wfd);
	for (int i = 0; i < nf; i++) p[i] = (struct pollfd){ .fd = fds[i], .events = POLLIN };
	CHECK(poll(p, (nfds_t)nf, 0) == 1);
	CHECK(game_input_step(p, fds, &nf, ev, 16) > 0);
	CHECK(nf == 4 && has("input_node removed=event8 controller=0 why=ended\n"));
	CHECK(!has("Headphones")); /* no name in the log */
	node_file(8, 0);
}

/* Node k on a pipe of its own: this process holds its only write end, so closing it ends the node. */
static void node_pipe(int k)
{
	int p[2];
	CHECK(pipe(p) == 0);
	fcntl(p[0], F_SETFL, O_NONBLOCK);
	g_node[k].rfd = p[0];
	g_node[k].wfd = p[1];
}

static void pad_connect(void)
{
	node_pipe(5);
	node_file(5, 1);
	node_file(6, 1);
	for (int i = 0; i < 5 && watch_pass() > 0; i++) {}
}

static void pad_disconnect(void)
{
	close(g_node[5].wfd);
	node_file(6, 0);
	node_file(5, 0);
	for (int i = 0; i < 5 && watch_pass() > 0; i++) {}
}

static void headphones_connect(void)
{
	node_pipe(8);
	node_file(8, 1);
	for (int i = 0; i < 5 && watch_pass() > 0; i++) {}
}

static void headphones_disconnect(void)
{
	close(g_node[8].wfd);
	node_file(8, 0);
	for (int i = 0; i < 5 && watch_pass() > 0; i++) {}
}

/* The controller's A and the headphones' volume key each reach the menu; the game's set holds the headphones' node and
 * not the controller's. */
static int pad_and_headphones_work(void)
{
	struct pp_key_event ev[8];
	int fds[PP_MAX_INPUT_FDS];
	int a = feed(&g_node[5], EV_KEY, 305, 1, ev, 8) == 1 && ev[0].btn == B_A && ev[0].pressed;
	feed(&g_node[5], EV_KEY, 305, 0, ev, 8);
	int vol = feed(&g_node[8], EV_KEY, 115, 1, ev, 8) == 1 && ev[0].btn == B_VOLUP && ev[0].pressed;
	feed(&g_node[8], EV_KEY, 115, 0, ev, 8);
	int ok = a && vol && pp_input_pads() == 1 && pp_input_fds(fds, PP_MAX_INPUT_FDS, 0) == 8
	      && pp_input_fds(fds, PP_MAX_INPUT_FDS, 1) == 5;
	if (!ok) fprintf(stderr, "  controller A %d, headphones volume %d, pads %d\n", a, vol, pp_input_pads());
	return ok;
}

/* Bluetooth headphones (their AVRCP node) and a controller connected together, in either order: both nodes are kept,
 * with the device's five. The controller reconnecting, and both going and coming back, change nothing. */
static void check_hotplug_headphones_then_pad(void)
{
	CHECK(pp_input_open() == 5);
	headphones_connect();
	CHECK(has("input_node added=event8 controller=0\n"));
	pad_connect();
	CHECK(has("input_node added=event5 controller=1\n") && !has("added=event6"));
	CHECK(pad_and_headphones_work());
	pad_disconnect();
	CHECK(pp_input_pads() == 0 && has("input_node removed=event5 controller=1 "));
	pad_connect();
	CHECK(count("input_node added=event5 controller=1\n") == 2);
	CHECK(pad_and_headphones_work());
	CHECK(!strcmp(g_pad_told, "Pro Controller=1,Pro Controller=0,Pro Controller=1"));
	pad_disconnect();
	headphones_disconnect();
	int fds[PP_MAX_INPUT_FDS];
	CHECK(pp_input_fds(fds, PP_MAX_INPUT_FDS, 0) == 6 && has("input_node removed=event8 controller=0 "));
	headphones_connect();
	pad_connect();
	CHECK(pad_and_headphones_work());
	pad_disconnect();
	headphones_disconnect();
}

static void check_hotplug_pad_then_headphones(void)
{
	CHECK(pp_input_open() == 5);
	pad_connect();
	CHECK(has("input_node added=event5 controller=1\n"));
	headphones_connect();
	CHECK(has("input_node added=event8 controller=0\n"));
	CHECK(pad_and_headphones_work());
	pad_disconnect();
	headphones_disconnect();
	pad_connect();
	headphones_connect();
	CHECK(pad_and_headphones_work());
	pad_disconnect();
	headphones_disconnect();
}

/* The watch's queue after a game (it is not read during one): a controller that went and came back twice meanwhile.
 * Its removals and creations are read long after the fact: the first removal closes the node (its device is gone),
 * the next creation opens the node as it is now, and the later removal and creation change nothing (the node open
 * now is alive). One toast each way, the controller still there. */
static void check_hotplug_stale_events(void)
{
	CHECK(pp_input_open() == 5);
	int pp[2];
	CHECK(pipe(pp) == 0);
	fcntl(pp[0], F_SETFL, O_NONBLOCK);
	g_node[5].rfd = pp[0];
	g_node[5].wfd = pp[1];
	node_file(5, 1);
	CHECK(watch_pass() >= 1);
	CHECK(has("input_node added=event5 controller=1\n") && pp_input_pads() == 1);
	/* The game: the controller's device ends, a second comes and ends, a third comes. */
	close(g_node[5].wfd);
	node_file(5, 0);
	node_file(5, 1);
	node_file(5, 0);
	CHECK(pipe(pp) == 0);
	fcntl(pp[0], F_SETFL, O_NONBLOCK);
	g_node[5].rfd = pp[0];
	g_node[5].wfd = pp[1];
	node_file(5, 1);
	/* After the game: the menu's loop reads what is there. */
	for (int i = 0; i < 5 && watch_pass() > 0; i++) {}
	CHECK(count("input_node added=event5 ") == 2);
	CHECK(count("input_node removed=event5 ") == 1 && has("input_node removed=event5 controller=1 why=deleted\n"));
	static const char told[] = "Pro Controller=1,Pro Controller=0,Pro Controller=1";
	CHECK(!strcmp(g_pad_told, told));
	if (strcmp(g_pad_told, told)) fprintf(stderr, "  told %s\n", g_pad_told);
	CHECK(pp_input_pads() == 1);
	struct pp_key_event ev[8];
	CHECK(feed(&g_node[5], EV_KEY, 305, 1, ev, 8) == 1 && ev[0].btn == B_A); /* the node open is the one there now */
	node_file(5, 0);
}

/* Controllers that come and go are decided once, at pp_input_open (from the chip's built-in facts: the file is read
 * after it), and kept: a facts file read afterwards with PP_CAP_BLUETOOTH 0 changes nothing, so a controller's node
 * that ends is still closed (left open, its POLLHUP would wake the menu's poll at once, again and again). */
static void check_hotplug_decided_once(void)
{
	CHECK(pp_input_open() == 5 && pp_input_watching());
	pp_cap.bluetooth = 0; /* as a facts file read after the open could say */
	CHECK(pp_input_watching() && !pp_input_hotplug());
	int p[2];
	CHECK(pipe(p) == 0);
	fcntl(p[0], F_SETFL, O_NONBLOCK);
	g_node[5].rfd = p[0];
	g_node[5].wfd = p[1];
	node_file(5, 1);
	CHECK(watch_pass() >= 1 && pp_input_pads() == 1);
	close(g_node[5].wfd);
	CHECK(watch_pass() >= 1);
	CHECK(pp_input_pads() == 0 && has("input_node removed=event5 controller=1 why=read\n"));
	node_file(5, 0);
}

/* The device's own gamepad is the node named by the device's fact PP_INPUT_JOYPAD (device_facts.h joypad), whatever
 * its name: here the controller's node stands for a model's own gamepad with sticks (the RG40XXH's "H700 Gamepad"). It
 * is no controller (no toast, controller=0), takes the chip's table (the printed X 308, L3 317, R3 318) and its left
 * stick is the D-pad. */
static void check_own_pad_by_fact(void)
{
	snprintf(pp_cap.joypad, sizeof pp_cap.joypad, "Pro Controller");
	CHECK(pp_input_open() == 5);
	node_file(5, 1);
	CHECK(watch_pass() >= 1);
	/* No toast for it; the one controller counted is event4, gpio-keys-gamepad, which the fact does not name here. */
	CHECK(!g_pad_told[0] && pp_input_pads() == 1);
	CHECK(has("input_node added=event5 controller=0\n"));
	struct pp_key_event ev[8];
	struct node *own = &g_node[5];
	static const struct { int code; enum pp_btn btn; } keys[] = {
		{ 305, B_A }, { 304, B_B }, { 308, B_X }, { 307, B_Y }, { 316, B_F }, { 317, B_L3 }, { 318, B_R3 },
	};
	for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++) {
		int n = feed(own, EV_KEY, keys[i].code, 1, ev, 8);
		CHECK(n == 1 && ev[0].btn == keys[i].btn && ev[0].pressed);
		if (n != 1 || ev[0].btn != keys[i].btn) fprintf(stderr, "  own gamepad code %d\n", keys[i].code);
		feed(own, EV_KEY, keys[i].code, 0, ev, 8);
	}
	int n = feed(own, EV_ABS, ABS_Y, 32767, ev, 8);
	CHECK(n == 1 && ev[0].btn == B_DOWN && ev[0].pressed);
	feed(own, EV_ABS, ABS_Y, 0, ev, 8);
	CHECK(pp_input_has(B_L3) && pp_input_has(B_R3));
	node_file(5, 0);
}

/* Recent games in a game: the game's poll set with the joypads in it (2), which wake it for Switch game's two buttons alone; a
 * controller is the same by its own codes; the other nodes are never masked or grabbed. The grab waits for a joypad at
 * rest. */
static void check_quick_switch(void)
{
	CHECK(pp_input_open() == 5);
	int fds[PP_MAX_INPUT_FDS];
	pad_connect();
	CHECK(pp_input_fds(fds, PP_MAX_INPUT_FDS, 1) == 4);
	pp_input_game_watch(B_F, B_SELECT, BTN_NONE_);
	CHECK(g_ask[4].types == (1ul << EV_SYN | 1ul << EV_KEY) && g_ask[5].types == g_ask[4].types);
	CHECK(ASKED_KEY(4, 316) && ASKED_KEY(4, 314) && !ASKED_KEY(4, 305) && !ASKED_KEY(4, 315) && !ASKED_KEY(4, 544));
	CHECK(ASKED_KEY(5, 316) && ASKED_KEY(5, 314) && !ASKED_KEY(5, 305));
	for (int k = 0; k < 4; k++) CHECK(!g_ask[k].masks); /* Power, the jack, the volume keys, the lid */
	/* Switch game on Up: the device's own D-pad is keys, a controller's a hat too, that axis of it and no other. */
	pp_input_game_watch(B_F, B_UP, BTN_NONE_);
	CHECK(ASKED_KEY(4, 316) && ASKED_KEY(4, 544) && !ASKED_KEY(4, 314) && !(g_ask[4].types >> EV_ABS & 1));
	CHECK(ASKED_KEY(5, 316) && ASKED_KEY(5, 544) && (g_ask[5].types >> EV_ABS & 1));
	CHECK(g_ask[5].abs[0] == 1ul << ABS_HAT0Y);
	CHECK(!pp_input_is_held(B_UP));
	g_ask[5].hat_y = -1;
	CHECK(pp_input_is_held(B_UP) && !pp_input_is_held(B_DOWN) && !pp_input_is_held(B_LEFT));
	g_ask[5].hat_y = 0;
	pp_input_game_watch(BTN_NONE_, BTN_NONE_, BTN_NONE_);
	CHECK((g_ask[5].abs[0] >> ABS_X & 1) && (g_ask[5].abs[0] >> ABS_HAT0X & 1));
	CHECK(ASKED_KEY(4, 305) && ASKED_KEY(4, 544) && (g_ask[4].types >> EV_ABS & 1) && (g_ask[5].types >> EV_ABS & 1));
	/* Select still down: the game keeps its joypad until it has seen the release. */
	g_ask[4].held = 314;
	CHECK(pp_input_grab(1) == 0 && !g_ask[4].grabbed && g_ask[5].grabbed);
	g_ask[4].held = 0;
	CHECK(pp_input_grab(1) == 1 && g_ask[4].grabbed);
	for (int k = 0; k < 4; k++) CHECK(!g_ask[k].grabbed);
	pp_input_grab(0);
	CHECK(!g_ask[4].grabbed && !g_ask[5].grabbed);
	pad_disconnect();
}

/* D-pad as stick's button, one that games use: it wakes the menu only while the hotkey button is down, on the device's
 * own gamepad alone, whose axes stay the game's. */
static void check_dpad_stick_watch(void)
{
	struct pp_key_event ev[8];
	CHECK(pp_input_open() == 5);
	pad_connect();
	CHECK(pp_input_code(B_F) == 316 && pp_input_code(BTN_NONE_) == 0);
	pp_input_game_watch(B_F, BTN_NONE_, B_A);
	CHECK(ASKED_KEY(4, 316) && !ASKED_KEY(4, 305) && !ASKED_KEY(4, 314) && !(g_ask[4].types >> EV_ABS & 1));
	CHECK(ASKED_KEY(5, 316) && !ASKED_KEY(5, 305));
	CHECK(feed(&g_node[4], EV_KEY, 316, 1, ev, 8) == 1 && ev[0].btn == B_F && ev[0].pressed);
	CHECK(ASKED_KEY(4, 316) && ASKED_KEY(4, 305) && !ASKED_KEY(4, 304) && !(g_ask[4].types >> EV_ABS & 1));
	CHECK(feed(&g_node[4], EV_KEY, 316, 0, ev, 8) == 1 && !ev[0].pressed && !ASKED_KEY(4, 305));
	CHECK(feed(&g_node[5], EV_KEY, 316, 1, ev, 8) == 1 && !ASKED_KEY(5, 305) && !ASKED_KEY(4, 305));
	/* Back from Recent games with the hotkey button still down. */
	g_ask[4].held = 316;
	pp_input_game_watch(B_F, B_SELECT, B_A);
	CHECK(ASKED_KEY(4, 305) && ASKED_KEY(4, 314) && !ASKED_KEY(5, 305));
	g_ask[4].held = 0;
	pp_input_game_watch(BTN_NONE_, BTN_NONE_, BTN_NONE_);
	CHECK(ASKED_KEY(4, 305) && (g_ask[4].types >> EV_ABS & 1));
	pad_disconnect();
}

/* Asking whether a button is held loses no event that waits: a release lost there would leave a direction repeating. */
static void check_held_keeps_queue(void)
{
	CHECK(pp_input_open() == 5);
	struct pp_key_event ev[8];
	struct node *pad = &g_node[4];
	CHECK(feed(pad, EV_KEY, 545, 1, ev, 8) == 1 && ev[0].btn == B_DOWN && ev[0].pressed);
	queue(pad, EV_KEY, 545, 0);
	queue(pad, EV_KEY, 305, 1);
	g_ask[4].held = 305;
	CHECK(!pp_input_is_held(B_F) && !pp_input_is_held(B_DOWN) && pp_input_is_held(B_A));
	int n = take(pad, ev, 8);
	CHECK(n == 2 && ev[0].btn == B_DOWN && !ev[0].pressed && ev[1].btn == B_A && ev[1].pressed);
	/* Nor does the grab, asked again until the joypad is at rest. */
	queue(pad, EV_KEY, 305, 0);
	CHECK(pp_input_grab(1) == 0);
	CHECK(take(pad, ev, 8) == 1 && ev[0].btn == B_A && !ev[0].pressed);
	g_ask[4].held = 0;
}

/* A queue the kernel emptied (SYN_DROPPED): what changed meanwhile comes from the state now, each change once. */
static void check_dropped_queue(void)
{
	CHECK(pp_input_open() == 5);
	struct pp_key_event ev[8];
	struct node *pad = &g_node[4], *lid = &g_node[3], *pro = &g_node[5];
	CHECK(feed(pad, EV_KEY, 545, 1, ev, 8) == 1);
	queue(pad, EV_SYN, SYN_DROPPED, 0);
	queue(pad, EV_KEY, 305, 1);
	g_ask[4].held = 305;
	int n = take(pad, ev, 8);
	CHECK(n == 2 && ev[0].btn == B_DOWN && !ev[0].pressed && ev[1].btn == B_A && ev[1].pressed);
	CHECK(feed(pad, EV_SYN, SYN_DROPPED, 0, ev, 8) == 0);
	g_ask[4].held = 0;
	CHECK(feed(pad, EV_KEY, 305, 0, ev, 8) == 1 && ev[0].btn == B_A && !ev[0].pressed);
	/* A key held since before a flush was let go of in the menu's eyes: no press for it. */
	g_ask[4].held = 315;
	queue(pad, EV_KEY, 315, 1);
	pp_input_flush();
	CHECK(feed(pad, EV_SYN, SYN_DROPPED, 0, ev, 8) == 0);
	g_ask[4].held = 0;
	pp_input_lid_event();
	g_lid_state = !pp_input_lid_closed();
	CHECK(feed(lid, EV_SYN, SYN_DROPPED, 0, ev, 8) == 0 && pp_input_lid_event() == g_lid_state);
	/* A controller's hat and left stick. */
	pad_connect();
	CHECK(feed(pro, EV_ABS, ABS_HAT0Y, -1, ev, 8) == 1 && ev[0].btn == B_UP && ev[0].pressed);
	n = feed(pro, EV_SYN, SYN_DROPPED, 0, ev, 8);
	CHECK(n == 1 && ev[0].btn == B_UP && !ev[0].pressed);
	g_ask[5].stick_y = 32767;
	n = feed(pro, EV_SYN, SYN_DROPPED, 0, ev, 8);
	CHECK(n == 1 && ev[0].btn == B_DOWN && ev[0].pressed);
	CHECK(pp_input_is_held(B_DOWN) && !pp_input_is_held(B_UP));
	g_ask[5].stick_y = 0;
	CHECK(!pp_input_is_held(B_DOWN));
	n = feed(pro, EV_SYN, SYN_DROPPED, 0, ev, 8);
	CHECK(n == 1 && ev[0].btn == B_DOWN && !ev[0].pressed);
	pad_disconnect();
}

static void check_input(void)
{
	/* pek, the headphone jack, volume, lid and gamepad. */
	CHECK(pp_input_open() == 5);
	CHECK(pp_input_lid_closed() == 1);              /* read at the start: closed */
	CHECK(has("lid_switch closed=1"));
	CHECK(has("jack headphones=0\n") && count("jack headphones=") == 1); /* read at the start: out */
	int fds[PP_MAX_INPUT_FDS];
	CHECK(pp_input_fds(fds, PP_MAX_INPUT_FDS, 1) == 4); /* the gamepad is the joypad (BTN_EAST) */

	struct pp_key_event ev[8];
	struct node *pad = &g_node[4], *vol = &g_node[2], *pek = &g_node[0], *lid = &g_node[3];
	/* The button printed X sends 308, the one printed Y 307. */
	static const struct { int code; enum pp_btn btn; } keys[] = {
		{ 544, B_UP }, { 545, B_DOWN }, { 546, B_LEFT }, { 547, B_RIGHT }, { 305, B_A }, { 304, B_B },
		{ 308, B_X }, { 307, B_Y }, { 310, B_L1 }, { 311, B_R1 }, { 312, B_L2 }, { 313, B_R2 },
		{ 314, B_SELECT }, { 315, B_START }, { 316, B_F },
	};
	for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++) {
		int n = feed(pad, EV_KEY, keys[i].code, 1, ev, 8);
		CHECK(n == 1 && ev[0].btn == keys[i].btn && ev[0].pressed);
		if (n != 1 || ev[0].btn != keys[i].btn) fprintf(stderr, "  code %d\n", keys[i].code);
		n = feed(pad, EV_KEY, keys[i].code, 0, ev, 8);
		CHECK(n == 1 && ev[0].btn == keys[i].btn && !ev[0].pressed);
	}
	int n = feed(vol, EV_KEY, 115, 1, ev, 8);
	CHECK(n == 1 && ev[0].btn == B_VOLUP);
	n = feed(vol, EV_KEY, 115, 2, ev, 8); /* gpio-keys-volume's own repeat: ignored */
	CHECK(n == 0);
	n = feed(vol, EV_KEY, 114, 1, ev, 8);
	CHECK(n == 1 && ev[0].btn == B_VOLDOWN);
	n = feed(pek, EV_KEY, 116, 1, ev, 8);
	CHECK(n == 1 && ev[0].btn == B_POWER);
	n = feed(pad, EV_ABS, ABS_HAT0Y, -1, ev, 8); /* no hat on this kernel: nothing */
	CHECK(n == 0);
	n = feed(pad, EV_KEY, 309, 1, ev, 8); /* a code not in the table */
	CHECK(n == 0);

	/* The lid's events: no key, the state follows, and every event waits for main.c in order. */
	n = feed(lid, EV_SW, SW_LID, 0, ev, 8);
	CHECK(n == 0 && pp_input_lid_closed() == 0);
	n = feed(lid, EV_SW, SW_LID, 1, ev, 8);
	CHECK(n == 0 && pp_input_lid_closed() == 1);
	CHECK(pp_input_lid_event() == 0 && pp_input_lid_event() == 1 && pp_input_lid_event() == -1);
	/* Opened while asleep: its event goes with the flush after the wake, and the kernel is asked. A
	 * close read before the sleep and not yet taken goes too: both told to pp_lid_dropped, in order. */
	n = feed(lid, EV_SW, SW_LID, 1, ev, 8);
	g_lid_state = 0;
	if (write(lid->wfd, (struct input_event[2]){ { .type = EV_SW, .code = SW_LID, .value = 0 }, { .type = EV_SYN } },
	          2 * sizeof(struct input_event)) < 0) CHECK(0);
	g_ndropped = 0;
	pp_input_flush();
	CHECK(pp_input_lid_closed() == 0 && pp_input_lid_event() == -1);
	CHECK(g_ndropped == 2 && g_dropped[0] == 1 && g_dropped[1] == 0);
	g_lid_state = 1;
	CHECK(pp_lid_read() == 1 && pp_input_lid_closed() == 1);
	CHECK(pp_lid_state() == 1);
	g_lid_state = 0;
	CHECK(pp_lid_state() == 0 && pp_input_lid_closed() == 0);
	g_lid_state = 1;
	CHECK(pp_lid_state() == 1);
	/* A full queue (nobody took them, as during a game) drops its oldest, told as dropped. */
	g_ndropped = 0;
	for (int i = 0; i < 17; i++) feed(lid, EV_SW, SW_LID, i & 1, ev, 8);
	CHECK(g_ndropped == 1 && g_dropped[0] == 0);
	for (int i = 1; i < 17; i++) CHECK(pp_input_lid_event() == (i & 1));
	CHECK(pp_input_lid_event() == -1);
	pp_lid_read();
	/* The headphone switch is not the lid, and gives no key: a jack line at each change only. */
	n = feed(&g_node[1], EV_SW, SW_HEADPHONE_INSERT, 1, ev, 8);
	CHECK(n == 0 && pp_input_lid_closed() == 1);
	CHECK(has("jack headphones=1\n") && count("jack headphones=") == 2);
	n = feed(&g_node[1], EV_SW, SW_HEADPHONE_INSERT, 1, ev, 8);
	CHECK(n == 0 && count("jack headphones=") == 2);
	/* Pulled while the queue was not read: the flush asks the kernel. */
	g_jack_state = 0;
	if (write(g_node[1].wfd, (struct input_event[2]){ { .type = EV_SW, .code = SW_HEADPHONE_INSERT, .value = 0 }, { .type = EV_SYN } },
	          2 * sizeof(struct input_event)) < 0) CHECK(0);
	pp_input_flush();
	CHECK(count("jack headphones=") == 3);

	/* Test mode was off: no key_raw lines. */
	CHECK(!has("key_raw"));
}

/* ---- test mode: pp_hwtest=1 ---- */

static void check_hwtest_parse(void)
{
	static const struct { const char *line; int on; } cases[] = {
		{ "root=/dev/mmcblk0p2 ro pp_hwtest=1 quiet", 1 },
		{ "root=/dev/mmcblk0p2 pp_hwtest=1\n", 1 },
		{ "pp_hwtest=1", 1 },
		{ "a\tpp_hwtest=1\tb", 1 },
		{ "pp_hwtest=0 pp_hwtest=1", 1 },
		{ "pp_hwtest=1 pp_hwtest=0", 0 }, /* the last word decides */
		{ "pp_hwtest=10", 0 },
		{ "pp_hwtest=", 0 },
		{ "pp_hwtest", 0 },
		{ "xpp_hwtest=1", 0 },
		{ "pp_hwtest=yes", 0 },
		{ "", 0 },
		{ "root=/dev/mmcblk0p2 rootwait ro init=/init frontend=paperplane pp_entry=test\n", 0 },
	};
	for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
		int got = pp_hwtest_parse(cases[i].line);
		CHECK(got == cases[i].on);
		if (got != cases[i].on) fprintf(stderr, "  [%s]\n", cases[i].line);
	}
	/* From /proc/cmdline: the record's line is off, the same line with the word is on. */
	pp_hwtest_init(pp_now_ms());
	CHECK(pp_hwtest == 0 && !has("hwtest on=1"));
	CHECK(pp_testlog == 1 && has("testlog on=1\n")); /* the checks' own line has pp_testlog=1 */
}

/* A second set of input nodes after pp_hwtest_init with the word: one key_raw line per event, with
 * the node's name; the menu's keys as before. In a child: the input state is once a process. */
static void check_hwtest_keys(void)
{
	pid_t pid = fork();
	if (pid == 0) {
		g_fail = 0;
		g_events[0] = 0;
		snprintf(g_cmdline, sizeof g_cmdline, "root=/dev/mmcblk0p2 ro frontend=paperplane pp_hwtest=1 pp_testlog=1\n");
		pp_hwtest_init(pp_now_ms());
		CHECK(pp_hwtest == 1 && has("hwtest on=1"));
		CHECK(pp_input_open() == 5);
		struct pp_key_event ev[8];
		int n = feed(&g_node[4], EV_KEY, 305, 1, ev, 8);
		CHECK(n == 1 && ev[0].btn == B_A);
		CHECK(has("key_raw dev='gpio-keys-gamepad' type=1 code=305 value=1\n"));
		n = feed(&g_node[4], EV_KEY, 309, 1, ev, 8); /* not in the table: logged, no key */
		CHECK(n == 0 && has("key_raw dev='gpio-keys-gamepad' type=1 code=309 value=1\n"));
		n = feed(&g_node[2], EV_KEY, 115, 2, ev, 8); /* the kernel's repeat: logged, ignored */
		CHECK(n == 0 && has("key_raw dev='gpio-keys-volume' type=1 code=115 value=2\n"));
		feed(&g_node[0], EV_KEY, 116, 0, ev, 8);
		CHECK(has("key_raw dev='axp20x-pek' type=1 code=116 value=0\n"));
		feed(&g_node[3], EV_SW, SW_LID, 0, ev, 8);
		CHECK(has("key_raw dev='gpio-keys-lid' type=5 code=0 value=0\n"));
		feed(&g_node[1], EV_SW, SW_HEADPHONE_INSERT, 1, ev, 8);
		CHECK(has("key_raw dev='H616 Audio Codec Headphone Jack' type=5 code=2 value=1\n"));
		feed(&g_node[4], EV_ABS, ABS_HAT0Y, -1, ev, 8); /* not a key or a switch */
		CHECK(count("key_raw ") == 6);
		if (write(g_node[4].wfd, (struct input_event[2]){ { .type = EV_KEY, .code = 304, .value = 1 }, { .type = EV_SYN } },
		          2 * sizeof(struct input_event)) < 0) CHECK(0);
		pp_input_flush(); /* dropped events are logged too */
		CHECK(has("key_raw dev='gpio-keys-gamepad' type=1 code=304 value=1\n") && count("key_raw ") == 7);
		_exit(g_fail);
	}
	int st = 0;
	CHECK(pid > 0 && waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0);
}

/* ---- the backlight, through stand-in sysfs files ---- */

static char g_sys[64];

static void put(const char *name, const char *value)
{
	char path[256];
	snprintf(path, sizeof path, "%s/class/backlight/backlight/%s", g_sys, name);
	FILE *f = fopen(path, "w");
	if (f) { fputs(value, f); fclose(f); }
}

static long get(const char *name)
{
	char path[256], buf[32] = "";
	snprintf(path, sizeof path, "%s/class/backlight/backlight/%s", g_sys, name);
	FILE *f = fopen(path, "r");
	if (!f) return -1;
	if (!fgets(buf, sizeof buf, f)) buf[0] = 0;
	fclose(f);
	return strtol(buf, NULL, 10);
}

static void check_light_sound_cpu(void)
{
	char dir[256];
	snprintf(g_sys, sizeof g_sys, "/tmp/h700m-sys-XXXXXX");
	CHECK(mkdtemp(g_sys) != NULL);
	snprintf(dir, sizeof dir, "%s/class", g_sys); mkdir(dir, 0755);
	snprintf(dir, sizeof dir, "%s/class/backlight", g_sys); mkdir(dir, 0755);
	snprintf(dir, sizeof dir, "%s/class/backlight/backlight", g_sys); mkdir(dir, 0755);
	setenv("PP_SYSFS", g_sys, 1);
	put("max_brightness", "2499\n"); /* the RG SP's */
	put("brightness", "1249\n");
	put("bl_power", "0\n");
	CHECK(pp_brightness_get() == 5);
	CHECK(pp_brightness_set(10) == 0 && get("brightness") == 2499);
	CHECK(pp_brightness_set(1) == 0 && get("brightness") == 249);
	CHECK(pp_brightness_set(5) == 0 && get("brightness") == 1249);
	CHECK(pp_brightness_set(0) == 0 && get("brightness") == 249);  /* never 0 */
	CHECK(pp_backlight_power(0) == 0 && get("bl_power") == 4 && get("brightness") == 249);
	CHECK(pp_backlight_power(1) == 0 && get("bl_power") == 0);
	put("max_brightness", "160\n");                                  /* read each time */
	CHECK(pp_brightness_set(10) == 0 && get("brightness") == 160);
	setenv("PP_SYSFS", "/nonexistent-h700m", 1);
	CHECK(pp_brightness_get() == 5 && pp_brightness_set(3) == -1);   /* no class: nothing, no crash */

	CHECK(!has("light_set")); /* test mode off */
	pp_performance_on();
	CHECK(pp_rtc_wakealarm(0) == 0 && pp_rtc_wakealarm(12345) == -1);
}

/* ---- sound ---- */

static void check_volume_table(void)
{
	/* In 0.01 dB: Line Out's raw 2..31 = -43.5 + 1.5 (raw - 2), the DAC's 0..63 = -73.08 + 1.16 raw (sun4i-codec.c). */
	static const int want[21] = { 0, -5400, -4800, -4200, -3750, -3300, -2850, -2550, -2250, -1950, -1650, -1350,
	                              -1200, -1050, -900, -750, -600, -450, -300, -150, 0 };
	CHECK(pp_h700_lineout_raw(0) == 0 && pp_h700_lineout_raw(-1) == 0 && pp_h700_lineout_raw(21) == 31);
	for (int l = 1; l <= 20; l++) {
		int db = -4350 + 150 * (pp_h700_lineout_raw(l) - 2) - 7308 + 116 * pp_h700_dac_raw(l);
		CHECK(pp_h700_lineout_raw(l) >= 2 && abs(db - want[l]) <= 20);
	}
	CHECK(pp_h700_dac_raw(-1) == 63 && pp_h700_dac_raw(0) == 63 && pp_h700_dac_raw(21) == 63);
}

/* Test mode off: the controls logged once before any write, the four written (Line Out's switch,
 * the DAC's volume, the DAC switch last), nothing else; no volume_set line for a write that
 * worked; no second control log; no tone. */
static void check_sound(void)
{
	CHECK(pp_volume_set(7) == 0);    /* before the set-up: kept, nothing written */
	CHECK(g_ctl_writes == 0 && !has("audio_control"));
	CHECK(pp_audio_setup() == 0);
	CHECK(has("audio_controls card=Codec count=8 from=0 names='DAC Playback Volume','Line Out Playback Volume',"
	          "'Line Out Playback Switch','Headphone Jack','Speaker Switch','DAC Playback Switch',"
	          "'DAC Reversed Playback Switch','Line Out Source Playback Route'\n"));
	/* The RG SP's own lines, byte for byte. */
	CHECK(has("audio_control name='DAC Playback Volume' type=int count=1 min=0 max=63 value=63 items=''\n"));
	CHECK(has("audio_control name='Line Out Playback Volume' type=int count=1 min=0 max=31 value=0 items=''\n"));
	CHECK(has("audio_control name='Line Out Playback Switch' type=bool count=2 min=0 max=1 value=0,0 items=''\n"));
	CHECK(has("audio_control name='Headphone Jack' type=bool count=1 min=0 max=1 value=0 items=''\n"));
	CHECK(has("audio_control name='Speaker Switch' type=bool count=1 min=0 max=1 value=1 items=''\n"));
	CHECK(has("audio_control name='DAC Playback Switch' type=bool count=2 min=0 max=1 value=0,0 items=''\n"));
	CHECK(has("audio_control name='DAC Reversed Playback Switch' type=bool count=2 min=0 max=1 value=0,0 items=''\n"));
	CHECK(has("audio_control name='Line Out Source Playback Route' type=enum count=2 min=0 max=1 value=0,0 items='Stereo|Mono Differential'\n"));
	CHECK(count("audio_control name=") == 8 && !has("when="));
	CHECK(has("audio_setup line_out_switch_rc=0 dac_volume_rc=0 dac_switch_rc=0\n"));
	CHECK(g_ctls[CTL_LINE_SW].value[0] == 1 && g_ctls[CTL_LINE_SW].value[1] == 1 && g_ctls[CTL_DAC_VOL].value[0] == 63);
	CHECK(g_ctls[CTL_DAC_SW].value[0] == 1 && g_ctls[CTL_DAC_SW].value[1] == 1 && g_ctls[CTL_DAC_SW].writes == 1);
	/* Line Out's switch, the DAC at 63, the DAC switch, then the speaker from the jack (out: on). */
	CHECK(!strcmp(g_ctl_order, "3165"));
	CHECK(has("audio_setup line_out_switch_rc=0 dac_volume_rc=0 dac_switch_rc=0\nspeaker_switch on=1 why=start rc=0 ms="));
	CHECK(g_ctls[CTL_SPK].value[0] == 1 && g_ctls[CTL_SPK].writes == 1);
	CHECK(g_ctls[CTL_LINE_VOL].writes == 0); /* the level waits for the worker's pp_volume_set */
	CHECK(pp_volume_set(15) == 0 && g_ctls[CTL_LINE_VOL].value[0] == 26 && g_ctls[CTL_LINE_VOL].writes == 1);
	CHECK(pp_volume_set(0) == 0 && g_ctls[CTL_LINE_VOL].value[0] == 0);
	CHECK(pp_volume_set(1) == 0 && g_ctls[CTL_LINE_VOL].value[0] == 2 && g_ctls[CTL_DAC_VOL].value[0] == 54);
	CHECK(pp_volume_set(25) == 0 && g_ctls[CTL_LINE_VOL].value[0] == 31
	      && g_ctls[CTL_DAC_VOL].value[0] == 63);
	CHECK(!has("volume_set")); /* test mode off: written, not logged */
	CHECK(pp_audio_setup() == 0 && count("audio_control name=") == 8); /* after a wake: logged once only */
	CHECK(count("audio_setup line_out_switch_rc=0 dac_volume_rc=0 dac_switch_rc=0\n") == 2 && g_ctls[CTL_DAC_SW].writes == 2);
	CHECK(!strcmp(g_ctl_order, "3165212121213165")); /* four levels between the two set-ups */
	CHECK(count("speaker_switch on=1 why=start rc=0 ms=") == 2 && g_ctls[CTL_SPK].writes == 2);
	CHECK(g_ctls[CTL_JACK].writes + g_ctls[CTL_DAC_REV].writes + g_ctls[CTL_ROUTE].writes == 0);
	CHECK(g_ctl_writes == g_ctls[CTL_LINE_SW].writes + g_ctls[CTL_DAC_VOL].writes + g_ctls[CTL_LINE_VOL].writes
	                      + g_ctls[CTL_DAC_SW].writes + g_ctls[CTL_SPK].writes); /* never another control */
	pp_audio_ensure("check");
	CHECK(has("audio_check why=check level=20\n"));
	usleep(50000);
	CHECK(g_pcm_opens == 0 && !has("tone ") && !has("tone_pcm"));
}

/* In children, each with the menu's state fresh: a control missing, a control not as expected, no
 * mixer at all, and test mode with its lines and the tone. */
static int child(void (*fn)(void))
{
	fflush(stderr);
	pid_t pid = fork();
	if (pid == 0) {
		g_fail = 0;
		g_events[0] = 0;
		fn();
		if ((g_fail || getenv("H700M_DUMP_ALL")) && getenv("H700M_DUMP")) fprintf(stderr, "---- events:\n%s----\n", g_events);
		_exit(g_fail);
	}
	int st = 0;
	return pid > 0 && waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0;
}

static void sound_missing(void)
{
	g_ctl_missing = CTL_LINE_SW;
	CHECK(pp_audio_setup() == 0);
	CHECK(count("audio_control name=") == 7);
	CHECK(has("audio_setup line_out_switch_rc=-2 dac_volume_rc=0 dac_switch_rc=0\n"));
	CHECK(pp_volume_set(10) == 0 && g_ctls[CTL_LINE_VOL].value[0] == 20);
}

/* A wake at a low level: the set-up never turns the DAC up. */
static void sound_wake_quiet(void)
{
	CHECK(pp_audio_setup() == 0 && g_ctls[CTL_DAC_VOL].value[0] == 63);
	CHECK(pp_volume_set(1) == 0 && pp_audio_setup() == 0);
	CHECK(g_ctls[CTL_DAC_VOL].value[0] == 54 && g_ctls[CTL_LINE_VOL].value[0] == 2);
}

static void sound_missing_dac_switch(void)
{
	g_ctl_missing = CTL_DAC_SW;
	CHECK(pp_audio_setup() == 0);
	CHECK(count("audio_control name=") == 7);
	CHECK(has("audio_setup line_out_switch_rc=0 dac_volume_rc=0 dac_switch_rc=-2\n") && g_ctls[CTL_DAC_SW].writes == 0);
	CHECK(pp_volume_set(10) == 0 && g_ctls[CTL_LINE_VOL].value[0] == 20);
}

static void sound_unexpected(void)
{
	g_ctls[CTL_DAC_VOL].max = 127; /* not the DAC the menu knows: left alone */
	g_ctls[CTL_LINE_VOL].type = SNDRV_CTL_ELEM_TYPE_BOOLEAN;
	g_ctls[CTL_DAC_SW].type = SNDRV_CTL_ELEM_TYPE_INTEGER; /* an int 0..1 is not the switch the menu knows */
	CHECK(pp_audio_setup() == 0);
	CHECK(has("audio_setup line_out_switch_rc=0 dac_volume_rc=-33 dac_switch_rc=-33\n"));
	CHECK(g_ctls[CTL_DAC_VOL].writes == 0 && g_ctls[CTL_DAC_SW].writes == 0);
	CHECK(pp_volume_set(10) == 0 && g_ctls[CTL_LINE_VOL].writes == 0);
	CHECK(has("volume_set level=10 raw=20 rc=-33 dac=63 dac_rc=-33\n")); /* a failed write is logged, test mode or not */
}

static void sound_none(void)
{
	g_ctl_open_fails = 1;
	CHECK(pp_audio_setup() == 0);
	CHECK(has("audio_controls error=No such file or directory\n"));
	CHECK(has("audio_setup line_out_switch_rc=-19 dac_volume_rc=-19 dac_switch_rc=-19\nspeaker_switch on=1 why=start rc=-19 ms="));
	CHECK(pp_volume_set(10) == 0 && has("volume_set level=10 raw=20 rc=-2 dac=63 dac_rc=-2\n"));
	/* A change with no mixer: the speaker's own open fails, logged, and the menu goes on. */
	struct pp_key_event ev[4];
	g_jack_state = 1;
	CHECK(feed(&g_node[1], EV_SW, SW_HEADPHONE_INSERT, 1, ev, 4) == 0);
	CHECK(wait_for("speaker_switch on=0 why=jack rc=-2 ms="));
	CHECK(g_ctl_writes == 0);
}

static void sound_hwtest(void)
{
	snprintf(g_cmdline, sizeof g_cmdline, "root=/dev/mmcblk0p2 pp_hwtest=1 pp_testlog=1\n");
	pp_hwtest_init(pp_now_ms());
	CHECK(pp_hwtest == 1);
	setenv("PP_SYSFS", g_sys, 1);
	put("max_brightness", "2499\n");
	CHECK(pp_audio_setup() == 0 && g_pcm_opens == 0); /* no tone before the level is written */
	/* The controls once more after the set-up's writes: the same lines, when=after_setup last. */
	CHECK(count("audio_control name=") == 16 && count(" when=after_setup\n") == 8 && count("audio_controls ") == 1);
	CHECK(has("audio_control name='DAC Playback Switch' type=bool count=2 min=0 max=1 value=1,1 items='' when=after_setup\n"));
	CHECK(has("audio_control name='Line Out Playback Switch' type=bool count=2 min=0 max=1 value=1,1 items='' when=after_setup\n"));
	CHECK(has("audio_control name='DAC Playback Volume' type=int count=1 min=0 max=63 value=63 items='' when=after_setup\n"));
	CHECK(has("audio_control name='Line Out Source Playback Route' type=enum count=2 min=0 max=1 value=0,0 items='Stereo|Mono Differential' when=after_setup\n"));
	{
		/* In order: the first eight before the writes, audio_setup, then the eight after. */
		pthread_mutex_lock(&g_ev_lock);
		const char *a = strstr(g_events, "audio_setup "), *w = strstr(g_events, " when=after_setup");
		int before = 0;
		for (const char *p = g_events; a && (p = strstr(p, "audio_control name=")) && p < a; p++) before++;
		pthread_mutex_unlock(&g_ev_lock);
		CHECK(a && before == 8 && w && w > a);
	}
	CHECK(pp_volume_set(15) == 0 && has("volume_set level=15 raw=26 rc=0 dac=63 dac_rc=0\n"));
	CHECK(wait_for("tone why=first level=15 "));
	CHECK(wait_for("tone_pcm why=first level=15 "));
	CHECK(g_pcm_opens == 1 && g_pcm_prepares == 1 && g_pcm_drains == 1 && g_pcm_bad_params == 0);
	CHECK(g_pcm_sw_calls == 1 && g_pcm_bad_sw == 0);
	/* 0.3 s at 48 kHz, -12 dBFS, then zeros to the period's end and one whole buffer more: 15 + 4
	 * periods, so the drain ends where the writes did and the ring holds only silence then. */
	CHECK(g_pcm_frames == 19456 && g_pcm_frames % 1024 == 0 && g_pcm_peak > 7000 && g_pcm_peak <= 8192);
	CHECK(has("tone_pcm why=first level=15 step=end rc=0 state=setup hw_ptr=19456 appl_ptr=19456 avail=4096 delay=0 "
	          "written=19456 write_calls=5 rate=48000 channels=2 format=S16_LE period=1024 buffer=4096 "
	          "start_threshold=1 stop_threshold=4096 avail_min=1024 sw_params_rc=0\n"));
	{
		/* The samples: both channels the same; 10 ms (480 frames) in and out, no step bigger than a
		 * sine's own at the ends; silence from frame 14400 to the end, the last buffer included. */
		int same = 1, ramp = 1, quiet = 1, peak_mid = 0;
		for (int i = 0; i < 19456; i++) {
			int l = g_pcm_buf[2 * i], r = g_pcm_buf[2 * i + 1];
			if (l != r) same = 0;
			if (i >= 14400 && l) quiet = 0;
			if (i < 480 && abs(l) > 8192 * i / 480 + 1) ramp = 0;
			if (i < 14400 && 14399 - i < 480 && abs(l) > 8192 * (14399 - i) / 480 + 1) ramp = 0;
			if (i >= 480 && i < 13920 && abs(l) > peak_mid) peak_mid = abs(l);
		}
		CHECK(same && ramp && quiet && peak_mid > 8100);
		CHECK(g_pcm_buf[2 * 14399] == 0 && g_pcm_buf[2 * 246] != 0);
	}
	{
		/* tone why=<first|volume> level=<n> ms_after_first_frame=<n> open_ms=<n> prepare_ms=<n> write_ms=<n> rc=<n> */
		pthread_mutex_lock(&g_ev_lock);
		const char *t = strstr(g_events, "tone why=first");
		unsigned long long after = 99, o = 99, p = 0, w = 99;
		int rc = 99, got = t ? sscanf(t, "tone why=first level=15 ms_after_first_frame=%llu open_ms=%llu prepare_ms=%llu write_ms=%llu rc=%d",
		                              &after, &o, &p, &w, &rc) : 0;
		pthread_mutex_unlock(&g_ev_lock);
		CHECK(got == 5 && rc == 0 && p >= 19 && after < 1000);
	}
	CHECK(pp_volume_set(15) == 0 && pp_audio_setup() == 0); /* the same level, a wake: no tone */
	CHECK(count(" when=after_setup\n") == 8); /* the second log is once a boot */
	CHECK(pp_volume_set(16) == 0);
	CHECK(wait_for("tone why=volume level=16 "));
	CHECK(pp_volume_set(0) == 0 && wait_for("tone why=volume level=0 ") && has("volume_set level=0 raw=0 rc=0 dac=63 dac_rc=0\n"));
	CHECK(wait_for("tone_pcm why=volume level=0 "));
	usleep(100000);
	CHECK(count("tone why=") == 3 && count("tone_pcm why=") == 3 && g_pcm_opens == 3);
	{
		/* Each tone line is followed by its tone_pcm line. */
		pthread_mutex_lock(&g_ev_lock);
		int ok = 1;
		for (const char *p = g_events; (p = strstr(p, "tone why=")); p++) {
			const char *nl = strchr(p, '\n');
			if (!nl || strncmp(nl + 1, "tone_pcm why=", 13)) ok = 0;
		}
		pthread_mutex_unlock(&g_ev_lock);
		CHECK(ok);
	}
	CHECK(pp_brightness_set(1) == 0 && has("light_set level=1 raw=249\n"));
	CHECK(pp_brightness_set(10) == 0 && has("light_set level=10 raw=2499\n"));
}

/* The card's failure (the DAC switch was off, the stream stalled): the tone line as on the card,
 * and its tone_pcm line with the figures that show where it stopped. */
static void sound_stall(void)
{
	snprintf(g_cmdline, sizeof g_cmdline, "root=/dev/mmcblk0p2 pp_hwtest=1 pp_testlog=1\n");
	pp_hwtest_init(pp_now_ms());
	g_pcm_stall = 1;
	CHECK(pp_audio_setup() == 0 && pp_volume_set(14) == 0);
	CHECK(wait_for("tone_pcm why=first level=14 "));
	CHECK(has(" rc=-5\ntone_pcm why=first level=14 step=write rc=-5 state=running hw_ptr=64 appl_ptr=4160 avail=0 "
	          "delay=4096 written=4160 write_calls=3 rate=48000 channels=2 format=S16_LE period=1024 buffer=4096 "
	          "start_threshold=1 stop_threshold=4096 avail_min=1024 sw_params_rc=0\n"));
	CHECK(g_pcm_drains == 0 && g_pcm_opens == 1);
	CHECK(pp_volume_set(15) == 0 && wait_for("tone_pcm why=volume level=15 step=write rc=-5 ")); /* the menu goes on */
}

/* SW_PARAMS refused: the kernel's defaults stay, the tone plays all the same. */
static void sound_sw_refused(void)
{
	snprintf(g_cmdline, sizeof g_cmdline, "root=/dev/mmcblk0p2 pp_hwtest=1 pp_testlog=1\n");
	pp_hwtest_init(pp_now_ms());
	g_pcm_sw_refuse = 1;
	CHECK(pp_audio_setup() == 0 && pp_volume_set(14) == 0);
	CHECK(wait_for("tone_pcm why=first level=14 "));
	CHECK(has(" rc=0\ntone_pcm why=first level=14 step=end rc=0 state=setup hw_ptr=19456 appl_ptr=19456 avail=4096 "
	          "delay=0 written=19456 write_calls=5 rate=48000 channels=2 format=S16_LE period=1024 buffer=4096 "
	          "start_threshold=- stop_threshold=- avail_min=- sw_params_rc=-22\n"));
	CHECK(g_pcm_frames == 19456 && g_pcm_drains == 1);
}

/* No PCM device: the tone line as before, and a tone_pcm line with nothing got. */
static void sound_no_pcm(void)
{
	snprintf(g_cmdline, sizeof g_cmdline, "root=/dev/mmcblk0p2 pp_hwtest=1 pp_testlog=1\n");
	pp_hwtest_init(pp_now_ms());
	g_pcm_missing = 1;
	CHECK(pp_audio_setup() == 0 && pp_volume_set(14) == 0);
	CHECK(wait_for("tone_pcm why=first level=14 "));
	CHECK(has(" prepare_ms=0 write_ms=0 rc=-2\ntone_pcm why=first level=14 step=open rc=-2 state=- hw_ptr=- appl_ptr=- "
	          "avail=- delay=- written=0 write_calls=0 rate=- channels=- format=- period=- buffer=- "
	          "start_threshold=- stop_threshold=- avail_min=- sw_params_rc=-\n"));
}

/* ---- the speaker while headphones are in (kernel_h700_mainline.h, the headphone jack) ---- */

/* A jack event read as main.c's run_game reads it during a game: from the nodes pp_input_fds gives
 * with while_game set (every node but the joypad), by poll and pp_input_read. 1 if the jack's
 * node was among them. */
static int game_loop_reads_jack(int value)
{
	int fds[PP_MAX_INPUT_FDS], nf = pp_input_fds(fds, PP_MAX_INPUT_FDS, 1), seen = 0;
	struct pollfd pfd[PP_MAX_INPUT_FDS];
	struct pp_key_event ev[16];
	struct stat a, b;
	fstat(g_node[1].rfd, &a);
	for (int i = 0; i < nf; i++) {
		pfd[i].fd = fds[i];
		pfd[i].events = POLLIN;
		if (fstat(fds[i], &b) == 0 && a.st_ino == b.st_ino) seen = 1;
	}
	g_jack_state = value;
	if (write(g_node[1].wfd, (struct input_event[2]){ { .type = EV_SW, .code = SW_HEADPHONE_INSERT, .value = value }, { .type = EV_SYN } },
	          2 * sizeof(struct input_event)) < 0) return 0;
	if (poll(pfd, (nfds_t)nf, 1000) <= 0) return 0;
	for (int i = 0; i < nf; i++)
		if (pfd[i].revents & POLLIN) CHECK(pp_input_read(pfd[i].fd, ev, 16) == 0); /* no key from the jack */
	return seen;
}

/* In, out, in during a game, out while the queue was not read (the flush after a game): one write
 * each, the right way round, nothing else written; then the set-up after a wake from the state. */
static void speaker_sequence(void)
{
	struct pp_key_event ev[4];
	CHECK(pp_audio_setup() == 0 && has("speaker_switch on=1 why=start rc=0 ms=") && g_ctls[CTL_SPK].value[0] == 1);
	int before = g_ctl_writes;
	g_jack_state = 1;
	CHECK(feed(&g_node[1], EV_SW, SW_HEADPHONE_INSERT, 1, ev, 4) == 0);
	CHECK(wait_for("jack headphones=1\nspeaker_switch on=0 why=jack rc=0 ms="));
	CHECK(g_ctls[CTL_SPK].value[0] == 0);
	CHECK(game_loop_reads_jack(0)); /* the jack's node is read during a game */
	CHECK(wait_for("jack headphones=0\nspeaker_switch on=1 why=jack rc=0 ms="));
	CHECK(g_ctls[CTL_SPK].value[0] == 1);
	CHECK(game_loop_reads_jack(1));
	CHECK(wait_count("speaker_switch on=0 why=jack rc=0 ms=", 2));
	CHECK(g_ctls[CTL_SPK].value[0] == 0);
	/* Pulled while a game had the queue: the flush after it asks the kernel. */
	g_jack_state = 0;
	if (write(g_node[1].wfd, (struct input_event[2]){ { .type = EV_SW, .code = SW_HEADPHONE_INSERT, .value = 0 }, { .type = EV_SYN } },
	          2 * sizeof(struct input_event)) < 0) CHECK(0);
	pp_input_flush();
	CHECK(wait_count("speaker_switch on=1 why=jack rc=0 ms=", 2));
	usleep(50000);
	CHECK(g_ctls[CTL_SPK].writes == 5 && g_ctl_writes == before + 4); /* one write a change, nothing else */
	CHECK(count("speaker_switch ") == 5);
	/* The same state again (a repeated event): no write. A wake's set-up: written from the state. */
	CHECK(feed(&g_node[1], EV_SW, SW_HEADPHONE_INSERT, 0, ev, 4) == 0);
	usleep(50000);
	CHECK(count("speaker_switch ") == 5);
	CHECK(pp_audio_setup() == 0 && count("speaker_switch on=1 why=start rc=0 ms=") == 2);
	CHECK(count("audio_control name=") == 8); /* the controls logged once a boot, as before */
}

/* The write that powers the Speaker up with a stream running takes the 700 ms (stood in: 300 ms):
 * the jack's reader returns at once, a volume write goes on meanwhile, the line has the time. */
static void speaker_slow_power_up(void)
{
	struct pp_key_event ev[4];
	CHECK(pp_audio_setup() == 0);
	g_jack_state = 1;
	CHECK(feed(&g_node[1], EV_SW, SW_HEADPHONE_INSERT, 1, ev, 4) == 0);
	CHECK(wait_for("speaker_switch on=0 why=jack rc=0 "));
	g_spk_slow_ms = 300;
	uint64_t t0 = pp_now_ms();
	CHECK(game_loop_reads_jack(0));
	CHECK(pp_now_ms() - t0 < 100); /* the game's loop did not wait for the write */
	usleep(50000);
	uint64_t t1 = pp_now_ms();
	CHECK(pp_volume_set(12) == 0 && g_ctls[CTL_LINE_VOL].value[0] == 23);
	CHECK(pp_now_ms() - t1 < 1000 && !has("speaker_switch on=1 why=jack")); /* the stand-in has no kernel lock */
	CHECK(wait_for("speaker_switch on=1 why=jack rc=0 ms="));
	{
		pthread_mutex_lock(&g_ev_lock);
		const char *p = strstr(g_events, "speaker_switch on=1 why=jack rc=0 ms=");
		unsigned long ms = p ? strtoul(p + strlen("speaker_switch on=1 why=jack rc=0 ms="), NULL, 10) : 0;
		pthread_mutex_unlock(&g_ev_lock);
		CHECK(ms >= 290 && ms < 1000);
	}
}

/* Headphones pulled while asleep: the flush after the wake finds it, and the wake's set-up leaves
 * the slow write (the speaker's power-up) to the thread, so the set-up returns at once; one write. */
static void speaker_changed_asleep(void)
{
	struct pp_key_event ev[4];
	CHECK(pp_audio_setup() == 0);
	g_jack_state = 1;
	CHECK(feed(&g_node[1], EV_SW, SW_HEADPHONE_INSERT, 1, ev, 4) == 0);
	CHECK(wait_for("speaker_switch on=0 why=jack rc=0 "));
	usleep(50000);
	int writes = g_ctls[CTL_SPK].writes, starts = count("speaker_switch on=1 why=start");
	g_spk_slow_ms = 300;
	g_jack_state = 0; /* out while asleep: the event waits unread */
	if (write(g_node[1].wfd, (struct input_event[2]){ { .type = EV_SW, .code = SW_HEADPHONE_INSERT, .value = 0 }, { .type = EV_SYN } },
	          2 * sizeof(struct input_event)) < 0) CHECK(0);
	uint64_t t0 = pp_now_ms();
	pp_input_flush();
	CHECK(pp_audio_setup() == 0);
	CHECK(pp_now_ms() - t0 < 100); /* neither waited for the 300 ms */
	CHECK(wait_for("speaker_switch on=1 why=jack rc=0 ms="));
	usleep(100000);
	CHECK(g_ctls[CTL_SPK].value[0] == 1 && g_ctls[CTL_SPK].writes == writes + 1);
	CHECK(count("speaker_switch on=1 why=start") == starts);
	/* The next wake, nothing changed: in place again, at once. */
	g_spk_slow_ms = 0;
	CHECK(pp_audio_setup() == 0 && count("speaker_switch on=1 why=start") == starts + 1);
}

/* A change while the thread is in a slow write: written again after it, with the latest state. */
static void speaker_change_during_write(void)
{
	struct pp_key_event ev[4];
	CHECK(pp_audio_setup() == 0);
	g_jack_state = 1;
	CHECK(feed(&g_node[1], EV_SW, SW_HEADPHONE_INSERT, 1, ev, 4) == 0);
	CHECK(wait_for("speaker_switch on=0 why=jack rc=0 "));
	g_spk_slow_ms = 300;
	g_jack_state = 0;
	CHECK(feed(&g_node[1], EV_SW, SW_HEADPHONE_INSERT, 0, ev, 4) == 0); /* out: on, slowly */
	usleep(100000);
	g_jack_state = 1;
	CHECK(feed(&g_node[1], EV_SW, SW_HEADPHONE_INSERT, 1, ev, 4) == 0); /* in again during it */
	CHECK(wait_for("speaker_switch on=1 why=jack rc=0 "));
	CHECK(wait_count("speaker_switch on=0 why=jack rc=0 ms=", 2));
	usleep(50000);
	CHECK(g_ctls[CTL_SPK].value[0] == 0); /* the last state wins */
}

static void speaker_missing(void)
{
	struct pp_key_event ev[4];
	g_ctl_missing = CTL_SPK;
	CHECK(pp_audio_setup() == 0);
	CHECK(count("audio_control name=") == 7);
	CHECK(has("audio_setup line_out_switch_rc=0 dac_volume_rc=0 dac_switch_rc=0\nspeaker_switch on=1 why=start rc=-2 ms="));
	g_jack_state = 1;
	CHECK(feed(&g_node[1], EV_SW, SW_HEADPHONE_INSERT, 1, ev, 4) == 0);
	CHECK(wait_for("speaker_switch on=0 why=jack rc=-2 ms="));
	CHECK(pp_volume_set(10) == 0 && g_ctls[CTL_LINE_VOL].value[0] == 20); /* the menu goes on */
	CHECK(g_ctls[CTL_SPK].writes == 0);
}

static void speaker_not_a_switch(void)
{
	g_ctls[CTL_SPK].type = SNDRV_CTL_ELEM_TYPE_INTEGER; /* not the pin switch the menu knows: left alone */
	CHECK(pp_audio_setup() == 0);
	CHECK(has("speaker_switch on=1 why=start rc=-33 ms=") && g_ctls[CTL_SPK].writes == 0);
	struct pp_key_event ev[4];
	g_jack_state = 1;
	CHECK(feed(&g_node[1], EV_SW, SW_HEADPHONE_INSERT, 1, ev, 4) == 0);
	CHECK(wait_for("speaker_switch on=0 why=jack rc=-33 ms=") && g_ctls[CTL_SPK].writes == 0);
}

/* Before check_input in the parent: the set-up runs before the jack is known (the worker can be
 * first): nothing then, and the jack's first state is the start's write. */
static void speaker_jack_late(void)
{
	CHECK(pp_audio_setup() == 0 && !has("speaker_switch"));
	g_jack_state = 1;
	CHECK(pp_input_open() == 5);
	CHECK(wait_for("speaker_switch on=0 why=start rc=0 ms="));
	pthread_mutex_lock(&g_ev_lock);
	const char *jack = strstr(g_events, "jack headphones=1\n");
	CHECK(jack && strstr(jack, "speaker_switch on=0 why=start rc=0 ms="));
	pthread_mutex_unlock(&g_ev_lock);
	CHECK(g_ctls[CTL_SPK].value[0] == 0 && g_ctls[CTL_SPK].writes == 1);
	struct pp_key_event ev[4];
	g_jack_state = 0;
	CHECK(feed(&g_node[1], EV_SW, SW_HEADPHONE_INSERT, 0, ev, 4) == 0);
	CHECK(wait_for("speaker_switch on=1 why=jack rc=0 ms="));
}

/* The device's facts PP_CAP_JACK_SPEAKER and PP_CAP_LID at 0 (device_facts.h; this build's built-in
 * values are 1), with both nodes there and headphones in: neither node is taken (the V4 has a jack
 * node and the fact 0: finding the node must never turn it on), no jack or lid line, the set-up
 * and a flush write no Speaker Switch, and their events reach nothing. */
static void jack_and_lid_off_by_facts(void)
{
	CHECK(pp_cap.jack_speaker == 1 && pp_cap.lid == 1); /* the built-in values */
	pp_cap.jack_speaker = 0;
	pp_cap.lid = 0;
	g_jack_state = 1;
	CHECK(pp_input_open() == 3); /* pek, volume, gamepad */
	CHECK(pp_audio_setup() == 0);
	int fds[PP_MAX_INPUT_FDS];
	CHECK(pp_input_fds(fds, PP_MAX_INPUT_FDS, 0) == 4); /* the watch on /dev/input, then the three */
	struct pp_key_event ev[4];
	CHECK(feed(&g_node[1], EV_SW, SW_HEADPHONE_INSERT, 0, ev, 4) == 0);
	CHECK(feed(&g_node[3], EV_SW, SW_LID, 0, ev, 4) == 0);
	pp_input_flush();
	usleep(50000);
	/* Unread, as no node was taken: out of the pipes, which the parent's nodes share. */
	struct input_event left[8];
	int nleft = 0;
	for (int i = 1; i <= 3; i += 2)
		for (ssize_t r; (r = read(g_node[i].rfd, left, sizeof left)) > 0;) nleft += (int)(r / (ssize_t)sizeof left[0]);
	CHECK(nleft == 4); /* both events and their EV_SYN: nothing read them */
	CHECK(pp_input_lid_closed() == 0 && pp_lid_read() == 0 && pp_lid_state() == -1 && pp_input_lid_event() == -1);
	CHECK(!has("jack headphones") && !has("lid_switch") && !has("speaker_switch"));
	CHECK(g_ctls[CTL_SPK].writes == 0 && g_ctls[CTL_SPK].value[0] == 1);
}

/* No jack at all (no node): the set-up writes nothing for the speaker, which stays as it is. */
static void speaker_no_jack(void)
{
	CHECK(pp_audio_setup() == 0);
	usleep(50000);
	CHECK(!has("speaker_switch") && g_ctls[CTL_SPK].writes == 0 && g_ctls[CTL_SPK].value[0] == 1);
}

/* ---- test logging: pp_testlog=1 (kernel_h700_mainline.h) ---- */

static void check_testlog_parse(void)
{
	static const struct { const char *line; int on; } cases[] = {
		{ "root=/dev/mmcblk0p2 ro pp_testlog=1 quiet", 1 },
		{ "root=/dev/mmcblk0p2 pp_testlog=1\n", 1 },
		{ "a\tpp_testlog=1\tb", 1 },
		{ "pp_testlog=0 pp_testlog=1", 1 },
		{ "pp_testlog=1 pp_testlog=0", 0 }, /* the last word decides */
		{ "pp_testlog=10", 0 },
		{ "pp_testlog=", 0 },
		{ "pp_testlog", 0 },
		{ "xpp_testlog=1", 0 },
		{ "pp_testlog=yes", 0 },
		{ "pp_hwtest=1", 0 }, /* the test mode does not imply it */
		{ "", 0 },
		{ "root=/dev/mmcblk0p2 rootwait ro init=/init frontend=paperplane pp_entry=test\n", 0 },
	};
	for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
		int got = pp_testlog_parse(cases[i].line);
		CHECK(got == cases[i].on);
		if (got != cases[i].on) fprintf(stderr, "  [%s]\n", cases[i].line);
	}
	CHECK(pp_hwtest_parse("pp_testlog=1") == 0); /* nor the other way round */
}

/* A plain image's command line: neither word. */
static void testlog_off(void)
{
	snprintf(g_cmdline, sizeof g_cmdline, "root=/dev/mmcblk0p2 rootwait ro init=/init frontend=paperplane\n");
	pp_hwtest_init(pp_now_ms());
	CHECK(pp_testlog == 0 && pp_hwtest == 0 && !has("testlog") && !has("hwtest"));
}

/* pp_hwtest alone: its own line, not the test logging. */
static void testlog_not_by_hwtest(void)
{
	snprintf(g_cmdline, sizeof g_cmdline, "root=/dev/mmcblk0p2 pp_hwtest=1\n");
	pp_hwtest_init(pp_now_ms());
	CHECK(pp_hwtest == 1 && pp_testlog == 0 && has("hwtest on=1\n") && !has("testlog"));
}

/* Keys without the word: the lid's state read at the start, not logged; the kernel's own repeats
 * (gpio-keys-volume repeats by itself) never make a key, one at a time or several in one read, so
 * a held volume key is one press and one release here, and only the menu's own repeat steps it. */
static void testlog_off_input(void)
{
	testlog_off();
	CHECK(pp_input_open() == 5);
	CHECK(pp_input_lid_closed() == 1 && !has("lid_switch"));
	CHECK(has("jack headphones=0\n"));
	struct pp_key_event ev[16];
	for (int code = 114; code <= 115; code++) {
		enum pp_btn b = code == 114 ? B_VOLDOWN : B_VOLUP;
		CHECK(feed(&g_node[2], EV_KEY, code, 1, ev, 16) == 1 && ev[0].btn == b && ev[0].pressed);
		for (int i = 0; i < 30; i++) CHECK(feed(&g_node[2], EV_KEY, code, 2, ev, 16) == 0);
		CHECK(feed(&g_node[2], EV_KEY, code, 0, ev, 16) == 1 && ev[0].btn == b && !ev[0].pressed);
	}
	struct input_event q[12];
	memset(q, 0, sizeof q);
	for (int i = 0; i < 12; i += 2) {
		q[i].type = EV_KEY;
		q[i].code = 114;
		q[i].value = i == 0 ? 1 : i == 10 ? 0 : 2;
		q[i + 1].type = EV_SYN;
	}
	CHECK(write(g_node[2].wfd, q, sizeof q) == (ssize_t)sizeof q);
	int fds[PP_MAX_INPUT_FDS], nf = pp_input_fds(fds, PP_MAX_INPUT_FDS, 0), got = 0;
	struct stat a, b;
	fstat(g_node[2].rfd, &a);
	for (int i = 0; i < nf; i++)
		if (fstat(fds[i], &b) == 0 && a.st_ino == b.st_ino) got += pp_input_read(fds[i], ev + got, 16 - got);
	CHECK(got == 2 && ev[0].btn == B_VOLDOWN && ev[0].pressed && ev[1].btn == B_VOLDOWN && !ev[1].pressed);
	CHECK(!has("key_raw"));
}

/* The sound without the word: the same writes in the same order as check_sound's, with only the list
 * and the five controls' descriptions asked for (no values, no card name), nothing logged; a jack
 * change still logged. */
static void testlog_off_sound(void)
{
	testlog_off();
	CHECK(pp_audio_setup() == 0);
	CHECK(!strcmp(g_ctl_order, "3165"));
	CHECK(g_ctls[CTL_LINE_SW].value[0] == 1 && g_ctls[CTL_LINE_SW].value[1] == 1 && g_ctls[CTL_DAC_VOL].value[0] == 63);
	CHECK(g_ctls[CTL_DAC_SW].value[0] == 1 && g_ctls[CTL_DAC_SW].value[1] == 1 && g_ctls[CTL_SPK].value[0] == 1);
	CHECK(g_ctl_infos == 5 && g_ctl_reads == 0 && g_card_infos == 0);
	CHECK(pp_volume_set(15) == 0 && g_ctls[CTL_LINE_VOL].value[0] == 26);
	CHECK(pp_audio_setup() == 0 && g_ctl_infos == 5); /* a wake: nothing asked again */
	CHECK(!strcmp(g_ctl_order, "3165213165"));
	CHECK(!has("audio_control") && !has("audio_setup") && !has("speaker_switch") && !has("volume_set"));
	struct pp_key_event ev[4];
	g_jack_state = 1;
	CHECK(feed(&g_node[1], EV_SW, SW_HEADPHONE_INSERT, 1, ev, 4) == 0);
	CHECK(wait_for("jack headphones=1\nspeaker_switch on=0 why=jack rc=0 ms=") && g_ctls[CTL_SPK].value[0] == 0);
	CHECK(count("speaker_switch ") == 1);
}

/* Failures are logged without the word: a missing control in the set-up, a speaker that is not there. */
static void testlog_off_missing(void)
{
	testlog_off();
	g_ctl_missing = CTL_LINE_SW;
	CHECK(pp_audio_setup() == 0);
	CHECK(g_ctl_infos == 4 && !has("audio_control"));
	CHECK(has("audio_setup line_out_switch_rc=-2 dac_volume_rc=0 dac_switch_rc=0\n"));
	CHECK(!has("speaker_switch"));
}

static void testlog_off_no_speaker(void)
{
	testlog_off();
	g_ctl_missing = CTL_SPK;
	CHECK(pp_audio_setup() == 0);
	CHECK(!has("audio_setup") && has("speaker_switch on=1 why=start rc=-2 ms="));
}

static void testlog_off_no_mixer(void)
{
	testlog_off();
	g_ctl_open_fails = 1;
	CHECK(pp_audio_setup() == 0);
	CHECK(has("audio_controls error=No such file or directory\n"));
	CHECK(has("audio_setup line_out_switch_rc=-19 dac_volume_rc=-19 dac_switch_rc=-19\nspeaker_switch on=1 why=start rc=-19 ms="));
}

static void check_sound_children(void)
{
	CHECK(child(testlog_not_by_hwtest));
	CHECK(child(testlog_off_sound));
	CHECK(child(testlog_off_missing));
	CHECK(child(testlog_off_no_speaker));
	CHECK(child(testlog_off_no_mixer));
	CHECK(child(speaker_sequence));
	CHECK(child(speaker_slow_power_up));
	CHECK(child(speaker_change_during_write));
	CHECK(child(speaker_changed_asleep));
	CHECK(child(speaker_missing));
	CHECK(child(speaker_not_a_switch));
	CHECK(child(sound_missing));
	CHECK(child(sound_missing_dac_switch));
	CHECK(child(sound_wake_quiet));
	CHECK(child(sound_unexpected));
	CHECK(child(sound_none));
	CHECK(child(sound_hwtest));
	CHECK(child(sound_stall));
	CHECK(child(sound_sw_refused));
	CHECK(child(sound_no_pcm));
}

/* ---- the display: fb0 for the first frame, KMS by driver name for games ---- */

static void set_cards(const char *c0, const char *c1)
{
	g_drm_names[0] = c0;
	g_drm_names[1] = c1;
	g_drm_count = (c0 != NULL) + (c1 != NULL);
}

static void check_display(void)
{
	char why[300] = "";
	set_cards("sun4i-drm", "panfrost");
	struct pp_display *d = pp_display_open(0, NULL, why, sizeof why);
	CHECK(d != NULL);
	if (d) {
		const struct pp_scanout *s = pp_display_scanout(d);
		CHECK(!strcmp(pp_display_name(d), "fb0") && s->stride == 2880 && s->fmt == PP_FMT_XRGB8888 && !s->rot180);
		CHECK(g_fb_pans == 0 && g_fb_blanks == 0); /* one page: no pan, no unblank */
		CHECK(pp_screen.w == 720 && pp_screen.h == 480); /* the size, from fb0 */
		static pp_px frame[720 * 480];
		for (int i = 0; i < 720 * 480; i++) frame[i] = 0x00123456;
		pp_blit(s, frame, 0, pp_screen.h);
		uint32_t px = 0;
		CHECK(pread(g_fb_fd, &px, 4, 2880 * 100 + 4 * 7) == 4 && px == 0xFF123456u); /* the alpha byte */
		pp_display_close(d);
	}
	CHECK(g_drm_opens == 0); /* the first frame: nothing of DRM */
	CHECK(g_prop_reads == 0); /* a landscape panel: its orientation never read */
}

static int display_card_fds(void)
{
	int n = 0;
	for (int fd = 3; fd < 256; fd++)
		if (fcntl(fd, F_GETFD) >= 0 && drm_card_of(fd) == 0) n++;
	return n;
}

static void portrait_rig(int orient)
{
	g_portrait = 1;
	g_orient = orient;
	set_cards("sun4i-drm", "panfrost");
	pp_panel.w = 480;
	pp_panel.h = 640;
}

/* In a child, as the turn is decided once a process. */
static void check_display_turned(void)
{
	char why[300] = "";
	static pp_px frame[640 * 480];
	portrait_rig(2);
	struct pp_display *d = pp_display_open(0, NULL, why, sizeof why);
	CHECK(d && !strcmp(pp_display_name(d), "fb0"));
	if (!d) return;
	const struct pp_scanout *s = pp_display_scanout(d);
	CHECK(s->turn == 270 && !s->rot180 && s->stride == 1920 && s->fmt == PP_FMT_XRGB8888);
	CHECK(pp_screen.w == 640 && pp_screen.h == 480 && pp_panel.w == 640 && pp_panel.h == 480);
	CHECK(g_prop_reads > 0 && g_drm_master == 0 && g_drm_opens > 0);
	CHECK(display_card_fds() == 1); /* kept for the hand-over */
	for (int y = 0; y < 480; y++)
		for (int x = 0; x < 640; x++) frame[y * 640 + x] = (uint32_t)(x << 12 | y);
	pp_blit(s, frame, 0, pp_screen.h);
	static const int at[][2] = { { 0, 0 }, { 479, 0 }, { 0, 639 }, { 479, 639 }, { 123, 456 } };
	for (int i = 0; i < 5; i++) {
		uint32_t px = 0;
		int xm = at[i][0], ym = at[i][1];
		CHECK(pread(g_fb_fd, &px, 4, 1920 * ym + 4 * xm) == 4 && px == (0xFF000000u | (uint32_t)((639 - ym) << 12 | xm)));
	}
	pp_display_close(d); /* no hand-over: the kept card closes with fb0 */
	CHECK(display_card_fds() == 0);
	int reads = g_prop_reads, opens = g_drm_opens;
	d = pp_display_open(0, NULL, why, sizeof why); /* fb0 after a game */
	CHECK(d && pp_display_scanout(d)->turn == 270 && g_prop_reads == reads && g_drm_opens == opens);
	if (d) pp_display_close(d);
	g_crtc_fb = FBDEV_FB;
	struct pp_display *k = pp_display_open_kms(0, why, sizeof why);
	CHECK(k && pp_display_scanout(k)->turn == 270 && pp_display_scanout(k)->stride == 1920 && g_prop_reads == reads);
	if (k) {
		pp_blit(pp_display_scanout(k), frame, 0, pp_screen.h);
		CHECK(pp_display_take_back(k, why, sizeof why) == 0 && strstr(why, "mode=480x640@60.000 ok=1"));
		pp_display_close(k);
	}
	CHECK(g_drm_bad == 0);
}

static void check_display_turned_handover(void)
{
	char why[300] = "";
	portrait_rig(3);
	struct pp_display *d = pp_display_open(0, NULL, why, sizeof why);
	CHECK(d && !strcmp(pp_display_name(d), "fb0") && pp_display_scanout(d)->turn == 90);
	int opens = g_drm_opens, reads = g_prop_reads;
	g_crtc_fb = FBDEV_FB;
	struct pp_display *k = pp_display_open_kms(0, why, sizeof why);
	CHECK(k && pp_display_scanout(k)->turn == 90 && g_drm_opens == opens && g_prop_reads == reads);
	CHECK(k && !strcmp(pp_display_kms_seen(k), "card0=sun4i-drm card1=panfrost"));
	if (k) CHECK(pp_display_take_back(k, why, sizeof why) == 0 && strstr(why, "master=ok") && strstr(why, "ok=1"));
	pp_display_close(d);
	CHECK(display_card_fds() == 1); /* the KMS display's */
	pp_display_close(k);
	CHECK(display_card_fds() == 0 && g_drm_bad == 0);
}

static void turn_word(const char *word)
{
	snprintf(g_cmdline, sizeof g_cmdline, "root=/dev/mmcblk0p2 ro frontend=paperplane pp_screen=480x640 pp_rotate=%s\n", word);
}

static void *open_kms_thread(void *why) { return pp_display_open_kms(0, why, 300); }

/* The first frame, turned, while the panel's first mode set runs; the hand-over waits for it. */
static void check_display_turned_by_word(void)
{
	char why[300] = "", kms_why[300] = "";
	static pp_px frame[640 * 480];
	portrait_rig(2);
	turn_word("270");
	g_mode_set_runs = 1;
	alarm(60); /* hang guard: a card opened for the first frame waits for ever */
	struct pp_display *d = pp_display_open(0, NULL, why, sizeof why);
	CHECK(d && !strcmp(pp_display_name(d), "fb0") && pp_display_scanout(d)->turn == 270);
	if (!d) return;
	CHECK(pp_screen.w == 640 && pp_screen.h == 480 && pp_panel.w == 640 && pp_panel.h == 480);
	CHECK(!strcmp(pp_display_turn_from(), "pp_rotate"));
	for (int y = 0; y < 480; y++)
		for (int x = 0; x < 640; x++) frame[y * 640 + x] = (uint32_t)(x << 12 | y);
	pp_blit(pp_display_scanout(d), frame, 0, pp_screen.h);
	uint32_t px = 0;
	CHECK(pread(g_fb_fd, &px, 4, 1920 * 456 + 4 * 123) == 4 && px == (0xFF000000u | (uint32_t)((639 - 456) << 12 | 123)));
	CHECK(g_drm_opens == 0 && g_prop_reads == 0 && display_card_fds() == 0);

	pthread_t t;
	CHECK(pthread_create(&t, NULL, open_kms_thread, kms_why) == 0);
	pthread_mutex_lock(&g_mode_set_lock);
	while (!g_mode_set_waiters) pthread_cond_wait(&g_mode_set_cond, &g_mode_set_lock);
	g_mode_set_runs = 0;
	pthread_cond_broadcast(&g_mode_set_cond);
	pthread_mutex_unlock(&g_mode_set_lock);
	void *opened = NULL;
	pthread_join(t, &opened);
	struct pp_display *k = opened;
	g_crtc_fb = FBDEV_FB;
	CHECK(k && pp_display_scanout(k)->turn == 270 && pp_display_scanout(k)->stride == 1920);
	CHECK(has("panel_turn check=ok pp_rotate=270 connector=\"Left Side Up\" angle=270\n"));
	if (k) CHECK(pp_display_take_back(k, why, sizeof why) == 0 && strstr(why, "master=ok") && strstr(why, "ok=1"));
	pp_display_close(d);
	CHECK(display_card_fds() == 1); /* the KMS display's: fb0's close is not the card's last */
	pp_display_close(k);
	CHECK(display_card_fds() == 0 && g_drm_bad == 0);
}

/* The connector has the other quarter turn: it wins from the hand-over on, and fb0 follows after that. */
static void check_display_word_differs(void)
{
	char why[300] = "";
	portrait_rig(3);
	turn_word("270");
	struct pp_display *d = pp_display_open(0, NULL, why, sizeof why);
	CHECK(d && pp_display_scanout(d)->turn == 270);
	struct pp_display *k = pp_display_open_kms(0, why, sizeof why);
	CHECK(k && pp_display_scanout(k)->turn == 90 && pp_screen.w == 640 && pp_screen.h == 480);
	CHECK(has("panel_turn check=differs pp_rotate=270 connector=\"Right Side Up\" angle=90\n"));
	if (d) pp_display_close(d);
	if (k) pp_display_close(k);
	d = pp_display_open(0, NULL, why, sizeof why);
	CHECK(d && pp_display_scanout(d)->turn == 90 && count("panel_turn check=") == 1);
	if (d) pp_display_close(d);
	CHECK(g_drm_bad == 0);
}

/* The connector has no quarter turn or can't be read: the word stays, as the screen has its size. */
static void check_display_word_alone(void)
{
	char why[300] = "";
	portrait_rig(0);
	turn_word("90");
	struct pp_display *d = pp_display_open(0, NULL, why, sizeof why);
	struct pp_display *k = pp_display_open_kms(0, why, sizeof why);
	CHECK(d && k && pp_display_scanout(d)->turn == 90 && pp_display_scanout(k)->turn == 90 && pp_screen.w == 640);
	CHECK(has("panel_turn check=differs pp_rotate=90 connector=\"Normal\" angle=90\n"));
	if (d) pp_display_close(d);
	if (k) pp_display_close(k);
}

static void check_display_word_unread(void)
{
	char why[300] = "";
	portrait_rig(2);
	turn_word("270");
	g_prop_fail = 1;
	struct pp_display *d = pp_display_open(0, NULL, why, sizeof why);
	struct pp_display *k = pp_display_open_kms(0, why, sizeof why);
	CHECK(d && k && !strcmp(pp_display_name(d), "fb0") && pp_display_scanout(k)->turn == 270);
	CHECK(has("panel_turn check=differs pp_rotate=270 connector=\"") && has("\" angle=270\n"));
	if (d) pp_display_close(d);
	if (k) pp_display_close(k);
}

/* A word that is no quarter turn is no word: the connector is read before the first frame. */
static const char *g_other_word;
static void check_display_other_word(void)
{
	char why[300] = "";
	portrait_rig(2);
	turn_word(g_other_word);
	struct pp_display *d = pp_display_open(0, NULL, why, sizeof why);
	CHECK(d && pp_display_scanout(d)->turn == 270 && g_prop_reads > 0 && !strcmp(pp_display_turn_from(), "connector"));
	if (d) pp_display_close(d);
	CHECK(display_card_fds() == 0 && !has("panel_turn check="));
}

/* KMS from the start (a menu restarted after the hand-over) has the card open, so the connector decides. */
static void check_display_word_kms_first(void)
{
	char why[300] = "";
	portrait_rig(2);
	turn_word("90");
	struct pp_display *d = pp_display_open(0, "kms", why, sizeof why);
	CHECK(d && !strcmp(pp_display_name(d), "kms") && pp_display_scanout(d)->turn == 270);
	CHECK(!strcmp(pp_display_turn_from(), "connector"));
	if (d) pp_display_close(d);
}

static void check_display_word_landscape(void)
{
	char why[300] = "";
	set_cards("sun4i-drm", "panfrost");
	turn_word("270");
	struct pp_display *d = pp_display_open(0, NULL, why, sizeof why);
	CHECK(d && pp_display_scanout(d)->turn == 0 && pp_screen.w == 720 && pp_screen.h == 480);
	CHECK(g_drm_opens == 0 && g_prop_reads == 0);
	if (d) pp_display_close(d);
}

static void check_display_turn_unread(void)
{
	char why[300] = "";
	portrait_rig(2);
	set_cards("panfrost", NULL);
	struct pp_display *d = pp_display_open(0, NULL, why, sizeof why);
	CHECK(d == NULL && strstr(why, "panel orientation: no sun4i-drm card") && g_prop_reads == 0);
	CHECK(display_card_fds() == 0);
	set_cards("sun4i-drm", "panfrost");
	d = pp_display_open(0, NULL, why, sizeof why);
	CHECK(d && !strcmp(pp_display_name(d), "fb0") && pp_display_scanout(d)->turn == 270 && pp_screen.w == 640);
	if (d) pp_display_close(d);
	CHECK(g_drm_bad == 0);
}

static void check_display_turn_unread_kms(void)
{
	char why[300] = "";
	portrait_rig(2);
	g_prop_fail = 1;
	struct pp_display *d = pp_display_open(0, NULL, why, sizeof why);
	CHECK(d && !strcmp(pp_display_name(d), "kms") && pp_display_scanout(d)->turn == 0);
	CHECK(pp_screen.w == 480 && pp_screen.h == 640 && has("panel_turn unread=\"") && has("\" path=kms\n"));
	if (d) pp_display_close(d);
	CHECK(display_card_fds() == 0 && g_drm_bad == 0);
}

static void check_display_portrait_unturned(void)
{
	char why[300] = "";
	portrait_rig(0);
	struct pp_display *d = pp_display_open(0, NULL, why, sizeof why);
	CHECK(d && pp_display_scanout(d)->turn == 0 && pp_screen.w == 480 && pp_screen.h == 640 && g_prop_reads > 0);
	if (d) pp_display_close(d);
	CHECK(g_drm_bad == 0);
}

/* The panel's size is the image's word (pp.h pp_panel, pp_screen=WxH): fb0 of another size is refused; with no size
 * (0 x 0) neither fb0 nor KMS is taken. In a child: the screen's size is set once a process. */
static void check_display_size_word(void)
{
	char why[300] = "";
	set_cards("sun4i-drm", "panfrost");
	pp_panel.w = 640;
	pp_panel.h = 480; /* the RG40XXH's word on the RG SP's 720x480 fb0 */
	CHECK(pp_display_open(0, NULL, why, sizeof why) == NULL && strstr(why, "fb0 is 720x480, not 640x480"));
	pp_panel.w = pp_panel.h = 0; /* no size */
	CHECK(pp_display_open(0, NULL, why, sizeof why) == NULL && strstr(why, "no panel size"));
	pp_panel.w = 720;
	pp_panel.h = 480;
	struct pp_display *d = pp_display_open(0, NULL, why, sizeof why);
	CHECK(d != NULL && pp_screen.w == 720 && pp_screen.h == 480);
	if (d) pp_display_close(d);
}

/* The hand-over (main.c hand_over_to_kms, run_game, take_display_back) on the display found by its
 * driver's name, whichever card number it has. */
static void check_kms(void)
{
	char why[300] = "";
	static pp_px frame[720 * 480];
	g_fb_missing = 0;
	/* Before the GPU's module: the display alone. */
	set_cards("sun4i-drm", NULL);
	struct pp_display *k = pp_display_open_kms(0, why, sizeof why);
	CHECK(k && pp_display_is_kms(k) && !strcmp(pp_display_kms_seen(k), "card0=sun4i-drm"));
	if (k) pp_display_close(k);
	/* PaperPlane's kernel after the module: the display card0, Panfrost card1, opened to be asked and closed. */
	set_cards("sun4i-drm", "panfrost");
	int opens = g_drm_opens;
	k = pp_display_open_kms(0, why, sizeof why);
	CHECK(k && !strcmp(pp_display_kms_seen(k), "card0=sun4i-drm card1=panfrost") && g_drm_opens == opens + 2);
	CHECK(fcntl(g_drm_last_fd, F_GETFD) < 0 && errno == EBADF); /* Panfrost's card not kept */
	CHECK(g_drm_setcrtc == 0 && g_crtc_fb == FBDEV_FB);       /* not on screen until drawn */
	if (k) {
		const struct pp_scanout *s = pp_display_scanout(k);
		CHECK(!strcmp(pp_display_name(k), "kms") && s->stride == 2880 && s->fmt == PP_FMT_XRGB8888 && !s->rot180);
		pp_blit(s, frame, 0, pp_screen.h);
		/* main.c hand_over_to_kms: on screen, master. */
		CHECK(pp_display_take_back(k, why, sizeof why) == 0 && g_crtc_fb == OUR_FB && g_drm_master == 1);
		CHECK(strstr(why, "master=ok found_fb=10 ") && strstr(why, "crtc_fb=77 ours=77 mode=720x480@60.000 ok=1"));
		CHECK(pp_display_refresh_mhz(k) == 60000); /* 26 MHz / (813 x 533): 60.0006 Hz */
		/* run_game: master dropped, the fd kept (no lastclose while the menu runs). */
		CHECK(pp_display_release_for_game(k) == 0 && g_drm_master == 0);
		/* RetroArch: master, its own buffer, then at its exit the CRTC it found: the menu's. */
		g_drm_master = -1;
		g_crtc_fb = GAME_FB;
		g_crtc_fb = OUR_FB;
		g_drm_master = 0;
		CHECK(pp_display_take_back(k, why, sizeof why) == 0 && g_drm_master == 1 && strstr(why, "found_fb=77 found_mode_valid=1(ours)"));
		/* A game that left its own buffer up: the menu's is set again. */
		CHECK(pp_display_release_for_game(k) == 0);
		g_crtc_fb = GAME_FB;
		CHECK(pp_display_take_back(k, why, sizeof why) == 0 && g_crtc_fb == OUR_FB && strstr(why, "found_fb=123 "));
		/* Still another master (a game that has not exited): reported, not the menu's. */
		CHECK(pp_display_release_for_game(k) == 0);
		g_drm_master = -1;
		g_crtc_fb = GAME_FB;
		CHECK(pp_display_take_back(k, why, sizeof why) < 0 && strstr(why, "ok=0") && g_crtc_fb == GAME_FB);
		g_drm_master = 0;
		int rm = g_drm_rmfb, dd = g_drm_destroy;
		pp_display_close(k);
		CHECK(g_drm_rmfb == rm + 1 && g_drm_destroy == dd + 1);
	}
	/* ROCKNIX's order: Panfrost card0, the display card1. */
	set_cards("panfrost", "sun4i-drm");
	g_crtc_fb = FBDEV_FB;
	k = pp_display_open_kms(0, why, sizeof why);
	CHECK(k && !strcmp(pp_display_kms_seen(k), "card0=panfrost card1=sun4i-drm"));
	if (k) {
		CHECK(pp_display_take_back(k, why, sizeof why) == 0 && g_crtc_fb == OUR_FB);
		pp_display_close(k);
	}
	/* No display card: refused, with what was seen. */
	set_cards("panfrost", NULL);
	CHECK(pp_display_open_kms(0, why, sizeof why) == NULL && !strcmp(why, "no sun4i-drm card (card0=panfrost)"));
	set_cards(NULL, NULL);
	CHECK(pp_display_open_kms(0, why, sizeof why) == NULL && !strcmp(why, "no sun4i-drm card (none)"));
	/* pp_display=kms, or a restart after the hand-over: KMS at the start, by name, on screen at once. */
	set_cards("sun4i-drm", "panfrost");
	g_crtc_fb = FBDEV_FB;
	struct pp_display *d = pp_display_open(0, "kms", why, sizeof why);
	CHECK(d && !strcmp(pp_display_name(d), "kms") && g_crtc_fb == OUR_FB);
	if (d) pp_display_close(d);
	/* HDMI connected and listed first: the panel all the same (any other pick is a bad SETCRTC). */
	g_hdmi_first = 1;
	k = pp_display_open_kms(0, why, sizeof why);
	CHECK(k != NULL);
	if (k) {
		CHECK(pp_display_take_back(k, why, sizeof why) == 0 && strstr(why, "mode=720x480@60.000 ok=1"));
		pp_display_close(k);
	}
	g_hdmi_first = 0;
	/* No fb0: the KMS fallback finds the display all the same. */
	g_fb_missing = 1;
	d = pp_display_open(0, NULL, why, sizeof why);
	CHECK(d && !strcmp(pp_display_name(d), "kms"));
	if (d) pp_display_close(d);
	set_cards("panfrost", NULL);
	d = pp_display_open(0, NULL, why, sizeof why);
	CHECK(d == NULL && strstr(why, "open /dev/fb0: ") && strstr(why, "no sun4i-drm card (card0=panfrost)"));
	CHECK(g_drm_bad == 0); /* never a mode call on Panfrost's card, nor a bad one on the display's */
	CHECK(g_prop_reads == 0); /* a landscape panel: its orientation never read */
}

/* ---- the GPU's module (kernel_h700_mainline.h), with a stand-in for BusyBox's modprobe ---- */

#define ARGS_FILE PP_MODPROBE ".args"
static void write_modprobe(const char *body)
{
	FILE *f = fopen(PP_MODPROBE, "w");
	if (!f) { CHECK(0); return; }
	fprintf(f, "#!/bin/sh\necho \"$0 $*\" >> %s\n%s", ARGS_FILE, body);
	fclose(f);
	chmod(PP_MODPROBE, 0755);
	unlink(ARGS_FILE);
}
static int runs(void)
{
	char buf[512] = "";
	int fd = __real_open(ARGS_FILE, O_RDONLY);
	if (fd < 0) return 0;
	ssize_t n = read(fd, buf, sizeof buf - 1);
	close(fd);
	buf[n > 0 ? n : 0] = 0;
	int lines = 0;
	for (char *p = buf; (p = strstr(p, PP_MODPROBE " modprobe panfrost\n")); p++) lines++;
	return lines;
}

/* GPU_WAIT: the limit of the waits below that are not about the limit (they end at "ready" or "failed"): a hang guard,
 * as a loaded host made the stand-in's start alone take over the product's 3 s. */
#define GPU_WAIT 60000

static void gpu_ready(void)
{
	int rc = 99;
	uint64_t waited = 0;
	write_modprobe("exit 0\n");
	pp_gpu_module_start();
	CHECK(!strcmp(pp_gpu_module_wait(GPU_WAIT, &rc, &waited), "ready") && rc == 0);
	CHECK(has("gpu_module name=panfrost rc=0 ms=") && !has("out=") && !has("js0"));
	pp_gpu_module_start(); /* once a boot */
	CHECK(!strcmp(pp_gpu_module_wait(GPU_WAIT, &rc, &waited), "ready") && rc == 0); /* done: no second run (below) */
	CHECK(runs() == 1 && count("gpu_module ") == 1);
}

static void gpu_slow(void)
{
	int rc = 99;
	uint64_t waited = 0;
	write_modprobe("sleep 0.5\nexit 0\n");
	pp_gpu_module_start();
	CHECK(!strcmp(pp_gpu_module_wait(GPU_WAIT, &rc, &waited), "ready") && rc == 0 && waited >= 400);
}

static void gpu_wait_starts_it(void)
{
	int rc = 99;
	uint64_t waited = 0;
	write_modprobe("exit 0\n");
	CHECK(!strcmp(pp_gpu_module_wait(GPU_WAIT, &rc, &waited), "ready") && rc == 0 && runs() == 1);
}

static void gpu_failed(void)
{
	int rc = 0;
	uint64_t waited = 0;
	write_modprobe("echo \"modprobe: can't load module panfrost: No such device\" >&2\nexit 1\n");
	CHECK(!strcmp(pp_gpu_module_wait(GPU_WAIT, &rc, &waited), "failed") && rc == 1);
	CHECK(has("gpu_module name=panfrost rc=1 ms=") && has(" out='modprobe: can?t load module panfrost: No such device'\n"));
}

static void gpu_timeout(void)
{
	int rc = 99;
	uint64_t waited = 0;
	write_modprobe("sleep 1.5\nexit 0\n");
	/* At its limit, not at the load's end: "timeout" while the 1.5 s stand-in still runs (no gpu_module line yet). */
	CHECK(!strcmp(pp_gpu_module_wait(300, &rc, &waited), "timeout") && waited >= 290);
	CHECK(!has("gpu_module")); /* still loading: logged when it ends */
	CHECK(!strcmp(pp_gpu_module_wait(GPU_WAIT, &rc, &waited), "ready") && rc == 0 && has("gpu_module name=panfrost rc=0 "));
}

static void gpu_missing(void)
{
	int rc = 0;
	uint64_t waited = 0;
	unlink(PP_MODPROBE);
	CHECK(!strcmp(pp_gpu_module_wait(GPU_WAIT, &rc, &waited), "failed") && rc == -ENOENT);
	CHECK(has("gpu_module name=panfrost rc=-2 ms="));
}

static void gpu_hwtest_js0(void)
{
	int rc = 99;
	uint64_t waited = 0;
	snprintf(g_cmdline, sizeof g_cmdline, "root=/dev/mmcblk0p2 pp_hwtest=1 pp_testlog=1\n");
	pp_hwtest_init(pp_now_ms());
	write_modprobe("exit 0\n");
	CHECK(!strcmp(pp_gpu_module_wait(GPU_WAIT, &rc, &waited), "ready"));
	/* joydev's order of the RG SP's codes: what retroarch.cfg's numbers are made from. */
	CHECK(has("\njs0 name='gpio-keys-gamepad' axes=0 buttons=15 btnmap=304,305,307,308,310,311,312,313,314,315,316,"
	          "544,545,546,547 axmap=\ngpu_module name=panfrost rc=0 "));
	CHECK(count("js0 ") == 1);
}

static void gpu_hwtest_no_js0(void)
{
	int rc = 99;
	uint64_t waited = 0;
	snprintf(g_cmdline, sizeof g_cmdline, "root=/dev/mmcblk0p2 pp_hwtest=1 pp_testlog=1\n");
	pp_hwtest_init(pp_now_ms());
	g_js_missing = 1;
	write_modprobe("exit 0\n");
	CHECK(!strcmp(pp_gpu_module_wait(GPU_WAIT, &rc, &waited), "ready") && has("js0 error=No such file or directory\n"));
}

/* ---- the read-ahead (readahead.h), built here with a short quiet time (200 ms after the menu's
 * own card work), 16 KiB pieces and a 1 ms pause after each (a slow card). No fixed wait after the
 * first frame or a wake; keys never hold it ---- */

static char g_ra_root[64];
static long long g_ra_total; /* the bytes of the files it should read */
enum { RA_FILES_PRESENT = 19, RA_MISSING = 1 };

static void ra_file(const char *rel, long size)
{
	char path[256];
	snprintf(path, sizeof path, "%s/%s", g_ra_root, rel);
	for (char *s = path + strlen(g_ra_root) + 1; (s = strchr(s, '/')); s++) {
		*s = 0;
		mkdir(path, 0755);
		*s = '/';
	}
	int fd = __real_open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	CHECK(fd >= 0 && ftruncate(fd, size) == 0);
	if (fd >= 0) close(fd);
	g_ra_total += size;
}

/* The image's layout, smaller: RetroArch 12 MiB, the libraries (glvnd's libGLdispatch and Mesa's libEGL_mesa too),
 * Mesa with its versioned libgallium, the settings and ALSA's files. libmvec is left out (a skip line);
 * libasound.so.2 is a link to its file, as on the image; the protected settings name the same file as
 * retroarch.cfg (read once). */
static void make_ra_root(void)
{
	snprintf(g_ra_root, sizeof g_ra_root, "/tmp/h700m-ra-XXXXXX");
	CHECK(mkdtemp(g_ra_root) != NULL);
	ra_file("frontend/retroarch", 12 << 20);
	static const char *const libs[] = { "ld-linux-aarch64.so.1", "libasound.so.2.0.0", "libgbm.so.1", "libdrm.so.2",
		                                "libGLESv2.so.2", "libEGL.so.1", "libGLdispatch.so.0", "libEGL_mesa.so.0",
		                                "libstdc++.so.6", "libm.so.6", "libgcc_s.so.1", "libc.so.6", "libz.so.1",
		                                "gbm/dri_gbm.so" };
	char rel[128], path[256];
	for (size_t i = 0; i < sizeof libs / sizeof libs[0]; i++) {
		snprintf(rel, sizeof rel, "usr/lib/aarch64-linux-gnu/%s", libs[i]);
		ra_file(rel, 40000 + 1000 * (long)i);
	}
	snprintf(path, sizeof path, "%s/usr/lib/aarch64-linux-gnu/libasound.so.2", g_ra_root);
	CHECK(symlink("libasound.so.2.0.0", path) == 0);
	ra_file("usr/lib/aarch64-linux-gnu/libgallium-26.2.4.so", 3 << 20);
	ra_file("frontend/retroarch.cfg", 6713);
	ra_file("etc/asound.conf", 979);
	ra_file("usr/share/alsa/alsa.conf", 10117);
}

static void ra_env(void)
{
	char p[256];
	setenv("PP_READAHEAD_ROOT", g_ra_root, 1);
	snprintf(p, sizeof p, "%s/frontend/retroarch", g_ra_root);
	setenv("PP_RETROARCH", p, 1);
	snprintf(p, sizeof p, "%s/frontend/retroarch.cfg", g_ra_root);
	setenv("PP_RETROARCH_CFG", p, 1);
	setenv("PP_RETROARCH_PROTECTED", p, 1);
}

/* The menu as the worker leaves it: the first frame now, the GPU's module started. */
static void ra_boot(const char *modprobe)
{
	ra_env();
	write_modprobe(modprobe);
	pp_hwtest_init(pp_now_ms());
	pp_gpu_module_start();
}

static unsigned long long field(const char *line_start, const char *key)
{
	pthread_mutex_lock(&g_ev_lock);
	const char *l = strstr(g_events, line_start), *nl = l ? strchr(l, '\n') : NULL, *k = l ? strstr(l, key) : NULL;
	unsigned long long v = k && (!nl || k < nl) ? strtoull(k + strlen(key), NULL, 10) : ~0ULL;
	pthread_mutex_unlock(&g_ev_lock);
	return v;
}

static int wait_long(const char *text) { for (int i = 0; i < 3; i++) if (wait_for(text)) return 1; return 0; }

/* Everything read: the start waits for the worker's first idle (the end of its start-up reads),
 * with no quiet time after that one; the lines say what and how much; nothing after the end. */
static void ra_done(void)
{
	snprintf(g_open_prefix, sizeof g_open_prefix, "%s/", g_ra_root);
	ra_boot("exit 0\n");
	pp_readahead_start();
	usleep(600000); /* the worker's start-up still going */
	CHECK(!has("readahead start"));
	uint64_t t_idle = pp_now_ms();
	pp_readahead_card(0);
	CHECK(wait_for("readahead start "));
	CHECK(pp_now_ms() - t_idle < 1000); /* no quiet time after the start-up's reads (1 s: a hang-guard-sized bound) */
	CHECK(wait_long("readahead end "));
	char want[160];
	snprintf(want, sizeof want, "readahead start files=%d bytes=%lld cached=", RA_FILES_PRESENT, g_ra_total);
	CHECK(has(want));
	CHECK(field("readahead start", " missing=") == RA_MISSING && field("readahead start", " after_first_frame_ms=") >= 600);
	CHECK(has(" chunk=16384 nice_rc=0 ioprio_rc=0 sched='"));
	snprintf(want, sizeof want, "readahead skip path='%s/usr/lib/aarch64-linux-gnu/libmvec.so.1' error=No such file or directory\n", g_ra_root);
	CHECK(has(want) && count("readahead skip") == 1);
	snprintf(want, sizeof want, "readahead end files=%d bytes=%lld ms=", RA_FILES_PRESENT, g_ra_total);
	CHECK(has(want) && has(" stopped=done restarts=0 bytes_after_restart=- start_ms="));
	CHECK(field("readahead end", " ms=") >= field("readahead end", " read_ms="));
	CHECK(field("readahead end", " ms=") >= 12 * 64); /* 768 pieces of RetroArch alone, 1 ms after each */
	/* When, after the first frame (menu clock), and no pause. */
	unsigned long long st = field("readahead end", " start_ms="), en = field("readahead end", " end_ms=");
	CHECK(st >= 600 && st < 900 && en >= st && en - st + 1 >= field("readahead end", " ms=") && en - st <= field("readahead end", " ms=") + 1);
	CHECK(has(" pauses=0 paused_ms=0 launch_wait_ms=- launch_wait_bytes=-\n"));
	int lines = count("readahead ");
	usleep(200000);
	CHECK(count("readahead ") == lines && !has("readahead pause"));
	/* The start line's own reads (pp_testlog): the block queue's files, the page cache's count. */
	CHECK(g_sysblock_opens >= 1 && g_prefix_opens > RA_FILES_PRESENT + 1);
}

/* Without pp_testlog: the same reading, held and restarted the same way, with only the end line
 * (and the skip line), and none of the start line's reads: each file opened once, to be read. */
static void ra_testlog_off(void)
{
	snprintf(g_cmdline, sizeof g_cmdline, "root=/dev/mmcblk0p2 rootwait ro frontend=paperplane\n");
	snprintf(g_open_prefix, sizeof g_open_prefix, "%s/", g_ra_root);
	ra_boot("exit 0\n");
	CHECK(pp_testlog == 0);
	pp_readahead_start();
	pp_readahead_card(0);
	usleep(800000); /* reading since about 400 ms: RetroArch alone takes 768 pieces, 1 ms after each */
	CHECK(!has("readahead end"));
	pp_readahead_card(1); /* held by the worker's card work */
	/* The hold counts from when the thread sees it, after the piece it was reading (and, under
	 * load, at nice 19, often some ms later): wait for that, as the other tests wait for the pause
	 * line, so that the 200 ms below are all in paused_ms. */
	__atomic_store_n(&g_ra_watch, 1, __ATOMIC_RELEASE);
	for (int i = 0; i < 3000 && !__atomic_load_n(&g_ra_held_at, __ATOMIC_ACQUIRE); i++) usleep(1000);
	CHECK(__atomic_load_n(&g_ra_held_at, __ATOMIC_ACQUIRE) != 0);
	usleep(100000);
	pp_readahead_sleep(1); /* a sleep while held: a restart */
	usleep(100000);
	pp_readahead_sleep(0);
	pp_readahead_card(0);
	CHECK(wait_long("readahead end "));
	char want[160];
	snprintf(want, sizeof want, "readahead end files=%d bytes=%lld ms=", RA_FILES_PRESENT, g_ra_total);
	CHECK(has(want) && has(" stopped=done restarts=1 bytes_after_restart="));
	CHECK(!has("readahead start") && !has("readahead pause") && !has("readahead resume") && !has("readahead restart"));
	/* The end line alone says when and how long: start, end, the one hold (card work with a sleep in it). */
	CHECK(field("readahead end", " start_ms=") < 1000 && field("readahead end", " end_ms=") > 800);
	CHECK(field("readahead end", " pauses=") == 1 && field("readahead end", " paused_ms=") >= 200);
	CHECK(count("readahead skip") == 1);
	/* Each file once, and the library folder (musl's opendir opens it), listed for libgallium. */
	CHECK(g_sysblock_opens == 0 && g_prefix_opens == RA_FILES_PRESENT + 1);
}

/* No fixed wait after the first frame ("Start at 0"): at once, with the worker idle. */
static void ra_no_boot_wait(void)
{
	ra_boot("exit 0\n");
	pp_readahead_start();
	pp_readahead_card(0);
	CHECK(wait_for("readahead start "));
	CHECK(field("readahead start", " after_first_frame_ms=") < 1000);
}

/* Never before the first frame: with no first frame's time yet it waits, and starts once it is. */
static void ra_not_before_first_frame(void)
{
	ra_env();
	write_modprobe("exit 0\n");
	pp_hwtest_init(0); /* no first frame yet */
	pp_gpu_module_start();
	pp_readahead_start();
	pp_readahead_card(0);
	usleep(400000);
	CHECK(!has("readahead start"));
	pp_hwtest_init(pp_now_ms());
	CHECK(wait_for("readahead start "));
}

/* Nothing before the GPU's module is in (and with it the sound set-up, which came first). */
static void ra_after_gpu(void)
{
	ra_boot("sleep 1\nexit 0\n");
	pp_readahead_start();
	pp_readahead_card(0);
	CHECK(wait_for("readahead start "));
	pthread_mutex_lock(&g_ev_lock);
	const char *g = strstr(g_events, "gpu_module name=panfrost rc=0 "), *s = strstr(g_events, "readahead start ");
	pthread_mutex_unlock(&g_ev_lock);
	CHECK(g && s && g < s);
}

/* The menu's card work (the worker's, Files') and covers (a Shelf's, the home's labels) pause it, and it goes on as soon
 * as that ends: no quiet time after it. Pack pictures and clips have no call at all. The end line
 * counts the pauses and their time, without pp_testlog too. */
static void ra_pauses(void)
{
	ra_boot("exit 0\n");
	pp_readahead_start();
	pp_readahead_card(0);
	CHECK(wait_for("readahead start "));
	usleep(20000);
	pp_readahead_files(1);
	CHECK(wait_for("readahead pause reason=files\n"));
	usleep(300000);
	CHECK(!has("readahead resume reason=files")); /* held as long as Files' job runs */
	uint64_t t0 = pp_now_ms();
	pp_readahead_files(0);
	CHECK(wait_for("readahead resume reason=files paused_ms="));
	CHECK(pp_now_ms() - t0 < 100); /* at once */
	CHECK(field("readahead resume reason=files", "paused_ms=") >= 300);
	pp_readahead_card(1);
	CHECK(wait_for("readahead pause reason=card\n"));
	usleep(400000);
	CHECK(!has("readahead resume reason=card")); /* held as long as the worker reads */
	t0 = pp_now_ms();
	pp_readahead_card(0);
	CHECK(wait_for("readahead resume reason=card paused_ms="));
	CHECK(pp_now_ms() - t0 < 100);
	CHECK(field("readahead resume reason=card", "paused_ms=") >= 400);
	pp_readahead_covers(1); /* a Shelf reading the covers its screen shows */
	CHECK(wait_for("readahead pause reason=covers\n"));
	usleep(200000);
	CHECK(!has("readahead resume reason=covers"));
	t0 = pp_now_ms();
	pp_readahead_covers(0);
	CHECK(wait_for("readahead resume reason=covers paused_ms="));
	CHECK(pp_now_ms() - t0 < 100);
	CHECK(field("readahead resume reason=covers", "paused_ms=") >= 200);
	pp_readahead_labels(1); /* the home row's carts' labels being read */
	CHECK(wait_for("readahead pause reason=labels\n"));
	usleep(200000);
	CHECK(!has("readahead resume reason=labels"));
	t0 = pp_now_ms();
	pp_readahead_labels(0);
	CHECK(wait_for("readahead resume reason=labels paused_ms="));
	CHECK(pp_now_ms() - t0 < 100);
	CHECK(wait_long("readahead end "));
	char want[96];
	snprintf(want, sizeof want, "readahead end files=%d bytes=%lld ms=", RA_FILES_PRESENT, g_ra_total);
	CHECK(has(want) && has(" stopped=done restarts=0 bytes_after_restart=- start_ms="));
	CHECK(count("readahead pause") == 4 && count("readahead resume") == 4);
	CHECK(field("readahead end", " pauses=") == 4);
	unsigned long long paused = field("readahead end", " paused_ms=");
	CHECK(paused >= 1100 && paused < 1300);
	CHECK(!has("reason=keys") && !has("reason=preview"));
}

/* A launch stops it at once, in the middle of a file: the call never waits, the end line comes
 * within a piece, and nothing is read after it. */
static void ra_stop_launch(void)
{
	ra_boot("exit 0\n");
	pp_readahead_start();
	pp_readahead_card(0);
	CHECK(wait_for("readahead start "));
	usleep(100000);
	uint64_t t0 = pp_now_ms();
	pp_readahead_stop("launch");
	CHECK(pp_now_ms() - t0 < 5);
	CHECK(wait_for("readahead end "));
	CHECK(pp_now_ms() - t0 < 60);
	CHECK(has(" stopped=launch restarts=0 bytes_after_restart=- start_ms="));
	unsigned long long bytes = field("readahead end", " bytes=");
	CHECK(bytes > 0 && bytes < (unsigned long long)g_ra_total && field("readahead end", "files=") == 0);
	int lines = count("readahead ");
	pp_readahead_stop("exit"); /* the first reason stays; nothing more */
	pp_readahead_card(1);
	pp_readahead_card(0);
	usleep(300000);
	CHECK(count("readahead ") == lines);
}

/* A launch's start only notes the time; it reads on through the launch's waits (the preview
 * helper's stop) and stops at the hand-over. The end line's last keys:
 * that wait and what was read in it. */
static void ra_reads_through_launch_wait(void)
{
	ra_boot("exit 0\n");
	pp_readahead_start();
	pp_readahead_card(0);
	CHECK(wait_for("readahead start "));
	usleep(100000);
	uint64_t t0 = pp_now_ms();
	pp_readahead_launch_begins();
	CHECK(pp_now_ms() - t0 < 5); /* never waits */
	usleep(300000);
	CHECK(!has("readahead end")); /* still reading in the launch's wait */
	pp_readahead_stop("launch");
	CHECK(wait_for("readahead end "));
	CHECK(pp_now_ms() - t0 < 400);
	CHECK(has(" stopped=launch restarts=0 bytes_after_restart=- start_ms="));
	unsigned long long wait = field("readahead end", " launch_wait_ms="), in_wait = field("readahead end", " launch_wait_bytes="),
	                   bytes = field("readahead end", " bytes=");
	CHECK(wait >= 295 && wait < 360);
	/* 16 KiB pieces, 1 ms after each: about 200 of them in 300 ms; more than one piece, and no more
	 * than everything read. */
	CHECK(in_wait > 16384 * 20 && in_wait <= bytes && bytes < (unsigned long long)g_ra_total);
	pthread_mutex_lock(&g_ev_lock);
	const char *e = strstr(g_events, "readahead end "), *k = e ? strstr(e, " launch_wait_ms=") : NULL, *nl = e ? strchr(e, '\n') : NULL;
	const char *p = e ? strstr(e, " paused_ms=") : NULL;
	pthread_mutex_unlock(&g_ev_lock);
	CHECK(k && nl && k < nl && p && p < k); /* the new keys after the old ones */
	int lines = count("readahead ");
	usleep(200000);
	CHECK(count("readahead ") == lines); /* nothing after the end */
}

/* A launch that gives up before its hand-over (no core): it reads on to the end, and the end line
 * says no launch stopped it. A later launch's start counts afresh. */
static void ra_launch_without_handover(void)
{
	ra_boot("exit 0\n");
	pp_readahead_start();
	pp_readahead_card(0);
	CHECK(wait_for("readahead start "));
	pp_readahead_launch_begins();
	usleep(100000);
	pp_readahead_launch_begins(); /* the next try */
	CHECK(wait_long("readahead end "));
	char want[160];
	snprintf(want, sizeof want, "readahead end files=%d bytes=%lld ms=", RA_FILES_PRESENT, g_ra_total);
	CHECK(has(want) && has(" stopped=done ") && has(" launch_wait_ms=- launch_wait_bytes=-\n"));
}

/* A launch while it still waits for the GPU's module: stopped at the hand-over with nothing read. */
static void ra_launch_before_start(void)
{
	ra_boot("sleep 2\nexit 0\n");
	pp_readahead_start();
	usleep(50000);
	pp_readahead_launch_begins();
	usleep(150000);
	pp_readahead_stop("launch");
	CHECK(wait_for("readahead end files=0 bytes=0 ms=0 read_ms=0 stopped=launch restarts=0 bytes_after_restart=- start_ms="));
	CHECK(field("readahead end", " launch_wait_ms=") >= 145 && field("readahead end", " launch_wait_ms=") < 250);
	CHECK(has(" launch_wait_bytes=0\n") && !has("readahead start"));
}

/* Stopped before it began (an early exit): an end line with nothing read, no start. */
static void ra_stop_early(void)
{
	ra_boot("exit 0\n");
	pp_readahead_start();
	usleep(100000);
	pp_readahead_stop("exit");
	CHECK(wait_for("readahead end files=0 bytes=0 ms=0 read_ms=0 stopped=exit restarts=0 bytes_after_restart=- start_ms="));
	pp_readahead_card(0);
	usleep(700000);
	CHECK(!has("readahead start") && count("readahead ") == 1);
}

/* A sleep in the middle holds it (nothing read while held), and after the wake, at once (no fixed
 * wait), it carries on from where it was: a restart line with the bytes before it,
 * and the end with the bytes after the last restart. Two sleeps in one hold (a lid re-sleep, a
 * quick second tap, here inside a pause for the worker's card work) are one restart. */
static void ra_sleep_mid(void)
{
	ra_boot("exit 0\n");
	pp_readahead_start();
	pp_readahead_card(0);
	CHECK(wait_for("readahead start "));
	usleep(100000);
	uint64_t t0 = pp_now_ms();
	pp_readahead_sleep(1);
	CHECK(pp_now_ms() - t0 < 5); /* never waits */
	CHECK(wait_for("readahead pause reason=sleep\n"));
	usleep(50000);
	int lines = count("readahead ");
	usleep(500000);
	CHECK(count("readahead ") == lines && !has("readahead end")); /* held, however long */
	pp_readahead_sleep(0);
	uint64_t woke = pp_now_ms();
	CHECK(wait_for("readahead restart after=sleep sleeps=1 bytes_before="));
	CHECK(pp_now_ms() - woke < 1000); /* at once: no fixed wait (1 s: room for a loaded host) */
	unsigned long long before = field("readahead restart", " bytes_before=");
	CHECK(before > 0 && before < (unsigned long long)g_ra_total);
	CHECK(!has("readahead resume"));
	usleep(100000);
	pp_readahead_card(1);
	CHECK(wait_for("readahead pause reason=card\n"));
	pp_readahead_sleep(1);
	pp_readahead_sleep(0);
	pp_readahead_sleep(1);
	pp_readahead_sleep(0);
	pp_readahead_card(0);
	CHECK(wait_for("readahead restart after=sleep sleeps=2 bytes_before="));
	CHECK(wait_long("readahead end "));
	char want[160];
	snprintf(want, sizeof want, "readahead end files=%d bytes=%lld ms=", RA_FILES_PRESENT, g_ra_total);
	CHECK(has(want) && has(" stopped=done restarts=2 bytes_after_restart="));
	CHECK(field("readahead end", " bytes_after_restart=") < (unsigned long long)g_ra_total - before);
	CHECK(count("readahead start") == 1 && count("readahead restart") == 2);
}

/* A sleep before it began: the start comes after the wake, at once, no restart. */
static void ra_sleep_before_start(void)
{
	ra_boot("exit 0\n");
	pp_readahead_start();
	pp_readahead_sleep(1);
	pp_readahead_card(0);
	usleep(800000);
	CHECK(!has("readahead start") && !has("readahead pause"));
	pp_readahead_sleep(0);
	uint64_t woke = pp_now_ms();
	CHECK(wait_for("readahead start "));
	CHECK(pp_now_ms() - woke < 1000); /* as ra_sleep_mid */
	CHECK(wait_long("readahead end "));
	CHECK(has(" stopped=done restarts=0 bytes_after_restart=- start_ms=") && !has("readahead restart"));
}

/* A launch after a sleep still stops it for good. */
static void ra_sleep_then_launch(void)
{
	ra_boot("exit 0\n");
	pp_readahead_start();
	pp_readahead_card(0);
	CHECK(wait_for("readahead start "));
	usleep(100000);
	pp_readahead_sleep(1);
	CHECK(wait_for("readahead pause reason=sleep\n"));
	pp_readahead_sleep(0);
	usleep(100000);
	pp_readahead_stop("launch");
	CHECK(wait_for("readahead end "));
	CHECK(has(" stopped=launch restarts=1 bytes_after_restart=") && count("readahead restart") == 1); /* on at once after the wake */
	int lines = count("readahead ");
	usleep(300000);
	CHECK(count("readahead ") == lines); /* nothing after the end */
}

/* While the GPU's module still loads: the stop is seen within its wait. */
static void ra_stop_during_gpu(void)
{
	ra_boot("sleep 2\nexit 0\n");
	pp_readahead_start();
	usleep(100000);
	pp_readahead_stop("launch");
	CHECK(wait_for("readahead end files=0 bytes=0 ms=0 read_ms=0 stopped=launch restarts=0 bytes_after_restart=- start_ms=") &&
	      !has("readahead start"));
}

/* pp_readahead=0, a removed off switch: no word turns it off. */
static void ra_old_off_word_ignored(void)
{
	snprintf(g_cmdline, sizeof g_cmdline, "root=/dev/mmcblk0p2 pp_readahead=0 pp_testlog=1\n");
	ra_boot("exit 0\n");
	pp_readahead_start();
	pp_readahead_card(0);
	CHECK(wait_for("readahead start ") && !has("readahead off"));
}

/* Nothing there (another image): every file skipped, an end with nothing read. */
static void ra_nothing_there(void)
{
	ra_boot("exit 0\n");
	setenv("PP_READAHEAD_ROOT", "/tmp/h700m-ra-none", 1);
	setenv("PP_RETROARCH", "/tmp/h700m-ra-none/retroarch", 1);
	setenv("PP_RETROARCH_CFG", "/tmp/h700m-ra-none/retroarch.cfg", 1);
	setenv("PP_RETROARCH_PROTECTED", "/tmp/h700m-ra-none/retroarch-protected.cfg", 1);
	pp_readahead_start();
	pp_readahead_card(0);
	CHECK(wait_for("readahead end "));
	CHECK(has("readahead start files=0 bytes=0 cached=") && field("readahead start", " missing=") == 21);
	CHECK(has("readahead end files=0 bytes=0 ms=") && has(" stopped=done restarts=0 bytes_after_restart=- start_ms=") && count("readahead skip") == 21);
	CHECK(has("readahead skip path='/tmp/h700m-ra-none/usr/lib/aarch64-linux-gnu/libgallium-*.so' error=not found\n"));
}

static void check_readahead_children(void)
{
	make_ra_root();
	CHECK(child(ra_done));
	CHECK(child(ra_no_boot_wait));
	CHECK(child(ra_not_before_first_frame));
	CHECK(child(ra_after_gpu));
	CHECK(child(ra_pauses));
	CHECK(child(ra_stop_launch));
	CHECK(child(ra_reads_through_launch_wait));
	CHECK(child(ra_launch_without_handover));
	CHECK(child(ra_launch_before_start));
	CHECK(child(ra_stop_early));
	CHECK(child(ra_sleep_mid));
	CHECK(child(ra_sleep_before_start));
	CHECK(child(ra_sleep_then_launch));
	CHECK(child(ra_stop_during_gpu));
	CHECK(child(ra_old_off_word_ignored));
	CHECK(child(ra_nothing_there));
	CHECK(child(ra_testlog_off));
}

static void check_gpu_children(void)
{
	CHECK(child(gpu_ready));
	CHECK(child(gpu_slow));
	CHECK(child(gpu_wait_starts_it));
	CHECK(child(gpu_failed));
	CHECK(child(gpu_timeout));
	CHECK(child(gpu_missing));
	CHECK(child(gpu_hwtest_js0));
	CHECK(child(gpu_hwtest_no_js0));
	unlink(PP_MODPROBE);
	unlink(ARGS_FILE);
}

/* HDMI (src/core/hdmi.h): the mode's rule, the uevent's test, the connector's status and its writes, and the
 * output's switch on the stand-in's TV rig. */
static int g_tv_hook = -1;
static void tv_hook(int dark) { g_tv_hook = dark; }
static void check_hdmi(void)
{
	char why[300] = "";
	struct drm_mode_modeinfo all[32];
	int n = tv_modes(all);
	/* A TV's list: 1280x720 at 60.000 Hz, not the 59.94 or 50 Hz one, not the preferred 1920x1200. */
	int k = pp_hdmi_pick(all, n);
	CHECK(k == 7 && pp_hdmi_mode_mhz(&all[k]) == 60000);
	CHECK(pp_hdmi_pick(all, 7) == 6 && pp_hdmi_mode_mhz(&all[6]) == 59940); /* only 50 and 59.94: 59.94 */
	CHECK(pp_hdmi_pick(all + 8, n - 8) == 13 - 8);                        /* no 720p: 640x480 at 60.0 Hz */
	CHECK(pp_hdmi_pick(all, 5) == -1);                                    /* only larger: none */
	CHECK(pp_hdmi_pick(all, 0) == -1);
	struct drm_mode_modeinfo il = all[7];
	il.flags |= 1u << 4;
	CHECK(pp_hdmi_pick(&il, 1) == -1);                                    /* interlaced: never */
	/* The kernel's hot-plug message ("change@...", SUBSYSTEM=drm, HOTPLUG=1, DEVNAME=dri/card0,
	 * CONNECTOR=70). */
	static const char hot[] = "change@/devices/platform/display-engine/drm/card0\0ACTION=change\0DEVPATH=/devices/platform/"
	                          "display-engine/drm/card0\0SUBSYSTEM=drm\0HOTPLUG=1\0CONNECTOR=70\0DEVNAME=dri/card0\0SEQNUM=1";
	CHECK(pp_hdmi_uevent_is_hotplug(hot, sizeof hot, 0) == 1);
	CHECK(pp_hdmi_uevent_is_hotplug(hot, sizeof hot, 1) == 0);
	static const char bat[] = "change@/devices/battery\0ACTION=change\0SUBSYSTEM=power_supply\0POWER_SUPPLY_ONLINE=1";
	CHECK(pp_hdmi_uevent_is_hotplug(bat, sizeof bat, 0) == 0);
	static const char nohp[] = "change@x\0SUBSYSTEM=drm\0DEVNAME=dri/card0";
	CHECK(pp_hdmi_uevent_is_hotplug(nohp, sizeof nohp, 0) == 0);
	/* The status file under PP_SYSFS (card0-HDMI-A-1); the probe's two writes, from its thread. */
	char dir[160], path[200];
	setenv("PP_SYSFS", g_sys, 1);
	/* On the TV the backlight's calls become the hook's (dark, lit) and the level is not written. */
	put("bl_power", "0\n");
	put("brightness", "1249\n");
	pp_hdmi_tv_set(1, tv_hook);
	CHECK(pp_backlight_power(0) == 0 && g_tv_hook == 1 && get("bl_power") == 0);
	CHECK(pp_backlight_power(1) == 0 && g_tv_hook == 0 && get("bl_power") == 0);
	CHECK(pp_brightness_set(10) == 0 && get("brightness") == 1249);
	pp_hdmi_tv_set(0, NULL);
	CHECK(pp_backlight_power(0) == 0 && get("bl_power") == 4 && g_tv_hook == 0);
	CHECK(pp_backlight_power(1) == 0 && get("bl_power") == 0);
	snprintf(dir, sizeof dir, "%s/class/drm/card0-HDMI-A-1", g_sys);
	snprintf(path, sizeof path, "mkdir -p %s", dir);
	CHECK(system(path) == 0);
	snprintf(path, sizeof path, "%s/status", dir);
	FILE *f = fopen(path, "w");
	if (f) { fputs("disconnected\n", f); fclose(f); }
	CHECK(pp_hdmi_find() == 1 && pp_hdmi_status() == 0);
	pp_hdmi_probe_start(1, -1);
	CHECK(pp_hdmi_probe_wait(2000) == 1);
	struct pp_hdmi_probe pr;
	CHECK(pp_hdmi_probe_take(&pr) == 1 && pr.first == 1 && pr.rc_on == 0 && pr.rc_detect == 0);
	CHECK(pr.tries == 1 && pr.edid == -1); /* not connected: one "detect"; no edid file here */
	CHECK(pp_hdmi_probe_take(&pr) == 0); /* once */
	f = fopen(path, "r");
	char text[64] = "";
	if (f) { size_t got = fread(text, 1, sizeof text - 1, f); text[got] = 0; fclose(f); }
	/* The device's file, as a plain file here: "on\n" then "detect\n" each written at its start, no truncation (sysfs
	 * takes each write whole): "detect\n" over what was there. */
	CHECK(!strncmp(text, "detect\n", 7));
	f = fopen(path, "w");
	if (f) { fputs("connected\n", f); fclose(f); }
	CHECK(pp_hdmi_status() == 1);

	/* A TV that never answers: after the wait a plain 1280x720 one in its place; asked itself again at the next plug, not
	 * while it is on. */
	char dbg[200], over[260], edid[200];
	unsigned char b[300];
	snprintf(dbg, sizeof dbg, "%s/debug", g_sys);
	snprintf(over, sizeof over, "mkdir -p %s/dri/0/HDMI-A-1", dbg);
	CHECK(system(over) == 0);
	snprintf(over, sizeof over, "%s/dri/0/HDMI-A-1/edid_override", dbg);
	f = fopen(over, "w"); if (f) fclose(f);
	snprintf(edid, sizeof edid, "%s/edid", dir);
	f = fopen(edid, "w"); if (f) fclose(f);
	setenv("PP_DEBUGFS", dbg, 1);
	/* "detect" is written over the stand-in's status, so that it must read as connected: the file cannot be written. */
	CHECK(unlink(path) == 0 && mkdir(path, 0755) == 0 && rmdir(path) == 0);
	f = fopen(path, "w"); if (f) { fputs("connected\n", f); fclose(f); }
	g_status_kept = path;
	pp_hdmi_probe_start(0, -1);
	CHECK(pp_hdmi_probe_wait(4000) == 1 && pp_hdmi_probe_take(&pr) == 1 && pr.status == 1 && pr.edid == 0 && pr.plain == 1 && pr.tries > 5);
	f = fopen(over, "r"); size_t bn = 0;
	if (f) { bn = fread(b, 1, sizeof b, f); fclose(f); }
	unsigned s0 = 0, s1 = 0;
	for (int i = 0; i < 128; i++) { s0 += b[i]; s1 += b[128 + i]; }
	CHECK(bn == 256 && s0 % 256 == 0 && s1 % 256 == 0 && b[0] == 0 && b[1] == 255 && b[126] == 1 && b[128] == 2);
	f = fopen(edid, "w"); if (f) { fwrite(b, 1, 256, f); fclose(f); }
	pp_hdmi_tv_set(1, tv_hook);
	pp_hdmi_probe_start(0, -1); /* a look while it is on: left as it is */
	CHECK(pp_hdmi_probe_wait(4000) == 1 && pp_hdmi_probe_take(&pr) == 1 && pr.plain == 1 && pr.edid == 256 && pr.tries == 1);
	pp_hdmi_tv_set(0, NULL);
	f = fopen(over, "w"); if (f) fclose(f);
	pp_hdmi_probe_start(0, -1);
	CHECK(pp_hdmi_probe_wait(4000) == 1 && pp_hdmi_probe_take(&pr) == 1 && pr.plain == 0 && pr.tries == 1);
	f = fopen(over, "r"); bn = 0;
	if (f) { bn = fread(b, 1, sizeof b, f); fclose(f); }
	CHECK(bn == 5 && !memcmp(b, "reset", 5));
	g_status_kept = NULL;
	unsetenv("PP_DEBUGFS");

	/* The TV's card in /proc/asound/cards by its id, not by its number. */
	char proc[200], cards[240];
	snprintf(proc, sizeof proc, "%s/proc", g_sys);
	snprintf(cards, sizeof cards, "mkdir -p %s/asound", proc);
	CHECK(system(cards) == 0);
	setenv("PP_PROC", proc, 1);
	snprintf(cards, sizeof cards, "%s/asound/cards", proc);
	f = fopen(cards, "w");
	if (f) { fputs(" 0 [Codec          ]: sun4i-codec - H616 Audio Codec\n                      H616 Audio Codec\n", f); fclose(f); }
	CHECK(pp_hdmi_sound_lookup() == -1);
	f = fopen(cards, "a");
	if (f) { fputs(" 1 [HDMI           ]: HDMI - HDMI\n                      HDMI\n", f); fclose(f); }
	CHECK(pp_hdmi_sound_lookup() == 1);
	f = fopen(cards, "w");
	if (f) { fputs(" 0 [HDMIX          ]: x - x\n 2 [HDMI           ]: HDMI - HDMI\n", f); fclose(f); }
	CHECK(pp_hdmi_sound_lookup() == 2);
	unsetenv("PP_PROC");

	/* The switch, on the rig: the panel lit by the hand-over, then the TV, then the panel again. */
	set_cards("sun4i-drm", "panfrost");
	g_tv_rig = 1;
	g_tv_connected = 1;
	memset(g_crtc_state, 0, sizeof g_crtc_state);
	g_crtc_order[0] = 0;
	int setcrtc = g_drm_setcrtc, rm = g_drm_rmfb, dd = g_drm_destroy;
	struct pp_display *d = pp_display_open_kms(0, why, sizeof why);
	CHECK(d != NULL);
	if (d) {
		CHECK(pp_display_take_back(d, why, sizeof why) == 0 && g_crtc_state[0].lit && !pp_display_on_tv(d));
		struct drm_mode_modeinfo got[64];
		int gn = 0;
		CHECK(pp_display_tv_modes(d, got, 64, &gn) == 1 && gn == 17 && g_hdmi_probes == 0);
		CHECK(pp_display_tv_modes(d, got, 8, &gn) == 1 && gn == 0); /* a list larger than the buffer: none */
		CHECK(pp_display_tv_modes(d, got, 64, &gn) == 1);
		k = pp_hdmi_pick(got, gn);
		CHECK(k >= 0 && pp_display_tv_prepare(d, &got[k], why, sizeof why) == 0 && pp_display_on_tv(d));
		CHECK(!strcmp(pp_display_name(d), "tv") && g_crtc_state[0].lit && !g_crtc_state[1].lit); /* drawn first, then shown */
		const struct pp_scanout *s = pp_display_scanout(d);
		CHECK(s->stride == 1280 * 4 && !s->rot180 && g_tv_dumb_w == 1280);
		CHECK(pp_display_tv_show(d, why, sizeof why) == 0 && strstr(why, "panel_off=ok") && strstr(why, "tv_on=ok"));
		CHECK(!g_crtc_state[0].lit && g_crtc_state[1].lit && g_crtc_state[1].fb == TV_FB && g_crtc_state[1].mode.htotal == 1650);
		CHECK(pp_display_refresh_mhz(d) == 60000);
		/* The test boots' scale probe: plane 91 only (90 is the panel's, 92 in use); unscaled taken and off again,
		 * scaled refused; the TV's picture as it was. */
		char probe[200];
		pp_display_tv_scale_probe(d, probe, sizeof probe);
		CHECK(!strcmp(probe, "planes=3 p91=0/-34") && g_planes_set == 3);
		CHECK(g_crtc_state[1].lit && g_crtc_state[1].fb == TV_FB);
		/* A game on the TV: master dropped and taken back, the TV's CRTC set again (its buffer). */
		CHECK(pp_display_release_for_game(d) == 0 && g_drm_master == 0);
		CHECK(pp_display_take_back(d, why, sizeof why) == 0 && g_crtc_state[1].lit && g_crtc_state[1].fb == TV_FB);
		/* Dark (the screen-off timer, a sleep): draws go off screen; lit again: on screen. */
		pp_display_dark(d, 1);
		CHECK(pp_display_scanout(d)->base != NULL);
		pp_display_dark(d, 0);
		/* Back: the panel's buffer drawn into, then the TV off and the panel lit (a full enable). */
		pp_display_panel_prepare(d);
		CHECK(!pp_display_on_tv(d) && !strcmp(pp_display_name(d), "kms") && g_crtc_state[1].lit);
		CHECK(pp_display_scanout(d)->stride == 2880);
		CHECK(pp_display_panel_show(d, why, sizeof why) == 0 && strstr(why, "tv_off=ok") && strstr(why, "panel_on=ok"));
		CHECK(g_crtc_state[0].lit && !g_crtc_state[1].lit && g_crtc_state[0].fb == OUR_FB);
		CHECK(g_drm_rmfb == rm + 1 && g_drm_destroy == dd + 1); /* the TV's buffer freed */
		CHECK(!strcmp(g_crtc_order, "P1P0T1T1T0P1")); /* the hand-over, panel off then TV on, the game's take-back, TV off then panel on */
		/* No cable: no list, no TV. */
		g_tv_connected = 0;
		CHECK(pp_display_tv_modes(d, got, 64, &gn) == 0 && gn == 0);
		pp_display_close(d);
	}
	CHECK(g_drm_setcrtc > setcrtc && g_tv_bad == 0 && g_hdmi_probes == 0);
	g_tv_rig = 0;
	g_tv_connected = 0;
}

/* The RK3326's side of the hooks (chip.h): never called here, with the H700 as the chip (main). */
int pp_rk3326_audio_setup(void) { return -1; }
int pp_rk3326_volume_set(int level) { (void)level; return -1; }
void pp_rk3326_audio_ensure(const char *why) { (void)why; }
int pp_rk3326_brightness_set(int level) { (void)level; return -1; }
int pp_rk3326_brightness_get(void) { return -1; }
int pp_rk3326_backlight_power(int on) { (void)on; return -1; }
int pp_rk3326_rtc_wakealarm(long long at) { (void)at; return -1; }
void pp_rk3326_performance_on(void) { }
int pp_rk3326_gpu_load(void) { return -1; }
void pp_rk3326_gpu_after(void) { }
void pp_rk3326_gpu_game_log(const char *at) { (void)at; }

int main(void)
{
	/* The chip, as pp_chip_find finds it on the device (chip.h), and its built-in facts (main.c does the same). */
	pp_chip = &pp_chip_h700;
	pp_facts_default(&pp_cap);
	pp_panel.w = pp_chip->panel_w;
	pp_panel.h = pp_chip->panel_h;
	/* The children first: each starts from the menu's state as it is at the start. */
	check_hwtest_parse();
	check_testlog_parse();
	make_nodes();
	check_hwtest_keys();
	CHECK(child(testlog_off_input)); /* before the parent's input is opened, as check_hwtest_keys */
	CHECK(child(speaker_no_jack));   /* before the jack is opened here */
	CHECK(child(speaker_jack_late));
	CHECK(child(jack_and_lid_off_by_facts));
	CHECK(child(check_hotplug)); /* controllers that come and go */
	CHECK(child(check_quick_switch)); /* Recent games in a game: what the joypads are asked */
	CHECK(child(check_dpad_stick_watch));
	CHECK(child(check_held_keeps_queue));
	CHECK(child(check_dropped_queue));
	CHECK(child(check_hotplug_in_game)); /* and one without BTN_EAST removed during a game */
	CHECK(child(check_hotplug_ended_in_game)); /* a node that is no controller removed during a game */
	CHECK(child(check_hotplug_headphones_then_pad)); /* headphones' AVRCP node and a controller together */
	CHECK(child(check_hotplug_pad_then_headphones));
	CHECK(child(check_hotplug_stale_events)); /* the watch's queue read after a game */
	CHECK(child(check_hotplug_decided_once)); /* the watch kept whatever the facts file says later */
	CHECK(child(check_own_pad_by_fact)); /* the device's own gamepad by its name in the facts */
	check_input();
	check_light_sound_cpu();
	check_volume_table();
	check_sound_children();
	check_readahead_children();
	check_gpu_children();
	check_sound();
	CHECK(child(check_display_size_word)); /* the panel's size from the image, or the display's own */
	CHECK(child(check_display_turned));
	CHECK(child(check_display_turned_handover));
	CHECK(child(check_display_turned_by_word));
	CHECK(child(check_display_word_differs));
	CHECK(child(check_display_word_alone));
	CHECK(child(check_display_word_unread));
	static const char *const other[] = { "0", "180", "27", "2700", "" };
	for (size_t i = 0; i < sizeof other / sizeof *other; i++) {
		g_other_word = other[i];
		CHECK(child(check_display_other_word));
	}
	CHECK(child(check_display_word_kms_first));
	CHECK(child(check_display_word_landscape));
	CHECK(child(check_display_turn_unread));
	CHECK(child(check_display_turn_unread_kms));
	CHECK(child(check_display_portrait_unturned));
	check_display();
	check_kms();
	check_hdmi();
	printf("h700-mainline-check: %s (%d checks here; the children's passed or count as one failure each)\n",
	       g_fail ? "FAILED" : "ok", g_checks);
	return g_fail;
}
