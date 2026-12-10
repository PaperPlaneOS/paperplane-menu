/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the language of the menu's text (lang.h). Written for this menu; the catalogue is a GNU MO file,
 * read by this file's own reader (no libintl, no locale). */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "lang.h"
#include "pp.h"

const struct pp_lang_info pp_langs[PP_LANG_COUNT] = {
	[PP_LANG_EN] = { "en", "English" },
	[PP_LANG_ES] = { "es", "Español" },
	[PP_LANG_PT] = { "pt", "Português" },
	[PP_LANG_ZH] = { "zh", "简体中文" },
};

int pp_lang_find(const char *code)
{
	for (int i = 0; i < PP_LANG_COUNT; i++)
		if (!strcmp(pp_langs[i].code, code)) return i;
	return -1;
}

/* The plural form's index for n: English and Spanish one (1) and other; Brazilian Portuguese one (0 and 1) and other;
 * Chinese one form.
 * Each catalogue's header says the same (lang/<code>.po Plural-Forms; tests/test_lang.py checks they agree). */
static unsigned plural_index(int lang, unsigned long n)
{
	switch (lang) {
	case PP_LANG_PT: return n > 1;
	case PP_LANG_ZH: return 0;
	default: return n != 1;
	}
}

static uint32_t le32(const char *p)
{
	const unsigned char *u = (const unsigned char *)p;
	return (uint32_t)u[0] | (uint32_t)u[1] << 8 | (uint32_t)u[2] << 16 | (uint32_t)u[3] << 24;
}

/* Entry i of the table at off: its length and offset, inside the file and NUL-terminated. NULL otherwise. */
static const char *entry(const struct pp_mo *mo, unsigned off, unsigned i, uint32_t *len)
{
	const char *d = mo->data + off + (size_t)i * 8;
	uint32_t l = le32(d), at = le32(d + 4);
	if (at >= mo->size || l >= mo->size - at || mo->data[at + l]) return NULL;
	*len = l;
	return mo->data + at;
}

int pp_mo_open(struct pp_mo *mo, const char *data, size_t size, int lang)
{
	memset(mo, 0, sizeof *mo);
	if (size < 28 || size > (64u << 20) || le32(data) != 0x950412deu || le32(data + 4) != 0) return -1;
	uint32_t n = le32(data + 8), orig = le32(data + 12), tr = le32(data + 16);
	if (n > (size - 28) / 16 || orig > size || tr > size || (size_t)n * 8 > size - orig || (size_t)n * 8 > size - tr)
		return -1;
	*mo = (struct pp_mo){ data, size, n, orig, tr, lang };
	const char *prev = NULL;
	for (unsigned i = 0; i < n; i++) {
		uint32_t l;
		const char *k = entry(mo, orig, i, &l), *t = entry(mo, tr, i, &l);
		if (!k || !t || (prev && strcmp(prev, k) >= 0)) {
			memset(mo, 0, sizeof *mo);
			return -1;
		}
		prev = k;
	}
	return 0;
}

/* A printf conversion's class, for pp_fmt_same: the length modifier and a letter per kind of argument. */
struct conv { char len[3], kind; };

/* The conversions of s by argument, numbered or in order: their count, or -1 (a form not used in the menu's texts:
 * %n, numbered and plain mixed, '*' with numbered ones, a numbered gap, more than 8 arguments). A '*' width or
 * precision is an int argument of its own. */
static int conversions(const char *s, struct conv out[8])
{
	int n = 0, numbered = -1;
	memset(out, 0, sizeof(struct conv) * 8);
	for (const char *p = s; (p = strchr(p, '%')) != NULL;) {
		p++;
		if (*p == '%') { p++; continue; }
		int pos = 0;
		const char *q = p;
		while (*q >= '0' && *q <= '9') pos = pos * 10 + (*q++ - '0');
		int is_num = *q == '$' && q > p;
		if (is_num) p = q + 1;
		if (numbered >= 0 && numbered != is_num) return -1;
		numbered = is_num;
		while (*p && strchr("-+ #0'", *p)) p++;
		for (int field = 0; field < 2; field++) { /* the width, then the precision: a '*' takes an int before it */
			if (field && *p != '.') break;
			if (field) p++;
			if (*p == '*') {
				if (is_num || n >= 8) return -1; /* numbered with '*': not used */
				out[n++] = (struct conv){ "", 'd' };
				p++;
			}
			while (*p >= '0' && *p <= '9') p++;
		}
		struct conv c = { "", 0 };
		int l = 0;
		while (*p && strchr("hlLjzt", *p) && l < 2) c.len[l++] = *p++;
		switch (*p) {
		case 'd': case 'i': c.kind = 'd'; break;
		case 'u': case 'o': case 'x': case 'X': c.kind = 'u'; break;
		case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': case 'a': case 'A': c.kind = 'f'; break;
		case 's': case 'c': case 'p': c.kind = *p; break;
		default: return -1;
		}
		p++;
		int at = is_num ? pos - 1 : n;
		if (at < 0 || at >= 8 || out[at].kind) return -1;
		out[at] = c;
		n++;
	}
	for (int i = 0; i < n; i++)
		if (!out[i].kind) return -1; /* a gap among the numbered ones */
	return n;
}

int pp_fmt_same(const char *a, const char *b)
{
	struct conv ca[8], cb[8];
	int na = conversions(a, ca), nb = conversions(b, cb);
	if (na < 0 || na != nb) return 0;
	for (int i = 0; i < na; i++)
		if (ca[i].kind != cb[i].kind || strcmp(ca[i].len, cb[i].len)) return 0;
	return 1;
}

