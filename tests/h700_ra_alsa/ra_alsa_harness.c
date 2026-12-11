/* tests/run_h700_ra_alsa_sleep.sh: RetroArch 1.22.2's own ALSA driver (audio/drivers/alsa.c and audio/common/alsa.c,
 * compiled as they are, with or without PaperPlane's patch) driven as audio_driver_flush() drives it on the RG SP:
 * blocking writes with rate control (write_avail() before each), 44100 Hz float stereo, latency 64 ms, device
 * "default", 735 frames per video frame, each frame paced by an absolute 60 Hz sleep. Also built with
 * audio/drivers/alsathread.c (-DHARNESS_DRIVER=audio_alsathread, with libretro-common's rthreads and fifo_queue).
 * SIGTERM is handled as RetroArch's frontend_unix_sighandler does. One heartbeat line a second.
 *
 * Usage: ra_alsa_harness [seconds]   (0 or none: until SIGTERM)
 * HARNESS_NONBLOCK=1: audio sync off (writes never wait, as in fast-forward), each frame paced by the 60 Hz sleep
 * only.
 * HARNESS_FULL=1: each video frame fills the buffer, as a core ahead of real time keeps it, in place of writing 735
 * frames: less than one period is free for most of the time between two writes. */
#include <errno.h>
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/types.h>

#include <boolean.h>
#include <lists/string_list.h>

#include "audio/audio_driver.h"

#ifndef HARNESS_DRIVER
#define HARNESS_DRIVER audio_alsa
#endif
extern audio_driver_t HARNESS_DRIVER;
#define drv HARNESS_DRIVER

/* verbosity.h without HAVE_LOGGER: RetroArch's log functions. */
static double now_s(void)
{
   struct timespec ts;
   clock_gettime(CLOCK_MONOTONIC, &ts);
   return ts.tv_sec + ts.tv_nsec / 1e9;
}
static void vlog(const char *tag, const char *fmt, va_list ap)
{
   fprintf(stderr, "%9.3f [%s] ", now_s(), tag);
   vfprintf(stderr, fmt, ap);
   fflush(stderr);
}
void RARCH_LOG_V(const char *tag, const char *fmt, va_list ap) { vlog(tag, fmt, ap); }
void RARCH_DBG(const char *fmt, ...) { (void)fmt; }
void RARCH_LOG(const char *fmt, ...) { va_list ap; va_start(ap, fmt); vlog("INFO", fmt, ap); va_end(ap); }
void RARCH_WARN(const char *fmt, ...) { va_list ap; va_start(ap, fmt); vlog("WARN", fmt, ap); va_end(ap); }
void RARCH_ERR(const char *fmt, ...) { va_list ap; va_start(ap, fmt); vlog("ERROR", fmt, ap); va_end(ap); }
void RARCH_LOG_OUTPUT(const char *fmt, ...) { va_list ap; va_start(ap, fmt); vlog("INFO", fmt, ap); va_end(ap); }

/* lists/string_list: only the device list uses it, which the harness never asks for. */
struct string_list *string_list_new(void) { return NULL; }
bool string_list_append(struct string_list *list, const char *elem, union string_list_elem_attr attr)
{ (void)list; (void)elem; (void)attr; return false; }
void string_list_free(struct string_list *list) { (void)list; }

#ifdef HARNESS_STUB_DEVICE_LIST
/* alsathread reuses alsa.c's device list functions (alsa.c is not linked then): never asked for. */
void *alsa_device_list_new(void *data) { (void)data; return NULL; }
void alsa_device_list_free(void *data, void *array_list_data) { (void)data; (void)array_list_data; }
#endif

static volatile sig_atomic_t quit;
static void on_signal(int sig)
{
   (void)sig;
   quit++;
   if (quit == 2)
      _exit(1);
}

int main(int argc, char **argv)
{
   struct sigaction sa;
   struct timespec next;
   unsigned new_rate = 0, frame = 0;
   unsigned frames_per_video_frame = 735; /* 44100 / 60 */
   static float buf[8192 * 2]; /* at most the mixer's whole buffer (HARNESS_FULL) */
   const char *full = getenv("HARNESS_FULL");
   double phase = 0, t0, last_beat, last_frame_t, worst_gap = 0;
   int seconds = argc > 1 ? atoi(argv[1]) : 0;
   void *ctx;
   unsigned i;

   memset(&sa, 0, sizeof(sa));
   sa.sa_handler = on_signal;
   sa.sa_flags   = SA_RESTART;
   sigemptyset(&sa.sa_mask);
   sigaction(SIGINT, &sa, NULL);
   sigaction(SIGTERM, &sa, NULL);

   ctx = drv.init(NULL, 44100, 64, 0, &new_rate);
   if (!ctx)
   {
      fprintf(stderr, "HARNESS init failed\n");
      return 2;
   }
   {
      const char *nb = getenv("HARNESS_NONBLOCK");
      bool nonblock  = nb && !strcmp(nb, "1");
      drv.set_nonblock_state(ctx, nonblock); /* audio_sync = true, unless HARNESS_NONBLOCK=1 */
      fprintf(stderr, "HARNESS start driver=%s pid=%d rate=%u buffer_bytes=%zu audio_sync=%d\n", drv.ident, (int)getpid(),
            new_rate, drv.buffer_size(ctx), !nonblock);
   }

   t0 = last_beat = last_frame_t = now_s();
   clock_gettime(CLOCK_MONOTONIC, &next);
   while (!quit && (seconds <= 0 || now_s() - t0 < seconds))
   {
      size_t avail;
      double t;
      if (full && !strcmp(full, "1"))
      {
         avail = drv.write_avail(ctx) / (2 * sizeof(float));
         frames_per_video_frame = avail < 8192 ? (unsigned)avail : 8192;
      }
      /* the "core": a 440 Hz tone */
      for (i = 0; i < frames_per_video_frame; i++)
      {
         float s = (float)(0.2 * sin(phase));
         phase += 2 * M_PI * 440.0 / 44100.0;
         buf[2 * i] = buf[2 * i + 1] = s;
      }
      /* audio_driver_flush(): write_avail (rate control), then write */
      avail = drv.write_avail(ctx);
      (void)avail;
      drv.write(ctx, buf, frames_per_video_frame * 2 * sizeof(float));
      frame++;

      t = now_s();
      if (t - last_frame_t > worst_gap)
         worst_gap = t - last_frame_t;
      last_frame_t = t;
      if (t - last_beat >= 1.0)
      {
         fprintf(stderr, "%9.3f HARNESS beat frame=%u worst_gap_ms=%.0f\n", t, frame, worst_gap * 1000);
         worst_gap = 0;
         last_beat = t;
      }

      /* "vsync": the next 1/60 s boundary */
      next.tv_nsec += 16666667;
      if (next.tv_nsec >= 1000000000)
      {
         next.tv_nsec -= 1000000000;
         next.tv_sec++;
      }
      {
         struct timespec cur;
         clock_gettime(CLOCK_MONOTONIC, &cur);
         /* fell behind (a stall or a sleep): start again from now, as a flip would */
         if (cur.tv_sec > next.tv_sec || (cur.tv_sec == next.tv_sec && cur.tv_nsec > next.tv_nsec))
            next = cur;
         else
            while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL) == EINTR && !quit)
               ;
      }
   }
   fprintf(stderr, "%9.3f HARNESS quit=%d frame=%u: freeing the driver\n", now_s(), (int)quit, frame);
   drv.free(ctx);
   fprintf(stderr, "%9.3f HARNESS exit 0\n", now_s());
   return 0;
}
