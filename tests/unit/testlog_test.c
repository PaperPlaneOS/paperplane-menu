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

/* The lines kept for the card (log.c): up to 256 KiB on a plain boot, later lines left out; on a test boot the room
 * grows (pp_log_test_room), so a long test's lines all reach the card, written in parts. */
void test_log_test_room(void)
{
	char dir[300], path[400];
	snprintf(g_dir, sizeof g_dir, "/tmp/pp-unit-logroom-%d", (int)getpid());
	snprintf(dir, sizeof dir, "%s/PaperPlane/logs", g_dir);
	mkdir(g_dir, 0755);
	puts_("PaperPlane/logs/boot_count.txt", "6\n");
	fflush(stdout);
	const int out = dup(1), null = open("/dev/null", O_WRONLY);
	dup2(null, 1); /* each line also goes to stdout */
	close(null);
	char pad[200];
	memset(pad, 'x', sizeof pad - 1);
	pad[sizeof pad - 1] = 0;
	pp_log_test_room(0);
	for (int i = 0; i < 2000; i++) pp_log_event("room_plain", "i=%d %s", i, pad); /* about 420 KiB */
	CHECK_EQ(pp_log_flush_to_card(g_dir), 0);
	pp_log_test_room(1);
	for (int i = 0; i < 10000; i++) pp_log_event("room_test", "i=%d %s", i, pad); /* about 2.1 MiB */
	pp_log_event("room_test_last", "seen=1");
	CHECK_EQ(pp_log_flush_to_card(g_dir), 0);
	pp_log_test_room(0);
	fflush(stdout);
	dup2(out, 1);
	close(out);
	path[0] = 0; /* the log's number may be taken already, by an earlier test */
	DIR *d = opendir(dir);
	for (struct dirent *de; d && (de = readdir(d));)
		if (!strncmp(de->d_name, "boot-", 5)) snprintf(path, sizeof path, "%s/%s", dir, de->d_name);
	if (d) closedir(d);
	FILE *f = path[0] ? fopen(path, "r") : NULL;
	CHECK(f != NULL);
	if (!f) return;
	char line[512];
	long bytes = 0;
	int plain = 0, test = 0, test_last = 0;
	while (fgets(line, sizeof line, f)) {
		bytes += (long)strlen(line);
		plain += strstr(line, " room_plain ") != NULL;
		test += strstr(line, " room_test ") != NULL;
		test_last += strstr(line, " room_test_last ") != NULL;
	}
	fclose(f);
	unlink(path);
	snprintf(path, sizeof path, "%s/boot_count.txt", dir);
	unlink(path);
	rmdir(dir);
	snprintf(path, sizeof path, "%s/PaperPlane", g_dir);
	rmdir(path);
	rmdir(g_dir);
	CHECK(plain > 0 && plain < 2000); /* a plain boot: 256 KiB, then no line that does not fit */
	CHECK_EQ(test, 10000); /* a test boot: every line */
	CHECK_EQ(test_last, 1);
	CHECK(bytes > 2 * 1024 * 1024);
}
