/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the pictures PortMaster's ports bring (port_art.h). */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "port_art.h"

#define FOLDERS_MAX 4096u
#define JSON_DEPTH_MAX 32

/* ---- port.json ---- */

struct jr {
	const char *p, *e;
	int depth;
};

static void ws(struct jr *j)
{
	while (j->p < j->e && (*j->p == ' ' || *j->p == '\t' || *j->p == '\n' || *j->p == '\r')) j->p++;
}

static int hex4(const char *p, unsigned *v)
{
	*v = 0;
	for (int i = 0; i < 4; i++) {
		char c = p[i];
		unsigned d = c >= '0' && c <= '9' ? (unsigned)(c - '0') : c >= 'a' && c <= 'f' ? (unsigned)(c - 'a' + 10)
		           : c >= 'A' && c <= 'F' ? (unsigned)(c - 'A' + 10) : 16u;
		if (d > 15) return -1;
		*v = *v * 16 + d;
	}
	return 0;
}

/* Appends c to out (cap bytes with the NUL); *n is the length so far. A text that does not fit, or that holds a NUL
 * or an unpaired surrogate, is marked unusable (*bad) and the rest is still read. */
static void put_byte(char *out, size_t cap, size_t *n, int *bad, unsigned c)
{
	if (!out || *bad) return;
	if (*n + 1 >= cap) { *bad = 1; return; }
	out[(*n)++] = (char)c;
}

static void put_cp(char *out, size_t cap, size_t *n, int *bad, unsigned cp)
{
	if (cp == 0) { *bad = 1; return; }
	if (cp < 0x80) put_byte(out, cap, n, bad, cp);
	else if (cp < 0x800) {
		put_byte(out, cap, n, bad, 0xC0 | (cp >> 6));
		put_byte(out, cap, n, bad, 0x80 | (cp & 0x3F));
	} else if (cp < 0x10000) {
		put_byte(out, cap, n, bad, 0xE0 | (cp >> 12));
		put_byte(out, cap, n, bad, 0x80 | ((cp >> 6) & 0x3F));
		put_byte(out, cap, n, bad, 0x80 | (cp & 0x3F));
	} else {
		put_byte(out, cap, n, bad, 0xF0 | (cp >> 18));
		put_byte(out, cap, n, bad, 0x80 | ((cp >> 12) & 0x3F));
		put_byte(out, cap, n, bad, 0x80 | ((cp >> 6) & 0x3F));
		put_byte(out, cap, n, bad, 0x80 | (cp & 0x3F));
	}
}

/* A string at j->p (its opening quote). Its text goes into out when out is set and it is usable, else out is "".
 * 0, or -1 when the JSON is not valid. */
static int jstr(struct jr *j, char *out, size_t cap)
{
	size_t n = 0;
	int bad = 0;
	if (out) out[0] = 0;
	if (j->p >= j->e || *j->p != '"') return -1;
	j->p++;
	for (;;) {
		if (j->p >= j->e) return -1;
		unsigned char c = (unsigned char)*j->p++;
		if (c == '"') break;
		if (c < 0x20) return -1;
		if (c != '\\') { put_byte(out, cap, &n, &bad, c); continue; }
		if (j->p >= j->e) return -1;
		char k = *j->p++;
		switch (k) {
		case '"': case '\\': case '/': put_byte(out, cap, &n, &bad, (unsigned char)k); break;
		case 'b': put_byte(out, cap, &n, &bad, '\b'); break;
		case 'f': put_byte(out, cap, &n, &bad, '\f'); break;
		case 'n': put_byte(out, cap, &n, &bad, '\n'); break;
		case 'r': put_byte(out, cap, &n, &bad, '\r'); break;
		case 't': put_byte(out, cap, &n, &bad, '\t'); break;
		case 'u': {
			unsigned cp, lo;
			if (j->e - j->p < 4 || hex4(j->p, &cp) < 0) return -1;
			j->p += 4;
			if (cp >= 0xD800 && cp < 0xDC00 && j->e - j->p >= 6 && j->p[0] == '\\' && j->p[1] == 'u' &&
			    hex4(j->p + 2, &lo) == 0 && lo >= 0xDC00 && lo < 0xE000) {
				j->p += 6;
				cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
			} else if (cp >= 0xD800 && cp < 0xE000) {
				bad = 1;
				break;
			}
			put_cp(out, cap, &n, &bad, cp);
			break;
		}
		default: return -1;
		}
	}
	if (out) {
		if (bad) n = 0;
		out[n] = 0;
	}
	return 0;
}

