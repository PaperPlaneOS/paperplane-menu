/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: the Shelf's values, PPSHLF1 (shelfv.h). */
#include "draw.h"
#include "layout.h"
#include "shelfv.h"
#include "themev2.h"
#include "unit.h"

static void put32(uint8_t *b, uint32_t v) { b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); b[2] = (uint8_t)(v >> 16); b[3] = (uint8_t)(v >> 24); }

/* FNV-1a of the bytes after the header's checksum, as the item holds it. */
static void reseal(uint8_t *b, size_t len)
{
	uint32_t h = 2166136261u;
	for (size_t i = SHF_HEAD; i < len; i++) h = (h ^ b[i]) * 16777619u;
	put32(b + 16, h);
}

/* Values as the converter writes them at 640x480 with its defaults, and three entries: a framed GBA, a bare
 * _default with a natural cover, a _folder with its own slot. */
static void sample(struct shf_values *s)
{
	memset(s, 0, sizeof *s);
	int32_t *v = s->v;
	v[SHF_FRAME_W] = 320;
	v[SHF_COVER_W] = 256;
	v[SHF_COVER_H] = 202;
	v[SHF_FIT] = SHF_FIT_NATURAL;
	v[SHF_MAX_ASPECT] = 1800000;
	v[SHF_BORDER] = 2;
	v[SHF_SIDE_SCALE] = 700000;
	v[SHF_SIDE_OPACITY] = 600000;
	v[SHF_GAP] = 16;
	v[SHF_Y] = SHF_AUTO;
	v[SHF_NAME] = v[SHF_POSITION] = v[SHF_LABEL_NAME] = 1;
	v[SHF_LAUNCH] = SHF_LAUNCH_INSERT;
	v[SHF_LAUNCH_DIR] = SHF_DIR_UP;
	v[SHF_LAUNCH_DISTANCE] = SHF_AUTO;
	v[SHF_LAUNCH_MS] = 200;
	v[SHF_LAUNCH_EASE] = SHF_EASE_IN;
	v[SHF_RETURN] = SHF_RETURN_EJECT;
	v[SHF_RETURN_MS] = 220;
	v[SHF_SLOT_Y] = SHF_AUTO;
	v[SHF_SLOT] = SHF_SLOT_BACK | SHF_SLOT_FRONT;
	v[SHF_SLOT_H] = 52;
	s->n = 3;
	struct shf_entry *e = &s->ent[0];
	snprintf(e->key, SHF_KEY, "GBA");
	snprintf(e->frame_key, SHF_KEY, "GBA");
	snprintf(e->label_key, SHF_KEY, "GBA");
	e->e[SHF_E_FLAGS] = SHF_OVERLAY; /* the frame's overlay: no slot of its own */
	e->e[SHF_E_FIT] = SHF_FIT_FILL;
	e->e[SHF_E_ANCHOR] = SHF_ANCHOR_TOP;
	e->e[SHF_E_LAUNCH] = SHF_LAUNCH_INSERT;
	e->e[SHF_E_RETURN] = SHF_RETURN_EJECT;
	e->e[SHF_E_FRAME_W] = 320, e->e[SHF_E_FRAME_H] = 188;
	e->e[SHF_E_FRAME_W + 1] = 224, e->e[SHF_E_FRAME_H + 1] = 132;
	e->e[SHF_E_COVER_X] = 43, e->e[SHF_E_COVER_Y] = 44, e->e[SHF_E_WIN_W] = 234, e->e[SHF_E_WIN_H] = 121;
	e->e[SHF_E_COVER_X + 1] = 30, e->e[SHF_E_COVER_Y + 1] = 31, e->e[SHF_E_WIN_W + 1] = 164, e->e[SHF_E_WIN_H + 1] = 85;
	e = &s->ent[1];
	snprintf(e->key, SHF_KEY, SHF_DEFAULT_KEY);
	e->e[SHF_E_FIT] = SHF_FIT_NATURAL;
	e->e[SHF_E_LAUNCH] = SHF_LAUNCH_ZOOM;
	e->e[SHF_E_RETURN] = SHF_RETURN_NONE;
	e->e[SHF_E_WIN_W] = 364, e->e[SHF_E_WIN_H] = 202, e->e[SHF_E_WIN_W + 1] = 255, e->e[SHF_E_WIN_H + 1] = 141;
	e = &s->ent[2];
	snprintf(e->key, SHF_KEY, SHF_FOLDER_KEY);
	snprintf(e->slot_key, SHF_KEY, SHF_FOLDER_KEY);
	e->e[SHF_E_FLAGS] = SHF_SLOT_BACK;
	e->e[SHF_E_SHAPE_W] = 7, e->e[SHF_E_SHAPE_H] = 10;
	e->e[SHF_E_WIN_W] = 141, e->e[SHF_E_WIN_H] = 202, e->e[SHF_E_WIN_W + 1] = 99, e->e[SHF_E_WIN_H + 1] = 141;
}

