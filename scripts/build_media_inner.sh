#!/bin/sh
# Inside PaperPlane's musl SDK, set media (scripts/build_media.sh). Builds ffmpeg (decode only, LGPL: no --enable-gpl, no
# --enable-nonfree) into out/ffmpeg, tinyalsa into out/tinyalsa, then pp-media.
# PLATFORM=h700 (the RG SP): the same archives and options for the Cortex-A53, into out/ffmpeg-a53 and
# out/tinyalsa-a53, then `make media PLATFORM=h700` (out/device-h700/pp-media). The V4's
# folders, options and output are unchanged.
set -eu
J=$(nproc)
PLATFORM=${PLATFORM:-rk3326}
if [ "$PLATFORM" = h700 ]; then
  CPU=cortex-a53; FFO=out/ffmpeg-a53; TAO=out/tinyalsa-a53; LOG=out/ffmpeg-a53
else
  CPU=cortex-a35; FFO=out/ffmpeg; TAO=out/tinyalsa; LOG=out/ffmpeg
fi
if [ ! -f $FFO/lib/libavcodec.a ]; then
  rm -rf /tmp/ff && mkdir -p /tmp/ff && tar -xJf "$FF_TARBALL" -C /tmp/ff --strip-components=1
  cd /tmp/ff
  # Only what a preview clip and box art need: MP4 (mov demuxer) with H.264 or MPEG-4 Part 2
  # video and AAC or MP3 sound; PNG and JPEG pictures. Nothing found automatically.
  ./configure --prefix=/w/$FFO --enable-static --disable-shared --disable-programs --disable-doc \
    --disable-everything --disable-autodetect --disable-network --disable-iconv --disable-debug \
    --disable-avdevice --disable-avfilter \
    --enable-avcodec --enable-avformat --enable-swscale --enable-swresample --enable-zlib --enable-pthreads \
    --enable-protocol=file --enable-demuxer=mov \
    --enable-decoder=h264,mpeg4,aac,mp3,png,mjpeg \
    --enable-parser=h264,mpeg4video,aac,mpegaudio,png,mjpeg \
    --arch=aarch64 --cpu=$CPU --extra-cflags=-mcpu=$CPU >/w/$LOG-configure.log 2>&1 \
    || { tail -30 /w/$LOG-configure.log; exit 1; }
  grep -E '^License:|^External libraries:' -A1 /w/$LOG-configure.log || true
  make -j"$J" >/w/$LOG-build.log 2>&1 || { tail -40 /w/$LOG-build.log; exit 1; }
  make install >>/w/$LOG-build.log 2>&1
  cp ffbuild/config.mak /w/$FFO/config.mak
  cd /w
fi
if [ ! -f $TAO/lib/libtinyalsa.a ]; then
  rm -rf /tmp/ta && mkdir -p /tmp/ta && tar -xzf "$TA_TARBALL" -C /tmp/ta --strip-components=1
  mkdir -p $TAO/lib $TAO/include/tinyalsa
  # Only the hardware PCM: pcm.c, pcm_hw.c and limits.c, without TINYALSA_USES_PLUGINS
  # (plugins need dlopen). The mixer stays the menu's own.
  for f in pcm pcm_hw limits; do
    cc -O2 -mcpu=$CPU -I/tmp/ta/include -c /tmp/ta/src/$f.c -o /tmp/ta/$f.o
  done
  ar rcs $TAO/lib/libtinyalsa.a /tmp/ta/*.o
  cp /tmp/ta/include/tinyalsa/*.h $TAO/include/tinyalsa/
fi
if [ "$PLATFORM" = h700 ]; then
  make media PLATFORM=h700 PP_VERSION="$PP_VERSION"
else
  make media PP_VERSION="$PP_VERSION"
fi
