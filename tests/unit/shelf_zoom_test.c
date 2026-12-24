/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The Shelf's opening zoom's frames (shelf_zoom.h): the first frame the home with its icon at its place, the end frame
 * the Shelf's screen with the labelled cart at its rest place (with the side carts: their screen), pixel for pixel; a
 * frame part way changes only what it says. The exit's frames are the same frames backwards: its end frame is the
 * first one, the home. */
#include "draw.h"
#include "pp.h"
#include "homelabel.h"
#include "shelf_zoom.h"
#include "shelfv.h"
#include "unit.h"

/* An opaque picture of w x h in one colour (premultiplied: alpha 255). */
static struct pp_img solid(int w, int h, uint32_t rgb)
{
	struct pp_img p;
	memset(&p, 0, sizeof p);
	p.w = w, p.h = h;
	p.px = malloc((size_t)w * (size_t)h * 4);
	for (int i = 0; i < w * h; i++) p.px[i] = 0xFF000000u | rgb;
	p.opaque = 1;
	return p;
}

void test_shelf_zoom(void)
{
	const struct pp_screen keep = pp_screen;
	pp_px *const keep_frame = pp_frame;
	pp_screen.w = 64, pp_screen.h = 48;
	const size_t n = 64 * 48;
	pp_px *a = malloc(n * sizeof *a), *b = malloc(n * sizeof *b), *frame = malloc(n * sizeof *frame), *want = malloc(n * sizeof *want);
	for (size_t i = 0; i < n; i++) {
		a[i] = 0x202020;
		b[i] = 0x202020;
	}
	for (int x = 0; x < 64; x++) b[2 * 64 + x] = 0x00FF00; /* the Shelf's title bar row: the only difference */
	struct pp_img icon = solid(8, 6, 0xFF0000), label = solid(16, 12, 0x0000FF);
	struct shelf_zoom z;
	memset(&z, 0, sizeof z);
	z.a = a, z.b = b;
	z.icon = &icon, z.ix = 4, z.iy = 30;
	z.rx = 24, z.ry = 10, z.rw = 16, z.rh = 12;
	z.label = &label, z.lx = 24, z.ly = 10;
	z.px0 = 4, z.py0 = 30, z.px1 = 12, z.py1 = 36;
	z.whole = 1;
	CHECK_EQ(shelf_zoom_diff(&z), 0);
	CHECK_EQ(z.y0, 2);
	CHECK_EQ(z.y1, 3);
	CHECK_EQ(z.lo[2], 0);
	CHECK_EQ(z.hi[2], 64);
	CHECK_EQ(z.lo[3], z.hi[3]);
	pp_frame = frame;
	/* The first frame: the home, the icon where it was. */
	for (size_t i = 0; i < n; i++) frame[i] = 0x777777; /* whatever was on screen: every row is drawn */
	int x, y, w, h;
	CHECK_EQ(shelf_zoom_draw(&z, 0, 0, 0, 256, 0, &x, &y, &w, &h), 1);
	memcpy(want, a, n * sizeof *want);
	for (int r = 30; r < 36; r++)
		for (int c = 4; c < 12; c++) want[r * 64 + c] = 0xFF0000;
	CHECK(!memcmp(frame, want, n * sizeof *frame));
	CHECK_EQ(x, 0);
	CHECK_EQ(y, 0);
	CHECK_EQ(w, 64);
	CHECK_EQ(h, 48);
	/* Part way: the cross-fade's row and the sprite's rectangles (the last and this one) only. */
	CHECK_EQ(shelf_zoom_draw(&z, 0.5f, 128, 0, 128, 0, &x, &y, &w, &h), 1);
	CHECK_EQ(y, 2);
	CHECK_EQ(y + h, 36);
	CHECK_EQ(frame[2 * 64 + 40], 0x108F10);       /* the title row half way between 0x202020 and 0x00FF00 */
	CHECK_EQ(frame[45 * 64 + 60], 0x202020);       /* untouched */
	/* The end: the Shelf's screen with the labelled cart at its rest place, and where the icon was put back. */
	CHECK_EQ(shelf_zoom_draw(&z, 1, 256, 0, 0, 256, &x, &y, &w, &h), 1);
	memcpy(want, b, n * sizeof *want);
	for (int r = 10; r < 22; r++)
		for (int c = 24; c < 40; c++) want[r * 64 + c] = 0x0000FF;
	CHECK(!memcmp(frame, want, n * sizeof *frame));
	/* The side carts: s is b with a side cart (and one more title pixel, a row a and b differ in). Part way they are
	 * mixed into b by their share, under the cross-fade; at the end the frame is s with the labelled cart. */
	pp_px *sc = malloc(n * sizeof *sc);
	memcpy(sc, b, n * sizeof *sc);
	for (int r = 26; r < 40; r++)
		for (int c = 46; c < 58; c++) sc[r * 64 + c] = 0xFFFFFF;
	sc[2 * 64 + 50] = 0x0000FF;
	z.s = sc;
	CHECK_EQ(shelf_zoom_side_diff(&z), 0);
	CHECK_EQ(z.sy0, 2);
	CHECK_EQ(z.sy1, 40);
	CHECK_EQ(z.slo[30], 46);
	CHECK_EQ(z.shi[30], 58);
	CHECK_EQ(z.slo[20], z.shi[20]);
	CHECK_EQ(shelf_zoom_draw(&z, 0.5f, 128, 128, 0, 256, &x, &y, &w, &h), 1);
	CHECK(y <= 26 && y + h >= 40 && x <= 46 && x + w >= 58); /* the side cart's rows are drawn */
	CHECK_EQ(frame[30 * 64 + 50], 0x575757);       /* b and s half and half (0x8F8F8F), then half way from a */
	CHECK_EQ(frame[2 * 64 + 50], 0x104F4F);        /* the title row: b and s half and half, then half way from a */
	CHECK_EQ(frame[2 * 64 + 40], 0x108F10);        /* the rest of the row as without the side carts */
	CHECK_EQ(shelf_zoom_draw(&z, 1, 256, 256, 0, 256, &x, &y, &w, &h), 1);
	memcpy(want, sc, n * sizeof *want);
	for (int r = 10; r < 22; r++)
		for (int c = 24; c < 40; c++) want[r * 64 + c] = 0x0000FF;
	CHECK(!memcmp(frame, want, n * sizeof *frame));
	/* The exit: backwards, the side carts gone, to the first frame again (the home with its icon). */
	CHECK_EQ(shelf_zoom_draw(&z, 0.5f, 128, 0, 128, 256, &x, &y, &w, &h), 1);
	CHECK_EQ(frame[30 * 64 + 50], 0x202020);       /* the side cart's rows drawn again without it */
	CHECK_EQ(shelf_zoom_draw(&z, 0, 0, 0, 256, 256, &x, &y, &w, &h), 1);
	memcpy(want, a, n * sizeof *want);
	for (int r = 30; r < 36; r++)
		for (int c = 4; c < 12; c++) want[r * 64 + c] = 0xFF0000;
	CHECK(!memcmp(frame, want, n * sizeof *frame));
	free(sc);
	shelf_zoom_free(&z);
	pp_img_free(&icon);
	pp_img_free(&label);
	free(a), free(b), free(frame), free(want);
	pp_screen = keep;
	pp_frame = keep_frame;
}

