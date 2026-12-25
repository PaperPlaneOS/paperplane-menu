/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the screensaver. */
#include <stdio.h>
#include <string.h>

#include "draw.h"
#include "layout.h"
#include "screensaver.h"
#include "settings.h"
#include "theme.h"
#include "worker.h"

#define BAD_MAX 16 /* clips that showed no frame, kept out; one more and the screensaver gives up this boot */

static struct { const struct pp_dir *dir; int index; } g_bad[BAD_MAX];
static int g_nbad, g_gave_up;
static struct pp_dir *g_dir; /* the clip on show: its folder and item */
static int g_index = -1;
static unsigned g_play;      /* one more each clip, so that the same clip again is a new one for media.c */
static uint32_t g_rand;

/* xorshift32, seeded from the clock at the first pick. */
static uint32_t rnd(void)
{
	if (!g_rand) g_rand = (uint32_t)pp_now_ms() | 1u;
	g_rand ^= g_rand << 13;
	g_rand ^= g_rand >> 17;
	g_rand ^= g_rand << 5;
	return g_rand;
}

/* A system's folder listed with its clips (worker.h: media after DIR_READY). */
static int ready(struct pp_dir *d)
{
	return atomic_load(&d->state) == DIR_READY && atomic_load(&d->media_ready);
}

static int is_bad(const struct pp_dir *d, int i)
{
	for (int k = 0; k < g_nbad; k++)
		if (g_bad[k].dir == d && g_bad[k].index == i) return 1;
	return 0;
}

int pp_saver_clips(void)
{
	if (g_gave_up || !pp_media_available() || !atomic_load(&pp_startup.systems_queued)) return 0;
	unsigned n = 0;
	for (int s = 0; s < pp_startup.n_systems; s++)
		if (ready(pp_startup.systems[s])) n += pp_startup.systems[s]->media.n_video;
	return n > (unsigned)g_nbad ? (int)(n - (unsigned)g_nbad) : 0;
}

/* One of the clips at random, not the one on show while there are others. */
static int pick(void)
{
	const int good = pp_saver_clips();
	struct pp_dir *pd = NULL;
	int pi = -1, seen = 0;
	for (int s = 0; good > 0 && s < pp_startup.n_systems; s++) {
		struct pp_dir *d = pp_startup.systems[s];
		if (!ready(d)) continue;
		for (int i = 0; i < (int)d->media.count; i++) {
			if (!d->media.video[i] || is_bad(d, i) || (good > 1 && d == g_dir && i == g_index)) continue;
			if (rnd() % (uint32_t)++seen == 0) { /* each of the seen ones equally likely */
				pd = d;
				pi = i;
			}
		}
	}
	if (!pd) return -1;
	g_dir = pd;
	g_index = pi;
	g_play++;
	return 0;
}

int pp_saver_start(void) { return pick(); }

int pp_saver_next(int played)
{
	if (!played && g_dir && !is_bad(g_dir, g_index)) {
		if (g_nbad == BAD_MAX) g_gave_up = 1;
		else {
			g_bad[g_nbad].dir = g_dir;
			g_bad[g_nbad].index = g_index;
			g_nbad++;
		}
	}
	return pick();
}

void pp_saver_want(struct pp_media_want *w, int sound)
{
	static const int volumes[] = PP_SAVER_VOLUMES;
	_Static_assert(sizeof volumes / sizeof volumes[0] == PP_SAVER_SOUND_MAX + 1, "a loudness for each Screensaver sound");
	memset(w, 0, sizeof *w);
	w->active = 1;
	w->dir = &g_play; /* the screensaver's, not a folder's: each clip a new entry */
	w->index = (int)g_play;
	w->saver = 1;
	w->box_w = pp_screen.w;
	w->box_h = pp_screen.h;
	w->volume = volumes[sound >= 0 && sound <= PP_SAVER_SOUND_MAX ? sound : 0];
	if (!g_dir || !ready(g_dir) || g_index < 0 || (size_t)g_index >= g_dir->media.count) return;
	pp_media_index_path(&g_dir->media, pp_dir_of(g_dir, (size_t)g_index), g_dir->media.video[g_index], w->video, sizeof w->video);
}

