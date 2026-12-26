/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu and pp-scrape: a system's info index (ppinfo.h). */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "ppinfo.h"
#include "ss_util.h"

static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, v); put16(p + 2, v >> 16); }
static void put64(uint8_t *p, uint64_t v) { put32(p, (uint32_t)v); put32(p + 4, (uint32_t)(v >> 32)); }
static uint32_t get16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t get32(const uint8_t *p) { return get16(p) | get16(p + 2) << 16; }
static uint64_t get64(const uint8_t *p) { return get32(p) | (uint64_t)get32(p + 4) << 32; }

static uint32_t fnv(const uint8_t *p, size_t n)
{
	uint32_t h = 2166136261u;
	for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 16777619u;
	return h;
}

int ppi_rating(const char *text)
{
	const char *s = text;
	while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++;
	if (!*s) return PPI_NO_RATING;
	/* A decimal 0..1 in thousandths: digits, at most one point, nothing else but trailing white space. */
	long whole = 0, frac = 0, scale = 1000;
	int digits = 0, point = 0;
	for (; *s; s++) {
		if (*s >= '0' && *s <= '9') {
			digits++;
			if (!point) {
				whole = whole * 10 + (*s - '0');
				if (whole > 1) return PPI_NO_RATING;
			} else if (scale > 1) {
				scale /= 10;
				frac += (*s - '0') * scale;
			}
		} else if (*s == '.' && !point) {
			point = 1;
		} else {
			break;
		}
	}
	while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++;
	if (*s || !digits) return PPI_NO_RATING;
	long milli = whole * 1000 + frac;
	if (milli > 1000) return PPI_NO_RATING;
	return (int)((milli + 50) / 100); /* tenths of the rating: half stars, rounded half up */
}

int ppi_year(const char *text)
{
	const char *s = text;
	while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++;
	int y = 0;
	for (int i = 0; i < 4; i++) {
		if (s[i] < '0' || s[i] > '9') return 0;
		y = y * 10 + (s[i] - '0');
	}
	const char next = s[4];
	if (y < 1000 || !(next == 0 || (next >= '0' && next <= '9') || next == 'T' || next == '-' || next == ' ' ||
	                  next == '\t' || next == '\n' || next == '\r'))
		return 0;
	return y;
}

/* The bytes of the UTF-8 character starting at s[0] (1 for a byte that does not start one). */
static size_t char_len(unsigned char c)
{
	return c < 0xC0 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
}

/* How many of the 8 bytes at s are kept as they are after a character that is no space: all of them, 7 when the last is
 * a space (what follows it decides), 0 when one is not plain ASCII or two spaces meet. */
static size_t plain_run(const char *s)
{
	const uint64_t ones = 0x0101010101010101u, high = ones * 0x80;
	uint64_t w;
	memcpy(&w, s, 8);
	if (((w - ones * 0x20) | w | (w + ones)) & high) return 0; /* a byte below ' ', or above '~' */
	const uint64_t spaces = ~((w ^ ones * 0x20) + ones * 0x7F) & high;
	return spaces & spaces >> 8 ? 0 : s[7] == ' ' ? 7 : 8;
}

size_t ppi_clean_text(const char *in, size_t len, char *out, size_t cap)
{
	size_t o = 0, max = cap ? cap - 1 : 0;
	if (max > PPI_TEXT_MAX) max = PPI_TEXT_MAX;
	int newlines = 0, space = 0;
	for (size_t i = 0; i < len;) {
		unsigned char c = (unsigned char)in[i];
		if (c == '\r' || c == '\n') {
			if (c == '\r' && i + 1 < len && in[i + 1] == '\n') i++;
			i++;
			newlines++;
			space = 0;
			continue;
		}
		if (c < 0x20 || c == 0x7F || c == ' ') {
			i++;
			space = 1;
			continue;
		}
		size_t k = char_len(c);
		if (i + k > len) k = len - i;
		/* What came before it: nothing at the start, else the line ends (one empty line at most) or one space. */
		const char *gap = !o ? "" : newlines >= 2 ? "\n\n" : newlines ? "\n" : space ? " " : "";
		size_t g = strlen(gap);
		if (o + g + k > max) break;
		memcpy(out + o, gap, g);
		o += g;
		memcpy(out + o, in + i, k);
		o += k;
		i += k;
		/* The rest of a plain word, and plain words one space apart: eight bytes at a time, then one. */
		for (size_t n; len - i >= 8 && max - o >= 8 && (n = plain_run(in + i)); i += n, o += n) memcpy(out + o, in + i, 8);
		for (; i < len && o < max; out[o++] = in[i++]) {
			if (in[i] > ' ' && in[i] < 0x7F) continue;
			if (in[i] != ' ' || o + 1 >= max || i + 1 >= len || in[i + 1] <= ' ' || in[i + 1] >= 0x7F) break;
		}
		newlines = space = 0;
	}
	if (cap) out[o] = 0;
	return o;
}

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c; }

