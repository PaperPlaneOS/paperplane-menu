/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: Settings > Hotkeys (hotkeys.h). */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "chip.h"
#include "lang.h"
#include "pp.h"
#include "hotkeys.h"

static const char *const g_labels[PP_HK_COUNT] = {
	N_("Hotkey button"), N_("Fast forward (hold)"), N_("Fast forward (toggle)"), N_("Save state"), N_("Load state"),
	N_("State slot -"), N_("State slot +"), N_("Show FPS"), N_("Screenshot"), N_("RetroArch menu"), N_("Quit game"),
};
static const char *const g_keys[PP_HK_COUNT] = {
	"enable_hotkey", "hold_fast_forward", "toggle_fast_forward", "save_state", "load_state", "state_slot_decrease",
	"state_slot_increase", "fps_toggle", "screenshot", "menu_toggle", "exit_emulator",
};

const char *pp_hk_label(enum pp_hk hk) { return hk < PP_HK_COUNT ? pp_tr(g_labels[hk]) : ""; }
const char *pp_hk_key(enum pp_hk hk) { return hk < PP_HK_COUNT ? g_keys[hk] : ""; }

/* RetroArch's names of player 1's buttons (input_player1_<name>_btn) and the menu's: the d-pad's in the language in
 * force, the others as printed on the device. */
#define N_DPAD 4
static const struct { const char *ra; int btn; const char *name; } g_buttons[] = {
	{ "up", B_UP, N_("Up") }, { "down", B_DOWN, N_("Down") }, { "left", B_LEFT, N_("Left") }, { "right", B_RIGHT, N_("Right") },
	{ "a", B_A, "A" }, { "b", B_B, "B" }, { "x", B_X, "X" }, { "y", B_Y, "Y" },
	{ "l", B_L1, "L1" }, { "r", B_R1, "R1" }, { "l2", B_L2, "L2" }, { "r2", B_R2, "R2" },
	{ "l3", B_L3, "L3" }, { "r3", B_R3, "R3" }, { "select", B_SELECT, "Select" }, { "start", B_START, "Start" },
};
#define N_BUTTONS (sizeof g_buttons / sizeof g_buttons[0])

const char *pp_hk_value_name(int value)
{
	if (value == PP_HK_NOT_SET) return T("Not set");
	if (value == B_F) return pp_chip->f_name;
	for (size_t i = 0; i < N_BUTTONS; i++)
		if (g_buttons[i].btn == value) return i < N_DPAD ? pp_tr(g_buttons[i].name) : g_buttons[i].name;
	return T("Other");
}

/* ---- RetroArch's settings file: lines of key = "value", # comments. */

/* The next line's key and value (unquoted) from *p, or 0 at the end. Lines without '=' have an empty key. */
static int next_line(const char **p, const char **line, size_t *line_len, char *key, size_t klen, char *val, size_t vlen)
{
	const char *s = *p;
	if (!s || !*s) return 0;
	const char *e = strchr(s, '\n');
	size_t n = e ? (size_t)(e - s) : strlen(s);
	*line = s;
	*line_len = n;
	*p = e ? e + 1 : s + n;
	key[0] = val[0] = 0;
	const char *a = s, *end = s + n;
	while (a < end && (*a == ' ' || *a == '\t')) a++;
	if (a >= end || *a == '#') return 1;
	const char *eq = memchr(a, '=', (size_t)(end - a));
	if (!eq) return 1;
	const char *ke = eq;
	while (ke > a && (ke[-1] == ' ' || ke[-1] == '\t')) ke--;
	if ((size_t)(ke - a) >= klen) return 1;
	memcpy(key, a, (size_t)(ke - a));
	key[ke - a] = 0;
	const char *v = eq + 1, *ve = end;
	while (v < ve && (*v == ' ' || *v == '\t')) v++;
	while (ve > v && (ve[-1] == ' ' || ve[-1] == '\t' || ve[-1] == '\r')) ve--;
	if (ve - v >= 2 && *v == '"' && ve[-1] == '"') { v++; ve--; }
	if ((size_t)(ve - v) >= vlen) ve = v + vlen - 1;
	memcpy(val, v, (size_t)(ve - v));
	val[ve - v] = 0;
	return 1;
}

/* A number of RetroArch's ("5"), or -1. */
static long number(const char *v)
{
	if (!*v) return -1;
	char *end;
	long n = strtol(v, &end, 10);
	return *end || n < 0 ? -1 : n;
}

