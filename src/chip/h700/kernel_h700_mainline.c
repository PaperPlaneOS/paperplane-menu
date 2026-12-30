/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: light, sound, CPU and wake alarm on an H700 handheld with the mainline kernel
 * (Makefile PLATFORM=h700), its GPU's modules, and its test mode (pp_hwtest=1). The RK3326's are in platform_linux.c
 * and kernel_rk3326_mainline.c, the 7.2 code both chips share in kernel_mainline.c.
 * The facts and their labels are in kernel_h700_mainline.h.
 * Built into the host tests too, with PP_SYSFS for /sys; the mixer and the tone only on the device
 * and in tests/h700_mainline_check.c. Nothing here runs before the first frame. */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#ifndef PP_HOST
#include <linux/input.h>
#include <linux/joystick.h>
#include <sound/asound.h>
#endif

#include "condclock.h"
#include "hdmi.h"
#include "platform.h"
#include "chip.h"
#include "../a133p/kernel_a133p_mainline.h" /* the A133P's sound, which this code runs too */
#include "kernel_h700_mainline.h" /* this chip's own facts (chip.h: its sources only) */

/* ---- test mode ---- */

int pp_hwtest;
static uint64_t g_first_frame_ms;

int pp_hwtest_parse(const char *line) { return pp_cmdline_is_1(line, "pp_hwtest="); }

/* After the first frame, before any thread starts: one read of /proc/cmdline, in memory, for both
 * words (pp_testlog: testlog.h, which reads it). */
void pp_hwtest_init(uint64_t first_frame_ms)
{
	g_first_frame_ms = first_frame_ms;
	const char *line = pp_testlog_read();
#ifdef PP_HOST
	(void)line;
	const char *v = getenv("pp_hwtest"); /* platform_host.c's pp_cmdline_word: the environment */
	pp_hwtest = v && !strcmp(v, "1");
#else
	pp_hwtest = pp_hwtest_parse(line);
#endif
	if (pp_hwtest) pp_log_event("hwtest", "on=1");
	pp_testlog_note();
}

uint64_t pp_h700_first_frame_ms(void) { return g_first_frame_ms; }

/* ---- light: the backlight class ---- */

static void bl_path(char *out, size_t len, const char *name)
{
	snprintf(out, len, "%s/" PP_BACKLIGHT "/%s", pp_env("PP_SYSFS", "/sys"), name);
}

static long bl_read(const char *name)
{
	char path[300], buf[32];
	bl_path(path, sizeof path, name);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	ssize_t n = read(fd, buf, sizeof buf - 1);
	close(fd);
	if (n <= 0) return -1;
	buf[n] = 0;
	char *end;
	long v = strtol(buf, &end, 10);
	return end == buf ? -1 : v;
}