/* A home cart with its game's label (homelabel.h): the frame, the cover in its window, the overlay over it, fitted into
 * each icon size, centred; a bare disc: the cover itself. */
void test_home_label(void)
{
	struct pp_img frame = solid(40, 20, 0x404040), cover = solid(20, 10, 0x0000FF), over;
	memset(&over, 0, sizeof over);
	over.w = 40, over.h = 20;
	over.px = calloc(40 * 20, 4);
	over.px[5 * 40 + 15] = 0xFFFF0000u; /* one opaque red pixel over the window */
	struct hl_parts p;
	memset(&p, 0, sizeof p);
	p.frame = &frame, p.overlay = &over;
	p.win_x = 10, p.win_y = 5, p.win_w = 20, p.win_h = 10;
	p.w = 40, p.h = 30, p.sel_w = 20, p.sel_h = 10;
	struct pp_img small, big;
	CHECK_EQ(hl_compose(&p, &cover, SHF_FIT_FILL, SHF_ANCHOR_TOP, &small, &big), 0);
	CHECK_EQ(small.w, 40);
	CHECK_EQ(small.h, 30);
	CHECK_EQ(small.px[0], 0);                               /* above the cart: clear (fitted 40x20, centred in 30) */
	CHECK_EQ(small.px[5 * 40 + 0], 0xFF404040u);            /* the frame */
	CHECK_EQ(small.px[(5 + 7) * 40 + 20], 0xFF0000FFu);     /* the cover in the window */
	CHECK_EQ(small.px[(5 + 5) * 40 + 15], 0xFFFF0000u);     /* the overlay over it */
	CHECK_EQ(small.span[2 * 0], small.span[2 * 0 + 1]);     /* a clear row: no span */
	CHECK_EQ(big.w, 20);
	CHECK_EQ(big.h, 10);
	CHECK_EQ(big.px[5 * 20 + 10], 0xFF0000FFu);             /* half size: the window's middle still the cover */
	pp_img_free(&small), pp_img_free(&big);
	/* No cover: the frame's own window; the upright picture over everything. */
	struct pp_img up = solid(4, 4, 0x00FF00);
	p.upright = &up, p.up_x = 2, p.up_y = 3;
	CHECK_EQ(hl_compose(&p, NULL, SHF_FIT_FILL, SHF_ANCHOR_TOP, &small, &big), 0);
	CHECK_EQ(small.px[(5 + 7) * 40 + 20], 0xFF404040u);
	CHECK_EQ(small.px[(5 + 3) * 40 + 2], 0xFF00FF00u);
	CHECK_EQ(small.px[(5 + 7) * 40 + 2], 0xFF404040u);
	pp_img_free(&small), pp_img_free(&big), pp_img_free(&up);
	/* A bare disc (natural): the cover at its own shape, fitted. */
	memset(&p, 0, sizeof p);
	p.natural = 1;
	p.win_w = 30, p.win_h = 10;
	p.w = 20, p.h = 20, p.sel_w = 20, p.sel_h = 20;
	CHECK_EQ(hl_compose(&p, &cover, SHF_FIT_NATURAL, SHF_ANCHOR_CENTRE, &small, &big), 0);
	CHECK_EQ(small.px[10 * 20 + 10], 0xFF0000FFu);
	CHECK_EQ(small.px[0], 0);
	pp_img_free(&small), pp_img_free(&big);
	pp_img_free(&frame), pp_img_free(&cover), pp_img_free(&over);
}
