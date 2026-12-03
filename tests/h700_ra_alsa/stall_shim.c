/* tests/run_h700_ra_alsa_sleep.sh, LD_PRELOAD: after SHIM_STALL_AFTER calls (default 300), snd_pcm_wait() behaves
 * as on a device whose stream has stalled for good: no room ever comes. With a timeout it sleeps
 * the timeout and returns 0; with -1 it waits for ever and, like alsa-lib's
 * snd_pcm_wait_nocheck(), goes on waiting after a signal (EINTR). */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <alsa/asoundlib.h>

int snd_pcm_wait(snd_pcm_t *pcm, int timeout)
{
   static int (*real)(snd_pcm_t *, int);
   static int calls, after = -1;
   if (!real)
      real = (int (*)(snd_pcm_t *, int))dlsym(RTLD_NEXT, "snd_pcm_wait");
   if (after < 0)
      after = getenv("SHIM_STALL_AFTER") ? atoi(getenv("SHIM_STALL_AFTER")) : 300;
   if (++calls <= after)
      return real(pcm, timeout);
   if (calls == after + 1)
      fprintf(stderr, "SHIM stall from now (timeout %d)\n", timeout);
   if (timeout < 0)
      for (;;)
         pause();
   poll(NULL, 0, timeout);
   return 0;
}
