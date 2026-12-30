/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane theme converter (themec.h): theme.txt, its defaults and checks, and the packs. */
#define _POSIX_C_SOURCE 200809L
#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "keys.h"
#include "ppc.h"
#include "shelfv.h"
#include "systems.h"
#include "tc_font.h"
#include "tc_img.h"
#include "theme.h"
#include "themebg.h"
#include "themec.h"
#include "themepack.h"
#include "themev2.h"

#ifndef PP_THEMEC_ID
#error "PP_THEMEC_ID: the converter's checksum, from the Makefile"
#endif

#define FORMAT 2
#define MAX_TEXT (64u << 10)        /* theme.txt */
#define MAX_LINE 400
#define MAX_SECTIONS 64
#define MAX_PICTURE (16u << 20)     /* a picture file */
#define MAX_FONT (8u << 20)         /* a font file */
#define MAX_SOURCE (64u << 20)      /* every file read */
#define MAX_PACK (96u << 20)        /* a pack is read item by item, so its size costs no read time */
/* The decoded pictures of one size: the menu keeps each once it has drawn it, while a game runs too, on devices with
 * 1 GB for everything. Pictures grow with the screen, so a large one may hold more. */
#define MAX_DECODED (48u << 20)
#define MAX_DECODED_LARGE (64u << 20) /* a screen of more pixels than 720x720 */
#define MAX_FACES 16                /* faces defined (THM_FACES of them used) */
#define MAX_FILES 256
#define MAX_LANGS 16
#define NO_VALUE INT32_MIN

/* The reasons of a refusal, the errors file's first line "reason: <word>", which the menu shows in short
 * (themes_dir.h enum pp_tdir_reason): a format above the converter's, a readability rule, no size laid out, a size limit,
 * a file that could not be read; R_OTHER anything else (our build's --strict checks, an older format). */
#define R_FORMAT "format"
#define R_CONTRAST "contrast"
#define R_LAYOUT "layout"
#define R_SIZE "size"
#define R_READ "read"
#define R_OTHER "other"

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
	char *rhint[8]; /* the same with Recent games' hint */
	int nrhints;
	char *ghint[8]; /* the game lists' footer */
	int nghints;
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
	const struct tc_img *sides;   /* frame.<KEY>.sides: grey, over the frame in each of the colours; the frame picture's size */
	int ncolours;                 /* frame.<KEY>.sides.colours, 0 without sides */
	uint32_t colours[SHF_COLOURS_MAX];
	const struct tc_img *upright; /* frame.<KEY>.upright, its top left at ux, uy in the frame picture */
	int ux, uy;
	int nprofile;                 /* frame.<KEY>.flip.profile: the points, row and depth in millionths; 0 none */
	int32_t profile[2 * SHF_PROFILE_MAX];
};

/* The Shelf's per-theme values (view.games = shelf). Keys: the systems (run.sys), then _default, then _folder. */
struct shelf {
	int fit, anchor, border, ledge, marker, label_name, nearest;
	int launch, dir, launch_ms, ease, ret, return_ms, source;
	int open, open_ms;              /* shelf.open (SHF_OPEN_*), shelf.open.ms */
	int flip;                       /* shelf.flip: SHF_FLIP_* */
	int32_t max_aspect, side_scale, side_opacity;
	int nkeys;
	struct shelf_key key[PP_MAX_SYSTEMS + 2];
};

