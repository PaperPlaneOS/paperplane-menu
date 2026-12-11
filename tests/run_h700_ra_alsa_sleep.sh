#!/bin/sh
# The RG SP RetroArch's ALSA driver through system sleeps, in QEMU, on the host (Docker only).
#
# RetroArch 1.22.2's own ALSA drivers (from the pinned archive), driven by tests/h700_ra_alsa/ra_alsa_harness.c,
# upstream and with PaperPlane's 0002-alsa-recover.patch and 0004-alsathread-recover.patch, against alsa-lib 1.2.14
# and the RG SP's asound.conf (plug -> dmix -> hw:0,0). The hw PCM is Linux 6.12's snd-aloop in an emulated arm64
# machine: like the RG SP's codec it has SNDRV_PCM_INFO_RESUME and a system sleep suspends it, but it has no codec or
# DMA and is back at once after a wake (the RG SP's takes ~0.8 s). Not the V4's model, though its RetroArch has the
# same patches.
#
# Cases (each a RESULT line; "ends": SIGTERM ends it):
#   normal-*   10 s of play, then SIGTERM: both end; the patched one logs no recovery and has retroarch.cfg's buffer
#              (audio_latency 64 on the mixer's periods of 512: 3072 frames in 6 periods).
#   sleep-*    3 sleeps 4 s apart, the buffer kept full (HARNESS_FULL=1): upstream waits for ever only when less than
#              one period is free at the wake. Upstream: stuck in poll() after a wake, still running 3 s after SIGTERM.
#              Patched: a "recover where=avail state=SUSPENDED" line after each wake, play goes on, ends.
#   stall-*    snd_pcm_wait() never finds room after 300 waits (tests/h700_ra_alsa/stall_shim.c). Upstream: stuck,
#              SIGTERM ignored. Patched: timeouts, ~3 frames a second, ends.
#   thread-*   the alsathread driver (the Dreamcast's on every chip): normal play, and 3 sleeps as sleep-*. Both: play
#              goes on after each wake, ends; the patched one logs no PaperPlane line in normal play.
#   stop-patched, thread-stop-*   as sleep-patched (the buffer about half full, as rate control holds it) and
#              thread-sleep-*, with SIGSTOP 0.3 s before each sleep and SIGCONT after it, as the H700 menu does in a
#              game. Expected: as those cases.
#   thread-stall-*, thread-stallsleep-*, thread-free-*   alsathread with tests/h700_ra_alsa/thread_stall_shim.c: after
#              4 s the PCM stays RUNNING but takes no samples, as the RG SP's sound DMA can.
#              stall: 6 s, then SIGTERM. Upstream: frozen, SIGTERM ignored. Patched: "thread stalled", silent play (at
#              least 30 frames a second), ends.
#              stallsleep: a stopped sleep in the stall, then the stall ends. Upstream: at most 1 heartbeat in the
#              stall. Patched: play in it, "thread sound back" after it, play goes on, ends.
#              free: audio sync off, SIGTERM 2 s into the stall. Upstream: stuck in sthread_join(). Patched: ends
#              within 1 s.
#   thread-xrun-*   20 s of play with the shim but no stall: both drivers' snd_pcm_recover() calls side by side.
#              Reported, not judged.
#
# Usage: sh tests/run_h700_ra_alsa_sleep.sh            (all cases, two boots)
#        BOOTS="sleep-patched" sh tests/run_h700_ra_alsa_sleep.sh
# Output: out/h700-ra-alsa-sleep/output.txt; exits 0 if every case did what is said above.
# The first run builds the test image (network for Debian's snapshot archive).
set -eu
cd "$(dirname "$0")/.."
OUT=out/h700-ra-alsa-sleep
# Upstream first: a killed upstream run must not stop the next run from opening the device.
# Two boots (groups separated by a space), so that neither nears qemu's 900 s limit.
BOOTS=${BOOTS:-"normal-upstream,normal-patched,sleep-upstream,sleep-patched,stall-upstream,stall-patched,thread-normal-upstream,thread-sleep-upstream,stop-patched,thread-stop-upstream thread-stall-upstream,thread-stallsleep-upstream,thread-free-upstream,thread-xrun-upstream,thread-normal-patched,thread-sleep-patched,thread-stop-patched,thread-stall-patched,thread-stallsleep-patched,thread-free-patched,thread-xrun-patched"}
# The "patched" builds: these patches of PaperPlane's packages/retroarch/patches (RetroArch is PaperPlane's
# package), in this order (each touches its own file: alsa.c, alsathread.c).
PATCHES=${PATCHES:-"0002-alsa-recover.patch 0004-alsathread-recover.patch"}
DF=tests/h700_ra_alsa/Dockerfile
IMG="paperplane-menu-h700-alsa-test:$(shasum -a 256 $DF | cut -c1-12)"
# The test image starts from an earlier image of the shared build environment, kept (its FROM line): rebuilding
# the test image on PaperPlane's glibc SDK needs QEMU and Debian's kernel from the network.
. scripts/trixie_env.sh
grep -qx "FROM paperplane-menu-trixie:trixie-20261101T000000Z-08fb940309a6" $DF || { echo "$DF: FROM is not the kept build-environment image"; exit 1; }
trixie_ready >/dev/null
docker image inspect "$IMG" >/dev/null 2>&1 || docker build --platform linux/arm64 -t "$IMG" -f $DF tests/h700_ra_alsa

