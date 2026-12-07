#!/bin/sh
# Runs inside the shared build environment (scripts/trixie_env.sh; see tests/run_smoke_retroarch_resume.sh): the
# real, patched RetroArch (PaperPlane's packages/retroarch/patches/0003-resume-into-game.patch) of one chip (CHIP=rk3326 or h700) with null
# video and audio, the chip's real retroarch.cfg and retroarch-protected.cfg, real cores and GAMES at /mnt/games as on
# the device (the container is thrown away). Checks the resume state: the menu's request then SIGTERM writes it
# (compressed or not, as savestate_file_compression says), the screen file (the core's own frame, version 2 header)
# and the result; a plain SIGTERM writes nothing; a launch with PP_RESUME_LOAD loads it after the first frame, also
# with Auto Load State on and an .auto there, and logs the load's parts only with PP_RESUME_TESTLOG=1; a bad or missing
# file ends RetroArch with 75 before anything is written; RetroArch's own menu gives "none"; a request into a folder
# that is not there gives "failed" and leaves no .tmp; hardcore in the settings skips the load. The game switcher's exit
# save (0008-game-switcher.patch): with PP_SWITCHER_FRAME every quit writes the auto state and the frame, a resume
# request wins, hardcore writes the frame alone, savestate_auto_save does not write the state twice, the state loads
# with PP_RESUME_LOAD, the state is RetroArch's RZIP at level 1 with its parts' ms in the line, RetroArch's own auto
# load reads it, the game's sound closes at the save (alsa, alsathread over ALSA's null device), also while a core's own
# thread pushes sound without a pause (tests/ra_thread_core.c, as Flycast's), the Saving screen is due only for a save
# still running after 500 ms (label_ms; PP_SWITCHER_TEST_MS makes a save that slow, on a test run only). The hold's end
# for a software core: its first new frame after the load is marked (PP_RESUME_TESTLOG). One save for every quit that
# saves: the resume request's (the menu's switch of output and its power-off) is the switcher's save too: RZIP at level
# 1 with its parts in the line, the sound closed, the Saving screen due after 500 ms only with the request's label line,
# the screen file beside the state, a frame only with a state. PSP (PPSSPP) with its files in the system folder: the
# switcher's save and the resume request's, and their loads (the save's sizes and parts said). Not a timing test. The GPU
# read-back, the hold itself and the Saving screen's drawing need a GPU and KMS: not here (null video). The menu's
# folders per system: the in-game save and the auto state go there, PSP's memory stick stays at Saves.
set -u
CHIP=${CHIP:-rk3326}
# need FILE...: the built files this test runs; a missing one stops it at once (tests/suites.json "inputs").
need() {
  _need=0
  for _f; do [ -e "$_f" ] || { echo "FAIL not built: $_f"; _need=1; }; done
  [ $_need = 0 ] || { echo "RA-RESUME-SMOKE-FAILED ${CHIP}"; exit 1; }
}
# started LOG: RetroArch got as far as its main() (its PP_TIMING ra_main line in LOG). If not, no check after this
# can pass: the script stops here with the log's end, instead of waiting out every check's timeout.
started() {
  grep -q 'PP_TIMING ra_main' "$1" && return 0
  echo "FAIL RetroArch did not start ($1): the remaining checks were not run"; tail -20 "$1"
  [ -z "${pid:-}" ] || kill -9 $pid 2>/dev/null
  echo "RA-RESUME-SMOKE-FAILED ${CHIP}"; exit 1
}
W=/tmp/raresume
rm -rf $W /mnt/games; mkdir -p $W/run /mnt/games/PaperPlane/resume /mnt/games/Saves /mnt/games/States /mnt/games/Screenshots /mnt/games/Bios
mkdir -p /frontend/paperplane/cores
cd $W
python3 -I /repo/tests/make_test_roms.py $W/roms >/dev/null
export PAPERPLANE_RUN=$W/run

# PaperPlane's Mesa and glvnd's run-time libraries (mounted by the runner): RetroArch's libraries, as on every chip's root.
tar -xzf /mesa/mesa-install.tar.gz -C / && cp -a /mesa/glvnd/usr/. /usr/ && ldconfig
if [ "$CHIP" = h700 ]; then
  BIN=/repo/out/h700-retroarch/retroarch; CORES=/repo/out/h700-cores; OVL=/repo/out/frontend-files/h700/overlay/frontend/paperplane
  SYSF=/repo/out/h700-system-files/ppsspp-system.tar
else
  BIN=/repo/out/retroarch/retroarch; CORES=/repo/out/cores; OVL=/repo/out/frontend-files/rk3326/overlay/frontend/paperplane
  SYSF=/repo/out/system-files/ppsspp-system.tar
fi
need $BIN $CORES/gpsp_libretro.so $SYSF $OVL/retroarch.cfg $OVL/retroarch-protected.cfg
cp $BIN /frontend/paperplane/retroarch; RA=/frontend/paperplane/retroarch
mkdir -p $W/root
BASE=$W/root/retroarch.cfg
cp $OVL/retroarch.cfg $BASE
cp $OVL/retroarch-protected.cfg $W/root/retroarch-protected.cfg
printf 'video_driver = "null"\nvideo_context_driver = ""\naudio_driver = "null"\n' > $W/append
STATE=/mnt/games/PaperPlane/resume/game.state
SCREEN=/mnt/games/PaperPlane/resume/screen
fail=0
ok() { echo "OK   $*"; }
bad() { echo "FAIL $*"; fail=1; }

