/* SPDX-License-Identifier: GPL-3.0-or-later */
/* pp-scrape: what identifies a game file to ScreenScraper (ss_ident.h). */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#if defined(__ARM_FEATURE_CRC32)
#include <arm_acle.h>
#endif

#include "ss_ident.h"

/* ScreenScraper's system IDs (its systemesListe.php; the same numbers as ES-DE's and Batocera's tables), per Roms
 * folder, and the extensions that are another system's. */
static const struct { const char *folder; int id; const char *ext[6]; int ext_id[6]; } g_sys[] = {
	{ "GBA", 12, { 0 }, { 0 } },
	{ "GBC", 10, { "gb" }, { 9 } },
	{ "GB", 9, { "gbc" }, { 10 } },
	{ "SGB", 127, { "gb", "gbc" }, { 9, 10 } },
	{ "NES", 3, { "fds" }, { 106 } },
	{ "SNES", 4, { "bs" }, { 107 } },
	{ "N64", 14, { 0 }, { 0 } },
	{ "MD", 1, { 0 }, { 0 } },
	{ "SMS", 2, { 0 }, { 0 } },
	{ "GG", 21, { 0 }, { 0 } },
	{ "SG1000", 109, { 0 }, { 0 } },
	{ "SEGACD", 20, { 0 }, { 0 } },
	{ "32X", 19, { 0 }, { 0 } },
	{ "DC", 23, { 0 }, { 0 } },
	{ "PS", 57, { 0 }, { 0 } },
	{ "PSP", 61, { 0 }, { 0 } },
	{ "PCE", 31, { "cue", "ccd", "chd", "toc", "m3u" }, { 114, 114, 114, 114, 114 } },
	{ "ARCADE", SS_ID_ARCADE, { 0 }, { 0 } },
	{ "NEOGEO", 142, { 0 }, { 0 } },
	{ "NGP", 25, { 0 }, { 0 } },
	{ "NGPC", 82, { "ngp" }, { 25 } },
	{ "WSC", 46, { "ws" }, { 45 } },
	{ "WS", 45, { 0 }, { 0 } },
	{ "SUPA", 207, { 0 }, { 0 } },
	{ "A2600", 26, { 0 }, { 0 } },
	{ "LYNX", 28, { 0 }, { 0 } },
	{ "PKM", 211, { 0 }, { 0 } },
	{ "PICO8", 234, { 0 }, { 0 } },
};

static const char *ext_of(const char *file)
{
	const char *dot = strrchr(file, '.');
	return dot && dot != file ? dot + 1 : "";
}

int ss_system_id(const char *folder, const char *file)
{
	const char *ext = ext_of(file);
	for (size_t i = 0; i < sizeof g_sys / sizeof g_sys[0]; i++) {
		if (strcasecmp(folder, g_sys[i].folder)) continue;
		for (int k = 0; k < 6 && g_sys[i].ext[k]; k++)
			if (!strcasecmp(ext, g_sys[i].ext[k])) return g_sys[i].ext_id[k];
		return g_sys[i].id;
	}
	return 0;
}

int ss_is_disc(const char *file)
{
	static const char *const disc[] = { "chd", "cue", "iso", "cso", "pbp", "gdi", "cdi", "m3u", "img", "mdf", "toc",
	                                    "cbn", "ccd", NULL };
	const char *ext = ext_of(file);
	for (int i = 0; disc[i]; i++)
		if (!strcasecmp(ext, disc[i])) return 1;
	return 0;
}

/* ---- CRC-32 ---- */

#if !defined(__ARM_FEATURE_CRC32)
static uint32_t g_tab[256];
static void crc_table(void)
{
	if (g_tab[1]) return;
	for (uint32_t i = 0; i < 256; i++) {
		uint32_t c = i;
		for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
		g_tab[i] = c;
	}
}
#endif

uint32_t ss_crc32(uint32_t crc, const void *buf, size_t len)
{
	const unsigned char *p = buf;
	crc = ~crc;
#if defined(__ARM_FEATURE_CRC32)
	/* The A35's and A53's CRC32 instructions: the file's read costs more than this. */
	while (len >= 8) {
		uint64_t v;
		memcpy(&v, p, 8);
		crc = __crc32d(crc, v);
		p += 8;
		len -= 8;
	}
	while (len--) crc = __crc32b(crc, *p++);
#else
	crc_table();
	while (len--) crc = g_tab[(crc ^ *p++) & 0xFF] ^ (crc >> 8);
#endif
	return ~crc;
}

