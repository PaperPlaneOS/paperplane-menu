/* SPDX-License-Identifier: GPL-3.0-or-later */
/* tests/run_alsa_open.sh: RetroArch's ALSA open (audio/common/alsa.c alsa_set_params: the exact rate, a buffer time
 * near audio_latency) on the default PCM. Usage: ra_buffer RATE s16|f32 LATENCY_MS.
 * One line: "RESULT ra RATE FORMAT LATENCY rc=N period=N buffer=N". */
#include <alsa/asoundlib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
	snd_pcm_t *pcm = NULL;
	snd_pcm_hw_params_t *hw;
	snd_pcm_uframes_t period = 0, buffer = 0;
	unsigned rate, time_us;
	snd_pcm_format_t format;
	int rc;

	if (argc != 4)
		return 2;
	rate = atoi(argv[1]);
	time_us = atoi(argv[3]) * 1000;
	format = !strcmp(argv[2], "f32") ? SND_PCM_FORMAT_FLOAT_LE : SND_PCM_FORMAT_S16_LE;
	snd_pcm_hw_params_alloca(&hw);
	if ((rc = snd_pcm_open(&pcm, "default", SND_PCM_STREAM_PLAYBACK, 0)) >= 0 &&
	    (rc = snd_pcm_hw_params_any(pcm, hw)) >= 0 &&
	    (rc = snd_pcm_hw_params_set_access(pcm, hw, SND_PCM_ACCESS_RW_INTERLEAVED)) >= 0 &&
	    (rc = snd_pcm_hw_params_set_format(pcm, hw, format)) >= 0 &&
	    (rc = snd_pcm_hw_params_set_channels(pcm, hw, 2)) >= 0 &&
	    (rc = snd_pcm_hw_params_set_rate(pcm, hw, rate, 0)) >= 0 &&
	    (rc = snd_pcm_hw_params_set_buffer_time_near(pcm, hw, &time_us, NULL)) >= 0 &&
	    (rc = snd_pcm_hw_params(pcm, hw)) >= 0) {
		snd_pcm_hw_params_get_period_size(hw, &period, NULL);
		snd_pcm_hw_params_get_buffer_size(hw, &buffer);
	}
	if (pcm)
		snd_pcm_close(pcm);
	printf("RESULT ra %s %s %s rc=%d period=%lu buffer=%lu\n", argv[1], argv[2], argv[3], rc, period, buffer);
	return 0;
}
