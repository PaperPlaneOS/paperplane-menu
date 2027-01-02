/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: PaperPlane's Bluetooth, as the menu sees it (bt.h). */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/inotify.h>
#endif

#include "bt.h"
#include "device_facts.h"
#include "lang.h"
#include "pp.h"

extern char **environ;

/* ---- pure ---- */

static int hexval(char c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

int pp_bt_name_from_hex(const char *hex, size_t len, struct pp_bt_name *out)
{
	memset(out, 0, sizeof *out);
	if (len % 2) return -1;
	for (size_t i = 0; i < len; i += 2) {
		int hi = hexval(hex[i]), lo = hexval(hex[i + 1]);
		if (hi < 0 || lo < 0) { memset(out, 0, sizeof *out); return -1; }
		if (out->len < PP_BT_NAME_MAX) out->b[out->len++] = (uint8_t)(hi << 4 | lo);
	}
	return 0;
}

size_t pp_bt_name_text(const struct pp_bt_name *n, char *out, size_t cap)
{
	size_t k = (size_t)n->len < cap - 1 ? (size_t)n->len : cap - 1;
	for (size_t i = 0; i < k; i++) out[i] = n->b[i] ? (char)n->b[i] : '?';
	out[k] = 0;
	return k;
}

static void copy_word(char *dst, size_t cap, const char *v, size_t n)
{
	if (n >= cap) n = cap - 1;
	memcpy(dst, v, n);
	dst[n] = 0;
}

static int to_int(const char *v, size_t n, int fallback)
{
	char b[16];
	if (n == 0 || n >= sizeof b) return fallback;
	memcpy(b, v, n);
	b[n] = 0;
	char *end;
	long x = strtol(b, &end, 10);
	return *end ? fallback : (int)x;
}

#define K(name) (kn == sizeof name - 1 && !memcmp(k, name, kn))
#define V(word) (vn == sizeof word - 1 && !memcmp(v, word, vn))

int pp_bt_parse_summary(const char *text, size_t len, struct pp_bt_summary *s)
{
	memset(s, 0, sizeof *s);
	s->valid = 1;
	s->audio_card = -1;
	const char *p = text, *end = text + len;
	while (p < end) {
		const char *nl = memchr(p, '\n', (size_t)(end - p));
		const char *le = nl ? nl : end;
		const char *eq = memchr(p, '=', (size_t)(le - p));
		if (eq) {
			const char *k = p, *v = eq + 1;
			size_t kn = (size_t)(eq - p), vn = (size_t)(le - eq - 1);
			if (K("gen")) copy_word(s->gen, sizeof s->gen, v, vn);
			else if (K("bt")) s->bt = V("on") ? BT_ON : V("starting") ? BT_STARTING : V("stopping") ? BT_STOPPING
			                          : V("stuck") ? BT_STUCK : BT_OFF;
			else if (K("scan")) s->scan = V("running") ? BT_SCAN_RUNNING : V("done") ? BT_SCAN_DONE : V("failed") ? BT_SCAN_FAILED
			                              : BT_SCAN_IDLE;
			else if (K("found")) s->found = to_int(v, vn, 0);
			else if (K("op")) s->op = V("pair") ? BT_OP_PAIR : V("connect") ? BT_OP_CONNECT : V("disconnect") ? BT_OP_DISCONNECT
			                          : V("forget") ? BT_OP_FORGET : BT_OP_NONE;
			else if (K("op_id")) copy_word(s->op_id, sizeof s->op_id, v, vn);
			else if (K("op_state")) s->op_state = V("running") ? BT_OPS_RUNNING : V("ok") ? BT_OPS_OK : V("failed") ? BT_OPS_FAILED
			                                      : BT_OPS_IDLE;
			else if (K("op_reason")) copy_word(s->op_reason, sizeof s->op_reason, v, vn);
			else if (K("paired")) s->paired = to_int(v, vn, 0);
			else if (K("connected")) s->connected = to_int(v, vn, 0);
			else if (K("input")) s->input = to_int(v, vn, 0);
			else if (K("audio")) s->audio = to_int(v, vn, 0);
			else if (K("audio_card")) s->audio_card = to_int(v, vn, -1) >= 0 ? to_int(v, vn, -1) : -1; /* empty: none */
			else if (K("connected_name_hex")) pp_bt_name_from_hex(v, vn, &s->connected_name);
		}
		p = nl ? nl + 1 : end;
	}
	/* What ppbt guarantees anyway: nothing is connected unless Bluetooth is on. */
	if (s->bt != BT_ON) { s->connected = s->input = s->audio = 0; s->connected_name.len = 0; }
	return 0;
}

/* One line of the devices file: words "key=value" separated by one space. */
static int parse_dev(const char *p, const char *le, struct pp_bt_dev *d)
{
	memset(d, 0, sizeof *d);
	while (p < le) {
		const char *sp = memchr(p, ' ', (size_t)(le - p));
		const char *we = sp ? sp : le;
		const char *eq = memchr(p, '=', (size_t)(we - p));
		if (eq) {
			const char *k = p, *v = eq + 1;
			size_t kn = (size_t)(eq - p), vn = (size_t)(we - eq - 1);
			if (K("id")) copy_word(d->id, sizeof d->id, v, vn);
			else if (K("kind")) d->kind = V("pad") ? BT_KIND_PAD : V("audio") ? BT_KIND_AUDIO : V("other") ? BT_KIND_OTHER
			                              : BT_KIND_UNKNOWN;
			else if (K("paired")) d->paired = V("1");
			else if (K("connected")) d->connected = V("1");
			else if (K("input")) d->input = V("1");
			else if (K("audio")) d->audio = V("1");
			else if (K("bearer")) d->le = V("le");
			else if (K("name_hex")) pp_bt_name_from_hex(v, vn, &d->name);
		}
		p = sp ? sp + 1 : le;
	}
	/* d<N>: the word ppbt's commands take (it refuses anything else). */
	if (d->id[0] != 'd' || !d->id[1]) return -1;
	for (const char *c = d->id + 1; *c; c++)
		if (*c < '0' || *c > '9') return -1;
	return 0;
}

#undef K
#undef V

int pp_bt_parse_devices(const char *text, size_t len, struct pp_bt_dev *out, int max)
{
	int n = 0;
	const char *p = text, *end = text + len;
	while (p < end && n < max) {
		const char *nl = memchr(p, '\n', (size_t)(end - p));
		const char *le = nl ? nl : end;
		if (le > p && parse_dev(p, le, &out[n]) == 0) n++;
		p = nl ? nl + 1 : end;
	}
	return n;
}

static int list_rank(const struct pp_bt_dev *d)
{
	return d->kind == BT_KIND_PAD ? 0 : d->kind == BT_KIND_AUDIO ? 1 : d->paired ? 2 : 3;
}

int pp_bt_screen_list(struct pp_bt_dev *devs, int n)
{
	static struct pp_bt_dev kept[PP_BT_DEVS];
	int k = 0;
	if (n > PP_BT_DEVS) n = PP_BT_DEVS;
	for (int r = 0; r < 4; r++) /* stable: ppbt's order within each rank */
		for (int i = 0; i < n; i++) {
			const struct pp_bt_dev *d = &devs[i];
			if (list_rank(d) != r) continue;
			if (!d->paired && (d->kind == BT_KIND_OTHER || d->name.len == 0)) continue;
			kept[k++] = *d;
		}
	for (int i = 0; i < k; i++) devs[i] = kept[i];
	return k;
}

int pp_bt_dev_connected(const struct pp_bt_dev *d)
{
	return d->paired && (d->kind == BT_KIND_AUDIO ? d->audio : d->input);
}

int pp_bt_sound_card(const struct pp_bt_summary *s)
{
	return s->valid && s->bt == BT_ON && s->audio > 0 && s->audio_card >= 0 ? s->audio_card : -1;
}

void pp_bt_row_value(const struct pp_bt_summary *s, char *out, size_t len, size_t name_len)
{
	if (!s->valid || s->bt == BT_OFF || s->bt == BT_STOPPING) { snprintf(out, len, "%s", T("Off")); return; }
	if (s->bt == BT_STARTING) { snprintf(out, len, "%s", T("Turning on...")); return; }
	if (s->bt == BT_STUCK) { snprintf(out, len, "%s", T("Restart needed")); return; }
	if (name_len < len) len = name_len;
	const int n = s->input + s->audio;
	if (n > 0 && s->connected_name.len) {
		/* " +N" always shows: the name is cut to leave room for it (len: what the row can show, plus the NUL). */
		char more[16] = "";
		if (n > 1) snprintf(more, sizeof more, " +%d", n - 1);
		size_t m = strlen(more);
		if (len <= m + 1) { snprintf(out, len, "%s", more + 1); return; }
		size_t k = pp_bt_name_text(&s->connected_name, out, len - m);
		memcpy(out + k, more, m + 1);
		return;
	}
	snprintf(out, len, "%s", T("On"));
}

enum pp_bt_icon pp_bt_icon_for(const struct pp_bt_summary *s)
{
	if (!s->valid) return BT_ICON_NONE;
	if (s->bt == BT_ON) return s->input + s->audio > 0 ? BT_ICON_CONNECTED : BT_ICON_ON;
	return s->bt == BT_STARTING ? BT_ICON_ON : BT_ICON_NONE;
}

/* ---- files and commands ---- */

static const char *run_dir(void) { return pp_env("PP_PPBT_RUN", "/run/ppbt"); }

int pp_bt_available(void)
{
	static int known = -1; /* the UI thread only */
	/* A device with Bluetooth (its fact PP_CAP_BLUETOOTH) on a chip with its code (chip.h), and an image with ppbt. */
	if (known < 0)
		known = pp_chip->bluetooth && pp_cap.bluetooth && access(pp_env("PP_PPBT_CONF", "/etc/ppbt/device.conf"), F_OK) == 0;
	return known;
}

/* The whole small file, or -1. tmpfs: no card access. */
static ssize_t read_small(const char *dir, const char *name, char *buf, size_t cap)
{
	char path[600];
	snprintf(path, sizeof path, "%s/%s", dir, name);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	size_t got = 0;
	while (got < cap - 1) {
		ssize_t r = read(fd, buf + got, cap - 1 - got);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) break;
		got += (size_t)r;
	}
	close(fd);
	buf[got] = 0;
	return (ssize_t)got;
}

