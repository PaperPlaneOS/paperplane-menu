/* SPDX-License-Identifier: GPL-3.0-or-later */
/* pp-romm: PaperPlane's RomM downloader, a helper the menu starts (Settings > Apps > RomM; src/features/romm.h).
 *
 *   pp-romm signin             the server's address and a pairing code on standard input (two lines): the code is changed
 *                              for a token (RomM 4.8 or later), saved with the address in GAMES
 *                              PaperPlane/accounts/romm.txt; the result in the run folder's signin file and as the exit
 *                              status
 *   pp-romm list systems       the server's platforms that a system here plays
 *   pp-romm list games ID KEY  a platform's games, for the system KEY
 *   pp-romm list bios          the BIOS files of those platforms
 *                              A list goes to the run folder: a line a row in list.tsv, and in list how far it is
 *                              (result= loading, ok or an error; rows= the whole rows written; total=).
 *   pp-romm start              downloads what is queued, oldest first, until nothing is left
 *
 * The queue is a folder, PaperPlane/romm/queue: a file a download, put there by the menu whole (romm.h), removed when it
 * is done or has failed. A game's files gather in Roms/.pp-romm/<id> and go to the system's folder complete: one that is
 * several files as a folder of its own, with a playlist when it has several discs and none. A transfer cut off (the menu
 * holds a run for each game played, and servers hang up meanwhile) goes on where it was. A BIOS file goes to Bios, checked
 * against RomM's CRC. Its file taken out of the queue cancels a download under way. The cover goes to boxart when the game has none.
 *
 * As the scraper, nothing runs at boot; a run is a session of its own at the lowest priority, SIGSTOP and SIGCONT hold it,
 * SIGTERM ends it keeping the queue, SIGUSR1 ends it and drops the queue. Without an answer for GIVE_UP_MS it stops with
 * the reason, keeping the queue. No address, name or token is ever logged. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/file.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/syscall.h>
#endif

#include "folders.h"
#include "rm_mdns.h"
#include "rm_text.h"
#include "ss_http.h"
#include "ss_ident.h"
#include "ss_json.h"
#include "ss_util.h"
#include "systems.h"
#include "version.h"

#define CLOCK_FLOOR 1796083200 /* pp_scrape.c: certificates cannot be checked before it */
#define FREE_MIN (256ull << 20)
#define JSON_MAX (64u << 20)
#define COVER_MAX (8ll << 20)
#define COVER_SIDE 1000 /* the menu's largest picture */
#define TOKENS 131072   /* one page's: a game's are free again once it is read */
#define PAGE 100
#define FILES_MAX 512
#define LOG_MAX (128 * 1024)
#define RETRY_MS 5000
#define GIVE_UP_MS 300000
#define TRIES 3         /* of a file the server fails on */
#define TICK_MS 250
#define ROMS_TMP ".pp-romm"

static struct {
	char games[512], run[512], dir[600], queue[640], account[640], log[640], wifi_lease[600], net_clock[600], curl[256], cacert[256];
} P;

static struct {
	pthread_mutex_t m; /* what the state file shows */
	char reason[16], fatal[16];
	char system[16], name[256];
	int done, failed, gen, left;
	long long size, had;   /* the download under way: all its files, those complete */
	char part[1400];       /* the file being written: its size is added to had */
	char job[700];         /* the file in the queue of the download under way */
	char changed[200];
	struct ss_http_cfg http;
	char base[RM_URL_MAX + 16], auth[520], resolve[400];
	struct ssj_tok *tok;
} g = { .m = PTHREAD_MUTEX_INITIALIZER };

static volatile sig_atomic_t g_stop; /* 1: keep the queue, 2: drop it */
static volatile int g_cancel;        /* the menu took the download under way out of the queue */

static const char *env_or(const char *name, const char *fallback)
{
	const char *v = getenv(name);
	return v && *v ? v : fallback;
}

/* The shared sources' (listing.c, systems.c, folders.c). */
const char *pp_env(const char *name, const char *fallback) { return env_or(name, fallback); }

#ifdef PP_ROMM_TEST
#define TEST_ENV(name, fallback) env_or(name, fallback)
static long test_ms(long v)
{
	const char *s = getenv("PP_ROMM_TEST_SCALE");
	return s && atoi(s) > 0 ? v / atoi(s) : v;
}
#else
#define TEST_ENV(name, fallback) (fallback)
#define test_ms(v) (v)
#endif

