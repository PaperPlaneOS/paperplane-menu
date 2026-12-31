/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: Ports, PortMaster's games (ports.h). */
#define _GNU_SOURCE /* unshare (sched.h): the TV hidden from a port's /sys */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#ifndef PP_HOST
#include <sched.h>     /* unshare: the TV hidden from a port's /sys (a chip with HDMI: chip.h) */
#include <sys/mount.h>
#endif
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>
#include "platform.h" /* pp_cmdline_word */

#include "lang.h"
#include "pp.h"
#include "folders.h"
#include "gamescard.h"
#include "port_mounts.h"
#include "ports.h"
#include "game_fork.h"
#include "worker.h"
#include "testlog.h" /* pp_testlog: port_group_end */
#include "hdmi.h"    /* PP_HDMI_CONNECTOR */

extern char **environ;

/* The ports' own programs first (frontend/shared/overlay/frontend/paperplane/ports-bin): ln, which turns a symbolic
 * link that GAMES cannot hold (FAT or exFAT; HOME is there) into a bind mount, as PortMaster's bind_directories does.
 * Older scripts link their settings into HOME that way (Super Mario War: without its controls file no button
 * confirms in its menus). The menu unmounts such a mount when the port ends (port_mounts.c). */
#define PORTS_PATH "PATH=/frontend/paperplane/ports-bin:/usr/bin:/bin:/usr/sbin:/sbin"
/* PaperPlane's Ports-only library folder (its image/ports.py PORTS_ONLY_LIB_DIR), first on every port's library path.
 * It holds libudev-zero's libudev.so.1, which reports input devices without a udev daemon: libinput, in PortMaster's
 * Weston runtime, uses only devices udev has initialized and tagged, and systemd's libudev.so.1 on the root reports
 * none. The folder is not on the loader's default path, so nothing the menu starts outside a port loads from it. */
#define PORTS_LIB_DIR "/usr/lib/aarch64-linux-gnu/ports"
/* This device's built-in controller as SDL maps it, by the buttons' printed labels: the first Linux line of
 * PaperPlane's file (SDL_GAMECONTROLLERCONFIG_FILE, which PaperPlane exports on an image with Ports and makes from
 * the device data), read once (pad_load).
 * Its GUID's vendor and product are what SDL's hint takes to hide it from a port while an external controller is
 * connected (ports.h). PORTS_PAD_LINE_MAX: room for any device's line (each is under 400 bytes). */
#define PORTS_PAD_LINE (g_pad.line)
#define PORTS_HIDE_BUILTIN (g_pad.hide)
#define PORTS_BUILTIN_VENDOR (g_pad.vendor)
#define PORTS_BUILTIN_PRODUCT (g_pad.product)
#define PORTS_PAD_LINE_MAX 512
static const char *pad_file(void)
{
	return pp_env("SDL_GAMECONTROLLERCONFIG_FILE", "/usr/share/paperplane/gamecontrollerdb.txt");
}
/* The paths, each replaceable on the host (tests) by its variable. */
static const char *dev_dir(void) { return pp_env("PP_PORTS_DEV", "/dev"); }
static const char *busybox(void) { return pp_env("PP_PORTS_BUSYBOX", "/bin/busybox"); }
const char *pp_ports_bash(void) { return pp_env("PP_PORTS_BASH", "/bin/bash"); }
const char *pp_ports_python(void) { return pp_env("PP_PORTS_PYTHON", "/usr/bin/python3"); }
static const char *installer(void) { return pp_env("PP_PORTS_INSTALLER", "/frontend/paperplane/pm-install.py"); }

static int g_prepared;
static int g_pm_missing = -1;

static int run_wait(char *const argv[])
{
	pid_t pid;
	posix_spawn_file_actions_t fa;
	posix_spawn_file_actions_init(&fa);
	for (int fd = 0; fd < 3; fd++) posix_spawn_file_actions_addopen(&fa, fd, "/dev/null", O_RDWR, 0);
	int err = posix_spawn(&pid, argv[0], &fa, NULL, argv, environ);
	posix_spawn_file_actions_destroy(&fa);
	if (err) return -err;
	int st = 0;
	while (waitpid(pid, &st, 0) < 0)
		if (errno != EINTR) return -errno;
	return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + (WIFSIGNALED(st) ? WTERMSIG(st) : 0);
}

static int link_once(const char *target, const char *name)
{
	char path[300];
	snprintf(path, sizeof path, "%s/%s", dev_dir(), name);
	if (symlink(target, path) == 0 || errno == EEXIST) return 0;
	return -errno;
}

static int write_file_sync(const char *path, const char *data, size_t len);

/* The panel's mounting for a port (kernel_rk3326_mainline.h): turned (the V4's built-in mounting, as the menu draws
 * it) unless the command line says pp_rotate=0 (the R36S's 7.2 kits). */
static int ports_turned(void)
{
	char word[8];
	return !(pp_cmdline_word("pp_rotate", word, sizeof word) && !strcmp(word, "0"));
}

/* RetroArch's libretro ports (2048) run the menu's RetroArch through usr/bin/retroarch with retroarch.cfg, which turns
 * the picture for this platform's built-in mounting (video_rotation 2). On a panel the right way up the turn is
 * undone as for games (main.c's runtime file): video_rotation 0 in $PAPERPLANE_RUN/retroarch-ports-runtime.cfg, which
 * the wrapper reads last when it is there. Once a boot (tmpfs; the word does not change). Without it 2048 is upside
 * down on the R36S. */
static void ports_ra_rotation(void)
{
	if (ports_turned()) return;
	static const char text[] = "# PaperPlane's menu (src/features/ports.c): this panel is the right way up\nvideo_rotation = \"0\"\n";
	char path[600];
	snprintf(path, sizeof path, "%s/retroarch-ports-runtime.cfg", pp_env("PAPERPLANE_RUN", "/run/paperplane"));
	int rc = write_file_sync(path, text, sizeof text - 1);
	pp_log_event("ports_ra_rotation", "video_rotation=0 rc=%d", rc);
}

