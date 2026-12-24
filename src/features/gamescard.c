/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: a card with games in the second SD slot (gamescard.h). */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <unistd.h>
/* The host's programs, and any but Linux: the card's folder stands for the mounted card, a link for a bind mount. */
#if defined(PP_HOST) || !defined(__linux__)
#define PP_GC_FAKE
#else
#include <sys/mount.h>
#include <sys/syscall.h>
#include <sys/utsname.h>
#endif

#include "gamescard.h"
#include "pp.h"
#include "resume.h"
#include "systems.h"
#include "testlog.h"
#include "worker.h"

extern char **environ;

#define LAST_FILE "PaperPlane/games-card.txt"
#define WAIT_MS "1000" /* for a card the last start used: the slot is scanned beside the boot card's */
#define WAIT_STEP_US 5000
#define MAX_PARTS 8

static const char *const g_folders[] = { "Roms", "Saves", "States", "Screenshots", "Bios" };
#define N_FOLDERS 5
#define BIOS 4 /* only when the card has it */

static struct {
	int in_use, own_names;
	struct pp_gc_volume vol;
	int have_last, last_there;
	unsigned last_serial;
} g;
static atomic_int g_checking;

static const char *slot_dev(void) { return pp_env("PP_GAMESCARD_DEV", "/dev/mmcblk1"); }
const char *pp_gc_dir(void) { return pp_env("PP_GAMESCARD_DIR", "/run/paperplane-gamescard"); }
int pp_gc_in_use(void) { return g.in_use; }
int pp_gc_makes_folders(void) { return !g.in_use || g.own_names; }
int pp_gc_checking(void) { return atomic_load(&g_checking); }
int pp_gc_away(void) { return g.have_last && !(g.in_use && g.vol.serial == g.last_serial); }
void pp_gc_sync(void) { if (g.in_use) pp_resume_sync_games(pp_gc_dir()); }

/* ---- the card the last start used ---- */

static void last_read(const char *root)
{
	char path[600], buf[64];
	snprintf(path, sizeof path, "%s/" LAST_FILE, root);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return;
	ssize_t n = read(fd, buf, sizeof buf - 1);
	close(fd);
	if (n <= 0) return;
	buf[n] = 0;
	g.have_last = sscanf(buf, "serial=%8X there=%d", &g.last_serial, &g.last_there) == 2;
}

void pp_gc_remember(const char *root)
{
	const unsigned serial = g.in_use ? g.vol.serial : g.last_serial;
	char path[600], tmp[620], line[64];
	if (!g.in_use && !g.have_last) return;
	if (g.have_last && serial == g.last_serial && g.in_use == g.last_there) return;
	snprintf(path, sizeof path, "%s/" LAST_FILE, root);
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	int n = snprintf(line, sizeof line, "serial=%08X there=%d\n", serial, g.in_use);
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0) return;
	int ok = write(fd, line, (size_t)n) == n && fsync(fd) == 0;
	close(fd);
	if (!ok || pp_rename_synced(tmp, path) != 0) pp_log("games card: %s: %s", LAST_FILE, strerror(errno));
}

int pp_gc_expected(const char *root)
{
	last_read(root);
	return access(slot_dev(), F_OK) == 0 || (g.have_last && g.last_there);
}

/* ---- the volume ---- */

static unsigned le16(const unsigned char *b) { return b[0] | (unsigned)b[1] << 8; }
static unsigned le32(const unsigned char *b) { return le16(b) | le16(b + 2) << 16; }

void pp_gc_volume_read(const unsigned char s[512], struct pp_gc_volume *v)
{
	memset(v, 0, sizeof *v);
	if (s[510] != 0x55 || s[511] != 0xAA) return;
	if (!memcmp(s + 3, "EXFAT   ", 8)) {
		v->fs = GC_FS_EXFAT;
		v->serial = le32(s + 100);
		v->dirty = (le16(s + 106) & 2) != 0;
		return;
	}
	/* As the vfat driver tells a FAT boot sector from a partition table: sector size, cluster size, FATs. */
	const unsigned sector = le16(s + 11), cluster = s[13];
	if ((sector != 512 && sector != 1024 && sector != 2048 && sector != 4096) || !cluster || (cluster & (cluster - 1)) ||
	    !le16(s + 14) || !s[16])
		return;
	const int fat32 = !le16(s + 22) && le32(s + 36);
	v->fs = GC_FS_FAT;
	v->serial = le32(s + (fat32 ? 67 : 39));
	v->dirty = s[fat32 ? 65 : 37] & 1;
}