/* ---- zip ---- */

static uint32_t le16(const unsigned char *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t le32(const unsigned char *p) { return le16(p) | le16(p + 2) << 16; }

/* The central directory's place from the end record in the file's last bytes: 0, -1 (none, or ZIP64). */
static int zip_end(const unsigned char *tail, size_t n, uint64_t file_size, uint64_t *cd_off, uint64_t *cd_size,
                   unsigned *entries)
{
	if (n < 22) return -1;
	for (size_t i = n - 22 + 1; i-- > 0;) {
		const unsigned char *e = tail + i;
		if (le32(e) != 0x06054b50u) continue;
		if (i + 22 + le16(e + 20) != n) continue; /* the comment must end the file */
		*entries = le16(e + 10);
		*cd_size = le32(e + 12);
		*cd_off = le32(e + 16);
		if (*cd_off == 0xFFFFFFFFu || *cd_size == 0xFFFFFFFFu || *entries == 0xFFFFu) return -1;
		if (*cd_off + *cd_size > file_size) return -1;
		return 0;
	}
	return -1;
}

int ss_zip_largest(const unsigned char *tail, size_t tail_len, uint64_t file_size, char *name, size_t name_cap,
                   uint64_t *size, uint32_t *crc)
{
	uint64_t cd_off, cd_size;
	unsigned entries;
	if (tail_len > file_size || zip_end(tail, tail_len, file_size, &cd_off, &cd_size, &entries)) return -1;
	uint64_t tail_off = file_size - tail_len;
	if (cd_off < tail_off) return -2; /* the directory starts before these bytes */
	const unsigned char *p = tail + (cd_off - tail_off), *end = p + cd_size;
	if (end > tail + tail_len) return -1;
	int found = 0;
	for (unsigned i = 0; i < entries; i++) {
		if (end - p < 46 || le32(p) != 0x02014b50u) return -1;
		uint32_t nlen = le16(p + 28), xlen = le16(p + 30), clen = le16(p + 32);
		if ((uint64_t)(end - p) < 46ull + nlen + xlen + clen) return -1;
		uint64_t us = le32(p + 24);
		const char *nm = (const char *)p + 46;
		int dir = nlen > 0 && nm[nlen - 1] == '/';
		if (!dir && nlen > 0 && (!found || us > *size)) {
			/* the member's own name, without the folders inside the archive */
			const char *base = nm;
			for (uint32_t k = 0; k < nlen; k++)
				if (nm[k] == '/' || nm[k] == '\\') base = nm + k + 1;
			size_t bl = (size_t)(nm + nlen - base);
			if (bl > 0 && bl < name_cap) {
				memcpy(name, base, bl);
				name[bl] = 0;
				*size = us;
				*crc = le32(p + 16);
				found = 1;
			}
		}
		p += 46 + nlen + xlen + clen;
	}
	return found ? 0 : -1;
}

/* ---- reading a file ---- */

static int read_all(int fd, void *buf, size_t n, uint64_t off)
{
	size_t got = 0;
	while (got < n) {
		ssize_t r = pread(fd, (char *)buf + got, n - got, (off_t)(off + got));
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) return -1;
		got += (size_t)r;
	}
	return 0;
}

static int crc_file(int fd, uint64_t size, uint32_t *crc, int (*stop)(void))
{
	enum { CHUNK = 1 << 20 };
	unsigned char *b = malloc(CHUNK);
	if (!b) return -1;
	uint32_t c = 0;
	for (uint64_t off = 0; off < size;) {
		size_t n = size - off < CHUNK ? (size_t)(size - off) : CHUNK;
		if ((stop && stop()) || read_all(fd, b, n, off)) {
			free(b);
			return -1;
		}
		c = ss_crc32(c, b, n);
		off += n;
	}
	free(b);
	*crc = c;
	return 0;
}

