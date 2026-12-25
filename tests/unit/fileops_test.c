/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests of src/features/fileops.c: the path and name rules, protection, and every operation on a
 * folder in /tmp standing in for GAMES. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/time.h>

#include "fileops.h"
#include "folders.h"
#include "listing.h"
#include "systems.h"
#include "unit.h"

static char g_fo_root[300];

static void fo_path(char *out, size_t len, const char *rel)
{
	snprintf(out, len, "%s/%s", g_fo_root, rel);
}

static void fo_mkdirs(const char *rel)
{
	char p[600], *s;
	fo_path(p, sizeof p, rel);
	for (s = p + strlen(g_fo_root) + 1; (s = strchr(s, '/')); s++) {
		*s = 0;
		mkdir(p, 0755);
		*s = '/';
	}
	mkdir(p, 0755);
}

/* A file of n bytes, a pattern that differs at every offset mod 251. */
static void fo_file(const char *rel, size_t n)
{
	char p[600], d[600];
	snprintf(d, sizeof d, "%s", rel);
	char *slash = strrchr(d, '/');
	if (slash) { *slash = 0; fo_mkdirs(d); }
	fo_path(p, sizeof p, rel);
	FILE *f = fopen(p, "wb");
	if (!f) { CHECK(f != NULL); return; }
	for (size_t i = 0; i < n; i++) fputc((int)(i % 251), f);
	fclose(f);
}

static int fo_exists(const char *rel)
{
	char p[600];
	struct stat st;
	fo_path(p, sizeof p, rel);
	return lstat(p, &st) == 0;
}

static long long fo_size(const char *rel)
{
	char p[600];
	struct stat st;
	fo_path(p, sizeof p, rel);
	return stat(p, &st) == 0 ? (long long)st.st_size : -1;
}

/* Same bytes. */
static int fo_same(const char *a, const char *b)
{
	char pa[600], pb[600];
	fo_path(pa, sizeof pa, a);
	fo_path(pb, sizeof pb, b);
	FILE *x = fopen(pa, "rb"), *y = fopen(pb, "rb");
	int same = x && y;
	while (same) {
		int c = fgetc(x), d = fgetc(y);
		if (c != d) same = 0;
		if (c == EOF || d == EOF) break;
	}
	if (x) fclose(x);
	if (y) fclose(y);
	return same;
}

/* The exact name in a folder: what a case-insensitive filesystem's lookup would not tell. */
static int fo_has_exact(const char *dir, const char *name)
{
	char p[600];
	fo_path(p, sizeof p, dir);
	DIR *d = opendir(p);
	struct dirent *e;
	int found = 0;
	while (d && (e = readdir(d))) found |= !strcmp(e->d_name, name);
	if (d) closedir(d);
	return found;
}

/* Anything fileops left in a folder or below it: temporary names. */
static int fo_temps(const char *dir)
{
	char p[600];
	fo_path(p, sizeof p, dir);
	DIR *d = opendir(p);
	struct dirent *e;
	int n = 0;
	while (d && (e = readdir(d))) {
		if (!strncmp(e->d_name, ".pp-", 4)) n++;
		if (e->d_type == DT_DIR && strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) {
			char sub[600];
			snprintf(sub, sizeof sub, "%s%s%s", dir, *dir ? "/" : "", e->d_name);
			n += fo_temps(sub);
		}
	}
	if (d) closedir(d);
	return n;
}

static void fo_rm(const char *abs)
{
	char cmd[700];
	snprintf(cmd, sizeof cmd, "rm -rf '%s'", abs);
	if (system(cmd) != 0) fprintf(stderr, "cleanup of %s failed\n", abs);
}

struct fo_canceller {
	struct pp_fo_progress *prog;
	atomic_int *cancel;
	unsigned long long after;
};

static void *fo_cancel_later(void *arg)
{
	struct fo_canceller *k = arg;
	for (int i = 0; i < 4000 && atomic_load(&k->prog->bytes_done) < k->after; i++) usleep(1000);
	atomic_store(k->cancel, 1);
	return NULL;
}

