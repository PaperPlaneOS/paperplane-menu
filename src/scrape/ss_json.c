/* SPDX-License-Identifier: GPL-3.0-or-later */
/* pp-scrape: a small strict JSON reader (ss_json.h). */
#include <stdarg.h>
#include <stdint.h>
#include <string.h>

#include "ss_json.h"

struct p {
	const char *s;
	int len, pos;
	struct ssj_tok *tok;
	int cap, n;
	const struct ssj_pick *pick; /* or NULL */
};

static void ws(struct p *p)
{
	while (p->pos < p->len && (p->s[p->pos] == ' ' || p->s[p->pos] == '\t' || p->s[p->pos] == '\n' || p->s[p->pos] == '\r'))
		p->pos++;
}

static int hex4(const char *s, unsigned *v)
{
	*v = 0;
	for (int i = 0; i < 4; i++) {
		char c = s[i];
		unsigned d = c >= '0' && c <= '9' ? (unsigned)(c - '0') : c >= 'a' && c <= 'f' ? (unsigned)(c - 'a' + 10)
		           : c >= 'A' && c <= 'F' ? (unsigned)(c - 'A' + 10) : 16u;
		if (d > 15) return -1;
		*v = *v * 16 + d;
	}
	return 0;
}

static int new_tok(struct p *p, int type, int start)
{
	if (p->n >= p->cap) return -1;
	struct ssj_tok *t = &p->tok[p->n];
	t->type = type;
	t->start = start;
	t->end = start;
	t->next = p->n + 1;
	t->count = 0;
	return p->n++;
}

/* A string at pos (its opening quote): checked, its token made. */
static int string(struct p *p)
{
	int t = new_tok(p, SSJ_STRING, p->pos + 1);
	if (t < 0) return -1;
	for (p->pos++; p->pos < p->len; p->pos++) {
		unsigned char c = (unsigned char)p->s[p->pos];
		if (c == '"') {
			p->tok[t].end = p->pos++;
			return t;
		}
		if (c < 0x20) return -1;
		if (c == '\\') {
			if (++p->pos >= p->len) return -1;
			switch (p->s[p->pos]) {
			case '"': case '\\': case '/': case 'b': case 'f': case 'n': case 'r': case 't': break;
			case 'u': {
				unsigned v;
				if (p->pos + 4 >= p->len || hex4(p->s + p->pos + 1, &v)) return -1;
				p->pos += 4;
				break;
			}
			default: return -1;
			}
		}
	}
	return -1;
}

static int prim(struct p *p)
{
	int start = p->pos;
	while (p->pos < p->len && p->s[p->pos] && strchr("+-0123456789.eEtruefalsn", p->s[p->pos])) p->pos++;
	if (p->pos == start) return -1;
	int n = p->pos - start;
	const char *s = p->s + start;
	if (!((n == 4 && !memcmp(s, "true", 4)) || (n == 5 && !memcmp(s, "false", 5)) || (n == 4 && !memcmp(s, "null", 4)))) {
		/* a number: digits, one optional sign, point and exponent */
		int i = 0, digits = 0;
		if (s[i] == '-') i++;
		while (i < n && s[i] >= '0' && s[i] <= '9') { i++; digits++; }
		if (i < n && s[i] == '.') {
			i++;
			while (i < n && s[i] >= '0' && s[i] <= '9') i++;
		}
		if (i < n && (s[i] == 'e' || s[i] == 'E')) {
			i++;
			if (i < n && (s[i] == '+' || s[i] == '-')) i++;
			while (i < n && s[i] >= '0' && s[i] <= '9') i++;
		}
		if (!digits || i != n) return -1;
	}
	int t = new_tok(p, SSJ_PRIM, start);
	if (t < 0) return -1;
	p->tok[t].end = p->pos;
	return t;
}

/* The place in the thinned lists of the key at token t, or -1. */
static int list_of(const struct p *p, int t)
{
	size_t n = (size_t)(p->tok[t].end - p->tok[t].start);
	for (int i = 0; p->pick && p->pick->lists[i]; i++)
		if (strlen(p->pick->lists[i]) == n && !memcmp(p->s + p->tok[t].start, p->pick->lists[i], n)) return i;
	return -1;
}

/* list: when the value is an array, the list it is (list_of), or -1. */
static int value(struct p *p, int depth, int list)
{
	ws(p);
	if (p->pos >= p->len || depth > SSJ_DEPTH) return -1;
	char c = p->s[p->pos];
	if (c == '"') return string(p);
	if (c != '{' && c != '[') return prim(p);
	int obj = c == '{';
	int t = new_tok(p, obj ? SSJ_OBJECT : SSJ_ARRAY, p->pos);
	if (t < 0) return -1;
	p->pos++;
	ws(p);
	if (p->pos < p->len && p->s[p->pos] == (obj ? '}' : ']')) {
		p->pos++;
	} else {
		for (;;) {
			int key = -1;
			if (obj) {
				ws(p);
				if (p->pos >= p->len || p->s[p->pos] != '"' || (key = string(p)) < 0) return -1;
				ws(p);
				if (p->pos >= p->len || p->s[p->pos++] != ':') return -1;
			}
			int v = value(p, depth + 1, obj ? list_of(p, key) : -1);
			if (v < 0) return -1;
			const struct ssj sofar = { p->s, p->tok, p->n };
			if (!obj && list >= 0 && !p->pick->keep(p->pick->arg, &sofar, list, v)) p->n = v;
			else p->tok[t].count++;
			ws(p);
			if (p->pos >= p->len) return -1;
			char d = p->s[p->pos++];
			if (d == ',') continue;
			if (d == (obj ? '}' : ']')) break;
			return -1;
		}
	}
	p->tok[t].end = p->pos;
	p->tok[t].next = p->n;
	return t;
}