# upto LOG TEXT: until RetroArch ($pid) has logged TEXT; fails if it ends first or after 60 s.
upto() {
  i=0
  while ! grep -qF "$2" "$1"; do
    if ! kill -0 $pid 2>/dev/null || [ $i -ge 1200 ]; then grep -qF "$2" "$1"; return; fi
    sleep 0.05; i=$((i + 1))
  done
}
# run NAME APPEND CORE ROM UP [request]: RetroArch until it has logged UP (the line the step's checks need), then
# SIGTERM, after the menu's request when asked; with LOAD=<file> set before it, the launch has PP_RESUME_LOAD=<file>,
# with TESTLOG=1 PP_RESUME_TESTLOG=1 (that run only), with SW=<file> PP_SWITCHER_FRAME=<file> (that run only); with
# AFTER=<seconds> the SIGTERM that long after UP (that run only).
run() {
  name=$1 app=$2 r_core=$3 r_rom=$4 r_up=$5 req=${6:-}
  rm -f $W/run/resume-result $W/run/switcher-result $W/$name.log
  if [ "$r_rom" = menu ]; then set -- --menu; else set -- -L "$r_core" "$r_rom"; fi
  if [ -n "${LOAD:-}" ]; then export PP_RESUME_LOAD=$LOAD; else unset PP_RESUME_LOAD; fi
  if [ -n "${TESTLOG:-}" ]; then export PP_RESUME_TESTLOG=1; else unset PP_RESUME_TESTLOG; fi
  if [ -n "${SW:-}" ]; then export PP_SWITCHER_FRAME=$SW; else unset PP_SWITCHER_FRAME; fi
  after=${AFTER:-}; LOAD= TESTLOG= SW= AFTER=
  $RA --verbose --config $BASE --appendconfig "$W/root/retroarch-protected.cfg|$app" "$@" > $W/$name.log 2>&1 &
  pid=$!
  upto $W/$name.log "$r_up" || { started $W/$name.log; bad "$name: no '$r_up' before SIGTERM"; }
  [ -z "$after" ] || sleep $after
  [ -n "$req" ] && printf '%s\n' "$req" > $W/run/resume-request
  kill -TERM $pid 2>/dev/null; wait $pid; rc=$?
}
result() { cat $W/run/resume-result 2>/dev/null; }
# The screen file's header as "<version> <format> <w> <h> <shown w> <shown h>", or "bad" when its size does not match.
screen_head() {
  python3 -I -c 'import struct,sys
d=open(sys.argv[1],"rb").read()
m,v,f,w,h,n,sw,sh,_,_=struct.unpack("<4sHHHHIHHHH",d[:24])
print("%d %d %d %d %d %d"%(v,f,w,h,sw,sh) if m==b"PPSC" and n==w*h*2 and len(d)==24+n else "bad")' "$1" 2>/dev/null || echo none
}

