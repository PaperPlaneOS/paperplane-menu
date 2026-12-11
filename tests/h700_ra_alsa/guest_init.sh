#!/bin/busybox sh
# Guest /init of tests/run_h700_ra_alsa_sleep.sh. snd-aloop is card 0; /etc/asound.conf is the
# RG SP's own (rendered from frontend/templates/asound.conf.in: default = plug -> dmix -> hw:0,0). Runs the
# test program (RetroArch's ALSA driver, upstream or patched) through the cases named by
# PP_TESTS (kernel command line, comma-separated), then powers off. A sleep is a real system sleep
# with pm_test=devices: tasks frozen, every device suspended (the PCM goes SUSPENDED), 5 s, resume.
/bin/busybox --install -s /bin
export PATH=/bin
mount -t proc proc /proc; mount -t sysfs sys /sys; mount -t devtmpfs dev /dev
mkdir -p /tmp; mount -t tmpfs tmp /tmp
# One playback substream, as the RG SP's codec has: with more, a dmix client killed by SIGKILL
# leaves its IPC behind and the next open of the slave fails (the kernel refuses an O_APPEND open
# of a PCM with several substreams, -EINVAL, sound/core/pcm.c:909-912); with one, alsa-lib gets
# -EBADFD and starts afresh (pcm_dmix.c:1046-1050), as expected on the device (one substream: Proposed).
for m in soundcore snd snd-timer snd-pcm; do insmod /mod/$m.ko || echo "GUEST insmod $m failed"; done
insmod /mod/snd-aloop.ko pcm_substreams=1 || echo "GUEST insmod snd-aloop failed"
echo "GUEST kernel $(uname -r); cards: $(cat /proc/asound/cards | head -1)"
echo "GUEST power states: $(cat /sys/power/state); pm_test: $(cat /sys/power/pm_test)"