static void rlog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void rlog(const char *fmt, ...)
{
	char line[512];
	time_t t = time(NULL);
	struct tm tm;
	struct stat st;
	va_list ap;
	gmtime_r(&t, &tm);
	int n = (int)strftime(line, sizeof line, "%Y-%m-%d %H:%M:%S ", &tm);
	va_start(ap, fmt);
	n += vsnprintf(line + n, sizeof line - (size_t)n - 1, fmt, ap);
	va_end(ap);
	if (n > (int)sizeof line - 2) n = (int)sizeof line - 2;
	line[n++] = '\n';
	if (!stat(P.log, &st) && st.st_size > LOG_MAX) {
		char old[700];
		snprintf(old, sizeof old, "%s.1", P.log);
		rename(P.log, old);
	}
	int fd = open(P.log, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
	if (fd < 0) return;
	if (write(fd, line, (size_t)n) < 0) {}
	close(fd);
}

void pp_log(const char *fmt, ...) { (void)fmt; } /* folders.c names folders: not in this log */

static void paths(void)
{
	snprintf(P.games, sizeof P.games, "%s", env_or("PAPERPLANE_GAMES", "/mnt/games"));
	snprintf(P.run, sizeof P.run, "%s", env_or("PP_ROMM_RUN", "/run/ppromm"));
	snprintf(P.dir, sizeof P.dir, "%s/PaperPlane/romm", P.games);
	snprintf(P.queue, sizeof P.queue, "%s/queue", P.dir);
	snprintf(P.account, sizeof P.account, "%s/PaperPlane/accounts/romm.txt", P.games);
	snprintf(P.log, sizeof P.log, "%s/PaperPlane/logs/romm.txt", P.games);
	snprintf(P.wifi_lease, sizeof P.wifi_lease, "%s/lease", env_or("PP_PPWIFI_RUN", "/run/ppwifi"));
	snprintf(P.net_clock, sizeof P.net_clock, "%s/clock", env_or("PP_PPNET_RUN", "/run/ppnet"));
	snprintf(P.curl, sizeof P.curl, "%s", TEST_ENV("PP_CURL", "/usr/bin/curl"));
	snprintf(P.cacert, sizeof P.cacert, "%s", TEST_ENV("PP_ROMM_CACERT", "/etc/ssl/certs/ca-certificates.crt"));
}

static void nap(long ms)
{
	struct timespec ts = { ms / 1000, ms % 1000 * 1000000L };
	nanosleep(&ts, NULL);
}

/* ---- requests ---- */

/* How a request ended, as the word for it (the menu's messages: romm_screen.c). */
enum answer { A_OK, A_NET, A_WIFI, A_CLOCK, A_CERT, A_LOGIN, A_DENIED, A_NONE, A_SERVER, A_BAD, A_FULL, A_STOP };
static const char *const g_words[] = { "ok", "noconn", "wifi", "clock", "cert", "login", "denied", "gone", "down", "notromm", "full", "stopped" };

static int secure(void) { return !strncmp(g.base, "https://", 8); }

/* The base address in use from here on, its .local name looked up. */
static void use_base(const char *url)
{
	char host[RM_URL_MAX], ip[20];
	int port;
	snprintf(g.base, sizeof g.base, "%s", url);
	g.http.lan_http = !secure();
	g.http.resolve = NULL;
	const size_t n = !rm_url_host(url, host, sizeof host, &port) ? strlen(host) : 0;
	if (n > 6 && !strcasecmp(host + n - 6, ".local") && access(P.wifi_lease, F_OK) == 0 && !rm_mdns(host, ip, sizeof ip)) {
		snprintf(g.resolve, sizeof g.resolve, "%s:%d:%s", host, port, ip);
		g.http.resolve = g.resolve;
	}
}

static enum answer ready(void)
{
	if (g_stop) return A_STOP;
	if (access(P.wifi_lease, F_OK)) return A_WIFI;
	if (secure() && (access(P.net_clock, F_OK) || time(NULL) < CLOCK_FLOOR)) return A_CLOCK;
	return A_OK;
}

static enum answer classify(const struct ss_http *h)
{
	if (g_stop) return A_STOP;
	switch (h->curl_rc) {
	case 23: return A_FULL;
	case 35: case 51: case 60: case 77: return A_CERT;
	default: break;
	}
	if (h->code == 401) return A_LOGIN;
	if (h->code == 403) return A_DENIED;
	if (h->code == 408 || h->code == 429 || h->code >= 500) return A_SERVER;
	if (h->code >= 400) return A_NONE;
	if (h->curl_rc) return A_NET;
	return h->code >= 200 && h->code < 300 ? A_OK : A_BAD;
}

/* path of the server (post: a JSON body to send) as a buffer (freed by the caller), NULL unless A_OK. */
static enum answer request(const char *path, const char *post, char **body, size_t *len)
{
	char url[1400], out[700];
	struct ss_http h;
	*body = NULL;
	enum answer a = ready();
	if (a != A_OK) return a;
	snprintf(url, sizeof url, "%s%s", g.base, path);
	snprintf(out, sizeof out, "%s/reply-%ld", P.run, (long)getpid());
	g.http.post_type = "application/json";
	a = ss_http_send(&g.http, url, post, out, 60, JSON_MAX, 1, &h) ? (g_stop ? A_STOP : A_NET) : classify(&h);
	if (a == A_OK && !(*body = ss_read_file(out, JSON_MAX, len))) a = A_BAD;
	unlink(out);
	if (a != A_OK) rlog("request answer=%s code=%d curl=%d", g_words[a], h.code, h.curl_rc);
	return a;
}

static int parse(struct ssj *j, const char *body, size_t len) { return ssj_parse(j, body, len, g.tok, TOKENS); }

static void text_of(const struct ssj *j, int obj, const char *key, char *out, size_t cap)
{
	int t = ssj_get(j, obj, key);
	out[0] = 0;
	if (t >= 0 && ssj_str(j, t, out, cap) >= 0 && j->tok[t].type == SSJ_PRIM && !strcmp(out, "null")) out[0] = 0;
}

static long long number_of(const struct ssj *j, int obj, const char *key)
{
	long long v;
	int t = ssj_get(j, obj, key);
	return t >= 0 && !ssj_long(j, t, &v) ? v : -1;
}

/* A true, 0 false, -1 absent. */
static int flag_of(const struct ssj *j, int obj, const char *key)
{
	int t = ssj_get(j, obj, key);
	return t < 0 ? -1 : ssj_eq(j, t, "true");
}

static int read_account(void)
{
	char text[1200], url[RM_URL_MAX + 16], token[500];
	if (ss_read_small(P.account, text, sizeof text) <= 0 || !ss_kv(text, "url", url, sizeof url) || !ss_kv(text, "token", token, sizeof token) ||
	    !url[0] || !token[0])
		return -1;
	snprintf(g.auth, sizeof g.auth, "Bearer %s", token);
	memset(text, 0, sizeof text);
	memset(token, 0, sizeof token);
	g.http.auth = g.auth;
	use_base(url);
	return 0;
}

/* ---- sign-in ---- */

/* A RomM server at url: its answer. */
static enum answer is_romm(const char *url)
{
	char *body;
	size_t len;
	struct ssj j;
	use_base(url);
	enum answer a = request("/api/heartbeat", NULL, &body, &len);
	if (a != A_OK) return a == A_NONE || a == A_LOGIN || a == A_DENIED ? A_BAD : a;
	if (parse(&j, body, len) || ssj_path(&j, 0, "SYSTEM", "VERSION", NULL) < 0) a = A_BAD;
	free(body);
	return a;
}

static enum answer exchange(const char *code, char *token, size_t cap)
{
	char post[120], *body;
	size_t len;
	struct ssj j;
	snprintf(post, sizeof post, "{\"code\":\"%s\"}", code); /* letters, digits and "-" only */
	enum answer a = request("/api/client-tokens/exchange", post, &body, &len);
	memset(post, 0, sizeof post);
	if (a != A_OK) return a;
	token[0] = 0;
	if (!parse(&j, body, len)) text_of(&j, 0, "raw_token", token, cap);
	memset(body, 0, len);
	free(body);
	return token[0] && !strpbrk(token, "\r\n") ? A_OK : A_BAD;
}

static const char *sign_in(const char *typed, const char *typed_code)
{
	char url[RM_URL_MAX + 16], host[RM_URL_MAX], code[40], token[500] = "", text[1000], dir[700];
	int guessed, port, n = 0, dash = 0;
	if (rm_url_read(typed, url, sizeof url, &guessed)) return "address";
	if (rm_url_host(url, host, sizeof host, &port)) return "address";
	if (!strncmp(url, "http://", 7) && !rm_host_is_home(host)) return "insecure";
	for (const char *p = typed_code; *p && n + 1 < (int)sizeof code; p++) {
		if (*p == ' ') continue;
		if (*p >= 'a' && *p <= 'z') code[n++] = (char)(*p - 32);
		else if ((*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '-') code[n++] = *p;
		else return "wrong";
		dash |= *p == '-';
	}
	code[n] = 0;
	if (!n) return "wrong";
	enum answer a = is_romm(url);
	if (guessed && !strncmp(url, "http://", 7) && (a == A_BAD || a == A_NET)) { /* the same port, with TLS */
		char other[sizeof url];
		snprintf(other, sizeof other, "https://%.*s", (int)sizeof other - 9, url + 7);
		if (is_romm(other) == A_OK) {
			a = A_OK;
			snprintf(url, sizeof url, "%s", other);
		} else {
			use_base(url);
		}
	}
	if (a != A_OK) return a == A_WIFI ? "noconn" : g_words[a];
	a = exchange(code, token, sizeof token);
	if (a == A_NONE && dash) { /* shown in two halves, sent as one */
		char *o = code;
		for (const char *p = code; *p; p++)
			if (*p != '-') *o++ = *p;
		*o = 0;
		a = exchange(code, token, sizeof token);
	}
	memset(code, 0, sizeof code);
	if (a == A_NONE || a == A_LOGIN || a == A_DENIED) return "wrong";
	if (a == A_SERVER) return "down";
	if (a != A_OK) return a == A_WIFI ? "noconn" : g_words[a];
	/* a token that may read what this needs */
	char *body;
	size_t len;
	snprintf(g.auth, sizeof g.auth, "Bearer %s", token);
	g.http.auth = g.auth;
	a = request("/api/platforms", NULL, &body, &len);
	free(body);
	if (a == A_LOGIN || a == A_DENIED) return "denied";
	if (a != A_OK) return a == A_WIFI ? "noconn" : g_words[a];
	n = snprintf(text, sizeof text, "url=%s\ntoken=%s\n", url, token);
	memset(token, 0, sizeof token);
	snprintf(dir, sizeof dir, "%s/PaperPlane/accounts", P.games);
	const char *r = ss_mkdirs(dir) || ss_write_file(P.account, text, (size_t)n) ? "failed" : "ok";
	memset(text, 0, sizeof text);
	return r;
}

static void run_file(const char *name, const char *text, size_t n)
{
	char p[700], tmp[720];
	snprintf(p, sizeof p, "%s/%s", P.run, name);
	snprintf(tmp, sizeof tmp, "%s/.%s.tmp", P.run, name);
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0) return;
	int ok = write(fd, text, n) == (ssize_t)n;
	close(fd);
	if (ok) rename(tmp, p);
	else unlink(tmp);
}

static int cmd_signin(void)
{
	char in[400], b[64], *code = "";
	size_t got = 0;
	for (;;) {
		ssize_t r = read(0, in + got, sizeof in - 1 - got);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) break;
		got += (size_t)r;
		if (got >= sizeof in - 1) break;
	}
	in[got] = 0;
	char *nl = strchr(in, '\n');
	if (nl) {
		*nl = 0;
		code = nl + 1;
		code[strcspn(code, "\r\n")] = 0;
	}
	const char *r = sign_in(in, code);
	memset(in, 0, sizeof in);
	rlog("signin result=%s https=%d", r, secure());
	run_file("signin", b, (size_t)snprintf(b, sizeof b, "result=%s\n", r));
	return strcmp(r, "ok") ? 1 : 0;
}