void pp_ports_prepare(void)
{
	if (g_prepared) return;
	g_prepared = 1;
	uint64_t t0 = pp_now_ms();
	int links = link_once("/proc/self/fd", "fd") | link_once("/proc/self/fd/0", "stdin") |
	            link_once("/proc/self/fd/1", "stdout") | link_once("/proc/self/fd/2", "stderr");
	/* loop and squashfs for the ports' own runtimes (Godot's): BusyBox's modprobe, squashfs's decompressors by
	 * modules.dep (kernel_rk3326_mainline.h, "Ports"). */
	char *loop[] = { (char *)busybox(), (char *)"modprobe", (char *)"loop", NULL };
	char *squashfs[] = { (char *)busybox(), (char *)"modprobe", (char *)"squashfs", NULL };
	int rc_loop = run_wait(loop), rc_sq = run_wait(squashfs);
	char path[600];
	snprintf(path, sizeof path, "%s/Saves", pp_games_root());
	mkdir(path, 0755);
	snprintf(path, sizeof path, "%s/Saves/ports", pp_games_root());
	int home = mkdir(path, 0755) == 0 || errno == EEXIST ? 0 : -errno;
	pp_log_event("ports_prepare", "links=%d loop_rc=%d squashfs_rc=%d home=%d ms=%llu", links, rc_loop, rc_sq, home,
	             (unsigned long long)(pp_now_ms() - t0));
	if (pp_chip->rot180_env) ports_ra_rotation(); /* the RK3326's turned panel (chip.h) */
}

/* PortMaster's get_controls (its control.txt, release 2026.11.17-0700) knows no pad of this device by its
 * by-path name, so it copies the whole of PortMaster/gamecontrollerdb.txt to /tmp, and the ports put that into
 * SDL_GAMECONTROLLERCONFIG: about 470 KB, over Linux's 128 KiB for one environment string, and every program after
 * that fails with "Argument list too long". ROCKNIX and knulli put only the connected pads' lines there
 * (ROCKNIX 20261111: its mapper writes /tmp/gamecontrollerdb.txt from the pads it sees; knulli: its frontend writes
 * the connected pads' lines before each launch). Here, before every port: PortMaster's own database is moved aside,
 * untouched (gamecontrollerdb.portmaster.txt beside it, again whenever PortMaster puts a new one in
 * its folder: a rename, so it is never lost), and PortMaster's file becomes this device's controller's line plus,
 * for every other connected game controller (Bluetooth, USB), the line PortMaster's database has for it (matched
 * by SDL's GUID as SDL matches: exact, then without the name's CRC, then without the version). A pad it has no line
 * for keeps SDL's own built-in mappings. Nothing is written when the file is already that. */
#define PORTS_DB_MAX (8u << 20)    /* PortMaster's database, at most (2026.11: about 470 KB) */
#define PORTS_PADS_MAX 8
#define PORTS_LINE_MAX 2048
static const char *sys_input_dir(void) { return pp_env("PP_PORTS_SYSINPUT", "/sys/class/input"); }

static char *read_all(const char *path, size_t max, ssize_t *len)
{
	*len = -1;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return NULL;
	size_t cap = 65536, n = 0;
	char *buf = malloc(cap + 1);
	while (buf) {
		if (n == cap) {
			if (cap >= max) break;
			char *more = realloc(buf, cap * 2 + 1);
			if (!more) { free(buf); buf = NULL; break; }
			buf = more;
			cap *= 2;
		}
		ssize_t got = read(fd, buf + n, cap - n);
		if (got < 0 && errno == EINTR) continue;
		if (got <= 0) break;
		n += (size_t)got;
	}
	close(fd);
	if (!buf) return NULL;
	buf[n] = 0;
	*len = (ssize_t)n;
	return buf;
}

static int read_line_file(const char *dir, const char *name, char *out, size_t len)
{
	char path[700];
	snprintf(path, sizeof path, "%s/%s", dir, name);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	ssize_t got = read(fd, out, len - 1);
	close(fd);
	if (got <= 0) return -1;
	out[got] = 0;
	out[strcspn(out, "\n")] = 0;
	return 0;
}

static int read_hex_file(const char *dir, const char *name, unsigned *v)
{
	char text[32], *end;
	if (read_line_file(dir, name, text, sizeof text)) return -1;
	unsigned long x = strtoul(text, &end, 16);
	if (end == text || x > 0xffff) return -1;
	*v = (unsigned)x;
	return 0;
}

/* SDL 2.32's SDL_crc16 (CRC-16/ARC) of the device's name, which its evdev GUID carries. */
static unsigned sdl_crc16(const char *s)
{
	unsigned crc = 0;
	for (; *s; s++) {
		crc ^= (unsigned char)*s;
		for (int i = 0; i < 8; i++) crc = (crc & 1) ? (crc >> 1) ^ 0xA001 : crc >> 1;
	}
	return crc & 0xffff;
}

/* A game controller as SDL sees it: a key in BTN_JOYSTICK..BTN_THUMBR (0x120-0x13e) among its key capabilities
 * (the kernel's text: hex words, the highest first). */
static int has_pad_buttons(const char *dir)
{
	char text[1024];
	if (read_line_file(dir, "capabilities/key", text, sizeof text)) return 0;
	char *words[64];
	int n = 0;
	for (char *t = strtok(text, " "); t && n < 64; t = strtok(NULL, " ")) words[n++] = t;
	const int bits = (int)(sizeof(unsigned long) * 8);
	for (int code = 0x120; code <= 0x13e; code++) {
		int w = n - 1 - code / bits;
		if (w < 0) continue;
		unsigned long v = strtoul(words[w], NULL, 16);
		if (v >> (code % bits) & 1) return 1;
	}
	return 0;
}

/* The 16 GUID bytes of SDL's evdev form (SDL_CreateJoystickGUID): bus, the name's CRC, vendor, 0, product, 0,
 * version (16-bit little-endian each), then 0 and 0. */
static void make_guid(unsigned char g[16], unsigned bus, unsigned crc, unsigned vendor, unsigned product, unsigned version)
{
	const unsigned w[8] = { bus, crc, vendor, 0, product, 0, version, 0 };
	for (int i = 0; i < 8; i++) { g[2 * i] = w[i] & 0xff; g[2 * i + 1] = w[i] >> 8; }
}

