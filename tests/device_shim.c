/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Test only. Linked into a build of the real device sources of PLATFORM=rk3326 (display_fb.c, input_evdev.c,
 * platform_linux.c, kernel_mainline.c, ...) with -Wl,--wrap, so that those run on any arm64 Linux. Stands in for
 * Linux 7.2's answers on fb0, the KMS card (the "rockchip" driver), the input nodes, the ALSA control node (the
 * rk817 codec's 7.2 controls), the codec's playback PCM (the button sounds, uisound.c), sysfs and mount(2); modprobe is
 * /bin/true (Makefile shim).
 * The answers follow the kernel's source and what the devices report. This shows that the menu uses those
 * interfaces as intended. It cannot show the kernel behaves as assumed. */
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <linux/kd.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include <sound/asound.h>
#include "../src/core/drm_abi.h"

#define IOCSIZE_MASK (0x3FFFu << 16)
#define _IOC_SIZE(r) (((r) >> 16) & 0x3FFFu)

int __real_open(const char *path, int flags, ...);
int __real_ioctl(int fd, int req, ...);

enum kind { K_NONE, K_FB, K_CTL, K_DRM, K_TTY, K_PCM, K_EV0, K_EV1, K_EV2, K_EV3 };
static enum kind g_kind[1024];

static const char *shim_dir(void)
{
	const char *d = getenv("PP_SHIM_DIR");
	return d ? d : "/tmp/shim";
}

static void shim_log(const char *fmt, ...)
{
	char path[512], line[256];
	va_list ap;
	snprintf(path, sizeof path, "%s/calls.log", shim_dir());
	va_start(ap, fmt);
	int n = vsnprintf(line, sizeof line, fmt, ap);
	va_end(ap);
	int fd = __real_open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
	if (fd >= 0) {
		if (write(fd, line, (size_t)n) < 0) { /* test sees it missing */ }
		close(fd);
	}
}

static void queue_power_wake(void)
{
	struct input_event ev[4];
	memset(ev, 0, sizeof ev);
	ev[0].type = EV_KEY; ev[0].code = KEY_POWER; ev[0].value = 1;
	ev[2].type = EV_KEY; ev[2].code = KEY_POWER; ev[2].value = 0; /* ev[1], ev[3]: EV_SYN */
	int fd = __real_open("/dev/input/event0", O_WRONLY | O_NONBLOCK | O_CLOEXEC, 0);
	if (fd < 0) { shim_log("wake power: no event0\n"); return; }
	if (write(fd, ev, sizeof ev) != (ssize_t)sizeof ev) shim_log("wake power: short write\n");
	else shim_log("wake power queued\n");
	close(fd);
}

/* A mode set in progress ($PP_SHIM_DIR/mode_set is there) holds the lock the card's open takes. */
static void mode_set_wait(void)
{
	char path[512];
	snprintf(path, sizeof path, "%s/mode_set", shim_dir());
	if (access(path, F_OK) != 0) return;
	shim_log("drm open waits\n");
	while (access(path, F_OK) == 0) usleep(2000);
}