/* ---- what is on the card ---- */

static struct pp_roms g_roms;
static char g_paths[PP_SOURCES_MAX][PP_FOLDER_PATH];

/* The folders a system's games are in, its own first. */
static int system_paths(const struct pp_system *sys) { return pp_roms_paths(&g_roms, P.games, sys, g_paths, PP_SOURCES_MAX); }

/* Where a system's new games go: the folder its games are in (Knulli's fbneo, say, beside our empty arcade), or its own. */
static void system_dir(const struct pp_system *sys, char *out, size_t cap)
{
	snprintf(out, cap, "%s/Roms/%s", P.games, sys->folder);
	if (system_paths(sys) > 0) snprintf(out, cap, "%s", g_paths[0]);
}

static const struct pp_system *system_of(const char *key)
{
	for (int i = 0; i < pp_system_count; i++)
		if (!strcmp(pp_systems[i].key, key)) return &pp_systems[i];
	return NULL;
}

/* ---- a game as RomM has it ---- */

struct file {
	long long id, size;
	char from[256], name[256]; /* on the server, on the card */
};
struct game {
	long long id, size;
	char title[256], name[256]; /* name: its file on the card, or its folder's */
	char cover[2][600];         /* the large one, the small one */
	int many;                   /* several files: a folder */
	int playable, n;
	struct file f[FILES_MAX];
};

/* Whether a file is part of the game itself, not something beside it (a manual, a patch, a translation). */
static int is_game_file(const struct ssj *j, int t)
{
	char c[32];
	text_of(j, t, "category", c, sizeof c);
	return !c[0] || !strcmp(c, "game");
}

/* The game at t for sys. 0, or -1 when it has nothing that can be downloaded. */
static int read_game(const struct ssj *j, int t, const struct pp_system *sys, struct game *m)
{
	char fs_name[256];
	memset(m, 0, offsetof(struct game, f));
	m->id = number_of(j, t, "id");
	if (m->id < 0) return -1;
	text_of(j, t, "fs_name", fs_name, sizeof fs_name);
	text_of(j, t, "name", m->title, sizeof m->title);
	if (!m->title[0]) text_of(j, t, "fs_name_no_ext", m->title, sizeof m->title);
	if (!m->title[0]) snprintf(m->title, sizeof m->title, "%s", fs_name);
	text_of(j, t, "path_cover_large", m->cover[0], sizeof m->cover[0]);
	text_of(j, t, "path_cover_small", m->cover[1], sizeof m->cover[1]);
	if (rm_file_name(fs_name, m->name, sizeof m->name)) return -1;
	const int files = ssj_get(j, t, "files");
	if (files >= 0 && j->tok[files].type == SSJ_ARRAY) {
		for (int k = files + 1, i = 0; i < j->tok[files].count; i++, k = j->tok[k].next) {
			if (!is_game_file(j, k)) continue;
			if (m->n == FILES_MAX) return -1;
			struct file *f = &m->f[m->n];
			f->id = number_of(j, k, "id");
			f->size = number_of(j, k, "file_size_bytes");
			text_of(j, k, "file_name", f->from, sizeof f->from);
			if (f->id < 0 || rm_file_name(f->from, f->name, sizeof f->name)) continue;
			m->n++;
		}
	}
	if (!m->n) return -1;
	for (int i = 0; i < m->n; i++) {
		if (m->f[i].size > 0) m->size += m->f[i].size;
		m->playable |= rm_has_ext(m->f[i].name, sys->exts);
	}
	if (flag_of(j, t, "missing_from_fs") == 1) m->playable = 0;
	m->many = m->n > 1;
	if (!m->many) snprintf(m->name, sizeof m->name, "%s", m->f[0].name);
	return 0;
}

