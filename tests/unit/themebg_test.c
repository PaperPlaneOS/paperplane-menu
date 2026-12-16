/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: a theme's per-system backgrounds, PPBGS1 (themebg.h): the item read back as written and refused when
 * damaged, the entries found by key, the menu's ring of decoded pictures (a free slot, then the least recently used
 * picture, never one being read or pinned); the fade's row mix (gfx_rows.h), its ends and its rounding, the same bytes
 * in C and NEON. */
#include "gfx_rows.h"
#include "themebg.h"
#include "unit.h"

static void put32(uint8_t *b, uint32_t v) { b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); b[2] = (uint8_t)(v >> 16); b[3] = (uint8_t)(v >> 24); }

/* FNV-1a of the bytes after the header's checksum, as the item holds it. */
static void reseal(uint8_t *b, size_t len)
{
	uint32_t h = 2166136261u;
	for (size_t i = TBG_HEAD; i < len; i++) h = (h ^ b[i]) * 16777619u;
	put32(b + 20, h);
}

static void sample(struct tbg *t)
{
	memset(t, 0, sizeof *t);
	t->n = 3;
	t->npics = 2;
	t->change = TBG_CHANGE_FADE;
	snprintf(t->e[0].key, TBG_KEY, "GBA");
	t->e[0].games = 1;
	t->e[0].home = 2;
	snprintf(t->e[1].key, TBG_KEY, "GB");
	t->e[1].games = 1;
	snprintf(t->e[2].key, TBG_KEY, "_settings");
	t->e[2].home = 2;
}

static void item(void)
{
	struct tbg t, back;
	uint8_t b[TBG_BYTES(TBG_MAX_ENTRIES)];
	char why[100];
	sample(&t);
	const long n = tbg_encode(&t, b, sizeof b, why, sizeof why);
	CHECK_EQ(n, (long)TBG_BYTES(3));
	CHECK(!memcmp(b, TBG_MAGIC, 8));
	CHECK_EQ(tbg_decode(&back, b, (size_t)n, why, sizeof why), 0);
	CHECK_EQ(back.n, 3);
	CHECK_EQ(back.npics, 2);
	CHECK_EQ(back.change, TBG_CHANGE_FADE);
	const struct tbg_entry *e = tbg_find(&back, "GBA");
	CHECK(e && e->games == 1 && e->home == 2);
	e = tbg_find(&back, "_settings");
	CHECK(e && e->games == 0 && e->home == 2);
	CHECK(tbg_find(&back, "NES") == NULL);
	CHECK(tbg_find(&back, NULL) == NULL);
	CHECK(tbg_find(&back, "GBA_AND_A_VERY_LONG_KEY") == NULL);
	/* Too little room, and every kind of damage: refused whole. */
	CHECK_EQ(tbg_encode(&t, b, TBG_BYTES(3) - 1, why, sizeof why), -1);
	uint8_t d[sizeof b];
	memcpy(d, b, (size_t)n);
	d[TBG_HEAD + 1] ^= 1; /* a byte of a key: the checksum */
	CHECK_EQ(tbg_decode(&back, d, (size_t)n, why, sizeof why), -1);
	CHECK_EQ(back.n, 0);
	CHECK_EQ(tbg_decode(&back, b, (size_t)n - 1, why, sizeof why), -1); /* the size */
	memcpy(d, b, (size_t)n);
	d[0] = 'X';
	CHECK_EQ(tbg_decode(&back, d, (size_t)n, why, sizeof why), -1); /* the magic */
	memcpy(d, b, (size_t)n);
	d[TBG_HEAD + TBG_KEY] = 3; /* GBA's game lists: picture 3 of 2 */
	reseal(d, (size_t)n);
	CHECK_EQ(tbg_decode(&back, d, (size_t)n, why, sizeof why), -1);
	memcpy(d, b, (size_t)n);
	memcpy(d + TBG_HEAD + TBG_ENTRY, "GBA", 3); /* GB becomes GBA: twice */
	reseal(d, (size_t)n);
	CHECK_EQ(tbg_decode(&back, d, (size_t)n, why, sizeof why), -1);
	memcpy(d, b, (size_t)n);
	d[TBG_HEAD] = '/'; /* not a key's character */
	reseal(d, (size_t)n);
	CHECK_EQ(tbg_decode(&back, d, (size_t)n, why, sizeof why), -1);
	memcpy(d, b, (size_t)n);
	put32(d + 16, TBG_CHANGE_COUNT); /* background.change out of range */
	reseal(d, (size_t)n);
	CHECK_EQ(tbg_decode(&back, d, (size_t)n, why, sizeof why), -1);
	/* A table naming no picture, or no entry: refused when written. */
	sample(&t);
	for (int i = 0; i < t.n; i++) t.e[i].games = t.e[i].home = 0;
	CHECK_EQ(tbg_encode(&t, b, sizeof b, why, sizeof why), -1);
	t.n = 0;
	CHECK_EQ(tbg_encode(&t, b, sizeof b, why, sizeof why), -1);
}