int pp_bt_read_summary(struct pp_bt_summary *s)
{
	struct pp_bt_summary n;
	char buf[1024];
	memset(&n, 0, sizeof n);
	ssize_t got = pp_bt_available() ? read_small(run_dir(), "summary", buf, sizeof buf) : -1;
	if (got >= 0) pp_bt_parse_summary(buf, (size_t)got, &n);
	int changed = memcmp(&n, s, sizeof n) != 0;
	*s = n;
	return changed;
}

int pp_bt_read_devices(struct pp_bt_dev *out, int max)
{
	static char buf[PP_BT_DEVS * 640];
	if (!pp_bt_available()) return 0;
	ssize_t got = read_small(run_dir(), "devices", buf, sizeof buf);
	if (got < 0) return 0;
	return pp_bt_parse_devices(buf, (size_t)got, out, max);
}

#define MAX_CHILDREN 8
static pid_t g_children[MAX_CHILDREN];

void pp_bt_reap(void)
{
	for (int i = 0; i < MAX_CHILDREN; i++) {
		if (g_children[i] > 0 && waitpid(g_children[i], NULL, WNOHANG) != 0) g_children[i] = 0;
	}
}

/* "ppbt WORD [ARG]", not waited for, with EXTRA ("NAME=value") added to its environment when not NULL. Returns
 * posix_spawn's error, 0 when it started; *pid its pid. */
