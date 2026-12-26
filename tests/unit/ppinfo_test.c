/* SPDX-License-Identifier: GPL-3.0-or-later */
/* A system's info index (src/features/ppinfo.h): made from gamelist.xml, read back, found by path. */
#include "ppinfo.h"
#include "unit.h"

static int rec_of(const struct ppi_table *t, const char *key)
{
	return ppi_find(t, key, strlen(key));
}

/* The synopsis of record i in the file's bytes b. */
static void text_of(const uint8_t *b, const struct ppi_table *t, int i, char *out, size_t cap)
{
	size_t n = i < 0 || !t->rec[i].text_len ? 0 : t->rec[i].text_len;
	if (n >= cap) n = cap - 1;
	if (n) memcpy(out, b + t->rec[i].text_off, n);
	out[n] = 0;
}

/* A synopsis is cleaned the same wherever in it something other than plain words one space apart is. */
static void clean_text_anywhere(void)
{
	static const char *const odd[][2] = { { "  ", " " }, { "\t", " " }, { "\x7f", " " }, { "\r\n", "\n" }, { "\xc3\xa9", "\xc3\xa9" },
	                                      { " \n\n\n ", "\n\n" }, { "~", "~" }, { " ", " " } };
	const char *plain = "abcd efg h ijklmnopq rs tuvwxyz";
	const int n = (int)strlen(plain);
	char in[80], want[80], out[80];
	for (size_t k = 0; k < sizeof odd / sizeof odd[0]; k++) {
		for (int at = 0; at <= n; at++) {
			if (at == 0 || at == n || plain[at] == ' ' || plain[at - 1] == ' ') continue; /* it would join the space there */
			snprintf(in, sizeof in, "%.*s%s%s", at, plain, odd[k][0], plain + at);
			snprintf(want, sizeof want, "%.*s%s%s", at, plain, odd[k][1], plain + at);
			CHECK_EQ(ppi_clean_text(in, strlen(in), out, sizeof out), strlen(want));
			CHECK_STR(out, want);
		}
	}
	for (int cap = 1; cap <= n + 1; cap++) { /* cut: never at a space */
		int len = cap - 1;
		while (len > 0 && plain[len - 1] == ' ') len--;
		CHECK_EQ(ppi_clean_text(plain, (size_t)n, out, (size_t)cap), len);
		CHECK(!strncmp(out, plain, (size_t)len) && !out[len]);
	}
}

void test_ppinfo_values(void)
{
	clean_text_anywhere();
	CHECK_EQ(ppi_rating("0.85"), 9);
	CHECK_EQ(ppi_rating("0.84"), 8);
	CHECK_EQ(ppi_rating(" 1 "), 10);
	CHECK_EQ(ppi_rating("1.0"), 10);
	CHECK_EQ(ppi_rating(".5"), 5);
	CHECK_EQ(ppi_rating("0"), 0);
	CHECK_EQ(ppi_rating("0.04"), 0);
	CHECK_EQ(ppi_rating("0.05"), 1);
	CHECK_EQ(ppi_rating(""), PPI_NO_RATING);
	CHECK_EQ(ppi_rating("1.2"), PPI_NO_RATING);
	CHECK_EQ(ppi_rating("2"), PPI_NO_RATING);
	CHECK_EQ(ppi_rating("-0.5"), PPI_NO_RATING);
	CHECK_EQ(ppi_rating("0.5x"), PPI_NO_RATING);
	CHECK_EQ(ppi_rating("."), PPI_NO_RATING);
	CHECK_EQ(ppi_year("19950312T000000"), 1995);
	CHECK_EQ(ppi_year(" 2004-11-21"), 2004);
	CHECK_EQ(ppi_year("1989"), 1989);
	CHECK_EQ(ppi_year("1989 "), 1989);
	CHECK_EQ(ppi_year("not-a-date-time"), 0);
	CHECK_EQ(ppi_year("19xx0101T000000"), 0);
	CHECK_EQ(ppi_year("199"), 0);
	CHECK_EQ(ppi_year("0995"), 0);
	CHECK_EQ(ppi_year("1995/03/12"), 0);
	CHECK_EQ(ppi_year(""), 0);

	char out[64];
	const char *in = "  First line.\r\nSecond\tline.\n\n\n\nNew  paragraph.  ";
	CHECK_EQ(ppi_clean_text(in, strlen(in), out, sizeof out), strlen("First line.\nSecond line.\n\nNew paragraph."));
	CHECK_STR(out, "First line.\nSecond line.\n\nNew paragraph.");
	in = "\xe4\xb8\x80\xe4\xba\x8c\xe4\xb8\x89"; /* three CJK characters: cut after the second at 7 bytes */
	CHECK_EQ(ppi_clean_text(in, strlen(in), out, 8), 6);
	CHECK_STR(out, "\xe4\xb8\x80\xe4\xba\x8c");

	size_t n;
	CHECK_STR(ppi_key("./Sub/A.gba", &n), "Sub/A.gba");
	CHECK_EQ(n, 9);
	CHECK_STR(ppi_key("A.gba", &n), "A.gba");
	CHECK_STR(ppi_key("/userdata/roms/gba/Sub/A.gba", &n), "Sub/A.gba");
	CHECK_STR(ppi_key("/home/x/ROMS/gba/A.gba", &n), "A.gba");
	CHECK_STR(ppi_key("/elsewhere/A.gba", &n), "A.gba");
	CHECK(ppi_cmp("abc", 3, "ABC", 3) == 0 && ppi_cmp("ab", 2, "abc", 3) < 0 && ppi_cmp("b", 1, "A", 1) > 0);
}

