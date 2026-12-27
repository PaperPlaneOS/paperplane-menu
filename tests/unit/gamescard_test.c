/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: gamescard. */
#include "chip.h"
#include "gamescard.h"
#include "unit.h"

static void put16(unsigned char *b, unsigned v) { b[0] = v & 255; b[1] = v >> 8 & 255; }
static void put32(unsigned char *b, unsigned v) { put16(b, v & 0xFFFF); put16(b + 2, v >> 16); }

/* What a partition's first sector says: exFAT and FAT with their serial and "not unmounted cleanly"; a partition
 * table and an empty sector are none of ours. The ext4 superblock has its own reader. */
void test_gamescard_volume(void)
{
	unsigned char s[512] = { 0 };
	unsigned char sb[1024] = { 0 };
	struct pp_gc_volume v;
	pp_gc_volume_read(s, &v);
	CHECK_EQ(v.fs, GC_FS_OTHER);
	put16(s + 510, 0xAA55);
	pp_gc_volume_read(s, &v); /* a partition table: no volume fields */
	CHECK_EQ(v.fs, GC_FS_OTHER);
	pp_gc_ext4_read(sb, &v);
	CHECK_EQ(v.fs, GC_FS_OTHER);

	memcpy(s + 3, "EXFAT   ", 8);
	put16(s + 100, 0x5678);
	put16(s + 102, 0x1234);
	put16(s + 74, 0x0040); /* 2^22 sectors of 2^9 bytes */
	s[108] = 9;
	pp_gc_volume_read(s, &v);
	CHECK_EQ(v.fs, GC_FS_EXFAT); CHECK_EQ(v.serial, 0x12345678); CHECK_EQ(v.dirty, 0);
	CHECK_EQ(v.bytes >> 20, 2048);
	put16(s + 106, 2);
	pp_gc_volume_read(s, &v);
	CHECK_EQ(v.dirty, 1);
	s[510] = 0;
	pp_gc_volume_read(s, &v);
	CHECK_EQ(v.fs, GC_FS_OTHER);

	memset(s, 0, sizeof s);
	put16(s + 510, 0xAA55);
	put16(s + 11, 512); s[13] = 64; put16(s + 14, 32); s[16] = 2;
	put16(s + 36, 1000); /* FAT32's length: no 16-bit one */
	put16(s + 67, 0xBEEF);
	put16(s + 34, 0x0020); /* 2^21 sectors */
	s[37] = 1;
	pp_gc_volume_read(s, &v);
	CHECK_EQ(v.fs, GC_FS_FAT); CHECK_EQ(v.serial, 0xBEEF); CHECK_EQ(v.dirty, 0);
	CHECK_EQ(v.bytes >> 20, 1024);
	s[65] = 1;
	pp_gc_volume_read(s, &v);
	CHECK_EQ(v.dirty, 1);
	put16(s + 22, 200); /* FAT16: its own places */
	put16(s + 39, 0xCAFE);
	s[37] = 0;
	pp_gc_volume_read(s, &v);
	CHECK_EQ(v.serial, 0xCAFE); CHECK_EQ(v.dirty, 0);
	s[13] = 3; /* no cluster size */
	pp_gc_volume_read(s, &v);
	CHECK_EQ(v.fs, GC_FS_OTHER);

	/* ext4: magic 0xEF53, 4 KiB blocks, 64-bit block count, UUID's first word as serial, state and recover bit. */
	put16(sb + 56, 0xEF53);
	put32(sb + 24, 2);
	put32(sb + 4, 0x40000); /* 262144 blocks = 1 GiB */
	put32(sb + 104, 0x89ABCDEF);
	put16(sb + 58, 1); /* EXT4_VALID_FS */
	pp_gc_ext4_read(sb, &v);
	CHECK_EQ(v.fs, GC_FS_EXT4); CHECK_EQ(v.serial, 0x89ABCDEF); CHECK_EQ(v.dirty, 0);
	CHECK_EQ(v.bytes >> 20, 1024);
	put16(sb + 58, 0);
	pp_gc_ext4_read(sb, &v);
	CHECK_EQ(v.dirty, 1);
	put16(sb + 58, 3); /* valid, but errors detected */
	pp_gc_ext4_read(sb, &v);
	CHECK_EQ(v.dirty, 1);
	put16(sb + 58, 1);
	put32(sb + 96, 0x80 | 4); /* 64-bit and the journal needs recovery */
	put32(sb + 336, 1);
	pp_gc_ext4_read(sb, &v);
	CHECK_EQ(v.dirty, 1);
	CHECK_EQ(v.bytes, ((1ULL << 32) | 0x40000) * 4096);
	put32(sb + 96, 0x80);
	pp_gc_ext4_read(sb, &v);
	CHECK_EQ(v.dirty, 0);
	put32(sb + 24, 7); /* not an ext4 block size */
	pp_gc_ext4_read(sb, &v);
	CHECK_EQ(v.fs, GC_FS_OTHER);
}

