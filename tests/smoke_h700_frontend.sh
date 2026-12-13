#!/bin/sh
# The RG SP's packed frontend (out/frontend-h700) in the Debian trixie image RetroArch was built in
# (the shared build environment, scripts/trixie_env.sh): RetroArch and the 13 cores that need no GPU as packed, run by
# PaperPlane's pinned loader with its pinned libraries and Mesa only (ld.so --library-path; nothing of the image's own
# /usr/lib is needed: the loader's resolution is printed), with the packed retroarch.cfg and the
# menu's chain of append files, video, audio and joypad set to null for a container (no GPU, KMS
# or ALSA device). Each core loads a generated test program (tests/make_test_roms.py), draws a
# frame where it can and stops on SIGTERM with rc 0; RetroArch's own menu does the same; then the
# hotkeys with this device's button numbers on a stand-in js0: Menu+R1 writes a save state and
# Menu+Start quits with rc 0. Run by tests/run_smoke_h700_frontend.sh. Mounts: /stage (the folder
# as staged: frontend/paperplane/... and the overlay),
# /ref/libs, /ref/mesa and /ref/glvnd (PaperPlane's games library set, Mesa install tree and, for Mesa built with
# glvnd, glvnd's run-time set: GAMES_LIBS, MESA_INSTALL and GLVND_DIR's root/), /roms,
# /res, all read only but /res.
set -u
LIBS=/ref/libs/usr/lib/aarch64-linux-gnu:/ref/mesa/usr/lib/aarch64-linux-gnu:/ref/glvnd/usr/lib/aarch64-linux-gnu
LD=/ref/libs/usr/lib/aarch64-linux-gnu/ld-linux-aarch64.so.1
FE=/frontend/paperplane
fail=0
rm -rf /frontend /mnt/games /run/user/0 /tmp/smoke
mkdir -p $FE /mnt/games/Bios /mnt/games/Saves /mnt/games/States /mnt/games/Screenshots /mnt/games/PaperPlane /run/user/0 /tmp/smoke
W=/tmp/smoke

# The folder as PaperPlane's builder stages it (run_smoke_h700_frontend.sh unpacks the zip on the
# host: this image's Python is the minimal one): the zip's files under the root path, the overlay.
cp -R /stage/. /
[ -f $FE/retroarch ] || { echo "FAIL not built: $FE/retroarch (the folder has no RetroArch)"; exit 1; }
echo "$(find $FE -type f | wc -l) files under $FE"
grep -q 'pcm "hw:0,0"' /etc/asound.conf && echo "asound.conf from the overlay"

# RetroArch through the pinned loader: the same process (its pid gets the SIGTERM).
RA="$LD --library-path $LIBS $FE/retroarch"
echo "== resolution (the pinned loader and libraries only)"
$LD --list --library-path $LIBS $FE/retroarch | tee $W/ldd.txt
if grep -v -E "(=> /ref/|^\s*linux-vdso|^\s*/ref/)" $W/ldd.txt | grep -q .; then echo "FAIL a library from outside the pinned set"; fail=1; fi
for c in $FE/cores/*.so; do
  $LD --list --library-path $LIBS "$c" > $W/ldd-core.txt 2>&1 || { echo "FAIL $c"; cat $W/ldd-core.txt; fail=1; }
  grep -v -E "(=> /ref/|^\s*linux-vdso|^\s*/ref/)" $W/ldd-core.txt | grep -q . && { echo "FAIL $c outside the pinned set"; fail=1; }
done
echo "cores resolved: $(ls $FE/cores | wc -l)"

# The menu's chain: retroarch.cfg, then the runtime file, then the user's append file; this test's
# null drivers go in that last one, as a user's would.
printf 'video_refresh_rate = "60.000"\nsystem_directory = "/mnt/games/Bios"\n' > $W/runtime.cfg
cat > $W/append.cfg <<CFG
video_driver = "null"
video_context_driver = ""
audio_driver = "null"
input_joypad_driver = "null"
CFG
export HOME=/run/user/0 MALLOC_ARENA_MAX=1 MESA_SHADER_CACHE_DISABLE=true TZ=UTC0
export PP_RA_CONFIG_FROM=$FE/retroarch.cfg PP_RA_CONFIG_SAVE=/mnt/games/PaperPlane/retroarch.cfg \
  PP_RA_CONFIG_DEFAULTS=$FE/retroarch-defaults.cfg

