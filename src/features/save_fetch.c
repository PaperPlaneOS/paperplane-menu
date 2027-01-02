/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: another system's save for a game that has none here (save_fetch.h). */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "folders.h"
#include "gamescard.h"
#include "listing.h"
#include "pp.h"
#include "save_fetch.h"
#include "save_note.h"
#include "saves_layout.h"
#include "ss_ident.h"
#include "synced.h"

#define PATH_CAP 1400
#define NAME_CAP 300
#define SAVE_MAX 524288
#define NDS_MAX (64 << 20)
#define ROOM 16384 /* a compressed one can be a little longer than what is in it */
#define FOUND_MAX 32
#define TMP_NAME ".pp-tmp-save" /* Syncthing leaves .pp-tmp-* out */

/* ---- what fits ---- */

struct file {
	unsigned char *b;
	size_t n;
	unsigned long long size; /* what it holds: n, or what a compressed one unpacks to */
	int packed;
	const char *rom, *key;
	int picodrive; /* a core of ours wrote it */
	int changed;
};

struct rule {
	const char *keys;
	unsigned sizes[10];                     /* or none, when the check looks at the length */
	const char *(*check)(struct file *f);   /* what is wrong with it, or NULL; may change it */
	unsigned clock;                         /* the length of the .rtc that goes with it, or 0 */
	struct { const char *name, *id; } core[7]; /* RetroArch's name and muOS's, the cores whose files fit */
};

static int all(const unsigned char *b, size_t n, int v)
{
	for (size_t i = 0; i < n; i++)
		if (b[i] != v) return 0;
	return 1;
}
static int blank(const unsigned char *b, size_t n) { return all(b, n, 0) || all(b, n, 0xFF); }
static unsigned le32(const unsigned char *b) { return b[0] | (unsigned)b[1] << 8 | (unsigned)b[2] << 16 | (unsigned)b[3] << 24; }

/* VBA Next and Beetle GBA put flash and SRAM first and an EEPROM after them, at 128 KB. */
static const char *check_gba(struct file *f)
{
	const size_t eeprom = 0x20000, len = 0x2000;
	if (f->size != eeprom + len) return NULL;
	if (f->packed) return "compressed";
	if (!all(f->b, eeprom, 0xFF)) return NULL;
	memmove(f->b, f->b + eeprom, len);
	f->n = len;
	f->changed = 1;
	return NULL;
}

/* 1 when the cartridge's header puts its save off a 64 KB border: Genesis Plus GX and PicoDrive then disagree about where
 * it starts. A zipped game's header is not read: no known game has such an address. */
static int md_save_off(const char *rom)
{
	unsigned char h[0x1B8];
	const int fd = open(rom, O_RDONLY | O_CLOEXEC);
	const ssize_t n = fd >= 0 ? pread(fd, h, sizeof h, 0) : -1;
	if (fd >= 0) close(fd);
	return n == (ssize_t)sizeof h && !memcmp(h + 0x100, "SEGA", 4) && !memcmp(h + 0x1B0, "RA", 2) && (h[0x1B6] || h[0x1B7] & 0xFE);
}

static const char *check_64k(struct file *f) { return f->size > 65536 ? "size" : NULL; }

/* Genesis Plus GX cuts its file after the last byte that isn't FF; PicoDrive would read 00 there. */
static const char *check_md(struct file *f)
{
	const size_t whole = 65536;
	if (f->size > whole) return "size";
	if (!f->picodrive && !strcmp(f->key, "MD") && md_save_off(f->rom)) return "header";
	if (f->size == whole || f->size == whole / 2) return NULL;
	if (f->packed) return "compressed";
	memset(f->b + f->n, 0xFF, whole - f->n);
	f->n = whole;
	f->changed = 1;
	return NULL;
}

/* A cartridge's memory, or the changed disk sides FCEUmm keeps. */
static const char *check_nes(struct file *f)
{
	const char *dot = strrchr(f->rom, '.');
	const int disk = f->size % 65500 == 0, any = dot && !strcasecmp(dot, ".zip"), fds = dot && !strcasecmp(dot, ".fds");
	return (disk && (fds || any)) || (f->size <= 65536 && !fds) ? NULL : "size";
}

