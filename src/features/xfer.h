/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: PaperPlane's file transfer server as the menu reads it: run/ppxfer/summary
 * (written by PaperPlane's ppxfer and ppxferd). Pure: tests/unit/xfer_test.c. */
#ifndef PP_XFER_H
#define PP_XFER_H

#include <stddef.h>

/* run/ppxfer/summary, as ppxferd and ppxfer write it. */
enum pp_xfer_state { XFER_OFF = 0, XFER_STARTING, XFER_ON, XFER_FAILED };
struct pp_xfer_summary {
	int valid;
	int state;          /* enum pp_xfer_state */
	char url[64];
	char user[40];
	char error[32];
	int clients, uploading;
	char upload_name[256];
	unsigned long long upload_done, upload_total; /* total 0: not known (a chunked upload) */
	unsigned uploads;
};
/* Pure. key=value lines; unknown keys left. Returns 0. */
int pp_xfer_parse_summary(const char *text, size_t len, struct pp_xfer_summary *out);

/* The QR code's login token (run/ppxfer/token, made by PaperPlane's ppxfer start with the password):
 * exactly this many lowercase letters and digits (Crockford's 32). */
#define PP_XFER_TOKEN_LEN 16
/* Pure. What the QR code says: url with "?k=" and the token (opening it logs the browser in), or
 * url alone when there is no token of that form (a base without it: the password login). 1 when
 * the token is in it, 0 when not, -1 when it does not fit in cap (out then empty). */
int pp_xfer_qr_text(const char *url, const char *token, char *out, size_t cap);

#endif
