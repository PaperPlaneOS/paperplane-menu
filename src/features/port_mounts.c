/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the mounts a port leaves behind (port_mounts.h). */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "pp.h"
#include "port_mounts.h"
#include "gamescard.h"

/* The device: the kernel's tables and the real calls. The host build (tests) and any other OS: stand-ins on files the
 * tests name (PP_PORTS_MOUNTINFO, PP_PORTS_SYSBLOCK, PP_PORTS_FAKE_BUSY, PP_PORTS_FAKE_OPS); without
 * PP_PORTS_MOUNTINFO nothing runs and nothing is logged. */
#if defined(PP_HOST) || !defined(__linux__)
#define PP_MNT_FAKE 1
#else
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <linux/loop.h>
#endif

#define PORT_GROUP_WAIT_MS 300u /* for the port's group to be gone, only when it left a mount */
#define PORT_BUDGET_MS 500u     /* after a port, in all */
#define EXIT_BUDGET_MS 300u     /* at the menu's exit: inside PaperPlane's 2 s for a frontend's stop */
#define PORT_BUSY_TRIES 5
#define EXIT_BUSY_TRIES 3
#define BUSY_STEP_US 20000

static const char *mountinfo_path(void)
{
#ifdef PP_MNT_FAKE
	const char *p = getenv("PP_PORTS_MOUNTINFO");
	return p && *p ? p : NULL;
#else
	return "/proc/self/mountinfo";
#endif
}

static const char *sysblock_dir(void)
{
#ifdef PP_MNT_FAKE
	return pp_env("PP_PORTS_SYSBLOCK", "/nonexistent");
#else
	return "/sys/block";
#endif
}

/* ---- the table ---- */

/* \ooo (the kernel's escapes for space, tab, newline and backslash) in place. */
static void unescape(char *s)
{
	char *o = s;
	for (char *i = s; *i; ) {
		if (i[0] == '\\' && i[1] >= '0' && i[1] <= '7' && i[2] >= '0' && i[2] <= '7' && i[3] >= '0' && i[3] <= '7') {
			*o++ = (char)(((i[1] - '0') << 6) | ((i[2] - '0') << 3) | (i[3] - '0'));
			i += 4;
		} else {
			*o++ = *i++;
		}
	}
	*o = 0;
}

static int copy_field(char *dst, size_t len, const char *src)
{
	size_t n = strlen(src);
	if (n >= len) return -1;
	memcpy(dst, src, n + 1);
	unescape(dst);
	return 0;
}

int pp_mnt_parse_line(const char *line, struct pp_mnt *out)
{
	char buf[4 * PP_MNT_PATH + 256];
	size_t n = strlen(line);
	if (n >= sizeof buf) return -1;
	memcpy(buf, line, n + 1);
	char *f[64];
	int nf = 0;
	char *save = NULL;
	for (char *t = strtok_r(buf, " \t\n", &save); t && nf < 64; t = strtok_r(NULL, " \t\n", &save)) f[nf++] = t;
	/* id parent major:minor root point options [optional...] - fstype source super-options */
	int dash = -1;
	for (int i = 6; i < nf; i++)
		if (!strcmp(f[i], "-")) { dash = i; break; }
	if (nf < 6 || dash < 0 || dash + 2 >= nf) return -1;
	memset(out, 0, sizeof *out);
	char *end;
	out->id = (int)strtol(f[0], &end, 10);
	if (*end) return -1;
	out->parent = (int)strtol(f[1], &end, 10);
	if (*end) return -1;
	if (sscanf(f[2], "%u:%u", &out->major, &out->minor) != 2) return -1;
	if (copy_field(out->point, sizeof out->point, f[4]) || copy_field(out->fstype, sizeof out->fstype, f[dash + 1]) ||
	    copy_field(out->source, sizeof out->source, f[dash + 2]))
		return -1;
	return 0;
}

