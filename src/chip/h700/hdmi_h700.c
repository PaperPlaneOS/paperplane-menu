/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the HDMI output of an H700 handheld (hdmi.h). */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>
#ifndef PP_HOST
#include <sys/socket.h>
#include <linux/netlink.h>
#endif

#include "pp.h"
#include "hdmi.h"
#include "kernel_h700_mainline.h" /* this chip's own facts (chip.h: its sources only) */

static char g_dir[160]; /* <sysfs>/class/drm/card<N>-HDMI-A-1 */
static int g_card = -1;

static uint64_t mono_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

const char *pp_hdmi_dir(void) { return g_card >= 0 ? g_dir : NULL; }

int pp_hdmi_find(void)
{
	char path[200];
	if (g_card >= 0) return 1;
	for (int i = 0; i < 8; i++) {
		snprintf(path, sizeof path, "%s/class/drm/card%d-" PP_HDMI_CONNECTOR "/status", pp_env("PP_SYSFS", "/sys"), i);
		if (access(path, F_OK) == 0) {
			snprintf(g_dir, sizeof g_dir, "%s/class/drm/card%d-" PP_HDMI_CONNECTOR, pp_env("PP_SYSFS", "/sys"), i);
			g_card = i;
			return 1;
		}
	}
	return 0;
}

int pp_hdmi_status(void)
{
	char path[220], buf[32];
	if (g_card < 0) return -1;
	snprintf(path, sizeof path, "%s/status", g_dir);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	ssize_t n = read(fd, buf, sizeof buf - 1);
	close(fd);
	if (n <= 0) return -1;
	buf[n] = 0;
	if (!strncmp(buf, "connected", 9)) return 1;
	if (!strncmp(buf, "disconnected", 12)) return 0;
	return -1;
}

/* One word into the status file (device), or appended to status.writes beside it (host tests). 0, or -errno. */
static int status_write(const char *word)
{
	char path[230];
#ifdef PP_HOST
	snprintf(path, sizeof path, "%s/status.writes", g_dir);
	int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
#else
	snprintf(path, sizeof path, "%s/status", g_dir);
	int fd = open(path, O_WRONLY | O_CLOEXEC);
#endif
	if (fd < 0) return -errno;
	char line[16];
	int n = snprintf(line, sizeof line, "%s\n", word);
	ssize_t got = write(fd, line, (size_t)n);
	int err = errno;
	close(fd);
#ifdef PP_HOST
	if (!strcmp(word, "detect")) pp_hdmi_fake_probe(); /* the kernel's fill_modes: the line into the status */
#endif
	return got == n ? 0 : got < 0 ? -err : -EIO;
}

int pp_hdmi_uevent_is_hotplug(const char *msg, size_t len, int card)
{
	int drm = 0, hotplug = 0, ours = 0;
	char want[24];
	snprintf(want, sizeof want, "DEVNAME=dri/card%d", card);
	for (size_t i = 0; i < len;) {
		const char *s = msg + i;
		size_t n = strnlen(s, len - i);
		if (n == 13 && !strncmp(s, "SUBSYSTEM=drm", 13)) drm = 1;
		else if (n == 9 && !strncmp(s, "HOTPLUG=1", 9)) hotplug = 1;
		else if (n == strlen(want) && !strncmp(s, want, n)) ours = 1;
		i += n + 1;
	}
	return drm && hotplug && ours;
}

#ifndef PP_HOST
int pp_hdmi_uevent_open(void)
{
	int fd = socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, NETLINK_KOBJECT_UEVENT);
	if (fd < 0) return -1;
	struct sockaddr_nl a;
	memset(&a, 0, sizeof a);
	a.nl_family = AF_NETLINK;
	a.nl_groups = 1; /* the kernel's own messages (no udev here) */
	if (bind(fd, (struct sockaddr *)&a, sizeof a) < 0) { close(fd); return -1; }
	return fd;
}

