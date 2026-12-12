/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: a theme's pack, <W>x<H>.pack in a built theme's folder: one file per screen size with the theme's
 * values, pictures and fonts in it, so the card opens one file for them, not one for each (on the RG SP each small file
 * cost up to ~20 ms at boot). Made by the theme converter (tools/themec); its items' names are in themev2.h.
 *
 * Format, little-endian:
 *   0    8       "PPPACK2\0" (2: the format's version)
 *   8    4       n, the number of items, 1..TP_MAX_ITEMS
 *   12   4       the file's size in bytes
 *   16   n x 64  the index, one entry an item: its name (TP_NAME bytes: 1..TP_NAME-1 of A-Z a-z 0-9 _ - . /,
 *                then NULs to the end), its offset and its length (4 bytes each)
 *   then the items back to back in the index's order, the first at 16 + 64 n, the last ending at the size.
 * An item is the values (themev2.h, PPTHM2), the meta text, or a PPIMGZ1, PPFONT1 or PPFONT2 file (gfx.h; LZ4 inside). Refused whole: a file shorter or
 * longer than the header says, n out of range, a name not as above or twice, an item empty, over
 * TP_MAX_ITEM or not where the one before it ended. The items' own contents are checked as they are
 * decoded (gfx.h). */
#ifndef PP_THEMEPACK_H
#define PP_THEMEPACK_H

#include <stddef.h>
#include <stdint.h>

#define TP_MAGIC "PPPACK2\0"
#define TP_MAX_ITEMS 512
#define TP_NAME 56
#define TP_HEAD 16
#define TP_ENTRY 64
#define TP_MAX_ITEM (16u << 20)

struct tp_item { char name[TP_NAME]; uint32_t off, len; };
struct tp_pack {
	int fd;     /* -1: closed */
	int n;
	uint32_t size;
	struct tp_item item[TP_MAX_ITEMS];
};

/* The header and index from the file's first len bytes (all of them, or at least TP_HEAD + TP_ENTRY n),
 * for a file of file_size bytes. 0, or -1 with p->n 0 and why set. Pure; p->fd is left as it is. */
int tp_index(struct tp_pack *p, const uint8_t *head, size_t len, uint64_t file_size, char *why, size_t whylen);
/* Opens the pack and reads its header and index in one read. 0, or -1 (closed, why set). */
int tp_open(struct tp_pack *p, const char *path, char *why, size_t whylen);
/* The item named so, or NULL. */
const struct tp_item *tp_find(const struct tp_pack *p, const char *name);
/* The item's bytes, read now from the open pack (malloc'd, it->len of them; the caller frees), or NULL. */
uint8_t *tp_read(const struct tp_pack *p, const struct tp_item *it);
void tp_close(struct tp_pack *p);

#endif