int __wrap_open(const char *path, int flags, ...)
{
	char real[512];
	va_list ap;
	va_start(ap, flags);
	int mode = va_arg(ap, int);
	va_end(ap);
	enum kind k = K_NONE;
	const char *use = path;
	if (!strcmp(path, "/dev/fb0")) {
		if (getenv("PP_SHIM_NO_FB")) { errno = ENOENT; return -1; }
		snprintf(real, sizeof real, "%s/fb0", shim_dir());
		use = real;
		k = K_FB;
	} else if (!strcmp(path, "/dev/dri/card0")) {
		if (getenv("PP_SHIM_NO_DRM")) { errno = ENOENT; return -1; }
		mode_set_wait();
		snprintf(real, sizeof real, "%s/card0", shim_dir());
		use = real;
		k = K_DRM;
	} else if (!strcmp(path, "/dev/snd/controlC0")) {
		snprintf(real, sizeof real, "%s/ctl", shim_dir());
		use = real;
		k = K_CTL;
		flags |= O_CREAT;
		mode = 0644;
	} else if (!strcmp(path, "/dev/snd/pcmC0D0p")) {
		/* PP_SHIM_PCM_BUSY: another program has the stream, as the kernel answers a non-blocking open. */
		if (getenv("PP_SHIM_PCM_BUSY")) { errno = EBUSY; return -1; }
		snprintf(real, sizeof real, "%s/pcm", shim_dir());
		use = real;
		k = K_PCM;
		shim_log("pcm open nonblock=%d\n", (flags & O_NONBLOCK) != 0);
		flags = O_RDWR | O_CREAT | O_CLOEXEC;
		mode = 0644;
	} else if (!strncmp(path, "/sys/", 5)) {
		snprintf(real, sizeof real, "%s%s", shim_dir(), path);
		use = real;
		shim_log("open %s flags=%d\n", path, flags & O_ACCMODE);
		/* PP_SHIM_WAKE_POWER: a Power wake. The kernel queues KEY_POWER down and up on the
		 * rk8xx_pwrkey node (event0) during the resume, before the write to state returns. */
		if (!strcmp(path, "/sys/power/state") && (flags & O_ACCMODE) != O_RDONLY && getenv("PP_SHIM_WAKE_POWER"))
			queue_power_wake();
	} else if (!strcmp(path, "/proc/cmdline")) {
		snprintf(real, sizeof real, "%s/cmdline", shim_dir());
		use = real;
	} else if (!strcmp(path, "/dev/tty1")) {
		snprintf(real, sizeof real, "%s/tty1", shim_dir());
		use = real;
		k = K_TTY;
		flags |= O_CREAT;
		mode = 0644;
	} else if (!strncmp(path, "/dev/input/event", 16)) {
		k = (enum kind)(K_EV0 + (path[16] - '0'));
	} else if (!strncmp(path, "/frontend/", 10)) {
		shim_log("open %s\n", path); /* the frontend's own files: a language's catalogue, the Chinese glyphs */
	}
	int fd = __real_open(use, flags, mode);
	if (fd >= 0 && fd < 1024) g_kind[fd] = k;
	return fd;
}

#define BITS (8 * sizeof(unsigned long))
static void set_bit_(unsigned long *a, int b) { a[(size_t)b / BITS] |= 1UL << ((size_t)b % BITS); }

static int held(int code)
{
	char path[512], buf[64];
	snprintf(path, sizeof path, "%s/held", shim_dir());
	int fd = __real_open(path, O_RDONLY | O_CLOEXEC, 0);
	if (fd < 0) return 0;
	ssize_t n = read(fd, buf, sizeof buf - 1);
	close(fd);
	if (n <= 0) return 0;
	buf[n] = 0;
	return atoi(buf) == code;
}

/* Linux 7.2's rk817 codec (kernel_rk3326_mainline.h): the enum "Playback Mux" (HP, SPK) and "Master Playback Volume",
 * two values. */
static const char *const g_paths[] = { "HP", "SPK" };

static int ctl_ioctl(unsigned req, void *arg)
{
	if (req == SNDRV_CTL_IOCTL_ELEM_INFO) {
		struct snd_ctl_elem_info *i = arg;
		const char *name = (const char *)i->id.name;
		i->id.numid = !strcmp(name, "Playback Mux") ? 2 : !strcmp(name, "Master Playback Volume") ? 1 : 0;
		if (!i->id.numid) { errno = ENOENT; return -1; }
		if (i->id.numid == 2) {
			i->type = SNDRV_CTL_ELEM_TYPE_ENUMERATED;
			i->count = 1;
			i->value.enumerated.items = 2;
			if (i->value.enumerated.item >= 2) { errno = EINVAL; return -1; }
			snprintf(i->value.enumerated.name, sizeof i->value.enumerated.name, "%s", g_paths[i->value.enumerated.item]);
		} else {
			i->type = SNDRV_CTL_ELEM_TYPE_INTEGER;
			i->count = 2;
		}
		return 0;
	}
	if (req == SNDRV_CTL_IOCTL_ELEM_WRITE) {
		struct snd_ctl_elem_value *v = arg;
		if (v->id.numid == 2) shim_log("mixer path %s\n", g_paths[v->value.enumerated.item[0] % 2]);
		else shim_log("mixer volume %ld %ld\n", v->value.integer.value[0], v->value.integer.value[1]);
		return 0;
	}
	errno = EINVAL;
	return -1;
}