/* ---- lists ---- */

enum { ROW_NEW, ROW_HERE, ROW_CANNOT, ROW_QUEUED, ROW_OTHER }; /* romm.h enum pp_romm_have */

static FILE *g_rows;
static long g_nrows, g_total;

/* A row: id, state, size, the system's key, the file's name on the card, a check (a BIOS file's CRC), its title. */
static void row(long long id, int have, long long size, const char *key, const char *file, const char *check, const char *title)
{
	char f[256], t[256];
	ss_line_text(file, strlen(file), f, sizeof f);
	ss_line_text(title, strlen(title), t, sizeof t);
	fprintf(g_rows, "%lld\t%d\t%lld\t%s\t%s\t%s\t%s\n", id, have, size, key, f, check, t);
	g_nrows++;
}

static void list_state(const char *result)
{
	char b[120];
	fflush(g_rows);
	run_file("list", b, (size_t)snprintf(b, sizeof b, "result=%s\nrows=%ld\ntotal=%ld\n", result, g_nrows, g_total));
}

static int queued(char kind, long long id)
{
	char p[700];
	snprintf(p, sizeof p, "%s/%c%lld", P.queue, kind, id);
	return access(p, F_OK) == 0;
}

struct platform {
	long long id;
	int games, bios; /* -1: not known */
	const struct pp_system *sys;
	char name[96];
};

static int by_name(const void *a, const void *b)
{
	const struct platform *x = a, *y = b;
	return x->sys != y->sys ? (x->sys > y->sys) - (x->sys < y->sys) : strcasecmp(x->name, y->name);
}

static enum answer read_platforms(struct platform *p, int max, int *count)
{
	char *body, fs[96], slug[96];
	size_t len;
	struct ssj j;
	*count = 0;
	enum answer a = request("/api/platforms", NULL, &body, &len);
	if (a != A_OK) return a;
	if (parse(&j, body, len) || j.tok[0].type != SSJ_ARRAY) {
		free(body);
		return A_BAD;
	}
	for (int k = 1, i = 0; i < j.tok[0].count && *count < max; i++, k = j.tok[k].next) {
		struct platform *q = &p[*count];
		text_of(&j, k, "fs_slug", fs, sizeof fs);
		text_of(&j, k, "slug", slug, sizeof slug);
		if (!(q->sys = rm_system(fs, slug)) || (q->id = number_of(&j, k, "id")) < 0) continue;
		q->games = (int)number_of(&j, k, "rom_count");
		q->bios = (int)number_of(&j, k, "firmware_count");
		text_of(&j, k, "custom_name", q->name, sizeof q->name);
		if (!q->name[0]) text_of(&j, k, "name", q->name, sizeof q->name);
		if (!q->name[0]) snprintf(q->name, sizeof q->name, "%s", q->sys->title);
		(*count)++;
	}
	free(body);
	qsort(p, (size_t)*count, sizeof *p, by_name); /* the menu's order */
	return A_OK;
}

#define PLATFORMS_MAX 256

static enum answer list_systems(void)
{
	static struct platform p[PLATFORMS_MAX];
	int n;
	enum answer a = read_platforms(p, PLATFORMS_MAX, &n);
	for (int i = 0; i < n; i++)
		if (p[i].games) row(p[i].id, ROW_NEW, p[i].games, p[i].sys->key, "", "", p[i].name);
	g_total = g_nrows;
	return a;
}

struct page { const struct pp_system *sys; int seen, paths; struct game m; };

static int page_game(void *arg, const struct ssj *j, int list, int item)
{
	struct page *p = arg;
	char path[1200];
	(void)list;
	p->seen++;
	if (read_game(j, item, p->sys, &p->m)) return 0;
	int have = p->m.playable ? ROW_NEW : ROW_CANNOT;
	for (int i = 0; i < p->paths && have != ROW_HERE; i++) {
		snprintf(path, sizeof path, "%s/%s", g_paths[i], p->m.name);
		if (access(path, F_OK) == 0) have = ROW_HERE;
	}
	if (have == ROW_NEW && queued('g', p->m.id)) have = ROW_QUEUED;
	row(p->m.id, have, p->m.size, p->sys->key, p->m.name, "", p->m.title);
	return 0; /* read: its tokens are free again */
}

static enum answer list_games(const char *id, const char *key)
{
	static struct page p;
	static const char *const lists[] = { "items", NULL };
	const struct ssj_pick pick = { lists, page_game, &p };
	if (!(p.sys = system_of(key))) return A_BAD;
	pp_roms_read(P.games, p.sys, &g_roms);
	p.paths = system_paths(p.sys);
	for (long offset = 0;; offset += PAGE) {
		char path[300], *body;
		size_t len;
		struct ssj j;
		snprintf(path, sizeof path, "/api/roms?platform_ids=%lld&order_by=name&order_dir=asc&limit=%d&offset=%ld"
		                            "&with_files=true&with_char_index=false&with_filter_values=false",
		         atoll(id), PAGE, offset);
		enum answer a = request(path, NULL, &body, &len);
		if (a != A_OK) return a;
		p.seen = 0;
		int bad = ssj_parse_pick(&j, body, len, g.tok, TOKENS, &pick) || ssj_get(&j, 0, "items") < 0;
		if (!bad) g_total = (long)number_of(&j, 0, "total");
		free(body);
		if (bad) return A_BAD;
		if (p.seen < PAGE || offset + PAGE >= g_total) return A_OK;
		list_state("loading");
	}
}

/* The CRC-32 of a file in eight hex digits, 0 or -1. */
static int file_crc(const char *path, char out[9])
{
	static unsigned char b[65536];
	uint32_t c = 0;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	ssize_t n;
	while ((n = read(fd, b, sizeof b)) > 0) c = ss_crc32(c, b, (size_t)n);
	close(fd);
	snprintf(out, 9, "%08x", c);
	return n < 0 ? -1 : 0;
}

