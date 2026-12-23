/* SPDX-License-Identifier: GPL-3.0-or-later */
/* pp-raproxy: RetroAchievements for the menu (src/features/cheevos.h) and its games, offline ones too.
 *
 * The PaperPlane port, in C, of RAOfflineProxy (https://github.com/misantronic/RAOfflineProxy, GPL-3.0), from its Linux
 * version at d37fb03b30e7711f636d6a06a994423884ab8430 (3.3.0-alpha1): what it answers a game with, what it keeps, how it
 * signs and sends the unlocks earned offline. Left out: its own menus, the ROM scan, the updater, the usage reports and
 * SQLite. Different here, on purpose: one curl fetches a set's badges over one connection; an unlock the server could
 * not take (5xx, 429, a reply that is not JSON) is queued rather than left to the emulator; "User already has" counts
 * as sent; no token is kept with the queue.
 *
 *   pp-raproxy login                     the user name and password on standard input (two lines): the run folder's
 *                                        login file (result=), and on success the account's file
 *   pp-raproxy serve offline|pass FD     answers the emulator on the listening socket FD (the menu's, 127.0.0.1) until
 *                                        SIGTERM. offline: as RAOfflineProxy. pass: every request goes on as it came and
 *                                        every reply comes back as it is (standalone PPSSPP, which has no HTTPS)
 *   pp-raproxy flush                     sends the account's waiting unlocks: 0 none left, 1 some left, 2 the login is
 *                                        refused
 *
 * The password is never written, logged or put in a command line. HTTPS is the image's curl (src/scrape/ss_http.h). */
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
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <time.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif

#include "rap_store.h"
#include "rap_text.h"
#include "ss_http.h"
#include "ss_util.h"
#include "version.h"

/* 2026-12-01: an earlier clock was never set (TLS would fail, an unlock's time would be wrong). */
#define CLOCK_FLOOR 1796083200
#define API_PATH "/dorequest.php"
#define REPLY_MAX (8ll << 20)
#define HEAD_MAX 16384
#define BODY_MAX (1 << 20)
#define CLIENTS_MAX 16
#define GAP_MS 300            /* between two requests to the server */
#define OFFLINE_MS 30000      /* a server not reached is left alone this long */
#define PAUSE_MS 600000       /* after 429 Too Many Requests */
#define REFUSALS_MAX 5        /* an unlock the server refuses this often is set aside */
#define IMAGES_MAX 1024
#define IMAGES_BATCH 64
#define IMAGE_WAIT_MS 20000
#define LOG_MAX (128 * 1024)

enum { FLUSH_CLEAR = 0, FLUSH_LEFT = 1, FLUSH_AUTH = 2 };

static struct {
	char games[512], run[512], account[640], log[640], lease[600];
	char curl[256], cacert[256], api[256], media[256];
	char base[64];  /* this server's own address, for the pictures */
	char agent[128]; /* the proxy's own requests */
	char tag[64];   /* added to the emulator's User-Agent */
} P;

static int g_pass;
static volatile sig_atomic_t g_stop;
static int g_idle; /* its curl behind the game (ss_http.h idle); a login, which somebody waits for, is not */

static struct {
	pthread_mutex_t m;
	pthread_cond_t cv;
	uint64_t next_send, offline_until, paused_until;
	int clients, files;
	long long game;                 /* the game being played (startsession's g) */
	char *images[IMAGES_MAX];       /* the paths to fetch, in order */
	int nimages, fetching;
	unsigned batches;               /* batches ended */
	int look;                       /* the queue may have something to send */
} g = { .m = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER };

static const char *env_or(const char *name, const char *fallback)
{
	const char *v = getenv(name);
	return v && *v ? v : fallback;
}

#ifdef PP_RAPROXY_TEST
#define TEST_ENV(name, fallback) env_or(name, fallback)
#else
#define TEST_ENV(name, fallback) (fallback)
#endif

