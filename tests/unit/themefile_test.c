/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: themefile. */
#include "themefile.h"
#include "unit.h"

/* A carousel theme's file (src/features/themefile.h). The shipped ones, then each kind of refusal. */
static char *read_whole(const char *path, size_t *len)
{
	FILE *f = fopen(path, "rb");
	if (!f) return NULL;
	static char buf[65536];
	*len = fread(buf, 1, sizeof buf - 1, f);
	fclose(f);
	buf[*len] = 0;
	return buf;
}

static int tf_try(const char *text, char *why)
{
	struct tf_theme t;
	return tf_parse(&t, text, strlen(text), why, 120);
}

/* The file good with each pair's first text changed to its second: every one refused, with a reason, *t cleared. */
static void refused_with(const char *good, size_t len, const char *const (*bad)[2], size_t n)
{
	static char copy[TF_MAX_BYTES + 64];
	struct tf_theme t;
	char why[120];
	for (size_t i = 0; i < n; i++) {
		const char *at = strstr(good, bad[i][0]);
		CHECK(at != NULL);
		if (!at) { fprintf(stderr, "theme.txt has no: %s\n", bad[i][0]); continue; }
		size_t pre = (size_t)(at - good), oldn = strlen(bad[i][0]), newn = strlen(bad[i][1]);
		if (pre + newn + (len - pre - oldn) >= sizeof copy) { CHECK(0); continue; }
		memcpy(copy, good, pre);
		memcpy(copy + pre, bad[i][1], newn);
		memcpy(copy + pre + newn, at + oldn, len - pre - oldn);
		copy[pre + newn + len - pre - oldn] = 0;
		why[0] = 0;
		int r = tf_try(copy, why);
		CHECK_EQ(r, -1);
		if (r == 0) fprintf(stderr, "theme.txt not refused with: %s\n", bad[i][1]);
		CHECK(why[0] != 0);
		CHECK(tf_parse(&t, copy, strlen(copy), why, sizeof why) == -1 && t.shapes == 0 && t.g[TF_MOVE_MS] == 0); /* cleared */
	}
}

