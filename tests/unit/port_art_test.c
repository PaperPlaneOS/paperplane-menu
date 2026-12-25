/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: port_art (the pictures PortMaster's ports bring) and the Ports folder's media index. */
#include "media_index.h"
#include "port_art.h"
#include "unit.h"

static const char *const g_ports_exts[] = { PP_EXT_NO_DIRS, "sh", NULL };

static int parse_str(const char *text, struct pp_port_json *pj) { return pp_port_json_parse(text, strlen(text), pj); }

/* port.json as the list reads it: what it keeps, and what makes the whole file unusable. */
void test_port_json(void)
{
	struct pp_port_json pj;
	CHECK_EQ(parse_str("{\"version\": 4, \"items\": [\"Celeste.sh\", \"celeste/\"], \"attr\": {\"title\": \"C\", "
	                   "\"genres\": [\"a\", 1, null, {\"x\": [true, false]}], \"image\": {\"screenshot\": "
	                   "\"screenshot.jpg\", \"covers\": [\"cover.png\"], \"thumbnail\": null, \"video\": null}}, "
	                   "\"status\": {\"md5\": \"x\"}, \"n\": -1.5e3}", &pj), 0);
	CHECK_EQ(pj.n_items, 2);
	CHECK_STR(pj.items[0], "Celeste.sh");
	CHECK_STR(pj.items[1], "celeste/");
	CHECK_EQ(pj.n_covers, 1);
	CHECK_STR(pj.covers[0], "cover.png");
	CHECK_STR(pj.screenshot, "screenshot.jpg");
	CHECK_EQ(pj.has_opt, 0);
	/* "cover" (one, possibly null) after "covers", whichever comes first; items_opt; escapes; a BOM. */
	CHECK_EQ(parse_str("\xEF\xBB\xBF{\"attr\": {\"image\": {\"cover\": \"c\\u00e9.png\", \"covers\": [\"a\\/b.png\", 7]}},"
	                   " \"items_opt\": [\"Extra.sh\"], \"items\": [\"Tab\\tName.sh\", \"\\ud83d\\ude00.sh\"]}", &pj), 0);
	CHECK_EQ(pj.n_covers, 2);
	CHECK_STR(pj.covers[0], "a/b.png");
	CHECK_STR(pj.covers[1], "c\xC3\xA9.png");
	CHECK_STR(pj.items[0], "Tab\tName.sh");
	CHECK_STR(pj.items[1], "\xF0\x9F\x98\x80.sh");
	CHECK_EQ(pj.has_opt, 1);
	CHECK_EQ(parse_str("{\"attr\": {\"image\": {\"cover\": null, \"covers\": null, \"screenshot\": null}}, "
	                   "\"items_opt\": []}", &pj), 0);
	CHECK_EQ(pj.n_covers, 0);
	CHECK_EQ(pj.has_opt, 0);
	CHECK_STR(pj.screenshot, "");
	/* Too long, a NUL or a lone surrogate: that entry is left out, the rest kept. */
	char big[700];
	memset(big, 'a', sizeof big);
	memcpy(big, "{\"items\": [\"", 12);
	strcpy(big + 600, "\", \"\\u0000.sh\", \"\\ud800.sh\", \"ok.sh\"]}");
	CHECK_EQ(parse_str(big, &pj), 0);
	CHECK_EQ(pj.n_items, 1);
	CHECK_STR(pj.items[0], "ok.sh");
	/* At most PP_PORT_ITEMS_MAX items. */
	char many[2048] = "{\"items\": [";
	for (int i = 0; i < 40; i++) snprintf(many + strlen(many), sizeof many - strlen(many), "%s\"g%d.sh\"", i ? "," : "", i);
	strcat(many, "]}");
	CHECK_EQ(parse_str(many, &pj), 0);
	CHECK_EQ(pj.n_items, PP_PORT_ITEMS_MAX);
	/* Not JSON, or not an object at the top: unusable, nothing kept. */
	static const char *const bad[] = {
		"", "[]", "\"x\"", "{", "{\"items\": [\"a.sh\"]", "{\"items\": [\"a.sh\",]}", "{\"items\": [\"a.sh\"]} x",
		"{items: []}", "{\"a\": tru}", "{\"a\": \"\\x\"}", "{\"a\": \"\\u12\"}", "{\"a\": \"line\nbreak\"}",
		"{\"a\": -}", "{\"a\" 1}", "{\"a\": 1,}", "{\"items\": [\"a.sh\"], \"attr\": {\"image\": {\"covers\": [\"c.png\"]}",
	};
	for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
		CHECK_EQ(parse_str(bad[i], &pj), -1);
		CHECK_EQ(pj.n_items + pj.n_covers, 0);
	}
	/* Nested past the depth bound (valid JSON otherwise), and a file cut short anywhere. */
	char deep[256] = "{\"a\": ";
	for (int i = 0; i < 100; i++) strcat(deep, "[");
	for (int i = 0; i < 100; i++) strcat(deep, "]");
	strcat(deep, "}");
	CHECK_EQ(parse_str(deep, &pj), -1);
	char nested[256] = "{\"a\": ";
	for (int i = 0; i < 20; i++) strcat(nested, "[");
	for (int i = 0; i < 20; i++) strcat(nested, "]");
	strcat(nested, ", \"items\": [\"x.sh\"]}");
	CHECK_EQ(parse_str(nested, &pj), 0);
	CHECK_EQ(pj.n_items, 1);
	static const char full[] = "{\"items\": [\"A.sh\"], \"attr\": {\"image\": {\"covers\": [\"c.png\"]}}}";
	for (size_t n = 0; n < sizeof full - 1; n++) CHECK_EQ(pp_port_json_parse(full, n, &pj), -1);
	CHECK_EQ(pp_port_json_parse(full, sizeof full - 1, &pj), 0);

	/* Picture paths: inside the Ports folder, a picture the helper decodes. */
	CHECK_STR(pp_port_rel_ok("cover.png") ? pp_port_rel_ok("cover.png") : "-", "cover.png");
	CHECK_STR(pp_port_rel_ok("./a/b.JPG") ? pp_port_rel_ok("./a/b.JPG") : "-", "a/b.JPG");
	CHECK(pp_port_rel_ok("x.jpeg") != NULL);
	static const char *const no[] = { "", "/etc/x.png", "../x.png", "a/../../x.png", "a/./x.png", "a//x.png",
	                                  "a\\x.png", "x.gif", "x.png/", ".png", "a/.png", "x", "a.png/b", "./",
	                                  "x\n.png", "..", "a/..", "x.png.txt" };
	for (size_t i = 0; i < sizeof no / sizeof no[0]; i++) CHECK(pp_port_rel_ok(no[i]) == NULL);
}

