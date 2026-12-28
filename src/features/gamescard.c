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
#include <sys/wait.h>
#include <unistd.h>
/* The host's programs, and any but Linux: a folder stands for the mounted card, a link for a mount over GAMES's. */
#if defined(PP_HOST) || !defined(__linux__)
#define PP_GC_FAKE
#else
#include <linux/netlink.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/statfs.h>
#include <sys/syscall.h>
#include <sys/utsname.h>
#endif

#include "folders.h"
#include "gamescard.h"
#include "pp.h"
#include "resume.h"
#include "systems.h"
#include "testlog.h"
#include "worker.h"

extern char **environ;

#define LAST_FILE "PaperPlane/games-card.txt"
#define KEY_FILE "games_card_key" /* PaperPlane's ppsync reads it */
#define WAIT_MS "1000" /* for a card the last start used, or one there before a sleep */
#define WAIT_STEP_US 5000
#define BUSY_TRIES 25
#define BUSY_STEP_US 20000
#define MAX_PARTS 8
#define CHOICES 32       /* cards with a line in LAST_FILE */
#define TOP_SYSTEMS 3    /* so many systems' folders at the top make it a card of games */
#define BIOS_FOLDERS 40  /* looked into for a BIOS file, at most */
#define BIOS_DEPTH 3

static const char *const g_folders[] = { "Roms", "Saves", "States", "Screenshots", "Bios" };
#define N_FOLDERS 5
#define ROMS 0
#define SAVES 1
#define STATES 2
#define SCREENSHOTS 3
#define BIOS 4 /* only when the card's has a BIOS file */

/* A device node as it was: one made for a card put in later differs, whatever its number. */
struct node { dev_t rdev; ino_t ino; struct timespec made; };

/* What the user chose for a card, by its volume's serial and size. */
struct choice {
	unsigned serial;
	unsigned long long bytes;
	int use;     /* 1, 0, or -1: not chosen */
	int folders; /* its folders are being made: whatever is missing is made at the next mount */
};

static struct {
	int in_use;
	char below[N_FOLDERS][270]; /* each GAMES folder's name (or path for Bios) on the card; Roms "": the card itself */
	int folders;        /* the g_folders mounted, a bit each */
	int layers;         /* times the card is mounted over them (pp_gc_rejoin) */
	int parked, again, read_only;
	struct pp_gc_volume vol;
	struct node node;   /* the slot's when vol was mounted */
	struct node looked; /* the slot's when it was last looked at */
	struct node refused;
	unsigned long long free;
	int have_unrepaired;
	unsigned unrepaired; /* a repair of this card has failed already */
	int have_last, last_there, last_check;
	unsigned last_serial;
	struct choice choice[CHOICES]; /* the newest first */
	int n_choices;
	struct pp_gc_volume offered;   /* the volume g_offer and g_asks are about */
} g;
static atomic_int g_checking, g_in_use, g_offer, g_asks;
static atomic_ullong g_key;

static const char *slot_dev(void) { return pp_env("PP_GAMESCARD_DEV", "/dev/mmcblk1"); }
const char *pp_gc_dir(void) { return pp_env("PP_GAMESCARD_DIR", "/run/paperplane-gamescard"); }
int pp_gc_in_use(void) { return atomic_load(&g_in_use); }
int pp_gc_offered(void) { return atomic_load(&g_offer); }
int pp_gc_asks(void) { return atomic_load(&g_asks); }
int pp_gc_checking(void) { return atomic_load(&g_checking); }
pp_gc_key pp_gc_card(void) { return atomic_load(&g_key); }

int pp_gc_is_mount_point(const char *games, const char *point)
{
	const size_t n = strlen(games);
	if (!strcmp(point, pp_gc_dir())) return 1;
	if (strncmp(point, games, n) || point[n] != '/') return 0;
	for (int i = 0; i < N_FOLDERS; i++)
		if (!strcmp(point + n + 1, g_folders[i])) return 1;
	return 0;
}

const char *pp_gc_key_text(pp_gc_key key, char out[PP_GC_KEY_LEN])
{
	out[0] = 0;
	if (key) snprintf(out, PP_GC_KEY_LEN, "%08X", (unsigned)key);
	return out;
}

pp_gc_key pp_gc_key_parse(const char *text)
{
	if (strlen(text) != 8 || strspn(text, "0123456789ABCDEF") != 8) return 0;
	return PP_GC_KEY((unsigned)strtoul(text, NULL, 16));
}

/* What the other threads see, and PaperPlane's scripts. */
static void tell(int in_use)
{
	char path[300];
	snprintf(path, sizeof path, "%s/" KEY_FILE, pp_env("PAPERPLANE_RUN", "/run/paperplane"));
	g.in_use = in_use;
	atomic_store(&pp_roms_is_top, in_use && !g.below[ROMS][0]);
	atomic_store(&g_key, in_use ? PP_GC_KEY(g.vol.serial) : 0);
	atomic_store(&g_in_use, in_use);
	FILE *f = in_use ? fopen(path, "we") : NULL;
	if (f) {
		fprintf(f, "%08X\n", g.vol.serial);
		fclose(f);
	} else {
		unlink(path);
	}
}

/* ---- LAST_FILE: the card the last start used, and what was chosen for which card ---- */

static void last_read(const char *root)
{
	char path[600], buf[CHOICES * 64 + 64];
	snprintf(path, sizeof path, "%s/" LAST_FILE, root);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return;
	ssize_t n = read(fd, buf, sizeof buf - 1);
	close(fd);
	if (n <= 0) return;
	buf[n] = 0;
	g.last_check = g.n_choices = 0;
	g.have_last = sscanf(buf, "serial=%8X there=%d check=%d", &g.last_serial, &g.last_there, &g.last_check) >= 2;
	for (char *line = buf; line && g.n_choices < CHOICES; line = strchr(line, '\n')) {
		struct choice c = { .use = -1 };
		char use = '-';
		line += *line == '\n';
		if (sscanf(line, "card=%8X size=%llu use=%c folders=%d", &c.serial, &c.bytes, &use, &c.folders) < 3) continue;
		if (use != '-') c.use = use == '1';
		g.choice[g.n_choices++] = c;
	}
}

