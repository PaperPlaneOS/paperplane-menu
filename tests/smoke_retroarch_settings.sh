#!/bin/sh
# Runs inside the shared build environment (scripts/trixie_env.sh; see tests/run_smoke_retroarch_settings.sh): the real, patched
# RetroArch with null video and audio, the real retroarch.cfg and retroarch-protected.cfg, and
# GAMES at /mnt/games as on the device (the container is thrown away). Checks: F+X opens RGUI and
# F+Start still quits from it; a save of the
# root's settings goes to GAMES (the patch); PaperPlane's own defaults (the shader on, RGUI's A confirms) are not
# written while unchanged, and the user's other choice is; protected values win over saved ones and the user's
# append file still wins over both; SIGTERM ends RetroArch normally, auto save state included,
# also with RGUI open; RetroArch's own menu with no game. In RGUI A confirms and B goes back.
set -u
# need FILE...: the built files this test runs; a missing one stops it at once (tests/suites.json "inputs").
need() {
  _need=0
  for _f; do [ -e "$_f" ] || { echo "FAIL not built: $_f"; _need=1; }; done
  [ $_need = 0 ] || { echo "RA-SETTINGS-SMOKE-FAILED"; exit 1; }
}
# started LOG: RetroArch got as far as its main() (its PP_TIMING ra_main line in LOG). If not, no check after this
# can pass: the script stops here with the log's end, instead of waiting out every check's timeout.
started() {
  grep -q 'PP_TIMING ra_main' "$1" && return 0
  echo "FAIL RetroArch did not start ($1): the remaining checks were not run"; tail -20 "$1"
  [ -z "${pid:-}" ] || kill -9 $pid 2>/dev/null
  echo "RA-SETTINGS-SMOKE-FAILED"; exit 1
}
[ -n "${RA:-}" ] || need /repo/out/retroarch/retroarch
need /repo/out/cores/gpsp_libretro.so /repo/out/retroarch/retroarch-defaults.cfg \
  /repo/out/frontend-files/rk3326/overlay/frontend/paperplane/retroarch.cfg \
  /repo/out/frontend-files/rk3326/overlay/frontend/paperplane/retroarch-protected.cfg
W=/tmp/rasmoke
rm -rf $W /mnt/games; mkdir -p $W /mnt/games/PaperPlane /mnt/games/Saves /mnt/games/States /mnt/games/Screenshots /mnt/games/Bios
# The cores folder retroarch.cfg names, as on the device (RetroArch replaces a missing one).
mkdir -p /frontend/paperplane/cores
cd $W
python3 -I /repo/tests/make_test_roms.py $W/roms >/dev/null

# PaperPlane's Mesa and glvnd's run-time libraries (mounted by the runner): RetroArch's libraries, as on the root.
# Null video never draws with them.
tar -xzf /mesa/mesa-install.tar.gz -C / && cp -a /mesa/glvnd/usr/. /usr/ && ldconfig

# At the device's path: RetroArch saves folders under its own folder as ":/..." (":" is the
# program's folder), as retroarch-defaults.cfg has them.
if [ -z "${RA:-}" ]; then cp /repo/out/retroarch/retroarch /frontend/paperplane/retroarch; RA=/frontend/paperplane/retroarch; fi
CORE=/repo/out/cores/gpsp_libretro.so
ROM=$W/roms/test.gba
BASE=$W/root/retroarch.cfg
PROT=$W/root/retroarch-protected.cfg
SAVED=/mnt/games/PaperPlane/retroarch.cfg
mkdir -p $W/root
cp /repo/out/frontend-files/rk3326/overlay/frontend/paperplane/retroarch.cfg $BASE
cp /repo/out/frontend-files/rk3326/overlay/frontend/paperplane/retroarch-protected.cfg $PROT
# The user's append file, last: here it swaps the device's drivers for null ones, as
# smoke_cores.sh does. Nothing else.
cat > $W/append <<CFG
video_driver = "null"
video_context_driver = ""
audio_driver = "null"
CFG
DEFAULTS=$W/root/retroarch-defaults.cfg
cp /repo/out/retroarch/retroarch-defaults.cfg $DEFAULTS
export PP_RA_CONFIG_FROM=$BASE PP_RA_CONFIG_SAVE=$SAVED PP_RA_CONFIG_DEFAULTS=$DEFAULTS
fail=0
ok() { echo "OK   $*"; }
bad() { echo "FAIL $*"; fail=1; }

