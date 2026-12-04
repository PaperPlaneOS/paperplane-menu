/* PaperPlane menu: button sounds. GPL-2.0-only, see LICENSE.
 *
 * Settings > Button sounds (On by default): a tick for a move, a tock for A, a falling tock for B and a quiet knock
 * when a held key reaches the end of a list. The samples are src/features/uisound_data.h (scripts/make_sounds.py).
 *
 * One thread of the menu plays them straight to the card's PCM (the same card and device as the previews: the codec,
 * or the TV's card while the TV plays), by ioctl, without libasound. Nothing runs and nothing is opened while the
 * setting is Off or the volume is 0: the thread starts at the first sound with both on, never before the first
 * frame. While sounds play the PCM stays open (stopped between sounds); it is closed 10 s after the last sound, and
 * at once before a game or port, before a sleep, at the menu's exit, when the output changes and when a preview's
 * sound may need the device. The codec has one playback stream: a preview's sound has priority (pp_uisound_clip).
 *
 * The UI thread never waits on a sound: pp_uisound_play only queues it. Only pp_uisound_release waits, for the
 * thread to close the device (a few ioctls; at most a speaker power-up when it caught a first open).
 *
 * Host builds play to a model of the kernel's PCM (PP_UISOUND_FAKE_PCM=1; real devices never on the host): it keeps
 * time, refuses an open while the file PP_UISOUND_FAKE_BUSY exists (another program holding the device), waits
 * PP_UISOUND_FAKE_PREPARE_MS at an open (a cold speaker), keeps $PAPERPLANE_RUN/uisound-pcm-open while open, can
 * write what it played to PP_UISOUND_FAKE_DUMP (raw S16 stereo), and logs its operations (uisound_fake lines). */
#ifndef PP_UISOUND_H
#define PP_UISOUND_H

enum pp_snd { PP_SND_MOVE, PP_SND_CONFIRM, PP_SND_BACK, PP_SND_BUMP, PP_SND_COUNT };

/* The setting (1 On) and the volume level (0 silent). Off or 0: anything open is closed, every sound dropped. */
void pp_uisound_configure(int on, int volume);
/* The card for the sounds, "card,device" as the media helper's PP_MEDIA_PCM; NULL or "" the codec (0,0). A change
 * closes the device; the next sound opens the new one. */
void pp_uisound_pcm(const char *spec);
/* Queues a sound; never waits. Dropped when off, at volume 0, while a preview's sound holds the device, or when the
 * device stays busy for 150 ms. */
void pp_uisound_play(enum pp_snd s);
/* The same, played only if the device is open when the thread takes it (never opens it): the key that starts a game. */
void pp_uisound_play_warm(enum pp_snd s);
/* Asks the thread to close the device, without waiting: a sound playing ends first. pp_uisound_release, called
 * later, then finds it closed (a game's launch: begun at its start, finished right before RetroArch starts). */
void pp_uisound_release_begin(const char *why);
/* Closes the device and returns once it is closed. A sound still playing may finish within grace_ms (0: cut at
 * once). why: game, sleep, exit. */
void pp_uisound_release(const char *why, int grace_ms);
/* 1 while a preview's sound may hold the device (from the menu's clip with sound to the clip's end or the
 * helper's): the device is given up once the sound playing ends (as pp_uisound_release_begin), and a sound waits
 * for it at most 150 ms from its key, then is dropped. 0: sounds open the device again. */
void pp_uisound_clip(int holds);
/* 1 when the device is not open by the button sounds (the media helper may open it). Never waits. */
int pp_uisound_closed(void);
/* 1 while the button sounds have the device open or are opening it, or closed it less than 4 s ago: the codec keeps
 * its speaker path up for 5 s after a stream (Linux's pmdown_time), so a preview's sound finds it up without a
 * warm-up of its own (media.c), and a warm-up now would take the device from the keys' next sounds. */
int pp_uisound_speaker_warm(void);

#endif