# The core's frame size (FCEUmm without the overscan lines); "-": none here (Snes9x leaves its frame out with null
# video: the screen is then "none" and no file is written).
for case in "gpsp_libretro.so test.gba 240 160" "snes9x_libretro.so test.sfc - -" "gambatte_libretro.so test.gb 160 144" \
            "fceumm_libretro.so test.nes 256 224"; do
  set -- $case; core=$CORES/$1; rom=$W/roms/$2; fw=$3; fh=$4
  # Running: the first frame, or for the core with none here its game loaded (the core's geometry line).
  running="PP_TIMING ra_first_frame"; [ "$fw" = - ] && running="[Core] Geometry:"
  rm -f $STATE $STATE.tmp $SCREEN

  # 1. A plain SIGTERM (F+Start, a normal stop): no result, no state.
  run plain-$2 $W/append $core $rom "$running"
  [ $rc = 0 ] && [ ! -e $W/run/resume-result ] && [ ! -e $STATE ] && ! grep -q PP_RESUME $W/plain-$2.log \
    && ok "$2: plain SIGTERM writes nothing (rc 0)" || bad "$2: plain SIGTERM rc=$rc result='$(result)'"

  # 2. The request, then SIGTERM: the state (compressed by default) and the result.
  run save-$2 $W/append $core $rom "$running" $STATE
  r=$(result)
  case "$r" in
    "ok bytes="*) size=$(stat -c %s $STATE 2>/dev/null || echo 0)
      [ "$r" != "${r#ok bytes=$size }" ] && [ $rc = 0 ] && [ ! -e $STATE.tmp ] && [ ! -e $W/run/resume-request ] \
        && ok "$2: request + SIGTERM: $r, rc 0" || bad "$2: state size $size against '$r', rc=$rc" ;;
    *) bad "$2: request + SIGTERM gave '$r' rc=$rc"; tail -5 $W/save-$2.log ;;
  esac
  grep -q "^PP_RESUME save=ok bytes=" $W/save-$2.log && ok "$2: PP_RESUME save line in the log" || bad "$2: no save line"
  head -c 4 $STATE | grep -q '#RZI' && ok "$2: compressed (savestate_file_compression default)" || bad "$2: not RZIP"
  #    The screen: the core's own frame at its own size (null video: no viewport, so no shown size).
  sh_=$(screen_head $SCREEN)
  if [ "$fw" = - ]; then
    [ "$sh_" = none ] && [ "$r" != "${r%screen=0 screen_ms=*screen_from=none}" ] && ok "$2: no frame, no screen file" \
      || bad "$2: screen '$sh_', result '$r'"
  else
    [ "$sh_" = "2 1 $fw $fh 0 0" ] && [ "$r" != "${r%screen_from=core}" ] && [ ! -e $SCREEN.tmp ] \
      && ok "$2: screen file ${fw}x$fh, from the core ($sh_)" || bad "$2: screen '$sh_', result '$r'"
  fi
  [ -z "$(ls /mnt/games/States)" ] && ok "$2: nothing in States (the user's slots untouched)" || bad "$2: States has $(ls /mnt/games/States)"

  # 3. The load: after the first frame, and SIGTERM after it ends RetroArch normally.
  LOAD=$STATE run load-$2 $W/append $core $rom "PP_RESUME load="
  grep -q "^PP_RESUME load=ok bytes=[0-9]* frames=1 " $W/load-$2.log && [ $rc = 0 ] && ! grep -q "PP_RESUME timing" $W/load-$2.log \
    && ok "$2: $(grep -o 'PP_RESUME load=.*' $W/load-$2.log), rc 0" || { bad "$2: load rc=$rc"; grep PP_RESUME $W/load-$2.log; }
  #    A test boot's launch (PP_RESUME_TESTLOG=1): the load's parts too.
  LOAD=$STATE TESTLOG=1 run testlog-$2 $W/append $core $rom "PP_RESUME timing"
  grep -q "^PP_RESUME timing file=[0-9]* raw=[0-9]* read_ms=[0-9]* decompress_ms=[0-9]* to_frame_ms=[0-9]* unserialize_ms=[0-9]*$" \
    $W/testlog-$2.log && ok "$2: PP_RESUME_TESTLOG: the load's parts" || { bad "$2: no timing line"; grep PP_RESUME $W/testlog-$2.log; }
  #    The hold's end for a core that draws in software: its first new frame after the load is the restored game, marked
  #    after the load's line (on KMS that frame goes up, whatever its colours: why=software).
  if [ "$fw" != - ]; then
    LOAD=$STATE TESTLOG=1 run soft-$2 $W/append $core $rom "PP_RESUME frame software"
    l=$(grep -n "^PP_RESUME load=ok" $W/soft-$2.log | cut -d: -f1); f=$(grep -n "^PP_RESUME frame software after_load_ms=[0-9]*$" $W/soft-$2.log | cut -d: -f1)
    [ -n "$l" ] && [ -n "$f" ] && [ "$f" -gt "$l" ] && [ "$(grep -c "PP_RESUME frame" $W/soft-$2.log)" = 1 ] \
      && ok "$2: the first software frame after the load is marked once" || { bad "$2: software frame"; grep PP_RESUME $W/soft-$2.log; }
  fi

  # 4. Auto Load State on, with an .auto in States: the resume state wins, the .auto is not loaded.
  stem=${2%.*}
  cp $STATE /mnt/games/States/$stem.state.auto
  printf 'savestate_auto_load = "true"\n' > $W/autoload
  LOAD=$STATE run auto-$2 "$W/autoload|$W/append" $core $rom "PP_RESUME load="
  grep -q "^PP_RESUME load=ok" $W/auto-$2.log && ! grep -qF "Found auto save state in" $W/auto-$2.log \
    && ok "$2: Auto Load State on: the resume state, not the .auto" || { bad "$2: auto load"; grep -F -e "auto save state" -e PP_RESUME $W/auto-$2.log | head; }
  #    Without PP_RESUME_LOAD the .auto loads as before.
  run autoonly-$2 "$W/autoload|$W/append" $core $rom "$running"
  grep -qF "Found auto save state in" $W/autoonly-$2.log && ! grep -q PP_RESUME $W/autoonly-$2.log \
    && ok "$2: Auto Load State alone loads the .auto, as upstream" || bad "$2: .auto alone not loaded"
  rm -f /mnt/games/States/$stem.state.auto

  # 5. Uncompressed when savestate_file_compression is off: the file is the state as it is.
  printf 'savestate_file_compression = "false"\n' > $W/nocomp
  run raw-$2 "$W/nocomp|$W/append" $core $rom "$running" $STATE
  r=$(result); size=$(stat -c %s $STATE 2>/dev/null || echo 0)
  [ "$r" != "${r#ok bytes=$size raw=$size }" ] && ok "$2: uncompressed: $r" || bad "$2: uncompressed '$r' size $size"
  LOAD=$STATE run rawload-$2 $W/append $core $rom "PP_RESUME load="
  grep -q "^PP_RESUME load=ok" $W/rawload-$2.log && ok "$2: an uncompressed state loads" || bad "$2: uncompressed load"
done
core=$CORES/gpsp_libretro.so; rom=$W/roms/test.gba

# 6. A state that is not one, a missing file: 75 at once, nothing written.
head -c 4096 /dev/urandom > $W/junk.state
LOAD=$W/junk.state run junk $W/append $core $rom "PP_RESUME load="
[ $rc = 75 ] && grep -q "^PP_RESUME load=failed why=state" $W/junk.log && ok "a bad state: rc 75, load=failed why=state" \
  || { bad "bad state rc=$rc"; grep PP_RESUME $W/junk.log; }
LOAD=$W/none.state run missing $W/append $core $rom "PP_RESUME load="
[ $rc = 75 ] && grep -q "^PP_RESUME load=failed why=read" $W/missing.log && ok "a missing state: rc 75, load=failed why=read" \
  || { bad "missing state rc=$rc"; grep PP_RESUME $W/missing.log; }