int pp_hdmi_uevent_read(int fd)
{
	char msg[4096];
	int hit = 0;
	for (;;) {
		ssize_t n = recv(fd, msg, sizeof msg - 1, MSG_DONTWAIT);
		if (n < 0) {
			if (errno == ENOBUFS) { hit = 1; continue; } /* messages lost: the status is read again anyway */
			break;
		}
		if (n == 0) break;
		msg[n] = 0;
		if (pp_hdmi_uevent_is_hotplug(msg, (size_t)n, g_card)) hit = 1;
	}
	return hit;
}
#else
#include <sys/stat.h>
static int g_fake[2] = { -1, -1 };
static ino_t g_fake_ino;
int pp_hdmi_uevent_open(void)
{
	struct stat st;
	/* Open again after the menu closed it (main.c hdmi_lost_kms): a new pipe (the old number may be another file). */
	if (g_fake[0] >= 0 && fstat(g_fake[0], &st) == 0 && st.st_ino == g_fake_ino) return g_fake[0];
	if (g_fake[1] >= 0) close(g_fake[1]);
	g_fake[0] = g_fake[1] = -1;
	if (pipe(g_fake) < 0) return -1;
	if (fstat(g_fake[0], &st) == 0) g_fake_ino = st.st_ino;
	for (int i = 0; i < 2; i++) {
		fcntl(g_fake[i], F_SETFD, FD_CLOEXEC);
		fcntl(g_fake[i], F_SETFL, O_NONBLOCK);
	}
	return g_fake[0];
}

int pp_hdmi_uevent_read(int fd)
{
	char buf[64];
	int hit = 0;
	while (read(fd, buf, sizeof buf) > 0) hit = 1;
	return hit;
}

void pp_hdmi_fake_hpd(int connected)
{
	char path[230];
	if (!pp_hdmi_find()) return;
	snprintf(path, sizeof path, "%s/hpd", g_dir);
	FILE *f = fopen(path, "w");
	if (f) {
		fputs(connected ? "1\n" : "0\n", f);
		fclose(f);
	}
}

void pp_hdmi_fake_status(int connected)
{
	char path[220];
	if (!pp_hdmi_find()) return;
	pp_hdmi_fake_hpd(connected); /* the line as the status: a probe changes nothing */
	snprintf(path, sizeof path, "%s/status", g_dir);
	FILE *f = fopen(path, "w");
	if (f) {
		fputs(connected ? "connected\n" : "disconnected\n", f);
		fclose(f);
	}
}

void pp_hdmi_fake_event(int connected)
{
	if (!pp_hdmi_find()) return;
	pp_hdmi_fake_status(connected);
	if (g_fake[1] >= 0 && write(g_fake[1], "u", 1) < 0) { /* the pipe is full: an event waits already */ }
}

void pp_hdmi_fake_probe(void)
{
	char path[230], buf[8] = "";
	if (!pp_hdmi_find()) return;
	snprintf(path, sizeof path, "%s/hpd", g_dir);
	FILE *f = fopen(path, "r");
	if (!f) return; /* no line set by a test: the status file alone, as before */
	int line = fgets(buf, sizeof buf, f) && buf[0] == '1';
	fclose(f);
	if (pp_hdmi_status() == line) return;
	snprintf(path, sizeof path, "%s/status", g_dir);
	f = fopen(path, "w");
	if (f) {
		fputs(line ? "connected\n" : "disconnected\n", f);
		fclose(f);
	}
	if (g_fake[1] >= 0 && write(g_fake[1], "u", 1) < 0) { /* the pipe is full: an event waits already */ }
}

void pp_hdmi_fake_edid(int present)
{
	char path[220], block[128];
	if (!pp_hdmi_find()) return;
	snprintf(path, sizeof path, "%s/edid", g_dir);
	memset(block, 0, sizeof block);
	FILE *f = fopen(path, "w");
	if (!f) return;
	if (present) fwrite(block, 1, sizeof block, f);
	fclose(f);
}
#endif

/* ---- the probe thread ---- */

static atomic_int g_busy, g_done;
static struct pp_hdmi_probe g_res;
static int g_wake_fd = -1;

/* The EDID the last probe read, from the connector's edid file (Linux 7.2 drm_sysfs.c edid_show: the EDID property's
 * blob, nothing probed; empty when the read failed). Its size in bytes, or -1 when the file cannot be read (the host
 * tests' folder without one: taken as present). */
static int edid_bytes(void)
{
	char path[230], buf[512];
	snprintf(path, sizeof path, "%s/edid", g_dir);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	int total = 0;
	for (;;) {
		ssize_t n = read(fd, buf, sizeof buf);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) break;
		total += (int)n;
	}
	close(fd);
	return total;
}

