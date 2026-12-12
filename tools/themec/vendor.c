/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane theme converter: the vendored decoders (third_party/stb, pinned in third_party/pins.json), compiled
 * here once with the converter's settings. stb_image decodes PNG and JPEG only, from memory, without SIMD, so the
 * pixels are the same on every machine; stb_truetype reads the theme's fonts. Both read untrusted files: the converter
 * runs as its own process, and checks sizes before calling them. */
#include <stdlib.h>

#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_NO_SIMD
#define STBI_MAX_DIMENSIONS 8192
#define STBI_ASSERT(x) ((void)0)
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#define STBTT_assert(x) ((void)0)
#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

#include "tc_vendor.h"

unsigned char *tc_stbi_load(const unsigned char *buf, int len, int *w, int *h)
{
	int n;
	return stbi_load_from_memory(buf, len, w, h, &n, 4);
}

void tc_stbi_free(void *p) { stbi_image_free(p); }

const char *tc_stbi_why(void) { return stbi_failure_reason(); }
