/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the panel's vertical blank (vsync.h). By raw ioctl, no libdrm. */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include "pp.h"
#include "drm_abi.h"
#include "vsync.h"

static int g_fd = -1;
int pp_vsync_tv;
static int g_off;          /* refused or not found: no wait until pp_vsync_close */
static char g_info[160];
static int g_info_new;

static uint64_t mono_us(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

#ifndef PP_HOST
static unsigned g_pipe; /* the request's CRTC bits */

static void turn_off(const char *what, int err)
{
	g_off = 1;
	if (g_fd >= 0) close(g_fd);
	g_fd = -1;
	snprintf(g_info, sizeof g_info, "off why=\"%s%s%s\"", what, err ? ": " : "", err ? strerror(err) : "");
	g_info_new = 1;
}

/* The built-in panel's connector types, as display_fb.c's builtin_type: Unknown (the RG SP's RGB panel), LVDS,
 * eDP, DSI (the V4's and the R36S's), DPI. */
static int builtin_type(uint32_t type)
{
	return type == 0 || type == 7 || type == 14 || type == 16 || type == 17;
}

/* The index of the CRTC that shows the first connected built-in connector, or -1. The modes buffer is
 * not empty, so GETCONNECTOR never probes the connector (4.4 drm_crtc.c drm_mode_getconnector, 7.2
 * drm_connector.c: only with count_modes 0). */
static int panel_crtc_index(int fd)
{
	uint32_t conns[8], crtcs[8];
	struct drm_mode_modeinfo modes[16];
	struct drm_mode_card_res res;
	memset(&res, 0, sizeof res);
	res.connector_id_ptr = (uintptr_t)conns;
	res.crtc_id_ptr = (uintptr_t)crtcs;
	res.count_connectors = 8;
	res.count_crtcs = 8;
	if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) < 0) return -1;
	uint32_t ncrtc = res.count_crtcs < 8 ? res.count_crtcs : 8;
	for (uint32_t i = 0; i < res.count_connectors && i < 8; i++) {
		struct drm_mode_get_connector conn;
		memset(&conn, 0, sizeof conn);
		conn.connector_id = conns[i];
		conn.modes_ptr = (uintptr_t)modes;
		conn.count_modes = 16;
		if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &conn) < 0) continue;
		if (pp_vsync_tv ? conn.connector_type != 11 /* HDMIA */ : !builtin_type(conn.connector_type)) continue;
		if (conn.connection != 1 || !conn.encoder_id) continue;
		struct drm_mode_get_encoder enc;
		memset(&enc, 0, sizeof enc);
		enc.encoder_id = conn.encoder_id;
		if (ioctl(fd, DRM_IOCTL_MODE_GETENCODER, &enc) < 0 || !enc.crtc_id) continue;
		for (uint32_t c = 0; c < ncrtc; c++)
			if (crtcs[c] == enc.crtc_id) return (int)c;
	}
	return -1;
}

static int open_card(void)
{
	uint64_t t0 = mono_us();
	g_fd = pp_drm_open_by_driver(pp_chip->kms_driver, NULL, 0); /* the display's card, by its driver's name (chip.h) */
	const char *card = pp_chip->kms_driver;
	if (g_fd < 0) { turn_off("open", errno); return -1; }
	/* Master if no one was (vsync.h): given back at once. Refused when it is not (another fd is master): fine. */
	int dropped = ioctl(g_fd, DRM_IOCTL_DROP_MASTER, 0) == 0;
	int index = panel_crtc_index(g_fd);
	if (index < 0) { turn_off("no panel CRTC", 0); return -1; }
	g_pipe = index ? ((unsigned)index << PP_DRM_VBLANK_HIGH_CRTC_SHIFT) & PP_DRM_VBLANK_HIGH_CRTC_MASK : 0;
	snprintf(g_info, sizeof g_info, "card=%s crtc_index=%d dropped_master=%d open_ms=%.2f", card, index, dropped,
	         (double)(mono_us() - t0) / 1000.0);
	g_info_new = 1;
	return 0;
}

int pp_vsync_wait(const struct pp_vblank *after, struct pp_vblank *got)
{
	if (g_off || (g_fd < 0 && open_card() < 0)) return -1;
	union drm_wait_vblank vb;
	memset(&vb, 0, sizeof vb);
	if (after) {
		vb.request.type = PP_DRM_VBLANK_ABSOLUTE | g_pipe;
		vb.request.sequence = after->seq + 1;
	} else {
		vb.request.type = PP_DRM_VBLANK_RELATIVE | g_pipe;
		vb.request.sequence = 1;
	}
	uint64_t t0 = mono_us();
	if (ioctl(g_fd, DRM_IOCTL_WAIT_VBLANK, &vb) < 0) {
		if (errno == EINTR) return -1; /* a signal: this copy goes at once */
		turn_off("wait", errno);    /* the CRTC off, a timeout (3 s), or no vertical blank on this card */
		return -1;
	}
	/* A wait far longer than a refresh means something is wrong with the interrupt: none again. */
	if (mono_us() - t0 > 200000) { turn_off("wait over 200 ms", 0); return -1; }
	got->seq = vb.reply.sequence;
	got->at_us = (uint64_t)vb.reply.tval_sec * 1000000u + (uint64_t)vb.reply.tval_usec;
	return 0;
}
#else
/* Host tests: a vertical blank every PP_FAKE_VSYNC_US microseconds of CLOCK_MONOTONIC, or none. */
int pp_vsync_wait(const struct pp_vblank *after, struct pp_vblank *got)
{
	if (g_off) return -1;
	long period = atol(pp_env("PP_FAKE_VSYNC_US", "0"));
	if (g_fd < 0) {
		if (period <= 0) { g_off = 1; return -1; } /* no blank, and no line: the host tests' logs as before */
		g_fd = 0; /* "open" */
		snprintf(g_info, sizeof g_info, "card=fake crtc_index=0 dropped_master=0 open_ms=0.00");
		g_info_new = 1;
	}
	uint64_t now = mono_us();
	unsigned cur = (unsigned)(now / (uint64_t)period);
	unsigned want = after ? after->seq + 1 : cur + 1;
	if ((int)(want - cur) > 0) {
		uint64_t at = (uint64_t)want * (uint64_t)period;
		for (uint64_t t = mono_us(); t < at; t = mono_us()) {
			struct timespec ts = { (time_t)((at - t) / 1000000u), (long)((at - t) % 1000000u) * 1000 };
			nanosleep(&ts, NULL);
		}
		cur = want;
	}
	got->seq = cur;
	got->at_us = (uint64_t)cur * (uint64_t)period;
	return 0;
}
#endif

int pp_vsync_is_open(void) { return g_fd >= 0 && !g_off; }

void pp_vsync_close(void)
{
#ifndef PP_HOST
	if (g_fd >= 0) close(g_fd);
#endif
	g_fd = -1;
	g_off = 0;
}

const char *pp_vsync_opened(void)
{
	if (!g_info_new) return NULL;
	g_info_new = 0;
	return g_info;
}
