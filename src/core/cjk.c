/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: glyphs for wide (CJK) characters (cjk.h). */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "cjk.h"
#include "cjk_builtin.h"
#include "pp.h"

int pp_cp_wide(uint32_t cp)
{
	if (cp < 0x1100) return 0;
	return cp <= 0x115F || (cp >= 0x2E80 && cp <= 0x303E) || (cp >= 0x3041 && cp <= 0x33FF) ||
	       (cp >= 0x3400 && cp <= 0x4DBF) || (cp >= 0x4E00 && cp <= 0x9FFF) || (cp >= 0xA000 && cp <= 0xA4CF) ||
	       (cp >= 0xAC00 && cp <= 0xD7A3) || (cp >= 0xF900 && cp <= 0xFAFF) || (cp >= 0xFE30 && cp <= 0xFE4F) ||
	       (cp >= 0xFF01 && cp <= 0xFF60) || (cp >= 0xFFE0 && cp <= 0xFFE6) || (cp >= 0x20000 && cp <= 0x3FFFD);
}

static uint32_t le16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t le32(const uint8_t *p) { return le16(p) | le16(p + 2) << 16; }

int pp_cjk_check(const uint8_t *d, size_t size)
{
	if (size < 32 || memcmp(d, "PPCJK2\0\0", 8)) return -1;
	uint32_t n = le32(d + 8), at = le32(d + 12);
	if (n < 1 || n > 0xFFFF || le32(d + 16) != size || at < 32 + 4 * n || at % 4096 || at > size ||
	    (size - at) / PP_CJK_REC < n)
		return -1;
	return 0;
}

/* The record of cp, each page read from marked in pages (when not NULL). */
static const uint8_t *find(const uint8_t *d, uint32_t cp, uint8_t *pages)
{
	if (cp > 0xFFFF) return NULL;
	uint32_t lo = 0, hi = le32(d + 8), n = hi;
	while (lo < hi) {
		uint32_t mid = lo + (hi - lo) / 2;
		const uint8_t *e = d + 32 + (size_t)mid * 4;
		if (pages) __atomic_fetch_or(&pages[(32 + mid * 4) >> 15], (uint8_t)(1u << (((32 + mid * 4) >> 12) & 7)), __ATOMIC_RELAXED);
		uint32_t c = le16(e);
		if (c < cp) { lo = mid + 1; continue; }
		if (c > cp) { hi = mid; continue; }
		uint32_t rec = le16(e + 2);
		if (rec >= n) return NULL;
		size_t off = le32(d + 12) + (size_t)rec * PP_CJK_REC;
		if (pages)
			for (size_t p = off >> 12; p <= (off + PP_CJK_REC - 1) >> 12; p++)
				__atomic_fetch_or(&pages[p >> 3], (uint8_t)(1u << (p & 7)), __ATOMIC_RELAXED);
		return d + off;
	}
	return NULL;
}

const uint8_t *pp_cjk_find(const uint8_t *d, uint32_t cp) { return find(d, cp, NULL); }

/* The mapped file: g_state 0 not tried, 1 mapped, -1 refused or missing. Mapped once, under g_lock; kept. */
static int g_state;
static const uint8_t *g_data;
static uint8_t *g_pages;
static size_t g_size;
static uint64_t g_map_us;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

static uint64_t now_us(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

static void map_file(void)
{
	const char *path = pp_env("PP_CJK_FONT", PP_CJK_FONT);
	uint64_t t0 = now_us();
	struct stat st;
	void *m = MAP_FAILED;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd >= 0 && fstat(fd, &st) == 0 && st.st_size >= 32 && st.st_size < (64 << 20))
		m = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_SHARED, fd, 0);
	if (fd >= 0) close(fd);
	if (m == MAP_FAILED) {
		pp_log_event("cjk_font", "failed=unreadable");
		__atomic_store_n(&g_state, -1, __ATOMIC_RELEASE);
		return;
	}
	if (pp_cjk_check(m, (size_t)st.st_size) || !(g_pages = calloc(((size_t)st.st_size >> 15) + 1, 1))) {
		munmap(m, (size_t)st.st_size);
		pp_log_event("cjk_font", "failed=refused");
		__atomic_store_n(&g_state, -1, __ATOMIC_RELEASE);
		return;
	}
	g_data = m;
	g_size = (size_t)st.st_size;
	g_map_us = now_us() - t0;
	pp_log_event("cjk_font", "map=1 bytes=%zu glyphs=%u us=%llu", g_size, (unsigned)le32(g_data + 8),
	             (unsigned long long)g_map_us);
	__atomic_store_n(&g_state, 1, __ATOMIC_RELEASE);
}

const uint8_t *pp_cjk_glyph(uint32_t cp)
{
	for (int i = 0; i < PP_CJK_BUILTIN; i++)
		if (pp_cjk_builtin_cp[i] == cp) return pp_cjk_builtin[i];
	int state = __atomic_load_n(&g_state, __ATOMIC_ACQUIRE);
	if (!state) {
		pthread_mutex_lock(&g_lock);
		if (!__atomic_load_n(&g_state, __ATOMIC_ACQUIRE)) map_file();
		pthread_mutex_unlock(&g_lock);
		state = __atomic_load_n(&g_state, __ATOMIC_ACQUIRE);
	}
	return state > 0 ? find(g_data, cp, g_pages) : NULL;
}

void pp_cjk_stats(struct pp_cjk_stats *out)
{
	memset(out, 0, sizeof *out);
	out->state = __atomic_load_n(&g_state, __ATOMIC_ACQUIRE);
	if (out->state <= 0) return;
	out->glyphs = le32(g_data + 8);
	out->map_us = g_map_us;
	for (size_t i = 0; i <= g_size >> 15; i++) out->pages += (unsigned)__builtin_popcount(__atomic_load_n(&g_pages[i], __ATOMIC_RELAXED));
}