static int last_store(const char *root)
{
	char path[600], tmp[620], text[CHOICES * 64 + 64];
	int n = 0;
	text[0] = 0;
	if (g.have_last)
		n = snprintf(text, sizeof text, "serial=%08X there=%d%s\n", g.last_serial, g.last_there, g.last_check ? " check=1" : "");
	for (int i = 0; i < g.n_choices; i++) {
		const struct choice *c = &g.choice[i];
		n += snprintf(text + n, sizeof text - (size_t)n, "card=%08X size=%llu use=%c%s\n", c->serial, c->bytes,
		              c->use < 0 ? '-' : '0' + c->use, c->folders ? " folders=1" : "");
	}
	snprintf(path, sizeof path, "%s/" LAST_FILE, root);
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	int ok = fd >= 0 && write(fd, text, (size_t)n) == n && fsync(fd) == 0;
	if (fd >= 0) close(fd);
	if (ok && pp_rename_synced(tmp, path) == 0) return 0;
	pp_log("games card: %s: %s", LAST_FILE, strerror(errno));
	return -1;
}

/* check: the kernel found damage on it, so its next mount repairs it first, whatever its mark says. */
static void last_write(const char *root, unsigned serial, int there, int check)
{
	if (g.have_last && serial == g.last_serial && there == g.last_there && check == g.last_check) return;
	const int had = g.have_last, was_there = g.last_there, was_check = g.last_check;
	const unsigned was = g.last_serial;
	g.have_last = 1;
	g.last_serial = serial;
	g.last_there = there;
	g.last_check = check;
	if (last_store(root) == 0) return;
	g.have_last = had; /* tried again by the next one */
	g.last_serial = was;
	g.last_there = was_there;
	g.last_check = was_check;
}

static struct choice choice_of(const struct pp_gc_volume *v)
{
	for (int i = 0; i < g.n_choices; i++)
		if (g.choice[i].serial == v->serial && g.choice[i].bytes == v->bytes) return g.choice[i];
	return (struct choice){ v->serial, v->bytes, -1, 0 };
}

static void choose(const char *root, struct choice c)
{
	const struct pp_gc_volume v = { .serial = c.serial, .bytes = c.bytes };
	const struct choice was = choice_of(&v);
	int k = 0;
	if (was.use == c.use && was.folders == c.folders) return;
	for (int i = 0; i < g.n_choices; i++)
		if (g.choice[i].serial != c.serial || g.choice[i].bytes != c.bytes) g.choice[k++] = g.choice[i];
	g.n_choices = k;
	if (c.use >= 0 || c.folders) {
		if (g.n_choices == CHOICES) g.n_choices--;
		memmove(g.choice + 1, g.choice, (size_t)g.n_choices * sizeof c);
		g.choice[0] = c;
		g.n_choices++;
	}
	last_store(root);
}

void pp_gc_remember(const char *root)
{
	if (g.in_use) last_write(root, g.vol.serial, 1, g.have_last && g.last_serial == g.vol.serial && g.last_check);
	else if (g.have_last) last_write(root, g.last_serial, 0, g.last_check);
}

int pp_gc_expected(const char *root)
{
	last_read(root);
#ifndef PP_GC_FAKE
	if (access(pp_gc_dir(), F_OK) == 0) return 1; /* the menu started again after a crash */
#endif
	return access(slot_dev(), F_OK) == 0 || (g.have_last && g.last_there);
}

/* ---- the slot ---- */

static struct node node_of(const char *dev)
{
	struct node n;
	struct stat st;
	memset(&n, 0, sizeof n);
	if (stat(dev, &st) != 0) return n;
	n.rdev = st.st_rdev;
	n.ino = st.st_ino;
#ifdef __APPLE__
	n.made = st.st_ctimespec;
#else
	n.made = st.st_ctim;
#endif
	return n;
}

static int same_node(const struct node *a, const struct node *b)
{
	return a->ino == b->ino && a->rdev == b->rdev && a->made.tv_sec == b->made.tv_sec && a->made.tv_nsec == b->made.tv_nsec;
}

void pp_gc_slot(struct pp_gc_slot *s)
{
	const struct node now = node_of(slot_dev());
	memset(s, 0, sizeof *s);
	s->parked = g.parked;
	s->again = g.again;
	s->gone = g.in_use && !g.parked && !same_node(&now, &g.node);
	s->fresh = now.ino && !same_node(&now, &g.looked);
	s->refused = now.ino && same_node(&now, &g.refused);
	if (!same_node(&now, &g.looked)) {
		atomic_store(&g_asks, 0);
		if (atomic_exchange(&g_offer, 0) && !g.in_use) pp_log_event("games_card_out", NULL);
	}
}

enum pp_gc_do pp_gc_next(const struct pp_gc_slot *s, int in_game, int busy)
{
	if (in_game) return s->gone && s->fresh && !s->refused ? GC_DO_REJOIN : GC_DO_NOTHING;
	if (s->parked || s->gone || s->again) return GC_DO_SETTLE;
	return !s->fresh ? GC_DO_NOTHING : busy ? GC_DO_LATER : GC_DO_SETTLE;
}

int pp_gc_waiting(void)
{
	char path[300], c = '0';
	if (!pp_chip->card_waiting) return 0;
	snprintf(path, sizeof path, "%s/%s", pp_env("PP_SYSFS", "/sys"), pp_chip->card_waiting);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return 0;
	if (read(fd, &c, 1) != 1) c = '0';
	close(fd);
	return c == '1';
}

int pp_gc_uevent(const char *msg, size_t len)
{
	const char *slot = strrchr(slot_dev(), '/') + 1, *held = pp_chip->card_waiting;
	const size_t n_slot = strlen(slot), n_held = held ? (size_t)(strrchr(held, '/') - held) : 0;
	int block = 0, ours = 0;
	for (size_t i = 0; i < len;) {
		const char *s = msg + i;
		const size_t n = strnlen(s, len - i);
		if (n == 15 && !strncmp(s, "SUBSYSTEM=block", n)) block = 1;
		else if (n >= 8 + n_slot && !strncmp(s, "DEVNAME=", 8) && !strncmp(s + 8, slot, n_slot)) ours = 1;
		else if (held && n == 9 + n_held && !strncmp(s, "DEVPATH=/", 9) && !strncmp(s + 9, held, n_held)) return 1;
		i += n + 1;
	}
	return block && ours;
}

