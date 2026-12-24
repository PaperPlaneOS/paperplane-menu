/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Flip (flip.h): the stacks' layout against its reference measures (the
 * outer edges of the first three right-hand carts, how many each stack shows), a cart's poses through a move, its
 * drawing (facing front: its face as made; turned: its thickness on the side it turns away from, in its sides'
 * colour), the left stack's mirrored strip, the recess cut from the layers in front of its wall, the downscale, the
 * drawing in parts and at the moving quality; a cart with a profile: its bands at their depths, its side panel, its
 * upright picture, its size for its stacks. */
#include <math.h>

#include <stdlib.h>
#include <string.h>

#include "bands.h"
#include "flip.h"
#include "pp.h"
#include "shelfv.h"
#include "themev2.h"
#include "unit.h"

/* A demo system at a screen: the middle cart's width (the demo's: its box fit, at most 0.38 of the width, times 0.85), its
 * thickness (a share of that width) and the share of a stacked face that shows. */
static void dims(float pic_w, float pic_h, float box_w, float box_h, int screen_w, float depth, float share, struct flip_dim *d)
{
	float s = fminf(fminf(box_w / pic_w, box_h / pic_h), (float)screen_w * 0.38f / pic_w) * 0.85f;
	memset(d, 0, (2 * FLIP_REACH + 1) * sizeof *d);
	for (int k = 0; k < 2 * FLIP_REACH + 1; k++) {
		d[k].w = pic_w * s;
		d[k].thick = pic_w * s * depth;
		d[k].share = share;
	}
}

/* The right stack's outer edges at places 1..3 within a pixel of the demo's, and both stacks' counts. */
static void layout_like_demo(float pic_w, float pic_h, int screen_w, float box_w, float depth, float share, int shown, int e1, int e2,
                             int e3)
{
	struct flip_dim d[2 * FLIP_REACH + 1];
	dims(pic_w, pic_h, box_w, 228, screen_w, depth, share, d);
	struct flip_row r;
	flip_row_solve(&r, screen_w, d);
	CHECK_EQ(r.shown[0], shown);
	CHECK_EQ(r.shown[1], shown);
	const int want[3] = { e1, e2, e3 };
	for (int j = 1; j <= 3; j++) {
		const float x = (float)screen_w / 2 + r.x[FLIP_REACH + j];
		const float edge = flip_outer_x(x, d[0].w, d[0].thick, 0, 1);
		CHECK(fabsf(edge - (float)want[j - 1]) <= 1.0f);
		/* the left stack mirrors it */
		CHECK(fabsf(r.x[FLIP_REACH - j] + r.x[FLIP_REACH + j]) < 0.01f);
	}
	/* the last shown cart's outer edge FLIP_MARGIN from the screen's edge when the whole stack fits */
	if (shown == FLIP_COUNT) {
		const float x = (float)screen_w / 2 + r.x[FLIP_REACH + FLIP_COUNT];
		CHECK(fabsf(flip_outer_x(x, d[0].w, d[0].thick, 0, 1) - ((float)screen_w - FLIP_MARGIN)) < 0.05f);
	}
}

