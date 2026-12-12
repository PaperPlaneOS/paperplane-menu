/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the Shelf's values, PPSHLF1 (shelfv.h). */
#include <stdio.h>
#include <string.h>

#include "shelfv.h"
#include "themev2.h"

const char *const shf_words_fit[SHF_FIT_COUNT] = { "fill", "fit", "natural" };
const char *const shf_words_anchor[SHF_ANCHOR_COUNT] = { "centre", "top" };
const char *const shf_words_ledge[SHF_LEDGE_COUNT] = { "line", "none" };
const char *const shf_words_marker[SHF_MARKER_COUNT] = { "bar", "none" };
const char *const shf_words_launch[SHF_LAUNCH_COUNT] = { "fade", "insert", "zoom" };
const char *const shf_words_dir[SHF_DIR_COUNT] = { "down", "up" };
const char *const shf_words_ease[SHF_EASE_COUNT] = { "linear", "in", "out", "in-out" };
const char *const shf_words_return[SHF_RETURN_COUNT] = { "none", "eject" };

/* layout.c pp_layout_make at each step: the title bar (title font + 2 x 8), the footer (body line + 2 x 4), the body
 * font's line. */
const struct shf_bars shf_bars_at_step[3] = { { 48, 32, 24 }, { 64, 40, 32 }, { 80, 56, 48 } };

const struct shf_entry *shf_entry(const struct shf_values *s, const char *key)
{
	const struct shf_entry *def = NULL;
	for (int i = 0; i < s->n; i++) {
		if (!strcmp(s->ent[i].key, key)) return &s->ent[i];
		if (!strcmp(s->ent[i].key, SHF_DEFAULT_KEY)) def = &s->ent[i];
	}
	return def;
}

/* A key: 1..SHF_KEY-1 of A-Z a-z 0-9 _ then NULs to the end, or all NULs: 1 named, 0 none, -1 bad. */
static int key_name(const char *n)
{
	int len = 0;
	while (len < SHF_KEY && n[len]) {
		char c = n[len];
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) return -1;
		len++;
	}
	if (len == SHF_KEY) return -1;
	for (int i = len; i < SHF_KEY; i++)
		if (n[i]) return -1;
	return len > 0;
}

