/* PaperPlane menu: Settings > Hotkeys (hotkeys.h). GPL-2.0-only, see LICENSE. */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "chip.h"
#include "hotkeys.h"

static const char *const g_labels[PP_HK_COUNT] = {
	"Hotkey button", "Fast forward (hold)", "Fast forward (toggle)", "Save state", "Load state", "State slot -",
	"State slot +", "Show FPS", "Screenshot", "RetroArch menu", "Quit game",
};
static const char *const g_keys[PP_HK_COUNT] = {
	"enable_hotkey", "hold_fast_forward", "toggle_fast_forward", "save_state", "load_state", "state_slot_decrease",
	"state_slot_increase", "fps_toggle", "screenshot", "menu_toggle", "exit_emulator",
};

const char *pp_hk_label(enum pp_hk hk) { return hk < PP_HK_COUNT ? g_labels[hk] : ""; }
const char *pp_hk_key(enum pp_hk hk) { return hk < PP_HK_COUNT ? g_keys[hk] : ""; }

/* RetroArch's names of player 1's buttons (input_player1_<name>_btn) and the menu's. */
static const struct { const char *ra; int btn; const char *name; } g_buttons[] = {
	{ "up", B_UP, "Up" }, { "down", B_DOWN, "Down" }, { "left", B_LEFT, "Left" }, { "right", B_RIGHT, "Right" },
	{ "a", B_A, "A" }, { "b", B_B, "B" }, { "x", B_X, "X" }, { "y", B_Y, "Y" },
	{ "l", B_L1, "L1" }, { "r", B_R1, "R1" }, { "l2", B_L2, "L2" }, { "r2", B_R2, "R2" },
	{ "l3", B_L3, "L3" }, { "r3", B_R3, "R3" }, { "select", B_SELECT, "Select" }, { "start", B_START, "Start" },
};
#define N_BUTTONS (sizeof g_buttons / sizeof g_buttons[0])

const char *pp_hk_value_name(int value)
{
	if (value == PP_HK_NOT_SET) return "Not set";
	if (value == B_F) return pp_chip->f_name;
	for (size_t i = 0; i < N_BUTTONS; i++)
		if (g_buttons[i].btn == value) return g_buttons[i].name;
	return "Other";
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

int pp_hk_load(struct pp_hk_set *s, struct pp_hk_pad *pad, int (*has)(int btn))
{
	char saved_path[600], append_path[600];
	char *root = slurp(root_cfg());
	if (!root) {
		pp_log_event("hotkeys_read", "root=none");
		return -1;
	}
	games_file(saved_path, sizeof saved_path, "retroarch.cfg");
	games_file(append_path, sizeof append_path, "retroarch-append.cfg");
	char *saved = slurp(saved_path), *append = slurp(append_path);
	pp_hk_pad_parse(pad, root);
	pp_hk_read(s, pad, root, saved, append, has);
	pp_log_event("hotkeys_read", "saved=%d locked=%u", saved != NULL, s->locked);
	free(root);
	free(saved);
	free(append);
	return 0;
}

int pp_hk_store(const struct pp_hk_set *s, const struct pp_hk_pad *pad, unsigned changed)
{
	char path[600], tmp[620];
	games_file(path, sizeof path, "retroarch.cfg");
	char *saved = slurp(path);
	if (!saved && errno != ENOENT) {
		pp_log_event("hotkeys_saved", "error=read");
		return -1;
	}
	char *text = pp_hk_merge(saved, s, pad, changed);
	free(saved);
	if (!text) return -1;
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	size_t len = strlen(text);
	int ok = 0, fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd >= 0) {
		ok = write(fd, text, len) == (ssize_t)len && fsync(fd) == 0;
		ok = close(fd) == 0 && ok;
		ok = ok && rename(tmp, path) == 0;
	}
	free(text);
	if (ok) { /* the folder too, so that the rename survives a power cut */
		char dir[600];
		snprintf(dir, sizeof dir, "%s", path);
		char *slash = strrchr(dir, '/');
		if (slash) *slash = 0;
		int dfd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
		if (dfd >= 0) { fsync(dfd); close(dfd); }
	}
	pp_log_event("hotkeys_saved", "changed=%u bytes=%zu ok=%d", changed, len, ok);
	return ok ? 0 : -1;
}