static int bl_write(const char *name, long value)
{
	char path[300], buf[32];
	bl_path(path, sizeof path, name);
	int fd = open(path, O_WRONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	int n = snprintf(buf, sizeof buf, "%ld\n", value);
	ssize_t got = write(fd, buf, (size_t)n);
	int err = errno;
	close(fd);
	if (got < 0) pp_log("light: %s %ld: %s", name, value, strerror(err));
	return got < 0 ? -1 : 0;
}

/* Level 1..10 of max_brightness, read each time (2499 on the RG SP), never 0. */
int pp_h700_brightness_set(int level)
{
	if (level < 1) level = 1;
	if (level > 10) level = 10;
	if (pp_hdmi_on_tv()) return 0; /* on the TV the panel's light stays off (hdmi.h) */
	long max = bl_read("max_brightness");
	if (max <= 0) return -1;
	long v = max * level / 10;
	if (v < 1) v = 1;
	int rc = bl_write("brightness", v);
	if (pp_hwtest) pp_log_event("light_set", "level=%d raw=%ld", level, v);
	return rc;
}

int pp_h700_brightness_get(void)
{
	long max = bl_read("max_brightness"), cur = bl_read("brightness");
	if (max <= 0 || cur < 0) return 5;
	int level = (int)((cur * 10 + max / 2) / max);
	return level < 1 ? 1 : level > 10 ? 10 : level;
}

/* bl_power: 0 on, 4 off (FB_BLANK_POWERDOWN); the level stays in brightness. */
int pp_h700_backlight_power(int on)
{
	if (pp_hdmi_backlight(on)) return 0; /* on the TV: its picture dark or lit instead (hdmi.h) */
	return bl_write("bl_power", on ? 0 : 4);
}

long pp_backlight_power_read(void) { return bl_read("bl_power"); }

/* ---- sound: five controls, and the test tone ---- */

static int g_volume_level = -1;
static int g_muted; /* the mute switch is on (platform.h pp_mute_switch) */

/* 1.5 dB steps at the top, larger ones below 11 so that level 1 is quiet enough: -54 dB. */
int pp_h700_lineout_raw(int level)
{
	static const unsigned char raw[21] = { 0, 2, 2, 3, 6, 9, 12, 14, 16, 18, 20, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31 };
	return raw[level < 0 ? 0 : level > 20 ? 20 : level];
}

/* The H700's Line Out goes no lower than -43.5 dB: the DAC does the rest of levels 1 and 2. */
int pp_h700_dac_raw(int level)
{
	return level == 1 ? 54 : level == 2 ? 59 : 63;
}

/* 1.5 dB a level down from 0 dB, in the DAC's steps of 1.16 dB. */
int pp_a133p_dac_raw(int level)
{
	if (level <= 0) return 0;
	if (level > 20) level = 20;
	return 63 - ((20 - level) * 150 + 58) / 116;
}

#ifndef PP_HOST
/* The only controls the menu ever writes, by exact name, and how the kernel must describe each
 * for a write (kernel_h700_mainline.h): type, the top of the range. */
enum { C_LINE_SW, C_DAC_VOL, C_LINE_VOL, C_DAC_SW, C_SPK_SW, C_N };
static const struct want { const char *name; int type; long max; } g_want_h700[C_N] = {
	[C_LINE_SW] = { "Line Out Playback Switch", SNDRV_CTL_ELEM_TYPE_BOOLEAN, 1 },
	[C_DAC_VOL] = { "DAC Playback Volume", SNDRV_CTL_ELEM_TYPE_INTEGER, 63 },
	[C_LINE_VOL] = { "Line Out Playback Volume", SNDRV_CTL_ELEM_TYPE_INTEGER, 31 },
	[C_DAC_SW] = { "DAC Playback Switch", SNDRV_CTL_ELEM_TYPE_BOOLEAN, 1 },
	[C_SPK_SW] = { "Speaker Switch", SNDRV_CTL_ELEM_TYPE_BOOLEAN, 1 }, /* the headphone jack's (.h) */
};
/* The A133P's (kernel_a133p_mainline.h): the headphone stage in Line Out's place, the level on the DAC. */
static const struct want g_want_a133p[C_N] = {
	[C_LINE_SW] = { "Line Out Playback Switch", SNDRV_CTL_ELEM_TYPE_BOOLEAN, 1 },
	[C_DAC_VOL] = { "DAC Playback Volume", SNDRV_CTL_ELEM_TYPE_INTEGER, 63 },
	[C_LINE_VOL] = { "Headphone Playback Volume", SNDRV_CTL_ELEM_TYPE_INTEGER, 7 },
	[C_DAC_SW] = { "Headphone Switch", SNDRV_CTL_ELEM_TYPE_BOOLEAN, 1 },
	[C_SPK_SW] = { "Speaker Switch", SNDRV_CTL_ELEM_TYPE_BOOLEAN, 1 },
};
#define g_want (pp_on_a133p() ? g_want_a133p : g_want_h700)
static struct { unsigned numid, count; int type; long min, max; } g_ctl[C_N]; /* numid 0: not found */
static pthread_mutex_t g_snd_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_snd_ready;          /* pp_audio_setup has run: volume writes may go out */
static int g_written_level = -1; /* the level last written to Line Out; -1 before the first */

/* A name for a log line, inside single quotes: a quote becomes '?', so the line still splits. */
static const char *quoted(char *out, size_t len, const char *name)
{
	size_t i = 0;
	for (; name[i] && i + 1 < len; i++) out[i] = name[i] == '\'' ? '?' : name[i];
	out[i] = 0;
	return out;
}

static const char *type_word(int type)
{
	return type == SNDRV_CTL_ELEM_TYPE_INTEGER ? "int" : type == SNDRV_CTL_ELEM_TYPE_BOOLEAN ? "bool"
	     : type == SNDRV_CTL_ELEM_TYPE_ENUMERATED ? "enum" : "other";
}

/* One audio_control line, from the kernel's description and value of control id. when: NULL, or
 * a word for a field at the line's end (when=after_setup). */
static void log_control(int fd, const struct snd_ctl_elem_id *id, const char *when)
{
	struct snd_ctl_elem_info info;
	char qname[sizeof id->name];
	const char *wk = when ? " when=" : "", *wv = when ? when : "";
	memset(&info, 0, sizeof info);
	info.id = *id;
	quoted(qname, sizeof qname, (const char *)id->name);
	if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_INFO, &info) < 0) {
		pp_log_event("audio_control", "name='%s' error=%s%s%s", qname, strerror(errno), wk, wv);
		return;
	}
	long min = 0, max = 0;
	if (info.type == SNDRV_CTL_ELEM_TYPE_INTEGER) { min = info.value.integer.min; max = info.value.integer.max; }
	else if (info.type == SNDRV_CTL_ELEM_TYPE_BOOLEAN) max = 1;
	else if (info.type == SNDRV_CTL_ELEM_TYPE_ENUMERATED && info.value.enumerated.items) max = (long)info.value.enumerated.items - 1;
	for (int c = 0; c < C_N; c++) {
		if (strcmp((const char *)info.id.name, g_want[c].name)) continue;
		g_ctl[c].numid = info.id.numid;
		g_ctl[c].count = info.count;
		g_ctl[c].type = info.type;
		g_ctl[c].min = min;
		g_ctl[c].max = max;
	}
	char value[160] = "-", items[200] = "";
	struct snd_ctl_elem_value v;
	memset(&v, 0, sizeof v);
	v.id = info.id;
	if (info.type != SNDRV_CTL_ELEM_TYPE_INTEGER && info.type != SNDRV_CTL_ELEM_TYPE_BOOLEAN
	    && info.type != SNDRV_CTL_ELEM_TYPE_ENUMERATED) {
		/* not one of the three types: its value is not read */
	} else if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_READ, &v) == 0) {
		size_t used = 0;
		for (unsigned i = 0; i < info.count && i < 8 && used < sizeof value - 24; i++) {
			long x = info.type == SNDRV_CTL_ELEM_TYPE_ENUMERATED ? (long)v.value.enumerated.item[i] : v.value.integer.value[i];
			used += (size_t)snprintf(value + used, sizeof value - used, "%s%ld", i ? "," : "", x);
		}
	}
	if (info.type == SNDRV_CTL_ELEM_TYPE_ENUMERATED) {
		size_t used = 0;
		for (unsigned i = 0; i < info.value.enumerated.items && i < 16 && used < sizeof items - 1; i++) {
			struct snd_ctl_elem_info item = info;
			item.value.enumerated.item = i;
			if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_INFO, &item) < 0) break;
			char qitem[sizeof item.value.enumerated.name];
			quoted(qitem, sizeof qitem, item.value.enumerated.name);
			int n = snprintf(items + used, sizeof items - used, "%s%s", i ? "|" : "", qitem);
			if (n > 0) used += (size_t)n < sizeof items - used ? (size_t)n : sizeof items - used - 1;
		}
	}
	/* items last but for when: a line cut at log.c's 768 bytes loses item names (and when) only;
	 * the eight controls' lines are under 200 bytes. */
	pp_log_event("audio_control", "name='%s' type=%s count=%u min=%ld max=%ld value=%s items='%s'%s%s",
	             qname, type_word(info.type), info.count, min, max, value, items, wk, wv);
}

/* Every control, read only: the names in one line, then one audio_control each.
 * With when (test mode, after the set-up's writes): the audio_control lines only, each ending in
 * when=<when>. */
static void log_controls(int fd, const char *when)
{
	struct snd_ctl_card_info card;
	memset(&card, 0, sizeof card);
	if (ioctl(fd, SNDRV_CTL_IOCTL_CARD_INFO, &card) < 0) snprintf((char *)card.id, sizeof card.id, "?");
	static struct snd_ctl_elem_id ids[128];
	struct snd_ctl_elem_list list;
	memset(&list, 0, sizeof list);
	list.space = sizeof ids / sizeof ids[0];
	list.pids = ids;
	if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_LIST, &list) < 0) {
		pp_log_event("audio_controls", "card=%s error=%s%s%s", (char *)card.id, strerror(errno),
		             when ? " when=" : "", when ? when : "");
		return;
	}
	if (when) {
		for (unsigned i = 0; i < list.used; i++) log_control(fd, &ids[i], when);
		return;
	}
	/* Several lines if they do not fit in one (log.c's lines are 768 bytes). */
	char line[600];
	size_t used = 0;
	unsigned first = 0;
	for (unsigned i = 0; i <= list.used; i++) {
		const char *name = i < list.used ? (const char *)ids[i].name : NULL;
		if (used && (!name || used + strlen(name) + 3 >= sizeof line)) {
			pp_log_event("audio_controls", "card=%s count=%u from=%u names=%s", (char *)card.id, list.count, first, line);
			used = 0;
			first = i;
		}
		if (!name) break;
		int n = snprintf(line + used, sizeof line - used, "%s'%s'", used ? "," : "", name);
		if (n > 0) used += (size_t)n < sizeof line - used ? (size_t)n : sizeof line - used - 1;
	}
	if (!list.used) pp_log_event("audio_controls", "card=%s count=%u", (char *)card.id, list.count);
	for (unsigned i = 0; i < list.used; i++) log_control(fd, &ids[i], NULL);
}