static const char *check_segacd(struct file *f)
{
	if (f->packed) return NULL;
	if (memcmp(f->b + 0x1FE0, "SEGA_CD_ROM", 11)) return "marker";
	return f->b[0x1FD0] == 0x00 && f->b[0x1FD1] == 0x7D ? "nothing_in_it" : NULL;
}

/* EEPROM, four Controller Paks, SRAM, FlashRAM. */
static const char *check_n64(struct file *f)
{
	if (f->packed) return NULL;
	int empty = blank(f->b, 0x800) && blank(f->b + 0x20800, 0x8000) && blank(f->b + 0x28800, 0x20000);
	for (int i = 0; i < 4; i++) empty &= all(f->b + 0x800 + i * 0x8000 + 0x300, 0x200, 0);
	return empty ? "nothing_in_it" : NULL;
}

static const char *check_ps(struct file *f)
{
	if (f->packed) return NULL;
	if (memcmp(f->b, "MC", 2) || f->b[0x7F] != 0x0E) return "marker";
	for (int i = 1; i <= 15; i++)
		if (f->b[i * 0x80] != 0xA0) return NULL;
	return "nothing_in_it";
}

static const char *check_pce(struct file *f) { return f->packed || !memcmp(f->b, "HUBM", 4) ? NULL : "marker"; }

/* RACE's file: 53 00, the number of blocks, the file's length, then each block's address, length and data. */
static const char *check_ngp(struct file *f)
{
	if (f->packed || f->n < 8 || f->b[0] != 0x53 || f->b[1] || le32(f->b + 4) != f->n) return "marker";
	const unsigned blocks = f->b[2] | (unsigned)f->b[3] << 8;
	size_t at = 8;
	for (unsigned i = 0; i < blocks; i++) {
		if (f->n - at < 8) return "blocks";
		const unsigned to = le32(f->b + at), len = le32(f->b + at + 4);
		at += 8;
		if (!len || len > f->n - at) return "blocks";
		if (!(to >= 0x200000 && to < 0x400000 && len <= 0x400000 - to) && !(to >= 0x800000 && to < 0xA00000 && len <= 0xA00000 - to))
			return "blocks";
		at += len;
	}
	return blocks && at == f->n ? NULL : "blocks";
}

/* The chip's bytes alone, or with DeSmuME's footer behind them, which DraStic writes too. Both cores fit a length that is
 * no chip's; no$gba packs its own. */
static const char *check_nds(struct file *f)
{
	const size_t footer = 122;
	if (!f->packed && f->n > footer && !memcmp(f->b + f->n - 16, "|-DESMUME SAVE-|", 16)) {
		f->n -= footer;
		f->size = f->n;
		f->changed = 1;
	}
	if (f->size < 512) return "size";
	return !f->packed && !memcmp(f->b, "NocashGba", 9) ? "compressed" : NULL;
}