/* The sample with one change refused by shf_check (and so by shf_encode). */
static int refused_with(void (*change)(struct shf_values *))
{
	static struct shf_values s;
	static uint8_t b[SHF_BYTES(SHF_MAX_ENTRIES)];
	char why[120];
	sample(&s);
	change(&s);
	return shf_check(&s, why, sizeof why) == -1 && shf_encode(&s, b, sizeof b, why, sizeof why) == -1;
}
static void no_default(struct shf_values *s) { snprintf(s->ent[1].key, SHF_KEY, "GB"); }
static void twice(struct shf_values *s) { snprintf(s->ent[2].key, SHF_KEY, "GBA"); }
static void natural_framed(struct shf_values *s) { s->ent[0].e[SHF_E_FIT] = SHF_FIT_NATURAL; }
static void natural_shaped(struct shf_values *s) { s->ent[2].e[SHF_E_FIT] = SHF_FIT_NATURAL; }
static void cover_outside(struct shf_values *s) { s->ent[0].e[SHF_E_COVER_X + 1] = 61; }
static void bare_with_frame_size(struct shf_values *s) { s->ent[1].e[SHF_E_FRAME_W] = 10; }
static void slot_without_key(struct shf_values *s) { s->ent[2].slot_key[0] = 0; }
static void slot_height(struct shf_values *s) { s->v[SHF_SLOT_H] = 0; }
static void launch_slow(struct shf_values *s) { s->v[SHF_LAUNCH_MS] = SHF_LAUNCH_MS_MAX + 1; }
static void bad_key(struct shf_values *s) { snprintf(s->ent[0].label_key, SHF_KEY, "G-A"); }
static void half_shape(struct shf_values *s) { s->ent[2].e[SHF_E_SHAPE_H] = 0; }
static void no_entries(struct shf_values *s) { s->n = 0; }
static void launch_word(struct shf_values *s) { s->ent[0].e[SHF_E_LAUNCH] = SHF_LAUNCH_COUNT; }
static void return_word(struct shf_values *s) { s->ent[1].e[SHF_E_RETURN] = -1; }
static void overlay_bare(struct shf_values *s) { s->ent[1].e[SHF_E_FLAGS] = SHF_OVERLAY; }
static void mask_bare(struct shf_values *s) { s->ent[1].e[SHF_E_FLAGS] = SHF_MASK; }
static void hash_without_mask(struct shf_values *s) { s->ent[0].e[SHF_E_MASK_HASH] = 0x1234; }

void test_shelfv(void)
{
	static struct shf_values s, back;
	static uint8_t b[SHF_BYTES(SHF_MAX_ENTRIES)];
	char why[120];
	/* Round trip: every value and entry back as written. */
	sample(&s);
	CHECK_EQ(shf_check(&s, why, sizeof why), 0);
	long n = shf_encode(&s, b, sizeof b, why, sizeof why);
	CHECK_EQ(n, (long)SHF_BYTES(3));
	CHECK(!memcmp(b, SHF_MAGIC, 8));
	CHECK_EQ(shf_decode(&back, b, (size_t)n, why, sizeof why), 0);
	CHECK(!memcmp(&s, &back, sizeof s));
	/* Lookups: a key, else _default. */
	CHECK_STR(shf_entry(&back, "GBA")->frame_key, "GBA");
	CHECK_STR(shf_entry(&back, "N64")->key, SHF_DEFAULT_KEY);
	CHECK_STR(shf_entry(&back, SHF_FOLDER_KEY)->slot_key, SHF_FOLDER_KEY);
	CHECK_EQ(shf_entry(&back, "N64")->e[SHF_E_LAUNCH], SHF_LAUNCH_ZOOM); /* _default's own motions */
	CHECK_EQ(shf_entry(&back, "GBA")->e[SHF_E_RETURN], SHF_RETURN_EJECT);
	CHECK_EQ(shf_entry(&back, "GBA")->e[SHF_E_FLAGS], SHF_OVERLAY);
	/* Refused: a short buffer, a changed byte (the checksum), a wrong length, a value out of range resealed. */
	CHECK_EQ(shf_encode(&s, b, SHF_BYTES(3) - 1, why, sizeof why), -1);
	b[30] ^= 1;
	CHECK_EQ(shf_decode(&back, b, (size_t)n, why, sizeof why), -1);
	CHECK_EQ(back.n, 0);
	b[30] ^= 1;
	CHECK_EQ(shf_decode(&back, b, (size_t)n - 1, why, sizeof why), -1);
	put32(b + SHF_HEAD + 4 * SHF_BORDER, 5);
	reseal(b, (size_t)n);
	CHECK_EQ(shf_decode(&back, b, (size_t)n, why, sizeof why), -1);
	memcpy(b, "PPSHLF2", 7);
	CHECK_EQ(shf_decode(&back, b, (size_t)n, why, sizeof why), -1);
	/* What shf_check refuses. */
	CHECK(refused_with(no_default));
	CHECK(refused_with(twice));
	CHECK(refused_with(natural_framed));
	CHECK(refused_with(natural_shaped));
	CHECK(refused_with(cover_outside));
	CHECK(refused_with(bare_with_frame_size));
	CHECK(refused_with(slot_without_key));
	CHECK(refused_with(slot_height));
	CHECK(refused_with(launch_slow));
	CHECK(refused_with(bad_key));
	CHECK(refused_with(half_shape));
	CHECK(refused_with(no_entries));
	CHECK(refused_with(launch_word));
	CHECK(refused_with(return_word));
	CHECK(refused_with(overlay_bare));
	CHECK(refused_with(mask_bare));
	CHECK(refused_with(hash_without_mask));
	/* A framed entry with a mask and its hash: kept. */
	sample(&s);
	s.ent[0].e[SHF_E_FLAGS] |= SHF_MASK;
	s.ent[0].e[SHF_E_MASK_HASH] = (int32_t)0xe40c292cu;
	CHECK_EQ(shf_check(&s, why, sizeof why), 0);
}

