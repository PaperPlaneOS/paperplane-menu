/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: a theme's values, PPTHM2 (themev2.h). */
#include <stdio.h>
#include <string.h>

#include "themev2.h"

const char *const thm_trole_names[TR_COUNT] = { "title_bar", "home_name", "home_count", "home_info", "home_help", "home_status" };
const char *const thm_home_views[HV_COUNT] = { "list", "grid", "artwork", "row" };
const char *const thm_games_views[GV_COUNT] = { "list-preview", "shelf" };
const char *const thm_words_bars[THM_BARS_COUNT] = { "filled", "none" };
const char *const thm_words_line[THM_LINE_COUNT] = { "solid", "dotted", "none" };
const char *const thm_words_row[THM_ROW_COUNT] = { "bar", "rounded", "notched" };
const char *const thm_words_scroll[THM_SCROLL_COUNT] = { "bar", "none" };
const char *const thm_words_move[THM_MOVE_COUNT] = { "slide", "cut" };
const char *const thm_words_ease[THM_EASE_COUNT] = { "cubic-out", "linear" };
const char *const thm_words_tint[THM_TINT_COUNT] = { "role", "none" };
const char *const thm_words_case[THM_CASE_COUNT] = { "as-is", "upper" };
const char *const thm_words_align[THM_ALIGN_COUNT] = { "centre", "left" };
const char *const thm_words_clock[THM_CLOCK_COUNT] = { "apart", "joined" };
const char *const thm_words_icons[THM_ICONS_COUNT] = { "after", "before" };
const char *const thm_words_cart_label[THM_CART_LABEL_COUNT] = { "none", "game" };
const char *const thm_words_fit[THM_FIT_COUNT] = { "height" };
const char *const thm_body_fonts[THM_BODY_FONTS] = { "classic", "rounded", "recursive", "ubuntu", "departure" };

int thm_word(const char *const *list, int n, const char *word)
{
	for (int i = 0; i < n; i++)
		if (!strcmp(list[i], word)) return i;
	return -1;
}

void thm_hangar(struct pp_thm *t, int grid)
{
	memset(t, 0, sizeof *t);
	struct pp_roles r;
	pp_roles_hangar(&r);
	for (int i = 0; i < PP_ROLE_COUNT; i++) t->v[THM_ROLE + i] = (int32_t)pp_role_get(&r, i);
	t->v[THM_FONT_BODY] = 3; /* Ubuntu */
	t->v[THM_VIEW_HOME] = grid ? HV_GRID : HV_LIST;
	t->v[THM_VIEW_GAMES] = GV_LIST_PREVIEW;
	t->v[THM_MOVE_KIND] = THM_MOVE_SLIDE;
	t->v[THM_MOVE_MS] = 220;
	t->v[THM_MOVE_EASE] = THM_EASE_CUBIC_OUT;
	t->v[THM_MOVE_PILE] = 3;
	t->v[THM_FADE_IN_MS] = 150;
	t->v[THM_HOME_STRIPE_OPACITY] = THM_MILLION;
	t->v[THM_HOME_ICON_OPACITY_OTHER] = THM_MILLION;
}

void thm_roles(const struct pp_thm *t, struct pp_roles *out)
{
	for (int i = 0; i < PP_ROLE_COUNT; i++) pp_role_set(out, i, (pp_px)t->v[THM_ROLE + i]);
}

const char *thm_face(const struct pp_thm *t, int trole)
{
	int f = trole >= 0 && trole < TR_COUNT ? t->v[THM_FONT_FACE + trole] : 0;
	return f >= 1 && f <= THM_FACES ? t->face[f - 1] : "";
}

/* A face name: 1..THM_FACE_NAME-1 of a-z 0-9 "-" then NULs to the end, or all NULs (none): 1 named, 0 none, -1 bad. */
static int face_name(const char *n)
{
	int len = 0;
	while (len < THM_FACE_NAME && n[len]) {
		char c = n[len];
		if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return -1;
		len++;
	}
	if (len == THM_FACE_NAME) return -1;
	for (int i = len; i < THM_FACE_NAME; i++)
		if (n[i]) return -1;
	return len > 0;
}

