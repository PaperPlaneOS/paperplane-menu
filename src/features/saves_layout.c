/* PaperPlane menu: saves and states by system (saves_layout.h). GPL-2.0-only, see LICENSE. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include "listing.h"
#include "pp.h"
#include "recent.h"
#include "resume.h"
#include "saves_layout.h"

#define PATH_CAP 4096
#define PART_MAX 16 /* the longest extension-like part after a game's name: "state", "auto", "A1", "srm" */

#ifdef PP_SAVES_TEST_HOOKS
int pp_saves_stop_at = -1, pp_saves_steps;
#define CUT_HERE() (pp_saves_stop_at >= 0 && pp_saves_steps >= pp_saves_stop_at ? 1 : (pp_saves_steps++, 0))
#else
#define CUT_HERE() 0
#endif
enum { DONE = 0, CUT = -2 };

static int is_dir(const char *path)
{
	struct stat st;
	return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static int exists(const char *path)
{
	struct stat st;
	return lstat(path, &st) == 0;
}

static void make_dir(const char *path)
{
	if (mkdir(path, 0755) != 0 && errno != EEXIST) pp_log("mkdir %s: %s", path, strerror(errno));
}

int pp_saves_dirs(const char *root, const struct pp_system *sys, char *saves, size_t slen, char *states, size_t stlen)
{
	char p[PATH_CAP];
	snprintf(p, sizeof p, "%s/Screenshots", root);
	make_dir(p);
	if (!sys) return -1;
	snprintf(p, sizeof p, "%s/Saves", root);
	make_dir(p);
	snprintf(p, sizeof p, "%s/States", root);
	make_dir(p);
	if (pp_system_saves_at_root(sys)) snprintf(saves, slen, "%s/Saves", root);
	else snprintf(saves, slen, "%s/Saves/%s", root, sys->folder);
	snprintf(states, stlen, "%s/States/%s", root, sys->folder);
	make_dir(saves);
	make_dir(states);
	return is_dir(saves) && is_dir(states) ? 0 : -1;
}

/* ---- the games' names: each name once, without case, with the systems that have it (a bit each) ---- */

struct names {
	char *pool;
	size_t used, cap;
	uint32_t *off;    /* a slot's name in pool, plus 1; 0: an empty slot */
	uint32_t *mask;   /* a slot's systems */
	size_t slots, count;
};

static uint32_t hash(const char *s, size_t n)
{
	uint32_t h = 2166136261u;
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c >= 'A' && c <= 'Z') c = (unsigned char)(c + 32);
		h = (h ^ c) * 16777619u;
	}
	return h;
}

/* The slot of that name, or of the empty slot where it would go. */
static size_t slot_of(const struct names *x, const char *s, size_t n)
{
	size_t i = hash(s, n) & (x->slots - 1);
	for (;; i = (i + 1) & (x->slots - 1)) {
		if (!x->off[i]) return i;
		const char *t = x->pool + x->off[i] - 1;
		if (strlen(t) == n && !strncasecmp(t, s, n)) return i;
	}
}

static int grow(struct names *x)
{
	size_t slots = x->slots ? x->slots * 2 : 1024;
	struct names y = *x;
	y.slots = slots;
	y.off = calloc(slots, sizeof *y.off);
	y.mask = calloc(slots, sizeof *y.mask);
	if (!y.off || !y.mask) { free(y.off); free(y.mask); return -1; }
	for (size_t i = 0; i < x->slots; i++) {
		if (!x->off[i]) continue;
		const char *t = x->pool + x->off[i] - 1;
		size_t j = slot_of(&y, t, strlen(t));
		y.off[j] = x->off[i];
		y.mask[j] = x->mask[i];
	}
	free(x->off);
	free(x->mask);
	*x = y;
	return 0;
}

