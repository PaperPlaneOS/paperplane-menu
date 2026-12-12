/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: a theme's pack (themepack.h). */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "themepack.h"

static uint32_t le32(const uint8_t *b) { return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24; }

static int name_char(uint8_t c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.' || c == '/';
}

int tp_index(struct tp_pack *p, const uint8_t *head, size_t len, uint64_t file_size, char *why, size_t whylen)
{
#define FAIL(...) do { snprintf(why, whylen, __VA_ARGS__); goto fail; } while (0)
	p->n = 0;
	p->size = 0;
	if (len < TP_HEAD || file_size < TP_HEAD) FAIL("cut short");
	if (memcmp(head, TP_MAGIC, 8)) FAIL("not a pack of this menu");
	const uint32_t n = le32(head + 8), size = le32(head + 12);
	if (n < 1 || n > TP_MAX_ITEMS) FAIL("%u items", (unsigned)n);
	if (size != file_size) FAIL("%llu bytes, not %u", (unsigned long long)file_size, (unsigned)size);
	const uint64_t index_end = TP_HEAD + (uint64_t)TP_ENTRY * n;
	if (index_end > file_size || index_end > len) FAIL("cut short");
	uint64_t at = index_end;
	for (uint32_t i = 0; i < n; i++) {
		const uint8_t *e = head + TP_HEAD + (size_t)TP_ENTRY * i;
		size_t k = 0;
		while (k < TP_NAME && e[k]) {
			if (!name_char(e[k])) FAIL("item %u: a bad name", (unsigned)i);
			k++;
		}
		if (k == 0 || k == TP_NAME) FAIL("item %u: a bad name", (unsigned)i);
		for (size_t z = k; z < TP_NAME; z++)
			if (e[z]) FAIL("item %u: a bad name", (unsigned)i);
		struct tp_item *it = &p->item[i];
		memcpy(it->name, e, TP_NAME);
		it->off = le32(e + TP_NAME);
		it->len = le32(e + TP_NAME + 4);
		if (it->off != at || it->len < 1 || it->len > TP_MAX_ITEM || at + it->len > file_size)
			FAIL("item %u: out of place", (unsigned)i);
		at += it->len;
		for (uint32_t j = 0; j < i; j++)
			if (!strcmp(p->item[j].name, it->name)) FAIL("item %u: twice", (unsigned)i);
	}
	if (at != file_size) FAIL("bytes after the items");
	p->n = (int)n;
	p->size = size;
	return 0;
fail:
	p->n = 0;
	p->size = 0;
	return -1;
#undef FAIL
}

int tp_open(struct tp_pack *p, const char *path, char *why, size_t whylen)
{
	enum { HEAD_MAX = TP_HEAD + TP_ENTRY * TP_MAX_ITEMS };
	uint8_t *head = NULL;
	struct stat st;
	p->n = 0;
	p->fd = open(path, O_RDONLY | O_CLOEXEC);
	if (p->fd < 0) {
		snprintf(why, whylen, "cannot open");
		return -1;
	}
	if (fstat(p->fd, &st) || !S_ISREG(st.st_mode) || st.st_size < 0 || !(head = malloc(HEAD_MAX))) {
		snprintf(why, whylen, "cannot read");
		goto fail;
	}
	/* The header and the index in one read: the most an index can be, or the whole file when smaller. */
	size_t want = (uint64_t)st.st_size < HEAD_MAX ? (size_t)st.st_size : HEAD_MAX, got = 0;
	while (got < want) {
		ssize_t r = pread(p->fd, head + got, want - got, (off_t)got);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) break;
		got += (size_t)r;
	}
	if (got < want) {
		snprintf(why, whylen, "cannot read");
		goto fail;
	}
	if (tp_index(p, head, got, (uint64_t)st.st_size, why, whylen) == 0) {
		free(head);
		return 0;
	}
fail:
	free(head);
	tp_close(p);
	return -1;
}

const struct tp_item *tp_find(const struct tp_pack *p, const char *name)
{
	for (int i = 0; i < p->n; i++)
		if (!strcmp(p->item[i].name, name)) return &p->item[i];
	return NULL;
}

uint8_t *tp_read(const struct tp_pack *p, const struct tp_item *it)
{
	if (p->fd < 0 || !it) return NULL;
	uint8_t *b = malloc(it->len);
	size_t got = 0;
	while (b && got < it->len) {
		ssize_t r = pread(p->fd, b + got, it->len - got, (off_t)it->off + (off_t)got);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) break;
		got += (size_t)r;
	}
	if (got == it->len) return b;
	free(b);
	return NULL;
}

void tp_close(struct tp_pack *p)
{
	if (p->fd >= 0) close(p->fd);
	p->fd = -1;
	p->n = 0;
}
