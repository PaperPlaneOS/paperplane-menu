/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: the game search's matching (src/features/search.h). */
#include "search.h"
#include "unit.h"

static const char *fold(const char *s)
{
	static char out[128];
	pp_find_fold(s, strlen(s), out, sizeof out);
	return out;
}

static int rank_in(const char *text, const char *name, const char *file, const char *sys)
{
	struct pp_find_query q;
	char n[128], f[128];
	pp_find_query(text, &q);
	pp_find_fold(name, strlen(name), n, sizeof n);
	if (file) pp_find_fold(file, strlen(file), f, sizeof f);
	return pp_find_rank(&q, n, file ? f : NULL, sys);
}
static int rank(const char *text, const char *name) { return rank_in(text, name, NULL, " gba gba "); }

void test_search_fold(void)
{
	CHECK_STR(fold("The Legend of Zelda: A Link to the Past"), "the legend of zelda a link to the past");
	CHECK_STR(fold("Pok\xc3\xa9mon - \xc3\x89meraude"), "pokemon emeraude");
	CHECK_STR(fold("Kirby's Dream Land"), "kirbys dream land");
	CHECK_STR(fold("Kirby\xe2\x80\x99s"), "kirbys");
	CHECK_STR(fold("  R-Type  (USA) "), "r type usa");
	CHECK_STR(fold("Stra\xc3\x9f" "e \xc3\x86on \xc5\x92uvre"), "strasse aeon oeuvre");
	CHECK_STR(fold("\xc5\xbdivot \xc4\x90"), "zivot d");
	CHECK_STR(fold("e\xcc\x81"), "e"); /* an accent of its own after its letter */
	CHECK_STR(fold("\xe3\x83\x9e\xe3\x83\xaa 64"), "64"); /* no letters of ours */
	CHECK_STR(fold("a\xff" "b"), "a b"); /* a bad byte: a space */
	CHECK_STR(fold("?!"), "");
	/* Cut at a whole letter, always ended. */
	char small[4];
	CHECK_EQ(pp_find_fold("abcdef", 6, small, sizeof small), 3); CHECK_STR(small, "abc");
	CHECK_EQ(pp_find_fold("ab cd", 5, small, sizeof small), 2); CHECK_STR(small, "ab");
}

void test_search_query(void)
{
	struct pp_find_query q;
	pp_find_query("", &q); CHECK_EQ(q.n, 0);
	pp_find_query(" super  mario ", &q);
	CHECK_EQ(q.n, 2); CHECK_STR(q.word[0], "super"); CHECK_STR(q.word[1], "mario");
	pp_find_query("a b c d e f g h i j", &q); CHECK_EQ(q.n, PP_FIND_WORDS);
	CHECK_EQ(rank("", "Mario"), -1);
}

void test_search_rank(void)
{
	/* The name's start, a word's start, every word at one, inside a word, nowhere. */
	CHECK_EQ(rank("mario", "Mario Kart"), 0);
	CHECK_EQ(rank("mario", "Super Mario World"), 1);
	CHECK_EQ(rank("world super", "Super Mario World"), 2);
	CHECK_EQ(rank("legend", "The Legend of Zelda"), 0);
	CHECK_EQ(rank("the leg", "The Legend of Zelda"), 0);
	CHECK_EQ(rank("sims", "Theme Sims"), 1);
	CHECK_EQ(rank("troid", "Metroid Fusion"), 3);
	CHECK_EQ(rank("sonic", "Metroid Fusion"), -1);
	CHECK_EQ(rank("mario sonic", "Super Mario World"), -1);
	/* Spaces typed or not. */
	CHECK_EQ(rank("megaman", "Mega Man X"), 0);
	CHECK_EQ(rank("mega man", "Megaman X"), 0);
	CHECK_EQ(rank("streetf", "Super Street Fighter II"), 1);
	CHECK_EQ(rank("rtype", "R-Type"), 0);
	/* Not over a space from inside a word: "sta" is not in Boss Tank. */
	CHECK_EQ(rank("sta", "Boss Tank"), -1);
	/* A letter alone starts a word. */
	CHECK_EQ(rank("z", "Zelda"), 0);
	CHECK_EQ(rank("z", "Dragon Ball Z"), 1);
	CHECK_EQ(rank("z", "Puzzle Bobble"), -1);
	/* Numbers, and Roman ones both ways. */
	CHECK_EQ(rank("3", "1943"), -1);
	CHECK_EQ(rank("19", "1943"), 0);
	CHECK_EQ(rank("mario 3", "Super Mario Bros. 3"), 2);
	CHECK_EQ(rank("final fantasy 7", "Final Fantasy VII"), 2);
	CHECK_EQ(rank("vii", "Final Fantasy 7"), 1);
	CHECK_EQ(rank("street fighter 2", "Street Fighter III"), -1);
	CHECK_EQ(rank("pokemon", "Pok\xc3\xa9mon Emerald"), 0);
	/* A system's short name asks for that system; alone it finds nothing. */
	CHECK_EQ(rank("tetris gba", "Tetris Worlds"), 0);
	CHECK_EQ(rank("tetris nes", "Tetris Worlds"), -1);
	CHECK_EQ(rank("gba", "Tetris Worlds"), -1);
	/* The file's name, where the game's does not say it. */
	CHECK_EQ(rank_in("mslug", "Metal Slug", "mslug", " neogeo neogeo "), 4);
	CHECK_EQ(rank_in("mslug neogeo", "Metal Slug", "mslug", " neogeo neogeo "), 4);
	CHECK_EQ(rank_in("metal", "Metal Slug", "mslug", " neogeo neogeo "), 0);
	CHECK_EQ(rank_in("sonic", "Metal Slug", "mslug", " neogeo neogeo "), -1);
}
