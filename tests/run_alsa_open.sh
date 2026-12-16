#!/bin/sh
# Every program's sound opens on the devices' default ALSA PCM, in QEMU, on the host (Docker only).
#
# Each chip's rendered asound.conf (default: plug -> pp_rate -> dmix at 44100 in periods of 512) against alsa-lib
# 1.2.14 (the devices' pinned one) and Linux 6.12's snd-aloop (tests/h700_ra_alsa's test image): not the devices'
# codecs, but the mixers' settings are the same, and the client side, where alsa-lib chooses a program's
# configuration, is all alsa-lib's.
#   SDL2 (PaperPlane's pinned 2.32.10, its ALSA driver as the Ports build has it) opens the default device at every
#   rate from 8000 to 96000 Hz, in U8, S16, S32 and float, mono and stereo, as SDL programs and an OpenAL built on
#   SDL2 do (openal-soft's SDL2 backend asks for 48000 Hz in float). All must open. With one plug for both the
#   conversion from float and the change of rate, 48000 Hz in float does not (snd_pcm_hw_params: EINVAL), and a
#   GameMaker port's OpenAL on SDL2 has no sound.
#   RetroArch's open (exact 44100, buffer time near audio_latency 64): periods of 512, a buffer of 3072 frames.
#   The H700's conf also with PP_ALSA_PCM=pp_hdmi_mix and pp_bt_mix (a port while the TV or a Bluetooth audio device
#   plays).
#
# Usage: sh tests/run_alsa_open.sh   (a few minutes; the test image must exist: tests/run_h700_ra_alsa_sleep.sh builds
#        it). PP_ASOUND_DIR=DIR: test DIR/<chip>.conf files instead of the rendered ones.
# Output: out/alsa-open/output.txt; exits 0 if every open succeeded and RetroArch's buffer is as said.
set -eu
cd "$(dirname "$0")/.."
OUT=out/alsa-open
IMG="paperplane-menu-h700-alsa-test:$(shasum -a 256 tests/h700_ra_alsa/Dockerfile | cut -c1-12)"
docker image inspect "$IMG" >/dev/null 2>&1 || { echo "no $IMG: sh tests/run_h700_ra_alsa_sleep.sh builds it"; exit 1; }
. scripts/trixie_env.sh
# SDL2's pinned source: PaperPlane's download cache entry (its packages/sdl2/package.json source).
sdl=$(python3 -I -c 'import json, os, sys
s = json.load(open(os.path.join(sys.argv[1], "packages/sdl2/package.json")))["source"]
print(os.path.join(os.path.expanduser(os.environ.get("PP_DL") or "~/.cache/paperplane"), "sha256", s["sha256"]))' "$BASE")
[ -f "$sdl" ] || { echo "no $sdl: SDL2's source is not in the download cache (PaperPlane's tools/fetch.py)"; exit 1; }
rm -rf $OUT; mkdir -p $OUT/conf
if [ -n "${PP_ASOUND_DIR:-}" ]; then
  cp "$PP_ASOUND_DIR"/*.conf $OUT/conf/
else
  for chip in h700 rk3326; do
    cp "$(python3 -I scripts/render_frontend.py --platform $chip)/overlay/etc/asound.conf" $OUT/conf/$chip.conf
  done
fi
docker run -i --rm --name "pp-alsa-open-$$" --platform linux/arm64 --pull=never --network none \
  -v "$sdl":/src/sdl2.tar.gz:ro -v "$PWD/tests/alsa_open":/t:ro -v "$PWD/$OUT/conf":/conf:ro \
  "$IMG" sh /t/inner.sh 2>&1 | tr -d '\r' > $OUT/output.txt || true  # the guest's console ends its lines in CR LF
O=$OUT/output.txt
fail=0
for conf in $OUT/conf/*.conf; do
  chip=$(basename $conf .conf)
  outs=-
  grep -q '^pcm.pp_hdmi_mix ' $conf && outs="$outs pp_hdmi_mix"
  grep -q '^pcm.pp_bt_mix ' $conf && outs="$outs pp_bt_mix"
  for out in $outs; do
    c="CONF $chip $out:"
    ok=$(grep -c "^$c RESULT sdl .* ok " $O || true)
    bad=$(grep "^$c RESULT sdl " $O | grep -v " ok " || true)
    if [ "$ok" = 72 ] && [ -z "$bad" ]; then echo "ok   $chip $out: SDL2 opened all 72"
    else echo "FAIL $chip $out: SDL2 opened $ok of 72"; [ -z "$bad" ] || echo "$bad" | sed 's/^/     /'; fail=1; fi
    for fmt in s16 f32; do
      if grep -q "^$c RESULT ra 44100 $fmt 64 rc=0 period=512 buffer=3072$" $O; then echo "ok   $chip $out: RetroArch $fmt 512 x 6"
      else echo "FAIL $chip $out: RetroArch $fmt: $(grep "^$c RESULT ra 44100 $fmt " $O || echo 'no result')"; fail=1; fi
    done
  done
done
echo "output: $O"
exit $fail
