#!/bin/busybox sh
# Guest /init of tests/run_alsa_open.sh. snd-aloop gives three cards: Codec (card 0, hw:0,0: pp_mix), HDMI (the
# H700's pp_hdmi_mix names hw:CARD=HDMI,DEV=0) and Loopback (its pp_bt_mix names hw:CARD=Loopback,DEV=0, the card
# PaperPlane loads for a Bluetooth audio device), one playback substream each, as the devices' cards. Each chip's
# rendered asound.conf in turn as /etc/asound.conf; on the H700 also with PP_ALSA_PCM=pp_hdmi_mix and pp_bt_mix, as
# the menu gives a port while the TV or a Bluetooth audio device plays. Lines: "CONF <chip> <PP_ALSA_PCM or ->: RESULT
# ...".
/bin/busybox --install -s /bin
export PATH=/bin
mount -t proc proc /proc; mount -t sysfs sys /sys; mount -t devtmpfs dev /dev
mkdir -p /tmp; mount -t tmpfs tmp /tmp
for m in soundcore snd snd-timer snd-pcm; do insmod /mod/$m.ko || echo "GUEST insmod $m failed"; done
insmod /mod/snd-aloop.ko enable=1,1,1 index=0,1,2 id=Codec,HDMI,Loopback pcm_substreams=1,1,1 ||
  echo "GUEST insmod snd-aloop failed"
echo "GUEST cards: $(grep -c ']:' /proc/asound/cards)"
for conf in /h/*.conf; do
  chip=$(basename $conf .conf)
  outs=-
  grep -q '^pcm.pp_hdmi_mix ' $conf && outs="$outs pp_hdmi_mix"
  grep -q '^pcm.pp_bt_mix ' $conf && outs="$outs pp_bt_mix"
  cp $conf /etc/asound.conf
  for out in $outs; do
    [ $out = - ] && unset PP_ALSA_PCM || export PP_ALSA_PCM=$out
    for rate in 8000 11025 16000 22050 24000 32000 44100 48000 96000; do
      for fmt in u8 s16 s32 f32; do
        for ch in 1 2; do
          LD_LIBRARY_PATH=/h /h/sdl_open $rate $fmt $ch 1024 2>&1 | grep '^RESULT' | sed "s/^/CONF $chip $out: /"
        done
      done
    done
    for fmt in s16 f32; do /h/ra_buffer 44100 $fmt 64 | sed "s/^/CONF $chip $out: /"; done
  done
done
echo "GUEST done"
poweroff -f