void test_flip_layout(void)
{
	/* 720x480 (box 390 x 228): GBA, N64, Game Boy, the folder (nearly half of each box shows: two a side) */
	layout_like_demo(360, 211, 720, 390, 7.5f / 57 * 0.461f, 0.1f, 4, 570, 618, 666);
	layout_like_demo(416, 280, 720, 390, 19.0f / 116 * 0.8f, 0.1f, 4, 580, 625, 669);
	layout_like_demo(303, 340, 720, 390, 8.5f / 57 * 0.729f, 0.1f, 4, 522, 586, 650);
	layout_like_demo(380, 318, 720, 390, 0.3f, 0.45f, 2, 601, 674, 747);
	/* 640x480 (box 345 x 228) */
	layout_like_demo(360, 211, 640, 345, 7.5f / 57 * 0.461f, 0.1f, 4, 507, 549, 592);
	layout_like_demo(303, 340, 640, 345, 8.5f / 57 * 0.729f, 0.1f, 4, 482, 532, 583);
	layout_like_demo(380, 318, 640, 345, 0.3f, 0.45f, 2, 536, 601, 666);
	/* A folder in front of games: the games behind it still each show their share (each spacing its own pair). */
	struct flip_dim d[2 * FLIP_REACH + 1];
	dims(360, 211, 390, 228, 720, 7.5f / 57 * 0.461f, 0.1f, d);
	d[FLIP_REACH + 1].thick = d[FLIP_REACH + 1].w * 0.3f;
	struct flip_row r;
	flip_row_solve(&r, 720, d);
	CHECK_EQ(r.shown[1], FLIP_COUNT);
	CHECK(r.x[FLIP_REACH + 2] - r.x[FLIP_REACH + 1] > r.x[FLIP_REACH + 3] - r.x[FLIP_REACH + 2]);
}

void test_flip_poses(void)
{
	struct flip_dim d[2 * FLIP_REACH + 1];
	dims(360, 211, 390, 228, 720, 0.06f, 0.1f, d);
	struct flip_row a, b;
	flip_row_solve(&a, 720, d);
	b = a;
	struct flip_pose p;
	/* at rest: the middle faces front at its size, the first side cart turned and smaller, dimmed */
	flip_pose_at(&a, &b, 0, 0, 720, 200, &p);
	CHECK(p.x == 360 && p.y == 200 && p.turn == 0 && p.scale == 1 && p.dim == 0 && p.vis == 1);
	flip_pose_at(&a, &b, 0, 1, 720, 200, &p);
	CHECK(fabsf(p.turn + FLIP_ANGLE_DEG * 3.14159265f / 180) < 1e-4f && fabsf(p.scale - FLIP_SIDE) < 1e-6f);
	CHECK(fabsf(p.dim - FLIP_DIM) < 1e-6f && fabsf(p.x - (360 + a.x[FLIP_REACH + 1])) < 1e-3f);
	flip_pose_at(&a, &b, 0, -3, 720, 200, &p);
	CHECK(p.turn > 0 && fabsf(p.dim - (FLIP_DIM + 2 * FLIP_DIM_STEP)) < 1e-6f);
	/* the carts past the stacks are not shown; the one coming in fades in with the move */
	flip_pose_at(&a, &b, 0, FLIP_COUNT + 1, 720, 200, &p);
	CHECK(p.vis == 0);
	flip_pose_at(&a, &b, 0.25f, FLIP_COUNT + 1, 720, 200, &p);
	CHECK(fabsf(p.vis - 0.25f) < 1e-6f);
	/* half way: the next cart half turned out of the right stack, the old one half into the left stack */
	flip_pose_at(&a, &b, 0.5f, 1, 720, 200, &p);
	CHECK(fabsf(p.turn + FLIP_ANGLE_DEG * 3.14159265f / 360) < 1e-4f && fabsf(p.scale - (1 + FLIP_SIDE) / 2) < 1e-6f);
	CHECK(fabsf(p.x - (360 + a.x[FLIP_REACH + 1] / 2)) < 1e-3f);
	flip_pose_at(&a, &b, 0.5f, 0, 720, 200, &p);
	CHECK(p.turn > 0 && fabsf(p.x - (360 + b.x[FLIP_REACH - 1] / 2)) < 1e-3f);
}

/* An opaque face of w x h: a body colour, a label of another colour in the middle. */
static struct pp_img face_of(int w, int h, uint32_t body, uint32_t label)
{
	struct pp_img p;
	memset(&p, 0, sizeof p);
	p.w = w, p.h = h, p.opaque = 1;
	p.px = malloc((size_t)w * h * 4);
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++)
			p.px[y * w + x] = 0xFF000000u | (x >= w / 4 && x < 3 * w / 4 && y >= h / 4 && y < 3 * h / 4 ? label : body);
	return p;
}