static int add_name(struct names *x, const char *s, size_t n, uint32_t bit)
{
	if ((x->count + 1) * 2 > x->slots && grow(x) != 0) return -1;
	size_t i = slot_of(x, s, n);
	if (x->off[i]) { x->mask[i] |= bit; return 0; }
	if (x->used + n + 1 > x->cap) {
		size_t cap = x->cap ? x->cap * 2 : 65536;
		while (x->used + n + 1 > cap) cap *= 2;
		if (cap > UINT32_MAX - 1) return -1;
		char *p = realloc(x->pool, cap);
		if (!p) return -1;
		x->pool = p;
		x->cap = cap;
	}
	memcpy(x->pool + x->used, s, n);
	x->pool[x->used + n] = 0;
	x->off[i] = (uint32_t)x->used + 1;
	x->mask[i] = bit;
	x->used += n + 1;
	x->count++;
	return 0;
}

static uint32_t find_name(const struct names *x, const char *s, size_t n)
{
	if (!x->slots) return 0;
	size_t i = slot_of(x, s, n);
	return x->off[i] ? x->mask[i] : 0;
}

static void names_free(struct names *x)
{
	free(x->pool);
	free(x->off);
	free(x->mask);
	memset(x, 0, sizeof *x);
}

static int entry_is_dir(const char *dir, const struct dirent *e, int *is_file)
{
	*is_file = 0;
	if (e->d_type == DT_DIR) return 1;
	if (e->d_type == DT_REG) { *is_file = 1; return 0; }
	if (e->d_type != DT_UNKNOWN) return 0; /* a link or a device: neither */
	char p[PATH_CAP];
	struct stat st;
	if ((size_t)snprintf(p, sizeof p, "%s/%s", dir, e->d_name) >= sizeof p || lstat(p, &st) != 0) return 0;
	*is_file = S_ISREG(st.st_mode);
	return S_ISDIR(st.st_mode);
}

/* Every game the system's list shows in path and the folders under it (listing.h pp_name_visible), by its file name
 * without the extension, as RetroArch names its saves and states. */
static int add_games(struct names *x, const char *path, const struct pp_system *s, uint32_t bit, int depth)
{
	DIR *d = opendir(path);
	if (!d) return 0;
	struct dirent *e;
	int rc = 0;
	while (!rc && (e = readdir(d))) {
		int file, dir = entry_is_dir(path, e, &file);
		if (dir) {
			if (depth >= PP_COUNT_DEPTH_MAX || !pp_name_visible(e->d_name, 1, s->exts)) continue;
			char sub[PATH_CAP];
			if ((size_t)snprintf(sub, sizeof sub, "%s/%s", path, e->d_name) >= sizeof sub) continue;
			rc = add_games(x, sub, s, bit, depth + 1);
		} else if (file && pp_name_visible(e->d_name, 0, s->exts)) {
			const char *dot = strrchr(e->d_name, '.');
			if (dot && dot > e->d_name) rc = add_name(x, e->d_name, (size_t)(dot - e->d_name), bit);
		}
	}
	closedir(d);
	return rc;
}

static int part_ok(const char *s, size_t n)
{
	if (!n || n > PART_MAX) return 0;
	for (size_t i = 0; i < n; i++) {
		char c = s[i];
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-'))
			return 0;
	}
	return 1;
}

/* The systems of a file at the top of Saves/ or States/: the longest game name it starts with, followed by '.' and
 * extension-like parts only. */
static uint32_t systems_of(const struct names *x, const char *name)
{
	size_t end = strlen(name);
	for (size_t k = end; k-- > 0;) {
		if (name[k] != '.') continue;
		if (!part_ok(name + k + 1, end - k - 1)) return 0;
		end = k;
		if (!k) return 0;
		uint32_t m = find_name(x, name, k);
		if (m) return m;
	}
	return 0;
}

/* ---- the files ---- */

struct names_list {
	char **v;
	int n, cap;
};

/* The files at the top of a folder (not hidden: never a temporary file of this move or of Files). */
static int top_files(const char *dir, struct names_list *l)
{
	DIR *d = opendir(dir);
	if (!d) return errno == ENOENT ? 0 : -1;
	struct dirent *e;
	int rc = 0;
	while ((e = readdir(d))) {
		int file;
		if (e->d_name[0] == '.' || entry_is_dir(dir, e, &file) || !file) continue;
		if (l->n == l->cap) {
			int cap = l->cap ? l->cap * 2 : 64;
			char **v = realloc(l->v, (size_t)cap * sizeof *v);
			if (!v) { rc = -1; break; }
			l->v = v;
			l->cap = cap;
		}
		if (!(l->v[l->n] = strdup(e->d_name))) { rc = -1; break; }
		l->n++;
	}
	closedir(d);
	return rc;
}

