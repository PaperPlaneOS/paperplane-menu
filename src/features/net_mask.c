/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: network details masked in a log written to GAMES (net_mask.h).
 *
 * The rules of PaperPlane's boot-record.sh mask_net, in the same order: a line's own rules first (the name's line, the
 * RK3326 kernel's pp_sdtune= word, which holds the SD card's CID, the key=value addresses and names, the quoted names,
 * MAC and IPv4 addresses), then IPv6 over that, as its sed does (an IPv4 address inside an IPv6 one is masked first).
 * Its own file, linked with the logs' code (Makefile SRC_LOGS); never run before the first frame. */
#include <string.h>
#include <sys/types.h>
#include <unistd.h>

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

/* Six hex pairs with ':', '-' or '_' between ('_' as in BlueZ object paths): its length (17), or 0. */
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

/* The first FIND at or after FROM, or -1. */
static long find(const char *s, size_t len, size_t from, const char *find)
{
	size_t k = strlen(find);
	for (size_t i = from; i + k <= len; i++)
		if (!memcmp(s + i, find, k)) return (long)i;
	return -1;
}

/* The last FIND in [from, to), or -1. */
static long rfind(const char *s, size_t from, size_t to, const char *find)
{
	size_t k = strlen(find);
	for (size_t i = to; i >= from + k; i--)
		if (!memcmp(s + i - k, find, k)) return (long)(i - k);
	return -1;
}

/* A device name in s[a, b): the span to mask, or 0 (a < b, so a match is never empty). */
struct span { size_t a, b; };

/* The kernel names an input device as it registers it. Built-in ones sit under /devices/platform without a bus a
 * person can plug into, so only Bluetooth, USB and virtual (uinput, as BlueZ's AVRCP) devices are masked. A trailing
 * "(AVRCP)" or "(IMU)" is the kernel's, not the name's, and stays. */
static struct span kernel_name(const char *s, size_t len)
{
	struct span none = { 0, 0 };
	long i = find(s, len, 0, "input: "), j;
	if (i < 0 || (j = find(s, len, (size_t)i + 7, " as /devices/")) < 0) {
		long h = find(s, len, 0, "HID v"), o, c;
		if (h < 0 || (o = find(s, len, (size_t)h, " [")) < 0 || (c = find(s, len, (size_t)o + 2, "] on ")) < 0 ||
		    c == o + 2)
			return none;
		return (struct span){ (size_t)o + 2, (size_t)c };
	}
	size_t p = (size_t)j + 4;
	int plugged = starts(s, len, p, "/devices/virtual/") || find(s, len, p, "/bluetooth/") >= 0;
	for (long u = find(s, len, p, "/usb"); !plugged && u >= 0; u = find(s, len, (size_t)u + 4, "/usb")) {
		size_t k = (size_t)u + 4;
		while (k < len && is_digit(s[k])) k++;
		plugged = k < len && s[k] == '/';
	}
	if (!plugged) return none;
	size_t a = (size_t)i + 7, b = (size_t)j;
	if (b > a + 2 && s[b - 1] == ')') {
		long o = rfind(s, a, b, " (");
		int word = o > (long)a;
		for (size_t k = (size_t)o + 2; word && k < b - 1; k++) word = is_alnum(s[k]);
		if (word && (size_t)o + 2 < b - 1) b = (size_t)o;
	}
	return a < b ? (struct span){ a, b } : none;
}

/* RetroArch's joypad drivers and autoconfig name each pad they open. */
static struct span retroarch_name(const char *s, size_t len)
{
	static const char *const QUOTED[] = { "Device name is \"", "Disconnected \"", "Reconnected \"", ", ident \"",
		"[Autoconf] Device \"", NULL };
	struct span none = { 0, 0 };
	long i, j;
	for (int k = 0; QUOTED[k]; k++) {
		if ((i = find(s, len, 0, QUOTED[k])) < 0) continue;
		size_t a = (size_t)i + strlen(QUOTED[k]);
		j = last_of(s, len, a, '"');
		return j > (long)a ? (struct span){ a, (size_t)j } : none;
	}
	if ((i = find(s, len, 0, "entry name=")) >= 0 && (j = find(s, len, (size_t)i, " devnode=")) > i + 11)
		return (struct span){ (size_t)i + 11, (size_t)j };
	if ((i = find(s, len, 0, "udev_joypad_init property ")) >= 0 && (j = find(s, len, (size_t)i, "=")) >= 0 &&
	    (size_t)j + 1 < len)
		return (struct span){ (size_t)j + 1, len };
	if ((i = find(s, len, 0, "[udev] Pad #")) >= 0 && (j = find(s, len, (size_t)i, " (")) >= 0) {
		long c = rfind(s, (size_t)j + 2, len, ") supports");
		return c > j + 2 ? (struct span){ (size_t)j + 2, (size_t)c } : none;
	}
	if ((i = find(s, len, 0, ", pad name ")) >= 0 && (j = find(s, len, (size_t)i, ", phys ")) >= 0) {
		long o = rfind(s, (size_t)i + 11, (size_t)j, " (");
		return o > i + 11 ? (struct span){ (size_t)i + 11, (size_t)o } : none;
	}
	if ((i = find(s, len, 0, "[Autoconf] ")) >= 0) {
		size_t a = (size_t)i + 11;
		static const char *const ENDS[] = { " configured in port ", " disconnected from port ", NULL };
		for (int k = 0; ENDS[k]; k++)
			if ((j = find(s, len, a, ENDS[k])) > (long)a) return (struct span){ a, (size_t)j };
		if ((j = rfind(s, a, len, ") not configured")) >= 0) {
			long o = rfind(s, a, (size_t)j, " (");
			if (o > (long)a) return (struct span){ a, (size_t)o };
		}
	}
	return none;
}