# Buttons on a stand-in /dev/input/js0, as linuxraw reads them, from RetroArch's first frame in LOG on (linuxraw
# has the pad open by then). Usage: pad LOG "16+ 2+ 2- ..." with waits: "w0.5". Runs in the background; the pad
# stays open until unpad.
pad() {
  rm -rf /dev/input; mkdir -p /dev/input; mkfifo /dev/input/js0
  python3 -I - "$1" "$2" <<'PY' &
import os, struct, sys, time
fd = os.open("/dev/input/js0", os.O_RDWR)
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
for step in sys.argv[2].split():
    if step.startswith("w"):
        time.sleep(float(step[1:])); continue
    n, v = int(step[:-1]), 1 if step.endswith("+") else 0
    os.write(fd, struct.pack("<IhBB", 0, v, 1, n))
    time.sleep(0.15)
time.sleep(60)
PY
  PAD=$!
}
unpad() { kill $PAD 2>/dev/null; wait $PAD 2>/dev/null; rm -rf /dev/input; }
# upto LOG TEXT: until RetroArch ($pid) has logged TEXT; fails if it ends first or after 60 s.
upto() {
  i=0
  while ! grep -qF "$2" "$1"; do
    if ! kill -0 $pid 2>/dev/null || [ $i -ge 1200 ]; then grep -qF "$2" "$1"; return; fi
    sleep 0.05; i=$((i + 1))
  done
}
# term LOG [TEXT]: SIGTERM to RetroArch once it has logged TEXT (default: its first frame); rc is its exit code.
term() {
  upto "$1" "${2:-PP_TIMING ra_first_frame}" || { started "$1"; bad "$(basename $1 .log): no '${2:-PP_TIMING ra_first_frame}' before SIGTERM"; }
  kill -TERM $pid; wait $pid; rc=$?
}

# 1. F+X opens RGUI in a game; F+Start quits from RGUI with rc 0. RGUI opens when X is let go,
#    and then takes no hotkey until every button is up (input_driver.c, WAIT_INPUT_RELEASE), so
#    F is let go and pressed again, as a thumb would.
pad $W/fx.log "16+ w0.3 2+ 2- 16- w1.0 16+ w0.3 13+ 13- 16-"
timeout 15 $RA --verbose --config $BASE --appendconfig "$W/append" -L $CORE $ROM > $W/fx.log 2>&1
rc=$?; unpad
started $W/fx.log
grep -q "PP_TIMING ra_menu_open" $W/fx.log && ok "F+X opened RetroArch's menu" || bad "F+X: no ra_menu_open"
[ $rc = 0 ] && ok "F+Start from RGUI quit, rc 0" || { bad "F+Start from RGUI rc=$rc"; tail -5 $W/fx.log; }
grep -q "PP_CONFIG_SAVED" $W/fx.log && bad "a config was saved without being asked" || ok "nothing saved at quit by default"
[ -e $SAVED ] && bad "saved file exists" || ok "no file on GAMES after a game and RGUI with no save"

# X alone (no F) must not open it.
pad $W/x.log "2+ 2- w1.0 16+ w0.3 13+ 13- 16-"
timeout 15 $RA --verbose --config $BASE --appendconfig "$W/append" -L $CORE $ROM > $W/x.log 2>&1
rc=$?; unpad
grep -q "PP_TIMING ra_menu_open" $W/x.log && bad "X alone opened RGUI" || ok "X alone does not open RGUI"

# 1b. In RGUI A confirms (menu_swap_ok_cancel_buttons false; upstream's default has B): F+X opens it on the Quick Menu,
#     whose first entry is Resume, and A there closes it (ra_menu_gone). B goes back to the Main Menu instead: the menu
#     stays open until F+Start quits from it.
pad $W/ok.log "16+ w0.3 2+ 2- 16- w1.0 1+ 1- w1.0 16+ w0.3 13+ 13- 16-"
timeout 15 $RA --verbose --config $BASE --appendconfig "$W/append" -L $CORE $ROM > $W/ok.log 2>&1
rc=$?; unpad
grep -q "PP_TIMING ra_menu_open" $W/ok.log && grep -q "PP_TIMING ra_menu_gone" $W/ok.log && [ $rc = 0 ] \
  && ok "A on Resume closed RetroArch's menu" || bad "A in RGUI: no ra_menu_gone (rc=$rc)"
