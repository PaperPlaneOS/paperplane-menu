/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu tests: a libretro core that shows which buttons players 1 and 2 hold (tests/smoke_retroarch_pads.sh).
 * Each frame it reads both players' joypads as a bit mask and, when either changed (and on its first frame), writes
 * "PADS p1=<mask> p2=<mask>" to stderr; and player 1's two sticks, "STICKS lx=<x> ly=<y> rx=<x> ry=<y>" when one
 * changed. It saves a 4-byte state, so RetroArch's save state hotkey has something to
 * write. No game needed. The libretro API's few values it uses, as libretro.h has them
 * (API version 1). */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define RETRO_API_VERSION 1
#define RETRO_DEVICE_JOYPAD 1
#define RETRO_DEVICE_ANALOG 5
#define RETRO_DEVICE_ID_JOYPAD_MASK 256
#define RETRO_ENVIRONMENT_SET_PIXEL_FORMAT 10
#define RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME 18
#define RETRO_PIXEL_FORMAT_RGB565 2

struct retro_game_geometry { unsigned base_width, base_height, max_width, max_height; float aspect_ratio; };
struct retro_system_timing { double fps, sample_rate; };
struct retro_system_av_info { struct retro_game_geometry geometry; struct retro_system_timing timing; };
struct retro_system_info { const char *library_name, *library_version, *valid_extensions; bool need_fullpath, block_extract; };
struct retro_game_info { const char *path; const void *data; size_t size; const char *meta; };
typedef bool (*retro_environment_t)(unsigned, void *);
typedef void (*retro_video_refresh_t)(const void *, unsigned, unsigned, size_t);
typedef void (*retro_audio_sample_t)(int16_t, int16_t);
typedef size_t (*retro_audio_sample_batch_t)(const int16_t *, size_t);
typedef void (*retro_input_poll_t)(void);
typedef int16_t (*retro_input_state_t)(unsigned, unsigned, unsigned, unsigned);

static retro_environment_t env_cb;
static retro_video_refresh_t video_cb;
static retro_audio_sample_batch_t audio_cb;
static retro_input_poll_t poll_cb;
static retro_input_state_t state_cb;
static uint16_t frame[16 * 16];
static int16_t silence[2 * 800];
static int last1 = -1, last2 = -1;
static int last_sticks[4];
static uint8_t state[4];

unsigned retro_api_version(void) { return RETRO_API_VERSION; }
void retro_set_environment(retro_environment_t cb)
{
	bool yes = true;
	env_cb = cb;
	cb(RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME, &yes);
}
void retro_set_video_refresh(retro_video_refresh_t cb) { video_cb = cb; }
void retro_set_audio_sample(retro_audio_sample_t cb) { (void)cb; }
void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb) { audio_cb = cb; }
void retro_set_input_poll(retro_input_poll_t cb) { poll_cb = cb; }
void retro_set_input_state(retro_input_state_t cb) { state_cb = cb; }
void retro_init(void) {}
void retro_deinit(void) {}
void retro_get_system_info(struct retro_system_info *info)
{
	memset(info, 0, sizeof *info);
	info->library_name = "PP Pads";
	info->library_version = "1";
	info->valid_extensions = "pads";
}
void retro_get_system_av_info(struct retro_system_av_info *info)
{
	memset(info, 0, sizeof *info);
	info->geometry.base_width = info->geometry.max_width = 16;
	info->geometry.base_height = info->geometry.max_height = 16;
	info->geometry.aspect_ratio = 1.0f;
	info->timing.fps = 60.0;
	info->timing.sample_rate = 48000.0;
}
void retro_set_controller_port_device(unsigned port, unsigned device) { (void)port; (void)device; }
void retro_reset(void) {}
void retro_run(void)
{
	poll_cb();
	int p1 = state_cb(0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_MASK) & 0xffff;
	int p2 = state_cb(1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_MASK) & 0xffff;
	if (p1 != last1 || p2 != last2) {
		fprintf(stderr, "PADS p1=%d p2=%d\n", p1, p2);
		fflush(stderr);
		last1 = p1;
		last2 = p2;
	}
	/* RETRO_DEVICE_INDEX_ANALOG_LEFT 0 and RIGHT 1, RETRO_DEVICE_ID_ANALOG_X 0 and Y 1. */
	int sticks[4];
	for (int i = 0; i < 4; i++) sticks[i] = state_cb(0, RETRO_DEVICE_ANALOG, (unsigned)(i / 2), (unsigned)(i % 2));
	if (memcmp(sticks, last_sticks, sizeof sticks)) {
		fprintf(stderr, "STICKS lx=%d ly=%d rx=%d ry=%d\n", sticks[0], sticks[1], sticks[2], sticks[3]);
		fflush(stderr);
		memcpy(last_sticks, sticks, sizeof sticks);
	}
	video_cb(frame, 16, 16, 32);
	audio_cb(silence, 800);
}
size_t retro_serialize_size(void) { return sizeof state; }
bool retro_serialize(void *data, size_t size) { if (size < sizeof state) return false; memcpy(data, state, sizeof state); return true; }
/* A load (the load state hotkey): one line, so the test sees it. */
bool retro_unserialize(const void *data, size_t size)
{
	if (size < sizeof state) return false;
	memcpy(state, data, sizeof state);
	fprintf(stderr, "UNSERIALIZE\n");
	return true;
}
void retro_cheat_reset(void) {}
void retro_cheat_set(unsigned index, bool enabled, const char *code) { (void)index; (void)enabled; (void)code; }
bool retro_load_game(const struct retro_game_info *game)
{
	(void)game;
	unsigned fmt = RETRO_PIXEL_FORMAT_RGB565;
	env_cb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &fmt);
	return true;
}
bool retro_load_game_special(unsigned type, const struct retro_game_info *info, size_t num) { (void)type; (void)info; (void)num; return false; }
void retro_unload_game(void) {}
unsigned retro_get_region(void) { return 0; }
void *retro_get_memory_data(unsigned id) { (void)id; return NULL; }
size_t retro_get_memory_size(unsigned id) { (void)id; return 0; }
