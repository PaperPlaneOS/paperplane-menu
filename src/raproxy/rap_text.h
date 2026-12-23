/* SPDX-License-Identifier: GPL-3.0-or-later */
/* pp-raproxy: the pure parts, no I/O: form parameters, hashes, and what it reads from and changes in
 * RetroAchievements' JSON. Ported from RAOfflineProxy's utils.py, rom_cache.py, image_cache.py and flusher.py
 * (pp_raproxy.c names the version). */
#ifndef PP_RAP_TEXT_H
#define PP_RAP_TEXT_H

#include <stddef.h>
#include <stdint.h>

/* The achievement RetroAchievements adds to warn about an unknown client: never shown offline. */
#define RAP_WARNING_ID 101000001LL
#define RAP_FLAG_CORE  3 /* an official achievement ("Flags") */
#define RAP_OFFSET_MAX (14 * 24 * 60 * 60) /* seconds: the longest delay an unlock is sent with */

/* ---- form parameters (k=v&k=v, percent-encoded) ---- */

/* key's value, decoded, into out: 1 when found, else 0 (out empty). */
int rap_param(const char *form, const char *key, char *out, size_t cap);
/* form with key set to value (encoded): in place, or added at the end. value NULL: key taken out. malloc'd, or NULL. */
char *rap_form_set(const char *form, const char *key, const char *value);

/* A user name or hash as a file name: lower case, letters, digits, '-' and '_' kept, anything else as %xx. */
void rap_key(const char *s, char *out, size_t cap);

/* ---- hashes ---- */

void rap_sha256(const void *data, size_t len, unsigned char out[32]);
void rap_hmac_sha256(const void *key, size_t klen, const void *data, size_t len, unsigned char out[32]);
void rap_md5(const void *data, size_t len, unsigned char out[16]);
void rap_hex(const unsigned char *in, size_t n, char *out);              /* out: 2n + 1 bytes */
void rap_base64(const unsigned char *in, size_t n, char *out);           /* out: 4 * ((n + 2) / 3) + 1 bytes */

/* rcheevos' signature of an unlock ("v"): md5 of the ID, the user and h (0: never hardcore), with the ID and the delay after them when the
 * unlock is sent late. out: 33 bytes. */
void rap_award_check(long long id, const char *user, long late, char *out);

/* ---- JSON ---- */

/* Achievement IDs, no duplicates. */
struct rap_ids {
	long long *v;
	int n, cap;
};
void rap_ids_free(struct rap_ids *s);
int rap_ids_has(const struct rap_ids *s, long long id);
void rap_ids_add(struct rap_ids *s, long long id); /* never RAP_WARNING_ID */

/* What a reply says about itself. */
struct rap_reply {
	int json;            /* one whole JSON object */
	int success;         /* "Success": true */
	char code[48];       /* "Code": invalid_credentials, not_found, expired_token ... */
	char error[160];     /* "Error" */
};
void rap_reply_read(const char *body, size_t len, struct rap_reply *r);
/* A string or number at the top of body: 1 with out set, else 0. */
int rap_top(const char *body, size_t len, const char *key, char *out, size_t cap);

/* The definitions an offline game gets: an achievementsets reply without unofficial achievements and the warning, a
 * patch reply without the warning. malloc'd (*outlen its length); NULL when body is not JSON. */
char *rap_filter_defs(const char *body, size_t len, size_t *outlen);

/* The unlocks in a startsession reply (Unlocks, HardcoreUnlocks: objects with an ID), an unlocks reply (UserUnlocks:
 * IDs) or the proxy's own file (UserUnlocks and HardcoreUnlocks: IDs), added to soft and hard. 0, or -1 not JSON. */
int rap_unlocks_read(const char *body, size_t len, struct rap_ids *soft, struct rap_ids *hard);
/* The replies built from them, malloc'd: the proxy's own file (also what "unlocks" is answered with), and
 * startsession's with every unlock dated now. */
char *rap_unlocks_text(const struct rap_ids *soft, const struct rap_ids *hard);
char *rap_session_text(const struct rap_ids *soft, const struct rap_ids *hard, long long now);

/* body with every picture address on RetroAchievements' media server (media: its scheme and host) moved to base, in
 * either way JSON writes a '/'. malloc'd. */
char *rap_images_move(const char *body, const char *media, const char *base);
/* Those addresses' paths ("/Badge/123.png"), each once: at most max into out (each malloc'd). Their count. */
int rap_images_list(const char *body, const char *media, char **out, int max);
/* 1 when path is one the proxy serves pictures from: /Badge/, /Images/ or /UserPic/ and one plain file name. */
int rap_image_path_ok(const char *path);

/* s as the inside of a JSON string. */
void rap_json_escape(const char *s, char *out, size_t cap);

#endif