/* Without pp_testlog: only what the writes need, as log_controls finds it, with nothing logged but a
 * failure: the list of names, then the kernel's description of the controls the menu writes (no
 * values read, no card name, nothing asked of the others). */
static void find_controls(int fd)
{
	static struct snd_ctl_elem_id ids[128];
	struct snd_ctl_elem_list list;
	memset(&list, 0, sizeof list);
	list.space = sizeof ids / sizeof ids[0];
	list.pids = ids;
	if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_LIST, &list) < 0) {
		pp_log_event("audio_controls", "error=%s", strerror(errno));
		return;
	}
	for (unsigned i = 0; i < list.used; i++) {
		for (int c = 0; c < C_N; c++) {
			if (strcmp((const char *)ids[i].name, g_want[c].name)) continue;
			struct snd_ctl_elem_info info;
			memset(&info, 0, sizeof info);
			info.id = ids[i];
			if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_INFO, &info) < 0) {
				char qname[sizeof ids[i].name];
				pp_log_event("audio_control", "name='%s' error=%s", quoted(qname, sizeof qname, (const char *)ids[i].name),
				             strerror(errno));
				break;
			}
			long min = 0, max = 0;
			if (info.type == SNDRV_CTL_ELEM_TYPE_INTEGER) { min = info.value.integer.min; max = info.value.integer.max; }
			else if (info.type == SNDRV_CTL_ELEM_TYPE_BOOLEAN) max = 1;
			else if (info.type == SNDRV_CTL_ELEM_TYPE_ENUMERATED && info.value.enumerated.items) max = (long)info.value.enumerated.items - 1;
			if (strcmp((const char *)info.id.name, g_want[c].name)) break; /* as log_control: by the kernel's own name */
			g_ctl[c].numid = info.id.numid;
			g_ctl[c].count = info.count;
			g_ctl[c].type = info.type;
			g_ctl[c].min = min;
			g_ctl[c].max = max;
			break;
		}
	}
}

/* Every value of control c to v, if the kernel describes it as expected. 0, or -errno. */
static int ctl_write(int fd, int c, long v)
{
	if (fd < 0) return -ENODEV;
	if (!g_ctl[c].numid) return -ENOENT;
	if (g_ctl[c].type != g_want[c].type || g_ctl[c].max != g_want[c].max || v < g_ctl[c].min || v > g_ctl[c].max
	    || !g_ctl[c].count || g_ctl[c].count > 128)
		return -EDOM; /* not the control the menu was written for: left alone */
	struct snd_ctl_elem_value val;
	memset(&val, 0, sizeof val);
	val.id.numid = g_ctl[c].numid;
	for (unsigned i = 0; i < g_ctl[c].count; i++) val.value.integer.value[i] = v;
	return ioctl(fd, SNDRV_CTL_IOCTL_ELEM_WRITE, &val) < 0 ? -errno : 0;
}

/* -- the test tone (pp_hwtest only): 0.3 s of 1 kHz, the menu's own samples, straight to the kernel's
 * PCM interface (no library). One thread, started at the first tone, plays one at a time; a
 * request while one plays is played after it, with the latest level.
 *
 * Its end: the drain stops the DMA only at a period interrupt with hw_ptr at or past appl_ptr, and
 * Linux 7.2's PCM core puts no silence in the ring by itself (silence_size 0), so a tone that ends
 * inside a period is followed by the ring's stale frames at full level.
 * So zeros are written after the tone, to
 * its last period's end and then one whole buffer more: the drain ends on a period boundary
 * (hw_ptr = appl_ptr = TONE_TOTAL), and every frame left in the ring is silence, so the few frames
 * the DMA may fetch past the drain's end are zeros too (one period of padding would leave the
 * tone's frames 12288..14399 in the ring's first half). Padding rather than the kernel's silence
 * fill (sw_params silence_size): what the DMA plays is then exactly what the menu wrote, the same
 * on any kernel, and the host check sees every sample. */
#define TONE_RATE 48000
#define TONE_FRAMES (TONE_RATE * 3 / 10)
#define TONE_RAMP 480 /* 10 ms in and out, no click */
#define TONE_PERIOD 1024
#define TONE_PERIODS 4
#define TONE_TOTAL (((TONE_FRAMES + TONE_PERIOD - 1) / TONE_PERIOD + TONE_PERIODS) * TONE_PERIOD)
static int16_t g_tone[TONE_TOTAL * 2]; /* the frames after TONE_FRAMES stay 0 */
static pthread_mutex_t g_tone_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_tone_cond = PTHREAD_COND_INITIALIZER;
static const char *g_tone_why; /* pending: "first" or "volume" */
static int g_tone_level, g_tone_thread;

/* 48 samples a period: sin(n x 7.5 degrees) by the recurrence s[n] = 2 cos(7.5) s[n-1] - s[n-2],
 * at a quarter of full scale (-12 dBFS). No libm. */
static void tone_make(void)
{
	double s[48];
	s[0] = 0.0;
	s[1] = 0.13052619222005157; /* sin 7.5 degrees */
	for (int n = 2; n < 48; n++) s[n] = 2.0 * 0.9914448613738104 * s[n - 1] - s[n - 2]; /* cos 7.5 degrees */
	for (int i = 0; i < TONE_FRAMES; i++) {
		double g = 1.0;
		if (i < TONE_RAMP) g = (double)i / TONE_RAMP;
		if (TONE_FRAMES - 1 - i < TONE_RAMP) g = (double)(TONE_FRAMES - 1 - i) / TONE_RAMP;
		int16_t x = (int16_t)(8192.0 * g * s[i % 48]);
		g_tone[2 * i] = g_tone[2 * i + 1] = x;
	}
}

static void hw_any(struct snd_pcm_hw_params *p)
{
	memset(p, 0, sizeof *p);
	for (int n = SNDRV_PCM_HW_PARAM_FIRST_MASK; n <= SNDRV_PCM_HW_PARAM_LAST_MASK; n++)
		memset(&p->masks[n - SNDRV_PCM_HW_PARAM_FIRST_MASK], 0xff, sizeof p->masks[0]);
	for (int n = SNDRV_PCM_HW_PARAM_FIRST_INTERVAL; n <= SNDRV_PCM_HW_PARAM_LAST_INTERVAL; n++)
		p->intervals[n - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL].max = ~0u;
	p->rmask = ~0u;
	p->info = ~0u;
}

