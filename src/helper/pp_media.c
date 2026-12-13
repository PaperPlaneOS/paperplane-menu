/* SPDX-License-Identifier: GPL-3.0-or-later */
/* pp-media: box art and preview clips for the PaperPlane menu.
 *
 * A separate process, so that a damaged file can only end this one, and so that the menu's
 * own binary and its first frame stay as they were. Started by the menu the first time
 * something needs decoding; killed before a game and before sleep. The protocol is in
 * media_proto.h. Decoding is ffmpeg's (LGPL, decode only, built by scripts/build_media.sh);
 * sound is tinyalsa's (BSD-3-Clause) straight to the card's PCM, which only RetroArch
 * otherwise uses, and which this process gives back by exiting.
 *
 * Covers for the menu's cover cache ("C", ppc.h) are made on a thread of their own at the lowest priority, written
 * straight to the card by this process, LZ4 HC compressed (third_party/lz4, BSD-2-Clause).
 *
 * Also runs from the command line for tests and measurements:
 *   pp-media --art FILE W H [OUT.raw]       decode one picture, print size and time
 *   pp-media --bench FILE W H [SECONDS]     decode and scale a clip as fast as it goes
 *   pp-media --cover [--alpha] [--radius N] SRC W H FIT ANCHOR DST [MASK]
 *                                           write one cover as "C" does, print the result, size and time */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <sys/klog.h>
#include <sound/asound.h>
#endif

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/imgutils.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>

#ifdef PP_MEDIA_TINYALSA
#include <tinyalsa/pcm.h>
/* tinyalsa's pcm_close() frees a plugin node, which only exists with TINYALSA_USES_PLUGINS
 * (dlopen). Built without plugins it is always NULL, so this is never reached. */
struct snd_node;
void snd_utils_close_dev_node(struct snd_node *node);
void snd_utils_close_dev_node(struct snd_node *node) { (void)node; }
#endif

#include "lz4hc.h"
#include "../features/media_proto.h"
#include "../features/ppc.h"
#include "../core/version.h"

#define ART_QUEUE_MAX 16
#define ART_FILE_MAX (16 * 1024 * 1024)
#define ART_PIXELS_MAX (4096 * 4096)
#define VQ_MAX 96          /* compressed video packets read ahead */
#define AQ_MAX 192         /* compressed sound packets read ahead */
#define AUDIO_RATE 44100   /* as the menu's dmix, which played clean on this device */
#define RING_FRAMES 44100  /* one second of decoded sound */
#define LATE_DROP_FRAMES 3 /* a frame this many frame times late is dropped */

static uint64_t now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static uint64_t now_us(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

/* Lines to the menu, from any thread: one at a time, so lines never mix. */
static pthread_mutex_t g_say_lock = PTHREAD_MUTEX_INITIALIZER;
static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...)
{
	char line[MEDIA_LINE_MAX];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(line, sizeof line - 1, fmt, ap);
	va_end(ap);
	if (n < 0) return;
	if (n > (int)sizeof line - 2) n = (int)sizeof line - 2;
	for (int i = 0; i < n; i++) if (line[i] == '\n' || line[i] == '\t') line[i] = ' ';
	line[n++] = '\n';
	const char *p = line;
	pthread_mutex_lock(&g_say_lock);
	while (n > 0) {
		ssize_t w = write(1, p, (size_t)n);
		if (w < 0 && errno == EINTR) continue;
		if (w <= 0) _exit(0); /* the menu has gone */
		p += w;
		n -= (int)w;
	}
	pthread_mutex_unlock(&g_say_lock);
}

/* One sound path on every device, shaped by the RG SP's codec, which waits in a PCM's prepare when its speaker powers
 * up (700 ms upstream, 50 ms with PaperPlane's kernel patch 2010: Linux 7.2 sun4i-codec.c), plays what
 * is left in its ring after the last write, and has hard edges where a stream stops. So the PCM is
 * opened and prepared on the sound thread, never on the picture's; the menu may ask for it ahead of a clip ("P", during
 * the 0.8 s wait before a clip, only with the device's fact PP_CAP_SPEAKER_WARMUP); a stop fades out and never waits, a
 * (re)start and a loop's seam fade in, the kernel fills played regions with silence, and a stream about to run dry
 * ramps to 0 first. The host tests' fake PCM models that codec; it and PP_MEDIA_TEST_AUDIO_GAP are inactive without
 * their environment, which no device sets.
 *
 * Test-boot lines, only with PP_MEDIA_TESTLOG=1 (the menu passes it with pp_testlog=1; without it neither the lines nor
 * the reads made for them): audio_mixer, audio_first_write, audio_start, audio_probe, audio_not_playing,
 * audio_kernel_status, audio_kernel_hw_params, audio_kernel_log, audio_warm, cover_thread and cover_job. Every boot:
 * audio_open, audio_stats, audio_write_error, audio_recover, audio_off, cover_fail, cover_no_room and the video_ and
 * media_ lines. */
static int g_testlog;
#define TSAY(...) do { if (g_testlog) say(__VA_ARGS__); } while (0)

/* ffmpeg's own errors into the menu's log, at most FFLOG_PER_CLIP between two clips. Any
 * thread: say() takes a lock. Only in --serve. */
#define FFLOG_PER_CLIP 8
static int g_fflog_left = FFLOG_PER_CLIP;
static void fflog(void *avcl, int level, const char *fmt, va_list vl)
{
	if (level > av_log_get_level()) return;
	if (__atomic_sub_fetch(&g_fflog_left, 1, __ATOMIC_RELAXED) < 0) return;
	char line[400];
	int prefix = 1;
	va_list copy;
	va_copy(copy, vl);
	av_log_format_line2(avcl, level, fmt, copy, line, sizeof line, &prefix);
	va_end(copy);
	say("l ffmpeg_log level=%d %s", level, line);
}

static const char *errtext(int err)
{
	static char buf[128];
	av_strerror(err, buf, sizeof buf);
	return buf;
}

/* Scaled to fit w x h with the aspect kept, at least 1 x 1. */
static void fit_inside(int sw, int sh, int maxw, int maxh, int *ow, int *oh)
{
	if (sw <= 0 || sh <= 0 || maxw <= 0 || maxh <= 0) { *ow = *oh = 1; return; }
	long long a = (long long)maxw * sh, b = (long long)maxh * sw;
	if (a <= b) { /* width decides */
		*ow = maxw;
		*oh = (int)(((long long)sh * maxw + sw / 2) / sw);
	} else {
		*oh = maxh;
		*ow = (int)(((long long)sw * maxh + sh / 2) / sh);
	}
	if (*ow < 1) *ow = 1;
	if (*oh < 1) *oh = 1;
	if (*ow > maxw) *ow = maxw;
	if (*oh > maxh) *oh = maxh;
}

/* As fit_inside, at most a slot's frame. */
static void fit(int sw, int sh, int maxw, int maxh, int *ow, int *oh)
{
	if (maxw > MEDIA_FRAME_MAX_W) maxw = MEDIA_FRAME_MAX_W;
	if (maxh > MEDIA_FRAME_MAX_H) maxh = MEDIA_FRAME_MAX_H;
	fit_inside(sw, sh, maxw, maxh, ow, oh);
}

/* ---- pictures ---- */

/* PNG or JPEG by their first bytes; the extension is not trusted. */
static enum AVCodecID picture_codec(const uint8_t *b, size_t n)
{
	if (n >= 8 && !memcmp(b, "\x89PNG\r\n\x1a\n", 8)) return AV_CODEC_ID_PNG;
	if (n >= 3 && b[0] == 0xFF && b[1] == 0xD8 && b[2] == 0xFF) return AV_CODEC_ID_MJPEG;
	return AV_CODEC_ID_NONE;
}

/* The whole file, with AV_INPUT_BUFFER_PADDING_SIZE zero bytes after it, or NULL with why set. st, if not NULL, gets
 * the file's fstat (st_mode 0 when the file could not be opened). */
static uint8_t *read_file(const char *path, size_t *len, struct stat *st_out, char *why, size_t whylen)
{
	if (st_out) memset(st_out, 0, sizeof *st_out);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) { snprintf(why, whylen, "%s", errno == ENOENT ? "missing" : "cannot_open"); return NULL; }
	struct stat st;
	if (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode)) { close(fd); snprintf(why, whylen, "not_a_file"); return NULL; }
	if (st_out) *st_out = st;
	if (st.st_size <= 0 || st.st_size > ART_FILE_MAX) { close(fd); snprintf(why, whylen, "size_%lld", (long long)st.st_size); return NULL; }
	uint8_t *buf = av_mallocz((size_t)st.st_size + AV_INPUT_BUFFER_PADDING_SIZE);
	if (!buf) { close(fd); snprintf(why, whylen, "no_memory"); return NULL; }
	size_t got = 0;
	while (got < (size_t)st.st_size) {
		ssize_t r = read(fd, buf + got, (size_t)st.st_size - got);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) break;
		got += (size_t)r;
	}
	close(fd);
	if (got != (size_t)st.st_size) { av_free(buf); snprintf(why, whylen, "short_read"); return NULL; }
	*len = got;
	return buf;
}

/* Decodes the PNG or JPEG in buf (read_file's) into f, one thread, at most ART_PIXELS_MAX pixels. 0; -1, the picture
 * cannot be decoded (not PNG or JPEG, damaged, too large); -2, no memory. why says which. */
static int picture_decode(uint8_t *buf, size_t len, AVFrame *f, char *why, size_t whylen)
{
	int rc = -2;
	AVCodecContext *c = NULL;
	AVPacket *pkt = av_packet_alloc();
	enum AVCodecID id = picture_codec(buf, len);
	const AVCodec *codec = id == AV_CODEC_ID_NONE ? NULL : avcodec_find_decoder(id);
	if (!codec) { snprintf(why, whylen, "not_png_or_jpeg"); rc = -1; goto out; }
	if (!pkt || !(c = avcodec_alloc_context3(codec))) { snprintf(why, whylen, "no_memory"); goto out; }
	c->max_pixels = ART_PIXELS_MAX;
	c->thread_count = 1;
	if (avcodec_open2(c, codec, NULL) < 0) { snprintf(why, whylen, "decoder"); goto out; }
	pkt->data = buf;
	pkt->size = (int)len;
	int err = avcodec_send_packet(c, pkt);
	if (err >= 0) avcodec_send_packet(c, NULL);
	if (err >= 0) err = avcodec_receive_frame(c, f);
	rc = -1;
	if (err == AVERROR(ENOMEM)) { snprintf(why, whylen, "no_memory"); rc = -2; goto out; }
	if (err < 0) { snprintf(why, whylen, "damaged"); goto out; }
	if (f->width <= 0 || f->height <= 0) { snprintf(why, whylen, "no_size"); goto out; }
	rc = 0;
out:
	avcodec_free_context(&c); /* the frame holds its own reference to the pixels */
	if (pkt) { pkt->data = NULL; pkt->size = 0; av_packet_free(&pkt); }
	return rc;
}

/* Decodes path and scales it to fit maxw x maxh into dst, 0xAARRGGBB words. 0 on success. */
static int decode_picture(const char *path, int maxw, int maxh, uint32_t *dst, int *ow, int *oh, int *alpha,
                          char *why, size_t whylen)
{
	size_t len = 0;
	int rc = -1;
	uint8_t *buf = read_file(path, &len, NULL, why, whylen);
	if (!buf) return -1;
	AVFrame *f = av_frame_alloc();
	struct SwsContext *sws = NULL;
	if (!f) { snprintf(why, whylen, "no_memory"); goto out; }
	if (picture_decode(buf, len, f, why, whylen) < 0) goto out;
	fit(f->width, f->height, maxw < MEDIA_MAX_W ? maxw : MEDIA_MAX_W, maxh < MEDIA_MAX_H ? maxh : MEDIA_MAX_H, ow, oh);
	/* Area averaging when shrinking, which most box art needs; bicubic when growing. */
	int flags = (*ow < f->width) ? SWS_AREA : SWS_BICUBIC;
	sws = sws_getContext(f->width, f->height, (enum AVPixelFormat)f->format, *ow, *oh, AV_PIX_FMT_BGRA, flags,
	                     NULL, NULL, NULL);
	if (!sws) { snprintf(why, whylen, "format_%d", f->format); goto out; }
	uint8_t *planes[4] = { (uint8_t *)dst, NULL, NULL, NULL };
	int strides[4] = { *ow * 4, 0, 0, 0 };
	if (sws_scale(sws, (const uint8_t *const *)f->data, f->linesize, 0, f->height, planes, strides) <= 0) {
		snprintf(why, whylen, "scale");
		goto out;
	}
	/* BGRA bytes are 0xAARRGGBB little-endian words: the menu's pixel with alpha on top. A
	 * format without alpha comes out with 0xFF there. */
	*alpha = 0;
	for (long i = 0, n = (long)*ow * *oh; i < n; i++) {
		if ((dst[i] >> 24) != 0xFF) { *alpha = 1; break; }
	}
	rc = 0;
out:
	sws_freeContext(sws);
	av_frame_free(&f);
	av_free(buf);
	return rc;
}

/* ---- covers for the cover cache (ppc.h, the "C" request) ---- */

/* The menu asks for one cover at a time; the queue only absorbs a few more. */
#define COVER_QUEUE_MAX 8
/* LZ4 HC level. On photographic 512 x 512 pictures, 12 saves 0.3 % of the bytes over 9 and makes the whole job about
 * 30 % longer; 9 keeps the job cheap. Set at build time for measurements. */
#ifndef COVER_LZ4_LEVEL
#define COVER_LZ4_LEVEL 9
#endif
/* No cover is written while the card has less free than this (PP_MEDIA_COVER_MIN_FREE_MB in the host tests). */
#define COVER_MIN_FREE_MB 64
#define COVER_STACK (1024 * 1024)
#define COVER_SIDE_MAX 4096

enum { COVER_FILL, COVER_FIT, COVER_NATURAL, COVER_CONTAIN };
enum { COVER_OK, COVER_NONE, COVER_FAIL };
static const char *const cover_result[] = { "ok", "none", "fail" };

struct cover_req {
	int id, w, h, fit, top, alpha, radius; /* alpha: the picture's transparency kept; radius: rounded corners, px */
	char src[MEDIA_LINE_MAX], dst[MEDIA_LINE_MAX], mask[MEDIA_LINE_MAX]; /* mask: "" for none */
};

struct cover_out {
	int result, w, h;
	uint64_t us;
	size_t bytes;
	char why[64];
};

/* Where the picture goes: the source rectangle sx, sy, sw x sh, scaled to ow x oh, at ox, oy of a canvas cw x ch
 * (natural's letterbox, and fit with a mask, leave canvas outside the picture). */
