/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the display through /dev/fb0 or a KMS dumb buffer, by raw ioctl (no libdrm).
 *
 * fb0, the DRM driver's fbdev emulation, is the default: it is on screen when the frontend starts (the text menu draws
 * through it), and drawing needs open, two ioctls and mmap, with no master and no mode set. When the last DRM client
 * closes, the kernel puts fbdev back on screen, so after a game fb0 shows the menu's last frame at once.
 * The KMS backend is the fallback when fb0 is unusable, or the first choice with the kernel word pp_display=kms; it is
 * also the RK3326's display from the first systems screen on (PP_KMS_EARLY) and the TV's (hdmi.h). */
#include <errno.h>
#include <sched.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <linux/fb.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/syscall.h>

#include "display.h"
#include "hdmi.h"
#include "drm_abi.h"
#include "game_stop.h"
#include "platform.h"
#include "resume.h"
#include "turn.h"
#include <time.h>

struct pp_display {
	const char *name;
	int fd;
	void *map;
	size_t maplen;
	struct pp_scanout scanout;
	/* KMS only */
	uint32_t fb_id, handle, crtc_id, conn_id;
	struct drm_mode_modeinfo mode;
	char seen[96]; /* every card's driver, as found when this one was opened */
	/* The output not in use (display.h, the TV): the panel's while the TV is, the TV's while it is being given up.
	 * The fields above are always the output drawn to and set by kms_set, so the take-back, the refresh rate and
	 * the release before a game work unchanged on either. */
	struct pp_kms_out {
		uint32_t fb_id, handle, crtc_id, conn_id;
		struct drm_mode_modeinfo mode;
		void *map;
		size_t maplen;
		struct pp_scanout scanout;
		const char *name;
	} other;
	int tv, have_other;
	uint8_t *dark; /* pp_display_dark: the target while dark */
	/* pp_display_cover: the overlay plane (0: not looked for on this CRTC yet, or none), the copy of the game's DRM
	 * file (-1: none), and whether the plane is on. plane_pipe: its CRTC's index; plane_blank_us: how long after the
	 * blank its last change was made (-1: not waited for). */
	uint32_t plane, plane_crtc, plane_pipe;
	long plane_blank_us;
	int game_fd, covered;
};

const char *pp_display_kms_seen(const struct pp_display *d) { return d ? d->seen : ""; }

const char *pp_display_name(const struct pp_display *d) { return d->name; }
const struct pp_scanout *pp_display_scanout(const struct pp_display *d) { return &d->scanout; }
void pp_display_snapshot(const struct pp_display *d, const char *name) { (void)d; (void)name; }

static void fail(char *why, size_t len, const char *what)
{
	snprintf(why, len, "%s: %s", what, strerror(errno));
}

/* Decided once, by the first display opened. Turned, fb0 and the KMS mode keep the portrait memory size
 * g_turn_w x g_turn_h while pp_screen and pp_panel are the landscape screen. */
static int g_turn = -1, g_turn_w, g_turn_h;
static int g_turn_word; /* g_turn came from pp_rotate */

const char *pp_display_turn_from(void) { return g_turn_word ? "pp_rotate" : "connector"; }

/* An immutable property, so reading it needs no master. -1 when the connector's properties can't be read. */
static int panel_orientation(int fd, uint32_t conn, char *name, size_t len)
{
	uint32_t ids[32];
	uint64_t values[32];
	struct drm_mode_obj_get_properties op;
	name[0] = 0;
	memset(&op, 0, sizeof op);
	op.props_ptr = (uintptr_t)ids;
	op.prop_values_ptr = (uintptr_t)values;
	op.count_props = 32;
	op.obj_id = conn;
	op.obj_type = PP_DRM_MODE_OBJECT_CONNECTOR;
	if (ioctl(fd, DRM_IOCTL_MODE_OBJ_GETPROPERTIES, &op) < 0) return -1;
	for (uint32_t i = 0; i < op.count_props && i < 32; i++) {
		struct drm_mode_property_enum en[8];
		struct drm_mode_get_property gp;
		memset(&gp, 0, sizeof gp);
		gp.prop_id = ids[i];
		gp.enum_blob_ptr = (uintptr_t)en;
		gp.count_enum_blobs = 8;
		if (ioctl(fd, DRM_IOCTL_MODE_GETPROPERTY, &gp) < 0) continue;
		gp.name[PP_DRM_PROP_NAME_LEN - 1] = 0;
		if (strcmp(gp.name, "panel orientation")) continue;
		for (uint32_t k = 0; k < gp.count_enum_blobs && k < 8; k++)
			if (en[k].value == values[i]) {
				en[k].name[PP_DRM_PROP_NAME_LEN - 1] = 0;
				snprintf(name, len, "%s", en[k].name);
			}
		return 0;
	}
	return 0;
}

static int kms_find(int fd, uint32_t *conn_out, uint32_t *crtc_out, struct drm_mode_modeinfo *mode_out,
                    char *why, size_t whylen);

/* pp_rotate=90 or 270 on the kernel command line. Any other value is another mounting, or none. */
static int word_turn(void)
{
	char word[8];
	if (!pp_cmdline_word("pp_rotate", word, sizeof word)) return 0;
	return !strcmp(word, "270") ? 270 : !strcmp(word, "90") ? 90 : 0;
}

/* The word against the connector, once the KMS path has the card open. The connector's quarter turn wins; without one
 * the word stays, as the screen's size is already set. */
static void check_word_turn(int fd, uint32_t conn)
{
	static int checked;
	char name[PP_DRM_PROP_NAME_LEN];
	if (checked) return;
	checked = 1;
	const int word = g_turn, unread = panel_orientation(fd, conn, name, sizeof name) < 0;
	const int turn = unread ? 0 : pp_turn_for(g_turn_w, g_turn_h, name);
	if (turn) g_turn = turn;
	pp_log_event("panel_turn", "check=%s pp_rotate=%d connector=\"%s\" angle=%d", turn == word ? "ok" : "differs", word,
	             unread ? strerror(errno) : name, g_turn);
}

/* Without pp_rotate the fb0 path opens the card to read the property (fb0's fd has no DRM objects), and that open waits
 * for a mode set in progress, the panel's first one at boot. The card stays open for the KMS hand-over to take, because
 * the last close of a DRM fd makes the kernel restore fbdev. */
static int g_turn_fd = -1;
static char g_turn_seen[96];

/* The turn of a portrait panel: pp_rotate on the fb0 path, else the connector's property. -1 when the fb0 path has
 * neither: fb0 is refused and the KMS path decides, so the menu never draws with an angle it doesn't know. On the KMS
 * path an unreadable property means no turn, as in RetroArch. */
