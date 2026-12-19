/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: testlog. */
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "pp.h"
#include "testlog.h"
#include "unit.h"

/* A test boot (src/core/testlog.h): the last pp_testlog= word decides, on only for exactly pp_testlog=1, as
 * PaperPlane's testlog_on. */
void test_testlog(void)
{
	static const struct { const char *line; int on; } cases[] = {
		{ "root=/dev/mmcblk0p2 ro frontend=paperplane pp_testlog=1 quiet", 1 },
		{ "root=/dev/mmcblk0p2 pp_testlog=1\n", 1 },
		{ "a\tpp_testlog=1\tb", 1 },
		{ "pp_testlog=0 pp_testlog=1", 1 },
		{ "pp_testlog=1 pp_testlog=0", 0 },
		{ "pp_testlog=1 pp_testlog=", 0 },
		{ "pp_testlog=10", 0 },
		{ "pp_testlog=", 0 },
		{ "pp_testlog", 0 },
		{ "xpp_testlog=1", 0 },
		{ "pp_testlog=yes", 0 },
		{ "pp_hwtest=1", 0 },
		{ "", 0 },
	};
	for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) CHECK(pp_testlog_parse(cases[i].line) == cases[i].on);
	CHECK(pp_cmdline_is_1("pp_hwtest=0 pp_hwtest=1", "pp_hwtest=") == 1);
	CHECK(pp_testlog == 0); /* nothing read before pp_testlog_init */
}

/* A log test's folder for GAMES (g_dir) with PaperPlane/logs/boot_count.txt, and stdout to /dev/null (each line also
 * goes there): the saved stdout, for log_end. */
static int log_begin(const char *name)
{
	snprintf(g_dir, sizeof g_dir, "/tmp/pp-unit-%s-%d", name, (int)getpid());
	mkdir(g_dir, 0755);
	puts_("PaperPlane/logs/boot_count.txt", "6\n");
	fflush(stdout);
	const int out = dup(1), null = open("/dev/null", O_WRONLY);
	dup2(null, 1);
	close(null);
	return out;
}

/* stdout back; then the menu log's file in g_dir's PaperPlane/logs (its number may be taken already, by an earlier
 * test): for each of n words, the lines holding it; its bytes, -1 without the file. The folder is removed. */
static long log_end(int out, const char *const *words, int *counts, int n)
{
	char dir[300], path[400], line[512];
	fflush(stdout);
	dup2(out, 1);
	close(out);
	snprintf(dir, sizeof dir, "%s/PaperPlane/logs", g_dir);
	path[0] = 0;
	DIR *d = opendir(dir);
	for (struct dirent *de; d && (de = readdir(d));)
		if (!strncmp(de->d_name, "boot-", 5)) snprintf(path, sizeof path, "%s/%s", dir, de->d_name);
	if (d) closedir(d);
	FILE *f = path[0] ? fopen(path, "r") : NULL;
	long bytes = f ? 0 : -1;
	for (int i = 0; i < n; i++) counts[i] = 0;
	while (f && fgets(line, sizeof line, f)) {
		bytes += (long)strlen(line);
		for (int i = 0; i < n; i++) counts[i] += strstr(line, words[i]) != NULL;
	}
	if (f) fclose(f);
	if (path[0]) unlink(path);
	snprintf(path, sizeof path, "%s/boot_count.txt", dir);
	unlink(path);
	rmdir(dir);
	snprintf(path, sizeof path, "%s/PaperPlane", g_dir);
	rmdir(path);
	rmdir(g_dir);
	return bytes;
}

/* With Diagnostic logs on, a plain boot (log.c): once its 256 KiB are three quarters full the menu asks for a flush
 * (pp_log_nearly_full), after which what is on the card leaves the memory, so every line reaches the card, and one
 * line log_buffer dropped= says so each time; also when the setting is turned on with the buffer already full and
 * written, so no new line could come for the flush to write. */
void test_log_diag_room(void)
{
	const int out = log_begin("logdiag");
	char pad[200];
	memset(pad, 'x', sizeof pad - 1);
	pad[sizeof pad - 1] = 0;
	pp_log_test_room(0);
	atomic_store(&pp_diag_flag, 0);
	for (int i = 0; i < 1500; i++) pp_log_event("diag_full", "i=%d %s", i, pad); /* about 320 KiB: the rest left out */
	CHECK_EQ(pp_log_flush_to_card(g_dir), 0);
	atomic_store(&pp_diag_flag, 1); /* turned on with the buffer full and all of it on the card */
	CHECK_EQ(pp_log_nearly_full(), 1);
	CHECK_EQ(pp_log_flush_to_card(g_dir), 0);
	CHECK_EQ(pp_log_nearly_full(), 0); /* nothing new to write, and still room made */
	int asked = 0, after = 0;
	for (int i = 0; i < 3000; i++) { /* about 640 KiB */
		pp_log_event("diag_room", "i=%d %s", i, pad);
		if (pp_log_nearly_full()) {
			asked++;
			CHECK_EQ(pp_log_flush_to_card(g_dir), 0);
			after += pp_log_nearly_full();
		}
	}
	pp_log_event("diag_room_last", "seen=1");
	CHECK_EQ(pp_log_flush_to_card(g_dir), 0);
	atomic_store(&pp_diag_flag, 0);
	CHECK_EQ(pp_log_nearly_full(), 0); /* off: never */
	static const char *const words[] = { " diag_room ", " diag_room_last ", " log_buffer dropped=" };
	int c[3];
	CHECK(log_end(out, words, c, 3) > 3000L * 200);
	CHECK(asked >= 2);
	CHECK_EQ(after, 0); /* the flush made room */
	CHECK_EQ(c[0], 3000); /* every line */
	CHECK_EQ(c[1], 1);
	CHECK_EQ(c[2], asked + 1); /* and the one when turned on */
}

/* The lines kept for the card (log.c): up to 256 KiB on a plain boot, later lines left out; on a test boot the room
 * grows (pp_log_test_room), so a long test's lines all reach the card, written in parts, and none leaves the memory
 * for Diagnostic logs (a test boot never has the setting on; the flag is set here to show the test boot decides). */
void test_log_test_room(void)
{
	const int out = log_begin("logroom");
	char pad[200];
	memset(pad, 'x', sizeof pad - 1);
	pad[sizeof pad - 1] = 0;
	pp_log_test_room(0);
	for (int i = 0; i < 2000; i++) pp_log_event("room_plain", "i=%d %s", i, pad); /* about 420 KiB */
	CHECK_EQ(pp_log_flush_to_card(g_dir), 0);
	pp_log_test_room(1);
	atomic_store(&pp_diag_flag, 1);
	int asked = 0;
	for (int i = 0; i < 10000; i++) { /* about 2.1 MiB */
		pp_log_event("room_test", "i=%d %s", i, pad);
		asked += pp_log_nearly_full();
	}
	pp_log_event("room_test_last", "seen=1");
	CHECK_EQ(pp_log_flush_to_card(g_dir), 0);
	atomic_store(&pp_diag_flag, 0);
	pp_log_test_room(0);
	static const char *const words[] = { " room_plain ", " room_test ", " room_test_last ", " log_buffer dropped=" };
	int c[4];
	const long bytes = log_end(out, words, c, 4);
	CHECK(c[0] > 0 && c[0] < 2000); /* a plain boot: 256 KiB, then no line that does not fit */
	CHECK_EQ(c[1], 10000); /* a test boot: every line */
	CHECK_EQ(c[2], 1);
	CHECK(bytes > 2 * 1024 * 1024);
	CHECK_EQ(asked, 0);
	CHECK_EQ(c[3], 0);
}
