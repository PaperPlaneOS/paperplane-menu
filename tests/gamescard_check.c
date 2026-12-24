/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The games card (src/features/gamescard.c) on real file systems: loop devices as the card in the second slot and as
 * GAMES, in a privileged arm64 Linux container (tests/run_tests_linux.sh gamescard). Each case is a run of its own:
 * gamescard_check CASE, or all of them without one. Its files live in the container only. */
#include <errno.h>
#include <fcntl.h>
#include <linux/loop.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#include <unistd.h>

#include "gamescard.h"
#include "port_mounts.h"
#include "pp.h"
#include "worker.h"

#define GAMES "/mnt/games"
#define CARD "/run/paperplane-gamescard"
#define SLOT "/dev/mmcblk1"
#define EXFAT_MAGIC 0x2011BAB0

static int g_failed;
#define CHECK(c) do { if (!(c)) { printf("FAILED %s:%d: %s (errno %s)\n", __FILE__, __LINE__, #c, strerror(errno)); g_failed = 1; } } while (0)

/* What the card's code takes from the rest of the menu. */
void pp_worker_wake_ui(void) {}

static void sh(const char *fmt, ...)
{
	char cmd[900];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(cmd, sizeof cmd, fmt, ap);
	va_end(ap);
	if (system(cmd) != 0) { printf("FAILED: %s\n", cmd); exit(1); }
}

static int there(const char *path) { return access(path, F_OK) == 0; }

/* image as the block device node. */
static void attach(const char *image, const char *node, int read_only)
{
	char loop[40];
	struct stat st;
	int ctl = open("/dev/loop-control", O_RDWR), n = ioctl(ctl, LOOP_CTL_GET_FREE);
	close(ctl);
	snprintf(loop, sizeof loop, "/dev/loop%d", n);
	mknod(loop, S_IFBLK | 0600, makedev(7, n)); /* the container's /dev has those of its start only */
	int fd = open(loop, O_RDWR), im = open(image, read_only ? O_RDONLY : O_RDWR);
	struct loop_info64 li = { .lo_flags = LO_FLAGS_AUTOCLEAR | (read_only ? LO_FLAGS_READ_ONLY : 0) };
	if (fd < 0 || im < 0 || ioctl(fd, LOOP_SET_FD, im) != 0 || ioctl(fd, LOOP_SET_STATUS64, &li) != 0 || fstat(fd, &st)) {
		printf("FAILED: loop %s: %s\n", image, strerror(errno));
		exit(1);
	}
	close(im);
	unlink(node);
	if (mknod(node, S_IFBLK | 0600, st.st_rdev) != 0) exit(1);
	/* fd stays open for the run: the loop goes at its last close. */
}

static void le(unsigned char *b, unsigned long long v, int n) { while (n--) { *b++ = v & 255; v >>= 8; } }

/* A smallest exFAT volume: 8 MiB, 4 KiB clusters, the bitmap and an empty root; the case table is the kernel's own. */
static void mkfs_exfat(const char *image)
{
	enum { SECTORS = 16384, FAT_AT = 128, FAT_LEN = 32, HEAP = 256, PER_CLUSTER = 8 };
	unsigned char *b = calloc(SECTORS, 512), *fat = b + FAT_AT * 512, *heap = b + HEAP * 512;
	const unsigned clusters = (SECTORS - HEAP) / PER_CLUSTER;
	memcpy(b, "\xEB\x76\x90" "EXFAT   ", 11);
	le(b + 72, SECTORS, 8);
	le(b + 80, FAT_AT, 4); le(b + 84, FAT_LEN, 4); le(b + 88, HEAP, 4); le(b + 92, clusters, 4);
	le(b + 96, 3, 4);
	le(b + 100, 0x1234ABCD, 4);
	le(b + 104, 0x0100, 2);
	b[108] = 9; b[109] = 3; b[110] = 1; b[111] = 0x80;
	b[510] = 0x55; b[511] = 0xAA;
	for (int s = 1; s <= 8; s++) { b[s * 512 + 510] = 0x55; b[s * 512 + 511] = 0xAA; }
	unsigned sum = 0;
	for (int i = 0; i < 11 * 512; i++)
		if (i != 106 && i != 107 && i != 112) sum = (sum >> 1 | sum << 31) + b[i];
	for (int i = 0; i < 128; i++) le(b + 11 * 512 + i * 4, sum, 4);
	memcpy(b + 12 * 512, b, 12 * 512);
	le(fat, 0xFFFFFFF8, 4); le(fat + 4, 0xFFFFFFFF, 4); le(fat + 8, 0xFFFFFFFF, 4); le(fat + 12, 0xFFFFFFFF, 4);
	heap[0] = 3;
	unsigned char *root = heap + PER_CLUSTER * 512;
	root[0] = 0x81;
	le(root + 20, 2, 4);
	le(root + 24, (clusters + 7) / 8, 8);
	FILE *f = fopen(image, "w");
	if (!f || fwrite(b, 512, SECTORS, f) != SECTORS || fclose(f)) exit(1);
	free(b);
}