static int spawn_ppbt_env(const char *word, const char *arg, const char *extra, pid_t *out)
{
	pp_bt_reap();
	char path[300];
	snprintf(path, sizeof path, "%s/ppbt", pp_env("PAPERPLANE_LIB", "/lib/paperplane"));
	posix_spawn_file_actions_t fa;
	posix_spawn_file_actions_init(&fa);
	for (int fd = 0; fd < 3; fd++) posix_spawn_file_actions_addopen(&fa, fd, "/dev/null", O_RDWR, 0);
	char *argv[] = { path, (char *)word, (char *)arg, NULL };
	/* A copy of the environment, not setenv: other threads read it. */
	char **envp = environ;
	if (extra) {
		size_t n = 0;
		while (environ[n]) n++;
		envp = malloc((n + 2) * sizeof *envp);
		if (!envp) return ENOMEM;
		memcpy(envp, environ, n * sizeof *envp);
		envp[n] = (char *)extra;
		envp[n + 1] = NULL;
	}
	pid_t pid;
	int err = posix_spawn(&pid, path, &fa, NULL, argv, envp);
	posix_spawn_file_actions_destroy(&fa);
	if (envp != environ) free(envp);
	if (err) return err;
	if (out) *out = pid;
	for (int i = 0; i < MAX_CHILDREN; i++) {
		if (g_children[i] <= 0) { g_children[i] = pid; return 0; }
	}
	return 0; /* untracked: reaped by nobody until the menu exits; ppbt returns at once */
}