void pp_hk_pad_parse(struct pp_hk_pad *pad, const char *root)
{
	char key[96], val[64];
	const char *p = root, *line;
	size_t ll;
	for (int i = 0; i < PP_BTN_ALL; i++) pad->num[i] = -1;
	while (next_line(&p, &line, &ll, key, sizeof key, val, sizeof val)) {
		if (!strcmp(key, "input_enable_hotkey_btn")) {
			pad->num[B_F] = (int)number(val);
			continue;
		}
		if (strncmp(key, "input_player1_", 14)) continue;
		size_t kl = strlen(key);
		if (kl < 18 || strcmp(key + kl - 4, "_btn")) continue;
		key[kl - 4] = 0;
		for (size_t i = 0; i < N_BUTTONS; i++)
			if (!strcmp(key + 14, g_buttons[i].ra)) pad->num[g_buttons[i].btn] = (int)number(val);
	}
}

int pp_hk_pad_button(const struct pp_hk_pad *pad, long num)
{
	if (num < 0) return PP_HK_OTHER;
	for (int b = 1; b < PP_BTN_ALL; b++)
		if (pad->num[b] == num) return b;
	return PP_HK_OTHER;
}

/* What one file says of a hotkey: its _btn, and whether its _axis or _mbtn is set to something. */
struct hk_lines {
	int btn_set, extra_set;   /* the file has the line */
	char btn[32];
	int extra;                /* _axis or _mbtn other than "nul" */
};

/* Which hotkey and which line a key is: 0 _btn, 1 _axis or _mbtn, -1 neither (the keyboard's line, or another key). */
static int hk_of(const char *key, int *which)
{
	if (strncmp(key, "input_", 6)) return -1;
	for (int i = 0; i < PP_HK_COUNT; i++) {
		size_t n = strlen(g_keys[i]);
		if (strncmp(key + 6, g_keys[i], n)) continue;
		const char *rest = key + 6 + n;
		if (!strcmp(rest, "_btn")) { *which = 0; return i; }
		if (!strcmp(rest, "_axis") || !strcmp(rest, "_mbtn")) { *which = 1; return i; }
	}
	return -1;
}

static void scan(const char *text, struct hk_lines out[PP_HK_COUNT])
{
	char key[96], val[64];
	const char *p = text, *line;
	size_t ll;
	memset(out, 0, sizeof(struct hk_lines) * PP_HK_COUNT);
	while (next_line(&p, &line, &ll, key, sizeof key, val, sizeof val)) {
		int which, hk = hk_of(key, &which);
		if (hk < 0) continue;
		if (which == 0) {
			out[hk].btn_set = 1;
			snprintf(out[hk].btn, sizeof out[hk].btn, "%s", val);
		} else {
			if (!out[hk].extra_set) out[hk].extra = 0;
			out[hk].extra_set = 1;
			out[hk].extra |= *val && strcmp(val, "nul");
		}
	}
}

/* A _btn value as shown. */
static int btn_value(const char *v, const struct pp_hk_pad *pad, int (*has)(int))
{
	if (!*v || !strcmp(v, "nul")) return PP_HK_NOT_SET;
	int b = pp_hk_pad_button(pad, number(v));
	if (b >= 0 && has && b != B_F && !has(b)) return PP_HK_OTHER;
	return b;
}

void pp_hk_read(struct pp_hk_set *s, const struct pp_hk_pad *pad, const char *root, const char *saved, const char *append,
                int (*has)(int btn))
{
	struct hk_lines f[3][PP_HK_COUNT];
	const char *texts[3] = { root, saved, append };
	for (int i = 0; i < 3; i++) scan(texts[i], f[i]);
	s->locked = s->root_extra = 0;
	for (int k = 0; k < PP_HK_COUNT; k++) {
		const char *btn = "";
		int extra = 0;
		for (int i = 0; i < 3; i++) {
			if (f[i][k].btn_set) btn = f[i][k].btn;
			if (f[i][k].extra_set) extra = f[i][k].extra;
		}
		s->value[k] = extra ? PP_HK_OTHER : btn_value(btn, pad, has);
		s->dflt[k] = f[0][k].extra ? PP_HK_OTHER : btn_value(f[0][k].btn, pad, NULL);
		if (f[2][k].btn_set || f[2][k].extra_set) s->locked |= 1u << k;
		if (f[0][k].extra) s->root_extra |= 1u << k;
	}
}

int pp_hk_user(const struct pp_hk_set *s, int btn, int self)
{
	if (btn < 0) return -1;
	for (int k = 0; k < PP_HK_COUNT; k++)
		if (k != self && s->value[k] == btn) return k;
	return -1;
}

