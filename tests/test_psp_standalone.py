#!/usr/bin/env python3
"""Standalone PPSSPP (src/features/psp_sa.h) on the host builds: Settings > PSP emulator (shown only with the program,
after "Game switcher", RetroArch by default, kept in settings.txt), a PSP game's launch with each value (RetroArch with
PPSSPP's core, or the launcher frontend/shared/overlay/frontend/paperplane/run-ppsspp.sh with a stand-in PPSSPPSDL),
what the launcher writes once and passes on, the quit, the menu's stops (Power held, a TV plugged in) and the launcher's
watchdog; RetroArch on the TV; on the RK3326's build the panel's turn for SDL unless pp_rotate=0.

  make host PLATFORM=h700 && make host
  python3 -I tests/test_psp_standalone.py
GPL-2.0-only, see LICENSE."""
import os
import re
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
sys.dont_write_bytecode = True
import exec_cache  # noqa: E402  stand-ins written once and linked (macOS's first-exec check)
import test_h700  # noqa: E402
from test_h700 import Base, read, write  # noqa: E402
from test_menu import run_menu  # noqa: E402

LAUNCHER = os.path.join(ROOT, "frontend", "shared", "overlay", "frontend", "paperplane", "run-ppsspp.sh")
RK3326_BIN = os.environ.get("PP_MENU_BIN_RK3326", os.path.join(ROOT, "out", "host", "pp-menu-host"))
# A stand-in PPSSPPSDL: records what it got, is up for the script's "ingame" lines, then acts on FAKE_PSP_MODE:
#   quit     a frame, then ends by itself with 0 (Menu+Start, or the game left from PPSSPP's menu)
#   run      frames until SIGTERM, then ends with 0 (SDL's quit event)
#   noframe  no frame at all, and SIGTERM ignored (a PPSSPP stuck before its first frame)
#   stall    one frame, then none; SIGTERM ends it
#   crash    a frame, then SIGSEGV
FAKE_PPSSPP = r"""#!/bin/sh
out="$PAPERPLANE_RUN/ppsspp"
mkdir -p "$out"
printf '%s\n' "$@" > "$out/args"
env > "$out/env"
pwd > "$out/cwd"
echo "$$" > "$out/pid"
ps -o pgid= -p $$ | tr -d ' ' > "$out/pgid"
echo "PPSSPP stand-in up"
beat() { printf '%10u\n' "$1" > "$PP_PSP_BEAT"; }
case "${FAKE_PSP_MODE:-quit}" in
  quit) beat 1; [ -z "$PP_FAKE_GAME_UP" ] || echo up > "$PP_FAKE_GAME_UP"; sleep 0.3; exit 0 ;;
  run) trap 'echo got-term >> "$out/args"; exit 0' TERM
    [ -z "$PP_FAKE_GAME_UP" ] || echo up > "$PP_FAKE_GAME_UP"
    i=0; while :; do i=$((i + 1)); beat $i; sleep 0.1; done ;;
  noframe) trap 'echo ignored-term >> "$out/args"' TERM
    [ -z "$PP_FAKE_GAME_UP" ] || echo up > "$PP_FAKE_GAME_UP"
    while :; do sleep 0.1; done ;;
  stall) trap 'echo got-term >> "$out/args"; exit 0' TERM
    beat 1; [ -z "$PP_FAKE_GAME_UP" ] || echo up > "$PP_FAKE_GAME_UP"
    while :; do sleep 0.1; done ;;
  crash) beat 1; kill -SEGV $$ ;;
esac
"""
LAUNCH = "wait\nwaitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n"


class Psp(Base):
    """The H700's host build with a PSP game, the stand-in program in its folder and the real launcher."""

    def setUp(self):
        super().setUp()
        self.psp = os.path.join(self.tmp, "ppsspp")
        os.makedirs(self.psp)
        exec_cache.install(os.path.join(self.psp, "PPSSPPSDL"), FAKE_PPSSPP)
        self.games_in("PSP", "Game.iso")
        self.rom = os.path.join(self.games, "Roms", "PSP", "Game.iso")
        self.out = os.path.join(self.run_dir, "ppsspp")
        self.system = os.path.join(self.games, "Saves", "PSP", "SYSTEM")

    def env(self, extra=None):
        e = {"PP_PSP_DIR": self.psp, "PP_PSP_LAUNCHER": LAUNCHER}
        e.update(extra or {})
        return super().env(e)

    def settings(self, text):
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), text)

    def standalone(self):
        self.settings("psp_emulator=standalone\n")

    def log(self):
        return read(os.path.join(self.games, "PaperPlane", "logs", "ppsspp.txt"))

    def ran(self):
        return os.path.exists(os.path.join(self.out, "args"))

    def args(self):
        return read(os.path.join(self.out, "args")).splitlines()

    def penv(self):
        return dict(line.split("=", 1) for line in read(os.path.join(self.out, "env")).splitlines() if "=" in line)

    def rows(self, stdout):
        m = re.search(r"host settings_rows (\S+)", stdout)
        self.assertTrue(m, stdout)
        general = m.group(1).split(",tab-appearance")[0].split(",")
        self.assertEqual(general[0], "tab-general")
        return general[1:]