static int spawn_ppbt(const char *word, const char *arg, pid_t *out) { return spawn_ppbt_env(word, arg, NULL, out); }

static void row_watch_used(uint64_t now); /* below, with the row's copy */

int pp_bt_command(const char *word, const char *arg)
{
	if (!pp_bt_available()) return -1;
	int err = spawn_ppbt(word, arg, NULL);
	if (err) {
		pp_log_event("bt_cmd", "word=%s spawn=%s", word, strerror(err));
		return -1;
	}
	pp_log_event("bt_cmd", "word=%s%s%s", word, arg ? " id=" : "", arg ? arg : ""); /* an id, never a name */
	row_watch_used(pp_now_ms());
	return 0;
}

static struct pp_bt_summary g_row;
static uint64_t g_row_next;
static int g_used;                         /* a command started, or a summary seen, this boot */
static uint64_t g_watch_until, g_watch_end; /* the icon's reads (bt.h pp_bt_row_watch) */
static void summary_watch(void);           /* below: the summary's watch, made once Bluetooth is used */
static unsigned g_row_reads;                /* pp_bt_row_reads */

int pp_bt_row_poll(uint64_t now, int force)
{
	if (!pp_bt_available() || (!force && now < g_row_next)) return 0;
	g_row_next = now + PP_BT_ROW_POLL_MS;
	struct pp_bt_summary old = g_row;
	pp_bt_read_summary(&g_row);
	g_row_reads++;
	if (g_row.valid) g_used = 1;
	summary_watch();
	/* A watch goes on while what it waits for is under way, within its bound. */
	if (now < g_watch_until &&
	    (g_row.bt == BT_STARTING || g_row.bt == BT_STOPPING || g_row.connected != g_row.input + g_row.audio)) {
		uint64_t more = now + 2 * PP_BT_ROW_POLL_MS;
		if (more > g_watch_end) more = g_watch_end;
		if (more > g_watch_until) g_watch_until = more;
	}
	char a[PP_BT_NAME_MAX + 1], b[PP_BT_NAME_MAX + 1];
	pp_bt_row_value(&old, a, sizeof a, sizeof a);
	pp_bt_row_value(&g_row, b, sizeof b, sizeof b);
#ifdef PP_HOST
	/* host tests only (script waitlog): the row's value or the status bar's icon changed (never the name) */
	if (strcmp(a, b) != 0 || pp_bt_icon_for(&old) != pp_bt_icon_for(&g_row))
		pp_log_event("bt_row_host", "icon=%d bt=%d input=%d audio=%d", (int)pp_bt_icon_for(&g_row), g_row.bt, g_row.input,
		             g_row.audio);
#endif
	return strcmp(a, b) != 0 || pp_bt_icon_for(&old) != pp_bt_icon_for(&g_row);
}

