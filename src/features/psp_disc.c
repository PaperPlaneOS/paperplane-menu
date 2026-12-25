/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: a PSP game's disc id (psp_disc.h). */
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "psp_disc.h"

/* stb_image for its inflate alone. */
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#endif
#define STBI_NO_JPEG
#define STBI_NO_PNG
#define STBI_NO_BMP
#define STBI_NO_PSD
#define STBI_NO_TGA
#define STBI_NO_GIF
#define STBI_NO_HDR
#define STBI_NO_PIC
#define STBI_NO_PNM
#define STBI_NO_LINEAR
#define STBI_NO_STDIO
#define STBI_NO_SIMD
#define STBI_NO_FAILURE_STRINGS
#define STBI_SUPPORT_ZLIB
#define STBI_ASSERT(x) ((void)0)
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#include "../../third_party/stb/stb_image.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#define SECTOR 2048u
#define SFO_MAX (4 * SECTOR)
#define DIR_SECTORS_MAX 16u
#define CSO_BLOCK_MAX 65536u

struct disc {
	int fd;
	int cso;
	uint32_t block; /* the .cso's */
	unsigned align;
};

static uint32_t le32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static unsigned le16(const uint8_t *p) { return p[0] | (unsigned)p[1] << 8; }

static int read_at(int fd, void *buf, size_t n, uint64_t at) { return pread(fd, buf, n, (off_t)at) == (ssize_t)n ? 0 : -1; }

static int cso_sector(const struct disc *d, uint32_t lba, uint8_t out[SECTOR])
{
	const uint64_t at = (uint64_t)lba * SECTOR;
	const uint64_t k = at / d->block;
	uint8_t idx[8];
	if (read_at(d->fd, idx, sizeof idx, 24 + k * 4) != 0) return -1;
	const uint32_t a = le32(idx), b = le32(idx + 4);
	const uint64_t from = (uint64_t)(a & 0x7fffffffu) << d->align, to = (uint64_t)(b & 0x7fffffffu) << d->align;
	const size_t in = (size_t)(at - k * d->block);
	if (a & 0x80000000u) return read_at(d->fd, out, SECTOR, from + in);
	if (to <= from || to - from > d->block + 4096u) return -1;
	const int n = (int)(to - from);
	char *packed = malloc((size_t)n), *raw = malloc(d->block);
	int rc = -1;
	if (packed && raw && read_at(d->fd, packed, (size_t)n, from) == 0 &&
	    stbi_zlib_decode_noheader_buffer(raw, (int)d->block, packed, n) >= (int)(in + SECTOR)) {
		memcpy(out, raw + in, SECTOR);
		rc = 0;
	}
	free(packed);
	free(raw);
	return rc;
}

static int sector(const struct disc *d, uint32_t lba, uint8_t out[SECTOR])
{
	return d->cso ? cso_sector(d, lba, out) : read_at(d->fd, out, SECTOR, (uint64_t)lba * SECTOR);
}

/* name in the ISO 9660 folder at lba, len bytes long: its own place and length. 0 or -1. */
static int find(const struct disc *d, uint32_t lba, uint32_t len, const char *name, uint32_t *at, uint32_t *size)
{
	uint8_t s[SECTOR];
	const size_t nl = strlen(name);
	for (uint32_t i = 0; i < DIR_SECTORS_MAX && i * SECTOR < len; i++) {
		if (sector(d, lba + i, s) != 0) return -1;
		for (size_t o = 0; o + 33 < SECTOR && s[o]; o += s[o]) {
			const size_t fl = s[o + 32];
			if (s[o] < 34 || o + 33 + fl > SECTOR) break;
			if (fl < nl || strncasecmp((const char *)s + o + 33, name, nl) || (fl > nl && s[o + 33 + nl] != ';')) continue;
			*at = le32(s + o + 2);
			*size = le32(s + o + 10);
			return 0;
		}
	}
	return -1;
}

static int sfo_id(const uint8_t *p, size_t n, char id[PP_PSP_DISC_LEN])
{
	if (n < 20 || memcmp(p, "\0PSF", 4)) return -1;
	const uint32_t keys = le32(p + 8), data = le32(p + 12), count = le32(p + 16);
	for (uint32_t i = 0; i < count && 20 + ((size_t)i + 1) * 16 <= n; i++) {
		const uint8_t *e = p + 20 + (size_t)i * 16;
		const uint64_t k = (uint64_t)keys + le16(e), v = (uint64_t)data + le32(e + 12);
		if (k + 8 > n || memcmp(p + k, "DISC_ID", 8)) continue;
		if (le32(e + 4) < PP_PSP_DISC_LEN - 1 || v + PP_PSP_DISC_LEN - 1 > n) return -1;
		for (int c = 0; c < PP_PSP_DISC_LEN - 1; c++) {
			const uint8_t ch = p[v + (uint64_t)c];
			if (c < 4 ? ch < 'A' || ch > 'Z' : ch < '0' || ch > '9') return -1;
			id[c] = (char)ch;
		}
		id[PP_PSP_DISC_LEN - 1] = 0;
		return 0;
	}
	return -1;
}

static int read_id(int fd, char id[PP_PSP_DISC_LEN])
{
	uint8_t h[40], sfo[SFO_MAX];
	struct disc d = { .fd = fd };
	uint32_t at, len;
	memset(sfo, 0, sizeof sfo);
	if (read_at(fd, h, sizeof h, 0) != 0) return -1;
	if (!memcmp(h, "\0PBP", 4)) {
		at = le32(h + 8);
		const uint32_t end = le32(h + 12);
		len = end > at && end - at < SFO_MAX ? end - at : 0;
		return len && read_at(fd, sfo, len, at) == 0 ? sfo_id(sfo, len, id) : -1;
	}
	if (!memcmp(h, "CISO", 4)) {
		d.cso = 1;
		d.block = le32(h + 16);
		d.align = h[21];
		if (h[20] > 1 || d.block < SECTOR || d.block > CSO_BLOCK_MAX || d.block % SECTOR || d.align > 16) return -1;
	}
	if (sector(&d, 16, sfo) != 0 || memcmp(sfo, "\1CD001", 6)) return -1;
	if (find(&d, le32(sfo + 156 + 2), le32(sfo + 156 + 10), "PSP_GAME", &at, &len) != 0 ||
	    find(&d, at, len, "PARAM.SFO", &at, &len) != 0)
		return -1;
	if (len > SFO_MAX) len = SFO_MAX;
	for (uint32_t i = 0; i * SECTOR < len; i++)
		if (sector(&d, at + i, sfo + i * SECTOR) != 0) return -1;
	return sfo_id(sfo, len, id);
}

int pp_psp_disc_id(const char *path, char id[PP_PSP_DISC_LEN])
{
	id[0] = 0;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	const int rc = read_id(fd, id);
	close(fd);
	if (rc != 0) id[0] = 0;
	return rc;
}
