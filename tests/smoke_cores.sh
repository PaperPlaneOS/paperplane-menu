#!/bin/sh
# Runs inside the shared build environment (scripts/trixie_env.sh; see tests/run_smoke_cores.sh): the real RetroArch binary
# and real cores, on the build computer's arm64 CPU, with null video and audio. It shows the
# core loads, the gpSP JIT runs, exit works, the save path works and the timing markers
# appear. It does not touch KMS, the GPU or ALSA: those need the device.
set -u
# need FILE...: the built files this test runs; a missing one stops it at once (tests/suites.json "inputs").
need() {
  _need=0
  for _f; do [ -e "$_f" ] || { echo "FAIL not built: $_f"; _need=1; }; done
  [ $_need = 0 ] || { echo "SMOKE-FAILED"; exit 1; }
}
# started LOG: RetroArch got as far as its main() (its PP_TIMING ra_main line in LOG). If not, no check after this
# can pass: the script stops here with the log's end, instead of waiting out every check's timeout.
started() {
  grep -q 'PP_TIMING ra_main' "$1" && return 0
  echo "FAIL RetroArch did not start ($1): the remaining checks were not run"; tail -20 "$1"
  [ -z "${pid:-}" ] || kill -9 $pid 2>/dev/null
  echo "SMOKE-FAILED"; exit 1
}
RA=/repo/out/retroarch/retroarch
CORES=${CORES:-/repo/out/cores}
need $RA $CORES/gpsp_libretro.so /repo/out/system-files/ppsspp-system.tar \
  /repo/out/frontend-files/rk3326/overlay/frontend/paperplane/retroarch.cfg
W=/tmp/smoke
rm -rf $W; mkdir -p $W/saves $W/states $W/bios
cd $W
python3 -I /repo/tests/make_test_roms.py $W/roms

# PaperPlane's Mesa and glvnd's run-time libraries (mounted by the runner): RetroArch's libraries, as on the root.
# Null video never draws with them.
tar -xzf /mesa/mesa-install.tar.gz -C / && cp -a /mesa/glvnd/usr/. /usr/ && ldconfig

# The real settings, as on the device, with only drivers and folders replaced.
cp /repo/out/frontend-files/rk3326/overlay/frontend/paperplane/retroarch.cfg $W/cfg
cat > $W/append <<CFG
video_driver = "null"
video_context_driver = ""
audio_driver = "null"
input_joypad_driver = "null"
savefile_directory = "$W/saves"
savestate_directory = "$W/states"
system_directory = "$W/bios"
core_options_path = "$W/core-options.cfg"
libretro_directory = "/repo/out/cores"
CFG
python3 -I - "$W/roms" <<'PY'
import sys, zipfile
d = sys.argv[1]
with zipfile.ZipFile(d + "/zipped.zip", "w") as z:
    z.write(d + "/test.gba", "zipped.gba")
PY

fail=0

printf 'video_refresh_rate = "59.999"\n' > $W/runtime
# upto LOG TEXT: until RetroArch ($pid) has logged TEXT; fails if it ends first or after 60 s.
upto() {
  i=0
  while ! grep -qF "$2" "$1"; do
    if ! kill -0 $pid 2>/dev/null || [ $i -ge 1200 ]; then grep -qF "$2" "$1"; return; fi
    sleep 0.05; i=$((i + 1))
  done
}
run_one() { # core rom [noframe]
  log=$W/log.txt
  rm -f "$log" # a line left from the last run must not end this run's wait
  $RA --verbose --config $W/cfg --appendconfig "$W/runtime|$W/append" -L "$CORES/$1" "$W/roms/$2" >"$log" 2>&1 &
  pid=$!
  # Up: its first frame, or for a core that sends none (noframe, below) its game loaded (the core's geometry line).
  # Then it must still be running half a second later.
  up="PP_TIMING ra_first_frame"; [ "${3:-}" = noframe ] && up="[Core] Geometry:"
  upto "$log" "$up" || { started "$log"; echo "FAIL $1: no '$up' in its log"; fail=1; }
  sleep 0.5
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
  echo "$1 rc=$rc ra_main=$main ra_first_frame=$first"
  if grep -q 'Failed to append config' "$log"; then echo "FAIL append config"; fail=1; fi
  # noframe: the core asks RetroArch whether video is wanted, and null video says no, so it
  # never sends a frame (snes9x, libretro/libretro.cpp, GET_AUDIO_VIDEO_ENABLE).
  [ "${3:-}" = noframe ] && first=1
  [ "$rc" = 0 ] && [ "$first" = 1 ] && [ "$main" = 1 ] || { fail=1; tail -8 "$log"; }
}

run_one gpsp_libretro.so test.gba
grep -E "Unknown|Rotation|rotation|Autodetect" $W/log.txt | head -5
run_one gpsp_libretro.so zipped.zip
run_one gambatte_libretro.so test.gb
run_one fceumm_libretro.so test.nes
grep -E 'dynarec|Dynarec|JIT|\[Core\]' $W/log.txt | head -3