#define GB_SIZES { 512, 2048, 8192, 32768, 65536, 131072 }
#define PICO { "PicoDrive", "picodrive" }
#define GPGX { "Genesis Plus GX", "genesis_plus_gx" }
/* A system without a row has nothing that fits, or nothing that says whose it is. */
static const struct rule g_rules[] = {
	{ " GB GBC ", GB_SIZES, NULL, 8,
	  { { "Gambatte", "gambatte" }, { "mGBA", "mgba" }, { "SameBoy", NULL }, { "VBA-M", "vbam" }, { "armGBA", NULL } } },
	{ " SGB ", GB_SIZES, NULL, 48, { { "mGBA", "mgba" } } },
	{ " GBA ", { 512, 8192, 32768, 65536, 131072, 139264 }, check_gba, 0,
	  { { "mGBA", "mgba" }, { "gpSP", "gpsp" }, { "VBA-M", "vbam" }, { "VBA Next", "vba_next" }, { "Beetle GBA", "mednafen_gba" }, { "armGBA", NULL } } },
	{ " NES ", { 0 }, check_nes, 0, { { "FCEUmm", "fceumm" }, { "Nestopia", "nestopia" }, { "QuickNES", "quicknes" } } },
	{ " SNES ", { 2048, 4096, 8192, 16384, 32768, 65536, 131072 }, NULL, 0,
	  { { "Snes9x", "snes9x" }, { "Beetle Supafaust", "mednafen_supafaust" }, { "Snes9x 2005 Plus", "snes9x2005_plus" }, { "Snes9x 2005", NULL },
	    { "Snes9x 2010", "snes9x2010" }, { "Snes9x 2002", NULL } } },
	{ " MD ", { 0 }, check_md, 0, { GPGX, PICO } },
	{ " 32X ", { 0 }, check_64k, 0, { PICO } },
	{ " SMS GG ", { 0 }, check_md, 0, { GPGX, PICO, { "Gearsystem", "gearsystem" }, { "SMS Plus GX", "smsplus" } } },
	{ " SEGACD ", { 8192 }, check_segacd, 0, { GPGX, PICO } },
	{ " N64 ", { 296960 }, check_n64, 0, { { "Mupen64Plus-Next", "mupen64plus_next" }, { "ParaLLEl N64", "parallel_n64" } } },
	{ " PS ", { 131072 }, check_ps, 0,
	  { { "PCSX-ReARMed", "pcsx_rearmed" }, { "SwanStation", "swanstation" }, { "Beetle PSX", NULL }, { "Beetle PSX HW", NULL } } },
	{ " PCE ", { 2048, 32768 }, check_pce, 0,
	  { { "Beetle PCE Fast", "mednafen_pce_fast" }, { "Beetle PCE", "mednafen_pce" }, { "Beetle SuperGrafx", NULL } } },
	{ " NGP NGPC ", { 0 }, check_ngp, 0, { { "RACE", "race" } } },
	{ " WS WSC ", { 128, 1024, 2048, 8192, 32768, 131072, 262144, 524288 }, NULL, 0, { { "Beetle WonderSwan", "mednafen_wswan" } } },
	{ " LYNX ", { 128, 256, 512, 1024, 2048 }, NULL, 0, { { "Handy", "handy" } } },
	{ " PKM ", { 8192 }, NULL, 0, { { "PokeMini", "pokemini" } } },
	/* The CD32's and the CDTV's own memory. What a game writes to a disk has no name to find it by. */
	{ " AMIGA ", { 1024, 32768 }, NULL, 0, { { "PUAE 2021", "puae2021" }, { "PUAE", "puae" } } },
	{ " NDS ", { 0 }, check_nds, 0,
	  { { "DSperate", "dsperate" }, { "arqNDS", "arq_nds" }, { "melonDS", "melonds" }, { "melonDS DS", "melondsds" }, { "DeSmuME", "desmume" },
	    { "DeSmuME 2015", "desmume2015" } } },
};

/* The longest save. */
static size_t most(const struct rule *r) { return r->check == check_nds ? NDS_MAX : SAVE_MAX; }

static const struct rule *rule_of(const struct pp_system *sys)
{
	char key[24];
	snprintf(key, sizeof key, " %s ", sys->key);
	for (size_t i = 0; i < sizeof g_rules / sizeof g_rules[0]; i++)
		if (strstr(g_rules[i].keys, key)) return &g_rules[i];
	return NULL;
}

/* ---- where it can be ---- */

/* Genesis Plus GX's backup RAM, one file for all the games of a region. */
static const char *const g_shared[] = { "scd_U.brm", "scd_E.brm", "scd_J.brm" };
#define SHARED 3

struct found {
	char path[PATH_CAP], clock[PATH_CAP];
	const char *from;
	long long mtime;
	int shared; /* 0, or its place in g_shared from 1 */
	int picodrive;
};

struct look {
	const struct rule *rule;
	const char *root, *rom;
	const char *file;       /* the game's file name, and the length of it without its extension */
	int stem;
	const char *end;        /* our core's own file instead of a .srm (save_note.h), or NULL */
	char name[NAME_CAP];    /* what the save is called here */
	char want[3][NAME_CAP]; /* what it is called on the other systems */
	int wants, shared;
	struct found f[FOUND_MAX];
	int n;
};

/* dir/name when there is such a file. clock: its clock's name without the .rtc, or NULL for the save's own. */
static void add(struct look *l, const char *dir, const char *name, const char *clock, int shared, const char *from)
{
	struct found *f = &l->f[l->n];
	struct stat st;
	if (l->n == FOUND_MAX || snprintf(f->path, sizeof f->path, "%s/%s", dir, name) >= (int)sizeof f->path) return;
	if (stat(f->path, &st) != 0 || !S_ISREG(st.st_mode)) return;
	if (!clock) clock = name;
	const int n = clock == name ? (int)pp_name_shown(name) : (int)strlen(clock);
	if (snprintf(f->clock, sizeof f->clock, "%s/%.*s.rtc", dir, n, clock) >= (int)sizeof f->clock) f->clock[0] = 0;
	f->from = from;
	f->mtime = (long long)st.st_mtime;
	f->shared = shared;
	f->picodrive = 0;
	l->n++;
}

