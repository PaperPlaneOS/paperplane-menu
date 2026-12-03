/* tests/run_h700_ra_alsa_sleep.sh, LD_PRELOAD, the thread-stall* and thread-free* cases: while the file
 * /tmp/pp-stall exists, the PCM behaves as a sound device that has stopped taking samples while it
 * stays RUNNING (as the RG SP's sound DMA can): snd_pcm_state() says RUNNING,
 * snd_pcm_avail() and snd_pcm_avail_update() say 0, a non-blocking snd_pcm_writei() returns -EAGAIN,
 * snd_pcm_wait() runs out its timeout and returns 0, and a blocking snd_pcm_writei() or a
 * snd_pcm_wait(-1) does not return (like alsa-lib 1.2.14's, which polls again after each timeout and
 * on EINTR) until the file is gone. Then every call goes to alsa-lib again (the PCM underneath has
 * not been fed meanwhile, so it is usually in XRUN). Prints "SHIM stall on" and "SHIM stall off" (with
 * CLOCK_MONOTONIC seconds, as the harness's lines) when a call first sees the change, and a line for
 * every snd_pcm_recover(). Without the file it changes nothing else. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include <alsa/asoundlib.h>

#define STALL_FILE "/tmp/pp-stall"

static snd_pcm_t *the_pcm;
static int nonblock = -1; /* of the_pcm: from snd_pcm_open() and snd_pcm_nonblock() */
static int was_stalled;

static void *real(const char *name)
{
   void *f = dlsym(RTLD_NEXT, name);
   if (!f)
   {
      fprintf(stderr, "SHIM no %s\n", name);
      abort();
   }
   return f;
}

static int stalled(void)
{
   int now = access(STALL_FILE, F_OK) == 0;
   if (__atomic_exchange_n(&was_stalled, now, __ATOMIC_SEQ_CST) != now)
   {
      struct timespec ts;
      clock_gettime(CLOCK_MONOTONIC, &ts);
      fprintf(stderr, "%9.3f SHIM stall %s (pcm %s)\n", ts.tv_sec + ts.tv_nsec / 1e9, now ? "on" : "off",
            nonblock < 0 ? "?" : nonblock ? "non-blocking" : "blocking");
   }
   return now;
}

int snd_pcm_open(snd_pcm_t **pcm, const char *name, snd_pcm_stream_t stream, int mode)
{
   static int (*f)(snd_pcm_t **, const char *, snd_pcm_stream_t, int);
   int rc;
   if (!f)
      f = (int (*)(snd_pcm_t **, const char *, snd_pcm_stream_t, int))real("snd_pcm_open");
   rc = f(pcm, name, stream, mode);
   if (rc == 0 && stream == SND_PCM_STREAM_PLAYBACK)
   {
      the_pcm  = *pcm;
      nonblock = (mode & SND_PCM_NONBLOCK) ? 1 : 0;
   }
   return rc;
}

int snd_pcm_nonblock(snd_pcm_t *pcm, int nb)
{
   static int (*f)(snd_pcm_t *, int);
   int rc;
   if (!f)
      f = (int (*)(snd_pcm_t *, int))real("snd_pcm_nonblock");
   rc = f(pcm, nb);
   if (rc == 0 && pcm == the_pcm)
      nonblock = nb ? 1 : 0;
   return rc;
}

snd_pcm_state_t snd_pcm_state(snd_pcm_t *pcm)
{
   static snd_pcm_state_t (*f)(snd_pcm_t *);
   if (!f)
      f = (snd_pcm_state_t (*)(snd_pcm_t *))real("snd_pcm_state");
   if (pcm == the_pcm && stalled())
      return SND_PCM_STATE_RUNNING;
   return f(pcm);
}

snd_pcm_sframes_t snd_pcm_avail(snd_pcm_t *pcm)
{
   static snd_pcm_sframes_t (*f)(snd_pcm_t *);
   if (!f)
      f = (snd_pcm_sframes_t (*)(snd_pcm_t *))real("snd_pcm_avail");
   if (pcm == the_pcm && stalled())
      return 0;
   return f(pcm);
}

snd_pcm_sframes_t snd_pcm_avail_update(snd_pcm_t *pcm)
{
   static snd_pcm_sframes_t (*f)(snd_pcm_t *);
   if (!f)
      f = (snd_pcm_sframes_t (*)(snd_pcm_t *))real("snd_pcm_avail_update");
   if (pcm == the_pcm && stalled())
      return 0;
   return f(pcm);
}

snd_pcm_sframes_t snd_pcm_writei(snd_pcm_t *pcm, const void *buf, snd_pcm_uframes_t size)
{
   static snd_pcm_sframes_t (*f)(snd_pcm_t *, const void *, snd_pcm_uframes_t);
   if (!f)
      f = (snd_pcm_sframes_t (*)(snd_pcm_t *, const void *, snd_pcm_uframes_t))real("snd_pcm_writei");
   if (pcm == the_pcm && stalled())
   {
      if (nonblock)
         return -EAGAIN;
      while (stalled())
         poll(NULL, 0, 50);
   }
   return f(pcm, buf, size);
}

/* Every recovery, logged (the thread-xrun-* cases count them: upstream's alsathread logs none). */
int snd_pcm_recover(snd_pcm_t *pcm, int err, int silent)
{
   static int (*f)(snd_pcm_t *, int, int);
   struct timespec ts;
   if (!f)
      f = (int (*)(snd_pcm_t *, int, int))real("snd_pcm_recover");
   clock_gettime(CLOCK_MONOTONIC, &ts);
   fprintf(stderr, "%9.3f SHIM recover err=%d\n", ts.tv_sec + ts.tv_nsec / 1e9, err);
   return f(pcm, err, silent);
}

int snd_pcm_wait(snd_pcm_t *pcm, int timeout)
{
   static int (*f)(snd_pcm_t *, int);
   if (!f)
      f = (int (*)(snd_pcm_t *, int))real("snd_pcm_wait");
   if (pcm == the_pcm && stalled())
   {
      if (timeout >= 0)
      {
         poll(NULL, 0, timeout);
         return 0;
      }
      while (stalled())
         poll(NULL, 0, 50);
   }
   return f(pcm, timeout);
}
