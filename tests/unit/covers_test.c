/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: the cover cache's pure parts (covers.h: the .ppc path, the fill order, the area average) and the
 * Shelf's launch easing (shelf.h), the copied runs of covers with alpha (gfx.h pp_img_core). covers.c and shelf.c are linked whole; what they call of the media helper, the
 * worker and the theme pack's loader is stood in for below (never reached by these tests). */
#include <math.h>

#include "carousel.h"
#include "covers.h"
#include "draw.h"
#include "gfx.h"
#include "media.h"
#include "shelf.h"
#include "shelfv.h"
#include "unit.h"

/* ---- stand-ins for what covers.c and shelf.c link against ---- */

void pp_media_cover_hook(void (*done)(int id, int result, unsigned ms, unsigned long bytes)) { (void)done; }
int pp_media_cover_ask(int id, int w, int h, const char *fit, const char *anchor, int alpha, int radius, const char *src, const char *dst,
                       const char *mask)
{
	(void)id, (void)w, (void)h, (void)fit, (void)anchor, (void)alpha, (void)radius, (void)src, (void)dst, (void)mask;
	return -1;
}
int pp_media_cover_busy(void) { return 0; }
int pp_media_cover_paused(void) { return 0; }
const char *pp_games_root(void) { return g_dir; }
void pp_worker_wake_ui(void) {}
const struct pp_img *cr_picture(const char *name, int *in, uint64_t *ready)
{
	(void)name;
	*in = 0;
	if (ready) *ready = 0;
	return NULL;
}
/* The Shelf's lines: the menu's colours and case, nothing placed elsewhere. */
pp_px cr_item_colour(int item, pp_px def) { return (void)item, def; }
void cr_item_draw(int item, const char *s, pp_px def) { (void)item, (void)s, (void)def; }
const char *cr_case(int trole, const char *s, char *buf, size_t len) { return (void)trole, (void)buf, (void)len, s; }

/* ---- pp_covers_rel ---- */

static void rel_is(const char *rel, const char *want)
{
	char out[256];
	CHECK_EQ(pp_covers_rel("259x146-fill-centre", "GBA", rel, out, sizeof out), 0);
	CHECK_STR(out, want);
}

static void test_rel(void)
{
	rel_is("Metroid Fusion.gba", "259x146-fill-centre/GBA/Metroid Fusion.ppc");
	rel_is("Hacks/Foo.gba", "259x146-fill-centre/GBA/Hacks/Foo.ppc");
	rel_is("A/B/C/Deep.game.gba", "259x146-fill-centre/GBA/A/B/C/Deep.game.ppc"); /* the last dot only */
	rel_is("NoExtension", "259x146-fill-centre/GBA/NoExtension.ppc");
	rel_is("Dir.v2/NoExtension", "259x146-fill-centre/GBA/Dir.v2/NoExtension.ppc"); /* a dot in a folder's name */
	rel_is(".hidden", "259x146-fill-centre/GBA/.hidden.ppc");                         /* a dot-file keeps its name */
	rel_is("Hacks/.hidden", "259x146-fill-centre/GBA/Hacks/.hidden.ppc");
	rel_is(".hidden.gba", "259x146-fill-centre/GBA/.hidden.ppc");
	rel_is("Ends with dot.", "259x146-fill-centre/GBA/Ends with dot.ppc");
	char out[256];
	CHECK_EQ(pp_covers_rel("natural-202-1.8", "NES", "Mario.nes", out, sizeof out), 0);
	CHECK_STR(out, "natural-202-1.8/NES/Mario.ppc");
	/* Too long for the buffer: refused, never cut. */
	char small[24];
	CHECK_EQ(pp_covers_rel("259x146-fill-centre", "GBA", "Metroid.gba", small, sizeof small), -1);
	CHECK_EQ(pp_covers_rel("f", "GBA", "M.gba", small, sizeof small), 0);
	CHECK_STR(small, "f/GBA/M.ppc");
	char exact[12]; /* "f/GBA/M.ppc" is 11 bytes and its end */
	CHECK_EQ(pp_covers_rel("f", "GBA", "M.gba", exact, sizeof exact), 0);
	CHECK_EQ(pp_covers_rel("f", "GBA", "MM.gba", exact, sizeof exact), -1);
}