/* The first line of a .m3u that names a file, or of a .cue the largest FILE's name: into out. 0, or -1. */
static int first_listed(const char *path, int cue, char *out, size_t cap, const char *dir, uint64_t *largest)
{
	FILE *f = fopen(path, "r");
	if (!f) return -1;
	char line[600];
	int got = -1;
	*largest = 0;
	while (fgets(line, sizeof line, f)) {
		line[strcspn(line, "\r\n")] = 0;
		char *s = line;
		while (*s == ' ' || *s == '\t') s++;
		char nm[SS_NAME_MAX];
		if (cue) {
			if (strncasecmp(s, "FILE", 4) || (s[4] != ' ' && s[4] != '\t')) continue;
			s += 5;
			while (*s == ' ' || *s == '\t') s++;
			char *e;
			if (*s == '"') {
				s++;
				e = strchr(s, '"');
			} else {
				e = s + strcspn(s, " \t");
			}
			if (!e || e == s || (size_t)(e - s) >= sizeof nm) continue;
			memcpy(nm, s, (size_t)(e - s));
			nm[e - s] = 0;
		} else {
			if (!*s || *s == '#' || strlen(s) >= sizeof nm) continue;
			snprintf(nm, sizeof nm, "%s", s);
		}
		if (strstr(nm, "..") || nm[0] == '/') continue;
		char p[1200];
		struct stat st;
		snprintf(p, sizeof p, "%s/%s", dir, nm);
		if (stat(p, &st) || !S_ISREG(st.st_mode)) continue;
		if (!cue) { /* a playlist: its first disc */
			snprintf(out, cap, "%s", p);
			got = 0;
			break;
		}
		if (got < 0 || (uint64_t)st.st_size > *largest) {
			*largest = (uint64_t)st.st_size;
			got = 0;
		}
	}
	fclose(f);
	return got;
}

int ss_zip_self_crc(const char *path, struct ss_ident *id, int (*stop)(void))
{
	if (id->has_zip_crc) return 0;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	int r = crc_file(fd, id->zip_size, &id->zip_crc, stop);
	close(fd);
	id->has_zip_crc = r == 0;
	return r;
}

int ss_ident_set(const char *path, const char *set, struct ss_ident *out)
{
	struct stat st;
	memset(out, 0, sizeof *out);
	if (stat(path, &st) || !S_ISREG(st.st_mode)) return -1;
	snprintf(out->romnom, sizeof out->romnom, "%s.zip", set);
	out->set = 1;
	out->size = (uint64_t)st.st_size;
	return 0;
}

int ss_ident_file(const char *path, const char *name, struct ss_ident *out, int (*stop)(void))
{
	memset(out, 0, sizeof *out);
	char dir[1024], first[1200];
	snprintf(dir, sizeof dir, "%s", path);
	char *slash = strrchr(dir, '/');
	if (slash) *slash = 0;
	else snprintf(dir, sizeof dir, ".");
	const char *ext = ext_of(name);
	uint64_t largest;
	/* A playlist: its first disc stands for it. */
	if (!strcasecmp(ext, "m3u") && !first_listed(path, 0, first, sizeof first, dir, &largest)) {
		const char *b = strrchr(first, '/');
		return ss_ident_file(first, b ? b + 1 : first, out, stop);
	}
	struct stat st;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	if (fstat(fd, &st) || !S_ISREG(st.st_mode)) {
		close(fd);
		return -1;
	}
	snprintf(out->romnom, sizeof out->romnom, "%s", name);
	out->size = (uint64_t)st.st_size;
	if (!strcasecmp(ext, "cue")) { /* the cue's name with its largest track's size */
		if (!first_listed(path, 1, first, sizeof first, dir, &largest)) out->size = largest;
		close(fd);
		return 0;
	}
	if (ss_is_disc(name) || out->size > SS_CRC_MAX) {
		close(fd);
		return 0;
	}
	if (!strcasecmp(ext, "zip")) {
		out->zip = 1;
		snprintf(out->zip_name, sizeof out->zip_name, "%s", name);
		out->zip_size = out->size;
		size_t want = out->size < 65557 ? (size_t)out->size : 65557; /* the end record and the longest comment */
		for (int round = 0; round < 2; round++) {
			unsigned char *t = malloc(want ? want : 1);
			if (!t) break;
			uint64_t usz;
			uint32_t ucrc;
			char nm[SS_NAME_MAX];
			int r = read_all(fd, t, want, out->size - want) ? -1
			        : ss_zip_largest(t, want, out->size, nm, sizeof nm, &usz, &ucrc);
			if (r == -2 && round == 0) {
				/* the directory is longer: read from its start (at most 4 MiB) */
				uint64_t cd_off, cd_size;
				unsigned entries;
				if (!zip_end(t, want, out->size, &cd_off, &cd_size, &entries) && out->size - cd_off <= (4u << 20)) {
					want = (size_t)(out->size - cd_off);
					free(t);
					continue;
				}
			}
			free(t);
			if (r == 0) {
				snprintf(out->romnom, sizeof out->romnom, "%s", nm);
				out->size = usz;
				out->crc = ucrc;
				out->has_crc = 1;
			}
			break;
		}
		if (!out->has_crc) { /* no member found: the archive itself is the only identity */
			snprintf(out->romnom, sizeof out->romnom, "%s", name);
			out->size = out->zip_size;
			out->zip = 0;
			int r = crc_file(fd, out->size, &out->crc, stop);
			out->has_crc = r == 0;
		}
		close(fd);
		return stop && stop() ? -1 : 0;
	}
	int r = crc_file(fd, out->size, &out->crc, stop);
	close(fd);
	if (r == 0) out->has_crc = 1;
	return stop && stop() ? -1 : 0;
}

