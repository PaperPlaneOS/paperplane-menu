/* SPDX-License-Identifier: GPL-3.0-or-later */
/* pp-raproxy: the pure parts (rap_text.h). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rap_text.h"
#include "ss_json.h"
#include "ss_util.h"

/* ---- form parameters ---- */

static int hexval(char c)
{
	return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* The pair for key in form: its start, or NULL; *len to the next '&' or the end. */
static const char *pair_of(const char *form, const char *key, size_t *len)
{
	const size_t k = strlen(key);
	for (const char *p = form; p && *p;) {
		const size_t n = strcspn(p, "&");
		if (n > k && !strncmp(p, key, k) && p[k] == '=') {
			*len = n;
			return p;
		}
		p += n + (p[n] == '&');
	}
	return NULL;
}

int rap_param(const char *form, const char *key, char *out, size_t cap)
{
	size_t n, o = 0;
	out[0] = 0;
	const char *p = pair_of(form, key, &n);
	if (!p) return 0;
	const char *e = p + n;
	for (p += strlen(key) + 1; p < e && o + 1 < cap; p++) {
		char c = *p == '+' ? ' ' : *p;
		if (*p == '%' && e - p > 2 && hexval(p[1]) >= 0 && hexval(p[2]) >= 0) {
			c = (char)(hexval(p[1]) << 4 | hexval(p[2]));
			p += 2;
		}
		if (c) out[o++] = c;
	}
	out[o] = 0;
	return 1;
}

char *rap_form_set(const char *form, const char *key, const char *value)
{
	size_t n = 0;
	const char *p = pair_of(form, key, &n);
	const size_t flen = strlen(form), enc = value ? strlen(value) * 3 + 5 : 0;
	char *out = malloc(flen + strlen(key) + enc + 3), *v = malloc(enc + 1);
	if (!out || !v) {
		free(out);
		free(v);
		return NULL;
	}
	v[0] = 0;
	if (value) ss_urlenc(value, v, enc);
	if (p && value) {
		sprintf(out, "%.*s%s=%s%s", (int)(p - form), form, key, v, p + n);
	} else if (p) { /* out, with the '&' on one side of it */
		const char *rest = p + n;
		size_t head = (size_t)(p - form);
		if (*rest == '&') rest++;
		else if (head) head--;
		sprintf(out, "%.*s%s", (int)head, form, rest);
	} else if (value) {
		sprintf(out, "%s%s%s=%s", form, flen ? "&" : "", key, v);
	} else {
		memcpy(out, form, flen + 1);
	}
	free(v);
	return out;
}

void rap_key(const char *s, char *out, size_t cap)
{
	static const char hex[] = "0123456789abcdef";
	size_t o = 0;
	for (; *s && o + 4 < cap; s++) {
		unsigned char c = (unsigned char)*s;
		if (c >= 'A' && c <= 'Z') c = (unsigned char)(c + 32);
		if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_') {
			out[o++] = (char)c;
		} else {
			out[o++] = '%';
			out[o++] = hex[c >> 4];
			out[o++] = hex[c & 15];
		}
	}
	out[o] = 0;
}

/* ---- hashes (FIPS 180-4, RFC 2104, RFC 1321) ---- */

static uint32_t rotr(uint32_t x, int n) { return x >> n | x << (32 - n); }
static uint32_t rotl(uint32_t x, int n) { return x << n | x >> (32 - n); }

static void sha256_block(uint32_t h[8], const unsigned char *p)
{
	static const uint32_t k[64] = {
		0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be,
		0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
		0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
		0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
		0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
		0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2 };
	uint32_t w[64], s[8];
	for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[i * 4] << 24 | (uint32_t)p[i * 4 + 1] << 16 | (uint32_t)p[i * 4 + 2] << 8 | p[i * 4 + 3];
	for (int i = 16; i < 64; i++) {
		const uint32_t a = w[i - 15], b = w[i - 2];
		w[i] = w[i - 16] + (rotr(a, 7) ^ rotr(a, 18) ^ a >> 3) + w[i - 7] + (rotr(b, 17) ^ rotr(b, 19) ^ b >> 10);
	}
	memcpy(s, h, sizeof s);
	for (int i = 0; i < 64; i++) {
		const uint32_t t1 = s[7] + (rotr(s[4], 6) ^ rotr(s[4], 11) ^ rotr(s[4], 25)) + ((s[4] & s[5]) ^ (~s[4] & s[6])) + k[i] + w[i];
		const uint32_t t2 = (rotr(s[0], 2) ^ rotr(s[0], 13) ^ rotr(s[0], 22)) + ((s[0] & s[1]) ^ (s[0] & s[2]) ^ (s[1] & s[2]));
		memmove(s + 1, s, 7 * sizeof *s);
		s[4] += t1;
		s[0] = t1 + t2;
	}
	for (int i = 0; i < 8; i++) h[i] += s[i];
}

