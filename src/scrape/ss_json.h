/* SPDX-License-Identifier: GPL-3.0-or-later */
/* pp-scrape: a small strict JSON reader for ScreenScraper's replies.
 *
 * The text is tokenised once into a flat array (objects, arrays, strings, primitives), each token with its parent and
 * the index past its last descendant, so a lookup walks siblings without recursion. Strings stay in the text and are
 * decoded only when asked for (escapes, \uXXXX with surrogate pairs, to UTF-8). Nesting is limited to SSJ_DEPTH and the
 * token count to what the caller gives; anything malformed is refused whole. */
#ifndef PP_SS_JSON_H
#define PP_SS_JSON_H

#include <stddef.h>

#define SSJ_DEPTH 32

enum ssj_type { SSJ_OBJECT = 1, SSJ_ARRAY, SSJ_STRING, SSJ_PRIM };

struct ssj_tok {
	int type;
	int start, end; /* the token's bytes in the text: a string's without its quotes */
	int next;       /* the index of the first token after this one and all it holds */
	int count;      /* members of an object (key-value pairs) or items of an array */
};

struct ssj {
	const char *text;
	struct ssj_tok *tok;
	int ntok;
};

/* Tokenises text (len bytes) into tok (cap entries). 0, or -1 when the text is not one JSON value (trailing white
 * space allowed) or needs more than cap tokens. */
int ssj_parse(struct ssj *j, const char *text, size_t len, struct ssj_tok *tok, int cap);
/* The same with long lists thinned as they are read. For each item of an array that is the value of a key in lists (NULL
 * at the end), keep is asked once the item is read whole: list is the key's place in lists, item its token in j. On 0
 * the item is dropped: it is not counted and its tokens are free again, so a list may be of any length. */
struct ssj_pick {
	const char *const *lists;
	int (*keep)(void *arg, const struct ssj *j, int list, int item);
	void *arg;
};
int ssj_parse_pick(struct ssj *j, const char *text, size_t len, struct ssj_tok *tok, int cap, const struct ssj_pick *pick);
/* The value of key in the object at obj, or -1 (obj not an object, no such key). */
int ssj_get(const struct ssj *j, int obj, const char *key);
/* A path of keys from obj, NULL at the end: ssj_path(j, 0, "response", "jeu", NULL). -1 when any step is missing. */
int ssj_path(const struct ssj *j, int obj, ...);
/* The i-th item of the array at arr, or -1. */
int ssj_item(const struct ssj *j, int arr, int i);
/* The string or primitive at t decoded into out (cap bytes, always terminated; cut at a UTF-8 character's start).
 * Returns its length, or -1 when t is not a string or primitive (out then empty). */
int ssj_str(const struct ssj *j, int t, char *out, size_t cap);
/* 1 when the string or primitive at t equals s exactly (after decoding). */
int ssj_eq(const struct ssj *j, int t, const char *s);
/* A whole number from a string or primitive ("16", 16): 0 with *v set, or -1. */
int ssj_long(const struct ssj *j, int t, long long *v);

#endif