run_one() { # core program seconds [noframe]
  log=$W/log-$1.txt
  $RA --verbose --config $FE/retroarch.cfg --appendconfig "$W/runtime.cfg|$W/append.cfg" -L "$FE/cores/$1" "/roms/$2" >"$log" 2>&1 &
  pid=$!
  sleep "$3"
  if ! kill -0 $pid 2>/dev/null; then
    wait $pid; rc=$?
    echo "FAIL $1: exited early rc=$rc"; tail -5 "$log"; fail=1; return
  fi
  kill -TERM $pid
  i=0
  while kill -0 $pid 2>/dev/null && [ $i -lt 50 ]; do sleep 0.1; i=$((i+1)); done
  if kill -0 $pid 2>/dev/null; then echo "FAIL $1: did not stop on SIGTERM"; kill -9 $pid; fail=1; fi
  wait $pid; rc=$?
  first=$(grep -c 'PP_TIMING ra_first_frame' "$log")
  main=$(grep -c 'PP_TIMING ra_main' "$log")
  echo "$1 $2 rc=$rc ra_main=$main ra_first_frame=$first"
  [ "${4:-}" = noframe ] && first=1
  [ "$rc" = 0 ] && [ "$first" = 1 ] && [ "$main" = 1 ] || { fail=1; tail -8 "$log"; }
}

echo "== the 13 cores (null video, audio and joypad; SIGTERM)"
run_one gpsp_libretro.so test.gba 3
run_one gambatte_libretro.so test.gb 2
run_one fceumm_libretro.so test.nes 2
run_one snes9x_libretro.so test.sfc 3 noframe
run_one picodrive_libretro.so test.md 3
run_one pcsx_rearmed_libretro.so test.exe 3
run_one mednafen_pce_fast_libretro.so test.pce 2
run_one race_libretro.so test.ngp 2
run_one mednafen_wswan_libretro.so test.wsc 2
run_one potator_libretro.so test.sv 2
run_one pokemini_libretro.so test.min 2
run_one fake08_libretro.so test.p8 3
run_one mgba_libretro.so test.gba 3

echo "== RetroArch's own menu, no game"
$RA --verbose --config $FE/retroarch.cfg --appendconfig "$W/runtime.cfg|$W/append.cfg" --menu > $W/menu.log 2>&1 &
pid=$!; sleep 2; kill -TERM $pid; wait $pid; rc=$?
echo "menu rc=$rc ra_first_frame=$(grep -c 'PP_TIMING ra_first_frame' $W/menu.log)"
[ "$rc" = 0 ] || fail=1
grep -E 'Configuration file|Loading config|appendconfig|Appending config' $W/menu.log | head -4

echo "== hotkeys with this device's numbers on a stand-in js0 (Menu 10, R1 5, Start 9)"
sed -i '/input_joypad_driver/d' $W/append.cfg
rm -rf /dev/input; mkdir -p /dev/input; mkfifo /dev/input/js0
python3 -I - <<'PY' &
import os, struct, time
fd = os.open("/dev/input/js0", os.O_RDWR)
def btn(n, v):
    os.write(fd, struct.pack("<IhBB", 0, v, 1, n))  # struct js_event: time, value, type (button), number
time.sleep(2.5)
btn(10, 1); time.sleep(0.4)
btn(5, 1); time.sleep(0.2); btn(5, 0); time.sleep(0.6)
btn(9, 1); time.sleep(0.2); btn(9, 0); time.sleep(0.2)
btn(10, 0)
time.sleep(3)
PY
writer=$!
timeout 12 $LD --library-path $LIBS $FE/retroarch --verbose --config $FE/retroarch.cfg \
  --appendconfig "$W/runtime.cfg|$W/append.cfg" -L "$FE/cores/gpsp_libretro.so" /roms/test.gba > $W/hotkey.log 2>&1
rc=$?
wait $writer 2>/dev/null
echo "Menu+Start rc=$rc (124 = never quit)"
grep -iE 'linuxraw' $W/hotkey.log | head -3
ls /mnt/games/States/test.state* >/dev/null 2>&1 && echo "Menu+R1: save state written" || { echo "FAIL no save state"; fail=1; }
[ "$rc" = 0 ] || fail=1
rm -rf /dev/input

cp $W/*.log $W/*.txt /res/ 2>/dev/null
[ "$fail" = 0 ] && echo SMOKE-OK || echo SMOKE-FAILED
exit $fail