static void hw_mask(struct snd_pcm_hw_params *p, int param, unsigned bit)
{
	struct snd_mask *m = &p->masks[param - SNDRV_PCM_HW_PARAM_FIRST_MASK];
	memset(m, 0, sizeof *m);
	m->bits[bit >> 5] = 1u << (bit & 31);
}

static void hw_value(struct snd_pcm_hw_params *p, int param, unsigned v)
{
	struct snd_interval *i = &p->intervals[param - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL];
	i->min = i->max = v;
	i->integer = 1;
}

/* The PCM's own figures for one tone (tone_pcm): the step it ended at, the hw and sw parameters
 * the kernel set (it writes them back on HW_PARAMS and SW_PARAMS), and its status then. */
struct tone_pcm {
	const char *step;      /* open, hw_params, prepare, write, drain: the step that failed; or end */
	int hw_ok, sw_rc, status_ok;
	unsigned rate, channels, format, period, buffer;
	unsigned long start_threshold, stop_threshold, avail_min;
	int state;
	unsigned long hw_ptr, appl_ptr, avail, written;
	long delay;
	unsigned write_calls;
};

static unsigned hw_got(const struct snd_pcm_hw_params *p, int param)
{
	const struct snd_interval *i = &p->intervals[param - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL];
	return i->min + (i->openmin ? 1 : 0);
}

static unsigned hw_got_mask(const struct snd_pcm_hw_params *p, int param)
{
	const struct snd_mask *m = &p->masks[param - SNDRV_PCM_HW_PARAM_FIRST_MASK];
	for (unsigned b = 0; b < 32 * (unsigned)(sizeof m->bits / sizeof m->bits[0]); b++)
		if (m->bits[b >> 5] & (1u << (b & 31))) return b;
	return ~0u;
}

/* Open, set up and prepare (the speaker's 700 ms, when it powers up), write, drain. Times in ms;
 * 0 or -errno of the step that failed; *f the PCM's figures at the end or at that step. S16_LE
 * and 48 kHz are among the codec's (sun4i-codec.c:713-742); 4 periods of 1024 frames, within the
 * DMA PCM's limits (soc-generic-dmaengine-pcm.c:123-129). */
static int tone_play(uint64_t *open_ms, uint64_t *prepare_ms, uint64_t *write_ms, struct tone_pcm *f)
{
	memset(f, 0, sizeof *f);
	f->step = "open";
	f->sw_rc = 1; /* not tried */
	uint64_t t0 = pp_now_ms();
	int fd = open(PP_SND_PCM, O_WRONLY | O_NONBLOCK | O_CLOEXEC); /* never waits for a busy device */
	if (fd < 0) return -errno;
	int rc = 0;
	/* The writes and the drain wait: PREPARE takes the file's flags (pcm_native.c:2033-2038). */
	fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) & ~O_NONBLOCK);
	struct snd_pcm_hw_params hp;
	hw_any(&hp);
	hw_mask(&hp, SNDRV_PCM_HW_PARAM_ACCESS, SNDRV_PCM_ACCESS_RW_INTERLEAVED);
	hw_mask(&hp, SNDRV_PCM_HW_PARAM_FORMAT, SNDRV_PCM_FORMAT_S16_LE);
	hw_mask(&hp, SNDRV_PCM_HW_PARAM_SUBFORMAT, SNDRV_PCM_SUBFORMAT_STD);
	hw_value(&hp, SNDRV_PCM_HW_PARAM_CHANNELS, 2);
	hw_value(&hp, SNDRV_PCM_HW_PARAM_RATE, TONE_RATE);
	hw_value(&hp, SNDRV_PCM_HW_PARAM_PERIOD_SIZE, TONE_PERIOD);
	hw_value(&hp, SNDRV_PCM_HW_PARAM_PERIODS, TONE_PERIODS);
	f->step = "hw_params";
	if (ioctl(fd, SNDRV_PCM_IOCTL_HW_PARAMS, &hp) < 0) rc = -errno;
	else {
		f->hw_ok = 1;
		f->rate = hw_got(&hp, SNDRV_PCM_HW_PARAM_RATE);
		f->channels = hw_got(&hp, SNDRV_PCM_HW_PARAM_CHANNELS);
		f->format = hw_got_mask(&hp, SNDRV_PCM_HW_PARAM_FORMAT);
		f->period = hw_got(&hp, SNDRV_PCM_HW_PARAM_PERIOD_SIZE);
		f->buffer = hw_got(&hp, SNDRV_PCM_HW_PARAM_BUFFER_SIZE);
		/* The kernel's own defaults after hw_params, set explicitly so the line can show them
		 * (pcm_native.c:868-875): wake at a period, start at the first frame, stop when the
		 * buffer runs dry. The kernel checks them and writes them back; if it refuses, its
		 * defaults stay and the tone goes on (sw_params_rc). */
		struct snd_pcm_sw_params sp;
		memset(&sp, 0, sizeof sp);
		sp.tstamp_mode = SNDRV_PCM_TSTAMP_NONE;
		sp.period_step = 1;
		sp.avail_min = f->period ? f->period : 1;
		sp.xfer_align = 1;
		sp.start_threshold = 1;
		sp.stop_threshold = f->buffer;
		f->sw_rc = ioctl(fd, SNDRV_PCM_IOCTL_SW_PARAMS, &sp) < 0 ? -errno : 0;
		if (!f->sw_rc) {
			f->start_threshold = sp.start_threshold;
			f->stop_threshold = sp.stop_threshold;
			f->avail_min = sp.avail_min;
		}
	}
	uint64_t t1 = pp_now_ms();
	if (!rc) {
		f->step = "prepare";
		if (ioctl(fd, SNDRV_PCM_IOCTL_PREPARE) < 0) rc = -errno;
	}
	uint64_t t2 = pp_now_ms();
	/* Start threshold 1: the first write starts the sound. The kernel hands back what it moved
	 * before a wait timed out, so a stalled stream's -EIO comes on a later call
	 * (pcm_lib.c:1949-2033, 2418). */
	if (!rc) f->step = "write";
	for (unsigned long done = 0; !rc && done < TONE_TOTAL;) {
		struct snd_xferi x;
		memset(&x, 0, sizeof x);
		x.buf = g_tone + 2 * done;
		x.frames = TONE_TOTAL - done;
		f->write_calls++;
		if (ioctl(fd, SNDRV_PCM_IOCTL_WRITEI_FRAMES, &x) < 0) rc = -errno;
		else if (x.result <= 0) rc = -EIO;
		else done += (unsigned long)x.result;
		f->written = done;
	}
	if (!rc) {
		f->step = "drain";
		if (ioctl(fd, SNDRV_PCM_IOCTL_DRAIN) < 0) rc = -errno;
	}
	uint64_t t3 = pp_now_ms();
	if (!rc) f->step = "end";
	struct snd_pcm_status st;
	memset(&st, 0, sizeof st);
	if (ioctl(fd, SNDRV_PCM_IOCTL_STATUS, &st) == 0) {
		f->status_ok = 1;
		f->state = (int)st.state;
		f->hw_ptr = st.hw_ptr;
		f->appl_ptr = st.appl_ptr;
		f->avail = st.avail;
		f->delay = st.delay;
	}
	close(fd);
	*open_ms = t1 - t0;
	*prepare_ms = t2 - t1;
	*write_ms = t3 - t2;
	return rc;
}

