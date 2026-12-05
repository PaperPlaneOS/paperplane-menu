/* PaperPlane menu: mock-ups of the first-boot theme picker, for review before it is built.
 *
 * Draws with the menu's own code: ui.c is included whole, so the title bar, footer, fonts, layout per size and text
 * step, colours and accent are the ones the device draws. The previews are the home screen in each theme, drawn by
 * the host build at each size (previews.py). Only the picker's three columns are drawn here. Nothing here is the
 * feature itself.
 *
 *   bench/theme_picker_mock/build.sh PREVIEWS_DIR OUT_DIR
 *
 * GPL-2.0-only, see LICENSE. */
#include "ui.c"

#include <sys/stat.h>
#include <zlib.h>
#include "hdmi.h"

/* main.c's, not linked here. */
int pp_host_battery_taken(void) { return 0; }
void pp_input_pad_changed(const char *name, int connected) { (void)name; (void)connected; }
void pp_lid_dropped(int value) { (void)value; }

/* ------------------------------------------------------------------ PNG */

static void be32(unsigned char *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
static void chunk(FILE *f, const char *tag, const unsigned char *data, uint32_t len)
{
	unsigned char hdr[8];
	be32(hdr, len);
	memcpy(hdr + 4, tag, 4);
	fwrite(hdr, 1, 8, f);
	if (len) fwrite(data, 1, len, f);
	uLong crc = crc32(0, (const Bytef *)tag, 4);
	if (len) crc = crc32(crc, data, len);
	unsigned char c[4];
	be32(c, (uint32_t)crc);
	fwrite(c, 1, 4, f);
}
/* rgb: w x h, 3 bytes a pixel. */
static void write_png(const char *path, const unsigned char *rgb, int w, int h)
{
	size_t rawlen = (size_t)h * (1 + 3 * (size_t)w);
	unsigned char *raw = malloc(rawlen);
	for (int y = 0; y < h; y++) {
		unsigned char *r = raw + (size_t)y * (1 + 3 * (size_t)w);
		r[0] = 0;
		memcpy(r + 1, rgb + (size_t)y * w * 3, (size_t)w * 3);
	}
	uLongf zlen = compressBound(rawlen);
	unsigned char *z = malloc(zlen);
	compress2(z, &zlen, raw, rawlen, 9);
	FILE *f = fopen(path, "wb");
	if (!f) { perror(path); exit(1); }
	fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
	unsigned char ihdr[13];
	be32(ihdr, w);
	be32(ihdr + 4, h);
	ihdr[8] = 8; ihdr[9] = 2; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
	chunk(f, "IHDR", ihdr, 13);
	chunk(f, "IDAT", z, (uint32_t)zlen);
	chunk(f, "IEND", NULL, 0);
	fclose(f);
	free(raw);
	free(z);
}
static void save_screen(const char *dir, const char *name)
{
	int w = pp_screen.w, h = pp_screen.h;
	unsigned char *rgb = malloc((size_t)w * h * 3);
	for (size_t i = 0; i < (size_t)w * h; i++) {
		pp_px p = pp_frame[i];
		rgb[3 * i] = p >> 16; rgb[3 * i + 1] = p >> 8; rgb[3 * i + 2] = p;
	}
	char path[600];
	snprintf(path, sizeof path, "%s/%s.png", dir, name);
	write_png(path, rgb, w, h);
	free(rgb);
	printf("%s\n", path);
}

/* ------------------------------------------------------------------ pictures */

struct pic { int w, h; unsigned char *rgb; };

static struct pic load_rgb(const char *dir, const char *size, const char *theme)
{
	struct pic p = { 0 };
	char path[600];
	snprintf(path, sizeof path, "%s/%s/%s.rgb", dir, size, theme);
	if (sscanf(size, "%dx%d", &p.w, &p.h) != 2) exit(2);
	FILE *f = fopen(path, "rb");
	if (!f) { perror(path); exit(1); }
	p.rgb = malloc((size_t)p.w * p.h * 3);
	if (fread(p.rgb, 3, (size_t)p.w * p.h, f) != (size_t)p.w * p.h) { fprintf(stderr, "%s: short\n", path); exit(1); }
	fclose(f);
	return p;
}

/* The part x, y, w, h of src fitted to dw x dh: an area average going down, bilinear going up (as the build's
 * ppimg tool does for the theme's pictures). */
static struct pic scale(const struct pic *src, int sx, int sy, int sw, int sh, int dw, int dh)
{
	struct pic d = { dw, dh, malloc((size_t)dw * dh * 3) };
	for (int y = 0; y < dh; y++)
		for (int x = 0; x < dw; x++)
			for (int c = 0; c < 3; c++) {
				unsigned v;
				if (sw >= dw && sh >= dh) {
					int x0 = sx + x * sw / dw, x1 = sx + (x + 1) * sw / dw, y0 = sy + y * sh / dh, y1 = sy + (y + 1) * sh / dh;
					if (x1 <= x0) x1 = x0 + 1;
					if (y1 <= y0) y1 = y0 + 1;
					unsigned long t = 0, n = 0;
					for (int yy = y0; yy < y1; yy++)
						for (int xx = x0; xx < x1; xx++, n++) t += src->rgb[((size_t)yy * src->w + xx) * 3 + c];
					v = (unsigned)((t + n / 2) / n);
				} else {
					/* in 1/256 pixels, centres aligned */
					long fx = ((2L * x + 1) * sw * 256 / dw - 256) / 2, fy = ((2L * y + 1) * sh * 256 / dh - 256) / 2;
					if (fx < 0) fx = 0;
					if (fy < 0) fy = 0;
					int ix = (int)(fx >> 8), iy = (int)(fy >> 8), ax = (int)(fx & 255), ay = (int)(fy & 255);
					int ix1 = ix + 1 < sw ? ix + 1 : ix, iy1 = iy + 1 < sh ? iy + 1 : iy;
#define PX(xx, yy) src->rgb[((size_t)(sy + (yy)) * src->w + sx + (xx)) * 3 + c]
					unsigned top = PX(ix, iy) * (256 - ax) + PX(ix1, iy) * ax;
					unsigned bot = PX(ix, iy1) * (256 - ax) + PX(ix1, iy1) * ax;
#undef PX
					v = (top * (256 - ay) + bot * ay + 32768) >> 16;
				}
				d.rgb[((size_t)y * dw + x) * 3 + c] = (unsigned char)v;
			}
	return d;
}

static void blit(const struct pic *p, int x, int y)
{
	for (int j = 0; j < p->h; j++)
		for (int i = 0; i < p->w; i++) {
			const unsigned char *s = p->rgb + ((size_t)j * p->w + i) * 3;
			pp_frame[(size_t)(y + j) * pp_screen.w + x + i] = (pp_px)(s[0] << 16 | s[1] << 8 | s[2]);
		}
}

/* ------------------------------------------------------------------ the picker */

#define N_THEMES 3
static const char *const theme_key[N_THEMES] = { "art-book-next", "hangar-grid", "hangar-list" };
static const int theme_view[N_THEMES] = { VIEW_ARTBOOK, VIEW_GRID, VIEW_LIST };

/* The picker's geometry at this size, for previews of aspect aw:ah: three columns between the margins, a margin
 * apart; in each a box (the selection's accent fill) with the preview and the theme's name under it, the box's
 * padding half a column. The previews as wide as the columns allow, lower where the body is not tall enough;
 * the row centred between the bars. */
struct geo { int box_w, box_h, pad, tw, th, x0, y0, gap; };
static struct geo geometry(int aw, int ah)
{
	struct geo g;
	const int W = pp_screen.w, top = TITLE_H, bottom = LAY.foot.y, M = TEXT_X;
	g.gap = M;
	g.pad = BODY_CW / 2;
	g.box_w = (W - 2 * M - 2 * g.gap) / 3;
	g.tw = g.box_w - 2 * g.pad;
	g.th = g.tw * ah / aw;
	const int name_h = pp_font_body.h, room = bottom - top - 2 * M;
	if (g.pad + g.th + g.pad + name_h + g.pad > room) {
		g.th = room - 3 * g.pad - name_h;
		g.tw = g.th * aw / ah;
		g.box_w = g.tw + 2 * g.pad;
	}
	g.box_h = g.pad + g.th + g.pad + name_h + g.pad;
	int total = 3 * g.box_w + 2 * g.gap;
	g.x0 = (W - total) / 2;
	g.y0 = top + (bottom - top - g.box_h) / 2;
	return g;
}

static void draw_picker(const struct geo *g, struct pic thumbs[N_THEMES], int sel)
{
	pp_fill(0, 0, pp_screen.w, pp_screen.h, COL_BG);
	draw_title("Choose a theme");
	pp_fill(LAY.title.x, LAY.title.y + LAY.title.h - LAY.accent_h, LAY.title.w, LAY.accent_h, accent());
	for (int i = 0; i < N_THEMES; i++) {
		int x = g->x0 + i * (g->box_w + g->gap), y = g->y0;
		if (i == sel) pp_fill(x, y, g->box_w, g->box_h, accent());
		int tx = x + (g->box_w - thumbs[i].w) / 2, ty = y + g->pad;
		if (i != sel) { /* a 1 px edge, so that a dark preview stands off the background */
			pp_fill(tx - 1, ty - 1, thumbs[i].w + 2, thumbs[i].h + 2, COL_THUMB);
		}
		blit(&thumbs[i], tx, ty);
		const char *name = pp_view_name(theme_view[i]);
		int cols = (int)strlen(name), max = (g->box_w - 2 * g->pad) / BODY_CW;
		if (cols > max) cols = max;
		pp_text_fit(&pp_font_body, x + (g->box_w - cols * BODY_CW) / 2, ty + g->th + g->pad, max, name, strlen(name),
		            i == sel ? COL_SELTEXT : COL_TEXT);
	}
	draw_footer("A Select");
}

/* ------------------------------------------------------------------ sizes */

static struct pp_settings g_set;

static void use_size(int w, int h, int tv)
{
	static int opened;
	if (!opened) {
		if (pp_screen_set(w, h) < 0) { fprintf(stderr, "size\n"); exit(1); }
		opened = 1;
	} else if (pp_screen_resize(w, h) < 0) {
		fprintf(stderr, "resize %dx%d refused\n", w, h);
		exit(1);
	}
	pp_ui_resized(tv ? PP_STEP_3 : PP_STEP_1, tv);
}

static void save_thumb(const char *dir, const char *size, const char *theme, const struct pic *t)
{
	char path[600];
	snprintf(path, sizeof path, "%s/thumbs/%s-%s.png", dir, size, theme);
	write_png(path, t->rgb, t->w, t->h);
}

/* The device's three pictures at the picker's size for that device, and its frames. */
static void device(const char *pre, const char *out, const char *size, struct pic thumbs[N_THEMES], struct geo *gout)
{
	int w, h;
	sscanf(size, "%dx%d", &w, &h);
	use_size(w, h, 0);
	struct geo g = geometry(w, h);
	for (int i = 0; i < N_THEMES; i++) {
		struct pic full = load_rgb(pre, size, theme_key[i]);
		thumbs[i] = scale(&full, 0, 0, full.w, full.h, g.tw, g.th);
		free(full.rgb);
		save_thumb(out, size, theme_key[i], &thumbs[i]);
	}
	for (int s = 0; s < N_THEMES; s++) {
		char name[80];
		snprintf(name, sizeof name, "picker-%s-%s", size, theme_key[s]);
		draw_picker(&g, thumbs, s);
		save_screen(out, name);
	}
	printf("  %s: preview %dx%d, box %dx%d at %d,%d\n", size, g.tw, g.th, g.box_w, g.box_h, g.x0, g.y0);
	if (gout) *gout = g;
}

int main(int argc, char **argv)
{
	if (argc < 3) { fprintf(stderr, "usage: mock PREVIEWS_DIR OUT_DIR\n"); return 2; }
	const char *pre = argv[1], *out = argv[2];
	pp_chip_find(); /* the build's chip (PP_HOST_CHIP), as main.c does first */
	pp_settings_defaults(&g_set);
	pp_ui_bind_settings(&g_set);
	ui.theme_known = 1;
	ui.bat.valid = 1;
	ui.bat.percent = 87;
	snprintf(ui.clock, sizeof ui.clock, "12:00");
	char tdir[600];
	snprintf(tdir, sizeof tdir, "%s/thumbs", out);
	mkdir(tdir, 0755);

	struct pic sp[N_THEMES], rg40[N_THEMES], v4[N_THEMES];
	device(pre, out, "720x480", sp, NULL);
	device(pre, out, "640x480", rg40, NULL);
	device(pre, out, "720x540", v4, NULL);

	/* HDMI, A: the device's own pictures (the RG SP's 3:2, the RG40XXH's 4:3) scaled up to the TV's columns. */
	use_size(1280, 720, 1);
	struct pic *dev[2] = { sp, rg40 };
	const char *dev_size[2] = { "720x480", "640x480" };
	for (int d = 0; d < 2; d++) {
		int w, h;
		sscanf(dev_size[d], "%dx%d", &w, &h);
		struct geo g = geometry(w, h);
		struct pic up[N_THEMES];
		for (int i = 0; i < N_THEMES; i++) up[i] = scale(&dev[d][i], 0, 0, dev[d][i].w, dev[d][i].h, g.tw, g.th);
		for (int s = 0; s < N_THEMES; s++) {
			char name[80];
			snprintf(name, sizeof name, "hdmi-a-%s-%s", dev_size[d], theme_key[s]);
			draw_picker(&g, up, s);
			save_screen(out, name);
		}
		printf("  1280x720 from %s: preview %dx%d (x%.2f)\n", dev_size[d], g.tw, g.th, (double)g.tw / dev[d][0].w);
		for (int i = 0; i < N_THEMES; i++) free(up[i].rgb);
	}
	/* HDMI, B: pictures of their own, drawn at 1280x720 (step 3). Art Book Next has no pack at the TV's size and
	 * shows Hangar - List there, so its picture is the RG SP's, cut to 16:9. */
	{
		struct geo g = geometry(1280, 720);
		struct pic tv[N_THEMES];
		for (int i = 0; i < N_THEMES; i++) {
			if (theme_view[i] == VIEW_ARTBOOK) {
				struct pic full = load_rgb(pre, "720x480", theme_key[i]);
				int ch = 720 * 9 / 16;
				tv[i] = scale(&full, 0, (480 - ch) / 2, 720, ch, g.tw, g.th);
				free(full.rgb);
			} else {
				struct pic full = load_rgb(pre, "1280x720", theme_key[i]);
				tv[i] = scale(&full, 0, 0, full.w, full.h, g.tw, g.th);
				free(full.rgb);
			}
			save_thumb(out, "1280x720", theme_key[i], &tv[i]);
		}
		for (int s = 0; s < N_THEMES; s++) {
			char name[80];
			snprintf(name, sizeof name, "hdmi-b-%s", theme_key[s]);
			draw_picker(&g, tv, s);
			save_screen(out, name);
		}
		printf("  1280x720 own: preview %dx%d\n", g.tw, g.th);
	}
	return 0;
}
