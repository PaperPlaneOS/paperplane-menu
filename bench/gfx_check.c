/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu, test only (make gfx-check, tests/run_tests_linux.sh): the NEON row loops give the same bytes
 * as the C ones (gfx_rows.h), and the whole-frame copy (pp_blit_full) the same scanout bytes as blit.c's pp_blit,
 * both orientations. aarch64 only (the arm64 container). Exit 0 when every byte matches. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/core/display.h"
#include "../src/core/draw.h"
#include "../src/features/gfx_rows.h"

#ifndef PP_GFX_HAVE_NEON
int main(void) { puts("gfx-check: not aarch64, nothing to compare"); return 0; }
#else
static unsigned g_seed = 12345;
static unsigned rnd(void) { g_seed = g_seed * 1103515245u + 12345u; return g_seed >> 8; }

static uint32_t premul(void)
{
	unsigned k = rnd() % 8;
	if (k == 0) return 0;                       /* transparent */
	unsigned a = k == 1 ? 255 : rnd() & 255;    /* some opaque */
	uint32_t p = a << 24;
	for (int c = 0; c < 3; c++) p |= (a ? rnd() % (a + 1) : 0) << (8 * c);
	return p;
}

static int g_fail, g_runs, g_maxdiff;

static void compare(const char *what, const uint32_t *x, const uint32_t *y, int n, int arg)
{
	g_runs++;
	for (int i = 0; i < n; i++) {
		if (x[i] == y[i]) continue;
		for (int k = 0; k < 4; k++) {
			int d = abs((int)((x[i] >> (8 * k)) & 255) - (int)((y[i] >> (8 * k)) & 255));
			if (d > g_maxdiff) g_maxdiff = d;
		}
		if (g_fail++ < 10) printf("%s n=%d arg=%d i=%d: C %08x NEON %08x\n", what, n, arg, i, x[i], y[i]);
	}
}

int main(void)
{
	enum { N = 1024 };
	static uint32_t s[N], a[N], d0[N], dc[N], dn[N];
	static uint8_t cov[N];
	const unsigned ops[] = { 0, 1, 2, 64, 127, 128, 200, 221, 254, 255 };
	const int lens[] = { 0, 1, 2, 3, 4, 5, 7, 8, 13, 16, 31, 64, 227, 468, 720, 1024 };
	for (int round = 0; round < 200; round++) {
		for (int i = 0; i < N; i++) {
			s[i] = premul();
			a[i] = rnd() & 0xFFFFFF;
			d0[i] = rnd() & 0xFFFFFF;
			unsigned c = rnd() % 4;
			cov[i] = c == 0 ? 0 : c == 1 ? 255 : (uint8_t)rnd();
		}
		uint32_t colour = rnd() & 0xFFFFFF;
		for (size_t li = 0; li < sizeof lens / sizeof lens[0]; li++) {
			int n = lens[li];
			for (size_t oi = 0; oi < sizeof ops / sizeof ops[0]; oi++) {
				unsigned op = ops[oi];
				memcpy(dc, d0, sizeof dc); memcpy(dn, d0, sizeof dn);
				pp_row_over_c(dc, s, n, op); pp_row_over_neon(dn, s, n, op);
				compare("over", dc, dn, N, (int)op);
				memcpy(dc, d0, sizeof dc); memcpy(dn, d0, sizeof dn);
				pp_row_glyph_c(dc, cov, n, colour, op); pp_row_glyph_neon(dn, cov, n, colour, op);
				compare("glyph", dc, dn, N, (int)op);
				for (size_t di = 0; di < sizeof ops / sizeof ops[0]; di += 3) {
					memcpy(dc, d0, sizeof dc); memcpy(dn, d0, sizeof dn);
					pp_row_over_dim_c(dc, s, n, op, ops[di]); pp_row_over_dim_neon(dn, s, n, op, ops[di]);
					compare("over_dim", dc, dn, N, (int)(op * 256 + ops[di]));
				}
			}
			for (int t = 0; t < 2; t++) {
				uint32_t top = t ? 0xFF000000u : 0;
				memcpy(dc, d0, sizeof dc); memcpy(dn, d0, sizeof dn);
				pp_row_rev_c(dc, a, n, top); pp_row_rev_neon(dn, a, n, top);
				compare("rev", dc, dn, N, (int)t);
				memcpy(dc, d0, sizeof dc); memcpy(dn, d0, sizeof dn);
				pp_row_copy_c(dc, a, n, top); pp_row_copy_neon(dn, a, n, top);
				compare("copy", dc, dn, N, (int)t);
			}
			memcpy(dc, d0, sizeof dc); memcpy(dn, d0, sizeof dn);
			pp_row_opaque_c(dc, s, n); pp_row_opaque_neon(dn, s, n);
			compare("opaque", dc, dn, N, 0);
		}
	}
	/* The whole frame, both ways round: pp_blit_full's scanout bytes are pp_blit's. */
	if (pp_screen_set(720, 540)) return 1;
	static uint32_t sa[720 * 540], sb[720 * 540];
	for (int i = 0; i < 720 * 540; i++) pp_frame[i] = rnd() & 0xFFFFFF;
	for (int rot = 0; rot < 2; rot++) {
		struct pp_scanout x = { (uint8_t *)sa, 720 * 4, PP_FMT_XRGB8888, rot, 0 }, y = { (uint8_t *)sb, 720 * 4, PP_FMT_XRGB8888, rot, 0 };
		memset(sa, 0x55, sizeof sa); memset(sb, 0xAA, sizeof sb);
		pp_blit(&x, pp_frame, 0, 540);
		pp_blit_full(&y, pp_frame);
		g_runs++;
		if (memcmp(sa, sb, sizeof sa)) { g_fail++; printf("blit_full rot180=%d differs from pp_blit\n", rot); }
	}
	printf("gfx-check: %d comparisons of %d pixels, %d differing pixels, largest channel difference %d\n", g_runs, N,
	       g_fail, g_maxdiff);
	return g_fail ? 1 : 0;
}
#endif