static int decide_turn(int fd, uint32_t conn, int mem_w, int mem_h, char *why, size_t whylen)
{
	if (g_turn >= 0) {
		if (g_turn_word && fd >= 0) check_word_turn(fd, conn);
		return g_turn;
	}
	if (mem_h <= mem_w) return g_turn = 0;
	char name[PP_DRM_PROP_NAME_LEN];
	int turn = fd < 0 ? word_turn() : 0;
	if (turn) {
		g_turn_word = 1;
	} else if (fd < 0) {
		uint32_t crtc;
		struct drm_mode_modeinfo mode;
		fd = pp_drm_open_by_driver(pp_chip->kms_driver, g_turn_seen, sizeof g_turn_seen);
		if (fd < 0) {
			snprintf(why, whylen, "panel orientation: no %s card", pp_chip->kms_driver);
			return -1;
		}
		ioctl(fd, DRM_IOCTL_DROP_MASTER, 0);
		if (kms_find(fd, &conn, &crtc, &mode, why, whylen) < 0 || panel_orientation(fd, conn, name, sizeof name) < 0) {
			if (!why[0]) fail(why, whylen, "panel orientation");
			close(fd);
			return -1;
		}
		g_turn_fd = fd;
	} else if (panel_orientation(fd, conn, name, sizeof name) < 0) {
		pp_log_event("panel_turn", "unread=\"%s\" path=kms", strerror(errno));
		name[0] = 0;
	}
	g_turn = turn ? turn : pp_turn_for(mem_w, mem_h, name);
	if (g_turn) {
		g_turn_w = mem_w;
		g_turn_h = mem_h;
		pp_panel.w = mem_h;
		pp_panel.h = mem_w;
	}
	return g_turn;
}

/* The size a display must have to be taken: the screen's once a display has opened (fb0 again
 * after a game, KMS for the hand-over), before that the panel's (pp.h pp_panel: the kernel command line's
 * pp_screen=WxH). The size is not built into the layout: fb0 is DRM's fbdev emulation on both chips, and
 * with an external display on at boot its size is the smallest of the displays' (Linux 7.2
 * drm_fb_helper.c:1481-1483), so fb0's size alone does not say it is the panel's. 0 x 0: no size,
 * and no display is taken (main.c does not start without the word). */
static void wanted_size(int *w, int *h)
{
	if (g_turn > 0) {
		*w = g_turn_w;
		*h = g_turn_h;
		return;
	}
	*w = pp_screen.w ? pp_screen.w : pp_panel.w;
	*h = pp_screen.w ? pp_screen.h : pp_panel.h;
}

static struct pp_display *open_fb(int rot180, char *why, size_t whylen)
{
	struct fb_var_screeninfo var;
	struct fb_fix_screeninfo fix;
	int fd = open("/dev/fb0", O_RDWR | O_CLOEXEC);
	if (fd < 0) { fail(why, whylen, "open /dev/fb0"); return NULL; }
	if (ioctl(fd, FBIOGET_VSCREENINFO, &var) < 0 || ioctl(fd, FBIOGET_FSCREENINFO, &fix) < 0) {
		fail(why, whylen, "fb0 info");
		goto out;
	}
	int want_w, want_h;
	wanted_size(&want_w, &want_h);
	if (!want_w) {
		snprintf(why, whylen, "no panel size");
		goto out;
	}
	if (var.xres != (unsigned)want_w || var.yres != (unsigned)want_h) {
		snprintf(why, whylen, "fb0 is %ux%u, not %dx%d", var.xres, var.yres, want_w, want_h);
		goto out;
	}
	enum pp_fmt fmt;
	if (var.bits_per_pixel == 32 && var.red.offset == 16 && var.blue.offset == 0) fmt = PP_FMT_XRGB8888;
	else if (var.bits_per_pixel == 32 && var.red.offset == 0 && var.blue.offset == 16) fmt = PP_FMT_XBGR8888;
	else if (var.bits_per_pixel == 16) fmt = PP_FMT_RGB565;
	else {
		snprintf(why, whylen, "fb0 format bpp=%u red=%u blue=%u", var.bits_per_pixel, var.red.offset, var.blue.offset);
		goto out;
	}
	why[0] = 0;
	int turn = decide_turn(-1, 0, (int)var.xres, (int)var.yres, why, whylen);
	if (turn < 0) goto out;
	size_t len = fix.smem_len ? fix.smem_len : (size_t)fix.line_length * var.yres_virtual;
	/* Write only: scanout memory is uncached for reads, and nothing here reads it. */
	void *map = mmap(NULL, len, PROT_WRITE, MAP_SHARED, fd, 0);
	if (map == MAP_FAILED) { fail(why, whylen, "mmap fb0"); goto out; }

	struct pp_display *d = calloc(1, sizeof *d);
	if (d) d->game_fd = -1;
	if (!d || pp_screen_set(turn ? (int)var.yres : (int)var.xres, turn ? (int)var.xres : (int)var.yres) < 0) {
		free(d);
		munmap(map, len);
		snprintf(why, whylen, "out of memory");
		goto out;
	}
	d->name = "fb0";
	d->fd = fd;
	d->map = map;
	d->maplen = len;
	d->scanout.base = (uint8_t *)map + (size_t)var.yoffset * fix.line_length
	                  + (size_t)var.xoffset * (var.bits_per_pixel / 8);
	d->scanout.stride = fix.line_length;
	d->scanout.fmt = fmt;
	d->scanout.rot180 = turn ? 0 : rot180;
	d->scanout.turn = turn;
	return d;
out:
	close(fd);
	return NULL;
}

/* A connector type the built-in panel can have (include/uapi/drm/drm_mode.h, Linux 4.4 and 7.2):
 * the V4's MIPI DSI panel is DRM_MODE_CONNECTOR_DSI (the vendor 4.4 kernel's
 * drivers/gpu/drm/rockchip/dw-mipi-dsi.c:1645-1647), the RG SP's panel on the TCON's RGB output is
 * DRM_MODE_CONNECTOR_Unknown (Linux 7.2 drivers/gpu/drm/sun4i/sun4i_rgb.c:223-225), and its HDMI is
 * DRM_MODE_CONNECTOR_HDMIA (bridge/synopsys/dw-hdmi.c:2599-2601). Never HDMI, DisplayPort, DVI,
 * VGA, TV or a virtual connector, even when one is connected. */
static int builtin_type(uint32_t type)
{
	return type == 0 /* Unknown */ || type == 7 /* LVDS */ || type == 14 /* eDP */ || type == 16 /* DSI */
	       || type == 17 /* DPI */;
}

/* The first connected built-in connector (builtin_type) with a mode of the size wanted
 * (wanted_size), and its CRTC. The mode is the one on screen if it has that size, so that taking
 * over is a plane change and not a modeset; otherwise the connector's preferred mode of that
 * size, otherwise its first. Both panels are the first connector their card lists: the V4's
 * card has no other output (its device tree's LVDS is disabled and it has no RGB, rk3326-pp-a10mini-v4-g7.dtb),
 * and on the RG SP the panel's TCON binds before HDMI (as ROCKNIX's boot log
 * shows), and connectors join the card's list in the order made (Linux 7.2 drm_connector.c:
 * 333-345 and 364-376), presumably the order GETRESOURCES gives them. So this
 * picks the connector the rule without builtin_type picked. */
