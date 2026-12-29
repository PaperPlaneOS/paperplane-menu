/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the game search's screen (search_screen.h). */
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "chrome.h"
#include "draw.h"
#include "lang.h"
#include "layout.h"
#include "listing.h"
#include "pico8.h"
#include "search.h"
#include "search_screen.h"
#include "systems.h"
#include "ui_colours.h"
#include "worker.h"

#define LAY pp_layout
#define CW  (LAY.cw)

#define TYPE_HINTS  N_("A Type  B Del  X Space  Start Done  Select Cancel")
#define EMPTY_HINTS N_("A Type    B Back")
#define FOUND_HINTS N_("A Play    Y Restart    X Search    B Back")
#define PORT_HINTS  N_("A Play    X Search    B Back") /* on a port or native PICO-8's: no state to start without */
#define TXT_EMPTY   N_("Type part of a name")
#define TXT_NONE    N_("No games found")
#define TXT_FIELD   N_("Search games")

/* A game of the lists: its place in them, and its names folded (search.h), in g_ix.pool; file 0: nothing its name does
 * not say. */
struct ent { uint32_t item, name, file; uint16_t dir; };
struct src { struct pp_dir *d; char words[64]; };
/* The index: every game of the lists read so far, in the order of their names; sig says which lists. Made when a list
 * came or was read, kept while the search is closed. */
static struct {
	uint64_t sig;
	struct src *src;
	int n_src;
	struct ent *e;
	int n, cap;
	char *pool;
	size_t used, room;
	int reading; /* lists still to be read */
	int *hit;    /* the entries found, the best first */
	int n_hit;
	uint8_t *rank;
} g_ix;

static struct {
	int on, listing;
	const struct pp_system *near_sys;
	char text[PP_FIND_MAX + 1];
	int len, row, col, sel, top;
} s;

/* ---- the keyboard ---- */

/* Rows of 20 half keys: a character takes two, Space and Done three each. */
#define KEY_ROWS 4
#define K_DEL   '\b'
#define K_SPACE ' '
#define K_DONE  '\n'
static const char *const g_keys[KEY_ROWS] = { "1234567890", "qwertyuiop", "asdfghjkl\b", "zxcvbnm \n" };

static int keys_in(int row) { return (int)strlen(g_keys[row]); }
static int key_halves(char k) { return k == K_SPACE || k == K_DONE ? 3 : 2; }
static int key_at(int row, int col) /* its left edge, in half keys */
{
	int at = 0;
	for (int i = 0; i < col; i++) at += key_halves(g_keys[row][i]);
	return at;
}

/* The key of row to whose middle is nearest key col's of row from. */
static int nearest(int from, int col, int to)
{
	const int mid = 2 * key_at(from, col) + key_halves(g_keys[from][col]);
	int best = 0, best_d = 1 << 20;
	for (int i = 0; i < keys_in(to); i++) {
		const int d = abs(2 * key_at(to, i) + key_halves(g_keys[to][i]) - mid);
		if (d < best_d) { best_d = d; best = i; }
	}
	return best;
}

/* ---- where things go ---- */

#define MIN_ROWS 3 /* games in view while typing, at least */
struct geo {
	struct pp_rect field;
	int text_y;
	int list_y, rows;
	int keys_y, pitch, key_h;
};

/* From the layout in force: the field at a list's top, the games in a list's rows under it, and while typing the keys at
 * the bottom, their rows a share of the screen's height so that a tall screen has large ones. */
static void place_all(int listing, int list_w, struct geo *g)
{
	const int body = LAY.bottom - LAY.title.h, gap = LAY.lh / 6;
	g->field.x = LAY.margin;
	g->field.y = LAY.list.y;
	g->field.w = listing ? list_w - LAY.scroll_room - LAY.margin : LAY.w - 2 * LAY.margin;
	g->field.h = LAY.lh * 3 / 2;
	g->text_y = (g->field.h - LAY.lh) / 2;
	g->list_y = g->field.y + g->field.h + gap;
	g->pitch = body * 9 / 100 > LAY.lh * 3 / 2 ? body * 9 / 100 : LAY.lh * 3 / 2;
	const int most = (LAY.bottom - gap - g->list_y - MIN_ROWS * LAY.row_h) / KEY_ROWS; /* large text on a low screen */
	if (g->pitch > most) g->pitch = most;
	g->key_h = g->pitch - gap;
	g->keys_y = LAY.bottom - KEY_ROWS * g->pitch - (listing ? 0 : gap);
	g->rows = ((listing ? LAY.bottom : g->keys_y) - g->list_y) / LAY.row_h;
	if (g->rows < 1) g->rows = 1;
}

