/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: a cover in the cover cache (covers.h), a .ppc file, written by the media helper (pp-media, the "C"
 * request of media_proto.h) and read by the menu. Header only: no I/O.
 *
 *   0   8   "PPCOVR1\0"
 *   8   8   the source picture's size in bytes (u64, little-endian)
 *   16  8   the source picture's modification time, seconds (u64)
 *   24  4   flags: PPC_NONE, the source could not be decoded (nothing follows)
 *   28  4   zero
 *   32  ... a PPIMGZ1 picture (gfx.h pp_img_from): premultiplied 0xAARRGGBB, LZ4 HC; opaque (over black), or with the
 *           picture's own alpha where the request keeps it (cut by a mask, rounded corners clear)
 *
 * The picture's size: fill, exactly the request's w x h (cropped at the anchor); fit and contain, the whole picture
 * fitted inside w x h (the menu draws the panel colour round a fit one, nothing round a contain one); natural, exactly
 * h high and as wide as the picture's own shape at that height, at most w (a wider picture is fitted inside w x h and
 * letterboxed to h: black, or clear with alpha kept). With a mask, fit and contain are placed on a clear w x h. */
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

/* Rounded corners of radius r on the rectangle x, y, w, h of a premultiplied 0xAARRGGBB picture (stride pixels a
 * row): the pixels outside each corner's quarter circle made clear, its edge anti-aliased (4 x 4 samples a pixel).
 * Used where covers and default labels are made (the media helper, the theme converter). */
static inline int ppc_corner_cover(int r, int dx, int dy)
{
	/* Pixel (dx, dy) of an r x r corner square whose circle's centre is at (r, r): samples inside, 0..16. */
	int n = 0;
	for (int sy = 0; sy < 4; sy++)
		for (int sx = 0; sx < 4; sx++) {
			const long ax = 8L * r - (8L * dx + 2 * sx + 1), ay = 8L * r - (8L * dy + 2 * sy + 1);
			if (ax <= 0 || ay <= 0 || ax * ax + ay * ay <= 64L * r * r) n++;
		}
	return n;
}

static inline void ppc_round_corners(uint32_t *px, int stride, int x, int y, int w, int h, int r)
{
	if (r > w / 2) r = w / 2;
	if (r > h / 2) r = h / 2;
	for (int dy = 0; dy < r; dy++)
		for (int dx = 0; dx < r; dx++) {
			const uint32_t c = (uint32_t)ppc_corner_cover(r, dx, dy);
			if (c == 16) continue;
			uint32_t *p[4] = { px + (size_t)(y + dy) * stride + x + dx, px + (size_t)(y + dy) * stride + x + w - 1 - dx,
			                   px + (size_t)(y + h - 1 - dy) * stride + x + dx, px + (size_t)(y + h - 1 - dy) * stride + x + w - 1 - dx };
			for (int k = 0; k < 4; k++) {
				uint32_t v = *p[k], o = 0;
				for (int b = 0; b < 32; b += 8) o |= (((v >> b & 255) * c + 8) / 16) << b;
				*p[k] = o;
			}
		}
}

/* Row y's part of a w x h rectangle with corners of radius r, as a run lo..hi (hi exclusive): the pixels whose centre
 * is inside the rounded shape (the menu's runs for a clip and the panel colour, without a test per pixel). */
static inline void ppc_round_run(int r, int w, int h, int y, int *lo, int *hi)
{
	if (r > w / 2) r = w / 2;
	if (r > h / 2) r = h / 2;
	*lo = 0;
	*hi = w;
	const int dy = y < r ? y : y >= h - r ? h - 1 - y : -1;
	if (dy < 0) return;
	int dx = 0;
	const long ay = 2L * r - (2L * dy + 1);
	while (dx < r) {
		const long ax = 2L * r - (2L * dx + 1);
		if (ax * ax + ay * ay <= 4L * r * r) break;
		dx++;
	}
	*lo = dx;
	*hi = w - dx;
}

#endif
