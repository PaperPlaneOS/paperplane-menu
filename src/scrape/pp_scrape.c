/* SPDX-License-Identifier: GPL-3.0-or-later */
/* pp-scrape: PaperPlane's ScreenScraper scraper, a helper the menu starts (Settings > Apps > Scraper).
 *
 *   pp-scrape --has-key        exit 0 when the build has a developer key, 3 when not (the menu then has no Scraper row)
 *   pp-scrape signin           the user name and password on standard input (two lines): checked with ssuserInfos and,
 *                              when right, saved in GAMES PaperPlane/accounts/screenscraper.txt; the result in the run
 *                              folder's signin file (result=, today=, max=) and as the exit status
 *   pp-scrape start --lang L   a run: the choices in PaperPlane/scraper/settings.txt, the systems' games queued in
 *                              PaperPlane/scraper/run/job.txt (kept when the same systems are asked again: Resume),
 *                              each result appended to run/journal.txt; the run's state in the run folder's state file
 *
 * Nothing runs at boot: the menu starts a run, and only from the Scraper screen. A run lives in its own session at the
 * lowest priority; the menu stops its process group (SIGSTOP) for each game and each sleep and continues it after
 * (SIGCONT). SIGTERM ends it keeping the job (Resume later), SIGUSR1 ends it and drops the job (Stop).
 *
 * Per game, in the queue's order: what is ticked and missing (or everything ticked, with Overwrite on); the lookup
 * (jeuInfos by CRC, name and size, an arcade set by its name; a zip's own identity next; then jeuRecherche with an
 * exact name match only); the pictures (box art, screenshot, label, at most 640 px, made by the server) and the clip
 * in the same pass, each written under a temporary name, synced and renamed; the texts merged into the system's
 * gamelist.xml (ss_gamelist.h).
 * Requests follow the account's limits (ss_sched.h). A lookup or a file that gets no answer although ScreenScraper can be
 * reached is given up after a second try: its game has failed and the run goes on. When ScreenScraper can't be reached or
 * refuses, the run tries again for GIVE_UP_MS and then stops with the reason, keeping the job; at the daily limit it stops
 * at once. No URL, game, user name or password is ever logged; the log has counts, codes and system names. */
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
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/syscall.h>
#endif

#include "listing.h"
#include "setnames.h"
#include "ss_game.h"
#include "folders.h"
#include "ss_gamelist.h"
#include "ppinfo.h"
#include "ss_http.h"
#include "ss_ident.h"
#include "ss_json.h"
#include "ss_key.h"
#include "ss_sched.h"
#include "ss_util.h"
#include "systems.h"
#include "version.h"

/* The clock is taken as unset before this (2026-12-01 00:00 UTC): certificates cannot be checked. */
#define CLOCK_FLOOR 1796083200
#define FREE_MIN (256ull << 20)       /* the card keeps at least this free */
#define VIDEO_MAX (64ll << 20)
#define IMAGE_MAX (16ll << 20)
#define JSON_MAX (12u << 20)
#define TOKENS 32768
#define WORKERS_MAX 4
#define FLUSH_GAMES 25
#define FLUSH_MS 60000
#define NOTFOUND_AGAIN_DAYS 30
#define LOG_MAX (256 * 1024)
#define FOLDERS_CACHED 8
#define SECOND_TRY_MS 5000  /* before a request's second try */
#define RETRY_MS 15000      /* between tries while ScreenScraper can't be reached or refuses */
#define GIVE_UP_MS 300000   /* this long without a good answer: the run stops */
#define LOST_MAX 5          /* so many given up in a row: the run stops; a game has four files at most */
#define TICK_MS 200

enum { EXIT_OK = 0, EXIT_FAILED = 1, EXIT_BUSY_RUN = 2, EXIT_NO_KEY = 3 };

/* ---- what is ticked ---- */

enum tick { T_BOX, T_SHOT, T_LABEL, T_VIDEO, T_RATING, T_SYNOPSIS, T_COUNT };
static const char *const g_tick_key[T_COUNT] = { "boxart", "screenshot", "label", "video", "rating", "synopsis" };
static const int g_tick_default[T_COUNT] = { 1, 0, 1, 0, 1, 1 };
/* The media kinds' folders beside the games, and the folders a game's media of that kind may already be in. */
static const char *const g_kind_dir[SK_MEDIA_COUNT] = { "boxart", "screenshots", "labels", "video" };

struct opts {
	int tick[T_COUNT];
	int overwrite;
	char region[8];
	char lang[8];
	char systems[400]; /* "all" or folders, comma-separated */
};

/* ---- paths ---- */

static struct {
	char games[512], run[512], scraper[600], jobdir[640], account[640], log[640], wifi_lease[600], net_clock[600];
	char curl[256], cacert[256], api[256], host[128], softname[64];
} P;

static const char *env_or(const char *name, const char *fallback)
{
	const char *v = getenv(name);
	return v && *v ? v : fallback;
}

/* listing.c and systems.c read their paths through this, as the menu's pp.h has it. */
const char *pp_env(const char *name, const char *fallback) { return env_or(name, fallback); }

#ifdef PP_SCRAPE_TEST
#define TEST_ENV(name, fallback) env_or(name, fallback)
#else
#define TEST_ENV(name, fallback) (fallback)
#endif

static void paths(void)
{
	snprintf(P.games, sizeof P.games, "%s", env_or("PAPERPLANE_GAMES", "/mnt/games"));
	snprintf(P.run, sizeof P.run, "%s", env_or("PP_SCRAPE_RUN", "/run/ppscrape"));
	snprintf(P.scraper, sizeof P.scraper, "%s/PaperPlane/scraper", P.games);
	snprintf(P.jobdir, sizeof P.jobdir, "%s/run", P.scraper);
	snprintf(P.account, sizeof P.account, "%s/PaperPlane/accounts/screenscraper.txt", P.games);
	snprintf(P.log, sizeof P.log, "%s/PaperPlane/logs/scraper.txt", P.games);
	snprintf(P.wifi_lease, sizeof P.wifi_lease, "%s/lease", env_or("PP_PPWIFI_RUN", "/run/ppwifi"));
	snprintf(P.net_clock, sizeof P.net_clock, "%s/clock", env_or("PP_PPNET_RUN", "/run/ppnet"));
	snprintf(P.curl, sizeof P.curl, "%s", TEST_ENV("PP_CURL", "/usr/bin/curl"));
	snprintf(P.cacert, sizeof P.cacert, "%s", TEST_ENV("PP_SS_CACERT", "/etc/ssl/certs/ca-certificates.crt"));
	snprintf(P.api, sizeof P.api, "%s", TEST_ENV("PP_SS_API", "https://api.screenscraper.fr/api2/"));
	snprintf(P.host, sizeof P.host, "%s", TEST_ENV("PP_SS_HOST", ""));
	/* softname: PaperPlane and the release's version, so that ScreenScraper can refuse one old version (426) */
	char rel[2048], ver[48] = "";
	if (ss_read_small(env_or("PP_PAPERPLANE_RELEASE", "/etc/paperplane-release"), rel, sizeof rel) > 0) {
		ss_kv(rel, "VERSION", ver, sizeof ver);
		if (ver[0] == '"') memmove(ver, ver + 1, strlen(ver));
		ver[strcspn(ver, "\"")] = 0;
	}
	if (!ver[0]) snprintf(ver, sizeof ver, "%s", PP_VERSION_TEXT);
	for (char *p = ver; *p; p++)
		if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '.' || *p == '-' || *p == '_'))
			*p = '_';
	snprintf(P.softname, sizeof P.softname, "PaperPlane-%s", ver);
}

static time_t wall_now(void)
{
#ifdef PP_SCRAPE_TEST
	const char *t = getenv("PP_SCRAPE_TEST_NOW");
	if (t && *t) return (time_t)atoll(t);
#endif
	return time(NULL);
}

/* A wait of base ms, shortened or drawn out by the tests (PP_SCRAPE_TEST_SCALE: divided by it). */
static uint64_t wait_ms(uint64_t base)
{
#ifdef PP_SCRAPE_TEST
	double s = atof(env_or("PP_SCRAPE_TEST_SCALE", "1"));
	if (s > 0) return (uint64_t)((double)base / s);
#endif
	return base;
}

static uint64_t give_up_ms(void)
{
#ifdef PP_SCRAPE_TEST
	const char *v = getenv("PP_SCRAPE_TEST_GIVE_UP_MS");
	if (v && *v) return strtoull(v, NULL, 10);
#endif
	return GIVE_UP_MS;
}

/* Test builds: PP_SCRAPE_TEST_DIE=step:n ends the process at once at the n-th time it passes step, as a power cut
 * would (tmp: a picture downloaded, not yet renamed; media: renamed, not yet journalled; journal: a result written;
 * gamelist: a gamelist written). */
static void test_die(const char *step)
{
#ifdef PP_SCRAPE_TEST
	static int count;
	const char *d = getenv("PP_SCRAPE_TEST_DIE");
	size_t k = strlen(step);
	if (d && !strncmp(d, step, k) && d[k] == ':' && ++count >= atoi(d + k + 1)) _exit(9);
#else
	(void)step;
#endif
}

/* ---- the log: PaperPlane/logs/scraper.txt (counts, codes, systems; never a name, URL or password) ---- */

static pthread_mutex_t g_log_m = PTHREAD_MUTEX_INITIALIZER;

static void slog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* The shared sources' (folders.c). */
void pp_log(const char *fmt, ...)
{
	char line[400];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(line, sizeof line, fmt, ap);
	va_end(ap);
	slog("%s", line);
}

