/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: the scraper's pure parts (src/scrape): its JSON reader, a game's fields, the gamelist merge, the file
 * identity (CRC, zip), names, regions and the pace. */
#include "ss_game.h"
#include "ss_gamelist.h"
#include "ss_ident.h"
#include "ss_json.h"
#include "ss_sched.h"
#include "scraper.h"
#include "ss_util.h"
#include "unit.h"

static struct ssj_tok g_tok[512];

void test_scrape_json(void)
{
	struct ssj j;
	const char *t = "{\"a\":{\"b\":[1,\"x\\u00e9\\ud83d\\ude00\",{\"c\":\"16\"}]},\"d\":true,\"e\":\"q\\\"\\n\"}";
	CHECK(ssj_parse(&j, t, strlen(t), g_tok, 512) == 0);
	char s[64];
	int arr = ssj_path(&j, 0, "a", "b", NULL);
	CHECK_EQ(j.tok[arr].count, 3);
	CHECK_EQ(ssj_str(&j, ssj_item(&j, arr, 1), s, sizeof s), 7);
	CHECK_STR(s, "x\xc3\xa9\xf0\x9f\x98\x80");
	long long v;
	CHECK(ssj_long(&j, ssj_get(&j, ssj_item(&j, arr, 2), "c"), &v) == 0 && v == 16);
	CHECK(ssj_long(&j, ssj_item(&j, arr, 0), &v) == 0 && v == 1);
	CHECK(ssj_eq(&j, ssj_get(&j, 0, "d"), "true"));
	ssj_str(&j, ssj_get(&j, 0, "e"), s, sizeof s);
	CHECK_STR(s, "q\"\n");
	CHECK_EQ(ssj_get(&j, 0, "missing"), -1);
	CHECK_EQ(ssj_item(&j, arr, 3), -1);
	/* cut at a character's start */
	CHECK_EQ(ssj_str(&j, ssj_item(&j, arr, 1), s, 4), 3);
	/* malformed or too deep or too many tokens: refused whole */
	static const char *const bad[] = { "{", "{\"a\":}", "[1,]", "{\"a\" 1}", "\"\\x\"", "[01x]", "{} {}", "nul", "\"a\nb\"" };
	for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) CHECK(ssj_parse(&j, bad[i], strlen(bad[i]), g_tok, 512) < 0);
	char deep[80];
	memset(deep, '[', 40);
	memset(deep + 40, ']', 40);
	CHECK(ssj_parse(&j, deep, 80, g_tok, 512) < 0);
	CHECK(ssj_parse(&j, "[1,2,3]", 7, g_tok, 3) < 0);
	CHECK(ssj_parse(&j, "\xef\xbb\xbf [1] ", 8, g_tok, 4) == 0);
}

static int keep_even(void *arg, const struct ssj *j, int list, int item)
{
	long long v;
	++*(int *)arg;
	return list == 1 && !ssj_long(j, ssj_get(j, item, "n"), &v) && v % 2 == 0;
}

/* Long lists thinned while they are read. */
void test_scrape_pick(void)
{
	static const char *const lists[] = { "x", "l", NULL };
	int asked = 0;
	const struct ssj_pick pick = { lists, keep_even, &asked };
	struct ssj j;
	long long v;
	const char *t = "{\"l\":[{\"n\":1},{\"n\":2},{\"n\":3},{\"n\":4},{\"n\":5}],\"x\":[{\"n\":2},[7]],\"o\":[{\"n\":1}],\"z\":9}";
	CHECK(ssj_parse_pick(&j, t, strlen(t), g_tok, 512, &pick) == 0);
	CHECK_EQ(asked, 7);
	CHECK_EQ(j.tok[0].count, 4);
	CHECK_EQ(j.tok[0].next, j.ntok);
	int l = ssj_get(&j, 0, "l");
	CHECK_EQ(j.tok[l].count, 2);
	CHECK(ssj_long(&j, ssj_get(&j, ssj_item(&j, l, 1), "n"), &v) == 0 && v == 4);
	CHECK_EQ(j.tok[ssj_get(&j, 0, "x")].count, 0);
	CHECK_EQ(j.tok[ssj_get(&j, 0, "o")].count, 1);
	CHECK(ssj_long(&j, ssj_get(&j, 0, "z"), &v) == 0 && v == 9);
	/* what is dropped is still checked, and a list of any length needs one item's tokens */
	CHECK(ssj_parse_pick(&j, "{\"x\":[1,]}", 10, g_tok, 512, &pick) < 0);
	CHECK(ssj_parse_pick(&j, "{\"x\":[1,2", 9, g_tok, 512, &pick) < 0);
	CHECK(ssj_parse_pick(&j, "{\"x\":[1,2,3,4,5,6]}", 19, g_tok, 4, &pick) == 0);
	CHECK(ssj_parse(&j, "{\"x\":[1,2,3,4,5,6]}", 19, g_tok, 4) < 0);
}