/* The rows of games on screen while listing (their width changes nothing). */
static int list_rows(void)
{
	struct geo g;
	place_all(1, LAY.split_w, &g);
	return g.rows;
}

/* ---- the index ---- */

/* A system's name in a few letters, for a game's row beside the preview: the ones people use. more: other names someone
 * may type for it. */
static const struct { const char *key, *brief, *more; } g_brief[] = {
	{ "SG1000", "SG", "" }, { "MD", "MD", "genesis" }, { "SEGACD", "SCD", "megacd mcd" }, { "PS", "PS1", "playstation" },
	{ "PSP", "PSP", "playstation" }, { "ARCADE", "ARC", "" }, { "NEOGEO", "NEO", "neo" }, { "SUPA", "SV", "" },
	{ "A2600", "2600", "atari" }, { "PKM", "MINI", "" }, { "PICO8", "P-8", "pico" }, { "PORTS", "PORT", "port" },
};
#define BRIEF_COLS 4

static int brief_of(const struct pp_system *sys)
{
	for (size_t i = 0; i < sizeof g_brief / sizeof g_brief[0]; i++)
		if (!strcmp(g_brief[i].key, sys->key)) return (int)i;
	return -1;
}

static const char *brief(const struct pp_system *sys)
{
	const int i = brief_of(sys);
	return i < 0 ? sys->key : g_brief[i].brief;
}

static uint64_t mix(uint64_t h, uint64_t v) { return (h ^ v) * 1099511628211ull; }

static void index_free(void)
{
	free(g_ix.src);
	free(g_ix.e);
	free(g_ix.pool);
	free(g_ix.hit);
	free(g_ix.rank);
	memset(&g_ix, 0, sizeof g_ix);
}

/* Room for one more game with names of n bytes in all. 0, or -1. */
static int grow(size_t n)
{
	if (g_ix.n == g_ix.cap) {
		const int cap = g_ix.cap ? g_ix.cap * 2 : 1024;
		struct ent *e = realloc(g_ix.e, (size_t)cap * sizeof *e);
		if (!e) return -1;
		g_ix.e = e;
		g_ix.cap = cap;
	}
	if (g_ix.used + n > g_ix.room) {
		const size_t room = (g_ix.room ? g_ix.room * 2 : 65536) + n;
		char *p = realloc(g_ix.pool, room);
		if (!p) return -1;
		g_ix.pool = p;
		g_ix.room = room;
	}
	return 0;
}

static uint32_t keep(const char *t, size_t n)
{
	const uint32_t at = (uint32_t)g_ix.used;
	memcpy(g_ix.pool + at, t, n + 1);
	g_ix.used += n + 1;
	return at;
}

static int by_name(const void *a, const void *b)
{
	const struct ent *x = a, *y = b;
	const int c = pp_name_cmp(g_ix.pool + x->name, g_ix.pool + y->name);
	return c ? c : x->dir != y->dir ? (int)x->dir - (int)y->dir : x->item < y->item ? -1 : 1;
}

static void add_list(int k)
{
	const struct pp_dir *d = g_ix.src[k].d;
	char name[300], file[300];
	for (size_t i = 0; i < d->list.count; i++) {
		const struct pp_item *it = &d->list.items[i];
		if (it->is_dir) continue;
		const char *f = d->list.pool + it->off;
		const size_t nn = pp_find_fold(d->list.pool + it->name, it->shown, name, sizeof name);
		size_t stem = strcspn(f, "([");
		if (stem > it->stem || !stem) stem = it->stem;
		const size_t fn = pp_find_fold(f, stem, file, sizeof file);
		if (!nn && !fn) continue;
		if (grow(nn + fn + 2)) return;
		struct ent *e = &g_ix.e[g_ix.n++];
		e->item = (uint32_t)i;
		e->dir = (uint16_t)k;
		e->name = keep(name, nn);
		e->file = fn && !strstr(name, file) ? keep(file, fn) : 0;
	}
}