void pp_bt_row_summary(struct pp_bt_summary *out) { *out = g_row; }
unsigned pp_bt_row_reads(void) { return g_row_reads; }

void pp_bt_row_watch(uint64_t now)
{
	if (!g_used || !pp_bt_available()) return;
	g_watch_until = now + PP_BT_WATCH_MS;
	g_watch_end = now + PP_BT_WATCH_MAX_MS;
	g_row_next = now; /* the first read at once */
}

/* A command started: Bluetooth is used this boot, and what it changes is watched for. */
static void row_watch_used(uint64_t now)
{
	g_used = 1;
	pp_bt_row_watch(now);
	summary_watch();
}

int pp_bt_row_watching(uint64_t now) { return now < g_watch_until; }

/* ---- the summary's changes ---- */

/* ppbt replaces the summary and the devices file by a rename (IN_MOVED_TO); IN_CLOSE_WRITE also takes a write in place. A folder that is not
 * there yet (ppbt's first command still starting) is tried again at the row's next read. Hosts without inotify (the
 * Mac's test build) compare the file's identity at each pass of the main loop instead (bt.h PP_BT_SUMMARY_STAT). */
static int g_sum_fd = -1;

static void summary_watch(void)
{
#ifdef __linux__
	if (g_sum_fd >= 0 || !g_used || !pp_bt_available()) return;
	int fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (fd < 0) return;
	if (inotify_add_watch(fd, run_dir(), IN_MOVED_TO | IN_CLOSE_WRITE) < 0) {
		close(fd);
		return;
	}
	g_sum_fd = fd;
#endif
}

int pp_bt_summary_fd(void) { return g_sum_fd; }

int pp_bt_summary_read(uint64_t now, int *redraw)
{
	int changed = 0;
	*redraw = 0;
#ifdef __linux__
	char buf[2048] __attribute__((aligned(__alignof__(struct inotify_event))));
	ssize_t got;
	if (g_sum_fd < 0) return 0;
	while ((got = read(g_sum_fd, buf, sizeof buf)) > 0) {
		for (char *p = buf; p < buf + got;) {
			const struct inotify_event *ev = (const struct inotify_event *)p;
			p += sizeof *ev + ev->len;
			if ((ev->mask & IN_Q_OVERFLOW) || (ev->len && (!strcmp(ev->name, "summary") || !strcmp(ev->name, "devices"))))
				changed = 1;
		}
	}
#else
	static struct stat seen[2];
	static const char *const names[2] = { "summary", "devices" };
	if (!g_used || !pp_bt_available()) return 0;
	for (int i = 0; i < 2; i++) {
		struct stat st;
		char path[600];
		snprintf(path, sizeof path, "%s/%s", run_dir(), names[i]);
		if (stat(path, &st) < 0) memset(&st, 0, sizeof st);
		if (st.st_ino != seen[i].st_ino || st.st_size != seen[i].st_size || st.st_mtime != seen[i].st_mtime) changed = 1;
		seen[i] = st;
	}
#endif
	if (!changed) return 0;
	*redraw = pp_bt_row_poll(now, 1);
	return 1;
}

/* ---- audio devices' toasts ---- */

static void audio_toast(struct pp_bt_audio_toast *out, int max, int *k, const struct pp_bt_name *name, int connected)
{
	if (*k >= max) return;
	out[*k].name = *name;
	out[(*k)++].connected = connected;
}

/* An audio device with its stream: a controller's toasts come from its node (main.c), never from here. */
static int streaming(const struct pp_bt_dev *d) { return d->paired && d->audio && d->kind != BT_KIND_PAD; }

