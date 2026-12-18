/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: button sounds (uisound.h).
 *
 * The PCM: S16 stereo at 44100 Hz, periods of 1024 frames, 4 of them (the media helper's settings, which play on the
 * codecs of both chips and on the H700's TV card), the kernel filling played regions with silence. Opened non-blocking
 * (a device another program holds answers EBUSY at once). On the device's own codec the stream is stopped (DROP) and
 * prepared again between sounds, so no DMA runs while nothing plays, and the codec's path stays up while the device
 * is open. On the TV's card (and the Bluetooth loopback card) it runs on between sounds, fed with silence, so the TV
 * keeps its sound on. The kernel starts the stream by itself once a full buffer is written (its start threshold), as
 * the kept stream's first fill does: a stream found running then counts as started.
 *
 * A sound is mixed into a timeline of frames counted from the stream's prepare (ring, mono), then written from there.
 * Every sound is followed by TAIL frames of zeros, and the stream is stopped only once those play, so the output
 * starts and ends at zero. A sound that comes while one plays is mixed in: what is queued beyond AHEAD frames past
 * the DMA's position is taken back (SNDRV_PCM_IOCTL_REWIND) and written again with both. The first sound after an
 * open that powered the speaker up starts no earlier than the chip's lead (chip.h sound_lead_ms) after the open. */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#if defined(__linux__) && !defined(PP_HOST)
#include <limits.h>
#include <sys/ioctl.h>
#include <sound/asound.h>
#define UISOUND_DEVICE 1
#endif

#include "pp.h"
#include "testlog.h"
#include "uisound.h"
#include "uisound_data.h"

#ifndef EBADFD
#define EBADFD EBADF /* not on macOS, where only the model runs */
#endif

#define RATE 44100
#define PERIOD 1024
#define PERIODS 4
#define RING 8192      /* the timeline, frames: more than the buffer, the longest sound and AHEAD together */
#define AHEAD 512      /* a sound mixed into one playing starts this far past the DMA (11.6 ms) */
#define TAIL 1024      /* zeros written after the last sound (23 ms) */
#define DONE_PAST 512  /* the stream is stopped once this much of the tail has played (11.6 ms) */
#define IDLE_MS 10000  /* the device is closed this long after the last sound, unless the menu keeps it (front) */
#define KEEP_LOW 2048  /* the TV's running stream is topped up with silence once fewer frames than this are queued */
#define RETRY_BUSY_MS 250   /* a device kept for the menu that another program holds: tried again this often */
#define RETRY_ERR_MS 5000   /* and one that failed otherwise */
#define COLD_MS 40     /* an open at least this slow powered the speaker up (the H700's 50 ms wait in the prepare) */
#define BUSY_MS 150    /* a sound waits this long for a device another program holds, then is dropped */
#define QMAX 8
#define RELEASE_WAIT_MS 300 /* pp_uisound_release's bound: the thread's longest step is an open's speaker power-up */

static const struct { const int16_t *s; unsigned n; } g_snd[PP_SND_COUNT] = {
	[PP_SND_MOVE] = { pp_snd_move, sizeof pp_snd_move / sizeof pp_snd_move[0] },
	[PP_SND_CONFIRM] = { pp_snd_confirm, sizeof pp_snd_confirm / sizeof pp_snd_confirm[0] },
	[PP_SND_BACK] = { pp_snd_back, sizeof pp_snd_back / sizeof pp_snd_back[0] },
	[PP_SND_BUMP] = { pp_snd_bump, sizeof pp_snd_bump / sizeof pp_snd_bump[0] },
};

/* ---- shared with the UI thread: under g_m ---- */
static pthread_mutex_t g_m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;   /* to the thread */
static pthread_cond_t g_done = PTHREAD_COND_INITIALIZER; /* from it: a release finished */
static int g_thread;                 /* started */
static int g_on, g_volume;           /* pp_uisound_configure */
static int g_clip;                   /* pp_uisound_clip */
static int g_front;                  /* pp_uisound_front: the device kept open while the menu is in front */
static int g_opening;                /* the thread is opening the device for the menu (no sound asked yet) */
static char g_spec[24];              /* pp_uisound_pcm */
static unsigned g_spec_gen;
static struct { enum pp_snd s; uint64_t at; int warm; } g_q[QMAX];
static int g_qn;
static int g_rel;                    /* 0 none, 1 close after the sound playing, 2 close now */
static const char *g_rel_why = "";
static unsigned g_rel_asked, g_rel_done;
static int g_is_open;                /* the thread has the device open */
static int g_busy;                   /* the thread is playing a batch of sounds (it may be opening the device) */
static uint64_t g_closed_at;         /* when the thread last closed the device (pp_now_ms), 0 never */
#define WARM_AFTER_MS 4000           /* the codec's 5 s pmdown_time, less a margin */
static int g_cold;                   /* the speaker is down for sure (after a sleep): the next open is cold */

static uint64_t now_us(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

/* ---- the PCM: the kernel's (device builds) or its model (host builds) ---- */
struct pcm {
	int fd;
	unsigned card, device;
	unsigned long buffer, period;
#ifdef PP_HOST
	int state;                 /* 0 setup, 1 prepared, 2 running, 3 underrun */
	unsigned long start_threshold; /* as the kernel: a write that fills the queue to this starts the stream */
	unsigned long long appl, hw_base;
	uint64_t t0_us;
	int16_t data[PERIOD * PERIODS * 2];
	int dump;
	unsigned long long dumped;
	char marker[600];
#endif
};

#ifdef PP_HOST
static const char *const g_snd_names[PP_SND_COUNT] = { "move", "confirm", "back", "bump" };
static void fake_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void fake_log(const char *fmt, ...)
{
	char text[200];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(text, sizeof text, fmt, ap);
	va_end(ap);
	pp_log_event("uisound_fake", "%s", text);
}

/* What the model has played up to hw, into the dump. */
static void fake_dump_to(struct pcm *p, unsigned long long hw)
{
	while (p->dump >= 0 && p->dumped < hw) {
		unsigned at = (unsigned)(p->dumped % p->buffer);
		unsigned long long n = hw - p->dumped;
		if (n > p->buffer - at) n = p->buffer - at;
		if (write(p->dump, p->data + 2 * at, (size_t)n * 4) < 0) break;
		p->dumped += n;
	}
}

static unsigned long long fake_hw(struct pcm *p)
{
	if (p->state != 2) return p->hw_base;
	unsigned long long hw = p->hw_base + (now_us() - p->t0_us) * RATE / 1000000ull;
	if (hw >= p->appl) { /* ran dry: an underrun, the stream stops */
		hw = p->appl;
		p->state = 3;
		p->hw_base = hw;
	}
	fake_dump_to(p, hw);
	return hw;
}
#endif

/* 0, or -errno with why set. */
static int pcm_open(struct pcm *p, char *why, size_t whylen)
{
#ifdef PP_HOST
	if (!getenv("PP_UISOUND_FAKE_PCM")) {
		snprintf(why, whylen, "no_pcm_on_host");
		return -ENODEV;
	}
	const char *busy = getenv("PP_UISOUND_FAKE_BUSY");
	if (busy && *busy && access(busy, F_OK) == 0) {
		snprintf(why, whylen, "busy");
		return -EBUSY;
	}
	const char *ms = getenv("PP_UISOUND_FAKE_PREPARE_MS"), *dump = getenv("PP_UISOUND_FAKE_DUMP");
	if (ms) usleep((useconds_t)atoi(ms) * 1000u);
	/* PP_UISOUND_FAKE_OPEN_HOLD=N: the N-th open (logged op=open_held at its start) lasts until a release that cuts at
	 * once is asked (this thread, in the open, takes no request meanwhile), then 5 ms more, so that release waits for
	 * it whatever the host's speed (host tests of a launch during an open). At most 20 s. */
	static int opens;
	const char *hold = getenv("PP_UISOUND_FAKE_OPEN_HOLD");
	if (hold && atoi(hold) == ++opens) {
		fake_log("op=open_held");
		for (int i = 0; i < 20000; i++) {
			pthread_mutex_lock(&g_m);
			int cut = g_rel == 2;
			pthread_mutex_unlock(&g_m);
			if (cut) break;
			usleep(1000);
		}
		usleep(5000);
	}
	p->buffer = PERIOD * PERIODS;
	p->period = PERIOD;
	p->start_threshold = p->buffer; /* the device's sw_params below */
	p->state = 1;
	p->appl = p->hw_base = 0;
	p->fd = 1;
	p->dump = dump && *dump ? open(dump, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644) : -1;
	p->dumped = 0;
	snprintf(p->marker, sizeof p->marker, "%s/uisound-pcm-open", pp_env("PAPERPLANE_RUN", "."));
	int fd = open(p->marker, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
	if (fd >= 0) close(fd);
	fake_log("op=open pcm=%u,%u", p->card, p->device);
	return 0;
#elif defined(UISOUND_DEVICE)
	char path[64];
	snprintf(path, sizeof path, "/dev/snd/pcmC%uD%up", p->card, p->device);
	p->fd = open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
	if (p->fd < 0) {
		int e = errno;
		snprintf(why, whylen, "open_%s", e == EBUSY ? "busy" : strerror(e));
		return -e;
	}
	/* The hardware parameters as tinyalsa 2.0.0's pcm_set_config asks for them (the media helper's PCM). */
	struct snd_pcm_hw_params hw;
	memset(&hw, 0, sizeof hw);
	for (int i = 0; i <= SNDRV_PCM_HW_PARAM_LAST_MASK - SNDRV_PCM_HW_PARAM_FIRST_MASK; i++)
		hw.masks[i].bits[0] = hw.masks[i].bits[1] = ~0u;
	for (int i = 0; i <= SNDRV_PCM_HW_PARAM_LAST_INTERVAL - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL; i++) {
		hw.intervals[i].min = 0;
		hw.intervals[i].max = ~0u;
	}
	struct { int param; unsigned bit; } masks[] = {
		{ SNDRV_PCM_HW_PARAM_ACCESS, SNDRV_PCM_ACCESS_RW_INTERLEAVED },
		{ SNDRV_PCM_HW_PARAM_FORMAT, SNDRV_PCM_FORMAT_S16_LE },
	};
	for (size_t i = 0; i < sizeof masks / sizeof masks[0]; i++) {
		struct snd_mask *m = &hw.masks[masks[i].param - SNDRV_PCM_HW_PARAM_FIRST_MASK];
		memset(m->bits, 0, sizeof m->bits);
		m->bits[masks[i].bit >> 5] |= 1u << (masks[i].bit & 31);
	}
	struct { int param; unsigned v; int exact; } ints[] = {
		{ SNDRV_PCM_HW_PARAM_PERIOD_SIZE, PERIOD, 0 }, { SNDRV_PCM_HW_PARAM_CHANNELS, 2, 1 },
		{ SNDRV_PCM_HW_PARAM_PERIODS, PERIODS, 1 }, { SNDRV_PCM_HW_PARAM_RATE, RATE, 1 },
	};
	for (size_t i = 0; i < sizeof ints / sizeof ints[0]; i++) {
		struct snd_interval *v = &hw.intervals[ints[i].param - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL];
		v->min = ints[i].v;
		if (ints[i].exact) {
			v->max = ints[i].v;
			v->integer = 1;
		}
	}
	hw.rmask = ~0u;
	hw.info = ~0u;
	if (ioctl(p->fd, SNDRV_PCM_IOCTL_HW_PARAMS, &hw) < 0) {
		int e = errno;
		snprintf(why, whylen, "hw_params_%s", strerror(e));
		close(p->fd);
		p->fd = -1;
		return -e;
	}
	/* The refined values (integer intervals: their max, as tinyalsa's param_get_int). */
	p->period = hw.intervals[SNDRV_PCM_HW_PARAM_PERIOD_SIZE - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL].max;
	p->buffer = p->period * hw.intervals[SNDRV_PCM_HW_PARAM_PERIODS - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL].max;
	struct snd_pcm_sw_params sw;
	memset(&sw, 0, sizeof sw);
	sw.tstamp_mode = SNDRV_PCM_TSTAMP_NONE;
	sw.period_step = 1;
	sw.avail_min = p->period;
	sw.start_threshold = p->buffer; /* started explicitly (SNDRV_PCM_IOCTL_START) */
	sw.stop_threshold = p->buffer;
	sw.xfer_align = p->period / 2; /* as tinyalsa: ignored by this kernel */
	sw.boundary = p->buffer;
	while (sw.boundary * 2 <= INT_MAX - p->buffer) sw.boundary *= 2;
	sw.silence_threshold = sw.silence_size = p->buffer; /* played regions become silence */
	sw.proto = SNDRV_PCM_VERSION;
	if (ioctl(p->fd, SNDRV_PCM_IOCTL_SW_PARAMS, &sw) < 0) {
		sw.silence_threshold = sw.silence_size = 0;
		if (ioctl(p->fd, SNDRV_PCM_IOCTL_SW_PARAMS, &sw) < 0) {
			int e = errno;
			snprintf(why, whylen, "sw_params_%s", strerror(e));
			close(p->fd);
			p->fd = -1;
			return -e;
		}
	}
	if (ioctl(p->fd, SNDRV_PCM_IOCTL_PREPARE) < 0) { /* the codec's path powers up here */
		int e = errno;
		snprintf(why, whylen, "prepare_%s", strerror(e));
		close(p->fd);
		p->fd = -1;
		return -e;
	}
	return 0;
#else
	(void)p;
	snprintf(why, whylen, "no_pcm_in_this_build");
	return -ENODEV;
#endif
}

static int pcm_prepare(struct pcm *p)
{
#ifdef PP_HOST
	fake_hw(p);
	if (p->state == 2) return -EBUSY; /* as the kernel: a running stream is not prepared (pcm_native.c) */
	p->state = 1;
	p->appl = p->hw_base = 0;
	p->dumped = 0;
	return 0;
#elif defined(UISOUND_DEVICE)
	return ioctl(p->fd, SNDRV_PCM_IOCTL_PREPARE) < 0 ? -errno : 0;
#else
	(void)p;
	return -ENODEV;
#endif
}

/* Frames taken (never waits), or -errno: -EAGAIN when full, -EPIPE after an underrun. */
static long pcm_write(struct pcm *p, const int16_t *buf, unsigned long frames)
{
#ifdef PP_HOST
	unsigned long long hw = fake_hw(p);
	if (p->state == 3) return -EPIPE;
	if (p->state == 0) return -EBADFD;
	unsigned long long room = p->buffer - (p->appl - hw);
	if (!room) return -EAGAIN;
	if (frames > room) frames = (unsigned long)room;
	for (unsigned long i = 0; i < frames; i++) {
		unsigned at = (unsigned)((p->appl + i) % p->buffer);
		p->data[2 * at] = buf[2 * i];
		p->data[2 * at + 1] = buf[2 * i + 1];
	}
	p->appl += frames;
	if (p->state == 1 && p->appl - hw >= p->start_threshold) { /* the kernel's own start (pcm_lib.c) */
		p->state = 2;
		p->t0_us = now_us();
		p->hw_base = hw;
		fake_log("op=start queued=%llu", p->appl - hw);
	}
	return (long)frames;
#elif defined(UISOUND_DEVICE)
	struct snd_xferi x;
	memset(&x, 0, sizeof x);
	x.buf = (void *)buf;
	x.frames = frames;
	if (ioctl(p->fd, SNDRV_PCM_IOCTL_WRITEI_FRAMES, &x) < 0) return -errno;
	return (long)x.result;
#else
	(void)p; (void)buf; (void)frames;
	return -ENODEV;
#endif
}

static int pcm_start(struct pcm *p)
{
#ifdef PP_HOST
	if (p->state != 1 || !p->appl) return -EBADFD;
	p->state = 2;
	p->t0_us = now_us();
	fake_log("op=start queued=%llu", p->appl);
	return 0;
#elif defined(UISOUND_DEVICE)
	return ioctl(p->fd, SNDRV_PCM_IOCTL_START) < 0 ? -errno : 0;
#else
	(void)p;
	return -ENODEV;
#endif
}

/* 1 while the stream runs (started by pcm_start or by the kernel at its start threshold). */
static int pcm_running(struct pcm *p)
{
#ifdef PP_HOST
	fake_hw(p);
	return p->state == 2;
#elif defined(UISOUND_DEVICE)
	struct snd_pcm_status st;
	memset(&st, 0, sizeof st);
	return ioctl(p->fd, SNDRV_PCM_IOCTL_STATUS, &st) == 0 && st.state == SNDRV_PCM_STATE_RUNNING;
#else
	(void)p;
	return 0;
#endif
}

/* Frames queued and not yet played, or -errno (-EPIPE after an underrun). */
static long pcm_delay(struct pcm *p)
{
#ifdef PP_HOST
	unsigned long long hw = fake_hw(p);
	if (p->state == 3) return -EPIPE;
	return (long)(p->appl - hw);
#elif defined(UISOUND_DEVICE)
	snd_pcm_sframes_t d = 0;
	if (ioctl(p->fd, SNDRV_PCM_IOCTL_DELAY, &d) < 0) return -errno;
	return (long)d;
#else
	(void)p;
	return -ENODEV;
#endif
}

/* Takes back up to frames of what is queued; returns how many were. */
static unsigned long pcm_rewind(struct pcm *p, unsigned long frames)
{
#ifdef PP_HOST
	unsigned long long hw = fake_hw(p);
	if (p->state != 1 && p->state != 2) return 0;
	if (frames > p->appl - hw) frames = (unsigned long)(p->appl - hw);
	p->appl -= frames;
	return frames;
#elif defined(UISOUND_DEVICE)
	snd_pcm_uframes_t v = frames;
	if (ioctl(p->fd, SNDRV_PCM_IOCTL_REWIND, &v) < 0) return 0;
	return (unsigned long)v;
#else
	(void)p; (void)frames;
	return 0;
#endif
}

static void pcm_drop(struct pcm *p)
{
#ifdef PP_HOST
	unsigned long long hw = fake_hw(p);
	fake_log("op=drop played=%llu queued=%llu", hw, p->appl - hw);
	p->state = 0;
#elif defined(UISOUND_DEVICE)
	ioctl(p->fd, SNDRV_PCM_IOCTL_DROP);
#else
	(void)p;
#endif
}

static void pcm_close(struct pcm *p)
{
#ifdef PP_HOST
	fake_hw(p);
	if (p->dump >= 0) close(p->dump);
	p->dump = -1;
	unlink(p->marker);
	fake_log("op=close");
#elif defined(UISOUND_DEVICE)
	if (p->fd >= 0) close(p->fd); /* a running stream is dropped by the close */
#endif
	p->fd = -1;
}

/* ---- the sound thread ---- */
static struct {
	struct pcm pcm;
	int open, running, closing;
	int keep;                      /* the TV's card: the stream runs on with silence between sounds */
	unsigned long long appl, end;  /* frames since the prepare: written; past the last sound */
	int32_t ring[RING];
	uint64_t idle_at;
	uint64_t lead_until;           /* after a cold open: no sound starts before this (pp_now_ms), 0 none */
	unsigned long long floor;      /* the frame the lead ends at: no sound of this stream starts before it */
	uint64_t retry_at;             /* a kept device's next open (pp_now_ms), after a failed one */
	unsigned played, dropped, busy;
	char spec[24];
	unsigned spec_gen;
	int err_logged;
} E = { .pcm = { .fd = -1 } };

static void publish_open(int open)
{
	pthread_mutex_lock(&g_m);
	g_is_open = open;
	if (!open) g_closed_at = pp_now_ms();
	pthread_mutex_unlock(&g_m);
}

static void dev_close(const char *why)
{
	if (!E.open) return;
	if (E.running) pcm_drop(&E.pcm);
	pcm_close(&E.pcm);
	E.open = E.running = E.closing = 0;
	E.lead_until = 0;
	if (pp_diag_or_test()) pp_log_event("uisound_close", "why=%s played=%u dropped=%u busy=%u", why, E.played, E.dropped, E.busy);
	E.played = E.dropped = E.busy = 0;
	publish_open(0);
}

/* The card and device of spec ("card,device"; "" the codec). */
static void spec_parse(const char *spec, unsigned *card, unsigned *device)
{
	*card = *device = 0;
	if (spec && *spec) sscanf(spec, "%u,%u", card, device);
}

/* why: "key" (a sound asked for it) or "front" (kept for the menu). A cold open (the device's speaker path down: never
 * opened, closed more than WARM_AFTER_MS ago, after a sleep, or an open slow enough to have powered it up) holds the
 * first sound back for the chip's lead. */
static int dev_open(const char *why)
{
	char reason[96] = "";
	spec_parse(E.spec, &E.pcm.card, &E.pcm.device);
	pthread_mutex_lock(&g_m);
	uint64_t t0 = pp_now_ms();
	int cold = g_cold || !g_closed_at || t0 - g_closed_at >= WARM_AFTER_MS;
	int keep = E.spec[0] != 0 && g_front && g_on && g_volume > 0 && !g_clip;
	pthread_mutex_unlock(&g_m);
	int rc = pcm_open(&E.pcm, reason, sizeof reason);
	if (rc < 0) {
		if (rc != -EBUSY && !E.err_logged) { /* once a run: a key a second must not fill the log */
			pp_log_event("uisound_error", "pcm=%u,%u why=%s", E.pcm.card, E.pcm.device, reason);
			E.err_logged = 1;
		}
		return rc;
	}
	uint64_t t1 = pp_now_ms();
	E.open = 1;
	E.running = E.closing = 0;
	E.appl = E.end = E.floor = 0;
	E.keep = keep;
	if (t1 - t0 >= COLD_MS) cold = 1;
	E.lead_until = cold && !E.keep && pp_chip->sound_lead_ms > 0 ? t1 + (uint64_t)pp_chip->sound_lead_ms : 0;
	pthread_mutex_lock(&g_m);
	g_cold = 0;
	pthread_mutex_unlock(&g_m);
	publish_open(1); /* before the line: a key after it finds the device open */
	if (pp_diag_or_test())
		pp_log_event("uisound_open", "pcm=%u,%u why=%s ms=%llu buffer=%lu period=%lu cold=%d lead_ms=%d", E.pcm.card,
		             E.pcm.device, why, (unsigned long long)(t1 - t0), E.pcm.buffer, E.pcm.period, cold,
		             E.lead_until ? pp_chip->sound_lead_ms : 0);
	return 0;
}

/* Back to a prepared, empty stream (after its sounds played out, or after an underrun). A running stream is stopped
 * first, also one the kernel started (a prepare of a running stream fails). A device that can't be prepared is closed
 * and opened again no sooner than RETRY_ERR_MS later. */
static void dev_reset(void)
{
	if (E.running || pcm_running(&E.pcm)) pcm_drop(&E.pcm);
	E.running = 0;
	E.appl = E.end = E.floor = 0;
	if (pcm_prepare(&E.pcm) < 0) {
		dev_close("prepare_failed");
		E.retry_at = pp_now_ms() + RETRY_ERR_MS;
	}
}

/* The DMA's position in frames since the prepare, or -1 after an underrun (the stream reset). */
static long long dev_hw(void)
{
	if (!E.running) return (long long)E.appl;
	long d = pcm_delay(&E.pcm);
	if (d < 0 || (unsigned long long)d > E.appl) {
		dev_reset();
		return -1;
	}
	return (long long)(E.appl - (unsigned long long)d);
}

static void mix(enum pp_snd s)
{
	unsigned long long pos = E.appl;
	if (E.running) {
		long long hw = dev_hw();
		if (hw < 0) {
			if (!E.open) return;
			pos = E.appl;
		} else if ((unsigned long long)hw + AHEAD < E.appl) {
			E.appl -= pcm_rewind(&E.pcm, (unsigned long)(E.appl - (unsigned long long)hw - AHEAD));
			pos = E.appl;
		}
	} else if (!E.appl && E.lead_until) { /* the first sound after a cold open: silence until the lead is over */
		uint64_t now = pp_now_ms();
		if (now < E.lead_until) E.floor = (E.lead_until - now) * RATE / 1000;
		E.lead_until = 0;
	}
	if (pos < E.floor) pos = E.floor;
	/* Frames from the first one not written and past the last sound up to this one's end: zeros (a lead, or the
	 * silence the TV's stream had there), then the sound added in. */
	unsigned long long hi = pos + g_snd[s].n;
	for (unsigned long long f = E.end > E.appl ? E.end : E.appl; f < hi; f++) E.ring[f % RING] = 0;
	for (unsigned i = 0; i < g_snd[s].n; i++) E.ring[(pos + i) % RING] += g_snd[s].s[i];
	if (hi > E.end) E.end = hi;
	E.played++;
#ifdef PP_HOST
	fake_log("op=sound name=%s at=%llu", g_snd_names[s], pos);
#endif
}

/* Writes what is due (the sounds, then TAIL zeros; on the TV silence up to a full buffer), as far as there is room;
 * starts the stream. */
static void feed(void)
{
	int16_t buf[256 * 2];
	unsigned long long target = E.end ? E.end + TAIL : 0;
	if (E.keep) {
		long long hw = dev_hw();
		if (hw < 0 && !E.open) return;
		if (hw < 0) hw = (long long)E.appl;
		if ((unsigned long long)hw + E.pcm.buffer > target) target = (unsigned long long)hw + E.pcm.buffer;
	}
	if (!target) return; /* no sound since the prepare */
	while (E.open && E.appl < target) {
		unsigned long n = (unsigned long)(target - E.appl);
		if (n > 256) n = 256;
		for (unsigned long i = 0; i < n; i++) {
			unsigned long long f = E.appl + i;
			int32_t v = f < E.end ? E.ring[f % RING] : 0;
			if (v > 32767) v = 32767;
			if (v < -32768) v = -32768;
			buf[2 * i] = buf[2 * i + 1] = (int16_t)v;
		}
		long r = pcm_write(&E.pcm, buf, n);
		if (r == -EAGAIN || r == 0) break;
		if (r < 0) { /* an underrun or a lost device: start again empty */
			dev_reset();
			return;
		}
		E.appl += (unsigned long long)r;
	}
	if (E.open && !E.running && E.appl) {
		if (pcm_start(&E.pcm) == 0 || pcm_running(&E.pcm)) E.running = 1;
		else dev_reset();
	}
}

/* IDLE_MS; host tests may shorten it (PP_UISOUND_IDLE_MS). */
static uint64_t idle_ms(void)
{
#ifdef PP_HOST
	const char *v = getenv("PP_UISOUND_IDLE_MS");
	if (v && *v) return (uint64_t)atoi(v);
#endif
	return IDLE_MS;
}

/* Under g_m: the menu wants the device open now (in front, sounds on, no preview's sound holding it). */
static int want_open(void) { return g_front && g_on && g_volume > 0 && !g_clip; }

/* Milliseconds until the thread has something to do on its own, -1 for nothing. Under g_m. */
static int next_ms(uint64_t now)
{
	if (!E.open) {
		if (!want_open()) return -1;
		return E.retry_at > now ? (int)(E.retry_at - now) : 0;
	}
	if (E.running) { /* reads only, so nothing here closes the device */
		long d = pcm_delay(&E.pcm);
		if (d < 0 || (unsigned long long)d > E.appl) return 0;
		unsigned long long hw = E.appl - (unsigned long long)d;
		if (E.keep) { /* topped up once fewer than KEEP_LOW frames are queued */
			if ((unsigned long)d < KEEP_LOW || E.appl < E.end + TAIL) return 1;
			return (int)(((unsigned long)d - KEEP_LOW) * 1000 / RATE) + 1;
		}
		unsigned long long due = E.end + DONE_PAST;
		if (hw >= due || E.appl < E.end + TAIL) return 1;
		return (int)((due - hw) * 1000 / RATE) + 1;
	}
	if (E.keep) return 5; /* the TV's stream did not start: tried again */
	if (want_open()) return -1; /* kept open for the menu: no idle close */
	return E.idle_at > now ? (int)(E.idle_at - now) : 0;
}

static void *uisound_main(void *arg)
{
	(void)arg;
	struct { enum pp_snd s; uint64_t at; int warm; } q[QMAX];
	for (;;) {
		pthread_mutex_lock(&g_m);
		for (;;) {
			if (g_qn || g_rel || g_spec_gen != E.spec_gen) break;
			int ms = next_ms(pp_now_ms());
			if (ms == 0) break;
			if (ms < 0) {
				pthread_cond_wait(&g_cv, &g_m);
				continue;
			}
			struct timespec ts;
			clock_gettime(CLOCK_REALTIME, &ts);
			ts.tv_nsec += (long)ms * 1000000L;
			ts.tv_sec += ts.tv_nsec / 1000000000L;
			ts.tv_nsec %= 1000000000L;
			if (pthread_cond_timedwait(&g_cv, &g_m, &ts) != 0) break;
		}
		int n = g_qn, rel = g_rel, allowed = g_on && g_volume > 0;
		const char *why = g_rel_why;
		unsigned asked = g_rel_asked;
		memcpy(q, g_q, sizeof q[0] * (size_t)n);
		g_qn = 0;
		g_rel = 0;
		g_busy = n > 0;
		if (g_spec_gen != E.spec_gen) {
			E.spec_gen = g_spec_gen;
			snprintf(E.spec, sizeof E.spec, "%s", g_spec);
			E.retry_at = 0;
			pthread_mutex_unlock(&g_m);
			dev_close("output");
			pthread_mutex_lock(&g_m);
		}
		int keep_open = want_open();
		pthread_mutex_unlock(&g_m);
		/* The TV's stream runs on only while the device is kept and no release is under way. */
		E.keep = E.open && E.spec[0] && keep_open && !E.closing && !rel;

		for (int i = 0; i < n; i++) {
			if (!allowed || E.closing || (q[i].warm && !E.open)) {
				E.dropped++;
				continue;
			}
			/* The device another program holds (the media helper's clip, still fading out after the key that
			 * stopped it), or a preview's sound that may take it: tried again for BUSY_MS from the key. */
			while (!E.open) {
				pthread_mutex_lock(&g_m);
				int stop = g_rel == 2 || !g_on || g_volume <= 0, clip = g_clip;
				pthread_mutex_unlock(&g_m);
				if (stop) break;
				if (!clip) {
					int rc = dev_open("key");
					if (rc == 0 || rc != -EBUSY) break;
				}
				if (pp_now_ms() >= q[i].at + BUSY_MS) break;
				usleep(5000);
			}
			if (!E.open) {
				E.busy++;
				continue;
			}
			mix(q[i].s);
		}
		if (E.open) feed();

		if (rel == 2 || (rel == 1 && !E.running)) dev_close(why);
		else if (rel == 1) E.closing = 1;
		if (E.open && E.running && !E.keep) {
			long long hw = dev_hw();
			if (hw >= 0 && (unsigned long long)hw >= E.end + DONE_PAST && E.appl >= E.end + TAIL) {
				dev_reset();
				E.idle_at = pp_now_ms() + idle_ms();
			}
		}
		if (E.open && E.closing && !E.running) dev_close(why[0] ? why : "release");
		if (E.open && !E.running && !keep_open && E.idle_at && pp_now_ms() >= E.idle_at) dev_close("idle");
		if (E.open && !E.running && !E.idle_at) E.idle_at = pp_now_ms() + idle_ms();
		if (!E.open) E.idle_at = 0;

		/* Kept for the menu: opened ahead of any key, so the first key's sound finds the speaker up. */
		if (!E.open && keep_open && !rel && pp_now_ms() >= E.retry_at) {
			/* Decided and marked under the lock, so a release either comes first (no longer kept) or waits for the
			 * open to end (pp_uisound_release sees g_opening) and closes it in the next pass. */
			pthread_mutex_lock(&g_m);
			int go = want_open() && !g_rel;
			g_opening = go;
			pthread_mutex_unlock(&g_m);
			int rc = go ? dev_open("front") : 0;
			pthread_mutex_lock(&g_m);
			g_opening = 0;
			pthread_mutex_unlock(&g_m);
			E.retry_at = rc == 0 ? 0 : pp_now_ms() + (rc == -EBUSY ? RETRY_BUSY_MS : RETRY_ERR_MS);
			if (rc == 0 && E.keep) feed();
			/* Closed again at once (its stream could not be started or prepared): not opened again before
			 * RETRY_ERR_MS, so a device that fails so never opens and closes in a loop. */
			if (rc == 0 && !E.open && E.retry_at < pp_now_ms() + RETRY_ERR_MS)
				E.retry_at = pp_now_ms() + RETRY_ERR_MS;
		}

		pthread_mutex_lock(&g_m);
		g_busy = 0;
		if (rel && !E.open && g_rel_done != asked) {
			g_rel_done = asked;
			pthread_cond_broadcast(&g_done);
		}
		if (!E.open && g_rel_done != g_rel_asked && !g_rel) { /* closed by itself while a release was asked */
			g_rel_done = g_rel_asked;
			pthread_cond_broadcast(&g_done);
		}
		pthread_mutex_unlock(&g_m);
	}
	return NULL;
}

/* ---- the UI thread's side ---- */
/* Under g_m: the thread, started once (detached). 0 if it could not be. */
static int ensure_thread(void)
{
	if (g_thread) return 1;
	pthread_t t;
	pthread_attr_t a;
	pthread_attr_init(&a);
	pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
	pthread_attr_setstacksize(&a, 128 * 1024);
	if (pthread_create(&t, &a, uisound_main, NULL) == 0) g_thread = 1;
	pthread_attr_destroy(&a);
	return g_thread;
}

/* Host builds: nothing runs without the model of the PCM (other host tests see no thread and no line). */
static int engine_enabled(void)
{
#ifdef PP_HOST
	return getenv("PP_UISOUND_FAKE_PCM") != NULL;
#else
	return 1;
#endif
}

/* mode 1: the sounds asked for so far still play, then the device closes; 2: closed now, queued sounds dropped. */
static void ask_release(int mode, const char *why)
{
	if (g_rel < mode) g_rel = mode;
	g_rel_why = why;
	g_rel_asked++;
	if (mode == 2) g_qn = 0;
	pthread_cond_signal(&g_cv);
}

void pp_uisound_configure(int on, int volume)
{
	pthread_mutex_lock(&g_m);
	g_on = on;
	g_volume = volume;
	if (g_thread && (!on || volume <= 0)) ask_release(2, on ? "volume_0" : "off");
	else if (want_open() && engine_enabled() && ensure_thread()) pthread_cond_signal(&g_cv);
	pthread_mutex_unlock(&g_m);
}

void pp_uisound_front(int front)
{
	pthread_mutex_lock(&g_m);
	g_front = front;
	if (want_open() && engine_enabled() && ensure_thread()) pthread_cond_signal(&g_cv);
	pthread_mutex_unlock(&g_m);
}

int pp_uisound_kept(void)
{
	pthread_mutex_lock(&g_m);
	int kept = g_front;
	pthread_mutex_unlock(&g_m);
	return kept;
}

void pp_uisound_pcm(const char *spec)
{
	pthread_mutex_lock(&g_m);
	if (strcmp(spec ? spec : "", g_spec)) {
		snprintf(g_spec, sizeof g_spec, "%s", spec ? spec : "");
		g_spec_gen++;
		pthread_cond_signal(&g_cv);
	}
	pthread_mutex_unlock(&g_m);
}

static void play(enum pp_snd s, int warm)
{
	if ((unsigned)s >= PP_SND_COUNT || !engine_enabled()) return;
	pthread_mutex_lock(&g_m);
	if (!g_on || g_volume <= 0 || (warm && !g_is_open) || !ensure_thread()) {
		pthread_mutex_unlock(&g_m);
		return;
	}
	int queued = g_qn < QMAX;
	if (queued) {
		g_q[g_qn].s = s;
		g_q[g_qn].at = pp_now_ms();
		g_q[g_qn].warm = warm;
		g_qn++;
	}
	pthread_cond_signal(&g_cv);
	pthread_mutex_unlock(&g_m);
#ifdef PP_HOST
	/* Taken for the thread, which may not mix it: a release that cuts at once drops what it has not taken yet. */
	if (queued) fake_log("op=queue name=%s warm=%d", g_snd_names[s], warm);
#else
	(void)queued;
#endif
}

void pp_uisound_play(enum pp_snd s) { play(s, 0); }
void pp_uisound_play_warm(enum pp_snd s) { play(s, 1); }

void pp_uisound_release_begin(const char *why)
{
	pthread_mutex_lock(&g_m);
	g_front = 0;
	if (g_thread) ask_release(1, why);
	pthread_mutex_unlock(&g_m);
}

/* Waits under g_m for release number want, at most ms. 1 if it came. */
static int wait_release(unsigned want, int ms)
{
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	ts.tv_nsec += (long)ms * 1000000L;
	ts.tv_sec += ts.tv_nsec / 1000000000L;
	ts.tv_nsec %= 1000000000L;
	while ((int)(g_rel_done - want) < 0)
		if (pthread_cond_timedwait(&g_done, &g_m, &ts) != 0) return (int)(g_rel_done - want) >= 0;
	return 1;
}

void pp_uisound_release(const char *why, int grace_ms)
{
	pthread_mutex_lock(&g_m);
	g_front = 0;
	if (!strcmp(why, "sleep")) g_cold = 1; /* the codec powers its paths down in a system sleep */
	if (!g_thread || (!g_is_open && !g_opening && !g_rel && !g_qn && !g_busy && g_rel_done == g_rel_asked)) {
		pthread_mutex_unlock(&g_m);
		return;
	}
	uint64_t t0 = now_us();
	int done = 0;
	if (grace_ms > 0) {
		ask_release(1, why);
		done = wait_release(g_rel_asked, grace_ms);
	}
	if (!done) {
		ask_release(2, why);
		done = wait_release(g_rel_asked, RELEASE_WAIT_MS);
	}
	int open = g_is_open, timed_out = !done;
	pthread_mutex_unlock(&g_m);
	if (pp_diag_or_test() || timed_out)
		pp_log_event("uisound_release", "why=%s wait_us=%llu%s", why, (unsigned long long)(now_us() - t0),
		             timed_out ? (open ? " timeout=1 open=1" : " timeout=1") : "");
}

void pp_uisound_clip(int holds)
{
	pthread_mutex_lock(&g_m);
	if (holds != g_clip) {
		g_clip = holds;
		if (holds && g_thread) ask_release(1, "clip");
		else if (g_thread) pthread_cond_signal(&g_cv); /* kept for the menu: opened again */
	}
	pthread_mutex_unlock(&g_m);
}

int pp_uisound_closed(void)
{
	pthread_mutex_lock(&g_m);
	int closed = !g_is_open && !g_opening;
	pthread_mutex_unlock(&g_m);
	return closed;
}

int pp_uisound_speaker_warm(void)
{
	pthread_mutex_lock(&g_m);
	int warm = g_is_open || g_opening || g_busy || g_qn || (g_closed_at && pp_now_ms() - g_closed_at < WARM_AFTER_MS);
	pthread_mutex_unlock(&g_m);
	return warm;
}
