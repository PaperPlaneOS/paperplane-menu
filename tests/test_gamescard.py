#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""What the menu makes of a card in the second slot (src/features/gamescard.h), through tests/gamescard_host.c: which cards
are used, asked about or left alone, whose folders they get, and what was chosen for them.

  python3 -I tests/test_gamescard.py"""
import errno
import os
import re
import shlex
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
from systems_list import chip_systems, system_folders  # noqa: E402

FOLDERS = [system_folders()[k] for k in chip_systems("h700")]
SOURCES = ["tests/gamescard_host.c"] + ["src/features/%s.c" % n for n in (
    "names_rename", "gamescard", "port_mounts", "resume", "saves_layout", "save_note", "psp_disc")] + [
    "src/core/%s.c" % n for n in ("folders", "listing", "setnames", "systems", "emulators", "log", "chip")] + [
    "src/chip/rk3326/chip_rk3326.c", "src/chip/h700/chip_h700.c",
    "src/chip/a133p/chip_a133p.c"]
INC = ["-Isrc/core", "-Isrc/features", "-Isrc/chip/mainline", "-Isrc/chip/rk3326", "-Isrc/chip/h700", "-Isrc/scrape"]
CUT = 77  # the program's exit code when PP_FAKE_GAMESCARD_CUT ended it
OURS = ("Roms", "Saves", "States", "Screenshots")
NONE, REMOVED, UNREADABLE, READ_ONLY = range(4)
SERIAL, GB = 0x1234ABCD, 1 << 30

MAC = (".Spotlight-V100/x", ".fseventsd/no_log", ".Trashes/", "._.Trashes", ".DS_Store", "System Volume Information/IndexerVolumeGuid")
ARKOS = ("snes/Game.sfc", "snes/Game.srm", "snes/Game.state", "snes/Game.state.auto", "gba/Other.gba", "gba/images/Other.png", "psx/",
         "genesis/", "bios/scph5501.bin", "themes/x/theme.xml", "tools/PortMaster/PortMaster.sh", "ports/Quake.sh", "bgmusic/", "movies/",
         "3do/", "bezels/", "backup/a.zip")


def setUpModule():
    global BUILD, BIN
    BUILD = tempfile.mkdtemp(prefix="pp-gc-")
    BIN = os.path.join(BUILD, "check")
    subprocess.run(["cc", "-std=gnu11", "-O1", "-g", "-Wall", "-Wextra", "-DPP_HOST", *INC, "-o", BIN, *SOURCES], cwd=ROOT, check=True)


def tearDownModule():
    shutil.rmtree(BUILD)


def sector(serial=SERIAL, size=32 * GB, fs="exfat", dirty=False):
    s = bytearray(512)
    s[510:] = b"\x55\xaa"
    if fs == "exfat":
        s[3:11] = b"EXFAT   "
        s[72:80] = struct.pack("<Q", size >> 9)
        s[100:104] = struct.pack("<I", serial)
        s[106] = 2 if dirty else 0
        s[108] = 9
    return bytes(s)


def ext4_super(serial=SERIAL, size=32 * GB, dirty=False):
    """A 1024-byte ext4 superblock, 4 KiB blocks, 64-bit block count and this serial as the UUID's first word."""
    sb = bytearray(1024)
    blocks = size // 4096
    struct.pack_into("<H", sb, 56, 0xEF53)
    struct.pack_into("<I", sb, 24, 2)
    struct.pack_into("<I", sb, 4, blocks & 0xFFFFFFFF)
    struct.pack_into("<I", sb, 96, 0x80)
    struct.pack_into("<I", sb, 104, serial)
    struct.pack_into("<I", sb, 336, blocks >> 32)
    struct.pack_into("<H", sb, 58, 0 if dirty else 1)
    return bytes(sb)


