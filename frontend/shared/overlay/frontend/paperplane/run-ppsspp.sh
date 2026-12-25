#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# PaperPlane (every chip): a PSP game in standalone PPSSPP (PaperPlane's ppsspp-standalone package, packed in
# /frontend/paperplane/ppsspp-standalone), started by the menu with Settings > PSP emulator at Standalone
# (src/features/psp_sa.h).
#
#   run-ppsspp.sh GAME
#
# The game starts at once (no PPSSPP game list), and leaving it ends PPSSPP (--pause-menu-exit): the menu comes back.
# The memory stick is GAMES/Saves, as the libretro core's: PSP/SAVEDATA is shared, PPSSPP's own files are in
# Saves/PSP/SYSTEM. Its ppsspp.ini there is written only when missing, so what is changed in PPSSPP's own settings
# stays: the libretro core's speed settings (the menu's systems.c PP_SYS_PSP): 1x, JIT, fast memory, auto frameskip,
# buffer effects drawn at a lower resolution, no GPU read-backs, no texture scaling, deposterizing or anisotropic
# filtering, automatic texture filtering, no frame shown twice; no first-run screens, no exit question; a game's newest
# save state loaded at its start (Settings > System > Auto load savestate: Newest save; not with the menu's own state or
# fresh start, PaperPlane's patch 0013); PPSSPP's own screens smaller (UI size adjustment (DPI) -3); combinations
# allowed in PPSSPP's control mapping (the hotkeys are combinations: a hotkey is mapped there as the hotkey button
# held with another). Its controls.ini is the menu's (src/features/hotkeys.h: the PSP's buttons, the sticks and
# Settings > Hotkeys' hotkeys).
#
# Saves and resumes are PPSSPP's and the menu's (PaperPlane's ppsspp-standalone patch 0008, src/features/psp_sa.h):
# what the menu puts in the environment (PP_SWITCHER_FRAME, PP_SWITCHER_LABEL, PP_RESUME_LOAD, PP_FRESH_START) goes
# through as it is, and a quit (Menu+Start, the menu's SIGTERM) saves before PPSSPP ends.
#
# Log: PaperPlane/logs/ppsspp.txt (the previous run's in ppsspp.1.txt): the start, PPSSPP's own output, the first frame
# and the end. Watchdog: PPSSPP counts its frames in $PP_PSP_BEAT (PaperPlane's patch 0007); no first frame within
# PP_PSP_FIRST_FRAME_S awake seconds, or no new frame for PP_PSP_STALL_S, ends it (SIGTERM, then SIGKILL 3 s later:
# SDL turns SIGTERM into a quit event, which a stuck main thread never reads). A sleep does not count. The beat stays
# after the end: the menu reads it to know whether the game showed a frame (a game stopped for a TV plugged in or out
# with no state saved starts again from its start only when it had shown none). The exit code is PPSSPP's, or 124
# after the watchdog.
G=${PAPERPLANE_GAMES:-/mnt/games}
D=${PP_PSP_DIR:-/frontend/paperplane/ppsspp-standalone}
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
# Empty is written again too: a power cut before a new file's delayed write-back leaves it empty on FAT.
if [ ! -s "$SYS/ppsspp.ini" ]; then
  cat > "$SYS/ppsspp.ini" <<EOF
[General]
FirstRun = False
CheckForNewVersion = False
DiscordRichPresence = False
AskForExitConfirmationAfterSeconds = 0
PauseWhenMinimized = False
CurrentDirectory = $G/Roms/psp/
AutoLoadSaveState = 2
UIScaleFactor = -3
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
[Control]
AllowMappingCombos = True
[Achievements]
AchievementsChallengePos = -1
EOF
  # Challenge indicators off (-1, None), as in retroarch.cfg; then the menu's RetroAchievements lines for a first
  # ppsspp.ini (src/features/cheevos.h) without their [Achievements] line, already above.
  [ -f "$RUN/ppsspp-achievements" ] && sed 1d "$RUN/ppsspp-achievements" >> "$SYS/ppsspp.ini"
  log "wrote ppsspp.ini"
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

# The menu's stop (a Power hold, a TV plugged in or out) signals the whole group: PPSSPP quits on its own SIGTERM (after
# the save the menu asked for), and this waits for it.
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
rm -f "$WD"
sync "$LOG" 2>/dev/null || sync
exit "$rc"