static int jlit(struct jr *j, const char *word)
{
	size_t n = strlen(word);
	if ((size_t)(j->e - j->p) < n || memcmp(j->p, word, n)) return -1;
	j->p += n;
	return 0;
}

static int jskip(struct jr *j);

/* An object or array at j->p: each member's value read by member(ctx, key) (objects: key; arrays: NULL), which must
 * consume exactly one value. */
static int jeach(struct jr *j, int (*member)(struct jr *j, void *ctx, const char *key), void *ctx)
{
	char key[32];
	char open = *j->p, close = open == '{' ? '}' : ']';
	if (++j->depth > JSON_DEPTH_MAX) return -1;
	j->p++;
	ws(j);
	if (j->p < j->e && *j->p == close) { j->p++; j->depth--; return 0; }
	for (;;) {
		ws(j);
		if (open == '{') {
			if (jstr(j, key, sizeof key) < 0) return -1;
			ws(j);
			if (j->p >= j->e || *j->p != ':') return -1;
			j->p++;
			ws(j);
		}
		if (member(j, ctx, open == '{' ? key : NULL) < 0) return -1;
		ws(j);
		if (j->p >= j->e) return -1;
		char c = *j->p++;
		if (c == close) break;
		if (c != ',') return -1;
	}
	j->depth--;
	return 0;
}

static int skip_member(struct jr *j, void *ctx, const char *key) { return jskip(j); }

static int jskip(struct jr *j)
{
	ws(j);
	if (j->p >= j->e) return -1;
	char c = *j->p;
	if (c == '{' || c == '[') return jeach(j, skip_member, NULL);
	if (c == '"') return jstr(j, NULL, 0);
	if (c == 't') return jlit(j, "true");
	if (c == 'f') return jlit(j, "false");
	if (c == 'n') return jlit(j, "null");
	int digits = 0; /* a number, loosely: its characters, with at least one digit */
	for (; j->p < j->e; j->p++) {
		if (*j->p >= '0' && *j->p <= '9') digits++;
		else if (!*j->p || !strchr("+-.eE", *j->p)) break;
	}
	return digits ? 0 : -1;
}

/* A list of strings into rows[*n] (at most max), other values skipped. */
struct strs {
	char (*rows)[PP_PORT_NAME_MAX];
	unsigned *n, max, seen;
};

static int str_member(struct jr *j, void *ctx, const char *key)
{
	struct strs *s = ctx;
	s->seen++;
	if (j->p >= j->e || *j->p != '"') return jskip(j);
	if (*s->n >= s->max) return jstr(j, NULL, 0);
	if (jstr(j, s->rows[*s->n], PP_PORT_NAME_MAX) < 0) return -1;
	if (s->rows[*s->n][0]) (*s->n)++;
	return 0;
}

static int str_list(struct jr *j, struct strs *s)
{
	if (j->p < j->e && *j->p == '[') return jeach(j, str_member, s);
	return jskip(j); /* null, or anything else: no entries */
}

static int image_member(struct jr *j, void *ctx, const char *key)
{
	struct pp_port_json *pj = ctx;
	if (!strcmp(key, "screenshot") && j->p < j->e && *j->p == '"') return jstr(j, pj->screenshot, sizeof pj->screenshot);
	if (!strcmp(key, "covers")) {
		struct strs s = { pj->covers, &pj->n_covers, PP_PORT_COVERS_MAX, 0 };
		return str_list(j, &s);
	}
	return jskip(j);
}

/* "cover" is kept apart and added after "covers", whichever comes first in the file. */
struct attr_ctx {
	struct pp_port_json *pj;
	char cover[PP_PORT_NAME_MAX];
};