# Every other core, each with a program of its own, as the menu starts them.
run_one snes9x_libretro.so test.sfc noframe
run_one picodrive_libretro.so test.md
run_one picodrive_libretro.so test.32x
run_one picodrive_libretro.so test.sms
run_one picodrive_libretro.so test.gg
run_one picodrive_libretro.so test.sg
run_one pcsx_rearmed_libretro.so test.exe
grep -E 'dynarec|ari64|HLE|BIOS' $W/log.txt | head -4
run_one mednafen_pce_fast_libretro.so test.pce
run_one race_libretro.so test.ngp
run_one race_libretro.so test.ngc
run_one mednafen_wswan_libretro.so test.wsc
run_one mednafen_wswan_libretro.so test.ws
run_one potator_libretro.so test.sv
run_one stella_libretro.so test.a26
run_one handy_libretro.so test.lnx
run_one fbneo_libretro.so pptest.zip
run_one pokemini_libretro.so test.min
run_one fake08_libretro.so test.p8
# PPSSPP, with its files in the system folder as the image has them for PSP (PaperPlane's ppsspp-system.tar: the menu's
# pp_system_dir); null video: its software renderer. Its JIT is on (PPSSPP's default; ppsspp_cpu_core).
tar -xf /repo/out/system-files/ppsspp-system.tar -C $W/bios
run_one ppsspp_libretro.so test.elf
grep -E 'PPSSPP v?1\.|Module PPTEST|Using .* backend|Core system files' $W/log.txt | head -4
# mGBA, the Super Game Boy core. A Game Boy file for it would need the boot logo bytes, which
# this repository does not carry, so it runs the GBA test program: the core loads and runs.
# The SGB model option is not exercised here.
run_one mgba_libretro.so test.gba
# Mega-CD needs a BIOS from the user. Without one the core must not crash: it either refuses
# (rc 1) or keeps running until stopped (124).
timeout 6 $RA --config $W/cfg --appendconfig "$W/runtime|$W/append" -L "$CORES/picodrive_libretro.so" "$W/roms/test.cue" >$W/scd.log 2>&1
rc=$?
echo "picodrive_libretro.so test.cue (no BIOS) rc=$rc"
[ "$rc" = 1 ] || [ "$rc" = 124 ] || { fail=1; tail -8 $W/scd.log; }
grep -iE 'bios|cd' $W/scd.log | head -3
ls -la $W/saves | tail -3
ls -la $W/core-options.cfg 2>&1
touch $W/check; find / -xdev -newer $W/cfg -type f -not -path '/tmp/*' -not -path '/proc/*' -not -path '/sys/*' 2>/dev/null | head -10

# A file that cannot load: RetroArch must exit by itself, non-zero, so the menu can report it.
printf 'not a rom' > $W/roms/bad.nes
timeout 10 $RA --config $W/cfg --appendconfig $W/append -L "$CORES/fceumm_libretro.so" "$W/roms/bad.nes" >/dev/null 2>&1
echo "bad rom rc=$?"
timeout 10 $RA --config $W/cfg --appendconfig $W/append -L "$CORES/no_such_core.so" "$W/roms/test.gba" >/dev/null 2>&1
echo "missing core rc=$?"

# The real button path: linuxraw on a stand-in /dev/input/js0, with the numbers and hotkeys in
# the real settings. F+L2 must write a save state, and F+Start must end RetroArch with rc 0.
sed -i '/input_joypad_driver/d' $W/append
rm -rf /dev/input; mkdir -p /dev/input; mkfifo /dev/input/js0
python3 -I - "$W/hotkey.log" <<'PY' &
import os, struct, sys, time
fd = os.open("/dev/input/js0", os.O_RDWR)
def btn(n, v):
    os.write(fd, struct.pack("<IhBB", 0, v, 1, n))
# linuxraw has the pad open by RetroArch's first frame.
end = time.monotonic() + 60
while time.monotonic() < end:
    try:
        with open(sys.argv[1]) as fh:
            if "PP_TIMING ra_first_frame" in fh.read():
                break
    except FileNotFoundError:
        pass
    time.sleep(0.05)
else:
    sys.exit("pad: no first frame in " + sys.argv[1])  # no buttons: the checks that need them fail
btn(16, 1); time.sleep(0.4)     # F down
btn(6, 1); time.sleep(0.2); btn(6, 0); time.sleep(0.6)    # F+L2: save state
btn(13, 1); time.sleep(0.2); btn(13, 0); time.sleep(0.2)  # F+Start: quit
btn(16, 0)
time.sleep(60)  # the pad stays open until RetroArch has ended (stopped below)
PY
writer=$!
timeout 12 $RA --verbose --config $W/cfg --appendconfig $W/append -L "$CORES/gpsp_libretro.so" "$W/roms/test.gba" >$W/hotkey.log 2>&1
rc=$?
kill $writer 2>/dev/null; wait $writer 2>/dev/null
echo "hotkey exit rc=$rc (124 would mean it never quit)"
grep -E 'LinuxRaw|Joypad|joypad' $W/hotkey.log | head -4
ls -la $W/states | tail -2
[ "$rc" = 0 ] || { fail=1; tail -15 $W/hotkey.log; }
ls $W/states/test.state >/dev/null 2>&1 || { echo "FAIL no save state"; fail=1; }
rm -rf /dev/input
echo 'input_joypad_driver = "null"' >> $W/append

# A launch crash seen on gpSP came from address layout, so repeat it.
n=0; bad=0
while [ $n -lt 20 ]; do
  MALLOC_ARENA_MAX=1 timeout -s TERM 1 $RA --config $W/cfg --appendconfig $W/append -L "$CORES/gpsp_libretro.so" "$W/roms/test.gba" >/dev/null 2>&1
  rc=$?
  case $rc in 0|124) ;; *) bad=$((bad+1)); echo "launch $n rc=$rc" ;; esac
  n=$((n+1))
done
echo "gpsp launches=$n crashes=$bad"
[ "$bad" = 0 ] || fail=1
[ "$fail" = 0 ] && echo SMOKE-OK || echo SMOKE-FAILED
exit $fail