int pp_saver_game(struct pp_launch_req *out)
{
	if (!g_dir || !ready(g_dir) || g_index < 0 || (size_t)g_index >= g_dir->list.count) return -1;
	const struct pp_item *it = &g_dir->list.items[g_index];
	const char *name = g_dir->list.pool + it->off;
	int n = snprintf(out->rom, sizeof out->rom, "%s/%s", pp_dir_of(g_dir, (size_t)g_index), name);
	if (n <= 0 || (size_t)n >= sizeof out->rom) return -1;
	out->sys = g_dir->sys;
	snprintf(out->title, sizeof out->title, "%.*s", (int)it->shown, g_dir->list.pool + it->name);
	return 0;
}

/* The clip's frame on show, or NULL before its first. */
static const struct pp_image *frame(void)
{
	const struct pp_image *img = pp_media_playing() ? pp_media_current() : NULL;
	return img && img->w <= pp_screen.w && img->h <= pp_screen.h ? img : NULL;
}

void pp_saver_rect(int *x, int *y, int *w, int *h)
{
	const struct pp_image *img = frame();
	*w = img ? img->w : 0;
	*h = img ? img->h : 0;
	*x = (pp_screen.w - *w) / 2;
	*y = (pp_screen.h - *h) / 2;
}

/* The band over the bottom, the footer's height: the picture under it at a quarter of its brightness (the text then
 * reads over white), the game's name at the left (text) and its system's at the right (text_dim), in Hangar's base
 * roles (the default palette), as the black screens before a game have them. */
static void draw_band(void)
{
	const struct pp_roles *p = &pp_palettes[PP_BG_DEFAULT].r;
	const int y0 = pp_layout.foot.y, x = pp_layout.margin;
	for (int y = y0; y < pp_screen.h; y++) {
		pp_px *row = pp_frame + (size_t)y * pp_screen.w;
		for (int i = 0; i < pp_screen.w; i++) row[i] = (row[i] >> 2) & 0x3F3F3Fu;
	}
	if (!g_dir || !ready(g_dir) || g_index < 0 || (size_t)g_index >= g_dir->list.count) return;
	const struct pp_item *it = &g_dir->list.items[g_index];
	const char *name = g_dir->list.pool + it->name, *sys = g_dir->sys->title;
	const int ty = y0 + pp_layout.foot_text_y, cols = pp_layout.foot_cols;
	int sys_cols = (int)pp_text_cols(sys);
	if (sys_cols > cols / 2) sys_cols = cols / 2;
	pp_text_fit(&pp_font_body, x + (cols - sys_cols) * pp_font_body.w, ty, sys_cols, sys, strlen(sys), p->text_dim);
	pp_text_fit(&pp_font_body, x, ty, cols - sys_cols - 2, name, it->shown, p->text);
}

/* The clip's frame on show into its rectangle (pp_saver_rect), if there is one. */
static void draw_picture(int x0, int y0)
{
	const struct pp_image *img = frame();
	if (!img) return;
	for (int y = 0; y < img->h; y++) {
		const pp_px *s = img->px + (size_t)y * img->w;
		pp_px *d = pp_frame + (size_t)(y0 + y) * pp_screen.w + x0;
		for (int i = 0; i < img->w; i++) d[i] = s[i] & 0xFFFFFFu;
	}
}

void pp_saver_draw(void)
{
	int x0, y0, w, h;
	pp_saver_rect(&x0, &y0, &w, &h);
	pp_fill(0, 0, pp_screen.w, y0, 0x000000); /* black around the frame */
	pp_fill(0, y0 + h, pp_screen.w, pp_screen.h - y0 - h, 0x000000);
	pp_fill(0, y0, x0, h, 0x000000);
	pp_fill(x0 + w, y0, pp_screen.w - x0 - w, h, 0x000000);
	draw_picture(x0, y0);
	draw_band();
}

/* The black around the picture and, when the picture ends above the band, the band are as the last whole draw left
 * them: only the picture is drawn. A picture under the band takes the whole draw (the band's text is blended over
 * what is under it, so it is drawn again over the new picture). */
void pp_saver_draw_frame(void)
{
	int x0, y0, w, h;
	pp_saver_rect(&x0, &y0, &w, &h);
	if (y0 + h > pp_layout.foot.y) {
		pp_saver_draw();
		return;
	}
	draw_picture(x0, y0);
}

void pp_saver_forget(void)
{
	g_nbad = 0;
	g_dir = NULL;
	g_index = -1;
}