int shf_check(const struct shf_values *s, char *why, size_t whylen)
{
	static const struct { int k, lo, hi; } ranges[] = {
		{ SHF_FRAME_W, 1, 8192 }, { SHF_COVER_W, 1, 8192 }, { SHF_COVER_H, 1, 8192 },
		{ SHF_FIT, 0, SHF_FIT_COUNT - 1 }, { SHF_ANCHOR, 0, SHF_ANCHOR_COUNT - 1 },
		{ SHF_MAX_ASPECT, THM_MILLION / 4, 8 * THM_MILLION }, { SHF_BORDER, 0, 4 },
		{ SHF_SIDE_SCALE, THM_MILLION / 10, THM_MILLION }, { SHF_SIDE_OPACITY, 0, THM_MILLION },
		{ SHF_GAP, 0, 8192 }, { SHF_Y, SHF_AUTO, 8192 },
		{ SHF_LEDGE, 0, SHF_LEDGE_COUNT - 1 }, { SHF_MARKER, 0, SHF_MARKER_COUNT - 1 },
		{ SHF_NAME, 0, 1 }, { SHF_POSITION, 0, 1 }, { SHF_LABEL_NAME, 0, 1 },
		{ SHF_LAUNCH, 0, SHF_LAUNCH_COUNT - 1 }, { SHF_LAUNCH_DIR, 0, SHF_DIR_COUNT - 1 },
		{ SHF_LAUNCH_DISTANCE, SHF_AUTO, 8192 }, { SHF_LAUNCH_MS, SHF_LAUNCH_MS_MIN, SHF_LAUNCH_MS_MAX },
		{ SHF_LAUNCH_EASE, 0, SHF_EASE_COUNT - 1 }, { SHF_RETURN, 0, SHF_RETURN_COUNT - 1 },
		{ SHF_RETURN_MS, SHF_RETURN_MS_MIN, SHF_RETURN_MS_MAX }, { SHF_SLOT_Y, SHF_AUTO, 8192 },
		{ SHF_SLOT, 0, SHF_SLOT_BACK | SHF_SLOT_FRONT | SHF_SLOT_PLUGGED }, { SHF_SLOT_H, 0, 8192 },
	};
	for (unsigned i = 0; i < sizeof ranges / sizeof ranges[0]; i++) {
		int32_t v = s->v[ranges[i].k];
		if (v < ranges[i].lo || v > ranges[i].hi) {
			snprintf(why, whylen, "shelf value %d out of range (%d)", ranges[i].k, (int)v);
			return -1;
		}
	}
	if ((s->v[SHF_SLOT] != 0) != (s->v[SHF_SLOT_H] > 0)) {
		snprintf(why, whylen, "shelf slot height");
		return -1;
	}
	if (s->n < 1 || s->n > SHF_MAX_ENTRIES) {
		snprintf(why, whylen, "shelf entries: %d", s->n);
		return -1;
	}
	int has_default = 0;
	for (int i = 0; i < s->n; i++) {
		const struct shf_entry *e = &s->ent[i];
		const int32_t *x = e->e;
		if (key_name(e->key) != 1 || key_name(e->frame_key) < 0 || key_name(e->label_key) < 0 || key_name(e->slot_key) < 0) {
			snprintf(why, whylen, "shelf entry %d: bad key", i);
			return -1;
		}
		for (int j = 0; j < i; j++)
			if (!strcmp(s->ent[j].key, e->key)) {
				snprintf(why, whylen, "shelf entry %s twice", e->key);
				return -1;
			}
		if (!strcmp(e->key, SHF_DEFAULT_KEY)) has_default = 1;
		const int framed = e->frame_key[0] != 0;
		int bad = x[SHF_E_FLAGS] < 0 || x[SHF_E_FLAGS] > (SHF_SLOT_BACK | SHF_SLOT_FRONT | SHF_OVERLAY | SHF_MASK) ||
		          ((x[SHF_E_FLAGS] & (SHF_SLOT_BACK | SHF_SLOT_FRONT)) && !e->slot_key[0]) ||
		          ((x[SHF_E_FLAGS] & (SHF_OVERLAY | SHF_MASK)) && !framed) || (!(x[SHF_E_FLAGS] & SHF_MASK) && x[SHF_E_MASK_HASH]) ||
		          x[SHF_E_FIT] < 0 || x[SHF_E_FIT] >= SHF_FIT_COUNT || x[SHF_E_ANCHOR] < 0 || x[SHF_E_ANCHOR] >= SHF_ANCHOR_COUNT ||
		          x[SHF_E_SHAPE_W] < 0 || x[SHF_E_SHAPE_W] > 64 || x[SHF_E_SHAPE_H] < 0 || x[SHF_E_SHAPE_H] > 64 ||
		          (x[SHF_E_SHAPE_W] == 0) != (x[SHF_E_SHAPE_H] == 0) ||
		          ((framed || x[SHF_E_SHAPE_W]) && x[SHF_E_FIT] == SHF_FIT_NATURAL) ||
		          x[SHF_E_LAUNCH] < 0 || x[SHF_E_LAUNCH] >= SHF_LAUNCH_COUNT || x[SHF_E_RETURN] < 0 || x[SHF_E_RETURN] >= SHF_RETURN_COUNT;
		for (int z = 0; z < 2 && !bad; z++) {
			const int ww = x[SHF_E_WIN_W + z], wh = x[SHF_E_WIN_H + z], fw = x[SHF_E_FRAME_W + z], fh = x[SHF_E_FRAME_H + z];
			const int cx = x[SHF_E_COVER_X + z], cy = x[SHF_E_COVER_Y + z];
			bad = ww < 1 || wh < 1 || ww > 8192 || wh > 8192;
			if (framed) bad = bad || fw < 1 || fh < 1 || fw > 8192 || fh > 8192 || cx < 0 || cy < 0 || cx + ww > fw || cy + wh > fh;
			else bad = bad || fw || fh || cx || cy;
		}
		if (bad) {
			snprintf(why, whylen, "shelf entry %s out of range", e->key);
			return -1;
		}
	}
	if (!has_default) {
		snprintf(why, whylen, "shelf: no %s entry", SHF_DEFAULT_KEY);
		return -1;
	}
	return 0;
}

uint32_t shf_fnv1a(const uint8_t *b, size_t n)
{
	uint32_t h = 2166136261u;
	for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 16777619u;
	return h;
}
#define fnv1a shf_fnv1a

static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

long shf_encode(const struct shf_values *s, uint8_t *out, size_t len, char *why, size_t whylen)
{
	if (shf_check(s, why, whylen)) return -1;
	const size_t need = SHF_BYTES(s->n);
	if (len < need) {
		snprintf(why, whylen, "no room");
		return -1;
	}
	memset(out, 0, need);
	memcpy(out, SHF_MAGIC, 8);
	put32(out + 8, SHF_COUNT);
	put32(out + 12, (uint32_t)s->n);
	for (int i = 0; i < SHF_COUNT; i++) put32(out + SHF_HEAD + 4 * i, (uint32_t)s->v[i]);
	uint8_t *p = out + SHF_HEAD + 4 * SHF_COUNT;
	for (int i = 0; i < s->n; i++, p += SHF_ENTRY_BYTES) {
		const struct shf_entry *e = &s->ent[i];
		memcpy(p, e->key, SHF_KEY);
		memcpy(p + SHF_KEY, e->frame_key, SHF_KEY);
		memcpy(p + 2 * SHF_KEY, e->label_key, SHF_KEY);
		memcpy(p + 3 * SHF_KEY, e->slot_key, SHF_KEY);
		for (int k = 0; k < SHF_E_COUNT; k++) put32(p + 4 * SHF_KEY + 4 * k, (uint32_t)e->e[k]);
	}
	put32(out + 16, fnv1a(out + SHF_HEAD, need - SHF_HEAD));
	return (long)need;
}

