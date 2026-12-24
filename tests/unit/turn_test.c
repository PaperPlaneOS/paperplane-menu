/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The turned copy against turn.h's geometry, pixel by pixel: both turns, C and NEON, every format. */
#include "display.h"
#include "turn.h"
#include "unit.h"

void test_turn_for(void)
{
	CHECK_EQ(pp_turn_for(480, 640, PP_ORIENTATION_LEFT_UP), 270);
	CHECK_EQ(pp_turn_for(480, 640, PP_ORIENTATION_RIGHT_UP), 90);
	CHECK_EQ(pp_turn_for(480, 640, "Normal"), 0);
	CHECK_EQ(pp_turn_for(480, 640, "Upside Down"), 0); /* a half turn is rot180's */
	CHECK_EQ(pp_turn_for(480, 640, ""), 0);
	CHECK_EQ(pp_turn_for(480, 640, NULL), 0);
	/* Landscape and square panels are never turned, whatever the property says. */
	CHECK_EQ(pp_turn_for(640, 480, PP_ORIENTATION_LEFT_UP), 0);
	CHECK_EQ(pp_turn_for(720, 720, PP_ORIENTATION_RIGHT_UP), 0);
}

static pp_px expect(const pp_px *frame, int W, int H, int turn, int xm, int ym)
{
	int X = turn == 270 ? W - 1 - ym : ym;
	int Y = turn == 270 ? xm : H - 1 - xm;
	return frame[(size_t)Y * W + X];
}

/* Every memory pixel: the rectangle's turned pixels where it covers them, the fill elsewhere. */
static int mem_ok(const uint8_t *mem, size_t stride, enum pp_fmt fmt, const pp_px *frame, int W, int H, int turn,
                  int x0, int y0, int x1, int y1, uint32_t alpha, uint32_t fill)
{
	for (int ym = 0; ym < W; ym++)
		for (int xm = 0; xm < H; xm++) {
			int X = turn == 270 ? W - 1 - ym : ym, Y = turn == 270 ? xm : H - 1 - xm;
			int in = X >= x0 && X < x1 && Y >= y0 && Y < y1;
			pp_px p = expect(frame, W, H, turn, xm, ym);
			uint32_t got, want;
			if (fmt == PP_FMT_RGB565) {
				got = ((const uint16_t *)(mem + (size_t)ym * stride))[xm];
				want = in ? (uint16_t)(((p >> 8) & 0xF800) | ((p >> 5) & 0x07E0) | ((p >> 3) & 0x001F)) : (fill & 0xFFFF);
			} else {
				got = ((const uint32_t *)(mem + (size_t)ym * stride))[xm];
				uint32_t q = fmt == PP_FMT_XBGR8888 ? (p & 0xFF00u) | ((p & 0xFFu) << 16) | ((p >> 16) & 0xFFu) : p;
				want = in ? q | alpha : fill;
			}
			if (got != want) {
				fprintf(stderr, "turn %d fmt %d %dx%d rect %d,%d-%d,%d: memory (%d,%d) is %08x, want %08x\n", turn,
				        (int)fmt, W, H, x0, y0, x1, y1, xm, ym, got, want);
				return 0;
			}
		}
	return 1;
}

static void one(int W, int H, int turn, enum pp_fmt fmt, int neon, int x0, int y0, int x1, int y1)
{
	const uint32_t alpha = 0xFF000000u, fill = 0xA5A5A5A5u;
	int bpp = fmt == PP_FMT_RGB565 ? 2 : 4;
	size_t stride = (size_t)H * (size_t)bpp + 12; /* a pitch can have padding */
	pp_px *frame = malloc((size_t)W * (size_t)H * sizeof *frame);
	uint8_t *mem = malloc(stride * (size_t)W);
	if (!frame || !mem) { CHECK(0); free(frame); free(mem); return; }
	for (int i = 0; i < W * H; i++) frame[i] = (uint32_t)(i * 2654435761u) & 0x00FFFFFFu;
	memset(mem, 0xA5, stride * (size_t)W);
	struct pp_scanout s = { mem, stride, fmt, 0, turn };
	pp_turn_copy(&s, frame, W, H, x0, y0, x1, y1, alpha, neon);
	int cx0 = x0 < 0 ? 0 : x0, cy0 = y0 < 0 ? 0 : y0, cx1 = x1 > W ? W : x1, cy1 = y1 > H ? H : y1;
	CHECK(mem_ok(mem, stride, fmt, frame, W, H, turn, cx0, cy0, cx1, cy1, alpha, fill));
	free(frame);
	free(mem);
}