/* ---- pp_covers_order ---- */

/* Every k of the order for (sel, n): each item exactly once, then -1. */
static void order_is(int sel, int n, const int *want)
{
	for (int k = 0; k < n; k++) CHECK_EQ(pp_covers_order(sel, n, k), want[k]);
	CHECK_EQ(pp_covers_order(sel, n, n), -1);
	CHECK_EQ(pp_covers_order(sel, n, n + 5), -1);
}

static void test_order(void)
{
	order_is(0, 1, (const int[]){ 0 });
	order_is(0, 5, (const int[]){ 0, 1, 2, 3, 4 });
	order_is(4, 5, (const int[]){ 4, 3, 2, 1, 0 });
	order_is(2, 5, (const int[]){ 2, 3, 1, 4, 0 });
	order_is(1, 6, (const int[]){ 1, 2, 0, 3, 4, 5 });
	order_is(4, 6, (const int[]){ 4, 5, 3, 2, 1, 0 });
	order_is(3, 6, (const int[]){ 3, 4, 2, 5, 1, 0 });
	/* Every (sel, n) up to 40: a permutation, the distance from sel never falls. */
	for (int n = 1; n <= 40; n++)
		for (int sel = 0; sel < n; sel++) {
			int seen[40] = { 0 }, last = 0, ok = 1;
			for (int k = 0; k < n; k++) {
				int i = pp_covers_order(sel, n, k);
				if (i < 0 || i >= n || seen[i]) { ok = 0; break; }
				seen[i] = 1;
				int d = abs(i - sel);
				if (d < last) ok = 0;
				last = d;
			}
			CHECK(ok);
			CHECK_EQ(pp_covers_order(sel, n, n), -1);
		}
	/* Out of range. */
	CHECK_EQ(pp_covers_order(0, 0, 0), -1);
	CHECK_EQ(pp_covers_order(-1, 3, 0), -1);
	CHECK_EQ(pp_covers_order(3, 3, 0), -1);
	CHECK_EQ(pp_covers_order(1, 3, -1), -1);
}

/* ---- pp_covers_shrink ---- */

static struct pp_img picture(int w, int h, uint32_t (*px)(int x, int y))
{
	struct pp_img p;
	memset(&p, 0, sizeof p);
	p.w = w;
	p.h = h;
	p.opaque = 1;
	p.px = malloc((size_t)w * h * 4);
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) p.px[(size_t)y * w + x] = px(x, y);
	return p;
}

static uint32_t checker(int x, int y) { return (x + y) % 2 ? 0xFFFFFFFFu : 0xFF000000u; }
static uint32_t columns(int x, int y) { (void)y; return 0xFF000000u | (uint32_t)(x * 10) << 16 | (uint32_t)(x * 20) << 8 | (uint32_t)(x * 30); }
static uint32_t solid(int x, int y) { (void)x, (void)y; return 0xFF123456u; }
static uint32_t thirds(int x, int y) { (void)y; return x == 0 ? 0xFF000000u : x == 1 ? 0xFF606060u : 0xFFC0C0C0u; }

