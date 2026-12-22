/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: PaperPlane's Wi-Fi, as the menu sees it (wifi.h). */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <spawn.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "device_facts.h"
#include "pp.h"
#include "wifi.h"

extern char **environ;

/* ---- pure ---- */

static int hexval(char c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

void pp_ssid_hex(const struct pp_ssid *s, char *out)
{
	static const char d[] = "0123456789abcdef";
	int n = s->len < 0 ? 0 : s->len > PP_SSID_MAX ? PP_SSID_MAX : s->len;
	for (int i = 0; i < n; i++) {
		out[2 * i] = d[s->b[i] >> 4];
		out[2 * i + 1] = d[s->b[i] & 15];
	}
	out[2 * n] = 0;
}

int pp_ssid_from_hex(const char *hex, size_t len, struct pp_ssid *out)
{
	memset(out, 0, sizeof *out);
	if (len == 0 || len % 2 || len > 2 * PP_SSID_MAX) return -1;
	for (size_t i = 0; i < len; i += 2) {
		int hi = hexval(hex[i]), lo = hexval(hex[i + 1]);
		if (hi < 0 || lo < 0) { memset(out, 0, sizeof *out); return -1; }
		out->b[out->len++] = (uint8_t)(hi << 4 | lo);
	}
	return 0;
}

int pp_ssid_unescape(const char *t, size_t len, struct pp_ssid *out)
{
	memset(out, 0, sizeof *out);
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)t[i];
		if (c == '\\') {
			if (++i >= len) return -1;
			switch (t[i]) {
			case '"': c = '"'; break;
			case '\\': c = '\\'; break;
			case 'e': c = 033; break;
			case 'n': c = '\n'; break;
			case 'r': c = '\r'; break;
			case 't': c = '\t'; break;
			case 'x': {
				if (i + 2 >= len) return -1;
				int hi = hexval(t[i + 1]), lo = hexval(t[i + 2]);
				if (hi < 0 || lo < 0) return -1;
				c = (unsigned char)(hi << 4 | lo);
				i += 2;
				break;
			}
			default: return -1;
			}
		}
		if (out->len >= PP_SSID_MAX) return -1;
		out->b[out->len++] = c;
	}
	return 0;
}

int pp_ssid_eq(const struct pp_ssid *a, const struct pp_ssid *b)
{
	return a->len == b->len && !memcmp(a->b, b->b, (size_t)a->len);
}

int pp_ssid_hidden(const struct pp_ssid *s)
{
	for (int i = 0; i < s->len; i++) {
		if (s->b[i]) return 0;
	}
	return 1;
}

int pp_wifi_security(const char *f)
{
	/* wpa_supplicant 2.12 ctrl_iface.c wpa_supplicant_ie_txt: [WPA-...] and [WPA2-...] groups
	 * list the AKMs joined by '+' (EAP, PSK, SAE, FT/PSK, PSK-SHA256, ...). Any PSK can be
	 * joined; a group with SAE but no PSK is WPA3 only. */
	if (strstr(f, "PSK")) return SEC_PSK;
	if (strstr(f, "SAE")) return SEC_SAE_ONLY;
	if (strstr(f, "EAP")) return SEC_EAP;
	if (strstr(f, "[WEP]")) return SEC_WEP;
	if (strstr(f, "[WPA-") || strstr(f, "[WPA2-") || strstr(f, "[RSN-") || strstr(f, "[OWE-TRANS]")) return SEC_OTHER;
	return SEC_OPEN;
}