void pp_mnt_free(struct pp_mnt_table *t)
{
	free(t->m);
	t->m = NULL;
	t->n = t->cap = 0;
}

int pp_mnt_read(const char *path, struct pp_mnt_table *t)
{
	t->m = NULL;
	t->n = t->cap = 0;
	if (!path) return -1;
	FILE *fh = fopen(path, "re");
	if (!fh) return -1;
	char *line = NULL;
	size_t cap = 0;
	while (getline(&line, &cap, fh) > 0) {
		struct pp_mnt m;
		if (pp_mnt_parse_line(line, &m)) continue;
		if (t->n == t->cap) {
			int nc = t->cap ? t->cap * 2 : 32;
			struct pp_mnt *nm = realloc(t->m, (size_t)nc * sizeof *nm);
			if (!nm) { free(line); fclose(fh); pp_mnt_free(t); return -1; }
			t->m = nm;
			t->cap = nc;
		}
		t->m[t->n++] = m;
	}
	free(line);
	fclose(fh);
	return 0;
}

int pp_mnt_below(const char *path, const char *root)
{
	size_t n = strlen(root);
	while (n > 1 && root[n - 1] == '/') n--;
	return n > 0 && !strncmp(path, root, n) && path[n] == '/' && path[n + 1];
}

static int depth(const char *p)
{
	int d = 0;
	for (; *p; p++) d += *p == '/';
	return d;
}

void pp_mnt_order(const struct pp_mnt *c, int n, int *order)
{
	char done[256] = { 0 };
	if (n > 256) n = 256;
	for (int k = 0; k < n; k++) {
		int best = -1, best_any = -1;
		for (int i = 0; i < n; i++) {
			if (done[i]) continue;
			if (best_any < 0 || depth(c[i].point) > depth(c[best_any].point)) best_any = i;
			int child = 0;
			for (int j = 0; j < n && !child; j++) child = !done[j] && j != i && c[j].parent == c[i].id;
			if (child) continue;
			if (best < 0 || depth(c[i].point) > depth(c[best].point) ||
			    (depth(c[i].point) == depth(c[best].point) && c[i].id > c[best].id))
				best = i;
		}
		if (best < 0) best = best_any; /* a loop in the parents: should not happen */
		order[k] = best;
		done[best] = 1;
	}
}

static int is_loop(const char *source)
{
	if (strncmp(source, "/dev/loop", 9) || !source[9]) return 0;
	for (const char *p = source + 9; *p; p++)
		if (*p < '0' || *p > '9') return 0;
	return 1;
}

/* /sys/block/loopN/loop/backing_file (there while the loop has a file): 0, or -1. */
static int loop_backing(const char *name, char *out, size_t len)
{
	char path[600];
	snprintf(path, sizeof path, "%s/%s/loop/backing_file", sysblock_dir(), name);
	FILE *fh = fopen(path, "re");
	if (!fh) return -1;
	int ok = fgets(out, (int)len, fh) != NULL;
	fclose(fh);
	if (!ok) return -1;
	out[strcspn(out, "\n")] = 0;
	return 0;
}

/* ---- the calls ---- */

#ifdef PP_MNT_FAKE
static void fake_op(const char *fmt, const char *a, int b)
{
	const char *p = getenv("PP_PORTS_FAKE_OPS");
	if (!p || !*p) return;
	FILE *fh = fopen(p, "ae");
	if (!fh) return;
	fprintf(fh, fmt, a, b);
	fclose(fh);
}

static int fake_busy(const char *point)
{
	const char *p = getenv("PP_PORTS_FAKE_BUSY");
	if (!p || !*p) return 0;
	FILE *fh = fopen(p, "re");
	if (!fh) return 0;
	char line[PP_MNT_PATH + 2];
	int busy = 0;
	while (!busy && fgets(line, sizeof line, fh)) {
		line[strcspn(line, "\n")] = 0;
		busy = !strcmp(line, point);
	}
	fclose(fh);
	return busy;
}

