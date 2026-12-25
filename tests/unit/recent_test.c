/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: Recent games' list. */
#include "recent.h"
#include "settings.h"
#include "unit.h"

static struct pp_recent g_l, g_m;

static void entry(struct pp_recent_entry *e, int i, int with_state)
{
	memset(e, 0, sizeof *e);
	snprintf(e->rom, sizeof e->rom, "/mnt/games/Roms/GBA/Game %02d = (USA).gba", i);
	snprintf(e->system, sizeof e->system, "GBA");
	if (with_state) snprintf(e->state, sizeof e->state, "/mnt/games/States/Game %02d = (USA).state.auto", i);
	pp_recent_frame_name(e->rom, e->card, e->frame, sizeof e->frame);
	e->played_at = 1794571200 + i;
}

/* The setting, the file's format, add, remove and the limit (src/features/recent.h). */
void test_recent(void)
{
	static char buf[PP_RECENT_MAX * 8700 + 64];
	struct pp_settings s, t;
	char v[64];
	pp_settings_defaults(&s);
	CHECK_EQ(s.game_switcher, 1); /* On by default */
	parse(&s, "volume=3\nresume_game=off\n"); /* a file from before: On */
	CHECK_EQ(s.game_switcher, 1);
	parse(&s, "game_switcher=off\n");
	CHECK_EQ(s.game_switcher, 0);
	parse(&s, "game_switcher=sometimes\n");
	CHECK_EQ(s.game_switcher, 0);
	int n = pp_settings_format(&s, buf, sizeof buf);
	CHECK(n > 0 && strstr(buf, "\nresume_game=off\ngame_switcher=off\n"));
	pp_settings_defaults(&t);
	pp_settings_parse(&t, buf, (size_t)n);
	CHECK(!memcmp(&s, &t, sizeof s));
	CHECK_STR(pp_setting_label(SET_GAME_SWITCHER), "Recent games");
	CHECK_EQ(SET_GAME_SWITCHER, SET_RESUME_GAME + 1); /* the row after "Resume game" */
	pp_setting_value(&s, SET_GAME_SWITCHER, v, sizeof v); CHECK_STR(v, "Off");
	CHECK(pp_setting_step(&s, SET_GAME_SWITCHER, 1)); CHECK_EQ(s.game_switcher, 1);
	pp_setting_value(&s, SET_GAME_SWITCHER, v, sizeof v); CHECK_STR(v, "On");
	CHECK(pp_setting_step(&s, SET_GAME_SWITCHER, -1)); CHECK_EQ(s.game_switcher, 0);

	/* The frame's name: one per game, a plain name. */
	char f1[40], f2[40];
	pp_recent_frame_name("/mnt/games/Roms/GBA/a.gba", 0, f1, sizeof f1);
	pp_recent_frame_name("/mnt/games/Roms/GBA/b.gba", 0, f2, sizeof f2);
	CHECK(strcmp(f1, f2) != 0);
	CHECK_EQ(strlen(f1), 23);
	CHECK(!strchr(f1, '/') && strstr(f1, ".screen") == f1 + 16);

	/* A round trip, with and without a state and a frame. */
	memset(&g_l, 0, sizeof g_l);
	entry(&g_l.e[0], 1, 1);
	entry(&g_l.e[1], 2, 0);
	g_l.e[1].frame[0] = 0;
	g_l.n = 2;
	n = pp_recent_format(&g_l, buf, sizeof buf);
	char want[2000];
	snprintf(want, sizeof want, "version=1\ngame=/mnt/games/Roms/GBA/Game 01 = (USA).gba\nsystem=GBA\n"
	         "state=/mnt/games/States/Game 01 = (USA).state.auto\nframe=%s\nplayed_at=1794571201\n"
	         "game=/mnt/games/Roms/GBA/Game 02 = (USA).gba\nsystem=GBA\nstate=none\nframe=none\nplayed_at=1794571202\n",
	         g_l.e[0].frame);
	CHECK_STR(buf, want);
	CHECK_EQ(pp_recent_parse(&g_m, buf, (size_t)n), 0);
	CHECK_EQ(g_m.n, 2);
	for (int i = 0; i < 2; i++) {
		CHECK_STR(g_m.e[i].rom, g_l.e[i].rom); CHECK_STR(g_m.e[i].system, g_l.e[i].system);
		CHECK_STR(g_m.e[i].state, g_l.e[i].state); CHECK_STR(g_m.e[i].frame, g_l.e[i].frame);
		CHECK_EQ(g_m.e[i].played_at, g_l.e[i].played_at);
	}
	/* A core without states: its line, read back; any other value: the entry left out. */
	g_l.e[1].no_states = 1;
	CHECK(pp_recent_format(&g_l, buf, sizeof buf) > 0);
	CHECK(strstr(buf, "state=none\nframe=none\nstates=no\nplayed_at=1794571202\n") != NULL);
	CHECK_EQ(pp_recent_parse(&g_m, buf, strlen(buf)), 0);
	CHECK_EQ(g_m.e[0].no_states, 0);
	CHECK_EQ(g_m.e[1].no_states, 1);
	g_l.e[1].no_states = 0;
	snprintf(buf, sizeof buf, "version=1\ngame=/r/a\nsystem=GBA\nstate=none\nframe=none\nstates=yes\nplayed_at=1\n");
	CHECK_EQ(pp_recent_parse(&g_m, buf, strlen(buf)), 0);
	CHECK_EQ(g_m.n, 0);
	/* A state standalone PPSSPP wrote: its line after the frame's, read back; any other value: the entry left out. */
	g_l.e[1].standalone = 1;
	n = pp_recent_format(&g_l, buf, sizeof buf);
	CHECK(strstr(buf, "state=none\nframe=none\nemulator=standalone\nplayed_at=1794571202\n") != NULL);
	CHECK_EQ(pp_recent_parse(&g_m, buf, (size_t)n), 0);
	CHECK_EQ(g_m.n, 2);
	CHECK_EQ(g_m.e[0].standalone, 0);
	CHECK_EQ(g_m.e[1].standalone, 1);
	g_l.e[1].standalone = 0;
	snprintf(want, sizeof want, "version=1\ngame=/r/a\nsystem=PSP\nstate=/s/a\nframe=none\nemulator=other\nplayed_at=1\n"
	         "game=/r/b\nsystem=PSP\nstate=/s/b\nframe=none\nemulator=standalone\nemulator=standalone\nplayed_at=1\n"
	         "game=/r/c\nsystem=PSP\nstate=/s/c\nframe=none\nplayed_at=1\nemulator=standalone\n");
	CHECK_EQ(pp_recent_parse(&g_m, want, strlen(want)), 0);
	CHECK_EQ(g_m.n, 1);
	CHECK_STR(g_m.e[0].rom, "/r/c");
	CHECK_EQ(g_m.e[0].standalone, 1);
	/* The name the lists show, where it is not the file's: its line, read back. */
	snprintf(g_l.e[1].title, sizeof g_l.e[1].title, "Star = 2");
	n = pp_recent_format(&g_l, buf, sizeof buf);
	CHECK(strstr(buf, "state=none\nframe=none\ntitle=Star = 2\nplayed_at=1794571202\n") != NULL);
	CHECK_EQ(pp_recent_parse(&g_m, buf, (size_t)n), 0);
	CHECK_EQ(g_m.n, 2);
	CHECK_STR(g_m.e[0].title, "");
	CHECK_STR(g_m.e[1].title, "Star = 2");
	g_l.e[1].card = PP_GC_KEY(0x1234ABCD); /* and with a card's line */
	n = pp_recent_format(&g_l, buf, sizeof buf);
	CHECK(strstr(buf, "\ntitle=Star = 2\ncard=1234ABCD\nplayed_at=1794571202\n") != NULL);
	CHECK_EQ(pp_recent_parse(&g_m, buf, (size_t)n), 0);
	CHECK_EQ(g_m.n, 2);
	CHECK_STR(g_m.e[1].title, "Star = 2");
	CHECK(g_m.e[1].card == PP_GC_KEY(0x1234ABCD));
	g_l.e[1].card = 0;
	g_l.e[1].title[0] = 0;
	/* The note of the game's saves with its state (save_note.h): its lines, read back; a damaged one leaves the entry. */
	g_l.e[0].note.known = 1;
	g_l.e[0].note.state_size = 16;
	g_l.e[0].note.state_mtime = 1794571200;
	g_l.e[0].note.n = 2;
	g_l.e[0].note.it[0] = (struct pp_sn_item){ .name = 0xab, .size = 8, .mtime = 1794571201, .hash = 0xcd };
	g_l.e[0].note.it[1] = (struct pp_sn_item){ .name = 0xac, .size = 9, .mtime = 1794571202 };
	n = pp_recent_format(&g_l, buf, sizeof buf);
	CHECK(strstr(buf, "\nstate_file=16 1794571200\nsave=00000000000000ab 8 1794571201 00000000000000cd\n"
	                  "save=00000000000000ac 9 1794571202 0000000000000000\nplayed_at=1794571201\n") != NULL);
	CHECK_EQ(pp_recent_parse(&g_m, buf, (size_t)n), 0);
	CHECK_EQ(g_m.n, 2);
	CHECK_EQ(memcmp(&g_m.e[0].note, &g_l.e[0].note, sizeof g_l.e[0].note), 0);
	CHECK_EQ(g_m.e[1].note.known, 0);
	snprintf(want, sizeof want, "version=1\ngame=/r/a\nsystem=GBA\nstate=/s/a\nframe=none\nstate_file=x\nplayed_at=1\n");
	CHECK_EQ(pp_recent_parse(&g_m, want, strlen(want)), 0);
	CHECK_EQ(g_m.n, 1);
	CHECK(g_m.e[0].note.known != 1);
	memset(&g_l.e[0].note, 0, sizeof g_l.e[0].note);
	/* CRLF lines, an unknown key, keys in another order, blank lines: the same. */
	snprintf(want, sizeof want, "version=1\r\n\r\ngame=/r/a.gba\r\nlater=1\r\nplayed_at=5\r\nframe=none\r\nsystem=GBA\r\nstate=none\r\n");
	CHECK_EQ(pp_recent_parse(&g_m, want, strlen(want)), 0);
	CHECK_EQ(g_m.n, 1);
	CHECK_STR(g_m.e[0].rom, "/r/a.gba");
	CHECK_EQ(g_m.e[0].played_at, 5);
	/* The empty list. */
	CHECK_EQ(pp_recent_parse(&g_m, "version=1\n", 10), 0);
	CHECK_EQ(g_m.n, 0);
	/* Damaged: no version, a later version, a version after a game, a line without "=", a NUL: refused, empty. */
	static const char *const bad[] = { "game=/r/a.gba\nsystem=GBA\nstate=none\nframe=none\nplayed_at=1\n", "version=2\n",
	                                   "version=1\nversion=1\n", "version=1\nnonsense\n" };
	for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
		CHECK_EQ(pp_recent_parse(&g_m, bad[i], strlen(bad[i])), -1);
		CHECK_EQ(g_m.n, 0);
	}
	CHECK_EQ(pp_recent_parse(&g_m, "version=1\ngame=/r/a\0b\n", 22), -1);
	/* An entry with a key missing, twice, or a bad value is left out; the good ones stay. */
	snprintf(want, sizeof want, "version=1\n"
	         "game=/r/1\nsystem=GBA\nstate=none\nframe=none\n"                          /* no played_at */
	         "game=/r/2\nsystem=GBA\nstate=none\nframe=none\nplayed_at=1\nplayed_at=2\n" /* twice */
	         "game=r/3\nsystem=GBA\nstate=none\nframe=none\nplayed_at=1\n"              /* not a path */
	         "game=/r/4\nsystem=GBA\nstate=States/x\nframe=none\nplayed_at=1\n"         /* not a path */
	         "game=/r/5\nsystem=GBA\nstate=none\nframe=../x\nplayed_at=1\n"             /* not a name */
	         "game=/r/6\nsystem=GBA\nstate=none\nframe=none\nplayed_at=x\n"             /* not a number */
	         "game=/r/7\nsystem=GBA\nstate=none\nframe=a.screen\nplayed_at=7\n"          /* good */
	         "game=/r/7\nsystem=GBA\nstate=none\nframe=none\nplayed_at=8\n"             /* the same game again: the first wins */
	         "game=/r/8\nsystem=GBA\nstate=/s/8\nframe=none\nplayed_at=8");              /* good, at the end with no newline */
	CHECK_EQ(pp_recent_parse(&g_m, want, strlen(want)), 0);
	CHECK_EQ(g_m.n, 2);
	CHECK_STR(g_m.e[0].rom, "/r/7");
	CHECK_STR(g_m.e[0].frame, "a.screen");
	CHECK_STR(g_m.e[1].state, "/s/8");
	/* A card pulled mid-write leaves the old file (a .tmp, renamed); a file cut inside a line is refused whole. */
	n = pp_recent_format(&g_l, buf, sizeof buf);
	CHECK_EQ(pp_recent_parse(&g_m, buf, (size_t)n - 30), -1);
	CHECK_EQ(g_m.n, 0);

	/* Add: newest first, the same game moves to the front, at most PP_RECENT_MAX, the oldest pushed out. */
	struct pp_recent_entry e, out;
	memset(&g_l, 0, sizeof g_l);
	for (int i = 1; i <= PP_RECENT_MAX; i++) {
		entry(&e, i, 1);
		CHECK_EQ(pp_recent_add(&g_l, &e, &out), 0);
	}
	CHECK_EQ(g_l.n, PP_RECENT_MAX);
	CHECK_EQ(g_l.e[0].played_at, 1794571200 + PP_RECENT_MAX);
	entry(&e, 5, 0); /* played again, now with no state */
	CHECK_EQ(pp_recent_add(&g_l, &e, &out), 0);
	CHECK_EQ(g_l.n, PP_RECENT_MAX);
	CHECK_STR(g_l.e[0].rom, e.rom);
	CHECK_STR(g_l.e[0].state, "");
	CHECK_EQ(pp_recent_find(&g_l, e.rom, 0), 0);
	entry(&e, 21, 1); /* a 21st game: the oldest (game 1) goes */
	CHECK_EQ(pp_recent_add(&g_l, &e, &out), 1);
	CHECK_EQ(g_l.n, PP_RECENT_MAX);
	entry(&e, 1, 1);
	CHECK_STR(out.rom, e.rom);
	CHECK_STR(out.frame, e.frame);
	CHECK_EQ(pp_recent_find(&g_l, e.rom, 0), -1);
	/* Remove: the rest keep their order. */
	entry(&e, 21, 1);
	CHECK_EQ(pp_recent_find(&g_l, e.rom, 0), 0);
	CHECK_EQ(pp_recent_remove(&g_l, 0), 0);
	CHECK_EQ(g_l.n, PP_RECENT_MAX - 1);
	entry(&e, 5, 1);
	CHECK_STR(g_l.e[0].rom, e.rom);
	CHECK_EQ(pp_recent_remove(&g_l, PP_RECENT_MAX - 1), -1);
	CHECK_EQ(pp_recent_remove(&g_l, -1), -1);
	/* The same path on two cards is two games, each with its own frame; no card= line is the system card's. */
	memset(&g_l, 0, sizeof g_l);
	entry(&e, 1, 1);
	pp_recent_add(&g_l, &e, &out);
	e.card = PP_GC_KEY(0x1234ABCD);
	pp_recent_frame_name(e.rom, e.card, e.frame, sizeof e.frame);
	CHECK(strcmp(e.frame, g_l.e[0].frame) != 0);
	pp_recent_add(&g_l, &e, &out);
	CHECK_EQ(g_l.n, 2);
	n = pp_recent_format(&g_l, buf, sizeof buf);
	CHECK(strstr(buf, "\ncard=1234ABCD\nplayed_at=") && !strstr(strstr(buf, "card=") + 1, "card="));
	CHECK_EQ(pp_recent_parse(&g_m, buf, (size_t)n), 0);
	CHECK_EQ(pp_recent_find(&g_m, e.rom, 0), 1);
	CHECK_EQ(pp_recent_find(&g_m, e.rom, e.card), 0);
	CHECK_EQ(pp_recent_find(&g_m, e.rom, PP_GC_KEY(0)), -1);
	n = snprintf(buf, sizeof buf, "version=1\ngame=/a\nsystem=GBA\nstate=none\nframe=none\ncard=none\nplayed_at=1\n");
	CHECK_EQ(pp_recent_parse(&g_m, buf, (size_t)n), 0);
	CHECK_EQ(g_m.n, 0); /* a bad key: never taken for the system card's */
	/* A file of more than PP_RECENT_MAX entries: the first PP_RECENT_MAX. */
	memset(&g_l, 0, sizeof g_l);
	for (int i = 1; i <= PP_RECENT_MAX; i++) entry(&g_l.e[i - 1], i, 1);
	g_l.n = PP_RECENT_MAX;
	n = pp_recent_format(&g_l, buf, sizeof buf);
	entry(&e, 99, 1);
	n += snprintf(buf + n, sizeof buf - (size_t)n, "game=%s\nsystem=GBA\nstate=none\nframe=none\nplayed_at=1\n", e.rom);
	CHECK_EQ(pp_recent_parse(&g_m, buf, (size_t)n), 0);
	CHECK_EQ(g_m.n, PP_RECENT_MAX);
	CHECK_EQ(pp_recent_find(&g_m, e.rom, 0), -1);

	/* On the card: missing is empty, played adds and saves, the frame of a game pushed out goes, forget takes one out
	 * and its frame, never its state. */
	char root[] = "/tmp/pp-unit-recent.XXXXXX", path[700];
	if (!mkdtemp(root)) { CHECK(0); return; }
	snprintf(path, sizeof path, "%s/PaperPlane", root);
	mkdir(path, 0755);
	CHECK_EQ(pp_recent_load(root, &g_m), 0);
	CHECK_EQ(g_m.n, 0);
	for (int i = 1; i <= PP_RECENT_MAX + 1; i++) {
		entry(&e, i, 1);
		snprintf(path, sizeof path, "%s/" PP_RECENT_DIR "/%s", root, e.frame);
		if (i > 1) { FILE *f = fopen(path, "w"); if (f) fclose(f); }
		CHECK_EQ(pp_recent_played(root, &e), 0);
		if (i == 1) { FILE *f = fopen(path, "w"); if (f) fclose(f); }
	}
	CHECK_EQ(pp_recent_load(root, &g_m), 0);
	CHECK_EQ(g_m.n, PP_RECENT_MAX);
	CHECK_EQ(g_m.e[0].played_at, 1794571200 + PP_RECENT_MAX + 1);
	entry(&e, 1, 1);
	snprintf(path, sizeof path, "%s/" PP_RECENT_DIR "/%s", root, e.frame);
	CHECK(access(path, F_OK) != 0); /* game 1 pushed out: its frame gone */
	entry(&e, 2, 1);
	snprintf(path, sizeof path, "%s/" PP_RECENT_DIR "/%s", root, e.frame);
	CHECK(access(path, F_OK) == 0);
	CHECK_EQ(pp_recent_forget(root, e.rom, 0), 0);
	CHECK(access(path, F_OK) != 0);
	CHECK_EQ(pp_recent_load(root, &g_m), 0);
	CHECK_EQ(g_m.n, PP_RECENT_MAX - 1);
	CHECK_EQ(pp_recent_find(&g_m, e.rom, 0), -1);
	CHECK_EQ(pp_recent_forget(root, "/not/in/it", 0), 0);
	snprintf(path, sizeof path, "%s/" PP_RECENT_LIST ".tmp", root);
	CHECK(access(path, F_OK) != 0); /* no .tmp left */
	/* A damaged file: an empty list, and the next game's exit starts it again. */
	snprintf(path, sizeof path, "%s/" PP_RECENT_LIST, root);
	FILE *f = fopen(path, "w");
	if (f) { fputs("version=9\n", f); fclose(f); }
	CHECK_EQ(pp_recent_load(root, &g_m), -1);
	CHECK_EQ(g_m.n, 0);
	entry(&e, 3, 0);
	CHECK_EQ(pp_recent_played(root, &e), 0);
	CHECK_EQ(pp_recent_load(root, &g_m), 0);
	CHECK_EQ(g_m.n, 1);
	snprintf(path, sizeof path, "rm -rf '%s'", root);
	if (system(path) != 0) fprintf(stderr, "cleanup failed\n");
}