/* The entries that answer the text, the best rank first, in a rank the near system's first, then by name. */
static void find(void)
{
	struct pp_find_query q;
	int count[PP_FIND_RANKS * 2] = { 0 }, at[PP_FIND_RANKS * 2];
	g_ix.n_hit = 0;
	pp_find_query(s.text, &q);
	if (!q.n || !g_ix.n) return;
	for (int i = 0; i < g_ix.n; i++) {
		const struct ent *e = &g_ix.e[i];
		const struct src *from = &g_ix.src[e->dir];
		const int r = pp_find_rank(&q, g_ix.pool + e->name, e->file ? g_ix.pool + e->file : NULL, from->words);
		g_ix.rank[i] = r < 0 ? 255 : (uint8_t)(r * 2 + (s.near_sys && from->d->sys != s.near_sys));
		if (r >= 0) count[g_ix.rank[i]]++;
	}
	for (int r = 0; r < PP_FIND_RANKS * 2; r++) {
		at[r] = g_ix.n_hit;
		g_ix.n_hit += count[r];
	}
	for (int i = 0; i < g_ix.n; i++)
		if (g_ix.rank[i] != 255) g_ix.hit[at[g_ix.rank[i]]++] = i;
}

/* A game that has states, so that Y starts it without: no port's, nor native PICO-8's (pico8.h). */
static int has_states(const struct pp_system *sys) { return !(sys->flags & PP_SYS_F_PORTS) && !pp_pico8_native(sys); }

static void clamp_sel(void)
{
	const int n = g_ix.n_hit, rows = list_rows();
	if (s.sel >= n) s.sel = n - 1;
	if (s.sel < 0) s.sel = 0;
	if (s.sel < s.top) s.top = s.sel;
	if (s.sel >= s.top + rows) s.top = s.sel - rows + 1;
	if (s.top > n - rows) s.top = n - rows;
	if (s.top < 0) s.top = 0;
	if (!n) s.listing = 0;
}

int pp_fnd_sync(struct pp_dir *const *dirs, int n)
{
	uint64_t sig = 1469598103934665603ull;
	int reading = 0;
	for (int i = 0; i < n; i++) {
		const int st = atomic_load(&dirs[i]->state);
		reading += st == DIR_NEW || st == DIR_QUEUED;
		sig = mix(mix(sig, (uint64_t)(uintptr_t)dirs[i]), st == DIR_READY);
	}
	if (g_ix.src && sig == g_ix.sig) {
		g_ix.reading = reading;
		return 0;
	}
	/* The game selected stays selected where it is still found. */
	struct pp_dir *was = NULL;
	int was_item = -1;
	if (s.listing) pp_fnd_at(s.sel, &was, &was_item);
	index_free();
	g_ix.sig = sig;
	g_ix.reading = reading;
	if (n > UINT16_MAX) n = UINT16_MAX;
	g_ix.src = calloc(n ? (size_t)n : 1, sizeof *g_ix.src);
	if (!g_ix.src || grow(1)) { index_free(); return 0; }
	g_ix.pool[0] = 0; /* 0 is no name */
	g_ix.used = 1;
	g_ix.n_src = n;
	for (int k = 0; k < n; k++) {
		const struct pp_system *sys = dirs[k]->sys;
		const int b = brief_of(sys);
		char w[96], folded[60];
		g_ix.src[k].d = dirs[k];
		snprintf(w, sizeof w, "%s %s %s %s", sys->key, sys->folder, b < 0 ? "" : g_brief[b].brief, b < 0 ? "" : g_brief[b].more);
		pp_find_fold(w, strlen(w), folded, sizeof folded);
		snprintf(g_ix.src[k].words, sizeof g_ix.src[k].words, " %s ", folded);
		if (atomic_load(&dirs[k]->state) == DIR_READY) add_list(k);
	}
	qsort(g_ix.e, (size_t)g_ix.n, sizeof *g_ix.e, by_name);
	g_ix.hit = malloc((size_t)(g_ix.n + 1) * sizeof *g_ix.hit);
	g_ix.rank = malloc((size_t)g_ix.n + 1);
	if (!g_ix.hit || !g_ix.rank) { index_free(); return 0; }
	find();
	for (int i = 0; was && i < g_ix.n_hit; i++) {
		const struct ent *e = &g_ix.e[g_ix.hit[i]];
		if (g_ix.src[e->dir].d != was || (int)e->item != was_item) continue;
		s.top += i - s.sel;
		s.sel = i;
		break;
	}
	clamp_sel();
	return 1;
}