struct cover_geo { int sx, sy, sw, sh, ow, oh, ox, oy, cw, ch; };

/* masked: fit and contain are placed on a w x h canvas (the mask's size): fit centred, contain by the anchor. */
static void cover_geometry(int pw, int ph, int w, int h, int fitmode, int top, int masked, struct cover_geo *g)
{
	memset(g, 0, sizeof *g);
	g->sw = pw;
	g->sh = ph;
	if (fitmode == COVER_FILL) {
		g->ow = g->cw = w;
		g->oh = g->ch = h;
		if ((long long)w * ph > (long long)h * pw) { /* taller than w:h: rows are cut, at the anchor */
			long long n = ((long long)pw * h + w / 2) / w;
			g->sh = (int)(n < 1 ? 1 : n > ph ? ph : n);
			g->sy = top ? 0 : (ph - g->sh) / 2;
		} else { /* wider: columns are cut, centred */
			long long n = ((long long)ph * w + h / 2) / h;
			g->sw = (int)(n < 1 ? 1 : n > pw ? pw : n);
			g->sx = (pw - g->sw) / 2;
		}
	} else if (fitmode == COVER_FIT || fitmode == COVER_CONTAIN) {
		fit_inside(pw, ph, w, h, &g->ow, &g->oh);
		g->cw = masked ? w : g->ow;
		g->ch = masked ? h : g->oh;
		g->ox = (g->cw - g->ow) / 2;
		g->oy = fitmode == COVER_CONTAIN && top ? 0 : (g->ch - g->oh) / 2;
	} else {
		long long nw = ((long long)pw * h + ph / 2) / ph;
		if (nw < 1) nw = 1;
		if (nw <= w) {
			g->ow = g->cw = (int)nw;
			g->oh = g->ch = h;
		} else { /* wider than w at height h: fitted, letterboxed (black, or clear with alpha kept) */
			fit_inside(pw, ph, w, h, &g->ow, &g->oh);
			g->cw = w;
			g->ch = h;
			g->oy = (h - g->oh) / 2;
		}
	}
}

/* f's rectangle of g scaled into the canvas (BGRA, 0xAARRGGBB words). The crop moves f's plane pointers (no copy),
 * so only the rows kept are scaled; a bit-packed format (1-bit PNG) cannot be cut that way and is scaled whole to the
 * size that covers the canvas, then the window copied. 0, or -1 with why set. */
static int cover_scale(AVFrame *f, const struct cover_geo *g, uint32_t *canvas, char *why, size_t whylen)
{
	const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get((enum AVPixelFormat)f->format);
	if (!desc) { snprintf(why, whylen, "format_%d", f->format); return -1; }
	int whole = (desc->flags & (AV_PIX_FMT_FLAG_BITSTREAM | AV_PIX_FMT_FLAG_HWACCEL)) && (g->sx || g->sy || g->sw != f->width || g->sh != f->height);
	int tw = g->ow, th = g->oh, wx = 0, wy = 0;
	uint32_t *tmp = NULL;
	if (whole) {
		long long fw = ((long long)f->width * g->ow + g->sw / 2) / g->sw, fh = ((long long)f->height * g->oh + g->sh / 2) / g->sh;
		if (fw < g->ow) fw = g->ow;
		if (fh < g->oh) fh = g->oh;
		if (fw * fh > ART_PIXELS_MAX) { snprintf(why, whylen, "too_large"); return -1; }
		tw = (int)fw;
		th = (int)fh;
		wx = (int)(((long long)g->sx * g->ow + g->sw / 2) / g->sw);
		wy = (int)(((long long)g->sy * g->oh + g->sh / 2) / g->sh);
		if (wx > tw - g->ow) wx = tw - g->ow;
		if (wy > th - g->oh) wy = th - g->oh;
		if (!(tmp = malloc((size_t)tw * th * 4))) { snprintf(why, whylen, "no_memory"); return -1; }
	} else {
		f->crop_left = (size_t)g->sx;
		f->crop_top = (size_t)g->sy;
		f->crop_right = (size_t)(f->width - g->sx - g->sw);
		f->crop_bottom = (size_t)(f->height - g->sy - g->sh);
		if (av_frame_apply_cropping(f, AV_FRAME_CROP_UNALIGNED) < 0) { snprintf(why, whylen, "crop"); return -1; }
	}
	/* Area averaging when shrinking, bicubic when growing, as the list's pictures. */
	int flags = tw < f->width ? SWS_AREA : SWS_BICUBIC;
	struct SwsContext *sws = sws_getContext(f->width, f->height, (enum AVPixelFormat)f->format, tw, th, AV_PIX_FMT_BGRA,
	                                        flags, NULL, NULL, NULL);
	int rc = -1;
	if (!sws) { snprintf(why, whylen, "format_%d", f->format); goto out; }
	uint8_t *planes[4] = { (uint8_t *)(tmp ? tmp : canvas + (size_t)g->oy * g->cw + g->ox), NULL, NULL, NULL };
	int strides[4] = { (tmp ? tw : g->cw) * 4, 0, 0, 0 };
	if (sws_scale(sws, (const uint8_t *const *)f->data, f->linesize, 0, f->height, planes, strides) <= 0) {
		snprintf(why, whylen, "scale");
		goto out;
	}
	if (tmp) {
		for (int y = 0; y < g->oh; y++)
			memcpy(canvas + (size_t)(g->oy + y) * g->cw + g->ox, tmp + (size_t)(wy + y) * tw + wx, (size_t)g->ow * 4);
	}
	rc = 0;
out:
	sws_freeContext(sws);
	free(tmp);
	return rc;
}

/* c * a / 255, rounded. */
static inline uint32_t mul255(uint32_t c, uint32_t a) { return (c * a + 127) / 255; }

/* Every pixel of n made opaque: premultiplied over black. */
static void cover_opaque(uint32_t *px, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		uint32_t p = px[i], a = p >> 24;
		if (a == 255) continue;
		px[i] = 0xFF000000u | mul255(p >> 16 & 255, a) << 16 | mul255(p >> 8 & 255, a) << 8 | mul255(p & 255, a);
	}
}

/* Every pixel of n premultiplied (the scaler gives straight alpha), its alpha kept. */
static void cover_premultiply(uint32_t *px, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		uint32_t p = px[i], a = p >> 24;
		if (a == 255) continue;
		px[i] = a << 24 | mul255(p >> 16 & 255, a) << 16 | mul255(p >> 8 & 255, a) << 8 | mul255(p & 255, a);
	}
}

/* Every channel of every pixel (premultiplied) times the mask's alpha. */
static void cover_mask(uint32_t *px, const uint8_t *alpha, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		uint32_t p = px[i], m = alpha[i];
		if (m == 255) continue;
		px[i] = mul255(p >> 24, m) << 24 | mul255(p >> 16 & 255, m) << 16 | mul255(p >> 8 & 255, m) << 8 | mul255(p & 255, m);
	}
}

/* A PPMASK1 file (ppc.h) of exactly w x h: its alpha bytes (malloc'd), or NULL with why set. Read for every job: it is
 * small and on tmpfs, and the menu may rewrite it under the same name. */
static uint8_t *cover_mask_read(const char *path, int w, int h, char *why, size_t whylen)
{
	const size_t want = PPC_MASK_HEAD + (size_t)w * h;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) { snprintf(why, whylen, "mask_%s", errno == ENOENT ? "missing" : "cannot_open"); return NULL; }
	uint8_t head[PPC_MASK_HEAD];
	uint8_t *alpha = NULL;
	struct stat st;
	if (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode) || (size_t)st.st_size != want ||
	    read(fd, head, sizeof head) != (ssize_t)sizeof head || memcmp(head, PPC_MASK_MAGIC, 8) ||
	    (uint32_t)(head[8] | head[9] << 8 | head[10] << 16 | (uint32_t)head[11] << 24) != (uint32_t)w ||
	    (uint32_t)(head[12] | head[13] << 8 | head[14] << 16 | (uint32_t)head[15] << 24) != (uint32_t)h) {
		snprintf(why, whylen, "mask_bad");
		goto out;
	}
	if (!(alpha = malloc(want - PPC_MASK_HEAD))) { snprintf(why, whylen, "no_memory"); goto out; }
	size_t got = 0;
	while (got < want - PPC_MASK_HEAD) {
		ssize_t r = read(fd, alpha + got, want - PPC_MASK_HEAD - got);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) break;
		got += (size_t)r;
	}
	if (got != want - PPC_MASK_HEAD) {
		free(alpha);
		alpha = NULL;
		snprintf(why, whylen, "mask_short");
	}
out:
	close(fd);
	return alpha;
}

/* Makes every missing folder above path (mkdir -p of its parent). 0, or -1 with errno set. */
static int make_parents(const char *path)
{
	char buf[MEDIA_LINE_MAX];
	if (snprintf(buf, sizeof buf, "%s", path) >= (int)sizeof buf) { errno = ENAMETOOLONG; return -1; }
	for (char *p = buf + 1; *p; p++) {
		if (*p != '/') continue;
		*p = 0;
		int r = mkdir(buf, 0755);
		*p = '/';
		if (r < 0 && errno != EEXIST) return -1;
	}
	return 0;
}

/* The free space under dst's folder is below the limit. Logged once each time it falls below. */
static int g_cover_low;
static int cover_no_room(const char *dst)
{
	char dir[MEDIA_LINE_MAX];
	snprintf(dir, sizeof dir, "%s", dst);
	char *slash = strrchr(dir, '/');
	if (slash) *slash = 0;
	if (!slash || !*dir) snprintf(dir, sizeof dir, "%s", slash ? "/" : ".");
	const char *env = getenv("PP_MEDIA_COVER_MIN_FREE_MB");
	unsigned long long min_mb = env ? strtoull(env, NULL, 10) : COVER_MIN_FREE_MB;
	struct statvfs v;
	if (statvfs(dir, &v) < 0) return 0; /* the write says what is wrong */
	unsigned long long free_mb = (unsigned long long)v.f_bavail * v.f_frsize >> 20;
	int low = free_mb < min_mb;
	if (low && !__atomic_exchange_n(&g_cover_low, 1, __ATOMIC_RELAXED))
		say("l cover_no_room free_mb=%llu min_mb=%llu", free_mb, min_mb);
	if (!low) __atomic_store_n(&g_cover_low, 0, __ATOMIC_RELAXED);
	return low;
}

/* data written to dst through <dst>.tmp and a rename. No fsync: a file cut short by a power loss fails the menu's
 * checks and is made again. 0, or -1 with why set and no file left. */
static int cover_write(const char *dst, const uint8_t *data, size_t len, char *why, size_t whylen)
{
	char tmp[MEDIA_LINE_MAX + 8];
	snprintf(tmp, sizeof tmp, "%s.tmp", dst);
	if (make_parents(dst) < 0) { snprintf(why, whylen, "mkdir_%d", errno); return -1; }
	if (cover_no_room(dst)) { snprintf(why, whylen, "no_room"); return -1; }
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0) { snprintf(why, whylen, "open_%d", errno); return -1; }
	size_t done = 0;
	errno = 0;
	while (done < len) {
		ssize_t w = write(fd, data + done, len - done);
		if (w < 0 && errno == EINTR) continue;
		if (w <= 0) break;
		done += (size_t)w;
	}
	int err = done == len ? 0 : errno ? errno : EIO;
	if (close(fd) < 0 && !err) err = errno;
	if (!err && rename(tmp, dst) < 0) err = errno;
	if (err) {
		unlink(tmp);
		snprintf(why, whylen, "write_%d", err);
		return -1;
	}
	return 0;
}

/* One cover: r->src decoded, scaled, made opaque (with alpha or a mask: its own transparency kept), its corners
 * rounded, cut by the mask, written to r->dst as a .ppc. */
static void cover_job(const struct cover_req *r, struct cover_out *o)
{
	uint64_t t0 = now_us();
	memset(o, 0, sizeof *o);
	o->result = COVER_FAIL;
	struct stat st;
	memset(&st, 0, sizeof st);
	size_t len = 0;
	uint8_t *buf = NULL, *mask = NULL, *file = NULL;
	AVFrame *f = NULL;
	uint32_t *canvas = NULL;
	struct ppc_head head = { 0, 0, 0 };
	int undecodable = 0;
	if (*r->mask && !(mask = cover_mask_read(r->mask, r->w, r->h, o->why, sizeof o->why))) goto out;
	buf = read_file(r->src, &len, &st, o->why, sizeof o->why);
	head.src_size = (uint64_t)st.st_size;
	head.src_mtime = (uint64_t)st.st_mtime;
	if (!buf) {
		/* An empty or oversized file exists but has no picture to give; a missing one, or one that cannot be read
		 * now, is not answered for good. */
		undecodable = S_ISREG(st.st_mode) && (st.st_size <= 0 || st.st_size > ART_FILE_MAX);
		goto out;
	}
	if (!(f = av_frame_alloc())) { snprintf(o->why, sizeof o->why, "no_memory"); goto out; }
	int d = picture_decode(buf, len, f, o->why, sizeof o->why);
	av_free(buf);
	buf = NULL;
	if (d < 0) { undecodable = d == -1; goto out; }
	struct cover_geo g;
	cover_geometry(f->width, f->height, r->w, r->h, r->fit, r->top, mask != NULL, &g);
	const size_t n = (size_t)g.cw * g.ch, raw = n * 4;
	const int bound = LZ4_compressBound((int)raw);
	if (!(canvas = calloc(n, 4)) || bound <= 0 || !(file = malloc(PPC_HEAD + 20 + (size_t)bound))) {
		snprintf(o->why, sizeof o->why, "no_memory");
		goto out;
	}
	if (cover_scale(f, &g, canvas, o->why, sizeof o->why) < 0) goto out;
	av_frame_free(&f);
	if (mask || r->alpha) { /* the picture with its own alpha (a disc's hole shows the frame), the canvas round it
		                     * clear, then the mask over the whole */
		for (int y = 0; y < g.oh; y++) cover_premultiply(canvas + (size_t)(g.oy + y) * g.cw + g.ox, (size_t)g.ow);
	} else {
		cover_opaque(canvas, n);
	}
	if (r->radius) ppc_round_corners(canvas, g.cw, g.ox, g.oy, g.ow, g.oh, r->radius); /* the picture's corners */
	if (mask) cover_mask(canvas, mask, n);
	/* BGRA bytes are the PPIMGZ1 body's little-endian 0xAARRGGBB words as they are. */
	int zn = LZ4_compress_HC((const char *)canvas, (char *)file + PPC_HEAD + 20, (int)raw, bound, COVER_LZ4_LEVEL);
	if (zn <= 0) { snprintf(o->why, sizeof o->why, "lz4"); goto out; }
	const size_t total = PPC_HEAD + 20 + (size_t)zn;
	if (total > PPC_MAX_BYTES) { snprintf(o->why, sizeof o->why, "too_big_%zu", total); goto out; }
	ppc_head_write(file, &head);
	memcpy(file + PPC_HEAD, "PPIMGZ1\0", 8);
	const uint32_t words[3] = { (uint32_t)g.cw, (uint32_t)g.ch, (uint32_t)zn };
	for (int i = 0; i < 3; i++)
		for (int k = 0; k < 4; k++) file[PPC_HEAD + 8 + 4 * i + k] = (uint8_t)(words[i] >> (8 * k));
	if (cover_write(r->dst, file, total, o->why, sizeof o->why) == 0) {
		o->result = COVER_OK;
		o->bytes = total;
		o->w = g.cw;
		o->h = g.ch;
	}
out:
	if (o->result == COVER_FAIL && undecodable) {
		uint8_t none[PPC_HEAD];
		head.flags = PPC_NONE;
		ppc_head_write(none, &head);
		char why[sizeof o->why];
		if (cover_write(r->dst, none, sizeof none, why, sizeof why) == 0) {
			o->result = COVER_NONE;
			o->bytes = sizeof none;
		} else {
			snprintf(o->why, sizeof o->why, "%s", why);
		}
	}
	av_free(buf);
	av_frame_free(&f);
	free(mask);
	free(canvas);
	free(file);
	o->us = now_us() - t0;
}

