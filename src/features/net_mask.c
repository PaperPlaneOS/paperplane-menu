/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: network details masked in a log written to GAMES (net_mask.h).
 *
 * The rules of PaperPlane's boot-record.sh mask_net, in the same order: a line's own rules first (the name's line, the
 * RK3326 kernel's pp_sdtune= word, which holds the SD card's CID, the key=value addresses and names, the quoted names,
 * MAC and IPv4 addresses), then IPv6 over that, as its sed does (an IPv4 address inside an IPv6 one is masked first).
 * Its own file, linked with the logs' code (Makefile SRC_LOGS): run at the kernel file's checkpoints (kernel_file.h),
 * never before the first frame. */
#include <string.h>

#include "net_mask.h"

/* A line longer than this is cut there (the kernel's lines are under 1 KiB). Stage 1 at most doubles a line. */
#define LINE_IN 2048
#define LINE_MID (2 * LINE_IN + 64)

struct w {
	char *p;
	size_t n, cap;
	int full;
};

static void put(struct w *w, const char *s, size_t n)
{
	if (w->full || w->n + n > w->cap) {
		w->full = 1;
		return;
	}
	memcpy(w->p + w->n, s, n);
	w->n += n;
}

static void putc_(struct w *w, char c) { put(w, &c, 1); }
static void puts_(struct w *w, const char *s) { put(w, s, strlen(s)); }