void test_themefile(void)
{
	struct tf_theme t;
	char why[120] = "", path[512];
	size_t len = 0;
	snprintf(path, sizeof path, "%s/themes/art-book-next/theme.txt", getenv("PP_SRC_ROOT") ? getenv("PP_SRC_ROOT") : ".");
	char *good = read_whole(path, &len);
	CHECK(good != NULL);
	if (!good) return;
	CHECK_EQ(tf_parse(&t, good, len, why, sizeof why), 0);
	if (why[0]) fprintf(stderr, "theme.txt: %s\n", why);
	CHECK_EQ(t.shapes, 7);
	CHECK_EQ(t.g[TF_FORMAT], 1);
	CHECK_EQ(t.g[TF_LAYOUT], TF_LAYOUT_STRIPES);
	CHECK_EQ(t.g[TF_HELP_ALIGN], TF_ALIGN_CENTRE);
	CHECK_EQ(t.g[TF_STATUS_CLOCK], TF_CLOCK_APART);
	CHECK_EQ(t.g[TF_BAR_COLOUR], 0x111111);
	CHECK_EQ(t.g[TF_BAR_OPACITY], 933300);
	CHECK_EQ(t.g[TF_MOVE_KIND], TF_MOVE_MIX);
	CHECK_EQ(t.g[TF_MOVE_MS], 220);
	CHECK_STR(t.s[TF_FILES_ART], "art/{h}/{key}.ppz");
	CHECK_STR(t.s[TF_FILES_PACK], "{w}x{h}.pack");
	CHECK_STR(t.s[TF_FONT_FACE + TF_ROLE_NAME], "logo");
	/* Shapes: the nearest wins; a shape's own value, else [all]'s. */
	const struct tf_shape *sh = tf_shape_for(&t, 720, 540);
	CHECK(sh && sh->w == 4 && sh->h == 3 && sh->v[TF_VISIBLE] == 4150000 && sh->v[TF_INFO_Y] == 700000);
	sh = tf_shape_for(&t, 720, 720);
	CHECK(sh && sh->w == 1 && sh->v[TF_INFO_Y] == 733300 && sh->v[TF_LOGO_H] == 400000);
	CHECK(tf_shape_for(&t, 720, 480)->w == 3 && tf_shape_for(&t, 854, 480)->w == 16 && tf_shape_for(&t, 854, 480)->h == 9);
	CHECK(tf_shape_for(&t, 640, 480)->w == 4 && tf_shape_for(&t, 1024, 768)->w == 4 && tf_shape_for(&t, 960, 720)->w == 4);
	/* Sizes: millionths of the screen, rounded. */
	CHECK_EQ(tf_of(tf_shape_for(&t, 720, 540)->v[TF_FONT_SIZE + TF_ROLE_HELP], 540), 20); /* [all]'s, every shape's */
	CHECK_EQ(tf_of(tf_shape_for(&t, 720, 540)->v[TF_CLOCK_X], 720), 26); /* 0.0359375 of 720: 25.9 */
	/* File names. */
	char out[64];
	CHECK_EQ(tf_path("art/{h}/{key}.ppz", 720, 540, "GBA", NULL, 0, out, sizeof out), 0); CHECK_STR(out, "art/540/GBA.ppz");
	CHECK_EQ(tf_path("fonts/{face}-{px}.ppf", 0, 0, NULL, "light", 25, out, sizeof out), 0); CHECK_STR(out, "fonts/light-25.ppf");
	CHECK_EQ(tf_path("logo/{w}x{h}/{key}.ppz", 1024, 768, "SEGACD", NULL, 0, out, 12), -1); /* too long: refused */
	/* The same file with one line changed: each kind of bad value refused, the reason says the line. */
	static const char *const bad[][2] = {
		{ "move.ms = 220", "move.ms = 2001" },              /* out of range */
		{ "move.ms = 220", "move.ms = 2.5" },               /* a whole number */
		{ "move.ms = 220", "move.ms = -1" },                /* no sign */
		{ "bar.opacity = 0.9333", "bar.opacity = 1.5" },    /* a fraction over 1 */
		{ "bar.opacity = 0.9333", "bar.opacity = 0.1234567891" }, /* ten decimals */
		{ "bar.opacity = 0.9333", "bar.opacity = .5" },
		{ "bar.opacity = 0.9333", "bar.opacity = 0.5x" },
		{ "bar.opacity = 0.9333", "bar.opacity =" },
		{ "bar.colour = 111111", "bar.colour = 11111" },     /* a colour */
		{ "bar.colour = 111111", "bar.colour = 11111g" },
		{ "move.kind = mix", "move.kind = spin" },           /* a word not in the list */
		{ "font.help.face = medium", "font.help.face = ../x" }, /* a name */
		{ "files.art = art/{h}/{key}.ppz", "files.art = ../{key}.ppz" },   /* a pattern going up */
		{ "files.art = art/{h}/{key}.ppz", "files.art = /etc/{key}" },     /* absolute */
		{ "files.art = art/{h}/{key}.ppz", "files.art = art/{x}/{key}" },  /* an unknown field */
		{ "files.art = art/{h}/{key}.ppz", "files.art = art/%s/{key}" },
		{ "files.pack = {w}x{h}.pack", "files.pack = ../{w}x{h}.pack" },
		{ "files.pack = {w}x{h}.pack", "# files.pack gone" },       /* the pack named nowhere */
		{ "format = 1", "format = 2" },
		{ "shapes = 7", "shapes = 6" },                      /* sections other than it says */
		{ "stripes.visible = 4.15", "stripes.visible = 0.2" },
		{ "move.pile = 3", "mov.pile = 3" },                 /* an unknown key */
		{ "move.pile = 3", "move.pile = 3\nmove.pile = 3" },  /* twice */
		{ "move.pile = 3", "move.pile 3" },                  /* no '=' */
		{ "[shape 3:2]", "[shape 3:0]" },                    /* a bad shape */
		{ "[shape 3:2]", "[shape 4:3]" },                    /* a shape twice */
		{ "[shape 3:2]", "[shapes 3:2]" },                   /* an unknown section */
		{ "[shape 3:2]", "[shape 3:2]\nmove.ms = 100" },      /* a per-theme key in a shape */
		{ "\n[all]\n", "\n# no all\n" },                     /* a key before [all] */
		{ "help.margin = 0.0125", "# help.margin gone" },    /* a per-shape key missing everywhere */
		{ "text.colour = ffffff", "# text.colour gone" },    /* a per-theme key missing */
		{ "background = 000000", "background = 000000\t\x01" }, /* not text */
		{ "layout = stripes", "layout = grid" },              /* an unknown layout */
		{ "layout = stripes", "# layout gone" },              /* no layout */
		{ "layout = stripes", "layout = stripes\nrow.x = 0.2" }, /* a key of the row layout */
		{ "layout = stripes", "layout = stripes\nfiles.icon = icon/{key}.ppz" },
		{ "layout = stripes", "layout = row" },               /* its keys then the other layout's */
		{ "status.clock = apart", "status.clock = joined" },  /* the clock's keys then not its own */
		{ "help.align = centre", "help.align = right" },
		{ "help.margin = 0.0125", "help.margin = 6px" },      /* pixels outside a [size] */
	};
	refused_with(good, len, bad, sizeof bad / sizeof bad[0]);
	static char copy[TF_MAX_BYTES + 64];
	/* Cut short anywhere: refused. */
	for (size_t cut = 0; cut < len; cut++) CHECK_EQ(tf_parse(&t, good, cut, why, sizeof why), -1);
	/* A NUL inside, a line over the limit, a file over the limit. */
	memcpy(copy, good, len);
	copy[10] = 0;
	CHECK_EQ(tf_parse(&t, copy, len, why, sizeof why), -1);
	memset(copy, '#', TF_MAX_LINE + 1);
	copy[TF_MAX_LINE + 1] = '\n';
	CHECK_EQ(tf_parse(&t, copy, TF_MAX_LINE + 2, why, sizeof why), -1);
	memset(copy, '\n', TF_MAX_BYTES + 1);
	CHECK_EQ(tf_parse(&t, copy, TF_MAX_BYTES + 1, why, sizeof why), -1);
	CHECK(strstr(why, "bytes") != NULL);
	/* Empty, and a file that is not there. */
	CHECK_EQ(tf_parse(&t, "", 0, why, sizeof why), -1);
	CHECK_EQ(tf_load(&t, "/nonexistent/theme.txt", why, sizeof why), -1);
	/* A file over the limit on disk: read no further than the limit plus one. */
	snprintf(path, sizeof path, "%s/pp-unit-huge-theme.txt", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
	FILE *f = fopen(path, "wb");
	CHECK(f != NULL);
	if (f) {
		for (int i = 0; i < 4096; i++) fputs("# padding padding padding padding padding padding padding\n", f);
		fclose(f);
		CHECK_EQ(tf_load(&t, path, why, sizeof why), -1);
		unlink(path);
	}
}

/* The Pixel theme's file: the row layout, a [size] section per screen size, values in pixels. */
void test_themefile_row(void)
{
	struct tf_theme t;
	char why[120] = "", path[512];
	size_t len = 0;
	snprintf(path, sizeof path, "%s/themes/pixel/theme.txt", getenv("PP_SRC_ROOT") ? getenv("PP_SRC_ROOT") : ".");
	char *good = read_whole(path, &len);
	CHECK(good != NULL);
	if (!good) return;
	CHECK_EQ(tf_parse(&t, good, len, why, sizeof why), 0);
	if (why[0]) fprintf(stderr, "pixel theme.txt: %s\n", why);
	CHECK_EQ(t.shapes, 7);
	CHECK_EQ(t.g[TF_LAYOUT], TF_LAYOUT_ROW);
	CHECK_EQ(t.g[TF_STATUS_CLOCK], TF_CLOCK_JOINED);
	CHECK_EQ(t.g[TF_STATUS_ICONS], TF_ICONS_BEFORE);
	CHECK_EQ(t.g[TF_HELP_ALIGN], TF_ALIGN_LEFT);
	CHECK_EQ(t.g[TF_NAME_CASE], TF_CASE_UPPER);
	CHECK_EQ(t.g[TF_BAR_OPACITY], 0);
	CHECK_STR(t.s[TF_FILES_ICON], "icon/{key}.ppz");
	CHECK_STR(t.s[TF_FILES_BACKGROUND], "background.ppz");
	/* A listed size takes its own section; values in pixels come back exact at that size. */
	const struct tf_shape *sh = tf_shape_for(&t, 640, 480);
	CHECK(sh && sh->exact && sh->w == 640 && sh->h == 480);
	CHECK_EQ(tf_of(sh->v[TF_NAME_X], 640), 52);
	CHECK_EQ(tf_of(sh->v[TF_NAME_Y], 480), 178);
	CHECK_EQ(tf_of(sh->v[TF_ROW_STEP], 640), 177);
	CHECK_EQ(tf_of(sh->v[TF_ICON_SIZE_SELECTED], 480), 176);
	CHECK_EQ(tf_of(sh->v[TF_FONT_SIZE + TF_ROLE_NAME], 480), 37);
	CHECK_EQ(sh->v[TF_STATUS_PAD_X], 0); /* [all]'s */
	sh = tf_shape_for(&t, 720, 540);
	CHECK(sh && sh->exact && sh->w == 720 && sh->h == 540 && tf_of(sh->v[TF_ROW_Y], 540) == 404);
	sh = tf_shape_for(&t, 854, 480);
	CHECK(sh && tf_of(sh->v[TF_NAME_W], 854) == 754 && tf_of(sh->v[TF_STATUS_RIGHT], 854) == 842);
	/* A size not listed: no shape to fall back on (the menu draws Hangar - List). */
	CHECK(tf_shape_for(&t, 800, 600) == NULL);
	CHECK(tf_shape_for(&t, 1280, 720) == NULL);
	static const char *const bad[][2] = {
		{ "layout = row", "layout = row\nstripes.visible = 4" },  /* a key of the stripes layout */
		{ "layout = row", "layout = row\nart.fit = height" },
		{ "status.clock = joined", "status.clock = joined\nclock.x = 0.1" }, /* a clock key with the clock joined */
		{ "name.x = 52px\nname.y = 178px", "name.x = 52.5px\nname.y = 178px" }, /* whole pixels only */
		{ "name.x = 52px\nname.y = 178px", "name.x = 52 px\nname.y = 178px" },
		{ "name.x = 52px\nname.y = 178px", "name.x = px\nname.y = 178px" },
		{ "name.x = 52px\nname.y = 178px", "name.x = 700px\nname.y = 178px" }, /* over the width */
		{ "move.ms = 220", "move.ms = 220px" },               /* pixels for a value that is no position */
		{ "[size 720x480]", "[size 640x480]" },               /* a size twice */
		{ "[size 720x480]", "[size 0x480]" },
		{ "[size 720x480]", "[size 720:480]" },
		{ "[size 720x480]", "[size 0720x480]" },
		{ "shapes = 7", "shapes = 6" },
		{ "status.icon_colour = 1d1916", "# status.icon_colour gone" }, /* a row key missing */
		{ "[size 640x480]\nfont.name.size = 37px", "[size 640x480]\nfont.name.size = 2px" }, /* out of range */
	};
	refused_with(good, len, bad, sizeof bad / sizeof bad[0]);
	/* [all]'s default for a size key that a section leaves out; then that key missing everywhere: refused. */
	static char copy[TF_MAX_BYTES];
	const char *at = strstr(good, "help.pad_y = 0\n");
	CHECK(at != NULL);
	if (at) {
		size_t pre = (size_t)(at - good), cut = strlen("help.pad_y = 0\n");
		memcpy(copy, good, pre);
		memcpy(copy + pre, at + cut, len - pre - cut);
		copy[len - cut] = 0;
		CHECK_EQ(tf_parse(&t, copy, len - cut, why, sizeof why), -1);
		CHECK(strstr(why, "help.pad_y missing") != NULL);
	}
}