const char *ppi_key(const char *path, size_t *len)
{
	const char *p = path;
	if (*p == '/') {
		/* "/<anything>/roms/<sys>/rest": rest; else the last part. */
		const char *rest = NULL;
		for (const char *q = p; *q; q++) {
			if (q[0] != '/' || lower(q[1]) != 'r' || lower(q[2]) != 'o' || lower(q[3]) != 'm' || lower(q[4]) != 's' || q[5] != '/')
				continue;
			const char *sys = strchr(q + 6, '/');
			if (sys) {
				rest = sys + 1;
				break;
			}
		}
		if (!rest) {
			rest = strrchr(p, '/') + 1;
		}
		p = rest;
	}
	while (p[0] == '.' && p[1] == '/') p += 2;
	*len = strlen(p);
	return p;
}

int ppi_cmp(const char *a, size_t alen, const char *b, size_t blen)
{
	size_t n = alen < blen ? alen : blen;
	for (size_t i = 0; i < n; i++) {
		int x = lower((unsigned char)a[i]), y = lower((unsigned char)b[i]);
		if (x != y) return x < y ? -1 : 1;
	}
	return alen < blen ? -1 : alen > blen ? 1 : 0;
}

/* ---- making ---- */

/* What a name's character at in (k bytes, k 2 or 3) is kept as when the menu's Latin fonts lack it: plain letters and
 * punctuation, "" for one without a width; NULL for any other, kept as it is. */
static const char *plain(const unsigned char *in, size_t k)
{
	/* U+0100..U+017F, each its base letter */
	static const char ext[] = "AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIiIiJjKkkLlLlLlLlLlNnNnNnnNnOoOoOoOoRrRrRrSsSsSsSsTtTtTt"
	                          "UuUuUuUuUuUuWwYyYZzZzZzs";
	static const char *const roman[] = { "I", "II", "III", "IV", "V", "VI", "VII", "VIII", "IX", "X", "XI", "XII" };
	static char one[2];
	_Static_assert(sizeof ext == 129, "a letter for each");
	const uint32_t cp = k == 2 ? (uint32_t)(in[0] & 0x1F) << 6 | (in[1] & 0x3F)
	                           : (uint32_t)(in[0] & 0x0F) << 12 | (uint32_t)(in[1] & 0x3F) << 6 | (in[2] & 0x3F);
	if (cp == 0x152 || cp == 0x153) return cp == 0x152 ? "OE" : "oe";
	if (cp >= 0x100 && cp <= 0x17F) {
		one[0] = ext[cp - 0x100];
		return one;
	}
	if (cp >= 0x2160 && cp <= 0x216B) return roman[cp - 0x2160];
	if (cp == 0xA0 || (cp >= 0x2000 && cp <= 0x200A) || cp == 0x202F) return " ";
	if (cp == 0xAD || (cp >= 0x200B && cp <= 0x200F) || cp == 0xFEFF || cp == 0x2122) return "";
	if (cp == 0x2018 || cp == 0x2019) return "'";
	if (cp == 0x201C || cp == 0x201D) return "\"";
	if (cp >= 0x2010 && cp <= 0x2015) return "-";
	return cp == 0x2026 ? "..." : NULL;
}