static int is_hex(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
static int is_digit(char c) { return c >= '0' && c <= '9'; }
static int is_alnum(char c) { return is_digit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
static int is_space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f'; }

static int starts(const char *s, size_t len, size_t i, const char *word)
{
	size_t k = strlen(word);
	return i + k <= len && !memcmp(s + i, word, k);
}

/* The last C in s[from, len), or -1. */
static long last_of(const char *s, size_t len, size_t from, char c)
{
	for (size_t q = len; q > from; q--)
		if (s[q - 1] == c) return (long)(q - 1);
	return -1;
}

static const char *const KEYS[] = { "connect_ssid_hex", "ssid_hex", "bssid", "ip", "router", "dns", "addr", "gateway",
	"serverid", "server_ip", NULL };

/* key=<hex digit>...: the end of the value (a space, ',' or ';'), or 0 for no match at i. */
static size_t key_value(const char *s, size_t len, size_t i, const char **key)
{
	if (i > 0 && (is_alnum(s[i - 1]) || s[i - 1] == '_')) return 0;
	for (int k = 0; KEYS[k]; k++) {
		size_t kl = strlen(KEYS[k]);
		if (!starts(s, len, i, KEYS[k]) || i + kl + 1 >= len || s[i + kl] != '=' || !is_hex(s[i + kl + 1])) continue;
		size_t j = i + kl + 1;
		while (j < len && !is_space(s[j]) && s[j] != ',' && s[j] != ';') j++;
		*key = KEYS[k];
		return j;
	}
	return 0;
}

/* pp_sdtune=<value> (the SD tuning cache's word on the kernel command line), not part of a longer word and with a
 * value: the end of the value (a space), or 0. */
static size_t sdtune_at(const char *s, size_t len, size_t i)
{
	if (i > 0 && (is_alnum(s[i - 1]) || s[i - 1] == '_')) return 0;
	if (!starts(s, len, i, "pp_sdtune=")) return 0;
	size_t j = i + 10;
	if (j >= len || is_space(s[j])) return 0;
	while (j < len && !is_space(s[j])) j++;
	return j;
}

/* A ScreenScraper request's account details (the scraper never logs one: a second line of defence): sspassword=,
 * devpassword= or devid= with a value, not part of a longer word, to a space or '&': the value's end, or 0. */
static const char *const SECRETS[] = { "sspassword", "devpassword", "devid", NULL };
static size_t secret_at(const char *s, size_t len, size_t i, const char **key)
{
	if (i > 0 && (is_alnum(s[i - 1]) || s[i - 1] == '_')) return 0;
	for (int k = 0; SECRETS[k]; k++) {
		size_t kl = strlen(SECRETS[k]), j = i + kl + 1;
		if (!starts(s, len, i, SECRETS[k]) || j > len || s[j - 1] != '=' || j >= len || is_space(s[j]) || s[j] == '&') continue;
		while (j < len && !is_space(s[j]) && s[j] != '&') j++;
		*key = SECRETS[k];
		return j;
	}
	return 0;
}

/* A query's user name: ?ssid= or &ssid= with a value, to a space or '&': the value's end, or 0. */
static size_t query_ssid_at(const char *s, size_t len, size_t i)
{
	if ((s[i] != '?' && s[i] != '&') || !starts(s, len, i + 1, "ssid=")) return 0;
	size_t j = i + 6;
	if (j >= len || is_space(s[j]) || s[j] == '&') return 0;
	while (j < len && !is_space(s[j]) && s[j] != '&') j++;
	return j;
}

/* Six hex pairs with ':', '-' or '_' (BlueZ's object paths, dev_AA_BB_...) between: its length (17), or 0. */
static size_t mac_at(const char *s, size_t len, size_t i)
{
	if (i + 17 > len || !is_hex(s[i]) || !is_hex(s[i + 1])) return 0;
	for (size_t k = 2; k < 17; k += 3)
		if ((s[i + k] != ':' && s[i + k] != '-' && s[i + k] != '_') || !is_hex(s[i + k + 1]) || !is_hex(s[i + k + 2]))
			return 0;
	return 17;
}

/* An IPv4 address at i, not part of a longer dotted number (full stops may follow it, then no digit): its end, or 0. */
static size_t ipv4_at(const char *s, size_t len, size_t i)
{
	if (i > 0 && (is_digit(s[i - 1]) || s[i - 1] == '.')) return 0;
	size_t j = i;
	for (int part = 0; part < 4; part++) {
		size_t d = 0;
		while (j < len && is_digit(s[j]) && d < 3) { j++; d++; }
		if (!d) return 0;
		if (part < 3) {
			if (j >= len || s[j] != '.') return 0;
			j++;
		}
	}
	size_t k = j;
	while (k < len && s[k] == '.') k++;
	if (k < len && is_digit(s[k])) return 0;
	return j;
}

/* 1-4 hex digits each, ':' between, n of them (none: an empty side): 1 when s[a, b) is that. */
static int groups(const char *s, size_t a, size_t b, int *n)
{
	*n = 0;
	if (a == b) return 1;
	size_t d = 0;
	for (size_t k = a; k < b; k++) {
		if (s[k] == ':') {
			if (!d) return 0;
			d = 0;
			(*n)++;
		} else if (is_hex(s[k]) && d < 4) {
			d++;
		} else {
			return 0;
		}
	}
	if (!d) return 0;
	(*n)++;
	return 1;
}

/* An IPv6 address at i: a whole word of letters, digits and ':' (none just before or after it) that is eight groups,
 * or groups with one "::" between (either side may be empty). Its end, or 0. */
static size_t ipv6_at(const char *s, size_t len, size_t i)
{
	if (i > 0 && (is_alnum(s[i - 1]) || s[i - 1] == ':')) return 0;
	size_t j = i;
	while (j < len && (is_alnum(s[j]) || s[j] == ':')) j++;
	if (j == i) return 0;
	const char *dbl = NULL;
	for (size_t k = i; k + 1 < j; k++)
		if (s[k] == ':' && s[k + 1] == ':') {
			if (dbl) return 0;
			dbl = s + k;
			k++;
		}
	int a, b;
	if (!dbl) return groups(s, i, j, &a) && a == 8 ? j : 0;
	size_t at = (size_t)(dbl - s);
	return groups(s, i, at, &a) && groups(s, at + 2, j, &b) ? j : 0;
}

/* Stage 1: the line's own rules and MAC and IPv4 addresses. */
static void stage1(const char *s, size_t len, struct w *w)
{
	if (starts(s, len, 0, "ssid=") && len > 5) { puts_(w, "ssid=set"); return; }
	if (starts(s, len, 0, "bssid=") && len > 6) { puts_(w, "bssid=set"); return; }
	size_t i = 0;
	while (i < len) {
		size_t j, k;
		long q;
		const char *key;
		if (starts(s, len, i, "SSID")) {
			k = i + 4;
			if (k < len && s[k] == ' ') k++;
			if (k < len && s[k] == '=') k++;
			if (k < len && s[k] == ' ') k++;
			if (k < len && s[k] == '\'' && (q = last_of(s, len, k + 1, '\'')) >= 0) {
				puts_(w, "SSID '<ssid>'");
				i = (size_t)q + 1;
				continue;
			}
		}
		if (starts(s, len, i, "ssid=\"") && (q = last_of(s, len, i + 6, '"')) >= 0) {
			puts_(w, "ssid=\"<ssid>\"");
			i = (size_t)q + 1;
			continue;
		}
		if ((j = sdtune_at(s, len, i))) {
			puts_(w, "pp_sdtune=set");
			i = j;
			continue;
		}
		if ((j = secret_at(s, len, i, &key))) {
			puts_(w, key);
			puts_(w, "=set");
			i = j;
			continue;
		}
		if ((j = query_ssid_at(s, len, i))) {
			putc_(w, s[i]);
			puts_(w, "ssid=set");
			i = j;
			continue;
		}
		if ((j = key_value(s, len, i, &key))) {
			puts_(w, key);
			puts_(w, "=set");
			i = j;
			continue;
		}
		if ((j = mac_at(s, len, i))) {
			puts_(w, "<mac>");
			i += j;
			continue;
		}
		if ((j = ipv4_at(s, len, i))) {
			puts_(w, "<ip>");
			i = j;
			continue;
		}
		putc_(w, s[i++]);
	}
}

/* Stage 2: IPv6 addresses. */
static void stage2(const char *s, size_t len, struct w *w)
{
	size_t i = 0, j;
	while (i < len) {
		if ((j = ipv6_at(s, len, i))) {
			puts_(w, "<ip>");
			i = j;
			continue;
		}
		putc_(w, s[i++]);
	}
}

size_t pp_net_mask(const char *in, size_t n, char *out, size_t cap)
{
	static char mid[LINE_MID];
	struct w o = { out, 0, cap, 0 };
	size_t i = 0;
	while (i < n) {
		const char *nl = memchr(in + i, '\n', n - i);
		size_t len = nl ? (size_t)(nl - (in + i)) : n - i;
		struct w m = { mid, 0, sizeof mid, 0 };
		stage1(in + i, len > LINE_IN ? LINE_IN : len, &m);
		size_t at = o.n;
		stage2(mid, m.n, &o);
		if (nl) putc_(&o, '\n');
		if (o.full) return at;
		i += len + (nl ? 1 : 0);
	}
	return o.n;
}