static void slog(const char *fmt, ...)
{
	char line[512];
	time_t t = wall_now();
	struct tm tm;
	gmtime_r(&t, &tm);
	int n = (int)strftime(line, sizeof line, "%Y-%m-%d %H:%M:%S ", &tm);
	va_list ap;
	va_start(ap, fmt);
	n += vsnprintf(line + n, sizeof line - (size_t)n - 1, fmt, ap);
	va_end(ap);
	if (n > (int)sizeof line - 2) n = (int)sizeof line - 2;
	line[n++] = '\n';
	pthread_mutex_lock(&g_log_m);
	struct stat st;
	if (!stat(P.log, &st) && st.st_size > LOG_MAX) {
		char old[700];
		snprintf(old, sizeof old, "%s.1", P.log);
		rename(P.log, old);
	}
	int fd = open(P.log, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
	if (fd >= 0) {
		if (write(fd, line, (size_t)n) < 0) {}
		close(fd);
	}
	pthread_mutex_unlock(&g_log_m);
}

/* ---- the keys ---- */

/* The developer's ID and password, unscrambled from the build's ss_key.h (scripts/ss_key.py). 0, or -1 without. */
static int dev_key(char *id, size_t idcap, char *pw, size_t pwcap)
{
#if PP_SS_HAS_KEY
	if (sizeof ss_key_id >= idcap || sizeof ss_key_pw >= pwcap) return -1;
	for (size_t i = 0; i < sizeof ss_key_id; i++) id[i] = (char)(ss_key_id[i] ^ ss_key_pad[i % sizeof ss_key_pad]);
	id[sizeof ss_key_id] = 0;
	for (size_t i = 0; i < sizeof ss_key_pw; i++) pw[i] = (char)(ss_key_pw[i] ^ ss_key_pad[(i + 7) % sizeof ss_key_pad]);
	pw[sizeof ss_key_pw] = 0;
	return 0;
#else
	(void)id; (void)idcap; (void)pw; (void)pwcap;
	return -1;
#endif
}

struct account {
	char user[130], password[130];
};

static int read_account(struct account *a)
{
	char b[600];
	memset(a, 0, sizeof *a);
	if (ss_read_small(P.account, b, sizeof b) <= 0) return -1;
	ss_kv(b, "user", a->user, sizeof a->user);
	ss_kv(b, "password", a->password, sizeof a->password);
	memset(b, 0, sizeof b);
	return a->user[0] && a->password[0] ? 0 : -1;
}

/* The parameters every request carries: the developer's and the user's. */
static char g_common[1200];

static int make_common(const struct account *a)
{
	char id[128], pw[128], e1[400], e2[400], e3[200], e4[400], e5[400];
	if (dev_key(id, sizeof id, pw, sizeof pw)) return -1;
	ss_urlenc(id, e1, sizeof e1);
	ss_urlenc(pw, e2, sizeof e2);
	ss_urlenc(P.softname, e3, sizeof e3);
	ss_urlenc(a->user, e4, sizeof e4);
	ss_urlenc(a->password, e5, sizeof e5);
	snprintf(g_common, sizeof g_common, "devid=%s&devpassword=%s&softname=%s&output=json&ssid=%s&sspassword=%s", e1, e2, e3, e4, e5);
	memset(id, 0, sizeof id);
	memset(pw, 0, sizeof pw);
	memset(e2, 0, sizeof e2);
	memset(e5, 0, sizeof e5);
	return 0;
}

/* ---- the run's shared state ---- */

static volatile sig_atomic_t g_stop; /* 1: end keeping the job (SIGTERM); 2: end and drop it (SIGUSR1) */

struct qitem {
	uint16_t sys;
	uint32_t rel; /* offset in the pool: the path below Roms/<SYS> */
};

struct centry {
	char *rel;
	long long size, id; /* id 0: not found */
	long date;          /* YYYYMMDD */
};

struct sysdata {
	char folder[PP_FOLDER_NAME]; /* a system with several folders has one of these for each */
	const struct pp_system *ps;
	int sets; /* arcade sets (listing.h PP_EXT_SETS) */
	int remaining;
	int gl_state; /* 0 not read, 1 read, -1 refused */
	struct gamelist gl;
	int gl_pending;
	uint64_t gl_since;
	int cache_state;
	struct centry *cache;
	int ncache, capcache, cache_dirty;
	int touched;
};

struct folder_media {
	char dir[1024];
	char **stems[SK_MEDIA_COUNT];
	int n[SK_MEDIA_COUNT];
	uint64_t used;
};

static struct {
	pthread_mutex_t m;
	pthread_cond_t cv;
	struct opts o;
	/* the queue */
	struct qitem *q;
	int nq;
	char *pool;
	size_t npool, cappool;
	unsigned char *done;
	int next;
	struct sysdata sys[PP_FOLDERS_MAX];
	int nsys;
	/* the counts */
	int ndone, found, notfound, failed, skipped;
	int cur_sys;
	char cur_name[SS_NAME_MAX]; /* the game under way, a game of cur_sys: the last one started */
	int gen;
	/* refusals and waits */
	char fatal[16];  /* why the run stopped for good */
	char reason[16]; /* why it waits, while it does */
	uint64_t hold_until;
	char silent[16];     /* since the first failure without a good answer after it: the last one's reason */
	uint64_t silent_ms;  /* and for how long (silent_tick) */
	int files_open;      /* pictures and clips being fetched */
	int lookups_lost, files_lost; /* given up in a row, no other answered in between */
	struct ss_pace pace;
	struct ss_quota quota;
	struct ss_http_cfg http;
	int journal_fd;
	struct folder_media folders[FOLDERS_CACHED];
	uint64_t use_tick;
	int state_dirty;
} g = { .m = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER, .journal_fd = -1, .cur_sys = -1 };

static void on_signal(int sig)
{
	g_stop = sig == SIGUSR1 ? 2 : 1;
	ss_http_kill_all();
}

static int stopping(void) { return g_stop != 0; }
static int ended(void) { return g_stop || g.fatal[0]; }

/* Waits on g.cv for at most ms (the lock held). */
static void cv_wait(uint64_t ms)
{
	if (ms > 500) ms = 500; /* a stop is seen within half a second */
	struct timeval tv;
	gettimeofday(&tv, NULL);
	struct timespec ts;
	uint64_t ns = (uint64_t)tv.tv_usec * 1000u + ms * 1000000u;
	ts.tv_sec = tv.tv_sec + (time_t)(ns / 1000000000u);
	ts.tv_nsec = (long)(ns % 1000000000u);
	pthread_cond_timedwait(&g.cv, &g.m, &ts);
}

static void set_reason(const char *r)
{
	if (strcmp(g.reason, r)) {
		snprintf(g.reason, sizeof g.reason, "%s", r);
		g.state_dirty = 1;
	}
}

static void set_fatal(const char *r)
{
	if (!g.fatal[0]) {
		snprintf(g.fatal, sizeof g.fatal, "%s", r);
		slog("stop reason=%s", r);
	}
	g.state_dirty = 1;
	pthread_cond_broadcast(&g.cv);
}

/* Another failure (the lock held). */
static void failed_with(const char *why) { snprintf(g.silent, sizeof g.silent, "%s", why); }

/* Adds the time since *last to what the run has gone without a good answer, and stops it at GIVE_UP_MS. A picture or a
 * clip may rightly take longer than that, so time spent on one doesn't count; nor does the time the run was held
 * (SIGSTOP), which shows as one long step. */
static void silent_tick(uint64_t *last)
{
	const uint64_t now = ss_now_ms(), step = now - *last;
	*last = now;
	pthread_mutex_lock(&g.m);
	if (g.silent[0] && !g.files_open) g.silent_ms += step > 10 * TICK_MS ? TICK_MS : step;
	const int over = g.silent[0] && g.silent_ms >= give_up_ms();
	if (over) set_fatal(g.silent);
	pthread_mutex_unlock(&g.m);
	if (over) ss_http_kill_all();
}

static int net_ready(void)
{
	return access(P.wifi_lease, F_OK) == 0 && access(P.net_clock, F_OK) == 0;
}

struct worker {
	int id;
	uint64_t next_lookup;
	uint64_t hold_until; /* its own wait, for a request that gets no answer: the others go on */
	int outage;          /* ScreenScraper couldn't be reached or refused since its lookup or file was begun */
	char json[600];
	char *body;
	size_t blen;
	struct ssj j;
	struct ssj_tok *tok;
	struct ss_own own; /* the file looked up: which of a reply's ROMs and hacks are read */
};

/* Waits until a request may go: no refusal's wait, the network up, the clock set, the pace kept. 0, or -1 when the
 * run is ending. */
static int gate(struct worker *w, int lookup)
{
	pthread_mutex_lock(&g.m);
	for (;;) {
		if (ended()) {
			pthread_mutex_unlock(&g.m);
			return -1;
		}
		uint64_t now = ss_now_ms();
		uint64_t hold = g.hold_until > w->hold_until ? g.hold_until : w->hold_until;
		if (hold > now) {
			cv_wait(hold - now);
			continue;
		}
		if (!net_ready()) {
			w->outage = 1;
			failed_with(access(P.wifi_lease, F_OK) ? "noconn" : "clock");
			set_reason("wifi");
			cv_wait(1000);
			continue;
		}
		if (wall_now() < CLOCK_FLOOR) {
			w->outage = 1;
			failed_with("clock");
			set_reason("clock");
			cv_wait(RETRY_MS);
			continue;
		}
		uint64_t d = ss_pace_take(&g.pace, &w->next_lookup, lookup, now);
		if (d) {
			cv_wait(d);
			continue;
		}
		if (!strcmp(g.reason, "wifi") || !strcmp(g.reason, "clock")) set_reason("");
		pthread_mutex_unlock(&g.m);
		return 0;
	}
}

/* ---- replies ---- */

enum cls { C_OK, C_NOTFOUND, C_BAD, C_NET, C_CLOCK, C_BUSY, C_DOWN, C_SERVER, C_THREADS, C_DAILY, C_DEVKEY, C_LOGIN,
           C_UPDATE, C_TOOBIG, C_URL };

static int classify(const struct ss_http *h, const char *body, size_t n)
{
	if (h->curl_rc == 63) return C_TOOBIG;
	if (h->curl_rc == 1 || h->curl_rc == 3) return C_URL; /* curl never sends this address, or the one it redirects to */
	if (h->curl_rc != 0) {
		/* TLS failures with the clock before the floor: the certificate cannot be checked */
		int tls = h->curl_rc == 35 || h->curl_rc == 51 || h->curl_rc == 58 || h->curl_rc == 60 || h->curl_rc == 77 ||
		          h->curl_rc == 83 || h->curl_rc == 90 || h->curl_rc == 91;
		return tls && wall_now() < CLOCK_FLOOR ? C_CLOCK : C_NET;
	}
	int login = body && n && memmem(body, n, "Erreur de login", 15);
	int dev = login && memmem(body, n, "veloppeur", 9);
	switch (h->code) {
	case 200: return dev ? C_DEVKEY : login ? C_LOGIN : C_OK;
	case 404: return C_NOTFOUND;
	case 400: return C_BAD;
	case 401: return C_BUSY;
	case 403: return login && !dev ? C_LOGIN : C_DEVKEY;
	case 423: return C_DOWN;
	case 426: return C_UPDATE;
	case 429: return C_THREADS;
	case 430: case 431: return C_DAILY;
	default: return h->code >= 500 && h->code < 600 ? C_SERVER : h->code == 0 ? C_NET : C_BAD;
	}
}

/* ScreenScraper can't be reached or refuses: every worker waits and the request is made again, or the run stops. 1: try
 * again, 0: stopped. */
static int refused(struct worker *w, int c, const struct ss_http *h)
{
	const char *why = "noconn";
	uint64_t ms = RETRY_MS;
	int stop = 0;
	pthread_mutex_lock(&g.m);
	switch (c) {
	case C_CLOCK: why = "clock"; break;
	case C_BUSY: why = "busy"; break;
	case C_DOWN: case C_SERVER: why = "down"; break;
	case C_THREADS:
		why = "busy";
		if (h->retry_after > 0) ms = (uint64_t)h->retry_after * 1000u;
		stop = g.silent_ms + ms > give_up_ms();
		break;
	case C_DAILY: why = "daily"; stop = 1; break;
	case C_DEVKEY: why = "unavailable"; stop = 1; break;
	case C_LOGIN: why = "login"; stop = 1; break;
	case C_UPDATE: why = "update"; stop = 1; break;
	default: break;
	}
	if (stop) {
		set_fatal(why);
	} else {
		const uint64_t until = ss_now_ms() + wait_ms(ms);
		if (until > g.hold_until) g.hold_until = until;
		w->outage = 1;
		failed_with(why);
		if (c != C_THREADS) set_reason(c == C_NET && !net_ready() ? "wifi" : why);
		slog("wait code=%d curl=%d", h->code, h->curl_rc);
	}
	pthread_mutex_unlock(&g.m);
	return !stop;
}

/* lost: the count of requests of its kind given up, or NULL. */
static void accepted(int *lost)
{
	pthread_mutex_lock(&g.m);
	g.silent[0] = 0;
	g.silent_ms = 0;
	if (lost) *lost = 0;
	/* a reply to a request sent before a wait for all began does not end it */
	if (g.hold_until <= ss_now_ms()) set_reason("");
	pthread_mutex_unlock(&g.m);
}

static void quota_from(const struct ssj *j)
{
	struct ss_quota q = { 0 };
	ss_quota_read(j, &q);
	if (!q.known) return;
	pthread_mutex_lock(&g.m);
	g.quota = q;
	if (q.per_min > 0) g.pace.per_min = (int)q.per_min;
	g.http.speed_kb = q.speed_kb;
	g.state_dirty = 1;
	int over = (q.per_day > 0 && q.today >= q.per_day) || (q.ko_per_day > 0 && q.ko_today >= q.ko_per_day);
	if (over) set_fatal("daily");
	pthread_mutex_unlock(&g.m);
}

enum { A_OK, A_NOTFOUND, A_BAD, A_END };

static int api(struct worker *w, const char *endpoint, const char *params, int lookup);

/* A lookup or a file has ended in a network or server error (c) for the tries-th time: once more after a short wait,
 * then the account page is asked. When it answers at once the request is given up; when it had to be waited for, the
 * request has two more tries. 1: try again, 0: given up, -1: the run ends. */
static int unanswered(struct worker *w, int tries, int c, int *lost)
{
	const char *why = c == C_SERVER ? "down" : "noconn";
	pthread_mutex_lock(&g.m);
	failed_with(why);
	pthread_mutex_unlock(&g.m);
	if (tries == 1 || tries == 3) {
		w->hold_until = ss_now_ms() + wait_ms(SECOND_TRY_MS);
		return 1;
	}
	if (tries == 2) {
		if (api(w, "ssuserInfos.php", "", 0) == A_END) return -1;
		if (w->outage) return 1;
	}
	pthread_mutex_lock(&g.m);
	if (++*lost >= LOST_MAX) set_fatal(why);
	pthread_mutex_unlock(&g.m);
	return 0;
}

/* One API call (endpoint, its own parameters): retried through refusals and lost connections until the run
 * stops, a lookup as long as unanswered allows. A_OK with the reply parsed in w->j, A_NOTFOUND, A_BAD (this game's
 * request is wrong, or never answered), A_END (the run ends). */
static int api(struct worker *w, const char *endpoint, const char *params, int lookup)
{
	size_t cap = strlen(P.api) + strlen(endpoint) + strlen(g_common) + strlen(params) + 8;
	char *url = malloc(cap);
	if (!url) return A_BAD;
	snprintf(url, cap, "%s%s?%s&%s", P.api, endpoint, g_common, params);
	int result = A_END, tries = 0, *lost = lookup ? &g.lookups_lost : NULL;
	if (lookup) w->outage = 0;
	while (gate(w, lookup) == 0) {
		struct ss_http h;
		unlink(w->json);
		if (ss_http_get(&g.http, url, w->json, 60, JSON_MAX, 1, &h)) {
			if (ended()) break;
			h.curl_rc = 7;
		}
		free(w->body);
		w->body = ss_read_file(w->json, JSON_MAX, &w->blen);
		unlink(w->json);
		int c = classify(&h, w->body, w->body ? w->blen : 0);
		if (c == C_OK) {
			const struct ssj_pick pick = { SS_OWN_LISTS, ss_own_pick, &w->own };
			if (!w->body || ssj_parse_pick(&w->j, w->body, w->blen, w->tok, TOKENS, &pick)) {
				slog("reply code=200 json=bad");
				result = A_BAD;
				break;
			}
			accepted(lost);
			quota_from(&w->j);
			result = A_OK;
			break;
		}
		if (c == C_NOTFOUND || c == C_BAD || c == C_TOOBIG) {
			accepted(lost);
			result = c == C_NOTFOUND ? A_NOTFOUND : A_BAD;
			break;
		}
		const int again = c == C_URL ? 0
		                  : lookup && (c == C_NET || c == C_SERVER) ? unanswered(w, ++tries, c, lost)
		                  : refused(w, c, &h) ? 1 : -1;
		if (again > 0) continue;
		if (!again) {
			slog("request failed code=%d curl=%d", h.code, h.curl_rc);
			result = A_BAD;
		}
		break;
	}
	memset(url, 0, cap);
	free(url);
	return result;
}

/* ---- the files beside the games ---- */

static int stem_cmp(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static void lower(char *s)
{
	for (; *s; s++)
		if (*s >= 'A' && *s <= 'Z') *s = (char)(*s + 32);
}

/* The names (without extension, lower case) of a folder's files with one of exts. */
static void read_stems(const char *dir, const char *const *exts, char ***out, int *n)
{
	struct pp_listing l;
	if (pp_list_dir(dir, exts, &l, NULL, NULL)) return;
	for (size_t i = 0; i < l.count; i++) {
		if (l.items[i].is_dir) continue;
		char **ns = realloc(*out, sizeof **out * (size_t)(*n + 1));
		if (!ns) break;
		*out = ns;
		char *s = strndup(l.pool + l.items[i].off, l.items[i].stem);
		if (!s) break;
		lower(s);
		(*out)[(*n)++] = s;
	}
	pp_listing_free(&l);
}

/* The cached media of a game folder (the lock held), read once: what the menu's media index would find. */
static struct folder_media *folder(const char *dir)
{
	struct folder_media *f = NULL, *old = &g.folders[0];
	for (int i = 0; i < FOLDERS_CACHED; i++) {
		if (!strcmp(g.folders[i].dir, dir)) { f = &g.folders[i]; break; }
		if (g.folders[i].used < old->used) old = &g.folders[i];
	}
	if (!f) {
		f = old;
		for (int k = 0; k < SK_MEDIA_COUNT; k++) {
			for (int i = 0; i < f->n[k]; i++) free(f->stems[k][i]);
			free(f->stems[k]);
			f->stems[k] = NULL;
			f->n[k] = 0;
		}
		snprintf(f->dir, sizeof f->dir, "%s", dir);
		static const char *const pics[] = { "png", "jpg", "jpeg", NULL }, *const png[] = { "png", NULL }, *const mp4[] = { "mp4", NULL };
		static const char *const sub[SK_MEDIA_COUNT][2] = { { "boxart", ".media" }, { "screenshots", NULL }, { "labels", NULL },
		                                                    { "video", ".videos" } };
		for (int k = 0; k < SK_MEDIA_COUNT; k++) {
			for (int s = 0; s < 2 && sub[k][s]; s++) {
				char p[1200];
				snprintf(p, sizeof p, "%s/%s", dir, sub[k][s]);
				read_stems(p, k == SK_VIDEO ? mp4 : s == 1 ? png : pics, &f->stems[k], &f->n[k]);
			}
			if (f->n[k]) qsort(f->stems[k], (size_t)f->n[k], sizeof *f->stems[k], stem_cmp);
		}
	}
	f->used = ++g.use_tick;
	return f;
}

static int have_media(const char *dir, const char *stem, int kind)
{
	struct folder_media *f = folder(dir);
	char key[SS_NAME_MAX];
	snprintf(key, sizeof key, "%s", stem);
	lower(key);
	const char *k = key;
	return f->n[kind] && bsearch(&k, f->stems[kind], (size_t)f->n[kind], sizeof *f->stems[kind], stem_cmp) != NULL;
}

static void media_added(const char *dir, const char *stem, int kind)
{
	struct folder_media *f = folder(dir);
	if (have_media(dir, stem, kind)) return;
	char **ns = realloc(f->stems[kind], sizeof *ns * (size_t)(f->n[kind] + 1));
	if (!ns) return;
	f->stems[kind] = ns;
	char *s = strdup(stem);
	if (!s) return;
	lower(s);
	ns[f->n[kind]++] = s;
	qsort(ns, (size_t)f->n[kind], sizeof *ns, stem_cmp);
}

/* ---- per system: its gamelist.xml and its cache of lookups ---- */

static void sys_path(const struct sysdata *sd, const char *name, char *out, size_t cap)
{
	snprintf(out, cap, "%s/Roms/%s/%s", P.games, sd->folder, name);
}

static void gl_ready(struct sysdata *sd)
{
	if (sd->gl_state) return;
	char p[800];
	sys_path(sd, "gamelist.xml", p, sizeof p);
	sd->gl_state = gl_load(&sd->gl, p) ? -1 : 1;
	if (sd->gl_state < 0) slog("gamelist system=%s refused", sd->folder);
	sd->gl_since = ss_now_ms();
}

static void cache_path(const struct sysdata *sd, char *out, size_t cap)
{
	snprintf(out, cap, "%s/cache/%s.txt", P.scraper, pp_folder_id(sd->ps, sd->folder));
}

static struct centry *cache_find(struct sysdata *sd, const char *rel)
{
	for (int i = 0; i < sd->ncache; i++)
		if (!strcmp(sd->cache[i].rel, rel)) return &sd->cache[i];
	return NULL;
}

static void cache_set(struct sysdata *sd, const char *rel, long long size, long long id, long date)
{
	struct centry *e = cache_find(sd, rel);
	if (!e) {
		if (sd->ncache == sd->capcache) {
			int cap = sd->capcache ? sd->capcache * 2 : 256;
			struct centry *n = realloc(sd->cache, sizeof *n * (size_t)cap);
			if (!n) return;
			sd->cache = n;
			sd->capcache = cap;
		}
		e = &sd->cache[sd->ncache];
		e->rel = strdup(rel);
		if (!e->rel) return;
		sd->ncache++;
	}
	e->size = size;
	e->id = id;
	e->date = date;
	sd->cache_dirty = 1;
}

/* Lines "<id>\t<size>\t<YYYYMMDD>\t<path below Roms/<SYS>>", id 0 for not found; a later line for a path wins. */
static void cache_ready(struct sysdata *sd)
{
	if (sd->cache_state) return;
	sd->cache_state = 1;
	char p[800];
	cache_path(sd, p, sizeof p);
	size_t n;
	char *b = ss_read_file(p, 32u << 20, &n);
	if (!b) return;
	for (char *l = b; l && *l;) {
		char *e = strchr(l, '\n');
		if (e) *e = 0;
		long long id, size;
		long date;
		int off = 0;
		if (sscanf(l, "%lld\t%lld\t%ld\t%n", &id, &size, &date, &off) == 3 && off > 0 && l[off]) cache_set(sd, l + off, size, id, date);
		l = e ? e + 1 : NULL;
	}
	free(b);
	sd->cache_dirty = 0;
}

static void cache_save(struct sysdata *sd)
{
	if (!sd->cache_dirty) return;
	size_t cap = 64;
	for (int i = 0; i < sd->ncache; i++) cap += strlen(sd->cache[i].rel) + 64;
	char *b = malloc(cap), p[800];
	if (!b) return;
	size_t o = 0;
	for (int i = 0; i < sd->ncache; i++)
		o += (size_t)snprintf(b + o, cap - o, "%lld\t%lld\t%ld\t%s\n", sd->cache[i].id, sd->cache[i].size, sd->cache[i].date,
		                      sd->cache[i].rel);
	cache_path(sd, p, sizeof p);
	char dir[800];
	snprintf(dir, sizeof dir, "%s/cache", P.scraper);
	ss_mkdirs(dir);
	if (!ss_write_file(p, b, o)) sd->cache_dirty = 0;
	free(b);
}

/* A line of the journal, synced (the lock held). */
static void journal_line(const char *line)
{
	size_t n = strlen(line);
	if (g.journal_fd < 0) return;
	if (write(g.journal_fd, line, n) != (ssize_t)n) slog("journal write=failed");
	fsync(g.journal_fd);
}

/* The system's gamelist and cache on the card (the lock held). The journal then says so ("flush <SYS>"): a game found
 * after a system's last flush has its texts only in memory, and a resume does it again. */
static void sys_flush(struct sysdata *sd)
{
	if (sd->gl_state == 1 && sd->gl.changed) {
		char p[800];
		sys_path(sd, "gamelist.xml", p, sizeof p);
		if (gl_save(&sd->gl, p)) {
			slog("gamelist system=%s write=failed", sd->folder);
		} else {
			test_die("gamelist");
			snprintf(p, sizeof p, "flush %s\n", sd->folder);
			journal_line(p);
			/* The system's info index (ppinfo.h) from the same texts, so that the menu need not make it; the menu's
			 * lists are read again (changed=). */
			struct ppi_stamp st;
			sys_path(sd, "gamelist.xml", p, sizeof p);
			if (!ppi_stamp_of(p, &st)) {
				char buf[PP_FOLDER_NAME];
				ppi_path(P.games, pp_folder_index(sd->ps, sd->folder, buf, sizeof buf), p, sizeof p);
				if (ppi_write(&sd->gl, &st, p)) slog("info_index system=%s write=failed", sd->folder);
			}
			sd->touched = 1;
			g.gen++;
			g.state_dirty = 1;
		}
	}
	sd->gl_pending = 0;
	sd->gl_since = ss_now_ms();
	cache_save(sd);
}

static void sys_free(struct sysdata *sd)
{
	if (sd->gl_state == 1) gl_free(&sd->gl);
	sd->gl_state = 0;
	for (int i = 0; i < sd->ncache; i++) free(sd->cache[i].rel);
	free(sd->cache);
	sd->cache = NULL;
	sd->ncache = sd->capcache = 0;
	sd->cache_state = 0;
}

static long today_ymd(void)
{
	time_t t = wall_now();
	struct tm tm;
	gmtime_r(&t, &tm);
	return (long)(tm.tm_year + 1900) * 10000 + (tm.tm_mon + 1) * 100 + tm.tm_mday;
}

static long days_between(long a, long b)
{
	struct tm ta = { 0 }, tb = { 0 };
	ta.tm_year = (int)(a / 10000) - 1900; ta.tm_mon = (int)(a / 100 % 100) - 1; ta.tm_mday = (int)(a % 100);
	tb.tm_year = (int)(b / 10000) - 1900; tb.tm_mon = (int)(b / 100 % 100) - 1; tb.tm_mday = (int)(b % 100);
	return (long)((timegm(&tb) - timegm(&ta)) / 86400);
}

/* ---- the journal and the counts ---- */

static void record(int qi, char r)
{
	pthread_mutex_lock(&g.m);
	if (!g.done[qi]) {
		char line[32];
		snprintf(line, sizeof line, "%d %c\n", qi, r);
		journal_line(line);
		g.done[qi] = 1;
		g.ndone++;
		if (r == 'F') g.found++;
		else if (r == 'N') g.notfound++;
		else if (r == 'E') g.failed++;
		else g.skipped++;
		struct sysdata *sd = &g.sys[g.q[qi].sys];
		sd->gl_pending += r == 'F';
		if (--sd->remaining == 0) {
			sys_flush(sd);
			sys_free(sd);
		}
		g.state_dirty = 1;
	}
	pthread_mutex_unlock(&g.m);
	test_die("journal");
}

static void not_found_note(const struct sysdata *sd, const char *rel)
{
	char p[700], line[1200];
	snprintf(p, sizeof p, "%s/not-found.txt", P.scraper);
	int n = snprintf(line, sizeof line, "%s/%s\n", sd->folder, rel);
	int fd = open(p, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
	if (fd >= 0) {
		if (write(fd, line, (size_t)(n < (int)sizeof line ? n : (int)sizeof line - 1)) < 0) {}
		close(fd);
	}
}

/* ---- media ---- */

static int card_has_room(long long more)
{
	struct statvfs v;
	char roms[600];
	snprintf(roms, sizeof roms, "%s/Roms", P.games); /* a games card's own */
	if (statvfs(roms, &v)) return 1;
	unsigned long long free_b = (unsigned long long)v.f_bavail * v.f_frsize;
#ifdef PP_SCRAPE_TEST
	const char *f = getenv("PP_SCRAPE_TEST_FREE");
	if (f && *f) free_b = strtoull(f, NULL, 10);
#endif
	return free_b >= FREE_MIN + (unsigned long long)(more > 0 ? more : 0);
}

static const char *magic_ext(const char *path, int kind)
{
	unsigned char b[12] = { 0 };
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return NULL;
	ssize_t n = read(fd, b, sizeof b);
	close(fd);
	if (n < 12) return NULL;
	if (kind == SK_VIDEO) return !memcmp(b + 4, "ftyp", 4) ? "mp4" : NULL;
	if (b[0] == 0x89 && !memcmp(b + 1, "PNG", 3)) return "png";
	if (b[0] == 0xFF && b[1] == 0xD8) return "jpg";
	return NULL;
}

enum { M_OK, M_NONE, M_FAILED, M_END };

static void file_open(int n)
{
	pthread_mutex_lock(&g.m);
	g.files_open += n;
	pthread_mutex_unlock(&g.m);
}

/* One media file of a game into dir/<kind folder>/<stem>.<ext>; *ext_out the extension written. */
static int fetch(struct worker *w, struct sysdata *sd, const char *dir, const char *stem, int kind, const struct ss_media *m,
                 const char **ext_out)
{
	const char *more = kind == SK_BOX ? "&maxwidth=640&maxheight=640&outputformat=jpg"
	                   : kind == SK_LABEL ? "&maxwidth=640&maxheight=640&outputformat=png"
	                   : kind == SK_SHOT ? "&maxwidth=640&maxheight=640" : "";
	char url[sizeof m->url * 3 + 96];
	if (ss_url_clean(m->url, url, sizeof url - 96) || !ss_url_ok(url, P.host[0] ? P.host : NULL)) {
		slog("media system=%s kind=%s failed address=refused", sd->folder, g_kind_dir[kind]);
		return M_FAILED;
	}
	size_t len = strlen(url);
	snprintf(url + len, sizeof url - len, "%s%s", strchr(url, '?') ? "" : "?", more);
	if (kind == SK_VIDEO && m->size > VIDEO_MAX) return M_NONE;
	if (!card_has_room(kind == SK_VIDEO ? (m->size ? m->size : VIDEO_MAX) : IMAGE_MAX)) {
		pthread_mutex_lock(&g.m);
		set_fatal("full");
		pthread_mutex_unlock(&g.m);
		return M_END;
	}
	char sub[1200], tmp[1300];
	snprintf(sub, sizeof sub, "%s/%s", dir, g_kind_dir[kind]);
	if (ss_mkdirs(sub)) return M_FAILED;
	int result = M_END, tries = 0;
	w->outage = 0;
	while (gate(w, 0) == 0) {
		struct ss_http h;
		ss_tmp_name(sub, tmp, sizeof tmp);
		file_open(1);
		int r = ss_http_get(&g.http, url, tmp, kind == SK_VIDEO ? 1800 : 120, kind == SK_VIDEO ? VIDEO_MAX : IMAGE_MAX, 0, &h);
		file_open(-1);
		if (r && ended()) {
			unlink(tmp);
			break;
		}
		if (r) h.curl_rc = 7;
		char head[16] = "";
		if (h.curl_rc == 0 && h.code == 200 && h.bytes < 16) {
			ss_read_small(tmp, head, sizeof head);
		}
		int c = classify(&h, head, strlen(head));
		if (c == C_OK && (!strncmp(head, "NOMEDIA", 7) || !strncmp(head, "CRCOK", 5) || !strncmp(head, "MD5OK", 5))) {
			unlink(tmp);
			accepted(&g.files_lost);
			result = M_NONE;
			break;
		}
		if (c == C_OK) {
			accepted(&g.files_lost);
			const char *ext = magic_ext(tmp, kind);
			if (!ext) {
				unlink(tmp);
				slog("media kind=%s type=bad", g_kind_dir[kind]);
				result = M_FAILED;
				break;
			}
			test_die("tmp");
			char final[1300];
			snprintf(final, sizeof final, "%s/%s.%s", sub, stem, ext);
			if (ss_rename_synced(tmp, final)) {
				unlink(tmp);
				result = M_FAILED;
				break;
			}
			/* the same picture under another extension would be taken first (the media index's order) or left stale */
			static const char *const pics[] = { "png", "jpg", "jpeg" };
			for (int i = 0; kind != SK_VIDEO && i < 3; i++) {
				if (!strcmp(pics[i], ext)) continue;
				char other[1300];
				snprintf(other, sizeof other, "%s/%s.%s", sub, stem, pics[i]);
				unlink(other);
			}
			test_die("media");
			pthread_mutex_lock(&g.m);
			media_added(dir, stem, kind);
			sd->touched = 1;
			g.gen++;
			g.state_dirty = 1;
			pthread_mutex_unlock(&g.m);
			*ext_out = ext;
			result = M_OK;
			break;
		}
		unlink(tmp);
		if (c == C_NOTFOUND || c == C_BAD || c == C_TOOBIG) {
			accepted(&g.files_lost);
			result = c == C_NOTFOUND || c == C_TOOBIG ? M_NONE : M_FAILED;
			break;
		}
		const int again = c == C_URL ? 0
		                  : c == C_NET || c == C_SERVER ? unanswered(w, ++tries, c, &g.files_lost)
		                  : refused(w, c, &h) ? 1 : -1;
		if (again > 0) continue;
		if (!again) {
			slog("media system=%s kind=%s failed code=%d curl=%d", sd->folder, g_kind_dir[kind], h.code, h.curl_rc);
			result = M_FAILED;
		}
		break;
	}
	return result;
}

/* ---- a game ---- */

static int stop_read(void) { return stopping(); }

static int lookup(struct worker *w, int sysid, const struct ss_ident *id, int use_zip)
{
	char p[1200], name[SS_NAME_MAX * 3];
	ss_urlenc(use_zip ? id->zip_name : id->romnom, name, sizeof name);
	int n = snprintf(p, sizeof p, "systemeid=%d&romtype=rom&romnom=%s", sysid, name);
	if (!id->set) n += snprintf(p + n, sizeof p - (size_t)n, "&romtaille=%llu", (unsigned long long)(use_zip ? id->zip_size : id->size));
	if (use_zip ? id->has_zip_crc : id->has_crc)
		snprintf(p + n, sizeof p - (size_t)n, "&crc=%08X", (unsigned)(use_zip ? id->zip_crc : id->crc));
	return api(w, "jeuInfos.php", p, 1);
}

/* 'F' found, 'N' not found, 'E' failed, 'S' nothing to do, or 0 when the run ends first (not journalled). */
static char game(struct worker *w, int qi)
{
	pthread_mutex_lock(&g.m);
	const struct qitem *q = &g.q[qi];
	struct sysdata *sd = &g.sys[q->sys];
	if (!g.cur_name[0]) g.cur_sys = q->sys; /* then with the name, below: this game may have nothing missing */
	char rel[1024];
	snprintf(rel, sizeof rel, "%s", g.pool + q->rel);
	struct opts o = g.o;
	pthread_mutex_unlock(&g.m);

	char path[1600], dir[1600], name[SS_NAME_MAX], stem[SS_NAME_MAX];
	snprintf(path, sizeof path, "%s/Roms/%s/%s", P.games, sd->folder, rel);
	snprintf(dir, sizeof dir, "%s", path);
	*strrchr(dir, '/') = 0;
	const char *base = strrchr(rel, '/');
	const char *shown = base ? base + 1 : rel; /* the file's name, an arcade set's title */
	size_t nshown = pp_name_shown(shown);
	snprintf(name, sizeof name, "%s", base ? base + 1 : rel);
	snprintf(stem, sizeof stem, "%.*s", (int)pp_name_shown(name), name);
	/* the parent folder below the system's, for the gamelist's media paths */
	char sub[1024] = "";
	if (base) snprintf(sub, sizeof sub, "%.*s/", (int)(base - rel), rel);

	/* for the search and the region: an arcade set's name, or the file's */
	char title[SS_NAME_MAX];
	snprintf(title, sizeof title, "%s%s", sd->sets ? stem : name, sd->sets ? ".zip" : "");

	int need[T_COUNT] = { 0 }, any = 0;
	struct centry ce = { 0 };
	int have_ce = 0;
	pthread_mutex_lock(&g.m);
	for (int k = 0; k < SK_MEDIA_COUNT; k++) need[k] = o.tick[k] && (o.overwrite || !have_media(dir, stem, k));
	gl_ready(sd);
	int gi = sd->gl_state == 1 ? gl_find(&sd->gl, rel) : -1;
	if (sd->gl_state == 1) {
		need[T_RATING] = o.tick[T_RATING] && (o.overwrite || !gl_has(&sd->gl, gi, "rating"));
		need[T_SYNOPSIS] = o.tick[T_SYNOPSIS] && (o.overwrite || !gl_has(&sd->gl, gi, "desc"));
	}
	if (sd->sets && pp_set_names()) {
		size_t n;
		uint32_t place;
		const char *t = pp_set_name(stem, strlen(stem), &n, &place);
		if (t) {
			snprintf(title, sizeof title, "%.*s.zip", (int)n, t);
			shown = t;
			nshown = n;
		}
	}
	cache_ready(sd);
	const struct centry *cp = cache_find(sd, rel);
	if (cp) {
		ce = *cp;
		have_ce = 1;
	}
	pthread_mutex_unlock(&g.m);
	for (int t = 0; t < T_COUNT; t++) any |= need[t];
	if (!any) return 'S';

	int sysid = ss_system_id(sd->ps->key, name);
	if (!sysid) return 'S';
	pthread_mutex_lock(&g.m);
	g.cur_sys = q->sys;
	ss_line_text(shown, nshown, g.cur_name, sizeof g.cur_name);
	g.state_dirty = 1;
	pthread_mutex_unlock(&g.m);
	struct ss_ident id;
	if (sd->sets ? ss_ident_set(path, stem, &id) : ss_ident_file(path, name, &id, stop_read)) return stopping() ? 0 : 'E';
	const int also = sd->sets && sysid != SS_ID_ARCADE ? SS_ID_ARCADE : 0; /* Neo Geo's games may be listed there only */
	long today = today_ymd();
	if (!o.overwrite && have_ce && ce.id == 0 && ce.size == (long long)id.size && days_between(ce.date, today) < NOTFOUND_AGAIN_DAYS)
		return 'N';

	ss_own_set(&w->own, &id);
	int r = A_NOTFOUND, jeu = -1;
	if (have_ce && ce.id > 0 && ce.size == (long long)id.size) {
		char p[96];
		snprintf(p, sizeof p, "systemeid=%d&gameid=%lld", sysid, ce.id);
		r = api(w, "jeuInfos.php", p, 1);
	}
	if (r == A_NOTFOUND) r = lookup(w, sysid, &id, 0);
	if (r == A_NOTFOUND && also) r = lookup(w, also, &id, 0);
	if (r == A_NOTFOUND && id.zip) {
		if (ss_zip_self_crc(path, &id, stop_read) && stopping()) return 0;
		ss_own_set(&w->own, &id);
		r = lookup(w, sysid, &id, 1);
	}
	if (r == A_OK) jeu = ssj_path(&w->j, 0, "response", "jeu", NULL);
	if (r == A_NOTFOUND) {
		/* a search by the cleaned name, taken only on an exact match */
		char sname[SS_NAME_MAX], key[SS_NAME_MAX], enc[SS_NAME_MAX * 3], p[SS_NAME_MAX * 3 + 64];
		ss_search_name(title, sname, sizeof sname);
		ss_name_key(sname, key, sizeof key);
		if (strlen(key) >= 3) {
			ss_urlenc(sname, enc, sizeof enc);
			for (int in = sysid; in && r == A_NOTFOUND; in = in == sysid ? also : 0) {
				snprintf(p, sizeof p, "systemeid=%d&recherche=%s", in, enc);
				r = api(w, "jeuRecherche.php", p, 1);
				if (r == A_OK) {
					jeu = ss_search_pick(&w->j, key);
					if (jeu < 0) r = A_NOTFOUND;
				}
			}
		}
	}
	if (r == A_END) return 0;
	if (r == A_BAD) return 'E';
	const char *regions[SS_REGIONS_MAX];
	int nreg = ss_region_order(o.region, title, regions);
	static __thread struct ss_game gm;
	if (r == A_NOTFOUND || jeu < 0 || ss_game_read(&w->j, jeu, o.lang, regions, nreg, &gm)) {
		pthread_mutex_lock(&g.m);
		cache_set(sd, rel, (long long)id.size, 0, today);
		pthread_mutex_unlock(&g.m);
		not_found_note(sd, rel);
		return 'N';
	}

	if (sd->sets) ss_game_flyer(&w->j, jeu, regions, nreg, &gm);
	else ss_own_read(&w->j, jeu, &w->own, o.lang, &gm);

	/* the media, pictures first, then the clip */
	int failed = 0;
	char written[SK_MEDIA_COUNT][SS_NAME_MAX + 32];
	memset(written, 0, sizeof written);
	for (int k = 0; k < SK_MEDIA_COUNT; k++) {
		if (!need[k] || !gm.media[k].found) continue;
		const char *ext = NULL;
		int m = fetch(w, sd, dir, stem, k, &gm.media[k], &ext);
		if (m == M_END) return 0;
		if (m == M_FAILED) failed = 1;
		if (m == M_OK) snprintf(written[k], sizeof written[k], "./%s%s/%s.%s", sub, g_kind_dir[k], stem, ext);
	}

	/* the texts */
	struct gl_field f[12];
	int nf = 0;
	if (sd->sets) title[strlen(title) - (sizeof ".zip" - 1)] = 0;
	f[nf++] = (struct gl_field){ "name", sd->sets ? title : gm.name };
	if (need[T_SYNOPSIS]) f[nf++] = (struct gl_field){ "desc", gm.desc };
	if (need[T_RATING]) f[nf++] = (struct gl_field){ "rating", gm.rating };
	f[nf++] = (struct gl_field){ "releasedate", gm.date };
	f[nf++] = (struct gl_field){ "developer", gm.developer };
	f[nf++] = (struct gl_field){ "publisher", gm.publisher };
	f[nf++] = (struct gl_field){ "genre", gm.genre };
	f[nf++] = (struct gl_field){ "players", gm.players };
	f[nf++] = (struct gl_field){ "image", written[SK_SHOT] };
	f[nf++] = (struct gl_field){ "thumbnail", written[SK_BOX] };
	f[nf++] = (struct gl_field){ "video", written[SK_VIDEO] };
	char attrs[96];
	snprintf(attrs, sizeof attrs, "id=\"%lld\" source=\"ScreenScraper.fr\"", gm.id);
	pthread_mutex_lock(&g.m);
	if (sd->gl_state == 1) {
		/* the ticked texts replace (Overwrite) or fill in; the others only fill in */
		struct gl_field fill[12], repl[12];
		int nfill = 0, nrepl = 0;
		for (int i = 0; i < nf; i++) {
			int ticked = !strcmp(f[i].tag, "desc") || !strcmp(f[i].tag, "rating") || !strcmp(f[i].tag, "image") ||
			             !strcmp(f[i].tag, "thumbnail") || !strcmp(f[i].tag, "video") || !strcmp(f[i].tag, "name");
			if (ticked && o.overwrite) repl[nrepl++] = f[i];
			else fill[nfill++] = f[i];
		}
		if (gl_set(&sd->gl, rel, attrs, repl, nrepl, 1) || gl_set(&sd->gl, rel, attrs, fill, nfill, 0)) failed = 1;
	}
	cache_set(sd, rel, (long long)id.size, gm.id, today);
	pthread_mutex_unlock(&g.m);
	return failed ? 'E' : 'F';
}

static void *worker_main(void *arg)
{
	struct worker *w = arg;
	for (;;) {
		pthread_mutex_lock(&g.m);
		while (g.next < g.nq && g.done[g.next]) g.next++;
		int qi = g.next < g.nq && !ended() ? g.next++ : -1;
		pthread_mutex_unlock(&g.m);
		if (qi < 0) break;
		char r = game(w, qi);
		if (!r) break;
		record(qi, r);
	}
	return NULL;
}

/* ---- the settings and the job ---- */

static void read_opts(struct opts *o, const char *lang)
{
	char b[2048], v[400];
	memset(o, 0, sizeof *o);
	for (int t = 0; t < T_COUNT; t++) o->tick[t] = g_tick_default[t];
	snprintf(o->region, sizeof o->region, "auto");
	snprintf(o->systems, sizeof o->systems, "all");
	char p[700];
	snprintf(p, sizeof p, "%s/settings.txt", P.scraper);
	if (ss_read_small(p, b, sizeof b) > 0) {
		for (int t = 0; t < T_COUNT; t++)
			if (ss_kv(b, g_tick_key[t], v, sizeof v)) o->tick[t] = !strcmp(v, "on");
		if (ss_kv(b, "overwrite", v, sizeof v)) o->overwrite = !strcmp(v, "on");
		if (ss_kv(b, "region", v, sizeof v) && (!strcmp(v, "auto") || !strcmp(v, "us") || !strcmp(v, "eu") || !strcmp(v, "jp") ||
		                                        !strcmp(v, "wor")))
			snprintf(o->region, sizeof o->region, "%s", v);
		if (ss_kv(b, "systems", v, sizeof v) && v[0]) snprintf(o->systems, sizeof o->systems, "%s", v);
	}
	snprintf(o->lang, sizeof o->lang, "%s", !strcmp(lang, "es") || !strcmp(lang, "pt") || !strcmp(lang, "zh") ? lang : "en");
}

static int system_chosen(const struct opts *o, const char *folder)
{
	if (!strcmp(o->systems, "all")) return 1;
	size_t n = strlen(folder);
	for (const char *s = o->systems; *s;) {
		size_t k = strcspn(s, ",");
		if (k == n && !strncasecmp(s, folder, n)) return 1;
		s += k + (s[k] == ',');
	}
	return 0;
}

static int pool_add(const char *s)
{
	size_t k = strlen(s) + 1;
	if (g.npool + k > g.cappool) {
		size_t cap = g.cappool ? g.cappool * 2 : 65536;
		while (cap < g.npool + k) cap *= 2;
		char *n = realloc(g.pool, cap);
		if (!n) return -1;
		g.pool = n;
		g.cappool = cap;
	}
	memcpy(g.pool + g.npool, s, k);
	g.npool += k;
	return 0;
}

static int queue_add(int sys, const char *rel)
{
	static int capq;
	if (g.nq == capq) {
		int cap = capq ? capq * 2 : 1024;
		struct qitem *n = realloc(g.q, sizeof *n * (size_t)cap);
		if (!n) return -1;
		g.q = n;
		capq = cap;
	}
	uint32_t off = (uint32_t)g.npool;
	if (pool_add(rel)) return -1;
	g.q[g.nq].sys = (uint16_t)sys;
	g.q[g.nq].rel = off;
	g.nq++;
	return 0;
}

/* A system's games as its list shows them (listing.h's rules), folders below it too. */
static void queue_dir(int sys, const char *const *exts, const char *dir, const char *rel, int depth)
{
	struct pp_listing l;
	if (depth > 8 || pp_list_dir(dir, exts, &l, NULL, NULL)) return;
	for (size_t i = 0; i < l.count && !stopping(); i++) {
		const char *nm = l.pool + l.items[i].off;
		char r[1024], d[1600];
		if (l.items[i].first) continue; /* Splore: no game (listing.h PP_EXT_SPLORE) */
		snprintf(r, sizeof r, "%s%s%s", rel, rel[0] ? "/" : "", nm);
		if (l.items[i].is_dir) {
			snprintf(d, sizeof d, "%s/%s", dir, nm);
			queue_dir(sys, exts, d, r, depth + 1);
		} else {
			queue_add(sys, r);
		}
	}
	pp_listing_free(&l);
}

static void job_path(const char *name, char *out, size_t cap) { snprintf(out, cap, "%s/%s", P.jobdir, name); }

/* The temporary files a run cut off left (.pp-tmp-*): in a folder, and in its media folders and game folders below. */
static void sweep(const char *dir, int depth)
{
	DIR *d = opendir(dir);
	if (!d) return;
	struct dirent *e;
	while ((e = readdir(d)) != NULL) {
		char p[1600];
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
		snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
		if (!strncmp(e->d_name, ".pp-tmp-", 8)) {
			unlink(p);
			continue;
		}
		struct stat st;
		if (depth < 8 && e->d_name[0] != '.' && !lstat(p, &st) && S_ISDIR(st.st_mode)) sweep(p, depth + 1);
	}
	closedir(d);
}

/* A job's folder: one of ours may have been renamed since. */
static int folder_named(const char *name)
{
	for (int s = 0; s < g.nsys; s++)
		if (!strcmp(g.sys[s].folder, name)) return s;
	for (int s = 0; s < g.nsys; s++)
		if (pp_folder_ours(g.sys[s].ps, name, strlen(name)) && pp_folder_ours(g.sys[s].ps, g.sys[s].folder, strlen(g.sys[s].folder)))
			return s;
	return -1;
}

/* The job of the same systems left from before (Resume): its queue, and the games its journal has. 1 when taken. */
static int job_resume(void)
{
	char p[700];
	job_path("job.txt", p, sizeof p);
	size_t n;
	char *b = ss_read_file(p, 64u << 20, &n);
	if (!b) return 0;
	char v[400];
	int ok = !strncmp(b, "pp-scrape-job 1\n", 16) && ss_kv(b, "systems", v, sizeof v) && !strcmp(v, g.o.systems);
	if (ok) {
		for (char *l = b; l && *l;) {
			char *e = strchr(l, '\n');
			if (e) *e = 0;
			if (l[0] == 'G' && l[1] == '\t') {
				char *t = strchr(l + 2, '\t');
				if (t) {
					*t = 0;
					const int s = folder_named(l + 2);
					if (s >= 0) queue_add(s, t + 1);
				}
			}
			l = e ? e + 1 : NULL;
		}
	}
	free(b);
	if (!ok) return 0;
	g.done = calloc((size_t)g.nq + 1, 1);
	if (!g.done) return 0;
	job_path("journal.txt", p, sizeof p);
	char *j = ss_read_file(p, 64u << 20, &n);
	if (j) {
		/* Each game's result, and the line of its system's last gamelist flush: a game found after it is done again
		 * (its texts were never written). A line cut off by a power cut has no newline: left out. */
		char *res = calloc((size_t)g.nq + 1, 1);
		int *at = calloc((size_t)g.nq + 1, sizeof *at), flushed[PP_FOLDERS_MAX] = { 0 }, line = 0;
		for (char *l = j; res && at && l && *l;) {
			char *e = strchr(l, '\n');
			if (!e) break;
			*e = 0;
			line++;
			int qi;
			char r;
			if (!strncmp(l, "flush ", 6)) {
				const int s = folder_named(l + 6);
				if (s >= 0) flushed[s] = line;
			} else if (sscanf(l, "%d %c", &qi, &r) == 2 && qi >= 0 && qi < g.nq && !res[qi]) {
				res[qi] = r;
				at[qi] = line;
			}
			l = e + 1;
		}
		for (int qi = 0; res && at && qi < g.nq; qi++) {
			char r = res[qi];
			if (!r || (r == 'F' && at[qi] > flushed[g.q[qi].sys])) continue;
			g.done[qi] = 1;
			g.ndone++;
			if (r == 'F') g.found++;
			else if (r == 'N') g.notfound++;
			else if (r == 'E') g.failed++;
			else g.skipped++;
		}
		free(res);
		free(at);
		free(j);
	}
	return 1;
}

static int job_new(void)
{
	for (int s = 0; s < g.nsys; s++) {
		char d[700];
		snprintf(d, sizeof d, "%s/Roms/%s", P.games, g.sys[s].folder);
		queue_dir(s, g.sys[s].ps->exts, d, "", 0);
	}
	if (stopping()) return -1;
	g.done = calloc((size_t)g.nq + 1, 1);
	if (!g.done) return -1;
	size_t cap = g.npool + (size_t)g.nq * (PP_FOLDER_NAME + 8) + 1024;
	char *b = malloc(cap);
	if (!b) return -1;
	size_t o = (size_t)snprintf(b, cap, "pp-scrape-job 1\nsystems=%s\ncount=%d\n", g.o.systems, g.nq);
	for (int i = 0; i < g.nq; i++)
		o += (size_t)snprintf(b + o, cap - o, "G\t%s\t%s\n", g.sys[g.q[i].sys].folder, g.pool + g.q[i].rel);
	char p[700], nf[700];
	ss_mkdirs(P.jobdir);
	job_path("journal.txt", p, sizeof p);
	unlink(p);
	snprintf(nf, sizeof nf, "%s/not-found.txt", P.scraper);
	unlink(nf);
	job_path("job.txt", p, sizeof p);
	int r = ss_write_file(p, b, o);
	free(b);
	return r;
}

static void job_drop(void)
{
	char p[700];
	job_path("journal.txt", p, sizeof p);
	unlink(p);
	job_path("job.txt", p, sizeof p);
	unlink(p);
}

/* ---- the state file the menu reads (the run folder, tmpfs) ---- */

static void write_state(const char *state)
{
	char b[1024], changed[200] = "";
	pthread_mutex_lock(&g.m);
	for (int s = 0; s < g.nsys; s++) {
		if (!g.sys[s].touched || (s && g.sys[s - 1].touched && g.sys[s - 1].ps == g.sys[s].ps)) continue;
		size_t n = strlen(changed);
		snprintf(changed + n, sizeof changed - n, "%s%s", n ? "," : "", g.sys[s].ps->key);
	}
	const char *reason = g.fatal[0] ? g.fatal : g.reason;
	const char *name = state || g.fatal[0] ? "" : g.cur_name;
	if (!state) state = g.fatal[0] ? "failed" : reason[0] ? "waiting" : "running";
	int n = snprintf(b, sizeof b,
	                 "pid=%ld\nstate=%s\nreason=%s\nsystem=%s\nname=%s\ndone=%d\ntotal=%d\nfound=%d\nnotfound=%d\nfailed=%d\n"
	                 "skipped=%d\ntoday=%lld\nmax=%lld\ngen=%d\nchanged=%s\n",
	                 (long)getpid(), state, reason, g.cur_sys >= 0 ? g.sys[g.cur_sys].ps->key : "", name, g.ndone, g.nq,
	                 g.found, g.notfound, g.failed, g.skipped, g.quota.today, g.quota.per_day, g.gen, changed);
	g.state_dirty = 0;
	pthread_mutex_unlock(&g.m);
	char p[700], tmp[720];
	snprintf(p, sizeof p, "%s/state", P.run);
	snprintf(tmp, sizeof tmp, "%s/.state.tmp", P.run);
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0) return;
	int ok = write(fd, b, (size_t)n) == n;
	close(fd);
	if (ok) rename(tmp, p);
	else unlink(tmp);
}

static volatile int g_state_run;

/* From the job's start to its end: writes the state file while it changes, and stops a run without answers. */
static void *state_main(void *arg)
{
	(void)arg;
	uint64_t last = ss_now_ms();
	while (g_state_run) {
		silent_tick(&last);
		pthread_mutex_lock(&g.m);
		int dirty = g.state_dirty;
		pthread_mutex_unlock(&g.m);
		if (dirty) write_state(NULL);
		struct timespec ts = { 0, TICK_MS * 1000000L };
		nanosleep(&ts, NULL);
	}
	return NULL;
}

/* ---- commands ---- */

static void low_priority(void)
{
	setpriority(PRIO_PROCESS, 0, 19);
#if defined(__linux__) && defined(SYS_ioprio_set)
	syscall(SYS_ioprio_set, 1 /* IOPRIO_WHO_PROCESS */, 0, 3 << 13 /* IOPRIO_CLASS_IDLE */);
#endif
}

static void signals(void)
{
	/* as a parent's settings may have left them (the menu's): curl's exit is waited for, and no signal is blocked */
	sigset_t none;
	sigemptyset(&none);
	sigprocmask(SIG_SETMASK, &none, NULL);
	signal(SIGCHLD, SIG_DFL);
	struct sigaction sa;
	memset(&sa, 0, sizeof sa);
	sa.sa_handler = on_signal;
	sigemptyset(&sa.sa_mask);
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGUSR1, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);
}

static void http_setup(void)
{
	static char agent[80];
	snprintf(agent, sizeof agent, "%s", P.softname);
	g.http.curl = P.curl;
	g.http.cacert = P.cacert;
	g.http.agent = agent;
	g.pace.lookup_gap_ms = SS_LOOKUP_GAP_MS;
#ifdef PP_SCRAPE_TEST
	const char *pace = getenv("PP_SCRAPE_TEST_PACE_MS");
	if (pace && *pace) g.pace.lookup_gap_ms = atoi(pace);
#endif
}

static void write_signin(const char *result)
{
	char b[200], p[700];
	int n = snprintf(b, sizeof b, "result=%s\ntoday=%lld\nmax=%lld\n", result, g.quota.today, g.quota.per_day);
	snprintf(p, sizeof p, "%s/signin", P.run);
	int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd >= 0) {
		if (write(fd, b, (size_t)n) != n) {}
		close(fd);
	}
}