void test_flip_draw(void)
{
	enum { W = 200, H = 120 };
	pp_px *fb = malloc(W * H * sizeof *fb);
	struct pp_img face = face_of(60, 40, 0x406080, 0xE0C020);
	const uint32_t body[2] = { flip_edge_colour(&face, -1), flip_edge_colour(&face, 1) };
	CHECK_EQ(body[0], 0x406080);
	CHECK_EQ(body[1], 0x406080);
	struct flip_cart c;
	CHECK_EQ(flip_cart_make(&c, &face, 6, SHF_EDGE_FLAT, body, NULL, 0, 0, 0, 0, 0), 0);
	CHECK(!face.px && c.face.px && c.layers == 8); /* taken over; a layer every 0.8 px */
	struct flip_target t = { fb, W, H, W, 0, 0, W, H, 0 };
	/* Facing front at its own size: the face as made, in its place. */
	for (int i = 0; i < W * H; i++) fb[i] = 0x101010;
	struct flip_pose p = { 100, 60, 0, 1, 0, 1 };
	flip_draw(&c, &p, &t, 0, 2);
	int same = 1;
	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++) {
			const int in = x >= 70 && x < 130 && y >= 40 && y < 80;
			const uint32_t want = in ? c.face.px[(y - 40) * 60 + (x - 70)] & 0xFFFFFF : 0x101010;
			same &= fb[y * W + x] == want;
		}
	CHECK(same);
	/* Turned into the right stack: its right side shows past its face, in its sides' colour, darker when dimmed. */
	for (int i = 0; i < W * H; i++) fb[i] = 0x101010;
	struct flip_pose q = { 100, 60, -FLIP_ANGLE_DEG * 3.14159265f / 180, FLIP_SIDE, 0, 1 };
	flip_draw(&c, &q, &t, 0, 2);
	int right = 0, left = 0;
	for (int x = 0; x < W; x++) {
		if (fb[60 * W + x] == 0x406080) right = x; /* the last body-coloured pixel on the middle row */
		if (!left && fb[60 * W + x] != 0x101010) left = x;
	}
	const float face_right = 100 + flip_outer_x(0, 60, 0, 0, 1); /* the face's own corner */
	CHECK(right > face_right + 1);
	CHECK(left > 100 - 60 * FLIP_SIDE / 2 - 1);
	/* the stack picture is that drawing: its pixels where the turned cart covers the screen whole */
	struct pp_img rest;
	int ox, oy;
	CHECK_EQ(flip_render_rest(&c, 0, 1, &rest, &ox, &oy), 0);
	CHECK(ox < 0 && oy < 0 && rest.w > 0 && rest.h > 0);
	int match = 0, whole = 0;
	for (int y = 0; y < rest.h; y++)
		for (int x = 0; x < rest.w; x++) {
			const uint32_t r = rest.px[y * rest.w + x];
			if ((r >> 24) != 255) continue;
			whole++;
			match += (r & 0xFFFFFF) == fb[(60 + oy + y) * W + 100 + ox + x];
		}
	CHECK(whole > 0 && match == whole);
	/* the left stack's picture is the right one's mirror (a face alike both sides) */
	struct pp_img lrest;
	int lx, ly;
	CHECK_EQ(flip_render_rest(&c, 1, 1, &lrest, &lx, &ly), 0);
	CHECK(lrest.w == rest.w && lrest.h == rest.h && ly == oy);
	int mirrored = 0, opaque = 0;
	for (int y = 0; y < rest.h; y++)
		for (int x = 0; x < rest.w; x++) {
			const uint32_t a = rest.px[y * rest.w + x], b = lrest.px[y * rest.w + (rest.w - 1 - x)];
			if ((a >> 24) == 255) opaque++, mirrored += (a == b);
		}
	CHECK(opaque > 0 && mirrored * 100 >= opaque * 97); /* the pixel grid's half-pixel shift aside */
	/* dimmed by FLIP_DIM: the side's colour darker */
	for (int i = 0; i < W * H; i++) fb[i] = 0x101010;
	q.dim = FLIP_DIM;
	flip_draw(&c, &q, &t, 0, 2);
	CHECK_EQ(fb[60 * W + right], 0x304860);
	pp_img_free(&rest);
	pp_img_free(&lrest);
	flip_cart_free(&c);
	free(fb);
}