# 7. RetroArch's own menu with no game: "none", no file.
rm -f $STATE $SCREEN
run menu $W/append "" menu "PP_TIMING ra_first_frame" $STATE
[ "$(result)" = none ] && [ ! -e $STATE ] && [ ! -e $SCREEN ] && [ $rc = 0 ] && ok "--menu: none, no state, no screen, rc 0" \
  || bad "--menu: '$(result)' rc=$rc"

# 8. A folder that is not there: failed, no .tmp, RetroArch still ends normally.
run nodir $W/append $core $rom "PP_TIMING ra_first_frame" /mnt/games/PaperPlane/nowhere/game.state
case "$(result)" in failed*) [ ! -e /mnt/games/PaperPlane/nowhere ] && [ $rc = 0 ] && ok "no folder: $(result), rc 0" || bad "no folder rc=$rc";;
  *) bad "no folder: '$(result)'";; esac

# 9. Hardcore in the settings: no load, the game starts fresh.
run save2 $W/append $core $rom "PP_TIMING ra_first_frame" $STATE
printf 'cheevos_enable = "true"\ncheevos_hardcore_mode_enable = "true"\n' > $W/hardcore
LOAD=$STATE run hard "$W/hardcore|$W/append" $core $rom "PP_RESUME load="
grep -q "^PP_RESUME load=hardcore" $W/hard.log && ! grep -q "load=ok" $W/hard.log && [ $rc = 0 ] \
  && ok "hardcore in the settings: load=hardcore, no load" || { bad "hardcore rc=$rc"; grep PP_RESUME $W/hard.log; }

# 10. The game switcher's exit save: the auto state where savestate_auto_save puts it, then the frame; the result.
SWF=/mnt/games/PaperPlane/recent/game.screen
AUTO=/mnt/games/States/test.state.auto
mkdir -p /mnt/games/PaperPlane/recent
swresult() { cat $W/run/switcher-result 2>/dev/null; }
rm -f $AUTO $SWF
SW=$SWF run sw $W/append $core $rom "PP_TIMING ra_first_frame"
r=$(swresult); size=$(stat -c %s $AUTO 2>/dev/null || echo 0)
case "$r" in
  "ok bytes=$size raw="*" screen_from=core saving=0 label_ms=-1 state=$AUTO")
    [ $rc = 0 ] && [ ! -e $AUTO.tmp ] && [ ! -e $SWF.tmp ] && [ "$(screen_head $SWF)" = "2 1 240 160 0 0" ] \
      && head -c 4 $AUTO | grep -q '#RZI' && grep -q "^PP_SWITCHER save=ok bytes=" $W/sw.log \
      && ok "switcher: the auto state ($size bytes, compressed) and the frame: $r" || bad "switcher: rc=$rc '$r'" ;;
  *) bad "switcher: '$r' rc=$rc size=$size"; grep PP_SWITCHER $W/sw.log ;;
esac
#    The line has the state's parts; the file is RetroArch's RZIP (rzip_stream.c), every chunk a whole zlib stream at
#    level 1 (its header's FLEVEL 0), together the state's raw size.
case "$r" in *" ms="[0-9]*" serialize_ms="[0-9]*" compress_ms="[0-9]*" write_ms="[0-9]*" sync_ms="[0-9]*" threads="[1-4]" muted="[01]" screen="*)
  ok "switcher: the state's parts in the line" ;; *) bad "switcher: no parts in '$r'" ;; esac
rzip_check() {
  python3 -I -c 'import struct,sys,zlib
d=open(sys.argv[1],"rb").read(); raw=int(sys.argv[2])
assert d[:8]==b"#RZIPv\x01#"
cs,total=struct.unpack("<IQ",d[8:20]); assert (cs,total)==(131072,raw),(cs,total)
p,n,lv,k=20,0,set(),0
while p<len(d):
    c,=struct.unpack("<I",d[p:p+4]); z=d[p+4:p+4+c]; p+=4+c
    lv.add(z[1]>>6); o=zlib.decompress(z); assert len(o)==min(cs,raw-n); n+=len(o); k+=1
assert n==raw and p==len(d) and lv=={0},(n,p,lv)
print(k)' "$1" "$2"
}
raw=$(printf '%s\n' "$r" | sed -n 's/.* raw=\([0-9]*\) .*/\1/p')
k=$(rzip_check $AUTO "$raw") && ok "switcher: RZIP at level 1, $k chunks, $raw bytes in all" || bad "switcher: not the RZIP expected"
#    It loads as the resume state does (A on Recent games), and through RetroArch's own auto load.
LOAD=$AUTO run swload $W/append $core $rom "PP_RESUME load="
grep -q "^PP_RESUME load=ok" $W/swload.log && ok "switcher: the auto state loads with PP_RESUME_LOAD" || bad "switcher: load"
run swauto-load "$W/autoload|$W/append" $core $rom "[State] Loading state"
grep -qF "Loading state \"$AUTO\", $raw bytes." $W/swauto-load.log && grep -qF "$AUTO\" succeeded." $W/swauto-load.log \
  && ! grep -qiF "failed to load state" $W/swauto-load.log && ok "switcher: RetroArch's own auto load reads it ($raw bytes)" \
  || { bad "switcher: RetroArch's own auto load"; grep -i "state" $W/swauto-load.log | tail -5; }