int pp_bt_audio_track(struct pp_bt_audio_state *st, const struct pp_bt_summary *s, const struct pp_bt_dev *d, int n,
                      uint64_t now, struct pp_bt_audio_toast *out, int max)
{
	int k = 0;
	if (!s->valid || s->bt != BT_ON) { /* off or turning off: nothing to say, and nothing held */
		st->n = 0;
		return 0;
	}
	for (int i = 0; i < st->n; i++) {
		int j = 0;
		while (j < n && (strcmp(d[j].id, st->dev[i].id) || !streaming(&d[j]))) j++;
		if (j < n) {
			st->dev[i].gone_at = 0; /* there, or back within its hold: no toast */
			st->dev[i].name = d[j].name;
		} else if (!st->dev[i].gone_at) {
			st->dev[i].gone_at = now ? now : 1;
		}
	}
	for (int j = 0; j < n; j++) {
		if (!streaming(&d[j])) continue;
		int i = 0;
		while (i < st->n && strcmp(st->dev[i].id, d[j].id)) i++;
		if (i < st->n || st->n >= PP_BT_AUDIO_MAX) continue;
		snprintf(st->dev[st->n].id, sizeof st->dev[0].id, "%s", d[j].id);
		st->dev[st->n].name = d[j].name;
		st->dev[st->n++].gone_at = 0;
		audio_toast(out, max, &k, &d[j].name, 1);
	}
	return k;
}

int pp_bt_audio_due(struct pp_bt_audio_state *st, uint64_t now, struct pp_bt_audio_toast *out, int max)
{
	int k = 0;
	for (int i = 0; i < st->n;) {
		if (st->dev[i].gone_at && now - st->dev[i].gone_at >= PP_BT_AUDIO_HOLD_MS && k < max) {
			audio_toast(out, max, &k, &st->dev[i].name, 0);
			memmove(&st->dev[i], &st->dev[i + 1], (size_t)(st->n - i - 1) * sizeof st->dev[0]);
			st->n--;
		} else {
			i++;
		}
	}
	return k;
}

int pp_bt_audio_wait(const struct pp_bt_audio_state *st, uint64_t now)
{
	int wait = -1;
	for (int i = 0; i < st->n; i++) {
		if (!st->dev[i].gone_at) continue;
		uint64_t due = st->dev[i].gone_at + PP_BT_AUDIO_HOLD_MS;
		int ms = due <= now ? 0 : (int)(due - now);
		if (wait < 0 || ms < wait) wait = ms;
	}
	return wait;
}

/* ---- the sleep hook ---- */

static int g_suspended;

static uint64_t mono_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000;
}

static pid_t g_suspend_pid;
static int g_suspend_err;
static uint64_t g_suspend_t0;

int pp_bt_suspend_start(pid_t wifi_pid)
{
	/* g_suspended stays set over a run of sleeps (a lid re-sleep calls this again with Bluetooth already off): the
	 * resume after the last wake is still owed. */
	g_suspend_pid = 0;
	g_suspend_err = 0;
	if (!pp_bt_available()) return 0;
	struct pp_bt_summary s;
	memset(&s, 0, sizeof s);
	pp_bt_read_summary(&s);
	/* Off, or never used this boot: nothing in the kernel to stop. Stopping: a person's off under way, which the
	 * suspend waits for, so that nothing of Bluetooth is left at the write of mem. */
	if (s.bt != BT_ON && s.bt != BT_STARTING && s.bt != BT_STOPPING) return 0;
	g_suspend_t0 = mono_ms();
	/* ppbt releases the Wi-Fi host only after ppwifi's suspend has ended. */
	char extra[40];
	if (wifi_pid > 0) snprintf(extra, sizeof extra, "PPBT_WIFI_PID=%d", (int)wifi_pid);
	pid_t pid = -1;
	g_suspend_err = spawn_ppbt_env("suspend", NULL, wifi_pid > 0 ? extra : NULL, &pid);
	g_suspend_pid = g_suspend_err ? -1 : pid;
	if (!g_suspend_err) g_suspended = 1;
	return 1;
}