const char *pp_mo_find(const struct pp_mo *mo, const char *key, int plural, unsigned long n)
{
	if (!mo || !mo->n || !*key) return NULL; /* "" is the header's key */
	unsigned lo = 0, hi = mo->n;
	while (lo < hi) {
		unsigned mid = lo + (hi - lo) / 2;
		uint32_t kl;
		const char *k = entry(mo, mo->orig, mid, &kl);
		int c = strcmp(key, k);
		if (c < 0) { hi = mid; continue; }
		if (c > 0) { lo = mid + 1; continue; }
		uint32_t tl;
		const char *t = entry(mo, mo->tr, mid, &tl), *end = t + tl;
		const char *en = key;
		if (plural) { /* the key's other form after its NUL; the translation's forms one after another */
			const char *other = k + strlen(k) + 1;
			if (other > k + kl) return NULL;
			for (unsigned i = plural_index(mo->lang, n); i && t < end; i--) t += strlen(t) + 1;
			if (t >= end) return NULL;
			if (n != 1) en = other;
		}
		const char *bar = strchr(en, '\004'); /* a context's key: the text after it */
		if (!*t || !pp_fmt_same(bar ? bar + 1 : en, t)) return NULL;
		return t;
	}
	return NULL;
}

/* The catalogue in force (NULL: English) and its language, set on the main thread and read by any. Catalogues are
 * kept once read, so a text T() gave stays valid. */
static const struct pp_mo *volatile g_mo;
static int g_lang = PP_LANG_EN;
static struct pp_mo g_loaded[PP_LANG_COUNT];

void pp_lang_set_catalogue(const struct pp_mo *mo, int lang)
{
	__atomic_store_n(&g_mo, mo, __ATOMIC_RELEASE);
	g_lang = lang;
}

int pp_lang_current(void) { return g_lang; }

static const struct pp_mo *catalogue(void) { return __atomic_load_n(&g_mo, __ATOMIC_ACQUIRE); }
const struct pp_mo *pp_lang_catalogue(void) { return catalogue(); }

const char *pp_tr(const char *en)
{
	const struct pp_mo *mo = catalogue();
	const char *t = mo ? pp_mo_find(mo, en, 0, 0) : NULL;
	return t ? t : en;
}

const char *pp_trn(const char *one, const char *other, unsigned long n)
{
	const struct pp_mo *mo = catalogue();
	const char *t = mo ? pp_mo_find(mo, one, 1, n) : NULL;
	return t ? t : n == 1 ? one : other;
}

const char *pp_trc(const char *ctx, const char *en)
{
	const struct pp_mo *mo = catalogue();
	if (!mo) return en;
	char key[256];
	int k = snprintf(key, sizeof key, "%s\004%s", ctx, en);
	const char *t = k > 0 && (size_t)k < sizeof key ? pp_mo_find(mo, key, 0, 0) : NULL;
	return t ? t : en;
}

/* The whole file into memory: its bytes (malloc), or NULL. */
static char *read_file(const char *path, size_t *size)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return NULL;
	struct stat st;
	char *buf = NULL;
	if (fstat(fd, &st) == 0 && st.st_size > 0 && st.st_size < (64 << 20) && (buf = malloc((size_t)st.st_size))) {
		size_t got = 0;
		while (got < (size_t)st.st_size) {
			ssize_t r = read(fd, buf + got, (size_t)st.st_size - got);
			if (r < 0 && errno == EINTR) continue;
			if (r <= 0) break;
			got += (size_t)r;
		}
		if (got != (size_t)st.st_size) {
			free(buf);
			buf = NULL;
		}
		*size = got;
	}
	close(fd);
	return buf;
}

static void catalogue_path(int lang, char *path, size_t len)
{
	snprintf(path, len, "%s/%s.mo", pp_env("PP_LANG_DIR", PP_LANG_DIR), pp_langs[lang].code);
}

int pp_lang_available(int lang)
{
	if (lang == PP_LANG_EN) return 1;
	if (lang < 0 || lang >= PP_LANG_COUNT) return 0;
	char path[512];
	catalogue_path(lang, path, sizeof path);
	return access(path, R_OK) == 0;
}

int pp_lang_use(int lang)
{
	if (lang < 0 || lang >= PP_LANG_COUNT) lang = PP_LANG_EN;
	if (lang == PP_LANG_EN) {
		if (g_lang != PP_LANG_EN) pp_log_event("language", "lang=en");
		pp_lang_set_catalogue(NULL, PP_LANG_EN);
		return 0;
	}
	struct pp_mo *mo = &g_loaded[lang];
	if (!mo->data) {
		char path[512];
		size_t size = 0;
		uint64_t t0 = pp_now_ms();
		catalogue_path(lang, path, sizeof path);
		char *data = read_file(path, &size);
		if (!data || pp_mo_open(mo, data, size, lang)) {
			pp_log_event("language", "lang=%s failed=%s", pp_langs[lang].code, data ? "refused" : "unreadable");
			free(data);
			pp_lang_set_catalogue(NULL, PP_LANG_EN);
			return -1;
		}
		pp_log_event("language", "lang=%s read=1 bytes=%zu entries=%u ms=%llu", pp_langs[lang].code, size, mo->n,
		             (unsigned long long)(pp_now_ms() - t0));
	} else {
		pp_log_event("language", "lang=%s read=0", pp_langs[lang].code);
	}
	pp_lang_set_catalogue(mo, lang);
	return 0;
}