int thm_check(const struct pp_thm *t, char *why, size_t whylen)
{
	static const struct { int k, lo, hi; } ranges[] = {
		{ THM_FONT_BODY, 0, THM_BODY_FONTS - 1 },
		{ THM_VIEW_HOME, 0, HV_COUNT - 1 }, { THM_VIEW_GAMES, 0, GV_COUNT - 1 },
		{ THM_VIEW_HOME_ASKED, 0, 1 }, { THM_VIEW_GAMES_ASKED, 0, 1 },
		{ THM_BARS, 0, THM_BARS_COUNT - 1 }, { THM_TITLE_LINE, 0, THM_LINE_COUNT - 1 }, { THM_TITLE_LINE_PX, 0, 16 },
		{ THM_ROW, 0, THM_ROW_COUNT - 1 }, { THM_BORDER, 0, 4 }, { THM_SCROLL, 0, THM_SCROLL_COUNT - 1 },
		{ THM_BG, 0, THM_BG_COUNT - 1 }, { THM_HOME_BG, 0, 1 },
		{ THM_MOVE_KIND, 0, THM_MOVE_COUNT - 1 }, { THM_MOVE_MS, 0, 600 }, { THM_MOVE_EASE, 0, THM_EASE_COUNT - 1 },
		{ THM_MOVE_PILE, 1, 16 }, { THM_FADE_IN_MS, 0, 2000 }, { THM_ICON_TINT, 0, THM_TINT_COUNT - 1 },
		{ THM_HOME_BAR_OPACITY, 0, THM_MILLION }, { THM_HOME_STRIPE_OPACITY, 0, THM_MILLION },
		{ THM_HOME_STRIPE_OPACITY_OTHER, 0, THM_MILLION }, { THM_HOME_ICON_OPACITY_OTHER, 0, THM_MILLION },
		{ THM_HOME_NAME_SHADOW, 0, THM_MILLION },
		{ THM_HOME_HELP_ALIGN, 0, THM_ALIGN_COUNT - 1 }, { THM_HOME_STATUS_CLOCK, 0, THM_CLOCK_COUNT - 1 },
		{ THM_HOME_STATUS_ICONS, 0, THM_ICONS_COUNT - 1 }, { THM_HOME_ART_FIT, 0, THM_FIT_COUNT - 1 },
		{ THM_HOME_CART_LABEL, 0, THM_CART_LABEL_COUNT - 1 },
		{ THM_HOME_STRIPES_VISIBLE, 0, 64 * THM_MILLION },
	};
	for (int i = 0; i < PP_ROLE_COUNT; i++)
		if (t->v[THM_ROLE + i] < 0 || t->v[THM_ROLE + i] > 0xFFFFFF) {
			snprintf(why, whylen, "role %s out of range", pp_role_names[i]);
			return -1;
		}
	for (unsigned i = 0; i < sizeof ranges / sizeof ranges[0]; i++) {
		int32_t v = t->v[ranges[i].k];
		if (v < ranges[i].lo || v > ranges[i].hi) {
			snprintf(why, whylen, "value %d out of range (%d)", ranges[i].k, (int)v);
			return -1;
		}
	}
	int named[THM_FACES];
	for (int f = 0; f < THM_FACES; f++)
		if ((named[f] = face_name(t->face[f])) < 0) {
			snprintf(why, whylen, "face %d: bad name", f + 1);
			return -1;
		}
	for (int r = 0; r < TR_COUNT; r++) {
		int32_t f = t->v[THM_FONT_FACE + r], px = t->v[THM_FONT_PX + r], pxl = t->v[THM_FONT_PX_LARGE + r];
		if (f < 0 || f > THM_FACES || (f > 0 && !named[f - 1])) {
			snprintf(why, whylen, "font.%s.face: no such face", thm_trole_names[r]);
			return -1;
		}
		if (px < 0 || px > 512 || pxl < 0 || pxl > 512 || t->v[THM_FONT_CASE + r] < 0 || t->v[THM_FONT_CASE + r] >= THM_CASE_COUNT) {
			snprintf(why, whylen, "font.%s: size or case out of range", thm_trole_names[r]);
			return -1;
		}
		if (f > 0 && (px < 6 || pxl < 6)) {
			snprintf(why, whylen, "font.%s: no size", thm_trole_names[r]);
			return -1;
		}
	}
	for (int k = THM_HOME_LOGO_X; k < THM_COUNT; k++)
		if (t->v[k] < -8192 || t->v[k] > 8192) {
			snprintf(why, whylen, "value %d out of range (%d)", k, (int)t->v[k]);
			return -1;
		}
	if (t->v[THM_VIEW_HOME] == HV_ARTWORK && t->v[THM_HOME_STRIPES_VISIBLE] < THM_MILLION / 4) {
		snprintf(why, whylen, "home.stripes.visible out of range");
		return -1;
	}
	return 0;
}

static uint32_t fnv1a(const uint8_t *b, size_t n)
{
	uint32_t h = 2166136261u;
	for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 16777619u;
	return h;
}

static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

int thm_encode(const struct pp_thm *t, uint8_t *out, size_t len, char *why, size_t whylen)
{
	if (len < THM_BYTES) {
		snprintf(why, whylen, "no room");
		return -1;
	}
	if (thm_check(t, why, whylen)) return -1;
	memcpy(out, THM_MAGIC, 8);
	put32(out + 8, THM_COUNT);
	put32(out + 12, THM_FACES);
	for (int i = 0; i < THM_COUNT; i++) put32(out + THM_HEAD + 4 * i, (uint32_t)t->v[i]);
	memcpy(out + THM_HEAD + 4 * THM_COUNT, t->face, sizeof t->face);
	put32(out + 16, fnv1a(out + THM_HEAD, THM_BYTES - THM_HEAD));
	return 0;
}

int thm_decode(struct pp_thm *t, const uint8_t *b, size_t len, char *why, size_t whylen)
{
	memset(t, 0, sizeof *t);
	if (len != THM_BYTES || memcmp(b, THM_MAGIC, 8)) {
		snprintf(why, whylen, "values: not PPTHM2 of this menu");
		return -1;
	}
	if (get32(b + 8) != THM_COUNT || get32(b + 12) != THM_FACES || get32(b + 16) != fnv1a(b + THM_HEAD, THM_BYTES - THM_HEAD)) {
		snprintf(why, whylen, "values: count or checksum");
		return -1;
	}
	for (int i = 0; i < THM_COUNT; i++) t->v[i] = (int32_t)get32(b + THM_HEAD + 4 * i);
	memcpy(t->face, b + THM_HEAD + 4 * THM_COUNT, sizeof t->face);
	char w[100];
	if (thm_check(t, w, sizeof w)) {
		snprintf(why, whylen, "values: %s", w);
		memset(t, 0, sizeof *t);
		return -1;
	}
	return 0;
}