static void test_fileops_rules(void)
{
	char out[PP_FO_REL_MAX], name[300];

	/* New names: what vfat refuses, and what it would change (a trailing dot). */
	CHECK_EQ(pp_fo_name_check("Zelda (USA).gba"), NAME_OK);
	CHECK_EQ(pp_fo_name_check(" leading space"), NAME_OK);
	CHECK_EQ(pp_fo_name_check(".hidden"), NAME_OK);
	CHECK_EQ(pp_fo_name_check(""), NAME_EMPTY);
	CHECK_EQ(pp_fo_name_check("."), NAME_DOTS);
	CHECK_EQ(pp_fo_name_check(".."), NAME_DOTS);
	CHECK_EQ(pp_fo_name_check("..."), NAME_DOTS);
	CHECK_EQ(pp_fo_name_check("abc."), NAME_END);
	CHECK_EQ(pp_fo_name_check("abc "), NAME_END);
	static const char *const bad[] = { "a/b", "a\\b", "a:b", "a*b", "a?b", "a\"b", "a<b", "a>b", "a|b", "a\tb",
	                                   "a\x01" "b", "a\x7f" "b", NULL };
	for (int i = 0; bad[i]; i++) CHECK_EQ(pp_fo_name_check(bad[i]), NAME_BAD_CHAR);
	memset(name, 'a', 255);
	name[255] = 0;
	CHECK_EQ(pp_fo_name_check(name), NAME_OK);
	name[255] = 'a';
	name[256] = 0;
	CHECK_EQ(pp_fo_name_check(name), NAME_LONG);
	/* Short, no full stop. */
	CHECK_STR(pp_fo_name_problem(NAME_EMPTY), "Enter a name");
	CHECK_STR(pp_fo_name_problem(NAME_DOTS), "Invalid name");
	CHECK_STR(pp_fo_name_problem(NAME_BAD_CHAR), "Can't contain \" * / : < > ? \\ |");
	CHECK_STR(pp_fo_name_problem(NAME_END), "Can't end with a dot or space");
	CHECK_STR(pp_fo_name_problem(NAME_LONG), "Name too long");

	/* Relative paths. */
	static const char *const good[] = { "", "Roms", "Roms/GBA", "Roms/GBA/Zelda (USA).gba", ".media/x.png",
	                                    "Caf\xc3\xa9", NULL };
	for (int i = 0; good[i]; i++) CHECK(pp_fo_rel_ok(good[i]));
	static const char *const rels[] = { "/Roms", "Roms/", "Roms//GBA", "..", "Roms/..", "Roms/../..", "./Roms",
	                                    "Roms/./GBA", "a\\..\\b", "Roms/GBA/...", "Roms/x.", "Roms/x ", "a:b", NULL };
	for (int i = 0; rels[i]; i++) CHECK(!pp_fo_rel_ok(rels[i]));

	/* From outside: slashes dropped, dots refused, never resolved. */
	CHECK_EQ(pp_fo_clean("/Roms//GBA/", out, sizeof out), FO_OK); CHECK_STR(out, "Roms/GBA");
	CHECK_EQ(pp_fo_clean("///", out, sizeof out), FO_OK); CHECK_STR(out, "");
	CHECK_EQ(pp_fo_clean("", out, sizeof out), FO_OK); CHECK_STR(out, "");
	static const char *const escapes[] = { "..", "/..", "../x", "a/../..", "Roms/../../etc", "a/...", "./a", "a/.",
	                                       "a\\..\\b", "Roms/GBA/..", "%2e%2e/x/..", NULL };
	for (int i = 0; escapes[i]; i++) {
		CHECK_EQ(pp_fo_clean(escapes[i], out, sizeof out), FO_BAD_PATH);
		CHECK_STR(out, "");
	}
	CHECK_EQ(pp_fo_clean("Roms/GBA", out, 5), FO_BAD_PATH);

	pp_fo_parent("Roms/GBA/x.gba", out, sizeof out); CHECK_STR(out, "Roms/GBA");
	pp_fo_parent("Roms", out, sizeof out); CHECK_STR(out, "");
	CHECK_STR(pp_fo_base("Roms/GBA/x.gba"), "x.gba");
	CHECK_STR(pp_fo_base("Roms"), "Roms");
	CHECK(pp_fo_within("Roms/GBA/x", "Roms"));
	CHECK(pp_fo_within("roms/gba", "Roms/GBA"));
	CHECK(pp_fo_within("Roms", "Roms"));
	CHECK(pp_fo_within("anything", ""));
	CHECK(!pp_fo_within("RomsX/a", "Roms"));
	CHECK(!pp_fo_within("Rom", "Roms"));

	/* Protection, without case as FAT. */
	CHECK_EQ(pp_fo_protection(""), FO_KEEP);
	static const char *const keep[] = { "Roms", "roms", "ROMS", "Bios", "Saves", "States", "Screenshots", "screenshots",
	                                    "Roms/GBA", "ROMS/gba",
	                                    "Roms/PICO8", "Roms/SEGACD", NULL };
	for (int i = 0; keep[i]; i++) CHECK_EQ(pp_fo_protection(keep[i]), FO_KEEP);
	static const char *const ro[] = { "PaperPlane", "paperplane", "PaperPlane/logs", "PaperPlane/settings.txt",
	                                  "PAPERPLANE/wifi/x", NULL };
	for (int i = 0; ro[i]; i++) CHECK_EQ(pp_fo_protection(ro[i]), FO_READONLY);
	static const char *const free_[] = { "Roms/GBA/x.gba", "Roms/GBA/sub", "Roms/Other", "Roms/GBA2", "PaperPlaneX",
	                                     "Bios/gba_bios.bin", "Saves/x.srm", "Saves/GBA", "States/GBA", "Screenshots/x.png", "Music", "README.txt", NULL };
	for (int i = 0; free_[i]; i++) CHECK_EQ(pp_fo_protection(free_[i]), FO_FREE);
	CHECK(!pp_fo_can_change(""));
	CHECK(!pp_fo_can_change("Roms"));
	CHECK(!pp_fo_can_change("PaperPlane/logs/boot-00001.txt"));
	CHECK(pp_fo_can_change("Roms/GBA/x.gba"));
	CHECK(pp_fo_can_write_in("Roms"));
	CHECK(pp_fo_can_write_in(""));
	CHECK(!pp_fo_can_write_in("PaperPlane"));
	CHECK(!pp_fo_can_write_in("PaperPlane/dev"));

	CHECK(pp_fo_is_temp_name(".pp-tmp-0123abcd"));
	CHECK(pp_fo_is_temp_name(".pp-ren-0123abcd"));
	CHECK(!pp_fo_is_temp_name(".pp-tmp-0123ABCD"));
	CHECK(!pp_fo_is_temp_name(".pp-tmp-0123abc"));
	CHECK(!pp_fo_is_temp_name(".pp-xyz-0123abcd"));
	CHECK(!pp_fo_is_temp_name("Zelda.gba"));
	for (int e = 0; e < FO_ERR_COUNT; e++) {
		const char *t = pp_fo_strerror(e);
		CHECK(strlen(t) > 3); CHECK(t[strlen(t) - 1] != '.'); CHECK(!strstr(t, "logs"));
	}
	static const struct { int err; const char *text; } said[] = {
		{ FO_BAD_NAME, "Invalid name" }, { FO_BAD_PATH, "Invalid location" }, { FO_PROTECTED, "Protected item" },
		{ FO_EXISTS, "Name already in use" }, { FO_NOT_FOUND, "Item not found" }, { FO_NOT_DIR, "Not a folder" },
		{ FO_NO_SPACE, "Not enough space" }, { FO_TOO_BIG, "File too large (max 4 GB)" },
		{ FO_INTO_ITSELF, "Can't move a folder into itself" }, { FO_SAME_PLACE, "Already in this folder" },
		{ FO_OTHER_CARD, "Can't move between cards" },
		{ FO_NOT_SUPPORTED, "Unsupported file type" }, { FO_TOO_DEEP, "Path too long" }, { FO_IO, "Card error" },
	};
	for (size_t i = 0; i < sizeof said / sizeof said[0]; i++) CHECK_STR(pp_fo_strerror(said[i].err), said[i].text);
	/* A copy says copy; the skip reason is "Into itself" for both. */
	CHECK_STR(pp_fo_strerror_copy(FO_INTO_ITSELF), "Can't copy a folder into itself");
	for (int e = 0; e < FO_ERR_COUNT; e++)
		if (e != FO_INTO_ITSELF) CHECK_STR(pp_fo_strerror_copy(e), pp_fo_strerror(e));
	CHECK_STR(pp_fo_errshort(FO_INTO_ITSELF), "Into itself");
	CHECK_STR(pp_fo_errshort(FO_OTHER_CARD), "Other card");
}

