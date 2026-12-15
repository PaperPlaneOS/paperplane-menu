/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane theme converter (themec.h): theme.txt, its defaults and checks, and the packs. */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "ppc.h"
#include "shelfv.h"
#include "systems.h"
#include "tc_font.h"
#include "tc_img.h"
#include "theme.h"
#include "themec.h"
#include "themepack.h"
#include "themev2.h"

#define FORMAT 2
#define MAX_TEXT (64u << 10)        /* theme.txt */
#define MAX_LINE 400
#define MAX_SECTIONS 64
#define MAX_PICTURE (16u << 20)     /* a picture file */
#define MAX_FONT (8u << 20)         /* a font file */
#define MAX_SOURCE (64u << 20)      /* every file read */
#define MAX_PACK (16u << 20)
#define MAX_DECODED (48u << 20)     /* the decoded pictures of one size (DESIGN 8.3 says 24 MB; Art Book Next holds 36 MB at 1024x768) */
#define MAX_FACES 16                /* faces defined (THM_FACES of them used) */
#define MAX_FILES 256
#define MAX_LANGS 16
#define NO_VALUE INT32_MIN

/* ------------------------------------------------------------------------------------------------- report --- */

struct buf { char *b; size_t n, cap; };

static void buf_add(struct buf *b, const char *s, size_t n)
{
	if (b->n + n + 1 > b->cap) {
		size_t cap = b->cap ? b->cap : 4096;
		while (cap < b->n + n + 1) cap *= 2;
		char *more = realloc(b->b, cap);
		if (!more) return;
		b->b = more;
		b->cap = cap;
	}
	memcpy(b->b + b->n, s, n);
	b->n += n;
	b->b[b->n] = 0;
}

static void buf_printf(struct buf *b, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void buf_printf(struct buf *b, const char *fmt, ...)
{
	char line[1024];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(line, sizeof line, fmt, ap);
	va_end(ap);
	if (n < 0) return;
	if ((size_t)n >= sizeof line) n = sizeof line - 1;
	buf_add(b, line, (size_t)n);
}

/* ------------------------------------------------------------------------------------------------ the run --- */

struct ent { char *key, *val; int line, warned; };
struct sec {
	int kind; /* SEC_THEME, SEC_SIZE, SEC_SHAPE */
	int w, h, line;
	struct ent *e;
	int n, cap;
	int like; /* the size section copied first (like = WxH), or -1 */
};
enum { SEC_THEME, SEC_SIZE, SEC_SHAPE };

struct file { char rel[256]; long long size, mtime; };

struct pic { char rel[256]; int tried, ok; struct tc_img img; };

struct face {
	char name[THM_FACE_NAME];
	char file[256];
	int grid_u, grid_e, gamma; /* gamma millionths */
	uint8_t *data;
	size_t len;
	int upm, loaded, slot; /* slot: 1..THM_FACES once a text role uses it */
};

struct lang {
	char code[16];
	char *title[PP_MAX_SYSTEMS + 2];
	int ntitles;
	char *hint[8];
	int nhints;
	char *count, *clock[2], *osd[2], *join;
	int nclocks, nosd;
};

struct item { char name[TP_NAME]; uint8_t *b; size_t len; size_t decoded; };

/* One Shelf key (a system, "_default" or "_folder"): what frame.<KEY>.* gives, then the entry resolved from it. */
struct shelf_key {
	const struct tc_img *frame;   /* a usable frame picture (its cover rectangle checked; tinted: &tinted), or NULL */
	struct tc_img tinted;         /* frame.<KEY>.tint: the key's own copy of its frame picture, tinted */
	int cx, cy, cw, ch;           /* the cover rectangle, in the picture's pixels */
	const struct tc_img *label;   /* frame.<KEY>.label */
	const struct tc_img *overlay; /* frame.<KEY>.overlay: over the cover, the frame picture's size (with a frame only) */
	const struct tc_img *mask;    /* frame.<KEY>.mask: its alpha is where the cover shows, the frame picture's size */
	const struct tc_img *slot[2]; /* frame.<KEY>.slot.back, .slot.front */
	int frame_k, label_k;         /* the keys whose frame and label the entry draws, -1 none */
	int fit, anchor, shape_w, shape_h; /* resolved: SHF_FIT_*, SHF_ANCHOR_*, w:h or 0:0 */
	int launch, ret;              /* resolved: SHF_LAUNCH_*, SHF_RETURN_* */
	int source;                   /* resolved: SHF_SOURCE_* */
	int radius;                   /* frame.<KEY>.label.radius: px (the frame picture's with a frame), -1 not given;
	                                 resolved: its own, else _default's with _default's frame */
	int32_t text;                 /* frame.<KEY>.label.text: 0, SHF_TEXT_RGB | rgb, SHF_TEXT_ROLE | n */
	int align;                    /* frame.<KEY>.label.align: SHF_ALIGN_* */
	int area[4];                  /* frame.<KEY>.label.area: x y w h in the label picture's pixels, w 0 none */
	int text_k;                   /* the key whose label text, alignment and area the entry draws with */
	int bare_natural;             /* frame.<KEY>.fit = natural without a frame of its own: bare covers on purpose */
	/* frame.<KEY>.flip.*, -1 where not given; resolved: its own, else _default's with _default's frame, else the
	 * defaults. depth, mirror and shown in millionths; recess y0 x1 y1 in the frame picture's pixels, its depth in
	 * millionths. */
	int32_t flip_depth, flip_mirror, flip_shown, recess[4];
	int flip_edge, flip_colour;
};

/* The Shelf's per-theme values (view.games = shelf). Keys: the systems (run.sys), then _default, then _folder. */
struct shelf {
	int fit, anchor, border, ledge, marker, name, position, label_name, nearest;
	int launch, dir, launch_ms, ease, ret, return_ms, source;
	int open, open_ms;              /* shelf.open (SHF_OPEN_*), shelf.open.ms */
	int flip;                       /* shelf.flip: on 1 */
	int32_t max_aspect, side_scale, side_opacity;
	int nkeys;
	struct shelf_key key[PP_MAX_SYSTEMS + 2];
};

struct run {
	const char *src, *out;
	const struct tc_opts *o;
	struct buf rep;
	int refused;      /* the whole theme */
	char id[64];
	/* theme.txt */
	char *text;
	size_t text_len;
	struct sec sec[MAX_SECTIONS];
	int nsec;
	/* files read */
	struct file files[MAX_FILES];
	int nfiles;
	long long source_bytes;
	struct pic **pics; /* each allocated alone: picture()'s results stay valid as the list grows */
	int npics, cappics;
	/* the theme's own values */
	struct pp_roles roles;
	unsigned given;
	struct face face[MAX_FACES];
	int nfaces;
	int role_face[TR_COUNT];  /* index into face[] or -1 */
	int role_case[TR_COUNT];
	int view_home, view_games, home_asked, games_asked;
	char view_home_word[64], view_games_word[64];
	int body, bars, title_line, row, border, scroll, tint;
	int move_kind, move_ms, move_ease, move_pile, fade_in;
	int bg_dim, bg_nearest, icon_nearest, art_nearest;
	int32_t bar_opacity, stripe_op, stripe_op_other, icon_op_other, name_shadow, art_opacity;
	int help_align, status_clock, status_icons, art_fit, cart_label;
	/* strings for the layout check */
	struct lang lang[MAX_LANGS];
	int nlangs;
	/* Chinese */
	uint8_t *cjk;
	size_t cjk_len;
	uint32_t cps[TC_AA_MAX_LISTED];
	int ncps;
	/* the systems: every one of the menu's list, then the two entries of its own */
	const char *sys[PP_MAX_SYSTEMS + 2];
	int nsys;
	struct shelf shelf;
};

static void warn(struct run *r, int line, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void warn(struct run *r, int line, const char *fmt, ...)
{
	char msg[900];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(msg, sizeof msg, fmt, ap);
	va_end(ap);
	if (line > 0) buf_printf(&r->rep, "warning: theme.txt:%d: %s\n", line, msg);
	else buf_printf(&r->rep, "warning: %s\n", msg);
}

static void refuse(struct run *r, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void refuse(struct run *r, const char *fmt, ...)
{
	char msg[900];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(msg, sizeof msg, fmt, ap);
	va_end(ap);
	buf_printf(&r->rep, "refused: %s\n", msg);
	r->refused = 1;
}

static char *dupn(const char *s, size_t n)
{
	char *d = malloc(n + 1);
	if (d) {
		memcpy(d, s, n);
		d[n] = 0;
	}
	return d;
}

/* ------------------------------------------------------------------------------------------------- files --- */

/* A path in theme.txt: letters, digits, "_-./ " and the bytes of UTF-8 letters; no "..", no leading "/", no empty
 * part. 0, or -1. */
static int path_ok(const char *p)
{
	size_t n = strlen(p);
	if (!n || n >= 250 || p[0] == '/' || p[n - 1] == '/') return -1;
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)p[i];
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.' ||
		      c == '/' || c == ' ' || c >= 0x80))
			return -1;
	}
	for (const char *s = p;;) {
		const char *e = strchr(s, '/');
		size_t len = e ? (size_t)(e - s) : strlen(s);
		if (!len || (len == 2 && !strncmp(s, "..", 2)) || (len == 1 && s[0] == '.')) return -1;
		if (!e) break;
		s = e + 1;
	}
	return 0;
}

static void note_file(struct run *r, const char *rel, const struct stat *st)
{
	for (int i = 0; i < r->nfiles; i++)
		if (!strcmp(r->files[i].rel, rel)) return;
	if (r->nfiles == MAX_FILES) return;
	struct file *f = &r->files[r->nfiles++];
	snprintf(f->rel, sizeof f->rel, "%s", rel);
	f->size = (long long)st->st_size;
	f->mtime = (long long)st->st_mtime;
	r->source_bytes += (long long)st->st_size;
}

/* A file a key names that is not there: in the stamp as "- - <path>", so adding it later makes the build stale. */
static void note_missing(struct run *r, const char *rel)
{
	for (int i = 0; i < r->nfiles; i++)
		if (!strcmp(r->files[i].rel, rel)) return;
	if (r->nfiles == MAX_FILES) return;
	struct file *f = &r->files[r->nfiles++];
	snprintf(f->rel, sizeof f->rel, "%s", rel);
	f->size = f->mtime = -1;
}

/* A file of the source folder, read whole: every part of its path a real folder or file (no symbolic links), at most
 * max bytes. NULL with why set. */
static uint8_t *read_rel(struct run *r, const char *rel, size_t max, size_t *len, char *why, size_t whylen)
{
	if (path_ok(rel)) {
		snprintf(why, whylen, "not a path inside the theme's folder");
		return NULL;
	}
	char path[1200];
	struct stat st;
	size_t at = (size_t)snprintf(path, sizeof path, "%s/", r->src);
	for (const char *s = rel;;) {
		const char *e = strchr(s, '/');
		size_t n = e ? (size_t)(e - s) : strlen(s);
		if (at + n + 2 >= sizeof path) {
			snprintf(why, whylen, "path too long");
			return NULL;
		}
		memcpy(path + at, s, n);
		at += n;
		path[at] = 0;
		if (lstat(path, &st)) {
			note_missing(r, rel);
			snprintf(why, whylen, "missing");
			return NULL;
		}
		if (S_ISLNK(st.st_mode)) {
			snprintf(why, whylen, "a symbolic link");
			return NULL;
		}
		if (!e) break;
		if (!S_ISDIR(st.st_mode)) {
			snprintf(why, whylen, "missing");
			return NULL;
		}
		path[at++] = '/';
		s = e + 1;
	}
	if (!S_ISREG(st.st_mode)) {
		snprintf(why, whylen, "not a file");
		return NULL;
	}
	if ((unsigned long long)st.st_size > max) {
		if (max < (1u << 20)) snprintf(why, whylen, "is over %zu KB", max >> 10);
		else snprintf(why, whylen, "is over %zu MB", max >> 20);
		return NULL;
	}
	FILE *fh = fopen(path, "rb");
	uint8_t *b = fh ? malloc((size_t)st.st_size + 1) : NULL;
	size_t got = b ? fread(b, 1, (size_t)st.st_size, fh) : 0;
	if (fh) fclose(fh);
	if (!b || got != (size_t)st.st_size) {
		free(b);
		snprintf(why, whylen, "cannot be read");
		return NULL;
	}
	b[got] = 0;
	note_file(r, rel, &st);
	if (r->source_bytes > (long long)MAX_SOURCE && !r->refused) refuse(r, "the source is over 64 MB");
	*len = got;
	return b;
}

/* The decoded picture at rel (cached), or NULL with a warning (once) naming the key's line. */
static const struct tc_img *picture(struct run *r, const char *rel, int line, const char *key)
{
	for (int i = 0; i < r->npics; i++)
		if (!strcmp(r->pics[i]->rel, rel)) return r->pics[i]->ok ? &r->pics[i]->img : NULL;
	if (r->npics == r->cappics) {
		int cap = r->cappics ? r->cappics * 2 : 64;
		struct pic **more = realloc(r->pics, (size_t)cap * sizeof *more);
		if (!more) return NULL;
		r->pics = more;
		r->cappics = cap;
	}
	struct pic *p = calloc(1, sizeof *p);
	if (!p) return NULL;
	r->pics[r->npics++] = p;
	snprintf(p->rel, sizeof p->rel, "%s", rel);
	char why[160];
	size_t len;
	uint8_t *b = read_rel(r, rel, MAX_PICTURE, &len, why, sizeof why);
	if (b) {
		p->ok = tc_img_decode(b, len, &p->img, why, sizeof why) == 0;
		free(b);
	}
	if (!p->ok) warn(r, line, "%s: picture %s %s (not used)", key, rel, why);
	return p->ok ? &p->img : NULL;
}

static int mkdirs(const char *dir)
{
	char p[1200];
	snprintf(p, sizeof p, "%s", dir);
	for (char *s = p + 1; *s; s++) {
		if (*s != '/') continue;
		*s = 0;
		if (mkdir(p, 0755) && errno != EEXIST) return -1;
		*s = '/';
	}
	return mkdir(p, 0755) && errno != EEXIST ? -1 : 0;
}

/* name in the output folder, written whole to a temporary file first and renamed into place. 0, or -1. */
static int write_out(const char *dir, const char *name, const void *b, size_t len)
{
	char path[1200], tmp[1300];
	snprintf(path, sizeof path, "%s/%s", dir, name);
	snprintf(tmp, sizeof tmp, "%s/.%s.tmp", dir, name);
	FILE *fh = fopen(tmp, "wb");
	if (!fh) return -1;
	int ok = fwrite(b, 1, len, fh) == len;
	ok = !fclose(fh) && ok;
	if (!ok || rename(tmp, path)) {
		unlink(tmp);
		return -1;
	}
	return 0;
}

/* ------------------------------------------------------------------------------------------------ parsing --- */

static void trim(char **s, char **e)
{
	while (*s < *e && (**s == ' ' || **s == '\t')) (*s)++;
	while (*e > *s && ((*e)[-1] == ' ' || (*e)[-1] == '\t' || (*e)[-1] == '\r')) (*e)--;
}

static int parse_wxh(const char *s, char sep, int *w, int *h, int max)
{
	char *end;
	long a = strtol(s, &end, 10);
	if (end == s || *end != sep || a < 1 || a > max || s[0] == '+' || s[0] == '-') return -1;
	const char *t = end + 1;
	long b = strtol(t, &end, 10);
	if (end == t || *end || b < 1 || b > max || t[0] == '+' || t[0] == '-') return -1;
	*w = (int)a;
	*h = (int)b;
	return 0;
}

static int add_ent(struct sec *s, const char *k, size_t kn, const char *v, size_t vn, int line)
{
	if (s->n == s->cap) {
		int cap = s->cap ? s->cap * 2 : 32;
		struct ent *more = realloc(s->e, (size_t)cap * sizeof *more);
		if (!more) return -1;
		s->e = more;
		s->cap = cap;
	}
	struct ent *e = &s->e[s->n];
	e->key = dupn(k, kn);
	e->val = dupn(v, vn);
	e->line = line;
	e->warned = 0;
	if (!e->key || !e->val) return -1;
	s->n++;
	return 0;
}

static int find_size_sec(const struct run *r, int w, int h, int before)
{
	for (int i = 1; i < before; i++)
		if (r->sec[i].kind == SEC_SIZE && r->sec[i].w == w && r->sec[i].h == h) return i;
	return -1;
}

static void parse(struct run *r, const char *text, size_t len)
{
	struct sec *cur = &r->sec[0];
	r->nsec = 1;
	cur->kind = SEC_THEME;
	cur->like = -1;
	int line = 0, skipping = 0;
	for (const char *p = text, *end = text + len; p < end;) {
		const char *nl = memchr(p, '\n', (size_t)(end - p));
		const char *le = nl ? nl : end;
		line++;
		char *s = (char *)p, *e = (char *)le;
		p = nl ? nl + 1 : end;
		if ((size_t)(le - s) > MAX_LINE) {
			warn(r, line, "a line over %d bytes (ignored)", MAX_LINE);
			continue;
		}
		trim(&s, &e);
		if (s == e || *s == '#') continue;
		if (*s == '[') {
			char head[MAX_LINE + 1];
			int w, h, n = (int)(e - s);
			memcpy(head, s, (size_t)n);
			head[n] = 0;
			skipping = 0;
			if (!strcmp(head, "[theme]")) {
				cur = &r->sec[0];
				continue;
			}
			int kind = !strncmp(head, "[size ", 6) ? SEC_SIZE : !strncmp(head, "[shape ", 7) ? SEC_SHAPE : -1;
			if (kind >= 0 && head[n - 1] == ']') {
				head[n - 1] = 0;
				if (kind == SEC_SIZE ? parse_wxh(head + 6, 'x', &w, &h, 4096) : parse_wxh(head + 7, ':', &w, &h, 64)) kind = -1;
				head[n - 1] = ']';
			} else {
				kind = -1;
			}
			if (kind < 0) {
				warn(r, line, "a section not understood: %s (its lines are ignored)", head);
				skipping = 1;
				continue;
			}
			int dup = -1;
			for (int i = 1; i < r->nsec; i++)
				if (r->sec[i].kind == kind && r->sec[i].w == w && r->sec[i].h == h) dup = i;
			if (dup >= 0) {
				warn(r, line, "%s again (its keys join the first)", head);
				cur = &r->sec[dup];
				continue;
			}
			if (r->nsec == MAX_SECTIONS) {
				warn(r, line, "more than %d sections (the rest is ignored)", MAX_SECTIONS - 1);
				skipping = 1;
				continue;
			}
			cur = &r->sec[r->nsec++];
			memset(cur, 0, sizeof *cur);
			cur->kind = kind;
			cur->w = w;
			cur->h = h;
			cur->line = line;
			cur->like = -1;
			continue;
		}
		if (skipping) continue;
		char *eq = memchr(s, '=', (size_t)(e - s));
		if (!eq) {
			warn(r, line, "no \"=\" (ignored)");
			continue;
		}
		char *ks = s, *ke = eq, *vs = eq + 1, *ve = e;
		trim(&ks, &ke);
		trim(&vs, &ve);
		int bad = ks == ke;
		for (char *c = ks; c < ke && !bad; c++)
			if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || *c == '.' || *c == '_' || *c == '-'))
				bad = 1;
		if (bad) {
			warn(r, line, "not a key (ignored)");
			continue;
		}
		if ((size_t)(ke - ks) == 4 && !strncmp(ks, "like", 4)) {
			int w, h;
			char v[64];
			snprintf(v, sizeof v, "%.*s", (int)(ve - vs), vs);
			int other = cur->kind == SEC_SIZE && !parse_wxh(v, 'x', &w, &h, 4096) ? find_size_sec(r, w, h, (int)(cur - r->sec)) : -1;
			if (cur->kind != SEC_SIZE) warn(r, line, "like: only in a [size] section (ignored)");
			else if (other < 0) warn(r, line, "like = %s: no [size %s] before this one (ignored)", v, v);
			else cur->like = other;
			continue;
		}
		if (add_ent(cur, ks, (size_t)(ke - ks), vs, (size_t)(ve - vs), line)) return;
	}
}