char *pp_hk_merge(const char *saved, const struct pp_hk_set *s, const struct pp_hk_pad *pad, unsigned changed)
{
	size_t cap = (saved ? strlen(saved) : 0) + 1 + PP_HK_COUNT * 160;
	char *out = malloc(cap), key[96], val[64];
	if (!out) return NULL;
	size_t n = 0;
	const char *p = saved, *line;
	size_t ll;
	for (int k = 0; k < PP_HK_COUNT; k++)
		if (s->value[k] == PP_HK_OTHER) changed &= ~(1u << k);
	while (next_line(&p, &line, &ll, key, sizeof key, val, sizeof val)) {
		int which, hk = hk_of(key, &which);
		if (hk >= 0 && (changed & 1u << hk)) continue;
		memcpy(out + n, line, ll);
		n += ll;
		out[n++] = '\n';
	}
	for (int k = 0; k < PP_HK_COUNT; k++) {
		if (!(changed & 1u << k)) continue;
		int v = s->value[k];
		if (v != s->dflt[k] || (s->root_extra & 1u << k)) {
			if (v >= 0 && pad->num[v] >= 0)
				n += (size_t)snprintf(out + n, cap - n, "input_%s_btn = \"%d\"\n", g_keys[k], pad->num[v]);
			else
				n += (size_t)snprintf(out + n, cap - n, "input_%s_btn = \"nul\"\n", g_keys[k]);
		}
		if (s->root_extra & 1u << k)
			n += (size_t)snprintf(out + n, cap - n, "input_%s_axis = \"nul\"\ninput_%s_mbtn = \"nul\"\n", g_keys[k], g_keys[k]);
	}
	out[n] = 0;
	return out;
}

/* ---- the files */

static const char *root_cfg(void) { return pp_env("PP_RETROARCH_CFG", "/frontend/paperplane/retroarch.cfg"); }
/* On GAMES (worker.h pp_games_root, pp_ra_saved_cfg_path): the saved settings and the user's file. */
static void games_file(char *out, size_t len, const char *name)
{
	snprintf(out, len, "%s/PaperPlane/%s", pp_env("PAPERPLANE_GAMES", "/mnt/games"), name);
}

/* A whole file in a malloc'd string, NULL when it can't be read. At most 4 MiB: a full save of RetroArch's is about
 * 120 KB. */
static char *slurp(const char *path)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return NULL;
	size_t cap = 16384, n = 0;
	char *buf = malloc(cap);
	while (buf) {
		if (n + 1 == cap) {
			char *b = cap < (4u << 20) ? realloc(buf, cap * 2) : NULL;
			if (!b) { free(buf); buf = NULL; break; }
			buf = b;
			cap *= 2;
		}
		ssize_t r = read(fd, buf + n, cap - 1 - n);
		if (r < 0 && errno == EINTR) continue;
		if (r < 0) { free(buf); buf = NULL; break; }
		if (r == 0) break;
		n += (size_t)r;
	}
	close(fd);
	if (buf) buf[n] = 0;
	return buf;
}

/* One at a time: the Hotkeys tab (the menu's thread) and the sync after a game (the worker's). */
static pthread_mutex_t g_files = PTHREAD_MUTEX_INITIALIZER;

/* RetroArch's three files into s and pad; *saved: whether the saved file is there. 0, or -1 without the root's. */
static int load_files(struct pp_hk_set *s, struct pp_hk_pad *pad, int (*has)(int btn), int *saved_there)
{
	char saved_path[600], append_path[600];
	char *root = slurp(root_cfg());
	if (!root) return -1;
	games_file(saved_path, sizeof saved_path, "retroarch.cfg");
	games_file(append_path, sizeof append_path, "retroarch-append.cfg");
	char *saved = slurp(saved_path), *append = slurp(append_path);
	pp_hk_pad_parse(pad, root);
	pp_hk_read(s, pad, root, saved, append, has);
	*saved_there = saved != NULL;
	free(root);
	free(saved);
	free(append);
	return 0;
}

int pp_hk_load(struct pp_hk_set *s, struct pp_hk_pad *pad, int (*has)(int btn))
{
	int saved = 0;
	pthread_mutex_lock(&g_files);
	int r = load_files(s, pad, has, &saved);
	pthread_mutex_unlock(&g_files);
	if (r < 0) {
		pp_log_event("hotkeys_read", "root=none");
		return -1;
	}
	pp_log_event("hotkeys_read", "saved=%d locked=%u", saved, s->locked);
	return 0;
}

/* text to path: beside it (.tmp), fsync'd, renamed so that it survives a power cut (pp_rename_synced). */
static int write_whole(const char *path, const char *text)
{
	char tmp[640];
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	size_t len = strlen(text);
	int ok = 0, fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd >= 0) {
		ok = write(fd, text, len) == (ssize_t)len && fsync(fd) == 0;
		ok = close(fd) == 0 && ok;
		ok = ok && pp_rename_synced(tmp, path) == 0;
	}
	if (!ok) unlink(tmp);
	return ok;
}