/* The codec's playback PCM as Linux 7.2's ALSA core answers the button sounds' ioctls: the hardware parameters refined
 * to S16_LE stereo at 44100 Hz, 1024-frame periods, 4 of them (what the codec's constraints allow, sun4i-codec.c and
 * rk817_codec.c); the ring played in real time once started; an underrun is -EPIPE. Everything written
 * goes to pcm.raw (S16 stereo), so a test sees what would have played. */
#define PCM_PERIOD 1024u
#define PCM_BUFFER (4u * PCM_PERIOD)
static struct { int state; unsigned long long appl, hw_base; struct timespec t0; } g_pcm; /* state: 0 setup 1 prepared 2 running */

static unsigned long long pcm_hw(void)
{
	if (g_pcm.state != 2) return g_pcm.hw_base;
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	unsigned long long us = (unsigned long long)(now.tv_sec - g_pcm.t0.tv_sec) * 1000000ull +
	                        (unsigned long long)((now.tv_nsec - g_pcm.t0.tv_nsec) / 1000);
	unsigned long long hw = g_pcm.hw_base + us * 44100ull / 1000000ull;
	if (hw >= g_pcm.appl) {
		hw = g_pcm.appl;
		g_pcm.state = 3;
		g_pcm.hw_base = hw;
		shim_log("pcm underrun\n");
	}
	return hw;
}

static int interval_has(const struct snd_pcm_hw_params *p, int n, unsigned v)
{
	const struct snd_interval *i = &p->intervals[n - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL];
	return i->min <= v && v <= i->max;
}

static int mask_has(const struct snd_pcm_hw_params *p, int n, unsigned bit)
{
	return (p->masks[n - SNDRV_PCM_HW_PARAM_FIRST_MASK].bits[bit >> 5] >> (bit & 31)) & 1;
}

static void interval_fix(struct snd_pcm_hw_params *p, int n, unsigned v)
{
	struct snd_interval *i = &p->intervals[n - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL];
	memset(i, 0, sizeof *i);
	i->min = i->max = v;
	i->integer = 1;
}

