/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: port_mounts. */
#include "port_mounts.h"
#include "unit.h"

/* The mounts a port leaves (port_mounts.h): mountinfo's lines, the order of unmounting, and (the stand-in table, on
 * the Mac) a port's loop and bind mounts gone after it, a mount from before it kept, BOOT mounted meanwhile kept,
 * the loop freed; at the exit, what is left on GAMES. */
static void write_text(const char *path, const char *text)
{
	FILE *fh = fopen(path, "w");
	if (fh) { fputs(text, fh); fclose(fh); }
}

static int file_has(const char *path, const char *needle)
{
	char buf[8192];
	FILE *fh = fopen(path, "r");
	if (!fh) return 0;
	size_t n = fread(buf, 1, sizeof buf - 1, fh);
	fclose(fh);
	buf[n] = 0;
	return strstr(buf, needle) != NULL;
}

void test_port_mounts(void)
{
	struct pp_mnt m;
	CHECK(pp_mnt_parse_line("36 25 7:0 / /mnt/games/Saves/PORTS/godot ro,relatime - squashfs /dev/loop0 ro,errors=continue\n",
	                        &m) == 0);
	CHECK_EQ(m.id, 36); CHECK_EQ(m.parent, 25); CHECK_EQ(m.major, 7); CHECK_EQ(m.minor, 0);
	CHECK_STR(m.point, "/mnt/games/Saves/PORTS/godot"); CHECK_STR(m.source, "/dev/loop0"); CHECK_STR(m.fstype, "squashfs");
	CHECK(pp_mnt_parse_line("40 25 179:3 /Roms/PORTS/celeste/savedata /mnt/games/Saves/PORTS/.local/share/My\\040Game "
	                        "rw,noatime shared:5 master:2 - vfat /dev/mmcblk0p3 rw\n", &m) == 0);
	CHECK_STR(m.point, "/mnt/games/Saves/PORTS/.local/share/My Game"); CHECK_EQ(m.major, 179); CHECK_EQ(m.minor, 3);
	CHECK(pp_mnt_parse_line("garbage\n", &m) < 0);
	CHECK(pp_mnt_parse_line("1 2 3:4 / /x rw\n", &m) < 0); /* no "-" */
	CHECK(pp_mnt_below("/mnt/games/a", "/mnt/games"));
	CHECK(pp_mnt_below("/mnt/games/a", "/mnt/games/"));
	CHECK(!pp_mnt_below("/mnt/games", "/mnt/games"));
	CHECK(!pp_mnt_below("/mnt/gamesx/a", "/mnt/games"));
	/* Stacked at one folder (two launches) and a bind below another: the top first, the deeper before the shallower. */
	struct pp_mnt c[4];
	memset(c, 0, sizeof c);
	c[0].id = 40; c[0].parent = 25; snprintf(c[0].point, sizeof c[0].point, "/g/S/godot");
	c[1].id = 41; c[1].parent = 40; snprintf(c[1].point, sizeof c[1].point, "/g/S/godot");
	c[2].id = 42; c[2].parent = 25; snprintf(c[2].point, sizeof c[2].point, "/g/S/.local/share/C");
	c[3].id = 30; c[3].parent = 25; snprintf(c[3].point, sizeof c[3].point, "/g/a");
	int order[4];
	pp_mnt_order(c, 4, order);
	CHECK_EQ(order[0], 2); CHECK_EQ(order[1], 1); CHECK_EQ(order[2], 0); CHECK_EQ(order[3], 3);
#if defined(PP_HOST) || !defined(__linux__)
	char dir[] = "/tmp/pp-unit-mounts.XXXXXX";
	if (!mkdtemp(dir)) { CHECK(0); return; }
	char mi[300], sb[300], loopdir[300], backing[300], ops[300], busy[300];
	snprintf(mi, sizeof mi, "%s/mountinfo", dir);
	snprintf(sb, sizeof sb, "%s/block", dir);
	snprintf(ops, sizeof ops, "%s/ops", dir);
	snprintf(busy, sizeof busy, "%s/busy", dir);
	snprintf(loopdir, sizeof loopdir, "%s/block/loop0", dir);
	mkdir(sb, 0755); mkdir(loopdir, 0755);
	snprintf(loopdir, sizeof loopdir, "%s/block/loop0/loop", dir);
	mkdir(loopdir, 0755);
	snprintf(backing, sizeof backing, "%s/backing_file", loopdir);
	setenv("PP_PORTS_MOUNTINFO", mi, 1);
	setenv("PP_PORTS_SYSBLOCK", sb, 1);
	setenv("PP_PORTS_FAKE_OPS", ops, 1);
	setenv("PP_PORTS_FAKE_BUSY", busy, 1);
	write_text(busy, "/mnt/games/Saves/PORTS/busy\n");
	const char *base = "21 1 179:2 / / ro,relatime - ext4 /dev/root ro\n"
	                   "25 21 179:3 / /mnt/games rw,noatime - vfat /dev/mmcblk0p3 rw\n"
	                   "26 25 179:3 /Roms/keep /mnt/games/keep rw,noatime - vfat /dev/mmcblk0p3 rw\n";
	write_text(mi, base);
	pp_port_mounts_before("/mnt/games");
	char text[2048];
	snprintf(text, sizeof text, "%s"
	         "40 25 7:0 / /mnt/games/Saves/PORTS/godot ro - squashfs /dev/loop0 ro\n"
	         "41 40 7:1 / /mnt/games/Saves/PORTS/godot ro - squashfs /dev/loop1 ro\n"
	         "42 25 179:3 /Roms/PORTS/x/savedata /tmp/bound rw - vfat /dev/mmcblk0p3 rw\n"
	         "43 25 179:3 /Roms/PORTS/x /mnt/games/Saves/PORTS/busy rw - vfat /dev/mmcblk0p3 rw\n"
	         "44 21 179:1 / /run/paperplane-boot rw - vfat /dev/mmcblk0p1 rw\n", base);
	write_text(mi, text);
	write_text(backing, "/mnt/games/Roms/PORTS/PortMaster/libs/frt_3.5.2.squashfs\n");
	struct pp_mnt_result r = pp_port_mounts_after("/mnt/games", 0);
	CHECK(r.read_ok);
	CHECK_EQ(r.left, 4); CHECK_EQ(r.unmounted, 3); CHECK_EQ(r.lazy, 1); CHECK_EQ(r.failed, 0); CHECK_EQ(r.kept, 1);
	CHECK_EQ(r.loops, 2); /* loop0's file removed by the stand-in, loop1 already free (ENXIO) */
	CHECK(!file_has(mi, "godot") && !file_has(mi, "/tmp/bound") && !file_has(mi, "PORTS/busy"));
	CHECK(file_has(mi, "/mnt/games/keep") && file_has(mi, "/run/paperplane-boot") && file_has(mi, " /mnt/games "));
	CHECK(access(backing, F_OK) != 0);
	CHECK(file_has(ops, "umount /mnt/games/Saves/PORTS/busy lazy=1"));
	/* At the exit: the mount from before the port (below GAMES) and BOOT's: GAMES's goes, BOOT's stays. */
	write_text(ops, "");
	r = pp_games_mounts_exit("/mnt/games");
	CHECK_EQ(r.left, 1); CHECK_EQ(r.unmounted, 1); CHECK_EQ(r.failed, 0);
	CHECK(!file_has(mi, "/mnt/games/keep") && file_has(mi, "/run/paperplane-boot") && file_has(mi, " /mnt/games "));
	CHECK(!file_has(ops, "umount /mnt/games lazy") && !file_has(ops, "umount / "));
	unsetenv("PP_PORTS_MOUNTINFO"); unsetenv("PP_PORTS_SYSBLOCK"); unsetenv("PP_PORTS_FAKE_OPS"); unsetenv("PP_PORTS_FAKE_BUSY");
	unlink(mi); unlink(ops); unlink(busy); rmdir(loopdir);
	snprintf(loopdir, sizeof loopdir, "%s/block/loop0", dir); rmdir(loopdir); rmdir(sb); rmdir(dir);
#endif
}