static int parse_guid(const char *text, unsigned char g[16])
{
	for (int i = 0; i < 16; i++) {
		unsigned v;
		char hex[3] = { text[2 * i], text[2 * i + 1], 0 };
		if (!hex[0] || !hex[1] || sscanf(hex, "%2x", &v) != 1) return -1;
		g[i] = (unsigned char)v;
	}
	return text[32] == ',' ? 0 : -1;
}

/* The device's line (PORTS_PAD_LINE, with its newline; "" when the file has none), its vendor and product and the hint
 * that hides them, from pad_file(): its first line that is no comment, has a GUID and says platform:Linux. */
static struct {
	int read;
	char line[PORTS_PAD_LINE_MAX];
	char hide[64];
	unsigned vendor, product;
} g_pad;

static void pad_load(void)
{
	if (g_pad.read) return;
	g_pad.read = 1;
	ssize_t len;
	char *text = read_all(pad_file(), 1u << 16, &len);
	for (const char *line = text; line && *line;) {
		const char *nl = strchr(line, '\n');
		size_t n = nl ? (size_t)(nl - line) : strlen(line);
		unsigned char g[16];
		if (n > 33 && n < PORTS_PAD_LINE_MAX - 1 && line[0] != '#' && !parse_guid(line, g)) {
			memcpy(g_pad.line, line, n);
			g_pad.line[n] = 0;
			if (strstr(g_pad.line, "platform:Linux,")) {
				g_pad.line[n] = '\n';
				g_pad.line[n + 1] = 0;
				g_pad.vendor = g[4] | (unsigned)g[5] << 8;
				g_pad.product = g[8] | (unsigned)g[9] << 8;
				snprintf(g_pad.hide, sizeof g_pad.hide, "SDL_GAMECONTROLLER_IGNORE_DEVICES=0x%04x/0x%04x", g_pad.vendor,
				         g_pad.product);
				break;
			}
			g_pad.line[0] = 0;
		}
		line = nl ? nl + 1 : NULL;
	}
	free(text);
	if (!g_pad.line[0] || pp_testlog)
		pp_log_event("ports_pad", "line=%d bytes=%lld vendor=%04x product=%04x", g_pad.line[0] != 0, (long long)len,
		             g_pad.vendor, g_pad.product);
}

/* 3 exact, 2 the same but for the name's CRC (either is 0), 1 also the version (the line's is 0 or ignored), 0 none. */
static int guid_match(const unsigned char d[16], const unsigned char l[16])
{
	if (!memcmp(d, l, 16)) return 3;
	unsigned dc = d[2] | d[3] << 8, lc = l[2] | l[3] << 8;
	if (dc && lc && dc != lc) return 0;
	if (memcmp(d, l, 2) || memcmp(d + 4, l + 4, 8) || memcmp(d + 14, l + 14, 2)) return 0;
	return memcmp(d + 12, l + 12, 2) ? 1 : 2;
}

/* The best Linux line of db for the GUID, copied into out with its newline; 0 when none. */
static int db_line_for(const char *db, const unsigned char guid[16], char *out, size_t len)
{
	int best = 0;
	for (const char *line = db; line && *line;) {
		const char *nl = strchr(line, '\n');
		size_t n = nl ? (size_t)(nl - line) : strlen(line);
		unsigned char g[16];
		if (n > 33 && n < len - 1 && line[0] != '#' && !parse_guid(line, g)) {
			int m = guid_match(guid, g);
			if (m > best) {
				char copy[PORTS_LINE_MAX];
				memcpy(copy, line, n);
				copy[n] = 0;
				if (copy[n - 1] == '\r') copy[--n] = 0;
				if (strstr(copy, "platform:Linux")) {
					best = m;
					memcpy(out, copy, n);   /* n < len - 1: the line, its newline and the end fit */
					out[n] = '\n';
					out[n + 1] = 0;
				}
			}
		}
		line = nl ? nl + 1 : NULL;
	}
	return best;
}

static int write_file_sync(const char *path, const char *data, size_t len)
{
	char tmp[760];
	snprintf(tmp, sizeof tmp, "%s.pp-new", path);
	int rc = 0;
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0 || write(fd, data, len) != (ssize_t)len || fsync(fd) != 0) rc = -errno;
	if (fd >= 0) close(fd);
	if (!rc && pp_rename_synced(tmp, path) != 0) rc = -errno;
	if (rc) unlink(tmp);
	return rc;
}

static void sync_dir(const char *dir)
{
	int fd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (fd >= 0) {
		fsync(fd);
		close(fd);
	}
}

/* A connected game controller other than this device's own (/sys/class/input/event*: a key in BTN_JOYSTICK..BTN_THUMBR,
 * vendor not 0, not the built-in pad's GUID), once by its GUID. None without the device's line (no gamepad file): the
 * built-in pad could not be told apart, and nothing is hidden then anyway (PORTS_HIDE_BUILTIN comes from that line). */
struct port_pad {
	unsigned char guid[16];
	unsigned vendor, product;
};

static int connected_pads(struct port_pad *pads, int max)
{
	unsigned char builtin[16];
	if (parse_guid(PORTS_PAD_LINE, builtin)) return 0;
	int n = 0;
	DIR *d = opendir(sys_input_dir());
	struct dirent *e;
	while (d && n < max && (e = readdir(d))) {
		if (strncmp(e->d_name, "event", 5)) continue;
		char dev[700], name[256];
		snprintf(dev, sizeof dev, "%s/%s/device", sys_input_dir(), e->d_name);
		unsigned bus, vendor, product, version;
		if (read_line_file(dev, "name", name, sizeof name) || read_hex_file(dev, "id/bustype", &bus) ||
		    read_hex_file(dev, "id/vendor", &vendor) || read_hex_file(dev, "id/product", &product) ||
		    read_hex_file(dev, "id/version", &version) || !vendor || !has_pad_buttons(dev))
			continue;
		unsigned char g[16];
		make_guid(g, bus, sdl_crc16(name), vendor, product, version);
		int dup = !memcmp(builtin, g, 16);
		for (int i = 0; i < n; i++) dup |= !memcmp(pads[i].guid, g, 16);
		if (dup) continue;
		memcpy(pads[n].guid, g, 16);
		pads[n].vendor = vendor;
		pads[n].product = product;
		n++;
	}
	if (d) closedir(d);
	return n;
}