static void md5_block(uint32_t h[4], const unsigned char *p)
{
	static const uint32_t k[64] = {
		0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501, 0x698098d8, 0x8b44f7af, 0xffff5bb1,
		0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821, 0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453,
		0xd8a1e681, 0xe7d3fbc8, 0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a, 0xfffa3942,
		0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70, 0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05,
		0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665, 0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d,
		0x85845dd1, 0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391 };
	static const int r[4][4] = { { 7, 12, 17, 22 }, { 5, 9, 14, 20 }, { 4, 11, 16, 23 }, { 6, 10, 15, 21 } };
	uint32_t w[16], a = h[0], b = h[1], c = h[2], d = h[3];
	for (int i = 0; i < 16; i++) w[i] = p[i * 4] | (uint32_t)p[i * 4 + 1] << 8 | (uint32_t)p[i * 4 + 2] << 16 | (uint32_t)p[i * 4 + 3] << 24;
	for (int i = 0; i < 64; i++) {
		uint32_t f;
		int g;
		switch (i / 16) {
		case 0: f = (b & c) | (~b & d); g = i; break;
		case 1: f = (d & b) | (~d & c); g = (5 * i + 1) % 16; break;
		case 2: f = b ^ c ^ d; g = (3 * i + 5) % 16; break;
		default: f = c ^ (b | ~d); g = 7 * i % 16; break;
		}
		f += a + k[i] + w[g];
		a = d;
		d = c;
		c = b;
		b += rotl(f, r[i / 16][i % 4]);
	}
	h[0] += a;
	h[1] += b;
	h[2] += c;
	h[3] += d;
}

/* The message's last one or two blocks into tail: what is left, 0x80, zeros and the length in bits. Their count. */
static int last_blocks(const unsigned char *data, size_t len, unsigned char tail[128], int big_endian)
{
	const size_t left = len % 64;
	const int blocks = left >= 56 ? 2 : 1;
	const uint64_t bits = (uint64_t)len * 8;
	memset(tail, 0, 128);
	if (left) memcpy(tail, data + (len - left), left);
	tail[left] = 0x80;
	for (int i = 0; i < 8; i++) tail[blocks * 64 - 8 + i] = (unsigned char)(bits >> 8 * (big_endian ? 7 - i : i));
	return blocks;
}