static void list_free(struct names_list *l)
{
	for (int i = 0; i < l->n; i++) free(l->v[i]);
	free(l->v);
	memset(l, 0, sizeof *l);
}

/* A copy of src as dir/name: a hidden temporary file in dir (the same name every time for that name, so a run cut
 * short writes it again from its start), flushed, then renamed. DONE, CUT, or -1. */
static int copy_into(const char *src, const char *dir, const char *name)
{
	char tmp[PATH_CAP], dst[PATH_CAP];
	snprintf(dst, sizeof dst, "%s/%s", dir, name);
	snprintf(tmp, sizeof tmp, "%s/.pp-tmp-%08x", dir, (unsigned)hash(name, strlen(name)));
	int in = open(src, O_RDONLY | O_CLOEXEC);
	if (in < 0) return -1;
	struct stat st;
	int out = fstat(in, &st) == 0 ? open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644) : -1;
	if (out < 0) { close(in); return -1; }
	static char buf[65536];
	int rc = DONE, first = 1;
	for (;;) {
		ssize_t n = read(in, buf, sizeof buf);
		if (n < 0 && errno == EINTR) continue;
		if (n < 0) { rc = -1; break; }
		if (n == 0) break;
		for (ssize_t done = 0; done < n;) {
			ssize_t w = write(out, buf + done, (size_t)(n - done));
			if (w < 0 && errno == EINTR) continue;
			if (w < 0) { rc = -1; break; }
			done += w;
		}
		if (rc != DONE) break;
		if (first && CUT_HERE()) { rc = CUT; break; } /* the temporary file part written */
		first = 0;
	}
	if (rc == DONE && first && CUT_HERE()) rc = CUT; /* an empty file */
	if (rc == DONE && fsync(out) != 0) rc = -1;
	if (rc == DONE) {
		struct timespec ts[2] = { { st.st_atime, 0 }, { st.st_mtime, 0 } }; /* its date, as a copy on a computer keeps it */
		futimens(out, ts);
	}
	close(out);
	close(in);
	if (rc == CUT) return CUT;
	if (rc == DONE && CUT_HERE()) return CUT; /* before the rename */
	if (rc == DONE && exists(dst)) rc = 1;  /* made meanwhile: kept */
	if (rc == DONE && rename(tmp, dst) != 0) rc = -1;
	if (rc != DONE) unlink(tmp);
	return rc < 0 ? -1 : rc;
}

/* The files at the top of GAMES/<top>/ into GAMES/<top>/<system>/. CUT, or DONE. */
static int move_top(const char *root, const char *top, const struct names *x, const struct pp_system *systems,
                    int n_systems, struct pp_saves_layout_result *r)
{
	char dir[PATH_CAP], src[PATH_CAP], sys_dir[PATH_CAP], dst[PATH_CAP];
	struct names_list l = { 0 };
	snprintf(dir, sizeof dir, "%s/%s", root, top);
	if (top_files(dir, &l) != 0) pp_log("saves layout: %s: %s", dir, strerror(errno));
	int saves = !strcmp(top, "Saves"), rc = DONE;
	for (int i = 0; i < l.n && rc == DONE; i++) {
		const char *name = l.v[i];
		uint32_t m = systems_of(x, name);
		for (int s = 0; s < n_systems; s++) {
			if (saves && (m & (1u << s)) && pp_system_saves_at_root(&systems[s])) m &= ~(1u << s);
		}
		if (!m) { r->kept++; continue; }
		snprintf(src, sizeof src, "%s/%s", dir, name);
		int several = (m & (m - 1)) != 0, made = 0, fail = 0;
		for (int s = 0; s < n_systems && rc == DONE; s++) {
			if (!(m & (1u << s))) continue;
			snprintf(sys_dir, sizeof sys_dir, "%s/%s", dir, systems[s].folder);
			make_dir(sys_dir);
			snprintf(dst, sizeof dst, "%s/%s", sys_dir, name);
			if (exists(dst)) continue; /* never replaced */
			if (!several) {
				if (CUT_HERE()) rc = CUT;
				else if (rename(src, dst) == 0) { r->moved++; made = 1; }
				else { pp_log("saves layout: rename %s: %s", src, strerror(errno)); fail = 1; }
			} else {
				int c = copy_into(src, sys_dir, name);
				if (c == CUT) rc = CUT;
				else if (c == DONE) { r->copied++; made = 1; }
				else if (c < 0) { pp_log("saves layout: copy %s to %s: %s", src, sys_dir, strerror(errno)); fail = 1; }
			}
		}
		if (rc != DONE) break;
		if (fail) r->failed++;
		else if (several || !made) r->kept++; /* still at the top: copied, or the system's folder had that name */
	}
	list_free(&l);
	return rc;
}