static int image_member_cover(struct jr *j, void *ctx, const char *key)
{
	struct attr_ctx *a = ctx;
	if (!strcmp(key, "cover") && j->p < j->e && *j->p == '"') return jstr(j, a->cover, sizeof a->cover);
	return image_member(j, a->pj, key);
}

static int attr_member(struct jr *j, void *ctx, const char *key)
{
	if (!strcmp(key, "image") && j->p < j->e && *j->p == '{') return jeach(j, image_member_cover, ctx);
	return jskip(j);
}

static int top_member(struct jr *j, void *ctx, const char *key)
{
	struct attr_ctx *a = ctx;
	struct pp_port_json *pj = a->pj;
	if (!strcmp(key, "items")) {
		struct strs s = { pj->items, &pj->n_items, PP_PORT_ITEMS_MAX, 0 };
		return str_list(j, &s);
	}
	if (!strcmp(key, "items_opt")) {
		unsigned none = 0;
		struct strs s = { NULL, &none, 0, 0 };
		if (str_list(j, &s) < 0) return -1;
		if (s.seen) pj->has_opt = 1;
		return 0;
	}
	if (!strcmp(key, "attr") && j->p < j->e && *j->p == '{') return jeach(j, attr_member, a);
	return jskip(j);
}

int pp_port_json_parse(const char *text, size_t len, struct pp_port_json *out)
{
	struct jr j = { text, text + len, 0 };
	struct attr_ctx a;
	memset(out, 0, sizeof *out);
	a.pj = out;
	a.cover[0] = 0;
	if (len >= 3 && !memcmp(text, "\xEF\xBB\xBF", 3)) j.p += 3; /* a UTF-8 byte order mark */
	ws(&j);
	if (j.p >= j.e || *j.p != '{' || jeach(&j, top_member, &a) < 0) goto bad;
	ws(&j);
	if (j.p != j.e) goto bad;
	if (a.cover[0] && out->n_covers < PP_PORT_COVERS_MAX) strcpy(out->covers[out->n_covers++], a.cover);
	return 0;
bad:
	memset(out, 0, sizeof *out);
	return -1;
}

/* ---- paths ---- */

const char *pp_port_rel_ok(const char *rel)
{
	while (rel[0] == '.' && rel[1] == '/') rel += 2;
	size_t n = strlen(rel);
	if (!n || n >= PP_PORT_NAME_MAX || rel[0] == '/') return NULL;
	for (const char *p = rel; *p; p++)
		if ((unsigned char)*p < 0x20 || *p == 0x7F || *p == '\\') return NULL;
	for (const char *part = rel;;) {
		const char *end = strchr(part, '/');
		size_t pn = end ? (size_t)(end - part) : strlen(part);
		if (!pn || (pn == 1 && part[0] == '.') || (pn == 2 && part[0] == '.' && part[1] == '.')) return NULL;
		if (!end) break;
		part = end + 1;
	}
	const char *dot = strrchr(rel, '.'), *slash = strrchr(rel, '/');
	if (!dot || (slash && dot < slash) || dot == rel || dot[-1] == '/') return NULL;
	if (strcasecmp(dot, ".png") && strcasecmp(dot, ".jpg") && strcasecmp(dot, ".jpeg")) return NULL;
	return rel;
}

/* ---- gameinfo.xml ---- */

static const char *find_in(const char *p, const char *e, const char *what)
{
	size_t n = strlen(what);
	for (; e - p >= (long)n; p++)
		if (*p == *what && !memcmp(p, what, n)) return p;
	return NULL;
}