void rap_sha256(const void *data, size_t len, unsigned char out[32])
{
	uint32_t h[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
	unsigned char tail[128];
	const unsigned char *p = data;
	for (size_t i = 0; i < len / 64; i++) sha256_block(h, p + i * 64);
	const int n = last_blocks(p, len, tail, 1);
	for (int i = 0; i < n; i++) sha256_block(h, tail + i * 64);
	for (int i = 0; i < 32; i++) out[i] = (unsigned char)(h[i / 4] >> (24 - 8 * (i % 4)));
}

void rap_md5(const void *data, size_t len, unsigned char out[16])
{
	uint32_t h[4] = { 0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476 };
	unsigned char tail[128];
	const unsigned char *p = data;
	for (size_t i = 0; i < len / 64; i++) md5_block(h, p + i * 64);
	const int n = last_blocks(p, len, tail, 0);
	for (int i = 0; i < n; i++) md5_block(h, tail + i * 64);
	for (int i = 0; i < 16; i++) out[i] = (unsigned char)(h[i / 4] >> 8 * (i % 4));
}

void rap_hmac_sha256(const void *key, size_t klen, const void *data, size_t len, unsigned char out[32])
{
	unsigned char k[64] = { 0 }, inner[32], o[96];
	if (klen > 64) rap_sha256(key, klen, k);
	else memcpy(k, key, klen);
	unsigned char *b = malloc(64 + len);
	if (!b) {
		memset(out, 0, 32);
		return;
	}
	for (int i = 0; i < 64; i++) b[i] = k[i] ^ 0x36;
	memcpy(b + 64, data, len);
	rap_sha256(b, 64 + len, inner);
	free(b);
	for (int i = 0; i < 64; i++) o[i] = k[i] ^ 0x5c;
	memcpy(o + 64, inner, 32);
	rap_sha256(o, sizeof o, out);
}

void rap_hex(const unsigned char *in, size_t n, char *out)
{
	static const char hex[] = "0123456789abcdef";
	for (size_t i = 0; i < n; i++) {
		out[i * 2] = hex[in[i] >> 4];
		out[i * 2 + 1] = hex[in[i] & 15];
	}
	out[n * 2] = 0;
}

void rap_base64(const unsigned char *in, size_t n, char *out)
{
	static const char abc[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	size_t o = 0;
	for (size_t i = 0; i < n; i += 3) {
		const uint32_t v = (uint32_t)in[i] << 16 | (i + 1 < n ? (uint32_t)in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
		out[o++] = abc[v >> 18];
		out[o++] = abc[v >> 12 & 63];
		out[o++] = i + 1 < n ? abc[v >> 6 & 63] : '=';
		out[o++] = i + 2 < n ? abc[v & 63] : '=';
	}
	out[o] = 0;
}

void rap_award_check(long long id, const char *user, long late, char *out)
{
	char b[400];
	unsigned char d[16];
	int n = snprintf(b, sizeof b, "%lld%.200s0", id, user);
	if (late > 0) n += snprintf(b + n, sizeof b - (size_t)n, "%lld%ld", id, late);
	rap_md5(b, (size_t)n, d);
	rap_hex(d, sizeof d, out);
}

/* ---- IDs ---- */

void rap_ids_free(struct rap_ids *s)
{
	free(s->v);
	memset(s, 0, sizeof *s);
}

int rap_ids_has(const struct rap_ids *s, long long id)
{
	for (int i = 0; i < s->n; i++)
		if (s->v[i] == id) return 1;
	return 0;
}

void rap_ids_add(struct rap_ids *s, long long id)
{
	if (id <= 0 || id == RAP_WARNING_ID || rap_ids_has(s, id)) return;
	if (s->n == s->cap) {
		const int cap = s->cap ? s->cap * 2 : 64;
		long long *v = realloc(s->v, (size_t)cap * sizeof *v);
		if (!v) return;
		s->v = v;
		s->cap = cap;
	}
	s->v[s->n++] = id;
}

/* ---- JSON ---- */

/* body tokenised: 0 with j->tok malloc'd (free it), or -1. Every token but the first follows one of , : [ or {. */
static int parse(const char *body, size_t len, struct ssj *j)
{
	size_t n = 2;
	for (size_t i = 0; i < len; i++) n += body[i] == ',' || body[i] == ':' || body[i] == '[' || body[i] == '{';
	struct ssj_tok *tok = malloc(n * sizeof *tok);
	if (!tok) return -1;
	if (ssj_parse(j, body, len, tok, (int)n) || tok[0].type != SSJ_OBJECT) {
		free(tok);
		return -1;
	}
	return 0;
}

static int is_true(const struct ssj *j, int t) { return t >= 0 && j->tok[t].type == SSJ_PRIM && j->text[j->tok[t].start] == 't'; }

void rap_reply_read(const char *body, size_t len, struct rap_reply *r)
{
	struct ssj j;
	memset(r, 0, sizeof *r);
	if (!body || parse(body, len, &j)) return;
	r->json = 1;
	r->success = is_true(&j, ssj_get(&j, 0, "Success"));
	ssj_str(&j, ssj_get(&j, 0, "Code"), r->code, sizeof r->code);
	ssj_str(&j, ssj_get(&j, 0, "Error"), r->error, sizeof r->error);
	free(j.tok);
}

int rap_top(const char *body, size_t len, const char *key, char *out, size_t cap)
{
	struct ssj j;
	out[0] = 0;
	if (parse(body, len, &j)) return 0;
	const int n = ssj_str(&j, ssj_get(&j, 0, key), out, cap);
	free(j.tok);
	return n >= 0;
}

struct buf {
	char *b;
	size_t n, cap;
	int bad;
};

static void put(struct buf *o, const char *s, size_t n)
{
	if (o->bad) return;
	if (o->n + n + 1 > o->cap) {
		const size_t cap = (o->n + n + 1) * 2;
		char *b = realloc(o->b, cap);
		if (!b) {
			o->bad = 1;
			return;
		}
		o->b = b;
		o->cap = cap;
	}
	memcpy(o->b + o->n, s, n);
	o->n += n;
	o->b[o->n] = 0;
}

static char *done(struct buf *o)
{
	if (!o->bad) return o->b;
	free(o->b);
	return NULL;
}

/* Whether an achievement stays: core only in an achievementsets reply (no Flags: core), never the warning. */
static int stays(const struct ssj *j, int t, int core_only)
{
	long long v;
	if (j->tok[t].type != SSJ_OBJECT) return 0;
	if (!ssj_long(j, ssj_get(j, t, "ID"), &v) && v == RAP_WARNING_ID) return 0;
	return !core_only || ssj_long(j, ssj_get(j, t, "Flags"), &v) || v == RAP_FLAG_CORE;
}

/* Copies body from *at up to the array arr, then arr with only the items that stay; *at after it. */
static void copy_kept(const struct ssj *j, int arr, int core_only, struct buf *o, size_t *at)
{
	if (arr < 0 || j->tok[arr].type != SSJ_ARRAY) return;
	put(o, j->text + *at, (size_t)j->tok[arr].start - *at);
	put(o, "[", 1);
	int first = 1, t = arr + 1;
	for (int i = 0; i < j->tok[arr].count; i++, t = j->tok[t].next) {
		if (!stays(j, t, core_only)) continue;
		if (!first) put(o, ",", 1);
		first = 0;
		put(o, j->text + j->tok[t].start, (size_t)(j->tok[t].end - j->tok[t].start));
	}
	put(o, "]", 1);
	*at = (size_t)j->tok[arr].end;
}

char *rap_filter_defs(const char *body, size_t len, size_t *outlen)
{
	struct ssj j;
	struct buf o = { 0 };
	size_t at = 0;
	if (parse(body, len, &j)) return NULL;
	const int sets = ssj_get(&j, 0, "Sets");
	if (sets >= 0 && j.tok[sets].type == SSJ_ARRAY) {
		int t = sets + 1;
		for (int i = 0; i < j.tok[sets].count; i++, t = j.tok[t].next) copy_kept(&j, ssj_get(&j, t, "Achievements"), 1, &o, &at);
	} else {
		copy_kept(&j, ssj_path(&j, 0, "PatchData", "Achievements", NULL), 0, &o, &at);
	}
	put(&o, body + at, len - at);
	free(j.tok);
	*outlen = o.n;
	return done(&o);
}

static void read_ids(const struct ssj *j, int arr, struct rap_ids *s)
{
	if (arr < 0 || j->tok[arr].type != SSJ_ARRAY) return;
	int t = arr + 1;
	for (int i = 0; i < j->tok[arr].count; i++, t = j->tok[t].next) {
		long long id;
		if (!ssj_long(j, j->tok[t].type == SSJ_OBJECT ? ssj_get(j, t, "ID") : t, &id)) rap_ids_add(s, id);
	}
}

int rap_unlocks_read(const char *body, size_t len, struct rap_ids *soft, struct rap_ids *hard)
{
	struct ssj j;
	if (parse(body, len, &j)) return -1;
	read_ids(&j, ssj_get(&j, 0, "Unlocks"), soft);
	read_ids(&j, ssj_get(&j, 0, "UserUnlocks"), soft);
	read_ids(&j, ssj_get(&j, 0, "HardcoreUnlocks"), hard);
	free(j.tok);
	return 0;
}

static void put_ids(struct buf *o, const struct rap_ids *s, long long when)
{
	char b[80];
	put(o, "[", 1);
	for (int i = 0; i < s->n; i++) {
		const int n = when ? snprintf(b, sizeof b, "%s{\"ID\":%lld,\"When\":%lld}", i ? "," : "", s->v[i], when)
		                   : snprintf(b, sizeof b, "%s%lld", i ? "," : "", s->v[i]);
		put(o, b, (size_t)n);
	}
	put(o, "]", 1);
}

static void puts_(struct buf *o, const char *s) { put(o, s, strlen(s)); }

char *rap_unlocks_text(const struct rap_ids *soft, const struct rap_ids *hard)
{
	struct buf o = { 0 };
	puts_(&o, "{\"Success\":true,\"UserUnlocks\":");
	put_ids(&o, soft, 0);
	puts_(&o, ",\"HardcoreUnlocks\":");
	put_ids(&o, hard, 0);
	puts_(&o, "}");
	return done(&o);
}

char *rap_session_text(const struct rap_ids *soft, const struct rap_ids *hard, long long now)
{
	struct buf o = { 0 };
	char b[64];
	puts_(&o, "{\"Success\":true,\"HardcoreUnlocks\":");
	put_ids(&o, hard, now);
	puts_(&o, ",\"Unlocks\":");
	put_ids(&o, soft, now);
	snprintf(b, sizeof b, ",\"ServerNow\":%lld}", now);
	puts_(&o, b);
	return done(&o);
}

/* ---- pictures ---- */

/* media as JSON may write it: plain, and with each '/' escaped. */
static void escaped(const char *media, char *out, size_t cap)
{
	size_t o = 0;
	for (; *media && o + 3 < cap; media++) {
		if (*media == '/') out[o++] = '\\';
		out[o++] = *media;
	}
	out[o] = 0;
}

/* The next string of body that starts with media: where media starts, or NULL; *n its length there. */
static const char *next_media(const char *p, const char *plain, const char *esc, size_t *n)
{
	while ((p = strchr(p, '"')) != NULL) {
		p++;
		if (!strncmp(p, plain, strlen(plain))) *n = strlen(plain);
		else if (!strncmp(p, esc, strlen(esc))) *n = strlen(esc);
		else continue;
		return p;
	}
	return NULL;
}

char *rap_images_move(const char *body, const char *media, const char *base)
{
	char esc[200];
	struct buf o = { 0 };
	size_t n;
	const char *at = body, *p;
	escaped(media, esc, sizeof esc);
	while ((p = next_media(at, media, esc, &n)) != NULL) {
		put(&o, at, (size_t)(p - at));
		puts_(&o, base);
		at = p + n;
	}
	puts_(&o, at);
	return done(&o);
}

int rap_images_list(const char *body, const char *media, char **out, int max)
{
	char esc[200], path[128];
	size_t n;
	int count = 0;
	escaped(media, esc, sizeof esc);
	for (const char *p = body; count < max && (p = next_media(p, media, esc, &n)) != NULL;) {
		size_t o = 0;
		for (p += n; *p && *p != '"' && *p != '?' && o + 1 < sizeof path; p++)
			if (*p != '\\') path[o++] = *p;
		path[o] = 0;
		if (!rap_image_path_ok(path)) continue;
		int seen = 0;
		for (int i = 0; i < count && !seen; i++) seen = !strcmp(out[i], path);
		if (!seen && (out[count] = strdup(path)) != NULL) count++;
	}
	return count;
}

int rap_image_path_ok(const char *path)
{
	static const char *const roots[] = { "/Badge/", "/Images/", "/UserPic/" };
	for (size_t i = 0; i < sizeof roots / sizeof roots[0]; i++) {
		const size_t k = strlen(roots[i]);
		if (strncmp(path, roots[i], k)) continue;
		const char *f = path + k;
		if (!*f || *f == '.' || strlen(f) > 80) return 0;
		for (; *f; f++)
			if (!((*f >= 'a' && *f <= 'z') || (*f >= 'A' && *f <= 'Z') || (*f >= '0' && *f <= '9') || *f == '_' || *f == '-' || *f == '.'))
				return 0;
		return 1;
	}
	return 0;
}

void rap_json_escape(const char *s, char *out, size_t cap)
{
	size_t o = 0;
	for (; *s && o + 7 < cap; s++) {
		const unsigned char c = (unsigned char)*s;
		if (c == '"' || c == '\\') out[o++] = '\\';
		if (c < 0x20) o += (size_t)snprintf(out + o, cap - o, "\\u%04x", c);
		else out[o++] = (char)c;
	}
	out[o] = 0;
}