/* The fake table without its last line at point (the mount on top), as the kernel's would be. */
static int do_umount(const char *point, int lazy)
{
	fake_op("umount %s lazy=%d\n", point, lazy);
	if (!lazy && fake_busy(point)) { errno = EBUSY; return -1; }
	const char *path = mountinfo_path();
	FILE *fh = path ? fopen(path, "re") : NULL;
	if (!fh) { errno = EINVAL; return -1; }
	char *lines[512];
	int n = 0, hit = -1;
	char *line = NULL;
	size_t cap = 0;
	while (n < 512 && getline(&line, &cap, fh) > 0) {
		struct pp_mnt m;
		if (!pp_mnt_parse_line(line, &m) && !strcmp(m.point, point)) hit = n;
		lines[n++] = strdup(line);
	}
	free(line);
	fclose(fh);
	if (hit >= 0) {
		fh = fopen(path, "we");
		for (int i = 0; fh && i < n; i++)
			if (i != hit && lines[i]) fputs(lines[i], fh);
		if (fh) fclose(fh);
	}
	for (int i = 0; i < n; i++) free(lines[i]);
	if (hit < 0) { errno = EINVAL; return -1; }
	return 0;
}

static int loop_clear(const char *name)
{
	fake_op("loop_clear %s\n", name, 0);
	char path[600];
	snprintf(path, sizeof path, "%s/%s/loop/backing_file", sysblock_dir(), name);
	return unlink(path) == 0 ? 0 : -ENXIO;
}
#else
static int do_umount(const char *point, int lazy)
{
	return umount2(point, UMOUNT_NOFOLLOW | (lazy ? MNT_DETACH : 0));
}

/* Free now, or (still in use: a lazy unmount's file system) at its last close: Linux 5.x and later's LOOP_CLR_FD sets
 * the loop's autoclear then. ENXIO: already free (BusyBox's mount sets autoclear itself). */
static int loop_clear(const char *name)
{
	char path[64];
	snprintf(path, sizeof path, "/dev/%s", name);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -errno;
	int rc = ioctl(fd, LOOP_CLR_FD, 0) ? -errno : 0;
	close(fd);
	return rc;
}
#endif

/* ---- unmounting a set ---- */

static int table_has(const struct pp_mnt_table *t, const struct pp_mnt *m)
{
	for (int i = 0; i < t->n; i++)
		if (t->m[i].id == m->id && t->m[i].major == m->major && t->m[i].minor == m->minor &&
		    !strcmp(t->m[i].point, m->point))
			return 1;
	return 0;
}

static int source_in_use(const struct pp_mnt_table *t, const char *source)
{
	for (int i = 0; i < t->n; i++)
		if (!strcmp(t->m[i].source, source)) return 1;
	return 0;
}

/* GAMES's own mount (the top one at its folder): its device. 0, or -1 when GAMES is not mounted. */
static int games_dev(const struct pp_mnt_table *t, const char *games, unsigned *major, unsigned *minor)
{
	int found = -1;
	for (int i = 0; i < t->n; i++)
		if (!strcmp(t->m[i].point, games)) {
			*major = t->m[i].major;
			*minor = t->m[i].minor;
			found = 0;
		}
	return found;
}

static int done_loop(char done[][16], int *n_done, const char *name)
{
	for (int i = 0; i < *n_done; i++)
		if (!strcmp(done[i], name)) return 1;
	if (*n_done < 64) snprintf(done[(*n_done)++], 16, "%s", name);
	return 0;
}

static void free_loop(const char *prefix, const char *name, struct pp_mnt_result *r)
{
	int rc = loop_clear(name);
	if (rc == 0 || rc == -ENXIO) r->loops++;
	else pp_log_event(prefix, "loop=%s errno=%d", name, -rc);
}