int pp_wifi_bars(int dbm)
{
	return dbm >= -55 ? 4 : dbm >= -66 ? 3 : dbm >= -77 ? 2 : dbm >= -88 ? 1 : 0;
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

int pp_wifi_parse_summary(const char *text, size_t len, struct pp_wifi_summary *s)
{
	memset(s, 0, sizeof *s);
	s->valid = 1;
	const char *p = text, *end = text + len;
	while (p < end) {
		const char *nl = memchr(p, '\n', (size_t)(end - p));
		const char *le = nl ? nl : end;
		const char *eq = memchr(p, '=', (size_t)(le - p));
		if (eq) {
			size_t kn = (size_t)(eq - p), vn = (size_t)(le - eq - 1);
			const char *v = eq + 1;
#define K(name) (kn == sizeof name - 1 && !memcmp(p, name, kn))
#define V(word) (vn == sizeof word - 1 && !memcmp(v, word, vn))
			if (K("gen")) copy_word(s->gen, sizeof s->gen, v, vn);
			else if (K("wifi")) s->wifi = V("on") ? WIFI_ON : V("starting") ? WIFI_STARTING : V("stopping") ? WIFI_STOPPING
			                              : V("stuck") ? WIFI_STUCK : WIFI_OFF;
			else if (K("link")) copy_word(s->link, sizeof s->link, v, vn);
			else if (K("ssid_hex")) pp_ssid_from_hex(v, vn, &s->ssid);
			else if (K("ip")) copy_word(s->ip, sizeof s->ip, v, vn);
			else if (K("connected")) s->connected = V("1");
			else if (K("scan")) s->scan = V("running") ? SCAN_RUNNING : V("done") ? SCAN_DONE : V("failed") ? SCAN_FAILED : SCAN_IDLE;
			else if (K("scan_count")) s->scan_count = to_int(v, vn, 0);
			else if (K("connect")) s->connect = V("running") ? CONN_RUNNING : V("associated") ? CONN_ASSOCIATED
			                                 : V("ok") ? CONN_OK : V("failed") ? CONN_FAILED : CONN_IDLE;
			else if (K("connect_ssid_hex")) pp_ssid_from_hex(v, vn, &s->connect_ssid);
			else if (K("connect_reason")) copy_word(s->reason, sizeof s->reason, v, vn);
#undef K
#undef V
		}
		p = nl ? nl + 1 : end;
	}
	/* What ppwifi guarantees anyway: nothing is connected unless Wi-Fi is on. */
	if (s->wifi != WIFI_ON) { s->connected = 0; s->ssid.len = 0; s->ip[0] = 0; }
	return 0;
}

enum pp_wifi_icon pp_wifi_icon_for(const struct pp_wifi_summary *s)
{
	if (!s->valid) return ICON_NONE;
	if (s->wifi == WIFI_ON && s->connected) return ICON_CONNECTED;
	if (s->wifi == WIFI_ON || s->wifi == WIFI_STARTING || s->wifi == WIFI_STOPPING) return ICON_ON;
	return ICON_NONE;
}

/* A field of a TAB line, or NULL past the end. */
static const char *field(const char *p, const char *le, int n, size_t *flen)
{
	for (int i = 0; i < n; i++) {
		const char *t = memchr(p, '\t', (size_t)(le - p));
		if (!t) return NULL;
		p = t + 1;
	}
	const char *t = n < 4 ? memchr(p, '\t', (size_t)(le - p)) : NULL; /* the name is the rest */
	*flen = (size_t)((t ? t : le) - p);
	return p;
}

int pp_wifi_parse_networks(const char *scan, size_t scan_len, const char *saved, size_t saved_len,
                           struct pp_wifi_net *out, int max)
{
	int n = 0;
	const char *p = scan, *end = scan + scan_len;
	while (p < end) {
		const char *nl = memchr(p, '\n', (size_t)(end - p));
		const char *le = nl ? nl : end;
		size_t sl, fl, nm;
		const char *sig = field(p, le, 2, &sl), *fla = field(p, le, 3, &fl), *name = field(p, le, 4, &nm);
		p = nl ? nl + 1 : end;
		if (!sig || !fla || !name) continue;
		struct pp_wifi_net net;
		memset(&net, 0, sizeof net);
		if (pp_ssid_unescape(name, nm, &net.ssid) < 0 || pp_ssid_hidden(&net.ssid)) continue;
		net.signal = to_int(sig, sl, -100);
		char flags[200];
		copy_word(flags, sizeof flags, fla, fl);
		net.sec = pp_wifi_security(flags);
		int at = -1;
		for (int i = 0; i < n; i++) {
			if (pp_ssid_eq(&out[i].ssid, &net.ssid)) { at = i; break; }
		}
		if (at >= 0) { /* the strongest access point of that name */
			if (net.signal > out[at].signal) out[at] = net;
			continue;
		}
		if (n < max) { out[n++] = net; continue; }
		int weakest = 0; /* full: the weakest makes room */
		for (int i = 1; i < n; i++) {
			if (out[i].signal < out[weakest].signal) weakest = i;
		}
		if (net.signal > out[weakest].signal) out[weakest] = net;
	}
	for (int i = 1; i < n; i++) { /* strongest first; equal ones keep their order */
		struct pp_wifi_net t = out[i];
		int j = i;
		while (j > 0 && out[j - 1].signal < t.signal) { out[j] = out[j - 1]; j--; }
		out[j] = t;
	}
	p = saved; end = saved + saved_len;
	while (p < end) {
		const char *nl = memchr(p, '\n', (size_t)(end - p));
		const char *le = nl ? nl : end;
		struct pp_ssid s;
		if (pp_ssid_from_hex(p, (size_t)(le - p), &s) == 0) {
			for (int i = 0; i < n; i++) {
				if (pp_ssid_eq(&out[i].ssid, &s)) out[i].saved = 1;
			}
		}
		p = nl ? nl + 1 : end;
	}
	return n;
}

/* ---- files and commands ---- */

static const char *run_dir(void) { return pp_env("PP_PPWIFI_RUN", "/run/ppwifi"); }

int pp_wifi_available(void)
{
	if (!pp_cap.wifi) return 0; /* a device without Wi-Fi (device_facts.h PP_CAP_WIFI): the same, whatever the image holds */
	static atomic_int known = -1; /* the status thread and the UI thread both ask */
	int k = atomic_load(&known);
	if (k < 0) {
		k = access(pp_env("PP_PPWIFI_CONF", "/etc/ppwifi/device.conf"), F_OK) == 0;
		atomic_store(&known, k);
	}
	return k;
}

/* The whole small file, or -1. tmpfs: no card access. */
static ssize_t read_small(const char *name, char *buf, size_t cap)
{
	char path[300];
	snprintf(path, sizeof path, "%s/%s", run_dir(), name);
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

int pp_wifi_read_summary(struct pp_wifi_summary *s)
{
	struct pp_wifi_summary n;
	char buf[1024];
	memset(&n, 0, sizeof n);
	ssize_t got = pp_wifi_available() ? read_small("summary", buf, sizeof buf) : -1;
	if (got >= 0) pp_wifi_parse_summary(buf, (size_t)got, &n);
	int changed = memcmp(&n, s, sizeof n) != 0;
	*s = n;
	return changed;
}

int pp_wifi_connected(void)
{
	struct pp_wifi_summary s;
	memset(&s, 0, sizeof s);
	pp_wifi_read_summary(&s);
	return s.connected;
}

int pp_wifi_read_networks(struct pp_wifi_net *out, int max)
{
	static char scan[16384];
	char saved[2048];
	if (!pp_wifi_available()) return 0;
	ssize_t sn = read_small("scan_results", scan, sizeof scan);
	ssize_t vn = read_small("saved", saved, sizeof saved);
	if (sn < 0) return 0;
	return pp_wifi_parse_networks(scan, (size_t)sn, saved, vn < 0 ? 0 : (size_t)vn, out, max);
}

#define MAX_CHILDREN 16
static pid_t g_children[MAX_CHILDREN];

void pp_wifi_reap(void)
{
	for (int i = 0; i < MAX_CHILDREN; i++) {
		if (g_children[i] > 0 && waitpid(g_children[i], NULL, WNOHANG) != 0) g_children[i] = 0;
	}
}

/* One of PaperPlane's commands in /lib/paperplane, not waited for (each returns at once). Returns
 * posix_spawn's error, 0 when it started. */
static int spawn_base(const char *prog, const char *word, const char *arg1, const char *arg2)
{
	pp_wifi_reap();
	char path[300];
	snprintf(path, sizeof path, "%s/%s", pp_env("PAPERPLANE_LIB", "/lib/paperplane"), prog);
	posix_spawn_file_actions_t fa;
	posix_spawn_file_actions_init(&fa);
	for (int fd = 0; fd < 3; fd++) posix_spawn_file_actions_addopen(&fa, fd, "/dev/null", O_RDWR, 0);
	char *argv[] = { path, (char *)word, (char *)arg1, (char *)arg2, NULL };
	if (!arg1) argv[2] = NULL;
	else if (!arg2) argv[3] = NULL;
	pid_t pid;
	int err = posix_spawn(&pid, path, &fa, NULL, argv, environ);
	posix_spawn_file_actions_destroy(&fa);
	if (err) return err;
	for (int i = 0; i < MAX_CHILDREN; i++) {
		if (g_children[i] <= 0) { g_children[i] = pid; return 0; }
	}
	return 0; /* untracked: reaped by nobody until the menu exits; the command returns at once */
}

int pp_base_command(const char *prog, const char *word, const char *arg1)
{
	return spawn_base(prog, word, arg1, NULL);
}

int pp_wifi_command(const char *word, const char *arg1, const char *arg2)
{
	if (!pp_wifi_available()) return -1;
	int err = spawn_base("ppwifi", word, arg1, arg2);
	/* Never the network's name (every first argument is one, in hex: the log is on GAMES and in BOOT's record) nor
	 * the password: each is only said to be there. */
	if (err) {
		pp_log_event("wifi_cmd", "word=%s spawn=%s", word, strerror(err));
		return -1;
	}
	pp_log_event("wifi_cmd", "word=%s%s%s", word, arg1 ? " ssid=set" : "", arg2 ? " psk=set" : "");
	return 0;
}

/* ---- PaperPlane's clock ---- */

int pp_time_auto_available(void)
{
	static atomic_int known = -1;
	int k = atomic_load(&known);
	if (k < 0) {
		char path[300];
		snprintf(path, sizeof path, "%s/pptime", pp_env("PAPERPLANE_LIB", "/lib/paperplane"));
		k = pp_wifi_available() && access(path, X_OK) == 0 && access(pp_env("PP_SNTP", "/usr/sbin/ppsntp"), X_OK) == 0;
		atomic_store(&known, k);
	}
	return k;
}

int pp_time_auto_read(void)
{
	char path[600], c = '1';
	snprintf(path, sizeof path, "%s/PaperPlane/time/auto", pp_env("PAPERPLANE_GAMES", "/mnt/games")); /* pp_games_root */
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd >= 0) {
		if (read(fd, &c, 1) != 1) c = '1';
		close(fd);
	}
	return c != '0';
}

int pp_time_auto_set(int on)
{
	if (!pp_time_auto_available()) return -1;
	int err = spawn_base("pptime", "auto", on ? "on" : "off", NULL);
	if (err) {
		pp_log_event("time_cmd", "auto=%s spawn=%s", on ? "on" : "off", strerror(err));
		return -1;
	}
	pp_log_event("time_cmd", "auto=%s", on ? "on" : "off");
	return 0;
}

/* ---- PaperPlane's SSH server ---- */

int pp_ssh_available(void)
{
	static atomic_int known = -1;
	int k = atomic_load(&known);
	if (k < 0) {
		char path[300];
		snprintf(path, sizeof path, "%s/ppssh", pp_env("PAPERPLANE_LIB", "/lib/paperplane"));
		k = pp_wifi_available() && access(path, X_OK) == 0 && access(pp_env("PP_DROPBEAR", "/usr/sbin/dropbear"), X_OK) == 0;
		atomic_store(&known, k);
	}
	return k;
}

int pp_ssh_read(void)
{
	char path[600], c = '0';
	snprintf(path, sizeof path, "%s/PaperPlane/ssh/enabled", pp_env("PAPERPLANE_GAMES", "/mnt/games")); /* pp_games_root */
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd >= 0) {
		if (read(fd, &c, 1) != 1) c = '0';
		close(fd);
	}
	return c == '1';
}