static const char *state_word(int s)
{
	static const char *const w[] = { "open", "setup", "prepared", "running", "xrun", "draining", "paused",
	                                 "suspended", "disconnected" };
	return s >= 0 && s < (int)(sizeof w / sizeof w[0]) ? w[s] : "other";
}

/* A number for tone_pcm, or "-" when it was not got. */
static const char *fig(char *out, size_t len, int ok, unsigned long v)
{
	if (ok) snprintf(out, len, "%lu", v);
	else snprintf(out, len, "-");
	return out;
}

static void tone_pcm_log(const char *why, int level, int rc, const struct tone_pcm *f)
{
	char hw[4][24], sw[3][24], ptr[3][24], delay[24], fmt[16], swrc[16];
	int h = f->hw_ok, s = f->sw_rc == 0, p = f->status_ok;
	if (f->sw_rc > 0) snprintf(swrc, sizeof swrc, "-");
	else snprintf(swrc, sizeof swrc, "%d", f->sw_rc);
	if (!h) snprintf(fmt, sizeof fmt, "-");
	else if (f->format == SNDRV_PCM_FORMAT_S16_LE) snprintf(fmt, sizeof fmt, "S16_LE");
	else if (f->format == SNDRV_PCM_FORMAT_S32_LE) snprintf(fmt, sizeof fmt, "S32_LE");
	else snprintf(fmt, sizeof fmt, "%u", f->format);
	if (p) snprintf(delay, sizeof delay, "%ld", f->delay);
	else snprintf(delay, sizeof delay, "-");
	pp_log_event("tone_pcm", "why=%s level=%d step=%s rc=%d state=%s hw_ptr=%s appl_ptr=%s avail=%s delay=%s "
	             "written=%lu write_calls=%u rate=%s channels=%s format=%s period=%s buffer=%s "
	             "start_threshold=%s stop_threshold=%s avail_min=%s sw_params_rc=%s",
	             why, level, f->step, rc, p ? state_word(f->state) : "-", fig(ptr[0], 24, p, f->hw_ptr),
	             fig(ptr[1], 24, p, f->appl_ptr), fig(ptr[2], 24, p, f->avail), delay, f->written, f->write_calls,
	             fig(hw[0], 24, h, f->rate), fig(hw[1], 24, h, f->channels), fmt, fig(hw[2], 24, h, f->period),
	             fig(hw[3], 24, h, f->buffer), fig(sw[0], 24, s, f->start_threshold),
	             fig(sw[1], 24, s, f->stop_threshold), fig(sw[2], 24, s, f->avail_min), swrc);
}

static void *tone_main(void *arg)
{
	(void)arg;
	sigset_t set; /* the main thread takes the signals; faults still reach the crash handler */
	sigfillset(&set);
	int sync_sigs[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT };
	for (size_t i = 0; i < sizeof sync_sigs / sizeof sync_sigs[0]; i++) sigdelset(&set, sync_sigs[i]);
	pthread_sigmask(SIG_BLOCK, &set, NULL);
	tone_make();
	for (;;) {
		pthread_mutex_lock(&g_tone_lock);
		while (!g_tone_why) pthread_cond_wait(&g_tone_cond, &g_tone_lock);
		const char *why = g_tone_why;
		int level = g_tone_level;
		g_tone_why = NULL;
		pthread_mutex_unlock(&g_tone_lock);
		uint64_t at = pp_now_ms(), open_ms = 0, prepare_ms = 0, write_ms = 0;
		struct tone_pcm f;
		int rc = tone_play(&open_ms, &prepare_ms, &write_ms, &f);
		pp_log_event("tone", "why=%s level=%d ms_after_first_frame=%llu open_ms=%llu prepare_ms=%llu write_ms=%llu rc=%d",
		             why, level, (unsigned long long)(at - g_first_frame_ms), (unsigned long long)open_ms,
		             (unsigned long long)prepare_ms, (unsigned long long)write_ms, rc);
		tone_pcm_log(why, level, rc, &f);
	}
	return NULL;
}

static void tone_request(const char *why, int level)
{
	pthread_mutex_lock(&g_tone_lock);
	if (!g_tone_thread) {
		pthread_t t;
		pthread_attr_t a;
		pthread_attr_init(&a);
		pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
		pthread_attr_setstacksize(&a, 64 * 1024);
		int err = pthread_create(&t, &a, tone_main, NULL);
		pthread_attr_destroy(&a);
		if (err) {
			pthread_mutex_unlock(&g_tone_lock);
			pp_log_event("tone", "why=%s level=%d ms_after_first_frame=%llu open_ms=0 prepare_ms=0 write_ms=0 rc=%d", why,
			             level, (unsigned long long)(pp_now_ms() - g_first_frame_ms), -err);
			return;
		}
		g_tone_thread = 1;
	}
	if (!g_tone_why) g_tone_why = why; /* a pending "first" stays first */
	g_tone_level = level;
	pthread_cond_signal(&g_tone_cond);
	pthread_mutex_unlock(&g_tone_lock);
}
#endif

/* -- the speaker while headphones are in (kernel_h700_mainline.h, the headphone jack). g_spk_lock
 * guards the state and is never held across a write, so the jack's reader never waits;
 * g_spk_write_lock puts the writes (the set-up's and the thread's) one after the other. */
static pthread_mutex_t g_spk_lock = PTHREAD_MUTEX_INITIALIZER, g_spk_write_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_spk_cond = PTHREAD_COND_INITIALIZER;
static int g_spk_jack = -1;   /* 1 headphones in, 0 out, -1 not known yet */
static int g_spk_away;        /* the sound goes elsewhere (pp_speaker_elsewhere): the speaker off, whatever the jack */
#define SPK_ON() (g_spk_jack != 1 && !g_spk_away)
static int g_spk_setup;       /* a set-up has run: the controls are known, writes may go out */
static int g_spk_start_due;   /* the set-up did not know the jack: its first state is the start's */
static const char *g_spk_why; /* a write the thread owes: "start", "jack" or an output's ("tv", "bluetooth": a literal) */
static int g_spk_thread;
static int g_spk_written = -1; /* the value last written with success; -1 before (g_spk_write_lock) */