static void test_shrink(void)
{
	struct pp_img d;
	/* 2x2 blocks of black and white: grey, the halfway point rounded up (255 / 2 = 127.5 -> 128). */
	struct pp_img s = picture(8, 6, checker);
	CHECK_EQ(pp_covers_shrink(&s, 4, 3, &d), 0);
	CHECK_EQ(d.w, 4);
	CHECK_EQ(d.h, 3);
	CHECK(d.opaque);
	int all = 1;
	for (int i = 0; i < 12; i++) all &= d.px[i] == 0xFF808080u;
	CHECK(all);
	/* The spans: each row whole (pp_img's rows drawn opaque). */
	CHECK_EQ(d.span[0], 0);
	CHECK_EQ(d.span[1], 4);
	CHECK_EQ(d.span[2 * 2 + 1], 4);
	pp_img_free(&d);
	pp_img_free(&s);

	/* Columns by 2: each target the mean of its two columns. */
	s = picture(6, 2, columns);
	CHECK_EQ(pp_covers_shrink(&s, 3, 1, &d), 0);
	for (int x = 0; x < 3; x++) {
		const int a = 2 * x, b = 2 * x + 1;
		const uint32_t want = 0xFF000000u | (uint32_t)((a * 10 + b * 10 + 1) / 2) << 16 | (uint32_t)((a * 20 + b * 20 + 1) / 2) << 8 |
		                      (uint32_t)((a * 30 + b * 30 + 1) / 2);
		CHECK_EQ(d.px[x], want);
	}
	pp_img_free(&d);
	pp_img_free(&s);

	/* 3 columns into 2: a fractional cover (1 and a half source columns each, weighted by area). */
	s = picture(3, 1, thirds);
	CHECK_EQ(pp_covers_shrink(&s, 2, 1, &d), 0);
	/* left: (0 * 1 + 0x60 * 0.5) / 1.5 = 32; right: (0x60 * 0.5 + 0xC0 * 1) / 1.5 = 160. */
	CHECK_EQ(d.px[0], 0xFF202020u);
	CHECK_EQ(d.px[1], 0xFFA0A0A0u);
	pp_img_free(&d);
	pp_img_free(&s);

	/* A plain colour stays exactly that colour at any size, up or down. */
	s = picture(37, 23, solid);
	const int sizes[][2] = { { 1, 1 }, { 5, 7 }, { 36, 22 }, { 37, 23 }, { 50, 40 } };
	for (size_t k = 0; k < sizeof sizes / sizeof *sizes; k++) {
		CHECK_EQ(pp_covers_shrink(&s, sizes[k][0], sizes[k][1], &d), 0);
		int ok = 1;
		for (int i = 0; i < d.w * d.h; i++) ok &= d.px[i] == 0xFF123456u;
		CHECK(ok);
		pp_img_free(&d);
	}
	/* The same size: the same pixels. */
	struct pp_img c = picture(6, 2, columns);
	CHECK_EQ(pp_covers_shrink(&c, 6, 2, &d), 0);
	CHECK(!memcmp(d.px, c.px, 6 * 2 * 4));
	pp_img_free(&d);
	pp_img_free(&c);
	/* Refused: no picture, an empty target. */
	CHECK_EQ(pp_covers_shrink(&s, 0, 3, &d), -1);
	CHECK(d.px == NULL);
	struct pp_img empty;
	memset(&empty, 0, sizeof empty);
	CHECK_EQ(pp_covers_shrink(&empty, 3, 3, &d), -1);
	pp_img_free(&s);
}

/* ---- shelf_ease ---- */

static int near(float a, float b) { return fabsf(a - b) < 1e-5f; }

static void test_ease(void)
{
	const int eases[] = { SHF_EASE_LINEAR, SHF_EASE_IN, SHF_EASE_OUT, SHF_EASE_IN_OUT };
	for (size_t k = 0; k < sizeof eases / sizeof *eases; k++) {
		const int e = eases[k];
		CHECK(near(shelf_ease(e, 0), 0));
		CHECK(near(shelf_ease(e, 1), 1));
		CHECK(near(shelf_ease(e, -0.5f), 0)); /* clamped */
		CHECK(near(shelf_ease(e, 1.5f), 1));
		float last = 0;
		int rising = 1;
		for (int i = 1; i <= 100; i++) {
			float v = shelf_ease(e, i / 100.0f);
			if (v < last) rising = 0;
			last = v;
		}
		CHECK(rising);
	}
	CHECK(near(shelf_ease(SHF_EASE_LINEAR, 0.25f), 0.25f));
	CHECK(near(shelf_ease(SHF_EASE_IN, 0.5f), 0.25f));          /* a push: slow first */
	CHECK(near(shelf_ease(SHF_EASE_OUT, 0.5f), 0.75f));         /* fast first */
	CHECK(near(shelf_ease(SHF_EASE_IN_OUT, 0.5f), 0.5f));       /* symmetric */
	CHECK(near(shelf_ease(SHF_EASE_IN_OUT, 0.25f), 0.125f));
	CHECK(near(shelf_ease(SHF_EASE_IN_OUT, 0.75f), 0.875f));
	CHECK(near(shelf_ease(SHF_EASE_IN, 0.3f) + shelf_ease(SHF_EASE_OUT, 0.7f), 1)); /* in and out mirror each other */
}

