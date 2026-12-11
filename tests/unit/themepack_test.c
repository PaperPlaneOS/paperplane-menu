/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: themepack. */
#include "themefile.h"
#include "themepack.h"
#include "systems.h"
#include "unit.h"

/* A theme's pack (src/features/themepack.h): a small one made here, each kind of damage refused; then the shipped
 * ones when built (out/theme/<name>, python3 -I scripts/build_theme.py). */
static void put32(uint8_t *b, uint32_t v) { b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); b[2] = (uint8_t)(v >> 16); b[3] = (uint8_t)(v >> 24); }

static size_t make_pack(uint8_t *b, const char *const *names, const uint32_t *lens, int n)
{
	size_t at = TP_HEAD + (size_t)TP_ENTRY * n;
	memset(b, 0, at);
	memcpy(b, "PPPACK1\0", 8);
	put32(b + 8, (uint32_t)n);
	for (int i = 0; i < n; i++) {
		uint8_t *e = b + TP_HEAD + (size_t)TP_ENTRY * i;
		memcpy(e, names[i], strlen(names[i]));
		put32(e + TP_NAME, (uint32_t)at);
		put32(e + TP_NAME + 4, lens[i]);
		memset(b + at, 'a' + i, lens[i]);
		at += lens[i];
	}
	put32(b + 12, (uint32_t)at);
	return at;
}