void pp_fnd_forget(void)
{
	index_free();
}

/* ---- the screen's state ---- */

void pp_fnd_open(const struct pp_system *near_sys)
{
	memset(&s, 0, sizeof s);
	s.on = 1;
	s.near_sys = near_sys;
	s.row = 1; /* on 'q', where the letters start, as the other keyboard */
	g_ix.n_hit = 0;
}

void pp_fnd_close(void) { s.on = s.listing = 0; }
int pp_fnd_active(void) { return s.on; }
int pp_fnd_listing(void) { return s.on && s.listing; }
int pp_fnd_count(void) { return g_ix.n_hit; }
int pp_fnd_sel(void) { return s.sel; }

int pp_fnd_at(int i, struct pp_dir **d, int *item)
{
	if (i < 0 || i >= g_ix.n_hit) return -1;
	const struct ent *e = &g_ix.e[g_ix.hit[i]];
	*d = g_ix.src[e->dir].d;
	*item = (int)e->item;
	return 0;
}

static void changed(void)
{
	s.sel = s.top = 0;
	find();
}

static void type_char(char c)
{
	if (s.len >= PP_FIND_MAX || (c == ' ' && (!s.len || s.text[s.len - 1] == ' '))) return;
	s.text[s.len++] = c;
	s.text[s.len] = 0;
	changed();
}

static void to_list(void)
{
	s.listing = g_ix.n_hit > 0;
	s.sel = s.top = 0;
}

static enum pp_fnd_act type_key(enum pp_btn b, int repeating)
{
	const int n = keys_in(s.row);
	switch (b) {
	case B_LEFT: s.col = s.col > 0 ? s.col - 1 : repeating ? 0 : n - 1; break;
	case B_RIGHT: s.col = s.col < n - 1 ? s.col + 1 : repeating ? s.col : 0; break;
	case B_UP: case B_DOWN: {
		int to = s.row + (b == B_UP ? -1 : 1);
		if (to < 0 && g_ix.n_hit && !repeating) { to_list(); break; }
		if (to < 0 || to >= KEY_ROWS) {
			if (repeating) break;
			to = to < 0 ? KEY_ROWS - 1 : 0;
		}
		s.col = nearest(s.row, s.col, to);
		s.row = to;
		break;
	}
	case B_A: {
		const char k = g_keys[s.row][s.col];
		if (k == K_DONE) to_list();
		else if (k != K_DEL) type_char(k);
		else if (s.len) { s.text[--s.len] = 0; changed(); }
		break;
	}
	case B_B:
		if (!s.len) return repeating ? FND_NONE : FND_CLOSE;
		s.text[--s.len] = 0;
		changed();
		break;
	case B_X: type_char(' '); break;
	case B_START: to_list(); break;
	case B_SELECT: return FND_CLOSE;
	default: break;
	}
	return FND_NONE;
}