/* What a reply says about the file itself, a hack or not. */
static void own(const char *file, uint32_t crc, const char *rest, struct ss_game *gm)
{
	static char t[2048];
	struct ss_ident id = { .crc = crc, .has_crc = crc != 0 };
	struct ss_own o;
	struct ssj j;
	const struct ssj_pick pick = { SS_OWN_LISTS, ss_own_pick, &o };
	snprintf(id.romnom, sizeof id.romnom, "%s", file);
	snprintf(t, sizeof t, "{\"id\":\"1\",\"noms\":[{\"region\":\"us\",\"text\":\"Mario\"},{\"region\":\"jp\",\"text\":\"Mario Jp\"}],"
	         "\"developpeur\":{\"text\":\"N\"},\"synopsis\":[{\"langue\":\"en\",\"text\":\"Game\"}],%s}", rest);
	ss_own_set(&o, &id);
	CHECK(ssj_parse_pick(&j, t, strlen(t), g_tok, 512, &pick) == 0);
	const char *reg[] = { "us" };
	CHECK(ss_game_read(&j, 0, "en", reg, 1, gm) == 0);
	ss_own_read(&j, 0, &o, "en", gm);
}

void test_scrape_own(void)
{
	static struct ss_game gm;
#define ROM(name, crc, hack) "{\"romfilename\":\"" name "\",\"romcrc\":\"" crc "\",\"hack\":\"" hack "\"}"
#define ROMS "\"roms\":[" ROM("Mario (USA).sfc", "0000000A", "0") "," ROM("Odd One (SMW1 Hack).smc", "0000000b", "0") "," \
	ROM("Mario (U) [h1].smc", "0000000C", "1") "," ROM("Other.smc", "0000000D", "1") "," ROM("Plain.smc", "0000000E", "0") "]"
#define HACKS "\"hacks\":[{\"name\":\"Odd One\",\"crc\":\"000000AA\"},{\"name\":\"Luigi&#039;s &amp; Co\",\"crc\":\"000000bb\"," \
	"\"developpeur\":\"Me\",\"datecreation\":\"2005-12-23\",\"synopsis\":[{\"langue\":\"en\",\"text\":\"A\\r\\nB\"}]}]"
	own("Mario (USA).sfc", 0xA, ROMS "," HACKS, &gm); /* the game itself */
	CHECK_STR(gm.name, "Mario");
	own("renamed.smc", 0xB, ROMS "," HACKS, &gm); /* a hack by its tag: its listed name, whatever the file is called here */
	CHECK_STR(gm.name, "Odd One");
	CHECK_STR(gm.desc, "Game"); /* the record of that name has another CRC: not taken */
	own("Mario (U) [h1].smc", 0xC, ROMS, &gm); /* marked, but with the game's name */
	CHECK_STR(gm.name, "Mario");
	own("x.smc", 0xD, ROMS, &gm); /* by ScreenScraper's mark */
	CHECK_STR(gm.name, "Other");
	own("x.smc", 0xE, ROMS, &gm); /* no hack: the game's name */
	CHECK_STR(gm.name, "Mario");
	own("Other.smc", 0xF, ROMS, &gm); /* another file with a listed name */
	CHECK_STR(gm.name, "Mario");
	own("Other.smc", 0, ROMS, &gm); /* a disc has no CRC: by its name */
	CHECK_STR(gm.name, "Other");
	own("x.smc", 0xF, "\"rom\":" ROM("Else (Hack).smc", "0000000F", "0"), &gm);
	CHECK_STR(gm.name, "Else");
	own("x.zip", 0xBB, ROMS "," HACKS, &gm); /* its own record */
	CHECK_STR(gm.name, "Luigi's & Co");
	CHECK_STR(gm.desc, "A\nB");
	CHECK_STR(gm.developer, "Me");
	CHECK_STR(gm.date, "20051223T000000");
#undef ROM
#undef ROMS
#undef HACKS
}

