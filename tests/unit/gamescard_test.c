/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: gamescard. */
#include "gamescard.h"
#include "unit.h"

static void put16(unsigned char *b, unsigned v) { b[0] = v & 255; b[1] = v >> 8 & 255; }

/* What a partition's first sector says: exFAT and FAT with their serial and "not unmounted cleanly"; a partition
 * table, ext4 and an empty sector are none of ours. */
void test_gamescard_volume(void)
{
	unsigned char s[512] = { 0 };
	struct pp_gc_volume v;
	pp_gc_volume_read(s, &v);
	CHECK_EQ(v.fs, GC_FS_OTHER);
	put16(s + 510, 0xAA55);
	pp_gc_volume_read(s, &v); /* a partition table: no volume fields */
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
}
