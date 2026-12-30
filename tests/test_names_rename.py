#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The one-time rename of 0.1.0's folders and its BIOS files, and the move of the states loose in a system's folder into
their core's (src/features/names_rename.h), through tests/names_rename_check.c: on this
computer's file system, and on macOS on FAT32 and exFAT disk images, whose names have no case.

  python3 -I tests/test_names_rename.py"""
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
from systems_list import chip_systems, system_ext, system_folders  # noqa: E402

FOLDERS, EXT = system_folders(), system_ext()
KEYS = [k for k in chip_systems("h700") if k not in ("AMIGA", "NDS")]  # what 0.1.0 had
MOVED = [k for k in KEYS if k.lower() != FOLDERS[k]]
SOURCES = ["tests/names_rename_check.c"] + ["src/features/%s.c" % n for n in (
    "names_rename", "gamescard", "port_mounts", "resume", "saves_layout", "save_note", "psp_disc")] + [
    "src/core/%s.c" % n for n in ("folders", "listing", "setnames", "systems", "emulators", "log", "chip")] + [
    "src/chip/rk3326/chip_rk3326.c", "src/chip/h700/chip_h700.c",
    "src/chip/a133p/chip_a133p.c"]
INC = ["-Isrc/core", "-Isrc/features", "-Isrc/chip/mainline", "-Isrc/chip/rk3326", "-Isrc/chip/h700", "-Isrc/scrape"]
CUT = 77  # the check program's exit code when PP_RENAME_STOP ended it


def setUpModule():
    global BUILD, BIN
    BIN = os.environ.get("PP_NAMES_BIN")
    BUILD = tempfile.mkdtemp(prefix="pp-names-")
    if not BIN:
        BIN = os.path.join(BUILD, "check")
        subprocess.run(["cc", "-std=gnu11", "-O1", "-g", "-Wall", "-Wextra", "-DPP_HOST", *INC, "-o", BIN, *SOURCES], cwd=ROOT, check=True)


def tearDownModule():
    shutil.rmtree(BUILD)


def write(path, text="x", age=0):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as fh:
        fh.write(text)
    if age:
        t = os.stat(path).st_mtime - age
        os.utime(path, (t, t))


def read(path):
    with open(path) as fh:
        return fh.read()


class Card(unittest.TestCase):
    """GAMES in a folder of this computer."""

    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="pp-names-")
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.addCleanup(lambda: shutil.rmtree(self.g, True))
        self.n = 0
        self.fresh()

    def base(self):
        return os.environ.get("PP_NAMES_BASE") or self.tmp  # a mounted card, say

    def fresh(self):
        self.n += 1
        if self.n > 1:
            shutil.rmtree(self.g)
        self.g = os.path.join(self.base(), "games")
        os.mkdir(self.g)

    def go(self, what, cut=None, **env):
        e = dict(os.environ, PP_CMDLINE=os.path.join(self.tmp, "none"), PAPERPLANE_RUN=self.tmp, **env)
        if cut is not None:
            e["PP_RENAME_STOP"] = str(cut)
        r = subprocess.run([BIN, self.g, what], env=e, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=60)
        self.assertIn(r.returncode, (0, CUT) if cut is not None else (0,), r.stdout)
        return r

    def path(self, *parts):
        return os.path.join(self.g, *parts)

    def put(self, rel, text="x", age=0):
        write(self.path(*rel.split("/")), text, age)

    def names(self, top):
        return sorted(n for n in os.listdir(self.path(top)) if not n.startswith("._")) if os.path.isdir(self.path(top)) else []

    def tree(self):
        out = {}
        for d, _, files in os.walk(self.g):
            for f in files:
                rel = os.path.relpath(os.path.join(d, f), self.g)
                if not f.startswith("._") and rel.split(os.sep)[0] in ("Roms", "Saves", "States", "Bios"):
                    out[rel] = read(os.path.join(d, f))
        return out

    def games(self):
        """{key: [(path below GAMES, save folder, state folder)]} as the lists have them."""
        out = {}
        for line in self.go("list").stdout.splitlines():
            if line.count("\t") == 3:
                key, *paths = line.split("\t")
                out.setdefault(key, []).append(tuple(os.path.relpath(p, self.g) for p in paths))
        return out

    def assert_played(self, keys=None, why=""):
        """Every system's game is listed once and starts with its save and its state."""
        got = self.games()
        for k in keys or self.KEYS:
            self.assertEqual(len(got.get(k, [])), 1, (why, k, got.get(k)))
            rom, saves, states = got[k][0]
            self.assertTrue(rom.endswith("Game." + EXT[k]), (why, rom))
            self.assertEqual(read(self.path(states, "Game.state.auto")), "state " + k, (why, k))
            if k != "PSP":
                self.assertEqual(read(self.path(saves, "Game.srm")), "save " + k, (why, k))


