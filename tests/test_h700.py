#!/usr/bin/env python3
"""Host tests of the menu built for PLATFORM=h700 (the RG SP).

The first frame, every screen and dialog (the screen tour, as PNGs), games with a stand-in RetroArch and stand-in cores
(the command line, the hand-over, the GPU module's wait with a stand-in modprobe, RetroArch's log lines, Power in a
game), power-off by PaperPlane's request file, the lid as an input switch, brightness through stand-in backlight files,
the supplies found by their type, no mixer writes, and the Update screen's title on the Beta channel where it does
not fit.

  make host PLATFORM=h700
  python3 -I tests/test_h700.py

PP_TOUR_DIR: where the tour's PNGs go (default out/tour-h700)."""
import contextlib
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import time
import unittest

os.environ["PP_PLATFORM"] = "h700-720x480"  # frames_to_png: the frame size and rotation
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
sys.dont_write_bytecode = True
import exec_cache  # noqa: E402  stand-ins written once and linked (macOS's first-exec check)
import frames_to_png  # noqa: E402
from test_menu import end_group, run_menu  # noqa: E402  the menu run in a session of its own
sys.path.insert(0, os.path.join(ROOT, "scripts"))
from systems_list import chip_cores, chip_systems, folder_of  # noqa: E402  the H700's list of systems (src/core/systems.h)

W, H = frames_to_png.W, frames_to_png.H
BIN = os.environ.get("PP_MENU_BIN", os.path.join(ROOT, "out", "host-h700", "pp-menu-host"))
TOUR = os.environ.get("PP_TOUR_DIR", os.path.join(ROOT, "out", "tour-h700"))
BAR = (0x2C, 0x23, 0x1C)  # B, G, R of COL_BAR (ui_colours.h)
# ui.c: the title bar is 48 high, the footer 32 (one line); the dialog for a game is 520 x 120,
# centred between.
TITLE_H, FOOT_H = 48, 32
NG_X, NG_W, NG_H = (W - 520) // 2, 520, 120
NG_Y = TITLE_H + (H - TITLE_H - FOOT_H - NG_H) // 2
# The backlight's range and start level under stock ROCKNIX on the RG SP (its boot log).
BL_MAX, BL_START = 2499, 1249
CORES = chip_cores("h700")  # stand-in core files, one per core of the chip's systems
# A stand-in RetroArch: records its arguments and environment, prints the patch's markers and, with
# FAKE_RA_LOG, lines as RetroArch prints them (gl2.c:4315-4316, drm_ctx.c, egl_common.c, alsa.c at
# the pin), then acts on FAKE_RA_MODE.
FAKE_RA = """#!/bin/sh
echo $$ > "$PAPERPLANE_RUN/ra-pid"  # first: the H700's stop for the write of mem may come early (TestGpuBeforeSleep)
printf '%s\\n' "$@" > "$PAPERPLANE_RUN/ra-args"
env > "$PAPERPLANE_RUN/ra-env"
# The GPU's governor while the game runs, when the stand-in /sys has the GPU's devfreq device (TestScreens' GPU tests).
cat "$PP_SYSFS/class/devfreq/1800000.gpu/governor" > "$PAPERPLANE_RUN/ra-gpu-governor" 2>/dev/null || true
# 0003-resume-into-game.patch's part, as test_menu.py's stand-in, with FAKE_RESUME=1 only: the state and the result at a
# quit with the menu's request (the state's path on its first line; its second line, the Saving label's, or none,
# appended to ra-requests), and with FAKE_SCREEN_FILE the screen file beside it. Without it RetroArch writes no
# state (as for a core without states): a Power hold still powers off, and the next run of the test is a normal start.
# PP_RESUME_LOAD noted at the start.
resume_quit() {
  [ "${FAKE_RESUME:-0}" = 1 ] && [ -f "$PAPERPLANE_RUN/resume-request" ] || return 0
  t=$(head -n 1 "$PAPERPLANE_RUN/resume-request"); lab=$(sed -n 2p "$PAPERPLANE_RUN/resume-request")
  rm -f "$PAPERPLANE_RUN/resume-request"
  echo "request ${lab:-none}" >> "$PAPERPLANE_RUN/ra-requests"
  [ -n "$FAKE_SCREEN_FILE" ] && cp "$FAKE_SCREEN_FILE" "$(dirname "$t")/screen"
  printf 'a resume state' > "$t.tmp" && mv "$t.tmp" "$t"
  echo "resume ok" >> "$PAPERPLANE_RUN/ra-args"
  echo "ok bytes=14 raw=14 ms=1" > "$PAPERPLANE_RUN/resume-result"; echo "PP_RESUME save=ok bytes=14 raw=14 ms=1"
}
# Up: the game's first "ingame" line waits for this file (PP_FAKE_GAME_UP, src/platform/host/input_fake.c), wait's trap set first. A
# new script's first run on macOS can take from 15 ms to over 1.5 s: a stop asked for before this found no trap.
# FAKE_RA_EARLY=1: the run's first launch is up (PP_FAKE_GAME_UP) before its trap and its first frame, for a second:
# a SIGTERM then ends it as one ends RetroArch before its handler (rc 143, no result file, no first frame).
# Later launches as without it. FAKE_RA_EARLY_AT=N: the same for the run's N-th
# launch instead.
n_early=$(cat "$PAPERPLANE_RUN/ra-count-$PPID" 2>/dev/null || echo 0); n_early=$((n_early + 1))
echo $n_early > "$PAPERPLANE_RUN/ra-count-$PPID"
if [ "${FAKE_RA_EARLY:-0}" = 1 ] && [ "$n_early" = 1 ] || [ "$n_early" = "${FAKE_RA_EARLY_AT:-}" ]; then
  [ -z "$PP_FAKE_GAME_UP" ] || echo up > "$PP_FAKE_GAME_UP"; sleep 1
fi
[ "$FAKE_RA_MODE" = wait ] && trap 'echo got-term >> "$PAPERPLANE_RUN/ra-args"; resume_quit; exit ${FAKE_RA_TERM_RC:-0}' TERM
# The other modes: a stop ends it as RetroArch's own handler does (0). Both traps before ra_main: the menu may stop a game
# as soon as it is up (an HDMI recheck at the hand-over), and a stop then found no trap (rc 143, no relaunch).
[ "$FAKE_RA_MODE" = wait ] || trap 'exit 0' TERM
echo "PP_TIMING ra_main 1000"
case "$FAKE_RA_LOG" in
  first-card)
    echo "[INFO] [DRM] Found 1 connectors."
    echo "[INFO] [KMS] PaperPlane: GBM format 0x34325241 works."
    echo "[INFO] [EGL] EGL version: 1.5."
    echo "[INFO] [GL] Vendor: Mesa, Renderer: Mali-G31 (Panfrost)."
    echo "[INFO] [GL] Version: OpenGL ES 3.1 Mesa 26.2.4."
    echo "[INFO] [ALSA] Using ALSA version 1.2.14."
    echo "[INFO] [Core] Loading dynamic libretro core from: 'x'."
    echo '[INFO] [Shaders] Specific shader preset found at "/frontend/paperplane/gpSP/gpSP.glslp".'
    echo "[ERROR] [Video] Can't do 'that'."
    ;;
  many) i=0; while [ $i -lt 50 ]; do echo "[INFO] [DRM] Mode $i"; i=$((i+1)); done ;;
  alsa)
    echo "[INFO] [ALSA] PaperPlane: wait limit 47 ms (4 periods of 512 frames at 44100 Hz)."
    echo "[WARN] [ALSA] PaperPlane: recover where=avail state=SUSPENDED err=x did=resume rc=0 now=RUNNING n=1 skipped=0"
    echo "[WARN] [ALSA] PaperPlane: recover where=wait state=XRUN err=x did=prepare rc=0 now=PREPARED n=2 skipped=0"
    echo "[WARN] [ALSA] PaperPlane: wait timeout ms=47 state=RUNNING n=1 skipped=0"
    echo "[WARN] [ALSA] PaperPlane: gave up dropped=735 state=RUNNING n=1 skipped=0"
    ;;
esac
[ -z "$PP_FAKE_GAME_UP" ] || [ "${FAKE_RA_UP_AFTER_FRAME:-0}" = 1 ] || echo up > "$PP_FAKE_GAME_UP"
# FAKE_RA_TV_NEEDS_CABLE=1: a launch on the TV (the menu's output file) whose cable is out (the status file) dies as
# RetroArch does without the TV's connector (rc 139); looked at the start and once its state is in.
no_tv() {
  [ "${FAKE_RA_TV_NEEDS_CABLE:-0}" = 1 ] && grep -q '^tv ' "$PAPERPLANE_RUN/output" 2>/dev/null &&
    grep -q '^disconnected' "$PP_SYSFS/class/drm/card0-HDMI-A-1/status" 2>/dev/null || return 0
  echo "no-tv" >> "$PAPERPLANE_RUN/ra-args"; echo "[ERROR] [KMS] Couldn't find a suitable DRM device."; exit 139
}
no_tv
# FAKE_RA_LOAD_DELAY: seconds before the state is in (a slow core: the load line comes late; TestHdmi).
if [ -n "$PP_RESUME_LOAD" ]; then
  echo "load $PP_RESUME_LOAD" >> "$PAPERPLANE_RUN/ra-args"; [ -z "$FAKE_RA_LOAD_DELAY" ] || sleep "$FAKE_RA_LOAD_DELAY"
  no_tv
  echo "PP_RESUME load=ok bytes=14 frames=1 ms=1"
fi
echo "PP_TIMING ra_first_frame 1234"
# FAKE_RA_UP_AFTER_FRAME=1: up only once its first frame is in its log (a test whose stop must come after the first frame;
# otherwise a game's "ingame" lines can come between the two on a loaded host).
[ -z "$PP_FAKE_GAME_UP" ] || [ "${FAKE_RA_UP_AFTER_FRAME:-0}" != 1 ] || echo up > "$PP_FAKE_GAME_UP"
case "$FAKE_RA_MODE" in
  fail) exit 1 ;;
  # FAKE_RA_WAITS: each launch's own count in this run of the menu, in order (a comma list), in place of FAKE_RA_WAIT; at the end of the count
  # the game ends by itself (as F+Start) with FAKE_RA_END_RC (5 unless given): a test's way to end a game and stay in the
  # menu, now that a Power hold in a game powers off (resume into game). FAKE_RA_END_FILE: it ends so as soon as that file
  # exists (a script's "ingame run touch FILE"), the count then only a hang guard.
  wait) trap 'echo got-term >> "$PAPERPLANE_RUN/ra-args"; resume_quit; exit ${FAKE_RA_TERM_RC:-0}' TERM
    n=$(cat "$PAPERPLANE_RUN/ra-launches-$PPID" 2>/dev/null || echo 0); n=$((n+1)); echo $n > "$PAPERPLANE_RUN/ra-launches-$PPID"
    w=${FAKE_RA_WAIT:-400}; [ -n "$FAKE_RA_WAITS" ] && w=$(echo "$FAKE_RA_WAITS" | cut -d, -f$n) && [ -n "$w" ] || w=${w:-400}
    # FAKE_RA_RESUMED_WAIT: the count for a launch with PP_RESUME_LOAD (TestHdmi's relaunch), whatever the launch's number.
    [ -n "$PP_RESUME_LOAD" ] && [ -n "$FAKE_RA_RESUMED_WAIT" ] && w=$FAKE_RA_RESUMED_WAIT
    i=0; while [ $i -lt $w ]; do [ -n "$FAKE_RA_END_FILE" ] && [ -e "$FAKE_RA_END_FILE" ] && break; sleep 0.02; i=$((i+1)); done
    exit ${FAKE_RA_END_RC:-5} ;;
  *) sleep 0.05; exit 0 ;;
esac
"""


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    if os.path.exists(path) and not os.access(path, os.W_OK):
        # A stand-in linked from exec_cache: replaced there with the same mode, never written through.
        exec_cache.install(path, text, os.stat(path).st_mode & 0o777)
        return
    with open(path, "w") as fh:
        fh.write(text)


def read(path):
    with open(path) as fh:
        return fh.read()


def at_ms(out, text, last=False):
    """The log time in ms (a line's first field) of the first line, or the last, that has text."""
    lines = [line for line in out.splitlines() if text in line]
    assert lines, f"no line with {text!r}:\n{out}"
    return int(lines[-1 if last else 0].split()[0])


def power_supply(sysfs, pct=67, status="Discharging", usb=0, usb_name="test-usb"):
    """Stand-in /sys/class/power_supply. "battery" is the name ROCKNIX's patch 0124 gives; the
    charger's real name is Unknown, so the stand-in has a made-up one: the menu goes by "type"."""
    base = os.path.join(sysfs, "class", "power_supply")
    shutil.rmtree(base, ignore_errors=True)
    for rel, value in (("battery/type", "Battery"), ("battery/capacity", pct), ("battery/status", status),
                       ("battery/voltage_now", 4059000)):
        write(os.path.join(base, rel), f"{value}\n")
    if usb_name:
        write(os.path.join(base, usb_name, "type"), "USB\n")
        write(os.path.join(base, usb_name, "online"), f"{usb}\n")


def backlight(sysfs):
    base = os.path.join(sysfs, "class", "backlight", "backlight")
    for name, value in (("max_brightness", BL_MAX), ("brightness", BL_START), ("bl_power", 0)):
        write(os.path.join(base, name), f"{value}\n")
    return base


class Base(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="pp-h700m-test-")
        self.games = os.path.join(self.tmp, "games")
        self.run_dir = os.path.join(self.tmp, "run")
        self.frames = os.path.join(self.tmp, "frames")
        self.sysfs = os.path.join(self.tmp, "sys")
        for d in (self.games, self.run_dir, self.frames, TOUR):
            os.makedirs(d, exist_ok=True)
        power_supply(self.sysfs)
        self.bl = backlight(self.sysfs)
        self.lid = os.path.join(self.tmp, "lid")  # the switch's node, as a file: 1 closed
        write(self.lid, "0\n")
        self.request = os.path.join(self.run_dir, "frontend_request")
        self.cores = os.path.join(self.tmp, "cores")
        os.makedirs(self.cores)
        for c in CORES:
            write(os.path.join(self.cores, c), "")
        self.ra = os.path.join(self.run_dir, "fake-ra")
        exec_cache.install(self.ra, FAKE_RA)

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    # The test-logging word (src/chip/h700/kernel_h700_mainline.h), as test boots have it: the record's lines
    # most tests read. TestTestLog runs without it (None leaves a variable out).
    TESTLOG = "1"

    def env(self, extra=None):
        e = dict(os.environ)
        e.update(PAPERPLANE_GAMES=self.games, PAPERPLANE_RUN=self.run_dir, PAPERPLANE_REQUEST=self.request, PP_FRAMES=self.frames,
                 PP_SYSFS=self.sysfs, PP_FAKE_LID=self.lid, PP_FAKE_TIME="1794571200",
                 PP_RETROARCH=self.ra, PP_CORES=self.cores,
                 ASAN_OPTIONS="detect_leaks=0:abort_on_error=0", pp_testlog=self.TESTLOG)
        if os.path.exists(self.ra) and read(self.ra) == FAKE_RA:  # FAKE_RA writes it; a test's own stand-in may not
            e["PP_FAKE_GAME_UP"] = os.path.join(self.run_dir, "ra-up")
        e.update(extra or {})
        return {k: v for k, v in e.items() if v is not None}

    def go(self, script, env=None, timeout=60):
        path = os.path.join(self.run_dir, "script.txt")
        write(path, script)
        with contextlib.suppress(FileNotFoundError):
            os.remove(os.path.join(self.run_dir, "ra-up"))  # FAKE_RA's, of an earlier run
        return run_menu([BIN], timeout, env=self.env(dict(env or {}, PP_SCRIPT=path)), cwd=self.run_dir)

    def frame(self, name):
        return frames_to_png.to_panel(frames_to_png.load(os.path.join(self.frames, name + ".fb")))

    def keep(self, name, png):
        frames_to_png.write_png(os.path.join(TOUR, png + ".png"), self.frame(name))

    def pixel(self, data, x, y):
        i = (y * W + x) * 4
        return tuple(data[i:i + 3])

    def games_in(self, system, *names):
        for n in names:
            write(os.path.join(self.games, "Roms", folder_of(system), n), "")

    def bl_value(self, name):
        return int(read(os.path.join(self.bl, name)).split()[0])


class TestScreens(Base):
    def test_first_frame(self):
        # The first frame is black, no text; the bars come once the settings are in.
        r = self.go("waitall\nsnap list\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("first_frame ms_since_start=", r.stdout)
        self.assertIn("rot180=0", r.stdout)
        data = self.frame("first")
        self.assertEqual(data, b"\x00\x00\x00\xff" * (W * H))  # black, opaque alpha byte
        data = self.frame("list")
        self.assertEqual(self.pixel(data, 3, 10), BAR)        # title bar at the top: no rotation
        self.assertEqual(self.pixel(data, 3, H - 10), BAR)    # footer at the bottom
        self.assertTrue(all(data[i] == 0xFF for i in range(3, len(data), 4 * 97)))  # opaque alpha byte
        self.keep("first", "01-first-frame")

    def test_no_games_and_no_card(self):
        r = self.go("wait\nsnap nogames\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("systems_ready count=0", r.stdout)
        self.assertIn("host mount %s" % self.games, r.stdout)  # PaperPlane's GAMES: the menu mounts it
        self.keep("nogames", "02-no-games")
        r = self.go("wait\nsnap nocard\nquit\n", env={"PP_FAKE_MOUNT_FAIL": "1"})
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("games_mount_failed", r.stdout)
        self.keep("nocard", "03-games-not-mounted")

    def test_tour(self):
        """Every screen and dialog of the platform, as PNGs for review."""
        self.games_in("GBA", "Advance Wars (USA).gba", "Golden Sun.gba",
                      "Legend of Zelda, The - The Minish Cap (USA, Europe) (Virtual Console) [Rev 1] Translated.gba")
        for s in ("GB", "GBC", "NES", "SNES", "MD", "SMS", "GG", "PCE", "PS", "NGP", "WSC", "PKM", "PICO8"):
            self.games_in(s, "Game.%s" % {"GB": "gb", "GBC": "gbc", "NES": "nes", "SNES": "sfc", "MD": "md",
                                          "SMS": "sms", "GG": "gg", "PCE": "pce", "PS": "chd", "NGP": "ngp",
                                          "WSC": "wsc", "PKM": "min", "PICO8": "p8"}[s])
        os.makedirs(os.path.join(self.games, "Roms", "gba", "Empty"))
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), "power_button=ask\n")  # the dialog's frame
        r = self.go("wait\nwaitall\nsnap systems\n"
                    "press A\nwait\nsnap games\npress DOWN\npress DOWN\npress DOWN\nsnap longname\n"
                    "press UP\npress UP\npress UP\nsnap folder\npress A\nwait\nsnap empty\npress B\n"
                    "press DOWN\npress A\nsnap back\npress B\n"
                    "press START\nsnap settings\npress UP\nsnap settings-last\n" + "press DOWN\n" * 2 +  # round to Volume, then Brightness
                    "press RIGHT\nsnap settings-changed\npress B\n"
                    "down F\npress VOLUP\nup F\nsnap light\nwaitlog settings_saved\n"
                    "down POWER\nsleep 1100\nup POWER\nsnap power\npress B\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        for name, png in (("systems", "04-systems-list"), ("games", "05-game-list"),
                          ("longname", "06-game-long-name"), ("folder", "07-folder-selected"),
                          ("empty", "08-empty-folder"), ("fade", "09-launch-fade"),
                          ("back", "10-back-from-game"), ("settings", "11-settings"),
                          ("settings-last", "12-settings-last-row"), ("settings-changed", "13-settings-changed"),
                          ("light", "14-brightness-osd"), ("power", "15-power-off-dialog")):
            self.keep(name, png)
        # Menu + volume up (after 8 in Settings): brightness 9, as F on the V4, in the class's own range.
        self.assertEqual(self.bl_value("brightness"), BL_MAX * 9 // 10)
        self.assertIn("game_launch system=GBA core=%s/mgba_libretro.so rom=%s/Roms/gba/Advance Wars (USA).gba"
                      % (self.cores, self.games), r.stdout)

    def test_grid(self):
        for s in ("GBA", "GB", "GBC", "NES", "SNES", "N64", "MD", "SMS", "GG", "SG1000", "32X", "DC", "PS",
                  "PCE", "NGP", "NGPC", "WSC", "PKM", "PICO8"):
            ext = {"GBA": "gba", "GB": "gb", "GBC": "gbc", "NES": "nes", "SNES": "sfc", "N64": "z64", "MD": "md",
                   "SMS": "sms", "GG": "gg", "SG1000": "sg", "32X": "32x", "DC": "gdi", "PS": "chd", "PCE": "pce",
                   "NGP": "ngp", "NGPC": "ngc", "WSC": "wsc", "PKM": "min", "PICO8": "p8"}[s]
            self.games_in(s, "G." + ext)
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), "theme=hangar-grid\naccent=teal\n")
        r = self.go("wait\nwaitall\nsnap grid\npress R1\nsnap grid2\npress L1\npress RIGHT\nsnap grid3\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.keep("grid", "16-grid")
        self.keep("grid2", "17-grid-page-2")
        self.keep("grid3", "18-grid-long-label")

    def test_powering_off_screen(self):
        r = self.go("wait\ndown POWER\nsleep 1100\nup POWER\npress A\nquit\n")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.keep("poweroff", "19-powering-off")  # main.c snaps it on the host before the request


class TestGames(Base):
    def events(self, out):
        return [line.split()[1] for line in out.splitlines() if len(line.split()) > 1]

    def test_launch_and_return(self):
        """As on the V4: RetroArch with the core, the runtime file and the append chain; the hand-over
        to KMS before it (the display by its driver's name on the device: fake here); the GPU
        module waited for; back at the same place."""
        self.games_in("GBA", "Game.gba", "Other.gba")
        r = self.go("wait\nwaitall\npress A\nwait\npress DOWN\nsnap before\npress A\nsnap after\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        ev = self.events(r.stdout)
        order = ["first_frame", "game_launch", "game_prepare", "display_handover", "game_exit", "ra_main", "ra_first_frame",
                 "menu_back"]
        for name in order + ["gpu_module"]:
            self.assertIn(name, ev, r.stdout)
        self.assertEqual([n for n in ev if n in order], order)
        # The module's load runs beside the menu from its start: done before the launch's prepare, which waits for it
        # (on a busy host after the key that launches).
        self.assertLess(ev.index("first_frame"), ev.index("gpu_module"))
        self.assertLess(ev.index("gpu_module"), ev.index("game_prepare"))
        self.assertIn("gpu_module name=panfrost rc=0 ms=", r.stdout)  # the host runs nothing (PP_GPU_MODPROBE unset)
        self.assertRegex(r.stdout, r"game_prepare gpu=ready gpu_rc=0 gpu_wait_ms=\d+ since_game_exit_ms=-1\n")
        self.assertIn("display_handover to=kms fake ok=1 ms=", r.stdout)
        self.assertIn("cards='fake'", r.stdout)
        args = read(os.path.join(self.run_dir, "ra-args")).split("\n")
        self.assertEqual(args[:3], ["--verbose", "--config", "/frontend/paperplane/retroarch.cfg"])
        self.assertEqual(args[3], "--appendconfig")
        self.assertEqual(args[4], "%s/retroarch-runtime.cfg|%s/PaperPlane/retroarch-append.cfg" % (self.run_dir, self.games))
        self.assertEqual(args[5:8], ["-L", os.path.join(self.cores, "mgba_libretro.so"),
                                     os.path.join(self.games, "Roms", "gba", "Other.gba")])
        env = read(os.path.join(self.run_dir, "ra-env"))
        self.assertIn("TZ=UTC0\n", env)
        self.assertIn("PP_RA_CONFIG_SAVE=%s/PaperPlane/retroarch.cfg\n" % self.games, env)
        self.assertIn("PP_RA_CONFIG_DEFAULTS=/frontend/paperplane/retroarch-defaults.cfg\n", env)
        self.assertNotIn("LD_LIBRARY_PATH=", env)
        runtime = read(os.path.join(self.run_dir, "retroarch-runtime.cfg"))
        self.assertIn('video_refresh_rate = "59.999"\n', runtime)  # the (fake) KMS mode's rate
        self.assertIn('system_directory = "%s/Bios"\n' % self.games, runtime)
        self.assertEqual(self.frame("before"), self.frame("after"))  # the same place
        self.assertTrue(os.path.exists(os.path.join(self.games, "PaperPlane", "logs", "retroarch-last.txt")))

    def test_a_second_game_says_how_long_since_the_first(self):
        self.games_in("NES", "Game.nes")
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nsleep 300\npress A\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.count("game_prepare gpu=ready "), 2)
        self.assertIn("since_game_exit_ms=-1\n", r.stdout)
        self.assertRegex(r.stdout, r"since_game_exit_ms=([3-9]\d\d|\d{4,})\n")
        self.assertEqual(r.stdout.count("display_handover to=kms"), 1)  # once a session, as on the V4

    def modprobe(self, body):
        path = os.path.join(self.run_dir, "fake-modprobe")
        write(path, "#!/bin/sh\necho \"$*\" >> \"$PAPERPLANE_RUN/modprobe-args\"\n" + body)
        os.chmod(path, 0o755)
        return {"PP_GPU_MODPROBE": path}

    def test_a_launch_waits_for_the_gpu_module(self):
        self.games_in("GBA", "Game.gba")
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nquit\n", env=self.modprobe("sleep 1\nexit 0\n"))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(read(os.path.join(self.run_dir, "modprobe-args")), "modprobe panfrost\n")
        out = r.stdout
        lines = "\n".join(l for l in out.splitlines() if " gpu" in l or " game_" in l or " hardware_setup" in l)
        self.assertIn("gpu_module name=panfrost rc=0 ", out, lines)
        self.assertLess(out.index("hardware_setup "), out.index("gpu_module name=panfrost rc=0 "))
        self.assertLess(out.index("gpu_module name=panfrost rc=0 "), out.index("game_prepare gpu=ready "))
        waited = int(out.split("gpu_wait_ms=")[1].split()[0])
        self.assertGreater(waited, 300)  # the list was out at once; the module took a second

    def test_a_failed_gpu_module_is_logged_and_the_game_starts(self):
        self.games_in("GBA", "Game.gba")
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nquit\n",
                    env=self.modprobe("echo 'modprobe: module panfrost not found in modules.dep' >&2\nexit 1\n"))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("gpu_module name=panfrost rc=1 ms=", r.stdout)
        self.assertIn(" out='modprobe: module panfrost not found in modules.dep'\n", r.stdout)
        self.assertIn("game_prepare gpu=failed gpu_rc=1 ", r.stdout)
        self.assertIn("game_exit rc=0", r.stdout)  # started all the same: RetroArch says what it lacks

    def test_the_gpu_module_line_is_a_test_boot_s_or_a_failure_s(self):
        """As the RK3326's module_set: a normal boot logs gpu_module only when the load failed."""
        self.games_in("GBA", "Game.gba")
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nquit\n", env=dict(self.modprobe("exit 0\n"), pp_testlog=None))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(read(os.path.join(self.run_dir, "modprobe-args")), "modprobe panfrost\n")  # loaded all the same
        self.assertNotIn("gpu_module", r.stdout)
        self.assertIn("game_prepare gpu=ready gpu_rc=0 ", r.stdout)
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nquit\n", env=dict(self.modprobe("exit 1\n"), pp_testlog=None))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("gpu_module name=panfrost rc=1 ms=", r.stdout)

    def test_a_gpu_module_that_hangs_holds_a_launch_three_seconds_at_most(self):
        self.games_in("GBA", "Game.gba")
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nquit\n", env=self.modprobe("sleep 5\nexit 0\n"))
        self.assertEqual(r.returncode, 0, r.stderr)
        m = r.stdout.split("game_prepare gpu=timeout gpu_rc=0 gpu_wait_ms=")
        self.assertEqual(len(m), 2, r.stdout)
        self.assertTrue(2900 <= int(m[1].split()[0]) < 5000)  # bound: given up at 3 s, not the module's 5 s
        self.assertIn("game_exit rc=0", r.stdout)

    # Panfrost's trans_stat for a GPU table of three steps (drivers/devfreq/devfreq.c trans_stat_show).
    TRANS_STAT = ("     From  :   To\n"
                  "           : 420000000 600000000 696000000   time(ms)\n"
                  "  420000000:         0         3         1      1200\n"
                  "* 600000000:         2         0         4     35000\n"
                  "  696000000:         2         3         0  12345678901\n"
                  "Total transition : 15\n")

    def gpu_devfreq(self):
        """A stand-in for Panfrost's devfreq device, there only with the device tree's GPU table."""
        base = os.path.join(self.sysfs, "class", "devfreq", "1800000.gpu")
        write(os.path.join(base, "governor"), "simple_ondemand\n")
        write(os.path.join(base, "cur_freq"), "600000000\n")
        write(os.path.join(base, "trans_stat"), self.TRANS_STAT)
        for zone, kind, temp in (("thermal_zone0", "cpu-thermal", 48000), ("thermal_zone1", "gpu-thermal", 51000)):
            write(os.path.join(self.sysfs, "class", "thermal", zone, "type"), kind + "\n")
            write(os.path.join(self.sysfs, "class", "thermal", zone, "temp"), "%d\n" % temp)
        return base

    GPU_LINE = ("gpu_clock game=%d governor=simple_ondemand cur_freq=600000000 gpu_temp=51000 "
                "time_ms=420:1200,600:35000,696:12345678901 trans=15\n")

    def test_the_gpus_clock_is_logged_around_a_game_on_test_boots(self):
        """Kernel_h700_mainline.h, "the GPU's clock in a game": one line after the GPU's
        module and one after RetroArch's exit; the governor is read, never written."""
        base = self.gpu_devfreq()
        self.games_in("GBA", "Game.gba")
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(read(os.path.join(base, "governor")), "simple_ondemand\n")
        out = r.stdout
        on, off = out.index(self.GPU_LINE % 1), out.index(self.GPU_LINE % 0)
        self.assertLess(out.index("game_prepare gpu=ready "), on)
        self.assertLess(on, out.index("display_handover "))
        self.assertLess(out.index("game_exit "), off)

    def test_psp_runs_with_the_gpu_at_its_top_step(self):
        """Kernel_h700_mainline.h: a PSP game (PP_SYS_F_GPU_TOP) runs with the governor "performance", set after the
        GPU's module and before the launch's gpu_clock line, and the one read put back after the exit's; a GBA game
        leaves it alone (test_the_gpus_clock_is_logged_around_a_game_on_test_boots)."""
        base = self.gpu_devfreq()
        self.games_in("PSP", "Game.iso")
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("game_launch system=PSP ", r.stdout)
        self.assertEqual(read(os.path.join(self.run_dir, "ra-gpu-governor")), "performance\n")
        self.assertEqual(read(os.path.join(base, "governor")), "simple_ondemand\n")
        out = r.stdout
        on, off = out.index("gpu_top on=1 was=simple_ondemand rc=0\n"), out.index("gpu_top on=0 governor=simple_ondemand rc=0\n")
        self.assertLess(out.index("game_prepare gpu=ready "), on)
        self.assertLess(on, out.index("gpu_clock game=1 governor=performance "))
        self.assertLess(out.index("gpu_clock game=0 governor=performance "), off)

    def test_psp_crash_puts_the_governor_back(self):
        """RetroArch ending with a crash (rc 139): the governor is put back all the same."""
        base = self.gpu_devfreq()
        self.games_in("PSP", "Game.iso")
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n",
                    env={"FAKE_RA_MODE": "wait", "FAKE_RA_WAIT": "5", "FAKE_RA_END_RC": "139"})
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("game_exit rc=139 ", r.stdout)
        self.assertEqual(read(os.path.join(self.run_dir, "ra-gpu-governor")), "performance\n")
        self.assertEqual(read(os.path.join(base, "governor")), "simple_ondemand\n")

    def test_psp_with_the_governor_already_at_performance_writes_nothing(self):
        base = self.gpu_devfreq()
        write(os.path.join(base, "governor"), "performance\n")
        self.games_in("PSP", "Game.iso")
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertNotIn("gpu_top", r.stdout)
        self.assertEqual(read(os.path.join(base, "governor")), "performance\n")

    def test_no_gpu_table_nothing_logged(self):
        self.games_in("GBA", "Game.gba")
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertNotIn("gpu_clock", r.stdout)

    def test_the_gpu_line_is_for_test_boots_only(self):
        self.gpu_devfreq()
        self.games_in("GBA", "Game.gba")
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nquit\n", env={"pp_testlog": None})
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertNotIn("gpu_clock", r.stdout)

    # start.sh's two variables (frontend/shared/overlay/frontend/paperplane/start.sh).
    MESA_OFF = {"MESA_SHADER_CACHE_DISABLE": "true", "MESA_DISK_CACHE_MULTI_FILE": "false"}

    def test_the_shader_cache_is_on_once_the_random_pool_is_ready(self):
        """Kernel_h700_mainline.h, "the shader cache": the game's environment without start.sh's two
        variables and with the folder on GAMES, when the pool is ready (always, on the host)."""
        self.games_in("GBA", "Game.gba")
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nquit\n", env=self.MESA_OFF)
        self.assertEqual(r.returncode, 0, r.stderr)
        env = read(os.path.join(self.run_dir, "ra-env")).splitlines()
        self.assertIn("MESA_SHADER_CACHE_DIR=%s/PaperPlane/shader-cache" % self.games, env)
        self.assertFalse([l for l in env if l.startswith(("MESA_SHADER_CACHE_DISABLE=", "MESA_DISK_CACHE_MULTI_FILE="))])
        self.assertIn("shader_cache on=1\n", r.stdout)

    def test_no_shader_cache_before_the_random_pool_is_ready(self):
        self.games_in("GBA", "Game.gba")
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nquit\n", env=dict(self.MESA_OFF, PP_FAKE_RANDOM_POOL="wait"))
        self.assertEqual(r.returncode, 0, r.stderr)
        env = read(os.path.join(self.run_dir, "ra-env")).splitlines()
        self.assertIn("MESA_SHADER_CACHE_DISABLE=true", env)
        self.assertIn("MESA_DISK_CACHE_MULTI_FILE=false", env)
        self.assertFalse([l for l in env if l.startswith("MESA_SHADER_CACHE_DIR=")])
        self.assertIn("shader_cache on=0\n", r.stdout)

    def test_retroarchs_lines_for_a_first_card(self):
        self.games_in("GBA", "Game.gba")
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nquit\n", env={"FAKE_RA_LOG": "first-card"})
        self.assertEqual(r.returncode, 0, r.stderr)
        lines = [l.split(" ra_log ", 1)[1] for l in r.stdout.splitlines() if " ra_log " in l]
        self.assertEqual(lines, ["line='[INFO] [DRM] Found 1 connectors.'",
                                 "line='[INFO] [KMS] PaperPlane: GBM format 0x34325241 works.'",
                                 "line='[INFO] [EGL] EGL version: 1.5.'",
                                 "line='[INFO] [GL] Vendor: Mesa, Renderer: Mali-G31 (Panfrost).'",
                                 "line='[INFO] [GL] Version: OpenGL ES 3.1 Mesa 26.2.4.'",
                                 "line='[INFO] [ALSA] Using ALSA version 1.2.14.'",
                                 "line='[INFO] [Shaders] Specific shader preset found at "
                                 "\"/frontend/paperplane/gpSP/gpSP.glslp\".'",
                                 "line='[ERROR] [Video] Can?t do ?that?.'"])
        self.assertLess(r.stdout.index("game_exit "), r.stdout.index(" ra_log "))
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nquit\n", env={"FAKE_RA_LOG": "many"})
        self.assertEqual(r.stdout.count(" ra_log line="), 40)
        self.assertIn(" ra_log dropped=10\n", r.stdout)

    def test_a_runner_that_cannot_start_says_why(self):
        self.games_in("GBA", "Game.gba")
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nsnap failed\nquit\n",
                    env={"PP_RETROARCH": "/nonexistent/retroarch"})
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("game_exit rc=127", r.stdout)
        self.assertIn("ra_log line='PP_EXEC_FAILED errno=2'", r.stdout)
        self.assertIn("host banner The game stopped with an error (127). See PaperPlane/logs.", r.stdout)

    N64_OPTIONS = ('parallel-n64-gfxplugin = "gln64"\nparallel-n64-screensize = "640x480"\n'
                   'parallel-n64-gfxplugin-accuracy = "veryhigh"\nparallel-n64-pak1 = "memory"\n')
    DC_OPTIONS = ('reicast_synchronous_rendering = "disabled"\nreicast_enable_dsp = "disabled"\n'
                  'reicast_anisotropic_filtering = "off"\nreicast_cable_type = "TV (Composite)"\n'
                  'reicast_language = "English"\nreicast_per_content_vmus = "All VMUs"\n')

    def n64_and_dc_card(self):
        for system, name in (("SNES", "Game.sfc"), ("N64", "Game.z64"), ("32X", "Game.32x"), ("DC", "Game.gdi"),
                             ("PS", "Game.chd")):
            self.games_in(system, name)
        self.games_in("DC", "Game (Track 1).bin", "Game (Track 2).raw")  # a .gdi's tracks: not listed

    def launched(self, script, env=None):
        r = self.go(script, env)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        return r, read(os.path.join(self.run_dir, "ra-args")).split("\n"), \
            read(os.path.join(self.run_dir, "retroarch-runtime.cfg"))

    def test_nintendo_64_after_super_nintendo_with_its_settings(self):
        """The H700's list of systems (src/core/systems.h PP_SYSTEMS_H700): Nintendo 64 below Super Nintendo, ParaLLEl N64, and
        its own options file, written with PaperPlane's settings when it is missing."""
        self.n64_and_dc_card()
        r, args, runtime = self.launched("wait\nwaitall\npress DOWN\npress A\nwait\npress A\nquit\n")
        self.assertEqual(args[5:8], ["-L", os.path.join(self.cores, "parallel_n64_libretro.so"),
                                     os.path.join(self.games, "Roms", "n64", "Game.z64")])
        opts = os.path.join(self.games, "PaperPlane", "core-options-N64.cfg")
        self.assertIn('core_options_path = "%s"\n' % opts, runtime)
        self.assertIn('system_directory = "%s/Bios"\n' % self.games, runtime)
        self.assertEqual(read(opts), self.N64_OPTIONS)
        self.assertNotIn("audio_driver", runtime)  # retroarch.cfg's: alsathread is Dreamcast's only

    def test_dreamcast_after_32x_and_a_changed_setting_is_kept(self):
        """Dreamcast below 32X, Flycast VL; the .gdi listed, not its tracks; an options file that is there
        (the user's change, saved by RetroArch) is left as it is."""
        self.n64_and_dc_card()
        opts = os.path.join(self.games, "PaperPlane", "core-options-DC.cfg")
        mine = self.DC_OPTIONS.replace('reicast_enable_dsp = "disabled"', 'reicast_enable_dsp = "enabled"')
        write(opts, mine)
        r, args, runtime = self.launched("wait\nwaitall\npress DOWN\npress DOWN\npress DOWN\npress A\nwait\n"
                                         "press A\nquit\n")  # the first entry: the .gdi (its tracks would sort first)
        self.assertEqual(args[5:8], ["-L", os.path.join(self.cores, "flycastvl_libretro.so"),
                                     os.path.join(self.games, "Roms", "dreamcast", "Game.gdi")])
        self.assertIn('core_options_path = "%s"\n' % opts, runtime)
        self.assertEqual(read(opts), mine)
        self.assertIn("game_launch system=DC core=", r.stdout)
        self.assertIn('audio_driver = "alsathread"\n', runtime)

    def test_dreamcast_cards_per_game_and_its_system_folder(self):
        """Dreamcast's memory cards per game in Saves/dreamcast (src/core/systems.c PP_DC_CARDS): an options file from before
        gets the line, the user's other lines kept, and a value changed in RetroArch is put back at the next launch.
        Nothing is copied into Saves/dreamcast (each game's cards are the core's own, new); the shared cards stay. The system
        folder is Bios/DC as long as the BIOS is in its dc/, where 0.1.0 had it."""
        self.n64_and_dc_card()
        opts = os.path.join(self.games, "PaperPlane", "core-options-DC.cfg")
        before = self.DC_OPTIONS.replace('reicast_per_content_vmus = "All VMUs"\n', "").replace(
            'reicast_enable_dsp = "disabled"', 'reicast_enable_dsp = "enabled"')
        write(opts, before)
        shared = os.path.join(self.games, "Bios", "DC", "dc")
        write(os.path.join(shared, "dc_boot.bin"), "bios")
        write(os.path.join(shared, "vmu_save_A1.bin"), "card A1")
        script = "wait\nwaitall\npress DOWN\npress DOWN\npress DOWN\npress A\nwait\npress A\nquit\n"
        words = os.path.join(self.tmp, "cmdline")
        write(words, "pp_bc=trial\n")  # an update's first start: nothing is moved yet
        r, args, first = self.launched(script, {"PP_CMDLINE": words})
        self.assertEqual(read(opts), before + 'reicast_per_content_vmus = "All VMUs"\n')
        saves = os.path.join(self.games, "Saves", "dreamcast")
        self.assertIn('system_directory = "%s/Bios/DC"\n' % self.games, first)
        self.assertIn('savefile_directory = "%s"\n' % saves, first)
        self.assertIn('savestate_directory = "%s/States/dreamcast/Flycast"\n' % self.games, first)
        self.assertEqual(os.listdir(saves), [])
        self.assertEqual(sorted(os.listdir(shared)), ["dc_boot.bin", "vmu_save_A1.bin"])
        write(opts, read(opts).replace('"All VMUs"', '"disabled"'))
        r, args, runtime = self.launched(script, {"PP_CMDLINE": words})
        self.assertEqual(read(opts), before + 'reicast_per_content_vmus = "All VMUs"\n')
        self.assertEqual(runtime, first)

    def test_dreamcast_settings_on_a_new_card(self):
        """A Dreamcast game on a card without its options file: written with PaperPlane's settings, the language
        English; RetroArch's threaded ALSA driver for this game only, in the launch's runtime file
        (src/core/systems.c pp_system_ra_settings), once."""
        self.n64_and_dc_card()
        r, args, runtime = self.launched("wait\nwaitall\npress DOWN\npress DOWN\npress DOWN\npress A\nwait\n"
                                         "press A\nquit\n")
        self.assertEqual(args[6:8], [os.path.join(self.cores, "flycastvl_libretro.so"),
                                     os.path.join(self.games, "Roms", "dreamcast", "Game.gdi")])
        self.assertEqual(read(os.path.join(self.games, "PaperPlane", "core-options-DC.cfg")), self.DC_OPTIONS)
        self.assertEqual(runtime.count("audio_driver"), 1)
        self.assertIn('audio_driver = "alsathread"\n', runtime)
        self.assertNotIn("audio_latency", runtime)
        self.assertEqual(os.listdir(os.path.join(self.games, "Saves", "dreamcast")), [])
        self.assertIn('system_directory = "%s/Bios"\n' % self.games, runtime)

    def test_no_core_for_a_system(self):
        self.games_in("GBA", "Game.gba")
        for core in ("gpsp", "mgba", "arq_gba"):
            os.unlink(os.path.join(self.cores, core + "_libretro.so"))
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nquit\n")
        self.assertIn("game_no_core system=GBA core=mgba_libretro.so", r.stdout)
        self.assertIn("host banner No core for this system: mgba_libretro.so\n", r.stdout)
        self.assertNotIn("game_launch", r.stdout)

    def test_a_power_tap_in_a_game_sleeps_and_a_hold_stops_it(self):
        """Sleep in a game for everyone (no word): the tap sleeps, the game carries on, a hold stops it."""
        self.games_in("GBA", "Game.gba")
        r = self.go("wait\nwaitall\npress A\nwait\npress A\ningame down POWER\ningame up POWER\n"
                    "ingame sleep 900\ningame down POWER\nsnap after\nquit\n",  # Power is ignored 0.7 s after a wake
                    env={"FAKE_RA_MODE": "wait", "PP_FAKE_SLEEP": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotIn("game_sleep_skipped", r.stdout)
        self.assertEqual(r.stdout.count("note host sleep"), 1)
        self.assertIn("sleep_enter reason=game ", r.stdout)
        self.assertIn("game_wake slept=1 ", r.stdout)
        self.assertIn("asking the game to stop: Power held", r.stdout)
        self.assertIn("game_exit rc=0", r.stdout)

    def test_volume_and_brightness_in_a_game(self):
        self.games_in("GBA", "Game.gba")
        r = self.go("wait\nwaitall\npress A\nwait\npress A\ningame down VOLUP\ningame up VOLUP\n"
                    "ingame down F\ningame down VOLUP\ningame up VOLUP\ningame up F\n"
                    "ingame down POWER\nquit\n", env={"FAKE_RA_MODE": "wait"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(self.bl_value("brightness"), BL_MAX * 8 // 10)
        self.assertIn("volume=15", read(os.path.join(self.games, "PaperPlane", "settings.txt")))

    def test_the_retroarch_rows(self):
        """Settings > Apps ends with the V4's two RetroArch rows and Input test; "Open RetroArch" runs RetroArch's own menu."""
        self.games_in("GBA", "Game.gba")
        r = self.go("wait\nwaitall\npress START\npress L1\npress UP\npress UP\nsnap reset-row\npress UP\nsnap ra-row\npress A\n"
                    "snap back\npress DOWN\npress A\nsnap reset\npress B\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("ra_menu_launch saved=0", r.stdout)
        args = read(os.path.join(self.run_dir, "ra-args")).split("\n")
        self.assertEqual(args[5:7], ["--menu", ""])
        # Notifications are retroarch.cfg's (on, as upstream): the runtime file leaves them alone.
        self.assertNotIn("video_font_enable", read(os.path.join(self.run_dir, "retroarch-runtime.cfg")))
        for name, png in (("ra-row", "21-settings-retroarch-row"), ("reset-row", "22-settings-reset-row"),
                          ("reset", "23-reset-dialog")):
            self.keep(name, png)
        with open(BIN, "rb") as fh:
            data = fh.read()
        for text in (b"Open RetroArch\0", b"Reset RetroArch\0", b"About\0"):
            self.assertIn(text, data)

    def test_no_text_menu_yet(self):
        """F+Start (Menu+Start) is PaperPlane's text menu on the V4; not on this platform yet (its fact
        PP_CAP_TEXT_MENU 0, built in: src/core/device_facts.h)."""
        r = self.go("wait\ndown F\npress START\nup F\nsnap s\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("menu_exit request=none", r.stdout)
        self.assertFalse(os.path.exists(self.request))
        # Every binary has the hint (no build switch) and the fact decides, so the built-in value's no-games footer is
        # the one drawn with PP_CAP_TEXT_MENU 0, not 1.
        r = self.go("wait\nsnap builtin\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        for value in ("0", "1"):
            r = self.go("wait\nsnap fact%s\nquit\n" % value, env=facts_env(self.tmp, "PP_CAP_TEXT_MENU='%s'\n" % value))
            self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.frame("builtin"), self.frame("fact0"))
        self.assertNotEqual(self.frame("builtin"), self.frame("fact1"))


# The facts file PaperPlane's builder writes for the RG SP (from devices/rg-sp/device.json, as image/common.py writes
# it). The menu reads the six PP_CAP_* keys, PP_GPU_MODULES and PP_RECORD_SUPPLIES (src/core/device_facts.h); the
# rest are the scripts'.
RG_SP_FACTS = """# Written by tools/build_image.py from devices/rg-sp/device.json. common.sh device_facts sources it
# after the first frame; values only, each checked against its key's pattern.
PP_DEVICE='rg-sp'
PP_TITLE='A10 MINI V4'
PP_INPUT_JOYPAD='gpio-keys-gamepad'
PP_INPUT_POWER='axp20x-pek'
PP_KEY_SELECT='704'
PP_RESTART_WORD='Restarting'
PP_LOADER_KIND='sha256'
PP_LOADER_SLOT_SECTOR=''
PP_CAP_SEQUENCE='1'
PP_SEQ_DIR='extlinux'
PP_RECORD_LIBPATH=''
PP_RECORD_REGULATORS='vdd-dram'
PP_RECORD_SUPPLIES=''
PP_RECORD_ALWAYS='stages entry backlight'
PP_GPU_MODULES='panfrost gpu_sched drm_shmem_helper'
PP_SLEEP_STUB_REGS='0x0700010c 0x07000110 0x07000114 0x07000118 0x0700011c 0x07000120 0x07000124 0x07000128 0x0700012c 0x07000130 0x07000134 0x07000138 0x0700013c'
PP_WIFI_HOST_NODE='soc/mmc@4021000'
PP_CAP_LID='1'
PP_CAP_JACK_SPEAKER='1'
PP_CAP_SLEEP_ON_CHARGER='1'
PP_CAP_READAHEAD='1'
PP_CAP_SPEAKER_WARMUP='1'
PP_CAP_TEXT_MENU='0'
"""


def facts_env(tmp, text):
    """A facts file for the host build ($PP_DEVICE_FACTS: src/core/device_facts.c)."""
    path = os.path.join(tmp, "paperplane-device")
    write(path, text)
    return {"PP_DEVICE_FACTS": path}


class TestResumeH700(Base):
    """Resume into game on the RG SP (test_menu.py TestResume has the rest, the code is shared): a hold in a game
    saves and powers off; the next start launches the game first, the GPU module waited for as at any launch; the
    Settings row after "Power button (hold)"."""

    def test_hold_then_the_next_start_resumes(self):
        self.games_in("GBA", "Game.gba")
        r = self.go("wait\nwaitall\npress A\nwait\npress A\ningame down POWER\nsleep 2000\nquit\n",
                    env={"FAKE_RA_MODE": "wait", "FAKE_RESUME": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("game_stop_poweroff reason=hold resume=1", r.stdout)
        self.assertRegex(r.stdout, r"resume_save result='ok bytes=14 raw=14 ms=1' rc=0 marker=1 ")
        self.assertIn("power_off reason=hold", r.stdout)
        self.assertEqual(self.bl_value("bl_power"), 4)
        # systems_ready: the start's end after the game; then a short window for a read-ahead that must not start.
        r = self.go("ingame sleep 300\nwaitlog systems_ready\nsleep 300\nquit\n", env={"FAKE_RA_MODE": ""})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        ev = [line.split()[1] for line in r.stdout.splitlines() if len(line.split()) > 1]
        order = ["first_frame", "resume_found", "resume_launch", "game_launch", "game_prepare", "game_exit",
                 "resume_state_removed", "systems_ready"]
        self.assertEqual([n for n in ev if n in order], order, r.stdout)
        self.assertRegex(r.stdout, r"game_prepare gpu=ready gpu_rc=0 ")  # started by the worker before the launch, waited for
        self.assertIn("load %s/PaperPlane/resume/game.state" % self.games, read(os.path.join(self.run_dir, "ra-args")))
        self.assertNotIn("readahead", r.stdout)  # not started on a resume boot: the game has read its files

    def test_the_picture_is_waited_for_inside_the_gpu_module_s_wait(self):
        # The RG SP's launch waits for the GPU's module anyway: the Resuming screen waits inside that wait for the
        # picture (a slow read here), so it is drawn with it, not later; no wait beyond the module's.
        self.games_in("GBA", "Game.gba")
        pic = os.path.join(self.tmp, "screen-in")
        with open(pic, "wb") as fh:
            fh.write(b"PPSC" + struct.pack("<HHHHIHHHH", 2, 1, 2, 2, 8, 720, 480, 720, 480) + struct.pack("<4H", 0xF800, 0x07E0, 0x001F, 0xFFFF))
        r = self.go("wait\nwaitall\npress A\nwait\npress A\ningame down POWER\nsleep 2000\nquit\n",
                    env={"FAKE_RA_MODE": "wait", "FAKE_RESUME": "1", "FAKE_SCREEN_FILE": pic})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        modprobe = os.path.join(self.run_dir, "fake-modprobe")  # the GPU's module: 1 s
        write(modprobe, "#!/bin/sh\nsleep 1\nexit 0\n")
        os.chmod(modprobe, 0o755)
        env = {"PP_GPU_MODPROBE": modprobe, "FAKE_RA_MODE": "", "PP_FAKE_SCREEN_MS": "300"}
        r = self.go("ingame sleep 300\nwaitlog systems_ready\nquit\n", env=env)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertRegex(r.stdout, r"game_launch .* resume=1 screen=ready\n")
        self.assertNotIn("resume_screen_late", r.stdout)
        self.assertLess(r.stdout.index("resume_screen_read ok=1 w=2 h=2 shown=720x480 in=720x480"), r.stdout.index("game_launch"))
        self.assertLess(r.stdout.index("game_launch"), r.stdout.index("game_prepare"))
        self.assertEqual(frames_to_png.load(os.path.join(self.frames, "launching.fb"))[(10 * 720 + 10) * 4:(10 * 720 + 10) * 4 + 3],
                         bytes((0, 0, 255 * 77 // 256)))  # the top left pixel, red, darkened: BGRX

    def test_the_row_after_the_screensavers(self):
        r = self.go("waitall\npress START\n" + "press DOWN\n" * 7 + "press RIGHT\nwaitlog settings_saved\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertGreaterEqual(at_ms(r.stdout, "settings_saved") - at_ms(r.stdout, "host settings_rows"), 1500)  # the debounce
        self.assertTrue(read(os.path.join(self.games, "PaperPlane", "settings.txt")).endswith("resume_game=off\ngame_switcher=on\nbutton_sounds=on\nlanguage=en\nscreensaver_s=120\nscreensaver_sound=0\nbt_volume=10\nupdate_channel=stable\nfocus=off\nmenu_controls=on\ntap_to_power=on\n"))


# PaperPlane's pphold as a stand-in: logs its argument, exits $FAKE_PPHOLD_RC (0 without it).
FAKE_PPHOLD = """#!/bin/sh
printf '%s\\n' "$*" >>"$PAPERPLANE_RUN/pphold.calls"
exit ${FAKE_PPHOLD_RC:-0}
"""


class TestTapToPower(Base):
    """Settings > General > Power management > Tap to power (src/features/power_hold.h): right under "Power button (hold)" on an image with
    PaperPlane's pphold and a device whose facts give the power chip's factory hold; On by default and for a settings
    file from before it; a change runs pphold at once with 128 ms (On) or the factory hold (Off), on the worker."""

    def setUp(self):
        super().setUp()
        self.pphold = os.path.join(self.tmp, "pphold")
        exec_cache.install(self.pphold, FAKE_PPHOLD)
        self.calls = os.path.join(self.run_dir, "pphold.calls")

    def rows(self, out):
        import test_menu
        return test_menu.settings_rows(out)

    def open_row(self, env=None):
        """Settings opened, then down to Tap to power: (the script so far, the rows)."""
        r = self.go("waitall\npress START\nwaitlog host settings_rows\nquit\n", env=dict(env or {}, PP_PPHOLD=self.pphold))
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        rows = self.rows(r.stdout)
        self.assertIn("tap-to-power", rows)
        import test_menu
        return "waitall\npress START\nwaitlog host settings_rows\n" + test_menu.to_setting(rows, "tap-to-power"), rows

    def written(self):
        return read(self.calls).splitlines() if os.path.exists(self.calls) else []

    def test_under_power_button_on_by_default_and_written_on_change(self):
        script, rows = self.open_row()
        self.assertEqual(rows[rows.index("power-button") + 1], "tap-to-power")
        self.assertEqual(self.written(), [], "nothing written when Settings opens")
        r = self.go(script + "waitlog host settings_hint Turns on with a short press\n"
                    "press RIGHT\nwaitlog power_hold ms=1000 rc=0\npress LEFT\nwaitlog power_hold ms=128 rc=0\n"
                    "press RIGHT\nwaitlog power_hold ms=1000 rc=0\nwaitlog settings_saved\nquit\n", env={"PP_PPHOLD": self.pphold})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(self.written(), ["1000", "128", "1000"])
        self.assertIn("\ntap_to_power=off\n", read(os.path.join(self.games, "PaperPlane", "settings.txt")))

    def test_a_file_from_before_the_setting_has_it_on(self):
        script, _rows = self.open_row()
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), "volume=5\npower_button=off\n")
        r = self.go(script + "press RIGHT\nwaitlog power_hold ms=1000\nquit\n", env={"PP_PPHOLD": self.pphold})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(self.written(), ["1000"])
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), "volume=5\ntap_to_power=off\n")
        r = self.go(script + "press RIGHT\nwaitlog power_hold ms=128\nquit\n", env={"PP_PPHOLD": self.pphold})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(self.written(), ["1000", "128"])

    def test_off_is_the_devices_factory_hold(self):
        env = facts_env(self.tmp, "PP_POWER_ON_HOLD_MS='2000'\n")
        script, _rows = self.open_row(env)
        r = self.go(script + "press RIGHT\nwaitlog power_hold ms=2000 rc=0\nquit\n", env=dict(env, PP_PPHOLD=self.pphold))
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(self.written(), ["2000"])

    def test_a_failing_writer_is_logged_and_the_setting_kept(self):
        script, _rows = self.open_row()
        r = self.go(script + "press RIGHT\nwaitlog power_hold ms=1000 rc=1\nwaitlog settings_saved\nquit\n",
                    env={"PP_PPHOLD": self.pphold, "FAKE_PPHOLD_RC": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("\ntap_to_power=off\n", read(os.path.join(self.games, "PaperPlane", "settings.txt")))

    def test_the_hint_in_each_language(self):
        import test_menu
        script, _rows = self.open_row()
        for lang, hint in (("es", "Se enciende con una pulsación corta"), ("pt", "Liga com um toque curto"),
                           ("zh", "短按即可开机")):
            with self.subTest(lang=lang):
                write(os.path.join(self.games, "PaperPlane", "settings.txt"), f"language={lang}\n")
                r = self.go(script + f"waitlog host settings_hint {hint}\nquit\n",
                            env={"PP_PPHOLD": self.pphold, "PP_LANG_DIR": test_menu.LANG_DIR,
                                 "PP_CJK_FONT": test_menu.CJK_FONT, "PP_FONT_DIR": test_menu.FONT_DIR})
                self.assertEqual(r.returncode, 0, r.stderr + r.stdout)

    def test_no_row_without_pphold_or_a_factory_hold(self):
        for env in ({}, dict(facts_env(self.tmp, "PP_POWER_ON_HOLD_MS=''\n"), PP_PPHOLD=self.pphold)):
            with self.subTest(env=sorted(env)):
                r = self.go("waitall\npress START\nwaitlog host settings_rows\nquit\n", env=env)
                self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
                rows = self.rows(r.stdout)
                self.assertIn("power-button", rows)
                self.assertNotIn("tap-to-power", rows)
        self.assertEqual(self.written(), [])


class TestDeviceFacts(Base):
    """The device's facts (src/core/device_facts.h), read after the first frame; on the host from $PP_DEVICE_FACTS.
    A missing file, key or bad value is this platform's built-in value, so the RG SP keeps its built-in behaviour;
    each capability at 0 turns its feature off."""

    # With the capabilities on: each step waits for what it causes (the mixer's writes: the start's, then the
    # jack's). With them off nothing comes: short windows in which nothing may happen.
    SCRIPT_ON = "wait\nwaitall\nwaitlog readahead end\nwaitlines 1 {mixer}\njack 1\nwaitlines 2 {mixer}\nlid 1\nwaitlog lid closed\nquit\n"
    SCRIPT_OFF = "wait\nwaitall\nsleep 300\njack 1\nsleep 100\nlid 1\nsleep 300\nquit\n"

    def run_with(self, env, script):
        mixer = os.path.join(self.tmp, "mixer")
        if os.path.exists(mixer):
            os.unlink(mixer)
        write(self.lid, "0\n")
        r = self.go(script.format(mixer=mixer), env=dict(env, PP_FAKE_JACK="0", PP_FAKE_MIXER=mixer))
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        return r.stdout, read(mixer) if os.path.exists(mixer) else None

    def test_no_file_a_missing_key_or_a_bad_line_is_the_built_in_value(self):
        bad = ("PP_CAP_LID=0\nPP_CAP_LID='2'\nPP_CAP_JACK_SPEAKER='0' \n PP_CAP_READAHEAD='0'\nPP_GPU_MODULES='a  b'\n"
               "PP_RECORD_SUPPLIES='battery'\nPP_CAP_SPEAKER_WARMUP=\"0\"\nPP_CAP_TEXT_MENU='yes'\ngarbage\n")
        for name, env in (("unset", {}), ("missing", {"PP_DEVICE_FACTS": os.path.join(self.tmp, "none")}),
                          ("rg-sp", facts_env(self.tmp, RG_SP_FACTS)), ("bad", facts_env(self.tmp, bad)),
                          ("empty", facts_env(self.tmp, ""))):
            out, mixer = self.run_with(env, self.SCRIPT_ON)
            self.assertIn("jack headphones=0\n", out, name)
            self.assertIn("jack headphones=1\n", out, name)
            self.assertEqual(mixer, "Speaker Switch=1\nSpeaker Switch=0\n", name)
            self.assertIn(" lid closed\n", out, name)
            self.assertIn("gpu_module name=panfrost rc=0 ", out, name)
            self.assertIn(" readahead end ", out, name)
            self.assertIn("power_supplies found=", out, name)

    def test_each_capability_off(self):
        """The RG SP's file with every capability at 0, no GPU module and the fixed supply files: no
        jack (a node there, headphones in: nothing looked at, Speaker Switch never written), no lid,
        no read-ahead, no GPU module and no wait for it, the supplies by their fixed names; the text
        menu on."""
        off = RG_SP_FACTS + ("PP_CAP_LID='0'\nPP_CAP_JACK_SPEAKER='0'\nPP_CAP_READAHEAD='0'\nPP_CAP_SPEAKER_WARMUP='0'\n"
                             "PP_CAP_TEXT_MENU='1'\nPP_GPU_MODULES=''\nPP_RECORD_SUPPLIES='battery/capacity battery/status "
                             "battery/voltage_now usb/online ac/online'\n")
        env = facts_env(self.tmp, off)
        out, mixer = self.run_with(dict(env, PP_FAKE_JACK="1"), self.SCRIPT_OFF)
        for word in (" jack ", "speaker_switch", " lid", "lid_switch", "lid_sync", "sleep_enter", " readahead ",
                     "gpu_module", "power_supplies"):
            self.assertNotIn(word, out)
        self.assertIsNone(mixer)
        self.assertIn("battery_first pct=67 status=discharging ac=-1 usb=-1", out)  # battery/: the fixed names
        self.games_in("GBA", "Game.gba")
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n", env=env)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("game_launch ", r.stdout)
        self.assertNotIn("gpu_module", r.stdout)
        self.assertNotIn("game_prepare", r.stdout)
        self.assertNotIn(" readahead ", r.stdout)
        r = self.go("wait\ndown F\npress START\n", env=env)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(read(self.request).strip(), "menu")


class TestPower(Base):
    def test_power_off_writes_the_request_after_the_settings_are_saved(self):
        r = self.go("wait\npress VOLUP\ndown POWER\nsleep 1100\nup POWER\npress A\nquit\n")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual(read(self.request), "poweroff\n")  # PaperPlane's frontend_request
        self.assertIn("volume=15", read(os.path.join(self.games, "PaperPlane", "settings.txt")))
        out = r.stdout
        self.assertLess(out.index("menu_exit request=poweroff"), out.index("host request poweroff"))

    def test_x_in_the_power_dialog_restarts(self):
        """X asks PaperPlane for a reboot after the settings are saved, with "Restarting..." on screen as
        "Powering off..." is."""
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), "power_button=ask\n")
        r = self.go("wait\npress VOLUP\ndown POWER\nsleep 1100\nup POWER\nsnap power\npress X\nquit\n")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual(read(self.request), "reboot\n")  # PaperPlane's frontend_request, as boot.sh reads it
        self.assertIn("volume=15", read(os.path.join(self.games, "PaperPlane", "settings.txt")))
        out = r.stdout
        self.assertIn("restart reason=button", out)
        self.assertNotIn("power_off reason=", out)
        self.assertLess(out.index("menu_exit request=reboot"), out.index("host request reboot"))
        self.keep("power", "15-power-off-dialog")
        self.keep("restart", "20-restarting")
        # The dialog's line and the screen's word; the title as before.
        with open(BIN, "rb") as fh:
            data = fh.read()
        self.assertIn(b"A Yes     X Restart     B No\0", data)
        self.assertIn(b"Restarting...\0", data)
        self.assertIn(b"Power off?\0", data)
        # As the power-off screen: the title bar and the footer bar.
        a = self.frame("restart")
        self.assertEqual(self.pixel(a, 3, 10), BAR)
        self.assertEqual(self.pixel(a, 3, H - 10), BAR)

    def test_b_still_closes_the_dialog_and_a_still_powers_off(self):
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), "power_button=ask\n")
        r = self.go("wait\ndown POWER\nsleep 1100\nup POWER\npress B\nquit\n")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertFalse(os.path.exists(self.request))
        r = self.go("wait\ndown POWER\nsleep 1100\nup POWER\npress A\nquit\n")
        self.assertEqual(read(self.request), "poweroff\n")

    def test_hwtest_off_by_default(self):
        r = self.go("wait\ndown F\npress VOLUP\nup F\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertNotIn("hwtest", r.stdout)
        self.assertNotIn("light_set", r.stdout)

    def test_hwtest_logs_every_light_write(self):
        """pp_hwtest=1 (the host reads it from the environment, as pp_cmdline_word): each write
        logged with its raw value. Nothing else on screen changes."""
        r = self.go("wait\nwaitlog hwtest on=1\ndown F\npress VOLUP\nup F\nwaitlog light_set\nsnap t\nquit\n", env={"pp_hwtest": "1"})
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("hwtest on=1", r.stdout)
        self.assertIn("light_set level=8 raw=%d\n" % (BL_MAX * 8 // 10), r.stdout)
        self.assertLess(r.stdout.index("first_frame "), r.stdout.index("hwtest on=1"))  # after the first frame
        r2 = self.go("wait\ndown F\npress VOLUP\nup F\nsnap t2\nquit\n", env={"pp_hwtest": "0"})
        self.assertNotIn("light_set", r2.stdout)

    def test_volume_is_kept_and_nothing_is_written(self):
        r = self.go("wait\npress VOLUP\npress VOLUP\nquit\n")  # the exit's save writes the file
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertNotIn("host volume", r.stdout)
        self.assertNotIn("host audio_setup", r.stdout)
        self.assertIn("volume=16", read(os.path.join(self.games, "PaperPlane", "settings.txt")))


class TestLight(Base):
    def test_levels_follow_max_brightness(self):
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), "brightness=1\n")
        r = self.go("wait\ndown F\npress VOLUP\nup F\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.bl_value("brightness"), BL_MAX * 2 // 10)
        write(os.path.join(self.bl, "max_brightness"), "160\n")  # another range: read each time
        r = self.go("wait\ndown F\npress VOLUP\nup F\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.bl_value("brightness"), 160 * 3 // 10)

    def test_sleep_turns_the_light_off_and_the_wake_on(self):
        r = self.go("wait\npress POWER\nwaitsleep 1\nwaitlog sleep_wake\nquit\n", env={"PP_FAKE_SLEEP": "1"})
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("host sleep", r.stdout)
        self.assertIn("screen_on reason=wake", r.stdout)
        self.assertEqual(self.bl_value("bl_power"), 0)
        r = self.go("wait\npress POWER\nwaitlog sleep_fallback\nquit\n")  # the kernel refuses: the screen stays off
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("sleep_fallback screen_off", r.stdout)
        self.assertEqual(self.bl_value("bl_power"), 4)


class TestSupplies(Base):
    def test_found_by_type(self):
        power_supply(self.sysfs, pct=55, status="Charging", usb=1)
        r = self.go("wait\nwaitlog battery_first\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertRegex(r.stdout, r"power_supplies found=\S*battery:Battery\S* battery=battery usb=test-usb mains=none")
        self.assertIn("battery_first pct=55 status=charging ac=-1 usb=1", r.stdout)

    def test_no_charger_found_the_status_decides(self):
        power_supply(self.sysfs, pct=40, status="Discharging", usb_name=None)
        r = self.go("wait\nwaitlog battery_first\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("usb=none mains=none", r.stdout)
        self.assertIn("battery_first pct=40 status=discharging ac=-1 usb=-1", r.stdout)


class TestLid(Base):
    def test_closed_lid_sleeps(self):
        write(self.lid, "1\n")
        r = self.go("wait\nwaitlog lid still_closed giving_up=10\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout
        self.assertIn("lid closed", out)
        self.assertIn("sleep_enter reason=lid", out)
        self.assertIn("host sleep", out)
        self.assertEqual(self.bl_value("bl_power"), 4)

    def test_still_closed_after_a_wake_sleeps_again(self):
        write(self.lid, "1\n")
        r = self.go("wait\nwaitlog lid still_closed giving_up=10\nquit\n", env={"PP_FAKE_SLEEP": "other"})  # every sleep wakes at once
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout
        self.assertGreaterEqual(out.count("sleep_enter reason=lid"), 2)
        self.assertIn("lid still_closed", out)
        self.assertIn("lid still_closed giving_up=10", out)
        self.assertNotIn("screen_on reason=wake", out)

    def test_closed_on_the_charger_sleeps(self):
        """On the charger too a closed lid sleeps, not only the screen off."""
        power_supply(self.sysfs, status="Charging", usb=1)
        write(self.lid, "1\n")
        r = self.go("wait\nwaitlog lid still_closed giving_up=10\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("sleep_enter reason=lid", r.stdout)
        self.assertIn("host sleep", r.stdout)
        self.assertNotIn("screen_off reason=lid", r.stdout)
        self.assertEqual(self.bl_value("bl_power"), 4)

    def test_opening_the_lid_turns_the_screen_on(self):
        power_supply(self.sysfs, status="Charging", usb=1)
        write(self.lid, "1\n")
        # Opened once the closed lid has had its turn (its sleeps given up), not at a fixed time that a slow start can
        # pass first.
        r = self.go("wait\nwaitlog lid still_closed giving_up=10\nlid 0\nwaitlog screen_on reason=lid\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout
        self.assertLess(out.index("lid closed"), out.index("lid open"))
        self.assertIn("screen_on reason=lid", out)
        self.assertEqual(self.bl_value("bl_power"), 0)


class TestSpeaker(Base):
    """Speaker Switch from the headphone jack (src/chip/h700/kernel_h700_mainline.h): off while headphones are
    in, on while out; at the set-up and at every change, in the menu and during a game. The jack is
    the script's (input_fake.c), the control a line in PP_FAKE_MIXER."""

    def mixer(self):
        path = os.path.join(self.tmp, "mixer")
        return path, {"PP_FAKE_MIXER": path}

    def test_in_the_menu_and_during_a_game(self):
        self.games_in("GBA", "Game.gba")
        path, env = self.mixer()
        # The game ends by itself after about 1.3 s (a Power hold in a game now powers off: resume into game).
        env.update(PP_FAKE_JACK="0", FAKE_RA_MODE="wait", FAKE_RA_WAIT="60", FAKE_RA_END_RC="0")
        r = self.go("wait\nwaitall\njack 1\nwaitlog speaker_switch on=0 why=jack\npress A\nwait\npress A\ningame jack 0\n"
                    "ingame waitlog speaker_switch on=1 why=jack\ningame jack 1\ningame waitlog speaker_switch on=0 why=jack\n"
                    "waitlog menu_back\njack 0\nwaitlog speaker_switch on=1 why=jack\nquit\n", env=env)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        lines = [l.split(" ", 1)[1] for l in out.splitlines() if " speaker_switch " in l or " jack " in l
                 or " game_launch " in l or " game_exit " in l]
        want = ["jack headphones=0", "speaker_switch on=1 why=start rc=0", "jack headphones=1",
                "speaker_switch on=0 why=jack rc=0", "game_launch", "jack headphones=0", "speaker_switch on=1 why=jack rc=0",
                "jack headphones=1", "speaker_switch on=0 why=jack rc=0", "game_exit", "jack headphones=0",
                "speaker_switch on=1 why=jack rc=0"]
        got = [l if l.startswith("jack") else " ".join(w for w in l.split() if not w.startswith("ms=")) for l in lines]
        got = [g.split()[0] if g.startswith("game_") else g for g in got]
        # The set-up and the jack's first state may come in either order (the worker and the input
        # devices start together): the start's write follows whichever is second.
        if got[:2] == ["speaker_switch on=1 why=start rc=0", "jack headphones=0"]:
            got[:2] = got[1::-1]
        self.assertEqual(got, want, out)
        self.assertEqual(read(path), "Speaker Switch=1\nSpeaker Switch=0\nSpeaker Switch=1\nSpeaker Switch=0\n"
                                     "Speaker Switch=1\n")

    def test_no_jack_nothing_written(self):
        path, env = self.mixer()
        r = self.go("wait\nwaitlog hardware_setup\nquit\n", env=env)  # the set-up is where a first write would be
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertNotIn("speaker_switch", r.stdout)
        self.assertFalse(os.path.exists(path))

    def test_a_failed_write_is_logged_and_the_menu_goes_on(self):
        r = self.go("wait\nwaitlog speaker_switch on=0 why=start\njack 0\nwaitlog speaker_switch on=1 why=jack\npress START\nsnap settings\nquit\n",
                    env={"PP_FAKE_JACK": "1"})
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("speaker_switch on=0 why=start rc=-19 ms=", r.stdout)
        self.assertIn("speaker_switch on=1 why=jack rc=-19 ms=", r.stdout)
        self.assertTrue(os.path.exists(os.path.join(self.frames, "settings.fb")))


class TestReadahead(Base):
    """The read-ahead for the first game (src/core/readahead.h), with a stand-in image under
    PP_READAHEAD_ROOT. No fixed wait after the first frame or a wake, and keys never hold it; no quiet
    time after the menu's card work, and pictures and clips never hold it."""

    def image(self, gallium_mb=1):
        root = os.path.join(self.tmp, "image")
        lib = os.path.join(root, "usr", "lib", "aarch64-linux-gnu")
        sizes = {}
        for name in ("ld-linux-aarch64.so.1", "libasound.so.2", "libgbm.so.1", "libdrm.so.2", "libGLESv2.so.2",
                     "libEGL.so.1", "libGLdispatch.so.0", "libEGL_mesa.so.0", "libstdc++.so.6", "libm.so.6", "libmvec.so.1", "libgcc_s.so.1", "libc.so.6",
                     "libz.so.1", "gbm/dri_gbm.so", "libgallium-26.2.4.so"):
            sizes[os.path.join(lib, name)] = gallium_mb << 20 if name.startswith("libgallium") else 50000
        for rel, n in (("etc/asound.conf", 979), ("usr/share/alsa/alsa.conf", 10117), ("frontend/retroarch.cfg", 6713),
                       ("frontend/retroarch-protected.cfg", 2293)):
            sizes[os.path.join(root, rel)] = n
        for path, n in sizes.items():
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "wb") as fh:
                fh.truncate(n)
        total = sum(sizes.values()) + os.path.getsize(self.ra)
        env = {"PP_READAHEAD_ROOT": root,
               "PP_RETROARCH_CFG": os.path.join(root, "frontend", "retroarch.cfg"),
               "PP_RETROARCH_PROTECTED": os.path.join(root, "frontend", "retroarch-protected.cfg")}
        return env, len(sizes) + 1, total

    def test_starts_at_once_after_the_gpu_module(self):
        """No fixed wait after the first frame: right after the sound set-up, the GPU module and the
        worker's start-up reads (the lists), with no quiet time after those."""
        self.games_in("GBA", "Game.gba")
        self.games_in("NES", "Game.nes")
        env, files, total = self.image()
        r = self.go("wait\nwaitlog readahead end\nquit\n", env=env)
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout
        self.assertIn("readahead start files=%d bytes=%d cached=-1 missing=0 " % (files, total), out)
        self.assertRegex(out, r"readahead end files=%d bytes=%d ms=\d+ read_ms=\d+ stopped=done restarts=0 "
                              r"bytes_after_restart=- start_ms=\d+ end_ms=\d+ pauses=\d+ paused_ms=\d+ launch_wait_ms=- launch_wait_bytes=-\n" % (files, total))
        start = out.index("readahead start ")
        self.assertLess(out.index("hardware_setup "), start)
        self.assertLess(out.index("gpu_module "), start)
        self.assertLess(out.rindex("folder_read "), start)  # the worker's lists first
        # "At once": on the gpu_module event (the order above); the host's clock decides nothing.
        self.assertNotIn("readahead pause", out)
        self.assertNotIn("readahead skip", out)

    def test_keys_do_not_pause_it(self):
        """Presses and a held key (repeating) while it reads: no pause, the keys are handled as
        before (key_to_screen is still logged)."""
        env, files, total = self.image(gallium_mb=32)
        env["PP_RA_DELAY_US"] = "5000"  # 256 pieces, 1.3 s
        r = self.go("wait\nwaitlog readahead start\npress DOWN\nsleep 100\npress DOWN\ndown DOWN\nsleep 700\nup DOWN\n"
                    "waitlog readahead end\nquit\n", env=env)
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout
        # No pause for the keys. One for the worker's card work (reason=card: the first log flush, 2 s in) can come
        # when a busy host makes the read last past it.
        self.assertEqual(re.findall(r"readahead pause reason=(?!card\b)\S+", out), [], out)
        self.assertLess(out.index("readahead start "), out.index("first_key "))
        self.assertLess(out.index("first_key "), out.index("readahead end "))  # the keys came while it read
        self.assertRegex(out, r"readahead end files=%d bytes=%d ms=\d+ read_ms=\d+ stopped=done restarts=0 "
                              r"bytes_after_restart=- start_ms=\d+ end_ms=\d+ pauses=\d+ paused_ms=\d+ launch_wait_ms=- launch_wait_bytes=-\n" % (files, total))
        self.assertRegex(out, r"key_to_screen max_ms=\d+ keys=\d+ at=menu_exit")

    def test_files_work_pauses_it(self):
        """Files' own card work (a copy, here, slowed to about 0.5 s) pauses it like the worker's; it
        goes on as soon as the work ends (no quiet time)."""
        self.games_in("GBA", "Game.gba")
        write(os.path.join(self.games, "Inbox", "Big.gba"), "m" * 4500000)
        env, files, total = self.image(gallium_mb=64)
        env.update(PP_RA_DELAY_US="5000", PP_FAKE_COPY_DELAY_US="100000", PP_FAKE_FREE_BYTES=str(12 * 1024 ** 3))
        r = self.go("waitall\nwaitlog readahead start\n" + FILES_OPEN[len("waitall\n"):] + TO_INBOX + "press Y\npress A\n" +
                    INBOX_TO_GBA + "press START\nsleep 200\nwaitfiles\npress B\nwaitlog readahead end\nquit\n", env=env)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertRegex(out, r"files_copy path=Inbox/Big.gba .* result=ok")
        self.assertLess(out.index("readahead start "), out.index("files_screen open"))
        lines = out.splitlines()
        copied = [int(l.split()[0]) for l in lines if " files_copy " in l][0]
        resumes = [(int(l.split()[0]), int(l.split("paused_ms=")[1].split()[0])) for l in lines
                   if " readahead resume reason=files " in l]
        after = [t for t, _ in resumes if t >= copied]
        self.assertTrue(after, out)
        self.assertLess(after[0] - copied, 1000)  # bound: at once after the copy, not at the next second's check
        self.assertGreaterEqual(max(p for _, p in resumes), 400)  # held through the copy
        self.assertRegex(out, r"readahead end files=%d bytes=%d ms=\d+ read_ms=\d+ stopped=done restarts=0 "
                              r"bytes_after_restart=- start_ms=\d+ end_ms=\d+ pauses=\d+ paused_ms=\d+ launch_wait_ms=- launch_wait_bytes=-\n" % (files, total))
        end = re.search(r"readahead end .* pauses=(\d+) paused_ms=(\d+) launch_wait_ms=- launch_wait_bytes=-\n", out)
        every = [int(l.split("paused_ms=")[1].split()[0]) for l in lines if " readahead resume " in l]
        self.assertEqual(int(end.group(1)), len(every))  # Files' and the worker's (a log write, a save)
        self.assertGreaterEqual(int(end.group(2)), sum(every))

    def test_a_launch_stops_it(self):
        self.games_in("GBA", "Game.gba")
        env, files, total = self.image(gallium_mb=64)
        env["PP_RA_DELAY_US"] = "5000"
        r = self.go("wait\nwaitall\npress A\nwait\nsleep 900\npress A\nwaitlog menu_back\nquit\n", env=env)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertIn("readahead start ", out)
        end = out.index("readahead end ")
        self.assertLess(out.index("readahead start "), end)
        self.assertIn(" stopped=launch restarts=0 bytes_after_restart=- start_ms=", out[end:end + 200])
        self.assertLess(end, out.index("game_exit "))
        # Stopped at the hand-over: after the launch's own lines, with the wait at the end.
        self.assertLess(out.index("game_prepare "), end)
        self.assertRegex(out[end:], r"^readahead end .* paused_ms=\d+ launch_wait_ms=\d+ launch_wait_bytes=\d+\n")
        read_bytes = int(out[end:].split("bytes=")[1].split()[0])
        self.assertLess(read_bytes, total)
        self.assertEqual(out.count("readahead end "), 1)  # once a boot: not again after the game
        self.assertIn("game_prepare gpu=ready ", out)

    def test_a_sleep_holds_it_and_it_carries_on_after_the_wake(self):
        """A sleep does not end it: held from the sleep's start, then, as soon as the menu is back
        after the wake (no fixed wait), on from where it was; the restart and the bytes
        read before and after it in the lines."""
        env, files, total = self.image(gallium_mb=32)
        env.update(PP_RA_DELAY_US="5000", PP_FAKE_SLEEP="1")  # 256 pieces, 1.3 s
        r = self.go("wait\nsleep 500\npress POWER\nwaitsleep 1\nwaitlog readahead end\nquit\n", env=env)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertNotIn("stopped=sleep", out)
        self.assertNotIn("readahead pause reason=wake", out)
        start, restart = out.index("readahead start "), out.index("readahead restart ")
        self.assertLess(start, out.index("sleep_enter "))
        self.assertLess(out.index("sleep_wake "), restart)
        before = int(out[restart:].split("bytes_before=")[1].split()[0])
        self.assertIn("readahead restart after=sleep sleeps=1 bytes_before=%d paused_ms=" % before, out)
        self.assertGreater(before, 0)
        self.assertLess(before, total)
        self.assertRegex(out, r"readahead end files=%d bytes=%d ms=\d+ read_ms=\d+ stopped=done restarts=1 "
                              r"bytes_after_restart=%d start_ms=\d+ end_ms=\d+ pauses=\d+ paused_ms=\d+ launch_wait_ms=- launch_wait_bytes=-\n" % (files, total, total - before))
        # Held across the sleep (nothing read between its start and the restart), and on again at once.
        wake_ms = int([l for l in out.splitlines() if " sleep_wake " in l][0].split()[0])
        restart_ms = int([l for l in out.splitlines() if "readahead restart " in l][0].split()[0])
        self.assertLessEqual(wake_ms, restart_ms)  # after the wake (the order above); no host-clock margin
        self.assertEqual(out.count("readahead start "), 1)

    def test_a_sleep_before_it_began_only_puts_the_start_later(self):
        """A sleep while it still waits for the GPU's module (a stand-in that takes 1 s): it starts
        after the wake, with no restart."""
        env, files, total = self.image()
        env["PP_FAKE_SLEEP"] = "1"
        path = os.path.join(self.run_dir, "fake-modprobe")
        write(path, "#!/bin/sh\nsleep 1\nexit 0\n")
        os.chmod(path, 0o755)
        env["PP_GPU_MODPROBE"] = path
        r = self.go("wait\npress POWER\nwaitsleep 1\nwaitlog readahead end\nquit\n", env=env)
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout
        self.assertLess(out.index("sleep_wake "), out.index("readahead start "))
        self.assertNotIn("readahead restart", out)
        self.assertRegex(out, r"readahead end files=%d bytes=%d ms=\d+ read_ms=\d+ stopped=done restarts=0 "
                              r"bytes_after_restart=- start_ms=\d+ end_ms=\d+ pauses=\d+ paused_ms=\d+ launch_wait_ms=- launch_wait_bytes=-\n" % (files, total))


def events_of(out, *names):
    """The lines whose event is one of names, without the ms prefix."""
    return [l.split(" ", 1)[1] for l in out.splitlines() if len(l.split()) > 1 and l.split()[1] in names]


class Sleepy(Base):
    """Stand-ins for what the sleep lines read (src/chip/h700/sleep_h700.h): wakeup sources, suspend counts,
    the battery's current, rtc1."""

    def setUp(self):
        super().setUp()
        write(os.path.join(self.sysfs, "class", "power_supply", "battery", "current_now"), "376000\n")
        stats = os.path.join(self.sysfs, "power", "suspend_stats")
        for name, v in (("success", "3"), ("fail", "1"), ("last_failed_dev", ""), ("last_failed_step", "suspend noirq")):
            write(os.path.join(stats, name), v + "\n")
        for d, name in (("wakeup0", "axp20x-pek"), ("wakeup1", "gpio-keys lid"), ("wakeup2", "7000000.rtc")):
            for f, v in (("name", name), ("event_count", "4"), ("wakeup_count", "1")):
                write(os.path.join(self.sysfs, "class", "wakeup", d, f), v + "\n")
        self.rtc1 = os.path.join(self.sysfs, "class", "rtc", "rtc1")
        write(os.path.join(self.rtc1, "since_epoch"), "5000\n")
        write(os.path.join(self.rtc1, "wakealarm"), "\n")


class TestLidAfterWake(Sleepy):
    """The lid state put right after every sleep: a second close soon
    after a wake sleeps again; every lid event logged before it is acted on."""

    def test_close_open_wakes_then_a_quick_close_sleeps_again(self):
        r = self.go("wait\nlid 1\nwaitsleep 1\nwaitlog sleep_wake\nlid 1\nwaitsleep 2\nwaitlog sleep_wake\nquit\n", env={"PP_FAKE_SLEEP": "lid"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertEqual(out.count("sleep_enter reason=lid"), 2, out)
        ev = events_of(out, "lid_event", "lid_sync", "sleep_enter", "sleep_woke", "sleep_wake", "screen_on")
        short = [e.split()[0] + (" " + " ".join(e.split()[1:4]) if e.startswith("lid") else "") for e in ev]
        want = ["lid_event value=1 g_lid=0 acted=sleep", "sleep_enter", "lid_event value=0 g_lid=1 acted=none",
                "lid_sync before=1 after=0", "screen_on", "sleep_woke", "sleep_wake",
                "lid_event value=1 g_lid=0 acted=sleep", "sleep_enter"]
        self.assertEqual(short[:9], want, "\n".join(ev))
        self.assertIn("lid_event value=0 g_lid=1 acted=none flushed=1", out)  # the opening, dropped by the flush
        self.assertNotRegex(out, r"lid_event value=1 g_lid=1 acted=none\n")  # the fault the reader flags

    def test_a_power_wake_with_the_lid_closed_sleeps_again_then_the_lid_wakes(self):
        r = self.go("wait\nlid 1\nwaitsleep 2\nwaitlog sleep_wake\nlid 1\nwaitsleep 3\nwaitlog sleep_wake\nquit\n", env={"PP_FAKE_SLEEP": "1,lid"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        ev = [e for e in events_of(out, "lid_sync", "sleep_woke", "lid", "sleep_enter", "lid_event")]
        flat = "\n".join(ev)
        self.assertRegex(flat, r"sleep_enter reason=lid .*\nlid_sync before=1 after=1\nsleep_woke by=power .*\nlid still_closed\n"
                               r"sleep_enter reason=lid .*\n(lid_event value=0 g_lid=1 acted=none flushed=1\n)+"
                               r"lid_sync before=1 after=0\nsleep_woke by=other .*\nlid_event value=1 g_lid=0 acted=sleep\n"
                               r"lid closed\nsleep_enter reason=lid ")
        self.assertEqual(out.count("screen_on reason=wake"), 2)

    def test_a_refused_sleep_is_synced_too(self):
        r = self.go("wait\nlid 1\nwaitlog sleep_fallback\nquit\n")  # no PP_FAKE_SLEEP: the kernel refuses
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertRegex(r.stdout, r"sleep_failed reason=lid suspend_success=3 suspend_fail=1 last_failed_dev=- "
                                   r"last_failed_step=suspend_noirq cnt=\? gpu_pm=- gpu_idle_ms=\d+\n.*lid_sync before=1 after=1\n")
        self.assertIn("sleep_fallback screen_off", r.stdout)


class TestNoLid(Sleepy):
    """A model without a lid: no SW_LID node (no PP_FAKE_LID). Sleep is Power and the idle timers."""

    def go_nolid(self, script, env=None):
        path = os.path.join(self.run_dir, "script.txt")
        write(path, script)
        e = self.env(dict(env or {}, PP_SCRIPT=path))
        del e["PP_FAKE_LID"]
        return run_menu([BIN], 60, env=e, cwd=self.run_dir)

    def test_power_and_the_timers_only(self):
        r = self.go_nolid("wait\npress POWER\nwaitsleep 1\nwaitlog sleep_wake\nquit\n", env={"PP_FAKE_SLEEP": "1"})
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout
        self.assertIn("sleep_enter reason=button", out)
        self.assertIn("lid_sync before=0 after=-1", out)
        self.assertIn("screen_on reason=wake", out)
        for word in ("lid_switch", "lid_event", "lid closed", "lid open", "still_closed"):
            self.assertNotIn(word, out)
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), "screen_off_s=5\nsleep_after_s=0\n")
        r = self.go_nolid("wait\nwaitsleep 1\nwaitlog sleep_wake\nquit\n", env={"PP_FAKE_SLEEP": "1"})
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("screen_off after_s=5", r.stdout)
        self.assertIn("sleep_enter reason=idle", r.stdout)
        self.assertNotIn("lid_event", r.stdout)


class TestSleepRecord(Sleepy):
    """The keys the sleep record's format appends (src/chip/h700/sleep_h700.h): in order, after the existing ones,
    ? or - where a value is missing or does not apply."""

    def test_keys_and_the_wake_source(self):
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), "sleep_poweroff_s=0\n")
        r = self.go("wait\npress POWER\nwaitsleep 1\nwaitlog sleep_wake\nquit\n",
                    env={"PP_FAKE_SLEEP": "1", "PP_FAKE_WAKEUP": "wakeup0"})
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout
        self.assertRegex(out, r"sleep_enter reason=button poweroff_after_s=0 alarm_rtc=0 rtc=\d+ capacity=67 "
                              r"voltage_now=4059000 current_now=376000 suspend_success=3 suspend_fail=1 cnt=\? "
                              r"alarm_on=none rtc1=- alarm_then=- plugged=0 status=\w+\n")
        self.assertRegex(out, r"sleep_woke by=power asleep_s=\d+ wake_src=axp20x-pek:1/1 wake_irq=absent capacity=67 "
                              r"voltage_now=4059000 current_now=376000 suspend_success=4 suspend_fail=1 last_failed_dev=- "
                              r"cnt=\? woke_ms=\d+ woke_cnt=\? rtc1=- plugged=0 status=\w+ gpu_pm=- gpu_idle_ms=\d+\n")
        self.assertRegex(out, r"sleep_wake monotonic_ms=\d+ restore_ms=\d+ redraw_cnt=\?\n")
        ev = events_of(out, "sleep_enter", "lid_sync", "screen_on", "sleep_woke", "sleep_wake")
        self.assertEqual([e.split()[0] for e in ev], ["sleep_enter", "lid_sync", "screen_on", "sleep_woke", "sleep_wake"])
        # restore_ms is logged (above); a host figure decides nothing (the device logs its own).

    def test_wake_irq_none_and_a_number_and_nothing_readable(self):
        irq = os.path.join(self.sysfs, "power", "pm_wakeup_irq")
        write(irq, "")
        r = self.go("wait\npress POWER\nwaitsleep 1\nwaitlog sleep_wake\nquit\n", env={"PP_FAKE_SLEEP": "other"})
        self.assertIn(" wake_src=none wake_irq=none ", r.stdout)
        r = self.go("wait\npress POWER\nwaitsleep 1\nwaitlog sleep_wake\nquit\n",
                    env={"PP_FAKE_SLEEP": "other", "PP_FAKE_WAKE_IRQ": "73", "PP_FAKE_WAKEUP": "wakeup1"})
        self.assertIn(" wake_src=gpio-keys_lid:1/1 wake_irq=73 ", r.stdout)
        shutil.rmtree(os.path.join(self.sysfs, "class", "wakeup"))
        shutil.rmtree(os.path.join(self.sysfs, "power"))
        os.remove(os.path.join(self.sysfs, "class", "power_supply", "battery", "current_now"))
        r = self.go("wait\npress POWER\nwaitsleep 1\nwaitlog sleep_wake\nquit\n", env={"PP_FAKE_SLEEP": "1"})
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertRegex(r.stdout, r"sleep_enter .* current_now=\? suspend_success=\? suspend_fail=\? cnt=")
        self.assertRegex(r.stdout, r"sleep_woke by=power asleep_s=\d+ wake_src=unreadable wake_irq=absent .*"
                                   r"current_now=\? suspend_success=\? suspend_fail=\? last_failed_dev=\? cnt=")


class TestAutoPowerOff(Sleepy):
    """Power off delay on rtc1, the SoC's RTC (src/chip/h700/sleep_h700.h): the V4's row and values, armed
    relative to rtc1's own time, its wake powers off."""

    def alarm_file(self):
        return read(os.path.join(self.rtc1, "wakealarm")).strip()

    def settings(self, text):
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), text)

    def saved(self):
        return read(os.path.join(self.games, "PaperPlane", "settings.txt"))

    # Volume, Brightness, Time & language, Power management: Screen off delay, Sleep delay, Power off delay.
    TO_ROW = "press DOWN\n" * 3 + "press A\n" + "press DOWN\n" * 2

    def test_the_row_after_sleep_after_with_the_v4_values(self):
        self.settings("sleep_poweroff_s=0\n")
        r = self.go("waitall\npress START\n" + self.TO_ROW + "snap row\npress RIGHT\nsnap five\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.keep("row", "43-settings-auto-power-off")
        self.keep("five", "44-settings-auto-power-off-5m")
        self.assertIn("sleep_poweroff_s=300\n", self.saved())
        self.assertIn("power_button=off\n", self.saved())  # the default, untouched
        self.assertNotIn("autopoweroff", r.stdout)
        # Every value, as the V4 steps them: Never, 5 m, 10 m, 15 m, 30 m, 1 h, 2 h, 4 h, 8 h, then it stays.
        got = []
        self.settings("sleep_poweroff_s=0\n")
        for n in range(1, 10):
            r = self.go("waitall\npress START\n" + self.TO_ROW + "press RIGHT\n" * n + "quit\n")
            got.append(int(self.saved().split("sleep_poweroff_s=")[1].split()[0]))
            self.settings("sleep_poweroff_s=0\n")
        self.assertEqual(got, [300, 600, 900, 1800, 3600, 7200, 14400, 28800, 28800])

    def test_rtc1_missing_the_row_is_hidden_and_nothing_armed(self):
        shutil.rmtree(self.rtc1)
        self.settings("sleep_poweroff_s=300\n")
        r = self.go("waitall\npress START\n" + self.TO_ROW + "press RIGHT\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("power_button=ask\n", self.saved())  # its place is then Power button (hold)'s, Right from Power off
        self.assertIn("sleep_poweroff_s=300\n", self.saved())
        self.assertEqual(r.stdout.count("autopoweroff available=0 reason=no_rtc1 rc="), 1)
        r = self.go("wait\npress POWER\nwaitsleep 1\nwaitlog sleep_wake\nquit\n", env={"PP_FAKE_SLEEP": "1"})
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertRegex(r.stdout, r"sleep_enter reason=button poweroff_after_s=300 alarm_rtc=0 .* alarm_on=none rtc1=- "
                                   r"alarm_then=- plugged=0 status=\w+\n")
        self.assertEqual(r.stdout.count("autopoweroff available=0 reason=no_rtc1"), 1)
        self.assertNotIn("power_off", r.stdout)

    def test_rtc1_refuses_the_alarm_sleeps_without_it(self):
        os.remove(os.path.join(self.rtc1, "wakealarm"))
        os.makedirs(os.path.join(self.rtc1, "wakealarm"))  # there, but no write goes in
        self.settings("sleep_poweroff_s=300\n")
        r = self.go("wait\npress POWER\nwaitsleep 1\nwaitlog sleep_wake\nsleep 800\npress POWER\nwaitsleep 2\nwaitlog sleep_wake\n"
                    "press START\n" + self.TO_ROW + "press RIGHT\nquit\n", env={"PP_FAKE_SLEEP": "1"})
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout
        self.assertEqual(out.count("autopoweroff available=0 reason=refused rc="), 1)
        self.assertEqual(len(events_of(out, "sleep_enter")), 2)
        for line in events_of(out, "sleep_enter"):
            self.assertRegex(line, r"alarm_rtc=0 .* alarm_on=none rtc1=(\d+|-) alarm_then=- plugged=0 status=\w+$")
        self.assertIn("power_button=ask\n", self.saved())  # the row hidden from then on

    def test_its_wake_powers_off(self):
        self.settings("sleep_poweroff_s=300\n")
        r = self.go("wait\npress POWER\nwaitsleep 1\nsleep 500\nquit\n", env={"PP_FAKE_SLEEP": "rtc1"})
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout
        self.assertRegex(out, r"sleep_enter reason=button poweroff_after_s=300 alarm_rtc=5300 rtc=\d+ .* alarm_on=rtc1 rtc1=5000 "
                              r"alarm_then=poweroff plugged=0 status=\w+\n")
        self.assertRegex(out, r"sleep_woke by=alarm asleep_s=\d+ .* rtc1=5300 plugged=0 status=\w+ gpu_pm=- gpu_idle_ms=\d+\n")
        self.assertIn("power_off reason=asleep", out)
        self.assertNotIn("screen_on reason=wake", out)
        self.assertLess(out.index("sleep_woke "), out.index("power_off "))
        self.assertEqual(read(self.request).strip(), "poweroff")
        self.assertEqual(self.alarm_file(), "0")  # cleared before the power-off

    def test_a_wake_before_it_is_an_ordinary_wake(self):
        self.settings("sleep_poweroff_s=300\n")
        r = self.go("wait\npress POWER\nwaitsleep 1\nwaitlog sleep_wake\nquit\n", env={"PP_FAKE_SLEEP": "1"})
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout
        self.assertRegex(out, r"alarm_rtc=5300 .* alarm_on=rtc1 rtc1=5000 alarm_then=poweroff plugged=0 status=\w+\n")
        self.assertRegex(out, r"sleep_woke by=power .* rtc1=5000 plugged=0 status=\w+ gpu_pm=- gpu_idle_ms=\d+\n")
        self.assertIn("screen_on reason=wake", out)
        self.assertNotIn("power_off", out)
        self.assertEqual(self.alarm_file(), "0")

    def test_never_arms_nothing(self):
        self.settings("sleep_poweroff_s=0\n")
        r = self.go("wait\npress POWER\nwaitsleep 1\nwaitlog sleep_wake\nquit\n", env={"PP_FAKE_SLEEP": "1"})
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertRegex(r.stdout, r"poweroff_after_s=0 alarm_rtc=0 .* alarm_on=none rtc1=- alarm_then=- plugged=0 status=\w+\n")
        self.assertEqual(self.alarm_file(), "")  # never written
        self.assertNotIn("autopoweroff", r.stdout)

    def test_in_a_game_the_game_stops_then_it_powers_off(self):
        self.games_in("GBA", "Game.gba")
        self.settings("sleep_poweroff_s=300\n")
        r = self.go("wait\nwaitall\npress A\nwait\npress A\ningame down POWER\ningame up POWER\n"
                    "ingame sleep 1500\nquit\n",
                    env={"FAKE_RA_MODE": "wait", "PP_FAKE_SLEEP": "rtc1"})  # no word: on for everyone
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertIn("sleep_enter reason=game ", out)
        self.assertRegex(out, r"sleep_woke by=alarm .* rtc1=5300 plugged=0 status=\w+ gpu_pm=- gpu_idle_ms=\d+\n")
        self.assertIn("asking the game to stop: asleep for the power-off time", out)
        self.assertNotIn("game_wake", out)
        self.assertLess(out.index("game_exit "), out.index("power_off reason=asleep"))
        self.assertNotIn("host wifi resume", out)  # the alarm: straight to the power-off


class TestGameSleep(Sleepy):
    """Sleep in a game, on for everyone, by the V4's rules: not on the charger where the charger rule says so;
    "Sleep delay" times only the menu's sleep after its timer's screen off."""

    SCRIPT = ("wait\nwaitall\npress A\nwait\npress A\ningame down POWER\ningame up POWER\n"
              "ingame sleep 900\ningame down POWER\nsnap after\nquit\n")  # Power is ignored 0.7 s after a wake

    def test_on_without_the_word(self):
        self.games_in("GBA", "Game.gba")
        path = os.path.join(self.tmp, "mixer")
        r = self.go(self.SCRIPT, env={"FAKE_RA_MODE": "wait", "PP_FAKE_SLEEP": "1", "PP_FAKE_JACK": "0",
                                      "PP_FAKE_MIXER": path})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        ev = [e.split()[0] for e in events_of(out, "game_launch", "sleep_enter", "lid_sync", "audio_setup", "sleep_woke",
                                              "game_wake", "game_exit")]
        self.assertEqual(ev, ["game_launch", "sleep_enter", "lid_sync", "sleep_woke", "game_wake", "game_exit"], out)
        self.assertIn("sleep_enter reason=game ", out)
        self.assertRegex(out, r"game_wake slept=1 monotonic_ms=\d+ cnt=\? audio_ms=\d+\n")
        self.assertNotIn("game_sleep_skipped", out)
        self.assertIn("asking the game to stop: Power held", out)
        self.assertLess(out.index("host wifi suspend"), out.index("host sleep"))
        # Wi-Fi back while the game runs, last, as on the V4.
        self.assertGreater(out.index("host wifi resume"), out.index("game_wake "))
        self.assertLess(out.index("host wifi resume"), out.index("game_exit "))
        self.assertEqual(out.count("host wifi resume"), 1)

    def test_the_light_comes_before_the_sound(self):
        """After a wake in a game: the light first, then the sound's set-up (whose writes wait for the
        sound card's resume, about 0.8 s on the RG SP), then sleep_woke and game_wake, as the menu's wake."""
        self.games_in("GBA", "Game.gba")
        r = self.go(self.SCRIPT, env={"FAKE_RA_MODE": "wait", "PP_FAKE_SLEEP": "1", "pp_hwtest": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        after = out[out.index("sleep_enter reason=game "):]
        seq = []  # the host's audio set-up is a "note host h700_audio_setup" line
        for l in after.splitlines():
            w = l.split()
            if len(w) < 2:
                continue
            if w[1] in ("lid_sync", "light_set", "sleep_woke", "game_wake"):
                seq.append(w[1])
            elif l.endswith("note host h700_audio_setup"):
                seq.append("audio_setup")
        self.assertEqual(seq[:5], ["lid_sync", "light_set", "audio_setup", "sleep_woke", "game_wake"], after)
        wake = after[after.index("game_wake "):]  # Wi-Fi last, after the wake's own steps, before the game's end
        self.assertIn("host wifi resume", wake[:wake.index("game_exit ")])
        self.assertNotIn("host wifi resume", after[:after.index("game_wake ")])
        self.assertRegex(out, r"game_wake slept=1 monotonic_ms=\d+ cnt=\? audio_ms=\d+\n")

    def test_on_the_charger_the_tap_sleeps(self):
        """On the charger (the USB supply online, or with no charger found a battery charging or full) a tap
        in a game sleeps, plugged=1 in the record (on the V4 the tap does nothing on the charger); a hold still
        stops the game."""
        self.games_in("GBA", "Game.gba")
        for kw in ({"usb": 1}, {"usb_name": None, "status": "Charging"}, {"usb_name": None, "status": "Full"}):
            power_supply(self.sysfs, **kw)
            r = self.go(self.SCRIPT, env={"FAKE_RA_MODE": "wait", "PP_FAKE_SLEEP": "1"})
            self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
            out = r.stdout
            self.assertNotIn("game_sleep_skipped", out, kw)
            self.assertRegex(out, r"sleep_enter reason=game .* plugged=1 status=\w+\n", kw)
            self.assertIn("game_wake slept=1 ", out, kw)
            self.assertIn("asking the game to stop: Power held", out, kw)
            self.assertIn("game_exit rc=0", out, kw)

    def test_with_the_longest_sleep_delay_the_tap_sleeps_at_once(self):
        self.games_in("GBA", "Game.gba")
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), "sleep_after_s=900\n")
        r = self.go(self.SCRIPT, env={"FAKE_RA_MODE": "wait", "PP_FAKE_SLEEP": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("sleep_enter reason=game ", r.stdout)
        self.assertIn("game_wake slept=1 ", r.stdout)
        self.assertNotIn("game_sleep_skipped", r.stdout)
        self.assertIn("asking the game to stop: Power held", r.stdout)


class TestGpuBeforeSleep(Sleepy):
    """No GPU job in flight at the write of mem (src/chip/h700/kernel_h700_mainline.h): a game is
    stopped for the write, the GPU's runtime PM (power/runtime_status) waited on until "suspended", at most
    300 ms, the game continued right after; the test boot's sleep_woke and sleep_failed end with gpu_pm= and
    gpu_idle_ms= (a retried write shows in suspend_fail, 1 in the stand-in before any sleep). The stand-in
    game is stopped (ps state T) at the host's write of mem (PP_FAKE_GAME_PID_FILE); that it was continued
    shows in its end: a stopped process does not act on the Power hold's SIGTERM, and the menu would kill it
    (game_stop killed=1)."""

    WOKE = r"sleep_woke by=\w+ .* suspend_fail=(\d+) .* status=\w+ gpu_pm=(\S+) gpu_idle_ms=(\d+)\n"
    MENU = "wait\npress POWER\nwaitsleep 1\nwaitlog sleep_wake\nquit\n"

    def gpu(self, state):
        write(os.path.join(self.sysfs, "bus", "platform", "devices", "1800000.gpu", "power", "runtime_status"), state + "\n")

    def woke(self, out):
        """The one sleep_woke's gpu_pm, gpu_idle_ms and the writes the kernel refused first (suspend_fail - 1)."""
        m = re.findall(self.WOKE, out)
        self.assertEqual(len(m), 1, out)
        return m[0][1], int(m[0][2]), int(m[0][0]) - 1

    def game(self, env):
        """A GBA game, a Power tap, a hold; the host's write logging the game's ps state."""
        self.games_in("GBA", "Game.gba")
        # TestGameSleep.SCRIPT: its first ingame key waits for the stand-in's up file (PP_FAKE_GAME_UP), which the
        # stand-in writes after its pid file, so the host's write of mem always finds the game.
        r = self.go(TestGameSleep.SCRIPT, env=dict({"FAKE_RA_MODE": "wait",
                                                    "PP_FAKE_GAME_PID_FILE": os.path.join(self.run_dir, "ra-pid")}, **env))
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        states = re.findall(r"note host game_state (\S+)\n", r.stdout)
        self.assertEqual(len(states), r.stdout.count("note host sleep"), r.stdout)
        self.assertTrue(states and all(st.startswith("T") for st in states), states)  # stopped at every write
        self.assertIn("asking the game to stop: Power held", r.stdout)
        self.assertRegex(r.stdout, r"game_stop after_ms=\d+ killed=0\n")  # continued: it acted on SIGTERM
        self.assertIn("game_exit rc=0", r.stdout)
        return r.stdout

    def test_in_the_menu_a_suspended_gpu_is_not_waited_for(self):
        for state in ("suspended", "unsupported", "error"):
            self.gpu(state)
            r = self.go(self.MENU, env={"PP_FAKE_SLEEP": "1"})
            self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
            gpu, ms, refused = self.woke(r.stdout)
            self.assertEqual((gpu, refused), (state, 0), state)
            self.assertLess(ms, 300, state)  # not the 300 ms wait for a busy GPU

    def test_a_busy_gpu_is_waited_for_until_it_suspends(self):
        for state in ("active", "suspending", "resuming"):
            self.gpu(state)
            r = self.go(self.MENU, env={"PP_FAKE_SLEEP": "1", "PP_FAKE_GPU_IDLE_MS": "60"})
            self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
            gpu, ms, refused = self.woke(r.stdout)
            self.assertEqual((gpu, refused), ("suspended", 0), state)
            self.assertGreaterEqual(ms, 60, state)  # ended by the suspend (gpu=suspended above), not the 300 ms limit

    def test_a_gpu_that_stays_busy_is_waited_for_300_ms_then_the_sleep_goes_ahead(self):
        self.gpu("active")
        r = self.go(self.MENU, env={"PP_FAKE_SLEEP": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        gpu, ms, refused = self.woke(r.stdout)
        self.assertEqual((gpu, refused), ("active", 0))
        self.assertGreaterEqual(ms, 300)  # the wait's limit; then the sleep goes ahead (it woke: below)
        self.assertIn("screen_on reason=wake", r.stdout)

    def test_in_a_game_the_game_is_stopped_for_the_write_and_continued(self):
        self.gpu("active")  # never suspends: the longest wait
        out = self.game({"PP_FAKE_SLEEP": "1"})
        gpu, ms, refused = self.woke(out)
        self.assertEqual((gpu, refused), ("active", 0))
        self.assertGreaterEqual(ms, 305)  # the settle after the stop, then the wait
        self.assertRegex(out, r"game_wake slept=1 ")

    def test_a_busy_write_is_tried_again_with_the_game_still_stopped(self):
        self.gpu("active")
        out = self.game({"PP_FAKE_SLEEP": "busy"})
        gpu, ms, refused = self.woke(out)
        self.assertEqual((gpu, refused), ("active", 1))
        self.assertIn("note sleep: write mem: Resource busy", out)
        self.assertIn("game_wake slept=1 ", out)

    def test_a_refused_sleep_in_a_game_continues_the_game(self):
        self.gpu("active")
        out = self.game({})  # no PP_FAKE_SLEEP: refused
        self.assertRegex(out, r"sleep_failed reason=game suspend_success=3 suspend_fail=1 last_failed_dev=- "
                              r"last_failed_step=suspend_noirq cnt=\? gpu_pm=active gpu_idle_ms=\d+\n")
        self.assertIn("game_wake slept=0 ", out)

    def test_without_the_test_word_the_same_stop_and_the_lines_as_before(self):
        self.gpu("active")
        out = self.game({"PP_FAKE_SLEEP": "1", "pp_testlog": None})  # self.game: stopped for the wait, continued
        self.assertRegex(out, r"sleep_woke by=power asleep_s=-?\d+ plugged=0 status=\w+\n")
        self.assertNotIn("gpu_idle_ms=", out)


class TestLidInGame(Sleepy):
    """The lid during a game: a close is the Power tap's game sleep,
    by its rules, told apart in the record by sleep_enter reason=game_lid and game_sleep_skipped ...
    by=lid; a Power wake with the lid still closed sleeps again; the events are taken in the game, not
    dropped at its end; the lid's state is right when the menu is back."""

    LAUNCH = "wait\nwaitall\npress A\nwait\npress A\n"
    # Power is ignored 0.7 s after a wake: the hold's press comes 900 ms after the line the game loop logs for the last
    # thing it acted on (HOLD: after a sleep, game_wake). "ingame lid" lines read the line after them at once, before
    # the game loop acts on the lid: the wait for that line is what puts the 900 ms after the lid's sleep.
    HOLD_NO_WAKE = "ingame sleep 900\ningame down POWER\nsleep 500\nquit\n"
    HOLD_AFTER = "ingame waitlog {}\n" + HOLD_NO_WAKE
    HOLD = HOLD_AFTER.format("game_wake")

    def play(self, middle, env=None, settings=None, after="game_wake"):
        self.games_in("GBA", "Game.gba")
        if settings is not None:
            write(os.path.join(self.games, "PaperPlane", "settings.txt"), settings)
        r = self.go(self.LAUNCH + middle + self.HOLD_AFTER.format(after), env=dict({"FAKE_RA_MODE": "wait"}, **(env or {})))
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        return r.stdout

    def after_exit(self, out):
        return out[out.index("game_exit "):]

    def assert_menu_left_alone(self, out):
        """Back in the menu with the lid open: nothing acts on the lid."""
        back = self.after_exit(out)
        for word in ("lid closed", "lid open", "screen_off", "sleep_enter", "lid_event", "still_closed"):
            self.assertNotIn(word, back)
        self.assertIn("got-term", read(os.path.join(self.run_dir, "ra-args")))  # stopped by the hold, not before

    def test_closed_sleeps_the_game_and_opening_wakes_it(self):
        out = self.play("ingame lid 1\n", env={"PP_FAKE_SLEEP": "lid", "PP_FAKE_WAKEUP": "wakeup1"}, settings="sleep_poweroff_s=0\n")
        ev = events_of(out, "game_launch", "lid_event", "sleep_enter", "lid_sync", "sleep_woke", "game_wake",
                       "game_exit", "lid", "game_sleep_skipped")
        flat = "\n".join(ev)
        self.assertRegex(flat, r"game_launch .*\nlid_event value=1 g_lid=0 acted=game_sleep\n"
                               r"sleep_enter reason=game_lid poweroff_after_s=0 .* alarm_then=- plugged=0 status=\w+\n"
                               r"lid_event value=0 g_lid=1 acted=none flushed=1\nlid_sync before=1 after=0\n"
                               r"sleep_woke by=other asleep_s=\d+ wake_src=gpio-keys_lid:1/1 .*\n"
                               r"game_wake slept=1 monotonic_ms=\d+ cnt=\? audio_ms=\d+\ngame_exit rc=0 ")
        self.assertEqual(out.count("note host sleep"), 1)
        self.assertNotIn("reason=game ", out)  # the Power tap's reason: not this one
        self.assert_menu_left_alone(out)
        self.assertGreater(out.index("host wifi resume"), out.index("game_wake "))  # as after a Power tap
        self.assertLess(out.index("host wifi resume"), out.index("game_exit "))

    def test_a_power_wake_with_the_lid_still_closed_sleeps_again(self):
        out = self.play("ingame lid 1\n", env={"PP_FAKE_SLEEP": "1,lid"})
        flat = "\n".join(events_of(out, "sleep_enter", "lid_sync", "sleep_woke", "lid", "game_wake", "lid_event"))
        self.assertRegex(flat, r"lid_event value=1 g_lid=0 acted=game_sleep\nsleep_enter reason=game_lid .*\n"
                               r"lid_sync before=1 after=1\nsleep_woke by=power .*\nlid still_closed\n"
                               r"sleep_enter reason=game_lid .*\nlid_event value=0 g_lid=1 acted=none flushed=1\n"
                               r"lid_sync before=1 after=0\nsleep_woke by=other .*\ngame_wake slept=1 ")
        self.assertEqual(out.count("note host sleep"), 2)
        self.assertEqual(out.count("game_wake "), 1)  # the game carries on only after the wake with the lid open
        self.assert_menu_left_alone(out)

    def test_a_power_tap_then_the_lid_closed_while_asleep(self):
        """Whatever started the sleep, a wake with the lid closed sleeps again (as the menu)."""
        out = self.play("ingame down POWER\ningame up POWER\n", env={"PP_FAKE_SLEEP": "lidclose,lid"})
        flat = "\n".join(events_of(out, "sleep_enter", "lid_sync", "sleep_woke", "lid", "game_wake"))
        self.assertRegex(flat, r"sleep_enter reason=game .*\nlid_sync before=0 after=1\nsleep_woke by=power .*\n"
                               r"lid still_closed\nsleep_enter reason=game_lid .*\nlid_sync before=1 after=0\n"
                               r"sleep_woke by=other .*\ngame_wake slept=1 ")
        self.assert_menu_left_alone(out)

    def test_ten_wakes_with_the_lid_closed_give_up_with_the_light_off_until_it_opens(self):
        out = self.play("ingame lid 1\ningame waitlog lid still_closed giving_up=10\ningame lid 0\n",
                        env={"PP_FAKE_SLEEP": "1", "pp_hwtest": "1"})
        self.assertEqual(out.count("sleep_enter reason=game_lid "), 11)
        self.assertEqual(out.count("lid still_closed\n"), 10)
        given_up, lit = out.index("lid still_closed giving_up=10"), out.index("lid_event value=0 g_lid=1 acted=screen_on")
        self.assertLess(given_up, out.index("game_wake slept=1 "))
        self.assertLess(out.index("game_wake slept=1 "), lit)
        self.assertIn("note host h700_audio_setup", out[given_up:lit])  # the sound set up as after any wake
        self.assertNotIn("light_set", out[given_up:lit])  # dark while closed
        self.assertRegex(out[lit:out.index("game_exit ")], r"light_set level=7 .*\n.*screen_on reason=lid\n")
        self.assertEqual(self.bl_value("bl_power"), 4)  # dark again: the hold that ends the game powers off (resume into game)
        self.assert_menu_left_alone(out)

    def test_a_bounce_sleeps_once(self):
        for bounce in ("ingame lid 1\ningame lid 0\n", "ingame lid 1\ningame lid 0\ningame lid 1\ningame lid 0\n"):
            out = self.play(bounce, env={"PP_FAKE_SLEEP": "1"})
            self.assertEqual(out.count("sleep_enter "), 1, bounce)
            self.assertEqual(out.count("note host sleep"), 1, bounce)
            self.assertIn("lid_event value=0 g_lid=1 acted=none flushed=1", out)  # the rest, dropped by the sleep
            self.assertIn("lid_sync before=1 after=0", out)
            self.assertNotIn("still_closed", out)
            self.assertIn("game_wake slept=1 ", out)
            self.assert_menu_left_alone(out)

    def test_power_held_as_the_lid_closes_is_no_hold_after_the_wake(self):
        out = self.play("ingame down POWER\ningame lid 1\ningame sleep 1500\ningame up POWER\n",
                        env={"PP_FAKE_SLEEP": "lid"})
        self.assertIn("sleep_enter reason=game_lid ", out)
        self.assertIn("game_wake slept=1 ", out)
        self.assertEqual(out.count("asking the game to stop: Power held"), 1)  # the script's last hold only
        self.assertGreaterEqual(int(re.search(r"game_exit rc=0 ran_ms=(\d+)", out).group(1)), 3000)

    def test_with_the_longest_sleep_delay_the_close_sleeps_at_once(self):
        """Sleep delay times only the menu's timers: a close in a game sleeps at once."""
        out = self.play("ingame lid 1\ningame lid 0\n", env={"PP_FAKE_SLEEP": "1"}, settings="sleep_after_s=900\n")
        self.assertEqual(out.count("sleep_enter reason=game_lid "), 1)
        self.assertIn("game_wake slept=1 ", out)
        self.assertNotIn("game_sleep_skipped", out)
        self.assert_menu_left_alone(out)

    def test_with_the_longest_sleep_delay_the_game_ends_with_the_lid_closed_the_menu_sleeps(self):
        """At 15 m as at any value: re-sleeps given up, the game ends with the lid closed, the menu sleeps at once."""
        self.games_in("GBA", "Game.gba")
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), "sleep_after_s=900\n")
        r = self.go(self.LAUNCH + "ingame lid 1\ningame sleep 300\nwaitlog sleep_enter reason=lid \nquit\n",
                    env={"FAKE_RA_MODE": "wait", "PP_FAKE_SLEEP": "1", "FAKE_RA_WAIT": "60", "FAKE_RA_END_RC": "0"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertNotIn("game_sleep_skipped", out)
        back = self.after_exit(out)
        self.assertRegex(back, r"lid closed\n(?:\d+ (?:log_prune|games_sync) [^\n]*\n)*.*sleep_enter reason=lid ")

    def test_the_game_ends_with_the_lid_closed_the_menu_sleeps(self):
        """After re-sleeps given up the game can end with the lid closed: the menu sleeps, as for a close."""
        # The game ends by itself (about 1.2 s of its own) with the lid closed: a Power hold would power off (resume
        # into game). Before, HOLD's press came within 0.7 s of the last wake, so was ignored, and the game ran out.
        self.games_in("GBA", "Game.gba")
        r = self.go(self.LAUNCH + "ingame lid 1\ningame sleep 300\nwaitlog sleep_enter reason=lid \nquit\n",
                    env={"FAKE_RA_MODE": "wait", "PP_FAKE_SLEEP": "1", "FAKE_RA_WAIT": "60", "FAKE_RA_END_RC": "0"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertIn("lid still_closed giving_up=10", out[:out.index("game_exit ")])
        back = self.after_exit(out)
        # The worker's steps after the game (worker.c: the log rotation at its first flush, then the GAMES sync, whose
        # line is a test boot's) may log their lines between.
        self.assertRegex(back, r"lid closed\n(?:\d+ (?:log_prune|games_sync) [^\n]*\n)*.*sleep_enter reason=lid ")

    def test_with_the_longest_sleep_delay_the_menu_s_close_sleeps(self):
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), "sleep_after_s=900\n")
        r = self.go("wait\nlid 1\nwaitlog sleep_enter reason=lid \nquit\n", env={"PP_FAKE_SLEEP": "1"})  # the menu's own close
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("sleep_enter reason=lid ", r.stdout)
        self.assertNotIn("no_sleep", r.stdout)

    def test_auto_power_off_from_a_lid_sleep(self):
        self.games_in("GBA", "Game.gba")
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), "sleep_poweroff_s=300\n")
        r = self.go(self.LAUNCH + "ingame lid 1\ningame sleep 1500\nquit\n",
                    env={"FAKE_RA_MODE": "wait", "PP_FAKE_SLEEP": "rtc1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertRegex(out, r"sleep_enter reason=game_lid poweroff_after_s=300 alarm_rtc=5300 .* alarm_on=rtc1 "
                              r"rtc1=5000 alarm_then=poweroff plugged=0 status=\w+\n")
        self.assertRegex(out, r"sleep_woke by=alarm .* rtc1=5300 plugged=0 status=\w+ gpu_pm=- gpu_idle_ms=\d+\n")
        self.assertIn("asking the game to stop: asleep for the power-off time", out)
        self.assertNotIn("game_wake", out)
        self.assertNotIn("still_closed", out)
        self.assertLess(out.index("game_exit "), out.index("power_off reason=asleep"))
        self.assertEqual(read(self.request).strip(), "poweroff")

    def test_no_lid_switch_nothing_changes(self):
        """A model without a lid: a Power tap in a game sleeps once and the game carries on."""
        self.games_in("GBA", "Game.gba")
        path = os.path.join(self.run_dir, "script.txt")
        write(path, self.LAUNCH + "ingame down POWER\ningame up POWER\n" + self.HOLD)
        e = self.env({"PP_SCRIPT": path, "FAKE_RA_MODE": "wait", "PP_FAKE_SLEEP": "1"})
        del e["PP_FAKE_LID"]
        r = run_menu([BIN], 60, env=e, cwd=self.run_dir)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("sleep_enter reason=game ", r.stdout)
        self.assertIn("lid_sync before=0 after=-1", r.stdout)
        self.assertEqual(r.stdout.count("note host sleep"), 1)
        for word in ("lid_event", "lid closed", "still_closed", "game_lid"):
            self.assertNotIn(word, r.stdout)


class TestCharger(Sleepy):
    """Sleep on the charger: every sleep a person asks for, the
    lid or a Power tap, in the menu or in a game, happens on the charger too; the idle timers' sleep
    still waits there; Power off delay waits while on the charger;
    sleep_enter and sleep_woke say plugged=; a wake with the lid closed sleeps again."""

    LAUNCH = TestLidInGame.LAUNCH
    HOLD = TestLidInGame.HOLD
    HOLD_AFTER = TestLidInGame.HOLD_AFTER

    def setUp(self):
        super().setUp()
        power_supply(self.sysfs, usb=1)
        self.plug = os.path.join(self.sysfs, "class", "power_supply", "test-usb", "online")

    def run_script(self, script, env=None, settings=None, game=False):
        if game:
            self.games_in("GBA", "Game.gba")
        if settings is not None:
            write(os.path.join(self.games, "PaperPlane", "settings.txt"), settings)
        e = {"PP_FAKE_PLUG_FILE": self.plug}
        if game:
            e["FAKE_RA_MODE"] = "wait"
        e.update(env or {})
        r = self.go(script, env=e)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        return r.stdout

    def test_lid_in_a_game_sleeps(self):
        out = self.run_script(self.LAUNCH + "ingame lid 1\n" + self.HOLD, env={"PP_FAKE_SLEEP": "lid"}, game=True,
                              settings="sleep_poweroff_s=0\n")
        self.assertIn("lid_event value=1 g_lid=0 acted=game_sleep", out)
        self.assertRegex(out, r"sleep_enter reason=game_lid .* alarm_then=- plugged=1 status=\w+\n")
        self.assertRegex(out, r"sleep_woke by=other .* rtc1=- plugged=1 status=\w+ gpu_pm=- gpu_idle_ms=\d+\n")
        self.assertIn("game_wake slept=1 ", out)
        self.assertNotIn("game_sleep_skipped", out)

    def test_lid_in_the_menu_sleeps(self):
        out = self.run_script("wait\nlid 1\nwaitsleep 1\nwaitlog sleep_wake\nquit\n", env={"PP_FAKE_SLEEP": "lid"})
        self.assertRegex(out, r"sleep_enter reason=lid .* plugged=1 status=\w+\n")
        self.assertIn("lid closed", out)
        self.assertIn("screen_on reason=wake", out)
        self.assertNotIn("screen_off reason", out)

    def test_power_tap_in_a_game_sleeps(self):
        out = self.run_script(self.LAUNCH + "ingame down POWER\ningame up POWER\n" + self.HOLD,
                              env={"PP_FAKE_SLEEP": "1"}, game=True)
        self.assertRegex(out, r"sleep_enter reason=game .* plugged=1 status=\w+\n")
        self.assertRegex(out, r"sleep_woke by=power .* plugged=1 status=\w+ gpu_pm=- gpu_idle_ms=\d+\n")
        self.assertIn("game_wake slept=1 ", out)
        self.assertNotIn("game_sleep_skipped", out)

    def test_power_tap_in_the_menu_sleeps(self):
        out = self.run_script("wait\npress POWER\nwaitsleep 1\nwaitlog sleep_wake\nquit\n", env={"PP_FAKE_SLEEP": "1"})
        self.assertRegex(out, r"sleep_enter reason=button .* plugged=1 status=\w+\n")
        self.assertIn("screen_on reason=wake", out)
        self.assertNotIn("screen_off reason", out)
        # status=: the battery's status word as sysfs gives it, lower-cased, no interpretation
        self.assertRegex(out, r"sleep_enter reason=button .* plugged=1 status=discharging\n")
        power_supply(self.sysfs, usb=1, status="Charging")
        out = self.run_script("wait\npress POWER\nwaitsleep 1\nwaitlog sleep_wake\nquit\n", env={"PP_FAKE_SLEEP": "1"})
        self.assertRegex(out, r"sleep_enter reason=button .* plugged=1 status=charging\n")
        self.assertRegex(out, r"sleep_woke by=power .* plugged=1 status=charging gpu_pm=- gpu_idle_ms=\d+\n")
        power_supply(self.sysfs, usb=1, status="Not charging")
        out = self.run_script("wait\npress POWER\nwaitsleep 1\nwaitlog sleep_wake\nquit\n", env={"PP_FAKE_SLEEP": "1"})
        self.assertRegex(out, r"sleep_enter reason=button .* plugged=1 status=not_charging\n")

    def test_the_idle_timers_still_wait_on_the_charger(self):
        out = self.run_script("wait\nsleep 6500\nquit\n", env={"PP_FAKE_SLEEP": "1"},
                              settings="screen_off_s=5\nsleep_after_s=0\n")
        self.assertIn("screen_off after_s=5", out)
        self.assertNotIn("sleep_enter", out)
        power_supply(self.sysfs, usb=0)  # off the charger: "Immediately" sleeps at screen off, as before
        out = self.run_script("wait\nwaitsleep 1\nwaitlog sleep_wake\nquit\n", env={"PP_FAKE_SLEEP": "1"},
                              settings="screen_off_s=5\nsleep_after_s=0\n")
        self.assertRegex(out, r"sleep_enter reason=idle .* plugged=0 status=\w+\n")

    def test_the_sleep_delay_gates_neither_the_lid_nor_the_tap(self):
        """Sleep delay times only the timers' sleep: on the charger a tap and a close sleep at once, in the
        menu and in a game."""
        longest = "sleep_after_s=900\n"
        out = self.run_script("wait\npress POWER\nwaitlog sleep_wake\nsleep 800\nlid 1\nwaitlog sleep_enter reason=lid \nquit\n",
                              env={"PP_FAKE_SLEEP": "1"}, settings=longest)
        self.assertIn("sleep_enter reason=button ", out)
        self.assertIn("sleep_enter reason=lid ", out)
        self.assertNotIn("no_sleep", out)
        write(self.lid, "0\n")
        out = self.run_script(self.LAUNCH + "ingame down POWER\ningame up POWER\n" + self.HOLD, env={"PP_FAKE_SLEEP": "1"},
                              settings=longest, game=True)
        self.assertIn("sleep_enter reason=game ", out)
        self.assertNotIn("game_sleep_skipped", out)

    def test_auto_power_off_waits_on_the_charger(self):
        out = self.run_script("wait\npress POWER\nwaitsleep 2\nwaitlog sleep_wake\nquit\n", env={"PP_FAKE_SLEEP": "rtc1,1"},
                              settings="sleep_poweroff_s=300\n")
        flat = "\n".join(events_of(out, "sleep_enter", "sleep_woke", "power_off_deferred", "power_off", "screen_on"))
        self.assertRegex(flat, r"sleep_enter reason=button .* alarm_then=poweroff plugged=1 status=\w+\n"
                               r"sleep_woke by=alarm .* rtc1=5300 plugged=1 status=\w+ gpu_pm=- gpu_idle_ms=\d+\npower_off_deferred reason=charging\n"
                               r"sleep_enter reason=button .* rtc1=5300 alarm_then=poweroff plugged=1 status=\w+\n"
                               r"screen_on reason=wake\nsleep_woke by=power .* plugged=1")
        self.assertNotIn("power_off ", out)
        self.assertNotIn("power_off reason", out)

    def test_auto_power_off_waits_in_a_game_and_the_game_stays_frozen(self):
        out = self.run_script(self.LAUNCH + "ingame lid 1\n" + self.HOLD, env={"PP_FAKE_SLEEP": "rtc1,lid"},
                              settings="sleep_poweroff_s=300\n", game=True)
        flat = "\n".join(events_of(out, "sleep_enter", "sleep_woke", "power_off_deferred", "game_wake"))
        self.assertRegex(flat, r"sleep_enter reason=game_lid .*\nsleep_woke by=alarm .* plugged=1 status=\w+ gpu_pm=- gpu_idle_ms=\d+\n"
                               r"power_off_deferred reason=charging\nsleep_enter reason=game_lid .*\n"
                               r"sleep_woke by=other .*\ngame_wake slept=1 ")
        self.assertEqual(out.count("game_wake "), 1)
        self.assertNotIn("asking the game to stop: asleep", out)

    def test_auto_power_off_after_the_charger_is_pulled(self):
        out = self.run_script("wait\npress POWER\nwaitsleep 1\nsleep 500\nquit\n", env={"PP_FAKE_SLEEP": "rtc1/u0"},
                              settings="sleep_poweroff_s=300\n")
        self.assertRegex(out, r"sleep_enter reason=button .* plugged=1 status=\w+\n")
        self.assertRegex(out, r"sleep_woke by=alarm .* plugged=0 status=\w+ gpu_pm=- gpu_idle_ms=\d+\n")
        self.assertIn("power_off reason=asleep", out)
        self.assertNotIn("power_off_deferred", out)
        self.assertEqual(read(self.request).strip(), "poweroff")
        write(self.plug, "1\n")
        out = self.run_script(self.LAUNCH + "ingame lid 1\ningame sleep 1500\nquit\n",
                              env={"PP_FAKE_SLEEP": "rtc1/u0"}, settings="sleep_poweroff_s=300\n", game=True)
        self.assertIn("asking the game to stop: asleep for the power-off time", out)
        self.assertLess(out.index("game_exit "), out.index("power_off reason=asleep"))

    def test_a_plug_wake_with_the_lid_closed_sleeps_again(self):
        """An unknown wake (here a plug: by=other) with the lid closed: asleep again; in the menu and a game."""
        power_supply(self.sysfs, usb=0)
        out = self.run_script("wait\nlid 1\nwaitsleep 2\nwaitlog sleep_wake\nquit\n", env={"PP_FAKE_SLEEP": "other/u1,lid"})
        flat = "\n".join(events_of(out, "sleep_enter", "sleep_woke", "lid", "screen_on"))
        self.assertRegex(flat, r"sleep_enter reason=lid .* plugged=0 status=\w+\nsleep_woke by=other .* plugged=1 status=\w+ gpu_pm=- gpu_idle_ms=\d+\nlid still_closed\n"
                               r"sleep_enter reason=lid .* plugged=1 status=\w+\nscreen_on reason=wake\nsleep_woke by=other ")
        power_supply(self.sysfs, usb=1)
        write(self.lid, "0\n")
        out = self.run_script(self.LAUNCH + "ingame lid 1\n" + self.HOLD, env={"PP_FAKE_SLEEP": "other/u0,lid"}, game=True)
        flat = "\n".join(events_of(out, "sleep_enter", "sleep_woke", "lid", "game_wake"))
        self.assertRegex(flat, r"sleep_enter reason=game_lid .* plugged=1 status=\w+\nsleep_woke by=other .* plugged=0 status=\w+ gpu_pm=- gpu_idle_ms=\d+\n"
                               r"lid still_closed\nsleep_enter reason=game_lid .* plugged=0 status=\w+\nsleep_woke by=other .*\n"
                               r"game_wake slept=1 ")
        self.assertEqual(out.count("game_wake "), 1)

    def test_a_refused_sleep_with_the_lid_closed_is_tried_again(self):
        out = self.run_script("wait\nlid 1\nwaitsleep 2\nwaitlog sleep_wake\nquit\n", env={"PP_FAKE_SLEEP": "refused,lid"})
        flat = "\n".join(events_of(out, "sleep_enter", "sleep_failed", "lid", "screen_on", "sleep_fallback"))
        self.assertRegex(flat, r"sleep_enter reason=lid .*\nsleep_failed reason=lid .*\nlid still_closed refused=1\n"
                               r"sleep_enter reason=lid .*\nscreen_on reason=wake")
        self.assertNotIn("sleep_fallback", out)

    def test_the_give_up_count_starts_again_after_a_real_sleep(self):
        """Eight quick wakes, a real sleep (60 s), nine quick ones: 18 re-sleeps, no give-up (it would
        come at the 11th quick wake in a row); the game carries on after the lid opens."""
        kinds = ",".join(["1"] * 8 + ["other+60"] + ["1"] * 9 + ["lid"])
        out = self.run_script(self.LAUNCH + "ingame lid 1\n" + self.HOLD, env={"PP_FAKE_SLEEP": kinds}, game=True)
        self.assertEqual(out.count("lid still_closed\n"), 18)
        self.assertNotIn("giving_up", out)
        self.assertIn("game_wake slept=1 ", out)
        out = self.run_script(self.LAUNCH + "ingame lid 0\ningame lid 1\n" + self.HOLD,
                              env={"PP_FAKE_SLEEP": ",".join(["1"] * 11 + ["lid"])}, game=True)
        self.assertIn("lid still_closed giving_up=10", out)  # eleven quick wakes in a row: given up, as before


class TestChargerAndLidFactsOff(Sleepy):
    """The charger rule and the lid in a game are shared code with a fact each: with PP_CAP_SLEEP_ON_CHARGER 0 this
    platform acts on the charger as the V4 does (a tap or the lid only turns the screen off, a game's sleep is
    skipped, Power off delay's wake powers off on the charger); with PP_CAP_LID 0 a lid in a game does nothing. At the
    built-in values (1, 1): TestCharger and TestLidInGame, unchanged."""

    LAUNCH = TestLidInGame.LAUNCH
    HOLD = TestLidInGame.HOLD
    HOLD_AFTER = TestLidInGame.HOLD_AFTER

    def setUp(self):
        super().setUp()
        self.plug = os.path.join(self.sysfs, "class", "power_supply", "test-usb", "online")

    def run_with(self, script, facts, env=None, game=False):
        if game:
            self.games_in("GBA", "Game.gba")
        e = facts_env(self.tmp, RG_SP_FACTS + facts)
        if game:
            e["FAKE_RA_MODE"] = "wait"
        e.update(env or {})
        r = self.go(script, env=e)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        return r.stdout

    def test_sleep_on_the_charger_off(self):
        power_supply(self.sysfs, usb=1)
        off = "PP_CAP_SLEEP_ON_CHARGER='0'\n"
        out = self.run_with("wait\npress POWER\nwaitlog screen_off reason=button no_sleep=charging\npress A\nlid 1\n"
                            "waitlog screen_off reason=lid no_sleep=charging\nquit\n", off, {"PP_FAKE_SLEEP": "1"})
        self.assertIn("screen_off reason=button no_sleep=charging", out)
        self.assertIn("screen_off reason=lid no_sleep=charging", out)
        self.assertNotIn("sleep_enter", out)
        write(self.lid, "0\n")
        out = self.run_with(self.LAUNCH + "ingame down POWER\ningame up POWER\ningame lid 1\n"
                            "ingame waitlog game_sleep_skipped reason=charging by=lid\ningame lid 0\n" +
                            self.HOLD_AFTER.format("lid_event value=0"), off, {"PP_FAKE_SLEEP": "1"}, game=True)
        self.assertIn("game_sleep_skipped reason=charging by=power\n", out)
        self.assertIn("game_sleep_skipped reason=charging by=lid\n", out)
        self.assertNotIn("sleep_enter", out)
        self.assertIn("game_exit rc=0", out)

    def test_the_rg34xx_no_lid_and_sleep_on_the_charger(self):
        """The Anbernic RG34XX's facts (PaperPlane devices/rg34xx/device.json): no lid, and a Power tap sleeps on the
        charger too, in the menu and in a game; nothing looks for a lid."""
        power_supply(self.sysfs, usb=1)
        rg34xx = "PP_DEVICE='rg34xx'\nPP_CAP_LID='0'\nPP_CAP_SLEEP_ON_CHARGER='1'\n"
        out = self.run_with("wait\npress POWER\nwaitsleep 1\nwaitlog sleep_wake\npress A\nquit\n", rg34xx, {"PP_FAKE_SLEEP": "1"})
        self.assertRegex(out, r"sleep_enter reason=button .* plugged=1 status=\w+\n")
        self.assertNotIn("no_sleep=charging", out)
        write(self.lid, "0\n")
        out = self.run_with(self.LAUNCH + "ingame down POWER\ningame up POWER\n" + self.HOLD, rg34xx,
                            {"PP_FAKE_SLEEP": "1"}, game=True)
        self.assertRegex(out, r"sleep_enter reason=game .* plugged=1 status=\w+\n")
        self.assertNotIn("game_sleep_skipped", out)
        for word in ("lid_event", " lid ", "game_lid", "still_closed", "lid_sync", "lid_switch"):
            self.assertNotIn(word, out)
        self.assertIn("game_exit rc=0", out)

    def test_auto_power_off_on_the_charger_powers_off_with_it_off(self):
        """Plugged while asleep: the alarm's wake powers off (no power_off_deferred), as on the V4."""
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), "sleep_poweroff_s=300\n")
        out = self.run_with("wait\npress POWER\nwaitsleep 1\nsleep 500\nquit\n", "PP_CAP_SLEEP_ON_CHARGER='0'\n",
                            {"PP_FAKE_SLEEP": "rtc1/u1", "PP_FAKE_PLUG_FILE": self.plug})
        self.assertRegex(out, r"sleep_enter reason=button .* plugged=0 status=\w+\n")
        self.assertRegex(out, r"sleep_woke by=alarm .* plugged=1 status=\w+ gpu_pm=- gpu_idle_ms=\d+\n")
        self.assertIn("power_off reason=asleep", out)
        self.assertNotIn("power_off_deferred", out)
        self.assertEqual(read(self.request).strip(), "poweroff")

    def test_the_lid_off_in_a_game(self):
        """No lid: a close in a game does nothing; a Power tap still sleeps, light first, and a skip says
        no by= (only a device with a lid tells the two apart)."""
        off = "PP_CAP_LID='0'\n"
        # No lid: nothing comes of the lid lines, so a short window between them and no line to wait for.
        out = self.run_with(self.LAUNCH + "ingame lid 1\ningame sleep 300\ningame lid 0\n" + TestLidInGame.HOLD_NO_WAKE, off,
                            {"PP_FAKE_SLEEP": "1"}, game=True)
        for word in ("sleep_enter", "lid_event", " lid ", "game_lid", "still_closed", "lid_sync"):
            self.assertNotIn(word, out)
        self.assertIn("game_exit rc=0", out)
        write(self.lid, "0\n")
        out = self.run_with(self.LAUNCH + "ingame down POWER\ningame up POWER\n" + self.HOLD, off,
                            {"PP_FAKE_SLEEP": "1", "pp_hwtest": "1"}, game=True)
        self.assertIn("sleep_enter reason=game ", out)
        after = out[out.index("note host sleep"):]
        self.assertLess(after.index(" light_set "), after.index("note host h700_audio_setup"))
        self.assertRegex(out, r"game_wake slept=1 monotonic_ms=\d+ cnt=\? audio_ms=\d+\n")
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), "sleep_after_s=900\n")  # the timers only
        out = self.run_with(self.LAUNCH + "ingame down POWER\ningame up POWER\n" + self.HOLD, off, {"PP_FAKE_SLEEP": "1"}, game=True)
        self.assertIn("sleep_enter reason=game ", out)
        self.assertNotIn("game_sleep_skipped", out)



def read_bytes(path):
    with open(path, "rb") as fh:
        return fh.read()


class TestHeadphonesAcrossSleep(Sleepy):
    def test_pulled_while_asleep(self):
        path = os.path.join(self.tmp, "mixer")
        r = self.go("wait\nwaitlog speaker_switch on=0 why=start\npress POWER\nwaitsleep 1\nwaitlog speaker_switch on=1\nquit\n",
                    env={"PP_FAKE_SLEEP": "1", "PP_FAKE_JACK": "1", "PP_FAKE_JACK_SLEEP": "0", "PP_FAKE_MIXER": path})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        enter, wake = out.index("sleep_enter "), out.index("sleep_wake ")
        self.assertIn("jack headphones=0", out[enter:wake])
        self.assertEqual(read(path).splitlines()[-1], "Speaker Switch=1")  # the speaker back on
        self.assertEqual(read(path).splitlines()[0], "Speaker Switch=0")
        self.assertNotIn("speaker_switch on=0", out[enter:])



def _stand_ins():
    """The V4 tests' stand-in ppwifi, pptime and ppxfer (tests/test_menu.py), read as text."""
    import ast
    with open(os.path.join(HERE, "test_menu.py")) as fh:
        tree = ast.parse(fh.read())
    out = {}
    for node in tree.body:
        if isinstance(node, ast.Assign) and len(node.targets) == 1 and getattr(node.targets[0], "id", "") in (
                "FAKE_PPWIFI", "FAKE_PPTIME", "FAKE_PPXFER"):
            out[node.targets[0].id] = ast.literal_eval(node.value)
    return out


def setting(games, key):
    """A value from PaperPlane/settings.txt, as an int."""
    for line in read(os.path.join(games, "PaperPlane", "settings.txt")).splitlines():
        if line.startswith(key + "="):
            return int(line.split("=", 1)[1])
    raise KeyError(key)


class TestVolumeRepeat(Base):
    """A held volume key (src/core/main.c VOL_REPEAT_FIRST_MS, VOL_REPEAT_MS): the first step 400 ms after the
    press, then one every 150 ms, no speed-up; every other key keeps 280 ms, then 70 ms, 28 ms after
    1.2 s. The level is read from the saved settings; the scripted holds stay clear of the step times,
    and a late loop can only make fewer steps, never more."""

    def hold(self, key, ms, start, with_f=False, before=""):
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), start)
        r = self.go("wait\nsleep 300\n" + before + ("down F\n" if with_f else "") + f"down {key}\nsleep {ms}\nup {key}\n"
                    + ("up F\n" if with_f else "") + "sleep 200\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        return r

    def test_the_first_step_only_after_400_ms(self):
        self.hold("VOLDOWN", 340, "volume=20\n")  # the other keys' repeat steps at 280 ms
        self.assertEqual(setting(self.games, "volume"), 19)

    def test_then_one_step_every_150_ms(self):
        # The press, then 400, 550, 700, 850 and 1000 ms: 6 steps.
        self.hold("VOLDOWN", 1075, "volume=20\n")
        self.assertIn(setting(self.games, "volume"), (14, 15))

    def test_no_speed_up_on_a_long_hold(self):
        # 2.48 s: the press and 15 repeats, 16 steps.
        self.hold("VOLDOWN", 2480, "volume=20\n")
        self.assertIn(setting(self.games, "volume"), (4, 5))
        self.hold("VOLUP", 1075, "volume=0\n")
        self.assertIn(setting(self.games, "volume"), (5, 6))

    def test_brightness_with_menu_at_the_same_pace(self):
        # Menu + Volume down from 10: the press, then 400 and 550 ms: 3 steps.
        self.hold("VOLDOWN", 625, "brightness=10\n", with_f=True)
        self.assertIn(setting(self.games, "brightness"), (7, 8))

    def test_other_keys_keep_their_own_pace(self):
        # Right held on Settings' Volume row (under Language): the press, then 280, 350, ... 700 ms: 8 steps; at
        # the volume keys' pace no more than 3 could come in that time.
        self.hold("RIGHT", 715, "volume=0\n", before="press START\n")
        self.assertGreaterEqual(setting(self.games, "volume"), 6)

    def game(self, body, start, env=None):
        self.games_in("GBA", "Game.gba")
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), start)
        r = self.go("wait\nwaitall\npress A\nwait\npress A\ningame sleep 100\n" + body
                    + "ingame sleep 900\ningame down POWER\nsleep 500\nquit\n", env=dict({"FAKE_RA_MODE": "wait"}, **(env or {})))
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("game_exit rc=0", r.stdout)
        return r

    def test_in_a_game_the_same_repeat(self):
        """In a game a held volume key repeats as in the menu (src/core/main.c
        game_volume_key), nothing on screen; the kernel's own repeats are still dropped by input_evdev.c
        (tests/h700_mainline_check.c). A press is one step; 1.5 s held, the press and 400, 550, ... 1450 ms:
        9 steps; 0.7 s more after the release: none."""
        self.game("ingame down VOLDOWN\ningame up VOLDOWN\n", "volume=20\n")
        self.assertEqual(setting(self.games, "volume"), 19)
        self.game("ingame down VOLDOWN\ningame sleep 1500\ningame up VOLDOWN\ningame sleep 700\n", "volume=20\n")
        self.assertIn(setting(self.games, "volume"), range(11, 15))  # 6 to 9 steps

    def test_in_a_game_the_lid_stops_it_across_the_sleep(self):
        # The press, 400 and 550 ms (17), then the lid closes: the game sleeps; the wake opens it; the key
        # still down for 1 s after it steps no more.
        r = self.game("ingame down VOLDOWN\ningame sleep 625\ningame lid 1\ningame sleep 1000\ningame up VOLDOWN\n",
                      "volume=20\n", env={"PP_FAKE_SLEEP": "lid", "PP_FAKE_WAKEUP": "wakeup1"})
        self.assertIn("sleep_enter reason=game_lid ", r.stdout)
        self.assertIn("game_wake slept=1 ", r.stdout)
        self.assertIn(setting(self.games, "volume"), (17, 18))


class TestTestLog(Sleepy):
    """Without the word pp_testlog=1 (src/chip/h700/kernel_h700_mainline.h): the V4's lines, the first frame's,
    this platform's own event and failure lines; none of the test boots' lines, and none of their
    reads. The files only the sleep lines read are FIFOs here: a read of one would hang the menu (and
    fail the test by its timeout)."""

    TESTLOG = None
    GATED = ("testlog on=", "lid_switch", "lid_event", "lid_sync", "power_supplies", "audio_control",
             " audio_setup ", "why=start rc=0", "readahead start", "readahead pause", "readahead resume",
             "readahead restart", "wifi_icon", " ra_log ", "capacity=", "suspend_success=", "wake_src=", "cnt=",
             "woke_ms=", "alarm_on=", "gpu_module", "sleeploop", "snd_probe", "ra_alsa", "game_snd", "mark i=", "loop files")  # (game_wake's audio_ms: by its regex; hardware_setup's is the V4's)

    def setUp(self):
        super().setUp()
        self.fifos = [os.path.join(self.sysfs, "class", "power_supply", "battery", "current_now"),
                      os.path.join(self.sysfs, "power", "pm_wakeup_irq")]
        self.fifos += [os.path.join(self.sysfs, "power", "suspend_stats", n)
                       for n in ("fail", "last_failed_dev", "last_failed_step")]
        self.fifos += [os.path.join(self.sysfs, "class", "wakeup", d, f) for d in ("wakeup0", "wakeup1", "wakeup2")
                       for f in ("name", "event_count", "wakeup_count")]
        for p in self.fifos:
            if os.path.exists(p):
                os.remove(p)
            os.mkfifo(p)

    def assert_none_gated(self, out):
        for word in self.GATED:
            self.assertNotIn(word, out)

    def test_a_plain_boot_and_sleep(self):
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), "sleep_poweroff_s=0\n")
        path = os.path.join(self.tmp, "mixer")
        # The mixer's writes (the start's, then each wake's): without the word their lines are not logged.
        r = self.go(f"wait\nwaitlines 1 {path}\npress POWER\nwaitsleep 1\nwaitlines 2 {path}\nlid 1\nwaitsleep 2\n"
                    f"waitlines 3 {path}\nquit\n",
                    env={"PP_FAKE_SLEEP": "1,lid", "PP_FAKE_JACK": "0", "PP_FAKE_MIXER": path}, timeout=40)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assert_none_gated(out)
        self.assertIn("first_frame ms_since_start=", out)
        self.assertIn("battery_first pct=67 ", out)
        self.assertIn("jack headphones=0", out)
        self.assertRegex(out, r"sleep_enter reason=button poweroff_after_s=0 alarm_rtc=0 rtc=\d+ plugged=0 status=\w+\n")
        self.assertRegex(out, r"sleep_woke by=power asleep_s=\d+ plugged=0 status=\w+\n")
        self.assertRegex(out, r"sleep_wake monotonic_ms=\d+ restore_ms=\d+\n")
        self.assertRegex(out, r"lid closed\n.*sleep_enter reason=lid poweroff_after_s=0 alarm_rtc=0 rtc=\d+ plugged=0 status=\w+\n")
        self.assertEqual([e.split()[0] for e in events_of(out, "sleep_enter", "screen_on", "sleep_woke", "sleep_wake")],
                         ["sleep_enter", "screen_on", "sleep_woke", "sleep_wake"] * 2)
        self.assertEqual(read(path), "Speaker Switch=1\n" * 3)  # the start and two wakes, written as before

    def test_the_same_behaviour_with_and_without_the_word(self):
        """What the menu does (the stand-ins' own lines) is the same either way."""
        for p in self.fifos:  # the word's run reads them
            os.remove(p)
            write(p, "1\n")
        script = "wait\npress POWER\nwaitsleep 1\nwaitlog sleep_wake\nlid 1\nwaitsleep 2\nwaitlog sleep_wake\npress VOLUP\nquit\n"
        runs = []
        for word in (None, "1"):
            write(os.path.join(self.games, "PaperPlane", "settings.txt"), "volume=14\n")
            r = self.go(script, env={"PP_FAKE_SLEEP": "1,lid", "pp_testlog": word})
            self.assertEqual(r.returncode, 0, r.stderr)
            notes = [l.split(" ", 1)[1] for l in r.stdout.splitlines() if " note host " in l]
            runs.append((sorted(notes), [n for n in notes if "sleep" in n or "wifi" in n]))  # the main thread's
            self.assertEqual(setting(self.games, "volume"), 15)
        self.assertEqual(runs[0], runs[1])
        self.assertEqual(runs[0][1].count("note host sleep"), 2)

    def test_a_refused_sleep(self):
        r = self.go("wait\nlid 1\nwaitlog sleep_fallback\nquit\n", timeout=40)  # no PP_FAKE_SLEEP: the kernel refuses
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("sleep_failed reason=lid\n", r.stdout)
        self.assertIn("sleep_fallback screen_off", r.stdout)
        self.assert_none_gated(r.stdout)

    def test_the_lid_still_acts_after_a_wake(self):
        """The lid fix (lid_sync's read) works without its line: a quick second close sleeps again."""
        r = self.go("wait\nlid 1\nwaitsleep 1\nwaitlog sleep_wake\nlid 1\nwaitsleep 2\nwaitlog sleep_wake\nquit\n",
                    env={"PP_FAKE_SLEEP": "lid"}, timeout=40)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(r.stdout.count("sleep_enter reason=lid"), 2)
        self.assert_none_gated(r.stdout)

    def test_a_game_with_its_sleep(self):
        self.games_in("GBA", "Game.gba")
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), "sleep_poweroff_s=0\n")
        r = self.go(TestGameSleep.SCRIPT, env={"FAKE_RA_MODE": "wait", "PP_FAKE_SLEEP": "1", "FAKE_RA_LOG": "first-card"},
                    timeout=40)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertRegex(out, r"sleep_enter reason=game poweroff_after_s=0 alarm_rtc=0 rtc=\d+ plugged=0 status=\w+\n")
        self.assertRegex(out, r"game_wake slept=1 monotonic_ms=\d+\n")
        self.assertRegex(out, r"game_prepare gpu=ready gpu_rc=0 ")
        self.assertIn("game_exit rc=", out)
        self.assert_none_gated(out)

    def test_the_lid_in_a_game(self):
        """A plain boot: the lid's sleep in a game has the V4's keys, its reason game_lid; a re-sleep
        on the charger and at Never logs as always; nothing else is new."""
        self.games_in("GBA", "Game.gba")
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), "sleep_poweroff_s=0\n")
        script = TestLidInGame.LAUNCH + "ingame lid 1\n" + TestLidInGame.HOLD
        r = self.go(script, env={"FAKE_RA_MODE": "wait", "PP_FAKE_SLEEP": "1,lid"}, timeout=40)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertEqual(re.findall(r"sleep_enter reason=game_lid poweroff_after_s=0 alarm_rtc=0 rtc=\d+ plugged=0 status=\w+\n", out),
                         [m for m in re.findall(r"sleep_enter [^\n]*\n", out)])
        self.assertEqual(len(re.findall(r"sleep_enter ", out)), 2)
        self.assertIn("lid still_closed\n", out)
        self.assertRegex(out, r"game_wake slept=1 monotonic_ms=\d+\n")
        self.assert_none_gated(out)
        power_supply(self.sysfs, usb=1)  # on the charger: plugged=1 on both lines, the V4's keys otherwise
        write(self.lid, "0\n")
        r = self.go(script, env={"FAKE_RA_MODE": "wait", "PP_FAKE_SLEEP": "1,lid"}, timeout=40)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertRegex(r.stdout, r"sleep_enter reason=game_lid poweroff_after_s=0 alarm_rtc=0 rtc=\d+ plugged=1 status=discharging\n")
        self.assertRegex(r.stdout, r"sleep_woke by=power asleep_s=-?\d+ plugged=1 status=discharging\n")
        self.assert_none_gated(r.stdout)
        write(self.lid, "0\n")
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), "sleep_after_s=900\n")  # the timers only: it sleeps
        r = self.go(script, env={"FAKE_RA_MODE": "wait", "PP_FAKE_SLEEP": "1,lid"}, timeout=40)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("sleep_enter reason=game_lid ", r.stdout)
        self.assertNotIn("game_sleep_skipped", r.stdout)
        self.assert_none_gated(r.stdout)

    def test_auto_power_off_runs_the_same(self):
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), "sleep_poweroff_s=300\n")
        r = self.go("wait\nwaitlog hardware_setup\npress POWER\nwaitsleep 1\nwaitlog power_off reason=asleep\nquit\n",
                    env={"PP_FAKE_SLEEP": "rtc1"},
                    timeout=40)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertRegex(r.stdout, r"sleep_enter reason=button poweroff_after_s=300 alarm_rtc=5300 rtc=\d+ plugged=0 status=\w+\n")
        # the worker's once-a-boot log_prune line can fall between the two
        self.assertRegex(r.stdout, r"sleep_woke by=alarm asleep_s=-?\d+ plugged=0 status=\w+\n(?:\d+ log_prune [^\n]*\n)?"
                                   r"\d+ power_off reason=asleep\n")
        self.assertEqual(read(self.request), "poweroff\n")
        self.assert_none_gated(r.stdout)

    def test_speaker_lines(self):
        r = self.go("wait\nwaitlog speaker_switch on=1 why=start\njack 1\nwaitlog speaker_switch on=0 why=jack\nquit\n",
                    env={"PP_FAKE_JACK": "0"})  # no mixer: failures
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("speaker_switch on=1 why=start rc=-19 ms=", r.stdout)
        self.assertIn("speaker_switch on=0 why=jack rc=-19 ms=", r.stdout)
        path = os.path.join(self.tmp, "mixer")
        r = self.go(f"wait\nwaitlines 1 {path}\njack 1\nwaitlog speaker_switch on=0 why=jack\nquit\n",
                    env={"PP_FAKE_JACK": "0", "PP_FAKE_MIXER": path})
        self.assertNotIn("why=start", r.stdout)
        self.assertIn("speaker_switch on=0 why=jack rc=0 ms=", r.stdout)
        self.assertEqual(read(path), "Speaker Switch=1\nSpeaker Switch=0\n")

    def test_readahead_end_line_only(self):
        env, files, total = TestReadahead.image(self)
        env["PP_RA_DELAY_US"] = "5000"
        r = self.go("wait\nsleep 800\npress DOWN\nwaitlog readahead end\nquit\n", env=env, timeout=40)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertRegex(r.stdout, r"readahead end files=%d bytes=%d ms=\d+ read_ms=\d+ stopped=done restarts=0 "
                                   r"bytes_after_restart=- start_ms=\d+ end_ms=\d+ pauses=\d+ paused_ms=\d+ launch_wait_ms=- launch_wait_bytes=-\n" % (files, total))
        self.assert_none_gated(r.stdout)
        # That one line says when it ran and for how long, on the menu clock: start and end after the
        # first frame, its own time, the reads' time, the pauses.
        line = [l for l in r.stdout.splitlines() if " readahead end " in l][0]
        f = dict(w.split("=", 1) for w in line.split()[3:])
        # The first frame's own time (frontend_start's at_ms plus first_frame's ms_since_start): the first_frame line's
        # stamp can come a millisecond or more after it.
        start = int(re.search(r" frontend_start at_ms=(\d+)", r.stdout).group(1))
        first = start + int(re.search(r" first_frame ms_since_start=(\d+)", r.stdout).group(1))
        logged = int(line.split()[0])
        # Logged at or after its end (the line's time comes later than end_ms's read: a busy host can hold the thread
        # in between); its fields from the same two clock reads.
        self.assertGreaterEqual((logged - first) - int(f["end_ms"]), 0)
        self.assertLessEqual(abs(int(f["end_ms"]) - int(f["start_ms"]) - int(f["ms"])), 1)  # bound: rounding only
        self.assertGreaterEqual(int(f["read_ms"]), 0)
        self.assertGreaterEqual(int(f["start_ms"]), 0)
        self.assertEqual(f["pauses"], "0")
        self.assertEqual(f["paused_ms"], "0")

    def test_with_the_word_and_the_test_mode_alone(self):
        r = self.go("wait\nwaitlog power_supplies found=\nquit\n", env={"pp_testlog": "1"}, timeout=40)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertLess(r.stdout.index("first_frame "), r.stdout.index("testlog on=1\n"))
        self.assertIn("power_supplies found=", r.stdout)
        self.assertNotIn("hwtest", r.stdout)
        r = self.go("wait\nwaitlog readahead end\nquit\n", env={"pp_hwtest": "1"}, timeout=40)  # readahead end: the start's last work
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("hwtest on=1", r.stdout)
        self.assert_none_gated(r.stdout)


class WifiBase(Base):
    """The V4 tests' stand-in ppwifi, pptime and ppxfer, and the summary file."""

    SCAN = "".join(f"02:00:00:00:00:0{i}\t2412\t{sig}\t{flags}\t{name}\n" for i, (sig, flags, name) in enumerate([
        (-40, "[WPA2-PSK-CCMP][ESS]", "Home"), (-50, "[ESS]", "Cafe Free"), (-60, "[WPA2-PSK-CCMP][ESS]", "Neighbour"),
        (-65, "[WPA2-PSK-CCMP][ESS]", "Four"), (-66, "[WPA2-PSK-CCMP][ESS]", "Five"), (-67, "[ESS]", "Six"),
        (-68, "[ESS]", "Seven"), (-70, "[WPA2-SAE-CCMP][SAE-H2E][ESS]", "New WPA3"),
        (-85, "[WPA2-PSK-CCMP][ESS]", "The Quite Long Network Name 1234")]))

    def setUp(self):
        super().setUp()
        self.games_in("GBA", "G.gba")
        fakes = _stand_ins()
        self.wrun = os.path.join(self.tmp, "ppwifi-run")
        self.xrun = os.path.join(self.tmp, "ppxfer-run")
        self.wlib = os.path.join(self.tmp, "a10lib")
        for d in (self.wrun, self.xrun, self.wlib):
            os.makedirs(d, exist_ok=True)
        write(os.path.join(self.tmp, "device.conf"), "PPWIFI_IFACE=wlan0\n")
        for name, key in (("ppwifi", "FAKE_PPWIFI"), ("pptime", "FAKE_PPTIME"), ("ppxfer", "FAKE_PPXFER")):
            write(os.path.join(self.wlib, name), fakes[key])
            os.chmod(os.path.join(self.wlib, name), 0o755)
        for name in ("ppsntp", "ppxferd"):
            write(os.path.join(self.tmp, name), "#!/bin/sh\nexit 0\n")
            os.chmod(os.path.join(self.tmp, name), 0o755)
        self.scan_file = os.path.join(self.tmp, "scan.txt")
        write(self.scan_file, self.SCAN)
        self.wenv = {"PP_PPWIFI_CONF": os.path.join(self.tmp, "device.conf"), "PP_PPWIFI_RUN": self.wrun,
                     "PAPERPLANE_LIB": self.wlib, "FAKE_SCAN_FILE": self.scan_file, "PP_SNTP": os.path.join(self.tmp, "ppsntp"),
                     "PP_PPXFER_RUN": self.xrun, "PP_XFERD": os.path.join(self.tmp, "ppxferd"),
                     "PP_FAKE_TIME": "1794571200"}

    def state(self, **fields):
        base = {"wifi": "off", "link": "DOWN", "ssid_hex": "", "ip": "", "connected": "0", "scan": "idle",
                "scan_count": "0", "connect": "idle", "connect_ssid_hex": "", "connect_reason": ""}
        base.update(fields)
        for k, v in base.items():
            write(os.path.join(self.wrun, f"f_{k}"), v)
        write(os.path.join(self.wrun, "summary"), "gen=1\n" + "".join(f"{k}={v}\n" for k, v in base.items()))

    def state_cmd(self, **fields):
        """The script's "run" line that makes the state as state() writes it, at that point of the script."""
        real, self.wrun = self.wrun, os.path.join(self.tmp, "wifi-next")
        os.makedirs(self.wrun, exist_ok=True)
        try:
            self.state(**fields)
        finally:
            stage, self.wrun = self.wrun, real
        script = os.path.join(self.tmp, "wifi-next.sh")  # a script line holds at most 255 characters
        write(script, f"cp '{stage}'/f_* '{real}'/ && cp '{stage}'/summary '{real}'/summary.new && "
                      f"mv '{real}'/summary.new '{real}'/summary\n")
        return f"run sh {script}\n"

    def wgo(self, script, env=None):
        e = dict(self.wenv)
        e.update(env or {})
        return self.go(script, env=e)


class TestWifi(WifiBase):
    """PaperPlane's Wi-Fi, time and file transfer on this platform (the V4's rows, screens and words),
    with the V4 tests' stand-ins; every screen at 720x480 (PNGs in the tour)."""

    def test_rows_in_the_v4_places(self):
        self.state(wifi="on", link="COMPLETED", ssid_hex="486f6d65", ip="192.0.2.20/24", connected="1")
        # Network (R1 twice): Wi-Fi; back to General (L1 twice): Time & language's
        # Set time automatically, then Apps (L1 from General goes round).
        r = self.wgo("waitall\npress START\npress R1\npress R1\nsnap top\npress L1\npress L1\n" + "press DOWN\n" * 2 + "press A\n" +
                     "press DOWN\n" * 2 + "snap time\npress B\npress L1\nsnap files\npress DOWN\nsnap xfer\npress DOWN\nsnap ra\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        for snap, png in (("top", "30-settings-wifi-row"), ("time", "31-settings-time-auto-row"),
                          ("xfer", "32-settings-xfer-row"), ("ra", "33-settings-ra-row-after-xfer"),
                          ("files", "files-00-settings-row-with-wifi")):
            self.keep(snap, png)
        # Row by row: Wi-Fi on Network; General's Time & language, Set time automatically; Apps' Files, File
        # transfer, the RetroArch rows: the selection's place tells.
        with open(BIN, "rb") as fh:
            data = fh.read()
        for text in (b"Wi-Fi\0", b"Set time automatically\0", b"File transfer\0", b"Files\0"):
            self.assertIn(text, data)
        # A opens the row under the cursor: the Wi-Fi screen on Network, Files and the transfer screen on Apps (from Network,
        # L1 to Appearance, General, then round to Apps).
        r = self.wgo("waitall\npress START\npress R1\npress R1\npress A\nwaitlog wifi_screen_host\nsnap wifi\npress B\n" + "press L1\n" * 3 +
                     "press A\nwaitfiles\npress B\npress DOWN\npress A\nwaitlog xfer_screen on \nsnap xfer-on\npress B\n"
                     "waitlog xfer_screen close\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("wifi_screen open", r.stdout)
        self.assertLess(r.stdout.index("files_screen open"), r.stdout.index("files_screen close"))
        self.assertLess(r.stdout.index("files_screen close"), r.stdout.index("xfer_screen open wifi_connected=1"))
        self.keep("wifi", "34-wifi-screen-connected")
        self.keep("xfer-on", "35-xfer-on")

    def test_no_wifi_in_the_image_no_rows(self):
        os.remove(os.path.join(self.tmp, "device.conf"))
        r = self.wgo("waitall\npress START\npress R1\npress R1\npress A\nsnap s\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertNotIn("wifi_", r.stdout)
        self.assertNotIn("wifi_screen open", r.stdout)

    def test_screens_fit_720x480(self):
        self.state(wifi="off")
        # The screen's own state (host log wifi_screen_host): off, then the scan running, then the list in.
        script = ("waitall\npress START\npress R1\npress R1\npress A\nwaitlog wifi_screen_host networks=0 scan=0\nsnap off\npress A\n"
                  "waitlog wifi_screen_host networks=0 scan=1\nsnap scanning\nwaitlog wifi_screen_host networks=9 scan=2\n"
                  "snap list\n" + "press DOWN\n" * 9 + "snap list-end\n" + "press UP\n" * 6 + "press A\nsnap kb\n"
                  "press X\nsnap kb-shift\npress SELECT\npress B\nwaitlog wifi_screen close\nsnap settings\nquit\n")
        r = self.wgo(script, env={"FAKE_SCAN_S": "1.5"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        for snap, png in (("off", "36-wifi-off"), ("scanning", "37-wifi-scanning"), ("list", "38-wifi-list"),
                          ("list-end", "39-wifi-list-scrolled"), ("kb", "40-wifi-keyboard"),
                          ("kb-shift", "41-wifi-keyboard-shift")):
            self.keep(snap, png)
            self.assertTrue(os.path.exists(os.path.join(self.frames, snap + ".fb")), snap)
        # Nothing drawn over the footer: its bar's colour on a line just above the hints.
        for snap in ("list", "list-end", "kb"):
            px = self.frame(snap)
            self.assertEqual(self.pixel(px, 3, H - FOOT_H + 2), BAR, snap)
        # An upload in progress: its lines above the footer too.
        name = "Pokemon Emerald (Europe).gba".encode().hex()
        self.state(wifi="on", link="COMPLETED", ssid_hex="486f6d65", ip="192.0.2.20/24", connected="1")
        write(os.path.join(self.wlib, "ppxfer"), "#!/bin/sh\necho \"$1\" >>\"$PP_PPXFER_RUN/calls\"\n"
              "printf 'k7m2p-x9q4t\\n' >\"$PP_PPXFER_RUN/pass\"\n")
        write(os.path.join(self.xrun, "summary"), "state=on\nurl=http://192.0.2.20/\nuser=paperplane\nclients=2\n"
              f"uploading=1\nupload_name_hex={name}\nupload_done=6291456\nupload_total=16777216\nuploads=3\n")
        r = self.wgo("waitall\npress START\npress L1\npress DOWN\npress A\nwaitlog xfer_screen on \nsnap upload\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.keep("upload", "42-xfer-upload")
        px = self.frame("upload")
        self.assertEqual(self.pixel(px, 3, H - FOOT_H + 2), BAR)

    def test_sleep_calls_ppwifi_as_on_the_v4(self):
        self.state(wifi="on", link="COMPLETED", ssid_hex="486f6d65", ip="192.0.2.20/24", connected="1")
        r = self.wgo("wait\npress POWER\nwaitsleep 1\nwaitlog host wifi resume\nquit\n", env={"PP_FAKE_SLEEP": "1"})
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout
        self.assertLess(out.index("host wifi suspend"), out.index("host sleep"))
        self.assertGreater(out.index("host wifi resume"), out.index("sleep_wake "))


class TestWifiIcon(WifiBase):
    """The status bar's Wi-Fi icon without the 5 s lag (src/core/battery.h): the summary alone every
    0.5 s while Wi-Fi is on and not yet connected, and closely for 3 s after ppwifi is asked to
    bring it back; nothing extra while it is off or connected. "host wifi_fast_read" counts those
    reads; with pp_testlog=1 a wifi_icon line marks each change of the icon."""

    def fast_ms(self, out):
        return [int(l.split()[0]) for l in out.splitlines() if " note host wifi_fast_read " in l]

    def ms_of(self, out, text):
        return int([l for l in out.splitlines() if text in l][0].split()[0])

    def test_on_and_not_connected_noticed_within_half_a_second(self):
        self.state(wifi="on", link="SCANNING", connected="0")
        later = self.state_cmd(wifi="on", link="COMPLETED", ssid_hex="486f6d65", ip="192.0.2.20/24", connected="1")
        # The state turns connected after two fast reads; then the icon changes, and the reads get a moment to stop.
        r = self.wgo("wait\nwaitcount 2 host wifi_fast_read\n" + later + "waitlog wifi_icon icon=connected\nsleep 400\n"
                     "quit\n", env={"pp_testlog": "1"})
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout
        self.assertRegex(out, r"wifi_icon icon=connected fast=1 lag_ms=-?\d+\n")
        seen = self.ms_of(out, "wifi_icon icon=connected")
        self.assertLess(seen - self.ms_of(out, "battery_first "), 5000)  # bound: before the 5 s reading
        fast = self.fast_ms(out)
        self.assertGreaterEqual(len([m for m in fast if m <= seen]), 2)
        self.assertEqual([m for m in fast if m > seen], [])  # connected: back to the 5 s readings

    def test_nothing_extra_while_off_or_connected(self):
        for fields in ({"wifi": "off"}, {"wifi": "on", "link": "COMPLETED", "ssid_hex": "486f6d65", "ip": "192.0.2.20/24",
                                         "connected": "1"}):
            self.state(**fields)
            r = self.wgo("wait\nsleep 2000\nquit\n", env={"pp_testlog": "1"})
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual(self.fast_ms(r.stdout), [], fields)
            self.assertNotIn("wifi_icon", r.stdout)  # no change, no line

    def test_no_wifi_in_the_image_nothing(self):
        os.remove(os.path.join(self.tmp, "device.conf"))
        self.state(wifi="on", connected="0")
        r = self.wgo("wait\npress POWER\nwaitsleep 1\nsleep 1500\nquit\n", env={"PP_FAKE_SLEEP": "1"})
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.fast_ms(r.stdout), [])

    def test_at_most_the_bound_then_the_5_s_readings(self):
        self.state(wifi="on", link="SCANNING", connected="0")
        r = self.wgo("wait\nsleep 3000\nquit\n", env={"PP_WIFI_FAST_FOR_MS": "1000"})
        self.assertEqual(r.returncode, 0, r.stderr)
        since = [int(m) for m in re.findall(r" host wifi_fast_read since_pending_ms=(\d+)", r.stdout)]
        self.assertGreaterEqual(len(since), 1, r.stdout)
        self.assertEqual([m for m in since if m >= 1000], [], since)

    def test_watched_after_a_wake_with_wifi_on_not_with_it_off(self):
        self.state(wifi="on", link="COMPLETED", ssid_hex="486f6d65", ip="192.0.2.20/24", connected="1")
        script = "wait\nwaitbattery\npress POWER\nwaitsleep 1\nsleep 4500\nquit\n"  # Wi-Fi on known before the sleep
        r = self.wgo(script, env={"PP_FAKE_SLEEP": "1"})
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout
        resume = self.ms_of(out, "note host wifi resume")
        fast = self.fast_ms(out)
        self.assertEqual([m for m in fast if m < resume], [])
        self.assertGreaterEqual(len(fast), 5)  # now, then every 0.5 s for 3 s
        self.assertLessEqual(len(fast), 8)  # connected: the watch ends, nothing after it (by count)
        self.state(wifi="off")
        r = self.wgo(script, env={"PP_FAKE_SLEEP": "1"})
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.fast_ms(r.stdout), [])

    def test_after_a_game_that_slept_watched_only_with_wifi_on(self):
        """A game's sleep: ppwifi resume right after the game's wake,
        while the game runs; the close watch only with Wi-Fi on before the sleep, from the game's end (the
        status thread reads nothing during a game)."""
        # The game ends by itself after about 2.6 s (a Power hold in a game now powers off: resume into game).
        script = ("wait\nwaitall\npress A\nwait\npress A\ningame down POWER\ningame up POWER\n"
                  "ingame sleep 1500\nsleep 1500\nquit\n")
        for fields, watched in (({"wifi": "on", "link": "COMPLETED", "ssid_hex": "486f6d65", "ip": "192.0.2.20/24",
                                  "connected": "1"}, True), ({"wifi": "off"}, False)):
            self.state(**fields)
            r = self.wgo(script, env={"FAKE_RA_MODE": "wait", "PP_FAKE_SLEEP": "1", "FAKE_RA_WAIT": "120", "FAKE_RA_END_RC": "0"})
            self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
            out = r.stdout
            self.assertLess(out.index("game_wake "), out.index("host wifi resume"), fields)
            self.assertLess(out.index("host wifi resume"), out.index("game_exit "), fields)
            fast = self.fast_ms(out)
            self.assertEqual([m for m in fast if m < self.ms_of(out, "game_exit ")], [], fields)
            if watched:
                self.assertGreaterEqual(len(fast), 2, out)
            else:
                self.assertEqual(fast, [], fields)

    def test_the_line_only_with_the_test_logging_word(self):
        """Without pp_testlog (pp_hwtest or not) the fast reads are the same, and no wifi_icon line."""
        for env in ({"pp_testlog": None}, {"pp_testlog": None, "pp_hwtest": "1"}):
            self.state(wifi="on", link="SCANNING", connected="0")
            later = self.state_cmd(wifi="on", link="COMPLETED", ssid_hex="486f6d65", ip="192.0.2.20/24", connected="1")
            r = self.wgo("wait\nwaitcount 2 host wifi_fast_read\n" + later + "sleep 1000\nquit\n", env=env)
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertNotIn("wifi_icon", r.stdout)
            self.assertGreaterEqual(len(self.fast_ms(r.stdout)), 2, env)


# Files (src/features/files_screen.h, src/features/fileops.h), fitted to
# 720x480: 9 rows in the list (11 at 540), the actions' box between the title bar
# and the footer; every other panel as on the V4. Settings > Apps here without Wi-Fi
# (L1 from General goes round to it): Files, "Open RetroArch", "Reset RetroArch", "Input test"; up from the top
# goes round to the last, so four ups reach Files, as on the V4. GAMES at the top, in order: Bios, Inbox
# (the tests'), PaperPlane, Roms, Saves, States; Roms holds every system's folder.
FILES_OPEN = "waitall\npress START\npress L1\npress UP\npress UP\npress UP\npress UP\npress A\nwaitfiles\n"
TO_INBOX = "press DOWN\npress A\nwaitfiles\n"                      # from the top, Bios selected
# Roms/ in Files: the chip's system folders (the menu makes them all), by name (fileops' order, as in Python
# for these names: 32X, DC, GB, GBA, ...).
ROMS_ROWS = sorted(map(folder_of, chip_systems("h700")), key=str.lower)


def roms_to(folder):
    """From Roms/'s first row to a system folder's row."""
    return "press DOWN\n" * ROMS_ROWS.index(folder_of(folder))


INBOX_TO_GBA = ("press B\nwaitfiles\npress DOWN\npress DOWN\npress A\nwaitfiles\n" +   # the top, Inbox; Roms
                roms_to("GBA") + "press A\nwaitfiles\n")
FILES_LIST_Y, FILES_ROW_H, FILES_ROWS = 88, 34, 10  # 10 rows: the one-line footer leaves room
BIG = 4500000  # bytes: five chunks of 1 MiB, so a slowed copy takes a while
ACCENT = (0x3D, 0x80, 0x15)  # B, G, R of the default accent, Green (theme.c), the highlight
WARN = (0x4E, 0xC1, 0xF2)         # B, G, R of COL_WARN 0xF2C14E
THUMB = (0x63, 0x55, 0x4A)        # B, G, R of COL_THUMB 0x4A5563


def touch(path, data=b""):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as fh:
        fh.write(data)


class TestTestMark(WifiBase):
    """A test boot's mark (src/core/testlog.h, src/core/ui.c pp_ui_draw), as on the V4 (tests/test_menu.py
    TestTestBoot): TEST in the title's colour beside the clock or the message, from the first redraw
    after the word was read, never on the first frame; the title is what gets shorter. From the
    right: 16 px, the percent, 6 px, the battery's 29, 14 px, the clock or the message with the Wi-Fi
    icon's two columns after it, the mark's six columns before it (TEST 8 px into them)."""

    TEXT, DIM, WARN = (0xED, 0xEA, 0xE8), (0xA0, 0x94, 0x8A), (0x4E, 0xC1, 0xF2)  # B, G, R (ui_colours.h)
    LONG = "A Very Long Folder Name For The Title Bar"
    SCRIPT = ("waitall\nwaitbattery\nsnap main\npress START\nsnap set\npress START\npress A\nwait\npress A\nwait\n"
              "snap long\npress B\npress B\npress VOLDOWN\nsnap osd\nquit\n")

    def setUp(self):
        super().setUp()
        self.games_in(os.path.join("GBA", self.LONG), "Inside.gba")
        self.state(wifi="on", link="COMPLETED", ssid_hex="486f6d65", ip="192.0.2.20/24", connected="1")

    def settings(self, text):
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), text)

    def columns(self, data, x0, x1):
        return {self.pixel(data, x, y) for y in range(0, TITLE_H - 3) for x in range(max(x0, 0), x1)}

    def mark_x(self, right_cols, wifi=True):
        rx = W - 16 - (len("67%") * 12 + 6 + 29 + 14)
        return rx - (6 + right_cols + (2 if wifi else 0)) * 12 + 8

    def check_mark(self, name, right_cols, wifi=True):
        p, x = self.frame(name), self.mark_x(right_cols, wifi)
        self.assertIn(self.TEXT, self.columns(p, x, x + 48), name)
        self.assertEqual(self.columns(p, x - 16, x) | self.columns(p, x + 48, x + 64), {BAR}, name)
        return p, x

    def test_never_on_the_first_frame_then_only_the_title_bar_differs(self):
        shots = {}
        for word, tag in (("1", "mark"), (None, "nomark")):
            self.settings("clock=24\n")  # each run the same (VOLDOWN saves the volume)
            r = self.wgo(self.SCRIPT, env={"pp_testlog": word})
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual(r.stdout.count("testlog on=1"), 1 if word else 0)
            shots[tag] = {n: self.frame(n) for n in ("first", "main", "set", "long", "osd")}
            for snap, png in (("main", "main"), ("set", "settings"), ("long", "longtitle"), ("osd", "message")):
                self.keep(snap, f"testboot-h700-{png}-{tag}")
        self.assertEqual(shots["mark"]["first"], shots["nomark"]["first"])
        for n in ("main", "set", "long", "osd"):
            a, b = shots["mark"][n], shots["nomark"][n]
            rows = [y for y in range(H) if a[y * W * 4:(y + 1) * W * 4] != b[y * W * 4:(y + 1) * W * 4]]
            self.assertTrue(rows and max(rows) < TITLE_H, (n, rows))

    def test_beside_the_clock_or_the_message_and_the_long_title_shorter(self):
        self.settings("clock=24\n")
        r = self.wgo(self.SCRIPT, env={"pp_testlog": "1"})
        self.assertEqual(r.returncode, 0, r.stderr)
        for n in ("main", "set", "long"):
            p, x = self.check_mark(n, len("12:00"))
            self.assertIn(self.DIM, self.columns(p, x + 64, x + 64 + 5 * 12), n)  # the clock after the gap
        p, x = self.check_mark("osd", len("Vol 14"))
        self.assertIn(self.WARN, self.columns(p, x + 64, x + 64 + 6 * 12))
        p, x = self.check_mark("long", len("12:00"))
        self.assertIn(self.TEXT, self.columns(p, 16, x - 16))  # the title, cut before the gap

    def test_with_the_clock_off_the_mark_takes_its_place(self):
        self.settings("clock=off\n")
        for word, tag in (("1", "mark"), (None, "nomark")):
            r = self.wgo("waitall\nwaitbattery\nsnap main\npress A\nwait\npress A\nwait\nsnap long\nquit\n",
                         env={"pp_testlog": word})
            self.assertEqual(r.returncode, 0, r.stderr)
            self.keep("main", f"testboot-h700-clockoff-{tag}")
            self.keep("long", f"testboot-h700-clockoff-longtitle-{tag}")
            if word:
                for n in ("main", "long"):
                    self.check_mark(n, 0)


class TestFiles(Base):
    """Files on this platform: the V4's screen, actions, rules and words, at 720x480 (PNGs in the
    tour, files-NN-*). GAMES is FAT on the device (the menu mounts it as vfat, as on the V4)."""

    def setUp(self):
        super().setUp()
        touch(os.path.join(self.games, "Roms", "gba", "Zelda.gba"), b"z" * 3000)
        self.inbox = os.path.join(self.games, "Inbox")
        os.makedirs(self.inbox)
        self.gba = os.path.join(self.games, "Roms", "gba")
        self.fenv = {"PP_FAKE_FREE_BYTES": str(12 * 1024 ** 3)}

    def fgo(self, script, env=None, timeout=60):
        e = dict(self.fenv)
        e.update(env or {})
        r = self.go(script, env=e, timeout=timeout)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        return r

    def px(self, name, x, y):
        return self.pixel(self.frame(name), x, y)

    def selected_row(self, name):
        for row in range(FILES_ROWS):
            if self.px(name, 600, FILES_LIST_Y + row * FILES_ROW_H + 3) == ACCENT:
                return row
        return None

    def warned(self, name):
        """The footer shows a note in the warning colour."""
        p = self.frame(name)
        return any(self.pixel(p, x, y) == WARN for y in range(H - FOOT_H + 8, H - 8) for x in range(16, 400))

    def bars_clear(self, name):
        """Nothing drawn over the title bar (above its accent rule) or the footer's upper edge."""
        p = self.frame(name)
        self.assertEqual(self.pixel(p, W // 2, TITLE_H - 6), BAR, name)
        self.assertEqual(self.pixel(p, 3, H - FOOT_H + 2), BAR, name)
        self.assertEqual(self.pixel(p, W - 4, H - FOOT_H + 2), BAR, name)

    def banners(self, out):
        return [line.split(" host banner ", 1)[1] for line in out.splitlines() if " host banner " in line]

    def leftovers(self):
        found = []
        for d, dirs, files in os.walk(self.games):
            found += [os.path.join(d, n) for n in dirs + files if n.startswith(".pp-")]
        if os.path.exists(os.path.join(self.games, "PaperPlane", "files-temp.txt")):
            found.append("files-temp.txt")
        return found

    def test_row_browse_sizes_free_space_scroll_and_back(self):
        touch(os.path.join(self.inbox, "Metroid Fusion (USA).gba"), b"m" * 1536)
        touch(os.path.join(self.inbox, "Docs", "readme.txt"), b"r")
        os.makedirs(os.path.join(self.inbox, "Empty"))
        script = ("waitall\npress START\npress L1\npress UP\npress UP\npress UP\npress UP\nsnap row\npress A\nwaitfiles\nsnap root\n" + TO_INBOX +
                  "snap inbox\npress DOWN\npress A\nwaitfiles\nsnap empty\npress B\nwaitfiles\npress B\nwaitfiles\nsnap root2\n"
                  "press DOWN\npress DOWN\npress A\nwaitfiles\nsnap roms\n" + "press DOWN\n" * 12 + "snap roms-scrolled\n"
                  "press RIGHT\nsnap roms-page\npress B\nwaitfiles\npress A\nwaitfiles\n"
                  + roms_to("GBA") + "press A\nwaitfiles\nsnap gba\npress B\nwaitfiles\npress B\nwaitfiles\n"
                  "press B\nsnap settings\npress B\nsnap systems\nquit\n")
        r = self.fgo(script)
        out = r.stdout
        self.assertIn("files_screen open", out)
        self.assertIn("files_screen close", out)
        for snap, png in (("row", "files-01-settings-row"), ("root", "files-02-games"), ("inbox", "files-03-folder-sizes"),
                          ("empty", "files-06-empty-folder"), ("roms", "files-04-roms-protected"),
                          ("roms-scrolled", "files-07-roms-scrolled"), ("roms-page", "files-08-roms-next-page"),
                          ("gba", "files-05-gba")):
            self.keep(snap, png)
            self.bars_clear(snap)
        self.assertEqual(self.selected_row("root"), 0)
        self.assertEqual(self.selected_row("root2"), 1, "back on the folder it came from")
        self.assertEqual(self.selected_row("roms"), 0)
        self.assertEqual(self.selected_row("roms-scrolled"), FILES_ROWS - 1, "the list scrolls at its last row")
        self.assertEqual(self.selected_row("gba"), 0)
        self.assertNotEqual(self.frame("root"), self.frame("inbox"))
        # The scroll bar, beside the rows, on the chip's system folders.
        self.assertEqual(self.px("roms", W - 5, FILES_LIST_Y + 2), THUMB)
        self.assertNotEqual(self.px("roms", W - 5, FILES_LIST_Y + FILES_ROWS * FILES_ROW_H + 2), THUMB)
        # Closed: Settings with Files still selected.
        self.assertEqual(self.frame("row")[:W * 4 * 420], self.frame("settings")[:W * 4 * 420])

    def test_nothing_runs_until_it_opens(self):
        r = self.fgo("waitall\npress A\nwait\npress A\nwaitlog menu_back\npress START\nsnap s\nquit\n")
        self.assertNotIn("files_", r.stdout)
        self.assertIn("game_launch system=GBA", r.stdout)

    def test_new_folder_rename_case_only_bad_name_and_clash(self):
        script = (FILES_OPEN + TO_INBOX +
                  "press Y\n" + "press DOWN\n" * 5 + "press A\nsnap kb\n"                     # New folder
                  "press A\npress START\nwaitfiles\nsnap made\n"                                 # "q"
                  "press Y\npress DOWN\npress DOWN\npress A\nsnap kb-rename\n"                   # Rename: "q" there
                  "press B\npress X\npress A\npress START\nwaitfiles\nsnap renamed\n"            # "Q": case only
                  "press Y\npress DOWN\npress DOWN\npress A\n"
                  "press DOWN\npress LEFT\npress LEFT\npress A\npress START\nsnap bad\npress SELECT\n"   # "Q.": refused
                  "press Y\n" + "press DOWN\n" * 5 + "press A\npress A\npress START\nwaitfiles\n"
                  "snap clash\nquit\n")                                                          # "q" again: clash
        r = self.fgo(script)
        out = r.stdout
        self.assertEqual(os.listdir(self.inbox), ["Q"])
        self.assertIn("files_mkdir path=Inbox/q", out)
        self.assertIn("files_rename path=Inbox/q to=Q case_only=1", out)
        self.assertEqual(out.count("files_mkdir"), 1, "the clash made nothing")
        self.assertEqual(self.banners(out), ["Folder created", "Renamed", "Name already in use"])
        self.assertEqual(self.leftovers(), [])
        for snap, png in (("kb", "files-10-new-folder-keyboard"), ("made", "files-11-folder-made"),
                          ("kb-rename", "files-12-rename-keyboard"), ("renamed", "files-13-renamed-case-only"),
                          ("bad", "files-14-name-fat-refuses"), ("clash", "files-15-name-clash")):
            self.keep(snap, png)
            self.bars_clear(snap)
        self.assertTrue(self.warned("clash"))

    def test_copy_with_progress_then_cancel(self):
        data = bytes(range(256)) * (BIG // 256)
        touch(os.path.join(self.inbox, "Metroid.gba"), data)
        script = (FILES_OPEN + TO_INBOX + "press Y\npress A\nsnap clip\n" + INBOX_TO_GBA +
                  "press START\nsleep 500\nsnap copying\nwaitfiles\nsnap copied\n"
                  "press START\nsleep 500\npress B\nsnap cancelling\nwaitfiles\nsnap cancelled\nquit\n")
        r = self.fgo(script, env={"PP_FAKE_COPY_DELAY_US": "300000"})
        out = r.stdout
        with open(os.path.join(self.gba, "Metroid.gba"), "rb") as fh:
            self.assertEqual(fh.read(), data)
        self.assertFalse(os.path.exists(os.path.join(self.gba, "Metroid (2).gba")))
        self.assertEqual(self.leftovers(), [])
        self.assertRegex(out, r"files_copy path=Inbox/Metroid.gba to=Roms/gba name=Metroid.gba bytes=%d files=1 ms=\d+ "
                              r"result=ok" % len(data))
        self.assertIn("files_cancel job=copy", out)
        self.assertEqual(self.px("copying", 110, 200), BAR, "the progress panel")
        self.assertEqual(self.banners(out), ["Copy Metroid.gba", "Copied", "Copy cancelled"])
        for snap, png in (("clip", "files-20-copy-chosen"), ("copying", "files-21-copy-progress"),
                          ("copied", "files-22-copied"), ("cancelling", "files-23-cancelling"),
                          ("cancelled", "files-24-copy-cancelled")):
            self.keep(snap, png)
            self.bars_clear(snap)
        m = re.findall(r"key_to_screen max_ms=(\d+) keys=(\d+) at=menu_exit", out)
        self.assertTrue(m, out)
        self.assertLess(int(m[-1][0]), 300, m)  # bound: no key waited for one of the copy's 300 ms pieces

    def test_a_new_system_appears_and_an_emptied_one_goes(self):
        touch(os.path.join(self.inbox, "Mario.nes"), b"n" * 100)
        script = (FILES_OPEN + TO_INBOX + "press Y\npress DOWN\npress A\n"
                  "press B\nwaitfiles\npress DOWN\npress DOWN\npress A\nwaitfiles\n" + roms_to("NES") +
                  "press A\nwaitfiles\npress START\nwaitfiles\npress B\nwaitfiles\npress B\nwaitfiles\npress B\npress B\n"
                  "waitall\nsnap systems\nquit\n")
        r = self.fgo(script)
        self.assertIn("files_move path=Inbox/Mario.nes to=Roms/nes", r.stdout)
        self.assertIn("files_lists renewed=0 systems=2 was=1", r.stdout)
        self.keep("systems", "files-31-systems-after-move")
        script = (FILES_OPEN + "press DOWN\npress DOWN\npress DOWN\npress A\nwaitfiles\n" + roms_to("GBA") + "press A\n"
                  "waitfiles\npress Y\npress DOWN\npress DOWN\npress DOWN\npress A\npress A\nwaitfiles\nquit\n")
        r = self.fgo(script)
        self.assertIn("files_delete path=Roms/gba/Zelda.gba items=1", r.stdout)
        self.assertIn("files_lists renewed=1 systems=1 was=2", r.stdout)

    def test_move_and_delete_with_confirmation(self):
        touch(os.path.join(self.inbox, "Old.gba"), b"o" * 10)
        for rel in ("Dir/x.gba", "Dir/sub/y.gba"):
            touch(os.path.join(self.inbox, rel), b"x")
        script = (FILES_OPEN + TO_INBOX + "press DOWN\npress Y\npress DOWN\npress A\n" + INBOX_TO_GBA +
                  "press START\nwaitfiles\nsnap moved\n"
                  "press Y\npress DOWN\npress DOWN\npress DOWN\npress A\nsnap ask\npress B\nsnap no\n"
                  "press Y\npress DOWN\npress DOWN\npress DOWN\npress A\npress A\nwaitfiles\nsnap deleted\n"
                  "press B\nwaitfiles\npress B\nwaitfiles\npress UP\npress UP\npress A\nwaitfiles\n"
                  "press Y\npress DOWN\npress DOWN\npress DOWN\npress A\nsnap ask-dir\npress A\nwaitfiles\nsnap dir-gone\nquit\n")
        r = self.fgo(script)
        out = r.stdout
        self.assertIn("files_move path=Inbox/Old.gba to=Roms/gba", out)
        self.assertIn("files_delete path=Roms/gba/Old.gba items=1", out)
        self.assertRegex(out, r"files_delete path=Inbox/Dir items=4 ms=\d+ result=ok")
        self.assertEqual(out.count("files_delete"), 2, "B said no the first time")
        self.assertEqual(self.banners(out), ["Move Old.gba", "Moved", "Deleted", "Deleted"])
        self.assertEqual(os.listdir(self.inbox), [])
        self.assertTrue(os.path.exists(os.path.join(self.gba, "Zelda.gba")))
        self.assertEqual(self.px("ask", 110, 245), BAR)
        for snap, png in (("moved", "files-40-moved"), ("ask", "files-41-delete-ask"), ("deleted", "files-42-deleted"),
                          ("ask-dir", "files-43-delete-folder-ask"), ("dir-gone", "files-44-folder-deleted")):
            self.keep(snap, png)
            self.bars_clear(snap)

    def test_protected_folders_are_refused_and_the_actions_fit(self):
        touch(os.path.join(self.inbox, "x.gba"), b"x")
        script = (FILES_OPEN + "press DOWN\npress DOWN\npress DOWN\npress Y\nsnap roms-actions\n"   # Roms
                  "press DOWN\npress DOWN\npress DOWN\npress A\nsnap roms-refused\n"                # Delete
                  "press DOWN\npress Y\npress DOWN\npress DOWN\npress A\nsnap saves-refused\n"      # Saves: Rename
                  "press UP\npress A\nwaitfiles\npress DOWN\npress DOWN\npress Y\npress DOWN\npress A\n"  # Roms/gba: Move
                  "press B\nwaitfiles\npress UP\npress A\nwaitfiles\nsnap paperplane\n"            # PaperPlane
                  "press Y\n" + "press DOWN\n" * 5 + "press A\nsnap pp-refused\n"            # New folder
                  "press B\nwaitfiles\npress UP\npress A\nwaitfiles\npress Y\npress A\npress B\nwaitfiles\n"  # copy x.gba
                  "press DOWN\npress A\nwaitfiles\npress START\nwaitfiles\nsnap pp-paste\nquit\n")       # into PaperPlane
        r = self.fgo(script)
        out = r.stdout
        for word in ("files_mkdir", "files_move", "files_delete", "files_rename", "files_copy"):
            self.assertNotIn(word, out)
        for d in ("Roms", "Saves", "Roms/gba", "PaperPlane"):
            self.assertTrue(os.path.isdir(os.path.join(self.games, d)), d)
        self.assertEqual(os.listdir(self.inbox), ["x.gba"])
        self.assertEqual(self.banners(out), ["Protected item", "Protected item", "Protected item", "Read-only folder",
                                             "Copy x.gba", "Read-only folder"])
        for snap in ("roms-refused", "saves-refused", "pp-refused", "pp-paste"):
            self.assertTrue(self.warned(snap), snap)
        # The actions' box (nine rows): centred between the title bar and the footer, its top rule at 65
        # (the one-line footer leaves room around it).
        self.assertEqual(self.px("roms-actions", 300, 65), THUMB)
        self.bars_clear("roms-actions")
        self.assertEqual(self.px("roms-actions", 101, 429), BAR, "the box's last line, above the footer")
        for snap, png in (("roms-actions", "files-50-roms-actions"), ("roms-refused", "files-51-protected-refused"),
                          ("paperplane", "files-52-paperplane-read-only"), ("pp-paste", "files-53-paste-refused")):
            self.keep(snap, png)
            self.bars_clear(snap)

    def test_fat_limits_too_big_no_space_and_copy_beside(self):
        with open(os.path.join(self.inbox, "Big.iso"), "wb") as fh:
            fh.truncate(4 * 1024 ** 3 + 1)  # sparse: one byte over what FAT32 holds
        touch(os.path.join(self.inbox, "Small.gba"), b"s" * 5000)
        script = (FILES_OPEN + TO_INBOX + "press Y\npress A\npress START\nwaitfiles\nsnap toobig\n"
                  "press DOWN\npress Y\npress DOWN\npress DOWN\npress DOWN\npress A\npress START\nwaitfiles\nsnap beside\nquit\n")
        r = self.fgo(script)
        self.assertIn("files_copy path=Inbox/Small.gba to=Inbox name=Small (2).gba", r.stdout)
        self.assertNotIn("name=Big.iso", r.stdout)
        self.assertEqual(self.banners(r.stdout), ["Copy Big.iso", "File too large (max 4 GB)", "Copy Small.gba",
                                                  "Copied as Small (2).gba"])
        self.keep("toobig", "files-60-over-4-gb")
        self.assertTrue(self.warned("toobig"))
        script = FILES_OPEN + TO_INBOX + "press DOWN\npress DOWN\npress Y\npress A\npress START\nwaitfiles\nsnap nospace\nquit\n"
        r = self.fgo(script, env={"PP_FAKE_FREE_BYTES": "1000"})
        self.assertIn("result=no_space", r.stdout)
        self.assertEqual(self.banners(r.stdout)[-1], "Not enough space")
        self.keep("nospace", "files-61-no-space")
        r = self.fgo(script, env={"PP_FAKE_WRITE_FAIL_AFTER": "100"})
        self.assertIn("result=failed", r.stdout)
        self.assertEqual(sorted(os.listdir(self.inbox)), ["Big.iso", "Small (2).gba", "Small.gba"])
        self.assertEqual(self.leftovers(), [])

    def copy_big_script(self, after):
        touch(os.path.join(self.inbox, "Metroid.gba"), b"m" * BIG)
        return FILES_OPEN + TO_INBOX + "press Y\npress A\n" + INBOX_TO_GBA + "press START\nsleep 400\n" + after

    def test_power_tap_during_a_copy_sleeps_after_it(self):
        """As on the V4: the screen goes dark, the sleep comes when the copy ends (this platform's
        sleep, with its record)."""
        r = self.fgo(self.copy_big_script("press POWER\nwaitlog sleep_deferred reason=button\nsnap dark\nwaitfiles\nwaitsleep 1\n"
                                           "waitlog sleep_wake\nquit\n"),
                     env={"PP_FAKE_COPY_DELAY_US": "300000", "PP_FAKE_SLEEP": "1"})
        out = r.stdout
        self.assertIn("sleep_deferred reason=button until=files_done", out)
        copied = out.index("files_copy path=Inbox/Metroid.gba to=Roms/gba name=Metroid.gba bytes=%d" % BIG)
        self.assertLess(out.index("sleep_deferred"), copied)
        self.assertNotIn("host sleep", out[:copied], "no sleep while it copies")
        self.assertLess(copied, out.index("sleep_enter reason=button_after_files"))
        self.assertIn("sleep_woke by=power", out)
        self.assertEqual(os.path.getsize(os.path.join(self.gba, "Metroid.gba")), BIG)

    def test_power_tap_during_a_copy_on_the_charger_sleeps_after_it(self):
        """The tap sleeps on the charger, so a tap during a copy does as off the charger: dark now, the sleep when the
        copy ends."""
        power_supply(self.sysfs, usb=1)
        r = self.fgo(self.copy_big_script("press POWER\nwaitlog sleep_deferred reason=button\nwaitfiles\nwaitsleep 1\n"
                                           "waitlog sleep_wake\nquit\n"),
                     env={"PP_FAKE_COPY_DELAY_US": "300000", "PP_FAKE_SLEEP": "1"})
        out = r.stdout
        self.assertIn("sleep_deferred reason=button until=files_done", out)
        copied = out.index("files_copy path=Inbox/Metroid.gba to=Roms/gba name=Metroid.gba bytes=%d" % BIG)
        self.assertLess(copied, out.index("sleep_enter reason=button_after_files"))
        self.assertRegex(out, r"sleep_enter reason=button_after_files .* plugged=1 status=\w+\n")
        self.assertNotIn("screen_off reason=button no_sleep=charging", out)

    def test_power_off_during_a_copy_removes_the_partial_file(self):
        import signal
        import time
        script = self.copy_big_script("sleep 8000\nquit\n")
        path = os.path.join(self.run_dir, "script.txt")
        write(path, script)
        e = self.env(dict(self.fenv, PP_SCRIPT=path, PP_FAKE_COPY_DELAY_US="300000"))
        p = subprocess.Popen([BIN], env=e, cwd=self.run_dir, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
                             start_new_session=True)

        def term():
            for _ in range(400):
                if os.path.isdir(self.gba) and any(n.startswith(".pp-tmp-") for n in os.listdir(self.gba)):
                    break
                time.sleep(0.02)
            time.sleep(0.4)  # window: into the copy (its pieces take 300 ms each; a busy host only slows them)
            p.send_signal(signal.SIGTERM)
        t = threading.Thread(target=term)
        t.start()
        try:
            out, err = p.communicate(timeout=30)
        finally:
            t.join()
            end_group(p)
        self.assertEqual(p.returncode, 0, err + out)
        m = re.search(r"files_abort job=copy stopped=1 result=cancelled waited_ms=(\d+)", out)
        self.assertTrue(m, out)  # stopped and cancelled: the copy did not run to its end
        self.assertFalse(os.path.exists(os.path.join(self.gba, "Metroid.gba")))
        self.assertEqual(self.leftovers(), [])

    def test_keyboard_cursor_in_rename(self):
        touch(os.path.join(self.inbox, "Zelda.gba"), b"z")
        rename = "press Y\npress DOWN\npress DOWN\npress A\n"
        script = (FILES_OPEN + TO_INBOX + rename + "snap kb-end\n" + "press L1\n" * 4 + "snap kb-moved\n"
                  "press A\nsnap kb-typed\npress B\npress B\nsnap kb-deleted\npress START\nwaitfiles\nquit\n")
        r = self.fgo(script)
        self.assertIn("files_rename path=Inbox/Zelda.gba to=Zeld.gba", r.stdout)
        for snap, png in (("kb-end", "files-70-rename-cursor-at-end"), ("kb-moved", "files-71-rename-cursor-moved"),
                          ("kb-typed", "files-72-rename-typed-at-cursor"), ("kb-deleted", "files-73-rename-deleted-at-cursor")):
            self.keep(snap, png)
            self.bars_clear(snap)

    def test_marks_copy_move_delete_several(self):
        for name, size in (("a.gba", 100), ("b.gba", 200), ("c.gba", 300), ("Dir/x.gba", 10)):
            touch(os.path.join(self.inbox, name), b"i" * size)
        touch(os.path.join(self.gba, "b.gba"), b"g" * 5)
        script = (FILES_OPEN + TO_INBOX + "press SELECT\npress DOWN\npress SELECT\npress DOWN\npress SELECT\n"
                  "snap marked\npress Y\nsnap marked-actions\npress A\nsnap chosen\n" + INBOX_TO_GBA +
                  "press Y\nsnap paste-actions\npress B\npress START\nwaitfiles\nsnap copied\nquit\n")
        r = self.fgo(script)
        out = r.stdout
        self.assertRegex(out, r"files_batch op=copy items=3 done=3 renamed=1 refused=0 untouched=0 bytes=310 ms=\d+ result=ok")
        self.assertEqual(self.banners(out), ["Copy 3 items", "3 copied (1 renamed)"])
        self.assertEqual(self.selected_row("marked"), 2, "Select marks; the selection stays")
        for snap, png in (("marked", "files-75-marked"), ("marked-actions", "files-76-marked-actions"),
                          ("chosen", "files-77-copy-chosen-several"), ("paste-actions", "files-78-paste-several"),
                          ("copied", "files-79-copied-several")):
            self.keep(snap, png)
            self.bars_clear(snap)
        touch(os.path.join(self.games, "Zmove", "a.gba"), b"z")
        script = (FILES_OPEN + TO_INBOX + "press Y\n" + "press DOWN\n" * 7 + "press A\nsnap all\n"
                  "press Y\n" + "press DOWN\n" * 8 + "press A\n"
                  "press DOWN\npress SELECT\npress DOWN\npress DOWN\npress SELECT\npress Y\npress DOWN\npress A\n"
                  "press B\nwaitfiles\npress UP\npress UP\npress A\nwaitfiles\npress START\nwaitfiles\nsnap moved\nquit\n")
        r = self.fgo(script)
        self.assertRegex(r.stdout, r"files_batch op=move items=2 done=1 renamed=0 refused=1 untouched=0 bytes=0 ms=\d+ result=ok")
        self.assertEqual(self.banners(r.stdout), ["Move 2 items", "1 moved. Skipped: 1 (Name taken)"])
        self.keep("all", "files-80-select-all")
        self.keep("moved", "files-81-moved-one-refused")
        for d in ("Junk1/in", "Junk2"):
            os.makedirs(os.path.join(self.games, d))
        delete = "press Y\npress DOWN\npress DOWN\npress DOWN\npress A\n"
        script = (FILES_OPEN + "press SELECT\npress DOWN\npress DOWN\npress SELECT\npress DOWN\npress SELECT\n" + delete +
                  "snap ask\npress B\n" + delete + "press A\nwaitfiles\nsnap deleted\n"
                  "press SELECT\npress Y\npress DOWN\nsnap protected-actions\npress A\n"
                  "press UP\npress UP\npress SELECT\npress Y\npress DOWN\npress A\nsnap move-kept\nquit\n")
        r = self.fgo(script)
        self.assertRegex(r.stdout, r"files_batch op=delete items=2 done=2 renamed=0 refused=0 untouched=0 bytes=0 ms=\d+ result=ok")
        self.assertEqual(self.banners(r.stdout), ["2 deleted", "Protected item", "Move Inbox. Skipped: 1 (Protected)"])
        for snap, png in (("ask", "files-82-delete-several-ask"), ("deleted", "files-83-deleted-several"),
                          ("protected-actions", "files-84-protected-marked-actions"),
                          ("move-kept", "files-85-move-protected-kept")):
            self.keep(snap, png)
            self.bars_clear(snap)

    def test_cancel_in_the_middle_of_a_batch(self):
        touch(os.path.join(self.inbox, "1.gba"), b"1" * 100)
        touch(os.path.join(self.inbox, "2.gba"), b"2" * BIG)
        touch(os.path.join(self.inbox, "3.gba"), b"3" * 100)
        script = (FILES_OPEN + TO_INBOX + "press Y\n" + "press DOWN\n" * 7 + "press A\npress Y\npress A\n" + INBOX_TO_GBA +
                  "press START\nwaitlog files_copy path=Inbox/1.gba \nsnap progress\npress B\nsnap cancelling\nwaitfiles\nsnap cancelled\nquit\n")  # item 2 under way
        r = self.fgo(script, env={"PP_FAKE_COPY_DELAY_US": "300000"})
        out = r.stdout
        self.assertRegex(out, r"files_batch op=copy items=3 done=1 renamed=0 refused=0 untouched=2 bytes=\d+ ms=\d+ "
                              r"result=cancelled")
        self.assertEqual(self.leftovers(), [])
        self.assertEqual(self.banners(out), ["Copy 3 items", "Cancelled. 1 of 3 copied"])
        for snap, png in (("progress", "files-86-batch-progress"), ("cancelling", "files-87-batch-cancelling"),
                          ("cancelled", "files-88-batch-cancelled")):
            self.keep(snap, png)
            self.bars_clear(snap)

    def test_info_on_a_file_a_big_folder_and_a_protected_one(self):
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), "time_zone=Europe/Paris\nclock=24\n")
        game = os.path.join(self.inbox, "Zelda - The Minish Cap.gba")
        touch(game, b"z" * 16 * 1024 * 1024)
        os.utime(game, (1794571200, 1794571200))
        for i in range(30):
            touch(os.path.join(self.inbox, "Big", "sub%d" % (i % 3), "f%02d.bin" % i), b"b" * (1000 + i))
        info = "press Y\n" + "press DOWN\n" * 4 + "press A\n"
        script = (FILES_OPEN + TO_INBOX + info + "sleep 400\nsnap counting\npress B\nwaitfiles\n"
                  "press DOWN\n" + info + "waitfiles\nsnap file\npress B\nquit\n")
        r = self.fgo(script, env={"PP_FAKE_COPY_DELAY_US": "300000"})
        self.assertRegex(r.stdout, r"files_info path=Inbox/Zelda - The Minish Cap.gba kind=file bytes=16777216 ")
        self.assertEqual(self.px("counting", 70, 200), BAR, "the Info panel")
        script = (FILES_OPEN + TO_INBOX + info + "waitfiles\nsnap folder\npress B\npress B\nwaitfiles\n"
                  "press DOWN\npress DOWN\n" + info + "waitfiles\nsnap protected\nquit\n")
        r = self.fgo(script)
        self.assertRegex(r.stdout, r"files_info path=Inbox/Big kind=folder bytes=%d files=30 dirs=3 ms=\d+ result=ok"
                         % sum(1000 + i for i in range(30)))
        self.assertNotIn("files_lists", r.stdout, "Info changes nothing")
        for snap, png in (("counting", "files-89-info-counting"), ("folder", "files-90-info-folder"),
                          ("file", "files-91-info-file"), ("protected", "files-92-info-protected")):
            self.keep(snap, png)
            self.bars_clear(snap)

    def test_short_messages_into_itself_and_the_delete_question(self):
        touch(os.path.join(self.inbox, "a.gba"), b"a")
        touch(os.path.join(self.inbox, "Docs", "readme.txt"), b"r")
        actions = lambda n: "press Y\n" + "press DOWN\n" * n + "press A\n"
        # Inbox: Docs/, a.gba.
        script = (FILES_OPEN + TO_INBOX + actions(6) + actions(8) + "press DOWN\n" + actions(0) +
                  "press SELECT\nsnap selected\npress Y\nsnap selected-actions\npress B\nquit\n")
        r = self.fgo(script)
        self.assertEqual(self.banners(r.stdout), ["Nothing to paste", "Nothing selected", "Copy a.gba"])
        r = self.fgo(FILES_OPEN + TO_INBOX + "press Y\npress A\npress A\nwaitfiles\npress START\nwaitfiles\nsnap copy\nquit\n")
        self.assertEqual(self.banners(r.stdout), ["Copy Docs", "Can't copy a folder into itself"])
        delete = "press Y\npress DOWN\npress DOWN\npress DOWN\npress A\n"
        r = self.fgo(FILES_OPEN + "press SELECT\npress DOWN\npress SELECT\n" + delete + "snap ask\npress B\nquit\n")
        self.assertNotIn("files_delete", r.stdout)
        for snap, png in (("selected", "files-93-one-selected"), ("selected-actions", "files-94-selected-actions"),
                          ("ask", "files-95-delete-one-protected-skipped"), ("copy", "files-97-copy-into-itself")):
            self.keep(snap, png)
            self.bars_clear(snap)




# ---- Box art and clips with sound ----

HELPER = os.environ.get("PP_MEDIA_BIN", os.path.join(ROOT, "out", "host-h700", "pp-media-host"))
MEDIA = os.environ.get("PP_TEST_MEDIA", os.path.join(ROOT, "out", "testmedia"))  # tests/make_test_media.sh
SLOT_BYTES = 1280 * 768 * 4  # media_proto.h: three slots of MEDIA_FRAME_MAX_W x MEDIA_FRAME_MAX_H
PANE = (720 - 8 - 300, 48 + 4, 300, (480 - 48 - 32 - 8) // 2)  # x, y, w, h: ui.c's art area at 480 lines, the
# preview's top half (one-line footer; layout.h)
BG = (0x19, 0x14, 0x10)  # B, G, R of Hangar's background (101419): the art area has no fill of its own
TONE_STEP = 600  # the test clips' 440 Hz tone (amplitude about 1/8 of full scale) moves at most ~260 a frame


def media_file(test, name):
    path = os.path.join(MEDIA, name)
    if not os.path.exists(path):
        test.skipTest(f"{path} missing: run tests/make_test_media.sh")
    return path


def max_step(raw, start=0):
    """The largest jump between two frames of raw S16 stereo, left channel, from frame start on."""
    import array
    a = array.array("h", raw)
    left = a[0::2]
    return max((abs(left[i] - left[i - 1]) for i in range(max(start, 1), len(left))), default=0)


class Helper:
    """pp-media --serve driven by its protocol (media_proto.h), as media.c drives it: lines in and out,
    each with the time it came (host monotonic ms, the helper's own clock)."""

    def __init__(self, tmp, env):
        import time
        self.time = time
        self.shm = os.path.join(tmp, "pp-media.shm")
        with open(self.shm, "wb") as fh:
            fh.truncate(3 * SLOT_BYTES)
        e = dict(os.environ)
        e.update(env)
        self.p = subprocess.Popen([HELPER, "--serve", self.shm], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=subprocess.STDOUT, env=e, text=True, bufsize=1)
        self.lines = []
        self.lock = threading.Lock()
        self.t = threading.Thread(target=self._read, daemon=True)
        self.t.start()

    def now(self):
        return int(self.time.monotonic() * 1000)

    def _read(self):
        for line in self.p.stdout:
            line = line.rstrip("\n")
            with self.lock:
                self.lines.append((self.now(), line))
            if line.startswith("v "):  # give the slot back at once, as the menu does
                self.say("K " + line.split()[2])

    def say(self, text):
        try:
            self.p.stdin.write(text + "\n")
            self.p.stdin.flush()
        except (BrokenPipeError, ValueError):
            pass

    def wait(self, prefix, timeout=8.0, after=0):
        end = self.time.monotonic() + timeout
        while self.time.monotonic() < end:
            with self.lock:
                for t, l in self.lines:
                    if t >= after and l.startswith(prefix):
                        return t, l
            self.time.sleep(0.01)
        raise AssertionError(f"no '{prefix}' in {timeout} s:\n" + self.text())

    def text(self):
        with self.lock:
            return "\n".join(f"{t} {l}" for t, l in self.lines)

    def has(self, prefix):
        with self.lock:
            return any(l.startswith(prefix) for _, l in self.lines)

    def quit(self):
        self.say("Q")
        try:
            self.p.wait(timeout=5)
        except subprocess.TimeoutExpired:
            self.p.kill()
            self.p.wait()
        self.t.join(timeout=2)


def fields(line):
    return dict(w.split("=", 1) for w in line.split() if "=" in w)


@unittest.skipUnless(os.path.exists(HELPER), "no h700 media helper built (make media-host PLATFORM=h700)")
class TestMediaHelperSound(unittest.TestCase):
    """The H700 helper's sound path against the fake PCM (PP_MEDIA_FAKE_PCM keeps real time; with
    PP_MEDIA_FAKE_PREPARE_MS it waits that long at an open after 5 s without a stream, as the RG SP's
    codec waits for its speaker; PP_MEDIA_FAKE_PCM_DUMP keeps what it played)."""

    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="pp-h700-media-")
        self.dump = os.path.join(self.tmp, "played.raw")
        self.clip = media_file(self, "clip-320x240.mp4")  # H.264 + AAC, a 440 Hz tone, 6 s

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def helper(self, **env):
        e = {"PP_MEDIA_FAKE_PCM": "1", "PP_MEDIA_FAKE_PCM_DUMP": self.dump, "PP_MEDIA_TESTLOG": "1"}
        e.update({k: v for k, v in env.items()})
        h = Helper(self.tmp, {k: v for k, v in e.items() if v is not None})
        self.addCleanup(h.quit)
        h.wait("R ")
        return h

    def played(self):
        with open(self.dump, "rb") as fh:
            return fh.read()

    def test_cold_speaker_the_picture_does_not_wait(self):
        """No warm-up, a cold speaker (700 ms): the first frame as with a warm one; the sound joins
        when the PCM is ready, the sound the picture has passed dropped."""
        h = self.helper(PP_MEDIA_FAKE_PREPARE_MS="700")
        t0 = h.now()
        h.say("V 1 300 366 1 0 100\t" + self.clip)
        t_frame, _ = h.wait("l video_first_frame gen=1 ")
        t_start, _ = h.wait("l audio_start gen=1 ")
        self.assertLess(t_frame - t0, 700, h.text())          # the picture: no 700 ms in it
        self.assertGreaterEqual(t_start - t0, 700, h.text())  # the sound: after the power-up
        _, line = h.wait("l audio_open gen=1 ")
        f = fields(line)
        self.assertGreaterEqual(int(f["ms"]), 700)
        self.assertEqual(f["warm"], "0")
        self.assertIn("in=aac/44100/", line)
        h.say("S 1")
        _, stats = h.wait("l audio_stats gen=1 ")
        f = fields(stats)
        self.assertEqual((f["cold"], f["warm"], f["why"]), ("1", "0", "stop"), stats)
        self.assertGreaterEqual(int(f["late_ms"]), 400, stats)  # about the open's 700 less the first frame's time

    def test_a_cold_open_at_the_device_kernel_s_wait_is_marked_cold(self):
        """The device kernel's speaker wait (50 ms, kernel patch 2010; the fake prepare takes 53 ms): the open is
        still marked cold= (pp_media.c COLD_MS), and a warm open after it is not."""
        h = self.helper(PP_MEDIA_FAKE_PREPARE_MS="53")
        h.say("P 1")
        _, warm = h.wait("l audio_warm gen=1 ")
        self.assertEqual(fields(warm)["cold"], "1", warm)
        self.assertGreaterEqual(int(fields(warm)["ms"]), 53, warm)
        h.say("V 1 300 366 1 0 100\t" + self.clip)
        _, line = h.wait("l audio_open gen=1 ")
        self.assertEqual(fields(line)["warm"], "1", line)
        h.say("S 1")
        _, stats = h.wait("l audio_stats gen=1 ")
        self.assertEqual((fields(stats)["cold"], fields(stats)["warm"]), ("1", "1"), stats)
        h.say("V 2 300 366 1 0 100\t" + self.clip)  # the speaker still up: a warm open
        h.wait("l audio_start gen=2 ")
        h.say("S 2")
        _, stats = h.wait("l audio_stats gen=2 ")
        self.assertEqual(fields(stats)["cold"], "0", stats)

    def test_warm_up_takes_the_power_up_and_the_clip_takes_the_pcm(self):
        """P at the dwell's start: the 700 ms falls in it, and the clip 800 ms later has its sound at
        once, on the same PCM."""
        h = self.helper(PP_MEDIA_FAKE_PREPARE_MS="700")
        t0 = h.now()
        h.say("P 1")
        _, warm = h.wait("l audio_warm gen=1 ")
        self.assertEqual(fields(warm)["cold"], "1")
        self.assertGreaterEqual(int(fields(warm)["ms"]), 700)
        self.time_sleep_until(h, t0 + 800)
        t_ask = h.now()
        h.say("V 1 300 366 1 0 100\t" + self.clip)
        t_start, _ = h.wait("l audio_start gen=1 ")
        self.assertLess(t_start - t_ask, 700, h.text())  # warm: no 700 ms power-up in it
        _, line = h.wait("l audio_open gen=1 ")
        self.assertEqual(fields(line)["warm"], "1")
        h.say("S 1")
        _, stats = h.wait("l audio_stats gen=1 ")
        self.assertEqual((fields(stats)["warm"], fields(stats)["late_ms"]), ("1", "0"), stats)
        # The next warm-up, within the kernel's 5 s: no power-up.
        h.say("P 2")
        _, warm = h.wait("l audio_warm gen=2 ")
        self.assertEqual(fields(warm)["cold"], "0", h.text())
        self.assertLess(int(fields(warm)["ms"]), 700)  # bound: warm, no 700 ms power-up in it

    @staticmethod
    def time_sleep_until(h, t):
        import time
        while h.now() < t:
            time.sleep(0.01)

    def test_screensaver_clip_volume_once_and_full_size(self):
        """The screensaver's videos (src/features/screensaver.h): volume percent of the file's sound (25: a quarter of
        the peak), played once to its end ("e <gen> ended", no loop), scaled to the whole screen, and the 'v' line's
        count of frames left out."""
        h = self.helper()
        peaks = {}
        # Each played once to its end (the tone, 1 s): the peaks of the same sound, whatever the host's speed (1.2 s of
        # either was compared before, and a busy host played less of the first: a lower peak of the tone's start).
        short = media_file(self, "clip-320x240-1s.mp4")
        for gen, volume in ((1, 100), (2, 25)):
            h.say(f"V {gen} 300 366 1 1 {volume}\t" + short)
            h.wait(f"e {gen} ended", timeout=30)  # hang guard
            h.say(f"S {gen}")
            _, stats = h.wait(f"l audio_stats gen={gen} ")
            peaks[volume] = int(fields(stats)["peak"])
        self.assertGreater(peaks[100], 1000, h.text())
        self.assertAlmostEqual(peaks[25] / peaks[100], 0.25, delta=0.03)
        green = media_file(self, "clip-green.mp4")  # 3 s, no sound
        h.say("V 3 720 540 0 1 100\t" + green)
        _, opened = h.wait("i 3 ")
        self.assertEqual(opened.split()[2:4], ["720", "540"], opened)  # 320 x 240 to fit 720 x 540
        _, frame = h.wait("v 3 ")
        self.assertEqual(len(frame.split()), 7, frame)  # v gen slot w h n dropped
        t_end, _ = h.wait("e 3 ended", timeout=8)
        _, stats = h.wait("l video_stats gen=3 ")
        self.assertEqual((fields(stats)["loops"], fields(stats)["why"]), ("0", "ended"), stats)

    def test_an_unused_warm_up_is_closed_after_2_s(self):
        h = self.helper()
        t0 = h.now()
        h.say("P 7")
        h.wait("l audio_warm gen=7 ")
        h.say("P 7")  # asked again: only its time renewed, no second open
        self.time_sleep_until(h, t0 + 2600)
        self.assertEqual(h.text().count("audio_warm"), 1, h.text())
        self.assertFalse(h.has("l audio_open"), h.text())  # a warm-up alone logs no open line
        self.assertFalse(h.has("l audio_stats"), h.text())
        # Closed: a clip opens the PCM afresh (not "pcm_busy").
        h.say("V 1 300 366 1 0 100\t" + self.clip)
        _, line = h.wait("l audio_open gen=1 ")
        self.assertNotIn("error=", line)
        self.assertEqual(fields(line)["warm"], "0")

    def test_one_owner_at_a_time(self):
        """A clip stopped while its PCM still powers up, then the next at once: the second waits for
        the first's close on its own thread (never refused), and its picture does not wait."""
        h = self.helper(PP_MEDIA_FAKE_PREPARE_MS="700")
        t0 = h.now()
        h.say("V 1 300 366 1 0 100\t" + self.clip)
        self.time_sleep_until(h, t0 + 200)
        h.say("S 1")
        h.say("V 2 300 366 1 0 100\t" + self.clip)
        t_frame, _ = h.wait("l video_first_frame gen=2 ")
        self.assertLess(t_frame - t0, 700, h.text())  # not after the first clip's 700 ms close
        _, line = h.wait("l audio_open gen=2 ")
        self.assertNotIn("error", line)
        h.wait("l audio_start gen=2 ")
        _, first = h.wait("l audio_stats gen=1 ")  # the first: opened, then closed unplayed
        self.assertEqual((fields(first)["frames"], fields(first)["why"]), ("0", "stop"), first)

    def test_stop_fades_out(self):
        """A stop after 1.5 s: the queue taken back, the same frames faded to 0 over 10 ms, then
        zeros. What the fake PCM played has no edge anywhere (the tone moves about 260 a frame;
        a cut from its peak would be about 4000)."""
        h = self.helper()
        h.say("V 1 300 366 1 0 100\t" + self.clip)
        t, _ = h.wait("l audio_start gen=1 ")
        self.time_sleep_until(h, t + 1500)
        h.say("S 1")
        _, stats = h.wait("l audio_stats gen=1 ")
        self.assertEqual(fields(stats)["fade"], "rewind", stats)
        raw = self.played()
        self.assertGreater(len(raw), 44100 * 4)  # about 1.5 s of it
        self.assertLess(max_step(raw), TONE_STEP)
        import array
        left = array.array("h", raw)[0::2]
        self.assertGreater(max(abs(x) for x in left[-44100 // 2:]), 2000)  # the tone, up to the stop
        self.assertLess(max(abs(x) for x in left[-200:]), 300)  # and faded at the end

    def test_loop_seam_fades(self):
        """Through the clip's end (6 s) into its next loop: the seam fades out and in."""
        h = self.helper()
        h.say("V 1 300 366 1 0 100\t" + self.clip)
        t, _ = h.wait("l audio_start gen=1 ")
        self.time_sleep_until(h, t + 7000)
        h.say("S 1")
        _, vstats = h.wait("l video_stats gen=1 ")
        self.assertEqual(fields(vstats)["loops"], "1", vstats)
        h.wait("l audio_stats gen=1 ")
        raw = self.played()
        self.assertGreater(len(raw), 44100 * 4 * 6)
        self.assertLess(max_step(raw), TONE_STEP)

    def test_running_dry_ramps_to_0_and_the_restart_fades_in(self):
        """No sound decoded for 2.5 s (PP_MEDIA_TEST_AUDIO_GAP) while the writer runs: the ring (1 s)
        and the PCM run dry. A 5 ms ramp to 0 before the underrun, a fade-in after it: no edge."""
        h = self.helper(PP_MEDIA_TEST_AUDIO_GAP="500:2500")
        h.say("V 1 300 366 1 0 100\t" + self.clip)
        t, _ = h.wait("l audio_start gen=1 ")
        self.time_sleep_until(h, t + 4500)
        h.say("S 1")
        _, stats = h.wait("l audio_stats gen=1 ")
        self.assertGreaterEqual(int(fields(stats)["starved"]), 1, stats)
        self.assertGreaterEqual(int(fields(stats)["xruns"]), 1, stats)
        self.assertLess(max_step(self.played()), TONE_STEP)

    def test_diagnostic_lines_only_with_the_word(self):
        h = self.helper(PP_MEDIA_TESTLOG=None, PP_MEDIA_FAKE_PREPARE_MS="300")
        h.say("P 1")
        self.time_sleep_until(h, h.now() + 800)
        h.say("V 1 300 366 1 0 100\t" + self.clip)
        t, _ = h.wait("l video_first_frame gen=1 ")
        self.time_sleep_until(h, t + 3300)
        h.say("S 1")
        h.wait("l audio_stats gen=1 ")
        h.wait("l video_stats gen=1 ")
        out = h.text()
        for word in ("audio_warm", "audio_start", "audio_first_write", "audio_probe", "audio_mixer",
                     "audio_kernel_status", "audio_kernel_hw_params", "audio_kernel_log"):
            self.assertNotIn(word, out)
        for word in ("l audio_open gen=1 ", "l audio_stats gen=1 ", "l video_first_frame gen=1 ", "l video_stats gen=1 ",
                     "i 1 300 225 3000 h264 aac on"):
            self.assertIn(word, out)



def png(path, w, h, rgba):
    """A one-colour PNG, written here so that the test knows every pixel."""
    import struct
    import zlib
    raw = b"".join(b"\0" + bytes(rgba) * w for _ in range(h))

    def chunk(tag, body):
        return struct.pack(">I", len(body)) + tag + body + struct.pack(">I", zlib.crc32(tag + body))
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as fh:
        fh.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) +
                 chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


# Wraps the helper: its pid (for a stand-in RetroArch to check it has gone) and its environment.
WRAP_HELPER = """#!/bin/sh
echo $$ > "$PAPERPLANE_RUN/media.pid"
env > "$PAPERPLANE_RUN/media.env"
exec "{helper}" "$@"
"""
# A stand-in RetroArch that records whether the helper was still alive when the game started.
FAKE_RA_CHECKS_HELPER = """#!/bin/sh
if [ -f "$PAPERPLANE_RUN/media.pid" ] && kill -0 "$(cat "$PAPERPLANE_RUN/media.pid")" 2>/dev/null; then
  echo alive > "$PAPERPLANE_RUN/helper-at-launch"
else
  echo gone > "$PAPERPLANE_RUN/helper-at-launch"
fi
echo "PP_TIMING ra_first_frame 1234"
sleep 0.05
exit 0
"""


@unittest.skipUnless(os.path.exists(HELPER), "no h700 media helper built (make media-host PLATFORM=h700)")
class TestMedia(Base):
    """Box art and clips on this platform: the V4's previews in an art area of 300 x 196 at 480 lines,
    the V4's two Settings rows, this platform's helper (fake PCM, a 700 ms speaker), and how a clip
    sits with a launch, a sleep, keys, Files, Wi-Fi, the headphones and the read-ahead."""

    def setUp(self):
        super().setUp()
        self.gba = os.path.join(self.games, "Roms", "gba")
        self.games_in("GBA", "Advance Wars.gba", "Golden Sun.gba", "Metroid.gba", "Zelda.gba")
        wrap = os.path.join(self.run_dir, "helper")
        write(wrap, WRAP_HELPER.format(helper=os.path.abspath(HELPER)))
        os.chmod(wrap, 0o755)
        self.menv = {"PP_MEDIA_HELPER": wrap, "PP_MEDIA_FAKE_PCM": "1", "PP_MEDIA_FAKE_PREPARE_MS": "700"}

    def mgo(self, script, env=None, timeout=60):
        e = dict(self.menv)
        e.update(env or {})
        return self.go(script, env=e, timeout=timeout)

    def px(self, name, x, y):
        return self.pixel(self.frame(name), x, y)

    def clip(self, *names, src="clip-320x240.mp4"):
        os.makedirs(os.path.join(self.gba, "video"), exist_ok=True)
        for n in names:
            shutil.copy(media_file(self, src), os.path.join(self.gba, "video", n + ".mp4"))

    def sound_on(self):
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), "game_video=on\ngame_video_audio=on\n")

    def at(self, out, text, last=False):
        ts = [int(l.split()[0]) for l in out.splitlines() if text in l]
        self.assertTrue(ts, f"no '{text}':\n{out}")
        return ts[-1] if last else ts[0]

    # The list: Advance Wars, Golden Sun, Metroid, Zelda.

    def test_art_area_at_720x480(self):
        """300 x 196 beside the list (the preview's top half: the one-line footer's room), centred; a picture fitted to
        it; the list keeps 404 px; no art: the screen's background. PNGs for review."""
        png(os.path.join(self.gba, "boxart", "Advance Wars.png"), 200, 300, (0xE0, 0x30, 0x20, 0xFF))
        shutil.copy(media_file(self, "art-noisy-500x700.png"), os.path.join(self.gba, "boxart", "Golden Sun.png"))
        r = self.mgo("waitall\npress A\nwait\nwaitart\nsnap aw\npress DOWN\nwaitart\nsnap gs\npress DOWN\nsleep 300\n"
                     "snap none\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        x, y, w, h = PANE
        self.assertEqual((y, h), (52, 196))
        # 200 x 300 fits 300 x 196 as 131 x 196: red in the middle and at the top row; the background beside it and
        # below the title bar.
        self.assertEqual(self.px("aw", x + w // 2, y + h // 2), (0x20, 0x30, 0xE0))
        self.assertEqual(self.px("aw", x + w // 2, y), (0x20, 0x30, 0xE0))
        self.assertEqual(self.px("aw", x + w // 2, y + h - 1), (0x20, 0x30, 0xE0))
        self.assertEqual(self.px("aw", x + 2, y + h // 2), BG)
        self.assertNotEqual(self.px("aw", x + w // 2, y + h), (0x20, 0x30, 0xE0))  # nothing past the area
        self.assertRegex(r.stdout, r"art_first decode_ms=\d+ size=131x196 ")
        # 500 x 700 fits as 140 x 196.
        self.assertIn("media_index art=2 video=0 dirs=0x1 ", r.stdout)
        self.assertEqual(self.px("none", x + w // 2, y + h // 2), BG)
        # The list beside it: the highlight stops 10 px short of the gap before the area (ui.c SPLIT_W).
        self.assertEqual(self.px("aw", x - 8 - 11, 52 + 5), self.px("aw", 20, 52 + 5))
        self.assertNotEqual(self.px("aw", x - 8 - 9, 52 + 5), self.px("aw", 20, 52 + 5))
        self.keep("aw", "media-01-list-with-art")
        self.keep("gs", "media-02-list-with-big-art")
        self.keep("none", "media-04-list-no-art")

    def test_clip_frame_and_stop_on_a_key(self):
        self.clip("Advance Wars", "Golden Sun")
        r = self.mgo("waitall\npress A\nwait\nwaitclip\nsnap clip\npress DOWN\nsnap after\nwaitlog video_stats gen=1\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        x, y, w, h = PANE
        self.keep("clip", "media-03-clip-frame")
        self.assertRegex(r.stdout, r"video_open 1 261 196 3000 h264 aac on")  # 4:3 fits as 261 x 196
        self.assertNotEqual(self.px("clip", x + w // 2, y + h // 2), BG)
        self.assertEqual(self.px("clip", x + 5, y + h // 2), BG)  # (300 - 261) / 2 beside it
        self.assertRegex(r.stdout, r"video_stats gen=1 shown=\d+ dropped=\d+ .*why=stop")
        self.assertEqual(self.px("after", x + w // 2, y + h // 2), BG)

    def test_the_two_rows_in_the_v4_places(self):
        r = self.mgo("waitall\npress START\npress R1\n" + "press DOWN\n" * 6 + "snap rows\npress DOWN\nsnap rows2\n"
                     "press RIGHT\nquit\n")  # the exit's save writes the file
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.keep("rows", "media-05-settings-rows")
        self.keep("rows2", "media-06-settings-audio-row")
        with open(os.path.join(self.games, "PaperPlane", "settings.txt")) as fh:
            text = fh.read()
        self.assertIn("game_video_audio=off\n", text)  # the row after "Show preview video", Right from On
        self.assertIn("game_video=on\n", text)

    def test_row_order(self):
        """Appearance: Theme, Background, Accent colour, Font, Text size, Game picture, Show preview video, Play preview audio: the
        selection on each row, read from the settings each toggles (the audio first: with the video Off it is dimmed)."""
        r = self.mgo("waitall\npress START\npress R1\n" + "press DOWN\n" * 7 + "press RIGHT\npress UP\npress RIGHT\n"
                     "quit\n")  # the exit's save writes the file
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        with open(os.path.join(self.games, "PaperPlane", "settings.txt")) as fh:
            text = fh.read()
        self.assertIn("game_video=off\n", text)
        self.assertIn("game_video_audio=off\n", text)

    def test_nothing_before_the_first_frame(self):
        png(os.path.join(self.gba, "boxart", "Advance Wars.png"), 20, 20, (1, 2, 3, 255))
        self.clip("Advance Wars")
        self.sound_on()
        r = self.mgo("waitall\npress A\nwait\nwaitclip\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        ev = [l.split()[1] for l in r.stdout.splitlines() if len(l.split()) > 1]
        first = ev.index("first_frame")
        media = [i for i, e in enumerate(ev) if e.startswith(("media", "art_", "video_", "audio_"))]
        self.assertTrue(media and min(media) > first)
        self.assertGreater(ev.index("media_helper_start"), ev.index("systems_ready"))

    def test_sound_with_a_cold_speaker_the_warm_up_takes_it(self):
        """Sound on, the speaker cold (700 ms): the menu's P at the dwell's start puts the power-up in
        the 0.8 s wait; the clip's picture and sound both come soon after video_ask (menu clock)."""
        self.clip("Advance Wars")
        self.sound_on()
        # The helper itself, not WRAP_HELPER (this test reads neither its pid nor its environment): the
        # warm-up starts when the helper has started, and the first run of a script written moments before
        # costs macOS far more than a later run of the same script, which can push the sound well past the ask.
        r = self.mgo("waitall\npress A\nwait\nwaitclip\nwaitlog audio_start gen=1\npress DOWN\nwaitlog audio_stats gen=1\nquit\n",
                     env={"PP_MEDIA_HELPER": os.path.abspath(HELPER)})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        ask = self.at(out, " video_ask gen=1 audio=1 ")
        # bound: the power-up (700 ms) was in the dwell, not after the ask.
        self.assertLess(self.at(out, " video_first_frame gen=1 ") - ask, 700, out)
        self.assertLess(self.at(out, " audio_start gen=1 ") - ask, 700, out)  # bound: the same
        self.assertRegex(out, r"audio_warm gen=1 ms=\d+ cold=1")
        self.assertRegex(out, r"audio_open gen=1 fake=1 .* in=aac/44100/\dch/\w+ warm=1")
        self.assertRegex(out, r"audio_stats gen=1 .*why=stop open_ms=\d+ cold=1 warm=1 late_ms=\d+ fade=rewind")
        # The host's helper starts in ~50 ms (its libraries); the V4's in 28 ms: the open may end a
        # little after the ask, and the sound joins in step.

    def test_no_warm_up_while_the_button_sounds_keep_the_speaker_up(self):
        """Button sounds on (src/features/uisound.h, its model PCM): A's sound has the speaker up, so no P at the dwell's
        start (it would take the device from the next key's sound); the keys' device is closed before the clip with
        sound is asked for, and the clip opens the PCM itself (warm=0)."""
        self.clip("Advance Wars")
        self.sound_on()
        r = self.mgo("waitall\npress A\nwait\nwaitclip\nwaitlog audio_open gen=1\npress DOWN\nwaitlog audio_stats gen=1\nquit\n",
                     env={"PP_UISOUND_FAKE_PCM": "1", "pp_testlog": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertNotIn("audio_warm", out)
        self.assertRegex(out, r"audio_open gen=1 fake=1 .* warm=0")
        self.assertLess(out.index(" uisound_close why=clip "), out.index(" video_ask gen=1 audio=1 "), out)  # by order

    def test_no_warm_up_without_its_fact(self):
        """PP_CAP_SPEAKER_WARMUP 0 (src/core/device_facts.h): no P at the dwell's start, so the helper
        opens the PCM for the clip itself (warm=0), as on the V4."""
        self.clip("Advance Wars")
        self.sound_on()
        r = self.mgo("waitall\npress A\nwait\nwaitclip\nwaitlog audio_open gen=1\npress DOWN\nwaitlog audio_stats gen=1\nquit\n",
                     env=facts_env(self.tmp, RG_SP_FACTS + "PP_CAP_SPEAKER_WARMUP='0'\n"))
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotIn("audio_warm", r.stdout)
        self.assertRegex(r.stdout, r"audio_open gen=1 fake=1 .* warm=0")
        self.assertIn(" video_ask gen=1 audio=1 ", r.stdout)

    def test_the_helper_gets_the_test_word_only_with_it(self):
        self.clip("Advance Wars")
        self.sound_on()
        # The helper opens the sound after the clip's first frame: wait for it (a fixed 0.3 s is too short when other
        # suites run beside this one).
        r = self.mgo("waitall\npress A\nwait\nwaitclip\nwaitlog audio_open gen=1\npress DOWN\nwaitlog audio_stats gen=1\nquit\n",
                     env={"pp_testlog": None})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotIn("PP_MEDIA_TESTLOG", read(os.path.join(self.run_dir, "media.env")))
        for word in ("audio_warm", "audio_start", "audio_first_write", "audio_probe", "audio_mixer"):
            self.assertNotIn(word, r.stdout)
        for word in ("video_ask gen=1 audio=1", "video_first_frame gen=1", "audio_open gen=1", "audio_stats gen=1",
                     "video_stats gen=1"):
            self.assertIn(word, r.stdout)
        r = self.mgo("waitall\npress A\nwait\nwaitclip\nquit\n")  # media.env: written as the helper starts
        self.assertIn("PP_MEDIA_TESTLOG=1\n", read(os.path.join(self.run_dir, "media.env")))
        # The menu's own environment (and so a game's) does not get it.
        self.assertNotIn("PP_MEDIA_TESTLOG", read(os.path.join(self.run_dir, "ra-env")) if os.path.exists(
            os.path.join(self.run_dir, "ra-env")) else "")

    def test_a_key_during_the_dwell(self):
        """Down within the 0.8 s: no clip for the first game; the warm-up stays for the next (one open)."""
        self.clip("Advance Wars", "Golden Sun")
        self.sound_on()
        r = self.mgo("waitall\npress A\nwait\nsleep 400\npress DOWN\nwaitclip\nwaitlog audio_open gen=1\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertEqual(out.count(" video_ask "), 1, out)
        self.assertIn("Golden Sun.mp4", [l for l in out.splitlines() if " video_ask " in l][0])
        self.assertEqual(out.count(" audio_warm "), 1, out)  # asked twice, opened once
        self.assertRegex(out, r"audio_open gen=1 .* warm=1")

    def test_a_launch_during_a_clip_with_sound(self):
        """The helper is killed and waited for before the launch, as on the V4: the device is free for
        RetroArch; back in the menu the clip comes again."""
        self.clip("Advance Wars")
        self.sound_on()
        write(self.ra, FAKE_RA_CHECKS_HELPER)
        r = self.mgo("waitall\npress A\nwait\nwaitclip\nwaitlog audio_open gen=1\npress A\nwait\nwaitclip\nsnap back\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertLess(out.index("media_helper_stopped why=game"), out.index("game_launch"))
        self.assertEqual(read(os.path.join(self.run_dir, "helper-at-launch")).strip(), "gone")
        self.assertEqual(out.count("media_helper_start "), 2, out)
        self.assertEqual(out.count(" video_ask "), 2, out)

    def test_the_readahead_reads_on_while_the_helper_stops(self):
        """A launch during a clip with sound waits for the helper to be gone (here a stand-in 500 ms, as long as a
        helper killed inside the speaker's power-up takes: 488-637 ms on the RG SP); the read-ahead reads on through
        that wait and stops only at the hand-over, after game_launch and game_prepare. The end line's last keys say
        how long the wait was and what was read in it."""
        self.clip("Advance Wars")
        self.sound_on()
        write(self.ra, FAKE_RA_CHECKS_HELPER)
        env, files, total = TestReadahead.image(self, gallium_mb=128)
        env.update(PP_RA_DELAY_US="5000", PP_FAKE_HELPER_STOP_MS="500")  # 1024 pieces of Mesa alone: over 5 s
        r = self.mgo("waitall\npress A\nwait\nwaitclip\nwaitlog audio_open gen=1\npress A\nwait\nquit\n", env=env)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertEqual(read(os.path.join(self.run_dir, "helper-at-launch")).strip(), "gone")
        stopped = int(re.search(r"media_helper_stopped why=game wait_ms=(\d+)", out).group(1))
        self.assertGreaterEqual(stopped, 480)
        line = [l for l in out.splitlines() if " readahead end " in l]
        self.assertEqual(len(line), 1, out)
        m = re.search(r" stopped=launch .* paused_ms=\d+ launch_wait_ms=(\d+) launch_wait_bytes=(\d+)$", line[0])
        self.assertTrue(m, line[0])
        self.assertGreaterEqual(int(m.group(1)), stopped)  # the whole helper wait, and the rest of the hand-over
        self.assertGreater(int(m.group(2)), 128 * 1024)  # read in it: more than the one piece in flight
        bytes_read = int(line[0].split(" bytes=")[1].split()[0])
        self.assertLess(bytes_read, total)  # the launch did stop it
        # In the log: the helper gone, the launch's lines, then the end; then the game.
        self.assertLess(out.index("media_helper_stopped why=game"), out.index(" game_launch "))
        self.assertLess(out.index(" game_prepare "), out.index(" readahead end "))
        self.assertLess(out.index(" readahead end "), out.index(" game_exit "))

    def test_a_sleep_during_a_clip_with_sound(self):
        self.clip("Advance Wars")
        self.sound_on()
        r = self.mgo("waitall\npress A\nwait\nwaitclip\nwaitlog audio_open gen=1\npress POWER\nwaitsleep 1\nwaitlog sleep_wake\nwaitclip\nquit\n",
                     env={"PP_FAKE_SLEEP": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        stopped = out.index("media_helper_stopped why=sleep")
        self.assertLess(out.index("sleep_enter "), stopped)
        self.assertLess(stopped, out.index("sleep_wake "))  # killed and waited for before the suspend
        self.assertLess(out.index("sleep_wake "), out.rindex(" video_ask "))
        self.assertEqual(out.count(" video_ask "), 2, out)

    def test_settings_and_files_stop_the_clip(self):
        """Files (and File transfer) open from Settings: Settings stops the clip first, so neither runs
        beside one; back in the list it comes again after the dwell."""
        self.clip("Advance Wars")
        self.sound_on()
        r = self.mgo("waitall\npress A\nwait\nwaitclip\nwaitlog audio_open gen=1\npress START\npress L1\npress UP\npress UP\npress UP\n"
                     "press UP\npress A\nwaitfiles\npress B\nwaitfiles\npress B\nwaitclip\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        stop = out.index("video_stats gen=1 ")
        self.assertIn("why=stop", out[stop:stop + 200])
        self.assertEqual(out.count(" video_ask "), 2, out)
        self.assertLess(out.index("files_screen close"), out.rindex(" video_ask "))
        self.assertNotIn("media_helper_exit", out)

    def test_headphones_during_a_clip(self):
        """The jack during a clip: the menu's Speaker Switch write as always (the helper writes no
        control); the clip and its sound go on."""
        self.clip("Advance Wars")
        self.sound_on()
        path = os.path.join(self.tmp, "mixer")
        r = self.mgo("waitall\npress A\nwait\nwaitclip\nwaitlog audio_open gen=1\njack 1\nwaitlog speaker_switch on=0 why=jack\njack 0\n"
                     "waitlog speaker_switch on=1 why=jack\npress DOWN\nwaitlog audio_stats gen=1\nquit\n",
                     env={"PP_FAKE_JACK": "0", "PP_FAKE_MIXER": path})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertIn("speaker_switch on=0 why=jack rc=0", out)
        self.assertIn("speaker_switch on=1 why=jack rc=0", out)
        self.assertEqual(out.count(" video_ask "), 1, out)
        self.assertRegex(out, r"audio_stats gen=1 .*errors=0 .*why=stop")
        self.assertEqual(read(path), "Speaker Switch=1\nSpeaker Switch=0\nSpeaker Switch=1\n")

    def test_the_readahead_is_not_held_by_pictures_or_clips(self):
        png(os.path.join(self.gba, "boxart", "Advance Wars.png"), 20, 20, (1, 2, 3, 255))
        self.clip("Advance Wars")
        env, files, total = TestReadahead.image(self, gallium_mb=32)
        env["PP_RA_DELAY_US"] = "5000"  # 1.3 s of reading
        r = self.mgo("waitall\npress A\nwait\nwaitclip\nwaitlog readahead end\nquit\n", env=env)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertNotIn("reason=preview", out)
        self.assertLess(out.index(" video_first_frame "), out.index("readahead end "))  # a clip while it read
        self.assertRegex(out, r"readahead end files=%d bytes=%d .* stopped=done " % (files, total))


@unittest.skipUnless(os.path.exists(HELPER), "no h700 media helper built (make media-host PLATFORM=h700)")
class TestMediaWifi(WifiBase):
    def test_wifi_starting_during_a_clip(self):
        """A Wi-Fi image with Wi-Fi coming up (the stand-ins: scanning, then connected 1.2 s in) while
        a clip with sound plays: neither waits for the other; the icon follows as always."""
        gba = os.path.join(self.games, "Roms", "gba")
        os.makedirs(os.path.join(gba, "video"), exist_ok=True)
        shutil.copy(media_file(self, "clip-320x240.mp4"), os.path.join(gba, "video", "G.mp4"))
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), "game_video=on\ngame_video_audio=on\n")
        wrap = os.path.join(self.run_dir, "helper")
        write(wrap, WRAP_HELPER.format(helper=os.path.abspath(HELPER)))
        os.chmod(wrap, 0o755)
        self.state(wifi="on", link="SCANNING", connected="0")
        t = threading.Timer(1.2, lambda: self.state(wifi="on", link="COMPLETED", ssid_hex="486f6d65", ip="192.0.2.20/24",
                                                     connected="1"))
        t.start()
        try:
            r = self.wgo("waitall\npress A\nwait\nwaitclip\nwaitlog wifi_icon icon=connected\npress B\nwaitlog audio_stats gen=1\nquit\n",
                         env={"PP_MEDIA_HELPER": wrap, "PP_MEDIA_FAKE_PCM": "1", "PP_MEDIA_FAKE_PREPARE_MS": "700"})
        finally:
            t.cancel()
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertRegex(r.stdout, r"video_stats gen=1 shown=\d+ dropped=0 ")
        self.assertRegex(r.stdout, r"audio_stats gen=1 .*errors=0 ")
        self.assertIn("wifi_icon icon=connected", r.stdout)
        self.assertNotIn("media_helper_exit", r.stdout)

# A stand-in for PaperPlane's ppbt: every call logged
# in $PP_PPBT_RUN/calls; on, off, scan, pair, connect and forget write the summary and the devices file as ppbt's
# agent does, after short waits in a detached child (FAKE_BT_ON_S, FAKE_BT_SCAN_S, FAKE_BT_OP_S). Four devices, as
# a real scan finds them: a pad (d1, kind=pad), a pad that never answers a pairing (d4), an LE advert with no
# class (d3, unknown) and a phone (d2, other). Never an address. "connected" here is a link with the controller's
# input (input=1, as the agent says ok only then); "linked" a link without it (input=0). FAKE_BT_CONNECT_FAIL=1:
# a connect of a paired device fails (no_input). FAKE_BT_PAD_AT_S, FAKE_BT_DROP_AT_S: after an on (or boot), the paired
# pad d1 connects, then goes, by itself after that many seconds (the status bar's icon, TestBluetoothIcon); each,
# once written, adds a line to $PP_PPBT_RUN/by_itself ("pad", "drop") for a script's waitlines.
# FAKE_BT_AUDIO=1: a scan also finds headphones (d5, kind=audio). Connected, an audio device has its stream (audio=1,
# no input), and the summary its count (audio=) and the loopback's card (audio_card=, FAKE_BT_AUDIO_CARD or 2; kept
# until an off or a sleep, as ppbt's relay). The test's own words, not logged as calls: "__audio off|on" (the
# headphones' stream goes or comes by itself: turned off, back in range).
FAKE_PPBT = r"""#!/usr/bin/env python3
import fcntl, json, os, sys, time
R = os.environ["PP_PPBT_RUN"]
DEVS = {"d1": ("pad", "classic", "Pro Controller", -28), "d4": ("pad", "classic", "Busy Pad", -40),
        "d3": ("unknown", "le", "IINE GAMEPAD", -30), "d2": ("other", "classic", "Neighbour Phone", -50),
        "d5": ("audio", "classic", "Jabra Elite", -35)}
ALL = ["d1", "d4", "d3", "d2", "d5"]
ORDER = ALL if os.environ.get("FAKE_BT_AUDIO") == "1" else ALL[:4]
CARD = os.environ.get("FAKE_BT_AUDIO_CARD", "2")
if not sys.argv[1:2] or not sys.argv[1].startswith("__"):
    with open(os.path.join(R, "calls"), "a") as fh:
        fh.write(" ".join(sys.argv[1:]) + "\n")
lock = open(os.path.join(R, "fake.lock"), "w")
def load():
    try:
        with open(os.path.join(R, "fake.json")) as fh:
            return json.load(fh)
    except OSError:
        s = {"bt": "off", "scan": "idle", "op": "none", "op_id": "", "op_state": "idle", "op_reason": "",
             "paired": [], "connected": [], "linked": [], "seen": [], "gen": 0}
        try:  # a summary the test wrote: its state to start from
            with open(os.path.join(R, "summary")) as fh:
                kv = dict(l.split("=", 1) for l in fh.read().splitlines() if "=" in l)
            s.update(bt=kv.get("bt", "off"), scan=kv.get("scan", "idle"))
        except OSError:
            pass
        return s
def put(name, text):
    with open(os.path.join(R, name + ".tmp"), "w") as fh:
        fh.write(text)
    os.replace(os.path.join(R, name + ".tmp"), os.path.join(R, name))
def save(s):
    s["gen"] += 1
    with open(os.path.join(R, "fake.json"), "w") as fh:
        json.dump(s, fh)
    on = s["bt"] == "on"
    shown = [d for d in ALL if d in s["paired"]] + [d for d in ALL if d in s["seen"] and d not in s["paired"]] if on else []
    linked = s.get("linked", [])
    audio = lambda d: DEVS[d][0] == "audio"
    put("devices", "".join("id=%s kind=%s paired=%d connected=%d input=%d audio=%d bearer=%s rssi=%s name_hex=%s\n" % (
        d, DEVS[d][0], d in s["paired"], (d in s["connected"] or d in linked) and on,
        d in s["connected"] and on and not audio(d), d in s["connected"] and on and audio(d),
        DEVS[d][1], DEVS[d][3] if d in s["seen"] else "", DEVS[d][2].encode().hex()) for d in shown))
    conn = [d for d in ALL if d in s["connected"] and on and not audio(d)]
    streams = [d for d in ALL if d in s["connected"] and on and audio(d)]
    links = [d for d in ALL if (d in s["connected"] or d in linked) and on]
    name = (conn + streams)[0] if conn + streams else None
    put("summary", "gen=%d\nbt=%s\nscan=%s\nfound=%d\nop=%s\nop_id=%s\nop_state=%s\nop_reason=%s\npaired=%d\nconnected=%d\n"
        "input=%d\naudio=%d\naudio_card=%s\nconnected_name_hex=%s\n" % (
            s["gen"], s["bt"], s["scan"], len([d for d in shown if d not in s["paired"]]), s["op"], s["op_id"],
            s["op_state"], s["op_reason"], len(s["paired"]), len(links), len(conn), len(streams),
            s.get("card", "") if on else "", DEVS[name][2].encode().hex() if name else ""))
def change(fn):
    fcntl.flock(lock, fcntl.LOCK_EX)
    s = load(); fn(s); save(s)
    fcntl.flock(lock, fcntl.LOCK_UN)
def later(secs, fn, tag=None):
    if os.fork() == 0:
        os.setsid(); time.sleep(secs); change(fn)
        if tag:
            with open(os.path.join(R, "by_itself"), "a") as fh:
                fh.write(tag + "\n")
        os._exit(0)
word = sys.argv[1] if len(sys.argv) > 1 else "status"
arg = sys.argv[2] if len(sys.argv) > 2 else ""
f = lambda k, d: float(os.environ.get(k, d))
if word in ("on", "boot"):
    change(lambda s: s.update(bt="starting"))
    later(f("FAKE_BT_ON_S", "0.6"), lambda s: s.update(bt="on", scan="idle"))
    if "FAKE_BT_PAD_AT_S" in os.environ:  # the paired pad d1 connects by itself (its Home) this long after
        later(f("FAKE_BT_PAD_AT_S", "0"), lambda s: s.update(connected=["d1"]), "pad")
    if "FAKE_BT_DROP_AT_S" in os.environ:  # and goes (switched off)
        later(f("FAKE_BT_DROP_AT_S", "0"), lambda s: s.update(connected=[]), "drop")
elif word == "off":
    change(lambda s: s.update(bt="stopping"))
    later(0.3, lambda s: s.update(bt="off", scan="idle", connected=[], linked=[], seen=[], card=""))
elif word == "scan":
    def go(s):
        s["scan"] = "running" if s["bt"] == "on" else "failed"
        if s["bt"] == "on": s["seen"] = list(ORDER)
    change(go)
    later(f("FAKE_BT_SCAN_S", "1.0"), lambda s: s.update(scan="done") if s["scan"] == "running" else None)
elif word == "scan_stop":
    change(lambda s: s.update(scan="done") if s["scan"] == "running" else None)
elif word == "suspend":  # ppbt's: Bluetooth fully off, returning once it is (FAKE_BT_SUSPEND_S)
    put("suspend_env", "PPBT_WIFI_PID=%s\n" % os.environ.get("PPBT_WIFI_PID", "-"))
    def down(s):
        s["asleep"] = s["bt"] in ("on", "starting")
        s["streams"] = [d for d in s["connected"] if DEVS[d][0] == "audio"]  # back after the wake (the agent's reconnect)
        if s["bt"] != "off": s.update(bt="off", scan="idle", connected=[], linked=[], seen=[], card="")
    time.sleep(f("FAKE_BT_SUSPEND_S", "0.4"))
    change(down)
elif word == "resume":  # on again in the background if the suspend turned it off
    def back(s):
        if s.pop("asleep", False): s.update(bt="starting")
    change(back)
    def up(s):
        if s["bt"] != "starting": return
        s.update(bt="on", scan="idle", connected=s.pop("streams", []))
        if s["connected"]: s["card"] = CARD
    later(f("FAKE_BT_ON_S", "0.6"), up)
elif word in ("pair", "connect", "forget"):
    def begin(s):
        if s["op_state"] == "running": sys.exit(0)  # one at a time: the agent refuses a second (ppbt-agent.c op_start)
        s.update(op=word, op_id=arg, op_state="running", op_reason="")
    change(begin)
    def done(s):
        if word == "pair" and arg == "d4":
            s.update(op_state="failed", op_reason="no_answer"); return
        if word == "connect" and os.environ.get("FAKE_BT_CONNECT_FAIL") == "1":
            s.update(op_state="failed", op_reason="no_input"); return
        if word == "forget":
            s["paired"] = [d for d in s["paired"] if d != arg]; s["connected"] = [d for d in s["connected"] if d != arg]
        else:
            if arg not in s["paired"]: s["paired"].append(arg)
            if arg not in s["connected"]: s["connected"].append(arg)
            if DEVS[arg][0] == "audio": s["card"] = CARD
        s.update(op_state="ok")
    later(f("FAKE_BT_OP_S", "0.6"), done)
elif word == "__audio":  # the headphones' stream goes (off) or comes back (on) by itself
    def stream(s):
        s["connected"] = [d for d in s["connected"] if d != "d5"] + (["d5"] if arg == "on" else [])
        if arg == "on": s["card"] = CARD
    change(stream)
"""


def bt_stand_in(tmp):
    """The stand-in ppbt under tmp: /etc/ppbt/device.conf, /run/ppbt and the command. Returns the menu's environment
    for it (PP_PPBT_CONF, PP_PPBT_RUN, PAPERPLANE_LIB)."""
    brun, blib, conf = os.path.join(tmp, "ppbt-run"), os.path.join(tmp, "btlib"), os.path.join(tmp, "ppbt-device.conf")
    for d in (brun, blib):
        os.makedirs(d, exist_ok=True)
    write(conf, "PPBT_RADIO_MODULE=hci_uart\n")
    write(os.path.join(blib, "ppbt"), FAKE_PPBT)
    os.chmod(os.path.join(blib, "ppbt"), 0o755)
    return {"PP_PPBT_CONF": conf, "PP_PPBT_RUN": brun, "PAPERPLANE_LIB": blib}


def bt_state(env, paired=(), connected=(), linked=(), audio=False, bt="on"):
    """The stand-in's state and ppbt's files as it would write them: on (or bt), a scan done, the four devices seen
    (with audio, the headphones d5 too; connected, their stream and the loopback's card 2)."""
    brun = env["PP_PPBT_RUN"]
    state = {"bt": bt, "scan": "done", "op": "none", "op_id": "", "op_state": "idle", "op_reason": "",
             "paired": list(paired), "connected": list(connected), "linked": list(linked),
             "seen": ["d1", "d4", "d3", "d2"] + (["d5"] if audio else []), "gen": 10,
             "card": "2" if "d5" in connected else ""}
    write(os.path.join(brun, "fake.json"), json.dumps(state))
    # The stand-in writes its files from its state: "scan_stop" changes nothing once a scan is done.
    subprocess.run([os.path.join(env["PAPERPLANE_LIB"], "ppbt"), "scan_stop"], env=dict(os.environ, PP_PPBT_RUN=brun),
                   check=True)
    os.remove(os.path.join(brun, "calls"))


def bt_headphones_playing(tc, env):
    """Headphones paired with their stream and Bluetooth left on (off at the start, as after a power-off): the menu's
    start turns it on, so Bluetooth is used, and the sound goes to them. env: bt_stand_in's, given the headphones
    (FAKE_BT_AUDIO) and the relay's folder (PP_PPBT_AUDIO_RUN, made here)."""
    env.update(FAKE_BT_AUDIO="1", PP_PPBT_AUDIO_RUN=os.path.join(tc.tmp, "ppbt-audio"))
    os.makedirs(env["PP_PPBT_AUDIO_RUN"], exist_ok=True)
    write(os.path.join(tc.games, "PaperPlane", "bluetooth", "enabled"), "1\n")
    bt_state(env, paired=["d5"], connected=["d5"], audio=True, bt="off")


class BtBase(Base):
    """The H700's Bluetooth with the stand-in ppbt (bt_stand_in)."""

    def setUp(self):
        super().setUp()
        self.games_in("GBA", "G.gba")
        self.benv = bt_stand_in(self.tmp)
        self.brun, self.blib, self.conf = self.benv["PP_PPBT_RUN"], self.benv["PAPERPLANE_LIB"], self.benv["PP_PPBT_CONF"]

    def bgo(self, script, env=None):
        e = dict(self.benv)
        e.update(env or {})
        return self.go(script, env=e)

    def summary(self, **fields):
        base = {"gen": "7", "bt": "off", "scan": "idle", "found": "0", "op": "none", "op_id": "", "op_state": "idle",
                "op_reason": "", "paired": "0", "connected": "0", "input": "0", "connected_name_hex": ""}
        base.update(fields)
        write(os.path.join(self.brun, "summary"), "".join(f"{k}={v}\n" for k, v in base.items()))

    def bt_files(self, **kw):
        """bt_state, for this test's stand-in."""
        bt_state(self.benv, **kw)

    def wait_calls(self, n):
        """A script line: the menu waits (at most 10 s) until the stand-in has logged n calls, so that a command it
        started is not cut off when the run ends."""
        return f"waitlines {n} {os.path.join(self.brun, 'calls')}\n"

    def calls(self, at_least=0):
        """The stand-in's calls: a command the menu started runs on after it (it never waits), so wait for some."""
        p = os.path.join(self.brun, "calls")
        for _ in range(100):
            lines = read(p).splitlines() if os.path.exists(p) else []
            if len(lines) >= at_least:
                return lines
            time.sleep(0.05)
        return lines


class TestBluetooth(BtBase):
    """The Settings row, the Bluetooth screen, the toasts, the sleep hook and the start after a power-off with
    Bluetooth on: their wording, every frame at 720x480 (PNGs in the tour, bt-*)."""

    def pads(self, n):
        write(os.path.join(self.sysfs, "class", "input", "js0", "device", "name"), "gpio-keys-gamepad\n")
        for i in range(1, 5):
            shutil.rmtree(os.path.join(self.sysfs, "class", "input", "js%d" % i), ignore_errors=True)
            if i <= n:
                write(os.path.join(self.sysfs, "class", "input", "js%d" % i, "device", "name"), "Pro Controller\n")

    def test_the_lowest_controller_there_is_the_first(self):
        """js1 went and js2 is left (bt.h pp_bt_port_map): it is player 1 at the next launch; the numbers without a controller come
        after."""
        env = os.path.join(self.run_dir, "ra-env")
        for there, want in (((), "0,0,1,2"), ((1, 2), "0,0,1,2"), ((2,), "0,1,0,2"), ((3,), "0,1,2,0"), ((1, 3), "0,0,2,1")):
            self.pads(4)
            for i in range(1, 5):
                if i not in there:
                    shutil.rmtree(os.path.join(self.sysfs, "class", "input", "js%d" % i))
            self.bgo("wait\nwaitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n")
            self.assertIn("PP_RA_PORT_MAP=%s\n" % want, read(env), there)

    def test_a_dualsense_s_motion_sensors_are_no_controller(self):
        """They have a jsN of their own (bt.c is_motion), js2 here: the next controller, js3, is player 2, there at the launch or not."""
        env, js = os.path.join(self.run_dir, "ra-env"), os.path.join(self.sysfs, "class", "input")
        for n in (2, 3):
            self.pads(n)
            write(os.path.join(js, "js1", "device", "name"), "DualSense Wireless Controller\n")
            write(os.path.join(js, "js1", "device", "properties"), "0\n")
            write(os.path.join(js, "js2", "device", "name"), "DualSense Wireless Controller Motion Sensors\n")
            write(os.path.join(js, "js2", "device", "properties"), "40\n")
            self.bgo("wait\nwaitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n")
            self.assertIn("PP_RA_PORT_MAP=0,0,2,1\n", read(env), n)

    def test_paired_controllers_are_called_after_the_start(self):
        """Bluetooth left on: the paired controllers that are not connected are called ("ppbt connect"), each once,
        never one that is there, a phone, headphones, or while the Bluetooth screen is open."""
        write(os.path.join(self.games, "PaperPlane", "bluetooth", "enabled"), "1\n")
        bt_state(self.benv, paired=["d1", "d4"], connected=["d4"], bt="off")
        out = self.bgo("wait\nwaitall\nwaitlog bt_cmd word=connect\nsleep 9000\nquit\n").stdout
        self.assertRegex(out, r"bt_cmd word=connect id=d1\n")
        self.assertNotIn("word=connect id=d4", out)
        self.assertEqual(out.count("word=connect"), 1)
        os.remove(os.path.join(self.brun, "calls"))
        bt_state(self.benv, paired=["d4"], connected=["d4"], bt="off")
        self.assertNotIn("word=connect", self.bgo("wait\nwaitall\nsleep 9000\nquit\n").stdout)  # window: Bluetooth's start and 6 s

    def test_a_controller_that_connects_by_itself_is_not_called(self):
        """Its own call comes as Bluetooth is on: 6 s are free for it before the first call too."""
        write(os.path.join(self.games, "PaperPlane", "bluetooth", "enabled"), "1\n")
        bt_state(self.benv, paired=["d1"], bt="off")
        out = self.bgo("wait\nwaitall\nsleep 9000\nquit\n", env={"FAKE_BT_PAD_AT_S": "3"}).stdout  # window: as above
        self.assertIn(" bt_boot rc=0", out)
        self.assertNotIn("word=connect", out)

    def test_between_two_calls_the_controllers_have_their_own_turn(self):
        """A call to a controller that is off holds the radio; one that calls by itself (its Home) may be refused meanwhile."""
        write(os.path.join(self.games, "PaperPlane", "bluetooth", "enabled"), "1\n")
        bt_state(self.benv, paired=["d1", "d4"], bt="off")
        out = self.bgo("wait\nwaitall\nwaitlog bt_cmd word=connect\nsleep 9500\nquit\n",
                       env={"FAKE_BT_CONNECT_FAIL": "1", "FAKE_BT_OP_S": "1.0"}).stdout
        first, second = at_ms(out, "bt_cmd word=connect"), at_ms(out, "bt_cmd word=connect", last=True)
        self.assertEqual(out.count("word=connect"), 2, out)
        self.assertGreaterEqual(first - at_ms(out, "bt_boot rc=0"), 6000)
        self.assertGreaterEqual(second - first, 7000)  # the call and 6 s

    def test_the_person_s_choice_waits_for_the_menu_s_call(self):
        """The menu calls d1 as the Bluetooth screen opens: A on d4 goes out when that call has ended, not into its refusal."""
        write(os.path.join(self.games, "PaperPlane", "bluetooth", "enabled"), "1\n")
        bt_state(self.benv, paired=["d1", "d4"], bt="off")
        out = self.bgo("wait\nwaitall\nwaitlog bt_cmd word=connect\npress START\npress R1\npress R1\npress A\nwaitlog bt_screen open\n"
                       "waitlog bt_screen_host bt=2 scan=1 n=3 op=2 op_state=1 \npress DOWN\npress DOWN\npress A\nsnap waiting\n"
                       "waitlog bt_cmd word=connect id=d4\nwaitlog op=2 op_state=1 \nwaitlog op=2 op_state=3 \nquit\n",
                       env={"FAKE_BT_CONNECT_FAIL": "1", "FAKE_BT_OP_S": "3.0", "FAKE_BT_SCAN_S": "20"}).stdout
        called = [l.split("id=")[1] for l in out.splitlines() if "bt_cmd word=connect" in l]
        self.assertEqual(called, ["d1", "d4"], out)
        self.assertGreaterEqual(at_ms(out, "id=d4") - at_ms(out, "id=d1"), 2900)

    def test_bluetooth_comes_on_beside_a_resumed_game(self):
        """A start straight into the game: Bluetooth left on starts 4 s after it, once, not at the game's end."""
        write(os.path.join(self.games, "PaperPlane", "bluetooth", "enabled"), "1\n")
        bt_state(self.benv, paired=["d1"], bt="off")
        r = self.bgo("wait\nwaitall\npress A\nwait\npress A\ningame down POWER\nsleep 2000\nquit\n",
                     env={"FAKE_RA_MODE": "wait", "FAKE_RESUME": "1"})
        self.assertIn("marker=1 ", r.stdout)
        bt_state(self.benv, paired=["d1"], bt="off")
        out = self.bgo("ingame sleep 5000\ningame down POWER\nsleep 2000\nquit\n", env={"FAKE_RA_MODE": "wait", "FAKE_RESUME": "1"}).stdout
        self.assertEqual(out.count("bt_boot rc=0"), 1, out)
        self.assertGreaterEqual(at_ms(out, "bt_boot") - at_ms(out, "resume_launch"), 4000)
        self.assertLess(out.index("bt_boot"), out.index(" game_exit "), out)
        bt_state(self.benv, paired=["d1"], bt="off")  # a short one: at its end, with the menu's start
        out = self.bgo("ingame sleep 300\nwaitlog systems_ready\nsleep 300\nquit\n", env={"FAKE_RA_MODE": ""}).stdout
        self.assertLess(out.index(" game_exit "), out.index("bt_boot"))

    def test_the_whole_flow(self):
        # The menu's own lines at each step: the screen open, its commands, the controller's node, the screen closed,
        # and the screen's reads of the stand-in's later answers (host line bt_screen_host, once per change: the list
        # in while the scan runs, an operation's end: op 1 pair, 4 forget; op_state 2 ok, 3 failed).
        r = self.bgo(
            "waitall\npress START\npress R1\npress R1\nsnap row-off\npress A\nwaitlog bt_screen open\nsnap off\npress A\nsnap turning-on\n"
            "waitlog bt_cmd word=scan\nsnap scanning\nwaitlog bt_screen_host bt=2 scan=1 n=3 \nsnap list\n"
            "press DOWN\npress DOWN\npress DOWN\npress DOWN\npress DOWN\npress A\nwaitlog bt_cmd word=pair id=d1\nsnap pairing\n"
            "waitlog op=1 op_state=2 \nsnap connecting\n"
            "pad add Pro Controller\nwaitlog controller connected=1\nsnap connected\nsleep 3200\nsnap toast-gone\n"
            "press DOWN\npress A\nwaitlog bt_cmd word=pair id=d4\nsnap pairing-busy\nwaitlog op=1 op_state=3 \nsnap could-not-pair\n"
            "press UP\npress Y\nsnap forget\npress A\nwaitlog op=4 op_state=2 \nsnap forgotten\n"
            "pad remove Pro Controller\nwaitlog controller connected=0\nsnap disconnected\n"
            "press B\nwaitlog bt_screen close\nsnap row-on\n" + self.wait_calls(5) + "quit\n", env={"FAKE_BT_SCAN_S": "2.0"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        for snap, png in (("row-off", "bt-00-settings-row-off"), ("off", "bt-01-screen-off"), ("turning-on", "bt-02-turning-on"),
                          ("scanning", "bt-03-scanning"), ("list", "bt-04-list"),
                          ("pairing", "bt-06-pairing"), ("connecting", "bt-07-connecting-until-the-node"),
                          ("connected", "bt-08-connected-toast"), ("toast-gone", "bt-09-connected"),
                          ("pairing-busy", "bt-10-pairing-another"), ("could-not-pair", "bt-11-could-not-pair"),
                          ("forget", "bt-12-forget-dialog"), ("forgotten", "bt-13-forgotten"),
                          ("disconnected", "bt-14-disconnected-toast"), ("row-on", "bt-15-settings-row-on")):
            self.keep(snap, png)
            px = self.frame(snap)
            self.assertEqual(self.pixel(px, 3, H - FOOT_H + 2), BAR, snap)  # nothing drawn over the footer
        calls = self.calls(5)  # on, scan, pair d1, pair d4, forget d1 (the scan has ended when the screen closes: no scan_stop)
        self.assertEqual([c for c in calls if c != "scan"][:1], ["on"])
        for want in ("pair d1", "pair d4", "forget d1"):
            self.assertIn(want, calls)
        self.assertNotIn("pair d2", calls)  # a phone (kind=other): not listed, never tried
        self.assertNotIn("pair d3", calls)  # listed (kind=unknown), not chosen
        # The list is the two controllers first, then the silent LE advert: d1, d4, d3 (the phone hidden). Five Downs
        # from the switch go round once (d1, d4, d3, the switch) to d1, the first pairing asked for; with the phone
        # listed too they would end on the switch.
        self.assertEqual([c for c in calls if c.startswith("pair")][0], "pair d1")
        self.assertIn("scan", calls)  # on: a scan by itself
        out = r.stdout
        self.assertIn("bt_screen open", out)
        self.assertIn("host banner Pro Controller connected", out)
        self.assertIn("host banner Pro Controller disconnected", out)
        self.assertIn("controller connected=1", out)
        # Frames that must differ: the status line's states.
        for a, b in (("pairing", "connecting"), ("connecting", "connected"), ("pairing-busy", "could-not-pair"),
                     ("connected", "toast-gone")):
            self.assertNotEqual(self.frame(a), self.frame(b), (a, b))
        # No name in the menu's log lines (the host's banner line is the tests' own, never on the device).
        logged = "\n".join(l for l in out.splitlines() if "host banner" not in l)
        for name in ("Pro Controller", "Neighbour Phone", "IINE GAMEPAD", "Busy Pad"):
            self.assertNotIn(name, logged)

    def test_row_values(self):
        name = "Pro Controller".encode().hex()
        rows = {}
        for case, fields in (("starting", {"bt": "starting"}), ("stuck", {"bt": "stuck"}),
                             ("named", {"bt": "on", "paired": "1", "connected": "1", "input": "1", "connected_name_hex": name}),
                             ("on", {"bt": "on"}),
                             ("two", {"bt": "on", "paired": "2", "connected": "2", "input": "2", "connected_name_hex": name}),
                             ("link-only", {"bt": "on", "paired": "1", "connected": "1", "input": "0", "connected_name_hex": ""})):
            self.summary(**fields)
            r = self.bgo("waitall\npress START\npress R1\npress R1\nsnap row\nquit\n")  # read as Settings opens (ui.c)
            self.assertEqual(r.returncode, 0, r.stderr)
            self.keep("row", f"bt-2{('starting', 'stuck', 'named', 'on', 'two', 'link-only').index(case)}-settings-row-{case}")
            rows[case] = self.frame("row")
        self.assertEqual(self.calls(), [])  # the row reads files; it starts nothing
        self.assertNotEqual(rows["named"], rows["two"])  # "Pro Controller +1"
        self.assertEqual(rows["on"], rows["link-only"])  # a link without the controller's input: "On", not its name

    def test_paired_tag_and_could_not_connect(self):
        """A paired controller that is not connected is tagged "Paired", also with
        only a link up and no input (a pairing's link): "Connected" only with its input. A connect that fails:
        "Failed to connect"."""
        self.bt_files(paired=["d1"])
        r = self.bgo("waitall\npress START\npress R1\npress R1\npress A\nwaitlog bt_screen open\nsnap paired\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.keep("paired", "bt-30-paired-tag")
        paired = self.frame("paired")
        self.bt_files(paired=["d1"], linked=["d1"])
        r = self.bgo("waitall\npress START\npress R1\npress R1\npress A\nwaitlog bt_screen open\nsnap linked\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.frame("linked"), paired)  # a link without the input: still "Paired"
        self.bt_files(paired=["d1"], connected=["d1"])
        r = self.bgo("waitall\npress START\npress R1\npress R1\npress A\nwaitlog bt_screen open\nsnap connected\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertNotEqual(self.frame("connected"), paired)
        self.bt_files(paired=["d1"])
        r = self.bgo("waitall\npress START\npress R1\npress R1\npress A\nwaitlog bt_screen open\npress DOWN\npress A\nwaitlog bt_cmd word=connect id=d1\n"
                     "snap connecting\nwaitlog op=2 op_state=3 \nsnap failed\n" + self.wait_calls(2) + "quit\n",
                     env={"FAKE_BT_CONNECT_FAIL": "1"})  # bt_screen_host: the connect (op 2) failed (op_state 3)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("connect d1", self.calls(2))
        self.keep("failed", "bt-31-could-not-connect")
        self.assertNotEqual(self.frame("connecting"), self.frame("failed"))

    def test_turning_off(self):
        self.bt_files()
        r = self.bgo("waitall\npress START\npress R1\npress R1\npress A\nwaitlog bt_screen open\npress A\nwaitlog bt_cmd word=off\nsnap turning-off\n"
                     "waitlog bt_screen_host bt=0 \nsnap off\n"
                     + self.wait_calls(2) + "quit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("off", self.calls(2))
        self.keep("turning-off", "bt-32-turning-off")
        self.assertNotEqual(self.frame("turning-off"), self.frame("off"))

    def test_stuck_screen_and_the_switch_does_nothing(self):
        self.summary(bt="stuck")
        r = self.bgo("waitall\npress START\npress R1\npress R1\npress A\nwaitlog bt_screen open\npress A\nsleep 300\nsnap stuck\nquit\n")  # 300: no call may come
        self.assertEqual(r.returncode, 0, r.stderr)
        self.keep("stuck", "bt-16-off-until-a-restart")
        self.assertEqual(self.calls(), [])

    def test_empty_list_says_pairing_mode(self):
        self.summary(bt="on", scan="done")
        r = self.bgo("waitall\npress START\npress R1\npress R1\npress A\nwaitlog bt_screen open\nsnap empty\n" + self.wait_calls(1) + "quit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.keep("empty", "bt-17-empty-list")
        self.assertEqual(self.calls(1), ["scan"])  # open with Bluetooth on: a scan

    def test_leaving_the_screen_stops_a_scan(self):
        self.summary(bt="on", scan="running")
        r = self.bgo("waitall\npress START\npress R1\npress R1\npress A\nwaitlog bt_screen open\npress B\nwaitlog bt_screen close\n" + self.wait_calls(1) + "quit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.calls(1), ["scan_stop"])  # running already: no second scan, and stopped at B

    def test_no_bluetooth_in_the_image_no_row(self):
        os.remove(self.conf)
        r = self.bgo("waitall\npress START\npress R1\npress R1\npress A\nsnap s\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertNotIn("bt_", r.stdout)
        self.assertEqual(self.calls(), [])

    def test_sleep_tells_ppbt_only_while_on(self):
        self.summary(bt="on")
        r = self.bgo("wait\npress POWER\nwaitsleep 1\nwaitlog bt_hook resume rc=\n" + self.wait_calls(2) + "quit\n", env={"PP_FAKE_SLEEP": "1"})
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.calls(2), ["suspend", "resume"])
        out = r.stdout
        # The write of mem waits for ppbt's suspend to end (Bluetooth fully off), and says how long.
        m = re.search(r"bt_hook suspend rc=0 waited_ms=(\d+)\n", out)
        self.assertTrue(m, out)
        self.assertGreaterEqual(int(m.group(1)), 350)  # the stand-in's 0.4 s
        self.assertLess(out.index("bt_hook suspend rc=0"), out.index("host sleep"))
        self.assertGreater(out.index("bt_hook resume rc=0"), out.index("sleep_wake "))
        os.remove(os.path.join(self.brun, "calls"))
        self.summary(bt="off")
        r = self.bgo("wait\npress POWER\nwaitsleep 1\nwaitlog sleep_wake\nquit\n", env={"PP_FAKE_SLEEP": "1"})  # the sleep hooks are logged before sleep_wake
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.calls(), [])
        self.assertNotIn("bt_hook", r.stdout)

    def test_sleep_stops_wifi_and_bluetooth_side_by_side(self):
        """ppwifi's and ppbt's suspends run at the same time: the Wi-Fi stand-in's stop ends only once ppbt's suspend
        has started, and ppbt is given ppwifi's pid (it releases the Wi-Fi host only after that ends). Both are done
        before the write of mem. Wi-Fi alone (Bluetooth off): no ppbt, and ppwifi's suspend as before."""
        self.summary(bt="on")
        calls = os.path.join(self.brun, "calls")
        r = self.bgo("wait\npress POWER\nwaitsleep 1\nwaitlog bt_hook resume rc=\n" + self.wait_calls(2) + "quit\n",
                     env={"PP_FAKE_SLEEP": "1", "PP_FAKE_WIFI_PID": "4242", "PP_FAKE_WIFI_SUSPEND_UNTIL": calls})
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout
        self.assertIn("host wifi off until=1\n", out)
        self.assertEqual(read(os.path.join(self.brun, "suspend_env")), "PPBT_WIFI_PID=4242\n")
        self.assertLess(out.index("host wifi suspend"), out.index("host wifi off"))
        self.assertLess(out.index("host wifi off"), out.index("host sleep"))
        self.assertLess(out.index("bt_hook suspend rc=0"), out.index("host sleep"))
        os.remove(calls)
        self.summary(bt="off")
        r = self.bgo("wait\npress POWER\nwaitsleep 1\nwaitlog sleep_wake\nquit\n", env={"PP_FAKE_SLEEP": "1", "PP_FAKE_WIFI_PID": "4242"})
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.calls(), [])
        self.assertNotIn("bt_hook", r.stdout)
        self.assertLess(r.stdout.index("host wifi off"), r.stdout.index("host sleep"))

    def test_a_lid_re_sleep_still_owes_the_resume(self):
        """A Power wake with the lid closed sleeps again at once (Bluetooth already off then: no second suspend), and
        the wake after it still turns Bluetooth on again."""
        self.summary(bt="on")
        r = self.bgo("wait\nlid 1\nwaitsleep 2\nlid 1\nwaitsleep 3\nwaitlog bt_hook resume rc=\n" + self.wait_calls(2) + "quit\n",
                     env={"PP_FAKE_SLEEP": "1,lid"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("lid still_closed", r.stdout)
        self.assertEqual(self.calls(2)[:2], ["suspend", "resume"])

    def test_sleep_waits_for_ppbt_at_most_its_limit(self):
        self.summary(bt="stopping")  # a person's off under way: waited for too
        r = self.bgo("wait\npress POWER\nwaitsleep 1\nwaitlog bt_hook resume rc=\n" + self.wait_calls(2) + "quit\n",
                     env={"PP_FAKE_SLEEP": "1", "FAKE_BT_SUSPEND_S": "8"})
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout
        m = re.search(r"bt_hook suspend rc=-1 waited_ms=(\d+) gave_up=1\n", out)
        self.assertTrue(m, out)
        # PP_BT_SUSPEND_WAIT_MS (6 s), then the sleep anyway.
        self.assertTrue(6000 <= int(m.group(1)) < 8000, m.group(1))  # bound: not the stand-in's whole 8 s
        self.assertLess(out.index("bt_hook suspend"), out.index("host sleep"))

    def test_a_controller_at_a_launch(self):
        """On a device with
        Bluetooth the device's gamepad and the first controller are both player 1 at every launch, with a controller
        or without one (it may come later: a resume, the pad turned on): PP_RA_PORT_MAP=0,0,1,2 in RetroArch's
        environment (0006-pad-port-map.patch, 0007-pad-hotkey.patch) and all_users_control_menu, and no
        player swap or "nul" binds: player 1's binds and the hotkeys stay retroarch.cfg's (the device's gamepad, user 1)
        and a controller's come from its own profile. A test boot with a controller at the launch asks for RetroArch's
        debug lines (the port and profile each pad got)."""
        for js, name in (("js0", "gpio-keys-gamepad"), ("js1", "Pro Controller")):
            write(os.path.join(self.sysfs, "class", "input", js, "device", "name"), name + "\n")
        r = self.bgo("wait\nwaitall\npress A\nwait\npress A\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("game_launch ", r.stdout)
        self.assertIn("bt_players js=1 player1=shared\n", r.stdout)
        runtime = read(os.path.join(self.run_dir, "retroarch-runtime.cfg"))
        self.assertIn('all_users_control_menu = "true"\n', runtime)
        self.assertIn('frontend_log_level = "0"\n', runtime)
        self.assertNotIn("joypad_index", runtime)
        self.assertNotIn('"nul"', runtime)
        env = read(os.path.join(self.run_dir, "ra-env"))
        self.assertIn("PP_RA_PORT_MAP=0,0,1,2\n", env)
        self.assertNotIn("PP_RA_BUILTIN_PAD", env)
        # The device's gamepad's profile has no hotkeys of its own: user 1's come from retroarch.cfg (a bind there
        # wins over the profile's, input_driver.c input_state_wrap), so the profile's would never be read.
        overlay = os.path.join(ROOT, "frontend", "h700", "overlay", "frontend", "paperplane")
        own = dict(re.findall(r'^(\w+) = "([^"]*)"$', read(os.path.join(overlay, "autoconfig", "linuxraw",
                                                                       "gpio-keys-gamepad.cfg")), re.M))
        self.assertFalse([k for k in own if "hotkey" in k or k.endswith(("_emulator_btn", "_state_btn", "_toggle_btn"))])
        sys.path.insert(0, os.path.join(ROOT, "scripts"))
        import render_frontend  # the H700's retroarch.cfg, rendered from frontend/templates
        rendered = render_frontend.render("h700")["overlay/frontend/paperplane/retroarch.cfg"]
        cfg = dict(re.findall(r'^(\w+) = "([^"]*)"$', rendered, re.M))
        self.assertEqual((cfg["input_enable_hotkey_btn"], cfg["input_exit_emulator_btn"]), ("10", "9"))
        # Without a controller at the launch: the same sharing (the controller may come later), no debug lines.
        shutil.rmtree(os.path.join(self.sysfs, "class", "input", "js1"))
        r = self.bgo("wait\nwaitall\npress A\nwait\npress A\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotIn("bt_players", r.stdout)
        runtime = read(os.path.join(self.run_dir, "retroarch-runtime.cfg"))
        self.assertNotIn("frontend_log_level", runtime)
        self.assertIn('all_users_control_menu = "true"\n', runtime)
        self.assertIn("PP_RA_PORT_MAP=0,0,1,2\n", read(os.path.join(self.run_dir, "ra-env")))

    def test_left_on_starts_after_the_menu(self):
        write(os.path.join(self.games, "PaperPlane", "bluetooth", "enabled"), "1\n")
        r = self.bgo("waitall\nwaitlog bt_boot rc=\n" + self.wait_calls(1) + "quit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.calls(1), ["boot"])
        out = r.stdout
        self.assertLess(out.index("first_frame "), out.index("bt_boot rc=0"))
        self.assertLess(out.index("bt_cmd word=boot"), out.index("bt_boot rc=0"))
        for v in ("0\n", None):
            with contextlib.suppress(FileNotFoundError):
                os.remove(os.path.join(self.brun, "calls"))
            p = os.path.join(self.games, "PaperPlane", "bluetooth", "enabled")
            if v is None:
                os.remove(p)
            else:
                write(p, v)
            r = self.bgo("waitall\nsleep 300\nquit\n")
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual(self.calls(), [])
            self.assertNotIn("bt_", r.stdout)

    def test_a_long_name_is_cut_in_the_toast(self):
        r = self.bgo("waitall\npad add An Exceptionally Long Controller Name Here\nwaitlog controller connected=1\nsnap long\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.keep("long", "bt-18-long-name-toast")
        self.assertIn("host banner An Exceptionally Long Control... connected", r.stdout)  # 29 bytes and "..."


class TestBluetoothAudio(BtBase):
    """Bluetooth headphones and speakers (the stand-in's d5, kind=audio; FAKE_BT_AUDIO=1): listed after the controllers
    and before the other devices, paired or not; A pairs or connects one and "Connected" comes with its stream (no
    node to wait for); the row's value and the green icon count them. While one plays (summary audio>0 with the
    loopback's audio_card) it is the sound output (main.c sound_route): the previews and button sounds on its card,
    the speaker off, the games' PCMs pp_bt (RetroArch, PPSSPP) and pp_bt_mix (ports); its own volume level, handed to
    the relay in PP_PPBT_AUDIO_RUN/volume. Never re-routed while a game runs. Frames in the tour (bt-6x-*)."""

    AUDIO = {"FAKE_BT_AUDIO": "1"}

    def setUp(self):
        super().setUp()
        self.arun = os.path.join(self.tmp, "ppbt-audio")
        os.makedirs(self.arun)
        self.mixer = os.path.join(self.tmp, "mixer")
        self.ppbt = os.path.join(self.blib, "ppbt")
        self.benv.update(self.AUDIO, PP_PPBT_AUDIO_RUN=self.arun, PP_FAKE_MIXER=self.mixer, PP_FAKE_JACK="0")

    def playing(self):
        bt_headphones_playing(self, self.benv)

    def level(self):
        return read(os.path.join(self.arun, "volume"))

    @staticmethod
    def game_env(end):
        """A game that runs until the file end exists (the stand-in RetroArch's FAKE_RA_END_FILE; 50 s: a hang guard)."""
        return {"FAKE_RA_MODE": "wait", "FAKE_RA_END_FILE": end, "FAKE_RA_WAIT": "2500"}

    def shows(self, data):
        return TestBluetoothIcon.shows(self, data)

    def icon_at(self, *args):
        return TestBluetoothIcon.icon_at(self, *args)

    def speaker(self):
        return [l.split("=")[1] for l in read(self.mixer).split("\n") if l.startswith("Speaker Switch=")] \
            if os.path.exists(self.mixer) else []

    def test_listed_after_the_controllers_paired_and_connected(self):
        # bt_screen_host: the list of four (d1, d4 the pads, d5 the headphones, d3; the phone hidden), the pairing's end
        # (op 1, op_state 2 ok) with the stream (audio=1).
        self.bt_files(audio=True)
        r = self.bgo("waitall\npress START\npress R1\npress R1\npress A\nwaitlog bt_screen open\n"
                     "waitlog bt_screen_host bt=2 scan=2 n=4 \nsnap list\npress DOWN\npress DOWN\npress DOWN\npress A\n"
                     "waitlog bt_cmd word=pair id=d5\nsnap pairing\nwaitlog op=1 op_state=2 \nsnap connected\n"
                     "waitcount 1 bt_sound to=bluetooth card=2 \n" + self.wait_calls(2) + "quit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("pair d5", self.calls(2))  # the third device: after the two controllers
        self.assertRegex(r.stdout, r"bt_screen_host .* op=1 op_state=2 .* audio=1 ")
        self.assertNotIn("controller connected", r.stdout)  # no node, no toast: "Connected" from the stream
        for snap, png in (("list", "bt-60-audio-list"), ("pairing", "bt-61-audio-pairing"), ("connected", "bt-62-audio-connected")):
            self.keep(snap, png)
        self.assertNotEqual(self.frame("pairing"), self.frame("connected"))
        logged = "\n".join(l for l in r.stdout.splitlines() if "host banner" not in l)
        self.assertNotIn("Jabra", logged)  # never a name in the log

    def test_a_paired_one_connects(self):
        self.bt_files(paired=["d5"], audio=True)
        r = self.bgo("waitall\npress START\npress R1\npress R1\npress A\nwaitlog bt_screen open\nsnap paired\npress DOWN\n"
                     "press DOWN\npress DOWN\npress A\nwaitlog bt_cmd word=connect id=d5\nwaitlog op=2 op_state=2 \n"
                     "snap connected\n" + self.wait_calls(2) + "quit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("connect d5", self.calls(2))  # paired, after the controllers (not paired)
        self.keep("paired", "bt-63-audio-paired")
        self.assertNotEqual(self.frame("paired"), self.frame("connected"))

    def test_row_and_icon_with_headphones(self):
        name = "Jabra Elite".encode().hex()
        rows = {}
        for case, fields in (("headphones", {"audio": "1", "connected": "1", "paired": "1"}),
                             ("headphones-and-pad", {"audio": "1", "input": "1", "connected": "2", "paired": "2"})):
            self.summary(bt="on", audio_card="2", connected_name_hex=name, **fields)
            r = self.bgo("waitall\npress START\npress R1\npress R1\nsnap row\nquit\n")
            self.assertEqual(r.returncode, 0, r.stderr)
            self.keep("row", "bt-6%d-settings-row-%s" % (4 + len(rows), case))
            rows[case] = self.frame("row")
            self.assertEqual(self.shows(rows[case]), "connected")
        self.assertNotEqual(rows["headphones"], rows["headphones-and-pad"])  # "Jabra Elite +1"

    def test_the_sound_goes_to_bluetooth_and_back(self):
        """Bluetooth left on with headphones playing: once on, the sound goes to the loopback's card (previews,
        button sounds), the speaker off, a game's RetroArch to pp_bt, the level 10 handed to the relay; their stream
        gone (turned off), the device's own sound again, the speaker on."""
        self.games_in("GBA", "Game.gba")
        self.playing()
        # The speaker's lines come from its own thread: counted (waitcount), not ordered with the main thread's.
        r = self.bgo("wait\nwaitall\nwaitlog bt_sound to=bluetooth card=2 why=bluetooth\nwaitcount 1 speaker_switch on=0 why=bluetooth\n"
                     "press A\nwait\npress A\nwaitlog menu_back\n"
                     f"run {self.ppbt} __audio off\nwaitlog bt_sound to=device card=-1 why=bluetooth\n"
                     "waitcount 1 speaker_switch on=1 why=bluetooth\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertIn("media_pcm pcm=2,0", out)
        self.assertIn("media_pcm pcm=default", out[out.index("bt_sound to=bluetooth"):])  # logged before its bt_sound
        self.assertLess(out.index("bt_sound to=bluetooth"), out.index("game_launch"))
        self.assertIn('audio_device = "pp_bt"\n', read(os.path.join(self.run_dir, "retroarch-runtime.cfg")))
        self.assertEqual(self.speaker(), ["1", "0", "1"])
        self.assertEqual(self.level(), "10\n")  # the first use: 10 of 20
        self.assertNotIn("hdmi_sound", out)
        # The next game: the device's sound again.
        r = self.bgo("wait\nwaitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotIn("audio_device", read(os.path.join(self.run_dir, "retroarch-runtime.cfg")))

    def test_button_sounds_play_on_the_loopback(self):
        self.playing()
        # The button sounds' lines come from their own thread: counted (waitcount).
        r = self.bgo("wait\nwaitall\nwaitlog bt_sound to=bluetooth\nwaitcount 1 uisound_open pcm=2,0\npress DOWN\n"
                     "waitcount 1 op=sound name=move\nquit\n", env={"PP_UISOUND_FAKE_PCM": "1", "pp_testlog": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("uisound_open pcm=2,0 why=front", r.stdout)

    def test_not_while_a_game_runs(self):
        """Headphones gone during a game: the game's sound stays where it started; the change is taken at its end."""
        self.games_in("GBA", "Game.gba")
        self.playing()
        end = os.path.join(self.tmp, "game-end")
        # window: 300 ms of the game loop after the change, in which the menu must not re-route; then the game ends.
        r = self.bgo("wait\nwaitall\nwaitlog bt_sound to=bluetooth\npress A\nwait\npress A\n"
                     f"ingame run {self.ppbt} __audio off\ningame sleep 300\ningame run touch {end}\n"
                     "waitlog bt_sound to=device\nquit\n", env=self.game_env(end))
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertIn('audio_device = "pp_bt"\n', read(os.path.join(self.run_dir, "retroarch-runtime.cfg")))
        self.assertIn("bt_sound to=device", out)
        self.assertLess(out.index("game_exit"), out.index("bt_sound to=device"))

    def test_toasts_connected_and_disconnected(self):
        """Their stream there: "<name> connected" (as a controller's); gone: held PP_BT_AUDIO_HOLD_MS, then "<name>
        disconnected". Never a name in the log."""
        self.playing()
        r = self.bgo("wait\nwaitall\nwaitlog bt_audio connected=1\nsnap connected\n"
                     f"run {self.ppbt} __audio off\nwaitlog bt_audio held=1\nwaitlog bt_audio connected=0\nsnap disconnected\n"
                     "quit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertIn("host banner Jabra Elite connected", out)
        self.assertIn("host banner Jabra Elite disconnected", out)
        self.keep("connected", "bt-68-audio-connected-toast")
        self.keep("disconnected", "bt-69-audio-disconnected-toast")
        self.assertNotEqual(self.frame("connected"), self.frame("disconnected"))
        logged = "\n".join(l for l in out.splitlines() if "host banner" not in l)
        self.assertNotIn("Jabra", logged)

    def test_a_short_drop_shows_no_toast(self):
        """Back within the hold: neither "disconnected" nor a second "connected"."""
        self.playing()
        # window: 3.5 s after the return, past the hold, in which no late toast may come.
        r = self.bgo("wait\nwaitall\nwaitlog bt_audio connected=1\n"
                     f"run {self.ppbt} __audio off\nwaitlog bt_audio held=1\nrun {self.ppbt} __audio on\nwaitlog bt_audio back=1\n"
                     "sleep 3500\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(r.stdout.count("bt_audio connected="), 1, r.stdout)
        self.assertNotIn("disconnected", r.stdout)

    def test_a_sleep_shows_one_connected_toast(self):
        """A sleep turns Bluetooth off (ppbt suspend) and the wake on again, the headphones reconnecting: no
        "disconnected", one "connected" after the wake (and the one at the start)."""
        self.playing()
        r = self.bgo("wait\nwaitall\nwaitlog bt_audio connected=1\npress POWER\nwaitsleep 1\nwaitlog bt_hook resume rc=\n"
                     "waitlog bt_audio connected=1\nquit\n", env={"PP_FAKE_SLEEP": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertEqual(out.count("bt_audio connected=1"), 2, out)
        self.assertNotIn("bt_audio connected=0", out)
        self.assertNotIn("bt_audio held=1", out)  # Bluetooth off at once: nothing held
        self.assertNotIn("disconnected", out)
        self.assertGreater(out.rindex("bt_audio connected=1"), out.index("bt_hook resume"))

    def test_gone_during_a_game_toasted_after_it(self):
        """A game draws no toast: the headphones gone during it are read at its end (their end state), held, then
        "disconnected" in the menu."""
        self.games_in("GBA", "Game.gba")
        self.playing()
        end = os.path.join(self.tmp, "game-end")
        r = self.bgo("wait\nwaitall\nwaitlog bt_audio connected=1\npress A\nwait\npress A\n"
                     f"ingame run {self.ppbt} __audio off\ningame run touch {end}\nwaitlog menu_back\n"
                     "waitlog bt_audio connected=0\nquit\n", env=self.game_env(end))
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertLess(out.index("game_exit"), out.index("bt_audio held=1"))
        self.assertIn("host banner Jabra Elite disconnected", out)

    def test_volume_keys_step_the_bluetooth_level(self):
        """While headphones play the volume keys (in the menu and in a game) and Settings > Volume step their own level,
        read back from the relay's file first (the headphones' own buttons), written there after each step; the
        device's level stays. The OSD says Vol N with their level."""
        self.games_in("GBA", "Game.gba")
        self.playing()
        end = os.path.join(self.tmp, "game-end")
        r = self.bgo("wait\nwaitall\nwaitlog bt_sound to=bluetooth\npress VOLUP\nsnap osd\n"
                     f"run printf '5\\n' > {self.arun}/volume\npress VOLUP\npress START\npress RIGHT\nsnap row\npress B\n"
                     f"press A\nwait\npress A\ningame down VOLDOWN\ningame up VOLDOWN\ningame run touch {end}\n"
                     "waitlog menu_back\nwaitlog settings_saved\nquit\n", env=self.game_env(end))
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.keep("osd", "bt-66-volume-osd")
        self.keep("row", "bt-67-volume-row")
        self.assertEqual(self.level(), "6\n")  # 10, 11; 5 from the relay, 6; 7 on the row; 6 in the game
        self.assertEqual(setting(self.games, "bt_volume"), 6)
        self.assertEqual(setting(self.games, "volume"), 14)  # the device's level untouched


# The status bar's Bluetooth icon (src/core/ui.c g_rune, draw_bt_icon): its pixels, read from the source.
def _rune():
    src = read(os.path.join(ROOT, "src", "core", "ui.c"))
    block = re.search(r"g_rune\[\] = \{\n(.*?)\n\};", src, re.S).group(1)
    return re.findall(r'"([ #]+)"', block)


RUNE = _rune()
DIM, GREEN = (0x63, 0x55, 0x4A), (0x6A, 0xC3, 0x4C)  # B, G, R of Hangar's line and charging roles (theme.c)
# Art Book Next's line role (its pack's values: derived from its text ffffff on 000000, 70 % of the way), the icon's
# colour while on there; its charging role is Hangar's.
ABN_DIM = (0x4D, 0x4D, 0x4D)


class TestBluetoothIcon(BtBase):
    """The status bar's Bluetooth icon: none while off, the icon while on (also turning on),
    the same icon in green while a device is connected (a controller's input or headphones' stream there); left of the
    Wi-Fi fan when both show. Read from the Settings row's copy of ppbt's summary: for a few seconds after something
    that changes it (a command the menu started, the Bluetooth screen closed, a controller's node) and at each change of
    the summary once Bluetooth is used this boot (its watch: bt.h pp_bt_summary_fd), never on a timer of its own, and
    nothing before Bluetooth is used this boot. Frames in the tour (bt-4x-*, bt-5x-*)."""

    # Bluetooth left on: the boot's turning on (bt 1) read, then on (bt 2) with the icon (1 on, 2 connected), from the
    # row's host line bt_row_host. The read before the boot's first write shows the stand-in's files as they were (on),
    # so the turning on comes first; FAKE_BT_ON_S long enough for a read (PP_BT_ROW_POLL_MS) to see it.
    BOOT_ON = "waitlog bt_row_host icon=1 bt=1 \nwaitlog bt_row_host icon={icon} bt=2 \n"
    ON_S = {"FAKE_BT_ON_S": "1.0"}

    def icon_at(self, data, colour, top=0, bottom=TITLE_H):
        """Where the rune is drawn in colour between rows top and bottom: (x, y) of its top left, or None. Fails if
        pixels of that colour there are not exactly the rune."""
        px = [(x, y) for y in range(top, bottom) for x in range(W) if self.pixel(data, x, y) == colour]
        if not px:
            return None
        x0, y0 = min(p[0] for p in px), min(p[1] for p in px)
        want = {(x0 + i, y0 + r) for r, row in enumerate(RUNE) for i, c in enumerate(row) if c == "#"}
        x0 -= min(i for row in RUNE for i, c in enumerate(row) if c == "#")  # the art's first column may be blank
        want = {(x0 + i, y0 + r) for r, row in enumerate(RUNE) for i, c in enumerate(row) if c == "#"}
        self.assertEqual(set(px), want, colour)
        return x0, y0

    def shows(self, data, top=0, bottom=TITLE_H, dim_colour=DIM):
        dim, green = self.icon_at(data, dim_colour, top, bottom), self.icon_at(data, GREEN, top, bottom)
        self.assertFalse(dim and green)
        return "connected" if green else "on" if dim else "none"

    def test_the_rune(self):
        self.assertEqual(len(RUNE), 14)  # the Wi-Fi fan's height
        self.assertEqual({len(r) for r in RUNE}, {9})
        self.assertEqual(RUNE, RUNE[::-1])  # the rune is its own mirror top to bottom

    def test_states_in_settings(self):
        """Every state ppbt writes, as Settings shows it (the row's reads): the icon follows the row's value."""
        for fields, want in (({"bt": "off"}, "none"), ({"bt": "starting"}, "on"), ({"bt": "on"}, "on"),
                             ({"bt": "on", "paired": "1", "connected": "1", "input": "0"}, "on"),
                             ({"bt": "on", "paired": "1", "connected": "1", "input": "1",
                               "connected_name_hex": "Pro Controller".encode().hex()}, "connected"),
                             ({"bt": "stopping"}, "none"), ({"bt": "stuck"}, "none")):
            self.summary(**fields)
            r = self.bgo("waitall\npress START\nsnap s\nquit\n")  # read as Settings opens (ui.c)
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual(self.shows(self.frame("s")), want, fields)
        self.assertEqual(self.calls(), [])

    def test_alone_where_the_fan_goes(self):
        """Alone: in the Wi-Fi fan's place (its 17 px, 12 px after the clock and 9 before the battery at step 1),
        centred: 4 px in."""
        self.summary(bt="on")
        r = self.bgo("waitall\npress START\nsnap s\nquit\n")  # read as Settings opens (ui.c)
        self.assertEqual(r.returncode, 0, r.stderr)
        x, y = self.icon_at(self.frame("s"), DIM)
        self.assertEqual(y, (TITLE_H - 14) // 2)
        pct = len("%d%%" % 75)  # power_supply's capacity
        rx = W - 16 - pct * 12 - 6 - 29 - 14  # ui.c pp_ui_draw: the battery's gap, the battery, the clock's gap
        self.assertEqual(x, rx - 12 + 4)

    def test_used_follows_the_summary_without_a_timer(self):
        """Bluetooth left on: on after the start; then the pad's connection in ppbt's summary, after the boot's few
        seconds of reads have ended, turns the icon green at once with no node and no timer (the summary's watch),
        and its end dims it again."""
        write(os.path.join(self.games, "PaperPlane", "bluetooth", "enabled"), "1\n")
        self.bt_files(paired=["d1"])
        # The row's reads that change the icon: host line bt_row_host (icon 1 on, 2 connected), BT_ON after the boot
        # (self.BOOT_ON). The stand-in's pad comes into its summary by itself after the boot's reads (PP_BT_WATCH_MS)
        # have ended (by_itself "pad"), and goes again ("drop").
        done = os.path.join(self.brun, "by_itself")
        r = self.bgo("waitall\nsnap first\n" + self.BOOT_ON.format(icon=1) + "snap on\n"
                     f"waitlines 1 {done}\nwaitlog bt_row_host icon=2 \nsnap connected\n"
                     f"waitlines 2 {done}\nwaitlog bt_row_host icon=1 \nsnap gone\nquit\n",
                     env=dict(self.ON_S, FAKE_BT_PAD_AT_S="7.0", FAKE_BT_DROP_AT_S="9.0"))
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(self.calls(1)[:1], ["boot"])
        got = {n: self.shows(self.frame(n)) for n in ("on", "connected", "gone")}
        self.assertEqual(got, {"on": "on", "connected": "connected", "gone": "on"})
        self.assertNotIn("controller connected", r.stdout)  # no node came

    def test_not_used_reads_nothing(self):
        """Bluetooth not used this boot (no command, Settings not opened): a controller's node reads nothing, so a
        summary that says connected shows no icon (the menu's reads are as before Bluetooth)."""
        self.summary(bt="on", paired="1", connected="1", input="1")
        r = self.bgo("waitall\npad add Pro Controller\nsleep 700\nsnap s\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.shows(self.frame("s")), "none")
        self.assertEqual(self.calls(), [])

    def test_the_screen_closed_and_off(self):
        """Turned off on the Bluetooth screen and left at once: the icon goes as the row says Off."""
        self.bt_files()
        # The off's end comes from the stand-in, read on the row's poll: its host line bt_row_host, icon 0.
        r = self.bgo("waitall\npress START\npress R1\npress R1\nsnap row\npress A\nwaitlog bt_screen open\npress A\nwaitlog bt_cmd word=off\npress B\n"
                     "waitlog bt_screen close\nwaitlog bt_row_host icon=0 \npress B\nsnap list\n" + self.wait_calls(2) + "quit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(self.shows(self.frame("row")), "on")
        self.assertEqual(self.shows(self.frame("list")), "none")

    def both(self, wifi_connected):
        """Wi-Fi's stand-in summary (WifiBase's) beside ppbt's: PP_PPWIFI_CONF and _RUN, ppwifi in the same lib."""
        wrun = os.path.join(self.tmp, "ppwifi-run")
        os.makedirs(wrun, exist_ok=True)
        write(os.path.join(self.tmp, "device.conf"), "PPWIFI_IFACE=wlan0\n")
        ppwifi = _stand_ins()["FAKE_PPWIFI"]
        write(os.path.join(self.blib, "ppwifi"), ppwifi)
        os.chmod(os.path.join(self.blib, "ppwifi"), 0o755)
        st = {"wifi": "on", "link": "COMPLETED" if wifi_connected else "SCANNING", "ssid_hex": "486f6d65" if wifi_connected else "",
              "ip": "192.0.2.20/24" if wifi_connected else "", "connected": "1" if wifi_connected else "0", "scan": "idle",
              "scan_count": "0", "connect": "idle", "connect_ssid_hex": "", "connect_reason": ""}
        for k, v in st.items():
            write(os.path.join(wrun, f"f_{k}"), v)
        write(os.path.join(wrun, "summary"), "gen=1\n" + "".join(f"{k}={v}\n" for k, v in st.items()))
        return {"PP_PPWIFI_CONF": os.path.join(self.tmp, "device.conf"), "PP_PPWIFI_RUN": wrun}

    def test_left_of_the_wifi_fan(self):
        """Both: the rune left of the fan, centred between the clock and the fan (13 and 14 px at step 1); the fan
        where it was."""
        write(os.path.join(self.games, "PaperPlane", "bluetooth", "enabled"), "1\n")
        self.bt_files(paired=["d1"], connected=["d1"])
        # The Wi-Fi fan from the status thread's first readings, the rune once the boot has turned Bluetooth on.
        r = self.bgo("waitall\nwaitbattery\n" + self.BOOT_ON.format(icon=2) + "snap both\nquit\n",
                     env=dict(self.both(True), **self.ON_S))
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        x, _ = self.icon_at(self.frame("both"), GREEN)
        rx = W - 16 - 3 * 12 - 6 - 29 - 14
        self.assertEqual(x, rx - 4 * 12 + (4 * 12 - 12 - 9) // 2)  # 4 spaces before the battery's gap
        fan = [x for y in range(TITLE_H) for x in range(W) if self.pixel(self.frame("both"), x, y) == (0xD3, 0xCD, 0xC8)
               and x > rx - 12 - 1 and x < rx + 6]
        self.assertTrue(fan)  # the fan (COL_BATT, connected) still at rx - 12
        self.assertEqual(min(fan), rx - 12)

    def test_previews(self):
        """For review: off, on and connected in each theme at 720x480, and with Wi-Fi beside it."""
        for sys_, ext in (("GB", "gb"), ("GBC", "gbc"), ("NES", "nes"), ("SNES", "sfc"), ("MD", "md")):
            self.games_in(sys_, "Game." + ext)
        for theme in ("hangar-list", "hangar-grid", "art-book-next"):
            write(os.path.join(self.games, "PaperPlane", "settings.txt"), f"theme={theme}\n")
            for state in ("off", "on", "connected", "wifi"):
                p = os.path.join(self.games, "PaperPlane", "bluetooth", "enabled")
                with contextlib.suppress(FileNotFoundError):
                    os.remove(p)
                for f in ("fake.json", "summary", "calls"):
                    with contextlib.suppress(FileNotFoundError):
                        os.remove(os.path.join(self.brun, f))
                env = {"PP_THEMES_DIR": os.path.join(ROOT, "out", "theme")}  # scripts/build_theme.py
                if state != "off":
                    write(p, "1\n")
                    self.bt_files(paired=["d1"], connected=["d1"] if state in ("connected", "wifi") else [])
                if state == "wifi":
                    env.update(self.both(True))
                # The title bar's battery (and Wi-Fi), then Bluetooth on after the boot; off: no read comes, a short
                # window instead.
                icon = {"off": None, "on": 1, "connected": 2, "wifi": 2}[state]
                env.update(self.ON_S)
                r = self.bgo("waitall\nwaittheme\nwaitbattery\n" + (self.BOOT_ON.format(icon=icon) if icon else "sleep 300\n") +
                             "snap p\nquit\n", env=env)
                self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
                self.keep("p", f"bt-4{('hangar-list', 'hangar-grid', 'art-book-next').index(theme)}-{theme}-{state}")
                want = {"off": "none", "on": "on", "connected": "connected", "wifi": "connected"}[state]
                dim = ABN_DIM if theme == "art-book-next" else DIM  # the roles of the theme in force
                self.assertEqual(self.shows(self.frame("p"), 0, 80, dim), want, (theme, state))


TV_W, TV_H = 1280, 720


class TestHdmi(Sleepy):
    """The menu on the TV (src/core/hdmi.h): a stand-in HDMI
    connector (its status file under PP_SYSFS, the writes logged beside it, the script's "hdmi" lines for plug and
    unplug), the fake display's TV output (PP_FAKE_HDMI_MODES). One output at a time: the panel's light off on the
    TV."""

    def setUp(self):
        super().setUp()
        self.conn = os.path.join(self.sysfs, "class", "drm", "card0-HDMI-A-1")
        self.cable(False)

    def cable(self, connected):
        write(os.path.join(self.conn, "status"), "connected\n" if connected else "disconnected\n")

    def writes(self):
        path = os.path.join(self.conn, "status.writes")
        return read(path).split() if os.path.exists(path) else []

    def tv_frame(self, name):
        with open(os.path.join(self.frames, name + ".fb"), "rb") as fh:
            return fh.read()

    def output(self):
        return read(os.path.join(self.run_dir, "output")).strip()

    # The start: the systems shown, then the watch's first probe (its line logged at the probe's end); with a cable in,
    # the switch to the TV that the probe's end brings.
    UP = "wait\nwaitall\nwaitlog hdmi_probe first=1\n"
    UP_TV = "wait\nwaitall\nwaitlog hdmi_switch to=tv\n"

    def hgo(self, script, env=None):
        r = self.go(script, env=env)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        return r.stdout

    def test_no_connector_no_watch(self):
        """A device whose card has no HDMI connector (the stand-in folder gone): no watch, no early hand-over."""
        shutil.rmtree(self.conn)
        out = self.hgo("wait\nwaitall\nsleep 300\nquit\n")
        self.assertNotIn("hdmi_", out)
        self.assertNotIn("display_handover", out)

    def test_boot_without_a_cable(self):
        """After the first systems screen: the hand-over, the watch, then "on" and "detect" on the probe's thread; the
        panel stays (its light as at the start)."""
        out = self.hgo(self.UP + "sleep 100\nquit\n")  # 100 ms: a switch the probe's end must not bring
        ev = [l.split()[0] for l in events_of(out, "first_frame", "systems_ready", "display_handover", "hdmi_watch", "hdmi_probe")]
        self.assertEqual(ev, ["first_frame", "systems_ready", "display_handover", "hdmi_watch", "hdmi_probe"], out)
        self.assertIn("hdmi_watch on=1 events=1 ", out)
        self.assertRegex(out, r"hdmi_probe first=1 rc_on=0 rc_detect=0 status=0 tries=1 edid=-1 ms=\d+\n")
        self.assertEqual(self.writes(), ["on", "detect"])
        self.assertNotIn("hdmi_switch", out)
        self.assertEqual(self.bl_value("bl_power"), 0)

    def test_the_hand_over_leaves_fb0_black(self):
        """fb0 comes back when the menu exits, and the text console draws on it only at its first text: no old picture."""
        self.hgo(self.UP + "snap menu\nquit\n", env={"PP_FAKE_KMS_OWN_MEMORY": "1"})
        self.assertEqual(set(self.tv_frame("fb0_left")), {0})
        self.assertNotEqual(set(self.tv_frame("menu")), {0})

    def test_boot_with_a_cable(self):
        """A cable in at power-on: the first frame on the panel as always, then the menu on the TV at 1280x720 (step 3),
        the panel's light off; out again: the panel, its light and level back."""
        self.cable(True)
        self.games_in("GBA", "Game.gba")
        out = self.hgo(self.UP_TV + "snap ontv\nhdmi 0\nwaitlog hdmi_switch to=panel\nsnap onpanel\nquit\n")
        self.assertRegex(out, r"hdmi_probe first=1 rc_on=0 rc_detect=0 status=1 tries=1 edid=-1 ms=\d+\n")
        self.assertRegex(out, r"hdmi_switch to=tv mode=1280x720@60\.000 pick=0/2 why=probe draw_ms=\d+ fake tv_on=ok ms=\d+\n")
        self.assertIn("text_size step=3 ", out)
        self.assertEqual(len(self.tv_frame("ontv")), TV_W * TV_H * 4)
        self.assertEqual(len(self.tv_frame("tv")), TV_W * TV_H * 4)
        self.assertNotEqual(self.tv_frame("ontv"), bytes(TV_W * TV_H * 4))  # drawn, not black
        self.assertRegex(out, r"hdmi_event status=0 probing=0 tv=1\n")
        self.assertRegex(out, r"hdmi_switch to=panel rc=0 why=event draw_ms=\d+ fake panel_on=ok ms=\d+\n")
        self.assertEqual(len(self.tv_frame("onpanel")), W * H * 4)
        self.assertEqual(self.output(), "panel 720x480")
        self.assertEqual(self.bl_value("bl_power"), 0)
        self.assertEqual(self.bl_value("brightness"), BL_MAX * 7 // 10)
        self.assertLess(out.index("first_frame"), out.index("hdmi_switch to=tv"))
        tv_write_png(os.path.join(TOUR, "hdmi-01-menu-on-tv.png"), self.tv_frame("ontv"))

    def test_focus_mode_on_the_tv(self):
        """Settings > Single system mode on GBA with a cable in: the GBA list on the TV, B does nothing there; out again, the
        same list on the panel."""
        self.cable(True)
        self.games_in("GBA", "Game.gba")
        self.games_in("NES", "Game.nes")
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), "theme=hangar-grid\nfocus=GBA\n")
        out = self.hgo(self.UP_TV + "snap ontv\npress B\nsnap b\nhdmi 0\nwaitlog hdmi_switch to=panel\nsnap onpanel\nquit\n")
        self.assertRegex(out, r" systems_ready count=1 ms=\d+ focus=GBA\n")
        self.assertEqual(len(self.tv_frame("ontv")), TV_W * TV_H * 4)
        self.assertEqual(self.tv_frame("ontv"), self.tv_frame("b"))
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), "theme=hangar-grid\nfocus=off\n")
        self.cable(False)
        self.hgo("wait\nwaitall\npress A\nwait\nsnap panel\nquit\n")
        self.assertEqual(self.tv_frame("onpanel"), self.tv_frame("panel"))
        tv_write_png(os.path.join(TOUR, "hdmi-focus-mode-on-tv.png"), self.tv_frame("ontv"))

    def switcher_card_on_tv(self):
        """A cable in, and one GBA game in Recent games with a state and a 720x480 frame."""
        self.cable(True)
        rom = os.path.join(self.games, "Roms", "gba", "Game.gba")
        state = os.path.join(self.games, "States", "gba", "mGBA", "Game.state.auto")
        folder = os.path.join(self.games, "PaperPlane", "recent")
        write(rom, "")
        write(state, "a state")
        os.makedirs(folder, exist_ok=True)
        with open(os.path.join(folder, "game.screen"), "wb") as fh:
            fh.write(b"PPSC" + struct.pack("<HHHHIHHHH", 2, 1, 16, 12, 16 * 12 * 2, 720, 480, 720, 480) +
                     struct.pack("<H", 0x07E0) * (16 * 12))
        write(os.path.join(folder, "recent.txt"),
              f"version=1\ngame={rom}\nsystem=GBA\nstate={state}\nframe=game.screen\nemulator=mgba\nplayed_at=1794571200\n")

    def test_the_switcher_zoom_on_the_tv(self):
        """A in Recent games on the TV: the zoom starts on Recent games as it was (held at 0) and ends on the Resuming
        screen's frame at the TV's size (held at 1: the frame drawn once the zoom is over), the game's 720x480 shown
        scaled to the TV's height."""
        self.switcher_card_on_tv()
        script = self.UP_TV + "press F\nwaitswitcher\nsnap open\npress A\nwaitlog menu_back\nquit\n"
        self.hgo(script, env={"PP_ABN_FREEZE": "0"})
        self.assertEqual(len(self.tv_frame("zoom")), TV_W * TV_H * 4)
        self.assertEqual(self.tv_frame("zoom"), self.tv_frame("open"))
        self.hgo(script, env={"PP_ABN_FREEZE": "1"})
        last = self.tv_frame("zoom")
        out = self.hgo(script, env={"FAKE_RA_MODE": "wait", "FAKE_RA_WAIT": "30"})
        self.assertIn("switcher_exit kind=zoom ", out)
        self.assertEqual(last, self.tv_frame("resuming"))
        row = last[360 * TV_W * 4:361 * TV_W * 4]
        px = lambda x: row[x * 4:x * 4 + 3]
        self.assertEqual((px(99), px(100), px(1179), px(1180)), (bytes(3), b"\0\xff\0", b"\0\xff\0", bytes(3)))

    def test_a_launch_from_a_list_on_the_tv(self):
        """On the TV as on the panel: the list fades to black at the TV's size (held half way), a start past a second
        shows the plain Starting screen at the TV's size (black, no title bar), and RetroArch is asked to fade the game
        in. Once the game's picture is up, the menu after the game is in the TV's buffer."""
        self.cable(True)
        write(os.path.join(self.games, "Roms", "gba", "Game.gba"), "")
        script = self.UP_TV + "press A\nwait\nsnap list\npress A\nwaitlog menu_back\nquit\n"
        self.hgo(script, env={"PP_ABN_FREEZE": "0.5"})
        k = int((1 - (1 - 0.5 ** 3)) * 256 + 0.5)
        self.assertEqual(len(self.tv_frame("fade")), TV_W * TV_H * 4)
        rgb = lambda f: bytes(b for i, b in enumerate(f) if i % 4 != 3)  # the scanout's fourth byte is not colour
        self.assertEqual(rgb(self.tv_frame("fade")), bytes(b * k >> 8 for b in rgb(self.tv_frame("list"))))
        out = self.hgo(script, env={"FAKE_RA_MODE": "wait", "FAKE_RA_WAIT": "80"})
        self.assertRegex(out, r"launch_fade kind=fade frames=[1-9]\d* label=1 why=done ")
        starting = self.tv_frame("launching")
        self.assertEqual(len(starting), TV_W * TV_H * 4)
        self.assertEqual(set(rgb(starting[:100 * TV_W * 4])), {0})  # black where the title bar would be
        self.assertNotEqual(set(rgb(starting[300 * TV_W * 4:420 * TV_W * 4])), {0})  # the two lines
        self.assertIn("PP_FADE_IN_MS=250", read(os.path.join(self.run_dir, "ra-env")))
        out = self.hgo(script, env={"FAKE_RA_MODE": "wait", "FAKE_RA_WAIT": "40", "FAKE_RA_END_RC": "0",
                                    "PP_FAKE_GAME_SHOWN_MS": "400"})
        self.assertRegex(out, r"launch_fade kind=fade frames=[1-9]\d* label=0 why=shown ")
        body = slice(100 * TV_W * 4, TV_H * TV_W * 4)
        self.assertEqual(self.tv_frame("restored")[body], self.tv_frame("back")[body])

    def test_after_a_game_on_the_tv_the_menu_not_the_launch_frame(self):
        """On the TV as on the panel: once the game's picture is up the menu's screen after the game is in the TV's
        buffer, so RetroArch's restore at its exit shows that ("restored"), never the zoom's picture (the frame's green
        at the TV's centre)."""
        self.switcher_card_on_tv()
        script = self.UP_TV + "press F\nwaitswitcher\npress A\nwaitlog menu_back\nquit\n"
        self.hgo(script, env={"FAKE_RA_MODE": "wait", "FAKE_RA_WAIT": "40", "FAKE_RA_END_RC": "0", "PP_FAKE_GAME_SHOWN_MS": "400"})
        restored = self.tv_frame("restored")
        self.assertEqual(len(restored), TV_W * TV_H * 4)
        centre = (360 * TV_W + 640) * 4
        self.assertNotEqual(restored[centre:centre + 3], b"\0\xff\0")
        body = slice(100 * TV_W * 4, TV_H * TV_W * 4)  # under the title bar (its clock)
        self.assertEqual(restored[body], self.tv_frame("back")[body])

    def test_the_tv_has_the_panels_light_off(self):
        self.cable(True)
        self.hgo(self.UP_TV + "quit\n")
        self.assertEqual(self.output(), "tv 1280x720")
        self.assertEqual(self.bl_value("bl_power"), 4)

    def test_plug_and_unplug_five_times_each(self):
        script = self.UP + "hdmi 1\nwaitlog hdmi_switch to=tv\nhdmi 0\nwaitlog hdmi_switch to=panel\n" * 5 + "quit\n"
        out = self.hgo(script)
        self.assertEqual(out.count("hdmi_switch to=tv "), 5, out)
        self.assertEqual(out.count("hdmi_switch to=panel "), 5, out)
        self.assertEqual(self.writes(), ["on", "detect"] + ["detect"] * 5)  # each plug reads the TV's list again
        self.assertEqual(self.output(), "panel 720x480")

    def mode_of(self, modes, want):
        """The mode picked; want (the expected one, or None for no usable mode) names the line the run waits for."""
        self.cable(True)
        backlight(self.sysfs)  # each sub-test's own light
        line = "hdmi_switch to=tv" if want else "hdmi_mode none"
        out = self.hgo(f"wait\nwaitall\nwaitlog {line}\nquit\n", env={"PP_FAKE_HDMI_MODES": modes})
        m = re.search(r"hdmi_switch to=tv mode=(\S+) ", out)
        if m:
            return m.group(1)
        self.assertRegex(out, r"hdmi_mode none connection=1 modes=\d+ why=probe\n")
        self.assertNotIn("hdmi_switch", out)
        self.assertEqual(self.bl_value("bl_power"), 0)  # the panel stays
        return None

    def test_the_mode(self):
        """1280x720 nearest 60 Hz, else 640x480 nearest 60 Hz, never interlaced, nothing larger."""
        for modes, want in (("1920x1080@60000,1280x720@59940,1280x720@60000", "1280x720@60.000"),
                            ("1280x720@50000,1280x720@59940", "1280x720@59.940"),
                            ("1920x1200@59950,640x480@59940,640x480@60000", "640x480@60.000"),
                            ("1280x720i@60000,640x480@59940", "640x480@59.940"),
                            ("1920x1080@60000,3840x2160@30000,1024x768@60000", None),
                            ("", None)):
            with self.subTest(modes=modes):
                self.assertEqual(self.mode_of(modes, want), want)

    def test_a_refused_tv_keeps_the_panel_until_an_unplug(self):
        self.cable(True)
        out = self.hgo(self.UP_TV + "hdmi 0\nwaitlog hdmi_event status=0\nquit\n", env={"PP_FAKE_TV_FAIL": "1"})  # to=tv failed
        self.assertIn("hdmi_switch to=tv failed fake tv_on=refused", out)
        self.assertEqual(self.bl_value("bl_power"), 0)
        self.assertNotIn("hdmi_switch to=panel", out)

    def test_the_runtime_file_on_the_tv_and_on_the_panel(self):
        self.games_in("GBA", "Game.gba")
        self.cable(True)
        self.hgo(self.UP_TV + "press A\nwait\npress A\nwaitlog menu_back\nquit\n")
        runtime = read(os.path.join(self.run_dir, "retroarch-runtime.cfg"))
        self.assertIn('video_monitor_index = "2"\n', runtime)
        self.assertIn('video_refresh_rate = "60.000"\n', runtime)
        self.assertIn('fps_show = "true"\nvideo_font_enable = "true"\n', runtime)  # test boots only
        self.assertNotIn("audio_device", runtime)  # no TV sound card in this test
        self.cable(False)
        self.hgo(self.UP + "press A\nwait\npress A\nwaitlog menu_back\nquit\n")
        runtime = read(os.path.join(self.run_dir, "retroarch-runtime.cfg"))
        self.assertNotIn("video_monitor_index", runtime)
        self.assertNotIn("fps_show", runtime)
        self.assertIn('video_refresh_rate = "59.999"\n', runtime)

    def state(self):
        return os.path.join(self.games, "PaperPlane", "resume", "game.state")

    def test_unplug_in_a_game_resumes_it_on_the_panel(self):
        """The game saves its state as at a Power hold, but nothing powers off: the output changes and the game starts
        again from the state behind the Resuming screen; the state goes after that game."""
        self.games_in("GBA", "Game.gba")
        self.cable(True)
        out = self.hgo(self.UP_TV + "press A\nwait\npress A\ningame hdmi 0\nwaitlog game_relaunch\nwaitlog menu_back\nsnap resumed\nquit\n",
                       env={"FAKE_RA_MODE": "wait", "FAKE_RESUME": "1", "FAKE_RA_WAIT": "2000", "FAKE_RA_RESUMED_WAIT": "10", "FAKE_RA_END_RC": "0"})
        ev = [l.split()[0] for l in events_of(out, "game_launch", "game_stop_switch", "game_exit", "switch_save", "hdmi_switch",
                                              "game_relaunch")]
        self.assertEqual(ev, ["hdmi_switch", "game_launch", "game_stop_switch", "game_exit", "switch_save", "hdmi_switch",
                              "game_relaunch", "game_launch", "game_exit"], out)
        self.assertIn("game_stop_switch to=panel resume=1", out)
        self.assertIn("switch_save result='ok bytes=14 raw=14 ms=1' rc=0 state=1", out)
        self.assertIn(" switch=1 output=panel\n", out)
        self.assertNotIn("power_off", out)
        self.assertIn("load %s" % self.state(), read(os.path.join(self.run_dir, "ra-args")))
        self.assertFalse(os.path.exists(self.state()))
        self.assertFalse(os.path.exists(os.path.join(self.games, "PaperPlane", "resume", "resume.txt")))

    def test_plug_in_a_game_resumes_it_on_the_tv(self):
        self.games_in("GBA", "Game.gba")
        out = self.hgo(self.UP + "press A\nwait\npress A\ningame hdmi 1\nwaitlog game_relaunch\nwaitlog menu_back\nquit\n",
                       env={"FAKE_RA_MODE": "wait", "FAKE_RESUME": "1", "FAKE_RA_WAIT": "2000", "FAKE_RA_RESUMED_WAIT": "10", "FAKE_RA_END_RC": "0"})
        self.assertIn("game_stop_switch to=tv resume=1", out)
        self.assertRegex(out, r"hdmi_switch to=tv mode=1280x720@60\.000 .* why=probe ")
        self.assertIn(" switch=1 output=tv\n", out)
        runtime = read(os.path.join(self.run_dir, "retroarch-runtime.cfg"))
        self.assertIn('video_monitor_index = "2"\n', runtime)
        self.assertEqual(self.writes(), ["on", "detect", "detect"])

    def test_a_switch_of_output_keeps_the_core(self):
        """A state of gpSP's resumed with the setting at mGBA: gpSP again on the TV."""
        self.games_in("GBA", "Game.gba")
        state = os.path.join(self.games, "States", "gba", "gpSP", "Game.state.auto")
        write(state, "a state")
        out = self.hgo(self.UP + "press A\nwait\npress A\ningame hdmi 1\nwaitlog game_relaunch\nwaitlog menu_back\nquit\n",
                       env={"FAKE_RA_MODE": "wait", "FAKE_RESUME": "1", "FAKE_RA_WAIT": "2000", "FAKE_RA_RESUMED_WAIT": "10", "FAKE_RA_END_RC": "0"})
        self.assertIn("list_resume system=GBA emulator=gpsp\n", out)
        self.assertEqual(re.findall(r"game_launch system=GBA core=\S+/(\w+\.so) ", out), ["gpsp_libretro.so"] * 2)
        self.assertIn(" switch=1 output=tv\n", out)

    def test_a_state_that_does_not_load_on_the_other_output(self):
        """The menu, and the place in the game set aside beside its exit saves."""
        self.games_in("GBA", "Game.gba")
        out = self.hgo(self.UP + "press A\nwait\npress A\ningame hdmi 1\nwaitlog game_relaunch\nwaitlog menu_back\nquit\n",
                       env={"FAKE_RA_MODE": "wait", "FAKE_RESUME": "1", "FAKE_RA_WAIT": "2000", "FAKE_RA_RESUMED_WAIT": "10", "FAKE_RA_END_RC": "75"})
        self.assertIn("state_kept system=GBA result=kept\n", out)
        self.assertEqual(os.listdir(os.path.join(self.games, "States", "gba", "mGBA")), ["Game.state.auto.bak"])
        self.assertFalse(os.path.exists(os.path.join(self.games, "PaperPlane", "resume", "game.state")))

    def test_plug_on_recent_games_in_a_game(self):
        """Menu+Select in a game (main.c quick_*), then the TV plugged in: the game goes on at once, only to save and quit,
        and resumes on the TV as from the game itself."""
        self.games_in("GBA", "Game.gba")
        view = ("ingame sleep 400\ningame down F\ningame down SELECT\ningame up SELECT\ningame up F\n"
                "ingame waitswitcher\n")
        out = self.hgo(self.UP + "press A\nwait\npress A\n" + view + "ingame hdmi 1\nwaitlog game_relaunch\nwaitlog menu_back\nquit\n",
                       env={"FAKE_RA_MODE": "wait", "FAKE_RESUME": "1", "FAKE_RA_WAIT": "2000", "FAKE_RA_RESUMED_WAIT": "10",
                            "FAKE_RA_END_RC": "0", "PP_FAKE_GAME_SHOWN_MS": "50"})
        self.assertIn("quick_open ok=1", out)
        self.assertIn("quick_close ok=1 how=output", out)
        self.assertIn("game_stop_switch to=tv resume=1", out)
        self.assertIn(" switch=1 output=tv\n", out)
        self.assertNotIn("quick_switch", out)

    def test_without_a_state_the_menu_comes_up_on_the_new_output(self):
        """A core without states (the stand-in writes none): the game stopped, the menu on the TV, no relaunch."""
        self.games_in("GBA", "Game.gba")
        out = self.hgo(self.UP + "press A\nwait\npress A\ningame hdmi 1\nwaitlog hdmi_switch to=tv\nquit\n",
                       env={"FAKE_RA_MODE": "wait", "FAKE_RA_WAITS": "2000", "FAKE_RA_UP_AFTER_FRAME": "1"})
        self.assertIn("switch_save result='missing' rc=0 state=0 started=1", out)  # no result file: not RetroArch's "none"
        self.assertIn("hdmi_switch to=tv ", out)
        self.assertNotIn("game_relaunch", out)
        self.assertEqual(out.count("game_launch "), 1)

    # ---- A missed unplug: a "detect" when the screen comes back, and a stop the menu asked for is never an error.
    # The stand-in's "hpd 0|1" moves the cable's line only (no event, the status as it was); a "detect" puts the line
    # into the status and raises an event on a change (the menu acts on that event or on the probe's end, whichever
    # comes first). ----

    def test_a_missed_unplug_is_not_probed_for_on_a_timer(self):
        """No periodic probe: the menu stays on the TV, nothing written after the first probe."""
        self.cable(True)
        out = self.hgo(self.UP_TV + "hpd 0\nsleep 1500\nquit\n")
        self.assertEqual(self.writes(), ["on", "detect"])
        self.assertNotIn("hdmi_recheck", out)
        self.assertEqual(self.output(), "tv 1280x720")

    def test_a_missed_unplug_is_found_when_a_key_turns_the_screen_on(self):
        self.cable(True)
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), "screen_off_s=5\nsleep_after_s=-1\n")
        out = self.hgo(self.UP_TV + "idle 5\nwaitlog screen_off after_s=5\nhpd 0\npress DOWN\nwaitlog hdmi_switch to=panel\nquit\n",
                       env={"PP_FAKE_IDLE": "1"})
        self.assertIn("screen_off after_s=5", out)
        self.assertIn("hdmi_recheck why=key in_game=0 tv=1\n", out)
        self.assertLess(out.index("screen_on reason=key"), out.index("hdmi_switch to=panel"))
        self.assertRegex(out, r"hdmi_switch to=panel rc=0 why=(probe|event) ")
        self.assertEqual(self.writes(), ["on", "detect", "detect"])
        self.assertEqual(self.output(), "panel 720x480")

    def test_a_missed_unplug_is_found_after_a_sleep(self):
        self.cable(True)
        out = self.hgo(self.UP_TV + "hpd 0\npress POWER\nwaitsleep 1\nwaitlog hdmi_switch to=panel\nquit\n", env={"PP_FAKE_SLEEP": "1"})
        self.assertIn("sleep_enter reason=button", out)
        self.assertIn("hdmi_recheck why=wake in_game=0 tv=1\n", out)
        self.assertLess(out.index("sleep_wake "), out.index("hdmi_recheck"))  # after the picture
        self.assertRegex(out, r"hdmi_switch to=panel rc=0 why=(probe|event) ")

    def test_a_missed_unplug_is_found_when_the_lid_opens_on_the_tv(self):
        self.cable(True)
        out = self.hgo(self.UP_TV + "lid 1\nwaitlog lid closed tv=1\nhpd 0\nlid 0\nwaitlog hdmi_switch to=panel\nquit\n")
        self.assertIn("lid closed tv=1", out)
        self.assertIn("hdmi_recheck why=lid in_game=0 tv=1\n", out)
        self.assertRegex(out, r"hdmi_switch to=panel rc=0 why=(probe|event) ")
        self.assertNotIn("sleep_enter", out)

    def test_a_missed_unplug_in_a_game_is_found_after_its_sleep(self):
        """The game's wake: "detect"; the unplug found stops the game for the switch and it goes on from its state on
        the panel."""
        self.games_in("GBA", "Game.gba")
        self.cable(True)
        out = self.hgo(self.UP_TV + "press A\nwait\npress A\ningame hpd 0\ningame down POWER\n"
                       "ingame up POWER\ningame sleep 1500\nquit\n",
                       env={"FAKE_RA_MODE": "wait", "FAKE_RESUME": "1", "FAKE_RA_WAIT": "2000", "FAKE_RA_RESUMED_WAIT": "10",
                            "FAKE_RA_END_RC": "0", "PP_FAKE_SLEEP": "1"})
        self.assertIn("hdmi_event status=1 in_game=1 from=wake tv=1", out)  # the cached status: still connected
        self.assertIn("hdmi_recheck why=wake in_game=1 tv=1\n", out)
        self.assertRegex(out, r"hdmi_event status=0 in_game=1 from=(event|recheck) tv=1\n")
        self.assertIn("game_stop_switch to=panel resume=1", out)
        self.assertIn(" switch=1 output=panel\n", out)
        self.assertEqual(self.output(), "panel 720x480")

    def test_a_missed_unplug_in_a_game_is_found_when_the_lid_opens_on_the_tv(self):
        self.games_in("GBA", "Game.gba")
        self.cable(True)
        out = self.hgo(self.UP_TV + "press A\nwait\npress A\ningame lid 1\ningame waitlog lid closed tv=1 in_game=1\n"
                       "ingame hpd 0\ningame lid 0\ningame sleep 1500\nquit\n",
                       env={"FAKE_RA_MODE": "wait", "FAKE_RESUME": "1", "FAKE_RA_WAIT": "2000", "FAKE_RA_RESUMED_WAIT": "10",
                            "FAKE_RA_END_RC": "0", "PP_FAKE_SLEEP": "1"})
        self.assertIn("lid open tv=1 in_game=1", out)
        self.assertIn("hdmi_recheck why=lid in_game=1 tv=1\n", out)
        self.assertIn("game_stop_switch to=panel resume=1", out)
        self.assertNotIn("sleep_enter", out)

    def test_the_saving_label_follows_the_screen_showing_the_game(self):
        """A plug in a game on the panel: the request names the Saving label drawn at the panel's layout (the panel
        shows the game until the switch); an unplug: none (the TV is gone)."""
        self.games_in("GBA", "Game.gba")
        out = self.hgo(self.UP + "press A\nwait\npress A\ningame hdmi 1\ningame waitlog game_relaunch\ningame sleep 300\n"
                       "ingame hdmi 0\ningame sleep 3000\nquit\n",
                       env={"FAKE_RA_MODE": "wait", "FAKE_RESUME": "1", "FAKE_RA_WAIT": "2000", "FAKE_RA_RESUMED_WAIT": "60",
                            "FAKE_RA_END_RC": "0"})
        self.assertIn("game_stop_switch to=tv resume=1 label=1\n", out)
        self.assertIn("game_stop_switch to=panel resume=1 label=0\n", out)
        lab = os.path.join(self.run_dir, "saving-label")
        reqs = read(os.path.join(self.run_dir, "ra-requests")).splitlines()
        self.assertEqual(len(reqs), 2, reqs)
        self.assertRegex(reqs[0], r"^request label=\d+,\d+," + re.escape(lab) + "$")  # the plug's stop
        self.assertEqual(reqs[1], "request none")  # the unplug's
        with open(lab, "rb") as fh:
            head = fh.read(24)
        self.assertEqual(head[:4], b"PPSC")
        self.assertEqual(struct.unpack("<HH", head[20:24]), (W, H))  # drawn at the panel's layout

    def test_a_power_hold_on_the_tv_saves_with_the_saving_label(self):
        """Power held in a game: the same save; the Saving label only on the TV, which still shows the game (the
        panel's light goes off at the hold)."""
        self.games_in("GBA", "Game.gba")
        self.cable(True)
        out = self.hgo(self.UP_TV + "press A\nwait\npress A\ningame down POWER\nsleep 2000\nquit\n",
                       env={"FAKE_RA_MODE": "wait", "FAKE_RESUME": "1"})
        self.assertIn("game_stop_poweroff reason=hold resume=1 label=1\n", out)
        self.assertRegex(read(os.path.join(self.run_dir, "ra-requests")), r"^request label=\d+,\d+,\S+/saving-label\n$")
        with open(os.path.join(self.run_dir, "saving-label"), "rb") as fh:
            self.assertEqual(struct.unpack("<HH", fh.read(24)[20:24]), (TV_W, TV_H))  # drawn at the TV's layout
        os.remove(os.path.join(self.run_dir, "ra-requests"))
        self.cable(False)
        os.remove(os.path.join(self.games, "PaperPlane", "resume", "resume.txt"))  # no resume boot next
        out = self.hgo(self.UP + "press A\nwait\npress A\ningame down POWER\nsleep 2000\nquit\n",
                       env={"FAKE_RA_MODE": "wait", "FAKE_RESUME": "1"})
        self.assertIn("game_stop_poweroff reason=hold resume=1 label=0\n", out)
        self.assertEqual(read(os.path.join(self.run_dir, "ra-requests")), "request none\n")

    def test_a_switch_before_the_games_first_frame_starts_it_again(self):
        """A game started on a TV whose unplug the kernel missed. RetroArch's own probe raises the
        event before its first frame; the stop (rc 143) leaves no state. No error, the game again from its start on
        the panel ("Starting", no state loaded)."""
        self.games_in("GBA", "Game.gba")
        self.cable(True)
        out = self.hgo(self.UP_TV + "hpd 0\npress A\nwait\npress A\ningame probe\nwaitlog game_relaunch\nwaitlog menu_back\nquit\n",
                       env={"FAKE_RA_MODE": "wait", "FAKE_RA_EARLY": "1", "FAKE_RA_WAIT": "10", "FAKE_RA_END_RC": "0"})
        self.assertIn("hdmi_event status=0 in_game=1 from=event tv=1", out)
        self.assertIn("game_stop_switch to=panel resume=1", out)
        self.assertRegex(out, r"game_exit rc=143 ")
        self.assertRegex(out, r"switch_save result='missing' rc=143 state=0")
        self.assertNotIn("The game stopped with an error", out)
        self.assertIn("game_relaunch system=GBA to=panel fresh=1", out)
        self.assertIn(" switch=1 fresh=1 output=panel\n", out)
        self.assertEqual(out.count("game_launch "), 2)
        self.assertNotIn("load ", read(os.path.join(self.run_dir, "ra-args")))

    def test_an_unplug_right_after_the_launch_starts_the_game_again(self):
        """The same with an unplug the kernel reports, before RetroArch's first frame (unplugged within a second of
        A): no error, the game from its start on the panel."""
        self.games_in("GBA", "Game.gba")
        self.cable(True)
        out = self.hgo(self.UP_TV + "press A\nwait\npress A\ningame hdmi 0\nwaitlog game_relaunch\nwaitlog menu_back\nquit\n",
                       env={"FAKE_RA_MODE": "wait", "FAKE_RA_EARLY": "1", "FAKE_RA_WAIT": "10", "FAKE_RA_END_RC": "0"})
        self.assertRegex(out, r"switch_save result='missing' rc=143 state=0 started=0")
        self.assertNotIn("The game stopped with an error", out)
        self.assertIn(" switch=1 fresh=1 output=panel\n", out)
        self.assertEqual(out.count("game_launch "), 2)

    def test_a_switch_after_the_first_frame_without_a_state_shows_no_error(self):
        """A core without states stopped for the switch after its first frame: the menu on the new output, as before,
        and no error even when RetroArch's exit code is not 0."""
        self.games_in("GBA", "Game.gba")
        out = self.hgo(self.UP + "press A\nwait\npress A\ningame hdmi 1\nwaitlog menu_back\nquit\n",
                       env={"FAKE_RA_MODE": "wait", "FAKE_RA_WAITS": "2000", "FAKE_RA_TERM_RC": "1",
                            "FAKE_RA_UP_AFTER_FRAME": "1"})
        self.assertIn("switch_save result='missing' rc=1 state=0 started=1", out)
        self.assertNotIn("game_relaunch", out)
        self.assertNotIn("The game stopped with an error", out)

    def test_retroarchs_own_menu_only_quits(self):
        self.cable(True)
        out = self.hgo(self.UP_TV + "press START\npress L1\npress UP\nquit\n")
        self.assertIn("hdmi_switch to=tv", out)

    def test_the_lid_does_nothing_on_the_tv(self):
        """Closed on the TV: no sleep. Unplugged with it still closed: a close, the sleep."""
        self.cable(True)
        out = self.hgo(self.UP_TV + "lid 1\nwaitlog lid closed tv=1\nhdmi 0\nwaitsleep 1\nwaitlog sleep_wake\nquit\n",
                       env={"PP_FAKE_SLEEP": "lid"})
        self.assertIn("lid closed tv=1", out)
        self.assertLess(out.index("lid closed tv=1"), out.index("hdmi_switch to=panel"))
        self.assertGreater(out.index("sleep_enter reason=lid"), out.index("hdmi_switch to=panel"))

    def test_the_lid_does_nothing_in_a_game_on_the_tv(self):
        self.games_in("GBA", "Game.gba")
        self.cable(True)
        out = self.hgo(self.UP_TV + "press A\nwait\npress A\ningame lid 1\ningame sleep 200\nquit\n",
                       env={"FAKE_RA_MODE": "wait", "FAKE_RA_WAITS": "60", "PP_FAKE_SLEEP": "1"})
        self.assertIn("lid closed tv=1 in_game=1", out)
        self.assertNotIn("sleep_enter", out)

    def test_brightness_keys_do_nothing_on_the_tv(self):
        self.cable(True)
        out = self.hgo(self.UP_TV + "down F\npress VOLUP\nup F\nsnap light\nquit\n")
        self.assertEqual(self.bl_value("brightness"), BL_MAX * 7 // 10)  # the default level, set on the settings' load
        self.assertNotIn("Light", out)
        self.assertEqual(self.bl_value("bl_power"), 4)

    def test_the_screen_off_timer_blacks_the_tv(self):
        """The TV's CRTC stays lit with a black picture; a key brings the frame back."""
        self.cable(True)
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), "screen_off_s=5\nsleep_after_s=-1\n")
        out = self.hgo(self.UP_TV + "snap lit\nidle 5\nwaitlog screen_off after_s=5\nsnap dark\npress DOWN\nwaitlog screen_on reason=key\n"
                       "snap back\nquit\n", env={"PP_FAKE_IDLE": "1"})
        self.assertIn("screen_off after_s=5", out)
        self.assertEqual(self.tv_frame("dark"), bytes(TV_W * TV_H * 4))
        self.assertEqual(self.tv_frame("back"), self.tv_frame("lit"))
        self.assertEqual(self.bl_value("bl_power"), 4)  # the panel's light stays off throughout

    def test_a_sleep_on_the_tv_and_an_unplug_while_asleep(self):
        self.cable(True)
        out = self.hgo(self.UP_TV + "press POWER\nwaitsleep 1\nwaitlog hdmi_switch to=panel\nquit\n", env={"PP_FAKE_SLEEP": "1~h0"})
        self.assertIn("sleep_enter reason=button", out)
        self.assertRegex(out, r"hdmi_switch to=panel rc=0 why=wake ")
        self.assertEqual(self.bl_value("bl_power"), 0)

    def test_a_sleep_on_the_tv_stays_on_the_tv(self):
        self.cable(True)
        # The wake's recheck: its probe's end, then 100 ms for a switch that must not come.
        out = self.hgo(self.UP_TV + "press POWER\nwaitsleep 1\nwaitlog hdmi_probe first=0\nsleep 100\nsnap woke\nquit\n",
                       env={"PP_FAKE_SLEEP": "1"})
        self.assertEqual(out.count("hdmi_switch"), 1)
        self.assertEqual(len(self.tv_frame("woke")), TV_W * TV_H * 4)
        self.assertNotEqual(self.tv_frame("woke"), bytes(TV_W * TV_H * 4))

    def test_a_game_sleep_and_a_plug_while_asleep(self):
        self.games_in("GBA", "Game.gba")
        out = self.hgo(self.UP + "press A\nwait\npress A\ningame down POWER\ningame up POWER\n"
                       "ingame sleep 1500\nquit\n",
                       env={"FAKE_RA_MODE": "wait", "FAKE_RESUME": "1", "FAKE_RA_WAIT": "2000", "FAKE_RA_RESUMED_WAIT": "10", "FAKE_RA_END_RC": "0",
                            "PP_FAKE_SLEEP": "1~h1"})
        self.assertIn("hdmi_event status=1 in_game=1 from=wake tv=0", out)
        self.assertIn("game_stop_switch to=tv resume=1", out)
        self.assertIn(" switch=1 output=tv\n", out)

    def test_art_book_next_is_hangar_grid_on_the_tv(self):
        """Art Book Next has no pack at 1280x720: the TV shows Hangar - Grid; back on the panel, the carousel."""
        self.cable(True)
        self.games_in("GBA", "Game.gba")
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), "theme=hangar-grid\n")
        themes = os.path.join(ROOT, "out", "theme")
        self.hgo(self.UP_TV + "waitbattery\nsnap tv\nquit\n", env={"PP_THEMES_DIR": themes})
        grid = self.tv_frame("tv")
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), "theme=art-book-next\n")
        out = self.hgo(self.UP_TV + "waitbattery\nwaittheme\nsnap tv\npress RIGHT\npress LEFT\nhdmi 0\nwaitlog hdmi_switch to=panel\n"
                       "waittheme\nsnap panel\nquit\n", env={"PP_THEMES_DIR": themes})
        self.assertIn("hdmi_switch to=tv", out)
        self.assertIn("hdmi_switch to=panel", out)
        self.assertEqual(self.tv_frame("tv"), grid)
        self.assertEqual(len(self.tv_frame("panel")), W * H * 4)
        tv_write_png(os.path.join(TOUR, "hdmi-art-book-next-on-tv.png"), self.tv_frame("tv"))

    def test_on_the_tv_every_theme_is_hangar(self):
        """No theme has a pack at the TV's size: on the TV the whole menu is Hangar's, Hangar - List where chosen, else
        Hangar - Grid, in Hangar's colours and font (Pixel's Departure and its chrome not), with Background, Accent
        colour and Font where they are not Theme; on the panel again, the theme's own."""
        self.cable(True)
        self.games_in("GBA", "Game.gba")
        themes = os.path.join(ROOT, "out", "theme")

        def tv(settings):
            write(os.path.join(self.games, "PaperPlane", "settings.txt"), settings)
            self.hgo(self.UP_TV + "waitbattery\nwaittheme\nsnap home\npress START\nsnap settings\nquit\n",
                     env={"PP_THEMES_DIR": themes, "PP_FONT_DIR": os.path.join(ROOT, "out", "fonts")})
            return self.tv_frame("home"), self.tv_frame("settings")
        grid, listed = tv("theme=hangar-grid\n"), tv("theme=hangar-list\n")
        self.assertNotEqual(grid[0], listed[0])
        self.assertEqual(tv("theme=pixel\n"), grid)
        self.assertEqual(tv("theme=art-book-next\n"), grid)
        user = "background=white\naccent=rose\nfont=rounded\n"
        self.assertEqual(tv("theme=pixel\n" + user), tv("theme=hangar-grid\n" + user))
        self.assertEqual(tv("theme=hangar-list\nbackground=white\n")[1], tv("theme=pixel\nbackground=white\n")[1])
        # The panel: Pixel's own Settings (its font, no title bar), not Hangar's.
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), "theme=pixel\n")
        self.hgo(self.UP_TV + "waitbattery\nwaittheme\nhdmi 0\nwaitlog hdmi_switch to=panel\nwaittheme\npress START\nwaittheme\n"
                 "snap panel\nquit\n", env={"PP_THEMES_DIR": themes, "PP_FONT_DIR": os.path.join(ROOT, "out", "fonts")})
        pixel = self.frame("panel")
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), "theme=hangar-grid\n")  # the cable out since
        self.hgo(self.UP + "waitbattery\npress START\nsnap panel\nquit\n",
                 env={"PP_THEMES_DIR": themes, "PP_FONT_DIR": os.path.join(ROOT, "out", "fonts")})
        self.assertNotEqual(self.frame("panel"), pixel)

    def picker_previews(self):
        """The theme picker's previews for the RG SP's 720x480 as the build makes them (python3 -I
        scripts/build_previews.py --platform h700, the suites' build-theme step), in a folder for PP_THEME_PREVIEWS."""
        import build_previews
        screens = os.path.join(ROOT, "out", "previews", "h700", "screens")
        if not os.path.isdir(os.path.join(screens, "720x480")):
            self.skipTest("run python3 -I scripts/build_previews.py --platform h700")
        top = os.path.join(self.tmp, "previews")
        os.makedirs(top)
        with open(os.path.join(top, "720x480.pack"), "wb") as fh:
            fh.write(build_previews.pack_bytes("h700", "720x480", build_previews.THEMES, screens))
        return {"PP_THEME_PREVIEWS": top, "PP_THEMES_DIR": os.path.join(ROOT, "out", "theme")}

    def test_the_theme_picker_on_the_tv(self):
        """A first start with a cable in: the picker on the panel, then on the TV with the panel's previews larger;
        Left twice to Art Book Next (past Pixel) reads nothing there (no carousel theme has a pack at the TV's size); A
        takes it and saves it; back on the panel its carousel shows."""
        self.cable(True)
        self.games_in("GBA", "Game.gba")
        out = self.hgo(self.UP_TV + "snap tv\npress LEFT\npress LEFT\nsnap tv-artbook\npress A\npress A\nhdmi 0\n"
                       "waitlog hdmi_switch to=panel\nwaittheme\nsnap panel\nquit\n", env=self.picker_previews())
        self.assertRegex(out, r" theme_picker shown=1 themes=5 pictures=5 selected=hangar-grid ")
        self.assertLess(out.index(" theme_picker "), out.index("hdmi_switch to=tv"))
        self.assertEqual(len(self.tv_frame("tv")), TV_W * TV_H * 4)
        self.assertIn(" theme_picked theme=art-book-next\n", out)
        self.assertIn("theme=art-book-next\n", read(os.path.join(self.games, "PaperPlane", "settings.txt")))
        self.assertEqual(len(self.tv_frame("panel")), W * H * 4)
        self.assertNotIn("theme_pack ok=0", out)
        tv_write_png(os.path.join(TOUR, "hdmi-theme-picker-on-tv.png"), self.tv_frame("tv"))
        tv_write_png(os.path.join(TOUR, "hdmi-theme-picker-art-book-next-on-tv.png"), self.tv_frame("tv-artbook"))
        frames_to_png.write_png(os.path.join(TOUR, "hdmi-theme-picker-then-panel.png"),
                                frames_to_png.to_panel(frames_to_png.load(os.path.join(self.frames, "panel.fb"))))

    # ---- The TV's EDID waited for; a switch after a resume load ----

    def test_a_plug_before_the_tvs_edid_waits_for_it(self):
        """A plug probed before the TV answered gave the kernel's 5 modes without EDID and 640x480 (Hardware
        verified). So "detect" again every 150 ms while the edid file is empty, and the mode from the TV's own list."""
        write(os.path.join(self.conn, "edid"), "")
        out = self.hgo(self.UP + "hdmi 1\nsleep 400\nedid 1\nwaitlog hdmi_switch to=tv\nquit\n")  # 400: the TV answers late
        m = re.search(r"hdmi_probe first=0 rc_on=0 rc_detect=0 status=1 tries=(\d+) edid=128 ms=(\d+)\n", out)
        self.assertTrue(m, out)
        tries = int(m.group(1))
        self.assertGreaterEqual(tries, 2)
        self.assertGreaterEqual(int(m.group(2)), 300)
        self.assertRegex(out, r"hdmi_switch to=tv mode=1280x720@60\.000 pick=0/2 why=probe ")
        self.assertNotIn("640x480", out)
        self.assertEqual(self.writes(), ["on", "detect"] + ["detect"] * tries)

    def test_no_edid_takes_the_list_after_the_wait(self):
        """The TV never answers (a cable without DDC, a TV still asleep): after 1.5 s the list as it is, the kernel's
        640x480 among its 5 modes (pick 4/5)."""
        write(os.path.join(self.conn, "edid"), "")
        self.cable(True)
        out = self.hgo(self.UP_TV + "quit\n")  # after the 1.5 s wait (its ms asserted)
        m = re.search(r"hdmi_probe first=1 rc_on=0 rc_detect=0 status=1 tries=(\d+) edid=0 ms=(\d+)\n", out)
        self.assertTrue(m, out)
        self.assertGreaterEqual(int(m.group(2)), 1500)
        self.assertGreaterEqual(int(m.group(1)), 8)
        self.assertRegex(out, r"hdmi_switch to=tv mode=640x480@59\.940 pick=4/5 why=probe ")

    def test_a_switch_waits_for_the_resume_load(self):
        """A plug in the game started again from its state, before RetroArch has loaded it: the stop waits for the
        load's line (a stop before it would save the fresh start over the state), then the game again on the TV."""
        self.games_in("GBA", "Game.gba")
        self.cable(True)
        out = self.hgo(self.UP_TV + "press A\nwait\npress A\ningame hdmi 0\ningame waitlog game_relaunch\ningame hdmi 1\n"
                       "ingame sleep 3000\nquit\n",
                       env={"FAKE_RA_MODE": "wait", "FAKE_RESUME": "1", "FAKE_RA_WAIT": "2000", "FAKE_RA_RESUMED_WAIT": "60",
                            "FAKE_RA_LOAD_DELAY": "1", "FAKE_RA_END_RC": "0"})
        ev = [l.split()[0] for l in events_of(out, "game_launch", "game_stop_switch", "game_switch_deferred", "game_relaunch")]
        self.assertEqual(ev, ["game_launch", "game_stop_switch", "game_relaunch", "game_launch", "game_switch_deferred",
                              "game_switch_deferred", "game_stop_switch", "game_relaunch", "game_launch"], out)
        self.assertIn("game_switch_deferred why=resume_load", out)
        m = re.search(r"game_switch_deferred over_ms=(\d+)", out)
        self.assertTrue(m and int(m.group(1)) >= 700, out)
        self.assertIn("game_stop_switch to=tv resume=1", out)
        self.assertEqual(out.count("switch_save result='ok bytes=14 raw=14 ms=1' rc=0 state=1"), 2, out)
        self.assertIn(" switch=1 output=tv\n", out)

    # ---- A resume boot's game (without a watch, a cable plugged in during the game resumed after a power-off does
    # nothing until the game ends): the watch opens at that launch, its first probe once the game is up, nothing
    # waited for. ----

    def power_off_in_a_game(self):
        self.games_in("GBA", "Game.gba")
        out = self.hgo(self.UP + "press A\nwait\npress A\ningame down POWER\nsleep 2000\nquit\n",
                       env={"FAKE_RA_MODE": "wait", "FAKE_RESUME": "1"})
        self.assertIn("power_off reason=hold", out)
        self.assertTrue(os.path.exists(self.state()))
        return len(self.writes())  # that boot's own first probe

    RESUMED = {"FAKE_RA_MODE": "wait", "FAKE_RESUME": "1", "FAKE_RA_RESUMED_WAIT": "150", "FAKE_RA_END_RC": "0"}

    def test_a_plug_in_a_resumed_game_moves_it_to_the_tv(self):
        n = self.power_off_in_a_game()
        out = self.hgo("ingame waitlog hdmi_probe first=1\ningame hdmi 1\ningame sleep 2500\nquit\n", env=self.RESUMED)  # the plug after the watch's first probe
        self.assertIn("hdmi_watch on=1 events=1 why=resume\n", out)
        self.assertLess(out.index("resume_launch "), out.index("hdmi_watch on=1 events=1 why=resume"))
        self.assertIn("game_stop_switch to=tv resume=1", out)
        self.assertLess(out.index("game_stop_switch to=tv"), out.index("game_exit "))
        self.assertRegex(out, r"hdmi_switch to=tv mode=1280x720@60\.000 .* why=probe ")
        self.assertIn(" switch=1 output=tv\n", out)
        self.assertEqual(self.writes()[n:n + 2], ["on", "detect"])  # the first probe first ("on": dw-hdmi's own force)
        self.assertEqual(out.count("hdmi_watch "), 1, out)  # the menu's start opens no second one
        self.assertIn("load %s/PaperPlane/resume/game.state" % self.games, read(os.path.join(self.run_dir, "ra-args")))
        self.assertFalse(os.path.exists(self.state()))  # gone after the game on the TV

    def test_a_tv_at_a_resume_boot_gets_the_game_once_loaded(self):
        """The resumed game starts on the panel as before (nothing probed or waited for before it); once its state is
        in (the load line, here 1 s late) the watch's first probe finds the TV and the game moves to it from a new
        state, as for a plug."""
        n = self.power_off_in_a_game()
        self.cable(True)
        out = self.hgo("ingame sleep 3500\nquit\n", env=dict(self.RESUMED, FAKE_RA_LOAD_DELAY="1"))
        launch = out.index("game_launch ")
        self.assertNotIn("hdmi_probe", out[:launch])
        self.assertEqual(self.writes()[n:n + 2], ["on", "detect"])
        m = re.search(r"hdmi_first_probe in_game=1 after_launch_ms=(\d+)\n", out)
        self.assertTrue(m and int(m.group(1)) >= 900, out)  # after the load, not into RetroArch's start
        self.assertRegex(out, r"hdmi_probe first=1 rc_on=0 rc_detect=0 status=1 ")
        self.assertIn("game_stop_switch to=tv resume=1", out)
        self.assertIn(" switch=1 output=tv\n", out)

    def test_a_resume_boot_without_a_tv_stays_on_the_panel(self):
        n = self.power_off_in_a_game()
        out = self.hgo("ingame sleep 1500\nquit\n", env=self.RESUMED)
        self.assertNotIn("hdmi_probe", out[:out.index("game_launch ")])
        self.assertRegex(out, r"hdmi_first_probe in_game=1 after_launch_ms=\d+\n")
        self.assertRegex(out, r"hdmi_probe first=1 rc_on=0 rc_detect=0 status=0 ")
        self.assertNotIn("game_stop_switch", out)
        self.assertNotIn("hdmi_switch", out)
        self.assertEqual(self.writes()[n:], ["on", "detect"])  # one first probe, none again at the menu's start

    # ---- The cable checked after every game and before every launch ----

    def test_an_unplug_deferred_for_the_load_is_never_lost(self):
        """A plug in a game, the game again on the TV from its state, the cable out during that load (deferred), then
        RetroArch died without the TV (rc 139). So: the panel at that exit, before the menu draws,
        and the game again on the panel from the same state; never the absent TV again."""
        self.games_in("GBA", "Game.gba")
        out = self.hgo(self.UP + "press A\nwait\npress A\ningame hdmi 1\ningame waitlog game_relaunch\ningame hdmi 0\n"
                       "ingame sleep 4000\nquit\n",
                       env={"FAKE_RA_MODE": "wait", "FAKE_RESUME": "1", "FAKE_RA_WAIT": "2000", "FAKE_RA_RESUMED_WAIT": "60",
                            "FAKE_RA_LOAD_DELAY": "1", "FAKE_RA_END_RC": "0", "FAKE_RA_TV_NEEDS_CABLE": "1"})
        ev = [l.split()[0] + (" " + l.split()[1] if l.startswith(("hdmi_switch", "game_exit")) else "")
              for l in events_of(out, "game_launch", "game_stop_switch", "game_switch_deferred", "game_relaunch",
                                 "hdmi_switch", "game_exit", "menu_back")]
        self.assertEqual(ev, ["game_launch", "game_stop_switch", "game_exit rc=0", "hdmi_switch to=tv", "menu_back",
                              "game_relaunch", "game_launch", "game_switch_deferred", "game_exit rc=139",
                              "hdmi_switch to=panel", "game_switch_deferred", "menu_back", "game_relaunch", "game_launch",
                              "game_exit rc=0", "menu_back"], out)
        self.assertRegex(out, r"hdmi_switch to=panel rc=0 why=game_exit ")
        self.assertIn("game_switch_deferred ended=1 rc=139 to=panel relaunch=1", out)
        self.assertIn("game_relaunch system=GBA to=panel\n", out)
        self.assertIn(" switch=1 output=panel\n", out)
        self.assertEqual(out.count("game_exit rc=139"), 1, out)
        self.assertIn("load %s/PaperPlane/resume/game.state" % self.games, read(os.path.join(self.run_dir, "ra-args")))
        self.assertNotIn("The game stopped with an error", out)
        self.assertEqual(self.output(), "panel 720x480")
        self.assertEqual(self.bl_value("bl_power"), 0)

    def test_after_a_game_the_output_follows_the_cable_before_the_menu_draws(self):
        """An unplug whose event a game's loop never saw (the status file only): at the game's own end the panel,
        before the menu's first frame."""
        self.games_in("GBA", "Game.gba")
        self.cable(True)
        out = self.hgo(self.UP_TV + "press A\nwait\npress A\ningame hdmi 0 quiet\ningame sleep 1500\nquit\n",
                       env={"FAKE_RA_MODE": "wait", "FAKE_RA_WAIT": "40", "FAKE_RA_END_RC": "0"})
        self.assertLess(out.index("hdmi_switch to=tv"), out.index("game_launch"))  # launched on the TV
        self.assertRegex(out, r"hdmi_switch to=panel rc=0 why=game_exit ")
        self.assertLess(out.index("game_exit"), out.index("hdmi_switch to=panel"))
        self.assertLess(out.index("hdmi_switch to=panel"), out.index("menu_back"))
        self.assertNotIn("game_switch_deferred", out)
        self.assertEqual(self.output(), "panel 720x480")

    def test_a_launch_never_goes_to_an_absent_tv(self):
        """The menu on the TV, the cable out with no event: the launch switches to the panel first, and RetroArch gets
        the panel (a TV-only RetroArch would die: rc 139)."""
        self.games_in("GBA", "Game.gba")
        self.cable(True)
        out = self.hgo(self.UP_TV + "hdmi 0 quiet\npress A\nwait\npress A\nwaitlog menu_back\nquit\n",
                       env={"FAKE_RA_TV_NEEDS_CABLE": "1"})
        self.assertIn("hdmi_switch to=tv", out)
        self.assertRegex(out, r"hdmi_switch to=panel rc=0 why=game_launch ")
        self.assertLess(out.index("hdmi_switch to=panel"), out.index("game_launch"))
        self.assertIn("game_exit rc=0", out)
        self.assertNotIn("rc=139", out)
        self.assertEqual(self.output(), "panel 720x480")

    def test_a_plug_with_no_event_is_left_to_the_menu_after_the_game(self):
        """Before a launch only a switch that needs no probe: a cable in with no fresh list waits for the game's end
        (no probe into the game's start); after it the probe, then the TV."""
        self.games_in("GBA", "Game.gba")
        out = self.hgo(self.UP + "hdmi 1 quiet\npress A\nwait\npress A\nwaitlog hdmi_switch to=tv\nquit\n")
        self.assertNotIn("why=game_launch", out)
        self.assertLess(out.index("game_exit"), out.index("hdmi_switch to=tv"))
        self.assertRegex(out, r"hdmi_switch to=tv mode=1280x720@60\.000 pick=0/2 why=probe ")
        self.assertEqual(self.output(), "tv 1280x720")

    # ---- The watch on again when the menu has KMS again after a fall-back to fb0 ----

    def test_a_fall_back_to_fb0_turns_the_watch_on_again_at_the_next_launch(self):
        """The take-back failed twice, fb0, the watch off for the rest of the boot. So the next
        launch's hand-over turns it on again and rechecks: a cable plugged in meanwhile takes the TV."""
        self.games_in("GBA", "Game.gba")
        # The watch off after the failed take-back: the plug raises nothing until the next launch's recheck.
        # The second launch held before RetroArch's handler (FAKE_RA_EARLY_AT): the recheck's stop comes before it has
        # started, whatever the host's speed, so the game starts again on the TV.
        out = self.hgo(self.UP + "press A\nwait\npress A\nwaitlog hdmi_watch on=0 why=kms_lost\nhdmi 1\npress A\n"
                       "waitlog game_relaunch\nwaitlog menu_back\nquit\n", env={"PP_FAKE_TAKE_BACK_FAIL": "2,3", "FAKE_RA_EARLY_AT": "2"})
        self.assertIn("hdmi_watch on=0 why=kms_lost\n", out)
        self.assertEqual(out.count("display_handover to=kms"), 2, out)
        self.assertIn("hdmi_watch on=1 events=1 why=kms_back in_game=1\n", out)
        self.assertIn("hdmi_recheck why=kms_back in_game=1 tv=0\n", out)
        self.assertLess(out.index("why=kms_back"), out.index("hdmi_switch to=tv"))
        self.assertEqual(self.output(), "tv 1280x720")

    def test_a_fall_back_to_fb0_turns_the_watch_on_again_at_a_wake(self):
        """In the menu on fb0: a wake (as the lid and a key after screen off: hdmi_recheck) hands over to KMS again,
        then the watch and its recheck."""
        self.games_in("GBA", "Game.gba")
        out = self.hgo(self.UP + "press A\nwait\npress A\nwaitlog hdmi_watch on=0 why=kms_lost\nhdmi 1\npress POWER\n"
                       "waitsleep 1\nwaitlog hdmi_switch to=tv\nquit\n", env={"PP_FAKE_TAKE_BACK_FAIL": "2,3", "PP_FAKE_SLEEP": "1"})
        self.assertIn("hdmi_watch on=0 why=kms_lost\n", out)
        self.assertIn("hdmi_watch on=1 events=1 why=kms_back in_game=0\n", out)
        self.assertLess(out.index("sleep_wake "), out.index("why=kms_back"))
        self.assertRegex(out, r"hdmi_switch to=tv mode=1280x720@60\.000 pick=0/2 why=probe ")
        self.assertEqual(self.output(), "tv 1280x720")

    def test_without_the_tv_a_fall_back_to_fb0_starts_no_watch(self):
        """The one pp-menu on a chip or device without HDMI (here the RK3326, PP_CHIP): the same two failed
        take-backs, then a launch and a wake, run nothing of the TV's code (no watch, no uevent socket, no recheck)."""
        self.games_in("GBA", "Game.gba")
        out = self.hgo("wait\nwaitall\nwaitlog display_handover\npress A\nwait\npress A\nwaitlog menu_back\npress A\nwait\npress A\n"
                       "waitlog menu_back\npress POWER\nwaitsleep 1\nwaitlog sleep_wake\nquit\n",
                       env={"PP_FAKE_TAKE_BACK_FAIL": "2,3", "PP_FAKE_SLEEP": "1", "PP_CHIP": "rk3326"})
        self.assertIn("display_check path=kms retry", out)  # the fall-back happened
        self.assertIn("sleep_wake ", out)
        self.assertNotIn("hdmi_", out)

    # ---- The TV's sound (hdmi.h) ----

    def sound_rig(self, fail=False, slow=0):
        """A stand-in for BusyBox's modprobe (its arguments logged) and /proc/asound/cards: the codec, and the TV's card
        once the machine driver is loaded; fail: the modules are not there (the default kernel)."""
        self.proc = os.path.join(self.tmp, "proc")
        cards = os.path.join(self.proc, "asound", "cards")
        write(cards, " 0 [Codec          ]: sun4i-codec - H616 Audio Codec\n                      H616 Audio Codec\n")
        self.mp_log = os.path.join(self.tmp, "modprobe.log")
        self.mixer = os.path.join(self.tmp, "mixer")
        mp = os.path.join(self.tmp, "modprobe")
        # The same script for every test, its files and choices from the environment: linked from exec_cache, so
        # macOS's first-exec check (up to a second under load) is not added to the modules' time.
        exec_cache.install(mp, "#!/bin/sh\necho \"$*\" >> \"$PP_TEST_MP_LOG\"\n"
                               "[ -n \"$PP_TEST_MP_FAIL\" ] && echo \"modprobe: module $2 not found in modules.dep\" && exit 1\n"
                               "[ -n \"$PP_TEST_MP_SLOW\" ] && sleep \"$PP_TEST_MP_SLOW\"\n"
                               "[ \"$2\" = snd_soc_sunxi_machine ] && printf ' 1 [HDMI           ]: HDMI - HDMI\\n                      HDMI\\n' >> \"$PP_TEST_MP_CARDS\"\n"
                               "exit 0\n")
        env = {"PP_HDMI_MODPROBE": mp, "PP_PROC": self.proc, "PP_FAKE_MIXER": self.mixer, "PP_FAKE_JACK": "0",
               "PP_TEST_MP_LOG": self.mp_log, "PP_TEST_MP_CARDS": cards}
        if fail:
            env["PP_TEST_MP_FAIL"] = "1"
        if slow:
            env["PP_TEST_MP_SLOW"] = str(slow)
        return env

    def volume(self):
        """The saved volume; the settings' first value (14) when nothing changed it (no file written)."""
        path = os.path.join(self.games, "PaperPlane", "settings.txt")
        m = re.search(r"^volume=(\d+)$", read(path), re.M) if os.path.exists(path) else None
        return int(m.group(1)) if m else 14

    def speaker(self):
        return [l.split("=")[1] for l in read(self.mixer).split("\n") if l.startswith("Speaker Switch=")] \
            if os.path.exists(self.mixer) else []

    def test_the_sound_goes_to_the_tv_and_back(self):
        """The first plug loads the audio hub's modules (once), then the previews and the games go to the TV's card and
        the speaker is off (the codec idle: the shared clock); unplugged: the device again."""
        self.games_in("GBA", "Game.gba")
        self.cable(True)
        env = self.sound_rig()
        # The game only once the sound is on the TV (its log line: a fixed 700 ms is too short under load). The last
        # unplug's two lines, the main thread's and the speaker thread's, come in either order: the main thread's
        # counted (waitcount), the speaker's looked for from the plug before it on (waitlog).
        out = self.hgo("wait\nwaitall\nwaitlog hdmi_sound to=tv\npress A\nwait\npress A\nwaitlog menu_back\nhdmi 0\n"
                       "waitlog hdmi_sound to=device\nhdmi 1\nwaitlog hdmi_sound to=tv\nhdmi 0\nwaitcount 2 hdmi_sound to=device\n"
                       "waitlog speaker_switch on=1 why=tv\nquit\n", env=env)
        self.assertEqual(read(self.mp_log).split("\n")[:-1], ["modprobe snd_soc_sunxi_ahub", "modprobe snd_soc_sunxi_machine"])
        self.assertRegex(out, r"hdmi_sound_load rc_hub=0 rc_card=0 card=1 load_ms=\d+ ms=\d+\n")
        self.assertEqual(out.count("hdmi_sound_load "), 1)
        ev = [l.split()[1] for l in events_of(out, "hdmi_sound")]
        self.assertEqual(ev, ["to=tv", "to=device", "to=tv", "to=device"], out)
        self.assertIn("media_pcm pcm=1,0", out)
        self.assertIn("media_pcm pcm=default", out)
        self.assertLess(out.index("hdmi_sound to=tv"), out.index("game_launch"))
        runtime = read(os.path.join(self.run_dir, "retroarch-runtime.cfg"))
        self.assertIn('audio_device = "pp_hdmi"\n', runtime)
        sp = self.speaker()
        self.assertEqual(sp[-1], "1")
        self.assertIn("0", sp)
        self.assertRegex(out, r"speaker_switch on=0 why=tv rc=0 ")

    def test_headphones_before_the_tv(self):
        """Bluetooth headphones while the TV plays: the sound goes to them (Bluetooth before the TV: main.c sound_route),
        the game's too; gone, the TV's again. The speaker stays off throughout (no write between the two)."""
        self.games_in("GBA", "Game.gba")
        self.cable(True)
        env = self.sound_rig()
        env.update(bt_stand_in(self.tmp))
        bt_headphones_playing(self, env)
        bt_state(env, paired=["d5"], audio=True, bt="off")  # paired, their stream not there yet
        ppbt = os.path.join(env["PAPERPLANE_LIB"], "ppbt")
        # Bluetooth's on and the TV's sound come from two loads in the background: counted (waitcount), in either order.
        out = self.hgo("wait\nwaitall\nwaitcount 1 hdmi_sound to=tv\nwaitcount 1 bt_row_host icon=1 bt=2 \n"
                       f"run {ppbt} __audio on\nwaitlog bt_sound to=bluetooth card=2 \npress A\nwait\npress A\n"
                       f"waitlog menu_back\nrun {ppbt} __audio off\nwaitlog hdmi_sound to=tv card=1 why=bluetooth\nquit\n",
                       env=env)
        ev = [" ".join(l.split()[1:3]) for l in out.splitlines() if " hdmi_sound to=" in l or " bt_sound to=" in l]
        self.assertEqual(ev, ["hdmi_sound to=tv", "bt_sound to=bluetooth", "hdmi_sound to=tv"], out)
        self.assertLess(out.index("bt_sound to=bluetooth"), out.index("game_launch"))
        runtime = read(os.path.join(self.run_dir, "retroarch-runtime.cfg"))
        self.assertIn('audio_device = "pp_bt"\n', runtime)
        self.assertIn('video_monitor_index = "2"\n', runtime)  # the picture stays on the TV
        self.assertEqual(self.speaker(), ["1", "0"])
        self.assertEqual(read(os.path.join(env["PP_PPBT_AUDIO_RUN"], "volume")), "10\n")

    def test_button_sounds_keep_the_tvs_stream_running(self):
        """Button sounds on (src/features/uisound.h, its model PCM): on the TV's card the stream starts as soon as the
        sound moves there and runs on with silence between sounds (no stop, no underrun over a second), so the TV keeps
        its sound on; a key's sound is mixed into it. Unplugged: closed, and the device's codec opened again."""
        self.games_in("GBA", "Game.gba")
        self.cable(True)
        env = self.sound_rig()
        env.update({"PP_UISOUND_FAKE_PCM": "1", "pp_testlog": "1"})
        out = self.hgo("wait\nwaitall\nwaitlog hdmi_sound to=tv\nwaitlog uisound_open pcm=1,0\nsleep 500\npress DOWN\n"
                       "sleep 1000\nhdmi 0\nwaitlog hdmi_sound to=device\nwaitlog uisound_open pcm=0,0\nsleep 100\nquit\n",
                       env=env)
        tv = out[out.index(" uisound_open pcm=1,0 why=front "):out.index("hdmi_sound to=device")]
        self.assertIn("uisound_fake op=start", tv)
        self.assertEqual(tv.count("uisound_fake op=start"), 1, out)  # started once, never stopped and restarted
        self.assertNotIn("uisound_fake op=drop", tv)
        self.assertIn("op=sound name=move", tv)
        back = out[out.index("hdmi_sound to=device"):]
        self.assertIn("uisound_close why=output", back)
        self.assertIn("uisound_open pcm=0,0 why=front", back)

    def test_button_sounds_keep_the_headphones_stream_running(self):
        """Button sounds on with Bluetooth headphones (the loopback card 2, kept as the TV's): the first fill of the kept
        stream reaches its start threshold, so the kernel starts it (the model does as the kernel); the menu takes it
        as started: opened once, started once, never stopped, reset or closed, and a key's sound is mixed in."""
        self.games_in("GBA", "Game.gba")
        env = self.sound_rig()
        env.update(bt_stand_in(self.tmp))
        bt_headphones_playing(self, env)
        env.update({"PP_UISOUND_FAKE_PCM": "1", "pp_testlog": "1"})
        out = self.hgo("wait\nwaitall\nwaitlog uisound_open pcm=2,0\nsleep 500\npress DOWN\nsleep 1000\nquit\n", env=env)
        self.assertIn("bt_sound to=bluetooth card=2 ", out)
        # Up to the quit's own drop and close.
        self.assertIn(" uisound_close why=exit ", out)
        end = out.rindex(" uisound_fake op=drop ", 0, out.index(" uisound_close why=exit "))
        bt = out[out.index(" uisound_open pcm=2,0 "):end]
        self.assertEqual(bt.count("uisound_open "), 1, out)
        self.assertEqual(bt.count("uisound_fake op=start"), 1, out)  # the kernel's start, taken as the stream's
        self.assertNotIn("uisound_fake op=drop", bt)
        self.assertNotIn("uisound_close", bt)
        self.assertIn("op=sound name=move", bt)

    def test_without_the_modules_the_sound_stays_on_the_device(self):
        """The default kernel has no audio hub: the picture on the TV, the sound on the device, the volume keys as
        always."""
        self.games_in("GBA", "Game.gba")
        self.cable(True)
        out = self.hgo(self.UP_TV + "waitlog hdmi_sound_load\npress VOLUP\npress A\nwait\npress A\nwaitlog menu_back\nquit\n",
                       env=self.sound_rig(fail=True))
        self.assertRegex(out, r"hdmi_sound_load rc_hub=1 rc_card=0 card=-1 load_ms=\d+ ms=\d+ out='modprobe: module "
                              r"snd_soc_sunxi_ahub not found in modules.dep'\n")
        self.assertIn("hdmi_switch to=tv", out)
        self.assertNotIn("hdmi_sound to=", out)
        self.assertNotIn("audio_device", read(os.path.join(self.run_dir, "retroarch-runtime.cfg")))
        self.assertEqual(self.volume(), 15)  # the key did its step
        self.assertNotIn("0", self.speaker())

    def test_the_volume_keys_do_nothing_on_the_tvs_sound(self):
        """The TV's card has no volume of its own: full level, the TV's remote sets it (proposed); the keys do nothing
        and show nothing."""
        self.cable(True)
        out = self.hgo("wait\nwaitall\nwaitlog hdmi_sound to=tv\npress VOLUP\npress VOLDOWN\nquit\n", env=self.sound_rig())
        self.assertIn("hdmi_sound to=tv", out)
        self.assertEqual(self.volume(), 14)  # unchanged (the settings' first value)

    def test_a_game_waits_for_the_tvs_sound_card(self):
        """A game started while the modules still load waits for them (at most 3 s): its sound goes to the TV."""
        self.games_in("GBA", "Game.gba")
        self.cable(True)
        out = self.hgo(self.UP_TV + "press A\nwait\npress A\nwaitlog menu_back\nquit\n", env=self.sound_rig(slow=1))
        self.assertRegex(out, r"game_prepare hdmi_sound=ready wait_ms=\d+\n")
        self.assertIn('audio_device = "pp_hdmi"\n', read(os.path.join(self.run_dir, "retroarch-runtime.cfg")))

    def test_every_screen_on_the_tv(self):
        """Frames of the main screens at 1280x720, as PNGs for review (out/tour-h700/hdmi-*)."""
        self.cable(True)
        self.games_in("GBA", "Advance Wars (USA).gba", "Golden Sun.gba")
        self.games_in("SNES", "Game.sfc")
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), "power_button=ask\n")  # the dialog's frame
        out = self.hgo(self.UP_TV + "snap systems\npress A\nwait\nsnap games\npress B\npress START\nsnap settings\n"
                       "press B\ndown POWER\nsleep 1100\nup POWER\nsnap power\npress B\nquit\n")
        for name in ("systems", "games", "settings", "power"):
            data = self.tv_frame(name)
            self.assertEqual(len(data), TV_W * TV_H * 4, name)
            tv_write_png(os.path.join(TOUR, "hdmi-%s.png" % name), data)
        self.assertNotIn("hdmi_switch to=panel", out)


class TestUpdateBetaTitle(WifiBase):
    """The Update screen's title on the Beta channel as drawn: "Update · Beta" where it fits the title bar beside the
    room the status bar keeps (Bluetooth's on this chip), else "Update" (src/core/ui.c update_title). The layout
    check's notes name each size, step and language where it does not fit (ui.c update_check); here Spanish at 640x480
    in Large is one: its Beta frame is its Stable frame. At 720x480, or in English, the title says Beta."""

    def setUp(self):
        super().setUp()
        import test_menu
        self.fake = os.path.join(self.tmp, "ppupdate")
        exec_cache.install(self.fake, test_menu.FAKE_PPUPDATE)
        curl = os.path.join(self.tmp, "curl")
        exec_cache.install(curl, "#!/bin/sh\nexit 0\n")
        release = os.path.join(self.tmp, "paperplane-release")
        write(release, test_menu.RELEASE)
        self.wenv.update(PP_PPUPDATE=self.fake, PP_PAPERPLANE_RELEASE=release, PP_CURL=curl,
                         PP_LANG_DIR=test_menu.LANG_DIR, PP_CJK_FONT=test_menu.CJK_FONT, PP_FONT_DIR=test_menu.FONT_DIR)
        self.open_update = test_menu.UPDATE_OPEN
        self.state(wifi="on", link="COMPLETED", ssid_hex=b"Home".hex(), ip="192.0.2.20/24", connected="1")

    def update_frame(self, lang, size, text, channel):
        """The Update screen's raw frame (B, G, R, X) at size, in lang, text size and channel."""
        write(os.path.join(self.games, "PaperPlane", "settings.txt"),
              f"language={lang}\ntext_size={text}\nupdate_channel={channel}\n")
        r = self.wgo(self.open_update + "waitlog update_check result=\nsnap screen\nquit\n", env={"pp_screen": size})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn(f"update_screen open channel={channel}", r.stdout)
        path = os.path.join(self.frames, "screen.fb")
        data = read_bytes(path)
        os.remove(path)
        w, h = (int(v) for v in size.split("x"))
        self.assertEqual(len(data), w * h * 4)
        return data

    def test_beta_where_it_fits_update_where_not(self):
        for lang, size, text, beta_shown in (("es", "640x480", "large", False), ("es", "720x480", "large", True),
                                             ("en", "640x480", "large", True), ("es", "640x480", "normal", True)):
            with self.subTest(lang=lang, size=size, text=text):
                same = self.update_frame(lang, size, text, "beta") == self.update_frame(lang, size, text, "stable")
                self.assertEqual(same, not beta_shown)

    def test_where_the_layout_check_leaves_beta_out(self):
        """Every size, step and language of the layout check where the screen shows "Update" on the Beta channel: on
        this chip, Spanish at 640x480 and at 960x720, both in Large (steps 2 and 3), and nowhere else."""
        import test_menu
        r = subprocess.run([BIN], capture_output=True, text=True, timeout=120, stdin=subprocess.DEVNULL,
                           env=dict(os.environ, PP_LAYOUT_CHECK="1", PP_LANG_DIR=test_menu.LANG_DIR,
                                    PP_THEMES_DIR=os.path.join(ROOT, "out", "theme")))
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        notes = re.findall(r"layout_note (\S+) step (\d): Update title without Beta: \"(.*)\"", r.stdout)
        self.assertEqual(notes, [("640x480", "2", "Actualización · Beta"), ("960x720", "3", "Actualización · Beta")])


def tv_write_png(path, data):
    """A 1280x720 frame (B, G, R, X; never turned) as a PNG, through frames_to_png at that size."""
    old = frames_to_png.W, frames_to_png.H
    frames_to_png.W, frames_to_png.H = TV_W, TV_H
    try:
        frames_to_png.write_png(path, data)
    finally:
        frames_to_png.W, frames_to_png.H = old

if __name__ == "__main__":
    unittest.main(verbosity=1)
