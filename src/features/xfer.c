/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: PaperPlane's file transfer summary (xfer.h). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "xfer.h"

static int hexval(char c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

/* val into dst, cut to fit. */
static void set(char *dst, size_t cap, const char *val)
{
	size_t n = strlen(val);
	if (n >= cap) n = cap - 1;
	memcpy(dst, val, n);
	dst[n] = 0;
}

int pp_xfer_parse_summary(const char *text, size_t len, struct pp_xfer_summary *out)
{
	memset(out, 0, sizeof *out);
	out->valid = 1;
	const char *p = text, *end = text + len;
	while (p < end) {
		const char *nl = memchr(p, '\n', (size_t)(end - p));
		const char *le = nl ? nl : end;
		const char *eq = memchr(p, '=', (size_t)(le - p));
		if (eq) {
			size_t kl = (size_t)(eq - p), vl = (size_t)(le - eq - 1);
			const char *v = eq + 1;
			char val[600];
			if (vl >= sizeof val) vl = sizeof val - 1;
			memcpy(val, v, vl);
			val[vl] = 0;
#define KEY(k) (kl == sizeof(k) - 1 && !memcmp(p, k, kl))
			if (KEY("state")) {
				out->state = !strcmp(val, "on") ? XFER_ON : !strcmp(val, "starting") ? XFER_STARTING
				           : !strcmp(val, "failed") ? XFER_FAILED : XFER_OFF;
			} else if (KEY("url")) {
				set(out->url, sizeof out->url, val);
			} else if (KEY("user")) {
				set(out->user, sizeof out->user, val);
			} else if (KEY("error")) {
				set(out->error, sizeof out->error, val);
			} else if (KEY("clients")) {
				out->clients = atoi(val);
			} else if (KEY("uploading")) {
				out->uploading = atoi(val);
			} else if (KEY("upload_done")) {
				out->upload_done = strtoull(val, NULL, 10);
			} else if (KEY("upload_total")) {
				out->upload_total = strtoull(val, NULL, 10);
			} else if (KEY("uploads")) {
				out->uploads = (unsigned)strtoul(val, NULL, 10);
			} else if (KEY("upload_name_hex")) {
				size_t o = 0;
				for (size_t i = 0; i + 1 < vl && o + 1 < sizeof out->upload_name; i += 2) {
					int hi = hexval(val[i]), lo = hexval(val[i + 1]);
					if (hi < 0 || lo < 0) break;
					char ch = (char)(hi << 4 | lo);
					out->upload_name[o++] = ch ? ch : '?';
				}
				out->upload_name[o] = 0;
			}
#undef KEY
		}
		p = nl ? nl + 1 : end;
	}
	return 0;
}


int pp_xfer_qr_text(const char *url, const char *token, char *out, size_t cap)
{
	int ok = strlen(token) == PP_XFER_TOKEN_LEN;
	for (size_t i = 0; ok && i < PP_XFER_TOKEN_LEN; i++)
		ok = (token[i] >= '0' && token[i] <= '9') || (token[i] >= 'a' && token[i] <= 'z');
	/* Only after the server's root address: "http://IP/" or "http://IP:PORT/". */
	size_t ul = strlen(url);
	ok = ok && ul > 8 && url[ul - 1] == '/' && !strchr(url, '?');
	int n = ok ? snprintf(out, cap, "%s?k=%s", url, token) : snprintf(out, cap, "%s", url);
	if (n < 0 || (size_t)n >= cap) {
		if (cap) out[0] = 0;
		return -1;
	}
	return ok;
}
