/* SPDX-License-Identifier: GPL-3.0-or-later */
/* pp-romm: a .local name's address (rm_mdns.h). */
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

#include "rm_mdns.h"

#define TRIES 3
#define WAIT_MS 700

int rm_mdns_query(const char *host, unsigned char *q, size_t cap)
{
	size_t n = 12;
	if (cap < 12 + strlen(host) + 6) return -1;
	memset(q, 0, 12);
	q[5] = 1; /* one question */
	for (const char *p = host; *p;) {
		size_t k = strcspn(p, ".");
		if (!k || k > 63) return -1;
		q[n++] = (unsigned char)k;
		memcpy(q + n, p, k);
		n += k;
		p += k + (p[k] == '.');
	}
	q[n++] = 0;
	q[n++] = 0;
	q[n++] = 1;    /* A */
	q[n++] = 0x80; /* the answer to this port alone */
	q[n++] = 1;    /* IN */
	return (int)n;
}

/* The name at *at as text; *at past it. 0, or -1. */
static int name_at(const unsigned char *a, size_t n, size_t *at, char *out, size_t cap)
{
	size_t p = *at, o = 0;
	int jumps = 0, moved = 0;
	for (;;) {
		if (p >= n) return -1;
		unsigned k = a[p];
		if ((k & 0xC0) == 0xC0) {
			if (p + 1 >= n || ++jumps > 16) return -1;
			if (!moved) *at = p + 2;
			moved = 1;
			p = (k & 0x3Fu) << 8 | a[p + 1];
			continue;
		}
		if (k & 0xC0) return -1;
		p++;
		if (!k) break;
		if (p + k > n || o + k + 2 > cap) return -1;
		if (o) out[o++] = '.';
		memcpy(out + o, a + p, k);
		o += k;
		p += k;
	}
	if (!moved) *at = p;
	out[o] = 0;
	return 0;
}

int rm_mdns_answer(const unsigned char *a, size_t n, const char *host, char *out, size_t cap)
{
	char name[260];
	size_t at = 12;
	if (n < 12 || !(a[2] & 0x80)) return -1;
	const int questions = a[4] << 8 | a[5];
	const int records = (a[6] << 8 | a[7]) + (a[8] << 8 | a[9]) + (a[10] << 8 | a[11]);
	for (int i = 0; i < questions; i++) {
		if (name_at(a, n, &at, name, sizeof name) || at + 4 > n) return -1;
		at += 4;
	}
	for (int i = 0; i < records; i++) {
		if (name_at(a, n, &at, name, sizeof name) || at + 10 > n) return -1;
		const int type = a[at] << 8 | a[at + 1], len = a[at + 8] << 8 | a[at + 9];
		at += 10;
		if (at + (size_t)len > n) return -1;
		if (type == 1 && len == 4 && !strcasecmp(name, host)) {
			snprintf(out, cap, "%u.%u.%u.%u", a[at], a[at + 1], a[at + 2], a[at + 3]);
			return 0;
		}
		at += (size_t)len;
	}
	return -1;
}

int rm_mdns(const char *host, char *out, size_t cap)
{
	unsigned char q[300], a[1600];
	struct sockaddr_in to = { .sin_family = AF_INET, .sin_port = htons(5353) };
	const char *group = "224.0.0.251";
	int n = rm_mdns_query(host, q, sizeof q), rc = -1;
	if (n < 0) return -1;
#ifdef PP_ROMM_TEST
	const char *port = getenv("PP_ROMM_TEST_MDNS"); /* the stand-in's port on this computer */
	if (!port || !*port) return -1;
	group = "127.0.0.1";
	to.sin_port = htons((unsigned short)atoi(port));
#endif
	inet_pton(AF_INET, group, &to.sin_addr);
	int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	if (fd < 0) return -1;
	for (int i = 0; i < TRIES && rc; i++) {
		if (sendto(fd, q, (size_t)n, 0, (struct sockaddr *)&to, sizeof to) != n) {
			usleep(WAIT_MS * 1000);
			continue;
		}
		struct pollfd p = { .fd = fd, .events = POLLIN };
		while (rc && poll(&p, 1, WAIT_MS) > 0) {
			ssize_t got = recv(fd, a, sizeof a, 0);
			if (got <= 0) break;
			rc = rm_mdns_answer(a, (size_t)got, host, out, cap);
		}
	}
	close(fd);
	return rc;
}
