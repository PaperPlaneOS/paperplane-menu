/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: a theme's values, PPTHM2 (themev2.h). */
#include <stdio.h>
#include <string.h>

#include "themev2.h"

const char *const thm_item_names[TI_COUNT] = { "home.name", "home.count", "home.info", "home.help", "home.clock", "home.status",
                                               "games.name", "games.place", "games.clock", "games.status" };
const char *const thm_trole_names[TR_COUNT] = { "title_bar", "home.name", "home.count", "home.info", "home.help", "home.clock",
                                                "home.status", "games.name", "games.place", "games.clock", "games.status" };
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
const char *const thm_words_logo[THM_LOGO_COUNT] = { "on", "off", "light", "dark" };
const char *const thm_words_align[THM_ALIGN_COUNT] = { "left", "centre", "right" };
const char *const thm_words_area[THM_AREA_COUNT] = { "screen", "content" };
const char *const thm_words_clock[THM_CLOCK_COUNT] = { "apart", "joined" };
const char *const thm_words_icons[THM_ICONS_COUNT] = { "after", "before" };
const char *const thm_words_cart_label[THM_CART_LABEL_COUNT] = { "none", "game" };
const char *const thm_words_uses[THM_USES_COUNT] = { "none", "labels", "boxart", "labels, arcade screenshots" };
const char *const thm_words_text_size[THM_TEXT_SIZE_COUNT] = { "small", "body" };
const char *const thm_words_fit[THM_FIT_COUNT] = { "height" };
const char *const thm_body_fonts[THM_BODY_FONTS] = { "classic", "rounded", "recursive", "ubuntu", "departure" };

