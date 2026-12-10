/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: ppupdate's output, the release file and the boot control result (update.h). */
#include <string.h>

#include "update.h"
#include "wifi.h"

/* The line without its trailing newline and CR: its length. */
static size_t line_len(const char *s)
{
	size_t n = strcspn(s, "\n");
	while (n && s[n - 1] == '\r') n--;
	return n;
}

static int word_ok(const char *s, size_t n, size_t cap)
{
	if (!n || n >= cap) return 0;
	for (size_t i = 0; i < n; i++)
		if ((unsigned char)s[i] <= ' ' || (unsigned char)s[i] >= 0x7f) return 0;
	return 1;
}

static int is(const char *s, size_t n, const char *word) { return n == strlen(word) && !memcmp(s, word, n); }

int pp_upd_parse_check(const char *line, struct pp_upd_found *out)
{
	size_t n = line_len(line);
	out->version[0] = out->path[0] = 0;
	if (is(line, n, "none")) return UPD_CHECK_NONE;
	if (is(line, n, "invalid")) return UPD_CHECK_INVALID;
	if (is(line, n, "device")) return UPD_CHECK_DEVICE;
	if (is(line, n, "current")) return UPD_CHECK_CURRENT;
	if (is(line, n, "reflash")) return UPD_CHECK_REFLASH;
	if (n < 6 || memcmp(line, "found ", 6)) return UPD_CHECK_UNKNOWN;
	const char *v = line + 6, *end = line + n;
	const char *sp = memchr(v, ' ', (size_t)(end - v));
	if (!sp) return UPD_CHECK_UNKNOWN;
	size_t vn = (size_t)(sp - v), pn = (size_t)(end - sp - 1);
	if (!word_ok(v, vn, sizeof out->version) || !pn || pn >= sizeof out->path) return UPD_CHECK_UNKNOWN;
	memcpy(out->version, v, vn);
	out->version[vn] = 0;
	memcpy(out->path, sp + 1, pn);
	out->path[pn] = 0;
	return UPD_CHECK_FOUND;
}

/* "progress N" with N 0-100: 1 and *value, else 0. */
static int progress(const char *line, size_t n, int *value)
{
	if (n <= 9 || memcmp(line, "progress ", 9)) return 0;
	int v = 0;
	for (size_t i = 9; i < n; i++) {
		if (line[i] < '0' || line[i] > '9' || i > 11) return 0;
		v = v * 10 + (line[i] - '0');
	}
	if (v > 100) return 0;
	*value = v;
	return 1;
}

int pp_upd_parse_install_line(const char *line, int *value)
{
	size_t n = line_len(line);
	if (is(line, n, "ready")) return UPD_LINE_READY;
	if (progress(line, n, value)) return UPD_LINE_PROGRESS;
	if (n >= 6 && !memcmp(line, "error ", 6)) {
		const char *w = line + 6;
		size_t wn = n - 6;
		*value = is(w, wn, "invalid") ? UPD_ERR_INVALID : is(w, wn, "device") ? UPD_ERR_DEVICE
		       : is(w, wn, "reflash") ? UPD_ERR_REFLASH : is(w, wn, "none") ? UPD_ERR_NONE : UPD_ERR_FAILED;
		return UPD_LINE_ERROR;
	}
	return UPD_LINE_OTHER;
}

int pp_upd_parse_online(const char *line, char version[PP_UPD_VERSION_MAX])
{
	size_t n = line_len(line);
	version[0] = 0;
	if (is(line, n, "current")) return UPD_ONLINE_CURRENT;
	if (is(line, n, "error connect")) return UPD_ONLINE_CONNECT;
	if (is(line, n, "error invalid")) return UPD_ONLINE_INVALID;
	if (is(line, n, "error reflash")) return UPD_ONLINE_REFLASH;
	if (n < 10 || memcmp(line, "available ", 10)) return UPD_ONLINE_UNKNOWN;
	const char *v = line + 10, *end = line + n;
	const char *sp = memchr(v, ' ', (size_t)(end - v));
	if (!sp) return UPD_ONLINE_UNKNOWN;
	size_t vn = (size_t)(sp - v), bn = (size_t)(end - sp - 1);
	if (!word_ok(v, vn, PP_UPD_VERSION_MAX) || !bn || bn > 19) return UPD_ONLINE_UNKNOWN;
	for (size_t i = 0; i < bn; i++)
		if (sp[1 + i] < '0' || sp[1 + i] > '9') return UPD_ONLINE_UNKNOWN;
	memcpy(version, v, vn);
	version[vn] = 0;
	return UPD_ONLINE_AVAILABLE;
}

int pp_upd_parse_download_line(const char *line, int *value)
{
	size_t n = line_len(line);
	if (progress(line, n, value)) return UPD_DL_PROGRESS;
	if (is(line, n, "current")) return UPD_DL_CURRENT;
	if (n > 5 && !memcmp(line, "done ", 5)) return UPD_DL_DONE;
	if (n >= 6 && !memcmp(line, "error ", 6)) {
		const char *w = line + 6;
		size_t wn = n - 6;
		*value = is(w, wn, "connect") ? UPD_DL_CONNECT : is(w, wn, "nospace") ? UPD_DL_NOSPACE
		       : is(w, wn, "invalid") ? UPD_DL_INVALID : is(w, wn, "reflash") ? UPD_DL_REFLASH : UPD_DL_FAILED;
		return UPD_DL_ERROR;
	}
	return UPD_DL_OTHER;
}