/* The folder of a system's BIOS files (the key of a row, of a job): Bios, or the system's own in it (the Amiga's). */
static void bios_dir(const char *key, char *out, size_t cap)
{
	const char *own = NULL;
	for (int i = 0; i < pp_system_count && !own; i++)
		if (!strcmp(pp_systems[i].key, key)) own = pp_system_bios_folder(&pp_systems[i]);
	snprintf(out, cap, "%s/Bios%s%s", P.games, own ? "/" : "", own ? own : "");
}

static int bios_have(const char *key, const char *name, long long size, const char *crc)
{
	char p[2][900], dir[600], now[9];
	struct stat st;
	bios_dir(key, dir, sizeof dir);
	snprintf(p[0], sizeof p[0], "%s/%s", dir, name);
	snprintf(p[1], sizeof p[1], "%s/Bios/dc/%s", P.games, name);
	for (int i = 0; i < (strncmp(name, "dc_", 3) ? 1 : 2); i++) {
		if (stat(p[i], &st) || !S_ISREG(st.st_mode)) continue;
		if (size >= 0 && st.st_size != size) return ROW_OTHER;
		return crc[0] && !file_crc(p[i], now) && strcasecmp(now, crc) ? ROW_OTHER : ROW_HERE;
	}
	return ROW_NEW;
}

static enum answer list_bios(void)
{
	static struct platform p[PLATFORMS_MAX];
	int n;
	enum answer a = read_platforms(p, PLATFORMS_MAX, &n);
	for (int i = 0; a == A_OK && i < n; i++) {
		char path[80], from[256], name[256], known[256], crc[40], *body;
		size_t len;
		struct ssj j;
		if (!p[i].bios) continue;
		snprintf(path, sizeof path, "/api/firmware?platform_id=%lld", p[i].id);
		if ((a = request(path, NULL, &body, &len)) != A_OK) break;
		if (parse(&j, body, len) || j.tok[0].type != SSJ_ARRAY) a = A_BAD;
		for (int k = 1, q = 0; a == A_OK && q < j.tok[0].count; q++, k = j.tok[k].next) {
			const long long id = number_of(&j, k, "id"), size = number_of(&j, k, "file_size_bytes");
			text_of(&j, k, "file_name", from, sizeof from);
			text_of(&j, k, "crc_hash", crc, sizeof crc);
			if (strlen(crc) != 8 || strspn(crc, "0123456789abcdefABCDEF") != 8) crc[0] = 0;
			if (id < 0 || rm_file_name(from, name, sizeof name) || flag_of(&j, k, "missing_from_fs") == 1) continue;
			rm_bios_name(name, known, sizeof known);
			int have = queued('b', id) ? ROW_QUEUED : bios_have(p[i].sys->key, known, size, crc);
			row(id, have, size, p[i].sys->key, known, crc, from);
		}
		free(body);
		g_total = g_nrows;
		if (a == A_OK) list_state("loading");
	}
	return a;
}

static int cmd_list(int argc, char **argv)
{
	char p[700];
	snprintf(p, sizeof p, "%s/list.tsv", P.run);
	if (!(g_rows = fopen(p, "we"))) return 1;
	list_state("loading");
	enum answer a = read_account() ? A_LOGIN : A_OK;
	if (a == A_OK) {
		if (!strcmp(argv[0], "systems")) a = list_systems();
		else if (!strcmp(argv[0], "bios")) a = list_bios();
		else if (!strcmp(argv[0], "games") && argc >= 3) a = list_games(argv[1], argv[2]);
		else a = A_BAD;
	}
	list_state(a == A_WIFI ? "noconn" : g_words[a]);
	fclose(g_rows);
	return a == A_OK ? 0 : 1;
}

/* ---- the queue ---- */

struct job {
	char file[40]; /* its name in the queue: g or b, then RomM's id */
	unsigned long long seq;
	char system[16], name[256], from[256], crc[9], title[256];
	long long size;
};

/* The oldest job into job; the number of them all. */
static int next_job(struct job *job)
{
	DIR *d = opendir(P.queue);
	struct dirent *e;
	int n = 0;
	while (d && (e = readdir(d))) {
		char p[900], text[1400], v[32];
		if ((e->d_name[0] != 'g' && e->d_name[0] != 'b') || strspn(e->d_name + 1, "0123456789") != strlen(e->d_name + 1) || !e->d_name[1] ||
		    strlen(e->d_name) >= sizeof job->file)
			continue;
		snprintf(p, sizeof p, "%s/%s", P.queue, e->d_name);
		if (ss_read_small(p, text, sizeof text) <= 0) {
			unlink(p); /* a write a power cut ended */
			continue;
		}
		ss_kv(text, "seq", v, sizeof v);
		const unsigned long long seq = strtoull(v, NULL, 10);
		if (n++ && seq >= job->seq) continue;
		memset(job, 0, sizeof *job);
		snprintf(job->file, sizeof job->file, "%.39s", e->d_name);
		job->seq = seq;
		ss_kv(text, "system", job->system, sizeof job->system);
		ss_kv(text, "name", job->name, sizeof job->name);
		ss_kv(text, "from", job->from, sizeof job->from);
		ss_kv(text, "crc", job->crc, sizeof job->crc);
		ss_kv(text, "title", job->title, sizeof job->title);
		job->size = ss_kv(text, "size", v, sizeof v) && v[0] ? atoll(v) : -1;
	}
	if (d) closedir(d);
	return n;
}

static void tree_remove(const char *dir, int depth)
{
	DIR *d = opendir(dir);
	struct dirent *e;
	while (d && (e = readdir(d))) {
		char p[1600];
		struct stat st;
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
		snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
		if (!lstat(p, &st) && S_ISDIR(st.st_mode) && depth < 3) tree_remove(p, depth + 1);
		else unlink(p);
	}
	if (d) closedir(d);
	rmdir(dir);
}

static void queue_drop(void)
{
	struct job j;
	char p[900];
	while (next_job(&j) > 0) {
		snprintf(p, sizeof p, "%s/%s", P.queue, j.file);
		if (unlink(p)) break;
	}
}

/* ---- a run's state ---- */

static void write_state(const char *state)
{
	char b[1200];
	struct stat st;
	pthread_mutex_lock(&g.m);
	const char *reason = g.fatal[0] ? g.fatal : g.reason;
	long long bytes = g.had;
	if (g.part[0] && !stat(g.part, &st)) bytes += st.st_size;
	if (g.size > 0 && bytes > g.size) bytes = g.size;
	if (!state) state = reason[0] ? "waiting" : "running";
	int n = snprintf(b, sizeof b, "state=%s\nreason=%s\nsystem=%s\nname=%s\ndone=%d\ntotal=%d\nfailed=%d\nsize=%lld\nbytes=%lld\ngen=%d\nchanged=%s\n",
	                 state, reason, g.system, g.name, g.done + g.failed, g.done + g.failed + g.left, g.failed, g.size, bytes, g.gen, g.changed);
	pthread_mutex_unlock(&g.m);
	run_file("state", b, (size_t)n);
}