_Static_assert(THM_ITEM_N == TI_COUNT * TIV_COUNT, "the text items' values fill THM_ITEM_N");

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
	t->v[THM_LP_ART_VISIBLE] = t->v[THM_LP_RATING_VISIBLE] = t->v[THM_LP_SYNOPSIS_VISIBLE] = 1;
	/* Every text item in the view's own place; List + preview shows no name or place. */
	for (int i = 0; i < TI_COUNT; i++) t->v[THM_IV(i, TIV_VISIBLE)] = i != TI_GAMES_NAME && i != TI_GAMES_PLACE;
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
		{ THM_VIEW_HOME_ASKED, 0, 1 }, { THM_VIEW_GAMES_ASKED, 0, 1 }, { THM_USES, 0, THM_USES_COUNT - 1 },
		{ THM_BARS, 0, THM_BARS_COUNT - 1 }, { THM_TITLE_LINE, 0, THM_LINE_COUNT - 1 }, { THM_TITLE_LINE_PX, 0, 16 },
		{ THM_TITLE_LOGO, 0, THM_LOGO_COUNT - 1 },
		{ THM_ROW, 0, THM_ROW_COUNT - 1 }, { THM_BORDER, 0, 4 }, { THM_SCROLL, 0, THM_SCROLL_COUNT - 1 },
		{ THM_BG, 0, THM_BG_COUNT - 1 }, { THM_HOME_BG, 0, 1 },
		{ THM_MOVE_KIND, 0, THM_MOVE_COUNT - 1 }, { THM_MOVE_MS, 0, 600 }, { THM_MOVE_EASE, 0, THM_EASE_COUNT - 1 },
		{ THM_MOVE_PILE, 1, 16 }, { THM_FADE_IN_MS, 0, 2000 }, { THM_ICON_TINT, 0, THM_TINT_COUNT - 1 },
		{ THM_HOME_STRIPE_OPACITY, 0, THM_MILLION },
		{ THM_HOME_STRIPE_OPACITY_OTHER, 0, THM_MILLION }, { THM_HOME_ICON_OPACITY_OTHER, 0, THM_MILLION },
		{ THM_HOME_NAME_SHADOW, 0, THM_MILLION },
		{ THM_HOME_STATUS_CLOCK, 0, THM_CLOCK_COUNT - 1 }, { THM_HOME_STATUS_ICONS, 0, THM_ICONS_COUNT - 1 },
		{ THM_HOME_ART_FIT, 0, THM_FIT_COUNT - 1 }, { THM_HOME_CART_LABEL, 0, THM_CART_LABEL_COUNT - 1 },
		{ THM_HOME_STRIPES_VISIBLE, 0, 64 * THM_MILLION },
		{ THM_HOME_STATUS_GAP, 0, 8192 }, { THM_GAMES_STATUS_GAP, 0, 8192 },
		{ THM_GAMES_STATUS_CLOCK, 0, THM_CLOCK_COUNT - 1 }, { THM_GAMES_STATUS_ICONS, 0, THM_ICONS_COUNT - 1 },
		{ THM_HOME_HELP_MARGIN, 0, 8192 }, { THM_HOME_INFO_MARGIN, 0, 8192 },
		/* List + preview's right side */
		{ THM_LP_ART_VISIBLE, 0, 1 }, { THM_LP_ART_PLACED, 0, 1 }, { THM_LP_ART_X, 0, THM_MILLION },
		{ THM_LP_ART_Y, 0, THM_MILLION }, { THM_LP_ART_W, 0, THM_MILLION }, { THM_LP_ART_H, 0, THM_MILLION },
		{ THM_LP_RATING_VISIBLE, 0, 1 }, { THM_LP_RATING_PLACED, 0, 1 }, { THM_LP_RATING_X, 0, THM_MILLION },
		{ THM_LP_RATING_Y, 0, THM_MILLION }, { THM_LP_RATING_W, 0, THM_MILLION }, { THM_LP_RATING_H, 0, THM_MILLION },
		{ THM_LP_RATING_ALIGN, 0, THM_ALIGN_COUNT - 1 },
		{ THM_LP_SYNOPSIS_VISIBLE, 0, 1 }, { THM_LP_SYNOPSIS_PLACED, 0, 1 }, { THM_LP_SYNOPSIS_X, 0, THM_MILLION },
		{ THM_LP_SYNOPSIS_Y, 0, THM_MILLION }, { THM_LP_SYNOPSIS_W, 0, THM_MILLION }, { THM_LP_SYNOPSIS_H, 0, THM_MILLION },
	};
	/* Each text item's values. */
	static const struct { int v, lo, hi; } item_ranges[] = {
		{ TIV_PLACED, 0, 1 }, { TIV_VISIBLE, 0, 1 }, { TIV_X, -8192, 8192 }, { TIV_Y, -8192, 8192 }, { TIV_Y_LARGE, -8192, 8192 },
		{ TIV_OX, 0, THM_MILLION }, { TIV_OY, 0, THM_MILLION }, { TIV_W, 0, 8192 }, { TIV_ALIGN, 0, THM_ALIGN_COUNT - 1 },
		{ TIV_PAD_X, 0, 8192 }, { TIV_PAD_Y, 0, 8192 }, { TIV_BAR, 0, THM_MILLION },
	};
	for (int i = 0; i < TI_COUNT; i++) {
		for (unsigned k = 0; k < sizeof item_ranges / sizeof item_ranges[0]; k++) {
			int32_t v = t->v[THM_IV(i, item_ranges[k].v)];
			if (v < item_ranges[k].lo || v > item_ranges[k].hi) {
				snprintf(why, whylen, "%s: value %d out of range (%d)", thm_item_names[i], item_ranges[k].v, (int)v);
				return -1;
			}
		}
		const int32_t c = t->v[THM_IV(i, TIV_COLOUR)];
		if (c && !((c & ~0xFFFFFF) == THM_COLOUR_RGB || ((c & ~0xFFFFFF) == THM_COLOUR_ROLE && (c & 0xFFFFFF) < PP_ROLE_COUNT))) {
			snprintf(why, whylen, "%s: colour out of range", thm_item_names[i]);
			return -1;
		}
	}
	static const int preview_colours[] = { THM_LP_RATING_COLOUR, THM_LP_RATING_COLOUR_EMPTY, THM_LP_SYNOPSIS_COLOUR };
	for (unsigned i = 0; i < sizeof preview_colours / sizeof preview_colours[0]; i++) {
		const int32_t c = t->v[preview_colours[i]];
		if (c && !((c & ~0xFFFFFF) == THM_COLOUR_RGB || ((c & ~0xFFFFFF) == THM_COLOUR_ROLE && (c & 0xFFFFFF) < PP_ROLE_COUNT))) {
			snprintf(why, whylen, "value %d: colour out of range", preview_colours[i]);
			return -1;
		}
	}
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
			snprintf(why, whylen, "%s: no such face", thm_trole_names[r]);
			return -1;
		}
		if (px < 0 || px > 512 || pxl < 0 || pxl > 512 || t->v[THM_FONT_CASE + r] < 0 || t->v[THM_FONT_CASE + r] >= THM_CASE_COUNT) {
			snprintf(why, whylen, "%s: size or case out of range", thm_trole_names[r]);
			return -1;
		}
		if (f > 0 && (px < 6 || pxl < 6)) {
			snprintf(why, whylen, "%s: no size", thm_trole_names[r]);
			return -1;
		}
	}
	for (int k = THM_HOME_LOGO_X; k <= THM_HOME_ICON_SIZE_SELECTED; k++)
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

