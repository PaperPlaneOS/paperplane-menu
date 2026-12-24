#!/bin/sh
# Runs inside the shared build environment (scripts/trixie_env.sh; see tests/run_smoke_retroarch_pads.sh): the
# real, patched RetroArch of one chip (CHIP=h700 or rk3326) with null video and audio, the H700's real retroarch.cfg,
# retroarch-protected.cfg and autoconfig profiles, linuxraw on fake joystick nodes (tests/ra_pads/js_shim.c: a pad
# appears and goes as the kernel's joydev makes and removes /dev/input/jsN) and a test core that logs what players 1
# and 2 hold (tests/ra_pads/pads_core.c). Checks the menu's shared player 1 (PP_RA_PORT_MAP=0,0,1,2,
# 0006-pad-port-map.patch and 0007-pad-hotkey.patch): the
# device's gamepad (js0) and the first controller (js1) both player 1 (both pressing at once: player 1 has both; the
# controller steers RetroArch's menu, all_users_control_menu), at the start, when the controller comes later
# (a resume launch, the pad turned on), and after it goes (linuxraw's disconnect then nameless connect: the pad off,
# Bluetooth off for a sleep with RetroArch stopped meanwhile); the hotkeys from either device (Menu+Start, Menu+L2, Menu+R2 and Menu+Right on
# the device; Home+Start on the controller); a second controller player 2; the user's remap file still wins; without
# the variable RetroArch is upstream's (the controller player 2, its Home+Start nothing). Then the RG40XXH's
# retroarch.cfg with its gamepad, H700 Gamepad: the D-pad after L3 and R3, the hotkeys, and both sticks as the
# core's analog input; and the D-pad as the left stick on the gamepad without sticks. The hotkeys: Settings > Hotkeys'
# defaults (Menu+L2 save, Menu+R2 load, Menu+Right the slot), and the saved settings the tab writes. Not a timing test.
set -u
CHIP=${CHIP:-h700}
# need FILE...: the built files this test runs; a missing one stops it at once (tests/suites.json "inputs").
need() {
  _need=0
  for _f; do [ -e "$_f" ] || { echo "FAIL not built: $_f"; _need=1; }; done
  [ $_need = 0 ] || { echo "FAILED (${CHIP})"; exit 1; }
}
W=/tmp/rapads
D=$W/dev
rm -rf $W /mnt/games; mkdir -p $W/run $D/names /mnt/games/PaperPlane /mnt/games/Saves /mnt/games/States /mnt/games/Screenshots /mnt/games/Bios
mkdir -p /frontend/paperplane/cores
tar -xzf /mesa/mesa-install.tar.gz -C / && cp -a /mesa/glvnd/usr/. /usr/ && ldconfig
if [ "$CHIP" = h700 ]; then BIN=/repo/out/h700-retroarch/retroarch; else BIN=/repo/out/retroarch/retroarch; fi
[ -n "${RA_BIN:-}" ] && BIN=$RA_BIN
OVL=/repo/frontend/h700/overlay/frontend/paperplane
# retroarch.cfg and retroarch-protected.cfg: rendered from frontend/templates (run_smoke_retroarch_pads.sh renders them).
FILES=/repo/out/frontend-files/h700/overlay/frontend/paperplane
FILES40=/repo/out/frontend-files/h700-rg40xxh/overlay/frontend/paperplane
need $BIN $FILES/retroarch.cfg $FILES/retroarch-protected.cfg $FILES40/retroarch.cfg $FILES40/retroarch-protected.cfg
cp $BIN /frontend/paperplane/retroarch; RA=/frontend/paperplane/retroarch
rm -rf /frontend/paperplane/autoconfig && cp -R $OVL/autoconfig /frontend/paperplane/autoconfig
gcc -O1 -shared -fPIC -o $W/js_shim.so /repo/tests/ra_pads/js_shim.c -ldl || exit 1
gcc -O1 -shared -fPIC -o $W/pads_libretro.so /repo/tests/ra_pads/pads_core.c || exit 1
printf 'pads\n' > $W/test.pads
mkdir -p $W/root
cp $FILES/retroarch.cfg $W/root/retroarch.cfg
cp $FILES/retroarch-protected.cfg $W/root/retroarch-protected.cfg
mkdir -p $W/root40
cp $FILES40/retroarch.cfg $W/root40/retroarch.cfg
cp $FILES40/retroarch-protected.cfg $W/root40/retroarch-protected.cfg
printf 'video_driver = "null"\nvideo_context_driver = ""\naudio_driver = "null"\n' > $W/append
# The menu's runtime file on a device with Bluetooth (main.c write_runtime_cfg).
printf 'all_users_control_menu = "true"\n' > $W/runtime
fail=0
ok() { echo "OK   $*"; }
bad() { echo "FAIL $*"; fail=1; }