/* A card's image with these folders and files (words of mkdir -p and touch) put on it by the kernel. */
static void card(const char *image, const char *fs, const char *dirs, const char *files)
{
	if (!strcmp(fs, "exfat")) mkfs_exfat(image);
	else sh("truncate -s 40M %s && mkfs.vfat -F 32 %s >/dev/null", image, image);
	sh("mkdir -p /tmp/m && mount -t %s -o loop %s /tmp/m && cd /tmp/m && mkdir -p %s && touch %s && cd / && umount /tmp/m",
	   fs, image, dirs, files);
}

static unsigned long digest(const char *image)
{
	unsigned long h = 5381;
	FILE *f = fopen(image, "r");
	int c;
	while ((c = getc(f)) != EOF) h = h * 33 ^ (unsigned)c;
	fclose(f);
	return h;
}

static void setup(void)
{
	setenv("PAPERPLANE_RUN", "/tmp", 1);
	sh("rm -f " SLOT "* && mkdir -p " GAMES " " CARD);
	card("/tmp/games.img", "vfat", "Roms/GBA Saves Bios PaperPlane", "Roms/GBA/system.gba Bios/system.bin");
	attach("/tmp/games.img", "/dev/games", 0);
	if (mount("/dev/games", GAMES, "vfat", MS_NOATIME, "utf8,iocharset=ascii") != 0) exit(1);
}

static void result_is(const char *want)
{
	char line[400] = "", key[80];
	FILE *f = fopen("/tmp/games_card", "r");
	if (f) { if (!fgets(line, sizeof line, f)) line[0] = 0; fclose(f); }
	snprintf(key, sizeof key, "result=%s ", want);
	if (strncmp(line, key, strlen(key))) { printf("FAILED: %s, not %s\n", line, want); g_failed = 1; }
}

static void nothing_mounted(void)
{
	CHECK(there(GAMES "/Roms/GBA/system.gba"));
	CHECK(umount2(CARD, 0) != 0 && errno == EINVAL);
	CHECK(umount2(GAMES, 0) == 0);
}

/* A partitioned exFAT card: the first partition with games is used, those before it stay as they were. */
static void case_exfat(void)
{
	struct statfs s;
	sh("truncate -s 1M /tmp/table.img");
	card("/tmp/p1.img", "vfat", "extlinux", "extlinux/a");
	card("/tmp/p3.img", "exfat", "Roms/GBA", "Roms/GBA/card.gba");
	const unsigned long p1 = digest("/tmp/p1.img");
	attach("/tmp/table.img", SLOT, 0);
	attach("/tmp/p1.img", SLOT "p1", 0);
	attach("/tmp/table.img", SLOT "p2", 0);
	attach("/tmp/p3.img", SLOT "p3", 0);
	CHECK(pp_gc_expected(GAMES) == 1);
	CHECK(pp_gc_start(GAMES) == 1);
	result_is("used");
	CHECK(statfs(GAMES "/Roms", &s) == 0 && s.f_type == EXFAT_MAGIC);
	CHECK(there(GAMES "/Roms/GBA/card.gba") && !there(GAMES "/Roms/GBA/system.gba"));
	CHECK(there(GAMES "/roms/gba/CARD.GBA")); /* no case, as on GAMES */
	CHECK(there(GAMES "/Bios/system.bin"));
	CHECK(there(CARD "/Saves") && there(CARD "/States") && there(CARD "/Screenshots") && !there(CARD "/Bios"));
	sh("echo sram >" GAMES "/Saves/a.srm");
	pp_gc_sync();
	CHECK(there(CARD "/Saves/a.srm"));
	pp_gc_remember(GAMES);
	CHECK(there(GAMES "/PaperPlane/games-card.txt") && !there(CARD "/PaperPlane"));
	CHECK(pp_gc_start(GAMES) == 1); /* the menu started again: everything is in place */
	result_is("kept");
	struct pp_mnt_result r = pp_games_mounts_exit(GAMES);
	CHECK(r.unmounted == 4 && r.lazy == 0 && r.failed == 0);
	CHECK(there(GAMES "/Roms/GBA/system.gba") && !there(GAMES "/Saves/a.srm"));
	CHECK(pp_gc_start(GAMES) == 1); /* and after an exit */
	CHECK(there(GAMES "/Saves/a.srm"));
	pp_games_mounts_exit(GAMES);
	CHECK(umount2(CARD, 0) == 0);
	CHECK(umount2(GAMES, 0) == 0);
	CHECK(digest("/tmp/p1.img") == p1);
}

