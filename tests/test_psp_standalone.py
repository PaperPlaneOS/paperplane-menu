#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Standalone PPSSPP (src/features/psp_sa.h) on the host builds: Settings > Emulators (PSP only with the program,
after "Recent games", Standalone by default and for a settings file without the line, kept in settings.txt), a PSP game's launch with each value (RetroArch with
PPSSPP's core, or the launcher frontend/shared/overlay/frontend/paperplane/run-ppsspp.sh with a stand-in PPSSPPSDL),
what the launcher writes once and passes on, the quit, the menu's stops (Power held) and the launcher's watchdog; on the
TV (its connector and sound for SDL) and a TV plugged in or out (saved, then started again from that state on the new
output); on the RK3326's build the panel's turn for SDL unless pp_rotate=0.

  make host PLATFORM=h700 && make host
  python3 -I tests/test_psp_standalone.py
"""
import os
import re
import socket
import struct
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
sys.dont_write_bytecode = True
import exec_cache  # noqa: E402  stand-ins written once and linked (macOS's first-exec check)
import test_h700  # noqa: E402
from test_h700 import Base, read, read_bytes, write  # noqa: E402
from test_menu import ppsc, rendered, run_menu  # noqa: E402

LAUNCHER = os.path.join(ROOT, "frontend", "shared", "overlay", "frontend", "paperplane", "run-ppsspp.sh")
# The H700's root retroarch.cfg (its joypad numbers and default hotkeys: Menu 10, Start 9, X 3, Select 8, L2 6).
H700_CFG = os.path.join(rendered("h700"), "overlay", "frontend", "paperplane", "retroarch.cfg")
RK3326_BIN = os.environ.get("PP_MENU_BIN_RK3326", os.path.join(ROOT, "out", "host", "pp-menu-host"))
# A stand-in PPSSPPSDL: records what it got, is up for the script's "ingame" lines, then acts on FAKE_PSP_MODE (a list
# "a,b,...": the test's first run takes the first, the second run the second, and so on, the last for every later run):
#   quit     a frame, then ends by itself with 0 (Menu+Start, or the game left from PPSSPP's menu)
#   run      frames until SIGTERM, then ends with 0 (SDL's quit event)
#   noframe  no frame at all, and SIGTERM ignored (a PPSSPP stuck before its first frame)
#   blank    no frame at all; SIGTERM ends it with 0, nothing saved (a PPSSPP stopped while it starts)
#   stall    one frame, then none; SIGTERM ends it
#   crash    a frame, then SIGSEGV
# It plays PaperPlane's ppsspp-standalone patch 0008: PP_RESUME_LOAD loads (FAKE_PSP_LOAD=fail or no file: exit 75), and a
# quit (the end of quit, run's SIGTERM) saves for the menu's request (resume-request: the state there, FAKE_PSP_FRAME as
# "screen" beside it) or for Recent games (PP_SWITCHER_FRAME: the auto state in the memory stick's PPSSPP_STATE,
# FAKE_PSP_FRAME at that path), with the results in the menu's files. At its end PPSSPP writes its controls as its
# IniFile's Save does (a UTF-8 byte order mark first, unmapped actions left out): FAKE_PSP_CONTROLS, "<name> = <value>",
# is a line the player changed in PPSSPP's own screen; FAKE_PSP_CONTROLS_FILE a file whose text it writes instead.
FAKE_PPSSPP = r"""#!/bin/sh
out="$PAPERPLANE_RUN/ppsspp"
mkdir -p "$out"
runs=$(($(cat "$out/runs" 2>/dev/null || echo 0) + 1)); echo "$runs" > "$out/runs"
modes=${FAKE_PSP_MODE:-quit},; i=0
while [ -n "$modes" ]; do mode=${modes%%,*}; modes=${modes#*,}; i=$((i + 1)); [ "$i" -ge "$runs" ] && break; done
printf '%s\n' "$@" > "$out/args"
env > "$out/env"
pwd > "$out/cwd"
echo "$$" > "$out/pid"
ps -o pgid= -p $$ | tr -d ' ' > "$out/pgid"
echo "PPSSPP stand-in up"
for a; do case $a in --memstick=*) ms=${a#--memstick=} ;; esac; game=$a; done
beat() { printf '%10u\n' "$1" > "$PP_PSP_BEAT"; }
quit_saves() {
  if [ -f "$PAPERPLANE_RUN/resume-request" ]; then
    t=$(head -n 1 "$PAPERPLANE_RUN/resume-request"); rm -f "$PAPERPLANE_RUN/resume-request" "$(dirname "$t")/screen"
    sc=" screen=0 screen_ms=0 screen_from=none"
    if [ -n "$FAKE_PSP_FRAME" ]; then
      cp "$FAKE_PSP_FRAME" "$(dirname "$t")/screen" && sc=" screen=$(wc -c < "$FAKE_PSP_FRAME" | tr -d ' ') screen_ms=1 screen_from=gpu"
    fi
    printf 'a ppsspp state' > "$t.tmp" && mv "$t.tmp" "$t"
    r="ok bytes=14 raw=14 ms=1 serialize_ms=0 compress_ms=0 write_ms=0 sync_ms=0 threads=1 muted=1 saving=0 label_ms=-1$sc"
    echo "resume $r" >> "$out/saves"; echo "$r" > "$PAPERPLANE_RUN/resume-result"; echo "PP_RESUME save=$r"
  elif [ -n "$PP_SWITCHER_FRAME" ]; then
    st="$ms/PSP/PPSSPP_STATE/$(basename "$game" | sed 's/[.][^.]*$//').auto.ppst"
    mkdir -p "$ms/PSP/PPSSPP_STATE" && printf 'a ppsspp state' > "$st"
    sc="screen=0 screen_from=none"
    if [ -n "$FAKE_PSP_FRAME" ]; then
      cp "$FAKE_PSP_FRAME" "$PP_SWITCHER_FRAME" && sc="screen=$(wc -c < "$FAKE_PSP_FRAME" | tr -d ' ') screen_from=gpu"
    fi
    r="ok bytes=14 raw=14 ms=1 serialize_ms=0 compress_ms=0 write_ms=0 sync_ms=0 threads=1 muted=1 saving=0 label_ms=-1 $sc state=$st"
    echo "switcher $r" >> "$out/saves"; echo "$r" > "$PAPERPLANE_RUN/switcher-result"; echo "PP_SWITCHER save=$r"
  fi
  c="$ms/PSP/SYSTEM/controls.ini"
  if [ -n "$FAKE_PSP_CONTROLS_FILE" ]; then
    cp "$FAKE_PSP_CONTROLS_FILE" "$c"
  elif [ -f "$c" ]; then
    if [ "$(head -c 3 "$c" | od -An -tx1 | tr -d ' \n')" = efbbbf ]; then tail -c +4 "$c" > "$c.body"; else cp "$c" "$c.body"; fi
    { printf '\357\273\277'; grep -v ' = $' "$c.body" | grep -v "^${FAKE_PSP_CONTROLS%% = *} = "
      [ -z "$FAKE_PSP_CONTROLS" ] || printf '%s\n' "$FAKE_PSP_CONTROLS"; } > "$c.new"
    rm -f "$c.body"; mv "$c.new" "$c"
  fi
}
if [ -n "$PP_RESUME_LOAD" ]; then
  echo "load $PP_RESUME_LOAD" >> "$out/args"
  if [ "${FAKE_PSP_LOAD:-ok}" = fail ] || [ ! -f "$PP_RESUME_LOAD" ]; then
    echo "PP_RESUME load=failed why=state"; echo load=failed > "$PAPERPLANE_RUN/ppsspp-resume"; exit 75
  fi
  echo "PP_RESUME load=ok ms=1"; echo load=ok > "$PAPERPLANE_RUN/ppsspp-resume"
fi
case "$mode" in
  quit) beat 1; [ -z "$PP_FAKE_GAME_UP" ] || echo up > "$PP_FAKE_GAME_UP"; sleep 0.3; quit_saves; exit 0 ;;
  run) trap 'echo got-term >> "$out/args"; quit_saves; exit 0' TERM
    [ -z "$PP_FAKE_GAME_UP" ] || echo up > "$PP_FAKE_GAME_UP"
    i=0; while :; do i=$((i + 1)); beat $i; sleep 0.1; done ;;
  noframe) trap 'echo ignored-term >> "$out/args"' TERM
    [ -z "$PP_FAKE_GAME_UP" ] || echo up > "$PP_FAKE_GAME_UP"
    while :; do sleep 0.1; done ;;
  blank) trap 'echo got-term >> "$out/args"; exit 0' TERM
    [ -z "$PP_FAKE_GAME_UP" ] || echo up > "$PP_FAKE_GAME_UP"
    while :; do sleep 0.1; done ;;
  stall) trap 'echo got-term >> "$out/args"; exit 0' TERM
    beat 1; [ -z "$PP_FAKE_GAME_UP" ] || echo up > "$PP_FAKE_GAME_UP"
    while :; do sleep 0.1; done ;;
  crash) beat 1; kill -SEGV $$ ;;