pad $W/back.log "16+ w0.3 2+ 2- 16- w1.0 0+ 0- w1.0 16+ w0.3 13+ 13- 16-"
timeout 15 $RA --verbose --config $BASE --appendconfig "$W/append" -L $CORE $ROM > $W/back.log 2>&1
rc=$?; unpad
grep -q "PP_TIMING ra_menu_open" $W/back.log && ! grep -q "PP_TIMING ra_menu_gone" $W/back.log && [ $rc = 0 ] \
  && ok "B in RGUI went back, the menu stayed open" || bad "B in RGUI: ra_menu_gone or rc=$rc"

# 2. The first save goes to GAMES, not to the root's file. config_save_on_exit is used to ask for
#    the save without driving RGUI: it calls the same command_event_save_current_config() as
#    RGUI's "Save Current Configuration".
sum0=$(sha256sum $BASE | cut -c1-64)
printf 'config_save_on_exit = "true"\n' > $W/ask-save
$RA --verbose --config $BASE --appendconfig "$W/ask-save|$W/append" -L $CORE $ROM > $W/save.log 2>&1 &
pid=$!; term $W/save.log
[ "$(sha256sum $BASE | cut -c1-64)" = "$sum0" ] && ok "root's retroarch.cfg untouched" || bad "root's file changed"
grep -q "PP_CONFIG_SAVED $SAVED" $W/save.log && [ -e $SAVED ] && ok "saved to GAMES ($(wc -c < $SAVED) bytes, $(wc -l < $SAVED) lines)" \
  || { bad "no save on GAMES rc=$rc"; grep -i config $W/save.log | tail -5; }
# Trimmed: nothing that equals the image's settings, nothing a later file sets.
grep -q "PP_CONFIG_TRIM kept=0 " $W/save.log && ok "nothing changed, nothing kept: $(grep -o 'PP_CONFIG_TRIM.*' $W/save.log)" \
  || bad "first save with no change: $(grep -o 'PP_CONFIG_TRIM.*' $W/save.log), $(cat $SAVED | tr '\n' ' ')"
[ "$(wc -l < $SAVED)" -lt 40 ] && ok "saved file is $(wc -l < $SAVED) lines: $(sed 's/ = .*//' $SAVED | tr '\n' ' ')" || bad "saved file has $(wc -l < $SAVED) lines"
grep -q '^input_menu_toggle_btn' $SAVED && bad "an unchanged setting (the F+X bind) was written" || ok "unchanged settings not written (F+X bind)"
grep -q '^video_shader_enable' $SAVED && bad "the unchanged shader setting was written" || ok "unchanged shader setting not written"
grep -q '^menu_swap_ok_cancel_buttons' $SAVED && bad "the unchanged RGUI button setting was written" \
  || ok "unchanged RGUI button setting not written"
grep -q '^config_save_on_exit\|^video_driver\|^audio_driver' $SAVED && bad "a setting from a later file was written" || ok "settings a later file sets not written"
[ ! -e $SAVED.tmp ] && ok "no temporary file left" || bad "$SAVED.tmp left"

# 2b. A changed setting survives a save and a relaunch; the effective settings are the same as
#     with the full file. FULL is an untrimmed save (no defaults file), as images before the trim
#     wrote, with one setting changed.
FULL=$W/full.cfg
PP_RA_CONFIG_SAVE=$FULL PP_RA_CONFIG_DEFAULTS= $RA --verbose --config $BASE --appendconfig "$W/ask-save|$W/append" --menu > $W/full.log 2>&1 &
pid=$!; term $W/full.log
[ "$(wc -l < $FULL)" -gt 3000 ] && ok "no defaults file: full save ($(wc -l < $FULL) lines), as before" || bad "full save $(wc -l < $FULL) lines"
grep -q "PP_CONFIG_TRIM" $W/full.log && bad "trim ran with no defaults file" || ok "no trim without a defaults file"
grep -qx 'menu_show_load_content_animation = "false"' $FULL && grep -qx 'video_font_enable = "true"' $FULL \
  && ok "notifications on, no load animation (as RetroArch holds them)" || bad "notifications or load animation not as retroarch.cfg sets them"