struct run {
	const char *src, *out;
	const struct tc_opts *o;
	struct buf rep;
	int refused;      /* the whole theme */
	const char *reason; /* the first refusal's reason, R_* */
	char id[64];
	int said;           /* the progress last written (--progress-fd), percent */
	uint64_t said_ms;   /* and when */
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
	int body, bars, title_line, title_logo, row, border, scroll, tint;
	int move_kind, move_ms, move_ease, move_pile, fade_in;
	int bg_dim, bg_nearest, icon_nearest, art_nearest;
	int32_t stripe_op, stripe_op_other, icon_op_other, name_shadow, art_opacity;
	int status_clock, status_icons, art_fit, cart_label, games_clock, games_icons, uses;
	/* the text items' per-theme values: colour (0 the view's, THM_COLOUR_*), bar (millionths), align, area, origin
	 * (millionths), and whether <item>.pos is given in any section */
	struct titem { int32_t colour, bar; int align, area, ox, oy, has_pos; } item[TI_COUNT];
	/* List + preview's per-theme values: the stars' alignment, the filled and empty stars' and the synopsis's colours
	 * (0 the view's, THM_COLOUR_*) */
	int lp_align, lp_text_size;
	int32_t lp_rating_colour, lp_rating_empty, lp_synopsis_colour, lp_year_colour;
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
	struct bgsys *bg; /* the per-system backgrounds of the size being built */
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

/* A refusal of the whole theme, its reason one of the R_* words (the first one is the errors file's reason line). */
static void refuse(struct run *r, const char *reason, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void refuse(struct run *r, const char *reason, const char *fmt, ...)
{
	char msg[900];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(msg, sizeof msg, fmt, ap);
	va_end(ap);
	buf_printf(&r->rep, "refused: %s\n", msg);
	if (!r->reason) r->reason = reason;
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
	if (r->source_bytes > (long long)MAX_SOURCE && !r->refused) refuse(r, R_SIZE, "the source is over 64 MB");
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

static int item_index(const char *s, size_t n)
{
	for (int i = 0; i < TI_COUNT; i++)
		if (strlen(thm_item_names[i]) == n && !strncmp(thm_item_names[i], s, n)) return i;
	return -1;
}

static int face_name_ok(const char *s, size_t n)
{
	if (!n || n >= THM_FACE_NAME) return 0;
	for (size_t i = 0; i < n; i++)
		if (!((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= '0' && s[i] <= '9') || s[i] == '-')) return 0;
	return !(n == 4 && !strncmp(s, "body", 4)) && !(n == 3 && !strncmp(s, THM_CJK_FACE, 3));
}

#define KEY(id) (tk_rows[TK_##id].key)

/* A row's key: a pattern's placeholder replaced by name (a system, a role, a face...), into buf. */
static const char *tk_key(int id, const char *name, char *buf, size_t len)
{
	const char *k = tk_rows[id].key, *lt = strchr(k, '<');
	if (!lt || !name) return k;
	snprintf(buf, len, "%.*s%s%s", (int)(lt - k), k, name, strchr(lt, '>') + 1);
	return buf;
}

/* A row's default: by view.home where it differs between the home views. */
static int32_t tk_def(const struct run *r, int id)
{
	const struct tk_row *k = &tk_rows[id];
	return k->byview ? k->vdef[r->view_home] : k->def;
}

#define FACE_NAME_WHY "a face's name is 1-23 of a-z 0-9 \"-\" (not body or cjk)"

/* A pattern's name n bytes at s valid for its placeholder ph ("SYS" ...). *why: a reason beyond "unknown key". */
static int name_ok(const struct run *r, const char *ph, const char *s, size_t n, const char **why)
{
	char name[64];
	if (!strcmp(ph, "face")) {
		*why = FACE_NAME_WHY;
		return face_name_ok(s, n);
	}
	if (!strcmp(ph, "role")) return role_index(s, n) >= 0;
	if (!strcmp(ph, "item")) return item_index(s, n) >= 0;
	if (!strcmp(ph, "N")) return n >= 1 && n <= 3 && *s >= '1' && *s <= '9' && strspn(s, "0123456789") >= n;
	*why = "no such system";
	if (n >= sizeof name) return 0;
	memcpy(name, s, n);
	name[n] = 0;
	if (!strcmp(ph, "KEY")) return !strcmp(name, SHF_FOLDER_KEY) || (sys_index(r, name) >= 0 && strcmp(name, THM_SETTINGS_KEY));
	const int i = sys_index(r, name);
	if (!strcmp(ph, "SYSTEM")) return i >= 0 && i < r->nsys;
	if (!strcmp(ph, "ENTRY")) return i >= 0 && strcmp(name, THM_DEFAULT_KEY);
	return i >= 0; /* SYS */
}

/* The row of a key, or -1 for one not in the table (*why: a reason beyond "unknown"). Rows without a placeholder first;
 * then each pattern whose prefix the key has: its name (up to the next dot; an item's, up to the dot after its own; a
 * face's, up to the last; a system's, a role's or a number, the rest of the key) valid, then its rest the row's. A
 * name a pattern does not know is the reason (an item's: none, as every key matches that pattern's empty prefix). */
static int key_row(const struct run *r, const char *k, const char **why)
{
	*why = NULL;
	for (int i = 0; i < TK_COUNT; i++)
		if (!strchr(tk_rows[i].key, '<') && !strcmp(k, tk_rows[i].key)) return i;
	for (int i = 0; i < TK_COUNT; i++) {
		const char *p = tk_rows[i].key, *lt = strchr(p, '<');
		if (!lt || strncmp(k, p, (size_t)(lt - p))) continue;
		const char *gt = strchr(lt, '>'), *s = k + (lt - p), *e;
		char ph[8];
		snprintf(ph, sizeof ph, "%.*s", (int)(gt - lt - 1), lt + 1);
		if (!strcmp(ph, "item")) e = strchr(s, '.') ? strchr(strchr(s, '.') + 1, '.') : NULL;
		else e = !strcmp(ph, "face") ? strrchr(s, '.') : !strcmp(ph, "KEY") ? strchr(s, '.') : s + strlen(s);
		const char *w = NULL;
		if (!e || !name_ok(r, ph, s, (size_t)(e - s), &w)) {
			if (!*why && strcmp(ph, "item")) *why = e ? w : !strcmp(ph, "face") ? FACE_NAME_WHY : NULL;
			continue;
		}
		if (!strcmp(e, gt + 1)) return i;
	}
	return -1;
}

/* Warnings for every line whose key is not taken: unknown keys, renamed and reserved ones, per-theme keys in a size or
 * shape section. */
static void check_keys(struct run *r)
{
	for (int si = 0; si < r->nsec; si++) {
		struct sec *s = &r->sec[si];
		for (int i = 0; i < s->n; i++) {
			const char *why;
			const int row = key_row(r, s->e[i].key, &why), k = row < 0 ? 0 : tk_rows[row].kind;
			if (!k) {
				warn(r, s->e[i].line, "%s: %s (ignored)", s->e[i].key, why ? why : "unknown key");
				s->e[i].warned = 1;
			} else if (tk_rows[row].status == TS_RENAMED) {
				warn(r, s->e[i].line, "%s: renamed: use %s (ignored)", s->e[i].key, tk_rows[row].to);
				s->e[i].warned = 1;
			} else if (tk_rows[row].status == TS_RESERVED) {
				warn(r, s->e[i].line, "%s: not yet (ignored)", s->e[i].key);
				s->e[i].warned = 1;
			} else if (si && k == TK_THEME) {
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

/* The value functions read a row of the key table (keys.h): its key (name: a pattern's placeholder, else NULL), its
 * words or range, and its default (tk_def) when the key is not given or its value is bad (a warning). */
static int word_of(struct run *r, int id, const char *name)
{
	char key[64];
	const struct tk_row *k = &tk_rows[id];
	struct ent *e = theme_key(r, tk_key(id, name, key, sizeof key));
	const int def = tk_def(r, id);
	if (!e || e->warned) return def;
	int i = thm_word(k->words, k->nwords, e->val);
	if (i < 0) bad_value(r, e, "not one of its words");
	return i < 0 ? def : i;
}

/* shelf.cover.source, frame.<KEY>.source: SHF_SOURCE_*. */
static int source_of(struct run *r, int id, const char *name)
{
	char key[64];
	struct ent *e = theme_key(r, tk_key(id, name, key, sizeof key));
	const int def = tk_def(r, id);
	if (!e || e->warned) return def;
	int i = shf_source_of(e->val);
	if (i < 0) bad_value(r, e, tk_rows[id].what);
	return i < 0 ? def : i;
}

static int number_of(struct run *r, int id, const char *name)
{
	char key[64];
	const struct tk_row *k = &tk_rows[id];
	struct ent *e = theme_key(r, tk_key(id, name, key, sizeof key));
	int v;
	if (!e || e->warned) return tk_def(r, id);
	if (whole_number(e->val, k->lo, k->hi, &v)) {
		char what[64];
		snprintf(what, sizeof what, "a whole number %d..%d", k->lo, k->hi);
		bad_value(r, e, what);
		return tk_def(r, id);
	}
	return v;
}

static int32_t opacity_of(struct run *r, int id)
{
	struct ent *e = theme_key(r, tk_rows[id].key);
	int64_t v;
	if (!e || e->warned) return tk_def(r, id);
	if (dec(e->val, 1000000, &v)) {
		bad_value(r, e, "an opacity 0..1");
		return tk_def(r, id);
	}
	return (int32_t)v;
}

static int on_off(struct run *r, int id)
{
	struct ent *e = theme_key(r, tk_rows[id].key);
	if (!e || e->warned) return tk_def(r, id);
	if (!strcmp(e->val, "on")) return 1;
	if (!strcmp(e->val, "off")) return 0;
	bad_value(r, e, "on or off");
	return tk_def(r, id);
}

/* A text key's value, or def (a text's default is the caller's: the folder's name, "1", none). */
static const char *text_of(struct run *r, int id, const char *def)
{
	struct ent *e = theme_key(r, tk_rows[id].key);
	return e && !e->warned && e->val[0] ? e->val : def;
}

/* A per-size length at w x h in pixels ("52px", or a fraction of the row's side), or NO_VALUE when not given or bad. */
static int32_t length_at(struct run *r, int w, int h, int id, const char *name)
{
	char key[64];
	struct ent *e = size_key(r, w, h, tk_key(id, name, key, sizeof key));
	if (!e || e->warned) return NO_VALUE;
	size_t n = strlen(e->val);
	int v;
	if (n > 2 && !strcmp(e->val + n - 2, "px")) {
		char num[32];
		snprintf(num, sizeof num, "%.*s", (int)(n - 2), e->val);
		if (!whole_number(num, 0, 8192, &v)) return v;
	} else {
		int64_t m;
		if (!dec(e->val, 8000000, &m)) return of(m, tk_rows[id].axis ? h : w);
	}
	bad_value(r, e, "a length (\"52px\" or a fraction of the screen)");
	return NO_VALUE;
}

/* "word@n": the view's index in the row's words (version 1 only), else its default with *asked_other. */
static int view_of(struct run *r, int id, int *asked_other, char *word, size_t wl)
{
	const struct tk_row *k = &tk_rows[id];
	struct ent *e = theme_key(r, k->key);
	*asked_other = 0;
	snprintf(word, wl, "%s@1", k->words[k->def]);
	if (!e || e->warned) return k->def;
	char name[64];
	int ver = 1;
	const char *at = strchr(e->val, '@');
	snprintf(name, sizeof name, "%.*s", at ? (int)(at - e->val) : (int)strlen(e->val), e->val);
	if (at && whole_number(at + 1, 1, 1000000, &ver)) ver = -1;
	snprintf(word, wl, "%s", e->val);
	int i = thm_word(k->words, k->nwords, name);
	if (i >= 0 && ver == 1) return i;
	*asked_other = 1;
	warn(r, e->line, "%s = %s: this menu has %s; %s@1 is used, the rest of the theme kept", k->key, e->val,
	     i >= 0 && ver > 1 ? "an earlier version" : "no such view", k->words[k->def]);
	e->warned = 1;
	return k->def;
}

/* ---- the text items ---- */

/* The artwork and row views' own places for the items they draw: pos x y, origin x y, box width, pad x y (millionths
 * of the screen's width or height; origin of the box's). 1, or 0 for an item the view does not draw. */
static int view_place(int view, int item, int32_t p[7])
{
	static const struct { int view, item; int32_t p[7]; } PLACES[] = {
		{ HV_ARTWORK, TI_HOME_INFO, { 500000, 720000, 500000, 0, 0, 21900, 12500 } }, /* y: the text's top */
		{ HV_ARTWORK, TI_HOME_HELP, { 500000, 937500, 500000, 1000000, 0, 15625, 14583 } },
		{ HV_ARTWORK, TI_HOME_CLOCK, { 35938, 47917, 0, 0, 0, 10938, 16667 } },
		{ HV_ARTWORK, TI_HOME_STATUS, { 968750, 62500, 1000000, 500000, 0, 10938, 10417 } },
		{ HV_ROW, TI_HOME_NAME, { 81250, 370833, 0, 0, 843750, 0, 0 } },
		{ HV_ROW, TI_HOME_COUNT, { 81250, 454167, 0, 0, 0, 0, 0 } },
		{ HV_ROW, TI_HOME_HELP, { 18750, 983333, 0, 1000000, 0, 0, 0 } },
		{ HV_ROW, TI_HOME_CLOCK, { 35938, 47917, 0, 0, 0, 10938, 16667 } },
		{ HV_ROW, TI_HOME_STATUS, { 981250, 37500, 1000000, 500000, 0, 0, 0 } },
	};
	for (unsigned i = 0; i < sizeof PLACES / sizeof PLACES[0]; i++)
		if (PLACES[i].view == view && PLACES[i].item == item) {
			memcpy(p, PLACES[i].p, sizeof PLACES[i].p);
			return 1;
		}
	return 0;
}

/* Whether the home view (artwork, row) draws an item itself, at a place: the clock not when joined to the status. */
static int view_draws(const struct run *r, int item)
{
	int32_t p[7];
	if (!view_place(r->view_home, item, p)) return 0;
	return !(item == TI_HOME_CLOCK && r->status_clock == THM_CLOCK_JOINED);
}


/* An item's view's bar, in millionths: the artwork view's bars under its clock, status, help and info line. */
static int32_t view_bar(const struct run *r, int item)
{
	return r->view_home == HV_ARTWORK && (item == TI_HOME_CLOCK || item == TI_HOME_STATUS || item == TI_HOME_HELP || item == TI_HOME_INFO)
	       ? 930000 : 0;
}

/* Whether a key of item is given in any section (the first such entry). */
static struct ent *any_key(struct run *r, int id, int item)
{
	char key[64];
	tk_key(id, thm_item_names[item], key, sizeof key);
	for (int si = 0; si < r->nsec; si++)
		for (int i = 0; i < r->sec[si].n; i++)
			if (!r->sec[si].e[i].warned && !strcmp(r->sec[si].e[i].key, key)) return &r->sec[si].e[i];
	return NULL;
}

/* A value of exactly two words ("0.5 1", "12px 0.9"): each at most n - 1 bytes. 0, or -1. */
static int two_words(const char *s, char *a, char *b, size_t n)
{
	const char *p = s + strspn(s, " ");
	size_t la = strcspn(p, " ");
	const char *q = p + la + strspn(p + la, " ");
	size_t lb = strcspn(q, " ");
	if (!la || !lb || la >= n || lb >= n || q[lb + strspn(q + lb, " ")]) return -1;
	snprintf(a, n, "%.*s", (int)la, p);
	snprintf(b, n, "%.*s", (int)lb, q);
	return 0;
}

/* Two decimals 0..1 ("ox oy") in millionths. 0, or -1. */
static int two_decimals(const char *s, int *a, int *b)
{
	char x[40], y[40];
	int64_t va, vb;
	if (two_words(s, x, y, sizeof x) || dec(x, THM_MILLION, &va) || dec(y, THM_MILLION, &vb)) return -1;
	*a = (int)va;
	*b = (int)vb;
	return 0;
}

/* Every item's per-theme values: colour, bar, align, area, origin; warnings for the place's keys without a pos, and a
 * font size without a face. */
static void item_values(struct run *r)
{
	for (int i = 0; i < TI_COUNT; i++) {
		struct titem *it = &r->item[i];
		const char *name = thm_item_names[i];
		char key[64];
		it->has_pos = any_key(r, TK_ITEM_POS, i) != NULL;
		/* The place's keys mean nothing without a pos: warned once, wherever given. */
		static const int place_keys[] = { TK_ITEM_ORIGIN, TK_ITEM_SIZE, TK_ITEM_ALIGN, TK_ITEM_PAD };
		for (unsigned k = 0; k < sizeof place_keys / sizeof place_keys[0] && !it->has_pos; k++)
			for (int si = 0; si < r->nsec; si++) {
				struct ent *pe = in_sec(r, si, tk_key(place_keys[k], name, key, sizeof key));
				if (pe && !pe->warned) {
					warn(r, pe->line, "%s: needs %s.pos (ignored)", pe->key, name);
					pe->warned = 1;
				}
			}
		it->align = word_of(r, TK_ITEM_ALIGN, name);
		it->area = word_of(r, TK_ITEM_AREA, name);
		it->ox = it->oy = 0;
		struct ent *e = theme_key(r, tk_key(TK_ITEM_ORIGIN, name, key, sizeof key));
		if (e && !e->warned && two_decimals(e->val, &it->ox, &it->oy)) bad_value(r, e, tk_rows[TK_ITEM_ORIGIN].what);
		it->colour = 0;
		e = theme_key(r, tk_key(TK_ITEM_COLOUR, name, key, sizeof key));
		if (e && !e->warned) {
			uint32_t c;
			const int role = role_index(e->val, strlen(e->val));
			if (role >= 0) it->colour = THM_COLOUR_ROLE | role;
			else if (!colour(e->val, &c)) it->colour = (int32_t)(THM_COLOUR_RGB | c);
			else bad_value(r, e, tk_rows[TK_ITEM_COLOUR].what);
		}
		it->bar = view_bar(r, i);
		e = theme_key(r, tk_key(TK_ITEM_BAR, name, key, sizeof key));
		if (e && !e->warned) {
			int64_t v;
			if (dec(e->val, THM_MILLION, &v)) bad_value(r, e, "an opacity 0..1");
			else it->bar = (int32_t)v;
		}
	}
}

/* ---- List + preview's parts (themev2.h THM_LP_*) ---- */

/* A colour key of the table (id): a role or rrggbb as THM_COLOUR_*, 0 when not given or bad (a warning). */
static int32_t colour_key(struct run *r, int id)
{
	struct ent *e = theme_key(r, tk_rows[id].key);
	if (!e || e->warned) return 0;
	uint32_t c;
	const int role = role_index(e->val, strlen(e->val));
	if (role >= 0) return THM_COLOUR_ROLE | role;
	if (!colour(e->val, &c)) return (int32_t)(THM_COLOUR_RGB | c);
	bad_value(r, e, tk_rows[id].what);
	return 0;
}

static void preview_values(struct run *r)
{
	r->lp_align = word_of(r, TK_GAMES_RATING_ALIGN, NULL);
	r->lp_rating_colour = colour_key(r, TK_GAMES_RATING_COLOUR);
	r->lp_rating_empty = colour_key(r, TK_GAMES_RATING_COLOUR_EMPTY);
	r->lp_synopsis_colour = colour_key(r, TK_GAMES_SYNOPSIS_COLOUR);
	r->lp_year_colour = colour_key(r, TK_GAMES_YEAR_COLOUR);
	r->lp_text_size = word_of(r, TK_GAMES_SYNOPSIS_TEXT_SIZE, NULL);
}

/* A List + preview colour value (THM_COLOUR_*) as a colour, named for the report: 1, or 0 for the view's. */
static int preview_colour(const struct run *r, int32_t v, const char *key, pp_px *c, char *name, size_t len)
{
	if ((v & ~0xFFFFFF) == THM_COLOUR_ROLE) {
		*c = pp_role_get(&r->roles, v & 0xFFFFFF);
		snprintf(name, len, "%s %s", key, pp_role_names[v & 0xFFFFFF]);
		return 1;
	}
	if ((v & ~0xFFFFFF) == THM_COLOUR_RGB) {
		*c = (pp_px)(v & 0xFFFFFF);
		snprintf(name, len, "%s", key);
		return 1;
	}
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
		struct ent *e = theme_key(r, tk_key(TK_COLOUR, pp_role_names[i], key, sizeof key));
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

	r->view_home = view_of(r, TK_VIEW_HOME, &r->home_asked, r->view_home_word, sizeof r->view_home_word);
	r->view_games = view_of(r, TK_VIEW_GAMES, &r->games_asked, r->view_games_word, sizeof r->view_games_word);
	r->body = word_of(r, TK_FONT_BODY, NULL);
	r->bars = word_of(r, TK_CHROME_BARS, NULL);
	r->title_line = word_of(r, TK_CHROME_TITLE_LINE, NULL);
	r->title_logo = word_of(r, TK_TITLE_LOGO, NULL);
	r->row = word_of(r, TK_CHROME_ROW, NULL);
	r->border = number_of(r, TK_CHROME_BORDER, NULL);
	r->scroll = word_of(r, TK_CHROME_SCROLL, NULL);
	r->tint = word_of(r, TK_ICON_TINT, NULL);
	r->move_kind = word_of(r, TK_MOVE_KIND, NULL);
	r->move_ms = number_of(r, TK_MOVE_MS, NULL);
	r->move_ease = word_of(r, TK_MOVE_EASE, NULL);
	r->move_pile = number_of(r, TK_MOVE_PILE, NULL);
	r->fade_in = number_of(r, TK_FADE_IN_MS, NULL);
	r->bg_dim = opacity_of(r, TK_BACKGROUND_DIM);
	r->bg_nearest = word_of(r, TK_BACKGROUND_SCALE, NULL);
	r->icon_nearest = word_of(r, TK_ICON_SCALE, NULL);
	r->art_nearest = word_of(r, TK_HOME_ART_SCALE, NULL);

	/* The home views' keys (defaults by view.home: tk_def). */
	r->stripe_op = opacity_of(r, TK_HOME_STRIPE_OPACITY);
	r->stripe_op_other = opacity_of(r, TK_HOME_STRIPE_OPACITY_OTHER);
	r->icon_op_other = opacity_of(r, TK_HOME_ICON_OPACITY_OTHER);
	r->art_opacity = opacity_of(r, TK_HOME_ART_OPACITY);
	r->name_shadow = tk_def(r, TK_HOME_NAME_SHADOW);
	struct ent *e = theme_key(r, KEY(HOME_NAME_SHADOW));
	if (e && !e->warned) {
		int64_t v;
		if (!strcmp(e->val, "on")) r->name_shadow = 550000;
		else if (!strcmp(e->val, "off")) r->name_shadow = 0;
		else if (!dec(e->val, 1000000, &v)) r->name_shadow = (int32_t)v;
		else bad_value(r, e, tk_rows[TK_HOME_NAME_SHADOW].what);
	}
	r->status_clock = word_of(r, TK_HOME_STATUS_CLOCK, NULL);
	r->status_icons = word_of(r, TK_HOME_STATUS_ICONS, NULL);
	r->games_clock = word_of(r, TK_GAMES_STATUS_CLOCK, NULL);
	r->games_icons = word_of(r, TK_GAMES_STATUS_ICONS, NULL);
	r->art_fit = word_of(r, TK_HOME_ART_FIT, NULL);
	r->cart_label = word_of(r, TK_HOME_CART_LABEL, NULL);
	r->uses = word_of(r, TK_THEME_USES, NULL);
	item_values(r);
	preview_values(r);

	/* Faces: every face.<name>.* key; a text role's face. */
	for (int i = 0; i < r->sec[0].n; i++) {
		struct ent *f = &r->sec[0].e[i];
		if (f->warned || strncmp(f->key, KEY(FACE_FILE), 5)) continue; /* "face.": face.<face>.file, .grid, .gamma */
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
			r->face[k].gamma = tk_rows[TK_FACE_GAMMA].def;
		}
		struct face *fc = &r->face[k];
		if (!strcmp(dot, strrchr(KEY(FACE_FILE), '.'))) {
			if (path_ok(f->val)) bad_value(r, f, "not a path inside the theme's folder");
			else snprintf(fc->file, sizeof fc->file, "%s", f->val);
		} else if (!strcmp(dot, strrchr(KEY(FACE_GRID), '.'))) {
			int u, em;
			if (parse_wxh(f->val, '/', &u, &em, 65535)) bad_value(r, f, tk_rows[TK_FACE_GRID].what);
			else fc->grid_u = u, fc->grid_e = em;
		} else {
			const struct tk_row *gk = &tk_rows[TK_FACE_GAMMA];
			int64_t g;
			if (dec(f->val, gk->hi, &g) || g < gk->lo) bad_value(r, f, gk->what);
			else fc->gamma = (int)g;
		}
	}
	for (int t = 0; t < TR_COUNT; t++) { /* font.title_bar.face, <item>.face; their case */
		char key[64];
		const char *item = t ? thm_item_names[t - 1] : NULL;
		r->role_face[t] = -1;
		e = theme_key(r, t ? tk_key(TK_ITEM_FACE, item, key, sizeof key) : KEY(FONT_TITLE_BAR_FACE));
		if (e && !e->warned && strcmp(e->val, "body")) {
			int k = -1;
			for (int j = 0; j < r->nfaces; j++)
				if (!strcmp(r->face[j].name, e->val)) k = j;
			if (k < 0) bad_value(r, e, "no such face");
			else if (!r->face[k].file[0]) bad_value(r, e, "its face has no file");
			else r->role_face[t] = k;
		}
		r->role_case[t] = t ? word_of(r, TK_ITEM_CASE, item) : word_of(r, TK_FONT_TITLE_BAR_CASE, NULL);
	}
}

/* The face's file read and checked once; 0, or -1 (the face is not used, with a warning). */
static int load_face(struct run *r, struct face *f)
{
	if (f->loaded) return f->data ? 0 : -1;
	f->loaded = 1;
	char why[160];
	char key[64];
	tk_key(TK_FACE_FILE, f->name, key, sizeof key);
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
	static const char *const hint[] = { "X Search    Start Settings", "Select Search    Start Settings", "Start Settings" };
	for (int i = 0; i < 3; i++) {
		char recent[80];
		l->hint[l->nhints++] = xstrdup(hint[i]);
		snprintf(recent, sizeof recent, "%s    Select Recent", hint[i]);
		l->rhint[l->nrhints++] = xstrdup(recent);
	}
	static const char *const ghint[] = { "A Play    Y Restart    X Search    L2/R2 Letter", "A Play    Y Restart    Select Search    L2/R2 Letter",
	                                     "A Play    Y Restart    L/R Page    L2/R2 Letter", "A Play    X Search    L/R Page    L2/R2 Letter",
	                                     "A Play    Select Search    L/R Page    L2/R2 Letter", "A Play    L/R Page    L2/R2 Letter" };
	for (int i = 0; i < 6; i++) l->ghint[l->nghints++] = xstrdup(ghint[i]);
	l->count = xstrdup("9999 games");
	l->clock[0] = xstrdup("12:59 am");
	l->clock[1] = xstrdup("12:59 pm");
	l->nclocks = 2;
	l->osd[0] = xstrdup("Vol 100");
	l->osd[1] = xstrdup("Brightness 10");
	l->nosd = 2;
	l->join = xstrdup("%s \xc2\xb7 %s");
}

/* The strings file (ppthemec(1) --strings): "lang <code>" starts a language; then "title", "hint" (the systems page's
 * help), "rhint" (the help with Recent games' hint, which the menu leaves out where the line does not fit), "ghint" (the
 * game lists' footer), "count", "clock", "osd" and "join" lines, a space, the text. 0, or -1 with why. */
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
		else if (!strcmp(k, "rhint") && l->nrhints < 8) l->rhint[l->nrhints++] = xstrdup(v);
		else if (!strcmp(k, "ghint") && l->nghints < 8) l->ghint[l->nghints++] = xstrdup(v);
		else if (!strcmp(k, "count") && !l->count) l->count = xstrdup(v);
		else if (!strcmp(k, "clock") && l->nclocks < 2) l->clock[l->nclocks++] = xstrdup(v);
		else if (!strcmp(k, "osd") && l->nosd < 2) l->osd[l->nosd++] = xstrdup(v);
		else if (!strcmp(k, "join") && !l->join) l->join = xstrdup(v);
		else goto bad;
	}
	fclose(fh);
	for (int i = 0; i < r->nlangs; i++)
		if (!r->lang[i].ntitles || !r->lang[i].nhints || !r->lang[i].nghints || !r->lang[i].count || !r->lang[i].nclocks ||
		    !r->lang[i].nosd || !r->lang[i].join) {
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
	refuse(r, R_CONTRAST, "readability: %s %06x on %s %06x is %.2f:1 (%.1f:1 needed%s%s)", a_name, a, b_name, b, c, need, where ? ", " : "",
	       where ? where : "");
	return 0;
}

/* A text item's own colour (<item>.colour), and its name for the report ("accent", "the colour 8a8a8a"): 1, or 0 for
 * the view's. */
static int item_colour(const struct run *r, int item, pp_px *c, char *name, size_t len)
{
	const int32_t v = r->item[item].colour;
	if ((v & ~0xFFFFFF) == THM_COLOUR_ROLE) {
		*c = pp_role_get(&r->roles, v & 0xFFFFFF);
		snprintf(name, len, "%s.colour %s", thm_item_names[item], pp_role_names[v & 0xFFFFFF]);
		return 1;
	}
	if ((v & ~0xFFFFFF) == THM_COLOUR_RGB) {
		*c = (pp_px)(v & 0xFFFFFF);
		snprintf(name, len, "%s.colour", thm_item_names[item]);
		return 1;
	}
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
	for (int i = 0; i < TI_COUNT; i++) { /* the text items' own colours */
		pp_px c;
		char name[80];
		if (!item_colour(r, i, &c, name, sizeof name)) continue;
		contrast_ok(r, name, c, "background", t->background, 4.5, NULL);
		contrast_ok(r, name, c, "panel", t->panel, 4.5, NULL);
	}
	{ /* List + preview's own colours, on the screen's background: the synopsis and the year as text, the filled stars
	   * as icons (the view's own are made to read: theme.h pp_synopsis_colour, pp_rating_gold) */
		pp_px c;
		char name[80];
		if (preview_colour(r, r->lp_synopsis_colour, KEY(GAMES_SYNOPSIS_COLOUR), &c, name, sizeof name))
			contrast_ok(r, name, c, "background", t->background, 4.5, NULL);
		if (preview_colour(r, r->lp_year_colour, KEY(GAMES_YEAR_COLOUR), &c, name, sizeof name))
			contrast_ok(r, name, c, "background", t->background, 4.5, NULL);
		if (preview_colour(r, r->lp_rating_colour, KEY(GAMES_RATING_COLOUR), &c, name, sizeof name))
			contrast_ok(r, name, c, "background", t->background, 3.0, NULL);
	}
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
 * where op > 0, may read under 4.5:1 with a text colour c (named name). 0, or -1 (refused). */
static int picture_reads_c(struct run *r, const struct tc_img *img, int x0, int y0, int w, int h, uint32_t bar, int32_t op,
                           pp_px c, const char *name, const char *what)
{
	if (x0 < 0) w += x0, x0 = 0;
	if (y0 < 0) h += y0, y0 = 0;
	if (x0 + w > img->w) w = img->w - x0;
	if (y0 + h > img->h) h = img->h - y0;
	if (w <= 0 || h <= 0) return 0;
	long long bad = 0, all = (long long)w * h;
	for (int y = y0; y < y0 + h; y++)
		for (int x = x0; x < x0 + w; x++) {
			uint32_t p = img->px[(size_t)y * img->w + x] & 0xFFFFFFu;
			if (op > 0) p = pp_mix(p, bar, (int)((op + 500) / 1000));
			if (contrast(c, p) < 4.5) bad++;
		}
	if (bad * 100 > all * 2) {
		refuse(r, R_CONTRAST, "readability: %s %06x on %s: %.2f %% of its pixels under 4.5:1 (2 %% allowed)", name, c, what,
		       100.0 * (double)bad / (double)all);
		return -1;
	}
	return 0;
}

/* picture_reads_c for each of the roles. */
static int picture_reads(struct run *r, const struct tc_img *img, int x0, int y0, int w, int h, uint32_t bar, int32_t op,
                         const int *roles, int nroles, const char *what)
{
	for (int k = 0; k < nroles; k++)
		if (picture_reads_c(r, img, x0, y0, w, h, bar, op, pp_role_get(&r->roles, roles[k]), pp_role_names[roles[k]], what)) return -1;
	return 0;
}

/* The items' own colours on a whole background picture or tile (img, after dim). */
static void items_read_on(struct run *r, const struct tc_img *img, const char *what)
{
	for (int i = 0; i < TI_COUNT && !r->refused; i++) {
		pp_px c;
		char name[80];
		if (item_colour(r, i, &c, name, sizeof name)) picture_reads_c(r, img, 0, 0, img->w, img->h, 0, 0, c, name, what);
	}
	/* The synopsis's and the year's colours: the theme's, or with List + preview the view's own (theme.h
	 * pp_synopsis_colour). */
	pp_px c;
	char name[80];
	int check = preview_colour(r, r->lp_synopsis_colour, KEY(GAMES_SYNOPSIS_COLOUR), &c, name, sizeof name);
	if (!check && r->view_games == GV_LIST_PREVIEW) {
		c = pp_synopsis_colour(r->roles.text, r->roles.background);
		snprintf(name, sizeof name, "%s (the view's)", KEY(GAMES_SYNOPSIS_COLOUR));
		check = 1;
	}
	if (check && !r->refused) picture_reads_c(r, img, 0, 0, img->w, img->h, 0, 0, c, name, what);
	if (preview_colour(r, r->lp_year_colour, KEY(GAMES_YEAR_COLOUR), &c, name, sizeof name) && !r->refused)
		picture_reads_c(r, img, 0, 0, img->w, img->h, 0, 0, c, name, what);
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

/* The fonts of the text roles at one text size: each role's atlas, or the menu's own font (cells). */
struct lfonts {
	const struct tc_font *f[TR_COUNT];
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

/* themev2.h thm_measure on the converter's fonts. */
static int m_width(void *u, int role, const char *s) { return tc_font_width(font_for(u, role, s), s); }
static int m_height(void *u, int role)
{
	const struct lfonts *L = u;
	return L->f[role]->ascent + L->f[role]->descent;
}
static int m_covers(void *u, int role, const char *s) { return tc_font_covers(((const struct lfonts *)u)->f[role], s); }
static int m_help_width(void *u, const char *hints, int max)
{
	char fitted[512];
	const struct tc_font *f = font_for(u, TR_HOME_HELP, hints);
	return tc_font_width(f, help_fit(f, hints, max, fitted, sizeof fitted));
}

/* carousel.c cr_layout_check, at one screen size, text size and language: themev2.h thm_home_check. 0, or -1 with
 * why. */
static int home_check(const struct run *r, const struct pp_thm *t, int w, int h, int large, const struct lfonts *L,
                      const struct lang *lg, char *why, size_t whylen)
{
	const struct thm_measure m = { (void *)L, m_width, m_height, m_covers, m_help_width };
	const char *const *titles = (const char *const *)lg->title, *const *hints = (const char *const *)lg->hint;
	const char *const *rhints = (const char *const *)lg->rhint;
	const char *const *clocks = (const char *const *)lg->clock, *const *osd = (const char *const *)lg->osd;
	const struct thm_texts x = { titles, lg->ntitles, hints, lg->nhints, rhints, lg->nrhints, lg->count, clocks, lg->nclocks, osd, lg->nosd,
	                             lg->join, r->cjk != NULL };
	return thm_home_check(t, w, h, large, &m, &x, why, whylen);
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
	int slot_x0, slot_x1;    /* the slot strips' drawn columns at the screen's width: text beside them is clear */
	char why[300]; /* refused: why */
	const char *reason; /* and its reason, R_* */
	/* The progress (--progress-fd, plan_items): the size's number among those asked for; each picture item it is to
	 * make by name and its weight, its pixels (estimated where its size depends on its picture), weight 0 once made;
	 * the Shelf's pictures, not named ahead, one estimated share (rest); the total and the weight made so far. */
	struct run *run;
	int si, nplan;
	struct { char name[TP_NAME]; uint64_t w; } plan[TP_MAX_ITEMS];
	uint64_t rest, total, done;
};

static void progress(struct run *r, int si, uint64_t done, uint64_t total, int force);

/* A picture item of px pixels made: its weight counted in the progress. */
static void made(struct sized *s, const char *name, uint64_t px)
{
	if (!s->run) return;
	int i = 0;
	while (i < s->nplan && strcmp(s->plan[i].name, name)) i++;
	uint64_t add = i < s->nplan ? s->plan[i].w : px < s->rest ? px : s->rest;
	if (i < s->nplan) s->plan[i].w = 0;
	else s->rest -= add;
	s->done += add;
	progress(s->run, s->si, s->done, s->total, 0);
}

static void plan_add(struct sized *s, const char *name, uint64_t w)
{
	if (s->nplan == TP_MAX_ITEMS) return;
	snprintf(s->plan[s->nplan].name, TP_NAME, "%s", name);
	s->plan[s->nplan++].w = w;
	s->total += w;
}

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
	for (int i = 0; i < s->n; i++)
		if (!strcmp(s->item[i].name, name)) return 0;
	size_t len;
	uint8_t *b = tc_img_encode(img, &len);
	if (add_item(s, name, b, len, (size_t)img->w * img->h * 4)) return -1;
	made(s, name, (uint64_t)img->w * img->h);
	return 0;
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

/* Row: the home background under each text (the name, the count, the clock apart, the status's texts and icons, the
 * help), after its bar at its opacity, at most 2 % of the pixels under 4.5:1 with its colours (refused otherwise). L:
 * the fonts at Normal text size. */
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
	char what[80];
	snprintf(what, sizeof what, "the home background at %dx%d", w, h);
	const int joined = t->v[THM_HOME_STATUS_CLOCK] == THM_CLOCK_JOINED, gap = t->v[THM_HOME_STATUS_GAP];
	const int clock_role = joined ? TR_HOME_STATUS : TR_HOME_CLOCK;
	int clock_w = 0, name_w = 0;
	for (int i = 0; i < lg->nclocks; i++)
		if (LW(clock_role, lg->clock[i]) > clock_w) clock_w = LW(clock_role, lg->clock[i]);
	for (int i = 0; i < lg->ntitles; i++) {
		char up[200];
		int nw = LW(TR_HOME_NAME, in_case(t->v[THM_FONT_CASE + TR_HOME_NAME] == THM_CASE_UPPER, lg->title[i], up, sizeof up));
		if (nw > name_w) name_w = nw;
	}
	int help_w = 0;
	const int help_max = thm_help_max(t, w);
	for (int i = 0; i < lg->nhints + lg->nrhints; i++) {
		const int lw = m_help_width((void *)Lp, i < lg->nhints ? lg->hint[i] : lg->rhint[i - lg->nhints], help_max);
		if (lw <= help_max && lw > help_w) help_w = lw;
	}
	int status_w = LW(TR_HOME_STATUS, THM_STATUS_TEXT) + THM_STATUS_ICONS_W + gap;
	if (joined) status_w += clock_w + gap;
	/* Each text's content (cw x ch) and the colours drawn on it. */
	const struct { int item, cw, ch, roles[2], n; } texts[] = {
		{ TI_HOME_NAME, name_w, LH(TR_HOME_NAME), { PR_TEXT }, 1 },
		{ TI_HOME_COUNT, LW(TR_HOME_COUNT, lg->count), LH(TR_HOME_COUNT), { PR_TEXT_DIM }, 1 },
		{ TI_HOME_CLOCK, clock_w, LH(TR_HOME_CLOCK), { PR_TEXT }, 1 },
		{ TI_HOME_STATUS, status_w, LH(TR_HOME_STATUS) > THM_STATUS_ICONS_H ? LH(TR_HOME_STATUS) : THM_STATUS_ICONS_H, { PR_TEXT }, 1 },
		{ TI_HOME_HELP, help_w, LH(TR_HOME_HELP), { PR_TEXT_DIM, PR_HINT_KEY }, 2 },
	};
	for (unsigned k = 0; k < sizeof texts / sizeof texts[0]; k++) {
		const int i = texts[k].item;
		if (!view_draws(r, i) || !t->v[THM_IV(i, TIV_VISIBLE)]) continue;
		struct thm_box b;
		thm_place(t, i, 0, texts[k].cw, texts[k].ch, &b);
		int cw = texts[k].cw, inner = b.w - 2 * t->v[THM_IV(i, TIV_PAD_X)];
		if (t->v[THM_IV(i, TIV_W)] && cw > inner) cw = inner;
		const int32_t bar = t->v[THM_IV(i, TIV_BAR)];
		pp_px c;
		char name[80];
		int bad = 0;
		for (int q = 0; q < texts[k].n && !bad; q++) /* its colours: its own in place of the first */
			bad = q == 0 && item_colour(r, i, &c, name, sizeof name)
			      ? picture_reads_c(r, &img, b.tx, b.ty, cw, texts[k].ch, r->roles.panel, bar, c, name, what)
			      : picture_reads(r, &img, b.tx, b.ty, cw, texts[k].ch, r->roles.panel, bar, &texts[k].roles[q], 1, what);
		if (bad) break;
	}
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

/* A decimal key in millionths within the row's range, else its default (a warning when given). */
static int32_t decimal_of(struct run *r, int id, const char *name)
{
	char key[64];
	const struct tk_row *k = &tk_rows[id];
	struct ent *e = theme_key(r, tk_key(id, name, key, sizeof key));
	int64_t v;
	if (!e || e->warned) return tk_def(r, id);
	if (dec(e->val, k->hi, &v) || v < k->lo) {
		bad_value(r, e, k->what);
		return tk_def(r, id);
	}
	return (int32_t)v;
}

/* A length of milliseconds kept within the row's range: outside it the nearest end, with a warning. */
static int ms_within(struct run *r, int id)
{
	struct ent *e = theme_key(r, tk_rows[id].key);
	const int lo = tk_rows[id].lo, hi = tk_rows[id].hi, def = tk_def(r, id);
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

/* frame.<KEY>.sides and its colours: both, with the key's own frame, the picture exactly the frame picture's size. */
static void frame_sides(struct run *r, struct shelf_key *q, const char *name)
{
	char pk[64], ck[64];
	tk_key(TK_FRAME_SIDES, name, pk, sizeof pk);
	tk_key(TK_FRAME_SIDES_COLOURS, name, ck, sizeof ck);
	struct ent *pe = theme_key(r, pk), *ce = theme_key(r, ck);
	const struct tc_img *pic = key_picture(r, pk);
	uint32_t c[SHF_COLOURS_MAX];
	int n = 0;
	if (ce && !ce->warned) {
		for (const char *p = ce->val; n >= 0;) {
			char one[8];
			const size_t len = strcspn(p += strspn(p, " "), ", ");
			snprintf(one, sizeof one, "%.*s", (int)(len < 7 ? len : 7), p);
			if (n == SHF_COLOURS_MAX || colour(one, &c[n])) {
				n = -1;
				break;
			}
			n++;
			p += len;
			p += strspn(p, " ");
			if (!*p) break;
			if (*p++ != ',') n = -1;
		}
		if (n < 0) bad_value(r, ce, tk_rows[TK_FRAME_SIDES_COLOURS].what);
	}
	if (!pic && !ce) return;
	if (!q->frame) warn(r, (pe ? pe : ce)->line, "%s without a usable frame.%s.picture (ignored)", pe ? pk : ck, name);
	else if (!pic) {
		if (!pe && n > 0) warn(r, ce->line, "%s without frame.%s.sides (ignored)", ck, name);
	} else if (n <= 0) {
		if (!ce) warn(r, pe->line, "%s without frame.%s.sides.colours (ignored)", pk, name);
	} else if (pic->w != q->frame->w || pic->h != q->frame->h) {
		warn(r, pe->line, "%s: %dx%d, not the frame picture's %dx%d (ignored)", pk, pic->w, pic->h, q->frame->w, q->frame->h);
	} else {
		q->sides = pic;
		q->ncolours = n;
		memcpy(q->colours, c, (size_t)n * sizeof *c);
	}
}

/* frame.<KEY>.upright and its place: both, with the key's own frame, inside the frame picture. */
static void frame_upright(struct run *r, struct shelf_key *q, const char *name)
{
	char pk[64], ak[64];
	tk_key(TK_FRAME_UPRIGHT, name, pk, sizeof pk);
	tk_key(TK_FRAME_UPRIGHT_POS, name, ak, sizeof ak);
	struct ent *pe = theme_key(r, pk), *ae = theme_key(r, ak);
	const struct tc_img *pic = key_picture(r, pk);
	int x, y, n = 0;
	if (ae && !ae->warned && (sscanf(ae->val, "%4d %4d%n", &x, &y, &n) != 2 || ae->val[n] || x < 0 || y < 0)) {
		bad_value(r, ae, tk_rows[TK_FRAME_UPRIGHT_POS].what);
		return;
	}
	if (!pe && ae && !ae->warned) warn(r, ae->line, "%s without frame.%s.upright (ignored)", ak, name);
	if (!pic) return;
	if (!q->frame) warn(r, pe->line, "%s without a usable frame.%s.picture (ignored)", pk, name);
	else if (!ae) warn(r, pe->line, "%s without frame.%s.upright.pos (ignored)", pk, name);
	else if (!ae->warned && (x + pic->w > q->frame->w || y + pic->h > q->frame->h))
		warn(r, ae->line, "%s = %s: the %dx%d picture there is not inside the frame picture's %dx%d (ignored)", ak, ae->val, pic->w,
		     pic->h, q->frame->w, q->frame->h);
	else if (!ae->warned) q->upright = pic, q->ux = x, q->uy = y;
}

/* frame.<KEY>.flip.profile, after the key's other Flip values: its depths within flip.depth; the keys that shape a
 * straight side do nothing beside it. */
static void flip_profile(struct run *r, struct shelf_key *q, const char *name)
{
	char key[64];
	tk_key(TK_FRAME_FLIP_PROFILE, name, key, sizeof key);
	struct ent *e = theme_key(r, key);
	if (!e || e->warned) return;
	int32_t v[2 * SHF_PROFILE_MAX];
	int n = 0, ok = 1;
	for (const char *p = e->val; ok; p++) {
		char row[16], depth[16];
		int len = 0;
		int64_t a, b;
		ok = n < SHF_PROFILE_MAX && sscanf(p, " %15[0-9.] %15[0-9.] %n", row, depth, &len) == 2 && !dec(row, THM_MILLION, &a) &&
		     !dec(depth, THM_MILLION, &b) && a >= (n ? v[2 * n - 2] : 0);
		if (!ok) break;
		v[2 * n] = (int32_t)a;
		v[2 * n + 1] = (int32_t)b;
		n++;
		p += len;
		if (!*p) break;
		ok = *p == ',';
	}
	if (!ok || n < 2 || v[0] != 0 || v[2 * n - 2] != THM_MILLION) {
		bad_value(r, e, tk_rows[TK_FRAME_FLIP_PROFILE].what);
		return;
	}
	if (!q->frame) {
		warn(r, e->line, "%s without a usable frame.%s.picture (ignored)", key, name);
		return;
	}
	for (int i = 0; i < n; i++)
		if (v[2 * i + 1] > q->flip_depth) {
			warn(r, e->line, "%s: a depth of %g is more than frame.%s.flip.depth (ignored)", key, v[2 * i + 1] / (double)THM_MILLION, name);
			return;
		}
	static const int unused[] = { TK_FRAME_FLIP_EDGE, TK_FRAME_FLIP_COLOUR, TK_FRAME_FLIP_MIRROR, TK_FRAME_FLIP_RECESS };
	for (size_t i = 0; i < sizeof unused / sizeof *unused; i++) {
		char other[64];
		const struct ent *o = theme_key(r, tk_key(unused[i], name, other, sizeof other));
		if (o && !o->warned) warn(r, o->line, "%s does nothing with frame.%s.flip.profile", other, name);
	}
	q->nprofile = n;
	memcpy(q->profile, v, sizeof q->profile);
}

/* The Shelf's per-theme values and every key's frame, label, shape, fit and slot, resolved once (warnings once);
 * then which systems fall back to _default's frame or to bare covers (refused with --strict). */
static void shelf_theme(struct run *r)
{
	struct shelf *sh = &r->shelf;
	sh->fit = word_of(r, TK_SHELF_COVER_FIT, NULL);
	sh->anchor = word_of(r, TK_SHELF_COVER_ANCHOR, NULL);
	sh->max_aspect = decimal_of(r, TK_SHELF_COVER_MAX_ASPECT, NULL);
	sh->border = number_of(r, TK_SHELF_COVER_BORDER, NULL);
	sh->side_scale = decimal_of(r, TK_SHELF_SIDE_SCALE, NULL);
	sh->side_opacity = opacity_of(r, TK_SHELF_SIDE_OPACITY);
	sh->ledge = word_of(r, TK_SHELF_LEDGE, NULL);
	sh->marker = word_of(r, TK_SHELF_MARKER, NULL);
	sh->label_name = on_off(r, TK_SHELF_LABEL_NAME);
	sh->nearest = word_of(r, TK_FRAME_SCALE, NULL);
	sh->launch = word_of(r, TK_SHELF_LAUNCH, NULL);
	sh->dir = word_of(r, TK_SHELF_LAUNCH_DIR, NULL);
	sh->launch_ms = ms_within(r, TK_SHELF_LAUNCH_MS);
	sh->ease = word_of(r, TK_SHELF_LAUNCH_EASE, NULL);
	sh->ret = word_of(r, TK_SHELF_RETURN, NULL);
	sh->return_ms = ms_within(r, TK_SHELF_RETURN_MS);
	sh->source = source_of(r, TK_SHELF_COVER_SOURCE, NULL);
	sh->open = word_of(r, TK_SHELF_OPEN, NULL);
	sh->open_ms = ms_within(r, TK_SHELF_OPEN_MS);
	sh->flip = word_of(r, TK_SHELF_FLIP, NULL);

	/* What each key gives. */
	sh->nkeys = r->nsys + 2;
	const int kdef = r->nsys;
	for (int k = 0; k < sh->nkeys; k++) {
		struct shelf_key *q = &sh->key[k];
		const char *name = shelf_key_name(r, k);
		char key[64];
		memset(q, 0, sizeof *q);
		tk_key(TK_FRAME_PICTURE, name, key, sizeof key);
		struct ent *pe = theme_key(r, key);
		const struct tc_img *pic = key_picture(r, key);
		tk_key(TK_FRAME_COVER, name, key, sizeof key);
		struct ent *ce = theme_key(r, key);
		int rc[4];
		if (ce && !ce->warned && parse_rect(ce->val, rc)) {
			bad_value(r, ce, tk_rows[TK_FRAME_COVER].what);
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
		tk_key(TK_FRAME_TINT, name, key, sizeof key);
		struct ent *te = theme_key(r, key);
		uint32_t tint;
		if (te && !te->warned && colour(te->val, &tint)) {
			bad_value(r, te, tk_rows[TK_FRAME_TINT].what);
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
			tk_key(o ? TK_FRAME_MASK : TK_FRAME_OVERLAY, name, key, sizeof key);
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
		frame_sides(r, q, name);
		frame_upright(r, q, name);
		tk_key(TK_FRAME_LABEL, name, key, sizeof key);
		q->label = key_picture(r, key);
		tk_key(TK_FRAME_SLOT_BACK, name, key, sizeof key);
		q->slot[0] = key_picture(r, key);
		tk_key(TK_FRAME_SLOT_FRONT, name, key, sizeof key);
		q->slot[1] = key_picture(r, key);
		tk_key(TK_FRAME_SHAPE, name, key, sizeof key);
		struct ent *se = theme_key(r, key);
		if (se && !se->warned && parse_wxh(se->val, ':', &q->shape_w, &q->shape_h, 64)) {
			bad_value(r, se, tk_rows[TK_FRAME_SHAPE].what);
			q->shape_w = q->shape_h = 0;
		}
		/* The label window's corners and the default label's text. */
		q->radius = number_of(r, TK_FRAME_LABEL_RADIUS, name);
		tk_key(TK_FRAME_LABEL_TEXT, name, key, sizeof key);
		struct ent *xe = theme_key(r, key);
		if (xe && !xe->warned) {
			uint32_t rgb;
			const int role = thm_word(shf_words_text_role, SHF_ROLE_COUNT, xe->val);
			if (role >= 0) q->text = SHF_TEXT_ROLE | role;
			else if (!colour(xe->val, &rgb)) q->text = SHF_TEXT_RGB | (int32_t)rgb;
			else if (strcmp(xe->val, "auto")) bad_value(r, xe, tk_rows[TK_FRAME_LABEL_TEXT].what);
		}
		q->align = word_of(r, TK_FRAME_LABEL_ALIGN, name);
		tk_key(TK_FRAME_LABEL_AREA, name, key, sizeof key);
		struct ent *ae = theme_key(r, key);
		if (ae && !ae->warned) {
			if (parse_rect(ae->val, q->area) || q->area[2] < 1 || q->area[3] < 1) {
				bad_value(r, ae, tk_rows[TK_FRAME_LABEL_AREA].what);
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
		q->flip_depth = decimal_of(r, TK_FRAME_FLIP_DEPTH, name);
		q->flip_edge = word_of(r, TK_FRAME_FLIP_EDGE, name);
		q->flip_colour = word_of(r, TK_FRAME_FLIP_COLOUR, name);
		q->flip_mirror = decimal_of(r, TK_FRAME_FLIP_MIRROR, name);
		q->flip_shown = decimal_of(r, TK_FRAME_FLIP_SHOWN, name);
		tk_key(TK_FRAME_FLIP_RECESS, name, key, sizeof key);
		q->recess[0] = -1;
		struct ent *re = theme_key(r, key);
		if (re && !re->warned) {
			/* "y0 x1 y1 depth": three whole numbers in the frame picture's pixels, then a share of the thickness */
			int y0, x1, y1, n = 0;
			char depth[32] = "";
			int64_t d;
			if (sscanf(re->val, "%d %d %d %31s%n", &y0, &x1, &y1, depth, &n) != 4 || re->val[n] || dec(depth, THM_MILLION, &d) ||
			    !q->frame || y0 < 0 || y1 < 0 || x1 < 1 || y0 >= q->frame->h || y1 >= q->frame->h || 2 * x1 > q->frame->w)
				bad_value(r, re, tk_rows[TK_FRAME_FLIP_RECESS].what);
			else {
				q->recess[0] = y0;
				q->recess[1] = x1;
				q->recess[2] = y1;
				q->recess[3] = (int32_t)d;
			}
		}
		flip_profile(r, q, name);
	}
	/* Each entry resolved: its frame (its own, else _default's unless it has a shape of its own; _folder only its own),
	 * its label (its own, else _default's with _default's frame), fit, anchor, launch and return motions (its own, else
	 * _default's with _default's frame, else the theme's; never natural with a frame). _default first: the
	 * systems take its values. */
	for (int i = 0; i < sh->nkeys; i++) {
		const int k = i == 0 ? kdef : i <= kdef ? i - 1 : i;
		struct shelf_key *q = &sh->key[k];
		const char *name = shelf_key_name(r, k);
		const int folder = k == kdef + 1;
		/* A system of its own natural fit without a frame of its own draws bare covers, not _default's frame. */
		q->bare_natural = !q->frame && k != kdef && word_of(r, TK_FRAME_FIT, name) == SHF_FIT_NATURAL;
		q->frame_k = q->frame ? k : !folder && k != kdef && !q->shape_w && !q->bare_natural && sh->key[kdef].frame ? kdef : -1;
		if (q->frame && q->shape_w) {
			char key[64];
			tk_key(TK_FRAME_SHAPE, name, key, sizeof key);
			warn(r, theme_key(r, key)->line, "frame.%s.shape: the frame's cover rectangle is the shape (ignored)", name);
		}
		if (q->frame_k >= 0) q->shape_w = q->shape_h = 0;
		q->label_k = q->label ? k : q->frame_k == kdef && sh->key[kdef].label ? kdef : -1;
		const int via_default = q->frame_k == kdef && k != kdef;
		char key[64];
		tk_key(TK_FRAME_FIT, name, key, sizeof key);
		struct ent *fe = theme_key(r, key);
		int own_fit = fe && !fe->warned;
		q->fit = word_of(r, TK_FRAME_FIT, name);
		own_fit = own_fit && q->fit >= 0;
		if (q->fit < 0) q->fit = via_default ? sh->key[kdef].fit : sh->fit;
		if (q->fit == SHF_FIT_NATURAL && q->frame_k >= 0) {
			if (own_fit) warn(r, fe->line, "frame.%s.fit = natural: only bare covers keep their own shape (fill is used)", name);
			q->fit = SHF_FIT_FILL;
		}
		q->anchor = word_of(r, TK_FRAME_ANCHOR, name);
		if (q->anchor < 0) q->anchor = via_default ? sh->key[kdef].anchor : sh->anchor;
		q->launch = word_of(r, TK_FRAME_LAUNCH, name);
		if (q->launch < 0) q->launch = via_default ? sh->key[kdef].launch : sh->launch;
		q->ret = word_of(r, TK_FRAME_RETURN, name);
		if (q->ret < 0) q->ret = via_default ? sh->key[kdef].ret : sh->ret;
		q->source = source_of(r, TK_FRAME_SOURCE, name);
		if (q->source < 0) q->source = via_default ? sh->key[kdef].source : sh->source;
		if (r->uses == THM_USES_LABELS && !strcmp(name, "ARCADE") && shf_source_pic(q->source, 0) == SHF_PIC_SHOT)
			r->uses = THM_USES_LABELS_ARCADE;
		/* Flip's: its own, else _default's with _default's frame, else the defaults (no thickness, a flat edge in the
		 * edge's colour, no mirror, a tenth of the face shown, no recess). */
		const struct shelf_key *dk = via_default ? &sh->key[kdef] : NULL;
		if (q->flip_depth < 0) q->flip_depth = dk && dk->flip_depth >= 0 ? dk->flip_depth : 0;
		if (q->flip_edge < 0) q->flip_edge = dk && dk->flip_edge >= 0 ? dk->flip_edge : SHF_EDGE_FLAT;
		if (q->flip_colour < 0) q->flip_colour = dk && dk->flip_colour >= 0 ? dk->flip_colour : SHF_SIDES_EDGE;
		if (q->flip_mirror < 0) q->flip_mirror = dk && dk->flip_mirror >= 0 ? dk->flip_mirror : 0;
		if (q->flip_shown < 0) q->flip_shown = dk && dk->flip_shown >= 0 ? dk->flip_shown : SHF_FLIP_SHOWN_DEFAULT;
		if (q->recess[0] < 0 && dk && dk->recess[0] >= 0) memcpy(q->recess, dk->recess, sizeof q->recess);
		if (dk && dk->nprofile) {
			q->nprofile = dk->nprofile;
			memcpy(q->profile, dk->profile, sizeof q->profile);
		}
		for (int i = 0; i < q->nprofile; i++) /* a key of _default's frame with a thickness of its own */
			if (q->flip_depth < q->profile[2 * i + 1]) q->flip_depth = q->profile[2 * i + 1];
		if (q->radius < 0 && via_default) q->radius = sh->key[kdef].radius;
		if (q->radius >= 0 && q->frame_k >= 0) { /* in the frame picture's pixels: at most half the cover rectangle */
			const struct shelf_key *f = &sh->key[q->frame_k];
			const int lim = (f->cw < f->ch ? f->cw : f->ch) / 2;
			if (q->radius > lim) {
				tk_key(TK_FRAME_LABEL_RADIUS, name, key, sizeof key);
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
	/* Systems with no frame, shape or natural fit and none from _default (its frame is theirs). */
	char bare[600] = "";
	int nbare = 0;
	for (int k = 0; k < r->nsys; k++) {
		const struct shelf_key *q = &sh->key[k];
		if (q->frame_k >= 0 || q->frame || q->shape_w || q->fit == SHF_FIT_NATURAL) continue;
		size_t at = strlen(bare);
		snprintf(bare + at, sizeof bare - at, "%s%s", nbare++ ? " " : "", r->sys[k]);
	}
	if (nbare) {
		if (r->o->strict) refuse(r, R_OTHER, "Shelf: no frame or shape for: %s", bare);
		else warn(r, 0, "Shelf: no frame or shape for: %s (bare covers)", bare);
	}
}

/* A Shelf length at w x h within the row's least..8192 px, else its default: a share of the row's side, or a negative
 * default as it is (SHF_AUTO). A warning when given out of range. */
static int32_t shelf_len(struct run *r, int w, int h, int id)
{
	const struct tk_row *k = &tk_rows[id];
	const int32_t def = k->def < 0 ? k->def : of(k->def, k->axis ? h : w);
	int32_t v = length_at(r, w, h, id, NULL);
	if (v == NO_VALUE) return def;
	if (v < k->lo || v > 8192) {
		char what[64];
		snprintf(what, sizeof what, "a length of %d..8192 px", k->lo);
		bad_value(r, size_key(r, w, h, k->key), what);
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

/* q's frame with its sides in colour i over it. 0, or -1 (no memory). */
static int coloured_frame(const struct shelf_key *q, int i, struct tc_img *out)
{
	struct tc_img side;
	if (tc_img_copy(q->sides, &side)) return -1;
	if (tc_img_copy(q->frame, out)) {
		tc_img_free(&side);
		return -1;
	}
	tint_overlay(&side, q->colours[i]);
	for (size_t p = 0; p < (size_t)out->w * out->h; p++) {
		const uint32_t s = side.px[p], d = out->px[p], through = 255 - (s >> 24);
		uint32_t o = 0;
		for (int sh = 0; sh < 32; sh += 8) o |= ((s >> sh & 255) + ((d >> sh & 255) * through + 127) / 255) << sh;
		out->px[p] = o;
	}
	tc_img_free(&side);
	return 0;
}

/* q's upright picture as it stands in its frame scaled to fw x fh, cut to the pixels drawn: its place *x, *y. 0 (out
 * empty: nothing of it is left), or -1 (no memory). */
static int upright_at(const struct shelf_key *q, int fw, int fh, int nearest, struct tc_img *out, int *x, int *y)
{
	struct tc_img whole, scaled;
	memset(out, 0, sizeof *out);
	if (tc_img_alloc(&whole, q->frame->w, q->frame->h)) return -1;
	memset(whole.px, 0, (size_t)whole.w * whole.h * 4);
	for (int r = 0; r < q->upright->h; r++)
		memcpy(whole.px + (size_t)(q->uy + r) * whole.w + q->ux, q->upright->px + (size_t)r * q->upright->w, (size_t)q->upright->w * 4);
	int rc = tc_img_scale(&whole, 0, 0, whole.w, whole.h, fw, fh, nearest, &scaled);
	tc_img_free(&whole);
	if (rc) return -1;
	int x0 = fw, y0 = fh, x1 = 0, y1 = 0;
	for (int r = 0; r < fh; r++)
		for (int c = 0; c < fw; c++)
			if (scaled.px[(size_t)r * fw + c] >> 24) {
				if (c < x0) x0 = c;
				if (c >= x1) x1 = c + 1;
				if (r < y0) y0 = r;
				y1 = r + 1;
			}
	*x = x0, *y = y0;
	if (x1 > x0) rc = tc_img_scale(&scaled, x0, y0, x1 - x0, y1 - y0, x1 - x0, y1 - y0, 1, out);
	tc_img_free(&scaled);
	return rc;
}

/* A slot strip's columns with any pixel not clear, scaled to the screen's width w, added to x0..x1. */
static void slot_columns(const struct tc_img *img, int w, int *x0, int *x1)
{
	if (!img) return;
	int a = img->w, b = -1;
	for (int y = 0; y < img->h; y++)
		for (int x = 0; x < img->w; x++)
			if (img->px[(size_t)y * img->w + x] >> 24) {
				if (x < a) a = x;
				if (x > b) b = x;
			}
	if (b < 0) return;
	const int l = (int)((int64_t)a * w / img->w), r = (int)(((int64_t)(b + 1) * w + img->w - 1) / img->w);
	if (l < *x0) *x0 = l;
	if (r > *x1) *x1 = r;
}

/* The Shelf at one size: its values and entries into sv, the layout check at both text sizes, then its pictures into
 * the pack. 0; 1 refused (s->why); -1 no memory. */
static int shelf_size(struct run *r, struct sized *s, struct shf_values *sv)
{
	const struct shelf *sh = &r->shelf;
	const int w = s->w, h = s->h;
	int32_t *v = sv->v;
	memset(sv, 0, sizeof *sv);
	v[SHF_FRAME_W] = shelf_len(r, w, h, TK_SHELF_FRAME_W);
	v[SHF_COVER_W] = shelf_len(r, w, h, TK_SHELF_COVER_W);
	v[SHF_COVER_H] = shelf_len(r, w, h, TK_SHELF_COVER_H);
	v[SHF_GAP] = shelf_len(r, w, h, TK_SHELF_GAP);
	v[SHF_Y] = shelf_len(r, w, h, TK_SHELF_Y);
	v[SHF_LAUNCH_DISTANCE] = shelf_len(r, w, h, TK_SHELF_LAUNCH_DISTANCE);
	{ /* shelf.slot.y: a length, or "bottom" (on the footer at each text size) */
		struct ent *se = size_key(r, w, h, KEY(SHELF_SLOT_Y));
		v[SHF_SLOT_Y] = se && !se->warned && !strcmp(se->val, "bottom") ? SHF_SLOT_BOTTOM : shelf_len(r, w, h, TK_SHELF_SLOT_Y);
	}
	/* shelf.frame.h: with it, each frame fits the box frame.w x frame.h (its shape kept); else frame.w wide. */
	const int32_t box_h = shelf_len(r, w, h, TK_SHELF_FRAME_H);
	/* shelf.cover.radius: px at the selected size, for every entry without frame.<SYS>.label.radius. */
	const int32_t cover_radius = shelf_len(r, w, h, TK_SHELF_COVER_RADIUS);
	v[SHF_FIT] = sh->fit;
	v[SHF_ANCHOR] = sh->anchor;
	v[SHF_MAX_ASPECT] = sh->max_aspect;
	v[SHF_BORDER] = sh->border;
	v[SHF_SIDE_SCALE] = sh->side_scale;
	v[SHF_SIDE_OPACITY] = sh->side_opacity;
	v[SHF_LEDGE] = sh->ledge;
	v[SHF_MARKER] = sh->marker;
	/* The lines under the carts: the name and the place where shown and not placed. */
	v[SHF_NAME] = s->t.v[THM_IV(TI_GAMES_NAME, TIV_VISIBLE)] && !s->t.v[THM_IV(TI_GAMES_NAME, TIV_PLACED)];
	v[SHF_POSITION] = s->t.v[THM_IV(TI_GAMES_PLACE, TIV_VISIBLE)] && !s->t.v[THM_IV(TI_GAMES_PLACE, TIV_PLACED)];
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
	static const char *const slot_keys[3] = { KEY(SHELF_SLOT_BACK), KEY(SHELF_SLOT_FRONT), KEY(SHELF_SLOT_PLUGGED) };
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
	s->slot_x0 = w, s->slot_x1 = 0;
	for (int i = 0; i < 3; i++) slot_columns(slot[i], w, &s->slot_x0, &s->slot_x1);
	for (int k = 0; k < sh->nkeys; k++) /* the systems' own strips count for the strip's height and width too */
		for (int i = 0; i < 2; i++)
			if (sh->key[k].slot[i]) {
				const int kh = (int)sc(sh->key[k].slot[i]->h, w, sh->key[k].slot[i]->w);
				if (kh > v[SHF_SLOT_H]) v[SHF_SLOT_H] = kh;
				slot_columns(sh->key[k].slot[i], w, &s->slot_x0, &s->slot_x1);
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
			const struct shelf_key *f = &sh->key[q->frame_k];
			x[SHF_E_COLOURS] = f->ncolours;
			for (int i = 0; i < f->ncolours; i++) x[SHF_E_COLOUR + i] = (int32_t)f->colours[i];
			x[SHF_E_PROFILE] = q->nprofile;
			memcpy(&x[SHF_E_PROFILE_AT], q->profile, (size_t)q->nprofile * 2 * sizeof *q->profile);
		}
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
			if (q->fit == SHF_FIT_NATURAL) ww = of(sh->max_aspect, (int)wh);
			else if (q->shape_w) ww = sc(wh, q->shape_w, q->shape_h);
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
		s->reason = R_LAYOUT;
		snprintf(s->why, sizeof s->why, "Shelf: the selected cart of %s leaves no room for a side cart", wide);
		return 1;
	}
	const int base = w >= 960 && h >= 720;
	for (int large = 0; large < 2; large++) {
		const struct shf_bars *b = &shf_bars_at_step[base + large > 2 ? 2 : base + large];
		struct shf_geo g;
		shf_place(sv, w, h, b->title_h, h - b->foot_h, b->line_h, tall, &g);
		if (g.cart_y < b->title_h) why = "the carts reach the title bar";
		else if (g.bottom > h - b->foot_h) why = v[SHF_NAME] || v[SHF_POSITION] ? "the name and place reach the footer" : "the carts reach the footer";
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
			s->reason = R_LAYOUT;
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
		for (int z = 0; z < 1 && q->frame && !q->ncolours; z++) {
			snprintf(name, sizeof name, THM_ITEM_FRAME, sv->ent[k].key, zname[z]);
			if (shelf_img(s, name, q->frame, x[SHF_E_FRAME_W + z], x[SHF_E_FRAME_H + z], sh->nearest)) goto done;
			s->decoded += side_frame;
		}
		for (int i = 0; i < q->ncolours; i++) { /* a whole frame a colour, the first in the plain one's place */
			struct tc_img img;
			shf_frame_item(&sv->ent[k], i, SHF_SIZE_SEL, name, sizeof name);
			if (coloured_frame(q, i, &img)) goto done;
			const int bad = shelf_img(s, name, &img, x[SHF_E_FRAME_W], x[SHF_E_FRAME_H], sh->nearest);
			tc_img_free(&img);
			if (bad) goto done;
			s->decoded += side_frame;
		}
		for (int z = 0; z < 2 && q->upright; z++) {
			struct tc_img img;
			int ux, uy;
			if (upright_at(q, x[SHF_E_FRAME_W + z], x[SHF_E_FRAME_H + z], sh->nearest, &img, &ux, &uy)) goto done;
			if (!img.px) { /* too small to be seen at a size: none at either */
				for (int j = 0; j < sh->nkeys; j++)
					if (sh->key[j].frame_k == k) sv->ent[j].e[SHF_E_FLAGS] &= ~SHF_UPRIGHT;
				break;
			}
			for (int j = 0; j < sh->nkeys; j++) {
				if (sh->key[j].frame_k != k) continue;
				int32_t *e = sv->ent[j].e;
				e[SHF_E_FLAGS] |= SHF_UPRIGHT;
				e[SHF_E_UPRIGHT_X + z] = ux, e[SHF_E_UPRIGHT_Y + z] = uy;
				e[SHF_E_UPRIGHT_W + z] = img.w, e[SHF_E_UPRIGHT_H + z] = img.h;
			}
			snprintf(name, sizeof name, THM_ITEM_UPRIGHT, sv->ent[k].key, zname[z]);
			const int bad = add_img(s, name, &img);
			tc_img_free(&img);
			if (bad) goto done;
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

/* ---------------------------------------------------------------------------- per-system backgrounds --- */

/* ES-DE's theme name of a system (keys.h TK_SYSTEM_THEMES), or NULL. */
static const char *system_theme(const char *key)
{
	static const struct { const char *key, *theme; } THEMES[] = {
#define TK_THEME_ROW(k, t) { k, t },
		TK_SYSTEM_THEMES(TK_THEME_ROW)
#undef TK_THEME_ROW
	};
	for (size_t i = 0; i < sizeof THEMES / sizeof THEMES[0]; i++)
		if (!strcmp(THEMES[i].key, key)) return THEMES[i].theme;
	return NULL;
}

/* A path pattern with ${system}, ${system.theme} and ${size} replaced for system sys at w x h, into out. 0, or -1 (a
 * ${...} not one of those, or too long). */
static int expand(const char *pat, const char *sys, int w, int h, char *out, size_t len)
{
	size_t o = 0;
	for (const char *p = pat; *p;) {
		char val[32];
		const char *v = NULL;
		if (p[0] == '$' && p[1] == '{') {
			const char *e = strchr(p, '}');
			if (!e) return -1;
			const size_t n = (size_t)(e - p - 2);
			if (n == 6 && !strncmp(p + 2, "system", 6)) v = sys;
			else if (n == 12 && !strncmp(p + 2, "system.theme", 12)) v = system_theme(sys);
			else if (n == 4 && !strncmp(p + 2, "size", 4)) snprintf(val, sizeof val, "%dx%d", w, h), v = val;
			if (!v) return -1;
			p = e + 1;
		} else {
			if (o + 1 >= len) return -1;
			out[o++] = *p++;
			continue;
		}
		const size_t n = strlen(v);
		if (o + n >= len) return -1;
		memcpy(out + o, v, n);
		o += n;
	}
	out[o] = 0;
	return 0;
}

/* The file rel names in the theme's folder, into out: its folder's entry of that name, else the first in byte order of
 * that name in another case (a card ignores case, a computer's preview may not; the folder read either way, so every
 * computer finds the same name). 0, or -1 when there is none: then rel goes into the stamp as missing, so adding it
 * later makes the build stale. */
static int find_any_case(struct run *r, const char *rel, char *out, size_t len)
{
	char path[1200], best[256] = "";
	const char *slash = strrchr(rel, '/'), *base = slash ? slash + 1 : rel;
	snprintf(path, sizeof path, "%s/%.*s", r->src, slash ? (int)(slash - rel) : 0, rel);
	DIR *d = opendir(path);
	int exact = 0;
	for (struct dirent *de; d && !exact && (de = readdir(d)) != NULL;) {
		if (strcasecmp(de->d_name, base) || strlen(de->d_name) >= sizeof best) continue;
		exact = !strcmp(de->d_name, base);
		if (exact || !best[0] || strcmp(de->d_name, best) < 0) snprintf(best, sizeof best, "%s", de->d_name);
	}
	if (d) closedir(d);
	if (!best[0] || (size_t)snprintf(out, len, "%.*s%s", slash ? (int)(slash - rel + 1) : 0, rel, best) >= len) {
		note_missing(r, rel);
		return -1;
	}
	return 0;
}

/* Entry sys's picture at w x h: its own key's (own, a pattern row of keys.h with sys for its placeholder), else the
 * pattern key's (pattern; -1 none) expanded for sys, decoded; NULL for none. *rel: the file found. *missing: the
 * pattern's file is not there (a missing own picture is the usual warning, and the pattern is tried). */
static const struct tc_img *sys_picture(struct run *r, int w, int h, int own, int pattern, const char *sys, char *rel, size_t rlen,
                                        int *missing)
{
	char key[64], x[256];
	*missing = 0;
	struct ent *e = size_key(r, w, h, tk_key(own, sys, key, sizeof key));
	if (e && !e->warned) {
		const struct tc_img *p = picture(r, e->val, e->line, e->key);
		if (p) {
			snprintf(rel, rlen, "%s", e->val);
			return p;
		}
	}
	e = pattern >= 0 ? size_key(r, w, h, tk_rows[pattern].key) : NULL;
	if (!e || e->warned) return NULL;
	if (expand(e->val, sys, w, h, x, sizeof x)) {
		bad_value(r, e, "only ${system}, ${system.theme} and ${size} are replaced");
		return NULL;
	}
	if (path_ok(x)) {
		bad_value(r, e, "not a path inside the theme's folder");
		return NULL;
	}
	if (find_any_case(r, x, rel, rlen)) {
		*missing = 1;
		return NULL;
	}
	return picture(r, rel, e->line, e->key);
}

/* One size's per-system backgrounds, resolved: the table (bg/systems) and its pictures' files and decoded sources. */
struct bgsys {
	struct tbg t;
	char rel[TBG_MAX_PICS][256];
	const struct tc_img *src[TBG_MAX_PICS];
	int games[TBG_MAX_PICS], home[TBG_MAX_PICS]; /* picture n - 1 is drawn on a game list, on the home */
	char last_missing[2][700];                   /* the last coverage warnings' lists (background.system, home.) */
	int said[2];                                 /* coverage warnings given */
	int full;                                    /* the table was full: warned */
};

/* The picture's number for a file (1..), a new one for a new file; 0 when the table is full (a warning, once). */
static int bgsys_pic(struct run *r, struct bgsys *b, const char *rel, const struct tc_img *src)
{
	for (int i = 0; i < b->t.npics; i++)
		if (!strcmp(b->rel[i], rel)) return i + 1;
	if (b->t.npics == TBG_MAX_PICS) {
		if (!b->full++) warn(r, 0, "more than %d per-system background pictures (the rest are not used)", TBG_MAX_PICS);
		return 0;
	}
	snprintf(b->rel[b->t.npics], sizeof b->rel[0], "%s", rel);
	b->src[b->t.npics] = src;
	return ++b->t.npics;
}

/* Every home entry's pictures at w x h (the home's only on the artwork and row views, as home.background.picture),
 * entries that name the same file sharing one; the systems a pattern found no file for are listed in a warning (once
 * for each list), or refused with --strict. */
static void bgsys_resolve(struct run *r, int w, int h, int homes, struct bgsys *b)
{
	char missing[2][700] = { "", "" };
	b->t.n = b->t.npics = 0;
	b->t.change = word_of(r, TK_BACKGROUND_CHANGE, NULL);
	for (int k = 0; k <= r->nsys; k++) {
		const char *sys = k < r->nsys ? r->sys[k] : THM_SETTINGS_KEY;
		char rel[256];
		int miss, games = 0, home = 0;
		const struct tc_img *src;
		if (k < r->nsys) {
			src = sys_picture(r, w, h, TK_BACKGROUND_PICTURE_SYSTEM, TK_BACKGROUND_SYSTEM, sys, rel, sizeof rel, &miss);
			if (src) games = bgsys_pic(r, b, rel, src);
			else if (miss) snprintf(missing[0] + strlen(missing[0]), sizeof missing[0] - strlen(missing[0]), "%s%s", missing[0][0] ? ", " : "", sys);
		}
		if (homes) {
			src = sys_picture(r, w, h, TK_HOME_BACKGROUND_PICTURE_ENTRY, k < r->nsys ? TK_HOME_BACKGROUND_SYSTEM : -1, sys, rel, sizeof rel, &miss);
			if (src) home = bgsys_pic(r, b, rel, src);
			else if (miss) snprintf(missing[1] + strlen(missing[1]), sizeof missing[1] - strlen(missing[1]), "%s%s", missing[1][0] ? ", " : "", sys);
		}
		if (games) b->games[games - 1] = 1;
		if (home) b->home[home - 1] = 1;
		if (!games && !home) continue;
		struct tbg_entry *e = &b->t.e[b->t.n++];
		memset(e, 0, sizeof *e);
		snprintf(e->key, sizeof e->key, "%s", sys);
		e->games = (uint16_t)games;
		e->home = (uint16_t)home;
	}
	static const char *const what[2] = { "the theme's background is used", "the game list's background is used" };
	for (int g = 0; g < 2; g++) { /* the size named when an earlier size's list was another */
		if (!missing[g][0] || !strcmp(missing[g], b->last_missing[g])) continue;
		char at[24] = "";
		if (b->said[g]++) snprintf(at, sizeof at, " at %dx%d", w, h);
		memcpy(b->last_missing[g], missing[g], sizeof b->last_missing[g]);
		const char *key = g ? KEY(HOME_BACKGROUND_SYSTEM) : KEY(BACKGROUND_SYSTEM);
		if (r->o->strict) refuse(r, R_OTHER, "%s%s: no picture for: %s", key, at, missing[g]);
		else warn(r, 0, "%s%s: no picture for: %s (%s)", key, at, missing[g], what[g]);
	}
}

/* The per-system pictures into the pack, each made as the background picture is (the screen's size, opaque, dimmed);
 * a game list's picture read whole with every text colour (readability). The decoded size counts what the menu holds
 * at once: TBG_HELD pictures at most, and on the artwork and row views a buffer for an interrupted fade. 0, or -1. */
static int bgsys_items(struct run *r, struct sized *s, struct bgsys *b, int homes)
{
	for (int i = 0; i < b->t.npics && !r->refused; i++) {
		const struct tc_img *src = b->src[i];
		struct tc_img img;
		char name[TP_NAME];
		const int exact = src->w == s->w && src->h == s->h;
		if (exact ? tc_img_copy(src, &img) : place(src, s->w, s->h, 1, r->bg_nearest, 255, &img)) return -1;
		tc_img_flatten(&img, r->roles.background, r->bg_dim);
		if (b->games[i]) {
			static const int roles[] = { PR_TEXT, PR_TEXT_DIM, PR_HINT_KEY, PR_WARNING, PR_TITLE_TEXT };
			char what[300];
			snprintf(what, sizeof what, "%s at %dx%d", b->rel[i], s->w, s->h);
			picture_reads(r, &img, 0, 0, img.w, img.h, 0, 0, roles, 5, what);
			items_read_on(r, &img, what);
		}
		size_t len;
		uint8_t *z = tc_img_encode(&img, &len);
		const uint64_t px = (uint64_t)img.w * img.h;
		tc_img_free(&img);
		snprintf(name, sizeof name, TBG_ITEM_PIC, i + 1);
		if (add_item(s, name, z, len, 0)) return -1;
		made(s, name, px);
	}
	const size_t screen = (size_t)s->w * (size_t)s->h * 4;
	if (b->t.npics) s->decoded += screen * (size_t)(b->t.npics < TBG_HELD ? b->t.npics : TBG_HELD) + (homes ? screen : 0);
	return 0;
}

/* ---- the text items at one size ---- */

/* A length as written: "52px" (*px 1, *v pixels) or a decimal up to 8 (*px 0, *v millionths of its side). 0, or -1. */
static int length_word(const char *w, int *px, int64_t *v)
{
	size_t n = strlen(w);
	int whole;
	if (n > 2 && !strcmp(w + n - 2, "px")) {
		char num[32];
		snprintf(num, sizeof num, "%.*s", (int)(n - 2), w);
		if (whole_number(num, 0, 8192, &whole)) return -1;
		*px = 1;
		*v = whole;
		return 0;
	}
	*px = 0;
	return dec(w, 8000000, v);
}

/* A length along a side of n px, from top (an area's offset). */
static int length_px(int px, int64_t v, int n, int top) { return top + (px ? (int)v : of(v, n)); }

/* An item's per-size key of two lengths ("x y": x of the width, y of h): *x, *y in px (y from 0, or the share of h).
 * 1 given, 0 not, -1 bad (a warning). ypx, ym: y as written, for an area of another height. */
static int two_lengths(struct run *r, int w, int h, int id, int item, int *x, int *y, int *ypx, int64_t *ym)
{
	char key[64], a[40], b[40];
	struct ent *e = size_key(r, w, h, tk_key(id, thm_item_names[item], key, sizeof key));
	if (!e || e->warned) return 0;
	int apx, bpx;
	int64_t av, bv;
	if (two_words(e->val, a, b, sizeof a) || length_word(a, &apx, &av) || length_word(b, &bpx, &bv)) {
		bad_value(r, e, tk_rows[id].what);
		return -1;
	}
	*x = length_px(apx, av, w, 0);
	*y = length_px(bpx, bv, h, 0);
	if (ypx) *ypx = bpx;
	if (ym) *ym = bv;
	return 1;
}

/* Every text item's values at s's size: visible; placed at its pos (the view's own place on artwork and row, else
 * none: the title bar's, the Shelf's lines); colour, bar, pad. */
static void items_at(struct run *r, struct sized *s)
{
	struct pp_thm *t = &s->t;
	const int w = s->w, h = s->h, base = w >= 960 && h >= 720;
	const int own_home = r->view_home == HV_ARTWORK || r->view_home == HV_ROW;
	for (int i = 0; i < TI_COUNT; i++) {
		int32_t *v = &t->v[THM_IV(i, 0)];
		const struct titem *it = &r->item[i];
		const char *name = thm_item_names[i];
		char key[64];
		const int games = i >= TI_GAMES_NAME;
		v[TIV_VISIBLE] = !(games && r->view_games == GV_LIST_PREVIEW && (i == TI_GAMES_NAME || i == TI_GAMES_PLACE));
		struct ent *e = size_key(r, w, h, tk_key(TK_ITEM_VISIBLE, name, key, sizeof key));
		if (e && !e->warned) {
			if (!strcmp(e->val, "on")) v[TIV_VISIBLE] = 1;
			else if (!strcmp(e->val, "off")) v[TIV_VISIBLE] = 0;
			else bad_value(r, e, "on or off");
		}
		v[TIV_COLOUR] = it->colour;
		v[TIV_BAR] = it->bar;
		/* Where it may have a place: the home's items its view draws (list and grid: the clock and the status, out of
		 * the title bar), every game list's. */
		const int movable = games || (own_home ? view_draws(r, i) : i == TI_HOME_CLOCK || i == TI_HOME_STATUS);
		int x, y, ypx = 0;
		int64_t ym = 0;
		const int given = movable ? two_lengths(r, w, h, TK_ITEM_POS, i, &x, &y, &ypx, &ym) : 0;
		if (given == 1) {
			v[TIV_PLACED] = 1;
			v[TIV_X] = x;
			v[TIV_OX] = it->ox;
			v[TIV_OY] = it->oy;
			v[TIV_ALIGN] = it->align;
			int px = 0, py = 0;
			if (two_lengths(r, w, h, TK_ITEM_PAD, i, &px, &py, NULL, NULL) == 1) v[TIV_PAD_X] = px, v[TIV_PAD_Y] = py;
			e = size_key(r, w, h, tk_key(TK_ITEM_SIZE, name, key, sizeof key));
			if (e && !e->warned) { /* "w" or "w 0" */
				char a[40], b[40];
				int wpx;
				int64_t wv;
				if (two_words(e->val, a, b, sizeof a)) snprintf(a, sizeof a, "%.39s", e->val), b[0] = 0;
				if ((b[0] && strcmp(b, "0") && strcmp(b, "0px")) || length_word(a, &wpx, &wv)) bad_value(r, e, tk_rows[TK_ITEM_SIZE].what);
				else v[TIV_W] = length_px(wpx, wv, w, 0);
			}
			/* y: of the screen, or of the content between the bars at each text size (the home's own views: the screen) */
			for (int large = 0; large < 2; large++) {
				int top = 0, bottom = h;
				if (it->area == THM_AREA_CONTENT && !(own_home && !games)) {
					const struct shf_bars *b = &shf_bars_at_step[base + large > 2 ? 2 : base + large];
					top = b->title_h;
					bottom = h - b->foot_h;
				}
				v[large ? TIV_Y_LARGE : TIV_Y] = length_px(ypx, ym, bottom - top, top);
			}
			continue;
		}
		int32_t p[7];
		if (own_home && !games && view_draws(r, i) && view_place(r->view_home, i, p)) { /* the view's own place */
			v[TIV_PLACED] = 1;
			v[TIV_X] = of(p[0], w);
			v[TIV_OX] = p[2];
			v[TIV_OY] = p[3];
			v[TIV_W] = of(p[4], w);
			v[TIV_PAD_X] = of(p[5], w);
			v[TIV_PAD_Y] = of(p[6], h);
			/* the info line's place is its text's top: its box starts its pad above */
			v[TIV_Y] = v[TIV_Y_LARGE] = of(p[1], h) - (i == TI_HOME_INFO ? v[TIV_PAD_Y] : 0);
		}
	}
}

/* List + preview's parts at s's size (themev2.h THM_LP_*): each shown or not, and placed (its box, millionths of the
 * preview) or the view's own; the stars' alignment and the colours. */
static void preview_at(struct run *r, struct sized *s)
{
	static const struct { int visible, box, value; } parts[] = {
		{ TK_GAMES_ART_VISIBLE, TK_GAMES_ART_BOX, THM_LP_ART_VISIBLE },
		{ TK_GAMES_RATING_VISIBLE, TK_GAMES_RATING_BOX, THM_LP_RATING_VISIBLE },
		{ TK_GAMES_SYNOPSIS_VISIBLE, TK_GAMES_SYNOPSIS_BOX, THM_LP_SYNOPSIS_VISIBLE },
	};
	int32_t *v = s->t.v;
	for (unsigned i = 0; i < sizeof parts / sizeof parts[0]; i++) {
		int32_t *p = &v[parts[i].value]; /* visible, placed, x, y, w, h */
		p[0] = 1;
		struct ent *e = size_key(r, s->w, s->h, tk_rows[parts[i].visible].key);
		if (e && !e->warned) {
			if (!strcmp(e->val, "on")) p[0] = 1;
			else if (!strcmp(e->val, "off")) p[0] = 0;
			else bad_value(r, e, "on or off");
		}
		e = size_key(r, s->w, s->h, tk_rows[parts[i].box].key);
		if (!e || e->warned) continue;
		char a[4][40];
		int64_t b[4];
		int ok = sscanf(e->val, "%39s %39s %39s %39s", a[0], a[1], a[2], a[3]) == 4 && strspn(e->val, " .0123456789") == strlen(e->val);
		for (int k = 0; k < 4 && ok; k++) ok = !dec(a[k], THM_MILLION, &b[k]);
		if (!ok || b[2] == 0 || b[3] == 0 || b[0] + b[2] > THM_MILLION || b[1] + b[3] > THM_MILLION) {
			bad_value(r, e, TK_BOX_WHAT);
			continue;
		}
		p[1] = 1;
		for (int k = 0; k < 4; k++) p[2 + k] = (int32_t)b[k];
	}
	v[THM_LP_RATING_ALIGN] = r->lp_align;
	v[THM_LP_RATING_COLOUR] = r->lp_rating_colour;
	v[THM_LP_RATING_COLOUR_EMPTY] = r->lp_rating_empty;
	v[THM_LP_SYNOPSIS_COLOUR] = r->lp_synopsis_colour;
	v[THM_LP_SYNOPSIS_SIZE] = r->lp_text_size;
	v[THM_LP_YEAR_COLOUR] = r->lp_year_colour;
	v[THM_LP_YEAR_VISIBLE] = 1;
	struct ent *e = size_key(r, s->w, s->h, tk_rows[TK_GAMES_YEAR_VISIBLE].key);
	if (e && !e->warned) {
		if (!strcmp(e->val, "on")) v[THM_LP_YEAR_VISIBLE] = 1;
		else if (!strcmp(e->val, "off")) v[THM_LP_YEAR_VISIBLE] = 0;
		else bad_value(r, e, "on or off");
	}
}

/* The roles' fonts at a text size into L: each role's atlas at its size (with the Chinese one for its wide characters),
 * the menu's own font as cells cw x lh where it has no face. mine: the atlases given wide ones (role_fonts_done). */
static void role_fonts(struct run *r, struct sized *s, struct fcache *fc, int *nfc, int large, int cw, int lh, struct lfonts *L,
                       struct tc_font **mine)
{
	const struct pp_thm *t = &s->t;
	memset(L, 0, sizeof *L);
	tc_font_cells(&L->cells, cw, lh);
	for (int tr = 0; tr < TR_COUNT; tr++) {
		const int slot = t->v[THM_FONT_FACE + tr], px = t->v[(large ? THM_FONT_PX_LARGE : THM_FONT_PX) + tr];
		const struct face *f = NULL;
		for (int q = 0; q < r->nfaces && slot; q++)
			if (r->face[q].slot == slot) f = &r->face[q];
		mine[tr] = f ? atlas(r, s, fc, nfc, 48, f, px) : NULL;
		if (mine[tr] && r->cjk) mine[tr]->wide = atlas(r, s, fc, nfc, 48, NULL, px);
		L->f[tr] = mine[tr] ? mine[tr] : &L->cells;
	}
}

static void role_fonts_done(struct tc_font **mine)
{
	for (int tr = 0; tr < TR_COUNT; tr++)
		if (mine[tr]) mine[tr]->wide = NULL;
}

static int games_of(int item) { return item >= TI_GAMES_NAME; }

/* A clock or status still in the title bar: shown and not placed. */
static int in_bar(const struct pp_thm *t, int item) { return t->v[THM_IV(item, TIV_VISIBLE)] && !t->v[THM_IV(item, TIV_PLACED)]; }

/* The game lists' placed items, and the list and grid homes' placed clock and status, at both text sizes in every
 * language: on the screen; in the title bar only right of the title's room (what the title bar's clock and status take
 * from it today, so that every title still fits) and with the clock and status out of it; clear of the footer's hints, and with filled bars, inside a bar or
 * clear of it; clear of the view's own parts (List + preview's rows and art
 * pane and the list and grid homes' entries fill the room between the bars; the Shelf's carts, ledge, lines under
 * them and the slot's drawn part; Flip's carts, as tall as the Shelf's, centred between the title bar and the lines or the slot); clear
 * of each other. A games.name
 * without a size is a band across the screen (a long name may be that wide). 0, or 1 refused (s->why). */
static int items_check(struct run *r, struct sized *s, struct fcache *fc, int *nfc)
{
	const struct pp_thm *t = &s->t;
	const int w = s->w, h = s->h, base = w >= 960 && h >= 720, list_home = r->view_home == HV_LIST || r->view_home == HV_GRID;
	int any = 0;
	for (int i = 0; i < TI_COUNT; i++) any |= t->v[THM_IV(i, TIV_PLACED)] && (i >= TI_GAMES_NAME || list_home);
	if (!any) return 0;
	for (int large = 0; large < 2; large++) {
		const struct shf_bars *b = &shf_bars_at_step[base + large > 2 ? 2 : base + large];
		const int top = b->title_h, bottom = h - b->foot_h, cw = b->line_h / 2, margin = 16, scale = (b->title_h + 24) / 48;
		/* The title's room: what the title bar's clock and status take from it (ui.c title_room: "100%", the battery,
		 * the widest clock, the Wi-Fi and Bluetooth icons' room) stays theirs, for an item placed there instead. */
		int clock_cols = 8;
		for (int li = 0; li < r->nlangs; li++)
			for (int k = 0; k < r->lang[li].nclocks; k++)
				if (tc_utf8_cols(r->lang[li].clock[k]) > clock_cols) clock_cols = tc_utf8_cols(r->lang[li].clock[k]);
		const int title_right = w - margin - (4 + clock_cols + 4) * cw - 49 * scale;
		struct lfonts L;
		struct tc_font *mine[TR_COUNT];
		role_fonts(r, s, fc, nfc, large, cw, b->line_h, &L, mine);
		/* The game lists' parts (top, bottom, left, right): the Shelf's and Flip's carts and the lines across the screen,
		 * the slot only where it is drawn. */
		int bands[6][4], nb = 0;
		const char *band_name[6];
		if (r->view_games == GV_SHELF) {
			const struct shf_values *sv = &s->shelf;
			int tall = 1;
			for (int k = 0; k < sv->n; k++) {
				const int32_t *x = sv->ent[k].e;
				const int th = sv->ent[k].frame_key[0] ? x[SHF_E_FRAME_H] : x[SHF_E_WIN_H] + 2 * sv->v[SHF_BORDER];
				if (th > tall) tall = th;
			}
			struct shf_geo g;
			shf_place(sv, w, h, top, bottom, b->line_h, tall, &g);
			const int ledge = sv->v[SHF_LEDGE] == SHF_LEDGE_LINE || sv->v[SHF_MARKER] == SHF_MARKER_BAR ? SHF_LEDGE_PX : 0;
			for (int q = 0; q < 6; q++) bands[q][2] = 0, bands[q][3] = w;
			bands[nb][0] = g.cart_y, bands[nb][1] = g.ledge_y + ledge, band_name[nb++] = "the carts";
			if (sv->v[SHF_FLIP]) { /* shelf.c flip_cy: centred between the title bar and the lines, the slot or the footer */
				const int fb = g.name_y >= 0 ? g.name_y : g.place_y >= 0 ? g.place_y : g.slot_y > top ? g.slot_y : bottom;
				bands[nb][0] = (top + fb - tall) / 2, bands[nb][1] = (top + fb + tall + 1) / 2, band_name[nb++] = "Flip's carts";
			}
			if (g.name_y >= 0) bands[nb][0] = g.name_y, bands[nb][1] = g.name_y + b->line_h, band_name[nb++] = "the name under the carts";
			if (g.place_y >= 0) bands[nb][0] = g.place_y, bands[nb][1] = g.place_y + b->line_h, band_name[nb++] = "the place under the carts";
			if (sv->v[SHF_SLOT_H]) {
				bands[nb][0] = g.slot_y, bands[nb][1] = g.slot_y + sv->v[SHF_SLOT_H];
				bands[nb][2] = s->slot_x0, bands[nb][3] = s->slot_x1, band_name[nb++] = "the slot";
			}
		}
		for (int li = 0; li < r->nlangs; li++) {
			const struct lang *lg = &r->lang[li];
			struct thm_box box[TI_COUNT];
			int item[TI_COUNT], n = 0;
			for (int i = 0; i < TI_COUNT; i++) {
				const int games = i >= TI_GAMES_NAME;
				if (!t->v[THM_IV(i, TIV_PLACED)] || !t->v[THM_IV(i, TIV_VISIBLE)] || (!games && !list_home)) continue;
				const int role = TR_ITEM(i), status = i == TI_HOME_STATUS || i == TI_GAMES_STATUS;
				const int joined = t->v[games ? THM_GAMES_STATUS_CLOCK : THM_HOME_STATUS_CLOCK] == THM_CLOCK_JOINED;
				const int gap = t->v[games ? THM_GAMES_STATUS_GAP : THM_HOME_STATUS_GAP];
				if ((i == TI_HOME_CLOCK || i == TI_GAMES_CLOCK) && joined && t->v[THM_IV(i + 1, TIV_PLACED)]) continue;
				int content = 0, lh = LH(role);
				int clock_w = 0; /* the clock, in the status's role when drawn in it */
				for (int k = 0; k < lg->nclocks; k++)
					if (LW(role, lg->clock[k]) > clock_w) clock_w = LW(role, lg->clock[k]);
				for (int k = 0; k < lg->nosd; k++)
					if (LW(role, lg->osd[k]) > clock_w) clock_w = LW(role, lg->osd[k]);
				if (i == TI_GAMES_NAME) content = w; /* without a size: across the screen (below) */
				else if (i == TI_GAMES_PLACE) content = LW(role, "9999/9999");
				else if (!status) content = clock_w;
				else {
					content = LW(role, THM_STATUS_TEXT) + gap + THM_STATUS_ICONS_W * scale + (joined ? clock_w + gap : 0);
					if (lh < THM_STATUS_ICONS_H * scale) lh = THM_STATUS_ICONS_H * scale;
				}
				thm_place(t, i, large, content, lh, &box[n]);
				if (i == TI_GAMES_NAME && !t->v[THM_IV(i, TIV_W)]) box[n].x = 0, box[n].w = w;
				item[n++] = i;
			}
			const char *why = NULL;
			char text[200];
			for (int k = 0; k < n && !why; k++) {
				const struct thm_box *x = &box[k];
				const char *name = thm_item_names[item[k]];
				const int on_foot = x->y + x->h > bottom;
				int hints_w = 0;
				char *const *lines = item[k] >= TI_GAMES_NAME ? lg->ghint : lg->nrhints ? lg->rhint : lg->hint;
				const int nh = item[k] >= TI_GAMES_NAME ? lg->nghints : lg->nrhints ? lg->nrhints : lg->nhints;
				for (int q = 0; q < nh; q++) {
					int c = tc_utf8_cols(lines[q]);
					if (c > hints_w) hints_w = c;
				}
				hints_w = margin + (hints_w * cw < w - 2 * margin ? hints_w * cw : w - 2 * margin);
				if (x->x < 0 || x->y < 0 || x->x + x->w > w || x->y + x->h > h) snprintf(text, sizeof text, "%s is off the screen", name), why = text;
				else if (x->y < top && x->y + x->h > top && (r->bars == THM_BARS_FILLED || x->x < title_right))
					snprintf(text, sizeof text, "%s is half on the title bar", name), why = text;
				else if (x->y < top && x->x < title_right) snprintf(text, sizeof text, "%s reaches the title", name), why = text;
				else if (x->y < top && (in_bar(t, games_of(item[k]) ? TI_GAMES_CLOCK : TI_HOME_CLOCK) ||
				                        in_bar(t, games_of(item[k]) ? TI_GAMES_STATUS : TI_HOME_STATUS)))
					snprintf(text, sizeof text, "%s reaches the title bar's clock and status", name), why = text;
				else if (on_foot && r->bars == THM_BARS_FILLED && x->y < bottom)
					snprintf(text, sizeof text, "%s is half on the footer's bar", name), why = text;
				else if (on_foot && x->x < hints_w) snprintf(text, sizeof text, "%s reaches the footer's hints", name), why = text;
				else if (r->view_games != GV_SHELF || !(item[k] >= TI_GAMES_NAME)) {
					if (x->y < bottom && x->y + x->h > top)
						snprintf(text, sizeof text, "%s reaches the %s", name, item[k] >= TI_GAMES_NAME ? "list" : "systems"), why = text;
				} else {
					for (int q = 0; q < nb && !why; q++)
						if (x->y < bands[q][1] && x->y + x->h > bands[q][0] && x->x < bands[q][3] && x->x + x->w > bands[q][2])
							snprintf(text, sizeof text, "%s reaches %s", name, band_name[q]), why = text;
				}
				for (int j = 0; j < k && !why; j++)
					if (x->x < box[j].x + box[j].w && box[j].x < x->x + x->w && x->y < box[j].y + box[j].h && box[j].y < x->y + x->h)
						snprintf(text, sizeof text, "%s reaches %s", thm_item_names[item[j]], name), why = text;
			}
			if (why) {
				role_fonts_done(mine);
				s->reason = R_LAYOUT;
				snprintf(s->why, sizeof s->why, "%dx%d at Text size %s, language %s: %s", w, h, large ? "Large" : "Normal", lg->code, why);
				return 1;
			}
		}
		role_fonts_done(mine);
	}
	return 0;
}

/* One size: the values, pictures and fonts in pack order, then the layout check. 0 built, -1 refused (s->why). */
/* The progress's plan of a size (struct sized): the picture items build_size makes, in its conditions, each weighed by
 * its pixels: the screen's for the backgrounds; the box's for an icon, a logo and an artwork (which may come out
 * smaller); the Shelf's pictures one share, each its source picture's pixels (the side and the slots the screen's
 * width). Weights only pace the progress: every item made counts its own when it is not in the plan. */
static void plan_items(struct run *r, struct sized *s, const struct bgsys *bs, int rowv, int art)
{
	const int w = s->w, h = s->h;
	const struct pp_thm *t = &s->t;
	const uint64_t screen = (uint64_t)w * h;
	char key[64], name[TP_NAME];
	struct ent *bp = size_key(r, w, h, KEY(BACKGROUND_PICTURE)), *bt = theme_key(r, KEY(BACKGROUND_TILE));
	if (bp && !bp->warned) plan_add(s, THM_ITEM_BG, screen);
	else if (bt && !bt->warned) plan_add(s, THM_ITEM_BG, screen / 16);
	struct ent *hb = size_key(r, w, h, KEY(HOME_BACKGROUND_PICTURE));
	if (hb && !hb->warned && (rowv || art)) plan_add(s, THM_ITEM_HOME_BG, screen);
	for (int i = 0; i < bs->t.npics; i++) {
		snprintf(name, sizeof name, TBG_ITEM_PIC, i + 1);
		plan_add(s, name, screen);
	}
	const char *extra[2] = { THM_DEFAULT_KEY, THM_SETTINGS_KEY };
	for (int k = 0; k < r->nsys + 2 && (art || rowv); k++) {
		const char *sys = k < 2 ? extra[k] : r->sys[k - 2];
		struct ent *e = theme_key(r, tk_key(art ? TK_HOME_ART : TK_ICON, sys, key, sizeof key));
		if (art && e && !e->warned) {
			snprintf(name, sizeof name, THM_ITEM_ART, sys);
			plan_add(s, name, screen);
		}
		e = art ? theme_key(r, tk_key(TK_HOME_LOGO, sys, key, sizeof key)) : e;
		if (art && e && !e->warned && t->v[THM_HOME_LOGO_W] > 0 && t->v[THM_HOME_LOGO_H] > 0) {
			snprintf(name, sizeof name, THM_ITEM_LOGO, sys);
			plan_add(s, name, (uint64_t)t->v[THM_HOME_LOGO_W] * (uint64_t)t->v[THM_HOME_LOGO_H]);
		}
		static const int sizes[2] = { THM_HOME_ICON_SIZE_SELECTED, THM_HOME_ICON_SIZE };
		static const char *const names[2] = { THM_ITEM_ICON_SEL, THM_ITEM_ICON };
		for (int z = 0; rowv && e && !e->warned && z < 2; z++) {
			const int64_t box = t->v[sizes[z]];
			if (box < 1) continue;
			snprintf(name, sizeof name, names[z], sys);
			plan_add(s, name, (uint64_t)(box * box));
		}
	}
	if (r->view_games != GV_SHELF) return;
	const struct shelf *sh = &r->shelf;
	uint64_t share = 3 * (uint64_t)w * (uint64_t)(h / 8); /* the slot strips */
	for (int k = 0; k < sh->nkeys; k++) {
		const struct shelf_key *q = &sh->key[k];
		const struct tc_img *pics[5] = { q->frame, q->overlay, q->mask, q->label_k == k ? q->label : NULL, NULL };
		for (int i = 0; i < 4; i++)
			if (pics[i]) share += (uint64_t)pics[i]->w * pics[i]->h * (!i && q->ncolours ? (uint64_t)q->ncolours : 1);
		for (int i = 0; i < 2; i++)
			if (q->slot[i]) share += (uint64_t)w * (uint64_t)(h / 8);
	}
	s->rest = share;
	s->total += share;
}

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
	t->v[THM_USES] = r->uses;
	t->v[THM_BARS] = r->bars;
	t->v[THM_TITLE_LINE] = r->title_line;
	t->v[THM_TITLE_LOGO] = r->title_logo;
	t->v[THM_ROW] = r->row;
	t->v[THM_BORDER] = r->border;
	t->v[THM_SCROLL] = r->scroll;
	t->v[THM_MOVE_KIND] = r->move_kind;
	t->v[THM_MOVE_MS] = r->move_ms;
	t->v[THM_MOVE_EASE] = r->move_ease;
	t->v[THM_MOVE_PILE] = r->move_pile;
	t->v[THM_FADE_IN_MS] = r->fade_in;
	t->v[THM_ICON_TINT] = r->tint;
	t->v[THM_HOME_STRIPE_OPACITY] = r->stripe_op;
	t->v[THM_HOME_STRIPE_OPACITY_OTHER] = r->stripe_op_other;
	t->v[THM_HOME_ICON_OPACITY_OTHER] = r->icon_op_other;
	t->v[THM_HOME_NAME_SHADOW] = r->name_shadow;
	t->v[THM_HOME_STATUS_CLOCK] = r->status_clock;
	t->v[THM_HOME_STATUS_ICONS] = r->status_icons;
	t->v[THM_GAMES_STATUS_CLOCK] = r->games_clock;
	t->v[THM_GAMES_STATUS_ICONS] = r->games_icons;
	t->v[THM_HOME_ART_FIT] = r->art_fit;
	t->v[THM_HOME_CART_LABEL] = r->cart_label;
	{ /* chrome.title_line.px: 0 the layout's */
		const struct tk_row *k = &tk_rows[TK_CHROME_TITLE_LINE_PX];
		struct ent *e = size_key(r, w, h, k->key);
		int v;
		if (e && !e->warned) {
			char what[64];
			snprintf(what, sizeof what, "a whole number %d..%d", k->lo, k->hi);
			if (whole_number(e->val, k->lo, k->hi, &v)) bad_value(r, e, what);
			else t->v[THM_TITLE_LINE_PX] = v;
		}
	}
	{ /* the stripes across the screen: by default 4.15 at 4:3, in proportion to the screen's shape */
		const struct tk_row *k = &tk_rows[TK_HOME_STRIPES_VISIBLE];
		struct ent *e = size_key(r, w, h, k->key);
		int64_t v;
		t->v[THM_HOME_STRIPES_VISIBLE] = (int32_t)(((int64_t)4150000 * 3 * w + 2LL * h) / (4LL * h));
		if (e && !e->warned) {
			if (dec(e->val, k->hi, &v) || v < k->lo) bad_value(r, e, k->what);
			else t->v[THM_HOME_STRIPES_VISIBLE] = (int32_t)v;
		}
	}
	const int rowv = r->view_home == HV_ROW, art = r->view_home == HV_ARTWORK;
	for (int i = 0; i < TK_COUNT; i++) { /* the home views' lengths */
		if (!tk_rows[i].thm) continue;
		int32_t v = length_at(r, w, h, i, NULL);
		t->v[tk_rows[i].thm] = v != NO_VALUE ? v : of(tk_def(r, i), tk_rows[i].axis ? h : w);
	}
	{ /* games.status.gap */
		const int32_t g = length_at(r, w, h, TK_GAMES_STATUS_GAP, NULL);
		t->v[THM_GAMES_STATUS_GAP] = g != NO_VALUE ? g : of(tk_rows[TK_GAMES_STATUS_GAP].def, w);
	}
	items_at(r, s);
	preview_at(r, s);
	/* Text roles: face, sizes (a face without a size is not used), case. */
	int nslots = 0;
	for (int k = 0; k < r->nfaces; k++) r->face[k].slot = 0;
	for (int tr = 0; tr < TR_COUNT; tr++) {
		const char *item = tr ? thm_item_names[tr - 1] : NULL, *what = tr ? item : "font.title_bar";
		int32_t px = length_at(r, w, h, tr ? TK_ITEM_FONT_SIZE : TK_FONT_TITLE_BAR_SIZE, item);
		int32_t pxl = length_at(r, w, h, tr ? TK_ITEM_FONT_SIZE_LARGE : TK_FONT_TITLE_BAR_SIZE_LARGE, item);
		if (pxl == NO_VALUE) pxl = px;
		t->v[THM_FONT_CASE + tr] = r->role_case[tr];
		int fi = r->role_face[tr];
		if (fi < 0 && tr && (px != NO_VALUE || pxl != NO_VALUE)) { /* a size for the menu's own font */
			char key[64];
			for (int k = 0; k < 2; k++) {
				struct ent *e = size_key(r, w, h, tk_key(k ? TK_ITEM_FONT_SIZE_LARGE : TK_ITEM_FONT_SIZE, item, key, sizeof key));
				if (e && !e->warned) {
					warn(r, e->line, "%s: needs a face (ignored)", e->key);
					e->warned = 1;
				}
			}
			px = pxl = NO_VALUE;
		}
		if (fi >= 0 && (px == NO_VALUE || px < 6 || px > 200 || pxl < 6 || pxl > 200)) {
			if (px == NO_VALUE) warn(r, 0, "%s.face without %s at %dx%d (the menu's font is used)", what,
			                         tr ? "its font_size" : "font.title_bar.size", w, h);
			else warn(r, 0, "%s at %dx%d: a size outside 6..200 px (the menu's font is used)", what, w, h);
			fi = -1;
		}
		if (fi >= 0 && load_face(r, &r->face[fi])) fi = -1;
		t->v[THM_FONT_PX + tr] = px != NO_VALUE && px >= 0 && px <= 512 ? px : 0;
		t->v[THM_FONT_PX_LARGE + tr] = pxl != NO_VALUE && pxl >= 0 && pxl <= 512 ? pxl : 0;
		if (fi < 0) continue;
		if (!r->face[fi].slot) {
			if (nslots == THM_FACES) {
				warn(r, 0, "more than %d faces in use (%s: the menu's font)", THM_FACES, what);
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
	/* The per-system backgrounds' table next, read with the values; their pictures after the Normal text size's fonts. */
	struct bgsys *bs = r->bg;
	bgsys_resolve(r, w, h, rowv || art, bs);
	if (r->o->progress_fd >= 0) plan_items(r, s, bs, rowv, art);
	if (bs->t.n) {
		uint8_t *tb = malloc(TBG_BYTES(bs->t.n));
		long tl = tb ? tbg_encode(&bs->t, tb, TBG_BYTES(bs->t.n), why, sizeof why) : -1;
		if (tl < 0) {
			free(tb);
			goto nomem;
		}
		snprintf(s->item[s->n].name, TP_NAME, "%s", TBG_ITEM);
		s->item[s->n].b = tb;
		s->item[s->n++].len = (size_t)tl;
	}
	/* Background: a picture (the size section's, else the theme's) or a tile. */
	struct ent *bp = size_key(r, w, h, KEY(BACKGROUND_PICTURE)), *bt = theme_key(r, KEY(BACKGROUND_TILE));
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
	struct ent *hb = size_key(r, w, h, KEY(HOME_BACKGROUND_PICTURE));
	if (hb && !hb->warned && (rowv || art)) {
		if (screen_picture(r, s, hb, THM_ITEM_HOME_BG, &done)) goto nomem;
		t->v[THM_HOME_BG] = done;
	}
	/* Fonts: the title bar's, then the home view's at Normal text size (help, status, clock, info, count, name), then
	 * the game lists'. */
	static const int home_order[] = { TR_TITLE_BAR, TR_HOME_HELP, TR_HOME_STATUS, TR_HOME_CLOCK, TR_HOME_INFO, TR_HOME_COUNT,
	                                  TR_HOME_NAME, TR_GAMES_NAME, TR_GAMES_PLACE, TR_GAMES_CLOCK, TR_GAMES_STATUS };
	for (int large = 0; large < 2; large++) {
		if (large && bgsys_items(r, s, bs, rowv || art)) goto nomem;
		if (large) { /* the home view's pictures between the two text sizes */
			const char *extra[2] = { THM_DEFAULT_KEY, THM_SETTINGS_KEY };
			for (int k = 0; k < r->nsys + 2; k++) {
				const char *sys = k < 2 ? extra[k] : r->sys[k - 2];
				char key[64], name[TP_NAME];
				if (art) {
					int bw = t->v[THM_HOME_LOGO_W], bh = t->v[THM_HOME_LOGO_H];
					struct ent *e = theme_key(r, tk_key(TK_HOME_ART, sys, key, sizeof key));
					const struct tc_img *src = e && !e->warned ? picture(r, e->val, e->line, e->key) : NULL;
					struct tc_img img;
					if (src) {
						if (place(src, 4096, h, 0, r->art_nearest, of(r->art_opacity, 255), &img)) goto nomem;
						extremes(s, &img, r->roles.background);
						snprintf(name, sizeof name, THM_ITEM_ART, sys);
						if (add_img(s, name, &img)) goto nomem;
						tc_img_free(&img);
					}
					e = theme_key(r, tk_key(TK_HOME_LOGO, sys, key, sizeof key));
					src = e && !e->warned ? picture(r, e->val, e->line, e->key) : NULL;
					if (src && bw > 0 && bh > 0) {
						if (place(src, bw, bh, 0, 0, 255, &img)) goto nomem;
						snprintf(name, sizeof name, THM_ITEM_LOGO, sys);
						if (add_img(s, name, &img)) goto nomem;
						tc_img_free(&img);
					}
				} else if (rowv) {
					struct ent *e = theme_key(r, tk_key(TK_ICON, sys, key, sizeof key));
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
		for (int large = 0; large < 2 && !bad; large++) {
			struct lfonts L;
			struct tc_font *mine[TR_COUNT];
			role_fonts(r, s, fc, &nfc, large, step2 ? 18 : 12, step2 ? 36 : 24, &L, mine);
			for (int li = 0; li < r->nlangs && !bad; li++) {
				char lw[200];
				if (home_check(r, t, w, h, large, &L, &r->lang[li], lw, sizeof lw)) {
					s->reason = R_LAYOUT;
					snprintf(s->why, sizeof s->why, "layout at Text size %s, language %s: %s", large ? "Large" : "Normal", r->lang[li].code, lw);
					bad = 1;
				}
			}
			if (!bad && !large && rowv && t->v[THM_HOME_BG]) home_bg_reads(r, s, hb, &L);
			for (int k = 0; !bad && !large && rowv && k < bs->t.npics && !r->refused; k++)
				if (bs->home[k]) { /* a home picture under the row's texts, as home.background.picture */
					struct ent he = { .key = (char *)KEY(HOME_BACKGROUND_SYSTEM), .val = bs->rel[k], .line = 0 };
					home_bg_reads(r, s, &he, &L);
				}
			role_fonts_done(mine);
		}
	}
	/* The Shelf: its values, its layout check and its pictures. */
	if (!bad && r->view_games == GV_SHELF) {
		int rc = shelf_size(r, s, &s->shelf);
		if (rc < 0) goto nomem;
		bad = rc > 0;
	}
	/* The game lists' placed items (and the list and grid homes' clock and status): on the screen, clear of the bars'
	 * texts and of the view's own parts, at both text sizes, in every language. */
	if (!bad && items_check(r, s, fc, &nfc)) bad = 1;
	/* Artwork: the bars at their opacity (the faintest of the view's) over the darkest and the lightest artwork pixel. */
	int32_t art_bar = 0;
	for (int i = 0; i < TI_GAMES_NAME && art; i++)
		if (view_draws(r, i) && t->v[THM_IV(i, TIV_VISIBLE)] && t->v[THM_IV(i, TIV_BAR)] > 0 && (!art_bar || t->v[THM_IV(i, TIV_BAR)] < art_bar))
			art_bar = t->v[THM_IV(i, TIV_BAR)];
	if (art && s->have_art && art_bar > 0) {
		static const int roles[] = { PR_TEXT, PR_TEXT_DIM, PR_HINT_KEY, PR_WARNING };
		const int pm = (int)((art_bar + 500) / 1000);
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
		s->reason = R_OTHER;
		snprintf(s->why, sizeof s->why, "values: %s", why);
		return -1;
	}
	s->item[0].b = vb;
	s->item[0].len = THM_BYTES;
	struct buf m = { 0 };
	int nc = on_off(r, TK_THEME_NONCOMMERCIAL);
	if (nc < 0) nc = strstr(text_of(r, TK_THEME_LICENCE, ""), "-NC") != NULL;
	buf_printf(&m, "format=%d\nid=%s\nname=%s\nversion=%s\nauthor=%s\nlicence=%s\nnoncommercial=%d\n", FORMAT, r->id,
	           text_of(r, TK_THEME_NAME, r->id), text_of(r, TK_THEME_VERSION, "1"), text_of(r, TK_THEME_AUTHOR, ""),
	           text_of(r, TK_THEME_LICENCE, "unknown"), nc);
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
			s->reason = R_OTHER;
			snprintf(s->why, sizeof s->why, "Shelf values: %s", why);
			bad = 1;
		} else {
			s->item[2].b = sb;
			s->item[2].len = (size_t)sl;
		}
	}
	for (int i = 0; i < nfc; i++) tc_font_free(&fc[i].f);
	if (bad) return -1;
	const unsigned most = s->w * s->h > 720 * 720 ? MAX_DECODED_LARGE : MAX_DECODED;
	if (s->decoded > most) {
		s->reason = R_SIZE;
		snprintf(s->why, sizeof s->why, "its pictures take %zu MB decoded (%u MB allowed)", (s->decoded + (1u << 20) - 1) >> 20, most >> 20);
		return -1;
	}
	return 0;
nomem:
	free(vb);
nomem_fonts:
	for (int i = 0; i < nfc; i++) tc_font_free(&fc[i].f);
	s->reason = R_OTHER;
	snprintf(s->why, sizeof s->why, "no memory");
	return -1;
}

/* The pack's bytes (themepack.h): the header, the index, the items back to back. */
static uint64_t mono_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

/* --progress-fd: the share of the work done, as a percent a line ("42\n"), written when it grows, at most every
 * PROGRESS_MS unless forced (a size's end). The work counted is the pictures' making and compression, most of a
 * build's time: of size number si (of the nsizes asked for), done of total (struct sized's plan). A write that fails is
 * not retried. */
#define PROGRESS_MS 200
static void progress(struct run *r, int si, uint64_t done, uint64_t total, int force)
{
	const int fd = r->o->progress_fd;
	if (fd < 0) return;
	const uint64_t part = total && done < total ? done * 100u / total : 100u;
	const int pct = (int)(((uint64_t)si * 100u + part) / (uint64_t)r->o->nsizes);
	if (pct <= r->said) return;
	const uint64_t now = mono_ms();
	if (!force && r->said_ms && now - r->said_ms < PROGRESS_MS) return;
	char line[16];
	const int n = snprintf(line, sizeof line, "%d\n", pct);
	if (write(fd, line, (size_t)n) != n) return;
	r->said = pct;
	r->said_ms = now;
}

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
		if (code == TC_REFUSED) { /* its reason first (R_*), for the menu, then the report */
			FILE *fh = fopen(o->errors, "w");
			if (!fh || fprintf(fh, "reason: %s\n", r->reason ? r->reason : R_OTHER) < 0 || fwrite(r->rep.b, 1, r->rep.n, fh) != r->rep.n)
				code = TC_USAGE;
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
		for (int k = 0; k < l->nrhints; k++) free(l->rhint[k]);
		for (int k = 0; k < l->nghints; k++) free(l->ghint[k]);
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
	free(r->bg);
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

/* Every system's picture for the home view: the systems without one (a fallback on the device). A usable _default
 * picture is every system's that has none of its own, so then only the Settings entry can be without. */
static void art_coverage(struct run *r)
{
	if (r->view_home != HV_ARTWORK && r->view_home != HV_ROW) return;
	const int kind = r->view_home == HV_ARTWORK ? TK_HOME_ART : TK_ICON;
	char key[64];
	struct ent *de = theme_key(r, tk_key(kind, THM_DEFAULT_KEY, key, sizeof key));
	const int by_default = de && !de->warned && picture(r, de->val, de->line, de->key);
	char missing[600] = "";
	int n = 0;
	for (int k = by_default ? r->nsys : 0; k < r->nsys + 1; k++) {
		const char *sys = k < r->nsys ? r->sys[k] : THM_SETTINGS_KEY;
		struct ent *e = theme_key(r, tk_key(kind, sys, key, sizeof key));
		if (e && !e->warned && picture(r, e->val, e->line, e->key)) continue;
		size_t at = strlen(missing);
		snprintf(missing + at, sizeof missing - at, "%s%s", n++ ? " " : "", sys);
	}
	if (!n) return;
	if (r->o->strict) refuse(r, R_OTHER, "no %s for: %s", r->view_home == HV_ARTWORK ? "artwork" : "icon", missing);
	else warn(r, 0, "no %s for: %s (the fallback is drawn)", r->view_home == HV_ARTWORK ? "artwork" : "icon", missing);
}

int tc_build(const char *src, const char *out, const struct tc_opts *o)
{
	struct run *r = calloc(1, sizeof *r);
	if (!r) return TC_USAGE;
	r->src = src;
	r->out = out;
	r->o = o;
	for (int i = 0; i < pp_system_count && r->nsys < PP_MAX_SYSTEMS; i++) r->sys[r->nsys++] = pp_systems[i].key;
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
		refuse(r, strncmp(why, "is over", 7) ? R_READ : R_SIZE, "theme.txt %s", why);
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
		struct ent *e = theme_key(r, KEY(FORMAT));
		int f = FORMAT;
		if (e && whole_number(e->val, 1, 1000000, &f)) bad_value(r, e, "a whole number");
		else if (e && f > FORMAT) refuse(r, R_FORMAT, "format %d needs a newer PaperPlane (this converter reads format %d)", f, FORMAT);
		else if (e && f < FORMAT) refuse(r, R_OTHER, "format %d is not format %d", f, FORMAT);
	}
	if (!r->refused) {
		theme_values(r);
		/* Theme information. */
		struct ent *e = theme_key(r, KEY(THEME_NAME));
		if (e && tc_utf8_cols(e->val) > 24) warn(r, e->line, "theme.name: over 24 characters (Settings cuts it)");
		const char *author = text_of(r, TK_THEME_AUTHOR, NULL), *licence = text_of(r, TK_THEME_LICENCE, NULL);
		const char *lfile = text_of(r, TK_THEME_LICENCE_FILE, NULL);
		if (!author || !licence) {
			if (o->strict) refuse(r, R_OTHER, "theme.author and theme.licence are required");
			else warn(r, 0, "no %s", !author ? "theme.author" : "theme.licence");
		}
		if (licence && !strcmp(licence, "custom") && !lfile) {
			if (o->strict) refuse(r, R_OTHER, "theme.licence = custom needs theme.licence_file");
			else warn(r, 0, "theme.licence = custom without theme.licence_file");
		}
		if (r->view_games == GV_SHELF) shelf_theme(r);
		check_roles(r);
		art_coverage(r);
		/* Pictures under every screen: the whole picture or tile, after dim, with each text colour. */
		struct ent *bt = theme_key(r, KEY(BACKGROUND_TILE));
		if (bt && !bt->warned) {
			const struct tc_img *src = picture(r, bt->val, bt->line, bt->key);
			struct tc_img img;
			if (src && !tc_img_copy(src, &img)) {
				static const int roles[] = { PR_TEXT, PR_TEXT_DIM, PR_HINT_KEY, PR_WARNING, PR_TITLE_TEXT };
				tc_img_flatten(&img, r->roles.background, r->bg_dim);
				picture_reads(r, &img, 0, 0, img.w, img.h, 0, 0, roles, 5, "the background tile");
				items_read_on(r, &img, "the background tile");
				tc_img_free(&img);
			}
		}
	}
	struct sized *s = calloc(1, sizeof *s);
	int built = 0, nrefused = 0;
	const char *size_reason = NULL; /* the first refused size's */
	r->bg = calloc(1, sizeof *r->bg);
	if (!s || !r->bg) {
		free(s);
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
		s->run = o->progress_fd >= 0 ? r : NULL;
		s->si = i;
		char name[64];
		snprintf(name, sizeof name, "%dx%d.pack", s->w, s->h);
		int ok = build_size(r, s) == 0;
		if (ok) { /* the background picture under every screen: readability after dim */
			for (int k = 0; k < s->n && !r->refused; k++)
				if (!strcmp(s->item[k].name, THM_ITEM_BG) && s->t.v[THM_BG] == THM_BG_PICTURE) {
					struct ent *bp = size_key(r, s->w, s->h, KEY(BACKGROUND_PICTURE));
					const struct tc_img *src = picture(r, bp->val, bp->line, bp->key);
					struct tc_img img;
					if (src && (src->w == s->w && src->h == s->h ? tc_img_copy(src, &img) : place(src, s->w, s->h, 1, r->bg_nearest, 255, &img)) == 0) {
						static const int roles[] = { PR_TEXT, PR_TEXT_DIM, PR_HINT_KEY, PR_WARNING, PR_TITLE_TEXT };
						char what[80];
						snprintf(what, sizeof what, "the background picture at %dx%d", s->w, s->h);
						tc_img_flatten(&img, r->roles.background, r->bg_dim);
						picture_reads(r, &img, 0, 0, img.w, img.h, 0, 0, roles, 5, what);
						items_read_on(r, &img, what);
						tc_img_free(&img);
					}
				}
		}
		size_t plen = 0;
		uint8_t *pack = ok && !r->refused ? pack_bytes(s, &plen) : NULL;
		if (ok && !r->refused && !pack) {
			ok = 0;
			s->reason = R_SIZE;
			snprintf(s->why, sizeof s->why, "the pack would be over %u MB", MAX_PACK >> 20);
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
			if (!size_reason) size_reason = s->reason;
			nrefused++;
		}
		progress(r, i, 1, 1, 1); /* the size done, made or refused */
		for (int k = 0; k < s->n; k++) free(s->item[k].b);
	}
	free(s);
	if (code == TC_USAGE) {
		code = finish(r, code);
		free_run(r);
		free(r);
		return code;
	}
	if (!r->refused && !built) refuse(r, size_reason ? size_reason : R_OTHER, "no size could be built");
	if (!r->refused && nrefused && o->strict) refuse(r, R_OTHER, "%d of %d sizes refused", nrefused, o->nsizes);
	if (r->refused) {
		for (int i = 0; i < o->nsizes; i++) { /* a refused theme leaves no pack behind */
			char path[1200];
			snprintf(path, sizeof path, "%s/%dx%d.pack", out, o->size[i][0], o->size[i][1]);
			unlink(path);
		}
		code = TC_REFUSED;
	}
	if (code == TC_BUILT && o->copy_texts) {
		const char *names[2] = { "theme.txt", text_of(r, TK_THEME_LICENCE_FILE, NULL) };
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
		buf_printf(&st, THM_STAMP_HEAD, THM_COUNT, SHF_COUNT, PP_THEMEC_ID);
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

/* ------------------------------------------------------------------------------------- the reference --- */

static void json_str(const char *s)
{
	putchar('"');
	for (; s && *s; s++) {
		const unsigned char c = (unsigned char)*s;
		if (c == '"' || c == '\\') printf("\\%c", c);
		else if (c < 0x20) printf("\\u%04x", c);
		else putchar(c);
	}
	putchar('"');
}

/* millionths as a decimal, trailing zeros dropped ("0.5", "1.8", "4"). */
static const char *dec_text(int32_t m, char *buf, size_t len)
{
	snprintf(buf, len, "%d.%06d", m / 1000000, m % 1000000);
	char *e = buf + strlen(buf);
	while (e[-1] == '0') *--e = 0;
	if (e[-1] == '.') e[-1] = 0;
	return buf;
}

/* A value of the row's type as theme.txt writes it. */
static const char *value_text(const struct tk_row *k, int32_t v, char *buf, size_t len)
{
	switch (k->type) {
	case TT_WORD: case TT_OTHER: return k->words && v >= 0 && v < k->nwords ? k->words[v] : k->type == TT_OTHER ? dec_text(v, buf, len) : "";
	case TT_VIEW: snprintf(buf, len, "%s@1", k->words[v]); return buf;
	case TT_ONOFF: return v ? "on" : "off";
	case TT_WHOLE: case TT_MS: snprintf(buf, len, "%d", v); return buf;
	default: return dec_text(v, buf, len); /* decimals, opacities, lengths (a share of the side) */
	}
}

static const char *const TYPE_NAMES[TT_COUNT] = { "text", "path", "colour", "word", "on/off", "whole number", "decimal", "opacity",
                                                   "length", "milliseconds", "view", "other" };
static const char *const VIEW_NAMES[] = { "list@1", "grid@1", "artwork@1", "row@1", "list-preview@1", "shelf@1", "flip", "all" };

/* What the key takes, in words: its range, words or form. */
static const char *range_text(const struct tk_row *k, char *buf, size_t len)
{
	char a[32], b[32];
	size_t at = 0;
	buf[0] = 0;
	switch (k->type) {
	case TT_WHOLE: case TT_MS: snprintf(buf, len, "%d..%d", k->lo, k->hi); break;
	case TT_DECIMAL: snprintf(buf, len, "%s..%s", dec_text(k->lo, a, sizeof a), dec_text(k->hi, b, sizeof b)); break;
	case TT_OPACITY: snprintf(buf, len, "0..1"); break;
	case TT_COLOUR: snprintf(buf, len, "rrggbb"); break;
	case TT_ONOFF: snprintf(buf, len, "on, off"); break;
	case TT_LENGTH:
		snprintf(buf, len, "52px, or a share of the screen's %s", k->axis ? "height" : "width");
		if (k->lo > 0) snprintf(buf + strlen(buf), len - strlen(buf), "; at least %d px", k->lo);
		break;
	case TT_WORD: case TT_VIEW:
		for (int i = 0; i < k->nwords && at < len; i++)
			at += (size_t)snprintf(buf + at, len - at, "%s%s%s", i ? ", " : "", k->words[i], k->type == TT_VIEW ? "@1" : "");
		break;
	case TT_OTHER: snprintf(buf, len, "%s", k->what ? k->what : ""); break; /* renamed rows have none */
	default: break;
	}
	return buf;
}

/* The default as the reference prints it: its text, the home views' own, or the value; "" for none. */
static const char *default_text(const struct tk_row *k, char *buf, size_t len)
{
	char v[32];
	if (k->dtext) return k->dtext;
	if (k->byview) {
		size_t at = 0;
		int first = -1, same = 1;
		buf[0] = 0;
		for (int i = 0; i < HV_COUNT; i++) /* the home views the key changes */
			if (k->views & (1 << i)) {
				if (first < 0) first = i;
				else if (k->vdef[i] != k->vdef[first]) same = 0;
			}
		if (same) return value_text(k, k->vdef[first < 0 ? 0 : first], buf, len);
		for (int i = 0; i < HV_COUNT && at < len; i++)
			if (k->views & (1 << i))
				at += (size_t)snprintf(buf + at, len - at, "%s%s %s", at ? ", " : "", thm_home_views[i], value_text(k, k->vdef[i], v, sizeof v));
		return buf;
	}
	return k->def < 0 ? "" : value_text(k, k->def, buf, len);
}

static const char *const KIND_NAMES[] = { "", "theme", "size", "both" };
static const char *const STATUS_NAMES[] = { "current", "renamed", "reserved" };

static const struct { const char *name, *values; } PLACEHOLDERS[] = {
	{ "SYS", "a system's key (--systems), _default (a system without its own) or _settings (the Settings entry)" },
	{ "KEY", "a system's key (--systems), _default (a system without its own) or _folder (folders)" },
	{ "SYSTEM", "a system's key (--systems)" },
	{ "ENTRY", "a system's key (--systems) or _settings (the Settings entry)" },
	{ "role", NULL }, /* the colour roles, listed */
	{ "item", NULL }, /* the text items, listed */
	{ "face", "a face's name: 1-23 of a-z 0-9 \"-\", not body or cjk" },
	{ "N", "1..999" },
};

static void keys_json(void)
{
	char a[600], b[600];
	printf("{\"converter\": \"ppthemec %s\", \"format\": %d,\n \"placeholders\": {", TC_VERSION, FORMAT);
	for (size_t i = 0; i < sizeof PLACEHOLDERS / sizeof PLACEHOLDERS[0]; i++) {
		printf("%s\n  ", i ? "," : "");
		json_str(PLACEHOLDERS[i].name);
		printf(": ");
		if (PLACEHOLDERS[i].values) json_str(PLACEHOLDERS[i].values);
		else {
			const int roles = !strcmp(PLACEHOLDERS[i].name, "role");
			const int n = roles ? PP_ROLE_COUNT : TI_COUNT;
			printf("[");
			for (int k = 0; k < n; k++) {
				printf("%s", k ? ", " : "");
				json_str(roles ? pp_role_names[k] : thm_item_names[k]);
			}
			printf("]");
		}
	}
	printf("},\n \"keys\": [");
	for (int i = 0; i < TK_COUNT; i++) {
		const struct tk_row *k = &tk_rows[i];
		printf("%s\n  {\"key\": ", i ? "," : "");
		json_str(k->key);
		printf(", \"group\": ");
		json_str(tk_group_names[k->group]);
		printf(", \"per\": \"%s\", \"type\": \"%s\", \"values\": ", KIND_NAMES[k->kind], TYPE_NAMES[k->type]);
		json_str(range_text(k, a, sizeof a));
		printf(", \"words\": [");
		for (int w = 0; w < k->nwords; w++) {
			printf("%s", w ? ", " : "");
			json_str(k->words[w]);
		}
		printf("], \"default\": ");
		json_str(default_text(k, b, sizeof b));
		printf(", \"views\": [");
		for (int v = 0, n = 0; v < (int)(sizeof VIEW_NAMES / sizeof VIEW_NAMES[0]); v++)
			if (k->views & (1 << v)) {
				printf("%s", n++ ? ", " : "");
				json_str(VIEW_NAMES[v]);
			}
		printf("], \"meaning\": ");
		json_str(k->meaning);
		printf(", \"status\": \"%s\"", STATUS_NAMES[k->status]);
		if (k->to) {
			printf(", \"use\": ");
			json_str(k->to);
		}
		printf("}");
	}
	printf("\n]}\n");
}

/* A Markdown table cell: "|" escaped. */
static void md_cell(const char *s)
{
	fputs("| ", stdout);
	for (; s && *s; s++) {
		if (*s == '|') putchar('\\');
		putchar(*s);
	}
	putchar(' ');
}

static void keys_md(void)
{
	char a[600], b[600], v[200];
	printf("Keys of theme.txt, format %d, as ppthemec %s takes them. Per: theme ([theme] only), size (also in [size WxH] "
	       "and [shape W:H] sections) or both.\n\nPlaceholders:\n\n", FORMAT, TC_VERSION);
	for (size_t i = 0; i < sizeof PLACEHOLDERS / sizeof PLACEHOLDERS[0]; i++) {
		printf("- `<%s>`: ", PLACEHOLDERS[i].name);
		if (PLACEHOLDERS[i].values) printf("%s\n", PLACEHOLDERS[i].values);
		else {
			const int roles = !strcmp(PLACEHOLDERS[i].name, "role");
			const int n = roles ? PP_ROLE_COUNT : TI_COUNT;
			for (int k = 0; k < n; k++) printf("%s`%s`", k ? ", " : "", roles ? pp_role_names[k] : thm_item_names[k]);
			printf("\n");
		}
	}
	for (int g = 0; g < TG_COUNT; g++) {
		if (g == TG_OLD) { /* the keys taken no longer: what to write instead */
			printf("\n## %s\n\nKeys of earlier versions of format 2: warned about and ignored.\n\n| Key | Use instead |\n| --- | --- |\n",
			       tk_group_names[g]);
			for (int i = 0; i < TK_COUNT; i++) {
				char key[80];
				if (tk_rows[i].group != g) continue;
				snprintf(key, sizeof key, "`%s`", tk_rows[i].key);
				md_cell(key);
				md_cell(tk_rows[i].to);
				puts("|");
			}
			continue;
		}
		printf("\n## %s\n\n| Key | Per | Type | Values | Default | Views | Meaning |\n| --- | --- | --- | --- | --- | --- | --- |\n",
		       tk_group_names[g]);
		for (int i = 0; i < TK_COUNT; i++) {
			const struct tk_row *k = &tk_rows[i];
			if (k->group != g) continue;
			char key[80];
			snprintf(key, sizeof key, "`%s`", k->key);
			size_t at = 0;
			v[0] = 0;
			for (int w = 0; w < (int)(sizeof VIEW_NAMES / sizeof VIEW_NAMES[0]) && at < sizeof v; w++)
				if (k->views & (1 << w)) at += (size_t)snprintf(v + at, sizeof v - at, "%s%s", at ? ", " : "", VIEW_NAMES[w]);
			md_cell(key);
			md_cell(KIND_NAMES[k->kind]);
			md_cell(TYPE_NAMES[k->type]);
			md_cell(range_text(k, a, sizeof a));
			md_cell(default_text(k, b, sizeof b));
			md_cell(v);
			md_cell(k->meaning);
			puts("|");
		}
	}
}

static void systems_json(void)
{
	static const struct { const char *key, *theme; } THEMES[] = {
#define TK_THEME_ROW(k, t) { k, t },
		TK_SYSTEM_THEMES(TK_THEME_ROW)
#undef TK_THEME_ROW
	};
	printf("[");
	for (int i = 0; i < pp_system_count; i++) {
		const char *theme = NULL;
		for (size_t k = 0; k < sizeof THEMES / sizeof THEMES[0]; k++)
			if (!strcmp(THEMES[k].key, pp_systems[i].key)) theme = THEMES[k].theme;
		printf("%s\n {\"key\": ", i ? "," : "");
		json_str(pp_systems[i].key);
		printf(", \"name\": ");
		json_str(pp_systems[i].title);
		printf(", \"theme\": ");
		if (theme) json_str(theme);
		else printf("null");
		printf("}");
	}
	printf("\n]\n");
}

static void limits_json(void)
{
	printf("{\"format\": %d, \"theme_txt_bytes\": %u, \"line_bytes\": %d, \"sections\": %d, \"source_bytes\": %u, \"files\": %d,\n"
	       " \"picture_bytes\": %u, \"picture_side\": %d, \"font_bytes\": %u, \"faces\": %d, \"faces_used\": %d,\n"
	       " \"pack_bytes\": %u, \"pack_items\": %d, \"decoded_bytes\": %u, \"decoded_bytes_large\": %u, \"background_pictures_held\": %d, \"background_pictures\": %d,\n"
	       " \"id\": \"1-32 of a-z 0-9 -\", \"name_columns\": 24}\n",
	       FORMAT, MAX_TEXT, MAX_LINE, MAX_SECTIONS, MAX_SOURCE, MAX_FILES, MAX_PICTURE, TC_IMG_MAX_SIDE, MAX_FONT, MAX_FACES, THM_FACES,
	       MAX_PACK, TP_MAX_ITEMS, MAX_DECODED, MAX_DECODED_LARGE, TBG_HELD, TBG_MAX_PICS);
}

int tc_reference(const char *what, const char *fmt)
{
	if (!strcmp(what, "keys") && !strcmp(fmt, "md")) keys_md();
	else if (!strcmp(what, "keys") && !strcmp(fmt, "json")) keys_json();
	else if (!strcmp(what, "systems") && !strcmp(fmt, "json")) systems_json();
	else if (!strcmp(what, "limits") && !strcmp(fmt, "json")) limits_json();
	else return TC_USAGE;
	return fflush(stdout) ? TC_USAGE : 0;
}