static void ports_controls(const struct port_pad *list, int n_pads)
{
	char dir[600], path[700], keep[700], ours[700], old[700];
	if (!PORTS_PAD_LINE[0]) return; /* no line for this device (pad_load says so): PortMaster's file stays as it is */
	snprintf(dir, sizeof dir, "%s/Roms/ports/PortMaster", pp_games_root());
	struct stat st;
	if (stat(dir, &st) != 0 || !S_ISDIR(st.st_mode)) return;
	snprintf(path, sizeof path, "%s/gamecontrollerdb.txt", dir);
	snprintf(keep, sizeof keep, "%s/gamecontrollerdb.portmaster.txt", dir);
	snprintf(ours, sizeof ours, "%s/gamecontrollerdb.paperplane.txt", dir);
	/* An earlier version set it aside on GAMES. */
	snprintf(old, sizeof old, "%s/PaperPlane/ports/portmaster-gamecontrollerdb.txt", pp_games_root());
	if (!pp_gc_card() && access(keep, F_OK) != 0 && rename(old, keep) == 0) sync_dir(dir);
	ssize_t got, n_ours;
	char *have = read_all(path, PORTS_DB_MAX, &got), *mine = read_all(ours, PORTS_DB_MAX, &n_ours);
	const size_t pad_len = strlen(PORTS_PAD_LINE) < PORTS_PAD_LINE_MAX ? strlen(PORTS_PAD_LINE) : PORTS_PAD_LINE_MAX - 1;
	int kept = 0;
	/* PortMaster's own file: set aside as it is. Not one this wrote, on this device (it starts with the pad's line) or, on
	 * a games card, on another. */
	const int written_here = got > 0 && (((size_t)got >= pad_len && !memcmp(have, PORTS_PAD_LINE, pad_len)) ||
	                                     (n_ours == got && !memcmp(have, mine, (size_t)got)));
	free(mine);
	if (got > 0 && !written_here) kept = pp_rename_synced(path, keep) == 0 ? 1 : -errno;
	if (kept < 0) {
		/* Not set aside (it stays PortMaster's): left alone, so it is never lost. */
		free(have);
		pp_log_event("ports_controls", "written=0 rc=%d was_bytes=%lld kept=0", kept, (long long)got);
		return;
	}
	ssize_t db_len;
	char *db = read_all(access(keep, F_OK) == 0 ? keep : old, PORTS_DB_MAX, &db_len);
	char want[PORTS_PADS_MAX * PORTS_LINE_MAX + PORTS_PAD_LINE_MAX];
	size_t used = pad_len;
	memcpy(want, PORTS_PAD_LINE, pad_len);
	want[used] = 0;
	int pads = n_pads, matched = 0;
	for (int i = 0; i < n_pads; i++) {
		char line[PORTS_LINE_MAX];
		if (db && db_line_for(db, list[i].guid, line, sizeof line) && !strstr(want, line)) {
			size_t n = strlen(line);
			memcpy(want + used, line, n + 1);
			used += n;
			matched++;
		}
	}
	free(db);
	int rc = 0, written = 0;
	if (kept || got != (ssize_t)used || memcmp(have, want, used)) {
		rc = write_file_sync(ours, want, used);
		if (!rc) rc = write_file_sync(path, want, used);
		written = !rc;
	}
	free(have);
	if (written || rc)
		pp_log_event("ports_controls", "written=%d rc=%d was_bytes=%lld kept=%d pads=%d matched=%d bytes=%zu", written, rc,
		             (long long)got, kept, pads, matched, used);
}

/* PortMaster's libgl_<CFW>.txt for this system (PortMaster names the CFW from /etc/os-release: PaperPlane), which the
 * ports that use OpenGL source: PortMaster ships none for PaperPlane, so they would take libgl_default.txt, always
 * gl4es (OpenGL 2.1 drawn with OpenGL ES). This one says desktop OpenGL: Mesa's, through the ports' SDL2 (built with
 * desktop OpenGL), never gl4es; no glxinfo check (a working glxinfo tells some ports' scripts, GTA Vice City's among
 * them, that there is a display server). Its lines are PortMaster's libs lines (libgl_ROCKNIX.txt, MIT, 2026.06.23
 * release; THIRD_PARTY.md). Written into PortMaster's folder before every port (as the controller file), only when it
 * is not already this. */
static const char ports_libgl[] =
	"#!/bin/bash\n"
	"#\n"
	"# SPDX-License-Identifier: MIT\n"
	"#\n"
	"# PaperPlane's, written here by PaperPlane's menu before each port: desktop OpenGL\n"
	"# is Mesa's (no gl4es). The libs lines are PortMaster's libgl_ROCKNIX.txt's.\n"
	"#\n"
	"# NOTE: This script uses $PWD to setup the libs directory!\n"
	"# Before calling this, ensure you are on the port root directory.\n"
	"\n"
	"# This sets up the standard libs directory.\n"
	"if [ -d \"$PWD/libs.$DEVICE_ARCH\" ]; then\n"
	"  export LD_LIBRARY_PATH=\"$PWD/libs.$DEVICE_ARCH:$LD_LIBRARY_PATH\"\n"
	"elif [ -d \"$PWD/libs\" ]; then\n"
	"  export LD_LIBRARY_PATH=\"$PWD/libs:$LD_LIBRARY_PATH\"\n"
	"fi\n";

static void ports_libgl_file(void)
{
	char dir[600], path[700];
	snprintf(dir, sizeof dir, "%s/Roms/ports/PortMaster", pp_games_root());
	struct stat st;
	if (stat(dir, &st) != 0 || !S_ISDIR(st.st_mode)) return;
	snprintf(path, sizeof path, "%s/libgl_PaperPlane.txt", dir);
	const size_t len = sizeof ports_libgl - 1;
	ssize_t got;
	char *have = read_all(path, 4 * len, &got);
	int same = got == (ssize_t)len && !memcmp(have, ports_libgl, len);
	free(have);
	if (same) return;
	int rc = write_file_sync(path, ports_libgl, len);
	pp_log_event("ports_libgl", "written=%d rc=%d was_bytes=%lld", !rc, rc, (long long)got);
}