static int kms_find(int fd, uint32_t *conn_out, uint32_t *crtc_out, struct drm_mode_modeinfo *mode_out,
                    char *why, size_t whylen)
{
	uint32_t conns[8], crtcs[8];
	struct drm_mode_card_res res;
	struct drm_mode_modeinfo modes[16];
	struct drm_mode_get_connector conn;
	int want_w, want_h;
	wanted_size(&want_w, &want_h);
	if (!want_w) {
		snprintf(why, whylen, "no panel size");
		return -1;
	}

	memset(&res, 0, sizeof res);
	res.connector_id_ptr = (uintptr_t)conns;
	res.crtc_id_ptr = (uintptr_t)crtcs;
	res.count_connectors = 8;
	res.count_crtcs = 8;
	if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) < 0) { fail(why, whylen, "GETRESOURCES"); return -1; }

	for (uint32_t i = 0; i < res.count_connectors && i < 8; i++) {
		memset(&conn, 0, sizeof conn);
		conn.connector_id = conns[i];
		conn.modes_ptr = (uintptr_t)modes;
		conn.count_modes = 16;
		if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &conn) < 0) continue;
		if (conn.connection != 1 || !conn.count_modes) continue; /* 1 is connected */
		if (!builtin_type(conn.connector_type)) continue;
		uint32_t n = conn.count_modes < 16 ? conn.count_modes : 16;
		int pick = -1;
		for (uint32_t m = 0; m < n; m++) {
			if (modes[m].hdisplay != want_w || modes[m].vdisplay != want_h) continue;
			if (pick < 0 || (modes[m].type & DRM_MODE_TYPE_PREFERRED)) pick = (int)m;
		}
		if (pick < 0) continue;
		uint32_t crtc_id = 0;
		if (conn.encoder_id) {
			struct drm_mode_get_encoder enc;
			memset(&enc, 0, sizeof enc);
			enc.encoder_id = conn.encoder_id;
			if (ioctl(fd, DRM_IOCTL_MODE_GETENCODER, &enc) == 0) crtc_id = enc.crtc_id;
		}
		if (!crtc_id && res.count_crtcs) crtc_id = crtcs[0];
		if (!crtc_id) { snprintf(why, whylen, "no CRTC"); return -1; }
		*mode_out = modes[pick];
		struct drm_mode_crtc cur;
		memset(&cur, 0, sizeof cur);
		cur.crtc_id = crtc_id;
		if (ioctl(fd, DRM_IOCTL_MODE_GETCRTC, &cur) == 0 && cur.mode_valid
		    && cur.mode.hdisplay == want_w && cur.mode.vdisplay == want_h)
			*mode_out = cur.mode;
		*conn_out = conns[i];
		*crtc_out = crtc_id;
		return 0;
	}
	snprintf(why, whylen, "no connected %dx%d connector", want_w, want_h);
	return -1;
}

static int kms_set(struct pp_display *d)
{
	struct drm_mode_crtc set;
	memset(&set, 0, sizeof set);
	set.crtc_id = d->crtc_id;
	set.fb_id = d->fb_id;
	set.set_connectors_ptr = (uintptr_t)&d->conn_id;
	set.count_connectors = 1;
	set.mode = d->mode;
	set.mode_valid = 1;
	return ioctl(d->fd, DRM_IOCTL_MODE_SETCRTC, &set);
}

struct pp_display *pp_display_open_kms(int rot180, char *why, size_t whylen)
{
#ifdef PP_NO_KMS
	/* A device whose card0 is not its display (pp.h): fb0 only. */
	snprintf(why, whylen, "no KMS on this platform");
	return NULL;
#endif
	struct pp_display *d = calloc(1, sizeof *d);
	if (!d) { snprintf(why, whylen, "out of memory"); return NULL; }
	d->game_fd = -1;
	/* The display's card by its driver's name (pp.h): the GPU's card may come first. */
	if (g_turn_fd >= 0) {
		d->fd = g_turn_fd;
		g_turn_fd = -1;
		snprintf(d->seen, sizeof d->seen, "%s", g_turn_seen);
	} else
		d->fd = pp_drm_open_by_driver(pp_chip->kms_driver, d->seen, sizeof d->seen);
	if (d->fd < 0) {
		snprintf(why, whylen, "no %s card (%s)", pp_chip->kms_driver, d->seen[0] ? d->seen : "none");
		free(d);
		return NULL;
	}
	/* The first opener is master. If not (another client is), SETCRTC below fails. */
	if (kms_find(d->fd, &d->conn_id, &d->crtc_id, &d->mode, why, whylen) < 0) goto out;

	struct drm_mode_create_dumb cd;
	memset(&cd, 0, sizeof cd);
	cd.width = d->mode.hdisplay;
	cd.height = d->mode.vdisplay;
	cd.bpp = 32;
	if (ioctl(d->fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd) < 0) { fail(why, whylen, "CREATE_DUMB"); goto out; }
	d->handle = cd.handle;

	struct drm_mode_fb_cmd addfb;
	memset(&addfb, 0, sizeof addfb);
	addfb.width = d->mode.hdisplay;
	addfb.height = d->mode.vdisplay;
	addfb.pitch = cd.pitch;
	addfb.bpp = 32;
	addfb.depth = 24;
	addfb.handle = cd.handle;
	if (ioctl(d->fd, DRM_IOCTL_MODE_ADDFB, &addfb) < 0) { fail(why, whylen, "ADDFB"); goto out; }
	d->fb_id = addfb.fb_id;

	struct drm_mode_map_dumb md;
	memset(&md, 0, sizeof md);
	md.handle = cd.handle;
	if (ioctl(d->fd, DRM_IOCTL_MODE_MAP_DUMB, &md) < 0) { fail(why, whylen, "MAP_DUMB"); goto out; }
	void *map = mmap(NULL, cd.size, PROT_READ | PROT_WRITE, MAP_SHARED, d->fd, (off_t)md.offset);
	if (map == MAP_FAILED) { fail(why, whylen, "mmap dumb"); goto out; }
	d->map = map;
	d->maplen = cd.size;
	int turn = decide_turn(d->fd, d->conn_id, d->mode.hdisplay, d->mode.vdisplay, why, whylen);
	if (pp_screen_set(turn ? d->mode.vdisplay : d->mode.hdisplay, turn ? d->mode.hdisplay : d->mode.vdisplay) < 0) {
		snprintf(why, whylen, "out of memory");
		goto out;
	}
	d->name = "kms";
	d->scanout.base = map;
	d->scanout.stride = cd.pitch;
	d->scanout.fmt = PP_FMT_XRGB8888;
	d->scanout.rot180 = turn ? 0 : rot180;
	d->scanout.turn = turn;
	/* Not on screen yet: the caller draws, then calls pp_display_take_back(). That keeps
	 * the old picture up until the menu's is complete. */
	return d;
out:
	pp_display_close(d);
	return NULL;
}

int pp_display_is_kms(const struct pp_display *d) { return d && d->fb_id != 0; }