void test_ppinfo_index(void)
{
	const char *xml =
		"<?xml version=\"1.0\"?>\n<gameList>\n"
		"\t<game id=\"1\"><path>./Zelda.gba</path><name>Zelda</name><rating>0.9</rating>"
		"<desc>Link &amp; Zelda.\nA quest.</desc></game>\n"
		"\t<game><path>./Sub/Kirby.gba</path><desc><![CDATA[Kirby <3]]> &lt;b&gt;</desc></game>\n"
		"\t<game><path>./NoData.gba</path><name>Nothing</name></game>\n"
		"\t<game><path>./Rated.gba</path><rating>0.25</rating><releasedate>19910623T000000</releasedate></game>\n"
		"\t<game><path>./Dated.gba</path><releasedate>2001</releasedate></game>\n"
		"\t<game><path>./BadDate.gba</path><releasedate>not-a-date-time</releasedate></game>\n"
		"\t<game><path>./zelda.GBA</path><desc>A later copy</desc></game>\n"
		"\t<game><path>/userdata/roms/gba/Old.gba</path><desc>\xe5\xa1\x9e\xe5\xb0\x94\xe8\xbe\xbe</desc></game>\n"
		"\t<folder><path>./Sub</path><desc>A folder</desc></folder>\n"
		"</gameList>\n";
	struct gamelist g;
	CHECK(gl_parse(&g, xml, strlen(xml)) == 0);
	struct ppi_stamp st = { 1234, 1794571200, 5 };
	size_t len = 0;
	uint8_t *b = ppi_make(&g, &st, &len);
	CHECK(b != NULL);
	gl_free(&g);
	if (!b) return;

	CHECK_EQ(ppi_table_len(b), len - strlen("Link & Zelda.\nA quest.") - strlen("Kirby <3 <b>") - strlen("\xe5\xa1\x9e\xe5\xb0\x94\xe8\xbe\xbe"));
	struct ppi_table t;
	CHECK(ppi_parse(b, len, len, &t) == 0);
	CHECK_EQ(t.n, 6); /* BadDate left out, zelda.GBA the same game as Zelda.gba */
	CHECK_EQ(t.stamp.size, 1234);
	CHECK_EQ(t.stamp.sec, 1794571200);
	CHECK_EQ(t.stamp.nsec, 5);
	char text[128];
	int z = rec_of(&t, "ZELDA.gba");
	CHECK(z >= 0 && t.rec[z].rating == 9);
	text_of(b, &t, z, text, sizeof text);
	CHECK_STR(text, "Link & Zelda.\nA quest.");
	int k = rec_of(&t, "sub/kirby.gba");
	CHECK(k >= 0 && t.rec[k].rating == PPI_NO_RATING);
	text_of(b, &t, k, text, sizeof text);
	CHECK_STR(text, "Kirby <3 <b>");
	int r = rec_of(&t, "Rated.gba");
	CHECK(r >= 0 && t.rec[r].rating == 3 && t.rec[r].text_len == 0 && t.rec[r].year == 1991);
	int d = rec_of(&t, "Dated.gba");
	CHECK(d >= 0 && t.rec[d].rating == PPI_NO_RATING && t.rec[d].text_len == 0 && t.rec[d].year == 2001);
	CHECK(t.rec[z].year == 0);
	CHECK_EQ(rec_of(&t, "BadDate.gba"), -1);
	int o = rec_of(&t, "Old.gba");
	CHECK(o >= 0);
	text_of(b, &t, o, text, sizeof text);
	CHECK_STR(text, "\xe5\xa1\x9e\xe5\xb0\x94\xe8\xbe\xbe");
	int nd = rec_of(&t, "NoData.gba"); /* a name alone */
	CHECK(nd >= 0 && t.rec[nd].rating == PPI_NO_RATING && t.rec[nd].text_len == 0 && t.rec[nd].name_len == 7);
	CHECK(nd >= 0 && !memcmp(t.pool + t.rec[nd].path_off + t.rec[nd].path_len, "Nothing", 7));
	CHECK(t.rec[z].name_len == 5 && t.rec[k].name_len == 0);
	CHECK_EQ(rec_of(&t, "Kirby.gba"), -1);
	CHECK_EQ(rec_of(&t, "Sub"), -1);
	ppi_table_free(&t);

	/* Refused: a changed byte in the table, a short file, a text past the file's end. */
	b[PPI_HEAD + 1] ^= 1;
	CHECK(ppi_parse(b, len, len, &t) < 0);
	b[PPI_HEAD + 1] ^= 1;
	CHECK(ppi_parse(b, PPI_HEAD + 3, len, &t) < 0);
	CHECK(ppi_parse(b, len, ppi_table_len(b) + 1, &t) < 0);
	b[0] = 'X';
	CHECK(ppi_parse(b, len, len, &t) < 0);
	CHECK_EQ(ppi_table_len(b), 0);
	free(b);

	/* An empty gamelist: an index of no games. */
	const char *none = "<gameList></gameList>";
	CHECK(gl_parse(&g, none, strlen(none)) == 0);
	b = ppi_make(&g, &st, &len);
	gl_free(&g);
	CHECK(b && len == PPI_HEAD && ppi_parse(b, len, len, &t) == 0 && t.n == 0 && rec_of(&t, "A.gba") == -1);
	ppi_table_free(&t);
	free(b);
}