void test_scrape_game(void)
{
	static const char reply[] =
		"{\"response\":{\"ssuser\":{\"id\":\"u\",\"maxthreads\":\"2\",\"maxrequestsperdmin\":\"30\",\"maxrequestsperday\":\"20000\","
		"\"requeststoday\":\"7\",\"maxdownloadspeed\":\"128\"},\"jeu\":{\"id\":\"42\","
		"\"noms\":[{\"region\":\"jp\",\"text\":\"J\"},{\"region\":\"eu\",\"text\":\"E\"},{\"region\":\"ss\",\"text\":\"S\"}],"
		"\"synopsis\":[{\"langue\":\"fr\",\"text\":\"F\"},{\"langue\":\"en\",\"text\":\"Eng &quot;A&quot; &amp; B\"},{\"langue\":\"es\",\"text\":\"Esp\"}],"
		"\"note\":{\"text\":\"13\"},\"dates\":[{\"region\":\"jp\",\"text\":\"1990\"},{\"region\":\"eu\",\"text\":\"1991-03\"}],"
		"\"editeur\":{\"text\":\"&copy; P&#039;s\"},\"developpeur\":{\"text\":\"D &amp; &unknown; &\"},\"joueurs\":{\"text\":\"1-4\"},"
		"\"genres\":[{\"noms\":[{\"langue\":\"en\",\"text\":\"Action\"},{\"langue\":\"es\",\"text\":\"Acci\\u00f3n\"}]}],"
		"\"medias\":[{\"type\":\"box-2D\",\"region\":\"jp\",\"url\":\"https://x.screenscraper.fr/a?1\"},"
		"{\"type\":\"box-2D\",\"region\":\"eu\",\"url\":\"https://x.screenscraper.fr/a?2\"},"
		"{\"type\":\"sstitle\",\"region\":\"wor\",\"url\":\"https://x.screenscraper.fr/a?3\"},"
		"{\"type\":\"video\",\"url\":\"https://x.screenscraper.fr/v?4\",\"size\":\"999\"},"
		"{\"type\":\"video-normalized\",\"url\":\"https://x.screenscraper.fr/v?5\"}]}}}";
	static struct ssj_tok tok[1024];
	struct ssj j;
	CHECK(ssj_parse(&j, reply, strlen(reply), tok, 1024) == 0);
	static struct ss_game gm;
	const char *reg[SS_REGIONS_MAX];
	int n = ss_region_order("auto", "Game (Europe).zip", reg);
	CHECK(ss_game_read(&j, ssj_path(&j, 0, "response", "jeu", NULL), "es", reg, n, &gm) == 0);
	CHECK_EQ(gm.id, 42);
	CHECK_STR(gm.name, "E");
	CHECK_STR(gm.desc, "Esp");
	CHECK_STR(gm.desc_lang, "es");
	CHECK_STR(gm.rating, "0.65");
	CHECK_STR(gm.date, "19910301T000000");
	CHECK_STR(gm.genre, "Acci\xc3\xb3n");
	CHECK_STR(gm.players, "1-4");
	CHECK_STR(gm.publisher, "\xc2\xa9 P's"); /* HTML's character references decoded, others as they are */
	CHECK_STR(gm.developer, "D & &unknown; &");
	CHECK_STR(gm.media[SK_BOX].region, "eu");
	CHECK_STR(gm.media[SK_BOX].url, "https://x.screenscraper.fr/a?2");
	CHECK_STR(gm.media[SK_SHOT].type, "sstitle"); /* no ss: the title screen */
	CHECK(!gm.media[SK_LABEL].found);
	CHECK_STR(gm.media[SK_VIDEO].type, "video-normalized");
	/* zh: English, never French */
	CHECK(ss_game_read(&j, ssj_path(&j, 0, "response", "jeu", NULL), "zh", reg, n, &gm) == 0);
	CHECK_STR(gm.desc, "Eng \"A\" & B");
	CHECK_STR(gm.genre, "Action");
	struct ss_quota q = { 0 };
	ss_quota_read(&j, &q);
	CHECK(q.known && q.threads == 2 && q.per_min == 30 && q.per_day == 20000 && q.today == 7 && q.speed_kb == 128);
	CHECK(ss_url_ok("https://neoclone.screenscraper.fr/api2/mediaJeu.php?x", NULL));
	CHECK(ss_url_ok("https://screenscraper.fr/x", NULL));
	CHECK(!ss_url_ok("http://neoclone.screenscraper.fr/x", NULL));
	CHECK(!ss_url_ok("https://evilscreenscraper.fr/x", NULL));
	CHECK(!ss_url_ok("https://screenscraper.fr.evil.com/x", NULL));
	CHECK(!ss_url_ok("https://user@screenscraper.fr/x", NULL));
	CHECK(ss_url_ok("https://127.0.0.1:8443/x", "127.0.0.1:8443"));
	CHECK(!ss_url_ok("https://evil.com\\.screenscraper.fr/x", NULL));
	CHECK(!ss_url_ok("https://evil.com%2F.screenscraper.fr/x", NULL));
	CHECK(!ss_url_ok("https://evil.com:80.screenscraper.fr/x", NULL));
	char u[64];
	CHECK(ss_url_clean("https://h/a?m=ss(wor)&n=1,2'%20%5b~#f", u, sizeof u) == 0);
	CHECK_STR(u, "https://h/a?m=ss(wor)&n=1,2'%20%5b~#f");
	CHECK(ss_url_clean("a b[1]{2}|\"\\\xc3\xa9\x01\t\x7f", u, sizeof u) == 0);
	CHECK_STR(u, "a%20b%5B1%5D%7B2%7D%7C%22%5C%C3%A9%01%09%7F");
	CHECK(ss_url_clean("<>^`%2%zz%", u, sizeof u) == 0);
	CHECK_STR(u, "%3C%3E%5E%60%252%25zz%25");
	CHECK(ss_url_clean("abcd", u, 7) == 0);
	CHECK_STR(u, "abcd");
	CHECK(ss_url_clean("abcde", u, 7) == -1);
	CHECK_STR(u, "");
	ss_line_text("a=\"b\" \xc3\xa9\n\x01\x7f\xc2\x85.x", 14, u, sizeof u);
	CHECK_STR(u, "a=\"b\" \xc3\xa9????.");
	/* cut before a character that does not fit whole */
	ss_line_text("ab\xe5\xad\x97" "cd", 7, u, 5);
	CHECK_STR(u, "ab");
	ss_line_text("ab\xe5\xad\x97" "cd", 7, u, 6);
	CHECK_STR(u, "ab\xe5\xad\x97");
	ss_line_text("ab\xe5\xad\x97" "cd", 7, u, 8);
	CHECK_STR(u, "ab\xe5\xad\x97" "cd");
}