static int store_saved(const struct pp_hk_set *s, const struct pp_hk_pad *pad, unsigned changed)
{
	char path[600];
	games_file(path, sizeof path, "retroarch.cfg");
	char *saved = slurp(path);
	if (!saved && errno != ENOENT) {
		pp_log_event("hotkeys_saved", "error=read");
		return -1;
	}
	char *text = pp_hk_merge(saved, s, pad, changed);
	free(saved);
	if (!text) return -1;
	size_t len = strlen(text);
	int ok = write_whole(path, text);
	free(text);
	pp_log_event("hotkeys_saved", "changed=%u bytes=%zu ok=%d", changed, len, ok);
	return ok ? 0 : -1;
}

int pp_hk_store(const struct pp_hk_set *s, const struct pp_hk_pad *pad, unsigned changed)
{
	pthread_mutex_lock(&g_files);
	int r = store_saved(s, pad, changed);
	pthread_mutex_unlock(&g_files);
	return r;
}

/* ---- standalone PPSSPP's controls.ini */

/* The device's buttons as PPSSPP numbers them: SDL's gamepad buttons (its SDL/SDLJoystick.cpp: the device's line names
 * them by their printed labels, A as SDL's a, which PPSSPP calls 189), the triggers by their axes (4000 + 2 x the axis:
 * L2 17, R2 18), Menu or F as SDL's guide (4). */
static const struct { int btn, code; } g_pp_codes[] = {
	{ B_UP, 19 }, { B_DOWN, 20 }, { B_LEFT, 21 }, { B_RIGHT, 22 }, { B_A, 189 }, { B_B, 190 }, { B_X, 191 },
	{ B_Y, 188 }, { B_L1, 193 }, { B_R1, 192 }, { B_L2, 4034 }, { B_R2, 4036 }, { B_L3, 106 }, { B_R3, 107 },
	{ B_SELECT, 196 }, { B_START, 197 }, { B_F, 4 },
};
#define N_PP_CODES (sizeof g_pp_codes / sizeof g_pp_codes[0])
static const char *const g_pp_actions[PP_HK_COUNT] = {
	NULL, "Fast-forward", "SpeedToggle", "Save State", "Load State", "Previous Slot", "Next Slot", NULL, "Screenshot",
	"Pause", "Exit App",
};
/* The PSP's buttons in their places (the device's A is the PSP's Circle), the left stick the analog stick. */
static const char PP_BASE[] =
	"Up = 10-19\nDown = 10-20\nLeft = 10-21\nRight = 10-22\nCircle = 10-189\nCross = 10-190\nSquare = 10-188\n"
	"Triangle = 10-191\nStart = 10-197\nSelect = 10-196\nL = 10-193\nR = 10-192\nAn.Up = 10-4003\nAn.Down = 10-4002\n"
	"An.Left = 10-4001\nAn.Right = 10-4000\n";
/* The right stick (SDL's rightx and righty: PPSSPP's axes 11 and 14) as PPSSPP's second stick. */
static const struct { const char *key, *value; } g_pp_right[] = {
	{ "RightAn.Up", "10-4029" }, { "RightAn.Down", "10-4028" },
	{ "RightAn.Left", "10-4023" }, { "RightAn.Right", "10-4022" },
};

const char *pp_hk_ppsspp_action(enum pp_hk hk) { return hk < PP_HK_COUNT ? g_pp_actions[hk] : NULL; }

int pp_hk_ppsspp_code(int btn)
{
	for (size_t i = 0; i < N_PP_CODES; i++)
		if (g_pp_codes[i].btn == btn) return g_pp_codes[i].code;
	return -1;
}

static int pp_button(long code)
{
	for (size_t i = 0; i < N_PP_CODES; i++)
		if (g_pp_codes[i].code == code) return g_pp_codes[i].btn;
	return PP_HK_OTHER;
}

/* One mapping, "10-<code>" or "10-<code>:10-<code>" (the device's pad only): its codes (at most 2). The count, or
 * -1. */
static int pp_mapping(const char *m, size_t len, long code[2])
{
	int n = 0;
	for (size_t at = 0; at < len;) {
		size_t end = at;
		while (end < len && m[end] != ':') end++;
		char key[32];
		if (end - at >= sizeof key || n == 2) return -1;
		memcpy(key, m + at, end - at);
		key[end - at] = 0;
		char *e;
		if (strncmp(key, "10-", 3)) return -1;
		code[n] = strtol(key + 3, &e, 10);
		if (*e || e == key + 3) return -1;
		n++;
		at = end + 1;
	}
	return n;
}

/* An action's value as the menu's, the hotkey button's code hk (-1: none): the first of its mappings that is the
 * hotkey and one button (none: the button alone). */