/* Speaker Switch to on: through fd, the set-up's mixer (-2 when it did not open: -ENODEV, as the
 * set-up's other writes), or with -1 a file of its own. Host tests: a line in $PP_FAKE_MIXER
 * stands in for the control. 0, or -errno. */
static int spk_write(int fd, int on)
{
#ifdef PP_HOST
	(void)fd;
	const char *p = getenv("PP_FAKE_MIXER");
	FILE *f = p ? fopen(p, "a") : NULL;
	if (!f) return -ENODEV;
	fprintf(f, "Speaker Switch=%d\n", on);
	fclose(f);
	return 0;
#else
	const int gain = on ? PP_A133P_GAIN_SPEAKER : PP_A133P_GAIN_HEADPHONES;
	if (fd != -1) {
		if (pp_on_a133p()) ctl_write(fd, C_LINE_VOL, gain);
		return ctl_write(fd, C_SPK_SW, on);
	}
	int own = open(PP_SND_CTL, O_RDWR | O_CLOEXEC);
	if (own >= 0 && pp_on_a133p() && !on) ctl_write(own, C_LINE_VOL, gain); /* quieter before the ears have it */
	int rc = own < 0 ? -errno : ctl_write(own, C_SPK_SW, on);
	if (own >= 0 && pp_on_a133p() && on) ctl_write(own, C_LINE_VOL, gain);
	if (own >= 0) close(own);
	return rc;
#endif
}

/* One write from the jack's state now, and its line. With g_spk_write_lock held. */
static void spk_apply(int fd, const char *why)
{
	pthread_mutex_lock(&g_spk_lock);
	int on = SPK_ON();
	pthread_mutex_unlock(&g_spk_lock);
	uint64_t t0 = pp_now_ms();
	int rc = spk_write(fd, on);
	if (!rc) g_spk_written = on;
	if (pp_testlog || rc || strcmp(why, "start")) /* a change by the jack, or a failure, always */
		pp_log_event("speaker_switch", "on=%d why=%s rc=%d ms=%llu", on, why, rc, (unsigned long long)(pp_now_ms() - t0));
}

static void *spk_main(void *arg)
{
	(void)arg;
	sigset_t set; /* the main thread takes the signals; faults still reach the crash handler */
	sigfillset(&set);
	int sync_sigs[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT };
	for (size_t i = 0; i < sizeof sync_sigs / sizeof sync_sigs[0]; i++) sigdelset(&set, sync_sigs[i]);
	pthread_sigmask(SIG_BLOCK, &set, NULL);
	for (;;) {
		pthread_mutex_lock(&g_spk_lock);
		while (!g_spk_why) pthread_cond_wait(&g_spk_cond, &g_spk_lock);
		pthread_mutex_unlock(&g_spk_lock);
		/* The request is taken only with the write lock held: until then a set-up that finds the
		 * lock free adds to the pending request (spk_request keeps it), not a second write after it. */
		pthread_mutex_lock(&g_spk_write_lock);
		pthread_mutex_lock(&g_spk_lock);
		const char *why = g_spk_why;
		g_spk_why = NULL;
		pthread_mutex_unlock(&g_spk_lock);
		if (why) spk_apply(-1, why); /* the latest state: changes while it ran are written next */
		pthread_mutex_unlock(&g_spk_write_lock);
	}
	return NULL;
}

/* With g_spk_lock held: a write for the thread, which is started the first time. */
static void spk_request(const char *why)
{
	if (!g_spk_thread) {
		pthread_t t;
		pthread_attr_t a;
		pthread_attr_init(&a);
		pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
		pthread_attr_setstacksize(&a, 64 * 1024);
		int err = pthread_create(&t, &a, spk_main, NULL);
		pthread_attr_destroy(&a);
		if (err) {
			pp_log_event("speaker_switch", "on=%d why=%s rc=%d ms=0", SPK_ON(), why, -err);
			return;
		}
		g_spk_thread = 1;
	}
	if (!g_spk_why) g_spk_why = why; /* a pending "start" stays the start's */
	pthread_cond_signal(&g_spk_cond);
}

void pp_h700_jack_changed(int headphones)
{
	pthread_mutex_lock(&g_spk_lock);
	int was = g_spk_jack;
	g_spk_jack = headphones != 0;
	if (g_spk_setup && g_spk_jack != was) {
		spk_request(g_spk_start_due ? "start" : "jack");
		g_spk_start_due = 0;
	}
	pthread_mutex_unlock(&g_spk_lock);
}

/* The sound elsewhere (1: the TV, a Bluetooth audio device) or back on the device (0), main.c's switch: Speaker Switch
 * off while another card plays, so the codec stays idle (on the TV its clock is the audio hub's, CLK_AUDIO_CODEC_1X: a
 * 44.1 kHz TV stream runs at 48 kHz with the speaker at 48 kHz; with Bluetooth nothing plays on the
 * codec), then the jack's state again. why: the output that came or went ("tv", "bluetooth"), the write's log reason.
 * Through the thread, as a jack change: nothing here waits for the speaker's power-up. */
void pp_speaker_elsewhere(int elsewhere, const char *why)
{
	pthread_mutex_lock(&g_spk_lock);
	int was = g_spk_away;
	g_spk_away = elsewhere != 0;
	if (g_spk_setup && g_spk_jack >= 0 && g_spk_away != was) spk_request(why);
	pthread_mutex_unlock(&g_spk_lock);
}

/* pp_audio_setup's part, after its other writes (fd: its open mixer, or -1). The first set-up, and
 * any later one (a wake) whose value the speaker already has, writes in place: no change in DAPM,
 * so it returns at once. A wake after headphones went in or out while asleep hands the write to the
 * thread instead, as would a write the thread is making now, so neither the menu nor a game's loop
 * waits for the speaker's power-up (700 ms, with a game's stream running). */
static void spk_setup(int fd)
{
	int busy = pthread_mutex_trylock(&g_spk_write_lock) != 0; /* the thread writes the latest state */
	pthread_mutex_lock(&g_spk_lock);
	g_spk_setup = 1;
	int known = g_spk_jack >= 0, on = SPK_ON();
	if (!known) g_spk_start_due = 1; /* written when the jack's first state comes */
	int in_place = known && !busy && (g_spk_written < 0 || on == g_spk_written);
	if (known && !in_place && !busy) spk_request("start");
	pthread_mutex_unlock(&g_spk_lock);
	if (in_place) spk_apply(fd, "start");
	if (!busy) pthread_mutex_unlock(&g_spk_write_lock);
}