/* No chip has both the TV and a turned panel (chip.h hdmi, rot180_env; tests/unit/chip_test.c checks): their RetroArch
 * lines would share retroarch-ports-runtime.cfg; write both in one place first if one ever does. */
static int g_out_tv;
static const char *g_out_pcm; /* pp_ports_sound */
static char g_out_scale[48];

/* The TV's connector for RetroArch's libretro ports (usr/bin/retroarch reads the file last when it is there): its KMS
 * context takes the n-th connected connector, the panel first, so 2 is the TV's (main.c's runtime file for games). On
 * the panel no file. Written only when it changes (tmpfs). */
static void ports_ra_output(int tv)
{
	static int written = -1;
	static const char text[] = "# PaperPlane's menu (src/features/ports.c): the picture on the TV\nvideo_monitor_index = \"2\"\n";
	if (tv == written) return;
	char path[600];
	snprintf(path, sizeof path, "%s/retroarch-ports-runtime.cfg", pp_env("PAPERPLANE_RUN", "/run/paperplane"));
	int rc = tv ? write_file_sync(path, text, sizeof text - 1) : (unlink(path) == 0 || errno == ENOENT) ? 0 : -errno;
	if (!rc) written = tv;
	pp_log_event("ports_ra_output", "tv=%d rc=%d", tv, rc);
}

void pp_ports_output(int tv, int panel_w, int panel_h)
{
	g_out_tv = tv;
	snprintf(g_out_scale, sizeof g_out_scale, "SDL_KMSDRM_SCALE_FROM=%dx%d", panel_w, panel_h);
	ports_ra_output(tv);
}

void pp_ports_sound(const char *pcm)
{
	static char word[64];
	if (pcm) snprintf(word, sizeof word, "PP_ALSA_PCM=%s", pcm);
	g_out_pcm = pcm ? word : NULL;
}

static int open_port_log_read(const char *script);

void pp_ports_log_sdl_lines(const char *script)
{
	int fd = open_port_log_read(script);
	FILE *f = fd >= 0 ? fdopen(fd, "r") : NULL;
	if (!f) {
		if (fd >= 0) close(fd);
		return;
	}
	char line[700];
	int kept = 0, dropped = 0;
	while (fgets(line, sizeof line, f)) {
		if (strncmp(line, "PP_SDL ", 7)) continue;
		if (kept == 40) { dropped++; continue; }
		kept++;
		line[strcspn(line, "\r\n")] = 0;
		line[300] = 0; /* log.c's lines are 768 bytes */
		for (char *p = line; *p; p++)
			if (*p == '\'' || (unsigned char)*p < 32) *p = '?';
		pp_log_event("port_sdl", "line='%s'", line + 7);
	}
	if (dropped) pp_log_event("port_sdl", "dropped=%d", dropped);
	fclose(f);
}

char **pp_ports_environment(char **base)
{
	static char home[640], ld[1200];
	snprintf(home, sizeof home, "HOME=%s/Saves/ports", pp_games_root());
	size_t n = 0;
	while (base[n]) n++;
	char **env = calloc(n + 8, sizeof *env); /* and LD_LIBRARY_PATH, the turn's or the output's four (ports.h pp_ports_output) */
	if (!env) return base;
	const char *old = "";
	size_t k = 0;
	for (size_t i = 0; i < n; i++) {
		if (!strncmp(base[i], "HOME=", 5) || !strncmp(base[i], "PATH=", 5) || !strncmp(base[i], "MALLOC_ARENA_MAX=", 17))
			continue;
		if (!strncmp(base[i], "LD_LIBRARY_PATH=", 16)) {
			old = base[i] + 16;
			continue;
		}
		env[k++] = base[i];
	}
	env[k++] = home;
	env[k++] = (char *)PORTS_PATH;
	snprintf(ld, sizeof ld, "LD_LIBRARY_PATH=" PORTS_LIB_DIR "%s%s", *old ? ":" : "", old);
	env[k++] = ld;
	/* The panel's mounting: the turn for SDL (PaperPlane's packages/sdl2/patches/0007), unless the panel is the
	 * right way up (a chip whose panel can be turned: chip.h rot180_env). */
	if (pp_chip->rot180_env && ports_turned()) env[k++] = (char *)pp_chip->rot180_env;
	/* The output (ports.h pp_ports_output, pp_ports_sound): on the TV, its connector and the panel's size for SDL; the
	 * sound's PCM for ALSA; on a test boot, SDL's frame log. The menu's own environment has none of these. */
	if (g_out_tv) {
		env[k++] = (char *)"SDL_KMSDRM_CONNECTOR=" PP_HDMI_CONNECTOR;
		env[k++] = g_out_scale;
	}
	if (g_out_pcm) env[k++] = (char *)g_out_pcm;
	/* SDL's frame log: the H700's test-boot record (main.c reads it back there only). */
	if (pp_testlog && pp_on_h700()) env[k++] = (char *)"SDL_KMSDRM_STATS=1";
	env[k] = NULL;
	return env;
}

static int open_log(const char *name)
{
	char path[600];
	snprintf(path, sizeof path, "%s/PaperPlane/logs", pp_games_root());
	mkdir(path, 0755);
	snprintf(path, sizeof path, "%s/PaperPlane/logs/%s", pp_games_root(), name);
	return open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
}

/* A port's own name: its script's, without the folder and ".sh" ("Battle for Wesnoth"). */
void pp_ports_log_name(const char *script, char *out, size_t len)
{
	const char *b = strrchr(script, '/');
	snprintf(out, len, "%s", b ? b + 1 : script);
	size_t n = strlen(out);
	if (n > 3 && !strcmp(out + n - 3, ".sh")) out[n - 3] = 0;
	for (char *c = out; *c; c++)
		if (*c == '/' || (unsigned char)*c < 0x20) *c = '_';
}

