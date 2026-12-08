/* PaperPlane menu: ppupdate's output, the release file and the boot control result (update.h). GPL-2.0-only, see
 * LICENSE. */
#include <string.h>

#include "update.h"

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

int pp_upd_parse_install_line(const char *line, int *value)
{
	size_t n = line_len(line);
	if (is(line, n, "ready")) return UPD_LINE_READY;
	if (n > 9 && !memcmp(line, "progress ", 9)) {
		int v = 0;
		for (size_t i = 9; i < n; i++) {
			if (line[i] < '0' || line[i] > '9' || i > 11) return UPD_LINE_OTHER;
			v = v * 10 + (line[i] - '0');
		}
		if (v > 100) return UPD_LINE_OTHER;
		*value = v;
		return UPD_LINE_PROGRESS;
	}
	if (n >= 6 && !memcmp(line, "error ", 6)) {
		const char *w = line + 6;
		size_t wn = n - 6;
		*value = is(w, wn, "invalid") ? UPD_ERR_INVALID : is(w, wn, "device") ? UPD_ERR_DEVICE
		       : is(w, wn, "none") ? UPD_ERR_NONE : UPD_ERR_FAILED;
		return UPD_LINE_ERROR;
	}
	return UPD_LINE_OTHER;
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
