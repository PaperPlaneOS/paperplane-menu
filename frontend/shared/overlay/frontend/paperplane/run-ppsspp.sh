#!/bin/sh
# PaperPlane (every chip): a PSP game in standalone PPSSPP (PaperPlane's ppsspp-standalone package, packed in
# /frontend/paperplane/ppsspp), started by the menu with Settings > PSP emulator at Standalone (src/features/psp_sa.h).
# GPL-2.0-only, see LICENSE.
#
#   run-ppsspp.sh GAME
#
# The game starts at once (no PPSSPP game list), and leaving it ends PPSSPP (--pause-menu-exit): the menu comes back.
# The memory stick is GAMES/Saves, as the libretro core's: PSP/SAVEDATA is shared, PPSSPP's own files are in
# Saves/PSP/SYSTEM. Its ppsspp.ini and controls.ini there are written only when missing, so what is changed in
# PPSSPP's own settings stays:
#   ppsspp.ini: the libretro core's speed settings (the menu's systems.c PP_SYS_PSP): 1x, JIT, fast memory, auto
#     frameskip, buffer effects drawn at a lower resolution, no GPU read-backs, no texture scaling, deposterizing or
#     anisotropic filtering, automatic texture filtering, no frame shown twice; no first-run screens, no exit question.
#   controls.ini: the device's pad as SDL names its buttons by their printed labels (the image's controller line,
#     SDL_GAMECONTROLLERCONFIG_FILE): the PSP's buttons in the PSP's places, the left stick the analog stick; with
#     Menu (F on the RK3326) held, as RetroArch's hotkeys: Start quits, X opens PPSSPP's menu, L2 saves a state, R2
#     loads it, R1 fast-forwards while held.
#
# Log: PaperPlane/logs/ppsspp.txt (the previous run's in ppsspp.1.txt): the start, PPSSPP's own output, the first frame
# and the end. Watchdog: PPSSPP counts its frames in $PP_PSP_BEAT (PaperPlane's patch 0007); no first frame within
# PP_PSP_FIRST_FRAME_S awake seconds, or no new frame for PP_PSP_STALL_S, ends it (SIGTERM, then SIGKILL 3 s later:
# SDL turns SIGTERM into a quit event, which a stuck main thread never reads). A sleep does not count. The exit code
# is PPSSPP's, or 124 after the watchdog.
G=${PAPERPLANE_GAMES:-/mnt/games}
D=${PP_PSP_DIR:-/frontend/paperplane/ppsspp}
RUN=${PAPERPLANE_RUN:-/run/paperplane}
LOGS=$G/PaperPlane/logs
LOG=$LOGS/ppsspp.txt
BEAT=$RUN/ppsspp-beat
WD=$RUN/ppsspp-watchdog
SYS=$G/Saves/PSP/SYSTEM
FIRST_FRAME_S=${PP_PSP_FIRST_FRAME_S:-25}
STALL_S=${PP_PSP_STALL_S:-20}
game=$1

mkdir -p "$LOGS" "$SYS"
[ -f "$LOG" ] && mv -f "$LOG" "$LOGS/ppsspp.1.txt"
exec 3>"$LOG"
up() { { read -r u _ < /proc/uptime; } 2>/dev/null || u=0; printf '%s' "$u"; }
log() { printf '%s launcher %s\n' "$(up)" "$*" >&3; }
log "start game=$game"

# A start cut off by a power-off leaves OpenGL listed as failed, and the next start would not try it.
rm -f "$SYS/FailedGraphicsBackends.txt"
if [ ! -f "$SYS/ppsspp.ini" ]; then
  cat > "$SYS/ppsspp.ini" <<EOF