static int pcm_ioctl(int fd, unsigned req, void *arg)
{
	if (req == SNDRV_PCM_IOCTL_HW_PARAMS) {
		struct snd_pcm_hw_params *p = arg;
		int ok = mask_has(p, SNDRV_PCM_HW_PARAM_ACCESS, SNDRV_PCM_ACCESS_RW_INTERLEAVED) &&
		         mask_has(p, SNDRV_PCM_HW_PARAM_FORMAT, SNDRV_PCM_FORMAT_S16_LE) &&
		         interval_has(p, SNDRV_PCM_HW_PARAM_CHANNELS, 2) && interval_has(p, SNDRV_PCM_HW_PARAM_RATE, 44100) &&
		         interval_has(p, SNDRV_PCM_HW_PARAM_PERIODS, 4) && interval_has(p, SNDRV_PCM_HW_PARAM_PERIOD_SIZE, PCM_PERIOD);
		if (!ok) { shim_log("pcm hw_params refused\n"); errno = EINVAL; return -1; }
		interval_fix(p, SNDRV_PCM_HW_PARAM_CHANNELS, 2);
		interval_fix(p, SNDRV_PCM_HW_PARAM_RATE, 44100);
		interval_fix(p, SNDRV_PCM_HW_PARAM_PERIODS, 4);
		interval_fix(p, SNDRV_PCM_HW_PARAM_PERIOD_SIZE, PCM_PERIOD);
		interval_fix(p, SNDRV_PCM_HW_PARAM_BUFFER_SIZE, PCM_BUFFER);
		g_pcm.state = 0;
		shim_log("pcm hw_params period=%u buffer=%u\n", PCM_PERIOD, PCM_BUFFER);
		return 0;
	}
	if (req == SNDRV_PCM_IOCTL_SW_PARAMS) {
		struct snd_pcm_sw_params *w = arg;
		if (w->silence_size > PCM_BUFFER || w->silence_threshold > PCM_BUFFER) { errno = EINVAL; return -1; }
		w->boundary = PCM_BUFFER;
		while (w->boundary * 2 <= 0x7fffffffUL - PCM_BUFFER) w->boundary *= 2;
		shim_log("pcm sw_params start=%lu stop=%lu silence=%lu avail_min=%lu\n", w->start_threshold, w->stop_threshold,
		         w->silence_size, w->avail_min);
		return 0;
	}
	if (req == SNDRV_PCM_IOCTL_PREPARE) {
		g_pcm.state = 1;
		g_pcm.appl = g_pcm.hw_base = 0;
		shim_log("pcm prepare\n");
		return 0;
	}
	if (req == SNDRV_PCM_IOCTL_START) {
		if (g_pcm.state != 1 || !g_pcm.appl) { errno = EBADFD; return -1; }
		g_pcm.state = 2;
		clock_gettime(CLOCK_MONOTONIC, &g_pcm.t0);
		shim_log("pcm start queued=%llu\n", g_pcm.appl);
		return 0;
	}
	if (req == SNDRV_PCM_IOCTL_WRITEI_FRAMES) {
		struct snd_xferi *x = arg;
		unsigned long long hw = pcm_hw();
		if (g_pcm.state == 3) { errno = EPIPE; return -1; }
		if (g_pcm.state == 0) { errno = EBADFD; return -1; }
		unsigned long long room = PCM_BUFFER - (g_pcm.appl - hw);
		if (!room) { errno = EAGAIN; return -1; }
		unsigned long n = x->frames < room ? x->frames : (unsigned long)room;
		if (write(fd, x->buf, n * 4) < 0) { errno = EIO; return -1; }
		g_pcm.appl += n;
		x->result = (snd_pcm_sframes_t)n;
		return 0;
	}
	if (req == SNDRV_PCM_IOCTL_DELAY) {
		unsigned long long hw = pcm_hw();
		if (g_pcm.state == 3) { errno = EPIPE; return -1; }
		*(snd_pcm_sframes_t *)arg = (snd_pcm_sframes_t)(g_pcm.appl - hw);
		return 0;
	}
	if (req == SNDRV_PCM_IOCTL_REWIND) {
		snd_pcm_uframes_t *v = arg;
		unsigned long long hw = pcm_hw();
		if (*v > g_pcm.appl - hw) *v = (snd_pcm_uframes_t)(g_pcm.appl - hw);
		g_pcm.appl -= *v;
		/* What pcm.raw holds past the new appl was taken back: cut it off, so the file is what plays. */
		off_t end = lseek(fd, 0, SEEK_END);
		if (end >= (off_t)(*v * 4) && ftruncate(fd, end - (off_t)(*v * 4)) == 0) lseek(fd, 0, SEEK_END);
		shim_log("pcm rewind %lu\n", (unsigned long)*v);
		return 0;
	}
	if (req == SNDRV_PCM_IOCTL_DROP) {
		unsigned long long hw = pcm_hw();
		shim_log("pcm drop played=%llu queued=%llu\n", hw, g_pcm.appl - hw);
		off_t end = lseek(fd, 0, SEEK_END), cut = (off_t)((g_pcm.appl - hw) * 4); /* never played */
		if (end >= cut && ftruncate(fd, end - cut) == 0) lseek(fd, 0, SEEK_END);
		g_pcm.state = 0;
		return 0;
	}
	errno = EINVAL;
	return -1;
}

/* One connector (40), encoder (35), CRTC (31). fbdev's framebuffer is 11. The fake game
 * leaves its own framebuffer on the CRTC by writing its id to crtc_fb_override. */
static uint32_t g_crtc_fb = 11;

/* The panel's size: the V4's 720x540, or PP_SHIM_PANEL=<w>x<h> (the R36S's 640x480) for fb0 and the mode. */
static void panel(int *w, int *h)
{
	const char *p = getenv("PP_SHIM_PANEL");
	*w = 720;
	*h = 540;
	if (p && sscanf(p, "%dx%d", w, h) != 2) { *w = 720; *h = 540; }
}