static void in_folder(struct look *l, const char *dir, const char *from)
{
	for (int i = 0; i < l->wants; i++) add(l, dir, l->want[i], NULL, 0, from);
	for (int i = 0; i < l->shared; i++) add(l, dir, g_shared[i], NULL, i + 1, from);
}

static void by_core(struct look *l, int before, int core)
{
	for (int i = before; i < l->n; i++) l->f[i].picodrive = !strcmp(l->rule->core[core].name, "PicoDrive");
}

/* Beside the game, and in the folders some keep there for each core. One read of the folder: on FAT and exFAT each name
 * that isn't there takes a walk through all of it, too. */
static void beside(struct look *l)
{
	char dir[PATH_CAP], in[PATH_CAP];
	struct dirent *e;
	struct stat st;
	unsigned cores = 0;
	const int cap = (int)(sizeof l->rule->core / sizeof l->rule->core[0]);
	if (snprintf(dir, sizeof dir, "%.*s", (int)(l->file - l->rom - 1), l->rom) >= (int)sizeof dir) return;
	if (l->wants + l->shared == 1 && stat(dir, &st) == 0 && st.st_nlink == 2) { /* no folder in it */
		in_folder(l, dir, "beside");
		return;
	}
	DIR *d = opendir(dir);
	if (!d) return;
	while ((e = readdir(d))) {
		for (int i = 0; i < l->wants; i++)
			if (!strcasecmp(e->d_name, l->want[i])) add(l, dir, e->d_name, NULL, 0, "beside");
		for (int i = 0; i < l->shared; i++)
			if (!strcasecmp(e->d_name, g_shared[i])) add(l, dir, e->d_name, NULL, i + 1, "beside");
		if (e->d_type == DT_REG) continue;
		for (int i = 0; i < cap && l->rule->core[i].name; i++)
			if (!strcasecmp(e->d_name, l->rule->core[i].name)) cores |= 1u << i;
	}
	closedir(d);
	for (int i = 0; i < cap && l->rule->core[i].name; i++) {
		const int before = l->n;
		if (!(cores & 1u << i) || snprintf(in, sizeof in, "%s/%s", dir, l->rule->core[i].name) >= (int)sizeof in) continue;
		in_folder(l, in, "core_folder");
		by_core(l, before, i);
	}
}

/* The name of the game in a zip, without its extension: 0, or -1. */
static int zipped_name(const struct look *l, const struct pp_system *sys, char *out, size_t len)
{
	enum { TAIL = 65557 }; /* the end record and the longest comment */
	struct stat st;
	uint64_t size;
	uint32_t crc;
	int r = -1;
	const int fd = open(l->rom, O_RDONLY | O_CLOEXEC);
	unsigned char *b = fd >= 0 && fstat(fd, &st) == 0 ? malloc(TAIL) : NULL;
	if (b) {
		const size_t n = st.st_size < TAIL ? (size_t)st.st_size : TAIL;
		if (pread(fd, b, n, st.st_size - (off_t)n) == (ssize_t)n) r = ss_zip_largest(b, n, (uint64_t)st.st_size, out, len, &size, &crc);
	}
	free(b);
	if (fd >= 0) close(fd);
	if (r != 0 || !pp_name_visible(out, 0, sys->exts)) return -1;
	out[pp_name_shown(out)] = 0;
	return 0;
}

/* In dir, one of NextUI's and MinUI's folders. The save has the game's whole file name, or that of the playlist named as the
 * folder the game is in. */
