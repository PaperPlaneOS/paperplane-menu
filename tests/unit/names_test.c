/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The names the game lists show (src/features/names.h): scraped names into a folder's listing. */
#include "draw.h"
#include "folders.h"
#include "names.h"
#include "unit.h"

static const char *const g_exts[] = { "gba", "zip", NULL };

/* The titles of a listing in its order, one a line. */
static const char *titles(const struct pp_listing *l)
{
	static char out[2000];
	size_t at = 0;
	out[0] = 0;
	for (size_t i = 0; i < l->count && at < sizeof out; i++)
		at += (size_t)snprintf(out + at, sizeof out - at, "%.*s\n", (int)l->items[i].shown, l->pool + l->items[i].name);
	return out;
}

/* Roms/GBA, or the folder sub in it, listed and named. */
static void list(const char *sub, struct pp_listing *l, struct pp_names_save **w)
{
	char dir[500];
	snprintf(dir, sizeof dir, "%s/Roms/GBA%s%s", g_dir, *sub ? "/" : "", sub);
	CHECK(pp_list_dir(dir, g_exts, l, NULL, NULL) == 0);
	const char *one = dir;
	*w = pp_names_list(g_dir, pp_folder_system("GBA", 3), &one, 1, l);
}

/* ... shows want, with an index made for it or not. */
static void shows(const char *sub, int made, const char *want)
{
	struct pp_listing l;
	struct pp_names_save *w;
	list(sub, &l, &w);
	CHECK_EQ(w != NULL, made);
	CHECK_STR(titles(&l), want);
	pp_names_save(w);
	pp_listing_free(&l);
}

#define GAME(path, name) "<game><path>./" path "</path><name>" name "</name></game>"