#    The game's sound closed at the save, with each of RetroArch's ALSA drivers (ALSA's null device here).
printf 'pcm.!default { type null }\n' > /etc/asound.conf
for drv in alsa alsathread; do
  printf 'audio_driver = "%s"\n' $drv > $W/snd-$drv
  rm -f $AUTO
  SW=$SWF run snd-$drv "$W/append|$W/snd-$drv" $core $rom "PP_TIMING ra_first_frame"
  case "$(swresult)" in "ok "*" muted=1 screen="*) [ $rc = 0 ] && [ -e $AUTO ] && ok "switcher with $drv: sound closed, saved, rc 0" \
    || bad "switcher with $drv: rc=$rc";; *) bad "switcher with $drv: '$(swresult)'"; grep -i alsa $W/snd-$drv.log | head -5;; esac
done
#    The alsa driver's line on its stream when it closes (0009-alsa-stream-figures.patch), which the menu copies as
#    game_audio: written frames, at the stream's rate.
grep -qE '^PP_AUDIO driver=alsa ms=[0-9]+ frames=[1-9][0-9]* hz=[1-9][0-9]* xruns=[0-9]+ events=[0-9]+ wait_ms=[0-9]+ buffer=[1-9][0-9]* period=[1-9][0-9]*$' \
  $W/snd-alsa.log && ok "alsa: the stream's figures at its close ($(grep '^PP_AUDIO' $W/snd-alsa.log | head -1))" \
  || { bad "alsa: no PP_AUDIO line"; grep -i 'PP_AUDIO\|alsa' $W/snd-alsa.log | tail -5; }
#    A core whose own thread pushes sound without a pause (as Flycast's emulation thread): every push turned away and
#    the ones under way finished before the driver closes; RetroArch ends normally, the state saved. Five quits each.
gcc -O2 -shared -fPIC -pthread -o $W/thread_libretro.so /repo/tests/ra_thread_core.c && printf 'game' > $W/roms/test.thr \
  || bad "the thread test core does not build"
THR_AUTO=/mnt/games/States/test.state.auto
for drv in alsa alsathread; do
  n=0
  for k in 1 2 3 4 5; do
    rm -f $THR_AUTO
    SW=$SWF run thr-$drv-$k "$W/append|$W/snd-$drv" $W/thread_libretro.so $W/roms/test.thr "PP_TIMING ra_first_frame"
    case "$(swresult)" in "ok "*" muted=1 screen="*) [ $rc = 0 ] && [ -e $THR_AUTO ] && n=$((n + 1)) ;; esac
    [ $rc = 0 ] && [ -e $THR_AUTO ] || { echo "     thr-$drv-$k: rc=$rc '$(swresult)'"; tail -3 $W/thr-$drv-$k.log; }
  done
  [ $n = 5 ] && ok "switcher with $drv and a core's own thread pushing sound: 5 of 5 muted, saved, rc 0" \
    || bad "switcher with $drv and a core's own thread pushing sound: $n of 5"
done
rm -f /etc/asound.conf
#    The Saving screen is due only for a save still running after 500 ms: never for a quick one (above: label_ms=-1); for
#    one made slow (PP_SWITCHER_TEST_MS, read only on a test run) at 500 ms, while the save goes on. Null video: not
#    drawn (saving=0).
rm -f $AUTO
export PP_SWITCHER_TEST_MS=900
TESTLOG=1 SW=$SWF run swslow $W/append $core $rom "PP_TIMING ra_first_frame"
r=$(swresult)
ms=$(printf '%s\n' "$r" | sed -n 's/.* ms=\([0-9]*\) .*/\1/p'); lab=$(printf '%s\n' "$r" | sed -n 's/.* label_ms=\([0-9-]*\) .*/\1/p')
case "$r" in "ok "*" saving=0 label_ms="*" state=$AUTO") [ $rc = 0 ] && [ "${ms:-0}" -ge 900 ] && [ "${lab:--1}" -ge 500 ] \
  && [ "$lab" -lt 700 ] && ok "switcher, a slow save: the Saving screen due at $lab ms, the save $ms ms" \
  || bad "switcher, a slow save: rc=$rc '$r'";; *) bad "switcher, a slow save: '$r'";; esac
SW=$SWF run swslow-off $W/append $core $rom "PP_TIMING ra_first_frame"
case "$(swresult)" in "ok "*" label_ms=-1 state=$AUTO") ok "switcher: PP_SWITCHER_TEST_MS without a test run does nothing" ;;
  *) bad "switcher: PP_SWITCHER_TEST_MS outside a test run: '$(swresult)'";; esac
unset PP_SWITCHER_TEST_MS
#    savestate_auto_save on: the same file, written once (RetroArch's own auto save skipped for that quit).
printf 'savestate_auto_save = "true"\n' > $W/autosave
rm -f $AUTO
SW=$SWF run swauto "$W/autosave|$W/append" $core $rom "PP_TIMING ra_first_frame"
case "$(swresult)" in "ok "*) [ -e $AUTO ] && ! grep -qF "Auto save state to" $W/swauto.log \
  && ok "switcher with savestate_auto_save: one write" || bad "switcher with savestate_auto_save";;
  *) bad "switcher with savestate_auto_save: '$(swresult)'";; esac
#    Without the variable, savestate_auto_save alone writes the .auto as upstream.
rm -f $AUTO
run autosave "$W/autosave|$W/append" $core $rom "PP_TIMING ra_first_frame"
[ -e $AUTO ] && [ ! -e $W/run/switcher-result ] && grep -qF "Auto save state to" $W/autosave.log \
  && ok "savestate_auto_save alone: upstream's auto state" || bad "savestate_auto_save alone"
