/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: a theme's per-system backgrounds (themebg.h). */
#include <stdio.h>
#include <string.h>

#include "themebg.h"

const char *const tbg_words_change[TBG_CHANGE_COUNT] = { "fade", "cut" };

static uint32_t fnv1a(const uint8_t *b, size_t n)
{
	uint32_t h = 2166136261u;
	for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 16777619u;
	return h;
}

static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

/* 1..TBG_KEY-1 of A-Z a-z 0-9 _, NULs to the end. */
static int key_ok(const char *k)
{
	size_t n = 0;
	while (n < TBG_KEY && k[n]) {
		const char c = k[n++];
		if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return 0;
	}
	if (!n || n == TBG_KEY) return 0;
	for (size_t i = n; i < TBG_KEY; i++)
		if (k[i]) return 0;
	return 1;
}

int tbg_check(const struct tbg *t, char *why, size_t whylen)
{
	if (t->n < 1 || t->n > TBG_MAX_ENTRIES || t->npics < 1 || t->npics > TBG_MAX_PICS || t->change < 0 || t->change >= TBG_CHANGE_COUNT) {
		snprintf(why, whylen, "bg/systems: a count out of range");
		return -1;
	}
	int used = 0;
	for (int i = 0; i < t->n; i++) {
		const struct tbg_entry *e = &t->e[i];
		if (!key_ok(e->key)) {
			snprintf(why, whylen, "bg/systems: entry %d: bad key", i);
			return -1;
		}
		for (int j = 0; j < i; j++)
			if (!memcmp(t->e[j].key, e->key, TBG_KEY)) {
				snprintf(why, whylen, "bg/systems: %.*s twice", TBG_KEY, e->key);
				return -1;
			}
		if (e->games > t->npics || e->home > t->npics) {
			snprintf(why, whylen, "bg/systems: %.*s: no such picture", TBG_KEY, e->key);
			return -1;
		}
		used |= e->games || e->home;
	}
	if (!used) {
		snprintf(why, whylen, "bg/systems: no picture named");
		return -1;
	}
	return 0;
}

long tbg_encode(const struct tbg *t, uint8_t *out, size_t len, char *why, size_t whylen)
{
	if (tbg_check(t, why, whylen)) return -1;
	const size_t need = TBG_BYTES(t->n);
	if (len < need) {
		snprintf(why, whylen, "no room");
		return -1;
	}
	memset(out, 0, need);
	memcpy(out, TBG_MAGIC, 8);
	put32(out + 8, (uint32_t)t->n);
	put32(out + 12, (uint32_t)t->npics);
	put32(out + 16, (uint32_t)t->change);
	for (int i = 0; i < t->n; i++) {
		uint8_t *e = out + TBG_HEAD + (size_t)TBG_ENTRY * i;
		memcpy(e, t->e[i].key, TBG_KEY);
		e[TBG_KEY] = (uint8_t)t->e[i].games;
		e[TBG_KEY + 1] = (uint8_t)(t->e[i].games >> 8);
		e[TBG_KEY + 2] = (uint8_t)t->e[i].home;
		e[TBG_KEY + 3] = (uint8_t)(t->e[i].home >> 8);
	}
	put32(out + 20, fnv1a(out + TBG_HEAD, need - TBG_HEAD));
	return (long)need;
}

int tbg_decode(struct tbg *t, const uint8_t *b, size_t len, char *why, size_t whylen)
{
	memset(t, 0, sizeof *t);
	if (len < TBG_HEAD || memcmp(b, TBG_MAGIC, 8)) {
		snprintf(why, whylen, "bg/systems: not PPBGS1");
		return -1;
	}
	const uint32_t n = get32(b + 8);
	if (n < 1 || n > TBG_MAX_ENTRIES || len != TBG_BYTES(n) || get32(b + 20) != fnv1a(b + TBG_HEAD, len - TBG_HEAD)) {
		snprintf(why, whylen, "bg/systems: size or checksum");
		return -1;
	}
	t->n = (int)n;
	t->npics = (int)get32(b + 12);
	t->change = (int)get32(b + 16);
	if (get32(b + 12) > TBG_MAX_PICS || get32(b + 16) >= TBG_CHANGE_COUNT) t->npics = 0; /* refused by tbg_check below */
	for (uint32_t i = 0; i < n; i++) {
		const uint8_t *e = b + TBG_HEAD + (size_t)TBG_ENTRY * i;
		memcpy(t->e[i].key, e, TBG_KEY);
		t->e[i].games = (uint16_t)(e[TBG_KEY] | e[TBG_KEY + 1] << 8);
		t->e[i].home = (uint16_t)(e[TBG_KEY + 2] | e[TBG_KEY + 3] << 8);
	}
	if (tbg_check(t, why, whylen)) {
		memset(t, 0, sizeof *t);
		return -1;
	}
	return 0;
}

const struct tbg_entry *tbg_find(const struct tbg *t, const char *key)
{
	if (!key || strlen(key) >= TBG_KEY) return NULL;
	for (int i = 0; i < t->n; i++)
		if (!strncmp(t->e[i].key, key, TBG_KEY)) return &t->e[i];
	return NULL;
}

int tbg_ring_slot(const struct tbg_slot *s, int n, int pic)
{
	int free_slot = -1, oldest = -1;
	for (int i = 0; i < n; i++) {
		if (s[i].pic == pic) return i;
		if (!s[i].pic) {
			if (free_slot < 0) free_slot = i;
		} else if (s[i].ready && !s[i].pinned && (oldest < 0 || s[i].used < s[oldest].used)) {
			oldest = i;
		}
	}
	return free_slot >= 0 ? free_slot : oldest;
}