/* RetroAchievements' account in rcheevos' lines (RetroArch, PPSSPP): "Attempting to log in NAME (with token)" and
 * "NAME logged in successfully", the name one word after the line's tag. */
static struct span account_name(const char *s, size_t len)
{
	struct span none = { 0, 0 };
	long i, j;
	if ((i = find(s, len, 0, "Attempting to log in ")) >= 0 && (j = find(s, len, (size_t)i + 21, " (with ")) > i + 21)
		return (struct span){ (size_t)i + 21, (size_t)j };
	if ((j = find(s, len, 0, " logged in successfully")) > 0) {
		size_t a = (size_t)j;
		while (a > 0 && !is_space(s[a - 1])) a--;
		return a < (size_t)j ? (struct span){ a, (size_t)j } : none;
	}
	return none;
}

/* Stage 0: a device's name, which a person can choose (a Bluetooth or USB device's), as <name>. builtin, the device's
 * own gamepad, is left as it is. */
static void stage0(const char *s, size_t len, struct w *w, const char *builtin)
{
	struct span n = kernel_name(s, len);
	if (n.a == n.b) n = retroarch_name(s, len);
	if (n.a == n.b) n = account_name(s, len);
	if (n.a == n.b || (builtin && strlen(builtin) == n.b - n.a && !memcmp(s + n.a, builtin, n.b - n.a))) {
		put(w, s, len);
		return;
	}
	put(w, s, n.a);
	puts_(w, "<name>");
	put(w, s + n.b, len - n.b);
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

size_t pp_net_mask(const char *in, size_t n, char *out, size_t cap) { return pp_log_mask(in, n, out, cap, NULL); }

size_t pp_log_mask(const char *in, size_t n, char *out, size_t cap, const char *builtin)
{
	static char pre[LINE_IN + 64], mid[LINE_MID];
	struct w o = { out, 0, cap, 0 };
	size_t i = 0;
	while (i < n) {
		const char *nl = memchr(in + i, '\n', n - i);
		size_t len = nl ? (size_t)(nl - (in + i)) : n - i;
		struct w p = { pre, 0, sizeof pre, 0 };
		stage0(in + i, len > LINE_IN ? LINE_IN : len, &p, builtin);
		struct w m = { mid, 0, sizeof mid, 0 };
		stage1(pre, p.n > LINE_IN ? LINE_IN : p.n, &m);
		size_t at = o.n;
		stage2(mid, m.n, &o);
		if (nl) putc_(&o, '\n');
		if (o.full) return at;
		i += len + (nl ? 1 : 0);
	}
	return o.n;
}

static int write_all(int fd, const char *p, size_t n)
{
	while (n) {
		ssize_t w = write(fd, p, n);
		if (w <= 0) return -1;
		p += w;
		n -= (size_t)w;
	}
	return 0;
}

int pp_log_mask_copy(int in, int out, const char *builtin)
{
	static char buf[65536], masked[2 * LINE_MID + 8];
	size_t have = 0;
	int eof = 0;
	while (!eof || have) {
		if (!eof) {
			ssize_t r = read(in, buf + have, sizeof buf - have);
			if (r < 0) return -1;
			if (r == 0) eof = 1;
			have += (size_t)r;
		}
		size_t i = 0;
		for (;;) {
			const char *nl = memchr(buf + i, '\n', have - i);
			if (!nl && !eof && have - i < sizeof buf) break;
			size_t len = nl ? (size_t)(nl - (buf + i)) + 1 : have - i;
			if (!len) break;
			/* Longer lines are no device's line; they go as they are rather than cut. */
			if (len > LINE_IN) {
				if (write_all(out, buf + i, len) < 0) return -1;
			} else {
				size_t m = pp_log_mask(buf + i, len, masked, sizeof masked, builtin);
				if (write_all(out, masked, m) < 0) return -1;
			}
			i += len;
		}
		memmove(buf, buf + i, have - i);
		have -= i;
	}
	return 0;
}
