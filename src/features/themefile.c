/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: a carousel theme's file (themefile.h). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "themefile.h"

static const char *const W_LAYOUT[] = { "stripes", "row", NULL };
static const char *const W_MOVE[] = { "mix", "cut", NULL };
static const char *const W_EASE[] = { "cubic-out", "linear", NULL };
static const char *const W_FIT[] = { "height", NULL };
static const char *const W_ALIGN[] = { "centre", "left", NULL };
static const char *const W_CLOCK[] = { "apart", "joined", NULL };
static const char *const W_ICONS[] = { "after", "before", NULL };
static const char *const W_CASE[] = { "as-is", "upper", NULL };

#define M TF_MILLION
/* kind: f a number (millionths), i a whole number, c a colour, w a word from words, n a name, p a file
 * name pattern. where: g per theme (a value), t per theme (a string), s per shape. scope: A every layout, S stripes,
 * R row, C every layout with the clock apart (status.clock). axis: a per-shape number's fraction of the screen's
 * width (x) or height (y), which a [size] section may give in pixels; 0 none. */
static const struct key {
	const char *name;
	char kind, where, scope, axis;
	int idx;
	int32_t lo, hi;
	const char *const *words;
} KEYS[] = {
	{ "format", 'i', 'g', 'A', 0, TF_FORMAT, 1, 1, NULL },
	{ "shapes", 'i', 'g', 'A', 0, TF_SHAPES, 1, TF_MAX_SHAPES, NULL },
	{ "layout", 'w', 'g', 'A', 0, TF_LAYOUT, 0, 0, W_LAYOUT },
	{ "background", 'c', 'g', 'A', 0, TF_BACKGROUND, 0, 0, NULL },
	{ "stripe.opacity", 'f', 'g', 'S', 0, TF_STRIPE_OPACITY, 0, M, NULL },
	{ "stripe.opacity_other", 'f', 'g', 'S', 0, TF_STRIPE_OPACITY_OTHER, 0, M, NULL },
	{ "fade_in_ms", 'i', 'g', 'A', 0, TF_FADE_IN_MS, 0, 2000, NULL },
	{ "move.kind", 'w', 'g', 'A', 0, TF_MOVE_KIND, 0, 0, W_MOVE },
	{ "move.ease", 'w', 'g', 'A', 0, TF_MOVE_EASE, 0, 0, W_EASE },
	{ "move.ms", 'i', 'g', 'A', 0, TF_MOVE_MS, 0, 2000, NULL },
	{ "move.pile", 'i', 'g', 'A', 0, TF_MOVE_PILE, 1, 10, NULL },
	{ "bar.colour", 'c', 'g', 'A', 0, TF_BAR_COLOUR, 0, 0, NULL },
	{ "bar.opacity", 'f', 'g', 'A', 0, TF_BAR_OPACITY, 0, M, NULL },
	{ "text.colour", 'c', 'g', 'A', 0, TF_TEXT_COLOUR, 0, 0, NULL },
	{ "help.text_colour", 'c', 'g', 'A', 0, TF_HELP_TEXT_COLOUR, 0, 0, NULL },
	{ "help.button_colour", 'c', 'g', 'A', 0, TF_HELP_BUTTON_COLOUR, 0, 0, NULL },
	{ "help.message_colour", 'c', 'g', 'A', 0, TF_HELP_MESSAGE_COLOUR, 0, 0, NULL },
	{ "help.align", 'w', 'g', 'A', 0, TF_HELP_ALIGN, 0, 0, W_ALIGN },
	{ "status.clock", 'w', 'g', 'A', 0, TF_STATUS_CLOCK, 0, 0, W_CLOCK },
	{ "status.icons", 'w', 'g', 'A', 0, TF_STATUS_ICONS, 0, 0, W_ICONS },
	{ "status.icon_colour", 'c', 'g', 'R', 0, TF_STATUS_ICON_COLOUR, 0, 0, NULL },
	{ "name.shadow", 'f', 'g', 'A', 0, TF_NAME_SHADOW, 0, M, NULL },
	{ "name.case", 'w', 'g', 'R', 0, TF_NAME_CASE, 0, 0, W_CASE },
	{ "count.colour", 'c', 'g', 'R', 0, TF_COUNT_COLOUR, 0, 0, NULL },
	{ "art.fit", 'w', 'g', 'S', 0, TF_ART_FIT, 0, 0, W_FIT },
	{ "art.opacity", 'f', 'g', 'S', 0, TF_ART_OPACITY, 0, M, NULL },
	{ "font.help.face", 'n', 't', 'A', 0, TF_FONT_FACE + TF_ROLE_HELP, 0, 0, NULL },
	{ "font.status.face", 'n', 't', 'A', 0, TF_FONT_FACE + TF_ROLE_STATUS, 0, 0, NULL },
	{ "font.info.face", 'n', 't', 'A', 0, TF_FONT_FACE + TF_ROLE_INFO, 0, 0, NULL },
	{ "font.name.face", 'n', 't', 'A', 0, TF_FONT_FACE + TF_ROLE_NAME, 0, 0, NULL },
	{ "files.art", 'p', 't', 'S', 0, TF_FILES_ART, 0, 0, NULL },
	{ "files.logo", 'p', 't', 'S', 0, TF_FILES_LOGO, 0, 0, NULL },
	{ "files.icon", 'p', 't', 'R', 0, TF_FILES_ICON, 0, 0, NULL },
	{ "files.icon_selected", 'p', 't', 'R', 0, TF_FILES_ICON_SELECTED, 0, 0, NULL },
	{ "files.background", 'p', 't', 'R', 0, TF_FILES_BACKGROUND, 0, 0, NULL },
	{ "files.font", 'p', 't', 'A', 0, TF_FILES_FONT, 0, 0, NULL },
	{ "files.fallback", 'n', 't', 'A', 0, TF_FILES_FALLBACK, 0, 0, NULL },
	{ "files.settings", 'n', 't', 'A', 0, TF_FILES_SETTINGS, 0, 0, NULL },
	{ "files.pack", 'p', 't', 'A', 0, TF_FILES_PACK, 0, 0, NULL },
	{ "font.help.size", 'f', 's', 'A', 'y', TF_FONT_SIZE + TF_ROLE_HELP, M / 100, M * 3 / 10, NULL },
	{ "font.status.size", 'f', 's', 'A', 'y', TF_FONT_SIZE + TF_ROLE_STATUS, M / 100, M * 3 / 10, NULL },
	{ "font.info.size", 'f', 's', 'A', 'y', TF_FONT_SIZE + TF_ROLE_INFO, M / 100, M * 3 / 10, NULL },
	{ "font.name.size", 'f', 's', 'A', 'y', TF_FONT_SIZE + TF_ROLE_NAME, M / 100, M * 3 / 10, NULL },
	{ "font.help.size_large", 'f', 's', 'A', 'y', TF_FONT_SIZE_LARGE + TF_ROLE_HELP, M / 100, M * 3 / 10, NULL },
	{ "font.status.size_large", 'f', 's', 'A', 'y', TF_FONT_SIZE_LARGE + TF_ROLE_STATUS, M / 100, M * 3 / 10, NULL },
	{ "font.info.size_large", 'f', 's', 'A', 'y', TF_FONT_SIZE_LARGE + TF_ROLE_INFO, M / 100, M * 3 / 10, NULL },
	{ "font.name.size_large", 'f', 's', 'A', 'y', TF_FONT_SIZE_LARGE + TF_ROLE_NAME, M / 100, M * 3 / 10, NULL },
	{ "stripes.visible", 'f', 's', 'S', 0, TF_VISIBLE, M / 2, 20 * M, NULL },
	{ "logo.x", 'f', 's', 'S', 'x', TF_LOGO_X, 0, M, NULL },
	{ "logo.y", 'f', 's', 'S', 'y', TF_LOGO_Y, 0, M, NULL },
	{ "logo.w", 'f', 's', 'S', 'x', TF_LOGO_W, M / 100, M, NULL },
	{ "logo.h", 'f', 's', 'S', 'y', TF_LOGO_H, M / 100, M, NULL },
	{ "clock.x", 'f', 's', 'C', 'x', TF_CLOCK_X, 0, M, NULL },
	{ "clock.y", 'f', 's', 'C', 'y', TF_CLOCK_Y, 0, M, NULL },
	{ "clock.pad_x", 'f', 's', 'C', 'x', TF_CLOCK_PAD_X, 0, M / 5, NULL },
	{ "clock.pad_y", 'f', 's', 'C', 'y', TF_CLOCK_PAD_Y, 0, M / 5, NULL },
	{ "status.right", 'f', 's', 'A', 'x', TF_STATUS_RIGHT, 0, M, NULL },
	{ "status.y", 'f', 's', 'A', 'y', TF_STATUS_Y, 0, M, NULL },
	{ "status.pad_x", 'f', 's', 'A', 'x', TF_STATUS_PAD_X, 0, M / 5, NULL },
	{ "status.pad_y", 'f', 's', 'A', 'y', TF_STATUS_PAD_Y, 0, M / 5, NULL },
	{ "status.gap", 'f', 's', 'A', 'x', TF_STATUS_GAP, 0, M / 5, NULL },
	{ "help.x", 'f', 's', 'A', 'x', TF_HELP_X, 0, M, NULL },
	{ "help.bottom", 'f', 's', 'A', 'y', TF_HELP_BOTTOM, 0, M, NULL },
	{ "help.pad_x", 'f', 's', 'A', 'x', TF_HELP_PAD_X, 0, M / 5, NULL },
	{ "help.pad_y", 'f', 's', 'A', 'y', TF_HELP_PAD_Y, 0, M / 5, NULL },
	{ "help.margin", 'f', 's', 'A', 'x', TF_HELP_MARGIN, 0, M / 5, NULL },
	{ "info.y", 'f', 's', 'S', 'y', TF_INFO_Y, 0, M, NULL },
	{ "info.pad_x", 'f', 's', 'S', 'x', TF_INFO_PAD_X, 0, M / 5, NULL },
	{ "info.pad_y", 'f', 's', 'S', 'y', TF_INFO_PAD_Y, 0, M / 5, NULL },
	{ "info.margin", 'f', 's', 'S', 'x', TF_INFO_MARGIN, 0, M / 5, NULL },
	{ "row.x", 'f', 's', 'R', 'x', TF_ROW_X, 0, M, NULL },
	{ "row.y", 'f', 's', 'R', 'y', TF_ROW_Y, 0, M, NULL },
	{ "row.step", 'f', 's', 'R', 'x', TF_ROW_STEP, M / 50, M, NULL },
	{ "icon.size", 'f', 's', 'R', 'y', TF_ICON_SIZE, M / 50, M, NULL },
	{ "icon.size_selected", 'f', 's', 'R', 'y', TF_ICON_SIZE_SELECTED, M / 50, M, NULL },
	{ "name.x", 'f', 's', 'R', 'x', TF_NAME_X, 0, M, NULL },
	{ "name.y", 'f', 's', 'R', 'y', TF_NAME_Y, 0, M, NULL },
	{ "name.w", 'f', 's', 'R', 'x', TF_NAME_W, M / 100, M, NULL },
	{ "count.x", 'f', 's', 'R', 'x', TF_COUNT_X, 0, M, NULL },
	{ "count.y", 'f', 's', 'R', 'y', TF_COUNT_Y, 0, M, NULL },
};
#define NKEYS ((int)(sizeof KEYS / sizeof KEYS[0]))