unsigned pp_display_refresh_mhz(const struct pp_display *d)
{
	if (!pp_display_is_kms(d) || !d->mode.htotal || !d->mode.vtotal) return 0;
	return (unsigned)((uint64_t)d->mode.clock * 1000000u / ((uint64_t)d->mode.htotal * d->mode.vtotal));
}

int pp_display_release_for_game(struct pp_display *d)
{
	if (!pp_display_is_kms(d)) return 0;
	return ioctl(d->fd, DRM_IOCTL_DROP_MASTER, 0);
}

int pp_display_shown(const struct pp_display *d)
{
	struct drm_mode_crtc c;
	if (!pp_display_is_kms(d) || d->covered) return 1;
	memset(&c, 0, sizeof c);
	c.crtc_id = d->crtc_id;
	if (ioctl(d->fd, DRM_IOCTL_MODE_GETCRTC, &c) < 0) return 1;
	return c.fb_id == d->fb_id;
}

/* ---- the menu's picture over a game (display.h pp_display_cover) ---- */

#define PLANE_BLANK_TRIES 8 /* blanks waited for at most (blank_wait) */

/* This thread's scheduling: real-time (on), so that a busy processor cannot come between the blank and the change, and
 * back as it was. musl's sched_setscheduler() is a stub, hence the system calls. */
static void rt_switch(int on)
{
	static int policy = -1;
	static struct sched_param was;
	if (on) {
		const struct sched_param sp = { .sched_priority = 1 };
		policy = (int)syscall(SYS_sched_getscheduler, 0);
		if (policy < 0 || syscall(SYS_sched_getparam, 0, &was) < 0 || syscall(SYS_sched_setscheduler, 0, SCHED_FIFO, &sp) < 0) policy = -1;
	} else if (policy >= 0) {
		syscall(SYS_sched_setscheduler, 0, policy, &was);
		policy = -1;
	}
}

/* Microseconds from the vertical sync to the first row in the mode the CRTC is in now, a game's own included (another
 * refresh rate): what is left of the blank at its interrupt. 0: not known. */
static long blank_left_us(const struct pp_display *d)
{
	struct drm_mode_crtc c;
	memset(&c, 0, sizeof c);
	c.crtc_id = d->crtc_id;
	const struct drm_mode_modeinfo *m = ioctl(d->fd, DRM_IOCTL_MODE_GETCRTC, &c) == 0 && c.mode_valid ? &c.mode : &d->mode;
	if (!m->clock || m->vtotal <= m->vsync_start) return 0;
	return (long)((uint64_t)(m->vtotal - m->vsync_start) * m->htotal * 1000u / m->clock);
}

/* Waits for a vertical blank of the plane's CRTC with time left in it for a change. A plane goes on and off there alone:
 * the H700's display engine (DE33: its driver has no latch for the registers) takes a change in the middle of a frame at
 * once, and shows the rest of that frame torn or black. No refresh rate is assumed: the blank is the kernel's event,
 * its length the mode's. Microseconds since the blank, or -1 having not waited (the CRTC is off, or the kernel refused):
 * the change goes at once then. */