static void in_tag_folder(struct look *l, const struct pp_system *sys, const char *dir, const char *rest)
{
	char path[PATH_CAP], base[NAME_CAP], name[NAME_CAP + 8], inner[NAME_CAP];
	if (snprintf(base, sizeof base, "%s", l->file) >= (int)sizeof base) return;
	if (l->file > rest) {
		const char *end = l->file - 1, *at = end;
		while (at > rest && at[-1] != '/') at--;
		if (snprintf(path, sizeof path, "%.*s/%.*s.m3u", (int)(end - l->rom), l->rom, (int)(end - at), at) < (int)sizeof path &&
		    access(path, F_OK) == 0 && snprintf(base, sizeof base, "%.*s.m3u", (int)(end - at), at) >= (int)sizeof base)
			return;
	}
	const int before = l->n, stem = (int)pp_name_shown(base), zip = !strcasecmp(base + stem, ".zip");
	if (l->end) {
		if (zip && zipped_name(l, sys, inner, sizeof inner) != 0) return;
		snprintf(name, sizeof name, "%.*s%s", zip ? (int)strlen(inner) : stem, zip ? inner : base, l->end);
		add(l, dir, name, NULL, 0, "nextui");
		return;
	}
	snprintf(name, sizeof name, "%s.sav", base);
	add(l, dir, name, base, 0, "nextui");
	snprintf(name, sizeof name, "%.*s.srm", stem, base);
	add(l, dir, name, base, 0, "nextui");
	snprintf(name, sizeof name, "%.*s.sav", stem, base);
	add(l, dir, name, base, 0, "nextui");
	for (int i = before; i < l->n; i++) l->f[i].picodrive = 1; /* the only one they have for these systems */
}

/* NextUI and MinUI: Saves/<TAG>, the tag from the last brackets of the system's folder. For a folder without one the tags
 * the system has there: our key, unless g_tags says otherwise. */
static void by_tag(struct look *l, const struct pp_system *sys, const char *top, size_t n, const char *rest)
{
	static const struct { const char *key, *tag[2]; } g_tags[] = {
		{ "GBA", { "GBA", "MGBA" } }, { "NES", { "FC", "FDS" } }, { "SNES", { "SFC", "SUPA" } }, { "N64", { NULL } }, { "WS", { NULL } }, { "WSC", { NULL } },
		{ "AMIGA", { NULL } }, { "NDS", { NULL } },
	};
	const char *key[2] = { sys->key, NULL }, *const *tag = key;
	char dir[PATH_CAP], own[PP_FOLDER_NAME];
	struct stat st;
	size_t open = n;
	while (open > 0 && top[open - 1] != '(') open--;
	if (open > 1 && open < n - 1 && top[n - 1] == ')' && n < sizeof own) {
		snprintf(own, sizeof own, "%.*s", (int)(n - 1 - open), top + open);
		key[0] = own;
	} else {
		for (size_t i = 0; i < sizeof g_tags / sizeof g_tags[0]; i++)
			if (!strcmp(g_tags[i].key, sys->key)) tag = g_tags[i].tag;
	}
	for (int i = 0; i < 2 && tag[i]; i++)
		if (snprintf(dir, sizeof dir, "%s/Saves/%s", l->root, tag[i]) < (int)sizeof dir && stat(dir, &st) == 0) in_tag_folder(l, sys, dir, rest);
}

/* muOS: its own player keeps RetroArch's kind of save by the game's folders, what a core writes itself in the core's
 * folder; its RetroArch keeps both there. */
static void muos(struct look *l, const char *card, const char *top)
{
	char dir[PATH_CAP];
	struct stat st;
	const int cap = (int)(sizeof l->rule->core / sizeof l->rule->core[0]);
	snprintf(dir, sizeof dir, "%s/MUOS", card);
	if (stat(dir, &st) != 0) return;
	for (int i = 0; i < cap && l->rule->core[i].name; i++) {
		const int before = l->n;
		const char *id = l->rule->core[i].id;
		if (id && !l->end && snprintf(dir, sizeof dir, "%s/MUOS/pickles/sram/%s/%.*s", card, id, (int)(l->file - top - 1), top) < (int)sizeof dir)
			add(l, dir, l->want[0], NULL, 0, "muos");
		if (id && (l->end || l->wants > 1) && snprintf(dir, sizeof dir, "%s/MUOS/pickles/sram/%s", card, id) < (int)sizeof dir)
			in_folder(l, dir, "muos");
		if (snprintf(dir, sizeof dir, "%s/MUOS/save/file/%s", card, l->rule->core[i].name) < (int)sizeof dir)
			in_folder(l, dir, "muos_retroarch");
		by_core(l, before, i);
	}
}