/* c[0..n-1] unmounted in pp_mnt_order's order; then the loops they used that no other mount uses. */
static void unmount_set(const char *prefix, struct pp_mnt *c, int n, uint64_t deadline, int busy_tries,
                        struct pp_mnt_result *r, char loops_done[][16], int *n_loops)
{
	char ev_lazy[40], ev_failed[40], ev_loop[40];
	snprintf(ev_lazy, sizeof ev_lazy, "%s_mount_lazy", prefix);
	snprintf(ev_failed, sizeof ev_failed, "%s_mount_failed", prefix);
	snprintf(ev_loop, sizeof ev_loop, "%s_loop_failed", prefix);
	if (n > 256) n = 256;
	int order[256];
	char lazy[256] = { 0 };
	pp_mnt_order(c, n, order);
	for (int k = 0; k < n; k++) {
		const struct pp_mnt *m = &c[order[k]];
		int tries = 0, rc = do_umount(m->point, 0);
		while (rc < 0 && errno == EBUSY && tries < busy_tries && pp_now_ms() < deadline) {
			usleep(BUSY_STEP_US);
			tries++;
			rc = do_umount(m->point, 0);
		}
		if (rc < 0 && errno != EINVAL && errno != ENOENT) {
			int e = errno;
			int rc2 = do_umount(m->point, 1);
			lazy[order[k]] = 1;
			pp_log_event(ev_lazy, "point=%s source=%s fstype=%s errno=%d tries=%d rc=%d", m->point, m->source, m->fstype,
			             e, tries, rc2 ? -errno : 0);
		}
	}
	struct pp_mnt_table now;
	if (pp_mnt_read(mountinfo_path(), &now)) {
		r->failed += n; /* cannot tell: counted as still there */
		return;
	}
	for (int i = 0; i < n; i++) {
		if (table_has(&now, &c[i])) {
			r->failed++;
			pp_log_event(ev_failed, "point=%s source=%s fstype=%s", c[i].point, c[i].source, c[i].fstype);
			continue;
		}
		if (lazy[i]) r->lazy++;
		else r->unmounted++;
		if (is_loop(c[i].source) && !source_in_use(&now, c[i].source) &&
		    !done_loop(loops_done, n_loops, c[i].source + 5))
			free_loop(ev_loop, c[i].source + 5, r);
	}
	pp_mnt_free(&now);
}

/* ---- a port ---- */

static struct pp_mnt_table g_before;
static int g_before_ok;

void pp_port_mounts_before(const char *games)
{
	(void)games;
	pp_mnt_free(&g_before);
	g_before_ok = mountinfo_path() && pp_mnt_read(mountinfo_path(), &g_before) == 0;
}

struct pp_mnt_result pp_port_mounts_after(const char *games, pid_t group)
{
	struct pp_mnt_result r = { 0 };
	if (!mountinfo_path()) return r;
	uint64_t t0 = pp_now_ms();
	struct pp_mnt_table t;
	if (!g_before_ok || pp_mnt_read(mountinfo_path(), &t)) {
		pp_log_event("port_mounts", "read=0");
		return r;
	}
	r.read_ok = 1;
	unsigned gmaj = 0, gmin = 0, cmaj = 0, cmin = 0;
	int have_games = games_dev(&g_before, games, &gmaj, &gmin) == 0;
	int have_card = games_dev(&g_before, pp_gc_dir(), &cmaj, &cmin) == 0;
	struct pp_mnt *c = calloc((size_t)(t.n ? t.n : 1), sizeof *c);
	int n = 0;
	for (int i = 0; c && i < t.n; i++) {
		const struct pp_mnt *m = &t.m[i];
		if (table_has(&g_before, m) || (have_card && pp_gc_is_mount_point(games, m->point))) continue; /* a pulled games card back in the port */
		int ours = strcmp(m->point, "/") && strcmp(m->point, games) &&
		           (pp_mnt_below(m->point, games) || is_loop(m->source) ||
		            (have_games && m->major == gmaj && m->minor == gmin) ||
		            (have_card && m->major == cmaj && m->minor == cmin));
		if (ours) c[n++] = *m;
		else r.kept++;
	}
	pp_mnt_free(&t);
	r.left = n;
	if (n > 0) {
		/* The group was sent SIGKILL: its processes go within milliseconds (PID 1 reaps the orphans). */
		while (group > 0 && kill(-group, 0) == 0 && pp_now_ms() < t0 + PORT_GROUP_WAIT_MS) usleep(10000);
		char loops_done[64][16];
		int n_loops = 0;
		unmount_set("port", c, n, t0 + PORT_BUDGET_MS, PORT_BUSY_TRIES, &r, loops_done, &n_loops);
	}
	free(c);
	r.ms = (unsigned)(pp_now_ms() - t0);
	pp_log_event("port_mounts", "left=%d unmounted=%d lazy=%d failed=%d loops=%d kept=%d ms=%u", r.left, r.unmounted,
	             r.lazy, r.failed, r.loops, r.kept, r.ms);
	return r;
}

