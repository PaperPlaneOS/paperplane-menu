/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the cell fonts' glyph files (cellfont.h). */
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "cellfont.h"
#include "pp.h"

const struct pp_font_info pp_font_infos[PP_FONT_COUNT] = {
	{ "classic", "Classic", NULL, 0 },
	{ "rounded", "Rounded", "rounded.bin", 0 },
	{ "recursive", "Recursive", "recursive.bin", 0 },
	/* The Ubuntu Font Licence's name for a modified (here: rasterised) version: the original's name with
	 * "derivative X" added (THIRD_PARTY.md). */
	{ "ubuntu", "Ubuntu", "ubuntu-mono-derivative-paperplane.bin", 0 },
	{ "departure", "Departure", "departure.bin", 1 },
};

static const struct { int w, h; } g_cells[PP_CELLFONT_CELLS] = { { 12, 24 }, { 16, 32 }, { 24, 48 }, { 32, 64 }, { 10, 20 }, { 20, 40 } };

static uint32_t le16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t le32(const uint8_t *p) { return le16(p) | le16(p + 2) << 16; }

int pp_cellfont_check(const uint8_t *d, size_t size)
{
	if (size < 64 || memcmp(d, "PPCELL2\0", 8) || le32(d + 8) != size || le32(d + 12) != PP_CELLFONT_CELLS) return -1;
	for (int i = 0; i < PP_CELLFONT_CELLS; i++) {
		const uint8_t *e = d + 16 + i * 8;
		const uint32_t w = le16(e), h = le16(e + 2), at = le32(e + 4);
		if ((int)w != g_cells[i].w || (int)h != g_cells[i].h || at < 64 || at > size ||
		    (size - at) / (w * h / 2) < PP_CELLFONT_GLYPHS)
			return -1;
	}
	return 0;
}

const uint8_t *pp_cellfont_find(const uint8_t *d, int w, int h)
{
	for (int i = 0; i < PP_CELLFONT_CELLS; i++)
		if (g_cells[i].w == w && g_cells[i].h == h) return d + le32(d + 20 + i * 8);
	return NULL;
}

/* Each font's mapped file: state 0 not tried, 1 mapped, -1 refused or missing. Mapped once, under g_lock; kept (a
 * font chosen again costs nothing). ahead: the cells whose glyphs were asked to be read ahead, a bit each (main
 * thread). */
static struct {
	int state;
	const uint8_t *data;
	unsigned ahead;
} g_files[PP_FONT_COUNT];
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

static uint64_t now_us(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

static void map_file(int font)
{
	char path[512];
	snprintf(path, sizeof path, "%s/%s", pp_env("PP_FONT_DIR", PP_FONT_DIR), pp_font_infos[font].file);
	const char *word = pp_font_infos[font].word;
	uint64_t t0 = now_us();
	struct stat st;
	void *m = MAP_FAILED;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd >= 0 && fstat(fd, &st) == 0 && st.st_size >= 64 && st.st_size < (4 << 20))
		m = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_SHARED, fd, 0);
	if (fd >= 0) close(fd);
	if (m == MAP_FAILED) {
		pp_log_event("font_file", "font=%s failed=unreadable", word);
		__atomic_store_n(&g_files[font].state, -1, __ATOMIC_RELEASE);
		return;
	}
	if (pp_cellfont_check(m, (size_t)st.st_size)) {
		munmap(m, (size_t)st.st_size);
		pp_log_event("font_file", "font=%s failed=refused", word);
		__atomic_store_n(&g_files[font].state, -1, __ATOMIC_RELEASE);
		return;
	}
	g_files[font].data = m;
	pp_log_event("font_file", "font=%s map=1 bytes=%zu us=%llu", word, (size_t)st.st_size,
	             (unsigned long long)(now_us() - t0));
	__atomic_store_n(&g_files[font].state, 1, __ATOMIC_RELEASE);
}

int pp_cellfont_open(int font)
{
	if (font <= PP_FONT_CLASSIC || font >= PP_FONT_COUNT) return -1;
	int state = __atomic_load_n(&g_files[font].state, __ATOMIC_ACQUIRE);
	if (!state) {
		pthread_mutex_lock(&g_lock);
		if (!__atomic_load_n(&g_files[font].state, __ATOMIC_ACQUIRE)) map_file(font);
		pthread_mutex_unlock(&g_lock);
		state = __atomic_load_n(&g_files[font].state, __ATOMIC_ACQUIRE);
	}
	return state > 0 ? 0 : -1;
}

const uint8_t *pp_cellfont_cell(int font, int w, int h)
{
	if (font <= PP_FONT_CLASSIC || font >= PP_FONT_COUNT || __atomic_load_n(&g_files[font].state, __ATOMIC_ACQUIRE) <= 0)
		return NULL;
	for (int i = 0; i < PP_CELLFONT_CELLS; i++) {
		if (g_cells[i].w != w || g_cells[i].h != h) continue;
		const uint8_t *g = pp_cellfont_find(g_files[font].data, w, h);
		if (!(g_files[font].ahead & (1u << i))) {
			/* The cell's glyphs read ahead in one go, not a page at a time as the first frame draws them. */
			const uintptr_t page = (uintptr_t)sysconf(_SC_PAGESIZE), a = (uintptr_t)g & ~(page - 1);
			madvise((void *)a, (uintptr_t)g + (size_t)PP_CELLFONT_GLYPHS * (size_t)(w * h / 2) - a, MADV_WILLNEED);
			g_files[font].ahead |= 1u << i;
		}
		return g;
	}
	return NULL;
}