/* DraStic and DSperate, which are no cores: muOS's, knulli's, and ROCKNIX's and dArkOS's folder beside the games; and ours,
 * where a save copied by hand has another end. */
static void nds(struct look *l, const struct pp_system *sys, const char *card, const char *top, size_t n)
{
	static const char *const saves[] = { "", "/advanced_drastic/saves", "/drastic/saves", "/dsperate" };
	static const char *const muos[] = { "drastic", "drastic-legacy" };
	char dir[PATH_CAP];
	for (size_t i = 0; i < sizeof saves / sizeof saves[0]; i++)
		if (snprintf(dir, sizeof dir, "%s/Saves/%s%s", l->root, sys->folder, saves[i]) < (int)sizeof dir) in_folder(l, dir, "saves");
	for (size_t i = 0; i < sizeof muos / sizeof muos[0]; i++)
		if (snprintf(dir, sizeof dir, "%s/MUOS/save/%s/backup", card, muos[i]) < (int)sizeof dir) in_folder(l, dir, "muos");
	if (snprintf(dir, sizeof dir, "%.*s/backup", (int)(top + n - l->rom), l->rom) < (int)sizeof dir) in_folder(l, dir, "backup");
}

/* A playlist's disks: only the playlist is in the list, but one of them may have been played by itself. */
static void of_disks(struct look *l, const char *saves)
{
	size_t len;
	char name[NAME_CAP], *const text = pp_playlist_names(l->rom, &len);
	const char *file;
	for (size_t at = 0; at < len; at += strlen(text + at) + 1) {
		const int stem = pp_rom_stem(text + at, &file);
		if (snprintf(name, sizeof name, "%.*s%s", stem, file, l->end ? l->end : ".srm") < (int)sizeof name) add(l, saves, name, NULL, 0, "disk");
	}
	free(text);
}

static int newer_first(const void *a, const void *b)
{
	const struct found *x = a, *y = b;
	if (!x->shared != !y->shared) return x->shared ? 1 : -1;
	return x->mtime != y->mtime ? (x->mtime > y->mtime ? -1 : 1) : strcmp(x->path, y->path);
}

/* ---- the copy ---- */

static const char *read_whole(const char *path, unsigned char *b, size_t cap, size_t *n)
{
	struct stat st;
	const char *why = "cannot_read";
	const int fd = open(path, O_RDONLY | O_CLOEXEC);
	ssize_t got = -1;
	*n = 0;
	if (fd >= 0 && fstat(fd, &st) == 0) {
		if (st.st_size > (off_t)cap) why = "size";
		else while ((got = read(fd, b + *n, cap - *n)) > 0) *n += (size_t)got;
	}
	if (fd >= 0) close(fd);
	return got == 0 && *n == (size_t)st.st_size ? NULL : why;
}

/* f from its bytes, checked and changed by the rule: NULL, or why it is left out. */
static const char *check(const struct rule *r, struct file *f)
{
	static const unsigned char rzip[8] = { '#', 'R', 'Z', 'I', 'P', 'v', 1, '#' };
	int ok = !r->sizes[0];
	f->changed = 0;
	if (!f->n) return "no_bytes";
	f->size = f->n;
	f->packed = f->n >= 20 && !memcmp(f->b, rzip, sizeof rzip);
	if (f->packed) f->size = le32(f->b + 12) | (unsigned long long)le32(f->b + 16) << 32;
	if (!f->size || f->size > most(r) + ROOM) return "size";
	for (size_t i = 0; i < sizeof r->sizes / sizeof r->sizes[0] && r->sizes[i]; i++) ok |= f->size == r->sizes[i];
	if (!ok) return "size";
	if (!f->packed && blank(f->b, f->n)) return "blank";
	const char *why = r->check ? r->check(f) : NULL;
	if (!why && f->size > most(r)) why = "size";
	return why ? why : !f->packed && blank(f->b, f->n) ? "blank" : NULL;
}

static void stop_here(const char *where)
{
#ifdef PP_HOST
	const char *stop = getenv("PP_FETCH_STOP"); /* tests: the power goes before this file has its name */
	if (stop && !strcmp(stop, where)) _exit(77);
#endif
	(void)where;
}