static void test_fileops_ops(void)
{
	atomic_int cancel = 0;
	struct pp_fo_progress prog;
	struct pp_fo_ctx c = { g_fo_root, &cancel, &prog };
	struct pp_fo_list l;
	char made[300], p[600];

	snprintf(g_fo_root, sizeof g_fo_root, "/tmp/pp-unit-files-%d", (int)getpid());
	fo_rm(g_fo_root);
	mkdir(g_fo_root, 0755);
	fo_file("Roms/GBA/zelda.gba", 3 * 1024 * 1024 + 17);
	fo_file("Roms/GBA/sub/b.gba", 1000);
	fo_file("Roms/GBA/sub/deeper/c.gba", 10);
	fo_file("PaperPlane/settings.txt", 20);
	fo_mkdirs("Music");
	fo_mkdirs("Saves");

	/* The free space: a number. */
	uint64_t avail = 0, total = 0;
	CHECK_EQ(pp_fo_space(g_fo_root, "Roms/GBA", &avail, &total), 0);
	CHECK(total > 0);

	/* A listing: folders first, then by name; sizes. */
	CHECK_EQ(pp_fo_list(&c, "Roms/GBA", &l), FO_OK);
	CHECK_EQ(l.count, 2);
	if (l.count == 2) {
		CHECK_STR(l.pool + l.e[0].off, "sub"); CHECK_EQ(l.e[0].kind, FO_KIND_DIR);
		CHECK_STR(l.pool + l.e[1].off, "zelda.gba"); CHECK_EQ(l.e[1].kind, FO_KIND_FILE);
		CHECK_EQ(l.e[1].size, 3 * 1024 * 1024 + 17);
	}
	pp_fo_list_free(&l);
	CHECK_EQ(pp_fo_list(&c, "", &l), FO_OK);
	CHECK_EQ(l.count, 4); /* Music, PaperPlane, Roms, Saves */
	pp_fo_list_free(&l);
	CHECK_EQ(pp_fo_list(&c, "Nope", &l), FO_NOT_FOUND);
	CHECK_EQ(pp_fo_list(&c, "Roms/GBA/zelda.gba", &l), FO_NOT_DIR);
	CHECK_EQ(pp_fo_list(&c, "Roms/..", &l), FO_BAD_PATH);

	/* New folder. */
	CHECK_EQ(pp_fo_mkdir(&c, "Roms/GBA", "Hacks"), FO_OK);
	CHECK(fo_exists("Roms/GBA/Hacks"));
	CHECK_EQ(pp_fo_mkdir(&c, "Roms/GBA", "hacks"), FO_EXISTS); /* FAT: the same name */
	CHECK_EQ(pp_fo_mkdir(&c, "Roms/GBA", "SUB"), FO_EXISTS);
	CHECK_EQ(pp_fo_mkdir(&c, "Roms/GBA", "bad*name"), FO_BAD_NAME);
	CHECK_EQ(pp_fo_mkdir(&c, "Roms/GBA", ".."), FO_BAD_NAME);
	CHECK_EQ(pp_fo_mkdir(&c, "Roms/GBA", "trailing."), FO_BAD_NAME);
	CHECK_EQ(pp_fo_mkdir(&c, "PaperPlane", "x"), FO_PROTECTED);
	CHECK_EQ(pp_fo_mkdir(&c, "PaperPlane/logs", "x"), FO_NOT_FOUND);
	CHECK_EQ(pp_fo_mkdir(&c, "Nope", "x"), FO_NOT_FOUND);
	CHECK_EQ(pp_fo_mkdir(&c, "../..", "x"), FO_BAD_PATH);
	CHECK_EQ(pp_fo_mkdir(&c, "", "Top"), FO_OK);

	/* Rename, case only: two steps, the exact new name, nothing left over. */
	CHECK_EQ(pp_fo_rename(&c, "Roms/GBA/zelda.gba", "Zelda.gba"), FO_OK);
	CHECK(fo_has_exact("Roms/GBA", "Zelda.gba"));
	CHECK(!fo_has_exact("Roms/GBA", "zelda.gba"));
	CHECK_EQ(fo_temps(""), 0);
	CHECK(!fo_exists("PaperPlane/files-temp.txt"));
	CHECK_EQ(pp_fo_rename(&c, "Roms/GBA/Zelda.gba", "Zelda.gba"), FO_OK); /* the same: nothing to do */
	CHECK_EQ(pp_fo_rename(&c, "Roms/GBA/Zelda.gba", "sub"), FO_EXISTS);
	CHECK_EQ(pp_fo_rename(&c, "Roms/GBA/Zelda.gba", "HACKS"), FO_EXISTS);
	CHECK_EQ(pp_fo_rename(&c, "Roms/GBA/Zelda.gba", "x."), FO_BAD_NAME);
	CHECK_EQ(pp_fo_rename(&c, "Roms/GBA/Zelda.gba", "a/b"), FO_BAD_NAME);
	CHECK_EQ(pp_fo_rename(&c, "Roms/GBA/none.gba", "y.gba"), FO_NOT_FOUND);
	CHECK_EQ(pp_fo_rename(&c, "Roms", "Games"), FO_PROTECTED);
	CHECK_EQ(pp_fo_rename(&c, "Roms/GBA", "GBA2"), FO_PROTECTED);
	CHECK_EQ(pp_fo_rename(&c, "PaperPlane/settings.txt", "s.txt"), FO_PROTECTED);
	CHECK_EQ(pp_fo_rename(&c, "Saves", "Saves2"), FO_PROTECTED);
	CHECK_EQ(pp_fo_rename(&c, "", "x"), FO_PROTECTED);
	CHECK_EQ(pp_fo_rename(&c, "Roms/GBA/Hacks", "Hack Roms"), FO_OK);
	CHECK(fo_exists("Roms/GBA/Hack Roms"));

	/* Copy a file: bytes and progress; a second copy gets " (2)". */
	memset(&prog, 0, sizeof prog);
	CHECK_EQ(pp_fo_copy(&c, "Roms/GBA/Zelda.gba", "Music", made, sizeof made), FO_OK);
	CHECK_STR(made, "Zelda.gba");
	CHECK(fo_same("Roms/GBA/Zelda.gba", "Music/Zelda.gba"));
	CHECK_EQ(atomic_load(&prog.bytes_total), 3 * 1024 * 1024 + 17);
	CHECK_EQ(atomic_load(&prog.bytes_done), 3 * 1024 * 1024 + 17);
	CHECK_EQ(atomic_load(&prog.items_done), 1);
	memset(&prog, 0, sizeof prog);
	CHECK_EQ(pp_fo_copy(&c, "Roms/GBA/Zelda.gba", "Music", made, sizeof made), FO_OK);
	CHECK_STR(made, "Zelda (2).gba");
	CHECK_EQ(pp_fo_copy(&c, "Roms/GBA/Zelda.gba", "Roms/GBA", made, sizeof made), FO_OK);
	CHECK_STR(made, "Zelda (2).gba"); /* a copy beside it */
	CHECK(fo_same("Roms/GBA/Zelda.gba", "Roms/GBA/Zelda (2).gba"));
	CHECK_EQ(fo_temps(""), 0);
	CHECK(!fo_exists("PaperPlane/files-temp.txt"));

	/* Copy a folder, deep: everything, under its own name. */
	memset(&prog, 0, sizeof prog);
	CHECK_EQ(pp_fo_copy(&c, "Roms/GBA/sub", "Music", made, sizeof made), FO_OK);
	CHECK_STR(made, "sub");
	CHECK(fo_same("Roms/GBA/sub/b.gba", "Music/sub/b.gba"));
	CHECK(fo_same("Roms/GBA/sub/deeper/c.gba", "Music/sub/deeper/c.gba"));
	CHECK_EQ(atomic_load(&prog.items_total), 4); /* two files, two folders */
	CHECK_EQ(atomic_load(&prog.items_done), 4);
	CHECK_EQ(pp_fo_copy(&c, "Roms/GBA/sub", "Music", made, sizeof made), FO_OK);
	CHECK_STR(made, "sub (2)");
	CHECK_EQ(pp_fo_copy(&c, "Roms/GBA/sub", "Roms/GBA/sub", made, sizeof made), FO_INTO_ITSELF);
	CHECK_EQ(pp_fo_copy(&c, "Roms/GBA/sub", "Roms/GBA/sub/deeper", made, sizeof made), FO_INTO_ITSELF);
	CHECK_EQ(pp_fo_copy(&c, "Roms/GBA/Zelda.gba", "PaperPlane", made, sizeof made), FO_PROTECTED);
	CHECK_EQ(pp_fo_copy(&c, "", "Music", made, sizeof made), FO_PROTECTED);
	CHECK_EQ(pp_fo_copy(&c, "Roms/GBA/Zelda.gba", "Roms/GBA/Zelda.gba", made, sizeof made), FO_NOT_DIR);
	CHECK_EQ(pp_fo_copy(&c, "Roms/GBA/none", "Music", made, sizeof made), FO_NOT_FOUND);
	/* From PaperPlane: allowed, it only reads. */
	CHECK_EQ(pp_fo_copy(&c, "PaperPlane/settings.txt", "", made, sizeof made), FO_OK);
	CHECK(fo_same("PaperPlane/settings.txt", "settings.txt"));

	/* Not enough free space: refused before anything is written. */
	pp_fo_hooks.free_bytes = 1000;
	CHECK_EQ(pp_fo_copy(&c, "Roms/GBA/Zelda.gba", "Top", made, sizeof made), FO_NO_SPACE);
	CHECK_STR(made, "");
	pp_fo_hooks.free_bytes = UINT64_MAX;
	/* The card fills up during the copy: the partial file and the journal go. */
	pp_fo_hooks.fail_after = 1024 * 1024 + 10;
	pp_fo_hooks.fail_errno = ENOSPC;
	memset(&prog, 0, sizeof prog);
	CHECK_EQ(pp_fo_copy(&c, "Roms/GBA/Zelda.gba", "Top", made, sizeof made), FO_NO_SPACE);
	CHECK(atomic_load(&prog.bytes_done) > 0);
	CHECK_EQ(fo_temps("Top"), 0);
	CHECK(!fo_exists("Top/Zelda.gba"));
	CHECK(!fo_exists("PaperPlane/files-temp.txt"));
	/* The same for a folder, and for another error. */
	pp_fo_hooks.fail_after = 500;
	pp_fo_hooks.fail_errno = EIO;
	CHECK_EQ(pp_fo_copy(&c, "Roms/GBA/sub", "Top", made, sizeof made), FO_IO);
	CHECK_EQ(fo_temps("Top"), 0);
	CHECK(!fo_exists("Top/sub"));
	pp_fo_hooks.fail_after = -1;
	pp_fo_hooks.fail_errno = ENOSPC;

	/* Cancel: before it starts, and in the middle of a file. */
	atomic_store(&cancel, 1);
	CHECK_EQ(pp_fo_copy(&c, "Roms/GBA/Zelda.gba", "Top", made, sizeof made), FO_CANCELLED);
	atomic_store(&cancel, 0);
	CHECK_EQ(fo_temps("Top"), 0);
	{
		pthread_t t;
		struct fo_canceller k = { &prog, &cancel, 1 };
		memset(&prog, 0, sizeof prog);
		pp_fo_hooks.chunk_delay_us = 50000;
		pthread_create(&t, NULL, fo_cancel_later, &k);
		CHECK_EQ(pp_fo_copy(&c, "Roms/GBA/Zelda.gba", "Top", made, sizeof made), FO_CANCELLED);
		pthread_join(t, NULL);
		pp_fo_hooks.chunk_delay_us = 0;
		atomic_store(&cancel, 0);
		CHECK(atomic_load(&prog.bytes_done) > 0);
		CHECK(atomic_load(&prog.bytes_done) < 3 * 1024 * 1024 + 17);
		CHECK_EQ(fo_temps("Top"), 0);
		CHECK(!fo_exists("Top/Zelda.gba"));
		CHECK(!fo_exists("PaperPlane/files-temp.txt"));
	}

	/* Over 4 GiB: FAT32 can't hold it. A sparse file, never read. */
	fo_mkdirs("Big");
	fo_path(p, sizeof p, "Big/huge.iso");
	{
		int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644);
		CHECK(fd >= 0);
		if (fd >= 0) { CHECK_EQ(ftruncate(fd, (off_t)PP_FO_FAT_MAX + 1), 0); close(fd); }
	}
	CHECK_EQ(pp_fo_copy(&c, "Big/huge.iso", "Top", made, sizeof made), FO_TOO_BIG);
	CHECK_EQ(pp_fo_copy(&c, "Big", "Top", made, sizeof made), FO_TOO_BIG);
	CHECK_EQ(fo_temps("Top"), 0);
	CHECK_EQ(pp_fo_delete(&c, "Big"), FO_OK);

	/* Move: a rename to another folder. */
	CHECK_EQ(pp_fo_move(&c, "Music/Zelda (2).gba", "Roms/GBA/Hack Roms"), FO_OK);
	CHECK(fo_exists("Roms/GBA/Hack Roms/Zelda (2).gba"));
	CHECK(!fo_exists("Music/Zelda (2).gba"));
	CHECK_EQ(pp_fo_move(&c, "Music/Zelda.gba", "Music"), FO_SAME_PLACE);
	CHECK_EQ(pp_fo_move(&c, "Music/Zelda.gba", "Roms/GBA"), FO_EXISTS); /* Zelda.gba is there */
	CHECK_EQ(pp_fo_move(&c, "Music/sub", "Music/sub/deeper"), FO_INTO_ITSELF);
	CHECK_EQ(pp_fo_move(&c, "Music/sub", "Music/sub"), FO_INTO_ITSELF);
	CHECK_EQ(pp_fo_move(&c, "Roms/GBA", "Music"), FO_PROTECTED);
	CHECK_EQ(pp_fo_move(&c, "Roms", "Music"), FO_PROTECTED);
	CHECK_EQ(pp_fo_move(&c, "Music/Zelda.gba", "PaperPlane"), FO_PROTECTED);
	CHECK_EQ(pp_fo_move(&c, "PaperPlane/settings.txt", "Music"), FO_PROTECTED);
	CHECK_EQ(pp_fo_move(&c, "Music/Zelda.gba", "Roms/GBA/Zelda.gba"), FO_NOT_DIR);
	CHECK_EQ(pp_fo_move(&c, "Music/sub (2)", ""), FO_OK);
	CHECK(fo_exists("sub (2)/deeper/c.gba"));

	/* Delete. */
	memset(&prog, 0, sizeof prog);
	CHECK_EQ(pp_fo_delete(&c, "sub (2)"), FO_OK);
	CHECK(!fo_exists("sub (2)"));
	CHECK_EQ(atomic_load(&prog.items_total), 4);
	CHECK_EQ(atomic_load(&prog.items_done), 4);
	CHECK_EQ(pp_fo_delete(&c, "settings.txt"), FO_OK);
	CHECK_EQ(pp_fo_delete(&c, "PaperPlane"), FO_PROTECTED);
	CHECK_EQ(pp_fo_delete(&c, "PaperPlane/settings.txt"), FO_PROTECTED);
	CHECK(fo_exists("PaperPlane/settings.txt"));
	CHECK_EQ(pp_fo_delete(&c, "Roms"), FO_PROTECTED);
	CHECK_EQ(pp_fo_delete(&c, "Roms/GBA"), FO_PROTECTED); /* any case: the rules' tests; here the host's case */
	CHECK_EQ(pp_fo_delete(&c, "Saves"), FO_PROTECTED);
	CHECK_EQ(pp_fo_delete(&c, ""), FO_PROTECTED);
	CHECK_EQ(pp_fo_delete(&c, ".."), FO_BAD_PATH);
	CHECK_EQ(pp_fo_delete(&c, "Roms/GBA/none"), FO_NOT_FOUND);
	CHECK(fo_exists("Roms/GBA/Zelda.gba"));
	/* Cancelled before it starts: everything stays. */
	atomic_store(&cancel, 1);
	CHECK_EQ(pp_fo_delete(&c, "Music/sub"), FO_CANCELLED);
	atomic_store(&cancel, 0);
	CHECK(fo_exists("Music/sub/deeper/c.gba"));

	/* Links: never followed, never made, never a way out. */
	{
		char outside[400], link[600];
		snprintf(outside, sizeof outside, "%s-outside", g_fo_root);
		fo_rm(outside);
		mkdir(outside, 0755);
		snprintf(p, sizeof p, "%s/keep.txt", outside);
		FILE *f = fopen(p, "w");
		if (f) { fputs("keep\n", f); fclose(f); }
		fo_path(link, sizeof link, "Roms/out");
		CHECK_EQ(symlink(outside, link), 0);
		CHECK_EQ(pp_fo_list(&c, "Roms", &l), FO_OK);
		int kind = -1;
		for (size_t i = 0; i < l.count; i++)
			if (!strcmp(l.pool + l.e[i].off, "out")) kind = l.e[i].kind;
		CHECK_EQ(kind, FO_KIND_OTHER);
		pp_fo_list_free(&l);
		CHECK_EQ(pp_fo_list(&c, "Roms/out", &l), FO_NOT_SUPPORTED);
		CHECK_EQ(pp_fo_mkdir(&c, "Roms/out", "x"), FO_NOT_SUPPORTED);
		CHECK_EQ(pp_fo_copy(&c, "Roms/out/keep.txt", "Music", made, sizeof made), FO_BAD_PATH);
		CHECK_EQ(pp_fo_copy(&c, "Roms/out", "Music", made, sizeof made), FO_NOT_SUPPORTED);
		CHECK_EQ(pp_fo_delete(&c, "Roms/out/keep.txt"), FO_BAD_PATH);
		CHECK_EQ(pp_fo_delete(&c, "Roms/out"), FO_NOT_SUPPORTED);
		CHECK_EQ(pp_fo_move(&c, "Music/Zelda.gba", "Roms/out"), FO_NOT_SUPPORTED);
		CHECK_EQ(pp_fo_rename(&c, "Roms/out/keep.txt", "x"), FO_BAD_PATH);
		CHECK(access(p, F_OK) == 0);
		/* A link inside a folder being copied: nothing of the copy stays. */
		fo_mkdirs("Linked");
		fo_file("Linked/a.txt", 5);
		fo_path(link, sizeof link, "Linked/zz-out");
		CHECK_EQ(symlink(outside, link), 0);
		CHECK_EQ(pp_fo_copy(&c, "Linked", "Top", made, sizeof made), FO_NOT_SUPPORTED);
		CHECK_EQ(fo_temps("Top"), 0);
		CHECK(!fo_exists("Top/Linked"));
		unlink(link);
		fo_path(link, sizeof link, "Roms/out");
		unlink(link);
		CHECK(access(p, F_OK) == 0);
		fo_rm(outside);
	}

	/* What a power cut leaves: a copy's temporary folder, removed at the next cleanup. */
	fo_file("Top/.pp-tmp-0000abcd/inside.gba", 100);
	fo_path(p, sizeof p, "PaperPlane/files-temp.txt");
	{
		FILE *f = fopen(p, "w");
		if (f) { fputs("copy\tTop/.pp-tmp-0000abcd\n", f); fclose(f); }
	}
	CHECK_EQ(pp_fo_cleanup(g_fo_root), 1);
	CHECK(!fo_exists("Top/.pp-tmp-0000abcd"));
	CHECK(!fo_exists("PaperPlane/files-temp.txt"));
	CHECK_EQ(pp_fo_cleanup(g_fo_root), 0); /* nothing */
	/* A case-only rename cut between its steps: finished. */
	fo_file("Top/.pp-ren-00001234", 7);
	{
		FILE *f = fopen(p, "w");
		if (f) { fputs("rename\tTop/.pp-ren-00001234\tBack.gba\n", f); fclose(f); }
	}
	CHECK_EQ(pp_fo_cleanup(g_fo_root), 1);
	CHECK(fo_has_exact("Top", "Back.gba"));
	CHECK_EQ(fo_size("Top/Back.gba"), 7);
	/* A journal naming anything but one of the temporary names is never acted on. */
	static const char *const never[] = { "copy\tRoms/GBA\n", "copy\tRoms/GBA/Zelda.gba\n", "copy\t../x/.pp-tmp-0000abcd\n",
		"copy\tPaperPlane/.pp-tmp-0000abcd\n", "copy\tTop/.pp-ren-00001234\n", "rename\tRoms/GBA/Zelda.gba\tx.gba\n",
		"copy\t\n", "garbage", NULL };
	fo_file("PaperPlane/.pp-tmp-0000abcd", 3);
	fo_file("Top/.pp-ren-00001234", 3);
	for (int i = 0; never[i]; i++) {
		FILE *f = fopen(p, "w");
		if (f) { fputs(never[i], f); fclose(f); }
		CHECK_EQ(pp_fo_cleanup(g_fo_root), 0);
		CHECK(!fo_exists("PaperPlane/files-temp.txt"));
	}
	CHECK(fo_exists("Roms/GBA/Zelda.gba"));
	CHECK(fo_exists("PaperPlane/.pp-tmp-0000abcd"));
	CHECK(fo_exists("Top/.pp-ren-00001234"));

	fo_rm(g_fo_root);
}

