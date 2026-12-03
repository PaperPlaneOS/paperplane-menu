#!/bin/sh
# The RG SP's media helper (out/device-h700/pp-media) on a real ALSA kernel,
# in QEMU, on the host (Docker only): Debian trixie's arm64 kernel with snd-aloop (one playback
# substream, as the RG SP's codec), the test image of tests/h700_ra_alsa. Not the device: no codec,
# no speaker power-up (its 700 ms is the fake PCM's, tests/test_h700.py), no DMA.
#
# What it shows: tinyalsa opens hw:0,0 with silence fill on the sound thread; a warm-up (P), two
# clips with sound, two stops; what reached the loopback's capture side has no edge (each stop fades
# to 0) and the helper's lines say so (fade=rewind: the kernel's REWIND and DELAY worked).
#
# Usage: sh tests/run_h700_media_alsa.sh   (about 2 minutes; the test image must exist: it is built by
#        tests/run_h700_ra_alsa_sleep.sh). Output: out/h700-media-alsa/output.txt; exit 0 if all is as said.
#        PP_MEDIA_BIN=out/device/pp-media: the V4's helper, which has the same sound (the same checks
#        apply; the "P" is this script's: the V4's menu never sends it).
# Linux 6.12's snd-aloop, not a device's kernel: neither the V4's nor the RG SP's (no codec, no DMA).
set -eu
cd "$(dirname "$0")/.."
OUT=out/h700-media-alsa
HELPER=${PP_MEDIA_BIN:-out/device-h700/pp-media}
CLIP=${PP_TEST_MEDIA:-out/testmedia}/clip-320x240.mp4
IMG="paperplane-menu-h700-alsa-test:$(shasum -a 256 tests/h700_ra_alsa/Dockerfile | cut -c1-12)"
[ -f $HELPER ] || { echo "no $HELPER: PLATFORM=h700 sh scripts/build_media.sh"; exit 1; }
[ -f "$CLIP" ] || { echo "no $CLIP: sh tests/make_test_media.sh"; exit 1; }
docker image inspect "$IMG" >/dev/null 2>&1 || { echo "no $IMG: sh tests/run_h700_ra_alsa_sleep.sh builds it"; exit 1; }
mkdir -p $OUT
docker run -i --rm --name "pp-h700-media-alsa-$$" --platform linux/arm64 --pull=never --network none \
  -v "$PWD/tests/h700_media_alsa":/t:ro -v "$PWD/$HELPER":/pp-media:ro -v "$PWD/$CLIP":/clip.mp4:ro \
  "$IMG" sh /t/inner.sh > $OUT/output.txt 2>&1 || true
O=$OUT/output.txt
fail=0 edge=0
check() { if grep -q "$2" $O; then echo "ok   $1"; else echo "FAIL $1"; fail=1; fi; }
check "the PCM opened with silence fill, from the warm-up" 'HELPER l audio_open gen=1 card=0 device=0 rate=44100 channels=2 format=S16_LE .* silence=4096 ms=[0-9]* in=aac/44100/.* warm=1'
check "the warm-up's line" 'HELPER l audio_warm gen=1 ms=[0-9]* cold=[01]'
check "the stream started" 'HELPER l audio_start gen=1 queued=2048 rc=\(0\|-77\)'
check "both stops faded by rewind" 'HELPER l audio_stats gen=2 .*errors=0 .*why=stop .*fade=rewind'
check "the first stop faded by rewind" 'HELPER l audio_stats gen=1 .*errors=0 .*why=stop .*fade=rewind'
check "two stops heard" 'CAPTURE frames=.* stops=2'
if grep -q 'HELPER l audio_open .*error' $O; then echo "FAIL an open failed"; fail=1; fi
# Each stop: the tone up to it (peak_before), and its last 20 ms near silence and its last frame
# small; and no jump anywhere much over the tone's own (a 440 Hz tone at about 1/8 of full scale
# moves about 260 a frame; a cut from its peak would be about 4000).
awk '/^CAPTURE stop / { for (i = 3; i <= NF; i++) { split($i, kv, "="); v[kv[1]] = kv[2] }
       if (v["peak_before"] < 2000 || v["last_frame"] > 300 || v["last_frame"] < -300) { print "FAIL stop: " $0; bad = 1 }
       else print "ok   stop: " $0 }
     /^CAPTURE frames=/ { for (i = 2; i <= NF; i++) { split($i, kv, "="); w[kv[1]] = kv[2] }
       if (w["max_step"] > 600) { print "FAIL edge: " $0; bad = 1 } else print "ok   no edge: " $0 }
     END { exit bad }' $O || edge=1
echo "output: $O"
[ $edge = 0 ] || fail=1
exit $fail
