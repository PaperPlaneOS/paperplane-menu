/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: fake display for host tests. Holds scanout memory in RAM and writes it
 * to <PP_FRAMES>/<name>.fb on request. Its size: PP_FAKE_SIZE=<w>x<h>, by default the panel's
 * (pp.h pp_panel: pp_screen=WxH, the environment's on the host, else the chip's stand-in, chip.h panel_w).
 * PP_FAKE_PANEL_ORIENTATION stands in for the connector's "panel orientation"; turned, each .fb file holds the
 * portrait memory. */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "display.h"
#include "layout.h"
#include "resume.h"
#include "turn.h"

struct pp_display {
	struct pp_scanout scanout;
	uint8_t *mem;
	int kms;
	/* The TV (display.h): its own memory at its size while it is the output; the panel's kept. */
	int tv;
	unsigned tv_mhz;
	uint8_t *panel_mem, *tv_mem, *dark;
	struct pp_scanout panel;
	size_t pad; /* the bytes left of the menu in a TV's row */
	int taken, covered; /* the cover (display.h pp_display_cover) */
};

static uint8_t *g_panel_memory; /* survives close, as fb0 does */
static int g_turn = -1;

const char *pp_display_name(const struct pp_display *d) { return d->kms ? "fake-kms" : "fake"; }
const char *pp_display_turn_from(void) { return "connector"; }
const struct pp_scanout *pp_display_scanout(const struct pp_display *d) { return &d->scanout; }

struct pp_display *pp_display_open(int rot180, const char *which, char *why, size_t whylen)
{
	(void)which;
	if (getenv("PP_FAKE_DISPLAY_FAIL")) {
		snprintf(why, whylen, "fake display told to fail");
		return NULL;
	}
	int w = pp_panel.w, h = pp_panel.h;
	const char *size = getenv("PP_FAKE_SIZE");
	if (size && sscanf(size, "%dx%d", &w, &h) != 2) w = h = 0;
	if (g_turn < 0) {
		g_turn = pp_turn_for(w, h, h > w ? getenv("PP_FAKE_PANEL_ORIENTATION") : NULL);
		if (g_turn) {
			pp_panel.w = h;
			pp_panel.h = w;
		}
	}
	if (pp_screen_set(g_turn ? h : w, g_turn ? w : h) < 0) {
		snprintf(why, whylen, "fake display: size %dx%d refused (screen %dx%d)", w, h, pp_screen.w, pp_screen.h);
		return NULL;
	}
	if (!g_panel_memory) g_panel_memory = calloc((size_t)w * (size_t)h, 4);
	struct pp_display *d = calloc(1, sizeof *d);
	if (!d || !g_panel_memory) {
		free(d);
		snprintf(why, whylen, "out of memory");
		return NULL;
	}
	d->mem = g_panel_memory;
	d->scanout.base = d->mem;
	d->scanout.stride = (size_t)w * 4;
	d->scanout.fmt = PP_FMT_XRGB8888;
	d->scanout.rot180 = g_turn ? 0 : rot180;
	d->scanout.turn = g_turn;
	return d;
}

void pp_display_restore(struct pp_display *d) { (void)d; }

struct pp_display *pp_display_open_kms(int rot180, char *why, size_t whylen)
{
	if (getenv("PP_FAKE_KMS_FAIL")) {
		snprintf(why, whylen, "fake KMS told to fail");
		return NULL;
	}
	struct pp_display *d = pp_display_open(rot180, NULL, why, whylen);
	if (!d) return NULL;
	d->kms = 1;
	/* PP_FAKE_KMS_OWN_MEMORY=1: a buffer of its own, black, as on the device (its frame then shows what the hand-over
	 * copied into it); by default the panel memory fb0 uses. Never freed: host tests only. */
	if (getenv("PP_FAKE_KMS_OWN_MEMORY")) {
		uint8_t *mem = calloc((size_t)pp_screen.w * (size_t)pp_screen.h, 4);
		if (mem) d->mem = d->scanout.base = mem;
	}
	return d;
}
int pp_display_is_kms(const struct pp_display *d) { return d && d->kms; }
unsigned pp_display_refresh_mhz(const struct pp_display *d) { return d && d->tv ? d->tv_mhz : d && d->kms ? 59999 : 0; }
/* PP_FAKE_GAME_SHOWN_MS: the game's own picture goes up that many ms after the release (pp_display_shown); unset:
 * never. */
static uint64_t g_released_at;
int pp_display_release_for_game(struct pp_display *d) { (void)d; g_released_at = pp_now_ms(); return 0; }
int pp_display_shown(const struct pp_display *d)
{
	const char *ms = getenv("PP_FAKE_GAME_SHOWN_MS");
	if (!pp_display_is_kms(d) || d->covered || !ms || !g_released_at) return 1;
	return pp_now_ms() < g_released_at + (uint64_t)atoll(ms);
}
/* The menu's picture over a game (display.h pp_display_cover). The game's frame: a ramp of colours PP_FAKE_GAME_FRAME
 * ("WxH", by default 640x480, at most the screen) in size, centred on black. PP_FAKE_COVER_FAIL=take or cover: that
 * step fails (no overlay plane; the plane refused). */