#    Upstream's state (level 6) loads as A loads the switcher's.
LOAD=$AUTO run autosaveload $W/append $core $rom "PP_RESUME load="
grep -q "^PP_RESUME load=ok" $W/autosaveload.log && ok "upstream's auto state loads with PP_RESUME_LOAD" || bad "upstream's state: load"
#    A resume request wins: the resume state alone, no switcher result, no .auto.
rm -f $AUTO $SWF $STATE
SW=$SWF run swreq $W/append $core $rom "PP_TIMING ra_first_frame" $STATE
case "$(result)" in "ok bytes="*) [ ! -e $W/run/switcher-result ] && [ ! -e $AUTO ] && [ ! -e $SWF ] \
  && ok "switcher with a resume request: the resume state alone" || bad "switcher with a resume request";;
  *) bad "switcher with a resume request: '$(result)'";; esac
#    Hardcore in the settings: no achievements session here (no network), so RetroArch still allows states and the
#    state is saved; A on it (PP_RESUME_LOAD with hardcore in the settings) starts the game fresh. An active session's
#    "fresh" (the frame alone) needs a login: the menu's tests cover its handling.
rm -f $AUTO
SW=$SWF run swhard "$W/hardcore|$W/append" $core $rom "PP_TIMING ra_first_frame"
r=$(swresult)
LOAD=$AUTO run swhardload "$W/hardcore|$W/append" $core $rom "PP_RESUME load="
case "$r" in "ok "*|"fresh screen="*) grep -q "^PP_RESUME load=hardcore" $W/swhardload.log \
  && ok "switcher in hardcore: ${r%% *}, and A starts fresh (load=hardcore)" || bad "switcher in hardcore: load";;
  *) bad "switcher in hardcore: '$r'";; esac
#    RetroArch's own menu: none.
SW=$SWF run swmenu $W/append "" menu "PP_TIMING ra_first_frame"
[ "$(swresult)" = none ] && [ $rc = 0 ] && ok "switcher in --menu: none" || bad "switcher in --menu: '$(swresult)'"

# 11. The resume request on the same save (the menu's switch of output, its power-off): the state is RetroArch's RZIP
#     at level 1 with the parts in the line, the screen file beside it, and it loads (step 3 loads it for each core).
rm -f $STATE $SCREEN
run req1 $W/append $core $rom "PP_TIMING ra_first_frame" $STATE
r=$(result); size=$(stat -c %s $STATE 2>/dev/null || echo 0)
case "$r" in "ok bytes=$size raw="*" ms="[0-9]*" serialize_ms="[0-9]*" compress_ms="[0-9]*" write_ms="[0-9]*" sync_ms="[0-9]*" threads="[1-4]" muted="[01]" saving=0 label_ms=-1 screen="*" screen_ms="[0-9]*" screen_from=core")
  [ "$(screen_head $SCREEN)" = "2 1 240 160 0 0" ] && ok "resume request: the shared save's line: $r" || bad "resume request: screen";;
  *) bad "resume request: '$r'";; esac
raw=$(printf '%s\n' "$r" | sed -n 's/.* raw=\([0-9]*\) .*/\1/p')
k=$(rzip_check $STATE "$raw") && ok "resume request: RZIP at level 1, $k chunks" || bad "resume request: not the RZIP expected"
#     The sound closed at the save, as the switcher's (alsa, alsathread over ALSA's null device).
printf 'pcm.!default { type null }\n' > /etc/asound.conf
for drv in alsa alsathread; do
  run reqsnd-$drv "$W/append|$W/snd-$drv" $core $rom "PP_TIMING ra_first_frame" $STATE
  case "$(result)" in "ok "*" muted=1 saving=0 "*) [ $rc = 0 ] && ok "resume request with $drv: sound closed, saved" \
    || bad "resume request with $drv: rc=$rc";; *) bad "resume request with $drv: '$(result)'";; esac
done
rm -f /etc/asound.conf
#     The Saving screen: due at 500 ms for a slow save when the request names a label (its second line), never without
#     one; the state's path is still the first line. Null video: not drawn.
export PP_SWITCHER_TEST_MS=900
rm -f $STATE
TESTLOG=1 run reqslow $W/append $core $rom "PP_TIMING ra_first_frame" "$(printf '%s\nlabel=10,400,%s' $STATE $W/none.label)"
r=$(result); lab=$(printf '%s\n' "$r" | sed -n 's/.* label_ms=\([0-9-]*\) .*/\1/p')
case "$r" in "ok bytes="*" saving=0 label_ms="*) [ -e $STATE ] && [ "${lab:--1}" -ge 500 ] && [ "$lab" -lt 700 ] \
  && ok "resume request with a label, a slow save: the Saving screen due at $lab ms" || bad "resume request with a label: '$r'";;
  *) bad "resume request with a label: '$r'";; esac
TESTLOG=1 run reqslow2 $W/append $core $rom "PP_TIMING ra_first_frame" $STATE
case "$(result)" in "ok "*" saving=0 label_ms=-1 "*) ok "resume request without a label, a slow save: no Saving screen" ;;
  *) bad "resume request without a label: '$(result)'";; esac