size_t ppi_clean_name(const char *in, size_t len, char *out, size_t cap)
{
	size_t max = cap ? cap - 1 : 0, o = 0;
	if (max > PPI_NAME_MAX) max = PPI_NAME_MAX;
	int space = 0;
	for (size_t i = 0; i < len;) {
		const unsigned char c = (unsigned char)in[i];
		const size_t k = char_len(c);
		if (i + k > len) break; /* cut inside it */
		const char *as = c <= 0x20 || c == 0x7F ? " " : k == 2 || k == 3 ? plain((const unsigned char *)in + i, k) : NULL;
		if (as && *as == ' ') {
			i += k;
			space = o > 0;
			continue;
		}
		const size_t n = as ? strlen(as) : k;
		if (o + (size_t)space + n > max) break;
		if (space && n) {
			out[o++] = ' ';
			space = 0;
		}
		memmove(out + o, as ? as : in + i, n);
		o += n;
		i += k;
	}
	if (cap) out[o] = 0;
	return o;
}

struct mk {
	const char *key;
	size_t key_len;
	int order;          /* the entry's place in the file */
	int rating;
	int year;
	char *text;         /* the synopsis, then the name */
	size_t text_len, name_len;
};

static int mk_cmp(const void *x, const void *y)
{
	const struct mk *a = x, *b = y;
	int c = ppi_cmp(a->key, a->key_len, b->key, b->key_len);
	return c ? c : a->order - b->order;
}

uint8_t *ppi_make(const struct gamelist *g, const struct ppi_stamp *st, size_t *len)
{
	if (g->n > PPI_MAX_GAMES) return NULL;
	struct mk *m = calloc((size_t)g->n + 1, sizeof *m);
	char *raw = malloc(PPI_TEXT_MAX * 4 + 1), *clean = malloc(PPI_TEXT_MAX + 1);
	char title[PPI_TEXT_MAX], stars[64], date[64], name[PPI_NAME_MAX + 1];
	uint8_t *out = NULL;
	size_t n = 0, pool = 0, texts = 0;
	if (!m || !raw || !clean) goto done;
	for (int i = 0; i < g->n; i++) {
		size_t klen;
		const char *key = ppi_key(g->games[i].path, &klen);
		if (!klen || klen > 0xFFFF) continue;
		struct gl_out v[] = { { .tag = "name", .out = title, .cap = sizeof title },
		                      { .tag = "desc", .out = raw, .cap = PPI_TEXT_MAX * 4 + 1 },
		                      { .tag = "rating", .out = stars, .cap = sizeof stars },
		                      { .tag = "releasedate", .out = date, .cap = sizeof date } };
		gl_values(g, i, v, 4);
		const int rating = ppi_rating(stars), year = ppi_year(date);
		size_t tl = ppi_clean_text(raw, v[1].len, clean, PPI_TEXT_MAX + 1);
		size_t nl = ppi_clean_name(title, v[0].len, name, sizeof name);
		if (rating == PPI_NO_RATING && !tl && !year && !nl) continue;
		struct mk *e = &m[n];
		e->key = key;
		e->key_len = klen;
		e->order = i;
		e->rating = rating;
		e->year = year;
		e->text_len = tl;
		e->name_len = nl;
		e->text = malloc(tl + nl + 1);
		if (!e->text) goto done;
		memcpy(e->text, clean, tl);
		memcpy(e->text + tl, name, nl);
		n++;
	}
	qsort(m, n, sizeof *m, mk_cmp);
	/* The same game twice (two entries, or "./a" and "a"): the first in the file is kept. */
	size_t k = 0;
	for (size_t i = 0; i < n; i++) {
		if (k && !ppi_cmp(m[k - 1].key, m[k - 1].key_len, m[i].key, m[i].key_len)) {
			free(m[i].text);
			continue;
		}
		m[k++] = m[i];
	}
	n = k;
	for (size_t i = 0; i < n; i++) {
		pool += m[i].key_len + m[i].name_len;
		texts += m[i].text_len;
	}
	const size_t table = PPI_HEAD + PPI_REC * n + pool, total = table + texts;
	if (total > UINT32_MAX) goto done;
	out = calloc(total ? total : 1, 1);
	if (!out) goto done;
	memcpy(out, PPI_MAGIC, 8);
	put64(out + 8, st->size);
	put64(out + 16, (uint64_t)st->sec);
	put32(out + 24, (uint32_t)st->nsec);
	put32(out + 28, (uint32_t)n);
	put32(out + 32, (uint32_t)pool);
	size_t po = 0, to = table;
	for (size_t i = 0; i < n; i++) {
		uint8_t *r = out + PPI_HEAD + PPI_REC * i;
		put32(r, (uint32_t)po);
		put16(r + 4, (uint32_t)m[i].key_len);
		r[6] = (uint8_t)m[i].rating;
		r[7] = (uint8_t)m[i].name_len;
		put32(r + 8, m[i].text_len ? (uint32_t)to : 0);
		put16(r + 12, (uint32_t)m[i].text_len);
		put16(r + 14, (uint32_t)m[i].year);
		memcpy(out + PPI_HEAD + PPI_REC * n + po, m[i].key, m[i].key_len);
		po += m[i].key_len;
		memcpy(out + PPI_HEAD + PPI_REC * n + po, m[i].text + m[i].text_len, m[i].name_len);
		po += m[i].name_len;
		if (m[i].text_len) memcpy(out + to, m[i].text, m[i].text_len);
		to += m[i].text_len;
	}
	put32(out + 36, fnv(out + PPI_HEAD, PPI_REC * n + pool));
	*len = total;
done:
	if (m)
		for (size_t i = 0; i < n; i++) free(m[i].text);
	free(m);
	free(raw);
	free(clean);
	return out;
}