/* A decimal: up to 4 digits, then up to 9 after a point; millionths, rounded half up. -1 if not one. */
static int64_t decimal(const char *v)
{
	int64_t whole = 0, frac = 0;
	int nw = 0, nf = 0;
	while (*v >= '0' && *v <= '9') {
		if (++nw > 4) return -1;
		whole = whole * 10 + (*v++ - '0');
	}
	if (*v == '.') {
		v++;
		while (*v >= '0' && *v <= '9') {
			if (++nf > 9) return -1;
			frac = frac * 10 + (*v++ - '0');
		}
		if (!nf) return -1;
	}
	if (!nw || *v) return -1;
	int64_t scale = 1;
	for (int i = 0; i < nf; i++) scale *= 10;
	return whole * M + (frac * M * 2 + scale) / (2 * scale);
}

static int is_name_char(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-'; }

static int good_name(const char *v)
{
	size_t n = strlen(v);
	if (!n || n >= 32) return 0;
	for (size_t i = 0; i < n; i++)
		if (!is_name_char(v[i])) return 0;
	return 1;
}

static const char *const FIELDS[] = { "{w}", "{h}", "{key}", "{face}", "{px}" };

static int good_pattern(const char *v)
{
	size_t n = strlen(v);
	if (!n || n >= TF_STR_MAX || v[0] == '/' || strstr(v, "..") || strstr(v, "//")) return 0;
	for (size_t i = 0; i < n;) {
		if (v[i] == '{') {
			size_t k = 0;
			for (; k < sizeof FIELDS / sizeof FIELDS[0]; k++)
				if (!strncmp(v + i, FIELDS[k], strlen(FIELDS[k]))) break;
			if (k == sizeof FIELDS / sizeof FIELDS[0]) return 0;
			i += strlen(FIELDS[k]);
			continue;
		}
		if (!is_name_char(v[i]) && v[i] != '.' && v[i] != '/') return 0;
		i++;
	}
	return 1;
}

/* A value into its slot. px: the length of the key's axis in a [size] section (a value may be "<whole>px" there),
 * else 0. */
static int set_value(struct tf_theme *t, const struct key *k, int32_t *slot, const char *v, int px)
{
	switch (k->kind) {
	case 'f': {
		size_t n_v = strlen(v);
		int64_t n;
		if (n_v > 2 && !strcmp(v + n_v - 2, "px")) { /* pixels of a [size]: the same fraction of it */
			char num[16];
			if (!px || n_v - 2 >= sizeof num) return -1;
			memcpy(num, v, n_v - 2);
			num[n_v - 2] = 0;
			n = decimal(num);
			if (n < 0 || n % M || strchr(num, '.')) return -1;
			n = (n / M * M + px / 2) / px;
		} else {
			n = decimal(v);
		}
		if (n < k->lo || n > k->hi) return -1;
		*slot = (int32_t)n;
		return 0;
	}
	case 'i': {
		int64_t n = decimal(v);
		if (n < 0 || n % M || strchr(v, '.')) return -1;
		n /= M;
		if (n < k->lo || n > k->hi) return -1;
		*slot = (int32_t)n;
		return 0;
	}
	case 'c': {
		if (strlen(v) != 6) return -1;
		int32_t c = 0;
		for (int i = 0; i < 6; i++) {
			char ch = v[i];
			int d = ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 : -1;
			if (d < 0) return -1;
			c = c << 4 | d;
		}
		*slot = c;
		return 0;
	}
	case 'w':
		for (int i = 0; k->words[i]; i++)
			if (!strcmp(v, k->words[i])) { *slot = i; return 0; }
		return -1;
	case 'n':
		if (!good_name(v)) return -1;
		snprintf(t->s[k->idx], TF_STR_MAX, "%s", v);
		return 0;
	case 'p':
		if (!good_pattern(v)) return -1;
		snprintf(t->s[k->idx], TF_STR_MAX, "%s", v);
		return 0;
	}
	return -1;
}

/* Whether a key belongs to a theme of this layout and clock (status.clock). */
static int key_applies(const struct key *k, int layout, int clock)
{
	switch (k->scope) {
	case 'S': return layout == TF_LAYOUT_STRIPES;
	case 'R': return layout == TF_LAYOUT_ROW;
	case 'C': return clock == TF_CLOCK_APART;
	default: return 1;
	}
}

int tf_parse(struct tf_theme *t, const char *text, size_t len, char *why, size_t whylen)
{
	/* What has been set: per theme, per shape in [all], per shape in each section. */
	unsigned char seen[NKEYS];
	unsigned char all_seen[TF_S_COUNT], shape_seen[TF_MAX_SHAPES][TF_S_COUNT];
	int32_t all_v[TF_S_COUNT];
	char line[TF_MAX_LINE + 2];
	int section = -2; /* -2 none yet, -1 [all], else a shape's or size's index */
	int lineno = 0;
	memset(t, 0, sizeof *t);
	memset(seen, 0, sizeof seen);
	memset(all_seen, 0, sizeof all_seen);
	memset(shape_seen, 0, sizeof shape_seen);
	memset(all_v, 0, sizeof all_v);
#define FAIL(...) do { snprintf(why, whylen, __VA_ARGS__); goto fail; } while (0)
	if (len > TF_MAX_BYTES) FAIL("over %d bytes", TF_MAX_BYTES);
	if (!len || text[len - 1] != '\n') FAIL("no line end at the end: cut short"); /* a cut file is refused, wherever cut */
	for (size_t at = 0; at < len;) {
		size_t end = at;
		while (end < len && text[end] != '\n') end++;
		lineno++;
		if (end - at > TF_MAX_LINE) FAIL("line %d: longer than %d", lineno, TF_MAX_LINE);
		size_t n = end - at;
		memcpy(line, text + at, n);
		line[n] = 0;
		at = end + 1;
		for (size_t i = 0; i < n; i++) {
			unsigned char c = (unsigned char)line[i];
			if (c != '\t' && c != '\r' && (c < 32 || c > 126)) FAIL("line %d: a byte that is not text", lineno);
		}
		/* trim */
		char *s = line;
		while (*s == ' ' || *s == '\t') s++;
		n = strlen(s);
		while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r')) s[--n] = 0;
		if (!n || s[0] == '#') continue;
		if (s[0] == '[') {
			int w, h, exact = 0;
			char tail;
			if (!strcmp(s, "[all]")) {
				if (section != -2) FAIL("line %d: [all] must come first, once", lineno);
				section = -1;
				continue;
			}
			if (sscanf(s, "[shape %d:%d%c", &w, &h, &tail) == 3 && tail == ']' && w >= 1 && w <= 64 && h >= 1 && h <= 64 &&
			    s[n - 1] == ']' && (int)strlen(s) <= 15) {
				exact = 0;
			} else if (sscanf(s, "[size %dx%d%c", &w, &h, &tail) == 3 && tail == ']' && w >= 1 && w <= 4096 && h >= 1 &&
			           h <= 4096 && s[n - 1] == ']' && (int)strlen(s) <= 16 && s[6] >= '1' && s[6] <= '9') {
				exact = 1;
			} else {
				FAIL("line %d: unknown section", lineno);
			}
			if (section == -2) FAIL("line %d: [all] must come first", lineno);
			if (t->shapes == TF_MAX_SHAPES) FAIL("line %d: more than %d shapes and sizes", lineno, TF_MAX_SHAPES);
			for (int i = 0; i < t->shapes; i++)
				if (t->shape[i].w == w && t->shape[i].h == h && t->shape[i].exact == exact) FAIL("line %d: %s twice", lineno, s);
			section = t->shapes++;
			t->shape[section].w = w;
			t->shape[section].h = h;
			t->shape[section].exact = exact;
			continue;
		}
		if (section == -2) FAIL("line %d: a key before [all]", lineno);
		char *eq = strchr(s, '=');
		if (!eq) FAIL("line %d: no '='", lineno);
		char *ke = eq;
		while (ke > s && (ke[-1] == ' ' || ke[-1] == '\t')) ke--;
		*ke = 0;
		char *v = eq + 1;
		while (*v == ' ' || *v == '\t') v++;
		int k = 0;
		while (k < NKEYS && strcmp(KEYS[k].name, s)) k++;
		if (k == NKEYS) FAIL("line %d: unknown key %.40s", lineno, s);
		const struct key *key = &KEYS[k];
		int32_t *slot;
		unsigned char *mark;
		int px = 0;
		if (key->where == 's') {
			slot = section < 0 ? &all_v[key->idx] : &t->shape[section].v[key->idx];
			mark = section < 0 ? &all_seen[key->idx] : &shape_seen[section][key->idx];
			if (section >= 0 && t->shape[section].exact && key->axis)
				px = key->axis == 'x' ? t->shape[section].w : t->shape[section].h;
		} else {
			if (section >= 0) FAIL("line %d: %s only in [all]", lineno, key->name);
			slot = key->where == 'g' ? &t->g[key->idx] : NULL;
			mark = &seen[k];
		}
		if (*mark) FAIL("line %d: %s twice", lineno, key->name);
		int32_t dummy;
		if (set_value(t, key, slot ? slot : &dummy, v, px)) FAIL("line %d: %s: bad value", lineno, key->name);
		*mark = 1;
	}
	/* The layout and the clock decide which keys belong (both are keys of every theme). */
	int layout = -1, clock = -1;
	for (int k = 0; k < NKEYS; k++) {
		if (KEYS[k].where != 'g' || !seen[k]) continue;
		if (KEYS[k].idx == TF_LAYOUT) layout = t->g[TF_LAYOUT];
		if (KEYS[k].idx == TF_STATUS_CLOCK) clock = t->g[TF_STATUS_CLOCK];
	}
	if (layout < 0) FAIL("layout missing");
	if (clock < 0) FAIL("status.clock missing");
	for (int k = 0; k < NKEYS; k++) {
		const int applies = key_applies(&KEYS[k], layout, clock);
		if (KEYS[k].where != 's') {
			if (applies && !seen[k]) FAIL("%s missing", KEYS[k].name);
			if (!applies && seen[k]) FAIL("%s: not a key of this theme's layout", KEYS[k].name);
			continue;
		}
		int any = all_seen[KEYS[k].idx];
		for (int i = 0; i < t->shapes; i++) any |= shape_seen[i][KEYS[k].idx];
		if (!applies && any) FAIL("%s: not a key of this theme's layout", KEYS[k].name);
	}
	if (!t->shapes) FAIL("no shape");
	if (t->shapes != t->g[TF_SHAPES]) FAIL("%d shapes and sizes, not the %d it says", t->shapes, t->g[TF_SHAPES]);
	for (int i = 0; i < t->shapes; i++)
		for (int k = 0; k < NKEYS; k++) {
			if (KEYS[k].where != 's' || !key_applies(&KEYS[k], layout, clock)) continue;
			int idx = KEYS[k].idx;
			if (shape_seen[i][idx]) continue;
			if (!all_seen[idx]) FAIL("%s missing for %s %d%s%d", KEYS[k].name, t->shape[i].exact ? "size" : "shape", t->shape[i].w,
			                         t->shape[i].exact ? "x" : ":", t->shape[i].h);
			t->shape[i].v[idx] = all_v[idx];
		}
	return 0;
fail:
	memset(t, 0, sizeof *t);
	return -1;
#undef FAIL
}

int tf_load(struct tf_theme *t, const char *path, char *why, size_t whylen)
{
	memset(t, 0, sizeof *t);
	FILE *f = fopen(path, "rb");
	if (!f) {
		snprintf(why, whylen, "cannot open");
		return -1;
	}
	static char buf[TF_MAX_BYTES + 1]; /* the loader thread's alone */
	size_t n = fread(buf, 1, sizeof buf, f);
	int err = ferror(f);
	fclose(f);
	if (err) {
		snprintf(why, whylen, "cannot read");
		return -1;
	}
	if (n > TF_MAX_BYTES) {
		snprintf(why, whylen, "over %d bytes", TF_MAX_BYTES);
		return -1;
	}
	return tf_parse(t, buf, n, why, whylen);
}

const struct tf_shape *tf_shape_for(const struct tf_theme *t, int w, int h)
{
	const struct tf_shape *best = NULL;
	long bestd = -1;
	for (int i = 0; i < t->shapes; i++)
		if (t->shape[i].exact && t->shape[i].w == w && t->shape[i].h == h) return &t->shape[i];
	for (int i = 0; i < t->shapes && w > 0 && h > 0; i++) {
		if (t->shape[i].exact) continue;
		long d = labs((long)w * t->shape[i].h * 1000 / ((long)h * t->shape[i].w) - 1000);
		if (bestd < 0 || d < bestd) { bestd = d; best = &t->shape[i]; }
	}
	return best;
}

int tf_path(const char *pattern, int w, int h, const char *key, const char *face, int px, char *out, size_t len)
{
	size_t o = 0;
	for (const char *p = pattern; *p;) {
		char num[16];
		const char *add = NULL;
		size_t skip = 1;
		if (!strncmp(p, "{w}", 3)) { snprintf(num, sizeof num, "%d", w); add = num; skip = 3; }
		else if (!strncmp(p, "{h}", 3)) { snprintf(num, sizeof num, "%d", h); add = num; skip = 3; }
		else if (!strncmp(p, "{px}", 4)) { snprintf(num, sizeof num, "%d", px); add = num; skip = 4; }
		else if (!strncmp(p, "{key}", 5)) { add = key ? key : ""; skip = 5; }
		else if (!strncmp(p, "{face}", 6)) { add = face ? face : ""; skip = 6; }
		if (add) {
			size_t n = strlen(add);
			if (o + n >= len) return -1;
			memcpy(out + o, add, n);
			o += n;
		} else {
			if (o + 1 >= len) return -1;
			out[o++] = *p;
		}
		p += skip;
	}
	if (o >= len) return -1;
	out[o] = 0;
	return 0;
}
