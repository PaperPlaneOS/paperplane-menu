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
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/sysmacros.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include "folders.h"
#include "gamescard.h"
#include "names_rename.h"
#include "netapps.h"
#include "port_mounts.h"
#include "pp.h"
#include "recent.h"
#include "saves_layout.h"
#include "worker.h"

#define GAMES "/mnt/games"
#define CARD "/run/paperplane-gamescard"
#define SLOT "/dev/mmcblk1"
#define EXFAT_MAGIC 0x2011BAB0
#define EXT4_MAGIC 0xEF53

static int g_failed;
#define CHECK(c) do { if (!(c)) { printf("FAILED %s:%d: %s (errno %s)\n", __FILE__, __LINE__, #c, strerror(errno)); g_failed = 1; } } while (0)

/* What the card's code takes from the rest of the menu. */
int pp_netapp_read(enum pp_netapp app) { return app < 0; }
void pp_netapps_card_stop(void) {}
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

/* image as the block device node; its loop goes when the descriptor returned is closed and nothing has it mounted. */
static int attach(const char *image, const char *node, int read_only)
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
	return fd;
}

static void le(unsigned char *b, unsigned long long v, int n) { while (n--) { *b++ = v & 255; v >>= 8; } }

/* A smallest exFAT volume: 8 MiB, 4 KiB clusters, the bitmap and an empty root; the case table is the kernel's own. */
static unsigned g_serial = 0x1234ABCD;
static void mkfs_exfat(const char *image)
{
	enum { SECTORS = 16384, FAT_AT = 128, FAT_LEN = 32, HEAP = 256, PER_CLUSTER = 8 };
	unsigned char *b = calloc(SECTORS, 512), *fat = b + FAT_AT * 512, *heap = b + HEAP * 512;
	const unsigned clusters = (SECTORS - HEAP) / PER_CLUSTER;
	memcpy(b, "\xEB\x76\x90" "EXFAT   ", 11);
	le(b + 72, SECTORS, 8);
	le(b + 80, FAT_AT, 4); le(b + 84, FAT_LEN, 4); le(b + 88, HEAP, 4); le(b + 92, clusters, 4);
	le(b + 96, 3, 4);
	le(b + 100, g_serial, 4);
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
	else if (!strcmp(fs, "ext4")) sh("truncate -s 40M %s && mkfs.ext4 -q -F %s", image, image);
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

static struct pp_gc_news g_news;
static int start(void) { return pp_gc_start(GAMES, &g_news); }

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
	CHECK(start() == 1);
	result_is("used");
	CHECK(statfs(GAMES "/Roms", &s) == 0 && s.f_type == EXFAT_MAGIC);
	CHECK(there(GAMES "/Roms/GBA/card.gba") && !there(GAMES "/Roms/GBA/system.gba"));
	CHECK(there(GAMES "/roms/gba/CARD.GBA")); /* no case, as on GAMES */
	CHECK(there(GAMES "/Bios/system.bin"));
	CHECK(there(CARD "/Saves") && there(CARD "/States") && there(CARD "/Screenshots") && !there(CARD "/Bios"));
	sh("echo sram >" GAMES "/Saves/a.srm");
	pp_gc_sync(GAMES);
	CHECK(there(CARD "/Saves/a.srm"));
	pp_gc_remember(GAMES);
	CHECK(there(GAMES "/PaperPlane/games-card.txt") && !there(CARD "/PaperPlane"));
	CHECK(start() == 1); /* the menu started again after a crash, everything still mounted */
	result_is("used");
	CHECK(there(GAMES "/Saves/a.srm"));
	struct pp_mnt_result r = pp_games_mounts_exit(GAMES);
	CHECK(r.unmounted == 8 && r.lazy == 0 && r.failed == 0); /* the card's four, and what lies under each */
	CHECK(there(GAMES "/Roms/GBA/system.gba") && !there(GAMES "/Saves/a.srm"));
	CHECK(start() == 1); /* and after an exit */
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
	CHECK(start() == 1);
	CHECK(there(GAMES "/Roms/GBA/card.gba") && there(GAMES "/Bios/card.bin") && !there(GAMES "/Bios/system.bin"));
	CHECK(!there(CARD "/Roms/snes"));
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
	CHECK(start() == 1);
	sh("[ \"$(cat /tmp/repaired)\" = 'SD2 " SLOT "' ]");
	pp_games_mounts_exit(GAMES);
	umount2(CARD, 0);
	nothing_mounted();
}