int shf_decode(struct shf_values *s, const uint8_t *b, size_t len, char *why, size_t whylen)
{
	memset(s, 0, sizeof *s);
	if (len < SHF_HEAD || memcmp(b, SHF_MAGIC, 8)) {
		snprintf(why, whylen, "shelf: not PPSHLF1");
		return -1;
	}
	const uint32_t n = get32(b + 12);
	if (get32(b + 8) != SHF_COUNT || n < 1 || n > SHF_MAX_ENTRIES || len != SHF_BYTES(n) ||
	    get32(b + 16) != fnv1a(b + SHF_HEAD, len - SHF_HEAD)) {
		snprintf(why, whylen, "shelf: count, size or checksum");
		return -1;
	}
	for (int i = 0; i < SHF_COUNT; i++) s->v[i] = (int32_t)get32(b + SHF_HEAD + 4 * i);
	s->n = (int)n;
	const uint8_t *p = b + SHF_HEAD + 4 * SHF_COUNT;
	for (int i = 0; i < s->n; i++, p += SHF_ENTRY_BYTES) {
		struct shf_entry *e = &s->ent[i];
		memcpy(e->key, p, SHF_KEY);
		memcpy(e->frame_key, p + SHF_KEY, SHF_KEY);
		memcpy(e->label_key, p + 2 * SHF_KEY, SHF_KEY);
		memcpy(e->slot_key, p + 3 * SHF_KEY, SHF_KEY);
		for (int k = 0; k < SHF_E_COUNT; k++) e->e[k] = (int32_t)get32(p + 4 * SHF_KEY + 4 * k);
	}
	char w[100];
	if (shf_check(s, w, sizeof w)) {
		snprintf(why, whylen, "%s", w);
		memset(s, 0, sizeof *s);
		return -1;
	}
	return 0;
}

void shf_place(const struct shf_values *s, int w, int h, int top, int bottom, int line_h, int tall, struct shf_geo *g)
{
	(void)w;
	(void)h;
	const int ledge = s->v[SHF_LEDGE] == SHF_LEDGE_LINE || s->v[SHF_MARKER] == SHF_MARKER_BAR ? SHF_LEDGE_PX : 0;
	const int lines = (s->v[SHF_NAME] ? 1 : 0) + (s->v[SHF_POSITION] ? 1 : 0);
	/* The cart, a gap, the ledge, a gap, the lines. */
	const int block = tall + SHF_LINE_GAP / 2 + ledge + (lines ? SHF_LINE_GAP + lines * line_h : 0);
	g->cart_y = s->v[SHF_Y] != SHF_AUTO ? s->v[SHF_Y] : top + (bottom - top - block) / 2;
	g->ledge_y = g->cart_y + tall + SHF_LINE_GAP / 2;
	int y = g->ledge_y + ledge + SHF_LINE_GAP;
	g->name_y = g->place_y = -1;
	if (s->v[SHF_NAME]) {
		g->name_y = y;
		y += line_h;
	}
	if (s->v[SHF_POSITION]) {
		g->place_y = y;
		y += line_h;
	}
	g->bottom = lines ? y : g->ledge_y + ledge;
	g->slot_y = s->v[SHF_SLOT_Y] != SHF_AUTO ? s->v[SHF_SLOT_Y] : g->bottom + SHF_LINE_GAP;
}

int shf_cache_folder(int fit, int anchor, int win_w, int win_h, int32_t max_aspect, uint32_t mask_hash, char *out, size_t len)
{
	int n;
	if (fit == SHF_FIT_NATURAL) {
		/* The widest shape as a short decimal: 1.8, 1.75, 2 */
		char a[24];
		snprintf(a, sizeof a, "%d.%06d", (int)(max_aspect / THM_MILLION), (int)(max_aspect % THM_MILLION));
		size_t k = strlen(a);
		while (k && a[k - 1] == '0') a[--k] = 0;
		if (k && a[k - 1] == '.') a[--k] = 0;
		n = snprintf(out, len, "natural-%d-%s", win_h, a);
	} else {
		if (fit < 0 || fit >= SHF_FIT_COUNT || anchor < 0 || anchor >= SHF_ANCHOR_COUNT) return -1;
		if (mask_hash)
			n = snprintf(out, len, "%dx%d-%s-%s-m%08x", win_w, win_h, shf_words_fit[fit], shf_words_anchor[anchor], (unsigned)mask_hash);
		else
			n = snprintf(out, len, "%dx%d-%s-%s", win_w, win_h, shf_words_fit[fit], shf_words_anchor[anchor]);
	}
	return n > 0 && (size_t)n < len ? 0 : -1;
}