/* A TV that never tells what it can (its EDID never comes: a cable or an adapter without those wires, a TV that does not
 * answer) gets 640x480 and no sound from the kernel. It is taken for this one instead: 1280x720 at 60 Hz and 640x480,
 * two-channel sound, which every HDMI TV has (CTA-861). */
static const unsigned char k_plain_tv[256] = {
	0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00, 0x42, 0x0c, 0x01, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x01, 0x24, 0x01, 0x03, 0x80, 0x00, 0x00, 0x78,
	0x06, 0xee, 0x91, 0xa3, 0x54, 0x4c, 0x99, 0x26, 0x0f, 0x50, 0x54, 0x20,
	0x00, 0x00, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
	0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x1d, 0x00, 0x72, 0x51, 0xd0,
	0x1e, 0x20, 0x6e, 0x28, 0x55, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1e,
	0x00, 0x00, 0x00, 0xfd, 0x00, 0x3b, 0x3d, 0x0f, 0x2e, 0x08, 0x00, 0x0a,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x00, 0x00, 0x00, 0xfc, 0x00, 0x54,
	0x56, 0x20, 0x37, 0x32, 0x30, 0x70, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x26, 0x02, 0x03, 0x15, 0x41,
	0x42, 0x84, 0x01, 0x23, 0x09, 0x07, 0x07, 0x83, 0x01, 0x00, 0x00, 0x65,
	0x03, 0x0c, 0x00, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x9c
};
static int g_plain; /* the kernel has it in the TV's place */
static int g_tv;    /* below */

/* Into the connector's edid_override in debugfs (Linux 7.2 drm_debugfs.c edid_write: an EDID, or "reset"), which is mounted
 * for this alone. 0, or -errno. $PP_DEBUGFS: a folder in its place (tests/h700_mainline_check.c). */
static int edid_override(const void *data, size_t len)
{
#ifdef PP_HOST
	(void)data; (void)len;
	return -ENOSYS;
#else
	char dir[160], path[220];
	const char *given = pp_env("PP_DEBUGFS", "");
	snprintf(dir, sizeof dir, "%s", given[0] ? given : "/run/paperplane/debugfs");
	if (!given[0]) {
		mkdir(dir, 0700);
		if (mount("none", dir, "debugfs", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL) != 0) return -errno;
	}
	snprintf(path, sizeof path, "%s/dri/%d/" PP_HDMI_CONNECTOR "/edid_override", dir, g_card);
	int fd = open(path, O_WRONLY | O_CLOEXEC), rc = 0;
	if (fd < 0) rc = -errno;
	else {
		ssize_t n = write(fd, data, len);
		if (n != (ssize_t)len) rc = n < 0 ? -errno : -EIO;
		close(fd);
	}
	if (!given[0]) {
		umount2(dir, MNT_DETACH);
		rmdir(dir);
	}
	return rc;
#endif
}

static void *probe_main(void *arg)
{
	(void)arg;
	uint64_t t0 = mono_ms();
	if (g_res.forget && edid_override("reset", 5) == 0) g_plain = 0; /* plugged in again: maybe another TV, asked itself */
	g_res.rc_on = g_res.first ? status_write("on") : 0;
	/* "detect" until the TV's EDID is in (a plug probed while the TV did not answer yet gave the kernel's 5 modes
	 * without EDID, drm_probe_helper.c:651-653, and 640x480 is chosen); at most
	 * PP_HDMI_EDID_WAIT_MS, then the list as it is. */
	for (;;) {
		g_res.rc_detect = status_write("detect");
		g_res.tries++;
		g_res.status = pp_hdmi_status();
		g_res.edid = edid_bytes();
		if (g_res.status != 1 || g_res.edid != 0 || mono_ms() - t0 >= PP_HDMI_EDID_WAIT_MS) break;
		usleep(PP_HDMI_EDID_RETRY_MS * 1000);
	}
	if (g_res.status == 1 && g_res.edid == 0 && !g_res.on_tv && edid_override(k_plain_tv, sizeof k_plain_tv) == 0) {
		g_plain = 1;
		/* "on" for a moment: a connector that is not forced asks the wires first and leaves an override unread when nothing
		 * answers (Linux 7.2 drm_edid.c drm_edid_read_ddc), so that dw-hdmi stayed in DVI mode, which has no sound. */
		status_write("on");
		g_res.rc_detect = status_write("detect");
		g_res.tries++;
		g_res.status = pp_hdmi_status();
		g_res.edid = edid_bytes();
	}
	g_res.plain = g_plain;
	g_res.ms = (unsigned)(mono_ms() - t0);
	atomic_store(&g_done, 1);
	atomic_store(&g_busy, 0);
	if (g_wake_fd >= 0 && write(g_wake_fd, "h", 1) < 0) { /* the pipe is full: the loop wakes anyway */ }
	return NULL;
}