/* ---- names ---- */

void ss_search_name(const char *file, char *out, size_t cap)
{
	size_t n = 0;
	const char *ext = strrchr(file, '.');
	const char *end = ext && ext != file ? ext : file + strlen(file);
	int depth = 0, space = 0;
	for (const char *s = file; s < end && n + 1 < cap; s++) {
		if (*s == '(' || *s == '[') { depth++; continue; }
		if ((*s == ')' || *s == ']') && depth) { depth--; continue; }
		if (depth) continue;
		if (*s == ' ' || *s == '_') { space = n > 0; continue; }
		if (space && n + 2 < cap) out[n++] = ' ';
		space = 0;
		out[n++] = *s;
	}
	out[n] = 0;
}

void ss_name_key(const char *name, char *out, size_t cap)
{
	char word[SS_NAME_MAX];
	size_t n = 0, w = 0;
	if (!cap) return;
	for (const char *s = name;; s++) {
		unsigned char c = (unsigned char)*s;
		int keep = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c >= 0x80;
		if (keep && w + 1 < sizeof word) {
			word[w++] = (char)(c >= 'A' && c <= 'Z' ? c + 32 : c);
			continue;
		}
		if (keep) continue;
		word[w] = 0;
		if (w && strcmp(word, "the") && n + w < cap) {
			memcpy(out + n, word, w);
			n += w;
		}
		w = 0;
		if (!c) break;
	}
	out[n] = 0;
}

/* No-Intro's and GoodTools' region words, and ScreenScraper's codes for them. */
static const struct { const char *word, *code; } g_tags[] = {
	{ "USA", "us" }, { "US", "us" }, { "U", "us" }, { "America", "us" },
	{ "Europe", "eu" }, { "EU", "eu" }, { "E", "eu" },
	{ "Japan", "jp" }, { "JP", "jp" }, { "J", "jp" },
	{ "World", "wor" }, { "W", "wor" },
	{ "France", "fr" }, { "Germany", "de" }, { "Spain", "sp" }, { "Italy", "it" }, { "Brazil", "br" },
	{ "Korea", "kr" }, { "Australia", "au" }, { "China", "cn" }, { "Netherlands", "nl" }, { "Asia", "asi" },
};

const char *ss_region_tag(const char *file)
{
	for (const char *s = strchr(file, '('); s; s = strchr(s + 1, '(')) {
		const char *e = strchr(s, ')');
		if (!e) break;
		/* the group's first word: "(USA, Europe)" -> USA */
		const char *w = s + 1;
		size_t len = strcspn(w, ",)");
		while (len && w[len - 1] == ' ') len--;
		for (size_t i = 0; i < sizeof g_tags / sizeof g_tags[0]; i++)
			if (strlen(g_tags[i].word) == len && !strncasecmp(w, g_tags[i].word, len)) return g_tags[i].code;
	}
	return NULL;
}

int ss_region_order(const char *setting, const char *file, const char **out)
{
	static const char *const base[] = { "us", "eu", "jp", "wor" };
	int n = 0;
	const char *first = NULL;
	if (setting && strcmp(setting, "auto")) {
		for (int i = 0; i < 4; i++)
			if (!strcmp(setting, base[i])) first = base[i];
	} else {
		first = ss_region_tag(file);
	}
	if (first) out[n++] = first;
	for (int i = 0; i < 4 && n < SS_REGIONS_MAX; i++)
		if (!first || strcmp(first, base[i])) out[n++] = base[i];
	return n;
}