static char *gl_out(const struct gamelist *g)
{
	size_t n;
	return gl_text(g, &n);
}

void test_scrape_gamelist(void)
{
	/* Another tool's file: comments, folders, attributes, entities, CDATA, odd spacing: all kept byte for byte. */
	static const char in[] =
		"\xef\xbb\xbf<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!-- Skraper -->\n<gameList>\n"
		"  <provider><System>Mega Drive</System></provider>\n"
		"  <folder><path>./Sub</path><name>Sub</name></folder>\n"
		"  <game id=\"9\" source=\"Skraper\">\n    <path>./A &amp; B.md</path>\n    <name>A</name>\n"
		"    <desc><![CDATA[Old <desc>]]></desc>\n    <favorite>true</favorite>\n    <rating/>\n  </game>\n"
		"  <game><path>Sub/C.md</path><name>C</name></game>\n"
		"</gameList>\n";
	struct gamelist g;
	CHECK(gl_parse(&g, in, strlen(in)) == 0);
	CHECK_EQ(g.n, 2);
	char *t = gl_out(&g);
	CHECK(t && !strcmp(t, in));
	free(t);
	int a = gl_find(&g, "A & B.md"), c = gl_find(&g, "./Sub/C.md");
	CHECK(a == 0 && c == 1);
	CHECK(gl_has(&g, a, "desc") && gl_has(&g, a, "favorite") && !gl_has(&g, a, "rating") && !gl_has(&g, a, "genre"));
	/* several elements in one walk: an empty one, one that is not there, one cut */
	char name[8], desc[32], rating[8] = "x", genre[8] = "x", fav[3];
	struct gl_out v[] = { { .tag = "genre", .out = genre, .cap = sizeof genre }, { .tag = "rating", .out = rating, .cap = sizeof rating },
	                      { .tag = "desc", .out = desc, .cap = sizeof desc }, { .tag = "name", .out = name, .cap = sizeof name } };
	gl_values(&g, a, v, 4);
	CHECK_STR(name, "A");
	CHECK_STR(desc, "Old <desc>");
	CHECK(v[2].len == 10 && !v[0].len && !v[1].len && !rating[0] && !genre[0]);
	CHECK(gl_value(&g, a, "favorite", fav, sizeof fav) == strlen(fav) && !strncmp(fav, "true", strlen(fav)));
	gl_values(&g, 99, v, 4);
	CHECK(!v[3].len && !name[0]);
	/* fill in: the empty rating replaced, desc kept, genre added before </game> at the entry's indent */
	struct gl_field f[] = { { "desc", "New" }, { "rating", "0.80" }, { "genre", "A<B" }, { "players", "" } };
	CHECK(gl_set(&g, "A & B.md", "id=\"1\"", f, 4, 0) == 0);
	/* overwrite on the one-line entry: replaced in place, added on the same line */
	struct gl_field f2[] = { { "name", "Cee" }, { "desc", "D" } };
	CHECK(gl_set(&g, "Sub/C.md", NULL, f2, 2, 1) == 0);
	/* a new entry before </gameList> */
	struct gl_field f3[] = { { "name", "N & M" }, { "desc", "x\x01y" } };
	CHECK(gl_set(&g, "New (USA).md", "id=\"5\" source=\"ScreenScraper.fr\"", f3, 2, 0) == 0);
	t = gl_out(&g);
	static const char want[] =
		"\xef\xbb\xbf<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!-- Skraper -->\n<gameList>\n"
		"  <provider><System>Mega Drive</System></provider>\n"
		"  <folder><path>./Sub</path><name>Sub</name></folder>\n"
		"  <game id=\"9\" source=\"Skraper\">\n    <path>./A &amp; B.md</path>\n    <name>A</name>\n"
		"    <desc><![CDATA[Old <desc>]]></desc>\n    <favorite>true</favorite>\n    <rating>0.80</rating>\n"
		"  \t<genre>A&lt;B</genre>\n  </game>\n"
		"  <game><path>Sub/C.md</path><name>Cee</name><desc>D</desc></game>\n"
		"\t<game id=\"5\" source=\"ScreenScraper.fr\">\n\t\t<path>./New (USA).md</path>\n\t\t<name>N &amp; M</name>\n"
		"\t\t<desc>xy</desc>\n\t</game>\n"
		"</gameList>\n";
	CHECK(t && !strcmp(t, want));
	if (t && strcmp(t, want)) fprintf(stderr, "got:\n%s\n", t);
	free(t);
	/* the text written reads back the same */
	t = gl_out(&g);
	struct gamelist g2;
	CHECK(gl_parse(&g2, t, strlen(t)) == 0 && g2.n == 3 && gl_find(&g2, "New (USA).md") == 2);
	gl_free(&g2);
	free(t);
	gl_free(&g);
	/* refused: another root, a DOCTYPE, an unknown entity, mismatched tags, two roots, text outside */
	static const char *const bad[] = {
		"<gamelist></gamelist>", "<!DOCTYPE x><gameList></gameList>", "<gameList><game><path>&foo;</path></game></gameList>",
		"<gameList><game></gameList>", "<gameList></gameList><gameList></gameList>", "x<gameList></gameList>",
		"<gameList/>", "<gameList><game a=1></game></gameList>",
	};
	for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) CHECK(gl_parse(&g, bad[i], strlen(bad[i])) < 0);
	/* a missing file starts empty, and is written whole */
	char dir[64], path[300];
	snprintf(dir, sizeof dir, "/tmp/pp-unit-scrape-%d", (int)getpid());
	snprintf(path, sizeof path, "%s/gamelist.xml", dir);
	ss_mkdirs(dir);
	CHECK(gl_load(&g, path) == 0 && g.n == 0);
	struct gl_field f4[] = { { "name", "Z" } };
	CHECK(gl_set(&g, "Z.md", NULL, f4, 1, 0) == 0 && gl_save(&g, path) == 0);
	gl_free(&g);
	size_t n;
	char *back = ss_read_file(path, 4096, &n);
	CHECK(back && !strcmp(back, "<?xml version=\"1.0\"?>\n<gameList>\n\t<game>\n\t\t<path>./Z.md</path>\n\t\t<name>Z</name>\n\t</game>\n</gameList>\n"));
	free(back);
	unlink(path);
	rmdir(dir);
}