int pp_upd_check_msg(int check)
{
	switch (check) {
	case UPD_CHECK_FOUND: return UPD_MSG_FOUND;
	case UPD_CHECK_CURRENT: return UPD_MSG_CURRENT;
	case UPD_CHECK_INVALID: return UPD_MSG_INVALID;
	case UPD_CHECK_DEVICE: return UPD_MSG_DEVICE;
	case UPD_CHECK_REFLASH: return UPD_MSG_REFLASH;
	default: return UPD_MSG_NO_FILE; /* none, or no known answer */
	}
}

int pp_upd_install_msg(int error)
{
	switch (error) {
	case UPD_ERR_INVALID: return UPD_MSG_INVALID;
	case UPD_ERR_DEVICE: return UPD_MSG_DEVICE;
	case UPD_ERR_REFLASH: return UPD_MSG_REFLASH;
	case UPD_ERR_NONE: return UPD_MSG_NO_FILE;
	default: return UPD_MSG_FAILED;
	}
}

int pp_upd_online_msg(int online)
{
	switch (online) {
	case UPD_ONLINE_AVAILABLE: return UPD_MSG_AVAILABLE;
	case UPD_ONLINE_CURRENT: return UPD_MSG_CURRENT;
	case UPD_ONLINE_INVALID: return UPD_MSG_INVALID;
	case UPD_ONLINE_REFLASH: return UPD_MSG_REFLASH;
	default: return UPD_MSG_CONNECT; /* connect, or no known answer */
	}
}

int pp_upd_download_msg(int line, int error)
{
	if (line == UPD_DL_DONE) return UPD_MSG_RECHECK;
	if (line == UPD_DL_CURRENT) return UPD_MSG_CURRENT;
	if (line != UPD_DL_ERROR) return UPD_MSG_FAILED; /* ended without a result */
	switch (error) {
	case UPD_DL_CONNECT: return UPD_MSG_CONNECT;
	case UPD_DL_NOSPACE: return UPD_MSG_NOSPACE;
	case UPD_DL_INVALID: return UPD_MSG_INVALID;
	case UPD_DL_REFLASH: return UPD_MSG_REFLASH;
	default: return UPD_MSG_FAILED;
	}
}

int pp_upd_wifi_msg(const struct pp_wifi_summary *w)
{
	if (!w->valid || w->wifi != WIFI_ON) return UPD_MSG_WIFI_OFF;
	return w->connected ? UPD_MSG_GO : UPD_MSG_CONNECT;
}

int pp_upd_release_version(const char *text, size_t len, char *out, size_t cap)
{
	const char *p = text, *end = text + len;
	int found = -1;
	out[0] = 0;
	while (p < end) {
		const char *nl = memchr(p, '\n', (size_t)(end - p)), *le = nl ? nl : end;
		const char *q = p;
		while (q < le && (*q == ' ' || *q == '\t')) q++;
		if ((size_t)(le - q) >= 8 && !memcmp(q, "VERSION=", 8)) {
			const char *v = q + 8, *ve = le;
			while (ve > v && (ve[-1] == '\r' || ve[-1] == ' ' || ve[-1] == '\t')) ve--;
			if (ve - v >= 2 && (*v == '"' || *v == '\'') && ve[-1] == *v) { v++; ve--; }
			out[0] = 0;
			found = -1;
			if (word_ok(v, (size_t)(ve - v), cap)) {
				memcpy(out, v, (size_t)(ve - v));
				out[ve - v] = 0;
				found = 0;
			}
		}
		p = nl ? nl + 1 : end;
	}
	return found;
}

/* key=value in a line of space-separated words: 1 if it is there. */
static int has_word(const char *line, size_t n, const char *word)
{
	size_t k = strlen(word);
	for (size_t i = 0; i + k <= n; i++) {
		if ((i == 0 || line[i - 1] == ' ') && !memcmp(line + i, word, k) && (i + k == n || line[i + k] == ' '))
			return 1;
	}
	return 0;
}

int pp_upd_bootctl_notice(const char *bc, const char *text)
{
	int fallback = !strcmp(bc, "fallback"), trial = !strcmp(bc, "trial");
	if (!fallback && !trial) return UPD_NOTICE_NONE;
	for (const char *p = text; *p;) {
		size_t n = line_len(p);
		if (has_word(p, n, "result=ok")) {
			if (trial && has_word(p, n, "action=good")) return UPD_NOTICE_UPDATED;
			if (fallback && has_word(p, n, "action=failed")) return UPD_NOTICE_NOT_INSTALLED;
		}
		p += strcspn(p, "\n");
		if (*p) p++;
	}
	return fallback ? UPD_NOTICE_NOT_INSTALLED : UPD_NOTICE_NONE;
}

int pp_upd_battery_ok(const struct pp_battery *b)
{
	return pp_battery_plugged(b) || (b->valid && b->percent >= PP_UPD_BATTERY_MIN);
}