static int pp_value(const char *v, long hk)
{
	if (!*v) return PP_HK_NOT_SET;
	for (const char *m = v; *m;) {
		size_t len = strcspn(m, ",");
		long code[2];
		int n = pp_mapping(m, len, code);
		if (hk < 0 && n == 1) return pp_button(code[0]);
		if (hk >= 0 && n == 2 && (code[0] == hk || code[1] == hk)) return pp_button(code[0] == hk ? code[1] : code[0]);
		m += len;
		if (*m == ',') m++;
	}
	return PP_HK_OTHER;
}

/* The file as PPSSPP's IniFile reads it (its Common/Data/Format/IniFile.cpp): a UTF-8 byte order mark at the start of a
 * line and a CR at its end are not part of the line (PPSSPP's Save starts the file with the mark); a line starting with
 * '[' that has a ']' is a section's header; any other line, the spaces round it left out, is a setting unless it starts
 * with ';' or '#' or has no key before its '=' ('#' before the '=' makes it none, "\#" is a '#'). Key and value lose
 * the spaces round them, the value ends at a '#' that is not "\#" (unless it is all in double quotes) and loses its
 * double quotes. Section and key names match in any case. PPSSPP reads only the first [ControlMapping], and in it each
 * key's first line; any other lines stay in the file unread (its Save writes them back as they were). */
#define INI_KEY 96
#define INI_VAL 512
struct ini_scan {
	const char *p; /* the next line */
	int cms;       /* the [ControlMapping] headers so far */
	int cm;        /* the current section: 0 another (or none yet), 1 the first [ControlMapping], 2 a later one */
};
struct ini_line {
	const char *text; /* the line as in the file, without its '\n' */
	size_t len;
	int cm;           /* the section it belongs to (struct ini_scan) */
	int header;       /* a section's header */
	char key[INI_KEY]; /* "" when the line is no setting */
	char val[INI_VAL];
};

static int ini_space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

/* a..e into out (at most n - 1 chars), "\#" as '#'. 0 when it does not fit. */
static int ini_copy(char *out, size_t n, const char *a, const char *e)
{
	size_t o = 0;
	for (; a < e; a++) {
		if (*a == '\\' && a + 1 < e && a[1] == '#') a++;
		if (o + 1 >= n) return 0;
		out[o++] = *a;
	}
	out[o] = 0;
	return 1;
}

static int ini_next(struct ini_scan *sc, struct ini_line *l)
{
	const char *s = sc->p;
	if (!s || !*s) return 0;
	const char *nl = strchr(s, '\n');
	size_t n = nl ? (size_t)(nl - s) : strlen(s);
	sc->p = nl ? nl + 1 : s + n;
	l->text = s;
	l->len = n;
	l->header = 0;
	l->key[0] = l->val[0] = 0;
	const char *a = s, *e = s + n;
	if (e - a >= 3 && !memcmp(a, "\xEF\xBB\xBF", 3)) a += 3;
	if (e > a && e[-1] == '\r') e--;
	const char *c = a < e && *a == '[' ? memchr(a, ']', (size_t)(e - a)) : NULL;
	if (c) {
		l->header = 1;
		int named = c - a - 1 == 14 && !strncasecmp(a + 1, "ControlMapping", 14);
		sc->cm = named ? (++sc->cms == 1 ? 1 : 2) : 0;
		l->cm = sc->cm;
		return 1;
	}
	l->cm = sc->cm;
	while (a < e && ini_space(*a)) a++;
	while (e > a && ini_space(e[-1])) e--;
	if (e - a < 2 || *a == ';' || *a == '#') return 1;
	const char *q = a;
	while (q < e && *q != '=') {
		if (*q == '#' && (q == a || q[-1] != '\\')) return 1; /* commented out before the '=' */
		q++;
	}
	if (q == e || q == a) return 1;
	const char *ke = q;
	while (ke > a && ini_space(ke[-1])) ke--;
	const char *v = q + 1, *ve = e;
	while (v < ve && ini_space(*v)) v++;
	if (!(ve - v >= 2 && *v == '"' && ve[-1] == '"')) {
		for (const char *h = v; h < ve; h++)
			if (*h == '#' && (h == q + 1 || h[-1] != '\\')) {
				ve = h;
				break;
			}
		while (ve > v && ini_space(ve[-1])) ve--;
	}
	if (ve - v >= 2 && *v == '"' && ve[-1] == '"') {
		v++;
		ve--;
	}
	if (!ini_copy(l->key, sizeof l->key, a, ke)) {
		l->key[0] = 0;
		return 1;
	}
	if (!ini_copy(l->val, sizeof l->val, v, ve)) snprintf(l->val, sizeof l->val, "?"); /* too long: read as Other */
	return 1;
}

/* What PPSSPP reads of the actions: whether the first [ControlMapping] is there with a setting in it, and each
 * action's value there ("" without a line: PPSSPP's Save leaves an unmapped action out). */