void test_shelfv_place(void)
{
	static struct shf_values s;
	struct shf_geo g;
	sample(&s);
	/* 640x480 at step 1: bars 48 and 32, lines 24. The block: a 206-pixel cart, 4, the ledge 3, 8, two lines 48 = 269,
	 * centred in 400. */
	shf_place(&s, 640, 480, 48, 448, 24, 206, &g);
	CHECK_EQ(g.cart_y, 48 + (400 - 269) / 2);
	CHECK_EQ(g.ledge_y, g.cart_y + 206 + 4);
	CHECK_EQ(g.name_y, g.ledge_y + 3 + 8);
	CHECK_EQ(g.place_y, g.name_y + 24);
	CHECK_EQ(g.bottom, g.place_y + 24);
	CHECK_EQ(g.slot_y, g.bottom + SHF_LINE_GAP);
	/* Given values win; no ledge and no marker: no ledge's height; no lines. */
	s.v[SHF_Y] = 100;
	s.v[SHF_SLOT_Y] = 10;
	s.v[SHF_LEDGE] = SHF_LEDGE_NONE;
	s.v[SHF_MARKER] = SHF_MARKER_NONE;
	s.v[SHF_NAME] = s.v[SHF_POSITION] = 0;
	shf_place(&s, 640, 480, 48, 448, 24, 206, &g);
	CHECK_EQ(g.cart_y, 100);
	CHECK_EQ(g.slot_y, 10);
	CHECK_EQ(g.name_y, -1);
	CHECK_EQ(g.place_y, -1);
	CHECK_EQ(g.bottom, 100 + 206 + 4);
	/* The cover cache's folders. */
	char f[64];
	CHECK_EQ(shf_cache_folder(SHF_FIT_FILL, SHF_ANCHOR_CENTRE, 259, 146, 1800000, 0, f, sizeof f), 0);
	CHECK_STR(f, "259x146-fill-centre");
	CHECK_EQ(shf_cache_folder(SHF_FIT_FIT, SHF_ANCHOR_TOP, 80, 60, 1800000, 0, f, sizeof f), 0);
	CHECK_STR(f, "80x60-fit-top");
	CHECK_EQ(shf_cache_folder(SHF_FIT_NATURAL, SHF_ANCHOR_CENTRE, 364, 202, 1800000, 0, f, sizeof f), 0);
	CHECK_STR(f, "natural-202-1.8");
	CHECK_EQ(shf_cache_folder(SHF_FIT_NATURAL, SHF_ANCHOR_CENTRE, 0, 100, 2000000, 0, f, sizeof f), 0);
	CHECK_STR(f, "natural-100-2");
	CHECK_EQ(shf_cache_folder(SHF_FIT_NATURAL, SHF_ANCHOR_CENTRE, 0, 100, 1750000, 0, f, sizeof f), 0);
	CHECK_STR(f, "natural-100-1.75");
	CHECK_EQ(shf_cache_folder(SHF_FIT_FILL, SHF_ANCHOR_CENTRE, 200, 200, 1800000, 0x1a2b3c4du, f, sizeof f), 0);
	CHECK_STR(f, "200x200-fill-centre-m1a2b3c4d");
	CHECK_EQ(shf_fnv1a((const uint8_t *)"a", 1), 0xe40c292cu); /* FNV-1a's published value for "a" */
	CHECK_EQ(shf_cache_folder(SHF_FIT_FILL, SHF_ANCHOR_CENTRE, 259, 146, 1800000, 0, f, 10), -1);
	CHECK_EQ(shf_cache_folder(7, SHF_ANCHOR_CENTRE, 259, 146, 1800000, 0, f, sizeof f), -1);
	/* The bars the converter checks against: the menu's layout at each step. */
	for (int step = 0; step < PP_STEPS; step++) {
		struct pp_layout l;
		pp_layout_make(pp_layout_style_for(step), step == PP_STEP_3 ? 960 : 720, step == PP_STEP_3 ? 720 : 480, &l);
		CHECK_EQ(l.title.h, shf_bars_at_step[step].title_h);
		CHECK_EQ(l.foot.h, shf_bars_at_step[step].foot_h);
		CHECK_EQ(l.lh, shf_bars_at_step[step].line_h);
	}
}