static int cover_fails(const char *step)
{
	const char *f = getenv("PP_FAKE_COVER_FAIL");
	return f && !strcmp(f, step);
}

int pp_display_game_take(struct pp_display *d, int pid, int group, struct pp_resume_screen *pic, char *report, size_t len)
{
	(void)group;
	pic->px = NULL;
	if (!pp_display_is_kms(d) || d->covered || cover_fails("take") || pid <= 0) {
		snprintf(report, len, "fake: no overlay plane");
		return -1;
	}
	const int W = pp_screen.w, H = pp_screen.h;
	int gw = 640, gh = 480;
	const char *size = getenv("PP_FAKE_GAME_FRAME");
	if (size && sscanf(size, "%dx%d", &gw, &gh) != 2) gw = gh = 0;
	if (gw > W || gw < 2) gw = W;
	if (gh > H || gh < 2) gh = H;
	uint16_t *px = calloc((size_t)W * (size_t)H, 2);
	if (!px) { snprintf(report, len, "out of memory"); return -1; }
	for (int y = 0; y < gh; y++)
		for (int x = 0; x < gw; x++)
			px[(size_t)(y + (H - gh) / 2) * (size_t)W + (size_t)(x + (W - gw) / 2)] =
			    (uint16_t)((1 + x * 30 / gw) << 11 | (1 + y * 62 / gh) << 5 | 8);
	pp_picture_crop(px, W, H, pic);
	d->taken = 1;
	return 0;
}

int pp_display_cover(struct pp_display *d, char *report, size_t len)
{
	if (!d || !d->taken || cover_fails("cover")) { snprintf(report, len, "fake on=refused"); return -1; }
	d->covered = 1;
	snprintf(report, len, "fake on=ok");
	return 0;
}

int pp_display_uncover(struct pp_display *d, char *report, size_t len)
{
	if (!d || !d->covered) { snprintf(report, len, "not covered"); return -1; }
	d->covered = d->taken = 0;
	snprintf(report, len, "fake off=ok");
	return 0;
}

void pp_display_cover_let_go(struct pp_display *d) { if (d) d->taken = 0; }
int pp_display_covered(const struct pp_display *d) { return d && d->covered; }

/* PP_FAKE_TAKE_BACK_FAIL: the calls (counted from 1, the hand-over's included) that fail, as a comma list ("2,3": a
 * game's exit and its retry, as when a port still holds the card). */
int pp_display_take_back(struct pp_display *d, char *report, size_t len)
{
	static int calls;
	char list[64], *tok, *save = NULL;
	const char *f = getenv("PP_FAKE_TAKE_BACK_FAIL");
	calls++;
	snprintf(list, sizeof list, ",%s,", f ? f : "");
	for (tok = strtok_r(list, ",", &save); tok; tok = strtok_r(NULL, ",", &save))
		if (atoi(tok) == calls) {
			snprintf(report, len, "fake master=Resource busy ok=0");
			return -1;
		}
	if (d && d->taken) { /* the copy of the game's file still open: it has DRM master */
		snprintf(report, len, "fake master=Resource busy ok=0");
		return -1;
	}
	/* After a game: the buffer as RetroArch's CRTC restore puts it back on screen, before the menu draws ("restored"). */
	if (g_released_at) pp_display_snapshot(d, "restored");
	if (d) d->covered = d->taken = 0; /* as display_fb.c's: the plane off, the same buffer on the CRTC */
	snprintf(report, len, "fake ok=1");
	return 0;
}
void pp_display_close(struct pp_display *d) { free(d); }

#include "drm_abi.h"
#include "hdmi.h"
/* PP_FAKE_HDMI_MODES: the TV's modes, "WxH@mHz" separated by commas, an "i" after the size for an interlaced one
 * ("1920x1080i@60000"); unset: 1280x720@60000 and 640x480@59940. PP_FAKE_TV_FAIL=1: the TV's CRTC refuses. */