/* The game switcher's entries whose state was at the top of States/ and is now in States/<its system>/. CUT, or
 * DONE. */
static int recent_follow(const char *root, struct pp_saves_layout_result *r)
{
	static struct pp_recent l;
	char top[PATH_CAP], now[PATH_CAP];
	if (pp_recent_load(root, &l) != 0) return DONE; /* none, or damaged: the menu starts with an empty list */
	int n = snprintf(top, sizeof top, "%s/States/", root), changed = 0;
	for (int i = 0; i < l.n; i++) {
		struct pp_recent_entry *e = &l.e[i];
		const char *name = e->state + n;
		if (e->standalone || strncmp(e->state, top, (size_t)n) || strchr(name, '/') || !*name) continue;
		if ((size_t)snprintf(now, sizeof now, "%s%s/%s", top, e->system, name) >= sizeof e->state) continue;
		if (!exists(now)) continue;
		snprintf(e->state, sizeof e->state, "%s", now);
		changed++;
	}
	if (!changed) return DONE;
	if (CUT_HERE()) return CUT;
	if (pp_recent_save(root, &l) == 0) r->recent = changed;
	else pp_log("saves layout: the game switcher's list could not be written");
	return DONE;
}

static int write_done(const char *root)
{
	char path[PATH_CAP], tmp[PATH_CAP];
	static const char text[] = "version=1\n";
	snprintf(path, sizeof path, "%s/" PP_SAVES_LAYOUT_DONE, root);
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	if (CUT_HERE()) return CUT;
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0) return -1;
	int ok = write(fd, text, sizeof text - 1) == (ssize_t)(sizeof text - 1) && fsync(fd) == 0;
	close(fd);
	if (!ok || rename(tmp, path) != 0) { unlink(tmp); return -1; }
	return DONE;
}

int pp_saves_layout_move(const char *root, const struct pp_system *systems, int n_systems,
                         struct pp_saves_layout_result *r)
{
	char path[PATH_CAP];
	struct names x = { 0 };
	struct names_list probe = { 0 };
	memset(r, 0, sizeof *r);
#ifdef PP_SAVES_TEST_HOOKS
	pp_saves_steps = 0;
#endif
	snprintf(path, sizeof path, "%s/" PP_SAVES_LAYOUT_DONE, root);
	if (exists(path)) return 0;
	r->ran = 1;
	snprintf(path, sizeof path, "%s/Screenshots", root);
	make_dir(path);
	if (n_systems > 32) n_systems = 32; /* a bit each */
	/* The games are read only when there is a file to place. */
	snprintf(path, sizeof path, "%s/Saves", root);
	int any = top_files(path, &probe) == 0 && probe.n > 0;
	list_free(&probe);
	snprintf(path, sizeof path, "%s/States", root);
	any = any || (top_files(path, &probe) == 0 && probe.n > 0);
	list_free(&probe);
	int rc = DONE;
	if (any) {
		for (int s = 0; s < n_systems && rc == DONE; s++) {
			if (systems[s].flags & PP_SYS_F_PORTS) continue; /* scripts, no RetroArch saves */
			snprintf(path, sizeof path, "%s/Roms/%s", root, systems[s].folder);
			if (add_games(&x, path, &systems[s], 1u << s, 1) != 0) rc = -1;
		}
		if (rc != DONE) pp_log("saves layout: out of memory reading the games");
		if (rc == DONE) rc = move_top(root, "Saves", &x, systems, n_systems, r);
		if (rc == DONE) rc = move_top(root, "States", &x, systems, n_systems, r);
		if (rc == DONE) rc = recent_follow(root, r);
		if (rc == DONE) pp_resume_sync_games(root);
	}
	names_free(&x);
	if (rc == DONE) rc = write_done(root);
	return rc == DONE ? 0 : -1;
}