class Slot(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="pp-gc-")
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.games, self.card, self.dev = (os.path.join(self.tmp, n) for n in ("games", "card", "mmcblk1"))
        self.env = {}
        for d in OURS + ("Bios", "PaperPlane"):
            os.makedirs(os.path.join(self.games, d))
        self.put(self.games, "Roms/gba/System.gba", "Bios/system.bin")

    def put(self, top, *files):
        for f in files:
            path = os.path.join(top, f)
            os.makedirs(os.path.dirname(path), exist_ok=True)
            if not f.endswith("/"):
                with open(path, "w") as fh:
                    fh.write("x")

    def place(self, serial=SERIAL):
        return f"{self.card}-{serial:08X}"

    def insert(self, *files, serial=SERIAL, size=32 * GB, part="", device=None, fs="exfat", **kw):
        """A card (or its partition) with these files; its folder stands for the mounted one."""
        os.makedirs(self.place(serial), exist_ok=True)
        self.put(self.place(serial), *files)
        with open(self.dev + part, "wb") as fh:
            if fs == "ext4":
                fh.write(bytes(1024))
                fh.write(ext4_super(serial, size, **kw))
            else:
                fh.write(sector(serial, size, fs=fs, **kw))
            fh.truncate(device or size)

    def tree(self, serial=SERIAL, top=None):
        top = top or self.place(serial)
        return sorted(os.path.relpath(os.path.join(d, n), top) for d, ds, fs in os.walk(top) for n in ds + fs)

    def power_off(self):
        """GAMES as a power-off leaves it: nothing mounted."""
        for d in OURS + ("Bios",):
            at = os.path.join(self.games, d)
            if os.path.islink(at):
                os.remove(at)
                os.rename(at + ".system", at)

    def go(self, *words, cut=None, code=0):
        """The menu's life from a start on: the state after each word."""
        self.power_off()
        env = dict(os.environ, PP_GAMESCARD_DEV=self.dev, PP_GAMESCARD_DIR=self.card, PAPERPLANE_RUN=self.tmp,
                   **{"PP_FATREPAIR": "/usr/bin/true", "PP_GAMESCARD_WAIT_MS": "0", **self.env})
        if cut is not None:
            env["PP_FAKE_GAMESCARD_CUT"] = str(cut)
        r = subprocess.run([BIN, self.games, "start", *words], env=env, capture_output=True, text=True, timeout=60)
        self.assertEqual(r.returncode, code, r.stdout + r.stderr)
        self.out = r.stdout
        return [{k: int(v) for k, v in re.findall(r"(\w+)=(\d+)", line)}
                for line in re.findall(r"^(?:start|settle|on|off|park|rejoin|slot) (used=.*)$", r.stdout, re.M)]

    def state(self, *words):
        s = self.go(*words)[-1]
        return s["used"], s["offered"], s["asks"]

    def over(self, folder):
        """What lies over GAMES's folder: the path below the card, or None."""
        at = os.path.join(self.games, folder)
        return os.path.relpath(os.readlink(at), self.place()) if os.path.islink(at) else None

    def games_listed(self):
        return sorted(re.findall(r"^game (.*)$", self.out, re.M))

    def folders_made(self, serial=SERIAL):
        return sorted(os.listdir(os.path.join(self.place(serial), "Roms")))

    USED, OFF, ASKS, NOT_OFFERED = (1, 1, 0), (0, 1, 0), (0, 1, 1), (0, 0, 0)