struct seen_games {
	char path[4][PP_PORT_NAME_MAX], image[4][PP_PORT_NAME_MAX];
	int n;
};

static int note_game(void *ctx, const char *path, const char *image)
{
	struct seen_games *s = ctx;
	if (s->n < 4) {
		strcpy(s->path[s->n], path);
		strcpy(s->image[s->n], image);
	}
	s->n++;
	return 0;
}

/* gameinfo.xml: each <game>'s path and image, entities decoded, "./" removed; a game without both is left out. */
void test_port_gameinfo(void)
{
	static const char xml[] =
		"<?xml version='1.0'?>\n<gameList>\n  <game>\n    <path>./A &amp; B.sh</path>\n    <name>x</name>\n"
		"    <image>\n ./a/cover&#46;png </image>\n  </game>\n  <game id=\"2\"><path>./NoImage.sh</path></game>\n"
		"  <game><image>./x.png</image><path>./C&#x27;s.sh</path></game>\n"
		"  <game><path>./Bad &bogus; entity.sh</path><image>./y.png</image></game>\n"
		"  <game><path>./Cut.sh</path><image>./z.png</image>";
	struct seen_games s = { .n = 0 };
	pp_port_gameinfo_scan(xml, sizeof xml - 1, note_game, &s);
	CHECK_EQ(s.n, 3);
	CHECK_STR(s.path[0], "A & B.sh");
	CHECK_STR(s.image[0], "a/cover.png");
	CHECK_STR(s.path[1], "C's.sh");
	CHECK_STR(s.image[1], "x.png");
	CHECK_STR(s.path[2], "Cut.sh"); /* the file cut short: what is there is read, no further */
	s.n = 0;
	static const char not_game[] = "<gameList><gameX><path>a.sh</path><image>b.png</image></gameX></gameList>";
	pp_port_gameinfo_scan(not_game, sizeof not_game - 1, note_game, &s);
	CHECK_EQ(s.n, 0);
	pp_port_gameinfo_scan("", 0, note_game, &s);
	CHECK_EQ(s.n, 0);
}