static long blank_wait(struct pp_display *d)
{
	const long left = blank_left_us(d);
	long late = -1;
	for (int i = 0; i < PLANE_BLANK_TRIES; i++) {
		union drm_wait_vblank vb;
		struct timespec ts;
		memset(&vb, 0, sizeof vb);
		vb.request.type = PP_DRM_VBLANK_RELATIVE | ((d->plane_pipe << PP_DRM_VBLANK_HIGH_CRTC_SHIFT) & PP_DRM_VBLANK_HIGH_CRTC_MASK);
		vb.request.sequence = 1;
		if (ioctl(d->fd, DRM_IOCTL_WAIT_VBLANK, &vb) < 0) {
			if (errno == EINTR) continue; /* a signal: the next one */
			return -1;
		}
		clock_gettime(CLOCK_MONOTONIC, &ts);
		late = (long)((int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000 - ((int64_t)vb.reply.tval_sec * 1000000 + vb.reply.tval_usec));
		if (!left || late * 2 <= left) break; /* else woken too late: the next one */
	}
	return late;
}

/* fb of src_w x src_h shown as w x h on a plane; fb 0: the plane off. 0 or -errno. */
static int plane_set(int fd, uint32_t plane, uint32_t crtc, uint32_t fb, uint32_t w, uint32_t h, uint32_t src_w, uint32_t src_h)
{
	struct drm_mode_set_plane sp;
	memset(&sp, 0, sizeof sp);
	sp.plane_id = plane;
	sp.crtc_id = fb ? crtc : 0;
	sp.fb_id = fb;
	sp.crtc_w = w;
	sp.crtc_h = h;
	sp.src_w = src_w << 16;
	sp.src_h = src_h << 16;
	return ioctl(fd, DRM_IOCTL_MODE_SETPLANE, &sp) < 0 ? -errno : 0;
}

/* The cover's plane on or off, in the blank; the caller is master already, so that nothing but the change comes after the
 * wait. 0 or -errno. */
static int cover_plane_set(struct pp_display *d, int on)
{
	const uint32_t w = d->mode.hdisplay, h = d->mode.vdisplay;
	rt_switch(1);
	d->plane_blank_us = blank_wait(d);
	int rc = on ? plane_set(d->fd, d->plane, d->crtc_id, d->fb_id, w, h, w, h) : plane_set(d->fd, d->plane, 0, 0, 0, 0, 0, 0);
	rt_switch(0);
	return rc;
}

/* A plane's property by name, its value now. 0, or -1 without one. */
static int plane_prop(int fd, uint32_t plane, const char *name, uint64_t *value)
{
	uint32_t ids[48];
	uint64_t values[48];
	struct drm_mode_obj_get_properties op;
	memset(&op, 0, sizeof op);
	op.props_ptr = (uintptr_t)ids;
	op.prop_values_ptr = (uintptr_t)values;
	op.count_props = 48;
	op.obj_id = plane;
	op.obj_type = PP_DRM_MODE_OBJECT_PLANE;
	if (ioctl(fd, DRM_IOCTL_MODE_OBJ_GETPROPERTIES, &op) < 0) return -1;
	for (uint32_t i = 0; i < op.count_props && i < 48; i++) {
		struct drm_mode_get_property gp;
		memset(&gp, 0, sizeof gp);
		gp.prop_id = ids[i];
		if (ioctl(fd, DRM_IOCTL_MODE_GETPROPERTY, &gp) < 0) continue;
		gp.name[PP_DRM_PROP_NAME_LEN - 1] = 0;
		if (strcmp(gp.name, name)) continue;
		*value = values[i];
		return 0;
	}
	return -1;
}

/* An overlay plane for the CRTC in use, free, that takes the menu's buffer (XR24): the highest one. The answer is kept
 * for the CRTC it was found for. */
static uint32_t cover_plane(struct pp_display *d)
{
	uint32_t planes[32], crtcs[8];
	struct drm_mode_card_res res;
	struct drm_mode_get_plane_res pr;
	struct drm_set_client_cap cap = { PP_DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1 };
	if (d->plane && d->plane_crtc == d->crtc_id) return d->plane;
	d->plane = 0;
	memset(&res, 0, sizeof res);
	res.crtc_id_ptr = (uintptr_t)crtcs;
	res.count_crtcs = 8;
	memset(&pr, 0, sizeof pr);
	pr.plane_id_ptr = (uintptr_t)planes;
	pr.count_planes = 32;
	if (ioctl(d->fd, DRM_IOCTL_SET_CLIENT_CAP, &cap) < 0 || ioctl(d->fd, DRM_IOCTL_MODE_GETRESOURCES, &res) < 0 ||
	    ioctl(d->fd, DRM_IOCTL_MODE_GETPLANERESOURCES, &pr) < 0)
		return 0;
	uint32_t bit = 0;
	for (uint32_t k = 0; k < res.count_crtcs && k < 8; k++)
		if (crtcs[k] == d->crtc_id) {
			bit = 1u << k;
			d->plane_pipe = k;
		}
	uint64_t best = 0;
	for (uint32_t i = 0; i < pr.count_planes && i < 32; i++) {
		uint32_t fmts[128];
		struct drm_mode_get_plane gp;
		uint64_t type, zpos = 0;
		memset(&gp, 0, sizeof gp);
		gp.plane_id = planes[i];
		gp.format_type_ptr = (uintptr_t)fmts;
		gp.count_format_types = 128;
		if (ioctl(d->fd, DRM_IOCTL_MODE_GETPLANE, &gp) < 0 || !(gp.possible_crtcs & bit) || gp.fb_id) continue;
		int takes = 0;
		for (uint32_t k = 0; k < gp.count_format_types && k < 128; k++) takes |= fmts[k] == PP_FOURCC('X', 'R', '2', '4');
		if (!takes || plane_prop(d->fd, planes[i], "type", &type) < 0 || type != PP_DRM_PLANE_OVERLAY) continue;
		plane_prop(d->fd, planes[i], "zpos", &zpos);
		if (d->plane && zpos < best) continue;
		best = zpos;
		d->plane = planes[i];
	}
	d->plane_crtc = d->crtc_id;
	return d->plane;
}

/* Process pid's copy of the display's card that holds DRM master, opened here too; -1 when it has none. Only the file
 * that is master lets go of it (DROP_MASTER fails on any other), and it gets it back at once. */
static int master_file(int pid, dev_t card)
{
	char dir[64], path[340];
	int found = -1, pidfd = (int)syscall(SYS_pidfd_open, pid, 0);
	snprintf(dir, sizeof dir, "/proc/%d/fd", pid);
	DIR *p = pidfd < 0 ? NULL : opendir(dir);
	struct dirent *e;
	while (p && found < 0 && (e = readdir(p))) {
		struct stat st;
		if (e->d_name[0] == '.') continue;
		snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
		if (stat(path, &st) < 0 || !S_ISCHR(st.st_mode) || st.st_rdev != card) continue;
		int fd = (int)syscall(SYS_pidfd_getfd, pidfd, atoi(e->d_name), 0);
		if (fd < 0) continue;
		if (ioctl(fd, DRM_IOCTL_DROP_MASTER, 0) == 0) {
			ioctl(fd, DRM_IOCTL_SET_MASTER, 0);
			found = fd;
		} else {
			close(fd);
		}
	}
	if (p) closedir(p);
	if (pidfd >= 0) close(pidfd);
	return found;
}

static int game_file(int pid, int group, dev_t card)
{
	if (!group) return master_file(pid, card);
	int found = -1;
	DIR *p = opendir("/proc");
	struct dirent *e;
	while (p && found < 0 && (e = readdir(p))) {
		int q = atoi(e->d_name);
		if (q > 0 && getpgid(q) == pid) found = master_file(q, card);
	}
	if (p) closedir(p);
	return found;
}

/* The bytes left of the menu's picture in a row of the TV's buffer (hdmi.h pp_hdmi_menu_w); they stay black. */
static size_t tv_pad(const struct drm_mode_modeinfo *m) { return (size_t)(m->hdisplay - pp_hdmi_menu_w(m->hdisplay, m->vdisplay)) / 2 * 4; }

/* The frame on the CRTC, copied: a linear buffer of the mode's size, 32 bits or RGB565. */
static int frame_copy(struct pp_display *d, struct pp_resume_screen *pic, char *report, size_t len)
{
	struct drm_mode_crtc c;
	struct drm_mode_fb_cmd2 fb;
	memset(&c, 0, sizeof c);
	c.crtc_id = d->crtc_id;
	memset(&fb, 0, sizeof fb);
	if (ioctl(d->fd, DRM_IOCTL_MODE_GETCRTC, &c) < 0 || !c.fb_id) { snprintf(report, len, "no frame on the CRTC"); return -1; }
	fb.fb_id = c.fb_id;
	if (ioctl(d->fd, DRM_IOCTL_MODE_GETFB2, &fb) < 0 || !fb.handles[0]) { fail(report, len, "GETFB2"); return -1; }
	const uint32_t f = fb.pixel_format;
	const int wide = f == PP_FOURCC('X', 'R', '2', '4') || f == PP_FOURCC('A', 'R', '2', '4');
	const size_t row = (size_t)fb.width * (wide ? 4 : 2), bytes = (size_t)fb.pitches[0] * fb.height;
	const int W = pp_screen.w, H = pp_screen.h;
	int rc = -1;
	void *map = MAP_FAILED;
	uint8_t *mem = NULL;
	uint16_t *full = NULL;
	struct drm_mode_map_dumb md;
	memset(&md, 0, sizeof md);
	md.handle = fb.handles[0];
	if ((!wide && f != PP_FOURCC('R', 'G', '1', '6')) || fb.modifier[0] || fb.width != d->mode.hdisplay ||
	    fb.height != d->mode.vdisplay || c.x || c.y) {
		snprintf(report, len, "frame %ux%u %.4s modifier=%llx", fb.width, fb.height, (const char *)&f,
		         (unsigned long long)fb.modifier[0]);
		goto out;
	}
	if (ioctl(d->fd, DRM_IOCTL_MODE_MAP_DUMB, &md) == 0) map = mmap(NULL, bytes + fb.offsets[0], PROT_READ, MAP_SHARED, d->fd, (off_t)md.offset);
	if (map == MAP_FAILED) { fail(report, len, "map the frame"); goto out; }
	mem = malloc(row * fb.height);
	full = malloc((size_t)W * (size_t)H * 2);
	if (!mem || !full) { snprintf(report, len, "out of memory"); goto out; }
	/* Whole rows into ordinary memory first: single reads of this memory are slow (uncached). */
	for (uint32_t y = 0; y < fb.height; y++)
		memcpy(mem + y * row, (const uint8_t *)map + fb.offsets[0] + (size_t)y * fb.pitches[0], row);
	const size_t left = d->tv ? tv_pad(&d->mode) / 4 * (wide ? 4 : 2) : 0; /* on the TV the menu's part of it, the middle */
	struct pp_scanout s = { mem + left, row, wide ? PP_FMT_XRGB8888 : PP_FMT_RGB565, d->scanout.rot180, d->scanout.turn };
	pp_unblit_565(&s, full, W, H);
	pp_picture_crop(full, W, H, pic);
	full = NULL;
	rc = 0;
out:
	free(full);
	free(mem);
	if (map != MAP_FAILED) munmap(map, bytes + fb.offsets[0]);
	/* The handles GETFB2 made are this file's: closed, or the game's buffer would stay after it. */
	for (int i = 0; i < 4; i++) {
		int seen = 0;
		for (int k = 0; k < i; k++) seen |= fb.handles[k] == fb.handles[i];
		struct drm_gem_close gc = { fb.handles[i], 0 };
		if (fb.handles[i] && !seen) ioctl(d->fd, DRM_IOCTL_GEM_CLOSE, &gc);
	}
	return rc;
}

int pp_display_game_take(struct pp_display *d, int pid, int group, struct pp_resume_screen *pic, char *report, size_t len)
{
	struct stat st;
	pic->px = NULL;
	if (!pp_display_is_kms(d) || d->covered) { snprintf(report, len, "not on KMS"); return -1; }
	if (!cover_plane(d)) { snprintf(report, len, "no overlay plane"); return -1; }
	pp_display_cover_let_go(d);
	if (fstat(d->fd, &st) < 0 || (d->game_fd = game_file(pid, group, st.st_rdev)) < 0) {
		snprintf(report, len, "the game's DRM master was not found");
		return -1;
	}
	if (frame_copy(d, pic, report, len) == 0) return 0;
	pp_display_cover_let_go(d);
	return -1;
}

/* DRM master from the game's file to the menu's for one change, and back. */
static int borrow_master(struct pp_display *d)
{
	if (d->game_fd >= 0 && ioctl(d->game_fd, DRM_IOCTL_DROP_MASTER, 0) < 0) return -1;
	if (ioctl(d->fd, DRM_IOCTL_SET_MASTER, 0) == 0) return 0;
	int err = errno;
	if (d->game_fd >= 0) ioctl(d->game_fd, DRM_IOCTL_SET_MASTER, 0);
	errno = err;
	return -1;
}

static int return_master(struct pp_display *d)
{
	ioctl(d->fd, DRM_IOCTL_DROP_MASTER, 0);
	return d->game_fd >= 0 ? ioctl(d->game_fd, DRM_IOCTL_SET_MASTER, 0) : 0;
}

/* The cover's plane on or off, over a game that has DRM master. 0 or -1. */
static int cover_set(struct pp_display *d, int on, char *report, size_t len)
{
	if (borrow_master(d) < 0) { fail(report, len, "master"); return -1; }
	int rc = cover_plane_set(d, on), back = return_master(d);
	if (rc == 0) d->covered = on;
	snprintf(report, len, "plane=%u %s=%s blank_us=%ld master_back=%s", d->plane, on ? "on" : "off", rc == 0 ? "ok" : strerror(-rc),
	         d->plane_blank_us, back == 0 ? "ok" : strerror(errno));
	return rc == 0 ? 0 : -1;
}

int pp_display_cover(struct pp_display *d, char *report, size_t len)
{
	if (!pp_display_is_kms(d) || d->covered || !d->plane || d->game_fd < 0) { snprintf(report, len, "no game taken"); return -1; }
	return cover_set(d, 1, report, len);
}

int pp_display_uncover(struct pp_display *d, char *report, size_t len)
{
	if (!d || !d->covered) { snprintf(report, len, "not covered"); return -1; }
	int rc = cover_set(d, 0, report, len);
	if (rc == 0) pp_display_cover_let_go(d);
	return rc;
}

void pp_display_cover_let_go(struct pp_display *d)
{
	if (!d || d->game_fd < 0) return;
	close(d->game_fd);
	d->game_fd = -1;
}

int pp_display_covered(const struct pp_display *d) { return d && d->covered; }

int pp_display_take_back(struct pp_display *d, char *report, size_t len)
{
	struct drm_mode_crtc before, after;
	int master = ioctl(d->fd, DRM_IOCTL_SET_MASTER, 0);
	int master_err = master < 0 ? errno : 0;
	memset(&before, 0, sizeof before);
	before.crtc_id = d->crtc_id;
	int got = ioctl(d->fd, DRM_IOCTL_MODE_GETCRTC, &before);
	/* Always set, even if the CRTC shows the menu's buffer: SETCRTC also makes the CRTC active,
	 * which a client may have left off. Same mode, so no modeset when it is already on. */
	int set = kms_set(d);
	int set_err = set < 0 ? errno : 0;
	/* A game that quit under the menu's picture (pp_display_cover): the plane off now that the CRTC shows the same
	 * buffer. If SETCRTC failed the plane stays, and with it the picture: the retry has another go. */
	if (d->covered && set == 0) {
		cover_plane_set(d, 0);
		d->covered = 0;
		pp_display_cover_let_go(d);
	}
	memset(&after, 0, sizeof after);
	after.crtc_id = d->crtc_id;
	ioctl(d->fd, DRM_IOCTL_MODE_GETCRTC, &after);
	int ok = after.fb_id == d->fb_id && after.mode_valid;
	snprintf(report, len, "master=%s found_fb=%u found_mode_valid=%u%s setcrtc=%s crtc_fb=%u ours=%u mode=%ux%u@%u.%03u ok=%d",
	         master == 0 ? "ok" : strerror(master_err), got == 0 ? before.fb_id : 0, got == 0 ? before.mode_valid : 0,
	         before.fb_id == d->fb_id ? "(ours)" : "", set == 0 ? "ok" : strerror(set_err),
	         after.fb_id, d->fb_id, d->mode.hdisplay, d->mode.vdisplay,
	         pp_display_refresh_mhz(d) / 1000, pp_display_refresh_mhz(d) % 1000, ok);
	return ok ? 0 : -1;
}

/* KMS as the only display: on screen at once, black until the first frame is drawn. */
static struct pp_display *open_kms_shown(int rot180, char *why, size_t whylen)
{
	char report[300];
	struct pp_display *d = pp_display_open_kms(rot180, why, whylen);
	if (!d) return NULL;
	if (pp_display_take_back(d, report, sizeof report) < 0) {
		snprintf(why, whylen, "KMS: %s", report);
		pp_display_close(d);
		return NULL;
	}
	return d;
}

/* After a game. If the last DRM client's picture is somehow still up, this puts fbdev back
 * (rockchip_fbdev_blank). Not on the boot path: the restore can wait for a vblank, and at boot
 * fb0 is already on screen. fbcon only redraws if it was blanked, and consoleblank=0 keeps it
 * from that, so the menu's frame in fb0 stays. */
void pp_display_restore(struct pp_display *d)
{
	if (d->fb_id) return; /* KMS: the menu's SETCRTC already did it */
	if (ioctl(d->fd, FBIOBLANK, FB_BLANK_UNBLANK) < 0) { /* not fatal */ }
}

struct pp_display *pp_display_open(int rot180, const char *which, char *why, size_t whylen)
{
	char first[120] = "", second[120] = "";
	int kms_first = which && !strcmp(which, "kms");
	struct pp_display *d = kms_first ? open_kms_shown(rot180, first, sizeof first)
	                                 : open_fb(rot180, first, sizeof first);
	if (d) return d;
	d = kms_first ? open_fb(rot180, second, sizeof second) : open_kms_shown(rot180, second, sizeof second);
	if (d) return d;
	snprintf(why, whylen, "%s; %s", first, second);
	return NULL;
}

static void out_swap(struct pp_display *d)
{
	struct pp_kms_out cur = { d->fb_id, d->handle, d->crtc_id, d->conn_id, d->mode, d->map, d->maplen, d->scanout, d->name };
	d->fb_id = d->other.fb_id;
	d->handle = d->other.handle;
	d->crtc_id = d->other.crtc_id;
	d->conn_id = d->other.conn_id;
	d->mode = d->other.mode;
	d->map = d->other.map;
	d->maplen = d->other.maplen;
	d->scanout = d->other.scanout;
	d->name = d->other.name;
	d->other = cur;
}

static void out_free(int fd, struct pp_kms_out *o)
{
	if (o->map) munmap(o->map, o->maplen);
	if (o->fb_id) ioctl(fd, DRM_IOCTL_MODE_RMFB, &o->fb_id);
	if (o->handle) {
		struct drm_mode_destroy_dumb dd;
		memset(&dd, 0, sizeof dd);
		dd.handle = o->handle;
		ioctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dd);
	}
	memset(o, 0, sizeof *o);
}