/* The cover thread's queue, and the pause while a clip is open (the main thread's clip_open and clip_close). */
static pthread_mutex_t g_cover_m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cover_cv = PTHREAD_COND_INITIALIZER;
static struct cover_req g_cover_q[COVER_QUEUE_MAX];
static int g_cover_n, g_cover_started, g_cover_paused;

static void cover_pause(int on)
{
	pthread_mutex_lock(&g_cover_m);
	g_cover_paused = on;
	if (!on) pthread_cond_signal(&g_cover_cv);
	pthread_mutex_unlock(&g_cover_m);
}

/* The lowest CPU and I/O priority for the calling thread: on Linux both are per thread. Elsewhere (the host tests) a
 * no-op. */
static void cover_lower_priority(void)
{
#ifdef __linux__
	pid_t tid = (pid_t)syscall(SYS_gettid);
	int nice_rc = setpriority(PRIO_PROCESS, (id_t)tid, 19);
	long io_rc = -1;
#ifdef SYS_ioprio_set
	io_rc = syscall(SYS_ioprio_set, 1 /* IOPRIO_WHO_PROCESS */, (int)tid, 3 << 13 /* IOPRIO_CLASS_IDLE, level 0 */);
#endif
	TSAY("l cover_thread nice_rc=%d ioprio_rc=%ld", nice_rc, io_rc);
#endif
}

static void *cover_main(void *arg)
{
	cover_lower_priority();
	static struct cover_req r;
	for (;;) {
		pthread_mutex_lock(&g_cover_m);
		while (!g_cover_n || g_cover_paused) pthread_cond_wait(&g_cover_cv, &g_cover_m);
		r = g_cover_q[0];
		memmove(g_cover_q, g_cover_q + 1, (size_t)--g_cover_n * sizeof *g_cover_q);
		pthread_mutex_unlock(&g_cover_m);
		struct cover_out o;
		cover_job(&r, &o);
		unsigned ms = (unsigned)((o.us + 500) / 1000);
		if (o.result == COVER_FAIL) say("l cover_fail id=%d ms=%u why=%s", r.id, ms, o.why);
		TSAY("l cover_job id=%d result=%s ms=%u bytes=%zu w=%d h=%d why=%s", r.id, cover_result[o.result], ms, o.bytes,
		     o.w, o.h, o.why);
		say("c %d %s %u %zu", r.id, cover_result[o.result], ms, o.bytes);
	}
	return NULL;
}

/* "fill"/"fit"/"natural"/"contain" and "centre"/"top", or -1. */
static int cover_fit_mode(const char *s)
{
	return !strcmp(s, "fill") ? COVER_FILL : !strcmp(s, "fit") ? COVER_FIT : !strcmp(s, "natural") ? COVER_NATURAL
	     : !strcmp(s, "contain") ? COVER_CONTAIN : -1;
}

static int cover_anchor(const char *s) { return !strcmp(s, "centre") ? 0 : !strcmp(s, "top") ? 1 : -1; }

/* A request filled from its words (mask NULL or "" for none): 0, or -1 if any is out of range, or a mask is given for a
 * natural cover (its width is the picture's, not the mask's). */
static int cover_req_fill(struct cover_req *r, int id, int w, int h, const char *fitw, const char *anchor, int alpha, int radius,
                          const char *src, const char *dst, const char *mask)
{
	r->id = id;
	r->w = w;
	r->h = h;
	r->fit = cover_fit_mode(fitw);
	r->top = cover_anchor(anchor);
	r->alpha = alpha;
	r->radius = radius;
	if (w < 1 || w > COVER_SIDE_MAX || h < 1 || h > COVER_SIDE_MAX || r->fit < 0 || r->top < 0 || !*src || !*dst) return -1;
	if ((alpha != 0 && alpha != 1) || radius < 0 || radius > 255) return -1;
	if (snprintf(r->src, sizeof r->src, "%s", src) >= (int)sizeof r->src) return -1;
	if (snprintf(r->dst, sizeof r->dst, "%s", dst) >= (int)sizeof r->dst) return -1;
	if (snprintf(r->mask, sizeof r->mask, "%s", mask ? mask : "") >= (int)sizeof r->mask) return -1;
	if (*r->mask && r->fit == COVER_NATURAL) return -1;
	return 0;
}

/* "C <id> <w> <h> <fit> <anchor> [<alpha> <radius>]" with the paths after it, src, dst and the optional mask split at
 * their tabs. Queued for the cover thread, which starts with the first; a line that cannot be done is answered fail at
 * once (when its id is known). */
static void cover_command(const char *words, char *paths)
{
	int id, w, h, alpha = 0, radius = 0;
	char fitw[16], anchor[16];
	if (sscanf(words, "%d", &id) != 1) return;
	char *dst = paths ? strchr(paths, '\t') : NULL;
	if (dst) *dst++ = 0;
	char *mask = dst ? strchr(dst, '\t') : NULL;
	if (mask) *mask++ = 0;
	static struct cover_req r;
	const int nw = dst ? sscanf(words, "%d %d %d %15s %15s %d %d", &id, &w, &h, fitw, anchor, &alpha, &radius) : 0;
	if ((nw != 5 && nw != 7) || cover_req_fill(&r, id, w, h, fitw, anchor, alpha, radius, paths, dst, mask) < 0) {
		say("c %d fail 0 0", id);
		return;
	}
	pthread_mutex_lock(&g_cover_m);
	int ok = g_cover_n < COVER_QUEUE_MAX;
	if (ok && !g_cover_started) {
		pthread_t t;
		pthread_attr_t at;
		pthread_attr_init(&at);
		pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
		pthread_attr_setstacksize(&at, COVER_STACK);
		ok = g_cover_started = pthread_create(&t, &at, cover_main, NULL) == 0;
		pthread_attr_destroy(&at);
	}
	if (ok) {
		g_cover_q[g_cover_n++] = r;
		pthread_cond_signal(&g_cover_cv);
	}
	pthread_mutex_unlock(&g_cover_m);
	if (!ok) say("c %d fail 0 0", id);
}

/* ---- the shared slots ---- */

static uint8_t *g_shm;
static int g_slot_busy[MEDIA_SLOTS]; /* 1 while the menu has it */

static int free_slot(void)
{
	for (int i = 0; i < MEDIA_SLOTS; i++) if (!g_slot_busy[i]) return i;
	return -1;
}

static uint32_t *slot_px(int s) { return (uint32_t *)(g_shm + (size_t)s * MEDIA_SLOT_BYTES); }

/* ---- sound: a ring the decoder fills and a thread that writes it to the PCM ---- */

/* What the sound does is logged, since nothing else shows it: the mixer as this process sees
 * it, the PCM's settings as the kernel refined them, every failed write (the first few, then
 * one in 50), a look at the kernel's own view of the stream after 1 s and 3 s of sound, and
 * totals when the clip stops. */

/* The PCM, opened and set up by tinyalsa, written by the helper's own SNDRV_PCM_IOCTL_WRITEI_FRAMES.
 *
 * Not tinyalsa's pcm_writei: on arm64 the kernel does not map the PCM's status and control pages (pcm_native.c maps
 * them on x86, PowerPC and Alpha only), so tinyalsa 2.0.0 keeps a copy and syncs it with
 * SNDRV_PCM_IOCTL_SYNC_PTR. pcm_writei's pcm_state() syncs with flags 0, which tells the kernel to take appl_ptr from
 * that stale copy: every write rewinds appl_ptr, the stream never reaches its start threshold, and every write returns
 * at once as if done, and nothing is heard. Only open, params, prepare, drop and close are
 * tinyalsa's here; none of them writes appl_ptr. The stream is also started explicitly once START_AT frames are queued
 * since the last prepare, in case the kernel's own start threshold is not met.
 *
 * PP_MEDIA_FAKE_PCM (host tests) models the kernel's ring (FAKE_BUFFER frames, start threshold, real-time consumption,
 * a write waits for room, an underrun is -EPIPE): =1 plays; =fail:A-B fails writes A to B (from 1) with EIO; =dead
 * fails every write; =rewind sets appl_ptr back to 0 before each write and never starts, as under pcm_writei. */
#ifndef EBADFD
#define EBADFD EBADF /* not on macOS, where only the fake PCM runs */
#endif
#ifndef ESTRPIPE
#define ESTRPIPE EPIPE
#endif
#define FAKE_BUFFER 4096
#define START_AT 2048 /* half the buffer, as tinyalsa's default start threshold */

struct pcmdev {
	unsigned card, device;
	int fake, fake_from, fake_to, fake_rewind;
	unsigned fake_writes;
	/* the fake kernel: under fm */
	pthread_mutex_t fm;
	int fake_state; /* 0 setup, 1 prepared, 2 running, 3 xrun */
	unsigned long long fake_appl, fake_hw_base;
	uint64_t fake_t0_us;
	unsigned xruns; /* underruns, each prepared again here and logged in the totals */
	unsigned long long since_prepare; /* frames queued since the last prepare */
	int started, start_rc;
	char err[128];
#ifdef PP_MEDIA_TINYALSA
	struct pcm *pcm;
#endif
	/* The fake kernel's ring, and what it has played (PP_MEDIA_FAKE_PCM_DUMP: raw S16 stereo), so
	 * that tests hear what a stop, a loop or a run-dry did. */
	int16_t fake_data[FAKE_BUFFER * 2];
	int fake_dump;
	unsigned long long fake_dumped; /* hw position up to which the dump has the frames */
	int silence; /* the PCM fills played regions with silence (0: opened without, after a refusal) */
};

/* The fake speaker (host tests): PP_MEDIA_FAKE_PREPARE_MS of wait at an open after 5 s with no
 * stream, as the codec's power-up; a second open while one is open is refused, as the hardware's
 * one playback stream is (-EBUSY). */
static pthread_mutex_t g_fake_spk_m = PTHREAD_MUTEX_INITIALIZER;
static int g_fake_open;
static uint64_t g_fake_warm_until;

static void pcmdev_spec(struct pcmdev *d)
{
	memset(d, 0, sizeof *d);
	pthread_mutex_init(&d->fm, NULL);
	const char *env = getenv("PP_MEDIA_PCM"); /* "card,device"; hw:0,0 is what asound.conf uses */
	if (env) sscanf(env, "%u,%u", &d->card, &d->device);
	const char *f = getenv("PP_MEDIA_FAKE_PCM");
	d->fake_dump = -1;
	if (!f || !*f) return;
	d->fake = 1;
	if (!strcmp(f, "dead")) { d->fake_from = 1; d->fake_to = 0x7fffffff; }
	else if (!strcmp(f, "rewind")) d->fake_rewind = 1;
	else if (sscanf(f, "fail:%d-%d", &d->fake_from, &d->fake_to) != 2) d->fake_from = d->fake_to = 0;
}

/* The frames the fake kernel has played up to hw, appended to the dump. Under fm. */
static void fake_dump_to(struct pcmdev *d, unsigned long long hw)
{
	while (d->fake_dump >= 0 && d->fake_dumped < hw) {
		unsigned at = (unsigned)(d->fake_dumped % FAKE_BUFFER);
		unsigned long long n = hw - d->fake_dumped;
		if (n > FAKE_BUFFER - at) n = FAKE_BUFFER - at;
		if (write(d->fake_dump, d->fake_data + 2 * at, (size_t)n * 4) < 0) break;
		d->fake_dumped += n;
	}
}

/* The fake kernel's hw_ptr now; an underrun when it has caught up with appl_ptr. Under fm. */
static unsigned long long fake_hw(struct pcmdev *d)
{
	if (d->fake_state != 2) return d->fake_hw_base;
	unsigned long long played = (now_us() - d->fake_t0_us) * AUDIO_RATE / 1000000ull;
	unsigned long long hw = d->fake_hw_base + played;
	if (hw >= d->fake_appl) {
		hw = d->fake_appl;
		d->fake_state = 3;
		d->fake_hw_base = hw;
	}
	fake_dump_to(d, hw);
	return hw;
}

static void fake_start(struct pcmdev *d)
{
	if (d->fake_rewind) return; /* that PCM never gets going */
	d->fake_state = 2;
	d->fake_t0_us = now_us();
}

static int pcmdev_prepare(struct pcmdev *d)
{
	d->since_prepare = 0;
	d->started = 0;
	if (d->fake) {
		pthread_mutex_lock(&d->fm);
		fake_hw(d); /* what it played before, into the dump */
		d->fake_dumped = 0;
		d->fake_state = 1;
		d->fake_appl = d->fake_hw_base = 0;
		pthread_mutex_unlock(&d->fm);
		return 0;
	}
#ifdef PP_MEDIA_TINYALSA
	if (d->pcm) return pcm_prepare(d->pcm);
#endif
	return -1;
}