/* A stored zip (no compression) of the given members, built here: its bytes in out, its size returned. */
static size_t make_zip(unsigned char *out, const char *const *names, const char *const *datas, int n)
{
	size_t o = 0, cd_start, offs[8];
	for (int i = 0; i < n; i++) {
		size_t nl = strlen(names[i]), dl = strlen(datas[i]);
		uint32_t c = ss_crc32(0, datas[i], dl);
		offs[i] = o;
		unsigned char h[30] = { 0x50, 0x4b, 3, 4, 20 };
		memcpy(h + 14, &c, 4);
		uint32_t sz = (uint32_t)dl;
		memcpy(h + 18, &sz, 4);
		memcpy(h + 22, &sz, 4);
		h[26] = (unsigned char)nl;
		memcpy(out + o, h, 30);
		memcpy(out + o + 30, names[i], nl);
		memcpy(out + o + 30 + nl, datas[i], dl);
		o += 30 + nl + dl;
	}
	cd_start = o;
	for (int i = 0; i < n; i++) {
		size_t nl = strlen(names[i]), dl = strlen(datas[i]);
		uint32_t c = ss_crc32(0, datas[i], dl), sz = (uint32_t)dl, off = (uint32_t)offs[i];
		unsigned char h[46] = { 0x50, 0x4b, 1, 2, 20, 0, 20 };
		memcpy(h + 16, &c, 4);
		memcpy(h + 20, &sz, 4);
		memcpy(h + 24, &sz, 4);
		h[28] = (unsigned char)nl;
		memcpy(h + 42, &off, 4);
		memcpy(out + o, h, 46);
		memcpy(out + o + 46, names[i], nl);
		o += 46 + nl;
	}
	unsigned char e[22] = { 0x50, 0x4b, 5, 6 };
	e[8] = e[10] = (unsigned char)n;
	uint32_t cds = (uint32_t)(o - cd_start), cdo = (uint32_t)cd_start;
	memcpy(e + 12, &cds, 4);
	memcpy(e + 16, &cdo, 4);
	memcpy(out + o, e, 22);
	return o + 22;
}