class TestPspEmulatorRow(Psp):
    def test_hidden_without_the_program(self):
        r = self.go("wait\nwaitall\npress START\nquit\n", env={"PP_PSP_DIR": os.path.join(self.tmp, "none")})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotIn("psp-emulator", self.rows(r.stdout))

    def test_after_game_switcher_retroarch_first_and_kept(self):
        r = self.go("wait\nwaitall\npress START\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        rows = self.rows(r.stdout)
        self.assertEqual(rows[rows.index("game-switcher") + 1:rows.index("game-switcher") + 3], ["psp-emulator", "clock"])
        downs = "press DOWN\n" * rows.index("psp-emulator")
        r = self.go("wait\nwaitall\npress START\n" + downs + "snap psp-row\npress RIGHT\nwaitlog settings_saved\n"
                    "snap psp-row-standalone\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.keep("psp-row", "psp-01-psp-emulator-retroarch")
        self.keep("psp-row-standalone", "psp-02-psp-emulator-standalone")
        self.assertIn("psp_emulator=standalone\n", read(os.path.join(self.games, "PaperPlane", "settings.txt")))
        # The next start reads it: the game runs standalone.
        r = self.go(LAUNCH)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("game_launch system=PSP emulator=standalone rom=%s\n" % self.rom, r.stdout)


class TestPspLaunch(Psp):
    def test_retroarch_by_default(self):
        r = self.go(LAUNCH)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("game_launch system=PSP core=%s/ppsspp_libretro.so rom=%s" % (self.cores, self.rom), r.stdout)
        self.assertTrue(os.path.exists(os.path.join(self.run_dir, "ra-args")))
        self.assertFalse(self.ran())

    def test_standalone_runs_the_game_at_once_and_comes_back(self):
        """The launcher in its own group with the game: PPSSPP with the game, leaving it ends PPSSPP; the memory stick
        on GAMES; the game's environment without MALLOC_ARENA_MAX; no RetroArch, no game switcher save, no Recent
        games entry; the GPU at its top clock as for the core; a quit is no error."""
        self.standalone()
        r = self.go(LAUNCH, env={"MALLOC_ARENA_MAX": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("game_launch system=PSP emulator=standalone rom=%s\n" % self.rom, r.stdout)
        self.assertRegex(r.stdout, r" game_exit rc=0 ")
        self.assertNotIn("host banner", r.stdout)
        self.assertFalse(os.path.exists(os.path.join(self.run_dir, "ra-args")))
        self.assertEqual(self.args(), ["--fullscreen", "--pause-menu-exit", "--memstick=%s/Saves" % self.games, self.rom])
        self.assertEqual(os.path.realpath(read(os.path.join(self.out, "cwd")).strip()), os.path.realpath(self.psp))
        env = self.penv()
        self.assertNotIn("MALLOC_ARENA_MAX", env)
        self.assertFalse([k for k in env if k.startswith("PP_SWITCHER_")])
        self.assertNotIn("SDL_KMSDRM_ROTATION", env)  # the H700: no turned panel
        self.assertEqual((env["SDL_VIDEO_DRIVER"], env["SDL_AUDIO_DRIVER"]), ("kmsdrm", "alsa"))
        self.assertEqual(env["PP_PSP_BEAT"], os.path.join(self.run_dir, "ppsspp-beat"))
        self.assertEqual(env["TZ"], env["TZ"])  # the game's environment (main.c game_environment)
        # Its own process group (a stop reaches the launcher, PPSSPP and anything they started).
        self.assertNotEqual(read(os.path.join(self.out, "pgid")).strip(), str(os.getpgid(0)))
        self.assertFalse(os.path.exists(os.path.join(self.games, "PaperPlane", "recent")))
        log = self.log()
        self.assertIn("launcher start game=%s\n" % self.rom, log)
        self.assertIn("PPSSPP stand-in up\n", log)
        self.assertRegex(log, r"launcher end rc=0 why=exit frames=1\n")
        self.assertFalse(os.path.exists(os.path.join(self.run_dir, "ppsspp-beat")))

    def test_settings_and_controls_written_once(self):
        self.standalone()
        r = self.go(LAUNCH)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        ini = read(os.path.join(self.system, "ppsspp.ini"))
        for line in ("FirstRun = False", "AskForExitConfirmationAfterSeconds = 0", "CPUCore = 1", "FastMemoryAccess = True",
                     "GraphicsBackend = 0 (OPENGL)", "InternalResolution = 1", "FrameSkip = 1", "AutoFrameSkip = True",
                     "SkipBufferEffects = False", "BloomHack = 3", "SkipGPUReadbackMode = 1", "TexScalingLevel = 1",
                     "TexDeposterize = False", "AnisotropyLevel = 0", "TextureFiltering = 1",
                     "RenderDuplicateFrames = False"):
            self.assertIn(line + "\n", ini)
        controls = read(os.path.join(self.system, "controls.ini"))
        # Menu (SDL's guide, 4) held: Start quits, X opens PPSSPP's menu, L2 saves, R2 loads, R1 fast-forwards.
        for line in ("Exit App = 10-4:10-197", "Pause = 10-4:10-191", "Save State = 10-4:10-4034",
                     "Load State = 10-4:10-4036", "Fast-forward = 10-4:10-192", "Circle = 10-189", "Cross = 10-190"):
            self.assertIn(line + "\n", controls)
        self.assertIn("launcher wrote ppsspp.ini", self.log())
        # What the player changes in PPSSPP stays: the files are never written again.
        write(os.path.join(self.system, "ppsspp.ini"), "[Graphics]\nInternalResolution = 2\n")
        write(os.path.join(self.system, "controls.ini"), "[ControlMapping]\nExit App = 10-4:10-196\n")
        write(os.path.join(self.system, "FailedGraphicsBackends.txt"), "OPENGL\n")
        r = self.go(LAUNCH)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(read(os.path.join(self.system, "ppsspp.ini")), "[Graphics]\nInternalResolution = 2\n")
        self.assertEqual(read(os.path.join(self.system, "controls.ini")), "[ControlMapping]\nExit App = 10-4:10-196\n")
        self.assertNotIn("launcher wrote", self.log())
        # A start cut off by a power-off leaves OpenGL listed as failed; the launcher clears it.
        self.assertFalse(os.path.exists(os.path.join(self.system, "FailedGraphicsBackends.txt")))
        self.assertTrue(os.path.exists(os.path.join(self.games, "PaperPlane", "logs", "ppsspp.1.txt")))

    def test_a_crash_is_an_error(self):
        self.standalone()
        r = self.go(LAUNCH, env={"FAKE_PSP_MODE": "crash"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertRegex(r.stdout, r" game_exit rc=139 ")
        self.assertIn("host banner The game stopped with an error (139). See PaperPlane/logs.", r.stdout)

    def test_power_held_closes_it_then_powers_off_without_a_resume_state(self):
        self.standalone()
        r = self.go("wait\nwaitall\npress A\nwait\npress A\ningame down POWER\nsleep 2000\nquit\n",
                    env={"FAKE_PSP_MODE": "run"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("game_stop_poweroff reason=hold resume=0", r.stdout)
        self.assertIn("power_off reason=hold", r.stdout)
        self.assertIn("got-term", self.args())
        self.assertRegex(r.stdout, r" game_exit rc=0 ")
        self.assertNotIn("host banner", r.stdout)
        self.assertFalse(os.path.exists(os.path.join(self.games, "PaperPlane", "resume", "resume.txt")))
        self.assertRegex(self.log(), r"launcher end rc=0 why=exit frames=\d+\n")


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
        self.assertIn("launcher first_frame awake_s=1\n", log)
        self.assertRegex(log, r"launcher watchdog why=frames_stopped awake_s=3 frames=1\n")
        self.assertNotIn("killed=1", log)
        self.assertIn("got-term", self.args())
        self.assertIn("launcher end rc=124 why=watchdog_frames_stopped frames=1\n", log)
        self.assertRegex(r.stdout, r" game_exit rc=124 ")


class TestPspTv(test_h700.TestHdmi):
    """With the menu on the TV a PSP game runs in RetroArch whatever the setting; a TV plugged in during a standalone
    game stops it back to the menu, which then moves to the TV (no relaunch)."""

    def setUp(self):
        super().setUp()
        self.psp = os.path.join(self.tmp, "ppsspp")
        os.makedirs(self.psp)
        exec_cache.install(os.path.join(self.psp, "PPSSPPSDL"), FAKE_PPSSPP)
        self.games_in("PSP", "Game.iso")
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), "psp_emulator=standalone\n")

    def env(self, extra=None):
        e = {"PP_PSP_DIR": self.psp, "PP_PSP_LAUNCHER": LAUNCHER}
        e.update(extra or {})
        return super().env(e)

    def test_on_the_tv_retroarch(self):
        self.cable(True)
        out = self.hgo(self.UP_TV + "press A\nwait\npress A\nwaitlog menu_back\nquit\n")
        self.assertIn("psp_standalone used=0 why=tv", out)
        self.assertRegex(out, r"game_launch system=PSP core=\S+/ppsspp_libretro.so ")
        self.assertFalse(os.path.exists(os.path.join(self.run_dir, "ppsspp", "args")))

    def test_a_plug_stops_it_back_to_the_menu(self):
        out = self.hgo(self.UP + "press A\nwait\npress A\ningame hdmi 1\nwaitlog hdmi_switch to=tv\nquit\n",
                       env={"FAKE_PSP_MODE": "run"})
        self.assertIn("game_launch system=PSP emulator=standalone", out)
        self.assertIn("game_stop_switch to=tv resume=0 label=0", out)
        self.assertNotIn("game_relaunch", out)
        self.assertNotIn("host banner", out)
        self.assertIn("got-term", read(os.path.join(self.run_dir, "ppsspp", "args")))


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
