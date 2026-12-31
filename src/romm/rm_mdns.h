/* SPDX-License-Identifier: GPL-3.0-or-later */
/* pp-romm: a home server's .local name looked up by multicast DNS (RFC 6762, a one-shot query): the image's C library
 * asks only the router's DNS. */
#ifndef PP_RM_MDNS_H
#define PP_RM_MDNS_H

#include <stddef.h>

/* host's IPv4 address into out ("192.168.1.5"): 0, or -1 after about two seconds without an answer. */
int rm_mdns(const char *host, char *out, size_t cap);
/* Pure (unit tests): the query for host into q, its length or -1; the address an answer (n bytes) has for host. */
int rm_mdns_query(const char *host, unsigned char *q, size_t cap);
int rm_mdns_answer(const unsigned char *a, size_t n, const char *host, char *out, size_t cap);

#endif