static void ring(void)
{
	struct tbg_slot s[TBG_HELD];
	memset(s, 0, sizeof s);
	/* Free slots first, in order. */
	CHECK_EQ(tbg_ring_slot(s, TBG_HELD, 7), 0);
	for (int i = 0; i < TBG_HELD; i++) s[i] = (struct tbg_slot){ .pic = i + 1, .ready = 1, .used = (uint64_t)(10 + i) };
	/* A picture held, or being read, is its own slot. */
	CHECK_EQ(tbg_ring_slot(s, TBG_HELD, 3), 2);
	s[2].ready = 0;
	CHECK_EQ(tbg_ring_slot(s, TBG_HELD, 3), 2);
	/* Full: the least recently used held picture goes, never one being read or pinned. */
	CHECK_EQ(tbg_ring_slot(s, TBG_HELD, 9), 0);
	s[0].pinned = 1;
	CHECK_EQ(tbg_ring_slot(s, TBG_HELD, 9), 1);
	s[1].used = 99;
	CHECK_EQ(tbg_ring_slot(s, TBG_HELD, 9), 3); /* slot 2 is being read */
	for (int i = 0; i < TBG_HELD; i++) s[i].pinned = i != 2;
	CHECK_EQ(tbg_ring_slot(s, TBG_HELD, 9), -1); /* the rest pinned, slot 2 still being read */
	s[2].ready = 1;
	CHECK_EQ(tbg_ring_slot(s, TBG_HELD, 9), 2);
}

static void mix(void)
{
	uint32_t a[37], b[37], c[37], d[37];
	for (int i = 0; i < 37; i++) {
		a[i] = (uint32_t)(i * 2654435761u) & 0xFFFFFFu;
		b[i] = (uint32_t)(i * 40503u + 977u) & 0xFFFFFFu;
	}
	/* The ends are the pictures themselves; half way each channel rounds as the other loops do. */
	pp_row_mix_c(c, a, b, 37, 0);
	CHECK(!memcmp(c, a, sizeof c));
	pp_row_mix_c(c, a, b, 37, 255);
	CHECK(!memcmp(c, b, sizeof c));
	const uint32_t x = 0x00FF8000u, y = 0x00000080u;
	pp_row_mix_c(c, &x, &y, 1, 128); /* (255*127)/255 = 127; (128*127)/255 = 63.7: 64; (128*128)/255 = 64.25: 64 */
	CHECK_EQ(c[0], 0x007F4040u);
	/* In place (d is a), and C and NEON give the same bytes at every share (37: a tail past the last four). */
	memcpy(d, a, sizeof d);
	pp_row_mix_c(d, d, b, 37, 77);
	pp_row_mix_c(c, a, b, 37, 77);
	CHECK(!memcmp(c, d, sizeof c));
#ifdef PP_GFX_HAVE_NEON
	for (unsigned k = 0; k < 256; k++) {
		pp_row_mix_c(c, a, b, 37, k);
		pp_row_mix_neon(d, a, b, 37, k);
		CHECK(!memcmp(c, d, sizeof c));
	}
#endif
}

void test_themebg(void)
{
	item();
	ring();
	mix();
}