static void paths(void)
{
	char rel[2048], ver[48] = "";
	snprintf(P.games, sizeof P.games, "%s", env_or("PAPERPLANE_GAMES", "/mnt/games"));
	snprintf(P.run, sizeof P.run, "%s", env_or("PP_RAPROXY_RUN", "/run/ppraproxy"));
	snprintf(P.account, sizeof P.account, "%s/PaperPlane/accounts/retroachievements.txt", P.games);
	snprintf(P.log, sizeof P.log, "%s/PaperPlane/logs/retroachievements.txt", P.games);
	snprintf(P.lease, sizeof P.lease, "%s/lease", env_or("PP_PPWIFI_RUN", "/run/ppwifi"));
	snprintf(P.curl, sizeof P.curl, "%s", TEST_ENV("PP_CURL", "/usr/bin/curl"));
	snprintf(P.cacert, sizeof P.cacert, "%s", TEST_ENV("PP_RAP_CACERT", "/etc/ssl/certs/ca-certificates.crt"));
	snprintf(P.api, sizeof P.api, "%s", TEST_ENV("PP_RAP_API", "https://retroachievements.org"));
	snprintf(P.media, sizeof P.media, "%s", TEST_ENV("PP_RAP_MEDIA", "https://media.retroachievements.org"));
	if (ss_read_small(env_or("PP_PAPERPLANE_RELEASE", "/etc/paperplane-release"), rel, sizeof rel) > 0) {
		ss_kv(rel, "VERSION", ver, sizeof ver);
		if (ver[0] == '"') memmove(ver, ver + 1, strlen(ver));
	}
	if (!ver[0]) snprintf(ver, sizeof ver, "%.40s", PP_VERSION_TEXT);
	ver[strspn(ver, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.-_")] = 0;
	snprintf(P.tag, sizeof P.tag, " RAOfflineProxy/PaperPlane/%.32s", ver);
	snprintf(P.agent, sizeof P.agent, "PaperPlane/%.30s%s", ver, P.tag);
	rap_store_init(P.games, P.run);
	umask(077);
	ss_mkdirs(P.run);
	umask(022);
}

static long long wall_ms(void)
{
#ifdef PP_RAPROXY_TEST
	const char *t = getenv("PP_RAPROXY_TEST_NOW");
	if (t && *t) return atoll(t) * 1000;
#endif
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* A wait, shortened by the tests (PP_RAPROXY_TEST_SCALE: divided by it). */
static uint64_t wait_ms(uint64_t base)
{
#ifdef PP_RAPROXY_TEST
	const long s = atol(env_or("PP_RAPROXY_TEST_SCALE", "1"));
	if (s > 1) return base / (uint64_t)s;
#endif
	return base;
}

/* ---- the log: PaperPlane/logs/retroachievements.txt (counts, codes, actions; never a name, token or password) ---- */

static void rlog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void rlog(const char *fmt, ...)
{
	static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
	char line[400], old[700];
	const time_t t = (time_t)(wall_ms() / 1000);
	struct tm tm;
	struct stat st;
	gmtime_r(&t, &tm);
	int n = (int)strftime(line, sizeof line, "%Y-%m-%d %H:%M:%S ", &tm);
	va_list ap;
	va_start(ap, fmt);
	n += vsnprintf(line + n, sizeof line - (size_t)n - 1, fmt, ap);
	va_end(ap);
	if (n > (int)sizeof line - 2) n = (int)sizeof line - 2;
	line[n++] = '\n';
	pthread_mutex_lock(&m);
	if (!stat(P.log, &st) && st.st_size > LOG_MAX) {
		snprintf(old, sizeof old, "%s.1", P.log);
		rename(P.log, old);
	}
	const int fd = open(P.log, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
	if (fd >= 0) {
		if (write(fd, line, (size_t)n) < 0) {}
		close(fd);
	}
	pthread_mutex_unlock(&m);
}

/* ---- the account ---- */

static int read_account(char *user, size_t ucap, char *token, size_t tcap)
{
	char b[600];
	user[0] = token[0] = 0;
	if (ss_read_small(P.account, b, sizeof b) <= 0) return -1;
	ss_kv(b, "user", user, ucap);
	ss_kv(b, "token", token, tcap);
	memset(b, 0, sizeof b);
	return user[0] && token[0] ? 0 : -1;
}

/* ---- the server ---- */

struct reply {
	int code; /* the HTTP status; 0: not reached */
	int curl; /* curl's exit status, -1 not run */
	char *body;
	size_t len;
	char type[64];
	struct rap_reply r;
};

static void reply_free(struct reply *u)
{
	free(u->body);
	memset(u, 0, sizeof *u);
}

/* ms from now, for pthread_cond_timedwait. */
static struct timespec deadline(uint64_t ms)
{
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	const uint64_t ns = (uint64_t)ts.tv_nsec + ms % 1000 * 1000000;
	ts.tv_sec += (time_t)(ms / 1000 + ns / 1000000000);
	ts.tv_nsec = (long)(ns % 1000000000);
	return ts;
}

static int clock_set(void) { return wall_ms() / 1000 >= CLOCK_FLOOR; }

/* Whether a request may go now: Wi-Fi up, the clock set (TLS), and the server neither unreached just before nor asking
 * for a pause. */
static int may_send(void)
{
	if (g_stop || access(P.lease, F_OK) || !clock_set()) return 0;
	const uint64_t now = ss_now_ms();
	pthread_mutex_lock(&g.m);
	const int ok = now >= g.offline_until && now >= g.paused_until;
	pthread_mutex_unlock(&g.m);
	return ok;
}

/* One request to the server: query (after the '?', or ""), body (POST) or NULL (GET), agent the User-Agent. u says what
 * came; 1 when a reply worth reading did (the server reached and neither down nor asking for a pause). */
static int send_up(const char *query, const char *body, const char *agent, struct reply *u)
{
	char out[560];
	struct ss_http h;
	const struct ss_http_cfg c = { .curl = P.curl, .cacert = P.cacert, .agent = agent, .connect_s = 6, .idle = g_idle };
	memset(u, 0, sizeof *u);
	u->curl = -1;
	pthread_mutex_lock(&g.m);
	const uint64_t now = ss_now_ms(), at = g.next_send > now ? g.next_send : now;
	g.next_send = at + wait_ms(GAP_MS);
	snprintf(out, sizeof out, "%s/reply-%d", P.run, ++g.files);
	pthread_mutex_unlock(&g.m);
	if (at > now) usleep((useconds_t)(at - now) * 1000);
	if (g_stop) return 0;
	const size_t cap = strlen(P.api) + strlen(query) + 32;
	char *url = malloc(cap);
	if (!url) return 0;
	snprintf(url, cap, "%s" API_PATH "%s%s", P.api, query[0] ? "?" : "", query);
	if (ss_http_send(&c, url, body, out, 20, REPLY_MAX, 1, &h) == 0) {
		u->curl = h.curl_rc;
		if (h.curl_rc == 0) {
			u->code = h.code;
			u->body = ss_read_file(out, REPLY_MAX, &u->len);
			if (!u->body) u->code = 0;
			snprintf(u->type, sizeof u->type, "%s", h.type);
		}
	}
	unlink(out);
	memset(url, 0, cap);
	free(url);
	if (u->code) rap_reply_read(u->body, u->len, &u->r);
	pthread_mutex_lock(&g.m);
	const uint64_t end = ss_now_ms();
	const int wait_s = h.retry_after < 86400 ? h.retry_after : 86400;
	if (u->code == 0 || u->code >= 500) g.offline_until = end + wait_ms(OFFLINE_MS);
	else g.offline_until = 0;
	if (u->code == 429) g.paused_until = end + wait_ms((uint64_t)wait_s * 1000 > PAUSE_MS ? (uint64_t)wait_s * 1000 : PAUSE_MS);
	pthread_mutex_unlock(&g.m);
	return u->code >= 200 && u->code < 500 && u->code != 429;
}

/* The server has the unlock now, or had it. */
static int has_unlock(const struct reply *u) { return u->r.success || !strncmp(u->r.error, "User already has", 16); }

/* The User-Agent: the emulator's, the port's name after it; the port's own without one. */
static void agent_for(const char *emulator, char *out, size_t cap)
{
	snprintf(out, cap, "%.320s%s", emulator[0] ? emulator : P.agent, emulator[0] ? P.tag : "");
}

/* A refusal of the login itself, not of what was asked: 403 is also said of one request (a blocked emulator version). */
static int auth_refused(const struct reply *u)
{
	return u->code == 401 || !strcmp(u->r.code, "invalid_credentials") || !strcmp(u->r.code, "expired_token");
}

/* ---- unlocks kept for offline games ---- */

static pthread_mutex_t g_unlock_m = PTHREAD_MUTEX_INITIALIZER;

static void unlocks_load(const char *user, long long game, struct rap_ids *soft, struct rap_ids *hard)
{
	char id[24];
	size_t len;
	snprintf(id, sizeof id, "%lld", game);
	char *b = rap_cache_get(user, "unlocks", id, &len);
	if (b) rap_unlocks_read(b, len, soft, hard);
	free(b);
}

static void unlocks_save(const char *user, long long game, const struct rap_ids *soft, const struct rap_ids *hard)
{
	char id[24];
	snprintf(id, sizeof id, "%lld", game);
	char *t = rap_unlocks_text(soft, hard);
	if (t) rap_cache_put(user, "unlocks", id, t, strlen(t));
	free(t);
}

/* One unlock the server has. */
static void unlocks_note(const char *user, long long game, long long id)
{
	struct rap_ids soft = { 0 }, hard = { 0 };
	if (game <= 0) return;
	pthread_mutex_lock(&g_unlock_m);
	unlocks_load(user, game, &soft, &hard);
	if (!rap_ids_has(&soft, id)) {
		rap_ids_add(&soft, id);
		unlocks_save(user, game, &soft, &hard);
	}
	pthread_mutex_unlock(&g_unlock_m);
	rap_ids_free(&soft);
	rap_ids_free(&hard);
}

/* The game's unlocks as an offline game sees them: the kept ones, then the waiting ones. */
static void unlocks_merged(const char *user, long long game, struct rap_ids *soft, struct rap_ids *hard)
{
	struct rap_award *q;
	unlocks_load(user, game, soft, hard);
	const int n = rap_queue_load(user, &q);
	for (int i = 0; i < n; i++)
		if (q[i].game == game || q[i].game == 0) rap_ids_add(soft, q[i].id);
	if (n > 0) rap_queue_free(q, n);
}

/* ---- sending the queue ---- */

/* form (taken over) with key set to value; NULL stays NULL. */
static char *with(char *form, const char *key, const char *value)
{
	char *f = form ? rap_form_set(form, key, value) : NULL;
	free(form);
	return f;
}

/* The request an unlock is sent with (flusher.py build_award_request_body): the account's token, how long ago it was
 * earned with rcheevos' check over it, and its link. An unlock earned with no clock set goes without a delay. prev and
 * sig: its link in the queue as it is now. */
static char *award_body(const struct rap_award *a, const char *token, const char *prev, const char *sig)
{
	char user[200], n[24], v[33], name[100] = "";
	long late = 0;
	if (a->queued_ms / 1000 >= CLOCK_FLOOR && wall_ms() > a->queued_ms) {
		const long long s = (wall_ms() - a->queued_ms) / 1000;
		late = s > RAP_OFFSET_MAX ? RAP_OFFSET_MAX : (long)s;
	}
	char *b = with(strdup(a->body), "t", token);
	if (late > 0) {
		rap_param(a->body, "u", user, sizeof user);
		rap_award_check(a->id, user, late, v);
		snprintf(n, sizeof n, "%ld", late);
		b = with(b, "v", v);
		b = with(b, "o", n);
	}
	rap_sign_name(name, sizeof name);
	b = with(b, "ra_chain_payload_hash", a->hash);
	b = with(b, "ra_chain_prev_hash", prev);
	b = with(b, "ra_chain_sig", sig);
	return with(b, "ra_chain_pubkey", name);
}

/* Sends the account's waiting unlocks, oldest first, until the server is not reached, answers with something other than
 * its JSON (a maintenance page: it refuses nothing) or refuses the login. */
static int flush_queue(void)
{
	static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
	char user[200], token[200], agent[420], sig[48], lock[560];
	struct rap_award *q;
	int sent = 0, refused = 0, rc = FLUSH_CLEAR;
	if (read_account(user, sizeof user, token, sizeof token)) return FLUSH_CLEAR;
	pthread_mutex_lock(&m);
	snprintf(lock, sizeof lock, "%s/flush.lock", P.run);
	const int fd = open(lock, O_WRONLY | O_CREAT | O_CLOEXEC, 0600);
	if (fd >= 0) flock(fd, LOCK_EX); /* one process at a time: an unlock is sent once */
	const int n = rap_queue_load(user, &q);
	const char *prev = RAP_GENESIS;
	for (int i = 0; i < n && rc == FLUSH_CLEAR; i++) {
		struct rap_award *a = &q[i];
		struct reply u;
		if (!may_send()) {
			rc = FLUSH_LEFT;
			break;
		}
		/* its link signed again where the one before it has been sent */
		if (!strcmp(a->prev, prev)) snprintf(sig, sizeof sig, "%s", a->sig);
		else if (rap_sign(a->hash, prev, sig)) sig[0] = 0;
		char *body = award_body(a, token, prev, sig);
		prev = a->hash;
		agent_for(a->agent, agent, sizeof agent);
		const int came = body && send_up("", body, agent, &u);
		if (!body) memset(&u, 0, sizeof u);
		free(body);
		if (!came || !u.r.json) {
			rc = FLUSH_LEFT;
		} else if (has_unlock(&u)) {
			unlocks_note(user, a->game, a->id);
			rap_queue_drop(user, a);
			sent++;
		} else if (auth_refused(&u)) {
			rc = FLUSH_AUTH;
		} else if (++a->tries >= REFUSALS_MAX && rap_queue_refused(user, a) == 0) {
			rlog("unlock set aside: refused %d times, status=%d", a->tries, u.code);
			refused++;
		} else {
			rap_queue_retried(user, a);
		}
		reply_free(&u);
	}
	if (n > 0) {
		if (rc == FLUSH_CLEAR && rap_queue_any(user)) rc = FLUSH_LEFT;
		rlog("flush waiting=%d sent=%d refused=%d result=%s", n, sent, refused, rc == FLUSH_CLEAR ? "clear" : rc == FLUSH_AUTH ? "login" : "left");
	}
	rap_queue_free(q, n > 0 ? n : 0);
	memset(token, 0, sizeof token);
	if (fd >= 0) close(fd);
	pthread_mutex_unlock(&m);
	return n < 0 ? FLUSH_LEFT : rc;
}

/* The queue sent as the game starts, and again while something waits: looked at every OFFLINE_MS, with no request while
 * there is no Wi-Fi. */
static void *flusher(void *arg)
{
	(void)arg;
	pthread_mutex_lock(&g.m);
	while (!g_stop) {
		if (!g.look) {
			pthread_cond_wait(&g.cv, &g.m);
			continue;
		}
		g.look = 0; /* an unlock queued meanwhile sets it again */
		pthread_mutex_unlock(&g.m);
		const int rc = may_send() ? flush_queue() : FLUSH_LEFT;
		pthread_mutex_lock(&g.m);
		if (rc == FLUSH_AUTH) break; /* only a new login helps */
		if (rc == FLUSH_CLEAR) continue;
		g.look = 1;
		const struct timespec ts = deadline(wait_ms(OFFLINE_MS));
		if (!g_stop) pthread_cond_timedwait(&g.cv, &g.m, &ts);
	}
	pthread_mutex_unlock(&g.m);
	return NULL;
}

/* ---- pictures ---- */

/* The paths asked for, IMAGES_BATCH a curl, until none is left. */
static void *image_fetcher(void *arg)
{
	(void)arg;
	pthread_mutex_lock(&g.m);
	while (g.nimages && !g_stop) {
		char *path[IMAGES_BATCH], *url[IMAGES_BATCH], *out[IMAGES_BATCH];
		const int n = g.nimages < IMAGES_BATCH ? g.nimages : IMAGES_BATCH;
		int k = 0, kept = 0;
		memcpy(path, g.images, (size_t)n * sizeof *path);
		memmove(g.images, g.images + n, (size_t)(g.nimages - n) * sizeof *path);
		g.nimages -= n;
		pthread_mutex_unlock(&g.m);
		for (int i = 0; i < n; i++) { /* the ones to fetch moved to the front */
			char *t = path[i];
			if (rap_image_has(t) || asprintf(&url[k], "%s%s", P.media, t) < 0) continue;
			if (asprintf(&out[k], "%s/image-%d", P.run, k) < 0) {
				free(url[k]);
				continue;
			}
			path[i] = path[k];
			path[k++] = t;
		}
		if (k && may_send()) {
			const struct ss_http_cfg c = { .curl = P.curl, .cacert = P.cacert, .agent = P.agent, .connect_s = 6, .idle = g_idle };
			ss_http_fetch(&c, (const char *const *)url, (const char *const *)out, k, 20, 2 << 20);
			for (int i = 0; i < k; i++) {
				if (access(out[i], F_OK) == 0 && rap_image_put(path[i], out[i]) == 0) kept++;
				unlink(out[i]);
			}
			rlog("pictures asked=%d kept=%d", k, kept);
		}
		for (int i = 0; i < k; i++) {
			free(url[i]);
			free(out[i]);
		}
		for (int i = 0; i < n; i++) free(path[i]);
		pthread_mutex_lock(&g.m);
		g.batches++;
		pthread_cond_broadcast(&g.cv);
	}
	g.fetching = 0;
	pthread_cond_broadcast(&g.cv);
	pthread_mutex_unlock(&g.m);
	return NULL;
}

static int thread(void *(*fn)(void *), void *arg)
{
	pthread_t t;
	pthread_attr_t at;
	pthread_attr_init(&at);
	pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
	pthread_attr_setstacksize(&at, 512 * 1024);
	const int rc = pthread_create(&t, &at, fn, arg);
	pthread_attr_destroy(&at);
	return rc;
}

/* path (taken over) to be fetched, first when the emulator waits for it. */
static void image_want(char *path, int first)
{
	pthread_mutex_lock(&g.m);
	int at = -1;
	for (int i = 0; i < g.nimages && at < 0; i++)
		if (!strcmp(g.images[i], path)) at = i;
	if (at < 0 && g.nimages < IMAGES_MAX) {
		at = g.nimages++;
		g.images[at] = path;
		path = NULL;
	}
	if (first && at > 0) {
		char *p = g.images[at];
		memmove(g.images + 1, g.images, (size_t)at * sizeof *g.images);
		g.images[0] = p;
	}
	if (g.nimages && !g.fetching) g.fetching = thread(image_fetcher, NULL) == 0;
	pthread_mutex_unlock(&g.m);
	free(path);
}

/* A picture for the emulator, malloc'd: kept, or fetched now. NULL: none. */
static char *image(const char *path, size_t *len)
{
	char *b = rap_image_get(path, len);
	if (b || !may_send()) return b;
	const struct timespec ts = deadline(IMAGE_WAIT_MS);
	pthread_mutex_lock(&g.m);
	const unsigned was = g.batches;
	pthread_mutex_unlock(&g.m);
	image_want(strdup(path), 1);
	/* it goes with the next batch, or the one after the batch under way */
	pthread_mutex_lock(&g.m);
	int late = 0;
	while (!g_stop && !late && g.batches - was < 2 && g.fetching && !rap_image_has(path)) late = pthread_cond_timedwait(&g.cv, &g.m, &ts) == ETIMEDOUT;
	pthread_mutex_unlock(&g.m);
	return rap_image_get(path, len);
}

/* ---- the emulator's requests ---- */

struct request {
	int fd, post;
	char *query, *body;
	char agent[320];
};

static void answer(int fd, int code, const char *type, const char *body, size_t len)
{
	char head[256];
	const char *why = code == 200 ? "OK" : code == 204 ? "No Content" : code == 403 ? "Forbidden" : code == 404 ? "Not Found"
	                : code == 503 ? "Service Unavailable" : code < 400 ? "OK" : "Error";
	const int n = snprintf(head, sizeof head, "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n", code, why,
	                       type && type[0] ? type : "application/json", len);
	struct { const char *p; size_t n; } part[2] = { { head, (size_t)n }, { body, len } };
	for (int i = 0; i < 2; i++) {
		while (part[i].n) {
			const ssize_t w = send(fd, part[i].p, part[i].n, MSG_NOSIGNAL);
			if (w < 0 && errno == EINTR) continue;
			if (w <= 0) return;
			part[i].p += w;
			part[i].n -= (size_t)w;
		}
	}
}

static void relay(int fd, const struct reply *u) { answer(fd, u->code, u->type, u->body, u->len); }

static void answer_text(int fd, int code, const char *json) { answer(fd, code, "application/json", json, strlen(json)); }

static void answer_error(int fd, int code, const char *word, const char *text)
{
	char b[300];
	snprintf(b, sizeof b, "{\"Success\":false,\"Status\":%d,\"Code\":\"%s\",\"Error\":\"%s\"}", code, word, text);
	answer_text(fd, code, b);
}

/* body with its pictures' addresses here. */
static void answer_moved(int fd, int code, const char *body)
{
	char *t = rap_images_move(body, P.media, P.base);
	answer_text(fd, code, t ? t : body);
	free(t);
}

static int param(const struct request *q, const char *key, char *out, size_t cap)
{
	return rap_param(q->query, key, out, cap) || rap_param(q->body, key, out, cap);
}

static long long param_n(const struct request *q, const char *key)
{
	char v[32];
	param(q, key, v, sizeof v);
	return atoll(v);
}

/* The request on to the server. 1 with its reply in u (freed by the caller); 0: u is empty. */
static int forward(const struct request *q, struct reply *u)
{
	char agent[420];
	memset(u, 0, sizeof *u);
	if (!may_send()) return 0;
	agent_for(q->agent, agent, sizeof agent);
	if (send_up(q->query, q->post ? q->body : NULL, agent, u)) return 1;
	reply_free(u);
	return 0;
}

/* What the login reply is kept as: everything offline games need of it, never the token. */
static void login_keep(const char *user, const struct reply *u)
{
	static const struct { const char *key; int number; } keys[] = {
		{ "User", 0 }, { "DisplayName", 0 }, { "AvatarUrl", 0 }, { "AccountType", 0 }, { "Score", 1 }, { "SoftcoreScore", 1 }, { "Permissions", 1 }
	};
	char out[1600], v[300], e[620];
	size_t n = (size_t)snprintf(out, sizeof out, "{\"Success\":true,\"Messages\":0");
	for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++) {
		if (!rap_top(u->body, u->len, keys[i].key, v, sizeof v)) continue;
		if (keys[i].number) snprintf(e, sizeof e, "%lld", atoll(v));
		else rap_json_escape(v, e, sizeof e);
		const int k = snprintf(out + n, sizeof out - n, keys[i].number ? ",\"%s\":%s" : ",\"%s\":\"%s\"", keys[i].key, e);
		if (k < 0 || n + (size_t)k + 2 > sizeof out) return;
		n += (size_t)k;
	}
	snprintf(out + n, sizeof out - n, "}");
	rap_cache_put(user, "login", "login", out, strlen(out));
}

static long kept_score(const char *user, const char *key)
{
	char v[32] = "";
	size_t len;
	char *b = rap_cache_get(user, "login", "login", &len);
	if (b) rap_top(b, len, key, v, sizeof v);
	free(b);
	return atol(v);
}

static void on_login(const struct request *q, const char *user)
{
	struct reply u;
	char token[200], e[420];
	size_t len;
	if (forward(q, &u)) {
		if (u.r.success) login_keep(user, &u);
		answer_moved(q->fd, u.code, u.body);
		reply_free(&u);
		return;
	}
	char *b = rap_cache_get(user, "login", "login", &len);
	if (b && len > 2 && param(q, "t", token, sizeof token) && token[0]) {
		rap_json_escape(token, e, sizeof e);
		char *t = malloc(len + strlen(e) + 32);
		if (t) {
			sprintf(t, "%.*s,\"Token\":\"%s\"}", (int)(len - 1), b, e);
			answer_moved(q->fd, 200, t);
		}
		free(t);
	} else {
		answer_error(q->fd, 503, "offline", "No connection.");
	}
	free(b);
	memset(token, 0, sizeof token);
}

/* The game an earlier reply gave for a ROM's hash: -1 not known. */
static long long hash_game(const char *hash)
{
	size_t len;
	char *b = rap_cache_get(NULL, "hash", hash, &len);
	const long long id = b ? atoll(b) : -1;
	free(b);
	return id;
}

static void hash_keep(const char *hash, long long game)
{
	char v[24];
	snprintf(v, sizeof v, "%lld", game);
	if (hash[0]) rap_cache_put(NULL, "hash", hash, v, strlen(v));
}

/* A game's definitions and their unlocks' pictures: kept by the ROM's hash, with the game's last hash beside it, so that
 * another disc of the game finds them. */
static void on_sets(const struct request *q, const char *user)
{
	struct reply u;
	char hash[80], id[32];
	size_t len = 0;
	param(q, "m", hash, sizeof hash);
	if (!param(q, "g", id, sizeof id)) id[0] = 0;
	if (forward(q, &u)) {
		char *t = u.r.success ? rap_filter_defs(u.body, u.len, &len) : NULL;
		if (t) {
			char game[24];
			rap_top(t, len, "GameId", game, sizeof game);
			if (atoll(game) > 0) {
				const char *key = hash[0] ? hash : game;
				rap_cache_put(user, "sets", key, t, len);
				rap_cache_put(user, "game", game, key, strlen(key));
				if (!id[0]) hash_keep(hash, atoll(game));
			}
			char *img[IMAGES_MAX];
			const int n = rap_images_list(t, P.media, img, IMAGES_MAX);
			answer_moved(q->fd, u.code, t);
			for (int i = 0; i < n; i++) {
				if (rap_image_has(img[i])) free(img[i]);
				else image_want(img[i], 0);
			}
		} else {
			if (!strcmp(u.r.code, "not_found")) hash_keep(hash, 0);
			relay(q->fd, &u);
		}
		free(t);
		reply_free(&u);
		return;
	}
	char *b = hash[0] ? rap_cache_get(user, "sets", hash, &len) : NULL;
	const long long game = id[0] ? atoll(id) : hash[0] ? hash_game(hash) : -1;
	if (!b && game > 0) {
		char gid[24], *key;
		snprintf(gid, sizeof gid, "%lld", game);
		if ((key = rap_cache_get(user, "game", gid, &len)) != NULL) b = rap_cache_get(user, "sets", key, &len);
		free(key);
	}
	if (b) answer_moved(q->fd, 200, b);
	else if (game == 0) answer_error(q->fd, 404, "not_found", "Unknown game.");
	else answer_error(q->fd, 503, "not_cached", "Open this game once with internet to download its achievements.");
	free(b);
}

/* startsession and unlocks: always made from what is kept, with the waiting unlocks in, after the server's own answer
 * has been taken into it. */
static void on_unlocks(const struct request *q, const char *user, int session)
{
	struct reply u;
	struct rap_ids soft = { 0 }, hard = { 0 };
	const long long game = param_n(q, "g");
	if (session) {
		pthread_mutex_lock(&g.m);
		g.game = game;
		pthread_mutex_unlock(&g.m);
	}
	if (forward(q, &u)) {
		if (!u.r.success) {
			relay(q->fd, &u);
			reply_free(&u);
			return;
		}
		pthread_mutex_lock(&g_unlock_m);
		if (rap_unlocks_read(u.body, u.len, &soft, &hard) == 0) {
			struct rap_ids none = { 0 };
			if (!session) unlocks_load(user, game, &none, &hard); /* "unlocks" says nothing of hardcore ones */
			unlocks_save(user, game, &soft, &hard);
			rap_ids_free(&none);
		}
		pthread_mutex_unlock(&g_unlock_m);
		rap_ids_free(&soft);
		rap_ids_free(&hard);
		reply_free(&u);
	}
	unlocks_merged(user, game, &soft, &hard);
	char *t = session ? rap_session_text(&soft, &hard, wall_ms() / 1000) : rap_unlocks_text(&soft, &hard);
	if (t) answer_text(q->fd, 200, t);
	free(t);
	rap_ids_free(&soft);
	rap_ids_free(&hard);
}

/* An unlock: sent on, else (no connection, no JSON back, the login refused) signed into the queue. The emulator hears
 * "done" only once it is written. */
static void on_award(const struct request *q, const char *user)
{
	static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
	struct reply u;
	const long long id = param_n(q, "a");
	pthread_mutex_lock(&g.m);
	const long long game = g.game;
	pthread_mutex_unlock(&g.m);
	if (forward(q, &u) && u.r.json && !auth_refused(&u)) {
		if (has_unlock(&u)) unlocks_note(user, game, id);
		relay(q->fd, &u);
		reply_free(&u);
		return;
	}
	reply_free(&u);
	struct rap_ids soft = { 0 }, hard = { 0 };
	int rc = -1;
	pthread_mutex_lock(&m);
	if (id > 0 && user[0]) {
		unlocks_merged(user, game, &soft, &hard);
		rc = rap_ids_has(&soft, id) ? 0 : rap_queue_add(user, id, game, q->body[0] ? q->body : q->query, q->agent, wall_ms());
	}
	pthread_mutex_unlock(&m);
	rap_ids_free(&soft);
	rap_ids_free(&hard);
	rlog("unlock %s", rc ? "not queued" : "queued");
	if (rc) {
		answer_error(q->fd, 503, "queue_failed", "The unlock could not be saved.");
		return;
	}
	pthread_mutex_lock(&g.m);
	g.look = 1;
	pthread_cond_broadcast(&g.cv);
	pthread_mutex_unlock(&g.m);
	char b[200];
	snprintf(b, sizeof b, "{\"Success\":true,\"Score\":%ld,\"SoftcoreScore\":%ld,\"AchievementID\":%lld,\"Error\":\"queued_offline\"}",
	         kept_score(user, "Score"), kept_score(user, "SoftcoreScore"), id);
	answer_text(q->fd, 200, b);
}

static void on_gameid(const struct request *q)
{
	struct reply u;
	char hash[80], b[120];
	param(q, "m", hash, sizeof hash);
	if (forward(q, &u)) {
		char game[24];
		if (u.r.success && rap_top(u.body, u.len, "GameID", game, sizeof game)) hash_keep(hash, atoll(game));
		relay(q->fd, &u);
		reply_free(&u);
		return;
	}
	const long long game = hash_game(hash);
	if (game < 0) {
		answer_text(q->fd, 200, "{\"Success\":false,\"Error\":\"Game not cached. Launch this game while online first.\",\"GameID\":0}");
		return;
	}
	snprintf(b, sizeof b, "{\"Success\":true,\"GameID\":%lld}", game);
	answer_text(q->fd, 200, b);
}

/* patch: rcheevos before 12 asked for a game's definitions with it. */
static void on_patch(const struct request *q, const char *user)
{
	struct reply u;
	char id[32];
	size_t len = 0;
	param(q, "g", id, sizeof id);
	if (forward(q, &u)) {
		char *t = u.r.success ? rap_filter_defs(u.body, u.len, &len) : NULL;
		if (t) {
			rap_cache_put(user, "patch", id, t, len);
			answer_moved(q->fd, u.code, t);
		} else {
			relay(q->fd, &u);
		}
		free(t);
		reply_free(&u);
		return;
	}
	char *b = rap_cache_get(user, "patch", id, &len);
	if (b) answer_moved(q->fd, 200, b);
	else answer_error(q->fd, 503, "not_cached", "Open this game once with internet to download its achievements.");
	free(b);
}

static void serve_offline(const struct request *q)
{
	char action[40], user[200];
	param(q, "r", action, sizeof action);
	param(q, "u", user, sizeof user);
	const int award = !strcmp(action, "awardachievement"), hardcore = param_n(q, "h") == 1;
	if (award && hardcore) {
		answer_error(q->fd, 403, "hardcore_not_supported", "Offline achievements do not support hardcore.");
		return;
	}
	if (award) on_award(q, user);
	else if (!strcmp(action, "login2") || !strcmp(action, "login")) on_login(q, user);
	else if (!strcmp(action, "achievementsets")) on_sets(q, user);
	else if (!strcmp(action, "patch")) on_patch(q, user);
	else if (!strcmp(action, "gameid")) on_gameid(q);
	else if (!strcmp(action, "startsession") && !hardcore) on_unlocks(q, user, 1);
	else if (!strcmp(action, "unlocks") && !hardcore) on_unlocks(q, user, 0);
	else {
		struct reply u;
		if (forward(q, &u)) relay(q->fd, &u);
		else if (!strcmp(action, "ping") || !strcmp(action, "postactivity")) answer_text(q->fd, 200, "{\"Success\":true}");
		else if (!strcmp(action, "submitlbentry")) answer_error(q->fd, 403, "offline", "Leaderboards need internet.");
		else answer_error(q->fd, 503, "offline", "No connection.");
		reply_free(&u);
	}
}

/* pass: the request as it came, the reply as it is. */
static void serve_pass(const struct request *q)
{
	struct reply u;
	memset(&u, 0, sizeof u);
	const int came = !access(P.lease, F_OK) && !g_stop && (send_up(q->query, q->post ? q->body : NULL, q->agent[0] ? q->agent : P.agent, &u) || u.code);
	if (came) relay(q->fd, &u);
	else answer_error(q->fd, 503, "offline", "No connection.");
	reply_free(&u);
}

/* A header's value in head (lines ending \r\n), or "" when it is not there. */
static void header(const char *head, const char *name, char *out, size_t cap)
{
	const size_t k = strlen(name);
	out[0] = 0;
	for (const char *l = strstr(head, "\r\n"); l; l = strstr(l, "\r\n")) {
		l += 2;
		if (strncasecmp(l, name, k) || l[k] != ':') continue;
		l += k + 1;
		l += strspn(l, " \t");
		snprintf(out, cap, "%.*s", (int)strcspn(l, "\r\n"), l);
		return;
	}
}

static void serve_one(int fd)
{
	struct request q = { .fd = fd };
	char head[HEAD_MAX + 1], v[32], *end = NULL;
	size_t got = 0;
	while (got < HEAD_MAX && !end) {
		const ssize_t r = recv(fd, head + got, HEAD_MAX - got, 0);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) return;
		got += (size_t)r;
		head[got] = 0;
		end = strstr(head, "\r\n\r\n");
	}
	if (!end) return;
	*end = 0;
	const size_t have = got - (size_t)(end + 4 - head);
	q.post = !strncmp(head, "POST ", 5);
	if (!q.post && strncmp(head, "GET ", 4)) {
		answer_error(fd, 405, "method", "Only GET and POST.");
		return;
	}
	header(head, "Content-Length", v, sizeof v);
	header(head, "User-Agent", q.agent, sizeof q.agent);
	const long want = atol(v);
	if (want < 0 || want > BODY_MAX || have > (size_t)want) {
		answer_error(fd, want > BODY_MAX ? 413 : 400, "body", "The body is too large.");
		return;
	}
	q.body = malloc((size_t)want + 1);
	if (!q.body) return;
	memcpy(q.body, end + 4, have);
	for (size_t n = have; n < (size_t)want;) {
		const ssize_t r = recv(fd, q.body + n, (size_t)want - n, 0);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) {
			free(q.body);
			return;
		}
		n += (size_t)r;
	}
	q.body[want] = 0;
	char *path = head + (q.post ? 5 : 4);
	path[strcspn(path, " \r\n")] = 0;
	q.query = strchr(path, '?');
	if (q.query) *q.query++ = 0;
	else q.query = path + strlen(path);
	if (!strcmp(path, API_PATH)) {
		if (g_pass) serve_pass(&q);
		else serve_offline(&q);
	} else if (!g_pass && rap_image_path_ok(path)) {
		size_t len = 0;
		char *b = image(path, &len);
		const unsigned char first = b ? (unsigned char)b[0] : 0;
		answer(fd, b ? 200 : 204, first == 0xff ? "image/jpeg" : first == 'G' ? "image/gif" : "image/png", b ? b : "", b ? len : 0);
		free(b);
	} else {
		answer_error(fd, 404, "path", "Not here.");
	}
	memset(q.body, 0, (size_t)want);
	free(q.body);
}

static void *client(void *arg)
{
	const int fd = (int)(intptr_t)arg;
	char b[256];
	const struct timeval tv = { .tv_sec = 30 };
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
	serve_one(fd);
	pthread_mutex_lock(&g.m);
	g.clients--;
	pthread_cond_broadcast(&g.cv);
	pthread_mutex_unlock(&g.m);
	shutdown(fd, SHUT_WR); /* the reply is read to its end before the socket goes */
	while (recv(fd, b, sizeof b, 0) > 0) {}
	close(fd);
	return NULL;
}

/* ---- the commands ---- */

static int g_wake[2] = { -1, -1 };

static void on_signal(int sig)
{
	(void)sig;
	const int e = errno;
	g_stop = 1;
	ss_http_kill_all();
	if (g_wake[1] >= 0 && write(g_wake[1], "x", 1) < 0) {}
	errno = e;
}

static void signals(void)
{
	struct sigaction sa;
	sigset_t none;
	sigemptyset(&none);
	sigprocmask(SIG_SETMASK, &none, NULL); /* as a parent may have left them (the menu's) */
	signal(SIGCHLD, SIG_DFL);
	signal(SIGPIPE, SIG_IGN);
	memset(&sa, 0, sizeof sa);
	sa.sa_handler = on_signal;
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
}

static int cmd_serve(int fd)
{
	struct sockaddr_in at;
	socklen_t len = sizeof at;
	const pid_t parent = getppid();
#ifdef __linux__
	prctl(PR_SET_PDEATHSIG, SIGTERM); /* never outlives the menu */
#endif
	if (getppid() != parent || getsockname(fd, (struct sockaddr *)&at, &len) || at.sin_family != AF_INET || pipe(g_wake)) return 1;
	fcntl(fd, F_SETFD, FD_CLOEXEC);
	fcntl(fd, F_SETFL, O_NONBLOCK);
	fcntl(g_wake[0], F_SETFD, FD_CLOEXEC);
	fcntl(g_wake[1], F_SETFD, FD_CLOEXEC);
	snprintf(P.base, sizeof P.base, "http://127.0.0.1:%d", ntohs(at.sin_port));
	setpriority(PRIO_PROCESS, 0, 10); /* after the game */
	rlog("serve %s", g_pass ? "pass" : "offline");
	if (!g_pass) {
		g.look = 1;
		thread(flusher, NULL);
	}
	while (!g_stop) {
		struct pollfd p[2] = { { .fd = fd, .events = POLLIN }, { .fd = g_wake[0], .events = POLLIN } };
		pthread_mutex_lock(&g.m);
		while (g.clients >= CLIENTS_MAX && !g_stop) pthread_cond_wait(&g.cv, &g.m);
		pthread_mutex_unlock(&g.m);
		if (poll(p, 2, -1) <= 0 || !(p[0].revents & POLLIN)) continue;
		const int c = accept(fd, NULL, NULL);
		if (c < 0) continue;
		fcntl(c, F_SETFD, FD_CLOEXEC);
		fcntl(c, F_SETFL, 0);
		pthread_mutex_lock(&g.m);
		g.clients++;
		pthread_mutex_unlock(&g.m);
		if (thread(client, (void *)(intptr_t)c)) {
			close(c);
			pthread_mutex_lock(&g.m);
			g.clients--;
			pthread_mutex_unlock(&g.m);
		}
	}
	close(fd); /* the next game's server may listen there at once */
	/* An unlock being sent goes into the queue instead (its curl is ended): waited for, 2 s at most. */
	const uint64_t give_up = ss_now_ms() + 2000;
	pthread_mutex_lock(&g.m);
	while (g.clients && ss_now_ms() < give_up) {
		pthread_mutex_unlock(&g.m);
		ss_http_kill_all();
		usleep(10000);
		pthread_mutex_lock(&g.m);
	}
	pthread_mutex_unlock(&g.m);
	rlog("end");
	_exit(0);
}

static void write_login(const char *result)
{
	char b[40], p[560];
	const int n = snprintf(b, sizeof b, "result=%s\n", result);
	snprintf(p, sizeof p, "%s/login", P.run);
	const int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
	if (fd < 0) return;
	if (write(fd, b, (size_t)n) != n) {}
	close(fd);
}

static int cmd_login(void)
{
	char in[400], user[140] = "", pass[140] = "", token[200] = "", *body = NULL;
	const char *result = "failed";
	struct reply u;
	size_t got = 0;
	sigset_t term;
	sigemptyset(&term);
	sigaddset(&term, SIGTERM);
	signal(SIGTERM, SIG_DFL); /* the menu's B: ends at once, but never in the middle of the account's file */
	memset(&u, 0, sizeof u);
	while (got < sizeof in - 1) {
		const ssize_t r = read(0, in + got, sizeof in - 1 - got);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) break;
		got += (size_t)r;
	}
	in[got] = 0;
	char *nl = strchr(in, '\n');
	if (nl) {
		*nl = 0;
		snprintf(user, sizeof user, "%.139s", in);
		snprintf(pass, sizeof pass, "%.*s", (int)strcspn(nl + 1, "\r\n"), nl + 1);
	}
	memset(in, 0, sizeof in);
	if (!user[0] || !pass[0]) result = "wrong";
	else if (access(P.lease, F_OK)) result = "noconn";
	else if (!clock_set()) result = "clock";
	else {
		body = with(with(strdup("r=login2"), "u", user), "p", pass);
		if (body && !send_up("", body, P.agent, &u)) result = u.code == 429 ? "busy" : u.code ? "down" : "noconn";
		else if (auth_refused(&u)) result = "wrong";
		else if (u.r.success && rap_top(u.body, u.len, "Token", token, sizeof token) && token[0] && !strpbrk(token, "\r\n")) result = "ok";
		else result = u.r.json ? "wrong" : "down";
	}
	memset(pass, 0, sizeof pass);
	if (body) memset(body, 0, strlen(body));
	free(body);
	if (!strcmp(result, "ok")) {
		char b[400], dir[700];
		rap_top(u.body, u.len, "User", user, sizeof user); /* as the site writes it: the unlocks' check is over it */
		const int n = snprintf(b, sizeof b, "user=%s\ntoken=%s\n", user, token);
		snprintf(dir, sizeof dir, "%s/PaperPlane/accounts", P.games);
		sigprocmask(SIG_BLOCK, &term, NULL);
		if (!user[0] || strpbrk(user, "\r\n") || ss_mkdirs(dir) || ss_write_file(P.account, b, (size_t)n)) result = "failed";
		else login_keep(user, &u);
		memset(b, 0, sizeof b);
		sigprocmask(SIG_UNBLOCK, &term, NULL);
	}
	rlog("login result=%s status=%d curl=%d", result, u.code, u.curl);
	if (u.body) memset(u.body, 0, u.len);
	reply_free(&u);
	memset(token, 0, sizeof token);
	write_login(result);
	return strcmp(result, "ok") != 0;
}

int main(int argc, char **argv)
{
	paths();
	char logs[700];
	snprintf(logs, sizeof logs, "%s/PaperPlane/logs", P.games);
	ss_mkdirs(logs);
	signals();
	if (argc == 2 && !strcmp(argv[1], "login")) return cmd_login();
	g_idle = 1;
	if (argc == 2 && !strcmp(argv[1], "flush")) {
		setpriority(PRIO_PROCESS, 0, 10);
		return flush_queue();
	}
	if (argc == 4 && !strcmp(argv[1], "serve") && (!strcmp(argv[2], "offline") || !strcmp(argv[2], "pass"))) {
		g_pass = argv[2][0] == 'p';
		return cmd_serve(atoi(argv[3]));
	}
	fprintf(stderr, "usage: pp-raproxy login | serve offline|pass FD | flush\n");
	return 64;
}