/* ---- the menu's exit ---- */

struct pp_mnt_result pp_games_mounts_exit(const char *games)
{
	struct pp_mnt_result r = { 0 };
	if (!mountinfo_path()) return r;
	uint64_t t0 = pp_now_ms();
	struct pp_mnt_table t;
	if (pp_mnt_read(mountinfo_path(), &t)) {
		pp_log_event("games_mounts_exit", "read=0");
		return r;
	}
	r.read_ok = 1;
	unsigned gmaj = 0, gmin = 0;
	int have_games = games_dev(&t, games, &gmaj, &gmin) == 0;
	struct pp_mnt *c = calloc((size_t)(t.n ? t.n : 1), sizeof *c);
	int n = 0;
	for (int i = 0; c && i < t.n; i++) {
		const struct pp_mnt *m = &t.m[i];
		if (!strcmp(m->point, "/") || !strcmp(m->point, games)) continue;
		char backing[PP_MNT_PATH];
		int ours = pp_mnt_below(m->point, games) || (have_games && m->major == gmaj && m->minor == gmin) ||
		           (is_loop(m->source) && loop_backing(m->source + 5, backing, sizeof backing) == 0 &&
		            pp_mnt_below(backing, games));
		if (ours) c[n++] = *m;
	}
	pp_mnt_free(&t);
	r.left = n;
	char loops_done[64][16];
	int n_loops = 0;
	if (n > 0) unmount_set("games", c, n, t0 + EXIT_BUDGET_MS, EXIT_BUSY_TRIES, &r, loops_done, &n_loops);
	free(c);
	/* Loops on a GAMES file that no mount uses (a port's losetup, or a loop whose mount went another way). */
	DIR *d = opendir(sysblock_dir());
	if (d) {
		struct pp_mnt_table now;
		int have_now = pp_mnt_read(mountinfo_path(), &now) == 0;
		struct dirent *e;
		while ((e = readdir(d))) {
			char src[300], backing[PP_MNT_PATH];
			snprintf(src, sizeof src, "/dev/%s", e->d_name);
			if (!is_loop(src) || loop_backing(e->d_name, backing, sizeof backing) || !pp_mnt_below(backing, games))
				continue;
			if (!have_now || source_in_use(&now, src)) continue;
			if (done_loop(loops_done, &n_loops, e->d_name)) continue;
			free_loop("games_loop_failed", e->d_name, &r);
		}
		if (have_now) pp_mnt_free(&now);
		closedir(d);
	}
	r.ms = (unsigned)(pp_now_ms() - t0);
	pp_log_event("games_mounts_exit", "left=%d unmounted=%d lazy=%d failed=%d loops=%d ms=%u", r.left, r.unmounted,
	             r.lazy, r.failed, r.loops, r.ms);
	return r;
}
