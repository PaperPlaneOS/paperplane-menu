/* SPDX-License-Identifier: GPL-3.0-or-later */
/* pp-raproxy: what it keeps on the card (rap_store.h). */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <unistd.h>

#include "rap_store.h"
#include "rap_text.h"
#include "ss_util.h"

#define REPLY_MAX (8u << 20)
#define IMAGE_MAX (2u << 20)
#define AWARD_MAX 8192
#define AWARD_PATH "/dorequest.php"

static char g_dir[600], g_lock[600];

void rap_store_init(const char *games, const char *run)
{
	snprintf(g_dir, sizeof g_dir, "%s/PaperPlane/achievements", games);
	snprintf(g_lock, sizeof g_lock, "%s/queue.lock", run);
}

/* A whole file at path, its folder made first. */
static int write_at(const char *path, const void *data, size_t len)
{
	char dir[1000];
	snprintf(dir, sizeof dir, "%s", path);
	char *s = strrchr(dir, '/');
	if (!s) return -1;
	*s = 0;
	if (access(dir, F_OK) && ss_mkdirs(dir)) return -1;
	return ss_write_file(path, data, len);
}

/* ---- replies ---- */

static void cache_path(const char *user, const char *kind, const char *id, char *out, size_t cap)
{
	char u[200] = "", i[200];
	if (user) {
		rap_key(user, u, sizeof u - 1);
		strcat(u, "/");
	}
	rap_key(id, i, sizeof i);
	snprintf(out, cap, "%s/cache/%s%s-%s.json", g_dir, u, kind, i);
}

char *rap_cache_get(const char *user, const char *kind, const char *id, size_t *len)
{
	char path[1100];
	cache_path(user, kind, id, path, sizeof path);
	return ss_read_file(path, REPLY_MAX, len);
}

int rap_cache_put(const char *user, const char *kind, const char *id, const char *text, size_t len)
{
	char path[1100];
	size_t n;
	cache_path(user, kind, id, path, sizeof path);
	char *old = ss_read_file(path, REPLY_MAX, &n);
	const int same = old && n == len && !memcmp(old, text, len);
	free(old);
	return same ? 0 : write_at(path, text, len);
}

/* ---- pictures ---- */

static void image_path(const char *path, char *out, size_t cap)
{
	const char *f = strrchr(path, '/') + 1;
	char shard[4];
	snprintf(shard, sizeof shard, "%.3s", f);
	for (char *c = shard; *c; c++)
		if (*c == '.') *c = '_'; /* FAT drops a folder's last '.' */
	snprintf(out, cap, "%s/images%.*s%s/%s", g_dir, (int)(f - path), path, shard, f);
}

/* A whole picture: it starts as one and has its last bytes (a power cut leaves a file short, or its end empty). */
static int whole(const unsigned char *b, size_t n)
{
	if (n < 32) return 0;
	if (!memcmp(b, "\x89PNG\r\n\x1a\n", 8)) return !memcmp(b + n - 8, "IEND\xae\x42\x60\x82", 8);
	if (b[0] == 0xff && b[1] == 0xd8) return b[n - 2] == 0xff && b[n - 1] == 0xd9;
	return !memcmp(b, "GIF8", 4) && b[n - 1] == ';';
}

char *rap_image_get(const char *path, size_t *len)
{
	char file[900];
	image_path(path, file, sizeof file);
	char *b = ss_read_file(file, IMAGE_MAX, len);
	if (b && !whole((const unsigned char *)b, *len)) {
		free(b);
		unlink(file);
		return NULL;
	}
	return b;
}

int rap_image_has(const char *path)
{
	char file[900];
	image_path(path, file, sizeof file);
	return access(file, F_OK) == 0;
}