class TestKinds(Slot):
    """A card nothing was chosen for."""

    def left_alone(self, want, *files, **kw):
        self.insert(*files, **kw)
        before = self.tree()
        self.assertEqual(self.state(), want)
        self.assertEqual(self.tree(), before)
        self.assertIsNone(self.over("Roms"))
        self.assertFalse(os.path.exists(os.path.join(self.games, "PaperPlane", "games-card.txt")))

    def test_a_folder_we_know_in_roms(self):
        for name in ("gba", "GBA", "megadrive", "Game Boy (GB)"):
            with self.subTest(name):
                self.insert(f"Roms/{name}/a.gb", "Roms/unknown/b", "DCIM/a.jpg")
                self.assertEqual(self.state(), self.USED)
                self.assertEqual(self.over("Roms"), "Roms")
                self.assertEqual(self.folders_made(), sorted([name, "unknown"]))
                self.assertTrue(set(OURS) <= set(os.listdir(self.place())))
                self.assertFalse(os.path.exists(os.path.join(self.place(), "Bios")))
                shutil.rmtree(self.place())

    def test_lower_case_saves_states_and_screenshots_keep_the_card_folders(self):
        self.insert("Roms/gba/a.gba", "saves/gba.srm", "states/gba.state", "screenshots/gba.png")
        self.assertEqual(self.state(), self.USED)
        self.assertEqual((self.over("Saves"), self.over("States"), self.over("Screenshots")),
                         ("saves", "states", "screenshots"))
        self.assertEqual(sorted(os.listdir(self.place())), ["Roms", "saves", "screenshots", "states"])

    def test_a_card_without_one_has_a_file_of_that_name(self):
        self.left_alone(self.OFF, "Roms/gba")

    def test_an_empty_card_is_asked_about(self):
        self.left_alone(self.ASKS)

    def test_a_computers_hidden_files_do_not_count(self):
        self.left_alone(self.ASKS, *MAC, "$RECYCLE.BIN/desktop.ini", "LOST.DIR/")

    def test_other_files(self):
        self.left_alone(self.OFF, "holiday.jpg", *MAC)

    def test_roms_with_nothing_we_know(self):
        self.left_alone(self.OFF, "Roms/saturn/a.cue")

    def test_an_empty_roms_beside_other_files(self):
        self.left_alone(self.OFF, "Roms/", "DCIM/a.jpg")

    def test_our_folders_without_roms(self):
        self.left_alone(self.OFF, "Saves/a.srm")

    def test_two_systems_at_the_top_are_not_enough(self):
        self.left_alone(self.OFF, "gba/a.gba", "snes/b.sfc", "ports/c.sh")

    def test_two_folders_of_one_system_are_one(self):
        self.left_alone(self.OFF, "genesis/", "megadrive/", "gba/")

    def test_a_card_with_boot_files_is_not_offered(self):
        self.left_alone(self.NOT_OFFERED, "extlinux/extlinux.conf", "a.txt")
        self.left_alone(self.NOT_OFFERED, "rk3326.dtb", "boot.ini")

    def test_an_empty_roms_gets_every_folder(self):
        for more in ((), ("Saves/", "Bios/", ".fseventsd/x")):
            with self.subTest(more):
                self.insert("Roms/", *more)
                self.assertEqual(self.state("list"), self.USED)
                self.assertEqual(self.folders_made(), sorted(FOLDERS))
                self.assertTrue(set(OURS + ("Bios",)) <= set(os.listdir(self.place())))
                self.assertEqual(self.games_listed(), [])
                self.assertNotIn("card=", self.text())
                shutil.rmtree(self.place())

    def text(self):
        with open(os.path.join(self.games, "PaperPlane", "games-card.txt")) as fh:
            return fh.read()

    def test_a_card_with_its_systems_at_the_top(self):
        self.insert(*ARKOS)
        before = self.tree()
        self.assertEqual(self.state("list", "bios"), self.USED)
        self.assertEqual(self.over("Roms"), ".")
        self.assertEqual(self.over("Bios"), "bios")
        self.assertEqual(self.games_listed(), ["GBA Other.gba", "SNES Game.sfc"])
        self.assertEqual(self.tree(), sorted(before + ["Saves", "States", "Screenshots"]))
        self.assertEqual(self.state("list"), self.USED)  # with our folders on it
        self.assertEqual(self.games_listed(), ["GBA Other.gba", "SNES Game.sfc"])

    def test_three_systems_at_the_top(self):
        self.insert("gba/", "snes/", "nes/")
        self.assertEqual(self.state(), self.USED)
        self.assertEqual(self.over("Roms"), ".")

    def test_a_rocknix_card(self):
        self.insert("roms/snes/Game.sfc", "roms/snes/Game.srm", "roms/savestates/snes/Game.state", "roms/bios/scph5501.bin", "roms/ports/A.sh")
        before = self.tree()
        self.assertEqual(self.state("list"), self.USED)
        self.assertEqual((self.over("Roms"), self.over("Bios")), ("roms", "roms/bios"))
        self.assertEqual(self.games_listed(), ["PORTS A.sh", "SNES Game.sfc"])
        self.assertEqual(self.tree(), sorted(before + ["Saves", "States", "Screenshots"]))


class TestReady(Slot):
    """A card whose device is there at the start, but cannot be read."""

    def record(self):
        with open(os.path.join(self.tmp, "games_card")) as fh:
            return dict(w.split("=", 1) for w in fh.read().split())

    def test_a_card_that_can_be_read_a_moment_later_is_used(self):
        self.insert("Roms/gba/a.gba")
        self.env = {"PP_FAKE_GAMESCARD_EARLY": "3", "PP_GAMESCARD_WAIT_MS": "60000"}
        self.assertEqual(self.state(), self.USED)
        self.assertEqual(self.record()["errno"], "0")

    def test_a_card_that_never_can_is_reported(self):
        with open(self.dev, "wb"):
            pass  # a read gets nothing
        self.env = {"PP_GAMESCARD_WAIT_MS": "20"}
        s = self.go()[0]
        self.assertEqual((s["used"], s["offered"], s["notice"]), (0, 0, UNREADABLE))
        self.assertEqual((self.record()["result"], self.record()["errno"]), ("cannot_read", str(errno.EIO)))