static struct pp_gc_slot slot(int gone, int fresh, int again, int parked, int refused)
{
	return (struct pp_gc_slot){ .gone = gone, .fresh = fresh, .again = again, .parked = parked, .refused = refused };
}

static enum pp_gc_do next(struct pp_gc_slot s, int in_game, int busy) { return pp_gc_next(&s, in_game, busy); }

/* What is done about the slot, in the menu and in a game. */
void test_gamescard_next(void)
{
	/* In the menu: whatever happened is settled; a new card waits for Files and File transfer, a pulled one does not. */
	CHECK_EQ(next(slot(0, 0, 0, 0, 0), 0, 0), GC_DO_NOTHING);
	CHECK_EQ(next(slot(1, 0, 0, 0, 0), 0, 0), GC_DO_SETTLE);
	CHECK_EQ(next(slot(1, 0, 0, 0, 0), 0, 1), GC_DO_SETTLE);
	CHECK_EQ(next(slot(0, 1, 0, 0, 0), 0, 0), GC_DO_SETTLE);
	CHECK_EQ(next(slot(0, 1, 0, 0, 0), 0, 1), GC_DO_LATER);
	CHECK_EQ(next(slot(0, 0, 1, 0, 0), 0, 0), GC_DO_SETTLE);
	CHECK_EQ(next(slot(0, 0, 0, 1, 0), 0, 0), GC_DO_SETTLE);
	/* In a game: nothing but the pulled card's return, looked at once. */
	CHECK_EQ(next(slot(1, 0, 0, 0, 0), 1, 0), GC_DO_NOTHING);
	CHECK_EQ(next(slot(0, 1, 0, 0, 0), 1, 0), GC_DO_NOTHING);
	CHECK_EQ(next(slot(1, 1, 0, 0, 0), 1, 0), GC_DO_REJOIN);
	CHECK_EQ(next(slot(1, 1, 0, 0, 1), 1, 0), GC_DO_NOTHING);
	CHECK_EQ(next(slot(0, 0, 1, 0, 0), 1, 0), GC_DO_NOTHING);
}

#define UEVENT(s) pp_gc_uevent(s, sizeof(s))

/* Which of the kernel's messages are about the second slot. */
void test_gamescard_uevent(void)
{
	const struct pp_chip *was = pp_chip;
	unsetenv("PP_GAMESCARD_DEV");
	CHECK_EQ(UEVENT("add@/devices/x\0ACTION=add\0SUBSYSTEM=block\0DEVNAME=mmcblk1\0DEVTYPE=disk"), 1);
	CHECK_EQ(UEVENT("remove@/devices/x\0ACTION=remove\0DEVNAME=mmcblk1p1\0SUBSYSTEM=block"), 1);
	CHECK_EQ(UEVENT("change@/devices/x\0ACTION=change\0SUBSYSTEM=block\0DEVNAME=mmcblk0p3"), 0);
	CHECK_EQ(UEVENT("add@/devices/x\0ACTION=add\0SUBSYSTEM=bdi\0DEVNAME=mmcblk1"), 0);
	CHECK_EQ(UEVENT("change@/x\0ACTION=change\0SUBSYSTEM=power_supply\0POWER_SUPPLY_NAME=battery"), 0);
	pp_chip = &pp_chip_rk3326;
	CHECK_EQ(UEVENT("change@/devices/platform/ff380000.mmc\0ACTION=change\0DEVPATH=/devices/platform/ff380000.mmc\0SUBSYSTEM=platform"), 1);
	CHECK_EQ(UEVENT("change@/devices/platform/ff370000.dwmmc\0DEVPATH=/devices/platform/ff370000.dwmmc"), 0);
	pp_chip = &pp_chip_h700;
	CHECK_EQ(UEVENT("change@/devices/platform/ff380000.mmc\0DEVPATH=/devices/platform/ff380000.mmc"), 0);
	pp_chip = was;
	CHECK_EQ(pp_gc_uevent("", 0), 0);
}

void test_gamescard_key(void)
{
	char t[PP_GC_KEY_LEN];
	CHECK_STR(pp_gc_key_text(PP_GC_KEY(0xBEEF), t), "0000BEEF");
	CHECK_STR(pp_gc_key_text(0, t), "");
	CHECK(pp_gc_key_parse("0000BEEF") == PP_GC_KEY(0xBEEF));
	CHECK(pp_gc_key_parse("00000000") == PP_GC_KEY(0) && PP_GC_KEY(0) != 0);
	CHECK(pp_gc_key_parse("") == 0 && pp_gc_key_parse("beef") == 0 && pp_gc_key_parse("0000BEEF0") == 0);
}