/* The exit status of signin for each result (the menu reads the file; the status is for the tests and the log). */
static int cmd_signin(void)
{
	struct account a;
	memset(&a, 0, sizeof a);
	char in[300];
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
		snprintf(a.user, sizeof a.user, "%s", in);
		snprintf(a.password, sizeof a.password, "%.*s", (int)strcspn(nl + 1, "\r\n"), nl + 1);
	}
	memset(in, 0, sizeof in);
	const char *result;
	if (!a.user[0] || !a.password[0]) result = "wrong";
	else if (make_common(&a)) result = "nokey";
	else if (!net_ready()) result = "noconn";
	else if (wall_now() < CLOCK_FLOOR) result = "clock";
	else {
		struct worker w;
		memset(&w, 0, sizeof w);
		snprintf(w.json, sizeof w.json, "%s/signin.json", P.run);
		w.tok = malloc(sizeof *w.tok * TOKENS);
		size_t cap = strlen(P.api) + strlen(g_common) + 32;
		char *url = malloc(cap);
		struct ss_http h;
		result = "noconn";
		if (url && w.tok) {
			snprintf(url, cap, "%sssuserInfos.php?%s", P.api, g_common);
			int r = ss_http_get(&g.http, url, w.json, 30, JSON_MAX, 1, &h);
			memset(url, 0, cap);
			w.body = r ? NULL : ss_read_file(w.json, JSON_MAX, &w.blen);
			unlink(w.json);
			int c = r ? C_NET : classify(&h, w.body, w.body ? w.blen : 0);
			if (c == C_OK && (!w.body || ssj_parse(&w.j, w.body, w.blen, w.tok, TOKENS))) c = C_BAD;
			if (c == C_OK) {
				ss_quota_read(&w.j, &g.quota);
				if (!g.quota.known || !g.quota.user[0]) c = C_LOGIN;
			}
			switch (c) {
			case C_OK: result = "ok"; break;
			case C_DAILY: result = "daily"; break;
			case C_LOGIN: case C_BAD: case C_NOTFOUND: result = "wrong"; break;
			case C_CLOCK: result = "clock"; break;
			case C_BUSY: case C_THREADS: result = "busy"; break;
			case C_DOWN: case C_SERVER: result = "down"; break;
			case C_DEVKEY: result = "unavailable"; break;
			case C_UPDATE: result = "update"; break;
			default: result = "noconn"; break;
			}
			slog("signin result=%s code=%d curl=%d", result, h.code, h.curl_rc);
		}
		free(url);
		free(w.body);
		free(w.tok);
	}
	if (!strcmp(result, "ok") || !strcmp(result, "daily")) {
		char b[400], dir[700];
		int n = snprintf(b, sizeof b, "user=%s\npassword=%s\n", a.user, a.password);
		snprintf(dir, sizeof dir, "%s/PaperPlane/accounts", P.games);
		if (ss_mkdirs(dir) || ss_write_file(P.account, b, (size_t)n)) result = "failed";
		memset(b, 0, sizeof b);
	}
	memset(&a, 0, sizeof a);
	memset(g_common, 0, sizeof g_common);
	write_signin(result);
	return !strcmp(result, "ok") || !strcmp(result, "daily") ? EXIT_OK : EXIT_FAILED;
}