/* Cards that are not for games are left exactly as they were. */
static void case_not_ours(void)
{
	static const char *const cards[][3] = { { "exfat", "DCIM/100", "DCIM/a.jpg" }, { "vfat", "Roms/Saturn", "Roms/a.txt" },
	                                        { "ext4", "DCIM/100", "DCIM/a.jpg" } };
	for (int i = 0; i < (int)(sizeof cards / sizeof cards[0]); i++) {
		card("/tmp/c.img", cards[i][0], cards[i][1], cards[i][2]);
		const unsigned long before = digest("/tmp/c.img");
		attach("/tmp/c.img", SLOT, 0);
		CHECK(start() == 0);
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
	CHECK(start() == 0);
	result_is("read_only");
	CHECK(digest("/tmp/c.img") == before);
	nothing_mounted();
}

/* One folder that cannot be mounted: none is, so no save goes to the other card. */
static void case_all_or_none(void)
{
	card("/tmp/c.img", "exfat", "Roms/GBA", "Roms/GBA/card.gba States");
	attach("/tmp/c.img", SLOT, 0);
	CHECK(start() == 0);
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
	CHECK(start() == 0);
	result_is("cannot_mount");
	nothing_mounted();
}

/* ---- while the menu runs ---- */

static struct pp_gc_news settle(void)
{
	pp_gc_settle(GAMES, &g_news);
	return g_news;
}

/* What the menu's loop would do about the slot (main.c gc_tick and gc_in_game), done. */
static enum pp_gc_do look(int in_game)
{
	struct pp_gc_slot s;
	pp_gc_slot(&s);
	const enum pp_gc_do d = pp_gc_next(&s, in_game, 0);
	if (d == GC_DO_SETTLE) settle();
	else if (d == GC_DO_REJOIN) pp_gc_rejoin(GAMES);
	return d;
}

static void pull(void) { sh("rm -f " SLOT "*"); }
static int writable(const char *path)
{
	int fd = open(path, O_WRONLY | O_CREAT, 0644);
	if (fd >= 0) close(fd);
	return fd >= 0;
}
static int mounts_of(const char *path)
{
	char line[1200], at[600];
	int n = 0;
	FILE *f = fopen("/proc/mounts", "r");
	while (fgets(line, sizeof line, f))
		if (sscanf(line, "%*s %599s", at) == 1 && !strcmp(at, path)) n++;
	fclose(f);
	return n;
}

/* The systems' folders at the top, saves beside the games: the whole card lies over Roms, on every file system. */
static void case_top(void)
{
	static const char *const kinds[] = { "exfat", "vfat", "ext4" };
	for (int k = 0; k < (int)(sizeof kinds / sizeof kinds[0]); k++) {
		card("/tmp/c.img", kinds[k], "snes gba psx bios ports themes", "snes/a.sfc snes/a.srm bios/card.bin ports/x.sh");
		int fd = attach("/tmp/c.img", SLOT, 0);
		CHECK(look(0) == GC_DO_SETTLE && pp_gc_in_use());
		CHECK(there(GAMES "/Roms/snes/a.sfc") && there(GAMES "/Bios/card.bin") && !there(GAMES "/Roms/nes"));
		CHECK(writable(GAMES "/Saves/a.srm") && there(CARD "/Saves/a.srm") && there(GAMES "/Roms/Saves/a.srm"));
		CHECK(pp_gc_park(GAMES) == 0 && !there(GAMES "/Roms/snes"));
		settle();
		CHECK(there(GAMES "/Roms/snes/a.sfc") && there(GAMES "/Saves/a.srm"));
		struct pp_mnt_result r = pp_games_mounts_exit(GAMES);
		CHECK(r.unmounted == 10 && r.lazy == 0 && r.failed == 0);
		CHECK(umount2(CARD, 0) == 0);
		pull();
		look(0);
		close(fd);
	}
	nothing_mounted();
}

static int marked(const char *image, off_t at, int bit)
{
	unsigned char b = 0;
	int fd = open(image, O_RDONLY);
	CHECK(pread(fd, &b, 1, at) == 1);
	close(fd);
	return (b & bit) != 0;
}

/* path, below GAMES, has this text (each file's says what it is). */
static void holds(const char *path, const char *text)
{
	char at[300], got[80] = "";
	snprintf(at, sizeof at, GAMES "/%s", path);
	FILE *f = fopen(at, "r");
	if (f) { if (!fgets(got, sizeof got, f)) got[0] = 0; fclose(f); }
	if (strcmp(got, text)) { printf("FAILED: %s has \"%s\", not \"%s\"\n", path, got, text); g_failed = 1; }
}

/* text into path, below GAMES, as if written so many seconds ago. */
static void put_aged(const char *path, const char *text, int s)
{
	sh("cd " GAMES " && printf '%s' >'%s' && touch -d @$(($(date +%%s) - %d)) '%s'", text, path, s, path);
}

/* The folders a launch of rom gets, with the core whose states may be loose. */
static void launch_uses(const char *key, const char *rom, const char *saves, const char *states)
{
	char own[600], st[600], want[600];
	const struct pp_system *sys = pp_systems;
	while (strcmp(sys->key, key)) sys++;
	CHECK(pp_saves_dirs(GAMES, sys, pp_emu_of_core(key, pp_loose_core(key)), rom, own, sizeof own, st, sizeof st) == 0);
	snprintf(want, sizeof want, GAMES "/%s", saves);
	if (strcmp(own, want)) { printf("FAILED: %s saves in %s\n", rom, own); g_failed = 1; }
	snprintf(want, sizeof want, GAMES "/%s", states);
	if (strcmp(st, want)) { printf("FAILED: %s states in %s\n", rom, st); g_failed = 1; }
}

static void follows(const char *path, const char *now)
{
	char p[600], want[600];
	snprintf(p, sizeof p, GAMES "/%s", path);
	snprintf(want, sizeof want, GAMES "/%s", now);
	CHECK(pp_path_follow(GAMES, p, sizeof p) == (strcmp(path, now) != 0));
	CHECK(!strcmp(p, want));
}

/* States on an ext4 card of ours: a name in another case is another game's file, and a link is told from its place. */
static void case_ext4_states(void)
{
	static struct pp_roms roms;
	static struct pp_recent list;
	card("/tmp/c.img", "ext4", "Roms/gba Saves/GBC Saves/gba States/gba/gpSP States/GBC States/shelf PaperPlane",
	     "Roms/gba/Game.gba Roms/gba/game.gba PaperPlane/retroarch-append.cfg");
	int fd = attach("/tmp/c.img", SLOT, 0);
	CHECK(start() == 1);
	/* Before the move: each game its own newest. */
	put_aged("States/gba/Case.state.auto", "Case loose", 10);
	put_aged("States/gba/gpSP/case.state.auto", "case own", 50);
	launch_uses("GBA", "/r/Case.gba", "Saves/gba", "States/gba");
	launch_uses("GBA", "/r/case.gba", "Saves/gba", "States/gba/gpSP");

	put_aged("States/gba/Game.state.auto", "Game", 10);
	put_aged("States/gba/Game.state1", "Game 1", 10);
	put_aged("States/gba/game.state.auto", "game", 20);
	put_aged("States/gba/gpSP/GAME.state.auto", "GAME", 30);
	put_aged("States/gba/Both.state", "Both loose", 10);
	put_aged("States/gba/Both.state1", "Both loose 1", 10);
	put_aged("States/gba/gpSP/Both.state", "Both own", 50);
	put_aged("States/shelf/Link.state", "Link", 10);
	put_aged("States/gba/Link.state1", "Link 1", 10);
	put_aged("States/shelf/Far.state.auto", "Far", 10);
	sh("cd " GAMES "/States && ln -s ../shelf/Link.state gba/Link.state && ln -s shelf nes");
	CHECK(pp_roms_read(GAMES, NULL, &roms) == 0 && pp_rename_due(GAMES, &roms));
	pp_rename_run(GAMES);
	holds("States/gba/gpSP/Case.state.auto", "Case loose");
	holds("States/gba/gpSP/case.state.auto", "case own");
	holds("States/gba/gpSP/Game.state.auto", "Game");
	holds("States/gba/gpSP/Game.state1", "Game 1");
	holds("States/gba/gpSP/game.state.auto", "game");
	holds("States/gba/gpSP/GAME.state.auto", "GAME");
	holds("States/gba/Both.state", "Both loose");
	holds("States/gba/Both.state1", "Both loose 1");
	holds("States/gba/gpSP/Both.state", "Both own");
	holds("States/gba/Link.state", "Link");
	holds("States/gba/Link.state1", "Link 1");
	holds("States/nes/Far.state.auto", "Far");
	CHECK(!there(GAMES "/States/shelf/FCEUmm"));
	CHECK(!pp_rename_due(GAMES, &roms));
	launch_uses("GBA", "/r/Both.gba", "Saves/gba", "States/gba");
	launch_uses("GBA", "/r/both.gba", "Saves/gba", "States/gba/gpSP");
	launch_uses("GBA", "/r/Link.gba", "Saves/gba", "States/gba");
	launch_uses("NES", "/r/Far.nes", "Saves/nes", "States/nes");
	follows("States/gba/Game.state.auto", "States/gba/gpSP/Game.state.auto");
	follows("States/gba/game.state.auto", "States/gba/gpSP/game.state.auto");
	follows("States/gba/Both.state", "States/gba/Both.state");

	/* The names of 0.1.0, which FAT finds in either case: the newer files' side here. */
	put_aged("Saves/GBC/Old.srm", "old save", 50);
	put_aged("States/GBC/Old.state.auto", "old state", 50);
	launch_uses("GBC", "/r/Old.gbc", "Saves/GBC", "States/GBC");
	sh("mkdir -p " GAMES "/Saves/gbc " GAMES "/States/gbc");
	launch_uses("GBC", "/r/Old.gbc", "Saves/GBC", "States/GBC");
	launch_uses("GBC", "/r/New.gbc", "Saves/gbc", "States/gbc/Gambatte");
	put_aged("Saves/gbc/Old.srm", "new save", 10);
	put_aged("States/gbc/Gambatte/Old.state.auto", "new state", 10);
	launch_uses("GBC", "/r/Old.gbc", "Saves/gbc", "States/gbc/Gambatte");
	holds("Saves/GBC/Old.srm", "old save");
	holds("States/GBC/Old.state.auto", "old state");

	/* Recent games: an entry of the one game is not the other's. */
	list.n = 1;
	list.e[0].card = pp_gc_card();
	snprintf(list.e[0].rom, sizeof list.e[0].rom, GAMES "/Roms/gba/Game.gba");
	CHECK(pp_recent_find(&list, GAMES "/Roms/gba/Game.gba", pp_gc_card()) == 0);
	CHECK(pp_recent_find(&list, GAMES "/Roms/gba/game.gba", pp_gc_card()) == -1);

	pp_games_mounts_exit(GAMES);
	CHECK(umount2(CARD, 0) == 0);
	pull();
	look(0);
	close(fd);
	nothing_mounted();
}

/* An empty card: not written to before the answer; then its folders; and off again: unmounted, marked clean, free. */
static void case_empty(void)
{
	static const struct { const char *fs; off_t mark; int bit; int set; } kinds[] = {
		{ "exfat", 106, 2, 0 }, { "vfat", 65, 1, 0 }, { "ext4", 1082, 1, 1 } };
	struct pp_gc_news n;
	for (int k = 0; k < (int)(sizeof kinds / sizeof kinds[0]); k++) {
		card("/tmp/c.img", kinds[k].fs, "'System Volume Information'", ".DS_Store");
		const unsigned long before = digest("/tmp/c.img");
		int fd = attach("/tmp/c.img", SLOT, 0);
		look(0);
		CHECK(pp_gc_asks() && pp_gc_offered() && !pp_gc_in_use() && mounts_of(CARD) == 0);
		sync();
		CHECK(digest("/tmp/c.img") == before);
		pp_gc_use(GAMES, 1, &n);
		CHECK(pp_gc_in_use() && !pp_gc_asks() && n.change == GC_C_CARD);
		CHECK(there(GAMES "/Roms/n64") && there(CARD "/Bios") && there(GAMES "/Bios/system.bin"));
		CHECK(writable(GAMES "/Saves/a.srm"));
		pp_gc_use(GAMES, 0, &n);
		CHECK(!pp_gc_in_use() && pp_gc_offered() && n.change == GC_C_CARD && n.notice == GC_N_NONE);
		CHECK(mounts_of(CARD) == 0 && mounts_of(GAMES "/Saves") == 0 && !there(GAMES "/Saves/a.srm"));
		CHECK(marked("/tmp/c.img", kinds[k].mark, kinds[k].bit) == kinds[k].set);
		int own = open(SLOT, O_RDWR | O_EXCL);
		CHECK(own >= 0);
		close(own);
		look(0);
		CHECK(!pp_gc_in_use());
		pp_gc_use(GAMES, 1, &n);
		CHECK(there(GAMES "/Saves/a.srm"));
		int held = open(GAMES "/Saves/a.srm", O_WRONLY); /* something of the user's still has it open */
		pp_gc_use(GAMES, 0, &n);
		CHECK(!pp_gc_in_use() && mounts_of(CARD) == 0 && !there(GAMES "/Saves/a.srm"));
		CHECK(write(held, "late", 4) == 4);
		close(held);
		CHECK(!there(GAMES "/Saves/a.srm"));
		pull();
		look(0);
		CHECK(!pp_gc_offered());
		close(fd);
		sh("rm -f " GAMES "/PaperPlane/games-card.txt");
		pp_gc_expected(GAMES);
	}
	nothing_mounted();
}

/* ext4: mounted and used; a copy made while mounted has a journal needing recovery, repaired before the rw mount;
 * a dirty card that is not ours is never written to by the read-only probe (norecovery). */
static void case_ext4(void)
{
	struct statfs s;
	card("/tmp/c.img", "ext4", "Roms/GBA saves states screenshots",
	     "Roms/GBA/card.gba saves/old.srm states/old.state screenshots/shot.png");
	int fd = attach("/tmp/c.img", SLOT, 0);
	CHECK(start() == 1);
	result_is("used");
	CHECK(statfs(GAMES "/Roms", &s) == 0 && s.f_type == EXT4_MAGIC);
	CHECK(there(GAMES "/Roms/GBA/card.gba"));
	CHECK(there(GAMES "/Saves/old.srm") && there(GAMES "/States/old.state") && there(GAMES "/Screenshots/shot.png"));
	CHECK(!there(CARD "/Saves") && !there(CARD "/States") && !there(CARD "/Screenshots"));
	sh("echo sram >" GAMES "/Saves/a.srm");
	pp_gc_sync(GAMES);
	CHECK(there(CARD "/saves/a.srm"));
	CHECK(pp_gc_park(GAMES) == 0 && !there(GAMES "/Saves/a.srm"));
	settle();
	CHECK(pp_gc_in_use() && there(GAMES "/Saves/a.srm"));
	pp_games_mounts_exit(GAMES);
	CHECK(umount2(CARD, 0) == 0);
	pull();
	look(0);
	close(fd);

	sh("rm -f /tmp/d.img /tmp/dirty.img /tmp/repaired");
	card("/tmp/d.img", "ext4", "Roms/GBA", "Roms/GBA/card.gba");
	sh("mkdir -p /tmp/m && mount -t ext4 -o loop,rw /tmp/d.img /tmp/m && echo new >/tmp/m/Roms/GBA/new.gba && "
	   "sync && cp /tmp/d.img /tmp/dirty.img && umount /tmp/m");
	sh("printf '#!/bin/sh\\ngrep -q paperplane-gamescard /proc/mounts && exit 1\\necho \"$*\" >/tmp/repaired\\n' "
	   ">/tmp/repair && chmod 755 /tmp/repair");
	setenv("PP_FATREPAIR", "/tmp/repair", 1);
	attach("/tmp/dirty.img", SLOT, 0);
	CHECK(start() == 1);
	result_is("used");
	sh("[ \"$(cat /tmp/repaired)\" = 'SD2 " SLOT "' ]");
	CHECK(there(GAMES "/Roms/GBA/new.gba"));
	pp_games_mounts_exit(GAMES);
	CHECK(umount2(CARD, 0) == 0);
	pull();
	look(0);

	sh("rm -f /tmp/o.img /tmp/odirty.img /tmp/repaired");
	card("/tmp/o.img", "ext4", "DCIM/100", "DCIM/a.jpg");
	sh("mkdir -p /tmp/m && mount -t ext4 -o loop,rw /tmp/o.img /tmp/m && echo x >/tmp/m/DCIM/a.jpg && "
	   "sync && cp /tmp/o.img /tmp/odirty.img && umount /tmp/m");
	const unsigned long before = digest("/tmp/odirty.img");
	attach("/tmp/odirty.img", SLOT, 0);
	CHECK(start() == 0);
	result_is("no_roms");
	CHECK(!there("/tmp/repaired"));
	sync();
	CHECK(digest("/tmp/odirty.img") == before);
	pull();
	look(0);
	nothing_mounted();
}

/* Put in, taken out: GAMES's own folders are back, and nothing is left mounted. */
static void case_in_and_out(void)
{
	card("/tmp/c.img", "exfat", "Roms/GBA Bios", "Roms/GBA/card.gba Bios/card.bin");
	CHECK(look(0) == GC_DO_NOTHING);
	attach("/tmp/c.img", SLOT, 0);
	CHECK(look(0) == GC_DO_SETTLE && g_news.change == GC_C_CARD && g_news.notice == GC_N_NONE);
	CHECK(there(GAMES "/Roms/GBA/card.gba") && there(GAMES "/Bios/card.bin"));
	CHECK(pp_gc_card() == PP_GC_KEY(0x1234ABCD));
	CHECK(look(0) == GC_DO_NOTHING);
	pull();
	CHECK(look(0) == GC_DO_SETTLE && g_news.change == GC_C_CARD && g_news.notice == GC_N_REMOVED);
	CHECK(there(GAMES "/Roms/GBA/system.gba") && there(GAMES "/Bios/system.bin") && pp_gc_card() == 0);
	CHECK(mounts_of(GAMES "/Saves") == 0 && mounts_of(CARD) == 0);
	CHECK(look(0) == GC_DO_NOTHING);
	nothing_mounted();
}

/* A sleep: the card is free to be changed elsewhere, nothing can be written meanwhile, and what changed is noticed. */
static void case_sleep(void)
{
	static const char *const kinds[] = { "exfat", "vfat", "ext4" };
	for (int k = 0; k < (int)(sizeof kinds / sizeof kinds[0]); k++) {
		card("/tmp/c.img", kinds[k], "Roms/GBA", "Roms/GBA/card.gba");
		int fd = attach("/tmp/c.img", SLOT, 0);
		look(0);
		sh("echo sram >" GAMES "/Saves/a.srm");
		int held = open(GAMES "/Saves/a.srm", O_RDONLY); /* something still reads: the card stays, whole */
		CHECK(pp_gc_park(GAMES) == -1);
		CHECK(there(GAMES "/Saves/a.srm") && writable(GAMES "/States/s") && mounts_of(CARD) == 1);
		close(held);
		CHECK(pp_gc_park(GAMES) == 0);
		int own = open(SLOT, O_RDWR | O_EXCL); /* no mount has it */
		CHECK(own >= 0);
		close(own);
		CHECK(!there(GAMES "/Saves/a.srm") && !writable(GAMES "/Saves/late") && !writable(GAMES "/Roms/late"));
		CHECK(writable(GAMES "/PaperPlane/settings.txt"));
		CHECK(look(0) == GC_DO_SETTLE && g_news.change == GC_C_NONE && g_news.notice == GC_N_NONE);
		CHECK(there(GAMES "/Saves/a.srm"));
		CHECK(pp_gc_park(GAMES) == 0);
		sh("mount -t %s " SLOT " /tmp/m && head -c 100000 /dev/zero >/tmp/m/Roms/GBA/new.gba && umount /tmp/m", kinds[k]);
		CHECK(look(0) == GC_DO_SETTLE && g_news.change == GC_C_FILES);
		CHECK(there(GAMES "/Roms/GBA/new.gba"));
		CHECK(pp_gc_park(GAMES) == 0);
		pull();
		CHECK(look(0) == GC_DO_SETTLE && g_news.change == GC_C_CARD && g_news.notice == GC_N_REMOVED);
		CHECK(!there(GAMES "/Saves/late") && !there(GAMES "/Roms/late"));
		close(fd);
	}
	nothing_mounted();
}

/* exFAT's mark is off after each sync, so a card pulled then needs no repair; on again at the next write. */
static void case_mark(void)
{
	char byte[2] = "";
	card("/tmp/c.img", "exfat", "Roms/GBA", "Roms/GBA/card.gba");
	attach("/tmp/c.img", SLOT, 0);
	look(0);
	sh("echo sram | dd of=" GAMES "/Saves/a.srm conv=fsync 2>/dev/null");
	for (int synced = 0; synced < 2; synced++) {
		if (synced) CHECK(pp_gc_sync(GAMES) == GC_N_NONE);
		int fd = open("/tmp/c.img", O_RDONLY);
		CHECK(pread(fd, byte, 1, 106) == 1 && (byte[0] & 2) == (synced ? 0 : 2));
		close(fd);
	}
	CHECK(writable(GAMES "/Saves/b.srm"));
	pull();
	look(0);
	nothing_mounted();
}

/* Made read-only by the kernel: said once, never made writable by the sync, repaired at the next mount. */
static void case_turned_read_only(void)
{
	sh("printf '#!/bin/sh\\necho \"$*\" >/tmp/repaired\\n' >/tmp/repair && chmod 755 /tmp/repair && rm -f /tmp/repaired");
	setenv("PP_FATREPAIR", "/tmp/repair", 1);
	card("/tmp/c.img", "exfat", "Roms/GBA", "Roms/GBA/card.gba");
	attach("/tmp/c.img", SLOT, 0);
	look(0);
	sh("mount -o remount,ro " SLOT " " CARD);
	CHECK(pp_gc_sync(GAMES) == GC_N_READ_ONLY);
	CHECK(pp_gc_sync(GAMES) == GC_N_NONE);
	CHECK(!writable(GAMES "/Saves/a.srm"));
	CHECK(pp_gc_park(GAMES) == 0);
	settle();
	sh("[ \"$(cat /tmp/repaired)\" = 'SD2 " SLOT " force' ]");
	CHECK(writable(GAMES "/Saves/a.srm"));
	pull();
	look(0);
	nothing_mounted();
}

/* While a card's repair runs, after another one was pulled, a late write fails: it reaches neither card nor GAMES. */
static void case_covered_during_a_repair(void)
{
	sh("printf '#!/bin/sh\\nfor d in Saves States Roms Screenshots; do echo late >" GAMES "/$d/late && exit 9; done\\n"
	   "echo ok >/tmp/repaired\\n' >/tmp/repair && chmod 755 /tmp/repair && rm -f /tmp/repaired");
	setenv("PP_FATREPAIR", "/tmp/repair", 1);
	card("/tmp/a.img", "exfat", "Roms/GBA", "Roms/GBA/a.gba");
	card("/tmp/b.img", "vfat", "Roms/GBA", "Roms/GBA/b.gba");
	sh("printf '\\001' | dd of=/tmp/b.img bs=1 seek=65 conv=notrunc 2>/dev/null");
	attach("/tmp/a.img", SLOT, 0);
	look(0);
	pull();
	attach("/tmp/b.img", SLOT, 0);
	look(0);
	CHECK(there("/tmp/repaired"));
	CHECK(there(GAMES "/Roms/GBA/b.gba") && !there(GAMES "/Saves/late"));
	pull();
	look(0);
	CHECK(!there(GAMES "/Saves/late"));
	nothing_mounted();
}

/* ---- puts and pulls at random ---- */

/* GAMES and three cards for the slot, two of them alike but for the serial, each with a file that names it in Saves. A game writes saves under the name
 * of the card it started from, and says nothing when a write fails; the menu's own writer (a copy, a scraper) does the
 * same and is ended before a change, as main.c gc_quiet does. A pulled card goes on in a copy of its image, so what is
 * still written through its old mounts is lost, as on the real one. */
#define STEPS 250
#define CARDS 4 /* 0: GAMES */
static const char *const g_names[CARDS] = { "system", "a", "b", "c" };
static struct { int fd; char image[40]; } g_slot[CARDS];
static char g_all[STEPS * 2][60];
static int g_n_all, g_written[CARDS];

static int shown(void)
{
	char who[20] = "";
	FILE *f = fopen(GAMES "/Saves/who", "r");
	if (!f) return -1;
	if (fscanf(f, "%19s", who) != 1) who[0] = 0;
	fclose(f);
	for (int i = 0; i < CARDS; i++)
		if (!strcmp(who, g_names[i])) return i;
	return -1;
}

static pid_t writer(int card, const char *folder, int step)
{
	pid_t p = fork();
	if (p) return p;
	char path[200];
	for (int n = 0;; n++) {
		snprintf(path, sizeof path, GAMES "/%s/%s-%d-%d", folder, g_names[card], step, n % 4);
		int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
		if (fd >= 0) {
			if (write(fd, path, strlen(path)) > 0) fsync(fd);
			usleep(500); /* a save that is still open when the card changes */
			if (write(fd, path, strlen(path)) > 0) fsync(fd);
			close(fd);
		}
		usleep(500);
	}
}

static void stop(pid_t *p)
{
	if (*p <= 0) return;
	kill(*p, SIGKILL);
	waitpid(*p, NULL, 0);
	*p = 0;
}

static void copy_image(const char *from, const char *to)
{
	static char b[65536];
	const int in = open(from, O_RDONLY), out = open(to, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	const off_t size = lseek(in, 0, SEEK_END);
	if (out < 0 || size <= 0 || ftruncate(out, size) != 0) exit(1);
	for (off_t at = 0; (at = lseek(in, at, SEEK_DATA)) >= 0 && at < size;) {
		const ssize_t n = pread(in, b, sizeof b, at);
		if (n <= 0 || pwrite(out, b, (size_t)n, at) != n) exit(1);
		at += n;
	}
	close(in);
	close(out);
}

static void new_image(int card)
{
	char next[40];
	snprintf(next, sizeof next, "/tmp/r%d.img", g_n_all);
	copy_image(g_slot[card].image, next);
	snprintf(g_slot[card].image, sizeof g_slot[card].image, "%s", next);
	snprintf(g_all[g_n_all++], sizeof g_all[0], "%d %s", card, next);
}

/* Every file with a card's name is on that card alone. Without case: a pull can tear a long name off its entry. */
static void own_files_only(const char *dir, int card)
{
	char cmd[400], name[300];
	snprintf(cmd, sizeof cmd, "cd %s && ls Saves Roms 2>/dev/null | grep -- -", dir);
	FILE *f = popen(cmd, "r");
	while (fgets(name, sizeof name, f)) {
		const size_t n = strlen(g_names[card]);
		if (strncasecmp(name, g_names[card], n) || name[n] != '-') { printf("FAILED: on %s: %s", g_names[card], name); g_failed = 1; }
		else g_written[card]++;
	}
	pclose(f);
}

static void random_run(unsigned seed)
{
	static const char *const kinds[CARDS] = { "", "exfat", "vfat", "exfat" };
	int in = 0, lost = 0, back = 0, swapped = 0, slept = 0, switched = 0, off[CARDS] = { 0 };
	struct pp_gc_news n;
	pid_t game = 0, menu = 0;
	srand(seed);
	sh("printf '#!/bin/sh\\nexit 1\\n' >/tmp/repair && chmod 755 /tmp/repair");
	setenv("PP_FATREPAIR", "/tmp/repair", 1);
	sh("echo system >" GAMES "/Saves/who");
	for (int i = 1; i < CARDS; i++) {
		g_serial = 0x1000u + (unsigned)i;
		snprintf(g_slot[i].image, sizeof g_slot[i].image, "/tmp/first%d.img", i);
		card(g_slot[i].image, kinds[i], "Roms/GBA Saves", "Roms/GBA/x.gba");
		sh("mount -t %s -o loop %s /tmp/m && echo %s >/tmp/m/Saves/who && umount /tmp/m", kinds[i], g_slot[i].image, g_names[i]);
		new_image(i);
	}
	for (int step = 0; step < STEPS && !g_failed; step++) {
		const int what = rand() % 10;
		if (what < 3 && in) { /* pulled */
			pull();
			new_image(in);
			close(g_slot[in].fd);
			lost += game != 0;
			in = 0;
		} else if (what < 6 && !in) { /* put in */
			in = 1 + rand() % (CARDS - 1);
			g_slot[in].fd = attach(g_slot[in].image, SLOT, 0);
		} else if (what == 6) {
			if (game) stop(&game);
			else {
				look(0); /* main.c gc_ready */
				stop(&menu);
				game = writer(shown(), "Saves", step);
			}
		} else if (what == 7 && !game && !menu && shown() >= 0) {
			menu = writer(shown(), "Roms", step);
		} else if (what == 8 && !game) { /* a sleep, with the slot changed or not */
			stop(&menu);
			slept += pp_gc_park(GAMES) == 0;
			if (in && rand() % 2) {
				pull();
				new_image(in);
				close(g_slot[in].fd);
				in = rand() % CARDS;
				if (in) g_slot[in].fd = attach(g_slot[in].image, SLOT, 0);
			}
		}
		else if (what == 9 && !game && in) { /* Settings: on or off */
			stop(&menu);
			look(0);
			pp_gc_use(GAMES, off[in], &n);
			off[in] = !off[in];
			switched++;
		}
		if (rand() % 3 == 0) usleep(3000); /* a while before the kernel's message is read */
		if (game) {
			const int before = shown();
			if (look(1) == GC_DO_REJOIN) {
				struct pp_gc_slot s;
				pp_gc_slot(&s);
				back += !s.refused;
				swapped += s.refused;
				CHECK(s.refused || before < 0 || shown() == before);
			}
		} else {
			struct pp_gc_slot s;
			pp_gc_slot(&s);
			if (pp_gc_next(&s, 0, 0) == GC_DO_SETTLE) stop(&menu);
			look(0);
			const int want = off[in] ? 0 : in;
			CHECK(shown() == want);
			CHECK(!!pp_gc_card() == !!want);
		}
	}
	stop(&game);
	stop(&menu);
	pull();
	look(0);
	CHECK(shown() == 0 && mounts_of(GAMES "/Saves") == 0 && mounts_of(CARD) == 0);
	own_files_only(GAMES, 0);
	for (int i = 0; i < g_n_all; i++) {
		const int c = g_all[i][0] - '0';
		sh("mount -t %s -o loop,ro %s /tmp/m", kinds[c], g_all[i] + 2);
		own_files_only("/tmp/m", c);
		sh("umount /tmp/m");
	}
	printf("gamescard random %u: pulled in a game %d, back in it %d, another one %d, sleeps %d, switched %d; files system=%d a=%d b=%d c=%d\n",
	       seed, lost, back, swapped, slept, switched, g_written[0], g_written[1], g_written[2], g_written[3]);
	/* The three seeds below come past everything; another may not. */
	CHECK(seed > 3 || (lost && back && swapped && slept && switched && g_written[0] && g_written[1] && g_written[2] && g_written[3]));
	sh("rm -f /tmp/r*.img");
	umount2(GAMES, 0);
}
/* PP_GC_SEED: another run. */
static void case_random_1(void) { random_run((unsigned)atoi(pp_env("PP_GC_SEED", "1"))); }
static void case_random_2(void) { random_run(2); }
static void case_random_3(void) { random_run(3); }

/* A file as RetroArch writes a save (its patch 0015): beside it, synced, renamed and synced there. */
static void save_whole(const char *path, const char *text)
{
	char tmp[700];
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	const int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	CHECK(fd >= 0 && write(fd, text, strlen(text)) == (ssize_t)strlen(text) && fsync(fd) == 0 && close(fd) == 0);
	CHECK(pp_rename_synced(tmp, path) == 0);
}

/* The first games of every system: their folders are new, the games save, and the power goes right after. What the card has then is
 * what a copy of its image has. */
static void case_first_saves(void)
{
	static const char *const names[] = { "G", "Golden Sun (USA)", "Legend of Zelda, The - The Minish Cap (USA, Europe)",
	                                     "Pokemon - Mystery Dungeon - Red Rescue Team (USA, Australia) (Rev 1)" };
	static char files[1000][400];
	char dir[2][600];
	int n = 0, lost = 0;
	for (int i = 0; i < pp_system_count; i++) {
		CHECK(pp_saves_dirs(GAMES, &pp_systems[i], NULL, "G.rom", dir[0], sizeof dir[0], dir[1], sizeof dir[1]) == 0);
		for (int k = 0; k < 24; k++) {
			if (k / 2 > i % 12 || n == 1000) break;
			snprintf(files[n], sizeof files[n], "%.300s/%s %d-%d", dir[k & 1], names[i & 3], i, k);
			save_whole(files[n], files[n]);
			n++;
		}
	}
	sh("cp /tmp/games.img /tmp/cut.img && mkdir -p /tmp/m && mount -t vfat -o loop,ro,utf8 /tmp/cut.img /tmp/m");
	for (int i = 0; i < n; i++) {
		char at[500], got[400] = "";
		snprintf(at, sizeof at, "/tmp/m%s", files[i] + strlen(GAMES));
		FILE *f = fopen(at, "r");
		if (f) { if (!fgets(got, sizeof got, f)) got[0] = 0; fclose(f); }
		lost += strcmp(got, files[i]) != 0;
	}
	sh("umount /tmp/m && rm /tmp/cut.img");
	printf("gamescard first_saves: %d of %d not on the card\n", lost, n);
	CHECK(n > 100 && lost == 0);
	umount2(GAMES, 0);
}

static const struct { const char *name; void (*run)(void); } g_cases[] = {
	{ "exfat", case_exfat }, { "fat", case_fat }, { "ext4", case_ext4 }, { "ext4_states", case_ext4_states }, { "top", case_top }, { "empty", case_empty }, { "dirty", case_dirty }, { "not_ours", case_not_ours },
	{ "read_only", case_read_only }, { "all_or_none", case_all_or_none }, { "damaged", case_damaged },
	{ "in_and_out", case_in_and_out }, { "sleep", case_sleep }, { "mark", case_mark }, { "first_saves", case_first_saves },
	{ "turned_read_only", case_turned_read_only }, { "covered_during_a_repair", case_covered_during_a_repair },
	{ "random_1", case_random_1 }, { "random_2", case_random_2 }, { "random_3", case_random_3 },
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