/* a * m / THM_MILLION rounded down (a, m >= 0), or up. */
static int part_down(int a, int32_t m) { return (int)((int64_t)a * m / THM_MILLION); }
static int part_up(int a, int32_t m) { return (int)(((int64_t)a * m + THM_MILLION - 1) / THM_MILLION); }

void thm_place(const struct pp_thm *t, int item, int large, int cw, int ch, struct thm_box *b)
{
	const int32_t *v = &t->v[THM_IV(item, 0)];
	const int px = v[TIV_PAD_X], py = v[TIV_PAD_Y];
	if (cw < 0) cw = 0;
	if (ch < 0) ch = 0;
	b->w = v[TIV_W] > 0 ? v[TIV_W] : cw + 2 * px;
	b->h = ch + 2 * py;
	b->x = v[TIV_X] - (item == TI_HOME_INFO ? part_up : part_down)(b->w, v[TIV_OX]);
	b->y = v[large ? TIV_Y_LARGE : TIV_Y] - part_down(b->h, v[TIV_OY]);
	if (b->x < 0) b->x = 0;
	int inner = b->w - 2 * px, tw = cw < inner ? cw : inner;
	if (tw < 0) tw = 0;
	b->tx = b->x + px + (v[TIV_ALIGN] == THM_ALIGN_CENTRE ? (inner - tw) / 2 : v[TIV_ALIGN] == THM_ALIGN_RIGHT ? inner - tw : 0);
	b->ty = b->y + py;
}

int thm_info_max(const struct pp_thm *t, int sw)
{
	return sw - 2 * t->v[THM_IV(TI_HOME_INFO, TIV_PAD_X)] - 2 * t->v[THM_HOME_INFO_MARGIN];
}

int thm_help_max(const struct pp_thm *t, int sw)
{
	const int px = t->v[THM_IV(TI_HOME_HELP, TIV_PAD_X)], margin = t->v[THM_HOME_HELP_MARGIN];
	if (t->v[THM_IV(TI_HOME_HELP, TIV_OX)] == 0) return sw - t->v[THM_IV(TI_HOME_HELP, TIV_X)] - px - margin;
	return sw - 2 * px - 2 * margin;
}

/* s in capitals (a-z and the Latin-1 letters U+00E0..U+00FE but U+00F7), into buf, when upper. */
static const char *cased(int upper, const char *s, char *buf, size_t len)
{
	if (!upper) return s;
	size_t i = 0;
	for (; s[i] && i + 1 < len; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c >= 'a' && c <= 'z') c -= 32;
		else if (i > 0 && (unsigned char)s[i - 1] == 0xC3 && c >= 0xA0 && c <= 0xBE && c != 0xB7) c -= 0x20;
		buf[i] = (char)c;
	}
	buf[i] = 0;
	return buf;
}