/* The port's log as open_port_log names it, for reading. */
static int open_port_log_read(const char *script)
{
	char name[300], path[700];
	pp_ports_log_name(script, name, sizeof name);
	snprintf(path, sizeof path, "%s/PaperPlane/logs/ports/%s.txt", pp_games_root(), name);
	return open(path, O_RDONLY | O_CLOEXEC);
}

/* PaperPlane/logs/ports/<the port's name><suffix>, new each time. */
static int open_port_log(const char *script, const char *suffix)
{
	char name[300], rel[340];
	pp_ports_log_name(script, name, sizeof name);
	snprintf(rel, sizeof rel, "ports/%s%s", name, suffix);
	char dir[600];
	snprintf(dir, sizeof dir, "%s/PaperPlane/logs", pp_games_root());
	mkdir(dir, 0755);
	snprintf(dir, sizeof dir, "%s/PaperPlane/logs/ports", pp_games_root());
	mkdir(dir, 0755);
	return open_log(rel);
}

/* ---- The port's group gone before the display is taken back (ports.h pp_ports_group_end; every device) ---- */
/* <proc>/<name>/stat's process group and state: 0, or -1 (gone, not a process). */
static int proc_pgrp(const char *proc, const char *name, int *pgrp, char *state)
{
	char path[600], buf[512];
	if (name[0] < '1' || name[0] > '9') return -1;
	snprintf(path, sizeof path, "%s/%s/stat", proc, name);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	ssize_t n = read(fd, buf, sizeof buf - 1);
	close(fd);
	if (n <= 0) return -1;
	buf[n] = 0;
	const char *rp = strrchr(buf, ')'); /* the name may hold spaces and brackets: the fields after its last ')' */
	int ppid;
	return rp && sscanf(rp + 1, " %c %d %d", state, &ppid, pgrp) == 3 ? 0 : -1;
}

/* The port's group's processes that have not exited: 0 none. A zombie has exited (its files, the DRM card among them,
 * are closed before it waits for its parent). Without <proc> (the host tests on the Mac), kill(-group, 0) alone. */
static int group_left(pid_t group)
{
	if (kill(-group, 0) != 0) return 0;
	const char *proc = pp_env("PP_PROC", "/proc");
	DIR *d = opendir(proc);
	if (!d) return 1;
	int left = 0, pgrp;
	char state;
	struct dirent *e;
	while ((e = readdir(d)))
		if (proc_pgrp(proc, e->d_name, &pgrp, &state) == 0 && pgrp == group && state != 'Z' && state != 'X') left++;
	closedir(d);
	return left;
}

#define GROUP_WAIT_MS 2000
#define GROUP_KILL_WAIT_MS 500
void pp_ports_group_end(pid_t group, int stopped)
{
	int left = group_left(group);
	if (!left) {
		kill(-group, SIGKILL); /* zombies only, or nothing: as before */
		return;
	}
	uint64_t t0 = pp_now_ms();
	if (!stopped) kill(-group, SIGTERM); /* what the script left: asked first (the menu's stop asked once already) */
	int n;
	while ((n = group_left(group)) > 0 && pp_now_ms() - t0 < GROUP_WAIT_MS) usleep(20000);
	uint64_t waited = pp_now_ms() - t0;
	int killed = n;
	kill(-group, SIGKILL);
	if (n > 0) {
		uint64_t t1 = pp_now_ms();
		while ((n = group_left(group)) > 0 && pp_now_ms() - t1 < GROUP_KILL_WAIT_MS) usleep(5000);
	}
	if (pp_testlog)
		pp_log_event("port_group_end", "left=%d stopped=%d waited_ms=%llu killed=%d still=%d ms=%llu", left, stopped,
		             (unsigned long long)waited, killed, n, (unsigned long long)(pp_now_ms() - t0));
}

/* ---- The TV hidden from a port's /sys while the TV is the output (ports.h pp_ports_output) ---- */
static struct {
	int on;                                         /* this launch: the child hides the TV */
	char status[700], modes[700];                   /* the connector's files */
	char fake_status[600], fake_modes[600];         /* what the port reads there instead ($PAPERPLANE_RUN, tmpfs) */
#ifdef PP_HOST
	char host_fail[16];                             /* PP_FAKE_TV_HIDE: the step that fails (host tests) */
#endif
} g_hide;
#ifdef PP_HOST
static char g_sh_host_fail[16];                         /* PP_FAKE_OWN_SH: likewise for own_sh_child */
#endif
struct child_report { char step[12]; int err; }; /* the child's word when a step failed: nothing when all went well */

/* Before the fork (the main thread): on the TV, the connector's paths and the stand-in files (written once a boot). */
static void tv_hide_prepare(void)
{
	static int made;
	g_hide.on = 0;
	const char *tv = g_out_tv ? pp_hdmi_dir() : NULL;
	if (!tv) return;
	const char *run = pp_env("PAPERPLANE_RUN", "/run/paperplane");
	snprintf(g_hide.fake_status, sizeof g_hide.fake_status, "%s/port-tv-status", run);
	snprintf(g_hide.fake_modes, sizeof g_hide.fake_modes, "%s/port-tv-modes", run);
	if (!made) {
		made = write_file_sync(g_hide.fake_status, "disconnected\n", 13) == 0 && write_file_sync(g_hide.fake_modes, "", 0) == 0;
		if (!made) {
			pp_log_event("port_tv_hidden", "ok=0 step=files err=%d", errno);
			return;
		}
	}
	snprintf(g_hide.status, sizeof g_hide.status, "%s/status", tv);
	snprintf(g_hide.modes, sizeof g_hide.modes, "%s/modes", tv);
	if (access(g_hide.modes, F_OK) != 0) g_hide.modes[0] = 0;
#ifdef PP_HOST
	snprintf(g_hide.host_fail, sizeof g_hide.host_fail, "%s", pp_env("PP_FAKE_TV_HIDE", ""));
#endif
	g_hide.on = 1;
}

/* In a child, before execve (the child of a process with threads: system calls only): a mount namespace of its own,
 * nothing in it shared back. NULL, or the step that failed (*err its errno). */
