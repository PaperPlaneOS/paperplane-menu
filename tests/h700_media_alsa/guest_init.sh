#!/bin/busybox sh
# Guest /init of tests/run_h700_media_alsa.sh. snd-aloop is card 0, one playback substream as the
# RG SP's codec has. pp-media (the RG SP's build, static) plays a clip with sound into hw:0,0 as it
# does on the device, driven by its protocol from this script (P, V, S, Q; a "K" for every frame),
# while capture.c records hw:0,1 for the stops' shape. Then powers off.
/bin/busybox --install -s /bin
export PATH=/bin
mount -t proc proc /proc; mount -t sysfs sys /sys; mount -t devtmpfs dev /dev
mkdir -p /tmp; mount -t tmpfs tmp /tmp
for m in soundcore snd snd-timer snd-pcm; do insmod /mod/$m.ko || echo "GUEST insmod $m failed"; done
insmod /mod/snd-aloop.ko pcm_substreams=1 || echo "GUEST insmod snd-aloop failed"
echo "GUEST kernel $(uname -r); cards: $(head -1 /proc/asound/cards)"
dd if=/dev/zero of=/tmp/pp-media.shm bs=3932160 count=0 seek=3 2>/dev/null
mkfifo /tmp/in
# The helper's lines: logged, and each frame's slot given back as the menu does.
( PP_MEDIA_TESTLOG=1 /h/pp-media --serve /tmp/pp-media.shm < /tmp/in 2>&1 | while read -r l; do
    case "$l" in "v "*) set -- $l; echo "K $3" > /tmp/k.$$; cat /tmp/k.$$ >> /tmp/kq ;; esac
    case "$l" in "v "*) ;; *) echo "HELPER $l" ;; esac
  done ) &
exec 3> /tmp/in
: > /tmp/kq
feed() { # send queued K lines while waiting $1 tenths of a second
  n=0; while [ $n -lt $1 ]; do
    if [ -s /tmp/kq ]; then cat /tmp/kq >&3; : > /tmp/kq; fi
    sleep 0.1; n=$((n + 1)); done
}
TAB=$(printf '\t')
feed 3
echo "P 1" >&3; feed 3
# The capture side once the playback side is open (the loopback takes its format from it).
/h/capture hw:0,1,0 12 > /tmp/capture.txt 2>&1 &
cap=$!
feed 5
echo "V 1 300 366 1 0 100${TAB}/clip.mp4" >&3; feed 30
echo "S 1" >&3; feed 15
echo "V 2 300 366 1 0 100${TAB}/clip.mp4" >&3; feed 20
echo "S 2" >&3; feed 15
echo "Q" >&3
wait $cap
cat /tmp/capture.txt
sed 's/^/GUEST capture status /' /proc/asound/card0/pcm1c/sub0/status 2>/dev/null | head -4
echo "GUEST done"
poweroff -f