# Joystick nodes. pad N NAME: jsN appears (its name first, as joydev has it before the node); gone N: it goes.
pad() { printf '%s\n' "$2" > $D/names/js$1; mkfifo $D/js$1; }
gone() { rm -f $D/js$1 $D/names/js$1; }
# event N BUTTON VALUE: a js_event (JS_EVENT_BUTTON) on jsN; with a fourth argument 2, an axis (JS_EVENT_AXIS).
event() {
  python3 -I -c 'import os, struct, sys
fd = os.open(sys.argv[1], os.O_WRONLY | os.O_NONBLOCK)
os.write(fd, struct.pack("<IhBB", 0, int(sys.argv[3]), int(sys.argv[4]), int(sys.argv[2])))
os.close(fd)' $D/js$1 $2 $3 ${4:-1}
}
# btn N BUTTON VALUE: a game button: the event, then until the core has logged the change (its next PADS line).
btn() {
  n=$(grep -c '^PADS ' $LOG)
  event $1 $2 $3
  i=0
  while [ "$(grep -c '^PADS ' $LOG)" -le $n ]; do
    [ $i -ge 200 ] && { bad "js$1 button $2=$3: no PADS line"; return; }
    sleep 0.05; i=$((i + 1))
  done
}
# hot N BUTTON VALUE: a hotkey's button (the game sees none: no PADS line), then the time RetroArch's hotkeys need
# between a combination's buttons at frame rate.
hot() { event $1 $2 $3; sleep 0.3; }
tap() { hot $1 $2 1; hot $1 $2 0; }
# The core's line for players 1 and 2 at the end of the log ("p1=<mask> p2=<mask>").
last() { grep '^PADS ' $LOG | tail -1 | cut -d' ' -f2-; }
# waitlog PATTERN [SECONDS]: the log has it (grep -E), polled every 0.1 s.
waitlog() {
  i=0; while [ $i -lt $((${2:-10} * 10)) ]; do grep -qE "$1" $LOG && return 0; sleep 0.1; i=$((i + 1)); done; return 1
}
# start NAME [map]: RetroArch with the test core, the variable as the menu sets it unless map is "-". ROOT: the
# folder of retroarch.cfg and retroarch-protected.cfg (the RG SP's unless set). SAVED: the saved settings on GAMES,
# first in the list as the menu puts them (ra_config.h), when set.
start() {
  LOG=$W/$1.log
  # Made empty first: the wait below reads it at once, before the background shell may have opened it (grep's "No
  # such file", which only made the wait go round again).
  : > $LOG
  if [ "${2:-}" = - ]; then unset PP_RA_PORT_MAP; else export PP_RA_PORT_MAP=0,0,1,2; fi
  PP_FAKE_JS=$D LD_PRELOAD=$W/js_shim.so $RA --verbose --config ${ROOT:-$W/root}/retroarch.cfg \
    --appendconfig "${SAVED:+$SAVED|}${ROOT:-$W/root}/retroarch-protected.cfg|$W/runtime|$W/append" -L $W/pads_libretro.so $W/test.pads > $LOG 2>&1 &
  pid=$!
  # Until the core's first line; RetroArch ending first, or no line in 60 s: every check after this would wait out
  # its own timeout, so the script stops here.
  i=0
  while ! grep -q '^PADS ' $LOG; do
    if ! kill -0 $pid 2>/dev/null || [ $i -ge 600 ]; then
      bad "$1: the core did not start: the remaining checks were not run"
      # Which of the two, and the log's own lines (a debug log is mostly the autoconfig's).
      if kill -0 $pid 2>/dev/null; then echo "RetroArch still running after $((i / 10)) s"; else wait $pid; echo "RetroArch ended (rc $?)"; fi
      grep -v '\[Autoconf\]' $LOG | tail -40; kill -9 $pid 2>/dev/null
      echo "FAILED ($CHIP)"; exit 1
    fi
    sleep 0.1; i=$((i + 1))
  done
}
# ended: RetroArch ended by itself within 5 s (a hotkey's exit).
ended() { i=0; while [ $i -lt 50 ]; do kill -0 $pid 2>/dev/null || { wait $pid; return 0; }; sleep 0.1; i=$((i + 1)); done; return 1; }
stop() { kill -TERM $pid 2>/dev/null; wait $pid 2>/dev/null; }
reset_pads() { for n in 0 1 2 3; do gone $n; done; }
A=256 # RETRO_DEVICE_ID_JOYPAD_A's bit
# The device's gamepad: A 1, Start 9, Menu 10 (the hotkey), L2 6, R2 7, Right 14 (retroarch.cfg). The Pro Controller: A 1, Start 10,
# Home 11 (menu toggle and hotkey: its profile in autoconfig/linuxraw).