void test_names(void)
{
	char cmd[1200], ppi[500];
	struct pp_listing l;
	struct pp_names_save *w;
	snprintf(cmd, sizeof cmd, "rm -rf '%s/Roms/GBA' '%s/PaperPlane/Cache/Info'", g_dir, g_dir);
	CHECK_EQ(system(cmd), 0);
	ppi_path(g_dir, "GBA", ppi, sizeof ppi);
	static const char *const files[] = { "zz 10 (USA).gba", "bmx.gba", "Aria.gba", "disc a (Disc 2).gba", "disc a (Disc 1).gba",
	                                     "clone1.zip", "clone2.zip", "Sub/zz 10 (USA).gba", "Sub/only file.gba" };
	char path[300];
	for (size_t i = 0; i < sizeof files / sizeof files[0]; i++) {
		snprintf(path, sizeof path, "Roms/GBA/%s", files[i]);
		puts_(path, "x");
	}

	/* No gamelist: the files' names, and no index made. */
	const char *plain = "Sub\nAria\nbmx\nclone1\nclone2\ndisc a (Disc 1)\ndisc a (Disc 2)\nzz 10 (USA)\n";
	shows("", 0, plain);

	/* Names, sorted by them; a game without one keeps its file's; one name for several games told apart. */
	puts_("Roms/GBA/gamelist.xml", "<gameList>" GAME("ZZ 10 (usa).gba", " Astro\n Boy &amp; Co ") GAME("bmx.gba", "")
	      GAME("disc a (Disc 1).gba", "Big Quest") GAME("disc a (Disc 2).gba", "Big Quest")
	      GAME("clone1.zip", "Twin") GAME("clone2.zip", "Twin") GAME("Sub/zz 10 (USA).gba", "Pok\xc3\xa9mon") "</gameList>");
	list("", &l, &w);
	const char *named = "Sub\nAria\nAstro Boy & Co\nBig Quest (Disc 1)\nBig Quest (Disc 2)\nbmx\nTwin (clone1)\nTwin (clone2)\n";
	CHECK_STR(titles(&l), named);
	/* The file each is of, and what its pictures are named by, stay. */
	CHECK_STR(l.pool + l.items[2].off, "zz 10 (USA).gba");
	CHECK_EQ(l.items[2].stem, 11);
	CHECK(l.items[0].is_dir && !l.items[1].is_dir);
	/* The index had to be made: on the card only after pp_names_save. */
	CHECK(w != NULL && access(ppi, F_OK) != 0);
	pp_names_save(w);
	CHECK(access(ppi, F_OK) == 0);
	pp_listing_free(&l);

	/* Read from it from then on; a folder in the system's by its path. */
	shows("", 0, named);
	shows("Sub", 0, "only file\nPok\xc3\xa9mon\n");

	/* A name the fonts cannot write: the file's. */
	puts_("Roms/GBA/gamelist.xml", "<gameList>" GAME("Aria.gba", "\xd0\x97\xd0\x97") GAME("bmx.gba", "Astro") "</gameList>");
	shows("", 1, "Sub\nAria\nAstro\nclone1\nclone2\ndisc a (Disc 1)\ndisc a (Disc 2)\nzz 10 (USA)\n");

	/* A changed gamelist: made again. A plain name beside its own variants stays plain. */
	puts_("Roms/GBA/gamelist.xml", "<gameList>" GAME("Aria.gba", "Big Quest") GAME("disc a (Disc 2).gba", "Big Quest") "</gameList>");
	shows("", 1, "Sub\nBig Quest\nBig Quest (Disc 2)\nbmx\nclone1\nclone2\ndisc a (Disc 1)\nzz 10 (USA)\n");

	/* An earlier version's index, and a damaged one: made again. */
	for (int i = 0; i < 2; i++) {
		FILE *f = fopen(ppi, "r+b");
		CHECK(f != NULL);
		if (!f) return;
		fseek(f, i ? PPI_HEAD + 2 : 6, SEEK_SET);
		fputc(i ? 0x55 : '2', f);
		fclose(f);
		list("", &l, &w);
		CHECK(w != NULL);
		CHECK_EQ(l.items[1].shown, 9);
		pp_names_save(w);
		pp_listing_free(&l);
	}

	/* A gamelist that cannot be read, and none at all: the files' names. */
	puts_("Roms/GBA/gamelist.xml", "<gameList><game>");
	for (int i = 0; i < 2; i++) {
		list("", &l, &w);
		CHECK(w == NULL);
		CHECK_STR(titles(&l), plain);
		pp_names_save(w);
		pp_listing_free(&l);
	}
	snprintf(path, sizeof path, "%s/Roms/GBA/gamelist.xml", g_dir);
	unlink(path);
	shows("Sub", 0, "only file\nzz 10 (USA)\n");
	CHECK_EQ(system(cmd), 0);
}

