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
	v[SHF_OPEN] = SHF_OPEN_ZOOM;
	v[SHF_OPEN_MS] = 250;
	v[SHF_SLOT_Y] = SHF_AUTO;
	v[SHF_SLOT] = SHF_SLOT_BACK | SHF_SLOT_FRONT;
	v[SHF_SLOT_H] = 52;
	v[SHF_FLIP] = 1;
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
	e->e[SHF_E_RADIUS] = 10, e->e[SHF_E_RADIUS + 1] = 7;
	e->e[SHF_E_LABEL_TEXT] = SHF_TEXT_RGB | 0x1e140c;
	e->e[SHF_E_LABEL_ALIGN] = SHF_ALIGN_LEFT;
	e->e[SHF_E_LABEL_AREA_X] = 4, e->e[SHF_E_LABEL_AREA_Y] = 60, e->e[SHF_E_LABEL_AREA_W] = 226, e->e[SHF_E_LABEL_AREA_H] = 61;
	e->e[SHF_E_LABEL_AREA_X + 1] = 3, e->e[SHF_E_LABEL_AREA_Y + 1] = 42, e->e[SHF_E_LABEL_AREA_W + 1] = 158;
	e->e[SHF_E_LABEL_AREA_H + 1] = 43;
	/* Flip: a thickness, a banded edge, a mirrored strip, a recess at the frame's lower corners */
	e->e[SHF_E_FLIP_DEPTH] = 131034, e->e[SHF_E_FLIP_EDGE] = SHF_EDGE_BAND, e->e[SHF_E_FLIP_MIRROR] = 140000;
	e->e[SHF_E_FLIP_SHOWN] = SHF_FLIP_SHOWN_DEFAULT;
	e->e[SHF_E_FLIP_RECESS_Y0] = 150, e->e[SHF_E_FLIP_RECESS_X1] = 14, e->e[SHF_E_FLIP_RECESS_Y1] = 157;
	e->e[SHF_E_FLIP_RECESS_DEPTH] = 300000;
	/* sides in two colours, an upright picture, a profile of three points */
	e->e[SHF_E_FLAGS] |= SHF_UPRIGHT;
	e->e[SHF_E_COLOURS] = 2, e->e[SHF_E_COLOUR] = 0x74201b, e->e[SHF_E_COLOUR + 1] = 0x1e3c6e;
	e->e[SHF_E_UPRIGHT_X] = 60, e->e[SHF_E_UPRIGHT_Y] = 100, e->e[SHF_E_UPRIGHT_W] = 20, e->e[SHF_E_UPRIGHT_H] = 30;
	e->e[SHF_E_UPRIGHT_X + 1] = 42, e->e[SHF_E_UPRIGHT_Y + 1] = 70, e->e[SHF_E_UPRIGHT_W + 1] = 14, e->e[SHF_E_UPRIGHT_H + 1] = 21;
	const int32_t profile[6] = { 0, 131034, 400000, 0, 1000000, 100000 };
	e->e[SHF_E_PROFILE] = 3;
	memcpy(&e->e[SHF_E_PROFILE_AT], profile, sizeof profile);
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
static void cover_outside(struct shf_values *s) { s->ent[0].e[SHF_E_COVER_X + 1] = 61; }
static void bare_with_frame_size(struct shf_values *s) { s->ent[1].e[SHF_E_FRAME_W] = 10; }
static void slot_without_key(struct shf_values *s) { s->ent[2].slot_key[0] = 0; }
static void slot_height(struct shf_values *s) { s->v[SHF_SLOT_H] = 0; }
static void slot_above_bottom(struct shf_values *s) { s->v[SHF_SLOT_Y] = SHF_SLOT_BOTTOM - 1; }
static void launch_slow(struct shf_values *s) { s->v[SHF_LAUNCH_MS] = SHF_LAUNCH_MS_MAX + 1; }
static void open_word(struct shf_values *s) { s->v[SHF_OPEN] = SHF_OPEN_COUNT; }
static void open_fast(struct shf_values *s) { s->v[SHF_OPEN_MS] = SHF_OPEN_MS_MIN - 1; }
static void bad_key(struct shf_values *s) { snprintf(s->ent[0].label_key, SHF_KEY, "G-A"); }
static void half_shape(struct shf_values *s) { s->ent[2].e[SHF_E_SHAPE_H] = 0; }
static void no_entries(struct shf_values *s) { s->n = 0; }
static void launch_word(struct shf_values *s) { s->ent[0].e[SHF_E_LAUNCH] = SHF_LAUNCH_COUNT; }
static void return_word(struct shf_values *s) { s->ent[1].e[SHF_E_RETURN] = -1; }
static void overlay_bare(struct shf_values *s) { s->ent[1].e[SHF_E_FLAGS] = SHF_OVERLAY; }
static void mask_bare(struct shf_values *s) { s->ent[1].e[SHF_E_FLAGS] = SHF_MASK; }
static void hash_without_mask(struct shf_values *s) { s->ent[0].e[SHF_E_MASK_HASH] = 0x1234; }
static void source_word(struct shf_values *s) { s->ent[0].e[SHF_E_SOURCE] = SHF_SOURCE_COUNT; }
static void radius_too_big(struct shf_values *s) { s->ent[0].e[SHF_E_RADIUS + 1] = 43; } /* the side window is 164 x 85 */
static void radius_negative(struct shf_values *s) { s->ent[0].e[SHF_E_RADIUS] = -1; }
static void text_role_unknown(struct shf_values *s) { s->ent[0].e[SHF_E_LABEL_TEXT] = SHF_TEXT_ROLE | SHF_ROLE_COUNT; }
static void text_kind_unknown(struct shf_values *s) { s->ent[0].e[SHF_E_LABEL_TEXT] = 0x04000000; }
static void align_word(struct shf_values *s) { s->ent[0].e[SHF_E_LABEL_ALIGN] = SHF_ALIGN_COUNT; }
static void area_outside(struct shf_values *s)
{
	int32_t *x = s->ent[0].e;
	x[SHF_E_LABEL_AREA_X] = 10, x[SHF_E_LABEL_AREA_Y] = 0, x[SHF_E_LABEL_AREA_W] = 230, x[SHF_E_LABEL_AREA_H] = 40;
}
static void area_half(struct shf_values *s) { s->ent[1].e[SHF_E_LABEL_AREA_X] = 3; } /* a place without a size */
static void flip_word(struct shf_values *s) { s->v[SHF_FLIP] = SHF_FLIP_COUNT; }
static void depth_over(struct shf_values *s) { s->ent[0].e[SHF_E_FLIP_DEPTH] = 1000001; }
static void edge_word(struct shf_values *s) { s->ent[0].e[SHF_E_FLIP_EDGE] = SHF_EDGE_COUNT; }
static void sides_word(struct shf_values *s) { s->ent[2].e[SHF_E_FLIP_COLOUR] = -1; }
static void mirror_over(struct shf_values *s) { s->ent[0].e[SHF_E_FLIP_MIRROR] = 500001; }
static void recess_bare(struct shf_values *s) { s->ent[1].e[SHF_E_FLIP_RECESS_DEPTH] = 300000, s->ent[1].e[SHF_E_FLIP_RECESS_X1] = 5; }
static void recess_below(struct shf_values *s) { s->ent[0].e[SHF_E_FLIP_RECESS_Y1] = 188; } /* the frame is 188 high */
static void recess_wide(struct shf_values *s) { s->ent[0].e[SHF_E_FLIP_RECESS_X1] = 161; } /* more than half of 320 */
static void colours_over(struct shf_values *s) { s->ent[0].e[SHF_E_COLOURS] = SHF_COLOURS_MAX + 1; }
static void colours_bare(struct shf_values *s) { s->ent[1].e[SHF_E_COLOURS] = 1; }
static void upright_bare(struct shf_values *s) { s->ent[1].e[SHF_E_FLAGS] = SHF_UPRIGHT; }
static void upright_outside(struct shf_values *s) { s->ent[0].e[SHF_E_UPRIGHT_Y + 1] = 112; } /* the side frame is 132 high */
static void profile_bare(struct shf_values *s) { s->ent[1].e[SHF_E_PROFILE] = 2, s->ent[1].e[SHF_E_PROFILE_AT + 2] = 1000000; }
static void profile_one_point(struct shf_values *s) { s->ent[0].e[SHF_E_PROFILE] = 1; }
static void profile_short(struct shf_values *s) { s->ent[0].e[SHF_E_PROFILE_AT + 4] = 900000; }
static void profile_back_up(struct shf_values *s) { s->ent[0].e[SHF_E_PROFILE_AT + 2] = -1; }
static void profile_too_deep(struct shf_values *s) { s->ent[0].e[SHF_E_PROFILE_AT + 1] = 131035; }
static void recess_without_depth(struct shf_values *s) { s->ent[0].e[SHF_E_FLIP_RECESS_DEPTH] = 0; }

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
	CHECK_EQ(shf_entry(&back, "GBA")->e[SHF_E_FLAGS], SHF_OVERLAY | SHF_UPRIGHT);
	/* A game's colour: by its name alone, the same everywhere; an entry without colours has the plain frame. */
	{
		const struct shf_entry *g = shf_entry(&back, "GBA"), *d = shf_entry(&back, SHF_DEFAULT_KEY);
		struct shf_entry five = *g;
		char name[64];
		five.e[SHF_E_COLOURS] = 5;
		CHECK_EQ(shf_colour_of(&five, "Metal Slug", 10), 4);
		CHECK_EQ(shf_colour_of(&five, "Metal Slug 2", 12), 2);
		CHECK_EQ(shf_colour_of(&five, "Metal Slug 2", 10), 4); /* its shown bytes only */
		CHECK_EQ(shf_colour_of(&five, "Pac-Man", 7), 3);
		CHECK_EQ(shf_colour_of(d, "Pac-Man", 7), 0);
		int seen[5] = { 0 };
		for (int i = 0; i < 500; i++) seen[shf_colour_of(&five, name, (size_t)snprintf(name, sizeof name, "Game %d", i))]++;
		for (int i = 0; i < 5; i++) CHECK(seen[i] >= 60 && seen[i] <= 140);
		shf_frame_item(g, 0, SHF_SIZE_SEL, name, sizeof name);
		CHECK_STR(name, "frame/GBA/sel");
		shf_frame_item(g, 1, SHF_SIZE_SIDE, name, sizeof name);
		CHECK_STR(name, "frame/GBA.1/side");
	}
	CHECK_EQ(shf_entry(&back, "GBA")->e[SHF_E_RADIUS + 1], 7);
	CHECK_EQ(shf_entry(&back, "GBA")->e[SHF_E_LABEL_TEXT], SHF_TEXT_RGB | 0x1e140c);
	/* Side copies made on the device: a frame's (its entry's side frame), a label's (the side window; natural: its shape
	 * at the side window's height), and what is not one. */
	{
		int w = 0, h = 0;
		CHECK_EQ(shf_side_size(&back, "frame/GBA/side", 320, 188, &w, &h), 0);
		CHECK(w == 224 && h == 132);
		w = h = 0;
		CHECK_EQ(shf_side_size(&back, "frame/GBA.1/side", 320, 188, &w, &h), 0); /* in its second colour */
		CHECK(w == 224 && h == 132);
		CHECK_EQ(shf_side_size(&back, "overlay/GBA/side", 320, 188, &w, &h), 0);
		CHECK(w == 224 && h == 132);
		CHECK_EQ(shf_side_size(&back, "label/GBA/side", 234, 121, &w, &h), 0);
		CHECK(w == 164 && h == 85);
		struct shf_values t = back;
		snprintf(t.ent[1].label_key, SHF_KEY, SHF_DEFAULT_KEY); /* _default: natural, window 202 high, side 141 */
		CHECK_EQ(shf_side_size(&t, "label/_default/side", 202, 202, &w, &h), 0);
		CHECK(w == 141 && h == 141);
		CHECK_EQ(shf_side_size(&t, "label/_default/side", 300, 202, &w, &h), 0);
		CHECK(w == 209 && h == 141);
		CHECK_EQ(shf_side_size(&back, "frame/GBA/sel", 320, 188, &w, &h), -1);
		CHECK_EQ(shf_side_size(&back, "frame/N64/side", 320, 188, &w, &h), -1);
		CHECK_EQ(shf_side_size(&back, "slot/back", 320, 188, &w, &h), -1);
	}
	/* Which entries' covers keep their transparency: bare ones, rounded ones, masked ones, contain ones. */
	CHECK_EQ(shf_cover_alpha(shf_entry(&back, SHF_DEFAULT_KEY)), 1);
	CHECK_EQ(shf_cover_alpha(shf_entry(&back, "GBA")), 1); /* rounded */
	{
		struct shf_entry t = *shf_entry(&back, "GBA");
		t.e[SHF_E_RADIUS] = 0;
		CHECK_EQ(shf_cover_alpha(&t), 0);
		t.e[SHF_E_FIT] = SHF_FIT_CONTAIN;
		CHECK_EQ(shf_cover_alpha(&t), 1);
		t.e[SHF_E_FIT] = SHF_FIT_FILL;
		t.e[SHF_E_FLAGS] |= SHF_MASK;
		CHECK_EQ(shf_cover_alpha(&t), 1);
	}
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
	/* A shape with natural covers is their default label's shape: accepted. */
	s.ent[2].e[SHF_E_FIT] = SHF_FIT_NATURAL;
	CHECK_EQ(shf_check(&s, why, sizeof why), 0);
	s.ent[2].e[SHF_E_FIT] = SHF_FIT_FILL;
	/* What shf_check refuses. */
	CHECK(refused_with(no_default));
	CHECK(refused_with(twice));
	CHECK(refused_with(natural_framed));
	CHECK(refused_with(radius_too_big));
	CHECK(refused_with(radius_negative));
	CHECK(refused_with(text_role_unknown));
	CHECK(refused_with(text_kind_unknown));
	CHECK(refused_with(align_word));
	CHECK(refused_with(area_outside));
	CHECK(refused_with(area_half));
	CHECK(refused_with(cover_outside));
	CHECK(refused_with(bare_with_frame_size));
	CHECK(refused_with(slot_without_key));
	CHECK(refused_with(slot_height));
	CHECK(refused_with(slot_above_bottom));
	CHECK(refused_with(source_word));
	CHECK(refused_with(launch_slow));
	CHECK(refused_with(open_word));
	CHECK(refused_with(open_fast));
	CHECK(refused_with(bad_key));
	CHECK(refused_with(half_shape));
	CHECK(refused_with(no_entries));
	CHECK(refused_with(launch_word));
	CHECK(refused_with(return_word));
	CHECK(refused_with(overlay_bare));
	CHECK(refused_with(mask_bare));
	CHECK(refused_with(hash_without_mask));
	CHECK(refused_with(flip_word));
	CHECK(refused_with(depth_over));
	CHECK(refused_with(edge_word));
	CHECK(refused_with(sides_word));
	CHECK(refused_with(mirror_over));
	CHECK(refused_with(recess_bare));
	CHECK(refused_with(recess_below));
	CHECK(refused_with(recess_wide));
	CHECK(refused_with(recess_without_depth));
	CHECK(refused_with(colours_over));
	CHECK(refused_with(colours_bare));
	CHECK(refused_with(upright_bare));
	CHECK(refused_with(upright_outside));
	CHECK(refused_with(profile_bare));
	CHECK(refused_with(profile_one_point));
	CHECK(refused_with(profile_short));
	CHECK(refused_with(profile_back_up));
	CHECK(refused_with(profile_too_deep));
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
	/* The slot on the footer: the 52-pixel strip right above it, the block centred between the title bar and it. */
	s.v[SHF_SLOT_Y] = SHF_SLOT_BOTTOM;
	shf_place(&s, 640, 480, 48, 448, 24, 206, &g);
	CHECK_EQ(g.slot_y, 448 - 52);
	CHECK_EQ(g.cart_y, 48 + (400 - 52 - 269) / 2);
	CHECK_EQ(g.bottom, g.cart_y + 269);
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
	char f[96];
	CHECK_EQ(shf_cache_folder(SHF_FIT_FILL, SHF_ANCHOR_CENTRE, 259, 146, 1800000, 0, 0, 0, SHF_SOURCE_BOXART, f, sizeof f), 0);
	CHECK_STR(f, "259x146-fill-centre");
	CHECK_EQ(shf_cache_folder(SHF_FIT_FIT, SHF_ANCHOR_TOP, 80, 60, 1800000, 0, 0, 0, SHF_SOURCE_BOXART, f, sizeof f), 0);
	CHECK_STR(f, "80x60-fit-top");
	CHECK_EQ(shf_cache_folder(SHF_FIT_NATURAL, SHF_ANCHOR_CENTRE, 364, 202, 1800000, 0, 0, 0, SHF_SOURCE_BOXART, f, sizeof f), 0);
	CHECK_STR(f, "natural-202-1.8");
	CHECK_EQ(shf_cache_folder(SHF_FIT_NATURAL, SHF_ANCHOR_CENTRE, 0, 100, 2000000, 0, 0, 0, SHF_SOURCE_BOXART, f, sizeof f), 0);
	CHECK_STR(f, "natural-100-2");
	CHECK_EQ(shf_cache_folder(SHF_FIT_NATURAL, SHF_ANCHOR_CENTRE, 0, 100, 1750000, 0, 0, 0, SHF_SOURCE_BOXART, f, sizeof f), 0);
	CHECK_STR(f, "natural-100-1.75");
	CHECK_EQ(shf_cache_folder(SHF_FIT_FILL, SHF_ANCHOR_CENTRE, 200, 200, 1800000, 0x1a2b3c4du, 0, 0, SHF_SOURCE_BOXART, f, sizeof f), 0);
	CHECK_STR(f, "200x200-fill-centre-m1a2b3c4d");
	CHECK_EQ(shf_cache_folder(SHF_FIT_FILL, SHF_ANCHOR_TOP, 262, 128, 1800000, 0, 0, 0, SHF_SOURCE_LABEL_BOXART, f, sizeof f), 0);
	CHECK_STR(f, "262x128-fill-top-label-contain-centre-boxart");
	CHECK_EQ(shf_cache_folder(SHF_FIT_FILL, SHF_ANCHOR_CENTRE, 200, 200, 1800000, 0x1a2b3c4du, 0, 0, SHF_SOURCE_LABEL, f, sizeof f), 0);
	CHECK_STR(f, "200x200-fill-centre-m1a2b3c4d-label-contain-centre");
	/* Rounded corners and kept transparency name the folder; a contain folder's label scans need no word of their own,
	 * a natural folder's neither. */
	CHECK_EQ(shf_cache_folder(SHF_FIT_FILL, SHF_ANCHOR_TOP, 262, 128, 1800000, 0, 8, 1, SHF_SOURCE_LABEL_BOXART, f, sizeof f), 0);
	CHECK_STR(f, "262x128-fill-top-r8-a-label-contain-centre-boxart");
	CHECK_EQ(shf_cache_folder(SHF_FIT_CONTAIN, SHF_ANCHOR_CENTRE, 300, 120, 1800000, 0, 0, 1, SHF_SOURCE_BOXART_LABEL, f, sizeof f), 0);
	CHECK_STR(f, "300x120-contain-centre-a-boxart-label");
	CHECK_EQ(shf_cache_folder(SHF_FIT_NATURAL, SHF_ANCHOR_CENTRE, 0, 202, 1800000, 0, 0, 1, SHF_SOURCE_LABEL, f, sizeof f), 0);
	CHECK_STR(f, "natural-202-1.8-a-label");
	CHECK_EQ(shf_cache_folder(SHF_FIT_FILL, SHF_ANCHOR_CENTRE, 200, 200, 1800000, 0x1a2b3c4du, 12, 1, SHF_SOURCE_BOXART, f, sizeof f), 0);
	CHECK_STR(f, "200x200-fill-centre-m1a2b3c4d-r12-a");
	CHECK_EQ(shf_cache_folder(SHF_FIT_FILL, SHF_ANCHOR_CENTRE, 200, 200, 1800000, 0, SHF_RADIUS_MAX + 1, 0, SHF_SOURCE_BOXART, f, sizeof f), -1);
	CHECK_EQ(shf_label_fit(SHF_FIT_FILL), SHF_FIT_CONTAIN);
	CHECK_EQ(shf_label_fit(SHF_FIT_FIT), SHF_FIT_CONTAIN);
	CHECK_EQ(shf_label_fit(SHF_FIT_NATURAL), SHF_FIT_NATURAL);
	/* A label scan sits centred where the anchor is its box art's crop (fill, fit); a contain entry's anchor places it. */
	CHECK_EQ(shf_label_anchor(SHF_FIT_FILL, SHF_ANCHOR_TOP), SHF_ANCHOR_CENTRE);
	CHECK_EQ(shf_label_anchor(SHF_FIT_FIT, SHF_ANCHOR_TOP), SHF_ANCHOR_CENTRE);
	CHECK_EQ(shf_label_anchor(SHF_FIT_FILL, SHF_ANCHOR_CENTRE), SHF_ANCHOR_CENTRE);
	CHECK_EQ(shf_label_anchor(SHF_FIT_CONTAIN, SHF_ANCHOR_TOP), SHF_ANCHOR_TOP);
	CHECK_EQ(shf_label_anchor(SHF_FIT_CONTAIN, SHF_ANCHOR_CENTRE), SHF_ANCHOR_CENTRE);
	CHECK_EQ(shf_cache_folder(SHF_FIT_CONTAIN, SHF_ANCHOR_TOP, 300, 120, 1800000, 0, 0, 1, SHF_SOURCE_LABEL, f, sizeof f), 0);
	CHECK_STR(f, "300x120-contain-top-a-label");
	CHECK_EQ(shf_cache_folder(SHF_FIT_FILL, SHF_ANCHOR_CENTRE, 200, 200, 1800000, 0, 0, 0, SHF_SOURCE_COUNT, f, sizeof f), -1);
	/* shelf.cover.source's lists. */
	CHECK_EQ(shf_source_of("boxart"), SHF_SOURCE_BOXART);
	CHECK_EQ(shf_source_of("label"), SHF_SOURCE_LABEL);
	CHECK_EQ(shf_source_of("label, boxart"), SHF_SOURCE_LABEL_BOXART);
	CHECK_EQ(shf_source_of(" boxart ,label "), SHF_SOURCE_BOXART_LABEL);
	CHECK_EQ(shf_source_of("label, label"), -1);
	CHECK_EQ(shf_source_of("label boxart"), -1);
	CHECK_EQ(shf_source_of("label,"), -1);
	CHECK_EQ(shf_source_of("cover"), -1);
	CHECK_EQ(shf_source_of(""), -1);
	CHECK_EQ(shf_source_of("label, boxart, label"), -1);
	CHECK_EQ(shf_source_of("la bel"), -1);
	CHECK_EQ(shf_source_of("labels"), -1);
	CHECK_EQ(shf_source_of("screenshot"), SHF_SOURCE_SHOT);
	const int shot = shf_source_of("screenshot,label , boxart");
	CHECK(shot > SHF_SOURCE_SHOT);
	CHECK_EQ(shf_source_pic(shot, 0), SHF_PIC_SHOT);
	CHECK_EQ(shf_source_pic(shot, 1), SHF_PIC_LABEL);
	CHECK_EQ(shf_source_pic(shot, 2), SHF_PIC_BOXART);
	CHECK_EQ(shf_source_pic(shot, 3), SHF_PIC_NONE);
	CHECK_EQ(shf_cache_folder(SHF_FIT_FILL, SHF_ANCHOR_TOP, 262, 128, 1800000, 0, 0, 0, shot, f, sizeof f), 0);
	CHECK_STR(f, "262x128-fill-top-screenshot-label-contain-centre-boxart");
	/* Every list reads back as itself, and has a folder of its own. */
	for (int i = 0; i < SHF_SOURCE_COUNT; i++) {
		CHECK_EQ(shf_source_of(shf_words_source[i]), i);
		CHECK_EQ(shf_cache_folder(SHF_FIT_FIT, SHF_ANCHOR_TOP, 9999, 9999, 1800000, 0xffffffffu, SHF_RADIUS_MAX, 1, i, f, sizeof f), 0);
		for (int k = 0; k < i; k++) {
			char g[128];
			shf_cache_folder(SHF_FIT_FIT, SHF_ANCHOR_TOP, 9999, 9999, 1800000, 0xffffffffu, SHF_RADIUS_MAX, 1, k, g, sizeof g);
			CHECK(strcmp(f, g) != 0);
		}
	}
	CHECK_EQ(shf_fnv1a((const uint8_t *)"a", 1), 0xe40c292cu); /* FNV-1a's published value for "a" */
	CHECK_EQ(shf_cache_folder(SHF_FIT_FILL, SHF_ANCHOR_CENTRE, 259, 146, 1800000, 0, 0, 0, SHF_SOURCE_BOXART, f, 10), -1);
	CHECK_EQ(shf_cache_folder(7, SHF_ANCHOR_CENTRE, 259, 146, 1800000, 0, 0, 0, SHF_SOURCE_BOXART, f, sizeof f), -1);
	/* The bars the converter checks against: the menu's layout at each step. */
	for (int step = 0; step < PP_STEPS; step++) {
		struct pp_layout l;
		pp_layout_make(pp_layout_style_for(step), step == PP_STEP_3 ? 960 : 720, step == PP_STEP_3 ? 720 : 480, &l);
		CHECK_EQ(l.title.h, shf_bars_at_step[step].title_h);
		CHECK_EQ(l.foot.h, shf_bars_at_step[step].foot_h);
		CHECK_EQ(l.lh, shf_bars_at_step[step].line_h);
		/* The converter's check of placed text items takes the body font's cell as half its line, 16 px margins and
		 * the title bar's icons at its height over 48, rounded. */
		CHECK_EQ(l.cw, shf_bars_at_step[step].line_h / 2);
		CHECK_EQ(l.margin, 16);
		CHECK_EQ(l.status_scale, (shf_bars_at_step[step].title_h + 24) / 48);
	}
}