/* The text of <tag>...</tag> in [p, e): entities decoded, spaces trimmed, "./" removed. 0, or -1 (none or too long). */
static int tag_text(const char *p, const char *e, const char *tag, char *out, size_t cap)
{
	char open[24], close[24];
	snprintf(open, sizeof open, "<%s>", tag);
	snprintf(close, sizeof close, "</%s>", tag);
	const char *s = find_in(p, e, open);
	if (!s) return -1;
	s += strlen(open);
	const char *t = find_in(s, e, close);
	if (!t) return -1;
	while (s < t && (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r')) s++;
	while (t > s && (t[-1] == ' ' || t[-1] == '\t' || t[-1] == '\n' || t[-1] == '\r')) t--;
	size_t n = 0;
	int bad = 0;
	while (s < t) {
		if (*s != '&') { put_byte(out, cap, &n, &bad, (unsigned char)*s++); continue; }
		const char *semi = memchr(s, ';', (size_t)(t - s) < 12 ? (size_t)(t - s) : 12);
		if (!semi) return -1;
		size_t en = (size_t)(semi - s - 1);
		const char *ent = s + 1;
		unsigned cp = 0;
		if (en == 3 && !memcmp(ent, "amp", 3)) cp = '&';
		else if (en == 2 && !memcmp(ent, "lt", 2)) cp = '<';
		else if (en == 2 && !memcmp(ent, "gt", 2)) cp = '>';
		else if (en == 4 && !memcmp(ent, "quot", 4)) cp = '"';
		else if (en == 4 && !memcmp(ent, "apos", 4)) cp = '\'';
		else if (en >= 2 && ent[0] == '#') {
			int hex = ent[1] == 'x' || ent[1] == 'X';
			for (const char *d = ent + 1 + hex; d < semi; d++) {
				int v = *d >= '0' && *d <= '9' ? *d - '0' : hex && *d >= 'a' && *d <= 'f' ? *d - 'a' + 10
				      : hex && *d >= 'A' && *d <= 'F' ? *d - 'A' + 10 : -1;
				if (v < 0 || cp > 0x10FFFF) return -1;
				cp = cp * (hex ? 16u : 10u) + (unsigned)v;
			}
			if (cp > 0x10FFFF || (cp >= 0xD800 && cp < 0xE000)) return -1;
		} else return -1;
		put_cp(out, cap, &n, &bad, cp);
		s = semi + 1;
	}
	if (bad || !n) return -1;
	out[n] = 0;
	char *q = out;
	while (q[0] == '.' && q[1] == '/') q += 2;
	if (q != out) memmove(out, q, strlen(q) + 1);
	return 0;
}

void pp_port_gameinfo_scan(const char *text, size_t len, int (*game)(void *ctx, const char *path, const char *image),
                           void *ctx)
{
	char path[PP_PORT_NAME_MAX], image[PP_PORT_NAME_MAX];
	const char *p = text, *e = text + len;
	while ((p = find_in(p, e, "<game"))) {
		p += 5;
		if (p >= e || !(*p == '>' || *p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) continue; /* <gameList> */
		const char *end = find_in(p, e, "</game>");
		if (!end) end = e;
		if (tag_text(p, end, "path", path, sizeof path) == 0 && tag_text(p, end, "image", image, sizeof image) == 0 &&
		    game(ctx, path, image))
			return;
		p = end;
	}
}

/* ---- finding the pictures ---- */

struct script {
	const char *name; /* in the listing's pool */
	size_t item;
	int done;
};

struct folder {
	uint32_t name;    /* offset in names */
	int json;         /* 0 none or unusable, 1 usable, 2 usable with items_opt */
};

struct finder {
	const char *dir;
	struct script *scripts;
	size_t n_scripts, left;
	struct folder *folders;
	size_t n_folders;
	char *names;
	char *buf;        /* PP_PORT_FILE_MAX + 1 */
	struct pp_port_json pj;
	const char *folder; /* the folder gameinfo.xml is read from */
	int (*found)(void *ctx, size_t item, const char *rel);
	void *ctx;
	int found_n, failed;
};

static int script_cmp(const void *a, const void *b)
{
	return strcasecmp(((const struct script *)a)->name, ((const struct script *)b)->name);
}

static struct script *script_named(struct finder *f, const char *name)
{
	size_t lo = 0, hi = f->n_scripts;
	while (lo < hi) {
		size_t mid = (lo + hi) / 2;
		int r = strcasecmp(f->scripts[mid].name, name);
		if (!r) return &f->scripts[mid];
		if (r < 0) lo = mid + 1;
		else hi = mid;
	}
	return NULL;
}

/* folder/name into f->buf: its length, or -1 when it is missing, too big or unreadable. */
static long read_small(struct finder *f, const char *folder, const char *name)
{
	char path[4096];
	if (snprintf(path, sizeof path, "%s/%s/%s", f->dir, folder, name) >= (int)sizeof path) return -1;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	struct stat st;
	long n = -1;
	if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size <= (off_t)PP_PORT_FILE_MAX) {
		size_t got = 0;
		while (got < (size_t)st.st_size) {
			ssize_t r = read(fd, f->buf + got, PP_PORT_FILE_MAX - got);
			if (r < 0 && errno == EINTR) continue;
			if (r <= 0) break;
			got += (size_t)r;
		}
		n = (long)got;
	}
	close(fd);
	return n;
}

/* rel (relative to the Ports folder) when it names a regular file there. */
static int exists(struct finder *f, const char *rel)
{
	char path[4096];
	struct stat st;
	if (snprintf(path, sizeof path, "%s/%s", f->dir, rel) >= (int)sizeof path) return 0;
	return lstat(path, &st) == 0 && S_ISREG(st.st_mode);
}

/* The candidates in order: the first that exists goes into out (relative to the Ports folder). base: the folder the
 * names are relative to ("" for the Ports folder itself). */
struct cands {
	char tried[PP_PORT_ITEMS_MAX][PP_PORT_NAME_MAX];
	unsigned n;
	char out[2 * PP_PORT_NAME_MAX + 2];
	int hit;
};

static void try_one(struct finder *f, struct cands *c, const char *base, const char *name)
{
	if (c->hit) return;
	const char *rel = pp_port_rel_ok(name);
	if (!rel) return;
	char full[sizeof c->out];
	if (snprintf(full, sizeof full, "%s%s%s", base, base[0] ? "/" : "", rel) >= (int)sizeof full) return;
	for (unsigned i = 0; i < c->n; i++)
		if (!strcasecmp(c->tried[i], full)) return;
	if (c->n < PP_PORT_ITEMS_MAX && strlen(full) < PP_PORT_NAME_MAX) strcpy(c->tried[c->n++], full);
	if (exists(f, full)) {
		strcpy(c->out, full);
		c->hit = 1;
	}
}

static void give(struct finder *f, struct script *s, const char *rel)
{
	s->done = 1;
	f->left--;
	if (f->failed) return;
	if (f->found(f->ctx, s->item, rel)) f->failed = 1;
	else f->found_n++;
}

/* A port.json's folder: the scripts its "items" name get its picture (port_art.h, 1 to 3). */
static void from_port_json(struct finder *f, const char *folder)
{
	struct pp_port_json *pj = &f->pj;
	struct script *mine[PP_PORT_ITEMS_MAX];
	unsigned n = 0;
	for (unsigned i = 0; i < pj->n_items; i++) {
		if (strchr(pj->items[i], '/')) continue; /* the folder itself */
		struct script *s = script_named(f, pj->items[i]);
		if (s && !s->done) {
			int dup = 0;
			for (unsigned k = 0; k < n; k++) dup |= mine[k] == s;
			if (!dup) mine[n++] = s;
		}
	}
	if (!n) return;
	struct cands c;
	c.n = 0;
	c.hit = 0;
	try_one(f, &c, folder, "cover.png");
	for (unsigned i = 0; i < pj->n_covers; i++) try_one(f, &c, folder, pj->covers[i]);
	if (pj->screenshot[0]) try_one(f, &c, folder, pj->screenshot);
	try_one(f, &c, folder, "screenshot.png");
	try_one(f, &c, folder, "screenshot.jpg");
	if (!c.hit) return; /* none here: a gameinfo.xml read later may still name one (port_art.h, 4) */
	for (unsigned k = 0; k < n; k++) give(f, mine[k], c.out);
}

static int from_game(void *ctx, const char *path, const char *image)
{
	struct finder *f = ctx;
	if (strchr(path, '/')) return 0;
	struct script *s = script_named(f, path);
	if (!s || s->done) return 0;
	struct cands c;
	c.n = 0;
	c.hit = 0;
	try_one(f, &c, "", image);
	try_one(f, &c, f->folder, "cover.png");
	try_one(f, &c, f->folder, "screenshot.png");
	try_one(f, &c, f->folder, "screenshot.jpg");
	if (c.hit) give(f, s, c.out);
	return f->left == 0;
}

/* qsort takes no context argument (listing.c's item_cmp does the same). */
static _Thread_local const char *g_sort_names;
static int folder_cmp(const void *a, const void *b)
{
	return pp_name_cmp(g_sort_names + ((const struct folder *)a)->name, g_sort_names + ((const struct folder *)b)->name);
}

/* The Ports folder's folders, sorted by name (a stable choice when two ports name one script). */
static int list_folders(struct finder *f)
{
	DIR *d = opendir(f->dir);
	if (!d) return 0;
	size_t cap = 0, used = 0, ncap = 0;
	struct dirent *e;
	while ((e = readdir(d)) && f->n_folders < FOLDERS_MAX) {
		int is_dir = e->d_type == DT_DIR;
		if (e->d_type == DT_UNKNOWN || e->d_type == DT_LNK) {
			struct stat st;
			is_dir = fstatat(dirfd(d), e->d_name, &st, 0) == 0 && S_ISDIR(st.st_mode);
		}
		if (!is_dir || !pp_name_visible(e->d_name, 1, NULL)) continue;
		size_t len = strlen(e->d_name);
		if (used + len + 1 > cap) {
			cap = cap ? cap * 2 : 4096;
			while (used + len + 1 > cap) cap *= 2;
			char *n = realloc(f->names, cap);
			if (!n) { closedir(d); return -1; }
			f->names = n;
		}
		if (f->n_folders == ncap) {
			ncap = ncap ? ncap * 2 : 64;
			struct folder *n = realloc(f->folders, ncap * sizeof *n);
			if (!n) { closedir(d); return -1; }
			f->folders = n;
		}
		memcpy(f->names + used, e->d_name, len + 1);
		f->folders[f->n_folders].name = (uint32_t)used;
		f->folders[f->n_folders].json = 0;
		f->n_folders++;
		used += len + 1;
	}
	closedir(d);
	g_sort_names = f->names;
	if (f->n_folders) qsort(f->folders, f->n_folders, sizeof *f->folders, folder_cmp);
	return 0;
}

int pp_port_art_find(const char *dir, const struct pp_listing *l, const uint32_t *have,
                     int (*found)(void *ctx, size_t item, const char *rel), void *ctx)
{
	struct finder f;
	memset(&f, 0, sizeof f);
	f.dir = dir;
	f.found = found;
	f.ctx = ctx;
	int rc = -1;
	f.scripts = malloc((l->count ? l->count : 1) * sizeof *f.scripts);
	if (!f.scripts) return -1;
	for (size_t i = 0; i < l->count; i++)
		if (!l->items[i].is_dir && !(have && have[i]))
			f.scripts[f.n_scripts++] = (struct script){ l->pool + l->items[i].off, i, 0 };
	f.left = f.n_scripts;
	if (!f.left) { rc = 0; goto out; }
	qsort(f.scripts, f.n_scripts, sizeof *f.scripts, script_cmp);
	f.buf = malloc(PP_PORT_FILE_MAX + 1);
	if (!f.buf || list_folders(&f) < 0) goto out;

	for (size_t i = 0; i < f.n_folders && f.left && !f.failed; i++) {
		const char *name = f.names + f.folders[i].name;
		long n = read_small(&f, name, "port.json");
		if (n < 0 || pp_port_json_parse(f.buf, (size_t)n, &f.pj) < 0) continue;
		f.folders[i].json = f.pj.has_opt ? 2 : 1;
		from_port_json(&f, name);
	}
	/* gameinfo.xml: the folders without a usable port.json, then those whose port.json has optional scripts. */
	for (int pass = 0; pass < 2; pass++) {
		for (size_t i = 0; i < f.n_folders && f.left && !f.failed; i++) {
			if (f.folders[i].json != (pass ? 2 : 0)) continue;
			f.folder = f.names + f.folders[i].name;
			long n = read_small(&f, f.folder, "gameinfo.xml");
			if (n >= 0) pp_port_gameinfo_scan(f.buf, (size_t)n, from_game, &f);
		}
	}
	rc = f.failed ? -1 : f.found_n;
out:
	free(f.scripts);
	free(f.folders);
	free(f.names);
	free(f.buf);
	return rc;
}
