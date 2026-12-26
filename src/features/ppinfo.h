/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu and pp-scrape: a system's info index, GAMES/PaperPlane/Cache/Info/<SYS>.ppi: each game's name,
 * rating, synopsis and release year from Roms/<SYS>/gamelist.xml (the file pp-scrape, knulli, Batocera, ROCKNIX and
 * Skraper write), in a form the menu reads without parsing XML: a small table of records read whole when a system's folder is
 * read (names.h) and when its list is shown (gameinfo.h), and each synopsis read alone, when its game is selected.
 *
 * The file, little-endian:
 *   0    8           "PPINFO3\0"
 *   8    8           the gamelist.xml it was made from: its size in bytes,
 *   16   8           its modification time, seconds,
 *   24   4           and nanoseconds (the stamp: the index is current while these three match the file's)
 *   28   4           n, the number of records
 *   32   4           the pool's bytes
 *   36   4           FNV-1a (32 bit) of the records and the pool
 *   40   16 x n      the records, sorted by path (ppi_cmp):
 *                      u32 the path's offset in the pool, u16 its length, u8 the rating in half stars 0..10
 *                      (PPI_NO_RATING: none), u8 the name's length (0: none), u32 the synopsis's offset in the file,
 *                      u16 its length (0: none), u16 the release year (0: none)
 *   then the pool    every path, below Roms/<SYS> without "./" (as gamelist.xml names the game), then its name (one
 *                    line of UTF-8, at most PPI_NAME_MAX bytes), neither terminated
 *   then the texts   every synopsis, UTF-8: its line ends \n, at most PPI_TEXT_MAX bytes, cut at a character's end
 * A file another magic, size, count or checksum is refused whole (ppi_parse). Pure but for the file helpers. */
#ifndef PP_PPINFO_H
#define PP_PPINFO_H

#include <stddef.h>
#include <stdint.h>

#include "ss_gamelist.h"

#define PPI_MAGIC "PPINFO3\0"
#define PPI_HEAD 40
#define PPI_REC 16
#define PPI_NO_RATING 255
#define PPI_TEXT_MAX 8192     /* a synopsis's bytes: longer ones are cut */
#define PPI_NAME_MAX 255      /* a name's */
#define PPI_MAX_GAMES 65536
#define PPI_DIR "PaperPlane/Cache/Info" /* under GAMES */

/* The gamelist.xml an index was made from. */
struct ppi_stamp {
	uint64_t size;
	int64_t sec;
	int32_t nsec;
};

struct ppi_rec {
	uint32_t path_off;
	uint16_t path_len;
	uint8_t rating;     /* half stars 0..10, PPI_NO_RATING none */
	uint8_t name_len;   /* the name's bytes, in the pool after the path; 0 none */
	uint32_t text_off;  /* in the file */
	uint32_t text_len;
	uint16_t year;      /* 0 none */
};

/* The table part of an index, as the menu keeps it: the records and the pool. */
struct ppi_table {
	struct ppi_stamp stamp;
	uint32_t n;
	struct ppi_rec *rec;
	char *pool;
	uint32_t pool_len;
	uint64_t file_len;   /* every text lies inside it */
};

/* The rating of gamelist.xml's <rating> text ("0.85", "1", ".5"): half stars 0..10 (rounded to the nearest half),
 * or PPI_NO_RATING for none or a value that is not a number 0..1. */
int ppi_rating(const char *text);
/* The release year of gamelist.xml's <releasedate> text ("19950312T000000", "1995-03-12", "1995"): its first four
 * characters as digits 1000..9999 followed by nothing, a digit, 'T', '-' or white space; 0 for none or anything else
 * ("not-a-date-time"). */
int ppi_year(const char *text);
/* A synopsis as it is kept: line ends \n (\r\n and \r too), tabs and other control characters spaces, white space
 * at both ends dropped, more than one empty line one, at most PPI_TEXT_MAX bytes cut at a character's end. Into out
 * (cap bytes, terminated); its length. */
size_t ppi_clean_text(const char *in, size_t len, char *out, size_t cap);
/* A name as it is kept: one line, white space and control characters one space, none at either end, at most
 * PPI_NAME_MAX bytes cut at a character's end; accents and signs the menu's fonts lack made plain ("Ōkami":
 * "Okami"). Into out (cap bytes, terminated); its length. */
size_t ppi_clean_name(const char *in, size_t len, char *out, size_t cap);
/* The key a game is found by: its path below the system's folder, without "./". An absolute path (older EmulationStation
 * gamelists name /.../roms/<sys>/x) keeps what follows "/roms/<sys>/" in any case, else its last part. */
const char *ppi_key(const char *path, size_t *len);
/* Two keys compared as FAT names them: ASCII letters in any case. */
int ppi_cmp(const char *a, size_t alen, const char *b, size_t blen);

/* The whole index for a parsed gamelist g (ss_gamelist.h) of stamp st: a new buffer (*len its bytes), or NULL (no
 * memory, more than PPI_MAX_GAMES games). An entry without a path, or with the path of one before it, is left out;
 * one with neither a name, a rating, a synopsis nor a year too. */
uint8_t *ppi_make(const struct gamelist *g, const struct ppi_stamp *st, size_t *len);
/* ppi_make's file written for g to path (its folder made), under a temporary name, synced and renamed. 0, or -1. */
int ppi_write(const struct gamelist *g, const struct ppi_stamp *st, const char *path);
/* An index's bytes b (ppi_make) to path, as ppi_write. 0, or -1. */
int ppi_save(const char *path, const uint8_t *b, size_t len);
/* gamelist.xml at src read and its index written to dst. 0; 1 when src is missing (nothing written, an old index at
 * dst removed); -1 when src cannot be read or is refused (ss_gamelist.h), or dst cannot be written. */
int ppi_build(const char *src, const char *dst);
/* The stamp of the file at path: 0, or -1 (missing, not a file). */
int ppi_stamp_of(const char *path, struct ppi_stamp *st);
/* The index of path read: its table into t, the file open in *fd for the texts. 0, or -1 (missing, refused). */
int ppi_read(const char *path, struct ppi_table *t, int *fd);
int ppi_same_stamp(const struct ppi_stamp *a, const struct ppi_stamp *b);
/* ppi_read, when the index is the one of the gamelist of stamp st: 1; else 0, with nothing kept and *fd -1. */
int ppi_read_current(const char *path, const struct ppi_stamp *st, struct ppi_table *t, int *fd);
/* One maker of an index at a time in the menu, held from finding it stale until it is written: whoever waited looks at
 * the index again. */
void ppi_lock(void);
void ppi_unlock(void);
/* The path of a system's index under games (the GAMES root): into out. */
void ppi_path(const char *games, const char *sys, char *out, size_t cap);

/* The head and table of an index file's first bytes b (len of them, at least the head and the table: ppi_table_len
 * says how many from the head): 0 with t filled (its own copies), or -1 refused. file_len: the whole file's size. */
int ppi_parse(const uint8_t *b, size_t len, uint64_t file_len, struct ppi_table *t);
/* The bytes of the head, records and pool, from a head's PPI_HEAD bytes; 0 for a head that is not an index's. */
size_t ppi_table_len(const uint8_t *head);
void ppi_table_free(struct ppi_table *t);
/* The record of key (len bytes), or -1. */
int ppi_find(const struct ppi_table *t, const char *key, size_t len);

#endif