# 1. A game started with the controller on: both are player 1.
reset_pads; pad 0 gpio-keys-gamepad; pad 1 "Pro Controller"
start both
grep -qF '[PaperPlane] Mapped ports from PP_RA_PORT_MAP: "0,0,1,2".' $LOG && ok "the port map's log line" || bad "no port map line"
btn 1 1 1; r=$(last); btn 1 1 0
[ "$r" = "p1=$A p2=0" ] && ok "controller's A: player 1 ($r)" || bad "controller's A: $r"
btn 0 1 1; r=$(last); btn 0 1 0
[ "$r" = "p1=$A p2=0" ] && ok "device's A: player 1 ($r)" || bad "device's A: $r"
#    Both at once: the device holds A, the controller B (bit 1): player 1 has both; the controller lets go: A stays.
btn 0 1 1; btn 1 0 1; r=$(last)
[ "$r" = "p1=$((A + 1)) p2=0" ] && ok "both at once: player 1 has both ($r)" || bad "both at once: $r"
btn 1 0 0; r=$(last); btn 0 1 0
[ "$r" = "p1=$A p2=0" ] && ok "both at once: the controller lets go, the device's A stays ($r)" || bad "both at once, B let go: $r"
#    Home+Start on the controller: back to the menu (RetroArch ends).
hot 1 11 1; hot 1 10 1
ended && ok "controller's Home+Start ends RetroArch" || { bad "controller's Home+Start did nothing"; stop; }

# 1b. The controller's Home opens RetroArch's menu and the controller steers it (all_users_control_menu, the runtime
#     file's): its Home again closes it (upstream reads only user 1 in the menu without that setting), then its A is
#     player 1 again (the core runs: no new line while the menu is open).
reset_pads; pad 0 gpio-keys-gamepad; pad 1 "Pro Controller"
start ra-menu
tap 1 11
waitlog 'PP_TIMING ra_menu_drawn' 10 && grep -q 'PP_TIMING ra_menu_open' $LOG && ok "controller's Home opens RetroArch's menu" \
  || bad "controller's Home: no menu"
tap 1 11
waitlog 'PP_TIMING ra_menu_gone' 10 || bad "controller's Home: the menu did not close"
btn 1 1 1; r=$(last); btn 1 1 0
[ "$r" = "p1=$A p2=0" ] && ok "controller's Home closes RetroArch's menu, its A player 1 ($r)" || bad "controller's Home did not close the menu: $r"
stop