/* The names of a batch, one after another with their NULs. */
static size_t fo_names(char *out, size_t len, const char *const *names)
{
	size_t used = 0, n = 0;
	for (; *names; names++, n++) {
		size_t k = strlen(*names) + 1;
		if (used + k > len) break;
		memcpy(out + used, *names, k);
		used += k;
	}
	return n;
}

static void test_fileops_batch(void)
{
	atomic_int cancel = 0;
	struct pp_fo_progress prog;
	struct pp_fo_ctx c = { g_fo_root, &cancel, &prog };
	struct pp_fo_report r;
	char names[2000];

	snprintf(g_fo_root, sizeof g_fo_root, "/tmp/pp-unit-batch-%d", (int)getpid());
	fo_rm(g_fo_root);
	mkdir(g_fo_root, 0755);
	fo_file("Inbox/a.gba", 2000);
	fo_file("Inbox/b.gba", 3000);
	fo_file("Inbox/Dir/x.gba", 100);
	fo_file("Inbox/Dir/sub/y.gba", 50);
	fo_file("Roms/GBA/b.gba", 7);
	fo_file("PaperPlane/settings.txt", 20);
	fo_mkdirs("Saves");
	fo_mkdirs("Top");

	/* Copy three items: one name taken ("b (2).gba", as alone), one a folder. One progress for
	 * all: the bytes, the files and folders, the item it is on. */
	{
		const char *const n[] = { "a.gba", "b.gba", "Dir", NULL };
		struct pp_fo_batch b = { FO_OP_COPY, "Inbox", names, fo_names(names, sizeof names, n), "Roms/GBA" };
		memset(&prog, 0, sizeof prog);
		CHECK_EQ(pp_fo_batch_run(&c, &b, &r), FO_OK);
		CHECK_EQ(r.done, 3); CHECK_EQ(r.renamed, 1); CHECK_EQ(r.refused, 0); CHECK_EQ(r.untouched, 0);
		CHECK(fo_same("Inbox/a.gba", "Roms/GBA/a.gba"));
		CHECK(fo_same("Inbox/b.gba", "Roms/GBA/b (2).gba"));
		CHECK_EQ(fo_size("Roms/GBA/b.gba"), 7); /* never overwritten */
		CHECK(fo_same("Inbox/Dir/sub/y.gba", "Roms/GBA/Dir/sub/y.gba"));
		CHECK_EQ(atomic_load(&prog.bytes_total), 2000 + 3000 + 100 + 50);
		CHECK_EQ(atomic_load(&prog.bytes_done), 2000 + 3000 + 100 + 50);
		CHECK_EQ(r.bytes, 2000 + 3000 + 100 + 50);
		CHECK_EQ(atomic_load(&prog.items_total), 6); /* four files, two folders */
		CHECK_EQ(atomic_load(&prog.items_done), 6);
		CHECK_EQ(atomic_load(&prog.batch_count), 3); CHECK_EQ(atomic_load(&prog.batch_at), 3);
		CHECK_EQ(fo_temps(""), 0);
		CHECK(!fo_exists("PaperPlane/files-temp.txt"));
	}
	/* Protected items may be copied (PaperPlane's own files too); never into PaperPlane. */
	{
		const char *const n[] = { "Saves", "PaperPlane", NULL };
		struct pp_fo_batch b = { FO_OP_COPY, "", names, fo_names(names, sizeof names, n), "Top" };
		memset(&prog, 0, sizeof prog);
		CHECK_EQ(pp_fo_batch_run(&c, &b, &r), FO_OK);
		CHECK_EQ(r.done, 2);
		CHECK(fo_exists("Top/Saves")); CHECK(fo_same("PaperPlane/settings.txt", "Top/PaperPlane/settings.txt"));
		b.to = "PaperPlane";
		CHECK_EQ(pp_fo_batch_run(&c, &b, &r), FO_PROTECTED);
		CHECK_EQ(r.done, 0); CHECK_EQ(r.untouched, 2);
		CHECK(!fo_exists("PaperPlane/Saves"));
		b.to = "Nope";
		CHECK_EQ(pp_fo_batch_run(&c, &b, &r), FO_NOT_FOUND);
		CHECK_EQ(r.untouched, 2);
	}
	/* A folder copied into itself is refused, the rest copied. */
	{
		const char *const n[] = { "Dir", "a.gba", NULL };
		struct pp_fo_batch b = { FO_OP_COPY, "Inbox", names, fo_names(names, sizeof names, n), "Inbox/Dir/sub" };
		CHECK_EQ(pp_fo_batch_run(&c, &b, &r), FO_OK);
		CHECK_EQ(r.done, 1); CHECK_EQ(r.refused, 1);
		CHECK_EQ(r.first_refusal, FO_INTO_ITSELF); CHECK_STR(r.first_name, "Dir");
		CHECK(fo_exists("Inbox/Dir/sub/a.gba"));
		CHECK(!fo_exists("Inbox/Dir/sub/Dir"));
	}

	/* Move with a clash, a missing item and protected ones: each refused, the rest moved. */
	fo_file("Top/b.gba", 1);
	{
		const char *const n[] = { "a.gba", "b.gba", "Dir", "missing.gba", NULL };
		struct pp_fo_batch b = { FO_OP_MOVE, "Inbox", names, fo_names(names, sizeof names, n), "Top" };
		memset(&prog, 0, sizeof prog);
		CHECK_EQ(pp_fo_batch_run(&c, &b, &r), FO_OK);
		CHECK_EQ(r.done, 2); CHECK_EQ(r.refused, 2); CHECK_EQ(r.renamed, 0);
		CHECK_EQ(r.first_refusal, FO_EXISTS); CHECK_STR(r.first_name, "b.gba");
		CHECK_EQ(r.mixed, 1); /* name taken, then not found */
		CHECK(fo_exists("Top/a.gba")); CHECK(fo_exists("Top/Dir/sub/y.gba"));
		CHECK(fo_exists("Inbox/b.gba")); CHECK_EQ(fo_size("Top/b.gba"), 1);
		CHECK_EQ(atomic_load(&prog.items_done), 4); CHECK_EQ(atomic_load(&prog.batch_at), 4);
	}
	fo_mkdirs("Loose");
	{
		const char *const n[] = { "Roms", "Saves", "Loose", "PaperPlane", NULL };
		struct pp_fo_batch b = { FO_OP_MOVE, "", names, fo_names(names, sizeof names, n), "Top" };
		CHECK_EQ(pp_fo_batch_run(&c, &b, &r), FO_OK);
		CHECK_EQ(r.done, 1); CHECK_EQ(r.refused, 3); CHECK_EQ(r.first_refusal, FO_PROTECTED);
		CHECK_EQ(r.mixed, 0); /* all three protected */
		CHECK_STR(r.first_name, "Roms");
		CHECK(fo_exists("Roms/GBA/a.gba")); CHECK(fo_exists("Saves")); CHECK(fo_exists("PaperPlane/settings.txt"));
		CHECK(fo_exists("Top/Loose"));
		/* Into the folder they are in: each "already there". */
		const char *const m[] = { "a.gba", "Loose", NULL };
		struct pp_fo_batch same = { FO_OP_MOVE, "Top", names, fo_names(names, sizeof names, m), "Top" };
		CHECK_EQ(pp_fo_batch_run(&c, &same, &r), FO_OK);
		CHECK_EQ(r.done, 0); CHECK_EQ(r.refused, 2); CHECK_EQ(r.first_refusal, FO_SAME_PLACE);
	}

	/* Delete, protected ones among them: those stay, the rest go; one count for the progress. */
	{
		const char *const n[] = { "Saves", "Top", "PaperPlane", NULL };
		struct pp_fo_batch b = { FO_OP_DELETE, "", names, fo_names(names, sizeof names, n), NULL };
		memset(&prog, 0, sizeof prog);
		CHECK_EQ(pp_fo_batch_run(&c, &b, &r), FO_OK);
		CHECK_EQ(r.done, 1); CHECK_EQ(r.refused, 2);
		CHECK(!fo_exists("Top")); CHECK(fo_exists("Saves")); CHECK(fo_exists("PaperPlane/settings.txt"));
		CHECK(atomic_load(&prog.items_total) > 5);
		CHECK_EQ(atomic_load(&prog.items_done), atomic_load(&prog.items_total));
	}

	/* No space for the batch, though each would fit alone: nothing is written. */
	fo_mkdirs("Out");
	fo_file("Two/one.bin", 1 << 20);
	fo_file("Two/two.bin", 1 << 20);
	{
		const char *const n[] = { "one.bin", "two.bin", NULL };
		struct pp_fo_batch b = { FO_OP_COPY, "Two", names, fo_names(names, sizeof names, n), "Out" };
		pp_fo_hooks.free_bytes = (3u << 20) / 2;
		memset(&prog, 0, sizeof prog);
		CHECK_EQ(pp_fo_batch_run(&c, &b, &r), FO_NO_SPACE);
		CHECK_EQ(r.done, 0); CHECK_EQ(r.untouched, 2);
		CHECK(r.need > r.free); CHECK_EQ(r.free, (3u << 20) / 2);
		CHECK(!fo_exists("Out/one.bin")); CHECK(!fo_exists("Out/two.bin")); CHECK_EQ(fo_temps("Out"), 0);
		char made[300];
		CHECK_EQ(pp_fo_copy(&c, "Two/one.bin", "Out", made, sizeof made), FO_OK); /* one alone fits */
		pp_fo_hooks.free_bytes = UINT64_MAX;
		/* The card filling up during the second: the first stays, the second's partial file goes,
		 * the batch stops. */
		const char *const m[] = { "two.bin", "one.bin", "three.bin", NULL };
		fo_file("Two/three.bin", 10);
		struct pp_fo_batch b2 = { FO_OP_COPY, "Two", names, fo_names(names, sizeof names, m), "Out" };
		memset(&prog, 0, sizeof prog);
		pp_fo_hooks.fail_after = (1 << 20) + 1000;
		CHECK_EQ(pp_fo_batch_run(&c, &b2, &r), FO_NO_SPACE);
		pp_fo_hooks.fail_after = -1;
		CHECK_EQ(r.done, 1); CHECK_EQ(r.untouched, 2);
		CHECK(fo_same("Two/two.bin", "Out/two.bin"));
		CHECK(!fo_exists("Out/one (2).bin")); CHECK(!fo_exists("Out/three.bin")); CHECK_EQ(fo_temps("Out"), 0);
		CHECK(!fo_exists("PaperPlane/files-temp.txt"));
	}

	/* Cancel in the middle of the second item: the first stays, the second's partial file goes,
	 * the third is never started. */
	fo_file("Three/c1.bin", 3 * (1 << 20) + 17);
	fo_file("Three/c2.bin", 3 * (1 << 20));
	fo_file("Three/c3.bin", 10);
	fo_mkdirs("Dest");
	{
		const char *const n[] = { "c1.bin", "c2.bin", "c3.bin", NULL };
		struct pp_fo_batch b = { FO_OP_COPY, "Three", names, fo_names(names, sizeof names, n), "Dest" };
		pthread_t t;
		struct fo_canceller k = { &prog, &cancel, 3 * (1 << 20) + 18 };
		memset(&prog, 0, sizeof prog);
		pp_fo_hooks.chunk_delay_us = 20000;
		pthread_create(&t, NULL, fo_cancel_later, &k);
		CHECK_EQ(pp_fo_batch_run(&c, &b, &r), FO_CANCELLED);
		pthread_join(t, NULL);
		pp_fo_hooks.chunk_delay_us = 0;
		atomic_store(&cancel, 0);
		CHECK_EQ(r.done, 1); CHECK_EQ(r.untouched, 2);
		CHECK_EQ(atomic_load(&prog.batch_at), 2);
		CHECK(fo_same("Three/c1.bin", "Dest/c1.bin"));
		CHECK(!fo_exists("Dest/c2.bin")); CHECK(!fo_exists("Dest/c3.bin"));
		CHECK_EQ(fo_temps("Dest"), 0);
		CHECK(!fo_exists("PaperPlane/files-temp.txt"));
		/* Cancelled before it starts: nothing at all. */
		atomic_store(&cancel, 1);
		const char *const m[] = { "c3.bin", NULL };
		struct pp_fo_batch b2 = { FO_OP_DELETE, "Three", names, fo_names(names, sizeof names, m), NULL };
		CHECK_EQ(pp_fo_batch_run(&c, &b2, &r), FO_CANCELLED);
		atomic_store(&cancel, 0);
		CHECK(fo_exists("Three/c3.bin"));
	}

	/* Info: a file's size, date and read-only attribute; a folder counted. */
	{
		struct pp_fo_info in;
		struct pp_fo_tally t;
		char p[600];
		fo_path(p, sizeof p, "Three/c3.bin");
		struct timeval tv[2] = { { 1794571200, 0 }, { 1794571200, 0 } };
		CHECK_EQ(utimes(p, tv), 0);
		CHECK_EQ(pp_fo_info(&c, "Three/c3.bin", &in), FO_OK);
		CHECK_EQ(in.kind, FO_KIND_FILE); CHECK_EQ(in.size, 10); CHECK_EQ(in.mtime, 1794571200); CHECK_EQ(in.read_only, 0);
		chmod(p, 0444);
		CHECK_EQ(pp_fo_info(&c, "Three/c3.bin", &in), FO_OK); CHECK_EQ(in.read_only, 1);
		chmod(p, 0644);
		CHECK_EQ(pp_fo_info(&c, "Roms/GBA", &in), FO_OK); CHECK_EQ(in.kind, FO_KIND_DIR);
		CHECK_EQ(pp_fo_info(&c, "Roms/GBA/none", &in), FO_NOT_FOUND);
		CHECK_EQ(pp_fo_info(&c, "Roms/../..", &in), FO_BAD_PATH);
		/* Roms/GBA: a.gba 2000, b.gba 7, b (2).gba 3000, Dir/x.gba 100, Dir/sub/y.gba 50. */
		memset(&t, 0, sizeof t);
		CHECK_EQ(pp_fo_tally(&c, "Roms/GBA", &t), FO_OK);
		CHECK_EQ(atomic_load(&t.files), 5); CHECK_EQ(atomic_load(&t.dirs), 2);
		CHECK_EQ(atomic_load(&t.bytes), 2000 + 7 + 3000 + 100 + 50); CHECK_EQ(atomic_load(&t.other), 0);
		char link[600];
		fo_path(link, sizeof link, "Roms/GBA/Dir/to-top");
		CHECK_EQ(symlink(g_fo_root, link), 0);
		memset(&t, 0, sizeof t);
		CHECK_EQ(pp_fo_tally(&c, "Roms/GBA", &t), FO_OK);
		CHECK_EQ(atomic_load(&t.files), 5); CHECK_EQ(atomic_load(&t.other), 1); /* a link: counted, never followed */
		unlink(link);
		CHECK_EQ(pp_fo_tally(&c, "Roms/GBA/a.gba", &t), FO_NOT_DIR);
		atomic_store(&cancel, 1);
		memset(&t, 0, sizeof t);
		CHECK_EQ(pp_fo_tally(&c, "Roms/GBA", &t), FO_CANCELLED);
		atomic_store(&cancel, 0);
		CHECK_STR(pp_fo_errname(FO_EXISTS), "name_taken"); CHECK_STR(pp_fo_errshort(FO_EXISTS), "Name taken");
		CHECK_STR(pp_fo_errshort(FO_PROTECTED), "Protected");
		CHECK_STR(pp_fo_errname(99), "error");
	}
	fo_rm(g_fo_root);
}