static void fill_mode(struct drm_mode_modeinfo *m, int preferred)
{
	int w, h;
	panel(&w, &h);
	memset(m, 0, sizeof *m);
	m->clock = 30000;
	m->hdisplay = (uint16_t)w; m->hsync_start = (uint16_t)(w + 32); m->hsync_end = (uint16_t)(w + 72); m->htotal = (uint16_t)(w + 104);
	m->vdisplay = (uint16_t)h; m->vsync_start = (uint16_t)(h + 10); m->vsync_end = (uint16_t)(h + 30); m->vtotal = (uint16_t)(h + 50);
	m->type = preferred ? DRM_MODE_TYPE_PREFERRED : 0;
	snprintf(m->name, sizeof m->name, "%dx%d", w, h);
}

static int drm_ioctl(unsigned req, void *arg)
{
	char path[512], buf[32];
	snprintf(path, sizeof path, "%s/crtc_fb_override", shim_dir());
	int ofd = __real_open(path, O_RDONLY | O_CLOEXEC, 0);
	if (ofd >= 0) {
		ssize_t n = read(ofd, buf, sizeof buf - 1);
		close(ofd);
		unlink(path);
		if (n > 0) { buf[n] = 0; g_crtc_fb = (uint32_t)atoi(buf); }
	}
	if (req == DRM_IOCTL_VERSION) { /* the display's driver (kernel_rk3326_mainline.h PP_KMS_DRIVER) */
		struct drm_version *v = arg;
		if (v->name && v->name_len) snprintf(v->name, v->name_len, "rockchip");
		return 0;
	}
	if (req == DRM_IOCTL_SET_MASTER) { shim_log("drm set_master\n"); return 0; }
	if (req == DRM_IOCTL_DROP_MASTER) { shim_log("drm drop_master\n"); return 0; }
	if (req == DRM_IOCTL_MODE_GETRESOURCES) {
		struct drm_mode_card_res *r = arg;
		if (r->count_connectors >= 1) ((uint32_t *)(uintptr_t)r->connector_id_ptr)[0] = 40;
		if (r->count_crtcs >= 1) ((uint32_t *)(uintptr_t)r->crtc_id_ptr)[0] = 31;
		r->count_connectors = 1; r->count_crtcs = 1; r->count_encoders = 1; r->count_fbs = 0;
		return 0;
	}
	if (req == DRM_IOCTL_MODE_GETCONNECTOR) {
		struct drm_mode_get_connector *c = arg;
		if (c->count_modes >= 2) {
			struct drm_mode_modeinfo *m = (void *)(uintptr_t)c->modes_ptr;
			fill_mode(&m[0], 1);
			fill_mode(&m[1], 0);
			m[1].clock = 29000;
		}
		c->count_modes = 2; c->encoder_id = 35; c->connection = 1; c->count_encoders = 0; c->count_props = 0;
		return 0;
	}
	if (req == DRM_IOCTL_MODE_GETENCODER) { ((struct drm_mode_get_encoder *)arg)->crtc_id = 31; return 0; }
	if (req == DRM_IOCTL_MODE_GETCRTC) {
		struct drm_mode_crtc *c = arg;
		c->fb_id = g_crtc_fb;
		c->mode_valid = 1;
		fill_mode(&c->mode, 1);
		return 0;
	}
	if (req == DRM_IOCTL_MODE_CREATE_DUMB) {
		struct drm_mode_create_dumb *c = arg;
		c->pitch = c->width * 4; c->size = (uint64_t)c->pitch * c->height; c->handle = 7;
		return 0;
	}
	if (req == DRM_IOCTL_MODE_ADDFB) { ((struct drm_mode_fb_cmd *)arg)->fb_id = 77; return 0; }
	if (req == DRM_IOCTL_MODE_MAP_DUMB) { ((struct drm_mode_map_dumb *)arg)->offset = 0; return 0; }
	if (req == DRM_IOCTL_MODE_SETCRTC) {
		struct drm_mode_crtc *c = arg;
		g_crtc_fb = c->fb_id;
		shim_log("drm setcrtc crtc=%u fb=%u mode=%ux%u clock=%u\n", c->crtc_id, c->fb_id,
		         c->mode.hdisplay, c->mode.vdisplay, c->mode.clock);
		return 0;
	}
	if (req == DRM_IOCTL_MODE_RMFB || req == DRM_IOCTL_MODE_DESTROY_DUMB) { shim_log("drm free\n"); return 0; }
	/* PP_SHIM_ORIENTATION: the connector's "panel orientation", its one property. */
	const char *orientation = getenv("PP_SHIM_ORIENTATION");
	if (orientation && req == DRM_IOCTL_MODE_OBJ_GETPROPERTIES) {
		struct drm_mode_obj_get_properties *op = arg;
		((uint32_t *)(uintptr_t)op->props_ptr)[0] = 5;
		((uint64_t *)(uintptr_t)op->prop_values_ptr)[0] = 1;
		op->count_props = 1;
		return 0;
	}
	if (orientation && req == DRM_IOCTL_MODE_GETPROPERTY) {
		struct drm_mode_get_property *gp = arg;
		struct drm_mode_property_enum *en = (void *)(uintptr_t)gp->enum_blob_ptr;
		snprintf(gp->name, sizeof gp->name, "panel orientation");
		en[0].value = 1;
		snprintf(en[0].name, sizeof en[0].name, "%s", orientation);
		gp->count_enum_blobs = 1;
		return 0;
	}
	errno = EINVAL;
	return -1;
}

