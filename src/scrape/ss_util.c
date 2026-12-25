/* SPDX-License-Identifier: GPL-3.0-or-later */
/* pp-scrape: files, time and text helpers (ss_util.h). */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "ss_util.h"

uint64_t ss_now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

void ss_tmp_name(const char *dir, char *out, size_t cap)
{
	static const char hex[] = "0123456789abcdef";
	char tail[9];
	unsigned char r[4] = { 0 };
	int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
	if (fd >= 0) {
		if (read(fd, r, sizeof r) != (ssize_t)sizeof r) memset(r, 0, sizeof r);
		close(fd);
	}
	uint64_t mix = ss_now_ms() ^ ((uint64_t)getpid() << 20);
	for (int i = 0; i < 8; i++) tail[i] = hex[((r[i / 2] >> (i % 2 ? 0 : 4)) ^ (unsigned)(mix >> (i * 4))) & 15];
	tail[8] = 0;
	snprintf(out, cap, "%s/.pp-tmp-%s", dir, tail);
}

static void sync_dir_of(const char *path)
{
	char dir[1200];
	snprintf(dir, sizeof dir, "%s", path);
	char *s = strrchr(dir, '/');
	if (!s) return;
	*s = 0;
	int fd = open(dir[0] ? dir : "/", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (fd >= 0) {
		fsync(fd);
		close(fd);
	}
}

int ss_rename_synced(const char *from, const char *to)
{
	int fd = open(from, O_RDONLY | O_CLOEXEC);
	if (fd >= 0) {
		fsync(fd);
		close(fd);
	}
	if (rename(from, to)) return -1;
	/* vfat: the new entry's cluster and size are written with the inode, not with the rename */
	fd = open(to, O_RDONLY | O_CLOEXEC);
	if (fd >= 0) {
		fsync(fd);
		close(fd);
	}
	sync_dir_of(to);
	return 0;
}

int ss_write_file(const char *path, const void *data, size_t len)
{
	char dir[1200], tmp[1300];
	snprintf(dir, sizeof dir, "%s", path);
	char *s = strrchr(dir, '/');
	if (s) *s = 0;
	else snprintf(dir, sizeof dir, ".");
	ss_tmp_name(dir, tmp, sizeof tmp);
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0) return -1;
	const char *p = data;
	size_t done = 0;
	while (done < len) {
		ssize_t w = write(fd, p + done, len - done);
		if (w < 0 && errno == EINTR) continue;
		if (w <= 0) break;
		done += (size_t)w;
	}
	int ok = done == len && fsync(fd) == 0;
	if (close(fd)) ok = 0;
	if (!ok || ss_rename_synced(tmp, path)) {
		unlink(tmp);
		return -1;
	}
	return 0;
}

long ss_read_small(const char *path, char *buf, size_t cap)
{
	if (!cap) return -1;
	buf[0] = 0;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	size_t got = 0;
	while (got + 1 < cap) {
		ssize_t r = read(fd, buf + got, cap - 1 - got);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) break;
		got += (size_t)r;
	}
	close(fd);
	buf[got] = 0;
	return (long)got;
}

char *ss_read_file(const char *path, size_t max, size_t *len)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return NULL;
	struct stat st;
	if (fstat(fd, &st) || !S_ISREG(st.st_mode) || (uint64_t)st.st_size > max) {
		close(fd);
		return NULL;
	}
	size_t n = (size_t)st.st_size, got = 0;
	char *b = malloc(n + 1);
	while (b && got < n) {
		ssize_t r = read(fd, b + got, n - got);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) break;
		got += (size_t)r;
	}
	close(fd);
	if (!b || got != n) {
		free(b);
		return NULL;
	}
	b[n] = 0;
	*len = n;
	return b;
}

int ss_mkdirs(const char *path)
{
	char p[1200];
	snprintf(p, sizeof p, "%s", path);
	for (char *s = p + 1; *s; s++) {
		if (*s != '/') continue;
		*s = 0;
		if (mkdir(p, 0755) && errno != EEXIST) return -1;
		*s = '/';
	}
	return mkdir(p, 0755) && errno != EEXIST ? -1 : 0;
}

int ss_kv(const char *text, const char *key, char *out, size_t cap)
{
	size_t k = strlen(key);
	if (cap) out[0] = 0;
	for (const char *l = text; l && *l; l = strchr(l, '\n'), l = l ? l + 1 : NULL) {
		if (strncmp(l, key, k) || l[k] != '=') continue;
		const char *v = l + k + 1;
		size_t n = strcspn(v, "\r\n");
		if (n >= cap) n = cap - 1;
		memcpy(out, v, n);
		out[n] = 0;
		return 1;
	}
	return 0;
}

void ss_urlenc(const char *s, char *out, size_t cap)
{
	static const char hex[] = "0123456789ABCDEF";
	size_t o = 0;
	for (; *s && o + 4 < cap; s++) {
		unsigned char c = (unsigned char)*s;
		if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' ||
		    c == '~') {
			out[o++] = (char)c;
		} else {
			out[o++] = '%';
			out[o++] = hex[c >> 4];
			out[o++] = hex[c & 15];
		}
	}
	out[o] = 0;
}

static int is_hex(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }

int ss_url_clean(const char *url, char *out, size_t cap)
{
	static const char hex[] = "0123456789ABCDEF";
	size_t o = 0;
	for (const char *s = url; *s; s++) {
		unsigned char c = (unsigned char)*s;
		if (o + 4 > cap) {
			out[0] = 0;
			return -1;
		}
		if (c <= ' ' || c >= 0x7f || strchr("\"<>[\\]^`{|}", c) || (c == '%' && !(is_hex(s[1]) && is_hex(s[2])))) {
			out[o++] = '%';
			out[o++] = hex[c >> 4];
			out[o++] = hex[c & 15];
		} else {
			out[o++] = (char)c;
		}
	}
	out[o] = 0;
	return 0;
}