static volatile int g_state_run;

static void *state_main(void *arg)
{
	(void)arg;
	while (g_state_run) {
		pthread_mutex_lock(&g.m);
		const int gone = g.job[0] && !g_cancel && access(g.job, F_OK);
		if (gone) g_cancel = 1;
		pthread_mutex_unlock(&g.m);
		if (g_cancel || g_stop) ss_http_kill_all(); /* again: one may have begun just then */
		write_state(NULL);
		nap(TICK_MS);
	}
	return NULL;
}

static void set_reason(const char *r)
{
	pthread_mutex_lock(&g.m);
	snprintf(g.reason, sizeof g.reason, "%s", r);
	pthread_mutex_unlock(&g.m);
}

static void set_fatal(enum answer a)
{
	pthread_mutex_lock(&g.m);
	snprintf(g.fatal, sizeof g.fatal, "%s", g_words[a]);
	pthread_mutex_unlock(&g.m);
	rlog("stop reason=%s", g_words[a]);
}

static uint64_t g_silent; /* ms without an answer, held time left out */

/* After an answer that may change by itself: a wait. 1 to try again, 0 when the run ends (its reason set). */
static int try_again(enum answer a)
{
	if (a == A_STOP || g_stop) return 0;
	set_reason(g_words[a]);
	for (int k = 0; k < RETRY_MS / 100 && !g_stop; k++) nap(test_ms(100) ? test_ms(100) : 1);
	g_silent += RETRY_MS;
	if (g_stop) return 0;
	if (g_silent >= GIVE_UP_MS) {
		set_fatal(a);
		return 0;
	}
	char base[sizeof g.base];
	snprintf(base, sizeof base, "%s", g.base);
	use_base(base); /* the name's address may have changed */
	return 1;
}

static void answered(void)
{
	g_silent = 0;
	set_reason("");
}

/* ---- downloads ---- */

enum outcome { J_DONE, J_FAILED, J_END, J_CANCELLED };

static int card_has_room(const char *dir, long long more)
{
	struct statvfs v;
	if (statvfs(dir, &v)) return 1;
	unsigned long long free_b = (unsigned long long)v.f_bavail * v.f_frsize;
#ifdef PP_ROMM_TEST
	const char *f = getenv("PP_ROMM_TEST_FREE");
	if (f && *f) free_b = strtoull(f, NULL, 10);
#endif
	return free_b >= FREE_MIN + (unsigned long long)(more > 0 ? more : 0);
}

/* path of the server into out, going on where out ends, until it has size bytes (-1: whatever comes). */
static enum outcome fetch(const char *path, const char *out, long long size)
{
	char url[1400];
	int fails = 0;
	struct stat st;
	snprintf(url, sizeof url, "%s%s", g.base, path);
	pthread_mutex_lock(&g.m);
	snprintf(g.part, sizeof g.part, "%s", out);
	pthread_mutex_unlock(&g.m);
	for (;;) {
		struct ss_http h;
		if (g_cancel) return J_CANCELLED;
		memset(&h, 0, sizeof h);
		long long had = stat(out, &st) ? 0 : (long long)st.st_size;
		if (size >= 0 && had == size && had) return J_DONE;
		if (size >= 0 && had > size) {
			unlink(out);
			had = 0;
		}
		enum answer a = ready();
		if (a == A_OK) {
			g.http.resume = 1;
			a = ss_http_get(&g.http, url, out, 0, 0, 0, &h) ? (g_stop ? A_STOP : A_NET) : classify(&h);
			g.http.resume = 0;
			long long now = stat(out, &st) ? 0 : (long long)st.st_size;
			if (g_cancel) return J_CANCELLED;
			if (now > had) answered(); /* some of it came: the connection works */
			if (a == A_OK && !size) close(open(out, O_WRONLY | O_CREAT | O_CLOEXEC, 0644)); /* curl makes no empty file */
			if (a == A_OK && (size < 0 || now == size)) return J_DONE;
			if (a == A_OK || h.curl_rc == 33 || h.code == 416) { /* another size than RomM said, or no resuming: from its start, once */
				unlink(out);
				if (++fails < 2) continue;
				a = A_NONE;
			}
		}
		if (a == A_STOP) return J_END;
		if (a == A_NONE || a == A_BAD || (a == A_SERVER && ++fails >= TRIES)) {
			rlog("file failed answer=%s code=%d", g_words[a], h.code);
			return J_FAILED;
		}
		if (a == A_LOGIN || a == A_DENIED || a == A_FULL || a == A_CERT) {
			set_fatal(a);
			return J_END;
		}
		if (!try_again(a)) return J_END;
	}
}

static void changed(const char *key)
{
	pthread_mutex_lock(&g.m);
	g.gen++;
	int in = 0;
	for (const char *p = g.changed; *p;) {
		size_t k = strcspn(p, ",");
		in |= k == strlen(key) && !strncmp(p, key, k);
		p += k + (p[k] == ',');
	}
	size_t n = strlen(g.changed);
	if (!in) snprintf(g.changed + n, sizeof g.changed - n, "%s%s", n ? "," : "", key);
	pthread_mutex_unlock(&g.m);
}

/* A picture the menu shows: its extension, or NULL. */
static const char *picture(const char *path)
{
	unsigned char b[24] = { 0 };
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	ssize_t n = fd >= 0 ? read(fd, b, sizeof b) : 0;
	if (fd >= 0) close(fd);
	if (n < (ssize_t)sizeof b) return NULL;
	if (b[0] == 0xFF && b[1] == 0xD8) return "jpg";
	if (memcmp(b, "\x89PNG", 4)) return NULL;
	const unsigned w = (unsigned)b[16] << 24 | b[17] << 16 | b[18] << 8 | b[19], h = (unsigned)b[20] << 24 | b[21] << 16 | b[22] << 8 | b[23];
	return w <= COVER_SIDE && h <= COVER_SIDE ? "png" : NULL;
}

