/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: a cover in the cover cache (covers.h), a .ppc file, written by the media helper (pp-media, the "C"
 * request of media_proto.h) and read by the menu. Header only: no I/O.
 *
 *   0   8   "PPCOVR1\0"
 *   8   8   the source picture's size in bytes (u64, little-endian)
 *   16  8   the source picture's modification time, seconds (u64)
 *   24  4   flags: PPC_NONE, the source could not be decoded (nothing follows)
 *   28  4   zero
 *   32  ... a PPIMGZ1 picture (gfx.h pp_img_from): opaque, premultiplied 0xAARRGGBB, LZ4 HC
 *
 * The picture's size: fill, exactly the request's w x h (cropped at the anchor); fit, the whole picture fitted inside
 * w x h (the menu draws the panel colour round it); natural, exactly h high and as wide as the picture's own shape at
 * that height, at most w (a wider picture is fitted inside w x h and letterboxed in black to h). */
#ifndef PP_PPC_H
#define PP_PPC_H

#include <stdint.h>
#include <string.h>

#define PPC_MAGIC "PPCOVR1\0"
#define PPC_HEAD 32
#define PPC_NONE 1u
/* A .ppc larger than this is not written (DESIGN: a single cover over 1 MB). */
#define PPC_MAX_BYTES (1u << 20)

struct ppc_head { uint64_t src_size, src_mtime; uint32_t flags; };

static inline uint64_t ppc_get64(const uint8_t *p)
{
	uint64_t v = 0;
	for (int i = 7; i >= 0; i--) v = v << 8 | p[i];
	return v;
}

static inline void ppc_put64(uint8_t *p, uint64_t v)
{
	for (int i = 0; i < 8; i++, v >>= 8) p[i] = (uint8_t)v;
}

/* The header's 32 bytes from h. */
static inline void ppc_head_write(uint8_t *out, const struct ppc_head *h)
{
	memset(out, 0, PPC_HEAD);
	memcpy(out, PPC_MAGIC, 8);
	ppc_put64(out + 8, h->src_size);
	ppc_put64(out + 16, h->src_mtime);
	out[24] = (uint8_t)h->flags;
	out[25] = (uint8_t)(h->flags >> 8);
	out[26] = (uint8_t)(h->flags >> 16);
	out[27] = (uint8_t)(h->flags >> 24);
}

/* The header read back: 0, or -1 (not a .ppc, unknown flags, or a body where PPC_NONE says none). */
static inline int ppc_head_read(const uint8_t *b, uint64_t len, struct ppc_head *h)
{
	if (len < PPC_HEAD || memcmp(b, PPC_MAGIC, 8)) return -1;
	h->src_size = ppc_get64(b + 8);
	h->src_mtime = ppc_get64(b + 16);
	h->flags = (uint32_t)b[24] | (uint32_t)b[25] << 8 | (uint32_t)b[26] << 16 | (uint32_t)b[27] << 24;
	if (h->flags & ~PPC_NONE) return -1;
	if (b[28] | b[29] | b[30] | b[31]) return -1;
	if ((h->flags & PPC_NONE) ? len != PPC_HEAD : len <= PPC_HEAD) return -1;
	return 0;
}

/* A mask for the cover cache's covers (the media helper's "C" request, media_proto.h): the frame's mask over the cover
 * window, written by the menu on tmpfs:
 *   0   8   "PPMASK1\0"
 *   8   4   w (u32, little-endian), the request's w
 *   12  4   h (u32), the request's h
 *   16  w*h alpha bytes, row by row: 255 the cover shows, 0 it does not */
#define PPC_MASK_MAGIC "PPMASK1\0"
#define PPC_MASK_HEAD 16

#endif
