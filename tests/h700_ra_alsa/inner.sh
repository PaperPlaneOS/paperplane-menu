#!/bin/sh
# Inside the test image (tests/h700_ra_alsa/Dockerfile), from tests/run_h700_ra_alsa_sleep.sh.
# /src: the pinned RetroArch archive (ro); /patches: PaperPlane's packages/retroarch/patches (ro); /t: this folder
# (ro); /asound.conf: the RG SP's (ro); /out: results. $RA_TARBALL names the archive; $PATCHES the
# patches of the "patched" builds, in order (from PaperPlane's packages/retroarch/patches).
set -eu
W=/tmp/w; rm -rf $W; mkdir -p $W/ra
# RetroArch's own files the test program compiles: the ALSA driver and what it includes.
tar xzf "$RA_TARBALL" -C $W/ra --strip-components=1 --wildcards \
  '*/libretro-common/include' '*/audio/common' '*/audio/drivers/alsa.c' '*/audio/audio_driver.h' \
  '*/audio/audio_defines.h' '*/verbosity.h' \
  '*/audio/drivers/alsathread.c' '*/libretro-common/rthreads/rthreads.c' '*/libretro-common/queues/fifo_queue.c'
for v in upstream patched; do
  cp -r $W/ra $W/$v
  # 0001-paperplane-settings-display-and-logs.patch does not touch these files; the recover patch is applied as both
  # builds apply it, and must apply cleanly (patch fails on a reject; offset or fuzz is refused).
  if [ $v = patched ]; then
    for p in $PATCHES; do
      (cd $W/$v && patch -p1 < /patches/$p >> $W/patch-$v.log)
    done
    if grep -qiE 'fuzz|offset|reject|fail' $W/patch-$v.log; then cat $W/patch-$v.log; exit 1; fi
  fi
  gcc -O2 -g -Wall -Wno-unused-function -Wno-unused-variable -D_GNU_SOURCE -I$W/$v -I$W/$v/libretro-common/include \
    /t/ra_alsa_harness.c $W/$v/audio/drivers/alsa.c $W/$v/audio/common/alsa.c -lasound -lm \
    -o $W/ra_alsa_harness_$v
  # alsathread: the same program on audio/drivers/alsathread.c and its worker thread.
  gcc -O2 -g -Wall -Wno-unused-function -Wno-unused-variable -D_GNU_SOURCE -DHARNESS_DRIVER=audio_alsathread -DHARNESS_STUB_DEVICE_LIST \
    -I$W/$v -I$W/$v/libretro-common/include \
    /t/ra_alsa_harness.c $W/$v/audio/drivers/alsathread.c $W/$v/audio/common/alsa.c \
    $W/$v/libretro-common/rthreads/rthreads.c $W/$v/libretro-common/queues/fifo_queue.c -lasound -lm -lpthread \
    -o $W/ra_alsathread_harness_$v
done
gcc -O2 -Wall -shared -fPIC /t/stall_shim.c -ldl -o $W/stall_shim.so
gcc -O2 -Wall -shared -fPIC /t/thread_stall_shim.c -ldl -o $W/thread_stall_shim.so

# The guest's initramfs: busybox, the programs and their libraries (this image's glibc and
# alsa-lib), alsa-lib's configuration, the RG SP's asound.conf, the sound modules.
KV=$(ls /lib/modules)
R=$W/root; mkdir -p $R/bin $R/mod $R/h $R/etc $R/usr/share $R/proc $R/sys $R/dev
cp /bin/busybox $R/bin/busybox
for m in sound/soundcore sound/core/snd sound/core/snd-timer sound/core/snd-pcm sound/drivers/snd-aloop; do
  xz -dc /lib/modules/$KV/kernel/$m.ko.xz > $R/mod/$(basename $m).ko
done
cp $W/ra_alsa_harness_upstream $W/ra_alsa_harness_patched $W/ra_alsathread_harness_upstream \
  $W/ra_alsathread_harness_patched $W/stall_shim.so $W/thread_stall_shim.so $R/h/
for f in $( (ldd $W/ra_alsa_harness_patched; ldd $W/ra_alsathread_harness_patched; ldd $W/stall_shim.so; ldd $W/thread_stall_shim.so) \
            | awk '/=>/ {print $3} /^[[:space:]]*\/lib/ {print $1}' | sort -u); do
  mkdir -p $R$(dirname $f); cp -L $f $R$f
done
cp -r /usr/share/alsa $R/usr/share/
cp /asound.conf $R/etc/asound.conf
cp /t/guest_init.sh $R/init; chmod 755 $R/init
(cd $R && find . | cpio -o -H newc 2>/dev/null | gzip -1) > $W/initrd.gz
echo "kernel $KV; alsa-lib $(dpkg-query -W -f '${Version}' libasound2t64)"

# One boot per group of cases (BOOTS: groups separated by spaces, cases by commas).
n=0
for group in $BOOTS; do
  n=$((n + 1))
  echo "### boot $n: $group"
  timeout 900 qemu-system-aarch64 -M virt -cpu max -smp 2 -m 1024 -nographic -no-reboot -nic none \
    -kernel /boot/vmlinuz-$KV -initrd $W/initrd.gz \
    -append "console=ttyAMA0 rdinit=/init loglevel=4 PP_TESTS=$group" || echo "### qemu rc=$?"
done