void test_flip_mirror_recess(void)
{
	/* A face lit on its left edge (a light strip): the left stack's face has its right strip there instead, mirrored. */
	struct pp_img face = face_of(50, 40, 0x505050, 0x505050);
	for (int y = 0; y < 40; y++) {
		face.px[y * 50 + 0] = 0xFFF0F0F0;
		face.px[y * 50 + 49] = 0xFF202020;
	}
	const uint32_t body[2] = { 0x505050, 0x505050 };
	struct flip_cart c;
	/* the recess: below the line from (0, 30) to (5, 32) at each side, the wall at half the thickness */
	CHECK_EQ(flip_cart_make(&c, &face, 8, SHF_EDGE_BAND, body, NULL, 7, 30, 5, 32, 0.5f), 0);
	CHECK_EQ(c.wall, 5);
	CHECK_EQ(c.face_left.px[10 * 50 + 0], 0xFF202020); /* the right edge's pixel, mirrored */
	CHECK_EQ(c.face_left.px[10 * 50 + 49], 0xFF202020);
	CHECK_EQ(c.face_left.px[38 * 50 + 0], 0xFFF0F0F0); /* the recess keeps the drawn panel */
	CHECK_EQ(c.face.px[10 * 50 + 0], 0xFFF0F0F0);     /* the middle keeps the face as drawn */
	/* the layers in front of the wall have the recess cut out: column 0 ends above row 30, column 25 does not */
	CHECK_EQ(c.runs[1][2 * c.run_at[1][0] + 1], 30);
	CHECK_EQ(c.runs[1][2 * c.run_at[1][25] + 1], 40);
	CHECK_EQ(c.runs[0][2 * c.run_at[0][0] + 1], 40);
	flip_cart_free(&c);
}

void test_flip_scale(void)
{
	/* 4 x 2 to 2 x 1: each target pixel the average of the four it covers; opaque stays opaque */
	struct pp_img src;
	memset(&src, 0, sizeof src);
	src.w = 4, src.h = 2, src.opaque = 1;
	uint32_t px[8] = { 0xFF000000, 0xFF0000FF, 0xFFFF0000, 0xFFFF0000, 0xFF000000, 0xFF0000FF, 0xFF00FF00, 0xFF00FF00 };
	src.px = px;
	struct pp_img d;
	CHECK_EQ(flip_scale_down(&src, 2, 1, &d), 0);
	CHECK_EQ(d.px[0], 0xFF000080);
	CHECK_EQ(d.px[1], 0xFF808000);
	CHECK(d.opaque && d.span[0] == 0 && d.span[1] == 2);
	pp_img_free(&d);
	/* a third: weights by the area each source pixel covers (3 -> 2: two thirds and one third) */
	uint32_t row[3] = { 0xFF000000, 0xFF0000F0, 0xFF000000 };
	src.w = 3, src.h = 1, src.px = row;
	CHECK_EQ(flip_scale_down(&src, 2, 1, &d), 0);
	CHECK((d.px[0] & 0xFF) >= 0x50 && (d.px[0] & 0xFF) <= 0x51);
	CHECK((d.px[1] & 0xFF) >= 0x50 && (d.px[1] & 0xFF) <= 0x51);
	pp_img_free(&d);
	CHECK_EQ(flip_scale_down(&src, 4, 1, &d), -1); /* down only */
	/* row colours: the first opaque pixels in from each edge */
	uint32_t pic[2 * 6] = { 0, 0xFF102030, 0xFF102030, 0xFF405060, 0xFF708090, 0, 0, 0, 0xFFA0B0C0, 0xFFA0B0C0, 0, 0 };
	struct pp_img p = { 6, 2, pic, NULL, 0, NULL };
	uint32_t out[2];
	flip_row_colours(&p, -1, out, 2);
	CHECK_EQ(out[0], 0x344454); /* (102030 x 2 + 405060 + 708090) / 4 */
	CHECK_EQ(out[1], 0xA0B0C0);
	flip_row_colours(&p, 1, out, 2);
	CHECK_EQ(out[0], 0x344454);
}