sed -i 's|^video_scale_integer = .*|video_scale_integer = "true"|' $FULL
cp $FULL $W/full-changed.cfg
cp $FULL $SAVED
$RA --verbose --config $BASE --appendconfig "$SAVED|$PROT|$W/ask-save|$W/append" --menu > $W/trim2.log 2>&1 &
pid=$!; term $W/trim2.log
grep -qx 'video_scale_integer = "true"' $SAVED && ok "changed setting kept by the trim of a full file" || bad "changed setting lost"
grep -q '^video_smooth' $SAVED && bad "unchanged video_smooth written" || ok "unchanged video_smooth not written"
[ "$(wc -l < $SAVED)" -lt 40 ] && ok "old full file trimmed to $(wc -l < $SAVED) lines" || bad "trim of a full file: $(wc -l < $SAVED) lines"
#    Relaunch with the trimmed file and save again: still there.
$RA --verbose --config $BASE --appendconfig "$SAVED|$PROT|$W/ask-save|$W/append" --menu > $W/trim3.log 2>&1 &
pid=$!; term $W/trim3.log
grep -qx 'video_scale_integer = "true"' $SAVED && ok "changed setting survives a relaunch and a second save" || bad "lost on relaunch"
#    Effective settings: a full save after loading the trimmed file equals one after loading the
#    full file it came from.
for n in trim full; do
  src=$SAVED; [ $n = full ] && src=$W/full-changed.cfg
  rm -f $W/eff-$n.cfg
  PP_RA_CONFIG_SAVE=$W/eff-$n.cfg PP_RA_CONFIG_DEFAULTS= $RA --verbose --config $BASE --appendconfig "$src|$PROT|$W/ask-save|$W/append" --menu > $W/eff-$n.log 2>&1 &
  pid=$!; term $W/eff-$n.log
done
cmp -s $W/eff-trim.cfg $W/eff-full.cfg && ok "trimmed and full files give the same settings ($(wc -l < $W/eff-trim.cfg) lines)" \
  || { bad "trimmed and full differ"; diff $W/eff-trim.cfg $W/eff-full.cfg | head -10; }
#    A missing defaults file leaves the full file, as before.
cp $W/full-changed.cfg $SAVED
PP_RA_CONFIG_DEFAULTS=$W/none.cfg $RA --verbose --config $BASE --appendconfig "$SAVED|$PROT|$W/ask-save|$W/append" --menu > $W/nodef.log 2>&1 &
pid=$!; term $W/nodef.log
grep -q "PP_CONFIG_TRIM none: no defaults file" $W/nodef.log && [ "$(wc -l < $SAVED)" -gt 3000 ] && ok "missing defaults file: full file kept" || bad "missing defaults file"
#    Back to a trimmed first save for the sections below.
rm -f $SAVED
$RA --verbose --config $BASE --appendconfig "$W/ask-save|$W/append" -L $CORE $ROM > $W/resave.log 2>&1 &
pid=$!; term $W/resave.log

# 2c. The user's own choice against PaperPlane's defaults, as RGUI saves it, stays through the trim and a save: the
#     shader off, RGUI's B confirming.
cp $SAVED $W/saved-first
printf 'video_shader_enable = "false"\nmenu_swap_ok_cancel_buttons = "true"\n' >> $SAVED
$RA --verbose --config $BASE --appendconfig "$SAVED|$PROT|$W/ask-save|$W/append" --menu > $W/user.log 2>&1 &
pid=$!; term $W/user.log
grep -qx 'video_shader_enable = "false"' $SAVED && ok "the user's shader off kept" || bad "the user's shader off lost"
grep -qx 'menu_swap_ok_cancel_buttons = "true"' $SAVED && ok "the user's RGUI buttons kept" || bad "the user's RGUI buttons lost"
cp $W/saved-first $SAVED

