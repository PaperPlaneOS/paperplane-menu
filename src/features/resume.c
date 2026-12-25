/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: resume into game: the marker, the core's identity, the screen file (resume.h). */
#define _GNU_SOURCE /* syncfs */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "resume.h"

int pp_resume_format(const struct pp_resume *r, char *out, size_t len)
{
	char key[PP_GC_KEY_LEN];
	int n = snprintf(out, len,
		"version=1\nsystem=%s\nrom=%s\nrom_size=%lld\nrom_mtime=%lld\ncore=%s\ncore_size=%lld\ncore_id=%s\n"
		"state=%s\nstate_size=%lld\nwhy=%s\nsaved_at=%lld\n%s%s%s%s%s%s",
		r->system, r->rom, r->rom_size, r->rom_mtime, r->core, r->core_size, r->core_id,
		r->has_state ? "game.state" : "none", r->has_state ? r->state_size : 0LL, r->why, r->saved_at,
		r->title[0] ? "title=" : "", r->title, r->title[0] ? "\n" : "",
		r->card ? "card=" : "", pp_gc_key_text(r->card, key), r->card ? "\n" : "");
	if (n < 0 || (size_t)n >= len) return -1;
	const int k = pp_sn_format(&r->note, out + n, len - (size_t)n);
	return k < 0 ? -1 : n + k;
}

static int num(const char *v, long long *out)
{
	char *end;
	if (!*v) return -1;
	errno = 0;
	long long n = strtoll(v, &end, 10);
	if (*end || errno) return -1;
	*out = n;
	return 0;
}

static int text(const char *v, char *out, size_t len)
{
	size_t n = strlen(v);
	if (!n || n >= len) return -1;
	memcpy(out, v, n + 1);
	return 0;
}

/* Every key, once each: a bit per key. Those after K_REQUIRED may be missing. */
enum { K_VERSION, K_SYSTEM, K_ROM, K_ROM_SIZE, K_ROM_MTIME, K_CORE, K_CORE_SIZE, K_CORE_ID, K_STATE, K_STATE_SIZE,
       K_WHY, K_SAVED_AT, K_REQUIRED, K_TITLE = K_REQUIRED, K_CARD, K_ALL };

int pp_resume_parse(struct pp_resume *r, const char *t, size_t len)
{
	static const char *const keys[K_ALL] = { "version", "system", "rom", "rom_size", "rom_mtime", "core", "core_size",
	                                         "core_id", "state", "state_size", "why", "saved_at", "title", "card" };
	char line[4200];
	unsigned seen = 0;
	long long v;
	memset(r, 0, sizeof *r);
	for (size_t at = 0; at < len;) {
		size_t end = at;
		while (end < len && t[end] != '\n') end++;
		size_t n = end - at;
		if (n >= sizeof line || memchr(t + at, 0, n)) return -1; /* damaged */
		memcpy(line, t + at, n);
		line[n] = 0;
		at = end + 1;
		if (n && line[n - 1] == '\r') line[--n] = 0;
		char *eq = strchr(line, '=');
		if (!eq) {
			if (n) return -1;
			continue;
		}
		*eq = 0;
		const char *k = line, *val = eq + 1;
		if (pp_sn_parse(&r->note, k, val)) continue;
		int key = -1;
		for (int i = 0; i < K_ALL; i++)
			if (!strcmp(k, keys[i])) key = i;
		if (key < 0) continue; /* a later version's key */
		if (seen & (1u << key)) return -1;
		seen |= 1u << key;
		int bad = 0;
		switch (key) {
		case K_VERSION: bad = num(val, &v) || v != 1; r->version = 1; break;
		case K_SYSTEM: bad = text(val, r->system, sizeof r->system); break;
		case K_ROM: bad = text(val, r->rom, sizeof r->rom) || val[0] != '/'; break;
		case K_ROM_SIZE: bad = num(val, &r->rom_size) || r->rom_size < 0; break;
		case K_ROM_MTIME: bad = num(val, &r->rom_mtime); break;
		case K_CORE: bad = text(val, r->core, sizeof r->core) || val[0] != '/'; break;
		case K_CORE_SIZE: bad = num(val, &r->core_size) || r->core_size < 0; break;
		case K_CORE_ID: bad = text(val, r->core_id, sizeof r->core_id); break;
		case K_STATE:
			if (!strcmp(val, "game.state")) r->has_state = 1;
			else if (!strcmp(val, "none")) r->has_state = 0;
			else bad = 1;
			break;
		case K_STATE_SIZE: bad = num(val, &r->state_size) || r->state_size < 0; break;
		case K_WHY: bad = text(val, r->why, sizeof r->why); break;
		case K_SAVED_AT: bad = num(val, &r->saved_at); break;
		case K_TITLE: bad = text(val, r->title, sizeof r->title); break;
		case K_CARD: bad = !(r->card = pp_gc_key_parse(val)); break;
		}
		if (bad) return -1;
	}
	if ((seen & ((1u << K_REQUIRED) - 1)) != (1u << K_REQUIRED) - 1) return -1;
	if (r->has_state && r->state_size <= 0) return -1;
	return 0;
}