/* The cover of the game file name in dir, unless it has one. No cover fails no game. */
static void cover(const struct game *m, const char *dir, const char *name)
{
	static const char *const exts[] = { "png", "jpg", "jpeg" };
	char box[1300], stem[256], p[1700], tmp[1500];
	snprintf(stem, sizeof stem, "%s", name);
	char *dot = strrchr(stem, '.');
	if (dot && dot != stem) *dot = 0;
	snprintf(box, sizeof box, "%s/boxart", dir);
	for (int i = 0; i < 3; i++) {
		snprintf(p, sizeof p, "%s/%s.%s", box, stem, exts[i]);
		if (access(p, F_OK) == 0) return;
	}
	for (int i = 0; i < 2; i++) {
		char clean[1300], url[1600];
		struct ss_http h;
		if (!m->cover[i][0] || strstr(m->cover[i], "://") || ready() != A_OK || ss_mkdirs(box)) continue;
		snprintf(url, sizeof url, "%s%s%s%s", g.base, strncmp(m->cover[i], "/assets/", 8) ? "/assets/romm/resources" : "",
		         m->cover[i][0] == '/' ? "" : "/", m->cover[i]);
		if (ss_url_clean(url, clean, sizeof clean)) continue;
		ss_tmp_name(box, tmp, sizeof tmp);
		const char *ext = NULL;
		if (!ss_http_get(&g.http, clean, tmp, 60, COVER_MAX, 0, &h) && classify(&h) == A_OK) ext = picture(tmp);
		if (ext) {
			snprintf(p, sizeof p, "%s/%s.%s", box, stem, ext);
			if (!ss_rename_synced(tmp, p)) return;
		}
		unlink(tmp);
	}
	rmdir(box); /* made for nothing */
}

/* A playlist for a game of several discs without one: its name into name. */
static void playlist(const struct game *m, const char *dir, char *name, size_t cap)
{
	const char *disc[32];
	int n = 0;
	name[0] = 0;
	for (int i = 0; i < m->n; i++) {
		if (rm_has_ext(m->f[i].name, (const char *const[]){ "m3u", NULL })) {
			snprintf(name, cap, "%s", m->f[i].name);
			return;
		}
	}
	/* .cue, .gdi and .ccd name the files beside them; with one of these, only it is a disc */
	for (int pass = 1; pass >= 0 && !n; pass--)
		for (int i = 0; i < m->n && n < 32; i++) {
			const int sheet = rm_has_ext(m->f[i].name, (const char *const[]){ "cue", "gdi", "ccd", NULL });
			if (rm_is_disc(m->f[i].name) && sheet == pass) disc[n++] = m->f[i].name;
		}
	if (n) snprintf(name, cap, "%s", disc[0]);
	if (n < 2) return;
	for (int i = 1; i < n; i++) /* Disc 1 first */
		for (int k = i; k > 0 && strcasecmp(disc[k - 1], disc[k]) > 0; k--) {
			const char *t = disc[k];
			disc[k] = disc[k - 1];
			disc[k - 1] = t;
		}
	char text[32 * 260], p[1700];
	size_t o = 0;
	for (int i = 0; i < n; i++) o += (size_t)snprintf(text + o, sizeof text - o, "%s\n", disc[i]);
	snprintf(name, cap, "%.*s.m3u", (int)(cap - 5), m->name);
	snprintf(p, sizeof p, "%s/%s", dir, name);
	ss_write_file(p, text, o);
}

static void show(const char *key, const char *title, long long size)
{
	pthread_mutex_lock(&g.m);
	snprintf(g.system, sizeof g.system, "%s", key);
	if (title) ss_line_text(title, strlen(title), g.name, sizeof g.name);
	g.size = size;
	g.had = 0;
	g.part[0] = 0;
	pthread_mutex_unlock(&g.m);
}

static int g_covers = 1;

static enum outcome get_game(const struct job *job)
{
	static struct game m;
	const struct pp_system *sys = system_of(job->system);
	char path[1100], tmp[1000], dir[800], to[1200], main_file[256];
	if (!sys) return J_FAILED;
	for (int tries = 0;;) {
		char *body;
		size_t len;
		struct ssj j;
		snprintf(path, sizeof path, "/api/roms/%s", job->file + 1);
		enum answer a = request(path, NULL, &body, &len);
		if (a == A_OK) {
			int bad = parse(&j, body, len) || read_game(&j, 0, sys, &m) || !m.playable;
			free(body);
			if (bad) return J_FAILED;
			answered();
			break;
		}
		if (a == A_NONE || a == A_BAD || (a == A_SERVER && ++tries >= TRIES)) return J_FAILED;
		if (a == A_LOGIN || a == A_DENIED || a == A_CERT || a == A_FULL) {
			set_fatal(a);
			return J_END;
		}
		if (!try_again(a)) return J_END;
	}
	show(sys->key, m.title, m.size);
	pp_roms_read(P.games, sys, &g_roms);
	system_dir(sys, dir, sizeof dir);
	snprintf(tmp, sizeof tmp, "%s/Roms/%s/%s", P.games, ROMS_TMP, job->file);
	if (ss_mkdirs(dir) || ss_mkdirs(tmp)) {
		set_fatal(A_FULL);
		return J_END;
	}
	snprintf(to, sizeof to, "%s/%s", dir, m.name);
	if (access(to, F_OK) == 0) { /* here meanwhile: never replaced */
		tree_remove(tmp, 0);
		return J_DONE;
	}
	for (int i = 0; i < m.n; i++) {
		char enc[800], out[1300];
		struct stat st;
		snprintf(out, sizeof out, "%s/%s", tmp, m.f[i].name);
		if (!card_has_room(tmp, m.f[i].size - (stat(out, &st) ? 0 : (long long)st.st_size))) {
			set_fatal(A_FULL);
			return J_END;
		}
		ss_urlenc(m.f[i].from, enc, sizeof enc);
		snprintf(path, sizeof path, "/api/roms/%lld/content/%s?file_ids=%lld", m.id, enc, m.f[i].id);
		enum outcome r = fetch(path, out, m.f[i].size);
		if (r == J_FAILED || r == J_CANCELLED) tree_remove(tmp, 0);
		if (r != J_DONE) return r;
		pthread_mutex_lock(&g.m);
		if (m.f[i].size > 0) g.had += m.f[i].size;
		g.part[0] = 0;
		pthread_mutex_unlock(&g.m);
	}
	if (m.many) {
		playlist(&m, tmp, main_file, sizeof main_file);
		for (int i = 0; i < m.n; i++) { /* on the card before the folder shows */
			char out[1300];
			snprintf(out, sizeof out, "%s/%s", tmp, m.f[i].name);
			int fd = open(out, O_RDONLY | O_CLOEXEC);
			if (fd < 0) continue;
			fsync(fd);
			close(fd);
		}
		if (rename(tmp, to)) return J_FAILED;
		int fd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
		if (fd >= 0) {
			fsync(fd);
			close(fd);
		}
		if (g_covers && main_file[0]) cover(&m, to, main_file);
	} else {
		char out[1300];
		snprintf(out, sizeof out, "%s/%s", tmp, m.name);
		if (ss_rename_synced(out, to)) return J_FAILED;
		tree_remove(tmp, 0);
		if (g_covers) cover(&m, dir, m.name);
	}
	changed(sys->key);
	return J_DONE;
}