# 3. Protected values win over saved ones; the user's append file wins over both.
#    The saved file now asks for things that would break games here.
cat >> $SAVED <<'CFG'
savestate_directory = "/tmp/rasmoke/wrong"
input_joypad_driver = "null"
global_core_options = "false"
CFG
grep -q 'savestate_directory = "/tmp/rasmoke/wrong"' $SAVED || bad "test setup: sed"
CHAIN="$SAVED|$PROT|$W/append"
pad $W/prot.log "16+ w0.3 6+ 6- w0.8 13+ 13- 16-"
timeout 15 $RA --verbose --config $BASE --appendconfig "$CHAIN" -L $CORE $ROM > $W/prot.log 2>&1
rc=$?; unpad
[ -e /mnt/games/States/test.state ] && ok "F+L2 state in the protected folder (/mnt/games/States)" || bad "no state in /mnt/games/States"
[ -e $W/wrong ] && bad "the saved folder was used" || ok "the saved (bad) folder was not used"
# global_core_options false would make RetroArch make <config folder>/gpSP/ for per-core options.
[ -e /mnt/games/PaperPlane/retroarch ] && bad "PaperPlane/retroarch made at launch" || ok "nothing made in PaperPlane/retroarch at launch (global_core_options protected)"
[ $rc = 0 ] && ok "linuxraw buttons worked though the saved file says null (protected), rc 0" || { bad "rc=$rc"; tail -5 $W/prot.log; }
rm -f /mnt/games/States/test.state

# 4. SIGTERM: the normal close. Auto save state turned on by the user (in the saved file).
echo 'savestate_auto_save = "true"' >> $SAVED
$RA --verbose --config $BASE --appendconfig "$CHAIN" -L $CORE $ROM > $W/term.log 2>&1 &
pid=$!; term $W/term.log
[ $rc = 0 ] && [ -s /mnt/games/States/test.state.auto ] && ok "SIGTERM: rc 0 and test.state.auto written" \
  || { bad "SIGTERM: rc=$rc, no auto state"; tail -5 $W/term.log; }
rm -f /mnt/games/States/test.state.auto
#    The same with RGUI open (F+X, then SIGTERM, as Power held does).
pad $W/termmenu.log "16+ w0.3 2+ 2- 16-"
$RA --verbose --config $BASE --appendconfig "$CHAIN" -L $CORE $ROM > $W/termmenu.log 2>&1 &
pid=$!; term $W/termmenu.log "PP_TIMING ra_menu_drawn"; unpad
grep -q "PP_TIMING ra_menu_open" $W/termmenu.log || bad "RGUI did not open before SIGTERM"
[ $rc = 0 ] && [ -s /mnt/games/States/test.state.auto ] && ok "SIGTERM with RGUI open: rc 0 and test.state.auto written" \
  || { bad "SIGTERM in RGUI: rc=$rc"; tail -5 $W/termmenu.log; }
rm -f /mnt/games/States/test.state.auto
#    F+Start too.
pad $W/quit.log "16+ w0.3 13+ 13- 16-"
timeout 15 $RA --verbose --config $BASE --appendconfig "$CHAIN" -L $CORE $ROM > $W/quit.log 2>&1
rc=$?; unpad
[ $rc = 0 ] && [ -s /mnt/games/States/test.state.auto ] && ok "F+Start: rc 0 and test.state.auto written" || bad "F+Start auto state rc=$rc"
rm -f /mnt/games/States/test.state.auto
sed -i '/^savestate_auto_save = /d' $SAVED

# 5. RetroArch's own menu with no game, as "RetroArch settings" starts it; F+Start ends it.
pad $W/menu.log "16+ w0.3 13+ 13- 16-"
timeout 15 $RA --verbose --config $BASE --appendconfig "$CHAIN" --menu > $W/menu.log 2>&1
rc=$?; unpad
[ $rc = 0 ] && grep -q "PP_TIMING ra_first_frame" $W/menu.log && ok "--menu: drew, F+Start quit rc 0" || { bad "--menu rc=$rc"; tail -5 $W/menu.log; }
$RA --verbose --config $BASE --appendconfig "$CHAIN" --menu > $W/menuterm.log 2>&1 &
pid=$!; term $W/menuterm.log
[ $rc = 0 ] && ok "--menu: SIGTERM rc 0" || bad "--menu SIGTERM rc=$rc"

[ $fail = 0 ] && echo RA-SETTINGS-SMOKE-OK || echo RA-SETTINGS-SMOKE-FAILED
exit $fail