static int g_part_runs[64];
static void count_part(void *arg, int part)
{
	(void)arg;
	__atomic_fetch_add(&g_part_runs[part], 1, __ATOMIC_RELAXED);
}

/* Drawing in parts (bands.h): every part runs once a call, however many threads; a turned cart drawn a share of the
 * columns at a time is the same bytes as drawn in one go. The moving quality (FLIP_Q_MOVING) differs from the full one
 * by little, and only where the cart is. */
void test_flip_parts(void)
{
	for (int round = 0; round < 50; round++) {
		memset(g_part_runs, 0, sizeof g_part_runs);
		bands_run(count_part, NULL, 1 + round % 40);
		int once = 1;
		for (int i = 0; i < 64; i++) once &= g_part_runs[i] == (i < 1 + round % 40);
		CHECK(once);
	}
	enum { W = 240, H = 140 };
	pp_px *a = malloc(W * H * sizeof *a), *b = malloc(W * H * sizeof *b);
	struct pp_img face = face_of(80, 60, 0x406080, 0xE0C020);
	const uint32_t body[2] = { 0x406080, 0x406080 };
	struct flip_cart c;
	CHECK_EQ(flip_cart_make(&c, &face, 14, SHF_EDGE_ROUND, body, NULL, 0, 0, 0, 0, 0), 0);
	for (int k = 0; k < 4; k++) {
		const float turn = (k - 1.5f) * 0.4f;
		struct flip_pose p = { 120, 70, turn, 0.8f, 0.1f, 1 };
		for (int i = 0; i < W * H; i++) a[i] = b[i] = 0x203040;
		struct flip_target whole = { a, W, H, W, 0, 0, W, H, 0 };
		flip_draw(&c, &p, &whole, k == 3 ? 200 : 0, 2);
		for (int x0 = 0; x0 < W; x0 += 17) {
			struct flip_target part = { b, W, H, W, x0, 0, x0 + 17 < W ? x0 + 17 : W, H, 0 };
			flip_draw(&c, &p, &part, k == 3 ? 200 : 0, 2);
		}
		CHECK(!memcmp(a, b, W * H * sizeof *a));
		for (int i = 0; i < W * H; i++) b[i] = 0x203040;
		struct flip_target moving = { b, W, H, W, 0, 0, W, H, 0 };
		flip_draw(&c, &p, &moving, k == 3 ? 200 : 0, FLIP_Q_MOVING);
		int far = 0;
		for (int i = 0; i < W * H; i++)
			for (int s = 0; s < 24; s += 8) {
				const int d = (int)((a[i] >> s) & 255) - (int)((b[i] >> s) & 255);
				far += d > 48 || d < -48;
			}
		CHECK(far < W * H / 200); /* a few edge pixels at most */
	}
	flip_cart_free(&c);
	free(a);
	free(b);
}

/* A cabinet: marquee, its underside, the screen leaning back, the panel coming forward, its front, the body under it. */
static const int32_t CABINET[] = { 0, 190000, 226300, 190000, 274400, 280000, 742800, 250000, 900900, 0, 963400, 0, 963400, 100000, 1000000, 100000 };
#define CABINET_POINTS 8
#define CABINET_SIDE 0x606000u

/* A cart 160 x 200 with that profile, 0.6 deep: a grey face, a red mark across the marquee and a green one across the
 * panel's front, each 8 px wide with its middle at column 40; a blue 16 x 16 square as its upright picture, its foot on
 * the panel's top. */