static int crtc_off(int fd, uint32_t crtc)
{
	struct drm_mode_crtc c;
	memset(&c, 0, sizeof c);
	c.crtc_id = crtc;
	return ioctl(fd, DRM_IOCTL_MODE_SETCRTC, &c);
}

static uint64_t now_ms_mono(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

int pp_display_on_tv(const struct pp_display *d) { return d && d->tv; }

/* The HDMI connector (DRM_MODE_CONNECTOR_HDMIA, dw-hdmi.c:2599-2601) with its modes and encoders. */
static int hdmi_conn(int fd, struct drm_mode_get_connector *out, struct drm_mode_modeinfo *modes, int max,
                     uint32_t *encs, int max_encs)
{
	uint32_t conns[8];
	struct drm_mode_card_res res;
	memset(&res, 0, sizeof res);
	res.connector_id_ptr = (uintptr_t)conns;
	res.count_connectors = 8;
	if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) < 0) return -1;
	for (uint32_t i = 0; i < res.count_connectors && i < 8; i++) {
		memset(out, 0, sizeof *out);
		out->connector_id = conns[i];
		out->modes_ptr = (uintptr_t)modes;
		out->count_modes = (uint32_t)max; /* not 0: never a probe (Linux 7.2 drm_connector.c:3374) */
		out->encoders_ptr = (uintptr_t)encs;
		out->count_encoders = (uint32_t)max_encs;
		if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, out) < 0) continue;
		if (out->connector_type == 11) return 0;
	}
	errno = ENOENT;
	return -1;
}