#ifndef PP_HOST
static const char *own_mounts_child(int *err)
{
	if (unshare(CLONE_NEWNS) != 0) return *err = errno, "unshare";
	if (mount("none", "/", NULL, MS_REC | MS_PRIVATE, NULL) != 0) return *err = errno, "private";
	return NULL;
}
#endif

/* In the port's child: own_mounts_child, and the stand-ins bound over the connector's status and modes. A step that
 * fails: the port then starts as it is. */
static const char *tv_hide_child(int *err)
{
#ifndef PP_HOST
	const char *step = own_mounts_child(err);
	if (step) return step;
	if (mount(g_hide.fake_status, g_hide.status, NULL, MS_BIND, NULL) != 0) return *err = errno, "status";
	if (g_hide.modes[0] && mount(g_hide.fake_modes, g_hide.modes, NULL, MS_BIND, NULL) != 0) return *err = errno, "modes";
	return NULL;
#else
	*err = EPERM;
	return g_hide.host_fail[0] ? g_hide.host_fail : NULL;
#endif
}

/* Likewise for a program with a /bin/sh of its own (ports.h pp_ports_spawn_program): sh bound over the device's, which is
 * a link to BusyBox, so BusyBox's other commands are sh there too: only for a program that needs none of them. */
static const char *own_sh_child(const char *sh, int *err)
{
#ifndef PP_HOST
	const char *step = own_mounts_child(err);
	if (step) return step;
	if (mount(sh, "/bin/sh", NULL, MS_BIND, NULL) != 0) return *err = errno, "sh";
	return NULL;
#else
	(void)sh;
	*err = EPERM;
	return g_sh_host_fail[0] ? g_sh_host_fail : NULL;
#endif
}

/* After the fork: the child's word (at most 1 s: it comes before its execve, whose close of the pipe ends the
 * read). 1 when every step went well; a failure is logged as event, on every boot. */
static int child_result(int fd, const char *event)
{
	struct child_report r;
	memset(&r, 0, sizeof r);
	struct pollfd p = { .fd = fd, .events = POLLIN };
	ssize_t n = -1;
	int pr = poll(&p, 1, 1000), err = pr < 0 ? errno : ETIMEDOUT;
	if (pr > 0 && (n = read(fd, &r, sizeof r)) < 0) err = errno;
	close(fd);
	r.step[sizeof r.step - 1] = 0;
	if (n == (ssize_t)sizeof r) pp_log_event(event, "ok=0 step=%s err=%d", r.step, r.err);
	else if (n < 0) pp_log_event(event, "ok=0 step=wait err=%d", err); /* not known: the program runs */
	else return 1;
	return 0;
}

/* ---- PortMaster's display size as a port has it (ports.h pp_ports_pm_size_log; test boots) ---- */
void pp_ports_pm_size_log(pid_t group, const char *why)
{
	char path[600];
	static char env[65536];
	const char *proc = pp_env("PP_PROC", "/proc");
	int procs = 0, w = -1, h = -1;
	pid_t found = 0;
	DIR *d = opendir(proc);
	struct dirent *e;
	while (d && !found && (e = readdir(d))) {
		int pgrp;
		char state;
		if (proc_pgrp(proc, e->d_name, &pgrp, &state) != 0 || pgrp != group) continue;
		procs++;
		snprintf(path, sizeof path, "%s/%s/environ", proc, e->d_name);
		int fd = open(path, O_RDONLY | O_CLOEXEC);
		if (fd < 0) continue;
		ssize_t n;
		size_t got = 0;
		while (got < sizeof env && (n = read(fd, env + got, sizeof env - got)) > 0) got += (size_t)n;
		close(fd);
		if (pp_ports_env_size(env, got, &w, &h)) found = (pid_t)atoi(e->d_name);
	}
	if (d) closedir(d);
	if (found) pp_log_event("port_pm_size", "size=%dx%d procs=%d why=%s", w, h, procs, why);
	else pp_log_event("port_pm_size", "size=- procs=%d why=%s%s", procs, why, d ? "" : " proc=none");
}

/* prog with argv in dir (a relative prog is found there), in its own process group, with env and the hint that hides
 * the device's buttons while one of the n_pads controllers is connected; stdin /dev/null, stdout and stderr into
 * log_fd, which it closes. sh: its own /bin/sh (own_sh_child), or NULL; never with the TV hidden (g_hide.on). */