static int pcmdev_open(struct pcmdev *d, char *why, size_t whylen)
{
	if (d->fake) {
		const char *ms = getenv("PP_MEDIA_FAKE_PREPARE_MS"), *dump = getenv("PP_MEDIA_FAKE_PCM_DUMP");
		pthread_mutex_lock(&g_fake_spk_m);
		if (g_fake_open) {
			pthread_mutex_unlock(&g_fake_spk_m);
			snprintf(why, whylen, "pcm_busy");
			return -1;
		}
		int cold = now_ms() >= g_fake_warm_until;
		g_fake_open = 1;
		pthread_mutex_unlock(&g_fake_spk_m);
		if (cold && ms) usleep((useconds_t)atoi(ms) * 1000u);
		if (dump && *dump && d->fake_dump < 0) d->fake_dump = open(dump, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
		d->silence = 1;
		return pcmdev_prepare(d);
	}
#ifdef PP_MEDIA_TINYALSA
	struct pcm_config cfg;
	memset(&cfg, 0, sizeof cfg);
	cfg.channels = 2;
	cfg.rate = AUDIO_RATE;
	cfg.period_size = 1024;
	cfg.period_count = 4;
	cfg.format = PCM_FORMAT_S16_LE;
	cfg.start_threshold = START_AT;
	/* Silence ahead of what is written, in the whole ring (threshold and size = the buffer:
	 * sound/core/pcm_lib.c:64-130), so that the DMA never plays old frames after the last write or
	 * after an underrun. A kernel that refuses it: opened again without (silence=0 in audio_open). */
	cfg.silence_threshold = cfg.silence_size = cfg.period_size * cfg.period_count;
	d->silence = 1;
	d->pcm = pcm_open(d->card, d->device, PCM_OUT, &cfg);
	if (d->pcm && !pcm_is_ready(d->pcm) && strstr(pcm_get_error(d->pcm), "sw")) {
		pcm_close(d->pcm);
		cfg.silence_threshold = cfg.silence_size = 0;
		d->silence = 0;
		d->pcm = pcm_open(d->card, d->device, PCM_OUT, &cfg);
	}
	if (!d->pcm || !pcm_is_ready(d->pcm)) {
		snprintf(why, whylen, "pcm_%s", d->pcm ? pcm_get_error(d->pcm) : "open");
		for (char *p = why; *p; p++) if (*p == ' ') *p = '_';
		if (d->pcm) pcm_close(d->pcm);
		d->pcm = NULL;
		return -1;
	}
	/* SETUP to PREPARED: a write in SETUP is refused (EBADFD). */
	if (pcmdev_prepare(d) != 0) {
		snprintf(why, whylen, "pcm_prepare_%s", pcm_get_error(d->pcm));
		for (char *p = why; *p; p++) if (*p == ' ') *p = '_';
		pcm_close(d->pcm);
		d->pcm = NULL;
		return -1;
	}
	return 0;
#else
	snprintf(why, whylen, "no_pcm_in_this_build");
	return -1;
#endif
}

/* The settings the PCM ended up with, for the log. */
static void pcmdev_describe(struct pcmdev *d, char *out, size_t len)
{
	if (d->fake) {
		snprintf(out, len, "fake=1 rate=%d channels=2 format=S16_LE buffer=%d start=%d", AUDIO_RATE, FAKE_BUFFER,
		         START_AT);
		return;
	}
#ifdef PP_MEDIA_TINYALSA
	const struct pcm_config *c = pcm_get_config(d->pcm);
	snprintf(out, len, "card=%u device=%u rate=%u channels=%u format=%s period=%u periods=%u buffer=%u start=%u stop=%u silence=%u",
	         d->card, d->device, c->rate, c->channels, c->format == PCM_FORMAT_S16_LE ? "S16_LE" : "other",
	         c->period_size, c->period_count, pcm_get_buffer_size(d->pcm), c->start_threshold, c->stop_threshold,
	         c->silence_size);
#else
	snprintf(out, len, "none");
#endif
}

/* One transfer: frames taken, or -errno. */
static int pcmdev_xfer(struct pcmdev *d, const int16_t *buf, unsigned frames)
{
	if (d->fake) {
		int n = (int)++d->fake_writes;
		if (n >= d->fake_from && n <= d->fake_to) {
			snprintf(d->err, sizeof d->err, "fake write %d failed", n);
			usleep(2000);
			return -EIO;
		}
		pthread_mutex_lock(&d->fm);
		if (d->fake_rewind) d->fake_appl = 0;
		for (;;) {
			if (d->fake_state == 0) { pthread_mutex_unlock(&d->fm); return -EBADFD; }
			unsigned long long hw = fake_hw(d);
			if (d->fake_state == 3) { pthread_mutex_unlock(&d->fm); snprintf(d->err, sizeof d->err, "fake underrun"); return -EPIPE; }
			unsigned long long room = FAKE_BUFFER - (d->fake_appl - hw);
			if (room) {
				unsigned k = frames < room ? frames : (unsigned)room;
				for (unsigned i = 0; i < k; i++) {
					unsigned at = (unsigned)((d->fake_appl + i) % FAKE_BUFFER);
					d->fake_data[2 * at] = buf[2 * i];
					d->fake_data[2 * at + 1] = buf[2 * i + 1];
				}
				d->fake_appl += k;
				if (d->fake_state == 1 && d->fake_appl >= START_AT) fake_start(d);
				pthread_mutex_unlock(&d->fm);
				return (int)k;
			}
			pthread_mutex_unlock(&d->fm);
			usleep(2000); /* wait for room, as a blocking write does */
			pthread_mutex_lock(&d->fm);
		}
	}
#if defined(PP_MEDIA_TINYALSA) && defined(__linux__)
	struct snd_xferi x;
	memset(&x, 0, sizeof x);
	x.buf = (void *)buf;
	x.frames = frames;
	if (ioctl(pcm_get_file_descriptor(d->pcm), SNDRV_PCM_IOCTL_WRITEI_FRAMES, &x) < 0) {
		int e = errno;
		snprintf(d->err, sizeof d->err, "writei: %s", strerror(e));
		return -e;
	}
	return (int)x.result;
#else
	(void)buf;
	(void)frames;
	return -ENODEV;
#endif
}

static void pcmdev_start(struct pcmdev *d)
{
	d->started = 1;
	if (d->fake) {
		pthread_mutex_lock(&d->fm);
		if (d->fake_state == 1 && d->fake_appl) fake_start(d);
		pthread_mutex_unlock(&d->fm);
		d->start_rc = 0;
		return;
	}
#if defined(PP_MEDIA_TINYALSA) && defined(__linux__)
	/* EBADFD when the kernel has started it already: nothing to do. */
	d->start_rc = ioctl(pcm_get_file_descriptor(d->pcm), SNDRV_PCM_IOCTL_START) < 0 ? -errno : 0;
#endif
}

/* Frames written, or a negative errno with d->err set. A short write is carried on; an
 * underrun (EPIPE) or a suspend (ESTRPIPE) is counted, prepared again and carried on. */
static int pcmdev_write(struct pcmdev *d, const int16_t *buf, unsigned frames)
{
	unsigned done = 0;
	while (done < frames) {
		int r = pcmdev_xfer(d, buf + 2 * done, frames - done);
		if ((r == -EPIPE || r == -ESTRPIPE) && d->xruns < 0xffffffffu) {
			d->xruns++;
			if (pcmdev_prepare(d) == 0) continue;
		}
		if (r < 0) return done ? (int)done : r;
		if (r == 0) break;
		done += (unsigned)r;
		d->since_prepare += (unsigned)r;
		if (!d->started && d->since_prepare >= START_AT) pcmdev_start(d);
	}
	return (int)done;
}

static unsigned pcmdev_xruns(struct pcmdev *d)
{
	return d->xruns;
}

/* The fake kernel's view, as the real one's /proc status file reads. */
static void pcmdev_fake_status(struct pcmdev *d, char *out, size_t len)
{
	static const char *const names[] = { "SETUP", "PREPARED", "RUNNING", "XRUN" };
	pthread_mutex_lock(&d->fm);
	unsigned long long hw = fake_hw(d);
	snprintf(out, len, "fake=1 state=%s hw_ptr=%llu appl_ptr=%llu", names[d->fake_state & 3], hw, d->fake_appl);
	pthread_mutex_unlock(&d->fm);
}

/* drop: silence now (SNDRV_PCM_IOCTL_DROP), not after the buffer plays out. */
static void pcmdev_close(struct pcmdev *d, int drop)
{
#ifdef PP_MEDIA_TINYALSA
	if (!d->fake && d->pcm) {
		if (drop) pcm_stop(d->pcm);
		pcm_close(d->pcm);
		d->pcm = NULL;
	}
#endif
	if (d->fake) {
		pthread_mutex_lock(&d->fm);
		fake_hw(d); /* played up to now: into the dump; the rest is dropped */
		if (d->fake_dump >= 0) close(d->fake_dump);
		d->fake_dump = -1;
		if (d->fake_state) {
			pthread_mutex_lock(&g_fake_spk_m);
			g_fake_open = 0;
			g_fake_warm_until = now_ms() + 5000; /* the codec's speaker stays up 5 s after the last stream */
			pthread_mutex_unlock(&g_fake_spk_m);
		}
		d->fake_state = 0;
		pthread_mutex_unlock(&d->fm);
	}
	(void)drop;
}

/* Frames queued and not played yet (SNDRV_PCM_IOCTL_DELAY: hw_ptr brought up to date first), or
 * -errno (-EPIPE after an underrun). */
static long long pcmdev_delay(struct pcmdev *d)
{
	if (d->fake) {
		pthread_mutex_lock(&d->fm);
		unsigned long long hw = fake_hw(d);
		long long q = d->fake_state == 3 ? -EPIPE : d->fake_state ? (long long)(d->fake_appl - hw) : -EBADFD;
		pthread_mutex_unlock(&d->fm);
		return q;
	}
#if defined(PP_MEDIA_TINYALSA) && defined(__linux__)
	snd_pcm_sframes_t v = 0;
	if (ioctl(pcm_get_file_descriptor(d->pcm), SNDRV_PCM_IOCTL_DELAY, &v) < 0) return -errno;
	return (long long)v;
#else
	return -ENODEV;
#endif
}

/* Takes back up to frames of what is queued and not played (SNDRV_PCM_IOCTL_REWIND: at most what
 * lies between hw_ptr and appl_ptr, sound/core/pcm_native.c:3035-3075). Frames taken back, 0 if
 * none could be. */
static unsigned long long pcmdev_rewind(struct pcmdev *d, unsigned long long frames)
{
	if (d->fake) {
		pthread_mutex_lock(&d->fm);
		unsigned long long hw = fake_hw(d);
		if (d->fake_state != 2 && d->fake_state != 1) frames = 0;
		if (frames > d->fake_appl - hw) frames = d->fake_appl - hw;
		d->fake_appl -= frames;
		pthread_mutex_unlock(&d->fm);
	} else {
#if defined(PP_MEDIA_TINYALSA) && defined(__linux__)
		snd_pcm_uframes_t v = frames;
		if (ioctl(pcm_get_file_descriptor(d->pcm), SNDRV_PCM_IOCTL_REWIND, &v) < 0) v = 0;
		frames = v;
#else
		frames = 0;
#endif
	}
	if (frames > d->since_prepare) frames = d->since_prepare;
	d->since_prepare -= frames;
	return frames;
}

/* One line of a kernel file in /proc, flattened: "key: value" lines as key=value words. */
static void proc_flat(const char *path, char *out, size_t len)
{
	char buf[1024];
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) { snprintf(out, len, "unreadable_%s", errno == ENOENT ? "missing" : "error"); return; }
	ssize_t n = read(fd, buf, sizeof buf - 1);
	close(fd);
	if (n <= 0) { snprintf(out, len, "empty"); return; }
	buf[n] = 0;
	size_t o = 0;
	for (char *line = strtok(buf, "\n"); line && o + 2 < len; line = strtok(NULL, "\n")) {
		if (line[0] == '-') continue; /* the ----- separator */
		char *colon = strstr(line, ": ");
		char word[160];
		if (colon) {
			*colon = 0;
			snprintf(word, sizeof word, "%s=%s", line, colon + 2);
		} else {
			snprintf(word, sizeof word, "%s", line);
		}
		for (char *p = word; *p; p++) if (*p == ' ' || *p == '\t') *p = '_';
		o += (size_t)snprintf(out + o, len - o, "%s%s", o ? " " : "", word);
	}
	if (o >= len) out[len - 1] = 0;
}

/* The mixer's and the kernel's sound lines: test-boot lines. */
#ifdef __linux__
/* Every mixer control of the card and its value, as name=value words (spaces in names as
 * '_'). Read only: the menu sets the path and the volume, before it asks for a clip. */
static void mixer_snapshot(unsigned card, char *out, size_t len)
{
	char dev[40];
	snprintf(dev, sizeof dev, "/dev/snd/controlC%u", card);
	int fd = open(dev, O_RDONLY | O_CLOEXEC);
	if (fd < 0) { snprintf(out, len, "error=%s", errno == ENOENT ? "no_control_device" : "cannot_open"); return; }
	struct snd_ctl_elem_list list;
	memset(&list, 0, sizeof list);
	if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_LIST, &list) < 0 || !list.count) {
		snprintf(out, len, "error=no_controls");
		close(fd);
		return;
	}
	unsigned n = list.count < 32 ? list.count : 32;
	struct snd_ctl_elem_id ids[32];
	memset(ids, 0, sizeof ids);
	list.space = n;
	list.pids = ids;
	if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_LIST, &list) < 0) { snprintf(out, len, "error=list"); close(fd); return; }
	size_t o = 0;
	out[0] = 0;
	for (unsigned i = 0; i < list.used && o + 2 < len; i++) {
		struct snd_ctl_elem_info info;
		struct snd_ctl_elem_value val;
		memset(&info, 0, sizeof info);
		memset(&val, 0, sizeof val);
		info.id = ids[i];
		val.id = ids[i];
		char name[48], v[96] = "?";
		snprintf(name, sizeof name, "%s", (const char *)ids[i].name);
		for (char *p = name; *p; p++) if (*p == ' ') *p = '_';
		if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_INFO, &info) == 0 && ioctl(fd, SNDRV_CTL_IOCTL_ELEM_READ, &val) == 0) {
			unsigned cnt = info.count < 4 ? info.count : 4;
			size_t vo = 0;
			v[0] = 0;
			for (unsigned k = 0; k < cnt && vo + 2 < sizeof v; k++) {
				const char *sep = k ? "," : "";
				if (info.type == SNDRV_CTL_ELEM_TYPE_ENUMERATED) {
					struct snd_ctl_elem_info e = info;
					e.value.enumerated.item = val.value.enumerated.item[k];
					if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_INFO, &e) == 0)
						vo += (size_t)snprintf(v + vo, sizeof v - vo, "%s%s", sep, e.value.enumerated.name);
					else
						vo += (size_t)snprintf(v + vo, sizeof v - vo, "%s#%u", sep, val.value.enumerated.item[k]);
				} else if (info.type == SNDRV_CTL_ELEM_TYPE_BOOLEAN || info.type == SNDRV_CTL_ELEM_TYPE_INTEGER) {
					vo += (size_t)snprintf(v + vo, sizeof v - vo, "%s%ld", sep, val.value.integer.value[k]);
				} else {
					vo += (size_t)snprintf(v + vo, sizeof v - vo, "%stype%d", sep, (int)info.type);
				}
			}
			if (vo >= sizeof v) v[sizeof v - 1] = 0;
		}
		for (char *p = v; *p; p++) if (*p == ' ') *p = '_';
		o += (size_t)snprintf(out + o, len - o, "%s%s=%s", o ? " " : "", name, v);
	}
	if (o >= len) out[len - 1] = 0;
	close(fd);
}
#else
static void mixer_snapshot(unsigned card, char *out, size_t len)
{
	(void)card;
	snprintf(out, len, "error=no_mixer_in_this_build");
}
#endif