class TestRename(Card):
    KEYS = KEYS

    def old_card(self, keys=None):
        """As 0.1.0 leaves it: a folder for every system, a game with a save and a state in each of keys."""
        keys = keys or self.KEYS
        for k in self.KEYS:
            os.makedirs(self.path("Roms", k))
        for k in keys:
            self.put("Roms/%s/Game.%s" % (k, EXT[k]), "game " + k)
            self.put("States/%s/Game.state.auto" % k, "state " + k)
            if k != "PSP":
                self.put("Saves/%s/Game.srm" % k, "save " + k)
        self.put("Saves/PSP/SAVEDATA/ULUS10041S0/DATA.BIN", "save PSP")

    def assert_done(self, why=""):
        own = sorted(FOLDERS[k] for k in self.KEYS)
        self.assertEqual(self.names("Roms"), own, why)
        self.assertEqual(self.names("States"), own, why)
        for k in self.KEYS:
            if k != "PORTS":
                self.assertFalse([n for n in self.names("States/" + FOLDERS[k]) if ".state" in n], (why, k))
        self.assertEqual(self.names("Saves"), sorted(["PSP"] + [f for f in own if f != "psp"]), why)
        self.assertTrue(os.path.exists(self.path("PaperPlane", "names-done")), why)
        self.assertEqual(self.go("due").stdout, "0\n", why)

    def test_a_card_of_the_version_before(self):
        self.old_card()
        os.mkdir(self.path("PaperPlane"))
        self.assert_played(why="before")
        self.assertEqual(self.go("due").stdout, "1\n")
        self.assert_played(why="asked for, not done")
        self.go("run")
        self.assert_done()
        self.assert_played(why="after")

    def test_the_power_goes_at_any_step(self):
        cut, after = 0, None
        while after != 0:
            self.fresh()
            self.old_card()
            os.mkdir(self.path("PaperPlane"))
            after = self.go("run", cut=cut).returncode
            self.assert_played(why="cut at %d" % cut)
            self.go("run")
            self.assert_done("cut at %d" % cut)
            self.assert_played(why="cut at %d, finished" % cut)
            cut += 1
        self.assertGreater(cut, 3 * len(self.KEYS))

    def test_a_game_played_between_two_starts_keeps_its_folder(self):
        """A half renamed card on which every game is started: no folder is made that hides a save."""
        for cut in range(0, 3 * len(self.KEYS), max(1, len(self.KEYS) // 5)):
            self.fresh()
            self.old_card()
            os.mkdir(self.path("PaperPlane"))
            self.go("run", cut=cut)
            self.games()  # makes each game's folders, as a launch does
            self.games()
            self.assert_played(why="cut at %d" % cut)

    def test_both_names(self):
        """What does not clash is moved; a game with a file on both sides stays whole on both, with its pictures."""
        os.mkdir(self.path("PaperPlane"))
        for rel in ("Alone.cue", "Alone.bin", "Both.cue", "Both (Track 1).bin", "boxart/Alone.png", "boxart/Both.png", "Sub/Deep.cue"):
            self.put("Roms/PS/" + rel, "old " + rel)
        for rel in ("Both.cue", "New.cue", "boxart/New.png", "Sub/Other.cue"):
            self.put("Roms/psx/" + rel, "new " + rel)
        self.put("Saves/PS/Alone.srm", "old alone")
        self.put("Saves/PS/Both.srm", "old both", age=1000)
        self.put("Saves/PS/Both.rtc", "old clock")
        self.put("Saves/psx/Both.srm", "new both")
        self.put("States/DC/Game.state1", "old 1")
        self.put("States/DC/Game.state.auto", "old auto")
        self.put("States/dreamcast/Game.state", "new")
        before = sorted(self.tree().values())
        self.go("run")
        self.assertEqual(sorted(self.tree().values()), before, "nothing lost, nothing written over")
        t = self.tree()
        self.assertEqual({k for k in t if k.startswith("Roms/PS/")}, {"Roms/PS/" + r for r in ("Both.cue", "Both (Track 1).bin", "boxart/Both.png")})
        self.assertEqual(t["Roms/psx/Both.cue"], "new Both.cue")
        self.assertEqual({k for k in t if k.startswith("Saves/PS/")}, {"Saves/PS/Both.srm", "Saves/PS/Both.rtc"})
        self.assertEqual(self.names("States"), ["dreamcast"])
        self.assertEqual(len(self.games()["PS"]), 5, "a game in two folders is listed twice")
        self.assertEqual(self.go("due").stdout, "0\n", "nothing more can move")
        for rom, saves, _ in self.games()["PS"]:
            if "Both" in rom:
                self.assertEqual(read(self.path(saves, "Both.srm")), "new both", "the newer one")
        self.put("Saves/psx/Both.srm", "new both", age=5000)
        for rom, saves, _ in self.games()["PS"]:
            if "Both" in rom:
                self.assertEqual(read(self.path(saves, "Both.srm")), "old both", "the newer one, on the other side")

    def test_the_saves_of_nextui_stay(self):
        """Its folders of saves have our old names: the .sav files and their clocks never move; what is ours in between does."""
        self.put("Saves/PS/Theirs.cue.sav", "sav")
        self.put("Saves/PS/Theirs.cue.rtc", "clock")
        self.put("Saves/MD/Game.md.sav", "sav")
        os.mkdir(self.path("PaperPlane"))
        before = self.tree()
        self.assertEqual(self.go("due").stdout, "0\n")
        self.go("run")
        self.assertEqual(self.tree(), before)
        self.assertEqual(self.names("Saves"), ["MD", "PS"])
        os.unlink(self.path("PaperPlane", "names-done"))
        self.put("Roms/PS/Ours.cue")
        self.put("Saves/PS/Ours.srm", "ours")
        self.put("Saves/PS/Ours.rtc", "our clock")
        for cut in range(4):
            self.go("run", cut=cut)
        self.go("run")
        self.assertEqual(self.names("Saves/PS"), ["Theirs.cue.rtc", "Theirs.cue.sav"])
        self.assertEqual(self.names("Saves/psx"), ["Ours.rtc", "Ours.srm"])
        self.assertEqual(self.go("due").stdout, "0\n")
        self.assertEqual([p for p in self.games()["PS"]], [("Roms/psx/Ours.cue", "Saves/psx", "States/psx/PCSX-ReARMed")])

    def test_a_device_with_the_old_names_goes_on_syncing(self):
        """After the rename here, saves of a device that still has 0.1.0 arrive under its names: the newer one is played, also with
        NextUI's files beside it."""
        self.put("PaperPlane/names-done", "")
        for game in ("Two", "Three", "Four"):
            self.put("Roms/psx/%s.cue" % game)
        self.put("Saves/psx/Two.srm", "older", age=1000)
        self.put("Saves/psx/Four.srm", "newer")
        self.put("Saves/PS/Two.srm", "newer")
        self.put("Saves/PS/Three.srm", "new")
        self.put("Saves/PS/Four.srm", "older", age=1000)
        for theirs in (False, True):
            if theirs:
                self.put("Saves/PS/Two.cue.sav", "NextUI's")
                self.put("Saves/PS/Four.cue.sav", "NextUI's")
            played = {os.path.basename(rom): read(self.path(saves, os.path.basename(rom).replace(".cue", ".srm"))) for rom, saves, _ in self.games()["PS"]}
            self.assertEqual(played, {"Two.cue": "newer", "Three.cue": "new", "Four.cue": "newer"})
            self.assertEqual(self.go("due").stdout, "0\n")

    def test_each_folder_keeps_its_gamelist(self):
        for d in ("SMS", "mastersystem"):
            self.put("Roms/%s/gamelist.xml" % d, d)
            self.put("Roms/%s/%s.sms" % (d, d), d)
        before = self.tree()
        self.go("run")
        self.assertEqual(self.tree(), before)

    def test_an_empty_folder_in_the_way(self):
        self.put("Roms/PS/A.cue")
        os.mkdir(self.path("Roms", "psx"))
        self.put("Roms/psx2/B.cue")
        os.mkdir(self.path("Roms", "SMS"))
        self.put("Roms/mastersystem/C.sms")
        self.go("run")
        self.assertEqual(self.names("Roms"), ["mastersystem", "psx", "psx2"])
        self.assertEqual(self.names("Roms/psx"), ["A.cue"])

    def test_not_in_an_updates_first_start(self):
        self.old_card(["PS", "GBA"])
        words = os.path.join(self.tmp, "cmdline")
        for w in ("trial", "fallback"):
            write(words, "root=/dev/mmcblk0p4 pp_bc=%s panic=5\n" % w)
            r = subprocess.run([BIN, self.g, "due"], env=dict(os.environ, PP_CMDLINE=words), stdout=subprocess.PIPE, text=True)
            self.assertEqual(r.stdout, "0\n", w)
        self.assert_played(["PS", "GBA"])
        write(words, "root=/dev/mmcblk0p4 pp_testlog=1\n")
        r = subprocess.run([BIN, self.g, "due"], env=dict(os.environ, PP_CMDLINE=words), stdout=subprocess.PIPE, text=True)
        self.assertEqual(r.stdout, "1\n")

    def test_a_new_card_and_saves_without_an_old_folder_in_roms(self):
        for f in FOLDERS.values():
            os.makedirs(self.path("Roms", f))
        os.mkdir(self.path("PaperPlane"))
        self.assertEqual(self.go("due").stdout, "0\n")
        self.assertTrue(os.path.exists(self.path("PaperPlane", "names-done")))
        os.unlink(self.path("PaperPlane", "names-done"))
        self.put("Saves/PS/Game.srm", "save")
        self.assertEqual(self.go("due").stdout, "1\n")
        self.go("run")
        self.assertEqual(self.names("Saves"), ["psx"])
        self.assertEqual(self.go("due").stdout, "0\n")

    def test_retroarchs_settings_for_a_folder(self):
        self.old_card(["PS"])
        self.put("PaperPlane/retroarch/config/PCSX-ReARMed/PS.opt", "options")
        self.put("PaperPlane/retroarch/config/PCSX-ReARMed/Game.cfg", "a game's")
        self.put("PaperPlane/retroarch/remaps/PCSX-ReARMed/PS.rmp", "remap")
        self.go("run")
        self.assertEqual(self.names("PaperPlane/retroarch/config/PCSX-ReARMed"), ["Game.cfg", "psx.opt"])
        self.assertEqual(self.names("PaperPlane/retroarch/remaps/PCSX-ReARMed"), ["psx.rmp"])

    # ---- Bios ----

    BIOS = {"SEGACD": {"bios_CD_U.bin": "u", "bios_CD_J.bin": "j", "fbneo/hiscore.dat": "scores"}, "PS": {"scph5501.bin": "ps"},
            "NEOGEO": {"neogeo.zip": "neo", "fbneo/hiscore.dat": "scores", "fbneo/samples/x.zip": "x"},
            "DC": {"dc/dc_boot.bin": "boot", "dc/dc_nvmem.bin": "flash", "dc/data/x": "x", "dc_boot.bin": "never read by 0.1.0"}}

    def old_bios(self):
        for k, files in self.BIOS.items():
            for rel, text in files.items():
                self.put("Bios/%s/%s" % (k, rel), text)
        self.put("Bios/fbneo/hiscore.dat", "scores")
        self.put("Bios/syscard3.pce", "pce")
        os.makedirs(self.path("Bios", "GB"))  # empty

    def assert_bios(self, why=""):
        """Every system's files are in the one folder its core gets, Dreamcast's in the dc/ of it."""
        got = dict(line.split("\t") for line in self.go("bios").stdout.splitlines() if line.count("\t") == 1)
        for k, files in self.BIOS.items():
            for rel, text in files.items():
                if text != "never read by 0.1.0":
                    self.assertEqual(read(os.path.join(got[k], *rel.split("/"))), text, (why, k, rel, got[k]))
        self.assertTrue(os.path.isfile(os.path.join(got["PCE"], "syscard3.pce")), why)
        self.assertEqual(got["GB"], self.path("Bios"), why)
        return got

    def test_bios_files_go_to_bios_itself(self):
        self.old_bios()
        os.mkdir(self.path("PaperPlane"))
        got = self.assert_bios("before")
        self.assertEqual({k for k, d in got.items() if d != self.path("Bios") and k != "PSP"}, set(self.BIOS))
        self.assertEqual(self.go("due").stdout, "1\n")
        self.go("run")
        got = self.assert_bios("after")
        self.assertEqual({d for k, d in got.items() if k != "PSP"}, {self.path("Bios")})
        self.assertEqual(self.names("Bios"), ["GB", "bios_CD_J.bin", "bios_CD_U.bin", "dc", "dc_boot.bin", "fbneo", "neogeo.zip",
                                              "scph5501.bin", "syscard3.pce"])
        self.assertEqual(self.go("due").stdout, "0\n")

    def test_the_amigas_folder_in_bios_stays(self):
        """Its files are in Bios/amiga, or in Bios itself while that folder has none."""
        def folder():
            return dict(line.split("\t") for line in self.go("bios").stdout.splitlines() if line.count("\t") == 1)["AMIGA"]
        self.put("Bios/kick34005.A500", "in Bios")
        os.makedirs(self.path("Bios", "amiga"))
        self.assertEqual(folder(), self.path("Bios"))
        self.put("Bios/amiga/kick34005.A500", "kick")
        self.assertEqual(self.go("due").stdout, "0\n")
        self.go("run")
        self.assertEqual(folder(), self.path("Bios", "amiga"))
        self.assertEqual(read(self.path("Bios", "amiga", "kick34005.A500")), "kick")
        self.assertEqual(read(self.path("Bios", "kick34005.A500")), "in Bios")

    def test_the_power_goes_while_bios_files_move(self):
        cut, after = 0, None
        while after != 0:
            self.fresh()
            self.old_bios()
            os.mkdir(self.path("PaperPlane"))
            after = self.go("run", cut=cut).returncode
            if cut % 2:
                self.go("run")
                self.assertEqual(self.go("due").stdout, "0\n", cut)
            self.assert_bios("cut at %d" % cut)
            self.go("run")
            self.assertFalse([n for n in self.names("Bios") if "pp-rename" in n or n in self.BIOS], cut)
            cut += 1
        self.assertGreater(cut, 12)

    def test_another_file_of_that_name_in_bios(self):
        """The folder stays whole and in use, with what is only in it; a computer's hidden files don't count."""
        self.put("Bios/SEGACD/bios_CD_U.bin", "u")
        self.put("Bios/SEGACD/bios_CD_J.bin", "j")
        self.put("Bios/bios_CD_U.bin", "U")
        self.put("Bios/DC/dc/dc_boot.bin", "boot")
        self.put("Bios/PS/scph5501.bin", "ps")
        self.put("Bios/PS/.DS_Store", "ps")
        self.put("Bios/.DS_Store", "bios")
        r = self.go("run")
        self.assertIn("Bios/SEGACD: ", r.stdout)
        got = dict(line.split("\t") for line in self.go("bios").stdout.splitlines() if line.count("\t") == 1)
        self.assertEqual((got["SEGACD"], got["DC"], got["PS"]), (self.path("Bios", "SEGACD"), self.path("Bios"), self.path("Bios")))
        self.assertEqual(self.names("Bios/SEGACD"), ["bios_CD_J.bin", "bios_CD_U.bin"])
        self.assertEqual(read(self.path("Bios", "bios_CD_U.bin")), "U")
        self.assertEqual(read(self.path("Bios", ".DS_Store")), "bios")
        self.assertNotIn("PS", self.names("Bios"))
        self.assertEqual(self.go("due").stdout.splitlines()[-1], "0")

    def test_a_file_put_in_bios_after_the_power_went(self):
        self.put("Bios/SEGACD.pp-rename/bios_CD_U.bin", "u")
        self.put("Bios/SEGACD.pp-rename/bios_CD_J.bin", "j")
        self.put("Bios/bios_CD_U.bin", "U")
        for _ in range(2):
            got = dict(line.split("\t") for line in self.go("bios").stdout.splitlines() if line.count("\t") == 1)
            self.assertEqual(got["SEGACD"], self.path("Bios"))
            self.assertEqual(self.names("Bios"), ["SEGACD.pp-rename", "bios_CD_J.bin", "bios_CD_U.bin"])
            self.assertEqual(read(self.path("Bios", "bios_CD_U.bin")), "U")
            self.assertEqual(self.go("due").stdout, "0\n")

    # ---- states ----

    STATES = ("Game.state", "Game.state1", "Game.state12.png", "Game.state.auto", "Game.state.auto.png", "Game.state.auto.bak",
              "Game (USA) v1.1.state3", "Foo.state of play.state")
    NOT_STATES = ("Game.txt", "Game.stateful", ".hidden.state", "Game.replay", "Folder.state/x", "mGBA/Game.state", "arqGBA/Game.state.auto")

    def loose_card(self):
        """As 0.2.0 leaves it: its names, and the states of every core in the system's folder."""
        self.put("PaperPlane/names-done", "")
        for f in FOLDERS.values():
            os.makedirs(self.path("Roms", f), exist_ok=True)
        self.put("Roms/gba/Game.gba")
        for n in self.STATES + self.NOT_STATES:
            self.put("States/gba/" + n, "gba " + n)
        for n in ("Game.state", "Game.state.auto"):
            self.put("States/psx/" + n, "psx " + n)
            self.put("States/sgb/" + n, "sgb " + n)

    def assert_moved(self, why=""):
        want = {"States/gba/" + n: "gba " + n for n in self.NOT_STATES}
        want.update({"States/gba/gpSP/" + n: "gba " + n for n in self.STATES})
        for folder, core in (("psx", "PCSX-ReARMed"), ("sgb", "mGBA")):
            want.update({"States/%s/%s/%s" % (folder, core, n): folder + " " + n for n in ("Game.state", "Game.state.auto")})
        self.assertEqual({k: v for k, v in self.tree().items() if k.startswith("States/")}, want, why)
        self.assertEqual(self.go("due").stdout, "0\n", why)

    def test_the_states_go_into_their_cores_folder(self):
        self.loose_card()
        self.assertEqual(self.games()["GBA"][0][2], "States/gba")
        self.assertEqual(self.go("due").stdout, "1\n")
        self.go("run")
        self.assert_moved()
        self.assertEqual(self.games()["GBA"][0][2], "States/gba/gpSP")
        before = self.tree()
        self.go("run")
        self.assertEqual(self.tree(), before)

    def test_the_power_goes_while_the_states_move(self):
        cut, after = 0, None
        while after != 0:
            self.fresh()
            self.loose_card()
            before = sorted(self.tree().values())
            after = self.go("run", cut=cut).returncode
            self.assertEqual(sorted(self.tree().values()), before, cut)
            where = self.games()["GBA"][0][2]
            self.assertIn("Game.state", " ".join(self.names(where)), cut)
            self.go("run")
            self.assert_moved("cut at %d" % cut)
            cut += 1
        self.assertGreater(cut, len(self.STATES) + 4)

    def test_a_state_in_both_places(self):
        """The game's stay, all of them, and the newer side is played; every other game's move. A kept copy holds nothing."""
        self.put("PaperPlane/names-done", "")
        for g in ("Both", "Both 2", "Alone"):
            self.put("Roms/gba/%s.gba" % g)
        self.put("States/gba/Both.state.auto", "loose")
        self.put("States/gba/Both.state1", "loose 1")
        self.put("States/gba/Both 2.state1", "another game")
        self.put("States/gba/Alone.state1", "alone")
        self.put("States/gba/Alone.state.auto.bak", "loose kept")
        self.put("States/gba/gpSP/Both.state.auto", "own", age=1000)
        self.put("States/gba/gpSP/Alone.state.auto.bak", "own kept")
        before = sorted(self.tree().values())
        self.go("run")
        self.assertEqual(sorted(self.tree().values()), before)
        self.assertEqual(self.names("States/gba"), ["Alone.state.auto.bak", "Both.state.auto", "Both.state1", "gpSP"])
        self.assertEqual(self.names("States/gba/gpSP"), ["Alone.state.auto.bak", "Alone.state1", "Both 2.state1", "Both.state.auto"])
        self.assertEqual(self.go("due").stdout, "0\n")
        where = lambda: {os.path.basename(rom): states for rom, _, states in self.games()["GBA"]}
        self.assertEqual(where(), {"Both.gba": "States/gba", "Both 2.gba": "States/gba/gpSP", "Alone.gba": "States/gba/gpSP"})
        self.put("States/gba/gpSP/Both.state.auto", "own")
        self.put("States/gba/Both.state.auto", "loose", age=1000)
        self.put("States/gba/Both.state1", "loose 1", age=1000)
        self.assertEqual(where()["Both.gba"], "States/gba/gpSP")

    def test_old_names_and_states_together(self):
        """0.1.0's folder with states already in both newer places: whatever the order, each file is in one place."""
        for cut in (*range(9), None):
            self.fresh()
            self.put("PaperPlane/names-done", "")
            self.put("Roms/PS/Game.cue")
            self.put("States/PS/Game.state1", "oldest 1")
            self.put("States/PS/Alone.state", "oldest")
            self.put("States/PS/Taken.state", "oldest")
            self.put("States/psx/Game.state2", "loose 2")
            self.put("States/psx/PCSX-ReARMed/Game.state3", "own 3")
            self.put("States/psx/PCSX-ReARMed/Taken.state", "own")
            before = sorted(self.tree().values())
            self.go("run", cut=cut)
            self.go("run")
            self.assertEqual(sorted(self.tree().values()), before, cut)
            self.assertEqual(self.names("States/psx/PCSX-ReARMed"), ["Alone.state", "Game.state1", "Game.state2", "Game.state3", "Taken.state"], cut)
            self.assertEqual((self.names("States/PS"), self.names("States/psx")), (["Taken.state"], ["PCSX-ReARMed"]), cut)
            self.assertEqual(self.go("due").stdout, "0\n", cut)

    def test_a_state_sent_later_by_an_older_version(self):
        self.loose_card()
        self.go("run")
        self.put("PaperPlane/sync/enabled", "1\n")
        self.put("States/gba/New.state.auto", "sent")
        self.put("Roms/gba/New.gba")
        self.assertEqual(self.go("due").stdout, "0\n", "Syncthing is on")
        self.assertEqual({os.path.basename(rom): states for rom, _, states in self.games()["GBA"]},
                         {"Game.gba": "States/gba/gpSP", "New.gba": "States/gba"})
        self.put("PaperPlane/sync/enabled", "0\n")
        self.assertEqual(self.go("due").stdout, "1\n")
        self.go("run")
        self.assertEqual(read(self.path("States", "gba", "gpSP", "New.state.auto")), "sent")

    def test_the_states_stay_in_an_updates_first_start_and_while_syncthing_is_on(self):
        self.loose_card()
        before = self.tree()
        write(os.path.join(self.tmp, "none"), "root=/dev/mmcblk0p4 pp_bc=trial panic=5\n")
        self.go("run")
        os.unlink(os.path.join(self.tmp, "none"))
        self.put("PaperPlane/sync/enabled", "1\n")
        self.go("run")
        self.put("PaperPlane/sync/enabled", "0\n")
        self.go("run", PP_TEST_SWITCH_ON="1")
        self.assertEqual(self.tree(), before)

    def test_a_file_in_the_folders_place(self):
        self.put("PaperPlane/names-done", "")
        self.put("States/gba/gpSP", "a file")
        self.put("States/gba/Game.state", "state")
        before = self.tree()
        self.assertEqual(self.go("due").stdout, "0\n")
        self.go("run")
        self.assertEqual(self.tree(), before)

    # ---- Syncthing ----

    def test_nothing_moves_while_syncthing_is_on(self):
        self.old_card()
        self.old_bios()
        self.put("PaperPlane/sync/enabled", "1\n")
        before = self.tree()
        self.assertEqual(self.go("due").stdout, "0\n")
        self.go("run")
        self.assertEqual(self.tree(), before)
        self.assertFalse(os.path.exists(self.path("PaperPlane", "names-done")))
        self.assert_played()
        self.assert_bios()
        self.put("PaperPlane/sync/enabled", "0\n")
        self.go("run", PP_TEST_SWITCH_ON="1")
        self.assertEqual(self.tree(), before, "turned on at the last moment")
        self.assertFalse(os.path.exists(self.path("PaperPlane", "names-done")))
        self.put("PaperPlane/sync/enabled", "0\n")
        self.go("run")
        self.assert_done()
        self.assert_played()

    def test_a_shared_folder_that_is_merged_stops(self):
        """Its marker keeps its name with a folder that is renamed whole; with files going one by one it goes first."""
        for cut in (*range(5), None):
            self.fresh()
            self.put("Saves/PS/.stfolder/x")
            self.put("Saves/PS/Both.srm", "old")
            self.put("Saves/PS/Alone.srm")
            self.put("Saves/psx/Both.srm", "new")
            self.put("Saves/DC/.stfolder/x")
            self.put("Saves/DC/Game.A1.bin")
            self.go("run", cut=cut)
            if not os.path.exists(self.path("Saves", "PS", "Alone.srm")):
                self.assertFalse(os.path.exists(self.path("Saves", "PS", ".stfolder")), cut)
            if cut is None:
                self.assertEqual(self.names("Saves/PS"), ["Both.srm"])
                self.assertEqual(self.names("Saves/dreamcast"), [".stfolder", "Game.A1.bin"])
                self.assertFalse(os.path.exists(self.path("Saves", "psx", ".stfolder")))

    # ---- a games card in the second slot ----

    def games_card(self):
        if self.base() != self.tmp:
            self.skipTest("a link stands for a mount, and FAT and exFAT have none")
        s = bytearray(512)
        s[510:] = b"\x55\xaa"
        s[3:11] = b"EXFAT   "
        s[100:104] = struct.pack("<I", 0x1234ABCD)
        dev = os.path.join(self.tmp, "mmcblk1")
        with open(dev, "wb") as fh:
            fh.write(bytes(s))
        card = os.path.join(self.base(), "card%d" % self.n)
        shutil.rmtree(card, True)
        os.mkdir(card)
        self.env = {"PP_GAMESCARD_DEV": dev, "PP_GAMESCARD_DIR": card, "PP_GAMESCARD_WAIT_MS": "0"}
        return card

    def card_tree(self, card):
        return sorted(os.path.relpath(os.path.join(d, n), card) for d, ds, fs in os.walk(card) for n in ds + fs)

    def test_a_copy_of_our_own_card_is_renamed_there(self):
        card = self.games_card()
        for k in ("PS", "GBA"):
            write(os.path.join(card, "Roms", k, "Game." + EXT[k]))
            write(os.path.join(card, "Saves", k, "Game.srm"), "save " + k)
        write(os.path.join(card, "Bios", "PS", "scph5501.bin"))
        write(os.path.join(card, "PaperPlane", "retroarch-append.cfg"))
        self.go("run", **self.env)
        self.assertEqual(os.listdir(os.path.join(card, "Bios")), ["scph5501.bin"])
        for top in ("Roms", "Saves"):
            self.assertEqual(sorted(os.listdir(os.path.join(card, top))), ["GBA", "psx"], "a name found in either case stays")
        self.assertFalse(os.path.exists(os.path.join(card, "PaperPlane", "names-done")))
        r = self.go("due", **self.env)
        self.assertTrue(r.stdout.endswith("0\n"))

    def test_the_states_on_a_games_card(self):
        """Those of our own card's copy move; another system's stay, and a game goes on using them."""
        for ours in (True, False):
            with self.subTest(ours=ours):
                card = self.games_card()
                write(os.path.join(card, "Roms", "gba", "Game.gba"))
                write(os.path.join(card, "States", "gba", "Game.state"), "slot")
                if ours:
                    write(os.path.join(card, "PaperPlane", "retroarch-append.cfg"))
                self.assertTrue(self.go("due", **self.env).stdout.endswith("%d\n" % ours))
                self.go("run", **self.env)
                self.assertEqual(os.listdir(os.path.join(card, "States", "gba")), ["gpSP"] if ours else ["Game.state"])
                self.assertTrue(self.go("due", **self.env).stdout.endswith("0\n"))

    def test_another_systems_card_is_never_changed(self):
        """Ours without the menu's own files; MinUI's and NextUI's, whose folders may be only the tag, with Saves/<tag>;
        muOS's with saves of our own beside it."""
        for tops in (("Roms/PS/Game.cue", "Saves/PS/Game.cue.sav", "Roms/GBA/Game.gba", "Saves/GBA/Game.gba.sav", "Saves/MD/x.sav", "Roms/MD/x.md"),
                     ("Roms/PS/Game.cue", "Saves/PS/Game.srm", "States/PS/Game.state", "Bios/PS/scph5501.bin"),
                     ("Roms/GBA/Game.gba", "Saves/gba/Game.srm", "States/gba/Game.state", "MUOS/save/file/gpSP/Game.srm", "Roms/PS1/Game.cue")):
            with self.subTest(tops=tops):
                card = self.games_card()
                for rel in tops:
                    write(os.path.join(card, *rel.split("/")), rel)
                before = self.card_tree(card)
                self.go("run", **self.env)
                after = self.card_tree(card)
                self.assertEqual([p for p in after if p not in ("Saves", "States", "Screenshots")],
                                 [p for p in before if p not in ("Saves", "States", "Screenshots")])


@unittest.skipUnless(sys.platform == "darwin", "disk images are made with macOS's hdiutil")
class OnImage:
    FS, SIZE = None, None
    KEYS = ["GBA", "PS", "SG1000", "DC", "PSP", "PORTS"]  # both kinds of name: every folder made there takes its time

    @classmethod
    def setUpClass(cls):
        cls.img = tempfile.mkdtemp(prefix="pp-names-img-")
        cls.mnt = os.path.join(cls.img, "mnt")
        os.mkdir(cls.mnt)
        dmg = os.path.join(cls.img, "card.dmg")
        subprocess.run(["hdiutil", "create", "-quiet", "-size", cls.SIZE, "-fs", cls.FS, "-volname", "PPNAMES", "-layout", "NONE", dmg], check=True)
        subprocess.run(["hdiutil", "attach", "-quiet", "-nobrowse", "-mountpoint", cls.mnt, dmg], check=True)

    @classmethod
    def tearDownClass(cls):
        subprocess.run(["hdiutil", "detach", "-quiet", "-force", cls.mnt], check=True)
        shutil.rmtree(cls.img)

    def base(self):
        return self.mnt

    def setUp(self):
        super().setUp()
        self.addCleanup(lambda: [shutil.rmtree(os.path.join(self.mnt, n), True) for n in os.listdir(self.mnt) if n.startswith(("games", "card"))])



class TestRenameFat(OnImage, TestRename):
    FS, SIZE = "MS-DOS FAT32", "40m"


class TestRenameExfat(OnImage, TestRename):
    FS, SIZE = "ExFAT", "40m"


if __name__ == "__main__":
    unittest.main()
