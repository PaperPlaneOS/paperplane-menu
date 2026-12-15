#!/bin/sh
# Inside the test image (tests/h700_ra_alsa/Dockerfile), from tests/run_alsa_open.sh. /src/sdl2.tar.gz: SDL2's pinned
# source (PaperPlane's packages/sdl2, ro); /t: this folder (ro); /conf: the rendered asound.conf files (ro).
set -eu
W=/tmp/w; rm -rf $W; mkdir -p $W/sdl
tar xzf /src/sdl2.tar.gz -C $W/sdl --strip-components=1
# SDL2 with its ALSA driver only, linked to alsa-lib, as PaperPlane's Ports build has it (tools/build_ports.sh);
# no video: the test opens sound only. GCC 14 refuses one of SDL_alsa_audio.c's assignments, as there.
cd $W/sdl
CFLAGS="-O2 -Wno-error=incompatible-pointer-types" ./configure --prefix=/usr --disable-static --disable-video \
  --disable-joystick --disable-haptic --disable-hidapi --disable-sensor --enable-alsa --disable-alsa-shared \
  --disable-oss --disable-jack --disable-esd --disable-pipewire --disable-pulseaudio --disable-arts --disable-nas \
  --disable-sndio --disable-fusionsound --disable-libsamplerate --disable-libudev --disable-dbus --disable-ime \
  --disable-ibus --disable-fcitx --disable-rpath > $W/sdl-configure.log 2>&1 || { tail -20 $W/sdl-configure.log; exit 1; }
make -j"$(nproc)" > $W/sdl-make.log 2>&1 || { tail -20 $W/sdl-make.log; exit 1; }
cd $W
R=$W/root; mkdir -p $R/bin $R/mod $R/h $R/etc $R/usr/share $R/proc $R/sys $R/dev
cp -L $W/sdl/build/.libs/libSDL2-2.0.so.0 $R/h/
gcc -O2 -Wall -I$W/sdl/include /t/sdl_open.c -L$R/h -l:libSDL2-2.0.so.0 -o $R/h/sdl_open
gcc -O2 -Wall /t/ra_buffer.c -lasound -o $R/h/ra_buffer
cp /conf/*.conf $R/h/
# The guest's initramfs: busybox, the programs and their libraries, alsa-lib's configuration, the sound modules.
KV=$(ls /lib/modules)
cp /bin/busybox $R/bin/busybox
for m in sound/soundcore sound/core/snd sound/core/snd-timer sound/core/snd-pcm sound/drivers/snd-aloop; do
  xz -dc /lib/modules/$KV/kernel/$m.ko.xz > $R/mod/$(basename $m).ko
done
for f in $( (ldd $R/h/ra_buffer; LD_LIBRARY_PATH=$R/h ldd $R/h/sdl_open) \
            | awk '/=>/ && $3 ~ /^\// {print $3} /^[[:space:]]*\/lib/ {print $1}' | sort -u); do
  case $f in $R/*) continue ;; esac
  mkdir -p $R$(dirname $f); cp -L $f $R$f
done
cp -r /usr/share/alsa $R/usr/share/
cp /t/guest_init.sh $R/init; chmod 755 $R/init
(cd $R && find . | cpio -o -H newc 2>/dev/null | gzip -1) > $W/initrd.gz
echo "kernel $KV; alsa-lib $(dpkg-query -W -f '${Version}' libasound2t64); SDL2 $(sed -n 's/^#define SDL_PATCHLEVEL *//p' $W/sdl/include/SDL_version.h)"
timeout 900 qemu-system-aarch64 -M virt -cpu max -smp 2 -m 1024 -nographic -no-reboot -nic none \
  -kernel /boot/vmlinuz-$KV -initrd $W/initrd.gz -append "console=ttyAMA0 rdinit=/init loglevel=4" || echo "### qemu rc=$?"