void test_ppinfo_files(void)
{
	char src[400], dst[400];
	snprintf(src, sizeof src, "%s/Roms/GBA/gamelist.xml", g_dir);
	ppi_path(g_dir, "GBA", dst, sizeof dst);
	char want[400];
	snprintf(want, sizeof want, "%s/PaperPlane/Cache/Info/GBA.ppi", g_dir);
	CHECK_STR(dst, want);
	unlink(src);
	unlink(dst);
	CHECK_EQ(ppi_build(src, dst), 1); /* no gamelist: nothing */
	CHECK(access(dst, F_OK) != 0);
	puts_("Roms/GBA/gamelist.xml", "<gameList><game><path>./A.gba</path><rating>0.5</rating></game></gameList>");
	CHECK_EQ(ppi_build(src, dst), 0);
	struct ppi_stamp st, made;
	CHECK(ppi_stamp_of(src, &st) == 0);
	FILE *f = fopen(dst, "rb");
	uint8_t buf[512];
	size_t n = f ? fread(buf, 1, sizeof buf, f) : 0;
	if (f) fclose(f);
	struct ppi_table t;
	CHECK(ppi_parse(buf, n, n, &t) == 0);
	made = t.stamp;
	CHECK(made.size == st.size && made.sec == st.sec && made.nsec == st.nsec);
	CHECK(t.n == 1 && t.rec[0].rating == 5);
	ppi_table_free(&t);
	puts_("Roms/GBA/gamelist.xml", "<gameList><game>"); /* refused: the old index stays */
	CHECK_EQ(ppi_build(src, dst), -1);
	CHECK(access(dst, F_OK) == 0);
	unlink(src);
	CHECK_EQ(ppi_build(src, dst), 1); /* gone: its index too */
	CHECK(access(dst, F_OK) != 0);
}