void test_scrape_ident(void)
{
	CHECK_EQ(ss_crc32(0, "123456789", 9), 0xCBF43926u);
	CHECK_EQ(ss_crc32(ss_crc32(0, "1234", 4), "56789", 5), 0xCBF43926u);
	static unsigned char z[4096];
	const char *names[] = { "dir/", "readme.txt", "dir/Game (USA).gba" }, *datas[] = { "", "hi", "the game itself" };
	size_t n = make_zip(z, names, datas, 3);
	char name[256];
	uint64_t size;
	uint32_t crc;
	CHECK(ss_zip_largest(z, n, n, name, sizeof name, &size, &crc) == 0);
	CHECK_STR(name, "Game (USA).gba");
	CHECK_EQ(size, 15);
	CHECK_EQ(crc, ss_crc32(0, "the game itself", 15));
	CHECK(ss_zip_largest(z + n - 22, 22, n, name, sizeof name, &size, &crc) == -2); /* the directory is not in the tail */
	CHECK(ss_zip_largest(z, n - 1, n - 1, name, sizeof name, &size, &crc) == -1);   /* no end record */
	/* the file: a zip's member, a plain cartridge's CRC, a disc by name and size */
	char keep[sizeof g_dir];
	memcpy(keep, g_dir, sizeof keep);
	snprintf(g_dir, sizeof g_dir, "/tmp/pp-unit-ident-%d", (int)getpid());
	mkdir(g_dir, 0755);
	put("a.zip", (const char *)z, n);
	put("b.gba", "the game itself", 15);
	put("c.chd", "disc", 4);
	put("d.m3u", "#x\nc.chd\n", 9);
	char p[300];
	struct ss_ident id;
	snprintf(p, sizeof p, "%s/a.zip", g_dir);
	CHECK(ss_ident_file(p, "a.zip", &id, NULL) == 0 && id.zip && id.has_crc && !strcmp(id.romnom, "Game (USA).gba") && id.size == 15);
	CHECK(!id.has_zip_crc && ss_zip_self_crc(p, &id, NULL) == 0 && id.zip_crc == ss_crc32(0, z, n) && id.zip_size == n);
	snprintf(p, sizeof p, "%s/b.gba", g_dir);
	CHECK(ss_ident_file(p, "b.gba", &id, NULL) == 0 && !id.zip && id.has_crc && id.crc == ss_crc32(0, "the game itself", 15));
	snprintf(p, sizeof p, "%s/c.chd", g_dir);
	CHECK(ss_ident_file(p, "c.chd", &id, NULL) == 0 && !id.has_crc && id.size == 4);
	snprintf(p, sizeof p, "%s/d.m3u", g_dir);
	CHECK(ss_ident_file(p, "d.m3u", &id, NULL) == 0 && !strcmp(id.romnom, "c.chd") && id.size == 4);
	for (const char *f = "a.zip\0b.gba\0c.chd\0d.m3u\0"; *f; f += strlen(f) + 1) {
		snprintf(p, sizeof p, "%s/%s", g_dir, f);
		unlink(p);
	}
	rmdir(g_dir);
	memcpy(g_dir, keep, sizeof keep);
	/* systems by folder and extension */
	CHECK_EQ(ss_system_id("GB", "x.gbc"), 10);
	CHECK_EQ(ss_system_id("gb", "x.gb"), 9);
	CHECK_EQ(ss_system_id("NES", "x.FDS"), 106);
	CHECK_EQ(ss_system_id("PCE", "x.chd"), 114);
	CHECK_EQ(ss_system_id("PCE", "x.pce"), 31);
	CHECK_EQ(ss_system_id("ARCADE", "x.zip"), 75);
	CHECK_EQ(ss_system_id("NEOGEO", "x.7z"), 142);
	CHECK_EQ(ss_system_id("PORTS", "x.sh"), 0);
	/* names */
	char s[128];
	ss_search_name("Legend of Zelda, The - A Link (USA) (Rev 1) [!].sfc", s, sizeof s);
	CHECK_STR(s, "Legend of Zelda, The - A Link");
	ss_name_key("Legend of Zelda, The - A Link", s, sizeof s);
	char k2[128];
	ss_name_key("The Legend of Zelda: A Link", k2, sizeof k2);
	CHECK_STR(s, k2);
	ss_name_key("Sonic 2", s, sizeof s);
	ss_name_key("Sonic", k2, sizeof k2);
	CHECK(strcmp(s, k2));
	/* regions */
	CHECK_STR(ss_region_tag("X (USA, Europe).md"), "us");
	CHECK_STR(ss_region_tag("X (Rev 1) (Japan).md"), "jp");
	CHECK_STR(ss_region_tag("X (E) [!].md"), "eu");
	CHECK(ss_region_tag("X (Proto).md") == NULL);
	const char *r[SS_REGIONS_MAX];
	int nr = ss_region_order("auto", "X (Japan).md", r);
	CHECK(nr == 4 && !strcmp(r[0], "jp") && !strcmp(r[1], "us") && !strcmp(r[2], "eu") && !strcmp(r[3], "wor"));
	nr = ss_region_order("auto", "X (France).md", r);
	CHECK(nr == 5 && !strcmp(r[0], "fr") && !strcmp(r[1], "us"));
	nr = ss_region_order("auto", "X.md", r);
	CHECK(nr == 4 && !strcmp(r[0], "us"));
	nr = ss_region_order("wor", "X (Japan).md", r);
	CHECK(nr == 4 && !strcmp(r[0], "wor") && !strcmp(r[1], "us") && !strcmp(r[3], "jp"));
}

