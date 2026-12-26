/* SPDX-License-Identifier: GPL-3.0-or-later */
/* pp-scrape: gamelist.xml merged rather than rewritten (ss_gamelist.h). */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "ss_gamelist.h"
#include "ss_util.h"

#define GL_DEPTH 64
#define GL_EMPTY_FILE "<?xml version=\"1.0\"?>\n<gameList>\n</gameList>\n"

/* ---- the tokens ---- */

enum { X_END, X_TEXT, X_OPEN, X_CLOSE, X_EMPTY, X_SKIP, X_CDATA, X_ERR };

struct xs {
	const char *s;
	size_t len, pos;
};

static int name_char(unsigned char c, int first)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == ':' || c >= 0x80 ||
	       (!first && ((c >= '0' && c <= '9') || c == '-' || c == '.'));
}

/* Entities in text or an attribute's value: the five named ones and numeric references only. */
static int entities_ok(const char *s, size_t n)
{
	if (memchr(s, '<', n)) return 0;
	const char *end = s + n;
	for (const char *t = s; (t = memchr(t, '&', (size_t)(end - t)));) {
		const char *e = memchr(t, ';', (size_t)(end - t));
		if (!e) return 0;
		size_t k = (size_t)(e - t) + 1;
		int ok = (k == 5 && !memcmp(t, "&amp;", 5)) || (k == 4 && (!memcmp(t, "&lt;", 4) || !memcmp(t, "&gt;", 4))) ||
		         (k == 6 && (!memcmp(t, "&quot;", 6) || !memcmp(t, "&apos;", 6)));
		if (!ok && k >= 4 && t[1] == '#') {
			size_t d = 2;
			int hex = t[2] == 'x';
			if (hex) d++;
			ok = d < k - 1;
			for (; d < k - 1 && ok; d++) {
				char c = t[d];
				ok = (c >= '0' && c <= '9') || (hex && ((c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')));
			}
		}
		if (!ok) return 0;
		t = e + 1;
	}
	return 1;
}

/* The next token from x->pos: its kind, its bytes [*a, *b) and for a tag its name. */
static int xnext(struct xs *x, size_t *a, size_t *b, const char **name, size_t *nlen)
{
	const char *s = x->s;
	size_t n = x->len, p = x->pos;
	*a = p;
	if (p >= n) return X_END;
	if (s[p] != '<') {
		const char *lt = memchr(s + p, '<', n - p);
		size_t e = lt ? (size_t)(lt - s) : n;
		if (!entities_ok(s + p, e - p)) return X_ERR;
		*b = x->pos = e;
		return X_TEXT;
	}
	if (n - p >= 4 && !memcmp(s + p, "<!--", 4)) {
		const char *e = NULL;
		for (size_t i = p + 4; i + 3 <= n; i++)
			if (!memcmp(s + i, "-->", 3)) { e = s + i; break; }
		if (!e) return X_ERR;
		*b = x->pos = (size_t)(e - s) + 3;
		return X_SKIP;
	}
	if (n - p >= 9 && !memcmp(s + p, "<![CDATA[", 9)) {
		const char *e = NULL;
		for (size_t i = p + 9; i + 3 <= n; i++)
			if (!memcmp(s + i, "]]>", 3)) { e = s + i; break; }
		if (!e) return X_ERR;
		*b = x->pos = (size_t)(e - s) + 3;
		return X_CDATA;
	}
	if (n - p >= 2 && s[p + 1] == '?') {
		const char *e = NULL;
		for (size_t i = p + 2; i + 2 <= n; i++)
			if (!memcmp(s + i, "?>", 2)) { e = s + i; break; }
		if (!e) return X_ERR;
		*b = x->pos = (size_t)(e - s) + 2;
		return X_SKIP;
	}
	if (n - p >= 2 && s[p + 1] == '!') return X_ERR; /* DOCTYPE and other declarations */
	int close = n - p >= 2 && s[p + 1] == '/';
	size_t i = p + 1 + (size_t)close;
	if (i >= n || !name_char((unsigned char)s[i], 1)) return X_ERR;
	*name = s + i;
	while (i < n && name_char((unsigned char)s[i], 0)) i++;
	*nlen = (size_t)(s + i - *name);
	for (;;) {
		while (i < n && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) i++;
		if (i >= n) return X_ERR;
		if (s[i] == '>') {
			*b = x->pos = i + 1;
			return close ? X_CLOSE : X_OPEN;
		}
		if (!close && s[i] == '/' && i + 1 < n && s[i + 1] == '>') {
			*b = x->pos = i + 2;
			return X_EMPTY;
		}
		if (close || !name_char((unsigned char)s[i], 1)) return X_ERR;
		while (i < n && name_char((unsigned char)s[i], 0)) i++;
		while (i < n && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) i++;
		if (i >= n || s[i] != '=') return X_ERR;
		i++;
		while (i < n && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) i++;
		if (i >= n || (s[i] != '"' && s[i] != '\'')) return X_ERR;
		const char *q = memchr(s + i + 1, s[i], n - i - 1);
		if (!q || !entities_ok(s + i + 1, (size_t)(q - (s + i + 1)))) return X_ERR;
		i = (size_t)(q - s) + 1;
	}
}

static int is(const char *name, size_t nlen, const char *want)
{
	return strlen(want) == nlen && !memcmp(name, want, nlen);
}

/* Text with entities into out (cap bytes, terminated). */
static void decode(const char *s, size_t n, char *out, size_t cap, size_t *at)
{
	size_t o = *at;
	for (size_t i = 0; i < n && o + 4 < cap; i++) {
		if (s[i] != '&') { /* up to the next one, or as much as fits */
			size_t run = n - i < cap - 4 - o ? n - i : cap - 4 - o;
			const char *amp = memchr(s + i, '&', run);
			if (amp) run = (size_t)(amp - (s + i));
			memcpy(out + o, s + i, run);
			o += run;
			i += run - 1;
			continue;
		}
		const char *e = memchr(s + i, ';', n - i);
		if (!e) break;
		size_t k = (size_t)(e - (s + i));
		const char *t = s + i + 1;
		unsigned long cp = 0;
		if (k == 4 && !memcmp(t, "amp", 3)) cp = '&';
		else if (k == 3 && !memcmp(t, "lt", 2)) cp = '<';
		else if (k == 3 && !memcmp(t, "gt", 2)) cp = '>';
		else if (k == 5 && !memcmp(t, "quot", 4)) cp = '"';
		else if (k == 5 && !memcmp(t, "apos", 4)) cp = '\'';
		else if (t[0] == '#') cp = t[1] == 'x' ? strtoul(t + 2, NULL, 16) : strtoul(t + 1, NULL, 10);
		if (cp == 0 || cp > 0x10FFFF) cp = 0xFFFD;
		if (cp < 0x80) out[o++] = (char)cp;
		else if (cp < 0x800) { out[o++] = (char)(0xC0 | cp >> 6); out[o++] = (char)(0x80 | (cp & 0x3F)); }
		else if (cp < 0x10000) {
			out[o++] = (char)(0xE0 | cp >> 12); out[o++] = (char)(0x80 | (cp >> 6 & 0x3F)); out[o++] = (char)(0x80 | (cp & 0x3F));
		} else {
			out[o++] = (char)(0xF0 | cp >> 18); out[o++] = (char)(0x80 | (cp >> 12 & 0x3F));
			out[o++] = (char)(0x80 | (cp >> 6 & 0x3F)); out[o++] = (char)(0x80 | (cp & 0x3F));
		}
		i += k;
	}
	out[o] = 0;
	*at = o;
}

static const char *key_of(const char *path)
{
	while (path[0] == '.' && path[1] == '/') path += 2;
	return path;
}

/* ---- the file ---- */

static int add_game(struct gamelist *g, const char *path, size_t start, size_t end)
{
	if (g->n == g->cap) {
		int cap = g->cap ? g->cap * 2 : 64;
		struct gl_game *ng = realloc(g->games, (size_t)cap * sizeof *ng);
		if (!ng) return -1;
		g->games = ng;
		g->cap = cap;
	}
	struct gl_game *e = &g->games[g->n];
	memset(e, 0, sizeof *e);
	e->path = strdup(key_of(path));
	if (!e->path) return -1;
	e->start = start;
	e->end = end;
	g->n++;
	return 0;
}

/* gl_parse of text, which is g's from here on: len bytes, with room for one more. */
static int parse_own(struct gamelist *g, char *text, size_t len)
{
	memset(g, 0, sizeof *g);
	g->text = text;
	g->text[len] = 0;
	g->len = len;
	if (memchr(text, 0, len)) goto bad;
	struct xs x = { g->text, len, 0 };
	if (len >= 3 && !memcmp(text, "\xef\xbb\xbf", 3)) x.pos = 3;
	const char *stack[GL_DEPTH];
	size_t slen[GL_DEPTH];
	int depth = 0, root = 0, closed = 0, in_path = 0, game = 0;
	size_t game_start = 0, at = 0;
	char path[1024] = "";
	for (;;) {
		size_t a, b, nlen = 0;
		const char *name = NULL;
		int k = xnext(&x, &a, &b, &name, &nlen);
		if (k == X_END) break;
		if (k == X_ERR) goto bad;
		if (k == X_TEXT || k == X_CDATA) {
			if (depth == 0) {
				if (k == X_CDATA) goto bad;
				for (size_t i = a; i < b; i++)
					if (g->text[i] != ' ' && g->text[i] != '\t' && g->text[i] != '\n' && g->text[i] != '\r') goto bad;
			}
			if (in_path) {
				if (k == X_TEXT) decode(g->text + a, b - a, path, sizeof path, &at);
				else if (b - a - 12 < sizeof path - at) {
					memcpy(path + at, g->text + a + 9, b - a - 12);
					at += b - a - 12;
					path[at] = 0;
				}
			}
			continue;
		}
		if (k == X_SKIP) continue;
		if (k == X_OPEN || k == X_EMPTY) {
			if (depth == 0) {
				if (root || closed || k == X_EMPTY || !is(name, nlen, "gameList")) goto bad;
				root = 1;
			} else if (depth == 1 && is(name, nlen, "game")) {
				game = 1;
				game_start = a;
				path[0] = 0;
				at = 0;
				if (k == X_EMPTY) game = 0; /* no path: kept as text */
			} else if (depth == 2 && game && k == X_OPEN && is(name, nlen, "path")) {
				in_path = 1;
				path[0] = 0;
				at = 0;
			}
			if (k == X_OPEN) {
				if (depth >= GL_DEPTH) goto bad;
				stack[depth] = name;
				slen[depth] = nlen;
				depth++;
			}
			continue;
		}
		/* X_CLOSE */
		if (!depth || slen[depth - 1] != nlen || memcmp(stack[depth - 1], name, nlen)) goto bad;
		depth--;
		if (depth == 2 && in_path) in_path = 0;
		if (depth == 1 && game) {
			game = 0;
			if (path[0] && add_game(g, path, game_start, b)) goto bad;
		}
		if (depth == 0) {
			g->close_at = a;
			closed = 1;
		}
	}
	if (!closed || depth) goto bad;
	return 0;
bad:
	gl_free(g);
	return -1;
}

int gl_parse(struct gamelist *g, const char *text, size_t len)
{
	memset(g, 0, sizeof *g);
	char *own = len > GL_MAX ? NULL : malloc(len + 1);
	if (!own) return -1;
	memcpy(own, text, len);
	return parse_own(g, own, len);
}

int gl_load(struct gamelist *g, const char *path)
{
	memset(g, 0, sizeof *g);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return errno == ENOENT ? gl_parse(g, GL_EMPTY_FILE, strlen(GL_EMPTY_FILE)) : -1;
	struct stat st;
	if (fstat(fd, &st) || !S_ISREG(st.st_mode) || (uint64_t)st.st_size > GL_MAX) {
		close(fd);
		return -1;
	}
	size_t n = (size_t)st.st_size;
	char *b = malloc(n + 1);
	if (!b) {
		close(fd);
		return -1;
	}
	size_t got = 0;
	while (got < n) {
		ssize_t r = read(fd, b + got, n - got);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) break;
		got += (size_t)r;
	}
	close(fd);
	if (got == n) return parse_own(g, b, n);
	free(b);
	return -1;
}

int gl_find(const struct gamelist *g, const char *rel)
{
	rel = key_of(rel);
	for (int i = 0; i < g->n; i++)
		if (!strcmp(g->games[i].path, rel)) return i;
	return -1;
}

static const char *block_of(const struct gamelist *g, int idx, size_t *len)
{
	const struct gl_game *e = &g->games[idx];
	if (e->block) {
		*len = strlen(e->block);
		return e->block;
	}
	*len = e->end - e->start;
	return g->text + e->start;
}

/* A direct child element tag of the entry in s (n bytes): its whole span [*ea, *eb), its content [*ca, *cb) (equal for
 * <tag/>). 1 when found, 0 when not, -1 when the entry cannot be read. */
static int child(const char *s, size_t n, const char *tag, size_t *ea, size_t *eb, size_t *ca, size_t *cb, int *empty)
{
	struct xs x = { s, n, 0 };
	int depth = 0, open = 0; /* open: found, its end tag to come */
	for (;;) {
		size_t a, b, nlen = 0;
		const char *name = NULL;
		int k = xnext(&x, &a, &b, &name, &nlen);
		if (k == X_END) return 0;
		if (k == X_ERR) return -1;
		if (k == X_OPEN) {
			if (depth == 1 && !open && is(name, nlen, tag)) {
				*ea = a;
				*ca = b;
				open = 1;
			}
			depth++;
		} else if (k == X_EMPTY) {
			if (depth == 1 && !open && is(name, nlen, tag)) {
				*ea = a;
				*eb = *ca = *cb = b;
				*empty = 1;
				return 1; /* the rest was read when the file was */
			}
		} else if (k == X_CLOSE) {
			depth--;
			if (depth == 1 && open && is(name, nlen, tag)) {
				*cb = a;
				*eb = b;
				*empty = 0;
				return 1;
			}
		}
	}
}

int gl_has(const struct gamelist *g, int idx, const char *tag)
{
	if (idx < 0 || idx >= g->n) return 0;
	size_t n, ea, eb, ca, cb;
	int empty;
	const char *s = block_of(g, idx, &n);
	if (child(s, n, tag, &ea, &eb, &ca, &cb, &empty) != 1) return 0;
	for (size_t i = ca; i < cb; i++)
		if (s[i] != ' ' && s[i] != '\t' && s[i] != '\n' && s[i] != '\r') return 1;
	return 0;
}

void gl_values(const struct gamelist *g, int idx, struct gl_out *v, int n)
{
	int left = 0, depth = 0;
	for (int i = 0; i < n; i++) {
		v[i].len = 0;
		v[i].found = !v[i].cap;
		if (v[i].cap) v[i].out[0] = 0;
		left += !v[i].found;
	}
	if (idx < 0 || idx >= g->n) return;
	struct xs x = { NULL, 0, 0 };
	x.s = block_of(g, idx, &x.len);
	struct gl_out *in = NULL; /* the element the walk is in: its text and CDATA sections, those of elements inside it too */
	while (left || in) {
		size_t a, b, nlen = 0;
		const char *name = NULL;
		const int k = xnext(&x, &a, &b, &name, &nlen);
		if (k == X_END || k == X_ERR) return;
		if (k == X_TEXT && in) {
			decode(x.s + a, b - a, in->out, in->cap, &in->len);
		} else if (k == X_CDATA && in) {
			size_t len = b - a - 12;
			if (len > in->cap - 1 - in->len) len = in->cap - 1 - in->len;
			memcpy(in->out + in->len, x.s + a + 9, len);
			in->len += len;
			in->out[in->len] = 0;
		} else if (k == X_OPEN || k == X_EMPTY) {
			for (int i = 0; depth == 1 && i < n; i++) {
				if (v[i].found || !is(name, nlen, v[i].tag)) continue;
				v[i].found = 1;
				left--;
				if (k == X_OPEN) in = &v[i];
				break;
			}
			depth += k == X_OPEN;
		} else if (k == X_CLOSE && --depth == 1) {
			in = NULL;
		}
	}
}

size_t gl_value(const struct gamelist *g, int idx, const char *tag, char *out, size_t cap)
{
	struct gl_out v = { .tag = tag, .out = out, .cap = cap };
	gl_values(g, idx, &v, 1);
	return v.len;
}

void gl_escape(const char *s, char *out, size_t cap)
{
	size_t o = 0;
	for (; *s && o + 7 < cap; s++) {
		unsigned char c = (unsigned char)*s;
		const char *r = c == '&' ? "&amp;" : c == '<' ? "&lt;" : c == '>' ? "&gt;" : c == '"' ? "&quot;" : NULL;
		if (r) {
			size_t k = strlen(r);
			memcpy(out + o, r, k);
			o += k;
		} else if (c >= 0x20 || c == '\t' || c == '\n') {
			out[o++] = (char)c;
		}
	}
	out[o] = 0;
}

/* s[0..a) + ins + s[b..n) as a new string. */
static char *splice(const char *s, size_t n, size_t a, size_t b, const char *ins)
{
	size_t k = strlen(ins);
	char *r = malloc(n - (b - a) + k + 1);
	if (!r) return NULL;
	memcpy(r, s, a);
	memcpy(r + a, ins, k);
	memcpy(r + a + k, s + b, n - b);
	r[n - (b - a) + k] = 0;
	return r;
}

int gl_set(struct gamelist *g, const char *rel, const char *attrs, const struct gl_field *f, int nf, int overwrite)
{
	rel = key_of(rel);
	int idx = gl_find(g, rel);
	size_t esc_cap = 1;
	for (int i = 0; i < nf; i++)
		if (f[i].value) esc_cap += strlen(f[i].value) * 6;
	esc_cap += strlen(rel) * 6 + 64;
	char *esc = malloc(esc_cap), *piece = malloc(esc_cap + 64);
	if (!esc || !piece) {
		free(esc);
		free(piece);
		return -1;
	}
	if (idx < 0) {
		/* a new entry, its fields in order after its path */
		gl_escape(rel, esc, esc_cap);
		size_t cap = esc_cap * 2 + 256 + (attrs ? strlen(attrs) : 0);
		char *blk = malloc(cap);
		if (!blk || add_game(g, rel, g->close_at, g->close_at)) {
			free(blk);
			free(esc);
			free(piece);
			return -1;
		}
		size_t o = (size_t)snprintf(blk, cap, "\t<game%s%s>\n\t\t<path>./%s</path>\n", attrs ? " " : "", attrs ? attrs : "", esc);
		for (int i = 0; i < nf; i++) {
			if (!f[i].value || !f[i].value[0]) continue;
			gl_escape(f[i].value, esc, esc_cap);
			o += (size_t)snprintf(blk + o, cap - o, "\t\t<%s>%s</%s>\n", f[i].tag, esc, f[i].tag);
		}
		snprintf(blk + o, cap - o, "\t</game>\n");
		g->games[g->n - 1].block = blk;
		g->games[g->n - 1].added = 1;
		g->changed = 1;
		free(esc);
		free(piece);
		return 0;
	}
	for (int i = 0; i < nf; i++) {
		if (!f[i].value || !f[i].value[0]) continue;
		size_t n, ea, eb, ca, cb;
		int empty;
		const char *s = block_of(g, idx, &n);
		int c = child(s, n, f[i].tag, &ea, &eb, &ca, &cb, &empty);
		if (c < 0) break;
		if (c == 1 && !overwrite && gl_has(g, idx, f[i].tag)) continue;
		gl_escape(f[i].value, esc, esc_cap);
		char *nb;
		if (c == 1 && !empty) {
			nb = splice(s, n, ca, cb, esc);
		} else if (c == 1) {
			snprintf(piece, esc_cap + 64, "<%s>%s</%s>", f[i].tag, esc, f[i].tag);
			nb = splice(s, n, ea, eb, piece);
		} else {
			/* before </game>: on a line of its own, indented one step more than it */
			size_t close = n;
			while (close > 0 && memcmp(s + close - 1, "<", 1)) close--;
			if (!close) break;
			close--;
			size_t line = close;
			while (line > 0 && (s[line - 1] == ' ' || s[line - 1] == '\t')) line--;
			if (line > 0 && s[line - 1] == '\n') {
				int ind = (int)(close - line);
				snprintf(piece, esc_cap + 64, "%.*s\t<%s>%s</%s>\n", ind, s + line, f[i].tag, esc, f[i].tag);
				nb = splice(s, n, line, line, piece);
			} else {
				snprintf(piece, esc_cap + 64, "<%s>%s</%s>", f[i].tag, esc, f[i].tag);
				nb = splice(s, n, close, close, piece);
			}
		}
		if (!nb) {
			free(esc);
			free(piece);
			return -1;
		}
		free(g->games[idx].block);
		g->games[idx].block = nb;
		g->changed = 1;
	}
	free(esc);
	free(piece);
	return 0;
}

char *gl_text(const struct gamelist *g, size_t *len)
{
	size_t total = g->len + 1;
	for (int i = 0; i < g->n; i++)
		if (g->games[i].block) total += strlen(g->games[i].block);
	char *out = malloc(total);
	if (!out) return NULL;
	size_t o = 0, pos = 0;
	for (int i = 0; i < g->n; i++) {
		const struct gl_game *e = &g->games[i];
		if (e->added) continue;
		memcpy(out + o, g->text + pos, e->start - pos);
		o += e->start - pos;
		size_t n;
		const char *s = block_of(g, i, &n);
		memcpy(out + o, s, n);
		o += n;
		pos = e->end;
	}
	memcpy(out + o, g->text + pos, g->close_at - pos);
	o += g->close_at - pos;
	for (int i = 0; i < g->n; i++) {
		if (!g->games[i].added) continue;
		size_t n = strlen(g->games[i].block);
		memcpy(out + o, g->games[i].block, n);
		o += n;
	}
	memcpy(out + o, g->text + g->close_at, g->len - g->close_at);
	o += g->len - g->close_at;
	out[o] = 0;
	*len = o;
	return out;
}

int gl_save(struct gamelist *g, const char *path)
{
	size_t n;
	char *t = gl_text(g, &n);
	if (!t) return -1;
	int r = ss_write_file(path, t, n);
	free(t);
	if (r == 0) g->changed = 0;
	return r;
}

void gl_free(struct gamelist *g)
{
	for (int i = 0; i < g->n; i++) {
		free(g->games[i].path);
		free(g->games[i].block);
	}
	free(g->games);
	free(g->text);
	memset(g, 0, sizeof *g);
}
