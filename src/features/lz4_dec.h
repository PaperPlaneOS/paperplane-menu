/* PaperPlane menu: LZ4 block decoding for the Art Book Next screen's files (gfx.c). GPL-2.0-only, see
 * LICENSE; the decoder itself is lz4_block.inc's (BSD-2-Clause). */
#ifndef PP_LZ4_DEC_H
#define PP_LZ4_DEC_H
/* Decodes one LZ4 block of src_len bytes into at most dst_len bytes: the bytes written, or < 0 for
 * damaged input. Never reads or writes outside the two buffers. */
int pp_lz4_decode(const void *src, int src_len, void *dst, int dst_len);
#endif