esac
"""
LAUNCH = "wait\nwaitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n"


def write_bytes(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as fh:
        fh.write(data)


def iso(disc_id):
    """A PSP disc image: the folders down to PSP_GAME/PARAM.SFO and that file alone."""
    def entry(name, lba, size):
        e = struct.pack("<BBI4xI4x14xB", 33 + len(name) + 1 - len(name) % 2, 0, lba, size, len(name)) + name
        return e + b"\0" * (len(e) % 2)
    sfo = struct.pack("<4sIIII", b"\0PSF", 0x101, 36, 44, 1) + struct.pack("<HHIII", 0, 0x204, 10, 16, 0)
    sfo += b"DISC_ID\0" + disc_id.encode().ljust(16, b"\0")
    sectors = {16: (b"\1CD001\1".ljust(156, b"\0") + entry(b"\0", 18, 2048)), 18: entry(b"PSP_GAME", 19, 2048),
               19: entry(b"PARAM.SFO", 20, len(sfo)), 20: sfo}
    return b"".join(sectors.get(i, b"").ljust(2048, b"\0") for i in range(21))


class Psp(Base):
    """The H700's host build with a PSP game, the stand-in program in its folder and the real launcher."""

    def setUp(self):
        super().setUp()
        self.psp = os.path.join(self.tmp, "ppsspp")
        os.makedirs(self.psp)
        exec_cache.install(os.path.join(self.psp, "PPSSPPSDL"), FAKE_PPSSPP)
        self.games_in("PSP", "Game.iso")
        self.rom = os.path.join(self.games, "Roms", "psp", "Game.iso")
        self.out = os.path.join(self.run_dir, "ppsspp")
        self.system = os.path.join(self.games, "Saves", "PSP", "SYSTEM")

    def env(self, extra=None):
        e = {"PP_PSP_DIR": self.psp, "PP_PSP_LAUNCHER": LAUNCHER, "PP_RETROARCH_CFG": H700_CFG}
        e.update(extra or {})
        return super().env(e)

    def settings(self, text):
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), text)

    def standalone(self):
        self.settings("psp_emulator=standalone\n")

    def retroarch(self):
        self.settings("psp_emulator=retroarch\n")

    def log(self):
        return read(os.path.join(self.games, "PaperPlane", "logs", "ppsspp.txt"))

    def ran(self):
        return os.path.exists(os.path.join(self.out, "args"))

    def args(self):
        return read(os.path.join(self.out, "args")).splitlines()

    def penv(self):
        return dict(line.split("=", 1) for line in read(os.path.join(self.out, "env")).splitlines() if "=" in line)

    def ra_env(self):
        return dict(line.split("=", 1) for line in read(os.path.join(self.run_dir, "ra-env")).splitlines() if "=" in line)

    def rows(self, stdout):
        m = re.search(r"host settings_rows (\S+)", stdout)
        self.assertTrue(m, stdout)
        general = m.group(1).split(",tab-appearance")[0].split(",")
        self.assertEqual(general[0], "tab-general")
        return general[1:]


