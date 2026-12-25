/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Loads one game with one core and unloads it, as RetroArch does, and prints each file the core opens in the system
 * folder and its dc/ ("opened NAME"). Test only: tests/run_core_bios.sh.
 *   core_bios CORE SYSTEM-FOLDER GAME [OPTION=VALUE]... */
#include <dlfcn.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>

struct game { const char *path; const void *data; size_t size; const char *meta; };
struct info { const char *name, *version, *exts; bool need_fullpath, block_extract; };
struct variable { const char *key, *value; };

static const char *g_system;
static char **g_opts;

static void log_line(int level, const char *fmt, ...)
{
	va_list ap;
	(void)level;
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
}

static bool env_cb(unsigned cmd, void *data)
{
	switch (cmd & 0xffff) {
	case 9: case 31: *(const char **)data = g_system; return true; /* the system and the save folder */
	case 3: *(bool *)data = true; return true;                    /* a frame shown twice */
	case 10: case 14: return true;                                /* a pixel format, a GL context: never drawn with */
	case 27: *(void (**)(int, const char *, ...))data = log_line; return true;
	case 56: *(unsigned *)data = 2; return true;                  /* OpenGL ES 2 */
	case 15: {
		struct variable *v = data;
		const size_t n = strlen(v->key);
		for (char **o = g_opts; *o; o++)
			if (!strncmp(*o, v->key, n) && (*o)[n] == '=') { v->value = *o + n + 1; return true; }
		v->value = NULL;
		return false;
	}
	default: return false;
	}
}

static void video(const void *d, unsigned w, unsigned h, size_t p) { (void)d; (void)w; (void)h; (void)p; }
static void audio(int16_t l, int16_t r) { (void)l; (void)r; }
static size_t audio_batch(const int16_t *d, size_t n) { (void)d; return n; }
static void poll(void) { }
static int16_t state(unsigned a, unsigned b, unsigned c, unsigned d) { (void)a; (void)b; (void)c; (void)d; return 0; }

static void *sym(void *h, const char *name)
{
	void *p = dlsym(h, name);
	if (!p) { printf("FAIL no %s\n", name); exit(1); }
	return p;
}
#define CALL(type, name) ((type)sym(core, name))

int main(int argc, char **argv)
{
	char dc[600], buf[8192] __attribute__((aligned(8)));
	if (argc < 4) return 2;
	void *core = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
	if (!core) { printf("FAIL %s\n", dlerror()); return 1; }
	g_system = argv[2];
	g_opts = argv + 4;
	const int in = inotify_init1(IN_NONBLOCK);
	snprintf(dc, sizeof dc, "%s/dc", g_system);
	const int top = inotify_add_watch(in, g_system, IN_OPEN), sub = inotify_add_watch(in, dc, IN_OPEN);
	CALL(void (*)(bool (*)(unsigned, void *)), "retro_set_environment")(env_cb);
	CALL(void (*)(void), "retro_init")();
	CALL(void (*)(void (*)(const void *, unsigned, unsigned, size_t)), "retro_set_video_refresh")(video);
	CALL(void (*)(void (*)(int16_t, int16_t)), "retro_set_audio_sample")(audio);
	CALL(void (*)(size_t (*)(const int16_t *, size_t)), "retro_set_audio_sample_batch")(audio_batch);
	CALL(void (*)(void (*)(void)), "retro_set_input_poll")(poll);
	CALL(void (*)(int16_t (*)(unsigned, unsigned, unsigned, unsigned)), "retro_set_input_state")(state);
	struct info si = { 0 };
	CALL(void (*)(struct info *), "retro_get_system_info")(&si);
	struct game g = { argv[3], NULL, 0, NULL };
	struct stat st;
	const int fd = open(argv[3], O_RDONLY);
	if (!si.need_fullpath && fd >= 0 && fstat(fd, &st) == 0) {
		g.size = (size_t)st.st_size;
		g.data = mmap(NULL, g.size, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
	}
	const bool ok = CALL(bool (*)(const struct game *), "retro_load_game")(&g);
	printf("loaded=%d\n", ok);
	ssize_t n;
	while ((n = read(in, buf, sizeof buf)) > 0)
		for (char *p = buf; p < buf + n; p += sizeof(struct inotify_event) + ((struct inotify_event *)p)->len) {
			const struct inotify_event *e = (struct inotify_event *)p;
			if (e->len && !(e->mask & IN_ISDIR)) printf("opened %s%s\n", e->wd == sub && sub != top ? "dc/" : "", e->name);
		}
	fflush(stdout);
	if (ok) CALL(void (*)(void), "retro_unload_game")();
	return 0;
}