#ifndef PP_GC_FAKE
int pp_gc_watch_open(void)
{
	struct sockaddr_nl a = { .nl_family = AF_NETLINK, .nl_groups = 1 }; /* the kernel's own messages */
	int fd = socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, NETLINK_KOBJECT_UEVENT);
	if (fd >= 0 && bind(fd, (struct sockaddr *)&a, sizeof a) != 0) {
		close(fd);
		return -1;
	}
	return fd;
}

int pp_gc_watch_read(int fd)
{
	char msg[4096];
	int hit = 0;
	for (;;) {
		ssize_t n = recv(fd, msg, sizeof msg, MSG_DONTWAIT);
		if (n < 0 && errno == ENOBUFS) hit = 1; /* messages lost */
		else if (n <= 0) return hit;
		else if (pp_gc_uevent(msg, (size_t)n)) hit = 1;
	}
}
#else
static int g_fake_watch[2] = { -1, -1 };

int pp_gc_watch_open(void)
{
	if (g_fake_watch[0] < 0 && pipe(g_fake_watch) == 0)
		for (int i = 0; i < 2; i++) {
			fcntl(g_fake_watch[i], F_SETFD, FD_CLOEXEC);
			fcntl(g_fake_watch[i], F_SETFL, O_NONBLOCK);
		}
	return g_fake_watch[0];
}

int pp_gc_watch_read(int fd)
{
	char buf[64];
	int hit = 0;
	while (read(fd, buf, sizeof buf) > 0) hit = 1;
	return hit;
}

void pp_gc_fake_event(void)
{
	if (g_fake_watch[1] >= 0 && write(g_fake_watch[1], "u", 1) < 0) { /* full: one waits already */ }
}
#endif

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
		v->bytes = (le32(s + 72) | (unsigned long long)le32(s + 76) << 32) << (s[108] & 15);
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
	v->bytes = (unsigned long long)(le16(s + 19) ? le16(s + 19) : le32(s + 32)) * sector;
	v->dirty = s[fat32 ? 65 : 37] & 1;
	v->info = fat32 ? le16(s + 48) * sector : 0;
}

void pp_gc_ext4_read(const unsigned char s[1024], struct pp_gc_volume *v)
{
	memset(v, 0, sizeof *v);
	if (le16(s + 56) != 0xEF53) return;
	const unsigned log = le32(s + 24);
	if (log > 6) return; /* 1024 << 0..6: the ext4 block sizes */
	const unsigned long long bs = 1024ULL << log;
	const unsigned inc = le32(s + 96);
	unsigned long long blocks = le32(s + 4);
	if (inc & 0x80) blocks |= (unsigned long long)le32(s + 336) << 32; /* 64bit */
	if (!blocks || blocks > ~0ULL / bs) return;
	const unsigned state = le16(s + 58);
	v->fs = GC_FS_EXT4;
	v->serial = le32(s + 104);
	v->bytes = blocks * bs;
	v->dirty = !(state & 1) || (state & 6) || (inc & 4);
	v->info = 0;
}

