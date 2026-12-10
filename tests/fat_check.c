/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Files on a real FAT filesystem: src/features/fileops.c against a small FAT volume mounted at argv[1]
 * (tests/test_files_fat.sh makes and mounts one on a Mac). What a stand-in folder can't show:
 * names compared without case by the filesystem itself, a case-only rename, and a copy that
 * runs out of space for real, half way. */
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../src/features/fileops.h"

static int g_fail, g_checks;
#define CHECK(c) do { g_checks++; if (!(c)) { g_fail++; fprintf(stderr, "%s:%d: CHECK(%s)\n", __FILE__, __LINE__, #c); } } while (0)
#define CHECK_EQ(a, b) do { long long a_ = (long long)(a), b_ = (long long)(b); g_checks++; \
	if (a_ != b_) { g_fail++; fprintf(stderr, "%s:%d: %s = %lld, want %lld\n", __FILE__, __LINE__, #a, a_, b_); } } while (0)

static const char *g_root;

static void put(const char *rel, size_t n)
{
	char p[600];
	snprintf(p, sizeof p, "%s/%s", g_root, rel);
	FILE *f = fopen(p, "wb");
	if (!f) { perror(p); exit(2); }
	for (size_t i = 0; i < n; i++) fputc((int)(i % 253), f);
	fclose(f);
}

static int has_exact(const char *dir, const char *name)
{
	char p[600];
	snprintf(p, sizeof p, "%s/%s", g_root, dir);
	DIR *d = opendir(p);
	struct dirent *e;
	int found = 0;
	while (d && (e = readdir(d))) found |= !strcmp(e->d_name, name);
	if (d) closedir(d);
	return found;
}

static int temps(const char *dir)
{
	char p[600];
	snprintf(p, sizeof p, "%s/%s", g_root, dir);
	DIR *d = opendir(p);
	struct dirent *e;
	int n = 0;
	while (d && (e = readdir(d))) n += !strncmp(e->d_name, ".pp-", 4);
	if (d) closedir(d);
	return n;
}

/* The free space once macOS's FAT driver has caught up with the last writes and deletes: it may
 * report the old count for a while. Two equal reads 100 ms apart, after a sync. */
static uint64_t settled_space(void)
{
	uint64_t a = 0, b = 0, total;
	sync();
	pp_fo_space(g_root, &a, &total);
	for (int i = 0; i < 100; i++) {
		usleep(100000);
		pp_fo_space(g_root, &b, &total);
		if (a == b) break;
		a = b;
	}
	return b;
}

/* Files and their bytes below a folder, to check Info's count against. */
static void walk_count(const char *dir, unsigned *files, unsigned long long *bytes)
{
	DIR *d = opendir(dir);
	struct dirent *e;
	while (d && (e = readdir(d))) {
		char p[700];
		struct stat st;
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
		snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
		if (lstat(p, &st) < 0) continue;
		if (S_ISDIR(st.st_mode)) walk_count(p, files, bytes);
		else if (S_ISREG(st.st_mode)) { (*files)++; *bytes += (unsigned long long)st.st_size; }
	}
	if (d) closedir(d);
}

int main(int argc, char **argv)
{
	if (argc != 2) { fprintf(stderr, "usage: fat_check MOUNTPOINT\n"); return 2; }
	g_root = argv[1];
	struct pp_fo_progress prog;
	atomic_int cancel = 0;
	struct pp_fo_ctx c = { g_root, &cancel, &prog };
	char made[300], p[600];
	uint64_t avail, total;

	snprintf(p, sizeof p, "%s/Roms", g_root); mkdir(p, 0755);
	snprintf(p, sizeof p, "%s/Roms/GBA", g_root); mkdir(p, 0755);
	snprintf(p, sizeof p, "%s/Inbox", g_root); mkdir(p, 0755);
	snprintf(p, sizeof p, "%s/PaperPlane", g_root); mkdir(p, 0755);
	put("Roms/GBA/zelda.gba", 1000);

	/* The filesystem's own lookup without case: a clash even where the menu's scan would see one too. */
	CHECK_EQ(pp_fo_mkdir(&c, "Roms/GBA", "ZELDA.GBA"), FO_EXISTS);
	/* Case only, on FAT: the exact new name, nothing left. */
	CHECK_EQ(pp_fo_rename(&c, "Roms/GBA/zelda.gba", "Zelda.gba"), FO_OK);
	CHECK(has_exact("Roms/GBA", "Zelda.gba"));
	CHECK(!has_exact("Roms/GBA", "zelda.gba"));
	CHECK_EQ(temps("Roms/GBA"), 0);
	/* A name FAT refuses never reaches it. */
	CHECK_EQ(pp_fo_rename(&c, "Roms/GBA/Zelda.gba", "Zel:da.gba"), FO_BAD_NAME);

	/* The free space as FAT reports it, then a copy that is refused for it. */
	CHECK_EQ(pp_fo_space(g_root, &avail, &total), 0);
	CHECK(avail > 0 && avail < 9u * 1024 * 1024);
	size_t big = (size_t)(avail * 6 / 10);
	put("Inbox/big.bin", big);
	CHECK_EQ(pp_fo_space(g_root, &avail, &total), 0);
	CHECK_EQ(pp_fo_copy(&c, "Inbox/big.bin", "Roms", made, sizeof made), FO_NO_SPACE);
	CHECK_EQ(temps("Roms"), 0);
	/* The same copy with the check fooled: the card fills up for real half way, the partial
	 * file goes, and the space comes back. */
	pp_fo_hooks.free_bytes = (uint64_t)1 << 40;
	memset(&prog, 0, sizeof prog);
	CHECK_EQ(pp_fo_copy(&c, "Inbox/big.bin", "Roms", made, sizeof made), FO_NO_SPACE);
	pp_fo_hooks.free_bytes = UINT64_MAX;
	CHECK(atomic_load(&prog.bytes_done) > 0);
	CHECK_EQ(temps("Roms"), 0);
	snprintf(p, sizeof p, "%s/Roms/big.bin", g_root);
	CHECK(access(p, F_OK) != 0);
	uint64_t after;
	CHECK_EQ(pp_fo_space(g_root, &after, &total), 0);
	CHECK_EQ(after, avail);
	snprintf(p, sizeof p, "%s/PaperPlane/files-temp.txt", g_root);
	CHECK(access(p, F_OK) != 0);
	/* A move is a rename: instant, the space unchanged. */
	CHECK_EQ(pp_fo_move(&c, "Inbox/big.bin", "Roms/GBA"), FO_OK);
	CHECK_EQ(pp_fo_space(g_root, &after, &total), 0);
	CHECK_EQ(after, avail);
	CHECK_EQ(pp_fo_delete(&c, "Roms/GBA/big.bin"), FO_OK);

	/* Several at once: two files that each fit, but not both. The batch is refused before
	 * anything is written; the free space is as it was. */
	avail = settled_space();
	size_t part = (size_t)(avail * 3 / 10);
	put("Inbox/one.bin", part);
	put("Inbox/two.bin", part);
	avail = settled_space();
	{
		static const char names[] = "one.bin\0two.bin";
		struct pp_fo_batch b = { FO_OP_COPY, "Inbox", names, 2, "Roms" };
		struct pp_fo_report r;
		memset(&prog, 0, sizeof prog);
		CHECK_EQ(pp_fo_batch_run(&c, &b, &r), FO_NO_SPACE);
		CHECK_EQ(r.done, 0);
		CHECK(r.need > r.free);
		CHECK_EQ(temps("Roms"), 0);
		CHECK_EQ(settled_space(), avail);
		CHECK(r.need / 2 < r.free); /* each alone would fit */
		/* Moved together instead: renames, the space unchanged. */
		b.op = FO_OP_MOVE;
		b.to = "Roms/GBA";
		CHECK_EQ(pp_fo_batch_run(&c, &b, &r), FO_OK);
		CHECK_EQ(r.done, 2);
		CHECK_EQ(settled_space(), avail);
		/* Info counts them (and whatever macOS put beside them, "._" files), and deleting both
		 * gives the space back. */
		struct pp_fo_tally t;
		unsigned long long bytes = 0;
		unsigned files = 0;
		memset(&t, 0, sizeof t);
		CHECK_EQ(pp_fo_tally(&c, "Roms", &t), FO_OK);
		snprintf(p, sizeof p, "%s/Roms", g_root);
		walk_count(p, &files, &bytes);
		CHECK_EQ(atomic_load(&t.files), files);
		CHECK_EQ(atomic_load(&t.bytes), bytes);
		CHECK(files >= 3 && bytes >= 1000 + 2 * (unsigned long long)part);
		b.op = FO_OP_DELETE;
		b.dir = "Roms/GBA";
		CHECK_EQ(pp_fo_batch_run(&c, &b, &r), FO_OK);
		CHECK_EQ(r.done, 2);
		CHECK(settled_space() > avail + part);
	}

	printf("fat_check: %d checks, %d failed\n", g_checks, g_fail);
	return g_fail ? 1 : 0;
}