void test_scrape_sched(void)
{
	struct ss_pace p = { 0, 30, 1200 };
	uint64_t w1 = 0, w2 = 0;
	CHECK_EQ(ss_pace_take(&p, &w1, 1, 1000), 0);          /* a lookup: the next any request 2 s on (30 a minute) */
	CHECK_EQ(ss_pace_take(&p, &w2, 0, 1500), 1500);       /* another worker's download waits for it */
	CHECK_EQ(ss_pace_take(&p, &w2, 0, 3000), 0);
	p.per_min = 0;
	CHECK_EQ(ss_pace_take(&p, &w1, 1, 4999), 1);          /* the 30-a-minute gap still runs from the last request */
	CHECK_EQ(ss_pace_take(&p, &w1, 1, 5000), 0);
	CHECK_EQ(ss_pace_take(&p, &w1, 1, 5100), 1100);       /* the same worker's next lookup: 1.2 s apart */
	CHECK_EQ(ss_pace_take(&p, &w1, 0, 5100), 0);          /* its download need not wait */
	CHECK_EQ(ss_pace_take(&p, &w1, 1, 6200), 0);
}

/* The menu's side (src/features/scraper.h): the choices' file and the run's state file. */
void test_scraper_files(void)
{
	struct pp_scr_settings s;
	char text[600];
	pp_scr_settings_parse("", &s);
	CHECK(s.tick[SCR_T_BOX] && !s.tick[SCR_T_SHOT] && s.tick[SCR_T_LABEL] && !s.tick[SCR_T_VIDEO] && s.tick[SCR_T_RATING] &&
	      s.tick[SCR_T_SYNOPSIS] && !s.overwrite && s.region == SCR_R_AUTO && s.all);
	CHECK(pp_scr_settings_format(&s, text, sizeof text) > 0);
	CHECK_STR(text, "boxart=on\nscreenshot=off\nlabel=on\nvideo=off\nrating=on\nsynopsis=on\noverwrite=off\nregion=auto\nsystems=all\n");
	pp_scr_settings_parse("video=on\nboxart=off\noverwrite=on\nregion=jp\nsystems=GBA,MD;x\n", &s);
	CHECK(s.tick[SCR_T_VIDEO] && !s.tick[SCR_T_BOX] && s.overwrite && s.region == SCR_R_JP && !s.all);
	CHECK_STR(s.systems, "GBA,MDx"); /* folder letters only */
	CHECK(pp_scr_system_chosen(&s, "gba") && !pp_scr_system_chosen(&s, "MD") && !pp_scr_system_chosen(&s, "GB"));
	pp_scr_system_set(&s, "SNES", 1);
	pp_scr_system_set(&s, "GBA", 0);
	CHECK_STR(s.systems, "MDx,SNES");
	pp_scr_settings_parse("region=mars\n", &s);
	CHECK_EQ(s.region, SCR_R_AUTO);
	struct pp_scr_state st;
	pp_scr_parse_state("pid=9\nstate=waiting\nreason=daily\nsystem=MD\ndone=3\ntotal=40\nfound=2\nnotfound=1\nfailed=0\n"
	                   "skipped=0\ntoday=7\nmax=20000\ngen=5\nchanged=MD,GBA\n", &st);
	CHECK(st.run == SCR_RUN_WAITING && !strcmp(st.reason, "daily") && !strcmp(st.system, "MD") && st.done == 3 &&
	      st.total == 40 && st.found == 2 && st.notfound == 1 && st.today == 7 && st.max == 20000 && st.gen == 5 &&
	      !strcmp(st.changed, "MD,GBA"));
	CHECK_STR(st.name, "");
	/* the game's name may hold anything but a line's end */
	char longest[256], state[600];
	memset(longest, 'x', sizeof longest - 1);
	longest[sizeof longest - 1] = 0;
	memcpy(longest, "name=\"A\" = B", 12);
	snprintf(state, sizeof state, "state=running\nsystem=MD\nname=%s\ndone=3\n", longest);
	pp_scr_parse_state(state, &st);
	CHECK_STR(st.name, longest);
	CHECK(st.run == SCR_RUN_RUNNING && !strcmp(st.system, "MD") && st.done == 3);
	pp_scr_parse_state("state=bogus\ndone=-4\nmax=0\n", &st);
	CHECK(st.run == SCR_RUN_NONE && st.done == 0 && st.max == -1 && st.today == -1);
}