/* The bytes as dir/name, dated mtime. 0, or -1 with errno, and nothing left. */
static int put(const char *dir, const char *name, const unsigned char *b, size_t n, long long mtime)
{
	char tmp[PATH_CAP + 40], path[PATH_CAP + NAME_CAP];
	const long long now = (long long)time(NULL);
	/* Never later than now, or every state made from here on would look older than its save. */
	const struct timespec t[2] = { { .tv_sec = (time_t)(mtime < now ? mtime : now) }, { .tv_sec = (time_t)(mtime < now ? mtime : now) } };
	size_t done = 0;
	ssize_t k = 0;
	snprintf(tmp, sizeof tmp, "%s/" TMP_NAME, dir);
	snprintf(path, sizeof path, "%s/%s", dir, name);
	const int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0) return -1;
	while (done < n && (k = write(fd, b + done, n - done)) > 0) done += (size_t)k;
	int ok = done == n, e = ok ? 0 : k == 0 ? ENOSPC : errno;
#ifdef PP_HOST
	if (getenv("PP_FETCH_FULL")) { ok = 0; e = ENOSPC; }
#endif
	if (ok) {
		futimens(fd, t); /* the wrong date is better than no save */
		if (fsync(fd) != 0) { ok = 0; e = errno; }
	}
	close(fd);
	stop_here(name);
	if (ok && access(path, F_OK) == 0) { /* Syncthing brought ours in the meantime */
		unlink(tmp);
		return 0;
	}
	if (ok && pp_rename_synced(tmp, path) != 0) { ok = 0; e = errno; }
	if (!ok) unlink(tmp);
	errno = e;
	return ok ? 0 : -1;
}

/* The clock first: a game with a save is not looked at again. */
static int put_clock(const struct look *l, const struct found *f, const char *dir)
{
	unsigned char b[64];
	char name[NAME_CAP], path[PATH_CAP + NAME_CAP];
	struct stat st;
	size_t n;
	if (!l->rule->clock || !f->clock[0] || stat(f->clock, &st) != 0) return 0;
	if (read_whole(f->clock, b, sizeof b, &n) || n != l->rule->clock) return 0;
	snprintf(name, sizeof name, "%.*s.rtc", l->stem, l->file);
	snprintf(path, sizeof path, "%s/%s", dir, name);
	return access(path, F_OK) != 0 && put(dir, name, b, n, (long long)st.st_mtime) == 0;
}

static void drop_clock(const struct look *l, const char *dir)
{
	char path[PATH_CAP + NAME_CAP];
	snprintf(path, sizeof path, "%s/%.*s.rtc", dir, l->stem, l->file);
	unlink(path);
}

/* ---- */

static double ms_now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}

/* The names to look for. 0, or -1: nothing can be. */
static int names(struct look *l, const struct pp_system *sys)
{
	int in_zip = 0;
	l->stem = pp_rom_stem(l->rom, &l->file);
	l->end = pp_sn_core_end(sys, &in_zip);
	int n = snprintf(l->name, sizeof l->name, "%.*s%s", l->stem, l->file, l->end ? l->end : ".srm");
	if (in_zip && !strcasecmp(l->file + l->stem, ".zip")) {
		char inner[NAME_CAP];
		if (zipped_name(l, sys, inner, sizeof inner) != 0) return -1;
		n = snprintf(l->name, sizeof l->name, "%s#%s%s", l->file, inner, l->end);
	}
	if (n >= (int)sizeof l->name) return -1;
	memcpy(l->want[l->wants++], l->name, sizeof l->name);
	if (!strcmp(sys->key, "NDS")) {
		snprintf(l->want[l->wants++], NAME_CAP, "%.*s.sav", l->stem, l->file);
		snprintf(l->want[l->wants++], NAME_CAP, "%.*s.dsv", l->stem, l->file);
	}
	if (strcmp(sys->key, "SEGACD")) return 0;
	snprintf(l->want[l->wants++], NAME_CAP, "%.*s.brm", l->stem, l->file);
	l->shared = SHARED;
	return 0;
}