int pp_display_tv_modes(struct pp_display *d, struct drm_mode_modeinfo *modes, int max, int *n)
{
	const char *s = getenv("PP_FAKE_HDMI_MODES");
	if (!s) s = "1280x720@60000,640x480@59940";
	/* The connector's edid file there and empty: the kernel's 5 modes without EDID (drm_add_modes_noedid up to
	 * 1024x768; 640x480@59.940 its 5th). */
	char path[220];
	snprintf(path, sizeof path, "%s/class/drm/card0-HDMI-A-1/edid", pp_env("PP_SYSFS", "/sys"));
	FILE *ef = fopen(path, "r");
	if (ef) {
		if (fgetc(ef) == EOF) s = "1024x768@60004,800x600@60317,800x600@56250,848x480@60000,640x480@59940";
		fclose(ef);
	}
	*n = 0;
	if (!pp_display_is_kms(d)) return -1;
	while (*s && *n < max) {
		char *e;
		unsigned long w = strtoul(s, &e, 10);
		if (*e != 'x') break;
		unsigned long h = strtoul(e + 1, &e, 10);
		int il = *e == 'i';
		if (il) e++;
		if (*e != '@') break;
		unsigned long mhz = strtoul(e + 1, &e, 10);
		struct drm_mode_modeinfo *m = &modes[(*n)++];
		memset(m, 0, sizeof *m);
		m->hdisplay = (uint16_t)w;
		m->vdisplay = (uint16_t)h;
		m->htotal = 1000;
		m->vtotal = 1000; /* the rate in mHz is the clock in kHz */
		m->clock = (uint32_t)mhz;
		m->flags = il ? 1u << 4 : 0;
		if (*e != ',') break;
		s = e + 1;
	}
	return pp_hdmi_status() == 1;
}

int pp_display_tv_prepare(struct pp_display *d, const struct drm_mode_modeinfo *m, char *why, size_t len)
{
	if (!pp_display_is_kms(d) || d->tv) { snprintf(why, len, "not on the panel's KMS buffer"); return -1; }
	pp_display_dark(d, 0);
	uint8_t *mem = calloc((size_t)m->hdisplay * m->vdisplay, 4);
	if (!mem) { snprintf(why, len, "out of memory"); return -1; }
	d->panel_mem = d->mem;
	d->panel = d->scanout;
	d->tv_mem = d->mem = mem;
	d->pad = (size_t)(m->hdisplay - pp_hdmi_menu_w(m->hdisplay, m->vdisplay)) / 2 * 4; /* as display_fb.c's */
	d->scanout.base = mem + d->pad;
	d->scanout.stride = (size_t)m->hdisplay * 4;
	d->scanout.rot180 = 0;
	d->scanout.turn = 0; /* a TV is never turned */
	d->tv_mhz = pp_hdmi_mode_mhz(m);
	d->tv = 1;
	return 0;
}

int pp_display_tv_show(struct pp_display *d, char *report, size_t len)
{
	if (getenv("PP_FAKE_TV_FAIL")) {
		snprintf(report, len, "fake tv_on=refused");
		d->mem = d->panel_mem;
		d->scanout = d->panel;
		free(d->tv_mem);
		d->tv_mem = NULL;
		d->tv = 0;
		return -1;
	}
	snprintf(report, len, "fake tv_on=ok");
	return 0;
}

void pp_display_panel_prepare(struct pp_display *d)
{
	if (!d || !d->tv) return;
	pp_display_dark(d, 0);
	d->mem = d->panel_mem;
	d->scanout = d->panel;
	d->tv = 0;
}

int pp_display_panel_show(struct pp_display *d, char *report, size_t len)
{
	free(d->tv_mem);
	d->tv_mem = NULL;
	snprintf(report, len, "fake panel_on=ok");
	return 0;
}

int pp_display_on_tv(const struct pp_display *d) { return d && d->tv; }

void pp_display_tv_scale_probe(struct pp_display *d, char *report, size_t len)
{
	snprintf(report, len, d && d->tv ? "fake" : "skipped");
}

void pp_display_dark(struct pp_display *d, int dark)
{
	if (!d) return;
	size_t n = d->scanout.stride * (size_t)pp_screen.h;
	if (dark && !d->dark) {
		uint8_t *b = calloc(1, n);
		if (!b) return;
		memset(d->mem, 0, n);
		d->dark = b;
		d->scanout.base = b;
	} else if (!dark && d->dark) {
		d->scanout.base = d->mem + (d->tv ? d->pad : 0);
		free(d->dark);
		d->dark = NULL;
	}
}
const char *pp_display_kms_seen(const struct pp_display *d) { return d && d->kms ? "fake" : ""; }

void pp_display_snapshot(const struct pp_display *d, const char *name)
{
	char path[1024];
	const char *dir = getenv("PP_FRAMES");
	if (!dir || !d) return;
	snprintf(path, sizeof path, "%s/%s.fb", dir, name);
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0) return;
	if (write(fd, d->mem, d->tv ? d->scanout.stride * (size_t)pp_screen.h : (size_t)pp_screen.w * (size_t)pp_screen.h * 4) < 0) { /* test fails on the missing frame */ }
	close(fd);
	/* Where the title bar ends and the footer starts (the screen's height without one), for tests/layout_compare.py. */
	pp_log_event("snap_host", "name=%s title=%d foot=%d", name, pp_layout.title.h, pp_layout.bottom);
}
