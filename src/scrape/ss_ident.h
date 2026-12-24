/* SPDX-License-Identifier: GPL-3.0-or-later */
/* pp-scrape: what identifies a game file to ScreenScraper, and the orders its replies are read in.
 *
 * - The system: ScreenScraper's ID for each Roms folder, with the extensions that belong to a neighbouring system
 *   (a .gbc in GB, a .fds in NES, a PC Engine CD image in PCE). Ports are never scraped.
 * - The file: its name and size always; the CRC-32 for a cartridge of at most SS_CRC_MAX bytes (a zip's largest member
 *   from its central directory, without unpacking); for a disc image (or anything larger) name and size only, a .cue's
 *   largest track's size and a .m3u's first disc; for an arcade set its name.
 * - The search name: the file name without its tags ("(USA)", "[!]"), and the form two names are compared in.
 * - The region of the media and texts: the file name's region tag or the chosen region first, then USA, Europe, Japan,
 *   World. */
#ifndef PP_SS_IDENT_H
#define PP_SS_IDENT_H

#include <stddef.h>
#include <stdint.h>

#define SS_CRC_MAX (64ull << 20) /* larger files are matched by name and size, as discs are */
#define SS_NAME_MAX 256
#define SS_ID_ARCADE 75

/* ScreenScraper's system ID for a file of a Roms folder (its extension decides where a folder mixes systems), or 0
 * for a folder that is not scraped. */
int ss_system_id(const char *folder, const char *file);
/* 1 when the system's files are discs (matched by name and size). */
int ss_is_disc(const char *file);

struct ss_ident {
	char romnom[SS_NAME_MAX]; /* the name sent: the file's, a zip member's, a playlist's first disc */
	uint64_t size;
	uint32_t crc;
	int has_crc;
	int set; /* an arcade set: its name alone is sent */
	/* A zip: its own name and size (and CRC once ss_zip_self_crc has read it), the second lookup when its member is not
	 * found. */
	int zip;
	char zip_name[SS_NAME_MAX];
	uint64_t zip_size;
	uint32_t zip_crc;
	int has_zip_crc;
};

/* path: the file; name: its name in its folder. 0, or -1 (unreadable). stop, when set, is polled while reading and a
 * 1 from it ends the read (-1). */
int ss_ident_file(const char *path, const char *name, struct ss_ident *out, int (*stop)(void));

/* An arcade set: its zip's name alone. What is in the zip differs from one collection to the next. */
int ss_ident_set(const char *path, const char *set, struct ss_ident *out);

/* A zip's own CRC (id->zip_crc), read only when its member was not found: 0, or -1. */
int ss_zip_self_crc(const char *path, struct ss_ident *id, int (*stop)(void));

/* CRC-32 (zip's) of len bytes, carried on from crc (0 to start). */
uint32_t ss_crc32(uint32_t crc, const void *buf, size_t len);

/* A zip archive in memory (its last 64 KiB and more are enough: the end record and the central directory): the
 * largest member's name, size and CRC. 0, or -1 when there is none or the archive is malformed. tail: the bytes at
 * the file's end, file_size the whole file's. */
int ss_zip_largest(const unsigned char *tail, size_t tail_len, uint64_t file_size, char *name, size_t name_cap,
                   uint64_t *size, uint32_t *crc);

/* The file name without its extension and tags, for jeuRecherche: "Sonic (USA) [!].md" -> "Sonic". */
void ss_search_name(const char *file, char *out, size_t cap);
/* The comparable form of a name: lower case ASCII, words of letters and digits (bytes past ASCII kept), the word
 * "the" left out, joined without spaces. Two names match when their forms are equal and not empty. */
void ss_name_key(const char *name, char *out, size_t cap);

/* The ScreenScraper region of a file name's first region tag ("(USA, Europe)" -> "us"), or NULL. */
const char *ss_region_tag(const char *file);

#define SS_REGIONS_MAX 6
/* The region order for a file: setting "auto" (the file's tag first) or one of "us", "eu", "jp", "wor" first, then
 * the rest of us, eu, jp, wor. out gets up to SS_REGIONS_MAX codes; returns how many. */
int ss_region_order(const char *setting, const char *file, const char **out);

#endif