/* Kernel messages about sound since `since_s` (printk seconds, close to CLOCK_MONOTONIC),
 * logged as audio_kernel_log, at most 10: ties a DMA or I2S message to the clip it came in.
 * A write that times out is reported by the kernel only with pcm_dbg (sound/core/pcm_lib.c),
 * not printed by default; the probes' blocked_ms and hw_ptr show that case. */
static void kernel_sound_lines(int gen, double since_s)
{
#ifdef __linux__
	static char buf[128 * 1024];
	int n = klogctl(3, buf, (int)sizeof buf - 1); /* SYSLOG_ACTION_READ_ALL */
	if (n <= 0) { say("l audio_kernel_log gen=%d unreadable=%s", gen, strerror(errno)); return; }
	buf[n] = 0;
	static const char *const keys[] = { "pcm", "snd", "sound", "i2s", "rk817", "asoc", "dma", "pl330", "underrun",
	                                    "write error", "codec", NULL };
	int shown = 0, matched = 0;
	for (char *line = strtok(buf, "\n"); line; line = strtok(NULL, "\n")) {
		char *ts = strchr(line, '[');
		double t = ts ? strtod(ts + 1, NULL) : 0;
		if (t < since_s) continue;
		char low[256];
		size_t k = 0;
		for (; line[k] && k < sizeof low - 1; k++) low[k] = (char)((line[k] >= 'A' && line[k] <= 'Z') ? line[k] + 32 : line[k]);
		low[k] = 0;
		int hit = 0;
		for (int i = 0; keys[i] && !hit; i++) hit = strstr(low, keys[i]) != NULL;
		if (!hit) continue;
		matched++;
		if (shown < 10) { shown++; say("l audio_kernel_log gen=%d %.300s", gen, line); }
	}
	say("l audio_kernel_log gen=%d matched=%d since_s=%.1f", gen, matched, since_s);
#else
	(void)gen;
	(void)since_s;
#endif
}

static double uptime_s(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec + ts.tv_nsec / 1e9;
}

#define WRITE_ERR_PREPARE 3 /* failed writes in a row before the PCM is prepared again */
#define WRITE_ERR_REOPEN 6  /* ... before it is closed and opened again */
#define WRITE_ERR_GIVE_UP 10 /* ... before the clip goes on without sound */

struct audio {
	pthread_t thread;
	int running;
	int stop;
	int gen;
	pthread_mutex_t m;
	pthread_cond_t cv;
	int16_t *ring; /* RING_FRAMES stereo frames */
	size_t head, len;
	struct pcmdev dev;
	uint64_t opened_ms;
	double opened_s;
	int probes; /* looks at the kernel's view of the stream so far */
	/* Under m: what the writer has done. */
	unsigned writes, errors, consec, recovered, starved, max_write_ms, xruns;
	unsigned long long frames;
	int peak;
	int dead;          /* given up: the clip goes on silent */
	uint64_t in_write_since; /* 0 when not in a write */
	char last_err[128];
	/* Under m, between the main thread and the sound thread: */
	int warm;              /* opened for the menu's warm-up ("P"), not yet a clip's */
	int from_warm;         /* the PCM was opened by a warm-up */
	int ready;             /* the PCM is open and prepared */
	const char *why;       /* why it stops */
	char in[96];           /* the clip's sound, for the open line */
	uint64_t clock0;       /* when the clip's first picture was shown (menu clock), 0 before */
	unsigned long long skip;    /* decoded frames to drop: the sound came late */
	unsigned long long skipped;
	int seam;              /* frames of fade-in left for the next frames pushed: a loop's start */
	uint64_t open_took;    /* the open and prepare, ms */
	/* The sound thread's own: */
	int fade_in;           /* frames of fade-in left */
	int ramped;            /* ramped to 0 before running dry; nothing written since */
	int16_t last[2];       /* the last frame written */
	char fade[16];         /* how the stop faded: rewind, append, none */
	int16_t hist[8192 * 2];  /* the last frames written, by their position since the prepare */
	int16_t tail[(4096 + 1024) * 2]; /* a stop's fade and zeros */
};

/* ---- sound (both devices): the PCM opened on the sound thread; fades; the warm-up ---- */
#define WARM_MS 2000      /* a warm-up the menu does not follow with a clip within this: closed */
#define FADE_FRAMES 441   /* 10 ms at 44.1 kHz: a stop's fade-out */
#define RAMP_FRAMES 220   /* 5 ms: the fade-in at a (re)start and a loop's seam, the ramp to 0 before running dry */
#define REWIND_KEEP 512   /* frames left to play before a stop's fade: sun6i-dma reports its position to a
                           * burst (drivers/dma/sun6i-dma.c:1381), the V4's pl330 its current address
                           * (Linux 4.4 pl330.c:2471-2489), so 11.6 ms is well ahead of it */
#define HIST_FRAMES 8192  /* the history kept for a stop's rewind: twice the buffer */
#define DRY_FRAMES 1536   /* fewer queued than this with nothing to write: ramp to 0 */
/* An open at least this slow powered the speaker up (the cold= field of audio_warm and audio_stats): with kernel
 * patch 2010 a cold open waits 50 ms or more in its msleep, a warm one
 * far less; 40 sits between the two. */
#define COLD_MS 40

/* One owner of the PCM at a time: a sound thread takes it before opening and gives it back after
 * closing, so that a new clip's thread waits, on its own thread, for an old one's fade and close
 * (or for a power-up that cannot be cut short) instead of being refused (-EBUSY). */
static int g_clip_has_sound(void);
static pthread_mutex_t g_dev_m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_dev_cv = PTHREAD_COND_INITIALIZER;
static int g_dev_busy;
static struct audio *g_warm; /* main thread's: a warm-up no clip has taken yet */
static uint64_t g_warm_until;

static int stopping(struct audio *a)
{
	pthread_mutex_lock(&a->m);
	int s = a->stop;
	pthread_mutex_unlock(&a->m);
	return s;
}

/* 0 when the PCM is this thread's, -1 if told to stop while waiting for it. */
static int dev_take(struct audio *a)
{
	pthread_mutex_lock(&g_dev_m);
	while (g_dev_busy) {
		pthread_mutex_unlock(&g_dev_m);
		if (stopping(a)) return -1;
		pthread_mutex_lock(&g_dev_m);
		struct timespec ts;
		clock_gettime(CLOCK_REALTIME, &ts);
		ts.tv_nsec += 20 * 1000000L;
		if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
		if (g_dev_busy) pthread_cond_timedwait(&g_dev_cv, &g_dev_m, &ts);
	}
	g_dev_busy = 1;
	pthread_mutex_unlock(&g_dev_m);
	return 0;
}

static void dev_give(void)
{
	pthread_mutex_lock(&g_dev_m);
	g_dev_busy = 0;
	pthread_cond_broadcast(&g_dev_cv);
	pthread_mutex_unlock(&g_dev_m);
}

/* Writes n frames: the fade-in first if one is due; keeps what was written by its position (for
 * a stop's rewind) and its last frame (for a ramp). */
static int snd_write(struct audio *a, int16_t *buf, unsigned n)
{
	/* A stream that has run dry (or was held up) starts again with these frames: they fade in. */
	if (a->dev.started) {
		long long q = pcmdev_delay(&a->dev);
		if (q == -EPIPE || q == -ESTRPIPE) a->fade_in = RAMP_FRAMES;
	}
	for (unsigned i = 0; i < n && a->fade_in > 0; i++, a->fade_in--) {
		int g = RAMP_FRAMES - a->fade_in;
		buf[2 * i] = (int16_t)(buf[2 * i] * g / RAMP_FRAMES);
		buf[2 * i + 1] = (int16_t)(buf[2 * i + 1] * g / RAMP_FRAMES);
	}
	int r = pcmdev_write(&a->dev, buf, n);
	if (r > 0) {
		unsigned long long end = a->dev.since_prepare;
		unsigned k = (unsigned long long)r < end ? (unsigned)r : (unsigned)end;
		for (unsigned j = 0; j < k; j++) {
			unsigned at = (unsigned)((end - k + j) % HIST_FRAMES);
			a->hist[2 * at] = buf[2 * (r - k + j)];
			a->hist[2 * at + 1] = buf[2 * (r - k + j) + 1];
		}
		a->last[0] = buf[2 * (r - 1)];
		a->last[1] = buf[2 * (r - 1) + 1];
		a->ramped = 0;
	}
	return r;
}

/* Nothing to write and the stream close to running dry: a 5 ms ramp from the last frame to 0, so
 * that the silence after it starts without an edge; what comes next fades in. */
static void snd_ramp_down(struct audio *a)
{
	for (int i = 0; i < RAMP_FRAMES; i++) {
		a->tail[2 * i] = (int16_t)(a->last[0] * (RAMP_FRAMES - 1 - i) / RAMP_FRAMES);
		a->tail[2 * i + 1] = (int16_t)(a->last[1] * (RAMP_FRAMES - 1 - i) / RAMP_FRAMES);
	}
	snd_write(a, a->tail, RAMP_FRAMES);
	a->ramped = 1;
	a->fade_in = RAMP_FRAMES;
}

/* Drops sound the picture has passed (under m). */
static void snd_skip(struct audio *a)
{
	while (a->skip && a->len) {
		size_t k = a->skip < a->len ? (size_t)a->skip : a->len;
		a->head = (a->head + k) % RING_FRAMES;
		a->len -= k;
		a->skip -= k;
		a->skipped += k;
	}
}

/* The writer: ring to PCM, with the fades. Until told to stop. */
static void snd_play(struct audio *a)
{
	int16_t chunk[1024 * 2];
	int wrote_any = 0, start_logged = 0;
	a->fade_in = RAMP_FRAMES; /* the stream's start */
	for (;;) {
		pthread_mutex_lock(&a->m);
		snd_skip(a);
		if (!a->stop && a->len == 0 && wrote_any && !a->dead) a->starved++;
		while (!a->stop && a->len == 0) {
			if (a->dev.started && wrote_any && !a->ramped && !a->dead) {
				struct timespec ts;
				clock_gettime(CLOCK_REALTIME, &ts);
				ts.tv_nsec += 10 * 1000000L;
				if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
				if (pthread_cond_timedwait(&a->cv, &a->m, &ts) == ETIMEDOUT && !a->stop && a->len == 0) {
					pthread_mutex_unlock(&a->m);
					long long q = pcmdev_delay(&a->dev);
					if (q >= 0 && q < DRY_FRAMES) snd_ramp_down(a);
					pthread_mutex_lock(&a->m);
				}
			} else {
				pthread_cond_wait(&a->cv, &a->m);
			}
			snd_skip(a);
		}
		if (a->stop) { pthread_mutex_unlock(&a->m); break; }
		size_t n = a->len < 1024 ? a->len : 1024;
		int peak = a->peak;
		for (size_t i = 0; i < n; i++) {
			size_t at = (a->head + i) % RING_FRAMES;
			chunk[2 * i] = a->ring[2 * at];
			chunk[2 * i + 1] = a->ring[2 * at + 1];
			int l = chunk[2 * i] < 0 ? -chunk[2 * i] : chunk[2 * i];
			int r = chunk[2 * i + 1] < 0 ? -chunk[2 * i + 1] : chunk[2 * i + 1];
			if (l > peak) peak = l;
			if (r > peak) peak = r;
		}
		a->head = (a->head + n) % RING_FRAMES;
		a->len -= n;
		a->peak = peak;
		int dead = a->dead;
		a->in_write_since = dead ? 0 : now_ms();
		pthread_cond_broadcast(&a->cv);
		pthread_mutex_unlock(&a->m);
		if (dead) continue; /* the main thread stops feeding the ring */

		uint64_t t0 = now_ms();
		int r = snd_write(a, chunk, (unsigned)n);
		unsigned ms = (unsigned)(now_ms() - t0);

		pthread_mutex_lock(&a->m);
		a->in_write_since = 0;
		a->writes++;
		a->xruns = pcmdev_xruns(&a->dev);
		if (ms > a->max_write_ms) a->max_write_ms = ms;
		if (r >= 0) {
			a->frames += (unsigned)r;
			a->consec = 0;
			wrote_any = 1;
			pthread_mutex_unlock(&a->m);
			if (a->writes == 1) TSAY("l audio_first_write gen=%d frames=%d ms=%u", a->gen, r, ms);
			if (a->dev.started && !start_logged) {
				start_logged = 1;
				TSAY("l audio_start gen=%d queued=%llu rc=%d", a->gen, a->dev.since_prepare, a->dev.start_rc);
			}
			if (!a->dev.started) start_logged = 0; /* prepared again after an underrun */
			continue;
		}
		unsigned errors = ++a->errors, consec = ++a->consec;
		snprintf(a->last_err, sizeof a->last_err, "%s", a->dev.err);
		pthread_mutex_unlock(&a->m);
		char err[128];
		snprintf(err, sizeof err, "%s", a->dev.err);
		for (char *p = err; *p; p++) if (*p == ' ') *p = '_';
		if (errors <= 5 || errors % 50 == 0)
			say("l audio_write_error gen=%d n=%u in_a_row=%u rc=%d errno=%s error=%s ms=%u", a->gen, errors, consec, r,
			    strerror(-r), err, ms);
		if (consec == WRITE_ERR_PREPARE) {
			int rc = pcmdev_prepare(&a->dev);
			say("l audio_recover gen=%d how=prepare rc=%d", a->gen, rc);
			a->recovered++;
			a->fade_in = RAMP_FRAMES;
		} else if (consec == WRITE_ERR_REOPEN) {
			char why[96] = "";
			pcmdev_close(&a->dev, 1);
			int rc = pcmdev_open(&a->dev, why, sizeof why);
			say("l audio_recover gen=%d how=reopen rc=%d%s%s", a->gen, rc, rc ? " why=" : "", rc ? why : "");
			a->recovered++;
			a->fade_in = RAMP_FRAMES;
			if (rc < 0) consec = WRITE_ERR_GIVE_UP;
		}
		if (consec >= WRITE_ERR_GIVE_UP) {
			pthread_mutex_lock(&a->m);
			a->dead = 1;
			a->head = a->len = 0;
			pthread_mutex_unlock(&a->m);
			say("l audio_off gen=%d why=write_errors errors=%u", a->gen, errors);
			continue;
		}
		usleep(5000);
	}
}