/* fileops.c is PaperPlane's (src/features/fileops.pin). Its list of system folders is set by the program; the
 * menu's (main.c) is pp_system_folders(), which must be the chip's table, in the same order. Until set,
 * no Roms/<folder> is kept. And its listing order is the game lists' (pp_name_cmp). */
static void test_fileops_shared(void)
{
	int n = 0;
	pp_fo_system_folders = NULL;
	CHECK_EQ(pp_fo_protection("Roms/GBA"), FO_FREE);
	CHECK_EQ(pp_fo_protection("Roms"), FO_KEEP);
	pp_fo_system_folders = pp_system_folders();
	while (pp_system_folders()[n]) n++;
	CHECK(n == pp_system_count);
	for (int i = 0; i < n && i < pp_system_count; i++) {
		if (strcmp(pp_system_folders()[i], pp_systems[i].folder)) {
			fprintf(stderr, "system folder %d: %s, systems.c %s\n", i, pp_system_folders()[i], pp_systems[i].folder);
			CHECK(0);
		}
		CHECK_EQ(pp_fo_protection(pp_systems[i].folder), FO_FREE); /* only under Roms/ */
	}
	CHECK_EQ(pp_fo_protection("Roms/GBA"), FO_KEEP);
	CHECK_EQ(pp_fo_protection("Roms/gba"), FO_KEEP);
	CHECK_EQ(pp_fo_protection("Roms/GBA/x.gba"), FO_FREE);
	CHECK_EQ(pp_fo_protection("Roms/Other"), FO_FREE);
	snprintf(g_fo_root, sizeof g_fo_root, "/tmp/pp-fo-sort-%d", (int)getpid());
	mkdir(g_fo_root, 0755);
	static const char *const names[] = { "Game 10", "game 2", "Game 1", "a", "B", "b2", "b10", "Zelda", "007", "7", "x.gba" };
	char p[600];
	for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
		fo_path(p, sizeof p, names[i]);
		int fd = open(p, O_WRONLY | O_CREAT, 0644);
		if (fd >= 0) close(fd);
	}
	struct pp_fo_ctx c = { g_fo_root, NULL, NULL };
	struct pp_fo_list l;
	CHECK(pp_fo_list(&c, "", &l) == FO_OK);
	for (size_t i = 1; i < l.count; i++) CHECK(pp_name_cmp(l.pool + l.e[i - 1].off, l.pool + l.e[i].off) <= 0);
	CHECK(l.count == sizeof names / sizeof names[0]);
	pp_fo_list_free(&l);
	for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
		fo_path(p, sizeof p, names[i]);
		unlink(p);
	}
	rmdir(g_fo_root);
}

void test_fileops(void)
{
	test_fileops_shared();
	test_fileops_rules();
	test_fileops_ops();
	test_fileops_batch();
}