/* No partition table, FAT32, its own Bios and another firmware's spelling. */
static void case_fat(void)
{
	card("/tmp/c.img", "vfat", "roms/gba bios", "roms/gba/card.gba bios/card.bin");
	attach("/tmp/c.img", SLOT, 0);
	CHECK(pp_gc_start(GAMES) == 1);
	CHECK(there(GAMES "/Roms/GBA/card.gba") && there(GAMES "/Bios/card.bin") && !there(GAMES "/Bios/system.bin"));
	CHECK(pp_gc_makes_folders() == 0);
	pp_games_mounts_exit(GAMES);
	umount2(CARD, 0);
	nothing_mounted();
}

/* Marked as not unmounted: the repair runs on the unmounted card, then it is used. */
static void case_dirty(void)
{
	card("/tmp/c.img", "vfat", "Roms", "Roms/.keep");
	sh("printf '\\001' | dd of=/tmp/c.img bs=1 seek=65 conv=notrunc 2>/dev/null");
	sh("printf '#!/bin/sh\\ngrep -q paperplane-gamescard /proc/mounts && exit 1\\necho \"$*\" >/tmp/repaired\\n"
	   "printf \"\\\\000\" | dd of=$2 bs=1 seek=65 conv=notrunc 2>/dev/null\\n' >/tmp/repair && chmod 755 /tmp/repair");
	setenv("PP_FATREPAIR", "/tmp/repair", 1);
	attach("/tmp/c.img", SLOT, 0);
	CHECK(pp_gc_start(GAMES) == 1);
	sh("[ \"$(cat /tmp/repaired)\" = 'SD2 " SLOT "' ]");
	pp_games_mounts_exit(GAMES);
	umount2(CARD, 0);
	nothing_mounted();
}

/* Cards that are not for games are left exactly as they were. */
static void case_not_ours(void)
{
	static const char *const cards[][3] = { { "exfat", "DCIM/100", "DCIM/a.jpg" }, { "vfat", "'Roms/Game Boy (GB)'", "Roms/a.txt" } };
	for (int i = 0; i < 2; i++) {
		card("/tmp/c.img", cards[i][0], cards[i][1], cards[i][2]);
		const unsigned long before = digest("/tmp/c.img");
		attach("/tmp/c.img", SLOT, 0);
		CHECK(pp_gc_start(GAMES) == 0);
		result_is("no_roms");
		sync();
		CHECK(digest("/tmp/c.img") == before);
	}
	nothing_mounted();
}

static void case_read_only(void)
{
	card("/tmp/c.img", "exfat", "Roms/GBA", "Roms/GBA/card.gba");
	const unsigned long before = digest("/tmp/c.img");
	attach("/tmp/c.img", SLOT, 1);
	CHECK(pp_gc_start(GAMES) == 0);
	result_is("read_only");
	CHECK(digest("/tmp/c.img") == before);
	nothing_mounted();
}

/* One folder that cannot be mounted: none is, so no save goes to the other card. */
static void case_all_or_none(void)
{
	card("/tmp/c.img", "exfat", "Roms/GBA", "Roms/GBA/card.gba States");
	attach("/tmp/c.img", SLOT, 0);
	CHECK(pp_gc_start(GAMES) == 0);
	result_is("folders");
	CHECK(pp_gc_in_use() == 0);
	nothing_mounted();
}

/* Cut in the middle of its structures: refused, the start goes on. */
static void case_damaged(void)
{
	card("/tmp/c.img", "exfat", "Roms/GBA", "Roms/GBA/card.gba");
	sh("dd if=/dev/urandom of=/tmp/c.img bs=512 seek=1 count=400 conv=notrunc 2>/dev/null");
	attach("/tmp/c.img", SLOT, 0);
	CHECK(pp_gc_start(GAMES) == 0);
	result_is("cannot_mount");
	nothing_mounted();
}

static const struct { const char *name; void (*run)(void); } g_cases[] = {
	{ "exfat", case_exfat }, { "fat", case_fat }, { "dirty", case_dirty }, { "not_ours", case_not_ours },
	{ "read_only", case_read_only }, { "all_or_none", case_all_or_none }, { "damaged", case_damaged },
};

int main(int argc, char **argv)
{
	int bad = 0;
	for (size_t i = 0; i < sizeof g_cases / sizeof *g_cases; i++) {
		if (argc > 1 && strcmp(argv[1], g_cases[i].name)) continue;
		fflush(stdout);
		pid_t p = fork();
		if (p == 0) {
			setup();
			g_cases[i].run();
			fflush(stdout);
			_exit(g_failed);
		}
		int st = 0;
		waitpid(p, &st, 0);
		printf("gamescard %s: %s\n", g_cases[i].name, st ? "FAILED" : "ok");
		bad |= st != 0;
		if (st) sh("umount " GAMES "/* 2>/dev/null; umount " CARD " " GAMES " 2>/dev/null; true");
	}
	return bad;
}
