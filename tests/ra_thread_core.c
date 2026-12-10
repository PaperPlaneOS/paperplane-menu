/* SPDX-License-Identifier: GPL-3.0-or-later */
/* A libretro core for tests/smoke_retroarch_resume.sh: a 64x48 frame each retro_run and its sound from a thread of its
 * own, as Flycast's emulation thread with threaded rendering pushes it: from the first retro_run to retro_unload_game,
 * in short batches without a pause, so that a quit's save always finds a push under way. A small state it can save and
 * load. Test only. */
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

struct retro_system_info { const char *name, *version, *exts; bool need_fullpath, block_extract; };
struct retro_game_geometry { unsigned base_width, base_height, max_width, max_height; float aspect_ratio; };
struct retro_system_timing { double fps, sample_rate; };
struct retro_system_av_info { struct retro_game_geometry geometry; struct retro_system_timing timing; };
struct retro_game_info { const char *path; const void *data; size_t size; const char *meta; };

typedef bool (*env_t)(unsigned, void *);
typedef void (*video_t)(const void *, unsigned, unsigned, size_t);
typedef size_t (*batch_t)(const int16_t *, size_t);

#define W 64
#define H 48
#define ENV_SET_PIXEL_FORMAT 10
#define FMT_RGB565 2
#define STATE_SIZE 65536

static env_t env_cb;
static video_t video_cb;
static batch_t batch_cb;
static uint16_t frame[W * H];
static uint8_t state[STATE_SIZE];
static pthread_t pusher;
static volatile int running, started;

static void *push(void *arg)
{
	int16_t buf[2 * 64];
	(void)arg;
	for (int i = 0; i < 2 * 64; i++) buf[i] = (int16_t)(i * 97);
	while (running) batch_cb(buf, 64);
	return NULL;
}

unsigned retro_api_version(void) { return 1; }
void retro_get_system_info(struct retro_system_info *i)
{
	memset(i, 0, sizeof *i);
	i->name = "PaperPlane thread test";
	i->version = "1";
	i->exts = "thr";
	i->need_fullpath = true;
}
void retro_get_system_av_info(struct retro_system_av_info *i)
{
	memset(i, 0, sizeof *i);
	i->geometry.base_width = i->geometry.max_width = W;
	i->geometry.base_height = i->geometry.max_height = H;
	i->geometry.aspect_ratio = (float)W / H;
	i->timing.fps = 60.0;
	i->timing.sample_rate = 44100.0;
}
void retro_set_environment(env_t cb) { env_cb = cb; }
void retro_set_video_refresh(video_t cb) { video_cb = cb; }
void retro_set_audio_sample(void (*cb)(int16_t, int16_t)) { (void)cb; }
void retro_set_audio_sample_batch(batch_t cb) { batch_cb = cb; }
void retro_set_input_poll(void (*cb)(void)) { (void)cb; }
void retro_set_input_state(int16_t (*cb)(unsigned, unsigned, unsigned, unsigned)) { (void)cb; }
void retro_set_controller_port_device(unsigned port, unsigned device) { (void)port; (void)device; }
void retro_init(void) {}
void retro_deinit(void) {}
void retro_reset(void) {}
bool retro_load_game(const struct retro_game_info *g)
{
	unsigned fmt = FMT_RGB565;
	(void)g;
	if (!env_cb(ENV_SET_PIXEL_FORMAT, &fmt)) return false;
	for (int i = 0; i < W * H; i++) frame[i] = (uint16_t)(i * 31);
	for (int i = 0; i < STATE_SIZE; i++) state[i] = (uint8_t)(i * 7);
	return true;
}
bool retro_load_game_special(unsigned type, const struct retro_game_info *g, size_t n) { (void)type; (void)g; (void)n; return false; }
void retro_unload_game(void)
{
	if (started) {
		running = 0;
		pthread_join(pusher, NULL);
		started = 0;
	}
}
void retro_run(void)
{
	if (!started) { /* after RetroArch's drivers are up, as Flycast starts its thread */
		running = 1;
		started = pthread_create(&pusher, NULL, push, NULL) == 0;
	}
	video_cb(frame, W, H, W * 2);
}
unsigned retro_get_region(void) { return 0; }
size_t retro_serialize_size(void) { return STATE_SIZE; }
bool retro_serialize(void *data, size_t size)
{
	if (size < STATE_SIZE) return false;
	memcpy(data, state, STATE_SIZE);
	return true;
}
bool retro_unserialize(const void *data, size_t size)
{
	if (size < STATE_SIZE) return false;
	memcpy(state, data, STATE_SIZE);
	return true;
}
void *retro_get_memory_data(unsigned id) { (void)id; return NULL; }
size_t retro_get_memory_size(unsigned id) { (void)id; return 0; }
void retro_cheat_reset(void) {}
void retro_cheat_set(unsigned i, bool on, const char *code) { (void)i; (void)on; (void)code; }