static int cmd_start(const char *lang)
{
	char p[700];
	snprintf(p, sizeof p, "%s/lock", P.run);
	int lock = open(p, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
	if (lock < 0 || flock(lock, LOCK_EX | LOCK_NB)) return EXIT_BUSY_RUN;
	setsid(); /* a session and process group of its own: the menu holds and ends the run as a group */
	low_priority();
	g.journal_fd = -1;
	read_opts(&g.o, lang);
	write_state("preparing");
	struct account a;
	if (!PP_SS_HAS_KEY) {
		set_fatal("nokey");
		write_state("failed");
		return EXIT_NO_KEY;
	}
	if (read_account(&a) || make_common(&a)) {
		memset(&a, 0, sizeof a);
		set_fatal("noaccount");
		write_state("failed");
		return EXIT_FAILED;
	}
	memset(&a, 0, sizeof a);
	static struct pp_roms roms;
	static char path[PP_SOURCES_MAX][PP_FOLDER_PATH];
	pp_roms_read(P.games, NULL, &roms);
	for (int i = 0; i < pp_system_count; i++) {
		const struct pp_system *ps = &pp_systems[i];
		if (!ss_system_id(ps->key, "") || !system_chosen(&g.o, ps->key)) continue;
		const int n = pp_roms_paths(&roms, P.games, ps, path, PP_SOURCES_MAX);
		for (int k = 0; k < n && g.nsys < PP_FOLDERS_MAX; k++) {
			g.sys[g.nsys].ps = ps;
			g.sys[g.nsys].sets = pp_exts_sets(ps->exts);
			snprintf(g.sys[g.nsys++].folder, sizeof g.sys[0].folder, "%s", strrchr(path[k], '/') + 1);
		}
	}
	int resumed = job_resume();
	if (resumed) {
		for (int s = 0; s < g.nsys; s++) {
			char d[700];
			snprintf(d, sizeof d, "%s/Roms/%s", P.games, g.sys[s].folder);
			sweep(d, 0);
		}
		char d[700];
		snprintf(d, sizeof d, "%s/cache", P.scraper);
		sweep(d, 0);
	}
	if (!resumed && job_new()) {
		write_state(stopping() ? "stopped" : "failed");
		return EXIT_FAILED;
	}
	for (int i = 0; i < g.nq; i++)
		if (!g.done[i]) g.sys[g.q[i].sys].remaining++;
	job_path("journal.txt", p, sizeof p);
	g.journal_fd = open(p, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
	slog("start resumed=%d games=%d done=%d lang=%s region=%s overwrite=%d", resumed, g.nq, g.ndone, g.o.lang, g.o.region,
	     g.o.overwrite);

	/* the account's limits first (and that it still signs in) */
	struct worker ws[WORKERS_MAX];
	memset(ws, 0, sizeof ws);
	for (int i = 0; i < WORKERS_MAX; i++) {
		ws[i].id = i;
		snprintf(ws[i].json, sizeof ws[i].json, "%s/w%d.json", P.run, i);
		ws[i].tok = malloc(sizeof *ws[i].tok * TOKENS);
		if (!ws[i].tok) return EXIT_FAILED;
	}
	int nw = 1;
	pthread_t state_th;
	g_state_run = 1;
	g.state_dirty = 1;
	if (pthread_create(&state_th, NULL, state_main, NULL)) {
		write_state("failed");
		return EXIT_FAILED;
	}
	if (g.ndone < g.nq) {
		int r = api(&ws[0], "ssuserInfos.php", "", 0);
		if (r == A_OK) {
			ss_quota_read(&ws[0].j, &g.quota);
			if (!g.quota.user[0]) {
				pthread_mutex_lock(&g.m);
				set_fatal("login");
				pthread_mutex_unlock(&g.m);
			}
			nw = g.quota.threads > 1 ? (int)g.quota.threads : 1;
			if (nw > WORKERS_MAX) nw = WORKERS_MAX;
		} else if (r == A_BAD || r == A_NOTFOUND) {
			pthread_mutex_lock(&g.m);
			set_fatal("login");
			pthread_mutex_unlock(&g.m);
		}
	}
	pthread_t th[WORKERS_MAX];
	int started = 0;
	if (!ended())
		for (int i = 0; i < nw; i++)
			if (!pthread_create(&th[i], NULL, worker_main, &ws[i])) started++;
	slog("workers=%d", started);
	/* the gamelists every FLUSH_GAMES games or FLUSH_MS */
	for (;;) {
		pthread_mutex_lock(&g.m);
		int working = 0;
		for (int i = 0; i < g.nq && !working; i++) working = !g.done[i];
		working = working && !ended() && started;
		uint64_t now = ss_now_ms();
		for (int s = 0; s < g.nsys; s++) {
			struct sysdata *sd = &g.sys[s];
			if (sd->gl_state == 1 && (sd->gl_pending >= FLUSH_GAMES || (sd->gl.changed && now - sd->gl_since >= FLUSH_MS))) sys_flush(sd);
		}
		if (!working) {
			pthread_mutex_unlock(&g.m);
			break;
		}
		pthread_mutex_unlock(&g.m);
		struct timespec ts = { 0, 200 * 1000000L };
		nanosleep(&ts, NULL);
	}
	ss_http_kill_all(); /* a stop: the requests under way end now */
	pthread_cond_broadcast(&g.cv);
	for (int i = 0; i < started; i++) pthread_join(th[i], NULL);
	pthread_mutex_lock(&g.m);
	for (int s = 0; s < g.nsys; s++) {
		sys_flush(&g.sys[s]);
		sys_free(&g.sys[s]);
	}
	pthread_mutex_unlock(&g.m);
	if (g.journal_fd >= 0) close(g.journal_fd);
	g.journal_fd = -1;
	g_state_run = 0;
	pthread_join(state_th, NULL);
	const char *end;
	if (g_stop == 2) {
		job_drop();
		end = "stopped";
	} else if (g_stop) {
		end = "stopped";
	} else if (g.fatal[0]) {
		end = "failed";
	} else {
		job_drop();
		end = "done";
	}
	slog("end state=%s done=%d found=%d notfound=%d failed=%d skipped=%d", end, g.ndone, g.found, g.notfound, g.failed, g.skipped);
	write_state(end);
	for (int i = 0; i < WORKERS_MAX; i++) {
		free(ws[i].tok);
		free(ws[i].body);
	}
	memset(g_common, 0, sizeof g_common);
	return !strcmp(end, "failed") ? EXIT_FAILED : EXIT_OK;
}

int main(int argc, char **argv)
{
	if (argc >= 2 && !strcmp(argv[1], "--has-key")) return PP_SS_HAS_KEY ? EXIT_OK : EXIT_NO_KEY;
	paths();
	ss_mkdirs(P.run);
	char logs[700];
	snprintf(logs, sizeof logs, "%s/PaperPlane/logs", P.games);
	ss_mkdirs(P.scraper);
	ss_mkdirs(logs);
	signals();
	http_setup();
	if (argc >= 2 && !strcmp(argv[1], "signin")) return cmd_signin();
	if (argc >= 2 && !strcmp(argv[1], "start")) {
		const char *lang = argc >= 4 && !strcmp(argv[2], "--lang") ? argv[3] : "en";
		return cmd_start(lang);
	}
	fprintf(stderr, "usage: pp-scrape --has-key | signin | start [--lang en|es|pt|zh]\n");
	return 64;
}