/* The stop, without an edge. What is queued and not played is taken back, all but
 * REWIND_KEEP frames; from there the same frames again, faded to 0 over 10 ms, then zeros; when
 * that has played (about 32 ms), the stream is dropped and closed. If nothing can be taken back,
 * the fade goes after what is queued (up to about 105 ms). Either way the PCM's silence fill keeps
 * old frames out after it. The main thread never waits for this. */
static void snd_fade_close(struct audio *a)
{
	const char *how = "none";
	long long q = a->dead || !a->dev.started ? -1 : pcmdev_delay(&a->dev);
	if (q >= 0) {
		unsigned long long r = 0;
		unsigned n;
		uint64_t wait_frames;
		if (q > REWIND_KEEP + FADE_FRAMES)
			r = pcmdev_rewind(&a->dev, (unsigned long long)(q > 4096 ? 4096 : q) - REWIND_KEEP);
		if (r >= FADE_FRAMES) {
			unsigned long long pos = a->dev.since_prepare;
			n = (unsigned)r;
			for (unsigned i = 0; i < n; i++) {
				unsigned at = (unsigned)((pos + i) % HIST_FRAMES);
				int g = i < FADE_FRAMES ? FADE_FRAMES - 1 - (int)i : 0;
				a->tail[2 * i] = (int16_t)(a->hist[2 * at] * g / FADE_FRAMES);
				a->tail[2 * i + 1] = (int16_t)(a->hist[2 * at + 1] * g / FADE_FRAMES);
			}
			wait_frames = (uint64_t)q - r + FADE_FRAMES;
			how = "rewind";
		} else {
			/* The next frames of the ring, faded; or, with fewer left, a ramp from the last frame. */
			pthread_mutex_lock(&a->m);
			int have = a->len >= FADE_FRAMES && !a->ramped;
			for (unsigned i = 0; have && i < FADE_FRAMES; i++) {
				size_t at = (a->head + i) % RING_FRAMES;
				a->tail[2 * i] = a->ring[2 * at];
				a->tail[2 * i + 1] = a->ring[2 * at + 1];
			}
			pthread_mutex_unlock(&a->m);
			for (unsigned i = 0; i < FADE_FRAMES; i++) {
				int g = FADE_FRAMES - 1 - (int)i;
				int16_t l = have ? a->tail[2 * i] : a->last[0], rr = have ? a->tail[2 * i + 1] : a->last[1];
				a->tail[2 * i] = (int16_t)(l * g / FADE_FRAMES);
				a->tail[2 * i + 1] = (int16_t)(rr * g / FADE_FRAMES);
			}
			n = FADE_FRAMES;
			wait_frames = (uint64_t)q + FADE_FRAMES;
			how = "append";
		}
		memset(a->tail + 2 * n, 0, 1024 * 2 * sizeof a->tail[0]); /* zeros after it, silence fill or not */
		a->fade_in = 0;
		pcmdev_write(&a->dev, a->tail, n + 1024);
		uint64_t ms = wait_frames * 1000 / AUDIO_RATE + 10;
		usleep((useconds_t)(ms > 200 ? 200 : ms) * 1000u);
	}
	snprintf(a->fade, sizeof a->fade, "%s", how);
	pcmdev_close(&a->dev, 1);
}

/* The sound thread of a clip or a warm-up: takes the PCM, opens and prepares it (the speaker's
 * power-up, 50 ms when it was down, falls here and nowhere else), waits for a clip if it is a
 * warm-up, drops the sound the picture has passed, plays, fades out, closes, logs, frees itself. */
static void *snd_main(void *arg)
{
	struct audio *a = arg;
	char why[96] = "";
	int taken = dev_take(a) == 0, rc = -1;
	uint64_t t0 = now_ms();
	if (taken) {
		if (g_testlog && !a->dev.fake) {
			char mix[1200];
			mixer_snapshot(a->dev.card, mix, sizeof mix);
			say("l audio_mixer gen=%d card=%u %s", a->gen, a->dev.card, mix);
		}
		rc = pcmdev_open(&a->dev, why, sizeof why);
	}
	uint64_t ms = now_ms() - t0;
	pthread_mutex_lock(&a->m);
	a->open_took = ms;
	if (rc == 0) {
		a->ready = 1;
		a->opened_ms = now_ms();
		a->opened_s = uptime_s();
	} else {
		a->dead = 1;
		a->head = a->len = 0;
	}
	int gen = a->gen;
	pthread_mutex_unlock(&a->m);
	if (a->from_warm && taken) /* also when a clip took it while it was opening */
		TSAY("l audio_warm gen=%d ms=%llu cold=%d%s%s", gen, (unsigned long long)ms, ms >= COLD_MS, rc ? " error=" : "",
		     rc ? why : "");

	pthread_mutex_lock(&a->m);
	while (a->warm && !a->stop) pthread_cond_wait(&a->cv, &a->m);
	int stop = a->stop, clip = !a->warm;
	char in[96];
	snprintf(in, sizeof in, "%s", a->in);
	gen = a->gen;
	if (!stop && rc == 0 && a->clock0) {
		uint64_t now = now_ms();
		a->skip = now > a->clock0 ? (now - a->clock0) * AUDIO_RATE / 1000 : 0;
	}
	pthread_mutex_unlock(&a->m);
	if (clip && taken) {
		if (rc == 0) {
			char desc[256];
			pcmdev_describe(&a->dev, desc, sizeof desc);
			say("l audio_open gen=%d %s ms=%llu in=%s warm=%d", gen, desc, (unsigned long long)ms, in, a->from_warm);
		} else {
			say("l audio_open gen=%d card=%u device=%u ms=%llu error=%s", gen, a->dev.card, a->dev.device,
			    (unsigned long long)ms, why);
		}
	}
	if (rc == 0 && !stop) snd_play(a);
	if (rc == 0) snd_fade_close(a);
	if (taken) dev_give();
	if (clip && taken) {
		char err[128];
		snprintf(err, sizeof err, "%s", a->last_err[0] ? a->last_err : rc ? why : "none");
		for (char *p = err; *p; p++) if (*p == ' ') *p = '_';
		pthread_mutex_lock(&a->m);
		const char *w = a->why;
		pthread_mutex_unlock(&a->m);
		say("l audio_stats gen=%d writes=%u frames=%llu played_ms=%llu errors=%u xruns=%u starved=%u recovered=%u peak=%d "
		    "max_write_ms=%u dead=%d last_error=%s why=%s open_ms=%llu cold=%d warm=%d late_ms=%llu fade=%s", gen, a->writes,
		    a->frames, a->frames * 1000ull / AUDIO_RATE, a->errors, pcmdev_xruns(&a->dev), a->starved, a->recovered, a->peak,
		    a->max_write_ms, a->dead, err, w ? w : "-", (unsigned long long)a->open_took, a->open_took >= COLD_MS,
		    a->from_warm, a->skipped * 1000ull / AUDIO_RATE, a->fade[0] ? a->fade : "none");
		if (g_testlog && !a->dev.fake && rc == 0) kernel_sound_lines(gen, a->opened_s - 1.0);
	}
	/* Freed only after the stop: until then the clip (or the warm-up) still holds it, also after a
	 * failed open, when the clip goes on silent and still asks audio_dead(). */
	pthread_mutex_lock(&a->m);
	while (!a->stop) pthread_cond_wait(&a->cv, &a->m);
	pthread_mutex_unlock(&a->m);
	pthread_mutex_destroy(&a->m);
	pthread_cond_destroy(&a->cv);
	free(a->ring);
	free(a);
	return NULL;
}

static struct audio *snd_new(int gen, int warm, const char *in)
{
	struct audio *a = calloc(1, sizeof *a);
	if (!a) return NULL;
	a->gen = gen;
	a->warm = a->from_warm = warm;
	snprintf(a->in, sizeof a->in, "%s", in);
	pcmdev_spec(&a->dev);
	a->ring = malloc(RING_FRAMES * 2 * sizeof(int16_t));
	if (!a->ring) { free(a); return NULL; }
	pthread_mutex_init(&a->m, NULL);
	pthread_cond_init(&a->cv, NULL);
	pthread_attr_t at;
	pthread_attr_init(&at);
	pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
	pthread_attr_setstacksize(&at, 256 * 1024);
	int err = pthread_create(&a->thread, &at, snd_main, a);
	pthread_attr_destroy(&at);
	if (err) {
		pthread_mutex_destroy(&a->m);
		pthread_cond_destroy(&a->cv);
		free(a->ring);
		free(a);
		return NULL;
	}
	a->running = 1;
	return a;
}

/* A clip's sound: the warm-up's PCM if the menu asked for one, else a new sound thread that opens
 * it. Never waits: the picture starts at once and the sound joins when the PCM is ready.
 * NULL (why set) only without memory. in: the clip's sound, for the log. */
static struct audio *audio_start(int gen, const char *in, char *why, size_t whylen)
{
	struct audio *a = g_warm;
	if (a) {
		g_warm = NULL;
		pthread_mutex_lock(&a->m);
		a->gen = gen;
		a->warm = 0;
		snprintf(a->in, sizeof a->in, "%s", in);
		pthread_cond_broadcast(&a->cv);
		pthread_mutex_unlock(&a->m);
		return a;
	}
	a = snd_new(gen, 0, in);
	if (!a) snprintf(why, whylen, "no_memory");
	return a;
}

/* "P <gen>": the menu's warm-up at the start of the wait before a clip with sound. The PCM
 * is opened and prepared now, so that the speaker's power-up falls in the wait; a clip within
 * WARM_MS takes it, else it is closed (the speaker then stays up for the kernel's 5 s). Asked
 * again while one is open: only its time is renewed. */
static void audio_warm_ask(int gen)
{
	g_warm_until = now_ms() + WARM_MS;
	if (g_warm) return;
	if (g_clip_has_sound()) return;
	g_warm = snd_new(gen, 1, "warm");
}

/* The clip's first picture is on screen: the sound's clock starts there. */
static void audio_clock(struct audio *a, uint64_t t)
{
	pthread_mutex_lock(&a->m);
	if (!a->clock0) a->clock0 = t;
	pthread_mutex_unlock(&a->m);
}

/* A loop's seam: what is still in the ring of the old loop's end fades out, the new loop's start
 * fades in. */
static void audio_seam(struct audio *a)
{
	pthread_mutex_lock(&a->m);
	size_t k = a->len < RAMP_FRAMES ? a->len : RAMP_FRAMES;
	for (size_t i = 0; i < k; i++) {
		size_t at = (a->head + a->len - k + i) % RING_FRAMES;
		int g = (int)(k - 1 - i);
		a->ring[2 * at] = (int16_t)(a->ring[2 * at] * g / (int)k);
		a->ring[2 * at + 1] = (int16_t)(a->ring[2 * at + 1] * g / (int)k);
	}
	a->seam = RAMP_FRAMES;
	pthread_mutex_unlock(&a->m);
}

static int audio_dead(struct audio *a)
{
	pthread_mutex_lock(&a->m);
	int d = a->dead;
	pthread_mutex_unlock(&a->m);
	return d;
}

static size_t audio_space(struct audio *a)
{
	pthread_mutex_lock(&a->m);
	size_t s = a->dead ? 0 : RING_FRAMES - a->len;
	pthread_mutex_unlock(&a->m);
	return s;
}

static void audio_push(struct audio *a, const int16_t *pcm, size_t frames)
{
	pthread_mutex_lock(&a->m);
	if (a->dead) frames = 0;
	if (frames > RING_FRAMES - a->len) frames = RING_FRAMES - a->len;
	for (size_t i = 0; i < frames; i++) {
		size_t at = (a->head + a->len + i) % RING_FRAMES;
		a->ring[2 * at] = pcm[2 * i];
		a->ring[2 * at + 1] = pcm[2 * i + 1];
		if (a->seam > 0) { /* a loop's start fades in (audio_seam) */
			int g = RAMP_FRAMES - a->seam--;
			a->ring[2 * at] = (int16_t)(a->ring[2 * at] * g / RAMP_FRAMES);
			a->ring[2 * at + 1] = (int16_t)(a->ring[2 * at + 1] * g / RAMP_FRAMES);
		}
	}
	a->len += frames;
	pthread_cond_broadcast(&a->cv);
	pthread_mutex_unlock(&a->m);
}

/* After 1 s and 3 s of sound: the writer's counts, and the kernel's view of the stream
 * (state, hw_ptr against appl_ptr, the refined hw_params). A stream that is RUNNING with a
 * moving hw_ptr and a peak above 0 is reaching the codec. Main thread. Test-boot lines. */
static void audio_probe(struct audio *a)
{
	static const unsigned at_ms[] = { 1000, 3000 };
	if (a->probes >= 2) return;
	if (!g_testlog) return; /* a diagnostic: with pp_testlog only, and none of its reads */
	pthread_mutex_lock(&a->m);
	int ready = a->ready;
	pthread_mutex_unlock(&a->m);
	if (!ready) return; /* the sound thread has not opened the PCM yet */
	uint64_t since = now_ms() - a->opened_ms;
	if (since < at_ms[a->probes]) return;
	a->probes++;
	pthread_mutex_lock(&a->m);
	unsigned writes = a->writes, errors = a->errors, starved = a->starved, xruns = a->xruns;
	unsigned long long frames = a->frames;
	int peak = a->peak, dead = a->dead;
	unsigned blocked = a->in_write_since ? (unsigned)(now_ms() - a->in_write_since) : 0;
	size_t ring = a->len;
	pthread_mutex_unlock(&a->m);
	say("l audio_probe gen=%d after_ms=%llu writes=%u frames=%llu errors=%u xruns=%u starved=%u ring=%zu peak=%d "
	    "blocked_ms=%u dead=%d", a->gen, (unsigned long long)since, writes, frames, errors, xruns,
	    starved, ring, peak, blocked, dead);
	/* A PCM plays in real time: more than that plus a buffer or two written means the writes
	 * are not reaching a running stream (the stale appl_ptr fault above). */
	unsigned long long most = since * AUDIO_RATE / 1000 + 3 * 4096;
	if (frames > most)
		say("l audio_not_playing gen=%d frames=%llu most=%llu: the PCM takes writes faster than it plays", a->gen,
		    frames, most);
	char path[96], flat[900];
	if (a->dev.fake) {
		pcmdev_fake_status(&a->dev, flat, sizeof flat);
		say("l audio_kernel_status gen=%d %s", a->gen, flat);
		return;
	}
	snprintf(path, sizeof path, "/proc/asound/card%u/pcm%up/sub0/status", a->dev.card, a->dev.device);
	proc_flat(path, flat, sizeof flat);
	say("l audio_kernel_status gen=%d %s", a->gen, flat);
	if (a->probes == 1) {
		snprintf(path, sizeof path, "/proc/asound/card%u/pcm%up/sub0/hw_params", a->dev.card, a->dev.device);
		proc_flat(path, flat, sizeof flat);
		say("l audio_kernel_hw_params gen=%d %s", a->gen, flat);
	}
}