static enum pp_fnd_act list_key(enum pp_btn b, int repeating)
{
	const int n = g_ix.n_hit, rows = list_rows();
	struct pp_dir *d;
	int item;
	switch (b) {
	case B_UP: s.sel = s.sel > 0 ? s.sel - 1 : repeating ? 0 : n - 1; break;
	case B_DOWN: s.sel = s.sel < n - 1 ? s.sel + 1 : repeating ? s.sel : 0; break;
	case B_LEFT: case B_L1: s.sel -= rows; break;
	case B_RIGHT: case B_R1: s.sel += rows; break;
	case B_A: return pp_fnd_at(s.sel, &d, &item) == 0 ? FND_PLAY : FND_NONE;
	case B_Y: return pp_fnd_at(s.sel, &d, &item) == 0 && has_states(d->sys) ? FND_FRESH : FND_NONE;
	case B_B: case B_X: s.listing = 0; return FND_NONE;
	case B_SELECT: return FND_CLOSE;
	default: break;
	}
	clamp_sel();
	return FND_NONE;
}

enum pp_fnd_act pp_fnd_key(enum pp_btn b, int repeating)
{
	return s.listing ? list_key(b, repeating) : type_key(b, repeating);
}

int pp_fnd_nav(long long *v)
{
	const long long now[FND_NAV] = { s.on, s.listing, s.row, s.col, s.len, s.sel, g_ix.n_hit };
	memcpy(v, now, sizeof now);
	return FND_NAV;
}

const char *pp_fnd_hints(void)
{
	struct pp_dir *d;
	int item;
	if (!s.listing) return s.len ? pp_tr(TYPE_HINTS) : pp_tr(EMPTY_HINTS);
	return pp_fnd_at(s.sel, &d, &item) == 0 && !has_states(d->sys) ? pp_tr(PORT_HINTS) : pp_tr(FOUND_HINTS);
}

/* ---- drawing ---- */

static void blend(int x, int y, pp_px c, unsigned a) /* a: 0..256 */
{
	if (x < 0 || y < 0 || x >= pp_screen.w || y >= pp_screen.h || !a) return;
	pp_px *p = &pp_frame[(size_t)y * (size_t)pp_screen.w + (size_t)x], q = *p;
	const unsigned b = 256 - a;
	const unsigned r = (((c >> 16) & 255) * a + ((q >> 16) & 255) * b) >> 8, g = (((c >> 8) & 255) * a + ((q >> 8) & 255) * b) >> 8;
	*p = r << 16 | g << 8 | (((c & 255) * a + (q & 255) * b) >> 8);
}

/* A magnifying glass in a box of px a side, its edges smooth: a ring and a handle to the lower right. */
static void draw_glass(int x, int y, int px, pp_px c)
{
	/* In 1/64 of the box: the ring round (25, 25), its line 7 wide; the handle from it to (58, 58). */
	for (int j = 0; j < px; j++)
		for (int i = 0; i < px; i++) {
			unsigned in = 0;
			for (int k = 0; k < 16; k++) {
				const int u = ((4 * i + k % 4) * 64 + 32) / (4 * px), v = ((4 * j + k / 4) * 64 + 32) / (4 * px);
				const int du = u - 25, dv = v - 25, r2 = du * du + dv * dv;
				in += (r2 <= 21 * 21 && r2 >= 14 * 14) || (u + v >= 78 && u + v <= 116 && abs(u - v) <= 5);
			}
			blend(x + i, y + j, c, in * 16);
		}
}

/* Delete's key: an arrow to the left. */
static void draw_arrow(int cx, int cy, int px, pp_px c)
{
	const int head = px * 7 / 16, shaft = px / 10 > 0 ? px / 10 : 1, x = cx - px / 2;
	for (int i = 0; i <= head; i++) pp_fill(x + i, cy - i, 1, 2 * i + 1, c);
	pp_fill(x + head, cy - shaft, px - head, 2 * shaft + 1, c);
}