/* The GNU build id from the program headers' PT_NOTE segments of a 64-bit little-endian ELF file. */
static int build_id(int fd, char *id, size_t idlen)
{
	unsigned char eh[64];
	if (pread(fd, eh, sizeof eh, 0) != (ssize_t)sizeof eh) return -1;
	if (memcmp(eh, "\177ELF", 4) || eh[4] != 2 /* 64-bit */ || eh[5] != 1 /* little-endian */) return -1;
#define LE16(p) ((unsigned)(p)[0] | (unsigned)(p)[1] << 8)
#define LE32(p) ((uint32_t)LE16(p) | (uint32_t)LE16((p) + 2) << 16)
#define LE64(p) ((uint64_t)LE32(p) | (uint64_t)LE32((p) + 4) << 32)
	uint64_t phoff = LE64(eh + 0x20);
	unsigned phentsize = LE16(eh + 0x36), phnum = LE16(eh + 0x38);
	if (phentsize < 56 || phnum == 0 || phnum > 64) return -1;
	for (unsigned i = 0; i < phnum; i++) {
		unsigned char ph[56];
		if (pread(fd, ph, sizeof ph, (off_t)(phoff + (uint64_t)i * phentsize)) != (ssize_t)sizeof ph) return -1;
		if (LE32(ph) != 4 /* PT_NOTE */) continue;
		uint64_t off = LE64(ph + 8), size = LE64(ph + 32);
		unsigned char notes[1024];
		if (size > sizeof notes) size = sizeof notes;
		ssize_t got = pread(fd, notes, (size_t)size, (off_t)off);
		if (got <= 0) continue;
		for (size_t at = 0; at + 12 <= (size_t)got;) {
			uint32_t namesz = LE32(notes + at), descsz = LE32(notes + at + 4), type = LE32(notes + at + 8);
			size_t name_at = at + 12, desc_at = name_at + ((namesz + 3) & ~3u);
			if (namesz > 64 || descsz > 64 || desc_at + descsz > (size_t)got) break;
			if (type == 3 /* NT_GNU_BUILD_ID */ && namesz == 4 && !memcmp(notes + name_at, "GNU", 4) && descsz > 0 &&
			    6 + 2 * (size_t)descsz < idlen) {
				int n = snprintf(id, idlen, "build:");
				for (uint32_t k = 0; k < descsz; k++) n += snprintf(id + n, idlen - (size_t)n, "%02x", notes[desc_at + k]);
				return 0;
			}
			at = desc_at + ((descsz + 3) & ~3u);
		}
	}
	return -1;
#undef LE16
#undef LE32
#undef LE64
}

int pp_resume_core_id(const char *path, long long *size, char *id, size_t idlen)
{
	struct stat st;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	if (fstat(fd, &st) != 0) {
		close(fd);
		return -1;
	}
	*size = (long long)st.st_size;
	if (build_id(fd, id, idlen) != 0) snprintf(id, idlen, "mtime:%lld", (long long)st.st_mtime);
	close(fd);
	return 0;
}

void pp_resume_sync_games(const char *root)
{
	int fd = open(root, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (fd < 0) return;
#ifdef __linux__
	syncfs(fd);
#else
	fsync(fd);
#endif
	close(fd);
}

static unsigned le16(const uint8_t *b) { return (unsigned)b[0] | (unsigned)b[1] << 8; }

int pp_resume_screen_head(const uint8_t *head, size_t len, long long file_size, struct pp_resume_screen *s)
{
	memset(s, 0, sizeof *s);
	if (len < PP_RESUME_SCREEN_HEAD || memcmp(head, "PPSC", 4) || le16(head + 4) != 2 || le16(head + 6) != 1) return -1;
	unsigned w = le16(head + 8), h = le16(head + 10);
	size_t n = (size_t)w * h * 2;
	if (!w || !h || w > PP_RESUME_SCREEN_MAX || h > PP_RESUME_SCREEN_MAX ||
	    (le16(head + 12) | (size_t)le16(head + 14) << 16) != n || file_size != (long long)(PP_RESUME_SCREEN_HEAD + n))
		return -1;
	s->w = (int)w;
	s->h = (int)h;
	s->shown_w = (int)le16(head + 16);
	s->shown_h = (int)le16(head + 18);
	s->scr_w = (int)le16(head + 20);
	s->scr_h = (int)le16(head + 22);
	return 0;
}

void pp_resume_screen_fit(const struct pp_resume_screen *s, int W, int H, int *ow, int *oh)
{
	long long w = s->w, h = s->h;
	if (s->shown_w > 0 && s->shown_h > 0) {
		w = s->shown_w;
		h = s->shown_h;
		if (s->scr_w > 0 && s->scr_h > 0 && (s->scr_w != W || s->scr_h != H)) { /* RetroArch's screen to this one */
			long long num = W, den = s->scr_w;
			if ((long long)W * s->scr_h > (long long)H * s->scr_w) {
				num = H;
				den = s->scr_h;
			}
			w = w * num / den;
			h = h * num / den;
		}
	} else if (w <= W && h <= H) {
		long long k = W / w < H / h ? W / w : H / h;
		w *= k;
		h *= k;
	}
	if (w > W || h > H) { /* the side that decides gets the screen's size */
		if ((long long)W * h <= (long long)H * w) {
			h = h * W / w;
			w = W;
		} else {
			w = w * H / h;
			h = H;
		}
	}
	*ow = w < 1 ? 1 : (int)w;
	*oh = h < 1 ? 1 : (int)h;
}
