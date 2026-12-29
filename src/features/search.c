/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: which games a search finds (search.h). */
#include <stdint.h>
#include <string.h>

#include "draw.h"
#include "search.h"

/* U+00C0 to U+017F without their accents, a letter each; '.' where the character is no letter (a space then). Those
 * that are two letters are done in fold_wide. */
static const char g_plain[] =
	"aaaaaa.ceeeeiiii" "dnooooo.ouuuuy.." "aaaaaa.ceeeeiiii" "dnooooo.ouuuuy.y"
	"aaaaaaccccccccdd" "ddeeeeeeeeeegggg" "gggghhhhiiiiiiii" "iiiijjkkklllllll"
	"lllnnnnnnnnnoooo" "oo..rrrrrrssssss" "ssttttttuuuuuuuu" "uuuuwwyyyzzzzzzs";

static const char *fold_wide(uint32_t c, char one[2])
{
	if (c == 0xDF) return "ss";
	if (c == 0xC6 || c == 0xE6) return "ae";
	if (c == 0x152 || c == 0x153) return "oe";
	if (c == 0xDE || c == 0xFE) return "th";
	one[0] = c >= 0xC0 && c < 0xC0 + sizeof g_plain - 1 ? g_plain[c - 0xC0] : '.';
	one[1] = 0;
	return one[0] == '.' ? "" : one;
}

size_t pp_find_fold(const char *s, size_t len, char *out, size_t cap)
{
	size_t n = 0;
	int gap = 0;
	const char *end = s + len;
	if (!cap) return 0;
	while (s < end) {
		const uint32_t c = pp_utf8_next(&s, end);
		char one[2] = { 0, 0 };
		const char *add = one;
		if (c == '\'' || c == 0x2019 || (c >= 0x300 && c < 0x370)) continue; /* and accents of their own */
		if (c >= 'A' && c <= 'Z') one[0] = (char)(c + 32);
		else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) one[0] = (char)c;
		else if (c >= 0x80) add = fold_wide(c, one);
		if (!*add) { gap = n > 0; continue; }
		if (n + (size_t)gap + strlen(add) + 1 > cap) break;
		if (gap) out[n++] = ' ';
		gap = 0;
		while (*add) out[n++] = *add++;
	}
	out[n] = 0;
	return n;
}

void pp_find_query(const char *text, struct pp_find_query *q)
{
	char f[PP_FIND_MAX * 2 + 1];
	memset(q, 0, sizeof *q);
	pp_find_fold(text, strlen(text), f, sizeof f);
	for (const char *p = f; *p && q->n < PP_FIND_WORDS;) {
		const size_t w = strcspn(p, " "), keep = w > PP_FIND_MAX ? PP_FIND_MAX : w;
		memcpy(q->word[q->n], p, keep);
		q->word[q->n++][keep] = 0;
		p += w + (p[w] == ' ');
	}
}

static int digit(char c) { return c >= '0' && c <= '9'; }

/* w from the start of a word at p, over the spaces between p's words; a number ends where the name's does not go on. */
static int from_word(const char *p, const char *w)
{
	for (; *w; p++) {
		if (*p == ' ') continue;
		if (*p != *w) return 0;
		w++;
	}
	return 1;
}

/* The other way to write a number from 2 to 20 (1 is as good as never written I), or NULL. */
static const char *other_number(const char *w)
{
	static const char *const n[][2] = {
		{ "2", "ii" }, { "3", "iii" }, { "4", "iv" }, { "5", "v" }, { "6", "vi" }, { "7", "vii" }, { "8", "viii" }, { "9", "ix" },
		{ "10", "x" }, { "11", "xi" }, { "12", "xii" }, { "13", "xiii" }, { "14", "xiv" }, { "15", "xv" }, { "16", "xvi" },
		{ "17", "xvii" }, { "18", "xviii" }, { "19", "xix" }, { "20", "xx" },
	};
	for (size_t i = 0; i < sizeof n / sizeof n[0]; i++)
		for (int k = 0; k < 2; k++)
			if (!strcmp(n[i][k], w)) return n[i][!k];
	return NULL;
}

/* A whole word of s. */
static int has_word(const char *s, const char *w)
{
	const size_t n = strlen(w);
	for (const char *p = s; (p = strstr(p, w)) != NULL; p++)
		if ((p == s || p[-1] == ' ') && (p[n] == ' ' || p[n] == 0)) return 1;
	return 0;
}

/* Where w is in s: 0 at its start, 1 at the start of a word, 2 inside one, -1 nowhere. One letter alone only starts
 * words, and a number never starts inside another. */
static int place(const char *s, const char *w)
{
	if (from_word(s, w) || (!strncmp(s, "the ", 4) && from_word(s + 4, w))) return 0; /* The Legend of Zelda: at L too */
	for (const char *p = strchr(s, ' '); p; p = strchr(p + 1, ' '))
		if (from_word(p + 1, w)) return 1;
	const char *other = other_number(w);
	if (other && has_word(s, other)) return 1;
	if (!w[1] && !digit(w[0])) return -1;
	for (const char *p = s; (p = strstr(p, w)) != NULL; p++)
		if (!digit(w[0]) || p == s || !digit(p[-1])) return 2;
	return -1;
}

int pp_find_rank(const struct pp_find_query *q, const char *name, const char *file, const char *sys)
{
	char joined[PP_FIND_WORDS * PP_FIND_MAX + 1];
	size_t n = 0;
	int inside = 0, missing = 0, found = 0;
	for (int i = 0; i < q->n; i++) {
		const int at = place(name, q->word[i]);
		if (at < 0) {
			missing += !has_word(sys, q->word[i]);
			continue;
		}
		found++;
		inside |= at == 2;
		memcpy(joined + n, q->word[i], strlen(q->word[i]));
		n += strlen(q->word[i]);
	}
	joined[n] = 0;
	if (!missing && found) {
		const int all = place(name, joined);
		return all == 0 ? 0 : all == 1 ? 1 : inside ? 3 : 2;
	}
	if (!file || !missing) return -1; /* a system's name alone finds nothing */
	found = 0;
	for (int i = 0; i < q->n; i++) {
		if (place(file, q->word[i]) >= 0) found++;
		else if (!has_word(sys, q->word[i])) return -1;
	}
	return found ? 4 : -1;
}