static void cabinet(struct flip_cart *c, struct flip_solid *s)
{
	struct pp_img face = face_of(160, 200, 0x808080, 0x808080), up = face_of(16, 16, 0x0000FF, 0x0000FF);
	for (int y = 0; y < 200; y++)
		for (int x = 36; x < 44; x++)
			if (y >= 10 && y < 40) face.px[y * 160 + x] = 0xFFFF0000u;
			else if (y >= 182 && y < 191) face.px[y * 160 + x] = 0xFF00FF00u;
	const uint32_t body[2] = { 0, 0 };
	CHECK_EQ(flip_cart_make(c, &face, 0, SHF_EDGE_FLAT, body, NULL, 0, 0, 0, 0, 0), 0);
	CHECK_EQ(flip_solid_make(s, 160, 200, CABINET, CABINET_POINTS, 0.6f, CABINET_SIDE, &up, 100, 150), 0);
	c->solid = s;
}

/* Where a point of the cabinet's face (from its middle, px) at a depth lands across the screen. */
static float lands(float u, float depth, const struct flip_pose *p)
{
	const float eye = 4 * 160, x = u * (1 + depth / eye) * p->scale, z = -depth * p->scale;
	return p->x + (x * cosf(p->turn) + z * sinf(p->turn)) * eye / (eye - (z * cosf(p->turn) - x * sinf(p->turn)));
}

/* The middle and the width of the pixels nearer to colour rgb than half way, on the rows it is found on. */
static float mark(const pp_px *fb, int w, int h, uint32_t rgb, float *wide, int *tall)
{
	int x0 = w, x1 = 0, y0 = h, y1 = 0;
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			int far = 0;
			for (int b = 0; b < 24; b += 8) far = (int)fmaxf((float)far, (float)abs((int)(fb[y * w + x] >> b & 255) - (int)(rgb >> b & 255)));
			if (far > 80) continue;
			x0 = x < x0 ? x : x0, x1 = x + 1 > x1 ? x + 1 : x1, y0 = y < y0 ? y : y0, y1 = y + 1 > y1 ? y + 1 : y1;
		}
	*wide = (float)(x1 - x0), *tall = y1 - y0;
	return (float)(x0 + x1) / 2;
}