class TestPspEmulatorRow(Psp):
    def page(self, stdout):
        """The rows of the Emulators page, as the host build logs them when Settings opens."""
        return re.search(r" host settings_rows \S*,page-emulators,(\S*)\n", stdout).group(1).split(",")

    def test_hidden_without_the_program(self):
        """An image without the program: PSP is not on the page, and a new card's PSP games (Standalone by default) run in RetroArch;
        the setting's word is kept for an image with it."""
        none = {"PP_PSP_DIR": os.path.join(self.tmp, "none")}
        r = self.go("wait\nwaitall\npress START\nquit\n", env=none)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotIn("emulator-psp", self.page(r.stdout))
        r = self.go(LAUNCH, env=none)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("game_launch system=PSP core=%s/ppsspp_libretro.so rom=%s" % (self.cores, self.rom), r.stdout)
        self.assertNotIn("host banner", r.stdout)
        self.assertFalse(self.ran())

    def test_after_game_switcher_standalone_first_and_kept(self):
        r = self.go("wait\nwaitall\npress START\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        rows = self.rows(r.stdout)
        self.assertEqual(rows[rows.index("game-switcher") + 1:rows.index("game-switcher") + 4], ["focus", "emulators", "diag-logs"])
        self.assertEqual(self.page(r.stdout), ["emulator-gba", "emulator-snes", "emulator-n64", "emulator-psp", "emulator-amiga", "emulator-nds"])
        downs = "press DOWN\n" * rows.index("emulators") + "press A\n" + "press UP\n" * 3
        r = self.go("wait\nwaitall\npress START\n" + downs + "snap psp-row\npress RIGHT\nwaitlog settings_saved\n"
                    "snap psp-row-retroarch\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.keep("psp-row", "psp-01-psp-emulator-standalone")
        self.keep("psp-row-retroarch", "psp-02-psp-emulator-retroarch")
        self.assertIn("psp_emulator=retroarch\n", read(os.path.join(self.games, "PaperPlane", "settings.txt")))
        # The next start reads it: the game runs in RetroArch.
        r = self.go(LAUNCH)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("game_launch system=PSP core=%s/ppsspp_libretro.so rom=%s" % (self.cores, self.rom), r.stdout)
        self.assertFalse(self.ran())


class TestPspLaunch(Psp):
    def test_standalone_by_default_and_for_a_settings_file_without_the_line(self):
        """A new card (no settings file): Standalone, and no line in the file until one is chosen. A
        settings file without a psp_emulator line: the same."""
        r = self.go(LAUNCH)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("game_launch system=PSP emulator=standalone rom=%s\n" % self.rom, r.stdout)
        self.assertFalse(os.path.exists(os.path.join(self.run_dir, "ra-args")))
        r = self.go("wait\nwaitall\npress VOLUP\nwaitlog settings_saved\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotIn("psp_emulator", read(os.path.join(self.games, "PaperPlane", "settings.txt")))
        self.settings("volume=10\nbrightness=5\nresume_game=on\ngame_switcher=on\nbutton_sounds=on\n")
        os.remove(os.path.join(self.out, "args"))
        r = self.go(LAUNCH)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("game_launch system=PSP emulator=standalone rom=%s\n" % self.rom, r.stdout)
        self.assertFalse(os.path.exists(os.path.join(self.run_dir, "ra-args")))
        r = self.go("wait\nwaitall\npress VOLUP\nwaitlog settings_saved\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotIn("psp_emulator", read(os.path.join(self.games, "PaperPlane", "settings.txt")))

    def test_standalone_runs_the_game_at_once_and_comes_back(self):
        """The launcher in its own group with the game: PPSSPP with the game, leaving it ends PPSSPP; the memory stick
        on GAMES; the game's environment without MALLOC_ARENA_MAX, with Recent games' save asked for; no
        RetroArch; a quit is no error."""
        self.standalone()
        r = self.go(LAUNCH, env={"MALLOC_ARENA_MAX": "1", "SDL_VIDEO_DISPLAY_PRIORITY": "DSI-1",
                                 "SDL_AUDIO_ALSA_DEFAULT_PLAYBACK_DEVICE": "hw:0"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("game_launch system=PSP emulator=standalone rom=%s\n" % self.rom, r.stdout)
        self.assertRegex(r.stdout, r"game_spawn since_key_ms=\d+\n")
        self.assertRegex(r.stdout, r"launch_fade kind=fade frames=\d+ label=\d why=\w+ ")  # as RetroArch's start
        self.assertRegex(r.stdout, r" game_exit rc=0 ")
        self.assertNotIn("host banner", r.stdout)
        self.assertFalse(os.path.exists(os.path.join(self.run_dir, "ra-args")))
        self.assertEqual(self.args(), ["--fullscreen", "--pause-menu-exit", "--memstick=%s/Saves" % self.games, self.rom])
        self.assertEqual(os.path.realpath(read(os.path.join(self.out, "cwd")).strip()), os.path.realpath(self.psp))
        env = self.penv()
        self.assertNotIn("MALLOC_ARENA_MAX", env)
        self.assertNotIn("PP_FADE_IN_MS", env)  # RetroArch's fade-in alone
        self.assertTrue(env["PP_SWITCHER_FRAME"].startswith(os.path.join(self.games, "PaperPlane", "recent") + "/"))
        self.assertIn("PP_SWITCHER_LABEL", env)
        self.assertNotIn("PP_RESUME_LOAD", env)
        self.assertNotIn("PP_FRESH_START", env)  # A: PPSSPP's own auto load as its setting says
        self.assertNotIn("SDL_KMSDRM_ROTATION", env)  # the H700: no turned panel
        self.assertNotIn("SDL_VIDEO_DISPLAY_PRIORITY", env)  # the panel: SDL's own display order
        self.assertNotIn("SDL_AUDIO_ALSA_DEFAULT_PLAYBACK_DEVICE", env)  # the device's sound: ALSA's default
        self.assertEqual((env["SDL_VIDEO_DRIVER"], env["SDL_AUDIO_DRIVER"]), ("kmsdrm", "alsa"))
        self.assertEqual(env["PP_PSP_BEAT"], os.path.join(self.run_dir, "ppsspp-beat"))
        self.assertEqual(env["TZ"], env["TZ"])  # the game's environment (main.c game_environment)
        # Its own process group (a stop reaches the launcher, PPSSPP and anything they started).
        self.assertNotEqual(read(os.path.join(self.out, "pgid")).strip(), str(os.getpgid(0)))
        log = self.log()
        self.assertIn("launcher start game=%s\n" % self.rom, log)
        self.assertIn("PPSSPP stand-in up\n", log)
        self.assertRegex(log, r"launcher end rc=0 why=exit frames=1\n")
        # The frame beat stays for the menu (whether the game showed a frame), until the next launch removes it.
        self.assertTrue(os.path.exists(os.path.join(self.run_dir, "ppsspp-beat")))

    def test_settings_written_once(self):
        self.standalone()
        r = self.go(LAUNCH)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        ini = read(os.path.join(self.system, "ppsspp.ini"))
        for line in ("FirstRun = False", "AskForExitConfirmationAfterSeconds = 0", "CPUCore = 1", "FastMemoryAccess = True",
                     "GraphicsBackend = 0 (OPENGL)", "InternalResolution = 1", "FrameSkip = 1", "AutoFrameSkip = True",
                     "SkipBufferEffects = False", "BloomHack = 3", "SkipGPUReadbackMode = 1", "TexScalingLevel = 1",
                     "TexDeposterize = False", "AnisotropyLevel = 0", "TextureFiltering = 1",
                     "RenderDuplicateFrames = False", "[Control]\nAllowMappingCombos = True",
                     "AutoLoadSaveState = 2", "UIScaleFactor = -3"):
            self.assertIn(line + "\n", ini)
        self.assertIn("launcher wrote ppsspp.ini", self.log())
        # What the player changes in PPSSPP stays: the file is never written again.
        write(os.path.join(self.system, "ppsspp.ini"), "[Graphics]\nInternalResolution = 2\n")
        write(os.path.join(self.system, "FailedGraphicsBackends.txt"), "OPENGL\n")
        r = self.go(LAUNCH)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(read(os.path.join(self.system, "ppsspp.ini")), "[Graphics]\nInternalResolution = 2\n")
        self.assertNotIn("launcher wrote", self.log())
        # A start cut off by a power-off leaves OpenGL listed as failed; the launcher clears it.
        self.assertFalse(os.path.exists(os.path.join(self.system, "FailedGraphicsBackends.txt")))
        self.assertTrue(os.path.exists(os.path.join(self.games, "PaperPlane", "logs", "ppsspp.1.txt")))
        # An empty file (a power cut before a new file's write-back leaves one on FAT) is written again.
        write(os.path.join(self.system, "ppsspp.ini"), "")
        r = self.go(LAUNCH)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("GraphicsBackend = 0 (OPENGL)\n", read(os.path.join(self.system, "ppsspp.ini")))
        self.assertIn("launcher wrote ppsspp.ini", self.log())

    def test_y_on_the_list_starts_the_game_fresh(self):
        """Y on a game in the list: PP_FRESH_START=1, PPSSPP's auto load skipped for that start (patch 0013)."""
        self.standalone()
        r = self.go("wait\nwaitall\npress A\nwait\npress Y\nwaitlog menu_back\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("game_launch system=PSP emulator=standalone rom=%s\n" % self.rom, r.stdout)
        self.assertEqual(self.penv().get("PP_FRESH_START"), "1")
        self.assertNotIn("PP_RESUME_LOAD", self.penv())

    def test_a_crash_is_an_error(self):
        self.standalone()
        r = self.go(LAUNCH, env={"FAKE_PSP_MODE": "crash"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertRegex(r.stdout, r" game_exit rc=139 ")
        self.assertIn("host banner The game stopped with an error (139). See PaperPlane/logs.", r.stdout)

    def test_game_switcher_off_a_quit_still_saves(self):
        """Off only hides Recent games: the quit still saves the exit state the list's A resumes."""
        self.settings("psp_emulator=standalone\ngame_switcher=off\n")
        r = self.go(LAUNCH)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("PP_SWITCHER_FRAME", self.penv())
        self.assertIn("switcher ok", read(os.path.join(self.out, "saves")))
        self.assertIn("game=" + self.rom, read(os.path.join(self.games, "PaperPlane", "recent", "recent.txt")))


class TestPspAchievements(Psp):
    """RetroAchievements in standalone PPSSPP (src/features/cheevos.h): its settings and token file from the account at
    each launch, its traffic always through pp-raproxy (a stand-in here), its fresh starts in Hardcore mode."""
    ACCOUNT = "user=Tester\ntoken=tok\nenabled=on\nmode=%s\n"
    PROXY = """#!/bin/sh
echo "$*" >>"$PP_RAPROXY_RUN/calls"
trap 'exit 0' TERM
i=0; while [ $i -lt 1500 ]; do sleep 0.02; i=$((i + 1)); done
"""

    def setUp(self):
        super().setUp()
        self.rrun = os.path.join(self.tmp, "ppraproxy")
        os.makedirs(self.rrun)
        exec_cache.install(os.path.join(self.tmp, "pp-raproxy"), self.PROXY)
        self.file = os.path.join(self.games, "PaperPlane", "accounts", "retroachievements.txt")
        self.ini = os.path.join(self.system, "ppsspp.ini")
        self.dat = os.path.join(self.system, "ppsspp_retroachievements.dat")
        write(os.path.join(self.tmp, "device.conf"), "PPWIFI_IFACE=wlan0\n")
        with socket.socket() as s:  # its own port: a game of another suite beside it may hold the menu's usual one
            s.bind(("127.0.0.1", 0))
            self.port = str(s.getsockname()[1])

    def play(self, script=LAUNCH):
        r = self.go(script, env={"PP_RAPROXY": os.path.join(self.tmp, "pp-raproxy"), "PP_RAPROXY_RUN": self.rrun,
                                 "PP_RAPROXY_PORT": self.port, "PP_PPWIFI_CONF": os.path.join(self.tmp, "device.conf")})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotIn("runtime error", r.stderr)
        return r.stdout

    def values(self):
        text = read(self.ini)
        self.assertEqual(text.count("[Achievements]"), 1)
        lines = text.split("[Achievements]\n")[1].split("\n[")[0].splitlines()
        pairs = ((line + " ").split(" = ", 1) for line in lines if " =" in line)
        return {k.replace("Achievements", ""): v.strip() for k, v in pairs}

    def test_nobody_logged_in_nothing_written(self):
        self.standalone()
        self.play()
        self.assertEqual(self.values(), {"ChallengePos": "-1"})  # the launcher's: challenge indicators off
        self.assertFalse(os.path.exists(self.dat))

    def test_the_first_game_offline_then_hardcore_then_logged_out(self):
        self.standalone()
        write(self.file, self.ACCOUNT % "offline")
        self.play()
        v = self.values()
        host = v.pop("Host")
        self.assertRegex(host, r"^http://127\.0\.0\.1:\d+$")
        self.assertEqual(v, {"ChallengePos": "-1", "Enable": "True", "UserName": "Tester", "ChallengeMode": "False",
                             "SaveStateInHardcoreMode": "False"})
        self.assertIn("GraphicsBackend = 0 (OPENGL)\n", read(self.ini))  # with the launcher's own settings
        self.assertEqual(read(self.dat), "tok")
        self.assertNotIn("PP_FRESH_START", self.penv())
        # the same again: not a byte written
        before = os.stat(self.ini).st_mtime_ns, os.stat(self.dat).st_mtime_ns
        self.play()
        self.assertEqual((os.stat(self.ini).st_mtime_ns, os.stat(self.dat).st_mtime_ns), before)
        # Hardcore mode: passed on as it is, and the exit save not resumed
        write(self.file, self.ACCOUNT % "hardcore")
        self.play()
        self.assertEqual(self.values()["ChallengeMode"], "True")
        self.assertEqual(self.penv().get("PP_FRESH_START"), "1")
        self.assertNotIn("PP_RESUME_LOAD", self.penv())
        self.assertEqual(read(os.path.join(self.rrun, "calls")).splitlines(), ["serve offline 3"] * 2 + ["serve pass 3"])
        # logged out by hand (the file gone): the next game clears what PPSSPP was given
        os.unlink(self.file)
        self.play()
        self.assertEqual((self.values()["Enable"], self.values()["UserName"]), ("False", ""))
        self.assertFalse(os.path.exists(self.dat))

    def test_a_login_made_inside_ppsspp_stays(self):
        """Nobody signed in through the menu, or RetroAchievements off there: PPSSPP's own login is not the menu's."""
        self.standalone()
        own = "[Achievements]\nAchievementsEnable = True\nAchievementsUserName = Own\nAchievementsHost = \n[CPU]\nCPUCore = 1\n"
        write(self.ini, own)
        write(self.dat, "own")
        self.play()
        self.assertEqual((read(self.ini), read(self.dat)), (own, "own"))
        write(self.file, (self.ACCOUNT % "plain").replace("enabled=on", "enabled=off"))
        self.play()
        self.assertEqual((read(self.ini), read(self.dat)), (own, "own"))

    def test_off_clears_it(self):
        self.standalone()
        write(self.file, self.ACCOUNT % "plain")
        self.play()
        self.assertEqual(self.values()["Enable"], "True")
        write(self.file, (self.ACCOUNT % "plain").replace("enabled=on", "enabled=off"))
        self.play()
        self.assertEqual(self.values()["Enable"], "False")
        self.assertFalse(os.path.exists(self.dat))


class TestPspSaves(Psp):
    """Saved and resumed as a RetroArch game (psp_sa.h): a quit saves into Recent games (the stand-in plays PaperPlane's
    ppsspp-standalone patch 0008), a Power hold saves the resume state, and a state resumes in the emulator that wrote
    it, whatever the setting; one that does not load starts the game fresh."""
    HOLD = "wait\nwaitall\npress A\nwait\npress A\ningame down POWER\nsleep 2000\nquit\n"
    OPEN = "waitall\nwait\npress F\nwaitswitcher\n"

    def setUp(self):
        super().setUp()
        self.frame = os.path.join(self.tmp, "frame.screen")
        write_bytes(self.frame, ppsc(16, 12, shown=(640, 363)))
        self.list = os.path.join(self.games, "PaperPlane", "recent", "recent.txt")
        self.auto = os.path.join(self.games, "Saves", "PSP", "PPSSPP_STATE", "Game.auto.ppst")
        self.marker = os.path.join(self.games, "PaperPlane", "resume", "resume.txt")
        self.state = os.path.join(self.games, "PaperPlane", "resume", "game.state")

    def entries(self):
        out = []
        for line in read(self.list).splitlines()[1:]:
            k, v = line.split("=", 1)
            if k == "game":
                out.append({})
            out[-1][k] = v
        return out

    def card(self, standalone, state=True):
        """recent.txt with the game, its state by the emulator named, and a frame."""
        st = self.auto if standalone else os.path.join(self.games, "States", "psp", "PPSSPP", "Game.state.auto")
        if state:
            write(st, "a state")
        write_bytes(os.path.join(self.games, "PaperPlane", "recent", "f.screen"), ppsc(16, 12))
        write(self.list, "version=1\ngame=%s\nsystem=PSP\nstate=%s\nframe=f.screen\n%splayed_at=1794571200\n"
              % (self.rom, st, "emulator=standalone\n" if standalone else ""))
        return st

    def test_a_quit_saves_into_recent_games(self):
        self.standalone()
        r = self.go(LAUNCH, env={"FAKE_PSP_FRAME": self.frame})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        frame = self.penv()["PP_SWITCHER_FRAME"]
        self.assertRegex(r.stdout, r"switcher_save result='ok bytes=14 raw=14 ms=1 .* screen=\d+ screen_from=gpu' rc=0")
        [e] = self.entries()
        self.assertEqual((e["game"], e["system"], e["state"], e["frame"], e["emulator"]),
                         (self.rom, "PSP", self.auto, os.path.basename(frame), "standalone"))
        self.assertEqual(read_bytes(frame), read_bytes(self.frame))
        self.assertFalse(os.path.exists(os.path.join(self.run_dir, "switcher-result")))

    def test_power_held_saves_the_resume_state_and_the_next_start_resumes_it_standalone(self):
        self.standalone()
        r = self.go(self.HOLD, env={"FAKE_PSP_MODE": "run", "FAKE_PSP_FRAME": self.frame})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("game_stop_poweroff reason=hold resume=1 label=0", r.stdout)
        self.assertIn("got-term", self.args())
        self.assertRegex(r.stdout, r"resume_save result='ok bytes=14 raw=14 ms=1 .*' rc=0 marker=1 stop_ms=\d+")
        self.assertLess(r.stdout.index("resume_save"), r.stdout.index("power_off reason=hold"))
        self.assertNotIn("host banner", r.stdout)
        k = dict(line.split("=", 1) for line in read(self.marker).splitlines())
        self.assertEqual((k["system"], k["rom"], k["core"], k["state"], k["why"]),
                         ("PSP", self.rom, os.path.join(self.psp, "PPSSPPSDL"), "game.state", "hold"))
        self.assertEqual(read(self.state), "a ppsspp state")
        self.assertEqual(read_bytes(os.path.join(self.games, "PaperPlane", "resume", "screen")), read_bytes(self.frame))
        # The next start, with the setting back at RetroArch: the state is standalone PPSSPP's, so it resumes there.
        self.settings("psp_emulator=retroarch\n")
        r = self.go("ingame sleep 300\nwaitall\nwait\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("resume_found system=PSP state=game.state state_size=14 why=hold", r.stdout)
        self.assertRegex(r.stdout, r"game_launch system=PSP emulator=standalone rom=%s resume=1 " % re.escape(self.rom))
        self.assertIn("load " + self.state, self.args())
        self.assertEqual(self.penv()["PP_RESUME_LOAD"], self.state)
        self.assertFalse(os.path.exists(os.path.join(self.run_dir, "ra-args")))
        self.assertIn("exit_state_resumed ok=1 system=PSP", r.stdout)
        self.assertFalse(os.path.exists(self.state))

    def test_a_newer_save_starts_the_game_from_its_start(self):
        """A save folder of the disc's id that changed after the exit (save_note.h), in both emulators: no state, and
        standalone PPSSPP does not load its newest numbered state either. Another game's saves change nothing."""
        write_bytes(self.rom, iso("ULUS10041"))
        saves = os.path.join(self.games, "Saves", "PSP", "SAVEDATA")
        mine, other = os.path.join(saves, "ULUS10041S0", "DATA.BIN"), os.path.join(saves, "ULES00001S0", "DATA.BIN")
        write(mine, "save one")
        write(other, "another game's")
        self.standalone()
        self.go(LAUNCH)
        self.assertEqual(self.entries()[0]["disc"], "ULUS10041")
        write(other, "another game's newer save")
        r = self.go(LAUNCH)
        self.assertIn("list_resume system=PSP emulator=standalone", r.stdout)
        self.assertEqual(self.penv()["PP_RESUME_LOAD"], self.auto)
        write(mine, "the newer save")
        r = self.go(LAUNCH)
        self.assertIn("exit_state_skipped system=PSP why=save_changed", r.stdout)
        self.assertNotIn("PP_RESUME_LOAD", self.penv())
        self.assertEqual(self.penv()["PP_FRESH_START"], "1")
        # RetroArch's state, and no note: the files' times.
        st = self.card(standalone=False)
        self.retroarch()
        now = os.stat(st).st_mtime
        os.utime(other, (now + 3600, now + 3600))
        self.go(LAUNCH)
        self.assertEqual(self.ra_env()["PP_RESUME_LOAD"], st)
        os.utime(mine, (now + 3600, now + 3600))
        r = self.go(LAUNCH)
        self.assertIn("exit_state_skipped system=PSP why=save_newer", r.stdout)
        self.assertNotIn("PP_RESUME_LOAD", self.ra_env())

    def test_without_the_program_a_standalone_resume_state_is_not_used(self):
        self.standalone()
        r = self.go(self.HOLD, env={"FAKE_PSP_MODE": "run"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        os.remove(os.path.join(self.psp, "PPSSPPSDL"))
        r = self.go("waitall\nwait\nquit\n")
        self.assertIn("resume_skipped why=core", r.stdout)
        self.assertNotIn("game_launch", r.stdout)

    def test_recent_games_a_resumes_in_the_emulator_that_wrote_the_state(self):
        st = self.card(standalone=True)
        self.retroarch()
        r = self.go(self.OPEN + "press A\nwaitlog menu_back\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("switcher_launch system=PSP resume=1", r.stdout)
        self.assertRegex(r.stdout, r"game_launch system=PSP emulator=standalone rom=\S+ switcher=1\n")
        self.assertEqual(self.penv()["PP_RESUME_LOAD"], st)
        self.assertFalse(os.path.exists(os.path.join(self.run_dir, "ra-args")))
        [e] = self.entries()  # saved again at its quit, still standalone PPSSPP's
        self.assertEqual((e["state"], e.get("emulator")), (self.auto, "standalone"))
        # A RetroArch state with the setting at Standalone: RetroArch.
        st = self.card(standalone=False)
        self.standalone()
        r = self.go(self.OPEN + "press A\nwaitlog menu_back\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertRegex(r.stdout, r"game_launch system=PSP core=\S+ppsspp_libretro.so rom=\S+ switcher=1\n")
        self.assertIn("PP_RESUME_LOAD=" + st, read(os.path.join(self.run_dir, "ra-env")))

    def test_recent_games_y_restarts_as_the_setting_says_and_x_removes(self):
        self.card(standalone=True)
        self.retroarch()
        r = self.go(self.OPEN + "press Y\nwaitlog menu_back\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("switcher_launch system=PSP resume=0 why=restart", r.stdout)
        self.assertRegex(r.stdout, r"game_launch system=PSP core=\S+ppsspp_libretro.so ")
        self.assertNotIn("PP_RESUME_LOAD", read(os.path.join(self.run_dir, "ra-env")))
        self.card(standalone=True)
        self.standalone()
        r = self.go(self.OPEN + "press Y\nwaitlog menu_back\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("game_launch system=PSP emulator=standalone", r.stdout)
        self.assertEqual(self.penv().get("PP_FRESH_START"), "1")
        self.card(standalone=True)
        r = self.go(self.OPEN + "press X\nwaitlog switcher_remove\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(self.entries(), [])
        self.assertTrue(os.path.exists(self.auto))  # the state stays: the user's

    def test_a_on_the_list_resumes_the_exit_save_as_recent_games_does(self):
        """A on the game in the PSP list, standalone, with its exit save: PP_RESUME_LOAD names it, as A on Recent games;
        Y starts it fresh; with RetroArch at the setting, the state Recent games names still resumes in the emulator
        that wrote it (as Recent games' A)."""
        write(self.auto, "a state")
        self.standalone()
        r = self.go(LAUNCH)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("list_resume system=PSP emulator=standalone", r.stdout)
        self.assertRegex(r.stdout, r"game_launch system=PSP emulator=standalone ")
        self.assertEqual(self.penv().get("PP_RESUME_LOAD"), self.auto)
        self.assertNotIn("PP_FRESH_START", self.penv())
        self.assertIn("load " + self.auto, self.args())
        r = self.go("wait\nwaitall\npress A\nwait\npress Y\nwaitlog menu_back\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotIn("list_resume", r.stdout)
        self.assertNotIn("PP_RESUME_LOAD", self.penv())
        self.assertEqual(self.penv().get("PP_FRESH_START"), "1")
        self.retroarch()
        r = self.go(LAUNCH)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("list_resume system=PSP emulator=standalone", r.stdout)
        self.assertRegex(r.stdout, r"game_launch system=PSP emulator=standalone ")
        self.assertEqual(self.penv().get("PP_RESUME_LOAD"), self.auto)

    def test_a_standalone_exit_save_not_in_recent_games_resumes_there(self):
        """Its entry taken off Recent games, and the setting at RetroArch, which has no exit save of the game."""
        write(self.auto, "a state")
        self.retroarch()
        r = self.go(LAUNCH)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("list_resume system=PSP emulator=standalone", r.stdout)
        self.assertEqual(self.penv().get("PP_RESUME_LOAD"), self.auto)

    def test_recent_games_a_without_a_state_leaves_it_to_ppsspp(self):
        """A on Recent games with no exit save there: PPSSPP's own start (its newest numbered state), as the list's A."""
        self.card(standalone=True, state=False)
        self.standalone()
        r = self.go(self.OPEN + "press A\nwaitlog menu_back\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("switcher_launch system=PSP resume=0 why=state_missing", r.stdout)
        self.assertRegex(r.stdout, r"game_launch system=PSP emulator=standalone ")
        self.assertNotIn("PP_RESUME_LOAD", self.penv())
        self.assertNotIn("PP_FRESH_START", self.penv())

    def test_a_on_the_list_without_an_exit_save_leaves_it_to_ppsspp(self):
        self.standalone()
        r = self.go(LAUNCH)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotIn("list_resume", r.stdout)
        self.assertNotIn("PP_RESUME_LOAD", self.penv())  # PPSSPP's own auto load: its newest numbered state
        self.assertNotIn("PP_FRESH_START", self.penv())

    def test_an_exit_save_that_does_not_load_from_the_list_starts_the_game_again(self):
        write(self.auto, "a state")
        self.standalone()
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nwaitlog list_resume_failed\nwaitlog menu_back\nquit\n",
                    env={"FAKE_PSP_LOAD": "fail"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertRegex(r.stdout, r" game_exit rc=75 ")
        self.assertNotIn("host banner", r.stdout)
        self.assertRegex(r.stdout, r"list_resume_failed system=PSP .*\n(.*\n)*.*game_launch system=PSP emulator=standalone")
        self.assertNotIn("PP_RESUME_LOAD", self.penv())  # the second start: from its beginning
        self.assertEqual(self.penv().get("PP_FRESH_START"), "1")

    def test_a_state_that_does_not_load_starts_the_game_fresh(self):
        self.card(standalone=True)
        self.retroarch()
        r = self.go(self.OPEN + "press A\nwaitlog switcher_load_failed\nwaitlog menu_back\nquit\n",
                    env={"FAKE_PSP_LOAD": "fail"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertRegex(r.stdout, r" game_exit rc=75 ")
        self.assertNotIn("host banner", r.stdout)
        # Fresh: no load, the setting's emulator (RetroArch).
        self.assertRegex(r.stdout, r"switcher_load_failed system=PSP .*\n(.*\n)*.*game_launch system=PSP core=")


class TestPspHotkeys(Psp):
    """Settings > Hotkeys and standalone PPSSPP's controls.ini (hotkeys.h): the menu makes the file with RetroArch's
    hotkeys (the hotkey button carried over), keeps the two in step both ways, and gives a device's right stick to
    PPSSPP's second stick."""
    CONTROLS = "[ControlMapping]\n"
    HOTKEYS_TAB = 2  # Settings' tabs: General, Appearance, Hotkeys

    def saved(self):
        return os.path.join(self.games, "PaperPlane", "retroarch.cfg")

    def controls(self):
        return read_bytes(os.path.join(self.system, "controls.ini")).decode()

    def test_the_first_standalone_game_makes_the_file_with_retroarchs_hotkeys(self):
        self.standalone()
        write(self.saved(), 'input_save_state_btn = "8"\n')  # Save state on Select
        r = self.go(LAUNCH.replace("quit\n", "waitlog hotkeys_sync from=ppsspp\nquit\n"))
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        c = self.controls()
        for line in ("Up = 10-19", "Circle = 10-189", "Cross = 10-190", "Square = 10-188", "Triangle = 10-191",
                     "L = 10-193", "R = 10-192", "An.Up = 10-4003", "Exit App = 10-4:10-197", "Pause = 10-4:10-191",
                     "Save State = 10-4:10-196", "Load State = 10-4:10-4036", "Fast-forward = 10-4:10-192",
                     "SpeedToggle = 10-4:10-193", "Previous Slot = 10-4:10-21", "Next Slot = 10-4:10-22"):
            self.assertIn(line + "\n", c)
        self.assertNotIn("RightAn", c)  # no right stick here
        self.assertLess(r.stdout.index("hotkeys_sync from=retroarch"), r.stdout.index(" game_exit "))
        # PPSSPP's own save of the file (the mark, Screenshot's empty line left out) takes nothing back.
        self.assertTrue(c.startswith("\ufeff[ControlMapping]\n"), c[:40])
        self.assertIn("hotkeys_sync from=ppsspp changed=0 wrote=0 ok=1\n", r.stdout)
        self.assertEqual(read(self.saved()), 'input_save_state_btn = "8"\n')

    def test_a_right_stick_is_ppssps_second_stick(self):
        self.standalone()
        r = self.go(LAUNCH, env={"PP_FAKE_STICKS": "-1800,1800,-1800,1800,-1800,1800,-1800,1800"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        c = self.controls()
        for line in ("RightAn.Up = 10-4029", "RightAn.Down = 10-4028", "RightAn.Left = 10-4023", "RightAn.Right = 10-4022"):
            self.assertIn(line + "\n", c)

    def test_a_one_stick_device_gives_ppsspp_one_stick(self):
        """A device with one stick (fact PP_CAP_STICKS 1, the RG40XX V's) whose joypad also reports a right stick's
        axes: PPSSPP gets no second stick."""
        self.standalone()
        facts = os.path.join(self.tmp, "paperplane-device")
        with open(facts, "w") as fh:
            fh.write("PP_CAP_STICKS='1'\n")
        r = self.go(LAUNCH, env={"PP_FAKE_STICKS": "-1800,1800,-1800,1800,-1800,1800,-1800,1800",
                                 "PP_DEVICE_FACTS": facts})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotIn("RightAn", self.controls())

    def test_a_change_in_ppsspp_reaches_retroarch(self):
        self.standalone()
        r = self.go(LAUNCH.replace("quit\n", "waitlog hotkeys_sync from=ppsspp\nquit\n"),
                    env={"FAKE_PSP_CONTROLS": "Load State = 10-4:10-188"})  # Menu+Y
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        # Y on the H700 (2) was Show FPS's: it takes Load state's old R2 (7), as on the Hotkeys tab.
        self.assertIn("hotkeys_sync from=ppsspp changed=%d wrote=0 ok=1\n" % (1 << 4 | 1 << 7), r.stdout)
        self.assertEqual(read(self.saved()), 'input_load_state_btn = "2"\ninput_fps_toggle_btn = "7"\n')
        self.assertIn("Load State = 10-4:10-188\n", self.controls())

    def test_a_button_another_hotkey_has_swaps_the_two(self):
        """PPSSPP's own mapping gives Fast-forward Menu+L1, SpeedToggle's (tests/ppsspp_controls/combo-mapped.ini):
        the two swap as on the Hotkeys tab, in RetroArch's settings and in PPSSPP's file, so no button has two
        hotkeys."""
        self.standalone()
        card = os.path.join(HERE, "ppsspp_controls", "combo-mapped.ini")
        r = self.go(LAUNCH.replace("quit\n", "waitlog hotkeys_sync from=ppsspp\nquit\n"),
                    env={"FAKE_PSP_CONTROLS_FILE": card})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("hotkeys_sync from=ppsspp changed=%d wrote=1 ok=1\n" % (1 << 1 | 1 << 2), r.stdout)
        # L1 and R1 on the H700: 4 and 5.
        self.assertEqual(read(self.saved()), 'input_hold_fast_forward_btn = "4"\ninput_toggle_fast_forward_btn = "5"\n')
        c = self.controls()
        self.assertEqual(c.count("Fast-forward = 10-4:10-193\n"), 1)
        self.assertEqual(c.count("SpeedToggle = 10-4:10-192\n"), 1)
        self.assertNotIn("SpeedToggle = 10-4:10-193", c)
        r = self.go(LAUNCH.replace("quit\n", "waitlog hotkeys_sync from=ppsspp\nquit\n"))
        self.assertIn("hotkeys_sync from=ppsspp changed=0 wrote=0 ok=1\n", r.stdout)

    def test_ppssps_save_of_the_file_takes_nothing_back(self):
        """PPSSPP writes the whole file at every end (a byte order mark first, empty lines left out), changed or not:
        game after game, nothing of it reaches RetroArch's settings, and the Hotkeys tab reads it."""
        self.standalone()
        for _ in range(2):
            r = self.go(LAUNCH.replace("quit\n", "waitlog hotkeys_sync from=ppsspp\nquit\n"))
            self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
            self.assertIn("hotkeys_sync from=ppsspp changed=0 wrote=0 ok=1\n", r.stdout)
            self.assertTrue(self.controls().startswith("\ufeff[ControlMapping]\n"))
        self.assertFalse(os.path.exists(self.saved()))
        r = self.go("waitall\nwaitlog hotkeys_sync\nquit\n")  # the start's sync, RetroArch's into the file
        self.assertIn("hotkeys_sync from=retroarch changed=0 wrote=0 ok=1\n", r.stdout)
        self.assertEqual(self.controls().count("[ControlMapping]"), 1)

    def test_a_file_ppsspp_reads_no_controls_from_is_not_taken(self):
        """A file without a [ControlMapping] that has a setting (PPSSPP would take its own defaults) says nothing of the
        hotkeys: RetroArch's stay, and the file gets them, its other lines kept."""
        self.standalone()
        other = os.path.join(self.tmp, "other.ini")
        write_bytes(other, b"\xef\xbb\xbf[Other]\r\nx = 1\r\n[ControlMapping]\r\n")
        r = self.go(LAUNCH.replace("quit\n", "waitlog hotkeys_sync from=ppsspp\nquit\n"),
                    env={"FAKE_PSP_CONTROLS_FILE": other})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("hotkeys_sync from=ppsspp changed=0 wrote=1 ok=1 skip=unreadable\n", r.stdout)
        self.assertFalse(os.path.exists(self.saved()))
        c = self.controls()
        self.assertTrue(c.startswith("\ufeff[Other]\r\nx = 1\r\n[ControlMapping]\nUp = 10-19\n"), c[:60])
        self.assertIn("Exit App = 10-4:10-197\n", c)
        self.assertEqual(c.count("[ControlMapping]"), 1)

    def test_reset_to_defaults_puts_the_defaults_into_both(self):
        """A hotkey changed in RetroArch's settings reaches PPSSPP's file at the start; Settings > Hotkeys > Reset to
        defaults puts the defaults into both, and the next standalone game takes nothing back."""
        self.standalone()
        r = self.go(LAUNCH.replace("quit\n", "waitlog hotkeys_sync from=ppsspp\nquit\n"))  # the file made
        self.assertIn("hotkeys_sync from=ppsspp changed=0 wrote=0 ok=1\n", r.stdout)
        write(self.saved(), 'input_save_state_btn = "8"\n')  # Save state on Select
        r = self.go("waitall\nwaitlog hotkeys_sync\nquit\n")
        self.assertIn("hotkeys_sync from=retroarch changed=%d wrote=1 ok=1\n" % (1 << 3), r.stdout)  # Save state's bit
        self.assertIn("Save State = 10-4:10-196\n", self.controls())
        # Settings, the tabs to Hotkeys, its last row (Reset to defaults), A, A.
        r = self.go("waitall\npress START\n" + "press R1\n" * self.HOTKEYS_TAB +
                    "waitlog settings_tab Hotkeys\npress UP\npress A\npress A\nwaitlog hotkeys_ppsspp\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("hotkeys_saved changed=%d " % (1 << 3), r.stdout)
        self.assertIn("hotkeys_ppsspp changed=8190 wrote=1\n", r.stdout)  # every action into PPSSPP's file
        self.assertEqual(read(self.saved()), "")
        c = self.controls()
        self.assertEqual(c.count("[ControlMapping]"), 1)
        for line in ("Exit App = 10-4:10-197", "Pause = 10-4:10-191", "Save State = 10-4:10-4034",
                     "Load State = 10-4:10-4036", "Fast-forward = 10-4:10-192", "SpeedToggle = 10-4:10-193",
                     "Previous Slot = 10-4:10-21", "Next Slot = 10-4:10-22", "Up = 10-19"):
            self.assertEqual(c.count(line + "\n"), 1, line)
        r = self.go(LAUNCH.replace("quit\n", "waitlog hotkeys_sync from=ppsspp\nquit\n"))
        self.assertIn("hotkeys_sync from=ppsspp changed=0 wrote=0 ok=1\n", r.stdout)
        self.assertEqual(read(self.saved()), "")

    def test_a_file_from_before_takes_retroarchs_hotkeys_at_the_start(self):
        """An earlier image's file (the launcher's, without the slots, the toggle and the screenshot; PPSSPP has
        written every name since, empty ones too): the start gives it RetroArch's, so the game's end takes nothing
        stale back into RetroArch's settings."""
        self.standalone()
        write(os.path.join(self.system, "controls.ini"),
              "[ControlMapping]\nUp = 10-19\nCircle = 10-189\nExit App = 10-4:10-197\nPause = 10-4:10-191\n"
              "Save State = 10-4:10-4034\nLoad State = 10-4:10-4036\nFast-forward = 10-4:10-192\nSpeedToggle = \n"
              "Previous Slot = \nNext Slot = \nScreenshot = \nRightAn.Up = \n")
        r = self.go("waitall\nwaitlog hotkeys_sync\n" + LAUNCH.replace("quit\n", "waitlog hotkeys_sync from=ppsspp\nquit\n"))
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("hotkeys_sync from=retroarch changed=%d wrote=1 ok=1" % (1 << 2 | 1 << 5 | 1 << 6),
                      r.stdout)
        self.assertIn("hotkeys_sync from=ppsspp changed=0 ", r.stdout)
        c = self.controls()
        self.assertIn("SpeedToggle = 10-4:10-193\n", c)
        self.assertIn("Previous Slot = 10-4:10-21\n", c)
        self.assertIn("Up = 10-19\nCircle = 10-189\n", c)  # the rest as it was
        self.assertFalse(os.path.exists(self.saved()))  # RetroArch's settings untouched

    def test_a_retroarch_change_reaches_ppsspp(self):
        self.standalone()
        r = self.go(LAUNCH)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("Pause = 10-4:10-191\n", self.controls())
        # RetroArch's own menu saved a new one; the next RetroArch game is followed by the sync.
        write(self.saved(), 'input_menu_toggle_btn = "8"\n')
        self.settings("psp_emulator=retroarch\n")
        r = self.go(LAUNCH.replace("quit\n", "waitlog hotkeys_sync\nquit\n"))
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("hotkeys_sync from=retroarch changed=%d wrote=1 ok=1" % (1 << 9), r.stdout)
        self.assertIn("Pause = 10-4:10-196\n", self.controls())


class TestPspWatchdog(Psp):
    def test_no_first_frame(self):
        """No frame within PP_PSP_FIRST_FRAME_S: SIGTERM, and SIGKILL 3 s later when that is not enough; the menu shows
        the error."""
        self.standalone()
        r = self.go(LAUNCH, env={"FAKE_PSP_MODE": "noframe", "PP_PSP_FIRST_FRAME_S": "2"}, timeout=90)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        log = self.log()
        self.assertRegex(log, r"launcher watchdog why=no_first_frame awake_s=2 frames=\n")
        self.assertIn("launcher watchdog killed=1\n", log)
        self.assertIn("launcher end rc=124 why=watchdog_no_first_frame", log)
        self.assertIn("ignored-term", self.args())
        self.assertRegex(r.stdout, r" game_exit rc=124 ")
        self.assertIn("host banner The game stopped with an error (124). See PaperPlane/logs.", r.stdout)

    def test_frames_stopped(self):
        self.standalone()
        r = self.go(LAUNCH, env={"FAKE_PSP_MODE": "stall", "PP_PSP_STALL_S": "2"}, timeout=90)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        log = self.log()
        # The watchdog counts its own looks, one a second: the first frame at the first look after the stand-in's beat
        # (later when its start is slow), the stop PP_PSP_STALL_S looks after it.
        first = int(re.search(r"launcher first_frame awake_s=(\d+)\n", log).group(1))
        self.assertIn(f"launcher watchdog why=frames_stopped awake_s={first + 2} frames=1\n", log)
        self.assertNotIn("killed=1", log)
        self.assertIn("got-term", self.args())
        self.assertIn("launcher end rc=124 why=watchdog_frames_stopped frames=1\n", log)
        self.assertRegex(r.stdout, r" game_exit rc=124 ")


class TestPspBluetooth(Psp):
    def test_the_sound_on_the_headphones(self):
        """While Bluetooth headphones play (main.c sound_route): SDL's default ALSA device is pp_bt, RetroArch's
        audio_device then."""
        self.standalone()
        env = test_h700.bt_stand_in(self.tmp)
        test_h700.bt_headphones_playing(self, env)
        r = self.go("wait\nwaitall\nwaitlog bt_sound to=bluetooth\n" + LAUNCH.replace("wait\nwaitall\n", "", 1), env=env)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("game_launch system=PSP emulator=standalone rom=%s\n" % self.rom, r.stdout)
        self.assertEqual(self.penv()["SDL_AUDIO_ALSA_DEFAULT_PLAYBACK_DEVICE"], "pp_bt")


class TestPspTv(test_h700.TestHdmi):
    """Standalone PPSSPP on the TV as on the panel (psp_sa.h): SDL takes the TV's connector first and, while the TV plays
    the sound, the TV's PCM; a TV plugged in or out saves the game and starts it again from that state on the new output
    behind the Resuming screen, in standalone PPSSPP as it ran, whatever the setting, as a RetroArch game; a Recent games
    entry it saved resumes in it on the TV too."""

    def setUp(self):
        super().setUp()
        self.psp = os.path.join(self.tmp, "ppsspp")
        os.makedirs(self.psp)
        exec_cache.install(os.path.join(self.psp, "PPSSPPSDL"), FAKE_PPSSPP)
        self.games_in("PSP", "Game.iso")
        self.rom = os.path.join(self.games, "Roms", "psp", "Game.iso")
        self.settings("psp_emulator=standalone\n")

    def settings(self, text):
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), text)

    def env(self, extra=None):
        e = {"PP_PSP_DIR": self.psp, "PP_PSP_LAUNCHER": LAUNCHER}
        e.update(extra or {})
        return super().env(e)

    def args(self):
        """The last run's arguments (and its load line)."""
        return read(os.path.join(self.run_dir, "ppsspp", "args")).splitlines()

    def penv(self):
        """The last run's environment."""
        return dict(line.split("=", 1) for line in read(os.path.join(self.run_dir, "ppsspp", "env")).splitlines()
                    if "=" in line)

    def state(self):
        return os.path.join(self.games, "PaperPlane", "resume", "game.state")

    def recent_standalone(self):
        st = os.path.join(self.games, "Saves", "PSP", "PPSSPP_STATE", "Game.auto.ppst")
        write(st, "a state")
        write(os.path.join(self.games, "PaperPlane", "recent", "recent.txt"),
              "version=1\ngame=%s\nsystem=PSP\nstate=%s\nframe=none\nemulator=standalone\nplayed_at=1794571200\n"
              % (self.rom, st))
        return st

    def test_on_the_tv_its_connector_and_its_sound(self):
        self.cable(True)
        out = self.hgo("wait\nwaitall\nwaitlog hdmi_sound to=tv\npress A\nwait\npress A\nwaitlog menu_back\nquit\n",
                       env=self.sound_rig())
        self.assertIn("game_launch system=PSP emulator=standalone rom=%s\n" % self.rom, out)
        env = self.penv()
        self.assertEqual(env["SDL_VIDEO_DISPLAY_PRIORITY"], "HDMI-A-1")
        self.assertEqual(env["SDL_AUDIO_ALSA_DEFAULT_PLAYBACK_DEVICE"], "pp_hdmi")  # RetroArch's audio_device there
        self.assertFalse(os.path.exists(os.path.join(self.run_dir, "ra-args")))
        self.assertNotIn("host banner", out)

    def test_on_the_tv_with_no_sound_card_there_the_devices_sound(self):
        self.cable(True)
        out = self.hgo(self.UP_TV + "press A\nwait\npress A\nwaitlog menu_back\nquit\n")
        self.assertIn("game_launch system=PSP emulator=standalone", out)
        env = self.penv()
        self.assertEqual(env["SDL_VIDEO_DISPLAY_PRIORITY"], "HDMI-A-1")
        self.assertNotIn("SDL_AUDIO_ALSA_DEFAULT_PLAYBACK_DEVICE", env)

    def test_on_the_tv_a_standalone_state_resumes_in_standalone(self):
        st = self.recent_standalone()
        self.settings("psp_emulator=retroarch\n")
        self.cable(True)
        out = self.hgo(self.UP_TV + "press F\nwaitswitcher\npress A\nwaitlog menu_back\nquit\n")
        self.assertIn("switcher_launch system=PSP resume=1", out)
        self.assertRegex(out, r"game_launch system=PSP emulator=standalone rom=\S+ switcher=1\n")
        self.assertEqual(self.penv()["PP_RESUME_LOAD"], st)
        self.assertEqual(self.penv()["SDL_VIDEO_DISPLAY_PRIORITY"], "HDMI-A-1")
        self.assertFalse(os.path.exists(os.path.join(self.run_dir, "ra-args")))

    def switched(self, out, to):
        """A game stopped for the output: saved, then started again from that state on the new output in standalone
        PPSSPP; the state gone after that game."""
        ev = [l.split()[0] for l in test_h700.events_of(out, "game_launch", "game_stop_switch", "game_exit", "switch_save",
                                                         "hdmi_switch", "game_relaunch")]
        self.assertIn("game_stop_switch to=%s resume=1" % to, out)
        self.assertRegex(out, r"switch_save result='ok bytes=14 raw=14 [^']*' rc=0 state=1 started=1\n")
        self.assertIn("game_relaunch system=PSP to=%s\n" % to, out)
        self.assertRegex(out, r"game_launch system=PSP emulator=standalone rom=%s switch=1 output=%s\n"
                         % (re.escape(self.rom), to))
        self.assertIn("load " + self.state(), self.args())
        self.assertEqual(self.penv()["PP_RESUME_LOAD"], self.state())
        self.assertFalse(os.path.exists(self.state()))
        self.assertFalse(os.path.exists(os.path.join(self.run_dir, "ra-args")))
        self.assertNotIn("host banner", out)
        self.assertNotIn("power_off", out)
        return ev

    def test_a_plug_saves_it_and_it_goes_on_on_the_tv(self):
        out = self.hgo(self.UP + "press A\nwait\npress A\ningame hdmi 1\nwaitlog game_relaunch\nwaitlog menu_back\nquit\n",
                       env={"FAKE_PSP_MODE": "run,quit"})
        ev = self.switched(out, "tv")
        self.assertEqual(ev, ["game_launch", "game_stop_switch", "game_exit", "switch_save", "hdmi_switch",
                              "game_relaunch", "game_launch", "game_exit"], out)
        self.assertRegex(out, r"hdmi_switch to=tv mode=1280x720@60\.000 .* why=probe ")
        self.assertEqual(self.penv()["SDL_VIDEO_DISPLAY_PRIORITY"], "HDMI-A-1")

    def test_an_unplug_saves_it_and_it_goes_on_on_the_panel(self):
        self.cable(True)
        out = self.hgo(self.UP_TV + "press A\nwait\npress A\ningame hdmi 0\nwaitlog game_relaunch\nwaitlog menu_back\nquit\n",
                       env={"FAKE_PSP_MODE": "run,quit"})
        ev = self.switched(out, "panel")
        self.assertEqual(ev, ["hdmi_switch", "game_launch", "game_stop_switch", "game_exit", "switch_save", "hdmi_switch",
                              "game_relaunch", "game_launch", "game_exit"], out)
        self.assertNotIn("SDL_VIDEO_DISPLAY_PRIORITY", self.penv())

    def test_a_plug_before_its_first_frame_starts_it_again_in_standalone(self):
        """Nothing saved and no frame shown (stopped while it started): the game from its start on the TV, still in
        standalone PPSSPP, here a Recent games entry's state resumed there with the setting at RetroArch."""
        self.recent_standalone()
        self.settings("psp_emulator=retroarch\n")
        out = self.hgo(self.UP + "press F\nwaitswitcher\npress A\ningame hdmi 1\nwaitlog game_relaunch\nwaitlog menu_back\nquit\n",
                       env={"FAKE_PSP_MODE": "blank,quit"})
        self.assertIn("game_stop_switch to=tv resume=1", out)
        self.assertIn("switch_save result='missing' rc=0 state=0 started=0\n", out)
        self.assertIn("game_relaunch system=PSP to=tv fresh=1\n", out)
        self.assertRegex(out, r"game_launch system=PSP emulator=standalone rom=\S+ switch=1 fresh=1 output=tv\n")
        self.assertNotIn("PP_RESUME_LOAD", self.penv())
        self.assertFalse(os.path.exists(os.path.join(self.run_dir, "ra-args")))
        self.assertNotIn("host banner", out)

    def test_a_resume_boot_moves_to_the_tv_in_standalone(self):
        """A Power hold in a standalone game, a TV in at the next start: the game resumes on the panel as before, then
        the watch's first probe finds the TV and the game goes on there from a new state, in standalone PPSSPP."""
        out = self.hgo(self.UP + "press A\nwait\npress A\ningame down POWER\nsleep 2000\nquit\n",
                       env={"FAKE_PSP_MODE": "run"})
        self.assertIn("power_off reason=hold", out)
        self.assertTrue(os.path.exists(self.state()))
        self.settings("psp_emulator=retroarch\n")
        self.cable(True)
        out = self.hgo("waitlog game_relaunch\nwaitlog menu_back\nquit\n", env={"FAKE_PSP_MODE": "run,run,quit"})
        self.assertRegex(out, r"game_launch system=PSP emulator=standalone rom=\S+ resume=1 screen=\S+\n")
        self.assertRegex(out, r"hdmi_first_probe in_game=1 after_launch_ms=\d+\n")
        self.assertIn("game_stop_switch to=tv resume=1", out)
        self.assertIn("game_relaunch system=PSP to=tv\n", out)
        self.assertRegex(out, r"game_launch system=PSP emulator=standalone rom=\S+ switch=1 output=tv\n")
        self.assertIn("load " + self.state(), self.args())
        self.assertEqual(self.penv()["SDL_VIDEO_DISPLAY_PRIORITY"], "HDMI-A-1")
        self.assertFalse(os.path.exists(self.state()))
        self.assertFalse(os.path.exists(os.path.join(self.games, "PaperPlane", "resume", "resume.txt")))


# TestHdmi's own tests run in test_h700.py, not again here.
for _name in [n for n in dir(test_h700.TestHdmi) if n.startswith("test_")]:
    if not hasattr(TestPspTv, _name) or getattr(TestPspTv, _name) is getattr(test_h700.TestHdmi, _name):
        setattr(TestPspTv, _name, None)


@unittest.skipUnless(os.path.exists(RK3326_BIN), "no rk3326 host build (make host)")
class TestPspRk3326(Psp):
    """The RK3326's build: the V4's panel is mounted upside down, so SDL turns PPSSPP's picture (PaperPlane's SDL3
    patch 0002); the R36S's (pp_rotate=0) is the right way up."""

    def go(self, script, env=None, timeout=60):
        path = os.path.join(self.run_dir, "script.txt")
        write(path, script)
        return run_menu([RK3326_BIN], timeout, env=self.env(dict(env or {}, PP_SCRIPT=path)), cwd=self.run_dir)

    def test_the_turn_unless_pp_rotate_0(self):
        self.standalone()
        r = self.go(LAUNCH)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(self.penv().get("SDL_KMSDRM_ROTATION"), "180")
        r = self.go(LAUNCH, env={"pp_rotate": "0", "SDL_KMSDRM_ROTATION": "180"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotIn("SDL_KMSDRM_ROTATION", self.penv())


if __name__ == "__main__":
    unittest.main(verbosity=1)