int __wrap_ioctl(int fd, int req_, ...)
{
	unsigned req = (unsigned)req_;
	va_list ap;
	va_start(ap, req_);
	void *arg = va_arg(ap, void *);
	va_end(ap);
	enum kind k = fd >= 0 && fd < 1024 ? g_kind[fd] : K_NONE;

	if (k == K_FB) {
		if (req == FBIOGET_VSCREENINFO) {
			struct fb_var_screeninfo *v = arg;
			int w, h;
			panel(&w, &h);
			memset(v, 0, sizeof *v);
			v->xres = v->xres_virtual = (unsigned)w;
			v->yres = v->yres_virtual = (unsigned)h;
			v->bits_per_pixel = 32;
			v->red.offset = 16; v->red.length = 8;
			v->green.offset = 8; v->green.length = 8;
			v->blue.offset = 0; v->blue.length = 8;
			return 0;
		}
		if (req == FBIOGET_FSCREENINFO) {
			struct fb_fix_screeninfo *f = arg;
			int w, h;
			panel(&w, &h);
			memset(f, 0, sizeof *f);
			f->line_length = (unsigned)w * 4;
			f->smem_len = ((unsigned)w * (unsigned)h * 4 + 4095) & ~4095u; /* page aligned, as a GEM object is: 1556480 at 720x540 */
			return 0;
		}
		if (req == FBIOBLANK) { shim_log("fbioblank %ld\n", (long)arg); return 0; }
	}
	if (k == K_CTL) return ctl_ioctl(req, arg);
	if (k == K_PCM) return pcm_ioctl(fd, req, arg);
	if (k == K_TTY) {
		if (req == KDSETMODE) { shim_log("kdsetmode %ld\n", (long)arg); return 0; }
		errno = ENOTTY;
		return -1;
	}
	if (k == K_DRM) return drm_ioctl(req, arg);
	if (k >= K_EV0) {
		if ((req & ~IOCSIZE_MASK) == (EVIOCGBIT(EV_KEY, 0) & ~IOCSIZE_MASK)) {
			unsigned long *keys = arg;
			memset(keys, 0, _IOC_SIZE(req));
			if (k == K_EV0) set_bit_(keys, 116);
			if (k == K_EV2) {
				static const int c[] = { 304, 305, 307, 308, 310, 311, 312, 313, 544, 545, 546, 547, 704, 705, 706, 707, 708 };
				for (size_t i = 0; i < sizeof c / sizeof c[0]; i++) set_bit_(keys, c[i]);
			}
			if (k == K_EV3) { set_bit_(keys, 114); set_bit_(keys, 115); }
			return 0;
		}
		if ((req & ~IOCSIZE_MASK) == (EVIOCGKEY(0) & ~IOCSIZE_MASK)) {
			unsigned long *keys = arg;
			memset(keys, 0, _IOC_SIZE(req));
			if (k == K_EV2 && held(708)) set_bit_(keys, 708);
			return 0;
		}
	}
	errno = ENOTTY;
	return -1;
}

int __wrap_mount(const char *src, const char *dst, const char *type, unsigned long flags, const void *data)
{
	shim_log("mount %s %s %s flags=%lu data=%s\n", src, dst, type, flags, data ? (const char *)data : "none");
	return 0;
}