struct pp_cm {
	int ok;
	char val[PP_HK_COUNT][INI_VAL];
};

static void cm_parse(const char *ini, struct pp_cm *cm)
{
	struct ini_scan sc = { ini, 0, 0 };
	struct ini_line l;
	int seen[PP_HK_COUNT] = { 0 };
	memset(cm, 0, sizeof *cm);
	while (ini_next(&sc, &l)) {
		if (l.cm != 1 || !l.key[0]) continue;
		cm->ok = 1;
		for (int k = 0; k < PP_HK_COUNT; k++)
			if (g_pp_actions[k] && !seen[k] && !strcasecmp(l.key, g_pp_actions[k])) {
				snprintf(cm->val[k], sizeof cm->val[k], "%s", l.val);
				seen[k] = 1;
			}
	}
}

int pp_hk_ppsspp_read(int value[PP_HK_COUNT], const char *ini, int hotkey)
{
	struct pp_cm cm;
	cm_parse(ini, &cm);
	if (!cm.ok) return -1;
	long hk = hotkey >= 0 ? pp_hk_ppsspp_code(hotkey) : -1;
	for (int k = 0; k < PP_HK_COUNT; k++)
		if (g_pp_actions[k]) value[k] = pp_value(cm.val[k], hk);
	return 0;
}

unsigned pp_hk_ppsspp_diff(const char *before, const char *after, int hotkey)
{
	struct pp_cm a, b;
	cm_parse(before, &a);
	cm_parse(after, &b);
	if (!a.ok || !b.ok) return 0;
	long hk = hotkey >= 0 ? pp_hk_ppsspp_code(hotkey) : -1;
	unsigned diff = 0;
	for (int k = 0; k < PP_HK_COUNT; k++)
		if (g_pp_actions[k] && pp_value(a.val[k], hk) != pp_value(b.val[k], hk)) diff |= 1u << k;
	return diff;
}

/* An action's line for value v, the hotkey button hk: NULL for a value PPSSPP can't have (Other, a button without a
 * code). */
static int pp_action_line(char *out, size_t len, int k, int v, int hk)
{
	if (v == PP_HK_NOT_SET) return snprintf(out, len, "%s = \n", g_pp_actions[k]);
	int code = v >= 0 ? pp_hk_ppsspp_code(v) : -1, hcode = hk >= 0 ? pp_hk_ppsspp_code(hk) : -1;
	if (code < 0) return 0;
	if (hcode >= 0) return snprintf(out, len, "%s = 10-%d:10-%d\n", g_pp_actions[k], hcode, code);
	return snprintf(out, len, "%s = 10-%d\n", g_pp_actions[k], code);
}

/* Whether the first [ControlMapping]'s line l repeats a key of an earlier line of it, from the section's first line
 * (first) on: PPSSPP never reads it. */
static int cm_repeat(const char *first, const struct ini_line *l)
{
	struct ini_scan sc = { first, 1, 1 };
	struct ini_line e;
	while (sc.p < l->text && ini_next(&sc, &e))
		if (e.key[0] && e.text < l->text && !strcasecmp(e.key, l->key)) return 1;
	return 0;
}