int ssj_parse(struct ssj *j, const char *text, size_t len, struct ssj_tok *tok, int cap)
{
	return ssj_parse_pick(j, text, len, tok, cap, NULL);
}

int ssj_parse_pick(struct ssj *j, const char *text, size_t len, struct ssj_tok *tok, int cap, const struct ssj_pick *pick)
{
	struct p p = { text, (int)len, 0, tok, cap, 0, pick };
	j->text = text;
	j->tok = tok;
	j->ntok = 0;
	if (len > (size_t)INT32_MAX / 2) return -1;
	if (len >= 3 && !memcmp(text, "\xef\xbb\xbf", 3)) p.pos = 3; /* a UTF-8 byte order mark */
	if (value(&p, 0, -1) != 0) return -1;
	ws(&p);
	if (p.pos != p.len) return -1;
	j->ntok = p.n;
	return 0;
}

/* The raw bytes of a string token equal s when decoded: compared without escapes, which keys never have. */
static int key_is(const struct ssj *j, int t, const char *s)
{
	size_t n = strlen(s);
	return j->tok[t].type == SSJ_STRING && (size_t)(j->tok[t].end - j->tok[t].start) == n && !memcmp(j->text + j->tok[t].start, s, n);
}

int ssj_get(const struct ssj *j, int obj, const char *key)
{
	if (obj < 0 || obj >= j->ntok || j->tok[obj].type != SSJ_OBJECT) return -1;
	int k = obj + 1;
	for (int i = 0; i < j->tok[obj].count; i++) {
		int v = j->tok[k].next;
		if (key_is(j, k, key)) return v;
		k = j->tok[v].next;
	}
	return -1;
}

int ssj_path(const struct ssj *j, int obj, ...)
{
	va_list ap;
	va_start(ap, obj);
	const char *k;
	while (obj >= 0 && (k = va_arg(ap, const char *)) != NULL) obj = ssj_get(j, obj, k);
	va_end(ap);
	return obj;
}

int ssj_item(const struct ssj *j, int arr, int i)
{
	if (arr < 0 || arr >= j->ntok || j->tok[arr].type != SSJ_ARRAY || i < 0 || i >= j->tok[arr].count) return -1;
	int t = arr + 1;
	while (i-- > 0) t = j->tok[t].next;
	return t;
}

static size_t put_utf8(char *o, unsigned cp)
{
	if (cp < 0x80) { o[0] = (char)cp; return 1; }
	if (cp < 0x800) { o[0] = (char)(0xC0 | cp >> 6); o[1] = (char)(0x80 | (cp & 0x3F)); return 2; }
	if (cp < 0x10000) {
		o[0] = (char)(0xE0 | cp >> 12); o[1] = (char)(0x80 | (cp >> 6 & 0x3F)); o[2] = (char)(0x80 | (cp & 0x3F));
		return 3;
	}
	o[0] = (char)(0xF0 | cp >> 18); o[1] = (char)(0x80 | (cp >> 12 & 0x3F)); o[2] = (char)(0x80 | (cp >> 6 & 0x3F));
	o[3] = (char)(0x80 | (cp & 0x3F));
	return 4;
}

int ssj_str(const struct ssj *j, int t, char *out, size_t cap)
{
	if (!cap) return -1;
	out[0] = 0;
	if (t < 0 || t >= j->ntok || (j->tok[t].type != SSJ_STRING && j->tok[t].type != SSJ_PRIM)) return -1;
	const char *s = j->text + j->tok[t].start, *e = j->text + j->tok[t].end;
	size_t n = 0;
	while (s < e) {
		char tmp[4];
		size_t k;
		if (*s != '\\') {
			/* one UTF-8 character whole */
			unsigned char c = (unsigned char)*s;
			k = c < 0x80 ? 1 : c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
			if ((size_t)(e - s) < k) k = (size_t)(e - s);
			memcpy(tmp, s, k);
			s += k;
		} else {
			s++;
			char c = *s++;
			unsigned cp = 0;
			switch (c) {
			case 'b': cp = '\b'; break;
			case 'f': cp = '\f'; break;
			case 'n': cp = '\n'; break;
			case 'r': cp = '\r'; break;
			case 't': cp = '\t'; break;
			case 'u': {
				hex4(s, &cp);
				s += 4;
				if (cp >= 0xD800 && cp < 0xDC00 && e - s >= 6 && s[0] == '\\' && s[1] == 'u') {
					unsigned lo;
					if (!hex4(s + 2, &lo) && lo >= 0xDC00 && lo < 0xE000) {
						cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
						s += 6;
					}
				}
				if (cp >= 0xD800 && cp < 0xE000) cp = 0xFFFD; /* a lone surrogate */
				break;
			}
			default: cp = (unsigned char)c; break;
			}
			k = put_utf8(tmp, cp);
		}
		if (n + k >= cap) break;
		memcpy(out + n, tmp, k);
		n += k;
	}
	out[n] = 0;
	return (int)n;
}

int ssj_eq(const struct ssj *j, int t, const char *s)
{
	char b[256];
	int n = ssj_str(j, t, b, sizeof b);
	return n >= 0 && (size_t)n < sizeof b - 1 && !strcmp(b, s);
}

int ssj_long(const struct ssj *j, int t, long long *v)
{
	char b[32];
	if (ssj_str(j, t, b, sizeof b) <= 0) return -1;
	const char *s = b;
	int neg = *s == '-';
	if (neg) s++;
	if (!*s) return -1;
	long long x = 0;
	for (; *s; s++) {
		if (*s < '0' || *s > '9' || x > 100000000000000LL) return -1;
		x = x * 10 + (*s - '0');
	}
	*v = neg ? -x : x;
	return 0;
}
