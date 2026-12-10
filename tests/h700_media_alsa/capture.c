/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Test only (tests/run_h700_media_alsa.sh): records what reaches the loopback's capture side while
 * pp-media plays into its playback side, for SECONDS, and reports it: the largest jump between two
 * frames (left channel) and where, the peak, and the last 20 ms's peak before each stretch of
 * silence (a stop). With alsa-lib, in the guest. */
#include <alsa/asoundlib.h>
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv)
{
	const char *dev = argc > 1 ? argv[1] : "hw:0,1,0";
	int seconds = argc > 2 ? atoi(argv[2]) : 6;
	snd_pcm_t *pcm;
	int rc = snd_pcm_open(&pcm, dev, SND_PCM_STREAM_CAPTURE, 0);
	if (rc < 0) { printf("CAPTURE open %s: %s\n", dev, snd_strerror(rc)); return 1; }
	/* The playback side's own settings (pp-media: 1024 x 4 frames): the loopback holds both sides to them. */
	snd_pcm_hw_params_t *hw;
	snd_pcm_hw_params_alloca(&hw);
	snd_pcm_hw_params_any(pcm, hw);
	snd_pcm_hw_params_set_access(pcm, hw, SND_PCM_ACCESS_RW_INTERLEAVED);
	snd_pcm_hw_params_set_format(pcm, hw, SND_PCM_FORMAT_S16_LE);
	snd_pcm_hw_params_set_channels(pcm, hw, 2);
	snd_pcm_hw_params_set_rate(pcm, hw, 44100, 0);
	snd_pcm_hw_params_set_period_size(pcm, hw, 1024, 0);
	snd_pcm_hw_params_set_buffer_size(pcm, hw, 4096);
	rc = snd_pcm_hw_params(pcm, hw);
	if (rc < 0) { printf("CAPTURE params: %s\n", snd_strerror(rc)); return 1; }
	long total = 44100L * seconds, got = 0, errors = 0;
	short *buf = calloc((size_t)total * 2, sizeof *buf);
	while (got < total && errors < 200) {
		snd_pcm_sframes_t n = snd_pcm_readi(pcm, buf + 2 * got, (snd_pcm_uframes_t)(total - got > 1024 ? 1024 : total - got));
		if (n < 0) { /* the loopback stops its capture when the playback side is reset: again */
			if (errors++ < 3) printf("CAPTURE read: %s (again)\n", snd_strerror((int)n));
			snd_pcm_prepare(pcm);
			usleep(5000);
			continue;
		}
		got += n;
	}
	snd_pcm_close(pcm);
	int peak = 0, step = 0;
	long at = 0, stops = 0;
	for (long i = 1; i < got; i++) {
		int l = buf[2 * i], d = abs(l - buf[2 * (i - 1)]);
		if (abs(l) > peak) peak = abs(l);
		if (d > step) { step = d; at = i; }
	}
	/* A stop: sound, then 50 ms of exact zeros. Its last 20 ms of sound and its last frame. */
	for (long i = 1; i + 2205 < got; i++) {
		if (buf[2 * (i - 1)] == 0 || buf[2 * i] != 0) continue;
		long z = 0;
		while (i + z < got && buf[2 * (i + z)] == 0) z++;
		if (z < 2205) { i += z; continue; }
		int last = 0;
		for (long k = i - 882 > 0 ? i - 882 : 0; k < i; k++) if (abs(buf[2 * k]) > last) last = abs(buf[2 * k]);
		int before = 0;
		for (long k = i - 22050 > 0 ? i - 22050 : 0; k < i - 882; k++) if (abs(buf[2 * k]) > before) before = abs(buf[2 * k]);
		printf("CAPTURE stop at_ms=%ld peak_before=%d peak_last_20ms=%d last_frame=%d\n", i * 1000 / 44100, before, last,
		       buf[2 * (i - 1)]);
		stops++;
		i += z;
	}
	printf("CAPTURE frames=%ld peak=%d max_step=%d at_ms=%ld stops=%ld\n", got, peak, step, at * 1000 / 44100, stops);
	return 0;
}