/* The entry of key in a section (the last one), following like = to the sections it copies. */
static struct ent *in_sec(struct run *r, int si, const char *key)
{
	for (int depth = 0; si >= 0 && depth < MAX_SECTIONS; depth++) {
		struct sec *s = &r->sec[si];
		for (int i = s->n - 1; i >= 0; i--)
			if (!strcmp(s->e[i].key, key)) return &s->e[i];
		si = s->like;
	}
	return NULL;
}

/* The section for a w x h screen: its [size], else the nearest [shape] (the smallest difference of the ratios in
 * thousandths, the first of a tie), else -1. */
static int sec_for(const struct run *r, int w, int h)
{
	int best = -1, bestd = 0;
	for (int i = 1; i < r->nsec; i++)
		if (r->sec[i].kind == SEC_SIZE && r->sec[i].w == w && r->sec[i].h == h) return i;
	for (int i = 1; i < r->nsec; i++) {
		if (r->sec[i].kind != SEC_SHAPE) continue;
		int d = abs((int)((long long)w * r->sec[i].h * 1000 / ((long long)h * r->sec[i].w)) - 1000);
		if (best < 0 || d < bestd) best = i, bestd = d;
	}
	return best;
}

static struct ent *theme_key(struct run *r, const char *key) { return in_sec(r, 0, key); }

/* A per-size key at w x h: its size or shape section's, else [theme]'s. */
static struct ent *size_key(struct run *r, int w, int h, const char *key)
{
	int s = sec_for(r, w, h);
	struct ent *e = s >= 0 ? in_sec(r, s, key) : NULL;
	return e ? e : in_sec(r, 0, key);
}

/* ------------------------------------------------------------------------------------------- the keys --- */

static int sys_index(const struct run *r, const char *s)
{
	for (int i = 0; i < r->nsys + 2; i++) /* the systems, then _default and _settings */
		if (!strcmp(r->sys[i], s)) return i;
	return -1;
}

static int role_index(const char *s, size_t n)
{
	for (int i = 0; i < PP_ROLE_COUNT; i++)
		if (strlen(pp_role_names[i]) == n && !strncmp(pp_role_names[i], s, n)) return i;
	return -1;
}

static int trole_index(const char *s, size_t n)
{
	for (int i = 0; i < TR_COUNT; i++)
		if (strlen(thm_trole_names[i]) == n && !strncmp(thm_trole_names[i], s, n)) return i;
	return -1;
}

static int face_name_ok(const char *s, size_t n)
{
	if (!n || n >= THM_FACE_NAME) return 0;
	for (size_t i = 0; i < n; i++)
		if (!((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= '0' && s[i] <= '9') || s[i] == '-')) return 0;
	return !(n == 4 && !strncmp(s, "body", 4)) && !(n == 3 && !strncmp(s, THM_CJK_FACE, 3));
}

/* The per-size lengths: key, value, the side a fraction is of (0 width, 1 height), the artwork view's default and
 * the row view's (millionths of that side). */
static const struct { const char *key; int v, axis; int32_t art, row; } LENGTHS[] = {
	{ "home.logo.x", THM_HOME_LOGO_X, 0, 500000, 500000 },
	{ "home.logo.y", THM_HOME_LOGO_Y, 1, 500000, 500000 },
	{ "home.logo.w", THM_HOME_LOGO_W, 0, 600000, 600000 },
	{ "home.logo.h", THM_HOME_LOGO_H, 1, 350000, 350000 },
	{ "home.clock.x", THM_HOME_CLOCK_X, 0, 35938, 35938 },
	{ "home.clock.y", THM_HOME_CLOCK_Y, 1, 47917, 47917 },
	{ "home.clock.pad_x", THM_HOME_CLOCK_PAD_X, 0, 10938, 10938 },
	{ "home.clock.pad_y", THM_HOME_CLOCK_PAD_Y, 1, 16667, 16667 },
	{ "home.status.right", THM_HOME_STATUS_RIGHT, 0, 968750, 981250 },
	{ "home.status.y", THM_HOME_STATUS_Y, 1, 62500, 37500 },
	{ "home.status.pad_x", THM_HOME_STATUS_PAD_X, 0, 10938, 0 },
	{ "home.status.pad_y", THM_HOME_STATUS_PAD_Y, 1, 10417, 0 },
	{ "home.status.gap", THM_HOME_STATUS_GAP, 0, 9400, 15625 },
	{ "home.help.x", THM_HOME_HELP_X, 0, 500000, 18750 },
	{ "home.help.bottom", THM_HOME_HELP_BOTTOM, 1, 937500, 983333 },
	{ "home.help.pad_x", THM_HOME_HELP_PAD_X, 0, 15625, 0 },
	{ "home.help.pad_y", THM_HOME_HELP_PAD_Y, 1, 14583, 0 },
	{ "home.help.margin", THM_HOME_HELP_MARGIN, 0, 12500, 18750 },
	{ "home.info.y", THM_HOME_INFO_Y, 1, 720000, 720000 },
	{ "home.info.pad_x", THM_HOME_INFO_PAD_X, 0, 21900, 21900 },
	{ "home.info.pad_y", THM_HOME_INFO_PAD_Y, 1, 12500, 12500 },
	{ "home.info.margin", THM_HOME_INFO_MARGIN, 0, 12500, 12500 },
	{ "home.row.x", THM_HOME_ROW_X, 0, 225000, 225000 },
	{ "home.row.y", THM_HOME_ROW_Y, 1, 733000, 733000 },
	{ "home.row.step", THM_HOME_ROW_STEP, 0, 277000, 277000 },
	{ "home.icon.size", THM_HOME_ICON_SIZE, 1, 260000, 260000 },
	{ "home.icon.size_selected", THM_HOME_ICON_SIZE_SELECTED, 1, 370000, 370000 },
	{ "home.name.x", THM_HOME_NAME_X, 0, 81250, 81250 },
	{ "home.name.y", THM_HOME_NAME_Y, 1, 370833, 370833 },
	{ "home.name.w", THM_HOME_NAME_W, 0, 843750, 843750 },
	{ "home.count.x", THM_HOME_COUNT_X, 0, 81250, 81250 },
	{ "home.count.y", THM_HOME_COUNT_Y, 1, 454167, 454167 },
};
#define NLENGTHS ((int)(sizeof LENGTHS / sizeof LENGTHS[0]))

static const char *const THEME_KEYS[] = {
	"format", "theme.name", "theme.version", "theme.author", "theme.licence", "theme.licence_file", "theme.noncommercial",
	"theme.source", "theme.description", "view.home", "view.games", "font.body", "chrome.bars", "chrome.title_line",
	"chrome.row", "chrome.border", "chrome.scroll", "background.tile", "background.dim", "background.scale", "move.kind",
	"move.ms", "move.ease", "move.pile", "fade_in_ms", "icon.tint", "icon.scale", "home.art.scale", "home.art.opacity",
	"home.art.fit", "home.stripe.opacity", "home.stripe.opacity_other", "home.icon.opacity_other", "home.bar.opacity",
	"home.name.shadow", "home.help.align", "home.status.clock", "home.status.icons", "home.cart.label",
};
static const char *const SIZE_KEYS[] = { "chrome.title_line.px", "home.background.picture", "home.stripes.visible" };

enum { K_UNKNOWN, K_THEME, K_SIZE, K_BOTH };

/* Which kind of key: per theme, per size, either (background.picture), or unknown (*why: a reason beyond "unknown"). */
static int key_kind(const struct run *r, const char *k, const char **why)
{
	*why = NULL;
	for (size_t i = 0; i < sizeof THEME_KEYS / sizeof THEME_KEYS[0]; i++)
		if (!strcmp(k, THEME_KEYS[i])) return K_THEME;
	for (size_t i = 0; i < sizeof SIZE_KEYS / sizeof SIZE_KEYS[0]; i++)
		if (!strcmp(k, SIZE_KEYS[i])) return K_SIZE;
	for (int i = 0; i < NLENGTHS; i++)
		if (!strcmp(k, LENGTHS[i].key)) return K_SIZE;
	if (!strcmp(k, "background.picture")) return K_BOTH;
	if (!strncmp(k, "theme.credits.", 14)) {
		const char *n = k + 14;
		if (*n >= '1' && *n <= '9' && strspn(n, "0123456789") == strlen(n) && strlen(n) <= 3) return K_THEME;
		return K_UNKNOWN;
	}
	if (!strncmp(k, "colour.", 7)) return role_index(k + 7, strlen(k + 7)) >= 0 ? K_THEME : K_UNKNOWN;
	if (!strncmp(k, "face.", 5)) {
		const char *n = k + 5, *dot = strrchr(n, '.');
		if (!dot || !face_name_ok(n, (size_t)(dot - n))) {
			*why = "a face's name is 1-23 of a-z 0-9 \"-\" (not body or cjk)";
			return K_UNKNOWN;
		}
		return !strcmp(dot, ".file") || !strcmp(dot, ".grid") || !strcmp(dot, ".gamma") ? K_THEME : K_UNKNOWN;
	}
	if (!strncmp(k, "font.", 5)) {
		const char *n = k + 5, *dot = strchr(n, '.');
		if (!dot || trole_index(n, (size_t)(dot - n)) < 0) return K_UNKNOWN;
		if (!strcmp(dot, ".face") || !strcmp(dot, ".case")) return K_THEME;
		if (!strcmp(dot, ".size") || !strcmp(dot, ".size_large")) return K_SIZE;
		return K_UNKNOWN;
	}
	/* The Shelf's keys (shelf@1, DESIGN 3.5 and 6.2). */
	static const char *const SHELF_THEME[] = { "shelf.cover.fit", "shelf.cover.anchor", "shelf.cover.max_aspect", "shelf.cover.border",
	                                           "shelf.side.scale", "shelf.side.opacity", "shelf.ledge", "shelf.marker", "shelf.name",
	                                           "shelf.position", "shelf.label.name", "frame.scale", "shelf.launch", "shelf.launch.dir",
	                                           "shelf.launch.ms", "shelf.launch.ease", "shelf.return", "shelf.return.ms",
	                                           "shelf.cover.source", "shelf.open", "shelf.open.ms", "shelf.flip" };
	static const char *const SHELF_SIZE[] = { "shelf.frame.w", "shelf.frame.h", "shelf.cover.w", "shelf.cover.h", "shelf.gap",
	                                          "shelf.y", "shelf.launch.distance", "shelf.slot.y", "shelf.cover.radius" };
	/* The slot strips: the theme's, or a size section's own (made for that screen's width). */
	if (!strcmp(k, "shelf.slot.back") || !strcmp(k, "shelf.slot.front") || !strcmp(k, "shelf.slot.plugged")) return K_BOTH;
	for (size_t i = 0; i < sizeof SHELF_THEME / sizeof SHELF_THEME[0]; i++)
		if (!strcmp(k, SHELF_THEME[i])) return K_THEME;
	for (size_t i = 0; i < sizeof SHELF_SIZE / sizeof SHELF_SIZE[0]; i++)
		if (!strcmp(k, SHELF_SIZE[i])) return K_SIZE;
	if (!strncmp(k, "frame.", 6)) { /* frame.<KEY>.<part>: KEY a system, _default or _folder */
		const char *n = k + 6, *dot = strchr(n, '.');
		static const char *const parts[] = { ".picture", ".cover", ".label", ".fit", ".anchor", ".shape", ".slot.back", ".slot.front",
		                                     ".launch", ".return", ".overlay", ".tint", ".mask", ".source", ".label.radius",
		                                     ".label.text", ".label.align", ".label.area", ".flip.depth", ".flip.edge",
		                                     ".flip.colour", ".flip.mirror", ".flip.shown", ".flip.recess" };
		if (!dot) return K_UNKNOWN;
		char key[40];
		size_t len = (size_t)(dot - n);
		if (len >= sizeof key) return K_UNKNOWN;
		memcpy(key, n, len);
		key[len] = 0;
		if (strcmp(key, SHF_FOLDER_KEY) && (sys_index(r, key) < 0 || !strcmp(key, THM_SETTINGS_KEY))) {
			*why = "no such system";
			return K_UNKNOWN;
		}
		for (size_t i = 0; i < sizeof parts / sizeof parts[0]; i++)
			if (!strcmp(dot, parts[i])) return K_THEME;
		return K_UNKNOWN;
	}
	const char *sys = !strncmp(k, "icon.", 5) ? k + 5 : !strncmp(k, "home.art.", 9) ? k + 9 : !strncmp(k, "home.logo.", 10) ? k + 10 : NULL;
	if (sys) {
		if (sys_index(r, sys) >= 0) return K_THEME;
		*why = "no such system";
		return K_UNKNOWN;
	}
	return K_UNKNOWN;
}

/* Warnings for every line whose key is not taken: unknown keys, per-theme keys in a size or shape section. */
static void check_keys(struct run *r)
{
	for (int si = 0; si < r->nsec; si++) {
		struct sec *s = &r->sec[si];
		for (int i = 0; i < s->n; i++) {
			const char *why;
			int k = key_kind(r, s->e[i].key, &why);
			if (k == K_UNKNOWN) {
				warn(r, s->e[i].line, "%s: %s (ignored)", s->e[i].key, why ? why : "unknown key");
				s->e[i].warned = 1;
			} else if (si && k == K_THEME) {
				warn(r, s->e[i].line, "%s: a per-theme key in a size or shape section (ignored)", s->e[i].key);
				s->e[i].warned = 1;
			}
			for (int j = 0; j < i && !s->e[i].warned; j++)
				if (!strcmp(s->e[j].key, s->e[i].key) && !s->e[j].warned) {
					warn(r, s->e[j].line, "%s: given again on line %d (this one is ignored)", s->e[j].key, s->e[i].line);
					s->e[j].warned = 1;
				}
		}
	}
}

/* ---- values ---- */

static void bad_value(struct run *r, struct ent *e, const char *what)
{
	if (e->warned) return;
	e->warned = 1;
	warn(r, e->line, "%s = %s: %s (the default is used)", e->key, e->val, what);
}

/* A decimal (up to 9 digits after the point) in millionths, rounded half up, at most max. 0, or -1. */
static int dec(const char *s, int64_t max, int64_t *out)
{
	const char *p = s;
	int64_t whole = 0;
	if (!(*p >= '0' && *p <= '9') && *p != '.') return -1;
	while (*p >= '0' && *p <= '9') {
		whole = whole * 10 + (*p++ - '0');
		if (whole > 100000) return -1;
	}
	int64_t frac = 0, scale = 1;
	if (*p == '.') {
		p++;
		int n = 0;
		while (*p >= '0' && *p <= '9') {
			if (++n > 9) return -1;
			frac = frac * 10 + (*p++ - '0');
			scale *= 10;
		}
		if (!n && p - s == 1) return -1;
	}
	if (*p) return -1;
	int64_t v = whole * 1000000 + (frac * 1000000 * 2 + scale) / (2 * scale);
	if (v > max) return -1;
	*out = v;
	return 0;
}

static int whole_number(const char *s, int lo, int hi, int *out)
{
	char *end;
	if (!*s || !((*s >= '0' && *s <= '9') || (*s == '-' && s[1] >= '0' && s[1] <= '9'))) return -1;
	long v = strtol(s, &end, 10);
	if (*end || v < lo || v > hi) return -1;
	*out = (int)v;
	return 0;
}

/* millionths of n, rounded (themefile.h tf_of). */
static int of(int64_t millionths, int n) { return (int)((millionths * n + 500000) / 1000000); }

static int colour(const char *s, uint32_t *out)
{
	if (strlen(s) != 6) return -1;
	uint32_t v = 0;
	for (int i = 0; i < 6; i++) {
		char c = s[i];
		int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
		if (d < 0) return -1;
		v = v << 4 | (uint32_t)d;
	}
	*out = v;
	return 0;
}

static int word_of(struct run *r, const char *key, const char *const *list, int n, int def)
{
	struct ent *e = theme_key(r, key);
	if (!e || e->warned) return def;
	int i = thm_word(list, n, e->val);
	if (i < 0) bad_value(r, e, "not one of its words");
	return i < 0 ? def : i;
}

/* shelf.cover.source, frame.<KEY>.source: SHF_SOURCE_*, else def (a warning when given). */
static int source_of(struct run *r, const char *key, int def)
{
	struct ent *e = theme_key(r, key);
	if (!e || e->warned) return def;
	int i = shf_source_of(e->val);
	if (i < 0) bad_value(r, e, "label, boxart or both, in order of preference");
	return i < 0 ? def : i;
}

static int number_of(struct run *r, const char *key, int lo, int hi, int def)
{
	struct ent *e = theme_key(r, key);
	int v;
	if (!e || e->warned) return def;
	if (whole_number(e->val, lo, hi, &v)) {
		char what[64];
		snprintf(what, sizeof what, "a whole number %d..%d", lo, hi);
		bad_value(r, e, what);
		return def;
	}
	return v;
}

static int32_t opacity_of(struct run *r, const char *key, int32_t def)
{
	struct ent *e = theme_key(r, key);
	int64_t v;
	if (!e || e->warned) return def;
	if (dec(e->val, 1000000, &v)) {
		bad_value(r, e, "an opacity 0..1");
		return def;
	}
	return (int32_t)v;
}

static int on_off(struct run *r, const char *key, int def)
{
	struct ent *e = theme_key(r, key);
	if (!e || e->warned) return def;
	if (!strcmp(e->val, "on")) return 1;
	if (!strcmp(e->val, "off")) return 0;
	bad_value(r, e, "on or off");
	return def;
}

static const char *text_of(struct run *r, const char *key, const char *def)
{
	struct ent *e = theme_key(r, key);
	return e && !e->warned && e->val[0] ? e->val : def;
}

/* A per-size length at w x h in pixels ("52px", or a fraction of the side), or NO_VALUE when not given or bad. */
static int32_t length_at(struct run *r, int w, int h, const char *key, int axis)
{
	struct ent *e = size_key(r, w, h, key);
	if (!e || e->warned) return NO_VALUE;
	size_t n = strlen(e->val);
	int v;
	if (n > 2 && !strcmp(e->val + n - 2, "px")) {
		char num[32];
		snprintf(num, sizeof num, "%.*s", (int)(n - 2), e->val);
		if (!whole_number(num, 0, 8192, &v)) return v;
	} else {
		int64_t m;
		if (!dec(e->val, 8000000, &m)) return of(m, axis ? h : w);
	}
	bad_value(r, e, "a length (\"52px\" or a fraction of the screen)");
	return NO_VALUE;
}