/* After the first frame (worker.c hardware_setup), and again after every wake: the controls
 * logged once, before any write; then Line Out's switch on, the DAC at the level's volume, and the DAC into the
 * mixers (DAC Playback Switch) last, so the path is complete only once the levels are set; then
 * Speaker Switch from the headphone jack. No stream is open here, so DAPM powers nothing
 * (kernel_h700_mainline.h); the level and any sound come after. Test mode: the controls once more
 * after the first set-up. Never blocks for long, never fails the menu. */
int pp_h700_audio_setup(void)
{
#ifndef PP_HOST
	static int logged, logged_after;
	pthread_mutex_lock(&g_snd_lock);
	int fd = open(PP_SND_CTL, O_RDWR | O_CLOEXEC);
	int err = errno;
	if (!logged) {
		logged = 1;
		if (fd < 0) pp_log_event("audio_controls", "error=%s", strerror(err));
		else if (pp_testlog) log_controls(fd, NULL);
		else find_controls(fd);
	}
	const int a133p = pp_on_a133p();
	int sw = ctl_write(fd, C_LINE_SW, !a133p);
	int dac = a133p ? 0 /* its level, below */ : ctl_write(fd, C_DAC_VOL, pp_h700_dac_raw(__atomic_load_n(&g_volume_level, __ATOMIC_RELAXED)));
	int route = ctl_write(fd, C_DAC_SW, 1);
	if (pp_testlog || sw || dac || route) /* a failure always */
		pp_log_event("audio_setup", "line_out_switch_rc=%d dac_volume_rc=%d dac_switch_rc=%d", sw, dac, route);
	spk_setup(fd < 0 ? -2 : fd); /* -2: no mixer, ctl_write's -ENODEV, not another open */
	if (pp_hwtest && !logged_after && fd >= 0) {
		logged_after = 1;
		log_controls(fd, "after_setup");
	}
	if (fd >= 0) close(fd);
	g_snd_ready = 1;
	pthread_mutex_unlock(&g_snd_lock);
#else
	pp_log("host h700_audio_setup"); /* host tests: where it comes in a wake's order */
	spk_setup(-1);
#endif
	return 0;
}

/* Kept, and written to Line Out and the DAC once pp_audio_setup has run (before that, the worker writes it
 * right after the setup). volume_set lines: every write in test mode, a failed one always. */
int pp_h700_volume_set(int level)
{
	if (level < 0) level = 0;
	if (level > 20) level = 20;
	__atomic_store_n(&g_volume_level, level, __ATOMIC_RELAXED);
#ifndef PP_HOST
	pthread_mutex_lock(&g_snd_lock);
	if (g_snd_ready) {
		const int a133p = pp_on_a133p(), heard = __atomic_load_n(&g_muted, __ATOMIC_RELAXED) ? 0 : level;
		int raw = a133p ? pp_a133p_dac_raw(heard) : pp_h700_lineout_raw(heard), dac = a133p ? raw : pp_h700_dac_raw(heard);
		int fd = open(PP_SND_CTL, O_RDWR | O_CLOEXEC);
		int rc = fd < 0 ? -errno : a133p ? 0 : ctl_write(fd, C_LINE_VOL, raw);
		int dac_rc = fd < 0 ? rc : ctl_write(fd, C_DAC_VOL, dac);
		if (fd >= 0) close(fd);
		if (pp_hwtest || rc || dac_rc)
			pp_log_event("volume_set", "level=%d raw=%d rc=%d dac=%d dac_rc=%d", level, raw, rc, dac, dac_rc);
		const char *why = g_written_level < 0 ? "first" : level != g_written_level ? "volume" : NULL;
		g_written_level = level;
		if (pp_hwtest && why) tone_request(why, level);
	}
	pthread_mutex_unlock(&g_snd_lock);
#endif
	return 0;
}

void pp_h700_mute_switch(int on)
{
	__atomic_store_n(&g_muted, on != 0, __ATOMIC_RELAXED);
	const int level = __atomic_load_n(&g_volume_level, __ATOMIC_RELAXED);
	if (level >= 0) pp_h700_volume_set(level); /* before the first: the worker's own write has it */
}

void pp_h700_audio_ensure(const char *why)
{
	pp_log_event("audio_check", "why=%s level=%d", why, __atomic_load_n(&g_volume_level, __ATOMIC_RELAXED));
}

/* ---- the GPU's modules, on the GPU's thread (kernel_mainline.h) ---- */

int pp_h700_gpu_load(void)
{
	if (pp_hwtest) pp_h700_js0_log();
	char out[200] = "";
	uint64_t t0 = pp_now_ms();
	const char *module = pp_chip->gpu_module ? pp_chip->gpu_module : "panfrost";
	int rc = pp_module_load(module, out, sizeof out);
	if (pp_testlog || rc) /* a test boot's line, or a failure's (as the RK3326's module_set) */
		pp_log_event("gpu_module", "name=%s rc=%d ms=%llu%s%s%s", module, rc, (unsigned long long)(pp_now_ms() - t0),
		             out[0] ? " out='" : "", out, out[0] ? "'" : "");
	return rc;
}

void pp_h700_gpu_after(void) { }

/* The TV's sound (hdmi.h): BusyBox's modprobe as for the GPU; on the host $PP_HDMI_MODPROBE, none: -ENOSYS. */
int pp_modprobe(const char *module, char *out, size_t len)
{
	return pp_modprobe_with("PP_HDMI_MODPROBE", -ENOSYS, module, out, len);
}

/* ---- the GPU's clock in a game, test boots (kernel_h700_mainline.h) ---- */

static void gpu_devfreq_path(char *out, size_t len, const char *name)
{
	snprintf(out, len, "%s/" PP_GPU_DEVFREQ "/%s", pp_env("PP_SYSFS", "/sys"), name);
}

/* The number at the start of a sysfs file, or -1. */
static long gpu_read_long(const char *path, char *buf, size_t len)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	ssize_t got = read(fd, buf, len - 1);
	close(fd);
	if (got <= 0) return -1;
	buf[got] = 0;
	char *end;
	long v = strtol(buf, &end, 10);
	return end == buf ? -1 : v;
}

/* devfreq's trans_stat (drivers/devfreq/devfreq.c trans_stat_show): one row per step, "*" or " ", the
 * rate in Hz, ":", one count per step, then the time at that step in ms; then "Total transition : <n>".
 * Written as "<MHz>:<ms>,..." into out; *trans gets the total, or -1. */