int pp_bt_suspend_wait(void)
{
	if (!g_suspend_pid) return 0;
	pid_t pid = g_suspend_pid;
	g_suspend_pid = 0;
	int rc = -1, done = 0;
	if (!g_suspend_err) {
		while (mono_ms() - g_suspend_t0 < PP_BT_SUSPEND_WAIT_MS) {
			int st;
			pid_t r = waitpid(pid, &st, WNOHANG);
			if (r == pid) { done = 1; rc = WIFEXITED(st) ? WEXITSTATUS(st) : -1; break; }
			if (r < 0) break;
			usleep(5000);
		}
		if (done)
			for (int i = 0; i < MAX_CHILDREN; i++)
				if (g_children[i] == pid) g_children[i] = 0;
	}
	pp_log_event("bt_hook", "suspend rc=%d waited_ms=%llu%s%s", rc, (unsigned long long)(mono_ms() - g_suspend_t0),
	             done || g_suspend_err ? "" : " gave_up=1", g_suspend_err ? " spawn=failed" : "");
	return 1;
}

void pp_bt_resume(void)
{
	if (!g_suspended) return;
	g_suspended = 0;
	int rc = pp_bt_command("resume", NULL);
	pp_log_event("bt_hook", "resume rc=%d", rc);
	if (rc == 0) pp_bt_call_start(mono_ms());
}

/* ---- RetroArch's players ---- */

/* The motion sensors of a DualSense have a jsN of their own (the kernel's joydev leaves out only a DualShock 4's and the Pro
 * Controller's): no controller, or the next one would be one player further. */
static int is_motion(const char *dir, const char *js)
{
	char path[600], text[64];
	snprintf(path, sizeof path, "%s/%s/device/properties", dir, js);
	const int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return 0;
	const ssize_t r = read(fd, text, sizeof text - 1);
	close(fd);
	text[r > 0 ? r : 0] = 0;
	const char *low = strrchr(text, ' '); /* words of 64 bits in hex, the lowest last */
	return (int)(strtoull(low ? low : text, NULL, 16) >> 6 & 1); /* INPUT_PROP_ACCELEROMETER */
}

/* The lowest jsN of a controller, how many there are, and which (a bit each); motion: the jsN that are motion sensors. */
static int pads(const char *builtin, int *count, unsigned *which, unsigned *motion)
{
	char dir[300];
	snprintf(dir, sizeof dir, "%s/class/input", pp_env("PP_SYSFS", "/sys"));
	DIR *d = opendir(dir);
	*count = 0;
	if (which) *which = *motion = 0;
	if (!d) return -1;
	int best = -1;
	struct dirent *e;
	while ((e = readdir(d))) {
		if (strncmp(e->d_name, "js", 2) || !e->d_name[2]) continue;
		char *end;
		long n = strtol(e->d_name + 2, &end, 10);
		if (*end || n < 0 || n > 31) continue;
		char path[600], name[128];
		snprintf(path, sizeof path, "%s/%s/device/name", dir, e->d_name);
		int fd = open(path, O_RDONLY | O_CLOEXEC);
		if (fd < 0) continue;
		ssize_t r = read(fd, name, sizeof name - 1);
		close(fd);
		if (r <= 0) continue;
		name[r] = 0;
		name[strcspn(name, "\n")] = 0;
		if (!strcmp(name, builtin)) continue;
		if (is_motion(dir, e->d_name)) {
			if (which) *motion |= 1u << n;
			continue;
		}
		if (best < 0 || n < best) best = (int)n;
		++*count;
		if (which) *which |= 1u << n;
	}
	closedir(d);
	return best;
}

int pp_bt_pad_js(const char *builtin)
{
	int n;
	return pads(builtin, &n, NULL, NULL);
}