/* Several folders in one list, each with its own gamelist; and arcade sets, whose own names stand in. */
void test_names_folders(void)
{
	struct pp_listing l;
	struct pp_names_save *w;
	char cmd[1200], dir[2][500];
	const char *paths[2] = { dir[0], dir[1] };
	const struct pp_system *gb = pp_folder_system("gb", 2);
	snprintf(cmd, sizeof cmd, "rm -rf '%s/Roms/gb' '%s/Roms/Game Boy (GB)' '%s/PaperPlane/Cache/Info'", g_dir, g_dir, g_dir);
	CHECK_EQ(system(cmd), 0);
	snprintf(dir[0], sizeof dir[0], "%s/Roms/gb", g_dir);
	snprintf(dir[1], sizeof dir[1], "%s/Roms/Game Boy (GB)", g_dir);
	puts_("Roms/gb/a.gb", "x");
	puts_("Roms/gb/b.gb", "x");
	puts_("Roms/Game Boy (GB)/a.gb", "x");
	puts_("Roms/gb/gamelist.xml", "<gameList>" GAME("a.gb", "Zebra") "</gameList>");
	puts_("Roms/Game Boy (GB)/gamelist.xml", "<gameList>" GAME("a.gb", "Apple") GAME("b.gb", "Not this one") "</gameList>");
	for (int i = 0; i < 2; i++) { /* both made, then both read */
		CHECK_EQ(pp_list_dirs(paths, 2, gb->exts, &l, NULL, NULL), 0);
		w = pp_names_list(g_dir, gb, paths, 2, &l);
		CHECK((w != NULL) == !i);
		CHECK_STR(titles(&l), "Apple\nb\nZebra\n");
		CHECK_EQ(l.items[0].src, 1);
		CHECK_EQ(l.items[2].src, 0);
		pp_names_save(w);
		pp_listing_free(&l);
	}
	CHECK_EQ(system(cmd), 0);

	/* As listing.c leaves sets: a file's name, then its set's, sorted by place. */
	static const char pool[] = "a2.zip\0Alpha (World)\0a1.zip\0Alpha (Japan)\0b.zip\0Beta (USA)\0c.zip\0Gamma (USA)";
	static const uint32_t at[4][2] = { { 0, 7 }, { 21, 28 }, { 42, 48 }, { 59, 65 } };
	struct gamelist g;
	struct ppi_table t;
	const struct ppi_stamp st = { 1, 2, 3 };
	static const char xml[] = "<gameList>" GAME("a2.zip", "Quest") GAME("a1.zip", "Quest") GAME("c.zip", "Aah") "</gameList>";
	size_t len;
	l = (struct pp_listing){ .items = calloc(4, sizeof *l.items), .count = 4, .pool = malloc(sizeof pool) };
	memcpy(l.pool, pool, sizeof pool);
	for (uint32_t i = 0; i < 4; i++) {
		l.items[i].off = at[i][0];
		l.items[i].name = at[i][1];
		l.items[i].stem = (uint32_t)pp_name_shown(pool + at[i][0]) & 0x3FFFFFFu;
		l.items[i].set = 1;
		l.items[i].shown = (uint32_t)strlen(pool + at[i][1]);
		l.items[i].place = i + 1;
	}
	CHECK_EQ(gl_parse(&g, xml, sizeof xml - 1), 0);
	uint8_t *b = ppi_make(&g, &st, &len);
	CHECK(b && ppi_parse(b, len, len, &t) == 0);
	const struct pp_names_src src = { &t, "" };
	CHECK_EQ(pp_names_apply(&l, &src, 1), 3);
	CHECK_STR(titles(&l), "Aah\nBeta (USA)\nQuest (Japan)\nQuest (World)\n");
	CHECK_STR(l.pool + l.items[2].off, "a1.zip");
	ppi_table_free(&t);
	gl_free(&g);
	free(b);
	pp_listing_free(&l);
}

/* Names as the index keeps them. */
void test_names_clean(void)
{
	char out[600], in[600];
	CHECK_EQ(ppi_clean_name(" \t\n ", 4, out, sizeof out), 0);
	CHECK_EQ(ppi_clean_name(" A \r\n\r\n B\x01" "C ", 12, out, sizeof out), 5);
	CHECK_STR(out, "A B C");
	/* What the menu's Latin fonts lack, made plain; what they have, and other scripts, kept. */
	const char *s = "\xc5\x8ckami \xe2\x80\x93 Pok\xc3\xa9mon\xe2\x84\xa2\xc2\xa0Rock \xe2\x80\x99n Roll \xe2\x85\xa7 \xe5\xa1\x9e\xe2\x80\xa6";
	ppi_clean_name(s, strlen(s), out, sizeof out);
	CHECK_STR(out, "Okami - Pok\xc3\xa9mon Rock 'n Roll VIII \xe5\xa1\x9e...");
	CHECK_EQ(pp_text_drawable(out, 5), 1);
	CHECK_EQ(pp_text_drawable("\xd0\x97 x", 4), 0); /* Cyrillic */
	/* 254 bytes and a two-byte character: cut before it. */
	memset(in, 'a', 254);
	memcpy(in + 254, "\xc3\xa9", 2);
	CHECK_EQ(ppi_clean_name(in, 256, out, sizeof out), 254);
	CHECK_EQ(ppi_clean_name(in + 1, 255, out, sizeof out), 255);
}