static int item_named(const struct pp_listing *l, const char *name)
{
	for (size_t i = 0; i < l->count; i++)
		if (!strcmp(l->pool + l->items[i].off, name)) return (int)i;
	return -1;
}

static const char *art_of(const struct pp_media_index *ix, const struct pp_listing *l, const char *name)
{
	int i = item_named(l, name);
	if (i < 0) return "(not listed)";
	return ix->art[i] ? ix->pool + ix->art[i] - 1 : "";
}

static void port_json(const char *folder, const char *items, const char *image)
{
	char rel[256], text[1024];
	snprintf(rel, sizeof rel, "Roms/PORTS/%s/port.json", folder);
	snprintf(text, sizeof text, "{\"version\": 4, \"name\": \"%s.zip\", \"items\": [%s], \"attr\": {\"title\": \"t\", "
	         "\"image\": {%s}}}", folder, items, image);
	puts_(rel, text);
}

/* The Ports folder's index: the user's box art, then each port's own picture by port_art.h's order. */
void test_port_art(void)
{
	snprintf(g_dir, sizeof g_dir, "/tmp/pp-unit-portart-%d", (int)getpid());
	mkdir(g_dir, 0755);
	static const char *const scripts[] = {
		"Celeste.sh", "Half-Life.sh", "Gta.sh", "Neverball.sh", "Neverputt.sh", "Plain.sh", "Named Shot.sh",
		"PortMaster.sh", "Blue Shift.sh", "Broken.sh", "Mine.sh", "Lonely.sh", "Escape.sh", "Big.sh", "Odd Case.sh",
		"Dir Cover.sh", "Escape2.sh",
	};
	for (size_t i = 0; i < sizeof scripts / sizeof scripts[0]; i++) {
		char rel[128];
		snprintf(rel, sizeof rel, "Roms/PORTS/%s", scripts[i]);
		puts_(rel, "#!/bin/bash\n");
	}
	/* cover.png wins over the screenshot */
	port_json("celeste", "\"Celeste.sh\", \"celeste/\"", "\"screenshot\": \"screenshot.jpg\", \"covers\": [\"cover.png\"]");
	puts_("Roms/PORTS/celeste/cover.png", "p");
	puts_("Roms/PORTS/celeste/screenshot.jpg", "j");
	/* several covers: cover.png first whatever their order; the folder's gameinfo.xml names the optional scripts */
	{
		char rel[] = "Roms/PORTS/Half-Life/port.json";
		char text[1024];
		snprintf(text, sizeof text, "{\"items\": [\"Half-Life.sh\", \"Half-Life/\"], \"items_opt\": [\"Blue Shift.sh\"], "
		         "\"attr\": {\"image\": {\"screenshot\": \"screenshot.jpg\", \"covers\": [\"cover.opposingforce.png\", "
		         "\"cover.png\", \"cover.blueshift.png\"]}}}");
		puts_(rel, text);
	}
	puts_("Roms/PORTS/Half-Life/cover.png", "p");
	puts_("Roms/PORTS/Half-Life/cover.opposingforce.png", "p");
	puts_("Roms/PORTS/Half-Life/cover.blueshift.png", "p");
	puts_("Roms/PORTS/Half-Life/gameinfo.xml", "<gameList><game><path>./Half-Life.sh</path><image>./Half-Life/cover.png"
	      "</image></game><game><path>./Blue Shift.sh</path><image>./Half-Life/cover.blueshift.png</image></game></gameList>");
	/* no cover.png: the first of "covers" that exists, then "cover" */
	port_json("gta", "\"Gta.sh\", \"gta/\"", "\"screenshot\": \"gta.screenshot.jpg\", \"covers\": [\"gone.png\", "
	          "\"cover.b.png\"], \"cover\": \"cover.a.png\"");
	puts_("Roms/PORTS/gta/cover.a.png", "p");
	puts_("Roms/PORTS/gta/cover.b.png", "p");
	/* two scripts, one folder; no cover: the screenshot port.json names */
	port_json("neverball", "\"Neverball.sh\", \"neverball/\", \"Neverputt.sh\"", "\"screenshot\": \"screenshot.jpg\", \"covers\": []");
	puts_("Roms/PORTS/neverball/screenshot.jpg", "j");
	puts_("Roms/PORTS/neverball/screenshot.png", "p");
	/* the named screenshot missing: screenshot.png, then screenshot.jpg */
	port_json("plain", "\"Plain.sh\", \"plain/\"", "\"screenshot\": \"missing.jpg\", \"cover\": null");
	puts_("Roms/PORTS/plain/screenshot.jpg", "j");
	port_json("named", "\"Named Shot.sh\", \"named/\"", "\"screenshot\": \"shots/named.screenshot.jpg\"");
	puts_("Roms/PORTS/named/shots/named.screenshot.jpg", "j");
	puts_("Roms/PORTS/named/screenshot.png", "p");
	/* no port.json: gameinfo.xml's image (PortMaster's own folder) */
	puts_("Roms/PORTS/PortMaster/gameinfo.xml", "<?xml version='1.0' encoding='utf-8'?>\n<gameList>\n  <game>\n"
	      "    <path>./PortMaster.sh</path>\n    <image>./PortMaster/screenshot.png</image>\n  </game>\n</gameList>");
	puts_("Roms/PORTS/PortMaster/screenshot.png", "p");
	puts_("Roms/PORTS/PortMaster/control.txt", "x");
	/* a port.json that is not JSON: as none, so its gameinfo.xml; its image missing: the folder's cover.png */
	puts_("Roms/PORTS/broken/port.json", "{\"items\": [\"Broken.sh\", ");
	puts_("Roms/PORTS/broken/cover.png", "p");
	puts_("Roms/PORTS/broken/gameinfo.xml", "<gameList><game><path>./Broken.sh</path><image>./broken/gone.png</image>"
	      "</game></gameList>");
	/* the user's own box art wins over the port's */
	port_json("mine", "\"Mine.sh\", \"mine/\"", "\"screenshot\": \"screenshot.png\"");
	puts_("Roms/PORTS/mine/cover.png", "p");
	puts_("Roms/PORTS/boxart/Mine.png", "p");
	/* Lonely.sh: no port names it */
	/* paths out of the Ports folder or out of the port's folder are refused, from port.json and gameinfo.xml */
	puts_("Roms/secret.png", "s");
	puts_("Roms/PORTS/escape/secret.png", "s");
	port_json("escape", "\"Escape.sh\", \"escape/\"", "\"screenshot\": \"/tmp/x.png\", \"covers\": [\"../../secret.png\", "
	          "\"..\\\\secret.png\", \"sub/../secret.png\"]");
	puts_("Roms/PORTS/loose/gameinfo.xml", "<gameList><game><path>./Escape2.sh</path><image>./../secret.png</image>"
	      "</game><game><path>../Lonely.sh</path><image>./escape/secret.png</image></game><game><path>/x/Lonely.sh"
	      "</path><image>./escape/secret.png</image></game></gameList>");
	/* a port.json over the size bound: as none */
	{
		size_t n = PP_PORT_FILE_MAX + 2;
		char *text = malloc(n);
		memset(text, ' ', n);
		const char head[] = "{\"items\": [\"Big.sh\"]}";
		memcpy(text, head, sizeof head - 1);
		put("Roms/PORTS/big/port.json", text, n);
		free(text);
		puts_("Roms/PORTS/big/cover.png", "p");
	}
	/* names in any case, as FAT; a folder named like a picture is not one */
	port_json("oddcase", "\"odd CASE.SH\"", "\"screenshot\": \"screenshot.png\"");
	puts_("Roms/PORTS/oddcase/screenshot.png", "p");
	port_json("dircover", "\"Dir Cover.sh\"", "\"screenshot\": \"screenshot.jpg\"");
	puts_("Roms/PORTS/dircover/cover.png/x", "x");
	puts_("Roms/PORTS/dircover/screenshot.jpg", "j");

	char dir[512];
	struct pp_listing l;
	struct pp_media_index ix;
	snprintf(dir, sizeof dir, "%s/Roms/PORTS", g_dir);
	CHECK_EQ(pp_list_dir(dir, g_ports_exts, &l, NULL, NULL), 0);
	CHECK_EQ(l.count, sizeof scripts / sizeof scripts[0]);
	CHECK_EQ(l.media_dirs, MD_BOXART | MD_PORT_DIRS);
	CHECK_EQ(pp_media_index_build((const char *const[]){ dir }, 1, &l, &ix), 0);
	CHECK_STR(art_of(&ix, &l, "Celeste.sh"), "celeste/cover.png");
	CHECK_STR(art_of(&ix, &l, "Half-Life.sh"), "Half-Life/cover.png");
	CHECK_STR(art_of(&ix, &l, "Blue Shift.sh"), "Half-Life/cover.blueshift.png");
	CHECK_STR(art_of(&ix, &l, "Gta.sh"), "gta/cover.b.png");
	CHECK_STR(art_of(&ix, &l, "Neverball.sh"), "neverball/screenshot.jpg");
	CHECK_STR(art_of(&ix, &l, "Neverputt.sh"), "neverball/screenshot.jpg");
	CHECK_STR(art_of(&ix, &l, "Plain.sh"), "plain/screenshot.jpg");
	CHECK_STR(art_of(&ix, &l, "Named Shot.sh"), "named/shots/named.screenshot.jpg");
	CHECK_STR(art_of(&ix, &l, "PortMaster.sh"), "PortMaster/screenshot.png");
	CHECK_STR(art_of(&ix, &l, "Broken.sh"), "broken/cover.png");
	CHECK_STR(art_of(&ix, &l, "Mine.sh"), "boxart/Mine.png");
	CHECK_STR(art_of(&ix, &l, "Lonely.sh"), "");
	CHECK_STR(art_of(&ix, &l, "Escape.sh"), "");
	CHECK_STR(art_of(&ix, &l, "Escape2.sh"), "");
	CHECK_STR(art_of(&ix, &l, "Big.sh"), "");
	CHECK_STR(art_of(&ix, &l, "Odd Case.sh"), "oddcase/screenshot.png");
	CHECK_STR(art_of(&ix, &l, "Dir Cover.sh"), "dircover/screenshot.jpg");
	CHECK_EQ(ix.n_art, 13);
	CHECK_EQ(ix.n_video, 0);
	pp_media_index_free(&ix);
	pp_listing_free(&l);

	/* Only the scripts without a picture are looked for, and nothing is read when none is left. */
	CHECK_EQ(pp_list_dir(dir, g_ports_exts, &l, NULL, NULL), 0);
	uint32_t *have = calloc(l.count, sizeof *have);
	for (size_t i = 0; i < l.count; i++) have[i] = 1;
	CHECK_EQ(pp_port_art_find(dir, &l, have, NULL, NULL), 0); /* found is never called */
	free(have);
	pp_listing_free(&l);

	/* A Ports folder with no port folder, or a list that is not Ports: no MD_PORT_DIRS, the list as before. */
	puts_("Roms/PORTS2/Game.sh", "x");
	puts_("Roms/PORTS2/boxart/Game.png", "p");
	puts_("Roms/PORTS2/.hidden/port.json", "{}");
	snprintf(dir, sizeof dir, "%s/Roms/PORTS2", g_dir);
	CHECK_EQ(pp_list_dir(dir, g_ports_exts, &l, NULL, NULL), 0);
	CHECK_EQ(l.media_dirs, MD_BOXART);
	pp_listing_free(&l);
	static const char *const sh_only[] = { "sh", NULL };
	snprintf(dir, sizeof dir, "%s/Roms/PORTS", g_dir);
	CHECK_EQ(pp_list_dir(dir, sh_only, &l, NULL, NULL), 0);
	CHECK_EQ(l.media_dirs & MD_PORT_DIRS, 0);
	pp_listing_free(&l);
}