static void gpu_time_in_state(char *out, size_t len, long *trans)
{
	static char t[4096];
	char path[300];
	size_t k = 0;
	out[0] = 0;
	*trans = -1;
	gpu_devfreq_path(path, sizeof path, "trans_stat");
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return;
	ssize_t got = read(fd, t, sizeof t - 1);
	close(fd);
	if (got <= 0) return;
	t[got] = 0;
	for (char *line = t, *next; line && *line; line = next) {
		next = strchr(line, '\n');
		if (next) *next++ = 0;
		if (!strncmp(line, "Total transition :", 18)) {
			*trans = strtol(line + 18, NULL, 10);
			continue;
		}
		char *end;
		unsigned long hz = strtoul(line + 1, &end, 10);
		if (end == line + 1 || *end != ':') continue;
		char *ms = end + strlen(end); /* the row's last number */
		while (ms > end && ms[-1] >= '0' && ms[-1] <= '9') ms--;
		if (!*ms || k >= len) continue;
		k += (size_t)snprintf(out + k, len - k, "%s%lu:%s", k ? "," : "", hz / 1000000, ms);
	}
}

void pp_h700_gpu_game_log(const char *at)
{
	if (!pp_testlog || !strcmp(at, "handover")) return;
	int in_game = !strcmp(at, "launch");
	char path[300], gov[32], buf[32], states[512];
	gpu_devfreq_path(path, sizeof path, "governor");
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return; /* no GPU table in the device tree: no devfreq device */
	ssize_t got = read(fd, gov, sizeof gov - 1);
	close(fd);
	gov[got > 0 ? got : 0] = 0;
	gov[strcspn(gov, "\n")] = 0;
	gpu_devfreq_path(path, sizeof path, "cur_freq");
	long freq = gpu_read_long(path, buf, sizeof buf);
	/* The GPU's thermal zone (type gpu-thermal, sun50i-h616.dtsi), millidegrees C, or -1. */
	long temp = -1;
	for (int i = 0; i < 8 && temp < 0; i++) {
		snprintf(path, sizeof path, "%s/class/thermal/thermal_zone%d/type", pp_env("PP_SYSFS", "/sys"), i);
		int tf = open(path, O_RDONLY | O_CLOEXEC);
		if (tf < 0) continue;
		got = read(tf, buf, sizeof buf - 1);
		close(tf);
		if (got <= 0 || strncmp(buf, "gpu-thermal\n", 12)) continue;
		snprintf(path, sizeof path, "%s/class/thermal/thermal_zone%d/temp", pp_env("PP_SYSFS", "/sys"), i);
		temp = gpu_read_long(path, buf, sizeof buf);
	}
	long trans;
	gpu_time_in_state(states, sizeof states, &trans);
	pp_log_event("gpu_clock", "game=%d governor=%s cur_freq=%ld gpu_temp=%ld time_ms=%s trans=%ld", in_game,
	             gov[0] ? gov : "-", freq, temp, states[0] ? states : "-", trans);
}

/* The governor a heavy system's game changed, to put back at its exit; empty when nothing was changed
 * (kernel_h700_mainline.h). */
static char g_gpu_gov_was[32];

/* Writes text into the GPU's devfreq file name (no O_CREAT: no device, no file). 0 or -errno. */
static int gpu_devfreq_write(const char *name, const char *text)
{
	char path[300];
	gpu_devfreq_path(path, sizeof path, name);
	int fd = open(path, O_WRONLY | O_TRUNC | O_CLOEXEC);
	if (fd < 0) return -errno;
	size_t n = strlen(text);
	int rc = write(fd, text, n) == (ssize_t)n ? 0 : -errno;
	close(fd);
	return rc;
}

void pp_h700_gpu_game_top(int on)
{
	char path[300], gov[32], line[40];
	if (!on) {
		if (!g_gpu_gov_was[0]) return;
		snprintf(line, sizeof line, "%s\n", g_gpu_gov_was);
		int rc = gpu_devfreq_write("governor", line);
		if (pp_testlog) pp_log_event("gpu_top", "on=0 governor=%s rc=%d", g_gpu_gov_was, rc);
		g_gpu_gov_was[0] = 0;
		return;
	}
	if (g_gpu_gov_was[0]) return;
	gpu_devfreq_path(path, sizeof path, "governor");
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return; /* no GPU table in the device tree: no devfreq device */
	ssize_t got = read(fd, gov, sizeof gov - 1);
	close(fd);
	gov[got > 0 ? got : 0] = 0;
	gov[strcspn(gov, "\n")] = 0;
	if (!gov[0] || !strcmp(gov, "performance")) return;
	int rc = gpu_devfreq_write("governor", "performance\n");
	if (pp_testlog) pp_log_event("gpu_top", "on=1 was=%s rc=%d", gov, rc);
	if (rc == 0) snprintf(g_gpu_gov_was, sizeof g_gpu_gov_was, "%s", gov);
}

/* ---- js0 in test mode (kernel_h700_mainline.h) ---- */

void pp_h700_js0_log(void)
{
#ifndef PP_HOST
	int fd = open("/dev/input/js0", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0) { pp_log_event("js0", "error=%s", strerror(errno)); return; }
	char name[128] = "", qname[128];
	unsigned char axes = 0, buttons = 0;
	static uint16_t btn[KEY_MAX - BTN_MISC + 1];
	static uint8_t ax[ABS_CNT];
	memset(btn, 0, sizeof btn);
	memset(ax, 0, sizeof ax);
	int r_name = ioctl(fd, JSIOCGNAME(sizeof name - 1), name);
	int r_axes = ioctl(fd, JSIOCGAXES, &axes);
	int r_btns = ioctl(fd, JSIOCGBUTTONS, &buttons);
	int r_bmap = ioctl(fd, JSIOCGBTNMAP, btn);
	int r_amap = ioctl(fd, JSIOCGAXMAP, ax);
	close(fd);
	name[sizeof name - 1] = 0;
	char bmap[400] = "", amap[200] = "";
	size_t used = 0;
	for (unsigned i = 0; r_bmap >= 0 && r_btns >= 0 && i < buttons && used + 8 < sizeof bmap; i++)
		used += (size_t)snprintf(bmap + used, sizeof bmap - used, "%s%u", i ? "," : "", btn[i]);
	used = 0;
	for (unsigned i = 0; r_amap >= 0 && r_axes >= 0 && i < axes && used + 6 < sizeof amap; i++)
		used += (size_t)snprintf(amap + used, sizeof amap - used, "%s%u", i ? "," : "", ax[i]);
	pp_log_event("js0", "name='%s' axes=%d buttons=%d btnmap=%s axmap=%s", r_name < 0 ? "?" : quoted(qname, sizeof qname, name),
	             r_axes < 0 ? -1 : axes, r_btns < 0 ? -1 : buttons, r_bmap < 0 ? "-" : bmap, r_amap < 0 ? "-" : amap);
#endif
}

/* ---- CPU and wake alarm ---- */

/* Left to the kernel: nothing written. */
void pp_h700_performance_on(void) { }

/* rtc0: no alarm, it cannot wake the unit; Power off delay uses rtc1 (kernel_h700_mainline.h). */
int pp_h700_rtc_wakealarm(long long at) { return at ? -1 : 0; }