# 2. The device's hotkeys (retroarch.cfg's, Settings > Hotkeys' defaults), the controller on: Menu+L2 saves a state,
#    Menu+Right the next slot (Menu+L2 then saves to slot 1), Menu+R2 loads it (the core's state back), Menu+Start ends
#    RetroArch. RG SP: L2 6, R2 7, Right 14.
reset_pads; pad 0 gpio-keys-gamepad; pad 1 "Pro Controller"
rm -f /mnt/games/States/*
start menu-keys
hot 0 10 1; tap 0 6; hot 0 10 0
i=0; while ! ls /mnt/games/States | grep -qx 'test\.state' && [ $i -lt 200 ]; do sleep 0.05; i=$((i + 1)); done
ls /mnt/games/States | grep -qx 'test\.state' && ok "device's Menu+L2 saves a state" || bad "device's Menu+L2: no state ($(ls /mnt/games/States))"
hot 0 10 1; tap 0 14; tap 0 6; hot 0 10 0
i=0; while ! ls /mnt/games/States | grep -qx 'test\.state1' && [ $i -lt 200 ]; do sleep 0.05; i=$((i + 1)); done
ls /mnt/games/States | grep -qx 'test\.state1' && ok "device's Menu+Right, Menu+L2: slot 1" || bad "device's Menu+Right: no slot 1 state ($(ls /mnt/games/States))"
hot 0 10 1; tap 0 7; hot 0 10 0
waitlog '^UNSERIALIZE' 10 && ok "device's Menu+R2 loads the state" || bad "device's Menu+R2: no load"
hot 0 10 1; hot 0 9 1
ended && ok "device's Menu+Start ends RetroArch" || { bad "device's Menu+Start did nothing"; stop; }

# 2b. The saved settings as Settings > Hotkeys writes them (src/features/hotkeys.h): the hotkey button Select (8) and
#     Save state on Y (2). RetroArch uses them: Select+Y saves, Select+Start ends it; Menu+Start does nothing.
reset_pads; pad 0 gpio-keys-gamepad
rm -f /mnt/games/States/*
printf 'input_enable_hotkey_btn = "8"\ninput_save_state_btn = "2"\ninput_fps_toggle_btn = "10"\n' > /mnt/games/PaperPlane/retroarch.cfg
SAVED=/mnt/games/PaperPlane/retroarch.cfg start saved-hotkeys
hot 0 8 1; tap 0 2; hot 0 8 0
i=0; while ! ls /mnt/games/States | grep -qx 'test\.state' && [ $i -lt 200 ]; do sleep 0.05; i=$((i + 1)); done
ls /mnt/games/States | grep -qx 'test\.state' && ok "saved settings: Select+Y saves a state" || bad "saved settings: Select+Y: no state"
hot 0 10 1; hot 0 9 1; hot 0 9 0; hot 0 10 0; sleep 1
kill -0 $pid 2>/dev/null && ok "saved settings: Menu+Start ends nothing" || bad "saved settings: Menu+Start ended it"
hot 0 8 1; hot 0 9 1
ended && ok "saved settings: Select+Start ends RetroArch" || { bad "saved settings: Select+Start did nothing"; stop; }
rm -f /mnt/games/PaperPlane/retroarch.cfg

# 2c. A Bluetooth controller and the hotkeys: Settings > Hotkeys' buttons are the device's gamepad's (user 1's binds in
#     retroarch.cfg); a controller has its profile's, Home (RetroArch's menu) and Home+Start. Home with its L2 (7) or
#     its R1 (6, the number Save state has on the device) saves nothing; Home+Start still ends RetroArch.
reset_pads; pad 0 gpio-keys-gamepad; pad 1 "Pro Controller"
rm -f /mnt/games/States/*
start pad-hotkeys
hot 1 11 1; tap 1 7; tap 1 6; hot 1 11 0; sleep 1
ls /mnt/games/States | grep -q 'test\.state' && bad "controller's Home+L2 or Home+R1 saved a state" \
  || ok "controller's Home+L2, Home+R1: no state (the device's buttons only)"
hot 1 11 1; hot 1 10 1
ended && ok "controller's Home+Start ends RetroArch" || { bad "controller's Home+Start did nothing"; stop; }

# 3. Started without the controller (a resume launch before Bluetooth, the pad off): it comes later and is player 1.
reset_pads; pad 0 gpio-keys-gamepad
start later
pad 1 "Pro Controller"
waitlog 'Reconnected "Pro Controller"' 10 || bad "later: linuxraw did not see the controller"
btn 1 1 1; r=$(last); btn 1 1 0
[ "$r" = "p1=$A p2=0" ] && ok "later: controller's A: player 1 ($r)" || bad "later: controller's A: $r"
hot 1 11 1; hot 1 10 1
ended && ok "later: controller's Home+Start ends RetroArch" || { bad "later: controller's Home+Start did nothing"; stop; }

# 4. The controller goes in a game (turned off, out of range): linuxraw's disconnect, then its connect with no name
#    at the same port. The device's gamepad plays on, with its hotkeys; the controller back: both again.
reset_pads; pad 0 gpio-keys-gamepad; pad 1 "Pro Controller"
start pad-off
gone 1
waitlog 'Disconnected "Pro Controller"' 10 && ok "pad off: linuxraw's disconnect" || bad "pad off: no disconnect"
btn 0 1 1; r=$(last); btn 0 1 0
[ "$r" = "p1=$A p2=0" ] && ok "pad off: device's A: player 1 ($r)" || bad "pad off: device's A: $r"
pad 1 "Pro Controller"
waitlog 'Reconnected "Pro Controller"' 10 || bad "pad back: linuxraw did not see the controller"
btn 1 1 1; r=$(last); btn 1 1 0
[ "$r" = "p1=$A p2=0" ] && ok "pad back: controller's A: player 1 ($r)" || bad "pad back: controller's A: $r"
hot 0 10 1; hot 0 9 1
ended && ok "pad off and back: device's Menu+Start ends RetroArch" || { bad "pad off and back: Menu+Start did nothing"; stop; }

# 5. A sleep with the controller (RetroArch stopped, Bluetooth off: js1 goes), the pad off at the wake: the device's
#    gamepad at once, Menu+Start; then the pad turned on: player 1 too.
reset_pads; pad 0 gpio-keys-gamepad; pad 1 "Pro Controller"
start sleep
kill -STOP $pid; gone 1; sleep 0.5; kill -CONT $pid
waitlog 'Disconnected "Pro Controller"' 10 || bad "sleep: no disconnect"
btn 0 1 1; r=$(last); btn 0 1 0
[ "$r" = "p1=$A p2=0" ] && ok "sleep, pad off at the wake: device's A: player 1 ($r)" || bad "sleep, pad off: device's A: $r"
pad 1 "Pro Controller"
waitlog 'Reconnected "Pro Controller"' 10 || bad "sleep, pad on later: linuxraw did not see the controller"
btn 1 1 1; r=$(last); btn 1 1 0
[ "$r" = "p1=$A p2=0" ] && ok "sleep, pad on later: controller's A: player 1 ($r)" || bad "sleep, pad on later: $r"
hot 0 10 1; hot 0 9 1
ended && ok "sleep: device's Menu+Start ends RetroArch" || { bad "sleep: Menu+Start did nothing"; stop; }

# 6. Two controllers: the second is player 2.
reset_pads; pad 0 gpio-keys-gamepad; pad 1 "Pro Controller"; pad 2 "Pro Controller"
start two
btn 2 1 1; r=$(last); btn 2 1 0
[ "$r" = "p1=0 p2=$A" ] && ok "two pads: the second's A: player 2 ($r)" || bad "two pads: the second's A: $r"
btn 1 1 1; r=$(last); btn 1 1 0
[ "$r" = "p1=$A p2=0" ] && ok "two pads: the first's A: player 1 ($r)" || bad "two pads: the first's A: $r"
stop

# 7. The user's remap file (Mapped Port of port 2 = 2) still wins.
reset_pads; pad 0 gpio-keys-gamepad; pad 1 "Pro Controller"
mkdir -p "/mnt/games/PaperPlane/retroarch/remaps/PP Pads"
printf 'input_remap_port_p1 = "0"\ninput_remap_port_p2 = "1"\n' > "/mnt/games/PaperPlane/retroarch/remaps/PP Pads/PP Pads.rmp"
start remap
btn 1 1 1; r=$(last); btn 1 1 0
[ "$r" = "p1=0 p2=$A" ] && ok "user's remap: controller's A: player 2 ($r)" || bad "user's remap: $r"
stop
rm -rf /mnt/games/PaperPlane/retroarch/remaps

# 8. Without the variable: upstream (the controller player 2; its Home+Start ends nothing; no log line).
reset_pads; pad 0 gpio-keys-gamepad; pad 1 "Pro Controller"
start upstream -
! grep -q 'PP_RA_PORT_MAP' $LOG && ok "no variable: no port map line" || bad "no variable: a port map line"
btn 1 1 1; r=$(last); btn 1 1 0
[ "$r" = "p1=0 p2=$A" ] && ok "no variable: controller's A: player 2 ($r)" || bad "no variable: controller's A: $r"
hot 1 11 1; hot 1 10 1; sleep 1 # a window: nothing may end it
kill -0 $pid 2>/dev/null && ok "no variable: controller's Home+Start ends nothing (upstream)" || bad "no variable: it ended"
stop

# 9. The RG40XXH: its retroarch.cfg and its gamepad, H700 Gamepad (joydev: Menu 10, L3 11, R3 12, Up 13 .. Right
#    16; axes 0 X, 1 Y, 2 RX, 3 RY). Its profile is found (autodetect); Up and L3 reach the core as player 1's; both
#    sticks are the core's analog input, + right and down; Menu+Start ends RetroArch.
#    RetroArch's debug lines name the profile (the menu asks for them on a test boot with a controller).
reset_pads; pad 0 "H700 Gamepad"
cp $W/root40/retroarch-protected.cfg $W/root40/protected.keep
printf 'frontend_log_level = "0"\n' >> $W/root40/retroarch-protected.cfg
ROOT=$W/root40 start rg40xxh
mv $W/root40/protected.keep $W/root40/retroarch-protected.cfg
grep -iE 'autoconf' $LOG | grep -q 'H700 Gamepad' \
  && ok "RG40XXH: its profile found" || { bad "RG40XXH: no profile line for H700 Gamepad"; grep -iE 'H700|autoconf' $LOG | head -20; }
UP=16 L3=16384 # RETRO_DEVICE_ID_JOYPAD_UP 4, L3 14
btn 0 13 1; r=$(last); btn 0 13 0
[ "$r" = "p1=$UP p2=0" ] && ok "RG40XXH: Up (13) is player 1's Up ($r)" || bad "RG40XXH: Up: $r"
btn 0 11 1; r=$(last); btn 0 11 0
[ "$r" = "p1=$L3 p2=0" ] && ok "RG40XXH: L3 (11) is player 1's L3 ($r)" || bad "RG40XXH: L3: $r"
event 0 0 20000 2; event 0 1 20000 2; event 0 2 20000 2; event 0 3 -20000 2
waitlog '^STICKS lx=[1-9][0-9]* ly=[1-9][0-9]* rx=[1-9][0-9]* ry=-[1-9][0-9]*$' 10 \
  && ok "RG40XXH: both sticks are the core's analog input ($(grep '^STICKS ' $LOG | tail -1))" \
  || bad "RG40XXH: sticks: $(grep '^STICKS ' $LOG | tail -1)"
for a in 0 1 2 3; do event 0 $a 0 2; done
rm -f /mnt/games/States/*
hot 0 10 1; tap 0 16; tap 0 6; hot 0 10 0  # Menu+Right (16 here), Menu+L2: slot 1
i=0; while ! ls /mnt/games/States | grep -qx 'test\.state1' && [ $i -lt 200 ]; do sleep 0.05; i=$((i + 1)); done
ls /mnt/games/States | grep -qx 'test\.state1' && ok "RG40XXH: Menu+Right, Menu+L2: slot 1" || bad "RG40XXH: no slot 1 state ($(ls /mnt/games/States))"
hot 0 10 1; hot 0 9 1
ended && ok "RG40XXH: Menu+Start ends RetroArch" || { bad "RG40XXH: Menu+Start did nothing"; stop; }

# 10. The D-pad as the left stick on a gamepad without sticks: axes 0 and 1 (the kernel's), at the ends as it sends them,
#     are the core's left stick; also with settings saved before the pad had axes. Menu+A, which switches it, is no A
#     in the game (the menu's runtime file: input_hotkey_block_delay).
printf 'input_player1_l_x_plus_axis = "nul"\ninput_player1_l_x_minus_axis = "nul"\ninput_player1_l_y_plus_axis = "nul"\ninput_player1_l_y_minus_axis = "nul"\n' \
  > /mnt/games/PaperPlane/retroarch.cfg
cp $W/runtime $W/runtime.keep
printf 'input_hotkey_block_delay = "0"\n' >> $W/runtime
for saved in "" /mnt/games/PaperPlane/retroarch.cfg; do
  what="D-pad as stick${saved:+, saved settings}"
  reset_pads; pad 0 gpio-keys-gamepad
  SAVED=$saved start "dpad-stick${saved:+-saved}"
  event 0 0 -32767 2
  waitlog '^STICKS lx=-3[0-9]{4} ly=0 rx=0 ry=0$' 10 && ok "$what: left" || bad "$what: left: $(grep '^STICKS ' $LOG | tail -1)"
  event 0 0 0 2; event 0 1 32767 2
  waitlog '^STICKS lx=0 ly=3[0-9]{4} rx=0 ry=0$' 10 && ok "$what: down" || bad "$what: down: $(grep '^STICKS ' $LOG | tail -1)"
  event 0 1 0 2
  n=$(grep -c '^PADS ' $LOG); hot 0 10 1; tap 0 1; hot 0 10 0
  [ "$(grep -c '^PADS ' $LOG)" = "$n" ] && ok "$what: Menu+A is no A in the game" || bad "$what: Menu+A reached the game: $(last)"
  btn 0 1 1; r=$(last); btn 0 1 0
  [ "$r" = "p1=$A p2=0" ] && ok "$what: then A alone is ($r)" || bad "$what: A alone: $r"
  stop
done
mv $W/runtime.keep $W/runtime
rm -f /mnt/games/PaperPlane/retroarch.cfg

[ $fail = 0 ] && echo "ALL OK ($CHIP)" || echo "FAILED ($CHIP)"
exit $fail