/* join's "%s" (or "%1$s", "%2$s") replaced by a and b. */
static void join2(const char *fmt, const char *a, const char *b, char *out, size_t len)
{
	size_t o = 0;
	int next = 0;
	for (const char *p = fmt; *p && o + 1 < len;) {
		const char *arg = NULL;
		if (p[0] == '%' && p[1] == 's') {
			arg = next++ ? b : a;
			p += 2;
		} else if (p[0] == '%' && (p[1] == '1' || p[1] == '2') && p[2] == '$' && p[3] == 's') {
			arg = p[1] == '1' ? a : b;
			p += 4;
		} else {
			out[o++] = *p++;
			continue;
		}
		for (; *arg && o + 1 < len; arg++) out[o++] = *arg;
	}
	out[o] = 0;
}

static int overlap(const struct thm_box *a, const struct thm_box *b)
{
	return a->x < b->x + b->w && b->x < a->x + a->w && a->y < b->y + b->h && b->y < a->y + a->h;
}

int thm_home_check(const struct pp_thm *t, int w, int h, int large, const struct thm_measure *m, const struct thm_texts *x,
                   char *why, size_t whylen)
{
#define RULE(cond, ...) do { if (!(cond)) { snprintf(why, whylen, __VA_ARGS__); return -1; } } while (0)
#define V(k) (t->v[k])
#define SHOWN(i) (V(THM_IV(i, TIV_VISIBLE)) != 0)
	const int rowv = V(THM_VIEW_HOME) == HV_ROW;
	if (!rowv && V(THM_VIEW_HOME) != HV_ARTWORK) return 0;
	const int joined = V(THM_HOME_STATUS_CLOCK) == THM_CLOCK_JOINED, gap = V(THM_HOME_STATUS_GAP);
	const int clock_role = joined ? TR_HOME_STATUS : TR_HOME_CLOCK, count_role = rowv ? TR_HOME_COUNT : TR_HOME_INFO;
	struct thm_box box[TI_COUNT];
	int item[TI_COUNT], n = 0;
	char buf[400], up[200];
	int clock_w = 0;
	for (int i = 0; i < x->nclocks; i++) {
		const int cw = m->width(m->u, clock_role, x->clocks[i]);
		if (cw > clock_w) clock_w = cw;
	}
	/* The status: its widest text and icons, the clock first when joined. */
	if (SHOWN(TI_HOME_STATUS)) {
		int stw = m->width(m->u, TR_HOME_STATUS, THM_STATUS_TEXT) + gap + THM_STATUS_ICONS_W;
		if (joined) stw += clock_w + gap;
		const int lh = m->height(m->u, TR_HOME_STATUS);
		thm_place(t, TI_HOME_STATUS, large, stw, lh > THM_STATUS_ICONS_H ? lh : THM_STATUS_ICONS_H, &box[n]);
		item[n++] = TI_HOME_STATUS;
	}
	if (!joined && SHOWN(TI_HOME_CLOCK)) {
		thm_place(t, TI_HOME_CLOCK, large, clock_w, m->height(m->u, TR_HOME_CLOCK), &box[n]);
		item[n++] = TI_HOME_CLOCK;
	}
	if (rowv && SHOWN(TI_HOME_NAME)) {
		const int boxed = V(THM_IV(TI_HOME_NAME, TIV_W)), inner = boxed - 2 * V(THM_IV(TI_HOME_NAME, TIV_PAD_X));
		int widest = 0;
		for (int i = 0; i < x->ntitles; i++) {
			const char *name = cased(V(THM_FONT_CASE + TR_HOME_NAME) == THM_CASE_UPPER, x->titles[i], up, sizeof up);
			const int nw = m->width(m->u, TR_HOME_NAME, name);
			RULE(!boxed || nw <= inner, "a name does not fit home.name's size");
			if (nw > widest) widest = nw;
		}
		thm_place(t, TI_HOME_NAME, large, widest, m->height(m->u, TR_HOME_NAME), &box[n]);
		item[n++] = TI_HOME_NAME;
	}
	if (rowv && SHOWN(TI_HOME_COUNT)) {
		thm_place(t, TI_HOME_COUNT, large, m->width(m->u, TR_HOME_COUNT, x->count), m->height(m->u, TR_HOME_COUNT), &box[n]);
		item[n++] = TI_HOME_COUNT;
	}
	if (!rowv && SHOWN(TI_HOME_INFO)) {
		const int max = thm_info_max(t, w);
		int widest = 0;
		for (int i = 0; i < x->ntitles; i++) {
			join2(x->join, x->titles[i], x->count, buf, sizeof buf);
			const int lw = m->width(m->u, TR_HOME_INFO, buf);
			RULE(lw <= max, "a name and count do not fit their line");
			if (lw > widest) widest = lw;
		}
		thm_place(t, TI_HOME_INFO, large, widest, m->height(m->u, TR_HOME_INFO), &box[n]);
		item[n++] = TI_HOME_INFO;
	}
	if (SHOWN(TI_HOME_HELP)) {
		const int max = thm_help_max(t, w);
		int widest = 0;
		for (int i = 0; i < x->nhints; i++) {
			const int hw = m->help_width(m->u, x->hints[i], max);
			RULE(hw <= max, "the help does not fit the screen");
			if (hw > widest) widest = hw;
		}
		thm_place(t, TI_HOME_HELP, large, widest, m->height(m->u, TR_HOME_HELP), &box[n]);
		item[n++] = TI_HOME_HELP;
	}
	/* Each on the screen and clear of the others. */
	for (int i = 0; i < n; i++) {
		const struct thm_box *b = &box[i];
		RULE(b->x >= 0 && b->y >= 0 && b->x + b->w <= w && b->y + b->h <= h, "%s is off the screen", thm_item_names[item[i]]);
		for (int j = 0; j < i; j++) RULE(!overlap(&box[j], b), "%s reaches %s", thm_item_names[item[j]], thm_item_names[item[i]]);
	}
	if (rowv) { /* the icons: a band across the screen */
		const int big = V(THM_HOME_ICON_SIZE_SELECTED), small = V(THM_HOME_ICON_SIZE);
		const int top = V(THM_HOME_ROW_Y) - big / 2, bottom = V(THM_HOME_ROW_Y) + big / 2;
		for (int i = 0; i < n; i++) RULE(box[i].y >= bottom || box[i].y + box[i].h <= top, "%s reaches the icons", thm_item_names[item[i]]);
		RULE(small <= big && V(THM_HOME_ROW_STEP) >= small, "the icons overlap");
	} else { /* the logo box: a band across the screen */
		const int top = V(THM_HOME_LOGO_Y) - V(THM_HOME_LOGO_H) / 2, bottom = top + V(THM_HOME_LOGO_H);
		RULE(top >= 0 && bottom <= h, "the logo is off the screen");
		for (int i = 0; i < n; i++) RULE(box[i].y >= bottom || box[i].y + box[i].h <= top, "%s reaches the logo", thm_item_names[item[i]]);
		for (int i = 0; i < x->ntitles; i++)
			RULE(m->width(m->u, TR_HOME_NAME, x->titles[i]) <= V(THM_HOME_LOGO_W) || m->width(m->u, TR_HOME_INFO, x->titles[i]) <= V(THM_HOME_LOGO_W),
			     "a name does not fit the logo box");
	}
	if (x->need_cover) { /* every text of the view has its glyphs in its role's atlases */
		RULE(m->covers(m->u, count_role, x->count), "the count has a character its atlas lacks");
		for (int i = 0; i < x->nclocks; i++) RULE(m->covers(m->u, clock_role, x->clocks[i]), "the clock has a character its atlas lacks");
		for (int i = 0; i < x->nosd; i++) RULE(m->covers(m->u, clock_role, x->osd[i]), "the clock has a character its atlas lacks");
		for (int i = 0; i < x->nhints; i++) RULE(m->covers(m->u, TR_HOME_HELP, x->hints[i]), "the help has a character its atlas lacks");
		for (int i = 0; i < x->ntitles; i++) {
			const char *name = rowv ? cased(V(THM_FONT_CASE + TR_HOME_NAME) == THM_CASE_UPPER, x->titles[i], up, sizeof up) : x->titles[i];
			RULE(m->covers(m->u, TR_HOME_NAME, name) && (rowv || m->covers(m->u, TR_HOME_INFO, name)), "a name has a character its atlas lacks");
		}
	}
	return 0;
#undef RULE
#undef V
#undef SHOWN
}