/* Tells the sound thread to stop: it fades out, closes, logs the totals and frees it. Never waits. */
static void audio_stop(struct audio *a, const char *why)
{
	if (!a) return;
	pthread_mutex_lock(&a->m);
	a->stop = 1;
	a->why = why;
	pthread_cond_broadcast(&a->cv);
	pthread_mutex_unlock(&a->m);
}

/* ---- clips ---- */

struct pktq {
	AVPacket *p[AQ_MAX];
	int head, n, cap;
};

static int q_push(struct pktq *q, AVPacket *pkt)
{
	if (q->n >= q->cap) return -1;
	AVPacket *c = av_packet_alloc();
	if (!c) return -1;
	av_packet_move_ref(c, pkt);
	q->p[(q->head + q->n) % q->cap] = c;
	q->n++;
	return 0;
}

static AVPacket *q_pop(struct pktq *q)
{
	if (!q->n) return NULL;
	AVPacket *p = q->p[q->head];
	q->head = (q->head + 1) % q->cap;
	q->n--;
	return p;
}

static void q_clear(struct pktq *q)
{
	AVPacket *p;
	while ((p = q_pop(q))) av_packet_free(&p);
	q->head = 0;
}

struct clip {
	int active, gen, maxw, maxh;
	AVFormatContext *fmt;
	AVCodecContext *vc, *ac;
	int vs, as;
	struct SwsContext *sws;
	struct SwrContext *swr;
	struct audio *audio;
	AVFrame *frame, *aframe;
	AVPacket *pkt;
	struct pktq vq, aq;
	int have_frame, eof, draining, loops;
	int once;   /* played once: its end stops it (no loop) */
	int volume; /* its sound, percent of the file's */
	int ow, oh;
	double tb_ms, frame_ms;
	int64_t pts0;
	int anchored;
	unsigned since_anchor; /* frames since pts0, for a clip without timestamps */
	uint64_t t0, last_due, opened_at;
	unsigned shown, dropped, late_max, adec_errors;
	uint64_t decode_us, decoded;
	int slow;
};

static struct clip g_clip;
static int g_clip_has_sound(void) { return g_clip.active && g_clip.audio; }

static void clip_close(struct clip *c, const char *why)
{
	if (!c->active) return;
	if (why) {
		say("l video_stats gen=%d shown=%u dropped=%u loops=%d late_max_ms=%u decode_avg_us=%llu why=%s", c->gen,
		    c->shown, c->dropped, c->loops, c->late_max,
		    c->decoded ? (unsigned long long)(c->decode_us / c->decoded) : 0ULL, why);
	}
	audio_stop(c->audio, why);
	q_clear(&c->vq);
	q_clear(&c->aq);
	sws_freeContext(c->sws);
	swr_free(&c->swr);
	avcodec_free_context(&c->vc);
	avcodec_free_context(&c->ac);
	avformat_close_input(&c->fmt);
	av_frame_free(&c->frame);
	av_frame_free(&c->aframe);
	av_packet_free(&c->pkt);
	memset(c, 0, sizeof *c);
	cover_pause(0);
}

static int threads_for_video(void)
{
	const char *t = getenv("PP_MEDIA_THREADS");
	int n = t ? atoi(t) : 2; /* two of the four A35 cores at most; the menu keeps one */
	return n < 1 ? 1 : n > 4 ? 4 : n;
}

/* Opens a clip. Returns 0, or -1 with why set. sound is what the 'i' line says about sound. */
static int clip_open(struct clip *c, int gen, const char *path, int maxw, int maxh, int want_audio, int once, int volume,
                     char *why, size_t whylen, char *sound, size_t soundlen)
{
	memset(c, 0, sizeof *c);
	c->gen = gen;
	c->once = once;
	c->volume = volume < 0 ? 0 : volume > 100 ? 100 : volume;
	c->maxw = maxw;
	c->maxh = maxh;
	c->vs = c->as = -1;
	c->vq.cap = VQ_MAX;
	c->aq.cap = AQ_MAX;
	c->active = 1;
	cover_pause(1); /* the clip has the CPU and the card; a cover under way finishes */
	c->opened_at = now_ms();
	snprintf(sound, soundlen, "off");
	__atomic_store_n(&g_fflog_left, FFLOG_PER_CLIP, __ATOMIC_RELAXED);
	if (access(path, R_OK) < 0) { snprintf(why, whylen, "%s", errno == ENOENT ? "missing" : "cannot_open"); return -1; }
	int err = avformat_open_input(&c->fmt, path, NULL, NULL);
	if (err < 0) { snprintf(why, whylen, "open_%.60s", errtext(err)); return -1; }
	if ((err = avformat_find_stream_info(c->fmt, NULL)) < 0) { snprintf(why, whylen, "probe_%.60s", errtext(err)); return -1; }
	const AVCodec *vcodec = NULL, *acodec = NULL;
	c->vs = av_find_best_stream(c->fmt, AVMEDIA_TYPE_VIDEO, -1, -1, &vcodec, 0);
	if (c->vs < 0 || !vcodec) { snprintf(why, whylen, "no_supported_video"); return -1; }
	AVStream *vst = c->fmt->streams[c->vs];
	if (!(c->vc = avcodec_alloc_context3(vcodec))) { snprintf(why, whylen, "no_memory"); return -1; }
	avcodec_parameters_to_context(c->vc, vst->codecpar);
	c->vc->thread_count = threads_for_video();
	c->vc->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
	if ((err = avcodec_open2(c->vc, vcodec, NULL)) < 0) { snprintf(why, whylen, "video_decoder_%.60s", errtext(err)); return -1; }
	c->tb_ms = av_q2d(vst->time_base) * 1000.0;
	AVRational fr = vst->avg_frame_rate.num ? vst->avg_frame_rate : vst->r_frame_rate;
	c->frame_ms = fr.num > 0 && fr.den > 0 ? 1000.0 * fr.den / fr.num : 1000.0 / 30;
	if (c->frame_ms < 8) c->frame_ms = 8;
	fit(c->vc->width, c->vc->height, maxw, maxh, &c->ow, &c->oh);
	for (unsigned i = 0; i < c->fmt->nb_streams; i++)
		if ((int)i != c->vs) c->fmt->streams[i]->discard = AVDISCARD_ALL;

	const char *aname = "none";
	if (want_audio) {
		c->as = av_find_best_stream(c->fmt, AVMEDIA_TYPE_AUDIO, -1, c->vs, &acodec, 0);
		if (c->as >= 0 && acodec) {
			aname = acodec->name;
			AVStream *ast = c->fmt->streams[c->as];
			char awhy[96] = "";
			c->ac = avcodec_alloc_context3(acodec);
			if (c->ac && avcodec_parameters_to_context(c->ac, ast->codecpar) >= 0 && avcodec_open2(c->ac, acodec, NULL) >= 0) {
				AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
				char in[96];
				const char *sf = av_get_sample_fmt_name(c->ac->sample_fmt);
				snprintf(in, sizeof in, "%s/%d/%dch/%s", acodec->name, c->ac->sample_rate, c->ac->ch_layout.nb_channels,
				         sf ? sf : "?");
				if (swr_alloc_set_opts2(&c->swr, &stereo, AV_SAMPLE_FMT_S16, AUDIO_RATE, &c->ac->ch_layout,
				                        c->ac->sample_fmt, c->ac->sample_rate, 0, NULL) >= 0 && swr_init(c->swr) >= 0)
					c->audio = audio_start(gen, in, awhy, sizeof awhy);
				else
					snprintf(awhy, sizeof awhy, "resampler");
			} else {
				snprintf(awhy, sizeof awhy, "audio_decoder");
			}
			if (c->audio) {
				ast->discard = AVDISCARD_DEFAULT;
				snprintf(sound, soundlen, "on");
			} else {
				snprintf(sound, soundlen, "%s", awhy);
				avcodec_free_context(&c->ac);
				swr_free(&c->swr);
				c->as = -1;
			}
		} else {
			c->as = -1;
			snprintf(sound, soundlen, "none_in_file");
		}
	}
	if (!(c->frame = av_frame_alloc()) || !(c->aframe = av_frame_alloc()) || !(c->pkt = av_packet_alloc())) {
		snprintf(why, whylen, "no_memory");
		return -1;
	}
	c->sws = sws_getContext(c->vc->width, c->vc->height, c->vc->pix_fmt, c->ow, c->oh, AV_PIX_FMT_BGRA, SWS_BILINEAR,
	                        NULL, NULL, NULL);
	if (!c->sws) { snprintf(why, whylen, "scaler"); return -1; }
	say("i %d %d %d %d %s %s %s", gen, c->ow, c->oh, (int)(100000.0 / c->frame_ms), vcodec->name, aname, sound);
	return 0;
}

/* Back to the start, for the next loop. */
static int clip_rewind(struct clip *c)
{
	AVStream *vst = c->fmt->streams[c->vs];
	int64_t start = vst->start_time == AV_NOPTS_VALUE ? 0 : vst->start_time;
	if (av_seek_frame(c->fmt, c->vs, start, AVSEEK_FLAG_BACKWARD) < 0) return -1;
	avcodec_flush_buffers(c->vc);
	if (c->ac) avcodec_flush_buffers(c->ac);
	q_clear(&c->vq);
	q_clear(&c->aq);
	c->eof = c->draining = 0;
	c->anchored = 0; /* the next frame follows on from the last one shown */
	c->loops++;
	if (c->audio) audio_seam(c->audio);
	return 0;
}

static void fill_queues(struct clip *c)
{
	while (!c->eof && c->vq.n < c->vq.cap && c->aq.n < c->aq.cap) {
		int err = av_read_frame(c->fmt, c->pkt);
		if (err < 0) { c->eof = 1; break; }
		if (c->pkt->stream_index == c->vs) q_push(&c->vq, c->pkt);
		else if (c->pkt->stream_index == c->as) q_push(&c->aq, c->pkt);
		av_packet_unref(c->pkt);
	}
}

static void decode_audio(struct clip *c)
{
	if (!c->audio || c->as < 0) return;
	if (audio_dead(c->audio)) {
		/* The writer gave up: stop reading sound, so that the video's read-ahead never waits
		 * on a full sound queue. */
		c->fmt->streams[c->as]->discard = AVDISCARD_ALL;
		c->as = -1;
		q_clear(&c->aq);
		return;
	}
	int16_t out[4096 * 2];
	{ /* Tests only: PP_MEDIA_TEST_AUDIO_GAP=<from_ms>:<ms> decodes no sound for that long, from that
	   * long after the clip's open, so that the PCM runs dry while the writer runs. */
		const char *g = getenv("PP_MEDIA_TEST_AUDIO_GAP");
		unsigned from, len;
		if (g && sscanf(g, "%u:%u", &from, &len) == 2) {
			uint64_t t = now_ms() - c->opened_at;
			if (t >= from && t < (uint64_t)from + len) return;
		}
	}
	while (c->aq.n && audio_space(c->audio) >= 4096) {
		AVPacket *p = q_pop(&c->aq);
		int err = avcodec_send_packet(c->ac, p);
		av_packet_free(&p);
		if (err < 0) {
			if (++c->adec_errors <= 3) say("l audio_decode_error gen=%d n=%u error=%.60s", c->gen, c->adec_errors, errtext(err));
			continue;
		}
		while (avcodec_receive_frame(c->ac, c->aframe) == 0) {
			uint8_t *o[1] = { (uint8_t *)out };
			int got = swr_convert(c->swr, o, 4096, (const uint8_t **)c->aframe->extended_data, c->aframe->nb_samples);
			if (got > 0 && c->volume < 100)
				for (int i = 0; i < got * 2; i++) out[i] = (int16_t)(out[i] * c->volume / 100);
			if (got > 0) audio_push(c->audio, out, (size_t)got);
			else if (got < 0 && ++c->adec_errors <= 3) say("l audio_decode_error gen=%d n=%u resample=%.60s", c->gen, c->adec_errors, errtext(got));
			av_frame_unref(c->aframe);
		}
	}
}

/* The next decoded frame into c->frame. 1 when there is one, 0 when more input is needed,
 * -1 at the end of the clip (played once, or a failed rewind) or a decoder error. */
static int next_frame(struct clip *c)
{
	for (;;) {
		uint64_t t0 = now_us();
		int r = avcodec_receive_frame(c->vc, c->frame);
		c->decode_us += now_us() - t0;
		if (r == 0) { c->decoded++; return 1; }
		if (r == AVERROR(EAGAIN)) {
			AVPacket *p = q_pop(&c->vq);
			if (p) {
				t0 = now_us();
				avcodec_send_packet(c->vc, p);
				c->decode_us += now_us() - t0;
				av_packet_free(&p);
				continue;
			}
			if (c->eof && !c->draining) { avcodec_send_packet(c->vc, NULL); c->draining = 1; continue; }
			return 0;
		}
		if (r == AVERROR_EOF) {
			if (c->once || clip_rewind(c) < 0) return -1;
			fill_queues(c);
			continue;
		}
		return -1;
	}
}

/* One step: read ahead, decode sound, and show the next frame if its time has come. Returns
 * the milliseconds until something is due, 0 to run again at once, or -1 to wait for the
 * menu; *stopped set when the clip has ended. */