int rap_image_put(const char *path, const char *src)
{
	char file[900], dir[900], tmp[1000];
	size_t n;
	char *b = ss_read_file(src, IMAGE_MAX, &n);
	int rc = -1;
	if (b && whole((const unsigned char *)b, n)) {
		image_path(path, file, sizeof file);
		snprintf(dir, sizeof dir, "%s", file);
		*strrchr(dir, '/') = 0;
		ss_tmp_name(dir, tmp, sizeof tmp);
		int fd = access(dir, F_OK) && ss_mkdirs(dir) ? -1 : open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
		if (fd >= 0) {
			const int ok = write(fd, b, n) == (ssize_t)n;
			if (close(fd) == 0 && ok) rc = rename(tmp, file);
			if (rc) unlink(tmp);
		}
	}
	free(b);
	return rc;
}

/* ---- the signing key ---- */

static pthread_mutex_t g_key_m = PTHREAD_MUTEX_INITIALIZER;

/* The key, made at its first use; read from the card once. */
static int secret(unsigned char out[32])
{
	static unsigned char key[32];
	static int known;
	char path[700];
	size_t n;
	snprintf(path, sizeof path, "%s/secret", g_dir);
	pthread_mutex_lock(&g_key_m);
	if (!known) {
		char *b = ss_read_file(path, 64, &n);
		if (b && n == sizeof key) {
			memcpy(key, b, sizeof key);
			known = 1;
		} else {
			int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
			if (fd >= 0) {
				known = read(fd, key, sizeof key) == (ssize_t)sizeof key && write_at(path, key, sizeof key) == 0;
				close(fd);
			}
		}
		free(b);
	}
	const int rc = known ? 0 : -1;
	if (known) memcpy(out, key, sizeof key);
	pthread_mutex_unlock(&g_key_m);
	return rc;
}

int rap_sign(const char *hash, const char *prev, char *sig)
{
	unsigned char key[32], mac[32];
	char text[160];
	if (secret(key)) return -1;
	const int n = snprintf(text, sizeof text, "%s:%s", hash, prev);
	rap_hmac_sha256(key, sizeof key, text, (size_t)n, mac);
	memset(key, 0, sizeof key);
	rap_base64(mac, sizeof mac, sig);
	return 0;
}

int rap_sign_name(char *out, size_t cap)
{
	unsigned char key[32], d[32];
	char hex[65];
	if (cap < 89 || secret(key)) return -1;
	rap_sha256(key, sizeof key, d);
	memset(key, 0, sizeof key);
	rap_hex(d, sizeof d, hex);
	rap_base64((const unsigned char *)hex, 64, out);
	return 0;
}

/* ---- the queue ---- */

/* Every look into the queue's folder and every change to it goes under one lock: a mutex for this process's threads, a
 * flock for the other pp-raproxys (one ending while the next game's runs, a flush). Held over the card only, never over
 * a request. */
static pthread_mutex_t g_queue_m = PTHREAD_MUTEX_INITIALIZER;

static int queue_lock(void)
{
	pthread_mutex_lock(&g_queue_m);
	const int fd = open(g_lock, O_WRONLY | O_CREAT | O_CLOEXEC, 0600);
	while (fd >= 0 && flock(fd, LOCK_EX) && errno == EINTR) {}
	return fd;
}

static void queue_unlock(int fd)
{
	if (fd >= 0) {
		flock(fd, LOCK_UN); /* now, not when a curl being started closes its copy */
		close(fd);
	}
	pthread_mutex_unlock(&g_queue_m);
}

static void queue_dir(const char *user, char *out, size_t cap)
{
	char u[200];
	rap_key(user, u, sizeof u);
	snprintf(out, cap, "%s/queue/%s", g_dir, u);
}

/* One entry's hash: "id|path|body|queued_ms". */
static int award_hash(const struct rap_award *a, char out[65])
{
	unsigned char d[32];
	const size_t cap = strlen(a->body) + 100;
	char *t = malloc(cap);
	if (!t) return -1;
	const int n = snprintf(t, cap, "%lld|%s|%s|%lld", a->id, AWARD_PATH, a->body, a->queued_ms);
	rap_sha256(t, (size_t)n, d);
	rap_hex(d, sizeof d, out);
	free(t);
	return 0;
}