static void look(struct look *l, const struct pp_system *sys, const char *top, size_t n, const char *rest)
{
	char saves[PATH_CAP];
	const char *card = pp_gc_root();
	if (!card) card = l->root;
	beside(l);
	by_tag(l, sys, top, n, rest);
	muos(l, card, top);
	if (!pp_folder_ours(sys, top, n) && snprintf(saves, sizeof saves, "%s/Saves/%.*s", l->root, (int)n, top) < (int)sizeof saves)
		in_folder(l, saves, "saves"); /* knulli's, by the folder the game is in */
	if (!strcmp(sys->key, "NDS")) nds(l, sys, card, top, n);
	pp_saves_path(l->root, sys, l->rom, saves, sizeof saves); /* knulli's Saves have our names */
	of_disks(l, saves);
	for (int i = 0; i < SHARED; i++) add(l, saves, g_shared[i], NULL, i + 1, "saves");
}

enum pp_fetch pp_save_fetch(const char *root, const struct pp_system *sys, const char *rom)
{
	static struct look l;
	char path[PATH_CAP], saves[PATH_CAP];
	const char *rest, *why = NULL, *result = "skipped";
	size_t n;
	const struct rule *rule = rule_of(sys);
	const double t0 = ms_now();
	const char *top = rule ? pp_roms_split(root, rom, &n, &rest) : NULL;
	if (!top || !*rest || pp_saves_there(root, sys, rom)) return PP_FETCH_OK;
	/* The state a game most likely has: any other is only looked for when there is something to copy. */
	if (pp_exit_state_path(root, sys, NULL, rom, path, sizeof path) == 0 && access(path, F_OK) == 0) return PP_FETCH_OK;
	memset(&l, 0, sizeof l);
	l.rule = rule;
	l.root = root;
	l.rom = rom;
	if (names(&l, sys) == 0) look(&l, sys, top, n, rest);
	const double t1 = ms_now();
	if (!l.n) {
		pp_log_event("save_look", "system=%s found=0 ms=%.1f", sys->key, t1 - t0);
		return PP_FETCH_OK;
	}
	if (pp_states_there(root, sys, rom)) {
		pp_log_event("save_look", "system=%s found=%d result=has_state ms=%.1f", sys->key, l.n, ms_now() - t0);
		return PP_FETCH_OK;
	}
	unsigned regions = 0;
	for (int i = 0; i < l.n; i++)
		if (l.f[i].shared) regions |= 1u << l.f[i].shared;
	qsort(l.f, (size_t)l.n, sizeof l.f[0], newer_first);

	struct file f = { .rom = rom, .key = sys->key };
	const struct found *from = &l.f[0];
	enum pp_fetch r = PP_FETCH_OK;
	int left = 0, clock = 0;
	size_t read = 0;
	f.b = malloc(most(rule) + ROOM);
	for (int i = 0; f.b && i < l.n; i++) {
		const struct found *c = &l.f[i];
		const char *no;
		if (c->shared && (regions & (regions - 1))) {
			no = "region"; /* whose game it is can't be told */
		} else if (!(no = read_whole(c->path, f.b, most(rule) + ROOM, &f.n))) {
			if (!i) read = f.n;
			f.picodrive = c->picodrive;
			const size_t was = f.n;
			no = check(rule, &f);
			if (!no) read = was;
		}
		if (no) {
			if (!why) why = no; /* the newest one's */
			left++;
			continue;
		}
		from = c;
		result = f.changed ? "changed" : "copied";
		errno = 0;
		if (pp_saves_dirs(root, sys, NULL, rom, saves, sizeof saves, NULL, 0) != 0) {
			if (pp_mkdir_synced(saves) != 0 && errno != EEXIST) r = errno == ENOSPC ? PP_FETCH_FULL : PP_FETCH_FAILED;
		}
		if (r == PP_FETCH_OK) {
			clock = put_clock(&l, c, saves);
			if (put(saves, l.name, f.b, f.n, c->mtime) != 0) {
				r = errno == ENOSPC ? PP_FETCH_FULL : PP_FETCH_FAILED;
				const int e = errno;
				if (clock) drop_clock(&l, saves);
				errno = e;
			}
		}
		if (r != PP_FETCH_OK) {
			result = "failed";
			why = strerror(errno);
		}
		break;
	}
	free(f.b);
	pp_log_event("save_look", "system=%s found=%d result=%s from=%s size=%zu wrote=%zu clock=%d left=%d ms=%.1f copy_ms=%.1f%s%s", sys->key, l.n, result,
	             from->from, read, *result == 'c' ? f.n : 0, clock, left, t1 - t0, ms_now() - t1, why ? " why=" : "", why ? why : "");
	return r;
}