static int clip_step(struct clip *c, int *stopped)
{
	*stopped = 0;
	fill_queues(c);
	decode_audio(c);
	if (c->audio) audio_probe(c->audio);
	if (!c->have_frame) {
		int r = next_frame(c);
		if (r < 0) { *stopped = 1; return -1; }
		if (r == 0) return c->eof ? 0 : 5;
		c->have_frame = 1;
	}
	int64_t pts = c->frame->best_effort_timestamp;
	uint64_t now = now_ms();
	if (!c->anchored) {
		c->pts0 = pts == AV_NOPTS_VALUE ? 0 : pts;
		c->t0 = c->last_due ? c->last_due + (uint64_t)c->frame_ms : now;
		c->anchored = 1;
		c->since_anchor = 0;
	}
	double rel = pts == AV_NOPTS_VALUE ? c->since_anchor * c->frame_ms : (double)(pts - c->pts0) * c->tb_ms;
	if (rel < 0) rel = 0;
	uint64_t due = c->t0 + (uint64_t)rel;
	if (now + 1 < due) return (int)(due - now);
	unsigned late = now > due ? (unsigned)(now - due) : 0; /* due 1 ms ahead is on time, not 4294967295 ms late */
	if (late > c->late_max) c->late_max = late;
	if (late > LATE_DROP_FRAMES * c->frame_ms && c->shown) {
		/* Behind: drop it, and after a few, skip the loop filter (a softer picture, much less
		 * work in H.264). */
		c->dropped++;
		c->since_anchor++;
		c->last_due = due;
		c->have_frame = 0;
		av_frame_unref(c->frame);
		if (++c->slow == 8) {
			c->vc->skip_loop_filter = AVDISCARD_ALL;
			say("l video_slow gen=%d late_ms=%u: loop filter off", c->gen, late);
		}
		return 0;
	}
	int s = free_slot();
	if (s < 0) return -1; /* the menu still has every slot: its "K" wakes the helper */
	uint8_t *planes[4] = { (uint8_t *)slot_px(s), NULL, NULL, NULL };
	int strides[4] = { c->ow * 4, 0, 0, 0 };
	uint64_t t0 = now_us();
	sws_scale(c->sws, (const uint8_t *const *)c->frame->data, c->frame->linesize, 0, c->vc->height, planes, strides);
	c->decode_us += now_us() - t0;
	av_frame_unref(c->frame);
	c->have_frame = 0;
	c->last_due = due;
	c->since_anchor++;
	g_slot_busy[s] = 1;
	say("v %d %d %d %d %u %u", c->gen, s, c->ow, c->oh, c->shown, c->dropped);
	if (c->shown == 0) say("l video_first_frame gen=%d ms_since_open=%llu", c->gen, (unsigned long long)(now_ms() - c->opened_at));
	if (c->shown == 0 && c->audio) audio_clock(c->audio, now_ms());
	c->shown++;
	return 0;
}

/* ---- the server ---- */

struct art_req {
	int id, w, h;
	char path[MEDIA_LINE_MAX];
};

static struct art_req g_art[ART_QUEUE_MAX];
static int g_art_n;

static void art_queue(int id, int w, int h, int urgent, const char *path)
{
	struct art_req r = { id, w, h, "" };
	snprintf(r.path, sizeof r.path, "%s", path);
	if (g_art_n == ART_QUEUE_MAX) {
		say("a %d - 0 0 0 0 queue_full", g_art[g_art_n - 1].id);
		g_art_n--;
	}
	if (urgent) {
		memmove(g_art + 1, g_art, (size_t)g_art_n * sizeof *g_art);
		g_art[0] = r;
	} else {
		g_art[g_art_n] = r;
	}
	g_art_n++;
}

static void art_one(void)
{
	int s = free_slot();
	if (s < 0 || !g_art_n) return;
	struct art_req r = g_art[0];
	memmove(g_art, g_art + 1, (size_t)--g_art_n * sizeof *g_art);
	char why[64] = "";
	int w = 0, h = 0, alpha = 0;
	uint64_t t0 = now_ms();
	if (decode_picture(r.path, r.w, r.h, slot_px(s), &w, &h, &alpha, why, sizeof why) < 0) {
		say("a %d - 0 0 0 %llu %s", r.id, (unsigned long long)(now_ms() - t0), why);
		return;
	}
	g_slot_busy[s] = 1;
	say("a %d %d %d %d %d %llu", r.id, s, w, h, alpha, (unsigned long long)(now_ms() - t0));
}

static void command(char *line)
{
	char *tab = strchr(line, '\t');
	const char *path = "";
	if (tab) { *tab = 0; path = tab + 1; }
	int a = 0, b = 0, c = 0, d = 0;
	switch (line[0]) {
	case 'A':
		if (sscanf(line + 1, "%d %d %d %d", &a, &b, &c, &d) == 4 && *path) art_queue(a, b, c, d, path);
		break;
	case 'X':
		for (int i = 0; i < g_art_n; i++) say("a %d - 0 0 0 0 dropped", g_art[i].id);
		g_art_n = 0;
		break;
	case 'V': {
		int once, volume;
		if (sscanf(line + 1, "%d %d %d %d %d %d", &a, &b, &c, &d, &once, &volume) == 6 && *path) {
			char why[128] = "", sound[64] = "";
			clip_close(&g_clip, "replaced");
			if (clip_open(&g_clip, a, path, b, c, d, once, volume, why, sizeof why, sound, sizeof sound) < 0) {
				say("e %d %s", a, why);
				clip_close(&g_clip, NULL);
			}
		}
		break;
	}
	case 'S':
		if (sscanf(line + 1, "%d", &a) == 1 && g_clip.active && g_clip.gen == a) clip_close(&g_clip, "stop");
		break;
	case 'K':
		if (sscanf(line + 1, "%d", &a) == 1 && a >= 0 && a < MEDIA_SLOTS) g_slot_busy[a] = 0;
		break;
	case 'P':
		if (sscanf(line + 1, "%d", &a) == 1) audio_warm_ask(a);
		break;
	case 'C':
		cover_command(line + 1, tab ? tab + 1 : NULL);
		break;
	case 'Q':
		clip_close(&g_clip, "quit");
		exit(0);
	default:
		break;
	}
}

static int serve(const char *shm_path)
{
	int fd = open(shm_path, O_RDWR | O_CLOEXEC);
	if (fd < 0) { fprintf(stderr, "pp-media: %s: %s\n", shm_path, strerror(errno)); return 1; }
	g_shm = mmap(NULL, MEDIA_SHM_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	close(fd);
	if (g_shm == MAP_FAILED) { fprintf(stderr, "pp-media: mmap: %s\n", strerror(errno)); return 1; }
	fcntl(0, F_SETFL, fcntl(0, F_GETFL) | O_NONBLOCK);
	say("R %s", PP_VERSION_TEXT);

	static char in[MEDIA_LINE_MAX * 8];
	size_t used = 0;
	for (;;) {
		int timeout = -1;
		int art_ready = g_art_n && free_slot() >= 0;
		if (art_ready) timeout = 0; /* a picture first, then the clip */
		int clip_wait = -1;
		if (g_clip.active && !art_ready) {
			int stopped = 0;
			clip_wait = clip_step(&g_clip, &stopped);
			if (stopped) {
				int gen = g_clip.gen;
				clip_close(&g_clip, "ended");
				say("e %d ended", gen);
				clip_wait = -1;
			}
		}
		if (clip_wait >= 0 && (timeout < 0 || clip_wait < timeout)) timeout = clip_wait;
		if (g_warm) { /* a warm-up no clip took in time: closed */
			uint64_t now = now_ms();
			if (now >= g_warm_until) {
				audio_stop(g_warm, "warm_unused");
				g_warm = NULL;
			} else if (timeout < 0 || g_warm_until - now < (uint64_t)timeout) {
				timeout = (int)(g_warm_until - now);
			}
		}

		struct pollfd p = { 0, POLLIN, 0 };
		int r = poll(&p, 1, timeout);
		if (r < 0 && errno != EINTR) return 1;
		if (r > 0 && (p.revents & (POLLIN | POLLHUP | POLLERR))) {
			ssize_t n = read(0, in + used, sizeof in - 1 - used);
			if (n == 0) { clip_close(&g_clip, "menu_gone"); return 0; }
			if (n > 0) {
				used += (size_t)n;
				char *start = in, *nl;
				while ((nl = memchr(start, '\n', (size_t)(in + used - start)))) {
					*nl = 0;
					command(start);
					start = nl + 1;
				}
				used = (size_t)(in + used - start);
				memmove(in, start, used);
				if (used == sizeof in - 1) used = 0; /* a line far too long: dropped */
			}
		}
		art_one();
	}
}

/* ---- command line, for tests and measurements ---- */

static int cli_art(int argc, char **argv)
{
	if (argc < 5) return 2;
	static uint32_t px[MEDIA_MAX_W * MEDIA_MAX_H];
	int w = 0, h = 0, alpha = 0;
	char why[64] = "";
	uint64_t t0 = now_us();
	int rc = decode_picture(argv[2], atoi(argv[3]), atoi(argv[4]), px, &w, &h, &alpha, why, sizeof why);
	uint64_t us = now_us() - t0;
	if (rc < 0) { printf("fail %s us=%llu\n", why, (unsigned long long)us); return 1; }
	printf("ok w=%d h=%d alpha=%d us=%llu\n", w, h, alpha, (unsigned long long)us);
	if (argc > 5) {
		FILE *f = fopen(argv[5], "wb");
		if (f) { fwrite(px, 4, (size_t)w * h, f); fclose(f); }
	}
	return 0;
}

/* One cover, as "C" makes it, on this thread at its own priority. Exit 0 when a file was written (ok, none). */
static int cli_cover(int argc, char **argv)
{
	int alpha = 0, radius = 0;
	for (;;) { /* --alpha, --radius N before the words */
		if (argc >= 3 && !strcmp(argv[2], "--alpha")) {
			alpha = 1;
			argv++, argc--;
		} else if (argc >= 4 && !strcmp(argv[2], "--radius")) {
			radius = atoi(argv[3]);
			argv += 2, argc -= 2;
		} else {
			break;
		}
	}
	if (argc < 8) return 2;
	static struct cover_req r;
	if (cover_req_fill(&r, 0, atoi(argv[3]), atoi(argv[4]), argv[5], argv[6], alpha, radius, argv[2], argv[7],
	                   argc > 8 ? argv[8] : NULL) < 0)
		return 2;
	struct cover_out o;
	cover_job(&r, &o);
	printf("%s ms=%u bytes=%zu w=%d h=%d us=%llu%s%s\n", cover_result[o.result], (unsigned)((o.us + 500) / 1000), o.bytes,
	       o.w, o.h, (unsigned long long)o.us, *o.why ? " why=" : "", o.why);
	return o.result == COVER_FAIL;
}

static int cli_bench(int argc, char **argv)
{
	if (argc < 5) return 2;
	int seconds = argc > 5 ? atoi(argv[5]) : 10;
	static uint8_t mem[MEDIA_SLOT_BYTES];
	g_shm = mem;
	char why[128] = "", sound[64] = "";
	struct clip *c = &g_clip;
	struct rusage r0, r1;
	getrusage(RUSAGE_SELF, &r0);
	uint64_t t0 = now_us();
	if (clip_open(c, 1, argv[2], atoi(argv[3]), atoi(argv[4]), 0, 0, 100, why, sizeof why, sound, sizeof sound) < 0) {
		printf("fail %s\n", why);
		return 1;
	}
	uint64_t t_open = now_us() - t0;
	unsigned frames = 0;
	uint64_t scale_us = 0;
	while (now_us() - t0 < (uint64_t)seconds * 1000000u) {
		fill_queues(c);
		int r = next_frame(c);
		if (r < 0) break;
		if (r == 0) continue;
		uint8_t *planes[4] = { mem, NULL, NULL, NULL };
		int strides[4] = { c->ow * 4, 0, 0, 0 };
		uint64_t s0 = now_us();
		sws_scale(c->sws, (const uint8_t *const *)c->frame->data, c->frame->linesize, 0, c->vc->height, planes, strides);
		scale_us += now_us() - s0;
		av_frame_unref(c->frame);
		frames++;
	}
	uint64_t wall = now_us() - t0;
	getrusage(RUSAGE_SELF, &r1);
	double cpu_ms = (double)(r1.ru_utime.tv_sec - r0.ru_utime.tv_sec) * 1000.0 + (r1.ru_utime.tv_usec - r0.ru_utime.tv_usec) / 1000.0 +
	                (double)(r1.ru_stime.tv_sec - r0.ru_stime.tv_sec) * 1000.0 + (r1.ru_stime.tv_usec - r0.ru_stime.tv_usec) / 1000.0;
	printf("ok src=%dx%d out=%dx%d codec=%s threads=%d open_ms=%.1f frames=%u fps=%.1f clip_fps=%.2f "
	       "cpu_ms_per_frame=%.2f scale_ms_per_frame=%.3f loops=%d maxrss_kb=%ld\n",
	       c->vc->width, c->vc->height, c->ow, c->oh, c->vc->codec->name, c->vc->thread_count, t_open / 1000.0, frames,
	       frames * 1e6 / (double)wall, 1000.0 / c->frame_ms, frames ? cpu_ms / frames : 0, frames ? scale_us / 1000.0 / frames : 0,
	       c->loops, r1.ru_maxrss);
	clip_close(c, NULL);
	return 0;
}

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	av_log_set_level(getenv("PP_MEDIA_VERBOSE") ? AV_LOG_INFO : AV_LOG_QUIET);
	if (argc >= 2 && !strcmp(argv[1], "--art")) return cli_art(argc, argv);
	if (argc >= 2 && !strcmp(argv[1], "--bench")) return cli_bench(argc, argv);
	if (argc >= 2 && !strcmp(argv[1], "--cover")) {
		int rc = cli_cover(argc, argv);
		if (rc != 2) return rc;
	}
	if (argc >= 3 && !strcmp(argv[1], "--serve")) {
		/* Below the menu, before any thread exists, so that the decoder's threads inherit it:
		 * on Linux the nice value is per thread. */
		if (setpriority(PRIO_PROCESS, 0, 10) < 0) { /* runs anyway */ }
		g_testlog = getenv("PP_MEDIA_TESTLOG") && !strcmp(getenv("PP_MEDIA_TESTLOG"), "1");
		av_log_set_level(getenv("PP_MEDIA_VERBOSE") ? AV_LOG_INFO : AV_LOG_ERROR);
		av_log_set_callback(fflog);
		return serve(argv[2]);
	}
	fprintf(stderr, "usage: pp-media --serve SHM | --art FILE W H [OUT] | --bench FILE W H [S]\n"
	                "       | --cover [--alpha] [--radius N] SRC W H fill|fit|natural|contain centre|top DST [MASK]\n");
	return 2;
}