unset PP_SWITCHER_TEST_MS
#     A state that cannot be written: the failed line with the save's fields, and no screen file.
run reqfail $W/append $core $rom "PP_TIMING ra_first_frame" /mnt/games/PaperPlane/nowhere/game.state
case "$(result)" in "failed why=open saving=0 muted="*" label_ms=-1") [ ! -e /mnt/games/PaperPlane/nowhere ] \
  && ok "resume request, no folder: $(result)" || bad "resume request, no folder: a file was written" ;;
  *) bad "resume request, no folder: '$(result)'";; esac

# 12. PSP: PaperPlane's PPSSPP for this chip with its files in the system folder as on the image (the menu's
#     pp_system_dir), on the test program tests/make_test_roms.py writes (null video: PPSSPP's software renderer). The
#     files are read and nothing is written among them; the switcher's save, five times, once the game has booted
#     (its modules started, then half a second: state and frame, RZIP at level 1, the line's sizes and parts said: the
#     state's size and the save's time on this computer); the state loads; the resume request's save and its load. A
#     quit at the first frame, while the game may still be booting (PPSSPP saves nothing then): RetroArch ends normally
#     (PPSSPP's retro_unload_game waits for the boot), five times. Skip buffer effects as the user's choice: an options
#     file from the older core (with options PPSSPP no longer has) and the effects skipped: the game boots and ends
#     normally, and RetroArch writes the value back at the end (the core has the option) with the older lines kept; a
#     game's own options file (RetroArch's config/PPSSPP/<game>.opt) is the one used, and keeps its value.
mkdir -p /frontend/paperplane/system && tar -xf $SYSF -C /frontend/paperplane/system
printf 'system_directory = "/frontend/paperplane/system"\n' > $W/psp
core=$CORES/ppsspp_libretro.so; rom=$W/roms/test.elf
touch $W/psp-mark
n=0
for k in 1 2 3 4 5; do
  rm -f $AUTO $SWF
  AFTER=0.5 SW=$SWF run psp-sw-$k "$W/psp|$W/append" $core $rom "Starting modules"
  r=$(swresult); size=$(stat -c %s $AUTO 2>/dev/null || echo 0)
  echo "     PSP switcher save $k: $r"
  case "$r" in "ok bytes=$size raw="*" screen_from=core saving=0 label_ms=-1 state=$AUTO")
    [ $rc = 0 ] && head -c 4 $AUTO | grep -q '#RZI' && [ "$(screen_head $SWF)" != bad ] && n=$((n + 1)) ;; esac
done
[ $n = 5 ] && ok "PSP: the switcher's save, 5 of 5 (state, frame, rc 0)" || bad "PSP: the switcher's save, $n of 5"
grep -q 'OpenCFile(/frontend/paperplane/system/PPSSPP/compat.ini).*: ok' $W/psp-sw-1.log \
  && grep -q 'OpenCFile(/frontend/paperplane/system/PPSSPP/ppge_atlas.zim).*: ok' $W/psp-sw-1.log \
  && ! grep -q 'Core system files missing' $W/psp-sw-1.log \
  && ok "PSP: PPSSPP reads its files from the system folder" || bad "PSP: its files not read from the system folder"
[ -z "$(find /frontend/paperplane/system -newer $W/psp-mark)" ] && ok "PSP: nothing written in the system folder" \
  || bad "PSP: written in the system folder: $(find /frontend/paperplane/system -newer $W/psp-mark | head -3)"
raw=$(printf '%s\n' "$r" | sed -n 's/.* raw=\([0-9]*\) .*/\1/p')
k=$(rzip_check $AUTO "$raw") && ok "PSP: RZIP at level 1, $k chunks, $raw bytes in all" || bad "PSP: not the RZIP expected"
LOAD=$AUTO run psp-load "$W/psp|$W/append" $core $rom "PP_RESUME load="
grep -q "^PP_RESUME load=ok" $W/psp-load.log && [ $rc = 0 ] && ok "PSP: $(grep -o 'PP_RESUME load=.*' $W/psp-load.log)" \
  || { bad "PSP: load rc=$rc"; grep PP_RESUME $W/psp-load.log; }
rm -f $STATE
AFTER=0.5 run psp-req "$W/psp|$W/append" $core $rom "Starting modules" $STATE
case "$(result)" in "ok bytes="*) [ $rc = 0 ] && ok "PSP: the resume request's save: $(result)" || bad "PSP: resume request rc=$rc";;
  *) bad "PSP: resume request: '$(result)'";; esac
LOAD=$STATE run psp-reqload "$W/psp|$W/append" $core $rom "PP_RESUME load="
grep -q "^PP_RESUME load=ok" $W/psp-reqload.log && ok "PSP: the resume state loads" || bad "PSP: the resume state's load"
n=0
for k in 1 2 3 4 5; do
  SW=$SWF run psp-early-$k "$W/psp|$W/append" $core $rom "PP_TIMING ra_first_frame"
  case "$(swresult)" in "ok "*|"failed why=serialize "*) [ $rc = 0 ] && n=$((n + 1)) ;; esac
  [ $rc = 0 ] || { echo "     psp-early-$k: rc=$rc '$(swresult)'"; tail -3 $W/psp-early-$k.log; }
done
[ $n = 5 ] && ok "PSP: a quit at the first frame ends RetroArch normally, 5 of 5" || bad "PSP: a quit at the first frame, $n of 5"
OPTS=/mnt/games/PaperPlane/core-options-PSP.cfg
printf '%s\n' 'ppsspp_internal_resolution = "480x272"' 'ppsspp_cpu_core = "JIT"' 'ppsspp_lazy_texture_caching = "enabled"' \
  'ppsspp_spline_quality = "Low"' 'ppsspp_gpu_hardware_transform = "enabled"' 'ppsspp_skip_buffer_effects = "enabled"' > $OPTS