int pp_ssh_set(int on)
{
	if (!pp_ssh_available()) return -1;
	int err = spawn_base("ppssh", on ? "on" : "off", NULL, NULL);
	if (err) {
		pp_log_event("ssh_cmd", "%s spawn=%s", on ? "on" : "off", strerror(err));
		return -1;
	}
	pp_log_event("ssh_cmd", "%s", on ? "on" : "off");
	return 0;
}

static pthread_mutex_t g_m = PTHREAD_MUTEX_INITIALIZER;
static struct pp_wifi_summary g_status;

int pp_wifi_status_poll(void)
{
	struct pp_wifi_summary n, old;
	memset(&n, 0, sizeof n);
	pp_wifi_read_summary(&n);
	pthread_mutex_lock(&g_m);
	old = g_status;
	g_status = n;
	pthread_mutex_unlock(&g_m);
	/* Only what the status bar and the Settings row show. */
	return pp_wifi_icon_for(&n) != pp_wifi_icon_for(&old) || n.wifi != old.wifi || !pp_ssid_eq(&n.ssid, &old.ssid);
}

void pp_wifi_status_get(struct pp_wifi_summary *out)
{
	pthread_mutex_lock(&g_m);
	*out = g_status;
	pthread_mutex_unlock(&g_m);
}