static int award_write(const char *user, const struct rap_award *a)
{
	char dir[900], path[1000];
	const size_t cap = strlen(a->body) + strlen(a->agent) + 600;
	char *t = malloc(cap);
	if (!t) return -1;
	const int n = snprintf(t, cap, "id=%lld\ngame=%lld\nqueued_ms=%lld\ntries=%d\nagent=%s\nhash=%s\nprev=%s\nsig=%s\nbody=%s\n", a->id, a->game,
	                       a->queued_ms, a->tries, a->agent, a->hash, a->prev, a->sig, a->body);
	queue_dir(user, dir, sizeof dir);
	snprintf(path, sizeof path, "%s/%s", dir, a->file);
	const int rc = n < AWARD_MAX ? write_at(path, t, (size_t)n) : -1;
	free(t);
	return rc;
}

/* 0 with *a filled (its body malloc'd), 1 damaged, -1 out of memory or unreadable now. */
static int award_read(const char *dir, const char *file, struct rap_award *a)
{
	char path[1000], text[AWARD_MAX], v[32], want[65], sig[48];
	memset(a, 0, sizeof *a);
	snprintf(path, sizeof path, "%s/%s", dir, file);
	if (ss_read_small(path, text, sizeof text) < 0) return -1;
	snprintf(a->file, sizeof a->file, "%.31s", file);
	if (!(a->body = malloc(AWARD_MAX))) return -1;
	ss_kv(text, "id", v, sizeof v);
	a->id = atoll(v);
	ss_kv(text, "game", v, sizeof v);
	a->game = atoll(v);
	ss_kv(text, "queued_ms", v, sizeof v);
	a->queued_ms = atoll(v);
	ss_kv(text, "tries", v, sizeof v);
	a->tries = atoi(v);
	ss_kv(text, "agent", a->agent, sizeof a->agent);
	ss_kv(text, "hash", a->hash, sizeof a->hash);
	ss_kv(text, "prev", a->prev, sizeof a->prev);
	ss_kv(text, "sig", a->sig, sizeof a->sig);
	ss_kv(text, "body", a->body, AWARD_MAX);
	if (a->id > 0 && !award_hash(a, want) && !strcmp(want, a->hash) && !rap_sign(a->hash, a->prev, sig) && !strcmp(sig, a->sig)) return 0;
	free(a->body);
	a->body = NULL;
	return 1;
}

static int by_file(const void *a, const void *b) { return strcmp(((const struct rap_award *)a)->file, ((const struct rap_award *)b)->file); }

static int is_award(const char *name)
{
	const size_t n = strlen(name);
	return n == 14 && strspn(name, "0123456789") == 10 && !strcmp(name + 10, ".txt");
}

/* An entry out of the queue, kept beside its folder as <word>-<number>.txt. The numbers start again with every queue,
 * so a name already there gets -2, -3 ... : 0, or -1 with the entry where it was. */
static int set_aside(const char *path, const char *word, const char *file)
{
	char to[700];
	for (int i = 1; i < 1000; i++) {
		if (i == 1) snprintf(to, sizeof to, "%s/%s-%.10s.txt", g_dir, word, file);
		else snprintf(to, sizeof to, "%s/%s-%.10s-%d.txt", g_dir, word, file, i);
		if (access(to, F_OK)) return ss_rename_synced(path, to);
	}
	return -1;
}

/* The queue's folders gone when nothing waits in them. */
static void queue_tidy(char *dir)
{
	if (rmdir(dir)) return; /* others wait */
	*strrchr(dir, '/') = 0;
	rmdir(dir); /* another account's stay */
}