/* ---- pp_img_core: covers with alpha drawn with their whole pixels copied ---- */

/* A disc with a hole, premultiplied, soft at its edges, clear round it; the row spans as pp_img_from keeps them. */
static struct pp_img disc(int n)
{
	struct pp_img p;
	memset(&p, 0, sizeof p);
	p.w = p.h = n;
	p.px = malloc((size_t)n * n * 4);
	p.span = malloc((size_t)n * 2 * sizeof *p.span);
	for (int y = 0; y < n; y++) {
		for (int x = 0; x < n; x++) {
			const int dx = 2 * x + 1 - n, dy = 2 * y + 1 - n, d2 = dx * dx + dy * dy, r2 = n * n, h2 = n * n / 16;
			uint32_t a = d2 > r2 ? 0 : d2 > r2 - 4 * n ? 128 : d2 < h2 ? 0 : 255;
			const uint32_t c = (uint32_t)(x * 4) & 255;
			p.px[(size_t)y * n + x] = a << 24 | (c * a / 255) << 16 | (a / 2) << 8 | (a / 3);
		}
		const uint32_t *r = p.px + (size_t)y * n;
		int lo = 0, hi = n;
		while (lo < hi && !r[lo]) lo++;
		while (hi > lo && !r[hi - 1]) hi--;
		p.span[2 * y] = (int16_t)lo;
		p.span[2 * y + 1] = (int16_t)hi;
	}
	return p;
}

static void test_core(void)
{
	struct pp_img d = disc(40);
	CHECK_EQ(pp_img_core(&d), 0);
	CHECK(d.core != NULL);
	/* The middle row: the ring's left part copied (from its first whole pixel to the hole). */
	CHECK(d.core[2 * 20] > d.span[2 * 20] && d.core[2 * 20 + 1] <= 20);
	CHECK_EQ(d.core[0], d.core[1]); /* the top row has no whole pixel */
	/* Drawn at full opacity with and without the runs: the same frame, wherever it is (also cut by the edges). */
	const size_t bytes = FRAME_BYTES;
	pp_px *a = malloc(bytes), *saved = pp_frame;
	int same = 1;
	const int at[][2] = { { 100, 100 }, { -7, 3 }, { pp_screen.w - 25, pp_screen.h - 13 } };
	for (unsigned k = 0; k < sizeof at / sizeof at[0]; k++) {
		for (size_t i = 0; i < bytes / sizeof *pp_frame; i++) pp_frame[i] = (pp_px)(i * 2654435761u) & 0xFFFFFFu;
		memcpy(a, pp_frame, bytes);
		int16_t *core = d.core;
		d.core = NULL;
		pp_img_over(&d, at[k][0], at[k][1], 256);
		d.core = core;
		pp_px *b = pp_frame;
		pp_frame = a;
		pp_img_over(&d, at[k][0], at[k][1], 256);
		pp_frame = b;
		same = same && !memcmp(a, b, bytes);
	}
	CHECK(same);
	pp_frame = saved;
	free(a);
	/* An opaque picture gets none. */
	struct pp_img o = picture(4, 4, solid);
	CHECK_EQ(pp_img_core(&o), 0);
	CHECK(o.core == NULL);
	pp_img_free(&o);
	pp_img_free(&d);
	CHECK(d.core == NULL);
}

void test_covers(void)
{
	test_core();
	test_rel();
	test_order();
	test_shrink();
	test_ease();
}