static pid_t spawn(const char *dir, const char *prog, char *const argv[], char **env, const struct port_pad *pads, int n_pads,
                   int log_fd, const char *sh)
{
	int step_pipe[2] = { -1, -1 };
	if ((g_hide.on || sh) && pipe(step_pipe) == 0) {
		fcntl(step_pipe[0], F_SETFD, FD_CLOEXEC);
		fcntl(step_pipe[1], F_SETFD, FD_CLOEXEC);
	}
	uint64_t t_child = pp_now_ms();
	/* An external controller connected: the device's buttons hidden from the port (ports.h), unless a controller has
	 * their vendor and product too (the hint would hide it as well: then nothing changes). Games in RetroArch share
	 * player 1 between both instead (bt.h PP_BT_PORT_MAP); Ports keep this. */
	char **own_env = NULL;
	if (n_pads > 0 && PORTS_HIDE_BUILTIN[0]) {
		int same = 0;
		for (int i = 0; i < n_pads; i++)
			same |= pads[i].vendor == PORTS_BUILTIN_VENDOR && pads[i].product == PORTS_BUILTIN_PRODUCT;
		if (!same) {
			size_t n = 0;
			while (env[n]) n++;
			own_env = calloc(n + 2, sizeof *own_env);
			if (own_env) {
				size_t k = 0;
				for (size_t i = 0; i < n; i++)
					if (strncmp(env[i], "SDL_GAMECONTROLLER_IGNORE_DEVICES=", 34)) own_env[k++] = env[i];
				own_env[k++] = (char *)PORTS_HIDE_BUILTIN;
				own_env[k] = NULL;
				env = own_env;
			}
		}
		pp_log_event("port_players", "pads=%d builtin_hidden=%d same_ids=%d", n_pads, own_env != NULL, same);
	}
	sigset_t old_mask;
	pid_t pid = pp_fork_game(&old_mask);
	if (pid == 0) {
		/* The child of a process with threads: only async-signal-safe calls until execve. */
		setpgid(0, 0);
		struct sigaction dfl;
		memset(&dfl, 0, sizeof dfl);
		dfl.sa_handler = SIG_DFL;
		sigaction(SIGPIPE, &dfl, NULL); /* the menu ignores it; a port's pipes (tee) want it back */
		int null_fd = open("/dev/null", O_RDONLY);
		if (null_fd >= 0) dup2(null_fd, 0);
		if (log_fd >= 0) { dup2(log_fd, 1); dup2(log_fd, 2); }
		if (g_hide.on || sh) {
			struct child_report r;
			memset(&r, 0, sizeof r);
			const char *step = sh ? own_sh_child(sh, &r.err) : tv_hide_child(&r.err);
			if (step && step_pipe[1] >= 0) {
				for (size_t i = 0; step[i] && i + 1 < sizeof r.step; i++) r.step[i] = step[i];
				if (write(step_pipe[1], &r, sizeof r) < 0) { /* the menu logs a wait instead */ }
			}
		}
		if (chdir(dir) < 0) _exit(126);
		pp_child_signals(&old_mask);
		execve(prog, argv, env);
		_exit(127);
	}
	if (pid > 0) setpgid(pid, pid); /* either side may run first */
	if (log_fd >= 0) close(log_fd);
	if (step_pipe[1] >= 0) close(step_pipe[1]);
	if (step_pipe[0] >= 0) {
		if (pid <= 0) close(step_pipe[0]);
		else if (sh) {
			if (child_result(step_pipe[0], "program_sh") && pp_testlog) pp_log_event("program_sh", "ok=1 sh=%s", sh);
		} else if (child_result(step_pipe[0], "port_tv_hidden") && pp_testlog)
			pp_log_event("port_tv_hidden", "ok=1 modes=%d ms=%llu", g_hide.modes[0] != 0,
			             (unsigned long long)(pp_now_ms() - t_child));
	}
	free(own_env);
	return pid;
}

pid_t pp_ports_spawn(const char *script, char **env)
{
	char dir[4096];
	snprintf(dir, sizeof dir, "%s", script);
	char *slash = strrchr(dir, '/');
	if (slash && slash != dir) *slash = 0;
	struct port_pad pads[PORTS_PADS_MAX];
	pad_load();
	int n_pads = connected_pads(pads, PORTS_PADS_MAX);
	ports_controls(pads, n_pads);
	ports_libgl_file();
	tv_hide_prepare(); /* on the TV: the port sees only the panel in /sys (ports.h) */
	char *argv[] = { (char *)"bash", (char *)script, NULL };
	return spawn(dir, pp_ports_bash(), argv, env, pads, n_pads, open_port_log(script, ".txt"), NULL);
}

pid_t pp_ports_spawn_program(const char *dir, char *const argv[], char **env, const char *log, const char *sh)
{
	struct port_pad pads[PORTS_PADS_MAX];
	pad_load();
	int n_pads = connected_pads(pads, PORTS_PADS_MAX);
	g_hide.on = 0; /* only PortMaster reads the display's size in /sys */
#ifdef PP_HOST
	snprintf(g_sh_host_fail, sizeof g_sh_host_fail, "%s", pp_env("PP_FAKE_OWN_SH", ""));
#endif
	return spawn(dir, argv[0], argv, env, pads, n_pads, open_log(log), sh);
}

void pp_ports_mounts_before(void) { pp_port_mounts_before(pp_games_root()); }
void pp_ports_mounts_after(pid_t group) { pp_port_mounts_after(pp_games_root(), group); }
void pp_ports_mounts_exit(void) { pp_games_mounts_exit(pp_games_root()); }

int pp_portmaster_missing(void) { return g_pm_missing; }

void pp_portmaster_check(void)
{
	if (atomic_load(&pp_startup.card) != CARD_READY) return;
	/* An image whose base has the Ports userland (Python) and this frontend's installer; else no row. */
	if (atomic_load(&pp_roms_is_top) || access(pp_ports_python(), X_OK) != 0 || access(installer(), R_OK) != 0) {
		g_pm_missing = 0;
		return;
	}
	char path[600];
	snprintf(path, sizeof path, "%s/Roms/ports/PortMaster.sh", pp_games_root());
	g_pm_missing = access(path, F_OK) != 0;
}

pid_t pp_ports_installer_start(const char *script, const char *arg, const char *log)
{
	int log_fd = open_log(log);
	posix_spawn_file_actions_t fa;
	posix_spawn_file_actions_init(&fa);
	posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
	if (log_fd >= 0) {
		posix_spawn_file_actions_adddup2(&fa, log_fd, 1);
		posix_spawn_file_actions_adddup2(&fa, log_fd, 2);
	}
	posix_spawnattr_t at;
	posix_spawnattr_init(&at);
	sigset_t def;
	sigemptyset(&def);
	sigaddset(&def, SIGPIPE);
	posix_spawnattr_setsigdefault(&at, &def);
	posix_spawnattr_setpgroup(&at, 0);
	posix_spawnattr_setflags(&at, POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETPGROUP);
	char *argv[] = { (char *)pp_ports_python(), (char *)"-I", (char *)script, (char *)arg, NULL };
	pid_t pid;
	int err = posix_spawn(&pid, argv[0], &fa, &at, argv, environ);
	posix_spawnattr_destroy(&at);
	posix_spawn_file_actions_destroy(&fa);
	if (log_fd >= 0) close(log_fd);
	if (err) {
		pp_log_event("installer", "log=%s spawn=%s", log, strerror(err));
		return -1;
	}
	return pid;
}

pid_t pp_portmaster_install_start(void)
{
	char ports[600];
	snprintf(ports, sizeof ports, "%s/Roms/ports", pp_games_root());
	return pp_ports_installer_start(installer(), ports, "portmaster-install.txt");
}

const char *pp_portmaster_install_text(int rc)
{
	switch (rc) {
	case 0: return T("PortMaster installed");
	case 2: return T("Install failed (No Wi-Fi)");
	case 3: return T("Install failed (Download)");
	case 4: return T("Install failed (No space)");
	default: return T("Install failed");
	}
}
