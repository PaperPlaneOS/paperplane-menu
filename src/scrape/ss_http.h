/* SPDX-License-Identifier: GPL-3.0-or-later */
/* pp-scrape and pp-raproxy: HTTPS requests by the image's curl (/usr/bin/curl, OpenSSL, the system's CA bundle).
 *
 * curl runs as a child in its program's process group (the menu's SIGSTOP and SIGCONT reach it too) with a fixed
 * environment and no curlrc; the whole request, URL and output file included, goes to it as a config on its standard
 * input, so no password is ever in a command line (/proc/<pid>/cmdline). Only HTTPS, redirects included, with the
 * certificate checked. Its result comes back on its standard output (-w): the status, the bytes and the type. */
#ifndef PP_SS_HTTP_H
#define PP_SS_HTTP_H

#include <stdint.h>

struct ss_http_cfg {
	const char *curl;     /* the program */
	const char *cacert;   /* the CA bundle */
	const char *agent;    /* User-Agent */
	long long speed_kb;   /* the account's download speed, KB/s (0: none) */
	int connect_s;        /* the longest a connection may take to open, seconds (0: 15) */
	int idle;             /* 1: at the lowest priority, processor and card, behind a game that is starting */
};

struct ss_http {
	int curl_rc;        /* curl's exit status; -1 when it could not run or was killed */
	int code;           /* the HTTP status, 0 when none came */
	long long bytes;
	char type[64];      /* Content-Type, lower case, without parameters */
	int retry_after;    /* seconds, 0 when none */
};

/* GET url into the file out. max_time: seconds for the whole transfer; max_size: the largest body taken (0: no limit).
 * json: ask for a compressed reply. 0 when curl ran and ended (h says how), -1 when it could not run or was stopped. */
int ss_http_get(const struct ss_http_cfg *c, const char *url, const char *out, long max_time, long long max_size, int json,
                struct ss_http *h);
/* The same with a body to POST (post, a form; NULL: a GET), which goes to curl as the URL does. */
int ss_http_send(const struct ss_http_cfg *c, const char *url, const char *post, const char *out, long max_time, long long max_size,
                 int json, struct ss_http *h);
/* GET count URLs, each into its own file, one after another by one curl, which keeps its connection to a server. A file
 * that did not come whole is not there. curl's exit status (its last failure's), or -1 when it could not run. */
int ss_http_fetch(const struct ss_http_cfg *c, const char *const *urls, const char *const *outs, int count, long max_time,
                  long long max_size);
/* Ends every curl under way (SIGTERM): from a signal handler too. */
void ss_http_kill_all(void);

#endif