void test_flip_profile(void)
{
	enum { W = 320, H = 260 };
	pp_px *fb = malloc(W * H * sizeof *fb), *parts = malloc(W * H * sizeof *parts);
	struct flip_cart c;
	struct flip_solid s;
	struct flip_target t = { fb, W, H, W, 0, 0, W, H, 0 };
	cabinet(&c, &s);
	/* Facing front it is its face, with the upright picture where it was given. */
	struct pp_img front;
	CHECK_EQ(flip_front(&c, &front), 0);
	CHECK_EQ(front.px[158 * 160 + 108], 0xFF0000FFu);
	CHECK_EQ(c.face.px[158 * 160 + 108], 0xFF808080u);
	for (int i = 0; i < W * H; i++) fb[i] = 0x101010;
	struct flip_pose p = { 160, 130, 0, 1, 0, 1 };
	flip_draw(&c, &p, &t, 0, 2);
	int off = 0;
	for (int y = 0; y < 200; y++)
		for (int x = 0; x < 160; x++)
			for (int b = 0; b < 24; b += 8)
				off += abs((int)(fb[(y + 30) * W + x + 80] >> b & 255) - (int)(front.px[y * 160 + x] >> b & 255)) > 2;
	CHECK_EQ(off, 0);
	pp_img_free(&front);
	/* Turned: the marquee's mark and the panel's, one above the other on the face, part as far as their depths say; the side
	 * panel shows on the side turned to the viewer; the upright picture keeps its shape. */
	for (int k = 0; k < 4; k++) {
		const float turn = (k < 2 ? 1.0f : -1.0f) * (k & 1 ? 30 : 60) * 3.14159265f / 180;
		for (int i = 0; i < W * H; i++) fb[i] = 0x101010;
		struct flip_pose q = { 160, 130, turn, 0.65f, 0, 1 };
		flip_draw(&c, &q, &t, 0, 2);
		float wide;
		int tall;
		CHECK(fabsf(mark(fb, W, H, 0xFF0000, &wide, &tall) - lands(-40, 0.19f * 160, &q)) <= 1.0f);
		CHECK(fabsf(mark(fb, W, H, 0x00FF00, &wide, &tall) - lands(-40, 0, &q)) <= 1.0f);
		mark(fb, W, H, 0x0000FF, &wide, &tall);
		CHECK(fabsf(wide - (float)tall) <= 1 && tall >= 9);
		const float near = turn > 0 ? -80 : 80, x = (lands(near, 0, &q) + lands(near / (1 + 0.6f / 4), 0.6f * 160, &q)) / 2;
		const uint32_t side = fb[130 * W + (int)x], other = fb[130 * W + (int)lands(-near, 0.28f * 160, &q) + (turn > 0 ? 3 : -4)];
		CHECK((side >> 16) > 0x48 && (side >> 8 & 255) > 0x48 && (side & 255) < 0x10);
		CHECK_EQ(other, 0x101010);
		/* in shares of the columns: the same bytes */
		for (int i = 0; i < W * H; i++) parts[i] = 0x101010;
		for (int x0 = 0; x0 < W; x0 += 23) {
			struct flip_target part = { parts, W, H, W, x0, 0, x0 + 23 < W ? x0 + 23 : W, H, 0 };
			flip_draw(&c, &q, &part, 0, 2);
		}
		CHECK(!memcmp(fb, parts, W * H * sizeof *fb));
		/* all of it is within the box flip_bounds gives */
		int bx, by, bw, bh, outside = 0;
		flip_bounds(&c, turn, 0.65f, &bx, &by, &bw, &bh);
		for (int y = 0; y < H; y++)
			for (int x1 = 0; x1 < W; x1++)
				outside += fb[y * W + x1] != 0x101010 && (x1 < 160 + bx || x1 >= 160 + bx + bw || y < 130 + by || y >= 130 + by + bh);
		CHECK_EQ(outside, 0);
	}
	flip_cart_free(&c);
	flip_solid_free(&s);
	free(fb);
	free(parts);
}

/* A cart with a profile is as wide as asked where its stacks show as many then as they would a little smaller, else the
 * widest that shows one more; never under FLIP_FIT_MIN of what was asked. */
void test_flip_fit(void)
{
	CHECK_EQ(flip_fit_w(640, 175, 0.6f, 0.45f), 175);
	CHECK_EQ(flip_fit_w(720, 175, 0.6f, 0.45f), 175);
	CHECK_EQ(flip_fit_w(1024, 300, 0.6f, 0.45f), 300);
	const int asked[2] = { 221, 307 }, shows[2] = { 2, 1 };
	for (int i = 0; i < 2; i++) {
		const int w = flip_fit_w(720, asked[i], 0.6f, 0.45f);
		CHECK(w < asked[i] && (float)w >= (float)asked[i] * FLIP_FIT_MIN);
		for (int more = 0; more < 2; more++) { /* it shows that many; a pixel wider, one fewer (the solver keeps at least one) */
			struct flip_dim d[2 * FLIP_REACH + 1];
			struct flip_row r;
			const float f = (float)(w + more);
			for (int k = 0; k <= 2 * FLIP_REACH; k++) d[k] = (struct flip_dim){ f, f * 0.6f, 0.45f, f * FLIP_EYE };
			flip_row_solve(&r, 720, d);
			const float edge = flip_outer_x(360 + r.x[FLIP_REACH + shows[i]], f, f * 0.6f, f * FLIP_EYE, 1);
			CHECK_EQ(edge <= 720 - FLIP_MARGIN, !more);
			if (!more) CHECK_EQ(r.shown[1], shows[i]);
		}
	}
}