void pp_bt_port_map(const char *builtin, char *out, size_t len)
{
	unsigned have, motion;
	int n, next = 0, p[4] = { 0 };
	pads(builtin, &n, &have, &motion);
	/* The controllers there are, then the free numbers, last what no controller gets. */
	for (int turn = 0; turn < 3; turn++)
		for (int js = 1; js < 4; js++)
			if ((have >> js & 1 ? 0 : motion >> js & 1 ? 2 : 1) == turn) p[js] = next++;
	snprintf(out, len, "%d,%d,%d,%d", p[0], p[1], p[2], p[3]);
}

/* ---- Bluetooth left on ---- */

void pp_bt_boot(void)
{
	static int done;
	if (done || !pp_bt_available()) return;
	done = 1;
	char path[600], c = '0';
	snprintf(path, sizeof path, "%s/PaperPlane/bluetooth/enabled", pp_env("PAPERPLANE_GAMES", "/mnt/games")); /* pp_games_root */
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd >= 0) {
		if (read(fd, &c, 1) != 1) c = '0';
		close(fd);
	}
	if (c != '1') return;
	int rc = pp_bt_command("boot", NULL);
	pp_log_event("bt_boot", "rc=%d", rc);
	if (rc == 0) pp_bt_call_start(mono_ms());
}

/* ---- the paired controllers called ---- */

static struct { uint64_t until, next; char id[PP_BT_DEVS][16]; int calls[PP_BT_DEVS], n, last, called; } g_call;

void pp_bt_call_start(uint64_t now)
{
	memset(&g_call, 0, sizeof g_call);
	g_call.until = now + PP_BT_CALL_GAP_MS + PP_BT_CALL_MS;
	g_call.next = now + 1000;
	g_call.last = -1;
	g_call.called = 1; /* the controllers' own turn first, from when Bluetooth is on */
}

int pp_bt_call_wait(uint64_t now)
{
	if (!g_call.until) return -1;
	return g_call.next > now ? (int)(g_call.next - now) : 0;
}

void pp_bt_call_tick(uint64_t now, int screen_open)
{
	static struct pp_bt_dev devs[PP_BT_DEVS];
	struct pp_bt_summary s = { 0 }; /* or one like the last call's reads as not changed */
	if (!g_call.until || now < g_call.next) return;
	if (now >= g_call.until) { g_call.until = 0; return; }
	g_call.next = now + 500;
	if (screen_open) { g_call.until = 0; return; } /* the person does it */
	if (!pp_bt_read_summary(&s) || s.bt != BT_ON || s.op_state == BT_OPS_RUNNING || s.scan == BT_SCAN_RUNNING) return;
	if (g_call.called) { /* a call has ended: the controllers' own turn */
		g_call.called = 0;
		g_call.next = now + PP_BT_CALL_GAP_MS;
		return;
	}
	const int n = pp_bt_read_devices(devs, PP_BT_DEVS);
	int left = 0;
	for (int k = 0; k < n; k++) {
		const int i = (g_call.last + 1 + k) % n; /* the next one in turn */
		const struct pp_bt_dev *d = &devs[i];
		int c = 0;
		if (!d->paired || d->connected || d->le || d->kind != BT_KIND_PAD) continue; /* an LE one is waited for by the kernel */
		while (c < g_call.n && strcmp(g_call.id[c], d->id)) c++;
		if (c == g_call.n) {
			if (g_call.n == PP_BT_DEVS) continue;
			snprintf(g_call.id[g_call.n++], sizeof g_call.id[0], "%s", d->id);
		}
		if (g_call.calls[c] >= PP_BT_CALLS) continue;
		left = 1;
		g_call.calls[c]++;
		g_call.called = 1;
		g_call.last = i;
		pp_bt_command("connect", d->id);
		g_call.next = now + 1500; /* ppbt's word that it runs */
		break;
	}
	if (!left && n > 0) g_call.until = 0;
}
