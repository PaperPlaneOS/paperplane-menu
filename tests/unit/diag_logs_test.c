/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: diag_logs. */
#include <errno.h>

#include "diag_logs.h"
#include "pp.h"
#include "testlog.h"
#include "unit.h"

static int in_dir(const char *rel)
{
	char path[512];
	snprintf(path, sizeof path, "%s/%s", g_dir, rel);
	return access(path, F_OK) == 0;
}

static long file_size(const char *rel)
{
	char path[512];
	struct stat st;
	snprintf(path, sizeof path, "%s/%s", g_dir, rel);
	return stat(path, &st) == 0 ? (long)st.st_size : -1;
}

static void read_rel(const char *rel, char *out, size_t len)
{
	char path[512];
	snprintf(path, sizeof path, "%s/%s", g_dir, rel);
	out[0] = 0;
	FILE *f = fopen(path, "rb");
	if (!f) return;
	size_t n = fread(out, 1, len - 1, f);
	out[n] = 0;
	fclose(f);
}

/* Settings > Diagnostic logs: the run file PaperPlane's logger reads (the menu log's number), never on a test boot;
 * each game's emulator log, its tail, the newest 10 kept; nothing at all while off. */
void test_diag_logs(void)
{
	char games[300], run[300], logs[320], text[64], name[64];
	snprintf(g_dir, sizeof g_dir, "/tmp/pp-unit-diag-%d", (int)getpid());
	mkdir(g_dir, 0755);
	snprintf(games, sizeof games, "%s/games", g_dir);
	snprintf(run, sizeof run, "%s/run", g_dir);
	snprintf(logs, sizeof logs, "%s/PaperPlane/logs", games);
	puts_("games/PaperPlane/logs/boot_count.txt", "41\n");
	puts_("run/.keep", "");
	puts_("run/retroarch.log", "[INFO] core loaded\n");
	setenv("PAPERPLANE_RUN", run, 1);
	setenv("PAPERPLANE_LIB", g_dir, 1); /* no logger.sh here: the wake fails (ENOENT) and nothing else changes */

	/* Off: nothing written, nothing kept after a game. */
	CHECK_EQ(pp_diag_on(), 0);
	pp_diag_apply(games, 0, 0);
	CHECK(!in_dir("run/diag"));
	pp_diag_game_log(games, "/nonexistent", "retroarch");
	pp_diag_game_log(games, run, "retroarch");
	CHECK(!in_dir("games/PaperPlane/logs/retroarch-00042-1.txt"));
	CHECK_EQ(pp_diag_prune_games(logs, 10), 0);

	/* A test boot: the setting does nothing (a test boot keeps its own logs). */
	pp_testlog = 1;
	pp_diag_apply(games, 1, 0);
	CHECK_EQ(pp_diag_on(), 0);
	CHECK(!in_dir("run/diag"));
	pp_testlog = 0;

	/* On: the menu log's number, whole, and no temporary file left. */
	pp_diag_apply(games, 1, 0);
	CHECK_EQ(pp_diag_on(), 1);
	read_rel("run/diag", text, sizeof text);
	CHECK_STR(text, "42\n");
	CHECK(!in_dir("run/diag.tmp"));
	read_rel("games/PaperPlane/logs/boot_count.txt", text, sizeof text);
	CHECK_STR(text, "42\n"); /* the log's own number, taken now, the same its first flush uses */
	pp_diag_apply(games, 1, 1); /* on again: nothing changes */
	read_rel("run/diag", text, sizeof text);
	CHECK_STR(text, "42\n");

	/* A game: its log kept by boot and game; a long one, its last PP_DIAG_GAME_LOG_MAX bytes. */
	char path[400];
	snprintf(path, sizeof path, "%s/retroarch.log", run);
	pp_diag_game_log(games, path, "retroarch");
	read_rel("games/PaperPlane/logs/retroarch-00042-1.txt", text, sizeof text);
	CHECK_STR(text, "[INFO] core loaded\n");
	CHECK(!in_dir("games/PaperPlane/logs/retroarch-00042-1.txt.tmp"));
	{
		size_t big = PP_DIAG_GAME_LOG_MAX + 1000;
		char *b = malloc(big);
		memset(b, 'a', 1000);
		memset(b + 1000, 'z', big - 1000);
		put("games/PaperPlane/logs/ppsspp.txt", b, big);
		free(b);
	}
	snprintf(path, sizeof path, "%s/ppsspp.txt", logs);
	pp_diag_game_log(games, path, "ppsspp");
	CHECK_EQ(file_size("games/PaperPlane/logs/ppsspp-00042-2.txt"), PP_DIAG_GAME_LOG_MAX);
	read_rel("games/PaperPlane/logs/ppsspp-00042-2.txt", text, 2);
	CHECK_STR(text, "z");

	/* The rotation: the newest 10 by boot then game; other names are never touched. */
	for (int i = 1; i <= 12; i++) {
		snprintf(name, sizeof name, "games/PaperPlane/logs/retroarch-00040-%d.txt", i);
		puts_(name, "old\n");
	}
	puts_("games/PaperPlane/logs/ppsspp-00041-1.txt", "old\n");
	static const char *const others[] = { "games/PaperPlane/logs/retroarch-last.txt",
		"games/PaperPlane/logs/retroarch-crash-0.txt", "games/PaperPlane/logs/boot-00040.txt",
		"games/PaperPlane/logs/system-00040.txt", "games/PaperPlane/logs/ppsspp.txt", "games/PaperPlane/logs/ppsspp.1.txt",
		"games/PaperPlane/logs/retroarch-00040-1.txt.tmp", "games/PaperPlane/logs/retroarch-x-1.txt",
		"games/PaperPlane/logs/retroarch-00040-1.log", "games/PaperPlane/logs/mame-00040-1.txt",
		"games/PaperPlane/logs/retroarch-1234567890-1.txt", NULL };
	for (int i = 0; others[i]; i++) if (!in_dir(others[i])) puts_(others[i], "keep\n");
	/* 12 + 1 old and the two above: 15, 5 go, the oldest (boot 40's games 1-5); 1234567890 is no boot number. */
	CHECK_EQ(pp_diag_prune_games(logs, 10), 5);
	CHECK(!in_dir("games/PaperPlane/logs/retroarch-00040-5.txt"));
	CHECK(in_dir("games/PaperPlane/logs/retroarch-00040-6.txt"));
	CHECK(in_dir("games/PaperPlane/logs/retroarch-00040-12.txt")); /* 12 after 6: by number, not by name */
	CHECK(in_dir("games/PaperPlane/logs/ppsspp-00041-1.txt"));
	CHECK(in_dir("games/PaperPlane/logs/ppsspp-00042-2.txt"));
	for (int i = 0; others[i]; i++) CHECK(in_dir(others[i]));
	CHECK_EQ(pp_diag_prune_games(logs, 10), 0);
	/* After a game the rotation runs by itself: 11 then, the oldest goes. */
	snprintf(path, sizeof path, "%s/retroarch.log", run);
	pp_diag_game_log(games, path, "retroarch");
	CHECK(in_dir("games/PaperPlane/logs/retroarch-00042-3.txt"));
	CHECK(!in_dir("games/PaperPlane/logs/retroarch-00040-6.txt"));
	CHECK_EQ(pp_diag_prune_games("/nonexistent/folder", 10), -1);

	/* A port's log: kept as ports/<name>-<boot>-<game>.txt (a name may hold '-' and digits); the newest 10 copies of
	 * every port kept by boot then game, the ports' own logs and other names never touched. */
	puts_("games/PaperPlane/logs/ports/Wesnoth-2.txt", "port ran\n");
	pp_diag_port_log(games, "Wesnoth-2");
	read_rel("games/PaperPlane/logs/ports/Wesnoth-2-00042-4.txt", text, sizeof text);
	CHECK_STR(text, "port ran\n");
	for (int i = 1; i <= 11; i++) {
		snprintf(name, sizeof name, "games/PaperPlane/logs/ports/Doom-00040-%d.txt", i);
		puts_(name, "old\n");
	}
	static const char *const port_others[] = { "games/PaperPlane/logs/ports/Doom.txt",
		"games/PaperPlane/logs/ports/a-1.txt", "games/PaperPlane/logs/ports/-00040-1.txt",
		"games/PaperPlane/logs/ports/Doom-00040-1.txt.tmp", NULL };
	for (int i = 0; port_others[i]; i++) puts_(port_others[i], "keep\n");
	snprintf(path, sizeof path, "%s/ports", logs);
	CHECK_EQ(pp_diag_prune_ports(path, 10), 2);
	CHECK(!in_dir("games/PaperPlane/logs/ports/Doom-00040-2.txt"));
	CHECK(in_dir("games/PaperPlane/logs/ports/Doom-00040-3.txt"));
	CHECK(in_dir("games/PaperPlane/logs/ports/Doom-00040-11.txt"));
	CHECK(in_dir("games/PaperPlane/logs/ports/Wesnoth-2-00042-4.txt"));
	CHECK(in_dir("games/PaperPlane/logs/ports/Wesnoth-2.txt"));
	for (int i = 0; port_others[i]; i++) CHECK(in_dir(port_others[i]));
	CHECK_EQ(pp_diag_prune_ports("/nonexistent/folder", 10), -1);
	snprintf(path, sizeof path, "%s/retroarch.log", run);

	/* Off: the run file goes, and games are no longer kept. */
	pp_diag_apply(games, 0, 0);
	CHECK_EQ(pp_diag_on(), 0);
	CHECK(!in_dir("run/diag"));
	pp_diag_game_log(games, path, "retroarch");
	CHECK(!in_dir("games/PaperPlane/logs/retroarch-00042-5.txt"));
	pp_diag_port_log(games, "Wesnoth-2");
	CHECK(!in_dir("games/PaperPlane/logs/ports/Wesnoth-2-00042-5.txt"));
	unsetenv("PAPERPLANE_RUN");
	unsetenv("PAPERPLANE_LIB");
}