probe() {
  pid=$1
  echo "PROBE pid=$pid wchan=$(cat /proc/$pid/wchan 2>/dev/null) syscall=$(cut -d' ' -f1-3 /proc/$pid/syscall 2>/dev/null)"
  # every thread (alsathread's worker writes to ALSA)
  for t in /proc/$pid/task/*; do
    [ "$(basename $t)" = "$pid" ] && continue
    echo "PROBE  thread $(basename $t) wchan=$(cat $t/wchan 2>/dev/null) syscall=$(cut -d' ' -f1-3 $t/syscall 2>/dev/null)"
  done
  for fd in /proc/$pid/fd/*; do echo "PROBE  fd $(basename $fd) -> $(readlink $fd)"; done
  sed 's/^/PROBE  pcm /' /proc/asound/card0/pcm0p/sub0/status
}
sleep_cycle() {
  echo devices > /sys/power/pm_test
  echo freeze > /sys/power/state; echo "SLEEP done rc=$?"
}
# run NAME SECONDS SLEEPS COMMAND...: start, then SLEEPS sleeps 4 s apart (or SECONDS of play),
# then SIGTERM; RESULT says whether it ended within 3 s.
run() {
  name=$1; secs=$2; cycles=$3; shift 3
  echo "=== RUN $name ($*)"
  env "$@" > /tmp/$name.log 2>&1 &
  pid=$!
  sleep 4
  i=1
  while [ $i -le $cycles ]; do
    echo "--- $name sleep $i"
    # STOP=1: as the H700 menu's sleep in a game (src/chip/h700/kernel_h700_mainline.h): the game stopped, 0.3 s
    # (the menu's longest GPU wait), the sleep, then SIGCONT.
    if [ "${STOP:-0}" = 1 ]; then kill -STOP $pid; sleep 0.3; sleep_cycle; kill -CONT $pid; else sleep_cycle; fi
    sleep 4; probe $pid; i=$((i + 1))
  done
  [ $cycles -eq 0 ] && sleep $secs
  finish
}
# finish: SIGTERM to $pid; RESULT $name says whether it ended within 3 s; its log.
finish() {
  echo "--- $name SIGTERM"
  kill -TERM $pid
  n=0; while kill -0 $pid 2>/dev/null && [ $n -lt 30 ]; do sleep 0.1; n=$((n + 1)); done
  if kill -0 $pid 2>/dev/null; then
    echo "RESULT $name: still running 3 s after SIGTERM"; probe $pid; kill -KILL $pid; wait $pid
  else
    wait $pid; echo "RESULT $name: exited rc=$? $((n * 100)) ms after SIGTERM"
  fi
  sed "s/^/LOG $name: /" /tmp/$name.log
}
# stall NAME MODE COMMAND...: alsathread with tests/h700_ra_alsa/thread_stall_shim.c, which makes the PCM
# stop taking samples (RUNNING, no room; a blocking snd_pcm_writei() does not return) while
# /tmp/pp-stall exists. 4 s of play, then the stall, then by MODE:
#   stall       6 s, then SIGTERM (the stall goes on).
#   stallsleep  2 s, a sleep as the menu's in a game (SIGSTOP, 0.3 s, the sleep, SIGCONT), 3 s, the stall
#               ends, 4 s of play, SIGTERM.
#   free        2 s, then SIGTERM (run with HARNESS_NONBLOCK=1: audio sync off, the writer never waits,
#               so the main loop reaches the driver's free during the stall).
stall() {
  name=$1; mode=$2; shift 2
  rm -f /tmp/pp-stall
  echo "=== RUN $name ($mode: $*)"
  env "$@" > /tmp/$name.log 2>&1 &
  pid=$!
  sleep 4
  echo "--- $name stall on"; touch /tmp/pp-stall
  case $mode in
  stall) sleep 6 ;;
  stallsleep)
    sleep 2
    echo "--- $name sleep (stopped)"; kill -STOP $pid; sleep 0.3; sleep_cycle; kill -CONT $pid
    sleep 3; probe $pid
    echo "--- $name stall off"; rm -f /tmp/pp-stall
    sleep 4 ;;
  free) sleep 2 ;;
  esac
  probe $pid
  finish
  rm -f /tmp/pp-stall
}

U=/h/ra_alsa_harness_upstream; P=/h/ra_alsa_harness_patched; SHIM=LD_PRELOAD=/h/stall_shim.so
TU=/h/ra_alsathread_harness_upstream; TP=/h/ra_alsathread_harness_patched
TSHIM=LD_PRELOAD=/h/thread_stall_shim.so
for t in $(echo ${PP_TESTS:-normal} | tr , " "); do
  case $t in
  normal-upstream) run normal-upstream 10 0 $U ;;
  normal-patched) run normal-patched 10 0 $P ;;
  sleep-upstream) run sleep-upstream 0 3 HARNESS_FULL=1 $U ;;
  sleep-patched) run sleep-patched 0 3 HARNESS_FULL=1 $P ;;
  stall-upstream) run stall-upstream 8 0 $SHIM $U ;;
  stall-patched) run stall-patched 8 0 $SHIM $P ;;
  thread-normal-upstream) run thread-normal-upstream 10 0 $TU ;;
  thread-normal-patched) run thread-normal-patched 10 0 $TP ;;
  thread-sleep-upstream) run thread-sleep-upstream 0 3 $TU ;;
  thread-sleep-patched) run thread-sleep-patched 0 3 $TP ;;
  stop-patched) STOP=1; run stop-patched 0 3 $P; STOP=0 ;;
  thread-stop-upstream) STOP=1; run thread-stop-upstream 0 3 $TU; STOP=0 ;;
  thread-stop-patched) STOP=1; run thread-stop-patched 0 3 $TP; STOP=0 ;;
  thread-stall-upstream) stall thread-stall-upstream stall $TSHIM $TU ;;
  thread-stall-patched) stall thread-stall-patched stall $TSHIM $TP ;;
  thread-stallsleep-upstream) stall thread-stallsleep-upstream stallsleep $TSHIM $TU ;;
  thread-stallsleep-patched) stall thread-stallsleep-patched stallsleep $TSHIM $TP ;;
  thread-free-upstream) stall thread-free-upstream free HARNESS_NONBLOCK=1 $TSHIM $TU ;;
  thread-free-patched) stall thread-free-patched free HARNESS_NONBLOCK=1 $TSHIM $TP ;;
  thread-xrun-upstream) run thread-xrun-upstream 20 0 $TSHIM $TU ;;
  thread-xrun-patched) run thread-xrun-patched 20 0 $TSHIM $TP ;;
  *) echo "GUEST unknown case $t" ;;
  esac
done
echo "GUEST done"
poweroff -f
