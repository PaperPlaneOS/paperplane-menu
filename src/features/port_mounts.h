/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the mounts a port leaves behind (every platform).
 *
 * Why: PortMaster's Godot and Mono ports mount their runtime, a squashfs file on GAMES, through a
 * loop device (Mono ports add a bind mount) and never unmount it; their own "umount" before the mount fails, so every
 * launch adds one more loop. GAMES then stays busy until power-off, whose unmount falls back to read-only and a lazy
 * unmount.
 *
 * So the menu notes the mounts before each port and, once the port's process group has ended, unmounts the port's own
 * (the newest and deepest first; one still busy is tried again briefly, then unmounted lazily) and frees their loop
 * devices (LOOP_CLR_FD). A port's mount is one that appeared during the port below GAMES, on a loop device or of GAMES
 * itself (a bind); any other new mount is left alone and counted as kept, and mounts from before the port are never
 * touched. One port_mounts line per port, every boot. At the menu's exit every mount below GAMES or of GAMES, and every
 * loop whose file is on GAMES, goes the same way (games_mounts_exit). PaperPlane's shutdown.sh does the same for every
 * frontend before it unmounts GAMES, so after the menu it finds nothing; both running is safe. GAMES's own mount and /
 * are never unmounted here. */
#ifndef PP_PORT_MOUNTS_H
#define PP_PORT_MOUNTS_H

#include <stdint.h>
#include <sys/types.h>

#define PP_MNT_PATH 512

struct pp_mnt {
	int id, parent;
	unsigned major, minor;
	char point[PP_MNT_PATH];
	char source[PP_MNT_PATH];
	char fstype[32];
};

struct pp_mnt_table {
	struct pp_mnt *m;
	int n, cap;
};

struct pp_mnt_result {
	int read_ok; /* 0: the mount table could not be read (nothing done) */
	int left;      /* the port's mounts found (at the exit: GAMES's) */
	int unmounted; /* gone by a plain unmount */
	int lazy;      /* gone by a lazy unmount (still busy) */
	int failed;    /* still there */
	int loops;     /* loop devices freed (or freed at their last close) */
	int kept;      /* new mounts that are not the port's (left alone) */
	unsigned ms;
};

/* One mountinfo line, with its \ooo escapes undone: 0, or -1 when it is not one. */
int pp_mnt_parse_line(const char *line, struct pp_mnt *out);
/* The whole table: 0, or -1 (t empty). */
int pp_mnt_read(const char *path, struct pp_mnt_table *t);
void pp_mnt_free(struct pp_mnt_table *t);
/* 1 when path is below root ("/mnt/games/x" below "/mnt/games"; never root itself). */
int pp_mnt_below(const char *path, const char *root);
/* The order of unmounting: indexes of c[0..n-1], a mount before its parent, deeper paths first, then the newer. */
void pp_mnt_order(const struct pp_mnt *c, int n, int *order);

/* Before a port (the main thread, before its fork). */
void pp_port_mounts_before(const char *games);
/* After it: group is the port's process group (already sent SIGKILL). Waits for it at most 300 ms, and only when it
 * left a mount; then at most about 500 ms in all. Logs port_mounts (and port_mount_lazy, port_mount_failed,
 * port_loop_failed when they happen). */
struct pp_mnt_result pp_port_mounts_after(const char *games, pid_t group);
/* At the menu's exit: about 300 ms at most. Logs games_mounts_exit (and games_mount_lazy, ...). */
struct pp_mnt_result pp_games_mounts_exit(const char *games);

#endif
