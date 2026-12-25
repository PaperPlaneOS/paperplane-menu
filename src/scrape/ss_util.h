/* SPDX-License-Identifier: GPL-3.0-or-later */
/* pp-scrape: files, time and text helpers shared by its parts. */
#ifndef PP_SS_UTIL_H
#define PP_SS_UTIL_H

#include <stddef.h>
#include <stdint.h>

/* Monotonic milliseconds. */
uint64_t ss_now_ms(void);

/* A file written whole: under a temporary name (.pp-tmp-XXXXXXXX, hidden from the menu and File transfer) in the same
 * folder, synced, renamed over path, then the folder synced. 0, or -1 with nothing left under the temporary name. */
int ss_write_file(const char *path, const void *data, size_t len);
/* rename(from, to) for a file that must survive a power cut: from synced first, then the new entry and its folder. */
int ss_rename_synced(const char *from, const char *to);
/* A temporary name in dir, as ss_write_file's, into out. */
void ss_tmp_name(const char *dir, char *out, size_t cap);
/* The whole of a small file (at most cap - 1 bytes kept, terminated): its length, or -1. */
long ss_read_small(const char *path, char *buf, size_t cap);
/* A file's whole contents in a new buffer (at most max bytes): *len its size. NULL when missing, larger or unreadable. */
char *ss_read_file(const char *path, size_t max, size_t *len);
/* mkdir -p of path's folders and path itself (mode 0755). 0, or -1. */
int ss_mkdirs(const char *path);
/* The value of key in KEY=VALUE lines (text), into out: 1 when found, else 0 (out empty). */
int ss_kv(const char *text, const char *key, char *out, size_t cap);
/* s percent-encoded for a URL's query (unreserved characters kept) into out. */
void ss_urlenc(const char *s, char *out, size_t cap);
/* A whole address with what may not stand in one percent-encoded, and what is already encoded left as it is, into out:
 * 0, or -1 when out may be too small (then empty). */
int ss_url_clean(const char *url, char *out, size_t cap);

#endif