static void draw_field(const struct geo *g)
{
	const struct pp_rect *f = &g->field;
	const int pad = LAY.lh / 2, icon = LAY.lh * 3 / 4, tx = f->x + pad + icon + pad, ty = f->y + g->text_y;
	char count[48] = "";
	pp_fill(f->x, f->y, f->w, f->h, ROLE.panel);
	draw_glass(f->x + pad, f->y + (f->h - icon) / 2, icon, ROLE.text_dim);
	if (s.len && g_ix.reading && !g_ix.n_hit) snprintf(count, sizeof count, "%s", T("Reading..."));
	else if (s.len) snprintf(count, sizeof count, TN("%d game", "%d games", (unsigned long)g_ix.n_hit), g_ix.n_hit);
	int cols = (f->x + f->w - pad - tx) / CW;
	const int cn = (int)pp_text_cols(count);
	if (cn && cols - cn - 1 >= (s.len < 12 ? s.len + 1 : 13)) { /* the text first: a long one takes the count's room */
		pp_text(&pp_font_body, f->x + f->w - pad - cn * CW, ty, count, ROLE.text_dim);
		cols -= cn + 1;
	}
	if (!s.len) pp_text_fit(&pp_font_body, tx, ty, cols, pp_tr(TXT_FIELD), strlen(pp_tr(TXT_FIELD)), ROLE.text_dim);
	const int from = s.len > cols - 1 ? s.len - (cols - 1) : 0; /* its end, where it is typed */
	pp_text_n(&pp_font_body, tx, ty, cols, s.text + from, (size_t)(s.len - from), ROLE.text);
	if (!s.listing) pp_fill(tx + (s.len - from) * CW - 1, ty - 1, 2, pp_font_body.h + 2, ROLE.accent);
}

static void draw_keys(const struct geo *g)
{
	const int x0 = LAY.margin, w = LAY.w - 2 * LAY.margin;
	for (int r = 0; r < KEY_ROWS; r++)
		for (int c = 0; c < keys_in(r); c++) {
			const char k = g_keys[r][c];
			const int at = key_at(r, c), x = x0 + at * w / 20, kw = x0 + (at + key_halves(k)) * w / 20 - x, y = g->keys_y + r * g->pitch;
			const int on = r == s.row && c == s.col;
			const pp_px col = on ? ROLE.selected_text : k == K_DEL || k == K_SPACE || k == K_DONE ? ROLE.text_dim : ROLE.text;
			pp_fill(x + 2, y, kw - 4, g->key_h, on ? ROLE.selected_row : ROLE.panel);
			if (k == K_DEL) {
				draw_arrow(x + kw / 2, y + g->key_h / 2, LAY.lh * 3 / 4, col);
				continue;
			}
			const char one[2] = { k, 0 }, *label = k == K_SPACE ? T("Space") : k == K_DONE ? T("Done") : one;
			const int n = (int)pp_text_cols(label);
			const struct pp_font *f = pp_layout_line_font(n, kw - 8);
			const int fit = n * f->w <= kw - 8 ? n : (kw - 8) / f->w;
			pp_text_fit(f, x + (kw - fit * f->w) / 2, y + (g->key_h - f->h) / 2, fit, label, strlen(label), col);
		}
}

static void draw_games(const struct geo *g, int list_w)
{
	const int x = LAY.list.x, w = (s.listing ? list_w : LAY.w) - LAY.scroll_room, top = s.listing ? s.top : 0;
	for (int r = 0; r < g->rows && top + r < g_ix.n_hit; r++) {
		struct pp_dir *d;
		int item;
		if (pp_fnd_at(top + r, &d, &item)) break;
		const struct pp_item *it = &d->list.items[item];
		const char *name = d->list.pool + it->name, *sys = s.listing ? brief(d->sys) : pp_system_title(d->sys);
		const int on = s.listing && top + r == s.sel, y = g->list_y + r * LAY.row_h, ty = y + LAY.row_text_y;
		const int sn = (int)pp_text_cols(sys), sx = x + w - LAY.margin / 2 - sn * CW;
		if (on) pp_chrome_row(x, y, w, LAY.row_h);
		const int cols = (s.listing ? x + w - LAY.margin / 2 - (BRIEF_COLS + 1) * CW - LAY.margin : sx - CW - LAY.margin) / CW;
		if (on) pp_marquee_text(x + LAY.margin, ty, cols, name, it->shown, ROLE.selected_text, ROLE.selected_row);
		else pp_text_fit(&pp_font_body, x + LAY.margin, ty, cols, name, it->shown, ROLE.text);
		pp_text(&pp_font_body, sx, ty, sys, on ? ROLE.selected_text : ROLE.text_dim);
	}
	if (s.listing && g_ix.n_hit > g->rows) {
		const int h = g->rows * LAY.row_h;
		int bar = h * g->rows / g_ix.n_hit;
		if (bar < LAY.scroll_min) bar = LAY.scroll_min;
		pp_chrome_scroll(x + list_w - LAY.scroll_right, g->list_y + (int)((long long)(h - bar) * s.top / (g_ix.n_hit - g->rows)),
		                 LAY.scroll_w, bar);
	}
}

