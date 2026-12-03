#!/bin/sh
# Inside the test image of tests/h700_ra_alsa (QEMU, Debian's arm64 kernel with snd-aloop), from
# tests/run_h700_media_alsa.sh. /t: this folder (ro); /pp-media: the RG SP's helper (ro, static);
# /clip.mp4: a synthetic test clip (tests/make_test_media.sh: a test pattern and a 440 Hz tone).
set -eu
W=/tmp/w; rm -rf $W; mkdir -p $W
gcc -O2 -Wall /t/capture.c -lasound -o $W/capture
KV=$(ls /lib/modules)
R=$W/root; mkdir -p $R/bin $R/mod $R/h $R/etc $R/usr/share $R/proc $R/sys $R/dev
cp /bin/busybox $R/bin/busybox
for m in sound/soundcore sound/core/snd sound/core/snd-timer sound/core/snd-pcm sound/drivers/snd-aloop; do
  xz -dc /lib/modules/$KV/kernel/$m.ko.xz > $R/mod/$(basename $m).ko
done
cp /pp-media $W/capture $R/h/
cp /clip.mp4 $R/clip.mp4
for f in $(ldd $W/capture | awk '/=>/ {print $3} /^[[:space:]]*\/lib/ {print $1}' | sort -u); do
  mkdir -p $R$(dirname $f); cp -L $f $R$f
done
cp -r /usr/share/alsa $R/usr/share/
cp /t/guest_init.sh $R/init; chmod 755 $R/init
(cd $R && find . | cpio -o -H newc 2>/dev/null | gzip -1) > $W/initrd.gz
echo "kernel $KV"
timeout 900 qemu-system-aarch64 -M virt -cpu max -smp 2 -m 1024 -nographic -no-reboot -nic none \
  -kernel /boot/vmlinuz-$KV -initrd $W/initrd.gz -append "console=ttyAMA0 rdinit=/init loglevel=4" || echo "### qemu rc=$?"