int ppi_save(const char *path, const uint8_t *b, size_t len)
{
	char dir[1200];
	snprintf(dir, sizeof dir, "%s", path);
	char *s = strrchr(dir, '/');
	if (s) *s = 0;
	return (s && ss_mkdirs(dir)) ? -1 : ss_write_file(path, b, len);
}

int ppi_write(const struct gamelist *g, const struct ppi_stamp *st, const char *path)
{
	size_t len;
	uint8_t *b = ppi_make(g, st, &len);
	if (!b) return -1;
	int r = ppi_save(path, b, len);
	free(b);
	return r;
}

int ppi_stamp_of(const char *path, struct ppi_stamp *st)
{
	struct stat sb;
	if (stat(path, &sb) || !S_ISREG(sb.st_mode)) return -1;
	st->size = (uint64_t)sb.st_size;
#ifdef __APPLE__
	st->sec = (int64_t)sb.st_mtimespec.tv_sec;
	st->nsec = (int32_t)sb.st_mtimespec.tv_nsec;
#else
	st->sec = (int64_t)sb.st_mtim.tv_sec;
	st->nsec = (int32_t)sb.st_mtim.tv_nsec;
#endif
	return 0;
}

int ppi_build(const char *src, const char *dst)
{
	struct ppi_stamp st;
	if (ppi_stamp_of(src, &st)) {
		if (errno != ENOENT) return -1;
		unlink(dst);
		return 1;
	}
	struct gamelist g;
	if (gl_load(&g, src)) return -1;
	int r = ppi_write(&g, &st, dst);
	gl_free(&g);
	return r;
}

void ppi_path(const char *games, const char *sys, char *out, size_t cap)
{
	snprintf(out, cap, "%s/%s/%s.ppi", games, PPI_DIR, sys);
}

/* ---- reading ---- */

size_t ppi_table_len(const uint8_t *head)
{
	if (memcmp(head, PPI_MAGIC, 8)) return 0;
	uint64_t n = get32(head + 28), pool = get32(head + 32);
	if (n > PPI_MAX_GAMES) return 0;
	return (size_t)(PPI_HEAD + PPI_REC * n + pool);
}