printf 'system_directory = "/frontend/paperplane/system"\ncore_options_path = "%s"\n' $OPTS > $W/psp-opts
run psp-opts "$W/psp-opts|$W/append" $core $rom "Starting modules"
[ $rc = 0 ] && grep -qF "Saved core options file to \"$OPTS\"" $W/psp-opts.log \
  && grep -qx 'ppsspp_skip_buffer_effects = "enabled"' $OPTS && grep -qx 'ppsspp_spline_quality = "Low"' $OPTS \
  && ok "PSP: an older core's options file: the game runs, skip buffer effects kept, the older lines kept" \
  || { bad "PSP: an older core's options file: rc=$rc"; cat $OPTS; tail -3 $W/psp-opts.log; }
GAME=/mnt/games/PaperPlane/retroarch/config/PPSSPP/test.opt
mkdir -p ${GAME%/*} && printf 'ppsspp_skip_buffer_effects = "enabled"\n' > $GAME
sed -i 's/^ppsspp_skip_buffer_effects = .*/ppsspp_skip_buffer_effects = "disabled"/' $OPTS
run psp-game-opts "$W/psp-opts|$W/append" $core $rom "Starting modules"
[ $rc = 0 ] && grep -F "$GAME" $W/psp-game-opts.log | grep -q 'Game-specific core options found at' \
  && grep -qx 'ppsspp_skip_buffer_effects = "enabled"' $GAME && grep -qx 'ppsspp_skip_buffer_effects = "disabled"' $OPTS \
  && ok "PSP: a game's own options file is used and keeps skip buffer effects" \
  || { bad "PSP: a game's own options file: rc=$rc"; grep -F 'core options' $W/psp-game-opts.log; cat $GAME; }
rm -f $GAME $OPTS

# 13. The menu's folders per system (main.c write_runtime_cfg, src/features/saves_layout.h): savefile_directory and
#     savestate_directory in a file read after the protected settings, as the runtime file is. gpSP: the in-game save
#     in Saves/GBA, the switcher's auto state in States/GBA and named in the result, nothing at the top; retroarch.cfg's
#     screenshot folder taken (no warning). PSP: its saves at Saves (the memory stick's PSP/ under it, never
#     Saves/PSP/PSP), its state in States/PSP.
mkdir -p /mnt/games/Saves/GBA /mnt/games/States/GBA /mnt/games/States/PSP /mnt/games/Screenshots
printf 'savefile_directory = "/mnt/games/Saves/GBA"\nsavestate_directory = "/mnt/games/States/GBA"\n' > $W/sys-gba
SYSAUTO=/mnt/games/States/GBA/test.state.auto
rm -f $AUTO $SWF /mnt/games/Saves/test.srm
SW=$SWF run sys-gba "$W/sys-gba|$W/append" $CORES/gpsp_libretro.so $W/roms/test.gba "PP_TIMING ra_first_frame"
case "$(swresult)" in "ok "*" state=$SYSAUTO")
  [ $rc = 0 ] && [ -s $SYSAUTO ] && [ ! -e $AUTO ] && ok "per system: the auto state in States/GBA, named in the result" \
    || bad "per system: rc=$rc, state $(ls /mnt/games/States /mnt/games/States/GBA)";;
  *) bad "per system: '$(swresult)'";; esac
[ -s /mnt/games/Saves/GBA/test.srm ] && [ ! -e /mnt/games/Saves/test.srm ] && ok "per system: gpSP's save in Saves/GBA" \
  || bad "per system: no save in Saves/GBA ($(ls /mnt/games/Saves /mnt/games/Saves/GBA))"
! grep -qi 'directory.*is not\|not an existing directory' $W/sys-gba.log && ok "per system: every folder taken" \
  || { bad "per system: a folder ignored"; grep -i 'is not' $W/sys-gba.log; }
LOAD=$SYSAUTO run sys-gba-load "$W/sys-gba|$W/append" $CORES/gpsp_libretro.so $W/roms/test.gba "PP_RESUME load="
grep -q "^PP_RESUME load=ok" $W/sys-gba-load.log && ok "per system: the auto state loads" || bad "per system: load"
printf 'system_directory = "/frontend/paperplane/system"\nsavefile_directory = "/mnt/games/Saves"\nsavestate_directory = "/mnt/games/States/PSP"\n' > $W/sys-psp
PSPAUTO=/mnt/games/States/PSP/test.state.auto
rm -f $AUTO $SWF
AFTER=0.5 SW=$SWF run sys-psp "$W/sys-psp|$W/append" $CORES/ppsspp_libretro.so $W/roms/test.elf "Starting modules"
case "$(swresult)" in "ok "*" state=$PSPAUTO") [ $rc = 0 ] && [ -s $PSPAUTO ] && [ -d /mnt/games/Saves/PSP ] \
  && [ ! -e /mnt/games/Saves/PSP/PSP ] && ok "per system: PSP's state in States/PSP, its memory stick at Saves/PSP" \
  || bad "per system: PSP rc=$rc";; *) bad "per system: PSP '$(swresult)'";; esac

[ $fail = 0 ] && echo "RA-RESUME-SMOKE-OK $CHIP" || echo "RA-RESUME-SMOKE-FAILED $CHIP"
exit $fail