void pp_hdmi_probe_start(int first, int wake_fd)
{
	if (g_card < 0 || atomic_load(&g_busy)) return;
	atomic_store(&g_busy, 1);
	atomic_store(&g_done, 0);
	memset(&g_res, 0, sizeof g_res);
	g_res.first = first;
	g_res.on_tv = g_tv;
	g_res.forget = (g_plain || first) && !g_tv; /* first: a menu started again does not know what the one before told the kernel */
	g_wake_fd = wake_fd;
	pthread_t t;
	pthread_attr_t at;
	pthread_attr_init(&at);
	pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
	if (pthread_create(&t, &at, probe_main, NULL) != 0) {
		/* No thread: the same work here, once (the menu waits for it, about 0.2 s). */
		probe_main(NULL);
	}
	pthread_attr_destroy(&at);
}

int pp_hdmi_probe_busy(void) { return atomic_load(&g_busy); }

int pp_hdmi_probe_take(struct pp_hdmi_probe *out)
{
	if (atomic_load(&g_busy) || !atomic_load(&g_done)) return 0;
	atomic_store(&g_done, 0);
	*out = g_res;
	return 1;
}

int pp_hdmi_probe_wait(int ms)
{
	uint64_t end = mono_ms() + (uint64_t)ms;
	while (atomic_load(&g_busy) && mono_ms() < end) usleep(2000);
	return !atomic_load(&g_busy);
}

/* ---- the TV's sound: the audio hub's modules, once, the first time a cable is in ---- */

static atomic_int g_snd_state; /* 0 not started, 1 loading, 2 done */
static atomic_int g_snd_card = -1, g_snd_taken;
static struct pp_hdmi_sound g_snd;
static int g_snd_wake = -1;

/* The number of the ALSA card whose id is HDMI ("soundcard-mach,name": " 1 [HDMI           ]: HDMI - HDMI")
 * in <proc>/asound/cards, or -1. */
int pp_hdmi_sound_lookup(void)
{
	char path[200], line[256];
	snprintf(path, sizeof path, "%s/asound/cards", pp_env("PP_PROC", "/proc"));
	FILE *f = fopen(path, "r");
	if (!f) return -1;
	int card = -1;
	while (card < 0 && fgets(line, sizeof line, f)) {
		int n;
		char id[40];
		if (sscanf(line, " %d [%39[^] ]", &n, id) == 2 && !strcmp(id, "HDMI")) card = n;
	}
	fclose(f);
	return card;
}

static void *sound_main(void *arg)
{
	(void)arg;
	sigset_t set; /* the main thread takes the signals; faults still reach the crash handler */
	sigfillset(&set);
	int sync_sigs[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT };
	for (size_t i = 0; i < sizeof sync_sigs / sizeof sync_sigs[0]; i++) sigdelset(&set, sync_sigs[i]);
	pthread_sigmask(SIG_BLOCK, &set, NULL);
	uint64_t t0 = mono_ms();
	int card = pp_hdmi_sound_lookup(); /* already there (a restart of the menu): nothing to load */
	if (card < 0) {
		/* BusyBox's modprobe reads modules.dep: snd_soc_sunxi_ahub brings snd_soc_sunxi_ahub_dam first; the machine
		 * driver (the card) has no dependency and binds once the hub is there. */
		g_snd.rc_hub = pp_modprobe("snd_soc_sunxi_ahub", g_snd.out, sizeof g_snd.out);
		if (g_snd.rc_hub == 0) g_snd.rc_card = pp_modprobe("snd_soc_sunxi_machine", g_snd.out, sizeof g_snd.out);
		g_snd.load_ms = (unsigned)(mono_ms() - t0);
		while ((card = pp_hdmi_sound_lookup()) < 0 && g_snd.rc_hub == 0 && g_snd.rc_card == 0 &&
		       mono_ms() - t0 < PP_HDMI_SOUND_WAIT_MS)
			usleep(20000);
	}
	g_snd.card = card;
	g_snd.ms = (unsigned)(mono_ms() - t0);
	atomic_store(&g_snd_card, card);
	atomic_store(&g_snd_state, 2);
	if (g_snd_wake >= 0 && write(g_snd_wake, "s", 1) < 0) { /* the pipe is full: the loop wakes anyway */ }
	return NULL;
}