# RetroArch's pinned archive: PaperPlane's download cache entry (its packages/retroarch/package.json source).
ra=$(python3 -I -c 'import json, os, sys
s = json.load(open(os.path.join(sys.argv[1], "packages/retroarch/package.json")))["source"]
print(os.path.join(os.path.expanduser(os.environ.get("PP_DL") or "~/.cache/paperplane"), "sha256", s["sha256"]))' "$BASE")
[ -f "$ra" ] || { echo "no $ra: RetroArch's archive is not in the download cache (PaperPlane's tools/fetch.py)"; exit 1; }
mkdir -p $OUT
docker run -i --rm --name "pp-h700-alsa-test-$$" --platform linux/arm64 --pull=never --network none \
  -e RA_TARBALL="/src/retroarch.tar.gz" -e BOOTS="$BOOTS" -e PATCHES="$PATCHES" \
  -v "$ra":/src/retroarch.tar.gz:ro -v "$BASE/packages/retroarch/patches":/patches:ro -v "$PWD/tests/h700_ra_alsa":/t:ro \
  -v "$(python3 -I scripts/render_frontend.py --platform h700)/overlay/etc/asound.conf":/asound.conf:ro \
  "$IMG" sh /t/inner.sh > $OUT/output.txt 2>&1 || true

O=$OUT/output.txt
fail=0
expect() { # case, pattern that its RESULT line must match
  if grep -q "^RESULT $1: $2" $O; then echo "ok   $1: $(grep "^RESULT $1:" $O | cut -d: -f2-)"
  else echo "FAIL $1: $(grep "^RESULT $1:" $O | cut -d: -f2- || echo 'no result')"; fail=1; fi
}
# beats NAME: the heartbeats of case NAME between its "SHIM stall on" and its "SHIM stall off" (or its
# quit), as "count rate" (rate: frames a second from the first of them to the last).
beats() {
  grep "^LOG $1: " $O | awk '$4 == "SHIM" && $6 == "on" { on = 1; next }
    ($4 == "SHIM" && $6 == "off") || ($4 == "HARNESS" && $5 ~ /^quit=/) { on = 0; next }
    on && $4 == "HARNESS" && $5 == "beat" { fr = $6; sub("frame=", "", fr); n++
      if (n == 1) { f0 = fr; t0 = $3 }; f1 = fr; t1 = $3 }
    END { printf "%d %.0f\n", n, (t1 > t0) ? (f1 - f0) / (t1 - t0) : 0 }'
}
for c in $(echo $BOOTS | tr ', ' '  '); do
  case $c in
  thread-stall-upstream|thread-free-upstream) expect $c "still running" ;;
  thread-*) expect $c "exited rc=0" ;;
  *-patched|normal-upstream) expect $c "exited rc=0" ;;
  sleep-upstream|stall-upstream) expect $c "still running" ;;
  esac
  case $c in
  normal-patched)
    if grep "^LOG normal-patched:" $O | grep -q 'PaperPlane: \(recover\|wait timeout\|gave up\)'; then
      echo "FAIL normal-patched: logged a recovery in normal play"; fail=1; fi
    # the buffer and period RetroArch gets from this alsa-lib and asound.conf (its wait threshold is one period)
    if grep "^LOG normal-patched:" $O | grep -q 'Period: 6 periods per buffer (512 frames' \
       && grep "^LOG normal-patched:" $O | grep -q 'Buffer size: 3072 frames'; then
      echo "     normal-patched: a buffer of 3072 frames in periods of 512"
    else echo "FAIL normal-patched: not a buffer of 3072 frames in periods of 512"; fail=1; fi ;;
  sleep-patched)
    r=$(grep -c '^LOG sleep-patched: .*PaperPlane: recover where=avail state=SUSPENDED .* rc=0 now=PREPARED' $O || true)
    echo "     sleep-patched: $r recoveries from SUSPENDED (3 sleeps)"
    [ "$r" -ge 3 ] || fail=1 ;;
  sleep-upstream)
    if grep -A6 "^RESULT sleep-upstream" $O | grep -q 'wchan=do_sys_poll' \
       && grep -A6 "^RESULT sleep-upstream" $O | grep -q '/dev/snd/timer'; then
      echo "     sleep-upstream: in poll() with /dev/snd/timer open, as on the RG SP"
    else echo "FAIL sleep-upstream: not in poll() on the timer"; fail=1; fi ;;
  stall-patched)
    grep -q '^LOG stall-patched: .*PaperPlane: wait timeout' $O || { echo "FAIL stall-patched: no timeout logged"; fail=1; } ;;
  stop-patched)
    r=$(grep -c '^LOG stop-patched: .*PaperPlane: recover .* rc=0 ' $O || true)
    echo "     stop-patched: $r recoveries (3 stopped sleeps)"
    [ "$r" -ge 3 ] || fail=1 ;;
  thread-normal-patched)
    # an XRUN recovery may happen in QEMU's emulation, upstream's as often (thread-xrun-*): not counted
    if grep "^LOG $c:" $O | grep -v 'thread recover where=[a-z]* state=XRUN .* rc=0 now=PREPARED' \
       | grep -q 'PaperPlane: \(thread recover\|thread wait timeout\|thread gave up\|thread stalled\|write dropped\)'; then
      echo "FAIL $c: logged a timeout, a give-up or a recovery other than from XRUN in normal play"; fail=1; fi
    echo "     $c: $(grep -c "^LOG $c: .*PaperPlane: thread recover .*state=XRUN" $O) XRUN recoveries" ;;
  thread-xrun-*)
    echo "     $c: $(grep -c "^LOG $c: .*SHIM recover" $O) recoveries (snd_pcm_recover) in 20 s of play" ;;
  thread-stall-upstream|thread-free-upstream)
    if grep -q "^LOG $c: .*SHIM stall on" $O; then
      echo "     $c: the stall began; $(beats $c | cut -d' ' -f1) heartbeats in it"
    else echo "FAIL $c: the stall did not begin"; fail=1; fi ;;
  thread-stall-patched)
    set -- $(beats $c)
    echo "     $c: $1 heartbeats in the stall, $2 frames a second"
    { [ "$1" -ge 4 ] && [ "$2" -ge 30 ]; } || { echo "FAIL $c: play did not go on in the stall"; fail=1; }
    grep -q "^LOG $c: .*PaperPlane: thread stalled" $O || { echo "FAIL $c: no 'thread stalled' line"; fail=1; } ;;
  thread-stallsleep-upstream)
    set -- $(beats $c)
    echo "     $c: $1 heartbeats in the stall (frozen: at most 1)"
    [ "$1" -le 1 ] || { echo "FAIL $c: upstream played in the stall"; fail=1; } ;;
  thread-stallsleep-patched)
    set -- $(beats $c)
    echo "     $c: $1 heartbeats in the stall"
    [ "$1" -ge 3 ] || { echo "FAIL $c: play did not go on in the stall"; fail=1; }
    grep -q "^LOG $c: .*PaperPlane: thread sound back" $O || { echo "FAIL $c: no 'thread sound back' line"; fail=1; }
    # after the stall: heartbeats with no long gap
    r=$(grep "^LOG $c: " $O | awk '$4 == "SHIM" && $6 == "off" { off = 1; next } off && $4 == "HARNESS" && $5 == "beat" {
         g = $7; sub("worst_gap_ms=", "", g); if (g + 0 < 200) n++ } END { print n + 0 }')
    echo "     $c: $r heartbeats without a gap after the stall"
    [ "$r" -ge 2 ] || { echo "FAIL $c: play did not go on after the stall"; fail=1; } ;;
  thread-free-patched)
    ms=$(grep "^RESULT $c: exited" $O | tr -d '\r' | sed 's/.* \([0-9]*\) ms after SIGTERM/\1/')
    echo "     $c: ended ${ms:-?} ms after SIGTERM, in the stall"
    [ -n "$ms" ] && [ "$ms" -le 1000 ] || { echo "FAIL $c: not ended within 1 s"; fail=1; } ;;
  thread-sleep-*|thread-stop-*)
    # each sleep is a heartbeat with a gap of seconds; play has gone on if a normal one follows it
    r=$(grep "^LOG $c: .*HARNESS beat" $O | awk '{g = $NF; sub("worst_gap_ms=", "", g)
         if (g + 0 >= 5000) gap = 1; else if (gap && g + 0 < 200) { n++; gap = 0 } } END { print n + 0 }')
    echo "     $c: play went on after $r of 3 sleeps"
    [ "$r" -ge 3 ] || fail=1 ;;
  esac
done
if grep -q 'SLEEP done rc=[1-9]' $O || ! grep -q 'GUEST power states: .*freeze' $O; then
  echo "FAIL a sleep did not happen in the guest"; fail=1; fi
echo "output: $O"
exit $fail