class TestExt4(Slot):
    def test_a_clean_ext4_card_with_games_is_used(self):
        self.insert("Roms/gba/a.gba", fs="ext4")
        self.assertEqual(self.state("list"), self.USED)
        self.assertEqual(self.games_listed(), ["GBA a.gba"])
        self.assertEqual(self.over("Roms"), "Roms")
        with open(os.path.join(self.games, "PaperPlane", "games-card.txt")) as fh:
            self.assertIn(f"serial={SERIAL:08X} there=1", fh.read())

    def test_a_dirty_ext4_card_is_repaired_only_after_yes(self):
        log = os.path.join(self.tmp, "repairs")
        repair = os.path.join(self.tmp, "repair")
        with open(repair, "w") as fh:
            fh.write(f"#!/bin/sh\nls {shlex.quote(self.place())} | wc -l >>{shlex.quote(log)}\n"
                     f"printf '\\001' | dd of=$2 bs=1 seek=1082 conv=notrunc 2>/dev/null\n")
        os.chmod(repair, 0o755)
        self.env = {"PP_FATREPAIR": repair}
        self.insert(dirty=True, fs="ext4")
        self.assertEqual(self.state(), self.ASKS)
        self.assertFalse(os.path.exists(log))
        self.assertEqual(self.state("on"), self.USED)
        with open(log) as fh:
            self.assertEqual(fh.read().split(), ["0"], "before anything is written")

    def test_a_dirty_ext4_card_that_is_not_ours_is_left_alone(self):
        log = os.path.join(self.tmp, "repairs")
        repair = os.path.join(self.tmp, "repair")
        with open(repair, "w") as fh:
            fh.write(f"#!/bin/sh\necho ran >>{shlex.quote(log)}\n")
        os.chmod(repair, 0o755)
        self.env = {"PP_FATREPAIR": repair}
        self.insert("DCIM/a.jpg", fs="ext4", dirty=True)
        before = self.tree()
        self.assertEqual(self.state(), self.OFF)
        self.assertFalse(os.path.exists(log))
        self.assertEqual(self.tree(), before)