[General]
FirstRun = False
CheckForNewVersion = False
DiscordRichPresence = False
AskForExitConfirmationAfterSeconds = 0
PauseWhenMinimized = False
CurrentDirectory = $G/Roms/PSP/
[CPU]
CPUCore = 1
FastMemoryAccess = True
[Graphics]
GraphicsBackend = 0 (OPENGL)
FullScreen = True
InternalResolution = 1
FrameSkip = 1
AutoFrameSkip = True
SkipBufferEffects = False
BloomHack = 3
SkipGPUReadbackMode = 1
TexScalingLevel = 1
TexDeposterize = False
AnisotropyLevel = 0
TextureFiltering = 1
RenderDuplicateFrames = False
EOF
  log "wrote ppsspp.ini"
fi
# Pad 0 is device 10; button codes are PPSSPP's for SDL's buttons (SDL/SDLJoystick.cpp: a 189, b 190, x 191, y 188,
# rightshoulder 192, leftshoulder 193, back 196, start 197, guide 4); an axis is 4000 + 2 x its number, + 1 for the
# minus side (left stick 0 and 1, right stick 11 and 14, L2 17, R2 18). "A:B" is a combination.
if [ ! -f "$SYS/controls.ini" ]; then
  cat > "$SYS/controls.ini" <<EOF
[ControlMapping]
Up = 10-19
Down = 10-20
Left = 10-21
Right = 10-22
Circle = 10-189
Cross = 10-190
Square = 10-188
Triangle = 10-191
Start = 10-197
Select = 10-196
L = 10-193
R = 10-192
An.Up = 10-4003
An.Down = 10-4002
An.Left = 10-4001
An.Right = 10-4000
Exit App = 10-4:10-197
Pause = 10-4:10-191
Save State = 10-4:10-4034
Load State = 10-4:10-4036
Fast-forward = 10-4:10-192
EOF
  log "wrote controls.ini"
fi

rm -f "$BEAT" "$WD"
export PP_PSP_BEAT="$BEAT" SDL_VIDEO_DRIVER=kmsdrm SDL_AUDIO_DRIVER=alsa
cd "$D" || { log "end rc=127 why=no_program"; exit 127; }
./PPSSPPSDL --fullscreen --pause-menu-exit "--memstick=$G/Saves" "$game" >&3 2>&1 &
pid=$!
log "pid=$pid"

# The watchdog, beside it: one look a second, awake seconds only (sleep(1) does not run on while suspended).
(
  awake=0 first=0 beat= changed=0
  while kill -0 "$pid" 2>/dev/null; do
    sleep 1
    awake=$((awake + 1))
    b=$(cat "$BEAT" 2>/dev/null)
    if [ -n "$b" ] && [ "$b" != "$beat" ]; then
      beat=$b changed=$awake
      [ "$first" = 0 ] && first=$awake && log "first_frame awake_s=$awake"
    fi
    why=
    if [ "$first" = 0 ]; then
      [ "$awake" -ge "$FIRST_FRAME_S" ] && why=no_first_frame
    elif [ $((awake - changed)) -ge "$STALL_S" ]; then
      why=frames_stopped
    fi
    if [ -n "$why" ]; then
      echo "$why" > "$WD"
      log "watchdog why=$why awake_s=$awake frames=$(printf '%s' "$beat" | tr -d ' ')"
      kill -TERM "$pid" 2>/dev/null
      sleep 3
      kill -0 "$pid" 2>/dev/null && log "watchdog killed=1" && kill -KILL "$pid" 2>/dev/null
      exit 0
    fi
  done
) &
wd=$!

# The menu's stop (a Power hold, a TV plugged in or out) signals the whole group: PPSSPP quits on its own SIGTERM, and
# this waits for it.
trap ':' TERM INT
while :; do
  wait "$pid"
  rc=$?
  if [ "$rc" -gt 128 ] && kill -0 "$pid" 2>/dev/null; then continue; fi
  break
done
kill "$wd" 2>/dev/null
why=exit
if [ -f "$WD" ]; then
  why=watchdog_$(cat "$WD")
  rc=124
fi
log "end rc=$rc why=$why frames=$(tr -d ' \n' < "$BEAT" 2>/dev/null)"
exec 3>&-
rm -f "$BEAT" "$WD"
sync "$LOG" 2>/dev/null || sync
exit "$rc"