static enum outcome get_bios(const struct job *job)
{
	char enc[800], path[1000], dir[700], tmp[800], to[1000], name[256], crc[9];
	if (rm_file_name(job->name, name, sizeof name) || !job->from[0]) return J_FAILED;
	show(job->system, name, job->size);
	bios_dir(job->system, dir, sizeof dir);
	if (ss_mkdirs(dir) || !card_has_room(dir, job->size)) {
		set_fatal(A_FULL);
		return J_END;
	}
	ss_tmp_name(dir, tmp, sizeof tmp);
	ss_urlenc(job->from, enc, sizeof enc);
	snprintf(path, sizeof path, "/api/firmware/%s/content/%s", job->file + 1, enc);
	enum outcome r = J_FAILED;
	for (int i = 0; i < 2; i++) {
		r = fetch(path, tmp, job->size);
		if (r != J_DONE || !job->crc[0] || (!file_crc(tmp, crc) && !strcasecmp(crc, job->crc))) break;
		rlog("bios crc differs");
		unlink(tmp);
		r = J_FAILED;
	}
	snprintf(to, sizeof to, "%s/%s", dir, name);
	if (r == J_DONE && ss_rename_synced(tmp, to)) r = J_FAILED;
	if (r != J_DONE) unlink(tmp);
	return r;
}

/* ---- commands ---- */

static void on_signal(int sig)
{
	if (sig == SIGUSR1) g_stop = 2;
	else if (!g_stop) g_stop = 1;
	ss_http_kill_all();
}

static void signals(void)
{
	sigset_t none;
	struct sigaction sa;
	sigemptyset(&none);
	sigprocmask(SIG_SETMASK, &none, NULL);
	signal(SIGCHLD, SIG_DFL);
	memset(&sa, 0, sizeof sa);
	sa.sa_handler = on_signal;
	sigemptyset(&sa.sa_mask);
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGUSR1, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);
}

static void low_priority(void)
{
	setpriority(PRIO_PROCESS, 0, 19);
#if defined(__linux__) && defined(SYS_ioprio_set)
	syscall(SYS_ioprio_set, 1 /* IOPRIO_WHO_PROCESS */, 0, 3 << 13 /* IOPRIO_CLASS_IDLE */);
#endif
}

static int cmd_start(void)
{
	char p[900], text[200], v[8];
	struct job job;
	pthread_t th;
	snprintf(p, sizeof p, "%s/lock", P.run);
	int lock = open(p, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
	for (int i = 0; lock >= 0 && flock(lock, LOCK_EX | LOCK_NB); i++) { /* the last run may still be ending */
		if (i == 50 || g_stop) return 2;
		nap(100);
	}
	setsid(); /* the menu holds and ends the run as a group */
	low_priority();
	snprintf(p, sizeof p, "%s/settings.txt", P.dir);
	if (ss_read_small(p, text, sizeof text) > 0 && ss_kv(text, "boxart", v, sizeof v)) g_covers = strcmp(v, "off") != 0;
	g.left = next_job(&job);
	g_state_run = 1;
	if (pthread_create(&th, NULL, state_main, NULL)) return 1;
	if (read_account()) set_fatal(A_LOGIN);
	rlog("start queued=%d", g.left);
	enum outcome r = J_DONE;
	while (!g_stop && !g.fatal[0]) {
		int n = next_job(&job);
		pthread_mutex_lock(&g.m);
		g.left = n;
		pthread_mutex_unlock(&g.m);
		if (!n) break;
		show(job.system, job.title, 0);
		snprintf(p, sizeof p, "%s/%s", P.queue, job.file);
		pthread_mutex_lock(&g.m);
		snprintf(g.job, sizeof g.job, "%.699s", p);
		g_cancel = 0;
		pthread_mutex_unlock(&g.m);
		r = job.file[0] == 'g' ? get_game(&job) : get_bios(&job);
		if (r == J_END) break;
		pthread_mutex_lock(&g.m);
		g.job[0] = 0;
		g.left = n - 1;
		if (r == J_DONE) g.done++;
		else if (r == J_FAILED) g.failed++;
		pthread_mutex_unlock(&g.m);
		unlink(p);
		rlog("%s %s", r == J_DONE ? "done" : r == J_CANCELLED ? "cancelled" : "failed", job.file);
	}
	if (g_stop == 2) {
		queue_drop();
		g.left = 0;
	}
	if (!next_job(&job)) { /* nothing left to go on with */
		snprintf(p, sizeof p, "%s/Roms/%s", P.games, ROMS_TMP);
		tree_remove(p, 0);
	}
	g_state_run = 0;
	pthread_join(th, NULL);
	const char *end = g_stop ? "stopped" : g.fatal[0] ? "failed" : "done";
	show("", "", 0);
	write_state(end);
	rlog("end state=%s done=%d failed=%d left=%d", end, g.done, g.failed, g.left);
	return strcmp(end, "failed") ? 0 : 1;
}

int main(int argc, char **argv)
{
	static char agent[80];
	paths();
	char logs[700];
	snprintf(logs, sizeof logs, "%s/PaperPlane/logs", P.games);
	ss_mkdirs(P.run);
	ss_mkdirs(P.queue);
	ss_mkdirs(logs);
	signals();
	snprintf(agent, sizeof agent, "PaperPlane/%s", PP_VERSION_TEXT);
	g.http.curl = P.curl;
	g.http.cacert = P.cacert;
	g.http.agent = agent;
	g.http.connect_s = 10;
	g.tok = malloc(sizeof *g.tok * TOKENS);
	if (!g.tok) return 1;
	int r = 64;
	if (argc >= 2 && !strcmp(argv[1], "signin")) r = cmd_signin();
	else if (argc >= 3 && !strcmp(argv[1], "list")) r = cmd_list(argc - 2, argv + 2);
	else if (argc >= 2 && !strcmp(argv[1], "start")) r = cmd_start();
	else fprintf(stderr, "usage: pp-romm signin | list systems | list games ID KEY | list bios | start\n");
	memset(g.auth, 0, sizeof g.auth);
	free(g.tok);
	return r;
}