void test_themepack(void)
{
	static struct tp_pack p;
	static uint8_t good[4096], b[4096];
	char why[100] = "";
	static const char *const names[] = { "fonts/light-16.ppf", "art/480/GBA.ppz", "logo/640x480/GBA.ppz" };
	static const uint32_t lens[] = { 5, 7, 3 };
	const size_t len = make_pack(good, names, lens, 3);
	CHECK_EQ(tp_index(&p, good, len, len, why, sizeof why), 0);
	CHECK_EQ(p.n, 3);
	const struct tp_item *it = tp_find(&p, "art/480/GBA.ppz");
	CHECK(it && it->off == TP_HEAD + 3 * TP_ENTRY + 5 && it->len == 7 && good[it->off] == 'b' && good[it->off + 6] == 'b');
	CHECK(tp_find(&p, "art/480/NES.ppz") == NULL && tp_find(&p, "art/480/GBA") == NULL);
	/* Damage, one kind at a time: each refused, with a reason, and nothing kept. */
	for (int k = 0; k < 15; k++) {
		size_t l = len, fsize = len;
		memcpy(b, good, len);
		uint8_t *e1 = b + TP_HEAD + TP_ENTRY; /* the second entry */
		switch (k) {
		case 0: b[3] = 'Q'; break;                                  /* not a pack */
		case 1: put32(b + 8, 0); break;                             /* no items */
		case 2: put32(b + 8, TP_MAX_ITEMS + 1); break;              /* too many */
		case 3: fsize = len + 1; break;                             /* the file longer than it says */
		case 4: fsize = len - 1; l = len - 1; break;                /* cut short */
		case 5: l = TP_HEAD + TP_ENTRY; break;                      /* the index not all read */
		case 6: memset(e1, 0, TP_NAME); break;                      /* no name */
		case 7: e1[3] = ' '; break;                                 /* a character not in names */
		case 8: e1[TP_NAME - 1] = 'x'; break;                       /* not NULs after the name */
		case 9: memset(e1, 'x', TP_NAME); break;                    /* no NUL */
		case 10: put32(e1 + TP_NAME, TP_HEAD + 3 * TP_ENTRY + 4); break;  /* overlapping the one before */
		case 11: put32(e1 + TP_NAME + 4, 0); break;                 /* empty */
		case 12: put32(e1 + TP_NAME + 4, 6); break;                 /* a gap after it */
		case 13: memcpy(e1, names[0], strlen(names[0]) + 1); memset(e1 + strlen(names[0]), 0, TP_NAME - strlen(names[0])); break;  /* twice */
		case 14: put32(b + TP_HEAD + 2 * TP_ENTRY + TP_NAME + 4, 0xfffffff0u); break; /* past the end */
		}
		why[0] = 0;
		int r = tp_index(&p, b, l, fsize, why, sizeof why);
		CHECK_EQ(r, -1);
		if (r == 0) fprintf(stderr, "pack damage %d not refused\n", k);
		CHECK(why[0] != 0 && p.n == 0 && tp_find(&p, names[0]) == NULL);
	}
	/* Cut short anywhere: refused. */
	for (size_t cut = 0; cut < len; cut++) CHECK_EQ(tp_index(&p, good, cut, cut, why, sizeof why), -1);
	/* Files: missing; the good one; read back; cut short on disk. */
	CHECK_EQ(tp_open(&p, "/nonexistent/640x480.pack", why, sizeof why), -1);
	CHECK_EQ(p.fd, -1);
	char path[512];
	snprintf(path, sizeof path, "%s/pp-unit-pack.pack", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
	FILE *f = fopen(path, "wb");
	CHECK(f != NULL);
	if (f) {
		fwrite(good, 1, len, f);
		fclose(f);
		CHECK_EQ(tp_open(&p, path, why, sizeof why), 0);
		uint8_t *got = tp_read(&p, tp_find(&p, "logo/640x480/GBA.ppz"));
		CHECK(got && !memcmp(got, "ccc", 3));
		free(got);
		CHECK(tp_read(&p, NULL) == NULL);
		tp_close(&p);
		CHECK(p.fd == -1 && p.n == 0);
		f = fopen(path, "wb");
		if (f) { fwrite(good, 1, len - 1, f); fclose(f); }
		CHECK_EQ(tp_open(&p, path, why, sizeof why), -1);
		CHECK_EQ(p.fd, -1);
		unlink(path);
	}
	/* The shipped packs, when built: every font at both text sizes, and every entry's pictures, are in each. */
	const char *root = getenv("PP_SRC_ROOT") ? getenv("PP_SRC_ROOT") : ".";
	static const char *const themes[] = { "art-book-next", "pixel" };
	static const int sizes[][2] = { { 720, 540 }, { 640, 480 }, { 720, 480 }, { 720, 720 }, { 854, 480 }, { 960, 720 }, { 1024, 768 } };
	int found = 0;
	for (size_t th = 0; th < sizeof themes / sizeof themes[0]; th++) {
		struct tf_theme t;
		snprintf(path, sizeof path, "%s/themes/%s/theme.txt", root, themes[th]);
		if (tf_load(&t, path, why, sizeof why)) { CHECK(0); return; }
		const int row = t.g[TF_LAYOUT] == TF_LAYOUT_ROW;
		for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
			char rel[100], name[100];
			const int w = sizes[i][0], h = sizes[i][1];
			const struct tf_shape *sh = tf_shape_for(&t, w, h);
			CHECK(sh != NULL);
			if (!sh) continue;
			tf_path(t.s[TF_FILES_PACK], w, h, NULL, NULL, 0, rel, sizeof rel);
			snprintf(path, sizeof path, "%s/out/theme/%s/%s", root, themes[th], rel);
			if (access(path, F_OK)) continue;
			found++;
			CHECK_EQ(tp_open(&p, path, why, sizeof why), 0);
			for (int r = 0; r < TF_ROLES; r++)
				for (int large = 0; large < 2; large++) {
					tf_path(t.s[TF_FILES_FONT], w, h, NULL, t.s[TF_FONT_FACE + r],
					        tf_of(sh->v[(large ? TF_FONT_SIZE_LARGE : TF_FONT_SIZE) + r], h), name, sizeof name);
					CHECK(tp_find(&p, name) != NULL);
				}
			const int pics[2] = { row ? TF_FILES_ICON : TF_FILES_ART, row ? TF_FILES_ICON_SELECTED : TF_FILES_LOGO };
			if (row) {
				tf_path(t.s[TF_FILES_BACKGROUND], w, h, NULL, NULL, 0, name, sizeof name);
				CHECK(tp_find(&p, name) != NULL);
			}
			for (int k = 0; k < 2; k++) {
				tf_path(t.s[pics[0]], w, h, t.s[k ? TF_FILES_SETTINGS : TF_FILES_FALLBACK], NULL, 0, name, sizeof name);
				CHECK(tp_find(&p, name) != NULL);
			}
			for (int s = 0; s < pp_system_count; s++)
				for (int k = 0; k < 2; k++) {
					tf_path(t.s[pics[k]], w, h, pp_systems[s].folder, NULL, 0, name, sizeof name);
					CHECK(tp_find(&p, name) != NULL);
				}
			tp_close(&p);
		}
	}
	if (!found) fprintf(stderr, "test_themepack: no packs built (python3 -I scripts/build_theme.py): the shipped ones not checked\n");
}
