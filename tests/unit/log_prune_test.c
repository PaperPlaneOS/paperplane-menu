/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: log_prune. */
#include <errno.h>

#include "log_prune.h"
#include "pp.h"
#include "unit.h"

static int in_dir(const char *rel)
{
	char path[512];
	snprintf(path, sizeof path, "%s/%s", g_dir, rel);
	return access(path, F_OK) == 0;
}

static int count_logs(void)
{
	int n = 0;
	char name[32];
	for (int i = 0; i <= 300; i++) {
		snprintf(name, sizeof name, "logs/boot-%05d.txt", i);
		n += in_dir(name);
	}
	return n;
}

/* The menu's own log rotation (pp_log_prune_dir): newest 100 by number, this boot's kept. */
void test_log_prune(void)
{
	char name[64], dir[300];
	snprintf(g_dir, sizeof g_dir, "/tmp/pp-unit-logs-%d", (int)getpid());
	mkdir(g_dir, 0755);
	snprintf(dir, sizeof dir, "%s/logs", g_dir);
	CHECK_EQ(pp_log_prune_dir(dir, -1, 100, 100), -1); /* no folder yet */
	for (int i = 1; i <= 150; i++) {
		snprintf(name, sizeof name, "logs/boot-%05d.txt", i);
		puts_(name, "x\n");
	}
	/* Not the menu's logs: never touched. */
	static const char *const others[] = { "logs/boot_count.txt", "logs/kernel-after-game.txt",
		"logs/retroarch-last.txt", "logs/retroarch-crash-0.txt", "logs/boot-00003.txt.tmp", "logs/boot-abc.txt",
		"logs/boot-00004.csv", "logs/boot-.txt", "logs/boot-1234567890.txt", NULL };
	for (int i = 0; others[i]; i++) puts_(others[i], "keep\n");

	/* 100 or fewer: nothing to do. */
	CHECK_EQ(pp_log_prune_dir(dir, 150, 150, 100), 0);
	CHECK_EQ(count_logs(), 150);
	/* Bounded: at most max_remove a call, oldest first. */
	CHECK_EQ(pp_log_prune_dir(dir, 150, 100, 20), 20);
	CHECK(!in_dir("logs/boot-00020.txt"));
	CHECK(in_dir("logs/boot-00021.txt"));
	CHECK_EQ(count_logs(), 130);
	/* Then the rest: 51-150 stay. */
	CHECK_EQ(pp_log_prune_dir(dir, 150, 100, 100), 30);
	CHECK_EQ(count_logs(), 100);
	CHECK(!in_dir("logs/boot-00050.txt"));
	CHECK(in_dir("logs/boot-00051.txt"));
	CHECK(in_dir("logs/boot-00150.txt"));
	CHECK_EQ(pp_log_prune_dir(dir, 150, 100, 100), 0);
	for (int i = 0; others[i]; i++) CHECK(in_dir(others[i]));

	/* After a damaged counter the menu starts again at 1: that boot's own file stays. */
	puts_("logs/boot-00001.txt", "x\n");
	CHECK_EQ(pp_log_prune_dir(dir, 1, 100, 100), 1); /* boot-00051 goes, not this boot's 00001 */
	CHECK(in_dir("logs/boot-00001.txt"));
	CHECK(!in_dir("logs/boot-00051.txt"));
	CHECK_EQ(count_logs(), 100);

	/* The same number twice (boot-7.txt and boot-00007.txt) counts once, and both go together. */
	puts_("logs/boot-7.txt", "x\n");
	puts_("logs/boot-00007.txt", "x\n");
	puts_("logs/boot-00200.txt", "x\n");
	CHECK_EQ(pp_log_prune_dir(dir, 200, 100, 100), 3); /* 1 (not this boot's now), and 7 twice */
	CHECK(!in_dir("logs/boot-7.txt"));
	CHECK(!in_dir("logs/boot-00001.txt"));
	CHECK(in_dir("logs/boot-00052.txt"));
	CHECK_EQ(count_logs(), 100);
	for (int i = 0; others[i]; i++) CHECK(in_dir(others[i]));
}

/* pp_rename_synced (pp.h): renames a file over another and a folder, then syncs them; a failed rename is -1 with errno. */
void test_rename_synced(void)
{
	char dir[96], a[160], b[160], sub[160], moved[160], got[16] = "";
	snprintf(dir, sizeof dir, "/tmp/pp-unit-rename-%d", (int)getpid());
	CHECK(mkdir(dir, 0755) == 0);
	snprintf(a, sizeof a, "%s/new.tmp", dir);
	snprintf(b, sizeof b, "%s/settings.txt", dir);
	FILE *f = fopen(a, "w");
	if (f) { fputs("new", f); fclose(f); }
	f = fopen(b, "w");
	if (f) { fputs("old", f); fclose(f); }
	CHECK_EQ(pp_rename_synced(a, b), 0);
	CHECK(access(a, F_OK) != 0);
	f = fopen(b, "r");
	if (f) { CHECK(fgets(got, sizeof got, f) != NULL); fclose(f); }
	CHECK_STR(got, "new");
	errno = 0;
	CHECK_EQ(pp_rename_synced(a, b), -1);
	CHECK_EQ(errno, ENOENT);
	snprintf(sub, sizeof sub, "%s/folder", dir);
	snprintf(moved, sizeof moved, "%s/renamed", dir);
	CHECK(mkdir(sub, 0755) == 0);
	CHECK_EQ(pp_rename_synced(sub, moved), 0);
	struct stat st;
	CHECK(stat(moved, &st) == 0 && S_ISDIR(st.st_mode));
	CHECK(rmdir(moved) == 0 && unlink(b) == 0 && rmdir(dir) == 0);
}