/* "word@n": the view's index in list (version 1 only), else -1 with *asked_other. */
static int view_of(struct run *r, const char *key, const char *const *list, int n, int *asked_other, char *word, size_t wl)
{
	struct ent *e = theme_key(r, key);
	*asked_other = 0;
	snprintf(word, wl, "%s@1", list[0]);
	if (!e || e->warned) return 0;
	char name[64];
	int ver = 1;
	const char *at = strchr(e->val, '@');
	snprintf(name, sizeof name, "%.*s", at ? (int)(at - e->val) : (int)strlen(e->val), e->val);
	if (at && whole_number(at + 1, 1, 1000000, &ver)) ver = -1;
	snprintf(word, wl, "%s", e->val);
	int i = thm_word(list, n, name);
	if (i >= 0 && ver == 1) return i;
	*asked_other = 1;
	warn(r, e->line, "%s = %s: this menu has %s; %s@1 is used, the rest of the theme kept", key, e->val,
	     i >= 0 && ver > 1 ? "an earlier version" : "no such view", list[0]);
	e->warned = 1;
	return 0;
}

/* ---- the theme's own values (every size's) ---- */

static void theme_values(struct run *r)
{
	/* Roles: those given, the rest derived (theme.h pp_roles_derive). */
	r->given = 0;
	pp_roles_hangar(&r->roles);
	for (int i = 0; i < PP_ROLE_COUNT; i++) {
		char key[64];
		snprintf(key, sizeof key, "colour.%s", pp_role_names[i]);
		struct ent *e = theme_key(r, key);
		uint32_t c;
		if (!e || e->warned) continue;
		if (i == PR_HINT_KEY && !strcmp(e->val, "auto")) continue;
		if (colour(e->val, &c)) {
			bad_value(r, e, "a colour rrggbb");
			continue;
		}
		pp_role_set(&r->roles, i, c);
		r->given |= 1u << i;
	}
	pp_roles_derive(&r->roles, r->given);

	r->view_home = view_of(r, "view.home", thm_home_views, HV_COUNT, &r->home_asked, r->view_home_word, sizeof r->view_home_word);
	r->view_games = view_of(r, "view.games", thm_games_views, GV_COUNT, &r->games_asked, r->view_games_word, sizeof r->view_games_word);
	r->body = word_of(r, "font.body", thm_body_fonts, THM_BODY_FONTS, 3);
	r->bars = word_of(r, "chrome.bars", thm_words_bars, THM_BARS_COUNT, THM_BARS_FILLED);
	r->title_line = word_of(r, "chrome.title_line", thm_words_line, THM_LINE_COUNT, THM_LINE_SOLID);
	r->row = word_of(r, "chrome.row", thm_words_row, THM_ROW_COUNT, THM_ROW_BAR);
	r->border = number_of(r, "chrome.border", 0, 4, 0);
	r->scroll = word_of(r, "chrome.scroll", thm_words_scroll, THM_SCROLL_COUNT, THM_SCROLL_BAR);
	r->tint = word_of(r, "icon.tint", thm_words_tint, THM_TINT_COUNT, THM_TINT_ROLE);
	r->move_kind = word_of(r, "move.kind", thm_words_move, THM_MOVE_COUNT, THM_MOVE_SLIDE);
	r->move_ms = number_of(r, "move.ms", 0, 600, 220);
	r->move_ease = word_of(r, "move.ease", thm_words_ease, THM_EASE_COUNT, THM_EASE_CUBIC_OUT);
	r->move_pile = number_of(r, "move.pile", 1, 16, 3);
	r->fade_in = number_of(r, "fade_in_ms", 0, 2000, 150);
	r->bg_dim = opacity_of(r, "background.dim", 0);
	static const char *const scale_words[] = { "area", "nearest" };
	r->bg_nearest = word_of(r, "background.scale", scale_words, 2, 0);
	r->icon_nearest = word_of(r, "icon.scale", scale_words, 2, 0);
	r->art_nearest = word_of(r, "home.art.scale", scale_words, 2, 0);

	const int art = r->view_home == HV_ARTWORK, rowv = r->view_home == HV_ROW;
	r->bar_opacity = opacity_of(r, "home.bar.opacity", art ? 930000 : 0);
	r->stripe_op = opacity_of(r, "home.stripe.opacity", 1000000);
	r->stripe_op_other = opacity_of(r, "home.stripe.opacity_other", 500000);
	r->icon_op_other = opacity_of(r, "home.icon.opacity_other", 1000000);
	r->art_opacity = opacity_of(r, "home.art.opacity", 1000000);
	r->name_shadow = art ? 550000 : 0;
	struct ent *e = theme_key(r, "home.name.shadow");
	if (e && !e->warned) {
		int64_t v;
		if (!strcmp(e->val, "on")) r->name_shadow = 550000;
		else if (!strcmp(e->val, "off")) r->name_shadow = 0;
		else if (!dec(e->val, 1000000, &v)) r->name_shadow = (int32_t)v;
		else bad_value(r, e, "on, off or an opacity 0..1");
	}
	r->help_align = word_of(r, "home.help.align", thm_words_align, THM_ALIGN_COUNT, rowv ? THM_ALIGN_LEFT : THM_ALIGN_CENTRE);
	r->status_clock = word_of(r, "home.status.clock", thm_words_clock, THM_CLOCK_COUNT, rowv ? THM_CLOCK_JOINED : THM_CLOCK_APART);
	r->status_icons = word_of(r, "home.status.icons", thm_words_icons, THM_ICONS_COUNT, rowv ? THM_ICONS_BEFORE : THM_ICONS_AFTER);
	r->art_fit = word_of(r, "home.art.fit", thm_words_fit, THM_FIT_COUNT, THM_FIT_HEIGHT);
	r->cart_label = word_of(r, "home.cart.label", thm_words_cart_label, THM_CART_LABEL_COUNT, THM_CART_LABEL_NONE);

	/* Faces: every face.<name>.* key; a text role's face. */
	for (int i = 0; i < r->sec[0].n; i++) {
		struct ent *f = &r->sec[0].e[i];
		if (f->warned || strncmp(f->key, "face.", 5)) continue;
		const char *n = f->key + 5, *dot = strrchr(n, '.');
		int k = -1;
		for (int j = 0; j < r->nfaces; j++)
			if (strlen(r->face[j].name) == (size_t)(dot - n) && !strncmp(r->face[j].name, n, (size_t)(dot - n))) k = j;
		if (k < 0) {
			if (r->nfaces == MAX_FACES) {
				warn(r, f->line, "%s: more than %d faces (ignored)", f->key, MAX_FACES);
				continue;
			}
			k = r->nfaces++;
			memset(&r->face[k], 0, sizeof r->face[k]);
			snprintf(r->face[k].name, sizeof r->face[k].name, "%.*s", (int)(dot - n), n);
			r->face[k].gamma = 1000000;
		}
		struct face *fc = &r->face[k];
		if (!strcmp(dot, ".file")) {
			if (path_ok(f->val)) bad_value(r, f, "not a path inside the theme's folder");
			else snprintf(fc->file, sizeof fc->file, "%s", f->val);
		} else if (!strcmp(dot, ".grid")) {
			int u, em;
			if (parse_wxh(f->val, '/', &u, &em, 65535)) bad_value(r, f, "U/E: a pixel's font units of an E-unit em");
			else fc->grid_u = u, fc->grid_e = em;
		} else {
			int64_t g;
			if (dec(f->val, 3000000, &g) || g < 100000) bad_value(r, f, "a gamma 0.1..3");
			else fc->gamma = (int)g;
		}
	}
	for (int t = 0; t < TR_COUNT; t++) {
		char key[64];
		r->role_face[t] = -1;
		snprintf(key, sizeof key, "font.%s.face", thm_trole_names[t]);
		e = theme_key(r, key);
		if (e && !e->warned && strcmp(e->val, "body")) {
			int k = -1;
			for (int j = 0; j < r->nfaces; j++)
				if (!strcmp(r->face[j].name, e->val)) k = j;
			if (k < 0) bad_value(r, e, "no such face");
			else if (!r->face[k].file[0]) bad_value(r, e, "its face has no file");
			else r->role_face[t] = k;
		}
		snprintf(key, sizeof key, "font.%s.case", thm_trole_names[t]);
		r->role_case[t] = word_of(r, key, thm_words_case, THM_CASE_COUNT, THM_CASE_AS_IS);
	}
}

/* The face's file read and checked once; 0, or -1 (the face is not used, with a warning). */
static int load_face(struct run *r, struct face *f)
{
	if (f->loaded) return f->data ? 0 : -1;
	f->loaded = 1;
	char why[160];
	char key[64];
	snprintf(key, sizeof key, "face.%s.file", f->name);
	struct ent *e = theme_key(r, key);
	f->data = read_rel(r, f->file, MAX_FONT, &f->len, why, sizeof why);
	if (f->data && tc_font_probe(f->data, f->len, &f->upm, why, sizeof why)) {
		free(f->data);
		f->data = NULL;
	}
	if (!f->data) {
		warn(r, e ? e->line : 0, "%s: font %s %s (the menu's font is used)", key, f->file, why);
		return -1;
	}
	if (f->grid_u && f->grid_e != f->upm)
		warn(r, 0, "face.%s.grid = %d/%d: the font's em is %d units (its own is used)", f->name, f->grid_u, f->grid_e, f->upm);
	return 0;
}

/* ------------------------------------------------------------------------------------------- strings --- */

static char *xstrdup(const char *s) { return dupn(s, strlen(s)); }

static void lang_default(struct run *r)
{
	struct lang *l = &r->lang[r->nlangs++];
	memset(l, 0, sizeof *l);
	snprintf(l->code, sizeof l->code, "en");
	for (int i = 0; i < pp_system_count && l->ntitles < PP_MAX_SYSTEMS; i++) l->title[l->ntitles++] = xstrdup(pp_systems[i].title);
	l->title[l->ntitles++] = xstrdup("Settings");
	l->hint[l->nhints++] = xstrdup("A Open    Start Settings    F Recent");
	l->hint[l->nhints++] = xstrdup("A Open    Start Settings    Menu Recent");
	l->hint[l->nhints++] = xstrdup("A Open    Start Settings");
	l->count = xstrdup("9999 games");
	l->clock[0] = xstrdup("12:59 am");
	l->clock[1] = xstrdup("12:59 pm");
	l->nclocks = 2;
	l->osd[0] = xstrdup("Vol 100");
	l->osd[1] = xstrdup("Light 10");
	l->nosd = 2;
	l->join = xstrdup("%s \xc2\xb7 %s");
}

/* The strings file (ppthemec(1) --strings): "lang <code>" starts a language; then "title", "hint", "count", "clock",
 * "osd" and "join" lines, a space, the text. 0, or -1 with why. */