void pp_hdmi_sound_start(int wake_fd)
{
	int idle = 0, done = 2;
	/* Once a boot; again at the next cable while the card did not come. */
	if (!atomic_compare_exchange_strong(&g_snd_state, &idle, 1) &&
	    !(atomic_load(&g_snd_card) < 0 && atomic_compare_exchange_strong(&g_snd_state, &done, 1))) return;
	atomic_store(&g_snd_taken, 0);
	memset(&g_snd, 0, sizeof g_snd);
	g_snd.card = -1;
	g_snd_wake = wake_fd;
	pthread_t t;
	pthread_attr_t at;
	pthread_attr_init(&at);
	pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
	pthread_attr_setstacksize(&at, 64 * 1024);
	if (pthread_create(&t, &at, sound_main, NULL) != 0) {
		g_snd.rc_hub = -EAGAIN;
		atomic_store(&g_snd_state, 2);
	}
	pthread_attr_destroy(&at);
}

int pp_hdmi_sound_busy(void) { return atomic_load(&g_snd_state) == 1; }
int pp_hdmi_sound_card(void) { return atomic_load(&g_snd_state) == 2 ? atomic_load(&g_snd_card) : -1; }

int pp_hdmi_sound_take(struct pp_hdmi_sound *out)
{
	int no = 0;
	if (atomic_load(&g_snd_state) != 2 || !atomic_compare_exchange_strong(&g_snd_taken, &no, 1)) return 0;
	*out = g_snd;
	return 1;
}

int pp_hdmi_sound_wait(int ms)
{
	uint64_t end = mono_ms() + (uint64_t)ms;
	while (atomic_load(&g_snd_state) == 1 && mono_ms() < end) usleep(5000);
	return atomic_load(&g_snd_state) != 1;
}

/* ---- the mode ---- */

#define MODE_FLAG_INTERLACE (1u << 4) /* include/uapi/drm/drm_mode.h */
#define MODE_FLAG_DBLSCAN   (1u << 5)

unsigned pp_hdmi_mode_mhz(const struct drm_mode_modeinfo *m)
{
	if (!m->htotal || !m->vtotal) return 0;
	return (unsigned)((uint64_t)m->clock * 1000000u / ((uint64_t)m->htotal * m->vtotal));
}

int pp_hdmi_pick(const struct drm_mode_modeinfo *modes, int n)
{
	static const int sizes[2][2] = { { 1280, 720 }, { 640, 480 } };
	for (int s = 0; s < 2; s++) {
		int best = -1;
		unsigned best_d = 0;
		for (int i = 0; i < n; i++) {
			const struct drm_mode_modeinfo *m = &modes[i];
			if (m->hdisplay != sizes[s][0] || m->vdisplay != sizes[s][1]) continue;
			if (m->flags & (MODE_FLAG_INTERLACE | MODE_FLAG_DBLSCAN)) continue;
			unsigned mhz = pp_hdmi_mode_mhz(m);
			if (!mhz) continue;
			unsigned d = mhz > 60000 ? mhz - 60000 : 60000 - mhz;
			if (best < 0 || d < best_d) { best = i; best_d = d; }
		}
		if (best >= 0) return best;
	}
	return -1;
}

/* ---- on the TV ---- */

static void (*g_dark)(int);

void pp_hdmi_tv_set(int on, void (*dark)(int))
{
	g_tv = on;
	g_dark = dark;
}

int pp_hdmi_on_tv(void) { return g_tv; }

int pp_hdmi_backlight(int on)
{
	if (!g_tv) return 0;
	if (g_dark) g_dark(!on);
	return 1;
}