/* 0, or -errno. */
static int volume_of(const char *dev, struct pp_gc_volume *v)
{
	unsigned char s[512];
	memset(v, 0, sizeof *v);
	int fd = open(dev, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -errno;
	ssize_t n = pread(fd, s, sizeof s, 0);
	int e = n == (ssize_t)sizeof s ? 0 : n < 0 ? -errno : -EIO;
	close(fd);
	if (!e) pp_gc_volume_read(s, v);
	return e;
}

/* ---- the calls ---- */

#ifdef PP_GC_FAKE
static int do_mount(const char *dev, const struct pp_gc_volume *v, int ro)
{
	(void)dev;
	(void)v;
	const char *ro_card = getenv("PP_FAKE_GAMESCARD_RO");
	if (!ro && ro_card) { errno = EROFS; return -1; }
	return access(pp_gc_dir(), F_OK);
}
static int do_writable(const struct pp_gc_volume *v) { return do_mount(NULL, v, 0); }
static void do_unmount(void) {}
static int do_bind(const char *from, const char *to)
{
	char aside[700];
	struct stat st;
	if (lstat(to, &st) == 0 && S_ISLNK(st.st_mode)) return 0;
	snprintf(aside, sizeof aside, "%s.system", to);
	return rename(to, aside) == 0 && symlink(from, to) == 0 ? 0 : -1;
}
static void do_unbind(const char *to)
{
	char aside[700];
	snprintf(aside, sizeof aside, "%s.system", to);
	unlink(to);
	if (rename(aside, to) != 0) { /* nothing was there */ }
}
static int is_bound(const char *from, const char *to) { (void)from; (void)to; return 0; }
#else
#define MOUNT_FLAGS (MS_NOATIME | MS_NOSUID | MS_NODEV)

/* As GAMES's options (platform_linux.c pp_mount_games); exFAT folds case by the card's own table. */
static const char *mount_options(enum pp_gc_fs fs) { return fs == GC_FS_EXFAT ? "iocharset=utf8" : "utf8,iocharset=ascii"; }

static void load_exfat(void)
{
	char path[200];
	struct utsname u;
	if (uname(&u) != 0) return;
	snprintf(path, sizeof path, "/lib/modules/%s/kernel/fs/exfat/exfat.ko", u.release);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return; /* the mount says ENODEV */
	if (syscall(SYS_finit_module, fd, "", 0) != 0 && errno != EEXIST) pp_log("games card: exfat.ko: %s", strerror(errno));
	close(fd);
}

static int do_mount(const char *dev, const struct pp_gc_volume *v, int ro)
{
	const char *type = v->fs == GC_FS_EXFAT ? "exfat" : "vfat";
	const unsigned long flags = MOUNT_FLAGS | (ro ? MS_RDONLY : 0);
	if (mkdir(pp_gc_dir(), 0755) != 0 && errno != EEXIST) return -1;
	int r = mount(dev, pp_gc_dir(), type, flags, mount_options(v->fs));
	if (r != 0 && errno == ENODEV && v->fs == GC_FS_EXFAT) {
		load_exfat();
		r = mount(dev, pp_gc_dir(), type, flags, mount_options(v->fs));
	}
	return r;
}
static int do_writable(const struct pp_gc_volume *v)
{
	return mount(NULL, pp_gc_dir(), NULL, MS_REMOUNT | MOUNT_FLAGS, mount_options(v->fs));
}
static void do_unmount(void)
{
	if (umount2(pp_gc_dir(), 0) != 0 && errno == EBUSY) umount2(pp_gc_dir(), MNT_DETACH);
}
static int do_bind(const char *from, const char *to) { return mount(from, to, NULL, MS_BIND, NULL); }
static void do_unbind(const char *to) { umount2(to, MNT_DETACH); }

/* The device mounted at PP_GC_DIR in dev: the menu starts again after a crash with the card still in place. */
static int mounted_device(char *dev, size_t len)
{
	char line[1200], from[300], at[600];
	int found = 0;
	FILE *f = fopen("/proc/mounts", "re");
	if (!f) return 0;
	while (fgets(line, sizeof line, f))
		if (sscanf(line, "%299s %599s", from, at) == 2 && !strcmp(at, pp_gc_dir())) {
			snprintf(dev, len, "%s", from);
			found = 1;
		}
	fclose(f);
	return found;
}
static int is_bound(const char *from, const char *to)
{
	struct stat a, b;
	return stat(from, &a) == 0 && stat(to, &b) == 0 && a.st_dev == b.st_dev && a.st_ino == b.st_ino;
}
#endif

/* PaperPlane's repair (its fatrepair.sh), which has its own time limit. */
static void repair(const char *dev)
{
	const char *prog = pp_env("PP_FATREPAIR", "/lib/paperplane/fatrepair.sh");
	char *argv[] = { (char *)prog, (char *)"SD2", (char *)dev, NULL };
	posix_spawn_file_actions_t fa;
	posix_spawnattr_t at;
	sigset_t none;
	pid_t pid;
	int st;
	posix_spawn_file_actions_init(&fa);
	for (int fd = 0; fd < 3; fd++) posix_spawn_file_actions_addopen(&fa, fd, "/dev/null", O_RDWR, 0);
	sigemptyset(&none);
	posix_spawnattr_init(&at);
	posix_spawnattr_setsigmask(&at, &none);
	posix_spawnattr_setflags(&at, POSIX_SPAWN_SETSIGMASK);
	atomic_store(&g_checking, 1);
	pp_worker_wake_ui();
	int e = posix_spawn(&pid, prog, &fa, &at, argv, environ);
	if (e) pp_log("games card: %s: %s", prog, strerror(e));
	while (!e && waitpid(pid, &st, 0) < 0 && errno == EINTR) { }
	atomic_store(&g_checking, 0);
	pp_worker_wake_ui();
	posix_spawnattr_destroy(&at);
	posix_spawn_file_actions_destroy(&fa);
}

/* ---- is it for us ---- */

/* The card's Roms folder, in any case, empty or with at least one system's folder. */
static int has_games_folder(const char *dir)
{
	char path[1200], name[300] = "";
	struct dirent *e;
	DIR *d = opendir(dir);
	if (!d) return 0;
	while (!name[0] && (e = readdir(d)))
		if (!strcasecmp(e->d_name, g_folders[0])) snprintf(name, sizeof name, "%s", e->d_name);
	closedir(d);
	if (!name[0]) return 0;
	g.own_names = !strcmp(name, g_folders[0]);
	snprintf(path, sizeof path, "%s/%s", dir, name);
	if (!(d = opendir(path))) return 0;
	int any = 0, ours = 0;
	while (!ours && (e = readdir(d))) {
		if (e->d_name[0] == '.') continue;
		any = 1;
		for (int i = 0; i < pp_system_count && !ours; i++) ours = !strcasecmp(e->d_name, pp_systems[i].folder);
	}
	closedir(d);
	return ours || !any;
}

/* ---- the folders ---- */

static int bind_folders(const char *root)
{
	char from[700], to[700];
	char done[N_FOLDERS] = { 0 };
	int i;
	for (i = 0; i < N_FOLDERS; i++) {
		struct stat st;
		snprintf(from, sizeof from, "%s/%s", pp_gc_dir(), g_folders[i]);
		snprintf(to, sizeof to, "%s/%s", root, g_folders[i]);
		if (i == BIOS && (stat(from, &st) != 0 || !S_ISDIR(st.st_mode))) continue;
		if (mkdir(from, 0755) != 0 && errno != EEXIST) break;
		if (mkdir(to, 0755) != 0 && errno != EEXIST) break;
		if (is_bound(from, to)) continue;
		if (do_bind(from, to) != 0) break;
		done[i] = 1;
	}
	if (i == N_FOLDERS) return 0;
	const int e = errno;
	pp_log("games card: %s: %s", g_folders[i], strerror(e));
	while (--i >= 0) {
		snprintf(to, sizeof to, "%s/%s", root, g_folders[i]);
		if (done[i]) do_unbind(to);
	}
	errno = e;
	return -1;
}

/* dev is mounted and its folders are over GAMES's, or neither: NULL, or why not. */
static const char *use(const char *root, const char *dev)
{
	const char *why = NULL;
	struct statvfs sv;
	if (do_mount(dev, &g.vol, 1) != 0) return errno == ENODEV ? "no_module" : "cannot_mount";
	if (!has_games_folder(pp_gc_dir())) why = "no_roms";
	if (!why && g.vol.fs == GC_FS_FAT && g.vol.dirty) {
		do_unmount();
		repair(dev);
		if (do_mount(dev, &g.vol, 0) != 0) return errno == EROFS || errno == EACCES ? "read_only" : "cannot_mount";
	} else if (!why && do_writable(&g.vol) != 0) {
		why = errno == EROFS || errno == EACCES ? "read_only" : "cannot_mount";
	}
	if (!why && statvfs(pp_gc_dir(), &sv) == 0 && (sv.f_flag & ST_RDONLY)) why = "read_only";
	if (!why && bind_folders(root) != 0) why = "folders";
	if (why) do_unmount();
	return why;
}

static void report(const char *result, const char *dev, unsigned waited, unsigned long long t0)
{
	char line[400], path[300];
	struct statvfs v;
	unsigned long long mb = 0, free_mb = 0;
	if (g.in_use && statvfs(pp_gc_dir(), &v) == 0) {
		mb = (unsigned long long)v.f_blocks * v.f_frsize >> 20;
		free_mb = (unsigned long long)v.f_bavail * v.f_frsize >> 20;
	}
	const char *base = strrchr(dev, '/');
	snprintf(line, sizeof line, "result=%s part=%s fs=%s dirty=%d size_mb=%llu free_mb=%llu waited_ms=%u ms=%llu", result,
	         base ? base + 1 : dev, g.vol.fs == GC_FS_EXFAT ? "exfat" : g.vol.fs == GC_FS_FAT ? "fat" : "none",
	         g.vol.dirty, mb, free_mb, waited, (unsigned long long)pp_now_ms() - t0);
	pp_log_event("games_card", "%s", line);
	snprintf(path, sizeof path, "%s/games_card", pp_env("PAPERPLANE_RUN", "/run/paperplane"));
	FILE *f = fopen(path, "we");
	if (!f) return;
	fprintf(f, "%s\n", line);
	fclose(f);
}

int pp_gc_start(const char *root)
{
	const unsigned long long t0 = pp_now_ms();
	const char *slot = slot_dev(), *why = "absent";
	char dev[320];
	struct pp_gc_volume seen = { 0 };
	unsigned waited = 0;
	const unsigned limit = (unsigned)atoi(pp_env("PP_GAMESCARD_WAIT_MS", WAIT_MS));

	snprintf(dev, sizeof dev, "%s", slot);
#ifndef PP_GC_FAKE
	if (mounted_device(dev, sizeof dev)) {
		volume_of(dev, &g.vol);
		g.in_use = has_games_folder(pp_gc_dir()) && bind_folders(root) == 0;
		report(g.in_use ? "kept" : "folders", dev, 0, t0);
		return g.in_use;
	}
#endif
	while (access(slot, F_OK) != 0 && (waited = (unsigned)(pp_now_ms() - t0)) < limit) usleep(WAIT_STEP_US);
	/* Opening the whole card also has the kernel read its partition table, if it has not yet. */
	int e = access(slot, F_OK) == 0 ? volume_of(slot, &seen) : -ENOENT;
	if (e && e != -ENOENT) why = "cannot_read";
	int parts = 0;
	for (int i = 1; !e && i <= MAX_PARTS && !g.in_use; i++) {
		char part[320];
		struct pp_gc_volume v;
		snprintf(part, sizeof part, "%sp%d", slot, i);
		if (access(part, F_OK) != 0) continue;
		parts++;
		if (volume_of(part, &v) != 0 || v.fs == GC_FS_OTHER) continue;
		snprintf(dev, sizeof dev, "%s", part);
		g.vol = v;
		why = use(root, dev);
		g.in_use = !why;
	}
	if (!e && !parts && seen.fs != GC_FS_OTHER) {
		g.vol = seen;
		why = use(root, dev);
		g.in_use = !why;
	}
	if (!e && why && !strcmp(why, "absent")) why = "file_system";
	report(g.in_use ? "used" : why, dev, waited, t0);
	return g.in_use;
}
