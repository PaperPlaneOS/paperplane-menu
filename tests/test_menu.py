#!/usr/bin/env python3
"""Host tests of the menu: folder listing, long names, empty cases, launch and return.

Runs out/host/pp-menu-host with a fake display, scripted buttons and a stand-in RetroArch.
Frames go to out/test-frames as PNG, seen as the panel would show them.
Run with: python3 -I tests/test_menu.py"""
import collections
import colorsys
import concurrent.futures
import hashlib
import html
import io
import json
import os
import re
import shlex
import shutil
import socket
import signal
import struct
import subprocess
import sys
import tempfile
import time
import unittest
import zipfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
BIN = os.environ.get("PP_MENU_BIN", os.path.join(ROOT, "out", "host", "pp-menu-host"))
FRAMES = os.environ.get("PP_TEST_FRAMES", os.path.join(ROOT, "out", "test-frames"))
sys.path.insert(0, HERE)
sys.dont_write_bytecode = True
import exec_cache  # noqa: E402  stand-ins written once and linked (macOS's first-exec check)
import frames_to_png  # noqa: E402
import test_romm  # noqa: E402  the stand-in RomM server

# The tests run here, on the Mac, and again on arm64 Linux with musl (tests/run_tests_linux.sh menu: the static musl
# build, the device's media helper and converter) only where the behaviour can differ there. The host build's display
# and buttons are the same stand-ins on both; what differs is what the menu asks of the C library and the kernel.
LINUX_HELPER = "the device's media helper (its ffmpeg build, tinyalsa, Linux's thread priorities), not the host's"
LINUX_FS = "Linux's file system and musl: names by case, readdir order, sorting, statvfs, rename, fsync"
LINUX_PROC = "processes and signals: fork, exec, exit statuses, SIGTERM and SIGKILL, the menu's own SIGTERM"
LINUX_SPAWN = "helpers by musl's posix_spawn, their pipes, waitpid and their stop"
LINUX_SYNC = "syncfs (Linux only, resume.c) after a game and for the resume marker"
LINUX_CLOCK = "timed waits on CLOCK_MONOTONIC (Linux only, condclock.h): the status thread's readings"
LINUX_STACK = "a thread on musl's default stack: the theme loader's, the covers'"
LINUX_THEMEC = "the converter's musl build (PP_THEMEC_BIN), built and stopped by the menu's builder thread"
LINUX_MMAP = "glyph files mapped with mmap and madvise"
LINUX_NICE = "the launch motion's setpriority (Linux only, main.c)"


def linux(why):
    """Also run on Linux (above): a test, or every test of a class. why: the part of the platform it goes through."""
    def mark(obj):
        obj.linux_why = why
        return obj
    return mark


def load_tests(loader, tests, pattern):
    """Every test; with PP_TEST_LINUX=1 (tests/run_tests_linux.sh) only those marked @linux, and any load error."""
    if os.environ.get("PP_TEST_LINUX") != "1":
        return tests
    picked = unittest.TestSuite()

    def walk(suite):
        for t in suite:
            if isinstance(t, unittest.TestSuite):
                walk(t)
            elif (type(t).__module__ == "unittest.loader" or "linux_why" in type(t).__dict__
                  or hasattr(getattr(type(t), t._testMethodName, None), "linux_why")):
                picked.addTest(t)
    walk(tests)
    if not picked.countTestCases():
        raise RuntimeError("PP_TEST_LINUX=1: no test is marked @linux")
    return picked


def end_group(p):
    """SIGKILLs what is left of the process group of p, started with start_new_session=True."""
    try:
        os.killpg(p.pid, signal.SIGKILL)
    except (ProcessLookupError, PermissionError):
        pass


def stalled(p, word, ms):
    """Reads p's output; at the first line with word, stops p for ms (a machine too busy to run it), then on."""
    lines = []
    for ln in p.stdout:
        lines.append(ln)
        if word and word in ln:
            os.kill(p.pid, signal.SIGSTOP)
            time.sleep(ms / 1000)
            os.kill(p.pid, signal.SIGCONT)
            word = None
    return "".join(lines)


# A script's event wait that reached its time limit (src/platform/host/input_fake.c): the event never came.
GAVE_UP = re.compile(r"^script: .*(?:gave up after|not there after) .*$", re.M)


def bios_files(games):
    """What is in Bios beside the Amiga's folder, which the menu makes."""
    return [n for n in os.listdir(os.path.join(games, "Bios")) if n != "amiga"]


class MenuTimeout(subprocess.TimeoutExpired):
    """A menu run past its time limit: the message ends with the script's last line on stderr (input_fake.c's
    "script: ..."), which names the wait that had not ended, if any."""

    def __str__(self):
        err = self.stderr or ""
        if isinstance(err, bytes):
            err = err.decode(errors="replace")
        last = [ln for ln in err.splitlines() if ln.startswith("script: ")]
        return super().__str__() + (f" (last script line on stderr: {last[-1]})" if last else "")


def run_menu(argv, timeout, stall=None, **kw):
    """subprocess.run(argv, capture_output=True, text=True, timeout=timeout) in a session of its own.
    RetroArch runs in the menu's process group: after a timeout or a crash mid-game the stand-in
    RetroArch would be left running. Whatever is left of the group is killed when the run ends.
    stall (word, ms): the menu stopped for ms at its first output line with word (stalled)."""
    p = subprocess.Popen(argv, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, start_new_session=True, **kw)
    try:
        try:
            if stall:
                pool = concurrent.futures.ThreadPoolExecutor(2)
                fo, fe = pool.submit(stalled, p, *stall), pool.submit(p.stderr.read)
                pool.shutdown(wait=False)
                try:
                    p.wait(timeout=timeout)
                finally:
                    if p.returncode is None:
                        end_group(p)  # the readers end with the pipes
                    out, err = fo.result(), fe.result()
            else:
                out, err = p.communicate(timeout=timeout)
        except subprocess.TimeoutExpired:
            end_group(p)
            if not stall:
                out, err = p.communicate()
            raise MenuTimeout(argv, timeout, out, err)
    finally:
        end_group(p)
    gave_up = GAVE_UP.search(err or "")
    if gave_up:
        raise AssertionError(f"a script wait gave up ({gave_up.group(0)}):\n{out}\n--- stderr ---\n{err}")
    return subprocess.CompletedProcess(argv, p.returncode, out, err)

FAKE_RA = """#!/bin/sh
# Stand-in for RetroArch. Records its arguments and environment, then acts on $FAKE_RA_MODE.
printf '%s\\n' "$@" > "$PAPERPLANE_RUN/ra-args"
env > "$PAPERPLANE_RUN/ra-env"
echo "PP_TIMING ra_main 1000"
# 0009-alsa-stream-figures.patch's line, with FAKE_RA_AUDIO set.
[ -z "${FAKE_RA_AUDIO:-}" ] || echo "PP_AUDIO $FAKE_RA_AUDIO"
# 0014-frame-log-on-test-boots.patch's lines.
[ -z "${PP_FRAME_LOG:-}" ] || printf 'PP_TIMING ra_core_open 1100\\nPP_FRAMES part=all runs=3\\nPP_FRAMES peak_mb=90\\n'
# 0003-resume-into-game.patch's part (saved as 0008-game-switcher.patch saves). At a quit with the menu's request (its
# first line the state's path; its second line, the Saving label's, or none, appended to ra-requests): the state (FAKE_RESUME_RESULT=ok, the default),
# with FAKE_SCREEN_FILE the screen file beside it, or that result as it is (fresh, unsupported, none, failed why=x), in
# the result file and the log.
resume_quit() {
  [ -f "$PAPERPLANE_RUN/resume-request" ] || return 0
  t=$(head -n 1 "$PAPERPLANE_RUN/resume-request"); lab=$(sed -n 2p "$PAPERPLANE_RUN/resume-request")
  rm -f "$PAPERPLANE_RUN/resume-request"
  echo "request ${lab:-none}" >> "$PAPERPLANE_RUN/ra-requests"
  r=${FAKE_RESUME_RESULT:-ok}
  sc=" screen=0 screen_ms=0 screen_from=none"
  if [ -n "$FAKE_SCREEN_FILE" ] && [ "$r" = ok ]; then
    cp "$FAKE_SCREEN_FILE" "$(dirname "$t")/screen" && sc=" screen=$(wc -c < "$FAKE_SCREEN_FILE" | tr -d ' ') screen_ms=1 screen_from=core"
  fi
  if [ "$r" = ok ]; then printf 'a resume state' > "$t.tmp" && mv "$t.tmp" "$t" && r="ok bytes=$(wc -c < "$t" | tr -d ' ') raw=14 ms=1$sc"; fi
  echo "resume $r" >> "$PAPERPLANE_RUN/ra-args"
  echo "$r" > "$PAPERPLANE_RUN/resume-result"; echo "PP_RESUME save=$r"
}
# 0008-game-switcher.patch's part. At a quit with PP_SWITCHER_FRAME and no resume request: the auto state in the state
# folder (FAKE_SWITCHER_RESULT=ok, the default) and, with FAKE_SWITCHER_FRAME, that frame file at the path; or that
# result as it is (fresh and unsupported with the frame too; none, failed why=x), in the result file, the log and
# ra-switcher. The state folder as RetroArch takes it: savestate_directory from the last --appendconfig file that names
# a folder there (the menu's runtime file: States/<system>/<core>), else GAMES/States.
for a; do game=$a; done
sdir="$PAPERPLANE_GAMES/States"; prev=
for a; do
  if [ "$prev" = --appendconfig ]; then
    rest=$a
    while [ -n "$rest" ]; do
      f=${rest%%|*}; if [ "$f" = "$rest" ]; then rest=; else rest=${rest#*|}; fi
      v=$(sed -n 's/^savestate_directory = "\\(.*\\)"$/\\1/p' "$f" 2>/dev/null | tail -n 1)
      if [ -n "$v" ] && [ -d "$v" ]; then sdir=$v; fi
    done
  fi
  prev=$a
done
switcher_quit() {
  [ -n "$PP_SWITCHER_FRAME" ] || return 0
  r=${FAKE_SWITCHER_RESULT:-ok}
  sc="screen=0 screen_from=none saving=0 label_ms=-1"
  case "$r" in ok|fresh|unsupported)
    if [ -n "$FAKE_SWITCHER_FRAME" ]; then
      cp "$FAKE_SWITCHER_FRAME" "$PP_SWITCHER_FRAME" && sc="screen=$(wc -c < "$PP_SWITCHER_FRAME" | tr -d ' ') screen_from=core saving=0 label_ms=-1"
    fi ;;
  esac
  if [ "$r" = ok ]; then
    st="$sdir/$(basename "$game" | sed 's/[.][^.]*$//').state.auto"
    mkdir -p "$sdir" && printf 'a switcher state' > "$st"
    r="ok bytes=16 raw=16 ms=1 $sc state=$st"
  elif [ "$r" = fresh ] || [ "$r" = unsupported ]; then r="$r $sc"; fi
  echo "switcher $r" >> "$PAPERPLANE_RUN/ra-switcher"
  echo "$r" > "$PAPERPLANE_RUN/switcher-result"; echo "PP_SWITCHER save=$r"
}
quit_saves() { if [ -f "$PAPERPLANE_RUN/resume-request" ]; then resume_quit; else switcher_quit; fi; in_game_save; }
# RetroArch's write of the in-game save at its exit, after the state: FAKE_RA_SAVE's text into the file FAKE_RA_SAVE_TO.
in_game_save() { [ -z "$FAKE_RA_SAVE_TO" ] || printf '%s' "$FAKE_RA_SAVE" > "$FAKE_RA_SAVE_TO"; }
# Up: the game's first "ingame" line waits for this file (PP_FAKE_GAME_UP, src/platform/host/input_fake.c), the state loaded and
# the mode's TERM trap set first (the same trap as its case below). A new script's first run on macOS can take from 15 ms to over 1.5 s: a
# stop asked for before this found no trap. quit (slowterm, baseterm) is set before the trap: a stop that comes before
# the mode's loop is kept.
quit=0
case "$FAKE_RA_MODE" in
  wait) trap 'echo got-term >> "$PAPERPLANE_RUN/ra-args"; quit_saves; exit 0' TERM ;;
  ignore) trap '' TERM ;;
  slowterm) trap 'echo got-term >> "$PAPERPLANE_RUN/ra-args"; quit_saves; quit=1' TERM ;;
  baseterm) trap 'echo got-term >> "$PAPERPLANE_RUN/ra-args"; quit=1' TERM ;;
esac
# At the start, with PP_RESUME_LOAD: the state loads, or (FAKE_RESUME_LOAD=fail, or no file) RetroArch ends with 75.
if [ -n "$PP_RESUME_LOAD" ]; then
  echo "load $PP_RESUME_LOAD" >> "$PAPERPLANE_RUN/ra-args"
  if [ "${FAKE_RESUME_LOAD:-ok}" = fail ] || [ ! -f "$PP_RESUME_LOAD" ]; then echo "PP_RESUME load=failed why=read"; exit 75; fi
  echo "PP_RESUME load=ok bytes=14 frames=1 ms=1"
fi
[ -z "$PP_FAKE_GAME_UP" ] || echo up > "$PP_FAKE_GAME_UP"
echo "PP_TIMING ra_first_frame 1234"
case "$FAKE_RA_MODE" in
  crash) kill -SEGV $$ ;;
  fail) exit 1 ;;
  # RetroArch's key lines on the RG SP (its ra_log, test boots only): never the V4's.
  errlog) echo "[ERROR] stand-in error line"; echo "[KMS] stand-in driver line"; exit 0 ;;
  wait) trap 'echo got-term >> "$PAPERPLANE_RUN/ra-args"; quit_saves; exit 0' TERM; i=0; while [ $i -lt ${FAKE_RA_WAIT:-400} ]; do sleep 0.02; i=$((i+1)); done; exit 5 ;;
  ignore) trap '' TERM; while :; do sleep 0.02; done ;;
  # RetroArch's own menu: "Save Current Configuration", sent to GAMES by the patch.
  save) printf 'saved_by = "fake"\n' > "$PP_RA_CONFIG_SAVE"; echo "PP_CONFIG_SAVED $PP_RA_CONFIG_SAVE"; exit 0 ;;
  # Takes a while to close after SIGTERM, as a big save state would; counts every SIGTERM.
  slowterm) trap 'echo got-term >> "$PAPERPLANE_RUN/ra-args"; quit_saves; quit=1' TERM; i=0
    while [ $quit = 0 ] && [ $i -lt 400 ]; do sleep 0.02; i=$((i+1)); done
    i=0; while [ $i -lt 75 ]; do sleep 0.02; i=$((i+1)); done; exit 0 ;;
  # PaperPlane powering off: the whole session gets SIGTERM, the menu and RetroArch alike.
  baseterm) trap 'echo got-term >> "$PAPERPLANE_RUN/ra-args"; quit=1' TERM; sleep 0.3; kill -TERM $PPID $$
    i=0; while [ $quit = 0 ] && [ $i -lt 400 ]; do sleep 0.02; i=$((i+1)); done
    i=0; while [ $i -lt 25 ]; do sleep 0.02; i=$((i+1)); done; exit 0 ;;
  # FAKE_RA_SLEEP: seconds it runs (0.05 by default); with FAKE_RA_UNTIL, that long after the menu's frame of that name.
  *) i=0; while [ -n "${FAKE_RA_UNTIL:-}" ] && [ ! -e "$PP_FRAMES/$FAKE_RA_UNTIL.fb" ] && [ $i -lt 1500 ]; do
       sleep 0.02; i=$((i+1)); done
     sleep "${FAKE_RA_SLEEP:-0.05}"; switcher_quit; in_game_save; exit 0 ;;
esac
"""


sys.path.insert(0, os.path.join(ROOT, "scripts"))
from systems_list import chip_cores, chip_systems, folder_of  # noqa: E402  the rk3326's list of systems (src/core/systems.h)

CORES = chip_cores("rk3326")  # stand-in core files, one per core of the chip's systems
GBA_STATES = "States", "gba", "mGBA"  # of the emulator GBA games start in without a setting
# One folder per system of the chip's list, in its order, with an extension each accepts (src/core/systems.c).
EXT = {"GBA": "gba", "GBC": "gbc", "GB": "gb", "SGB": "gb", "NES": "nes", "SNES": "sfc", "N64": "z64", "MD": "md",
       "SMS": "sms", "GG": "gg", "SG1000": "sg", "SEGACD": "cue", "32X": "32x", "DC": "chd", "PS": "chd", "PSP": "iso",
       "PCE": "pce", "AMIGA": "adf", "NDS": "nds", "ARCADE": "zip", "NEOGEO": "zip", "NGP": "ngp", "NGPC": "ngc", "WSC": "wsc", "WS": "ws", "SUPA": "sv",
       "A2600": "a26", "LYNX": "lnx", "PKM": "min", "PICO8": "p8"}
# The game systems of the chip's list. Ports (last on it since Linux 7.2) shows only with a script in Roms/ports, which
# these cards do not have: tests/test_rk3326_ports.py and test_ports.py have Ports.
SYSTEMS = {s: EXT[s] for s in chip_systems("rk3326") if s != "PORTS"}


def battery_files(sysfs, pct, status, ac=0, mv=3987000):
    """Stand-in /sys/class/power_supply, as Linux 7.2's rk817 driver gives it on this device: no AC
    supply, so ac is the charger's online (rk817-charger, type USB). [(path, text)]."""
    return [(os.path.join(sysfs, "class", "power_supply", rel), f"{value}\n")
            for rel, value in (("battery/capacity", pct), ("battery/status", status), ("battery/voltage_avg", mv),
                               ("rk817-charger/online", ac))]


def battery(sysfs, pct, status, ac=0, mv=3987000):
    for path, text in battery_files(sysfs, pct, status, ac, mv):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w") as fh:
            fh.write(text)


def change(path, files):
    """A script line, "run PATH" (src/platform/host/input_fake.c): at that point of the script the stand-in files
    [(path, text)] get their texts, each whole by rename. PATH: the program that writes them, made here. The change
    then comes after what the script waited for, never at a fixed time a busy host can pass first."""
    lines = ["#!/bin/sh", "set -e"]
    for p, text in files:
        lines.append(f"mkdir -p {shlex.quote(os.path.dirname(p))}")
        lines.append(f"printf '%s' {shlex.quote(text)} >{shlex.quote(p + '.new')} && mv -f {shlex.quote(p + '.new')} "
                     f"{shlex.quote(p)}")
    exec_cache.install(path, "\n".join(lines) + "\n")
    return f"run {path}\n"


class Menu:
    def __init__(self, games, run, frames, cores, sysfs):
        self.games, self.run, self.frames, self.cores, self.sysfs = games, run, frames, cores, sysfs

    def go(self, script, env=None, timeout=30, stall=None):
        path = os.path.join(self.run, "script.txt")
        with open(path, "w") as fh:
            fh.write(script)
        up = os.path.join(self.run, "ra-up")
        if os.path.exists(up):
            os.remove(up)  # FAKE_RA's, of an earlier run
        e = dict(os.environ)
        e.update(PAPERPLANE_GAMES=self.games, PAPERPLANE_RUN=self.run, PAPERPLANE_REQUEST=os.path.join(self.run, "request"),
                 PP_SCRIPT=path, PP_FRAMES=self.frames, PP_RETROARCH=os.path.join(self.run, "fake-ra"),
                 PP_RETROARCH_CFG="/cfg/retroarch.cfg", PP_CORES=self.cores, PP_SYSFS=self.sysfs,
                 PP_DEVICE_TREE=os.path.join(self.run, "no-device-tree"),
                 ASAN_OPTIONS="detect_leaks=0:abort_on_error=0", MALLOC_ARENA_MAX="1",
                 PP_FAKE_TIME="1794571200",  # 2026-11-13 12:00 UTC: frames do not change with the minute
                 LD_LIBRARY_PATH="/usr/lib/aarch64-linux-gnu")
        try:
            with open(os.path.join(self.run, "fake-ra")) as fh:
                if fh.read() == FAKE_RA:  # FAKE_RA writes it; a test's own stand-in may not
                    e["PP_FAKE_GAME_UP"] = up
        except OSError:
            pass
        e.update(env or {})
        return run_menu([BIN], timeout, stall=stall, env=e, cwd=self.run)


def touch(path, data=b""):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as fh:
        fh.write(data)


class Base(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="pp-menu-test-")
        self.games = os.path.join(self.tmp, "games")
        self.run_dir = os.path.join(self.tmp, "run")
        self.frames = os.path.join(self.tmp, "frames")
        self.cores = os.path.join(self.tmp, "cores")
        self.sysfs = os.path.join(self.tmp, "sys")
        for d in (self.games, self.run_dir, self.frames, FRAMES, self.cores):
            os.makedirs(d, exist_ok=True)
        for c in CORES:
            open(os.path.join(self.cores, c), "w").close()
        battery(self.sysfs, 87, "Discharging")
        exec_cache.install(os.path.join(self.run_dir, "fake-ra"), FAKE_RA)
        self.menu = Menu(self.games, self.run_dir, self.frames, self.cores, self.sysfs)

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def keep(self, name, png):
        """Saves a frame to out/test-frames, as the panel shows it."""
        fb = os.path.join(self.frames, name + ".fb")
        frames_to_png.write_png(os.path.join(FRAMES, png + ".png"), frames_to_png.to_panel(frames_to_png.load(fb)))

    def pixels(self, name):
        return frames_to_png.to_panel(frames_to_png.load(os.path.join(self.frames, name + ".fb")))


def row_has_text(panel, y0, y1, bg):
    """Any pixel in these panel rows differing from the background colour."""
    for y in range(y0, y1):
        row = panel[y * 720 * 4:(y + 1) * 720 * 4]
        if any(row[i:i + 3] != bg for i in range(0, 720 * 4, 4 * 7)):
            return True
    return False


class TestListing(Base):
    def test_first_frame_before_card(self):
        """The first frame appears even when the card cannot be read."""
        r = self.menu.go("snap afterfail\nquit\n", env={"PP_FAKE_MOUNT_FAIL": "1"})
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn(" first_frame ", r.stdout)
        self.keep("first", "01-first-frame")
        self.keep("afterfail", "02-mount-failed")
        order = [line.split()[1] for line in r.stdout.splitlines()]
        self.assertLess(order.index("first_frame"), order.index("games_mount_failed"))

    def test_rotation(self):
        """The title is at the top of the panel, so at the bottom of memory."""
        self.menu.go("waitall\nsnap a\nquit\n")  # after the settings: the start before them is black
        panel = self.pixels("a")
        title_bar = panel[10 * 720 * 4 + 3 * 4:10 * 720 * 4 + 3 * 4 + 3]
        foot_bar = panel[530 * 720 * 4 + 3 * 4:530 * 720 * 4 + 3 * 4 + 3]
        self.assertEqual(title_bar, bytes((0x2C, 0x23, 0x1C)))  # B, G, R of COL_BAR
        self.assertEqual(foot_bar, bytes((0x2C, 0x23, 0x1C)))
        # Title text starts near the left of the panel, not the right.
        def text_at(x0, x1, y0=8, y1=40):
            for y in range(y0, y1):
                for x in range(x0, x1):
                    if panel[(y * 720 + x) * 4 + 1] > 0x80:
                        return True
            return False
        self.assertTrue(text_at(16, 200))
        self.assertFalse(text_at(300, 540))  # the clock and battery are further right

    @linux(LINUX_FS)
    def test_no_games(self):
        r = self.menu.go("wait\nsnap nogames\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("systems_ready count=0", r.stdout)
        self.keep("nogames", "03-no-games")

    @linux(LINUX_FS)
    def test_empty_system_folder_is_hidden(self):
        os.makedirs(os.path.join(self.games, "Roms", "gba"))
        touch(os.path.join(self.games, "Roms", "gb", "readme.txt"))
        touch(os.path.join(self.games, "Roms", "nes", "._ghost.nes"))
        touch(os.path.join(self.games, "Roms", "gbc", "Real Game.gbc"))
        r = self.menu.go("wait\nsnap sys\nquit\n")
        self.assertIn("systems_ready count=1", r.stdout)

    @linux(LINUX_FS)
    def test_empty_subfolder_and_filter(self):
        touch(os.path.join(self.games, "Roms", "gba", "Game.gba"))
        touch(os.path.join(self.games, "Roms", "gba", "Game.srm"))
        touch(os.path.join(self.games, "Roms", "gba", "._Game.gba"))
        os.makedirs(os.path.join(self.games, "Roms", "gba", "Empty Folder"))
        r = self.menu.go("wait\nwaitall\npress A\nwait\nsnap list\npress A\nwait\nsnap empty\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertRegex(r.stdout, r"folder_read items=2 ")  # the folder and Game.gba
        self.keep("list", "04-folder-first")
        self.keep("empty", "05-empty-folder")

    @linux(LINUX_FS)
    def test_long_names(self):
        d = os.path.join(self.games, "Roms", "gba")
        touch(os.path.join(d, "A" * 180 + ".gba"))
        touch(os.path.join(d, "Legend of Zelda, The - The Minish Cap (USA, Europe) (Virtual Console) [Rev 1] (Unl) (Beta 3) Translated.gba"))
        touch(os.path.join(d, "Pokémon – Café ポケモン café.gba"))
        touch(os.path.join(d, "short.gba"))
        r = self.menu.go("wait\nwaitall\npress A\nwait\nsnap long1\npress DOWN\nsnap long2\npress DOWN\nsnap long3\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.keep("long1", "06-long-name-cut")
        self.keep("long2", "07-long-name-2")
        self.keep("long3", "08-utf8")

    @linux(LINUX_FS)
    def test_thousands_of_files(self):
        d = os.path.join(self.games, "Roms", "gba")
        os.makedirs(d)
        for i in range(5000):
            open(os.path.join(d, f"Game {i:05d} of a big collection (USA).gba"), "w").close()
        touch(os.path.join(self.games, "Roms", "nes", "One.nes"))
        script = ["waitall", "press A", "wait", "snap big-top"]
        script += ["press R1"] * 200 + ["press DOWN"] * 50 + ["snap big-mid", "press R2", "snap big-letter", "press UP", "press UP"]
        script += ["snap big-left", "press B", "snap big-back", "press A", "snap big-again", "quit"]
        r = self.menu.go("\n".join(script) + "\n", timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertRegex(r.stdout, r"folder_read items=5000 ms=\d+ ")
        self.keep("big-top", "09-5000-top")
        self.keep("big-mid", "10-5000-scrolled")
        # Coming back to the same folder keeps the same place.
        self.assertEqual(self.pixels("big-left"), self.pixels("big-again"))
        self.keep("big-again", "11-5000-reentered")

    @linux(LINUX_FS)
    def test_natural_sort_and_folders_first(self):
        d = os.path.join(self.games, "Roms", "gba")
        for n in ("Game 10.gba", "Game 2.gba", "game 1.gba", "Zed.gba"):
            touch(os.path.join(d, n))
        os.makedirs(os.path.join(d, "Zzz Folder"))
        r = self.menu.go("waitall\npress A\nwait\nsnap sorted\nquit\n")
        self.assertEqual(r.returncode, 0)
        self.keep("sorted", "12-sorted")

    def test_hold_repeats_and_does_not_wrap(self):
        d = os.path.join(self.games, "Roms", "gba")
        for i in range(8):
            touch(os.path.join(d, f"Game {i}.gba"))
        r = self.menu.go("waitall\npress A\nwait\ndown DOWN\nsleep 900\nup DOWN\nsnap held\nquit\n")
        self.assertEqual(r.returncode, 0)
        self.keep("held", "13-held-down-stops-at-end")


class TestLaunch(Base):
    def setUp(self):
        super().setUp()
        d = os.path.join(self.games, "Roms", "gba")
        for n in ("Advance Wars (USA).gba", "Zelda.gba", "Metroid.gba"):
            touch(os.path.join(d, n))

    def events(self, stdout):
        return [line.split()[1] for line in stdout.splitlines() if len(line.split()) > 1]

    @linux(LINUX_PROC)
    def test_launch_and_return_same_place(self):
        script = "waitall\npress A\nwait\npress DOWN\nsnap before\npress A\nsnap after\nquit\n"
        r = self.menu.go(script)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        ev = self.events(r.stdout)
        for name in ("first_frame", "input_ready", "game_launch", "game_exit", "ra_main", "ra_first_frame", "menu_back"):
            self.assertIn(name, ev, r.stdout)
        self.assertLess(ev.index("game_launch"), ev.index("game_exit"))
        self.assertLess(ev.index("game_exit"), ev.index("menu_back"))
        with open(os.path.join(self.run_dir, "ra-args")) as fh:
            args = fh.read().split("\n")
        self.assertEqual(args[:3], ["--verbose", "--config", "/cfg/retroarch.cfg"])
        self.assertIn(os.path.join(self.cores, "mgba_libretro.so"), args)
        self.assertIn(os.path.join(self.games, "Roms", "gba", "Metroid.gba"), args)
        with open(os.path.join(self.run_dir, "ra-env")) as fh:
            env = fh.read()
        self.assertIn("MALLOC_ARENA_MAX=1", env)
        # No Bluetooth on this device: RetroArch's players and its menu as upstream (no shared player 1, bt.h).
        self.assertNotIn("PP_RA_PORT_MAP", env)
        with open(os.path.join(self.run_dir, "retroarch-runtime.cfg")) as fh:
            self.assertNotIn("all_users_control_menu", fh.read())
        # Same place: pixel for pixel, the same screen.
        self.assertEqual(self.pixels("before"), self.pixels("after"))
        self.keep("before", "20-before-game")
        self.keep("fade", "21-fade")
        self.keep("after", "22-back-from-game")
        # On the card, for the Mac.
        logs = os.path.join(self.games, "PaperPlane", "logs")
        names = os.listdir(logs)
        self.assertIn("boot-00001.txt", names)
        self.assertIn("retroarch-last.txt", names)
        with open(os.path.join(logs, "boot-00001.txt")) as fh:
            text = fh.read()
        self.assertIn(" menu_back ", text)
        self.assertIn("ra_first_frame", text)

    @linux(LINUX_SYNC)
    def test_games_synced_once_after_each_game_with_the_menu_back(self):
        """One sync of GAMES (worker games_sync) per game, after the menu is drawn again and after the worker's other
        steps of the game's end (the log's flush). Its log line is a test boot's only."""
        script = "waitall\npress A\nwait\npress A\nwaitlog menu_back\nwait\npress A\nwaitlog menu_back\nwaitlog games_sync\nquit\n"
        r = self.menu.go(script, env={"pp_testlog": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        ev = self.events(r.stdout)
        self.assertEqual(ev.count("game_exit"), 2)
        self.assertEqual(ev.count("games_sync"), 2, r.stdout)
        exits = [i for i, e in enumerate(ev) if e == "menu_back"]
        syncs = [i for i, e in enumerate(ev) if e == "games_sync"]
        self.assertLess(exits[0], syncs[0])
        self.assertLess(exits[1], syncs[1])
        self.assertRegex(r.stdout, r"(?m) games_sync ms=\d+$")
        r = self.menu.go("waitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotIn("games_sync", r.stdout, "the line is a test boot's only")

    @linux(LINUX_FS)
    def test_the_kernel_file_per_boot_only_on_a_test_boot_and_masked(self):
        kmsg = os.path.join(self.tmp, "kmsg.txt")
        with open(kmsg, "w") as fh:
            fh.write("6,0,5000000,-;usb 1-1: RTL8188FU MAC: 0a:1b:2c:3d:4e:5f\n"
                     " SUBSYSTEM=usb\n"
                     "6,1,7000000,-;nintendo 0005:057E:2009.0001: controller MAC = 10:22:33:44:55:66\n")
        path = os.path.join(self.games, "PaperPlane", "logs", "kernel-00001.txt")
        more = ("run printf '6,2,12500000,-;wlan0: authenticate with 02:00:00:aa:bb:01\\nEPIPE\\n"
                "6,9,19000000,-;lease of 192.0.2.20 from fe80::1\\n' >>" + kmsg + "\n")
        script = ("waitall\nwaitlog kernel_file why=start\n" + more
                  + "press A\nwait\npress A\nwaitlog kernel_file why=game\nquit\n")
        r = self.menu.go(script.replace("waitlog kernel_file why=start\n", "").replace(
            "waitlog kernel_file why=game\n", "waitlog menu_back\nsleep 300\n"), env={"PP_FAKE_KMSG": kmsg})
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertFalse(os.path.exists(path), "a plain boot writes none")
        self.assertNotIn(" kernel_file ", r.stdout)
        with open(kmsg, "w") as fh:
            fh.write("6,0,5000000,-;usb 1-1: RTL8188FU MAC: 0a:1b:2c:3d:4e:5f\n"
                     " SUBSYSTEM=usb\n"
                     "6,1,7000000,-;nintendo 0005:057E:2009.0001: controller MAC = 10:22:33:44:55:66\n")
        r = self.menu.go(script, env={"PP_FAKE_KMSG": kmsg, "pp_testlog": "1"})
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertRegex(r.stdout, r" kernel_file why=start bytes=\d+ lost=0 ms=\d+\n")
        self.assertRegex(r.stdout, r" kernel_file why=game bytes=\d+ lost=1 ms=\d+\n")
        lines = ("<6>[    5.000000] usb 1-1: RTL8188FU MAC: <mac>\n"
                 "<6>[    7.000000] nintendo 0005:057E:2009.0001: controller MAC = <mac>\n"
                 "<6>[   12.500000] wlan0: authenticate with <mac>\n"
                 "[kernel: lines lost]\n"
                 "<6>[   19.000000] lease of <ip> from <ip>\n")
        with open(path) as fh:
            self.assertEqual(fh.read(), lines)
        # The menu again in the same boot: what it reads again is not written twice.
        r = self.menu.go("waitall\nwaitlog kernel_file why=start\nquit\n",
                         env={"PP_FAKE_KMSG": kmsg, "pp_testlog": "1"})
        self.assertEqual(r.returncode, 0, r.stderr)
        with open(path) as fh:
            self.assertEqual(fh.read(), lines + "[kernel: lines lost]\n")

    @linux(LINUX_PROC)
    def test_ten_launches_in_a_row(self):
        script = "waitall\npress A\nwait\n" + "press A\npress DOWN\n" * 10 + "snap end\nquit\n"
        r = self.menu.go(script, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.events(r.stdout).count("game_exit"), 10)
        self.assertEqual(self.events(r.stdout).count("menu_back"), 10)

    @linux(LINUX_PROC)
    def test_crash_shows_message_and_keeps_running(self):
        script = "waitall\npress A\nwait\npress A\nsnap crashed\npress DOWN\nsnap cleared\nquit\n"
        r = self.menu.go(script, env={"FAKE_RA_MODE": "crash"})
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("game_exit rc=139", r.stdout)
        self.keep("crashed", "23-game-crashed")
        self.assertNotEqual(self.pixels("crashed"), self.pixels("cleared"))
        logs = os.path.join(self.games, "PaperPlane", "logs")
        self.assertIn("retroarch-crash-0.txt", os.listdir(logs))

    @linux(LINUX_PROC)
    def test_missing_runner(self):
        script = "waitall\npress A\nwait\npress A\nsnap failed\nquit\n"
        r = self.menu.go(script, env={"PP_RETROARCH": "/nonexistent/retroarch"})
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("game_exit rc=127", r.stdout)

    def test_power_hold_stops_a_game_that_runs(self):
        script = "waitall\npress A\nwait\npress A\ningame down POWER\nsnap after\nquit\n"
        r = self.menu.go(script, env={"FAKE_RA_MODE": "wait"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("Power held", r.stdout)
        self.assertIn("game_exit rc=0", r.stdout)

    def test_volume_during_game(self):
        script = "waitall\npress A\nwait\npress A\ningame down VOLUP\ningame up VOLUP\nsnap after\nquit\n"
        r = self.menu.go(script, env={"FAKE_RA_MODE": ""})
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("host volume level=15 raw=215", r.stdout)


class TestKeys(Base):
    def test_volume_mapping_and_saved(self):
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        os.makedirs(os.path.join(self.games, "PaperPlane"))
        touch(os.path.join(self.games, "PaperPlane", "settings.txt"), b"volume=1\nbrightness=3\n")
        r = self.menu.go("wait\npress VOLDOWN\nsnap v\npress VOLDOWN\nwaitlog settings_saved\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("host volume level=1 raw=103", r.stdout)  # applied at start
        self.assertIn("host volume level=0 raw=0", r.stdout)
        # One save, SETTINGS_DEBOUNCE_MS (1500 ms, src/core/main.c) after the last change, before the exit's own.
        saved = ms_lines(r.stdout, " settings_saved ")
        self.assertEqual(len(saved), 1, r.stdout)
        self.assertGreaterEqual(saved[0] - ms_lines(r.stdout, "host volume level=0 raw=0")[-1], 1500)
        self.assertLess(r.stdout.index(" settings_saved "), r.stdout.index(" menu_exit "))  # by order: one ms can hold both
        self.keep("v", "30-volume-osd")
        with open(os.path.join(self.games, "PaperPlane", "settings.txt")) as fh:
            self.assertEqual(fh.read(), "volume=0\nbrightness=3\nscreen_off_s=300\nsleep_after_s=60\nsleep_poweroff_s=900\n"
                                        "power_button=off\nclock=24\ntime_zone=Etc/UTC\ngame_video=on\ngame_video_audio=on\ntheme=hangar-list\nbackground=theme\naccent=theme\n"
                                        "font=theme\ntext_size=normal\nresume_game=on\ngame_switcher=on\nbutton_sounds=on\nlanguage=en\nscreensaver_s=120\nscreensaver_sound=0\nbt_volume=10\nupdate_channel=stable\nfocus=off\nmenu_controls=on\ntap_to_power=on\n")

    def test_brightness_never_zero(self):
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        script = "wait\ndown F\n" + "press VOLDOWN\n" * 15 + "up F\nsnap b\nquit\n"
        r = self.menu.go(script)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("host brightness 1", r.stdout)
        self.assertNotIn("host brightness 0", r.stdout)

    def test_bad_settings_file(self):
        os.makedirs(os.path.join(self.games, "PaperPlane"))
        touch(os.path.join(self.games, "PaperPlane", "settings.txt"), b"\xff\x00garbage\nvolume=999\nbrightness=-4\n")
        r = self.menu.go("wait\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("host volume level=14", r.stdout)

    def test_poweroff_and_text_menu_requests(self):
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        # A hold of 1 s is the power action; a tap sleeps.
        settings_file(self.games, "power_button=ask\n")
        r = self.menu.go("wait\ndown POWER\nsleep 1100\nup POWER\nsnap ask\npress B\nsnap cancelled\n"
                         "down POWER\nsleep 1100\nup POWER\npress A\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.keep("ask", "31-power-off")
        with open(os.path.join(self.run_dir, "request")) as fh:
            self.assertEqual(fh.read().strip(), "poweroff")
        os.unlink(os.path.join(self.run_dir, "request"))
        # F+Start asks for the text menu on a device whose facts have it (PP_CAP_TEXT_MENU 1; off on every device,
        # TestDeviceFacts).
        facts = os.path.join(self.tmp, "paperplane-device")
        with open(facts, "w") as fh:
            fh.write("PP_CAP_TEXT_MENU='1'\n")
        r = self.menu.go("wait\ndown F\npress START\n", env={"PP_DEVICE_FACTS": facts})
        with open(os.path.join(self.run_dir, "request")) as fh:
            self.assertEqual(fh.read().strip(), "menu")

    def test_display_failure_uses_the_base_fallback(self):
        r = self.menu.go("quit\n", env={"PP_FAKE_DISPLAY_FAIL": "1"})
        self.assertEqual(r.returncode, 78, r.stdout)
        self.assertIn("host cannot_start", r.stdout)


def settings_file(games, text):
    os.makedirs(os.path.join(games, "PaperPlane"), exist_ok=True)
    with open(os.path.join(games, "PaperPlane", "settings.txt"), "w") as fh:
        fh.write(text)


class TestSystemsSettingsAndPower(Base):
    """Battery, all systems, Settings, idle."""

    def events(self, stdout):
        return [line.split()[1] for line in stdout.splitlines() if len(line.split()) > 1]

    def test_new_work_is_after_the_first_frame(self):
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        r = self.menu.go("wait\nwaitlog battery_first\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        ev = self.events(r.stdout)
        first = ev.index("first_frame")
        for name in ("battery_first", "settings_loaded", "systems_ready", "panel_dt_refresh", "menu_version",
                     "threads_started"):
            self.assertGreater(ev.index(name), first, name)
        self.assertIn("battery_first pct=87 status=discharging ac=-1 usb=0 mv=3987", r.stdout)

    def test_worker_order_at_the_start(self):
        """The systems are found before the governors and the audio path are set up, and the volume
        is set after the audio path, which resets it."""
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        r = self.menu.go("waitall\nwaitlog host volume level=\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        ev = self.events(r.stdout)
        order = [ev.index(name) for name in ("first_frame", "worker_start", "games_mounted", "settings_loaded",
                                             "systems_ready", "hardware_setup")]
        self.assertEqual(order, sorted(order), ev)
        self.assertEqual(ev.count("hardware_setup"), 1)
        out = r.stdout
        self.assertLess(out.index("systems_ready"), out.index("host performance_on"))
        self.assertLess(out.index("host performance_on"), out.index("host audio_setup"))
        self.assertLess(out.index("host audio_setup"), out.index("host volume level="))

    @linux(LINUX_FS)
    def test_every_system_listed_and_folders_made(self):
        for folder, ext in SYSTEMS.items():
            touch(os.path.join(self.games, "Roms", folder_of(folder), f"Test {folder}.{ext}"))
        os.makedirs(os.path.join(self.games, "Roms", "ports"))  # the chip's folder too; no script: not listed
        touch(os.path.join(self.games, "Roms", "psx", "Disc.bin"))  # a .cue's track: not listed
        script = ("waitall\nsnap all-top\n" + "press DOWN\n" * (len(SYSTEMS) + 1) +
                  "snap all-bottom\npress A\nsnap settings-from-list\nquit\n")
        r = self.menu.go(script)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn(f"systems_ready count={len(SYSTEMS)}", r.stdout)
        self.assertNotIn("folders_created", r.stdout)
        self.assertRegex(r.stdout, r"folder_read items=1 ms=\d+ path=\S+/Roms/psx\n")
        self.keep("all-top", "50-all-systems-top")
        self.keep("all-bottom", "51-all-systems-settings-row")
        self.keep("settings-from-list", "52-settings")
        # An empty card gets every folder, once.
        shutil.rmtree(os.path.join(self.games, "Roms"))
        r = self.menu.go("wait\nwaitlog folders_created\nquit\n")
        self.assertIn(f"folders_created count={len(chip_systems('rk3326'))}", r.stdout)  # Ports' folder too
        self.assertEqual(sorted(os.listdir(os.path.join(self.games, "Roms"))), sorted(map(folder_of, chip_systems("rk3326"))))
        r = self.menu.go("wait\nwaitlog hardware_setup\nquit\n")  # logged after folders_created would be (worker.c)
        self.assertNotIn("folders_created", r.stdout)

    @linux(LINUX_FS)
    def test_settings_page_changes_and_saves(self):
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        script = ("wait\npress START\nsnap s0\n"
                  "press LEFT\n"                    # volume 13
                  "press DOWN\npress RIGHT\n"       # brightness 8
                  "press DOWN\npress A\n"           # Time & language
                  "press RIGHT\n"                   # clock 12-hour
                  "press DOWN\n" + "press RIGHT\n" * 21 +  # time zone: UTC, then 21 east, India
                  "press B\n"
                  "press DOWN\npress A\n"           # Power management
                  "press LEFT\n"                    # screen off delay 2 m
                  "press DOWN\npress LEFT\n"        # sleep delay: immediately
                  "press DOWN\n" + "press RIGHT\n" * 9 +  # power off delay: 15 m ... 8 h, then it stops
                  "press DOWN\npress RIGHT\n"       # power button: ask first
                  "press B\n"
                  "press DOWN\n"                    # button sounds: left On
                  "press DOWN\npress LEFT\n"        # screensaver delay 1 m
                  "press DOWN\npress RIGHT\n"       # screensaver sound 1
                  "snap s1\npress B\nsnap s2\nwaitlog settings_saved\nquit\n")
        r = self.menu.go(script)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("host volume level=13", r.stdout)
        self.assertIn("host brightness 8", r.stdout)
        with open(os.path.join(self.games, "PaperPlane", "settings.txt")) as fh:
            self.assertEqual(fh.read(), "volume=13\nbrightness=8\nscreen_off_s=120\nsleep_after_s=0\n"
                                        "sleep_poweroff_s=28800\npower_button=ask\nclock=12\ntime_zone=Asia/Kolkata\ngame_video=on\ngame_video_audio=on\ntheme=hangar-list\nbackground=theme\naccent=theme\n"
                                        "font=theme\ntext_size=normal\nresume_game=on\ngame_switcher=on\nbutton_sounds=on\nlanguage=en\nscreensaver_s=60\nscreensaver_sound=1\nbt_volume=10\nupdate_channel=stable\nfocus=off\nmenu_controls=on\ntap_to_power=on\n")
        self.keep("s0", "53-settings-defaults")
        self.keep("s1", "54-settings-changed")
        self.assertNotEqual(self.pixels("s0"), self.pixels("s1"))
        # Settings come back on the next start.
        r = self.menu.go("wait\npress START\nsnap s3\nquit\n")
        self.assertIn("settings_loaded ms=", r.stdout)
        self.assertIn("screen_off_s=120 sleep_after_s=0 sleep_poweroff_s=28800 power_button=ask", r.stdout)

    def test_a_cut_value_scrolls_on_its_row(self):
        """Large text on the V4: Time zone's value (UTC+5:30 India, Sri Lanka) is longer than its column. Selected, it
        scrolls as a cut game name does (draw.h pp_marquee_*: PP_FAKE_MARQUEE_MS a time on it), between the arrows,
        which stay put; not selected, it stays cut with "..."; a value that fits (Clock's) never moves."""
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        settings_file(self.games, "text_size=large\ntime_zone=Asia/Kolkata\n")
        to_zone = "wait\npress START\n" + to_setting(rows_with(V4_SETTINGS), "time-zone")
        for ms in ("0", "3000"):
            r = self.menu.go(to_zone + f"snap zone-{ms}\npress UP\nsnap clock-{ms}\nquit\n", env={"PP_FAKE_MARQUEE_MS": ms})
            self.assertEqual(r.returncode, 0, r.stderr)
        accent = bytes((0x3D, 0x80, 0x15))  # Green, B G R
        a, b = self.pixels("zone-0"), self.pixels("zone-3000")
        band = [y for y in range(480) if a[(y * 720 + 4) * 4:(y * 720 + 4) * 4 + 3] == accent]
        self.assertTrue(band)
        def ink(p, y):  # the x of each pixel off the highlight in row y, right of the label
            return [x for x in range(300, 720) if p[(y * 720 + x) * 4:(y * 720 + x) * 4 + 3] != accent]
        xs = [x for y in band for x in ink(a, y)]
        left, right = min(xs), max(xs)
        def cell(p, x0, x1):
            return [p[(y * 720 + x0) * 4:(y * 720 + x1 + 1) * 4] for y in band]
        self.assertNotEqual(a, b)  # it moved
        self.assertEqual(cell(a, left, left + 15), cell(b, left, left + 15))  # "<" where it was
        self.assertEqual(cell(a, right - 15, right), cell(b, right - 15, right))  # ">" too
        changed = [x for y in band for x in range(720)
                   if a[(y * 720 + x) * 4:(y * 720 + x) * 4 + 3] != b[(y * 720 + x) * 4:(y * 720 + x) * 4 + 3]]
        self.assertTrue(left + 16 <= min(changed) and max(changed) <= right - 16, (left, right, min(changed), max(changed)))
        # Clock selected (it fits) and Time zone below it, not selected: as at the start.
        self.assertEqual(self.pixels("clock-0"), self.pixels("clock-3000"))
        self.keep("zone-0", "58-settings-value-cut")
        self.keep("zone-3000", "59-settings-value-scrolled")

    def test_power_button_at_once(self):
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        settings_file(self.games, "power_button=off\n")
        r = self.menu.go("wait\nwaitlog hardware_setup\ndown POWER\nsleep 1100\nup POWER\nsleep 2000\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("power_off reason=button", r.stdout)
        self.assertNotIn("sleep_enter", r.stdout)
        with open(os.path.join(self.run_dir, "request")) as fh:
            self.assertEqual(fh.read().strip(), "poweroff")

    def test_battery_states_on_screen(self):
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        for name, args in (("60-battery-87", (87, "Discharging")), ("61-battery-charging", (42, "Charging", 1)),
                           ("62-battery-low", (9, "Discharging")), ("63-battery-full", (100, "Full", 1))):
            battery(self.sysfs, *args)
            settings_file(self.games, "clock=off\n")
            r = self.menu.go("wait\nwaitbattery\nsnap b\npress START\nsnap s\nquit\n")
            self.assertEqual(r.returncode, 0, r.stderr)
            self.keep("b", name)
            self.keep("s", name + "-settings")
        self.assertIn("battery_first pct=100 status=full ac=-1 usb=1", r.stdout)  # 7.2: the charger is rk817-charger (USB)

    @linux(LINUX_CLOCK)
    def test_battery_updates_while_running(self):
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        settings_file(self.games, "clock=off\n")
        flag = os.path.join(self.run_dir, "plugged")
        # The status thread reads every 5 s. Plug in after the first reading.
        plug = change(os.path.join(self.tmp, "plug"), battery_files(self.sysfs, 88, "Charging", 1))
        script = "wait\nwaitbattery\nsnap before\n" + plug + "waitlog battery pct=88\nwaitbattery\nsnap after\nquit\n"
        r = self.menu.go(script, timeout=40)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("battery pct=88 status=charging ac=-1 usb=1", r.stdout)
        self.assertNotEqual(self.pixels("before"), self.pixels("after"))
        self.keep("after", "64-battery-plugged-in-live")
        self.assertFalse(os.path.exists(flag))

    def test_screen_off_then_any_key_wakes_and_does_nothing_else(self):
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        settings_file(self.games, "screen_off_s=15\nsleep_after_s=900\n")
        # 10 ms a second: off after 150 ms.
        r = self.menu.go("wait\nsnap on\nwaitlog screen_off after_s=15\npress A\nsnap woke\nwaitlog screen_on reason=key\n"
                         "press A\nsnap opened\nquit\n",
                         env={"PP_IDLE_MS_PER_S": "10"})
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout
        self.assertIn("screen_off after_s=15", out)
        self.assertIn("host backlight off", out)
        self.assertIn("screen_on reason=key", out)
        self.assertLess(out.index("host backlight off"), out.index("host backlight on"))
        self.assertEqual(self.pixels("on"), self.pixels("woke"))  # the waking A opened nothing
        self.assertNotEqual(self.pixels("woke"), self.pixels("opened"))
        self.assertNotIn("power_off", out)
        self.assertNotIn("host sleep", out)  # Sleep delay: 15 m, past the test

    def test_power_tap_sleeps_by_default_and_hold_asks(self):
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        # Sleep on by default, Power off delay set to 4 h here. A tap: sleep, then everything
        # restored and the waking key dropped.
        settings_file(self.games, "sleep_poweroff_s=14400\npower_button=ask\n")
        r = self.menu.go("wait\nsnap before\npress POWER\nwaitlog sleep_wake\nsnap after\n"
                         "sleep 800\n"  # within 700 ms of a wake, Power is dropped as the waking press
                         "down POWER\nsleep 1300\nup POWER\nsnap held\npress B\nquit\n",
                         env={"PP_FAKE_SLEEP": "1", "PP_FAKE_RTC": "1794096000"})
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout
        self.assertRegex(out, r"sleep_enter reason=button poweroff_after_s=14400 alarm_rtc=\d+ rtc=\d+")
        enter = re.search(r"alarm_rtc=(\d+) rtc=(\d+)", out)
        self.assertEqual(int(enter.group(1)) - int(enter.group(2)), 14400)
        self.assertIn(f"host wakealarm {enter.group(1)}", out)
        self.assertIn("host sleep", out)
        woke = out[out.index("host sleep"):]
        # PaperPlane's Wi-Fi hook: off before the suspend, back after the redraw.
        self.assertLess(out.index("sleep_enter"), out.index("host wifi suspend"))
        self.assertLess(out.index("host wifi suspend"), out.index("host sleep"))
        # The screen goes dark before the Wi-Fi stop, which can take seconds; sleep_enter right after the
        # light goes off (the same place as on the RG SP).
        self.assertIn("host backlight off", out[:out.index("sleep_enter")])
        self.assertNotIn("host backlight on", out[out.index("sleep_enter"):out.index("host sleep")])
        self.assertLess(woke.index("host backlight on"), woke.index("screen_on reason=wake"))
        self.assertLess(woke.index("screen_on reason=wake"), woke.index("host wifi resume"))
        self.assertEqual(out.count("host wifi suspend"), 1)
        self.assertEqual(out.count("host wifi resume"), 1)
        self.assertIn("host wakealarm 0", woke)  # a Power wake clears the alarm
        self.assertIn("sleep_woke by=power", woke)  # the Power press left in the queue
        self.assertIn("sleep_wake monotonic_ms=", out)
        self.assertIn("host audio_setup", woke)
        self.assertIn("screen_on reason=wake", out)
        self.assertNotIn("power_off", out)
        self.assertEqual(self.pixels("before"), self.pixels("after"))
        # A hold is the power action as usual: the question.
        self.assertNotEqual(self.pixels("before"), self.pixels("held"))
        self.assertEqual(out.count("sleep_enter"), 1, woke)
        self.keep("held", "57-sleep-on-hold-power")

    def test_alarm_wake_powers_off_with_the_screen_off(self):
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        settings_file(self.games, "sleep_poweroff_s=3600\n")
        r = self.menu.go("wait\npress POWER\nsleep 2000\nquit\n", env={"PP_FAKE_SLEEP": "alarm"})
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout
        self.assertIn("poweroff_after_s=3600", out)
        self.assertRegex(out, r"sleep_woke by=alarm asleep_s=36\d\d")
        self.assertIn("power_off reason=asleep", out)
        after = out[out.index("host sleep"):]
        self.assertIn("host wifi suspend", out)
        self.assertNotIn("host wifi resume", out)  # straight to the power-off
        self.assertNotIn("host backlight on", after)
        self.assertNotIn("screen_on", after)
        with open(os.path.join(self.run_dir, "request")) as fh:
            self.assertEqual(fh.read().strip(), "poweroff")
        with open(os.path.join(self.games, "PaperPlane", "logs", "boot-00001.txt")) as fh:
            self.assertIn("power_off reason=asleep", fh.read())

    def test_power_off_never_clears_any_alarm(self):
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        settings_file(self.games, "sleep_poweroff_s=0\n")
        r = self.menu.go("wait\npress POWER\nwaitlog sleep_wake\nquit\n", env={"PP_FAKE_SLEEP": "alarm"})
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout
        self.assertIn("sleep_enter reason=button poweroff_after_s=0 alarm_rtc=0", out)
        self.assertLess(out.index("host wakealarm 0"), out.index("host sleep"))
        self.assertIn("sleep_woke by=other", out)  # no alarm set, no key in the queue
        self.assertNotIn("power_off", out)

    def test_wake_with_no_power_event_is_other_and_acts_as_power(self):
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        settings_file(self.games, "sleep_poweroff_s=3600\n")
        r = self.menu.go("wait\nsnap before\npress POWER\nwaitlog sleep_wake\nsnap after\nquit\n",
                         env={"PP_FAKE_SLEEP": "other"})
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout
        self.assertIn("sleep_woke by=other", out)  # not the alarm's time, no Power in the queue
        woke = out[out.index("host sleep"):]
        self.assertIn("host wakealarm 0", woke)
        self.assertIn("screen_on reason=wake", woke)
        self.assertNotIn("power_off", out)
        self.assertEqual(self.pixels("before"), self.pixels("after"))

    def test_the_longest_sleep_delay_a_tap_sleeps_at_once(self):
        """Sleep delay times only the sleep after the timer's screen off: a Power tap sleeps at once."""
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        settings_file(self.games, "sleep_after_s=900\n")
        r = self.menu.go("wait\nsnap on\npress POWER\nwaitlog sleep_wake\nsnap woke\nquit\n", env={"PP_FAKE_SLEEP": "1"})
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("sleep_enter reason=button", r.stdout)
        self.assertIn("host sleep", r.stdout)
        self.assertNotIn("no_sleep", r.stdout)
        self.assertEqual(self.pixels("on"), self.pixels("woke"))

    def test_sleep_refused_falls_back_to_screen_off(self):
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        settings_file(self.games, "screen_off_s=15\nsleep_after_s=0\n")
        r = self.menu.go("wait\nwaitlog sleep_fallback\npress A\nwaitlog screen_on reason=key\nquit\n", env={"PP_IDLE_MS_PER_S": "10"})
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("sleep_enter reason=idle", r.stdout)
        self.assertIn("sleep_failed reason=idle", r.stdout)
        self.assertIn("sleep_fallback screen_off", r.stdout)
        self.assertEqual(r.stdout.count("sleep_enter"), 1)  # no retry loop
        out = r.stdout
        # The idle timer's light off, then the sleep's, then sleep_enter (after the light goes off).
        self.assertEqual(out[out.index("screen_off after_s=15"):out.index("sleep_enter")].count("host backlight off"), 2)
        self.assertNotIn("host backlight on", out[out.index("sleep_enter"):out.index("host wifi resume")])
        self.assertIn("screen_on reason=key", r.stdout)

    def test_chain_screen_off_then_sleep(self):
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        settings_file(self.games, "screen_off_s=30\nsleep_after_s=60\n")
        # 10 ms a second: screen off after 300 ms, sleep 600 ms later.
        r = self.menu.go("wait\nwaitlog sleep_wake\nquit\n", env={"PP_IDLE_MS_PER_S": "10", "PP_FAKE_SLEEP": "1"})
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout
        self.assertIn("screen_off after_s=30", out)
        self.assertIn("sleep_enter reason=idle", out)
        self.assertLess(out.index("screen_off after_s=30"), out.index("sleep_enter reason=idle"))
        self.assertIn("screen_on reason=wake", out)
        # The screen-off's light off, then the sleep's, then sleep_enter (after the light goes off).
        self.assertEqual(out[out.index("screen_off after_s=30"):out.index("sleep_enter reason=idle")].count("host backlight off"), 2)
        t_off = float(re.search(r"^(\S+) screen_off after_s=30", out, re.M).group(1))
        t_sleep = float(re.search(r"^(\S+) sleep_enter reason=idle", out, re.M).group(1))
        self.assertGreater(t_sleep - t_off, 0.5, out)

    def test_key_to_screen_leaves_out_the_sleep_key(self):
        # The Power tap's time spans the Wi-Fi stop and the suspend, so key_to_screen would count it as slow.
        # Each "sleep 50" ends the main loop's turn, so each key gets a frame of its own and is counted: the
        # script's lines up to the next wait otherwise run in one turn (main.c).
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        r = self.menu.go("wait\npress DOWN\nsleep 50\npress POWER\nwaitlog sleep_wake\nsleep 50\npress DOWN\nsleep 50\n"
                         "press UP\nsleep 50\nquit\n",
                         env={"PP_FAKE_SLEEP": "1", "PP_FAKE_WIFI_SUSPEND_MS": "900"})
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("sleep_woke by=power", r.stdout)
        m = re.search(r"key_to_screen max_ms=(\d+) keys=(\d+) at=menu_exit excluded=(\d+)\n", r.stdout)
        self.assertTrue(m, r.stdout)
        # bound: the sleep's key (its 900 ms Wi-Fi stop) is not a screen update.
        self.assertLess(int(m.group(1)), 900, "the sleep's key (its 900 ms Wi-Fi stop) is not a screen update")
        self.assertGreaterEqual(int(m.group(2)), 3)
        self.assertGreaterEqual(int(m.group(3)), 1)

    def test_no_sleep_while_charging(self):
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        battery(self.sysfs, 50, "Charging", 1)
        settings_file(self.games, "screen_off_s=15\nsleep_after_s=0\n")
        # The charger's reading in first (waitbattery), then the idle clock on past the screen off and a sleep delay.
        r = self.menu.go("wait\nwaitbattery\nidle 15\nwaitlog screen_off after_s=15\nidle 900\nquit\n",
                         env={"PP_FAKE_IDLE": "1", "PP_FAKE_SLEEP": "1"})
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("screen_off after_s=15", r.stdout)
        self.assertNotIn("sleep_enter", r.stdout)
        self.assertNotIn("power_off", r.stdout)
        self.assertFalse(os.path.exists(os.path.join(self.run_dir, "request")))
        # A Power tap on the charger only turns the screen off.
        settings_file(self.games, "screen_off_s=0\n")
        r = self.menu.go("wait\nwaitbattery\npress POWER\nwaitlog screen_off reason=button\nquit\n", env={"PP_FAKE_SLEEP": "1"})
        self.assertIn("screen_off reason=button no_sleep=charging", r.stdout)
        self.assertNotIn("host sleep", r.stdout)

    def test_a_tap_on_the_charger_sleeps_once_unplugged(self):
        """A device that does not sleep on the charger (the V4): a Power tap there turns the screen off; the charger
        pulled while it is still off sleeps at once, whatever Sleep delay says. A screen the timer turned
        off on the charger keeps the timer's rule: the sleep count from the unplug."""
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        settings_file(self.games, "screen_off_s=0\nsleep_after_s=900\n")
        battery(self.sysfs, 50, "Charging", 1)
        unplug = change(os.path.join(self.tmp, "unplug"), battery_files(self.sysfs, 50, "Discharging", 0))
        r = self.menu.go("wait\nwaitbattery\npress POWER\nwaitlog screen_off reason=button no_sleep=charging\n" + unplug +
                         "waitlog sleep_enter reason=unplug\nwaitlog sleep_wake\nquit\n", env={"PP_FAKE_SLEEP": "1"}, timeout=40)
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout
        self.assertLess(out.index("battery pct=50 status=discharging"), out.index("sleep_enter reason=unplug"))
        self.assertIn("host sleep", out)
        # The timer's screen off on the charger: unplugged, Sleep delay (3 s here) counts from then.
        settings_file(self.games, "screen_off_s=15\nsleep_after_s=300\n")
        battery(self.sysfs, 50, "Charging", 1)
        # PP_FAKE_IDLE: the idle clock moves at the script's idle lines only; the unplug's reading taken in (waitbattery)
        # before it moves again.
        r = self.menu.go("wait\nwaitbattery\nidle 15\nwaitlog screen_off after_s=15\n" + unplug +
                         "waitlog battery pct=50 status=discharging\nwaitbattery\nidle 299\nidle 1\nwaitlog sleep_enter\n"
                         "waitlog sleep_wake\nquit\n", env={"PP_FAKE_IDLE": "1", "PP_FAKE_SLEEP": "1"}, timeout=40)
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout
        self.assertNotIn("reason=unplug", out)
        # The sleep 300 s from the unplug: at the second idle line after it, not the first.
        self.assertLess(out.index("note host idle 299"), out.index("note host idle 1\n"), out)
        self.assertLess(out.index("note host idle 1\n"), out.index("sleep_enter reason=idle"), out)

    def test_idle_clock_restarts_after_a_game(self):
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        settings_file(self.games, "screen_off_s=300\nsleep_after_s=900\n")
        # PP_FAKE_IDLE: 600 s of idle time while the game runs, then 299 s after it: the screen goes off 300 s after
        # the game's end, not before.
        r = self.menu.go("wait\npress A\nwait\npress A\ningame idle 600\nwaitlog menu_back\nidle 299\nquit\n",
                         env={"PP_FAKE_IDLE": "1", "FAKE_RA_MODE": "wait"}, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("game_exit", r.stdout)
        self.assertNotIn("screen_off after", r.stdout)

    def test_console_in_graphics_mode_while_the_menu_runs(self):
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        r = self.menu.go("wait\nwaitlog console mode=graphics\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout
        self.assertIn("console mode=graphics rc=0", out)
        self.assertLess(out.index("first_frame"), out.index("host console graphics"))
        self.assertLess(out.index("menu_exit"), out.index("host console text"))

    def test_power_tap_in_a_game_sleeps_and_the_game_goes_on(self):
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        script = ("waitall\npress A\nwait\npress A\ningame down POWER\ningame up POWER\ningame sleep 900\n"
                  "ingame down POWER\nsnap after\nquit\n")
        r = self.menu.go(script, env={"FAKE_RA_MODE": "wait", "PP_FAKE_SLEEP": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertIn("sleep_enter reason=game", out)
        self.assertIn("sleep_woke by=power", out)
        self.assertIn("game_wake slept=1", out)
        woke = out[out.index("game_wake"):]
        self.assertLess(out.index("sleep_enter reason=game"), out.index(" game_exit "))
        self.assertIn("host audio_setup", out[out.index("sleep_enter reason=game"):out.index("game_wake")])
        self.assertIn("host backlight on", out[out.index("host sleep"):out.index("game_wake")])
        self.assertIn("Power held", woke)  # the hold after the wake stops the game and powers off (resume into game)
        self.assertIn("game_exit rc=0", out)
        self.assertNotIn("power_off", out[:out.index("Power held")])
        self.assertIn("power_off reason=hold", woke)
        # Wi-Fi back while the game runs: last, after the wake's own steps.
        self.assertLess(out.index("host wifi suspend"), out.index("host sleep"))
        self.assertIn("host backlight off", out[out.index("game_launch"):out.index("sleep_enter reason=game")])  # light off first
        self.assertLess(out.index("game_wake"), out.index("host wifi resume"))
        self.assertLess(out.index("host wifi resume"), out.index(" game_exit "))
        self.assertNotIn("host audio_setup", out[out.index("host wifi resume"):out.index(" game_exit ")])
        self.assertNotIn("host backlight on", out[out.index("host wifi resume"):out.index(" game_exit ")])
        self.assertEqual(out.count("host wifi resume"), 1)

    def test_refused_sleep_in_a_game_turns_the_screen_back_on(self):
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        # No PP_FAKE_SLEEP: the host's pp_sleep refuses, as a kernel that won't suspend would.
        script = ("waitall\npress A\nwait\npress A\ningame down POWER\ningame up POWER\ningame sleep 900\n"
                  "ingame down POWER\nquit\n")
        r = self.menu.go(script, env={"FAKE_RA_MODE": "wait"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertIn("sleep_failed reason=game", out)
        self.assertIn("game_wake slept=0", out)
        self.assertIn("host backlight off", out[out.index("game_launch"):out.index("sleep_enter reason=game")])  # light off first
        self.assertIn("host backlight on", out[out.index("sleep_failed"):out.index("game_wake")])
        # A refused sleep too: Wi-Fi back after the wake's steps, while the game runs.
        self.assertLess(out.index("game_wake slept=0"), out.index("host wifi resume"))
        self.assertLess(out.index("host wifi resume"), out.index(" game_exit "))
        self.assertEqual(out.count("host wifi resume"), 1)

    def test_alarm_during_a_game_stops_it_then_powers_off(self):
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        settings_file(self.games, "sleep_poweroff_s=300\n")
        script = "waitall\npress A\nwait\npress A\ningame down POWER\ningame up POWER\nsleep 3000\nquit\n"
        r = self.menu.go(script, env={"FAKE_RA_MODE": "wait", "PP_FAKE_SLEEP": "alarm"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertIn("sleep_woke by=alarm", out)
        self.assertIn("asking the game to stop: asleep", out)
        with open(os.path.join(self.run_dir, "ra-args")) as fh:
            self.assertIn("got-term", fh.read())  # SIGTERM, so RetroArch saves
        self.assertLess(out.index(" game_exit "), out.index("power_off reason=asleep"))
        self.assertNotIn("host wifi resume", out)
        self.assertNotIn("host backlight on", out[out.index("host sleep"):])
        with open(os.path.join(self.run_dir, "request")) as fh:
            self.assertEqual(fh.read().strip(), "poweroff")

    def test_power_tap_in_a_game_on_the_charger_does_nothing(self):
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        battery(self.sysfs, 50, "Charging", 1)
        script = "waitall\npress A\nwait\npress A\ningame down POWER\ningame up POWER\ningame down POWER\nquit\n"
        r = self.menu.go(script, env={"FAKE_RA_MODE": "wait", "PP_FAKE_SLEEP": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("game_sleep_skipped reason=charging", r.stdout)
        self.assertNotIn("host sleep", r.stdout)
        self.assertIn("Power held", r.stdout)

    def test_runtime_settings_for_each_system(self):
        touch(os.path.join(self.games, "Roms", "sgb", "Pocket.gb"))
        touch(os.path.join(self.games, "Roms", "gba", "Adv.gba"))
        touch(os.path.join(self.games, "Bios", "SGB", "sgb_bios.bin"))  # where 0.1.0 had it, in an update's first start
        words = os.path.join(self.tmp, "cmdline")
        touch(words, b"pp_bc=trial\n")
        r = self.menu.go("waitall\npress DOWN\npress A\nwait\npress A\nquit\n", env={"PP_CMDLINE": words})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        with open(os.path.join(self.run_dir, "retroarch-runtime.cfg")) as fh:
            cfg = fh.read()
        opts = os.path.join(self.games, "PaperPlane", "core-options-SGB.cfg")
        self.assertIn(f'system_directory = "{self.games}/Bios/SGB"', cfg)
        self.assertIn(f'core_options_path = "{opts}"', cfg)
        # Saves and states in the system's own folders (saves_layout.h), made at the launch.
        self.assertIn(f'savefile_directory = "{self.games}/Saves/sgb"\nsavestate_directory = "{self.games}/States/sgb/mGBA"\n',
                      cfg)
        self.assertTrue(os.path.isdir(os.path.join(self.games, "Saves", "sgb")))
        self.assertTrue(os.path.isdir(os.path.join(self.games, "States", "sgb", "mGBA")))
        with open(opts) as fh:
            self.assertEqual(fh.read(), 'mgba_gb_model = "Super Game Boy"\nmgba_sgb_borders = "ON"\n')
        with open(os.path.join(self.run_dir, "ra-args")) as fh:
            self.assertIn(os.path.join(self.cores, "mgba_libretro.so"), fh.read())
        # The user's own changes to that file are kept.
        with open(opts, "a") as fh:
            fh.write('mgba_frameskip = "1"\n')
        r = self.menu.go("waitall\npress A\nwait\npress A\nquit\n")
        with open(os.path.join(self.run_dir, "retroarch-runtime.cfg")) as fh:
            cfg = fh.read()
        self.assertIn(f'system_directory = "{self.games}/Bios"\n', cfg)  # GBA: no Bios/GBA folder
        self.assertIn(f'savefile_directory = "{self.games}/Saves/gba"\nsavestate_directory = "{self.games}/States/gba/mGBA"\n',
                      cfg)
        self.assertNotIn("core_options_path", cfg)
        self.assertNotIn("video_font_enable", cfg)  # a game keeps retroarch.cfg's: no notifications
        with open(opts) as fh:
            self.assertIn("mgba_frameskip", fh.read())
        # An empty file (a power cut before a new file's write-back leaves one on FAT) is written again.
        with open(opts, "w"):
            pass
        r = self.menu.go("waitall\npress DOWN\npress A\nwait\npress A\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        with open(opts) as fh:
            self.assertEqual(fh.read(), 'mgba_gb_model = "Super Game Boy"\nmgba_sgb_borders = "ON"\n')

    def test_nintendo_64_and_dreamcast_with_their_settings(self):
        """On the rk3326's list: Nintendo 64 (ParaLLEl N64) above Dreamcast (Flycast VL), each
        with its own options file written once: the H700's settings, N64 at 640x480 on both chips;
        Dreamcast in English and on RetroArch's threaded ALSA driver, as on the H700."""
        touch(os.path.join(self.games, "Roms", "n64", "Game.z64"))
        touch(os.path.join(self.games, "Roms", "dreamcast", "Game.gdi"))
        for system, core, opts_text, script in (
                ("N64", "parallel_n64_libretro.so",
                 'parallel-n64-gfxplugin = "gln64"\nparallel-n64-screensize = "640x480"\n'
                 'parallel-n64-gfxplugin-accuracy = "veryhigh"\nparallel-n64-pak1 = "memory"\n',
                 "waitall\npress A\nwait\npress A\nquit\n"),
                ("DC", "flycastvl_libretro.so",
                 'reicast_synchronous_rendering = "disabled"\nreicast_enable_dsp = "disabled"\n'
                 'reicast_anisotropic_filtering = "off"\nreicast_cable_type = "TV (Composite)"\n'
                 'reicast_language = "English"\nreicast_per_content_vmus = "All VMUs"\n',
                 "waitall\npress DOWN\npress A\nwait\npress A\nquit\n")):
            r = self.menu.go(script)
            self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
            with open(os.path.join(self.run_dir, "retroarch-runtime.cfg")) as fh:
                cfg = fh.read()
            opts = os.path.join(self.games, "PaperPlane", f"core-options-{system}.cfg")
            self.assertIn(f'core_options_path = "{opts}"', cfg)
            with open(opts) as fh:
                self.assertEqual(fh.read(), opts_text)
            with open(os.path.join(self.run_dir, "ra-args")) as fh:
                args = fh.read()
            self.assertIn(os.path.join(self.cores, core), args)
            self.assertIn(os.path.join(self.games, "Roms", folder_of(system)), args)
            self.assertEqual(cfg.count('audio_driver = "alsathread"\n'), 1 if system == "DC" else 0)
            self.assertNotIn("audio_latency", cfg)  # PSP's only

    def test_arcade_and_neo_geo(self):
        """Arcade and Neo Geo: FinalBurn Neo with the game's own zip, which it unpacks itself, and each its own options
        file, whose one line RetroAchievements' Hardcore mode needs. On a test boot RetroArch is asked for its frame
        lines, which come into the menu's log; on any other it is not."""
        for system in ("ARCADE", "NEOGEO"):
            touch(os.path.join(self.games, "Roms", folder_of(system), "pptest.zip"))
        for system, keys, test in (("ARCADE", "", "1"), ("NEOGEO", "press DOWN\n", "")):
            r = self.menu.go("waitall\n" + keys + "press A\nwait\npress A\nquit\n", env={"pp_testlog": test})
            self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
            with open(os.path.join(self.run_dir, "ra-args")) as fh:
                args = fh.read()
            self.assertIn(os.path.join(self.cores, "fbneo_libretro.so"), args)
            self.assertIn(os.path.join(self.games, "Roms", folder_of(system), "pptest.zip"), args)
            with open(os.path.join(self.games, "PaperPlane", f"core-options-{system}.cfg")) as fh:
                self.assertEqual(fh.read(), 'fbneo-allow-patched-romsets = "disabled"\n')
            for line in (" game_frames part=all runs=3\n", " game_frames peak_mb=90\n", " ra_core_open ms=1100 "):
                (self.assertIn if test else self.assertNotIn)(line, r.stdout)

    @linux(LINUX_SYNC)
    def test_arcade_games_by_their_names(self):
        """Arcade: a game is listed, launched and kept in Recent games and the resume marker by its name in the core's
        list, a zip the core doesn't know is left out, and the core's high score file is put in the system folder once."""
        system = os.path.join(self.tmp, "system")
        env = {"PP_SYSTEM_FILES": system, "FAKE_RA_MODE": "wait"}
        touch(os.path.join(system, "fbneo", "names.txt"), b"aa\t2\tZebra Run\nzz\t1\tApple (set 2)\n")
        whole = b"x" * 5000 + b"scores"
        touch(os.path.join(system, "fbneo", "hiscore.dat"), whole)
        for name in ("aa.zip", "zz.zip", "neogeo.zip", "mm.zip"):
            touch(os.path.join(self.games, "Roms", "arcade", name))
        # The same names as files of another system: the two lists look the same.
        for name in ("Zebra Run.gba", "Apple (set 2).gba"):
            touch(os.path.join(self.games, "Roms", "gba", name))
        r = self.menu.go("waitall\npress A\nwait\nsnap gba\npress B\npress DOWN\npress A\nwait\nsnap arcade\nquit\n", env=env)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        body = slice(60 * 720 * 4, 490 * 720 * 4)  # between the title bar and the footer
        self.assertEqual(self.pixels("arcade")[body], self.pixels("gba")[body])
        hiscore = os.path.join(self.games, "Bios", "fbneo", "hiscore.dat")
        self.assertFalse(os.path.exists(hiscore))
        r = self.menu.go("waitall\npress DOWN\npress A\nwait\npress A\ningame down POWER\nsleep 2000\nquit\n", env=env)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        with open(os.path.join(self.run_dir, "ra-args")) as fh:
            self.assertIn(os.path.join(self.games, "Roms", "arcade", "zz.zip"), fh.read())
        with open(os.path.join(self.games, "PaperPlane", "resume", "resume.txt")) as fh:
            self.assertIn("\ntitle=Apple (set 2)\n", fh.read())
        with open(hiscore, "rb") as fh:
            self.assertEqual(fh.read(), whole)
        # One that was cut off is written again.
        for left in (whole[:4500], b""):
            touch(hiscore, left)
            shutil.rmtree(os.path.join(self.games, "PaperPlane", "resume"))
            r = self.menu.go("waitall\npress DOWN\npress A\nwait\npress A\ningame down POWER\nsleep 2000\nquit\n", env=env)
            self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
            with open(hiscore, "rb") as fh:
                self.assertEqual(fh.read(), whole)
            self.assertEqual(os.listdir(os.path.dirname(hiscore)), ["hiscore.dat"])
        # The user's own stays. The game is in Recent games by the same name.
        touch(hiscore, b"mine")
        shutil.rmtree(os.path.join(self.games, "PaperPlane", "resume"))
        env["FAKE_RA_MODE"] = ""
        r = self.menu.go("waitall\npress DOWN\npress A\nwait\npress A\nwaitlog menu_back\nquit\n", env=env)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        with open(os.path.join(self.games, "PaperPlane", "recent", "recent.txt")) as fh:
            self.assertIn("\ntitle=Apple (set 2)\n", fh.read())
        with open(hiscore, "rb") as fh:
            self.assertEqual(fh.read(), b"mine")

    def test_psp_with_its_settings_and_its_files(self):
        """PSP (PPSSPP), on the rk3326's list as on the H700's: .cso .chd .iso .pbp listed, not .elf, .prx or .zip; its
        own options file written once with PaperPlane's settings, kept after a change; RetroArch's system folder is the
        image's PPSSPP files (systems.c pp_system_dir), even with a Bios/PSP folder; RetroArch's own sound driver with a
        128 ms buffer (no other system gets one). RetroArch's line on its sound stream comes into the menu's log."""
        for name in ("A.elf", "B.prx", "C.zip", "D.cso", "E.chd", "F.iso", "G.pbp"):
            touch(os.path.join(self.games, "Roms", "psp", name))
        os.makedirs(os.path.join(self.games, "Bios", "PSP"))
        opts = os.path.join(self.games, "PaperPlane", "core-options-PSP.cfg")
        want = self.PSP_OPTIONS
        figures = "driver=alsa ms=60000 frames=2600000 hz=44100 xruns=3 events=3 wait_ms=41000 buffer=45056 period=512"
        for game, keys in (("D.cso", ""), ("G.pbp", "press DOWN\n" * 3)):
            r = self.menu.go("waitall\npress A\nwait\n" + keys + "press A\nquit\n", env={"FAKE_RA_AUDIO": figures})
            self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
            with open(os.path.join(self.run_dir, "ra-args")) as fh:
                args = fh.read()
            self.assertIn(os.path.join(self.cores, "ppsspp_libretro.so"), args)
            self.assertIn(os.path.join(self.games, "Roms", "psp", game), args)
            with open(os.path.join(self.run_dir, "retroarch-runtime.cfg")) as fh:
                cfg = fh.read()
            self.assertIn('system_directory = "/frontend/paperplane/system"\n', cfg)
            self.assertIn(f'core_options_path = "{opts}"', cfg)
            # PSP's saves at Saves itself, PPSSPP's memory stick root (Saves/PSP/SAVEDATA).
            self.assertIn(f'savefile_directory = "{self.games}/Saves"\nsavestate_directory = "{self.games}/States/psp/PPSSPP"\n',
                          cfg)
            self.assertFalse(os.path.exists(os.path.join(self.games, "Saves", "PSP", "PSP")))
            self.assertNotIn("audio_driver", cfg)
            self.assertEqual(cfg.count("audio_latency"), 1)
            self.assertIn('audio_latency = "128"\n', cfg)
            self.assertIn(" game_audio " + figures + "\n", r.stdout)
            with open(opts) as fh:
                self.assertEqual(fh.read(), want)
            # A change made in RetroArch's menu: kept at the next launch.
            want = want.replace('ppsspp_skip_buffer_effects = "disabled"', 'ppsspp_skip_buffer_effects = "enabled"')
            with open(opts, "w") as fh:
                fh.write(want)

    # PSP's options file as the menu writes it (systems.c PP_SYS_PSP): buffer effects drawn.
    PSP_OPTIONS = ('ppsspp_internal_resolution = "480x272"\nppsspp_cpu_core = "JIT"\nppsspp_fast_memory = "enabled"\n'
                   'ppsspp_auto_frameskip = "enabled"\nppsspp_frameskip = "1"\nppsspp_frameskiptype = "Number of frames"\n'
                   'ppsspp_skip_buffer_effects = "disabled"\nppsspp_lower_resolution_for_effects = "Aggressive"\n'
                   'ppsspp_skip_gpu_readbacks = "enabled"\nppsspp_texture_scaling_level = "disabled"\n'
                   'ppsspp_texture_deposterize = "disabled"\nppsspp_texture_anisotropic_filtering = "disabled"\n'
                   'ppsspp_texture_filtering = "Auto"\nppsspp_frame_duplication = "disabled"\n')

    def test_psp_skip_buffer_effects_stays_the_users_choice(self):
        """Skip buffer effects is the user's to turn on, for PSP or for one game, in RetroArch's menu: the system's
        options file a card already has (here an older core's, with options PPSSPP no longer has) and a game's own
        options file (RetroArch's config/PPSSPP/<game>.opt, which wins over the system's) are left as they are, and
        nothing the launch writes for RetroArch (the runtime settings, retroarch-append.cfg) sets a PPSSPP option."""
        touch(os.path.join(self.games, "Roms", "psp", "F.iso"))
        opts = os.path.join(self.games, "PaperPlane", "core-options-PSP.cfg")
        older = ('ppsspp_internal_resolution = "480x272"\nppsspp_cpu_core = "JIT"\nppsspp_fast_memory = "enabled"\n'
                 'ppsspp_auto_frameskip = "enabled"\nppsspp_frameskip = "1"\nppsspp_lazy_texture_caching = "enabled"\n'
                 'ppsspp_skip_gpu_readbacks = "enabled"\nppsspp_spline_quality = "Low"\n'
                 'ppsspp_texture_anisotropic_filtering = "disabled"\nppsspp_skip_buffer_effects = "enabled"\n')
        game = os.path.join(self.games, "PaperPlane", "retroarch", "config", "PPSSPP", "F.opt")
        game_text = 'ppsspp_skip_buffer_effects = "enabled"\nppsspp_frameskip = "disabled"\n'
        touch(opts, older.encode())
        touch(game, game_text.encode())
        for _ in range(2):
            r = self.menu.go("waitall\npress A\nwait\npress A\nquit\n")
            self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
            self.assertIn("game_launch system=PSP ", r.stdout)
            with open(opts) as fh:
                self.assertEqual(fh.read(), older)
            with open(game) as fh:
                self.assertEqual(fh.read(), game_text)
            with open(os.path.join(self.run_dir, "retroarch-runtime.cfg")) as fh:
                cfg = fh.read()
            self.assertIn(f'core_options_path = "{opts}"', cfg)
            self.assertNotIn("ppsspp_", cfg)
            append = os.path.join(self.games, "PaperPlane", "retroarch-append.cfg")
            if os.path.exists(append):
                with open(append) as fh:
                    self.assertNotIn("ppsspp_", fh.read())

    def test_missing_core_says_so(self):
        touch(os.path.join(self.games, "Roms", "psx", "Game.chd"))
        os.unlink(os.path.join(self.cores, "pcsx_rearmed_libretro.so"))
        r = self.menu.go("waitall\npress A\nwait\npress A\nsnap nocore\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("game_no_core system=PS core=pcsx_rearmed_libretro.so", r.stdout)
        self.assertNotIn("game_launch", r.stdout)
        self.keep("nocore", "55-missing-core")

    def test_dev_folder_cores_and_libraries(self):
        touch(os.path.join(self.games, "Roms", "nes", "Game.nes"))
        touch(os.path.join(self.games, "Roms", "gba", "Game.gba"))
        dev = os.path.join(self.games, "PaperPlane", "dev")
        touch(os.path.join(dev, "cores", "fceumm_libretro.so"))
        os.makedirs(os.path.join(dev, "lib"))
        os.unlink(os.path.join(self.cores, "fceumm_libretro.so"))
        r = self.menu.go("waitall\npress DOWN\npress A\nwait\npress A\nquit\n", env={"pp_dev": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("menu_version version=", r.stdout)
        self.assertIn("dev=1", r.stdout)
        with open(os.path.join(self.run_dir, "ra-args")) as fh:
            self.assertIn(os.path.join(dev, "cores", "fceumm_libretro.so"), fh.read())
        with open(os.path.join(self.run_dir, "ra-env")) as fh:
            env = fh.read()
        self.assertIn("LD_LIBRARY_PATH=" + os.path.join(dev, "lib") + ":/usr/lib/aarch64-linux-gnu", env)
        # A core that is only on the root still comes from the root.
        r = self.menu.go("waitall\npress A\nwait\npress A\nquit\n", env={"pp_dev": "1"})
        with open(os.path.join(self.run_dir, "ra-args")) as fh:
            self.assertIn(os.path.join(self.cores, "mgba_libretro.so"), fh.read())
        # Without the word, the dev folder is not used.
        r = self.menu.go("waitall\npress DOWN\npress A\nwait\npress A\nquit\n")
        self.assertIn("game_no_core system=NES", r.stdout)

    def test_clock_on_and_off(self):
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        settings_file(self.games, "clock=24\n")
        self.menu.go("wait\nwaitbattery\nsnap c24\nquit\n")
        settings_file(self.games, "clock=off\n")
        self.menu.go("wait\nwaitbattery\nsnap coff\nquit\n")
        self.keep("c24", "56-clock-24")
        self.assertNotEqual(self.pixels("c24")[:720 * 48 * 4], self.pixels("coff")[:720 * 48 * 4])



# ---- List + preview's rating and synopsis (src/features/preview.h, gameinfo.h, ppinfo.h) ----

# The preview's boxes at 720x540 (layout.h): the year's and the stars' row (a line of the smaller text, 10 x 20) under
# the art, the synopsis under it to the list's bottom.
RATING = (412, 286, 292, 20)
SYNOPSIS = (412, 314, 292, 190)
AFTER_STARS = (412 + 110, 286, 80, 20)  # right of five 18 px stars alone (106 px): only a row with a year reaches it
GOLD = bytes((0x18, 0xC5, 0xF5))  # the filled stars on Hangar's dark background (f5c518) as B, G, R
BG = bytes((0x19, 0x14, 0x10))  # Hangar's background (101419) as B, G, R


def gamelist(path, games):
    """A gamelist.xml of [(path, rating or "", desc or ""[, releasedate])]."""
    xml = ['<?xml version="1.0"?>', "<gameList>"]
    for p, rating, desc, *date in games:
        xml.append("<game><path>./%s</path>%s%s%s</game>" % (p, f"<rating>{rating}</rating>" if rating else "",
                                                              f"<desc>{desc}</desc>" if desc else "",
                                                              f"<releasedate>{date[0]}</releasedate>" if date else ""))
    touch(path, ("\n".join(xml + ["</gameList>"]) + "\n").encode())


class TestPreview(Base):
    """Each game's rating, year and synopsis: the system's info index made from its gamelist.xml once and read back,
    the year and stars on their row and the synopsis in its box, nothing for a game the gamelist does not know or a
    folder."""

    LONG = " ".join(["A long synopsis that wraps onto many lines in its box."] * 8)

    def setUp(self):
        super().setUp()
        self.gba = os.path.join(self.games, "Roms", "gba")
        for n in ("Advance Wars.gba", "Golden Sun.gba", "Metroid.gba", "Sub/Zelda.gba"):
            touch(os.path.join(self.gba, n))
        self.list = os.path.join(self.gba, "gamelist.xml")
        gamelist(self.list, [("Advance Wars.gba", "0.9", self.LONG, "20010910T000000"), ("Golden Sun.gba", "0.5", ""),
                             ("Sub/Zelda.gba", "", "A short one.")])

    def inked(self, name, box):
        """How many pixels of box (x, y, w, h) are not the background."""
        p = self.pixels(name)
        x0, y0, w, h = box
        return sum(1 for y in range(y0, y0 + h) for x in range(x0, x0 + w) if p[(y * 720 + x) * 4:(y * 720 + x) * 4 + 3] != BG)

    # Rows: Sub/, Advance Wars, Golden Sun, Metroid.

    def test_stars_and_synopsis_from_the_gamelist_alone(self):
        r = self.menu.go("waitall\npress A\nwait\nwaitinfo\nsnap folder\npress DOWN\nwaitinfo\nsnap full\npress DOWN\n"
                         "waitinfo\nsnap rated\npress DOWN\nwaitinfo\nsnap none\npress UP\npress UP\npress UP\npress A\nwait\n"
                         "waitinfo\nsnap sub\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.keep("full", "75-preview-full")
        # No media folder: the preview all the same (the list stops short of it), and no media helper.
        self.assertNotIn("media_helper_start", r.stdout)
        y = 52 + 34 + 5  # the selected row, the second
        px = self.pixels("full")
        self.assertNotEqual(px[(y * 720 + 20) * 4:(y * 720 + 20) * 4 + 3], BG)
        self.assertEqual(px[(y * 720 + 600) * 4:(y * 720 + 600) * 4 + 3], BG)
        self.assertRegex(r.stdout, r"names system=GBA state=made names=0 ms=\d+")
        self.assertRegex(r.stdout, r"game_info system=GBA state=read games=3 ms=\d+")
        self.assertTrue(os.path.isfile(os.path.join(self.games, "PaperPlane", "Cache", "Info", "GBA.ppi")))
        self.assertGreater(self.inked("full", RATING), 50)
        self.assertGreater(self.inked("full", SYNOPSIS), 500)
        self.assertGreater(self.inked("rated", RATING), 50)  # a rating, no synopsis
        self.assertEqual(self.inked("rated", SYNOPSIS), 0)
        # The year: its row reaches past where five stars alone end; the filled stars gold.
        self.assertGreater(self.inked("full", AFTER_STARS), 50)
        self.assertEqual(self.inked("rated", AFTER_STARS), 0)
        row = self.pixels("full")[RATING[1] * 720 * 4:(RATING[1] + RATING[3]) * 720 * 4]
        self.assertTrue(any(row[i:i + 3] == GOLD for i in range(0, len(row), 4)))
        for name in ("folder", "none"):  # a folder; a game the gamelist does not know: nothing at all
            self.assertEqual(self.inked(name, RATING), 0, name)
            self.assertEqual(self.inked(name, SYNOPSIS), 0, name)
        self.assertEqual(self.inked("sub", RATING), 0)  # in a folder below: found by its path; no rating
        self.assertGreater(self.inked("sub", SYNOPSIS), 50)
        # Four and a half stars and two and a half: more of the row filled in the first (text against line).
        self.assertNotEqual(self.pixels("full")[(RATING[1] + 9) * 720 * 4:(RATING[1] + 10) * 720 * 4],
                            self.pixels("rated")[(RATING[1] + 9) * 720 * 4:(RATING[1] + 10) * 720 * 4])

    def test_index_read_back_and_made_again_when_the_gamelist_changes(self):
        script = "waitall\npress A\nwait\nwaitinfo\npress DOWN\nwaitinfo\nsnap full\nquit\n"
        r = self.menu.go(script)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("names system=GBA state=made ", r.stdout)
        self.assertRegex(r.stdout, r"game_info system=GBA state=read games=3 ms=\d+")
        r = self.menu.go(script)
        self.assertRegex(r.stdout, r"game_info system=GBA state=read games=3 ms=\d+")
        self.assertNotRegex(r.stdout, "state=(made|built)")
        gamelist(self.list, [("Golden Sun.gba", "1", "")])  # another size: its stamp no longer the index's
        r = self.menu.go(script)
        self.assertIn("names system=GBA state=made ", r.stdout)
        self.assertIn("game_info system=GBA state=read games=1 ", r.stdout)
        self.assertEqual(self.inked("full", RATING), 0)  # Advance Wars: no longer in it
        self.assertEqual(self.inked("full", SYNOPSIS), 0)
        os.remove(self.list)  # gone: nothing, and no preview without media folders
        r = self.menu.go("waitall\npress A\nwait\nsnap list\nquit\n")
        self.assertNotIn("game_info", r.stdout)

    def test_texts_kept_apart_from_the_games(self):
        """ES-DE/gamelists/<system>/gamelist.xml: alone it gives the preview; the folder's own wins where it says something,
        and the games it does not know keep theirs."""
        theirs = os.path.join(self.games, "ES-DE", "gamelists", "gba", "gamelist.xml")
        os.remove(self.list)
        gamelist(theirs, [("Advance Wars.gba", "0.9", self.LONG, "20010910T000000"), ("Sub/Zelda.gba", "", "A short one.")])
        with open(theirs, "rb") as fh:
            before = fh.read()
        script = ("waitall\npress A\nwait\nwaitinfo\npress DOWN\nwaitinfo\nsnap aw\npress DOWN\nwaitinfo\nsnap gs\n"
                  "press UP\npress UP\npress A\nwait\nwaitinfo\nsnap sub\nquit\n")
        r = self.menu.go(script)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertRegex(r.stdout, r"names system=GBA state=made ")
        self.assertRegex(r.stdout, r"game_info system=GBA state=read games=2 ")
        self.assertNotIn("media_helper_start", r.stdout)
        self.assertGreater(self.inked("aw", SYNOPSIS), 500)
        self.assertGreater(self.inked("aw", AFTER_STARS), 50)
        self.assertGreater(self.inked("sub", SYNOPSIS), 50)
        self.assertEqual(self.inked("gs", RATING) + self.inked("gs", SYNOPSIS), 0)
        row = 52 + 34 + 5
        self.assertEqual(self.px("aw", 600, row), tuple(BG))
        alone = self.pixels("aw")
        # The folder's own now has a synopsis for one game and a rating for another.
        gamelist(self.list, [("Advance Wars.gba", "", "Ours."), ("Golden Sun.gba", "0.5", "")])
        r = self.menu.go(script)
        self.assertRegex(r.stdout, r"names system=GBA state=made ")
        self.assertRegex(r.stdout, r"game_info system=GBA state=read games=3 ")
        self.assertLess(self.inked("aw", SYNOPSIS), 500)
        self.assertGreater(self.inked("aw", SYNOPSIS), 0)
        x, y, w, h = RATING
        rating = lambda p: [p[(k * 720 + x) * 4:(k * 720 + x + w) * 4] for k in range(y, y + h)]  # noqa: E731
        self.assertEqual(rating(self.pixels("aw")), rating(alone))
        self.assertGreater(self.inked("gs", RATING), 50)
        self.assertGreater(self.inked("sub", SYNOPSIS), 50)
        r = self.menu.go(script)
        self.assertNotRegex(r.stdout, "state=(made|built)")
        with open(theirs, "rb") as fh:
            self.assertEqual(fh.read(), before)

    def px(self, name, x, y):
        return tuple(self.pixels(name)[(y * 720 + x) * 4:(y * 720 + x) * 4 + 3])

    def test_a_refused_gamelist_is_tried_once(self):
        touch(self.list, b"<gameList><game><path>./Advance Wars.gba</path>")
        r = self.menu.go("waitall\npress A\nwait\nwaitinfo\npress DOWN\nwaitinfo\nsnap a\npress B\npress A\nwait\nwaitinfo\n"
                         "quit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(r.stdout.count("game_info system=GBA state=failed"), 1, r.stdout)
        self.assertEqual(r.stdout.count("names system=GBA state=failed"), 1, r.stdout)
        self.assertEqual(self.inked("a", RATING) + self.inked("a", SYNOPSIS), 0)

    def test_scroll_waits_then_moves(self):
        """The long synopsis at rest, then 3 s into its scroll: its first lines have moved up out of the box."""
        frames = {}
        for ms in ("0", "1999", "5000"):
            r = self.menu.go("waitall\npress A\nwait\npress DOWN\nwaitinfo\nsnap s\nquit\n", env={"PP_FAKE_SYNOPSIS_MS": ms})
            self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
            p = self.pixels("s")
            frames[ms] = b"".join(p[(y * 720 + SYNOPSIS[0]) * 4:(y * 720 + SYNOPSIS[0] + SYNOPSIS[2]) * 4]
                                  for y in range(SYNOPSIS[1], SYNOPSIS[1] + SYNOPSIS[3]))
        self.assertEqual(frames["0"], frames["1999"])  # still resting
        self.assertNotEqual(frames["0"], frames["5000"])
        row = SYNOPSIS[2] * 4
        # 3 s at two thirds of a 20 px line (13 px) a second: 39 px up, so the box's row 0 now shows what was its row 39.
        self.assertEqual(frames["5000"][0:row], frames["0"][39 * row:40 * row])

    def test_test_boot_lines(self):
        """A test boot's measurements of the big list: its opening (key to its first frame with its items), a held
        Down's moves and their frames, the synopsis's read; none of them on a plain start."""
        for n in range(30):
            touch(os.path.join(self.gba, "Game %02d.gba" % n))
        # window: Down held long enough for its repeats (first after 400 ms, then every 100 ms or faster)
        script = "waitall\npress A\nwait\nwaitinfo\ndown DOWN\nsleep 1200\nup DOWN\nwaitinfo\nquit\n"
        r = self.menu.go(script, env={"pp_testlog": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertRegex(r.stdout, r"list_open items=34 ms=\d+ path=\S*Roms/gba")
        m = re.search(r"key_hold btn=\d+ moves=(\d+) frames=(\d+) frame_avg_us=\d+ frame_max_us=\d+ ms=\d+", r.stdout)
        self.assertTrue(m, r.stdout)
        self.assertGreater(int(m.group(1)), 0)
        self.assertGreater(int(m.group(2)), 0)
        self.assertRegex(r.stdout, r"synopsis_read bytes=\d+ ok=1 ms=\d+")
        r = self.menu.go(script)
        for word in ("list_open", "key_hold", "synopsis_read"):
            self.assertNotIn(word, r.stdout)

    def test_nothing_before_a_list_with_a_preview(self):
        """Nothing for the preview is read at the start, nor for a list without one."""
        os.remove(self.list)
        touch(os.path.join(self.games, "Roms", "nes", "Gamelist.XML"), b"<gameList></gameList>")  # any case
        touch(os.path.join(self.games, "Roms", "nes", "Game.nes"))
        r = self.menu.go("waitall\npress A\nwait\npress B\nquit\n")
        self.assertNotIn("game_info", r.stdout)
        r = self.menu.go("waitall\npress DOWN\npress A\nwait\nwaitinfo\nquit\n")
        self.assertIn("game_info system=NES state=read games=0 ", r.stdout)
        ev = [line.split()[1] for line in r.stdout.splitlines() if len(line.split()) > 1]
        self.assertGreater(ev.index("game_info"), ev.index("first_key"))


# Files' names against the names scraped for them, in the names' order. "nn" has none; the two discs share one.
NAMED = [("zz9 (USA).gba", "Aria of Sorrow"), ("disc (Disc 1).gba", "Big Quest"), ("disc (Disc 2).gba", "Big Quest"),
         ("nn.gba", None), ("aa1.gba", "Pok\u00e9mon Emerald"), ("mm.gba", "Zelda & Link")]
SHOWN = ["Aria of Sorrow", "Big Quest (Disc 1)", "Big Quest (Disc 2)", "nn", "Pok\u00e9mon Emerald", "Zelda & Link"]


def names_xml(pairs):
    return ("<gameList>" + "".join(f"<game><path>./{f}</path><name>{html.escape(n)}</name></game>" for f, n in pairs if n) +
            "</gameList>").encode()


class TestOtherSystem(Base):
    """Left and Right in a game list: the list of the system before or after it (src/core/ui.c other_system)."""

    def setUp(self):
        super().setUp()
        self.gba, self.nes, self.snes = (os.path.join(self.games, "Roms", d) for d in ("gba", "nes", "snes"))
        for d, ext in ((self.gba, "gba"), (self.nes, "nes"), (self.snes, "sfc")):
            for i in range(30):
                touch(os.path.join(d, f"Game {i:02}.{ext}"), b"rom")
            touch(os.path.join(d, "Sub", f"Inside.{ext}"), b"rom")

    def play(self, script, settings=None):
        if settings:
            settings_file(self.games, settings)
        r = self.menu.go("waitall\nwait\n" + script + "quit\n", env={"PP_THEMES_DIR": THEMES_DIR})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        return r.stdout

    def same(self, a, b):
        self.assertTrue(self.pixels(a) == self.pixels(b), (a, b))

    def test_the_next_and_the_previous_list(self):
        """Each as opened from the home screen, round at the ends; B goes to the home screen on the system shown."""
        self.play("press A\nwait\nsnap gba\npress B\npress DOWN\nsnap home-nes\npress A\nwait\nsnap nes\npress B\n"
                    "press DOWN\npress A\nwait\nsnap snes\n")
        self.play("press A\nwait\npress RIGHT\nwait\nsnap r1\npress RIGHT\nwait\nsnap r2\npress RIGHT\nwait\nsnap r3\n"
                    "press LEFT\nwait\nsnap l1\npress LEFT\nwait\nsnap l2\npress B\nsnap home\n")
        for a, b in (("r1", "nes"), ("r2", "snes"), ("r3", "gba"), ("l1", "snes"), ("l2", "nes"), ("home", "home-nes")):
            self.same(a, b)
        self.assertEqual(len({self.pixels(n) for n in ("gba", "nes", "snes")}), 3)

    def test_each_list_keeps_its_game_and_starts_it(self):
        out = self.play("press A\nwait\npress DOWN\npress DOWN\nsnap was\npress RIGHT\nwait\npress DOWN\npress A\n"
                          "waitlog menu_back\npress LEFT\nwait\nsnap back\n")
        self.assertIn("rom=" + os.path.join(self.nes, "Game 00.nes"), out)
        self.same("was", "back")

    def test_from_a_folder_in_a_list(self):
        """To the other system's own list, and back to the top of this one's."""
        self.play("press A\nwait\nsnap top\npress A\nwait\npress RIGHT\nwait\nsnap next\npress LEFT\nwait\nsnap back\n"
                    "press B\npress DOWN\npress A\nwait\nsnap nes\n")
        self.same("next", "nes")
        self.same("back", "top")

    def test_l1_and_r1_still_page(self):
        self.play("press A\nwait\nsnap top\npress R1\nsnap page\npress L1\nsnap up\n")
        self.same("top", "up")
        self.assertFalse(self.pixels("top") == self.pixels("page"))

    def test_nothing_to_go_to_pages_as_l1_and_r1(self):
        """Single system mode, and a card with one system."""
        script = "snap top\npress RIGHT\nsnap right\npress LEFT\nsnap left\npress R1\nsnap r1\n"
        self.play(script, settings="focus=NES\n")
        self.same("right", "r1")
        self.same("left", "top")
        settings_file(self.games, "focus=off\n")
        shutil.rmtree(self.nes)
        shutil.rmtree(self.snes)
        self.play("press A\nwait\n" + script)
        self.same("right", "r1")
        self.same("left", "top")

    def test_a_theme_with_its_games_side_by_side_moves_along_them(self):
        """Cart's Shelf: Left and Right are its own; so are they in an empty folder, where no cart is drawn."""
        os.makedirs(os.path.join(self.gba, "Empty"))
        out = self.play("waittheme\npress A\nwait\nwaitshelf\npress RIGHT\nwaitshelf\npress RIGHT\nwaitshelf\npress A\n"
                          "waitlog menu_back\n", settings="theme=cart\ngame_list=shelf\n")
        self.assertIn("rom=" + os.path.join(self.gba, "Game 00.gba"), out)
        self.play("waittheme\npress A\nwait\nwaitshelf\npress A\nwait\nwaittheme\nsnap empty\npress RIGHT\nwait\n"
                    "waittheme\nsnap right\n")
        self.same("empty", "right")

    def test_a_theme_with_a_list(self):
        """Art Book Next: its background and chrome are the other system's too."""
        go = "press A\nwait\nwaittheme\n"
        self.play("waittheme\n" + go + "press B\nwaittheme\npress RIGHT\nwaittheme\n" + go + "snap nes\npress B\nwaittheme\n"
                    "snap home-nes\n", settings="theme=art-book-next\n")
        self.play("waittheme\n" + go + "press RIGHT\nwait\nwaittheme\nsnap right\npress B\nwaittheme\nsnap home\n")
        self.same("right", "nes")
        self.same("home", "home-nes")


class TestNames(Base):
    """The scraped names (src/features/names.h): every screen that names a game draws the very pixels it draws for files
    of those names, the games in the names' order; what starts is the game's own file."""

    def setUp(self):
        super().setUp()
        self.gba = os.path.join(self.games, "Roms", "gba")
        self.list = os.path.join(self.gba, "gamelist.xml")

    def card(self, named):
        """The games by their own names with their scraped ones, or as files of the names shown."""
        shutil.rmtree(self.games)
        for f in ([f for f, _ in NAMED] if named else [n + ".gba" for n in SHOWN]):
            touch(os.path.join(self.gba, f), b"rom")
            touch(os.path.join(self.gba, "Sub", f), b"rom")
        touch(self.list, names_xml(NAMED + [("Sub/" + f, n) for f, n in NAMED]) if named else b"<gameList></gameList>")

    def go(self, script, env=None, timeout=60):
        r = self.menu.go(script, env=env, timeout=timeout)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        return r.stdout

    def both(self, script, snaps, env=None):
        """script on both cards: each of snaps the same picture. The named card's log."""
        got = []
        for named in (False, True):
            self.card(named)
            out = self.go(script, env=env)
            got.append({n: self.pixels(n) for n in snaps})
        for n in snaps:
            self.assertTrue(got[0][n] == got[1][n], n)
        self.assertGreater(len({got[1][n] for n in snaps}), 1 if len(snaps) > 1 else 0)
        return out

    def test_the_list_and_a_folder_in_it(self):
        out = self.both("waitall\npress A\nwait\nsnap top\npress DOWN\npress DOWN\nsnap disc\npress R2\nsnap letter\n"
                        "press UP\npress UP\npress UP\npress UP\npress A\nwait\nsnap sub\nquit\n", ("top", "disc", "letter", "sub"))
        self.keep("disc", "76-names-list")
        self.assertRegex(out, r"names system=GBA state=made names=5 ms=\d+")
        self.assertRegex(out, r"names system=GBA state=read names=5 ms=\d+")  # Sub, from the index just written
        out = self.go("waitall\nquit\n")  # the next start: read back, nothing made
        self.assertNotIn("state=made", out)

    def test_the_game_started_is_its_own_file(self):
        self.card(True)
        for downs, (f, _) in enumerate(NAMED, 1):
            out = self.go("waitall\npress A\nwait\n" + "press DOWN\n" * downs + "press A\nwaitlog menu_back\nquit\n")
            self.assertIn("rom=" + os.path.join(self.gba, f), out)

    def test_pictures_stay_the_files(self):
        """A game's box art is found by its file's name, whatever it is shown as."""
        self.card(True)
        touch(os.path.join(self.gba, "boxart", "aa1.png"), b"x")
        out = self.go("waitall\nquit\n")
        self.assertRegex(out, r"media_index art=1 video=0 ")

    def test_recent_games(self):
        """The name at the game's exit is kept in its entry; a list read since has the last word, and an entry without a
        name takes it from there."""
        self.card(True)
        touch(os.path.join(self.tmp, "frame.screen"), ppsc(16, 12))
        env = {"FAKE_SWITCHER_FRAME": os.path.join(self.tmp, "frame.screen")}
        self.go("waitall\npress A\nwait\npress DOWN\npress A\nwaitlog menu_back\nquit\n", env=env)
        path = os.path.join(self.games, "PaperPlane", "recent", "recent.txt")
        with open(path, encoding="utf-8") as fh:
            text = fh.read()
        self.assertIn("\ntitle=Aria of Sorrow\n", text)
        view = "waitall\nwait\npress F\nwaitswitcher\nsnap %s\nquit\n"
        self.go(view % "kept")
        with open(path, "w", encoding="utf-8") as fh:
            fh.write(text.replace("title=Aria of Sorrow\n", ""))
        self.go(view % "from-list")
        self.assertTrue(self.pixels("kept") == self.pixels("from-list"))
        self.keep("kept", "77-names-recent")
        os.remove(self.list)  # no names any more: the file's, whatever the entry says
        with open(path, "w", encoding="utf-8") as fh:
            fh.write(text)
        self.go(view % "file")
        self.assertFalse(self.pixels("kept") == self.pixels("file"))

    def test_another_systems_folder_has_its_own_names(self):
        """A system's folders are one list, each game named by its own folder's gamelist.xml; Recent games too."""
        self.card(True)
        other = os.path.join(self.games, "Roms", "Game Boy Advance (GBA)")
        touch(os.path.join(other, "zz9 (USA).gba"), b"rom")
        touch(os.path.join(other, "gamelist.xml"), names_xml([("zz9 (USA).gba", "AAA First")]))
        touch(os.path.join(self.tmp, "frame.screen"), ppsc(16, 12))
        env = {"FAKE_SWITCHER_FRAME": os.path.join(self.tmp, "frame.screen")}
        out = self.go("waitall\npress A\nwait\npress DOWN\npress A\nwaitlog menu_back\nquit\n", env=env)
        self.assertIn("rom=" + os.path.join(other, "zz9 (USA).gba"), out)
        self.assertIn("names system=GBA state=made names=6 ", out)
        path = os.path.join(self.games, "PaperPlane", "recent", "recent.txt")
        with open(path, encoding="utf-8") as fh:
            text = fh.read()
        self.assertIn("\ntitle=AAA First\n", text)
        view = "waitall\nwait\npress F\nwaitswitcher\nsnap %s\nquit\n"
        self.go(view % "kept")
        with open(path, "w", encoding="utf-8") as fh:
            fh.write(text.replace("title=AAA First\n", ""))
        self.go(view % "from-list")
        self.assertTrue(self.pixels("kept") == self.pixels("from-list"))

    def test_the_old_folder_beside_the_own_one_has_an_index_of_its_own(self):
        shutil.rmtree(self.games)
        for folder, name in (("megadrive", "Own Name"), ("MD", "Old Name")):
            d = os.path.join(self.games, "Roms", folder)
            touch(os.path.join(d, folder + ".md"), b"rom")
            touch(os.path.join(d, "gamelist.xml"), names_xml([(folder + ".md", name)]))
        self.assertIn("names system=MD state=made names=2 ", self.go("waitall\nquit\n"))
        out = self.go("waitall\nquit\n")
        self.assertIn("names system=MD state=read names=2 ", out)
        self.assertNotIn("state=made", out)

    def test_the_resume_marker_keeps_the_name(self):
        self.card(True)
        self.go("waitall\npress A\nwait\npress DOWN\npress A\ningame down POWER\nsleep 2000\nquit\n", env={"FAKE_RA_MODE": "wait"})
        with open(os.path.join(self.games, "PaperPlane", "resume", "resume.txt"), encoding="utf-8") as fh:
            self.assertIn("\ntitle=Aria of Sorrow\n", fh.read())
        self.assertIn("resume_launch system=GBA", self.go("waitall\nwait\nquit\n"))


# ---- Box art and clips ----

HELPER = os.environ.get("PP_MEDIA_BIN", os.path.join(ROOT, "out", "host", "pp-media-host"))
MEDIA = os.environ.get("PP_TEST_MEDIA", os.path.join(ROOT, "out", "testmedia"))  # tests/make_test_media.sh
PANE = (412, 52, 300, 226)  # x, y, w, h: ui.c's art area, the preview's top half at 720x540 (layout.h)
ART_MID = (PANE[0] + PANE[2] // 2, PANE[1] + PANE[3] // 2)
COL_BG = (0x19, 0x14, 0x10)  # the background role (Hangar's 101419) as B, G, R: the art area has no fill of its own
# A stand-in helper that dies on its first picture, for the crash test.
CRASHING_HELPER = """#!/bin/sh
echo "R crashing"
while read -r line; do
  case "$line" in A*) kill -SEGV $$ ;; esac
done
"""
# Wraps the real helper, so that a stand-in RetroArch can check it has gone.
WRAP_HELPER = """#!/bin/sh
echo $$ > "$PAPERPLANE_RUN/media.pid"
exec "{helper}" "$@"
"""
# RetroArch stand-in that records whether the helper was still alive when the game started.
FAKE_RA_CHECKS_HELPER = """#!/bin/sh
if [ -f "$PAPERPLANE_RUN/media.pid" ] && kill -0 "$(cat "$PAPERPLANE_RUN/media.pid")" 2>/dev/null; then
  echo alive > "$PAPERPLANE_RUN/helper-at-launch"
else
  echo gone > "$PAPERPLANE_RUN/helper-at-launch"
fi
sleep 0.05
exit 0
"""


def png(path, w, h, rgba):
    """A one-colour PNG, written here so that the test knows every pixel."""
    raw = b"".join(b"\0" + bytes(rgba) * w for _ in range(h))

    def chunk(tag, body):
        return struct.pack(">I", len(body)) + tag + body + struct.pack(">I", zlib.crc32(tag + body))
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as fh:
        fh.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) +
                 chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


@linux(LINUX_HELPER)
@unittest.skipUnless(os.path.exists(HELPER), "no media helper built (make media-host)")
class TestMedia(Base):
    def setUp(self):
        super().setUp()
        self.gba = os.path.join(self.games, "Roms", "gba")
        for n in ("Advance Wars.gba", "Golden Sun.gba", "Metroid.gba", "Zelda.gba"):
            touch(os.path.join(self.gba, n))
        wrap = os.path.join(self.run_dir, "helper")
        with open(wrap, "w") as fh:
            fh.write(WRAP_HELPER.format(helper=os.path.abspath(HELPER)))
        os.chmod(wrap, 0o755)
        self.env = {"PP_MEDIA_HELPER": wrap}

    def go(self, script, env=None, timeout=30):
        e = dict(self.env)
        e.update(env or {})
        return self.menu.go(script, env=e, timeout=timeout)

    def events(self, stdout):
        return [line.split()[1] for line in stdout.splitlines() if len(line.split()) > 1]

    def times(self, stdout, event):
        return [int(line.split()[0]) for line in stdout.splitlines()
                if len(line.split()) > 1 and line.split()[1] == event]

    def px(self, name, x, y):
        p = self.pixels(name)
        i = (y * 720 + x) * 4
        return tuple(p[i:i + 3])

    def media(self, name):
        path = os.path.join(MEDIA, name)
        if not os.path.exists(path):
            self.skipTest(f"{path} missing: run tests/make_test_media.sh")
        return path

    def settings(self, text):
        touch(os.path.join(self.games, "PaperPlane", "settings.txt"), text.encode())

    # The order of the list is: Advance Wars, Golden Sun, Metroid, Zelda.

    def test_game_picture_and_mix(self):
        """Game picture: a mix is the background, the box at its lower left and the logo above; nothing stands
        in for a picture a game does not have; the pictures' folders are no games."""
        red, green, blue = (0xE0, 0x30, 0x20, 0xFF), (0x20, 0xC0, 0x30, 0xFF), (0x20, 0x40, 0xE0, 0xFF)
        png(os.path.join(self.gba, "screenshots", "Advance Wars.png"), 240, 160, red)
        png(os.path.join(self.gba, "box3d", "Advance Wars.png"), 100, 200, green)
        png(os.path.join(self.gba, "logos", "Advance Wars.png"), 200, 50, blue)
        png(os.path.join(self.gba, "titles", "Golden Sun.png"), 240, 160, blue)
        script = "waitall\npress A\nwait\nwaitart\nsnap aw\npress DOWN\nwait\nsleep 300\nsnap gs\nquit\n"
        self.settings("game_picture=mix-screenshot\n")
        r = self.go(script)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.keep("aw", "72-art-mix")
        bgr = [(c[2], c[1], c[0]) for c in (red, green, blue)]
        # The canvas is the art area, 300 x 226 from (413, 53): the background 264 x 176, the box 70 x 140, the logo 198 x 49.
        self.assertEqual(self.px("aw", 650, 200), bgr[0])
        self.assertEqual(self.px("aw", 440, 250), bgr[1])
        self.assertEqual(self.px("aw", 470, 160), bgr[1])  # the box over the background
        self.assertEqual(self.px("aw", 570, 70), bgr[2])
        self.assertEqual(self.px("aw", 420, 60), COL_BG)
        self.assertEqual(self.px("gs", *ART_MID), COL_BG)  # a title screen only: nothing of this mix
        self.assertNotIn("\x1f", r.stdout)
        # With a title screen: no logo, the background as large, the box smaller over its left edge.
        png(os.path.join(self.gba, "titles", "Advance Wars.png"), 240, 160, red)
        self.settings("game_picture=mix-title\n")
        r = self.go(script)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        seen = self.pixels("aw")
        at = {c: [(i // 4 % 720, i // 4 // 720) for i in range(0, len(seen), 4) if tuple(seen[i:i + 3]) == c] for c in bgr}
        self.assertEqual(at[bgr[2]], [])
        left = {c: min(x for x, _ in at[c]) for c in bgr[:2]}
        right = {c: max(x for x, _ in at[c]) for c in bgr[:2]}
        self.assertTrue(left[bgr[1]] < left[bgr[0]] < right[bgr[1]] < right[bgr[0]], (left, right))
        self.assertGreater(right[bgr[0]] - left[bgr[0]], 250)
        self.assertLess(right[bgr[1]] - left[bgr[1]], 95)
        self.settings("game_picture=logo\n")
        r = self.go(script)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(self.px("aw", *ART_MID), bgr[2])
        self.assertEqual(self.px("gs", *ART_MID), COL_BG)  # no logo: nothing, though it has a title screen

    def test_a_mix_leaves_a_missing_piece_s_place_empty(self):
        """Every piece where it is in the whole mix, whichever of the others the game has; the box art is no 3D box."""
        files = {"screenshots": ((240, 160), (0xE0, 0x30, 0x20, 0xFF)), "box3d": ((100, 200), (0x20, 0xC0, 0x30, 0xFF)),
                 "logos": ((200, 50), (0x20, 0x40, 0xE0, 0xFF))}
        at = {"screenshots": (650, 200), "box3d": (440, 250), "logos": (570, 70)}
        png(os.path.join(self.gba, "boxart", "Advance Wars.png"), 100, 200, (0xF0, 0xF0, 0x10, 0xFF))
        png(os.path.join(self.gba, "titles", "Advance Wars.png"), 240, 160, (0xF0, 0xF0, 0x10, 0xFF))
        self.settings("game_picture=mix-screenshot\n")
        for gone in files:
            for folder, ((w, h), c) in files.items():
                p = os.path.join(self.gba, folder, "Advance Wars.png")
                if folder != gone:
                    png(p, w, h, c)
                elif os.path.exists(p):
                    os.remove(p)
            r = self.go("waitall\npress A\nwait\nwaitart\nsnap aw\nquit\n")
            self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
            for folder, (_, c) in files.items():
                self.assertEqual(self.px("aw", *at[folder]), COL_BG if folder == gone else (c[2], c[1], c[0]), (gone, folder))

    def test_box_art_ignores_the_other_pictures(self):
        """Box art, the default: a folder with only other pictures has no art area, as before there were others."""
        self.go("waitall\npress A\nwait\nsnap without\nquit\n")
        png(os.path.join(self.gba, "screenshots", "Advance Wars.png"), 240, 160, (0xE0, 0x30, 0x20, 0xFF))
        r = self.go("waitall\npress A\nwait\nsleep 300\nsnap with\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(self.pixels("with"), self.pixels("without"))

    def test_a_mix_with_a_damaged_part_shows_the_rest(self):
        png(os.path.join(self.gba, "screenshots", "Advance Wars.png"), 240, 160, (0xE0, 0x30, 0x20, 0xFF))
        touch(os.path.join(self.gba, "box3d", "Advance Wars.png"), b"not a picture")
        self.settings("game_picture=mix-screenshot\n")
        r = self.go("waitall\npress A\nwait\nwaitart\nsnap aw\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(self.px("aw", 650, 200), (0x20, 0x30, 0xE0))

    def test_preview_video_delay(self):
        touch(os.path.join(self.gba, "video", "Advance Wars.mp4"), b"x")
        for text, ms in (("", 800), ("video_delay_ms=3000\n", 3000)):
            self.settings(text)
            r = self.go("waitall\npress A\nwait\nwaitlog video_armed\nquit\n")
            self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
            at, due = re.search(r" video_armed index=0 at=(\d+) due=(\d+)", r.stdout).groups()
            self.assertEqual(int(due) - int(at), ms)

    def test_art_png_jpg_hidden_folders_and_layout(self):
        png(os.path.join(self.gba, "boxart", "Advance Wars.png"), 200, 300, (0xE0, 0x30, 0x20, 0xFF))
        shutil.copy(self.media("art-blue.jpg"), os.path.join(self.gba, "boxart", "Golden Sun.jpg"))
        r = self.go("waitall\npress A\nwait\nwaitart\nsnap aw\npress DOWN\nwaitart\nsnap gs\npress DOWN\nsleep 300\n"
                    "snap none\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.keep("aw", "70-art-png")
        self.keep("gs", "71-art-jpg")
        self.keep("none", "72-art-none")
        # 200 x 300 fits 300 x 226 as 151 x 226, centred: red in the middle, the screen's background at the area's
        # edge (the one-line footer leaves the list 452 px; the area its top half).
        self.assertEqual(self.px("aw", *ART_MID), (0x20, 0x30, 0xE0))
        self.assertEqual(self.px("aw", 413, 53), COL_BG)
        b, g, rr = self.px("gs", *ART_MID)  # JPEG: near 0x2040E0
        self.assertTrue(b > 0xC0 and rr < 0x40 and abs(g - 0x40) < 0x20, (b, g, rr))
        # No art for Metroid: the empty area.
        self.assertEqual(self.px("none", *ART_MID), COL_BG)
        # The boxart folder is not a game.
        self.assertIn("folder_read items=4 ", r.stdout)
        self.assertRegex(r.stdout, r"media_index art=2 video=0 dirs=0x1 ")
        self.assertIn("art_first decode_ms=", r.stdout)

    def test_art_read_once_with_other_layouts_between(self):
        """Show menu controls Off: Settings has no footer, Pixel's list has one, so another art area. Back in the list, the
        picture is still the one read."""
        png(os.path.join(self.gba, "boxart", "Advance Wars.png"), 200, 300, (0xE0, 0x30, 0x20, 0xFF))
        self.settings("theme=pixel\nmenu_controls=off\n")
        r = self.go("waitall\npress A\nwait\nwaitart\npress START\nsnap settings\npress START\nsleep 300\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("art_stats decoded=1 ", r.stdout)

    def test_pictures_and_clips_another_system_scraped(self):
        """images/ and videos/ as EmulationStation fills them, also for a game in a folder below; they are no folders of
        games, and nothing in them changes."""
        red, green, blue = (0xE0, 0x30, 0x20, 0xFF), (0x20, 0xC0, 0x30, 0xFF), (0x20, 0x40, 0xE0, 0xFF)
        images = os.path.join(self.gba, "images")
        touch(os.path.join(self.gba, "Hacks", "Metroid Hack.gba"))
        png(os.path.join(images, "Advance Wars-thumb.png"), 200, 300, red)
        png(os.path.join(images, "Advance Wars-image.png"), 240, 160, green)
        png(os.path.join(images, "Metroid Hack-thumb.png"), 200, 300, blue)
        png(os.path.join(images, "Zelda-cartridge.png"), 200, 300, blue)
        os.makedirs(os.path.join(self.gba, "videos"))
        shutil.copy(self.media("clip-320x240.mp4"), os.path.join(self.gba, "videos", "Golden Sun-video.mp4"))
        tree = lambda: sorted(os.path.join(d, f) for d, _, fs in os.walk(self.gba) for f in fs)  # noqa: E731
        before = tree()
        # Hacks, Advance Wars, Golden Sun, Metroid, Zelda.
        r = self.go("waitall\npress A\nwait\npress DOWN\nwaitart\nsnap aw\npress DOWN\nwaitclip\nsnap gs\npress UP\npress UP\n"
                    "press A\nwait\nwaitart\nsnap hack\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertRegex(r.stdout, r"folder_read items=5 ms=\d+ path=\S+/gba\n")
        self.assertRegex(r.stdout, r"media_index art=1 video=1 dirs=0xc00 ms=\d+ path=\S+/gba\n")
        self.assertRegex(r.stdout, r"media_index art=1 video=0 dirs=0xc00 ms=\d+ path=\S+/gba/Hacks\n")
        self.assertEqual(len(re.findall(r" folder_read .*/gba/Hacks\n", r.stdout)), 1)  # its system was read before it
        self.assertEqual(self.px("aw", *ART_MID), (red[2], red[1], red[0]))
        self.assertNotEqual(self.px("gs", *ART_MID), COL_BG)
        self.assertEqual(self.px("hack", *ART_MID), (blue[2], blue[1], blue[0]))
        self.settings("game_picture=screenshot\n")
        r = self.go("waitall\npress A\nwait\npress DOWN\nwaitart\nsnap aw\npress UP\npress A\nwait\nwaitworker\nsnap hack\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(self.px("aw", *ART_MID), (green[2], green[1], green[0]))
        self.assertEqual(self.px("hack", *ART_MID), COL_BG)  # none: nothing stands in
        self.assertEqual(tree(), before)

    def test_a_game_the_search_finds_shows_its_picture(self):
        """In a folder below its system's, whose images/ has the picture."""
        blue = (0x20, 0x40, 0xE0, 0xFF)
        touch(os.path.join(self.gba, "Hacks", "Metroid Hack.gba"))
        png(os.path.join(self.gba, "images", "Metroid Hack-thumb.png"), 200, 300, blue)
        r = self.go("waitall\npress X\nwait\nwaitworker\n" + TestSearch.typed("metroid hack")[0] +
                    "press START\nwaitart\nsnap found\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(self.px("found", *ART_MID), (blue[2], blue[1], blue[0]))

    def test_imgs_after_the_other_places(self):
        red, green, blue = (0xE0, 0x30, 0x20, 0xFF), (0x20, 0xC0, 0x30, 0xFF), (0x20, 0x40, 0xE0, 0xFF)
        for folder, name, c in (("Imgs", "Advance Wars", red), ("Imgs", "Golden Sun", red), ("images", "Golden Sun-thumb", green),
                                ("Imgs", "Metroid", red), ("images", "Metroid-thumb", green), ("boxart", "Metroid", blue)):
            png(os.path.join(self.gba, folder, name + ".png"), 200, 300, c)
        r = self.go("waitall\npress A\nwait\nwaitart\nsnap aw\npress DOWN\nwaitart\nsnap gs\npress DOWN\nwaitart\nsnap me\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("folder_read items=4 ", r.stdout)
        for snap, c in (("aw", red), ("gs", green), ("me", blue)):
            self.assertEqual(self.px(snap, *ART_MID), (c[2], c[1], c[0]), snap)

    RED, GREEN, BLUE = (0xE0, 0x30, 0x20, 0xFF), (0x20, 0xC0, 0x30, 0xFF), (0x20, 0x40, 0xE0, 0xFF)

    def shows(self, name, colour):
        self.assertEqual(self.px(name, *ART_MID), (colour[2], colour[1], colour[0]), name)

    def test_pictures_and_clips_kept_apart_from_the_games(self):
        """ES-DE/downloaded_media/<system>/<kind>, the game's own folder again below it. A system with nothing else has the
        art area, also for a game without a picture; ES-DE's place comes before downloaded_media/, and nothing changes."""
        touch(os.path.join(self.gba, "Hacks", "Metroid Hack.gba"))
        tree = os.path.join(self.games, "ES-DE", "downloaded_media", "gba")
        png(os.path.join(tree, "covers", "Advance Wars.png"), 200, 300, self.RED)
        png(os.path.join(tree, "screenshots", "Advance Wars.png"), 240, 160, self.GREEN)
        png(os.path.join(tree, "covers", "Hacks", "Metroid Hack.png"), 200, 300, self.BLUE)
        png(os.path.join(tree, "covers", "Metroid Hack.png"), 200, 300, self.RED)
        png(os.path.join(self.games, "downloaded_media", "gba", "covers", "Zelda.png"), 200, 300, self.BLUE)
        os.makedirs(os.path.join(tree, "videos"))
        shutil.copy(self.media("clip-320x240.mp4"), os.path.join(tree, "videos", "Golden Sun.mp4"))
        paths = lambda: (os.path.join(d, f) for top in ("ES-DE", "downloaded_media")  # noqa: E731
                         for d, _, fs in os.walk(os.path.join(self.games, top)) for f in fs)
        files = lambda: sorted((p, os.stat(p).st_mtime_ns) for p in paths())  # noqa: E731
        before = files()
        # Hacks, Advance Wars, Golden Sun, Metroid, Zelda.
        r = self.go("waitall\npress A\nwait\npress DOWN\nwaitart\nsnap aw\npress DOWN\nwaitclip\nsnap gs\npress DOWN\npress DOWN\n"
                    "waitworker\nsnap zelda\n" + "press UP\n" * 4 + "press A\nwait\nwaitart\nsnap hack\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertRegex(r.stdout, r"media_index art=1 video=1 dirs=0x4a000 ms=\d+ path=\S+/gba\n")
        self.assertRegex(r.stdout, r"media_index art=1 video=0 dirs=0x4a000 ms=\d+ path=\S+/gba/Hacks\n")
        self.shows("aw", self.RED)
        self.assertNotEqual(self.px("gs", *ART_MID), COL_BG)
        self.assertEqual(self.px("zelda", *ART_MID), COL_BG)
        self.assertEqual(self.px("zelda", 600, 52 + 4 * 34 + 5), COL_BG)  # the selected row ends before the art area
        self.shows("hack", self.BLUE)
        self.settings("game_picture=screenshot\n")
        r = self.go("waitall\npress A\nwait\npress DOWN\nwaitart\nsnap aw\nquit\n")
        self.shows("aw", self.GREEN)
        self.assertEqual(files(), before)

    def test_the_search_finds_a_game_by_its_name_kept_apart(self):
        """ES-DE/gamelists/<system>/gamelist.xml names the games found as the folder's own gamelist.xml would, and
        ES-DE/downloaded_media has their pictures."""
        touch(os.path.join(self.gba, "Hacks", "zz9.gba"))
        media = os.path.join(self.games, "ES-DE", "downloaded_media", "gba")
        png(os.path.join(media, "covers", "Hacks", "zz9.png"), 200, 300, self.RED)
        script = ("waitall\npress X\nwait\nwaitworker\n" + TestSearch.typed("zulu")[0] +
                  "press START\nwaitart\nwaitinfo\nsnap found\npress A\nwaitlog menu_back\nquit\n")
        names, seen = names_xml([("Hacks/zz9.gba", "Zulu Quest")]), []
        for path in (os.path.join(self.gba, "gamelist.xml"), os.path.join(self.games, "ES-DE", "gamelists", "gba", "gamelist.xml")):
            touch(path, names)
            r = self.go(script)
            self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
            self.assertRegex(r.stdout, r" game_launch system=GBA .*/gba/Hacks/zz9\.gba")
            self.shows("found", self.RED)
            seen.append(self.pixels("found"))
            os.remove(path)
        self.assertEqual(*seen)

    def test_what_is_beside_the_games_comes_before_what_is_kept_apart(self):
        covers = os.path.join(self.games, "downloaded_media", "gba", "covers")
        for n in ("Advance Wars", "Golden Sun", "Metroid"):
            png(os.path.join(covers, n + ".png"), 200, 300, self.RED)
        png(os.path.join(self.gba, "boxart", "Advance Wars.jpeg.png"), 200, 300, self.GREEN)  # another game's
        png(os.path.join(self.gba, "boxart", "Golden Sun.png"), 200, 300, self.GREEN)
        png(os.path.join(self.gba, "images", "Metroid-thumb.png"), 200, 300, self.BLUE)
        r = self.go("waitall\npress A\nwait\nwaitart\nsnap aw\npress DOWN\nwaitart\nsnap gs\npress DOWN\nwaitart\nsnap me\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        for snap, c in (("aw", self.RED), ("gs", self.GREEN), ("me", self.BLUE)):
            self.shows(snap, c)

    def test_each_folder_of_a_system_has_its_own_name_in_the_tree(self):
        other = os.path.join(self.games, "Roms", "Game Boy Advance (GBA)")
        touch(os.path.join(other, "Advance Wars.gba"))
        touch(os.path.join(other, "Other.gba"))
        media = os.path.join(self.games, "ES-DE", "downloaded_media")
        png(os.path.join(media, "gba", "covers", "Other.png"), 200, 300, self.RED)
        png(os.path.join(media, "gba", "covers", "Zelda.png"), 200, 300, self.RED)
        png(os.path.join(media, "Game Boy Advance (GBA)", "covers", "Other.png"), 200, 300, self.BLUE)
        # Advance Wars twice, Golden Sun, Metroid, Other, Zelda.
        r = self.go("waitall\npress A\nwait\n" + "press DOWN\n" * 4 + "waitart\nsnap other\npress DOWN\nwaitart\nsnap zelda\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertRegex(r.stdout, r"media_index art=2 video=0 ")
        self.shows("other", self.BLUE)
        self.shows("zelda", self.RED)

    def test_the_tree_is_looked_for_once(self):
        """Without one, no folder read after the first looks for it: one that comes meanwhile stays unseen."""
        touch(os.path.join(self.gba, "Hacks", "Metroid Hack.gba"))
        touch(os.path.join(self.games, "Roms", "snes", "A.sfc"))
        new = os.path.join(self.tmp, "new")
        png(os.path.join(new, "gba", "covers", "Hacks", "Metroid Hack.png"), 200, 300, self.RED)
        r = self.go(f"waitall\nrun mv {new} {self.games}/downloaded_media\n"
                    "press A\nwait\npress A\nwait\nwaitworker\nsnap hacks\nquit\n", env={"pp_testlog": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(re.findall(r" media_tree (.*)\n", r.stdout), ["media= texts="])
        self.assertEqual(len(re.findall(r" folder_read ", r.stdout)), 3)
        self.assertNotIn(" media_index ", r.stdout)
        self.assertEqual(self.px("hacks", *ART_MID), COL_BG)

    @linux(LINUX_FS)
    def test_a_tree_changed_in_files_renews_its_lists(self):
        """A picture deleted there, then the whole tree: the list open behind Settings, and no list of another system."""
        touch(os.path.join(self.games, "Roms", "snes", "A.sfc"))
        covers = os.path.join(self.games, "ES-DE", "downloaded_media", "gba", "covers")
        png(os.path.join(covers, "Advance Wars.png"), 200, 300, self.RED)
        png(os.path.join(covers, "Golden Sun.png"), 200, 300, self.BLUE)
        os.makedirs(os.path.join(self.games, "Bios"), exist_ok=True)
        # Files: GAMES's top is Bios, ES-DE, PaperPlane, Roms, ...
        into = "press START\npress L1\n" + "press UP\n" * 4 + "press A\nwaitfiles\npress DOWN\n"
        delete = "press Y\n" + "press DOWN\n" * 3 + "press A\npress A\nwaitfiles\nwaitall\nwaitworker\npress START\n"
        r = self.go("waitall\npress A\nwait\nwaitart\nsnap before\n" + into + "press A\nwaitfiles\n" * 4 + delete +
                    "press B\nwaitfiles\n" * 5 + "press B\nwait\nwaitall\nwaitworker\nsnap one\npress DOWN\nwaitart\nsnap other\n"
                    "quit\n", env={"pp_testlog": "1"}, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("files_delete path=ES-DE/downloaded_media/gba/covers/Advance Wars.png ", r.stdout)
        after = r.stdout[r.stdout.index("files_delete"):]
        self.assertEqual(re.findall(r" folder_read .*/Roms/(\S+)\n", after), ["gba"])
        self.assertRegex(after, r" media_index art=1 ")
        self.shows("before", self.RED)
        self.assertEqual(self.px("one", *ART_MID), COL_BG)
        self.shows("other", self.BLUE)
        r = self.go("waitall\npress A\nwait\npress DOWN\nwaitart\n" + into + delete +
                    "press B\nwaitfiles\npress B\nwait\nwaitall\nwaitworker\nsnap none\nquit\n",
                    env={"pp_testlog": "1"}, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("files_delete path=ES-DE ", r.stdout)
        self.assertEqual([m == "media= texts=" for m in re.findall(r" media_tree (.*)\n", r.stdout)], [False, True])
        self.assertNotIn(" media_index ", r.stdout[r.stdout.index("files_delete"):])
        self.assertNotEqual(self.px("none", 600, 52 + 34 + 5), COL_BG)  # no art area: the selected row goes across

    @linux(LINUX_FS)
    def test_a_tree_copied_in_files_is_found(self):
        png(os.path.join(self.games, "Inbox", "downloaded_media", "gba", "covers", "Advance Wars.png"), 200, 300, self.RED)
        os.makedirs(os.path.join(self.games, "Bios"), exist_ok=True)
        # Files: GAMES's top is Bios, Inbox, ...; downloaded_media copied from Inbox to the top.
        r = self.go("waitall\npress A\nwait\npress START\npress L1\n" + "press UP\n" * 4 + "press A\nwaitfiles\npress DOWN\npress A\nwaitfiles\n"
                    "press Y\npress A\npress B\nwaitfiles\npress START\nwaitfiles\nwaitall\nwaitworker\n"
                    "press B\nwaitfiles\npress B\nwait\nwaitart\nsnap after\nquit\n", timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("files_copy path=Inbox/downloaded_media to= name=downloaded_media ", r.stdout)
        self.shows("after", self.RED)

    @linux(LINUX_FS)
    def test_a_picture_deleted_in_files_is_gone_in_the_folder_below(self):
        """The list open behind Settings is a folder's whose pictures are in the system's images/."""
        blue = (0x20, 0x40, 0xE0, 0xFF)
        touch(os.path.join(self.gba, "Hacks", "Metroid Hack.gba"))
        png(os.path.join(self.gba, "images", "Metroid Hack-thumb.png"), 200, 300, blue)
        os.makedirs(os.path.join(self.games, "Bios"), exist_ok=True)
        # Files: GAMES's top (Bios, PaperPlane, Roms, ...), Roms/gba: Hacks, images.
        r = self.go("waitall\npress A\nwait\npress A\nwait\nwaitart\nsnap before\npress START\npress L1\n" + "press UP\n" * 4 +
                    "press A\nwaitfiles\npress DOWN\npress DOWN\npress A\nwaitfiles\n" + roms_to("GBA") + "press A\nwaitfiles\n"
                    "press DOWN\npress A\nwaitfiles\npress Y\n" + "press DOWN\n" * 3 + "press A\npress A\nwaitfiles\n"
                    "waitall\nwaitworker\n" + "press START\n" + "press B\nwaitfiles\n" * 4 +
                    "press B\nwait\nsnap after\nquit\n", timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("files_delete path=Roms/gba/images/Metroid Hack-thumb.png ", r.stdout)
        self.assertEqual(self.px("before", *ART_MID), (blue[2], blue[1], blue[0]))
        self.assertEqual(self.px("after", *ART_MID), COL_BG)
        self.assertNotRegex(r.stdout[r.stdout.index("files_delete"):], r"media_index art=1")

    def read_after_a_change(self, change):
        """With the folder Hacks open behind Settings, change (a shell command) and then a game in it deleted in Files; Hacks is
        read before its system. What was read from then on ((folder, its media_index art or None), in order), and the list's art."""
        hacks = os.path.join(self.gba, "Hacks")
        for n in ("Metroid Hack.gba", "0.gba"):
            touch(os.path.join(hacks, n))
        os.makedirs(os.path.join(self.games, "Bios"), exist_ok=True)
        hold = os.path.join(self.tmp, "hold")
        # Files: GAMES's top (Bios, PaperPlane, Roms, ...), Roms/gba: boxart where it is, Hacks; there boxart, 0.gba.
        down = [("press DOWN\n" * os.path.isdir(os.path.join(d, "boxart"))) for d in (self.gba, hacks)]
        r = self.go(f"waitall\npress A\nwait\npress A\nwait\npress DOWN\nwaitworker\nrun {change}\nrun touch {hold}\n"
                    "press START\npress L1\n" + "press UP\n" * 4 + "press A\nwaitfiles\npress DOWN\npress DOWN\npress A\nwaitfiles\n" +
                    roms_to("GBA") + "press A\nwaitfiles\n" + down[0] + "press A\nwaitfiles\n" + down[1] + "press Y\n" +
                    "press DOWN\n" * 3 +
                    f"press A\npress A\nwaitfiles\nrun rm {hold}\nwaitall\nwaitworker\n" + "press START\n" +
                    "press B\nwaitfiles\n" * 4 + "press B\nwait\nwaitall\nwaitworker\nwaitart\nsnap after\nquit\n",
                    env={"PP_FAKE_WORKER_HOLD": hold}, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("files_delete path=Roms/gba/Hacks/0.gba ", r.stdout)
        read = []
        for event, art, path in re.findall(r" (folder_read|media_index)(?: art=(\d+))? [^\n]* path=\S+/Roms/(\S+)\n",
                                           r.stdout[r.stdout.index("files_delete"):]):
            if event == "folder_read":
                read.append((path, None))
            else:
                read[-1] = (path, int(art))
        return read, self.px("after", *ART_MID)

    @linux(LINUX_FS)
    def test_a_folder_read_before_its_system_gets_the_pictures_there(self):
        blue = (0x20, 0x40, 0xE0, 0xFF)
        new = os.path.join(self.tmp, "new")
        png(os.path.join(new, "Metroid Hack-thumb.png"), 200, 300, blue)
        read, seen = self.read_after_a_change(f"mv {new} {self.gba}/images")
        self.assertEqual(read, [("gba/Hacks", None), ("gba", 0), ("gba/Hacks", 1)])
        self.assertEqual(seen, (blue[2], blue[1], blue[0]))

    @linux(LINUX_FS)
    def test_a_folder_to_be_read_again_waits_for_the_games_found(self):
        """Hacks read before its system while the search shows its games: the game selected stays. Read again from the
        keyboard, its game is found with its picture."""
        blue = (0x20, 0x40, 0xE0, 0xFF)
        hacks, hold, new = os.path.join(self.gba, "Hacks"), os.path.join(self.tmp, "hold"), os.path.join(self.tmp, "new")
        for n in ("Metroid Hack.gba", "0.gba"):
            touch(os.path.join(hacks, n))
        touch(os.path.join(self.games, "Roms", "nes", "Metroid.nes"))
        png(os.path.join(new, "Metroid Hack-thumb.png"), 200, 300, blue)
        os.makedirs(os.path.join(self.games, "Bios"), exist_ok=True)
        # As read_after_a_change, but the search is opened before anything is read. Found: gba's two, then the NES game.
        r = self.go(f"waitall\npress A\nwait\npress A\nwait\nwaitworker\nrun mv {new} {self.gba}/images\nrun touch {hold}\n"
                    "press START\npress L1\n" + "press UP\n" * 4 + "press A\nwaitfiles\npress DOWN\npress DOWN\npress A\nwaitfiles\n" +
                    roms_to("GBA") + "press A\nwaitfiles\npress A\nwaitfiles\npress Y\n" + "press DOWN\n" * 3 +
                    "press A\npress A\nwaitfiles\npress START\n" + "press B\nwaitfiles\n" * 4 + "press B\npress X\n" +
                    TestSearch.typed("metroid")[0] + f"press START\nrun rm {hold}\nwaitall\nwaitworker\npress A\nwaitlog menu_back\n"
                    "press B\nwaitlog media_index art=1\nwaitworker\npress START\npress DOWN\nwaitart\nsnap after\npress A\n"
                    "waitlog menu_back\nquit\n", env={"PP_FAKE_WORKER_HOLD": hold}, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        seen = r.stdout[r.stdout.index("files_delete"):]
        self.assertEqual(re.findall(r" folder_read .*/Roms/(\S+)\n| (game_launch system=\w+)", seen),
                         [("gba/Hacks", ""), ("gba", ""), ("", "game_launch system=NES"), ("gba/Hacks", ""),
                          ("", "game_launch system=GBA")])
        self.assertEqual(self.px("after", *ART_MID), (blue[2], blue[1], blue[0]))

    @linux(LINUX_FS)
    def test_a_folder_of_our_own_layout_is_read_once(self):
        """Read before its system, and nothing in the system's folder is for it."""
        red = (0xE0, 0x30, 0x20, 0xFF)
        png(os.path.join(self.gba, "boxart", "Zelda.png"), 200, 300, red)
        png(os.path.join(self.gba, "Hacks", "boxart", "Metroid Hack.png"), 200, 300, red)
        read, seen = self.read_after_a_change("true")
        self.assertEqual(read, [("gba/Hacks", 1), ("gba", 1)])
        self.assertEqual(seen, (red[2], red[1], red[0]))

    def test_fallback_order_and_alpha(self):
        png(os.path.join(self.gba, "boxart", "Advance Wars.png"), 100, 100, (0xE0, 0x30, 0x20, 0xFF))
        png(os.path.join(self.gba, ".media", "Advance Wars.png"), 100, 100, (0x20, 0xE0, 0x30, 0xFF))  # .media wins
        png(os.path.join(self.gba, ".media", "Golden Sun.png"), 100, 100, (0xFF, 0xFF, 0xFF, 0x80))   # half see-through
        r = self.go("waitall\npress A\nwait\nwaitart\nsnap aw\npress DOWN\nwaitart\nsnap gs\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(self.px("aw", *ART_MID), (0x20, 0x30, 0xE0))
        # White at alpha 128 over the screen's background (the scaler may round alpha by one).
        want = tuple((0xFF * 128 + c * 127 + 127) // 255 for c in COL_BG)
        got = self.px("gs", *ART_MID)
        self.assertTrue(all(abs(a - b) <= 2 for a, b in zip(got, want)), (got, want))
        self.keep("gs", "73-art-hidden-alpha")

    def test_no_media_folders_no_art_area_and_no_helper(self):
        r = self.go("waitall\npress A\nwait\nsleep 1200\nsnap list\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotIn("media_helper_start", r.stdout)
        self.assertNotIn("media_index", r.stdout)
        # Same screen as without media: the list's highlight runs to the right edge.
        self.assertEqual(self.px("list", 600, 52 + 5), bgr(ACCENTS["green"]))

    def test_nothing_media_before_the_first_frame(self):
        png(os.path.join(self.gba, "boxart", "Advance Wars.png"), 20, 20, (1, 2, 3, 255))
        os.makedirs(os.path.join(self.gba, "video"))
        shutil.copy(self.media("clip-320x240.mp4"), os.path.join(self.gba, "video", "Advance Wars.mp4"))
        r = self.go("waitall\npress A\nwait\nwaitart\nwaitclip\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        ev = self.events(r.stdout)
        first = ev.index("first_frame")
        media_events = [i for i, e in enumerate(ev) if e.startswith(("media", "art_", "video_"))]
        self.assertTrue(media_events, r.stdout)
        self.assertGreater(min(media_events), first)
        # The helper waits for a game list with media in it: after the folders are known.
        self.assertGreater(ev.index("media_helper_start"), ev.index("systems_ready"))
        # And in the source: main() up to the first frame names nothing of box art or clips.
        src = open(os.path.join(ROOT, "src", "core", "main.c")).read()
        prelude = src[src.index("int main(void)"):src.index("uint64_t t_first = pp_now_ms();")]
        for word in ("media", "video", "art", "helper"):
            self.assertNotIn(word, prelude.lower().replace("start", ""), word)
        ui = open(os.path.join(ROOT, "src", "core", "ui.c")).read()
        ff = ui[ui.index("void pp_ui_first_frame(void)"):]
        ff = ff[:ff.index("}\n") + 2]
        self.assertNotIn("art", ff.replace("start", ""))
        self.assertNotIn("media", ff)

    def test_dwell_cancel_and_quick_scroll(self):
        os.makedirs(os.path.join(self.gba, "video"))
        for n in ("Advance Wars", "Golden Sun", "Metroid", "Zelda"):
            shutil.copy(self.media("clip-320x240.mp4"), os.path.join(self.gba, "video", n + ".mp4"))
        # Through all four at 150 ms a step: no clip starts. Then rest on Zelda: it starts after
        # the dwell. Then Up: it stops at once.
        script = ("waitall\npress A\nwait\nsleep 150\n" + "press DOWN\nsleep 150\n" * 3 +
                  "waitclip\nsnap clip\npress UP\nsnap after\nwaitlog video_stats gen=1\nquit\n")
        r = self.go(script)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.keep("clip", "74-clip-playing")
        asks = [line for line in r.stdout.splitlines() if " video_ask " in line]
        self.assertEqual(len(asks), 1, r.stdout)
        self.assertIn("Zelda.mp4", asks[0])
        ask_at = self.times(r.stdout, "video_ask")[0]
        self.assertIn("video_first_frame", r.stdout)
        self.assertRegex(r.stdout, r"video_open \d+ 300 225 3000 h264 aac on")
        # The clip's picture is in the area: testsrc2 is colourful, not the background.
        self.assertNotEqual(self.px("clip", *ART_MID), COL_BG)
        # Stopped on the key: the helper's stats say why, and the area is empty again.
        self.assertRegex(r.stdout, r"video_stats gen=1 shown=\d+ .*why=stop")
        self.assertEqual(self.px("after", *ART_MID), COL_BG)
        stop_at = [int(line.split()[0]) for line in r.stdout.splitlines() if " video_stats " in line][0]
        self.assertGreaterEqual(stop_at, ask_at)
        # Four games rested on, four dwells started, three cancelled by the next key.
        self.assertEqual(r.stdout.count(" video_armed "), 5, r.stdout)

    def test_dwell_is_800_ms_after_the_last_key(self):
        os.makedirs(os.path.join(self.gba, "video"))
        shutil.copy(self.media("clip-320x240.mp4"), os.path.join(self.gba, "video", "Golden Sun.mp4"))
        r = self.go("waitall\npress A\nwait\nsleep 200\npress DOWN\nwaitclip\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        ask = self.times(r.stdout, "video_ask")[0]
        armed = re.findall(r" video_armed index=\d+ at=(\d+) due=(\d+)", r.stdout)
        at, due = map(int, armed[-1])
        self.assertEqual(due - at, 800)
        self.assertGreaterEqual(ask, due)

    def test_helper_gone_before_the_game_and_back_after(self):
        png(os.path.join(self.gba, "boxart", "Advance Wars.png"), 20, 20, (1, 2, 3, 255))
        os.makedirs(os.path.join(self.gba, "video"))
        shutil.copy(self.media("clip-320x240.mp4"), os.path.join(self.gba, "video", "Advance Wars.mp4"))
        exec_cache.install(os.path.join(self.run_dir, "fake-ra"), FAKE_RA_CHECKS_HELPER)
        r = self.go("waitall\npress A\nwait\nwaitclip\npress A\nwait\nwaitclip\nsnap back\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        ev = self.events(r.stdout)
        self.assertLess(ev.index("media_helper_stopped"), ev.index("game_launch"))
        self.assertIn("media_helper_stopped why=game", r.stdout)
        with open(os.path.join(self.run_dir, "helper-at-launch")) as fh:
            self.assertEqual(fh.read().strip(), "gone")
        # After the game: started again, and the clip plays again after the dwell.
        self.assertEqual(r.stdout.count("media_helper_start "), 2, r.stdout)
        self.assertEqual(r.stdout.count(" video_ask "), 2, r.stdout)
        self.assertLess(ev.index("menu_back"), len(ev) - 1 - ev[::-1].index("video_ask"))

    def test_sleep_stops_the_helper_and_the_clip_comes_back(self):
        os.makedirs(os.path.join(self.gba, "video"))
        shutil.copy(self.media("clip-320x240.mp4"), os.path.join(self.gba, "video", "Advance Wars.mp4"))
        r = self.go("waitall\npress A\nwait\nwaitclip\npress POWER\nwaitlog sleep_wake\nwaitclip\nquit\n",
                    env={"PP_FAKE_SLEEP": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertLess(out.index("media_helper_stopped why=sleep"), out.index("host sleep"))
        self.assertLess(out.index("host sleep"), out.rindex(" video_ask "))
        self.assertEqual(out.count(" video_ask "), 2, out)

    def test_video_off_and_audio_on(self):
        os.makedirs(os.path.join(self.gba, "video"))
        shutil.copy(self.media("clip-320x240.mp4"), os.path.join(self.gba, "video", "Advance Wars.mp4"))
        self.settings("game_video=off\n")
        r = self.go("waitall\npress A\nwait\nsleep 1300\nsnap off\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotIn("video_ask", r.stdout)
        self.assertNotIn("media_helper_start", r.stdout)
        # Only clips here, and clips are off: no art area at all.
        self.assertEqual(self.px("off", 600, 52 + 5), bgr(ACCENTS["green"]))
        self.settings("game_video=on\ngame_video_audio=on\n")
        r = self.go("waitall\npress A\nwait\nwaitclip\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertRegex(r.stdout, r"video_ask gen=1 audio=1 ")
        # This host build has no PCM: the clip plays silent and says why. The PCM is opened on the
        # sound thread (every device, the V4 included): the picture
        # starts with its sound "on", the open's failure is the sound thread's line.
        self.assertRegex(r.stdout, r"video_open \d+ 300 225 3000 h264 aac on")
        self.assertRegex(r.stdout, r"audio_open gen=1 card=\d+ device=\d+ ms=\d+ error=(no_pcm_in_this_build|pcm_\S+)")
        self.assertRegex(r.stdout, r"audio_stats gen=1 writes=0 frames=0 .*dead=1 ")

    def test_settings_page_switches(self):
        os.makedirs(os.path.join(self.gba, "video"))
        shutil.copy(self.media("clip-320x240.mp4"), os.path.join(self.gba, "video", "Advance Wars.mp4"))
        # Appearance (R1): Theme, Background, Accent colour, Font, Text size, Game picture, then "Show preview video".
        r = self.go("waitall\npress A\nwait\nwaitclip\npress START\npress R1\n" + "press DOWN\n" * 6 +
                    "snap page\npress RIGHT\npress B\nsleep 1300\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.keep("page", "75-settings-video")
        self.assertEqual(r.stdout.count(" video_ask "), 1, r.stdout)  # off now: not again
        self.assertRegex(r.stdout, r"video_stats gen=1 .*why=stop")
        with open(os.path.join(self.games, "PaperPlane", "settings.txt")) as fh:
            self.assertIn("game_video=off\n", fh.read())

    def test_unsupported_and_damaged_files(self):
        os.makedirs(os.path.join(self.gba, "video"))
        os.makedirs(os.path.join(self.gba, "boxart"))
        shutil.copy(self.media("art-truncated.png"), os.path.join(self.gba, "boxart", "Advance Wars.png"))
        shutil.copy(self.media("art-text.png"), os.path.join(self.gba, "boxart", "Golden Sun.png"))
        with open(os.path.join(self.gba, "video", "Advance Wars.mp4"), "wb") as fh:
            fh.write(b"\0" * 5000)
        if os.path.exists(os.path.join(MEDIA, "clip-hevc.mp4")):
            shutil.copy(os.path.join(MEDIA, "clip-hevc.mp4"), os.path.join(self.gba, "video", "Golden Sun.mp4"))
        # Golden Sun's clip: its first frame, or its end where the helper has no HEVC decoder (a line with gen=2 after
        # its ask either way).
        r = self.go("waitall\npress A\nwait\nwaitlog video_end gen=1\npress DOWN\nwaitlog video_ask gen=2\nwaitlog gen=2 \n"
                    "snap gs\npress DOWN\nwait\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("art_none why=damaged", r.stdout)
        self.assertIn("art_none why=not_png_or_jpeg", r.stdout)
        self.assertRegex(r.stdout, r"video_end gen=1 why=(open|probe)_")
        if os.path.exists(os.path.join(MEDIA, "clip-hevc.mp4")) and "device" in HELPER:
            # The helper's FFmpeg build has no HEVC decoder. A host ffmpeg may have one, and then it plays.
            self.assertIn("video_end gen=2 why=no_supported_video", r.stdout)
        self.assertNotIn("media_helper_exit", r.stdout)  # refused, not crashed
        if "device" in HELPER:
            self.assertEqual(self.px("gs", *ART_MID), COL_BG)

    def test_helper_crash_and_missing(self):
        crash = os.path.join(self.run_dir, "crashing-helper")
        with open(crash, "w") as fh:
            fh.write(CRASHING_HELPER)
        os.chmod(crash, 0o755)
        for n in ("Advance Wars", "Golden Sun", "Metroid", "Zelda"):
            png(os.path.join(self.gba, "boxart", n + ".png"), 10, 10, (1, 2, 3, 255))
        r = self.go("waitall\npress A\nwait\nwaitlog media_disabled crashes=3\n" + "press DOWN\n" * 3 + "press A\nquit\n",
                    env={"PP_MEDIA_HELPER": crash})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("media_helper_exit status=signal_11", r.stdout)
        self.assertIn("media_disabled crashes=3", r.stdout)
        self.assertEqual(r.stdout.count("media_helper_start "), 3)
        self.assertIn("game_launch", r.stdout)  # the menu carried on
        r = self.go("waitall\npress A\nwait\nwaitlog media_helper_missing\npress A\nquit\n",
                    env={"PP_MEDIA_HELPER": "/nonexistent/pp-media"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("media_helper_missing path=/nonexistent/pp-media", r.stdout)
        self.assertIn("game_launch", r.stdout)

    def test_list_keeps_up_while_a_clip_plays(self):
        for i in range(60):
            touch(os.path.join(self.gba, f"Game {i:02d}.gba"))
        os.makedirs(os.path.join(self.gba, "video"))
        shutil.copy(self.media("clip-640x480.mp4"), os.path.join(self.gba, "video", "Advance Wars.mp4"))
        r = self.go("waitall\npress A\nwait\nwaitclip\nsleep 500\n" + "press DOWN\nsleep 30\n" * 30 + "quit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        m = re.findall(r"key_to_screen max_ms=(\d+)", r.stdout)
        self.assertTrue(m, r.stdout)
        # A host figure, printed, not pass or fail: about 50 ms or less on a quiet host.
        print(f"\nkey_to_screen max_ms while a clip plays: {max(int(x) for x in m)}", file=sys.stderr)



    # ---- Preview sound: what the log shows, and recovery (PP_MEDIA_FAKE_PCM keeps time by
    # sleeping, in both the host and the device build of the helper). ----

    # The helper's test-boot lines (src/helper/pp_media.c): only with pp_testlog=1.
    # audio_warm: the warm-up's, never on the V4 (its menu sends no "P": PP_CAP_SPEAKER_WARMUP = 0).
    TEST_BOOT_LINES = ("audio_mixer", "audio_first_write", "audio_start", "audio_probe", "audio_not_playing",
                       "audio_kernel_status", "audio_kernel_hw_params", "audio_kernel_log", "audio_warm")
    TONE_STEP = 600  # the test clip's 440 Hz tone (about 1/8 of full scale) moves at most ~260 a frame

    def audio_clip(self, fake, play_ms=3300, testlog=False, env=None, wait=()):
        os.makedirs(os.path.join(self.gba, "video"), exist_ok=True)
        shutil.copy(self.media("clip-320x240.mp4"), os.path.join(self.gba, "video", "Advance Wars.mp4"))
        self.settings("game_video=on\ngame_video_audio=on\n")
        env = dict(env or {})
        if fake is not None:
            env["PP_MEDIA_FAKE_PCM"] = fake
        if testlog:
            env["pp_testlog"] = "1"
        # The stop's totals: the picture's, then the sound's (it fades out after); a sound that never opened has
        # logged its totals already.
        stats = "waitlog video_stats gen=1\n" + ("waitlog audio_stats gen=1\n" if fake is not None else "")
        lines = "".join(f"waitcount 1 {w}\n" for w in wait)  # logged by the clip before the key stops it
        r = self.go(f"waitall\npress A\nwait\nwaitclip\n{lines}sleep {play_ms}\npress DOWN\n{stats}quit\n", env=env)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        return r.stdout

    def played_clip(self, play_ms, env=None):
        """A clip with sound through the V4's menu and helper on the fake PCM, which keeps what it
        played (PP_MEDIA_FAKE_PCM_DUMP: raw S16 stereo); a key stops it. The log and the left channel."""
        import array
        dump = os.path.join(self.run_dir, "played.raw")
        out = self.audio_clip("1", play_ms=play_ms, env=dict(env or {}, PP_MEDIA_FAKE_PCM_DUMP=dump))
        with open(dump, "rb") as fh:
            return out, array.array("h", fh.read())[0::2]

    @staticmethod
    def max_step(left):
        """The largest jump between two frames: a cut from the tone's peak would be about 4000."""
        return max((abs(left[i] - left[i - 1]) for i in range(1, len(left))), default=0)

    def field(self, out, event, name):
        m = re.search(rf" {event} .*\b{name}=(-?\d+)", out)
        self.assertTrue(m, f"{event} {name}= missing:\n{out}")
        return int(m.group(1))

    def test_audio_logs_open_writes_probes_and_totals(self):
        out = self.audio_clip("1", testlog=True)  # the writes and probes are test-boot lines
        # The menu checks the mixer before it asks for a clip with sound.
        self.assertLess(out.index("host audio_ensure why=clip"), out.index(" video_ask gen=1 audio=1 "))
        self.assertRegex(out, r"video_open 1 300 225 3000 h264 aac on")
        # The open is the sound thread's (every device, the V4 included); no
        # warm-up on the V4 (warm=0, and no audio_warm line even on a test boot). The fake PCM's line
        # has no silence= (a real PCM's has: tests/run_h700_media_alsa.sh).
        self.assertRegex(out, re.compile(r"audio_open gen=1 fake=1 rate=44100 channels=2 format=S16_LE buffer=4096 "
                                         r"start=2048 ms=\d+ in=aac/44100/\dch/\w+ warm=0$", re.M))
        self.assertNotIn("audio_warm", out)
        self.assertRegex(out, r"audio_start gen=1 queued=2048 rc=0")
        self.assertRegex(out, r"audio_first_write gen=1 frames=\d+ ms=\d+")
        self.assertRegex(out, r"audio_probe gen=1 after_ms=1\d\d\d ")
        self.assertRegex(out, r"audio_probe gen=1 after_ms=3\d\d\d ")
        self.assertEqual(self.field(out, "audio_probe", "errors"), 0)
        self.assertGreater(self.field(out, "audio_probe", "writes"), 10)
        self.assertGreater(self.field(out, "audio_probe", "peak"), 1000)  # a 440 Hz sine, not silence
        # The stream runs, and the writes keep to real time.
        self.assertRegex(out, r"audio_kernel_status gen=1 fake=1 state=RUNNING ")
        self.assertNotIn("audio_not_playing", out)
        for m in re.finditer(r"audio_probe gen=1 after_ms=(\d+) writes=\d+ frames=(\d+) ", out):
            ms, frames = int(m.group(1)), int(m.group(2))
            self.assertLess(frames, ms * 44.1 + 44100 * 0.25, (ms, frames))  # at most the clip time plus the buffer
        # The totals when the key stops it: about as much sound as the clip played.
        self.assertRegex(out, re.compile(r"audio_stats gen=1 .*why=stop open_ms=\d+ cold=0 warm=0 late_ms=\d+ fade=rewind$", re.M))
        played = self.field(out, "audio_stats", "played_ms")
        self.assertTrue(2500 < played < 5500, played)
        self.assertEqual(self.field(out, "audio_stats", "errors"), 0)
        self.assertEqual(self.field(out, "audio_stats", "dead"), 0)

    def test_audio_stop_fades_out(self):
        """The V4's stop: what is queued taken back, the same frames faded to 0 over 10 ms, then zeros
        (fade=rewind); no edge anywhere in what the PCM played."""
        out, left = self.played_clip(1500)
        self.assertRegex(out, re.compile(r"audio_stats gen=1 .*why=stop .*fade=rewind$", re.M))
        self.assertGreater(len(left), 44100)  # about 1.5 s of it
        self.assertLess(self.max_step(left), self.TONE_STEP)
        self.assertGreater(max(abs(x) for x in left[-44100 // 2:]), 2000)  # the tone, up to the stop
        self.assertLess(max(abs(x) for x in left[-200:]), 300)  # and faded at the end

    def test_audio_loop_seam_fades(self):
        """Through the clip's end (6 s) into its next loop: the seam fades out and in, no edge."""
        out, left = self.played_clip(7000)
        self.assertEqual(self.field(out, "video_stats", "loops"), 1)
        self.assertGreater(len(left), 44100 * 6)
        self.assertGreater(max(abs(x) for x in left), 2000)  # the tone, not silence
        self.assertLess(self.max_step(left), self.TONE_STEP)

    def test_audio_running_dry_ramps_to_0_and_the_restart_fades_in(self):
        """No sound decoded for 2.5 s (PP_MEDIA_TEST_AUDIO_GAP) while the writer runs: the ring and the
        PCM run dry. A 5 ms ramp to 0 before the underrun, a fade-in after it: no edge."""
        out, left = self.played_clip(4500, env={"PP_MEDIA_TEST_AUDIO_GAP": "500:2500"})
        self.assertGreaterEqual(self.field(out, "audio_stats", "starved"), 1)
        self.assertGreaterEqual(self.field(out, "audio_stats", "xruns"), 1)
        self.assertGreater(max(abs(x) for x in left), 2000)  # the tone, not silence
        self.assertLess(self.max_step(left), self.TONE_STEP)

    def test_audio_off_no_mixer_check(self):
        os.makedirs(os.path.join(self.gba, "video"))
        shutil.copy(self.media("clip-320x240.mp4"), os.path.join(self.gba, "video", "Advance Wars.mp4"))
        self.settings("game_video_audio=off\n")
        r = self.go("waitall\npress A\nwait\nwaitclip\nquit\n", env={"PP_MEDIA_FAKE_PCM": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn(" video_ask gen=1 audio=0 ", r.stdout)
        self.assertNotIn("audio_ensure", r.stdout)
        self.assertNotIn("audio_open", r.stdout)

    def test_audio_pcm_that_never_plays_is_reported(self):
        # The stale appl_ptr fault (pp_media.c): every write taken at once, appl_ptr set back before each, the
        # stream never started. Frames "written" run far ahead of real time, and the log says so.
        out = self.audio_clip("rewind", play_ms=1500, testlog=True)  # a test-boot line, as its probe
        self.assertRegex(out, r"audio_kernel_status gen=1 fake=1 state=PREPARED hw_ptr=0 appl_ptr=\d{1,4}\b")
        self.assertRegex(out, r"audio_not_playing gen=1 frames=\d+ most=\d+")
        frames = self.field(out, "audio_probe", "frames")
        self.assertGreater(frames, 44100 * 1.2)  # more than 1 s of sound in about 1 s

    def test_the_helper_gets_the_test_word_only_with_it(self):
        """The helper's test-boot lines (and the reads behind them) only with pp_testlog=1, told in
        the helper's own environment (PP_MEDIA_TESTLOG=1); a game never gets it. On the host the
        PCM is the fake one (no kernel lines) or none (the mixer line, then no sound)."""
        wrap = os.path.join(self.run_dir, "env-helper")
        with open(wrap, "w") as fh:
            fh.write(f'#!/bin/sh\nenv > "$PAPERPLANE_RUN/media.env"\nexec "{os.path.abspath(HELPER)}" "$@"\n')
        os.chmod(wrap, 0o755)
        self.env["PP_MEDIA_HELPER"] = wrap
        media_env = os.path.join(self.run_dir, "media.env")
        # Without the word: none of them, with the fake PCM that never plays (audio_not_playing's
        # fault), and with no PCM (the mixer is read before the open, which fails: no totals).
        for fake, every_boot in (("rewind", ("audio_open gen=1 fake=1", "audio_stats gen=1", "video_stats gen=1")),
                                 (None, ("audio_open gen=1 card=", "video_stats gen=1"))):
            out = self.audio_clip(fake, play_ms=1500)
            with open(media_env) as fh:
                self.assertNotIn("PP_MEDIA_TESTLOG", fh.read())
            for word in self.TEST_BOOT_LINES:
                self.assertNotIn(word, out, (fake, word))
            for word in every_boot:
                self.assertIn(word, out, (fake, word))
        # With it: the same clips log them (the kernel's are the real PCM's: on a device only).
        out = self.audio_clip(None, play_ms=300, testlog=True)
        with open(media_env) as fh:
            self.assertIn("PP_MEDIA_TESTLOG=1\n", fh.read())
        self.assertRegex(out, r"audio_mixer gen=1 card=\d+ ")
        self.assertLess(out.index(" audio_mixer gen=1 "), out.index(" audio_open gen=1 "))
        words = ("audio_first_write gen=1", "audio_probe gen=1", "audio_not_playing gen=1", "audio_kernel_status gen=1")
        out = self.audio_clip("rewind", play_ms=0, testlog=True, wait=words)
        for word in words:
            self.assertIn(word, out)
        out = self.audio_clip("1", play_ms=0, testlog=True, wait=("audio_start gen=1",))
        self.assertIn("audio_start gen=1", out)
        # The menu's own environment, and so a game's (FAKE_RA records it), never has it.
        r = self.go("waitall\npress A\nwait\nwaitclip\npress A\nwait\nquit\n", env={"pp_testlog": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn(" game_launch ", r.stdout)
        with open(os.path.join(self.run_dir, "ra-env")) as fh:
            self.assertNotIn("PP_MEDIA_TESTLOG", fh.read())

    def test_audio_write_errors_recover(self):
        out = self.audio_clip("fail:2-7", play_ms=1500)
        self.assertRegex(out, r"audio_write_error gen=1 n=1 in_a_row=1 rc=-5 ")
        self.assertIn("audio_write_error gen=1 n=5 ", out)
        self.assertNotIn("audio_write_error gen=1 n=6 ", out)  # the first five, then one in 50
        self.assertIn("audio_recover gen=1 how=prepare rc=0", out)
        self.assertIn("audio_recover gen=1 how=reopen rc=0", out)
        self.assertNotIn("audio_off", out)
        self.assertEqual(self.field(out, "audio_stats", "errors"), 6)
        self.assertEqual(self.field(out, "audio_stats", "recovered"), 2)
        self.assertGreater(self.field(out, "audio_stats", "frames"), 20000)  # playing again after the reopen

    def test_audio_given_up_clip_goes_on(self):
        out = self.audio_clip("dead", play_ms=2000)
        self.assertIn("audio_off gen=1 why=write_errors errors=10", out)
        self.assertEqual(self.field(out, "audio_stats", "dead"), 1)
        self.assertEqual(self.field(out, "audio_stats", "frames"), 0)
        # The picture carries on at full rate without its sound.
        self.assertGreater(self.field(out, "video_stats", "shown"), 50)
        self.assertNotIn("media_helper_exit", out)

    def test_helper_stderr_reaches_the_log(self):
        talker = os.path.join(self.run_dir, "talking-helper")
        with open(talker, "w") as fh:
            fh.write('#!/bin/sh\necho "R talker"\necho "pp-media: something on stderr" >&2\n'
                     'echo "l also a line" >&2\nwhile read -r line; do :; done\n')
        os.chmod(talker, 0o755)
        png(os.path.join(self.gba, "boxart", "Advance Wars.png"), 10, 10, (1, 2, 3, 255))
        # The helper's lines as events (a fixed 500 ms is too short beside an image build). A stderr line logged
        # before the ready line only makes the second wait give up after 20 s; the checks below still decide.
        r = self.go("waitall\npress A\nwait\nwaitlog media_helper_ready\nwaitlog also a line\nquit\n",
                    env={"PP_MEDIA_HELPER": talker})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("media_helper_ready ms=", r.stdout)
        self.assertIn("media_stderr pp-media: something on stderr", r.stdout)
        self.assertIn(" also a line", r.stdout)  # an "l" line is a log line, from either stream


# The first frame as the fake display stores it: black, no text (the settings decide what comes next: Hangar's
# "Reading the card...", or Art Book Next's background and bars); drawing it is one fill.
FIRST_FRAME_SHA256 = "2e842802bccef91cabd2671b83639739256aa5cda053b8f72b52d63c433a700c"
# The first frame is checked by its pixels (FIRST_FRAME_SHA256), the word check before it
# (test_first_frame_names_nothing_of_the_grid) and its time on test boots; not by hashes of its source text,
# which a comment edit would break.
# theme.c, in panel byte order (B, G, R).
ACCENTS = {"blue": 0x2B5FB8, "teal": 0x0F766E, "green": 0x15803D, "amber": 0xB45309, "rose": 0xBE123C,
           "violet": 0x6D28D9}
# theme.c pp_hint_key's tints for button names in hints on Charcoal (the accent mixed towards white, 4.6:1 on the
# background and panel).
HINTS = {"blue": 0x6B8FCD, "teal": 0x4B9892, "green": 0x50A06E, "amber": 0xC77E47, "rose": 0xD8718A,
         "violet": 0xA77EE8}
BAR = (0x2C, 0x23, 0x1C)
# grid.c: 4 x 3 cells of 178 x 152 from y 50; a selected cell is filled from 4, 3 inside it.
CELL_W, CELL_H, GRID_Y = 178, 152, 50
ORDER = list(SYSTEMS)  # src/core/systems.c's order


def bgr(rgb):
    return (rgb & 0xFF, (rgb >> 8) & 0xFF, rgb >> 16)


def source(*parts):
    with open(os.path.join(ROOT, *parts)) as fh:
        return fh.read()


def src_file(name):
    """A source file's path by its name, in whichever of src/'s folders it is (core/, features/, chip/h700/, ...)."""
    found = [os.path.join(d, name) for d, _, names in os.walk(os.path.join(ROOT, "src")) if name in names]
    if len(found) != 1:
        raise FileNotFoundError(f"src/**/{name}: {len(found)} found")
    return found[0]


class TestScreensaver(Base):
    """Settings > General > Screensaver delay and Screensaver sound (src/features/screensaver.h): after the delay with no
    key, the game clips on the card full screen, each played to its end; A starts the game on show as A in its list
    does, any other key closes it and does nothing else; Screen off delay counts from its start. Without clips, or over a
    screen it may not cover, the timers are as with Screensaver delay Off. Sleep delay is at its longest (15 m) where a
    test runs into the screen off, so that the screen off is the last timer it meets."""

    def setUp(self):
        super().setUp()
        self.gba = os.path.join(self.games, "Roms", "gba")
        for n in ("Advance Wars.gba", "Golden Sun.gba"):
            touch(os.path.join(self.gba, n))
        wrap = os.path.join(self.run_dir, "helper")
        with open(wrap, "w") as fh:
            fh.write(WRAP_HELPER.format(helper=os.path.abspath(HELPER)))
        os.chmod(wrap, 0o755)
        # PP_FAKE_IDLE: the idle clock moves only at the script's "idle S" lines, so the timers fire there.
        self.env = {"PP_MEDIA_HELPER": wrap, "PP_FAKE_IDLE": "1"}

    def clip(self, game, name="clip-green.mp4"):
        path = os.path.join(MEDIA, name)
        if not os.path.exists(path):
            self.skipTest(f"{path} missing: run tests/make_test_media.sh")
        os.makedirs(os.path.join(self.gba, "video"), exist_ok=True)
        shutil.copy(path, os.path.join(self.gba, "video", game + ".mp4"))

    def go(self, script, env=None, timeout=30):
        e = dict(self.env)
        e.update(env or {})
        return self.menu.go(script, env=e, timeout=timeout)

    def at(self, out, event):
        """The time of the first line of event (its first word after the time)."""
        for line in out.splitlines():
            w = line.split()
            if len(w) > 1 and w[1] == event:
                return int(w[0])
        self.fail(f"no {event} in:\n{out}")

    @linux(LINUX_HELPER)
    def test_full_screen_after_the_delay_and_another_key_closes_it(self):
        self.clip("Advance Wars")
        settings_file(self.games, "screensaver_s=10\nscreen_off_s=0\n")
        # B does nothing on the systems page: the delay counts from it. 9 s after DOWN: not again yet.
        r = self.go("waitall\npress B\nsnap home\nidle 10\nwaitlog screensaver_start\nwaitclip\nsnap saver\npress DOWN\n"
                    "snap after\nidle 9\nsnap later\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertIn("screensaver_start after_s=10 clips=1", out)
        self.assertRegex(out, r"video_ask gen=1 audio=0 volume=0 path=\S*/Roms/gba/video/Advance Wars.mp4")
        self.assertRegex(out, r"video_open 1 720 540 ")  # 320 x 240 to the whole 720 x 540
        # The clip's green at the centre and near the top; the name band over the bottom.
        p = self.pixels("saver")
        for x, y in ((360, 270), (10, 10)):
            i = (y * 720 + x) * 4
            b, g, rr = p[i:i + 3]
            self.assertTrue(g > 0xA0 and rr < 0x50 and b < 0x70, (x, y, b, g, rr))
        self.assertTrue(row_has_text(p, 540 - 30, 540, bytes(p[(530 * 720 + 360) * 4:(530 * 720 + 360) * 4 + 3])))
        self.keep("saver", "90-screensaver")
        # DOWN closed it and did nothing else: the systems page as it was, Settings not selected.
        self.assertIn("screensaver_end why=key launch=0", out)
        self.assertEqual(self.pixels("home"), self.pixels("after"))
        self.assertEqual(self.pixels("home"), self.pixels("later"))
        self.assertNotIn("game_launch", out)
        self.assertNotIn("screensaver_clip", out)  # Diagnostic logs off: no measurement line

    def ra_env(self):
        with open(os.path.join(self.run_dir, "ra-env")) as fh:
            return dict(line.split("=", 1) for line in fh.read().splitlines() if "=" in line)

    @linux(LINUX_HELPER)
    def test_a_starts_the_game_on_show_as_its_list_does(self):
        """A on the screensaver as A on the game in its list (main.c list_launch): its exit save resumed (list_resume),
        the key's confirm sound on the device kept open, and the key as the launch's (first_key, since_key_ms)."""
        self.clip("Golden Sun")
        state = os.path.join(self.games, *GBA_STATES, "Golden Sun.state.auto")
        touch(state, b"state")
        settings_file(self.games, "screensaver_s=5\nscreen_off_s=0\n")
        r = self.go("waitall\nwaitlog uisound_open\nidle 5\nwaitlog screensaver_start\nwaitclip\npress A\nwaitlog game_exit\n"
                    "wait\nquit\n", env={"PP_UISOUND_FAKE_PCM": "1", "pp_testlog": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertIn("screensaver_end why=key launch=1", out)
        with open(os.path.join(self.run_dir, "ra-args")) as fh:
            args = fh.read().splitlines()
        self.assertIn(os.path.join(self.gba, "Golden Sun.gba"), args)
        self.assertIn("load " + state, args)
        self.assertIn("list_resume system=GBA emulator=mgba", out)
        self.assertEqual(self.ra_env().get("PP_RESUME_LOAD"), state)
        sounds = re.findall(r" uisound_fake op=sound .*name=(\S+)", out)
        self.assertEqual(sounds, ["confirm"], out)
        self.assertLess(out.index(" screensaver_start "), out.index(" first_key "))
        since = int(re.search(r" game_spawn since_key_ms=(-?\d+)", out).group(1))
        self.assertTrue(0 <= since < 5000, out)  # bound: the A's, not the start's

    def test_a_over_recent_games_closes_it_as_a_launch_from_it_does(self):
        """Recent games under the screensaver: A closes it before the game, so the menu comes back without it."""
        rom = os.path.join(self.gba, "Golden Sun.gba")
        self.clip("Golden Sun")
        recent = os.path.join(self.games, "PaperPlane", "recent")
        touch(os.path.join(recent, "recent.txt"), (f"version=1\ngame={rom}\nsystem=GBA\nstate=none\nframe=none\n"
                                                   "played_at=1794571200\n").encode())
        settings_file(self.games, "screensaver_s=5\nscreen_off_s=0\n")
        r = self.go("waitall\nwait\nsnap home\npress F\nwaitswitcher\nidle 5\nwaitlog screensaver_start\nwaitclip\npress A\n"
                    "waitlog game_exit\nwait\nsnap back\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertIn("switcher_open", out)
        self.assertIn("screensaver_end why=key launch=1", out)
        self.assertLess(out.index("switcher_close why=launch"), out.index(" game_launch "))
        self.assertEqual(self.pixels("home"), self.pixels("back"))

    @linux(LINUX_HELPER)
    def test_clip_frames_wait_for_the_blank_before_any_key(self):
        """The screensaver may be the first thing to play after the start, with no key yet: its copies wait for the
        panel's blank as after a key; the start's frames before it still go at once (no card opened for it)."""
        self.clip("Advance Wars")
        settings_file(self.games, "screensaver_s=5\nscreen_off_s=0\n")
        r = self.go("waitall\nidle 5\nwaitlog screensaver_start\nwaitclip\nsleep 300\npress B\nquit\n",
                    env={"PP_FAKE_VSYNC_US": "16667", "pp_testlog": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        # By the log's order: both lines come from the main loop and may share a millisecond.
        self.assertLess(out.index(" screensaver_start "), out.index(" vsync_open "))
        self.assertLess(out.index(" vsync_open "), out.index(" first_key "))
        # The copies' first line, at B: the screensaver's frames, each after a blank (at least the one waitclip saw: how
        # many more the helper gives in the 300 ms is the host's speed).
        self.assertGreaterEqual(int(re.search(r" vsync_present copies=(\d+) ", out).group(1)), 1, out)

    def idle_steps(self, out):
        """The script's idle lines and the timers' lines, in order."""
        return [ln.split(None, 1)[1].replace("note host idle", "host idle") for ln in out.splitlines()
                if re.match(r"\d+ (note host idle \d+|screensaver_start|screen_off after_s|first_key)", ln)]

    def test_no_clips_never_starts_and_screen_off_counts_from_the_key(self):
        settings_file(self.games, "screensaver_s=5\nscreen_off_s=15\nsleep_after_s=900\n")
        r = self.go("waitall\nidle 10\npress B\nidle 14\nidle 1\nwaitlog screen_off after_s=15\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotIn("screensaver_start", r.stdout)
        self.assertNotIn("media_helper_start", r.stdout)
        steps = self.idle_steps(r.stdout)
        self.assertEqual(steps[-3:], ["host idle 14", "host idle 1", "screen_off after_s=15"], r.stdout)

    def test_screen_off_counts_from_its_start(self):
        self.clip("Advance Wars")
        settings_file(self.games, "screensaver_s=10\nscreen_off_s=15\nsleep_after_s=900\ndiag_logs=on\n")
        r = self.go("waitall\npress B\nidle 9\nidle 1\nwaitlog screensaver_start\nwaitclip\nidle 14\nidle 1\n"
                    "waitlog screen_off after_s=15\npress B\nsnap woke\nwaitlog screen_on reason=key\nquit\n", timeout=40)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        # 10 s from the key, then 15 s from the screensaver's start.
        self.assertEqual(self.idle_steps(out), ["first_key btn=6", "host idle 9", "host idle 1", "screensaver_start after_s=10 clips=1",
                                                "host idle 14", "host idle 1", "screen_off after_s=15"], out)
        # The screen off ended it; the waking key only turned the screen on: the systems page, no screensaver.
        self.assertIn("screensaver_end why=screen_off", out)
        self.assertNotIn("screensaver_end why=key", out)
        self.assertNotIn("sleep_enter", out)
        # Diagnostic logs on: how the clip played, once it stopped.
        self.assertRegex(out, r"screensaver_clip shown=[1-9][0-9]* dropped=[0-9]+ fps=[0-9.]+ clip_fps=30.0 size=720x540 why=stop")

    def test_off_screen_off_counts_from_the_key(self):
        self.clip("Advance Wars")
        settings_file(self.games, "screensaver_s=0\nscreen_off_s=15\nsleep_after_s=900\n")
        r = self.go("waitall\nidle 10\npress B\nidle 14\nidle 1\nwaitlog screen_off after_s=15\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotIn("screensaver_start", r.stdout)
        self.assertEqual(self.idle_steps(r.stdout)[-3:], ["host idle 14", "host idle 1", "screen_off after_s=15"], r.stdout)

    def test_not_over_a_screen_it_may_not_cover(self):
        """Settings > About (a screen Settings opened): the screen goes off from the last key, no screensaver."""
        self.clip("Advance Wars")
        settings_file(self.games, "screensaver_s=5\nscreen_off_s=15\nsleep_after_s=900\n")
        # Up from General's first row: its last, About.
        r = self.go("waitall\npress START\npress UP\npress A\nidle 5\nidle 9\nidle 1\nwaitlog screen_off after_s=15\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotIn("screensaver_start", r.stdout)
        self.assertEqual(self.idle_steps(r.stdout)[-2:], ["host idle 1", "screen_off after_s=15"], r.stdout)

    @linux(LINUX_HELPER)
    def test_next_clip_when_one_ends_never_the_same_twice_in_a_row(self):
        self.clip("Advance Wars")
        self.clip("Golden Sun")
        settings_file(self.games, "screensaver_s=5\nscreen_off_s=0\n")
        r = self.go("waitall\nidle 5\nwaitlog screensaver_start\nwaitlog video_end gen=1 why=ended\nwaitlog video_ask gen=2\n"
                    "waitlog video_end gen=2 why=ended\nwaitlog video_ask gen=3\npress B\nquit\n", timeout=40)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        asks = re.findall(r"video_ask gen=(\d) audio=0 volume=0 path=\S*/video/(.*)\.mp4", r.stdout)
        self.assertEqual([g for g, _ in asks[:3]], ["1", "2", "3"], r.stdout)
        games = [n for _, n in asks[:3]]
        self.assertNotEqual(games[0], games[1])
        self.assertNotEqual(games[1], games[2])

    def test_power_tap_sleeps_as_anywhere(self):
        self.clip("Advance Wars")
        settings_file(self.games, "screensaver_s=5\nscreen_off_s=0\n")
        r = self.go("waitall\nwait\nsnap home\nidle 5\nwaitlog screensaver_start\nwaitclip\npress POWER\nwaitlog sleep_wake\n"
                    "sleep 200\nsnap woke\nquit\n", env={"PP_FAKE_SLEEP": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("screensaver_end why=power", r.stdout)
        self.assertIn("sleep_enter reason=button", r.stdout)
        self.assertNotIn("game_launch", r.stdout)
        self.assertEqual(self.pixels("home"), self.pixels("woke"))  # the systems page again, no screensaver

    @linux(LINUX_HELPER)
    def test_sound_at_its_own_setting(self):
        """Screensaver sound with "Play preview audio" off: its clips with sound, 1, 2 and 3 at 25, 50 and 100 % of the
        file's loudness (screensaver.h PP_SAVER_VOLUMES)."""
        self.clip("Advance Wars", "clip-320x240.mp4")
        for sound, volume in ((1, 25), (2, 50), (3, 100)):
            settings_file(self.games, f"screensaver_s=5\nscreen_off_s=0\nscreensaver_sound={sound}\ngame_video_audio=off\n")
            r = self.go("waitall\nidle 5\nwaitlog screensaver_start\nwaitclip\npress B\nquit\n")
            self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
            self.assertIn(f"video_ask gen=1 audio=1 volume={volume} ", r.stdout)


class TestIconsGridAndAccents(Base):
    """System icons, list or grid, accent colours."""

    def setUp(self):
        super().setUp()
        for folder, ext in SYSTEMS.items():
            touch(os.path.join(self.games, "Roms", folder_of(folder), f"Test {folder}.{ext}"))

    def events(self, stdout):
        return [line.split()[1] for line in stdout.splitlines() if len(line.split()) > 1]

    def px(self, name, x, y):
        p = self.pixels(name)
        i = (y * 720 + x) * 4
        return tuple(p[i:i + 3])

    def cell_px(self, name, k):
        """A pixel just inside the k-th cell on screen, where a selection fills it."""
        return self.px(name, (k % 4) * CELL_W + 8, GRID_Y + (k // 4) * CELL_H + 6)

    def launched(self, script, settings="theme=hangar-grid\n", env=None):
        """Runs the script, then opens the selected system and plays its game: which one was it?"""
        settings_file(self.games, settings)
        r = self.menu.go("waitall\n" + script + "press A\nwait\npress A\nwaitlog menu_back\nquit\n", env=env)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        m = re.search(r" game_launch system=(\S+) ", r.stdout)
        self.assertTrue(m, r.stdout)
        return m.group(1), r

    def test_first_frame_names_nothing_of_the_grid(self):
        # Nothing of the grid, icons or themes is named before the first frame.
        src = source("src", "core", "main.c")
        prelude = src[src.index("int main(void)"):src.index("uint64_t t_first = pp_now_ms();")]
        for word in ("grid", "icon", "theme", "accent", "systems_view"):
            self.assertNotIn(word, prelude.lower(), word)

    def test_first_frame_is_the_same_in_every_setting(self):
        """The first frame is drawn before the card is read: no setting can change it."""
        import hashlib
        for text in ("", "theme=hangar-grid\naccent=rose\n", "accent=violet\n"):
            settings_file(self.games, text)
            r = self.menu.go("waitall\nquit\n")
            self.assertEqual(r.returncode, 0, r.stderr)
            with open(os.path.join(self.frames, "first.fb"), "rb") as fh:
                self.assertEqual(hashlib.sha256(fh.read()).hexdigest(), FIRST_FRAME_SHA256, text)
            # Before the first frame only the start is logged, as before.
            lines = r.stdout.splitlines()
            at = [i for i, line in enumerate(lines) if " first_frame " in line][0]
            self.assertEqual([line.split()[1] for line in lines[:at]], ["note", "frontend_start"], lines[:at])
            self.assertIn("host mark menu_first_draw", lines[0])

    def test_list_mode_runs_nothing_of_the_grid(self):
        # The default: list. A whole session (a system, a game, back, Settings): no grid drawn,
        # so no icon decoded either (pp_icon_get is only called from grid.c).
        r = self.menu.go("waitall\nsnap list\npress A\nwait\npress A\nwaitlog menu_back\npress B\npress START\nsnap set\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("theme=hangar-list background=theme accent=theme", r.stdout)
        self.assertNotIn("grid_", r.stdout)
        self.assertIn("game_launch system=GBA", r.stdout)
        # The list as before, with the accent rule under the title.
        self.assertEqual(self.px("list", 600, 52 + 5), bgr(ACCENTS["green"]))
        self.assertEqual(self.px("list", 100, 46), bgr(ACCENTS["green"]))
        self.keep("list", "80-list-default")
        self.keep("set", "81-settings-view-accent")
        self.assertNotIn("pp_icon_", source("src", "core", "ui.c"))

    def test_icons_are_generated_from_the_source_art(self):
        """src/features/icons_data.h is exactly what art/icons/icons.py makes: the art is reproducible."""
        r = subprocess.run([sys.executable, "-I", os.path.join(ROOT, "art", "icons", "icons.py"), "--check"],
                           capture_output=True, text=True, timeout=120)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        # Every system in src/core/systems.c has its own icon in the generated table.
        data = source("src", "features", "icons_data.h")
        for folder in SYSTEMS:
            self.assertIn(f'{{ "{folder}", ', data)

    def test_grid_first_draw_is_after_the_systems(self):
        settings_file(self.games, "theme=hangar-grid\n")
        r = self.menu.go("waitall\nsnap grid\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        ev = self.events(r.stdout)
        self.assertLess(ev.index("first_frame"), ev.index("settings_loaded"))
        self.assertLess(ev.index("systems_ready"), ev.index("grid_first_draw"))
        self.assertEqual(ev.count("grid_first_draw"), 1)
        # The first screen of the grid: 12 cells, 12 icons decoded, none missing.
        self.assertRegex(r.stdout, r"grid_first_draw items=%d icons_decoded=12 decode_us=\d+ draw_us=\d+ missing=0"
                         % (len(SYSTEMS) + 1))
        self.assertEqual(self.cell_px("grid", 0), bgr(ACCENTS["green"]))
        self.assertEqual(self.cell_px("grid", 1), (0x19, 0x14, 0x10))  # the background
        self.keep("grid", "82-grid-top")

    def test_grid_moves_wrap_and_pages(self):
        cases = [
            ("press RIGHT\n", "GBC"),
            ("press LEFT\npress LEFT\n", "PICO8"),          # round from the first to Settings, then back one
            # 30 systems and Settings: rows 0-3, ..., 24-27, 28-30.
            ("press UP\npress UP\n", "WS"),                 # round to the last row (28), then up a row (24)
            ("press DOWN\npress DOWN\npress RIGHT\n", "GG"),
            ("press DOWN\n" * 8 + "press RIGHT\n", "GBC"),  # 4 8 12 16 20 24 28, round to 0, then 1
            ("press DOWN\n" * 7 + "press RIGHT\n" * 3, "GBA"),  # Right from the last item (30): round to 0
            ("press R1\npress R1\npress L1\npress RIGHT\n", "DC"),  # 12, 24, 12, 13
            ("press R2\n", "SGB"),                           # next letter: Super Game Boy
            # Held: the press moves, the repeats stop at the start instead of going round (as the list).
            ("press RIGHT\npress RIGHT\ndown LEFT\nsleep 700\nup LEFT\n", "GBA"),
            ("press RIGHT\npress RIGHT\npress RIGHT\npress RIGHT\npress UP\n", "GBA"),
        ]
        for script, want in cases:
            got, _ = self.launched(script)
            self.assertEqual(got, want, script)

    def test_grid_page_shows_the_selection(self):
        settings_file(self.games, "theme=hangar-grid\naccent=green\n")
        r = self.menu.go("waitall\npress R1\nsnap p1\npress R1\npress DOWN\nsnap p2\npress DOWN\nsnap wrap\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        green = bgr(ACCENTS["green"])
        # 12 is on screen as the first cell of the third row shown (rows 1-3, from item 4).
        self.assertEqual(self.cell_px("p1", 8), green)
        # 28 (Settings, after 28 systems): rows 5-7, from item 20, so it is the ninth cell.
        self.assertEqual(self.cell_px("p2", 8), green)
        self.assertEqual(self.cell_px("wrap", 0), green)  # Down from it: round to the top row, its column
        self.keep("p2", "83-grid-last-page")

    def test_icon_missing_falls_back(self):
        settings_file(self.games, "theme=hangar-grid\n")
        r = self.menu.go("waitall\npress RIGHT\nsnap normal\nquit\n")
        normal = self.pixels("normal")
        got, r = self.launched("press RIGHT\nsnap missing\n", env={"PP_TEST_NO_ICON": "GBA"})
        self.assertEqual(got, "GBC")
        self.assertIn("missing=1", r.stdout)
        missing = self.pixels("missing")
        self.assertNotEqual(normal, missing)

        def icon_rows(p, cell):
            x0, y0 = (cell % 4) * CELL_W + (CELL_W - 64) // 2, GRID_Y + 14
            return [p[((y0 + y) * 720 + x0) * 4:((y0 + y) * 720 + x0 + 64) * 4] for y in range(64)]
        self.assertNotEqual(icon_rows(normal, 0), icon_rows(missing, 0))  # the cartridge instead
        self.assertEqual(icon_rows(normal, 1), icon_rows(missing, 1))     # the others as they were
        self.assertTrue(any(any(b > 0x80 for b in row[1::4]) for row in icon_rows(missing, 0)))  # drawn
        self.keep("missing", "84-grid-icon-fallback")

    def test_every_preset_on_every_accent_use(self):
        for key, rgb in ACCENTS.items():
            want = bgr(rgb)
            settings_file(self.games, f"accent={key}\n")
            r = self.menu.go("waitall\nsnap list\npress A\nwait\nsnap games\npress B\npress START\npress DOWN\n"
                             "snap set\nquit\n")
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertIn(f"accent={key}", r.stdout)
            settings_file(self.games, f"accent={key}\ntheme=hangar-grid\n")
            r = self.menu.go("waitall\npress RIGHT\nsnap grid\nquit\n")
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual(self.px("list", 600, 52 + 5), want, key)      # systems list highlight
            self.assertEqual(self.px("games", 600, 52 + 5), want, key)     # a game list's highlight
            self.assertEqual(self.px("set", 600, 91 + 27 + 3), want, key)  # Settings, second row (under the tab bar)
            self.assertEqual(self.cell_px("grid", 1), want, key)           # the grid's selection
            for name in ("list", "games", "set", "grid"):
                self.assertEqual(self.px(name, 360, 46), want, (key, name))  # the title bar's rule
                self.assertEqual(self.px(name, 360, 10), BAR, (key, name))   # the bar itself: fixed
                if key != "green":  # nothing left in the default accent
                    p, green = self.pixels(name), bytes(bgr(ACCENTS["green"]))
                    self.assertFalse(any(p[i:i + 3] == green for i in range(0, len(p), 4)), (key, name))
            if key == "rose":
                self.keep("grid", "85-grid-rose")
                self.keep("set", "86-settings-rose")

    def test_accent_never_shows_in_another_colour(self):
        """The rule appears only once the settings are in: it is never blue first, then rose."""
        settings_file(self.games, "accent=rose\n")
        r = self.menu.go("snap a\nsnap b\nsnap c\nwait\nsnap d\nwaitall\nsnap e\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        for name in ("first", "a", "b", "c", "d", "e"):  # black before the settings are in
            self.assertIn(self.px(name, 360, 46), ((0, 0, 0), BAR, bgr(ACCENTS["rose"])), name)
        self.assertEqual(self.px("first", 360, 46), (0, 0, 0))
        self.assertEqual(self.px("e", 360, 46), bgr(ACCENTS["rose"]))

    def common(self, name):
        """The colour of most of the panel between the bars (the screen's background), as B, G, R."""
        import collections
        p = self.pixels(name)
        return collections.Counter(tuple(p[i:i + 3]) for i in range(60 * 720 * 4, 440 * 720 * 4, 4 * 5)).most_common(1)[0][0]

    def has_colour(self, name, rgb):
        p, want = self.pixels(name), bytes(bgr(rgb))
        return any(p[i:i + 3] == want for i in range(0, len(p), 4))

    def test_background_from_the_settings_page(self):
        """Settings > Appearance > Background, under Theme: Theme first, then Charcoal; Right twice gives Black at once, on
        every screen, and it is saved. White is a light palette: a white screen, light bars, dark text and no light
        text, the accent unchanged."""
        script = ("waitall\nsnap list\npress START\npress R1\npress DOWN\npress RIGHT\npress RIGHT\nsnap set\npress B\nsnap black\n"
                  "waitlog settings_saved\nquit\n")
        r = self.menu.go(script)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(self.common("list"), bgr(0x101419))
        for name in ("set", "black"):
            self.assertEqual(self.common(name), (0, 0, 0), name)
            self.assertEqual(self.px(name, 360, 10), bgr(0x15181C), name)  # the title bar
            self.assertEqual(self.px(name, 360, 46), bgr(ACCENTS["green"]), name)  # its accent rule
        with open(os.path.join(self.games, "PaperPlane", "settings.txt")) as fh:
            self.assertIn("\ntheme=hangar-list\nbackground=black\naccent=theme\n", fh.read())
        settings_file(self.games, "background=white\npower_button=ask\n")  # Ask first: the power dialog
        r = self.menu.go("waitall\nsnap list\npress A\nwait\nsnap games\npress B\npress START\nsnap set\n"
                         "down POWER\nsleep 1100\nup POWER\nsnap power\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn(" background=white ", r.stdout)  # settings_loaded
        for name in ("list", "games", "set", "power"):
            self.assertEqual(self.common(name), (0xFF, 0xFF, 0xFF), name)
            self.assertEqual(self.px(name, 360, 10), bgr(0xECEEF1), name)
            self.assertTrue(self.has_colour(name, 0x1B1F24), name)  # dark text
            self.assertFalse(self.has_colour(name, 0xE8EAED), name)  # none of the dark palette's text
        self.assertEqual(self.px("list", 600, 52 + 5), bgr(ACCENTS["green"]))  # the highlight

    def test_view_and_accent_from_the_settings_page(self):
        # Settings > Appearance (R1): "Theme" first, then down past "Background" to "Accent colour": Theme, Blue, Teal,
        # Green, Amber.
        script = ("waitall\nsnap list\npress START\npress R1\n" + "press RIGHT\npress DOWN\npress DOWN\n" + "press RIGHT\n" * 4 +
                  "snap set\npress B\nsnap grid\nwaitlog settings_saved\nquit\n")
        r = self.menu.go(script)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        amber = bgr(ACCENTS["amber"])
        self.assertEqual(self.px("set", 360, 46), amber)  # at once
        self.assertEqual(self.cell_px("grid", 0), amber)
        self.assertNotEqual(self.pixels("list"), self.pixels("grid"))
        with open(os.path.join(self.games, "PaperPlane", "settings.txt")) as fh:
            self.assertTrue(fh.read().endswith("theme=hangar-grid\nbackground=theme\naccent=amber\nfont=theme\ntext_size=normal\nresume_game=on\ngame_switcher=on\nbutton_sounds=on\nlanguage=en\nscreensaver_s=120\nscreensaver_sound=0\nbt_volume=10\nupdate_channel=stable\nfocus=off\nmenu_controls=on\ntap_to_power=on\n"))
        self.keep("set", "87-settings-view-accent-changed")
        # And back to the list: choosing a theme puts Accent colour back to Theme, so the list as at the start, in
        # Hangar's green.
        r = self.menu.go("waitall\npress START\npress R1\n" + "press LEFT\npress B\nsnap back\nquit\n")
        self.assertEqual(self.px("back", 600, 52 + 5), bgr(ACCENTS["green"]))
        self.assertEqual(self.pixels("back"), self.pixels("list"))

    def test_without_the_theme_s_folder_settings_offers_the_two_hangar_values(self):
        """A build without the carousel themes (no folders) leaves them out of Settings > Theme: Left from Hangar - List
        goes round to Hangar - Grid, not to Cart. With the folders, Cart is the last value (its artwork message closed
        first)."""
        theme_up = "waitall\npress START\npress R1\n" + "press LEFT\nwaittheme\n{}press B\nwaitlog settings_saved\nquit\n"
        for folder, want, closed in ((os.path.join(self.tmp, "none"), "theme=hangar-grid\n", ""),
                                     (THEMES_DIR, "theme=cart\n", "press A\n")):
            settings_file(self.games, "theme=hangar-list\n")
            r = self.menu.go(theme_up.format(closed), env={"PP_THEMES_DIR": folder})
            self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
            with open(os.path.join(self.games, "PaperPlane", "settings.txt")) as fh:
                self.assertIn(want, fh.read(), folder)

    def test_text_size_from_the_settings_page_and_the_device(self):
        """Settings > Text size: Large, one step more than the device's base step, lays
        out again at once (the title bar 64 high instead of 48) and is saved. The device's PP_TEXT_SIZE is
        its base step (Normal). The first frame is step 1's either way."""
        import hashlib
        def first_frame():
            with open(os.path.join(self.frames, "first.fb"), "rb") as fh:
                return hashlib.sha256(fh.read()).hexdigest()
        def saved():
            with open(os.path.join(self.games, "PaperPlane", "settings.txt")) as fh:
                return fh.read()
        # Settings > Appearance (R1): Theme, Background, Accent colour, Font, then "Text size".
        r = self.menu.go("waitall\nsnap list\npress START\npress R1\n" + "press DOWN\n" * 4 + "press RIGHT\nsnap set\npress B\n"
                         "snap large\nwaitlog settings_saved\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn(" text_size step=2 settings_smaller=0", r.stdout)
        self.assertNotEqual(self.px("list", 360, 56), BAR)  # step 1: the list from 52
        self.assertEqual(self.px("large", 360, 56), BAR)    # step 2: the title bar to 64
        self.assertTrue(saved().endswith("accent=theme\nfont=theme\ntext_size=large\nresume_game=on\ngame_switcher=on\nbutton_sounds=on\nlanguage=en\nscreensaver_s=120\nscreensaver_sound=0\nbt_volume=10\nupdate_channel=stable\nfocus=off\nmenu_controls=on\ntap_to_power=on\n"), saved())
        self.keep("set", "88-settings-text-size")
        self.keep("large", "89-list-large")
        # The next start: its first frame step 1's, then Large once the settings are in.
        r = self.menu.go("waitall\nsnap again\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(first_frame(), FIRST_FRAME_SHA256)
        self.assertEqual(self.px("again", 360, 56), BAR)
        # Back to Normal from the page: laid out as before at once.
        r = self.menu.go("waitall\npress START\npress R1\n" + "press DOWN\n" * 4 + "press LEFT\npress B\nsnap normal\nwaitlog settings_saved\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(self.pixels("normal"), self.pixels("list"))
        self.assertTrue(saved().endswith("accent=theme\nfont=theme\ntext_size=normal\nresume_game=on\ngame_switcher=on\nbutton_sounds=on\nlanguage=en\nscreensaver_s=120\nscreensaver_sound=0\nbt_volume=10\nupdate_channel=stable\nfocus=off\nmenu_controls=on\ntap_to_power=on\n"), saved())
        # A device whose base step is 2: Normal draws step 2 (settings.txt keeps normal), its first frame step 1's.
        settings_file(self.games, "volume=5\n")
        facts = os.path.join(self.menu.run, "device-facts")
        with open(facts, "w") as fh:
            fh.write("PP_TEXT_SIZE='2'\n")
        r = self.menu.go("waitall\nsnap dev\npress VOLUP\nwaitlog settings_saved\nquit\n", env={"PP_DEVICE_FACTS": facts})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(first_frame(), FIRST_FRAME_SHA256)
        self.assertIn("text_size=normal", r.stdout)  # settings_loaded
        self.assertIn(" text_size step=2 ", r.stdout)
        self.assertEqual(self.px("dev", 360, 56), BAR)
        self.assertTrue(saved().endswith("text_size=normal\nresume_game=on\ngame_switcher=on\nbutton_sounds=on\nlanguage=en\nscreensaver_s=120\nscreensaver_sound=0\nbt_volume=10\nupdate_channel=stable\nfocus=off\nmenu_controls=on\ntap_to_power=on\n"), saved())

    def test_about_page(self):
        """Settings > About: the last row; A opens the page (its Memory read then),
        B goes back to Settings on the About row."""
        meminfo = os.path.join(self.menu.run, "meminfo")
        with open(meminfo, "w") as fh:
            fh.write("MemTotal:        1007616 kB\nMemFree:          600000 kB\nMemAvailable:     790528 kB\n")
        r = self.menu.go("waitall\npress START\npress UP\nsnap row\npress A\nsnap about\npress A\nsnap still\n"
                         "press B\nsnap back\nquit\n", env={"PP_PROC_MEMINFO": meminfo})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(self.pixels("back"), self.pixels("row"))
        self.assertNotEqual(self.pixels("about"), self.pixels("row"))
        self.assertEqual(self.pixels("still"), self.pixels("about"))  # A does nothing there
        self.keep("about", "90-about")

    def test_sleep_and_wake_in_grid(self):
        settings_file(self.games, "theme=hangar-grid\naccent=amber\n")
        r = self.menu.go("waitall\npress DOWN\nsnap before\npress POWER\nwaitlog sleep_wake\nsnap after\nsleep 800\n"
                         "press RIGHT\nsnap moved\nquit\n", env={"PP_FAKE_SLEEP": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("host sleep", r.stdout)
        self.assertIn("screen_on reason=wake", r.stdout)
        self.assertEqual(self.pixels("before"), self.pixels("after"))
        self.assertEqual(self.cell_px("moved", 5), bgr(ACCENTS["amber"]))

    def test_launch_and_return_cost_in_both_views(self):
        """Host numbers for the launch and the way back, list against grid."""
        results = {}
        for view in ("list", "grid"):
            settings_file(self.games, f"theme=hangar-{view}\n")
            r = self.menu.go("waitall\npress A\nwait\n" + "press A\nwaitlog menu_back\n" * 5 + "quit\n")
            self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
            backs = [int(m) for m in re.findall(r"menu_back ms_since_exit=\d+ take_back_ms=\d+ draw_ms=(\d+)", r.stdout)]
            self.assertEqual(len(backs), 5, r.stdout)
            results[view] = backs
            # The game list is drawn on the way back in both views: the grid is never drawn there.
            self.assertLessEqual(r.stdout.count("grid_first_draw"), 1)
        # A host figure, printed, not pass or fail: about 50 ms or less on a quiet host.
        print(f"\nmenu_back draw_ms list={results['list']} grid={results['grid']}", file=sys.stderr)


def rendered(chip, device=None):
    """The chip's files rendered from frontend/templates (scripts/render_frontend.py), in out/frontend-files/."""
    sys.path.insert(0, os.path.join(ROOT, "scripts"))
    import render_frontend
    return render_frontend.write(chip, device)


CFG_DIR = os.path.join(rendered("rk3326"), "overlay", "frontend", "paperplane")


class TestInputTest(Base):
    """Settings > Input test (src/features/input_test.h): the last row of Apps, every button lit while held,
    B held a second to leave, the volume keys and F with them only lighting, Power as anywhere, the sticks from
    PP_FAKE_STICKS (src/platform/host/input_fake.c), and a test boot's lines."""
    ROW = "waitall\npress START\npress L1\npress UP\n"  # Settings, round to About (the last row), then Input test
    STICKS = {"PP_FAKE_STICKS": "-1800,1800,-1800,1800,-1800,1800,-1800,1800", "PP_ITEST_FREEZE": "1"}

    def setUp(self):
        super().setUp()
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))

    def test_row_screen_and_hold_b_to_leave(self):
        r = self.menu.go(self.ROW + "snap row\npress A\nsnap open\npress A\nsnap a-short\ndown A\nsnap a-held\nup A\n"
                         "press B\nsnap b-short\ndown B\nsleep 600\nsnap b-600\nsleep 600\nsnap b-1200\nup B\n"
                         "snap back\npress DOWN\nsnap about\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotEqual(self.pixels("open"), self.pixels("row"))
        self.assertEqual(self.pixels("a-short"), self.pixels("open"))   # pressed and let go: as it was
        self.assertNotEqual(self.pixels("a-held"), self.pixels("open"))  # lit while held
        self.assertEqual(self.pixels("b-short"), self.pixels("open"))   # a short B only lights
        self.assertNotEqual(self.pixels("b-600"), self.pixels("open"))   # held, lit, still open
        self.assertNotEqual(self.pixels("b-600"), self.pixels("row"))
        self.assertEqual(self.pixels("b-1200"), self.pixels("row"))     # a second: back to Settings on its row
        self.assertEqual(self.pixels("back"), self.pixels("row"))       # B's release does nothing there
        self.assertNotEqual(self.pixels("about"), self.pixels("row"))   # About after it
        self.keep("row", "92-input-test-row")
        self.keep("a-held", "93-input-test")

    def test_volume_and_light_keys_only_light(self):
        """No volume or light change while it is open (the level saved is the one before it, plus the press after it);
        as before once it is closed."""
        settings_file(self.games, "volume=10\nbrightness=5\n")
        r = self.menu.go(self.ROW + "press A\nsnap open\ndown VOLUP\nsnap vol\nsleep 700\nup VOLUP\npress VOLUP\n"
                         "press VOLDOWN\ndown F\npress VOLUP\npress VOLDOWN\nsnap f\nup F\nsleep 1700\n"
                         "down B\nsleep 1100\nup B\npress VOLUP\nwaitlog settings_saved\nquit\n", env={"pp_testlog": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        inside = out[out.index("input_test_open"):out.index("input_test_close")]
        self.assertNotIn("host volume", inside)
        self.assertNotIn("host brightness", inside)
        self.assertEqual(inside.count("input_test_key btn=VolUp down=1"), 3)
        self.assertIn("input_test_key btn=F down=1", inside)
        self.assertNotEqual(self.pixels("vol"), self.pixels("open"))
        self.assertNotEqual(self.pixels("f"), self.pixels("open"))  # F still held
        after = out[out.index("input_test_close"):]
        self.assertIn("host volume level=11", after)
        with open(os.path.join(self.games, "PaperPlane", "settings.txt")) as fh:
            self.assertTrue(fh.read().startswith("volume=11\nbrightness=5\n"))

    def test_power_tap_sleeps_hold_asks_and_a_wake_lets_go(self):
        settings_file(self.games, "power_button=ask\n")
        r = self.menu.go(self.ROW + "press A\nsnap open\ndown L1\nsnap held\npress POWER\nwaitlog sleep_wake\nsnap woke\nsleep 800\n"
                         "down POWER\nsleep 1300\nup POWER\nsnap asked\npress B\nsnap closed\nquit\n",
                         env={"PP_FAKE_SLEEP": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("sleep_enter reason=button", r.stdout)
        self.assertIn("host sleep", r.stdout)
        self.assertNotEqual(self.pixels("held"), self.pixels("open"))
        self.assertEqual(self.pixels("woke"), self.pixels("open"))   # the sleep let go of L1: still open, nothing lit
        self.assertNotEqual(self.pixels("asked"), self.pixels("open"))  # the power dialog over it
        self.assertEqual(self.pixels("closed"), self.pixels("open"))  # B closed the dialog, not the screen
        self.assertNotIn("power_off", r.stdout)

    def test_sticks_l3_r3_and_the_test_log(self):
        env = dict(self.STICKS, pp_testlog="1")
        r = self.menu.go(self.ROW + "press A\nsnap centred\nstick L 1800 0\nsnap right\nstick L 0 0\nstick R 0 -1800\n"
                         "down L3\nsnap l3\nup L3\npress R3\nwaitlog input_test_stick stick=right\nstick R 0 0\ndown B\nsleep 1100\n"
                         "up B\nquit\n", env=env)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertIn("input_test_open sticks=2 left=-1800..1800,-1800..1800 right=-1800..1800,-1800..1800 select=1 f=1 "
                      "start=1 l3=1 r3=1 vol_up=1 vol_down=1", out)
        for line in ("input_test_key btn=L3 down=1", "input_test_key btn=L3 down=0", "input_test_key btn=R3 down=1",
                     "input_test_key btn=R3 down=0", "input_test_key btn=B down=1",
                     "input_test_stick stick=left x_min=0 x_max=1800 y_min=0 y_max=0 events=4",
                     "input_test_stick stick=right x_min=0 x_max=0 y_min=-1800 y_max=0 events=2", "input_test_close by=hold_b"):
            self.assertIn(line, out)
        self.assertEqual(out.count("input_test_stick stick=right"), 2)  # the second at the close
        # At least ITEST_LOG_MS (1 s, input_test.h) after the screen opened: the first stick event, just after the open,
        # starts that window.
        self.assertGreaterEqual(ms_lines(out, "input_test_stick stick=right")[0] - ms_lines(out, " input_test_open ")[0], 1000)
        self.assertNotEqual(self.pixels("right"), self.pixels("centred"))
        self.assertNotEqual(self.pixels("l3"), self.pixels("centred"))
        self.keep("right", "94-input-test-sticks")

    def test_no_sticks_no_l3_r3_and_no_lines_without_the_word(self):
        r = self.menu.go(self.ROW + "press A\nsnap open\npress L3\nsnap l3\nstick L 1800 0\nsnap stick\n"
                         "down B\nsleep 1100\nup B\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotIn("input_test", r.stdout)
        self.assertEqual(self.pixels("l3"), self.pixels("open"))     # no L3 without a left stick
        self.assertEqual(self.pixels("stick"), self.pixels("open"))  # no stick: nothing to move
        r = self.menu.go(self.ROW + "press A\nquit\n", env={"pp_testlog": "1"})
        self.assertIn("input_test_open sticks=0 ", r.stdout)
        self.assertIn(" l3=0 r3=0 ", r.stdout)

    def facts(self, sticks):
        path = os.path.join(self.tmp, f"paperplane-device-{sticks}")
        with open(path, "w") as fh:
            fh.write(f"PP_CAP_STICKS='{sticks}'\n")
        return {"PP_DEVICE_FACTS": path}

    def test_a_one_stick_device_shows_its_stick_l3_and_r3(self):
        """A device with one stick (fact PP_CAP_STICKS 1, the RG40XX V's) whose joypad also reports a right stick's
        axes (ROCKNIX's tree for it): the left stick only, L3 and R3 with it, the right axes reach nothing. With the
        fact 2, and with none, both sticks as before; with 0, none."""
        env = dict(self.STICKS, pp_testlog="1")
        script = (self.ROW + "press A\nwaitbattery\nsnap open\nstick R 0 -1800\nsnap right\nstick R 0 0\nstick L 1800 0\n"
                  "press R3\nsleep 1100\ndown B\nsleep 1100\nup B\nquit\n")
        lines, frames = {}, {}
        for name, facts in (("one", self.facts(1)), ("two", self.facts(2)), ("none", {}), ("zero", self.facts(0))):
            r = self.menu.go(script, env=dict(env, **facts))
            self.assertEqual(r.returncode, 0, name + r.stderr + r.stdout)
            lines[name] = [l.split(" ", 1)[1] for l in r.stdout.splitlines() if " input_test_" in l]
            frames[name] = {snap: self.pixels(snap) for snap in ("open", "right")}
            if name == "one":
                self.keep("open", "95-input-test-one-stick")
        self.assertIn("input_test_open sticks=1 left=-1800..1800,-1800..1800 right=0..0,0..0 select=1 f=1 start=1 "
                      "l3=1 r3=1 vol_up=1 vol_down=1", lines["one"])
        self.assertIn("input_test_key btn=R3 down=1", lines["one"])
        self.assertFalse([l for l in lines["one"] if "stick=right" in l], lines["one"])
        self.assertIn("input_test_stick stick=left x_min=0 x_max=1800 y_min=0 y_max=0 events=2", lines["one"])
        self.assertEqual(lines["two"], lines["none"])
        self.assertIn("input_test_open sticks=2 left=-1800..1800,-1800..1800 right=-1800..1800,-1800..1800 select=1 "
                      "f=1 start=1 l3=1 r3=1 vol_up=1 vol_down=1", lines["two"])
        self.assertTrue([l for l in lines["two"] if "stick=right" in l], lines["two"])
        self.assertIn("input_test_open sticks=0 left=0..0,0..0 right=0..0,0..0 select=1 f=1 start=1 l3=0 r3=0 vol_up=1 "
                      "vol_down=1", lines["zero"])
        frame = lambda name, snap: frames[name][snap]
        self.assertEqual(frame("two", "open"), frame("none", "open"))
        self.assertNotEqual(frame("one", "open"), frame("two", "open"))
        self.assertEqual(frame("one", "right"), frame("one", "open"))  # the right axes move nothing there
        self.assertNotEqual(frame("two", "right"), frame("two", "open"))

    def test_a_device_without_volume_keys(self):
        r = self.menu.go(self.ROW + "press A\nsnap open\nquit\n", env={"PP_FAKE_NO_BUTTONS": "VOLUP,VOLDOWN"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.menu.go(self.ROW + "press A\nsnap all\nquit\n")
        self.assertNotEqual(self.pixels("open"), self.pixels("all"))


def read_cfg(path):
    """RetroArch's key = "value" lines, in order."""
    out = {}
    with open(path) as fh:
        for line in fh:
            m = re.match(r'^\s*([a-z0-9_]+)\s*=\s*"(.*)"\s*$', line)
            if m:
                out[m.group(1)] = m.group(2)
    return out


# The protected settings, in the order of frontend/templates/retroarch-protected.cfg.in.
PROTECTED = ["video_driver", "video_context_driver", "video_fullscreen", "video_windowed_fullscreen",
             "video_fullscreen_x", "video_fullscreen_y", "video_threaded", "video_rotation",
             "video_autoswitch_refresh_rate", "video_refresh_rate", "audio_driver", "audio_device", "audio_enable",
             "audio_out_rate", "input_driver", "input_joypad_driver", "input_autodetect_enable", "input_max_users",
             "input_player1_joypad_index", "libretro_directory", "system_directory", "savefile_directory",
             "savestate_directory", "screenshot_directory", "cache_directory", "core_options_path", "global_core_options",
             "sort_savefiles_enable", "sort_savestates_enable", "sort_savefiles_by_content_enable",
             "sort_savestates_by_content_enable", "rgui_config_directory", "input_remapping_directory",
             "menu_driver", "menu_show_restart_retroarch", "load_dummy_on_core_shutdown", "log_to_file"]


class TestSearch(Base):
    """The game search (src/features/search_screen.h): its button, what it finds, and a game started from it."""
    KEYS = ("1234567890", "qwertyuiop", "asdfghjkl<", "zxcvbnm >")  # < Delete, > Done; two half keys each, Space and Done three

    def setUp(self):
        super().setUp()
        for system, name in (("gba", "Mario Kart - Super Circuit (USA).gba"), ("gba", "Metroid Fusion.gba"),
                             ("gba", os.path.join("Hacks", "Mario Deluxe.gba")), ("nes", "Super Mario Bros. 3.nes"),
                             ("gb", "Pokémon Red.gb")):
            touch(os.path.join(self.games, "Roms", system, name))

    @classmethod
    def middle(cls, row, col):
        def width(k):
            return 3 if k in " >" else 2
        return 2 * sum(width(k) for k in cls.KEYS[row][:col]) + width(cls.KEYS[row][col])

    @classmethod
    def typed(cls, text, at=(1, 0)):
        """The presses that type text from key at, and the key it ends on."""
        out, (row, col) = [], at
        for ch in text:
            want = next(r for r, keys in enumerate(cls.KEYS) if ch in keys)
            while row != want:
                to = row + (1 if want > row else -1)
                mid = cls.middle(row, col)
                col = min(range(len(cls.KEYS[to])), key=lambda c: (abs(cls.middle(to, c) - mid), c))
                out.append("press DOWN" if to > row else "press UP")
                row = to
            while col != cls.KEYS[row].index(ch):
                step = 1 if cls.KEYS[row].index(ch) > col else -1
                out.append("press RIGHT" if step > 0 else "press LEFT")
                col += step
            out.append("press A")
        return "\n".join(out) + "\n", (row, col)

    def go(self, script, settings=""):
        settings_file(self.games, settings)
        r = self.menu.go(script, env={"PP_RETROARCH_PROTECTED": os.path.join(self.run_dir, "protected.cfg")})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        return r.stdout

    def rom(self):
        with open(os.path.join(self.run_dir, "ra-args")) as fh:
            return [a for a in fh.read().split("\n") if a.startswith(os.path.join(self.games, "Roms"))]

    def test_a_game_of_another_system_and_back_to_the_games_found(self):
        """X in the GBA list, "mario b": the NES game, with A; then B and Select: the keyboard, then the list as it was."""
        keys, _ = self.typed("mario b")
        out = self.go("waitall\npress A\nwait\nsnap list\npress X\nwait\nsleep 300\n" + keys + "snap typed\npress START\nsnap found\n"
                      "press A\nwaitlog menu_back\nwait\nsnap back\npress B\nsnap keys\npress SELECT\nsnap closed\nquit\n")
        self.assertIn("search_open from=GBA", out)
        self.assertIn("game_launch system=NES", out)
        self.assertEqual(self.rom(), [os.path.join(self.games, "Roms", "nes", "Super Mario Bros. 3.nes")])
        self.assertEqual(self.pixels("found"), self.pixels("back"))
        self.assertEqual(self.pixels("typed"), self.pixels("keys"))
        self.assertEqual(self.pixels("list"), self.pixels("closed"))

    def test_a_game_in_a_folder_and_y(self):
        """The folders in a system's folder are read for the search; Y starts the game afresh."""
        keys, _ = self.typed("mario deluxe")
        out = self.go("waitall\npress X\nwait\nsleep 300\n" + keys + "press START\npress Y\nwaitlog menu_back\nquit\n")
        self.assertIn("search_open from=home", out)
        self.assertEqual(self.rom(), [os.path.join(self.games, "Roms", "gba", "Hacks", "Mario Deluxe.gba")])
        with open(os.path.join(self.run_dir, "ra-env")) as fh:
            self.assertIn("PP_FRESH_START=1\n", fh.read())

    def test_a_game_on_several_disks(self):
        """Found once, as its .m3u, and started in the emulator chosen for its system."""
        amiga = os.path.join(self.games, "Roms", "amiga")
        for disk in ("Zool (Disk 1).adf", os.path.join("Zool", "Zool (Disk 2).adf")):
            touch(os.path.join(amiga, disk))
        touch(os.path.join(amiga, "Zool.m3u"), b"Zool (Disk 1).adf\nZool/Zool (Disk 2).adf\n")
        out = self.go("waitall\npress X\nwait\nsleep 300\n" + self.typed("zool amiga")[0] + "press START\npress DOWN\npress A\nwaitlog menu_back\nquit\n",
                      "amiga_emulator=arqm68k\n")
        self.assertRegex(out, r"game_launch system=AMIGA core=\S+/arq_m68k_libretro.so rom=")
        self.assertEqual(self.rom(), [os.path.join(amiga, "Zool.m3u")])

    def test_media_folders_hold_no_games(self):
        """One game found, though PICO-8's games are .png files too: nothing in the folders of pictures, clips and manuals."""
        pico8 = os.path.join(self.games, "Roms", "pico8")
        hidden = ("boxart", "images", "videos", "Imgs", "manuals", "media")
        touch(os.path.join(pico8, "Celeste.p8.png"))
        for folder in hidden:
            touch(os.path.join(pico8, folder, "Celeste-thumb.png"))
            touch(os.path.join(pico8, folder, "More", "Celeste Two.p8.png"))
        out = self.go("waitall\npress X\nwait\nwaitworker\n" + self.typed("celeste")[0] +
                      "press START\npress UP\npress A\nwaitlog menu_back\nquit\n")
        self.assertEqual(self.rom(), [os.path.join(pico8, "Celeste.p8.png")])
        read = re.findall(r" folder_read .* path=\S+/Roms/(\S+)\n", out)
        self.assertIn("gba/Hacks", read)
        self.assertEqual([p for p in read if p.startswith("pico8")], ["pico8"])

    def test_b_held_ends_with_the_screen_it_was_pressed_on(self):
        """B held on the games found goes back to the text, which stays; on an empty search it closes it, and the list stays."""
        keys, _ = self.typed("mario")
        self.go("waitall\npress A\nwait\nsnap list\npress X\nwait\nsleep 300\ndown B\nsleep 1100\nup B\nsnap closed\npress X\nwait\n" + keys
                + "snap typed\npress START\ndown B\nsleep 1100\nup B\nsnap kept\nquit\n")
        self.assertEqual(self.pixels("list"), self.pixels("closed"))
        self.assertEqual(self.pixels("typed"), self.pixels("kept"))

    def test_more_folders_than_the_queue_has_room_for(self):
        """Opened while the systems are still read, with a system of many folders: the folders push the other systems' lists
        out of the worker's queue, and they are asked for again."""
        for i in range(300):
            touch(os.path.join(self.games, "Roms", "gba", "%03d" % i, "Game %03d.gba" % i))
        gate = os.path.join(self.games, "gate")
        keys, _ = self.typed("mario bros")
        settings_file(self.games, "")
        r = self.menu.go("waitcount 1 folder_read\npress X\nsleep 300\n" f"run touch {gate}\nwaitall\n" + keys
                         + "press START\npress A\nwaitlog menu_back\nquit\n",
                         env={"PP_FAKE_LISTS_GATE": gate, "PP_RETROARCH_PROTECTED": os.path.join(self.run_dir, "protected.cfg")})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        first = next(ln for ln in r.stdout.splitlines() if " folder_read " in ln)
        self.assertTrue(first.endswith("/Roms/gba"), first)
        self.assertEqual(self.rom(), [os.path.join(self.games, "Roms", "nes", "Super Mario Bros. 3.nes")])

    def test_accents_delete_and_nothing_found(self):
        """An accent needs no key; B deletes, and with no text left closes; with nothing found Start stays."""
        keys, at = self.typed("pokemon")
        out = self.go("waitall\nsnap home\npress X\nwait\n" + keys + "press START\npress A\nwaitlog menu_back\npress B\n"
                      + self.typed("q", at)[0] + "press START\nsnap none\n" + "press B\n" * 8 + "snap cleared\npress B\nsnap closed\nquit\n")
        self.assertEqual(self.rom(), [os.path.join(self.games, "Roms", "gb", "Pokémon Red.gb")])
        self.assertEqual(out.count("game_launch"), 1, out)
        self.assertNotEqual(self.pixels("none"), self.pixels("cleared"))
        self.assertEqual(self.pixels("home"), self.pixels("closed"))

    def test_its_button(self):
        """Settings > Hotkeys > Search games: Select or Off instead of X."""
        out = self.go("waitall\npress X\npress SELECT\nwait\nquit\n", "search_button=select\n")
        self.assertEqual(out.count("search_open"), 1, out)
        out = self.go("waitall\npress X\npress SELECT\nwait\nquit\n", "search_button=off\n")
        self.assertNotIn("search_open", out)

    def test_its_row_and_the_reset(self):
        """The first row of Settings > Hotkeys; Reset to defaults puts it back with the others."""
        env = {"PP_RETROARCH_CFG": os.path.join(CFG_DIR, "retroarch.cfg")}
        for keys, want in (("press RIGHT\n", ["search_button=select"]), ("press UP\npress A\npress A\n", [])):
            r = self.menu.go("waitall\npress START\npress R1\npress R1\n" + keys + "quit\n", env=env)
            self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
            with open(os.path.join(self.games, "PaperPlane", "settings.txt")) as fh:
                self.assertEqual([l for l in fh.read().splitlines() if l.startswith("search_button")], want)  # X: no line


class TestHotkeys(Base):
    """Settings > Hotkeys (src/features/hotkeys.h): RetroArch's hotkeys read from its files when Settings opens and when
    the tab is entered, each change written to the saved settings on GAMES as RetroArch's own save would hold it (only
    the changed hotkeys' lines; a value equal to the root's as no line); A, a button: changed; a button another hotkey
    has: asked, A swaps; the hotkey button refused for an action; B cancels; X clears; Reset to defaults; a hotkey
    retroarch-append.cfg sets is shown and not changed. The V4's root file (CFG_DIR): F the hotkey button, Up 8,
    Select 12, Y 3, R1 5, L2 6."""
    # General, Appearance, then Hotkeys (no Wi-Fi here): its rows as hotkeys.h orders them.
    TAB = "waitall\npress START\npress R1\npress R1\n"
    HOTKEY = TAB + "press DOWN\n"  # the hotkey button, under Search games (TestSearch)
    SAVE = HOTKEY + "press DOWN\n" * 3  # Save state

    def saved(self):
        return os.path.join(self.games, "PaperPlane", "retroarch.cfg")

    def put(self, path, text):
        touch(path, text.encode())

    def text(self):
        with open(self.saved()) as fh:
            return fh.read()

    def go(self, script, env=None):
        e = {"PP_RETROARCH_CFG": os.path.join(CFG_DIR, "retroarch.cfg")}
        e.update(env or {})
        r = self.menu.go(script + "quit\n", env=e)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        return r

    def test_the_tab_and_its_rows(self):
        r = self.go(self.TAB + "snap tab\n")
        self.assertIn("host settings_tab Hotkeys", r.stdout)
        rows = [l for l in r.stdout.splitlines() if " host settings_rows " in l][-1].split(" host settings_rows ", 1)[1]
        self.assertIn(",tab-hotkeys,search-button,hk-hotkey,hk-ff-hold,hk-ff-toggle,hk-save,hk-load,hk-slot-minus,hk-slot-plus,hk-fps,"
                      "hk-screenshot,hk-menu,hk-quit,hk-switch,hk-dpad-stick,hk-reset,tab-apps,", rows)
        self.assertEqual(r.stdout.count(" hotkeys_read saved=0 locked=0"), 2)  # Settings opened, the tab entered
        self.keep("tab", "hotkeys-01-tab")

    def test_a_button_writes_only_its_line(self):
        self.put(self.saved(), '# mine\nvideo_smooth = "true"\ninput_save_state_btn = "3"\n')
        r = self.go(self.SAVE + "snap row\npress A\nsnap capture\npress UP\nwaitlog hotkeys_saved\nsnap done\n")
        self.assertEqual(self.text(), '# mine\nvideo_smooth = "true"\ninput_save_state_btn = "8"\n')
        self.assertIn("hotkeys_saved changed=8 ", r.stdout)
        self.keep("capture", "hotkeys-02-capture")
        # The default again: no line at all.
        self.go(self.SAVE + "press A\npress L2\nwaitlog hotkeys_saved\n")
        self.assertEqual(self.text(), '# mine\nvideo_smooth = "true"\n')

    def test_a_new_saved_file_is_read_by_the_next_launch(self):
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        self.go(self.SAVE + "press A\npress UP\nwaitlog hotkeys_saved\npress B\npress B\npress A\nwait\npress A\n"
                "waitlog menu_back\n")
        self.assertEqual(self.text(), 'input_save_state_btn = "8"\n')
        with open(os.path.join(self.run_dir, "ra-args")) as fh:
            a = fh.read().split("\n")
        self.assertEqual(a[a.index("--appendconfig") + 1].split("|")[0], self.saved())

    def test_a_button_in_use_asks_and_swaps(self):
        r = self.go(self.SAVE + "press A\npress R1\nsnap ask\npress B\nsnap kept\npress A\npress R1\npress A\n"
                    "waitlog hotkeys_saved\nsnap swapped\n")
        self.assertEqual(self.text(), 'input_hold_fast_forward_btn = "6"\ninput_save_state_btn = "5"\n')
        self.assertEqual(r.stdout.count(" hotkeys_saved "), 1)  # B left both as they were
        self.keep("ask", "hotkeys-03-in-use")
        # The hotkey button: Start (Quit game's) asks too; swapped, Quit game is F+... F.
        self.go(self.HOTKEY + "press A\npress START\npress A\nwaitlog hotkeys_saved\n")
        self.assertIn('input_enable_hotkey_btn = "13"\ninput_exit_emulator_btn = "16"\n', self.text())

    def test_b_cancels_and_the_hotkey_button_is_refused(self):
        r = self.go(self.SAVE + "press A\npress B\npress A\npress F\nsnap refused\n")
        self.assertFalse(os.path.exists(self.saved()))
        self.assertIn("host banner F is the hotkey button", r.stdout)
        self.keep("refused", "hotkeys-04-refused")

    def test_x_clears_and_reset_puts_the_defaults_back(self):
        self.put(self.saved(), 'audio_latency = "64"\n')
        self.go(self.SAVE + "press X\nwaitlog hotkeys_saved\nsnap cleared\n")
        self.assertEqual(self.text(), 'audio_latency = "64"\ninput_save_state_btn = "nul"\n')
        self.keep("cleared", "hotkeys-05-cleared")
        # X on the hotkey button does nothing (it can't be cleared).
        r = self.go(self.HOTKEY + "press X\nsleep 200\n")
        self.assertNotIn("hotkeys_saved", r.stdout)
        r = self.go(self.TAB + "press UP\nsnap reset-row\npress A\nsnap ask\npress B\npress A\npress A\nwaitlog hotkeys_saved\n")
        self.assertEqual(self.text(), 'audio_latency = "64"\n')
        self.keep("ask", "hotkeys-06-reset")

    def test_what_the_tab_cant_show_and_retroarch_append_cfg(self):
        self.put(self.saved(), 'input_state_slot_decrease_axis = "+3"\ninput_fps_toggle_btn = "40"\n')
        self.put(os.path.join(self.games, "PaperPlane", "retroarch-append.cfg"), 'input_load_state_btn = "nul"\n')
        r = self.go(self.SAVE + "press DOWN\nsnap other\npress A\npress X\nsleep 200\n")
        self.assertIn("hotkeys_read saved=1 locked=16", r.stdout)
        self.assertIn("host banner Set in retroarch-append.cfg", r.stdout)
        self.assertNotIn("hotkeys_saved", r.stdout)
        self.keep("other", "hotkeys-07-other-and-locked")
        # A new button for a stick's bind: the stick's line goes, the button's is written.
        self.go(self.SAVE + "press DOWN\npress DOWN\npress A\npress UP\nwaitlog hotkeys_saved\n")
        self.assertEqual(self.text(), 'input_fps_toggle_btn = "40"\ninput_state_slot_decrease_btn = "8"\n')

    def test_switch_game_is_a_hotkey_like_the_others(self):
        """Switch game: Select, F+Select in the hint; changed, swapped with another's and put back."""
        row = self.TAB + "press UP\npress UP\npress UP\n"
        self.go(row + "snap row\npress A\npress UP\nwaitlog hotkeys_saved\n")
        self.assertEqual(self.text(), 'input_switch_game_btn = "8"\n')
        self.keep("row", "hotkeys-08-switch-game")
        os.remove(self.saved())
        self.go(self.SAVE + "press A\npress SELECT\nsnap ask\npress A\nwaitlog hotkeys_saved\n")
        self.assertEqual(self.text(), 'input_save_state_btn = "12"\ninput_switch_game_btn = "6"\n')
        self.go(self.TAB + "press UP\npress A\npress A\nwaitlog hotkeys_saved\n")
        self.assertEqual(self.text(), "")

    def test_d_pad_as_stick_is_a_hotkey_like_the_others(self):
        """The last one: A, F+A in the hint; changed, and put back by the reset."""
        self.go(self.TAB + "press UP\npress UP\nsnap row\npress A\npress UP\nwaitlog hotkeys_saved\n")
        self.assertEqual(self.text(), 'input_dpad_stick_btn = "8"\n')
        self.keep("row", "hotkeys-09-dpad-stick")
        self.go(self.TAB + "press UP\npress A\npress A\nwaitlog hotkeys_saved\n")
        self.assertEqual(self.text(), "")

    def test_without_the_root_file_no_tab(self):
        r = self.go("waitall\npress START\nwaitlog host settings_rows\n", env={"PP_RETROARCH_CFG": "/cfg/retroarch.cfg"})
        self.assertIn("hotkeys_read root=none", r.stdout)
        self.assertNotIn("tab-hotkeys", r.stdout)


class TestRetroArchSettings(Base):
    """RetroArch's own menu, its saved settings, the protected ones, reset, and how a run ends."""

    def events(self, stdout):
        return [line.split()[1] for line in stdout.splitlines() if len(line.split()) > 1]

    def args(self):
        with open(os.path.join(self.run_dir, "ra-args")) as fh:
            return fh.read().split("\n")

    def append_list(self):
        a = self.args()
        return a[a.index("--appendconfig") + 1].split("|")

    def saved(self):
        return os.path.join(self.games, "PaperPlane", "retroarch.cfg")

    def protected(self):
        return os.path.join(self.run_dir, "protected.cfg")

    def go(self, script, env=None, **kw):
        e = {"PP_RETROARCH_PROTECTED": self.protected()}
        e.update(env or {})
        return self.menu.go(script, env=e, **kw)

    def test_hotkey_f_x_and_no_clash(self):
        cfg = read_cfg(os.path.join(CFG_DIR, "retroarch.cfg"))
        self.assertEqual(cfg["input_enable_hotkey_btn"], "16")  # F
        self.assertEqual(cfg["input_player1_x_btn"], "2")
        self.assertEqual(cfg["input_menu_toggle_btn"], cfg["input_player1_x_btn"])
        self.assertEqual(cfg["input_menu_toggle_gamepad_combo"], "0")
        hotkeys = {k: v for k, v in cfg.items() if k.startswith("input_") and k.endswith("_btn")
                   and not k.startswith("input_player") and k != "input_enable_hotkey_btn" and v != "nul"}
        # F held: Start, R1 fast forward (hold), L1 fast forward on or off, L2 save, R2 load, Left/Right the state slot,
        # Y the FPS, X RetroArch's menu, Select and A the menu's Switch game and D-pad as stick (Settings > Hotkeys' defaults, src/features/hotkeys.h).
        self.assertEqual(hotkeys, {"input_exit_emulator_btn": "13", "input_hold_fast_forward_btn": "5",
                                   "input_toggle_fast_forward_btn": "4", "input_save_state_btn": "6",
                                   "input_load_state_btn": "7", "input_state_slot_decrease_btn": "10",
                                   "input_state_slot_increase_btn": "11", "input_fps_toggle_btn": "3",
                                   "input_menu_toggle_btn": "2", "input_switch_game_btn": "12", "input_dpad_stick_btn": "1"})
        self.assertEqual(cfg["input_screenshot_btn"], "nul")
        self.assertEqual(cfg["video_font_enable"], "true")  # notifications, as upstream: the hotkeys' messages
        self.assertEqual(cfg["menu_show_load_content_animation"], "false")  # but no animation at a game's start
        self.assertEqual(len(set(hotkeys.values())), len(hotkeys))  # no two on one button
        self.assertEqual(cfg["menu_driver"], "rgui")
        # Auto save and load state stay off, and the quit cost: nothing saved at quit
        # unless the user asks.
        for key in ("savestate_auto_save", "savestate_auto_load", "config_save_on_exit"):
            self.assertEqual(cfg[key], "false", key)
        # RetroArch's own defaults: automatic overrides, remaps, shader
        # presets and game options on, looked for under GAMES/PaperPlane/retroarch.
        for key in ("auto_overrides_enable", "auto_remaps_enable", "auto_shaders_enable", "game_specific_options"):
            self.assertEqual(cfg[key], "true", key)
        self.assertEqual(cfg["rgui_config_directory"], "/mnt/games/PaperPlane/retroarch/config")
        self.assertEqual(cfg["input_remapping_directory"], "/mnt/games/PaperPlane/retroarch/remaps")

    def test_protected_list_and_values(self):
        base = read_cfg(os.path.join(CFG_DIR, "retroarch.cfg"))
        prot = read_cfg(os.path.join(CFG_DIR, "retroarch-protected.cfg"))
        self.assertEqual(list(prot), PROTECTED)
        for k, v in prot.items():
            self.assertEqual(base.get(k), v, k)  # the same as the root's: protecting changes nothing
        for k in ("savestate_auto_save", "savestate_auto_load", "config_save_on_exit", "video_shader_enable",
                  "input_enable_hotkey_btn", "input_exit_emulator_btn", "input_menu_toggle_btn"):
            self.assertNotIn(k, prot)  # the user's choices

    def test_no_saved_settings_launch_is_as_before(self):
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        r = self.go("waitall\npress A\nwait\npress A\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("ra_config saved=0", r.stdout)
        a = self.args()
        user = os.path.join(self.games, "PaperPlane", "retroarch-append.cfg")
        # Exactly the arguments of a launch without saved settings: nothing more is read.
        self.assertEqual(a[:9], ["--verbose", "--config", "/cfg/retroarch.cfg", "--appendconfig",
                                 os.path.join(self.run_dir, "retroarch-runtime.cfg") + "|" + user, "-L",
                                 os.path.join(self.cores, "mgba_libretro.so"),
                                 os.path.join(self.games, "Roms", "gba", "G.gba"), ""])
        with open(os.path.join(self.run_dir, "ra-env")) as fh:
            env = fh.read()
        self.assertIn("PP_RA_CONFIG_FROM=/cfg/retroarch.cfg\n", env)
        self.assertIn(f"PP_RA_CONFIG_SAVE={self.saved()}\n", env)
        self.assertIn("PP_RA_CONFIG_DEFAULTS=/frontend/paperplane/retroarch-defaults.cfg\n", env)
        self.assertFalse(os.path.exists(self.saved()))
        self.assertFalse(os.path.exists(os.path.join(self.games, "PaperPlane", "retroarch")))

    def test_y_on_a_game_starts_it_fresh(self):
        """Y on a game in a list: the game from its start (PP_FRESH_START for the launch; RetroArch loads no state
        unasked); Y on the systems page or on a folder starts nothing."""
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        r = self.go("waitall\npress Y\nsleep 200\npress A\nwait\npress Y\nwaitlog menu_back\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(r.stdout.count("game_launch system=GBA"), 1, r.stdout)
        self.assertIn(os.path.join(self.games, "Roms", "gba", "G.gba"), self.args())
        with open(os.path.join(self.run_dir, "ra-env")) as fh:
            self.assertIn("PP_FRESH_START=1\n", fh.read())
        os.remove(os.path.join(self.games, "Roms", "gba", "G.gba"))
        touch(os.path.join(self.games, "Roms", "gba", "Sub", "S.gba"))
        r = self.go("waitall\npress A\nwait\npress Y\nsleep 300\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotIn("game_launch", r.stdout)

    def test_settings_rows_and_retroarch_menu(self):
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        # Apps (L1 from General goes round to it): up from the top goes round to "Input test", then "Reset RetroArch",
        # then "Open RetroArch".
        r = self.go("waitall\npress START\nsnap top\npress L1\npress UP\npress UP\npress UP\nsnap row\npress A\nwait\nsnap back\n"
                    "press DOWN\nsnap reset_row\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        ev = self.events(r.stdout)
        for name in ("ra_menu_launch", "game_exit", "menu_back"):
            self.assertIn(name, ev, r.stdout)
        self.assertNotIn("game_launch", ev)
        # As a game's launch: RetroArch starts, then Settings fades to black while it does.
        self.assertRegex(r.stdout, r"game_spawn since_key_ms=\d+\n")
        self.assertRegex(r.stdout, r"launch_fade kind=fade frames=\d+ label=0 why=ended ")
        self.assertFalse(os.path.exists(os.path.join(self.frames, "launching.fb")))
        a = self.args()
        self.assertEqual(a[:4], ["--verbose", "--config", "/cfg/retroarch.cfg", "--appendconfig"])
        self.assertEqual(a[5], "--menu")
        self.assertNotIn("-L", a)
        with open(os.path.join(self.run_dir, "retroarch-runtime.cfg")) as fh:
            runtime = fh.read()
        self.assertIn(f'system_directory = "{self.games}/Bios"\n', runtime)
        self.assertNotIn("core_options_path", runtime)
        # No game: retroarch.cfg's Saves and States (saves_layout.h); the screenshots' folder made.
        self.assertNotIn("savefile_directory", runtime)
        self.assertNotIn("savestate_directory", runtime)
        self.assertTrue(os.path.isdir(os.path.join(self.games, "Screenshots")))
        # Notifications: retroarch.cfg's (on, as upstream), for games and RetroArch's own menu alike.
        self.assertNotIn("video_font_enable", runtime)
        # Back on the same Settings row, with nothing else changed. (The display line below the
        # rows now has the refresh rate the game's start read.)
        rows = 720 * 4 * (52 + 12 * 27)
        self.assertEqual(self.pixels("row")[:rows], self.pixels("back")[:rows])
        self.assertNotEqual(self.pixels("top"), self.pixels("row"))
        self.keep("top", "90-settings-top")
        self.keep("row", "91-settings-retroarch")
        self.keep("reset_row", "92-settings-reset-row")

    def test_card_not_ready_no_retroarch_menu(self):
        r = self.go("snap x\npress START\npress L1\npress UP\npress UP\npress UP\npress A\nsnap y\nquit\n",
                    env={"PP_FAKE_MOUNT_FAIL": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotIn("ra_menu_launch", r.stdout)

    def test_first_save_then_every_launch_reads_it(self):
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        r = self.go("waitall\npress START\npress L1\npress UP\npress UP\npress UP\npress A\nwait\npress DOWN\nsnap saved\npress B\n"
                    "press A\nwait\npress A\nwaitlog menu_back\nquit\n", env={"FAKE_RA_MODE": "save"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn(f"ra_config_saved path={self.saved()}", r.stdout)
        self.assertTrue(os.path.exists(self.saved()))
        # The game after it: saved, then protected, then runtime, then the user's append file.
        self.assertEqual(self.append_list(), [self.saved(), self.protected(),
                                              os.path.join(self.run_dir, "retroarch-runtime.cfg"),
                                              os.path.join(self.games, "PaperPlane", "retroarch-append.cfg")])
        self.keep("saved", "93-settings-saved-in-use")
        # And after a restart, from the card.
        r = self.go("waitall\npress A\nwait\npress A\nquit\n")
        self.assertIn("ra_config saved=1", r.stdout)
        self.assertEqual(self.append_list()[:2], [self.saved(), self.protected()])

    def test_a_marker_for_another_file_is_not_taken(self):
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        ra = os.path.join(self.run_dir, "fake-ra")
        with open(ra) as fh:
            text = fh.read()
        exec_cache.install(ra, text.replace('echo "PP_TIMING ra_main 1000"', 'echo "PP_CONFIG_SAVED /elsewhere/my.cfg"\necho "PP_TIMING ra_main 1000"'))
        r = self.go("waitall\npress A\nwait\npress A\nwaitlog menu_back\npress A\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotIn("ra_config_saved", r.stdout)
        self.assertEqual(len(self.append_list()), 2)

    @linux(LINUX_FS)
    def test_reset_asks_then_removes_everything(self):
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        touch(self.saved(), b'video_driver = "vulkan"\n')
        folder = os.path.join(self.games, "PaperPlane", "retroarch")
        touch(os.path.join(folder, "config", "gpSP", "gpSP.cfg"), b"x")
        touch(os.path.join(folder, "config", "gpSP", "G.cfg"), b"x")
        touch(os.path.join(folder, "remaps", "gpSP", "gpSP.rmp"), b"x")
        keep = os.path.join(self.games, "PaperPlane", "retroarch-append.cfg")
        settings_file(self.games, "volume=12\n")
        r = self.go("waitall\npress START\npress L1\npress UP\npress UP\nsnap row\npress A\nsnap ask\npress B\nsnap cancelled\n"
                    "press A\npress A\nsnap done\npress B\npress A\nwait\npress A\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("ra_config saved=1", r.stdout)
        self.assertEqual(r.stdout.count(" ra_reset "), 1, r.stdout)  # B said no the first time
        self.assertIn("ra_reset removed=9 ok=1", r.stdout)  # retroarch.cfg, 3 files, 5 folders
        self.assertFalse(os.path.exists(self.saved()))
        self.assertFalse(os.path.exists(folder))
        self.assertTrue(os.path.exists(keep))  # the user's own file stays
        with open(os.path.join(self.games, "PaperPlane", "settings.txt")) as fh:
            self.assertEqual(fh.read(), "volume=12\n")  # the menu's own settings stay
        self.assertEqual(len(self.append_list()), 2)  # the next game: the defaults
        self.assertNotEqual(self.pixels("row"), self.pixels("ask"))
        self.assertEqual(self.pixels("row"), self.pixels("cancelled"))
        self.keep("ask", "94-reset-ask")
        self.keep("done", "95-reset-done")

    @linux(LINUX_PROC)
    def test_power_hold_one_sigterm_and_logged(self):
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        # Held, let go, held again while RetroArch is still saving: still one SIGTERM.
        script = ("waitall\npress A\nwait\npress A\ningame down POWER\ningame sleep 1100\n"
                  "ingame up POWER\ningame down POWER\ningame sleep 1100\ningame up POWER\nsleep 2500\nquit\n")
        r = self.go(script, env={"FAKE_RA_MODE": "slowterm"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(r.stdout.count("asking the game to stop: Power held"), 1, r.stdout)
        with open(os.path.join(self.run_dir, "ra-args")) as fh:
            self.assertEqual(fh.read().count("got-term"), 1)
        self.assertIn("game_exit rc=0", r.stdout)
        self.assertRegex(r.stdout, r" game_stop after_ms=\d+ killed=0")

    @linux(LINUX_PROC)
    def test_hung_retroarch_is_killed_after_5_s(self):
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        # No resume state and no switcher save asked for: the 5 s stop (TestResume and TestSwitcher: 20 s).
        settings_file(self.games, "resume_game=off\ngame_switcher=off\n")
        r = self.go("waitall\npress A\nwait\npress A\ningame down POWER\nsleep 7000\nquit\n",
                    env={"FAKE_RA_MODE": "ignore"}, timeout=40)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("game did not stop, killing it", r.stdout)
        m = re.search(r" game_stop after_ms=(\d+) killed=1", r.stdout)
        self.assertTrue(m, r.stdout)
        self.assertGreaterEqual(int(m.group(1)), 5000)
        self.assertIn("game_exit rc=137", r.stdout)
        # The upper bound as logic, not a clock: the stop's limit is KILL_AFTER_MS, 5 s, the shutdown's
        # wait for a game (PaperPlane shutdown.sh GAME_STOP_TRIES), and below the resume path's 20 s.
        with open(os.path.join(ROOT, "src", "core", "main.c")) as fh:
            src = fh.read()
        consts = dict(re.findall(r"^#define (KILL_AFTER_(?:RESUME_)?MS) (\d+)$", src, re.M))
        self.assertEqual(consts.get("KILL_AFTER_MS"), "5000", consts)
        self.assertLess(int(consts["KILL_AFTER_MS"]), int(consts["KILL_AFTER_RESUME_MS"]))

    @linux(LINUX_PROC)
    def test_base_power_off_during_a_game_sends_no_second_sigterm(self):
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        r = self.go("waitall\npress A\nwait\npress A\nsleep 3000\nquit\n", env={"FAKE_RA_MODE": "baseterm"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        with open(os.path.join(self.run_dir, "ra-args")) as fh:
            self.assertEqual(fh.read().count("got-term"), 1)
        self.assertIn("game_exit rc=0", r.stdout)
        self.assertRegex(r.stdout, r" game_stop after_ms=\d+ killed=0")
        self.assertIn("menu_exit", r.stdout)

    def test_alarm_stop_is_graceful_and_logged(self):
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        settings_file(self.games, "sleep_poweroff_s=300\n")
        script = "waitall\npress A\nwait\npress A\ningame down POWER\ningame up POWER\nsleep 3000\nquit\n"
        r = self.go(script, env={"FAKE_RA_MODE": "slowterm", "PP_FAKE_SLEEP": "alarm"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        with open(os.path.join(self.run_dir, "ra-args")) as fh:
            self.assertEqual(fh.read().count("got-term"), 1)
        self.assertRegex(r.stdout, r" game_stop after_ms=\d+ killed=0")
        self.assertLess(r.stdout.index("game_exit rc=0"), r.stdout.index("power_off reason=asleep"))

    def test_power_hold_stops_retroarch_menu_too(self):
        r = self.go("waitall\npress START\npress L1\npress UP\npress UP\npress UP\npress A\ningame down POWER\n"
                    "waitlog game_exit rc=\nquit\n", env={"FAKE_RA_MODE": "wait"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("ra_menu_launch", r.stdout)
        self.assertIn("game_exit rc=0", r.stdout)
        with open(os.path.join(self.run_dir, "ra-args")) as fh:
            self.assertIn("got-term", fh.read())


class TestResume(Base):
    """Resume into game: a Power hold in a game, or Auto power
    off from a game's sleep, saves a resume state through RetroArch (the stand-in plays 0003-resume-into-game.patch's
    part) and powers off; the next start goes straight back into that game; every failure is a normal start."""
    HOLD = "waitall\npress A\nwait\npress A\ningame down POWER\nsleep 2000\nquit\n"
    # The menu after a start, a resumed game's included: every system read, nothing loading, the title bar's battery in.
    AFTER = "waitall\nwait\nwaitbattery\n"
    ROM = "Metroid (USA).gba"

    def setUp(self):
        super().setUp()
        touch(os.path.join(self.games, "Roms", "gba", self.ROM), b"rom bytes")
        self.marker = os.path.join(self.games, "PaperPlane", "resume", "resume.txt")
        self.state = os.path.join(self.games, "PaperPlane", "resume", "game.state")

    def ra_args(self):
        with open(os.path.join(self.run_dir, "ra-args")) as fh:
            return fh.read()

    def ra_env(self):
        with open(os.path.join(self.run_dir, "ra-env")) as fh:
            return fh.read()

    @staticmethod
    def resume_events(out):
        """The resume lines of a run's log (resume_found, resume_skipped, resume_launch, ...): their event names."""
        return [w[1] for w in (line.split() for line in out.splitlines()) if len(w) > 1 and w[1].startswith("resume_")]

    def keys(self):
        with open(self.marker) as fh:
            return dict(line.split("=", 1) for line in fh.read().splitlines())

    def hold(self, env=None, settings=None):
        if settings is not None:
            settings_file(self.games, settings)
        e = {"FAKE_RA_MODE": "wait"}
        e.update(env or {})
        r = self.menu.go(self.HOLD, env=e)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        return r.stdout

    def boot(self, script=AFTER + "snap after\nquit\n", env=None):
        r = self.menu.go(script, env=env)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        return r.stdout

    @linux(LINUX_SYNC)
    def test_hold_saves_dark_and_powers_off(self):
        out = self.hold()
        self.assertIn("game_stop_poweroff reason=hold resume=1", out)
        # Dark at the hold, before the stop, then muted; the light never comes back.
        stop = out.index("game_stop_poweroff")
        self.assertIn("host backlight off", out[out.index("game_launch"):stop])
        self.assertIn("host volume level=0", out[stop:out.index(" game_exit ")])
        self.assertNotIn("host backlight on", out[stop:])
        self.assertIn("resume ok", self.ra_args())  # the request reached RetroArch, one SIGTERM
        self.assertEqual(self.ra_args().count("got-term"), 1)
        self.assertRegex(out, r"resume_save result='ok bytes=14 raw=14 ms=1' rc=0 marker=1 stop_ms=\d+")
        self.assertLess(out.index("game_exit rc=0"), out.index("resume_save"))
        self.assertLess(out.index("resume_save"), out.index("power_off reason=hold"))
        with open(os.path.join(self.run_dir, "request")) as fh:
            self.assertEqual(fh.read().strip(), "poweroff")
        k = self.keys()
        rom = os.path.join(self.games, "Roms", "gba", self.ROM)
        st = os.stat(rom)
        self.assertEqual((k["version"], k["system"], k["rom"], k["rom_size"], k["rom_mtime"]),
                         ("1", "GBA", rom, str(st.st_size), str(int(st.st_mtime))))
        self.assertEqual((k["core"], k["core_size"]), (os.path.join(self.cores, "mgba_libretro.so"), "0"))
        self.assertTrue(k["core_id"].startswith("mtime:"))  # the stand-in core is no ELF file
        self.assertEqual((k["state"], k["state_size"], k["why"]), ("game.state", "14", "hold"))
        self.assertEqual(os.path.getsize(self.state), 14)
        self.assertFalse(os.path.exists(self.marker + ".tmp"))
        self.assertFalse(os.path.exists(os.path.join(self.run_dir, "resume-result")))

    @linux(LINUX_SYNC)
    def test_diagnostic_logs_are_on_before_a_resumed_game_starts(self):
        # So that a crash in the resumed game is logged too.
        self.hold(settings="diag_logs=on\n")
        out = self.boot("ingame sleep 300\n" + self.AFTER + "quit\n")
        self.assertIn(" resume=1\n", out)
        self.assertLess(out.index(" diag_logs on=1"), out.index(" game_launch "))

    @linux(LINUX_SYNC)
    def test_next_start_goes_straight_back_into_the_game(self):
        self.hold()
        if os.path.exists(os.path.join(self.frames, "launching.fb")):
            os.remove(os.path.join(self.frames, "launching.fb"))  # the first run's Starting, if it came
        out = self.boot("ingame sleep 300\n" + self.AFTER + "snap after\nquit\n")
        with open(os.path.join(self.frames, "after.fb"), "rb") as fh:
            resumed = fh.read()
        ev = [line.split()[1] for line in out.splitlines() if len(line.split()) > 1]
        self.assertIn("resume_found system=GBA state=game.state state_size=14 why=hold", out)
        self.assertIn("load " + self.state, self.ra_args())
        self.assertIn("PP_RESUME_LOAD=" + self.state, self.ra_env())
        self.assertRegex(out, r"game_launch system=GBA core=\S+mgba_libretro.so rom=.+ resume=1\n")  # nothing more: no test boot
        self.assertNotIn("PP_RESUME_TESTLOG", self.ra_env())
        self.assertNotIn("PP_FADE_IN_MS", self.ra_env())  # the Resuming screen goes on into the game: no fade-in
        self.assertNotIn("resume_screen", out)
        # Before the menu's own start: no systems read, no sound set-up twice; the Resuming screen, no title bar.
        self.assertLess(ev.index("resume_found"), ev.index("resume_launch"))
        self.assertLess(ev.index("game_exit"), ev.index("systems_ready"))
        self.assertLess(out.index("host audio_setup"), out.index("game_launch"))
        self.assertEqual(ev.count("hardware_setup"), 1)
        panel = self.pixels("launching")
        self.assertFalse(row_has_text(panel, 0, 60, b"\0\0\0"))  # black where the title bar would be
        self.assertTrue(row_has_text(panel, 200, 340, b"\0\0\0"))  # the three lines in the middle
        # One-shot: the marker went before the game, the state after it; the menu as on any start.
        self.assertLess(out.index("resume_found"), out.index("game_launch"))
        self.assertFalse(os.path.exists(self.marker))
        self.assertIn("resume_state_removed", out)
        self.assertFalse(os.path.exists(self.state))
        self.assertNotIn("power_off", out)
        self.assertNotIn("host banner", out)
        # The menu after it: the same screen as a start with no resume.
        out2 = self.boot()
        self.assertEqual(self.resume_events(out2), [])
        with open(os.path.join(self.frames, "after.fb"), "rb") as fh:
            self.assertEqual(resumed, fh.read())

    @linux(LINUX_SYNC)
    def test_a_newer_in_game_save_starts_the_game_from_its_start(self):
        """The in-game save changed while the device was off (save_note.h): the game again, from its start, behind the
        Starting screen; the state's file stays."""
        save = os.path.join(self.games, "Saves", "gba", "Metroid (USA).srm")
        os.makedirs(os.path.dirname(save))
        env = {"FAKE_RA_SAVE_TO": save, "FAKE_RA_SAVE": "save one", "FAKE_SCREEN_FILE": self.screen_file()}
        self.hold(env=env)
        self.assertRegex(self.keys()["save"], r"^[0-9a-f]{16} 8 \d+ [0-9a-f]{16}$")
        set_save(save, b"save one", later=5 * 3600)  # the same save, another time
        out = self.boot(env={"PP_FAKE_SCREEN_WAIT": "1"})
        self.assertNotIn("resume_state_skipped", out)
        self.assertIn("PP_RESUME_LOAD=" + self.state, self.ra_env())
        resuming = self.pixels("launching")
        self.hold(env=env)
        set_save(save, b"save two", later=3600)
        out = self.boot(env={"PP_FAKE_SCREEN_WAIT": "1"})
        self.assertIn("resume_state_skipped why=save_changed", out)
        self.assertRegex(out, r"resume_found system=GBA state=none ")
        self.assertRegex(out, r"game_launch system=GBA core=\S+ rom=.+ resume=1\n")
        self.assertNotIn("PP_RESUME_LOAD", self.ra_env())
        self.assertIn("PP_FRESH_START=1", self.ra_env())
        starting = self.pixels("launching")
        self.assertNotEqual(starting, resuming)
        self.assertFalse(row_has_text(starting, 0, 200, b"\0\0\0"))  # black around the words: no last frame
        self.assertFalse(os.path.exists(self.marker))
        self.assertNotIn("resume_state_removed", out)
        self.assertTrue(os.path.exists(self.state))

    def test_a_hold_in_the_resumed_game_saves_again(self):
        self.hold()
        out = self.boot("ingame down POWER\nsleep 2000\nquit\n", env={"FAKE_RA_MODE": "wait"})
        self.assertIn("resume=1", out)
        self.assertIn("power_off reason=hold", out)
        self.assertNotIn("systems_ready", out)  # straight to the power-off: the systems are not read
        self.assertNotIn("resume_state_removed", out)  # the new state stays
        self.assertTrue(os.path.exists(self.marker))
        self.assertEqual(os.path.getsize(self.state), 14)
        self.assertIn("menu_exit", out)
        self.assertRegex(out, r"resume_save result='ok bytes=14")

    def test_resume_game_off(self):
        # A marker left from before: removed at the hold, with no state asked for; still a power-off.
        self.hold()
        out = self.hold(settings="resume_game=off\n")
        self.assertIn("game_stop_poweroff reason=hold resume=0", out)
        self.assertIn("resume_marker_removed why=off", out)
        self.assertNotIn("resume ok", self.ra_args())
        self.assertEqual(self.ra_args().count("got-term"), 1)  # RetroArch writes the in-game saves
        self.assertIn("power_off reason=hold", out)
        self.assertNotIn("resume_save", out)
        self.assertFalse(os.path.exists(self.marker))
        # Off at the start: nothing is read.
        out = self.boot()
        self.assertEqual(self.resume_events(out), [])
        self.assertIn("resume_game=0", out)

    def test_off_at_the_start_reads_nothing(self):
        self.hold()
        settings_file(self.games, "resume_game=off\n")
        out = self.boot()
        self.assertEqual(self.resume_events(out), [])
        self.assertTrue(os.path.exists(self.marker))  # not even opened

    @linux(LINUX_PROC)
    def test_normal_quit_and_the_base_s_sigterm_write_nothing(self):
        r = self.menu.go("waitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n")  # the game ends by itself (F+Start)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.resume_events(r.stdout), [])
        self.assertNotIn("PP_RESUME", r.stdout)
        self.assertFalse(os.path.exists(os.path.join(self.run_dir, "resume-request")))
        r = self.menu.go("waitall\npress A\nwait\npress A\nsleep 3000\nquit\n", env={"FAKE_RA_MODE": "baseterm"})
        self.assertNotIn("resume_save", r.stdout)
        self.assertFalse(os.path.exists(self.marker))
        self.assertFalse(os.path.exists(os.path.join(self.games, "PaperPlane", "resume")))

    def test_hold_in_retroarch_s_own_menu_is_unchanged(self):
        r = self.menu.go("waitall\npress START\npress L1\npress UP\npress UP\npress UP\npress A\ningame down POWER\n"
                         "waitlog menu_back\nquit\n", env={"FAKE_RA_MODE": "wait"})
        self.assertIn("ra_menu_launch", r.stdout)
        self.assertNotIn("power_off", r.stdout)
        self.assertNotIn("game_stop_poweroff", r.stdout)
        self.assertNotIn("resume ok", self.ra_args())
        self.assertIn("menu_back", r.stdout)

    def test_auto_power_off_in_a_game_saves_then_powers_off(self):
        settings_file(self.games, "sleep_poweroff_s=300\n")
        script = "waitall\npress A\nwait\npress A\ningame down POWER\ningame up POWER\nsleep 3000\nquit\n"
        r = self.menu.go(script, env={"FAKE_RA_MODE": "wait", "PP_FAKE_SLEEP": "alarm"})
        out = r.stdout
        self.assertIn("sleep_woke by=alarm", out)
        self.assertIn("game_stop_poweroff reason=asleep resume=1", out)
        self.assertLess(out.index("resume_save"), out.index("power_off reason=asleep"))
        self.assertNotIn("host backlight on", out[out.index("host sleep"):])
        self.assertNotIn("host volume level=0", out)  # no mixer write at the alarm's wake
        self.assertEqual(self.keys()["why"], "autooff")
        out = self.boot("ingame sleep 300\nwaitlog menu_back\nquit\n")
        self.assertIn("resume_found system=GBA state=game.state state_size=14 why=autooff", out)

    def test_hardcore_starts_the_game_fresh(self):
        out = self.hold(env={"FAKE_RESUME_RESULT": "fresh"})
        self.assertIn("resume_save result='fresh' rc=0 marker=1", out)
        self.assertEqual((self.keys()["state"], self.keys()["state_size"]), ("none", "0"))
        out = self.boot("ingame sleep 300\nwaitlog menu_back\nquit\n")
        self.assertIn("resume_found system=GBA state=none", out)
        self.assertIn("resume=1", out)
        self.assertNotIn("PP_RESUME_LOAD", self.ra_env())
        self.assertNotIn("load ", self.ra_args())

    def test_no_marker_without_a_state(self):
        for result in ("unsupported", "none", "failed why=nospace"):
            out = self.hold(env={"FAKE_RESUME_RESULT": result})
            self.assertIn(f"resume_save result='{result}' rc=0 marker=0", out)
            self.assertIn("power_off reason=hold", out)
            self.assertFalse(os.path.exists(self.marker), result)
            out = self.boot()
            self.assertNotIn("resume_launch", out)
            self.assertNotIn("resume_skipped", out)

    def test_every_change_falls_back_to_the_menu_silently(self):
        rom = os.path.join(self.games, "Roms", "gba", self.ROM)
        core = os.path.join(self.cores, "mgba_libretro.so")
        cases = [("game", lambda: touch(rom, b"other rom bytes!")),
                 ("game", lambda: os.remove(rom)),
                 ("core", lambda: touch(core, b"a new build of the core")),
                 ("state", lambda: touch(self.state, b"cut")),
                 ("state", lambda: os.remove(self.state)),
                 ("marker", lambda: touch(self.marker, b"version=1\nsystem=GBA\n")),
                 ("system", lambda: touch(self.marker, open(self.marker, "rb").read().replace(b"system=GBA", b"system=XYZ")))]
        for why, change in cases:
            touch(rom, b"rom bytes")
            touch(core)
            self.hold()
            change()
            out = self.boot()
            self.assertIn(f"resume_skipped why={why}", out, why)
            self.assertNotIn("resume_launch", out)
            self.assertNotIn("game_launch", out)
            self.assertFalse(os.path.exists(self.marker), why)
            self.assertFalse(os.path.exists(self.state), why)
            self.assertIn("systems_ready", out)
            self.assertNotIn("host banner", out)

    def test_a_state_retroarch_cannot_load_gives_the_menu(self):
        self.hold()
        out = self.boot("ingame sleep 300\n" + self.AFTER + "snap after\nquit\n", env={"FAKE_RESUME_LOAD": "fail"})
        self.assertIn("game_exit rc=75", out)
        self.assertIn("resume_failed why=load", out)
        self.assertNotIn("host banner", out)
        self.assertIn("systems_ready", out)
        self.assertFalse(os.path.exists(self.state))
        self.assertFalse(os.path.exists(self.marker))
        self.assertIn("state_kept system=GBA result=kept", out)
        states = os.path.join(self.menu.games, *GBA_STATES)
        [kept] = os.listdir(states)
        self.assertTrue(kept.endswith(".state.auto.bak"))
        with open(os.path.join(states, kept)) as fh:
            self.assertEqual(fh.read(), "a resume state")

    @linux(LINUX_PROC)
    def test_a_crash_in_the_resumed_game_is_not_resumed_again(self):
        self.hold()
        out = self.boot("ingame sleep 300\nwaitlog menu_back\nquit\n", env={"FAKE_RA_MODE": "crash"})
        self.assertIn("game_exit rc=139", out)
        self.assertIn("host banner The game stopped with an error (139)", out)
        out = self.boot()
        self.assertEqual(self.resume_events(out), [])

    @linux(LINUX_PROC)
    def test_a_retroarch_that_never_stops_is_killed_after_20_s_with_no_marker(self):
        r = self.menu.go("waitall\npress A\nwait\npress A\ningame down POWER\nsleep 22000\nquit\n",
                         env={"FAKE_RA_MODE": "ignore"}, timeout=60)
        m = re.search(r" game_stop after_ms=(\d+) killed=1", r.stdout)
        self.assertTrue(m, r.stdout)
        self.assertGreaterEqual(int(m.group(1)), 20000)
        self.assertIn("resume_save result='none' rc=137 marker=0", r.stdout)
        self.assertIn("power_off reason=hold", r.stdout)
        self.assertFalse(os.path.exists(self.marker))

    # The screen file (0003-resume-into-game.patch): a 4x2 picture shown at 640x480 in an unknown video size.
    PIC = [0xF800, 0x07E0, 0x001F, 0xFFFF, 0xFFE0, 0x07FF, 0xF81F, 0x0000]

    def screen_file(self, data=None):
        path = os.path.join(self.tmp, "screen")
        if data is None:
            data = b"PPSC" + struct.pack("<HHHHIHHHH", 2, 1, 4, 2, 16, 640, 480, 0, 0) + struct.pack("<8H", *self.PIC)
        touch(path, data)
        return path

    @staticmethod
    def tinted(c):
        """A picture pixel as the Resuming screen draws it: RGB565 widened to 8 bits, at 77/256 (ui.c RESUME_TINT)."""
        r, g, b = c >> 11, (c >> 5) & 63, c & 31
        return bytes(v * 77 // 256 for v in ((b << 3) | (b >> 2), (g << 2) | (g >> 4), (r << 3) | (r >> 2)))

    def test_the_screen_picture_under_the_resuming_screen(self):
        self.hold(env={"FAKE_SCREEN_FILE": self.screen_file()})
        screen = os.path.join(self.games, "PaperPlane", "resume", "screen")
        self.assertTrue(os.path.exists(screen))
        # PP_FAKE_KMS_OWN_MEMORY: the KMS buffer of the hand-over is a buffer of its own, as on the device.
        # PP_FAKE_SCREEN_WAIT: the launch's draw holds for the read (host only), so the picture is in whatever the load.
        out = self.boot("ingame sleep 300\nwaitlog menu_back\nquit\n",
                        env={"pp_testlog": "1", "PP_FAKE_KMS_OWN_MEMORY": "1", "PP_FAKE_SCREEN_WAIT": "1"})
        self.assertIn("resume_screen_read ok=1 w=4 h=2 shown=640x480 in=0x0", out)
        self.assertRegex(out, r"game_launch .* resume=1 screen=ready\n")
        self.assertIn("PP_RESUME_TESTLOG=1", self.ra_env())
        self.assertFalse(os.path.exists(screen))  # removed with the marker
        # 640x480 centred on 720x540 (x 40, y 30): each picture pixel a 160x240 block, nearest, darkened.
        panel = self.pixels("launching")
        for i, (x, y) in enumerate(((60, 40), (220, 40), (380, 40), (540, 40), (60, 500), (220, 500), (380, 500), (659, 509))):
            self.assertEqual(panel[(y * 720 + x) * 4:(y * 720 + x) * 4 + 3], self.tinted(self.PIC[i]), (x, y))
        self.assertEqual(panel[(20 * 720 + 20) * 4:(20 * 720 + 20) * 4 + 3], b"\0\0\0")  # black around it
        # The fb0 -> KMS hand-over before RetroArch copies that frame, picture and all, into the KMS buffer.
        self.assertLess(out.index("game_launch"), out.index("display_handover to=kms"))
        self.assertEqual(self.pixels("handover"), panel)

    def test_a_picture_that_is_not_one_is_not_drawn(self):
        good = self.screen_file()
        with open(good, "rb") as fh:
            data = fh.read()
        self.hold()
        if os.path.exists(os.path.join(self.frames, "launching.fb")):
            os.remove(os.path.join(self.frames, "launching.fb"))
        self.boot("ingame sleep 300\nwaitlog menu_back\nquit\n")
        plain = self.pixels("launching")
        for bad in (data[:-1], data.replace(b"PPSC\x02", b"PPSC\x01"), data[:24]):  # cut, an older version, no pixels
            self.hold(env={"FAKE_SCREEN_FILE": self.screen_file(bad)})
            out = self.boot("ingame sleep 300\nwaitlog menu_back\nquit\n", env={"pp_testlog": "1", "PP_FAKE_SCREEN_WAIT": "1"})
            self.assertIn("resume_screen_read ok=0", out)
            self.assertRegex(out, r"game_launch .* resume=1 screen=bad\n")
            self.assertEqual(self.pixels("launching"), plain)

    def test_a_late_picture_is_drawn_while_retroarch_starts(self):
        # Still being read at the launch's draw (PP_FAKE_SCREEN_MS: a slow read): drawn when it is in, once, while
        # RetroArch runs.
        self.hold(env={"FAKE_SCREEN_FILE": self.screen_file()})
        e = {"pp_testlog": "1", "PP_FAKE_SCREEN_MS": "300", "FAKE_RA_MODE": "wait", "FAKE_RA_WAIT": "60",
             "PP_FAKE_KMS_OWN_MEMORY": "1"}
        out = self.boot("ingame sleep 300\nwaitlog menu_back\nquit\n", env=e)
        self.assertRegex(out, r"game_launch .* resume=1 screen=late\n")
        at = (40 * 720 + 60) * 4
        self.assertEqual(self.pixels("handover")[at:at + 3], b"\0\0\0")  # the hand-over: the text only
        self.assertLess(out.index("display_handover to=kms"), out.index("resume_screen_late"))
        self.assertRegex(out, r"resume_screen_late drawn=1 why=- since_launch_ms=\d+")
        self.assertLess(out.index("resume_screen_late"), out.index(" game_exit "))
        self.assertEqual(self.pixels("resume-late")[(40 * 720 + 60) * 4:(40 * 720 + 60) * 4 + 3], self.tinted(self.PIC[0]))
        self.assertEqual(out.count("resume_screen_late"), 1)
        os.remove(os.path.join(self.frames, "resume-late.fb"))
        # The game over before the picture is in (PP_FAKE_SCREEN_GATE: the read ends only after game_exit): never drawn.
        self.hold(env={"FAKE_SCREEN_FILE": self.screen_file()})
        gate = os.path.join(self.tmp, "screen-gate")
        out = self.boot("ingame sleep 300\nwaitlog game_exit\nrun touch " + shlex.quote(gate) + "\nwaitlog menu_back\nquit\n",
                        env=dict(e, PP_FAKE_SCREEN_GATE=gate, FAKE_RA_WAIT="10"))
        self.assertIn("resume_screen_late drawn=0 why=game_ended", out)
        self.assertFalse(os.path.exists(os.path.join(self.frames, "resume-late.fb")))

    def test_no_picture_without_a_state_or_a_valid_marker(self):
        # Hardcore at the power-off ("fresh": the game starts again from its start), a marker that does not match:
        # a screen file there is never drawn, and goes with the marker. PP_FAKE_SCREEN_WAIT: the launch's draw holds
        # for the read (host only), so its line says what the read found (none), not "late", whatever the load.
        screen = os.path.join(self.games, "PaperPlane", "resume", "screen")
        for env, change, line, script in (({"FAKE_RESUME_RESULT": "fresh"}, None, "screen=none", "ingame sleep 300\n"),
                                          ({}, lambda: os.remove(self.state), "resume_skipped why=state", "")):
            self.hold(env=env)
            shutil.copy(self.screen_file(), screen)
            if change:
                change()
            out = self.boot(script + self.AFTER + "quit\n", env={"pp_testlog": "1", "PP_FAKE_SCREEN_WAIT": "1"})
            self.assertIn(line, out)
            self.assertNotIn("screen=ready", out)
            self.assertFalse(os.path.exists(screen))


# A stand-in for PaperPlane's ppwifi (its system/lib/paperplane/ppwifi): each
# command returns at once and changes run/ppwifi's files a little later, as the real one does.
# Fields live in f_<key> files; every change rewrites summary whole. FAKE_WRONG_HEX: that
# network fails with wrong_password unless the password is FAKE_RIGHT_PSK.
def ppsc(w, h, colour=0x07E0, shown=(0, 0)):
    """A frame file as RetroArch's resume and switcher patches write it (src/features/resume.h: PPSC, version 2)."""
    return (b"PPSC" + struct.pack("<HHHHIHHHH", 2, 1, w, h, w * h * 2, shown[0], shown[1], 0, 0) +
            struct.pack("<H", colour) * (w * h))


@linux(LINUX_FS)
class TestFolderNames(Base):
    """The folders of other systems and of 0.1.0 (folders.h), and the menu's part in their rename (names_rename.h, whose own
    tests are tests/test_names_rename.py)."""
    HOME = "waitall\nwait\nwaitbattery\nwaitworker\n"

    def tree(self, *files, root=None):
        for f in files:
            touch(os.path.join(root or self.games, "Roms", *f.split("/")))

    def go(self, script, **env):
        r = self.menu.go(script, env=env)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        return r.stdout

    def system_folder(self):
        with open(os.path.join(self.run_dir, "retroarch-runtime.cfg")) as fh:
            return re.search(r'system_directory = "(.*)"', fh.read()).group(1)

    def systems(self, keys, *files):
        """A games card with these files: each of the systems is listed with its one game, no other, and nothing on the card
        is made, moved or renamed in Roms."""
        card, dev = os.path.join(self.tmp, "card"), os.path.join(self.tmp, "mmcblk1")
        self.tree(*files, root=card)
        sector = bytearray(512)
        sector[3:11], sector[100:104], sector[510:] = b"EXFAT   ", b"\x01\x02\x03\x04", b"\x55\xaa"
        touch(dev, bytes(sector))
        out = self.go(self.HOME + "quit\n", PP_GAMESCARD_DEV=dev, PP_GAMESCARD_DIR=card, PP_GAMESCARD_WAIT_MS="0")
        self.assertIn(f" systems_ready count={len(keys)} ", out)
        self.assertEqual(len(re.findall(r" folder_read items=1 ", out)), len(keys), out)
        self.assertNotIn("names_rename", out)
        roms = os.path.join(card, "Roms")
        self.assertEqual(sorted(os.path.relpath(os.path.join(d, f), roms) for d, _, fs in os.walk(roms) for f in fs), sorted(files))
        self.assertEqual(sorted(os.listdir(roms)), sorted({f.split("/")[0] for f in files}))
        return out

    def test_a_knulli_tree(self):
        out = self.systems(("GBA", "MD", "SG1000", "LYNX", "WS", "WSC", "PCE", "PS", "SUPA", "AMIGA", "NDS"),
                           "gba/a.gba", "megadrive/b.md", "sg1000/c.sg", "lynx/d.lnx", "wswan/e.ws", "wswanc/f.wsc", "pcenginecd/g.cue",
                           "psx/i.chd", "supervision/j.sv", "amigacd32/o.chd", "nds/p.nds", "mame/k.zip", "pico/l.md", "saturn/m.cue")
        said = re.search(r"Roms: 3 folders of no system here: (.*)", out).group(1)
        self.assertEqual(sorted(said.split(", ")), ["mame", "pico", "saturn"])

    def test_a_nextui_and_a_minui_tree(self):
        self.systems(("GBA", "MD", "NES", "SNES", "PS", "PICO8"),
                     "Game Boy Advance (GBA)/a.gba", "Sega Genesis (MD)/b.md", "Nintendo Entertainment System (FC)/c.nes",
                     "Super Nintendo Entertainment System (SFC)/d.sfc", "Sony PlayStation (PS)/e.cue", "Pico-8 (P8)/f.p8",
                     "Native Games (PAK)/Clock.pak/launch.sh", "Sega Game Gear (GG)/.keep")

    def test_a_muos_tree(self):
        self.systems(("GB", "GBC", "MD", "PS", "PCE", "AMIGA", "NDS"),
                     "Nintendo Game Boy/a.gb", "Game Boy Color/b.gbc", "Mega Drive/c.md", "PlayStation/d.cue", "TurboGrafx-16/e.pce",
                     "Nintendo DS/f.nds", "Commodore Amiga/g.adf", "Sega Saturn/h.cue")

    def test_an_es_de_tree_with_regional_names(self):
        self.systems(("MD", "SEGACD", "NES", "SNES", "PCE", "32X"),
                     "genesis/a.md", "megacd/b.cue", "famicom/c.nes", "sfc/d.sfc", "tg-cd/e.cue", "sega32xna/f.32x")

    def test_one_system_in_three_folders(self):
        """One list; each game with the picture beside it; one save folder, whatever folder it is in."""
        self.tree("snes/B.sfc", "sfc/A.sfc", "Super Nintendo (SFC)/C.sfc", "Super Nintendo (SFC)/B.sfc")
        for d in ("snes", "Super Nintendo (SFC)"):
            touch(os.path.join(self.games, "Roms", d, "boxart", "B.png"), b"x")
        saves = set()
        for downs, rom in enumerate(("sfc/A.sfc", "snes/B.sfc", "Super Nintendo (SFC)/B.sfc", "Super Nintendo (SFC)/C.sfc")):
            out = self.go(self.HOME + "press A\nwait\n" + "press DOWN\n" * downs + "press A\nwaitlog menu_back\nwaitworker\nquit\n")
            self.assertRegex(out, r" folder_read items=4 ms=\d+ more=1 path=\S+/Roms/snes\n")
            self.assertRegex(out, r" media_index art=2 ")
            self.assertIn(f"game_launch system=SNES core={os.path.join(self.cores, 'snes9x_libretro.so')} rom={os.path.join(self.games, 'Roms', rom)}\n", out)
            with open(os.path.join(self.run_dir, "retroarch-runtime.cfg")) as fh:
                saves.add(re.search(r'savefile_directory = "(.*)"', fh.read()).group(1))
        self.assertEqual(saves, {os.path.join(self.games, "Saves", "snes")})
        with open(os.path.join(self.games, "PaperPlane", "recent", "recent.txt")) as fh:
            self.assertEqual(fh.read().count("game="), 4)

    def test_folders_without_a_game(self):
        for k in ("PS", "GBA"):
            os.makedirs(os.path.join(self.games, "Roms", k))
        self.assertIn(" names_rename moved=2 ", self.go("waitlog names_rename\nwaitworker\nquit\n"))
        self.assertEqual(sorted(os.listdir(os.path.join(self.games, "Roms"))), sorted(map(folder_of, chip_systems("rk3326"))))

    def test_not_while_syncthing_is_on(self):
        self.tree("PS/Game.cue")
        touch(os.path.join(self.games, "PaperPlane", "sync", "enabled"), b"1\n")
        out = self.go(self.HOME + "press A\nwait\npress A\nwaitlog menu_back\nwaitworker\nquit\n")
        self.assertRegex(out, r"game_launch system=PS \S+ rom=\S+/Roms/PS/Game\.cue")
        self.assertNotIn("names_rename", out)
        self.assertFalse(os.path.exists(os.path.join(self.games, "PaperPlane", "names-done")))

    def test_the_card_of_the_version_before(self):
        """An update's first start uses its folders as they are; the next one renames them, and Recent games, a save and a
        state follow."""
        self.tree("PS/Game.cue", "GBA/Other.gba")
        touch(os.path.join(self.games, "Bios", "PS", "scph5501.bin"))
        words = os.path.join(self.tmp, "cmdline")
        touch(words, b"root=/dev/mmcblk0p4 pp_bc=trial panic=5\n")
        play = self.HOME + "press DOWN\npress A\nwait\npress A\nwaitlog menu_back\nwaitworker\n"
        out = self.go(play + "quit\n", PP_CMDLINE=words)
        self.assertNotIn("names_rename", out)
        self.assertEqual(sorted(d for d in os.listdir(os.path.join(self.games, "Roms")) if d in ("PS", "psx")), ["PS"])
        self.assertEqual(self.system_folder(), os.path.join(self.games, "Bios", "PS"))
        self.assertTrue(os.path.exists(os.path.join(self.games, "States", "psx", "PCSX-ReARMed", "Game.state.auto")), "none before: our own name")
        os.rename(os.path.join(self.games, "States", "psx", "PCSX-ReARMed"), os.path.join(self.games, "States", "PS"))
        os.rmdir(os.path.join(self.games, "States", "psx"))
        text = os.path.join(self.games, "PaperPlane", "recent", "recent.txt")
        with open(text) as fh:
            before = fh.read()
        with open(text, "w") as fh:
            fh.write(before.replace("/States/psx/PCSX-ReARMed/", "/States/PS/"))
        touch(words, b"root=/dev/mmcblk0p4\n")
        out = self.go("waitlog names_rename\nwaitall\nwait\nwaitworker\npress DOWN\npress A\nwait\npress A\nwaitlog menu_back\nwaitworker\nquit\n",
                      PP_CMDLINE=words)
        self.assertRegex(out, r" names_rename moved=\d+ left=0 failed=0 ")
        for top in ("Roms", "States"):
            self.assertEqual([d for d in os.listdir(os.path.join(self.games, top)) if d in ("PS", "psx")], ["psx"])
        self.assertIn("gba", os.listdir(os.path.join(self.games, "Roms")))
        self.assertIn(" list_resume system=PS ", out)
        self.assertRegex(out, r"game_launch system=PS \S+ rom=\S+/Roms/psx/Game\.cue")
        self.assertEqual(self.system_folder(), os.path.join(self.games, "Bios"))
        self.assertEqual(bios_files(self.games), ["scph5501.bin"])
        with open(text) as fh:
            text = fh.read()
        self.assertEqual(text.count("game="), 1, "one game, not two")
        self.assertIn("/Roms/psx/Game.cue\n", text)
        self.assertIn("/States/psx/PCSX-ReARMed/Game.state.auto\n", text)
        self.assertEqual(os.listdir(os.path.join(self.games, "States", "psx")), ["PCSX-ReARMed"])
        out = self.go(self.HOME + "quit\n", PP_CMDLINE=words)
        self.assertNotIn("names_rename", out)


@linux(LINUX_FS)
class TestGamesCard(Base):
    """A card with games in the second slot (gamescard.h), found at the start. The stand-in card is a folder, its
    device a file with the volume's first sector, and a link stands for each bind mount; the real mounts are
    tests/gamescard_check.c's."""
    SERIAL = 0x1234ABCD
    AFTER = "waitall\nwait\nwaitbattery\n"

    def setUp(self):
        super().setUp()
        self.card = os.path.join(self.tmp, "card")
        self.dev = os.path.join(self.tmp, "dev", "mmcblk1")
        self.last = os.path.join(self.games, "PaperPlane", "games-card.txt")
        self.repair = os.path.join(self.tmp, "fatrepair")
        exec_cache.install(self.repair, '#!/bin/sh\necho "$*" >>"$PAPERPLANE_RUN/repairs"\n'
                                        'while [ ! -e "$PAPERPLANE_RUN/repaired" ]; do sleep 0.05; done\n')
        touch(os.path.join(self.games, "Roms", "gba", "System Card.gba"))
        touch(os.path.join(self.games, "Roms", "snes", "Other.sfc"))

    def sector(self, fs="exfat", dirty=False, serial=SERIAL):
        s = bytearray(512)
        s[510:] = b"\x55\xaa"
        if fs == "exfat":
            s[3:11] = b"EXFAT   "
            s[100:104] = struct.pack("<I", serial)
            s[106] = 2 if dirty else 0
        elif fs == "fat32":
            s[11:17] = struct.pack("<HBHB", 512, 64, 32, 2)
            s[36:40] = struct.pack("<I", 1000)
            s[65] = dirty
            s[67:71] = struct.pack("<I", serial)
        return bytes(s)

    def insert(self, fs="exfat", dirty=False, serial=SERIAL, roms="Roms", games=("gba/Card Game.gba",)):
        os.makedirs(os.path.join(self.card, roms), exist_ok=True)
        for g in games:
            touch(os.path.join(self.card, roms, g))
        touch(self.dev, self.sector(fs, dirty, serial))

    def go(self, script=AFTER + "snap home\npress A\nwait\nsnap list\nquit\n", **env):
        e = {"PP_GAMESCARD_DEV": self.dev, "PP_GAMESCARD_DIR": self.card, "PP_FATREPAIR": self.repair,
             "PP_GAMESCARD_WAIT_MS": "50", "pp_testlog": "1"}
        e.update(env)
        r = self.menu.go(script, env=e)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        return r.stdout

    def record(self):
        with open(os.path.join(self.run_dir, "games_card")) as fh:
            return dict(w.split("=", 1) for w in fh.read().split())

    def last_card(self):
        with open(self.last) as fh:
            return fh.read()

    def card_tree(self):
        return sorted(os.path.relpath(os.path.join(d, n), self.card) for d, ds, fs in os.walk(self.card) for n in ds + fs)

    def test_without_a_card_nothing_waits_and_nothing_is_written(self):
        out = self.go()
        self.assertRegex(out, r" games_card_look expected=0 us=\d+\n")
        self.assertNotIn(" games_card result=", out)
        self.assertFalse(os.path.exists(self.last))
        self.assertFalse(os.path.exists(os.path.join(self.run_dir, "games_card")))
        self.assertIn(" systems_ready count=2 ", out)

    def test_its_games_are_the_ones_shown_and_saves_go_with_them(self):
        self.insert(games=("gba/Card Game.gba", "psx/Disc.chd"))
        touch(os.path.join(self.card, "Saves", "gba", "Card Game.srm"), b"sram")
        out = self.go(self.AFTER + "press A\nwait\npress A\ningame sleep 100\nwait\nquit\n")
        self.assertIn(" systems_ready count=2 ", out)
        self.assertRegex(out, r"game_launch system=GBA core=\S+ rom=\S*/Roms/gba/Card Game\.gba")
        with open(os.path.join(self.games, "Saves", "gba", "Card Game.srm")) as fh:
            self.assertEqual(fh.read(), "sram")
        for d in ("Roms", "Saves", "States", "Screenshots"):
            self.assertTrue(os.path.samefile(os.path.join(self.games, d), os.path.join(self.card, d)), d)
        for d in ("Bios", "PaperPlane"):
            self.assertFalse(os.path.exists(os.path.join(self.card, d)), "the system card's own stays in use")
        self.assertEqual((self.record()["result"], self.record()["fs"]), ("used", "exfat"))
        self.assertEqual(self.last_card(), "serial=1234ABCD there=1\n")
        self.assertEqual(sorted(os.listdir(os.path.join(self.card, "Roms"))), ["gba", "psx"], "nothing is added")

    def test_a_card_with_bios_files_has_its_own(self):
        self.insert()
        touch(os.path.join(self.card, "Bios", "gba_bios.bin"))
        self.go()
        self.assertTrue(os.path.samefile(os.path.join(self.games, "Bios"), os.path.join(self.card, "Bios")))

    def test_an_arcade_game_of_the_card(self):
        """Listed, launched and kept by its name; its saves, scores and state on the card. The core's high score file goes
        into the Bios folder in use: GAMES's, or the card's when it has one."""
        system, rom = os.path.join(self.tmp, "system"), os.path.join(self.games, "Roms", "arcade", "zz.zip")
        touch(os.path.join(system, "fbneo", "names.txt"), b"aa\t2\tZebra Run\nzz\t1\tApple (set 2)\n")
        touch(os.path.join(system, "fbneo", "hiscore.dat"), b"scores")
        self.insert(games=("arcade/aa.zip", "arcade/mm.zip", "arcade/zz.zip"))
        kept = "\ntitle=Apple (set 2)\ncard=1234ABCD\n"
        out = self.go(self.AFTER + "press A\nwait\npress A\nwaitlog menu_back\nwaitworker\nquit\n", PP_SYSTEM_FILES=system)
        self.assertEqual(self.record()["result"], "used")
        self.assertRegex(out, r" folder_read items=2 [^\n]*/arcade")
        self.assertIn(f"game_launch system=ARCADE core={os.path.join(self.cores, 'fbneo_libretro.so')} rom={rom}\n", out)
        self.assertTrue(os.path.exists(os.path.join(self.card, "States", "arcade", "FinalBurn Neo", "zz.state.auto")))
        with open(os.path.join(self.run_dir, "retroarch-runtime.cfg")) as fh:
            self.assertIn(f'savefile_directory = "{self.games}/Saves/arcade"\n', fh.read())  # its scores too: fbneo/zz.hi
        self.assertTrue(os.path.samefile(os.path.join(self.games, "Saves", "arcade"), os.path.join(self.card, "Saves", "arcade")))
        with open(os.path.join(self.games, "PaperPlane", "recent", "recent.txt")) as fh:
            self.assertIn(kept, fh.read())
        own = os.path.join(self.games, "Bios", "fbneo", "hiscore.dat")
        with open(own, "rb") as fh:
            self.assertEqual(fh.read(), b"scores")
        self.assertFalse(os.path.exists(os.path.join(self.card, "Bios")))
        os.remove(own)
        touch(os.path.join(self.card, "Bios", "neogeo.zip"))
        self.go(TestResume.HOLD, PP_SYSTEM_FILES=system, FAKE_RA_MODE="wait")
        with open(os.path.join(self.games, "PaperPlane", "resume", "resume.txt")) as fh:
            self.assertIn(kept, fh.read())
        with open(os.path.join(self.card, "Bios", "fbneo", "hiscore.dat"), "rb") as fh:
            self.assertEqual(fh.read(), b"scores")
        self.assertFalse(os.path.exists(os.path.join(self.games, "Bios.system", "fbneo", "hiscore.dat")))
        out = self.go("ingame sleep 300\n" + self.AFTER + "quit\n", PP_SYSTEM_FILES=system)
        self.assertRegex(out, r"game_launch system=ARCADE .*zz\.zip resume=1")

    def test_a_card_that_is_not_for_games_is_not_touched(self):
        cases = {"no_roms": dict(roms="DCIM", games=("100/a.jpg",)),
                 "no system's folder": dict(roms="Roms", games=("Saturn/a.cue",)),
                 "file_system": dict(fs="none")}
        for name, kw in cases.items():
            with self.subTest(name):
                shutil.rmtree(self.card, ignore_errors=True)
                self.insert(**kw)
                before = self.card_tree()
                out = self.go()
                self.assertEqual(self.record()["result"], "file_system" if name == "file_system" else "no_roms")
                self.assertIn(" systems_ready count=2 ", out)
                self.assertFalse(os.path.islink(os.path.join(self.games, "Roms")))
                self.assertEqual(self.card_tree(), before)
                self.assertFalse(os.path.exists(self.last))

    def test_the_names_of_other_systems_are_read_and_nothing_added(self):
        self.insert(games=("Game Boy (GB)/a.gb", "Sega Genesis (MD)/b.md", "Native Games (PAK)/c.pak"))
        before = sorted(os.listdir(os.path.join(self.card, "Roms")))
        out = self.go()
        self.assertIn(" systems_ready count=2 ", out)
        self.assertIn("Native Games (PAK)", out)  # named in the log only
        self.assertEqual(sorted(os.listdir(os.path.join(self.card, "Roms"))), before)

    def test_another_firmwares_roms_folder_is_used_and_nothing_added_to_it(self):
        if os.path.exists(self.tmp.upper()) is False:
            self.skipTest("names here have case")
        self.insert(roms="roms", games=("gba/Card Game.gba",))
        out = self.go()
        self.assertEqual(self.record()["result"], "used")
        self.assertIn(" systems_ready count=1 ", out)
        self.assertEqual(os.listdir(os.path.join(self.card, "roms")), ["gba"])

    def media_of(self, roms, before, **env):
        """The start's media_index lines ((art, video) by folder) with GBA's folder Hacks opened too; the card's files are as
        they were."""
        out = self.go(self.AFTER + "press A\nwait\npress A\nwait\nwaitworker\nquit\n", **env)
        self.assertEqual(self.record()["result"], "used")
        base = os.path.join(self.card, roms)
        self.assertEqual(sorted(os.path.relpath(os.path.join(d, f), base) for d, _, fs in os.walk(base) for f in fs
                                if not d.startswith(os.path.join(self.card, "S"))), before)
        return {p: (int(a), int(v)) for a, v, p in re.findall(r" media_index art=(\d+) video=(\d+) \S+ ms=\d+ path=\S+?/Roms/(\S+)\n", out)}, out

    ES_MEDIA = ("gba/A.gba", "gba/B.gba", "gba/Hacks/C.gba", "gba/images/A-thumb.png", "gba/images/A-image.png",
                "gba/images/A-marquee.png", "gba/images/B-image.png", "gba/images/C-thumb.jpg", "gba/videos/A-video.mp4",
                "gba/videos/C-video.mp4", "gba/manuals/A-manual.pdf", "gba/gamelist.xml", "psx/D.chd", "psx/images/D-thumb.png",
                "snes/E.sfc")

    def test_the_media_of_a_knulli_card(self):
        self.insert(roms="roms", games=self.ES_MEDIA)
        media, out = self.media_of("roms", sorted(self.ES_MEDIA))
        self.assertEqual(media, {"gba": (1, 1), "psx": (1, 0), "gba/Hacks": (1, 1)})
        self.assertRegex(out, r" folder_read items=3 [^\n]*/gba\n")

    def test_the_media_of_a_card_with_its_systems_at_the_top(self):
        self.insert(roms="", games=self.ES_MEDIA)
        media, out = self.media_of("", sorted(self.ES_MEDIA))
        self.assertEqual(media, {"gba": (1, 1), "psx": (1, 0), "gba/Hacks": (1, 1)})
        self.assertRegex(out, r" folder_read items=3 [^\n]*/gba\n")

    def test_the_media_of_a_spruce_card(self):
        games = ("GBA/A.gba", "GBA/B.gba", "GBA/Hacks/C.gba", "GBA/Imgs/A.png", "GBA/Imgs/B.qoi", "GBA/Imgs/C.png",
                 "GBA/Imgs_med/A.png", "SFC/E.sfc", "SFC/Imgs/E.png")
        self.insert(games=games)
        media, out = self.media_of("Roms", sorted(games))
        self.assertEqual(media, {"GBA": (1, 0), "SFC": (1, 0), "GBA/Hacks": (1, 0)})
        self.assertRegex(out, r" folder_read items=3 [^\n]*/GBA\n")

    TREE = ("gba/covers/A.png", "gba/covers/Hacks/C.jpg", "gba/videos/A.mp4", "gba/miximages/B.png", "psx/covers/D.png")

    def test_the_media_of_a_card_with_a_tree_of_its_own(self):
        """Of the card the games are on alone: the system card's tree is not that card's."""
        games = ("gba/A.gba", "gba/B.gba", "gba/Hacks/C.gba", "psx/D.chd", "snes/E.sfc")
        for place in ("ES-DE/downloaded_media", "downloaded_media"):
            with self.subTest(place):
                shutil.rmtree(self.card, ignore_errors=True)
                self.insert(games=games)
                for f in self.TREE:
                    touch(os.path.join(self.card, place, f))
                touch(os.path.join(self.card, "ES-DE", "gamelists", "gba", "gamelist.xml"), names_xml([("A.gba", "Zulu")]))
                touch(os.path.join(self.games, "ES-DE", "downloaded_media", "snes", "covers", "E.png"))
                before = [f for f in self.card_tree() if f.startswith(("ES-DE", "downloaded_media"))]
                media, out = self.media_of("Roms", sorted(games))
                self.assertEqual(media, {"gba": (1, 1), "psx": (1, 0), "gba/Hacks": (1, 0)})
                self.assertIn(f" media_tree media={self.card}/{place} texts={self.card}/ES-DE/gamelists\n", out)
                self.assertRegex(out, r" names system=GBA state=(made|read) names=1 ")
                self.assertEqual([f for f in self.card_tree() if f.startswith(("ES-DE", "downloaded_media"))], before)

    def test_a_tree_on_a_card_with_its_systems_at_the_top(self):
        self.insert(roms="", games=self.ES_MEDIA + ("ES-DE/downloaded_media/gba/covers/B.png",))
        media, out = self.media_of("", sorted(self.ES_MEDIA + ("ES-DE/downloaded_media/gba/covers/B.png",)))
        self.assertEqual(media, {"gba": (2, 1), "psx": (1, 0), "gba/Hacks": (1, 1)})
        self.assertIn(f" media_tree media={self.games}/Roms/ES-DE/downloaded_media texts=\n", out)

    def test_a_card_that_cannot_be_written_is_not_used(self):
        self.insert()
        out = self.go(PP_FAKE_GAMESCARD_RO="1")
        self.assertEqual(self.record()["result"], "read_only")
        self.assertIn(" systems_ready count=2 ", out)
        self.assertFalse(os.path.exists(os.path.join(self.card, "Saves")))

    def test_a_fat_card_not_unmounted_is_repaired_first(self):
        self.insert(fs="fat32", dirty=True)
        out = self.go(f"waitlog settings_loaded\nwaitlines 1 {self.run_dir}/repairs\nsleep 400\n"
                      "snap checking\n" + change(os.path.join(self.tmp, "repaired"), [(os.path.join(self.run_dir, "repaired"), "")])
                      + self.AFTER + "snap home\nquit\n")
        with open(os.path.join(self.run_dir, "repairs")) as fh:
            self.assertEqual(fh.read(), f"SD2 {self.dev}\n")
        self.assertEqual((self.record()["result"], self.record()["dirty"]), ("used", "1"))
        self.assertIn(" systems_ready count=1 ", out)
        self.keep("checking", "games-card-checking")

    def test_an_exfat_card_not_unmounted_is_repaired_too(self):
        self.insert(dirty=True)
        touch(os.path.join(self.run_dir, "repaired"))
        self.go()
        with open(os.path.join(self.run_dir, "repairs")) as fh:
            self.assertEqual(fh.read(), f"SD2 {self.dev}\n")
        self.assertEqual(self.record()["result"], "used")

    def test_the_last_starts_card_is_waited_for_and_no_game_opens_meanwhile(self):
        self.insert()
        self.go()
        os.remove(self.dev)
        for d in ("Roms", "Saves", "States", "Screenshots"):
            os.remove(os.path.join(self.games, d))
            if os.path.exists(os.path.join(self.games, d + ".system")):
                os.rename(os.path.join(self.games, d + ".system"), os.path.join(self.games, d))
        touch(self.dev + ".in", self.sector())
        comes = os.path.join(self.tmp, "comes")
        exec_cache.install(comes, f"#!/bin/sh\nmv {shlex.quote(self.dev + '.in')} {shlex.quote(self.dev)}\n")
        out = self.go("waitlog settings_loaded\nsleep 300\npress F\nsleep 100\n" + f"run {comes}\n" + self.AFTER + "quit\n",
                      PP_GAMESCARD_WAIT_MS="60000")
        self.assertNotIn("switcher_open", out)
        self.assertLess(out.index("settings_loaded"), out.index(" games_card result=used"))
        self.assertLess(out.index(" games_card result=used"), out.index(" systems_ready count=1 "))

    def test_a_card_whose_partitions_come_after_it_is_waited_for(self):
        self.insert()
        os.rename(self.dev, self.dev + ".in")
        table = bytearray(self.sector(fs="none"))
        table[446:462] = struct.pack("<B3xB3xII", 0, 7, 2048, 1 << 20)
        touch(self.dev, table)
        comes = os.path.join(self.tmp, "comes")
        exec_cache.install(comes, f"#!/bin/sh\nmv {shlex.quote(self.dev + '.in')} {shlex.quote(self.dev + 'p1')}\n")
        out = self.go(f"waitlog settings_loaded\nrun {comes}\n" + self.AFTER + "quit\n", PP_GAMESCARD_WAIT_MS="60000")
        self.assertEqual((self.record()["result"], self.record()["part"]), ("used", "mmcblk1p1"))
        self.assertIn(" systems_ready count=1 ", out)

    def test_a_card_taken_out_costs_one_wait(self):
        touch(self.last, b"serial=1234ABCD there=1\n")
        out = self.go()
        self.assertRegex(out, r" games_card result=absent .* waited_ms=\d\d+ ")
        self.assertIn(" systems_ready count=2 ", out)
        self.assertEqual(self.last_card(), "serial=1234ABCD there=0\n")
        out = self.go()
        self.assertIn(" games_card_look expected=0 ", out)
        self.assertNotIn(" games_card result=", out)

    def test_the_place_in_a_game_waits_for_its_card(self):
        self.insert()
        marker = os.path.join(self.games, "PaperPlane", "resume", "resume.txt")
        self.go(TestResume.HOLD, FAKE_RA_MODE="wait")
        self.assertTrue(os.path.exists(marker))
        os.rename(self.dev, self.dev + ".out")
        folders = ("Roms", "Saves", "States", "Screenshots")
        for d in folders:
            os.rename(os.path.join(self.games, d), os.path.join(self.games, d + ".card"))
            if os.path.exists(os.path.join(self.games, d + ".system")):
                os.rename(os.path.join(self.games, d + ".system"), os.path.join(self.games, d))
        for _ in range(2):
            out = self.go()
            self.assertIn(" resume_skipped why=games_card ", out)
            self.assertTrue(os.path.exists(marker))
        os.rename(self.dev + ".out", self.dev)
        out = self.go("ingame sleep 300\n" + self.AFTER + "quit\n")
        self.assertLess(out.index(" games_card result=used"), out.index(" resume_found system=GBA"))
        self.assertRegex(out, r"game_launch system=GBA .*Card Game\.gba resume=1")
        self.assertFalse(os.path.exists(marker))


class CardSlot:
    """The second slot's card put in and pulled at a point of the script, for a test's class. A stand-in card is a folder
    of its serial's name and its device file; pulled, both are gone, so whatever still uses the card fails as on a dead
    disk. Both cards and GAMES have the same games: a save on the wrong card shows as a file of the wrong place."""
    A, B = 0x1234ABCD, 0x00000001
    GAME = "Same Name.gba"
    FOLDERS = ("Roms", "Saves", "States", "Screenshots")

    def make_cards(self):
        self.card = os.path.join(self.tmp, "card")
        self.dev = os.path.join(self.tmp, "dev", "mmcblk1")
        self.last = os.path.join(self.games, "PaperPlane", "games-card.txt")
        self.repair = os.path.join(self.tmp, "fatrepair")
        exec_cache.install(self.repair, '#!/bin/sh\necho "$*" >>"$PAPERPLANE_RUN/repairs"\n')
        os.makedirs(os.path.dirname(self.dev))
        self.scripts = 0
        touch(os.path.join(self.games, "Roms", "gba", self.GAME))
        touch(os.path.join(self.games, "Roms", "snes", "System Only.sfc"))
        for serial, extra in ((self.A, "nes/Card A.nes"), (self.B, "megadrive/Card B.md")):
            for g in ("gba/" + self.GAME, extra):
                touch(os.path.join(self.place(serial) + ".out", "Roms", g))

    def place(self, serial):
        return f"{self.card}-{serial:08X}"

    def program(self, text):
        self.scripts += 1
        path = os.path.join(self.tmp, f"do{self.scripts}")
        exec_cache.install(path, "#!/bin/sh\nset -e\n" + text)
        return path

    def pull_text(self, serial):
        q = shlex.quote
        return f"rm -f {q(self.dev)}\nmv {q(self.place(serial))} {q(self.place(serial) + '.out')}\n"

    def put_text(self, serial, fs="exfat", dirty=False):
        q, sector = shlex.quote, os.path.join(self.tmp, f"sector-{serial:08X}")
        touch(sector, TestGamesCard.sector(self, fs, dirty, serial))
        return (f"[ ! -d {q(self.place(serial) + '.out')} ] || mv {q(self.place(serial) + '.out')} {q(self.place(serial))}\n"
                f"cp {q(sector)} {q(self.dev + '.new')}\nmv {q(self.dev + '.new')} {q(self.dev)}\n")

    def pull(self, serial, at=""):
        return f"{at}run {self.program(self.pull_text(serial))}\n{at}card\n"

    def put(self, serial, at="", **kw):
        return f"{at}run {self.program(self.put_text(serial, **kw))}\n{at}card\n"

    def put_now(self, serial, **kw):
        subprocess.run([self.program(self.put_text(serial, **kw))], check=True)

    SETTLED = "waitlog games_card_change\nwaitall\nwait\n"
    PLAY = "press A\nwait\npress A\nwaitlog menu_back\nwaitworker\n"

    def card_env(self):
        return {"PP_GAMESCARD_DEV": self.dev, "PP_GAMESCARD_DIR": self.card, "PP_FATREPAIR": self.repair,
                "PP_GAMESCARD_WAIT_MS": "50", "pp_testlog": "1", "PP_FAKE_GAME_UP": os.path.join(self.run_dir, "ra-up")}

    def states(self):
        """Where the game's exit state is: the cards' names, "system" for GAMES."""
        name = os.path.join(*GBA_STATES, self.GAME.replace(".gba", ".state.auto"))
        out = []
        for place, base in [("A", self.place(self.A)), ("B", self.place(self.B)), ("system", self.games)]:
            aside = name.replace("States", "States.system", 1)
            if any(os.path.exists(os.path.join(base + s, name)) for s in ("", ".out") if base != self.games) or \
                    base == self.games and (os.path.exists(os.path.join(base, aside)) or
                                            not os.path.islink(os.path.join(base, "States")) and os.path.exists(os.path.join(base, name))):
                out.append(place)
        return out

    def on_the_system_card(self):
        return not any(os.path.islink(os.path.join(self.games, d)) for d in self.FOLDERS)

    def text(self, path):
        with open(path) as fh:
            return fh.read()

    def changes(self, out):
        return re.findall(r" games_card_change change=(\d) notice=(\d) ", out)

    def forget_links(self):
        """As a power-off leaves GAMES: nothing mounted."""
        for d in self.FOLDERS:
            at = os.path.join(self.games, d)
            if os.path.islink(at):
                os.remove(at)
            if os.path.isdir(at + ".system"):
                os.rename(at + ".system", at)


@linux(LINUX_FS)
class TestGamesCardChanges(CardSlot, Base):
    """A card put in, taken out and swapped in the menu, in a game and while the device sleeps (src/features/gamescard.h,
    main.c gc_*)."""

    def setUp(self):
        super().setUp()
        self.make_cards()

    def go(self, script, serial=None, **env):
        """The menu from a start with that card in the slot, or none."""
        if serial is not None:
            self.put_now(serial)
        r = self.menu.go("waitall\nwait\nwaitbattery\n" + script + "quit\n", env={**self.card_env(), **env}, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        return r.stdout

    # ---- in the menu

    def test_put_in_its_games_are_shown(self):
        out = self.go(self.put(self.A) + self.SETTLED + "snap home\n" + self.PLAY)
        self.assertEqual(self.changes(out), [("2", "0")])
        self.assertIn(" files_lists renewed=", out)
        self.assertEqual(self.states(), ["A"])
        self.assertEqual(self.text(self.last), "serial=1234ABCD there=1\n")
        self.assertNotIn("host banner", out)

    def test_pulled_the_system_cards_games_are_back_with_a_word(self):
        out = self.go("press A\nwait\n" + self.pull(self.A) + self.SETTLED + "snap pulled\n" + self.PLAY, serial=self.A)
        self.assertEqual(self.changes(out), [("2", "1")])
        self.assertIn("host banner 2nd SD card removed", out)
        self.assertEqual(self.states(), ["system"])
        self.assertTrue(self.on_the_system_card())
        self.assertEqual(self.text(self.last), "serial=1234ABCD there=0\n")
        self.keep("pulled", "games-card-removed")

    def test_each_cards_media_are_its_own(self):
        """The tree is looked for again with each card: the system card's, the games card's, and the first again."""
        name = self.GAME.replace(".gba", ".png")
        touch(os.path.join(self.games, "downloaded_media", "snes", "covers", "System Only.png"))
        touch(os.path.join(self.place(self.A) + ".out", "ES-DE", "downloaded_media", "gba", "covers", name))
        out = self.go(self.put(self.A) + self.SETTLED + "waitworker\n" + self.pull(self.A) +
                      "waitcount 2 games_card_change\nwaitall\nwait\nwaitworker\n")
        system = f"{self.games}/downloaded_media"
        self.assertEqual(re.findall(r" media_tree media=(\S*) ", out), [system, f"{self.place(self.A)}/ES-DE/downloaded_media", system])
        self.assertEqual(re.findall(r" media_index art=(\d) .*/Roms/(\S+)\n", out), [("1", "snes"), ("1", "gba"), ("1", "snes")])

    def test_swapped_for_another_card(self):
        out = self.go(self.pull(self.A) + self.put(self.B) + self.SETTLED + "sleep 200\nwaitall\nwait\n" + self.PLAY, serial=self.A)
        self.assertEqual(self.states(), ["B"])
        self.assertIn(" result=used ", out[out.index("games_card_settle"):])

    def test_a_card_that_cannot_be_read_and_one_that_is_not_for_games(self):
        for kw, said in ((dict(fs="none"), "Failed to read 2nd SD card"), (dict(), None)):
            with self.subTest(said):
                if said is None:
                    shutil.rmtree(os.path.join(self.place(self.A), "Roms"))
                    os.makedirs(os.path.join(self.place(self.A), "DCIM"))
                out = self.go(self.put(self.A, **kw) + self.SETTLED + self.PLAY)
                self.assertEqual([l for l in re.findall(r"host banner (.*)", out)], [said] if said else [])
                self.assertEqual(self.states(), ["system"])
                self.assertTrue(self.on_the_system_card())
                os.remove(self.dev)

    def test_a_card_that_cannot_be_written(self):
        out = self.go(self.put(self.A) + self.SETTLED + self.PLAY, PP_FAKE_GAMESCARD_RO="1")
        self.assertIn("host banner 2nd SD card is read-only", out)
        self.assertEqual(self.states(), ["system"])

    def test_the_start_says_so_too(self):
        self.put_now(self.A, fs="none")
        out = self.go("waitlog host banner\n")
        self.assertIn("host banner Failed to read 2nd SD card", out)

    def test_another_systems_save_goes_to_the_games_card(self):
        """src/features/save_fetch.h: the copy is on the game's card. The card pulled as its game is started: the start goes on as
        any without its card, with nothing said about a save."""
        name = self.GAME.replace(".gba", ".srm")
        theirs = os.path.join(self.place(self.A) + ".out", "Roms", "gba", name)
        touch(theirs, bytes(range(256)) * 2)
        out = self.go("press A\nwait\npress A\nwaitlog menu_back\nwaitworker\n", serial=self.A)
        self.assertIn("save_look system=GBA found=1 result=copied from=beside", out)
        ours = os.path.join("Saves", "gba", name)
        self.assertTrue(os.path.exists(os.path.join(self.place(self.A), ours)))
        self.forget_links()
        self.assertFalse(os.path.exists(os.path.join(self.games, ours)))
        os.remove(os.path.join(self.place(self.A), ours))
        shutil.rmtree(os.path.join(self.place(self.A), "States"))
        out = self.go(f"press A\nwait\nrun rm {shlex.quote(self.dev)}\npress A\nwaitlog menu_back\nwaitworker\n", serial=self.A, PP_FETCH_FULL="1")
        self.assertIn("result=failed", out)
        self.assertIn(" game_launch ", out)
        self.assertNotIn("Failed to copy save", out)

    def test_recent_games_closes_with_the_card(self):
        out = self.go(self.PLAY + "press F\nwaitswitcher\n" + self.pull(self.A) + self.SETTLED, serial=self.A)
        self.assertIn("switcher_close why=card", out)

    def test_without_menu_controls(self):
        """Show menu controls Off, a list of choices open: Checking card... with no footer, then the list as it was; the
        card's news over the last rows as in the footer, until a key."""
        foot = 508 * 720 * 4  # 720x540
        go_on = os.path.join(self.tmp, "go-on")
        began = os.path.join(self.tmp, "began")
        exec_cache.install(self.repair, f"#!/bin/sh\necho >{shlex.quote(began)}\n"
                                        f"while [ ! -e {shlex.quote(go_on)} ]; do sleep 0.05; done\n")
        news = {}
        for on in ("on", "off"):
            settings_file(self.games, f"theme=hangar-list\nmenu_controls={on}\n")
            self.go("press START\npress R1\npress DOWN\npress A\nsnap list\n" + self.put(self.A, dirty=True) + f"waitlines 1 {began}\n"
                    f"sleep 400\nsnap checking\nrun touch {go_on}\n" + self.SETTLED + "snap list-after\npress B\nsnap row\n" + self.pull(self.A) +
                    self.SETTLED + "snap news\npress DOWN\npress UP\nsnap row-after\n")
            news[on] = self.pixels("news")[foot:]
            self.assertEqual(self.pixels("list"), self.pixels("list-after"))
            self.assertEqual(self.pixels("row"), self.pixels("row-after"))
            os.remove(go_on)
            os.remove(began)
        self.assertEqual(news["on"], news["off"])
        self.assertEqual(self.pixels("news")[:foot], self.pixels("row")[:foot])
        px = self.pixels("checking")
        self.assertEqual(len({px[i:i + 4] for i in range(foot, len(px), 4)}), 1, "no footer bar")
        self.keep("checking", "games-card-checking-no-controls")
        self.keep("news", "games-card-removed-no-controls")

    # ---- in a game

    GAME_ON = "press A\nwait\npress A\n"

    def play_with(self, during, serial=None, after="", **env):
        """A game that runs until the lines of during (ingame ones) are through."""
        end = os.path.join(self.frames, "end.fb")
        if os.path.exists(end):
            os.remove(end)
        # "ingame run" does not wait for the game: the first line, which does, holds the rest until it is up.
        script = self.GAME_ON + "ingame snap up\n" + during + f"ingame run touch {end}\nwaitlog menu_back\nwaitworker\n" + after
        return self.go(script, serial=serial, FAKE_RA_UNTIL="end", **env)

    def test_pulled_in_a_game_nothing_goes_to_the_system_card(self):
        out = self.play_with(self.pull(self.A, "ingame "), self.A, self.SETTLED)
        self.assertEqual(self.states(), [])
        self.assertLess(out.index("game_exit"), out.index("games_card_settle"))
        self.assertIn("host banner 2nd SD card removed", out)
        self.assertTrue(self.on_the_system_card())

    def test_the_same_card_back_in_the_game_gets_the_save(self):
        out = self.play_with(self.pull(self.A, "ingame ") + self.put(self.A, "ingame ") + "ingame waitlog games_card_back ok=1\n",
                             self.A, self.SETTLED)
        self.assertEqual(self.states(), ["A"])
        self.assertEqual(self.changes(out), [("1", "0")])  # the same card, its lists read again
        self.assertNotIn("host banner 2nd SD card removed", out)

    def test_another_card_in_the_game_waits_for_its_end(self):
        out = self.play_with(self.pull(self.A, "ingame ") + self.put(self.B, "ingame ") + "ingame waitlog games_card_back ok=0\n",
                             self.A, self.SETTLED + self.PLAY)
        self.assertEqual(out.count("games_card_back"), 1)
        self.assertEqual(self.changes(out), [("2", "0")])
        self.assertEqual(self.states(), ["B"])  # of the game played after it
        self.assertLess(out.index("game_exit"), out.index("games_card_settle"))

    def test_put_in_during_a_game_of_the_system_card(self):
        out = self.play_with(self.put(self.A, "ingame "), None, self.SETTLED)
        self.assertEqual(self.states(), ["system"])
        self.assertLess(out.index("game_exit"), out.index("games_card_settle"))
        self.assertEqual(self.changes(out), [("2", "0")])

    # ---- asleep

    def sleep(self, text, script, serial, **env):
        return self.go("press POWER\nwaitlog sleep_wake\n" + script, serial=serial, PP_FAKE_SLEEP="1",
                       PP_FAKE_SLEEP_RUN=self.program(text or "exit 0\n"), **env)

    def test_asleep_the_card_is_unmounted_and_the_lists_stay(self):
        seen = os.path.join(self.tmp, "seen")
        out = self.sleep(f"ls -l {shlex.quote(self.games)} >{shlex.quote(seen)}\n", self.SETTLED + self.PLAY, self.A)
        with open(seen) as fh:
            self.assertEqual(fh.read().count(".none/cover"), 4, "neither card's folders are there")
        self.assertRegex(out, r" games_card_park ok=1 ")
        self.assertLess(out.index("games_card_park"), out.index("host sleep"))
        self.assertLess(out.index("sleep_wake "), out.index("games_card_settle"))
        self.assertEqual(self.changes(out), [("0", "0")])
        self.assertNotIn("files_lists", out)
        self.assertEqual(self.states(), ["A"])

    def test_filled_while_asleep_the_lists_are_read_again(self):
        new = os.path.join(self.place(self.A), "Roms", "snes", "New.sfc")
        out = self.sleep(f"mkdir -p {shlex.quote(os.path.dirname(new))}\ntouch {shlex.quote(new)}\n"
                         f"echo 77 >{shlex.quote(self.dev + '.free')}\n", self.SETTLED, self.A)
        self.assertEqual(self.changes(out), [("1", "0")])
        self.assertRegex(out, r" files_lists renewed=\d+ systems=3 was=2")

    def test_taken_out_while_asleep(self):
        out = self.sleep(self.pull_text(self.A), self.SETTLED + self.PLAY, self.A)
        self.assertEqual(self.changes(out), [("2", "1")])
        self.assertEqual(self.states(), ["system"])

    def test_swapped_while_asleep(self):
        out = self.sleep(self.pull_text(self.A) + self.put_text(self.B), self.SETTLED + self.PLAY, self.A)
        self.assertEqual(self.changes(out), [("2", "0")])
        self.assertEqual(self.states(), ["B"])

    def test_swapped_while_asleep_for_a_card_whose_partitions_come_after_it(self):
        q, table = shlex.quote, bytearray(TestGamesCard.sector(self, fs="none"))
        table[446:462] = struct.pack("<B3xB3xII", 0, 7, 2048, 1 << 20)
        touch(os.path.join(self.tmp, "table"), table)
        asleep = self.program(self.pull_text(self.A) + self.put_text(self.B) + f"mv {q(self.dev)} {q(self.dev + '.in')}\n"
                              f"cp {q(os.path.join(self.tmp, 'table'))} {q(self.dev)}\n")
        comes = self.program(f"mv {q(self.dev + '.in')} {q(self.dev + 'p1')}\n")
        # The sleep: the partition comes once the card has been looked at.
        out = self.go(f"press POWER\nwaitlog sleep_wake\nsleep 300\nrun {comes}\n" + self.SETTLED + self.PLAY, serial=self.A,
                      PP_FAKE_SLEEP="1", PP_FAKE_SLEEP_RUN=asleep, PP_GAMESCARD_WAIT_MS="60000")
        self.assertEqual(self.changes(out), [("2", "0")])
        self.assertEqual(self.states(), ["B"])

    def test_a_game_asked_for_at_once_after_the_wake_waits_for_its_card(self):
        out = self.go("press A\nwait\npress POWER\nwaitlog sleep_wake\npress A\nwaitlog menu_back\nwaitworker\n", serial=self.A,
                      PP_FAKE_SLEEP="1")
        self.assertLess(out.index("games_card_change"), out.index(" game_launch "))
        self.assertEqual(self.states(), ["A"])

    def test_nor_does_it_start_when_the_card_is_another(self):
        out = self.go("press A\nwait\npress POWER\nwaitlog sleep_wake\npress A\nwaitlog games_card_change\nwait\n", serial=self.A,
                      PP_FAKE_SLEEP="1", PP_FAKE_SLEEP_RUN=self.program(self.pull_text(self.A) + self.put_text(self.B)))
        self.assertNotIn(" game_launch ", out)

    def test_a_card_in_use_stays_mounted_through_the_sleep(self):
        busy = os.path.join(self.tmp, "busy")
        touch(busy)
        out = self.sleep("", self.PLAY, self.A, PP_FAKE_GAMESCARD_BUSY=busy)
        self.assertIn(" games_card_park ok=0 ", out)
        self.assertNotIn("games_card_change", out)
        self.assertEqual(self.states(), ["A"])

    def test_a_sleep_in_a_game_leaves_the_card_alone(self):
        out = self.play_with("ingame down POWER\ningame up POWER\ningame waitlog game_wake\n", self.A, PP_FAKE_SLEEP="1")
        self.assertIn("sleep_enter reason=game", out)
        self.assertNotIn("games_card_park", out)
        self.assertEqual(self.states(), ["A"])

    def test_without_a_card_a_sleep_does_nothing_more(self):
        out = self.sleep("", "wait\n", None)
        self.assertNotIn("games_card_", out.replace("games_card_look", ""))

    # ---- what GAMES keeps about games

    def recent(self):
        with open(os.path.join(self.games, "PaperPlane", "recent", "recent.txt")) as fh:
            text = fh.read()
        return re.findall(r"^card=(\w+)$", text, re.M), text.count("\ngame=")

    def test_recent_games_are_the_cards_whose_games_are_shown(self):
        self.go(self.PLAY, serial=self.A)
        subprocess.run([self.program(self.pull_text(self.A))], check=True)
        self.forget_links()
        out = self.go("press F\nwaitswitcher\nsnap none\npress F\n" + self.PLAY + "press B\npress F\nwaitswitcher\n")
        self.assertEqual(re.findall(r"switcher_read games=(\d+)", out), ["0", "1"])
        self.assertEqual(self.recent(), (["1234ABCD"], 2))
        self.put_now(self.A)
        out = self.go("press F\nwaitswitcher\npress A\nwaitlog menu_back\n")
        self.assertIn("switcher_launch system=GBA resume=1", out)
        self.assertEqual(re.findall(r"switcher_read games=(\d+)", out), ["1"])

    def test_a_place_kept_is_not_another_cards_game_of_that_name(self):
        """Power held in the game on card A; then a start without it, where GAMES has a game of the same path."""
        marker = os.path.join(self.games, "PaperPlane", "resume", "resume.txt")
        self.go(TestResume.HOLD.replace("waitall\n", ""), serial=self.A, FAKE_RA_MODE="wait")
        self.assertIn("\ncard=1234ABCD\n", self.text(marker))
        subprocess.run([self.program(self.pull_text(self.A))], check=True)
        self.forget_links()
        # The two files alike to the last second.
        a, s = (os.path.join(d, "Roms", "gba", self.GAME) for d in (self.place(self.A) + ".out", self.games))
        os.utime(s, (os.stat(a).st_mtime,) * 2)
        out = self.go("")
        self.assertIn("resume_skipped why=games_card", out)
        self.assertTrue(os.path.exists(marker))
        # A place kept in a game of the system card's takes its room.
        self.go(TestResume.HOLD.replace("waitall\n", ""), FAKE_RA_MODE="wait")
        self.assertNotIn("card=", self.text(marker))

    def test_a_card_the_kernel_made_read_only(self):
        turned = os.path.join(self.tmp, "turned")
        out = self.go(f"run touch {turned}\n" + self.PLAY + "waitlog host banner\n" + "wait\npress A\nwaitlog menu_back\nwaitworker\n",
                      serial=self.A, PP_FAKE_GAMESCARD_TURNED_RO=turned)
        self.assertEqual(re.findall(r"host banner (.*)", out), ["2nd SD card is read-only"])
        self.assertEqual(self.text(self.last), "serial=1234ABCD there=1 check=1\n")
        self.assertFalse(os.path.exists(os.path.join(self.run_dir, "repairs")))
        self.forget_links()
        self.go("")
        self.assertEqual(self.text(os.path.join(self.run_dir, "repairs")), f"SD2 {self.dev} force\n")
        self.assertEqual(self.text(self.last), "serial=1234ABCD there=1\n")

    def test_a_card_the_slot_holds_back(self):
        """RK3326: a card put in while the boot card's signals are at 1.8 V."""
        waiting = os.path.join(self.sysfs, "devices", "platform", "ff380000.mmc", "card_waiting")
        touch(waiting, b"0\n")
        put = change(os.path.join(self.tmp, "held"), [(waiting, "1\n")])
        out = self.go(put + "card\nwaitlog games_card_waiting\nsnap held\ncard\nsleep 100\npress DOWN\n")
        self.assertEqual(re.findall(r"host banner (.*)", out), ["Restart to use 2nd SD card"])
        self.assertNotIn("games_card_change", out)
        self.keep("held", "games-card-restart")


@linux(LINUX_FS)
class TestCardQuestion(CardSlot, Base):
    """An empty card in the second slot, "Use 2nd SD card for games?", and Settings > General > 2nd SD card
    (src/features/gamescard.h pp_gc_use, main.c gc_ask and gc_switch)."""
    ASKED = "waitlog games_card_ask\n"
    HIDDEN = (".Spotlight-V100", ".fseventsd", "System Volume Information")

    def setUp(self):
        super().setUp()
        self.make_cards()
        self.empty(self.A)

    def empty(self, serial, *files):
        for place in (self.place(serial), self.place(serial) + ".out"):
            shutil.rmtree(place, ignore_errors=True)
        for d in self.HIDDEN:
            os.makedirs(os.path.join(self.place(serial) + ".out", d))
        for f in files:
            touch(os.path.join(self.place(serial) + ".out", f))

    def go(self, script, serial=None, first="waitall\nwait\nwaitbattery\n", **env):
        self.forget_links()
        if serial is not None:
            self.put_now(serial)
        r = self.menu.go(first + script + "quit\n", env={**self.card_env(), **env}, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        return r.stdout

    def on_it(self):
        return sorted(os.listdir(self.place(self.A)))

    def asked(self, out):
        return out.count(" games_card_ask\n")

    def chosen(self):
        return re.findall(r"^card=(\w+) size=\d+ use=(.)$", self.text(self.last), re.M) if os.path.exists(self.last) else []

    # ---- the question

    def test_yes_makes_the_folders_and_shows_its_games(self):
        out = self.go(self.ASKED + "snap ask\npress A\n" + self.SETTLED + "snap home\n", self.A)
        self.assertLess(out.index(" systems_ready "), out.index(" games_card_ask"))
        self.assertEqual(self.changes(out), [("2", "0")])
        self.assertEqual(self.on_it(), sorted(self.HIDDEN + self.FOLDERS + ("Bios",)))
        self.assertTrue(os.path.isdir(os.path.join(self.place(self.A), "Roms", "n64")))
        self.assertEqual(self.chosen(), [("1234ABCD", "1")])
        self.keep("ask", "games-card-question")
        out = self.go("", self.A)
        self.assertEqual((self.asked(out), " games_card result=used " in out), (0, True))

    def test_no_is_kept_and_nothing_is_written_to_it(self):
        self.go("snap home\n")
        home = self.pixels("home")
        out = self.go(self.ASKED + "press B\nwaitlog games_card_change\nsnap after\n", self.A)
        self.assertEqual(self.changes(out), [("0", "0")])
        self.assertEqual(home, self.pixels("after"))
        self.assertEqual(self.on_it(), sorted(self.HIDDEN))
        self.assertEqual(self.chosen(), [("1234ABCD", "0")])
        self.assertTrue(self.on_the_system_card())
        out = self.go("sleep 700\n", self.A)  # window: past the wait after a key
        self.assertEqual((self.asked(out), " games_card result=off " in out), (0, True))

    def test_without_an_answer_it_comes_again(self):
        for _ in range(2):
            out = self.go(self.ASKED, self.A)
            self.assertEqual(self.asked(out), 1)
            self.assertFalse(os.path.exists(self.last))
        self.assertEqual(self.on_it(), sorted(self.HIDDEN))

    def test_only_its_own_keys_answer_and_no_game_starts(self):
        keys = "".join(f"press {k}\n" for k in ("START", "Y", "X", "F", "DOWN", "SELECT", "L1", "R2"))
        out = self.go(self.ASKED + "snap ask\n" + keys + "snap still\n", self.A)
        self.assertEqual(self.pixels("ask"), self.pixels("still"))
        self.assertNotIn(" game_launch ", out)

    POWER = "down POWER\nsleep 1500\nup POWER\n"

    def test_the_power_dialog_over_it(self):
        settings_file(self.games, "power_button=ask\n")
        out = self.go(self.ASKED + "snap ask\n" + self.POWER + "snap power\npress B\n" + self.ASKED + "snap again\n", self.A)
        self.assertEqual(self.asked(out), 2)
        self.assertNotEqual(self.pixels("ask"), self.pixels("power"))
        self.assertEqual(self.pixels("ask"), self.pixels("again"))

    def test_pulled_it_goes_away(self):
        self.go("snap home\n")
        home = self.pixels("home")
        out = self.go(self.ASKED + self.pull(self.A) + "waitlog games_card_out\nsnap gone\n" + self.put(self.A) + self.ASKED, self.A)
        self.assertEqual(home, self.pixels("gone"))
        self.assertEqual(self.asked(out), 2)
        self.assertNotIn("host banner", out)

    def test_put_in_while_the_menu_runs(self):
        out = self.go("press A\nwait\n" + self.put(self.A) + self.ASKED + "press A\n" + self.SETTLED)
        self.assertEqual(self.chosen(), [("1234ABCD", "1")])
        self.assertIn(" result=empty ", out)

    def test_it_waits_for_another_dialog_and_a_screen_of_its_own(self):
        """Over the power dialog, a list of choices and Recent games it does not come; it does once they are closed."""
        settings_file(self.games, "power_button=ask\n")
        opened = {"power": (self.POWER, "press B\n"),
                  "choices": ("press START\npress R1\npress DOWN\npress A\n", "press B\n"),
                  "recent": ("press F\nwaitswitcher\n", "press F\n")}
        for name, (open_it, close) in opened.items():
            with self.subTest(name):
                out = self.go(open_it + "snap before\n" + self.put(self.A) + "waitlog games_card_change\n"
                              "sleep 700\nsnap under\n" + close + self.ASKED)  # window: past the wait after a key
                self.assertEqual(self.pixels("before"), self.pixels("under"))
                self.assertEqual(self.asked(out), 1)
                subprocess.run([self.program(self.pull_text(self.A))], check=True)

    def test_put_in_with_the_screen_off(self):
        out = self.go("idle 400\nwaitlog screen_off\n" + self.put(self.A) + "waitlog games_card_change\nsleep 700\n"  # window
                      "press B\nwaitlog screen_on\n" + self.ASKED, PP_FAKE_IDLE="1")
        self.assertLess(out.index(" screen_on"), out.index(" games_card_ask"))

    def test_put_in_while_asleep(self):
        out = self.go("press POWER\nwaitlog sleep_wake\ncard\n" + self.ASKED, PP_FAKE_SLEEP="1",
                      PP_FAKE_SLEEP_RUN=self.program(self.put_text(self.A)))
        self.assertLess(out.index("sleep_wake "), out.index(" games_card_ask"))

    def test_put_in_during_a_game(self):
        end = os.path.join(self.frames, "end.fb")
        out = self.go("press A\nwait\npress A\ningame snap up\n" + self.put(self.A, "ingame ") + f"ingame run touch {end}\nwaitlog menu_back\n" +
                      self.ASKED, FAKE_RA_UNTIL="end")
        self.assertLess(out.index("game_exit"), out.index(" games_card_ask"))
        self.assertEqual(self.states(), ["system"])

    def test_in_a_game_resumed_at_the_start(self):
        self.go(TestResume.HOLD.replace("waitall\n", ""), FAKE_RA_MODE="wait")
        out = self.go(self.ASKED, self.A, first="ingame sleep 300\nwaitall\nwait\nwaitbattery\n")
        self.assertIn(" game_launch system=GBA ", out)
        self.assertLess(out.index("game_exit"), out.index(" games_card_ask"))

    # ---- the row

    def row(self, serial, **env):
        """The script to the row, from the home screen."""
        rows = settings_rows(self.go("press START\n", serial, **env))
        return "press START\n" + "press DOWN\n" * (rows.index("sd-card-2") - 1)

    def test_the_row_is_there_with_a_card_that_can_be_used(self):
        self.assertNotIn("sd-card-2", settings_rows(self.go("press START\n")))
        self.empty(self.A, "holiday.jpg")
        self.assertIn("sd-card-2", settings_rows(self.go("press START\n", self.A)))
        subprocess.run([self.program(self.pull_text(self.A))], check=True)
        self.assertIn("sd-card-2", settings_rows(self.go("press START\n", self.B)))
        self.put_now(self.B, fs="none")
        self.assertNotIn("sd-card-2", settings_rows(self.go("press START\n")))

    def test_off_and_on_with_a_game_played_between(self):
        to = self.row(self.B)
        out = self.go(to + "snap on\npress LEFT\n" + self.SETTLED + "snap off\npress B\n" + self.PLAY + "press B\n" + to + "press RIGHT\n" + self.SETTLED
                      + "press B\n", self.B)
        self.assertEqual(self.changes(out), [("2", "0"), ("2", "0")])
        self.assertIn(" games_card_off", out)
        self.assertEqual(self.states(), ["system"])
        self.assertNotIn("host banner", out)
        self.assertNotEqual(self.pixels("on"), self.pixels("off"))
        self.assertEqual(self.chosen(), [("00000001", "1")])
        self.keep("off", "games-card-row")

    def test_off_stays_off(self):
        self.go(self.row(self.B) + "press LEFT\n" + self.SETTLED, self.B)
        out = self.go(self.PLAY, self.B)
        self.assertIn(" games_card result=off ", out)
        self.assertEqual(self.states(), ["system"])

    def test_no_then_on_in_settings(self):
        out = self.go(self.ASKED + "press B\nwaitworker\n", self.A)
        out = self.go(self.row(self.A) + "press RIGHT\n" + self.SETTLED, self.A)
        self.assertEqual(self.chosen(), [("1234ABCD", "1")])
        self.assertIn("Roms", self.on_it())

    def test_a_card_that_cannot_be_written_stays_off(self):
        self.empty(self.A, "holiday.jpg")
        to = self.row(self.A)
        out = self.go(to + "press DOWN\npress UP\nsnap off\npress RIGHT\n" + self.SETTLED + "press DOWN\npress UP\nsnap still\n", self.A, PP_FAKE_GAMESCARD_RO="1")
        self.assertIn("host banner 2nd SD card is read-only", out)
        self.assertEqual(self.pixels("off"), self.pixels("still"))
        self.assertTrue(self.on_the_system_card())

    def test_one_switch_at_a_time(self):
        """The card's repair holds the switch up: a second key does nothing."""
        go_on = os.path.join(self.tmp, "go-on")
        exec_cache.install(self.repair, f"#!/bin/sh\necho >>\"$PAPERPLANE_RUN/repairs\"\nwhile [ ! -e {shlex.quote(go_on)} ]; do sleep 0.05; done\n")
        self.empty(self.A, "holiday.jpg")
        to = self.row(self.A)
        self.put_now(self.A, dirty=True)
        out = self.go(to + f"press RIGHT\nwaitlines 1 {self.run_dir}/repairs\npress LEFT\npress LEFT\nrun touch {go_on}\n" + self.SETTLED)
        self.assertEqual(self.changes(out), [("2", "0")])
        self.assertEqual(self.chosen(), [("1234ABCD", "1")])

    def test_the_row_follows_the_card_with_settings_open(self):
        """The row under the selected one's place: the selection stays on its own row as the card comes and goes."""
        self.empty(self.A, "holiday.jpg")
        rows = settings_rows(self.go("press START\n"))
        below = "press START\n" + "press DOWN\n" * (rows.index("diag-logs") - 1)
        self.go(below + "snap none\n" + self.put(self.A) + "waitlog games_card_change\nwait\nsnap with\npress UP\nsnap row\npress DOWN\n" + self.pull(self.A) +
                "waitlog games_card_out\nwait\nsnap gone\n")
        self.assertNotEqual(self.pixels("none"), self.pixels("with"))
        self.assertEqual(self.pixels("none"), self.pixels("gone"))

    def test_pulled_at_the_row(self):
        out = self.go(self.row(self.B) + self.pull(self.B) + self.SETTLED + "press RIGHT\nwaitworker\n", self.B)
        self.assertIn("host banner 2nd SD card removed", out)
        self.assertEqual(len(self.changes(out)), 1)
        self.assertEqual(self.chosen(), [])

    def test_pulled_in_the_middle_of_a_switch(self):
        """Its device goes before the menu hears of it: the switch comes first and does nothing, then the pull."""
        pull = self.program(self.pull_text(self.B))
        turn = "sleep 0\n"  # ends the main loop's turn: the start's look at the slot, else still due, would see the pull first
        out = self.go(self.row(self.B) + turn + f"run {pull}\npress LEFT\nwaitlog games_card_change\ncard\nwaitlog games_card_change\nwaitall\nwait\n" +
                      "press B\n" + self.PLAY, self.B)
        self.assertEqual(self.states(), ["system"])
        self.assertTrue(self.on_the_system_card())
        self.assertIn("host banner 2nd SD card removed", out)


class SwitcherBase(Base):
    """A card with Recent games: TestSwitcher and TestQuickSwitch."""
    ROM = "Metroid (USA).gba"

    def setUp(self):
        super().setUp()
        self.rom = os.path.join(self.games, "Roms", "gba", self.ROM)
        touch(self.rom, b"rom bytes")
        self.recent = os.path.join(self.games, "PaperPlane", "recent")
        self.list = os.path.join(self.recent, "recent.txt")
        self.state = os.path.join(self.games, *GBA_STATES, "Metroid (USA).state.auto")
        self.frame = os.path.join(self.tmp, "frame.screen")
        touch(self.frame, ppsc(16, 12))

    def go(self, script, env=None, timeout=30):
        r = self.menu.go(script, env=env, timeout=timeout)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        return r.stdout

    def ra_env(self):
        with open(os.path.join(self.run_dir, "ra-env")) as fh:
            return dict(line.split("=", 1) for line in fh.read().splitlines() if "=" in line)

    def ra_args(self):
        with open(os.path.join(self.run_dir, "ra-args")) as fh:
            return fh.read()

    def ra_switcher(self):
        """The stand-in's switcher saves, one line each."""
        try:
            with open(os.path.join(self.run_dir, "ra-switcher")) as fh:
                return fh.read()
        except FileNotFoundError:
            return ""

    def entries(self):
        """recent.txt's entries, newest first, as dicts."""
        out = []
        with open(self.list) as fh:
            lines = fh.read().splitlines()
        self.assertEqual(lines[0], "version=1")
        for line in lines[1:]:
            k, v = line.split("=", 1)
            if k == "game":
                out.append({})
            out[-1][k] = v
        return out

    def card(self, *games):
        """recent.txt with these (rom, state or None, frame bytes or None) GBA games, newest first."""
        text = "version=1\n"
        for i, (rom, state, frame) in enumerate(games):
            path = os.path.join(self.games, "Roms", "gba", rom)
            touch(path, b"rom")
            name = "none"
            if frame is not None:
                name = f"frame{i}.screen"
                touch(os.path.join(self.recent, name), frame)
            if state:
                touch(state, b"a state")
            emulator = "emulator=mgba\n" if state and os.path.join(*GBA_STATES) in state else ""
            text += f"game={path}\nsystem=GBA\nstate={state or 'none'}\nframe={name}\n{emulator}played_at={1794571200 - i}\n"
        touch(self.list, text.encode())

    def fb(self, name):
        """A frame as scanout memory."""
        return frames_to_png.load(os.path.join(self.frames, name + ".fb"))

    def zoom_card(self):
        """Two games, the first with a frame shown at 640x480 (written again before each run: a game's exit replaces
        it)."""
        self.card((self.ROM, self.state, ppsc(16, 12, shown=(640, 480))),
                  ("Next.gba", os.path.join(self.games, *GBA_STATES, "Next.state.auto"), ppsc(16, 12, colour=0xF800)))


def set_save(path, data, later=0):
    """An in-game save as another device or a computer leaves it: the file's time moved from the one it had, or now."""
    was = os.stat(path).st_mtime if os.path.exists(path) else time.time()
    touch(path, data)
    os.utime(path, (was + later, was + later))


class TestNewerSave(SwitcherBase):
    """An in-game save that came after a game's exit (src/features/save_note.h): every way into the exit save starts the
    game from its start instead, so that the older save in the state is never written over the newer one; the state's
    file stays until the game's next exit."""
    PLAY = "waitall\npress A\nwait\npress A\nwaitlog menu_back\n"
    OPEN = "waitall\nwait\npress F\nwaitswitcher\n"

    def setUp(self):
        super().setUp()
        self.save = os.path.join(self.games, "Saves", "gba", "Metroid (USA).srm")
        os.makedirs(os.path.dirname(self.save))

    def play(self, script=PLAY, env=None):
        e = {"FAKE_SWITCHER_FRAME": self.frame, "FAKE_RA_SAVE_TO": self.save, "FAKE_RA_SAVE": "save one"}
        e.update(env or {})
        return self.go(script + "quit\n", env=e)

    def assert_from_the_start(self, out, why):
        self.assertIn(f"exit_state_skipped system=GBA why={why}\n", out)
        self.assertNotIn("list_resume", out)
        self.assertNotIn(" switcher=1", out)
        self.assertNotIn("PP_RESUME_LOAD", self.ra_env())
        self.assertEqual(self.ra_env().get("PP_FRESH_START"), "1")

    def assert_resumed(self, out):
        self.assertNotIn("exit_state_skipped", out)
        self.assertEqual(self.ra_env().get("PP_RESUME_LOAD"), self.state)

    def test_a_changed_save_from_the_list_and_from_recent_games(self):
        for script in (self.PLAY, self.OPEN + "press A\nwaitlog menu_back\n"):
            self.play()
            self.assert_resumed(self.play(script))
            set_save(self.save, b"save two", later=3600)
            self.assert_from_the_start(self.play(script, env={"FAKE_RA_MODE": "crash"}), "save_changed")
            with open(self.state, "rb") as fh:
                self.assertEqual(fh.read(), b"a switcher state")
            with open(self.save, "rb") as fh:
                self.assertEqual(fh.read(), b"save two")

    def test_the_note_decides_whatever_the_times_say(self):
        self.play()
        [e] = self.entries()
        self.assertRegex(e["state_file"], r"^16 \d+$")
        self.assertRegex(e["save"], r"^[0-9a-f]{16} 8 \d+ [0-9a-f]{16}$")
        # The same content at another time.
        for later in (2, 5 * 3600, -5 * 3600):
            set_save(self.save, b"save one", later)
            self.assert_resumed(self.play())
        # Another content, also with an older time.
        for later in (3600, -3600, 0):
            set_save(self.save, b"save two!", later)
            self.assert_from_the_start(self.play(), "save_changed")
            self.assert_resumed(self.play())  # that run's own state and save
        # A save that has gone: the state has the only one left.
        os.remove(self.save)
        self.assert_resumed(self.play())

    def test_a_first_save_from_elsewhere(self):
        self.play(env={"FAKE_RA_SAVE_TO": ""})
        set_save(self.save, b"save two", later=-3600)
        self.assert_from_the_start(self.play(), "save_new")

    def test_state_and_save_from_another_device_resume(self):
        self.play()
        for path, data in ((self.state, b"their state"), (self.save, b"their save")):
            set_save(path, data, later=86400)
        self.assert_resumed(self.play())

    def test_no_note(self):
        """An entry taken off Recent games, or one from a version without notes: the files' times."""
        self.card((self.ROM, self.state, ppsc(16, 12)))
        for forget in (False, True):
            if forget:
                os.remove(self.list)
            touch(self.save, b"save")
            now = os.stat(self.state).st_mtime
            os.utime(self.save, (now + 20, now + 20))
            self.assert_resumed(self.play(env={"FAKE_RA_MODE": "crash"}))
            os.utime(self.save, (now + 3600, now + 3600))
            self.assert_from_the_start(self.play(env={"FAKE_RA_MODE": "crash"}), "save_newer")

    def test_a_game_that_ended_without_a_state_keeps_the_older_note(self):
        self.play()
        out = self.play(env={"FAKE_SWITCHER_RESULT": "failed why=write", "FAKE_RA_SAVE": "save two"})
        self.assertIn("switcher_save result='failed why=write'", out)
        set_save(self.save, b"save two", later=60)
        self.assert_from_the_start(self.play(), "save_changed")

    def test_recent_games_shows_starting(self):
        """No Resuming screen and no last frame on the way in: the same screens as Y's."""
        self.play()
        set_save(self.save, b"save two", later=3600)
        env = {"FAKE_RA_MODE": "crash"}
        out = self.play(self.OPEN + "press A\nwaitlog menu_back\n", env=env)
        self.assert_from_the_start(out, "save_changed")
        self.assertIn("switcher_launch system=GBA resume=0 why=save_changed", out)
        fresh = [w for w in re.findall(r"switcher_exit kind=\S+", out)]
        out = self.play(self.OPEN + "press Y\nwaitlog menu_back\n", env=env)
        self.assertEqual(re.findall(r"switcher_exit kind=\S+", out), fresh)

    def test_a_large_save_is_read_after_the_game(self):
        """More than is read at the exit itself: its hash is in the list once the worker has read it."""
        with open(self.save, "wb") as fh:
            fh.write(b"a" * 700000 + b"b")
        self.play(self.PLAY + "waitworker\n", env={"FAKE_RA_SAVE_TO": ""})
        self.assertNotRegex(self.entries()[0]["save"], " 0{16}$")
        os.utime(self.save, (1794571200, 1794571200))
        self.assert_resumed(self.play(env={"FAKE_RA_SAVE_TO": ""}))


class TestEmulators(SwitcherBase):
    """GBA and SNES games in the core Settings names (src/core/emulators.h). A state stays with the core that wrote it: no
    other core loads it or writes over it, whatever the setting."""
    PLAY = "waitall\npress A\nwait\npress A\nwaitlog menu_back\n"
    FRESH = "waitall\npress A\nwait\npress Y\nwaitlog menu_back\n"
    RECENT = "waitall\nwait\npress F\nwaitswitcher\n"
    HOLD = "waitall\npress A\nwait\npress Y\ningame down POWER\nsleep 2000\n"
    CORE = {"gpsp": "gpsp_libretro.so", "mgba": "mgba_libretro.so", "arqgba": "arq_gba_libretro.so"}
    FOLDER = {"gpsp": "gpSP", "mgba": "mGBA", "arqgba": "arqGBA"}

    def setUp(self):
        super().setUp()
        self.state = self.state_of("gpsp")
        self.loose = os.path.join(self.games, "States", "gba", "Metroid (USA).state.auto")

    def state_of(self, core):
        return os.path.join(self.games, "States", "gba", self.FOLDER[core], "Metroid (USA).state.auto")

    def choose(self, core):
        settings_file(self.games, f"gba_emulator={core}\n")

    def play(self, script=PLAY, env=None):
        e = {"FAKE_SWITCHER_FRAME": self.frame}
        e.update(env or {})
        return self.go(script + "quit\n", env=e)

    def assert_ran(self, core, loaded=None):
        args = self.ra_args().splitlines()
        self.assertEqual(args[args.index("-L") + 1], os.path.join(self.cores, self.CORE[core]))
        self.assertEqual(self.ra_env().get("PP_RESUME_LOAD"), loaded)

    def text(self, path):
        with open(path, "rb") as fh:
            return fh.read()

    def page(self, keys, env=None):
        """Settings > General > Emulators (GBA, SNES and, with standalone PPSSPP, PSP), then keys."""
        rows = settings_rows(self.play("waitall\npress START\nwaitlog host settings_rows\n", env=env))
        down = "press DOWN\n" * (rows.index("emulators") - 1 - rows.index("tab-general"))
        return self.play("waitall\npress START\nwaitlog host settings_rows\n" + down + "press A\n" + keys, env=env)

    def saved(self):
        try:
            with open(os.path.join(self.games, "PaperPlane", "settings.txt")) as fh:
                return [line for line in fh.read().splitlines() if "_emulator=" in line]
        except FileNotFoundError:
            return []

    def pixels(self, name):
        with open(os.path.join(self.frames, name + ".fb"), "rb") as fh:
            return fh.read()

    def test_the_page_changes_a_systems_emulator(self):
        """A opens its list and takes one; Left and Right change it in place; the next game starts in it."""
        self.page("press A\npress DOWN\npress A\npress DOWN\npress LEFT\nwaitlog settings_saved\n")
        self.assertEqual(self.saved(), ["gba_emulator=gpsp", "snes_emulator=arqsnes"])
        self.assertIn(" game_launch system=GBA core=%s " % os.path.join(self.cores, "gpsp_libretro.so"), self.play())
        out = self.page("snap page\npress A\nsnap list\npress DOWN\npress B\nsnap b\npress A\nsnap again\npress START\nsnap start\npress A\n"
                        "press A\nsnap same\npress RIGHT\nsnap right\npress LEFT\npress A\npress DOWN\npress A\nsnap taken\npress LEFT\n"
                        "press UP\nsnap round\npress DOWN\nsnap back\npress B\nsnap settings\npress A\nsnap reopened\npress START\nsnap closed\n")
        self.assertEqual(self.pixels("list"), self.pixels("again"))
        self.assertNotEqual(self.pixels("list"), self.pixels("page"))
        for name in ("b", "start", "same", "back", "reopened"):
            self.assertEqual(self.pixels("page"), self.pixels(name), name)
        self.assertEqual(self.pixels("right"), self.pixels("taken"))
        self.assertNotEqual(self.pixels("page"), self.pixels("round"))
        self.assertEqual(self.pixels("settings"), self.pixels("closed"))
        self.assertEqual(len(re.findall(r" setting_choices setting=\d+ choices=3\n", out)), 4)
        self.assertEqual(self.saved(), ["gba_emulator=gpsp", "snes_emulator=arqsnes"])

    def test_the_page_offers_what_the_image_has(self):
        for core in ("mgba", "arqgba"):
            os.remove(os.path.join(self.cores, self.CORE[core]))
        self.choose("mgba")
        self.page("press RIGHT\nwaitlog settings_saved\n")  # SNES is its first row now
        self.assertEqual(self.saved(), ["gba_emulator=mgba", "snes_emulator=supafaust"])
        for core in ("mednafen_supafaust_libretro.so", "arq_snes_libretro.so", "mupen64plus_next_libretro.so", "arq_m68k_libretro.so", "arq_nds_libretro.so"):
            os.remove(os.path.join(self.cores, core))
        self.assertNotIn("emulators", settings_rows(self.play("waitall\npress START\nwaitlog host settings_rows\n")))
        self.play("waitall\npress VOLUP\nwaitlog settings_saved\n")
        self.assertEqual(self.saved(), ["gba_emulator=mgba", "snes_emulator=supafaust"], "kept for an image with them")

    def test_a_type_of_file_the_chosen_core_leaves_out(self):
        """The game, its states and Recent games are the next emulator's that takes it. GBA: with no setting."""
        settings_file(self.games, "snes_emulator=supafaust\n")
        shutil.rmtree(os.path.join(self.games, "Roms"))

        def zipped(name):
            data = io.BytesIO()
            with zipfile.ZipFile(data, "w") as z:
                z.writestr(name, "rom")
            return data.getvalue()

        supafaust, snes9x = ("mednafen_supafaust_libretro.so", "Beetle Supafaust", "supafaust"), ("snes9x_libretro.so", "Snes9x", None)
        mgba, gpsp = ("mgba_libretro.so", "mGBA", "mgba"), ("gpsp_libretro.so", "gpSP", None)
        for key, name, data, (core, folder, word) in (
                ("SNES", "G.sfc", b"rom", supafaust), ("SNES", "G.bs", b"rom", snes9x), ("SNES", "G.zip", zipped("G.bs"), snes9x),
                ("GBA", "G.gba", b"rom", mgba), ("GBA", "G.agb", b"rom", gpsp), ("GBA", "G.bin", b"rom", gpsp),
                ("GBA", "G.zip", zipped("G.gba"), mgba), ("GBA", "G.zip", zipped("G.agb"), gpsp), ("GBA", "G.zip", zipped("G.bin"), gpsp)):
            with self.subTest(key=key, name=name, core=core):
                shutil.rmtree(os.path.join(self.games, "States"), True)
                rom = os.path.join(self.games, "Roms", folder_of(key), name)
                touch(rom, data)
                self.assertRegex(self.play(self.FRESH), r"game_launch system=%s core=\S+/%s rom=" % (key, core))
                state = os.path.join(self.games, "States", folder_of(key), folder, "G.state.auto")
                self.assertEqual((self.entries()[0]["state"], self.entries()[0].get("emulator")), (state, word))
                self.play()
                self.assertEqual(self.ra_env().get("PP_RESUME_LOAD"), state)
                os.remove(rom)

    def test_an_added_core_has_its_own_states_and_the_systems_saves(self):
        touch(self.state, b"gpsp's state")
        touch(self.state[:-5] + "1", b"gpsp's slot")
        for core in ("mgba", "arqgba"):
            self.choose(core)
            out = self.play(self.FRESH)
            self.assertRegex(out, r"game_launch system=GBA core=\S+/%s rom=" % self.CORE[core])
            self.assert_ran(core)
            with open(os.path.join(self.run_dir, "retroarch-runtime.cfg")) as fh:
                self.assertIn(f'savefile_directory = "{self.games}/Saves/gba"\n'
                              f'savestate_directory = "{self.games}/States/gba/{self.FOLDER[core]}"\n', fh.read())
            self.assertEqual(self.text(self.state_of(core)), b"a switcher state")
            [e] = self.entries()
            self.assertEqual((e["state"], e["emulator"]), (self.state_of(core), core))
        self.assertEqual((self.text(self.state), self.text(self.state[:-5] + "1")), (b"gpsp's state", b"gpsp's slot"))

    def test_snes_and_not_super_game_boy(self):
        settings_file(self.games, "gba_emulator=arqgba\nsnes_emulator=arqsnes\n")
        for key, folder, core, states in (("SGB", "sgb", "mgba_libretro.so", "sgb/mGBA"), ("SNES", "snes", "arq_snes_libretro.so", "snes/arqSNES")):
            shutil.rmtree(os.path.join(self.games, "Roms"))
            touch(os.path.join(self.games, "Roms", folder, "G." + SYSTEMS[key]), b"rom")
            out = self.play(self.FRESH)
            self.assertRegex(out, r"game_launch system=%s core=\S+/%s rom=" % (key, core))
            self.assertTrue(os.path.exists(os.path.join(self.games, "States", states, "G.state.auto")))

    def options(self, name):
        return os.path.join(self.games, "PaperPlane", f"core-options-{name}.cfg")

    def test_the_options_of_a_systems_other_emulator(self):
        """Nintendo 64 on a card from before: Mupen64Plus-Next gets a file of its own with what it needs. The changes made for
        ParaLLEl N64 stay, and are only that core's; so do the ones made for Mupen64Plus-Next."""
        shutil.rmtree(os.path.join(self.games, "Roms"))
        touch(os.path.join(self.games, "Roms", "n64", "G.z64"), b"rom")
        mine = b'parallel-n64-gfxplugin = "glide64"\n'
        touch(self.options("N64"), mine)
        for word, core, name in (("mupen", "mupen64plus_next", "N64-mupen"), ("parallel", "parallel_n64", "N64"), ("mupen", "mupen64plus_next", "N64-mupen")):
            settings_file(self.games, f"n64_emulator={word}\n")
            self.assertRegex(self.play(self.FRESH), r"game_launch system=N64 core=\S+/%s_libretro.so rom=" % core)
            with open(os.path.join(self.run_dir, "retroarch-runtime.cfg")) as fh:
                self.assertIn(f'core_options_path = "{self.options(name)}"\n', fh.read())
            self.assertEqual(self.text(self.options("N64")), mine)
            now = self.text(self.options("N64-mupen"))
            self.assertIn(b'mupen64plus-EnableNativeResFactor = "1"\n', now)
            self.assertNotIn(b"parallel-n64", now)
            touch(self.options("N64-mupen"), now.replace(b'pak1 = "memory"', b'pak1 = "rumble"'))
        self.assertIn(b'mupen64plus-pak1 = "rumble"\n', self.text(self.options("N64-mupen")))

    def test_amiga_and_nintendo_ds(self):
        """Each emulator's core, options and states, one folder of saves. The Nintendo DS's screens are laid out for this
        device's screen, whatever a card from another says; the layout chosen in the game stays."""
        shutil.rmtree(os.path.join(self.games, "Roms"))
        for key, name, word, core, folder, opts, line in (
                ("AMIGA", "G.adf", "puae2021", "puae2021", "PUAE 2021", "AMIGA", b'puae_floppy_write_redirect = "enabled"\n'),
                ("AMIGA", "G.adf", "arqm68k", "arq_m68k", "arqM68K", "AMIGA-arqm68k", b'arq_m68k_key_y = "Space"\n'),
                ("AMIGA", "G.hdf", "arqm68k", "puae2021", "PUAE 2021", "AMIGA", b'puae_mapper_y = "RETROK_SPACE"\n'),
                ("NDS", "G.nds", "dsperate", "dsperate", "DSperate", "NDS", b'dsperate_layout = "large-small"\ndsperate_shape = "4:3"\n'),
                ("NDS", "G.nds", "arqnds", "arq_nds", "arqNDS", "NDS-arqnds", b'arq_nds_layout = "large-small"\narq_nds_shape = "4:3"\n')):
            with self.subTest(name=name, word=word):
                shutil.rmtree(os.path.join(self.games, "Roms"), True)
                rom = os.path.join(self.games, "Roms", folder_of(key), name)
                touch(rom, b"rom")
                settings_file(self.games, f"{key.lower()}_emulator={word}\n")
                self.assertRegex(self.play(self.FRESH), r"game_launch system=%s core=\S+/%s_libretro.so rom=" % (key, core))
                state = os.path.join(self.games, "States", folder_of(key), folder, "G.state.auto")
                self.assertEqual(self.entries()[0]["state"], state)
                with open(os.path.join(self.run_dir, "retroarch-runtime.cfg")) as fh:
                    cfg = fh.read()
                self.assertIn(f'core_options_path = "{self.options(opts)}"\n', cfg)
                self.assertIn(f'savefile_directory = "{self.games}/Saves/{folder_of(key)}"\n', cfg)
                self.assertIn(line, self.text(self.options(opts)))
                self.play()
                self.assertEqual(self.ra_env().get("PP_RESUME_LOAD"), state)
        for opts, core in (("NDS", b"dsperate"), ("NDS-arqnds", b"arq_nds")):
            settings_file(self.games, "nds_emulator=%s\n" % ("dsperate" if opts == "NDS" else "arqnds"))
            touch(self.options(opts), core + b'_shape = "1:1"\n' + core + b'_layout = "stacked"\n')
            self.play(self.FRESH)
            self.assertEqual(self.text(self.options(opts)), core + b'_layout = "stacked"\n' + core + b'_shape = "4:3"\n')

    def test_an_image_without_the_first_emulators(self):
        """As one without the non-commercial cores: the next emulator starts the games, and the page has no such system."""
        for core in ("parallel_n64_libretro.so", "puae2021_libretro.so"):
            os.remove(os.path.join(self.cores, core))
        self.assertEqual(settings_rows(self.play("waitall\npress START\nwaitlog host settings_rows\n"))[-3:], ["emulator-gba", "emulator-snes", "emulator-nds"])
        for key, name, core in (("N64", "G.z64", "mupen64plus_next"), ("AMIGA", "G.adf", "arq_m68k")):
            shutil.rmtree(os.path.join(self.games, "Roms"))
            touch(os.path.join(self.games, "Roms", folder_of(key), name), b"rom")
            out = self.play(self.FRESH)
            self.assertRegex(out, r"game_launch system=%s core=\S+/%s_libretro.so rom=" % (key, core))
            self.assertNotIn("host banner", out)
            self.play()
            self.assertEqual(self.ra_env().get("PP_RESUME_LOAD"), self.entries()[0]["state"])
        shutil.rmtree(os.path.join(self.games, "Roms"))
        touch(os.path.join(self.games, "Roms", "amiga", "Disk.hdf"), b"rom")
        self.assertIn("game_no_core system=AMIGA core=puae2021_libretro.so\n", self.play("waitall\npress A\nwait\npress A\nwait\n"))

    def test_a_game_on_several_disks(self):
        """The list and the count have the .m3u alone. A disk that Recent games knows, and one found by its state, still start."""
        shutil.rmtree(os.path.join(self.games, "Roms"))
        psx = os.path.join(self.games, "Roms", "psx")
        disk, m3u = os.path.join(psx, "Game (Disc 1).chd"), os.path.join(psx, "Game.m3u")
        for name in ("Game (Disc 1).chd", "Game (Disc 2).chd", "Alone.chd"):
            touch(os.path.join(psx, name), b"rom")
        self.assertIn(" items=3 ", self.play("waitall\npress A\nwait\npress DOWN\npress Y\nwaitlog menu_back\n"))
        self.assertEqual(self.entries()[0]["game"], disk)
        touch(m3u, b"Game (Disc 1).chd\r\nGame (Disc 2).chd\r\n")
        out = self.play(self.RECENT + "press A\nwaitlog menu_back\n")
        self.assertIn(" items=2 ", out)
        self.assertIn(disk, self.ra_args())
        self.assertEqual(self.ra_env().get("PP_RESUME_LOAD"), self.entries()[0]["state"])
        self.play("waitall\npress A\nwait\npress DOWN\npress DOWN\npress A\nwaitlog menu_back\n")  # round to the first: Alone, Game
        self.play("waitall\npress A\nwait\npress DOWN\npress A\nwaitlog menu_back\n")
        self.assertIn(m3u, self.ra_args())
        self.assertEqual([e["game"] for e in self.entries()], [m3u, os.path.join(psx, "Alone.chd"), disk])

    def test_a_resumes_in_the_core_that_wrote_the_exit_save_y_starts_in_the_chosen_one(self):
        cores = ["gpsp", "mgba", "arqgba"]
        for i, wrote in enumerate(cores):
            chosen = cores[(i + 1) % 3]
            for resume in (self.PLAY, self.RECENT + "press A\nwaitlog menu_back\n"):
                self.choose(wrote)
                self.play(self.FRESH)
                self.choose(chosen)
                out = self.play(resume)
                self.assert_ran(wrote, self.state_of(wrote))
                self.assertNotIn("host banner", out)
                self.assertEqual(self.entries()[0].get("emulator", "gpsp"), wrote)
                before = self.text(self.state_of(wrote))
                touch(self.state_of(wrote), before + b", untouched")
                self.play(self.RECENT + "press Y\nwaitlog menu_back\n")
                self.assert_ran(chosen)
                self.assertEqual(self.text(self.state_of(wrote)), before + b", untouched")
                self.assertEqual(self.entries()[0].get("emulator", "gpsp"), chosen)

    def test_a_game_taken_off_recent_games_resumes_the_newest(self):
        self.choose("gpsp")
        for newest in ("mgba", "gpsp", "arqgba"):
            for core in self.CORE:
                touch(self.state_of(core), b"state")
                os.utime(self.state_of(core), (1794571200 + 60 * (core == newest),) * 2)
            if os.path.exists(self.list):
                os.remove(self.list)
            out = self.play(env={"FAKE_RA_MODE": "crash"})
            self.assertIn("list_resume system=GBA emulator=%s\n" % newest, out)
            self.assert_ran(newest, self.state_of(newest))

    def test_a_core_the_image_no_longer_has(self):
        """Its games run in the system's next one, without a word, and its state is neither loaded nor lost. The default's
        too, chosen or not."""
        self.play()
        os.remove(os.path.join(self.cores, "mgba_libretro.so"))
        for setting in ("", "gba_emulator=mgba\n"):
            settings_file(self.games, setting)
            for script in (self.PLAY, self.RECENT + "press A\nwaitlog menu_back\n"):
                entry = self.text(self.list)
                self.assertNotIn("host banner", self.play(script))
                self.assert_ran("gpsp")
                self.assertEqual(self.text(self.state_of("mgba")), b"a switcher state")
                touch(self.list, entry)

    def test_a_card_of_the_version_before(self):
        """Its GBA games were gpSP's: with no emulator chosen, A goes on in gpSP from the exit save, in the update's first
        start too, where the states stay loose. Y, and a game without one, start in mGBA, with the same in-game save."""
        save = os.path.join(self.games, "Saves", "gba", "Metroid (USA).srm")
        words = os.path.join(self.tmp, "cmdline")
        a_list, a_recent = "press A\nwait\npress A\nwaitlog menu_back\n", "press F\nwaitswitcher\npress A\nwaitlog menu_back\n"
        for trial, resume, listed in ((t, r, n) for t in (True, False) for r, n in ((a_list, True), (a_recent, True), (a_list, False))):
            with self.subTest(trial=trial, resume=resume, listed=listed):
                shutil.rmtree(os.path.join(self.games, "States"), True)
                settings_file(self.games, "psp_emulator=standalone\n")
                touch(os.path.join(self.games, "PaperPlane", "names-done"))
                touch(words, b"pp_bc=trial\n" if trial else b"")
                touch(save, b"in-game save")
                self.card((self.ROM, self.loose, ppsc(16, 12)))
                if not listed:
                    os.remove(self.list)
                start = "waitall\nwait\n" if trial else "waitlog names_rename\nwaitall\nwait\n"
                state = self.loose if trial else self.state
                env = {"PP_CMDLINE": words}
                self.assertNotIn("host banner", self.play(start + resume, env))
                self.assert_ran("gpsp", state)
                self.assertEqual(self.entries()[0].get("emulator"), None)
                left = self.text(state)
                self.play(self.FRESH, env)
                self.assert_ran("mgba")
                with open(os.path.join(self.run_dir, "retroarch-runtime.cfg")) as fh:
                    self.assertIn(f'savefile_directory = "{os.path.dirname(save)}"\nsavestate_directory = "{self.games}/States/gba/mGBA"\n', fh.read())
                self.assertEqual((self.text(state), self.text(save)), (left, b"in-game save"))
                self.play(self.PLAY, env)
                self.assert_ran("mgba", self.state_of("mgba"))
        for path in (self.list, self.state, self.state_of("mgba")):
            os.remove(path)
        self.play()
        self.assert_ran("mgba")
        self.assertEqual(self.saved(), ["psp_emulator=standalone"])

    def test_a_loose_state(self):
        """gpSP's: Recent games' entry follows it into the folder, and a newer one sent later is the one resumed."""
        loose = self.loose
        self.card((self.ROM, loose, ppsc(16, 12)))
        touch(os.path.join(self.games, "PaperPlane", "names-done"))
        touch(os.path.join(self.games, "PaperPlane", "sync", "enabled"), b"1\n")
        self.play(self.RECENT + "press A\nwaitlog menu_back\n")
        self.assert_ran("gpsp", loose)
        self.assertEqual(self.entries()[0]["state"], loose, "its folder stays the game's until the move")
        touch(os.path.join(self.games, "PaperPlane", "sync", "enabled"), b"0\n")
        self.play("waitlog names_rename\nwaitall\nwait\npress F\nwaitswitcher\npress A\nwaitlog menu_back\n")
        self.assert_ran("gpsp", self.state)
        [e] = self.entries()
        self.assertEqual((e["state"], "emulator" in e), (self.state, False))
        touch(os.path.join(self.games, "PaperPlane", "sync", "enabled"), b"1\n")
        os.utime(self.state, (1794571200, 1794571200))
        touch(loose, b"sent by another device")
        self.play()
        self.assert_ran("gpsp", loose)
        os.utime(loose, (1794571100, 1794571100))
        self.play()
        self.assert_ran("gpsp", self.state)

    def test_the_cores_build_and_the_state_kept(self):
        """Another build of the core does not stop a load; where it fails, the log has both builds and the state is kept,
        one for a game, while the next exit writes its own."""
        self.choose("gpsp")
        core = os.path.join(self.cores, "gpsp_libretro.so")
        os.utime(core, (1794571200, 1794571200))
        self.play(self.FRESH)
        self.assertEqual(self.entries()[0]["core_id"], "mtime:1794571200")
        os.utime(core, (1794571300, 1794571300))
        self.play()
        self.assert_ran("gpsp", self.state)
        self.assertEqual(self.entries()[0]["core_id"], "mtime:1794571300")
        kept = self.state + ".bak"
        for script, event in ((self.PLAY, "list_resume_failed"), (self.RECENT + "press A\nwaitlog menu_back\n", "switcher_load_failed")):
            os.utime(core, (1794571400, 1794571400))
            self.play(self.FRESH)
            os.utime(core, (1794571500, 1794571500))
            touch(self.state, event.encode())
            out = self.play(script.replace("waitlog menu_back", f"waitlog {event}\nwaitlog menu_back"), env={"FAKE_RESUME_LOAD": "fail"})
            self.assertIn(event + " system=GBA written_by=mtime:1794571400 core=mtime:1794571500\n", out)
            self.assertEqual((self.text(kept), self.text(self.state)), (event.encode(), b"a switcher state"))
            self.assertEqual(self.entries()[0]["core_id"], "mtime:1794571500")

    def test_an_exit_save_that_does_not_load(self):
        """The game starts again in the chosen core; the state is kept."""
        self.choose("mgba")
        self.play()
        self.choose("gpsp")
        out = self.play(self.PLAY.replace("waitlog menu_back", "waitlog list_resume_failed\nwaitlog menu_back"),
                        env={"FAKE_RESUME_LOAD": "fail"})
        self.assertIn("list_resume_failed system=GBA", out)
        self.assert_ran("gpsp")
        self.assertEqual(self.text(self.state_of("mgba") + ".bak"), b"a switcher state")
        self.assertFalse(os.path.exists(self.state_of("mgba")))

    @linux(LINUX_SYNC)
    def test_the_power_off_resume(self):
        """The marker names the core: resumed in it whatever the setting; with that core gone or another build, the menu."""
        state = os.path.join(self.games, "PaperPlane", "resume", "game.state")
        for core, other in (("mgba", "gpsp"), ("gpsp", "arqgba"), ("arqgba", "mgba")):
            self.choose(core)
            self.assertIn("marker=1", self.play(self.HOLD, env={"FAKE_RA_MODE": "wait"}))
            self.choose(other)
            out = self.play("ingame sleep 300\nwaitall\nwait\n")
            self.assertRegex(out, r"game_launch system=GBA core=\S+/%s rom=.+ resume=1\n" % self.CORE[core])
            self.assert_ran(core, state)
            self.assertEqual(self.entries()[0].get("emulator", "gpsp"), core)
        for change in (lambda p: touch(p, b"another build"), os.remove):
            self.choose("mgba")
            self.play(self.HOLD, env={"FAKE_RA_MODE": "wait"})
            change(os.path.join(self.cores, self.CORE["mgba"]))
            out = self.play("waitall\nwait\n")
            self.assertIn("resume_skipped why=core", out)
            self.assertNotIn("game_launch", out)
            touch(os.path.join(self.cores, self.CORE["mgba"]))


class TestSwitcher(SwitcherBase):
    """Recent games (src/features/switcher.h, recent.h): every game's exit saves its auto state and last frame
    through RetroArch (the stand-in plays 0008-game-switcher.patch's part) into Recent games; Fn/Menu let go alone on a
    home screen or a system's game list opens it; A resumes from the state, Y restarts, X takes a game off; Left/Right
    slide; Off opens nothing and still saves (the list's A resumes the exit save)."""
    PLAY = "waitall\npress A\nwait\npress A\nwaitlog menu_back\n"  # the first game of the first system, ended by itself
    OPEN = "waitall\nwait\npress F\nwaitswitcher\n"

    @linux(LINUX_PROC)
    def test_every_exit_saves_the_state_and_the_frame(self):
        out = self.go(self.PLAY + "quit\n", env={"FAKE_SWITCHER_FRAME": self.frame})
        env = self.ra_env()
        frame = env["PP_SWITCHER_FRAME"]
        self.assertTrue(frame.startswith(self.recent + "/") and frame.endswith(".screen"), frame)
        self.assertIn("switcher ok", self.ra_switcher())
        self.assertRegex(out, r"switcher_save result='ok bytes=16 raw=16 ms=1 screen=\d+ screen_from=core saving=0 label_ms=-1' rc=0")
        [e] = self.entries()
        self.assertEqual((e["game"], e["system"], e["state"], e["frame"]), (self.rom, "GBA", self.state, os.path.basename(frame)))
        with open(frame, "rb") as fh, open(self.frame, "rb") as src:
            self.assertEqual(fh.read(), src.read())
        self.assertFalse(os.path.exists(self.list + ".tmp"))
        self.assertFalse(os.path.exists(os.path.join(self.run_dir, "switcher-result")))
        # The Saving label: "Saving..." in the body font on the bar's colour, centred, 24 px above the screen's bottom.
        x, y, label = env["PP_SWITCHER_LABEL"].split(",", 2)
        with open(label, "rb") as fh:
            d = fh.read()
        m, v, f, w, h, n, sw_, sh_, scr_w, scr_h = struct.unpack("<4sHHHHIHHHH", d[:24])
        self.assertEqual((m, v, f, w, h, n, len(d)), (b"PPSC", 2, 1, 9 * 12 + 32, 24 + 16, w * h * 2, 24 + w * h * 2))
        self.assertEqual((int(x), int(y)), ((scr_w - w) // 2, scr_h - 24 - h))
        self.assertEqual((scr_w, scr_h), (720, 540))
        bar = ((0x1C >> 3) << 11) | ((0x23 >> 2) << 5) | (0x2C >> 3)
        self.assertEqual(struct.unpack("<H", d[24:26])[0], bar)
        # The same game again: one entry, at the front; another game in front of it; newest first.
        other = os.path.join(self.games, "Roms", "gba", "Zelda.gba")
        touch(other, b"rom")
        self.go("waitall\npress A\nwait\npress DOWN\npress A\nwaitlog menu_back\nquit\n")
        self.go(self.PLAY + "quit\n")
        self.assertEqual([e["game"] for e in self.entries()], [self.rom, other])
        self.assertEqual(self.entries()[0]["frame"], "none")  # no frame this time: the old one went
        self.assertFalse(os.path.exists(frame))

    def test_retroarch_s_own_menu_and_ports_save_nothing(self):
        out = self.go("waitall\npress START\npress L1\npress UP\npress UP\npress UP\npress A\nwaitlog menu_back\nquit\n")
        self.assertIn("ra_menu_launch", out)
        self.assertNotIn("PP_SWITCHER_FRAME", self.ra_env())
        self.assertNotIn("switcher_save", out)
        self.assertFalse(os.path.exists(self.list))

    def test_fn_alone_opens_and_closes_it(self):
        self.card((self.ROM, self.state, ppsc(16, 12)))
        # F with a volume key (the light), F with Start: a modifier, nothing opens. F alone opens; F again closes.
        out = self.go("waitall\nwait\ndown F\npress VOLUP\nup F\ndown F\npress UP\nup F\nsleep 200\nsnap no\npress F\n"
                      "waitswitcher\nsnap open\npress F\nsleep 100\nsnap closed\nquit\n")
        self.assertEqual(out.count("switcher_open"), 1, out)
        self.assertIn("switcher_close why=f", out)
        self.assertIn("switcher_read games=1 frames=1", out)
        self.assertNotEqual(self.pixels("no"), self.pixels("open"))
        self.assertEqual(self.pixels("no")[60 * 720 * 4:400 * 720 * 4], self.pixels("closed")[60 * 720 * 4:400 * 720 * 4])
        # Not in Settings; B closes it.
        out = self.go("waitall\nwait\npress START\npress F\nsleep 100\npress B\npress F\nwaitswitcher\npress B\nsleep 100\nquit\n")
        self.assertEqual(out.count("switcher_open"), 1, out)
        self.assertIn("switcher_close why=b", out)

    def game_list(self, n=20):
        """GBA with n more games than the switcher's: more than a screen of them."""
        for i in range(n):
            touch(os.path.join(self.games, "Roms", "gba", f"Game {i:02}.gba"), b"rom")

    def test_a_game_list_opens_it_and_gets_it_back(self):
        # Fn/Menu alone in a system's game list, scrolled with the cursor part way down: Recent games over it. B, or
        # Fn/Menu again, closes it on the same list, cursor and scroll; a game started from it comes back to that list.
        self.game_list()
        self.card((self.ROM, self.state, ppsc(16, 12)))
        body = slice(60 * 720 * 4, 540 * 720 * 4)  # under the title bar (its clock)
        out = self.go("waitall\nwait\npress A\nwait\n" + "press DOWN\n" * 16 + "press UP\nsleep 100\nsnap list\npress F\n"
                      "waitswitcher\nsnap open\npress B\nsleep 100\nsnap b\npress F\nwaitswitcher\npress F\nsleep 100\nsnap f\n"
                      "press F\nwaitswitcher\npress A\nwaitlog menu_back\nsleep 100\nsnap back\nquit\n")
        self.assertEqual(out.count("switcher_open"), 3, out)
        self.assertIn("switcher_close why=b", out)
        self.assertIn("switcher_close why=f", out)
        self.assertIn("switcher_launch system=GBA resume=1", out)
        self.assertRegex(out, r"game_launch system=GBA .*rom=" + re.escape(self.rom) + r" switcher=1\n")
        listed = self.pixels("list")[body]
        self.assertNotEqual(self.pixels("open")[body], listed)
        for name in ("b", "f", "back"):
            self.assertEqual(self.pixels(name)[body], listed, name)

    def test_fn_combos_in_a_game_list_stay_as_they_were(self):
        # In a game list F is a modifier as before: F with a volume key sets the light, F with Up moves the cursor,
        # and neither opens Recent games; F with Start asks for the text menu where the device has one.
        self.game_list()
        self.card((self.ROM, self.state, ppsc(16, 12)))
        facts = os.path.join(self.tmp, "paperplane-device")
        with open(facts, "w") as fh:
            fh.write("PP_CAP_TEXT_MENU='1'\n")
        body = slice(60 * 720 * 4, 540 * 720 * 4)
        out = self.go("waitall\nwait\npress A\nwait\npress DOWN\npress DOWN\nsleep 100\nsnap before\ndown F\npress VOLUP\nup F\n"
                      "down F\npress UP\nup F\nsleep 200\nsnap after\npress UP\nsleep 100\nsnap up\ndown F\npress START\n",
                      env={"PP_DEVICE_FACTS": facts})
        self.assertNotIn("switcher_open", out)
        self.assertIn("host brightness", out)
        self.assertNotEqual(self.pixels("after")[body], self.pixels("before")[body])  # the cursor moved up one
        with open(os.path.join(self.run_dir, "request")) as fh:
            self.assertEqual(fh.read().strip(), "menu")

    def test_left_right_slide_and_chain(self):
        # Right and Left slide (a run of moving frames, its test-log line); held Right chains to the last game, at the
        # same frame as stepping there one press at a time; Left at the first game does nothing.
        games = [(f"G{i}.gba", os.path.join(self.games, *GBA_STATES, f"G{i}.state.auto"), ppsc(16, 12, colour=0x1F << i))
                 for i in range(4)]
        self.card(*games)
        out = self.go(self.OPEN + "press LEFT\nsleep 300\ndown RIGHT\nsleep 900\nup RIGHT\nwaitswitcher\nsnap held\n"
                      "press LEFT\npress LEFT\npress LEFT\nwaitswitcher\nsnap first\npress RIGHT\nwaitswitcher\npress RIGHT\n"
                      "waitswitcher\npress RIGHT\nwaitswitcher\nsnap stepped\nquit\n", env={"pp_testlog": "1"})
        runs = [(int(m), int(f)) for m, f in re.findall(r"switcher_anim moves=(\d+) frames=(\d+)", out)]
        self.assertEqual(sum(m for m, _ in runs), 9, out)  # 3 held, 3 Left, 3 Right: nothing for the first Left
        self.assertTrue(all(f > m for m, f in runs), out)
        body = slice(60 * 720 * 4, 540 * 720 * 4)
        self.assertEqual(self.pixels("held")[body], self.pixels("stepped")[body])
        self.assertNotEqual(self.pixels("held")[body], self.pixels("first")[body])

    def test_off_still_saves_and_opens_nothing(self):
        """Off hides Recent games: Fn/Menu opens nothing, and every exit still saves the state and frame for the list's
        A (main.c switcher_prepare)."""
        settings_file(self.games, "game_switcher=off\n")
        out = self.go(self.PLAY + "press F\nsleep 200\nquit\n", env={"FAKE_SWITCHER_FRAME": self.frame})
        self.assertIn("game_switcher=0", out)
        self.assertIn("PP_SWITCHER_FRAME", self.ra_env())
        self.assertIn("switcher ok", self.ra_switcher())
        self.assertEqual(self.entries()[0]["game"], self.rom)
        self.assertNotIn("switcher_open", out)

    def test_a_on_the_list_resumes_the_exit_save_y_starts_fresh(self):
        """A on the game in its list: its exit save through PP_RESUME_LOAD, as A on Recent games; a state the list does
        not name (taken off Recent games, or Recent games off) still found where RetroArch writes it; Y: none."""
        self.card((self.ROM, self.state, ppsc(16, 12)))
        out = self.go(self.PLAY + "quit\n")
        self.assertIn("list_resume system=GBA emulator=mgba", out)
        self.assertEqual(self.ra_env().get("PP_RESUME_LOAD"), self.state)
        self.assertIn("load " + self.state, self.ra_args())
        self.assertNotIn("host banner", out)
        os.remove(self.list)
        touch(self.state, b"state")
        settings_file(self.games, "game_switcher=off\n")
        out = self.go(self.PLAY + "quit\n")
        self.assertIn("list_resume system=GBA emulator=mgba", out)
        self.assertEqual(self.ra_env().get("PP_RESUME_LOAD"), self.state)
        out = self.go("waitall\npress A\nwait\npress Y\nwaitlog menu_back\nquit\n")
        self.assertNotIn("list_resume", out)
        self.assertNotIn("PP_RESUME_LOAD", self.ra_env())
        self.assertEqual(self.ra_env().get("PP_FRESH_START"), "1")

    def test_a_recent_games_entry_without_a_state_decides_for_the_list(self):
        """An entry with no state (hardcore, a core without states) is trusted: an older .auto on the card is not loaded
        from the list, as from Recent games."""
        self.card((self.ROM, None, ppsc(16, 12)))
        touch(self.state, b"older state")
        out = self.go(self.PLAY + "quit\n")
        self.assertNotIn("list_resume", out)
        self.assertNotIn("PP_RESUME_LOAD", self.ra_env())

    def test_a_on_the_list_without_an_exit_save_is_a_plain_start(self):
        out = self.go(self.PLAY + "quit\n")
        self.assertNotIn("list_resume", out)
        self.assertNotIn("PP_RESUME_LOAD", self.ra_env())
        self.assertNotIn("PP_FRESH_START", self.ra_env())

    def test_an_exit_save_that_does_not_load_from_the_list_starts_the_game_fresh(self):
        self.card((self.ROM, self.state, ppsc(16, 12)))
        out = self.go(self.PLAY + "waitlog menu_back\nquit\n", env={"FAKE_RESUME_LOAD": "fail"})
        self.assertIn("game_exit rc=75", out)
        self.assertIn("list_resume_failed system=GBA", out)
        self.assertEqual(out.count(" game_launch system="), 2)
        self.assertNotIn("PP_RESUME_LOAD", self.ra_env())  # the second launch: from its start
        self.assertEqual(self.ra_env().get("PP_FRESH_START"), "1")
        self.assertNotIn("host banner", out)

    def test_a_resumes_from_the_state_y_restarts(self):
        self.card((self.ROM, self.state, ppsc(16, 12, shown=(640, 480))))
        out = self.go(self.OPEN + "press A\nwaitlog menu_back\nquit\n")
        self.assertIn("switcher_launch system=GBA resume=1", out)
        self.assertIn("PP_RESUME_LOAD=" + self.state, "PP_RESUME_LOAD=" + self.ra_env().get("PP_RESUME_LOAD", ""))
        self.assertIn("load " + self.state, self.ra_args())
        self.assertRegex(out, r"game_launch system=GBA .* switcher=1\n")
        self.assertIn("switcher_close why=launch", out)
        self.assertNotIn("PP_FRESH_START", self.ra_env())
        out = self.go(self.OPEN + "press Y\nwaitlog menu_back\nquit\n")
        self.assertIn("switcher_launch system=GBA resume=0 why=restart", out)
        self.assertNotIn("PP_RESUME_LOAD", self.ra_env())
        self.assertNotIn("load ", self.ra_args())
        self.assertEqual(self.ra_env().get("PP_FRESH_START"), "1")  # the game from its start (the list's Y too)

    @linux(LINUX_FS)
    def test_dreamcast_exit_state_in_its_folder_and_a_resumes_it(self):
        """A Dreamcast game (an .m3u): its system folder is Bios, as every system's, its saves in Saves/dreamcast and states in States/dreamcast/Flycast; nothing is copied
        into Saves/dreamcast (each game's card is the core's own, new). Its exit state is named in Recent games, A resumes
        from it, and that launch has the same system folder."""
        m3u = os.path.join(self.games, "Roms", "dreamcast", "Shenmue", "Shenmue.m3u")
        touch(m3u, b"Shenmue (Disc 1).chd\n")
        dc = "waitall\npress DOWN\npress A\nwait\npress A\nwait\npress A\nwaitlog menu_back\n"  # DC, Shenmue/, the .m3u
        self.go(dc + "quit\n", env={"FAKE_SWITCHER_FRAME": self.frame})
        self.assertIn(m3u, self.ra_args())
        with open(os.path.join(self.run_dir, "retroarch-runtime.cfg")) as fh:
            first = fh.read()
        self.assertIn(f'system_directory = "{self.games}/Bios"\n', first)
        self.assertIn(f'savefile_directory = "{self.games}/Saves/dreamcast"\nsavestate_directory = "{self.games}/States/dreamcast/Flycast"\n',
                      first)
        self.assertEqual(os.listdir(os.path.join(self.games, "Saves", "dreamcast")), [])
        state = os.path.join(self.games, "States", "dreamcast", "Flycast", "Shenmue.state.auto")
        self.assertTrue(os.path.exists(state))
        e = self.entries()[0]
        self.assertEqual((e["game"], e["system"], e["state"]), (m3u, "DC", state))
        out = self.go(self.OPEN + "press A\nwaitlog menu_back\nquit\n")
        self.assertIn("switcher_launch system=DC resume=1", out)
        self.assertIn("load " + state, self.ra_args())
        with open(os.path.join(self.run_dir, "retroarch-runtime.cfg")) as fh:
            self.assertEqual(fh.read(), first)

    def test_a_zooms_while_retroarch_starts(self):
        # RetroArch starts at A, nothing drawn before it: the zoom held part way (PP_ABN_FREEZE: never over) does not
        # hold the game back, and its frames come after the launch. Held at 0 it is Recent games as it was on screen;
        # held at 1 it is the Resuming screen's frame as drawn once the zoom is over: the picture alone, at full
        # brightness, where RetroArch shows the game.
        script = self.OPEN + "snap open\npress A\nwaitlog menu_back\nquit\n"
        self.zoom_card()
        out = self.go(script, env={"PP_ABN_FREEZE": "0.5", "pp_testlog": "1"})
        self.assertRegex(out, r"switcher_exit kind=zoom frames=[1-9]\d* label=0 why=ended ")
        self.assertRegex(out, r"switcher_zoom moves=1 frames=[1-9]")
        self.assertLess(out.index("switcher_launch "), out.index("game_launch system="))
        self.assertLess(out.index("game_launch system="), out.index("switcher_zoom "))
        self.assertNotIn("launching.fb", os.listdir(self.frames))
        self.assertNotEqual(self.fb("zoom"), self.fb("open"))
        self.zoom_card()
        self.go(script, env={"PP_ABN_FREEZE": "0"})
        self.assertEqual(self.fb("zoom"), self.fb("open"))
        self.zoom_card()
        self.go(script, env={"PP_ABN_FREEZE": "1"})
        last = self.fb("zoom")
        self.zoom_card()
        out = self.go(self.OPEN + "press A\nwaitlog menu_back\nquit\n", env={"FAKE_RA_SLEEP": "0.6"})
        self.assertIn("switcher_exit kind=zoom ", out)
        self.assertEqual(last, self.fb("resuming"))
        # 640x480 shown on 720x540: 640x480 at (40, 30), black around; the picture undimmed, no lines.
        panel = self.pixels("resuming")
        at = lambda x, y: panel[(y * 720 + x) * 4:(y * 720 + x) * 4 + 3]
        self.assertEqual(at(39, 270), b"\0\0\0")
        self.assertEqual(at(40, 30), b"\0\xff\0")
        self.assertEqual(at(360, 270), b"\0\xff\0")
        self.assertEqual(at(679, 509), b"\0\xff\0")
        self.assertEqual(at(680, 510), b"\0\0\0")

    def box_rect(self):
        """The Resuming box on the 720x540 panel: "Resuming..." in the body font (12x24) with 16 px either side and 8
        above and below, centred, 24 px above the bottom (as the Saving label)."""
        w, h = 11 * 12 + 2 * 16, 24 + 2 * 8
        return (720 - w) // 2, 540 - 24 - h, w, h

    def test_the_resuming_box_only_after_a_second(self):
        # A load past SW_LABEL_MS: from a second after A the Resuming box fades in over the picture, which stays at full
        # brightness (no darkening, no lines); its fade takes SW_FADE_MS, a frame each refresh. The game's own picture
        # up before the second (pp_display_shown): nothing more is drawn, no box; up before the zoom's first frame: no
        # frame at all.
        script = self.OPEN + "press A\nwaitlog menu_back\nquit\n"
        self.zoom_card()
        out = self.go(script, env={"FAKE_RA_UNTIL": "resuming-box"})
        since = int(re.search(r"switcher_label since_key_ms=(\d+)", out).group(1))
        self.assertGreaterEqual(since, 1000)
        m = re.search(r"switcher_exit kind=zoom frames=\d+ label=1 why=done since_key_ms=(\d+) box_frames=(\d+)\n", out)
        self.assertTrue(m, out)
        self.assertGreaterEqual(int(m.group(1)) - since, 150)
        self.assertGreater(int(m.group(2)), 1)
        panel, quiet = self.pixels("resuming-box"), self.pixels("resuming")
        at = lambda p, x, y: p[(y * 720 + x) * 4:(y * 720 + x) * 4 + 3]
        bx, by, bw, bh = self.box_rect()
        bar = bytes((0x2C, 0x23, 0x1C))  # COL_BAR, B G R
        self.assertEqual((at(panel, bx, by), at(panel, bx + bw - 1, by + bh - 1)), (bar, bar))
        self.assertEqual((at(panel, bx - 1, by), at(panel, bx, by - 1)), (b"\0\xff\0", b"\0\xff\0"))
        self.assertTrue(row_has_text(panel, by + 8, by + bh - 8, bar))
        # Everywhere else the frame as the zoom left it.
        for y in range(540):
            row = slice(y * 720 * 4, (y + 1) * 720 * 4)
            if by <= y < by + bh:
                self.assertEqual(panel[y * 2880:y * 2880 + bx * 4], quiet[y * 2880:y * 2880 + bx * 4])
                self.assertEqual(panel[y * 2880 + (bx + bw) * 4:(y + 1) * 2880], quiet[y * 2880 + (bx + bw) * 4:(y + 1) * 2880])
            else:
                self.assertEqual(panel[row], quiet[row], y)
        self.assertFalse(os.path.exists(os.path.join(self.frames, "resuming-label.fb")))
        self.zoom_card()
        out = self.go(script, env={"FAKE_RA_SLEEP": "1.6", "PP_FAKE_GAME_SHOWN_MS": "400"})
        self.assertNotIn("switcher_label", out)
        self.assertRegex(out, r"switcher_exit kind=zoom frames=\d+ label=0 why=shown .* box_frames=0\n")
        self.zoom_card()
        out = self.go(script, env={"FAKE_RA_SLEEP": "0.6", "PP_FAKE_GAME_SHOWN_MS": "0"})
        self.assertRegex(out, r"switcher_exit kind=zoom frames=0 label=0 why=shown ")

    def test_the_box_stops_once_the_game_is_up(self):
        # The order: RetroArch's picture up while the box fades in (pp_display_shown, 1080 ms after the launch): the
        # fade stops there, nothing more is drawn, it is never drawn whole; the exit says why. Then the game, alone.
        script = self.OPEN + "press A\nwaitlog menu_back\nquit\n"
        self.zoom_card()
        out = self.go(script, env={"FAKE_RA_SLEEP": "1.6", "PP_FAKE_GAME_SHOWN_MS": "1080"})
        m = re.search(r"switcher_exit kind=zoom frames=\d+ label=(\d) why=shown since_key_ms=(\d+) box_frames=(\d+)\n", out)
        self.assertTrue(m, out)
        self.assertGreaterEqual(int(m.group(2)), 1080)
        self.assertFalse(os.path.exists(os.path.join(self.frames, "resuming-box.fb")))
        self.assertLess(out.index("switcher_exit "), out.index("game_exit "))

    def test_the_box_fade_is_a_blend(self):
        # Held part way (PP_BOX_FREEZE 0.5, eased 0.875): each byte of the frame is the zoom's last frame and the whole
        # box mixed at a = 224 / 256: (quiet * (256 - a) + whole * a) / 256; outside the box that is the frame itself.
        script = self.OPEN + "press A\nwaitlog menu_back\nquit\n"
        self.zoom_card()
        self.go(script, env={"FAKE_RA_UNTIL": "resuming-box"})
        quiet, whole = self.fb("resuming"), self.fb("resuming-box")
        self.zoom_card()
        out = self.go(script, env={"FAKE_RA_UNTIL": "box-fade", "PP_BOX_FREEZE": "0.5"})
        self.assertRegex(out, r"switcher_exit kind=zoom frames=\d+ label=1 why=ended ")
        a = int((1 - 0.5 ** 3) * 256 + 0.5)
        self.assertEqual(self.fb("box-fade"), bytes((q * (256 - a) + w * a) >> 8 for q, w in zip(quiet, whole)))

    def test_after_the_game_the_menu_not_the_launch_frame(self):
        # RetroArch's CRTC restore at its exit puts the menu's buffer on screen before the menu draws ("restored": the
        # buffer at the take-back). Once the game's picture is up (pp_display_shown) the menu has drawn its screen after
        # the game there: after a resumed game the first frame is the menu's new one, never the zoom's picture (the
        # last save's frame); after a launch from a list, never Starting.
        body = slice(60 * 720 * 4, 540 * 720 * 4)  # under the title bar (its clock)
        self.zoom_card()
        out = self.go(self.OPEN + "press A\nwaitlog menu_back\nquit\n",
                      env={"FAKE_RA_SLEEP": "0.8", "PP_FAKE_GAME_SHOWN_MS": "400"})
        shown = re.search(r"switcher_exit kind=zoom frames=[1-9]\d* label=0 why=shown since_key_ms=(\d+) ", out)
        self.assertIsNotNone(shown, out)
        self.assertGreaterEqual(int(shown[1]), 400, out)  # the game's picture is up 400 ms after the key
        restored = self.fb("restored")
        self.assertNotEqual(restored, self.fb("resuming"))
        self.assertEqual(restored[body], self.fb("back")[body])
        self.assertEqual(self.fb("game-up"), restored)
        # Up while the zoom still runs: the same.
        self.zoom_card()
        self.go(self.OPEN + "press A\nwaitlog menu_back\nquit\n", env={"FAKE_RA_SLEEP": "0.6", "PP_FAKE_GAME_SHOWN_MS": "100"})
        self.assertEqual(self.fb("restored")[body], self.fb("back")[body])
        # A launch from a list: up during its fade.
        out = self.go(self.PLAY + "quit\n", env={"FAKE_RA_SLEEP": "0.6", "PP_FAKE_GAME_SHOWN_MS": "100"})
        self.assertRegex(out, r"launch_fade kind=fade frames=[1-9]\d* label=0 why=shown ")
        self.assertNotEqual(self.fb("restored"), self.fb("fade"))
        self.assertEqual(self.fb("restored")[body], self.fb("back")[body])
        # The game's picture never up: the buffer is what was on screen last, the fade's end, nothing drawn after it.
        os.remove(os.path.join(self.frames, "game-up.fb"))
        self.go(self.PLAY + "quit\n", env={"FAKE_RA_SLEEP": "0.3"})
        self.assertEqual(self.fb("restored"), self.fb("faded"))
        self.assertEqual(set(self.fb("faded")), {0})
        self.assertFalse(os.path.exists(os.path.join(self.frames, "game-up.fb")))

    def test_y_fades_to_black_then_starting(self):
        # Y: the screen fades to black while RetroArch starts (held half way: each pixel at the eased share), black to
        # the second after Y, then the Starting screen as a launch from a list's; the game fresh.
        self.zoom_card()
        out = self.go(self.OPEN + "snap open\npress Y\nwaitlog menu_back\nquit\n", env={"PP_ABN_FREEZE": "0.5"})
        self.assertRegex(out, r"switcher_exit kind=fade frames=[1-9]\d* label=0 why=ended ")
        self.assertLess(out.index("game_launch system="), out.index("switcher_exit "))
        k = int((1 - (1 - 0.5 ** 3)) * 256 + 0.5)
        self.assertEqual(self.fb("fade"), bytes(b * k >> 8 for b in self.fb("open")))
        self.zoom_card()
        out = self.go(self.OPEN + "press Y\nwaitlog menu_back\nquit\n", env={"FAKE_RA_SLEEP": "0.6"})
        label = re.search(r"switcher_label since_key_ms=(\d+)", out)
        if label:  # the stand-in outlived the 1 s label time on a busy host: Starting then, never sooner
            self.assertGreaterEqual(int(label[1]), 1000, out)
        else:
            self.assertRegex(out, r"switcher_exit kind=fade frames=[1-9]\d* label=0 why=ended ")
            self.assertEqual(set(self.fb("faded")), {0})
            self.assertFalse(os.path.exists(os.path.join(self.frames, "starting.fb")))
        self.zoom_card()
        if label:
            os.remove(os.path.join(self.frames, "starting.fb"))
        out = self.go(self.OPEN + "press Y\nwaitlog menu_back\nquit\n", env={"FAKE_RA_UNTIL": "starting"})
        self.assertGreaterEqual(int(re.search(r"switcher_label since_key_ms=(\d+)", out).group(1)), 1000)
        self.assertRegex(out, r"switcher_exit kind=fade frames=[1-9]\d* label=1 why=done ")
        self.assertNotIn("PP_RESUME_LOAD", self.ra_env())
        panel = self.pixels("starting")
        bg = panel[(300 * 720 + 5) * 4:(300 * 720 + 5) * 4 + 3]
        self.assertTrue(row_has_text(panel, 200, 340, bg))  # "Starting" and the name

    def test_a_launch_from_a_list_fades_while_retroarch_starts(self):
        # A from a list: nothing drawn between the key and RetroArch's start (game_spawn, the menu's own time from the
        # key); then the screen as it was fades to black (held half way: each pixel at the eased share, as Y's fade).
        out = self.go("waitall\npress A\nwait\nsnap list\npress A\nwaitlog menu_back\nquit\n",
                      env={"PP_ABN_FREEZE": "0.5", "pp_testlog": "1"})
        self.assertRegex(out, r"launch_fade kind=fade frames=[1-9]\d* label=0 why=ended ")
        self.assertRegex(out, r"launch_anim moves=1 frames=[1-9]")
        self.assertRegex(out, r"game_spawn since_key_ms=\d+\n")
        self.assertLess(out.index("game_launch system="), out.index("game_spawn "))
        self.assertLess(out.index("game_spawn "), out.index("launch_anim "))
        self.assertNotIn("switcher_exit", out)  # a list's launch, not Recent games'
        self.assertFalse(os.path.exists(os.path.join(self.frames, "launching.fb")))
        k = int((1 - (1 - 0.5 ** 3)) * 256 + 0.5)
        self.assertEqual(self.fb("fade"), bytes(b * k >> 8 for b in self.fb("list")))

    def test_a_slow_start_shows_starting_after_a_second(self):
        # A start past SW_LABEL_MS: black after the fade, then from a second after A the Starting screen fades in from
        # black (held part way: each byte the whole screen's at the eased share), a frame each refresh, and stays.
        script = "waitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n"
        out = self.go(script, env={"FAKE_RA_UNTIL": "launching"})
        self.assertEqual(set(self.fb("faded")), {0})
        since = int(re.search(r"launch_label since_key_ms=(\d+)", out).group(1))
        self.assertGreaterEqual(since, 1000)
        m = re.search(r"launch_fade kind=fade frames=\d+ label=1 why=done since_key_ms=(\d+) box_frames=(\d+)\n", out)
        self.assertTrue(m, out)
        self.assertGreaterEqual(int(m.group(1)) - since, 150)
        self.assertGreater(int(m.group(2)), 1)
        whole = self.fb("launching")
        panel = self.pixels("launching")
        bg = panel[(300 * 720 + 5) * 4:(300 * 720 + 5) * 4 + 3]
        self.assertTrue(row_has_text(panel, 200, 340, bg))  # "Starting" and the name
        out = self.go(script, env={"FAKE_RA_UNTIL": "box-fade", "PP_BOX_FREEZE": "0.5"})
        self.assertRegex(out, r"launch_fade kind=fade frames=\d+ label=1 why=ended ")
        a = int((1 - 0.5 ** 3) * 256 + 0.5)
        self.assertEqual(self.fb("box-fade"), bytes(w * a >> 8 for w in whole))
        # The game up before the second: no label, nothing more drawn.
        out = self.go(script, env={"FAKE_RA_SLEEP": "1.6", "PP_FAKE_GAME_SHOWN_MS": "400"})
        self.assertNotIn("launch_label", out)
        self.assertRegex(out, r"launch_fade kind=fade frames=\d+ label=0 why=shown .* box_frames=0\n")

    def n64_card(self):
        """The card with one Nintendo 64 game alone (a system slow to start, PP_SYS_F_SLOW_START)."""
        os.remove(self.rom)
        touch(os.path.join(self.games, "Roms", "n64", "Banjo-Kazooie.z64"), b"rom bytes")

    def test_starting_stays_black_on_a_light_background(self):
        # The Starting screen leads into the game: black with the default palette's text whatever the Background, the
        # same screen as Charcoal's.
        self.n64_card()
        script = "waitall\npress A\nwait\nsnap list\npress A\nwaitlog menu_back\nquit\n"
        self.go(script, env={"FAKE_RA_UNTIL": "launching"})
        dark = self.fb("launching")
        os.remove(os.path.join(self.frames, "launching.fb"))
        settings_file(self.games, "background=white\n")
        self.go(script, env={"FAKE_RA_UNTIL": "launching"})
        self.assertEqual(self.pixels("list")[(300 * 720 + 700) * 4:(300 * 720 + 700) * 4 + 3], b"\xff\xff\xff")
        self.assertEqual(self.fb("launching"), dark)

    def test_a_slow_system_crosses_into_starting_at_once(self):
        # N64: the list fades while the Starting screen fades in (held half way: each byte the list's and the Starting
        # screen's at the eased shares); at the fade's end the Starting screen whole, plain black with no title bar,
        # and nothing more until the game: no label a second later.
        self.n64_card()
        script = "waitall\npress A\nwait\nsnap list\npress A\nwaitlog menu_back\nquit\n"
        out = self.go(script, env={"FAKE_RA_UNTIL": "launching", "FAKE_RA_SLEEP": "1.6"})
        self.assertRegex(out, r"launch_fade kind=fade frames=[1-9]\d* label=0 why=done ")
        self.assertNotIn("launch_label", out)
        self.assertLess(out.index("game_spawn "), out.index("launch_fade "))
        self.assertEqual(self.ra_env().get("PP_FADE_IN_MS"), "250")
        panel = self.pixels("launching")
        self.assertFalse(row_has_text(panel, 0, 60, b"\0\0\0"))  # black where the title bar would be
        self.assertTrue(row_has_text(panel, 200, 340, b"\0\0\0"))  # "Starting" and the name
        starting = self.fb("launching")
        out = self.go(script, env={"FAKE_RA_SLEEP": "0.6", "PP_ABN_FREEZE": "0.5"})
        self.assertRegex(out, r"launch_fade kind=fade frames=[1-9]\d* label=0 why=ended ")
        k = int((1 - (1 - 0.5 ** 3)) * 256 + 0.5)
        self.assertEqual(self.fb("fade"), bytes((u * k + o * (256 - k)) >> 8 for u, o in zip(self.fb("list"), starting)))

    def test_the_game_fades_in_only_after_a_start_in_black(self):
        # RetroArch's fade-in (PP_FADE_IN_MS, patch 0010): after a list's launch and Y, not after A's zoom into the
        # game's picture, whose resume picks up from it.
        self.go(self.PLAY + "quit\n")
        self.assertEqual(self.ra_env().get("PP_FADE_IN_MS"), "250")
        self.zoom_card()
        self.go(self.OPEN + "press A\nwaitlog menu_back\nquit\n")
        self.assertIn("PP_RESUME_LOAD", self.ra_env())
        self.assertNotIn("PP_FADE_IN_MS", self.ra_env())
        self.zoom_card()
        self.go(self.OPEN + "press Y\nwaitlog menu_back\nquit\n")
        self.assertEqual(self.ra_env().get("PP_FADE_IN_MS"), "250")
        # The list's A from the exit save: RetroArch holds the picture until the restored game; no fade-in either.
        self.card((self.ROM, self.state, ppsc(16, 12)))
        self.go(self.PLAY + "quit\n")
        self.assertEqual(self.ra_env().get("PP_RESUME_LOAD"), self.state)
        self.assertNotIn("PP_FADE_IN_MS", self.ra_env())

    def test_a_state_that_does_not_load_starts_the_game_fresh(self):
        self.card((self.ROM, self.state, ppsc(16, 12)))
        out = self.go(self.OPEN + "press A\nwaitlog menu_back\nwaitlog menu_back\nquit\n", env={"FAKE_RESUME_LOAD": "fail"})
        self.assertIn("game_exit rc=75", out)
        self.assertIn("switcher_load_failed system=GBA", out)
        self.assertEqual(out.count(" game_launch system="), 2)
        self.assertNotIn("PP_RESUME_LOAD", self.ra_env())  # the second launch: fresh
        self.assertNotIn("host banner", out)
        self.assertLess(out.index("switcher_load_failed"), out.rindex("game_launch"))

    def test_no_state_is_a_plain_start(self):
        # Hardcore: the frame alone; A starts the game as the emulator does. A state the user deleted: the same.
        out = self.go(self.PLAY + "quit\n", env={"FAKE_SWITCHER_RESULT": "fresh", "FAKE_SWITCHER_FRAME": self.frame})
        self.assertRegex(out, r"switcher_save result='fresh screen=\d+ screen_from=core saving=0 label_ms=-1' rc=0")
        [e] = self.entries()
        self.assertEqual(e["state"], "none")
        self.assertNotEqual(e["frame"], "none")
        out = self.go(self.OPEN + "press A\nwaitlog menu_back\nquit\n", env={"FAKE_SWITCHER_RESULT": "fresh"})
        self.assertIn("switcher_launch system=GBA resume=0 why=no_state", out)
        self.assertNotIn("PP_RESUME_LOAD", self.ra_env())
        self.assertNotIn("PP_FRESH_START", self.ra_env())  # the emulator's own start, as the list's A
        self.card((self.ROM, self.state, None))
        os.remove(self.state)
        out = self.go(self.OPEN + "press A\nwaitlog menu_back\nquit\n", env={"FAKE_SWITCHER_RESULT": "none"})
        self.assertIn("switcher_launch system=GBA resume=0 why=state_missing", out)

    def test_x_takes_a_game_off_and_keeps_its_state(self):
        other = os.path.join(self.games, *GBA_STATES, "Other.state.auto")
        self.card((self.ROM, self.state, ppsc(16, 12)), ("Other.gba", other, ppsc(8, 8)))
        frame0 = os.path.join(self.recent, "frame0.screen")
        out = self.go(self.OPEN + "press X\nwaitlog switcher_remove\nwaitswitcher\nsnap after\npress B\nquit\n")
        self.assertIn("switcher_remove ok=1", out)
        self.assertEqual([e["game"] for e in self.entries()], [os.path.join(self.games, "Roms", "gba", "Other.gba")])
        self.assertFalse(os.path.exists(frame0))
        self.assertTrue(os.path.exists(self.state))

    def test_a_failed_save_keeps_the_entry_and_none_changes_nothing(self):
        other = os.path.join(self.games, *GBA_STATES, "Zelda.state.auto")
        self.card(("Zelda.gba", other, ppsc(8, 8)), (self.ROM, self.state, ppsc(16, 12)))
        before = self.entries()
        out = self.go(self.PLAY + "quit\n", env={"FAKE_SWITCHER_RESULT": "none"})  # Metroid is the first game listed
        self.assertIn("switcher_save result='none' rc=0", out)
        self.assertEqual(self.entries(), before)
        out = self.go(self.PLAY + "quit\n", env={"FAKE_SWITCHER_RESULT": "failed why=nospace saving=1"})
        after = self.entries()
        self.assertEqual(after[0]["game"], self.rom)  # the old entry, moved to the front
        self.assertEqual((after[0]["state"], after[0]["frame"]), (self.state, "frame1.screen"))
        self.assertEqual(after[1]["game"], before[0]["game"])

    @linux(LINUX_PROC)
    def test_a_power_hold_without_resume_saves_with_the_longer_stop(self):
        settings_file(self.games, "resume_game=off\n")
        out = self.go("waitall\npress A\nwait\npress A\ningame down POWER\nsleep 2000\nquit\n", env={"FAKE_RA_MODE": "wait"})
        self.assertIn("game_stop_poweroff reason=hold resume=0", out)
        self.assertIn("switcher ok", self.ra_switcher())
        self.assertLess(out.index("switcher_save result='ok"), out.index("power_off reason=hold"))
        self.assertEqual(self.entries()[0]["game"], self.rom)
        # The limit as logic: g_sw_save gives the stop KILL_AFTER_RESUME_MS (20 s), as a resume state's.
        with open(os.path.join(ROOT, "src", "core", "main.c")) as fh:
            src = fh.read()
        self.assertIn("(g_resume_asked || g_sw_save ? KILL_AFTER_RESUME_MS : KILL_AFTER_MS)", src)
        # With Resume game on, the resume state alone: no switcher save at that stop.
        settings_file(self.games, "")
        os.remove(os.path.join(self.run_dir, "ra-switcher"))
        out = self.go("waitall\npress A\nwait\npress A\ningame down POWER\nsleep 2000\nquit\n", env={"FAKE_RA_MODE": "wait"})
        self.assertIn("resume ok", self.ra_args())
        self.assertNotIn("switcher ok", self.ra_switcher())
        self.assertIn("switcher_save result='resume_request'", out)


FAKE_PPWIFI = r"""#!/bin/sh
R=$PP_PPWIFI_RUN
set_f() { printf '%s' "$2" >"$R/f_$1"; }
get_f() { cat "$R/f_$1" 2>/dev/null; }
sm() {
    n=$(cat "$R/gen" 2>/dev/null || echo 0); n=$((n + 1)); echo "$n" >"$R/gen"
    { echo "gen=$n"
      for k in wifi link ssid_hex ip connected scan scan_count connect connect_ssid_hex connect_reason; do
          echo "$k=$(get_f $k)"; done; } >"$R/summary.t" && mv "$R/summary.t" "$R/summary"
}
case $1 in
    on) echo on >>"$R/calls"
        ( sleep 0.2; set_f wifi starting; sm; sleep "${FAKE_ON_S:-0.5}"; set_f wifi on; set_f link SCANNING; sm ) & ;;
    off) echo off >>"$R/calls"
        ( sleep 0.2; set_f wifi stopping; sm; sleep 0.4; set_f wifi off; set_f link DOWN; set_f ip ""
          set_f ssid_hex ""; set_f connected 0; sm ) & ;;
    scan) echo scan >>"$R/calls"
        ( set_f scan running; sm; sleep "${FAKE_SCAN_S:-0.6}"; cp "$FAKE_SCAN_FILE" "$R/scan_results"
          set_f scan done; set_f scan_count 6; sm ) & ;;
    connect_hex) echo "connect_hex $2 psk=${3:+set} len=${#3}" >>"$R/calls"
        ( set_f connect running; set_f connect_ssid_hex "$2"; set_f connect_reason ""; sm; sleep "${FAKE_CONNECT_S:-0.8}"
          if [ "$2" = "${FAKE_WRONG_HEX:-}" ] && [ "$3" != "${FAKE_RIGHT_PSK:-}" ]; then
              set_f connect failed; set_f connect_reason wrong_password; sm
          else
              set_f connect associated; set_f link COMPLETED; set_f ssid_hex "$2"; set_f connected 0; set_f ip ""; sm
              sleep 0.4; set_f ip 192.0.2.20/24; set_f connected 1; set_f connect ok; sm
              grep -qx "$2" "$R/saved" 2>/dev/null || echo "$2" >>"$R/saved"
          fi ) & ;;
    forget_hex) echo "forget_hex $2" >>"$R/calls"
        ( sleep 0.3; grep -vx "$2" "$R/saved" >"$R/saved.t"; mv "$R/saved.t" "$R/saved"
          if [ "$(get_f ssid_hex)" = "$2" ]; then set_f link DISCONNECTED; set_f ssid_hex ""; set_f connected 0; set_f ip ""; sm; fi ) & ;;
esac
exit 0
"""

# Strongest first on screen: Home (saved), Cafe Free (open), Neighbour (new, PSK), New WPA3
# (SAE only), a name with a tab and non-ASCII bytes, a long name; a hidden one is left out.
LONG_NAME = "The Quite Long Network Name 1234"  # 32 bytes, the most a name has
SCAN = "".join(f"02:00:00:00:00:0{i}\t2412\t{sig}\t{flags}\t{name}\n" for i, (sig, flags, name) in enumerate([
    (-40, "[WPA2-PSK-CCMP][ESS]", "Home"),
    (-50, "[ESS]", "Cafe Free"),
    (-60, "[WPA2-PSK-CCMP][ESS]", "Neighbour"),
    (-70, "[WPA2-SAE-CCMP][SAE-H2E][ESS]", "New WPA3"),
    (-75, "[ESS]", "Caf\\xc3\\xa9\\tnet \\\"\\xe2\\x98\\x95\\\""),
    (-85, "[WPA2-PSK-CCMP][ESS]", LONG_NAME),
    (-30, "[WPA2-PSK-CCMP][ESS]", ""),
]))


def hx(text):
    return text.encode().hex()


class QuickBase(SwitcherBase):
    START = "waitall\npress A\nwait\npress A\ningame sleep 400\n"  # the first game of the first system, its picture up
    COMBO = "ingame down F\ningame down SELECT\ningame up SELECT\ningame up F\n"
    VIEW = START + COMBO + "ingame waitswitcher\n"
    NEXT = "ingame down RIGHT\ningame up RIGHT\ningame waitswitcher\n"
    END = "waitlog menu_back\nsleep 100\nsnap end\nquit\n"

    def setUp(self):
        super().setUp()
        self.next_rom = os.path.join(self.games, "Roms", "gba", "Next.gba")
        self.next_state = os.path.join(self.games, *GBA_STATES, "Next.state.auto")

    def quick(self, script, env=None, timeout=60):
        e = {"FAKE_RA_MODE": "wait", "FAKE_RA_WAIT": "60", "PP_FAKE_GAME_SHOWN_MS": "50", "FAKE_SWITCHER_FRAME": self.frame}
        e.update(env or {})
        return self.go(script, env=e, timeout=timeout)

    def press(self, *keys):
        return "".join(f"ingame down {k}\ningame up {k}\n" for k in keys)

    def keys(self, *buttons):
        return "".join(f"ingame down {b}\n" for b in buttons) + "".join(f"ingame up {b}\n" for b in reversed(buttons))

    def ps(self, path):
        """The state of this test's own RetroArch into path (its path has the test's folder): others run beside it."""
        return f"ingame run ps -o stat=,args= -A | grep -F {os.path.basename(self.tmp)} | grep [f]ake-ra | head -n 1 > {path}\n"

    def runs(self, out):
        return re.findall(r"game_launch system=GBA .*rom=(.*?\.gba)", out)


class TestSaveFetch(QuickBase):
    """Another system's save for a game that has none here (src/features/save_fetch.h; its rules: tests/test_save_fetch.py), by
    every way into a game: copied before the game starts, and before anything of the start shows. When it can't be written the
    game doesn't start, the screen stays and says so, and the next try copies it."""
    PLAY = "waitall\npress A\nwait\npress A\nwaitlog menu_back\n"
    OPEN = "waitall\nwait\npress F\nwaitswitcher\n"
    FAILED = "Failed to copy save"

    def setUp(self):
        super().setUp()
        self.theirs = os.path.join(self.games, "Roms", "gba", "armGBA", "Metroid (USA).srm")
        self.ours = os.path.join(self.games, "Saves", "gba", "Metroid (USA).srm")
        self.data = bytes(range(256)) * 32
        touch(self.theirs, self.data)
        os.utime(self.theirs, (1600000000, 1600000000))
        self.addCleanup(self.writable)

    def writable(self, on=True):
        os.makedirs(os.path.dirname(self.ours), exist_ok=True)
        os.chmod(os.path.dirname(self.ours), 0o755 if on else 0o555)
        return os.access(os.path.dirname(self.ours), os.W_OK) == on

    def forget(self):
        self.writable()
        for path in (self.ours, self.state):
            if os.path.exists(path):
                os.remove(path)

    def assert_copied(self, out, starts=1):
        look = re.findall(r" save_look system=GBA found=1 result=copied from=core_folder size=8192 wrote=8192 ", out)
        self.assertEqual(len(look), 1, out)
        self.assertLess(out.index(" save_look "), out.rindex(" game_launch "))
        self.assertEqual(out.count(" game_launch "), starts, out)
        with open(self.ours, "rb") as fh:
            self.assertEqual(fh.read(), self.data)
        self.assertEqual(int(os.stat(self.ours).st_mtime), 1600000000)
        self.assertNotIn("host banner", out)

    def list_one(self):
        self.card((self.ROM, None, None))

    def test_from_a_list(self):
        for key in "AY":
            self.forget()
            self.assert_copied(self.go(self.PLAY.replace("press A\nwaitlog", f"press {key}\nwaitlog") + "quit\n"))
        out = self.go(self.PLAY + "quit\n")
        self.assertNotIn("save_look", out)

    def test_from_recent_games(self):
        for key in "AY":
            self.forget()
            self.list_one()
            out = self.go(self.OPEN + f"press {key}\nwaitlog menu_back\nquit\n")
            self.assert_copied(out)
            self.assertLess(out.index(" save_look "), out.index("switcher_close"))

    def test_from_recent_games_over_a_game(self):
        """The game under it started from a list, from Recent games itself, or from its state."""
        os.remove(self.theirs)
        self.theirs = os.path.join(self.games, "Roms", "gba", "Next.srm")
        self.ours = os.path.join(self.games, "Saves", "gba", "Next.srm")
        touch(self.theirs, self.data)
        for start, state in ((self.START, None), (self.OPEN + "press Y\ningame sleep 400\n", None), (self.OPEN + "press A\ningame sleep 400\n", self.state)):
            self.forget()
            self.card((self.ROM, state, None), ("Next.gba", None, None))
            out = self.quick(start + self.COMBO + "ingame waitswitcher\n" + self.NEXT + self.press("A") +
                             "ingame waitlog game_launch\ningame waitlog game_launch\n" + self.END)
            self.assertEqual(self.runs(out), [self.rom, self.next_rom], out)
            self.assertEqual(re.findall(r"save_look system=GBA found=(\d)", out), ["1"] if state else ["0", "1"], out)
            self.assertLess(out.index("found=1 result=copied"), out.index("quick_switch from="))
            with open(self.ours, "rb") as fh:
                self.assertEqual(fh.read(), self.data)

    def test_from_the_screensaver(self):
        clip = os.path.join(MEDIA, "clip-green.mp4")
        if not os.path.exists(clip):
            self.skipTest(f"{clip} missing: run tests/make_test_media.sh")
        os.makedirs(os.path.join(self.games, "Roms", "gba", "video"))
        shutil.copy(clip, os.path.join(self.games, "Roms", "gba", "video", "Metroid (USA).mp4"))
        settings_file(self.games, "screensaver_s=5\nscreen_off_s=0\n")
        out = self.go("waitall\nwait\nidle 5\nwaitlog screensaver_start\nwaitclip\npress A\nwaitlog menu_back\nquit\n",
                      env={"PP_MEDIA_HELPER": os.path.abspath(HELPER), "PP_FAKE_IDLE": "1"})
        self.assert_copied(out)

    @linux(LINUX_SYNC)
    def test_a_start_back_into_a_game_without_a_state(self):
        marker = os.path.join(self.games, "PaperPlane", "resume", "resume.txt")
        for failing in (False, True):
            self.go("waitall\npress A\nwait\npress A\ningame down POWER\nsleep 2000\nquit\n", env={"FAKE_RA_MODE": "wait"})
            self.forget()
            with open(marker) as fh:
                text = re.sub(r"(?m)^state=.*$", "state=none", fh.read())
            touch(marker, text.encode())
            if failing and not self.writable(False):
                self.skipTest("no permissions here")
            out = self.go("waitall\nwait\nsnap menu\nquit\n")
            self.assertIn("resume_launch system=GBA state=0", out)
            if not failing:
                self.assert_copied(out)
                continue
            self.assertNotIn(" game_launch ", out)
            self.assertIn("host banner " + self.FAILED + "\n", out)
            self.assertIn("systems_ready", out)

    def test_a_start_from_a_state_never_looks(self):
        self.list_one()
        touch(self.state, b"a state")
        for script in (self.PLAY, self.OPEN + "press Y\nwaitlog menu_back\n"):
            self.card((self.ROM, self.state, None))
            out = self.go(script + "quit\n")
            self.assertNotIn("save_look", out)
            self.assertIn(" game_launch ", out)
            self.assertFalse(os.path.exists(self.ours))

    def test_a_copy_that_fails_keeps_the_screen(self):
        """From a list, from Recent games and over a paused game; then the same key starts the game."""
        if not self.writable(False):
            self.skipTest("no permissions here")
        ok = f"run chmod 755 '{os.path.dirname(self.ours)}'\n"
        lists = "waitall\npress A\nwait\nsnap before\npress A\nwaitlog save_look\nsnap failed\npress F\nwaitswitcher\npress F\nsnap after\n"
        out = self.go(lists + ok + "press A\nwaitlog menu_back\nquit\n")
        first, rest = out.split("host banner " + self.FAILED + "\n")
        self.assertIn("result=failed", first)
        self.assertNotIn(" game_launch ", first)
        self.assertRegex(rest, r"result=copied[^\n]*\n(.*\n)*.* game_launch ")
        self.assertEqual(self.fb("before"), self.fb("after"))
        self.assertNotEqual(self.fb("before"), self.fb("failed"))
        self.forget()
        self.list_one()
        self.writable(False)
        out = self.go(self.OPEN + "snap before\npress A\nwaitlog save_look\nsnap failed\npress A\nwaitcount 2 save_look\n" + ok +
                      "press A\nwaitlog menu_back\nquit\n")
        self.assertEqual(out.count("host banner " + self.FAILED + "\n"), 2)
        self.assertEqual(out.count("switcher_close"), 1)
        self.assertEqual(out.count(" game_launch "), 1)
        self.assertLess(out.rindex("host banner"), out.index("switcher_close"))

    def test_a_copy_that_fails_over_a_paused_game(self):
        self.card((self.ROM, None, None), ("Next.gba", None, None))
        touch(os.path.join(self.games, "Roms", "gba", "Next.srm"), self.data)
        touch(self.ours, b"a save of its own")
        if not self.writable(False):
            self.skipTest("no permissions here")
        out = self.quick(self.VIEW + self.NEXT + "ingame snap next\n" + self.press("A") + "ingame waitlog save_look\ningame sleep 100\ningame snap failed\n" +
                         self.press("LEFT") + "ingame waitswitcher\n" + self.press("B") + "ingame waitlog quick_close\n" + self.END)
        self.assertIn("host banner " + self.FAILED + "\n", out)
        self.assertEqual(self.runs(out), [self.rom], out)
        self.assertRegex(out, r"quick_close ok=1 how=back ")
        self.assertNotIn("quick_switch", out)
        self.assertNotEqual(self.fb("next"), self.fb("failed"))

    def test_a_full_card(self):
        out = self.go(self.PLAY.replace("menu_back", "save_look") + "wait\nquit\n", env={"PP_FETCH_FULL": "1"})
        self.assertIn("host banner Failed to copy save (Not enough space)\n", out)
        self.assertNotIn(" game_launch ", out)
        self.assertFalse(os.path.exists(self.ours))


class TestQuickSwitch(QuickBase):
    """Recent games in a game (Menu+Select, main.c quick_*): the paused game (SIGSTOP) under the menu's picture. The
    stand-in display (display_fake.c) makes the game's frame: a ramp of colours, 640x480 on black."""

    def test_back_into_the_same_game(self):
        """Menu+Select pauses the game and opens Recent games on it; B, Menu alone, Menu+Select again and A on it go back:
        one RetroArch all along, no save, the first frame and the last the game's own."""
        self.zoom_card()
        for how in (self.press("B"), self.press("F"), self.COMBO, self.press("A")):
            out = self.quick(self.VIEW + "ingame snap view\n" + how + "ingame waitlog quick_close\n" + self.END)
            self.assertEqual(out.count("game_launch "), 1, out)
            self.assertRegex(out, r"quick_open ok=1 .*frame=640x480")
            self.assertIn("switcher_read games=2", out)
            self.assertRegex(out, r"quick_close ok=1 how=back ")
            self.assertNotIn("quick_switch", out)
            self.assertEqual(len(re.findall(r"switcher_save ", out)), 1, out)  # its own end
            self.assertEqual(self.fb("quick-open"), self.fb("quick-back"))
            for name in ("quick-open", "view", "quick-back"):
                self.keep(name, "quick-" + name.replace("quick-", ""))
            self.assertNotEqual(self.fb("view"), self.fb("quick-open"))
            self.assertLess(out.index("input_grab on=1"), out.index("input_grab on=0"))

    def test_the_game_is_paused_while_it_is_open(self):
        self.zoom_card()
        state = os.path.join(self.tmp, "proc-state")
        out = self.quick(self.VIEW + self.ps(state + ".open") + self.press("B") + "ingame waitlog quick_close\n" +
                         self.ps(state + ".back") + self.END)
        with open(state + ".open") as fh:
            self.assertTrue(fh.read().startswith("T"), out)
        with open(state + ".back") as fh:
            self.assertRegex(fh.read(), "^[SR]")

    def test_another_game(self):
        """A on another game: this one saves and quits, then that one starts from its state; no menu in between. The game
        left is second in the list after it, with its own state."""
        self.zoom_card()
        out = self.quick(self.VIEW + self.NEXT + "ingame snap next\n" + self.press("A") +
                         "ingame waitlog game_launch\ningame waitlog game_launch\n" + self.END)
        self.assertRegex(out, r"quick_switch from=GBA to=GBA resume=1")
        runs = self.runs(out)
        self.assertEqual(runs, [self.rom, self.next_rom], out)
        self.assertEqual(self.ra_env()["PP_RESUME_LOAD"], self.next_state)
        self.assertEqual(out.count("menu_back "), 2, out)
        self.assertEqual(self.ra_switcher().count("switcher ok"), 1, self.ra_switcher())  # the second one ends by itself (5)
        self.assertEqual([e["game"] for e in self.entries()][:2], [self.rom, self.next_rom])
        self.assertTrue(os.path.exists(self.state))
        self.assertNotIn("Failed to save", out)
        self.assertEqual(self.fb("restored")[60 * 720 * 4:], self.fb("end")[60 * 720 * 4:])

    def test_another_game_with_a_newer_in_game_save(self):
        """The next game's in-game save changed since its exit (save_note.h): it starts from its start, with the fade and
        not the zoom into its last frame."""
        self.zoom_card()
        save = os.path.join(self.games, "Saves", "gba", "Next.srm")
        touch(save, b"a newer save")
        os.utime(save, (time.time() + 3600,) * 2)
        out = self.quick(self.VIEW + self.NEXT + self.press("A") + "ingame waitlog game_launch\ningame waitlog game_launch\n" +
                         self.END)
        self.assertIn("exit_state_skipped system=GBA why=save_newer", out)
        self.assertRegex(out, r"quick_switch from=GBA to=GBA resume=0")
        self.assertEqual(self.runs(out), [self.rom, self.next_rom], out)
        self.assertNotIn("PP_RESUME_LOAD", self.ra_env())
        self.assertEqual(self.ra_env()["PP_FRESH_START"], "1")
        self.assertTrue(os.path.exists(self.next_state))

    def test_twice_in_a_game(self):
        """Opened again in the same game: the joypads are the menu's alone each time, and the game's after it."""
        self.zoom_card()
        again = self.press("B") + "ingame waitlog quick_close\ningame sleep 100\n"
        out = self.quick(self.VIEW + again + self.COMBO + "ingame waitswitcher\n" + again + self.END, env={"FAKE_RA_WAIT": "150"})
        self.assertEqual(re.findall(r"input_grab on=(\d)", out), ["1", "0"] * 2, out)
        self.assertEqual(out.count("quick_close ok=1 how=back"), 2)

    @linux(LINUX_SYNC)
    def test_in_the_game_a_start_goes_back_into(self):
        """A start straight back into a game (Resume game): Menu+Select there before the menu has had its own start; back
        into the game, and on to another one; the menu's own start after them."""
        settings_file(self.games, "text_size=large\n")
        self.zoom_card()
        hold = "waitall\npress A\nwait\npress A\ningame down POWER\nsleep 2000\nquit\n"
        view = "ingame sleep 400\n" + self.COMBO + "ingame waitswitcher\ningame snap view\n"
        self.go(hold, env={"FAKE_RA_MODE": "wait"})
        out = self.quick(view + self.press("B") + "ingame waitlog quick_close\nwaitall\nwait\n" + self.END.replace("waitlog menu_back\n", ""))
        self.assertIn("resume_found", out)
        self.assertIn("quick_close ok=1 how=back", out)
        self.keep("view", "quick-resumed")
        first = self.fb("view")
        self.zoom_card()
        self.go(hold, env={"FAKE_RA_MODE": "wait"})
        out = self.quick(view + self.NEXT + self.press("A") +
                         "ingame waitlog quick_switch\nwaitlog menu_back\nwaitall\nwait\nsnap end\nquit\n")
        self.assertEqual(self.runs(out), [self.rom, self.next_rom], out)
        self.go("waitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n")
        out = self.quick(self.VIEW + "ingame snap view\n" + self.press("B") + "ingame waitlog quick_close\n" + self.END)
        self.assertEqual(self.fb("view")[:60 * 720 * 4], first[:60 * 720 * 4])  # the same text size

    def test_on_and_on(self):
        """From game to game and back, four times: each from the state the last visit left."""
        self.zoom_card()
        hop = "ingame sleep 400\n" + self.COMBO + "ingame waitswitcher\n" + self.NEXT + self.press("A") + "ingame waitlog quick_switch\n"
        out = self.quick("waitall\npress A\nwait\npress A\n" + hop * 4 + self.END, env={"FAKE_RA_WAIT": "150"})
        runs = self.runs(out)
        self.assertEqual(runs, [self.rom, self.next_rom] * 2 + [self.rom], out)
        self.assertEqual(self.ra_switcher().count("switcher ok"), 4)

    def test_y_restarts(self):
        """Y on the paused game: saved, then started again from its start; Y on another: that one from its start."""
        self.zoom_card()
        out = self.quick(self.VIEW + self.press("Y") + "ingame waitlog quick_switch\n" + self.END)
        self.assertRegex(out, r"quick_switch from=GBA to=GBA resume=0")
        self.assertEqual(self.runs(out), [self.rom] * 2, out)
        self.assertNotIn("PP_RESUME_LOAD", self.ra_env())

    def test_x_leaves_the_paused_game(self):
        self.zoom_card()
        self.quick(self.VIEW + self.press("X", "B") + "ingame waitlog quick_close\n" + self.END)
        self.assertEqual(self.entries()[0]["game"], self.rom)

    def test_a_game_that_cannot_save_asks_first(self):
        """The paused game's core cannot save a state, as its last exit found: leaving asks; B stays, A goes. A game with
        no state for another reason (its last exit in Hardcore Mode) does not ask."""
        env = {"FAKE_SWITCHER_RESULT": "unsupported"}
        self.zoom_card()
        self.go("waitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n", env=env)
        self.assertEqual(self.entries()[0]["states"], "no")
        out = self.quick(self.VIEW + self.NEXT + "ingame snap row\n" + self.press("A") +
                         "ingame sleep 100\ningame snap ask\n" + self.press("B") + "ingame sleep 100\ningame snap no\n" +
                         self.press("B") + "ingame waitlog quick_close\n" + self.END, env=env)
        self.assertNotIn("quick_switch", out)
        self.assertNotEqual(self.fb("ask"), self.fb("row"))
        self.keep("ask", "quick-ask")
        self.assertEqual(self.fb("no"), self.fb("row"))
        out = self.quick(self.VIEW + self.NEXT + self.press("A", "A") +
                         "ingame waitlog quick_switch\n" + self.END, env=env)
        self.assertEqual(out.count("game_launch "), 2, out)
        self.card((self.ROM, None, ppsc(16, 12)), ("Next.gba", self.next_state, ppsc(16, 12)))
        out = self.quick(self.VIEW + self.NEXT + self.press("A") +
                         "ingame waitlog quick_switch\n" + self.END)
        self.assertEqual(out.count("game_launch "), 2, out)
        self.assertNotIn("states", self.entries()[0])

    def test_a_game_that_ends_under_the_question(self):
        """The paused game ends while the view asks about leaving it: the menu as after one that ended with no question."""
        env = {"FAKE_SWITCHER_RESULT": "unsupported"}
        self.zoom_card()
        self.go("waitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n", env=env)
        kill = f"ingame run pkill -KILL -f {os.path.basename(self.tmp)}.*[f]ake-ra\n"
        end = "waitlog menu_back\npress DOWN\npress UP\nsleep 100\nsnap end\nquit\n"  # a key clears the error's banner
        frames = []
        for ask in ("", self.press("A") + "ingame sleep 100\n"):
            out = self.quick(self.VIEW + self.NEXT + ask + kill + end, env=env)
            self.assertIn("how=game_ended", out)
            frames.append(self.fb("end")[60 * 720 * 4:])
        self.assertEqual(frames[0], frames[1])

    def test_a_save_that_fails_stays_in_the_menu(self):
        """The game left could not be saved: the other does not start; the menu says so."""
        self.zoom_card()
        out = self.quick(self.VIEW + self.NEXT + self.press("A") + self.END,
                         env={"FAKE_SWITCHER_RESULT": "failed why=write"})
        self.assertIn("quick_switch dropped=not_saved", out)
        self.assertEqual(out.count("game_launch "), 1, out)
        self.assertEqual(out.count("menu_back "), 1, out)

    def test_not_opened(self):
        """Not with Recent games off, no overlay plane, or a plane that is refused: the game goes on."""
        self.zoom_card()
        out = self.quick(self.START + self.COMBO + self.END, env={"PP_FAKE_COVER_FAIL": "take"})
        self.assertRegex(out, r"quick_open ok=0 why=take ")
        self.assertNotIn("switcher_open", out)
        self.assertEqual(out.count("game_launch "), 1)
        out = self.quick(self.START + self.COMBO + self.END, env={"PP_FAKE_COVER_FAIL": "cover"})
        self.assertRegex(out, r"quick_open ok=0 why=cover ")
        self.assertRegex(out, r"game_exit .*rc=5")  # it ran on to its own end
        out = self.quick(self.START + self.COMBO + self.END, env={"PP_FAKE_GAME_SHOWN_MS": "60000"})
        self.assertRegex(out, r"quick_open ok=0 why=starting")
        settings_file(self.games, "game_switcher=off\n")
        out = self.quick(self.START + self.COMBO + self.END)
        self.assertNotIn("quick_open", out)

    def test_a_hotkey_on_select_keeps_the_keys(self):
        """The hotkeys as saved: with one on Select, Menu+Select is that hotkey's. Without: Menu is the hotkey button, and
        the launch has RetroArch keep the game's buttons from it at once."""
        env = {"PP_RETROARCH_CFG": os.path.join(CFG_DIR, "retroarch.cfg")}
        runtime = os.path.join(self.run_dir, "retroarch-runtime.cfg")
        self.zoom_card()
        out = self.quick(self.VIEW + self.press("B") + "ingame waitlog quick_close\n" + self.END, env=env)
        self.assertIn("quick_open ok=1", out)
        self.assertEqual(read_cfg(runtime)["input_hotkey_block_delay"], "0")
        touch(os.path.join(self.games, "PaperPlane", "retroarch.cfg"), b'input_save_state_btn = "12"\n')  # Select
        out = self.quick(self.START + self.COMBO + self.END, env=env)
        self.assertNotIn("quick_open", out)
        self.assertNotIn("input_hotkey_block_delay", read_cfg(runtime))

    def test_switch_game_on_other_buttons(self):
        """Settings > Hotkeys' Switch game and hotkey button as saved: those two open it, and close it again; the old ones
        do nothing. Cleared: nothing opens it."""
        env = {"PP_RETROARCH_CFG": os.path.join(CFG_DIR, "retroarch.cfg")}
        saved = os.path.join(self.games, "PaperPlane", "retroarch.cfg")
        runtime = os.path.join(self.run_dir, "retroarch-runtime.cfg")
        self.zoom_card()
        for text, old, new, delay in (
                ('input_switch_game_btn = "8"\n', ("F", "SELECT"), ("F", "UP"), True),
                ('input_enable_hotkey_btn = "12"\ninput_switch_game_btn = "9"\n', ("F", "DOWN"), ("SELECT", "DOWN"), False),
                ('input_enable_hotkey_btn = "12"\ninput_switch_game_btn = "16"\n', ("F", "SELECT"), ("SELECT", "F"), False)):
            touch(saved, text.encode())
            out = self.quick(self.START + (self.keys(*old) + "ingame sleep 200\n" if new != old[::-1] else "") + "ingame snap game\n" +
                             self.keys(*new) + "ingame waitswitcher\n" + self.keys(*new) + "ingame waitlog quick_close\n" +
                             self.END, env=env)
            self.assertEqual(out.count("quick_open "), 1, out)
            self.assertRegex(out, r"quick_close ok=1 how=back ")
            self.assertNotIn("quick_switch", out)
            self.assertEqual("input_hotkey_block_delay" in read_cfg(runtime), delay)
        touch(saved, b'input_switch_game_btn = "nul"\n')
        out = self.quick(self.START + self.COMBO + self.END, env=env)
        self.assertNotIn("quick_open", out)

    def test_quit_game_on_the_view(self):
        """Quit game's hotkey on the view, on any game of it and over its question: the paused game saves and quits, and
        the menu shows as after a game; the view is not on it. On another button: that one, and Start does nothing."""
        self.zoom_card()
        end = "waitlog menu_back\nsleep 300\nsnap end\npress DOWN\npress UP\nsleep 100\nsnap after\nquit\n"
        for on_the_way in ("", self.NEXT):
            out = self.quick(self.VIEW + on_the_way + self.keys("F", "START") + end)
            self.assertIn("quick_quit system=GBA", out)
            self.assertEqual(out.count("game_launch "), 1, out)
            self.assertNotIn("quick_close", out)
            self.assertEqual(self.entries()[0]["game"], self.rom)
            self.assertEqual(self.ra_switcher().count("switcher ok"), 1, self.ra_switcher())
            self.assertEqual(self.fb("end")[60 * 720 * 4:], self.fb("after")[60 * 720 * 4:])  # the list, not the view
            os.remove(os.path.join(self.run_dir, "ra-switcher"))
        env = {"PP_RETROARCH_CFG": os.path.join(CFG_DIR, "retroarch.cfg")}
        touch(os.path.join(self.games, "PaperPlane", "retroarch.cfg"), b'input_exit_emulator_btn = "8"\n')  # Up
        out = self.quick(self.VIEW + self.keys("F", "START") + self.press("B") + "ingame waitlog quick_close\n" + self.END, env=env)
        self.assertNotIn("quick_quit", out)
        out = self.quick(self.VIEW + self.keys("F", "UP") + end, env=env)
        self.assertIn("quick_quit system=GBA", out)
        self.assertEqual(out.count("game_launch "), 1, out)

    def test_other_keys_open_nothing(self):
        self.zoom_card()
        out = self.quick(self.START + self.press("SELECT", "F", "START") + "ingame down F\n" + self.press("A") + "ingame up F\n" + self.END)
        self.assertNotIn("quick_open", out)
        self.assertNotIn("switcher_open", out)

    def test_power_held_and_the_end_of_paperplane(self):
        """Power held on the view: the game seen again at once, saved, as from the game; and the stand-in's own end."""
        self.zoom_card()
        out = self.quick(self.VIEW + "ingame down POWER\nsleep 2000\nquit\n", env={"FAKE_RA_WAIT": "400"})
        self.assertRegex(out, r"quick_close ok=1 how=\w+")
        with open(os.path.join(self.run_dir, "ra-args")) as fh:
            self.assertIn("got-term", fh.read())

    def test_a_sleep_over_it(self):
        """A Power tap on the view sleeps and wakes back on it, the game paused all along; then back into the game."""
        self.zoom_card()
        state = os.path.join(self.tmp, "proc-state")
        out = self.quick(self.VIEW + "ingame snap view\n" + self.press("POWER") + "ingame waitlog game_wake\ningame sleep 900\n" +
                         self.ps(state) + "ingame snap woke\n" +
                         self.press("B") + "ingame waitlog quick_close\n" + self.END,
                         env={"PP_FAKE_SLEEP": "1", "FAKE_RA_WAIT": "150"})
        self.assertIn("game_wake slept=1", out)
        with open(state) as fh:
            self.assertTrue(fh.read().startswith("T"), out)
        self.assertEqual(self.fb("woke")[60 * 720 * 4:], self.fb("view")[60 * 720 * 4:])
        self.assertRegex(out, r"quick_close ok=1 how=back ")
        self.assertRegex(out, r"game_exit rc=5")

    def test_the_volume_shows_on_it(self):
        """A volume key on the view: the menu's own bar, gone after a while; the view stays."""
        self.zoom_card()
        out = self.quick(self.VIEW + "ingame snap view\n" + self.press("VOLUP") + "ingame sleep 50\ningame snap bar\n"
                         "ingame sleep 3000\ningame snap gone\n" + self.press("B") + "ingame waitlog quick_close\n" + self.END,
                         env={"FAKE_RA_WAIT": "150"})
        self.assertIn("quick_close ok=1 how=back", out)
        self.assertNotEqual(self.fb("bar"), self.fb("view"))
        self.assertEqual(self.fb("gone")[60 * 720 * 4:], self.fb("view")[60 * 720 * 4:])

    def test_the_game_dies_under_it(self):
        self.zoom_card()
        kill = f"ingame run pkill -KILL -f {os.path.basename(self.tmp)}.*[f]ake-ra\n"
        out = self.quick(self.VIEW + kill + self.END)
        self.assertIn("quick_close ok=1 how=game_ended", out)
        self.assertNotIn("display_check path=kms retry", out)  # DRM master was free: no fall-back to fb0
        self.assertEqual(out.count("menu_back "), 1)


class WifiCase(Base):
    """A stand-in ppwifi and helpers for the Wi-Fi tests; no tests of its own."""

    def setUp(self):
        super().setUp()
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        self.wrun = os.path.join(self.tmp, "ppwifi-run")
        self.wlib = os.path.join(self.tmp, "a10lib")
        os.makedirs(self.wrun)
        os.makedirs(self.wlib)
        self.conf = os.path.join(self.tmp, "device.conf")
        with open(self.conf, "w") as fh:
            fh.write("PPWIFI_IFACE=wlan0\n")
        exec_cache.install(os.path.join(self.wlib, "ppwifi"), FAKE_PPWIFI)
        self.scan_file = os.path.join(self.tmp, "scan.txt")
        with open(self.scan_file, "w") as fh:
            fh.write(SCAN)
        self.env = {"PP_PPWIFI_CONF": self.conf, "PP_PPWIFI_RUN": self.wrun, "PAPERPLANE_LIB": self.wlib,
                    "FAKE_SCAN_FILE": self.scan_file}

    def state(self, **fields):
        """Writes the stand-in's fields and the summary, as ppwifi would have left them."""
        base = {"wifi": "off", "link": "DOWN", "ssid_hex": "", "ip": "", "connected": "0", "scan": "idle",
                "scan_count": "0", "connect": "idle", "connect_ssid_hex": "", "connect_reason": ""}
        base.update(fields)
        for k, v in base.items():
            with open(os.path.join(self.wrun, f"f_{k}"), "w") as fh:
                fh.write(v)
        with open(os.path.join(self.wrun, "summary"), "w") as fh:
            fh.write("gen=1\n" + "".join(f"{k}={v}\n" for k, v in base.items()))

    def state_cmd(self, **fields):
        """The script's "run" line that makes the state as state() writes it, at that point of the script."""
        real, self.wrun = self.wrun, os.path.join(self.tmp, "wifi-next")
        os.makedirs(self.wrun, exist_ok=True)
        try:
            self.state(**fields)
        finally:
            stage, self.wrun = self.wrun, real
        q = shlex.quote
        script = os.path.join(self.tmp, "wifi-next.sh")  # a script line holds at most 255 characters
        with open(script, "w") as fh:
            fh.write(f"cp {q(stage)}/f_* {q(real)}/ && cp {q(stage)}/summary {q(real)}/summary.new && "
                     f"mv {q(real)}/summary.new {q(real)}/summary\n")
        return f"run sh {q(script)}\n"

    def calls(self):
        p = os.path.join(self.wrun, "calls")
        if not os.path.exists(p):
            return []
        with open(p) as fh:
            return fh.read().splitlines()

    def go(self, script, env=None, timeout=60):
        e = dict(self.env)
        e.update(env or {})
        return self.menu.go(script, env=e, timeout=timeout)

    def px(self, name, x, y):
        p = self.pixels(name)
        i = (y * 720 + x) * 4
        return tuple(p[i:i + 3])



class TestWifi(WifiCase):
    """PaperPlane's Wi-Fi in the menu (src/features/wifi.h, src/features/wifi_screen.h, src/features/keyboard.h): the status
    bar's icon, the Settings row, the Wi-Fi screen and the keyboard, with a stand-in ppwifi."""

    # The icon's dot (wifi_screen.c g_fan, rows 11-13, columns 7-9) at its place by the battery:
    # 720 - 16 - "87%" - 6 - 29 - 14 - 12, then column 8, row 12.
    ICON_DOT = (720 - 16 - 36 - 49 - 12 + 8, 17 + 12)

    def test_status_bar_icon_off_on_connected_and_no_wifi(self):
        settings_file(self.games, "clock=24\n")
        shots = {}
        for name, fields in (("off", {"wifi": "off"}), ("on", {"wifi": "on", "link": "SCANNING"}),
                             ("connected", {"wifi": "on", "link": "COMPLETED", "ssid_hex": hx("Home"),
                                            "ip": "192.0.2.20/24", "connected": "1"}),
                             ("starting", {"wifi": "starting"})):
            self.state(**fields)
            r = self.go("wait\nwaitbattery\nsnap s\nquit\n")  # the status thread's first readings: battery and Wi-Fi
            self.assertEqual(r.returncode, 0, r.stderr)
            shots[name] = self.pixels("s")
            self.keep("s", f"wifi-01-statusbar-{name}")
            if name != "off":  # off: the clock is drawn there, as on an image without Wi-Fi (below)
                dot = self.px("s", *self.ICON_DOT)
                want = {"on": bgr(0x4A5563), "starting": bgr(0x4A5563), "connected": bgr(0xC8CDD3)}[name]
                self.assertEqual(dot, want, name)
        # No Wi-Fi in the image: the same pixels as Wi-Fi off, and no file of it is read.
        os.remove(self.conf)
        self.state(wifi="on", connected="1", link="COMPLETED", ip="192.0.2.20/24")
        r = self.go("wait\nwaitbattery\nsnap s\npress START\nsnap set\npress A\nwaitlog host volume level=15\nquit\n")
        self.assertEqual(self.pixels("s"), shots["off"])
        self.assertNotIn("wifi_", r.stdout)
        self.assertIn("host volume level=15", r.stdout, "General's first row, Volume")
        # Only the title bar differs between off and on.
        off, on = shots["off"], shots["on"]
        rows = [y for y in range(540) if off[y * 2880:(y + 1) * 2880] != on[y * 2880:(y + 1) * 2880]]
        self.assertTrue(rows and min(rows) >= 0 and max(rows) < 48, rows)

    def test_icon_follows_the_summary_on_the_status_timer(self):
        settings_file(self.games, "clock=off\n")
        self.state(wifi="off")
        later = self.state_cmd(wifi="on", link="COMPLETED", ssid_hex=hx("Home"), ip="192.0.2.20/24", connected="1")
        r = self.go("wait\nwaitbattery\nsnap before\n" + later + "waitlog wifi_shown_host wifi=2 connected=1\n"
                    "snap after\nquit\n", env={"pp_testlog": "1"}, timeout=40)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertNotIn("host wifi_fast_read", r.stdout, "off: only the status timer reads it")
        self.assertEqual(self.px("before", *self.ICON_DOT), BAR)
        self.assertEqual(self.px("after", *self.ICON_DOT), bgr(0xC8CDD3))
        self.assertEqual(self.calls(), [], "reading the state starts nothing")

    def test_the_screen_gives_up_after_10_s(self):
        """What was asked shows for 10 s at most when ppwifi's files never catch up (wifi_screen.c PEND_MS); the
        layout tour's give-up scenes use a shorter limit (PP_WIFI_PEND_MS, host builds only)."""
        self.state(wifi="off")
        # Takes the call and changes no file.
        exec_cache.install(os.path.join(self.wlib, "ppwifi"), '#!/bin/sh\necho "$1" >>"$PP_PPWIFI_RUN/calls"\n')
        r = self.go("wait\npress START\npress R1\npress R1\npress A\nwaitlog wifi_screen open\npress A\nwaitlog wifi_screen_host gave_up\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        m = re.search(r"wifi_screen_host gave_up pend=1 after_ms=(\d+)", r.stdout)
        self.assertTrue(m, r.stdout)
        self.assertGreater(int(m.group(1)), 10000)
        self.assertLess(int(m.group(1)), 60000)  # hang guard: given up, not shown on and on
        self.assertEqual(self.calls(), ["on"])

    def test_settings_row(self):
        self.state(wifi="on", link="COMPLETED", ssid_hex=hx("Café ☕"), ip="192.0.2.20/24", connected="1")
        r = self.go("wait\npress START\npress R1\npress R1\nsnap set\npress L1\npress L1\nsnap vol\npress A\n"
                    "waitlog host volume level=15\npress R1\npress R1\npress A\nwaitlog wifi_screen open\nwaitlog networks=0 scan=1\nsnap screen\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.keep("set", "wifi-02-settings-row-connected")
        self.assertIn("host volume level=15", r.stdout, "Volume is General's first row")
        self.assertIn("wifi_screen open", r.stdout)
        self.keep("screen", "wifi-04-screen-opened-connected")
        self.state(wifi="off")
        self.go("wait\npress START\nsnap set\nquit\n")
        self.keep("set", "wifi-03-settings-row-off")

    @linux(LINUX_SPAWN)
    def test_wifi_screen_on_scan_connect_wrong_password_forget(self):
        settings_file(self.games, "clock=off\n")
        self.state(wifi="off")
        wrong = hx("Neighbour")
        script = (
            "wait\npress START\npress R1\npress R1\npress A\nwaitlog wifi_screen open\nsnap off\n"
            "press A\nsnap turning-on\n"         # Turning on... at once
            "waitlog scan=1 connect=0\nsnap scanning\n"       # on: a scan by itself
            # The screen's own state (host log wifi_screen_host): the list in, then connected, not a fixed wait.
            "waitlog scan=2 connect=0\nsnap list\n"
            "press DOWN\npress DOWN\npress A\nsnap connecting\n"   # Cafe Free: open, at once
            "waitlog connect=3 connected=1\nsnap connected\n"
            "press DOWN\npress A\nsnap kb\n"    # Neighbour: new and secured: the keyboard
            "press X\nsnap kb-shift\npress X\n"
            "press DOWN\npress DOWN\npress DOWN\npress RIGHT\npress A\nsnap kb-symbols\npress A\n"
            "press UP\npress UP\npress UP\n" + "press A\n" * 8 +
            "press L1\npress L1\npress L1\nsnap kb-cursor\npress Y\nsnap kb-cursor-hidden\npress Y\n"
            "press R1\npress R1\npress R1\n"
            "press Y\nsnap kb-hidden\npress Y\n"
            "press START\nsnap wrong-connecting\nwaitlog connect=4\nsnap wrong\n"
            "press A\nsnap kb-again\npress SELECT\n"       # wrong password: A asks again
            "press UP\npress Y\nsnap forget\npress A\nwaitlog connect=4 connected=0\nsnap forgotten\n"  # Cafe Free gone, unsaved
            "press DOWN\npress DOWN\npress A\nsnap wpa3\n"
            "press DOWN\nsnap odd-name\npress DOWN\nsnap long-name\n"
            "press B\nsnap settings\npress B\nwaitlog wifi_screen close\nquit\n")
        r = self.go(script, env={"FAKE_WRONG_HEX": wrong, "FAKE_SCAN_S": "1.5"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        for snap, png in (("off", "wifi-10-screen-off"), ("turning-on", "wifi-11-turning-on"), ("scanning", "wifi-12-scanning"),
                          ("list", "wifi-13-list"), ("connecting", "wifi-14-connecting"),
                          ("connected", "wifi-15-connected"), ("kb", "wifi-20-keyboard"), ("kb-shift", "wifi-21-keyboard-shift"),
                          ("kb-symbols", "wifi-22-keyboard-symbols"), ("kb-hidden", "wifi-23-keyboard-password-hidden"),
                          ("kb-cursor", "wifi-24-keyboard-cursor"), ("kb-cursor-hidden", "wifi-25-keyboard-cursor-hidden"),
                          ("wrong", "wifi-16-wrong-password"), ("forget", "wifi-17-forget-dialog"),
                          ("wpa3", "wifi-18-wpa3-not-supported"), ("odd-name", "wifi-19-odd-name-selected"),
                          ("long-name", "wifi-19-long-name-selected")):
            self.keep(snap, png)
        calls = self.calls()
        self.assertEqual(calls[:2], ["on", "scan"], calls)
        self.assertIn(f"connect_hex {hx('Cafe Free')} psk= len=0", calls)
        self.assertIn(f"connect_hex {wrong} psk=set len=8", calls)
        self.assertIn(f"forget_hex {hx('Cafe Free')}", calls)
        self.assertFalse(any(hx("New WPA3") in c for c in calls), "WPA3 only: never tried")
        self.assertFalse(any(c.startswith("connect_hex " + hx("Home")) for c in calls))
        # Logged without the password (typed "qqqqqqqq", or capitals) and without the network's name, in any form.
        self.assertIn("wifi_cmd word=connect_hex ssid=set psk=set", out)
        self.assertIn("wifi_cmd word=forget_hex ssid=set", out)
        self.assertNotIn("qqqqqqqq", out.lower())
        for name in ("Cafe Free", "Home", "Neighbour"):
            self.assertNotIn(hx(name), out.lower())
        self.assertNotIn("Cafe Free", out)
        # What each step showed.
        for a, b in (("off", "turning-on"), ("turning-on", "scanning"), ("scanning", "list"), ("list", "connecting"),
                     ("connecting", "connected"), ("kb", "kb-shift"), ("kb", "kb-symbols"), ("wrong-connecting", "wrong"),
                     ("forget", "forgotten"), ("connected", "wpa3"), ("kb-cursor", "kb-cursor-hidden"),
                     ("kb-cursor-hidden", "kb-hidden")):
            self.assertNotEqual(self.pixels(a), self.pixels(b), f"{a} -> {b}")
        self.assertEqual(self.pixels("kb"), self.pixels("kb-again"), "the same empty keyboard again")
        # The connected network's name and address in green, the forget dialog's panel.
        self.assertEqual(self.px("connected", 16 + 2, 90 + 12) in (bgr(0x4CC36A), BAR, (0x19, 0x14, 0x10)), True)
        self.assertEqual(self.px("forget", 110, 213), BAR)  # the dialog at y 203
        self.assertIn("wifi_screen close", out)

    def test_wifi_screen_when_stuck(self):
        # PaperPlane's state=stuck: a process would not end, so nothing loads again this boot.
        # Settings says "Restart needed"; the screen says "Wi-Fi error. Restart to use
        # Wi-Fi", and A changes nothing.
        settings_file(self.games, "clock=off\n")
        self.state(wifi="stuck")
        script = ("wait\nwaitbattery\npress START\npress R1\npress R1\nsnap settings\npress A\nwaitlog wifi_screen open\nsnap stuck\n"
                  "press A\nsleep 300\nsnap stuck-a\npress B\nwaitlog wifi_screen close\nquit\n")
        r = self.go(script)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.keep("settings", "wifi-26-settings-stuck")
        self.keep("stuck", "wifi-27-screen-stuck")
        calls = self.calls()
        self.assertNotIn("on", calls)
        self.assertNotIn("off", calls)
        self.assertEqual(self.pixels("stuck"), self.pixels("stuck-a"), "A: the same message")
        self.assertNotEqual(self.pixels("settings"), self.pixels("stuck"))

    @linux(LINUX_SPAWN)
    def test_key_presses_never_wait_for_ppwifi(self):
        # A slow ppwifi (its jobs take seconds) changes nothing for the keys.
        self.state(wifi="off")
        script = "wait\npress START\npress R1\npress R1\npress A\n" + "press A\npress DOWN\npress UP\n" * 6 + "sleep 300\nquit\n"
        r = self.go(script, env={"FAKE_ON_S": "5"})
        self.assertEqual(r.returncode, 0, r.stderr)
        m = re.findall(r"key_to_screen max_ms=(\d+) keys=(\d+) at=menu_exit excluded=(\d+)", r.stdout)
        self.assertTrue(m, r.stdout)
        self.assertLess(int(m[-1][0]), 5000, m)  # bound: never ppwifi's 5 s job

    def test_sleep_with_the_screen_open_and_key_to_screen(self):
        self.state(wifi="on", link="COMPLETED", ssid_hex=hx("Home"), ip="192.0.2.20/24", connected="1",
                   scan="done", scan_count="6")
        shutil.copy(self.scan_file, os.path.join(self.wrun, "scan_results"))
        with open(os.path.join(self.wrun, "saved"), "w") as fh:
            fh.write(hx("Home") + "\n")
        # As on the device: the Wi-Fi stop comes before the suspend (about 2.2 s connected in runs 2
        # to 4; about 0.8-1.0 s expected with PaperPlane's 0.3 s wpa_supplicant wait).
        # The screen's own scan at its open: running, then done, before the snap. The "sleep 50" after the wake ends the
        # main loop's turn, so the Power tap's frame is counted as left out (main.c) before the quit.
        script = ("wait\npress START\npress R1\npress R1\npress A\nwaitlog scan=1\nwaitlog scan=2\npress DOWN\nsnap before\npress POWER\n"
                  "waitlog host wifi resume\nsleep 50\nsnap after\npress DOWN\nsnap moved\nquit\n")
        r = self.go(script, env={"PP_FAKE_SLEEP": "1", "PP_FAKE_WIFI_SUSPEND_MS": "900"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertIn("sleep_woke by=power", out)
        self.assertLess(out.index("host wifi suspend"), out.index("host sleep"))
        self.assertGreater(out.index("host wifi resume"), out.index("sleep_woke"))
        self.assertNotIn("wifi_screen close", out, "the screen stays open across the sleep")
        self.assertEqual(self.pixels("before"), self.pixels("after"), "after the wake: the same screen")
        self.assertNotEqual(self.pixels("after"), self.pixels("moved"), "and it still answers the keys")
        # The Power tap is measured across the Wi-Fi stop and the suspend: left out now.
        m = re.findall(r"key_to_screen max_ms=(\d+) keys=(\d+) at=menu_exit excluded=(\d+)", out)
        self.assertTrue(m, out)
        self.assertLess(int(m[-1][0]), 900, m)  # bound: not the Power tap's 900 ms Wi-Fi stop
        self.assertGreaterEqual(int(m[-1][2]), 1, m)


class TestDiagLogs(Base):
    """Settings > General > Diagnostic logs (src/features/diag_logs.h): off by default, and then nothing more is
    written than on any boot; on, the run file PaperPlane's logger reads (the menu log's number), each game's
    RetroArch log kept by boot and game, and the kernel's log after a game, masked; turned on in Settings, PaperPlane's
    logger is woken for the record now. A test boot ignores the setting. A stand-in logger.sh records its calls."""

    def setUp(self):
        super().setUp()
        for n in ("Advance Wars (USA).gba", "Zelda.gba"):
            touch(os.path.join(self.games, "Roms", "gba", n))
        self.lib = os.path.join(self.tmp, "lib")
        os.makedirs(self.lib)
        exec_cache.install(os.path.join(self.lib, "logger.sh"),
                           '#!/bin/sh\necho "$*" >>"$PAPERPLANE_RUN/logger-calls"\n')
        self.logs = os.path.join(self.games, "PaperPlane", "logs")
        self.diag = os.path.join(self.run_dir, "diag")
        self.kmsg = os.path.join(self.tmp, "kmsg.txt")
        with open(self.kmsg, "w") as fh:
            fh.write("6,0,9000000,-;lease of 192.0.2.20\n6,1,12500000,-;wlan0: authenticate with 02:00:00:aa:bb:01\n")
        self.kfile = os.path.join(self.logs, "kernel-00001.txt")

    def go(self, script, env=None):
        e = {"PAPERPLANE_LIB": self.lib, "PP_FAKE_KMSG": self.kmsg}
        e.update(env or {})
        r = self.menu.go(script, env=e)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        return r

    def settings(self, text):
        touch(os.path.join(self.games, "PaperPlane", "settings.txt"), text.encode())

    def logger_calls(self):
        p = os.path.join(self.run_dir, "logger-calls")
        if not os.path.exists(p):
            return []
        with open(p) as fh:
            return fh.read().splitlines()

    def game_logs(self):
        return sorted(n for n in os.listdir(self.logs) if re.fullmatch(r"(retroarch|ppsspp)-\d+-\d+\.txt", n))

    def test_livelog_puts_the_log_on_the_card_every_couple_of_seconds(self):
        """pp_livelog=1 on a test boot: lines logged after the first flush reach the card with no other trigger, so a
        hang keeps them, and PaperPlane's livelog.sh is started once."""
        f = os.path.join(self.logs, "boot-00001.txt")
        started = os.path.join(self.tmp, "livelog-started")
        exec_cache.install(os.path.join(self.lib, "livelog.sh"), f'#!/bin/sh\necho started >"{started}"\n')
        r = self.go(f"waitall\nwaitlines 1 {f}\nlogfill 30000\nwaitlines 300 {f}\nwaitlines 1 {started}\nquit\n",
                    env={"pp_testlog": "1", "pp_livelog": "1"})
        self.assertIn(" livelog on=1\n", r.stdout)
        self.assertIn(" livelog start rc=0\n", r.stdout)
        self.assertNotIn("gave up", r.stderr)

    def test_livelog_needs_the_word_and_a_test_boot(self):
        """Without both words pp_livelog stays off: no livelog line, and livelog.sh never starts."""
        started = os.path.join(self.tmp, "livelog-started")
        exec_cache.install(os.path.join(self.lib, "livelog.sh"), f'#!/bin/sh\necho started >"{started}"\n')
        for env in ({"pp_livelog": "1"}, {"pp_testlog": "1"}, {}):
            # The script's sleep ends only once the menu's timers have run past the first flush (first_flush's due),
            # where it would start livelog.sh and log it.
            r = self.go("waitall\nwaitlog first_flush\nsleep 2000\nquit\n", env=env)
            self.assertNotIn(" livelog ", r.stdout, env)
            self.assertFalse(os.path.exists(started), env)

    GAMES = "waitall\npress A\nwait\npress A\nwaitlog menu_back\nwait\npress DOWN\npress A\nwaitlog menu_back\nsleep 300\nquit\n"

    def test_off_by_default_nothing_more_is_written(self):
        r = self.go(self.GAMES)
        self.assertEqual(r.stdout.count(" game_exit "), 2)
        self.assertFalse(os.path.exists(self.diag))
        self.assertEqual(self.logger_calls(), [])
        self.assertEqual(self.game_logs(), [])
        self.assertFalse(os.path.exists(self.kfile))
        self.assertEqual(sorted(os.listdir(self.logs)), ["boot-00001.txt", "boot_count.txt", "retroarch-last.txt"])
        self.assertNotIn(" diag_", r.stdout)
        self.assertNotIn(" kernel_file ", r.stdout)

    @linux(LINUX_FS)
    def test_on_the_run_file_and_each_game_s_logs(self):
        self.settings("diag_logs=on\n")
        # The worker copies the second game's log after menu_back: waited for, not left to the 300 ms.
        r = self.go(self.GAMES.replace("sleep 300\n", "waitlog diag_game_log emulator=retroarch game=2\nsleep 300\n"))
        with open(self.diag) as fh:
            self.assertEqual(fh.read(), "1\n", "the menu log's number: boot-00001.txt")
        self.assertIn("boot-00001.txt", os.listdir(self.logs))
        # At the start PaperPlane's settled timer starts its logger: the menu does not.
        self.assertEqual(self.logger_calls(), [])
        self.assertIn(" diag_logs on=1\n", r.stdout)
        self.assertEqual(self.game_logs(), ["retroarch-00001-1.txt", "retroarch-00001-2.txt"])
        with open(os.path.join(self.logs, "retroarch-00001-2.txt")) as fh, \
                open(os.path.join(self.logs, "retroarch-last.txt")) as last:
            self.assertEqual(fh.read(), last.read())
        self.assertRegex(r.stdout, r"diag_game_log emulator=retroarch game=2 rc=0 removed=0 ms=\d+\n")
        with open(self.kfile) as fh:
            self.assertEqual(fh.read(), "<6>[    9.000000] lease of <ip>\n<6>[   12.500000] wlan0: authenticate with <mac>\n")
        self.assertEqual(r.stdout.count(" kernel_file why=game "), 2)
        # The menu's start before the run file: it is written after the first frame and the lists.
        ev = [l.split()[1] for l in r.stdout.splitlines() if len(l.split()) > 1]
        self.assertLess(ev.index("first_frame"), ev.index("diag_logs"))

    def test_the_row_turns_it_on_and_off(self):
        general = [k for k in rows_with(V4_SETTINGS)[1:]]
        general = general[:general.index("tab-appearance")]
        down = "press DOWN\n" * general.index("diag-logs")
        r = self.go("waitall\npress START\nwaitlog host settings_rows\n" + down + "snap off\npress RIGHT\n"
                    "waitlog diag_logs on=1\nsnap on\nwaitlog settings_saved\npress RIGHT\nwaitlog diag_logs on=0\n"
                    "press RIGHT\nwaitlog diag_logs on=1\nquit\n")
        rows = settings_rows(r.stdout)
        self.assertEqual(rows[rows.index("emulators") + 1], "diag-logs", rows)
        self.assertEqual(rows[rows.index("diag-logs") + 1], "about", rows)
        self.assertRegex(r.stdout, r" diag_logs on=1 wake_rc=0\n")
        # Woken each time it is turned on: the record now (PaperPlane's logger.sh wake).
        self.assertEqual(self.logger_calls(), ["wake diag", "wake diag"])
        with open(self.diag) as fh:
            self.assertEqual(fh.read(), "1\n")
        with open(os.path.join(self.games, "PaperPlane", "settings.txt")) as fh:
            self.assertIn("\ndiag_logs=on\n", fh.read())
        self.assertNotEqual(self.pixels("off"), self.pixels("on"))
        self.keep("off", "80-diag-logs-off")
        self.keep("on", "81-diag-logs-on")

    @linux(LINUX_FS)
    def test_turned_off_the_run_file_goes_and_games_are_not_kept(self):
        self.settings("diag_logs=on\n")
        general = [k for k in rows_with(V4_SETTINGS)[1:]]
        down = "press DOWN\n" * general[:general.index("tab-appearance")].index("diag-logs")
        r = self.go("waitall\nwaitlog diag_logs on=1\npress START\nwaitlog host settings_rows\n" + down + "press RIGHT\n"
                    "waitlog diag_logs on=0\npress B\nsleep 100\npress A\nwait\npress A\nwaitlog menu_back\nsleep 300\n"
                    "quit\n")
        self.assertFalse(os.path.exists(self.diag))
        self.assertEqual(self.game_logs(), [])
        self.assertNotIn(" kernel_file why=game ", r.stdout)

    @linux(LINUX_FS)
    def test_on_the_kernel_lines_before_a_sleep_and_after_the_wake_and_the_battery(self):
        sleep = "waitall\npress POWER\nwaitlog sleep_wake\nwaitcount 1 kernel_file why=wake\nquit\n"
        for on in (False, True):
            if on:
                self.settings("diag_logs=on\n")
            r = self.go(sleep if on else sleep.replace("waitcount 1 kernel_file why=wake\n", ""),
                        env={"PP_FAKE_SLEEP": "1"})
            enter = next(l for l in r.stdout.splitlines() if " sleep_enter " in l)
            woke = next(l for l in r.stdout.splitlines() if " sleep_woke " in l)
            if not on:
                self.assertNotIn(" kernel_file ", r.stdout)
                self.assertNotIn(" battery=", enter + woke)
                continue
            self.assertRegex(enter, r" battery=\d+ mv=-?\d+$")
            self.assertRegex(woke, r" battery=\d+ mv=-?\d+$")
            ev = [l.split()[1] + (l.split()[2] if l.split()[1] == "kernel_file" else "") for l in r.stdout.splitlines()
                  if len(l.split()) > 2]
            self.assertLess(ev.index("sleep_enter"), ev.index("kernel_filewhy=sleep"))
            self.assertLess(ev.index("kernel_filewhy=sleep"), ev.index("sleep_woke"))
            # kernel_file why=wake is the worker's, queued just before sleep_woke is logged: checked against the wake's
            # screen_on, which comes before the queueing.
            lines = r.stdout.splitlines()
            self.assertLess(lines.index(next(l for l in lines if " screen_on reason=wake" in l)),
                            lines.index(next(l for l in lines if " kernel_file why=wake " in l)))

    def test_with_no_choice_it_follows_the_update_channel(self):
        for text, on in (("", False), ("update_channel=beta\n", True), ("update_channel=beta\ndiagnostic_logs=off\n", True),
                         ("update_channel=stable\ndiag_logs=on\n", True), ("update_channel=beta\ndiag_logs=off\n", False)):
            self.settings(text)
            if os.path.exists(self.diag):
                os.remove(self.diag)
            r = self.go("waitall\nwaitworker\nquit\n")
            self.assertEqual(os.path.exists(self.diag), on, text)
            self.assertEqual(" diag_logs on=1\n" in r.stdout, on, text)
            self.assertEqual(self.logger_calls(), [], "the start leaves the record to PaperPlane's settled timer")

    def test_the_row_shows_what_is_in_force(self):
        self.settings("update_channel=beta\n")
        general = [k for k in rows_with(V4_SETTINGS)[1:]]
        down = "press DOWN\n" * general[:general.index("tab-appearance")].index("diag-logs")
        r = self.go("waitall\nwaitlog diag_logs on=1\npress START\nwaitlog host settings_rows\n" + down + "snap beta\n"
                    "press RIGHT\nwaitlog diag_logs on=0\nwaitlog settings_saved\nsnap off\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertNotEqual(self.pixels("beta"), self.pixels("off"))
        with open(os.path.join(self.games, "PaperPlane", "settings.txt")) as fh:
            self.assertIn("\ndiag_logs=off\n", fh.read())
        self.assertFalse(os.path.exists(self.diag))

    @linux(LINUX_FS)
    def test_on_a_long_boot_keeps_its_later_lines(self):
        self.settings("diag_logs=on\n")
        fill = "logfill 200000\nwaitlog log_buffer dropped=\n"
        self.go("waitall\n" + fill * 3 + "press A\nwait\npress A\nwaitlog menu_back\nquit\n")
        with open(os.path.join(self.logs, "boot-00001.txt")) as fh:
            text = fh.read()
        self.assertGreater(len(text), 600000)
        self.assertIn(" first_frame ", text)
        self.assertIn(" menu_back ", text)
        self.assertEqual(text.count(" log_buffer dropped="), 3)
        self.assertEqual(text.count(" host fill " + "0" * 88 + "\n"), 3, "each fill's first line once")
        self.assertEqual(text.count(" host fill " + "0" * 82 + "199900\n"), 3, "each fill's last line once")

    def test_a_test_boot_ignores_it(self):
        self.settings("diag_logs=on\n")
        r = self.go(self.GAMES, env={"pp_testlog": "1"})
        self.assertFalse(os.path.exists(self.diag))
        self.assertEqual(self.logger_calls(), [])
        # The test boot's own logs as without the setting (this host build is the RK3326's: every game's RetroArch log,
        # kernel_rk3326_mainline.h PP_RA_LOG_KEEP), and nothing of the setting's.
        self.assertEqual(self.game_logs(), ["retroarch-00001-1.txt", "retroarch-00001-2.txt"])
        self.assertNotIn(" diag_", r.stdout)


class TestLogNumber(Base):
    """The boot's one log number, shared with PaperPlane's records and kept for a restarted menu."""

    def setUp(self):
        super().setUp()
        touch(os.path.join(self.games, "Roms", "gba", "Zelda.gba"))
        self.logs = os.path.join(self.games, "PaperPlane", "logs")
        touch(os.path.join(self.logs, "boot_count.txt"), b"41\n")

    def read(self, *path):
        with open(os.path.join(*path)) as fh:
            return fh.read()

    @linux(LINUX_FS)
    def test_the_counter_s_next_kept_for_the_boot(self):
        for run in (1, 2):
            r = self.menu.go("waitall\nwaitlog log_prune\nquit\n")
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual(self.read(self.run_dir, "log_no"), "42\n", run)
            self.assertEqual(self.read(self.logs, "boot_count.txt"), "42\n", run)
            self.assertEqual(sorted(n for n in os.listdir(self.logs) if n.startswith("boot-")), ["boot-00042.txt"], run)
            self.assertFalse(os.path.exists(os.path.join(self.run_dir, "log_no.lock")), run)
        self.assertEqual(self.read(self.logs, "boot-00042.txt").count(" first_frame"), 2, "both runs in one file")

    @linux(LINUX_FS)
    def test_paperplane_s_number_when_it_took_it_first(self):
        # Taken by the logger first, its lock left behind: the number is read without waiting for the lock.
        touch(os.path.join(self.run_dir, "log_no"), b"7\n")
        os.mkdir(os.path.join(self.run_dir, "log_no.lock"))
        r = self.menu.go("waitall\nwaitlog log_prune\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("boot-00007.txt", os.listdir(self.logs))
        self.assertEqual(self.read(self.logs, "boot_count.txt"), "41\n")


class TestLogPrune(Base):
    """The menu's own log rotation: GAMES/PaperPlane/logs keeps the newest 100 boot-NNNNN.txt."""

    OTHERS = ("boot_count.txt", "kernel-after-game.txt", "retroarch-last.txt", "retroarch-crash-0.txt",
              "boot-00005.txt.tmp", "notes.txt")

    def setUp(self):
        super().setUp()
        touch(os.path.join(self.games, "Roms", "gba", "Zelda.gba"))
        self.logs = os.path.join(self.games, "PaperPlane", "logs")
        for i in range(1, 131):
            touch(os.path.join(self.logs, f"boot-{i:05d}.txt"), b"old\n")
        for name in self.OTHERS:
            touch(os.path.join(self.logs, name), b"keep\n")
        with open(os.path.join(self.logs, "boot_count.txt"), "w") as fh:
            fh.write("130\n")

    def boots(self):
        return sorted(int(n[5:10]) for n in os.listdir(self.logs) if re.fullmatch(r"boot-\d{5}\.txt", n))

    @linux(LINUX_FS)
    def test_after_the_first_flush_the_newest_100_stay(self):
        # The first flush comes 2 s after the systems are known; the prune follows it on the worker.
        r = self.menu.go("waitall\nwaitlog log_prune\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertRegex(r.stdout, r"\d+ log_prune removed=31 keep=100 current=131 ms=\d+\n")
        # The first flush 2 s after the menu knows the systems, and not before its due time.
        at, due = map(int, re.search(r" first_flush at=(\d+) due=(\d+)", r.stdout).groups())
        self.assertEqual(due - at, 2000)
        self.assertGreaterEqual(ms_lines(r.stdout, " log_prune ")[0], due)
        boots = self.boots()
        self.assertEqual(len(boots), 100)
        self.assertEqual(boots[0], 32)
        self.assertEqual(boots[-1], 131, "this boot's own file")
        for name in self.OTHERS:
            self.assertTrue(os.path.exists(os.path.join(self.logs, name)), name)
        with open(os.path.join(self.logs, "boot-00131.txt")) as fh:
            self.assertIn("first_frame", fh.read())
        # The prune comes after the first frame and after this boot's file was written.
        ev = [l.split()[1] for l in r.stdout.splitlines() if len(l.split()) > 1]
        self.assertLess(ev.index("first_frame"), ev.index("log_prune"))
        # Once per boot.
        self.assertEqual(ev.count("log_prune"), 1)

    def test_not_in_the_menu_s_exit(self):
        r = self.menu.go("waitall\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertNotIn("log_prune", r.stdout)
        self.assertEqual(len(self.boots()), 131, "the next boot does it")

    def test_not_while_a_game_starts(self):
        # A launch before the first flush: its flush writes the file, the prune waits for a later one.
        script = "waitall\npress A\nwait\npress A\nwaitlog log_prune\nquit\n"
        r = self.menu.go(script)
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout
        self.assertIn("game_launch", out)
        self.assertIn("log_prune removed=31", out)
        self.assertGreater(out.index("log_prune"), out.index(" game_exit "))
        self.assertEqual(len(self.boots()), 100)


# A stand-in for PaperPlane's pptime (its system/lib/paperplane/pptime): records
# each command and saves "auto" on GAMES as the real one does.
# As FAKE_PPSSH: the call logged after its work.
FAKE_PPTIME = r"""#!/bin/sh
if [ "$1" = auto ]; then
    mkdir -p "$PAPERPLANE_GAMES/PaperPlane/time"
    case $2 in on) echo 1 ;; off) echo 0 ;; esac >"$PAPERPLANE_GAMES/PaperPlane/time/auto"
fi
echo "$*" >>"$PP_PPWIFI_RUN/time-calls"
exit 0
"""


class TestClock(Base):
    """The clock: local time from the zone's rule, TZ for RetroArch, and
    "Set time automatically" with a stand-in pptime."""

    def test_title_bar_clock_is_local_time(self):
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        frames = {}
        # PP_FAKE_TIME is 2026-11-13 12:00 UTC: 12:00 in UTC, 17:30 in India, 07:00 in New York.
        for zone in ("Etc/UTC", "Asia/Kolkata", "America/New_York"):
            settings_file(self.games, f"time_zone={zone}\n")
            # waitbattery: the title bar's battery is read after the first frame; without it a snap can come first.
            r = self.menu.go("waitall\nwaitbattery\nsnap t\nquit\n")
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertIn(f"time_zone={zone}", r.stdout)
            frames[zone] = self.pixels("t")[:720 * 40 * 4]  # the title bar
            if zone == "Asia/Kolkata":
                self.keep("t", "80-clock-india")
        self.assertNotEqual(frames["Etc/UTC"], frames["Asia/Kolkata"])
        self.assertNotEqual(frames["Asia/Kolkata"], frames["America/New_York"])
        # The same zone gives the same frame.
        settings_file(self.games, "time_zone=Asia/Kolkata\n")
        self.menu.go("waitall\nwaitbattery\nsnap t\nquit\n")
        again = self.pixels("t")[:720 * 40 * 4]
        self.assertEqual(again, frames["Asia/Kolkata"])

    def test_retroarch_gets_the_zone_as_tz(self):
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        settings_file(self.games, "time_zone=Europe/Paris\n")
        r = self.menu.go("waitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n", env={"TZ": "EST5"})
        self.assertEqual(r.returncode, 0, r.stderr)
        with open(os.path.join(self.run_dir, "ra-env")) as fh:
            env = fh.read().splitlines()
        self.assertEqual([l for l in env if l.startswith("TZ=")], ["TZ=CET-1CEST,M3.5.0,M10.5.0/3"])
        self.assertIn("MALLOC_ARENA_MAX=1", env)

    def test_time_zone_row_steps_west_to_east(self):
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        script = "waitall\npress START\n" + to_setting(rows_with(V4_SETTINGS), "time-zone") + "snap z0\npress LEFT\nsnap z1\n" + \
                 "press RIGHT\n" * 2 + "snap z2\npress B\npress B\nwaitlog settings_saved\nquit\n"
        r = self.menu.go(script)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.keep("z0", "81-settings-time-zone")
        with open(os.path.join(self.games, "PaperPlane", "settings.txt")) as fh:
            self.assertIn("\ntime_zone=Europe/London\n", fh.read())
        self.assertNotEqual(self.pixels("z0"), self.pixels("z1"))


class TestTimeAuto(WifiCase):
    """ "Set time automatically", on an image whose base sets the time (pptime and ppsntp)."""

    def setUp(self):
        super().setUp()
        exec_cache.install(os.path.join(self.wlib, "pptime"), FAKE_PPTIME)
        self.sntp = os.path.join(self.tmp, "ppsntp")
        exec_cache.install(self.sntp, "#!/bin/sh\nexit 0\n")
        self.env["PP_SNTP"] = self.sntp
        self.state()

    def waitcalls(self, n):
        """A script line: until the stand-in pptime has been called n times in all (it runs apart
        from the menu, so a fixed sleep can be too short on a loaded machine)."""
        return "waitlines %d %s\n" % (n, os.path.join(self.wrun, "time-calls"))

    def time_calls(self):
        p = os.path.join(self.wrun, "time-calls")
        if not os.path.exists(p):
            return []
        with open(p) as fh:
            return fh.read().splitlines()

    @property
    def TO_ROW(self):  # General > Time & language, after Time zone
        return to_setting(rows_with(V4_SETTINGS, "time-auto"), "time-auto")

    def test_row_after_time_zone_on_by_default_and_toggles(self):
        r = self.go("waitall\npress START\n" + self.TO_ROW + "snap on\npress RIGHT\n" + self.waitcalls(1) +
                    "snap off\npress A\n" + self.waitcalls(2) + "snap on2\npress B\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.time_calls(), ["auto off", "auto on"])
        self.assertIn("time_cmd auto=off", r.stdout)
        self.assertIn("time_cmd auto=on", r.stdout)
        self.keep("on", "82-settings-set-time-automatically")
        self.assertNotEqual(self.pixels("on"), self.pixels("off"))
        self.assertEqual(self.pixels("on"), self.pixels("on2"))
        # Not in settings.txt: PaperPlane keeps it.
        p = os.path.join(self.games, "PaperPlane", "settings.txt")
        if os.path.exists(p):
            with open(p) as fh:
                self.assertNotIn("auto", fh.read())

    def test_saved_off_shows_off(self):
        d = os.path.join(self.games, "PaperPlane", "time")
        os.makedirs(d)
        with open(os.path.join(d, "auto"), "w") as fh:
            fh.write("0\n")
        r = self.go("waitall\npress START\n" + self.TO_ROW + "snap off\npress A\n" + self.waitcalls(1) + "snap on\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.time_calls(), ["auto on"])
        self.assertNotEqual(self.pixels("on"), self.pixels("off"))

    def test_no_row_without_the_sntp_client(self):
        os.remove(self.sntp)
        # General's last row is then About; Appearance's "Show preview video" (R1, then down 6): A there changes it, no
        # pptime call.
        r = self.go("waitall\npress START\npress R1\n" + "press DOWN\n" * 6 + "press A\nwaitlog settings_saved\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.time_calls(), [])
        with open(os.path.join(self.games, "PaperPlane", "settings.txt")) as fh:
            self.assertIn("game_video=off", fh.read())

# A stand-in for PaperPlane's ppssh (its system/lib/paperplane/ppssh): records each
# command and saves the switch on GAMES as the real one does.
# The call is logged after its work (the saved choice), so a test that waits for the line finds the file written
# (otherwise a loaded host can read "1" for an off whose line is there and whose write is not yet).
FAKE_PPSSH = r"""#!/bin/sh
case $1 in
    on|off)
        mkdir -p "$PAPERPLANE_GAMES/PaperPlane/ssh"
        case $1 in on) echo 1 ;; off) echo 0 ;; esac >"$PAPERPLANE_GAMES/PaperPlane/ssh/enabled" ;;
esac
echo "$*" >>"$PP_PPWIFI_RUN/ssh-calls"
exit 0
"""


class TestSsh(WifiCase):
    """ "SSH" after "Wi-Fi", on an image whose base has the server (ppssh and dropbear)."""

    def setUp(self):
        super().setUp()
        exec_cache.install(os.path.join(self.wlib, "ppssh"), FAKE_PPSSH)
        self.dropbear = os.path.join(self.tmp, "dropbear")
        exec_cache.install(self.dropbear, "#!/bin/sh\nexit 0\n")
        self.env["PP_DROPBEAR"] = self.dropbear
        self.state()

    def waitcalls(self, n):
        return "waitlines %d %s\n" % (n, os.path.join(self.wrun, "ssh-calls"))

    def ssh_calls(self):
        p = os.path.join(self.wrun, "ssh-calls")
        if not os.path.exists(p):
            return []
        with open(p) as fh:
            return fh.read().splitlines()

    # Network (General, Appearance, then it): Wi-Fi, then SSH (row 1).
    TO_ROW = "press R1\npress R1\npress DOWN\n"

    def test_row_after_wifi_off_by_default_and_toggles(self):
        r = self.go("waitall\npress START\n" + self.TO_ROW + "snap off\npress RIGHT\n" + self.waitcalls(1) +
                    "snap on\npress A\n" + self.waitcalls(2) + "snap off2\npress B\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.ssh_calls(), ["on", "off"])
        self.assertIn("ssh_cmd on", r.stdout)
        self.assertIn("ssh_cmd off", r.stdout)
        self.keep("off", "83-settings-ssh-off")
        self.keep("on", "84-settings-ssh-on")
        self.assertNotEqual(self.pixels("on"), self.pixels("off"))
        self.assertEqual(self.pixels("off"), self.pixels("off2"))
        with open(os.path.join(self.games, "PaperPlane", "ssh", "enabled")) as fh:
            self.assertEqual(fh.read(), "0\n")
        # Not in settings.txt: PaperPlane keeps it.
        p = os.path.join(self.games, "PaperPlane", "settings.txt")
        if os.path.exists(p):
            with open(p) as fh:
                self.assertNotIn("ssh", fh.read())

    def test_saved_on_shows_on_and_the_address_once_connected(self):
        d = os.path.join(self.games, "PaperPlane", "ssh")
        os.makedirs(d)
        with open(os.path.join(d, "enabled"), "w") as fh:
            fh.write("1\n")
        r = self.go("waitall\npress START\n" + self.TO_ROW + "snap on\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.state(wifi="on", link="COMPLETED", ssid_hex=hx("Home"), ip="192.0.2.20/24", connected="1")
        r = self.go("waitall\nwaitbattery\npress START\n" + self.TO_ROW + "snap at\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.keep("at", "85-settings-ssh-address")
        self.assertEqual(self.ssh_calls(), [])
        self.assertNotEqual(self.pixels("on"), self.pixels("at"))

    def test_no_row_without_dropbear(self):
        os.remove(self.dropbear)
        # Network then has Wi-Fi alone; General's Volume (its first row): Right there changes it, no ppssh call.
        r = self.go("waitall\npress START\npress R1\npress R1\npress DOWN\npress L1\npress L1\npress RIGHT\n"
                    "waitlog settings_saved\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.ssh_calls(), [])
        with open(os.path.join(self.games, "PaperPlane", "settings.txt")) as fh:
            self.assertIn("volume=15", fh.read())


# The Settings page's tabs and rows in order, as each platform shows them (src/core/ui.c g_tab_rows and row_shown: one
# list for every device; the host build logs them when Settings opens, each tab as "tab-<name>" before its rows; the Hotkeys
# tab has its own tests, TestHotkeys). V4_SETTINGS: this platform's (the A10 Mini V4 and the R36S) with everything of
# Wi-Fi an image can hold; each row in brackets shows only with its feature.
V4_SETTINGS = ["tab-general", "volume", "brightness", "time", "power", "button-sounds", "screensaver", "screensaver-sound",
               "resume-game", "game-switcher", "focus", "emulators", "diag-logs", "about",
               "tab-appearance", "theme", "background", "accent", "font", "text-size", "game-picture", "game-video", "game-video-audio", "video-delay", "menu-controls",
               "[tab-network]", "[wifi]", "[ssh]", "[tailscale]", "[syncthing]",
               "tab-apps", "files", "[xfer]", "ra-menu", "ra-reset", "input-test",
               "page-power", "screen-off", "sleep-after", "auto-off", "power-button",
               "page-time", "clock", "time-zone", "[time-auto]", "language",
               "page-emulators", "emulator-gba", "emulator-snes", "emulator-n64", "emulator-amiga", "emulator-nds"]


def to_setting(rows, name):
    """From the first row of General (Settings just opened) to one of its rows, or into the submenu that has it, on it.
    rows: settings_rows() or rows_with()."""
    general = rows[1:next(i for i, r in enumerate(rows) if i and r.startswith(("tab-", "page-")))]
    if name in general:
        return "press DOWN\n" * general.index(name)
    for page in ("power", "time", "emulators"):
        inside = rows[rows.index("page-" + page) + 1:]
        inside = inside[:next((i for i, r in enumerate(inside) if r.startswith("page-")), len(inside))]
        if name in inside:
            return "press DOWN\n" * general.index(page) + "press A\n" + "press DOWN\n" * inside.index(name)
    raise KeyError(name)


def settings_rows(stdout):
    """The tabs and rows the host build logged at the last opening of Settings, the Hotkeys tab left out."""
    lines = [l for l in stdout.splitlines() if " host settings_rows " in l]
    if not lines:
        return None
    rows = lines[-1].split(" host settings_rows ", 1)[1].split(",")
    return [r for r in rows if r != "tab-hotkeys" and not r.startswith("hk-")]


def rows_with(template, *features):
    """The template's rows with the bracketed ones that have a feature named."""
    return [r.strip("[]") for r in template if not r.startswith("[") or r.strip("[]") in features]


FAKE_PPNET = r"""#!/bin/sh
echo "$0 $*" | sed 's|.*/||' >>"$PP_PPWIFI_RUN/net-calls"
case ${0##*/}:$1 in
    ppts:on|ppts:off) d=tailscale ;;
    ppsync:on|ppsync:off) d=sync ;;
    *) exit 0 ;;
esac
mkdir -p "$PAPERPLANE_GAMES/PaperPlane/$d"
case $1 in on) echo 1 ;; off) echo 0 ;; esac >"$PAPERPLANE_GAMES/PaperPlane/$d/enabled"
exit 0
"""

# A game that writes, while it runs, the state letter (ps: T stopped) of each pid in $FAKE_WATCH, then quits. A sleeping
# process shows T once it has run to take the SIGSTOP, which a busy host can delay: each is looked at until it shows T
# (at most 5 s), then the letters seen.
FAKE_RA_WATCH = r"""#!/bin/sh
for p in $FAKE_WATCH; do
  i=0; while [ "$(ps -o stat= -p "$p" | cut -c1)" != T ] && [ $i -lt 250 ]; do sleep 0.02; i=$((i + 1)); done
done
for p in $FAKE_WATCH; do ps -o stat= -p "$p" | cut -c1; done >"$PAPERPLANE_RUN/watched"
cp "$PP_PPNET_RUN/held" "$PAPERPLANE_RUN/held-seen" 2>/dev/null
exit 0
"""


class NetappsCase(WifiCase):
    """Stand-in ppts, ppsync and ppnet (FAKE_PPNET), their programs, run folders and a stand-in /proc; no tests of its
    own."""
    FAKE = None  # the stand-in scripts' text: FAKE_PPNET by default

    def setUp(self):
        super().setUp()
        for n in ("ppnet", "ppts", "ppsync"):
            exec_cache.install(os.path.join(self.wlib, n), self.FAKE or FAKE_PPNET)
        for n in ("tailscaled", "syncthing"):
            exec_cache.install(os.path.join(self.tmp, n), "#!/bin/sh\nexit 0\n")
        self.proc = os.path.join(self.tmp, "proc")
        self.runs = {d: os.path.join(self.tmp, "run-" + d) for d in ("ppnet", "ppts", "ppsync")}
        for d in self.runs.values():
            os.makedirs(d)
        self.env.update(PP_TAILSCALED=os.path.join(self.tmp, "tailscaled"),
                        PP_SYNCTHING=os.path.join(self.tmp, "syncthing"), PP_PROC=self.proc,
                        PP_PPNET_RUN=self.runs["ppnet"], PP_PPTS_RUN=self.runs["ppts"],
                        PP_PPSYNC_RUN=self.runs["ppsync"])
        self.procs = []
        self.state()

    def tearDown(self):
        for p in self.procs:
            try:
                os.killpg(p.pid, signal.SIGKILL)
            except OSError:
                pass
            p.wait()
        super().tearDown()

    def service(self, run, comm):
        """A stand-in service: a process in a session of its own, its pid file, and its /proc stat naming comm."""
        p = subprocess.Popen(["sleep", "600"], start_new_session=True)
        self.procs.append(p)
        with open(os.path.join(self.runs[run], "pid"), "w") as fh:
            fh.write(f"{p.pid}\n")
        os.makedirs(os.path.join(self.proc, str(p.pid)), exist_ok=True)
        with open(os.path.join(self.proc, str(p.pid), "stat"), "w") as fh:
            fh.write(f"{p.pid} ({comm}) S 1 {p.pid} {p.pid} 0 -1\n")
        return p.pid

    def net_calls(self):
        p = os.path.join(self.wrun, "net-calls")
        if not os.path.exists(p):
            return []
        with open(p) as fh:
            return fh.read().splitlines()


class TestNetapps(NetappsCase):
    """PaperPlane's Tailscale and Syncthing around a game (src/features/netapps.h): the hold, SIGSTOP and SIGCONT to
    each running service's process group, and "ppnet release" after the game; with stand-in services (sleeping
    processes in their own sessions) and a stand-in /proc."""

    def setUp(self):
        super().setUp()
        exec_cache.install(os.path.join(self.run_dir, "fake-ra"), FAKE_RA_WATCH)

    def play(self, env=None, calls=0):
        """A game started and ended; then, with calls, until the stand-ins have that many lines (the menu's process
        group ends with the run)."""
        wait = f"waitlines {calls} {os.path.join(self.wrun, 'net-calls')}\n" if calls else "sleep 300\n"
        r = self.go("waitall\npress A\nwait\npress A\nwaitlog menu_back\n" + wait + "quit\n", env=dict(env or {}))
        self.assertEqual(r.returncode, 0, r.stderr)
        return r

    def state_of(self, pid):
        """Its state letter once it is no longer stopped (a SIGCONT takes effect when it next runs; at most 5 s)."""
        end = time.time() + 5  # hang guard
        while True:
            st = subprocess.run(["ps", "-o", "stat=", "-p", str(pid)], capture_output=True, text=True).stdout.strip()[:1]
            if st != "T" or time.time() > end:
                return st
            time.sleep(0.02)

    @linux(LINUX_PROC)
    def test_frozen_for_the_game_then_continued_and_released(self):
        ts, st = self.service("ppts", "tailscaled"), self.service("ppsync", "syncthing")
        r = self.play({"FAKE_WATCH": f"{ts} {st}"}, calls=1)
        with open(os.path.join(self.run_dir, "watched")) as fh:
            self.assertEqual(fh.read().split(), ["T", "T"])
        with open(os.path.join(self.run_dir, "held-seen")) as fh:
            self.assertTrue(fh.read().strip().isdigit())
        self.assertEqual([self.state_of(ts), self.state_of(st)], ["S", "S"])
        self.assertFalse(os.path.exists(os.path.join(self.runs["ppnet"], "held")))
        self.assertIn("netapps_hold held=1 tailscale=1 syncthing=1", r.stdout)
        self.assertIn("netapps_release tailscale=1 syncthing=1 release=started", r.stdout)
        self.assertEqual(self.net_calls(), ["ppnet release"])
        # The hold is in place before the game starts, and gone before the menu is back.
        out = r.stdout.splitlines()
        hold = next(i for i, l in enumerate(out) if " netapps_hold " in l)
        launch = next(i for i, l in enumerate(out) if " game_launch " in l)
        back = next(i for i, l in enumerate(out) if " menu_back " in l)
        release = next(i for i, l in enumerate(out) if " netapps_release " in l)
        self.assertLess(launch, hold)
        self.assertLess(back, release)

    @linux(LINUX_PROC)
    def test_a_pid_file_of_another_program_is_left_alone(self):
        other = self.service("ppsync", "bash")
        self.play({"FAKE_WATCH": f"{other}"})
        with open(os.path.join(self.run_dir, "watched")) as fh:
            self.assertEqual(fh.read().split(), ["S"])
        self.assertEqual(self.net_calls(), [])

    def test_nothing_running_and_nothing_waiting_runs_nothing(self):
        r = self.play()
        self.assertNotIn("netapps_hold", r.stdout)
        self.assertNotIn("netapps_release", r.stdout)
        self.assertEqual(self.net_calls(), [])
        with open(os.path.join(self.run_dir, "held-seen")) as fh:
            self.assertTrue(fh.read().strip().isdigit())  # held all the same: a start during the game waits

    @linux(LINUX_PROC)
    def test_a_start_held_back_during_the_game_is_released(self):
        os.makedirs(os.path.join(self.runs["ppnet"], "pending"))
        open(os.path.join(self.runs["ppnet"], "pending", "sync"), "w").close()
        r = self.play(calls=1)
        self.assertIn("netapps_release tailscale=0 syncthing=0 release=started", r.stdout)
        self.assertEqual(self.net_calls(), ["ppnet release"])

    def test_no_hold_without_the_services_in_the_image(self):
        self.service("ppsync", "syncthing")
        r = self.play({"PP_SYNCTHING": os.path.join(self.tmp, "none"), "PP_TAILSCALED": os.path.join(self.tmp, "none")})
        self.assertNotIn("netapps_", r.stdout)
        self.assertFalse(os.path.exists(os.path.join(self.run_dir, "held-seen")))



# Stand-in ppts and ppsync for the screens (src/features/netapps_screen.h): each call in net-calls, then what PaperPlane's
# would leave in the files the screens read, from FAKE_NET_DIR: on/off save the switch; ppts login copies login_url,
# refresh ts-summary, logout says NeedsLogin; ppsync screen copies screen, act WORD (after FAKE_ACT_S seconds) runs
# hook-WORD if there is one and makes after-WORD the screen file, scan takes FAKE_SCAN_S seconds. Each copied file is
# replaced whole (written beside it, then renamed), as PaperPlane's are. Each call's word in net-done when it ends, and
# each act's in net-acts.
FAKE_NETSVC = r"""#!/bin/sh
me=${0##*/}
echo "$me $*" >>"$PP_PPWIFI_RUN/net-calls"
put() { cp "$1" "$2.t" && mv "$2.t" "$2"; }
F=$FAKE_NET_DIR
case $me:$1 in
    ppts:on|ppts:off|ppsync:on|ppsync:off)
        d=tailscale; [ "$me" = ppsync ] && d=sync
        mkdir -p "$PAPERPLANE_GAMES/PaperPlane/$d"
        case $1 in on) echo 1 ;; off) echo 0 ;; esac >"$PAPERPLANE_GAMES/PaperPlane/$d/enabled" ;;
    ppts:login) [ -f "$F/login_url" ] && put "$F/login_url" "$PP_PPTS_RUN/login_url" ;;
    ppts:logout) printf 'backend=NeedsLogin\nname=paperplane-rg-sp\naddress=\n' >"$F/ts-summary"; put "$F/ts-summary" "$PP_PPTS_RUN/summary" ;;
    ppts:refresh) [ -f "$F/ts-summary" ] && put "$F/ts-summary" "$PP_PPTS_RUN/summary" ;;
    ppsync:screen) [ -f "$F/screen" ] && put "$F/screen" "$PP_PPSYNC_RUN/screen" ;;
    ppsync:act)
        sleep "${FAKE_ACT_S:-0}"
        [ -x "$F/hook-$2" ] && "$F/hook-$2"
        if [ -f "$F/after-$2" ]; then cp "$F/after-$2" "$F/screen"; put "$F/screen" "$PP_PPSYNC_RUN/screen"; fi
        echo "$2" >>"$PP_PPWIFI_RUN/net-acts" ;;
    ppsync:scan) sleep "${FAKE_SCAN_S:-0}" ;;
esac
echo "$me $1" >>"$PP_PPWIFI_RUN/net-done"
exit 0
"""

LOGIN_URL = "https://login.tailscale.com/a/1a2b3c4d5e6f"
MAC = "MACBOOK-AAAAAAA-BBBBBBB-CCCCCCC-DDDDDDD-EEEEEEE-FFFFFFF-GGGGGGG"
PIXEL = "PIXEL88-AAAAAAA-BBBBBBB-CCCCCCC-DDDDDDD-EEEEEEE-FFFFFFF-GGGGGGG"
ME = "ABCDEFG-HIJKLMN-OPQRSTU-VWXYZ23-4567ABC-DEFGHIJ-KLMNOPQ-RSTUVWX"


def sync_screen(pid, status="uptodate", folders=(), offers=(), devices=(), asking=(), default_password=True):
    """A screen file as ppsync screen writes it (PaperPlane's system/lib/paperplane/ppsync cmd_screen); default_password:
    the web page's password is still the first start's."""
    lines = [f"pid={pid}", f"me={ME}", "name=paperplane-v4", "user=paperplane"]
    lines += ["default_password=1"] if default_password else []
    lines += [f"status={status}"]
    lines += ["folder\t" + "\t".join(f) for f in folders]
    lines += ["offer\t" + "\t".join(o) for o in offers]
    lines += ["device\t" + "\t".join(d) for d in devices]
    lines += ["asking\t" + "\t".join(a) for a in asking]
    return "\n".join(lines) + "\n"


class TestNetappScreens(NetappsCase):
    """Settings > Network's Tailscale and Syncthing (src/features/netapps_screen.h) with stand-in services: the rows'
    values, the Tailscale screen (sign-in link and QR code, connected, sign-out), the Syncthing screen and its Folders,
    Devices, Device ID and Web page. Network on this platform: Wi-Fi, then Tailscale and Syncthing (no SSH here). Each
    change's stand-in takes 0.3 s, so the screen's poll sees it under way (act=1) and then done (act=0)."""
    FAKE = FAKE_NETSVC
    TO_TS = "press START\npress R1\npress R1\npress DOWN\n"
    TO_SYNC = TO_TS + "press DOWN\n"

    def setUp(self):
        super().setUp()
        self.fake = os.path.join(self.tmp, "fake-net")
        os.makedirs(self.fake)
        self.env.update(FAKE_NET_DIR=self.fake, FAKE_ACT_S="0.3")
        self.state(wifi="on", link="COMPLETED", ssid_hex=hx("Home"), ip="192.0.2.20/24", connected="1")

    def put(self, name, text, where=None):
        with open(os.path.join(where or self.fake, name), "w") as fh:
            fh.write(text)

    def switch(self, app, on):
        d = os.path.join(self.games, "PaperPlane", "tailscale" if app == "ts" else "sync")
        os.makedirs(d, exist_ok=True)
        with open(os.path.join(d, "enabled"), "w") as fh:
            fh.write("1\n" if on else "0\n")

    def ts_running(self, backend, address="", url=False):
        pid = self.service("ppts", "tailscaled")
        self.put("state", "on\n", self.runs["ppts"])
        self.ts_summary(backend, address)
        self.put("login_url", LOGIN_URL + "\n")
        if url:
            self.put("login_url", LOGIN_URL + "\n", self.runs["ppts"])
        self.switch("ts", 1)
        return pid

    def ts_summary(self, backend, address=""):
        """What tailscaled says now (the run folder's summary) and at the next refresh."""
        summary = f"backend={backend}\nname=paperplane-v4\naddress={address}\n"
        self.put("summary", summary, self.runs["ppts"])
        self.put("ts-summary", summary)

    def sync_running(self, **screen):
        pid = self.service("ppsync", "syncthing")
        self.put("state", "on\n", self.runs["ppsync"])
        self.put("screen", sync_screen(pid, **screen))
        self.put("screen", sync_screen(pid, **screen), self.runs["ppsync"])
        self.switch("sync", 1)
        return pid

    @staticmethod
    def shows(page=1, on=1, line="Up to date", rows=None, frows=3, drows=0, act=0, link=0):
        """Until the screen's host line says it shows this (netapps_screen.c read_files: one line a change). rows: the
        page's selectable rows, by default the Syncthing screen's 5, Folders' and Devices' own, 1 elsewhere."""
        if rows is None:
            rows = {1: 5, 2: frows, 3: drows}.get(page, 1)
        return (f"waitlog netapp_screen_host page={page} on={on} pend=-1 line={line} rows={rows} frows={frows} drows={drows} "
                f"act={act} link={link} ask=0\n")

    def run_ok(self, script, env=None):
        r = self.go("waitall\nwaitbattery\n" + script + "quit\n", env=env)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout[-3000:])
        return r

    def rows_lines(self, out):
        return [l.split(" netapp_rows_host ", 1)[1] for l in out.splitlines() if " netapp_rows_host " in l]

    def test_rows_off_by_default_after_ssh_s_place_and_their_footer(self):
        r = self.run_ok(self.TO_TS + "waitlog netapp_rows_host\nsnap row\n")
        self.assertEqual(self.rows_lines(r.stdout)[-1], "tailscale=Off syncthing=Off hint=0")
        rows = settings_rows(r.stdout)
        self.assertEqual(rows[rows.index("tab-network"):rows.index("tab-network") + 4], ["tab-network", "wifi", "tailscale", "syncthing"])
        self.assertEqual(self.net_calls(), [])  # nothing runs while both are off
        self.keep("row", "120-settings-tailscale-off")

    def test_rows_say_sign_in_syncing_and_the_tailnet_hint(self):
        self.ts_running("NeedsLogin")
        self.sync_running(status="syncing", devices=[(MAC, "1", "MacBook")])
        done = f"waitlines 2 {os.path.join(self.wrun, 'net-done')}\n"  # ppts refresh and ppsync screen, asked at once
        self.run_ok(self.TO_TS + "waitlog netapp_rows_host tailscale=Sign in syncthing=Syncing...\nsnap sign-in\n" + done)
        self.keep("sign-in", "121-settings-tailscale-sign-in")
        self.ts_summary("Running", "100.101.102.103")
        r = self.run_ok(self.TO_TS + "waitlog netapp_rows_host tailscale=On syncthing=Syncing... hint=1\nsnap hint\n")
        self.keep("hint", "122-settings-tailscale-hint")
        self.assertIn("ppts refresh", self.net_calls())
        self.assertIn("ppsync screen", self.net_calls())
        self.assertNotIn("100.101.102.103", r.stdout + r.stderr)  # the tailnet's address on the screen, never in the log
        self.assertNotEqual(self.pixels("sign-in"), self.pixels("hint"))

    def test_the_tailnet_hint_says_how_to_log_in_while_ssh_is_on(self):
        """With SSH on, the connected Tailscale row's hint is the SSH login at the tailnet address, the address alone
        where that does not fit (Large text), as SSH's own row; with SSH off, the name and address; none when not
        connected. Network then has Wi-Fi, SSH, Tailscale and Syncthing."""
        exec_cache.install(os.path.join(self.wlib, "ppssh"), FAKE_PPSSH)
        dropbear = os.path.join(self.tmp, "dropbear")
        exec_cache.install(dropbear, "#!/bin/sh\nexit 0\n")
        self.env["PP_DROPBEAR"] = dropbear
        os.makedirs(os.path.join(self.games, "PaperPlane", "ssh"))
        with open(os.path.join(self.games, "PaperPlane", "ssh", "enabled"), "w") as fh:
            fh.write("1\n")
        to_ts = self.TO_TS + "press DOWN\n"
        self.ts_running("NeedsLogin")
        r = self.run_ok(to_ts + "waitlog netapp_rows_host tailscale=Sign in\nwaitlog tailscale_hint_host form=none\n")
        self.ts_summary("Running", "100.101.102.103")
        r = self.run_ok(to_ts + "waitlog tailscale_hint_host form=ssh\nsnap ssh\n")
        self.keep("ssh", "122a-settings-tailscale-hint-ssh")
        self.assertNotIn("100.101.102.103", r.stdout + r.stderr)
        # SSH off (its row, one up): the name and address.
        r = self.run_ok(to_ts + "waitlog tailscale_hint_host form=ssh\npress UP\npress LEFT\npress DOWN\n"
                        "waitlog tailscale_hint_host form=name\nsnap name\n")
        self.assertNotEqual(self.pixels("ssh"), self.pixels("name"))
        # Large text: the login does not fit, the address alone.
        with open(os.path.join(self.games, "PaperPlane", "ssh", "enabled"), "w") as fh:
            fh.write("1\n")
        settings_file(self.games, "text_size=large\n")
        self.run_ok(to_ts + "waitlog tailscale_hint_host form=ssh-short\nsnap short\n")
        self.keep("short", "122b-settings-tailscale-hint-ssh-large")

    def test_tailscale_switch_and_wifi_off_offers_the_wifi_screen(self):
        self.run_ok(self.TO_TS + "press A\n" + self.shows(page=0, on=0, line="", rows=1, frows=0) + "snap off\npress RIGHT\n" +
                    self.shows(page=0, on=1, line="Starting...", rows=1, frows=0) + "snap on\n")
        self.assertEqual(self.net_calls(), ["ppts on"])
        with open(os.path.join(self.games, "PaperPlane", "tailscale", "enabled")) as fh:
            self.assertEqual(fh.read(), "1\n")
        self.keep("off", "123-tailscale-off")
        self.state(wifi="on", link="SCANNING")
        r = self.run_ok(self.TO_TS + "press A\n" + self.shows(page=0, line="Wi-Fi not connected", rows=1, frows=0) +
                        "snap no-wifi\npress A\nwaitlog wifi_screen\n")
        self.keep("no-wifi", "124-tailscale-no-wifi")
        self.assertIn("netapp_screen close app=tailscale", r.stdout)

    def test_tailscale_sign_in_link_then_connected_and_sign_out(self):
        self.ts_running("NeedsLogin", url=True)
        r = self.run_ok(self.TO_TS + "press A\n" + self.shows(page=0, line="Not signed in", rows=1, frows=0, link=1) +
                        f"waitlines 1 {os.path.join(self.wrun, 'net-done')}\nsnap sign-in\n")
        calls = self.net_calls()
        self.assertIn("ppts login", calls)  # a new link each time the screen opens while not signed in
        self.assertIn("ppts refresh", calls)
        self.keep("sign-in", "125-tailscale-sign-in")
        texts = qr_texts(os.path.join(FRAMES, "125-tailscale-sign-in.png"))
        if texts is not None:
            self.assertEqual(texts, [LOGIN_URL])
        self.assertNotIn("1a2b3c4d5e6f", r.stdout + r.stderr)  # the link never in the log
        self.ts_summary("Running", "100.101.102.103")
        os.remove(os.path.join(self.runs["ppts"], "login_url"))
        os.remove(os.path.join(self.wrun, "net-calls"))
        self.run_ok(self.TO_TS + "press A\n" + self.shows(page=0, line="Connected", rows=1, frows=0) + "snap connected\npress X\n"
                    "sleep 100\nsnap ask\npress B\npress X\npress A\n" +
                    self.shows(page=0, line="Not signed in", rows=1, frows=0, link=1) + "snap signed-out\n")
        calls = self.net_calls()
        self.assertIn("ppts logout", calls)
        self.assertNotIn("ppts login", calls[:calls.index("ppts logout")])  # signed in: no link asked for
        self.assertIn("ppts login", calls[calls.index("ppts logout"):])  # then a new one
        self.keep("connected", "126-tailscale-connected")
        self.keep("ask", "127-tailscale-sign-out")
        self.assertNotEqual(self.pixels("connected"), self.pixels("ask"))

    def test_tailscale_waiting_for_approval_and_failures(self):
        self.ts_running("NeedsMachineAuth")
        self.run_ok(self.TO_TS + "press A\n" + self.shows(page=0, line="Waiting for approval", rows=1, frows=0) + "snap waiting\n")
        self.keep("waiting", "128-tailscale-waiting")
        for f in ("pid", "summary"):
            os.remove(os.path.join(self.runs["ppts"], f))
        self.put("state", "failed\n", self.runs["ppts"])
        for error, line in (("no_games", "Card not ready"), ("exited", "Failed to start Tailscale")):
            self.put("error", error + "\n", self.runs["ppts"])
            self.run_ok(self.TO_TS + "press A\n" + self.shows(page=0, line=line, rows=1, frows=0))
        self.put("state", "pending\n", self.runs["ppts"])  # a game held its start
        self.run_ok(self.TO_TS + "press A\n" + self.shows(page=0, line="Starting...", rows=1, frows=0))

    def test_syncthing_main_screen_rows_and_sync_now(self):
        self.sync_running(folders=[("paperplane-saves", "1", "Saves", "Saves")], offers=[("roms", MAC, "Roms-GBA", "MacBook")],
                          devices=[(MAC, "1", "MacBook")])
        self.run_ok(self.TO_SYNC + "press A\n" + self.shows(frows=4, drows=1) + "snap main\npress DOWN\npress A\n" +
                    self.shows(line="Syncing...", frows=4, drows=1) + "snap syncing\n" + self.shows(frows=4, drows=1),
                    env={"FAKE_SCAN_S": "1"})
        self.assertIn("ppsync scan sync_now", self.net_calls())
        self.keep("main", "129-syncthing")
        self.keep("syncing", "130-syncthing-syncing")
        # Off: the rows go; the switch saved.
        self.run_ok(self.TO_SYNC + "press A\n" + self.shows(frows=4, drows=1) + "press LEFT\n" +
                    self.shows(on=0, line="", rows=1, frows=4, drows=1) + "snap off\n")
        self.assertIn("ppsync off", self.net_calls())
        self.keep("off", "131-syncthing-off")
        for word, line in (("nodevices", "No devices"), ("notconnected", "Not connected")):
            self.sync_running(status=word)
            self.run_ok(self.TO_SYNC + "press A\n" + self.shows(line=line))

    def test_folders_switch_accept_and_decline(self):
        offers = [("roms", MAC, "Roms-GBA", "MacBook"), ("pics", MAC, "Pictures", "MacBook")]
        dev = [(MAC, "1", "MacBook")]
        saves, states, roms = ("paperplane-saves", "1", "Saves", "Saves"), ("paperplane-states", "1", "States", "States"), \
            ("roms", "1", "Roms-GBA", "Roms-GBA")
        pid = self.sync_running(folders=[saves], offers=offers, devices=dev)
        # After each change, what ppsync would write.
        self.put("after-usual", sync_screen(pid, folders=[saves, states], offers=offers, devices=dev))
        self.put("after-accept", sync_screen(pid, folders=[saves, states, roms], offers=offers[1:], devices=dev))
        self.put("after-decline", sync_screen(pid, folders=[saves, states, roms], devices=dev))
        # Saves, States, Screenshots, then the offers by label: Pictures, Roms-GBA; once accepted, Roms-GBA among the
        # folders.
        r = self.run_ok(self.TO_SYNC + "press A\n" + self.shows(frows=5, drows=1) + "press DOWN\npress DOWN\nsnap folders-row\npress A\n" +
                        self.shows(page=2, frows=5, drows=1) + "snap folders\npress DOWN\npress RIGHT\nsnap states-on\n" +
                        self.shows(page=2, frows=5, drows=1, act=1) + self.shows(page=2, frows=5, drows=1) +
                        "press DOWN\npress DOWN\npress DOWN\nsnap offer\npress A\nsleep 100\nsnap accept-ask\npress A\n" +
                        self.shows(page=2, frows=5, drows=1, act=1) + self.shows(page=2, frows=5, drows=1) +
                        "press Y\n" + self.shows(page=2, frows=4, drows=1, act=1) + self.shows(page=2, frows=4, drows=1) +
                        "snap after\npress B\n" + self.shows(frows=4, drows=1))
        calls = self.net_calls()
        self.assertIn("ppsync act usual States", calls)
        self.assertIn(f"ppsync act accept roms {MAC}", calls)
        self.assertIn(f"ppsync act decline pics {MAC}", calls)
        self.assertIn("netapp_cmd app=ppsync word=act change=usual", r.stdout)
        self.assertNotIn(MAC, r.stdout + r.stderr)  # IDs and names never in the log
        self.assertNotIn("MacBook", r.stdout + r.stderr)
        for snap, png in (("folders", "132-syncthing-folders"), ("states-on", "133-syncthing-folder-on"),
                          ("accept-ask", "134-syncthing-accept"), ("after", "135-syncthing-folders-after")):
            self.keep(snap, png)
        self.assertNotEqual(self.pixels("offer"), self.pixels("accept-ask"))
        self.assertNotEqual(self.pixels("folders"), self.pixels("states-on"))  # the switch shows at once

    @linux(LINUX_SPAWN)
    def test_quick_changes_wait_their_turn(self):
        dev = [(MAC, "1", "MacBook")]
        pid = self.sync_running(folders=[("paperplane-saves", "1", "Saves", "Saves")], devices=dev)
        self.put("after-folder-off", sync_screen(pid, folders=[("paperplane-saves", "0", "Saves", "Saves")], devices=dev))
        # Saves off, then on, then States and Screenshots made, each before the last ended: all four, in order.
        self.run_ok(self.TO_SYNC + "press A\n" + self.shows(drows=1) + "press DOWN\npress DOWN\npress A\n" + self.shows(page=2, drows=1) +
                    "press LEFT\npress RIGHT\npress DOWN\npress A\npress DOWN\npress A\n" +
                    f"waitlines 4 {os.path.join(self.wrun, 'net-acts')}\n")
        self.assertEqual([c for c in self.net_calls() if c.startswith("ppsync act")],
                         ["ppsync act folder-off paperplane-saves", "ppsync act folder-on paperplane-saves", "ppsync act usual States",
                          "ppsync act usual Screenshots"])

    def test_devices_pair_forget_and_the_device_id(self):
        pid = self.sync_running(status="notconnected", devices=[(MAC, "0", "MacBook")], asking=[(PIXEL, "Pixel 8")])
        self.put("after-pair", sync_screen(pid, devices=[(MAC, "0", "MacBook"), (PIXEL, "1", "Pixel 8")]))
        self.put("after-forget", sync_screen(pid, devices=[(PIXEL, "1", "Pixel 8")]))
        r = self.run_ok(self.TO_SYNC + "press A\n" + self.shows(line="Not connected", drows=2) + "press DOWN\npress DOWN\npress DOWN\n"
                        "snap devices-row\npress A\n" + self.shows(page=3, line="Not connected", drows=2) + "snap devices\npress DOWN\n"
                        "press A\nsleep 100\nsnap pair-ask\npress A\n" + self.shows(page=3, drows=2, act=1, line="Not connected") +
                        self.shows(page=3, drows=2) + "press UP\npress Y\nsleep 100\nsnap forget-ask\npress A\n" +
                        self.shows(page=3, drows=1, act=1) + self.shows(page=3, drows=1) + "press X\n" +
                        self.shows(page=4, rows=1, drows=1) + "snap device-id\npress B\n" + self.shows(page=3, drows=1))
        calls = self.net_calls()
        self.assertIn(f"ppsync act pair {PIXEL}", calls)
        self.assertIn(f"ppsync act forget {MAC}", calls)
        for snap, png in (("devices", "136-syncthing-devices"), ("pair-ask", "137-syncthing-pair"),
                          ("forget-ask", "138-syncthing-forget"), ("device-id", "139-syncthing-device-id")):
            self.keep(snap, png)
        texts = qr_texts(os.path.join(FRAMES, "139-syncthing-device-id.png"))
        if texts is not None:
            self.assertEqual(texts, [ME])
        self.assertNotIn(PIXEL, r.stdout + r.stderr)

    def test_no_devices_says_so(self):
        self.sync_running(status="nodevices")
        self.run_ok(self.TO_SYNC + "press A\n" + self.shows(line="No devices") + "press DOWN\npress DOWN\npress DOWN\npress A\n" +
                    self.shows(page=3, line="No devices") + "snap none\n")
        self.keep("none", "140-syncthing-no-devices")

    def test_web_page_and_wifi_off(self):
        self.sync_running(devices=[(MAC, "1", "MacBook")])
        r = self.run_ok(self.TO_SYNC + "press A\n" + self.shows(drows=1) + "press UP\npress A\n" + self.shows(page=5, rows=1, drows=1) +
                        "snap web\n")
        self.keep("web", "141-syncthing-web-page")
        texts = qr_texts(os.path.join(FRAMES, "141-syncthing-web-page.png"))
        if texts is not None:
            self.assertEqual(texts, ["https://192.0.2.20:8384"])
        self.assertNotIn("192.0.2.20", r.stdout + r.stderr)
        # The password while it is the first start's; once changed on the web page, no Password row.
        self.assertRegex(r.stdout, r"netapp_screen_host page=5 .* password=1\n")
        self.sync_running(devices=[(MAC, "1", "MacBook")], default_password=False)
        r = self.run_ok(self.TO_SYNC + "press A\n" + self.shows(drows=1) + "press UP\npress A\n" + self.shows(page=5, rows=1, drows=1) +
                        "snap web-changed\n")
        self.keep("web-changed", "141-syncthing-web-page-changed")
        self.assertRegex(r.stdout, r"netapp_screen_host page=5 .* password=0\n")
        self.assertNotRegex(r.stdout, r"netapp_screen_host page=5 .* password=1")
        # Without Wi-Fi: the Syncthing screen says so, its rows hidden, and A opens the Wi-Fi screen.
        self.state(wifi="on", link="SCANNING")
        self.run_ok(self.TO_SYNC + "press A\n" + self.shows(line="Wi-Fi not connected", rows=1, drows=1) + "snap no-wifi\npress A\n"
                    "waitlog wifi_screen\n")
        self.keep("no-wifi", "142-syncthing-no-wifi")

    def test_a_page_closes_when_syncthing_stops(self):
        self.sync_running(folders=[("paperplane-saves", "1", "Saves", "Saves")], devices=[(MAC, "1", "MacBook")])
        # Folders open; a change's stand-in then leaves the files of a Syncthing that stopped (as at a Wi-Fi drop): back
        # on the Syncthing screen, which says what it waits for.
        self.put("hook-folder-off", f"#!/bin/sh\nrm -f '{self.runs['ppsync']}/pid'\necho off >'{self.runs['ppsync']}/state'\n")
        os.chmod(os.path.join(self.fake, "hook-folder-off"), 0o755)
        self.run_ok(self.TO_SYNC + "press A\n" + self.shows(drows=1) + "press DOWN\npress DOWN\npress A\n" + self.shows(page=2, drows=1) +
                    "press LEFT\n" + self.shows(line="Starting...", rows=1, frows=3, drows=0))


FAKE_SCRAPE = r"""#!/bin/sh
# Stand-in pp-scrape (src/scrape/pp_scrape.c): what the menu asks of it, in $PP_SCRAPE_RUN/calls (never the password:
# its length); signin as FAKE_SCR_SIGNIN says (ok by default); start writes the state file FAKE_SCR_STATE names and runs
# until the test makes $PP_SCRAPE_RUN/end (then done, or the state file FAKE_SCR_END names), or a SIGTERM (kept) or
# SIGUSR1 (Stop) ends it.
run=$PP_SCRAPE_RUN
mkdir -p "$run"
case $1 in
  --has-key) [ -n "$FAKE_SCR_NOKEY" ] && exit 3; exit 0 ;;
  signin)
    IFS= read -r user; IFS= read -r pass
    echo "signin args=$# user=$user pass_len=${#pass}" >>"$run/calls"
    r=${FAKE_SCR_SIGNIN:-ok}
    if [ "$r" = ok ]; then
      mkdir -p "$PAPERPLANE_GAMES/PaperPlane/accounts"
      printf 'user=%s\npassword=%s\n' "$user" "$pass" >"$PAPERPLANE_GAMES/PaperPlane/accounts/screenscraper.txt"
    fi
    printf 'result=%s\ntoday=12\nmax=20000\n' "$r" >"$run/signin"
    exit 0 ;;
  start)
    echo "start $*" >>"$run/calls"
    trap 'echo term >>"$run/calls"; printf "state=stopped\n" >"$run/state"; exit 0' TERM
    trap 'echo usr1 >>"$run/calls"; rm -f "$PAPERPLANE_GAMES/PaperPlane/scraper/run/job.txt"; printf "state=stopped\n" >"$run/state"; exit 0' USR1
    cp "${FAKE_SCR_STATE:-/dev/null}" "$run/state.new" && mv "$run/state.new" "$run/state"
    echo $$ >"$run/pid"
    while [ ! -e "$run/end" ]; do sleep 0.02; done
    if [ -n "$FAKE_SCR_END" ]; then cp "$FAKE_SCR_END" "$run/state"; exit 1; fi
    printf 'state=done\ndone=2\ntotal=2\nfound=2\ngen=1\nchanged=GBA\n' >"$run/state"
    echo done >>"$run/calls"
    exit 0 ;;
esac
exit 64
"""

# A game that writes the state letter (ps: T stopped) of the stand-in scraper's run while it runs (looked at until it
# shows T, at most 5 s), then quits.
FAKE_RA_SCR_WATCH = r"""#!/bin/sh
p=$(cat "$PP_SCRAPE_RUN/pid")
i=0; while [ "$(ps -o stat= -p "$p" | cut -c1)" != T ] && [ $i -lt 250 ]; do sleep 0.02; i=$((i + 1)); done
ps -o stat= -p "$p" | cut -c1 >"$PAPERPLANE_RUN/watched"
exit 0
"""

SCR_RUNNING = ("state=running\nreason=\nsystem=GBA\nname=Metroid Fusion (USA)\ndone=14\ntotal=150\nfound=12\nnotfound=1\n"
               "failed=1\ntoday=120\nmax=20000\ngen=3\nchanged=GBA\n")
# From the systems page: Settings, its last tab (Apps) by L1, File transfer's row absent here: Scraper is the second row.
SCR_OPEN = "press START\npress L1\npress DOWN\npress A\nwaitlog scraper_screen open\n"
# Screen off after 15 s, sleep 60 s after that; the idle clock moves at the script's idle lines only (PP_FAKE_IDLE).
SCR_IDLE_SETTINGS = "screen_off_s=15\nsleep_after_s=60\n"
SCR_IDLE_ENV = {"PP_FAKE_IDLE": "1", "PP_FAKE_SLEEP": "1"}


def scr_start_back(run=2):
    """A run started (the screen showing its state: 2 running, 3 waiting), then back to the systems page."""
    return SCR_OPEN + f"press UP\npress A\nwaitlog run={run}\npress B\nwaitlog scraper_screen close\npress B\nwait\n"


class TestScraper(WifiCase):
    """The scraper as the menu runs it (src/features/scraper.h, scraper_screen.h) with a stand-in pp-scrape
    (FAKE_SCRAPE): the row, sign-in on the keyboard (the password only on the program's standard input), a run and its
    progress, Stop, the background's count and notice, the holds for a game and the battery, no sleep of its own while
    a run goes on, the menu's exit."""

    def setUp(self):
        super().setUp()
        self.srun = os.path.join(self.tmp, "ppscrape-run")
        os.makedirs(self.srun)
        exec_cache.install(os.path.join(self.tmp, "pp-scrape"), FAKE_SCRAPE)
        self.state_file = os.path.join(self.tmp, "scr-state")
        with open(self.state_file, "w") as fh:
            fh.write(SCR_RUNNING)
        self.env.update(PP_SCRAPE=os.path.join(self.tmp, "pp-scrape"), PP_SCRAPE_RUN=self.srun, FAKE_SCR_STATE=self.state_file)
        self.state(wifi="on", link="COMPLETED", ssid_hex=hx("Home"), ip="192.0.2.20/24", connected="1")
        self.settings_txt = os.path.join(self.games, "PaperPlane", "scraper", "settings.txt")

    def account(self):
        touch(os.path.join(self.games, "PaperPlane", "accounts", "screenscraper.txt"), b"user=tester\npassword=pw\n")

    def scr_calls(self):
        p = os.path.join(self.srun, "calls")
        if not os.path.exists(p):
            return []
        with open(p) as fh:
            return fh.read().splitlines()

    def test_the_row_needs_wifi_and_a_key(self):
        r = self.go("waitall\npress START\nquit\n")
        rows = settings_rows(r.stdout)
        self.assertEqual(rows[rows.index("tab-apps"):rows.index("tab-apps") + 3], ["tab-apps", "files", "scraper"])
        self.assertIn("scraper available=1", r.stdout)
        r = self.go("waitall\npress START\nquit\n", env={"FAKE_SCR_NOKEY": "1"})
        self.assertNotIn("scraper", settings_rows(r.stdout))
        r = self.go("waitall\npress START\nquit\n", env={"PP_PPWIFI_CONF": os.path.join(self.tmp, "none.conf")})
        self.assertNotIn("scraper", settings_rows(r.stdout))
        self.assertEqual(self.scr_calls(), [])  # nothing but --has-key ran, once a start

    def test_nothing_before_settings(self):
        r = self.go("waitall\nsnap home\nquit\n")
        self.assertNotIn(" scraper ", r.stdout)
        self.assertFalse(os.path.exists(os.path.join(self.games, "PaperPlane", "scraper")))

    def test_new_names_keep_the_selected_game(self):
        """A scrape's names sort the list anew: the cursor is on the game it was on, one that moves to the end."""
        self.account()
        gba = os.path.join(self.games, "Roms", "gba")
        for f, _ in NAMED:
            touch(os.path.join(gba, f), b"rom")
        new = os.path.join(self.tmp, "new.xml")
        touch(new, names_xml(NAMED))
        r = self.go("waitall\n" + scr_start_back() + "press A\nwait\n" + "press DOWN\n" * 4 + "snap before\npress B\n"  # mm.gba
                    f"run cp {shlex.quote(new)} {shlex.quote(os.path.join(gba, 'gamelist.xml'))}\n"
                    f"run touch {shlex.quote(os.path.join(self.srun, 'end'))}\nwaitlog files_lists renewed=\nwaitall\n"
                    "press A\nwait\nsnap after\npress A\nwaitlog menu_back\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("names system=GBA state=made names=5", r.stdout)
        self.assertIn("rom=" + os.path.join(gba, "mm.gba"), r.stdout)
        self.keep("after", "78-names-after-a-scrape")

    def test_sign_in_on_the_keyboard(self):
        r = self.go("waitall\n" + SCR_OPEN + "waitlog page=2 sel=0 form=0 signed_in=0\nsnap form\n" + CHV_TYPE +
                    "snap filled\npress A\nwaitlog page=0 sel=0 form=0 signed_in=1\nsnap signed-in\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.scr_calls(), ["signin args=1 user=q pass_len=2"])
        self.assertIn("scraper sign_in result=ok", r.stdout)
        self.assertNotIn("qq", r.stdout.replace(self.tmp, ""))  # its random name may have them
        with open(os.path.join(self.games, "PaperPlane", "accounts", "screenscraper.txt")) as fh:
            self.assertEqual(fh.read(), "user=q\npassword=qq\n")
        self.keep("form", "scraper-form")
        self.keep("signed-in", "scraper-signed-in")

    def test_wrong_password_says_so(self):
        """What was typed stays in the form: Sign in asks again with it. B goes back to Settings."""
        r = self.go("waitall\n" + SCR_OPEN + CHV_TYPE + "press A\nwaitlog msg=Wrong username or password\nsnap wrong\n"
                    "press A\nwaitcount 2 msg=Wrong username or password\npress B\n"
                    "waitlog scraper_screen close\nquit\n", env={"FAKE_SCR_SIGNIN": "wrong"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(self.scr_calls(), ["signin args=1 user=q pass_len=2"] * 2)
        self.assertIn("page=2 sel=2 form=0 signed_in=0", r.stdout.split("msg=Wrong")[0].rsplit("\n", 1)[-1])
        self.assertFalse(os.path.exists(os.path.join(self.games, "PaperPlane", "accounts", "screenscraper.txt")))

    def test_the_form_is_retroachievements_form(self):
        """The two screens' sign-in forms, empty and filled in: the same but for the title."""
        exec_cache.install(os.path.join(self.tmp, "pp-raproxy"), FAKE_RAPROXY)
        self.env.update(PP_RAPROXY=os.path.join(self.tmp, "pp-raproxy"), PP_RAPROXY_RUN=self.srun)
        r = self.go("waitall\n" + SCR_OPEN + "snap scr-empty\n" + CHV_TYPE + "snap scr-filled\npress B\n"
                    "waitlog scraper_screen close\npress DOWN\npress A\nwaitlog cheevos_screen open\nsnap chv-empty\n" + CHV_TYPE +
                    "snap chv-filled\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        title = 48 * 720 * 4
        for what in ("empty", "filled"):
            scr, chv = self.pixels("scr-" + what), self.pixels("chv-" + what)
            self.assertEqual(scr[title:], chv[title:], what)
            self.assertNotEqual(scr[:title], chv[:title], what)

    def test_signed_in_the_form_has_the_name(self):
        """A on Account signed in: the name filled in, so Sign in goes to the password; B keeps the account."""
        self.account()
        r = self.go("waitall\n" + SCR_OPEN + "waitlog signed_in=1\npress A\npress UP\npress A\nwaitlog page=2 sel=1 form=2\npress A\n"
                    "press START\npress A\nwaitlog page=0 sel=0 form=0 signed_in=1\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(self.scr_calls(), ["signin args=1 user=tester pass_len=1"])

    def test_sign_out(self):
        self.account()
        r = self.go("waitall\n" + SCR_OPEN.replace("press A\n", "snap row\npress A\n") + "waitlog signed_in=1\npress X\n"
                    "waitlog scraper_screen close\nsnap out\npress A\nwaitlog page=2 sel=0 form=0 signed_in=0\npress B\n"
                    "waitcount 2 scraper_screen close\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(self.pixels("out"), self.pixels("row"))  # Settings, on the Scraper row
        self.assertFalse(os.path.exists(os.path.join(self.games, "PaperPlane", "accounts", "screenscraper.txt")))

    def test_signed_out_without_wifi_the_form_opens_the_wifi_screen(self):
        self.state(wifi="on", link="SCANNING", connected="0")
        r = self.go("waitall\n" + SCR_OPEN + "waitlog page=2 sel=0 form=0 signed_in=0\npress A\nwaitlog wifi_screen open\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(self.scr_calls(), [])

    def test_start_without_wifi_opens_the_wifi_screen(self):
        self.account()
        self.state(wifi="on", link="SCANNING", connected="0")
        r = self.go("waitall\n" + SCR_OPEN + "press UP\npress A\nwaitlog wifi_screen open\nquit\n")
        self.assertEqual(self.scr_calls(), [])

    def test_choices_saved_and_a_run_with_its_progress_then_stop(self):
        self.account()
        # Screenshot on (row 4), Region to Europe (row 12: two to the right), then Start (the last row, Up from the first)
        r = self.go("waitall\n" + SCR_OPEN + "press DOWN\n" * 4 + "press RIGHT\n" + "press DOWN\n" * 8 +
                    "press RIGHT\npress RIGHT\npress DOWN\npress A\nwaitlog run=2 reason= done=14 total=150\nsnap progress\n"
                    "press X\nwaitlog ask=1\nsnap ask\npress A\nwaitlog run=5\nsnap stopped\npress B\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.scr_calls()[:2], [f"start start --lang en --top {self.games}", "usr1"])
        self.assertNotIn("Metroid", r.stdout)  # the game under way is shown, never logged
        with open(self.settings_txt) as fh:
            self.assertEqual(fh.read(), "boxart=on\nbox3d=off\nscreenshot=on\ntitle=off\nlogo=off\nlabel=on\nvideo=off\nrating=on\nsynopsis=on\n"
                                        "overwrite=off\nregion=eu\nsystems=all\n")
        self.keep("progress", "scraper-progress")
        self.keep("ask", "scraper-stop")

    def test_background_count_then_the_notice(self):
        self.account()
        end = os.path.join(self.srun, "end")
        r = self.go("waitall\n" + SCR_OPEN + "press UP\npress A\nwaitlog run=2\npress B\nwaitlog scraper_screen close\npress B\n"
                    "wait\nsnap home\nrun touch " + end + "\nwaitlog scraper notice done\nsnap notice\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("done", self.scr_calls())
        self.keep("home", "scraper-background")
        self.keep("notice", "scraper-done-notice")
        # the count left of the clock in the title bar (status colour) on the first, none once the run has ended
        self.assertNotEqual(self.pixels("home"), self.pixels("notice"))

    @linux(LINUX_PROC)
    def test_held_for_a_game(self):
        self.account()
        exec_cache.install(os.path.join(self.run_dir, "fake-ra"), FAKE_RA_SCR_WATCH)
        r = self.go("waitall\n" + SCR_OPEN + "press UP\npress A\nwaitlog run=2\npress B\npress B\nwait\npress A\nwait\npress A\n"
                    "waitlog menu_back\nwaitlog scraper release\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        with open(os.path.join(self.run_dir, "watched")) as fh:
            self.assertEqual(fh.read().strip(), "T")
        out = r.stdout
        # held from the launch (after its line, as Tailscale and Syncthing) to the menu's return
        self.assertLess(out.index(" game_launch"), out.index(" scraper hold why=1"))
        self.assertLess(out.index(" scraper hold why=1"), out.index(" menu_back"))
        self.assertLess(out.index(" menu_back"), out.index(" scraper release"))

    def test_held_while_the_battery_is_low(self):
        self.account()
        battery(self.sysfs, 10, "Discharging")
        ch = change(os.path.join(self.tmp, "plug.sh"), battery_files(self.sysfs, 10, "Charging", ac=1))
        r = self.go("waitall\n" + SCR_OPEN + "press UP\npress A\nwaitlog scraper hold why=4\nwaitlog reason=battery\n"
                    "snap low\n" + ch + "waitlog scraper release battery=10 plugged=1\nwaitlog scraper awake=1\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.keep("low", "scraper-low-battery")
        # a run the battery holds does not keep the device awake
        self.assertLess(r.stdout.index("scraper release battery=10"), r.stdout.index("scraper awake=1"))

    def to_state(self, name, text):
        """A script line that replaces the run's state file with text, as pp-scrape does."""
        src = os.path.join(self.tmp, name)
        with open(src, "w") as fh:
            fh.write(text)
        dst = os.path.join(self.srun, "state")
        sh = os.path.join(self.tmp, name + ".sh")
        with open(sh, "w") as fh:
            fh.write(f"cp {shlex.quote(src)} {shlex.quote(dst + '.new')} && mv {shlex.quote(dst + '.new')} {shlex.quote(dst)}\n")
        return f"run sh {shlex.quote(sh)}\n"

    def test_no_sleep_of_its_own_while_a_run_goes_on(self):
        """While a run goes on the screen goes off as usual but the device does not sleep on its own, so Wi-Fi stays up;
        from the run's end Sleep delay counts again: the sleep 60 s after it, not at once."""
        self.account()
        settings_file(self.games, SCR_IDLE_SETTINGS)
        end = os.path.join(self.srun, "end")
        r = self.go("waitall\n" + scr_start_back() + "waitcount 1 scraper awake=1\nidle 15\nwaitlog screen_off after_s=15\n"
                    "idle 900\nrun touch " + shlex.quote(end) + "\nwaitlog scraper awake=0 why=ended\nidle 59\nidle 1\n"
                    "waitlog sleep_enter reason=idle\nquit\n", env=SCR_IDLE_ENV)
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout
        self.assertIn("done", self.scr_calls())
        self.assertLess(out.index("scraper awake=1"), out.index("screen_off after_s=15"))
        self.assertLess(out.index("scraper awake=0 why=ended"), out.index("sleep_enter"))
        self.assertLess(out.index("note host idle 1\n"), out.index("sleep_enter reason=idle"))

    def test_a_run_that_stopped_in_the_background_says_why(self):
        """The Scraper screen opened after it: the reason until the first key, and Resume."""
        self.account()
        touch(os.path.join(self.games, "PaperPlane", "scraper", "run", "job.txt"), b"pp-scrape-job 1\n")
        end = os.path.join(self.srun, "end")
        stopped = os.path.join(self.tmp, "stopped")
        for reason, text in (("noconn", "No connection"), ("down", "ScreenScraper is down"), ("busy", "ScreenScraper is busy"),
                             ("daily", "Daily limit reached"), ("clock", "Clock not set")):
            with self.subTest(reason=reason):
                with open(stopped, "w") as fh:
                    fh.write(SCR_RUNNING.replace("state=running\nreason=", "state=failed\nreason=" + reason))
                r = self.go("waitall\n" + scr_start_back() + "run touch " + shlex.quote(end) + "\n"
                            f"waitlog scraper end run=6 reason={reason}\n" + SCR_OPEN + f"waitlog job=1 run=6 reason={reason} done=14 total=150 ask=0 msg={text}\n"
                            "press DOWN\nwaitlog sel=1\nquit\n", env={"FAKE_SCR_END": stopped})
                os.remove(end)
                self.assertEqual(r.returncode, 0, r.stderr)
                last = [line for line in r.stdout.splitlines() if "scraper_screen_host" in line][-1]
                self.assertTrue(last.endswith("msg="), last)

    def test_resume_offered_after_a_cut_run_and_the_exit_keeps_the_job(self):
        self.account()
        touch(os.path.join(self.games, "PaperPlane", "scraper", "run", "job.txt"), b"pp-scrape-job 1\n")
        r = self.go("waitall\n" + SCR_OPEN + "waitlog job=1\npress UP\nsnap resume\npress A\nwaitlog run=2\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("scraper end_run", r.stdout)
        self.keep("resume", "scraper-resume")

    def test_systems_page(self):
        self.account()
        for s in ("NES", "SNES"):
            touch(os.path.join(self.games, "Roms", folder_of(s), "G." + SYSTEMS[s]))
        r = self.go("waitall\n" + SCR_OPEN + "press DOWN\npress A\nwaitlog page=1\nsnap all\npress A\nsnap one-off\npress B\n"
                    "press B\nwaitlog scraper_screen close\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        with open(self.settings_txt) as fh:
            line = [l for l in fh.read().splitlines() if l.startswith("systems=")][0]
        chosen = line.split("=", 1)[1].split(",")
        self.assertEqual(len(chosen), 2, line)  # one of the three left out
        self.assertTrue(set(chosen) <= {"GBA", "NES", "SNES"})
        self.keep("all", "scraper-systems")

    def test_systems_page_in_focus_mode(self):
        """Single system mode on the NES: the Scraper's systems page still lists every system with games, as with Off."""
        self.account()
        for s in ("NES", "SNES"):
            touch(os.path.join(self.games, "Roms", folder_of(s), "G." + SYSTEMS[s]))
        script = "waitall\n" + SCR_OPEN + "press DOWN\npress A\nwaitlog page=1\nsnap {0}\nquit\n"
        settings_file(self.games, "focus=NES\n")
        r = self.go(script.format("focused"))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn(" systems_ready count=1 ", r.stdout)
        settings_file(self.games, "focus=off\n")
        r = self.go(script.format("off"))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.pixels("focused"), self.pixels("off"))


class TestScraperAwake(WifiCase):
    """A real run (out/host/pp-scrape-host) against the stand-in ScreenScraper (tests/scrape/fake_screenscraper.py),
    kept under way by the stand-in's hold until the script lets it go: no sleep of its own while it goes on, the screen
    off as usual, and the sleep Sleep delay after the run's end."""

    @classmethod
    def setUpClass(cls):
        from test_scrape import Server
        cls.server = Server()

    @classmethod
    def tearDownClass(cls):
        cls.server.stop()

    def test_awake_until_the_run_ends(self):
        import test_scrape
        data = b"a gba game" * 100
        touch(os.path.join(self.games, "Roms", "gba", "Real.gba"), data)
        touch(os.path.join(self.games, "PaperPlane", "accounts", "screenscraper.txt"),
              f"user={test_scrape.USER}\npassword={test_scrape.PASSWORD}\n".encode())
        self.server.world(games=[test_scrape.game(7, test_scrape.GBA, data, "Real.gba")], hold="go")
        settings_file(self.games, SCR_IDLE_SETTINGS)
        self.state(wifi="on", link="COMPLETED", ssid_hex=hx("Home"), ip="192.0.2.20/24", connected="1")
        touch(os.path.join(self.wrun, "lease"))
        net = os.path.join(self.tmp, "ppnet")
        touch(os.path.join(net, "clock"))
        srun = os.path.join(self.tmp, "ppscrape-run")
        env = dict(SCR_IDLE_ENV, PP_SCRAPE=test_scrape.BIN, PP_SCRAPE_RUN=srun, PP_PPNET_RUN=net,
                   PP_CURL=shutil.which("curl") or "/usr/bin/curl", PP_SS_API=f"https://{self.server.host}/api2/",
                   PP_SS_CACERT=os.path.join(self.server.dir, "ca.pem"), PP_SS_HOST=self.server.host,
                   PP_SCRAPE_TEST_PACE_MS="0", PP_SCRAPE_TEST_SCALE="1000",
                   PP_PAPERPLANE_RELEASE=os.path.join(self.tmp, "release"))
        go = os.path.join(self.server.dir, "go")
        r = self.go("waitall\n" + scr_start_back() + "waitcount 1 scraper awake=1\nidle 15\nwaitlog screen_off after_s=15\n"
                    "idle 900\nrun touch " + shlex.quote(go) + "\nwaitlog scraper awake=0 why=ended\nidle 59\nidle 1\n"
                    "waitlog sleep_enter reason=idle\nquit\n", env=env)
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout
        self.assertLess(out.index("scraper awake=1"), out.index("screen_off after_s=15"))
        self.assertLess(out.index("scraper awake=0 why=ended"), out.index("sleep_enter"))
        self.assertLess(out.index("note host idle 1\n"), out.index("sleep_enter reason=idle"))
        with open(os.path.join(self.games, "Roms", "gba", "gamelist.xml"), encoding="utf-8") as fh:
            self.assertIn("Game 7", fh.read())
FAKE_RAPROXY = r"""#!/bin/sh
# Stand-in pp-raproxy (src/raproxy/pp_raproxy.c): what the menu asks of it, in $PP_RAPROXY_RUN/calls (never the
# password: its length). login as FAKE_CHV_LOGIN says (ok by default; "wait": until it is killed); serve says it has its
# socket and runs until SIGTERM; flush ends with FAKE_CHV_FLUSH (0 by default, the queue then gone).
run=$PP_RAPROXY_RUN
mkdir -p "$run"
case $1 in
  login)
    IFS= read -r user; IFS= read -r pass
    echo "login args=$# user=$user pass_len=${#pass}" >>"$run/calls"
    r=${FAKE_CHV_LOGIN:-ok}
    [ "$r" = wait ] && { echo $$ >"$run/login-pid"; exec sleep 60; }
    if [ "$r" = ok ]; then
      mkdir -p "$PAPERPLANE_GAMES/PaperPlane/accounts"
      printf 'user=Tester\ntoken=tok\n' >"$PAPERPLANE_GAMES/PaperPlane/accounts/retroachievements.txt"
    fi
    printf 'result=%s\n' "$r" >"$run/login"
    [ "$r" = ok ] ;;
  serve)
    trap 'echo term >>"$run/calls"; exit 0' TERM
    sock=no; [ -S /dev/fd/3 ] && sock=yes
    echo "serve $2 fd=$3 socket=$sock" >>"$run/calls"
    i=0; while [ $i -lt 1500 ]; do sleep 0.02; i=$((i + 1)); done ;;
  flush)
    echo flush >>"$run/calls"
    r=${FAKE_CHV_FLUSH:-0}
    [ "$r" = 0 ] && rm -rf "$PAPERPLANE_GAMES/PaperPlane/achievements/queue"
    exit "$r" ;;
esac
"""

# From the systems page: Settings, its last tab (Apps) by L1, RetroAchievements its second row (no Scraper here).
CHV_OPEN = "press START\npress L1\npress DOWN\npress A\nwaitlog cheevos_screen open\n"
CHV_TYPE = "press A\npress A\npress START\npress A\npress A\npress A\npress START\n"  # Username "q", Password "qq": on Sign in
CHV_GAME = "waitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n"


ROMM_BIN = os.path.join(ROOT, "out", "host", "pp-romm-host")
# From the systems page: Settings, Apps, the row after Files (no File transfer, scraper key or RetroAchievements here).
ROMM_OPEN = "press START\npress L1\npress DOWN\npress A\nwaitlog romm_screen open\n"


class TestRomM(WifiCase):
    """RomM's downloads in the menu (src/features/romm.h, romm_screen.h) with the real pp-romm (make romm-host) and a
    stand-in server (tests/romm/fake_romm.py): sign-in, the lists, a search, downloads into the lists, BIOS files, the
    holds, Stop and what is left after a restart."""

    def setUp(self):
        super().setUp()
        if not os.path.exists(ROMM_BIN):
            self.skipTest("make romm-host")
        self.server = test_romm.Server()
        self.addCleanup(self.server.stop)
        self.rrun = os.path.join(self.tmp, "ppromm-run")
        self.env.update(PP_ROMM=ROMM_BIN, PP_ROMM_RUN=self.rrun, PP_CURL=shutil.which("curl"), PP_ROMM_TEST_MDNS=self.server.mdns,
                        PP_ROMM_TEST_SCALE="50")
        self.state(wifi="on", link="COMPLETED", ssid_hex=hx("Home"), ip="192.0.2.20/24", connected="1")
        touch(os.path.join(self.wrun, "lease"))
        cover = test_romm.png(120, 160).hex()
        self.big = [{"id": 90, "name": "Big.iso", "size": 2000000}]
        self.world = dict(
            platforms=[test_romm.platform(1, "gba", name="Game Boy Advance", roms=3, bios=2),
                       test_romm.platform(2, "psp", name="PlayStation Portable", roms=1)],
            roms=[test_romm.rom(1, 1, "G.gba", "Golden Sun"), test_romm.rom(2, 1, "Metroid Fusion (USA).gba", "Metroid Fusion", cover="m.png"),
                  test_romm.rom(3, 1, "Odd.7z", "Odd"), test_romm.rom(9, 2, "Big.iso", "Big Game", self.big)],
            firmware=[dict(id=5, platform=1, name="GBA_BIOS.BIN", size=16384), dict(id=6, platform=1, name="gb_bios.bin", size=256)],
            covers={"m.png": cover}, slow={"f90": {"bytes": 4000, "s": 0.05}})
        self.server.world(**self.world)

    def account(self):
        touch(os.path.join(self.games, "PaperPlane", "accounts", "romm.txt"), f"url={self.server.url}\ntoken={test_romm.TOKEN}\n".encode())

    def queue(self):
        d = os.path.join(self.games, "PaperPlane", "romm", "queue")
        return sorted(os.listdir(d)) if os.path.isdir(d) else []

    def ok(self, script, **kw):
        r = self.go("waitall\n" + script + "quit\n", **kw)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotRegex(r.stderr, "gave up|not there after|Sanitizer")
        return r.stdout

    def test_the_row_needs_the_program_and_wifi(self):
        self.assertIn("romm", settings_rows(self.ok("press START\n")))
        self.assertNotIn("romm", settings_rows(self.ok("press START\n", env={"PP_ROMM": "/none"})))
        self.assertNotIn("romm", settings_rows(self.ok("press START\n", env={"PP_PPWIFI_CONF": "/none"})))
        self.assertFalse(os.path.exists(self.rrun))  # nothing ran

    def test_sign_in_form(self):
        out = self.ok(ROMM_OPEN + "waitlog page=1 sel=0 form=0 signed_in=0\nsnap form\n" + CHV_TYPE +
                      "snap typed\npress A\nwaitlog msg=No connection\nsnap refused\npress B\nwaitlog romm_screen close\n")
        self.keep("form", "romm-sign-in")
        self.keep("typed", "romm-sign-in-typed")
        self.assertIn("romm sign_in result=noconn", out)

    def test_a_game_into_its_list(self):
        self.account()
        out = self.ok(ROMM_OPEN + "waitlog page=0 sel=0 form=0 signed_in=1\nsnap main\npress DOWN\npress A\nwaitlog page=2 sel=0 form=0 signed_in=1 list=ok rows=2\n"
                      "snap systems\npress A\nwaitlog page=3 sel=0 form=0 signed_in=1 list=ok rows=3\nsnap games\npress A\n"  # on the card: nothing
                      "press DOWN\npress A\nwaitlog files_lists renewed=1\nwaitlog left=0 run=3 reason= done=1\nsnap after\npress B\npress B\npress B\n"
                      "waitlog romm_screen close\npress B\nwaitall\npress A\nwait\nsnap list\n")
        self.assertEqual(sorted(os.listdir(os.path.join(self.games, "Roms", "gba"))), ["G.gba", "Metroid Fusion (USA).gba", "boxart"])
        self.assertNotIn("Metroid", "".join(ln for ln in out.splitlines(True) if "romm" in ln))
        for n in ("main", "systems", "games", "after", "list"):
            self.keep(n, "romm-" + n)

    def test_search(self):
        self.account()
        self.ok(ROMM_OPEN + "press DOWN\npress A\nwaitlog list=ok rows=2\npress A\nwaitlog page=3 sel=0 form=0 signed_in=1 list=ok rows=3\n"
                "press X\nwaitlog page=4\nsnap keys\npress START\nwaitlog page=3\npress X\npress A\npress START\nwaitlog page=3 sel=0 form=0 signed_in=1 list=ok rows=0\n"
                "snap none\npress B\nwaitlog list=ok rows=3\npress B\nwaitcount 2 page=2 sel=0\n")
        self.keep("none", "romm-search-none")

    def test_bios_files(self):
        self.account()
        self.ok(ROMM_OPEN + "press DOWN\npress DOWN\npress A\nwaitlog page=5 sel=0 form=0 signed_in=1 list=ok rows=2\nsnap bios\npress X\n"
                "waitlog left=0 run=3 reason= done=2\nsnap done\n")
        self.assertEqual(sorted(os.listdir(os.path.join(self.games, "Bios"))), ["amiga", "gb_bios.bin", "gba_bios.bin"])
        self.keep("bios", "romm-bios")
        self.keep("done", "romm-bios-done")

    BIG = ROMM_OPEN + "press DOWN\npress A\nwaitlog list=ok rows=2\npress DOWN\npress A\nwaitlog list=ok rows=1\npress A\nwaitlog run=1\n"

    def test_in_the_background_then_stopped(self):
        self.account()
        self.ok(self.BIG + "press B\npress B\npress DOWN\npress DOWN\npress A\nwaitlog page=6\nsleep 1200\nsnap progress\npress B\npress B\n"
                "waitlog romm_screen close\npress B\nsnap home\n"
                "press START\npress L1\npress DOWN\npress A\nwaitcount 2 romm_screen open\npress UP\npress UP\npress A\nwaitcount 2 page=6\npress X\nsnap ask\npress A\n"
                "waitlog romm end run=4\nwaitlog left=0 run=4\nsnap stopped\n")
        self.assertEqual(self.queue(), [])
        self.assertFalse(os.path.exists(os.path.join(self.games, "Roms", "psp", "Big.iso")))
        for n in ("progress", "home", "ask"):
            self.keep(n, "romm-" + n)

    def test_cancelled_from_its_row(self):
        self.account()
        self.ok(self.BIG + "press A\nwaitlog romm end run=3\nwaitlog left=0 run=3 reason= done=0\n")
        self.assertEqual(self.queue(), [])

    def test_what_is_left_goes_on_after_a_restart(self):
        self.account()
        self.ok(self.BIG)  # the menu's exit
        self.assertEqual(self.queue(), ["g9"])
        self.server.world(**dict(self.world, slow={}))
        self.ok(ROMM_OPEN + "waitlog left=1\npress DOWN\npress DOWN\npress DOWN\npress A\nwaitlog page=6\nsnap left\npress A\nwaitlog left=0 run=3\nsnap done\n")
        self.assertEqual(os.path.getsize(os.path.join(self.games, "Roms", "psp", "Big.iso")), 2000000)
        self.keep("done", "romm-downloads-done")

    def test_held_for_a_game(self):
        self.account()
        out = self.ok(self.BIG + "press B\npress B\npress B\npress B\nwait\npress A\nwait\npress A\nwaitlog menu_back\nwaitlog romm release\n")
        self.assertLess(out.index(" game_launch"), out.index(" romm hold why=1"))
        self.assertLess(out.index(" romm hold why=1"), out.index(" menu_back"))

    def test_without_wifi(self):
        self.account()
        self.state(wifi="on", link="SCANNING")
        self.ok(ROMM_OPEN + "press DOWN\npress A\nwaitlog wifi_screen\n")

    def test_a_server_that_is_gone(self):
        touch(os.path.join(self.games, "PaperPlane", "accounts", "romm.txt"), b"url=http://127.0.0.1:1\ntoken=x\n")
        self.ok(ROMM_OPEN + "press DOWN\npress A\nwaitlog list=noconn\nsnap gone\n")
        self.keep("gone", "romm-no-connection")


class TestCheevos(WifiCase):
    """RetroAchievements in the menu (src/features/cheevos.h, cheevos_screen.h) with a stand-in pp-raproxy
    (FAKE_RAPROXY): the row, the login on the keyboard (the password only on the program's standard input), the
    switches and their questions, Sign out, what each game gets, fresh starts in Hardcore mode, the unlocks waiting."""

    def setUp(self):
        super().setUp()
        self.rrun = os.path.join(self.tmp, "ppraproxy-run")
        os.makedirs(self.rrun)
        exec_cache.install(os.path.join(self.tmp, "pp-raproxy"), FAKE_RAPROXY)
        with socket.socket() as s:  # its own port: a game of another test beside it may hold the menu's usual one
            s.bind(("127.0.0.1", 0))
            port = str(s.getsockname()[1])
        self.env.update(PP_RAPROXY=os.path.join(self.tmp, "pp-raproxy"), PP_RAPROXY_RUN=self.rrun, PP_RAPROXY_PORT=port)
        self.state(wifi="on", link="COMPLETED", ssid_hex=hx("Home"), ip="192.0.2.20/24", connected="1")
        self.file = os.path.join(self.games, "PaperPlane", "accounts", "retroachievements.txt")

    def account(self, enabled="on", mode="offline"):
        touch(self.file, f"user=Tester\ntoken=tok\nenabled={enabled}\nmode={mode}\n".encode())

    def saved(self):
        with open(self.file) as fh:
            return dict(line.split("=", 1) for line in fh.read().splitlines())

    def calls(self):
        p = os.path.join(self.rrun, "calls")
        if not os.path.exists(p):
            return []
        with open(p) as fh:
            return fh.read().splitlines()

    def called(self, want):
        """calls() is want, once the last of them has said so: it ends after the menu told it to, not with the menu."""
        deadline = time.monotonic() + 30
        while len(self.calls()) < len(want) and time.monotonic() < deadline:
            time.sleep(0.005)
        self.assertEqual(self.calls(), want)

    def ok(self, script, env=None):
        r = self.go(script, env=env)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotIn("runtime error", r.stderr)
        return r.stdout

    def served_game(self):
        """CHV_GAME beside the stand-in's serve: the game ends only once that has said so (a SIGTERM before its trap
        would end it without a word), and the menu quits only once it has said "term"."""
        calls = os.path.join(self.rrun, "calls")
        up = f"i=0; until grep -qs ^serve {calls} || [ $i -ge 1500 ]; do sleep 0.02; i=$((i + 1)); done"  # hang guard: 30 s
        return self.ok("waitall\npress A\nwait\npress A\ningame run " + up + f"\nwaitlog menu_back\nwaitlines 2 {calls}\nquit\n")

    def cfg(self):
        """The runtime settings' RetroAchievements lines."""
        with open(os.path.join(self.run_dir, "retroarch-runtime.cfg")) as fh:
            return dict(re.findall(r'^(cheevos_\w+) = "(.*)"$', fh.read(), re.M))

    def queued(self):
        touch(os.path.join(self.games, "PaperPlane", "achievements", "queue", "tester", "0000000001.txt"), b"x")

    def test_the_row_needs_wifi_and_the_program(self):
        rows = settings_rows(self.ok("waitall\npress START\nquit\n"))
        self.assertEqual(rows[rows.index("tab-apps"):rows.index("tab-apps") + 3], ["tab-apps", "files", "retroachievements"])
        for env in ({"PP_RAPROXY": "/nonexistent"}, {"PP_PPWIFI_CONF": os.path.join(self.tmp, "none.conf")}):
            self.assertNotIn("retroachievements", settings_rows(self.ok("waitall\npress START\nquit\n", env=env)))
        self.assertEqual(self.calls(), [])

    def test_login_on_the_keyboard(self):
        out = self.ok("waitall\n" + CHV_OPEN + "waitlog in=0 sel=0\nsnap logged-out\n" + CHV_TYPE + "waitlog in=0 sel=2 user=1 pass=2\n"
                      "snap typed\npress A\nwaitlog in=1 sel=0\nsnap in\nquit\n")
        self.assertEqual(self.calls(), ["login args=1 user=q pass_len=2"])
        self.assertIn("in=1 sel=0 user=0 pass=0 enabled=1 mode=1 ", out)  # RetroAchievements on, Offline achievements on
        self.assertNotIn("qq", out.replace(self.tmp, ""))  # its random name may have them
        self.assertNotIn("Tester", out)
        self.keep("logged-out", "retroachievements-logged-out")
        self.keep("typed", "retroachievements-typed")
        self.keep("in", "retroachievements-logged-in")

    def test_wrong_password_keeps_what_was_typed(self):
        out = self.ok("waitall\n" + CHV_OPEN + CHV_TYPE + "press A\nwaitlog msg=Wrong username or password\nsnap wrong\nquit\n",
                      env={"FAKE_CHV_LOGIN": "wrong"})
        self.assertIn("in=0 sel=2 user=1 pass=2 enabled=0 mode=0 ask=0 msg=Wrong username or password", out)
        self.assertFalse(os.path.exists(self.file))
        self.keep("wrong", "retroachievements-wrong")

    def test_no_connection(self):
        self.ok("waitall\n" + CHV_OPEN + CHV_TYPE + "press A\nwaitlog msg=No connection\nquit\n", env={"FAKE_CHV_LOGIN": "noconn"})

    def test_without_wifi_a_field_opens_the_wifi_screen(self):
        self.state(wifi="on", link="SCANNING", connected="0")
        self.ok("waitall\n" + CHV_OPEN + "press A\nwaitlog wifi_screen open\nquit\n")
        self.assertEqual(self.calls(), [])

    def test_login_with_an_empty_field_opens_it(self):
        self.ok("waitall\n" + CHV_OPEN + "press UP\npress A\nwaitlog page=1 in=0 sel=0\npress A\npress START\nwaitlog page=0 in=0 sel=1 user=1\n"
                "press DOWN\npress A\nwaitlog page=2 in=0 sel=1\nquit\n")
        self.assertEqual(self.calls(), [])

    def test_back_at_any_time(self):
        """B from the first page, a field's keyboard cancelled, and a login under way: back in Settings, nobody logged in."""
        pid = os.path.join(self.rrun, "login-pid")
        out = self.ok("waitall\n" + CHV_OPEN + "press B\nwaitlog cheevos_screen close\npress A\nwaitcount 2 cheevos_screen open\n" + CHV_TYPE +
                      "press A\nwaitlog page=3\nrun sh -c 'while [ ! -s " + pid + " ]; do sleep 0.01; done'\npress B\n"
                      "waitlog cheevos login cancelled\nsnap settings\npress B\nquit\n", env={"FAKE_CHV_LOGIN": "wait"})
        self.assertEqual(out.count("cheevos_screen close"), 2)
        self.assertFalse(os.path.exists(self.file))
        with open(pid) as fh:
            self.assertRaises(ProcessLookupError, os.kill, int(fh.read()), 0)

    def test_hardcore_and_offline_ask_and_turn_each_other_off(self):
        self.account()
        out = self.ok("waitall\n" + CHV_OPEN + "press DOWN\npress DOWN\npress RIGHT\nwaitlog mode=1 ask=2\nsnap ask-hardcore\npress B\n"
                      "waitcount 2 sel=2 user=0 pass=0 enabled=1 mode=1 ask=0\npress LEFT\npress A\nwaitlog mode=2 ask=0\nsnap hardcore\n"
                      "press UP\npress RIGHT\nwaitlog mode=2 ask=1\nsnap ask-offline\npress A\n"
                      "waitcount 2 sel=1 user=0 pass=0 enabled=1 mode=1 ask=0\nquit\n")
        self.assertEqual(out.count("cheevos set "), 2)  # B changed nothing
        self.assertEqual(self.saved(), {"user": "Tester", "token": "tok", "enabled": "on", "mode": "offline"})
        for n in ("ask-hardcore", "ask-offline", "hardcore"):
            self.keep(n, "retroachievements-" + n)

    def restart(self):
        """What a reboot leaves: /run is empty, only the card stays."""
        shutil.rmtree(self.rrun)
        os.makedirs(self.rrun)
        for n in ("retroarch-runtime.cfg", "ppsspp-achievements"):
            p = os.path.join(self.run_dir, n)
            if os.path.exists(p):
                os.unlink(p)

    def test_a_reboot_keeps_the_login_and_its_switches(self):
        self.ok("waitall\n" + CHV_OPEN + CHV_TYPE + "press A\nwaitlog in=1 sel=0\nquit\n")
        self.restart()
        self.served_game()
        self.assertEqual({k: self.cfg()[k] for k in ("cheevos_username", "cheevos_token", "cheevos_hardcore_mode_enable")},
                         {"cheevos_username": "Tester", "cheevos_token": "tok", "cheevos_hardcore_mode_enable": "false"})
        self.called(["serve offline fd=3 socket=yes", "term"])  # no second login
        self.restart()
        self.ok("waitall\n" + CHV_OPEN + "waitlog in=1 sel=0 user=0 pass=0 enabled=1 mode=1\npress DOWN\npress DOWN\n"
                "press RIGHT\npress A\nwaitlog mode=2 ask=0\nquit\n")
        self.restart()
        self.ok("waitall\n" + CHV_OPEN + "waitlog in=1 sel=0 user=0 pass=0 enabled=1 mode=2\npress LEFT\nwaitlog enabled=0\nquit\n")
        self.restart()
        self.ok("waitall\n" + CHV_OPEN + "waitlog in=1 sel=0 user=0 pass=0 enabled=0 mode=2\nquit\n")
        self.assertEqual(self.calls(), [])
        self.assertEqual(os.listdir(os.path.dirname(self.file)), ["retroachievements.txt"])

    def test_a_reboot_without_wifi_keeps_the_login(self):
        self.account()
        self.state(wifi="off", link="", connected="0")
        self.ok("waitall\n" + CHV_OPEN + "waitlog in=1 sel=0 user=0 pass=0 enabled=1 mode=1\nquit\n")
        self.assertEqual(self.saved(), {"user": "Tester", "token": "tok", "enabled": "on", "mode": "offline"})

    def test_turning_off_asks_nothing(self):
        self.account(mode="hardcore")
        self.ok("waitall\n" + CHV_OPEN + "press LEFT\nwaitlog enabled=0\npress DOWN\npress DOWN\npress LEFT\nwaitlog mode=0\nquit\n")
        self.assertEqual(self.saved(), {"user": "Tester", "token": "tok", "enabled": "off", "mode": "plain"})

    def test_logout(self):
        self.account()
        self.queued()
        self.state(wifi="on", link="SCANNING", connected="0")
        self.ok("waitall\n" + CHV_OPEN + "press UP\npress A\nwaitlog in=0 sel=0\nsnap logged-out\nquit\n")
        self.assertFalse(os.path.exists(self.file))
        self.assertTrue(os.path.exists(os.path.join(self.games, "PaperPlane", "achievements", "queue", "tester", "0000000001.txt")))

    def test_nobody_logged_in_a_game_gets_nothing(self):
        out = self.ok(CHV_GAME)
        self.assertEqual(self.cfg(), {})
        self.assertEqual(self.calls(), [])
        self.assertNotIn(" cheevos ", out)

    def test_offline_achievements_through_the_program(self):
        self.account()
        out = self.served_game()
        cfg = self.cfg()
        self.assertRegex(cfg.pop("cheevos_custom_host"), r"^http://127\.0\.0\.1:\d+$")
        self.assertEqual(cfg, {"cheevos_enable": "true", "cheevos_username": "Tester", "cheevos_password": "",
                               "cheevos_token": "tok", "cheevos_hardcore_mode_enable": "false"})
        self.called(["serve offline fd=3 socket=yes", "term"])
        self.assertNotIn("Tester", out)
        self.assertNotIn("tok", re.sub(r"token|stock", "", out))
        # started after the game: the launch never waits for it
        self.assertLess(out.index(" game_launch "), out.index(" cheevos game "))

    def test_hardcore_and_plain_go_to_the_server_itself(self):
        for mode, hardcore in (("hardcore", "true"), ("plain", "false")):
            self.account(mode=mode)
            self.ok(CHV_GAME)
            self.assertEqual((self.cfg()["cheevos_hardcore_mode_enable"], self.cfg()["cheevos_custom_host"]), (hardcore, ""))
        self.assertEqual(self.calls(), [])

    def test_off(self):
        self.account(enabled="off")
        self.ok(CHV_GAME)
        self.assertEqual(self.cfg(), {"cheevos_enable": "false"})
        self.assertEqual(self.calls(), [])

    def test_not_for_pico8(self):
        self.account()
        shutil.rmtree(os.path.join(self.games, "Roms", "gba"))
        touch(os.path.join(self.games, "Roms", "pico8", "G." + SYSTEMS["PICO8"]))
        self.ok(CHV_GAME)
        self.assertEqual(self.cfg(), {"cheevos_enable": "false"})
        self.assertEqual(self.calls(), [])

    def test_the_port_taken_another_is_used(self):
        self.account()
        with socket.socket() as s:
            s.bind(("127.0.0.1", 0))
            s.listen(1)
            taken = s.getsockname()[1]
            self.ok(CHV_GAME, env={"PP_RAPROXY_PORT": str(taken)})
        self.assertRegex(self.cfg()["cheevos_custom_host"], r"^http://127\.0\.0\.1:(?!%d$)\d+$" % taken)

    def load(self):
        with open(os.path.join(self.run_dir, "ra-args")) as fh:
            return [line for line in fh if line.startswith("load ")]

    def test_hardcore_games_start_fresh(self):
        """A game with an exit save: A on its list and A on Recent games resume it, but not in Hardcore mode."""
        self.account()
        self.ok(CHV_GAME)
        self.ok(CHV_GAME)
        self.assertEqual(len(self.load()), 1)
        recent = "waitall\npress F\nwaitswitcher\npress A\nwaitlog menu_back\nquit\n"
        self.ok(recent)
        self.assertEqual(len(self.load()), 1)
        self.account(mode="hardcore")
        self.ok(CHV_GAME, env={"FAKE_SWITCHER_RESULT": "fresh"})
        self.assertEqual(self.load(), [])
        self.account()
        self.ok("waitall\npress A\nwait\npress Y\nwaitlog menu_back\nquit\n")  # an exit save again
        self.account(mode="hardcore")
        out = self.ok(recent, env={"FAKE_SWITCHER_RESULT": "fresh"})
        self.assertIn("resume=0 why=hardcore", out)
        self.assertEqual(self.load(), [])

    def test_a_core_without_hardcore_is_casual_with_states(self):
        self.account(mode="hardcore")
        settings_file(self.games, "gba_emulator=arqgba\n")
        for loads in (0, 1):
            self.ok(CHV_GAME)
            self.assertEqual((self.cfg()["cheevos_enable"], self.cfg()["cheevos_hardcore_mode_enable"]), ("true", "false"))
            self.assertEqual(len(self.load()), loads)
        settings_file(self.games, "gba_emulator=mgba\n")
        self.ok("waitall\npress A\nwait\npress Y\nwaitlog menu_back\nquit\n", env={"FAKE_SWITCHER_RESULT": "fresh"})
        self.assertEqual(self.cfg()["cheevos_hardcore_mode_enable"], "true")
        self.assertEqual(self.saved()["mode"], "hardcore")
        settings_file(self.games, "snes_emulator=supafaust\n")
        gba, snes = (os.path.join(self.games, "Roms", d) for d in ("gba", "snes"))
        touch(os.path.join(snes, "G.sfc"), b"rom")
        os.rename(gba, gba + "-away")
        for loads in (0, 1):
            self.ok(CHV_GAME)
            self.assertEqual((self.cfg()["cheevos_enable"], self.cfg()["cheevos_hardcore_mode_enable"]), ("true", "false"))
            self.assertEqual(len(self.load()), loads)
        shutil.rmtree(snes)
        os.rename(gba + "-away", gba)
        os.remove(self.file)  # nobody logged in here, but RetroArch's own menu may have an account
        settings_file(self.games, "gba_emulator=arqgba\n")
        self.ok(CHV_GAME)
        self.assertEqual(self.cfg(), {"cheevos_hardcore_mode_enable": "false"})

    def test_from_game_to_game(self):
        """Menu+Select in a game (main.c quick_*), then A on another: each game gets a pp-raproxy of its own. In Hardcore
        Mode it asks first, as nothing of the game is saved, and the other game starts from its start."""
        touch(os.path.join(self.games, "Roms", "gba", "Z.gba"), b"rom")
        self.account()
        self.ok("waitall\npress A\nwait\npress DOWN\npress A\nwaitlog menu_back\nquit\n")
        env = {"FAKE_RA_MODE": "wait", "FAKE_RA_WAIT": "60", "PP_FAKE_GAME_SHOWN_MS": "50"}
        combo = "ingame sleep 400\ningame down F\ningame down SELECT\ningame up SELECT\ningame up F\ningame waitswitcher\n"
        right_a = "ingame down RIGHT\ningame up RIGHT\ningame waitswitcher\ningame down A\ningame up A\n"
        end = "waitlog menu_back\nquit\n"
        before = len(self.calls())
        out = self.ok("waitall\npress A\nwait\npress A\n" + combo + right_a + "ingame waitlog quick_switch\n" + end, env=env)
        self.assertEqual(out.count("cheevos game enabled=1 mode=1 proxy=1"), 2, out)
        self.assertEqual(len([c for c in self.calls()[before:] if c.startswith("serve")]), 2, self.calls())
        self.assertEqual(len(self.load()), 1)
        self.account(mode="hardcore")
        env["FAKE_SWITCHER_RESULT"] = "fresh"
        out = self.ok("waitall\npress A\nwait\npress A\n" + combo + right_a + "ingame sleep 200\ningame down A\ningame up A\n"
                      "ingame waitlog quick_switch\n" + end, env=env)
        self.assertIn("resume=0 why=hardcore", out)
        self.assertEqual(self.load(), [])

    def test_waiting_unlocks_go_at_the_start(self):
        self.account()
        self.queued()
        self.ok("waitall\nwaitlog cheevos flush rc=0\nquit\n")
        self.assertEqual(self.calls(), ["flush"])

    def test_waiting_unlocks_go_when_wifi_comes_back(self):
        self.account()
        self.queued()
        self.state(wifi="on", link="SCANNING", connected="0")
        out = self.ok("waitall\nsnap home\n" + self.state_cmd(wifi="on", link="COMPLETED", ssid_hex=hx("Home"), ip="192.0.2.20/24", connected="1") +
                      "waitlog cheevos flush rc=0\nquit\n")
        self.assertLess(re.search(r"wifi_shown_host wifi=\d connected=0", out).start(), out.index("cheevos flush started=1"))

    def test_a_refused_login_is_not_tried_again(self):
        self.account()
        self.queued()
        self.ok("waitall\nwaitlog cheevos flush rc=2\npress A\nwait\npress B\nquit\n", env={"FAKE_CHV_FLUSH": "2"})
        self.assertEqual(self.calls(), ["flush"])

    def test_nothing_waiting_nothing_runs(self):
        self.account()
        out = self.ok("waitall\npress A\nwait\npress B\nquit\n")
        self.assertEqual(self.calls(), [])
        self.assertNotIn(" cheevos ", out)

    def test_a_game_with_the_real_program(self):
        """out/host/pp-raproxy-host against the stand-in RetroAchievements (tests/raproxy/fake_ra.py): a game's request
        through the port the menu gave it, sent before the program can be up, is answered."""
        import test_raproxy
        server = test_raproxy.Server()
        self.addCleanup(server.stop)
        server.world()
        touch(self.file, f"user={test_raproxy.USER}\ntoken={test_raproxy.TOKEN}\n".encode())
        touch(os.path.join(self.wrun, "lease"))
        with open(os.path.join(self.run_dir, "fake-ra")) as fh:
            real = fh.read()
        os.unlink(os.path.join(self.run_dir, "fake-ra"))  # a hard link to the shared stand-in
        ask = (r"""h=$(sed -n 's/^cheevos_custom_host = "\(.*\)"/\1/p' "$PAPERPLANE_RUN/retroarch-runtime.cfg")""" + "\n"
               f"curl -s -m 20 -d 'r=achievementsets&u={test_raproxy.USER}&t={test_raproxy.TOKEN}&m={test_raproxy.HASH}' "
               '"$h/dorequest.php" >"$PAPERPLANE_RUN/answer"\n')
        exec_cache.install(os.path.join(self.run_dir, "fake-ra"), real.replace("#!/bin/sh\n", "#!/bin/sh\n" + ask, 1))
        self.ok(CHV_GAME, env={"PP_RAPROXY": test_raproxy.BIN, "PP_CURL": shutil.which("curl") or "/usr/bin/curl",
                               "PP_RAP_API": server.url, "PP_RAP_MEDIA": server.url, "PP_RAPROXY_TEST_NOW": str(test_raproxy.T0),
                               "PP_RAP_CACERT": os.path.join(server.dir, "ca.pem"),
                               "PP_PAPERPLANE_RELEASE": os.path.join(self.tmp, "release")})
        with open(os.path.join(self.run_dir, "answer")) as fh:
            self.assertIn('"GameId": 515', fh.read())
        self.assertTrue(os.path.isdir(os.path.join(self.games, "PaperPlane", "achievements", "cache")))


class TestFocusMode(Base):
    """Settings > General > Single system mode (src/core/settings.h pp_focus_system): Off, or one system the menu opens on, its
    game list with no home screen. B at its top does nothing, Start opens Settings, Menu opens Recent games with that
    system's games only; a change applies when Settings closes. The first start's question: TestThemePicker."""
    TO_ROW = "press START\n" + "press DOWN\n" * 9  # General: Single system mode after Recent games (test_the_row_...)

    def setUp(self):
        super().setUp()
        for folder in ("GBA", "NES", "SNES"):
            touch(os.path.join(self.games, "Roms", folder_of(folder), f"Test {folder}.{SYSTEMS[folder]}"))
        touch(os.path.join(self.games, "Roms", "gba", "Hacks", "Hack.gba"))
        self.settings_path = os.path.join(self.games, "PaperPlane", "settings.txt")

    def go(self, script, settings=None, env=None):
        if settings is not None:
            settings_file(self.games, settings)
        e = {"pp_testlog": "1"}
        e.update(env or {})
        r = self.menu.go(script, env=e)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotIn("runtime error", r.stderr)
        return r.stdout

    def saved(self):
        with open(self.settings_path) as fh:
            return fh.read()

    def test_a_start_opens_the_focused_list_and_reads_no_other_folder(self):
        """focus=NES: only Roms/nes is found and read; its list is the first screen, as Off's NES list draws it; B at
        its top does nothing."""
        out = self.go("waitall\nwait\nsnap list\npress B\nsnap b\npress L1\npress B\nsnap b2\nquit\n", "focus=NES\n")
        self.assertRegex(out, r" systems_ready count=1 ms=\d+ focus=NES\n")
        self.assertEqual(re.findall(r" folder_read items=\d+ ms=\d+ path=(\S+)", out), [os.path.join(self.games, "Roms", "nes")])
        self.assertIn(" boot_list view=focus items=1\n", out)
        self.assertNotIn("artbook", out)
        self.assertEqual(self.pixels("list"), self.pixels("b"))
        self.assertEqual(self.pixels("list"), self.pixels("b2"))
        self.keep("list", "focus-01-nes-list")
        # snap home: a key in the same pass as the systems' arrival would come before any home frame (boot_list's)
        off = self.go("waitall\nwait\nsnap home\npress DOWN\npress A\nwait\nsnap off\nquit\n", "focus=off\n")
        self.assertRegex(off, r" systems_ready count=3 ms=\d+\n")
        self.assertIn(" boot_list view=home items=3\n", off)
        self.assertEqual(self.pixels("list"), self.pixels("off"))

    def test_in_a_folder_b_goes_up_and_start_opens_settings(self):
        """In a folder under the focused list B goes up as usual, then stops; Start opens Settings and B closes it on
        the list."""
        out = self.go("waitall\nwait\nsnap top\npress A\nwait\nsnap hacks\npress B\nsnap up\npress B\nsnap still\n"
                      "press START\nwaitlog host settings_rows\nsnap settings\npress B\nsnap back\nquit\n", "focus=GBA\n")
        self.assertNotEqual(self.pixels("top"), self.pixels("hacks"))
        for name in ("up", "still", "back"):
            self.assertEqual(self.pixels("top"), self.pixels(name), name)
        self.assertNotEqual(self.pixels("top"), self.pixels("settings"))
        self.assertNotIn(" focus system=", out)  # closing Settings unchanged applies nothing

    def test_the_row_rounds_off_and_every_system_and_applies_when_settings_closes(self):
        """The row after Recent games: Off, then the chip's systems; saved at once, applied when Settings closes: to a
        system, its list (as a start in it draws it); to Off, the home screen with that system selected."""
        out = self.go("waitall\nwait\n" + self.TO_ROW + "press RIGHT\nwaitlog settings_saved\nsnap row\npress B\nwait\n"
                      "snap gba\nquit\n", "focus=off\n")
        general = settings_rows(out)
        self.assertEqual(general[general.index("game-switcher") + 1], "focus")
        self.assertEqual(general.index("focus"), 10)  # TO_ROW: 9 downs from Volume
        self.assertIn("focus=GBA\n", self.saved())
        self.assertIn(" focus system=GBA systems=1\n", out)
        self.keep("row", "focus-02-settings-row")
        gba = self.pixels("gba")
        self.go("waitall\nwait\nsnap again\nquit\n")
        self.assertEqual(self.pixels("again"), gba)
        # Round: Left from GBA is Off, again the last system; Right twice is GBA again. To NES (the fifth), then Off.
        out = self.go("waitall\nwait\n" + self.TO_ROW + "press LEFT\npress LEFT\npress RIGHT\npress RIGHT\n" +
                      "press RIGHT\n" * 4 + "press B\nwait\nsnap nes\n" + self.TO_ROW + "press LEFT\n" * 5 +
                      "press B\nwait\nsnap home\nquit\n")
        self.assertIn(" focus system=NES systems=1\n", out)
        self.assertIn(" focus system=off systems=3\n", out)
        self.assertIn("focus=off\n", self.saved())
        self.go("waitall\nwait\npress DOWN\nsnap off-nes\nquit\n")
        self.assertEqual(self.pixels("home"), self.pixels("off-nes"))

    def recent(self, *systems):
        """recent.txt with one game of each system, newest first."""
        text = "version=1\n"
        for i, folder in enumerate(systems):
            text += (f"game={os.path.join(self.games, 'Roms', folder_of(folder), f'Test {folder}.{SYSTEMS[folder]}')}\nsystem={folder}\n"
                     f"state=none\nframe=none\nplayed_at={1794571200 - i}\n")
        touch(os.path.join(self.games, "PaperPlane", "recent", "recent.txt"), text.encode())
        return text

    def test_recent_games_shows_only_the_focused_systems_games(self):
        """Menu on the focused list: Recent games with that system's games only, the file as it was; Off shows them
        all again; A starts its game and the menu comes back to the focused list."""
        text = self.recent("GBA", "NES", "SNES")
        out = self.go("waitall\nwait\nsnap list\npress F\nwaitswitcher\nsnap recent\npress A\nwaitlog menu_back\n"
                      "snap after\nquit\n", "focus=NES\n")
        self.assertIn(" switcher_read games=1 ", out)
        self.assertRegex(out, r" game_launch system=NES ")
        self.assertEqual(self.pixels("list"), self.pixels("after"))
        self.keep("recent", "focus-03-recent")
        with open(os.path.join(self.games, "PaperPlane", "recent", "recent.txt")) as fh:
            self.assertEqual(fh.read().count("game="), 3)
        out = self.go("waitall\nwait\npress F\nwaitswitcher\nquit\n", "focus=off\n")
        self.assertIn(" switcher_read games=3 ", out)
        self.recent("GBA")
        out = self.go("waitall\nwait\npress F\nwaitswitcher\nsnap none\nquit\n", "focus=NES\n")
        self.assertIn(" switcher_read games=0 ", out)
        del text

    def test_an_empty_system_says_no_games_yet(self):
        """A focused system with no folder: the folder made, the home screen's no-games lines under the system's name;
        B does nothing, Start opens Settings."""
        out = self.go("waitall\nwait\nsnap empty\npress B\nsnap b\npress START\nwaitlog host settings_rows\nquit\n",
                      "focus=PS\n")
        self.assertTrue(os.path.isdir(os.path.join(self.games, "Roms", "psx")))
        self.assertIn(" folders_created count=1\n", out)
        self.assertIn(" boot_list view=focus items=0\n", out)
        self.assertEqual(self.pixels("empty"), self.pixels("b"))
        self.keep("empty", "focus-04-empty")
        # Below the title bar, as the home screen with no games draws it.
        shutil.rmtree(os.path.join(self.games, "Roms"))
        self.go("waitall\nwait\nsnap home\nquit\n", "focus=off\n")
        rows = slice(60 * 720 * 4, None)
        self.assertEqual(self.pixels("empty")[rows], self.pixels("home")[rows])
        self.assertNotEqual(self.pixels("empty"), self.pixels("home"))

    def test_cart_opens_on_the_focused_systems_shelf(self):
        """Cart (a home row and the Shelf): the focused system's Shelf at the start, nothing of the home row read, as
        Off's Shelf after A draws it; B there does nothing (no exit motion)."""
        helper = os.path.join(self.run_dir, "helper")
        exec_cache.install(helper, WRAP_HELPER.format(helper=os.path.abspath(HELPER)))
        env = {"PP_THEMES_DIR": THEMES_DIR, "PP_MEDIA_HELPER": helper}
        out = self.go("waitall\nwait\nwaitshelf\nwaittheme\nwaitbattery\nsnap shelf\npress B\nwaitshelf\nwaittheme\nsnap b\nquit\n",
                      "theme=cart\nfocus=NES\n", env)
        self.assertNotIn("shelf_close", out)
        home = {"GBA", "SNES", "_default", "_settings"}  # the home row's pictures, read by Off's start
        self.assertFalse(home & set(re.findall(r" artbook_item kind=\w+ name=(\S+)", out)))
        self.assertIn(" boot_list view=focus items=1\n", out)
        self.assertEqual(self.pixels("shelf"), self.pixels("b"))
        self.keep("shelf", "focus-05-cart-shelf")
        off = self.go("waitall\nwaittheme\npress RIGHT\nwaittheme\npress A\nwait\nwaitshelf\nwaittheme\nwaitbattery\nsnap off\n"
                      "quit\n", "theme=cart\nfocus=off\n", env)
        self.assertEqual(home & set(re.findall(r" artbook_item kind=\w+ name=(\S+)", off)), home)
        self.assertEqual(self.pixels("shelf"), self.pixels("off"))

    def test_a_system_the_chip_lacks_is_off(self):
        out = self.go("waitall\nwait\nsnap home\nquit\n", "focus=XYZ\n")
        self.assertRegex(out, r" systems_ready count=3 ms=\d+\n")
        self.assertIn(" boot_list view=home items=3\n", out)

    def test_a_game_comes_back_to_the_focused_list(self):
        out = self.go("waitall\nwait\npress DOWN\nsnap before\npress A\nwaitlog menu_back\nsnap after\npress B\n"
                      "snap b\nquit\n", "focus=GBA\n")
        self.assertRegex(out, r" game_launch system=GBA core=\S+ rom=\S+Test GBA.gba")
        self.assertEqual(self.pixels("before"), self.pixels("after"))
        self.assertEqual(self.pixels("before"), self.pixels("b"))

    def test_resume_at_start_then_the_focused_list(self):
        """Resume game: a Power hold in a game from the focused list, then the next start resumes it and comes back to
        that list, its folder alone read after the game."""
        self.go("waitall\nwait\npress DOWN\npress A\ningame down POWER\nsleep 2000\nquit\n", "focus=GBA\n",
                env={"FAKE_RA_MODE": "wait"})
        out = self.go("ingame sleep 300\nwaitall\nwait\nwaitbattery\nsnap after\nquit\n")
        self.assertIn("resume_found system=GBA", out)
        ev = [line.split()[1] for line in out.splitlines() if len(line.split()) > 1]
        self.assertLess(ev.index("game_exit"), ev.index("systems_ready"))
        self.assertRegex(out, r" systems_ready count=1 ms=\d+ focus=GBA\n")
        self.go("waitall\nwait\nwaitbattery\nsnap plain\nquit\n")
        self.assertEqual(self.pixels("after"), self.pixels("plain"))

    def test_a_power_tap_sleeps_and_wakes_on_the_focused_list(self):
        out = self.go("waitall\nwait\nsnap before\npress POWER\nwaitlog sleep_wake\nsnap after\nquit\n", "focus=SNES\n",
                      env={"PP_FAKE_SLEEP": "1", "PP_FAKE_RTC": "1794096000"})
        self.assertIn("sleep_enter reason=button", out)
        self.assertEqual(self.pixels("before"), self.pixels("after"))


class TestSettingsRows(WifiCase):
    """The V4's tabs and order (src/core/ui.c): General with Set time automatically after Time zone and About last,
    Appearance, Network (Wi-Fi, SSH), Apps (Files, File transfer, the RetroArch rows, Input test); each Wi-Fi row only on
    an image that has it, and Network only with a row."""

    def go_rows(self, env=None):
        r = self.go("waitall\npress START\nwaitlog host settings_rows\nquit\n", env=env)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        return settings_rows(r.stdout)

    def test_without_wifi(self):
        self.assertEqual(self.go_rows({"PP_PPWIFI_CONF": os.path.join(self.tmp, "no-such.conf")}),
                         rows_with(V4_SETTINGS))

    def test_wifi_only(self):
        self.assertEqual(self.go_rows(), rows_with(V4_SETTINGS, "tab-network", "wifi"))

    def test_no_tap_to_power_on_the_rk3326(self):
        """Tap to power is the H700's power chip's (src/features/power_hold.h): no row here, even with a pphold."""
        pphold = os.path.join(self.tmp, "pphold")
        exec_cache.install(pphold, "#!/bin/sh\n: >\"$PAPERPLANE_RUN/pphold-ran\"\n")
        self.assertEqual(self.go_rows({"PP_PPHOLD": pphold}), rows_with(V4_SETTINGS, "tab-network", "wifi"))
        self.assertFalse(os.path.exists(os.path.join(self.run_dir, "pphold-ran")))

    def test_everything(self):
        for name, text in (("pptime", FAKE_PPTIME), ("ppxfer", FAKE_PPXFER), ("ppssh", FAKE_PPSSH)):
            exec_cache.install(os.path.join(self.wlib, name), text)
        for name in ("ppsntp", "ppxferd", "dropbear"):
            exec_cache.install(os.path.join(self.tmp, name), "#!/bin/sh\nexit 0\n")
        xrun = os.path.join(self.tmp, "ppxfer-run")
        os.makedirs(xrun)
        env = {"PP_SNTP": os.path.join(self.tmp, "ppsntp"), "PP_XFERD": os.path.join(self.tmp, "ppxferd"),
               "PP_DROPBEAR": os.path.join(self.tmp, "dropbear"), "PP_PPXFER_RUN": xrun}
        for name in ("ppts", "ppsync"):
            exec_cache.install(os.path.join(self.wlib, name), FAKE_PPNET)
        for name in ("tailscaled", "syncthing"):
            exec_cache.install(os.path.join(self.tmp, name), "#!/bin/sh\nexit 0\n")
        env.update(PP_TAILSCALED=os.path.join(self.tmp, "tailscaled"), PP_SYNCTHING=os.path.join(self.tmp, "syncthing"))
        self.state()
        self.assertEqual(self.go_rows(env), rows_with(V4_SETTINGS, "tab-network", "wifi", "ssh", "tailscale", "syncthing", "time-auto",
                                                      "xfer"))


# Files (src/features/files_screen.h, src/features/fileops.h). Settings > Apps (L1 from General goes round to it)
# without Wi-Fi: Files, "Open RetroArch", "Reset RetroArch", "Input test"; up from the top goes round to the last, so
# four ups reach Files. GAMES at the top, in order: Bios, Inbox (the
# tests'), PaperPlane, Roms, Saves, States; Roms holds every system's folder (folders_created).
FILES_OPEN = "waitall\npress START\npress L1\npress UP\npress UP\npress UP\npress UP\npress A\nwaitfiles\n"
TO_INBOX = "press DOWN\npress A\nwaitfiles\n"                      # from the top, Bios selected
# Roms/ in Files: the chip's system folders (the menu makes them all), by name (fileops' order, as in Python
# for these names: 32X, DC, GB, GBA, ...).
ROMS_ROWS = sorted(map(folder_of, chip_systems("rk3326")), key=str.lower)


def roms_to(folder):
    """From Roms/'s first row to a system folder's row."""
    return "press DOWN\n" * ROMS_ROWS.index(folder_of(folder))


INBOX_TO_GBA = ("press B\nwaitfiles\npress DOWN\npress DOWN\npress A\nwaitfiles\n" +   # the top, Inbox; Roms
                roms_to("GBA") + "press A\nwaitfiles\n")
FILES_LIST_Y, FILES_ROW_H = 88, 34
BIG = 4500000  # bytes: five chunks of 1 MiB, so a slowed copy takes a while


class TestFiles(Base):
    """The Files screen: browse GAMES, copy, move, rename, delete, new folder; the rules."""

    def setUp(self):
        super().setUp()
        touch(os.path.join(self.games, "Roms", "gba", "Zelda.gba"), b"z" * 3000)
        self.inbox = os.path.join(self.games, "Inbox")
        os.makedirs(self.inbox)
        self.gba = os.path.join(self.games, "Roms", "gba")
        self.env = {"PP_FAKE_FREE_BYTES": str(12 * 1024 ** 3)}

    def go(self, script, env=None, timeout=60):
        e = dict(self.env)
        e.update(env or {})
        r = self.menu.go(script, env=e, timeout=timeout)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        return r

    def px(self, name, x, y):
        p = self.pixels(name)
        i = (y * 720 + x) * 4
        return tuple(p[i:i + 3])

    def selected_row(self, name):
        """Which row of the list has the highlight, or None."""
        for row in range(11):
            if self.px(name, 600, FILES_LIST_Y + row * FILES_ROW_H + 3) == bgr(ACCENTS["green"]):
                return row
        return None

    def warned(self, name):
        """The footer shows a note, in the warning colour."""
        p, want = self.pixels(name), bytes(bgr(0xF2C14E))
        return any(p[(y * 720 + x) * 4:(y * 720 + x) * 4 + 3] == want for y in range(495, 525) for x in range(16, 400))

    def banners(self, out):
        """What the footer said, in order (the host build logs each message)."""
        return [line.split(" host banner ", 1)[1] for line in out.splitlines() if " host banner " in line]

    def leftovers(self):
        """The temporary names anywhere on GAMES, and the journal."""
        found = []
        for d, dirs, files in os.walk(self.games):
            found += [os.path.join(d, n) for n in dirs + files if n.startswith(".pp-")]
        if os.path.exists(os.path.join(self.games, "PaperPlane", "files-temp.txt")):
            found.append("files-temp.txt")
        return found

    def test_focus_mode_keeps_its_one_system(self):
        """Settings > Single system mode on GBA: a game moved into another system's folder reads that folder again, and the
        focused system stays the only one (the home screen's list is not made)."""
        settings_file(self.games, "focus=GBA\n")
        for folder in ROMS_ROWS:  # Single system mode makes no other system's folder
            os.makedirs(os.path.join(self.games, "Roms", folder_of(folder)), exist_ok=True)
        touch(os.path.join(self.inbox, "Mario.nes"), b"n" * 100)
        script = (FILES_OPEN + TO_INBOX + "press Y\npress DOWN\npress A\n"
                  "press B\nwaitfiles\npress DOWN\npress DOWN\npress A\nwaitfiles\n" + roms_to("NES") +
                  "press A\nwaitfiles\npress START\nwaitfiles\npress B\nwaitfiles\npress B\nwaitfiles\npress B\npress B\n"
                  "waitall\nwait\nsnap after\nquit\n")
        r = self.go(script)
        self.assertIn("files_move path=Inbox/Mario.nes to=Roms/nes", r.stdout)
        self.assertIn("files_lists renewed=0 systems=1 was=1", r.stdout)
        self.go("waitall\nwait\nsnap again\nquit\n")
        self.assertEqual(self.pixels("after"), self.pixels("again"))

    @linux(LINUX_FS)
    def test_row_browse_sizes_free_space_and_back(self):
        touch(os.path.join(self.inbox, "Metroid Fusion (USA).gba"), b"m" * 1536)
        touch(os.path.join(self.inbox, "Docs", "readme.txt"), b"r")
        script = ("waitall\npress START\npress L1\npress UP\npress UP\npress UP\npress UP\nsnap row\npress A\nwaitfiles\nsnap root\n" + TO_INBOX +
                  "snap inbox\npress B\nwaitfiles\nsnap root2\npress DOWN\npress DOWN\npress A\nwaitfiles\nsnap roms\n" +
                  roms_to("GBA") + "press A\nwaitfiles\nsnap gba\npress B\nwaitfiles\npress B\nwaitfiles\n"
                  "press B\nsnap settings\npress B\nsnap systems\nquit\n")
        r = self.go(script)
        out = r.stdout
        self.assertIn("files_screen open", out)
        self.assertIn("files_screen close", out)
        for snap, png in (("row", "files-01-settings-row"), ("root", "files-02-games"), ("inbox", "files-03-folder-sizes"),
                          ("roms", "files-04-roms-protected"), ("gba", "files-05-gba")):
            self.keep(snap, png)
        self.assertEqual(self.selected_row("root"), 0)
        self.assertEqual(self.selected_row("root2"), 1, "back on the folder it came from")
        self.assertEqual(self.selected_row("roms"), 0)
        self.assertEqual(self.selected_row("gba"), 0)
        self.assertNotEqual(self.pixels("root"), self.pixels("inbox"))
        # Closed: Settings with Files still selected, then the systems.
        self.assertEqual(self.pixels("row")[:720 * 4 * 470], self.pixels("settings")[:720 * 4 * 470])
        # The free space line: text at the right of the path line.
        self.assertTrue(row_has_text(self.pixels("root"), 56, 76, bytes(bgr(0x101419))))

    def test_nothing_runs_at_start_and_launch_is_untouched(self):
        # A session that never opens Files: nothing of it is logged, nothing read.
        r = self.go("waitall\npress A\nwait\npress A\nwaitlog menu_back\npress START\nsnap s\nquit\n")
        self.assertNotIn("files_", r.stdout)
        self.assertIn("game_launch system=GBA", r.stdout)
        # Not named before the first frame, nor on a game's way in or out.
        src = source("src", "core", "main.c")
        prelude = src[src.index("int main(void)"):src.index("uint64_t t_first = pp_now_ms();")]
        self.assertNotIn("fsc", prelude)
        run_game = src[src.index("static void run_game("):src.index("static void finish(")]
        self.assertNotIn("fsc", run_game)
        self.assertNotIn("files", run_game.lower())

    @linux(LINUX_FS)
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
        r = self.go(script)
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
        self.assertNotEqual(self.pixels("made"), self.pixels("renamed"))
        self.assertNotEqual(self.pixels("renamed"), self.pixels("clash"), "the clash is reported")
        self.assertTrue(self.warned("clash"))

    @linux(LINUX_FS)
    def test_copy_with_progress_then_cancel(self):
        data = bytes(range(256)) * (BIG // 256)
        touch(os.path.join(self.inbox, "Metroid.gba"), data)
        script = (FILES_OPEN + TO_INBOX + "press Y\npress A\nsnap clip\n" + INBOX_TO_GBA +
                  "press START\nsleep 500\nsnap copying\nwaitfiles\nsnap copied\n"
                  "press START\nsleep 500\npress B\nsnap cancelling\nwaitfiles\nsnap cancelled\nquit\n")
        r = self.go(script, env={"PP_FAKE_COPY_DELAY_US": "300000"})
        out = r.stdout
        with open(os.path.join(self.gba, "Metroid.gba"), "rb") as fh:
            self.assertEqual(fh.read(), data)
        self.assertFalse(os.path.exists(os.path.join(self.gba, "Metroid (2).gba")))
        self.assertTrue(os.path.exists(os.path.join(self.inbox, "Metroid.gba")), "a copy leaves the original")
        self.assertEqual(self.leftovers(), [])
        self.assertRegex(out, r"files_copy path=Inbox/Metroid.gba to=Roms/gba name=Metroid.gba bytes=%d files=1 ms=\d+ "
                              r"result=ok" % len(data))
        self.assertIn("files_cancel job=copy", out)
        self.assertRegex(out, r"files_copy path=Inbox/Metroid.gba to=Roms/gba name=Metroid \(2\).gba bytes=\d+ files=1 "
                              r"ms=\d+ result=cancelled")
        self.assertEqual(self.px("copying", 110, 200), BAR, "the progress panel")
        self.assertNotEqual(self.pixels("copying"), self.pixels("copied"))
        self.assertEqual(self.banners(out), ["Copy Metroid.gba", "Copied", "Copy cancelled"])
        for snap, png in (("clip", "files-20-copy-chosen"), ("copying", "files-21-copy-progress"),
                          ("copied", "files-22-copied"), ("cancelling", "files-23-cancelling"),
                          ("cancelled", "files-24-copy-cancelled")):
            self.keep(snap, png)
        # The keys stayed quick while it copied.
        m = re.findall(r"key_to_screen max_ms=(\d+) keys=(\d+) at=menu_exit", out)
        self.assertTrue(m, out)
        self.assertLess(int(m[-1][0]), 300, m)  # bound: no key waited for one of the copy's 300 ms pieces

    @linux(LINUX_FS)
    def test_game_list_box_art_and_systems_follow_a_copy(self):
        touch(os.path.join(self.inbox, "Metroid.gba"), b"m" * 2000)
        touch(os.path.join(self.inbox, "boxart", "Metroid.png"), b"not really a png")
        touch(os.path.join(self.inbox, "Mario.nes"), b"n" * 100)
        # Into GBA, whose list the menu has open behind Settings: the game, then its box art.
        # Inbox: boxart/, Mario.nes, Metroid.gba. Back at the top from GBA, Roms is selected.
        script = ("waitall\npress A\nwait\nsnap before\npress START\npress L1\npress UP\npress UP\npress UP\npress UP\npress A\nwaitfiles\n" +
                  TO_INBOX + "press DOWN\npress DOWN\npress Y\npress A\n" + INBOX_TO_GBA + "press START\nwaitfiles\n"
                  "press B\nwaitfiles\npress B\nwaitfiles\npress UP\npress UP\npress A\nwaitfiles\n"
                  "press Y\npress DOWN\npress DOWN\npress DOWN\npress A\n" +   # the popup starts on Paste: round to Copy
                  INBOX_TO_GBA + "press START\nwaitfiles\n"
                  "press B\nwaitfiles\npress B\nwaitfiles\npress B\npress B\nwait\nwaitlog media_helper_missing\nsnap after\n"
                  "press A\nwaitlog menu_back\nquit\n")
        r = self.go(script)
        out = r.stdout
        self.assertIn("files_copy path=Inbox/Metroid.gba to=Roms/gba name=Metroid.gba", out)
        self.assertIn("files_copy path=Inbox/boxart to=Roms/gba name=boxart", out)
        lists = [i for i, l in enumerate(out.splitlines()) if " files_lists " in l]
        self.assertEqual(len(lists), 2, out)
        # The reads each copy's renewal asks the worker for, after that copy's line: the worker can log them before the
        # renewal's own files_lists line (it is asked first).
        game = out.index("files_copy path=Inbox/Metroid.gba to=Roms/gba")
        art = out.index("files_copy path=Inbox/boxart to=Roms/gba")
        self.assertRegex(out[game:], r"folder_read items=2 ms=\d+ path=\S+/Roms/gba\n")
        self.assertRegex(out[art:], r"media_index art=1 video=0 dirs=0x1 ms=\d+ path=\S+/Roms/gba")
        self.assertNotEqual(self.pixels("before"), self.pixels("after"))
        self.keep("after", "files-30-game-list-after-copy")
        # The new game is first in the list, where the selection stayed: A plays it.
        self.assertRegex(out, r"game_launch system=GBA core=\S+ rom=\S+/Roms/gba/Metroid.gba")

    @linux(LINUX_FS)
    def test_a_new_system_appears_and_an_emptied_one_goes(self):
        touch(os.path.join(self.inbox, "Mario.nes"), b"n" * 100)
        # Mario into Roms/nes (its row in Roms/): NES joins the systems list.
        script = (FILES_OPEN + TO_INBOX + "press Y\npress DOWN\npress A\n"
                  "press B\nwaitfiles\npress DOWN\npress DOWN\npress A\nwaitfiles\n" + roms_to("NES") +
                  "press A\nwaitfiles\npress START\nwaitfiles\npress B\nwaitfiles\npress B\nwaitfiles\npress B\npress B\n"
                  "waitall\nsnap systems\nquit\n")
        r = self.go(script)
        self.assertIn("files_move path=Inbox/Mario.nes to=Roms/nes", r.stdout)
        self.assertIn("files_lists renewed=0 systems=2 was=1", r.stdout)
        self.keep("systems", "files-31-systems-after-move")
        # Zelda deleted from GBA: GBA, with nothing left, goes.
        script = (FILES_OPEN + "press DOWN\npress DOWN\npress DOWN\npress A\nwaitfiles\n" + roms_to("GBA") + "press A\n"
                  "waitfiles\npress Y\npress DOWN\npress DOWN\npress DOWN\npress A\npress A\nwaitfiles\nquit\n")
        r = self.go(script)
        self.assertIn("files_delete path=Roms/gba/Zelda.gba items=1", r.stdout)
        self.assertIn("files_lists renewed=1 systems=1 was=2", r.stdout)

    @linux(LINUX_FS)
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
        r = self.go(script)
        out = r.stdout
        self.assertIn("files_move path=Inbox/Old.gba to=Roms/gba", out)
        self.assertIn("files_delete path=Roms/gba/Old.gba items=1", out)
        self.assertRegex(out, r"files_delete path=Inbox/Dir items=4 ms=\d+ result=ok")
        self.assertEqual(out.count("files_delete"), 2, "B said no the first time")
        self.assertEqual(self.banners(out), ["Move Old.gba", "Moved", "Deleted", "Deleted"])
        self.assertFalse(os.path.exists(os.path.join(self.gba, "Old.gba")))
        self.assertFalse(os.path.exists(os.path.join(self.inbox, "Old.gba")))
        self.assertEqual(os.listdir(self.inbox), [])
        self.assertTrue(os.path.exists(os.path.join(self.gba, "Zelda.gba")))
        self.assertEqual(self.px("ask", 110, 245), BAR)  # the question, sized to what it says
        self.assertNotEqual(self.pixels("moved"), self.pixels("ask"))
        for snap, png in (("moved", "files-40-moved"), ("ask", "files-41-delete-ask"), ("deleted", "files-42-deleted"),
                          ("ask-dir", "files-43-delete-folder-ask"), ("dir-gone", "files-44-folder-deleted")):
            self.keep(snap, png)

    @linux(LINUX_FS)
    def test_protected_folders_are_refused(self):
        touch(os.path.join(self.inbox, "x.gba"), b"x")
        script = (FILES_OPEN + "press DOWN\npress DOWN\npress DOWN\npress Y\nsnap roms-actions\n"   # Roms
                  "press DOWN\npress DOWN\npress DOWN\npress A\nsnap roms-refused\n"                # Delete
                  "press DOWN\npress Y\npress DOWN\npress DOWN\npress A\nsnap saves-refused\n"      # Saves: Rename
                  "press UP\npress A\nwaitfiles\npress DOWN\npress DOWN\npress Y\npress DOWN\npress A\n"  # Roms/gba: Move
                  "press B\nwaitfiles\npress UP\npress A\nwaitfiles\nsnap paperplane\n"            # PaperPlane
                  "press Y\n" + "press DOWN\n" * 5 + "press A\nsnap pp-refused\n"            # New folder
                  "press B\nwaitfiles\npress UP\npress A\nwaitfiles\npress Y\npress A\npress B\nwaitfiles\n"  # copy x.gba
                  "press DOWN\npress A\nwaitfiles\npress START\nwaitfiles\nsnap pp-paste\nquit\n")       # into PaperPlane
        r = self.go(script)
        out = r.stdout
        for word in ("files_mkdir", "files_move", "files_delete", "files_rename", "files_copy"):
            self.assertNotIn(word, out)
        for d in ("Roms", "Saves", "Roms/gba", "PaperPlane"):
            self.assertTrue(os.path.isdir(os.path.join(self.games, d)), d)
        self.assertEqual(os.listdir(self.inbox), ["x.gba"])
        self.assertFalse(os.path.exists(os.path.join(self.games, "PaperPlane", "x.gba")))
        self.assertEqual(self.px("saves-refused", 110, 180), self.px("roms-refused", 110, 180), "no keyboard")
        self.assertEqual(self.banners(out), ["Protected item", "Protected item", "Protected item", "Read-only folder",
                                             "Copy x.gba", "Read-only folder"])
        for snap in ("roms-refused", "saves-refused", "pp-refused", "pp-paste"):
            self.assertTrue(self.warned(snap), snap)
        self.assertFalse(self.warned("roms-actions"))
        for snap, png in (("roms-actions", "files-50-roms-actions"), ("roms-refused", "files-51-protected-refused"),
                          ("paperplane", "files-52-paperplane-read-only"), ("pp-paste", "files-53-paste-refused")):
            self.keep(snap, png)

    @linux(LINUX_FS)
    def test_fat_limits_too_big_no_space_and_copy_beside(self):
        with open(os.path.join(self.inbox, "Big.iso"), "wb") as fh:
            fh.truncate(4 * 1024 ** 3 + 1)  # sparse: one byte over what FAT32 holds
        touch(os.path.join(self.inbox, "Small.gba"), b"s" * 5000)
        script = (FILES_OPEN + TO_INBOX + "press Y\npress A\npress START\nwaitfiles\nsnap toobig\n"
                  "press DOWN\npress Y\npress DOWN\npress DOWN\npress DOWN\npress A\npress START\nwaitfiles\nsnap beside\nquit\n")
        r = self.go(script)
        self.assertIn("files_copy path=Inbox/Small.gba to=Inbox name=Small (2).gba", r.stdout)
        self.assertNotIn("name=Big.iso", r.stdout)
        self.assertEqual(sorted(os.listdir(self.inbox)), ["Big.iso", "Small (2).gba", "Small.gba"])
        self.keep("toobig", "files-60-over-4-gb")
        self.assertTrue(self.warned("toobig"))
        self.assertEqual(self.banners(r.stdout), ["Copy Big.iso", "File too large (max 4 GB)", "Copy Small.gba",
                                                  "Copied as Small (2).gba"])
        # Not enough free space: refused before anything is written.
        # Big.iso, "Small (2).gba" (a space sorts before the dot), Small.gba.
        script = FILES_OPEN + TO_INBOX + "press DOWN\npress DOWN\npress Y\npress A\npress START\nwaitfiles\nsnap nospace\nquit\n"
        r = self.go(script, env={"PP_FAKE_FREE_BYTES": "1000"})
        self.assertIn("files_copy path=Inbox/Small.gba need=", r.stdout)
        self.assertIn("result=no_space", r.stdout)
        self.assertEqual(self.banners(r.stdout)[-1], "Not enough space")
        self.assertEqual(sorted(os.listdir(self.inbox)), ["Big.iso", "Small (2).gba", "Small.gba"])
        self.keep("nospace", "files-61-no-space")
        # The card filling up during a copy: the partial file goes.
        r = self.go(script, env={"PP_FAKE_WRITE_FAIL_AFTER": "100"})
        self.assertIn("result=failed", r.stdout)
        self.assertEqual(sorted(os.listdir(self.inbox)), ["Big.iso", "Small (2).gba", "Small.gba"])
        self.assertEqual(self.leftovers(), [])

    def copy_big_script(self, after):
        touch(os.path.join(self.inbox, "Metroid.gba"), b"m" * BIG)
        return FILES_OPEN + TO_INBOX + "press Y\npress A\n" + INBOX_TO_GBA + "press START\nsleep 400\n" + after

    def test_power_tap_during_a_copy_sleeps_after_it(self):
        r = self.go(self.copy_big_script("press POWER\nwaitlog sleep_deferred reason=button\nsnap dark\nwaitfiles\n"
                                          "waitlog sleep_wake\nquit\n"),
                    env={"PP_FAKE_COPY_DELAY_US": "300000", "PP_FAKE_SLEEP": "1"})
        out = r.stdout
        self.assertIn("sleep_deferred reason=button until=files_done", out)
        copied = out.index("files_copy path=Inbox/Metroid.gba to=Roms/gba name=Metroid.gba bytes=%d" % BIG)
        self.assertLess(out.index("sleep_deferred"), copied)
        self.assertNotIn("host sleep", out[:copied], "no sleep while it copies")
        self.assertLess(out.index("files_copy path=Inbox/Metroid.gba to=Roms/gba name=Metroid.gba bytes=%d" % BIG),
                        out.index("sleep_enter reason=button_after_files"))
        self.assertIn("sleep_woke by=power", out)
        self.assertEqual(os.path.getsize(os.path.join(self.gba, "Metroid.gba")), BIG)
        # A key while it is dark: the screen comes back and the sleep is called off.
        os.remove(os.path.join(self.gba, "Metroid.gba"))
        r = self.go(self.copy_big_script("press POWER\nwaitlog sleep_deferred reason=button\npress A\nwaitfiles\nsleep 300\nquit\n"),
                    env={"PP_FAKE_COPY_DELAY_US": "300000", "PP_FAKE_SLEEP": "1"})
        self.assertIn("sleep_deferred cancelled_by=key", r.stdout)
        self.assertIn("screen_on reason=key", r.stdout)
        self.assertNotIn("sleep_enter", r.stdout)
        self.assertNotIn("files_cancel", r.stdout, "the waking A did nothing else")

    def test_idle_timers_wait_for_a_copy(self):
        settings_file(self.games, "screen_off_s=30\nsleep_after_s=900\n")
        # PP_FAKE_IDLE: 60 s of idle time while it copies (about 1.5 s), then 30 s once it is done.
        r = self.go(self.copy_big_script("idle 60\nwaitfiles\nidle 30\nwaitlog screen_off after_s=30\nquit\n"),
                    env={"PP_FAKE_COPY_DELAY_US": "300000", "PP_FAKE_IDLE": "1"})
        out = r.stdout
        done = out.index("files_copy path=Inbox/Metroid.gba to=Roms/gba")
        self.assertIn("screen_off after_s=30", out)
        self.assertLess(done, out.index("screen_off after_s=30"), "not before the copy ended")
        self.assertLess(out.index("note host idle 30"), out.index("screen_off after_s=30"))

    @linux(LINUX_FS)
    def test_power_off_during_a_copy_removes_the_partial_file(self):
        out = self.term_during(self.copy_big_script("sleep 8000\nquit\n"))
        m = re.search(r"files_abort job=copy stopped=1 result=cancelled waited_ms=(\d+)", out)
        self.assertTrue(m, out)
        # Stopped and cancelled (the line above): the copy did not run to its end.
        self.assertLess(out.index("files_abort"), out.index("menu_exit"))
        self.assertFalse(os.path.exists(os.path.join(self.gba, "Metroid.gba")))
        self.assertEqual(self.leftovers(), [])

    def term_during(self, script):
        """Runs the script, and SIGTERMs the menu as PaperPlane's shutdown.sh would, once a copy
        has its temporary file in GBA. Returns the log."""
        import signal
        import threading
        import time
        path = os.path.join(self.run_dir, "script.txt")
        with open(path, "w") as fh:
            fh.write(script)
        e = dict(os.environ)
        e.update(PAPERPLANE_GAMES=self.games, PAPERPLANE_RUN=self.run_dir, PAPERPLANE_REQUEST=os.path.join(self.run_dir, "request"),
                 PP_SCRIPT=path, PP_FRAMES=self.frames, PP_RETROARCH=os.path.join(self.run_dir, "fake-ra"),
                 PP_CORES=self.cores, PP_SYSFS=self.sysfs, PP_DEVICE_TREE=os.path.join(self.run_dir, "x"),
                 ASAN_OPTIONS="detect_leaks=0:abort_on_error=0", PP_FAKE_TIME="1794571200",
                 PP_FAKE_COPY_DELAY_US="300000", PP_FAKE_FREE_BYTES=str(12 * 1024 ** 3))
        p = subprocess.Popen([BIN], env=e, cwd=self.run_dir, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
                             start_new_session=True)
        # As PaperPlane's shutdown.sh: SIGTERM once the copy is under way, its first piece written.
        def started():
            for n in os.listdir(self.gba):
                try:
                    if n.startswith(".pp-tmp-") and os.path.getsize(os.path.join(self.gba, n)) > 0:
                        return True
                except OSError:  # the copy renamed or removed it since the listing
                    pass
            return False

        def term():
            for _ in range(1500):  # hang guard
                if started():
                    break
                time.sleep(0.02)
            p.send_signal(signal.SIGTERM)
        t = threading.Thread(target=term)
        t.start()
        try:
            out, err = p.communicate(timeout=30)
        finally:
            t.join()
            end_group(p)
        self.assertEqual(p.returncode, 0, err + out)
        return out

    # ---- The keyboard's cursor, marks and several items at once, Info ----

    def test_keyboard_cursor_in_rename(self):
        touch(os.path.join(self.inbox, "Zelda.gba"), b"z")
        rename = "press Y\npress DOWN\npress DOWN\npress A\n"
        script = (FILES_OPEN + TO_INBOX + rename + "snap kb-end\n" + "press L1\n" * 4 + "snap kb-moved\n"
                  "press A\nsnap kb-typed\n"                  # 'q' (the key the keyboard opens on) at the cursor
                  "press B\npress B\nsnap kb-deleted\n"       # the q, then the a before it
                  "press START\nwaitfiles\nsnap renamed\nquit\n")
        r = self.go(script)
        self.assertIn("files_rename path=Inbox/Zelda.gba to=Zeld.gba", r.stdout)
        self.assertEqual(os.listdir(self.inbox), ["Zeld.gba"])
        for a, b in (("kb-end", "kb-moved"), ("kb-moved", "kb-typed"), ("kb-typed", "kb-deleted")):
            self.assertNotEqual(self.pixels(a), self.pixels(b), f"{a} -> {b}")
        # UTF-8: a whole character at a time. "Café ☕.gba": before ".gba", delete the cup;
        # back over the space, delete the e-acute.
        touch(os.path.join(self.inbox, "Café ☕.gba"), b"c")
        script = (FILES_OPEN + TO_INBOX + rename + "press L1\n" * 4 + "snap kb-utf8\npress B\npress L1\npress B\n"
                  "snap kb-utf8-deleted\npress START\nwaitfiles\nquit\n")
        r = self.go(script)
        self.assertIn("files_rename path=Inbox/Café ☕.gba to=Caf .gba", r.stdout)
        self.assertEqual(sorted(os.listdir(self.inbox)), ["Caf .gba", "Zeld.gba"])
        for snap, png in (("kb-end", "files-70-rename-cursor-at-end"), ("kb-moved", "files-71-rename-cursor-moved"),
                          ("kb-typed", "files-72-rename-typed-at-cursor"), ("kb-deleted", "files-73-rename-deleted-at-cursor"),
                          ("kb-utf8", "files-74-rename-cursor-utf8")):
            self.keep(snap, png)

    @linux(LINUX_FS)
    def test_marks_copy_move_delete_several(self):
        for name, size in (("a.gba", 100), ("b.gba", 200), ("c.gba", 300), ("Dir/x.gba", 10)):
            touch(os.path.join(self.inbox, name), b"i" * size)
        touch(os.path.join(self.gba, "b.gba"), b"g" * 5)
        # Inbox: Dir/, a.gba, b.gba, c.gba. Mark Dir, a and b; copy them into GBA, where b.gba is.
        script = (FILES_OPEN + TO_INBOX + "snap before\npress DOWN\npress DOWN\nsnap before-b\npress UP\npress UP\n"
                  "press SELECT\npress DOWN\npress SELECT\npress DOWN\npress SELECT\n"
                  "snap marked\npress Y\nsnap marked-actions\npress A\nsnap chosen\n" + INBOX_TO_GBA +
                  "press Y\nsnap paste-actions\npress B\npress START\nwaitfiles\nsnap copied\nquit\n")
        r = self.go(script)
        out = r.stdout
        self.assertRegex(out, r"files_batch op=copy items=3 done=3 renamed=1 refused=0 untouched=0 bytes=310 ms=\d+ result=ok")
        self.assertIn("files_copy path=Inbox/b.gba to=Roms/gba name=b (2).gba bytes=200", out)
        self.assertIn("host banner 3 copied (1 renamed)\n", out, "the count of renamed copies, nothing fixed")
        for name, size in (("a.gba", 100), ("b (2).gba", 200), ("b.gba", 5), ("Dir/x.gba", 10)):
            self.assertEqual(os.path.getsize(os.path.join(self.gba, name)), size, name)
        self.assertEqual(sorted(os.listdir(self.inbox)), ["Dir", "a.gba", "b.gba", "c.gba"], "a copy leaves them")
        self.assertIn("files_lists renewed=", out)
        self.assertEqual(self.banners(out), ["Copy 3 items", "3 copied (1 renamed)"])
        self.assertTrue(self.warned("copied"))
        self.assertNotEqual(self.pixels("before"), self.pixels("marked"))
        self.assertEqual(self.selected_row("marked"), 2, "Select marks; the selection stays")
        # Chosen: the marks go, and the list looks as before them (the note aside).
        self.assertEqual(self.pixels("before-b")[:720 * 4 * 480], self.pixels("chosen")[:720 * 4 * 480])
        for snap, png in (("marked", "files-75-marked"), ("marked-actions", "files-76-marked-actions"),
                          ("chosen", "files-77-copy-chosen-several"), ("paste-actions", "files-78-paste-several"),
                          ("copied", "files-79-copied-several")):
            self.keep(snap, png)

        # Move a and c into Zmove, where an a.gba is: c moves, a is refused, the rest of the
        # summary says so. Select all and Clear selection on the way.
        touch(os.path.join(self.games, "Zmove", "a.gba"), b"z")
        script = (FILES_OPEN + TO_INBOX + "snap before\npress Y\n" + "press DOWN\n" * 7 + "press A\nsnap all\n"
                  "press Y\n" + "press DOWN\n" * 8 + "press A\nsnap cleared\n"
                  "press DOWN\npress SELECT\npress DOWN\npress DOWN\npress SELECT\npress Y\npress DOWN\npress A\n"
                  "press B\nwaitfiles\npress UP\npress UP\npress A\nwaitfiles\npress START\nwaitfiles\nsnap moved\nquit\n")
        r = self.go(script)
        out = r.stdout
        self.assertIn("files_batch_skip path=Inbox/a.gba why=name_taken", out)
        self.assertRegex(out, r"files_batch op=move items=2 done=1 renamed=0 refused=1 untouched=0 bytes=0 ms=\d+ result=ok")
        self.assertEqual(sorted(os.listdir(os.path.join(self.games, "Zmove"))), ["a.gba", "c.gba"])
        self.assertEqual(sorted(os.listdir(self.inbox)), ["Dir", "a.gba", "b.gba"])
        self.assertEqual(os.path.getsize(os.path.join(self.games, "Zmove", "a.gba")), 1, "never overwritten")
        self.assertEqual(self.banners(out), ["Move 2 items", "1 moved. Skipped: 1 (Name taken)"])
        self.assertTrue(self.warned("moved"))
        self.assertNotEqual(self.pixels("before"), self.pixels("all"))
        self.assertEqual(self.pixels("before"), self.pixels("cleared"))
        self.keep("all", "files-80-select-all")
        self.keep("moved", "files-81-moved-one-refused")

        # At the top: Bios (protected) and two free folders marked. Delete asks once for the two
        # it can delete and says Bios stays; Move with only protected ones marked is refused.
        for d in ("Junk1/in", "Junk2"):
            os.makedirs(os.path.join(self.games, d))
        # Bios, Inbox, Junk1, Junk2, PaperPlane, Roms, ...
        delete = "press Y\npress DOWN\npress DOWN\npress DOWN\npress A\n"
        script = (FILES_OPEN + "press SELECT\npress DOWN\npress DOWN\npress SELECT\npress DOWN\npress SELECT\n" + delete +
                  "snap ask\npress B\nsnap no\n" + delete + "press A\nwaitfiles\nsnap deleted\n"
                  "press SELECT\npress Y\npress DOWN\nsnap protected-actions\npress A\nsnap move-refused\n"
                  "press UP\npress UP\npress SELECT\npress Y\npress DOWN\npress A\nsnap move-kept\n"   # Inbox too
                  "press DOWN\npress A\nwaitfiles\npress START\nwaitfiles\nsnap pp-refused\nquit\n")   # into PaperPlane
        r = self.go(script)
        out = r.stdout
        self.assertRegex(out, r"files_batch op=delete items=2 done=2 renamed=0 refused=0 untouched=0 bytes=0 ms=\d+ result=ok")
        self.assertEqual(out.count("files_batch "), 1, "B said no the first time")
        self.assertIn("files_delete path=Junk1 items=2", out)
        for d in ("Junk1", "Junk2"):
            self.assertFalse(os.path.exists(os.path.join(self.games, d)), d)
        self.assertTrue(os.path.isdir(os.path.join(self.games, "Bios")))
        # Roms and Inbox marked: Move takes Inbox alone; PaperPlane takes nothing.
        self.assertNotIn("files_move", out)
        self.assertTrue(os.path.isdir(self.inbox))
        self.assertEqual(self.banners(out), ["2 deleted", "Protected item", "Move Inbox. Skipped: 1 (Protected)",
                                             "Read-only folder"])
        self.assertEqual(self.px("ask", 110, 213), BAR)  # the dialog at y 203
        self.assertTrue(self.warned("deleted"))
        self.assertTrue(self.warned("move-refused"))
        self.assertTrue(self.warned("move-kept"))
        self.assertTrue(self.warned("pp-refused"))
        for snap, png in (("ask", "files-82-delete-several-ask"), ("deleted", "files-83-deleted-several"),
                          ("protected-actions", "files-84-protected-marked-actions"),
                          ("move-kept", "files-85-move-protected-kept")):
            self.keep(snap, png)

    def batch_script(self, after):
        """1.gba (small), 2.gba (big, five slowed chunks), 3.gba: all marked, copied into GBA."""
        touch(os.path.join(self.inbox, "1.gba"), b"1" * 100)
        touch(os.path.join(self.inbox, "2.gba"), b"2" * BIG)
        touch(os.path.join(self.inbox, "3.gba"), b"3" * 100)
        return (FILES_OPEN + TO_INBOX + "press Y\n" + "press DOWN\n" * 7 + "press A\npress Y\npress A\n" + INBOX_TO_GBA +
                "press START\n" + after)

    @linux(LINUX_FS)
    def test_cancel_in_the_middle_of_a_batch(self):
        # 1.gba takes one slowed chunk (0.3 s), 2.gba five: once the first is done, the second is under way.
        r = self.go(self.batch_script("waitlog files_copy path=Inbox/1.gba\nsnap progress\npress B\nsnap cancelling\nwaitfiles\n"
                                      "snap cancelled\nquit\n"),
                    env={"PP_FAKE_COPY_DELAY_US": "300000"})
        out = r.stdout
        self.assertIn("files_cancel job=copy", out)
        self.assertRegex(out, r"files_batch op=copy items=3 done=1 renamed=0 refused=0 untouched=2 bytes=\d+ ms=\d+ "
                              r"result=cancelled")
        self.assertRegex(out, r"files_copy path=Inbox/2.gba to=Roms/gba name=2.gba bytes=\d+ files=1 ms=\d+ result=cancelled")
        self.assertEqual(os.path.getsize(os.path.join(self.gba, "1.gba")), 100, "the item done stays")
        self.assertFalse(os.path.exists(os.path.join(self.gba, "2.gba")), "the partial one goes")
        self.assertFalse(os.path.exists(os.path.join(self.gba, "3.gba")), "the rest never starts")
        self.assertEqual(self.leftovers(), [])
        self.assertEqual(self.px("progress", 110, 200), BAR, "the progress panel")
        self.assertTrue(self.warned("cancelled"))
        self.assertEqual(self.banners(out), ["Copy 3 items", "Cancelled. 1 of 3 copied"])
        for snap, png in (("progress", "files-86-batch-progress"), ("cancelling", "files-87-batch-cancelling"),
                          ("cancelled", "files-88-batch-cancelled")):
            self.keep(snap, png)

    def test_power_tap_and_power_off_during_a_batch(self):
        r = self.go(self.batch_script("sleep 600\npress POWER\nwaitlog sleep_deferred reason=button\nwaitfiles\n"
                                      "waitlog sleep_wake\nquit\n"),
                    env={"PP_FAKE_COPY_DELAY_US": "300000", "PP_FAKE_SLEEP": "1"})
        out = r.stdout
        done = out.index("files_batch op=copy items=3 done=3")
        self.assertLess(out.index("sleep_deferred reason=button until=files_done"), done)
        self.assertNotIn("host sleep", out[:done], "no sleep while it copies")
        self.assertLess(done, out.index("sleep_enter reason=button_after_files"))
        for n in ("1.gba", "2.gba", "3.gba"):
            os.remove(os.path.join(self.gba, n))
        # PaperPlane's power-off during the batch: stopped within the bound of one file.
        out = self.term_during(self.batch_script("sleep 8000\nquit\n"))
        m = re.search(r"files_abort job=batch stopped=1 result=cancelled waited_ms=(\d+)", out)
        self.assertTrue(m, out)
        # Stopped and cancelled (the line above): the copy did not run to its end.
        self.assertLess(out.index("files_abort"), out.index("menu_exit"))
        self.assertFalse(os.path.exists(os.path.join(self.gba, "3.gba")))
        self.assertEqual(self.leftovers(), [])

    @linux(LINUX_FS)
    def test_info_on_a_file_a_big_folder_and_a_protected_one(self):
        settings_file(self.games, "time_zone=Europe/Paris\nclock=24\n")
        game = os.path.join(self.inbox, "Zelda - The Minish Cap.gba")
        touch(game, b"z" * 16 * 1024 * 1024)
        os.utime(game, (1794571200, 1794571200))  # 2026-11-13 12:00 UTC: 13:00 in Paris
        for i in range(30):
            touch(os.path.join(self.inbox, "Big", "sub%d" % (i % 3), "f%02d.bin" % i), b"b" * (1000 + i))
        info = "press Y\n" + "press DOWN\n" * 4 + "press A\n"
        # Inbox: Big/, the game. Slowed (30 ms an entry): the count shows as it goes; B closes it.
        script = (FILES_OPEN + TO_INBOX + info + "sleep 400\nsnap counting\npress B\nsnap closed\nwaitfiles\n"
                  "press DOWN\n" + info + "waitfiles\nsnap file\npress B\nquit\n")
        r = self.go(script, env={"PP_FAKE_COPY_DELAY_US": "300000"})
        out = r.stdout
        self.assertRegex(out, r"files_info path=Inbox/Big kind=folder bytes=\d+ files=\d+ dirs=\d+ ms=\d+ result=cancelled")
        self.assertRegex(out, r"files_info path=Inbox/Zelda - The Minish Cap.gba kind=file bytes=16777216 files=0 dirs=0 "
                              r"ms=\d+ result=ok")
        self.assertEqual(self.px("counting", 70, 200), BAR, "the Info panel")
        self.assertNotEqual(self.px("closed", 70, 200), BAR, "closed at once")
        # Not slowed: the whole count; then Roms, protected.
        script = (FILES_OPEN + TO_INBOX + info + "waitfiles\nsnap folder\npress B\npress B\nwaitfiles\n"
                  "press DOWN\npress DOWN\n" + info + "waitfiles\nsnap protected\nquit\n")
        r = self.go(script)
        out = r.stdout
        self.assertRegex(out, r"files_info path=Inbox/Big kind=folder bytes=%d files=30 dirs=3 ms=\d+ result=ok"
                         % sum(1000 + i for i in range(30)))
        self.assertRegex(out, r"files_info path=Roms kind=folder bytes=\d+ files=\d+ dirs=\d+ ms=\d+ result=ok")
        self.assertNotIn("files_copy", out)
        self.assertNotIn("files_lists", out, "Info changes nothing")
        for a, b in (("counting", "folder"), ("folder", "protected")):
            self.assertNotEqual(self.pixels(a), self.pixels(b), f"{a} -> {b}")
        for snap, png in (("counting", "files-89-info-counting"), ("folder", "files-90-info-folder"),
                          ("file", "files-91-info-file"), ("protected", "files-92-info-protected")):
            self.keep(snap, png)

    def test_short_messages_for_paste_and_deselect(self):
        """The wording for nothing to paste, nothing selected, a selection cleared."""
        touch(os.path.join(self.inbox, "a.gba"), b"a")
        actions = lambda n: "press Y\n" + "press DOWN\n" * n + "press A\n"
        script = (FILES_OPEN + TO_INBOX + actions(6) + actions(8) +   # Paste here, Deselect all: nothing
                  actions(0) + "press SELECT\nsnap selected\n" +         # Copy a.gba, then a.gba selected
                  "press Y\nsnap selected-actions\npress B\n" +
                  "press Y\npress DOWN\npress DOWN\npress A\nsnap cleared\nquit\n")  # opens on Paste here: Deselect all
        r = self.go(script)
        self.assertEqual(self.banners(r.stdout), ["Nothing to paste", "Nothing selected", "Copy a.gba",
                                                  "Selection cleared"])
        self.assertNotEqual(self.pixels("selected"), self.pixels("cleared"))
        for snap, png in (("selected", "files-93-one-selected"), ("selected-actions", "files-94-selected-actions")):
            self.keep(snap, png)

    @linux(LINUX_FS)
    def test_folder_into_itself_says_copy_or_move(self):
        """A folder pasted into itself: "Can't copy..." for a copy, "Can't move..." for a move; in a
        batch the skip reason is "Into itself" for both."""
        touch(os.path.join(self.inbox, "Docs", "readme.txt"), b"r")
        touch(os.path.join(self.inbox, "a.gba"), b"a")
        into = "press A\nwaitfiles\npress START\nwaitfiles\n"     # open Docs, paste there
        r = self.go(FILES_OPEN + TO_INBOX + "press Y\npress A\n" + into + "snap copy\nquit\n")
        self.assertEqual(self.banners(r.stdout), ["Copy Docs", "Can't copy a folder into itself"])
        self.keep("copy", "files-97-copy-into-itself")
        r = self.go(FILES_OPEN + TO_INBOX + "press Y\npress DOWN\npress A\n" + into + "snap move\nquit\n")
        self.assertEqual(self.banners(r.stdout), ["Move Docs", "Can't move a folder into itself"])
        r = self.go(FILES_OPEN + TO_INBOX + "press SELECT\npress DOWN\npress SELECT\npress UP\npress Y\npress A\n" +
                    into + "quit\n")
        self.assertEqual(self.banners(r.stdout), ["Copy 2 items", "1 copied. Skipped: 1 (Into itself)"])
        self.assertEqual(sorted(os.listdir(os.path.join(self.inbox, "Docs"))), ["a.gba", "readme.txt"])
        self.assertEqual(self.leftovers(), [])

    def ask_rows(self, name):
        """The delete question's panel (its top rule at x 110) and the rows of text in it: top and
        bottom of the panel, then (first, last) of each run of rows with text."""
        p, thumb, bar = self.pixels(name), bytes(bgr(0x4A5563)), bytes(bgr(0x1C232C))
        at = lambda x, y: p[(y * 720 + x) * 4:(y * 720 + x) * 4 + 3]
        top = next(y for y in range(100, 400) if at(110, y) == thumb)
        bottom = next(y for y in range(top + 2, 480) if at(110, y) != bar)
        runs, prev = [], False
        for y in range(top + 2, bottom):
            ink = any(at(x, y) != bar for x in range(110, 610))
            if ink and not prev:
                runs.append([y, y])
            elif ink:
                runs[-1][1] = y
            prev = ink
        return top, bottom, runs

    def test_delete_question_sized_to_what_it_says(self):
        """The question, "Skipped: 1 (Protected)" only when a protected item is left out, then the
        buttons: no empty band where the line would be, the same gaps either way, centred."""
        for n in ("a.gba", "b.gba"):
            touch(os.path.join(self.inbox, n), b"a")
        delete = "press Y\npress DOWN\npress DOWN\npress DOWN\npress A\n"
        script = (FILES_OPEN + "press SELECT\npress DOWN\npress SELECT\n" + delete + "snap ask\npress B\n"   # Bios, Inbox
                  "press Y\n" + "press DOWN\n" * 8 + "press A\npress A\nwaitfiles\n"                       # Deselect all
                  "press SELECT\npress DOWN\npress SELECT\n" + delete + "snap short\npress B\nquit\n")    # a.gba, b.gba
        r = self.go(script)
        self.assertNotIn("files_delete", r.stdout)
        self.assertTrue(os.path.isdir(self.inbox))
        p, warn = self.pixels("ask"), bytes(bgr(0xF2C14E))
        self.assertTrue(any(p[(y * 720 + x) * 4:(y * 720 + x) * 4 + 3] == warn
                            for y in range(245, 269) for x in range(100, 620)), "Skipped: 1 (Protected)")
        top, bottom, runs = self.ask_rows("ask")
        self.assertEqual((top, bottom), (203, 353), "as the other questions")  # the one-line footer
        self.assertEqual(len(runs), 3, runs)
        gaps = [runs[0][0] - top - 2] + [b[0] - a[1] - 1 for a, b in zip(runs, runs[1:])] + [bottom - runs[-1][1] - 1]
        # "Delete 2 items?" (both titles without descenders): no line, the buttons in its place.
        stop, sbottom, sruns = self.ask_rows("short")
        self.assertEqual(len(sruns), 2, sruns)
        self.assertEqual(sbottom - stop, 108)
        self.assertLessEqual(abs((stop + sbottom) - (top + bottom)), 1, "centred as before")
        sgaps = [sruns[0][0] - stop - 2, sruns[1][0] - sruns[0][1] - 1, sbottom - sruns[1][1] - 1]
        self.assertEqual(sgaps[0], gaps[0], (gaps, sgaps))
        self.assertEqual(sgaps[2], gaps[3], (gaps, sgaps))
        self.assertLessEqual(max(sgaps[1:2] + gaps[1:3]) - min(sgaps[1:2] + gaps[1:3]), 4, (gaps, sgaps))
        q = self.pixels("short")
        self.assertFalse(any(q[(y * 720 + x) * 4:(y * 720 + x) * 4 + 3] == warn
                             for y in range(stop, sbottom) for x in range(100, 620)), "no Skipped line")
        self.keep("ask", "files-95-delete-one-protected-skipped")
        self.keep("short", "files-96-delete-no-skipped-line")

    # ---- Footers' button names in the accent colour, menu-wide ----

    def footer_colours(self, name, c0, c1, x=16, y=512, bg=BAR):  # the footer's text at 508 + 4
        """The colours of the text in columns c0 to c1 (exclusive) of a hint line at x, y."""
        p, seen = self.pixels(name), set()
        for yy in range(y, y + 24):
            for xx in range(x + c0 * 12, x + c1 * 12):
                c = tuple(p[(yy * 720 + xx) * 4:(yy * 720 + xx) * 4 + 3])
                if c != bg:
                    seen.add(c)
        return seen

    def test_recent_games_hint_only_while_it_can_open(self):
        """The home footer's "F Recent" (Recent games' button, chip.h f_name) only with Recent games on."""
        self.go("waitall\nsnap systems\nquit\n")
        self.assertTrue(self.footer_colours("systems", 30, 38))  # "F Recent"
        settings_file(self.games, "game_switcher=off\n")
        self.go("waitall\nsnap systems\nquit\n")
        self.assertEqual(self.footer_colours("systems", 26, 52), set())  # "X Search    Start Settings" alone

    def test_home_hints_with_the_searchs_button(self):
        """The home footer's hints with the search on X, on Select and Off: each button's columns in the accent, the
        actions grey, nothing after "F Recent"."""
        dim, blue = bgr(0x8A94A0), bgr(HINTS["blue"])
        for button, line in (("x", "X Search    Start Settings    F Recent"), ("select", "Select Search    Start Settings    F Recent"),
                             ("off", "Start Settings    F Recent")):
            settings_file(self.games, f"accent=blue\nsearch_button={button}\n")
            self.go("waitall\nsnap systems\nquit\n")
            for m in re.finditer(r"(\S+) (\S+)", line):
                self.assertEqual(self.footer_colours("systems", *m.span(1)), {blue}, (button, m.group()))
                self.assertEqual(self.footer_colours("systems", *m.span(2)), {dim}, (button, m.group()))
            self.assertEqual(self.footer_colours("systems", len(line), 57), set(), button)

    def test_footer_button_names_in_the_accent(self):
        """Button names in a lighter tint of the accent (theme.c: 4.5:1 or more on the footer bar),
        the actions grey; the highlight keeps the accent itself."""
        dim = bgr(0x8A94A0)
        settings_file(self.games, "accent=blue\n")
        self.go("waitall\nsnap systems\nquit\n")
        blue = bgr(HINTS["blue"])
        # "X Search    Start Settings    F Recent": F, Recent games' button, as the V4 names it (chip.h f_name)
        for c0, c1, want in ((0, 1, blue), (2, 8, dim), (12, 17, blue), (18, 26, dim), (30, 31, blue), (32, 38, dim)):
            self.assertEqual(self.footer_colours("systems", c0, c1), {want}, (c0, c1))
        self.assertEqual(self.px("systems", 600, 52 + 5), bgr(ACCENTS["blue"]), "the highlight: the accent")
        self.keep("systems", "footer-00-blue-systems")
        settings_file(self.games, "accent=rose\n")
        self.go("waitall\nsnap systems\npress START\nsnap settings\nquit\n")
        rose = bgr(HINTS["rose"])
        for c0, c1, want in ((0, 1, rose), (2, 8, dim), (12, 17, rose), (18, 26, dim), (30, 31, rose), (32, 38, dim)):
            self.assertEqual(self.footer_colours("systems", c0, c1), {want}, (c0, c1))
        # Settings: "Left/Right Change    B Back"
        for c0, c1, want in ((0, 10, rose), (11, 17, dim), (21, 22, rose), (23, 27, dim)):
            self.assertEqual(self.footer_colours("settings", c0, c1), {want}, (c0, c1))
        self.keep("systems", "footer-01-rose-systems")
        self.keep("settings", "footer-02-rose-settings")
        # Files in violet: a count first (all grey), then the buttons; the delete question's
        # "A Yes     B No" the same; the keyboard's "L1 R1 Cursor" line.
        settings_file(self.games, "accent=violet\n")
        for n in ("a.gba", "b.gba"):
            touch(os.path.join(self.inbox, n), b"x")
        r = self.go(FILES_OPEN + TO_INBOX + "press SELECT\npress DOWN\npress SELECT\nsnap files\n"
                    "press Y\npress DOWN\npress DOWN\npress DOWN\npress A\nsnap ask\npress B\n"
                    "press Y\n" + "press DOWN\n" * 5 + "press A\nsnap kb\npress SELECT\nquit\n")
        violet = bgr(HINTS["violet"])
        # "2 selected    Select Mark    Y Actions    B Back"
        for c0, c1, want in ((0, 10, dim), (14, 20, violet), (21, 25, dim), (29, 30, violet), (31, 38, dim),
                             (42, 43, violet), (44, 48, dim)):
            self.assertEqual(self.footer_colours("files", c0, c1), {want}, (c0, c1))
        ask_x, ask_y = 100 + (520 - 14 * 12) // 2, 278 - 106 // 2 + 60  # the question without a line, centred on 278
        for c0, c1, want in ((0, 1, violet), (2, 5, dim), (10, 11, violet), (12, 14, dim)):
            self.assertEqual(self.footer_colours("ask", c0, c1, x=ask_x, y=ask_y), {want}, (c0, c1))
        # "L1 R1 Cursor", at the right of the line under the text field (y 139: the
        # one-line footer leaves room, so the keyboard's keys grow and it is centred between the bars).
        for c0, c1, want in ((0, 2, violet), (3, 5, violet), (6, 12, dim)):
            self.assertEqual(self.footer_colours("kb", c0, c1, x=16 + 688 - 12 * 12, y=139, bg=bgr(0x101419)),
                             {want}, (c0, c1))
        self.assertNotIn("files_delete", r.stdout)
        self.keep("files", "footer-03-violet-files-selected")
        self.keep("ask", "footer-04-violet-delete-ask")
        self.keep("kb", "footer-05-violet-keyboard")

    def test_every_footer_fits_720_px(self):
        """Every hint line in the sources, with the widest values put in, fits the footer's 57
        columns ((720 - 2 * 16) / 12) uncut, so the two-tone drawing never meets a cut."""
        button = r"(?:A|B|X|Y|Start|Select|Left/Right|L1|L/R|F\+Start|%d)"
        found = []
        for name in ("ui.c", "files_screen.c", "wifi_screen.c", "keyboard.c"):
            for lit in re.findall(r'"((?:[^"\\]|\\.)*)"', source(src_file(name))):
                if re.match(button + r" [A-Za-z]", lit) and ("  " in lit or lit.startswith("B ")):
                    found.append(lit.replace("%d", "9999").replace("%s", "B Back"))
        self.assertGreater(len(found), 20, found)
        for text in found:
            self.assertLessEqual(len(text), 57, text)

    @linux(LINUX_FS)
    def test_stale_temporary_files_go_when_files_opens(self):
        touch(os.path.join(self.inbox, ".pp-tmp-0000abcd", "part.gba"), b"p")
        touch(os.path.join(self.games, "PaperPlane", "files-temp.txt"), b"copy\tInbox/.pp-tmp-0000abcd\n")
        r = self.go("waitall\nsleep 300\nquit\n")
        self.assertTrue(os.path.exists(os.path.join(self.inbox, ".pp-tmp-0000abcd")), "not at the menu's start")
        self.assertNotIn("files_", r.stdout)
        r = self.go(FILES_OPEN + "quit\n")
        self.assertIn("files_cleanup removed=Inbox/.pp-tmp-0000abcd result=ok", r.stdout)
        self.assertEqual(self.leftovers(), [])


# File transfer (src/features/xfer_screen.h, src/features/xfer.h). A stand-in for PaperPlane's ppxfer:
# start writes the summary, the password and the QR code's login token as PaperPlane would (no token
# with FAKE_XFER_NO_TOKEN, as a PaperPlane build without it); stop writes state=off; each call is a line in calls. The summary
# is replaced whole (written beside it, then renamed), as ppxferd writes it: the screen never reads half of it.
XFER_TOKEN = "7m2pq9x4tk3hv8wd"
FAKE_PPXFER = r"""#!/bin/sh
R=$PP_PPXFER_RUN
echo "$1" >>"$R/calls"
case "$1" in
  start)
    [ -n "$FAKE_XFER_ERROR" ] && { printf 'state=off\nerror=%s\n' "$FAKE_XFER_ERROR" >"$R/summary.t"; mv "$R/summary.t" "$R/summary"; exit 1; }
    printf 'k7m2p-x9q4t\n' >"$R/pass"
    [ -n "$FAKE_XFER_NO_TOKEN" ] || printf '7m2pq9x4tk3hv8wd\n' >"$R/token"
    printf 'state=on\npid=1\nurl=http://192.0.2.20/\nip=192.0.2.20\nport=80\nuser=paperplane\nclients=%s\nuploading=0\nuploads=0\n' \
      "${FAKE_XFER_CLIENTS:-0}" >"$R/summary.t"; mv "$R/summary.t" "$R/summary" ;;
  stop)
    sleep "${FAKE_XFER_STOP_S:-0}"
    rm -f "$R/pass" "$R/token"; printf 'state=off\n' >"$R/summary.t"; mv "$R/summary.t" "$R/summary" ;;
esac
exit 0
"""


def qr_texts(png):
    """The text of each QR code in a picture, read by Apple's Core Image (tests/qr_decode.swift), or
    None where that reader is not there (not macOS)."""
    if sys.platform != "darwin" or not shutil.which("swift"):
        return None
    r = subprocess.run(["swift", os.path.join(HERE, "qr_decode.swift"), png], capture_output=True, text=True, timeout=300)
    if r.returncode != 0:
        raise AssertionError("qr_decode.swift: " + r.stderr[-2000:])
    return r.stdout.splitlines()


# The screen open (XFER_OPEN), and the server on (XFER_ON), each waited for by its log line (the script's waitlog), not
# for a fixed time: under load the stand-in's start came after a 400 ms wait.
XFER_OPEN = "waitall\npress START\npress L1\npress UP\npress UP\npress UP\npress UP\npress A\nwaitlog xfer_screen open\n"
XFER_ON = XFER_OPEN + "waitlog xfer_screen on url=\n"


class TestGamesCardWriters(CardSlot, NetappsCase):
    """Whatever else of the menu's writes under the games' folders is stopped before they become another card's: Files,
    File transfer, the scraper, Syncthing."""

    def setUp(self):
        super().setUp()
        self.make_cards()
        self.state(wifi="on", link="COMPLETED", ssid_hex=hx("Home"), ip="192.0.2.20/24", connected="1")

    def play(self, script, serial=None, **env):
        if serial is not None:
            self.put_now(serial)
        r = self.go("waitall\nwait\n" + script + "quit\n", env={**self.card_env(), **env})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        return r.stdout

    def copying(self, size=4500000):
        """The script to a slow copy of Inbox/big.bin into Bios, under way: its temporary file is there."""
        touch(os.path.join(self.games, "Inbox", "big.bin"), b"x" * size)
        rows = settings_rows(self.play("press START\npress L1\n"))
        to = shlex.quote(os.path.join(self.games, "Bios"))
        seen = self.program(f"i=0\nwhile ! ls -A {to} | grep -q pp-tmp && [ $i -lt 500 ]; do sleep 0.02; i=$((i+1)); done\n")
        return ("press START\npress L1\n" + "press DOWN\n" * rows[rows.index("tab-apps") + 1:].index("files") +
                "press A\nwaitfiles\npress DOWN\npress A\nwaitfiles\npress Y\nwait\npress A\nwait\npress B\nwaitfiles\n"
                f"press UP\npress A\nwaitfiles\npress START\nrun {seen}\n")

    def test_a_copy_is_cancelled_before_a_pulled_card_is_let_go(self):
        self.put_now(self.A)
        # Far longer than a loaded machine takes to pull the card; it ends at the cancel.
        out = self.play(self.copying(90000000) + self.pull(self.A) + self.SETTLED, PP_FAKE_COPY_DELAY_US="200000")
        self.assertRegex(out, r" files_abort job=copy stopped=1 result=cancelled ")
        self.assertLess(out.index("files_abort"), out.index("games_card_settle"))
        self.assertIn("files_screen close why=card", out)
        self.assertEqual(bios_files(self.games), [])

    def test_a_card_put_in_waits_for_a_copy(self):
        out = self.play(self.copying() + self.put(self.A) + self.SETTLED, PP_FAKE_COPY_DELAY_US="100000")
        self.assertNotIn("files_abort", out)
        self.assertLess(out.index(" files_copy "), out.index("games_card_settle"))
        self.assertEqual(bios_files(self.games), ["big.bin"])
        self.assertEqual(self.changes(out), [("2", "0")])

    def test_syncthing_is_stopped_for_the_change_and_follows_after_it(self):
        self.service("ppsync", "syncthing")
        touch(os.path.join(self.games, "PaperPlane", "sync", "enabled"), b"1\n")
        calls = os.path.join(self.wrun, "net-calls")
        # The second start finds the card there: its own stop and follow come first.
        for change, times in ((self.put(self.A), 1), (self.pull(self.A), 2)):
            if os.path.exists(calls):
                os.remove(calls)
            start = f"waitlines {3 * times - 3} {calls}\n" if times > 1 else ""
            out = self.play(start + change + self.SETTLED + f"waitlines {3 * times} {calls}\n")  # with ppnet release
            got = [c for c in self.net_calls() if c.startswith("ppsync")]
            self.assertEqual(got, ["ppsync stop card", "ppsync follow card"] * times)
            order = [out.rindex(w) for w in ("netapps_hold held=1", "netapps_card stopped=1", "games_card_settle",
                                             "games_card_change", "netapps_release")]
            self.assertEqual(order, sorted(order))

    def test_nor_does_it_go_on_after_a_game_before_the_card_is_settled(self):
        self.service("ppsync", "syncthing")
        touch(os.path.join(self.games, "PaperPlane", "sync", "enabled"), b"1\n")
        end = os.path.join(self.frames, "end.fb")
        out = self.play("press A\nwait\npress A\ningame snap up\n" + self.pull(self.A, "ingame ") + f"ingame run touch {end}\n" + self.SETTLED,
                        self.A, FAKE_RA_UNTIL="end")
        out = out[out.index(" game_exit "):]
        self.assertLess(out.index("games_card_change"), out.index("netapps_release"))
        self.assertEqual(out.count("netapps_release"), 1)

    def test_a_power_off_from_that_game_leaves_it_held(self):
        self.service("ppsync", "syncthing")
        out = self.play("press A\nwait\npress A\ningame snap up\n" + self.pull(self.A, "ingame ") + "ingame down POWER\nsleep 3000\n",
                        self.A, FAKE_RA_MODE="wait")
        self.assertIn("power_off reason=hold", out)
        self.assertNotIn("netapps_release", out[out.index(" game_exit "):])
        self.assertNotIn("games_card_settle", out)

    def test_the_file_transfer_ends_before_a_pulled_card_and_a_new_one_waits_for_it(self):
        xrun = os.path.join(self.tmp, "ppxfer-run")
        os.makedirs(xrun)
        exec_cache.install(os.path.join(self.wlib, "ppxfer"), FAKE_PPXFER)
        xferd = os.path.join(self.tmp, "ppxferd")
        exec_cache.install(xferd, "#!/bin/sh\n")
        env = {"PP_PPXFER_RUN": xrun, "PP_XFERD": xferd}
        rows = settings_rows(self.play("press START\npress L1\n", **env))
        opened = ("press START\npress L1\n" + "press DOWN\n" * rows[rows.index("tab-apps") + 1:].index("xfer") +
                  "press A\nwaitlog xfer_screen on url=\n")
        out = self.play(opened + self.pull(self.A) + self.SETTLED, self.A, **env)
        self.assertLess(out.index("xfer_screen close why=card"), out.index("games_card_settle"))
        out = self.play(opened + self.put(self.A) + "sleep 300\npress B\n" + self.SETTLED, **env)
        self.assertLess(out.index("xfer_screen close why=back"), out.index("games_card_settle"))

    def test_a_scrapers_run_ends_and_its_job_is_that_cards(self):
        srun = os.path.join(self.tmp, "ppscrape-run")
        os.makedirs(srun)
        exec_cache.install(os.path.join(self.tmp, "pp-scrape"), FAKE_SCRAPE)
        state = os.path.join(self.tmp, "scr-state")
        touch(state, SCR_RUNNING.encode())
        job = os.path.join(self.games, "PaperPlane", "scraper", "run", "job.txt")
        touch(job, b"a job")
        touch(os.path.join(self.games, "PaperPlane", "accounts", "screenscraper.txt"), b"user=tester\npassword=pw\n")
        env = {"PP_SCRAPE": os.path.join(self.tmp, "pp-scrape"), "PP_SCRAPE_RUN": srun, "FAKE_SCR_STATE": state}
        rows = settings_rows(self.play("press START\npress L1\n", **env))
        opened = ("press START\npress L1\n" + "press DOWN\n" * rows[rows.index("tab-apps") + 1:].index("scraper") +
                  "press A\nwaitlog scraper_screen open\n")
        run = opened + "press UP\npress A\nwaitlog run=2\n"
        out = self.play(run + self.pull(self.A) + self.SETTLED, self.A, **env)
        with open(os.path.join(srun, "calls")) as fh:
            self.assertEqual(fh.read().splitlines(), [f"start start --lang en --top {self.place(self.A)}", "term"])
        self.assertLess(out.index("scraper end_run"), out.index("games_card_settle"))
        card = os.path.join(os.path.dirname(job), "card.txt")
        self.assertFalse(os.path.exists(job), "GAMES's own job, from before the run on the card")
        self.assertEqual(self.text(card), "1234ABCD\n")


class TestXfer(WifiCase):
    """The File transfer screen, with stand-ins for ppwifi and ppxfer."""

    def setUp(self):
        super().setUp()
        self.xrun = os.path.join(self.tmp, "ppxfer-run")
        os.makedirs(self.xrun)
        exec_cache.install(os.path.join(self.wlib, "ppxfer"), FAKE_PPXFER)
        xferd = os.path.join(self.tmp, "ppxferd")
        exec_cache.install(xferd, "#!/bin/sh\n")
        self.env.update(PP_PPXFER_RUN=self.xrun, PP_XFERD=xferd)

    def xcalls(self):
        p = os.path.join(self.xrun, "calls")
        if not os.path.exists(p):
            return []
        with open(p) as fh:
            return fh.read().splitlines()

    def write_summary(self, text):
        with open(os.path.join(self.xrun, "summary"), "w") as fh:
            fh.write(text)

    def test_row_only_with_the_server(self):
        self.state(wifi="on", link="COMPLETED", ssid_hex="486f6d65", ip="192.0.2.20/24", connected="1")
        r = self.go("waitall\npress START\npress L1\npress UP\npress UP\npress UP\npress UP\nsnap xfer-row\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.keep("xfer-row", "70-xfer-settings-row")
        os.remove(os.path.join(self.wlib, "ppxfer"))
        r = self.go("waitall\npress START\npress L1\npress UP\npress UP\npress UP\npress UP\npress A\nsleep 300\nquit\n")
        self.assertNotIn("xfer_screen open", r.stdout)

    @linux(LINUX_SPAWN)
    def test_open_starts_shows_and_back_stops(self):
        self.state(wifi="on", link="COMPLETED", ssid_hex="486f6d65", ip="192.0.2.20/24", connected="1")
        r = self.go(XFER_ON + "snap xfer-on\npress B\nwaitlog xfer_cmd word=stop\nwaitlog xfer_screen close\nsnap xfer-closed\nquit\n",
                    env={"FAKE_XFER_CLIENTS": "1"})
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout
        self.assertIn("xfer_screen open wifi_connected=1", out)
        self.assertIn("xfer_cmd word=start", out)
        self.assertIn("xfer_screen on url=set token=1", out)
        # No address and no network name in the log: it is copied into the boot record.
        for detail in ("192.0.2.20", "486f6d65", "Home"):
            self.assertNotIn(detail, out + r.stderr)
        self.assertIn("xfer_cmd word=stop", out)
        self.assertRegex(out, r"xfer_screen close why=back uploads=0 clients_max=1")
        self.assertEqual(self.xcalls(), ["start", "stop"])
        self.assertNotIn("k7m2p-x9q4t", out + r.stderr)
        self.assertNotIn(XFER_TOKEN, out + r.stderr)
        self.keep("xfer-on", "71-xfer-on")
        # The QR code is the address and the login token: a phone that scans it is logged in.
        texts = qr_texts(os.path.join(FRAMES, "71-xfer-on.png"))
        if texts is not None:
            self.assertEqual(texts, ["http://192.0.2.20/?k=" + XFER_TOKEN])
        # The QR code: dark and light modules inside its white box, top right.
        px = self.pixels("xfer-on")
        box = [px[(y * 720 + x) * 4:(y * 720 + x) * 4 + 3] for y in range(60, 276, 3) for x in range(488, 704, 3)]
        self.assertIn(b"\xff\xff\xff", box)
        self.assertIn(b"\x00\x00\x00", box)

    def test_progress_of_an_upload(self):
        self.state(wifi="on", link="COMPLETED", ssid_hex="486f6d65", ip="192.0.2.20/24", connected="1")
        r = self.go(XFER_ON + "snap xfer-idle\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        name = "Pokemon Emerald (Europe).gba".encode().hex()
        self.write_summary("state=on\nurl=http://192.0.2.20/\nuser=paperplane\nclients=2\nuploading=1\n"
                           f"upload_name_hex={name}\nupload_done=6291456\nupload_total=16777216\nuploads=3\n")
        # The password and the login token beside that summary, as ppxfer leaves them. The screen reads them once, when
        # it first finds the summary on (its first poll, here), so they are in place before the stand-in runs; the
        # stand-in only takes the calls and leaves every file as it is.
        with open(os.path.join(self.xrun, "pass"), "w") as fh:
            fh.write("k7m2p-x9q4t\n")
        with open(os.path.join(self.xrun, "token"), "w") as fh:
            fh.write(XFER_TOKEN + "\n")
        exec_cache.install(os.path.join(self.wlib, "ppxfer"), '#!/bin/sh\necho "$1" >>"$PP_PPXFER_RUN/calls"\n')
        r = self.go(XFER_ON + "snap xfer-upload\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.keep("xfer-upload", "72-xfer-upload")
        texts = qr_texts(os.path.join(FRAMES, "72-xfer-upload.png"))
        if texts is not None:
            self.assertEqual(texts, ["http://192.0.2.20/?k=" + XFER_TOKEN])

    def test_without_a_token_the_qr_code_is_the_address(self):
        """A base without the login token (or a token not of its form): the QR code of the address
        alone, as before; the browser then asks for the user and password."""
        self.state(wifi="on", link="COMPLETED", ssid_hex="486f6d65", ip="192.0.2.20/24", connected="1")
        r = self.go(XFER_ON + "snap xfer-no-token\nquit\n", env={"FAKE_XFER_NO_TOKEN": "1"})
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("xfer_screen on url=set token=0", r.stdout)
        self.keep("xfer-no-token", "75-xfer-no-token")
        texts = qr_texts(os.path.join(FRAMES, "75-xfer-no-token.png"))
        if texts is not None:
            self.assertEqual(texts, ["http://192.0.2.20/"])

    def test_without_wifi_offers_the_wifi_screen(self):
        self.state(wifi="off")
        r = self.go(XFER_OPEN + "snap xfer-nowifi\npress A\nwaitlog wifi_screen open\nsnap xfer-to-wifi\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("xfer_screen open wifi_connected=0", r.stdout)
        self.assertIn("xfer_screen close why=wifi_screen", r.stdout)
        self.assertNotIn("xfer_cmd word=start", r.stdout)
        self.assertEqual(self.xcalls(), [])
        self.keep("xfer-nowifi", "73-xfer-no-wifi")

    def test_refused_start_says_why(self):
        self.state(wifi="on", link="COMPLETED", ssid_hex="486f6d65", ip="192.0.2.20/24", connected="1")
        # Until the screen has read the stand-in's refusal, so a slow start of the stand-in (a loaded host) cannot let B
        # come first.
        r = self.go(XFER_OPEN + "waitlog xfer_screen failed\nsnap xfer-failed\npress B\nwaitlog xfer_screen close\nquit\n",
                    env={"FAKE_XFER_ERROR": "no_games"})
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("xfer_screen failed error=no_games", r.stdout)
        self.keep("xfer-failed", "74-xfer-card-not-ready")

    def test_idle_timers_held_while_open(self):
        settings_file(self.games, "screen_off_s=15\nsleep_after_s=900\n")
        self.state(wifi="on", link="COMPLETED", ssid_hex="486f6d65", ip="192.0.2.20/24", connected="1")
        # PP_FAKE_IDLE: 30 s of idle time while it is open, then 15 s from its close (B, then the stop's end).
        r = self.go(XFER_ON + "idle 30\npress B\nwaitlog xfer_screen close\nidle 14\nidle 1\nwaitlog screen_off after_s=15\n"
                    "quit\n", env={"PP_FAKE_IDLE": "1"})
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout
        close = out.index("xfer_screen close")
        self.assertNotIn("screen_off after_s", out[:close])
        self.assertIn("screen_off after_s=15", out[close:])
        self.assertLess(out.index("note host idle 1\n"), out.index("screen_off after_s=15"))

    def test_sleep_stops_it_first(self):
        self.state(wifi="on", link="COMPLETED", ssid_hex="486f6d65", ip="192.0.2.20/24", connected="1")
        r = self.go(XFER_ON + "press POWER\nwaitlog host wifi suspend\nquit\n", env={"PP_FAKE_SLEEP": "1"})
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout
        self.assertIn("xfer_screen close why=sleep", out)
        self.assertLess(out.index("xfer_screen close why=sleep"), out.index("host wifi suspend"))
        self.assertEqual(self.xcalls(), ["start", "stop"])

    @linux(LINUX_SPAWN)
    def test_menu_exit_stops_it(self):
        self.state(wifi="on", link="COMPLETED", ssid_hex="486f6d65", ip="192.0.2.20/24", connected="1")
        r = self.go(XFER_ON + "down POWER\nsleep 1500\nup POWER\npress A\nsleep 300\nquit\n")
        self.assertIn("xfer_cmd word=start", r.stdout)
        if "menu_exit" in r.stdout:
            self.assertLess(r.stdout.index("xfer_screen close why=exit"), r.stdout.index("menu_exit"))


# A stand-in for PaperPlane's ppupdate (src/features/update.h): each call's arguments, one line, each ended by "|", in
# $PAPERPLANE_RUN/update-calls. check: after the frame $FAKE_UPDATE_CHECK_HOLD is snapped (if set), the line
# $FAKE_UPDATE_CHECK (default none; once a download is done, the file found), exit $FAKE_UPDATE_CHECK_RC. install: a
# message on stderr with $FAKE_UPDATE_MSG, the progress lines $FAKE_UPDATE_PROGRESS (default 0 30 60), after the frame
# $FAKE_UPDATE_HOLD is snapped (if set) the line $FAKE_UPDATE_RESULT (default ready; "-": none), exit $FAKE_UPDATE_RC.
# online and download take --channel stable|beta first (anything else: exit 1, as ppupdate's usage). online: after the
# frame $FAKE_ONLINE_HOLD, the line $FAKE_ONLINE (default current; "-": none), exit $FAKE_ONLINE_RC. download: a
# partial file in GAMES/Update grown by 4 bytes, the progress lines $FAKE_DL_PROGRESS (default 0 45), after the frame
# $FAKE_DL_HOLD the result $FAKE_DL_RESULT (default done: the file renamed into place, progress 100, done PATH; "-":
# none), exit $FAKE_DL_RC (default 2). With $FAKE_ONLINE_TERM (online) or $FAKE_DL_TERM (download) set, it waits after
# the hold until SIGTERM (its word in $PAPERPLANE_RUN/update-armed once it takes one), then writes its word to
# $PAPERPLANE_RUN/update-term and ends by the signal, as ppupdate does.
FAKE_PPUPDATE = r"""#!/bin/sh
for a; do printf '%s|' "$a"; done >>"$PAPERPLANE_RUN/update-calls"; echo >>"$PAPERPLANE_RUN/update-calls"
hold() { [ -n "$1" ] || return 0; i=0; while [ ! -e "$PP_FRAMES/$1.fb" ] && [ $i -lt 500 ]; do sleep 0.02; i=$((i+1)); done; }
until_term() {
    [ -n "$2" ] || return 0
    trap "echo $1 >>\"\$PAPERPLANE_RUN/update-term\"; trap - TERM; kill -TERM \$\$" TERM
    echo "$1" >>"$PAPERPLANE_RUN/update-armed"
    i=0; while [ $i -lt 1000 ]; do sleep 0.02; i=$((i+1)); done
}
name=paperplane-a10-mini-v4-1.0.3.update
case $1 in
online|download)
    [ "$2" = --channel ] && { [ "$3" = stable ] || [ "$3" = beta ]; } && [ $# -eq 4 ] || exit 1
    word=$1; shift 3; set -- "$word" "$@" ;;
esac
case $1 in
check)
    hold "$FAKE_UPDATE_CHECK_HOLD"
    if [ -e "$2/Update/$name" ]; then echo "found 1.0.3 $2/Update/$name"; exit 0; fi
    echo "${FAKE_UPDATE_CHECK:-none}"
    exit "${FAKE_UPDATE_CHECK_RC:-0}" ;;
online)
    hold "$FAKE_ONLINE_HOLD"
    until_term online "$FAKE_ONLINE_TERM"
    r=${FAKE_ONLINE:-current}
    [ "$r" = - ] || echo "$r"
    exit "${FAKE_ONLINE_RC:-0}" ;;
download)
    mkdir -p "$2/Update"
    printf 'part' >>"$2/Update/.partial-$name"
    for w in ${FAKE_DL_PROGRESS-0 45}; do echo "progress $w"; done
    hold "$FAKE_DL_HOLD"
    until_term download "$FAKE_DL_TERM"
    r=${FAKE_DL_RESULT:-done}
    if [ "$r" = done ]; then
        mv "$2/Update/.partial-$name" "$2/Update/$name"; echo "progress 100"; echo "done $2/Update/$name"; exit 0
    fi
    [ "$r" = - ] || echo "$r"
    exit "${FAKE_DL_RC:-2}" ;;
install)
    [ -z "$FAKE_UPDATE_MSG" ] || echo "ppupdate: $FAKE_UPDATE_MSG" >&2
    for w in ${FAKE_UPDATE_PROGRESS-0 30 60}; do echo "progress $w"; done
    hold "$FAKE_UPDATE_HOLD"
    r=${FAKE_UPDATE_RESULT:-ready}
    [ "$r" = - ] || echo "$r"
    exit "${FAKE_UPDATE_RC:-0}" ;;
esac
exit 1
"""
RELEASE = "VERSION=1.0.1\nSEQUENCE=1000001\nDEVICE=a10-mini-v4\nCHIP=rk3326\nLAYOUT=1\nLOADER=ppslot\n"
# Settings > Update from the systems page: General opens on its first row, Up goes round to About, Up again to Update.
UPDATE_OPEN = "waitall\npress START\npress UP\npress UP\npress A\n"
BOOTCTL_GOOD = "result=ok action=good valid=1 copy=9 good=4 trial=0 tries=0 last=passed seq=5\nexit 0\n"
BOOTCTL_FAILED = "result=ok action=failed valid=1 copy=8 good=2 trial=0 tries=0 last=failed seq=6\nexit 0\n"


class TestUpdate(Base):
    """Settings > Update with a stand-in ppupdate (src/features/update_screen.h), About's Version, the notice after an
    update, and the test word pp_ignore_power=1."""

    def setUp(self):
        super().setUp()
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        self.fake = os.path.join(self.tmp, "ppupdate")
        exec_cache.install(self.fake, FAKE_PPUPDATE)
        self.release = os.path.join(self.tmp, "paperplane-release")
        with open(self.release, "w") as fh:
            fh.write(RELEASE)
        self.env = {"PP_PPUPDATE": self.fake, "PP_PAPERPLANE_RELEASE": self.release}
        self.file = os.path.join(self.games, "Update", "paperplane-a10-mini-v4 1.0.2 (1).update")

    def go(self, script, env=None, timeout=60):
        e = dict(self.env)
        e.update(env or {})
        return self.menu.go(script, env=e, timeout=timeout)

    def calls(self):
        try:
            with open(os.path.join(self.run_dir, "update-calls")) as fh:
                return [l.rstrip("|").split("|") for l in fh.read().splitlines()]
        except FileNotFoundError:
            return []

    def request(self):
        try:
            with open(os.path.join(self.run_dir, "request")) as fh:
                return fh.read().strip()
        except FileNotFoundError:
            return None

    def found(self):
        return {"FAKE_UPDATE_CHECK": f"found 1.0.2 {self.file}"}

    def test_beta_title_fits_everywhere_on_this_chip(self):
        """The layout check notes no size, step or language where the Update screen's title on the Beta channel falls
        back to "Update" (src/core/ui.c update_check): this chip keeps no Bluetooth room in the title bar
        (tests/test_h700.py TestUpdateBetaTitle has the chip where it does)."""
        r = subprocess.run([BIN], capture_output=True, text=True, timeout=120, stdin=subprocess.DEVNULL,
                           env=dict(os.environ, PP_LAYOUT_CHECK="1", PP_LANG_DIR=LANG_DIR,
                                    PP_THEMES_DIR=os.path.join(ROOT, "out", "theme")))
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("layout_check es 640x480 step 2 (Large) ok", r.stdout)
        self.assertNotIn("Update title without Beta", r.stdout)

    def test_row_only_with_ppupdate_before_about(self):
        r = self.go("waitall\npress START\nwaitlog host settings_rows\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        rows = settings_rows(r.stdout)
        self.assertEqual(rows[rows.index("about") - 1], "update")
        r = self.go("waitall\npress START\nwaitlog host settings_rows\nquit\n", env={"PP_PPUPDATE": self.fake + "-none"})
        self.assertNotIn("update", settings_rows(r.stdout))

    @linux(LINUX_SPAWN)
    def test_each_check_result_and_back(self):
        """The check runs at each opening, the menu drawing meanwhile (an empty body until it answers); each answer has its
        message; B goes back to Settings on the row."""
        r = self.go("waitall\npress START\npress UP\npress UP\nsnap row\npress A\nwaitlog update_cmd word=check\n"
                    "snap checking\nwaitlog update_check result=none\nsnap none\npress B\nwaitlog update_screen close why=back\n"
                    "snap back\nquit\n", env={"FAKE_UPDATE_CHECK_HOLD": "checking"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(self.calls(), [["check", self.games]])
        self.assertEqual(self.pixels("back"), self.pixels("row"))
        self.assertNotEqual(self.pixels("checking"), self.pixels("none"))
        self.keep("row", "96-update-row")
        self.keep("checking", "96-update-checking")
        self.keep("none", "96-update-none")
        frames = {}
        for name, line, result in (("found", f"found 1.0.2 {self.file}", "found version=1.0.2"),
                                   ("invalid", "invalid", "invalid"), ("device", "device", "device"),
                                   ("odd", "something else", "unknown")):
            r = self.go(UPDATE_OPEN + f"waitlog update_check result={result}\nsnap {name}\npress A\nsleep 300\n"
                        f"snap {name}-a\nquit\n", env={"FAKE_UPDATE_CHECK": line,
                                                         "FAKE_UPDATE_CHECK_RC": "0" if name in ("found", "odd") else "2"})
            self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
            frames[name] = self.pixels(name)
            if name != "found":  # A does nothing there
                self.assertEqual(self.pixels(name + "-a"), frames[name])
            self.keep(name, f"96-update-{name}")
        self.assertEqual(frames["odd"], self.pixels("none"))  # an answer in no known form: No update file
        self.assertEqual(len({frames[k] for k in ("found", "invalid", "device")} | {self.pixels("none")}), 4)

    def test_checking_up_to_date_and_reflash(self):
        """Checking... while the check runs; current says Up to date; reflash (check or install) says the reflash
        message. Without Wi-Fi no X in the footer."""
        r = self.go(UPDATE_OPEN + "waitlog update_cmd word=check\nsleep 150\nsnap checking\nwaitlog update_check result=\n"
                    "sleep 150\nquit\n", env={"FAKE_UPDATE_CHECK_HOLD": "checking", "FAKE_UPDATE_CHECK": "current"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        shows = re.findall(r"update_shows_host text=(.*?) hints=(.*)", r.stdout)
        self.assertEqual(shows, [("Checking...", "B Back"), ("Up to date", "B Back")])
        self.assertIn("update_check result=current version=- rc=0", r.stdout)
        r = self.go(UPDATE_OPEN + "waitlog update_check result=\nsleep 150\nquit\n",
                    env={"FAKE_UPDATE_CHECK": "reflash", "FAKE_UPDATE_CHECK_RC": "2"})
        self.assertIn("update_check result=reflash version=- rc=2", r.stdout)
        self.assertIn("update_shows_host text=Reflash needed hints=B Back", r.stdout)
        r = self.go(UPDATE_OPEN + "waitlog update_check result=found\npress A\nwaitlog update_install result=error\nsleep 150\n"
                    "quit\n", env=dict(self.found(), FAKE_UPDATE_RESULT="error reflash", FAKE_UPDATE_RC="2"))
        self.assertIn("update_install result=error error=reflash", r.stdout)
        self.assertIn("update_shows_host text=Reflash needed hints=B Back", r.stdout)

    @linux(LINUX_SPAWN)
    def test_install_progress_then_restart(self):
        """A on the file found: ppupdate install with the path as one argument (spaces kept), its progress shown, keys and
        Power doing nothing meanwhile, then Restarting... and PaperPlane's reboot request."""
        r = self.go(UPDATE_OPEN + "waitlog update_check result=found\npress A\nwaitlog update_progress_host percent=60\n"
                    "press B\npress START\npress POWER\ndown POWER\nsleep 1100\nup POWER\nsleep 200\nsnap installing\n",
                    env=dict(self.found(), FAKE_UPDATE_HOLD="installing", FAKE_UPDATE_MSG="slot 4: written"))
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertEqual(self.calls(), [["check", self.games], ["install", self.file]])
        self.assertIn("update_install start version=1.0.2", out)
        self.assertIn("update_msg slot 4: written", out)
        self.assertRegex(out, r"update_install result=ready version=1.0.2 ms=\d+")
        self.assertIn("restart reason=update", out)
        self.assertEqual(self.request(), "reboot")
        for word in ("update_screen close", "sleep_enter", "screen_off reason", "power_off"):
            self.assertNotIn(word, out)
        self.assertLess(out.index("update_progress_host percent=60"), out.index("restart reason=update"))
        self.assertNotEqual(self.pixels("installing"), self.pixels("restart"))
        self.keep("installing", "96-update-installing")
        self.keep("restart", "96-update-restarting")

    def test_install_errors(self):
        """Each way an install ends without ready: its message, and the screen can be left again."""
        cases = (("error invalid", "2", "invalid"), ("error device", "2", "device"), ("error none", "2", "none"),
                 ("error failed", "3", "failed"), ("-", "3", "end"), ("ready", "1", "end"))
        for result, rc, word in cases:
            r = self.go(UPDATE_OPEN + "waitlog update_check result=found\npress A\nwaitlog update_install result=error\n"
                        "snap after\npress B\nwaitlog update_screen close why=back\nquit\n",
                        env=dict(self.found(), FAKE_UPDATE_RESULT=result, FAKE_UPDATE_RC=rc))
            self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
            self.assertIn(f"update_install result=error error={word}", r.stdout)
            self.assertNotIn("restart", r.stdout)
            self.assertIsNone(self.request())
            if result == "error failed":
                self.keep("after", "96-update-failed")

    def test_battery_rule(self):
        """Below 30 % and not on the charger: the battery line, nothing run; on the charger the install starts."""
        battery(self.sysfs, 29, "Discharging")
        r = self.go(UPDATE_OPEN + "waitbattery\nwaitlog update_check result=found\npress A\nwaitlog update_install refused\n"
                    "snap low\nquit\n", env=self.found())
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("update_install refused why=battery percent=29 valid=1 plugged=0", r.stdout)
        self.assertEqual([c[0] for c in self.calls()], ["check"])
        self.keep("low", "96-update-battery-low")
        os.remove(os.path.join(self.run_dir, "update-calls"))
        battery(self.sysfs, 29, "Charging", ac=1)
        r = self.go(UPDATE_OPEN + "waitbattery\nwaitlog update_check result=found\npress A\nwaitlog update_install result=\nquit\n",
                    env=dict(self.found(), FAKE_UPDATE_RESULT="error failed", FAKE_UPDATE_RC="3"))
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual([c[0] for c in self.calls()], ["check", "install"])

    def test_about_version_row(self):
        """About: Version from the release file, read when the page opens; without the file no such row."""
        script = "waitall\nwaitbattery\npress START\npress UP\npress A\nsnap about\nquit\n"
        r = self.go(script)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        with_version = self.pixels("about")
        self.keep("about", "96-about-version")
        r = self.go(script, env={"PP_PAPERPLANE_RELEASE": self.release + "-none"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotEqual(self.pixels("about"), with_version)

    def write_bootctl(self, text):
        with open(os.path.join(self.run_dir, "bootctl"), "w") as fh:
            fh.write(text)

    def test_notice_after_an_update_once(self):
        """A start with pp_bc=: the notice once PaperPlane's result is there, once a boot; a normal start reads nothing."""
        self.write_bootctl(BOOTCTL_GOOD)
        r = self.go("waitall\nwaitlog update_notice kind=\nsnap notice\npress DOWN\nsnap gone\nquit\n", env={"pp_bc": "trial"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("update_notice wait bc=trial", r.stdout)
        self.assertIn("update_notice kind=updated version=1.0.1", r.stdout)
        self.assertIn("host banner Updated to 1.0.1", r.stdout)
        self.assertNotEqual(self.pixels("notice"), self.pixels("gone"))
        self.keep("notice", "96-update-notice-updated")
        # The menu started again in the same boot: no second notice.
        r = self.go("waitall\nsleep 600\nquit\n", env={"pp_bc": "trial"})
        self.assertNotIn("update_notice", r.stdout)
        self.assertNotIn("host banner", r.stdout)
        os.remove(os.path.join(self.run_dir, "update-notice"))
        self.write_bootctl(BOOTCTL_FAILED)
        r = self.go("waitall\nwaitlog update_notice kind=\nsnap notice\nquit\n", env={"pp_bc": "fallback"})
        self.assertIn("update_notice kind=not_installed", r.stdout)
        self.assertIn("host banner Update not installed", r.stdout)
        self.keep("notice", "96-update-notice-not-installed")
        # A normal start: nothing of it, whatever the run folder holds.
        os.remove(os.path.join(self.run_dir, "update-notice"))
        r = self.go("waitall\nsleep 600\nquit\n")
        self.assertNotIn("update_notice", r.stdout)
        self.assertFalse(os.path.exists(os.path.join(self.run_dir, "update-notice")))

    def test_notice_waits_for_the_result(self):
        """The result file comes after the first frame (boot.sh): the menu waits for it, and a refusal shows nothing."""
        r = self.go("waitall\nwaitlog update_notice wait\nsleep 400\nsnap before\nquit\n", env={"pp_bc": "trial"})
        self.assertNotIn("update_notice kind=", r.stdout)
        self.write_bootctl("result=refused action=good valid=1 copy=8 good=2 trial=0 tries=0 last=none seq=4\nexit 2\n")
        r = self.go("waitall\nwaitlog update_notice none\nquit\n", env={"pp_bc": "trial"})
        self.assertIn("update_notice none why=result", r.stdout)
        self.assertNotIn("host banner", r.stdout)

    def test_ignore_power_word(self):
        """pp_ignore_power=1: outside an install Power works as on any image (a tap sleeps, a hold powers off); while an
        update installs it does nothing, as on any image. Logged once, only with the word."""
        settings_file(self.games, "power_button=off\n")
        word = {"pp_ignore_power": "1", "PP_FAKE_SLEEP": "1"}
        r = self.go("wait\nwaitbattery\npress POWER\nwaitlog sleep_enter reason=button\nquit\n", env=word)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("ignore_power on=1", r.stdout)
        r = self.go("wait\ndown POWER\nsleep 1300\nup POWER\nsleep 300\n", env=word)
        self.assertIn("power_off", r.stdout)
        self.assertEqual(self.request(), "poweroff")
        os.unlink(os.path.join(self.run_dir, "request"))
        r = self.go(UPDATE_OPEN + "waitlog update_check result=found\npress A\nwaitlog update_progress_host percent=60\n"
                    "press POWER\ndown POWER\nsleep 1300\nup POWER\nsleep 200\n",
                    env=dict(self.found(), FAKE_UPDATE_HOLD="installing", **word))
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("restart reason=update", r.stdout)
        for w in ("sleep_enter", "screen_off reason", "power_off"):
            self.assertNotIn(w, r.stdout)
        self.assertEqual(self.request(), "reboot")
        r = self.go("wait\ndown POWER\nsleep 1300\nup POWER\nsleep 300\n", env={"PP_FAKE_SLEEP": "1"})
        self.assertNotIn("ignore_power", r.stdout)
        self.assertIn("power_off", r.stdout)


class TestUpdateOnline(WifiCase):
    """Settings > Update's check over the network and its download (src/features/update_screen.h), with stand-ins for
    ppupdate, ppwifi and curl: the X action only with Wi-Fi and curl, Wi-Fi off or not connected, every answer of
    ppupdate online and download, the progress, B and a sleep stopping either (SIGTERM, the partial kept)."""

    AVAILABLE = "available 1.0.3 187654321"
    NAME = "paperplane-a10-mini-v4-1.0.3.update"
    X_HINTS = "X Check for updates    B Back"

    def setUp(self):
        super().setUp()
        self.fake = os.path.join(self.tmp, "ppupdate")
        exec_cache.install(self.fake, FAKE_PPUPDATE)
        self.curl = os.path.join(self.tmp, "curl")
        exec_cache.install(self.curl, "#!/bin/sh\nexit 0\n")
        self.release = os.path.join(self.tmp, "paperplane-release")
        with open(self.release, "w") as fh:
            fh.write(RELEASE)
        self.env.update(PP_PPUPDATE=self.fake, PP_PAPERPLANE_RELEASE=self.release, PP_CURL=self.curl)
        self.connected()

    def connected(self):
        self.state(wifi="on", link="COMPLETED", ssid_hex=hx("Home"), ip="192.0.2.20/24", connected="1")

    def calls(self):
        try:
            with open(os.path.join(self.run_dir, "update-calls")) as fh:
                return [l.rstrip("|").split("|") for l in fh.read().splitlines()]
        except FileNotFoundError:
            return []

    def armed(self, n):
        """The script's wait for the stand-in's Nth SIGTERM trap (FAKE_PPUPDATE)."""
        return f"waitlines {n} {os.path.join(self.run_dir, 'update-armed')}\n"

    def terms(self):
        try:
            with open(os.path.join(self.run_dir, "update-term")) as fh:
                return fh.read().split()
        except FileNotFoundError:
            return []

    def shows(self, out):
        """What the screen said, in order: (text, hints)."""
        return [tuple(m) for m in re.findall(r"update_shows_host text=(.*?) hints=(.*)", out)]

    def online(self, line, keys="", env=None):
        e = {"FAKE_ONLINE": line}
        e.update(env or {})
        return self.go(UPDATE_OPEN + "waitlog update_check result=\npress X\nwaitlog update_online result=\nsleep 150\n" + keys +
                       "quit\n", env=e)

    def test_check_for_updates_only_with_wifi_and_curl(self):
        """With Wi-Fi and curl X is in the footer; without curl, or on an image without Wi-Fi, it is not, and X runs
        nothing."""
        r = self.go(UPDATE_OPEN + "waitlog update_check result=none\nsleep 150\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(self.shows(r.stdout)[-1], ("No update file", self.X_HINTS))
        for env in ({"PP_CURL": self.curl + "-none"}, {"PP_PPWIFI_CONF": self.conf + "-none"}):
            os.remove(os.path.join(self.run_dir, "update-calls"))
            r = self.go(UPDATE_OPEN + "waitlog update_check result=none\npress X\nsleep 400\nsnap screen\nquit\n", env=env)
            self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
            self.assertEqual(self.shows(r.stdout), [("Checking...", "B Back"), ("No update file", "B Back")])
            self.assertEqual(self.calls(), [["check", self.games]])
            self.assertNotIn("update_online", r.stdout)

    def test_update_channel_row_only_where_the_check_can_run(self):
        """Settings > General > Update channel: right above Update, only with ppupdate, Wi-Fi and curl; Stable by
        default."""
        r = self.go("waitall\npress START\nwaitlog host settings_rows\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        rows = settings_rows(r.stdout)
        self.assertEqual(rows[rows.index("update") - 2:rows.index("update") + 2],
                         ["diag-logs", "update-channel", "update", "about"])
        for env in ({"PP_CURL": self.curl + "-none"}, {"PP_PPWIFI_CONF": self.conf + "-none"},
                    {"PP_PPUPDATE": self.fake + "-none"}):
            with self.subTest(env=env):
                r = self.go("waitall\npress START\nwaitlog host settings_rows\nquit\n", env=env)
                self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
                self.assertNotIn("update-channel", settings_rows(r.stdout))

    def test_beta_channel(self):
        """Update channel at Beta: kept in settings.txt; the Update screen's title says Beta and its check and download
        read the Beta channel; back at Stable, the Stable channel again."""
        settings = os.path.join(self.games, "PaperPlane", "settings.txt")
        r = self.go("waitall\npress START\npress UP\npress UP\npress UP\nsnap stable\npress RIGHT\nsnap beta\n"
                    "waitlog settings_saved\npress DOWN\npress A\nwaitlog update_check result=\npress X\n"
                    "waitlog update_online result=\npress A\nwaitlog update_download result=\nwaitlog update_check result=\n"
                    "quit\n", env={"FAKE_ONLINE": self.AVAILABLE})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotEqual(self.pixels("stable"), self.pixels("beta"))
        with open(settings) as fh:
            self.assertIn("\nupdate_channel=beta\n", fh.read())
        self.assertIn("update_screen open channel=beta", r.stdout)
        self.assertIn("update_title_host Update \u00b7 Beta", r.stdout)
        g = self.games
        self.assertEqual(self.calls(), [["check", g], ["online", "--channel", "beta", g],
                                        ["download", "--channel", "beta", g], ["check", g]])
        os.remove(os.path.join(self.run_dir, "update-calls"))
        r = self.go("waitall\npress START\npress UP\npress UP\npress UP\npress LEFT\nwaitlog settings_saved\npress DOWN\n"
                    "press A\nwaitlog update_check result=\npress X\nwaitlog update_online result=\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        with open(settings) as fh:
            self.assertIn("\nupdate_channel=stable\n", fh.read())
        self.assertIn("update_title_host Update\n", r.stdout)
        self.assertEqual(self.calls()[1], ["online", "--channel", "stable", g])

    def test_the_channel_changed_with_no_choice_turns_diagnostic_logs_on_or_off_at_once(self):
        lib = os.path.join(self.tmp, "lib")
        os.makedirs(lib)
        exec_cache.install(os.path.join(lib, "logger.sh"), '#!/bin/sh\necho "$*" >>"$PAPERPLANE_RUN/logger-calls"\n')
        env = {"PAPERPLANE_LIB": lib}
        diag, calls = os.path.join(self.run_dir, "diag"), os.path.join(self.run_dir, "logger-calls")
        settings = os.path.join(self.games, "PaperPlane", "settings.txt")
        r = self.go("waitall\npress START\npress UP\npress UP\npress UP\npress RIGHT\nwaitlog diag_logs on=1\n"
                    "waitlog settings_saved\nrun test -f " + diag + "\npress UP\nsnap diag-on\npress DOWN\npress LEFT\n"
                    "waitlog diag_logs on=0\nwaitlog settings_saved\npress UP\nsnap diag-off\nquit\n", env=env)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertRegex(r.stdout, r" diag_logs on=1 wake_rc=0\n")
        with open(calls) as fh:
            self.assertEqual(fh.read(), "wake diag\n")
        self.assertFalse(os.path.exists(diag))
        self.assertNotEqual(self.pixels("diag-on"), self.pixels("diag-off"), "the Diagnostic logs row shows it")
        with open(settings) as fh:
            saved = fh.read()
        self.assertIn("\nupdate_channel=stable\n", saved)
        self.assertNotIn("diag", saved)
        # Chosen off: Beta leaves it off.
        with open(settings, "w") as fh:
            fh.write("diag_logs=off\n")
        r = self.go("waitall\npress START\npress UP\npress UP\npress UP\npress RIGHT\nwaitlog settings_saved\nquit\n",
                    env=env)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotIn(" diag_logs on=", r.stdout)
        with open(settings) as fh:
            saved = fh.read()
        self.assertIn("\ndiag_logs=off\n", saved)
        self.assertIn("\nupdate_channel=beta\n", saved)

    def test_beta_counts_only_where_the_check_can_run(self):
        """A settings file with Beta on an image without curl: no Update channel row, the title Update."""
        os.makedirs(os.path.join(self.games, "PaperPlane"), exist_ok=True)
        with open(os.path.join(self.games, "PaperPlane", "settings.txt"), "w") as fh:
            fh.write("update_channel=beta\n")
        r = self.go(UPDATE_OPEN + "waitlog update_check result=\nquit\n", env={"PP_CURL": self.curl + "-none"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("update_screen open channel=stable", r.stdout)
        self.assertIn("update_title_host Update\n", r.stdout)

    def test_wifi_off_and_not_connected(self):
        """X with Wi-Fi off says so and runs nothing; on but not connected: Failed to connect."""
        self.state(wifi="off")
        r = self.go(UPDATE_OPEN + "waitlog update_check result=none\npress X\nwaitlog update_online refused\nsleep 150\n"
                    "snap off\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("update_online refused why=wifi_off", r.stdout)
        self.assertEqual(self.shows(r.stdout)[-1], ("Wi-Fi is off", self.X_HINTS))
        self.keep("off", "96-update-wifi-off")
        self.state(wifi="on", link="SCANNING", connected="0")
        r = self.go(UPDATE_OPEN + "waitlog update_check result=none\npress X\nwaitlog update_online refused\nsleep 150\nquit\n")
        self.assertIn("update_online refused why=not_connected", r.stdout)
        self.assertEqual(self.shows(r.stdout)[-1], ("Failed to connect", self.X_HINTS))
        self.assertEqual([c[0] for c in self.calls()], ["check", "check"])

    def test_each_online_answer(self):
        """Checking... while ppupdate online runs (B Cancel), then each answer's message."""
        r = self.go(UPDATE_OPEN + "waitlog update_check result=\npress X\nwaitlog update_cmd word=online\nsleep 150\n"
                    "snap online\nwaitlog update_online result=\nsleep 150\nsnap available\nquit\n",
                    env={"FAKE_ONLINE": self.AVAILABLE, "FAKE_ONLINE_HOLD": "online"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(self.calls(), [["check", self.games], ["online", "--channel", "stable", self.games]])
        self.assertEqual(self.shows(r.stdout)[-2:], [("Checking...", "B Cancel"),
                                                      ("Update available \u00b7 1.0.3", "A Download    " + self.X_HINTS)])
        self.assertRegex(r.stdout, r"update_online result=available version=1.0.3 rc=0 ms=\d+")
        self.keep("online", "96-update-online-checking")
        self.keep("available", "96-update-available")
        for line, rc, word, text in (("current", "0", "current", "Up to date"), ("error connect", "2", "connect", "Failed to connect"),
                                     ("error invalid", "2", "invalid", "Update file not valid"),
                                     ("error reflash", "2", "reflash", "Reflash needed"),
                                     ("something else", "0", "unknown", "Failed to connect"), ("-", "1", "unknown", "Failed to connect")):
            r = self.online(line, "snap screen\n", env={"FAKE_ONLINE_RC": rc})
            self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
            self.assertIn(f"update_online result={word} ", r.stdout)
            self.assertEqual(self.shows(r.stdout)[-1], (text, self.X_HINTS))
            if word == "current":
                self.keep("screen", "96-update-up-to-date")
            if word == "connect":
                self.keep("screen", "96-update-cant-connect")

    def test_online_current_keeps_the_file_found(self):
        """Nothing newer over the network while a newer file is on GAMES: that file stays on offer."""
        found = f"found 1.0.2 {self.games}/Update/paperplane-a10-mini-v4-1.0.2.update"
        r = self.online("current", env={"FAKE_UPDATE_CHECK": found})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(self.shows(r.stdout)[-1], ("Update file found \u00b7 1.0.2", "A Install    " + self.X_HINTS))

    def test_download_then_the_file_found(self):
        """A Download: its progress with the bar (B Cancel), then the check again finds the file: Install."""
        r = self.online(self.AVAILABLE, "press A\nwaitlog update_progress_host percent=45\nsleep 150\nsnap downloading\n"
                        "waitlog update_check result=found\nsleep 150\nsnap found\n", env={"FAKE_DL_HOLD": "downloading"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        g = self.games
        self.assertEqual(self.calls(), [["check", g], ["online", "--channel", "stable", g],
                                        ["download", "--channel", "stable", g], ["check", g]])
        self.assertIn("update_download start version=1.0.3", r.stdout)
        self.assertRegex(r.stdout, r"update_download result=done error=- rc=0 progress=100 ms=\d+")
        shows = self.shows(r.stdout)
        self.assertIn(("Downloading... 45%", "B Cancel"), shows)
        self.assertEqual(shows[-1], ("Update file found \u00b7 1.0.3", "A Install    " + self.X_HINTS))
        self.assertTrue(os.path.exists(os.path.join(g, "Update", self.NAME)))
        self.keep("downloading", "96-update-downloading")

    def test_download_answers(self):
        """Each way a download ends without the file: its message."""
        for result, rc, text in (("error nospace", "2", "Not enough space on GAMES"), ("error connect", "2", "Failed to connect"),
                                 ("error invalid", "2", "Update file not valid"), ("error reflash", "2", "Reflash needed"),
                                 ("error failed", "3", "Update not installed"), ("-", "3", "Update not installed"),
                                 ("current", "0", "Up to date")):
            os.makedirs(os.path.join(self.games, "Update"), exist_ok=True)
            for f in os.listdir(os.path.join(self.games, "Update")):
                os.remove(os.path.join(self.games, "Update", f))
            r = self.online(self.AVAILABLE, "press A\nwaitlog update_download result=\nsleep 150\nsnap screen\n",
                            env={"FAKE_DL_RESULT": result, "FAKE_DL_RC": rc})
            self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
            self.assertEqual(self.shows(r.stdout)[-1], (text, self.X_HINTS), result)
            self.assertEqual(self.calls()[-1][0], "download")
            os.remove(os.path.join(self.run_dir, "update-calls"))
            if result == "error nospace":
                self.keep("screen", "96-update-no-space")

    @linux(LINUX_SPAWN)
    def test_b_stops_them(self):
        """B during the online check or the download: SIGTERM, the partial file kept, the screen back as before; the next
        Download starts again."""
        r = self.go(UPDATE_OPEN + "waitlog update_check result=none\npress X\nwaitlog update_cmd word=online\n" + self.armed(1) +
                    "press B\nwaitlog update_online stopped\nsleep 150\nquit\n", env={"FAKE_ONLINE_TERM": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertRegex(r.stdout, r"update_online stopped why=back progress=0 waited_ms=\d+ killed=0")
        self.assertEqual(self.terms(), ["online"])
        self.assertEqual(self.shows(r.stdout)[-1], ("No update file", self.X_HINTS))
        partial = os.path.join(self.games, "Update", ".partial-" + self.NAME)
        os.remove(os.path.join(self.run_dir, "update-calls"))
        os.remove(os.path.join(self.run_dir, "update-armed"))
        r = self.online(self.AVAILABLE, "press A\nwaitlog update_progress_host percent=45\n" + self.armed(1) + "press B\n"
                        "waitlog update_download stopped\nsleep 150\npress A\nwaitlog update_progress_host percent=45\n" +
                        self.armed(2) + "press B\nwaitlog update_download stopped\nsleep 150\n", env={"FAKE_DL_TERM": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertRegex(r.stdout, r"update_download stopped why=back progress=45 waited_ms=\d+ killed=0")
        self.assertEqual(self.terms(), ["online", "download", "download"])
        self.assertEqual([c[0] for c in self.calls()], ["check", "online", "download", "download"])
        with open(partial) as fh:
            self.assertEqual(fh.read(), "partpart")  # kept, and grown by the second
        self.assertEqual(self.shows(r.stdout)[-1], ("Update available \u00b7 1.0.3", "A Download    " + self.X_HINTS))
        self.assertNotIn("update_screen close why=back", r.stdout)

    @linux(LINUX_SPAWN)
    def test_sleep_and_power_off_stop_a_download(self):
        """Power is not held back: a sleep stops the download first (the screen back on Download after the wake), and
        powering off stops it at the menu's end."""
        r = self.online(self.AVAILABLE, "press A\nwaitlog update_progress_host percent=45\n" + self.armed(1) + "press POWER\n"
                        "waitlog sleep_wake\nsleep 300\n", env={"FAKE_DL_TERM": "1", "PP_FAKE_SLEEP": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertIn("update_download stopped why=sleep", out)
        self.assertLess(out.index("update_download stopped why=sleep"), out.index("sleep_wake"))
        self.assertEqual(self.terms(), ["download"])
        self.assertEqual(self.shows(out)[-1], ("Update available \u00b7 1.0.3", "A Download    " + self.X_HINTS))
        r = self.online(self.AVAILABLE, "press A\nwaitlog update_progress_host percent=45\n" + self.armed(2) + "down POWER\nsleep 1300\n"
                        "up POWER\nsleep 300\n", env={"FAKE_DL_TERM": "1", "PP_FAKE_SLEEP": "1"})
        self.assertIn("update_download stopped why=exit", r.stdout)
        self.assertLess(r.stdout.index("update_download stopped why=exit"), r.stdout.index("menu_exit"))
        self.assertEqual(self.terms(), ["download", "download"])

    def test_idle_timers_held_while_downloading(self):
        """The screen-off timer does not run while a download runs: 90 s of idle time (the idle clock moved by the
        script, PP_FAKE_IDLE) and the screen stays on; without the download it goes off at 60 s."""
        settings_file(self.games, "screen_off_s=60\nsleep_after_s=900\n")
        env = {"FAKE_DL_TERM": "1", "PP_FAKE_IDLE": "1"}
        r = self.online(self.AVAILABLE, "press A\nwaitlog update_progress_host percent=45\nidle 90\n", env=env)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotIn("screen_off after_s", r.stdout)
        r = self.online(self.AVAILABLE, "idle 90\nwaitlog screen_off after_s=60\n", env=env)
        self.assertIn("screen_off after_s=60", r.stdout)


class TestVendored(unittest.TestCase):
    """Files copied unchanged from a pinned source (third_party/pins.json "vendored")."""

    def test_hashes(self):
        import hashlib
        import json
        with open(os.path.join(ROOT, "third_party", "pins.json")) as fh:
            pins = json.load(fh)["sources"]
        n = 0
        for name, p in pins.items():
            for rel, want in p.get("vendored", {}).items():
                with open(os.path.join(ROOT, rel), "rb") as fh:
                    self.assertEqual(hashlib.sha256(fh.read()).hexdigest(), want, f"{rel} ({name}) changed")
                n += 1
        self.assertGreaterEqual(n, 2)


class TestSystemLists(unittest.TestCase):
    """One table of every system (src/core/systems.c) and one list per chip (src/core/systems.h): everything that depends
    on the set of systems follows the chip's list (scripts/systems_list.py)."""

    def setUp(self):
        sys.path.insert(0, os.path.join(ROOT, "scripts"))
        import systems_list
        self.sl = systems_list

    def test_every_listed_system_has_a_row_and_an_icon(self):
        sys.path.insert(0, os.path.join(ROOT, "art", "icons"))
        import icons
        keys = [k for k, _fn in icons.ICONS]
        rows = list(self.sl.system_cores()) + self.sl.core_less()
        for chip in self.sl.CHIPS:
            for s in self.sl.chip_systems(chip):
                self.assertIn(s, rows, chip)
                self.assertIn(s, keys, chip)

    def test_a_systems_folder_has_es_des_name(self):
        with open(os.path.join(ROOT, "tools", "themec", "keys.h")) as fh:
            text = fh.read()
        themes = text[text.index("#define TK_SYSTEM_THEMES"):]
        self.assertEqual(self.sl.system_folders(), dict(re.findall(r'X\("(\w+)", "([^"]+)"\)', themes)))

    def test_the_games_readme_rows_are_the_chips_list(self):
        """Every chip's README (rendered from frontend/templates/games-readme.txt.in) lists its systems, Ports last
        (the RK3326's has the H700's two lines: Ports on every device)."""
        for chip, device in (("rk3326", None), ("h700", None), ("h700", "rg34xx"), ("h700", "rg40xxh"),
                             ("h700", "rg35xx-plus"), ("h700", "rg35xx-sp"), ("h700", "rg40xxv"), ("h700", "rgcubexx"),
                             ("h700", "rg35xx-h"), ("h700", "rg35xx-pro"), ("h700", "rg34xx-sp"), ("h700", "rg28xx")):
            with open(os.path.join(rendered(chip, device), "games-readme.txt")) as fh:
                rows = re.findall(r"^Roms/([\w-]+)/ ", fh.read(), re.M)
            self.assertEqual(rows, [self.sl.folder_of(s) for s in self.sl.chip_systems(chip)], (chip, device))

    def test_the_rg34xx_readme_is_the_rg_sps_without_the_lid(self):
        """The RG34XX's GAMES README (make_frontend.py --device rg34xx): the RG SP's with two changes (the lid line
        dropped, the game's sleep line without the lid), and nothing else."""
        with open(os.path.join(rendered("h700"), "games-readme.txt")) as fh:
            sp = fh.read().splitlines()
        with open(os.path.join(rendered("h700", "rg34xx"), "games-readme.txt")) as fh:
            rg34 = fh.read().splitlines()
        want = [l.replace("Tap Power or close the lid: sleep, and the game", "Tap Power: sleep, and the game")
                for l in sp if l != "  Close the lid: sleep. Open it to wake."]
        self.assertEqual(rg34, want)
        self.assertEqual(len(sp) - len(rg34), 1)
        self.assertNotIn("lid", "\n".join(rg34))

    def test_the_other_models_readmes(self):
        """The RG35XX Plus, the RG40XX V, the RG35XX H and the RG35XX Pro have no lid: the RG34XX's README. The RG28XX's
        is the RG34XX's without Tailscale and Syncthing (no Wi-Fi). The RG35XX SP and the RG34XX SP have a lid: the RG
        SP's. The RG CubeXX's is the RG34XX's with the picture size of its 720x720 layout's box."""
        def text(device=None):
            with open(os.path.join(rendered("h700", device), "games-readme.txt")) as fh:
                return fh.read()
        rg34 = text("rg34xx")
        self.assertEqual(text("rg35xx-plus"), rg34)
        self.assertEqual(text("rg40xxv"), rg34)
        self.assertEqual(text("rg35xx-h"), rg34)
        self.assertEqual(text("rg35xx-pro"), rg34)
        no_wifi = re.sub(r"PaperPlane/tailscale/.*?(?=\n\nButtons in the menu:)\n", "", rg34, flags=re.S)
        self.assertNotIn("Tailscale", no_wifi)
        self.assertEqual(text("rg28xx"), no_wifi)
        self.assertEqual(text("rg35xx-sp"), text())
        self.assertEqual(text("rg34xx-sp"), text())
        self.assertEqual(text("rgcubexx"), rg34.replace("about 300 x 392 is ideal", "about 300 x 416 is ideal"))
        self.assertNotEqual(text("rgcubexx"), rg34)

    def test_the_rg40xxh_readme_is_the_rg34xxs(self):
        """The RG40XXH has no lid either: its GAMES README is the RG34XX's."""
        with open(os.path.join(rendered("h700", "rg34xx"), "games-readme.txt")) as fh:
            rg34 = fh.read()
        with open(os.path.join(rendered("h700", "rg40xxh"), "games-readme.txt")) as fh:
            self.assertEqual(fh.read(), rg34)

    def test_the_lists(self):
        """Nintendo 64 after Super Nintendo and Dreamcast after 32X, with their two cores, on both chips (the V4, the
        R36S and the H700 devices): both chips list the same systems, WonderSwan (WSC's core) and Supervision (Potator)
        after WonderSwan Color, Arcade and Neo Geo with one core, Ports (no core) last."""
        rk = self.sl.chip_systems("rk3326")
        self.assertEqual(rk, ["GBA", "GBC", "GB", "SGB", "NES", "SNES", "N64", "MD", "SMS", "GG", "SG1000", "SEGACD",
                              "32X", "DC", "PS", "PSP", "PCE", "AMIGA", "NDS", "ARCADE", "NEOGEO", "NGP", "NGPC", "WSC", "WS", "SUPA", "A2600", "LYNX",
                              "PKM", "PICO8", "PORTS"])
        cores = dict(self.sl.system_cores())
        self.assertEqual((cores["WS"], cores["SUPA"]), (cores["WSC"], "potator_libretro.so"))
        self.assertEqual((cores["ARCADE"], cores["NEOGEO"]), ("fbneo_libretro.so",) * 2)
        self.assertEqual(self.sl.chip_systems("h700"), rk)
        self.assertEqual(self.sl.core_less(), ["PORTS"])
        self.assertEqual(self.sl.chip_cores("h700"), self.sl.chip_cores("rk3326"))
        self.assertIn("parallel_n64_libretro.so", self.sl.chip_cores("rk3326"))
        self.assertIn("flycastvl_libretro.so", self.sl.chip_cores("rk3326"))
        self.assertIn("ppsspp_libretro.so", self.sl.chip_cores("rk3326"))
        with open(BIN, "rb") as fh:  # the host's rk3326 build: N64 at 640x480, as on the H700
            blob = fh.read()
        self.assertIn(b'parallel-n64-screensize = "640x480"', blob)
        self.assertNotIn(b'parallel-n64-screensize = "320x240"', blob)


class TestFileopsPin(unittest.TestCase):
    """src/features/fileops.c and .h are PaperPlane's (src/features/fileops.pin, scripts/sync_fileops.sh): they must be
    the copies the pin names. With PAPERPLANE_BASE set to a PaperPlane checkout, also PaperPlane's files at
    the pinned commit, and PaperPlane's current ones (a newer PaperPlane commit means: sync)."""

    @staticmethod
    def pin():
        out = {}
        with open(os.path.join(ROOT, "src", "features", "fileops.pin")) as fh:
            for line in fh:
                line = line.strip()
                if line and not line.startswith("#") and "=" in line:
                    k, v = line.split("=", 1)
                    out[k] = v
        return out

    @staticmethod
    def sha(data):
        import hashlib
        return hashlib.sha256(data).hexdigest()

    def test_copies_are_the_pinned_ones(self):
        pin = self.pin()
        for n in ("fileops.c", "fileops.h"):
            with open(src_file(n), "rb") as fh:
                self.assertEqual(self.sha(fh.read()), pin.get(n),
                                 f"src/features/{n} differs from src/features/fileops.pin: change it in PaperPlane, then scripts/sync_fileops.sh")

    @unittest.skipUnless(os.environ.get("PAPERPLANE_BASE"), "set PAPERPLANE_BASE to a PaperPlane checkout")
    def test_copies_are_the_bases(self):
        base, pin = os.environ["PAPERPLANE_BASE"], self.pin()
        for n in ("fileops.c", "fileops.h"):
            with open(os.path.join(base, "tools", "xfer", n), "rb") as fh:
                self.assertEqual(self.sha(fh.read()), pin[n], f"PaperPlane's {n} is newer: scripts/sync_fileops.sh")


class TestDeviceFactsDefault(unittest.TestCase):
    """src/core/device_facts_default.h, the built-in facts, is what PaperPlane's device data gives
    (scripts/gen_device_facts.py --check). With PAPERPLANE_BASE set to a PaperPlane checkout."""

    @unittest.skipUnless(os.environ.get("PAPERPLANE_BASE"), "set PAPERPLANE_BASE to a PaperPlane checkout")
    def test_the_built_in_facts_are_the_data(self):
        r = subprocess.run([sys.executable, "-I", os.path.join(ROOT, "scripts", "gen_device_facts.py"), "--check"],
                           capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)

    @unittest.skipUnless(os.environ.get("PAPERPLANE_BASE"), "set PAPERPLANE_BASE to a PaperPlane checkout")
    def test_a_stale_header_stops_the_check_and_is_not_rewritten(self):
        # The build checks the tracked header and never rewrites it (scripts/build_menu.sh):
        # a copy of the generator beside a changed header exits 1, says what to run, and leaves it.
        with tempfile.TemporaryDirectory() as tmp:
            os.makedirs(os.path.join(tmp, "scripts"))
            os.makedirs(os.path.join(tmp, "src", "core"))
            shutil.copy(os.path.join(ROOT, "scripts", "gen_device_facts.py"), os.path.join(tmp, "scripts"))
            with open(os.path.join(ROOT, "src", "core", "device_facts_default.h")) as fh:
                stale = fh.read().replace(".lid = 1", ".lid = 0", 1)
            header = os.path.join(tmp, "src", "core", "device_facts_default.h")
            with open(header, "w") as fh:
                fh.write(stale)
            r = subprocess.run([sys.executable, "-I", os.path.join(tmp, "scripts", "gen_device_facts.py"), "--check"],
                               capture_output=True, text=True)
            self.assertEqual(r.returncode, 1, r.stderr)
            self.assertIn("is not what PaperPlane's device data gives: run python3 -I scripts/gen_device_facts.py",
                          r.stderr)
            with open(header) as fh:
                self.assertEqual(fh.read(), stale)

    def test_the_build_checks_and_never_writes_the_header(self):
        with open(os.path.join(ROOT, "scripts", "build_menu.sh")) as fh:
            calls = [line for line in fh if "gen_device_facts.py" in line and not line.startswith("#")]
        self.assertEqual(calls, ["PAPERPLANE_BASE=$BASE python3 -I scripts/gen_device_facts.py --check\n"])

    def test_one_definition_per_chip(self):
        """One table a chip (one pp-menu: device_facts.c picks by chip.h pp_chip)."""
        with open(os.path.join(ROOT, "src", "core", "device_facts_default.h")) as fh:
            text = fh.read()
        self.assertEqual(text.count("#define PP_FACTS_DEFAULT_RK3326 "), 1)
        self.assertEqual(text.count("#define PP_FACTS_DEFAULT_H700 "), 1)
        for name in ("kernel_h700_mainline.h", "kernel_rk3326_mainline.h", "device_facts.c"):
            with open(src_file(name)) as fh:
                self.assertNotIn("#define PP_FACTS_DEFAULT", fh.read(), name)


# The title bar's TEST mark (src/core/ui.c pp_ui_draw): from the right, 16 px, the percent, 6 px, the
# battery's 29, 14 px, then the clock or the message with the Wi-Fi icon's two columns after it, and
# the mark's six columns before it: TEST 8 px into them, 16 px before the clock.
COL_TEXT, COL_DIM = 0xE8EAED, 0x8A94A0
TITLE_ROWS = range(0, 45)  # the bar, without the accent's line along its bottom


def mark_x(pct_cols, right_cols, wifi):
    """The mark's left edge, for a percent of pct_cols columns and right_cols columns of clock or message."""
    rx = 720 - 16 - (pct_cols * 12 + 6 + 29 + 14)
    return rx - (6 + right_cols + (2 if wifi else 0)) * 12 + 8


def columns(panel, x0, x1, width=720):
    """The colours in the title bar's rows between columns x0 and x1."""
    seen = set()
    for y in TITLE_ROWS:
        for x in range(max(x0, 0), x1):
            i = (y * width + x) * 4
            seen.add(tuple(panel[i:i + 3]))
    return seen


class TestTestBoot(WifiCase):
    """A test boot, pp_testlog=1 (src/core/testlog.h): read once after the first frame, one line, and the
    title bar's TEST mark from the next redraw on. Nothing else changes on the V4."""

    LONG = "A Very Long Folder Name For The Title Bar"
    SCRIPT = ("waitall\nwaitbattery\nsnap main\npress START\nsnap set\npress START\npress A\nwait\npress A\nwait\n"
              "snap long\npress B\npress B\npress VOLDOWN\nsnap osd\nquit\n")

    def setUp(self):
        super().setUp()
        touch(os.path.join(self.games, "Roms", "gba", self.LONG, "Inside.gba"))
        self.state(wifi="on", link="COMPLETED", ssid_hex=hx("Home"), ip="192.0.2.20/24", connected="1")

    def events(self, stdout):
        return [line.split()[1] for line in stdout.splitlines() if len(line.split()) > 1]

    def check_mark(self, name, right_cols, wifi=True):
        """TEST in the title's colour at its place; nothing but the bar in the 16 px before it and the
        16 px after it (so the title, cut where it must be, ends before it)."""
        p = self.pixels(name)
        x = mark_x(3, right_cols, wifi)
        self.assertIn(bgr(COL_TEXT), columns(p, x, x + 48), name)
        self.assertEqual(columns(p, x - 16, x) | columns(p, x + 48, x + 64), {BAR}, name)
        return p, x

    def test_the_word_is_read_after_the_first_frame_and_logged_once(self):
        r = self.go("waitall\nwaitlog hardware_setup\nquit\n", env={"pp_testlog": "1"})
        self.assertEqual(r.returncode, 0, r.stderr)
        ev = self.events(r.stdout)
        self.assertEqual(ev.count("testlog"), 1)
        self.assertIn(" testlog on=1\n", r.stdout)
        self.assertLess(ev.index("first_frame"), ev.index("testlog"))
        self.assertLess(ev.index("testlog"), ev.index("threads_started"))
        for word in (None, "0", "10", "yes", ""):
            env = {} if word is None else {"pp_testlog": word}
            r = self.go("waitall\nwaitlog hardware_setup\nquit\n", env=env)
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertNotIn("testlog", r.stdout, word)

    def test_never_on_the_first_frame_then_only_the_title_bar_differs(self):
        shots = {}
        for word, tag in (("1", "mark"), (None, "nomark")):
            settings_file(self.games, "clock=24\n")  # each run the same (VOLDOWN saves the volume)
            r = self.go(self.SCRIPT, env={"pp_testlog": word} if word else {})
            self.assertEqual(r.returncode, 0, r.stderr)
            shots[tag] = {n: self.pixels(n) for n in ("first", "main", "set", "long", "osd")}
            for snap, png in (("main", "main"), ("set", "settings"), ("long", "longtitle"), ("osd", "message")):
                self.keep(snap, f"testboot-v4-{png}-{tag}")
        self.assertEqual(shots["mark"]["first"], shots["nomark"]["first"])
        for n in ("main", "set", "long", "osd"):
            a, b = shots["mark"][n], shots["nomark"][n]
            rows = [y for y in range(540) if a[y * 2880:(y + 1) * 2880] != b[y * 2880:(y + 1) * 2880]]
            self.assertTrue(rows and max(rows) < 48, (n, rows))

    def test_beside_the_clock_or_the_message_and_the_long_title_shorter(self):
        settings_file(self.games, "clock=24\n")
        r = self.go(self.SCRIPT, env={"pp_testlog": "1"})
        self.assertEqual(r.returncode, 0, r.stderr)
        for n in ("main", "set", "long"):
            p, x = self.check_mark(n, len("12:00"))
            self.assertIn(bgr(COL_DIM), columns(p, x + 64, x + 64 + 5 * 12), n)  # the clock after the gap
        p, x = self.check_mark("osd", len("Vol 14"))
        self.assertIn(bgr(0xF2C14E), columns(p, x + 64, x + 64 + 6 * 12))  # the message, in COL_WARN
        p, x = self.check_mark("long", len("12:00"))
        self.assertIn(bgr(COL_TEXT), columns(p, 16, x - 16))  # the title, cut ("...") before the gap

    def test_with_the_clock_off_the_mark_takes_its_place(self):
        settings_file(self.games, "clock=off\n")
        for word, tag in (("1", "mark"), (None, "nomark")):
            r = self.go("waitall\nwaitbattery\nsnap main\npress A\nwait\npress A\nwait\nsnap long\nquit\n",
                        env={"pp_testlog": word} if word else {})
            self.assertEqual(r.returncode, 0, r.stderr)
            self.keep("main", f"testboot-v4-clockoff-{tag}")
            self.keep("long", f"testboot-v4-clockoff-longtitle-{tag}")
            if word:
                for n in ("main", "long"):
                    self.check_mark(n, 0)

    def test_without_wifi_the_same_less_the_icons_columns(self):
        os.remove(self.conf)  # no Wi-Fi in the image
        settings_file(self.games, "clock=24\n")
        r = self.go("waitall\nwaitbattery\nsnap main\nquit\n", env={"pp_testlog": "1"})
        self.assertEqual(r.returncode, 0, r.stderr)
        self.check_mark("main", len("12:00"), wifi=False)



# The facts file PaperPlane's builder writes for the V4 (from devices/a10mini-v4/device.json, as image/common.py
# writes it: PP_KEY='value' lines). The menu reads the six PP_CAP_* keys, PP_GPU_MODULES and PP_RECORD_SUPPLIES
# (src/core/device_facts.h).
V4_FACTS = """# Written by tools/build_image.py from devices/a10mini-v4/device.json. common.sh device_facts sources it
# after the first frame; values only, each checked against its key's pattern.
PP_DEVICE='a10mini-v4'
PP_TITLE='A10 MINI V4'
PP_INPUT_JOYPAD='GO-Super Gamepad'
PP_INPUT_POWER='rk8xx_pwrkey'
PP_KEY_SELECT='704'
PP_KEY_START='705'
PP_RESTART_WORD='Rebooting'
PP_CAP_SDTUNE='1'
PP_SEQ_DIR=''
PP_RECORD_DEVFREQ='dmc ff400000.gpu'
PP_RECORD_LIBPATH=''
PP_RECORD_SUPPLIES='battery/capacity battery/status battery/voltage_now usb/online ac/online'
PP_RECORD_ALWAYS=''
PP_GPU_MODULES=''
PP_CAP_LID='0'
PP_CAP_JACK_SPEAKER='0'
PP_CAP_SLEEP_ON_CHARGER='0'
PP_CAP_READAHEAD='0'
PP_CAP_SPEAKER_WARMUP='0'
PP_CAP_TEXT_MENU='0'
"""


class TestDeviceFacts(Base):
    """The device's facts (src/core/device_facts.h), read after the first frame; on the host from the file
    $PP_DEVICE_FACTS names (no file without it). A missing file, a missing key or a bad value is the V4's built-in
    value, so the V4 keeps its built-in behaviour whatever the file."""

    def facts(self, text):
        path = os.path.join(self.tmp, "paperplane-device")
        with open(path, "w") as fh:
            fh.write(text)
        return {"PP_DEVICE_FACTS": path}

    def request(self):
        path = os.path.join(self.run_dir, "request")
        if not os.path.exists(path):
            return None
        with open(path) as fh:
            text = fh.read().strip()
        os.unlink(path)
        return text

    def test_no_file_a_missing_key_or_a_bad_line_is_the_v4s_value(self):
        """The V4's values: no text menu (F+Start asks for nothing and the no-games screen has no hint) and no other
        capability, with no file, a missing file, the V4's file, and files whose keys are missing or bad."""
        cases = {
            "unset": {},
            "missing": {"PP_DEVICE_FACTS": os.path.join(self.tmp, "no-such-file")},
            "v4": self.facts(V4_FACTS),
        }
        bad = ("PP_CAP_TEXT_MENU=0\nPP_CAP_TEXT_MENU='2'\nPP_CAP_TEXT_MENU='0' \n PP_CAP_TEXT_MENU='0'\n"
               "PP_CAP_TEXT_MENU=\"0\"\nexport PP_CAP_TEXT_MENU='0'\nPP_CAP_LID='yes'\nPP_CAP_JACK_SPEAKER='1'x\n"
               "PP_RECORD_SUPPLIES='battery'\nPP_GPU_MODULES='Panfrost'\ngarbage\n")
        frames = {}
        for name, env in list(cases.items()) + [("bad", None), ("empty", None)]:
            if name == "bad":
                env = self.facts(bad)
            elif name == "empty":
                env = self.facts("")
            # waitbattery: the title bar's battery and clock come after the first frame; without it a snap can come
            # first under load, and the frames differ there only (COL_BAR against COL_DIM).
            r = self.menu.go("wait\nwaitbattery\nsnap nogames\ndown F\npress START\nup F\nquit\n", env=env)
            self.assertEqual(r.returncode, 0, name + r.stderr)
            self.assertEqual(self.request(), None, name)
            for word in ("jack ", "lid", "readahead", "gpu_module", "game_prepare", "speaker_switch", "power_supplies"):
                self.assertNotIn(" " + word, r.stdout, name)
            with open(os.path.join(self.frames, "nogames.fb"), "rb") as fh:
                frames[name] = fh.read()
        for name in frames:
            self.assertEqual(frames[name], frames["unset"], name)

    def test_text_menu_on_and_off(self):
        """PP_CAP_TEXT_MENU 1: F+Start asks for the text menu and the hint shows; 0 (every device's, built in):
        F+Start asks for nothing and the hint goes."""
        r = self.menu.go("wait\nsnap with\ndown F\npress START\n", env=self.facts(V4_FACTS + "PP_CAP_TEXT_MENU='1'\n"))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.request(), "menu")
        r = self.menu.go("wait\nsnap without\ndown F\npress START\nup F\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("menu_exit request=none", r.stdout)
        self.assertNotEqual(self.pixels("with"), self.pixels("without"))
        self.assertEqual(self.request(), None)

    def test_the_jack_node_never_switches_the_speaker(self):
        """The V4 has a headphone jack node (event1). With PP_CAP_JACK_SPEAKER 0 (built in, or the V4's
        file) the jack is never looked at: no jack line, no speaker line, nothing written to a mixer.
        With the fact at 1 the shared input code sees the jack, and still nothing is written: the V4's
        chip never writes Speaker Switch (src/core/chip_hooks.c: pp_jack_changed is the H700's only)."""
        mixer = os.path.join(self.tmp, "mixer")
        # The two "sleep 100": windows in which nothing may be written (no positive line on the V4).
        script = "wait\nwaitlog hardware_setup\njack 0\nsleep 100\njack 1\nsleep 100\nquit\n"
        for env in ({}, self.facts(V4_FACTS), self.facts(V4_FACTS + "PP_CAP_JACK_SPEAKER='0'\n")):
            env = dict(env, PP_FAKE_JACK="1", PP_FAKE_MIXER=mixer)
            r = self.menu.go(script, env=env)
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertNotIn(" jack ", r.stdout)
            self.assertNotIn("speaker_switch", r.stdout)
            self.assertFalse(os.path.exists(mixer))
        r = self.menu.go(script, env=dict(self.facts(V4_FACTS + "PP_CAP_JACK_SPEAKER='1'\n"), PP_FAKE_JACK="1",
                                          PP_FAKE_MIXER=mixer))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual([l.split(" ", 1)[1] for l in r.stdout.splitlines() if " jack " in l],
                         ["jack headphones=1", "jack headphones=0", "jack headphones=1"])
        self.assertNotIn("speaker_switch", r.stdout)
        self.assertFalse(os.path.exists(mixer))

    def test_the_lid_is_shared_and_off_without_its_fact(self):
        """The lid's code is in the V4's binary too, and idle without PP_CAP_LID: a closed lid does
        nothing. With the fact (never on a V4: it has no lid) a close sleeps as on the RG SP; here the
        host's sleep is refused, so the re-sleeps are given up after ten and the screen stays off."""
        lid = os.path.join(self.tmp, "lid")
        with open(lid, "w") as fh:
            fh.write("0\n")
        r = self.menu.go("wait\nlid 1\nsleep 300\nquit\n", env=dict(self.facts(V4_FACTS), PP_FAKE_LID=lid))  # nothing within 300 ms
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertNotIn(" lid", r.stdout)
        self.assertNotIn("sleep_enter", r.stdout)
        with open(lid, "w") as fh:
            fh.write("0\n")
        r = self.menu.go("wait\nlid 1\nwaitlog sleep_fallback\nquit\n",
                         env=dict(self.facts(V4_FACTS + "PP_CAP_LID='1'\n"), PP_FAKE_LID=lid))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn(" lid closed\n", r.stdout)
        self.assertIn("sleep_enter reason=lid ", r.stdout)
        self.assertIn(" lid still_closed refused=1\n", r.stdout)
        self.assertIn(" lid still_closed giving_up=10\n", r.stdout)
        self.assertIn("sleep_fallback screen_off", r.stdout)



def setting_value(games, key):
    """A value from the saved settings file, as an int."""
    with open(os.path.join(games, "PaperPlane", "settings.txt")) as fh:
        for line in fh:
            if line.startswith(key + "="):
                return int(line.split("=", 1)[1])
    return None


def ms_lines(out, text):
    """The menu clock's ms (the line's first word) of every line holding text."""
    return [int(l.split()[0]) for l in out.splitlines() if text in l]


class TestRestart(Base):
    """Restart in the power dialog, on the V4 too, as on the RG SP: "A Yes     X Restart     B No", and
    "Restarting..." on screen as "Powering off..." is."""

    def setUp(self):
        super().setUp()
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))

    def test_x_in_the_power_dialog_restarts(self):
        settings_file(self.games, "volume=9\npower_button=ask\n")
        r = self.menu.go("wait\npress VOLUP\ndown POWER\nsleep 1100\nup POWER\nsnap power\npress X\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout
        self.assertIn("restart reason=button", out)
        self.assertNotIn("power_off reason=", out)
        with open(os.path.join(self.run_dir, "request")) as fh:
            self.assertEqual(fh.read().strip(), "reboot")  # PaperPlane's frontend request, as boot.sh reads it
        self.assertLess(out.index("menu_exit request=reboot"), out.index("host request reboot"))
        self.assertEqual(setting_value(self.games, "volume"), 10)  # the settings saved first, as for a power-off
        self.keep("power", "31b-power-off-with-restart")
        self.keep("restart", "31c-restarting")
        with open(BIN, "rb") as fh:
            data = fh.read()
        self.assertIn(b"A Yes     X Restart     B No\0", data)
        self.assertIn(b"Restarting...\0", data)
        self.assertIn(b"Power off?\0", data)
        # The hint line centred by its own length in the dialog (x 120-600): as much bar left as right.
        p = self.pixels("power")
        bar = tuple(p[(185 * 720 + 125) * 4:(185 * 720 + 125) * 4 + 3])
        cols = [x for x in range(120, 600) for y in range(244, 272)
                if tuple(p[(y * 720 + x) * 4:(y * 720 + x) * 4 + 3]) != bar]
        self.assertTrue(cols)
        self.assertLessEqual(abs((min(cols) - 120) - (600 - 1 - max(cols))), 8, (min(cols), max(cols)))
        # As the power-off screen: "Restarting..." where "Powering off..." is, nothing else differs.
        r = self.menu.go("wait\ndown POWER\nsleep 1100\nup POWER\npress A\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertNotEqual(self.pixels("restart"), self.pixels("poweroff"))

    def test_b_still_closes_the_dialog_and_a_still_powers_off(self):
        settings_file(self.games, "power_button=ask\n")
        r = self.menu.go("wait\nwaitlog hardware_setup\ndown POWER\nsleep 1100\nup POWER\npress B\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertNotIn("restart reason", r.stdout)
        self.assertFalse(os.path.exists(os.path.join(self.run_dir, "request")))
        r = self.menu.go("wait\nwaitlog hardware_setup\ndown POWER\nsleep 1100\nup POWER\npress A\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        with open(os.path.join(self.run_dir, "request")) as fh:
            self.assertEqual(fh.read().strip(), "poweroff")
        self.assertNotIn("restart reason", r.stdout)


class TestVolumeRepeat(Base):
    """A held volume key, on the V4 too (src/core/main.c
    VOL_REPEAT_FIRST_MS, VOL_REPEAT_MS): the first step 400 ms after the press, then one every 150 ms,
    no speed-up; every other key keeps 280 ms, then 70 ms, 28 ms after 1.2 s. Checked by the pace the code set (its
    host repeat lines): a late loop only makes fewer steps, and the setting moves by as many as were made."""

    def setUp(self):
        super().setUp()
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))

    def hold(self, key, ms, start, with_f=False, before=""):
        settings_file(self.games, start)
        # After the start's own volume set (worker.c, after the audio path), which a key before it would lose.
        r = self.menu.go("wait\nwaitlog host volume level=\n" + before + ("down F\n" if with_f else "") +
                         f"down {key}\nsleep {ms}\nup {key}\n" + ("up F\n" if with_f else "") + "quit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        first = [int(m) for m in re.findall(r" host repeat_first next_ms=(\d+)", r.stdout)]
        steps = [(int(a), int(n)) for a, n in re.findall(r" host repeat after_ms=(\d+) next_ms=(\d+)", r.stdout)]
        return first, steps

    def test_the_first_step_only_after_400_ms(self):
        first, steps = self.hold("VOLDOWN", 340, "volume=20\n")  # the other keys' repeat steps at 280 ms
        self.assertEqual(first, [400])
        self.assertTrue(all(after >= 400 for after, _ in steps), steps)
        self.assertEqual(setting_value(self.games, "volume"), 19 - len(steps))

    def test_then_one_step_every_150_ms(self):
        first, steps = self.hold("VOLDOWN", 1075, "volume=20\n")
        self.assertEqual(first, [400])
        self.assertTrue(steps and all(n == 150 for _, n in steps), steps)
        self.assertEqual(setting_value(self.games, "volume"), 19 - len(steps))

    def test_no_speed_up_on_a_long_hold(self):
        first, steps = self.hold("VOLDOWN", 2480, "volume=20\n")
        self.assertTrue(steps and all(n == 150 for _, n in steps), steps)
        self.assertEqual(setting_value(self.games, "volume"), 19 - len(steps))
        first, steps = self.hold("VOLUP", 1075, "volume=0\n")
        self.assertTrue(steps and all(n == 150 for _, n in steps), steps)
        self.assertEqual(setting_value(self.games, "volume"), 1 + len(steps))

    def test_brightness_with_f_at_the_same_pace(self):
        first, steps = self.hold("VOLDOWN", 625, "brightness=10\n", with_f=True)
        self.assertEqual(first, [400])
        self.assertTrue(steps and all(n == 150 for _, n in steps), steps)
        self.assertEqual(setting_value(self.games, "brightness"), 9 - len(steps))

    def test_other_keys_keep_their_own_pace(self):
        # Right held on Settings' Volume row (the first): 280 ms, then 70, then 28 after 1.2 s.
        first, steps = self.hold("RIGHT", 1500, "volume=0\n", before="press START\n")
        self.assertEqual(first, [280])
        self.assertTrue(steps and all(n == (28 if after > 1200 else 70) for after, n in steps), steps)
        self.assertEqual(setting_value(self.games, "volume"), min(20, 1 + len(steps)))


class TestDpadStick(QuickBase):
    """D-pad as stick (F+A, main.c dpad_*): what the menu writes for the kernel, here a file. 708 is F's code, the
    button that gives the D-pad back."""
    ON = "ingame down F\ningame down A\ningame up A\ningame up F\n"

    def setUp(self):
        super().setUp()
        self.stick = os.path.join(self.tmp, "stick")
        touch(self.stick, b"0\n")

    def play(self, system, keys, env=None, sticks=0, end=QuickBase.END):
        """One game of the system, these keys in it. What was written, as (code, why)."""
        shutil.rmtree(os.path.join(self.games, "Roms"))
        touch(os.path.join(self.games, "Roms", folder_of(system), "Game." + SYSTEMS[system]), b"rom")
        facts = os.path.join(self.tmp, "facts")
        touch(facts, f"PP_CAP_STICKS='{sticks}'\n".encode())
        e = {"PP_DPAD_STICK": self.stick, "PP_DEVICE_FACTS": facts, "pp_testlog": "1"}
        e.update(env or {})
        self.out = self.quick(self.START + keys + end, env=e)
        with open(self.stick) as fh:
            self.left = fh.read()
        self.assertNotIn(" ok=0", "".join(re.findall(r"dpad_stick .*", self.out)))
        return [(int(c), w) for c, w in re.findall(r"dpad_stick on=\d code=(\d+) why=(\S+)", self.out)]

    def test_on_and_off_in_a_system_whose_games_read_a_stick(self):
        for system in ("DC", "PSP", "PS"):
            self.assertEqual(self.play(system, self.ON + self.ON + self.ON),
                             [(0, "launch"), (708, "hotkey"), (0, "hotkey"), (708, "hotkey"), (0, "game_ended")], system)
            self.assertEqual(self.left, "0\n")

    def test_in_no_other_system(self):
        for system in ("GBA", "SNES", "MD"):
            self.assertEqual(self.play(system, self.ON), [(0, "launch")], system)

    def test_nintendo_64_starts_with_it_on_without_a_stick(self):
        self.assertEqual(self.play("N64", self.ON), [(708, "launch"), (0, "hotkey")])
        self.assertEqual(self.play("N64", ""), [(708, "launch"), (0, "game_ended")])
        self.assertEqual(self.play("N64", self.ON, sticks=1), [(0, "launch"), (708, "hotkey"), (0, "game_ended")])

    def test_only_with_the_hotkey_button_held_first(self):
        self.assertEqual(self.play("DC", self.press("A", "F", "A") + self.keys("A", "F")), [(0, "launch")])

    def test_off_when_the_game_crashes_or_is_killed(self):
        self.assertEqual(self.play("N64", "", env={"FAKE_RA_MODE": "crash"}, end="waitlog menu_back\nquit\n"),
                         [(708, "launch"), (0, "game_ended")])
        self.assertIn("game_exit rc=139", self.out)
        self.assertEqual(self.left, "0\n")

    def test_off_under_recent_games_and_back_with_the_game(self):
        view = self.COMBO + "ingame waitswitcher\n"
        back = self.press("B") + "ingame waitlog quick_close\n"
        self.assertEqual(self.play("DC", self.ON + view + "ingame down DOWN\ningame up DOWN\n" + back),
                         [(0, "launch"), (708, "hotkey"), (0, "recent_games"), (708, "back"), (0, "game_ended")])
        self.assertEqual(self.play("DC", view + back), [(0, "launch")])
        # The game quit from there: nothing is turned on for it again.
        self.assertEqual(self.play("DC", self.ON + view + self.keys("F", "START"), end="waitlog menu_back\nquit\n"),
                         [(0, "launch"), (708, "hotkey"), (0, "recent_games"), (0, "game_ended")])

    def test_kept_over_a_sleep(self):
        self.assertEqual(self.play("DC", self.ON + self.press("POWER") + "ingame waitlog game_wake\ningame sleep 900\n" + self.ON,
                                   env={"PP_FAKE_SLEEP": "1", "FAKE_RA_WAIT": "150"}),
                         [(0, "launch"), (708, "hotkey"), (0, "hotkey")])
        self.assertIn("game_wake slept=1", self.out)

    def test_another_hotkey_and_none(self):
        saved = os.path.join(self.games, "PaperPlane", "retroarch.cfg")
        env = {"PP_RETROARCH_CFG": os.path.join(CFG_DIR, "retroarch.cfg")}
        runtime = os.path.join(self.run_dir, "retroarch-runtime.cfg")
        touch(saved, b'input_dpad_stick_btn = "0"\n')  # B
        self.assertEqual(self.play("DC", self.ON + self.keys("F", "B"), env=env),
                         [(0, "launch"), (708, "hotkey"), (0, "game_ended")])
        self.assertIn("input_hotkey_block_delay", read_cfg(runtime))
        touch(saved, b'input_enable_hotkey_btn = "12"\ninput_switch_game_btn = "nul"\n')  # Select
        self.assertEqual(self.play("DC", self.keys("SELECT", "A"), env=env),
                         [(0, "launch"), (704, "hotkey"), (0, "game_ended")])
        # Without its own button, or with a direction as the hotkey button, which the stick would take.
        touch(saved, b'input_dpad_stick_btn = "nul"\n')
        self.assertEqual(self.play("N64", self.ON, env=env), [(708, "launch"), (0, "game_ended")])
        touch(saved, b'input_enable_hotkey_btn = "nul"\n')
        self.assertEqual(self.play("N64", self.ON, env=env), [(1, "launch"), (0, "game_ended")])
        touch(saved, b'input_enable_hotkey_btn = "8"\n')
        self.assertEqual(self.play("N64", self.keys("UP", "A"), env=env), [(0, "launch")])

    def test_with_recent_games_off(self):
        settings_file(self.games, "game_switcher=off\n")
        self.assertEqual(self.play("DC", self.ON), [(0, "launch"), (708, "hotkey"), (0, "game_ended")])

    def test_a_kernel_without_it(self):
        os.remove(self.stick)
        r = self.quick(self.START + self.ON + self.END, env={"PP_DPAD_STICK": self.stick + "/none", "pp_testlog": "1"})
        self.assertEqual(re.findall(r"dpad_stick .*", r), ["dpad_stick on=0 code=0 why=launch ok=0"])

    def test_a_plain_boot_logs_nothing(self):
        self.assertEqual(self.play("DC", self.ON, env={"pp_testlog": "0"}), [])
        self.assertEqual(self.left, "0\n")


class TestLostRelease(Base):
    def test_a_direction_whose_release_never_came_stops(self):
        for i in range(60):
            touch(os.path.join(self.games, "Roms", "gba", f"G{i:02d}.gba"))
        r = self.menu.go("waitall\npress A\ndown DOWN\nwaitcount 2 host repeat after_ms=\nlost DOWN\n"
                         "run echo LET_GO\nsleep 700\nquit\n")  # window: room for ten repeats
        self.assertEqual(r.returncode, 0, r.stderr)
        before, after = r.stdout.split("LET_GO", 1)
        self.assertGreaterEqual(before.count(" host repeat after_ms="), 2)
        self.assertNotIn(" host repeat after_ms=", after)


class TestVolumeRepeatInGame(Base):
    """A held volume key in a game repeats as in the menu (src/core/main.c
    game_volume_key): the press, then 400 ms, then every 150 ms, with nothing on screen. Its release, a
    Power event or a sleep stops it; the other volume key takes over. The level is read from the saved
    settings; a late loop can only make fewer steps, never more, so the counts are ranges."""

    def setUp(self):
        super().setUp()
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))

    def game(self, body, start, env=None):
        settings_file(self.games, start)
        e = {"FAKE_RA_MODE": "wait"}
        e.update(env or {})
        r = self.menu.go("waitall\npress A\nwait\npress A\n" + body + "ingame down POWER\nquit\n", env=e)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("game_exit rc=0", r.stdout)
        return r

    def test_a_press_is_one_step(self):
        self.game("ingame down VOLDOWN\ningame up VOLDOWN\n", "volume=20\n")
        self.assertEqual(setting_value(self.games, "volume"), 19)
        self.game("ingame down VOLDOWN\ningame sleep 340\ningame up VOLDOWN\n", "volume=20\n")  # before 400 ms
        self.assertEqual(setting_value(self.games, "volume"), 19)

    def test_held_steps_at_400_ms_then_every_150_ms_and_release_stops_it(self):
        # 1.5 s: the press, then 400, 550, ... 1450 ms: 9 steps; 0.7 s more after the release: none.
        r = self.game("ingame down VOLDOWN\ningame sleep 1500\ningame up VOLDOWN\ningame sleep 700\n", "volume=20\n")
        self.assertIn(setting_value(self.games, "volume"), range(11, 15))  # 6 to 9 steps
        self.assertNotIn("Vol ", r.stdout)

    def test_brightness_with_f_at_the_same_pace(self):
        # F + Volume down from 10: the press, then 400 and 550 ms: 3 steps.
        self.game("ingame down F\ningame down VOLDOWN\ningame sleep 625\ningame up VOLDOWN\ningame up F\n",
                  "brightness=10\n")
        self.assertIn(setting_value(self.games, "brightness"), (7, 8))

    def test_the_other_volume_key_takes_over(self):
        # Down from 10: the press, 400 ms (8); then Up: the press, 400, 550, ... 1000 ms (14); Down, still
        # held, steps no more, and its release does nothing.
        self.game("ingame down VOLDOWN\ningame sleep 475\ningame down VOLUP\ningame sleep 1075\ningame up VOLUP\n"
                  "ingame sleep 400\ningame up VOLDOWN\n", "volume=10\n")
        self.assertIn(setting_value(self.games, "volume"), (12, 13, 14))

    def test_a_power_tap_stops_it_across_the_sleep(self):
        # The press, 400 and 550 ms (17), then a Power tap: the game sleeps and wakes; the key still
        # down for 1 s after the wake steps no more.
        r = self.game("ingame down VOLDOWN\ningame sleep 625\ningame down POWER\ningame up POWER\ningame sleep 1000\n"
                      "ingame up VOLDOWN\n", "volume=20\n", env={"PP_FAKE_SLEEP": "1"})
        self.assertIn("game_wake slept=1", r.stdout)
        self.assertIn(setting_value(self.games, "volume"), (17, 18))


class TestWifiFastUpdate(WifiCase):
    """The status bar's Wi-Fi icon without the 5 s lag, on the V4 too (src/core/battery.h):
    the summary alone every 0.5 s while Wi-Fi is on and not yet connected (at most 30 s), and closely
    for 3 s after ppwifi is asked to bring it back (a wake with Wi-Fi on, the Wi-Fi screen's on);
    nothing extra while it is off or connected. "host wifi_fast_read" counts those reads. The RG SP's
    wifi_icon line (its test-boot record) is never logged on the V4, with pp_testlog=1 or without."""

    def fast(self, out):
        return ms_lines(out, "host wifi_fast_read")

    @linux(LINUX_CLOCK)
    def test_on_and_not_connected_noticed_within_half_a_second(self):
        settings_file(self.games, "clock=off\n")
        self.state(wifi="on", link="SCANNING", connected="0")
        later = self.state_cmd(wifi="on", link="COMPLETED", ssid_hex=hx("Home"), ip="192.0.2.20/24", connected="1")
        # The state turns connected after two fast reads; then the menu takes it in (wifi_shown_host), and the reads
        # get a moment to stop.
        r = self.go("wait\nwaitcount 2 host wifi_fast_read\n" + later + "waitlog wifi_shown_host wifi=2 connected=1\n"
                    "snap s\nsleep 400\nquit\n", env={"pp_testlog": "1"})
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout
        self.assertEqual(self.px("s", *TestWifi.ICON_DOT), bgr(0xC8CDD3))
        fast = self.fast(out)
        first = ms_lines(out, "battery_first ")[0]
        # bound: connected before the 5 s reading.
        self.assertLess(ms_lines(out, "wifi_shown_host wifi=2 connected=1")[0] - first, 5000, "connected before the 5 s reading")
        self.assertGreaterEqual(len(fast), 2, out)
        self.assertLess(max(fast) - first, 5000, fast)  # bound: connected, back to the 5 s readings
        self.assertNotIn("wifi_icon", out)

    def test_nothing_extra_while_off_or_connected(self):
        for fields in ({"wifi": "off"}, {"wifi": "on", "link": "COMPLETED", "ssid_hex": hx("Home"), "ip": "192.0.2.20/24",
                                         "connected": "1"}):
            self.state(**fields)
            r = self.go("wait\nsleep 2000\nquit\n")
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual(self.fast(r.stdout), [], fields)

    def test_no_wifi_in_the_image_nothing(self):
        os.remove(self.conf)
        self.state(wifi="on", connected="0")
        r = self.go("wait\npress POWER\nwaitsleep 1\nsleep 1500\nquit\n", env={"PP_FAKE_SLEEP": "1"})
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.fast(r.stdout), [])

    @linux(LINUX_CLOCK)
    def test_at_most_the_bound_then_the_5_s_readings(self):
        self.state(wifi="on", link="SCANNING", connected="0")
        r = self.go("wait\nsleep 3000\nquit\n", env={"PP_WIFI_FAST_FOR_MS": "1000"})
        self.assertEqual(r.returncode, 0, r.stderr)
        since = [int(m) for m in re.findall(r" host wifi_fast_read since_pending_ms=(\d+)", r.stdout)]
        self.assertGreaterEqual(len(since), 1, r.stdout)
        self.assertEqual([m for m in since if m >= 1000], [], since)

    def test_watched_after_a_wake_with_wifi_on_not_with_it_off(self):
        self.state(wifi="on", link="COMPLETED", ssid_hex=hx("Home"), ip="192.0.2.20/24", connected="1")
        script = "wait\nwaitbattery\npress POWER\nwaitsleep 1\nsleep 4500\nquit\n"  # Wi-Fi on known before the sleep
        r = self.go(script, env={"PP_FAKE_SLEEP": "1"})
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout
        resume = ms_lines(out, "host wifi resume")[0]
        fast = self.fast(out)
        self.assertEqual([m for m in fast if m < resume], [])
        self.assertGreaterEqual(len(fast), 5, out)  # now, then every 0.5 s for 3 s
        self.assertLessEqual(len(fast), 8)
        self.state(wifi="off")
        r = self.go(script, env={"PP_FAKE_SLEEP": "1"})
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.fast(r.stdout), [])

    def test_watched_after_a_game_that_slept(self):
        self.state(wifi="on", link="COMPLETED", ssid_hex=hx("Home"), ip="192.0.2.20/24", connected="1")
        # The game ends by itself after 2.4 s (a hold now powers off: resume into game).
        r = self.go("waitall\npress A\nwait\npress A\ningame down POWER\ningame up POWER\ningame sleep 900\n"
                    "sleep 3000\nquit\n", env={"FAKE_RA_MODE": "wait", "FAKE_RA_WAIT": "120", "PP_FAKE_SLEEP": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        resume = ms_lines(out, "host wifi resume")[0]
        self.assertGreaterEqual(resume, ms_lines(out, "game_wake")[0])  # while the game runs, after its wake
        self.assertLessEqual(resume, ms_lines(out, " game_exit ")[0])
        self.assertLess(out.index("game_wake"), out.index("host wifi resume"))
        self.assertLess(out.index("host wifi resume"), out.index(" game_exit "))
        fast = self.fast(out)
        self.assertGreaterEqual(len(fast), 2, out)
        self.assertEqual([m for m in fast if m < ms_lines(out, " game_exit ")[0]], [])  # nothing read during the game

    def test_not_watched_after_a_game_that_slept_with_wifi_off(self):
        """Wi-Fi off before a game's sleep: ppwifi resume still runs (PaperPlane's contract: after every
        suspend; it brings back only what suspend turned off), and the status thread does not watch."""
        self.state(wifi="off")
        r = self.go("waitall\npress A\nwait\npress A\ningame down POWER\ningame up POWER\ningame sleep 900\n"
                    "ingame down POWER\nsleep 1500\nquit\n", env={"FAKE_RA_MODE": "wait", "PP_FAKE_SLEEP": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertLess(out.index("game_wake"), out.index("host wifi resume"))
        self.assertLess(out.index("host wifi resume"), out.index(" game_exit "))
        self.assertEqual(self.fast(out), [])

    def test_the_wifi_screens_on_watches(self):
        settings_file(self.games, "clock=off\n")
        self.state(wifi="off")
        # The menu starts ppwifi without waiting for it (wifi.c spawn_base): until the stand-in has taken the call.
        calls = os.path.join(self.wrun, "calls")
        r = self.go("wait\npress START\npress R1\npress R1\npress A\nwaitlog wifi_screen open\npress A\nwaitlog host wifi_fast_read\n"
                    f"waitlog host wifi_fast_read\nwaitlines 1 {calls}\npress B\npress B\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("on", self.calls())
        self.assertGreaterEqual(len(self.fast(r.stdout)), 2, r.stdout)


class TestSleepLines(Base):
    """sleep_enter and sleep_woke with plugged= and status= on the V4 too, in the RG SP's
    places: sleep_enter right after the light goes off, sleep_woke once the
    wake's picture is back (in a game: once its sound and light are back), each with its own battery
    read. The RG SP's test-boot record (wakeup sources, suspend counts, the ARM counter, rtc1, woke_ms,
    redraw_cnt, audio_ms, wifi_icon) is not the RK3326's: with pp_testlog=1 (or Diagnostic logs on) its lines end with the
    battery's charge and voltage, battery= and mv=, from the same read. (RetroArch's ra_log
    lines on a test boot are both 7.2 chips': TestSleepLines.test_retroarchs_lines_in_the_menus_log_on_a_test_boot_only.)"""

    RECORD = ("wake_src=", "wake_irq=", "suspend_success=", "capacity=", "cnt=", "woke_ms=", "woke_cnt=", "rtc1=",
              "alarm_on=", "alarm_then=", "redraw_cnt=", "wifi_icon", "power_supplies")
    # (game_wake's audio_ms=: by its regex; hardware_setup's audio_ms= is the V4's own)

    def setUp(self):
        super().setUp()
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))

    def order(self, out, *texts):
        """Each text found after the one before it."""
        at = 0
        for t in texts:
            i = out.find(t, at)
            self.assertGreaterEqual(i, 0, f"{t!r} after {at}: {out}")
            at = i + len(t)

    def test_in_the_menu(self):
        settings_file(self.games, "sleep_poweroff_s=0\n")
        for word in (None, "1"):
            env = {"PP_FAKE_SLEEP": "1"}
            if word:
                env["pp_testlog"] = word
            r = self.menu.go("wait\npress POWER\nwaitsleep 1\nwaitlog host wifi resume\nquit\n", env=env)
            self.assertEqual(r.returncode, 0, r.stderr)
            out = r.stdout
            bat = r" battery=\d+ mv=-?\d+" if word else ""
            self.assertRegex(out, r"sleep_enter reason=button poweroff_after_s=0 alarm_rtc=0 rtc=\d+ plugged=0 status=discharging"
                             + bat + "\n")
            self.assertRegex(out, r"sleep_woke by=power asleep_s=\d+ plugged=0 status=discharging" + bat + "\n")
            self.assertRegex(out, r"sleep_wake monotonic_ms=\d+ restore_ms=\d+\n")
            self.order(out, "host backlight off", "sleep_enter", "host wifi suspend", "host sleep", "host backlight on",
                       "screen_on reason=wake", "sleep_woke", "sleep_wake", "host wifi resume")
            # The light goes off first, then the line (the RG SP's place); the line after the picture.
            self.assertIn("host backlight off", out[:out.index("sleep_enter")])
            self.assertNotIn("host backlight off", out[out.index("sleep_enter"):out.index("host sleep")])
            self.assertLess(out.index("screen_on reason=wake"), out.index("sleep_woke"))
            for key in self.RECORD:
                self.assertNotIn(key, out, word)

    def test_the_status_word_and_the_alarm(self):
        # "Unknown": a status word that is neither the charger's nor "Discharging" ("Not charging" is on the charger:
        # battery.c pp_battery_plugged).
        battery(self.sysfs, 50, "Unknown")
        settings_file(self.games, "sleep_poweroff_s=3600\n")
        r = self.menu.go("wait\npress POWER\nsleep 2000\nquit\n", env={"PP_FAKE_SLEEP": "alarm"})
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout
        self.assertRegex(out, r"sleep_enter reason=button poweroff_after_s=3600 alarm_rtc=\d+ rtc=\d+ plugged=0 status=unknown\n")
        self.assertRegex(out, r"sleep_woke by=alarm asleep_s=36\d\d plugged=0 status=unknown\n")
        self.order(out, "sleep_woke by=alarm", "power_off reason=asleep")
        self.assertNotIn("screen_on", out[out.index("host sleep"):])

    def test_a_refused_sleep_has_no_sleep_woke(self):
        settings_file(self.games, "screen_off_s=15\nsleep_after_s=0\n")
        r = self.menu.go("wait\nwaitlog sleep_fallback\npress A\nwaitlog screen_on reason=key\nquit\n",
                         env={"PP_IDLE_MS_PER_S": "10", "pp_testlog": "1"})
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertRegex(r.stdout, r"sleep_enter reason=idle .* plugged=0 status=discharging battery=\d+ mv=-?\d+\n")
        self.assertIn("sleep_failed reason=idle\n", r.stdout)
        self.assertNotIn("sleep_woke", r.stdout)

    def test_in_a_game_the_sound_then_the_light_then_the_line(self):
        """The V4 keeps its wake order in a game (light first is the RG SP's only)."""
        settings_file(self.games, "sleep_poweroff_s=0\n")
        for word in (None, "1"):
            env = {"FAKE_RA_MODE": "wait", "PP_FAKE_SLEEP": "1"}
            if word:
                env["pp_testlog"] = word
            r = self.menu.go("waitall\npress A\nwait\npress A\ningame down POWER\ningame up POWER\ningame sleep 900\n"
                             "ingame down POWER\nquit\n", env=env)
            self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
            out = r.stdout
            bat = r" battery=\d+ mv=-?\d+" if word else ""
            self.assertRegex(out, r"sleep_enter reason=game poweroff_after_s=0 alarm_rtc=0 rtc=\d+ plugged=0 status=discharging"
                             + bat + "\n")
            self.assertRegex(out, r"sleep_woke by=power asleep_s=\d+ plugged=0 status=discharging" + bat + "\n")
            self.assertRegex(out, r"game_wake slept=1 monotonic_ms=\d+\n")
            woke = out[out.index("host sleep"):]
            self.order(woke, "host audio_setup", "host backlight on", "sleep_woke", "game_wake")
            for key in self.RECORD:
                self.assertNotIn(key, out, word)

    def test_retroarchs_lines_in_the_menus_log_on_a_test_boot_only(self):
        """RetroArch's wanted lines as ra_log on a test boot (kernel_mainline.h PP_RA_LOG_LINES, both 7.2 chips), none
        without the word."""
        for word, want in ((None, False), ("1", True)):
            env = {"FAKE_RA_MODE": "errlog"}
            if word:
                env["pp_testlog"] = word
            r = self.menu.go("waitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n", env=env)
            self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
            self.assertEqual(" ra_log line='[ERROR] stand-in error line'" in r.stdout, want, r.stdout)


class TestChargerFact(Base):
    """The charger rule (src/core/main.c charger_keeps_awake) by the device's fact PP_CAP_SLEEP_ON_CHARGER:
    the V4's 0 (built in, or its file) as before, every sleep but the idle timers' waits on the charger
    and Power off delay's wake powers off whatever the charger; at 1 (the RG SP's) a Power tap sleeps on
    the charger, in the menu and in a game, and Power off delay waits there."""

    def setUp(self):
        super().setUp()
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        self.plug = os.path.join(self.sysfs, "class", "power_supply", "rk817-charger", "online")

    def facts(self, charger):
        path = os.path.join(self.tmp, "paperplane-device")
        with open(path, "w") as fh:
            fh.write(V4_FACTS + f"PP_CAP_SLEEP_ON_CHARGER='{charger}'\n")
        return {"PP_DEVICE_FACTS": path}

    def test_off_a_tap_on_the_charger_turns_the_screen_off(self):
        battery(self.sysfs, 50, "Charging", 1)
        for env in ({}, self.facts(0)):
            r = self.menu.go("wait\nwaitbattery\npress POWER\nwaitlog screen_off reason=button\nquit\n", env=dict(env, PP_FAKE_SLEEP="1"))
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertIn("screen_off reason=button no_sleep=charging", r.stdout)
            self.assertNotIn("host sleep", r.stdout)
            r = self.menu.go("waitall\npress A\nwait\npress A\ningame down POWER\ningame up POWER\ningame down POWER\nquit\n",
                             env=dict(env, FAKE_RA_MODE="wait", PP_FAKE_SLEEP="1"))
            self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
            self.assertIn("game_sleep_skipped reason=charging\n", r.stdout)  # no by=: the V4 has no lid
            self.assertNotIn("host sleep", r.stdout)

    def test_off_a_tap_just_after_the_charger_is_plugged_reads_it(self):
        """The charger plugged moments before a Power tap, before the status thread's next reading (every 3 s): the tap
        still sees it and only turns the screen off. Here the charger comes in during a sleep, and Power is tapped again
        soon after the wake."""
        settings_file(self.games, "screen_off_s=0\nsleep_after_s=900\n")
        battery(self.sysfs, 50, "Discharging", 0)
        # 800 ms: past the wake's own Power press (IGNORE_POWER_AFTER_WAKE_MS), well before the next reading.
        r = self.menu.go("wait\nwaitbattery\npress POWER\nwaitlog sleep_wake\nsleep 800\npress POWER\nwaitlog screen_off reason=button\n"
                         "quit\n",
                         env={"PP_FAKE_SLEEP": "1/u1", "PP_FAKE_PLUG_FILE": self.plug})
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertRegex(r.stdout, r"sleep_woke by=power .*plugged=1")
        self.assertIn("screen_off reason=button no_sleep=charging", r.stdout)
        self.assertEqual(r.stdout.count("sleep_enter reason=button"), 1, r.stdout)

    def test_off_not_charging_with_the_charger_offline_is_on_the_charger(self):
        """On the V4, a charger plugged in while the menu runs gives "Not charging" and
        rk817-charger/online stays 0 (Linux 7.2's plug-in interrupt never fires). That is on the charger: the V4's tap
        turns only the screen off, and a game's sleep is skipped."""
        battery(self.sysfs, 75, "Not charging", 0, 4015000)
        r = self.menu.go("wait\nwaitbattery\npress POWER\nwaitlog screen_off reason=button\nquit\n", env={"PP_FAKE_SLEEP": "1"})
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("screen_off reason=button no_sleep=charging", r.stdout)
        self.assertNotIn("host sleep", r.stdout)
        r = self.menu.go("waitall\npress A\nwait\npress A\ningame down POWER\ningame up POWER\ningame down POWER\nquit\n",
                         env={"FAKE_RA_MODE": "wait", "PP_FAKE_SLEEP": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("game_sleep_skipped reason=charging\n", r.stdout)

    def test_off_the_alarm_powers_off_on_the_charger(self):
        settings_file(self.games, "sleep_poweroff_s=300\n")
        r = self.menu.go("wait\npress POWER\nsleep 2000\nquit\n", env={"PP_FAKE_SLEEP": "alarm/u1", "PP_FAKE_PLUG_FILE": self.plug})
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertRegex(r.stdout, r"sleep_woke by=alarm asleep_s=\d+ plugged=1 status=discharging\n")
        self.assertIn("power_off reason=asleep", r.stdout)
        self.assertNotIn("power_off_deferred", r.stdout)

    def test_on_a_tap_sleeps_on_the_charger_and_the_timers_still_wait(self):
        battery(self.sysfs, 50, "Charging", 1)
        env = self.facts(1)
        r = self.menu.go("wait\nwaitbattery\npress POWER\nwaitsleep 1\nwaitlog sleep_wake\nquit\n", env=dict(env, PP_FAKE_SLEEP="1"))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertRegex(r.stdout, r"sleep_enter reason=button .* plugged=1 status=charging\n")
        self.assertIn("screen_on reason=wake", r.stdout)
        self.assertNotIn("screen_off reason", r.stdout)
        r = self.menu.go("waitall\npress A\nwait\npress A\ningame down POWER\ningame up POWER\ningame sleep 900\n"
                         "ingame down POWER\nquit\n", env=dict(env, FAKE_RA_MODE="wait", PP_FAKE_SLEEP="1"))
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertRegex(r.stdout, r"sleep_enter reason=game .* plugged=1 status=charging\n")
        self.assertIn("game_wake slept=1 ", r.stdout)
        self.assertNotIn("game_sleep_skipped", r.stdout)
        settings_file(self.games, "screen_off_s=15\nsleep_after_s=0\n")
        r = self.menu.go("wait\nwaitbattery\nidle 15\nwaitlog screen_off after_s=15\nidle 900\nquit\n",
                         env=dict(env, PP_FAKE_IDLE="1", PP_FAKE_SLEEP="1"))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("screen_off after_s=15", r.stdout)
        self.assertNotIn("sleep_enter", r.stdout)
        settings_file(self.games, "sleep_after_s=900\n")  # the timers only: a tap sleeps at once
        r = self.menu.go("wait\nwaitbattery\npress POWER\nwaitsleep 1\nwaitlog sleep_wake\nquit\n", env=dict(env, PP_FAKE_SLEEP="1"))
        self.assertRegex(r.stdout, r"sleep_enter reason=button .* plugged=1 status=charging\n")

    def test_on_the_alarm_waits_on_the_charger(self):
        settings_file(self.games, "sleep_poweroff_s=300\n")
        r = self.menu.go("wait\npress POWER\nwaitsleep 2\nwaitlog sleep_wake\nquit\n",
                         env=dict(self.facts(1), PP_FAKE_SLEEP="alarm/u1,1", PP_FAKE_PLUG_FILE=self.plug))
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout
        self.assertRegex(out, r"sleep_woke by=alarm asleep_s=\d+ plugged=1 status=discharging\n")
        at = [out.index(t) for t in ("sleep_woke by=alarm", "power_off_deferred reason=charging", "screen_on reason=wake",
                                     "sleep_woke by=power")]
        self.assertEqual(at, sorted(at))
        self.assertEqual(out.count("sleep_enter reason=button"), 2)
        self.assertNotIn("power_off reason", out)


class TestLidInAGameFact(Base):
    """The lid in a game by the device's fact PP_CAP_LID (shared code): the V4's 0
    (it has no lid) acts on nothing; at 1 (never on a V4) a close in a game sleeps as a Power tap, by
    the V4's wake order (the sound, then the light); here the host's lid stays closed, so the re-sleeps
    are given up after ten with the light off until the lid opens."""

    def setUp(self):
        super().setUp()
        touch(os.path.join(self.games, "Roms", "gba", "G.gba"))
        self.lid = os.path.join(self.tmp, "lid")
        with open(self.lid, "w") as fh:
            fh.write("0\n")

    def facts(self, lid):
        path = os.path.join(self.tmp, "paperplane-device")
        with open(path, "w") as fh:
            fh.write(V4_FACTS + f"PP_CAP_LID='{lid}'\n")
        return {"PP_DEVICE_FACTS": path, "PP_FAKE_LID": self.lid}

    @staticmethod
    def script(after_close):
        """The lid closed in a game, then after_close, then opened; then Power held stops the game."""
        return ("waitall\npress A\nwait\npress A\ningame lid 1\n" + after_close + "ingame lid 0\n"
                "ingame sleep 900\ningame down POWER\nsleep 500\nquit\n")

    def test_off_nothing(self):
        # A window in which nothing may happen: the V4's fact has no lid.
        r = self.menu.go(self.script("ingame sleep 300\n"), env=dict(self.facts(0), FAKE_RA_MODE="wait", PP_FAKE_SLEEP="1"))
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotIn("sleep_enter", r.stdout)
        self.assertNotIn(" lid", r.stdout)
        self.assertIn("game_exit rc=0", r.stdout)

    def test_on_a_close_sleeps_the_game(self):
        r = self.menu.go(self.script("ingame waitlog lid still_closed giving_up=10\n"),
                         env=dict(self.facts(1), FAKE_RA_MODE="wait", PP_FAKE_SLEEP="1"))
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertRegex(out, r"sleep_enter reason=game_lid .* plugged=0 status=discharging\n")
        self.assertIn("lid still_closed giving_up=10", out)
        self.assertIn("game_wake slept=1 ", out)
        dark = out[out.index("giving_up=10"):out.index("game_wake")]
        self.assertIn("host audio_setup", dark)
        self.assertNotIn("host backlight on", dark)  # the light stays off with the lid closed
        self.assertIn("screen_on reason=lid", out[out.index("game_wake"):])
        settings_file(self.games, "sleep_after_s=900\n")  # the timers only: the close sleeps the game at once
        with open(self.lid, "w") as fh:
            fh.write("0\n")
        r = self.menu.go(self.script("ingame waitlog game_wake\n"), env=dict(self.facts(1), FAKE_RA_MODE="wait",
                                                                            PP_FAKE_SLEEP="1"))
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertRegex(r.stdout, r"sleep_enter reason=game_lid ")
        self.assertNotIn("game_sleep_skipped", r.stdout)


class TestR36S(WifiCase):
    """The R36S V30 on the V4's rk3326 build: pp_screen=640x480 and pp_rotate=0 on the kernel command line
    (the host's: the environment), and the device fact PP_CAP_WIFI 0 (src/core/device_facts.h)."""

    R36S = {"pp_screen": "640x480", "pp_rotate": "0"}

    def setUp(self):
        super().setUp()
        # Everything of Wi-Fi an image can hold: ppwifi, the time (pptime, ppsntp) and the file transfer.
        for name, text in (("pptime", FAKE_PPTIME), ("ppxfer", FAKE_PPXFER)):
            exec_cache.install(os.path.join(self.wlib, name), text)
        for name in ("ppsntp", "ppxferd"):
            exec_cache.install(os.path.join(self.tmp, name), "#!/bin/sh\nexit 0\n")
        self.xrun = os.path.join(self.tmp, "ppxfer-run")
        os.makedirs(self.xrun)
        self.env.update(PP_SNTP=os.path.join(self.tmp, "ppsntp"), PP_XFERD=os.path.join(self.tmp, "ppxferd"),
                        PP_PPXFER_RUN=self.xrun)
        self.state(wifi="on", link="COMPLETED", ssid_hex=hx("Home"), ip="192.0.2.20/24", connected="1")

    def facts(self, wifi):
        path = os.path.join(self.tmp, f"facts-{wifi}")
        with open(path, "w") as fh:
            fh.write(f"PP_DEVICE='r36s'\nPP_CAP_WIFI='{wifi}'\nPP_DEVICE_NAME='R36S'\n")
        return path

    def frames_of(self, script, env):
        r = self.go(script, env=env)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = {}
        for name in sorted(os.listdir(self.frames)):
            with open(os.path.join(self.frames, name), "rb") as fh:
                out[name] = fh.read()
            os.remove(os.path.join(self.frames, name))
        return out, r

    def test_screen_word_and_rotation_on_the_host(self):
        r = self.go("wait\nsnap s\nquit\n", env=dict(self.R36S, PP_DEVICE_FACTS=self.facts(0)))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("first_frame ms_since_start=", r.stdout)
        self.assertIn(" rot180=0\n", r.stdout)
        self.assertIn("screen_word pp_screen=640x480 used=1 panel=640x480", r.stdout)
        self.assertEqual(os.path.getsize(os.path.join(self.frames, "first.fb")), 640 * 480 * 4)
        with open(os.path.join(self.frames, "s.fb"), "rb") as fh:
            scan = fh.read()
        self.assertEqual(scan[10 * 2560 + 12:10 * 2560 + 15], bytes(BAR))  # unrotated: the title bar at the top

    def test_settings_without_wifi_at_640x480_normal_and_large(self):
        """PP_CAP_WIFI 0 on an image with Wi-Fi, time and file transfer: the systems page and every row of
        Settings are the same pixels as on an image without any of them, in Normal and Large; with the
        fact 1 they differ (the Wi-Fi icon and rows)."""
        script = "waitall\nwaitlog display_handover to=kms\nwaitbattery\nsnap systems\npress START\nsnap set-00\n" + "".join(
            f"press DOWN\nsnap set-{i:02d}\n" for i in range(1, 18)) + "quit\n"
        no_wifi_image = {"PP_PPWIFI_CONF": os.path.join(self.tmp, "no-such.conf")}
        for text in ("normal", "large"):
            settings_file(self.games, f"clock=24\ntext_size={text}\n")
            hidden, r = self.frames_of(script, dict(self.R36S, PP_DEVICE_FACTS=self.facts(0)))
            for word in ("Wi-Fi", "wifi_", "xfer", "time_auto"):
                self.assertNotIn(word, r.stdout, text)
            self.assertEqual(self.calls(), [], "ppwifi never started")
            plain, _ = self.frames_of(script, dict(self.R36S, **no_wifi_image))
            self.assertEqual(sorted(hidden), sorted(plain))
            self.assertEqual(len(hidden), 22, sorted(hidden))  # first, the early hand-over's two, systems, 18 Settings frames
            for name in hidden:
                self.assertEqual(len(hidden[name]), 640 * 480 * 4, name)
                if name == "handover.fb":
                    continue  # the hand-over's moment is the host's: with or without the first battery reading
                self.assertEqual(hidden[name], plain[name], f"{text} {name}")
            shown, _ = self.frames_of(script, dict(self.R36S, PP_DEVICE_FACTS=self.facts(1)))
            self.assertNotEqual(shown["systems.fb"], hidden["systems.fb"], text)  # the status bar's icon
            self.assertNotEqual(shown["set-00.fb"], hidden["set-00.fb"], text)    # the Wi-Fi row first

    def test_sleep_never_starts_ppwifi(self):
        settings_file(self.games, "sleep_poweroff_s=14400\n")
        r = self.go("waitall\npress POWER\nwaitlog sleep_wake\nquit\n",
                    env=dict(self.R36S, PP_DEVICE_FACTS=self.facts(0), PP_FAKE_SLEEP="1", PP_FAKE_RTC="1794096000"))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("host sleep", r.stdout)
        self.assertIn("screen_on reason=wake", r.stdout)
        self.assertNotIn("host wifi", r.stdout)
        self.assertEqual(self.calls(), [])
        # The same on an image with Wi-Fi and the fact 1 (the V4): suspend and resume, as before.
        r = self.go("waitall\npress POWER\nwaitlog host wifi resume\nquit\n",
                    env={"PP_FAKE_SLEEP": "1", "PP_FAKE_RTC": "1794096000"})
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.count("host wifi suspend"), 1)
        self.assertEqual(r.stdout.count("host wifi resume"), 1)

    def runtime(self):
        with open(os.path.join(self.run_dir, "retroarch-runtime.cfg")) as fh:
            return fh.read()

    def test_retroarch_rotation_follows_the_menu(self):
        """The V4 (no word): the runtime file has no video_rotation, so retroarch.cfg's and
        retroarch-protected.cfg's 2 stands, as before. pp_rotate=0: video_rotation 0 in the runtime
        file, for a game and for RetroArch's own menu, before the user's retroarch-append.cfg."""
        launch = "waitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n"
        ra_menu = "waitall\npress START\npress L1\npress UP\npress UP\npress UP\npress A\nwaitlog menu_back\nquit\n"
        for script in (launch, ra_menu):
            r = self.go(script)
            self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
            self.assertNotIn("video_rotation", self.runtime())
            r = self.go(script, env=dict(self.R36S, PP_DEVICE_FACTS=self.facts(0)))
            self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
            self.assertIn('\nvideo_rotation = "0"\n', self.runtime())
            with open(os.path.join(self.run_dir, "ra-args")) as fh:
                args = fh.read()
            runtime = os.path.join(self.run_dir, "retroarch-runtime.cfg")
            self.assertIn(runtime + "|" + self.games + "/PaperPlane/retroarch-append.cfg", args)
        # pp_rotate=0 alone (no pp_screen) is enough: the menu's own decision.
        r = self.go(launch, env={"pp_rotate": "0"})
        self.assertIn('video_rotation = "0"', self.runtime())
        # The V4's own files keep 2.
        for name in ("retroarch.cfg", "retroarch-protected.cfg"):
            cfg = read_cfg(os.path.join(CFG_DIR, name))
            self.assertEqual(cfg["video_rotation"], "2", name)


THEMES_DIR = os.path.join(ROOT, "out", "theme")  # the carousel themes' folders: python3 -I scripts/build_theme.py
THEME_DIR = os.path.join(THEMES_DIR, "art-book-next")
PIXEL_DIR = os.path.join(THEMES_DIR, "pixel")


class SettingsCase(Base):
    """Three systems with a game each, and Settings' rows by name."""

    def setUp(self):
        super().setUp()
        for folder in ("GBA", "NES", "SNES"):
            touch(os.path.join(self.games, "Roms", folder_of(folder), f"Test {folder}.{SYSTEMS[folder]}"))
        self.settings_path = os.path.join(self.games, "PaperPlane", "settings.txt")

    def go(self, script, settings=None, env=None):
        if settings is not None:
            settings_file(self.games, settings)
        r = self.menu.go("waitall\nwait\nwaitbattery\n" + script + "quit\n", env=dict(env or {}, pp_testlog="1"))
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotIn("runtime error", r.stderr)
        self.assertNotIn("ERROR: AddressSanitizer", r.stderr)
        return r.stdout

    @staticmethod
    def row(name):
        """From the home screen: Settings on that row of General, its submenus or Appearance."""
        rows = rows_with(V4_SETTINGS)
        appearance = rows[rows.index("tab-appearance") + 1:rows.index("tab-apps")]
        if name in appearance:
            return "press START\npress R1\n" + "press DOWN\n" * appearance.index(name)
        return "press START\n" + to_setting(rows, name)

    def saved(self):
        with open(self.settings_path) as fh:
            return fh.read()


class TestSettingsChoices(SettingsCase):
    """A on a Settings row with named choices (src/core/settings.h pp_setting_choices): all of them, on the one in force;
    A takes one, B leaves it as it was. Left and Right still change the row in place."""

    LISTS = ("screensaver", "screen-off", "sleep-after", "auto-off", "power-button", "focus", "clock", "time-zone", "language",
             "background", "accent", "font", "text-size")

    def each_row(self, script):
        """Settings through every such row, script (its {} the row's name) on each."""
        rows = rows_with(V4_SETTINGS)

        def through(head):
            """Down that tab or submenu, past its last row: its first again."""
            s = ""
            for name in rows[rows.index(head) + 1:]:
                if name.startswith(("tab-", "page-")):
                    break
                s += script.replace("{}", name) if name in self.LISTS else ""
                s += "press A\n" + through("page-" + name) + "press B\n" if "page-" + name in rows else ""
                s += "press DOWN\n"
            return s
        return "press START\n" + through("tab-general") + "press R1\n" + through("tab-appearance")

    def test_a_opens_the_choices_and_b_or_start_leaves_the_setting(self):
        """Every such row: a list, on the one in force; B and Start go back to the row, nothing saved."""
        out = self.go(self.each_row("snap {}-row\npress A\nsnap {}-list\npress DOWN\npress B\nsnap {}-b\npress A\nsnap {}-again\n"
                                    "press DOWN\npress START\nsnap {}-start\n") + "sleep 1700\n", "theme=hangar-list\n")
        self.assertEqual(len(re.findall(r" setting_choices setting=\d+ choices=\d+\n", out)), 2 * len(self.LISTS), out)
        self.assertNotIn("settings_saved", out)
        for name in self.LISTS:
            row, opened = self.pixels(name + "-row"), self.pixels(name + "-list")
            self.assertNotEqual(row, opened, name)
            self.assertEqual(opened, self.pixels(name + "-again"), name)
            self.assertEqual(row, self.pixels(name + "-b"), name)
            self.assertEqual(row, self.pixels(name + "-start"), name)

    def test_taking_the_next_choice_is_the_same_as_right(self):
        """Down and A in the list against Right on the row: the same screen; with Left after each, the file as it was."""
        self.go(self.each_row("press A\npress DOWN\npress A\nsnap {}-taken\npress LEFT\npress RIGHT\nsnap {}-right\npress LEFT\n"
                              "snap {}-back\npress A\nsnap {}-list\npress B\n") + "sleep 1700\n", "theme=hangar-list\n")
        for name in self.LISTS:
            self.assertEqual(self.pixels(name + "-taken"), self.pixels(name + "-right"), name)
            self.assertNotEqual(self.pixels(name + "-taken"), self.pixels(name + "-back"), name)
        self.go("press START\npress A\npress LEFT\nwaitlog settings_saved\n")
        after = self.saved()
        self.go("press START\npress A\npress LEFT\nwaitlog settings_saved\n", "theme=hangar-list\n")
        self.assertEqual(after, self.saved())

    def test_the_one_in_force_changes_nothing(self):
        out = self.go(self.row("accent") + "snap row\npress A\npress A\nsnap taken\nsleep 1700\n", "theme=hangar-list\naccent=amber\n")
        self.assertEqual(self.pixels("row"), self.pixels("taken"))
        self.assertNotIn("settings_saved", out)

    @unittest.skipUnless(os.path.isdir(THEMES_DIR), "no themes built (scripts/build_theme.py)")
    def test_the_previews_rows_hide_with_a_shelf_theme(self):
        """Game picture and Preview video delay: not with a theme whose game lists are the Shelf, their values kept."""
        for theme, shown in (("hangar-list", True), ("art-book-next", True), ("pixel", False), ("cart", False)):
            out = self.go("waittheme\npress START\npress R1\npress DOWN\npress DOWN\npress RIGHT\nwaitlog settings_saved\n",
                          f"theme={theme}\nvideo_delay_ms=3000\ngame_picture=mix-title\n", env={"PP_THEMES_DIR": THEMES_DIR})
            rows = settings_rows(out)
            for name in ("game-picture", "video-delay"):
                self.assertEqual(name in rows, shown, (theme, name, rows))
            self.assertIn("game-video", rows)
            self.assertIn("\nvideo_delay_ms=3000\ngame_picture=mix-title\n", self.saved())

    def test_a_time_from_a_hand_edited_file(self):
        """70 s is not a choice: the list opens on the one below, and A takes that."""
        self.go(self.row("screen-off") + "press A\npress A\nwaitlog settings_saved\n", "theme=hangar-list\nscreen_off_s=70\n")
        self.assertIn("\nscreen_off_s=60\n", self.saved())

    def test_up_and_down_go_round_and_the_shoulders_a_page(self):
        """Accent colour has seven choices: Up from the first is the last, Down the first again; R1 the last, L1 the first."""
        self.go(self.row("accent") + "press A\nsnap first\npress UP\nsnap last\npress DOWN\nsnap round\npress R1\nsnap r1\npress L1\n"
                "snap l1\npress RIGHT\nsnap right\npress LEFT\nsnap left\n", "theme=hangar-list\n")
        for name in ("round", "l1", "left"):
            self.assertEqual(self.pixels("first"), self.pixels(name), name)
        for name in ("r1", "right"):
            self.assertEqual(self.pixels("last"), self.pixels(name), name)
        self.assertNotEqual(self.pixels("first"), self.pixels("last"))

    def test_numbers_and_on_off_take_a_as_before(self):
        """A is one step up on Volume and changes Resume game; a dimmed row does nothing. None opens a list."""
        out = self.go("press START\npress A\nwaitlog settings_saved\n", "volume=3\ntheme=hangar-list\n")
        self.assertIn("volume=4\n", self.saved())
        self.assertNotIn("setting_choices", out)
        out = self.go(self.row("resume-game") + "press A\nwaitlog settings_saved\n")
        self.assertIn("\nresume_game=off\n", self.saved())
        self.assertNotIn("setting_choices", out)
        for name, settings in (("sleep-after", "theme=hangar-list\nscreen_off_s=0\n"),
                               ("game-video-audio", "theme=hangar-list\ngame_video=off\n")):
            out = self.go(self.row(name) + "snap row\npress A\nsnap a\npress RIGHT\nsnap right\nsleep 1700\n", settings)
            self.assertEqual(self.pixels("row"), self.pixels("a"))
            self.assertEqual(self.pixels("row"), self.pixels("right"))
            self.assertNotIn("setting_choices", out)
            self.assertNotIn("settings_saved", out)


class TestSubmenus(SettingsCase):
    """Settings > General > Power management, Time & language and Emulators (src/core/ui.c PAGE_*)."""

    def test_their_rows(self):
        rows = settings_rows(self.go("press START\nwaitlog host settings_rows\n"))
        self.assertEqual(rows[rows.index("page-power") + 1:rows.index("page-time")],
                         ["screen-off", "sleep-after", "auto-off", "power-button"])
        self.assertEqual(rows[rows.index("page-time") + 1:rows.index("page-emulators")], ["clock", "time-zone", "language"])
        self.assertEqual(rows[rows.index("page-emulators") + 1:], ["emulator-gba", "emulator-snes", "emulator-n64", "emulator-amiga", "emulator-nds"])

    def test_b_and_start_go_back_to_the_row_and_the_shoulders_do_nothing(self):
        for page in ("power", "time", "emulators"):
            out = self.go(self.row(page) + "snap row\npress LEFT\npress RIGHT\nsnap sides\npress A\nsnap page\npress L1\npress R1\n"
                          "snap shoulders\npress DOWN\nsnap second\npress B\nsnap b\npress A\nsnap again\npress START\nsnap start\n"
                          "press B\nsnap home\n", "theme=hangar-list\n")
            for name, want in (("sides", "row"), ("b", "row"), ("start", "row"), ("shoulders", "page"), ("again", "page")):
                self.assertEqual(self.pixels(name), self.pixels(want), (page, name))
            for a, b in (("row", "page"), ("page", "second"), ("row", "home")):
                self.assertNotEqual(self.pixels(a), self.pixels(b), (page, a, b))
            self.assertNotIn("settings_tab", out)
            self.assertNotIn("settings_saved", out)

    def test_a_change_in_one_is_saved_after_settings_closes(self):
        self.go(self.row("power-button") + "press RIGHT\npress B\npress B\nwaitlog settings_saved\n", "power_button=off\n")
        self.assertIn("\npower_button=ask\n", self.saved())
        self.go(self.row("language") + "press RIGHT\nsnap other\npress LEFT\nsnap back\npress B\npress B\nwaitlog settings_saved\n")


class TestMenuControls(SettingsCase):
    """Settings > Appearance > Show menu controls (src/core/ui.c hints_kept, footer_on_show, footer_hints). Every screen with Off is
    tests/layout_compare.py --controls'; here, the change while the menu runs and what stays."""

    FOOT = 508  # 720x540: the footer's top

    def rows(self, name, first, last=540):
        return self.pixels(name)[first * 720 * 4:last * 720 * 4]

    def test_off_at_once_as_a_start_with_it(self):
        script = "snap home\npress A\nwait\nsnap games\npress B\n" + self.row("clock") + "snap row\npress A\nsnap list\n"
        shots = ("home", "games", "row", "list")
        self.go(self.row("menu-controls") + "press RIGHT\nwaitlog settings_saved\npress B\n" + script, "theme=hangar-list\n")
        self.assertIn("\nmenu_controls=off\n", self.saved())
        live = [self.pixels(n) for n in shots]
        self.go(script)
        self.assertEqual(live, [self.pixels(n) for n in shots])
        self.go(self.row("menu-controls") + "press A\nwaitlog settings_saved\npress B\n" + script)
        self.assertIn("\nmenu_controls=on\ntap_to_power=on\n", self.saved())
        on = [self.pixels(n) for n in shots]
        self.go(script, "theme=hangar-list\n")
        self.assertEqual(on, [self.pixels(n) for n in shots])
        self.assertTrue(all(a != b for a, b in zip(on, live)))

    def test_recent_games_and_input_test_as_with_on(self):
        rom = os.path.join(self.games, "Roms", "gba", "Test GBA.gba")
        touch(os.path.join(self.games, "PaperPlane", "recent", "recent.txt"),
              f"version=1\ngame={rom}\nsystem=GBA\nstate=none\nframe=none\nplayed_at=1794571200\n".encode())
        shots = []
        for on in ("on", "off"):
            self.go("press F\nwaitswitcher\nsnap recent\npress B\npress START\npress L1\npress UP\npress A\nsnap itest\n",
                    f"theme=hangar-list\nmenu_controls={on}\n")
            shots.append([self.pixels("recent"), self.pixels("itest")])
        self.assertEqual(shots[0], shots[1])

    def test_a_message_over_the_last_rows(self):
        """Off: a message is where the footer was, over the rows; the next key takes it away."""
        shots = []
        for on in ("on", "off"):
            settings_file(self.games, f"theme=hangar-list\nmenu_controls={on}\n")
            r = self.menu.go("wait\nwaitbattery\npress START\npress L1\nsnap before\npress A\nsnap message\npress DOWN\npress UP\n"
                             "snap after\nquit\n", env={"PP_FAKE_MOUNT_FAIL": "1", "pp_testlog": "1"})
            self.assertEqual(r.returncode, 0, r.stderr)
            shots.append(self.rows("message", self.FOOT))
        self.assertEqual(shots[0], shots[1])
        self.assertEqual(self.rows("message", 0, self.FOOT), self.rows("before", 0, self.FOOT))
        self.assertNotEqual(shots[1], self.rows("before", self.FOOT))
        self.assertEqual(self.pixels("after"), self.pixels("before"))

    @linux(LINUX_FS)
    def test_files_as_with_on(self):
        """Off: Files, its actions, its keyboard and marked items the same whole; Settings has no footer before and after."""
        shots = ("row", "root", "last", "marked", "actions", "keyboard", "closed")
        shown = (self.FOOT - 8 - FILES_LIST_Y) // FILES_ROW_H
        got = {}
        for on in ("on", "off"):
            self.go("press START\npress L1\nsnap row\npress A\nwaitfiles\nsnap root\n" + "press DOWN\n" * shown + "snap last\n"
                    "press SELECT\nsnap marked\npress SELECT\npress Y\nsnap actions\n" + "press DOWN\n" * 5 + "press A\nsnap keyboard\n"
                    "press SELECT\npress B\nwaitlog files_screen close\nsnap closed\n", f"theme=hangar-list\nmenu_controls={on}\n",
                    env={"PP_FAKE_FREE_BYTES": str(12 * 1024 ** 3)})
            got[on] = {n: self.pixels(n) for n in shots}
        for name in ("root", "last", "marked", "actions", "keyboard"):
            self.assertEqual(got["on"][name], got["off"][name], name)
        self.assertNotEqual(got["on"]["row"], got["off"]["row"])
        self.assertEqual(got["off"]["row"], got["off"]["closed"])

class PickerCase(Base):
    """A card for the first start's screens: three systems, the theme picker's previews (packed with and without the
    carousel themes') and its settings file's path."""

    SIZE = "720x540"

    @classmethod
    def setUpClass(cls):
        """The previews as the build makes them (python3 -I scripts/build_previews.py --platform rk3326, the suites'
        build-theme step: its picture tool is the Mac's, so the Linux run takes them as made), packed with and without
        the carousel themes'."""
        import build_previews
        screens = os.path.join(ROOT, "out", "previews", "rk3326", "screens")
        if not os.path.isdir(os.path.join(screens, cls.SIZE)):
            raise unittest.SkipTest("run python3 -I scripts/build_previews.py --platform rk3326")
        cls.top = tempfile.mkdtemp(prefix="pp-menu-previews-")
        cls.packs = {}
        hangar = [t for t in build_previews.THEMES if t not in build_previews.CAROUSEL]
        for name, themes in (("all", build_previews.THEMES), ("hangar", hangar)):
            d = os.path.join(cls.top, name)
            touch(os.path.join(d, cls.SIZE + ".pack"), build_previews.pack_bytes("rk3326", cls.SIZE, themes, screens))
            cls.packs[name] = d

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.top, ignore_errors=True)

    def setUp(self):
        super().setUp()
        for folder in ("GBA", "NES", "SNES"):
            touch(os.path.join(self.games, "Roms", folder_of(folder), f"Test {folder}.{SYSTEMS[folder]}"))
        self.settings_path = os.path.join(self.games, "PaperPlane", "settings.txt")

    def go(self, script, pack="all", env=None):
        e = {"PP_THEMES_DIR": THEMES_DIR, "PP_THEME_PREVIEWS": self.packs[pack] if pack else os.path.join(self.tmp, "none")}
        e.update(env or {})
        r = self.menu.go(script, env=e)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotIn("runtime error", r.stderr)
        self.assertNotIn("ERROR: AddressSanitizer", r.stderr)
        return r

    def saved(self):
        with open(self.settings_path) as fh:
            return fh.read()


class TestSettingsThemes(PickerCase):
    """A on Settings > Appearance > Theme: the same themes and pictures as at the first start, on the theme in force, and
    the community themes after them; B leaves the theme, A takes one. No question after it."""

    THEME = "press START\npress R1\n"  # Appearance's first row

    def start(self, script, settings="theme=hangar-list\n", pack="all", env=None):
        if settings:
            settings_file(self.games, settings)
        return self.go("waitall\nwait\nwaitbattery\n" + self.THEME + script + "quit\n", pack, dict(env or {}, pp_testlog="1"))

    def test_on_the_theme_in_force_and_b_leaves_it(self):
        r = self.start("snap row\npress A\nsnap themes\npress LEFT\npress LEFT\npress B\nsnap b\nsleep 1700\n")
        self.assertRegex(r.stdout, r" theme_picker shown=1 themes=5 pictures=5 selected=hangar-list load_ms=\d+\n")
        self.assertEqual(self.pixels("row"), self.pixels("b"))
        self.assertNotIn("settings_saved", r.stdout)
        self.assertNotIn("artbook_file", r.stdout)  # no theme is read while the selection moves
        self.keep("themes", "theme-picker-07-settings")

    def test_a_takes_it_as_left_and_right_do(self):
        """Hangar - Grid from the pictures against Right from Hangar - List on the row: the same screens after it."""
        after = "waitlog settings_saved\nsnap row\npress B\nsnap home\n"
        r = self.start("press A\npress LEFT\npress A\n" + after)
        self.assertNotIn("theme_picked", r.stdout)
        self.assertNotIn("focus_picked", r.stdout)
        self.assertIn("theme=hangar-grid\n", self.saved())
        taken = self.pixels("row"), self.pixels("home"), self.saved()
        self.start("press RIGHT\n" + after)
        self.assertEqual((self.pixels("row"), self.pixels("home"), self.saved()), taken)

    def test_the_theme_in_force_taken_changes_nothing(self):
        r = self.start("snap row\npress A\npress A\nsnap taken\nsleep 1700\n", "theme=hangar-list\naccent=amber\n")
        self.assertEqual(self.pixels("row"), self.pixels("taken"))
        self.assertNotIn("settings_saved", r.stdout)

    def test_community_themes_on_the_next_page(self):
        """Six of them: five on the second page, one on the third; R1 goes a page, Right through all, L1 back."""
        for i in range(6):
            shutil.copytree(os.path.join(THEMEC_SOURCES, "mint"), os.path.join(self.games, "PaperPlane", "themes", f"mint-{i}"))
        self.start("press A\nsnap p1\npress R1\nsnap p2\npress RIGHT\npress RIGHT\npress RIGHT\npress RIGHT\npress RIGHT\nsnap p3\n"
                   "press L1\nsnap p2-again\npress L1\nsnap p1-first\npress LEFT\nsnap round\npress B\nsnap b\n")
        self.assertNotEqual(self.pixels("p1"), self.pixels("p2"))
        self.assertNotEqual(self.pixels("p2"), self.pixels("p3"))
        self.assertEqual(self.pixels("p2"), self.pixels("p2-again"))
        self.assertEqual(self.pixels("p3"), self.pixels("round"))  # Left from the first theme: the last
        self.keep("p2", "theme-picker-08-settings-community")

    def test_without_previews_the_names(self):
        """No previews for the screen: the list of names, on the theme in force; Down from Hangar - List and A."""
        r = self.start("press A\nsnap names\npress DOWN\npress A\nwaitlog settings_saved\n", pack=None)
        self.assertIn(" theme_picker shown=0 ", r.stdout)
        self.assertIn(" setting_choices ", r.stdout)
        self.assertIn("theme=hangar-grid\n", self.saved())
        self.keep("names", "theme-picker-09-settings-names")


class TestThemePicker(PickerCase):
    """The first start's theme picker (src/features/theme_picker.h): on a start whose settings have no theme line, "Choose
    a theme" before the home screen, with the previews scripts/build_previews.py makes (drawn here by this build, at
    720x540), Hangar - Grid selected; Left and Right move, A takes the theme and saves it."""

    def test_the_first_start_shows_it_with_hangar_grid_selected(self):
        """No settings file: the picker, five themes with a picture each, Hangar - Grid selected; the home screen is
        not drawn under it."""
        self.assertFalse(os.path.exists(self.settings_path))
        r = self.go("waitall\nsnap picker\nquit\n")
        self.assertRegex(r.stdout, r" theme_picker shown=1 themes=5 pictures=5 selected=hangar-grid load_ms=\d+\n")
        self.keep("picker", "theme-picker-01-first-start")
        home = self.go("waitall\nsnap home\nquit\n", env={"PP_THEME_PREVIEWS": os.path.join(self.tmp, "none")})
        self.assertNotEqual(self.pixels("picker"), self.pixels("home"))

    def test_community_themes_are_not_offered(self):
        """A community theme on the card (src/features/themes_dir.h): the picker offers the five built-in themes only;
        Left five times goes round to Hangar - Grid; nothing of the community theme is read or built."""
        shutil.copytree(os.path.join(THEMEC_SOURCES, "mint"), os.path.join(self.games, "PaperPlane", "themes", "mint"))
        r = self.go("waitall\n" + "press LEFT\n" * 5 + "press A\nquit\n", env={"pp_testlog": "1"})
        self.assertRegex(r.stdout, r" theme_picker shown=1 themes=5 pictures=5 selected=hangar-grid ")
        self.assertIn(" theme_picked theme=hangar-grid\n", r.stdout)
        self.assertNotIn("theme_build", r.stdout)
        self.assertFalse(os.path.exists(os.path.join(self.games, "PaperPlane", "Cache")))

    def test_a_saves_the_theme_and_opens_its_home_screen(self):
        """A on Hangar - Grid, then A on Single system mode's Off: the grid at once, as a start with that theme saved draws it,
        and theme=hangar-grid in the settings file; the next start shows no picker."""
        # waitbattery: the title bar's battery reading is in before each snap (under load it can come after).
        r = self.go("waitall\nwaitbattery\npress A\npress A\nsnap picked\nquit\n")
        self.assertIn(" theme_picked theme=hangar-grid\n", r.stdout)
        self.assertIn(" focus_picked system=off\n", r.stdout)
        self.assertNotIn(" focus system=", r.stdout)  # Off, as the start had it: nothing changes
        self.assertIn("theme=hangar-grid\n", self.saved())
        self.assertIn("focus=off\n", self.saved())
        picked = self.pixels("picked")
        r = self.go("waitall\nwaitbattery\nsnap again\nquit\n")
        self.assertNotIn("theme_picker", r.stdout)
        self.assertEqual(self.pixels("again"), picked)

    def test_art_book_next_is_ready_when_taken(self):
        """Left twice to Art Book Next (past Pixel), whose files are read while it is selected; A: its screen, as a start
        with it saved draws it."""
        r = self.go("waitall\npress LEFT\nwaittheme\npress LEFT\nwaittheme\npress A\nwaittheme\npress A\nwaittheme\nsnap picked\n"
                    "quit\n", env={"pp_testlog": "1"})
        self.assertIn(" theme_picked theme=art-book-next\n", r.stdout)
        self.assertIn("theme=art-book-next\n", self.saved())
        # Each carousel theme's file was read while it was selected, before A (the pre-load): Pixel's, then Art Book
        # Next's (Pixel's let go).
        self.assertEqual(len(re.findall(r" artbook_file kind=values ", r.stdout[:r.stdout.index(" theme_picked ")])), 2)
        picked = self.pixels("picked")
        self.keep("picked", "theme-picker-02-art-book-next-taken")
        self.go("waitall\nwaittheme\nsnap again\nquit\n", env={"pp_testlog": "1"})
        self.assertEqual(self.pixels("again"), picked)

    def test_pixel_is_ready_when_taken(self):
        """Left to Pixel, whose files are read while it is selected; A: its screen, as a start with it saved draws it."""
        r = self.go("waitall\npress LEFT\nwaittheme\nsnap selected\npress A\nwaittheme\npress A\nwaittheme\nsnap picked\nquit\n",
                    env={"pp_testlog": "1"})
        self.assertIn(" theme_picked theme=pixel\n", r.stdout)
        self.assertIn("theme=pixel\n", self.saved())
        self.assertLess(r.stdout.index(" artbook_file kind=values "), r.stdout.index(" theme_picked "))
        self.keep("selected", "theme-picker-05-pixel-selected")
        picked = self.pixels("picked")
        self.keep("picked", "theme-picker-06-pixel-taken")
        self.go("waitall\nwaittheme\nsnap again\nquit\n", env={"pp_testlog": "1"})
        self.assertEqual(self.pixels("again"), picked)

    def test_hangar_list_and_round_the_ends(self):
        """Right from Hangar - Grid: Hangar - List; Left five times goes round to it again; A takes it."""
        r = self.go("waitall\npress RIGHT\nsnap a\n" + "press LEFT\n" * 5 + "waittheme\nsnap b\npress A\npress A\nquit\n")
        self.assertEqual(self.pixels("a"), self.pixels("b"))
        self.assertIn(" theme_picked theme=hangar-list\n", r.stdout)
        self.assertIn("theme=hangar-list\n", self.saved())

    def test_up_and_down_move_a_row(self):
        """Two rows (Cart, Art Book Next, Pixel; Hangar - Grid, Hangar - List): Up from Hangar - Grid to Cart, Up again
        stays; Down back to Hangar - Grid, Down again stays; Right then Up: Art Book Next, taken with A."""
        r = self.go("waitall\nsnap grid\npress UP\nwaittheme\nsnap cart\npress UP\nwaittheme\nsnap cart2\npress DOWN\nsnap grid2\n"
                    "press DOWN\nsnap grid3\npress RIGHT\npress UP\nwaittheme\npress A\nquit\n")
        self.assertEqual(self.pixels("cart"), self.pixels("cart2"))
        self.assertEqual(self.pixels("grid"), self.pixels("grid2"))
        self.assertEqual(self.pixels("grid"), self.pixels("grid3"))
        self.assertNotEqual(self.pixels("grid"), self.pixels("cart"))
        self.assertIn(" theme_picked theme=art-book-next\n", r.stdout)

    def test_other_keys_do_nothing(self):
        """B, X, Y, L1, R1, L2, R2, Select and Start change nothing: no theme taken, no Settings."""
        keys = "".join(f"press {k}\n" for k in ("B", "X", "Y", "L1", "R1", "L2", "R2", "SELECT", "START"))
        r = self.go("waitall\nsnap before\n" + keys + "snap after\nquit\n")
        self.assertEqual(self.pixels("before"), self.pixels("after"))
        self.assertNotIn("theme_picked", r.stdout)
        self.assertNotIn("theme=", self.saved() if os.path.exists(self.settings_path) else "")

    def test_power_asks_over_it_as_usual(self):
        """Power held with Ask first: the usual dialog over the picker; B closes it and the picker is as it was."""
        touch(self.settings_path, b"power_button=ask\n")
        r = self.go("waitall\nsnap before\ndown POWER\nsleep 1100\nup POWER\nsnap power\npress B\nsnap after\nquit\n")
        self.assertNotEqual(self.pixels("before"), self.pixels("power"))
        self.assertEqual(self.pixels("before"), self.pixels("after"))
        self.keep("power", "theme-picker-03-power")
        self.assertNotIn("theme_picked", r.stdout)

    def test_a_settings_file_without_a_theme_line(self):
        """A settings file without a theme line: the picker, once; its other settings kept, but Background, Accent
        colour and Font, which choosing a theme puts at Theme."""
        touch(self.settings_path, b"volume=7\naccent=teal\n")
        r = self.go("waitall\npress A\npress A\nquit\n")
        self.assertIn(" theme_picker shown=1 ", r.stdout)
        text = self.saved()
        self.assertIn("theme=hangar-grid\n", text)
        self.assertIn("volume=7\n", text)
        self.assertIn("accent=theme\n", text)

    def test_nothing_is_saved_before_a_theme_is_taken(self):
        """The volume changed on the picker is not saved on its own (a file then would have a theme line and the picker
        would not come back); A saves it with the theme."""
        self.go("waitall\npress VOLUP\nsleep 1700\nquit\n")
        self.assertFalse(os.path.exists(self.settings_path))
        r = self.go("waitall\nquit\n")
        self.assertIn(" theme_picker shown=1 ", r.stdout)
        self.go("waitall\npress VOLDOWN\npress A\nsleep 1700\nquit\n")
        self.assertFalse(os.path.exists(self.settings_path))  # the theme taken, Single system mode not yet answered
        self.go("waitall\npress VOLDOWN\npress A\npress A\nquit\n")
        self.assertIn("theme=hangar-grid\n", self.saved())
        self.assertIn("volume=13\n", self.saved())  # 14, the default, one step down

    def test_a_saved_theme_reads_nothing_for_it(self):
        """A start with a theme saved: no picker and nothing read for it (no line, not even a refused pack's)."""
        touch(self.settings_path, b"theme=hangar-list\n")
        r = self.go("waitall\nsnap home\nquit\n", pack=None)
        self.assertNotIn("theme_picker", r.stdout)
        # Where the previews are missing, the first start says so: that line is what an attempt would leave.
        os.remove(self.settings_path)
        r = self.go("waitall\nquit\n", pack=None)
        self.assertIn(' theme_picker shown=0 why="720x540.pack: cannot open"\n', r.stdout)

    def test_without_art_book_next_the_two_hangar_themes(self):
        """An image without the carousel themes' folders: the two Hangar themes, Hangar - Grid selected; Right, A: Hangar -
        List."""
        r = self.go("waitall\nsnap two\npress RIGHT\npress RIGHT\npress A\nquit\n", pack="hangar",
                    env={"PP_THEMES_DIR": os.path.join(self.tmp, "no-theme")})
        self.assertRegex(r.stdout, r" theme_picker shown=1 themes=2 pictures=2 selected=hangar-grid ")
        self.keep("two", "theme-picker-04-without-art-book-next")
        self.assertIn(" theme_picked theme=hangar-grid\n", r.stdout)  # Right twice: round to it again

    def test_button_sounds_as_elsewhere(self):
        """A move sounds, A confirms, B and Down on the bottom row (nothing to do) do not move: B is silent, Down
        bumps."""
        r = self.go("waitall\npress RIGHT\npress B\npress DOWN\npress A\nquit\n",
                    env={"PP_UISOUND_FAKE_PCM": "1", "pp_testlog": "1"})
        names = [re.search(r"name=(\S+)", m.group(1)).group(1)
                 for m in re.finditer(r" uisound_fake op=sound\s*(.*)$", r.stdout, re.M)]
        self.assertEqual(names, ["move", "bump", "confirm"], r.stdout)

    def test_focus_mode_is_asked_after_the_theme(self):
        """After A on a theme: "Single system mode", Off selected, then every system of the chip's list (games or not); Down
        and A on Game Boy Advance: its game list at once, as a start with both saved draws it; nothing else read."""
        r = self.go("waitall\nwaitbattery\npress A\nsnap question\npress DOWN\nsnap gba\npress A\nwait\nsnap list\nquit\n",
                    env={"pp_testlog": "1"})
        self.assertIn(f" focus_question systems={len(chip_systems('rk3326'))}\n", r.stdout)
        self.assertLess(r.stdout.index(" theme_picked "), r.stdout.index(" focus_question "))
        self.assertIn(" focus_picked system=GBA\n", r.stdout)
        self.assertIn(" focus system=GBA systems=1\n", r.stdout)
        self.assertIn("theme=hangar-grid\n", self.saved())
        self.assertIn("focus=GBA\n", self.saved())
        self.assertNotEqual(self.pixels("question"), self.pixels("gba"))
        self.keep("question", "theme-picker-07-focus-mode")
        self.keep("gba", "theme-picker-08-focus-mode-gba")
        r = self.go("waitall\nwait\nwaitbattery\nsnap again\nquit\n", env={"pp_testlog": "1"})
        self.assertNotIn("theme_picker", r.stdout)
        self.assertNotIn("focus_question", r.stdout)
        self.assertRegex(r.stdout, r" systems_ready count=1 ms=\d+ focus=GBA\n")
        self.assertEqual(self.pixels("again"), self.pixels("list"))

    def test_focus_mode_question_moves_round_and_by_pages_in_the_theme_taken(self):
        """Up from Off goes round to the last system (Ports); R1 and L1 a page; B and Start do nothing; drawn in the
        theme just taken (Pixel's differs from Hangar's)."""
        last = chip_systems("rk3326")[-1]
        r = self.go("waitall\npress A\nsnap hangar\npress B\npress START\nsnap still\npress R1\npress L1\nsnap paged\n"
                    "press UP\npress A\nquit\n")
        self.assertEqual(self.pixels("hangar"), self.pixels("still"))
        self.assertEqual(self.pixels("hangar"), self.pixels("paged"))
        self.assertIn(f" focus_picked system={last}\n", r.stdout)
        self.assertIn(f"focus={last}\n", self.saved())
        os.remove(self.settings_path)
        self.go("waitall\npress LEFT\nwaittheme\npress A\nwaittheme\nsnap pixel\nquit\n", env={"pp_testlog": "1"})
        self.assertNotEqual(self.pixels("hangar"), self.pixels("pixel"))
        self.keep("pixel", "theme-picker-09-focus-mode-pixel")


LANG_DIR = os.path.join(ROOT, "out", "lang")  # the catalogues (make lang)
CJK_FONT = os.path.join(ROOT, "out", "fonts", "cjk-sc.bin")  # the Chinese glyphs (python3 -I scripts/build_cjk.py)
FONT_DIR = os.path.join(ROOT, "out", "fonts")  # the cell fonts' glyph files (python3 -I scripts/build_fonts.py)
CELL_FONTS = ["rounded", "recursive", "ubuntu", "departure"]  # Settings > Appearance > Font's order after Classic


class TestFont(Base):
    """Settings > Appearance > Font (src/core/cellfont.h): Classic (Spleen) by default, which opens no font's file
    (TestLanguages.test_english_reads_no_catalogue); another font maps its own file once, before the first screen with
    text, and no other; the row changes the font at once, every screen as a start in it draws it; a missing file draws
    the Classic font."""

    def setUp(self):
        super().setUp()
        with open(os.path.join(ROOT, "fonts", "cellfonts.json")) as fh:
            self.pins = json.load(fh)["fonts"]
        for f in CELL_FONTS:
            self.assertTrue(os.path.isfile(os.path.join(FONT_DIR, self.pins[f]["file"])), "run python3 -I scripts/build_fonts.py")
        for folder in ("GBA", "NES", "SNES"):
            touch(os.path.join(self.games, "Roms", folder_of(folder), f"Test {folder}.{SYSTEMS[folder]}"))
        touch(os.path.join(self.games, "Roms", "gba", "Pokémon Rubí (España).gba"))
        self.settings_path = os.path.join(self.games, "PaperPlane", "settings.txt")

    def fgo(self, script, env=None):
        e = {"PP_FONT_DIR": FONT_DIR}
        e.update(env or {})
        r = self.menu.go(script, env=e)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotIn("runtime error", r.stderr)
        self.assertNotIn("ERROR: AddressSanitizer", r.stderr)
        return r

    def saved(self):
        with open(self.settings_path) as fh:
            return fh.read()

    @linux(LINUX_MMAP)
    def test_each_font_is_mapped_before_the_first_screen(self):
        """font=<font>: its file mapped once (its size as fonts/cellfonts.json pins it), by the worker before the
        settings are handed to the screens, and no other file (font=classic: none); the home screen, a game list with
        accented names and Settings differ from Classic's and from every other font's."""
        touch(self.settings_path, b"theme=hangar-list\nfont=classic\n")
        r = self.fgo("waitall\nsnap classic\npress A\nwait\nsnap classic-list\npress B\npress START\nsnap classic-settings\nquit\n")
        self.assertNotIn(" font_file ", r.stdout)
        self.assertRegex(r.stdout, r" settings_loaded .* font=classic\n")
        seen = {"classic": [self.pixels("classic" + n) for n in ("", "-list", "-settings")]}
        for i, f in enumerate(CELL_FONTS):
            touch(self.settings_path, f"theme=hangar-list\nfont={f}\n".encode())
            r = self.fgo(f"waitall\nsnap {f}\npress A\nwait\nsnap {f}-list\npress B\npress START\nsnap {f}-settings\nquit\n")
            lines = re.findall(r" font_file .*\n", r.stdout)
            self.assertEqual(len(lines), 1, r.stdout)
            self.assertRegex(lines[0], rf" font_file font={f} map=1 bytes={self.pins[f]['bytes']} us=\d+\n")
            self.assertLess(r.stdout.index(" font_file "), r.stdout.index(" settings_loaded "))
            self.assertRegex(r.stdout, rf" settings_loaded .* font={f}\n")
            frames = [self.pixels(f + n) for n in ("", "-list", "-settings")]
            for other, theirs in seen.items():
                for a, b in zip(frames, theirs):
                    self.assertNotEqual(a, b, f"{f} draws as {other}")
            seen[f] = frames
            self.keep(f"{f}-list", f"font-{i + 1:02d}-list-{f}")
        self.keep("classic-list", "font-00-list-classic")

    def test_the_row_changes_it_at_once(self):
        """Settings > Appearance > Font (after Theme, Background and Accent colour): Right gives Rounded at once, the page and the home
        screen as a start in Rounded draws them, and saves font=rounded; Left back to Classic draws as before; Left again
        gives Theme (Hangar's Ubuntu), then round to Departure, as a start in it draws it."""
        touch(self.settings_path, b"theme=hangar-list\nfont=classic\n")
        # waitbattery: the title bar's battery reading is in before each start's snap (under load it can come after).
        to_row = "waitall\nwaitbattery\nsnap home-classic\npress START\npress R1\npress DOWN\npress DOWN\npress DOWN\nsnap row-classic\n"
        r = self.fgo(to_row + "press RIGHT\nsnap row-rounded\npress B\nsnap home-rounded\nwaitlog settings_saved\nquit\n")
        self.assertEqual(re.findall(r" font_file (font=\w+ map=1) ", r.stdout), ["font=rounded map=1"], r.stdout)
        self.assertIn("\nfont=rounded\n", self.saved())
        self.fgo("waitall\nwaitbattery\nsnap home-start\npress START\npress R1\npress DOWN\npress DOWN\npress DOWN\nsnap row-start\n"
                 "press LEFT\nsnap row-back\npress LEFT\nsnap row-theme\npress LEFT\nsnap row-departure\npress B\nsnap home-departure\n"
                 "waitlog settings_saved\nquit\n")
        self.assertEqual(self.pixels("row-rounded"), self.pixels("row-start"))
        self.assertEqual(self.pixels("home-rounded"), self.pixels("home-start"))
        self.assertEqual(self.pixels("row-back"), self.pixels("row-classic"))
        self.assertIn("\nfont=departure\n", self.saved())
        self.fgo("waitall\nwaitbattery\nsnap home-departure-start\nquit\n")
        self.assertEqual(self.pixels("home-departure"), self.pixels("home-departure-start"))
        self.keep("row-rounded", "font-05-settings-row")

    def test_a_missing_file_draws_classic(self):
        """A font chosen with no file on the image: tried once, the Classic font drawn, the setting kept. The same for
        the default (Ubuntu, no font line)."""
        touch(self.settings_path, b"theme=hangar-list\nfont=classic\n")
        self.fgo("waitall\nsnap classic\npress START\nsnap classic-settings\nquit\n")
        for text, word in ((b"theme=hangar-list\nfont=ubuntu\n", "ubuntu"), (b"theme=hangar-list\n", "theme")):
            touch(self.settings_path, text)
            r = self.fgo("waitall\nsnap none\npress START\nsnap none-settings\nquit\n",
                         env={"PP_FONT_DIR": os.path.join(self.tmp, "none")})
            self.assertEqual(r.stdout.count(" font_file font=ubuntu failed=unreadable\n"), 1, r.stdout)
            self.assertRegex(r.stdout, rf" settings_loaded .* font={word}\n")
            self.assertEqual(self.pixels("classic"), self.pixels("none"))
            self.assertEqual(self.pixels("classic-settings"), self.pixels("none-settings"))
            self.assertEqual(self.saved(), text.decode())

    def test_ubuntu_by_default(self):
        """A settings file without a font line: Font at Theme, Hangar's Ubuntu, its file mapped once by the worker before
        the settings reach the screens, drawn as font=ubuntu draws; Settings shows Theme where it showed Ubuntu (the
        Font row's value), the rest of the page the same."""
        touch(self.settings_path, b"theme=hangar-list\nfont=ubuntu\n")
        self.fgo("waitall\nsnap chosen\npress START\npress R1\nsnap chosen-settings\nquit\n")
        touch(self.settings_path, b"theme=hangar-list\n")
        r = self.fgo("waitall\nsnap default\npress START\npress R1\nsnap default-settings\nquit\n")
        lines = re.findall(r" font_file .*\n", r.stdout)
        self.assertEqual(len(lines), 1, r.stdout)
        self.assertRegex(lines[0], rf" font_file font=ubuntu map=1 bytes={self.pins['ubuntu']['bytes']} us=\d+\n")
        self.assertLess(r.stdout.index(" font_file "), r.stdout.index(" settings_loaded "))
        self.assertEqual(self.pixels("chosen"), self.pixels("default"))
        chosen, default = self.pixels("chosen-settings"), self.pixels("default-settings")
        rows = [y for y in range(len(chosen) // (720 * 4)) if chosen[y * 720 * 4:(y + 1) * 720 * 4] != default[y * 720 * 4:(y + 1) * 720 * 4]]
        self.assertTrue(rows)
        self.assertLess(rows[-1] - rows[0], 40, rows)  # one row of the page: Font's value

    def test_no_card_draws_classic_and_reads_no_font_file(self):
        """No GAMES (no settings read): the built-in Classic font, no glyph file opened, with or without Ubuntu's file
        on the image; text, never a blank screen."""
        e = {"PP_FAKE_MOUNT_FAIL": "1"}
        r = self.fgo("wait\nwaitbattery\nsnap with\npress START\nsnap with-settings\nquit\n", env=e)
        self.assertNotIn(" font_file ", r.stdout)
        r = self.fgo("wait\nwaitbattery\nsnap none\npress START\nsnap none-settings\nquit\n",
                     env=dict(e, PP_FONT_DIR=os.path.join(self.tmp, "none")))
        self.assertNotIn(" font_file ", r.stdout)
        for name in ("none", "none-settings"):
            panel = self.pixels(name)
            light = sum(1 for i in range(1, len(panel), 4) if panel[i] > 0x80)  # light text on the dark background
            self.assertGreater(light, 1000, name)
        self.assertEqual(self.pixels("with"), self.pixels("none"))
        self.assertEqual(self.pixels("with-settings"), self.pixels("none-settings"))


class TestLanguages(PickerCase):
    """The menu's language (src/core/lang.h): English reads no catalogue; another language's catalogue is read before
    the first screen with text; the first start lists the languages before the theme picker; Settings > General's
    Language row changes it at once; the catalogues match the template and fit every screen (tests/layout_tour.py runs
    the layout rules per language)."""

    def setUp(self):
        super().setUp()
        for code in ("es", "pt", "zh"):
            self.assertTrue(os.path.isfile(os.path.join(LANG_DIR, code + ".mo")), "run make lang")
        self.assertTrue(os.path.isfile(CJK_FONT), "run python3 -I scripts/build_cjk.py")

    def golang(self, script, env=None, pack="all"):
        e = {"PP_LANG_DIR": LANG_DIR, "PP_CJK_FONT": CJK_FONT, "PP_FONT_DIR": FONT_DIR}
        e.update(env or {})
        return self.go(script, pack=pack, env=e)

    def test_template_and_catalogues_are_complete(self):
        """lang/menu.pot is what src/ gives; every catalogue has every text, no stray one, the same printf
        conversions and the language's plural forms (scripts/lang_mo.py --check)."""
        for argv in (["scripts/lang_pot.py", "--check"], ["scripts/lang_mo.py", "--check"]):
            r = subprocess.run([sys.executable, "-I"] + argv, cwd=ROOT, capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    def test_english_reads_no_catalogue(self):
        """English, saved or by default, in the Classic font: no catalogue and no glyph file is opened (lang.c, cjk.c
        and cellfont.c log every attempt, refused or not), Settings with its Language row ("English") and its Appearance
        tab (the Font row, "Classic") included. English by default with the default font (Ubuntu): only that font's
        file."""
        touch(self.settings_path, b"theme=hangar-list\nlanguage=en\nfont=classic\n")
        r = self.golang("waitall\nsnap home\npress A\nsnap list\npress B\npress START\nsnap settings\npress R1\n"
                        "press DOWN\npress DOWN\npress DOWN\nsnap font-row\nquit\n")
        self.assertNotIn(" language ", r.stdout)
        self.assertNotIn(" cjk_font ", r.stdout)
        self.assertNotIn(" font_file ", r.stdout)
        touch(self.settings_path, b"theme=hangar-list\nfont=classic\n")
        r = self.golang("waitall\nsnap home2\nquit\n")
        self.assertNotIn(" language ", r.stdout)
        self.assertNotIn(" cjk_font ", r.stdout)
        self.assertNotIn(" font_file ", r.stdout)
        self.assertEqual(self.pixels("home"), self.pixels("home2"))
        touch(self.settings_path, b"theme=hangar-list\n")
        r = self.golang("waitall\nsnap home3\nquit\n")
        self.assertNotIn(" language ", r.stdout)
        self.assertNotIn(" cjk_font ", r.stdout)
        self.assertEqual(re.findall(r" font_file (font=\w+ map=1) ", r.stdout), ["font=ubuntu map=1"], r.stdout)

    def test_another_language_is_read_before_the_first_screen(self):
        """Spanish saved: its catalogue read once, before the settings are handed to the screens; the home screen's
        footer differs from English's."""
        touch(self.settings_path, b"theme=hangar-list\n")
        self.golang("waitall\nsnap en\nquit\n")
        touch(self.settings_path, b"theme=hangar-list\nlanguage=es\n")
        r = self.golang("waitall\nsnap es\nquit\n")
        self.assertEqual(len(re.findall(r" language lang=es read=1 bytes=\d+ entries=\d+ ms=\d+\n", r.stdout)), 1, r.stdout)
        self.assertLess(r.stdout.index(" language lang=es read=1"), r.stdout.index(" settings_loaded "))
        self.assertNotEqual(self.pixels("en"), self.pixels("es"))
        self.keep("es", "language-01-home-es")

    def test_a_missing_catalogue_shows_english(self):
        """Portuguese saved but no catalogue on the image: English, the setting kept."""
        # waitbattery: the title bar's battery reading is in before each snap (under load it can come after).
        touch(self.settings_path, b"theme=hangar-list\n")
        self.golang("waitall\nwaitbattery\nsnap en\nquit\n")
        touch(self.settings_path, b"theme=hangar-list\nlanguage=pt\n")
        r = self.golang("waitall\nwaitbattery\nsnap pt\nquit\n", env={"PP_LANG_DIR": os.path.join(self.tmp, "none")})
        self.assertIn(" language lang=pt failed=unreadable\n", r.stdout)
        self.assertEqual(self.pixels("en"), self.pixels("pt"))
        self.assertIn("language=pt\n", self.saved())

    def test_an_empty_card_is_asked_about_after_the_first_starts_choices(self):
        dev, card = os.path.join(self.tmp, "mmcblk1"), os.path.join(self.tmp, "card")
        os.makedirs(card)
        touch(dev, TestGamesCard.sector(self))
        r = self.golang("waitall\nwaitlog language_list\nsleep 700\npress A\nwaitlog theme_picker shown=1\nsleep 700\npress A\n"  # window
                        "waitlog focus_question\nsleep 700\npress A\nwaitlog games_card_ask\nquit\n",
                        env={"PP_GAMESCARD_DEV": dev, "PP_GAMESCARD_DIR": card, "PP_GAMESCARD_WAIT_MS": "0"})
        self.assertLess(r.stdout.index(" focus_question "), r.stdout.index(" games_card_ask"))
        self.assertEqual(os.listdir(card), [])

    def test_first_start_lists_the_languages_then_the_themes(self):
        """No settings file: the language list (English selected) before the theme picker; Down shows the list in
        Spanish at once; A takes Spanish and opens the picker in Spanish; nothing is saved until the theme is taken,
        then both are."""
        self.assertFalse(os.path.exists(self.settings_path))
        r = self.golang("waitall\nsnap list\npress DOWN\nsnap list-es\npress A\nsnap picker-es\nsleep 1700\nquit\n")
        self.assertIn(" language_list shown=1 languages=4\n", r.stdout)
        self.assertNotIn(" cjk_font ", r.stdout)  # 简体中文 in the list: the menu's own glyphs
        self.assertIn(" language_picked lang=es\n", r.stdout)
        self.assertLess(r.stdout.index(" language_list "), r.stdout.index(" theme_picker shown=1 "))
        self.assertNotEqual(self.pixels("list"), self.pixels("list-es"))
        self.keep("list", "language-02-first-start")
        self.keep("list-es", "language-03-first-start-es")
        self.keep("picker-es", "language-04-theme-picker-es")
        self.assertFalse(os.path.exists(self.settings_path))
        r = self.golang("waitall\nsnap again\npress DOWN\npress A\npress A\npress A\nquit\n")
        self.assertEqual(self.pixels("again"), self.pixels("list"))
        text = self.saved()
        self.assertIn("language=es\n", text)
        self.assertIn("theme=hangar-grid\n", text)
        r = self.golang("waitall\nquit\n")
        self.assertNotIn("language_list", r.stdout)
        self.assertNotIn("theme_picker", r.stdout)

    def test_first_start_without_the_font_file_draws_classic(self):
        """The first start (no settings file: the default font, Ubuntu) on an image without Ubuntu's file: the language
        list and the theme picker in Classic, as a first start with font=classic draws them."""
        touch(self.settings_path, b"font=classic\n")
        self.golang("waitall\nsnap list-classic\npress A\nsnap picker-classic\nquit\n")
        os.remove(self.settings_path)
        r = self.golang("waitall\nsnap list-none\npress A\nsnap picker-none\nquit\n", env={"PP_FONT_DIR": os.path.join(self.tmp, "none")})
        self.assertIn(" language_list shown=1 ", r.stdout)
        self.assertEqual(r.stdout.count(" font_file font=ubuntu failed=unreadable\n"), 1, r.stdout)
        self.assertEqual(self.pixels("list-classic"), self.pixels("list-none"))
        self.assertEqual(self.pixels("picker-classic"), self.pixels("picker-none"))

    def test_english_taken_on_the_list_gives_the_english_picker(self):
        """A on English: the theme picker as a start with a language line and no theme line shows it."""
        r = self.golang("waitall\npress A\nsnap picker\nquit\n")
        self.assertIn(" language_picked lang=en\n", r.stdout)
        touch(self.settings_path, b"language=en\n")
        r = self.golang("waitall\nsnap direct\nquit\n")
        self.assertNotIn("language_list", r.stdout)
        self.assertEqual(self.pixels("picker"), self.pixels("direct"))

    def test_an_image_with_english_only_lists_none(self):
        """No catalogue on the image: no list, the theme picker at once."""
        r = self.go("waitall\nquit\n", env={"PP_LANG_DIR": os.path.join(self.tmp, "none")})
        self.assertIn(" language_list shown=0\n", r.stdout)
        self.assertIn(" theme_picker shown=1 ", r.stdout)

    @linux(LINUX_MMAP)
    def test_chinese_maps_the_glyph_file_once(self):
        """Chinese saved: its catalogue read before the first screen, the glyph file mapped once, when the first Chinese
        text is drawn; the home screen and Settings differ from English's. With no glyph file: the text in Chinese
        draws as '?', the file tried once."""
        touch(self.settings_path, b"theme=hangar-list\n")
        self.golang("waitall\nsnap en\npress START\nsnap en-settings\nquit\n")
        touch(self.settings_path, b"theme=hangar-list\nlanguage=zh\n")
        r = self.golang("waitall\nsnap zh\npress START\nsnap zh-settings\nquit\n")
        self.assertEqual(len(re.findall(r" language lang=zh read=1 bytes=\d+ entries=\d+ ms=\d+\n", r.stdout)), 1, r.stdout)
        self.assertEqual(len(re.findall(r" cjk_font map=1 bytes=\d+ glyphs=\d+ us=\d+\n", r.stdout)), 1, r.stdout)
        self.assertLess(r.stdout.index(" settings_loaded "), r.stdout.index(" cjk_font map=1 "))
        self.assertNotEqual(self.pixels("en"), self.pixels("zh"))
        self.assertNotEqual(self.pixels("en-settings"), self.pixels("zh-settings"))
        self.keep("zh", "language-07-home-zh")
        self.keep("zh-settings", "language-08-settings-zh")
        r = self.golang("waitall\nsnap none\npress START\nsnap none-settings\nquit\n",
                        env={"PP_CJK_FONT": os.path.join(self.tmp, "none.bin")})
        self.assertEqual(r.stdout.count(" cjk_font failed=unreadable\n"), 1, r.stdout)
        self.assertNotEqual(self.pixels("zh"), self.pixels("none"))

    def test_chinese_names_draw_in_english(self):
        """English with a game named in Chinese: the glyph file is mapped when the name is first drawn, and the name
        shows (not '?'); full-width ！ is drawn as itself with the file and as '!' without it."""
        touch(self.settings_path, b"theme=hangar-list\n")
        touch(os.path.join(self.games, "Roms", "gba", "测试！.gba"))
        r = self.golang("waitall\nsnap home\npress A\nsnap list\nquit\n")
        self.assertEqual(r.stdout.count(" cjk_font map=1 "), 1, r.stdout)
        self.assertLess(r.stdout.index(" settings_loaded "), r.stdout.index(" cjk_font map=1 "))
        r = self.golang("waitall\nsnap home-none\npress A\nsnap list-none\nquit\n",
                        env={"PP_CJK_FONT": os.path.join(self.tmp, "none.bin")})
        self.assertIn(" cjk_font failed=unreadable\n", r.stdout)
        self.assertEqual(self.pixels("home"), self.pixels("home-none"))
        self.assertNotEqual(self.pixels("list"), self.pixels("list-none"))
        self.keep("list", "language-09-chinese-name-en")

    def test_glyph_file_has_every_character_of_the_catalogue(self):
        """out/fonts/cjk-sc.bin is the pinned build (fonts/cjk-sc.json) and has a glyph for every wide character of
        lang/zh.po; its built-in copy (src/core/cjk_builtin.h) is checked by scripts/build_cjk.py."""
        import build_cjk
        import lang_mo
        with open(CJK_FONT, "rb") as fh:
            data = fh.read()
        with open(build_cjk.PINS) as fh:
            self.assertEqual(hashlib.sha256(data).hexdigest(), json.load(fh)["output"])
        have = build_cjk.records(data)
        want = {ord(c) for e in lang_mo.parse(os.path.join(ROOT, "lang", "zh.po")) for t in e["msgstr"] for c in t
                if build_cjk.wide(ord(c))}
        self.assertEqual(sorted(want - set(have)), [])

    def test_settings_row_changes_the_language_at_once(self):
        """Settings > General's Language row (above Diagnostic logs): Right gives Español and the page in Spanish at once,
        Right again Português, Left twice English; the choice is saved."""
        touch(self.settings_path, b"theme=hangar-list\n")
        general = rows_with(V4_SETTINGS)[1:]
        down = to_setting(rows_with(V4_SETTINGS), "language")
        r = self.golang("waitall\npress START\n" + down + "snap en\npress RIGHT\nsnap es\npress RIGHT\nsnap pt\npress LEFT\n"
                        "press LEFT\nsnap en2\npress RIGHT\nsleep 1700\nquit\n")
        self.assertIn(" language lang=es read=1 ", r.stdout)
        self.assertIn(" language lang=pt read=1 ", r.stdout)
        self.assertIn(" language lang=en\n", r.stdout)
        self.assertIn(" language lang=es read=0\n", r.stdout)  # kept from the first time
        self.assertNotEqual(self.pixels("en"), self.pixels("es"))
        self.assertNotEqual(self.pixels("es"), self.pixels("pt"))
        self.assertEqual(self.pixels("en"), self.pixels("en2"))
        self.keep("es", "language-05-settings-es")
        self.keep("pt", "language-06-settings-pt")
        self.assertIn("language=es\n", self.saved())


class TestTheme(Base):
    """Settings > Theme, and the Art Book Next carousel from its theme folder."""

    def setUp(self):
        super().setUp()
        self.assertTrue(os.path.isfile(os.path.join(THEME_DIR, "720x540.pack")), "run python3 -I scripts/build_theme.py")
        for folder in ("GBA", "NES", "SNES"):
            touch(os.path.join(self.games, "Roms", folder_of(folder), f"Test {folder}.{SYSTEMS[folder]}"))
        touch(os.path.join(self.games, "Roms", "gba", "Second.gba"))
        self.env = {"PP_THEMES_DIR": THEMES_DIR}

    def go(self, script, env=None, timeout=30, stall=None):
        e = dict(self.env)
        e.update(env or {})
        r = self.menu.go(script, env=e, timeout=timeout, stall=stall)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotIn("runtime error", r.stderr)
        self.assertNotIn("ERROR: AddressSanitizer", r.stderr)
        return r

    def launched(self, r):
        m = re.search(r" game_launch system=(\S+) ", r.stdout)
        self.assertTrue(m, r.stdout)
        return m.group(1)

    def bad_theme(self, change, name="art-book-next"):
        """A themes folder with a copy of the theme's folder, its 720x540.pack's bytes changed by change(data) (None:
        the pack removed)."""
        d = os.path.join(self.tmp, "themes")
        shutil.copytree(os.path.join(THEMES_DIR, name), os.path.join(d, name))
        path = os.path.join(d, name, "720x540.pack")
        if change is None:
            os.remove(path)
            return d
        with open(path, "rb") as fh:
            data = fh.read()
        with open(path, "wb") as fh:
            fh.write(change(data))
        return d

    @staticmethod
    def values_at(data):
        """The values item's offset and length in a pack (src/features/themepack.h: 16-byte header, 64-byte entries of a
        56-byte name, offset and length)."""
        n = struct.unpack_from("<I", data, 8)[0]
        for i in range(n):
            e = 16 + 64 * i
            if data[e:e + 56].rstrip(b"\0") == b"values":
                return struct.unpack_from("<II", data, e + 56)
        raise AssertionError("no values item")

    @classmethod
    def with_value(cls, data, index, value):
        """The pack with the values item's index-th value (src/features/themev2.h enum thm_v) set, its checksum (FNV-1a
        of the bytes after it) made again: damage only the range check can find."""
        off, length = cls.values_at(data)
        b = bytearray(data)
        struct.pack_into("<i", b, off + 20 + 4 * index, value)
        h = 2166136261
        for c in b[off + 20:off + length]:
            h = ((h ^ c) * 16777619) & 0xFFFFFFFF
        struct.pack_into("<I", b, off + 16, h)
        return bytes(b)

    def test_first_frame_and_its_log_are_the_same_with_art_book(self):
        import hashlib
        settings_file(self.games, "theme=art-book-next\n")
        r = self.go("waitall\nwaittheme\nquit\n", env={"pp_testlog": "1"})
        with open(os.path.join(self.frames, "first.fb"), "rb") as fh:
            self.assertEqual(hashlib.sha256(fh.read()).hexdigest(), FIRST_FRAME_SHA256)
        lines = r.stdout.splitlines()
        events = [ln.split()[1] for ln in lines if len(ln.split()) > 1]
        at = events.index("first_frame")
        self.assertEqual(events[:at], ["note", "frontend_start"])
        # The pack and its values are read after the settings, never before the first frame.
        self.assertGreater(events.index("theme_pack"), events.index("settings_loaded"))
        self.assertIn("theme=art-book-next", r.stdout)
        self.assertRegex(r.stdout, r" theme_pack ok=1 open_read_us=\d+")
        self.assertRegex(r.stdout, r" artbook_file kind=values name=values ok=1 read_decode_us=\d+")
        self.assertRegex(r.stdout, r" artbook_screen after_ms=\d+")
        self.assertRegex(r.stdout, r" artbook_load after_ms=\d+ load_ms=[\d.]+ items=\d+ bytes=\d+ held=\d+ entries=4 missing=0")
        # The pictures and fonts from one pack for the screen's size (src/features/themepack.h): its open and index read once.
        self.assertRegex(r.stdout, r" artbook_pack name=720x540\.pack ok=1 items=\d+ bytes=\d+ open_read_us=\d+")
        self.assertEqual(len(re.findall(r" artbook_pack ", r.stdout)), 1)
        self.assertNotIn("artbook_file kind=art", r.stdout)

    def test_hangar_runs_nothing_of_the_theme(self):
        for text in ("", "theme=hangar-grid\n"):
            settings_file(self.games, text)
            r = self.go("waitall\nwaittheme\nsnap s\npress A\nwait\npress A\nwaitlog menu_back\nquit\n", env={"pp_testlog": "1"})
            for word in ("theme_pack", "artbook_"):
                self.assertNotIn(word, r.stdout, text)
            self.assertEqual(self.launched(r), "GBA")

    @linux(LINUX_STACK)
    def test_keys_open_and_launch(self):
        settings_file(self.games, "theme=art-book-next\n")
        # Right: the next system; Left from the first goes round to Settings; Up/Down do nothing.
        r = self.go("waitall\nwaittheme\npress DOWN\npress UP\npress RIGHT\nwaittheme\npress A\nwait\npress A\nwaitlog menu_back\nquit\n")
        self.assertEqual(self.launched(r), "NES")
        r = self.go("waitall\nwaittheme\npress R1\npress R1\npress L1\nwaittheme\npress A\nwait\npress A\nwaitlog menu_back\nquit\n")
        self.assertEqual(self.launched(r), "NES")
        r = self.go("waitall\nwaittheme\npress LEFT\nwaittheme\npress A\nsnap set\npress B\nwaittheme\nsnap back\n"
                    "press RIGHT\nwaittheme\npress A\nwait\npress A\nwaitlog menu_back\nquit\n")
        self.assertEqual(self.launched(r), "GBA")  # Settings, then round to the first
        # B from a game list: the carousel again, on the same system.
        r = self.go("waitall\nwaittheme\npress RIGHT\npress RIGHT\nwaittheme\nsnap before\npress A\nwait\npress B\nwaittheme\n"
                    "snap after\nquit\n")
        self.assertEqual(self.pixels("before"), self.pixels("after"))

    def test_moves_are_logged_on_a_test_boot(self):
        settings_file(self.games, "theme=art-book-next\n")
        r = self.go("waitall\nwaittheme\npress RIGHT\nwaittheme\npress LEFT\npress LEFT\nwaittheme\nquit\n", env={"pp_testlog": "1"})
        runs = re.findall(r" artbook_anim moves=(\d+) frames=(\d+) fps=([\d.]+)", r.stdout)
        self.assertTrue(runs, r.stdout)
        self.assertEqual(sum(int(m) for m, _, _ in runs), 3)
        self.assertTrue(all(int(f) >= 2 for _, f, _ in runs), runs)
        # Without the word: none of these lines.
        r = self.go("waitall\nwaittheme\npress RIGHT\nwaittheme\nquit\n")
        for word in ("artbook_anim", "artbook_screen", "theme_pack"):
            self.assertNotIn(word, r.stdout)

    VSYNC = {"PP_FAKE_VSYNC_US": "16667"}  # the host's stand-in blank (src/core/vsync.c), 60 Hz

    def test_moving_frames_follow_the_vertical_blank(self):
        """Each copy after the first key waits for the panel's blank; a moving frame is drawn at once after the last
        copy and copied at the next blank, so one frame each refresh. The card is opened at the first key's copy, never
        before; the pixels are those without a blank."""
        settings_file(self.games, "theme=art-book-next\n")
        script = "waitall\nwaittheme\npress RIGHT\nwaittheme\npress LEFT\npress LEFT\nwaittheme\nsnap rest\nquit\n"
        r = self.go(script, env=dict(self.VSYNC, pp_testlog="1"))
        out = r.stdout
        self.assertIn(" vsync_open card=fake crtc_index=0 ", out)
        self.assertLess(out.index(" first_key "), out.index(" vsync_open "))
        self.assertEqual(out.count(" vsync_open "), 1)
        runs = [(int(n), float(w)) for n, w in re.findall(r" artbook_anim moves=\d+ frames=(\d+) fps=[\d.]+ wall_ms=([\d.]+)", out)]
        self.assertTrue(runs, out)
        # One frame each refresh at most (16.667 ms pacing gave 62-66 fps on cards): n frames span n - 1 refreshes.
        self.assertTrue(all(w >= (n - 1) * 16.667 - 1 for n, w in runs), runs)
        lines = re.findall(r" vsync_present copies=(\d+) late=(\d+) repeats=(\d+) nowait=(\d+) wait_avg_ms=[\d.]+ "
                           r"wait_max_ms=[\d.]+ start_max_ms=([\d.]+) copy_avg_ms=[\d.]+ copy_max_ms=[\d.]+ "
                           r"end_max_ms=[\d.]+ rows_avg=\d+ rows_max=(\d+) refresh_ms=([\d.]+)", out)
        self.assertTrue(lines, out)
        self.assertGreaterEqual(sum(int(c) for c, *_ in lines), 6)
        self.assertTrue(all(abs(float(ref) - 16.67) < 0.05 for *_, ref in lines), lines)
        self.assertIn(str(540), [rows for *_, rows, _ in lines])  # whole frames while moving
        # Without the test word: no line of it; the pixels as without a blank.
        r = self.go(script, env=self.VSYNC)
        self.assertNotIn("vsync_", r.stdout)
        with_blank = self.pixels("rest")
        self.go(script)
        self.assertEqual(self.pixels("rest"), with_blank)

    def test_the_list_waits_for_the_blank_and_copies_only_changed_rows(self):
        """Hangar too: a key's frame waits for the blank, copies the changed rows only, in the panel's scan order
        (memory row 0 first: the frame's bottom on the V4's upside-down panel); the same pixels as without."""
        settings_file(self.games, "theme=hangar-list\n")
        # waitbattery: the title bar's percentage is in before the snap, so both runs draw the same status.
        script = "waitall\nwaitbattery\npress DOWN\npress A\nwait\npress DOWN\nsnap list\nquit\n"
        r = self.go(script, env=dict(self.VSYNC, pp_testlog="1"))
        rows = [int(n) for n in re.findall(r" vsync_present copies=[1-9]\d* .* rows_max=(\d+) ", r.stdout)]
        self.assertTrue(rows, r.stdout)
        self.assertTrue(all(0 < n <= 540 for n in rows), rows)
        self.go(script, env=self.VSYNC)
        with_blank = self.pixels("list")
        self.go(script)
        self.assertEqual(self.pixels("list"), with_blank)

    def home_screen(self, settings, env=None):
        """The home screen at rest with these settings."""
        settings_file(self.games, settings)
        self.go("waitall\nwaitbattery\nwaittheme\nsnap home\nquit\n", env=env)
        with open(os.path.join(self.frames, "home.fb"), "rb") as fh:
            return fh.read()

    def test_a_themes_hint_line_leaves_recent_out_where_it_does_not_fit(self):
        """At 720x720 Large, Art Book Next has no room for "Recientes" beside "Select Buscar" in Spanish: the line is the
        one with Recent games off. In Normal, and in English, it has."""
        def recent_shown(settings):
            env = {"PP_FAKE_SIZE": "720x720", "PP_LANG_DIR": LANG_DIR}
            return self.home_screen(settings, env) != self.home_screen(settings + "game_switcher=off\n", env)
        line = "theme=art-book-next\nsearch_button=select\n"
        self.assertFalse(recent_shown(line + "language=es\ntext_size=large\n"))
        self.assertTrue(recent_shown(line + "language=es\n"))
        self.assertTrue(recent_shown(line + "text_size=large\n"))

    def test_the_chinese_hint_line_is_in_the_themes_font(self):
        """Art Book Next's hint line in Chinese, with the search on X, on Select and Off: not the menu's own font, which a
        pack without the Chinese glyphs gives."""
        size = 20  # home.help.font_size at 720x540
        name = b"font/cjk-%d\0" % size
        no_font = self.bad_theme(lambda b: b.replace(name, name.replace(b"cjk", b"cjx"), 1))
        for button in ("x", "select", "off"):
            settings = f"theme=art-book-next\nlanguage=zh\nsearch_button={button}\n"
            shown = [self.home_screen(settings, {"PP_THEMES_DIR": d, "PP_LANG_DIR": LANG_DIR, "PP_CJK_FONT": CJK_FONT})
                     for d in (THEMES_DIR, no_font)]
            self.assertNotEqual(*shown, button)

    @linux(LINUX_STACK)
    def test_a_bad_theme_file_gives_the_list(self):
        settings_file(self.games, "theme=art-book-next\n")
        r = self.go("waitall\nwaitbattery\nwaittheme\nsnap list\npress DOWN\npress A\nwait\npress A\nwaitlog menu_back\nquit\n",
                    env={"PP_THEMES_DIR": os.path.join(self.tmp, "none")})
        self.assertEqual(self.launched(r), "NES")  # the list's keys
        hangar = self.pixels("list")
        settings_file(self.games, "theme=hangar-list\n")
        self.go("waitall\nwaitbattery\nsnap list\nquit\n")
        self.assertEqual(self.pixels("list"), hangar)
        self.go("waitall\nwaitbattery\nsnap list\nquit\n", env={"pp_testlog": "1"})
        hangar = self.pixels("list")  # with the test mark, as the cases below
        settings_file(self.games, "theme=art-book-next\n")
        # The values (src/features/themev2.h): out of range, changed under their checksum, of another format or not in
        # the pack: the theme refused, Hangar - List's screen.
        def values_edit(f):
            def change(b):
                off, length = self.values_at(b)
                return b[:off] + f(b[off:off + length]) + b[off + length:]
            return change
        cases = {
            "out of range": lambda b: self.with_value(b, 19, 99),  # THM_VIEW_HOME: no such view
            "checksum": values_edit(lambda v: v[:24] + bytes([v[24] ^ 1]) + v[25:]),
            "another format": values_edit(lambda v: b"PPTHM1" + v[6:]),
            "no values": lambda b: b.replace(b"values\0", b"valuez\0", 1),
        }
        for name, change in cases.items():
            d = self.bad_theme(change)
            r = self.go("waitall\nwaitbattery\nwaittheme\nsnap list\nquit\n", env={"PP_THEMES_DIR": d, "pp_testlog": "1"})
            self.assertRegex(r.stdout, r' theme_pack ok=0 why="values: [^"]+"', name)
            self.assertRegex(r.stdout, r" artbook_pack name=720x540\.pack ok=1 ", name)
            self.assertNotIn("artbook_screen", r.stdout, name)
            self.assertEqual(self.pixels("list"), hangar, name)  # Hangar - List's screen
            shutil.rmtree(d)
        # The pack (src/features/themepack.h): missing, or damaged in its header or index, refuses the theme the same way.
        packs = {
            "no pack": None,
            "not a pack": lambda b: b"X" + b[1:],
            "another version": lambda b: b[:6] + b"1" + b[7:],
            "cut short": lambda b: b[:len(b) // 2],
            "longer": lambda b: b + b"\0",
            "an item out of place": lambda b: b[:16 + 56] + bytes([b[16 + 56] ^ 1]) + b[16 + 57:],
            "a bad name": lambda b: b[:16] + b" " + b[17:],
        }
        for name, change in packs.items():
            d = self.bad_theme(change)
            r = self.go("waitall\nwaitbattery\nwaittheme\nsnap list\nquit\n", env={"PP_THEMES_DIR": d, "pp_testlog": "1"})
            self.assertRegex(r.stdout, r' theme_pack ok=0 why="pack 720x540\.pack: [^"]+"', name)
            self.assertRegex(r.stdout, r" artbook_pack name=720x540\.pack ok=0 ", name)
            self.assertNotIn("artbook_screen", r.stdout, name)
            self.assertEqual(self.pixels("list"), hangar, name)
            shutil.rmtree(d)

    @linux(LINUX_STACK)
    def test_a_fast_move_leaves_no_gap_at_an_edge(self):
        """Eight systems and Settings fill the screen at rest, so the row goes round its ends in every frame of a move
        too, however far the pile of steps has it from rest."""
        def strip(name, x, w, y):
            px = self.pixels(name)
            return [px[i:i + 3] for r in range(y - 20, y + 20, 5) for i in range((r * 720 + x) * 4, (r * 720 + x + w) * 4, 12)]

        # A step's width of the row at each edge: always some of an entry. Pixel's left one is the selected entry's.
        for theme, step, y, edges in (("art-book-next", 173, 200, "LR"), ("cart", 210, 328, "LR"), ("pixel", 199, 404, "R")):
            shutil.rmtree(os.path.join(self.games, "Roms"))
            touch(os.path.join(self.games, "Roms", "gba", "Test.gba"))
            settings_file(self.games, f"theme={theme}\n")
            # One system and Settings, each once: nothing left of the first, nothing right of the second.
            self.go("waitall\nwaittheme\nsnap first\npress RIGHT\nwaittheme\nsnap last\nquit\n")
            bare = {"L": strip("first", 0, step, y), "R": strip("last", 720 - step, step, y)}
            for folder in ("GBC", "NES", "SNES", "N64", "MD", "PS", "PCE"):
                touch(os.path.join(self.games, "Roms", folder_of(folder), f"Test.{SYSTEMS[folder]}"))
            for key in ("RIGHT", "LEFT"):
                self.go("waitall\nwaittheme\n" + "".join(f"press {key}\nsnap m{i}\n" for i in range(12)) + "quit\n",
                        env={"PP_ABN_FREEZE": "0.1"})
                for i in range(12):
                    for e in edges:
                        now = strip(f"m{i}", 0 if e == "L" else 720 - step, step, y)
                        differ = sum(a != b for a, b in zip(now, bare[e]))
                        self.assertGreater(differ, len(now) // 10, f"{theme}: {key} {i + 1} times, edge {e}")

    @linux(LINUX_STACK)
    def test_pixel_draws_from_its_folder(self):
        """Pixel (the row view): its pack and values after the settings, never before the first frame; one pack for the
        screen's size with the background, every entry's icons and the fonts in it; nothing missing."""
        import hashlib
        settings_file(self.games, "theme=pixel\n")
        r = self.go("waitall\nwaittheme\nsnap home\nquit\n", env={"pp_testlog": "1"})
        with open(os.path.join(self.frames, "first.fb"), "rb") as fh:
            self.assertEqual(hashlib.sha256(fh.read()).hexdigest(), FIRST_FRAME_SHA256)
        events = [ln.split()[1] for ln in r.stdout.splitlines() if len(ln.split()) > 1]
        self.assertGreater(events.index("theme_pack"), events.index("settings_loaded"))
        self.assertIn("theme=pixel", r.stdout)
        self.assertRegex(r.stdout, r" theme_pack ok=1 open_read_us=\d+")
        self.assertRegex(r.stdout, r" artbook_pack name=720x540\.pack ok=1 items=\d+ bytes=\d+ open_read_us=\d+")
        self.assertRegex(r.stdout, r" artbook_item kind=picture name=home/bg ok=1 bytes=\d+ ")
        self.assertRegex(r.stdout, r" artbook_load after_ms=\d+ load_ms=[\d.]+ items=\d+ bytes=\d+ held=\d+ entries=4 missing=0")
        self.keep("home", "theme-pixel-01-home")
        # Its own screen: not Art Book Next's, not the list's.
        pixel = self.pixels("home")
        settings_file(self.games, "theme=art-book-next\n")
        self.go("waitall\nwaittheme\nsnap home\nquit\n", env={"pp_testlog": "1"})
        self.assertNotEqual(self.pixels("home"), pixel)

    def test_pixel_keys_open_and_launch(self):
        settings_file(self.games, "theme=pixel\n")
        r = self.go("waitall\nwaittheme\npress DOWN\npress UP\npress RIGHT\nwaittheme\npress A\nwait\npress A\nwaitlog menu_back\nquit\n")
        self.assertEqual(self.launched(r), "NES")
        r = self.go("waitall\nwaittheme\npress L1\npress L1\nwaittheme\npress A\nwait\npress A\nwaitlog menu_back\nquit\n")
        self.assertEqual(self.launched(r), "SNES")  # Left from the first: Settings, then the last system

    @linux(LINUX_STACK)
    def test_switching_carousel_themes_in_settings(self):
        """Pixel, then Settings > Theme one Left to Art Book Next: Pixel's folder let go and Art Book Next's read, its
        screen as a start with it saved draws it; Right again: Pixel's, as before."""
        settings_file(self.games, "theme=art-book-next\n")
        self.go("waitall\nwaittheme\nsnap abn\nquit\n", env={"pp_testlog": "1"})  # the test mark, as below
        abn = self.pixels("abn")
        settings_file(self.games, "theme=pixel\n")
        self.go("waitall\nwaittheme\nsnap pixel\nquit\n", env={"pp_testlog": "1"})
        pixel = self.pixels("pixel")
        r = self.go("waitall\nwaittheme\npress START\npress R1\npress LEFT\npress B\nwaittheme\nsnap abn\n"
                    "press START\npress R1\npress RIGHT\npress B\nwaittheme\nsnap pixel\nquit\n", env={"pp_testlog": "1"})
        self.assertEqual(re.findall(r" artbook_pack name=720x540\.pack ok=(\d)", r.stdout), ["1", "1", "1"])
        self.assertEqual(self.pixels("abn"), abn)
        self.assertEqual(self.pixels("pixel"), pixel)
        with open(os.path.join(self.games, "PaperPlane", "settings.txt")) as fh:
            self.assertIn("\ntheme=pixel\n", fh.read())

    def test_a_bad_pixel_theme_gives_the_list(self):
        """Pixel's values or pack refused (here a face its name's role uses missing, a move longer than any, and its
        pack gone): Hangar - List's screen, in Hangar's colours."""
        self.go("waitall\nwaitbattery\nsnap list\nquit\n", env={"pp_testlog": "1"})
        hangar = self.pixels("list")
        settings_file(self.games, "theme=pixel\n")
        name_face = 39 + 1  # THM_FONT_FACE + TR_HOME_NAME (src/features/themev2.h enum thm_v, enum thm_trole)
        cases = {"no such face": lambda b: self.with_value(b, name_face, 8),
                 "a move too long": lambda b: self.with_value(b, 34, 99999)}  # THM_MOVE_MS
        for name, change in cases.items():
            d = self.bad_theme(change, "pixel")
            r = self.go("waitall\nwaitbattery\nwaittheme\nsnap list\nquit\n", env={"PP_THEMES_DIR": d, "pp_testlog": "1"})
            self.assertRegex(r.stdout, r' theme_pack ok=0 why="values: [^"]+"', name)
            self.assertEqual(self.pixels("list"), hangar, name)
            shutil.rmtree(d)
        d = self.bad_theme(None, "pixel")
        r = self.go("waitall\nwaitbattery\nwaittheme\nsnap list\nquit\n", env={"PP_THEMES_DIR": d, "pp_testlog": "1"})
        self.assertRegex(r.stdout, r' theme_pack ok=0 why="pack 720x540\.pack: [^"]+"')
        self.assertEqual(self.pixels("list"), hangar)

    def pack_variant(self, tag, change, name="pixel"):
        """A themes folder of its own (tag) with a copy of the theme's folder, its 720x540.pack changed by change(data)."""
        d = os.path.join(self.tmp, "themes-" + tag)
        shutil.copytree(os.path.join(THEMES_DIR, name), os.path.join(d, name))
        path = os.path.join(d, name, "720x540.pack")
        with open(path, "rb") as fh:
            data = fh.read()
        with open(path, "wb") as fh:
            fh.write(change(data))
        return d

    @staticmethod
    def colours(panel, y0, y1):
        """The colours (B, G, R) in these panel rows."""
        return {bytes(panel[i:i + 3]) for i in range(y0 * 720 * 4, y1 * 720 * 4, 4)}

    SETTINGS_EMPTY = (375, 440)  # Settings > Appearance's rows end above this band, its hint line below it (720x540)

    def test_pixel_background_on_the_other_screens(self):
        """Pixel's background tile and title font (its chrome's items) read after its home screen's pictures, never
        before the first frame; the tile under Settings. Background other than Theme: no tile, and none read, the
        palette's colour instead; the theme's chrome (no bars, its rows) stays."""
        settings_file(self.games, "theme=pixel\n")
        script = "waitall\nwaittheme\npress START\npress R1\nwaittheme\nsnap appearance\nquit\n"
        r = self.go(script, env={"pp_testlog": "1"})
        out = r.stdout
        self.assertRegex(out, r" artbook_item kind=picture name=bg ok=1 bytes=\d+ ")
        self.assertRegex(out, r" artbook_item kind=font name=title-37 ok=1 ")
        self.assertLess(out.index(" artbook_visible "), out.index(" name=bg "))
        self.assertGreater(len(self.colours(self.pixels("appearance"), *self.SETTINGS_EMPTY)), 1)  # the speckles
        self.keep("appearance", "theme-pixel-02-settings")
        settings_file(self.games, "theme=pixel\nbackground=charcoal\n")
        r = self.go(script, env={"pp_testlog": "1"})
        self.assertNotIn(" name=bg ", r.stdout)
        plain = self.pixels("appearance")
        self.assertEqual(self.colours(plain, *self.SETTINGS_EMPTY), {bytes((0x19, 0x14, 0x10))})  # Charcoal's background
        self.assertEqual(self.colours(plain, 0, 10), {bytes((0x19, 0x14, 0x10))})  # no title bar: Pixel's chrome
        # Hangar with Charcoal: its filled title bar.
        settings_file(self.games, "theme=hangar-list\nbackground=charcoal\n")
        self.go(script, env={"pp_testlog": "1"})
        self.assertEqual(self.colours(self.pixels("appearance"), 0, 10), {bytes((0x2C, 0x23, 0x1C))})

    def test_pixel_title_font_and_its_fallback(self):
        """Pixel's titles in its title font (font.title_bar); a title with a character the font lacks (Chinese), and a
        pack without the font, in the menu's own title font, as a theme with no title font draws them."""
        title_face = 39  # THM_FONT_FACE + TR_TITLE_BAR (src/features/themev2.h enum thm_v, enum thm_trole)
        no_face = self.pack_variant("no-face", lambda b: self.with_value(b, title_face, 0))
        no_font = self.pack_variant("no-font", lambda b: b.replace(b"font/title-37\0", b"font/titlx-37\0", 1))

        def settings(themes, lang=""):
            settings_file(self.games, "theme=pixel\n" + (f"language={lang}\n" if lang else ""))
            self.go("waitall\nwaitbattery\nwaittheme\npress START\nwaittheme\nsnap s\nquit\n",
                    env={"PP_THEMES_DIR": themes, "PP_LANG_DIR": LANG_DIR, "PP_CJK_FONT": CJK_FONT})
            return self.pixels("s")
        own, menu_font = settings(THEMES_DIR), settings(no_face)
        title = slice(0, 46 * 720 * 4)  # the title bar above its line
        self.assertNotEqual(own[title], menu_font[title])
        self.assertEqual(own[46 * 720 * 4:], menu_font[46 * 720 * 4:])  # the title alone differs
        self.assertEqual(settings(no_font), menu_font)
        self.assertEqual(settings(THEMES_DIR, "zh"), settings(no_face, "zh"))

    def test_a_theme_chosen_in_settings_says_the_artwork_it_works_best_with(self):
        """Settings > Theme: a theme that declares the scraped artwork it works best with (theme.uses: Cart, labels and Arcade's screenshots) says
        so in a box over Settings once its values are read, each time it is chosen; A or B closes it, Left or Right
        closes it and goes on along the Theme row, other keys do nothing. Pixel declares none: no box."""
        settings_file(self.games, "theme=hangar-list\n")
        r = self.go("waitall\nwaitbattery\npress START\npress R1\nsnap row\npress LEFT\nwaittheme\nsnap message\n"
                    "press DOWN\npress START\nsnap still\npress A\nsnap closed\npress LEFT\nwaittheme\nsnap pixel\n"
                    "press RIGHT\nwaittheme\nsnap again\npress LEFT\nwaittheme\nsnap pixel2\npress RIGHT\nwaittheme\n"
                    "press B\nsnap closed-b\npress B\nsnap home\nquit\n")
        boxes = re.findall(r" theme_box_host (.*)", r.stdout)
        self.assertEqual(boxes, ["box=uses id=cart uses=labels, arcade screenshots", "box=none key=a", "box=uses id=cart uses=labels, arcade screenshots",
                                 "box=none key=left", "box=uses id=cart uses=labels, arcade screenshots", "box=none key=b"])
        self.assertEqual(self.pixels("still"), self.pixels("message"))  # Down and Start do nothing
        self.assertNotEqual(self.pixels("message"), self.pixels("closed"))
        self.assertEqual(self.pixels("again"), self.pixels("message"))
        self.assertEqual(self.pixels("pixel2"), self.pixels("pixel"))
        self.assertEqual(self.pixels("closed-b"), self.pixels("closed"))
        self.assertNotEqual(self.pixels("home"), self.pixels("closed"))  # B again leaves Settings
        self.keep("message", "theme-uses-01-cart")
        with open(os.path.join(self.games, "PaperPlane", "settings.txt")) as fh:
            self.assertIn("\ntheme=cart\n", fh.read())

    def test_theme_setting_changes_and_is_saved(self):
        settings_file(self.games, "theme=hangar-grid\n")
        r = self.go("waitall\npress START\npress R1\n" + "snap row\npress RIGHT\npress B\nwaittheme\nsnap art\n"
                    "quit\n", env={"pp_testlog": "1"})
        self.assertIn("theme=hangar-grid", r.stdout)  # the file's grid
        self.assertRegex(r.stdout, r" theme_pack ok=1")
        with open(os.path.join(self.games, "PaperPlane", "settings.txt")) as fh:
            text = fh.read()
        self.assertIn("\ntheme=art-book-next\n", text)

    def at(self, name, x, y):
        p = self.pixels(name)
        return tuple(p[(y * 720 + x) * 4:(y * 720 + x) * 4 + 3])

    def test_the_start_is_black_then_each_themes_own(self):
        """The first frame is black, no text, and so is the screen until the settings are in (at most 300 ms); then
        Hangar shows "Reading the card..." until the systems are known, Art Book Next its background with the clock
        and status bars, then its stripes."""
        settings_file(self.games, "theme=hangar-list\n")
        gate = os.path.join(self.tmp, "gate")
        self.go(f"snap early\nsleep 450\nsnap late\nrun touch {gate}\nwaitall\nsnap list\nquit\n",
                env={"PP_FAKE_MOUNT_GATE": gate})
        os.remove(gate)
        first = self.pixels("first")
        self.assertEqual(set(first[i] for i in range(len(first)) if i % 4 != 3), {0})  # all black
        self.assertEqual(self.pixels("early"), self.pixels("first"))   # no settings yet, under 300 ms
        self.assertEqual(self.at("late", 360, 20), (0x2C, 0x23, 0x1C))  # 300 ms without settings: Hangar's title bar
        self.assertNotEqual(self.pixels("late"), self.pixels("list"))  # "Reading the card...", then the list
        # Art Book Next, the systems slow to come: its background and bars, then the stripes; never Hangar's screens.
        settings_file(self.games, "theme=art-book-next\n")
        # "waiting" once the theme's early reads are in (its four fonts and default picture); the systems stay unknown
        # until the gate opens.
        r = self.go("waitcount 4 artbook_item kind=font\nwaitcount 1 artbook_item kind=art name=_default\nsnap waiting\n"
                    f"run touch {gate}\nwaitall\nwaittheme\nsnap art\nquit\n",
                    env={"PP_FAKE_SYSTEMS_GATE": gate, "pp_testlog": "1"})
        self.assertEqual(self.at("waiting", 360, 20), (0, 0, 0))        # no title bar
        self.assertEqual(self.at("waiting", 360, 270), (0, 0, 0))       # no stripes, no "Reading the card..."
        self.assertNotEqual(self.at("waiting", 40, 32), (0, 0, 0))      # the clock's bar
        self.assertNotEqual(self.at("art", 360, 270), (0, 0, 0))        # the stripes
        lines = r.stdout.splitlines()
        events = [ln.split()[1] for ln in lines if len(ln.split()) > 1]
        # The theme file and the fonts are read before the systems are known (the bars' text), the art after.
        fonts = [i for i, ln in enumerate(lines) if " artbook_item kind=font " in ln]
        self.assertLess(events.index("settings_loaded"), fonts[0] if fonts else -1, r.stdout)
        self.assertLess(fonts[0], events.index("systems_ready"), r.stdout)
        self.assertRegex(r.stdout, r" artbook_item kind=art name=GBA ok=1 bytes=\d+ read_us=\d+ decode_us=\d+")
        self.assertRegex(r.stdout, r" artbook_visible after_open_ms=\d+ entries_in=\d+ of=\d+ instant=1")
        self.assertRegex(r.stdout, r" art_hold end=art held_ms=\d+")
        self.assertNotIn("artbook_fadein", r.stdout)  # at boot the first screen's pictures come in at once

    def test_a_theme_chosen_in_settings_fades_in_and_runs_end_with_their_moves(self):
        """Chosen in Settings, the pictures fade in (instant=0), a run of their own; an artbook_anim line covers its own
        move only, never the idle time before the next (otherwise a line can say wall_ms 49602 for 35 frames, as seen
        on the R36S and the RG SP). test_a_fade_ends_on_a_whole_frame_however_late: the same with the menu stalled
        through the fade."""
        settings_file(self.games, "theme=hangar-list\n")
        # Left: Cart, its artwork message up once its values are read (waittheme), A closing it.
        r = self.go("waitall\npress START\npress R1\n" + "press LEFT\nwaittheme\npress A\npress B\nwaittheme\npress RIGHT\nwaittheme\n"
                    "sleep 1500\nlogfill 1\npress RIGHT\nwaittheme\nquit\n", env={"pp_testlog": "1"})
        self.assertRegex(r.stdout, r" artbook_visible after_open_ms=\d+ entries_in=\d+ of=\d+ instant=0")
        runs = [k for k in re.findall(r" artbook_(anim|fadein) moves=\d+ frames=\d+ ", r.stdout)]
        # The fade: a run of its own before the first key (waittheme waits for the screen and the fade's last frame,
        # one that draws every picture whole, however late it comes: a loaded machine), then one run each move. A machine
        # that stops within a move splits its run, and the rest, with no key of its own, is logged as a fade.
        self.assertEqual((runs[:1], runs.count("anim")), (["fadein"], 2), runs)
        # The first move's artbook_anim line comes before the logfill mark just ahead of the second key: a line held
        # until the next move would come after it.
        marks = [("fill" if " host fill " in l else l.split()[1]) for l in r.stdout.splitlines()
                 if " host fill " in l or " artbook_anim " in l]
        self.assertEqual(marks, ["artbook_anim", "fill", "artbook_anim"], r.stdout)
        self.assertNotIn("art_hold", r.stdout)  # Hangar at boot: the worker never held its lists

    def test_a_fade_ends_on_a_whole_frame_however_late(self):
        """A loaded machine (a full suite run): the menu got no time from its first screen until after the
        150 ms fade. The fade still ends on a frame of its own, every picture whole, so it has its run and line (the
        frames before the stop, if any, are its too)."""
        settings_file(self.games, "theme=hangar-list\n")
        # Left: Cart, its artwork message up once its values are read (waittheme), A closing it.
        r = self.go("waitall\npress START\npress R1\n" + "press LEFT\nwaittheme\npress A\npress B\nwaittheme\npress RIGHT\nwaittheme\n"
                    "quit\n", env={"pp_testlog": "1"}, stall=(" artbook_visible ", 400))
        self.assertRegex(r.stdout, r" artbook_visible after_open_ms=\d+ entries_in=\d+ of=\d+ instant=0")
        runs = re.findall(r" artbook_(anim|fadein) moves=\d+ frames=(\d+) ", r.stdout)
        # The fade's run(s) then the move's: under load either can be more than one run (as the test above allows), but
        # the fade never ends inside the move's.
        kinds = [k for k, _ in runs]
        self.assertEqual((kinds[:1], kinds.count("anim")), (["fadein"], 1), runs)

    @linux(LINUX_FS)
    def test_the_count_is_the_games_in_every_folder_not_the_folders(self):
        """"N games" counts the games the lists show, in the system's folder and every folder under it; folders,
        media folders, hidden names and other files are not counted. A system without folders is counted from its
        list (no line); one with folders by the worker (a line on a test boot), never on the keys' path."""
        roms = os.path.join(self.games, "Roms")
        for rel in ("gba/Hacks/A.gba", "gba/Hacks/B.zip", "gba/Hacks/notes.txt", "gba/Hacks/boxart/A.png",
                    "gba/Hacks/.hidden.gba", "gba/Hacks/Deeper/C.gba", "nes/Disks/readme.txt"):
            touch(os.path.join(roms, rel))
        os.makedirs(os.path.join(roms, "gba", "Empty"))
        settings_file(self.games, "theme=art-book-next\n")
        # The worker's counts can land after the screen is in: the snap waits for both, then for the screen again.
        r = self.go("waitall\nwaittheme\nwaitlog games_counted games=5\nwaitlog games_counted games=1\nwaittheme\n"
                    "snap counted\nquit\n", env={"pp_testlog": "1"})
        counted = {os.path.basename(p): (int(g), int(f)) for g, f, p in
                   re.findall(r" games_counted games=(\d+) folders=(\d+) ms=\d+ path=(\S+)", r.stdout)}
        self.assertEqual(counted, {"gba": (5, 3), "nes": (1, 1)}, r.stdout)  # 2 + A, B, C; Hacks, Deeper, Empty
        # The count is the frame's only change: GBA's count with its folders, as with the same games and none.
        shutil.rmtree(os.path.join(roms, "nes", "Disks"))
        shutil.rmtree(os.path.join(roms, "gba", "Empty"))
        hacks = os.path.join(roms, "gba", "Hacks")
        for name in ("A.gba", "B.zip", "Deeper/C.gba"):
            os.rename(os.path.join(hacks, name), os.path.join(roms, "gba", os.path.basename(name)))
        shutil.rmtree(hacks)
        r = self.go("waitall\nwaittheme\nsnap flat\nquit\n", env={"pp_testlog": "1"})
        self.assertNotIn("games_counted", r.stdout)
        self.assertEqual(self.pixels("flat"), self.pixels("counted"))
        # Hangar: nothing counted.
        os.makedirs(os.path.join(roms, "gba", "Empty"))
        settings_file(self.games, "theme=hangar-list\n")
        r = self.go("waitall\nwaittheme\nquit\n", env={"pp_testlog": "1"})
        self.assertNotIn("games_counted", r.stdout)


# The converter: make themec, or PP_THEMEC_BIN (the Linux run's static musl build, tests/run_tests_linux.sh).
THEMEC = os.environ.get("PP_THEMEC_BIN", os.path.join(ROOT, "out", "themec", "ppthemec"))
THEMEC_SOURCES = os.path.join(HERE, "themec", "sources")  # tests/test_themec.py's theme sources
# A stand-in ppthemec: records its arguments (one a line, a run after another), waits for the frame $FAKE_THEMEC_HOLD to
# be snapped (if set; at most 10 s), with $FAKE_THEMEC_HALF says 50 % on its progress descriptor (3) and waits for that
# frame the same way, then runs the real converter with them.
FAKE_THEMEC = r"""#!/bin/sh
printf '%s\n' "$@" >> "$PAPERPLANE_RUN/themec-args"
echo "--" >> "$PAPERPLANE_RUN/themec-args"
if [ -n "$FAKE_THEMEC_HOLD" ]; then
  i=0; while [ ! -e "$PP_FRAMES/$FAKE_THEMEC_HOLD.fb" ] && [ $i -lt 500 ]; do sleep 0.02; i=$((i+1)); done
fi
if [ -n "$FAKE_THEMEC_SIGNAL" ]; then
  for a in "$@"; do case $a in */"$FAKE_THEMEC_SIGNAL") kill -s SEGV $$ ;; esac; done
fi
if [ -n "$FAKE_THEMEC_HALF" ]; then
  echo 50 >&3
  i=0; while [ ! -e "$PP_FRAMES/$FAKE_THEMEC_HALF.fb" ] && [ $i -lt 500 ]; do sleep 0.02; i=$((i+1)); done
fi
exec "$FAKE_THEMEC_REAL" "$@"
"""
CHARCOAL = 0x101419  # Hangar - List's background (src/features/theme.c pp_palettes[0])


def share(panel, rgb):
    """The share of the panel's pixels in that colour."""
    want = bytes(bgr(rgb))
    n = len(panel) // 4
    return sum(1 for i in range(0, len(panel), 4) if panel[i:i + 3] == want) / n


@linux(LINUX_THEMEC)
class TestCommunityThemes(Base):
    """Community themes (src/features/themes_dir.h): a theme's source folder in GAMES/PaperPlane/themes/<id>/ is listed
    in Settings > Theme after the built-in themes; choosing it builds it with ppthemec for this screen's size into
    GAMES/PaperPlane/Cache/Themes/<id>/ while the screens keep the old theme and the Theme row's hint says
    "Preparing...", then it draws; a refused one says "Can't open theme" with the reason and draws Hangar - List's look; a changed source
    is built again once the menu is idle; a removed one gives Hangar - List."""

    def setUp(self):
        super().setUp()
        self.assertTrue(os.access(THEMEC, os.X_OK), "run make themec")
        for folder in ("GBA", "NES", "SNES"):
            touch(os.path.join(self.games, "Roms", folder_of(folder), f"Test {folder}.{SYSTEMS[folder]}"))
        self.themes = os.path.join(self.games, "PaperPlane", "themes")
        self.builds = os.path.join(self.games, "PaperPlane", "Cache", "Themes")
        self.fake = os.path.join(self.run_dir, "fake-themec")
        exec_cache.install(self.fake, FAKE_THEMEC)
        self.env = {"PP_THEMES_DIR": THEMES_DIR, "PP_THEMEC": self.fake, "FAKE_THEMEC_REAL": THEMEC, "pp_testlog": "1",
                    "PP_THEME_STRINGS": os.path.join(self.tmp, "no-strings.txt")}

    def add(self, source, id=None):
        shutil.copytree(os.path.join(THEMEC_SOURCES, source), os.path.join(self.themes, id or source))

    def go(self, script, env=None, timeout=60):
        e = dict(self.env)
        e.update(env or {})
        r = self.menu.go(script, env=e, timeout=timeout)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotIn("runtime error", r.stderr)
        self.assertNotIn("ERROR: AddressSanitizer", r.stderr)
        return r

    def saved(self):
        with open(os.path.join(self.games, "PaperPlane", "settings.txt")) as fh:
            return fh.read()

    def themec_runs(self):
        try:
            with open(os.path.join(self.run_dir, "themec-args")) as fh:
                return [run.strip("\n").split("\n") for run in fh.read().split("--\n") if run.strip()]
        except FileNotFoundError:
            return []

    # Settings > Appearance > Theme (rk3326: R1 from General's first row); Left from Hangar - List goes round to the last
    # community theme.
    THEME_ROW = "waitall\nwaitbattery\npress START\npress R1\n"

    def test_a_community_theme_is_listed_built_and_drawn(self):
        self.add("mint")
        settings_file(self.games, "theme=hangar-list\n")
        r = self.go(self.THEME_ROW + "snap row\npress LEFT\nwaitlog theme_hint_host hint=preparing\nsnap preparing\n"
                    "waitlog theme_build\nwaittheme\nsnap mint\npress B\nwaittheme\nsnap home\nquit\n",
                    env={"FAKE_THEMEC_HOLD": "preparing"})
        self.assertIn(" theme_hint_host hint=preparing id=mint", r.stdout)
        self.assertRegex(r.stdout, r" theme_build id=mint ms=\d+ ok=1 exit=0\n")
        # Built for this screen only, with the stamp and the copies; its temporary folder renamed into place.
        src = os.path.join(self.themes, "mint")
        self.assertEqual(self.themec_runs(), [["--size", "720x540", "--stamp", "--copy-texts", "--errors",
                                               os.path.join(src, "errors.txt"), "--progress-fd", "3", src,
                                               os.path.join(self.builds, ".mint.new")]])
        self.assertEqual(sorted(os.listdir(self.builds)), ["mint"])
        self.assertEqual(sorted(os.listdir(os.path.join(self.builds, "mint"))), ["720x540.pack", "stamp", "theme.txt"])
        self.assertFalse(os.path.exists(os.path.join(src, "errors.txt")))
        # The old theme's look while it is prepared; then the theme's roles (its background, 0f1f1a) on every screen.
        self.assertGreater(share(self.pixels("preparing"), CHARCOAL), 0.5)
        self.assertEqual(share(self.pixels("preparing"), 0x0F1F1A), 0)
        self.assertGreater(share(self.pixels("mint"), 0x0F1F1A), 0.5)
        self.assertGreater(share(self.pixels("home"), 0x0F1F1A), 0.5)
        self.keep("preparing", "theme-community-01-preparing")
        self.keep("mint", "theme-community-02-built")
        text = self.saved()
        self.assertIn("\ntheme=mint\n", text)
        self.assertIn("\ntheme_roles=background:0f1f1a,", text)
        # The next start: its build drawn at once, no build; after the idle time its stamp is found current.
        r = self.go("waitall\nwaittheme\nsnap again\nidle 5\nwaitlog theme_check\nquit\n", env={"PP_FAKE_IDLE": "1"})
        self.assertRegex(r.stdout, r" theme_check id=mint ms=\d+ current=1\n")
        self.assertNotIn("theme_build", r.stdout)
        self.assertEqual(len(self.themec_runs()), 1)
        self.assertEqual(self.pixels("again"), self.pixels("home"))
        events = [ln.split()[1] for ln in r.stdout.splitlines() if len(ln.split()) > 1]
        self.assertGreater(events.index("theme_check"), events.index("first_frame"))
        self.assertGreater(events.index("artbook_pack"), events.index("settings_loaded"))  # its pack, after the settings

    def at(self, name, x, y):
        p = self.pixels(name)
        return tuple(p[(y * 720 + x) * 4:(y * 720 + x) * 4 + 3])

    def test_preparing_theme_shows_its_progress_then_the_artwork_message(self):
        """While the converter builds a theme chosen in Settings, "Preparing theme" over Settings: its bar and percentage
        from the converter's progress lines (50 % here, said by the stand-in). Built, the box closes; the theme declares
        theme.uses = labels, so its artwork message follows once its values are read; A closes it."""
        self.add("mint")
        with open(os.path.join(self.themes, "mint", "theme.txt"), "a") as fh:
            fh.write("theme.uses = labels\n")
        settings_file(self.games, "theme=hangar-list\n")
        r = self.go(self.THEME_ROW + "press LEFT\nwaitlog theme_box_host box=preparing\nsnap preparing\n"
                    "waitlog theme_prep_host pct=50\nsnap half\nwaitlog theme_build\nwaittheme\nsnap message\npress A\n"
                    "snap built\nquit\n", env={"FAKE_THEMEC_HOLD": "preparing", "FAKE_THEMEC_HALF": "half"})
        self.keep("half", "theme-community-04-preparing-half")
        self.keep("message", "theme-community-05-uses")
        self.assertRegex(r.stdout, r" theme_build id=mint ms=\d+ ok=1 exit=0\n")
        self.assertEqual(re.findall(r" theme_box_host (.*)", r.stdout), ["box=preparing id=mint", "box=none key=none",
                                                                          "box=uses id=mint uses=labels", "box=none key=a"])
        self.assertEqual(re.findall(r" theme_prep_host pct=(\d+)", r.stdout)[:2], ["0", "50"])
        # The bar on the question dialog's middle row (the dialog at 100, 203, 520 x 150 at 720x540; the bar 488 x 16 px
        # from x 116, y 269): empty, then filled half way.
        bar_y = 277
        self.assertEqual(self.at("preparing", 121, bar_y), self.at("preparing", 599, bar_y))
        self.assertNotEqual(self.at("half", 121, bar_y), self.at("half", 599, bar_y))
        self.assertEqual(self.at("half", 121, bar_y), self.at("half", 116 + 240, bar_y))
        self.assertEqual(self.at("half", 599, bar_y), self.at("preparing", 599, bar_y))
        self.assertNotEqual(self.pixels("message"), self.pixels("built"))
        self.assertGreater(share(self.pixels("built"), 0x0F1F1A), 0.5)

    def test_b_hides_preparing_theme_and_the_build_goes_on(self):
        """B on "Preparing theme" hides it: the build goes on, the Theme row's hint still says "Preparing...", and the
        box does not come back; the theme then draws as usual."""
        self.add("mint")
        settings_file(self.games, "theme=hangar-list\n")
        r = self.go(self.THEME_ROW + "press LEFT\nwaitlog theme_box_host box=preparing\nsnap box\npress B\nsnap hidden\n"
                    "waitlog theme_build\nwaittheme\nsnap built\npress B\nwaittheme\nsnap home\nquit\n",
                    env={"FAKE_THEMEC_HOLD": "hidden"})
        self.assertEqual(re.findall(r" theme_box_host (.*)", r.stdout), ["box=preparing id=mint", "box=none key=b"])
        hints = re.findall(r" theme_hint_host hint=(\w+)", r.stdout)
        self.assertEqual((hints[-2:], hints.count("preparing")), (["preparing", "none"], 1))
        self.assertNotEqual(self.pixels("box"), self.pixels("hidden"))
        self.assertGreater(share(self.pixels("hidden"), CHARCOAL), 0.5)  # the old theme's look meanwhile
        self.assertGreater(share(self.pixels("built"), 0x0F1F1A), 0.5)
        self.assertGreater(share(self.pixels("home"), 0x0F1F1A), 0.5)
        self.keep("box", "theme-community-01b-preparing-box")

    def test_a_refused_theme_says_so_and_draws_hangar_list(self):
        self.add("format3", "newer")  # format 3: "needs a newer PaperPlane"
        settings_file(self.games, "theme=hangar-list\n")
        hangar = self.go(self.THEME_ROW + "snap row\npress B\nsnap home\nquit\n")
        row, home = self.pixels("row"), self.pixels("home")
        r = self.go(self.THEME_ROW + "press LEFT\nwaitlog theme_build\nwaitlog theme_hint_host hint=refused\nsnap refused\n"
                    "press B\nwaittheme\nsnap home\nquit\n")
        self.assertRegex(r.stdout, r" theme_build id=newer ms=\d+ ok=0 exit=1 why=format\n")
        self.assertNotEqual(self.pixels("refused"), row)  # the value and its hint
        self.assertGreater(share(self.pixels("refused"), CHARCOAL), 0.5)
        self.assertEqual(self.pixels("home"), home)  # Hangar - List's look while it is chosen
        self.keep("refused", "theme-community-03-refused")
        with open(os.path.join(self.themes, "newer", "errors.txt")) as fh:
            self.assertIn("newer", fh.read())
        self.assertFalse(os.path.exists(os.path.join(self.builds, "newer")))
        self.assertFalse(os.path.exists(os.path.join(self.builds, ".newer.new")))
        self.assertIn("\ntheme=newer\n", self.saved())
        self.assertNotIn("theme_roles", self.saved())
        # The next start: Hangar - List's look (no pack); no hint in Settings until the build is checked again, once the
        # menu is idle, and refused again.
        r = self.go("waitall\nwaittheme\nsnap home\npress START\npress R1\nwaitlog theme_hint_host hint=none\nidle 5\n"
                    "waitlog theme_build\nwaitlog theme_hint_host hint=refused\nquit\n", env={"PP_FAKE_IDLE": "1"})
        self.assertRegex(r.stdout, r' theme_pack ok=0 why="pack 720x540\.pack: [^"]+"')
        self.assertRegex(r.stdout, r" theme_build id=newer ms=\d+ ok=0 exit=1 why=format\n")
        self.assertLess(r.stdout.index(" theme_hint_host hint=none"), r.stdout.index(" theme_build "))
        self.assertEqual(self.pixels("home"), home)
        del hangar

    def test_a_refused_theme_says_why(self):
        """The hint gives the converter's reason (the first line of its errors.txt), or a damaged file when the converter
        ended on a signal; anything else is the plain hint."""
        themes = {"r1-format": "format = 3\n", "r2-contrast": "format = 2\ncolour.background = 404040\ncolour.text = 606060\n",
                  "r3-layout": "format = 2\nview.home = row@1\nhome.name.pos = 0.08 0.37\nhome.name.size = 0.01\n",
                  "r4-size": "format = 2\n" + "# padding\n" * 7000, "r6-damaged": "format = 2\n", "r7-other": "format = 1\n"}
        for tid, text in themes.items():
            os.makedirs(os.path.join(self.themes, tid))
            with open(os.path.join(self.themes, tid, "theme.txt"), "w") as fh:
                fh.write(text)
        os.makedirs(os.path.join(self.themes, "r5-read"))
        with open(os.path.join(self.themes, "r5-read", "real.txt"), "w") as fh:
            fh.write("format = 2\n")
        os.symlink("real.txt", os.path.join(self.themes, "r5-read", "theme.txt"))  # listed; the converter reads no link
        settings_file(self.games, "theme=hangar-list\n")
        order = ("r7-other", "r6-damaged", "r5-read", "r4-size", "r3-layout", "r2-contrast", "r1-format")  # Left from the last
        script = self.THEME_ROW + "".join(f"press LEFT\nwaitlog theme_hint_host hint=refused id={t}\nsnap {t}\n" for t in order)
        r = self.go(script + "quit\n", env={"FAKE_THEMEC_SIGNAL": "r6-damaged"})
        why = {"r1-format": "format", "r2-contrast": "contrast", "r3-layout": "layout", "r4-size": "size", "r5-read": "read",
               "r6-damaged": "damaged", "r7-other": "other"}
        for tid, word in why.items():
            exit_code = -11 if tid == "r6-damaged" else 1
            self.assertRegex(r.stdout, rf" theme_build id={tid} ms=\d+ ok=0 exit={exit_code} why={word}\n")
            hint = rf" theme_hint_host hint=refused id={tid}" + ("\n" if word == "other" else rf" why={word}\n")
            self.assertRegex(r.stdout, hint)
            if tid != "r6-damaged":
                with open(os.path.join(self.themes, tid, "errors.txt")) as fh:
                    self.assertEqual(fh.readline(), f"reason: {word}\n")
        frames = set()
        for t in order:  # a frame each: the theme's name and its hint
            with open(os.path.join(self.frames, t + ".fb"), "rb") as fh:
                frames.add(fh.read())
        self.assertEqual(len(frames), len(order))

    def test_a_changed_source_is_built_again_when_idle(self):
        self.add("mint")
        settings_file(self.games, "theme=hangar-list\n")
        self.go(self.THEME_ROW + "press LEFT\nwaitlog theme_build\nwaittheme\nquit\n")
        path = os.path.join(self.themes, "mint", "theme.txt")
        with open(path) as fh:
            text = fh.read()
        with open(path, "w") as fh:
            fh.write(text.replace("colour.background = 0f1f1a", "colour.background = 201030"))
        t = os.stat(path).st_mtime + 10
        os.utime(path, (t, t))
        # The old build until the menu has been idle; then the new one, without a key.
        r = self.go("waitall\nwaittheme\nsnap old\nidle 5\nwaitlog theme_build\nwaittheme\nsnap new\nquit\n",
                    env={"PP_FAKE_IDLE": "1"})
        self.assertRegex(r.stdout, r" theme_build id=mint ms=\d+ ok=1 exit=0\n")
        self.assertGreater(share(self.pixels("old"), 0x0F1F1A), 0.5)
        self.assertGreater(share(self.pixels("new"), 0x201030), 0.5)
        self.assertEqual(sorted(os.listdir(self.builds)), ["mint"])

    def test_a_build_from_another_converter_is_built_again_when_idle(self):
        """A menu update with another converter: the build's stamp names the converter that made it (its first line),
        so the theme is built again once the menu is idle, never refused; the old build draws until then."""
        self.add("mint")
        settings_file(self.games, "theme=hangar-list\n")
        self.go(self.THEME_ROW + "press LEFT\nwaitlog theme_build\nwaittheme\nquit\n")
        path = os.path.join(self.builds, "mint", "stamp")
        with open(path) as fh:
            lines = fh.read().split("\n", 1)
        self.assertRegex(lines[0], r"^ppthemec \d+\.\d+ \d+-\d+$")
        with open(path, "w") as fh:
            fh.write("ppthemec 1.1 0-0\n" + lines[1])
        r = self.go("waitall\nwaittheme\nsnap old\nidle 5\nwaitlog theme_build\nwaittheme\nquit\n", env={"PP_FAKE_IDLE": "1"})
        self.assertRegex(r.stdout, r" theme_build id=mint ms=\d+ ok=1 exit=0\n")
        self.assertNotIn("theme_check", r.stdout)
        self.assertGreater(share(self.pixels("old"), 0x0F1F1A), 0.5)
        with open(path) as fh:
            self.assertEqual(fh.read().split("\n", 1)[0], lines[0])
        self.assertEqual(len(self.themec_runs()), 2)

    def test_a_game_launch_ends_a_build_and_it_runs_again_when_idle(self):
        self.add("mint")
        settings_file(self.games, "theme=hangar-list\n")
        # B hides "Preparing theme", B again leaves Settings. The build is held until a game has ended: only the first one is.
        r = self.go(self.THEME_ROW + "press LEFT\nwaitlog theme_hint_host hint=preparing\npress B\npress B\npress A\nwait\npress A\n"
                    "waitlog menu_back\nidle 5\nwaitlog theme_build\nwaittheme\nsnap home\nquit\n",
                    env={"FAKE_THEMEC_HOLD": "back", "PP_FAKE_IDLE": "1"})
        out = r.stdout
        self.assertLess(out.index(" game_launch "), out.index(" theme_build "))
        self.assertGreater(out.index(" theme_build "), out.index(" menu_back "))
        self.assertEqual(len(re.findall(r" theme_build ", out)), 1)  # the job the launch ended logs nothing
        self.assertGreater(share(self.pixels("home"), 0x0F1F1A), 0.5)
        self.assertEqual(sorted(os.listdir(self.builds)), ["mint"])

    def test_a_removed_theme_gives_hangar_list(self):
        self.add("mint")
        settings_file(self.games, "theme=hangar-list\n")
        self.go("waitall\nwaitbattery\nsnap home\npress START\npress R1\nsnap row\nquit\n")
        home, row = self.pixels("home"), self.pixels("row")
        self.go(self.THEME_ROW + "press LEFT\nwaitlog theme_build\nwaittheme\nquit\n")
        shutil.rmtree(os.path.join(self.themes, "mint"))  # its build stays in the cache
        # Idle long enough for a chosen theme's check (5 s): none, the theme is gone.
        r = self.go("waitall\nwaitbattery\nsnap home\npress START\npress R1\nsnap row\nidle 5\nquit\n",
                    env={"PP_FAKE_IDLE": "1"})
        self.assertNotIn("theme_pack", r.stdout)
        self.assertNotIn("theme_check", r.stdout)
        self.assertEqual(self.pixels("home"), home)
        self.assertEqual(self.pixels("row"), row)  # Settings shows Hangar - List
        self.assertIn("\ntheme=mint\n", self.saved())  # kept until Settings changes it

    def test_names_order_and_skipped_folders(self):
        """Settings > Theme: built-in themes, then community themes by name; a folder whose name is not an id, or a
        built-in theme's, is not offered. Left from Hangar - List: the last by name; Right on: round to Hangar - List."""
        self.add("mint")  # Mint
        self.add("mint", "a-first")  # also "Mint": by id
        self.add("format3", "zz-nameless")  # no theme.name: its id
        self.add("mint", "Upper")
        self.add("mint", "pixel")
        for n, want in enumerate(["zz-nameless", "mint", "a-first", "cart", "pixel", "art-book-next"], 1):
            settings_file(self.games, "theme=hangar-list\n")
            self.go(self.THEME_ROW + "press LEFT\n" * n + "quit\n")
            self.assertIn(f"\ntheme={want}\n", self.saved(), n)
        settings_file(self.games, "theme=zz-nameless\n")
        self.go(self.THEME_ROW + "press RIGHT\nquit\n")
        self.assertIn("\ntheme=hangar-list\n", self.saved())

class TestButtonSounds(Base):
    """Button sounds (src/features/uisound.h) on the menu's model of the kernel's PCM (PP_UISOUND_FAKE_PCM=1: it keeps
    time, logs each operation as uisound_fake op=..., keeps $PAPERPLANE_RUN/uisound-pcm-open while open). The list is
    TestMedia's: Advance Wars, Golden Sun, Metroid, Zelda, with its media helper."""

    MARKER = "uisound-pcm-open"

    def setUp(self):
        super().setUp()
        self.gba = os.path.join(self.games, "Roms", "gba")
        for n in ("Advance Wars.gba", "Golden Sun.gba", "Metroid.gba", "Zelda.gba"):
            touch(os.path.join(self.gba, n))
        wrap = os.path.join(self.run_dir, "helper")
        with open(wrap, "w") as fh:
            fh.write(WRAP_HELPER.format(helper=os.path.abspath(HELPER)))
        os.chmod(wrap, 0o755)

    def go(self, script, env=None, timeout=30):
        e = {"PP_MEDIA_HELPER": os.path.join(self.run_dir, "helper"), "PP_UISOUND_FAKE_PCM": "1", "pp_testlog": "1"}
        e.update(env or {})
        return self.menu.go(script, env=e, timeout=timeout)

    events = TestMedia.events
    media = TestMedia.media
    settings = TestMedia.settings

    @staticmethod
    def fake(stdout, op=None):
        """The model's operations in order, as (op, rest of the line)."""
        out = []
        for ln in stdout.splitlines():
            m = re.search(r" uisound_fake op=(\S+)\s*(.*)$", ln)
            if m and (op is None or m.group(1) == op):
                out.append((m.group(1), m.group(2)))
        return out

    def sounds(self, stdout):
        return [re.search(r"name=(\S+)", rest).group(1) for _, rest in self.fake(stdout, "sound")]

    def test_samples_made_here_short_soft_and_ending_at_zero(self):
        """The samples are scripts/make_sounds.py's output, unedited; each is under 60 ms, at most -12 dBFS, starts
        and ends at zero (no step where a stream starts or stops)."""
        r = subprocess.run([sys.executable, "-I", os.path.join(ROOT, "scripts", "make_sounds.py"), "--check"],
                           capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        with open(os.path.join(ROOT, "src", "features", "uisound_data.h")) as fh:
            text = fh.read()
        arrays = dict((m.group(1), [int(v) for v in m.group(2).replace("\n", " ").replace("\t", " ").split(",") if v.strip()])
                      for m in re.finditer(r"pp_snd_(\w+)\[\d+\] = \{(.*?)\};", text, re.S))
        self.assertEqual(sorted(arrays), ["back", "bump", "confirm", "move"])
        for name, a in arrays.items():
            self.assertLess(len(a), 44100 * 60 // 1000, name)
            self.assertLessEqual(max(abs(v) for v in a), int(32767 * 10 ** (-12 / 20)), name)
            self.assertEqual(a[0], 0, name)
            self.assertEqual(a[-1], 0, name)

    def test_each_kind_once_a_hold_knocks_once_and_the_output_ends_at_zero(self):
        """A opens Golden Sun's system (confirm); DOWN held from the top ticks to the last game and knocks once there
        however long it is held; B goes back. What the model played starts and ends at zero."""
        dump = os.path.join(self.run_dir, "ui.raw")
        r = self.go("waitall\npress A\nwait\nsleep 200\ndown DOWN\nsleep 1500\nup DOWN\nsleep 200\npress B\nsleep 300\n"
                    "quit\n", env={"PP_UISOUND_FAKE_DUMP": dump})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(self.sounds(r.stdout), ["confirm", "move", "move", "move", "bump", "back"], r.stdout)
        self.assertEqual(len(self.fake(r.stdout, "open")), 1, r.stdout)  # kept open between sounds
        self.assertIn("uisound_close why=exit played=6 dropped=0 busy=0", r.stdout)
        import array
        with open(dump, "rb") as fh:
            left = array.array("h", fh.read())[0::2]
        self.assertGreater(len(left), 4000)
        self.assertEqual(left[0], 0)
        self.assertEqual(set(left[-100:]), {0})  # the stream stops in its zero tail
        self.assertFalse(os.path.exists(os.path.join(self.run_dir, self.MARKER)))

    def opens(self, stdout):
        """The engine's opens in order, as (why, cold, lead_ms)."""
        return [(m.group(1), int(m.group(2)), int(m.group(3)))
                for m in re.finditer(r" uisound_open pcm=\S+ why=(\S+) ms=\d+ buffer=\d+ period=\d+ cold=(\d) lead_ms=(\d+)",
                                     stdout)]

    def test_kept_open_from_the_menus_start_after_the_first_frame_and_the_sound_set_up(self):
        """With sounds on the device opens without a key, once the first frame is up and the worker's sound set-up is
        done (the boot's own steps first), and stays open over a rest far longer than the idle close."""
        r = self.go("waitall\nwaitlog uisound_open\nsleep 600\npress DOWN\nsleep 200\nquit\n",
                    env={"PP_UISOUND_IDLE_MS": "200"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertEqual(self.opens(out)[0][0], "front", out)
        opened = out.index(" uisound_open ")
        self.assertLess(out.index("host mark menu_first_draw"), opened)
        self.assertLess(out.index(" first_frame "), opened)
        self.assertLess(out.index(" hardware_setup "), opened)
        self.assertLess(out.index(" settings_loaded "), opened)
        self.assertEqual(len(self.fake(out, "open")), 1, out)
        self.assertNotIn("uisound_close why=idle", out)
        self.assertEqual(self.sounds(out), ["move"], out)
        self.assertEqual(self.fake(out, "sound")[0][1], "name=move at=0", out)  # long after the open: no lead

    def test_a_key_during_the_open_sounds_late_after_the_lead_not_never(self):
        """A key while the speaker powers up (here a 300 ms open) is not dropped: its sound waits for the open and, the
        open being cold, the chip's lead (RK3326 100 ms: 4410 frames of silence first)."""
        r = self.go("wait\npress DOWN\nsleep 700\nquit\n", env={"PP_UISOUND_FAKE_PREPARE_MS": "300"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertEqual([o[1:] for o in self.opens(out)], [(1, 100)], out)  # the key's or the menu's start's
        snd = self.fake(out, "sound")
        self.assertEqual(len(snd), 1, out)
        at = int(re.search(r"at=(\d+)", snd[0][1]).group(1))
        self.assertGreater(at, 4410 * 8 // 10, out)  # most of the lead left: the key came during the open
        self.assertLessEqual(at, 4410, out)

    def test_released_at_screen_off_and_a_sleep_kept_again_after(self):
        """Screen off (the timer, the sleep 15 m later: past the test) closes the device; the key that turns the screen on opens it
        again. A sleep closes it before the suspend; after the wake it opens again, cold (the codec slept)."""
        self.settings("screen_off_s=15\nsleep_after_s=900\n")
        r = self.go("waitall\nwaitlog uisound_open\nwaitlog uisound_close why=screen_off\nsleep 200\n"
                    "press A\nwaitlog screen_on reason=key\nsleep 300\nquit\n", env={"PP_FAKE_SLEEP": "1", "PP_IDLE_MS_PER_S": "10"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        off = out.index("uisound_close why=screen_off")
        self.assertNotIn("uisound_open", out[off:out.index("screen_on reason=key")])
        self.assertEqual([o[0] for o in self.opens(out)], ["front", "front"], out)
        self.assertEqual(self.sounds(out), [], out)  # the waking key only turns the screen on

        self.settings("")
        r = self.go("waitall\nwaitlog uisound_open\npress POWER\nwaitsleep 1\nsleep 400\nquit\n",
                    env={"PP_FAKE_SLEEP": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertLess(out.index("uisound_close why=sleep"), out.index("host sleep"))
        after = out[out.index("host sleep"):]
        self.assertIn("uisound_open pcm=0,0 why=front", after)
        self.assertEqual(self.opens(after)[0][1], 1, out)  # cold: the lead for the first sound

    def test_kept_again_after_a_game(self):
        r = self.go("waitall\nwaitlog uisound_open\npress A\nwait\nsleep 100\npress A\nwait\nsleep 300\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        back = out.index(" menu_back ")
        self.assertLess(out.index("uisound_close why=game"), out.index(" game_exit "))
        self.assertIn("uisound_open pcm=0,0 why=front", out[back:])

    def test_off_opens_nothing(self):
        """Button sounds Off: the sound device is never opened by the menu, through keys, a game and back."""
        self.settings("button_sounds=off\n")
        r = self.go("waitall\npress A\nwait\npress DOWN\npress UP\nsleep 100\npress A\nwait\npress DOWN\npress B\n"
                    "sleep 200\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("game_exit", r.stdout)
        self.assertNotIn("uisound", r.stdout)
        self.assertFalse(os.path.exists(os.path.join(self.run_dir, self.MARKER)))

    def test_volume_0_is_silent(self):
        """At volume 0 nothing is opened; up to 1 the keys sound; down to 0 the device closes at once."""
        self.settings("volume=0\n")
        r = self.go("waitall\npress A\nwait\npress DOWN\nsleep 100\npress VOLUP\npress DOWN\nsleep 100\npress VOLDOWN\n"
                    "waitlog uisound_close\npress DOWN\nsleep 100\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(self.sounds(r.stdout), ["move"], r.stdout)
        self.assertIn("uisound_close why=volume_0", r.stdout)

    def test_the_setting_row_turns_them_off_and_on(self):
        """Settings > General: "Button sounds" right after the submenus. Turning it off is silent and closes the device;
        turning it on sounds. Saved in settings.txt."""
        r = self.go("waitall\npress START\nwaitlog host settings_rows\n" + "press DOWN\n" * 4 + "sleep 100\npress A\n"
                    "waitlog uisound_close\nsnap off\npress DOWN\npress UP\nsleep 100\npress A\nsleep 200\n"
                    "waitlog settings_saved\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        rows = settings_rows(r.stdout)
        self.assertEqual(rows[rows.index("power") + 1], "button-sounds", rows)
        self.assertEqual(self.sounds(r.stdout), ["move"] * 4 + ["confirm"], r.stdout)
        self.assertIn("uisound_close why=off", r.stdout)
        with open(os.path.join(self.games, "PaperPlane", "settings.txt")) as fh:
            self.assertIn("button_sounds=on\n", fh.read())
        self.keep("off", "79-button-sounds-off")

    def test_device_free_before_the_game_starts_without_a_wait(self):
        """The stand-in RetroArch looks for the open device at its start: never there. The launch's release of the
        device kept open (the A still playing) cuts it at once; the A that starts the game sounds on it."""
        ra = os.path.join(self.run_dir, "fake-ra")
        os.remove(ra)
        with open(ra, "w") as fh:
            fh.write('#!/bin/sh\nif [ -e "$PAPERPLANE_RUN/%s" ]; then echo held >> "$PAPERPLANE_RUN/ra-pcm"; '
                     'else echo free >> "$PAPERPLANE_RUN/ra-pcm"; fi\nexit 0\n' % self.MARKER)
        os.chmod(ra, 0o755)
        # Back from each game, the device opened again for the menu (uisound_open after menu_back) before the next A.
        r = self.go("waitall\nwaitlog uisound_open\npress A\nwait\nsleep 200\npress DOWN\nsleep 30\npress A\nwait\n"
                    "waitlog menu_back\nwaitlog uisound_open\npress A\nwait\nwaitlog menu_back\nwaitlog uisound_open\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        with open(os.path.join(self.run_dir, "ra-pcm")) as fh:
            self.assertEqual(fh.read(), "free\nfree\n")
        self.assertEqual(r.stdout.count("uisound_close why=game"), 2, r.stdout)
        # Each launch's release cuts what still plays (no wait for the sound's end, never its 300 ms bound); a launch
        # that comes after the sound ended finds the device closed already and logs no release.
        self.assertLessEqual(len(re.findall(r" uisound_release why=game ", r.stdout)), 2, r.stdout)
        self.assertNotIn("timeout=1", r.stdout)
        # The system's A and both launches' are taken for the device (the launches' warm: kept open); whether a
        # launch's is mixed before the hand-over's cut drops it depends on when the sound thread runs.
        queued = [rest for _, rest in self.fake(r.stdout, "queue") if rest.startswith("name=confirm ")]
        self.assertEqual(queued, ["name=confirm warm=0", "name=confirm warm=1", "name=confirm warm=1"], r.stdout)
        self.assertIn(self.sounds(r.stdout).count("confirm"), (1, 2, 3), r.stdout)
        self.assertEqual(self.events(r.stdout).count("game_launch"), 2)

    def test_a_launch_during_an_open_waits_only_for_it(self):
        """A game started while the kept device is still opening (after a game; PP_UISOUND_FAKE_OPEN_HOLD keeps that
        open going until the launch's release cuts, whatever the host's speed): the A does not sound, and the launch's
        release waits for the open to end and closes it, so RetroArch finds the device free."""
        ra = os.path.join(self.run_dir, "fake-ra")
        os.remove(ra)
        with open(ra, "w") as fh:
            fh.write('#!/bin/sh\nif [ -e "$PAPERPLANE_RUN/%s" ]; then echo held >> "$PAPERPLANE_RUN/ra-pcm"; '
                     'else echo free >> "$PAPERPLANE_RUN/ra-pcm"; fi\nexit 0\n' % self.MARKER)
        os.chmod(ra, 0o755)
        r = self.go("waitall\nwaitlog uisound_open\npress A\nwait\npress A\nwait\nwaitlog op=open_held\npress A\nwait\n"
                    "waitlog menu_back\nwaitlog uisound_open\nquit\n", env={"PP_UISOUND_FAKE_OPEN_HOLD": "2"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        with open(os.path.join(self.run_dir, "ra-pcm")) as fh:
            self.assertEqual(fh.read(), "free\nfree\n")
        # The system's A and the first launch's taken for the device; the second launch's not (the device was opening).
        queued = [rest for _, rest in self.fake(r.stdout, "queue") if rest.startswith("name=confirm ")]
        self.assertEqual(queued, ["name=confirm warm=0", "name=confirm warm=1"], r.stdout)
        # The second launch's release waited for the open to its end (5 ms at least, past the cut it waited for), then
        # closed it: its line after the open's.
        second = r.stdout.index(" game_launch ", r.stdout.index(" menu_back "))
        rel = re.search(r" uisound_release why=game wait_us=(\d+)", r.stdout[second:])
        self.assertTrue(rel, r.stdout)
        self.assertGreater(int(rel.group(1)), 1000, r.stdout)
        self.assertLess(int(rel.group(1)), 300000, r.stdout)  # bound: the release's own 300 ms, past which it gives up
        self.assertLess(r.stdout.index(" uisound_open pcm=", second), second + rel.start(), r.stdout)
        self.assertNotIn("timeout=1", r.stdout)

    def test_recent_games_tick_only_when_the_selection_moves_and_knock_once_at_the_end(self):
        """Recent games with four games: Right held from the first ticks three times (one a move, in step with the
        slide) and knocks once at the last however long it is held; Left held back the same; Up does nothing there:
        one knock."""
        sw = TestSwitcher.card.__get__(self)
        self.recent = os.path.join(self.games, "PaperPlane", "recent")
        self.list = os.path.join(self.recent, "recent.txt")
        sw(*[(n, None, None) for n in ("A.gba", "B.gba", "C.gba", "D.gba")])
        r = self.go(TestSwitcher.OPEN + "down RIGHT\nsleep 1500\nup RIGHT\nsleep 100\ndown LEFT\nsleep 1500\nup LEFT\n"
                    "sleep 100\npress UP\nsleep 200\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("switcher_open", r.stdout)
        self.assertEqual(self.sounds(r.stdout), ["move"] * 3 + ["bump"] + ["move"] * 3 + ["bump"] * 2, r.stdout)

    def test_files_ticks_only_when_the_selection_moves(self):
        """Files (a screen with its own keys): DOWN held from the top of the card's top folder ticks once a row and
        knocks once at the last row."""
        r = self.go(FILES_OPEN + "sleep 100\ndown DOWN\nsleep 2500\nup DOWN\nsleep 200\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        snd = self.sounds(r.stdout)
        snd = snd[len(snd) - snd[::-1].index("confirm"):]  # after the A that opened Files
        self.assertGreater(snd.count("move"), 0, r.stdout)
        self.assertEqual(snd, ["move"] * snd.count("move") + ["bump"], r.stdout)

    def test_closed_before_a_sleep(self):
        r = self.go("waitall\npress A\nwait\npress DOWN\nsleep 50\npress POWER\nwaitsleep 1\nsleep 300\nquit\n",
                    env={"PP_FAKE_SLEEP": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertIn("uisound_close why=sleep", out)
        self.assertLess(out.index("uisound_close why=sleep"), out.index("host sleep"))

    @linux(LINUX_HELPER)
    @unittest.skipUnless(os.path.exists(HELPER), "no media helper built (make media-host)")
    def test_a_preview_sound_has_the_device_first(self):
        """Play preview audio On: before the clip with sound is asked for, the keys' device is closed, and no key
        sound opens it while the clip plays; after the clip it is kept open again."""
        os.makedirs(os.path.join(self.gba, "video"), exist_ok=True)
        shutil.copy(self.media("clip-320x240.mp4"), os.path.join(self.gba, "video", "Advance Wars.mp4"))
        self.settings("game_video=on\ngame_video_audio=on\n")
        r = self.go("waitall\npress A\nwait\nwaitclip\nsleep 500\npress START\nsleep 300\nquit\n",
                    env={"PP_MEDIA_FAKE_PCM": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        ask = out.index(" video_ask ")
        self.assertIn("audio=1", out[ask:ask + 200])
        self.assertLess(out.index("uisound_close why=clip"), ask, out)
        stop = out.index("host settings_rows")  # START: the clip stops
        self.assertEqual(len(self.fake(out[ask:stop], "open")), 0, out)
        self.assertIn("uisound_open pcm=0,0 why=front", out[stop:])  # kept again once the clip is stopped



SHELF_THEME = os.path.join(HERE, "themes", "shelf-test")  # the Shelf's test theme: assemble.py --stand-ins makes it
# A helper wrapper that starts the real helper only once the frame PP_FRAMES/go.fb is snapped: the jobs the menu asks for
# before that wait in the pipe, so a script can move the selection first.
GATED_HELPER = """#!/bin/sh
i=0; while [ ! -e "$PP_FRAMES/go.fb" ] && [ $i -lt 1000 ]; do sleep 0.01; i=$((i+1)); done
exec "{helper}" "$@"
"""


def cover_png(w, h, seed):
    """A box-art stand-in: bands of colour from the seed, each game's cover told apart (tests/layout_tour.py's)."""
    rows = []
    for y in range(h):
        band = (y * 6 // h + seed) % 6
        r, g, b = [(seed * 53 + band * 40) % 256, (seed * 97 + band * 25) % 256, (seed * 31 + 120 + band * 30) % 256]
        rows.append(b"\0" + bytes((r, g, b, 255)) * (w // 2) + bytes((255 - r, 255 - g, 255 - b, 255)) * (w - w // 2))

    def chunk(tag, body):
        return struct.pack(">I", len(body)) + tag + body + struct.pack(">I", zlib.crc32(tag + body))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(b"".join(rows))) + chunk(b"IEND", b""))


def flat_png(w, h, rgb):
    """A PNG of one opaque colour."""
    rows = (b"\0" + bytes(rgb + (255,)) * w) * h

    def chunk(tag, body):
        return struct.pack(">I", len(body)) + tag + body + struct.pack(">I", zlib.crc32(tag + body))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


@unittest.skipUnless(os.path.exists(HELPER), "no media helper built (make media-host)")
class TestShelf(Base):
    """The Shelf (src/features/shelf.h), a theme's game-list view, in the test theme tests/themes/shelf-test (its
    stand-in art, built for this screen as a community theme), and the cover cache behind it (src/features/covers.h):
    covers made by the media helper into GAMES/PaperPlane/Cache/Covers for the folder on show, read back, kept up to
    date and under a size limit; the launch and return motions."""
    stand_ins = None

    @classmethod
    def setUpClass(cls):
        cls.class_tmp = tempfile.mkdtemp(prefix="pp-shelf-test-")
        cls.stand_ins = os.path.join(cls.class_tmp, "shelf-test")
        subprocess.run([sys.executable, "-I", os.path.join(SHELF_THEME, "assemble.py"), "--stand-ins", cls.stand_ins],
                       check=True, capture_output=True)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.class_tmp, ignore_errors=True)

    def setUp(self):
        super().setUp()
        self.assertTrue(os.access(THEMEC, os.X_OK), "run make themec")
        self.covers = os.path.join(self.games, "PaperPlane", "Cache", "Covers")
        self.helper = os.path.join(self.run_dir, "helper")
        exec_cache.install(self.helper, WRAP_HELPER.format(helper=os.path.abspath(HELPER)))
        self.env = {"PP_MEDIA_HELPER": self.helper, "pp_testlog": "1"}

    # ---- the card ----

    def theme(self, change=None, tid="shelf-test", files=None):
        """The test theme as community theme tid, its theme.txt changed by change(text) and files ({path: bytes})
        added, built at 720x540 into the cache as the menu builds it, and chosen."""
        dst = os.path.join(self.games, "PaperPlane", "themes", tid)
        shutil.copytree(self.stand_ins, dst)
        for rel, data in (files or {}).items():
            touch(os.path.join(dst, rel), data)
        if change:
            path = os.path.join(dst, "theme.txt")
            with open(path) as fh:
                text = fh.read()
            with open(path, "w") as fh:
                fh.write(change(text))
        out = os.path.join(self.games, "PaperPlane", "Cache", "Themes", tid)
        subprocess.run([THEMEC, "--size", "720x540", "--stamp", "--copy-texts", dst, out], check=True, capture_output=True)
        settings_file(self.games, f"theme={tid}\n")
        return out

    def games_in(self, system, names, art=(), size=(240, 240)):
        """Games in Roms/<system>; those whose index is in art have box art (boxart/<name>.png)."""
        for i, n in enumerate(names):
            touch(os.path.join(self.games, "Roms", folder_of(system), n), b"rom")
            if i in art:
                self.boxart(system, n, i, size)

    def boxart(self, system, game, seed, size=(240, 240), data=None):
        path = os.path.join(self.games, "Roms", folder_of(system), "boxart", os.path.splitext(os.path.basename(game))[0] + ".png")
        touch(path, data if data is not None else cover_png(size[0], size[1], seed))
        return path

    def gate(self):
        """The helper starts at the script's "snap go" (GATED_HELPER)."""
        exec_cache.install(self.helper, GATED_HELPER.format(helper=os.path.abspath(HELPER)))

    def go(self, script, env=None, timeout=60):
        e = dict(self.env)
        e.update(env or {})
        r = self.menu.go(script, env=e, timeout=timeout)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotIn("runtime error", r.stderr)
        self.assertNotIn("ERROR: AddressSanitizer", r.stderr)
        return r.stdout

    @staticmethod
    def open_system(systems, system):
        """From the start into a system's Shelf (the test theme's home view is a list): systems, the ones with games
        in src/core/systems.c's order."""
        order = [s for s in ORDER if s in systems]
        return "waitall\nwaitbattery\n" + "press DOWN\n" * order.index(system) + "press A\nwait\nwaitshelf\n"

    # ---- the log ----

    @staticmethod
    def lines(out, event):
        return [ln for ln in out.splitlines() if len(ln.split()) > 1 and ln.split()[1] == event]

    @staticmethod
    def field(line, key):
        m = re.search(r"(?:^| )" + key + r"=(\S*)", line)
        return m.group(1) if m else None

    def made(self, out, result=None):
        """The cover_cache lines' paths below the cache, in order (of one result, or all)."""
        return [os.path.relpath(ln.split(" path=", 1)[1], self.covers) for ln in self.lines(out, "cover_cache")
                if result is None or self.field(ln, "result") == result]

    def ppc_files(self):
        found = []
        for d, _, files in os.walk(self.covers):
            found += [os.path.relpath(os.path.join(d, n), self.covers) for n in files if n.endswith(".ppc")]
        return sorted(found)

    def launched(self, out):
        """The games launched, in order, as paths below Roms/<system>."""
        return [re.search(r" rom=.*/Roms/[^/]+/(.*)$", ln).group(1) for ln in self.lines(out, "game_launch")]

    # ---- keys ----

    KEYS_GAMES = [f"{w} {k}.gba" for w in ("Apple", "Berry", "Cherry", "Damson", "Elder", "Fig") for k in range(1, 5)]

    def test_keys_move_one_game_a_page_and_a_letter_as_the_list_does_on_the_other_axis(self):
        """Left/Right one game (round the ends on a press, not while held), Up/Down and L1/R1 a page, L2/R2 the letter,
        A plays a game or opens a folder, B goes back: the same games as the list's keys on the other axis (Up/Down one
        game, Left/Right a page) reach, so a page lands on the same game in both views."""
        self.theme()
        self.games_in("GBA", self.KEYS_GAMES)
        touch(os.path.join(self.games, "Roms", "gba", "Hacks", "Fire Red Omega.gba"), b"rom")
        play = "press A\nwaitlog menu_back\n"
        # The Shelf's keys; the list's are the same with the axes swapped. Item 0 is the folder Hacks.
        shelf = (play.join(["press LEFT\n",                                   # round the start: the last game
                            "press RIGHT\npress RIGHT\n",                    # round the end to the folder, then Apple 1
                            "press DOWN\n",                                  # a page
                            "press R1\n",                                    # a page, to the end at most
                            "press UP\npress L1\npress RIGHT\npress RIGHT\npress RIGHT\n",  # two pages back, three on
                            "press R2\n",                                    # Berry 1
                            "press R2\npress L2\npress RIGHT\n",             # Cherry 1, back to Berry 1, Berry 2
                            "down LEFT\nsleep 1500\nup LEFT\npress RIGHT\n",  # held to the folder: no round, Apple 1
                            "down RIGHT\nsleep 2500\nup RIGHT\n",            # held to the last game: no round
                            ]) + play +
                 "press LEFT\nwaitshelf\n" * 0 + "press RIGHT\npress A\nwait\nwaitshelf\n" + play +  # the folder, its game
                 "press B\nwait\nwaitshelf\npress RIGHT\n" + play +               # back in GBA on the folder: Apple 1
                 "press B\nwait\npress A\nwait\nwaitshelf\n" + play + "quit\n")   # the systems and back: still Apple 1
        swap = {"LEFT": "UP", "RIGHT": "DOWN", "UP": "LEFT", "DOWN": "RIGHT"}
        listed = re.sub(r"\b(press|down|up) (LEFT|RIGHT|UP|DOWN)\b", lambda m: f"{m.group(1)} {swap[m.group(2)]}",
                        shelf.replace("waitshelf\n", ""))
        start = "waitall\nwaitbattery\npress A\nwait\nwaitshelf\n"
        got = self.launched(self.go(start + shelf, timeout=90))
        settings_file(self.games, "theme=hangar-list\n")
        want = self.launched(self.go(start.replace("waitshelf\n", "") + listed, timeout=90))
        self.assertEqual(got, want)
        page = self.KEYS_GAMES.index(want[2]) - self.KEYS_GAMES.index("Apple 1.gba")  # the list's row count
        self.assertGreater(page, 3)
        self.assertEqual(got, ["Fig 4.gba", "Apple 1.gba", self.KEYS_GAMES[page], "Fig 4.gba", "Apple 3.gba",
                               "Berry 1.gba", "Berry 2.gba", "Apple 1.gba", "Fig 4.gba", "Hacks/Fire Red Omega.gba",
                               "Apple 1.gba", "Apple 1.gba"])
        # No box art anywhere: the cover cache made nothing, not even its folder.
        self.assertFalse(os.path.exists(self.covers))
        # The place line ("8/14") follows the selection: a page and as many single steps land on the same frame.
        self.theme(tid="shelf-test-2")
        self.go(start + "press DOWN\nwaitshelf\nsnap page\npress UP\nwaitshelf\n" + "press RIGHT\n" * page +
                "waitshelf\nsnap steps\npress LEFT\nwaitshelf\nsnap before\nquit\n")
        self.assertEqual(self.pixels("page"), self.pixels("steps"))
        self.assertNotEqual(self.pixels("page"), self.pixels("before"))
        self.keep("page", "shelf-01-keys-page")

    # ---- the cover cache ----

    @linux(LINUX_HELPER)
    def test_covers_are_made_from_the_selected_game_outwards(self):
        """The folder's covers are made one at a time, the selected game's first, then outwards both ways; a game
        without box art gets no file. The .ppc files are under Cache/Covers/<size folder>/<system>/, the game's path
        with .ppc; the system's "opened" file is there from the first visit."""
        self.theme()
        names = [f"Game {i:02d}.gba" for i in range(14)]
        self.games_in("GBA", names, art=[i for i in range(14) if i not in (3, 9)])
        touch(os.path.join(self.games, "Roms", "gba", "Hacks", "Deep.gba"), b"rom")
        touch(os.path.join(self.games, "Roms", "gba", "Hacks", "boxart", "Deep.png"), cover_png(240, 240, 50))
        self.gate()
        # Item 0 is the folder Hacks; the jobs wait for the helper while the selection moves to Game 06 (item 7).
        # Hacks opened once all 12 of GBA's covers are made (off-screen ones too: waitshelf waits for those on screen).
        out = self.go("waitall\nwaitbattery\nwaittheme\npress A\nwait\nwaitlog host cover_ask\n" + "press RIGHT\n" * 7 +
                      "sleep 200\nsnap go\nwaitshelf\n" + "press LEFT\n" * 7 + "waitshelf\nwaitcount 12 cover_cache result=ok\n"
                      "press A\nwait\nwaitshelf\nquit\n", timeout=40)
        made = self.made(out, "ok")
        folder = made[0].split("/")[0]
        self.assertRegex(folder, r"^\d+x\d+-fill-top$")  # the GBA cart's window, its titles at the top
        games = [os.path.splitext(m.split("/", 2)[2])[0] for m in made]
        gba = [g for g in games if not g.startswith("Hacks/")]
        self.assertEqual(sorted(gba), sorted(os.path.splitext(n)[0] for i, n in enumerate(names) if i not in (3, 9)))
        # The first job was asked for before the moves; then the nearest to Game 06 first, both ways.
        dist = [abs(int(g.split()[1]) - 6) for g in gba[1:]]
        self.assertEqual(dist, sorted(dist), gba)
        self.assertEqual(sorted(dist[:5]), [0, 1, 1, 2, 2], gba)
        # The folder's own game, once the folder is shown.
        self.assertEqual(games[-1], "Hacks/Deep")
        self.assertEqual(self.ppc_files(), sorted([f"{folder}/GBA/{g}.ppc" for g in games]))
        self.assertNotIn(f"{folder}/GBA/Game 03.ppc", self.ppc_files())
        self.assertTrue(os.path.isfile(os.path.join(self.covers, folder, "GBA", "opened")))
        # Each made cover on screen read back into memory once made (back at the start: Hacks, then Games 00-04);
        # covers far off the screen are not read.
        for m in made:
            if m.split("/")[-1] in [f"Game {i:02d}.ppc" for i in (0, 1, 2, 4)]:
                self.assertTrue([ln for ln in self.lines(out, "cover_read") if ln.endswith(m) and "state=ready" in ln], m)
        # A .ppc: its header (the source's size and time, no flags), then the picture.
        with open(os.path.join(self.covers, folder, "GBA", "Game 06.ppc"), "rb") as fh:
            head = fh.read(32)
        src = os.stat(os.path.join(self.games, "Roms", "gba", "boxart", "Game 06.png"))
        self.assertEqual(head[:8], b"PPCOVR1\0")
        self.assertEqual(struct.unpack_from("<QQII", head, 8), (src.st_size, int(src.st_mtime), 0, 0))

    @linux(LINUX_HELPER)
    def test_a_big_folder_reads_the_covers_on_screen_the_selected_first(self):
        """A folder of more games than the covers held in memory: once its covers are made, a new start reads only the
        covers on screen and a few past its edges (never the whole folder), the selected game's first; every cover on
        screen is in."""
        self.theme()
        names = [f"Game {i:02d}.gba" for i in range(60)]
        self.games_in("GBA", names, art=range(60))
        self.go(self.open_system({"GBA"}, "GBA") + "quit\n", timeout=60)  # every cover made
        out = self.go("waitall\nwaitbattery\nwaittheme\npress A\nwait\n" + "press RIGHT\n" * 30 + "waitshelf\nquit\n", timeout=60)
        reads = [ln for ln in self.lines(out, "cover_read")]
        self.assertTrue(reads, out)
        self.assertTrue(all("state=ready" in ln for ln in reads), reads)
        self.assertFalse(self.lines(out, "cover_cache"), out)  # nothing to make again
        # At rest on Game 30: its cover read before any other since the last key, and only covers near it read.
        last = [os.path.splitext(os.path.basename(ln.rsplit("path=", 1)[1]))[0] for ln in reads]
        near = [int(g.split()[1]) for g in last]
        self.assertTrue(all(abs(n - 30) <= 12 or n <= 12 for n in near), near)  # the first screen (Game 00) and the last
        self.assertLess(len(set(last)), 40, last)

    @linux(LINUX_HELPER)
    def test_another_folder_before_the_covers_are_read_leaves_nothing_waiting(self):
        """Reads asked for and not yet made when another folder is opened (a slow card) are dropped with it: the new
        folder's covers are read and the Shelf settles."""
        self.theme()
        self.games_in("GBA", [f"Game {i:02d}.gba" for i in range(8)], art=range(8))
        self.games_in("NES", ["Mario.nes"], art=(0,))
        both = {"GBA", "NES"}
        self.go(self.open_system(both, "GBA") + "press B\nwait\npress DOWN\npress A\nwait\nwaitshelf\nquit\n")  # made
        out = self.go("waitall\nwaitbattery\npress A\nwait\nsnap asked\npress B\nwait\npress DOWN\npress A\nwait\nwaitshelf\n"
                      "quit\n",
                      env={"PP_FAKE_COVER_READ_MS": "150"}, timeout=30)
        reads = [ln for ln in self.lines(out, "cover_read") if "/NES/" in ln]
        self.assertTrue(reads and "state=ready" in reads[-1], out)

    @linux(LINUX_HELPER)
    def test_a_masked_frame_cuts_its_covers_in_a_folder_of_its_own(self):
        """A frame with a mask (the test theme's PSP: a round window): its covers are made cut by the mask, in a size
        folder named with the mask's hash, so a changed mask makes a new folder; the mask goes to the helper as a file
        on the run folder."""
        self.theme()
        self.games_in("PSP", ["Lumines.iso", "Patapon.iso"], art=(0, 1))
        out = self.go(self.open_system({"PSP"}, "PSP") + "quit\n")
        made = self.made(out, "ok")
        self.assertEqual(sorted(os.path.basename(m) for m in made), ["Lumines.ppc", "Patapon.ppc"], out)
        folder = made[0].split("/")[0]
        self.assertRegex(folder, r"^\d+x\d+-fill-centre-m[0-9a-f]{8}-a$")  # masked covers keep their transparency
        masks = [n for n in os.listdir(self.run_dir) if n.startswith("pp-cover-mask-")]
        self.assertEqual(masks, ["pp-cover-mask-" + folder.rsplit("-m", 1)[1][:8]])
        with open(os.path.join(self.run_dir, masks[0]), "rb") as fh:
            data = fh.read()
        w, h = struct.unpack_from("<II", data, 8)
        self.assertEqual(data[:8], b"PPMASK1\0")
        self.assertEqual(len(data), 16 + w * h)
        self.assertEqual((data[16], data[16 + w * (h // 2) + w // 2]), (0, 255))  # a corner cut, the centre shown

    def label(self, system, game, size, seed=7):
        """A label scan for game: labels/<name>.png, a PNG of size (w, h)."""
        path = os.path.join(self.games, "Roms", folder_of(system), "labels", os.path.splitext(game)[0] + ".png")
        touch(path, cover_png(size[0], size[1], seed))
        return path

    def stamp_of(self, ppc):
        """The source size a .ppc below the cache was made from (ppc.h)."""
        with open(os.path.join(self.covers, ppc), "rb") as fh:
            head = fh.read(16)
        self.assertEqual(head[:8], b"PPCOVR1\0")
        return struct.unpack_from("<Q", head, 8)[0]

    @linux(LINUX_HELPER)
    def test_label_scans_first_then_box_art_in_a_folder_of_their_own(self):
        """shelf.cover.source = label, boxart: a game's label scan (labels/) makes its cover, else its box art, else
        none (the default label); those covers go in a size folder named with the source, so the same window from box
        art alone never shares their files. A label added later replaces the box art's cover at the next visit."""
        names = ["Alpha.gba", "Beta.gba", "Gamma.gba", "Delta.gba"]
        self.games_in("GBA", names, art=(0, 1))
        a_label = os.path.getsize(self.label("GBA", "Alpha.gba", (300, 160)))
        c_label = os.path.getsize(self.label("GBA", "Gamma.gba", (320, 150), 9))
        sizes = {n: os.path.getsize(os.path.join(self.games, "Roms", "gba", "boxart", os.path.splitext(n)[0] + ".png"))
                 for n in names[:2]}
        self.assertNotIn(a_label, sizes.values())
        self.theme(lambda t: t.replace("view.games = shelf\n", "view.games = shelf\nshelf.cover.source = label, boxart\n"),
                   tid="shelf-labels")
        self.go(self.open_system({"GBA"}, "GBA") + "quit\n")
        files = self.ppc_files()
        folder = files[0].split("/")[0]
        self.assertTrue(folder.endswith("-fill-top-label-contain-centre-boxart"), files)
        self.assertEqual(sorted(os.path.basename(f) for f in files), ["Alpha.ppc", "Beta.ppc", "Gamma.ppc"])
        got = {os.path.basename(f): self.stamp_of(f) for f in files}
        self.assertEqual(got, {"Alpha.ppc": a_label, "Beta.ppc": sizes["Beta.gba"], "Gamma.ppc": c_label})
        # A label scan goes into the window whole (contain): its own shape, inside the box art's window size.
        dims = {os.path.basename(f): self.ppc_size(f) for f in files}
        bw, bh = dims["Beta.ppc"]
        aw, ah = dims["Alpha.ppc"]
        self.assertTrue(aw <= bw and ah <= bh and (aw, ah) != (bw, bh) and (aw == bw or ah == bh), dims)
        self.assertLess(abs(aw / ah - 300 / 160), 0.05, dims)
        # The same folder in a theme of box art only: a folder of its own, Alpha's cover from its box art.
        self.theme(tid="shelf-test")
        self.go(self.open_system({"GBA"}, "GBA") + "quit\n")
        plain = [f for f in self.ppc_files() if not f.startswith(folder + "/")]
        self.assertEqual(sorted(os.path.basename(f) for f in plain), ["Alpha.ppc", "Beta.ppc"])
        self.assertTrue(all(f.split("/")[0] == folder[:-len("-label-contain-centre-boxart")] for f in plain), plain)
        self.assertEqual(self.stamp_of([f for f in plain if f.endswith("Alpha.ppc")][0]), sizes["Alpha.gba"])
        # A label for Beta added: its cover in the label folder is made again from it.
        b_label = os.path.getsize(self.label("GBA", "Beta.gba", (280, 140), 11))
        settings_file(self.games, "theme=shelf-labels\n")
        self.go(self.open_system({"GBA"}, "GBA") + "quit\n")
        self.assertEqual(self.stamp_of(f"{folder}/GBA/Beta.ppc"), b_label)

    @linux(LINUX_HELPER)
    def test_arcade_covers_from_screenshots(self):
        """frame.ARCADE.source = screenshot, boxart: a game's screenshot makes its cover, else its box art, else none."""
        self.games_in("ARCADE", ["alpha.zip", "beta.zip", "gamma.zip"], art=(0, 1))
        shot = os.path.join(self.games, "Roms", "arcade", "screenshots", "alpha.png")
        touch(shot, cover_png(320, 240, 7))
        beta = os.path.getsize(os.path.join(self.games, "Roms", "arcade", "boxart", "beta.png"))
        self.theme(lambda t: t.replace("view.games = shelf\n", "view.games = shelf\nframe.ARCADE.source = screenshot, boxart\n"),
                   tid="shelf-shots")
        self.go(self.open_system({"ARCADE"}, "ARCADE") + "quit\n")
        files = self.ppc_files()
        self.assertTrue(all("-screenshot-boxart/" in f for f in files), files)
        self.assertEqual({os.path.basename(f): self.stamp_of(f) for f in files},
                         {"alpha.ppc": os.path.getsize(shot), "beta.ppc": beta})

    @linux(LINUX_HELPER)
    def test_label_scans_as_large_as_the_window_allows_and_centred(self):
        """A label scan smaller than its window is scaled up to the largest size that fits it, its shape kept, and is
        drawn centred in the window, also where the entry's anchor (top) crops its box art from the top."""
        flat = {"Tall.gba": (10, 40, (10, 240, 250)), "Wide.gba": (40, 10, (250, 10, 240))}
        self.games_in("GBA", sorted(flat))
        for game, (w, h, rgb) in flat.items():
            touch(os.path.join(self.games, "Roms", "gba", "labels", os.path.splitext(game)[0] + ".png"),
                  flat_png(w, h, rgb))
        self.theme(lambda t: t.replace("view.games = shelf\n", "view.games = shelf\nshelf.cover.source = label, boxart\n"),
                   tid="shelf-labels")
        self.go(self.open_system({"GBA"}, "GBA") + "snap tall\npress RIGHT\nwaitshelf\nsnap wide\nquit\n")
        files = self.ppc_files()
        folder = files[0].split("/")[0]
        self.assertTrue(folder.endswith("-fill-top-label-contain-centre-boxart"), files)
        ww, wh = map(int, folder.split("-")[0].split("x"))
        dims = {os.path.basename(f): self.ppc_size(f) for f in files}
        self.assertEqual(dims["Wide.ppc"], (ww, (ww * 10 + 20) // 40), (folder, dims))  # a quarter, rounded half up
        self.assertEqual(dims["Tall.ppc"], ((wh * 10 + 20) // 40, wh), (folder, dims))
        tx0, ty0, tx1, ty1 = self.colour_box("tall", flat["Tall.gba"][2])  # the window's full height
        wx0, wy0, wx1, wy1 = self.colour_box("wide", flat["Wide.gba"][2])  # the window's full width
        self.assertEqual((tx1 - tx0, ty1 - ty0), dims["Tall.ppc"])
        self.assertEqual((wx1 - wx0, wy1 - wy0), dims["Wide.ppc"])
        # The selected cart stands in the same place in both pictures: each label centred across the other's extent.
        boxes = (tx0, ty0, tx1, ty1, wx0, wy0, wx1, wy1)
        self.assertLessEqual(abs((wy0 - ty0) - (ty1 - wy1)), 1, boxes)
        self.assertLessEqual(abs((tx0 - wx0) - (wx1 - tx1)), 1, boxes)

    def colour_box(self, snap, rgb):
        """The bounding box (x0, y0, x1, y1) of a snap's pixels of exactly this colour."""
        px = self.pixels(snap)
        want = bytes((rgb[2], rgb[1], rgb[0]))
        W = frames_to_png.W
        at = [(i // 4 % W, i // 4 // W) for i in range(0, len(px), 4) if px[i:i + 3] == want]
        self.assertTrue(at, snap)
        xs, ys = [p[0] for p in at], [p[1] for p in at]
        return min(xs), min(ys), max(xs) + 1, max(ys) + 1

    def test_natural_covers_fit_one_box_and_stand_on_the_floor(self):
        """Bare box art (natural) in a square box: a tall box as tall as the box, a wide one as wide, each its own
        shape, both standing on the same floor, centred; a game without box art: its default label in the system's
        shape (frame.<KEY>.shape) in the same box."""
        flat = {"Tall.nes": (50, 70, (10, 240, 250)), "Wide.nes": (70, 50, (250, 10, 240))}
        self.games_in("NES", ["Card.nes"] + sorted(flat))
        for game, (w, h, rgb) in flat.items():
            self.boxart("NES", game, 0, data=flat_png(w, h, rgb))
        self.theme(lambda t: t.replace("background.picture = art/background.png\n", "")
                   .replace("shelf.cover.max_aspect = 1.8\n", "shelf.cover.max_aspect = 1\nframe.NES.shape = 5:7\n"),
                   tid="shelf-box")
        self.go(self.open_system({"NES"}, "NES") + "snap card\npress RIGHT\nwaitshelf\nsnap tall\npress RIGHT\nwaitshelf\n"
                "snap wide\nquit\n")
        files = self.ppc_files()
        folder = files[0].split("/")[0]
        self.assertRegex(folder, r"^natural-\d+-1-a$")
        box = int(folder.split("-")[1])
        dims = {os.path.basename(f): self.ppc_size(f) for f in files}
        self.assertEqual(dims["Tall.ppc"], ((box * 50 + 35) // 70, box), (folder, dims))
        self.assertEqual(dims["Wide.ppc"][0], box, (folder, dims))
        self.assertLessEqual(abs(dims["Wide.ppc"][1] - box * 50 / 70), 1, (folder, dims))
        tx0, ty0, tx1, ty1 = self.colour_box("tall", flat["Tall.nes"][2])
        wx0, wy0, wx1, wy1 = self.colour_box("wide", flat["Wide.nes"][2])
        self.assertEqual((tx1 - tx0, ty1 - ty0), dims["Tall.ppc"])
        self.assertEqual((wx1 - wx0, wy1 - wy0), dims["Wide.ppc"])
        boxes = (tx0, ty0, tx1, ty1, wx0, wy0, wx1, wy1)
        self.assertEqual(ty1, wy1, boxes)  # one floor
        self.assertLessEqual(abs((tx0 + tx1) - (wx0 + wx1)), 1, boxes)
        # The default label: the panel colour (3a2a1d) 5:7 in the box, as tall as the tall box, centred as it is.
        px = self.pixels("card")
        W, y = frames_to_png.W, ty0 + 2
        run = [x for x in range(W) if px[4 * (y * W + x):4 * (y * W + x) + 3] == bytes((0x1d, 0x2a, 0x3a))]
        self.assertTrue(run, y)
        self.assertEqual(run[-1] + 1 - run[0], box * 5 // 7, (run[0], run[-1], box))
        self.assertLessEqual(abs((run[0] + run[-1] + 1) - (tx0 + tx1)), 1, (run[0], run[-1], boxes))

    def test_a_translucent_cart_dims_as_one_picture(self):
        """A side cart drawn at the side opacity dims evenly: where its overlay lies over its frame, the screen shows the
        same colour as where the frame is alone (layer by layer, the overlay's part would show less of the background)."""
        frame, bg = (200, 60, 40), (0x24, 0x18, 0x0f)
        over = (b"\0" + bytes(frame + (255,)) * 100) * 40 + (b"\0" + bytes(4) * 100) * 60  # the frame's colour, top part

        def png(rows, w, h):
            def chunk(tag, body):
                return struct.pack(">I", len(body)) + tag + body + struct.pack(">I", zlib.crc32(tag + body))
            return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) +
                    chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))
        lines = ("frame.NES.picture = frames/flat.png\nframe.NES.overlay = frames/flat-over.png\n"
                 "frame.NES.cover = 30 70 40 20\nframe.NES.fit = fill\n\n[size 640x480]")  # before the sizes' sections
        self.theme(lambda t: t.replace("background.picture = art/background.png\n", "").replace("[size 640x480]", lines, 1),
                   tid="shelf-flat", files={"frames/flat.png": flat_png(100, 100, frame), "frames/flat-over.png": png(over, 100, 100)})
        self.games_in("NES", ["A.nes", "B.nes", "C.nes"])
        self.go(self.open_system({"NES"}, "NES") + "press RIGHT\nwaitshelf\nsnap side\nquit\n")
        px = self.pixels("side")
        op = 154  # 0.6 of 256, rounded
        even = tuple((c * op + b * (256 - op)) // 256 for c, b in zip(frame, bg))
        layered = tuple((c * op + e * (256 - op)) // 256 for c, e in zip(frame, even))

        def count(rgb):
            return sum(1 for i in range(0, len(px), 4)
                       if all(abs(px[i + 2 - k] - rgb[k]) <= 2 for k in range(3)))
        self.assertGreater(count(even), 1000, (even, layered))
        self.assertEqual(count(layered), 0, (even, layered))

    def ppc_size(self, ppc):
        """A .ppc's picture size (its PPIMGZ1's w, h)."""
        with open(os.path.join(self.covers, ppc), "rb") as fh:
            head = fh.read(52)
        self.assertEqual(head[32:40], b"PPIMGZ1\0")
        return struct.unpack_from("<II", head, 40)

    def ppc_pixel(self, ppc, x, y):
        """A .ppc's pixel (premultiplied 0xAARRGGBB), its LZ4 body decoded."""
        with open(os.path.join(self.covers, ppc), "rb") as fh:
            b = fh.read()
        w, h, n = struct.unpack_from("<III", b, 40)
        src, out, i = b[52:52 + n], bytearray(), 0
        while i < len(src):
            tok = src[i]
            i += 1
            lit = tok >> 4
            if lit == 15:
                while True:
                    lit += src[i]
                    i += 1
                    if src[i - 1] != 255:
                        break
            out += src[i:i + lit]
            i += lit
            if i >= len(src):
                break
            off = src[i] | src[i + 1] << 8
            i += 2
            ml = tok & 15
            if ml == 15:
                while True:
                    ml += src[i]
                    i += 1
                    if src[i - 1] != 255:
                        break
            for _ in range(ml + 4):
                out.append(out[-off])
        return struct.unpack_from("<I", out, 4 * (y * w + x))[0]

    @linux(LINUX_HELPER)
    def test_bare_covers_keep_their_transparency(self):
        """A bare (natural) system's disc scan with clear corners and a hole: its cover keeps them (premultiplied alpha,
        a size folder marked "-a"), is read and drawn; box art stays opaque."""
        self.theme(lambda t: t.replace("view.games = shelf\n", "view.games = shelf\nshelf.cover.source = label, boxart\n"),
                   tid="shelf-discs")
        self.games_in("NES", ["Disc.nes", "Box.nes"], art=(1,))
        n = 200
        rows = []
        for y in range(n):
            row = bytearray()
            for x in range(n):
                d2 = (x + 0.5 - n / 2) ** 2 + (y + 0.5 - n / 2) ** 2
                row += bytes((230, 220, 200, 255 if (n / 8) ** 2 < d2 <= (n / 2) ** 2 else 0))
            rows.append(b"\0" + bytes(row))

        def chunk(tag, body):
            return struct.pack(">I", len(body)) + tag + body + struct.pack(">I", zlib.crc32(tag + body))
        touch(os.path.join(self.games, "Roms", "nes", "labels", "Disc.png"),
              b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", n, n, 8, 6, 0, 0, 0)) +
              chunk(b"IDAT", zlib.compress(b"".join(rows))) + chunk(b"IEND", b""))
        out = self.go(self.open_system({"NES"}, "NES") + "quit\n", env={"pp_testlog": "1"})
        files = self.ppc_files()
        self.assertEqual(sorted(os.path.basename(f) for f in files), ["Box.ppc", "Disc.ppc"], out)
        folder = files[0].split("/")[0]
        self.assertRegex(folder, r"^natural-\d+-1\.8-a-label-boxart$")
        disc = [f for f in files if f.endswith("Disc.ppc")][0]
        w, h = self.ppc_size(disc)
        self.assertEqual(w, h)
        self.assertEqual(self.ppc_pixel(disc, 0, 0) >> 24, 0)            # a clear corner
        self.assertEqual(self.ppc_pixel(disc, w // 2, h // 2) >> 24, 0)  # the hole
        self.assertEqual(self.ppc_pixel(disc, w // 2, 2 + h // 16) >> 24, 255)
        box = [f for f in files if f.endswith("Box.ppc")][0]
        self.assertEqual(self.ppc_pixel(box, 0, 0) >> 24, 255)
        reads = [ln for ln in self.lines(out, "cover_read") if "Disc.ppc" in ln]
        self.assertTrue(reads and "state=ready" in reads[-1], out)

    def usage(self):
        """usage.txt as {folder: bytes}."""
        with open(os.path.join(self.covers, "usage.txt")) as fh:
            return {ln.split()[1]: int(ln.split()[0]) for ln in fh.read().splitlines()}

    def on_disk(self):
        """Bytes under each size folder."""
        sizes = {}
        for f in os.listdir(self.covers):
            if os.path.isdir(os.path.join(self.covers, f)):
                sizes[f] = sum(os.path.getsize(os.path.join(d, n)) for d, _, ns in os.walk(os.path.join(self.covers, f))
                               for n in ns)
        return sizes

    @linux(LINUX_HELPER)
    def test_damaged_pictures_replaced_pictures_damaged_covers_and_usage(self):
        """A picture that cannot be decoded gets a header-only file ("no picture") and is not tried again; a picture
        replaced under the same name, and a damaged .ppc, are made again at the next visit; usage.txt holds the bytes
        of each size folder, written at most once a second."""
        self.theme()
        names = ["Alpha.gba", "Bad.gba", "Gamma.gba", "Delta.gba"]
        self.games_in("GBA", names, art=(0, 2, 3))
        self.boxart("GBA", "Bad.gba", 0, data=b"\x89PNG\r\n\x1a\n not really a picture")
        self.games_in("NES", ["Mario.nes"], art=(0,))
        both = {"GBA", "NES"}
        out = self.go(self.open_system(both, "GBA") + "sleep 1200\npress B\nwait\npress DOWN\npress A\nwait\nwaitshelf\n"
                      "sleep 1200\nquit\n")
        none = self.made(out, "none")
        self.assertEqual([os.path.basename(p) for p in none], ["Bad.ppc"])
        bad = os.path.join(self.covers, none[0])
        with open(bad, "rb") as fh:
            data = fh.read()
        self.assertEqual(len(data), 32)
        self.assertEqual(struct.unpack_from("<I", data, 24)[0], 1)  # PPC_NONE
        folders = {p.split("/")[0] for p in self.made(out)}
        self.assertEqual(len(folders), 2)  # GBA's cart window, NES's natural covers
        self.assertTrue([f for f in folders if f.startswith("natural-")], folders)
        self.assertEqual(self.usage(), self.on_disk())
        # usage.txt: written after the first cover, then at most once a second.
        writes = [int(ln.split()[0]) for ln in self.lines(out, "cover_usage_write")]
        self.assertGreaterEqual(len(writes), 2, out)
        self.assertTrue(all(b - a >= 1000 for a, b in zip(writes, writes[1:])), writes)
        # The next start: Alpha's picture replaced (another size and time), Gamma's .ppc damaged, Delta's cut short.
        gba = [p for p in self.made(out, "ok") if "/GBA/" in p]
        path = {os.path.basename(p): os.path.join(self.covers, p) for p in gba}
        alpha = self.boxart("GBA", "Alpha.gba", 7, size=(200, 260))
        t = os.stat(alpha).st_mtime + 10
        os.utime(alpha, (t, t))
        with open(path["Gamma.ppc"], "r+b") as fh:
            fh.seek(40)
            fh.write(b"\xff" * 16)
        with open(path["Delta.ppc"], "r+b") as fh:
            fh.truncate(20)
        before = os.path.getmtime(path["Gamma.ppc"])
        out = self.go(self.open_system(both, "GBA") + "press B\nwait\npress A\nwait\nwaitshelf\nquit\n")
        again = [os.path.basename(p) for p in self.made(out)]
        self.assertEqual(sorted(again), ["Alpha.ppc", "Delta.ppc", "Gamma.ppc"])  # Bad's not tried again, twice over
        self.assertEqual([self.field(ln, "result") for ln in self.lines(out, "cover_cache")], ["ok"] * 3)
        with open(path["Alpha.ppc"], "rb") as fh:
            self.assertEqual(struct.unpack_from("<QQ", fh.read(24), 8), (os.path.getsize(alpha), int(t)))
        self.assertNotEqual(os.path.getmtime(path["Gamma.ppc"]), before)
        self.assertGreater(os.path.getsize(path["Delta.ppc"]), 32)
        # usage.txt counted Delta at its old size; the cut-short file on the card no longer says what that was, so the
        # count may be off by at most that file (the size limit's pass and a rebuilt usage.txt put it right).
        used, disk = self.usage(), self.on_disk()
        self.assertEqual(sorted(used), sorted(disk))
        for k in used:
            self.assertLessEqual(abs(used[k] - disk[k]), 512, (used, disk))

    def cache_folder(self, folder, system, opened, nbytes, files=4):
        """A size folder of earlier covers: system/<n>.ppc making nbytes in all, its "opened" at time opened."""
        d = os.path.join(self.covers, folder, system)
        for k in range(files):
            touch(os.path.join(d, f"Old {k}.ppc"), b"\0" * (nbytes // files))
        touch(os.path.join(d, "opened"))
        os.utime(os.path.join(d, "opened"), (opened, opened))

    def gba_folder(self):
        """The GBA cart's size folder in this theme: learnt from one cover made."""
        self.games_in("GBA", ["Alpha.gba"], art=(0,))
        out = self.go(self.open_system({"GBA"}, "GBA") + "quit\n")
        folder = self.made(out, "ok")[0].split("/")[0]
        shutil.rmtree(self.covers)
        return folder

    @linux(LINUX_FS)
    def test_the_limit_removes_old_size_folders_then_old_systems_never_the_open_one(self):
        """Over the limit (PP_COVERS_LIMIT_MB on the host): whole size folders not in use go first, the oldest first;
        then in the folder in use, whole system folders by their oldest "opened", never the system on show."""
        self.theme()
        folder = self.gba_folder()
        self.games_in("GBA", ["Beta.gba"], art=(0,))
        y = 365 * 86400
        self.cache_folder("100x100-fill-centre", "GB", 1577836800, 300000)  # 2020: the oldest
        self.cache_folder("110x110-fill-centre", "GB", 1577836800 + y, 300000)
        self.cache_folder("120x120-fill-centre", "GB", 1577836800 + 5 * y, 100000)  # newer than SNES and NES
        self.cache_folder(folder, "SNES", 1577836800 + 2 * y, 600000)
        self.cache_folder(folder, "NES", 1577836800 + 3 * y, 600000)
        self.cache_folder(folder, "GBA", 1577836800 - y, 0, files=0)  # the open system: never removed, however old
        with open(os.path.join(self.covers, "usage.txt"), "w") as fh:
            fh.write("".join(f"{b} {f}\n" for f, b in self.on_disk().items()))
        out = self.go(self.open_system({"GBA"}, "GBA") + "waitcount 4 cover_cache_limit\nquit\n",
                      env={"PP_COVERS_LIMIT_MB": "1"})
        removed = [self.field(ln, "removed") for ln in self.lines(out, "cover_cache_limit")]
        self.assertEqual(removed, ["100x100-fill-centre", "110x110-fill-centre", "120x120-fill-centre",
                                   f"{folder}/SNES"])
        self.assertEqual(sorted(os.listdir(self.covers)), [folder, "usage.txt"])
        self.assertEqual(sorted(os.listdir(os.path.join(self.covers, folder))), ["GBA", "NES"])
        self.assertTrue(os.path.isfile(os.path.join(self.covers, folder, "GBA", "Alpha.ppc")))
        self.assertEqual(self.usage(), self.on_disk())
        self.assertLessEqual(sum(self.usage().values()), 1 << 20)
        self.assertNotIn("cover_cache_full", out)

    @linux(LINUX_FS)
    def test_a_size_folder_made_this_session_is_not_taken_for_the_oldest(self):
        """A system's first visit writes its "opened": the size limit's pass then takes the folder last opened long
        ago, not the one just made."""
        self.theme()
        self.games_in("GBA", ["Alpha.gba"], art=(0,))
        self.games_in("NES", ["Mario.nes"], art=(0,))
        self.cache_folder("100x100-fill-centre", "GB", 1577836800, 1048000, files=2)  # 2020
        with open(os.path.join(self.covers, "usage.txt"), "w") as fh:
            fh.write("1048000 100x100-fill-centre\n")
        # GBA's cover made first (still under the limit); over it with NES's: GBA's folder (not in use now) is newer.
        out = self.go(self.open_system({"GBA", "NES"}, "GBA") + "press B\nwait\npress DOWN\npress A\nwait\nwaitshelf\n"
                      "waitlog cover_cache_limit removed=100x100-fill-centre\nquit\n", env={"PP_COVERS_LIMIT_MB": "1"})
        gba = [p.split("/")[0] for p in self.made(out, "ok") if "/GBA/" in p][0]
        self.assertIn("removed=100x100-fill-centre", out)
        self.assertNotIn(f"removed={gba}", out)
        self.assertTrue(os.path.isfile(os.path.join(self.covers, gba, "GBA", "Alpha.ppc")))

    @linux(LINUX_FS)
    def test_over_the_limit_with_only_the_open_system_the_cache_settles(self):
        """The open system's folder alone over the limit: nothing can go, one line says so, and the cache goes quiet
        (the next write tries again)."""
        self.theme()
        folder = self.gba_folder()
        self.cache_folder(folder, "GBA", 1577836800, 1200000, files=3)
        with open(os.path.join(self.covers, "usage.txt"), "w") as fh:
            fh.write(f"1200000 {folder}\n")
        out = self.go(self.open_system({"GBA"}, "GBA") + "sleep 500\nwaitshelf\nquit\n", env={"PP_COVERS_LIMIT_MB": "1"},
                      timeout=30)
        self.assertNotIn("cover_cache_limit", out)
        # Said at the start (again for each new plan of the folder, as many as a busy host's start makes) and again
        # after the write that added Alpha's cover; then quiet: not a line a pass.
        full = [i for i, l in enumerate(out.splitlines()) if " cover_cache_full " in l]
        write = [i for i, l in enumerate(out.splitlines()) if " cover_cache result=ok " in l]
        self.assertTrue(full and write and full[0] < write[0], out)
        self.assertEqual(len([i for i in full if i > write[-1]]), 1, out)
        self.assertLess(len(full), 6, out)
        self.assertTrue(os.path.isfile(os.path.join(self.covers, folder, "GBA", "Alpha.ppc")))

    @linux(LINUX_FS)
    def test_files_deleting_or_renaming_a_game_or_its_picture_removes_its_cover(self):
        """Files changes under Roms: the cover of a game deleted or renamed, or of a picture deleted, goes; the others
        stay."""
        self.theme()
        self.games_in("GBA", ["Alpha.gba", "Beta.gba", "Gamma.gba", "Zeta.gba"], art=(0, 1, 2, 3))
        out = self.go(self.open_system({"GBA"}, "GBA") + "sleep 1200\nquit\n")  # usage.txt written (once a second)
        folder = self.made(out, "ok")[0].split("/")[0]
        files = lambda: sorted(os.path.basename(p) for p in self.ppc_files())  # noqa: E731
        self.assertEqual(files(), ["Alpha.ppc", "Beta.ppc", "Gamma.ppc", "Zeta.ppc"])
        # Files: GAMES's top (Bios, PaperPlane, Roms, ...), Roms/gba: boxart, Alpha.gba, Beta.gba, Gamma.gba, Zeta.gba.
        gba = "waitall\npress START\npress L1\npress UP\npress UP\npress UP\npress UP\npress A\nwaitfiles\n" \
              "press DOWN\npress DOWN\npress A\nwaitfiles\n" + roms_to("GBA") + "press A\nwaitfiles\n"
        delete = "press Y\npress DOWN\npress DOWN\npress DOWN\npress A\npress A\nwaitfiles\n"
        rename = "press Y\npress DOWN\npress DOWN\npress A\npress A\npress START\nwaitfiles\n"  # a letter added
        out = self.go(gba + "press DOWN\n" + delete +                       # Alpha.gba
                      "press DOWN\n" + rename +                             # Gamma.gba: a letter added
                      "press UP\npress UP\npress A\nwaitfiles\npress DOWN\n" + delete +  # boxart/Beta.png
                      "sleep 1300\nquit\n")  # usage.txt written
        self.assertIn("files_delete path=Roms/gba/Alpha.gba ", out)
        self.assertIn("files_rename path=Roms/gba/Gamma.gba ", out)
        self.assertIn("files_delete path=Roms/gba/boxart/Beta.png ", out)
        self.assertEqual(files(), ["Zeta.ppc"])
        self.assertEqual(self.usage(), self.on_disk())
        del folder

    @linux(LINUX_FS)
    def test_covers_from_another_systems_images(self):
        """Made from images/<game>-thumb; a picture deleted there takes its game's cover with it, a game deleted leaves
        images/ as it is."""
        self.theme()
        self.games_in("GBA", ["Alpha.gba", "Beta.gba"])
        images = os.path.join(self.games, "Roms", "gba", "images")
        for i, n in enumerate(("Alpha", "Beta")):
            touch(os.path.join(images, f"{n}-thumb.png"), cover_png(240, 240, i))
        out = self.go(self.open_system({"GBA"}, "GBA") + "waitcount 2 cover_cache result=ok\nquit\n")
        files = lambda: sorted(os.path.basename(p) for p in self.ppc_files())  # noqa: E731
        self.assertEqual(files(), ["Alpha.ppc", "Beta.ppc"])
        # Files: GAMES's top (Bios, PaperPlane, Roms, ...), Roms/gba: images, Alpha.gba, Beta.gba.
        delete = "press Y\npress DOWN\npress DOWN\npress DOWN\npress A\npress A\nwaitfiles\n"
        out = self.go("waitall\npress START\npress L1\n" + "press UP\n" * 4 + "press A\nwaitfiles\npress DOWN\npress DOWN\n"
                      "press A\nwaitfiles\n" + roms_to("GBA") + "press A\nwaitfiles\npress DOWN\n" + delete +  # Alpha.gba
                      "press UP\npress A\nwaitfiles\npress DOWN\n" + delete +                                  # images/Beta-thumb.png
                      "sleep 1300\nquit\n")
        self.assertIn("files_delete path=Roms/gba/Alpha.gba ", out)
        self.assertIn("files_delete path=Roms/gba/images/Beta-thumb.png ", out)
        self.assertEqual(files(), [])
        self.assertEqual(os.listdir(images), ["Alpha-thumb.png"])

    @linux(LINUX_FS)
    def test_covers_from_a_tree_apart_from_the_games(self):
        """Made from ES-DE/downloaded_media/gba/covers, which stays as it is; with a picture deleted there the game's next one
        is on the Shelf."""
        self.theme()
        self.games_in("GBA", ["Alpha.gba", "Beta.gba"])
        covers = os.path.join(self.games, "ES-DE", "downloaded_media", "gba", "covers")
        for i, n in enumerate(("Alpha", "Beta")):
            touch(os.path.join(covers, f"{n}.png"), cover_png(240, 240, i))
        touch(os.path.join(covers, "Alpha.jpeg"), cover_png(240, 240, 2))
        os.makedirs(os.path.join(self.games, "Bios"), exist_ok=True)
        shelf = self.open_system({"GBA"}, "GBA")
        # Files: GAMES's top is Bios, ES-DE, ...; covers is three folders below: Alpha.jpeg, Alpha.png, Beta.png.
        self.go(shelf + "waitcount 2 cover_cache result=ok\nwaitshelf\nsnap both\npress START\npress L1\n" + "press UP\n" * 4 +
                "press A\nwaitfiles\npress DOWN\n" + "press A\nwaitfiles\n" * 4 + "press DOWN\npress Y\n" + "press DOWN\n" * 3 +
                "press A\npress A\nwaitfiles\nwaitall\nwaitworker\n" + "press B\nwaitfiles\n" * 5 +
                "press B\nwait\nwaitcount 3 cover_cache result=ok\nwaitshelf\nsnap one\nquit\n")
        self.assertEqual(sorted(os.listdir(covers)), ["Alpha.jpeg", "Beta.png"])
        self.go(shelf + "snap afresh\nquit\n")
        self.assertNotEqual(self.pixels("both"), self.pixels("one"))
        self.assertEqual(self.pixels("one"), self.pixels("afresh"))

    @linux(LINUX_HELPER)
    def test_leaving_the_folder_drops_its_queue(self):
        """Back out of a folder while its covers are being made: the job under way ends, no other starts; the next
        visit carries on."""
        self.theme()
        self.games_in("GBA", [f"Game {i:02d}.gba" for i in range(8)], art=range(8))
        self.gate()
        out = self.go("waitall\nwaitbattery\npress A\nwait\nsleep 300\npress B\nwait\nsnap go\nsleep 1500\nquit\n")
        self.assertLessEqual(len(self.lines(out, "cover_cache")), 1, out)
        self.assertLessEqual(len(self.ppc_files()), 1)
        out = self.go(self.open_system({"GBA"}, "GBA") + "quit\n")
        self.assertEqual(len(self.ppc_files()), 8)

    # ---- nothing of the cache while a game runs; no clips ----

    def big_art(self, system, names):
        """Large box art (a 1500 x 2000 PNG) for these games: each cover takes the helper a while."""
        src = TestMedia.media(self, "art-1500x2000.png")
        for n in names:
            dst = os.path.join(self.games, "Roms", folder_of(system), "boxart", os.path.splitext(n)[0] + ".png")
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            shutil.copy(src, dst)

    @linux(LINUX_HELPER)
    def test_nothing_of_the_cache_runs_while_a_game_runs(self):
        """A launch while covers are being made: from the launch to the menu's return no cover is read, checked or
        made; the folder's covers carry on after the game."""
        self.theme()
        names = [f"Game {i:02d}.gba" for i in range(40)]
        self.games_in("GBA", names)
        self.big_art("GBA", names)
        out = self.go("waitall\nwaitbattery\nwaittheme\npress A\nwait\nwaitlog cover_cache\npress A\nwaitlog menu_back\nwaitshelf\n"
                      "quit\n",
                      env={"FAKE_RA_SLEEP": "1.0"}, timeout=120)
        lines = out.splitlines()
        launch = next(i for i, ln in enumerate(lines) if " game_launch " in ln)
        back = next(i for i, ln in enumerate(lines) if " menu_back " in ln)
        during = [ln for ln in lines[launch:back] if ln.split()[1].startswith("cover_")]
        self.assertEqual(during, [])
        self.assertTrue([ln for ln in lines[:launch] if " cover_cache " in ln], out)
        self.assertTrue([ln for ln in lines[back:] if " cover_cache " in ln], out)  # it carried on
        self.assertEqual(len(self.ppc_files()), 40)

    def test_no_clip_in_the_shelf(self):
        """Show preview video on and a clip for the selected game: the Shelf plays none (its covers come from the cover
        cache, and every cover job runs)."""
        self.theme()
        names = [f"Game {i:02d}.gba" for i in range(10)]
        self.games_in("GBA", names, art=range(10))
        os.makedirs(os.path.join(self.games, "Roms", "gba", "video"))
        shutil.copy(TestMedia.media(self, "clip-320x240.mp4"), os.path.join(self.games, "Roms", "gba", "video", "Game 00.mp4"))
        # Every cover job made (off-screen ones too: waitshelf waits for those on screen), then a window past the
        # preview's 800 ms dwell in which no clip may be armed.
        # waitshelf first: the theme's values in, so the folder opens as the Shelf, never as a list (which arms a clip)
        # because the theme's pack was still being read.
        out = self.go("waitall\nwaitshelf\npress A\nwait\nwaitshelf\nwaitcount 10 cover_cache result=ok\nsleep 1500\nquit\n",
                      env={"pp_testlog": "1"})
        self.assertEqual(self.lines(out, "video_armed") + self.lines(out, "video_ask"), [], out)
        self.assertEqual(len(self.ppc_files()), 10)

    # ---- launch and return motions ----

    def motion_card(self):
        self.games_in("GBA", ["Alpha.gba", "Beta.gba"], art=(0, 1))
        self.games_in("PS", ["Disc.chd"], art=(0,), size=(300, 300))
        return {"GBA", "PS"}

    def launch_runs(self, systems, n):
        play = "press A\nwaitlog menu_back\npress SELECT\nwaitshelf\n"
        out = self.go(self.open_system(systems, "GBA") + play * n + "press B\nwait\npress DOWN\npress A\nwait\nwaitshelf\n" +
                      play + "quit\n", env={"FAKE_RA_SLEEP": "0.4"}, timeout=90)
        spawn = [int(self.field(ln, "since_key_ms")) for ln in self.lines(out, "game_spawn")]
        kinds = [self.field(ln, "kind") for ln in self.lines(out, "launch_fade")]
        return out, spawn, kinds

    def test_launch_motions_run_after_the_game_is_spawned_and_never_delay_it(self):
        """shelf.launch insert (GBA's carts), the zoom (the test theme's PS) and fade: the launch's line names the
        motion; the screen without the cart is drawn after the game is spawned, and the key-to-spawn time is no later
        than with fade."""
        self.theme()
        systems = self.motion_card()
        out, spawn_motion, kinds = self.launch_runs(systems, 3)
        self.assertEqual(kinds, ["insert"] * 3 + ["cover_zoom"])
        events = [ln.split()[1] for ln in out.splitlines() if len(ln.split()) > 1]
        motions = [i for i, e in enumerate(events) if e == "shelf_motion"]
        spawns = [i for i, e in enumerate(events) if e == "game_spawn"]
        self.assertEqual(len(motions), 4)
        for m, s in zip(motions, spawns):
            self.assertLess(s, m)  # the motion's screen is drawn after the spawn
        self.assertEqual([self.field(ln, "kind") for ln in self.lines(out, "shelf_motion")], ["insert"] * 3 + ["zoom"])
        # The same card with shelf.launch = fade and no zoom for PS.
        shutil.rmtree(os.path.join(self.games, "PaperPlane", "themes"))
        self.theme(lambda t: t.replace("shelf.launch = insert", "shelf.launch = fade").replace("frame.PS.launch = zoom\n", ""),
                   tid="shelf-fade")
        out, spawn_fade, kinds = self.launch_runs(systems, 3)
        self.assertEqual(kinds, ["fade"] * 4)
        self.assertNotIn("shelf_motion", out)
        med = lambda v: sorted(v)[len(v) // 2]  # noqa: E731
        self.assertLessEqual(med(spawn_motion[:3]), med(spawn_fade[:3]) + 30, (spawn_motion, spawn_fade))

    @linux(LINUX_NICE)
    def test_the_eject_plays_after_the_game_and_any_key_ends_it(self):
        """shelf.return = eject (GBA): the menu's first frames after the game show the cart rising out of the slot
        (held part way here), then any key puts the row at rest; PS (return none) comes back at rest."""
        self.theme()
        systems = self.motion_card()
        out = self.go(self.open_system(systems, "GBA") + "snap rest\npress A\nwaitlog menu_back\nsnap eject\npress SELECT\n"
                      "waitshelf\nsnap after\nquit\n", env={"FAKE_RA_SLEEP": "0.3", "PP_EJECT_FREEZE": "0.4"})
        self.assertNotEqual(self.pixels("eject"), self.pixels("rest"))
        self.assertEqual(self.pixels("after"), self.pixels("rest"))
        self.keep("eject", "shelf-03-eject")
        # In real time: moving frames after the return (a run of frames logged after menu_back), then at rest.
        out = self.go(self.open_system(systems, "GBA") + "press A\nwaitlog menu_back\nwaitshelf\nsnap after\npress B\n"
                      "wait\npress DOWN\npress A\nwait\nwaitshelf\nsnap ps\npress A\nwaitlog menu_back\nsnap ps-back\nquit\n",
                      env={"FAKE_RA_SLEEP": "0.3"})
        back = out.index(" menu_back ")
        runs = [ln for ln in out[back:].splitlines() if " shelf_anim " in ln]
        self.assertTrue(runs, out[back:])
        self.assertGreater(int(self.field(runs[0], "frames")), 2)
        self.assertEqual(self.pixels("after"), self.pixels("rest"))
        self.assertEqual(self.pixels("ps-back"), self.pixels("ps"))

    # ---- covers kept in memory (covers.h PP_COVERS_KEEP_MB, PP_COVERS_FOLDERS) ----

    def opens(self, out, kind=None):
        """The shelf_open lines (test boots), of one kind or all."""
        return [ln for ln in self.lines(out, "shelf_open") if kind is None or self.field(ln, "kind") == kind]

    @staticmethod
    def between(systems, a, b):
        """From the home list's system a to system b and into its Shelf."""
        order = [s for s in ORDER if s in systems]
        d = order.index(b) - order.index(a)
        return ("press DOWN\n" * d if d > 0 else "press UP\n" * -d) + "press A\n"

    @linux(LINUX_STACK)
    def test_a_folder_opened_again_has_its_covers_at_its_first_frame(self):
        """Back in GBA after NES: every cover GBA's first frame shows is in memory (no default label, no fade: the same
        picture as once settled); the first visits had none."""
        self.theme()
        self.games_in("GBA", self.KEYS_GAMES[:6], art=range(6))
        self.games_in("NES", ["Alpha.nes", "Beta.nes", "Gamma.nes"], art=range(3))
        systems = ["GBA", "NES"]
        out = self.go(self.open_system(systems, "GBA") + "press B\n" + self.between(systems, "GBA", "NES") + "wait\nwaitshelf\n"
                      "press B\n" + self.between(systems, "NES", "GBA") + "snap first\nwaitshelf\nsnap settled\nquit\n")
        opens = self.opens(out, "none")
        self.assertEqual(len(opens), 3, out)
        self.assertEqual([self.field(ln, "in_memory") for ln in opens[:2]], ["0", "0"])
        on = self.field(opens[2], "on_screen")
        self.assertGreater(int(on), 1)
        self.assertEqual(self.field(opens[2], "in_memory"), on)
        self.assertEqual(self.pixels("first"), self.pixels("settled"))

    @linux(LINUX_STACK)
    def test_the_covers_on_screen_when_a_folder_was_left_outlast_a_long_scroll_elsewhere(self):
        """With little room (PP_COVERS_KEEP_MB), a scroll through a big folder lets go of its own covers that went by,
        not of the covers GBA showed when it was left: back in GBA they are all in at its first frame."""
        self.theme()
        self.games_in("GBA", self.KEYS_GAMES[:4], art=range(4))
        self.games_in("NES", [f"Game {i:02}.nes" for i in range(24)], art=range(24))
        systems = ["GBA", "NES"]
        out = self.go(self.open_system(systems, "GBA") + "press B\n" + self.between(systems, "GBA", "NES") + "wait\nwaitshelf\n" +
                      "press RIGHT\nwaitshelf\n" * 18 + "press B\n" + self.between(systems, "NES", "GBA") + "waitshelf\nquit\n",
                      env={"PP_COVERS_KEEP_MB": "4"}, timeout=120)
        opens = self.opens(out, "none")
        self.assertEqual(len(opens), 3, out)
        self.assertEqual(self.field(opens[2], "in_memory"), self.field(opens[2], "on_screen"))
        self.assertGreater(len([ln for ln in self.lines(out, "cover_read") if "/NES/" in ln]), 12) # the scroll read its covers

    @linux(LINUX_STACK)
    def test_over_the_room_the_oldest_folder_s_covers_go_first(self):
        """With room for a few covers only, after six folders of one game each: the first folder's cover is gone (read
        from the card again when its folder opens), the last folder's is still in."""
        self.theme()
        systems = ["GBA", "GB", "NES", "SNES", "MD", "PCE"]
        for i, sysname in enumerate(systems):
            self.games_in(sysname, [f"Only {sysname}.{SYSTEMS[sysname]}"], art=[0], size=(600, 300))
        order = [s for s in ORDER if s in systems]
        script = "waitall\nwaitbattery\npress A\nwait\nwaitshelf\n"
        for a, b in zip(order, order[1:]):
            script += "press B\n" + self.between(systems, a, b) + "wait\nwaitshelf\n"
        script += "press B\n" + self.between(systems, order[-1], order[0]) + "wait\nwaitshelf\n"
        script += "press B\n" + self.between(systems, order[0], order[-2]) + "wait\nwaitshelf\nquit\n"
        out = self.go(script, env={"PP_COVERS_KEEP_MB": "1"}, timeout=120)
        opens = self.opens(out, "none")
        self.assertEqual(len(opens), len(order) + 2, out)
        # A cover not made holds no bytes and reads as in (no picture to wait for): the room is only full when all are.
        self.assertEqual([self.field(ln, "result") for ln in self.lines(out, "cover_cache")], ["ok"] * len(order), out)
        self.assertEqual([self.field(ln, "in_memory") for ln in opens[:len(order)]], ["0"] * len(order), out)
        # The first folder, the oldest: let go, so read again. The read may land before that folder's first frame, so
        # its in_memory says nothing.
        reads = [ln for ln in self.lines(out, "cover_read") if self.field(ln, "ok") == "1"]
        self.assertEqual(len([ln for ln in reads if f"/{order[0]}/" in ln]), 2, out)
        self.assertEqual(len([ln for ln in reads if f"/{order[-2]}/" in ln]), 1, out)
        self.assertEqual(self.field(opens[-1], "in_memory"), "1", out)  # one of the last: still in

    # ---- the opening zoom (shelf.open = zoom: Cart) ----

    def cart(self, systems=("GBA", "NES")):
        """Cart (the built theme, out/theme) at Game list Shelf with a few games with box art in each of systems (GBA: no
        folder)."""
        settings_file(self.games, "theme=cart\ngame_list=shelf\n")
        self.env["PP_THEMES_DIR"] = THEMES_DIR
        for sysname in systems:
            self.games_in(sysname, [f"{w} {sysname}.{SYSTEMS[sysname]}" for w in ("Apple", "Berry", "Cherry")], art=range(3))

    def test_the_zoom_s_end_frame_is_the_shelf_s_first_frame(self):
        """From Cart's home into GBA's Shelf (its covers made, so the home's cart is labelled): the zoom held at its end
        (PP_OPEN_FREEZE_MS 340: shelf.open.ms and the side carts' 90 ms), the landing frame with its side carts, is the
        Shelf's first frame after it; the side carts fading in (265 ms) differ from both it and the frame before their
        fade (180 ms); part way, neither the home nor the Shelf."""
        self.cart()
        home = "waitall\nwaitbattery\nwaittheme\n"
        self.go(home + "press A\nwait\nwaitshelf\nquit\n")  # makes the covers
        self.go(home + "snap home\npress A\nwait\nwaitshelf\nsnap end\nquit\n", env={"PP_OPEN_FREEZE_MS": "340"})
        out = self.go(home + "press A\nwait\nwaitshelf\nsnap first\nquit\n")
        self.assertEqual(self.pixels("first"), self.pixels("end"))
        z = self.opens(out, "zoom")[0]
        self.assertEqual((self.field(z, "why"), self.field(z, "landed")), ("ready", "1"), out)
        self.keep("end", "shelf-04-open-end")
        self.go(home + "press A\nwait\nwaitshelf\nsnap before\nquit\n", env={"PP_OPEN_FREEZE_MS": "180"})
        self.go(home + "press A\nwait\nwaitshelf\nsnap sides\nquit\n", env={"PP_OPEN_FREEZE_MS": "265"})
        self.assertNotEqual(self.pixels("sides"), self.pixels("end"))
        self.assertNotEqual(self.pixels("sides"), self.pixels("before"))
        out = self.go(home + "press A\nwait\nwaitshelf\nsnap mid\npress B\nwaittheme\nsnap home2\npress A\nwait\nwaitshelf\n"
                      "snap shelf\nquit\n", env={"PP_OPEN_FREEZE_MS": "100"})
        self.assertNotEqual(self.pixels("mid"), self.pixels("home"))
        self.assertNotEqual(self.pixels("mid"), self.pixels("end"))
        self.assertEqual(self.pixels("home2"), self.pixels("home"))  # B: back to the home (its exit run to its end)
        self.keep("mid", "shelf-05-open-mid")
        opens = self.opens(out, "zoom")
        self.assertEqual([self.field(ln, "why") for ln in opens], ["key"])  # B ended the first; the second still held

    # ---- Flip (src/features/flip.h): Settings > Game list for a theme with shelf.flip (Cart) ----

    def flip(self, systems=("GBA", "NES")):
        """Cart with Settings > Game list at Flip, eight games with box art in each of systems."""
        self.cart(systems)
        for sysname in systems:
            self.games_in(sysname, [f"{w} {sysname}.{SYSTEMS[sysname]}" for w in ("Damson", "Elder", "Fig", "Grape", "Hazel")],
                          art=range(5))
        settings_file(self.games, "theme=cart\ngame_list=flip\n")

    def test_game_list_is_offered_only_by_a_theme_with_flip(self):
        """Settings > Appearance: "Game list" right after "Theme" with Cart (shelf.flip = default), not with Hangar. Cart's
        game lists are Flip until the person chooses: Right turns the row to Shelf and saves game_list=shelf; choosing
        another theme goes back to the theme's own (no game_list line), and Cart is Flip again."""
        self.cart()
        gba = "waitall\nwaitbattery\nwaittheme\npress A\nwait\nwaitshelf\nsnap {}\nquit\n"
        self.go(gba.format("covers"))  # makes the covers
        settings_file(self.games, "theme=cart\n")
        self.go(gba.format("own"))
        settings_file(self.games, "theme=cart\ngame_list=flip\n")
        self.go(gba.format("flip"))
        settings_file(self.games, "theme=cart\ngame_list=shelf\n")
        self.go(gba.format("shelf"))
        self.assertEqual(self.pixels("own"), self.pixels("flip"))
        self.assertNotEqual(self.pixels("own"), self.pixels("shelf"))
        settings_file(self.games, "theme=cart\n")
        out = self.go("waitall\nwaitbattery\nwaittheme\npress START\nwaitlog host settings_rows\npress R1\npress DOWN\nsnap row\n"
                      "press RIGHT\nsnap shelf-row\nwaitlog settings_saved\nquit\n")
        rows = settings_rows(out)
        self.assertEqual(rows[rows.index("tab-appearance") + 1:rows.index("tab-appearance") + 4], ["theme", "game-list", "background"])
        with open(os.path.join(self.games, "PaperPlane", "settings.txt")) as fh:
            self.assertIn("\ngame_list=shelf\n", fh.read())
        self.assertNotEqual(self.pixels("row"), self.pixels("shelf-row"))
        self.keep("row", "shelf-20-game-list-flip")
        self.go(gba.format("chosen"))
        self.assertEqual(self.pixels("chosen"), self.pixels("shelf"))
        # Theme one step back (Pixel, no Flip): the row goes, and so does the choice
        out = self.go("waitall\nwaitbattery\nwaittheme\npress START\nwaitlog host settings_rows\npress R1\npress LEFT\n"
                      "waitlog settings_saved\npress B\npress START\nwaitlog host settings_rows\nquit\n")
        rows = settings_rows(out)
        self.assertNotIn("game-list", rows)
        with open(os.path.join(self.games, "PaperPlane", "settings.txt")) as fh:
            self.assertNotIn("game_list", fh.read())
        settings_file(self.games, "game_list=flip\n")  # Hangar - List with Flip saved: no row, the list as ever
        out = self.go("waitall\npress START\nwaitlog host settings_rows\nquit\n")
        self.assertNotIn("game-list", settings_rows(out))

    def test_flip_s_zoom_lands_on_its_first_frame(self):
        """From Cart's home into GBA's games in Flip: the zoom held at its end is Flip's first frame after it (the middle
        cart and the stacks), which is not the Shelf's."""
        self.flip()
        home = "waitall\nwaitbattery\nwaittheme\n"
        self.go(home + "press A\nwait\nwaitshelf\nquit\n")  # makes the covers
        self.go(home + "press A\nwait\nwaitshelf\nsnap end\nquit\n", env={"PP_OPEN_FREEZE_MS": "340"})
        # PP_OPEN_CAP_MS: the zoom is not cut at the 600 ms cap however slow the host makes the side carts.
        out = self.go(home + "press A\nwait\nwaitshelf\nsnap first\nquit\n", env={"PP_OPEN_CAP_MS": "60000"})
        self.assertEqual(self.pixels("first"), self.pixels("end"))
        z = self.opens(out, "zoom")[0]
        self.assertEqual((self.field(z, "why"), self.field(z, "landed")), ("ready", "1"), out)
        self.keep("first", "shelf-21-flip")
        settings_file(self.games, "theme=cart\ngame_list=shelf\n")
        self.go(home + "press A\nwait\nwaitshelf\nsnap shelf\nquit\n")
        self.assertNotEqual(self.pixels("shelf"), self.pixels("first"))

    def test_flip_s_moves_log_their_frames(self):
        """A test boot's lines for Flip's moves: flip_anim for each run of moving frames and flip_frames with each frame's
        drawing; the faces made once each (flip_face), the stack pictures (flip_rest); no shelf_anim. Each line, the
        opening zoom's and each move's (shelf_move) too, names the list's system (sys=)."""
        self.flip()
        out = self.go("waitall\nwaitbattery\nwaittheme\npress A\nwait\nwaitshelf\npress RIGHT\nwaitshelf\npress RIGHT\n"
                      "waitshelf\npress LEFT\nwaitshelf\nquit\n")
        runs = [ln for ln in self.lines(out, "flip_anim") if self.field(ln, "moves") != "0"]
        frames = self.lines(out, "flip_frames")
        self.assertEqual(len(runs), 3, out)
        self.assertEqual(self.lines(out, "shelf_anim"), [])
        self.assertGreaterEqual(len(frames), 3)
        for ln in runs:
            self.assertEqual(self.field(ln, "moves"), "1")
        faces = self.lines(out, "flip_face")
        self.assertTrue(faces and all(self.field(ln, "ok") == "1" for ln in faces), out)
        self.assertTrue(self.lines(out, "flip_rest"))
        # each says whose list: the system's folder
        for tag in ("flip_anim", "flip_frames", "flip_face", "flip_rest", "shelf_move", "open_anim", "open_frames"):
            lines = self.lines(out, tag)
            self.assertTrue(lines, tag)
            self.assertEqual({self.field(ln, "sys") for ln in lines}, {"GBA"}, tag)

    def test_a_key_during_a_move_goes_on_from_where_the_row_is(self):
        """Left/Right during a move: the new move starts where the row still is, the last move's share not yet gone
        added to the step (shelf_move start=), never short of a step: the carts keep turning, held or tapped. Held part
        way (PP_ABN_FREEZE 0.5, cubic-out: 1/8 left), each of four taps adds 1/8 of the last; at the start (0), all of
        it: the Shelf stops at its pile (3 steps behind, the row jumps the rest), Flip goes on at the pile's pace
        (move.ms for each 3 steps)."""
        def starts(game_list, freeze):
            settings_file(self.games, "theme=cart\n" + game_list)
            out = self.go("waitall\nwaitbattery\nwaittheme\npress A\nwait\nwaitshelf\n" + "press RIGHT\n" * 4 + "waitshelf\nquit\n",
                          env={"PP_ABN_FREEZE": freeze})
            moves = self.lines(out, "shelf_move")
            self.assertEqual(len(moves), 4, out)
            return [(self.field(ln, "start"), self.field(ln, "ms")) for ln in moves]
        self.flip()
        self.assertEqual(starts("game_list=flip\n", "0.5"), [("1.000", "220"), ("1.125", "220"), ("1.141", "220"), ("1.143", "220")])
        self.assertEqual(starts("game_list=flip\n", "0"), [("1.000", "220"), ("2.000", "220"), ("3.000", "220"), ("4.000", "293")])
        self.assertEqual(starts("game_list=shelf\n", "0.5"), [("1.000", "220"), ("1.125", "220"), ("1.141", "220"), ("1.143", "220")])
        self.assertEqual(starts("game_list=shelf\n", "0"), [("1.000", "220"), ("2.000", "220"), ("3.000", "220"), ("3.000", "220")])

    def test_flip_comes_to_rest_at_once_after_a_held_key(self):
        """A held page or letter key in Flip (L1/R1, L2/R2, Up/Down), 200 games: each repeat's move is at most the pile (3
        steps) behind, as the Shelf's, so the last one, made when the key is let go, turns for move.ms (220 ms) and the
        carts come to rest at the selected game: the same frame as that game reached by a cut. A press turns through
        its whole page (a page's steps at move.ms for each 3, at most a page however far it goes); held Left/Right turns
        each cart (every start a step or more, never past the pile)."""
        self.cart(("GBA",))
        for i in range(200):
            touch(os.path.join(self.games, "Roms", "gba", "%s Game %03d.gba" % (chr(65 + i * 26 // 200), i)), b"rom")
        settings_file(self.games, "theme=cart\ngame_list=flip\n")
        open_list = "waitall\nwaitbattery\nwaittheme\npress A\nwait\nwaitshelf\n"

        def hold(key, before="", until=""):
            # Held until the move to the list's end is logged (until), or for a while (Left, Right).
            out = self.go(open_list + before + f"down {key}\n" + (f"waitlog {until}\n" if until else "sleep 2500\n") +
                          f"up {key}\nwaitshelf\nsnap held\nquit\n")
            moves = [(float(self.field(ln, "start")), int(self.field(ln, "ms"))) for ln in self.lines(out, "shelf_move")]
            self.assertGreater(len(moves), 3, out)
            return moves

        self.go(open_list + "press LEFT\nwaitshelf\nsnap last\npress RIGHT\nwaitshelf\nsnap start\nquit\n")  # the ends, by cuts
        for key, before, end in (("R1", "", "last"), ("DOWN", "", "last"), ("R2", "", "last"),
                                 ("L1", "press LEFT\nwaitshelf\n", "start"), ("UP", "press LEFT\nwaitshelf\n", "start"),
                                 ("L2", "press LEFT\nwaitshelf\n", "start")):
            with self.subTest(key=key):
                moves = hold(key, before, "sel=202 of=203" if end == "last" else "sel=0 of=203")
                self.assertTrue(all(abs(s) <= 3 and ms == 220 for s, ms in moves[1:]), moves)  # after the press
                self.assertEqual(self.pixels("held"), self.pixels(end))
        page = self.lines(self.go(open_list + "press R1\nwaitshelf\nquit\n"), "shelf_move")
        self.assertEqual(len(page), 1)
        steps = float(self.field(page[0], "start"))
        self.assertGreater(steps, 3)  # a page: more than the pile, all of it turned
        self.assertEqual(int(self.field(page[0], "ms")), round(220 * steps / 3))
        letter = self.lines(self.go(open_list + "press R2\npress R2\npress R2\npress R2\nwaitshelf\nquit\n",
                                    env={"PP_ABN_FREEZE": "0"}), "shelf_move")
        letters = [float(self.field(ln, "start")) for ln in letter]
        self.assertLess(letters[0], steps)  # one letter
        self.assertEqual(letters[1:], [steps] * 3)  # the letters behind it: at most a page
        moves = hold("RIGHT")
        self.assertTrue(all(1 <= s < 3 for s, _ in moves), moves)

    # Five arcade games whose names pick the five colours of Cart's cabinet, in its theme.txt's order.
    CABINETS = [("Castle Run", "74201b"), ("Astro Drift", "1e3c6e"), ("Echo Valley", "1f5136"), ("Dune Racer", "4a2a63"),
                ("Brick Garden", "94491a")]

    def side_colour(self, name, x0, x1, y0, y1):
        """The one of the cabinet's colours most of the coloured pixels in a box of the panel are nearest to, by hue."""
        px, near = self.pixels(name), collections.Counter()
        hue = {c: colorsys.rgb_to_hsv(*bytes.fromhex(c))[0] for _g, c in self.CABINETS}
        for y in range(y0, y1):
            for x in range(x0, x1):
                b, g, r = px[(y * 720 + x) * 4:(y * 720 + x) * 4 + 3]
                h, sat, _v = colorsys.rgb_to_hsv(r, g, b)
                if sat > 0.4:
                    near[min(hue, key=lambda c: min(abs(hue[c] - h), 1 - abs(hue[c] - h)))] += 1
        self.assertTrue(near, name)
        return near.most_common(1)[0][0]

    def test_a_cabinet_keeps_its_games_colour(self):
        """An arcade game's cabinet has the side colour its name picks, the same in Flip, in the Shelf and on the home
        screen (the game its list opens on), with a screenshot and without a picture."""
        self.cart(())
        self.games_in("ARCADE", [g + ".zip" for g, _c in self.CABINETS])
        for g, _c in self.CABINETS[::2]:
            touch(os.path.join(self.games, "Roms", "arcade", "screenshots", g + ".png"), cover_png(320, 240, 1))
        order = sorted(self.CABINETS)
        for game_list in ("flip", "shelf"):
            settings_file(self.games, f"theme=cart\ngame_list={game_list}\n")
            script = "waitall\nwaitbattery\nwaittheme\n"
            for i in range(len(order)):
                script += ("press A\nwait\nwaitshelf\n" + ("press RIGHT\nwaitshelf\n" if i else "") +
                           f"snap list{i}\npress B\nwaittheme\nsnap home{i}\n")
            self.go(script + "quit\n")
            for i, (game, want) in enumerate(order):
                half = 104 if game_list == "flip" else 110  # the selected cabinet's half width, its panel's front edge
                self.assertEqual(self.side_colour(f"list{i}", 360 - half, 360 - half + 6, 200, 345), want, (game_list, game))
                self.assertEqual(self.side_colour(f"home{i}", 270, 300, 230, 430), want, (game_list, game, "home"))

    def test_flip_draws_every_cabinet_while_faces_are_not_made(self):
        """R1 held in Flip on a slow device through arcade games: every cabinet is drawn, as a stand-in where its own face
        is not made yet; at rest the frame is the same as without the slow jobs."""
        self.cart(())
        self.games_in("ARCADE", ["%s Game %02d.zip" % (chr(65 + i * 26 // 60), i) for i in range(60)])
        settings_file(self.games, "theme=cart\ngame_list=flip\n")
        go = "waitall\nwaitbattery\nwaittheme\npress A\nwait\nwaitshelf\n" + "press R1\n" * 3
        out = self.go(go + "waitshelf\nsnap slow\nquit\n", env={"PP_FLIP_SLOW": "1"})
        runs = [ln for ln in self.lines(out, "flip_anim") if self.field(ln, "moves") != "0"]
        self.assertGreater(sum(int(self.field(ln, "stand_ins")) for ln in runs), 0, out)
        self.assertEqual([self.field(ln, "left_out") for ln in runs], ["0"] * len(runs))
        self.go(go + "waitshelf\nsnap fast\nquit\n")
        self.assertEqual(self.pixels("slow"), self.pixels("fast"))

    def test_flip_draws_stand_ins_while_faces_are_not_made(self):
        """R1 held in Flip on a slow device (PP_FLIP_SLOW: each face or stack picture as if it took a whole frame, so
        few are made while carts move): every cart a moving frame shows is drawn, those whose face is not made yet as
        their system's stand-in (its cart with a blank label), in the middle and in the stacks; none is left out
        (flip_anim stand_ins=, split as stand_ins_mid= among the middle three places and stand_ins_side=; left_out=). At
        rest each cart has its own face again: the frame is the same as without the slow jobs."""
        self.cart(("GBA",))
        for i in range(200):
            touch(os.path.join(self.games, "Roms", "gba", "%s Game %03d.gba" % (chr(65 + i * 26 // 200), i)), b"rom")
        settings_file(self.games, "theme=cart\ngame_list=flip\n")
        open_list = "waitall\nwaitbattery\nwaittheme\npress A\nwait\nwaitshelf\n"
        # R1 held until its repeats reach the list's end
        out = self.go(open_list + "down R1\nwaitlog sel=202 of=203\nup R1\nwaitshelf\nsnap held\nquit\n",
                      env={"PP_FLIP_SLOW": "1"})
        runs = [ln for ln in self.lines(out, "flip_anim") if self.field(ln, "moves") != "0"]
        self.assertTrue(runs, out)
        self.assertGreater(sum(int(self.field(ln, "stand_ins")) for ln in runs), 0, runs)
        self.assertGreater(sum(int(self.field(ln, "stand_ins_mid")) for ln in runs), 0, runs)  # among the middle three
        for ln in runs:  # in all: the middle three's and the rest's
            self.assertEqual(int(self.field(ln, "stand_ins")), int(self.field(ln, "stand_ins_mid")) + int(self.field(ln, "stand_ins_side")))
        self.assertEqual([self.field(ln, "left_out") for ln in runs], ["0"] * len(runs))
        # the middle place: each cart without its face as its quick face (its name on its stand-in), none plain
        self.assertGreater(sum(int(self.field(ln, "quick")) for ln in runs), 0, runs)
        self.assertEqual([self.field(ln, "quick_missed") for ln in runs], ["0"] * len(runs))
        self.go(open_list + "press LEFT\nwaitshelf\nsnap last\nquit\n")
        self.assertEqual(self.pixels("held"), self.pixels("last"))

    def test_flip_s_middle_cart_shows_its_label_while_its_face_is_not_made(self):
        """No cart's own face made (PP_FLIP_NO_FACES): the middle cart is drawn as its quick face, its system's stand-in
        with its label put on, the same picture as its own face where that is at the Shelf's size (NES at 720x540): its
        box art, its label scan, its name without either; part way through a move too. The stacks' carts are their
        system's stand-in."""
        self.cart(("NES",))
        names = [f"{chr(68 + i)} Game {i:02d}.nes" for i in range(6)]
        self.games_in("NES", names, art=(0, 3))
        for i in (1, 4):
            self.label("NES", names[i], (300, 200), seed=i)
        settings_file(self.games, "theme=cart\ngame_list=flip\n")
        open_list = "waitall\nwaitbattery\nwaittheme\npress A\nwait\nwaitshelf\n"
        steps = "".join(f"snap c{k}\npress RIGHT\nwaitshelf\n" for k in range(7))
        self.go(open_list + steps + "quit\n")  # the covers made
        self.go(open_list + steps + "quit\n")
        own = {k: self.pixels(f"c{k}") for k in range(7)}
        self.go(open_list + steps + "quit\n", env={"PP_FLIP_NO_FACES": "1"})

        def middle(px):  # the middle cart's columns (the stacks' carts start past them), every row
            return b"".join(px[(y * 720 + 230) * 4:(y * 720 + 490) * 4] for y in range(540))
        for k in range(7):  # Apple, Berry, Cherry, D (box art), E (label scan), F (none), G (box art)
            quick = self.pixels(f"c{k}")
            self.assertEqual(middle(quick), middle(own[k]), k)
            self.assertNotEqual(quick, own[k], k)  # the stacks: stand-ins
        # part way through a move (PP_ABN_FREEZE): the carts turning out of the middle and into it, the same
        part = []
        for env in ({}, {"PP_FLIP_NO_FACES": "1"}):
            self.go(open_list + "press RIGHT\nsnap part\nquit\n", env=dict(env, PP_ABN_FREEZE="0.3"))
            part.append(self.pixels("part"))
        self.assertEqual(middle(part[1]), middle(part[0]))
        self.assertNotEqual(part[1], part[0])

    def test_flip_s_launch_motion_inserts_the_middle_cart(self):
        """A launch from Flip: the middle cart's face goes into the slot (insert), after the game is spawned."""
        self.flip()
        out = self.go("waitall\nwaitbattery\nwaittheme\npress A\nwait\nwaitshelf\npress A\nwaitlog menu_back\nquit\n",
                      env={"FAKE_RA_SLEEP": "0.2"})
        motion = self.lines(out, "shelf_motion")
        self.assertEqual([self.field(ln, "kind") for ln in motion], ["insert"], out)
        self.assertEqual(self.launched(out), ["Apple GBA.gba"])

    def test_the_zoom_runs_its_length_holds_for_its_covers_and_gives_up_at_its_cap(self):
        """Covers already made: the zoom ends once its motion is over (why=ready, at shelf.open.ms at least). Covers
        slow to read (PP_FAKE_COVER_READ_MS): the end frame is held past the motion until they are in. Covers never
        coming (PP_COVERS_HOLD, an empty cache): held to the cap, 600 ms after the press, then the Shelf with default
        labels; the frames logged (open_anim)."""
        self.cart(("NES",))
        home = "waitall\nwaitbattery\nwaittheme\npress A\nwait\nwaitshelf\n"
        out = self.go(home + "quit\n")  # makes the covers
        out = self.go(home + "press B\nwaittheme\npress A\nwait\nwaitshelf\nquit\n")
        opens = self.opens(out, "zoom")
        self.assertEqual([self.field(ln, "why") for ln in opens], ["ready", "ready"], out)
        self.assertEqual([self.field(ln, "landed") for ln in opens], ["1", "1"])  # the landing frame made ahead, not drawn
        # 250 ms and the side carts' 90 ms after it: the clock one refresh in, less half a refresh
        self.assertGreaterEqual(int(self.field(opens[0], "end_ms")), 316)
        self.assertLess(int(self.field(opens[0], "sides_ms")), int(self.field(opens[0], "end_ms")) - 150)
        self.assertEqual(self.field(opens[1], "in_memory"), self.field(opens[1], "on_screen"))  # in memory the second time
        self.assertTrue(self.lines(out, "open_anim"), out)
        # PP_OPEN_CAP_MS: the hold is not cut at the 600 ms cap however slow the host (the cap: below, with no covers).
        out = self.go(home + "quit\n", env={"PP_FAKE_COVER_READ_MS": "300", "PP_HOME_LABELS_OFF": "1", "PP_OPEN_CAP_MS": "60000"})
        z = self.opens(out, "zoom")[0]
        self.assertEqual(self.field(z, "why"), "ready", out)
        self.assertEqual(self.field(z, "in_memory"), "0")
        self.assertGreater(int(self.field(z, "held_ms")), 0)  # the selected cover's read of 300 ms and its cross-fade: past the motion
        self.assertGreaterEqual(int(self.field(z, "label_ms")), 300)
        shutil.rmtree(self.covers)
        out = self.go(home + "quit\n", env={"PP_COVERS_HOLD": "1"})
        z = self.opens(out, "zoom")[0]
        self.assertEqual((self.field(z, "why"), self.field(z, "all_in_ms")), ("cap", "-1"), out)
        self.assertGreaterEqual(int(self.field(z, "end_ms")), 600)

    def test_the_cover_cross_fades_onto_the_growing_cart(self):
        """Covers on the card, none in memory (a new run, the home's carts without labels), read in 40 ms each: the
        selected cover's cross-fade onto the cart begins early in the motion and is over before its end (why=ready);
        the covers on screen are read first (covers_first, the boot's read-ahead waiting) until all are in. Held part
        way (120 ms) the cart shows the cover: not the frame with the covers held back (PP_COVERS_HOLD)."""
        self.cart(("NES",))
        home = "waitall\nwaitbattery\nwaittheme\npress A\nwait\nwaitshelf\n"
        self.go(home + "quit\n")  # makes the covers
        out = self.go(home + "quit\n", env={"PP_FAKE_COVER_READ_MS": "40", "PP_HOME_LABELS_OFF": "1"})
        z = self.opens(out, "zoom")[0]
        self.assertEqual((self.field(z, "why"), self.field(z, "in_memory")), ("ready", "0"), out)
        self.assertLess(int(self.field(z, "label_ms")), 150)
        self.assertLess(int(self.field(z, "label_done_ms")), 250)  # labelled before the motion's end (234 ms in)
        cf = self.lines(out, "covers_first")
        self.assertEqual([ln.split(" covers_first ")[1].split()[0] for ln in cf], ["on", "off"], out)
        self.assertEqual(self.field(cf[1], "why"), "all_in")
        self.go(home + "snap mid\nquit\n", env={"PP_OPEN_FREEZE_MS": "120"})
        shutil.rmtree(self.covers)
        out = self.go("waitall\nwaitbattery\nwaittheme\npress A\nwait\nsnap held\nquit\n",
                      env={"PP_OPEN_FREEZE_MS": "120", "PP_COVERS_HOLD": "1"})
        self.assertNotEqual(self.pixels("mid"), self.pixels("held"))
        self.keep("mid", "shelf-06-open-label")

    @staticmethod
    def tree_of(root):
        """Every file and folder below root with its size and modification time (ns)."""
        out = {}
        for d, dirs, files in os.walk(root):
            for n in dirs + files:
                p = os.path.join(d, n)
                st = os.lstat(p)
                out[os.path.relpath(p, root)] = (st.st_size, st.st_mtime_ns)
        return out

    @linux(LINUX_HELPER)
    def test_the_home_carts_show_the_games_their_lists_open_on(self):
        """home.cart.label = game (Cart): each home cart shows its landing game's label, its cover made for it when
        missing (the games' folders unchanged); with the cache's jobs held (PP_COVERS_HOLD), the plain carts. Back from a
        list moved to its third game, the cart shows that game. Pixel's home (none) is as it was."""
        self.cart(("GBA", "NES"))
        home = "waitall\nwaitbattery\nwaittheme\n"
        out = self.go(home + "snap plain\nquit\n", env={"PP_COVERS_HOLD": "1"})
        self.assertTrue(all(self.field(ln, "result") == "plain" for ln in self.lines(out, "home_label")), out)
        before = self.tree_of(os.path.join(self.games, "Roms"))
        out = self.go(home + "snap labelled\npress A\nwait\nwaitshelf\npress RIGHT\npress RIGHT\nwaitshelf\npress B\n"
                      "waittheme\nsnap moved\nquit\n")
        lines = {self.field(ln, "sys"): self.field(ln, "result") for ln in self.lines(out, "home_label")[:2]}
        self.assertEqual(lines, {"GBA": "label", "NES": "label"}, out)
        self.assertTrue(self.pixels("labelled") != self.pixels("plain"))
        self.assertTrue(self.pixels("moved") != self.pixels("labelled"))
        self.assertEqual(self.tree_of(os.path.join(self.games, "Roms")), before)
        self.keep("labelled", "shelf-07-home-labels")

    @linux(LINUX_HELPER)
    def test_the_home_makes_exactly_its_missing_landing_covers(self):
        """The home's carts ask the cover cache as the Shelf does: on a card without covers, the landing game of each cart
        on screen (GBA, NES) gets its cover made by the media helper, a job each (home=1), in the size folder the Shelf
        reads, and nothing else (no other game's cover, the games' folders unchanged); the carts then show them. Again
        with every cover current: nothing is made or written."""
        self.cart(("GBA", "NES"))
        home = "waitall\nwaitbattery\nwaittheme\n"
        self.go(home + "quit\n", env={"PP_COVERS_HOLD": "1"})  # the systems' folders made
        roms = self.tree_of(os.path.join(self.games, "Roms"))
        out = self.go(home + "quit\n")
        jobs = self.lines(out, "cover_cache")
        self.assertEqual(sorted(os.path.basename(ln.split(" path=")[1]) for ln in jobs), ["Apple GBA.ppc", "Apple NES.ppc"], out)
        self.assertTrue(all(self.field(ln, "home") == "1" and self.field(ln, "result") == "ok" for ln in jobs), out)
        made = sorted(p for p in self.tree_of(self.covers) if p.endswith(".ppc"))
        self.assertEqual(sorted(os.path.basename(p) for p in made), ["Apple GBA.ppc", "Apple NES.ppc"])
        self.assertEqual({self.field(ln, "sys"): self.field(ln, "result") for ln in self.lines(out, "home_label")},
                         {"GBA": "label", "NES": "label"})
        self.assertEqual(self.tree_of(os.path.join(self.games, "Roms")), roms)
        # The Shelf reads the same files: its first visit makes only the other games' covers.
        out = self.go(home + "press A\nwait\nwaitshelf\nquit\n")
        self.assertNotIn("Apple GBA.ppc", "".join(self.lines(out, "cover_cache")))
        before = self.tree_of(self.covers)
        out = self.go(home + "press DOWN\nwaittheme\npress UP\nwaittheme\nsleep 300\nquit\n")
        self.assertEqual(self.lines(out, "cover_cache"), [], out)
        self.assertEqual({k: v for k, v in self.tree_of(self.covers).items() if not k.endswith("opened")},
                         {k: v for k, v in before.items() if not k.endswith("opened")})

    @linux(LINUX_HELPER)
    def test_a_cart_leaving_the_screen_drops_its_job(self):
        """Ten systems with box art, no covers, the helper held back (GATED_HELPER): at the home's first screen the
        selected cart's job is under way and its neighbours' wait (Game Boy Color on its right, Game Gear on its left);
        four or five moves on, the carts that left the screen have their jobs dropped (never made), the one under way is
        made, and the carts now on screen get theirs."""
        systems = ORDER[:10]
        self.cart(systems)
        self.gate()
        out = self.go("waitall\nwaitbattery\nwaitlog host cover_ask\n" + "press RIGHT\nsleep 60\n" * 5 + "snap go\nwaittheme\nquit\n",
                      timeout=90)
        made = {os.path.basename(os.path.dirname(ln.split(" path=")[1])) for ln in self.lines(out, "cover_cache")}
        self.assertIn(systems[0], made, out)  # under way when it left
        self.assertTrue(made.isdisjoint({"GBC", "GG"}), made)  # on the first screen only: dropped
        self.assertTrue({"SNES", "N64"} <= made, made)  # on screen at the end
        self.assertTrue(all(self.field(ln, "home") == "1" for ln in self.lines(out, "cover_cache")))

    def test_the_home_carts_labels_are_asked_for_by_the_draw_that_puts_the_first_screen_up(self):
        """The carts' labels wait for the home's first screen; the draw that puts it up asks for them itself, so they
        come even when that draw is the last one for a while (every picture in before it, nothing else to draw: the
        labels were never asked for and waittheme never ended)."""
        self.cart(("NES",))
        self.go("waitall\nwaitbattery\nwaittheme\npress A\nwait\nwaitshelf\nquit\n")  # makes the covers
        out = self.go("waitall\nwaitbattery\nwaittheme\nquit\n")
        first = self.lines(out, "home_labels_on")
        self.assertEqual(len(first), 1, out)
        self.assertEqual(self.field(first[0], "draws_after_shown"), "0", out)
        self.assertEqual(self.field(self.lines(out, "home_label")[0], "result"), "label", out)

    def test_the_folders_rename_waits_for_the_home_carts_labels(self):
        """0.1.0's Roms/PS and NES at an update: their carts' labels are asked for by those names, so the rename comes after."""
        self.cart(("PS", "NES"))
        self.go("waitall\nwaitbattery\nwaittheme\npress A\nwait\nwaitshelf\npress B\nwait\npress DOWN\npress A\nwait\nwaitshelf\nquit\n")
        roms = os.path.join(self.games, "Roms")
        for key in ("PS", "NES"):
            os.rename(os.path.join(roms, folder_of(key)), os.path.join(roms, "was"))
            os.rename(os.path.join(roms, "was"), os.path.join(roms, key))
        done = os.path.join(self.games, "PaperPlane", "names-done")
        if os.path.exists(done):
            os.remove(done)
        out = self.go("waitlog names_rename\nwaitall\nwaittheme\nquit\n", env={"PP_FAKE_COVER_READ_MS": "400"})
        labels = {self.field(ln, "sys"): self.field(ln, "result") for ln in self.lines(out, "home_label")}
        self.assertEqual(labels, {"PS": "label", "NES": "label"}, out)
        self.assertRegex(out, r" names_rename moved=2 left=0 failed=0 ")
        self.assertLess(out.rindex(" home_label sys="), out.index(" names_rename "), out)
        self.assertEqual(self.lines(out, "cover_fail"), [], out)

    def test_with_the_home_cart_labelled_the_zoom_changes_nothing_on_it(self):
        """The home's cart already shows the landing game's label (read at the home): the zoom's cart is labelled from its
        first frame (no cross-fade: made with its cover in, done at once) and lands on time."""
        self.cart(("NES",))
        home = "waitall\nwaitbattery\nwaittheme\n"
        self.go(home + "press A\nwait\nwaitshelf\nquit\n")  # makes the covers
        out = self.go(home + "press A\nwait\nwaitshelf\nquit\n", env={"PP_FAKE_COVER_READ_MS": "40"})
        self.assertEqual(self.field(self.lines(out, "home_label")[0], "result"), "label", out)
        z = self.opens(out, "zoom")[0]
        self.assertEqual(self.field(z, "why"), "ready", out)
        self.assertGreaterEqual(int(self.field(z, "in_memory")), 1)
        self.assertEqual(self.field(z, "label_done_ms"), self.field(z, "label_ms"))
        self.assertLess(int(self.field(z, "label_ms")), 60)

    def test_a_side_cover_read_after_the_side_carts_screen_fades_in_after_the_landing(self):
        """Covers on the card, none in memory, read in 70 ms each: the last side cover comes in after the side carts'
        screen was made (sides_ms) and before the landing, so the landing frame shows its default label; the Shelf is then
        drawn and fades it in over fade_in_ms (frames go on past the zoom's end), neither drawing it whole nor leaving the
        default label up until something else redraws."""
        self.cart(("NES",))
        home = "waitall\nwaitbattery\nwaittheme\npress A\nwait\nwaitshelf\n"
        self.go(home + "quit\n")  # makes the covers
        late = 0
        for _ in range(3):
            out = self.go(home + "sleep 400\nquit\n", env={"PP_FAKE_COVER_READ_MS": "70", "PP_HOME_LABELS_OFF": "1"})
            z = self.opens(out, "zoom")[0]
            self.assertEqual((self.field(z, "why"), self.field(z, "landed")), ("ready", "1"), out)
            press = int(z.split()[0]) - int(self.field(z, "end_ms"))
            sides, end = int(self.field(z, "sides_ms")), int(self.field(z, "end_ms"))
            reads = [int(ln.split()[0]) - press for ln in self.lines(out, "cover_read")]
            if not any(sides < r < end for r in reads):
                continue  # every cover was in before the side carts' screen: nothing to fade
            late += 1
            # The fade's frames: the zoom's run goes on, or a run of the Shelf's own follows it.
            frames = [int(ln.split()[0]) - press for ln in self.lines(out, "open_anim") + self.lines(out, "shelf_anim")]
            self.assertGreaterEqual(max(frames), end + 100, out)
        self.assertGreater(late, 0)

    def test_a_picture_in_between_the_zoom_s_first_screen_and_its_check_is_drawn(self):
        """The zoom's first frame draws the Shelf without its carts, then looks at what is in: pictures that come in
        between (PP_OPEN_PROBE_WAIT_MS gives them 200 ms there, the slot strips asked for by that drawing) are drawn
        on that screen at a later frame, so the zoom held at 120 ms is as without the wait."""
        self.cart(("GBA",))
        home = "waitall\nwaitbattery\nwaittheme\npress A\nwait\nwaitshelf\n"
        self.go(home + "quit\n")  # makes the covers
        self.go(home + "snap plain\nquit\n", env={"PP_OPEN_FREEZE_MS": "120"})
        self.go(home + "snap waited\nquit\n", env={"PP_OPEN_FREEZE_MS": "120", "PP_OPEN_PROBE_WAIT_MS": "200"})
        self.assertEqual(self.pixels("waited"), self.pixels("plain"))

    def test_a_key_during_the_zoom_ends_it_and_acts(self):
        """Right during the zoom (held part way): the Shelf at once, one game on (2/3), as without the zoom."""
        self.cart(("NES",))
        out = self.go("waitall\nwaitbattery\nwaittheme\npress A\nsnap mid\npress RIGHT\nwaitshelf\nsnap moved\nquit\n",
                      env={"PP_OPEN_FREEZE_MS": "100"})
        self.assertEqual(self.field(self.opens(out, "zoom")[0], "why"), "key")
        out = self.go("waitall\nwaitbattery\nwaittheme\npress A\nwait\nwaitshelf\npress RIGHT\nwaitshelf\nsnap plain\nquit\n")
        self.assertEqual(self.pixels("moved"), self.pixels("plain"))

    # ---- the exit back to the home (shelf.open = zoom: Cart) ----

    def test_the_exit_mirrors_the_zoom(self):
        """B from GBA's Shelf (one game on) back to Cart's home: held at its end (PP_CLOSE_FREEZE_MS 200) the frame is the
        home's own, its cart showing the game left on, made from the cover in memory (no read for it after the exit);
        part way (60 ms), neither the Shelf nor the home. In real time it ends at its length (shelf_close why=ready), its
        frames logged (close_anim, close_frames)."""
        self.cart()
        home = "waitall\nwaitbattery\nwaittheme\n"
        visit = "press A\nwait\nwaitshelf\npress RIGHT\nwaitshelf\nsnap shelf\npress B\nwaittheme\n"
        self.go(home + "press A\nwait\nwaitshelf\nquit\n")  # makes the covers
        out = self.go(home + "snap before\n" + visit + "snap end\npress B\nwaittheme\nsnap home\nquit\n",
                      env={"PP_CLOSE_FREEZE_MS": "200"})
        self.assertEqual(self.pixels("end"), self.pixels("home"))
        self.assertNotEqual(self.pixels("home"), self.pixels("before"))  # the cart shows the game left on
        after = out[out.index(" shelf_close "):]
        self.assertEqual([ln for ln in self.lines(after, "home_label") if self.field(ln, "sys") == "GBA"], [], out)
        self.assertEqual(self.field(self.lines(out, "shelf_close")[0], "why"), "key")
        self.keep("end", "shelf-08-close-end")
        self.go(home + visit + "snap mid\npress B\nwaittheme\nsnap home\nquit\n", env={"PP_CLOSE_FREEZE_MS": "60"})
        self.assertNotEqual(self.pixels("mid"), self.pixels("shelf"))
        self.assertNotEqual(self.pixels("mid"), self.pixels("home"))
        self.keep("mid", "shelf-09-close-mid")
        out = self.go(home + visit + "quit\n")
        close = self.lines(out, "shelf_close")
        self.assertEqual(self.field(close[0], "why"), "ready", out)
        self.assertGreaterEqual(int(self.field(close[0], "end_ms")), 176)  # 200 ms: the clock one refresh in, less half a refresh
        anim = self.lines(out, "close_anim")
        self.assertTrue(anim and int(self.field(anim[0], "frames")) >= 6, out)
        self.assertTrue(self.lines(out, "close_frames"), out)

    def test_a_key_during_the_exit_ends_it_and_acts(self):
        """Right during the exit (held part way): the home at once, moved one system on, as a Right on the home moves it."""
        self.cart(("GBA", "NES", "SNES"))
        home = "waitall\nwaitbattery\nwaittheme\n"
        out = self.go(home + "press A\nwait\nwaitshelf\npress B\nwaittheme\nsnap mid\npress RIGHT\nwaittheme\nsnap moved\n"
                      "press LEFT\nwaittheme\npress RIGHT\nwaittheme\nsnap again\nquit\n", env={"PP_CLOSE_FREEZE_MS": "60"})
        self.assertEqual(self.field(self.lines(out, "shelf_close")[0], "why"), "key", out)
        self.assertNotEqual(self.pixels("moved"), self.pixels("mid"))
        self.assertEqual(self.pixels("moved"), self.pixels("again"))

    # ---- the theme ----

    def test_a_damaged_shelf_item_draws_list_and_preview(self):
        """A pack whose "shelf" item is damaged: the game lists are drawn as List + preview (the theme's view for game
        lists refused, its colours and background kept), as the same theme with view.games = list-preview."""
        out = self.theme(lambda t: t.replace("view.games = shelf", "view.games = list-preview"), tid="shelf-test")
        self.games_in("GBA", ["Alpha.gba", "Beta.gba"])
        self.go("waitall\nwaitbattery\npress A\nwait\nwaitshelf\nwaittheme\nsnap list\nquit\n")
        shutil.rmtree(os.path.join(self.games, "PaperPlane", "themes"))
        shutil.rmtree(out)
        out = self.theme()
        pack = os.path.join(out, "720x540.pack")
        with open(pack, "rb") as fh:
            data = bytearray(fh.read())
        n = struct.unpack_from("<I", data, 8)[0]
        items = {bytes(data[16 + 64 * i:16 + 64 * i + 56]).rstrip(b"\0").decode(): struct.unpack_from("<II", data, 16 + 64 * i + 56)
                 for i in range(n)}
        self.go("waitall\nwaitbattery\npress A\nwait\nwaitshelf\nsnap shelf\nquit\n")
        off, length = items["shelf"]
        data[off + length // 2] ^= 0xFF
        with open(pack, "wb") as fh:
            fh.write(data)
        r = self.go("waitall\nwaitbattery\npress A\nwait\nwaitshelf\nwaittheme\nsnap damaged\nquit\n")
        self.assertNotEqual(self.pixels("shelf"), self.pixels("list"))
        self.assertEqual(self.pixels("damaged"), self.pixels("list"))
        self.assertNotIn("cover_", r)


BGSYS_THEME = os.path.join(HERE, "themes", "bgsys")  # the per-system background test themes: assemble.py --light


class TestBgSystem(Base):
    """Per-system backgrounds (src/features/themebg.h) in the test theme tests/themes/bgsys (assemble.py --light: Game
    Boy Advance, Game Boy, Nintendo, Super Nintendo, PlayStation and Mega Drive have a picture, Super Nintendo another on
    the home, the Settings entry one of its own; the row home view and the Shelf), built for this screen as a community
    theme: the home's cross-fade with a move and its log line, the ring of decoded pictures, Background other than
    Theme."""
    src = None

    @classmethod
    def setUpClass(cls):
        cls.class_tmp = tempfile.mkdtemp(prefix="pp-bgsys-test-")
        subprocess.run([sys.executable, "-I", os.path.join(BGSYS_THEME, "assemble.py"), "--light", "--out", cls.class_tmp],
                       check=True, capture_output=True)
        cls.src = os.path.join(cls.class_tmp, "bgsys-row")

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.class_tmp, ignore_errors=True)

    def setUp(self):
        super().setUp()
        self.assertTrue(os.access(THEMEC, os.X_OK), "run make themec")
        dst = os.path.join(self.games, "PaperPlane", "themes", "bgsys-row")
        shutil.copytree(self.src, dst)
        out = os.path.join(self.games, "PaperPlane", "Cache", "Themes", "bgsys-row")
        subprocess.run([THEMEC, "--size", "720x540", "--stamp", "--copy-texts", dst, out], check=True, capture_output=True)
        for system, ext in SYSTEMS.items():
            touch(os.path.join(self.games, "Roms", folder_of(system), "Game." + ext), b"rom")

    def go(self, script, settings="", env=None):
        settings_file(self.games, "theme=bgsys-row\n" + settings)
        e = {"pp_testlog": "1"}
        e.update(env or {})
        r = self.menu.go(script, env=e, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotIn("runtime error", r.stderr)
        self.assertNotIn("ERROR: AddressSanitizer", r.stderr)
        return r.stdout

    def test_a_move_cross_fades_and_is_logged(self):
        """A move to a system with another picture cross-fades the background with the move: the run's artbook_anim line
        says how many frames mixed and the system faded to; the pictures come from the pack (bg/<n>); the table read
        with the values."""
        out = self.go("waitall\nwaittheme\npress RIGHT\nwaittheme\npress LEFT\nwaittheme\nquit\n")
        self.assertIn(" artbook_file kind=bgsys name=bg/systems ok=1 entries=", out)
        self.assertRegex(out, r" artbook_item kind=bgsys name=bg/\d+ ok=1 bytes=\d+ read_us=\d+ decode_us=\d+")
        runs = re.findall(r" artbook_anim moves=1 .* bg_fade=(\d+) bg_mix_avg_ms=[\d.]+ bg_mix_max_ms=[\d.]+ sys=(\w+)", out)
        self.assertEqual([s for _, s in runs], ["GBC", "GBA"], out)
        self.assertTrue(all(int(n) >= 1 for n, _ in runs), runs)

    def test_cut_draws_no_fade(self):
        """background.change = cut: the same moves, no frame mixed (no bg_fade on their lines)."""
        path = os.path.join(self.games, "PaperPlane", "themes", "bgsys-row", "theme.txt")
        with open(path, "a") as fh:
            fh.write("[theme]\nbackground.change = cut\n")
        out = os.path.join(self.games, "PaperPlane", "Cache", "Themes", "bgsys-row")
        subprocess.run([THEMEC, "--size", "720x540", "--stamp", "--copy-texts", os.path.dirname(path), out], check=True,
                       capture_output=True)
        log = self.go("waitall\nwaittheme\npress RIGHT\nwaittheme\npress LEFT\nwaittheme\nquit\n")
        self.assertIn(" artbook_anim moves=1 ", log)
        self.assertNotIn("bg_fade=", log)

    def test_the_ring_lets_the_oldest_go(self):
        """Round every system and back: the pictures read go past the five held (each read once while held), so the ring
        let the least recently used go and read them again on the way back; the one on show never waited past a move
        (no frame drew without it once it was in)."""
        n = len(SYSTEMS) + 1
        out = self.go("waitall\nwaittheme\n" + "press RIGHT\nwaittheme\n" * n + "press LEFT\nwaittheme\n" * n + "quit\n")
        reads = re.findall(r" artbook_item kind=bgsys name=(bg/\d+) ok=1 ", out)
        self.assertGreater(len(set(reads)), 5, reads)  # more pictures than slots
        self.assertGreater(len(reads), len(set(reads)), reads)  # some read again: let go in between

    def test_background_other_than_theme_drops_them(self):
        """Settings > Background at a palette: no per-system picture is read, on the home or a game list."""
        out = self.go("waitall\nwaittheme\npress RIGHT\nwaittheme\npress LEFT\nwaittheme\npress A\nwait\nwaitshelf\nwaittheme\nquit\n",
                      settings="background=charcoal\n")
        self.assertIn(" artbook_file kind=bgsys name=bg/systems ok=1 ", out)
        self.assertNotIn(" artbook_item kind=bgsys ", out)
        self.assertNotIn("bg_fade=", out)


if __name__ == "__main__":
    unittest.main(verbosity=1)