/* 0, or -errno. size: the device's, or NULL. */
static int read_at(const char *dev, unsigned at, unsigned char *s, size_t n, unsigned long long *size)
{
	int fd = open(dev, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -errno;
	ssize_t got = pread(fd, s, n, (off_t)at);
	int e = got == (ssize_t)n ? 0 : got < 0 ? -errno : -EIO;
	if (size) *size = (unsigned long long)lseek(fd, 0, SEEK_END);
	close(fd);
	return e;
}

static int volume_of(const char *dev, struct pp_gc_volume *v, unsigned long long *size)
{
	unsigned char s[512], sb[1024];
	memset(v, 0, sizeof *v);
	int e = read_at(dev, 0, s, sizeof s, size);
	if (!e) {
		pp_gc_volume_read(s, v);
		if (v->fs == GC_FS_OTHER && read_at(dev, 1024, sb, sizeof sb, NULL) == 0)
			pp_gc_ext4_read(sb, v);
	}
	return e;
}

static int same_volume(const struct pp_gc_volume *a, const struct pp_gc_volume *b)
{
	return a->fs == b->fs && a->serial == b->serial && a->bytes == b->bytes;
}

/* ---- the calls ---- */

/* The mounts, from the card's own to GAMES's folder: card_* the card at PP_GC_DIR; over a folder of GAMES's, first a
 * cover (nothing in it, nothing can be written), then the card's folder on top of it. */
#ifdef PP_GC_FAKE
static char g_fake_dir[600]; /* the mounted card's folder: PP_GAMESCARD_DIR-<its serial>, or PP_GAMESCARD_DIR */

static const char *card_dir(void) { return g_fake_dir; }
static int card_mount(const char *dev, const struct pp_gc_volume *v, int ro)
{
	(void)dev;
	snprintf(g_fake_dir, sizeof g_fake_dir, "%s-%08X", pp_gc_dir(), v->serial);
	if (access(g_fake_dir, F_OK) != 0) snprintf(g_fake_dir, sizeof g_fake_dir, "%s", pp_gc_dir());
	if (!ro && getenv("PP_FAKE_GAMESCARD_RO")) { errno = EROFS; return -1; }
	return access(g_fake_dir, F_OK);
}
static int card_writable(const char *dev, const struct pp_gc_volume *v) { (void)dev; return card_mount(NULL, v, 0); }
static int card_unmount(int lazy)
{
	const char *busy = getenv("PP_FAKE_GAMESCARD_BUSY"); /* a file that is there while something has the card open */
	if (!lazy && busy && access(busy, F_OK) == 0) { errno = EBUSY; return -1; }
	return 0;
}
static int card_free(const char *dev) { (void)dev; return 1; }
static int card_is_read_only(void) { const char *f = getenv("PP_FAKE_GAMESCARD_TURNED_RO"); return f && access(f, F_OK) == 0; }

static int link_to(const char *target, const char *to)
{
	unlink(to);
	return symlink(target, to);
}
static int cover(const char *to)
{
	char aside[700], none[700];
	struct stat st;
	snprintf(aside, sizeof aside, "%s.system", to);
	snprintf(none, sizeof none, "%s.none/cover", pp_gc_dir());
	if (lstat(to, &st) == 0 && !S_ISLNK(st.st_mode) && rename(to, aside) != 0) return -1;
	return link_to(none, to);
}
static int bind_over(const char *from, const char *to) { return link_to(from, to); }
static int unbind(const char *to, int lazy) { (void)lazy; return cover(to); }
static void uncover(const char *to)
{
	char aside[700];
	struct stat st;
	snprintf(aside, sizeof aside, "%s.system", to);
	if (lstat(to, &st) != 0 || !S_ISLNK(st.st_mode)) return;
	unlink(to);
	if (rename(aside, to) != 0) mkdir(to, 0755);
}
static unsigned long long card_space(const char *dev)
{
	char path[700];
	unsigned long long n = 0;
	snprintf(path, sizeof path, "%s.free", dev); /* a test's own number */
	FILE *f = fopen(path, "re");
	if (!f) return 0;
	if (fscanf(f, "%llu", &n) != 1) n = 0;
	fclose(f);
	return n;
}
#else
#define MOUNT_FLAGS (MS_NOATIME | MS_NOSUID | MS_NODEV)

static const char *card_dir(void) { return pp_gc_dir(); }

/* As GAMES's options (platform_linux.c pp_mount_games); exFAT folds case by the card's own table. ext4 is
 * case-sensitive and has no FAT charset options; a read-only probe uses norecovery, or Linux replays the journal
 * and writes to the card before it has been decided that the card is ours. */
static const char *mount_options(enum pp_gc_fs fs, int ro)
{
	if (fs == GC_FS_EXFAT) return "iocharset=utf8";
	if (fs == GC_FS_EXT4) return ro ? "norecovery" : "errors=remount-ro";
	return "utf8,iocharset=ascii";
}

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

static int card_mount(const char *dev, const struct pp_gc_volume *v, int ro)
{
	const char *type = v->fs == GC_FS_EXFAT ? "exfat" : v->fs == GC_FS_EXT4 ? "ext4" : "vfat";
	const unsigned long flags = MOUNT_FLAGS | (ro ? MS_RDONLY : 0);
	if (mkdir(pp_gc_dir(), 0755) != 0 && errno != EEXIST) return -1;
	int r = mount(dev, pp_gc_dir(), type, flags, mount_options(v->fs, ro));
	if (r != 0 && errno == ENODEV && v->fs == GC_FS_EXFAT) {
		load_exfat();
		r = mount(dev, pp_gc_dir(), type, flags, mount_options(v->fs, ro));
	}
	return r;
}
static int card_unmount(int lazy) { return umount2(pp_gc_dir(), lazy ? MNT_DETACH : 0); }
static int card_writable(const char *dev, const struct pp_gc_volume *v)
{
	/* An ext4 probe was mounted norecovery; only a fresh mount loads (and replays) its journal. */
	if (v->fs == GC_FS_EXT4) {
		if (card_unmount(0) != 0) return -1;
		return card_mount(dev, v, 0);
	}
	return mount(NULL, pp_gc_dir(), NULL, MS_REMOUNT | MOUNT_FLAGS, mount_options(v->fs, 0));
}
/* No mount holds it, not even one unmounted lazily: a repair may write to it. */
static int card_free(const char *dev)
{
	int fd = open(dev, O_RDWR | O_EXCL | O_CLOEXEC);
	if (fd >= 0) close(fd);
	return fd >= 0;
}
static int card_is_read_only(void) { return access(pp_gc_dir(), W_OK) != 0 && errno == EROFS; }

static int cover(const char *to)
{
	return mount("none", to, "tmpfs", MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC, "size=4k,mode=0555");
}
static int bind_over(const char *from, const char *to) { return mount(from, to, NULL, MS_BIND, NULL); }
static int unbind(const char *to, int lazy) { return umount2(to, lazy ? MNT_DETACH : 0); }
static void uncover(const char *to) { while (umount2(to, MNT_DETACH) == 0) { } }

/* The free space as a value to compare. exFAT's and ext4's are counted at each mount. FAT32's is what its FSInfo
 * sector says, read from the device: statfs would read the whole FAT. */
static unsigned long long card_space(const char *dev)
{
	unsigned char s[512];
	struct statfs f;
	if (g.vol.fs != GC_FS_FAT) return statfs(pp_gc_dir(), &f) == 0 ? (unsigned long long)f.f_bfree : 0;
	return g.vol.info && read_at(dev, g.vol.info, s, sizeof s, NULL) == 0
		? le32(s + 488) | (unsigned long long)le32(s + 492) << 32 : 0;
}
#endif

const char *pp_gc_root(void) { return pp_gc_in_use() ? card_dir() : NULL; }

/* PaperPlane's repair (its fatrepair.sh), which has its own time limit. */
static void repair(const char *dev, int force)
{
	const char *prog = pp_env("PP_FATREPAIR", "/lib/paperplane/fatrepair.sh");
	char *argv[] = { (char *)prog, (char *)"SD2", (char *)dev, force ? (char *)"force" : NULL, NULL };
	posix_spawn_file_actions_t fa;
	posix_spawnattr_t at;
	sigset_t none;
	pid_t pid;
	int st = 0;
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
	if (e || !WIFEXITED(st) || WEXITSTATUS(st) != 0) {
		g.have_unrepaired = 1;
		g.unrepaired = g.vol.serial;
	}
}

/* ---- what the card holds ---- */

enum kind {
	K_GAMES,      /* Roms with a folder we know */
	K_TOP,        /* no Roms, the systems' folders at the top */
	K_ROMS_EMPTY, /* an empty Roms, and nothing that is not ours */
	K_EMPTY,
	K_OTHER,
	K_BOOT        /* a system's boot files: never offered, never written to */
};
struct content {
	enum kind kind;
	char below[N_FOLDERS][256]; /* the folders' names as the card has them, or "" */
	unsigned there;            /* the systems with a folder in Roms, a bit each (for K_GAMES only with whole) */
};

/* What a computer, a phone or a file system check leaves on a card. */
static int litter(const char *name)
{
	static const char *const names[] = { "System Volume Information", "$RECYCLE.BIN", "RECYCLER", "LOST.DIR", "FOUND.000",
	                                     "lost+found", "desktop.ini", "Thumbs.db" };
	if (name[0] == '.') return 1;
	for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
		if (!strcasecmp(name, names[i])) return 1;
	return 0;
}

static int boot_name(const char *name)
{
	static const char *const names[] = { "extlinux", "EFI", "boot.ini", "boot.scr", "uEnv.txt", "Image", "uImage", "zImage", "KERNEL", "uInitrd" };
	const size_t n = strlen(name);
	for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
		if (!strcasecmp(name, names[i])) return 1;
	return n > 4 && !strcasecmp(name + n - 4, ".dtb");
}

static int is_dir(DIR *d, const struct dirent *e)
{
	struct stat st;
	if (e->d_type != DT_UNKNOWN && e->d_type != DT_LNK) return e->d_type == DT_DIR;
	return fstatat(dirfd(d), e->d_name, &st, 0) == 0 && S_ISDIR(st.st_mode);
}

/* From the top folder's names and Roms's alone: a folder on exFAT is slow to open. whole: every name in Roms. */
static int content_of(const char *dir, int whole, struct content *c)
{
	char path[1200];
	struct dirent *e;
	unsigned systems = 0;
	int others = 0, ours = 0, boot = 0, any = 0;
	memset(c, 0, sizeof *c);
	DIR *d = opendir(dir);
	if (!d) return -1;
	while ((e = readdir(d))) {
		if (litter(e->d_name)) continue;
		int own = 0;
		if (is_dir(d, e)) {
			const struct pp_system *sys = pp_folder_system(e->d_name, strlen(e->d_name));
			if (sys && !(sys->flags & PP_SYS_F_PORTS)) systems |= 1u << (sys - pp_systems);
			for (int i = 0; i < N_FOLDERS; i++) {
				if (!strcasecmp(e->d_name, g_folders[i])) {
					own = 1;
					snprintf(c->below[i], sizeof c->below[i], "%s", e->d_name);
				}
			}
		}
		boot |= boot_name(e->d_name);
		ours |= own;
		others |= !own;
	}
	closedir(d);
	if (!c->below[ROMS][0] && __builtin_popcount(systems) >= TOP_SYSTEMS) {
		c->kind = K_TOP;
		return 0;
	}
	if (c->below[ROMS][0]) {
		snprintf(path, sizeof path, "%s/%s", dir, c->below[ROMS]);
		if (!(d = opendir(path))) return -1;
		while ((whole || !c->there) && (e = readdir(d))) {
			if (litter(e->d_name)) continue;
			any = 1;
			const struct pp_system *sys = pp_folder_system(e->d_name, strlen(e->d_name));
			if (sys && is_dir(d, e)) c->there |= 1u << (sys - pp_systems);
		}
		closedir(d);
	}
	c->kind = c->there ? K_GAMES : boot ? K_BOOT : others || any || (ours && !c->below[ROMS][0]) ? K_OTHER : ours ? K_ROMS_EMPTY : K_EMPTY;
	return 0;
}

/* A file in dir, or in a folder in it, that is not a text and not what the menu writes there itself (main.c
 * hiscore_file). left: the folders that may still be opened. */
static int has_bios(const char *dir, int depth, int *left)
{
	static const char *const texts[] = { "txt", "md", "nfo", "html", "htm" };
	char path[1200];
	struct dirent *e;
	int found = 0;
	if (depth > BIOS_DEPTH || (*left)-- <= 0) return 0;
	DIR *d = opendir(dir);
	if (!d) return 0;
	while (!found && (e = readdir(d))) {
		const char *dot = strrchr(e->d_name, '.');
		int text = !strcasecmp(e->d_name, "README");
		for (size_t i = 0; dot && i < sizeof texts / sizeof texts[0]; i++) text |= !strcasecmp(dot + 1, texts[i]);
		found = !text && !litter(e->d_name) && strncasecmp(e->d_name, "hiscore.dat", 11) && !is_dir(d, e);
	}
	if (!found) rewinddir(d);
	while (!found && (e = readdir(d))) {
		if (litter(e->d_name) || !is_dir(d, e)) continue;
		snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
		found = has_bios(path, depth + 1, left);
	}
	closedir(d);
	return found;
}

static int has_bios_file(const char *below)
{
	char path[1000];
	int left = BIOS_FOLDERS;
	snprintf(path, sizeof path, "%s/%s", card_dir(), below);
	return has_bios(path, 1, &left);
}

/* Which folders of the card's lie over GAMES's folders, with the card's own names. ROCKNIX keeps its BIOS files in
 * roms/bios, muOS in MUOS/bios. */
static void places(const struct content *c)
{
	for (int i = 0; i < N_FOLDERS; i++)
		snprintf(g.below[i], sizeof g.below[i], "%s", c->below[i][0] ? c->below[i] : g_folders[i]);
	snprintf(g.below[ROMS], sizeof g.below[ROMS], "%s",
	         c->kind == K_TOP ? "" : c->below[ROMS][0] ? c->below[ROMS] : g_folders[ROMS]);
	snprintf(g.below[BIOS], sizeof g.below[BIOS], "%s", c->below[BIOS]);
	if (g.below[BIOS][0] && has_bios_file(g.below[BIOS])) return;
	if (g.below[ROMS][0]) {
		snprintf(g.below[BIOS], sizeof g.below[BIOS], "%s/bios", g.below[ROMS]);
		if (has_bios_file(g.below[BIOS])) return;
	}
	snprintf(g.below[BIOS], sizeof g.below[BIOS], "MUOS/bios");
	if (!has_bios_file(g.below[BIOS])) g.below[BIOS][0] = 0;
}

static int make_folder(const char *below)
{
	char path[1000];
	snprintf(path, sizeof path, "%s/%s", card_dir(), below);
#ifdef PP_GC_FAKE
	static int made;
	const char *cut = getenv("PP_FAKE_GAMESCARD_CUT"), *full = getenv("PP_FAKE_GAMESCARD_FULL"); /* before this folder */
	if (cut && made == atoi(cut)) _exit(77); /* the power goes */
	if (full && made == atoi(full)) { errno = ENOSPC; return -1; }
	made++;
#endif
	return mkdir(path, 0755) == 0 || errno == EEXIST ? 0 : -1;
}

/* Every system's folder the card has not, Roms and Bios. */
static int make_folders(const struct content *c)
{
	char below[300];
	const char *roms = c->below[ROMS][0] ? c->below[ROMS] : g_folders[ROMS];
	if ((!c->below[ROMS][0] && make_folder(roms) != 0) ||
	    (!c->below[BIOS][0] && make_folder(g_folders[BIOS]) != 0)) return -1;
	for (int i = 0; i < pp_system_count; i++) {
		snprintf(below, sizeof below, "%s/%s", roms, pp_systems[i].folder);
		if (!(c->there & 1u << i) && make_folder(below) != 0) return -1;
	}
	pp_resume_sync_games(card_dir());
	return 0;
}

/* ---- the folders ---- */

static void folder_paths(const char *root, int i, char from[700], char to[700])
{
	const char *below = g.below[i];
	snprintf(from, 700, "%s%s%s", card_dir(), below[0] ? "/" : "", below);
	snprintf(to, 700, "%s/%s", root, g_folders[i]);
}

/* GAMES's own folders again. */
static void open_folders(const char *root)
{
	char from[700], to[700];
	for (int i = N_FOLDERS - 1; i >= 0; i--) {
		folder_paths(root, i, from, to);
		uncover(to);
	}
	g.folders = 0;
}

/* The card's folders over GAMES's: all of them, or (-1) none. */
static int bind_folders(const char *root)
{
	char from[700], to[700];
	int i, want = 0, bound = 0;
	for (i = 0; i < N_FOLDERS; i++) {
		folder_paths(root, i, from, to);
		if (i == BIOS && !g.below[BIOS][0]) continue;
		if ((mkdir(from, 0755) != 0 && errno != EEXIST) || (mkdir(to, 0755) != 0 && errno != EEXIST)) goto fail;
		if (!(g.folders & 1 << i) && cover(to) != 0) goto fail;
		g.folders |= 1 << i;
		want |= 1 << i;
	}
	for (i = 0; i < N_FOLDERS; i++) { /* one the card before this one had */
		folder_paths(root, i, from, to);
		if (g.folders & ~want & 1 << i) uncover(to);
	}
	g.folders = want;
	for (i = 0; i < N_FOLDERS; i++) {
		folder_paths(root, i, from, to);
		if (!(want & 1 << i)) continue;
		if (bind_over(from, to) != 0) goto fail;
		bound |= 1 << i;
	}
	return 0;
fail:;
	const int e = errno;
	pp_log("games card: %s: %s", g_folders[i], strerror(e));
	for (i = 0; i < N_FOLDERS; i++) {
		folder_paths(root, i, from, to);
		if (bound & 1 << i) unbind(to, 1);
	}
	errno = e;
	return -1;
}

static int patiently(int (*call)(const char *, int), const char *to)
{
	int r = call(to, 0);
	for (int i = 0; r != 0 && errno == EBUSY && i < BUSY_TRIES; i++) {
		usleep(BUSY_STEP_US);
		r = call(to, 0);
	}
	return r;
}
static int card_unmount_at(const char *to, int lazy) { (void)to; return card_unmount(lazy); }

/* The card off the folders, which stay covered, and unmounted. lazy: whatever still uses it, as with a card that has
 * gone; else -1 when something does, with everything as it was. */
static int let_go(const char *root, int lazy)
{
	char from[700], to[700];
	int i;
	for (i = N_FOLDERS - 1; i >= 0; i--) {
		if (!(g.folders & 1 << i)) continue;
		folder_paths(root, i, from, to);
		if (lazy)
			for (int k = 0; k < g.layers; k++) unbind(to, 1);
		else if (patiently(unbind, to) != 0) break;
	}
	if (i < 0) {
		if (!lazy && patiently(card_unmount_at, NULL) == 0) return 0;
		for (int k = 0; lazy && k < g.layers; k++) card_unmount(1);
		if (lazy) return 0;
	}
	const int e = errno;
	for (i++; i < N_FOLDERS; i++) {
		folder_paths(root, i, from, to);
		if (g.folders & 1 << i && bind_over(from, to) != 0) pp_log("games card: %s: %s", g_folders[i], strerror(errno));
	}
	errno = e;
	return -1;
}

static const char NO_ROMS[] = "no_roms";
static const char *errno_word(const char *other) { return errno == EROFS || errno == EACCES ? "read_only" : other; }

/* Whether a card with this on it is used, by itself or because it was chosen. */
static int for_games(const struct content *c, int empty_roms_too)
{
	if (c->kind == K_GAMES || c->kind == K_TOP) return 1;
	return c->kind != K_BOOT && (choice_of(&g.vol).use == 1 || (empty_roms_too && c->kind == K_ROMS_EMPTY));
}

/* dev (g.vol) mounted and its folders over GAMES's, or neither: NULL, or why not. c: what is on it, when *looked. */
static const char *use(const char *root, const char *dev, int empty_roms_too, struct content *c, int *looked)
{
	const char *why = NULL;
	const int known = g.have_last && g.last_serial == g.vol.serial, check = known && g.last_check, whole = choice_of(&g.vol).folders;
	int mounted = card_mount(dev, &g.vol, 1) == 0;
	*looked = mounted && content_of(card_dir(), whole, c) == 0;
	if (!mounted && !(known && g.vol.dirty)) return errno == ENODEV ? "no_module" : "cannot_mount";
	if (mounted && !*looked) why = "cannot_read";
	else if (mounted && !for_games(c, empty_roms_too)) why = NO_ROMS;
	if (!why && (g.vol.dirty || check) && !(g.have_unrepaired && g.unrepaired == g.vol.serial)) {
		if (mounted) card_unmount(0);
		if (card_free(dev)) repair(dev, check);
		if (known) last_write(root, g.vol.serial, g.last_there, 0);
		if (card_mount(dev, &g.vol, 0) != 0) return errno_word("cannot_mount");
		*looked = content_of(card_dir(), whole, c) == 0;
		if (!*looked) why = "cannot_read";
		else if (!for_games(c, empty_roms_too)) why = NO_ROMS;
	} else if (!why && card_writable(dev, &g.vol) != 0) {
		why = errno_word("cannot_mount");
	}
	if (!why && access(card_dir(), W_OK) != 0) why = "read_only";
	struct choice ch = choice_of(&g.vol);
	if (!why && c->kind != K_TOP && (c->kind != K_GAMES || ch.folders)) {
		/* Noted before the first one, so that a card with half of them gets the rest. */
		ch.folders = 1;
		choose(root, ch);
		if (make_folders(c) != 0) why = errno_word("folders");
		const struct node now = node_of(slot_dev());
		if (!why && same_node(&now, &g.looked) && !card_is_read_only()) {
			ch.folders = 0;
			choose(root, ch);
		}
	}
	if (!why) {
		places(c);
		if (bind_folders(root) != 0) why = "folders";
	}
	if (why && card_unmount(0) != 0) card_unmount(1);
	return why;
}

/* No statvfs: the first one on a FAT volume reads its whole FAT. */
static void report(const char *event, const char *result, const char *dev, unsigned waited, unsigned long long t0)
{
	char line[400], path[300];
	const char *base = strrchr(dev, '/');
	snprintf(line, sizeof line, "result=%s part=%s fs=%s dirty=%d size_mb=%llu waited_ms=%u ms=%llu", result,
	         base ? base + 1 : dev,
	         g.vol.fs == GC_FS_EXFAT ? "exfat" : g.vol.fs == GC_FS_FAT ? "fat" : g.vol.fs == GC_FS_EXT4 ? "ext4" : "none",
	         g.vol.dirty, g.vol.bytes >> 20, waited, (unsigned long long)pp_now_ms() - t0);
	pp_log_event(event, "%s", line);
	snprintf(path, sizeof path, "%s/games_card", pp_env("PAPERPLANE_RUN", "/run/paperplane"));
	FILE *f = fopen(path, "we");
	if (!f) return;
	fprintf(f, "%s\n", line);
	fclose(f);
}

struct part {
	char dev[320];
	struct pp_gc_volume vol;
	unsigned long long size;
};

/* The slot's FAT, exFAT and ext4 partitions, or the card without any: how many, or -errno. largest: of all its
 * partitions. */
static int volumes(struct part p[MAX_PARTS], unsigned long long *largest)
{
	const char *slot = slot_dev();
	unsigned long long size;
	struct pp_gc_volume whole;
	int n = 0, parts = 0;
	*largest = 0;
	if (access(slot, F_OK) != 0) return -ENOENT;
	/* Opening the whole card also has the kernel read its partition table, if it has not yet. */
	const int e = volume_of(slot, &whole, &size);
	if (e) return e;
	for (int i = 1; i <= MAX_PARTS; i++) {
		snprintf(p[n].dev, sizeof p[n].dev, "%sp%d", slot, i);
		if (access(p[n].dev, F_OK) != 0) continue;
		parts++;
		if (volume_of(p[n].dev, &p[n].vol, &p[n].size) != 0) continue;
		if (p[n].size > *largest) *largest = p[n].size;
		n += p[n].vol.fs != GC_FS_OTHER;
	}
	if (parts || whole.fs == GC_FS_OTHER) return n;
	snprintf(p[0].dev, sizeof p[0].dev, "%s", slot);
	p[0].vol = whole;
	p[0].size = *largest = size;
	return 1;
}

/* The slot's card in use, when it has one for us; "used", or why not. dev: the volume it is about. */
static const char *look(const char *root, const char *event, unsigned limit, int readable, char dev[320])
{
	const unsigned long long t0 = pp_now_ms();
	const char *why = NULL, *offer_why = NULL;
	struct part part[MAX_PARTS + 1], *offer = NULL;
	struct pp_gc_volume v;
	struct content c;
	unsigned long long largest;
	unsigned waited = 0;
	int looked, used = 0, off = 0, asks = 0, again = 0;
	snprintf(dev, 320, "%s", slot_dev());
	/* After a sleep the node of a card that has gone is still there for a moment: it cannot be read. */
	while ((readable ? volume_of(dev, &v, NULL) != 0 : access(dev, F_OK) != 0) && (waited = (unsigned)(pp_now_ms() - t0)) < limit)
		usleep(WAIT_STEP_US);
	memset(&g.vol, 0, sizeof g.vol);
	g.looked = node_of(dev);
	const int n = volumes(part, &largest);
	for (int i = 0; i < n && !off; i++) {
		const int chosen = choice_of(&part[i].vol).use;
		if (chosen < 0) continue;
		const struct part first = part[i];
		memmove(part + 1, part, (size_t)i * sizeof *part);
		part[0] = first;
		off = !chosen;
	}
	if (off) { /* not even mounted */
		offer = &part[0];
		why = "off";
	}
	for (int i = 0; i < n && !off && !used; i++) {
		g.vol = part[i].vol;
		why = use(root, part[i].dev, n == 1 && part[i].size == largest, &c, &looked);
		snprintf(dev, 320, "%s", part[i].dev);
		used = !why;
		/* Of several volumes only the largest can be meant for games it has not got. */
		if (used || (looked && c.kind != K_BOOT && (c.kind == K_GAMES || c.kind == K_TOP || part[i].size == largest))) {
			offer = &part[i];
			asks = why == NO_ROMS && c.kind == K_EMPTY;
			again = why == NO_ROMS && c.kind == K_ROMS_EMPTY;
			offer_why = why;
		}
	}
	if (!used && offer) {
		g.vol = offer->vol;
		snprintf(dev, 320, "%s", offer->dev);
		if (again) used = !(why = use(root, dev, 1, &c, &looked));
		else if (!off) why = asks ? "empty" : offer_why;
	}
	if (used) {
		g.node = g.looked;
		g.layers = 1;
		tell(1);
	} else if (!node_of(slot_dev()).ino) {
		why = "absent";
		offer = NULL;
	} else if (!why) {
		why = n < 0 ? "cannot_read" : "file_system";
	}
	g.offered = offer ? offer->vol : (struct pp_gc_volume){ 0 };
	atomic_store(&g_offer, offer != NULL);
	atomic_store(&g_asks, offer && !used && asks);
	report(event, used ? "used" : why, dev, waited, t0);
	return used ? "used" : why;
}

static enum pp_gc_notice notice_of(const char *result, int had)
{
	if (!strcmp(result, "used")) return GC_N_NONE;
	if (!strcmp(result, "absent") || !strcmp(result, "off") || !strcmp(result, "empty") || result == NO_ROMS) return had ? GC_N_REMOVED : GC_N_NONE;
	return !strcmp(result, "read_only") ? GC_N_READ_ONLY : GC_N_UNREADABLE;
}

static unsigned wait_limit(void) { return (unsigned)atoi(pp_env("PP_GAMESCARD_WAIT_MS", WAIT_MS)); }

int pp_gc_start(const char *root, struct pp_gc_news *news)
{
	char dev[320];
#ifndef PP_GC_FAKE
	open_folders(root); /* what a menu that crashed left */
	while (card_unmount(1) == 0) { }
#endif
	const char *result = look(root, "games_card", wait_limit(), 0, dev);
	if (!g.in_use) open_folders(root);
	news->change = g.in_use ? GC_C_CARD : GC_C_NONE;
	news->notice = notice_of(result, 0);
	return g.in_use;
}

void pp_gc_settle(const char *root, struct pp_gc_news *news)
{
	const int had = g.in_use, parked = g.parked, again = g.again;
	const struct pp_gc_volume was = g.vol;
	const unsigned long long was_free = g.free;
	const struct node now = node_of(slot_dev());
	char dev[320];
	memset(news, 0, sizeof *news);
	const int gone = had && !parked && !same_node(&now, &g.node);
	if (had && !gone && !parked && !again) return;
	if (had && !parked) let_go(root, 1);
	if (had) tell(0);
	g.parked = g.again = g.read_only = 0;
	const char *result = look(root, "games_card_settle", parked ? wait_limit() : 0, parked, dev);
	const int same = had && g.in_use && same_volume(&was, &g.vol);
	if (!g.in_use) open_folders(root);
	news->change = !had && !g.in_use ? GC_C_NONE : !same ? GC_C_CARD
	             : again || card_space(dev) != was_free ? GC_C_FILES : GC_C_NONE;
	news->notice = notice_of(result, had);
	pp_gc_remember(root);
}

void pp_gc_use(const char *root, int on, struct pp_gc_news *news)
{
	const struct node now = node_of(slot_dev());
	const struct pp_gc_volume v = g.offered;
	const struct choice was = choice_of(&v);
	struct choice c = was;
	char dev[320];
	memset(news, 0, sizeof *news);
	if (!pp_gc_offered()) return;
	atomic_store(&g_asks, 0);
	c.use = on;
	choose(root, c);
	if (on == g.in_use || !same_node(&now, &g.looked)) return; /* one that has gone is settled as any other */
	if (on) {
		const char *result = look(root, "games_card_on", 0, 0, dev);
		if (!g.in_use) {
			open_folders(root);
			c = choice_of(&v);
			c.use = c.folders ? 0 : was.use; /* some of them made: by itself it would be on at the next start */
			choose(root, c);
			if (same_node(&now, &g.looked) && result != NO_ROMS) { /* still there to be tried again */
				g.offered = v;
				atomic_store(&g_offer, 1);
			}
			atomic_store(&g_asks, 0);
		}
		news->notice = notice_of(result, 0);
	} else {
		pp_gc_sync(root);
		if (let_go(root, 0) != 0) {
			pp_log("games card: still in use: %s", strerror(errno));
			let_go(root, 1);
		}
		tell(0);
		g.read_only = g.again = 0;
		open_folders(root);
		pp_log_event("games_card_off", NULL);
	}
	if (g.in_use || !on) news->change = GC_C_CARD;
	pp_gc_remember(root);
}

/* The slot's volume that is g.vol, into dev. */
static int find_volume(char dev[320])
{
	struct part part[MAX_PARTS + 1];
	unsigned long long largest;
	const int n = volumes(part, &largest);
	dev[0] = 0;
	for (int i = 0; i < n && !dev[0]; i++)
		if (same_volume(&part[i].vol, &g.vol)) snprintf(dev, 320, "%s", part[i].dev);
	return dev[0] != 0;
}

int pp_gc_rejoin(const char *root)
{
	const struct node now = node_of(slot_dev());
	char dev[320], from[700], to[700];
	int i, ok = 0;
	if (find_volume(dev) && card_mount(dev, &g.vol, 0) == 0) {
		for (i = 0; i < N_FOLDERS; i++) {
			if (!(g.folders & 1 << i)) continue;
			folder_paths(root, i, from, to);
			if (i == BIOS && !has_bios_file(g.below[BIOS])) continue; /* it would hide GAMES's from then on */
			if ((mkdir(from, 0755) != 0 && errno != EEXIST) || bind_over(from, to) != 0) break;
		}
		ok = i == N_FOLDERS;
		if (!ok) {
			while (--i >= 0) {
				folder_paths(root, i, from, to);
				if (g.folders & 1 << i) unbind(to, 1);
			}
			card_unmount(1);
		}
	}
	pp_log_event("games_card_back", "ok=%d", ok);
	if (!ok) {
		g.refused = now;
		return -1;
	}
	g.node = g.looked = now;
	atomic_store(&g_offer, 1);
	g.layers++;
	g.again = 1;
	return 0;
}

int pp_gc_park(const char *root)
{
	const unsigned long long t0 = pp_now_ms();
	const struct node now = node_of(slot_dev());
	if (!g.in_use || g.parked || g.again || !same_node(&now, &g.node)) return -1;
	char dev[320];
	pp_gc_sync(root);
	find_volume(dev);
	if (g.vol.fs != GC_FS_FAT) g.free = card_space(dev);
	const int r = let_go(root, 0);
	if (r == 0) {
		g.parked = 1;
		if (g.vol.fs == GC_FS_FAT) g.free = card_space(dev);
	}
	pp_log_event("games_card_park", "ok=%d ms=%llu%s%s", r == 0, (unsigned long long)pp_now_ms() - t0,
	             r ? " errno=" : "", r ? strerror(errno) : "");
	return r;
}

enum pp_gc_notice pp_gc_sync(const char *root)
{
	const struct node now = node_of(slot_dev());
	if (!g.in_use || g.parked || !same_node(&now, &g.node)) return GC_N_NONE;
	pp_resume_sync_games(card_dir());
	if (card_is_read_only()) {
		if (g.read_only) return GC_N_NONE;
		g.read_only = 1;
		pp_log_event("games_card_read_only", NULL);
		last_write(root, g.vol.serial, 1, 1);
		return GC_N_READ_ONLY;
	}
	/* A remount takes exFAT's mark off, and would make a volume the kernel made read-only writable again. */
	if (g.vol.fs == GC_FS_EXFAT && card_writable(NULL, &g.vol) != 0) pp_log("games card: remount: %s", strerror(errno));
	return GC_N_NONE;
}