/* ---- options files and Dreamcast's cards ---- */

/* The key of a "key = value" line: its length, or 0. */
static size_t key_len(const char *line, size_t n)
{
	size_t k = 0;
	while (k < n && line[k] != ' ' && line[k] != '=' && line[k] != '\t') k++;
	size_t e = k;
	while (e < n && (line[e] == ' ' || line[e] == '\t')) e++;
	return k && e < n && line[e] == '=' ? k : 0;
}

int pp_options_keep(const char *path, const char *line)
{
	size_t ln = strlen(line), lk = key_len(line, ln);
	if (!lk || line[ln - 1] != '\n') return -1;
	FILE *f = fopen(path, "rb");
	if (!f) return -1;
	char *text = NULL, *out = NULL;
	size_t len = 0, cap = 0;
	for (;;) {
		if (len + 4096 + 1 > cap) {
			cap = cap ? cap * 2 : 8192;
			char *t = realloc(text, cap);
			if (!t) { free(text); fclose(f); return -1; }
			text = t;
		}
		size_t n = fread(text + len, 1, cap - len - 1, f);
		len += n;
		if (n == 0) break;
	}
	int bad = ferror(f);
	fclose(f);
	if (bad) { free(text); return -1; }
	text[len] = 0;
	/* Every line of the key: kept when it is this line exactly and the only one. */
	int same = 0, other = 0;
	for (size_t at = 0; at < len;) {
		size_t end = at;
		while (end < len && text[end] != '\n') end++;
		size_t k = key_len(text + at, end - at);
		if (k == lk && !strncmp(text + at, line, lk)) {
			if (end - at == ln - 1 && !strncmp(text + at, line, ln - 1)) same++;
			else other++;
		}
		at = end + 1;
	}
	if (same == 1 && !other) { free(text); return 0; }
	out = malloc(len + ln + 2);
	if (!out) { free(text); return -1; }
	size_t o = 0;
	for (size_t at = 0; at < len;) {
		size_t end = at;
		while (end < len && text[end] != '\n') end++;
		size_t k = key_len(text + at, end - at);
		if (!(k == lk && !strncmp(text + at, line, lk))) {
			memcpy(out + o, text + at, end - at);
			o += end - at;
			out[o++] = '\n';
		}
		at = end + 1;
	}
	memcpy(out + o, line, ln);
	o += ln;
	free(text);
	char tmp[PATH_CAP];
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644), ok = fd >= 0;
	ok = ok && write(fd, out, o) == (ssize_t)o && fsync(fd) == 0;
	if (fd >= 0) close(fd);
	free(out);
	if (!ok || rename(tmp, path) != 0) { unlink(tmp); return -1; }
	return 1;
}

int pp_cards_seed(const char *saves, const char *const *systems, const char *rom)
{
	static const char *const ports[] = { "A1", "B1", "C1", "D1" };
	char shared[PATH_CAP], name[PATH_CAP], card[PATH_CAP];
	const char *base = strrchr(rom, '/');
	base = base ? base + 1 : rom;
	const char *dot = strrchr(base, '.');
	size_t n = dot && dot > base ? (size_t)(dot - base) : strlen(base);
	int copied = 0;
	for (size_t i = 0; i < sizeof ports / sizeof ports[0]; i++) {
		if ((size_t)snprintf(name, sizeof name, "%.*s.%s.bin", (int)n, base, ports[i]) >= sizeof name) return copied;
		snprintf(card, sizeof card, "%s/%s", saves, name);
		if (exists(card)) continue;
		int found = 0;
		for (int k = 0; systems[k] && !found; k++) {
			snprintf(shared, sizeof shared, "%s/dc/vmu_save_%s.bin", systems[k], ports[i]);
			found = exists(shared);
		}
		if (!found) continue;
		int rc = copy_into(shared, saves, name);
		if (rc == DONE) copied++;
		else if (rc < 0) pp_log("dreamcast card %s: %s", card, strerror(errno));
	}
	return copied;
}