int pp_display_tv_modes(struct pp_display *d, struct drm_mode_modeinfo *modes, int max, int *n)
{
	struct drm_mode_get_connector c;
	uint32_t encs[4];
	*n = 0;
	if (!pp_display_is_kms(d) || max < 1 || hdmi_conn(d->fd, &c, modes, max, encs, 4) < 0) return -1;
	*n = c.count_modes <= (uint32_t)max ? (int)c.count_modes : 0; /* the kernel copies them only when all fit */
	return c.connection == 1;
}

int pp_display_tv_prepare(struct pp_display *d, const struct drm_mode_modeinfo *m, char *why, size_t len)
{
	struct drm_mode_get_connector c;
	struct drm_mode_modeinfo modes[1];
	uint32_t encs[4], crtcs[8];
	if (!pp_display_is_kms(d) || d->tv || d->have_other) { snprintf(why, len, "not on the panel's KMS buffer"); return -1; }
	pp_display_dark(d, 0);
	/* count_modes 1 with a buffer of one: no probe; the list itself is not wanted here. */
	if (hdmi_conn(d->fd, &c, modes, 1, encs, 4) < 0) { fail(why, len, "no HDMI connector"); return -1; }
	struct drm_mode_card_res res;
	memset(&res, 0, sizeof res);
	res.crtc_id_ptr = (uintptr_t)crtcs;
	res.count_crtcs = 8;
	if (ioctl(d->fd, DRM_IOCTL_MODE_GETRESOURCES, &res) < 0) { fail(why, len, "GETRESOURCES"); return -1; }
	/* A CRTC the HDMI encoder can drive that is not the panel's (the TCON TV's). */
	uint32_t crtc = 0;
	for (uint32_t e = 0; e < c.count_encoders && e < 4 && !crtc; e++) {
		struct drm_mode_get_encoder enc;
		memset(&enc, 0, sizeof enc);
		enc.encoder_id = encs[e];
		if (ioctl(d->fd, DRM_IOCTL_MODE_GETENCODER, &enc) < 0) continue;
		for (uint32_t k = 0; k < res.count_crtcs && k < 8; k++)
			if ((enc.possible_crtcs & (1u << k)) && crtcs[k] != d->crtc_id) { crtc = crtcs[k]; break; }
	}
	if (!crtc) { snprintf(why, len, "no CRTC for HDMI"); return -1; }
	struct drm_mode_create_dumb cd;
	memset(&cd, 0, sizeof cd);
	cd.width = m->hdisplay;
	cd.height = m->vdisplay;
	cd.bpp = 32;
	if (ioctl(d->fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd) < 0) { fail(why, len, "CREATE_DUMB"); return -1; }
	struct pp_kms_out tv;
	memset(&tv, 0, sizeof tv);
	tv.handle = cd.handle;
	struct drm_mode_fb_cmd addfb;
	memset(&addfb, 0, sizeof addfb);
	addfb.width = m->hdisplay;
	addfb.height = m->vdisplay;
	addfb.pitch = cd.pitch;
	addfb.bpp = 32;
	addfb.depth = 24;
	addfb.handle = cd.handle;
	if (ioctl(d->fd, DRM_IOCTL_MODE_ADDFB, &addfb) < 0) { fail(why, len, "ADDFB"); out_free(d->fd, &tv); return -1; }
	tv.fb_id = addfb.fb_id;
	struct drm_mode_map_dumb md;
	memset(&md, 0, sizeof md);
	md.handle = cd.handle;
	void *map = MAP_FAILED;
	if (ioctl(d->fd, DRM_IOCTL_MODE_MAP_DUMB, &md) == 0)
		map = mmap(NULL, cd.size, PROT_READ | PROT_WRITE, MAP_SHARED, d->fd, (off_t)md.offset);
	if (map == MAP_FAILED) { fail(why, len, "map dumb"); out_free(d->fd, &tv); return -1; }
	tv.map = map;
	tv.maplen = cd.size;
	tv.crtc_id = crtc;
	tv.conn_id = c.connector_id;
	tv.mode = *m;
	tv.scanout.base = (uint8_t *)map + tv_pad(m);
	tv.scanout.stride = cd.pitch;
	tv.scanout.fmt = PP_FMT_XRGB8888;
	tv.scanout.rot180 = 0; /* a TV is never mounted upside down */
	tv.name = "tv";
	d->other = tv;
	out_swap(d); /* the TV's the target, the panel's in other */
	d->tv = 1;
	d->have_other = 1;
	return 0;
}