int ppi_parse(const uint8_t *b, size_t len, uint64_t file_len, struct ppi_table *t)
{
	memset(t, 0, sizeof *t);
	if (len < PPI_HEAD) return -1;
	const size_t need = ppi_table_len(b);
	if (!need || len < need || file_len < need) return -1;
	const uint32_t n = get32(b + 28), pool = get32(b + 32);
	if (fnv(b + PPI_HEAD, PPI_REC * (size_t)n + pool) != get32(b + 36)) return -1;
	t->stamp.size = get64(b + 8);
	t->stamp.sec = (int64_t)get64(b + 16);
	t->stamp.nsec = (int32_t)get32(b + 24);
	t->n = n;
	t->pool_len = pool;
	t->file_len = file_len;
	t->rec = calloc(n ? n : 1, sizeof *t->rec);
	t->pool = malloc(pool ? pool : 1);
	if (!t->rec || !t->pool) goto bad;
	memcpy(t->pool, b + PPI_HEAD + PPI_REC * (size_t)n, pool);
	for (uint32_t i = 0; i < n; i++) {
		const uint8_t *r = b + PPI_HEAD + PPI_REC * (size_t)i;
		struct ppi_rec *e = &t->rec[i];
		e->path_off = get32(r);
		e->path_len = (uint16_t)get16(r + 4);
		e->rating = r[6];
		e->name_len = r[7];
		e->text_off = get32(r + 8);
		e->text_len = get16(r + 12);
		e->year = (uint16_t)get16(r + 14);
		if ((uint64_t)e->path_off + e->path_len + e->name_len > pool || (e->rating > 10 && e->rating != PPI_NO_RATING) ||
		    e->text_len > PPI_TEXT_MAX || (e->year && (e->year < 1000 || e->year > 9999)) ||
		    (e->text_len && (e->text_off < need || (uint64_t)e->text_off + e->text_len > file_len)))
			goto bad;
		if (i && ppi_cmp(t->pool + t->rec[i - 1].path_off, t->rec[i - 1].path_len, t->pool + e->path_off, e->path_len) >= 0)
			goto bad; /* not sorted: ppi_find would miss games */
	}
	return 0;
bad:
	ppi_table_free(t);
	return -1;
}

int ppi_read(const char *path, struct ppi_table *t, int *fd)
{
	*fd = open(path, O_RDONLY | O_CLOEXEC);
	if (*fd < 0) return -1;
	struct stat st;
	uint8_t head[PPI_HEAD];
	size_t need;
	uint8_t *b = NULL;
	int ok = fstat(*fd, &st) == 0 && pread(*fd, head, sizeof head, 0) == (ssize_t)sizeof head && (need = ppi_table_len(head)) &&
	         (uint64_t)st.st_size >= need && (b = malloc(need)) != NULL && pread(*fd, b, need, 0) == (ssize_t)need &&
	         ppi_parse(b, need, (uint64_t)st.st_size, t) == 0;
	free(b);
	if (ok) return 0;
	close(*fd);
	*fd = -1;
	return -1;
}

int ppi_same_stamp(const struct ppi_stamp *a, const struct ppi_stamp *b)
{
	return a->size == b->size && a->sec == b->sec && a->nsec == b->nsec;
}

int ppi_read_current(const char *path, const struct ppi_stamp *st, struct ppi_table *t, int *fd)
{
	*fd = -1;
	if (ppi_read(path, t, fd)) return 0;
	if (ppi_same_stamp(&t->stamp, st)) return 1;
	ppi_table_free(t);
	close(*fd);
	*fd = -1;
	return 0;
}

static pthread_mutex_t g_making = PTHREAD_MUTEX_INITIALIZER;
void ppi_lock(void) { pthread_mutex_lock(&g_making); }
void ppi_unlock(void) { pthread_mutex_unlock(&g_making); }

void ppi_table_free(struct ppi_table *t)
{
	free(t->rec);
	free(t->pool);
	memset(t, 0, sizeof *t);
}

int ppi_find(const struct ppi_table *t, const char *key, size_t len)
{
	size_t lo = 0, hi = t->n;
	while (lo < hi) {
		size_t mid = lo + (hi - lo) / 2;
		const struct ppi_rec *r = &t->rec[mid];
		int c = ppi_cmp(t->pool + r->path_off, r->path_len, key, len);
		if (!c) return (int)mid;
		if (c < 0) lo = mid + 1;
		else hi = mid;
	}
	return -1;
}
