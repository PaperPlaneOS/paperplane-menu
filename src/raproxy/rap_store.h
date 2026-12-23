/* SPDX-License-Identifier: GPL-3.0-or-later */
/* pp-raproxy: what it keeps on the card, in GAMES/PaperPlane/achievements. In place of RAOfflineProxy's SQLite database
 * (storage.py): one plain file each, written whole or not at all (ss_util.h ss_write_file), so a power cut costs at most
 * the last one.
 *
 *   cache/<user>/<kind>-<id>.json   a reply kept for offline games; what belongs to no user in cache/
 *   images/<Badge|Images|UserPic>/<first 3 characters>/<name>   pictures, not synced: checked when read
 *   queue/<user>/<number>.txt       one unlock waiting to be sent; the folder is there only while one waits
 *   refused-<number>.txt            an unlock the server refused too often, and one whose file does not check out:
 *   damaged-<number>.txt            out of the queue, never sent, never deleted
 *   secret                          32 random bytes: the key the queue is signed with
 *
 * <user> is rap_key of the user name, so one card keeps two accounts apart. No file here holds a login token. */
#ifndef PP_RAP_STORE_H
#define PP_RAP_STORE_H

#include <stddef.h>

#define RAP_GENESIS "genesis" /* the first link's previous hash */

/* games: the GAMES mount; run: the run folder, for the queue's lock. Nothing is made or read yet. */
void rap_store_init(const char *games, const char *run);

/* A kept reply (user NULL: no user's), malloc'd, or NULL. put writes nothing when the file already says the same: 0, or
 * -1. */
char *rap_cache_get(const char *user, const char *kind, const char *id, size_t *len);
int rap_cache_put(const char *user, const char *kind, const char *id, const char *text, size_t len);

/* The file of a picture (rap_image_path_ok paths only). get: malloc'd, NULL when missing or not a whole PNG, JPEG or
 * GIF. put: from the file src. */
char *rap_image_get(const char *path, size_t *len);
int rap_image_put(const char *path, const char *src);
int rap_image_has(const char *path); /* there, not looked into */

/* One waiting unlock, signed as RAOfflineProxy's (award_signing.py, flusher.py): hash is the SHA-256 of
 * "id|path|body|queued_ms", sig the HMAC-SHA256 of "hash:prev" in base64, prev the hash of the one before it. */
struct rap_award {
	char file[32];
	long long id, game, queued_ms; /* game 0: not known */
	int tries;                     /* times the server refused it */
	char *body;                    /* the emulator's request, its token taken out */
	char agent[320];
	char hash[65], prev[65], sig[48];
};

/* The queue's functions may run in several threads and several pp-raproxys at once: one lock is around each.
 *
 * The user's waiting unlocks, oldest first: their count, -1 out of memory. A damaged file is left out and kept
 * beside the queue's folder as damaged-<number>.txt. */
int rap_queue_load(const char *user, struct rap_award **out);
void rap_queue_free(struct rap_award *a, int n);
/* Adds one: 0, or -1 when it could not be written. body goes in without its "t". */
int rap_queue_add(const char *user, long long id, long long game, const char *body, const char *agent, long long now_ms);
int rap_queue_retried(const char *user, const struct rap_award *a); /* a->tries written */
int rap_queue_refused(const char *user, const struct rap_award *a); /* out of the queue, kept as refused-<number>.txt */
void rap_queue_drop(const char *user, const struct rap_award *a);
int rap_queue_any(const char *user);

/* The link prev (a hash or RAP_GENESIS) signed for hash, into sig (48 bytes); the key's public name in base64 (89
 * bytes). 0, or -1 without a key. */
int rap_sign(const char *hash, const char *prev, char *sig);
int rap_sign_name(char *out, size_t cap);

#endif
