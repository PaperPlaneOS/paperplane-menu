/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane theme converter: the picture decoder's entry points (vendor.c). */
#ifndef TC_VENDOR_H
#define TC_VENDOR_H

/* A PNG or JPEG in memory as 8-bit RGBA, w x h, or NULL (tc_stbi_why says why). Free with tc_stbi_free. */
unsigned char *tc_stbi_load(const unsigned char *buf, int len, int *w, int *h);
void tc_stbi_free(void *p);
const char *tc_stbi_why(void);

#endif