static void centred(const char *t, int y)
{
	const int n = (int)pp_text_cols(t);
	const struct pp_font *f = pp_layout_line_font(n, LAY.w - 2 * LAY.margin);
	pp_text(f, (LAY.w - n * f->w) / 2, y, t, ROLE.text_dim);
}

void pp_fnd_draw(int list_w)
{
	struct geo g;
	clamp_sel();
	place_all(s.listing, list_w, &g);
	draw_field(&g);
	if (g_ix.n_hit) draw_games(&g, list_w);
	else {
		char all[64];
		const int mid = (g.list_y + g.keys_y) / 2;
		if (s.len) centred(g_ix.reading ? T("Reading...") : pp_tr(TXT_NONE), mid - LAY.lh / 2);
		else {
			snprintf(all, sizeof all, TN("%d game", "%d games", (unsigned long)g_ix.n), g_ix.n);
			centred(pp_tr(TXT_EMPTY), mid - LAY.lh * 5 / 4);
			centred(all, mid + LAY.lh / 4);
		}
	}
	if (!s.listing) draw_keys(&g);
}

int pp_fnd_layout_check(char *why, size_t whylen)
{
	struct geo g;
	for (int listing = 0; listing < 2; listing++) {
		place_all(listing, LAY.split_w, &g);
		PP_LAYOUT_RULE(g.rows >= MIN_ROWS, "search: fewer than three games in view");
		PP_LAYOUT_RULE(g.list_y + g.rows * LAY.row_h <= (listing ? LAY.bottom : g.keys_y), "search: the games reach the keys");
		PP_LAYOUT_RULE(g.text_y >= 0 && g.key_h >= LAY.lh, "search: a text does not fit its box");
		PP_LAYOUT_RULE(g.field.w >= 16 * CW, "search: no room for text in the field");
	}
	PP_LAYOUT_RULE(g.keys_y + KEY_ROWS * g.pitch <= LAY.bottom, "search: the keys do not fit");
	for (int r = 0; r < KEY_ROWS; r++) PP_LAYOUT_RULE(key_at(r, keys_in(r)) == 20, "search: a row of keys is not the keyboard's width");
	for (size_t i = 0; i < sizeof g_brief / sizeof g_brief[0]; i++)
		PP_LAYOUT_RULE(pp_text_cols(g_brief[i].brief) <= BRIEF_COLS, "search: a system's short name is too long");
	for (int i = 0; i < pp_system_count; i++)
		PP_LAYOUT_RULE(pp_text_cols(brief(&pp_systems[i])) <= BRIEF_COLS, "search: a system's short name is too long");
	static const char *const hints[] = { TYPE_HINTS, EMPTY_HINTS, FOUND_HINTS, PORT_HINTS };
	for (size_t i = 0; i < sizeof hints / sizeof hints[0]; i++)
		PP_LAYOUT_RULE(pp_layout_hints_fit(pp_tr(hints[i])), "search: the hints do not fit the footer");
	PP_LAYOUT_RULE(pp_layout_line_fits(pp_tr(TXT_EMPTY), (int)pp_text_cols(pp_tr(TXT_EMPTY)), LAY.w - 2 * LAY.margin) &&
	               pp_layout_line_fits(pp_tr(TXT_NONE), (int)pp_text_cols(pp_tr(TXT_NONE)), LAY.w - 2 * LAY.margin),
	               "search: a message does not fit");
	return 0;
}