class TestPartitions(Slot):
    BOOT, GAMES = 1, 3

    def three(self, *games, boot=("Image", "rk3326-linux.dtb", "boot.ini")):
        """An old main card: boot, an ext4 root, and the partition for games."""
        with open(self.dev, "wb") as fh:
            fh.write(sector(fs="none"))
        self.insert(*boot, serial=self.BOOT, size=GB // 8, part="p1")
        with open(self.dev + "p2", "wb") as fh:
            fh.truncate(8 * GB)
        self.insert(*games, serial=self.GAMES, size=20 * GB, part="p3")

    def test_the_one_with_games(self):
        self.three(*ARKOS)
        boot = self.tree(self.BOOT)
        self.assertEqual(self.state("list"), self.USED)
        self.assertIn("SNES Game.sfc", self.games_listed())
        self.assertEqual(self.tree(self.BOOT), boot)

    def test_an_empty_one_is_asked_about_and_the_boot_partition_never(self):
        for boot in ((), ("a.txt",), ("Roms/",), ("Image",)):
            with self.subTest(boot):
                self.three(boot=boot)
                before = self.tree(self.BOOT)
                self.assertEqual(self.state(), self.ASKS)
                self.assertEqual(self.state("on"), self.USED)
                self.assertEqual(self.folders_made(self.GAMES), sorted(FOLDERS))
                self.assertEqual(self.tree(self.BOOT), before)
                shutil.rmtree(self.place(self.GAMES))
                shutil.rmtree(self.place(self.BOOT))
                os.remove(os.path.join(self.games, "PaperPlane", "games-card.txt"))

    def test_a_volume_with_games_after_an_empty_one(self):
        with open(self.dev, "wb") as fh:
            fh.write(sector(fs="none"))
        self.insert(serial=1, size=20 * GB, part="p1")
        self.insert("Roms/", serial=2, size=20 * GB, part="p2")
        self.insert("Roms/gba/a.gba", serial=3, size=GB, part="p3")
        self.assertEqual(self.state("list"), self.USED)
        self.assertEqual(self.games_listed(), ["GBA a.gba"])
        self.assertEqual(self.tree(1), [])

    def test_no_games_partition_of_ours(self):
        """The largest is another file system's: nothing is offered."""
        self.three(boot=("a.txt",))
        with open(self.dev + "p3", "wb") as fh:
            fh.truncate(20 * GB)
        self.assertEqual(self.state(), self.NOT_OFFERED)


class TestChoice(Slot):
    def test_yes(self):
        self.insert(*MAC)
        s = self.go("on", "slot")[1]
        self.assertEqual((s["used"], s["asks"], s["change"], s["notice"]), (1, 0, 2, NONE))
        self.assertEqual(self.folders_made(), sorted(FOLDERS))
        self.assertTrue(os.path.isdir(os.path.join(self.place(), "Bios")))
        self.assertEqual(self.state(), self.USED)

    def test_a_card_not_unmounted_is_repaired_only_after_yes(self):
        log = os.path.join(self.tmp, "repairs")
        repair = os.path.join(self.tmp, "repair")
        with open(repair, "w") as fh:
            fh.write(f"#!/bin/sh\nls {shlex.quote(self.place())} | wc -l >>{shlex.quote(log)}\n")
        os.chmod(repair, 0o755)
        self.env = {"PP_FATREPAIR": repair}
        self.insert(dirty=True)
        self.assertEqual(self.state(), self.ASKS)
        self.assertFalse(os.path.exists(log))
        self.assertEqual(self.state("on"), self.USED)
        with open(log) as fh:
            self.assertEqual(fh.read().split(), ["0"], "before anything is written")

    def test_no_stands_until_it_is_changed(self):
        self.insert()
        self.assertEqual(self.go("off")[1], {"used": 0, "offered": 1, "asks": 0, "change": 0, "notice": 0})
        self.assertEqual(self.tree(), [])
        self.assertEqual(self.state(), self.OFF)
        self.insert("Roms/gba/a.gba")  # filled on a computer meanwhile
        self.assertEqual(self.state(), self.OFF)
        self.assertEqual(self.tree(), ["Roms", "Roms/gba", "Roms/gba/a.gba"])
        self.assertEqual(self.state("on"), self.USED)
        self.assertEqual(self.folders_made(), ["gba"])
        self.assertEqual(self.state(), self.USED)

    def test_other_files_turned_on(self):
        self.insert("DCIM/a.jpg", "Roms/saturn/a.cue")
        self.assertEqual(self.state("on"), self.USED)
        self.assertEqual(self.folders_made(), sorted(FOLDERS + ["saturn"]))
        self.assertEqual(self.state(), self.USED)
        self.assertTrue(os.path.exists(os.path.join(self.place(), "DCIM", "a.jpg")))

    def test_on_off_on_with_a_save_written_between(self):
        self.insert("Roms/gba/Same.gba")
        save = shlex.quote(os.path.join(self.games, "Saves", "gba.srm"))
        states = self.go("sh echo one >" + save, "off", "sh echo system >" + save, "on", f"sh [ \"$(cat {save})\" = one ]")
        self.assertEqual([(s["used"], s["change"], s["notice"]) for s in states], [(1, 2, 0), (0, 2, 0), (1, 2, 0)])
        with open(os.path.join(self.games, "Saves.system", "gba.srm")) as fh:
            self.assertEqual(fh.read(), "system\n")

    def test_the_same_serial_with_another_size_is_another_card(self):
        self.insert()
        self.go("off")
        self.assertEqual(self.state(), self.OFF)
        self.insert(size=64 * GB)
        self.assertEqual(self.state(), self.ASKS)

    def swap(self, serial, *files):
        """The card taken out and another put in, as a word."""
        new = os.path.join(self.tmp, "new")
        with open(self.dev, "rb") as fh:
            was = fh.read(512)
        self.insert(*files, serial=serial)
        os.rename(self.dev, new)
        with open(self.dev, "wb") as fh:
            fh.write(was)
        return f"sh rm {shlex.quote(self.dev)}; mv {shlex.quote(new)} {shlex.quote(self.dev)}"

    def test_an_on_card_swapped_for_an_off_one_and_back(self):
        self.insert("Roms/gba/b.gba", serial=2)
        self.go("off")
        self.insert("Roms/gba/a.gba")
        states = self.go(self.swap(2, "Roms/gba/b.gba"), "slot", "settle", "on")
        self.assertEqual([(s["used"], s["offered"], s["notice"]) for s in states],
                         [(1, 1, 0), (1, 0, 0), (0, 1, REMOVED), (1, 1, 0)])

    def test_pulled_at_the_question(self):
        self.insert()
        states = self.go(f"sh rm {shlex.quote(self.dev)}", "slot", "on")
        self.assertEqual([(s["used"], s["offered"], s["asks"]) for s in states], [self.ASKS, self.NOT_OFFERED, self.NOT_OFFERED])
        self.assertEqual(self.tree(), [])
        self.insert()
        self.assertEqual(self.state(), self.ASKS)

    def test_pulled_before_the_switch(self):
        """Its pull is not seen yet: the switch does nothing, and the pull is settled as any other."""
        self.insert("Roms/gba/a.gba")
        states = self.go(f"sh rm {shlex.quote(self.dev)}", "off", "slot", "settle")
        self.assertEqual([(s["used"], s["change"], s["notice"]) for s in states], [(1, 2, 0), (1, 0, 0), (1, 0, 0), (0, 2, REMOVED)])
        self.assertIsNone(self.over("Saves"))
        self.insert()
        self.assertEqual(self.state(), self.OFF)

    def test_a_card_that_cannot_be_written(self):
        self.env = {"PP_FAKE_GAMESCARD_RO": "1"}
        for files, before in (((), self.ASKS), (("a.txt",), self.OFF)):
            with self.subTest(files):
                self.insert(*files)
                self.assertEqual(self.state(), before)
                s = self.go("on")[1]
                self.assertEqual((s["used"], s["offered"], s["asks"], s["change"], s["notice"]), (0, 1, 0, 0, READ_ONLY))
                self.assertIsNone(self.over("Saves"))
                self.assertEqual(self.state(), before)

    def test_the_power_cut_between_two_folders(self):
        """The rest is made at the next start, without a question."""
        for files, word in (((), ("on",)), (("a.txt",), ("on",)), (("Roms/",), ())):
            for cut in (0, 1, 2, 3, 9, len(FOLDERS)):
                with self.subTest(files=files, cut=cut):
                    self.insert(*files)
                    self.go(*word, cut=cut, code=CUT)
                    self.assertNotEqual(sorted(FOLDERS), self.folders_made() if "Roms" in os.listdir(self.place()) else [])
                    self.assertEqual(self.state(), self.USED)
                    self.assertEqual(self.folders_made(), sorted(FOLDERS))
                    self.assertTrue(os.path.isdir(os.path.join(self.place(), "Bios")))
                    os.rmdir(os.path.join(self.place(), "Roms", "gba"))
                    self.assertEqual(self.state(), self.USED)
                    self.assertNotIn("gba", self.folders_made(), "made once")
                    shutil.rmtree(self.place())
                    os.remove(os.path.join(self.games, "PaperPlane", "games-card.txt"))

    def test_a_card_full_after_some_of_the_folders(self):
        self.insert("a.txt", "Roms/saturn/x")
        self.env = {"PP_FAKE_GAMESCARD_FULL": "5"}
        s = self.go("on")[1]
        self.assertGreater(len(self.folders_made()), 1)
        self.env = {}
        self.assertEqual((s["used"], s["offered"], s["notice"]), (0, 1, UNREADABLE))
        self.assertIsNone(self.over("Saves"))
        self.assertEqual(self.state(), self.OFF)
        self.assertEqual(self.state("on"), self.USED)
        self.assertEqual(self.folders_made(), sorted(FOLDERS + ["saturn"]))

    def test_the_oldest_choice_goes(self):
        for n in range(1, 41):
            self.insert(serial=n)
            self.go("off")
        with open(os.path.join(self.games, "PaperPlane", "games-card.txt")) as fh:
            lines = fh.read().splitlines()
        self.assertEqual([int(line.split()[0][5:], 16) for line in lines], list(range(40, 8, -1)))

    def test_the_last_cards_line_stays_the_first(self):
        self.insert("Roms/gba/a.gba")
        self.go("off", "on")
        with open(os.path.join(self.games, "PaperPlane", "games-card.txt")) as fh:
            self.assertEqual(fh.read(), f"serial=1234ABCD there=1\ncard=1234ABCD size={32 * GB} use=1\n")


class TestBios(Slot):
    def test_only_with_a_bios_file(self):
        self.insert("Roms/gba/a.gba", "Bios/README.txt", "Bios/readme", "Bios/.DS_Store", "Bios/dc/", "Bios/fbneo/hiscore.dat",
                    "Bios/fbneo/hiscore.dat.tmp", "Bios/a.nfo", "Bios/b.MD", "Bios/c.html")
        self.go()
        self.assertIsNone(self.over("Bios"))
        self.put(self.place(), "Bios/gba_bios.bin")
        self.go()
        self.assertEqual(self.over("Bios"), "Bios")
        for f in ("dc/dc_boot.bin", "fbneo/samples/a.zip", "GBA/gba_bios.bin", "DC/dc/dc_boot.bin"):
            with self.subTest(f):
                shutil.rmtree(os.path.join(self.place(), "Bios"))
                self.put(self.place(), "Bios/README.txt", "Bios/aa/", "Bios/" + f)
                self.go()
                self.assertEqual(self.over("Bios"), "Bios")

    def test_filled_while_asleep(self):
        self.insert("Roms/gba/a.gba", "Bios/")
        file = shlex.quote(os.path.join(self.place(), "Bios", "a.bin"))
        self.go("park", f"sh touch {file}", "settle")
        self.assertEqual(self.over("Bios"), "Bios")
        self.go("park", f"sh rm {file}", "settle")
        self.assertIsNone(self.over("Bios"))
        self.assertTrue(os.path.exists(os.path.join(self.games, "Bios", "system.bin")))

    def test_two_folders_for_them(self):
        self.insert("Roms/gba/a.gba", "Roms/bios/a.bin", "Bios/README.txt")
        self.go()
        self.assertEqual(self.over("Bios"), "Roms/bios")
        self.put(self.place(), "Bios/b.bin")
        self.go()
        self.assertEqual(self.over("Bios"), "Bios")

    def test_muos(self):
        self.insert("Roms/GBA/a.gba", "MUOS/bios/README.txt")
        self.go()
        self.assertIsNone(self.over("Bios"))
        self.put(self.place(), "MUOS/bios/gba_bios.bin")
        self.go()
        self.assertEqual(self.over("Bios"), "MUOS/bios")
        self.assertFalse(os.path.exists(os.path.join(self.place(), "Bios")))
        self.put(self.place(), "Roms/bios/a.bin")
        self.go()
        self.assertEqual(self.over("Bios"), "Roms/bios")
        self.put(self.place(), "Bios/a.bin")
        self.go()
        self.assertEqual(self.over("Bios"), "Bios")

    def test_a_core_folder_with_saves_alone_is_in_no_list(self):
        """ArkOS4Clone's gba/armGBA; one with a game in it stays, however deep."""
        self.insert("snes/a.sfc", "gba/Game.gba", "gba/armGBA/Game.srm", "gba/armGBA/fbneo/x.fs", "gba/mGBA/deep/b.gba", "gba/Hacks/", "psx/a.cue",
                    "genesis/Genesis Plus GX/x.srm", "genesis/genesis plus gx/scd_U.brm")
        self.go("list")
        self.assertEqual(self.games_listed(), ["GBA Game.gba", "GBA Hacks", "GBA mGBA", "PS a.cue", "SNES a.sfc"])

    def test_gone_while_the_card_was_out_in_a_game(self):
        self.insert("Roms/gba/a.gba", "Bios/a.bin")
        bios = shlex.quote(os.path.join(self.place(), "Bios"))
        self.go("rejoin")
        self.assertEqual(self.over("Bios"), "Bios")
        self.go(f"sh rm {shlex.quote(os.path.join(self.games, 'Bios'))} && ln -s aside {shlex.quote(os.path.join(self.games, 'Bios'))}; rm {bios}/a.bin", "rejoin")
        self.assertEqual(os.readlink(os.path.join(self.games, "Bios")), "aside")


if __name__ == "__main__":
    unittest.main()