char *pp_hk_ppsspp_merge(const char *ini, const struct pp_hk_set *s, unsigned changed, int right_stick)
{
	struct pp_cm cm;
	if (ini) cm_parse(ini, &cm);
	/* A file without a [ControlMapping] that PPSSPP reads settings from: that section is written whole, as in a new
	 * file (PPSSPP would otherwise take its own defaults, or every PSP button the file leaves out as unmapped). */
	const int whole = !ini || !cm.ok;
	size_t cap = (ini ? strlen(ini) : 0) + sizeof PP_BASE + 64 + PP_HK_COUNT * 64 + 4 * 64;
	char *out = malloc(cap), add[PP_HK_COUNT * 64 + 4 * 64 + 1];
	if (!out) return NULL;
	const int hk = s->value[PP_HK_HOTKEY];
	unsigned write = whole ? ~0u : changed;
	if (write & 1u << PP_HK_HOTKEY) write = ~0u;
	struct ini_scan sc;
	struct ini_line l;
	/* The second stick's lines: written where the section has none, or none with a value. */
	int right_have[4] = { 0 };
	if (!whole && right_stick) {
		sc = (struct ini_scan){ ini, 0, 0 };
		int seen[4] = { 0 };
		while (ini_next(&sc, &l))
			for (int i = 0; i < 4; i++)
				if (l.cm == 1 && l.key[0] && !seen[i] && !strcasecmp(l.key, g_pp_right[i].key)) {
					seen[i] = 1;
					right_have[i] = l.val[0] != 0;
				}
	}
	/* The new lines. */
	size_t an = 0;
	add[0] = 0;
	unsigned drop = 0;
	for (int k = 0; k < PP_HK_COUNT; k++) {
		if (!g_pp_actions[k] || !(write & 1u << k)) continue;
		int n = pp_action_line(add + an, sizeof add - an, k, s->value[k], hk);
		if (n <= 0 && whole) n = pp_action_line(add + an, sizeof add - an, k, s->dflt[k], s->dflt[PP_HK_HOTKEY]);
		if (n > 0) {
			an += (size_t)n;
			drop |= 1u << k;
		}
	}
	for (int i = 0; right_stick && i < 4; i++)
		if (!right_have[i])
			an += (size_t)snprintf(add + an, sizeof add - an, "%s = %s\n", g_pp_right[i].key, g_pp_right[i].value);
	size_t n = 0;
	if (!ini) {
		snprintf(out, cap, "[ControlMapping]\n%s%s", PP_BASE, add);
		return out;
	}
	/* Every line as it was but those replaced, the new ones right after the first [ControlMapping]'s header. Lines
	 * PPSSPP never reads go: a later [ControlMapping] (its header and lines), a key's second line in the first; when
	 * the section is written whole, every [ControlMapping] line, the section then at the end. */
	const char *first = NULL;
	int placed = 0;
	sc = (struct ini_scan){ ini, 0, 0 };
	while (ini_next(&sc, &l)) {
		int skip = l.cm == 2 || (whole && l.cm == 1);
		if (!skip && l.cm == 1 && l.key[0]) {
			for (int k = 0; k < PP_HK_COUNT; k++)
				if ((drop & 1u << k) && !strcasecmp(l.key, g_pp_actions[k])) skip = 1;
			for (int i = 0; right_stick && i < 4; i++)
				if (!right_have[i] && !strcasecmp(l.key, g_pp_right[i].key)) skip = 1;
			skip = skip || cm_repeat(first, &l);
		}
		if (skip) continue;
		memcpy(out + n, l.text, l.len);
		n += l.len;
		out[n++] = '\n';
		if (!placed && l.header && l.cm == 1) {
			memcpy(out + n, add, an);
			n += an;
			placed = 1;
			first = sc.p;
		}
	}
	if (!placed) n += (size_t)snprintf(out + n, cap - n, "[ControlMapping]\n%s%s", PP_BASE, add);
	out[n] = 0;
	return out;
}

static void controls_path(char *out, size_t len)
{
	snprintf(out, len, "%s/Saves/PSP/SYSTEM/controls.ini", pp_env("PAPERPLANE_GAMES", "/mnt/games"));
}

/* The file's folder, made where missing. */
static void controls_dir(void)
{
	char d[600];
	const char *games = pp_env("PAPERPLANE_GAMES", "/mnt/games");
	static const char *const parts[] = { "Saves", "Saves/PSP", "Saves/PSP/SYSTEM" };
	for (size_t i = 0; i < sizeof parts / sizeof parts[0]; i++) {
		snprintf(d, sizeof d, "%s/%s", games, parts[i]);
		mkdir(d, 0755);
	}
}

/* The file with s's values for changed, when that changes its text (a missing file: made whole, if create). 1 when
 * written, 0 when nothing changed or nothing was there to change, -1 on a failure. */
static int ppsspp_write(const struct pp_hk_set *s, unsigned changed, int right_stick, int create)
{
	char path[600];
	controls_path(path, sizeof path);
	char *ini = slurp(path);
	if (!ini && (errno != ENOENT || !create)) return errno == ENOENT ? 0 : -1;
	char *text = pp_hk_ppsspp_merge(ini, s, changed, right_stick);
	int r = !text ? -1 : ini && !strcmp(text, ini) ? 0 : 1;
	if (r == 1) {
		if (!ini) controls_dir();
		r = write_whole(path, text) ? 1 : -1;
	}
	free(ini);
	free(text);
	return r;
}

int pp_hk_ppsspp_store(const struct pp_hk_set *s, unsigned changed, int right_stick)
{
	pthread_mutex_lock(&g_files);
	int r = ppsspp_write(s, changed, right_stick, 1);
	pthread_mutex_unlock(&g_files);
	pp_log_event("hotkeys_ppsspp", "changed=%u wrote=%d", changed, r > 0);
	return r < 0 ? -1 : 0;
}

/* The file's text when the last standalone game started (pp_hk_ppsspp_before_game), NULL when none: what the game's
 * end compares with. Under g_files. */
static char *g_before;