static int read_strings(struct run *r, const char *path, char *why, size_t whylen)
{
	FILE *fh = fopen(path, "rb");
	if (!fh) {
		snprintf(why, whylen, "cannot be read");
		return -1;
	}
	char line[MAX_LINE + 2];
	int n = 0;
	struct lang *l = NULL;
	while (fgets(line, sizeof line, fh)) {
		n++;
		size_t len = strlen(line);
		while (len && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = 0;
		if (!len || line[0] == '#') continue;
		char *sp = strchr(line, ' ');
		if (!sp) goto bad;
		*sp = 0;
		const char *k = line, *v = sp + 1;
		if (!strcmp(k, "lang")) {
			if (r->nlangs == MAX_LANGS || strlen(v) >= sizeof l->code) goto bad;
			l = &r->lang[r->nlangs++];
			memset(l, 0, sizeof *l);
			snprintf(l->code, sizeof l->code, "%s", v);
			continue;
		}
		if (!l) goto bad;
		if (!strcmp(k, "title") && l->ntitles < PP_MAX_SYSTEMS + 2) l->title[l->ntitles++] = xstrdup(v);
		else if (!strcmp(k, "hint") && l->nhints < 8) l->hint[l->nhints++] = xstrdup(v);
		else if (!strcmp(k, "count") && !l->count) l->count = xstrdup(v);
		else if (!strcmp(k, "clock") && l->nclocks < 2) l->clock[l->nclocks++] = xstrdup(v);
		else if (!strcmp(k, "osd") && l->nosd < 2) l->osd[l->nosd++] = xstrdup(v);
		else if (!strcmp(k, "join") && !l->join) l->join = xstrdup(v);
		else goto bad;
	}
	fclose(fh);
	for (int i = 0; i < r->nlangs; i++)
		if (!r->lang[i].ntitles || !r->lang[i].nhints || !r->lang[i].count || !r->lang[i].nclocks || !r->lang[i].nosd || !r->lang[i].join) {
			snprintf(why, whylen, "language %s lacks a kind of line", r->lang[i].code);
			return -1;
		}
	if (!r->nlangs) {
		snprintf(why, whylen, "no language");
		return -1;
	}
	return 0;
bad:
	fclose(fh);
	snprintf(why, whylen, "line %d not understood", n);
	return -1;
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

/* ------------------------------------------------------------------------------------------ readability --- */

/* theme.c's luminance with a table of its channel values (the same sums), for checks over every pixel of a
 * picture. */
static double lum_lut[256];
static int lum_ready;
static double lum(uint32_t c)
{
	if (!lum_ready) {
		for (int i = 0; i < 256; i++) {
			double x = i / 255.0;
			lum_lut[i] = x <= 0.03928 ? x / 12.92 : pow((x + 0.055) / 1.055, 2.4);
		}
		lum_ready = 1;
	}
	return 0.2126 * lum_lut[(c >> 16) & 255] + 0.7152 * lum_lut[(c >> 8) & 255] + 0.0722 * lum_lut[c & 255];
}
static double contrast(uint32_t a, uint32_t b)
{
	double la = lum(a), lb = lum(b);
	return la > lb ? (la + 0.05) / (lb + 0.05) : (lb + 0.05) / (la + 0.05);
}

static int contrast_ok(struct run *r, const char *a_name, uint32_t a, const char *b_name, uint32_t b, double need, const char *where)
{
	double c = pp_contrast(a, b);
	if (c + 1e-9 >= need) return 1;
	refuse(r, "readability: %s %06x on %s %06x is %.2f:1 (%.1f:1 needed%s%s)", a_name, a, b_name, b, c, need, where ? ", " : "",
	       where ? where : "");
	return 0;
}

static void check_roles(struct run *r)
{
	const struct pp_roles *t = &r->roles;
	static const int text_roles[] = { PR_TEXT, PR_TEXT_DIM, PR_TITLE_TEXT, PR_WARNING, PR_HINT_KEY };
	static const int icon_roles[] = { PR_STATUS, PR_CHARGING, PR_BATTERY_LOW };
	for (unsigned i = 0; i < sizeof text_roles / sizeof text_roles[0]; i++) {
		pp_px c = pp_role_get(t, text_roles[i]);
		contrast_ok(r, pp_role_names[text_roles[i]], c, "background", t->background, 4.5, NULL);
		contrast_ok(r, pp_role_names[text_roles[i]], c, "panel", t->panel, 4.5, NULL);
	}
	contrast_ok(r, "selected_text", t->selected_text, "selected_row", t->selected_row, 4.5, NULL);
	for (unsigned i = 0; i < sizeof icon_roles / sizeof icon_roles[0]; i++) {
		pp_px c = pp_role_get(t, icon_roles[i]);
		contrast_ok(r, pp_role_names[icon_roles[i]], c, "background", t->background, 3.0, NULL);
		contrast_ok(r, pp_role_names[icon_roles[i]], c, "panel", t->panel, 3.0, NULL);
	}
	/* Scroll bars: a warning only (the menu's own Backgrounds have line under 3:1 on background). */
	double lc = pp_contrast(t->line, t->background);
	if (lc < 3.0) warn(r, 0, "readability: line %06x on background %06x is %.2f:1 (3:1 advised for scroll bars)", t->line, t->background, lc);
	/* Settings > Accent colour's presets on the theme's colours: white on each, button names derived. */
	for (int a = 0; a < PP_ACCENT_COUNT; a++) {
		char where[80];
		snprintf(where, sizeof where, "with Accent colour %s", pp_accents[a].name);
		pp_px hk = pp_hint_key(pp_accents[a].colour, t->background, t->panel);
		contrast_ok(r, "hint_key", hk, "background", t->background, 4.5, where);
		contrast_ok(r, "hint_key", hk, "panel", t->panel, 4.5, where);
	}
	/* The theme's accent family with each of Settings > Background's palettes. */
	for (int b = 0; b < PP_BG_COUNT; b++) {
		char where[80];
		snprintf(where, sizeof where, "with Background %s", pp_palettes[b].name);
		struct pp_roles u;
		pp_roles_resolve(t, b, PP_SET_THEME, &u);
		contrast_ok(r, "hint_key", u.hint_key, "background", u.background, 4.5, where);
		contrast_ok(r, "hint_key", u.hint_key, "panel", u.panel, 4.5, where);
	}
}

/* At most 2 % of the pixels in (x, y, w, h) of an opaque picture, under a bar of colour bar at opacity op (millionths)
 * where op > 0, may read under 4.5:1 with each text colour. 0, or -1 (refused). */
static int picture_reads(struct run *r, const struct tc_img *img, int x0, int y0, int w, int h, uint32_t bar, int32_t op,
                         const int *roles, int nroles, const char *what)
{
	if (x0 < 0) w += x0, x0 = 0;
	if (y0 < 0) h += y0, y0 = 0;
	if (x0 + w > img->w) w = img->w - x0;
	if (y0 + h > img->h) h = img->h - y0;
	if (w <= 0 || h <= 0) return 0;
	for (int k = 0; k < nroles; k++) {
		const pp_px c = pp_role_get(&r->roles, roles[k]);
		long long bad = 0, all = (long long)w * h;
		for (int y = y0; y < y0 + h; y++)
			for (int x = x0; x < x0 + w; x++) {
				uint32_t p = img->px[(size_t)y * img->w + x] & 0xFFFFFFu;
				if (op > 0) p = pp_mix(p, bar, (int)((op + 500) / 1000));
				if (contrast(c, p) < 4.5) bad++;
			}
		if (bad * 100 > all * 2) {
			refuse(r, "readability: %s %06x on %s: %.2f %% of its pixels under 4.5:1 (2 %% allowed)", pp_role_names[roles[k]], c, what,
			       100.0 * (double)bad / (double)all);
			return -1;
		}
	}
	return 0;
}

/* ------------------------------------------------------------------------------------------- layout --- */

/* The menu's hints.c pp_hints_fit: the gaps between pairs narrower, one space at a time off the widest, never below
 * two, until the line fits max_cols. 1 when it fits. */
static int hints_fit(const char *hints, int max_cols, char *out, size_t outlen)
{
	enum { GAPS = 16 };
	size_t len = strlen(hints);
	int cols = tc_utf8_cols(hints);
	const char *at[GAPS];
	int was[GAPS], now[GAPS], n = 0;
	for (const char *p = hints; n < GAPS && (p = strstr(p, "  ")) != NULL;) {
		const char *q = p;
		while (*q == ' ') q++;
		at[n] = p;
		was[n] = now[n] = (int)(q - p);
		n++;
		p = q;
	}
	while (cols > max_cols) {
		int widest = -1;
		for (int i = 0; i < n; i++)
			if (now[i] > 2 && (widest < 0 || now[i] > now[widest])) widest = i;
		if (widest < 0) break;
		now[widest]--;
		cols--;
	}
	size_t o = 0;
	const char *p = hints;
	for (int i = 0; i <= n; i++) {
		const char *end = i < n ? at[i] : hints + len;
		for (; p < end && o + 1 < outlen; p++) out[o++] = *p;
		if (i == n) break;
		for (int k = 0; k < now[i] && o + 1 < outlen; k++) out[o++] = ' ';
		p = end + was[i];
	}
	out[o] = 0;
	return cols <= max_cols;
}

/* The help line as the carousel draws it (carousel.c help_fit): the gaps narrower until it fits max px. */
static const char *help_fit(const struct tc_font *f, const char *hints, int max, char *buf, size_t len)
{
	if (tc_font_width(f, hints) <= max) return hints;
	for (int cols = tc_utf8_cols(hints) - 1; cols > 0; cols--) {
		int fits = hints_fit(hints, cols, buf, len);
		if (tc_font_width(f, buf) <= max) return buf;
		if (!fits) return buf;
	}
	return hints;
}

/* carousel.c in_case: capitals for a-z and the Latin-1 letters U+00E0..U+00FE but U+00F7. */
static const char *in_case(int upper, const char *s, char *buf, size_t len)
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

/* The fonts of the home view's four texts: help, status, the info line (artwork) or count (row), name. */
enum { LR_HELP, LR_STATUS, LR_INFO, LR_NAME, LR_COUNT };

struct lfonts {
	const struct tc_font *f[LR_COUNT];
	struct tc_font cells; /* the menu's own font, for a text in it */
};

/* The font a text draws in: the role's, or the menu's when the role's lacks a wide character (as carousel.c
 * font_for). */
static const struct tc_font *font_for(const struct lfonts *L, int role, const char *s)
{
	return tc_font_covers(L->f[role], s) ? L->f[role] : &L->cells;
}
#define LW(role, s) tc_font_width(font_for(&L, role, s), s)
#define LH(role) (L.f[role]->ascent + L.f[role]->descent)

/* carousel.c cr_layout_check, at one screen size, text size and language. 0, or -1 with why. */
static int layout_check(const struct run *r, const struct pp_thm *t, int w, int h, const struct lfonts *Lp, const struct lang *lg,
                        int need_cover, char *why, size_t whylen)
{
	const struct lfonts L = *Lp;
#define RULE(cond, text) do { if (!(cond)) { snprintf(why, whylen, "%s", text); return -1; } } while (0)
#define V(k) (t->v[k])
	const int rowv = t->v[THM_VIEW_HOME] == HV_ROW, joined = V(THM_HOME_STATUS_CLOCK) == THM_CLOCK_JOINED;
	const int lh = LH(LR_STATUS), icons = 14;
	const int status_bottom = V(THM_HOME_STATUS_Y) + (lh > icons ? lh : icons) / 2 + V(THM_HOME_STATUS_PAD_Y);
	const int help_bottom = V(THM_HOME_HELP_BOTTOM);
	const int help_top = help_bottom - LH(LR_HELP) - 2 * V(THM_HOME_HELP_PAD_Y);
	if (rowv) {
		const int name_top = V(THM_HOME_NAME_Y), name_bottom = name_top + LH(LR_NAME);
		const int count_top = V(THM_HOME_COUNT_Y), count_bottom = count_top + LH(LR_INFO);
		const int big = V(THM_HOME_ICON_SIZE_SELECTED), small = V(THM_HOME_ICON_SIZE);
		const int icons_top = V(THM_HOME_ROW_Y) - big / 2, icons_bottom = V(THM_HOME_ROW_Y) + big / 2;
		RULE(status_bottom <= name_top, "the status reaches the name");
		RULE(name_bottom <= count_top, "the name reaches the count");
		RULE(count_bottom <= icons_top, "the count reaches the icons");
		RULE(icons_bottom <= help_top, "the icons reach the help");
		RULE(help_bottom <= h && V(THM_HOME_STATUS_Y) - lh / 2 >= 0, "off the screen");
		RULE(small <= big && V(THM_HOME_ROW_STEP) >= small, "the icons overlap");
		RULE(V(THM_HOME_NAME_X) + V(THM_HOME_NAME_W) <= w, "the name's width is off the screen");
	} else {
		const int logo_top = V(THM_HOME_LOGO_Y) - V(THM_HOME_LOGO_H) / 2, logo_bottom = logo_top + V(THM_HOME_LOGO_H);
		const int clock_bottom = V(THM_HOME_CLOCK_Y) + 2 * V(THM_HOME_CLOCK_PAD_Y) + lh;
		const int info_top = V(THM_HOME_INFO_Y) - V(THM_HOME_INFO_PAD_Y);
		const int info_bottom = V(THM_HOME_INFO_Y) + LH(LR_INFO) + V(THM_HOME_INFO_PAD_Y);
		RULE((joined || clock_bottom <= logo_top) && status_bottom <= logo_top, "the clock or the status reaches the logo");
		RULE(logo_bottom <= info_top, "the logo reaches the name and count");
		RULE(info_bottom <= help_top, "the name and count reach the help");
		RULE(help_bottom <= h && logo_top >= 0, "off the screen");
	}
	/* Across: the clock and the widest status ("TEST  100%", the three icons: 52 px) apart, or in one bar. */
	const int status_w = LW(LR_STATUS, "TEST  100%") + V(THM_HOME_STATUS_GAP) + 52;
	int clock_w = 0;
	for (int i = 0; i < lg->nclocks; i++)
		if (LW(LR_STATUS, lg->clock[i]) > clock_w) clock_w = LW(LR_STATUS, lg->clock[i]);
	if (joined) {
		RULE(V(THM_HOME_STATUS_RIGHT) - 2 * V(THM_HOME_STATUS_PAD_X) - status_w - V(THM_HOME_STATUS_GAP) - clock_w >= 0,
		     "the clock and the status are off the screen");
	} else {
		int clock_right = V(THM_HOME_CLOCK_X) + 2 * V(THM_HOME_CLOCK_PAD_X) + clock_w;
		int status_left = V(THM_HOME_STATUS_RIGHT) - 2 * V(THM_HOME_STATUS_PAD_X) - status_w;
		RULE(clock_right + 8 <= status_left, "the clock and the status bars meet");
	}
	if (need_cover) { /* our build: every text of the view has its glyphs in the role's atlases */
		RULE(tc_font_covers(L.f[LR_INFO], lg->count), "the count has a character its atlas lacks");
		for (int i = 0; i < lg->nclocks; i++) RULE(tc_font_covers(L.f[LR_STATUS], lg->clock[i]), "the clock has a character its atlas lacks");
		for (int i = 0; i < lg->nosd; i++) RULE(tc_font_covers(L.f[LR_STATUS], lg->osd[i]), "the clock has a character its atlas lacks");
		for (int i = 0; i < lg->nhints; i++) RULE(tc_font_covers(L.f[LR_HELP], lg->hint[i]), "the help has a character its atlas lacks");
	}
	if (rowv) RULE(V(THM_HOME_COUNT_X) + LW(LR_INFO, lg->count) <= w, "the count does not fit the screen");
	for (int i = 0; i < lg->ntitles; i++) {
		if (rowv) {
			char up[200];
			const char *name = in_case(V(THM_FONT_CASE + TR_HOME_NAME) == THM_CASE_UPPER, lg->title[i], up, sizeof up);
			RULE(LW(LR_NAME, name) <= V(THM_HOME_NAME_W), "a name does not fit its width");
			if (need_cover) RULE(tc_font_covers(L.f[LR_NAME], name), "a name has a character its atlas lacks");
			continue;
		}
		char line[400];
		join2(lg->join, lg->title[i], lg->count, line, sizeof line);
		RULE(LW(LR_INFO, line) <= w - 2 * V(THM_HOME_INFO_PAD_X) - 2 * V(THM_HOME_INFO_MARGIN), "a name and count do not fit their line");
		RULE(LW(LR_NAME, lg->title[i]) <= V(THM_HOME_LOGO_W) || LW(LR_INFO, lg->title[i]) <= V(THM_HOME_LOGO_W),
		     "a name does not fit the logo box");
		if (need_cover)
			RULE(tc_font_covers(L.f[LR_NAME], lg->title[i]) && tc_font_covers(L.f[LR_INFO], lg->title[i]), "a name has a character its atlas lacks");
	}
	const int left = V(THM_HOME_HELP_ALIGN) == THM_ALIGN_LEFT;
	const int hmax = left ? w - V(THM_HOME_HELP_X) - V(THM_HOME_HELP_PAD_X) - V(THM_HOME_HELP_MARGIN)
	                      : w - 2 * V(THM_HOME_HELP_PAD_X) - 2 * V(THM_HOME_HELP_MARGIN);
	for (int i = 0; i < lg->nhints; i++) {
		char fitted[512];
		const struct tc_font *hf = font_for(&L, LR_HELP, lg->hint[i]);
		RULE(tc_font_width(hf, help_fit(hf, lg->hint[i], hmax, fitted, sizeof fitted)) <= hmax, "the help does not fit the screen");
	}
	(void)r;
	return 0;
#undef RULE
#undef V
}

/* ------------------------------------------------------------------------------------------- per size --- */

struct sized {
	int w, h;
	struct pp_thm t;
	struct item item[TP_MAX_ITEMS];
	int n;
	size_t decoded;
	int have_art;           /* the darkest and lightest artwork pixel over the background */
	uint32_t dark, light;
	struct shf_values shelf; /* view.games = shelf: the "shelf" item */
	char why[300]; /* refused: why */
};

static int add_item(struct sized *s, const char *name, uint8_t *b, size_t len, size_t decoded)
{
	for (int i = 0; i < s->n; i++)
		if (!strcmp(s->item[i].name, name)) {
			free(b);
			return 0;
		}
	if (!b || s->n == TP_MAX_ITEMS || strlen(name) >= TP_NAME) {
		free(b);
		return -1;
	}
	struct item *it = &s->item[s->n++];
	snprintf(it->name, sizeof it->name, "%s", name);
	it->b = b;
	it->len = len;
	it->decoded = decoded;
	s->decoded += decoded;
	return 0;
}

static int add_img(struct sized *s, const char *name, const struct tc_img *img)
{
	size_t len;
	uint8_t *b = tc_img_encode(img, &len);
	return add_item(s, name, b, len, (size_t)img->w * img->h * 4);
}

/* A picture scaled for its place: fitted inside mw x mh (fit), or covering w x h (cover: centre crop), its alpha times
 * amul/255. 0, or -1. */
static int place(const struct tc_img *src, int mw, int mh, int cover, int nearest, int amul, struct tc_img *out)
{
	int x = 0, y = 0, cw = src->w, ch = src->h, dw = mw, dh = mh;
	if (cover) tc_img_cover_rect(src->w, src->h, mw, mh, &x, &y, &cw, &ch);
	else tc_img_fit(src->w, src->h, mw, mh, &dw, &dh);
	if (tc_img_scale(src, x, y, cw, ch, dw, dh, nearest, out)) return -1;
	if (amul != 255) tc_img_amul(out, amul);
	return 0;
}

/* A full-screen background picture for w x h: a size section's used as it is when it is that size, else scaled to
 * cover the screen; made opaque over background and dimmed. */
static int screen_picture(struct run *r, struct sized *s, struct ent *e, const char *item, int *done)
{
	*done = 0;
	const struct tc_img *src = picture(r, e->val, e->line, e->key);
	if (!src) return 0;
	struct tc_img img;
	int exact = src->w == s->w && src->h == s->h;
	if (exact ? tc_img_copy(src, &img) : place(src, s->w, s->h, 1, r->bg_nearest, 255, &img)) return -1;
	tc_img_flatten(&img, r->roles.background, r->bg_dim);
	int rc = add_img(s, item, &img);
	tc_img_free(&img);
	*done = rc == 0;
	return rc;
}

static void font_name(char *out, size_t len, const char *face, int px) { snprintf(out, len, THM_ITEM_FONT, face, px); }

/* The atlas of a face at px into the pack (once), and kept in fonts[] for the layout check. */
struct fcache { char name[TP_NAME]; struct tc_font f; int ok; };

static struct tc_font *atlas(struct run *r, struct sized *s, struct fcache *fc, int *nfc, int maxfc, const struct face *f, int px)
{
	char name[TP_NAME];
	font_name(name, sizeof name, f ? f->name : THM_CJK_FACE, px);
	for (int i = 0; i < *nfc; i++)
		if (!strcmp(fc[i].name, name)) return fc[i].ok ? &fc[i].f : NULL;
	if (*nfc == maxfc) return NULL;
	struct fcache *c = &fc[(*nfc)++];
	memset(c, 0, sizeof *c);
	snprintf(c->name, sizeof c->name, "%s", name);
	char why[160];
	int missing = 0;
	if (f) c->ok = tc_font_make(f->data, f->len, px, f->gamma, f->grid_u, NULL, 0, &c->f, NULL, why, sizeof why) == 0;
	else c->ok = tc_font_make(r->cjk, r->cjk_len, px, 850000, 0, r->cps, r->ncps, &c->f, &missing, why, sizeof why) == 0;
	if (!c->ok) {
		warn(r, 0, "%s: %s", name, why);
		return NULL;
	}
	if (missing) warn(r, 0, "%s: %d of the listed characters are not in the font", name, missing);
	size_t len;
	uint8_t *b = tc_font_encode(&c->f, &len);
	if (add_item(s, name, b, len, 0)) c->ok = 0; /* fonts do not count against the pictures' limit */
	(void)s;
	return c->ok ? &c->f : NULL;
}

/* The darkest and the lightest pixel of a picture over the background colour, kept in s. */
static void extremes(struct sized *s, const struct tc_img *img, uint32_t bg)
{
	struct tc_img c;
	if (tc_img_copy(img, &c)) return;
	tc_img_flatten(&c, bg, 0);
	for (size_t i = 0; i < (size_t)c.w * c.h; i++) {
		uint32_t p = c.px[i] & 0xFFFFFFu;
		if (!s->have_art || lum(p) < lum(s->dark)) s->dark = p;
		if (!s->have_art || lum(p) > lum(s->light)) s->light = p;
		s->have_art = 1;
	}
	tc_img_free(&c);
}

/* Row: the home background under each text's box (the name, the count, the status bar, the help bar), after the bars
 * at their opacity, at most 2 % of the pixels under 4.5:1 (refused otherwise). L: the fonts at Normal text size. */
static void home_bg_reads(struct run *r, struct sized *s, struct ent *hb, const struct lfonts *Lp)
{
	const struct lfonts L = *Lp;
	const struct pp_thm *t = &s->t;
	const int w = s->w, h = s->h;
	const struct tc_img *src = picture(r, hb->val, hb->line, hb->key);
	struct tc_img img;
	if (!src || (src->w == w && src->h == h ? tc_img_copy(src, &img) : place(src, w, h, 1, r->bg_nearest, 255, &img))) return;
	tc_img_flatten(&img, r->roles.background, r->bg_dim);
	const struct lang *lg = &r->lang[0];
	static const int role_text[] = { PR_TEXT }, role_dim[] = { PR_TEXT_DIM }, role_help[] = { PR_TEXT_DIM, PR_HINT_KEY };
	char what[80];
	snprintf(what, sizeof what, "the home background at %dx%d", w, h);
	int name_w = 0;
	for (int i = 0; i < lg->ntitles; i++) {
		char up[200];
		int nw = LW(LR_NAME, in_case(t->v[THM_FONT_CASE + TR_HOME_NAME] == THM_CASE_UPPER, lg->title[i], up, sizeof up));
		if (nw > name_w) name_w = nw;
	}
	if (name_w > t->v[THM_HOME_NAME_W]) name_w = t->v[THM_HOME_NAME_W];
	const int sh = LH(LR_STATUS) > 14 ? LH(LR_STATUS) : 14;
	int clock_w = 0;
	for (int i = 0; i < lg->nclocks; i++)
		if (LW(LR_STATUS, lg->clock[i]) > clock_w) clock_w = LW(LR_STATUS, lg->clock[i]);
	int status_w = LW(LR_STATUS, "TEST  100%") + 52 + t->v[THM_HOME_STATUS_GAP];
	if (t->v[THM_HOME_STATUS_CLOCK] == THM_CLOCK_JOINED) status_w += clock_w + t->v[THM_HOME_STATUS_GAP];
	const int help_w = LW(LR_HELP, lg->hint[0]), help_h = LH(LR_HELP);
	const int help_x = t->v[THM_HOME_HELP_ALIGN] == THM_ALIGN_LEFT ? t->v[THM_HOME_HELP_X] + t->v[THM_HOME_HELP_PAD_X] : t->v[THM_HOME_HELP_X] - help_w / 2;
	const uint32_t bar = r->roles.panel;
	const int32_t op = r->bar_opacity;
	if (!picture_reads(r, &img, t->v[THM_HOME_NAME_X], t->v[THM_HOME_NAME_Y], name_w, LH(LR_NAME), bar, op, role_text, 1, what) &&
	    !picture_reads(r, &img, t->v[THM_HOME_COUNT_X], t->v[THM_HOME_COUNT_Y], LW(LR_INFO, lg->count), LH(LR_INFO), bar, op, role_dim, 1, what) &&
	    !picture_reads(r, &img, t->v[THM_HOME_STATUS_RIGHT] - t->v[THM_HOME_STATUS_PAD_X] - status_w, t->v[THM_HOME_STATUS_Y] - sh / 2, status_w, sh,
	                   bar, op, role_text, 1, what))
		picture_reads(r, &img, help_x, t->v[THM_HOME_HELP_BOTTOM] - t->v[THM_HOME_HELP_PAD_Y] - help_h, help_w, help_h, bar, op, role_help, 2, what);
	tc_img_free(&img);
}

/* ------------------------------------------------------------------------------------------- the Shelf --- */

/* a * num / den rounded half up (num, den > 0, a >= 0). */
static int64_t sc(int64_t a, int64_t num, int64_t den) { return (2 * a * num + den) / (2 * den); }

static const char *shelf_key_name(const struct run *r, int k)
{
	return k < r->nsys ? r->sys[k] : k == r->nsys ? SHF_DEFAULT_KEY : SHF_FOLDER_KEY;
}

/* The picture a per-theme key names, or NULL (missing or unreadable: a warning). */
static const struct tc_img *key_picture(struct run *r, const char *key)
{
	struct ent *e = theme_key(r, key);
	return e && !e->warned ? picture(r, e->val, e->line, e->key) : NULL;
}

/* A decimal key in millionths within lo..hi, else def (a warning when given). */
static int32_t decimal_of(struct run *r, const char *key, int32_t lo, int32_t hi, int32_t def, const char *what)
{
	struct ent *e = theme_key(r, key);
	int64_t v;
	if (!e || e->warned) return def;
	if (dec(e->val, hi, &v) || v < lo) {
		bad_value(r, e, what);
		return def;
	}
	return (int32_t)v;
}

/* A length of milliseconds kept within lo..hi: outside them the nearest end, with a warning. */
static int ms_within(struct run *r, const char *key, int lo, int hi, int def)
{
	struct ent *e = theme_key(r, key);
	int v;
	if (!e || e->warned) return def;
	if (whole_number(e->val, 0, 100000, &v)) {
		bad_value(r, e, "a whole number of milliseconds");
		return def;
	}
	if (v >= lo && v <= hi) return v;
	const int c = v < lo ? lo : hi;
	warn(r, e->line, "%s = %s: kept within %d..%d ms (%d is used)", e->key, e->val, lo, hi, c);
	e->warned = 1;
	return c;
}

/* A frame picture tinted with the "overlay" blend of tint over each pixel's colour (unpremultiplied): a channel c
 * under 128 becomes 2 c t / 255, else 255 - 2 (255 - c)(255 - t) / 255, so mid grey takes the tint and highlights
 * and shadows stay; alpha kept. Integer maths: the same bytes everywhere. */
static void tint_overlay(struct tc_img *img, uint32_t tint)
{
	const int t[3] = { (int)(tint >> 16) & 255, (int)(tint >> 8) & 255, (int)tint & 255 };
	for (size_t i = 0; i < (size_t)img->w * img->h; i++) {
		const uint32_t p = img->px[i];
		const int a = (int)(p >> 24);
		if (!a) continue;
		uint32_t out = (uint32_t)a << 24;
		for (int k = 0; k < 3; k++) {
			const int sh = 16 - 8 * k;
			int c = ((int)(p >> sh & 255) * 255 + a / 2) / a;
			if (c > 255) c = 255;
			c = c < 128 ? 2 * c * t[k] / 255 : 255 - 2 * (255 - c) * (255 - t[k]) / 255;
			out |= (uint32_t)((c * a + 127) / 255) << sh;
		}
		img->px[i] = out;
	}
}

/* "x y w h": four whole numbers. 0, or -1. */
static int parse_rect(const char *s, int out[4])
{
	const char *p = s;
	for (int i = 0; i < 4; i++) {
		char *end;
		while (*p == ' ') p++;
		if (!(*p >= '0' && *p <= '9')) return -1;
		long v = strtol(p, &end, 10);
		if (v > TC_IMG_MAX_SIDE || (i < 3 && *end != ' ')) return -1;
		out[i] = (int)v;
		p = end;
	}
	return *p ? -1 : 0;
}

/* The Shelf's per-theme values and every key's frame, label, shape, fit and slot, resolved once (warnings once);
 * then which systems fall back to _default's frame or to bare covers (refused with --strict). */
static void shelf_theme(struct run *r)
{
	struct shelf *sh = &r->shelf;
	static const char *const scale_words[] = { "area", "nearest" };
	sh->fit = word_of(r, "shelf.cover.fit", shf_words_fit, SHF_FIT_COUNT, SHF_FIT_FILL);
	sh->anchor = word_of(r, "shelf.cover.anchor", shf_words_anchor, SHF_ANCHOR_COUNT, SHF_ANCHOR_CENTRE);
	sh->max_aspect = decimal_of(r, "shelf.cover.max_aspect", THM_MILLION / 4, 8 * THM_MILLION, 1800000, "a width / height 0.25..8");
	sh->border = number_of(r, "shelf.cover.border", 0, 4, 0);
	sh->side_scale = decimal_of(r, "shelf.side.scale", THM_MILLION / 10, THM_MILLION, 700000, "a scale 0.1..1");
	sh->side_opacity = opacity_of(r, "shelf.side.opacity", 600000);
	sh->ledge = word_of(r, "shelf.ledge", shf_words_ledge, SHF_LEDGE_COUNT, SHF_LEDGE_LINE);
	sh->marker = word_of(r, "shelf.marker", shf_words_marker, SHF_MARKER_COUNT, SHF_MARKER_BAR);
	sh->name = on_off(r, "shelf.name", 1);
	sh->position = on_off(r, "shelf.position", 1);
	sh->label_name = on_off(r, "shelf.label.name", 1);
	sh->nearest = word_of(r, "frame.scale", scale_words, 2, 0);
	sh->launch = word_of(r, "shelf.launch", shf_words_launch, SHF_LAUNCH_COUNT, SHF_LAUNCH_FADE);
	sh->dir = word_of(r, "shelf.launch.dir", shf_words_dir, SHF_DIR_COUNT, SHF_DIR_DOWN);
	sh->launch_ms = ms_within(r, "shelf.launch.ms", SHF_LAUNCH_MS_MIN, SHF_LAUNCH_MS_MAX, 200);
	sh->ease = word_of(r, "shelf.launch.ease", shf_words_ease, SHF_EASE_COUNT, SHF_EASE_IN);
	sh->ret = word_of(r, "shelf.return", shf_words_return, SHF_RETURN_COUNT, SHF_RETURN_NONE);
	sh->return_ms = ms_within(r, "shelf.return.ms", SHF_RETURN_MS_MIN, SHF_RETURN_MS_MAX, 220);
	sh->source = source_of(r, "shelf.cover.source", SHF_SOURCE_BOXART);
	sh->open = word_of(r, "shelf.open", shf_words_open, SHF_OPEN_COUNT, SHF_OPEN_NONE);
	sh->open_ms = ms_within(r, "shelf.open.ms", SHF_OPEN_MS_MIN, SHF_OPEN_MS_MAX, 250);
	sh->flip = on_off(r, "shelf.flip", 0);

	/* What each key gives. */
	sh->nkeys = r->nsys + 2;
	const int kdef = r->nsys;
	for (int k = 0; k < sh->nkeys; k++) {
		struct shelf_key *q = &sh->key[k];
		const char *name = shelf_key_name(r, k);
		char key[64];
		memset(q, 0, sizeof *q);
		snprintf(key, sizeof key, "frame.%s.picture", name);
		struct ent *pe = theme_key(r, key);
		const struct tc_img *pic = key_picture(r, key);
		snprintf(key, sizeof key, "frame.%s.cover", name);
		struct ent *ce = theme_key(r, key);
		int rc[4];
		if (ce && !ce->warned && parse_rect(ce->val, rc)) {
			bad_value(r, ce, "x y w h, whole numbers");
			ce = NULL;
		}
		if (pic && (!ce || ce->warned)) {
			warn(r, pe->line, "frame.%s.picture without a usable frame.%s.cover (the frame is not used)", name, name);
		} else if (pic) {
			if (rc[2] < 16 || rc[3] < 16 || rc[0] + rc[2] > pic->w || rc[1] + rc[3] > pic->h)
				warn(r, ce->line, "frame.%s.cover = %s: not a rectangle of at least 16 x 16 inside the %dx%d picture (the frame is not used)",
				     name, ce->val, pic->w, pic->h);
			else
				q->frame = pic, q->cx = rc[0], q->cy = rc[1], q->cw = rc[2], q->ch = rc[3];
		} else if (ce && !ce->warned && !pe) {
			warn(r, ce->line, "frame.%s.cover without frame.%s.picture (ignored)", name, name);
		}
		snprintf(key, sizeof key, "frame.%s.tint", name);
		struct ent *te = theme_key(r, key);
		uint32_t tint;
		if (te && !te->warned && colour(te->val, &tint)) {
			bad_value(r, te, "a colour rrggbb (the frame is not tinted)");
		} else if (te && !te->warned && !q->frame) {
			warn(r, te->line, "frame.%s.tint without a usable frame.%s.picture (ignored)", name, name);
		} else if (te && !te->warned) {
			if (tc_img_copy(q->frame, &q->tinted)) q->frame = NULL; /* no memory: no frame */
			else {
				tint_overlay(&q->tinted, tint);
				q->frame = &q->tinted;
			}
		}
		static const char *const over_parts[2] = { "overlay", "mask" };
		for (int o = 0; o < 2; o++) { /* the frame's overlay and mask: with its own frame, exactly the picture's size */
			const struct tc_img **op = o ? &q->mask : &q->overlay;
			snprintf(key, sizeof key, "frame.%s.%s", name, over_parts[o]);
			*op = key_picture(r, key);
			if (*op && !q->frame) {
				warn(r, theme_key(r, key)->line, "frame.%s.%s without a usable frame.%s.picture (ignored)", name, over_parts[o], name);
				*op = NULL;
			} else if (*op && ((*op)->w != q->frame->w || (*op)->h != q->frame->h)) {
				warn(r, theme_key(r, key)->line, "frame.%s.%s: %dx%d, not the frame picture's %dx%d (ignored)", name, over_parts[o],
				     (*op)->w, (*op)->h, q->frame->w, q->frame->h);
				*op = NULL;
			}
		}
		snprintf(key, sizeof key, "frame.%s.label", name);
		q->label = key_picture(r, key);
		snprintf(key, sizeof key, "frame.%s.slot.back", name);
		q->slot[0] = key_picture(r, key);
		snprintf(key, sizeof key, "frame.%s.slot.front", name);
		q->slot[1] = key_picture(r, key);
		snprintf(key, sizeof key, "frame.%s.shape", name);
		struct ent *se = theme_key(r, key);
		if (se && !se->warned && parse_wxh(se->val, ':', &q->shape_w, &q->shape_h, 64)) {
			bad_value(r, se, "w:h, whole numbers 1..64");
			q->shape_w = q->shape_h = 0;
		}
		/* The label window's corners and the default label's text. */
		snprintf(key, sizeof key, "frame.%s.label.radius", name);
		q->radius = number_of(r, key, 0, SHF_RADIUS_MAX, -1);
		snprintf(key, sizeof key, "frame.%s.label.text", name);
		struct ent *xe = theme_key(r, key);
		if (xe && !xe->warned) {
			uint32_t rgb;
			const int role = thm_word(shf_words_text_role, SHF_ROLE_COUNT, xe->val);
			if (role >= 0) q->text = SHF_TEXT_ROLE | role;
			else if (!colour(xe->val, &rgb)) q->text = SHF_TEXT_RGB | (int32_t)rgb;
			else if (strcmp(xe->val, "auto")) bad_value(r, xe, "auto, a colour rrggbb or a colour role (text, text_dim, background, panel, accent, selected_text)");
		}
		snprintf(key, sizeof key, "frame.%s.label.align", name);
		q->align = word_of(r, key, shf_words_align, SHF_ALIGN_COUNT, -1);
		snprintf(key, sizeof key, "frame.%s.label.area", name);
		struct ent *ae = theme_key(r, key);
		if (ae && !ae->warned) {
			if (parse_rect(ae->val, q->area) || q->area[2] < 1 || q->area[3] < 1) {
				bad_value(r, ae, "x y w h in the label picture's pixels");
				memset(q->area, 0, sizeof q->area);
			} else if (!q->label) {
				warn(r, ae->line, "frame.%s.label.area without a usable frame.%s.label (ignored)", name, name);
				memset(q->area, 0, sizeof q->area);
			} else if (q->area[0] + q->area[2] > q->label->w || q->area[1] + q->area[3] > q->label->h) {
				warn(r, ae->line, "frame.%s.label.area = %s: not inside the %dx%d label picture (ignored)", name, ae->val, q->label->w,
				     q->label->h);
				memset(q->area, 0, sizeof q->area);
			}
		}
	}
	/* Flip's keys as given. */
	for (int k = 0; k < sh->nkeys; k++) {
		struct shelf_key *q = &sh->key[k];
		const char *name = shelf_key_name(r, k);
		char key[64];
		snprintf(key, sizeof key, "frame.%s.flip.depth", name);
		q->flip_depth = decimal_of(r, key, 0, THM_MILLION, -1, "a share of the cart's width 0..1");
		snprintf(key, sizeof key, "frame.%s.flip.edge", name);
		q->flip_edge = word_of(r, key, shf_words_edge, SHF_EDGE_COUNT, -1);
		snprintf(key, sizeof key, "frame.%s.flip.colour", name);
		q->flip_colour = word_of(r, key, shf_words_sides, SHF_SIDES_COUNT, -1);
		snprintf(key, sizeof key, "frame.%s.flip.mirror", name);
		q->flip_mirror = decimal_of(r, key, 0, THM_MILLION / 2, -1, "a share of the cart's width 0..0.5");
		snprintf(key, sizeof key, "frame.%s.flip.shown", name);
		q->flip_shown = decimal_of(r, key, 0, THM_MILLION, -1, "a share of the face 0..1");
		snprintf(key, sizeof key, "frame.%s.flip.recess", name);
		q->recess[0] = -1;
		struct ent *re = theme_key(r, key);
		if (re && !re->warned) {
			/* "y0 x1 y1 depth": three whole numbers in the frame picture's pixels, then a share of the thickness */
			int y0, x1, y1, n = 0;
			char depth[32] = "";
			int64_t d;
			if (sscanf(re->val, "%d %d %d %31s%n", &y0, &x1, &y1, depth, &n) != 4 || re->val[n] || dec(depth, THM_MILLION, &d) ||
			    !q->frame || y0 < 0 || y1 < 0 || x1 < 1 || y0 >= q->frame->h || y1 >= q->frame->h || 2 * x1 > q->frame->w)
				bad_value(r, re, "y0 x1 y1 inside the frame picture, then a share of the thickness 0..1");
			else {
				q->recess[0] = y0;
				q->recess[1] = x1;
				q->recess[2] = y1;
				q->recess[3] = (int32_t)d;
			}
		}
	}
	/* Each entry resolved: its frame (its own, else _default's unless it has a shape of its own; _folder only its own),
	 * its label (its own, else _default's with _default's frame), fit, anchor, launch and return motions (its own, else
	 * _default's with _default's frame, else the theme's; never natural with a frame or a shape). _default first: the
	 * systems take its values. */
	for (int i = 0; i < sh->nkeys; i++) {
		const int k = i == 0 ? kdef : i <= kdef ? i - 1 : i;
		struct shelf_key *q = &sh->key[k];
		const char *name = shelf_key_name(r, k);
		const int folder = k == kdef + 1;
		/* A system of its own natural fit without a frame of its own draws bare covers, not _default's frame. */
		char fkey[64];
		snprintf(fkey, sizeof fkey, "frame.%s.fit", name);
		q->bare_natural = !q->frame && k != kdef && word_of(r, fkey, shf_words_fit, SHF_FIT_COUNT, -1) == SHF_FIT_NATURAL;
		q->frame_k = q->frame ? k : !folder && k != kdef && !q->shape_w && !q->bare_natural && sh->key[kdef].frame ? kdef : -1;
		if (q->frame && q->shape_w) {
			char key[64];
			snprintf(key, sizeof key, "frame.%s.shape", name);
			warn(r, theme_key(r, key)->line, "frame.%s.shape: the frame's cover rectangle is the shape (ignored)", name);
		}
		if (q->frame_k >= 0) q->shape_w = q->shape_h = 0;
		q->label_k = q->label ? k : q->frame_k == kdef && sh->key[kdef].label ? kdef : -1;
		const int via_default = q->frame_k == kdef && k != kdef;
		char key[64];
		snprintf(key, sizeof key, "frame.%s.fit", name);
		struct ent *fe = theme_key(r, key);
		int own_fit = fe && !fe->warned;
		q->fit = word_of(r, key, shf_words_fit, SHF_FIT_COUNT, -1);
		own_fit = own_fit && q->fit >= 0;
		if (q->fit < 0) q->fit = via_default ? sh->key[kdef].fit : sh->fit;
		if (q->fit == SHF_FIT_NATURAL && (q->frame_k >= 0 || q->shape_w)) {
			if (own_fit) warn(r, fe->line, "frame.%s.fit = natural: only bare covers keep their own shape (fill is used)", name);
			q->fit = SHF_FIT_FILL;
		}
		snprintf(key, sizeof key, "frame.%s.anchor", name);
		q->anchor = word_of(r, key, shf_words_anchor, SHF_ANCHOR_COUNT, -1);
		if (q->anchor < 0) q->anchor = via_default ? sh->key[kdef].anchor : sh->anchor;
		snprintf(key, sizeof key, "frame.%s.launch", name);
		q->launch = word_of(r, key, shf_words_launch, SHF_LAUNCH_COUNT, -1);
		if (q->launch < 0) q->launch = via_default ? sh->key[kdef].launch : sh->launch;
		snprintf(key, sizeof key, "frame.%s.return", name);
		q->ret = word_of(r, key, shf_words_return, SHF_RETURN_COUNT, -1);
		if (q->ret < 0) q->ret = via_default ? sh->key[kdef].ret : sh->ret;
		snprintf(key, sizeof key, "frame.%s.source", name);
		q->source = source_of(r, key, -1);
		if (q->source < 0) q->source = via_default ? sh->key[kdef].source : sh->source;
		/* Flip's: its own, else _default's with _default's frame, else the defaults (no thickness, a flat edge in the
		 * edge's colour, no mirror, a tenth of the face shown, no recess). */
		const struct shelf_key *dk = via_default ? &sh->key[kdef] : NULL;
		if (q->flip_depth < 0) q->flip_depth = dk && dk->flip_depth >= 0 ? dk->flip_depth : 0;
		if (q->flip_edge < 0) q->flip_edge = dk && dk->flip_edge >= 0 ? dk->flip_edge : SHF_EDGE_FLAT;
		if (q->flip_colour < 0) q->flip_colour = dk && dk->flip_colour >= 0 ? dk->flip_colour : SHF_SIDES_EDGE;
		if (q->flip_mirror < 0) q->flip_mirror = dk && dk->flip_mirror >= 0 ? dk->flip_mirror : 0;
		if (q->flip_shown < 0) q->flip_shown = dk && dk->flip_shown >= 0 ? dk->flip_shown : SHF_FLIP_SHOWN_DEFAULT;
		if (q->recess[0] < 0 && dk && dk->recess[0] >= 0) memcpy(q->recess, dk->recess, sizeof q->recess);
		if (q->radius < 0 && via_default) q->radius = sh->key[kdef].radius;
		if (q->radius >= 0 && q->frame_k >= 0) { /* in the frame picture's pixels: at most half the cover rectangle */
			const struct shelf_key *f = &sh->key[q->frame_k];
			const int lim = (f->cw < f->ch ? f->cw : f->ch) / 2;
			if (q->radius > lim) {
				snprintf(key, sizeof key, "frame.%s.label.radius", name);
				struct ent *re = theme_key(r, key);
				if (re) warn(r, re->line, "frame.%s.label.radius = %s: more than half the cover rectangle (%d is used)", name, re->val, lim);
				q->radius = lim;
			}
		}
		/* The default label's text: the label's key (its own, or _default's), else its own; _default's alignment and
		 * colour when it has none. */
		q->text_k = q->label_k >= 0 ? q->label_k : k;
		if (q->align < 0) q->align = via_default && sh->key[kdef].align >= 0 ? sh->key[kdef].align : SHF_ALIGN_CENTRE;
		if (!q->text && via_default) q->text = sh->key[kdef].text;
	}
	/* Systems without a frame of their own. */
	char via[600] = "", bare[600] = "";
	int nvia = 0, nbare = 0;
	for (int k = 0; k < r->nsys; k++) {
		const struct shelf_key *q = &sh->key[k];
		char *list = q->frame_k == kdef ? via : !q->frame && !q->shape_w && !q->bare_natural ? bare : NULL;
		if (!list) continue;
		int *n = list == via ? &nvia : &nbare;
		size_t at = strlen(list);
		snprintf(list + at, sizeof via - at, "%s%s", (*n)++ ? " " : "", r->sys[k]);
	}
	if (nvia) {
		if (r->o->strict) refuse(r, "Shelf: no frame for: %s", via);
		else warn(r, 0, "Shelf: no frame for: %s (_default's frame is drawn)", via);
	}
	if (nbare) {
		if (r->o->strict) refuse(r, "Shelf: no frame or shape for: %s", bare);
		else warn(r, 0, "Shelf: no frame or shape for: %s (bare covers)", bare);
	}
}

/* A Shelf length at w x h within lo..8192 px, else def (a warning when given out of range). */
static int32_t shelf_len(struct run *r, int w, int h, const char *key, int axis, int32_t def, int lo)
{
	int32_t v = length_at(r, w, h, key, axis);
	if (v == NO_VALUE) return def;
	if (v < lo || v > 8192) {
		char what[64];
		snprintf(what, sizeof what, "a length of %d..8192 px", lo);
		bad_value(r, size_key(r, w, h, key), what);
		return def;
	}
	return v;
}

/* The default label picture's size in a window ww x wh: the window (stretched to it, as drawn in a frame's or a
 * shape's window), or for natural covers the picture's own shape at the window's height (at most the widest window). */
static void label_size(const struct tc_img *lab, int fit, int ww, int wh, int *lw, int *lh)
{
	*lw = ww;
	*lh = wh;
	if (fit != SHF_FIT_NATURAL) return;
	int64_t nw = sc(lab->w, wh, lab->h);
	if (nw > ww) {
		*lh = (int)sc(lab->h, ww, lab->w);
		if (*lh < 1) *lh = 1;
	} else {
		*lw = nw < 1 ? 1 : (int)nw;
	}
}

/* Scaled to dw x dh into the pack as name (area average down, bilinear up, or nearest). 0, or -1 (no memory). */
static int shelf_img(struct sized *s, const char *name, const struct tc_img *src, int dw, int dh, int nearest)
{
	struct tc_img img;
	if (tc_img_scale(src, 0, 0, src->w, src->h, dw, dh, nearest, &img)) return -1;
	int rc = add_img(s, name, &img);
	tc_img_free(&img);
	return rc;
}

/* The Shelf at one size: its values and entries into sv, the layout check at both text sizes, then its pictures into
 * the pack. 0; 1 refused (s->why); -1 no memory. */
static int shelf_size(struct run *r, struct sized *s, struct shf_values *sv)
{
	const struct shelf *sh = &r->shelf;
	const int w = s->w, h = s->h;
	int32_t *v = sv->v;
	memset(sv, 0, sizeof *sv);
	v[SHF_FRAME_W] = shelf_len(r, w, h, "shelf.frame.w", 0, of(500000, w), 16);
	v[SHF_COVER_W] = shelf_len(r, w, h, "shelf.cover.w", 0, of(400000, w), 1);
	v[SHF_COVER_H] = shelf_len(r, w, h, "shelf.cover.h", 1, of(420000, h), 1);
	v[SHF_GAP] = shelf_len(r, w, h, "shelf.gap", 0, of(25000, w), 0);
	v[SHF_Y] = shelf_len(r, w, h, "shelf.y", 1, SHF_AUTO, 0);
	v[SHF_LAUNCH_DISTANCE] = shelf_len(r, w, h, "shelf.launch.distance", 1, SHF_AUTO, 0);
	{ /* shelf.slot.y: a length, or "bottom" (on the footer at each text size) */
		struct ent *se = size_key(r, w, h, "shelf.slot.y");
		v[SHF_SLOT_Y] = se && !se->warned && !strcmp(se->val, "bottom") ? SHF_SLOT_BOTTOM : shelf_len(r, w, h, "shelf.slot.y", 1, SHF_AUTO, 0);
	}
	/* shelf.frame.h: with it, each frame fits the box frame.w x frame.h (its shape kept); else frame.w wide. */
	const int32_t box_h = shelf_len(r, w, h, "shelf.frame.h", 1, 0, 16);
	/* shelf.cover.radius: px at the selected size, for every entry without frame.<SYS>.label.radius. */
	const int32_t cover_radius = shelf_len(r, w, h, "shelf.cover.radius", 0, 0, 0);
	v[SHF_FIT] = sh->fit;
	v[SHF_ANCHOR] = sh->anchor;
	v[SHF_MAX_ASPECT] = sh->max_aspect;
	v[SHF_BORDER] = sh->border;
	v[SHF_SIDE_SCALE] = sh->side_scale;
	v[SHF_SIDE_OPACITY] = sh->side_opacity;
	v[SHF_LEDGE] = sh->ledge;
	v[SHF_MARKER] = sh->marker;
	v[SHF_NAME] = sh->name;
	v[SHF_POSITION] = sh->position;
	v[SHF_LABEL_NAME] = sh->label_name;
	v[SHF_LAUNCH] = sh->launch;
	v[SHF_LAUNCH_DIR] = sh->dir;
	v[SHF_LAUNCH_MS] = sh->launch_ms;
	v[SHF_LAUNCH_EASE] = sh->ease;
	v[SHF_RETURN] = sh->ret;
	v[SHF_RETURN_MS] = sh->return_ms;
	v[SHF_SOURCE] = sh->source;
	v[SHF_NEAREST] = sh->nearest;
	v[SHF_OPEN] = sh->open;
	v[SHF_OPEN_MS] = sh->open_ms;
	v[SHF_FLIP] = sh->flip;
	/* The slot strips (the size section's, else the theme's): the screen's width, their shape kept. */
	static const char *const slot_keys[3] = { "shelf.slot.back", "shelf.slot.front", "shelf.slot.plugged" };
	const struct tc_img *slot[3] = { NULL, NULL, NULL };
	int slot_h[3] = { 0, 0, 0 };
	for (int i = 0; i < 3; i++) {
		struct ent *se = size_key(r, w, h, slot_keys[i]);
		slot[i] = se && !se->warned ? picture(r, se->val, se->line, se->key) : NULL;
		if (!slot[i]) continue;
		slot_h[i] = (int)sc(slot[i]->h, w, slot[i]->w);
		if (slot_h[i] < 1) slot_h[i] = 1;
		v[SHF_SLOT] |= 1 << i;
		if (slot_h[i] > v[SHF_SLOT_H]) v[SHF_SLOT_H] = slot_h[i];
	}
	for (int k = 0; k < sh->nkeys; k++) /* the systems' own strips count for the strip's height too */
		for (int i = 0; i < 2; i++)
			if (sh->key[k].slot[i]) {
				const int kh = (int)sc(sh->key[k].slot[i]->h, w, sh->key[k].slot[i]->w);
				if (kh > v[SHF_SLOT_H]) v[SHF_SLOT_H] = kh;
			}
	/* The entries: [0] the selected size, [1] the side size. Sizes are kept below 1 << 20 here; the layout check
	 * refuses anything larger than the screen before a picture is made. */
	const int64_t cap = 1 << 20;
#define CAP(x) ((int32_t)((x) < 1 ? 1 : (x) > cap ? cap : (x)))
	int tall = 0;
	const char *why = NULL, *wide = NULL;
	for (int k = 0; k < sh->nkeys; k++) {
		const struct shelf_key *q = &sh->key[k];
		struct shf_entry *e = &sv->ent[sv->n++];
		int32_t *x = e->e;
		snprintf(e->key, SHF_KEY, "%s", shelf_key_name(r, k));
		if (q->frame_k >= 0) snprintf(e->frame_key, SHF_KEY, "%s", shelf_key_name(r, q->frame_k));
		if (q->label_k >= 0) snprintf(e->label_key, SHF_KEY, "%s", shelf_key_name(r, q->label_k));
		if (q->slot[0] || q->slot[1]) {
			memcpy(e->slot_key, e->key, SHF_KEY);
			x[SHF_E_FLAGS] = (q->slot[0] ? SHF_SLOT_BACK : 0) | (q->slot[1] ? SHF_SLOT_FRONT : 0);
		}
		if (q->frame_k >= 0 && sh->key[q->frame_k].overlay) x[SHF_E_FLAGS] |= SHF_OVERLAY;
		if (q->frame_k >= 0 && sh->key[q->frame_k].mask) x[SHF_E_FLAGS] |= SHF_MASK;
		x[SHF_E_FIT] = q->fit;
		x[SHF_E_ANCHOR] = q->anchor;
		x[SHF_E_SHAPE_W] = q->shape_w;
		x[SHF_E_SHAPE_H] = q->shape_h;
		x[SHF_E_LAUNCH] = q->launch;
		x[SHF_E_RETURN] = q->ret;
		x[SHF_E_SOURCE] = q->source;
		x[SHF_E_FLIP_DEPTH] = q->flip_depth;
		x[SHF_E_FLIP_EDGE] = q->flip_edge;
		x[SHF_E_FLIP_COLOUR] = q->flip_colour;
		x[SHF_E_FLIP_MIRROR] = q->flip_mirror;
		x[SHF_E_FLIP_SHOWN] = q->flip_shown;
		if (q->frame_k >= 0) {
			/* The frame at frame.w, or within the box frame.w x frame.h (the side: that width x side.scale), its
			 * height from its shape; the cover rectangle scaled with it, its edges rounded so that neighbouring parts
			 * meet. In the box the width is rounded down, so the height never passes frame.h. */
			const struct shelf_key *f = &sh->key[q->frame_k];
			const int pw = f->frame->w, ph = f->frame->h;
			int64_t sel_fw = v[SHF_FRAME_W];
			if (box_h && sc(ph, sel_fw, pw) > box_h) sel_fw = (int64_t)pw * box_h / ph;
			if (sel_fw < 16) sel_fw = 16;
			for (int z = 0; z < 2; z++) {
				const int64_t fw = z ? CAP(of(sh->side_scale, (int)sel_fw)) : sel_fw;
				const int32_t fh = CAP(sc(ph, fw, pw));
				int64_t cx = sc(f->cx, fw, pw), cy = sc(f->cy, fw, pw);
				int64_t cw = sc(f->cx + f->cw, fw, pw) - cx, ch = sc(f->cy + f->ch, fw, pw) - cy;
				if (cw < 1) cw = 1, cx = cx + 1 > fw ? fw - 1 : cx;
				if (ch < 1) ch = 1, cy = cy + 1 > fh ? fh - 1 : cy;
				x[SHF_E_FRAME_W + z] = (int32_t)fw;
				x[SHF_E_FRAME_H + z] = fh;
				x[SHF_E_COVER_X + z] = (int32_t)cx;
				x[SHF_E_COVER_Y + z] = (int32_t)cy;
				x[SHF_E_WIN_W + z] = CAP(cw);
				x[SHF_E_WIN_H + z] = CAP(ch);
			}
			if (q->recess[0] >= 0 && q->recess[3] > 0) { /* the recess scaled with the selected frame */
				const int64_t fw = x[SHF_E_FRAME_W], fh = x[SHF_E_FRAME_H];
				int64_t y0 = sc(q->recess[0], fw, pw), x1 = sc(q->recess[1], fw, pw), y1 = sc(q->recess[2], fw, pw);
				if (x1 < 1) x1 = 1;
				if (2 * x1 > fw) x1 = fw / 2;
				x[SHF_E_FLIP_RECESS_Y0] = (int32_t)(y0 >= fh ? fh - 1 : y0);
				x[SHF_E_FLIP_RECESS_X1] = (int32_t)x1;
				x[SHF_E_FLIP_RECESS_Y1] = (int32_t)(y1 >= fh ? fh - 1 : y1);
				x[SHF_E_FLIP_RECESS_DEPTH] = q->recess[3];
			}
		} else {
			int64_t ww = v[SHF_COVER_W], wh = v[SHF_COVER_H];
			if (q->shape_w) ww = sc(wh, q->shape_w, q->shape_h);
			else if (q->fit == SHF_FIT_NATURAL) ww = of(sh->max_aspect, (int)wh);
			x[SHF_E_WIN_W] = CAP(ww);
			x[SHF_E_WIN_H] = CAP(wh);
			x[SHF_E_WIN_W + 1] = CAP(of(sh->side_scale, x[SHF_E_WIN_W]));
			x[SHF_E_WIN_H + 1] = CAP(of(sh->side_scale, x[SHF_E_WIN_H]));
		}
		/* The corners: a frame's radius scaled with its frame, a bare one's at the selected size, the side's at the side
		 * scale; at most half the window's shorter side. */
		for (int z = 0; z < 2; z++) {
			int64_t rr = cover_radius;
			if (q->radius >= 0 && q->frame_k >= 0) rr = sc(q->radius, x[SHF_E_FRAME_W + z], sh->key[q->frame_k].frame->w);
			else if (q->radius >= 0) rr = q->radius;
			if (z && !(q->radius >= 0 && q->frame_k >= 0)) rr = of(sh->side_scale, (int)rr);
			const int32_t half = (x[SHF_E_WIN_W + z] < x[SHF_E_WIN_H + z] ? x[SHF_E_WIN_W + z] : x[SHF_E_WIN_H + z]) / 2;
			x[SHF_E_RADIUS + z] = (int32_t)(rr > half ? half : rr > SHF_RADIUS_MAX ? SHF_RADIUS_MAX : rr);
		}
		{ /* the default label's text: its key's colour, alignment and area (scaled as its label picture is) */
			const struct shelf_key *t = &sh->key[q->text_k];
			x[SHF_E_LABEL_TEXT] = q->text ? q->text : t->text;
			x[SHF_E_LABEL_ALIGN] = q->align;
			for (int z = 0; z < 2 && t->label && t->area[2]; z++) {
				int lw, lh, cx, cy, cw, ch;
				label_size(t->label, q->fit, x[SHF_E_WIN_W + z], x[SHF_E_WIN_H + z], &lw, &lh);
				tc_img_cover_rect(t->label->w, t->label->h, lw, lh, &cx, &cy, &cw, &ch); /* the part of it place() keeps */
				int64_t x0 = t->area[0] - cx, y0 = t->area[1] - cy, x1 = x0 + t->area[2], y1 = y0 + t->area[3];
				x0 = x0 < 0 ? 0 : x0 > cw ? cw : x0, x1 = x1 < 0 ? 0 : x1 > cw ? cw : x1;
				y0 = y0 < 0 ? 0 : y0 > ch ? ch : y0, y1 = y1 < 0 ? 0 : y1 > ch ? ch : y1;
				int64_t ax = sc(x0, lw, cw), ay = sc(y0, lh, ch), aw = sc(x1, lw, cw) - ax, ah = sc(y1, lh, ch) - ay;
				if (aw < 1 || ah < 1) continue;
				x[SHF_E_LABEL_AREA_X + z] = (int32_t)ax;
				x[SHF_E_LABEL_AREA_Y + z] = (int32_t)ay;
				x[SHF_E_LABEL_AREA_W + z] = (int32_t)aw;
				x[SHF_E_LABEL_AREA_H + z] = (int32_t)ah;
			}
		}
		const int64_t sel_w = q->frame_k >= 0 ? x[SHF_E_FRAME_W] : x[SHF_E_WIN_W] + 2 * sh->border;
		const int64_t sel_h = q->frame_k >= 0 ? x[SHF_E_FRAME_H] : x[SHF_E_WIN_H] + 2 * sh->border;
		if (sel_h > tall) tall = (int)sel_h;
		if (!wide && sel_w + 2 * v[SHF_GAP] >= w) wide = e->key;
	}
#undef CAP
	/* The layout check: a side cart at least partly on the screen beside the widest selected cart; the carts, the
	 * ledge, the two lines and the slot strip between the bars, at both text sizes, the strip clear of the lines. */
	if (wide) {
		snprintf(s->why, sizeof s->why, "Shelf: the selected cart of %s leaves no room for a side cart", wide);
		return 1;
	}
	const int base = w >= 960 && h >= 720;
	for (int large = 0; large < 2; large++) {
		const struct shf_bars *b = &shf_bars_at_step[base + large > 2 ? 2 : base + large];
		struct shf_geo g;
		shf_place(sv, w, h, b->title_h, h - b->foot_h, b->line_h, tall, &g);
		if (g.cart_y < b->title_h) why = "the carts reach the title bar";
		else if (g.bottom > h - b->foot_h) why = sh->name || sh->position ? "the name and place reach the footer" : "the carts reach the footer";
		/* The slot strip (the tallest of the theme's and the systems' own) between the bars, clear of the name and
		 * the place. */
		const int strip = v[SHF_SLOT_H];
		const int lines_top = g.name_y >= 0 ? g.name_y : g.place_y;
		if (!why && strip > 0) {
			if (g.slot_y < b->title_h) why = "the slot reaches the title bar";
			else if (g.slot_y + strip > h - b->foot_h) why = "the slot reaches the footer";
			else if (lines_top >= 0 && g.slot_y < g.bottom && g.slot_y + strip > lines_top) why = "the slot reaches the name and place";
		}
		if (why) {
			snprintf(s->why, sizeof s->why, "Shelf at Text size %s: %s", large ? "Large" : "Normal", why);
			return 1;
		}
	}
	/* The masks first, scaled exactly as their frames and made white (only their alpha means anything): each
	 * entry drawing a masked frame gets its hash, and labels are cut by them. */
	static const char *const zname[2] = { SHF_SIZE_SEL, SHF_SIZE_SIDE };
	struct tc_img masks[PP_MAX_SYSTEMS + 2][2];
	int rc = -1;
	memset(masks, 0, sizeof masks);
	for (int k = 0; k < sh->nkeys; k++) {
		const struct shelf_key *q = &sh->key[k];
		const int32_t *x = sv->ent[k].e;
		for (int z = 0; z < 1 && q->mask; z++) {
			struct tc_img *m = &masks[k][z];
			if (tc_img_scale(q->mask, 0, 0, q->mask->w, q->mask->h, x[SHF_E_FRAME_W + z], x[SHF_E_FRAME_H + z], sh->nearest, m)) goto done;
			for (size_t i = 0; i < (size_t)m->w * m->h; i++) m->px[i] = (m->px[i] >> 24) * 0x01010101u;
		}
		if (!q->mask) continue;
		/* The hash: the window's part of the selected mask, its alpha row by row. */
		const int wx = x[SHF_E_COVER_X], wy = x[SHF_E_COVER_Y], ww = x[SHF_E_WIN_W], wh = x[SHF_E_WIN_H];
		uint8_t *alpha = malloc((size_t)ww * wh);
		if (!alpha) goto done;
		for (int y = 0; y < wh; y++)
			for (int i = 0; i < ww; i++) alpha[(size_t)y * ww + i] = (uint8_t)(masks[k][0].px[(size_t)(wy + y) * masks[k][0].w + wx + i] >> 24);
		const uint32_t hash = shf_fnv1a(alpha, (size_t)ww * wh);
		free(alpha);
		for (int j = 0; j < sh->nkeys; j++)
			if (sh->key[j].frame_k == k) sv->ent[j].e[SHF_E_MASK_HASH] = (int32_t)hash;
	}
	/* The pictures: the slot, then each key's frame, overlay, mask, label and slot at both sizes. */
	static const char *const slot_names[3] = { "back", "front", "plugged" };
	char name[TP_NAME];
	for (int i = 0; i < 3; i++) {
		snprintf(name, sizeof name, THM_ITEM_SLOT, slot_names[i]);
		if (slot[i] && shelf_img(s, name, slot[i], w, slot_h[i], sh->nearest)) goto done;
	}
	/* Frames, overlays, masks and labels at the selected size only: the menu makes the side copies (shf_side_size);
	 * their memory still counts for the size's decoded pictures. */
	for (int k = 0; k < sh->nkeys; k++) {
		const struct shelf_key *q = &sh->key[k];
		const int32_t *x = sv->ent[k].e;
		const size_t side_frame = (size_t)x[SHF_E_FRAME_W + 1] * (size_t)x[SHF_E_FRAME_H + 1] * 4;
		for (int z = 0; z < 1 && q->frame; z++) {
			snprintf(name, sizeof name, THM_ITEM_FRAME, sv->ent[k].key, zname[z]);
			if (shelf_img(s, name, q->frame, x[SHF_E_FRAME_W + z], x[SHF_E_FRAME_H + z], sh->nearest)) goto done;
			s->decoded += side_frame;
		}
		for (int z = 0; z < 1 && q->overlay; z++) { /* scaled exactly as its frame */
			snprintf(name, sizeof name, THM_ITEM_OVERLAY, sv->ent[k].key, zname[z]);
			if (shelf_img(s, name, q->overlay, x[SHF_E_FRAME_W + z], x[SHF_E_FRAME_H + z], sh->nearest)) goto done;
			s->decoded += side_frame;
		}
		for (int z = 0; z < 1 && q->mask; z++) {
			snprintf(name, sizeof name, THM_ITEM_MASK, sv->ent[k].key, zname[z]);
			if (add_img(s, name, &masks[k][z])) goto done;
			s->decoded += side_frame;
		}
		for (int z = 0; z < 1 && q->label && q->label_k == k; z++) {
			struct tc_img img;
			snprintf(name, sizeof name, THM_ITEM_LABEL, sv->ent[k].key, zname[z]);
			int lw, lh;
			label_size(q->label, q->fit, x[SHF_E_WIN_W + z], x[SHF_E_WIN_H + z], &lw, &lh);
			if (place(q->label, lw, lh, 1, sh->nearest, 255, &img)) goto done;
			if (q->frame_k >= 0 && sh->key[q->frame_k].mask) { /* cut by the mask's window part: alpha multiplied */
				const struct tc_img *m = &masks[q->frame_k][z];
				for (int y = 0; y < img.h; y++)
					for (int i = 0; i < img.w; i++) {
						const uint32_t ma = m->px[(size_t)(x[SHF_E_COVER_Y + z] + y) * m->w + x[SHF_E_COVER_X + z] + i] >> 24;
						uint32_t *pp = &img.px[(size_t)y * img.w + i], out = 0;
						for (int c = 0; c < 32; c += 8) out |= (((*pp >> c & 255) * ma + 127) / 255) << c;
						*pp = out;
					}
			}
			if (x[SHF_E_RADIUS + z]) ppc_round_corners(img.px, img.w, 0, 0, img.w, img.h, x[SHF_E_RADIUS + z]);
			int sw, shh; /* the side copy the menu makes */
			label_size(q->label, q->fit, x[SHF_E_WIN_W + 1], x[SHF_E_WIN_H + 1], &sw, &shh);
			s->decoded += (size_t)sw * shh * 4;
			int bad = add_img(s, name, &img);
			tc_img_free(&img);
			if (bad) goto done;
		}
		for (int i = 0; i < 2; i++) {
			if (!q->slot[i]) continue;
			int dh = (int)sc(q->slot[i]->h, w, q->slot[i]->w);
			snprintf(name, sizeof name, THM_ITEM_SLOT_KEY, sv->ent[k].key, slot_names[i]);
			if (shelf_img(s, name, q->slot[i], w, dh < 1 ? 1 : dh, sh->nearest)) goto done;
		}
	}
	rc = 0;
done:
	for (int k = 0; k < sh->nkeys; k++) {
		tc_img_free(&masks[k][0]);
		tc_img_free(&masks[k][1]);
	}
	return rc;
}

/* One size: the values, pictures and fonts in pack order, then the layout check. 0 built, -1 refused (s->why). */
static int build_size(struct run *r, struct sized *s)
{
	const int w = s->w, h = s->h, step2 = w >= 960 && h >= 720;
	struct pp_thm *t = &s->t;
	struct fcache fc[48];
	int nfc = 0;
	memset(t, 0, sizeof *t);
	for (int i = 0; i < PP_ROLE_COUNT; i++) t->v[THM_ROLE + i] = (int32_t)pp_role_get(&r->roles, i);
	t->v[THM_FONT_BODY] = r->body;
	t->v[THM_VIEW_HOME] = r->view_home;
	t->v[THM_VIEW_GAMES] = r->view_games;
	t->v[THM_VIEW_HOME_ASKED] = r->home_asked ? THM_ASKED_OTHER : THM_ASKED_USED;
	t->v[THM_VIEW_GAMES_ASKED] = r->games_asked ? THM_ASKED_OTHER : THM_ASKED_USED;
	t->v[THM_BARS] = r->bars;
	t->v[THM_TITLE_LINE] = r->title_line;
	t->v[THM_ROW] = r->row;
	t->v[THM_BORDER] = r->border;
	t->v[THM_SCROLL] = r->scroll;
	t->v[THM_MOVE_KIND] = r->move_kind;
	t->v[THM_MOVE_MS] = r->move_ms;
	t->v[THM_MOVE_EASE] = r->move_ease;
	t->v[THM_MOVE_PILE] = r->move_pile;
	t->v[THM_FADE_IN_MS] = r->fade_in;
	t->v[THM_ICON_TINT] = r->tint;
	t->v[THM_HOME_BAR_OPACITY] = r->bar_opacity;
	t->v[THM_HOME_STRIPE_OPACITY] = r->stripe_op;
	t->v[THM_HOME_STRIPE_OPACITY_OTHER] = r->stripe_op_other;
	t->v[THM_HOME_ICON_OPACITY_OTHER] = r->icon_op_other;
	t->v[THM_HOME_NAME_SHADOW] = r->name_shadow;
	t->v[THM_HOME_HELP_ALIGN] = r->help_align;
	t->v[THM_HOME_STATUS_CLOCK] = r->status_clock;
	t->v[THM_HOME_STATUS_ICONS] = r->status_icons;
	t->v[THM_HOME_ART_FIT] = r->art_fit;
	t->v[THM_HOME_CART_LABEL] = r->cart_label;
	{ /* chrome.title_line.px: 0 the layout's */
		struct ent *e = size_key(r, w, h, "chrome.title_line.px");
		int v;
		if (e && !e->warned) {
			if (whole_number(e->val, 1, 16, &v)) bad_value(r, e, "a whole number 1..16");
			else t->v[THM_TITLE_LINE_PX] = v;
		}
	}
	{ /* the stripes across the screen: by default 4.15 at 4:3, in proportion to the screen's shape */
		struct ent *e = size_key(r, w, h, "home.stripes.visible");
		int64_t v;
		t->v[THM_HOME_STRIPES_VISIBLE] = (int32_t)(((int64_t)4150000 * 3 * w + 2LL * h) / (4LL * h));
		if (e && !e->warned) {
			if (dec(e->val, 64000000, &v) || v < 250000) bad_value(r, e, "stripes 0.25..64");
			else t->v[THM_HOME_STRIPES_VISIBLE] = (int32_t)v;
		}
	}
	const int rowv = r->view_home == HV_ROW, art = r->view_home == HV_ARTWORK;
	for (int i = 0; i < NLENGTHS; i++) {
		int32_t v = length_at(r, w, h, LENGTHS[i].key, LENGTHS[i].axis);
		t->v[LENGTHS[i].v] = v != NO_VALUE ? v : of(rowv ? LENGTHS[i].row : LENGTHS[i].art, LENGTHS[i].axis ? h : w);
	}
	/* Text roles: face, sizes (a face without a size is not used), case. */
	int nslots = 0;
	for (int k = 0; k < r->nfaces; k++) r->face[k].slot = 0;
	for (int tr = 0; tr < TR_COUNT; tr++) {
		char key[64];
		snprintf(key, sizeof key, "font.%s.size", thm_trole_names[tr]);
		int32_t px = length_at(r, w, h, key, 1);
		snprintf(key, sizeof key, "font.%s.size_large", thm_trole_names[tr]);
		int32_t pxl = length_at(r, w, h, key, 1);
		if (pxl == NO_VALUE) pxl = px;
		t->v[THM_FONT_CASE + tr] = r->role_case[tr];
		int fi = r->role_face[tr];
		if (fi >= 0 && (px == NO_VALUE || px < 6 || px > 200 || pxl < 6 || pxl > 200)) {
			if (px == NO_VALUE) warn(r, 0, "font.%s.face without font.%s.size at %dx%d (the menu's font is used)", thm_trole_names[tr],
			                         thm_trole_names[tr], w, h);
			else warn(r, 0, "font.%s at %dx%d: a size outside 6..200 px (the menu's font is used)", thm_trole_names[tr], w, h);
			fi = -1;
		}
		if (fi >= 0 && load_face(r, &r->face[fi])) fi = -1;
		t->v[THM_FONT_PX + tr] = px != NO_VALUE && px >= 0 && px <= 512 ? px : 0;
		t->v[THM_FONT_PX_LARGE + tr] = pxl != NO_VALUE && pxl >= 0 && pxl <= 512 ? pxl : 0;
		if (fi < 0) continue;
		if (!r->face[fi].slot) {
			if (nslots == THM_FACES) {
				warn(r, 0, "more than %d faces in use (font.%s: the menu's font)", THM_FACES, thm_trole_names[tr]);
				continue;
			}
			r->face[fi].slot = ++nslots;
			snprintf(t->face[nslots - 1], THM_FACE_NAME, "%s", r->face[fi].name);
		}
		t->v[THM_FONT_FACE + tr] = r->face[fi].slot;
	}

	/* The items, in the order the first screen needs them. */
	char why[200];
	uint8_t *vb = malloc(THM_BYTES);
	/* values and meta are filled in last, at the front */
	s->n = 2;
	snprintf(s->item[0].name, TP_NAME, "%s", THM_ITEM_VALUES);
	snprintf(s->item[1].name, TP_NAME, "%s", THM_ITEM_META);
	s->item[0].b = s->item[1].b = NULL;
	if (r->view_games == GV_SHELF) { /* the Shelf's values right after them */
		snprintf(s->item[s->n].name, TP_NAME, "%s", THM_ITEM_SHELF);
		s->item[s->n++].b = NULL;
	}
	/* Background: a picture (the size section's, else the theme's) or a tile. */
	struct ent *bp = size_key(r, w, h, "background.picture"), *bt = theme_key(r, "background.tile");
	int done = 0;
	if (bp && !bp->warned && screen_picture(r, s, bp, THM_ITEM_BG, &done)) goto nomem;
	if (done) t->v[THM_BG] = THM_BG_PICTURE;
	else if (bt && !bt->warned) {
		const struct tc_img *src = picture(r, bt->val, bt->line, bt->key);
		struct tc_img img;
		if (src) {
			if (tc_img_copy(src, &img)) goto nomem;
			tc_img_flatten(&img, r->roles.background, r->bg_dim);
			if (add_img(s, THM_ITEM_BG, &img)) goto nomem;
			tc_img_free(&img);
			t->v[THM_BG] = THM_BG_TILE;
		}
	}
	struct ent *hb = size_key(r, w, h, "home.background.picture");
	if (hb && !hb->warned && (rowv || art)) {
		if (screen_picture(r, s, hb, THM_ITEM_HOME_BG, &done)) goto nomem;
		t->v[THM_HOME_BG] = done;
	}
	/* Fonts: the title bar's, then the home view's at Normal text size (help, status, info, count, name). */
	static const int home_order[] = { TR_TITLE_BAR, TR_HOME_HELP, TR_HOME_STATUS, TR_HOME_INFO, TR_HOME_COUNT, TR_HOME_NAME };
	for (int large = 0; large < 2; large++) {
		if (large) { /* the home view's pictures between the two text sizes */
			const char *extra[2] = { THM_DEFAULT_KEY, THM_SETTINGS_KEY };
			for (int k = 0; k < r->nsys + 2; k++) {
				const char *sys = k < 2 ? extra[k] : r->sys[k - 2];
				char key[64], name[TP_NAME];
				if (art) {
					int bw = t->v[THM_HOME_LOGO_W], bh = t->v[THM_HOME_LOGO_H];
					snprintf(key, sizeof key, "home.art.%s", sys);
					struct ent *e = theme_key(r, key);
					const struct tc_img *src = e && !e->warned ? picture(r, e->val, e->line, e->key) : NULL;
					struct tc_img img;
					if (src) {
						if (place(src, 4096, h, 0, r->art_nearest, of(r->art_opacity, 255), &img)) goto nomem;
						extremes(s, &img, r->roles.background);
						snprintf(name, sizeof name, THM_ITEM_ART, sys);
						if (add_img(s, name, &img)) goto nomem;
						tc_img_free(&img);
					}
					snprintf(key, sizeof key, "home.logo.%s", sys);
					e = theme_key(r, key);
					src = e && !e->warned ? picture(r, e->val, e->line, e->key) : NULL;
					if (src && bw > 0 && bh > 0) {
						if (place(src, bw, bh, 0, 0, 255, &img)) goto nomem;
						snprintf(name, sizeof name, THM_ITEM_LOGO, sys);
						if (add_img(s, name, &img)) goto nomem;
						tc_img_free(&img);
					}
				} else if (rowv) {
					snprintf(key, sizeof key, "icon.%s", sys);
					struct ent *e = theme_key(r, key);
					const struct tc_img *src = e && !e->warned ? picture(r, e->val, e->line, e->key) : NULL;
					static const int sizes[2] = { THM_HOME_ICON_SIZE_SELECTED, THM_HOME_ICON_SIZE };
					static const char *const names[2] = { THM_ITEM_ICON_SEL, THM_ITEM_ICON };
					for (int z = 0; src && z < 2; z++) {
						int box = t->v[sizes[z]];
						struct tc_img img;
						if (box < 1) continue;
						if (place(src, box, box, 0, r->icon_nearest, 255, &img)) goto nomem;
						snprintf(name, sizeof name, names[z], sys);
						if (add_img(s, name, &img)) goto nomem;
						tc_img_free(&img);
					}
				}
			}
		}
		for (unsigned i = 0; i < sizeof home_order / sizeof home_order[0]; i++) {
			int tr = home_order[i], slot = t->v[THM_FONT_FACE + tr];
			if (!slot) continue;
			const struct face *f = NULL;
			for (int k = 0; k < r->nfaces; k++)
				if (r->face[k].slot == slot) f = &r->face[k];
			atlas(r, s, fc, &nfc, 48, f, t->v[(large ? THM_FONT_PX_LARGE : THM_FONT_PX) + tr]);
		}
	}
	/* Chinese: at every size a face is drawn at, Normal then Large. */
	if (r->cjk)
		for (int large = 0; large < 2; large++)
			for (unsigned i = 0; i < sizeof home_order / sizeof home_order[0]; i++) {
				int tr = home_order[i];
				if (t->v[THM_FONT_FACE + tr]) atlas(r, s, fc, &nfc, 48, NULL, t->v[(large ? THM_FONT_PX_LARGE : THM_FONT_PX) + tr]);
			}

	/* The layout check: the home view's parts on the screen and apart, at both text sizes, in every language; then,
	 * at Normal text size in the first language, the home background under the view's texts. */
	int bad = 0;
	if (art || rowv) {
		static const int map_art[LR_COUNT] = { TR_HOME_HELP, TR_HOME_STATUS, TR_HOME_INFO, TR_HOME_NAME };
		static const int map_row[LR_COUNT] = { TR_HOME_HELP, TR_HOME_STATUS, TR_HOME_COUNT, TR_HOME_NAME };
		for (int large = 0; large < 2 && !bad; large++) {
			struct lfonts L;
			memset(&L, 0, sizeof L);
			tc_font_cells(&L.cells, step2 ? 18 : 12, step2 ? 36 : 24);
			struct tc_font *mine[LR_COUNT];
			for (int k = 0; k < LR_COUNT; k++) {
				int tr = (rowv ? map_row : map_art)[k], slot = t->v[THM_FONT_FACE + tr];
				int px = t->v[(large ? THM_FONT_PX_LARGE : THM_FONT_PX) + tr];
				mine[k] = NULL;
				const struct face *f = NULL;
				for (int q = 0; q < r->nfaces && slot; q++)
					if (r->face[q].slot == slot) f = &r->face[q];
				if (f) mine[k] = atlas(r, s, fc, &nfc, 48, f, px);
				if (mine[k] && r->cjk) mine[k]->wide = atlas(r, s, fc, &nfc, 48, NULL, px);
				L.f[k] = mine[k] ? mine[k] : &L.cells;
			}
			for (int li = 0; li < r->nlangs && !bad; li++) {
				char lw[200];
				if (layout_check(r, t, w, h, &L, &r->lang[li], r->cjk != NULL, lw, sizeof lw)) {
					snprintf(s->why, sizeof s->why, "layout at Text size %s, language %s: %s", large ? "Large" : "Normal", r->lang[li].code, lw);
					bad = 1;
				}
			}
			if (!bad && !large && rowv && t->v[THM_HOME_BG]) home_bg_reads(r, s, hb, &L);
			for (int k = 0; k < LR_COUNT; k++)
				if (mine[k]) mine[k]->wide = NULL;
		}
	}
	/* The Shelf: its values, its layout check and its pictures. */
	if (!bad && r->view_games == GV_SHELF) {
		int rc = shelf_size(r, s, &s->shelf);
		if (rc < 0) goto nomem;
		bad = rc > 0;
	}
	/* Artwork: the bars at their opacity over the darkest and the lightest artwork pixel. */
	if (art && s->have_art && r->bar_opacity > 0) {
		static const int roles[] = { PR_TEXT, PR_TEXT_DIM, PR_HINT_KEY, PR_WARNING };
		const int pm = (int)((r->bar_opacity + 500) / 1000);
		char where[80];
		snprintf(where, sizeof where, "on the home bars over the artwork at %dx%d", w, h);
		for (unsigned k = 0; k < sizeof roles / sizeof roles[0]; k++) {
			contrast_ok(r, pp_role_names[roles[k]], pp_role_get(&r->roles, roles[k]), "the darkest", pp_mix(s->dark, r->roles.panel, pm), 4.5, where);
			contrast_ok(r, pp_role_names[roles[k]], pp_role_get(&r->roles, roles[k]), "the lightest", pp_mix(s->light, r->roles.panel, pm), 4.5, where);
		}
	}
	/* values and meta */
	if (thm_encode(t, vb, THM_BYTES, why, sizeof why)) {
		free(vb);
		snprintf(s->why, sizeof s->why, "values: %s", why);
		return -1;
	}
	s->item[0].b = vb;
	s->item[0].len = THM_BYTES;
	struct buf m = { 0 };
	buf_printf(&m, "format=%d\nid=%s\nname=%s\nversion=%s\nauthor=%s\nlicence=%s\nnoncommercial=%d\n", FORMAT, r->id,
	           text_of(r, "theme.name", r->id), text_of(r, "theme.version", "1"), text_of(r, "theme.author", ""),
	           text_of(r, "theme.licence", "unknown"), on_off(r, "theme.noncommercial", strstr(text_of(r, "theme.licence", ""), "-NC") != NULL));
	buf_printf(&m, "view.home=%s used=%s@1\nview.games=%s used=%s@1\nsize=%dx%d\nconverter=ppthemec %s\n", r->view_home_word,
	           thm_home_views[r->view_home], r->view_games_word, thm_games_views[r->view_games], w, h, TC_VERSION);
	s->item[1].b = (uint8_t *)m.b;
	s->item[1].len = m.n;
	if (!m.b) goto nomem_fonts; /* vb is item[0]'s now: freed with the items */
	if (r->view_games == GV_SHELF && !bad) {
		uint8_t *sb = malloc(SHF_BYTES(s->shelf.n));
		long sl = sb ? shf_encode(&s->shelf, sb, SHF_BYTES(s->shelf.n), why, sizeof why) : -1;
		if (sl < 0) {
			free(sb);
			if (!sb) goto nomem_fonts;
			snprintf(s->why, sizeof s->why, "Shelf values: %s", why);
			bad = 1;
		} else {
			s->item[2].b = sb;
			s->item[2].len = (size_t)sl;
		}
	}
	for (int i = 0; i < nfc; i++) tc_font_free(&fc[i].f);
	if (bad) return -1;
	if (s->decoded > MAX_DECODED) {
		snprintf(s->why, sizeof s->why, "its pictures take %zu MB decoded (%u MB allowed)", (s->decoded + (1u << 20) - 1) >> 20, MAX_DECODED >> 20);
		return -1;
	}
	return 0;
nomem:
	free(vb);
nomem_fonts:
	for (int i = 0; i < nfc; i++) tc_font_free(&fc[i].f);
	snprintf(s->why, sizeof s->why, "no memory");
	return -1;
}

/* The pack's bytes (themepack.h): the header, the index, the items back to back. */
static uint8_t *pack_bytes(const struct sized *s, size_t *len)
{
	size_t total = TP_HEAD + (size_t)TP_ENTRY * s->n;
	for (int i = 0; i < s->n; i++) total += s->item[i].len;
	if (total > MAX_PACK) return NULL;
	uint8_t *b = calloc(total, 1);
	if (!b) return NULL;
	memcpy(b, TP_MAGIC, 8);
	uint32_t at = (uint32_t)(TP_HEAD + (size_t)TP_ENTRY * s->n);
#define P32(p, v) do { uint32_t v_ = (v); (p)[0] = (uint8_t)v_; (p)[1] = (uint8_t)(v_ >> 8); (p)[2] = (uint8_t)(v_ >> 16); (p)[3] = (uint8_t)(v_ >> 24); } while (0)
	P32(b + 8, (uint32_t)s->n);
	P32(b + 12, (uint32_t)total);
	for (int i = 0; i < s->n; i++) {
		uint8_t *e = b + TP_HEAD + (size_t)TP_ENTRY * i;
		memcpy(e, s->item[i].name, strlen(s->item[i].name));
		P32(e + TP_NAME, at);
		P32(e + TP_NAME + 4, (uint32_t)s->item[i].len);
		memcpy(b + at, s->item[i].b, s->item[i].len);
		at += (uint32_t)s->item[i].len;
	}
#undef P32
	*len = total;
	return b;
}

/* ------------------------------------------------------------------------------------------- the build --- */

static int finish(struct run *r, int code)
{
	const struct tc_opts *o = r->o;
	buf_printf(&r->rep, "result: %s\n", code == TC_BUILT ? "built" : code == TC_REFUSED ? "refused" : "not built");
	if (o->report) {
		FILE *fh = fopen(o->report, "w");
		if (!fh || fwrite(r->rep.b, 1, r->rep.n, fh) != r->rep.n) code = TC_USAGE;
		if (fh) fclose(fh);
	} else if (r->rep.b) {
		fputs(r->rep.b, stdout);
	}
	if (o->errors) {
		if (code == TC_REFUSED) {
			FILE *fh = fopen(o->errors, "w");
			if (!fh || fwrite(r->rep.b, 1, r->rep.n, fh) != r->rep.n) code = TC_USAGE;
			if (fh) fclose(fh);
		} else {
			unlink(o->errors);
		}
	}
	return code;
}

static void free_run(struct run *r)
{
	for (int i = 0; i < r->nsec; i++) {
		for (int k = 0; k < r->sec[i].n; k++) {
			free(r->sec[i].e[k].key);
			free(r->sec[i].e[k].val);
		}
		free(r->sec[i].e);
	}
	for (int i = 0; i < r->npics; i++) {
		tc_img_free(&r->pics[i]->img);
		free(r->pics[i]);
	}
	for (int k = 0; k < r->shelf.nkeys; k++) tc_img_free(&r->shelf.key[k].tinted);
	free(r->pics);
	for (int i = 0; i < r->nfaces; i++) free(r->face[i].data);
	for (int i = 0; i < r->nlangs; i++) {
		struct lang *l = &r->lang[i];
		for (int k = 0; k < l->ntitles; k++) free(l->title[k]);
		for (int k = 0; k < l->nhints; k++) free(l->hint[k]);
		free(l->count);
		free(l->clock[0]);
		free(l->clock[1]);
		free(l->osd[0]);
		free(l->osd[1]);
		free(l->join);
	}
	free(r->cjk);
	free(r->text);
	free(r->rep.b);
}

static int read_cps(struct run *r, const char *path)
{
	FILE *fh = fopen(path, "r");
	if (!fh) return -1;
	unsigned long v;
	while (r->ncps < TC_AA_MAX_LISTED && fscanf(fh, "%lu", &v) == 1) {
		if (v > 0x10FFFF || (r->ncps && v <= r->cps[r->ncps - 1])) {
			fclose(fh);
			return -1;
		}
		r->cps[r->ncps++] = (uint32_t)v;
	}
	fclose(fh);
	return r->ncps ? 0 : -1;
}

static uint8_t *read_abs(const char *path, size_t max, size_t *len)
{
	FILE *fh = fopen(path, "rb");
	if (!fh) return NULL;
	uint8_t *b = malloc(max);
	size_t n = b ? fread(b, 1, max, fh) : 0;
	int more = fgetc(fh) != EOF;
	fclose(fh);
	if (!b || !n || more) {
		free(b);
		return NULL;
	}
	*len = n;
	return b;
}

/* Every system's picture for the home view: the systems without one (a fallback on the device). */
static void art_coverage(struct run *r)
{
	if (r->view_home != HV_ARTWORK && r->view_home != HV_ROW) return;
	char missing[600] = "";
	int n = 0;
	for (int k = 0; k < r->nsys + 1; k++) {
		const char *sys = k < r->nsys ? r->sys[k] : THM_SETTINGS_KEY;
		char key[64];
		snprintf(key, sizeof key, r->view_home == HV_ARTWORK ? "home.art.%s" : "icon.%s", sys);
		struct ent *e = theme_key(r, key);
		if (e && !e->warned && picture(r, e->val, e->line, e->key)) continue;
		size_t at = strlen(missing);
		snprintf(missing + at, sizeof missing - at, "%s%s", n++ ? " " : "", sys);
	}
	if (!n) return;
	if (r->o->strict) refuse(r, "no %s for: %s", r->view_home == HV_ARTWORK ? "artwork" : "icon", missing);
	else warn(r, 0, "no %s for: %s (the fallback is drawn)", r->view_home == HV_ARTWORK ? "artwork" : "icon", missing);
}

int tc_build(const char *src, const char *out, const struct tc_opts *o)
{
	struct run *r = calloc(1, sizeof *r);
	if (!r) return TC_USAGE;
	r->src = src;
	r->out = out;
	r->o = o;
	for (int i = 0; i < pp_system_count && r->nsys < PP_MAX_SYSTEMS; i++) r->sys[r->nsys++] = pp_systems[i].folder;
	r->sys[r->nsys] = THM_DEFAULT_KEY;
	r->sys[r->nsys + 1] = THM_SETTINGS_KEY;
	{ /* the theme's id: its folder's name */
		size_t n = strlen(src);
		while (n > 1 && src[n - 1] == '/') n--;
		const char *b = src + n;
		while (b > src && b[-1] != '/') b--;
		snprintf(r->id, sizeof r->id, "%.*s", (int)(src + n - b), b);
	}
	buf_printf(&r->rep, "ppthemec %s: %s\n", TC_VERSION, r->id);
	int idok = r->id[0] && strlen(r->id) <= 32;
	for (const char *c = r->id; *c && idok; c++) idok = (*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '-';
	if (!idok) warn(r, 0, "the folder's name %s is not a theme id (1-32 of a-z 0-9 \"-\")", r->id);

	char why[300];
	size_t len;
	int code = TC_BUILT;
	/* Sizes, sorted out first so that nothing is written for a bad argument. */
	if (o->nsizes < 1) {
		buf_printf(&r->rep, "error: no --size\n");
		code = finish(r, TC_USAGE);
		free_run(r);
		free(r);
		return code;
	}
	if (o->strings) {
		if (read_strings(r, o->strings, why, sizeof why)) {
			buf_printf(&r->rep, "error: --strings %s: %s\n", o->strings, why);
			code = finish(r, TC_USAGE);
			free_run(r);
			free(r);
			return code;
		}
	} else {
		lang_default(r);
	}
	if (o->cjk_font) {
		r->cjk = read_abs(o->cjk_font, 32u << 20, &r->cjk_len);
		if (!r->cjk || !o->cjk_cps || read_cps(r, o->cjk_cps)) {
			buf_printf(&r->rep, "error: --cjk %s --cjk-cps %s: cannot be read\n", o->cjk_font, o->cjk_cps ? o->cjk_cps : "(none)");
			code = finish(r, TC_USAGE);
			free_run(r);
			free(r);
			return code;
		}
	}
	uint8_t *text = read_rel(r, "theme.txt", MAX_TEXT, &len, why, sizeof why);
	if (!text) {
		refuse(r, "theme.txt %s", why);
		code = finish(r, TC_REFUSED);
		free_run(r);
		free(r);
		return code;
	}
	r->text = (char *)text;
	r->text_len = len;
	parse(r, r->text, len);
	check_keys(r);
	{ /* format */
		struct ent *e = theme_key(r, "format");
		int f = FORMAT;
		if (e && whole_number(e->val, 1, 1000000, &f)) bad_value(r, e, "a whole number");
		else if (e && f > FORMAT) refuse(r, "format %d needs a newer PaperPlane (this converter reads format %d)", f, FORMAT);
		else if (e && f < FORMAT) refuse(r, "format %d is not format %d", f, FORMAT);
	}
	if (!r->refused) {
		theme_values(r);
		/* Theme information. */
		struct ent *e = theme_key(r, "theme.name");
		if (e && tc_utf8_cols(e->val) > 24) warn(r, e->line, "theme.name: over 24 characters (Settings cuts it)");
		const char *author = text_of(r, "theme.author", NULL), *licence = text_of(r, "theme.licence", NULL);
		const char *lfile = text_of(r, "theme.licence_file", NULL);
		if (!author || !licence) {
			if (o->strict) refuse(r, "theme.author and theme.licence are required");
			else warn(r, 0, "no %s", !author ? "theme.author" : "theme.licence");
		}
		if (licence && !strcmp(licence, "custom") && !lfile) {
			if (o->strict) refuse(r, "theme.licence = custom needs theme.licence_file");
			else warn(r, 0, "theme.licence = custom without theme.licence_file");
		}
		if (r->view_games == GV_SHELF) shelf_theme(r);
		check_roles(r);
		art_coverage(r);
		/* Pictures under every screen: the whole picture or tile, after dim, with each text colour. */
		struct ent *bt = theme_key(r, "background.tile");
		if (bt && !bt->warned) {
			const struct tc_img *src = picture(r, bt->val, bt->line, bt->key);
			struct tc_img img;
			if (src && !tc_img_copy(src, &img)) {
				static const int roles[] = { PR_TEXT, PR_TEXT_DIM, PR_HINT_KEY, PR_WARNING, PR_TITLE_TEXT };
				tc_img_flatten(&img, r->roles.background, r->bg_dim);
				picture_reads(r, &img, 0, 0, img.w, img.h, 0, 0, roles, 5, "the background tile");
				tc_img_free(&img);
			}
		}
	}
	struct sized *s = calloc(1, sizeof *s);
	int built = 0, nrefused = 0;
	if (!s) {
		code = finish(r, TC_USAGE);
		free_run(r);
		free(r);
		return code;
	}
	if (!r->refused && mkdirs(out)) {
		buf_printf(&r->rep, "error: %s: cannot be made\n", out);
		free(s);
		code = finish(r, TC_USAGE);
		free_run(r);
		free(r);
		return code;
	}
	for (int i = 0; i < o->nsizes && !r->refused; i++) {
		memset(s, 0, sizeof *s);
		s->w = o->size[i][0];
		s->h = o->size[i][1];
		char name[64];
		snprintf(name, sizeof name, "%dx%d.pack", s->w, s->h);
		int ok = build_size(r, s) == 0;
		if (ok) { /* the background picture under every screen: readability after dim */
			for (int k = 0; k < s->n && !r->refused; k++)
				if (!strcmp(s->item[k].name, THM_ITEM_BG) && s->t.v[THM_BG] == THM_BG_PICTURE) {
					struct ent *bp = size_key(r, s->w, s->h, "background.picture");
					const struct tc_img *src = picture(r, bp->val, bp->line, bp->key);
					struct tc_img img;
					if (src && (src->w == s->w && src->h == s->h ? tc_img_copy(src, &img) : place(src, s->w, s->h, 1, r->bg_nearest, 255, &img)) == 0) {
						static const int roles[] = { PR_TEXT, PR_TEXT_DIM, PR_HINT_KEY, PR_WARNING, PR_TITLE_TEXT };
						char what[80];
						snprintf(what, sizeof what, "the background picture at %dx%d", s->w, s->h);
						tc_img_flatten(&img, r->roles.background, r->bg_dim);
						picture_reads(r, &img, 0, 0, img.w, img.h, 0, 0, roles, 5, what);
						tc_img_free(&img);
					}
				}
		}
		size_t plen = 0;
		uint8_t *pack = ok && !r->refused ? pack_bytes(s, &plen) : NULL;
		if (ok && !r->refused && !pack) {
			ok = 0;
			snprintf(s->why, sizeof s->why, "the pack would be over 16 MB");
		}
		if (pack) {
			if (write_out(out, name, pack, plen)) {
				buf_printf(&r->rep, "error: %s/%s: cannot be written\n", out, name);
				code = TC_USAGE;
			} else {
				buf_printf(&r->rep, "size %dx%d: built, %zu bytes, %d items, pictures %zu KB decoded\n", s->w, s->h, plen, s->n, s->decoded >> 10);
				built++;
			}
			free(pack);
		} else if (!r->refused) {
			char path[1200];
			snprintf(path, sizeof path, "%s/%s", out, name);
			unlink(path); /* never an older build of a refused size */
			buf_printf(&r->rep, "size %dx%d: refused: %s\n", s->w, s->h, s->why);
			nrefused++;
		}
		for (int k = 0; k < s->n; k++) free(s->item[k].b);
	}
	free(s);
	if (code == TC_USAGE) {
		code = finish(r, code);
		free_run(r);
		free(r);
		return code;
	}
	if (!r->refused && !built) refuse(r, "no size could be built");
	if (!r->refused && nrefused && o->strict) refuse(r, "%d of %d sizes refused", nrefused, o->nsizes);
	if (r->refused) {
		for (int i = 0; i < o->nsizes; i++) { /* a refused theme leaves no pack behind */
			char path[1200];
			snprintf(path, sizeof path, "%s/%dx%d.pack", out, o->size[i][0], o->size[i][1]);
			unlink(path);
		}
		code = TC_REFUSED;
	}
	if (code == TC_BUILT && o->copy_texts) {
		const char *names[2] = { "theme.txt", text_of(r, "theme.licence_file", NULL) };
		for (int i = 0; i < 2; i++) {
			if (!names[i]) continue;
			uint8_t *b = i ? read_rel(r, names[i], MAX_TEXT * 16, &len, why, sizeof why) : (uint8_t *)r->text;
			if (!b) {
				warn(r, 0, "theme.licence_file %s: %s (not copied)", names[i], why);
				continue;
			}
			const char *base = strrchr(names[i], '/') ? strrchr(names[i], '/') + 1 : names[i];
			if (write_out(out, base, b, i ? len : r->text_len)) code = TC_USAGE;
			if (i) free(b);
		}
	}
	if (code == TC_BUILT && o->stamp) {
		struct buf st = { 0 };
		for (int i = 0; i < r->nfiles; i++) {
			if (r->files[i].size < 0) buf_printf(&st, "- - %s\n", r->files[i].rel);
			else buf_printf(&st, "%lld %lld %s\n", r->files[i].size, r->files[i].mtime, r->files[i].rel);
		}
		if (!st.b || write_out(out, "stamp", st.b, st.n)) code = TC_USAGE;
		free(st.b);
	}
	if (nrefused && code == TC_BUILT) buf_printf(&r->rep, "note: %d of %d sizes refused (those show Hangar)\n", nrefused, o->nsizes);
	code = finish(r, code);
	free_run(r);
	free(r);
	return code;
}

int tc_picture(const char *in, const char *out, int maxw, int maxh, int amul)
{
	size_t len;
	uint8_t *b = read_abs(in, MAX_PICTURE, &len);
	struct tc_img src, img;
	char why[160];
	if (!b) {
		fprintf(stderr, "ppthemec: %s: cannot be read\n", in);
		return 1;
	}
	int rc = tc_img_decode(b, len, &src, why, sizeof why);
	free(b);
	if (rc) {
		fprintf(stderr, "ppthemec: %s: %s\n", in, why);
		return 1;
	}
	rc = place(&src, maxw, maxh, 0, 0, amul, &img);
	tc_img_free(&src);
	uint8_t *z = rc ? NULL : tc_img_encode(&img, &len);
	char dir[1200];
	snprintf(dir, sizeof dir, "%s", out);
	char *slash = strrchr(dir, '/');
	const char *name = slash ? slash + 1 : dir;
	if (slash) *slash = 0;
	rc = z && write_out(slash ? dir : ".", name, z, len) == 0 ? 0 : 1;
	if (rc) fprintf(stderr, "ppthemec: %s: cannot be written\n", out);
	free(z);
	tc_img_free(&img);
	return rc;
}