/* rap_queue_load, the lock held. */
static int load(const char *user, struct rap_award **out)
{
	char dir[900], path[1200];
	int n = 0, cap = 0;
	*out = NULL;
	queue_dir(user, dir, sizeof dir);
	DIR *d = opendir(dir);
	if (!d) return 0;
	for (struct dirent *e; (e = readdir(d)) != NULL;) {
		snprintf(path, sizeof path, "%.899s/%.255s", dir, e->d_name);
		if (!strncmp(e->d_name, ".pp-tmp-", 8)) unlink(path); /* a write a power cut ended: under the lock nobody is writing */
		if (!is_award(e->d_name)) continue;
		if (n == cap) {
			struct rap_award *more = realloc(*out, (size_t)(cap = cap ? cap * 2 : 16) * sizeof *more);
			if (!more) {
				closedir(d);
				rap_queue_free(*out, n);
				*out = NULL;
				return -1;
			}
			*out = more;
		}
		const int rc = award_read(dir, e->d_name, &(*out)[n]);
		if (rc == 0) n++;
		if (rc == 1) set_aside(path, "damaged", e->d_name);
	}
	closedir(d);
	if (n) qsort(*out, (size_t)n, sizeof **out, by_file);
	return n;
}

int rap_queue_load(const char *user, struct rap_award **out)
{
	const int lock = queue_lock();
	const int n = load(user, out);
	queue_unlock(lock);
	return n;
}

void rap_queue_free(struct rap_award *a, int n)
{
	for (int i = 0; i < n; i++) free(a[i].body);
	free(a);
}

int rap_queue_add(const char *user, long long id, long long game, const char *body, const char *agent, long long now_ms)
{
	struct rap_award *all, a;
	const int lock = queue_lock(); /* until it is written: nobody else takes its number */
	const int n = load(user, &all);
	if (n < 0) {
		queue_unlock(lock);
		return -1;
	}
	memset(&a, 0, sizeof a);
	snprintf(a.file, sizeof a.file, "%010lld.txt", n ? atoll(all[n - 1].file) + 1 : 1);
	snprintf(a.prev, sizeof a.prev, "%s", n ? all[n - 1].hash : RAP_GENESIS);
	rap_queue_free(all, n);
	a.id = id;
	a.game = game;
	a.queued_ms = now_ms;
	snprintf(a.agent, sizeof a.agent, "%.*s", (int)strcspn(agent, "\r\n"), agent);
	a.body = rap_form_set(body, "t", NULL);
	const int rc = a.body && !strpbrk(a.body, "\r\n") && !award_hash(&a, a.hash) && !rap_sign(a.hash, a.prev, a.sig) ? award_write(user, &a) : -1;
	queue_unlock(lock);
	free(a.body);
	return rc;
}

int rap_queue_retried(const char *user, const struct rap_award *a)
{
	const int lock = queue_lock();
	const int rc = award_write(user, a);
	queue_unlock(lock);
	return rc;
}

int rap_queue_refused(const char *user, const struct rap_award *a)
{
	char dir[900], path[1000];
	queue_dir(user, dir, sizeof dir);
	snprintf(path, sizeof path, "%s/%s", dir, a->file);
	const int lock = queue_lock();
	const int rc = set_aside(path, "refused", a->file);
	queue_tidy(dir);
	queue_unlock(lock);
	return rc;
}

void rap_queue_drop(const char *user, const struct rap_award *a)
{
	char dir[900], path[1000];
	queue_dir(user, dir, sizeof dir);
	snprintf(path, sizeof path, "%s/%s", dir, a->file);
	const int lock = queue_lock();
	unlink(path);
	queue_tidy(dir);
	queue_unlock(lock);
}

int rap_queue_any(const char *user)
{
	char dir[900];
	int any = 0;
	queue_dir(user, dir, sizeof dir);
	DIR *d = opendir(dir);
	if (!d) return 0;
	for (struct dirent *e; !any && (e = readdir(d)) != NULL;) any = is_award(e->d_name);
	closedir(d);
	return any;
}
