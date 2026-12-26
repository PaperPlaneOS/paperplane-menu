/* SPDX-License-Identifier: GPL-3.0-or-later */
/* pp-scrape: a system's gamelist.xml (Roms/<SYS>/gamelist.xml, the file knulli, Batocera, ROCKNIX and Skraper use),
 * merged rather than rewritten.
 *
 * The file is kept as text. Its <game> entries (children of <gameList>) are found and keyed by <path> ("./" left out);
 * a change replaces or adds only the elements it names inside one entry, or adds a new entry before </gameList>.
 * Everything else (other elements, attributes, comments, folders, white space) is written back byte for byte.
 *
 * The reader is strict: at most GL_MAX bytes, UTF-8, the root element gameList, the five XML entities and numeric
 * references only, no DOCTYPE. A file it refuses is never written. A missing file starts empty. */
#ifndef PP_SS_GAMELIST_H
#define PP_SS_GAMELIST_H

#include <stddef.h>

#define GL_MAX (16u << 20)

struct gl_game {
	char *path;   /* the key: <path>'s text, decoded, without a leading "./" */
	size_t start, end; /* the entry's bytes in the original text; start == end for an added entry */
	char *block;  /* the entry's text when changed or added, else NULL */
	int added;
};

struct gamelist {
	char *text;
	size_t len;
	size_t close_at; /* where </gameList> starts: added entries go before it */
	struct gl_game *games;
	int n, cap;
	int changed;
};

struct gl_field {
	const char *tag;   /* an element of <game>: name, desc, rating, ... */
	const char *value; /* plain text (escaped when written); NULL or "" leaves the element as it is */
};

/* Reads path into g. 0 (also for a missing file: empty), or -1 (refused: g is empty and must not be saved). */
int gl_load(struct gamelist *g, const char *path);
/* Parses text (len bytes, copied) into g. 0, or -1. */
int gl_parse(struct gamelist *g, const char *text, size_t len);
/* The entry for rel (a path below the system's folder, without "./"), or -1. */
int gl_find(const struct gamelist *g, const char *rel);
/* 1 when the entry has the element tag with text other than white space. */
int gl_has(const struct gamelist *g, int idx, const char *tag);
/* The text of the entry's element tag, its entities decoded and its CDATA sections as they are, into out (cap bytes,
 * terminated; cut where it does not fit, perhaps inside a character): its length, 0 for none. */
size_t gl_value(const struct gamelist *g, int idx, const char *tag, char *out, size_t cap);
/* gl_value for several different tags, in one walk of the entry. */
struct gl_out {
	const char *tag;
	char *out;
	size_t cap;
	size_t len; /* the answer */
	int found;  /* gl_values' own */
};
void gl_values(const struct gamelist *g, int idx, struct gl_out *v, int n);
/* Sets fields of rel's entry (made when missing, with "./rel" as its path and attrs, e.g. id="3", on its tag): an
 * element that exists is replaced only when overwrite is set or it is empty. 0, or -1 (no memory). */
int gl_set(struct gamelist *g, const char *rel, const char *attrs, const struct gl_field *f, int nf, int overwrite);
/* The whole text as it would be written: a new buffer (*len its size), or NULL. */
char *gl_text(const struct gamelist *g, size_t *len);
/* Writes the text under a temporary name in the file's folder, synced, then renamed over path. 0, or -1. */
int gl_save(struct gamelist *g, const char *path);
void gl_free(struct gamelist *g);

/* XML text escaping of s (control characters other than tab and newline left out) into out. */
void gl_escape(const char *s, char *out, size_t cap);

#endif
