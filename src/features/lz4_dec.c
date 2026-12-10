/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: LZ4 block decoding (lz4_dec.h). The decoder is src/features/lz4_block.inc, a verbatim copy of
 * PaperPlane's tools/uboot-lz4-host/u-boot/lib/lz4.c (LZ4 by Yann Collet, BSD-2-Clause per its SPDX line; U-Boot tree
 * lcdyk0517/Clone-u-boot dd9a5b9; SHA-256 6d9170bb...31eda); this file is its glue, as U-Boot's
 * lib/lz4_wrapper.c is. */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "lz4_dec.h"

typedef uint8_t BYTE;
typedef uint16_t U16;
typedef uint32_t U32;
typedef int32_t S32;
typedef uint64_t U64;
/* The decoder steps a pointer back by a size_t that holds a negative number (match -= dec64, an
 * old LZ4 idiom, later rewritten upstream): well defined in practice on these targets, and reported by
 * the host build's undefined-behaviour checker. Not checked there. */
#if defined(__clang__)
#define FORCE_INLINE static inline __attribute__((always_inline, no_sanitize("pointer-overflow")))
#else
#define FORCE_INLINE static inline __attribute__((always_inline))
#endif
#ifndef likely
#define likely(x) __builtin_expect(!!(x), 1)
#define unlikely(x) __builtin_expect(!!(x), 0)
#endif
static U16 LZ4_readLE16(const void *src) { U16 v; memcpy(&v, src, 2); return v; } /* little-endian targets only */
static void LZ4_copy4(void *dst, const void *src) { memcpy(dst, src, 4); }
static void LZ4_copy8(void *dst, const void *src) { memcpy(dst, src, 8); }

#include "lz4_block.inc"

int pp_lz4_decode(const void *src, int src_len, void *dst, int dst_len)
{
	if (src_len <= 0 || dst_len <= 0) return -1;
	return LZ4_decompress_generic(src, dst, src_len, dst_len, endOnInputSize, full, 0, noDict, dst, NULL, 0);
}