int pp_hk_sync(int from_ppsspp, int create, int (*has)(int btn), int right_stick)
{
	static struct pp_hk_set s;
	static struct pp_hk_pad pad;
	char path[600];
	int saved = 0, p[PP_HK_COUNT], wrote = 0, r = 0;
	unsigned changed = 0;
	const char *skip = NULL;
	pthread_mutex_lock(&g_files);
	char *before = from_ppsspp ? g_before : NULL;
	if (from_ppsspp) g_before = NULL;
	if (load_files(&s, &pad, has, &saved) < 0) {
		/* No RetroArch to follow: a missing file is still made, with the image's usual hotkeys (Menu or F with Start
		 * quits, X the menu, L2 and R2 save and load, R1 and L1 fast-forward, Left and Right the slot). */
		static const int dflt[PP_HK_COUNT] = {
			B_F, B_R1, B_L1, B_L2, B_R2, B_LEFT, B_RIGHT, B_Y, PP_HK_NOT_SET, B_X, B_START,
		};
		controls_path(path, sizeof path);
		int w = 0;
		if (create && access(path, F_OK) != 0) {
			memset(&s, 0, sizeof s);
			memcpy(s.value, dflt, sizeof dflt);
			memcpy(s.dflt, dflt, sizeof dflt);
			w = ppsspp_write(&s, 0, right_stick, 1);
		}
		pthread_mutex_unlock(&g_files);
		free(before);
		pp_log_event("hotkeys_sync", "root=none wrote=%d", w > 0);
		return -1;
	}
	controls_path(path, sizeof path);
	char *ini = slurp(path);
	memcpy(p, s.value, sizeof p);
	/* A file PPSSPP reads no controls from (no [ControlMapping] with a setting) says nothing of the hotkeys: RetroArch's
	 * are written into it whole, and nothing comes back from it. */
	int readable = ini && pp_hk_ppsspp_read(p, ini, s.value[PP_HK_HOTKEY]) == 0;
	if (from_ppsspp) {
		/* PPSSPP writes the whole file at its end, whether or not its controls were changed: only the actions whose
		 * line differs from the file the game started with are its own changes. */
		unsigned mine = 0;
		if (!ini) skip = "no-file";
		else if (!readable) skip = "unreadable";
		else if (!before) skip = "no-start-file";
		else mine = pp_hk_ppsspp_diff(before, ini, s.value[PP_HK_HOTKEY]);
		unsigned swapped = 0;
		for (int k = 0; k < PP_HK_COUNT; k++) {
			if (!(mine & 1u << k) || p[k] == s.value[k]) continue;
			/* Only a value RetroArch can have, and not a hotkey retroarch-append.cfg sets. */
			if (p[k] == PP_HK_OTHER || (s.locked & 1u << k) || (p[k] >= 0 && p[k] == s.value[PP_HK_HOTKEY])) continue;
			/* A button another hotkey has: the two swap, as on the Hotkeys tab (the other takes this one's old button,
			 * or none), so no two hotkeys share a button; kept out when the other is retroarch-append.cfg's. */
			int other = pp_hk_user(&s, p[k], k);
			if (other >= 0 && (s.locked & 1u << other)) continue;
			if (other >= 0) {
				s.value[other] = s.value[k] >= 0 ? s.value[k] : PP_HK_NOT_SET;
				changed |= 1u << other;
				swapped |= 1u << other;
			}
			s.value[k] = p[k];
			changed |= 1u << k;
		}
		if (changed) r = store_saved(&s, &pad, changed);
		/* The swapped actions' lines, the second stick's lines where missing, lines PPSSPP never reads gone; an
		 * unreadable file RetroArch's. */
		int w = r == 0 && ini ? ppsspp_write(&s, swapped, right_stick, 0) : 0;
		wrote = w > 0;
		if (w < 0) r = -1;
	} else {
		for (int k = 0; k < PP_HK_COUNT; k++)
			if (g_pp_actions[k] && p[k] != s.value[k] && s.value[k] != PP_HK_OTHER) changed |= 1u << k;
		int w = ppsspp_write(&s, changed, right_stick, create);
		wrote = w > 0;
		if (w < 0) r = -1;
	}
	free(ini);
	free(before);
	pthread_mutex_unlock(&g_files);
	pp_log_event("hotkeys_sync", "from=%s changed=%u wrote=%d ok=%d%s%s", from_ppsspp ? "ppsspp" : "retroarch", changed,
	             wrote, r == 0, skip ? " skip=" : "", skip ? skip : "");
	return r;
}

void pp_hk_ppsspp_before_game(int (*has)(int btn), int right_stick)
{
	char path[600];
	controls_path(path, sizeof path);
	if (access(path, F_OK) != 0) pp_hk_sync(0, 1, has, right_stick);
	pthread_mutex_lock(&g_files);
	free(g_before);
	g_before = slurp(path);
	pthread_mutex_unlock(&g_files);
}