int pp_display_tv_show(struct pp_display *d, char *report, size_t len)
{
	uint64_t t0 = now_ms_mono();
	int off = crtc_off(d->fd, d->other.crtc_id);
	int off_err = off < 0 ? errno : 0;
	uint64_t t1 = now_ms_mono();
	int on = kms_set(d);
	int on_err = on < 0 ? errno : 0;
	uint64_t t2 = now_ms_mono();
	snprintf(report, len, "panel_off=%s panel_off_ms=%llu tv_on=%s tv_on_ms=%llu crtc=%u conn=%u mode=%ux%u@%u",
	         off == 0 ? "ok" : strerror(off_err), (unsigned long long)(t1 - t0), on == 0 ? "ok" : strerror(on_err),
	         (unsigned long long)(t2 - t1), d->crtc_id, d->conn_id, d->mode.hdisplay, d->mode.vdisplay, pp_display_refresh_mhz(d));
	if (on == 0) return 0;
	/* The TV refused: the panel back as it was, the TV's buffer gone. */
	crtc_off(d->fd, d->crtc_id);
	out_swap(d);
	d->tv = 0;
	kms_set(d);
	out_free(d->fd, &d->other);
	d->have_other = 0;
	return -1;
}

void pp_display_panel_prepare(struct pp_display *d)
{
	if (!d || !d->tv) return;
	pp_display_dark(d, 0);
	out_swap(d); /* the panel's the target, the TV's in other (still lit) */
	d->tv = 0;
}

int pp_display_panel_show(struct pp_display *d, char *report, size_t len)
{
	uint64_t t0 = now_ms_mono();
	int off = d->have_other ? crtc_off(d->fd, d->other.crtc_id) : 0;
	int off_err = off < 0 ? errno : 0;
	uint64_t t1 = now_ms_mono();
	int on = kms_set(d); /* the panel's CRTC was off: a full enable (the panel's prepare and enable) */
	int on_err = on < 0 ? errno : 0;
	uint64_t t2 = now_ms_mono();
	if (d->have_other) out_free(d->fd, &d->other);
	d->have_other = 0;
	snprintf(report, len, "tv_off=%s tv_off_ms=%llu panel_on=%s panel_on_ms=%llu", off == 0 ? "ok" : strerror(off_err),
	         (unsigned long long)(t1 - t0), on == 0 ? "ok" : strerror(on_err), (unsigned long long)(t2 - t1));
	return on == 0 ? 0 : -1;
}

void pp_display_tv_scale_probe(struct pp_display *d, char *report, size_t len)
{
	uint32_t planes[16], crtcs[8];
	struct drm_mode_get_plane_res pr;
	memset(&pr, 0, sizeof pr);
	pr.plane_id_ptr = (uintptr_t)planes;
	pr.count_planes = 16;
	struct drm_mode_card_res res;
	memset(&res, 0, sizeof res);
	res.crtc_id_ptr = (uintptr_t)crtcs;
	res.count_crtcs = 8;
	if (!d || !d->tv || d->mode.hdisplay < 1080 || d->mode.vdisplay < 720) { snprintf(report, len, "skipped"); return; }
	if (ioctl(d->fd, DRM_IOCTL_MODE_GETPLANERESOURCES, &pr) < 0 || ioctl(d->fd, DRM_IOCTL_MODE_GETRESOURCES, &res) < 0) {
		snprintf(report, len, "error=%s", strerror(errno));
		return;
	}
	int idx = -1;
	for (uint32_t k = 0; k < res.count_crtcs && k < 8; k++)
		if (crtcs[k] == d->crtc_id) idx = (int)k;
	size_t used = (size_t)snprintf(report, len, "planes=%u", pr.count_planes);
	for (uint32_t i = 0; i < pr.count_planes && i < 16 && idx >= 0 && used < len; i++) {
		struct drm_mode_get_plane gp;
		memset(&gp, 0, sizeof gp);
		gp.plane_id = planes[i];
		if (ioctl(d->fd, DRM_IOCTL_MODE_GETPLANE, &gp) < 0 || !(gp.possible_crtcs & (1u << idx)) || gp.fb_id) continue;
		int plain = plane_set(d->fd, gp.plane_id, d->crtc_id, d->fb_id, 720, 480, 720, 480);
		if (plain == 0) plane_set(d->fd, gp.plane_id, 0, 0, 0, 0, 0, 0);
		int scaled = plane_set(d->fd, gp.plane_id, d->crtc_id, d->fb_id, 1080, 720, 720, 480);
		if (scaled == 0) plane_set(d->fd, gp.plane_id, 0, 0, 0, 0, 0, 0);
		used += (size_t)snprintf(report + used, len - used, " p%u=%d/%d", gp.plane_id, plain, scaled);
	}
}

void pp_display_dark(struct pp_display *d, int dark)
{
	if (!d || !d->map) return;
	if (dark && !d->dark) {
		size_t n = d->scanout.stride * d->mode.vdisplay;
		uint8_t *b = calloc(1, n ? n : 1);
		if (!b) return;
		memset(d->map, 0, d->maplen); /* black: XRGB8888, its X byte ignored */
		d->dark = b;
		d->scanout.base = b;
	} else if (!dark && d->dark) {
		d->scanout.base = (uint8_t *)d->map + (d->tv ? tv_pad(&d->mode) : 0);
		free(d->dark);
		d->dark = NULL;
	}
}

void pp_display_close(struct pp_display *d)
{
	if (!d) return;
	int fb0 = d->name && !strcmp(d->name, "fb0");
	pp_display_cover_let_go(d);
	if (d->have_other) out_free(d->fd, &d->other);
	free(d->dark);
	if (d->map) munmap(d->map, d->maplen);
	if (d->fb_id) ioctl(d->fd, DRM_IOCTL_MODE_RMFB, &d->fb_id);
	d->fb_id = 0;
	if (d->handle) {
		struct drm_mode_destroy_dumb dd;
		memset(&dd, 0, sizeof dd);
		dd.handle = d->handle;
		ioctl(d->fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dd);
	}
	if (d->fd >= 0) close(d->fd);
	if (fb0 && g_turn_fd >= 0) { /* no hand-over took it */
		close(g_turn_fd);
		g_turn_fd = -1;
	}
	free(d);
}