void test_turn_copy(void)
{
	static const int turns[] = { 270, 90 };
	static const enum pp_fmt fmts[] = { PP_FMT_XRGB8888, PP_FMT_XBGR8888, PP_FMT_RGB565 };
	for (int t = 0; t < 2; t++)
		for (int neon = 0; neon < 2; neon++) {
			one(640, 480, turns[t], PP_FMT_XRGB8888, neon, 0, 0, 640, 480);
			one(640, 480, turns[t], PP_FMT_XRGB8888, neon, 333, 61, 590, 422);
			one(640, 480, turns[t], PP_FMT_XRGB8888, neon, 0, 101, 640, 107);
			one(640, 480, turns[t], PP_FMT_XRGB8888, neon, -5, -9, 13, 6);
			one(640, 480, turns[t], PP_FMT_XRGB8888, neon, 630, 470, 700, 500);
			/* odd sizes hit every edge case of the 4x4 tiles */
			for (int W = 5; W <= 11; W += 3)
				for (int H = 4; H <= 10; H += 3) {
					one(W, H, turns[t], PP_FMT_XRGB8888, neon, 0, 0, W, H);
					one(W, H, turns[t], PP_FMT_XRGB8888, neon, 1, 2, W - 1, H - 1);
				}
			for (int f = 1; f < 3; f++) one(37, 23, turns[t], fmts[f], neon, 3, 1, 30, 22);
		}
	/* Nothing for an empty rectangle or an unturned scanout. */
	pp_px px[4 * 4] = { 0 };
	uint32_t mem[16];
	memset(mem, 0x5A, sizeof mem);
	struct pp_scanout s = { (uint8_t *)mem, 16, PP_FMT_XRGB8888, 0, 270 };
	pp_turn_copy(&s, px, 4, 4, 2, 2, 2, 4, 0, 0);
	s.turn = 0;
	pp_turn_copy(&s, px, 4, 4, 0, 0, 4, 4, 0, 0);
	int same = 1;
	for (int i = 0; i < 16; i++) same &= mem[i] == 0x5A5A5A5Au;
	CHECK(same);
}

/* pp_unblit_565 gives back what pp_blit wrote, on every mounting and both depths. */
void test_unblit(void)
{
	enum { W = 37, H = 23 };
	static const struct { int rot180, turn; } mounts[] = { { 0, 0 }, { 1, 0 }, { 0, 270 }, { 0, 90 } };
	static pp_px frame[W * H];
	static uint16_t out[W * H];
	static uint8_t mem[W * (W * 4 + 12)];
	for (int i = 0; i < W * H; i++) frame[i] = (uint32_t)(i * 2654435761u) & 0x00FFFFFFu;
	for (int m = 0; m < 4; m++)
		for (int f = 0; f < 2; f++) {
			const enum pp_fmt fmt = f ? PP_FMT_RGB565 : PP_FMT_XRGB8888;
			const size_t stride = (size_t)(mounts[m].turn ? H : W) * (f ? 2 : 4) + 12;
			struct pp_scanout s = { mem, stride, fmt, mounts[m].rot180, mounts[m].turn };
			memset(mem, 0, sizeof mem);
			if (s.turn) pp_turn_copy(&s, frame, W, H, 0, 0, W, H, 0, 0);
			else for (int y = 0; y < H; y++)
				for (int x = 0; x < W; x++) {
					const int xm = s.rot180 ? W - 1 - x : x, ym = s.rot180 ? H - 1 - y : y;
					const pp_px p = frame[y * W + x];
					uint8_t *at = mem + (size_t)ym * stride + (size_t)xm * (f ? 2 : 4);
					if (f) *(uint16_t *)(void *)at = (uint16_t)(((p >> 8) & 0xF800) | ((p >> 5) & 0x07E0) | ((p >> 3) & 0x1F));
					else *(uint32_t *)(void *)at = p;
				}
			memset(out, 0xA5, sizeof out);
			pp_unblit_565(&s, out, W, H);
			int same = 1;
			for (int i = 0; i < W * H; i++)
				same &= out[i] == (uint16_t)(((frame[i] >> 8) & 0xF800) | ((frame[i] >> 5) & 0x07E0) | ((frame[i] >> 3) & 0x1F));
			CHECK(same);
		}
}

/* A 40x30 screen, white from (x0, y0) to (x1, y1), with the game's size known (kw, kh; 0: not). */
static void bars(int x0, int y0, int x1, int y1, int kw, int kh, int wx, int wy, int ww, int wh)
{
	static uint16_t px[40 * 30];
	int x, y, w = kw, h = kh;
	for (int r = 0; r < 30; r++)
		for (int c = 0; c < 40; c++) px[r * 40 + c] = c >= x0 && c < x1 && r >= y0 && r < y1 ? 0xFFFF : 0;
	pp_picture_bars(px, 40, 30, &x, &y, &w, &h);
	CHECK_EQ(x, wx);
	CHECK_EQ(y, wy);
	CHECK_EQ(w, ww);
	CHECK_EQ(h, wh);
}

void test_picture_bars(void)
{
	bars(0, 0, 40, 30, 0, 0, 0, 0, 40, 30);
	bars(4, 0, 36, 30, 0, 0, 4, 0, 32, 30);   /* at the sides */
	bars(0, 5, 40, 25, 0, 0, 0, 5, 40, 20);   /* above and below */
	bars(4, 0, 30, 30, 0, 0, 4, 0, 32, 30);   /* the same on both sides: the smaller */
	bars(10, 10, 30, 20, 0, 0, 0, 0, 40, 30); /* a dark scene, its size not known: whole */
	bars(10, 10, 30, 20, 32, 30, 4, 0, 32, 30); /* and known */
	bars(2, 0, 38, 30, 32, 30, 2, 0, 36, 30); /* a known size with the picture past it: not that size any more */
	bars(15, 0, 25, 30, 0, 0, 0, 0, 40, 30);  /* less than half left: whole */
	bars(0, 0, 0, 0, 0, 0, 0, 0, 40, 30);     /* all black */
	bars(0, 0, 0, 0, 32, 30, 4, 0, 32, 30);
}
