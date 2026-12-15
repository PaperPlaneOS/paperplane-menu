/* SPDX-License-Identifier: GPL-3.0-or-later */
/* tests/run_alsa_open.sh: SDL_OpenAudioDevice on ALSA's default PCM, as a program or an OpenAL built on SDL2 opens
 * it (openal-soft's SDL2 backend: the default device, SDL_AUDIO_ALLOW_ANY_CHANGE), then 150 ms of silence.
 * Usage: sdl_open RATE u8|s16|s32|f32 CHANNELS SAMPLES. One line: "RESULT sdl RATE FORMAT CHANNELS ok ..." or
 * "... fail <SDL's error>". */
#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void silence(void *user, Uint8 *stream, int len)
{
	(void)user;
	memset(stream, 0, len);
}

int main(int argc, char **argv)
{
	SDL_AudioSpec want = { 0 }, have = { 0 };
	SDL_AudioDeviceID dev;

	if (argc != 5)
		return 2;
	want.freq = atoi(argv[1]);
	want.format = !strcmp(argv[2], "u8") ? AUDIO_U8 : !strcmp(argv[2], "s32") ? AUDIO_S32SYS
		: !strcmp(argv[2], "f32") ? AUDIO_F32SYS : AUDIO_S16SYS;
	want.channels = atoi(argv[3]);
	want.samples = atoi(argv[4]);
	want.callback = silence;
	if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
		printf("RESULT sdl %s %s %s fail init: %s\n", argv[1], argv[2], argv[3], SDL_GetError());
		return 1;
	}
	dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, SDL_AUDIO_ALLOW_ANY_CHANGE);
	if (!dev) {
		printf("RESULT sdl %s %s %s fail %s\n", argv[1], argv[2], argv[3], SDL_GetError());
		return 1;
	}
	SDL_PauseAudioDevice(dev, 0);
	SDL_Delay(150);
	SDL_CloseAudioDevice(dev);
	printf("RESULT sdl %s %s %s ok freq=%d samples=%d\n", argv[1], argv[2], argv[3], have.freq, have.samples);
	return 0;
}
