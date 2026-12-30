#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Another system's save for a game that has none here (src/features/save_fetch.h), through tests/save_fetch_check.c: on
this computer's file system, and on macOS on FAT32 and exFAT disk images, whose names have no case.

  python3 -I tests/test_save_fetch.py"""
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import unicodedata
import unittest
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SOURCES = ["tests/save_fetch_check.c"] + ["src/features/%s.c" % n for n in (
    "save_fetch", "names_rename", "gamescard", "port_mounts", "resume", "saves_layout", "save_note", "psp_disc")] + [
    "src/core/%s.c" % n for n in ("folders", "listing", "setnames", "systems", "emulators", "log", "chip")] + [
    "src/scrape/ss_ident.c", "src/chip/rk3326/chip_rk3326.c", "src/chip/h700/chip_h700.c",
    "src/chip/a133p/chip_a133p.c"]
INC = ["-Isrc/core", "-Isrc/features", "-Isrc/chip/mainline", "-Isrc/chip/rk3326", "-Isrc/chip/h700", "-Isrc/scrape"]
CUT = 77  # the program's exit code when PP_FETCH_STOP ended it
OLD, NEW = 1_600_000_000, 1_700_000_000  # dates, even as FAT keeps them


def setUpModule():
    global BUILD, BIN
    BUILD = tempfile.mkdtemp(prefix="pp-fetch-")
    BIN = os.path.join(BUILD, "check")
    subprocess.run(["cc", "-std=gnu11", "-O1", "-g", "-Wall", "-Wextra", "-fsanitize=address,undefined", "-DPP_HOST", *INC, "-o", BIN, *SOURCES],
                   cwd=ROOT, check=True)


def tearDownModule():
    shutil.rmtree(BUILD)


# ---- saves as the cores write them ----

def raw(n, seed=1):
    return bytes((seed + i * 7) & 255 for i in range(n))


def packed(n):
    """RetroArch's compressed file: only its head matters here."""
    return b"#RZIPv\x01#" + struct.pack("<IQ", 131072, n) + raw(300)


def memory_card(used=True):
    b = bytearray(131072)
    b[:2] = b"MC"
    b[0x7F] = 0x0E
    for i in range(1, 16):
        b[i * 0x80] = 0xA0
    if used:
        b[0x80] = 0x51
    return bytes(b)


def cd_ram(used=True, seed=1):
    b = bytearray(raw(8192, seed))
    b[0x1FE0:0x1FEB] = b"SEGA_CD_ROM"
    b[0x1FD0:0x1FD2] = b"\x00\x7c" if used else b"\x00\x7d"
    return bytes(b)


def n64(used=True):
    b = bytearray(296960)
    b[:0x800] = b"\xff" * 0x800
    if used:
        b[5] = 1
    return bytes(b)


def ngf(blocks=((0x200000, 512), (0x3F8000, 8192))):
    body = b"".join(struct.pack("<II", a, n) + raw(n) for a, n in blocks)
    return struct.pack("<HHI", 0x53, len(blocks), 8 + len(body)) + body


def bios_ram():
    return b"HUBM" + raw(2044)


def dsv(data):
    """As DraStic and DeSmuME write it."""
    return (data + b"|<--Snip above here to create a raw sav by excluding this DeSmuME savedata footer:" +
            struct.pack("<6I", len(data), len(data), 0, 2, 0, 0) + b"|-DESMUME SAVE-|")


def md_rom(start=0x200001, magic=b"SEGA MEGA DRIVE "):
    b = bytearray(1024)
    b[0x100:0x110] = magic
    b[0x1B0:0x1B8] = b"RA\xf8\x20" + struct.pack(">I", start)
    return bytes(b)


GOOD = {"GB": raw(8192), "GBC": raw(32768), "SGB": raw(2048), "GBA": raw(65536), "NES": raw(8192), "SNES": raw(2048), "MD": raw(65536),
        "32X": raw(300), "SMS": raw(32768), "GG": raw(32768), "SEGACD": cd_ram(), "N64": n64(), "PS": memory_card(), "PCE": bios_ram(),
        "NGP": ngf(), "NGPC": ngf(), "WS": raw(128), "WSC": raw(262144), "LYNX": raw(128), "PKM": raw(8192),
        "AMIGA": raw(1024), "NDS": raw(65536)}
FOLDER = {"GB": "gb", "GBC": "gbc", "SGB": "sgb", "GBA": "gba", "NES": "nes", "SNES": "snes", "MD": "megadrive", "32X": "sega32x",
          "SMS": "mastersystem", "GG": "gamegear", "SEGACD": "segacd", "N64": "n64", "PS": "psx", "PCE": "pcengine", "NGP": "ngp", "NGPC": "ngpc",
          "WS": "wonderswan", "WSC": "wonderswancolor", "LYNX": "atarilynx", "PKM": "pokemini", "AMIGA": "amiga", "NDS": "nds"}
EXT = {"SGB": "gb", "SNES": "sfc", "MD": "md", "32X": "32x", "SEGACD": "cue", "N64": "z64", "PS": "cue", "NGPC": "ngc", "LYNX": "lnx", "PKM": "min", "AMIGA": "cue"}
END = {"NGP": ".ngf", "NGPC": ".ngf", "LYNX": ".eeprom", "PKM": ".eep", "AMIGA": ".nvr"}


def nfc(name):
    return unicodedata.normalize("NFC", name)  # macOS lists a FAT volume's names decomposed


OLD_NAMES = ("PS", "MD", "SMS", "32X", "PCE", "LYNX", "PKM")  # 0.1.0's own folders


def ext(key):
    return EXT.get(key, key.lower())


def end(key):
    return END.get(key, ".srm")


class Card(unittest.TestCase):
    def base(self):
        return self.tmp

    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="pp-fetch-")
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.env = {}
        self.n = 0
        self.fresh()
        self.addCleanup(lambda: shutil.rmtree(self.g, True))

    def fresh(self):
        if self.n:
            shutil.rmtree(self.g, True)
        self.n += 1
        self.g = os.path.join(self.base(), "games%d-%s" % (self.n, os.path.basename(self.tmp)))
        for d in ("Roms", "Saves", "States", "PaperPlane"):
            os.makedirs(os.path.join(self.g, d))

    def path(self, rel):
        return os.path.join(self.g, *rel.split("/"))

    def listed(self, rel):
        """rel as the menu's list has it."""
        folder, name = os.path.split(rel)
        return folder + "/" + next(n for n in os.listdir(self.path(folder)) if nfc(n) == nfc(name))

    def put(self, rel, data=b"game", when=OLD):
        path = self.path(rel)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as fh:
            fh.write(data)
        os.utime(path, (when, when))

    def zip(self, rel, *names):
        path = self.path(rel)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with zipfile.ZipFile(path, "w") as z:
            for i, n in enumerate(names):
                z.writestr(n, b"g" * (100 - i))

    def read(self, rel):
        with open(self.path(rel), "rb") as fh:
            return fh.read()

    def there(self, rel):
        return os.path.lexists(self.path(rel))

    def tree(self):
        """{path: (content, date)} of the card's files, the logs aside."""
        out = {}
        for d, _, files in os.walk(self.g):
            for f in files:
                p = os.path.join(d, f)
                if not f.startswith("._"):
                    with open(p, "rb") as fh:
                        out[os.path.relpath(p, self.g)] = (fh.read(), int(os.stat(p).st_mtime))
        return out

    def run_words(self, *words, code=0, **env):
        r = subprocess.run([BIN, self.g, *words], env={**os.environ, "PAPERPLANE_RUN": self.tmp, **self.env, **env}, capture_output=True, text=True, timeout=60)
        self.assertEqual(r.returncode, code, r.stdout + r.stderr)
        self.out = r.stdout
        return r.stdout

    def fetch(self, key, rom, want="ok", **env):
        """The start of a game: the look's log line as a dict, {} without one."""
        before = self.tree()
        out = self.run_words("fetch", key, rom, **env)
        self.assertIn("fetch %s\n" % want, out)
        after = self.tree()
        self.assertEqual({p: after.get(p) for p in before}, before, "what was there stays as it was")
        self.made = sorted(set(after) - set(before))
        self.assertFalse([p for p in after if ".pp-tmp" in p and p not in before])
        lines = [ln for ln in out.splitlines() if " save_look " in ln]
        self.assertLessEqual(len(lines), 1)
        line = lines[0] if lines else ""
        self.assertNotIn("Game", line)
        return dict(re.findall(r"(\w+)=(\S+)", line))

    def fetched(self, key, rom, save, data, when=OLD, **env):
        """rom's start makes save, below Saves, of data and with the original's date."""
        log = self.fetch(key, rom, **env)
        folder, name = save.split("/")  # a folder NextUI made may be ours in capitals
        self.assertIn(("saves/" + folder, nfc(name)), [(os.path.dirname(p).lower(), nfc(os.path.basename(p))) for p in self.made], self.out)
        self.assertEqual(self.read("Saves/" + save), data)
        self.assertEqual(int(os.stat(self.path("Saves/" + save)).st_mtime), when)
        self.assertNotIn(log["result"], ("skipped", "failed"))
        self.assertEqual(self.fetch(key, rom), {}, "a game with a save is not looked at")
        return log

    def skipped(self, key, rom, why, **env):
        log = self.fetch(key, rom, **env)
        self.assertEqual(self.made, [])
        self.assertEqual((log["result"], log["why"]), ("skipped", why), self.out)

    def nothing(self, key, rom, **env):
        log = self.fetch(key, rom, **env)
        self.assertEqual(self.made, [])
        self.assertEqual(log.get("found", "0"), "0")


class TestPlaces(Card):
    def test_beside_the_game(self):
        """ArkOS, dArkOS and ROCKNIX: every system, under the name our core reads."""
        for key, data in GOOD.items():
            with self.subTest(key=key):
                rom = "Roms/%s/Game.%s" % (FOLDER[key], ext(key))
                self.put(rom)
                self.put("Roms/%s/Game%s" % (FOLDER[key], end(key)), data)
                log = self.fetched(key, rom, "%s/Game%s" % (FOLDER[key], end(key)), data)
                self.assertEqual((log["from"], log["result"], log["size"]), ("beside", "copied", str(len(data))))

    def test_the_folder_of_a_core(self):
        """ArkOS4Clone: a folder with the core's name beside the game."""
        for key, core in (("GBA", "armGBA"), ("GB", "mGBA"), ("NES", "Nestopia"), ("SNES", "Snes9x 2010"), ("MD", "Genesis Plus GX"),
                          ("PS", "SwanStation"), ("NGP", "RACE"), ("PCE", "Beetle PCE Fast"), ("LYNX", "Handy"), ("PKM", "PokeMini"), ("WS", "Beetle WonderSwan"),
                          ("SEGACD", "PicoDrive"), ("N64", "Mupen64Plus-Next")):
            with self.subTest(key=key):
                rom = "Roms/%s/Game.%s" % (FOLDER[key], ext(key))
                self.put(rom)
                self.put("Roms/%s/boxart/Game.png" % FOLDER[key])
                self.put("Roms/%s/%s/Game%s" % (FOLDER[key], core, end(key)), GOOD[key])
                self.assertEqual(self.fetched(key, rom, "%s/Game%s" % (FOLDER[key], end(key)), GOOD[key])["from"], "core_folder")

    def test_a_folder_of_a_core_whose_files_do_not_fit(self):
        self.put("Roms/ngp/Game.ngp")
        self.put("Roms/ngp/Beetle NeoPop/Game.ngf", GOOD["NGP"])
        self.put("Roms/ngp/Game.flash", raw(4096))
        self.nothing("NGP", "Roms/ngp/Game.ngp")

    def test_muos(self):
        for key, folder, core, name in (("GBA", "GBA", "mgba", "mGBA"), ("GBA", "GBA", "gpsp", "gpSP"), ("NES", "FC", "fceumm", "FCEUmm"),
                                        ("PS", "PS1", "pcsx_rearmed", "PCSX-ReARMed"), ("SMS", "SMS", "smsplus", "SMS Plus GX"),
                                        ("SEGACD", "SEGACD", "picodrive", "PicoDrive"), ("WSC", "WSC", "mednafen_wswan", "Beetle WonderSwan")):
            rom = "Roms/%s/Sub/Game.%s" % (folder, ext(key))
            for at, word in (("MUOS/pickles/sram/%s/%s/Sub/Game.srm" % (core, folder), "muos"), ("MUOS/save/file/%s/Game.srm" % name, "muos_retroarch")):
                with self.subTest(at=at):
                    self.fresh()
                    self.put(rom)
                    self.put(at, GOOD[key])
                    for more in (".sum", ".bk0", ".bk0.sum"):
                        self.put(at + more, raw(32768), when=NEW)
                    self.assertEqual(self.fetched(key, rom, FOLDER[key] + "/Game.srm", GOOD[key])["from"], word)

    def test_muos_what_a_core_writes_itself(self):
        for key, folder, core, name in (("NGP", "NGP", "race", "RACE"), ("LYNX", "LYNX", "handy", "Handy"), ("PKM", "PKM", "pokemini", "PokeMini")):
            for at in ("MUOS/pickles/sram/" + core, "MUOS/save/file/" + name):
                with self.subTest(at=at):
                    self.fresh()
                    rom = "Roms/%s/Sub/Game.%s" % (folder, ext(key))
                    self.put(rom)
                    self.put("%s/Game%s" % (at, end(key)), GOOD[key])
                    self.fetched(key, rom, FOLDER[key] + "/Game" + end(key), GOOD[key])

    def test_a_longer_name_is_another_game(self):
        self.put("Roms/gba/Game.gba")
        self.put("Roms/gba/Game 2.srm", GOOD["GBA"])
        self.put("Roms/gba/Game.gba.srm", GOOD["GBA"])
        self.put("Roms/gba/ParaLLEl N64/Game.srm", GOOD["GBA"])
        self.nothing("GBA", "Roms/gba/Game.gba")

    def test_nothing_anywhere_is_one_line(self):
        self.put("Roms/gba/Game.gba")
        log = self.fetch("GBA", "Roms/gba/Game.gba")
        self.assertEqual((log["system"], log["found"]), ("GBA", "0"))
        self.assertIn("ms", log)

    def test_systems_without_a_rule(self):
        for key, rom, save in (("ARCADE", "Roms/arcade/sf2.zip", "sf2.srm"), ("NEOGEO", "Roms/neogeo/mslug.zip", "mslug.srm"), ("PICO8", "Roms/pico8/Game.p8", "Game.srm"),
                               ("SG1000", "Roms/sg-1000/Game.sg", "Game.srm"), ("DC", "Roms/dreamcast/Game.chd", "Game.A1.bin"), ("PSP", "Roms/psp/Game.iso", "Game.srm")):
            self.put(rom)
            self.put(os.path.dirname(rom) + "/" + save, raw(8192))
            self.assertEqual(self.fetch(key, rom), {})
            self.assertEqual(self.made, [])


class TestTags(Card):
    """NextUI's and MinUI's folders and other names, some of which are one with ours where names have no case."""

    def test_nextui_and_minui(self):
        """Saves/<TAG>, for each format of NextUI's and for every system they have."""
        for folder, tag, key in (("Game Boy Advance (GBA)", "GBA", "GBA"), ("Nintendo (FC)", "FC", "NES"), ("Super Nintendo (SFC)", "SFC", "SNES"),
                                 ("Super Nintendo (SUPA)", "SUPA", "SNES"), ("Genesis (MD)", "MD", "MD"), ("Sony PlayStation (PS)", "PS", "PS"),
                                 ("GBA (mGBA) (MGBA)", "MGBA", "GBA"), ("SMS", "SMS", "SMS"), ("Sega CD (SEGACD)", "SEGACD", "SEGACD"), ("32X (32X)", "32X", "32X"),
                                 ("PC Engine (PCE)", "PCE", "PCE")):
            for name in ("Game.%s.sav" % ext(key), "Game.srm", "Game.sav"):
                with self.subTest(tag=tag, name=name):
                    self.fresh()
                    rom = "Roms/%s/Game.%s" % (folder, ext(key))
                    self.put(rom)
                    self.put("PaperPlane/names-done", b"")
                    self.put("Saves/%s/%s" % (tag, name), GOOD[key])
                    if tag in OLD_NAMES and name == "Game.srm":
                        self.assertEqual(self.fetch(key, rom), {}, "ours by its name: used where it is")
                        continue
                    if tag.lower() == FOLDER[key] and name == "Game.srm" and os.path.exists(self.path("Saves/" + tag.lower())):
                        continue  # one folder without case: the file is ours already
                    self.assertEqual(self.fetched(key, rom, FOLDER[key] + "/Game.srm", GOOD[key])["from"], "nextui")

    def test_nextui_what_a_core_writes_itself(self):
        for tag, key in (("NGP", "NGP"), ("NGPC", "NGPC"), ("LYNX", "LYNX"), ("PKM", "PKM")):
            with self.subTest(tag=tag):
                self.fresh()
                self.put("PaperPlane/names-done", b"")
                rom = "Roms/X (%s)/Game.%s" % (tag, ext(key))
                self.put(rom)
                self.put("Saves/%s/Game%s" % (tag, end(key)), GOOD[key])
                if tag in OLD_NAMES or os.path.exists(self.path("Saves/" + FOLDER[key])):
                    self.assertEqual(self.fetch(key, rom), {}, "the file is ours already")
                else:
                    self.fetched(key, rom, FOLDER[key] + "/Game" + end(key), GOOD[key])
                self.fresh()
                self.put("PaperPlane/names-done", b"")
                self.put("Saves/%s/Other%s" % (FOLDER[key], end(key)), GOOD[key])
                self.zip("Roms/X (%s)/Game.zip" % tag, "Inner (1)." + ext(key), "read me.txt")
                self.put("Saves/%s/Inner (1)%s" % (tag, end(key)), GOOD[key])
                name = "Game.zip#Inner (1).eep" if key == "PKM" else "Game" + end(key)
                self.fetched(key, "Roms/X (%s)/Game.zip" % tag, FOLDER[key] + "/" + name, GOOD[key])

    def test_nextui_game_in_a_folder_of_its_own(self):
        """With <folder>/<folder>.m3u the save has its name, for each of the discs; without one the file's."""
        d = "Roms/Sony PlayStation (PS)/"
        self.put("PaperPlane/names-done", b"")
        for rel in ("Big/Big.m3u", "Big/Big (Disc 1).cue", "Big/Big (Disc 2).cue", "RPG/Long/Long.cue", "RPG/Other.m3u"):
            self.put(d + rel)
        self.put("Saves/PS/Big.m3u.sav", GOOD["PS"])
        self.put("Saves/PS/Big (Disc 1).cue.sav", memory_card()[:-1] + b"x", when=NEW)
        self.put("Saves/PS/Long.cue.sav", GOOD["PS"])
        self.fetched("PS", d + "Big/Big.m3u", "psx/Big.srm", GOOD["PS"])
        self.fetched("PS", d + "Big/Big (Disc 1).cue", "psx/Big (Disc 1).srm", GOOD["PS"])
        self.fetched("PS", d + "Big/Big (Disc 2).cue", "psx/Big (Disc 2).srm", GOOD["PS"])
        self.fetched("PS", d + "RPG/Long/Long.cue", "psx/Long.srm", GOOD["PS"])

    def test_nextuis_saves_for_games_in_a_folder_without_a_tag(self):
        """The games in our own folders, or in others' names, and only Saves copied from NextUI or MinUI."""
        for folder, tag, key in (("gba", "GBA", "GBA"), ("gba", "MGBA", "GBA"), ("nes", "FC", "NES"), ("famicom", "FC", "NES"), ("snes", "SFC", "SNES"),
                                 ("snes", "SUPA", "SNES"), ("gb", "GB", "GB"), ("gbc", "GBC", "GBC"), ("sgb", "SGB", "SGB"), ("megadrive", "MD", "MD"),
                                 ("genesis", "MD", "MD"), ("mastersystem", "SMS", "SMS"), ("gamegear", "GG", "GG"), ("sega32x", "32X", "32X"),
                                 ("segacd", "SEGACD", "SEGACD"), ("psx", "PS", "PS"), ("pcengine", "PCE", "PCE")):
            for sub in ("", "Sub/"):
                with self.subTest(folder=folder, tag=tag, sub=sub):
                    self.fresh()
                    rom = "Roms/%s/%sGame.%s" % (folder, sub, ext(key))
                    self.put(rom)
                    self.put("Saves/%s/Game.%s.sav" % (tag, ext(key)), GOOD[key])
                    self.put("Saves/%s/Other.%s.sav" % (tag, ext(key)), GOOD[key])
                    self.assertEqual(self.fetched(key, rom, FOLDER[key] + "/Game.srm", GOOD[key])["from"], "nextui")
        self.fresh()
        self.put("Roms/nes/Game.fds")
        self.put("Saves/FDS/Game.fds.sav", raw(65500))
        self.fetched("NES", "Roms/nes/Game.fds", "nes/Game.srm", raw(65500))
        self.fresh()
        self.zip("Roms/ngp/Game.zip", "Inner.ngp")
        self.put("Saves/NGP/Inner.ngf", GOOD["NGP"])
        self.fetched("NGP", "Roms/ngp/Game.zip", "ngp/Game.ngf", GOOD["NGP"])

    def test_a_tag_is_the_only_one_looked_at(self):
        self.put("Roms/mGBA (MGBA)/Game.gba")
        self.put("Saves/GBA/Game.gba.sav", GOOD["GBA"])
        self.nothing("GBA", "Roms/mGBA (MGBA)/Game.gba")

    def test_names(self):
        """A zip, dots, other scripts, brackets of its own, capitals."""
        for name in ("Game v1.1 (USA).gba", "Ünïcode 日本語 – ゲーム.gba", "Game.zip", "Game [T+Ger] (Rev 1).gba", "GAME.GBA", ".hidden.gba", "100% #1.gba", "x" * 200 + ".gba"):
            stem = name.rpartition(".")[0]
            for at in ("Roms/gba/%s.srm" % stem, "Roms/gba/armGBA/%s.srm" % stem, "MUOS/pickles/sram/mgba/gba/%s.srm" % stem):
                with self.subTest(at=at):
                    self.fresh()
                    self.put("Roms/gba/" + name)
                    self.put(at, GOOD["GBA"])
                    self.fetched("GBA", self.listed("Roms/gba/" + name), "gba/%s.srm" % stem, GOOD["GBA"])
            self.fresh()
            self.put("Roms/X (GBA)/" + name)
            self.put("Saves/GBA/%s.sav" % name, GOOD["GBA"])
            self.fetched("GBA", self.listed("Roms/X (GBA)/" + name), "gba/%s.srm" % stem, GOOD["GBA"])


class TestOurs(Card):
    """Whatever we have of a game stays and keeps the look away."""

    def test_a_save_of_ours(self):
        for data in (b"", b"\0" * 32768, b"\xff" * 32768, GOOD["GBA"]):
            self.fresh()
            self.put("Roms/gba/Game.gba")
            self.put("Roms/gba/Game.srm", raw(65536, 3), when=NEW)
            self.put("Saves/gba/Game.srm", data)
            self.assertEqual(self.fetch("GBA", "Roms/gba/Game.gba"), {})
            self.assertEqual(self.made, [])

    def test_a_save_under_the_name_from_before(self):
        self.put("Roms/PS/Game.cue")
        self.put("Roms/PS/Game.srm", GOOD["PS"], when=NEW)
        for data in (b"", GOOD["PS"]):
            self.put("Saves/PS/Game.srm", data)
            self.assertEqual(self.fetch("PS", "Roms/PS/Game.cue"), {})
            self.assertEqual(self.made, [])

    def test_a_state_of_any_kind(self):
        for state in ("Game.state", "Game.state3", "Game.state.auto"):
            for folder in ("psx", "PS"):
                self.fresh()
                self.put("Roms/psx/Game.cue")
                self.put("Roms/psx/Game.srm", GOOD["PS"])
                self.put("States/%s/%s" % (folder, state))
                self.fetch("PS", "Roms/psx/Game.cue")
                self.assertEqual(self.made, [], (state, folder))
        self.fresh()
        self.put("Roms/psx/Game.cue")
        self.put("Roms/psx/Game.srm", GOOD["PS"])
        self.put("States/psx/Game 2.state")
        self.fetched("PS", "Roms/psx/Game.cue", "psx/Game.srm", GOOD["PS"])
        for folder in ("", "gpSP/", "mGBA/", "arqGBA/"):
            self.fresh()
            self.put("Roms/gba/Game.gba")
            self.put("Roms/gba/Game.srm", GOOD["GBA"])
            self.put("States/gba/%sGame.state1" % folder)
            self.fetch("GBA", "Roms/gba/Game.gba")
            self.assertEqual(self.made, [], folder)

    def test_a_state_made_later_belongs_to_the_save(self):
        """Also when the other device's clock was ahead."""
        now = int(time.time())
        for when in (OLD, now + 400 * 86400):
            self.fresh()
            self.put("Roms/gba/Game.gba")
            self.put("Roms/gba/Game.srm", GOOD["GBA"], when=when)
            self.fetch("GBA", "Roms/gba/Game.gba")
            self.assertLessEqual(os.stat(self.path("Saves/gba/Game.srm")).st_mtime, max(when if when < now else 0, now + 5))
            self.put("States/gba/Game.state.auto", when=now)
            self.assertIn("newer -\n", self.run_words("newer", "GBA", "Roms/gba/Game.gba"))


class TestPlaylist(Card):
    def test_a_disc_played_by_itself(self):
        """The list has only the .m3u: the save of the disc played last is its first one."""
        self.put("Roms/psx/Game.m3u", b"Game (Disc 1).cue\nDiscs/Game (Disc 2).cue\n")
        self.put("Roms/psx/Game (Disc 1).cue")
        self.put("Saves/psx/Game (Disc 1).srm", memory_card(), when=OLD)
        self.put("Saves/psx/Game (Disc 2).srm", memory_card()[:-1] + b"2", when=NEW)
        log = self.fetched("PS", "Roms/psx/Game.m3u", "psx/Game.srm", memory_card()[:-1] + b"2", when=NEW)
        self.assertEqual((log["from"], log["found"]), ("disk", "2"))


class TestNintendoDS(Card):
    ROM = "Roms/nds/Game.nds"

    def test_every_place(self):
        """Always as Game.srm, which both of our cores read; a .dsv without its footer."""
        data = raw(8192)
        for rel, from_ in (("Roms/nds/Game.sav", "beside"), ("Roms/nds/Game.dsv", "beside"), ("Roms/nds/backup/Game.dsv", "backup"),
                           ("Roms/nds/melonDS/Game.sav", "core_folder"),
                           ("Saves/nds/Game.sav", "saves"), ("Saves/nds/Game.dsv", "saves"), ("Saves/nds/advanced_drastic/saves/Game.dsv", "saves"),
                           ("Saves/nds/dsperate/Game.sav", "saves"), ("MUOS/save/drastic/backup/Game.dsv", "muos"),
                           ("MUOS/save/drastic-legacy/backup/Game.dsv", "muos"), ("MUOS/save/file/melonDS DS/Game.srm", "muos_retroarch"),
                           ("MUOS/pickles/sram/melondsds/nds/Game.srm", "muos"), ("MUOS/pickles/sram/melonds/Game.sav", "muos")):
            with self.subTest(rel=rel):
                self.fresh()
                self.put(self.ROM)
                self.put(rel, dsv(data) if rel.endswith("dsv") else data)
                log = self.fetched("NDS", self.ROM, "nds/Game.srm", data)
                self.assertEqual((log["from"], log["result"]), (from_, "changed" if rel.endswith("dsv") else "copied"))

    def test_a_game_in_a_folder(self):
        self.put("Roms/nds/RPG/Game.nds")
        self.put("Roms/nds/backup/Game.dsv", dsv(raw(512)))
        self.fetched("NDS", "Roms/nds/RPG/Game.nds", "nds/Game.srm", raw(512))

    def test_no_gba_s_own_format(self):
        self.put(self.ROM)
        self.put("Roms/nds/Game.sav", b"NocashGbaBackupMediaSavDataFile\x1a" + raw(9000))
        self.skipped("NDS", self.ROM, "compressed")

    def test_the_newest(self):
        self.put(self.ROM)
        self.put("Roms/nds/backup/Game.dsv", dsv(raw(8192, 1)), when=OLD)
        self.put("Saves/nds/Game.sav", raw(8192, 2), when=NEW)
        self.fetched("NDS", self.ROM, "nds/Game.srm", raw(8192, 2), when=NEW)

    def test_never_over_ours(self):
        self.put(self.ROM)
        self.put("Saves/nds/Game.srm", raw(8192, 1), when=OLD)
        self.put("Saves/nds/Game.sav", raw(8192, 2), when=NEW)
        self.assertEqual(self.fetch("NDS", self.ROM), {})
        self.assertEqual(self.made, [])

    def test_a_write_cut_off_is_no_save(self):
        self.put(self.ROM)
        self.put("Saves/nds/Game.srm.new", raw(8192))
        self.nothing("NDS", self.ROM)

    def test_a_large_one(self):
        self.put(self.ROM)
        self.put("Roms/nds/Game.dsv", dsv(raw(251) * (1 << 17) + bytes((64 << 20) - 251 * (1 << 17))))
        log = self.fetch("NDS", self.ROM)
        self.assertEqual((log["result"], log["wrote"]), ("changed", str(64 << 20)))


class TestAmiga(Card):
    def test_a_cd_game(self):
        for rel in ("Saves/amigacd32/Game.nvr", "MUOS/save/file/PUAE 2021/Game.nvr", "MUOS/save/file/PUAE/Game.nvr", "Roms/amigacd32/Game.nvr"):
            with self.subTest(rel=rel):
                self.fresh()
                self.put("Roms/amigacd32/Game.chd")
                self.put(rel, GOOD["AMIGA"])
                self.fetched("AMIGA", "Roms/amigacd32/Game.chd", "amiga/Game.nvr", GOOD["AMIGA"])

    def test_a_game_with_a_changed_disk(self):
        """Either emulator's file is the game's save: nothing is looked for."""
        for name in ("Game_save.adf.gz", "Game.disks", "Game.hdsaves", "Game.nvr", "Game.srm"):
            with self.subTest(name=name):
                self.fresh()
                self.put("Roms/amiga/Game.adf")
                self.put("Saves/amiga/" + name)
                self.assertEqual(self.fetch("AMIGA", "Roms/amiga/Game.adf"), {})


class TestFit(Card):
    def beside(self, key, data, name=None, rom=b"game", **kw):
        self.fresh()
        self.rom = "Roms/%s/%s" % (FOLDER[key], name or "Game." + ext(key))
        self.put(self.rom, rom)
        self.put(os.path.splitext(self.rom)[0] + end(key), data, **kw)

    def fits(self, key, data, becomes=None, **kw):
        self.beside(key, data, **kw)
        log = self.fetched(key, self.rom, "%s/Game%s" % (FOLDER[key], end(key)), becomes or data)
        self.assertEqual(log["result"], "changed" if becomes else "copied")

    def test_lengths(self):
        good = {"GB": (512, 2048, 8192, 32768, 65536, 131072), "SGB": (512, 131072), "GBA": (512, 8192, 32768, 65536, 131072, 139264), "NES": (1, 8192, 65536),
                "SNES": (2048, 4096, 131072), "32X": (1, 65536), "WS": (128, 1024, 524288), "LYNX": (128, 2048), "PKM": (8192,), "AMIGA": (1024, 32768),
                "NDS": (512, 8192, 49152, 524288, 1048576, 8388608)}
        bad = {"GB": (1, 8200, 262144), "SGB": (32816,), "GBA": (8, 8193, 139280), "NES": (65537, 65500 * 2), "SNES": (512, 3000, 262144), "MD": (65537,),
               "32X": (65537,), "SMS": (131072,), "GG": (70000,), "SEGACD": (8191, 524288), "N64": (2048, 131072, 296961), "PS": (131071, 131072 + 128), "PCE": (8192,),
               "WS": (256, 600000), "LYNX": (64, 4096), "PKM": (8191,), "AMIGA": (2048,), "NDS": (100, (64 << 20) + 1)}
        for key, sizes in good.items():
            for n in sizes:
                with self.subTest(key=key, n=n):
                    self.fits(key, raw(n))
        for key, sizes in bad.items():
            for n in sizes:
                with self.subTest(key=key, n=n):
                    self.beside(key, raw(n))
                    self.skipped(key, self.rom, "size")

    def test_nothing_in_it(self):
        for key, good in GOOD.items():
            for data, why in ((b"", "no_bytes"), (b"\0" * len(good), "blank"), (b"\xff" * len(good), "blank")):
                if key in ("NGP", "NGPC") and data:
                    continue
                with self.subTest(key=key, why=why):
                    self.beside(key, data)
                    self.skipped(key, self.rom, why)
        for key, data in (("SEGACD", cd_ram(False)), ("N64", n64(False)), ("PS", memory_card(False))):
            self.beside(key, data)
            self.skipped(key, self.rom, "nothing_in_it")

    def test_marks(self):
        for key, data in (("PS", raw(131072)), ("PCE", raw(2048)), ("SEGACD", raw(8192)), ("NGP", raw(4096)), ("NGP", ngf()[:-1]), ("NGP", ngf() + b"\0")):
            self.beside(key, data)
            self.skipped(key, self.rom, "marker")
        whole = ngf()
        for bad in (ngf(((0x100000, 16),)), ngf(((0x3FFFF8, 16),)), whole[:2] + b"\x03\0" + whole[4:], whole[:2] + b"\0\0" + whole[4:],
                    whole[:12] + b"\xff\xff\xff\xff" + whole[16:]):
            self.beside("NGP", bad)
            self.skipped("NGP", self.rom, "blocks")
        self.fits("PCE", b"HUBM" + raw(32764))

    def test_gba_eeprom_behind_the_flash(self):
        self.fits("GBA", b"\xff" * 0x20000 + raw(0x2000), becomes=raw(0x2000))
        self.fits("GBA", raw(0x20000) + b"\xff" * 0x2000)
        self.beside("GBA", b"\xff" * 0x20000 + b"\0" * 0x2000)
        self.skipped("GBA", self.rom, "blank")

    def test_mega_drive_family_filled_up(self):
        for key in ("MD", "SMS", "GG"):
            self.fits(key, raw(300), becomes=raw(300) + b"\xff" * (65536 - 300))
            self.fits(key, raw(32768))
            self.fits(key, raw(65536))

    def test_mega_drive_save_off_a_border(self):
        """Not from Genesis Plus GX; PicoDrive's own reads it where it wrote it."""
        self.beside("MD", raw(300), rom=md_rom(0x208001))
        self.skipped("MD", self.rom, "header")
        for rom in (md_rom(), md_rom(0x200000), md_rom(0x208001, b"\0" * 16)):
            self.beside("MD", raw(32768), rom=rom)
            self.fetched("MD", self.rom, "megadrive/Game.srm", raw(32768))
        self.fresh()
        self.put("Roms/megadrive/Game.md", md_rom(0x208001))
        self.put("Roms/megadrive/PicoDrive/Game.srm", raw(32768))
        self.fetched("MD", "Roms/megadrive/Game.md", "megadrive/Game.srm", raw(32768))
        self.fresh()
        self.put("Roms/Mega Drive (MD)/Game.md", md_rom(0x208001))
        self.put("Saves/MD/Game.md.sav", raw(32768))
        self.fetched("MD", "Roms/Mega Drive (MD)/Game.md", "megadrive/Game.srm", raw(32768))

    def test_disk_system(self):
        side = raw(65500)
        for name, data, ok in (("Game.fds", side, 1), ("Game.fds", side * 2, 1), ("Game.fds", raw(8192), 0), ("Game.zip", side * 2, 1), ("Game.zip", raw(8192), 1),
                               ("Game.nes", side * 2, 0)):
            with self.subTest(name=name, n=len(data)):
                self.beside("NES", data, name=name)
                if ok:
                    self.fetched("NES", self.rom, "nes/Game.srm", data)
                else:
                    self.skipped("NES", self.rom, "size")
        self.fresh()
        self.put("Roms/nes/Game.fds")
        self.put("Roms/nes/Game.sav", raw(500))  # Nestopia's patch
        self.nothing("NES", "Roms/nes/Game.fds")

    def test_compressed(self):
        """As it is where nothing has to change, by the length it names."""
        for key, n in (("GBA", 65536), ("PS", 131072), ("MD", 32768), ("SNES", 8192), ("N64", 296960)):
            self.beside(key, packed(n))
            self.fetched(key, self.rom, "%s/Game.srm" % FOLDER[key], packed(n))
        for key, n, why in (("GBA", 139264, "compressed"), ("MD", 300, "compressed"), ("GBA", 77, "size"), ("PS", 1 << 40, "size"), ("SNES", 0, "size"),
                            ("NGP", 4096, "marker")):
            self.beside(key, packed(n))
            self.skipped(key, self.rom, why)

    def test_the_newest_that_passes(self):
        self.put("Roms/GBA/Game.gba")
        self.put("Roms/GBA/Game.srm", raw(32768, 1), when=NEW - 100)
        self.put("MUOS/save/file/mGBA/Game.srm", raw(32768, 2), when=NEW)
        self.put("MUOS/pickles/sram/mgba/GBA/Game.srm", raw(32768, 3), when=NEW + 100)
        self.put("Roms/GBA/armGBA/Game.srm", raw(1000), when=NEW + 200)
        log = self.fetched("GBA", "Roms/GBA/Game.gba", "gba/Game.srm", raw(32768, 3), when=NEW + 100)
        self.assertEqual((log["found"], log["left"], log["why"]), ("4", "1", "size"))

    def test_one_that_can_not_be_read(self):
        self.put("Roms/gba/Game.gba")
        self.put("Roms/gba/Game.srm", GOOD["GBA"])
        self.put("Roms/gba/mGBA/Game.srm", raw(512), when=OLD - 100)
        os.chmod(self.path("Roms/gba/Game.srm"), 0)
        self.addCleanup(os.chmod, self.path("Roms/gba/Game.srm"), 0o644)
        if os.access(self.path("Roms/gba/Game.srm"), os.R_OK):
            self.skipTest("no permissions here")
        out = self.run_words("fetch", "GBA", "Roms/gba/Game.gba")
        self.assertIn("why=cannot_read", out)
        self.assertEqual(self.read("Saves/gba/Game.srm"), raw(512))

    # ---- Sega CD ----

    def test_sega_cd_a_file_for_each_game(self):
        self.beside("SEGACD", raw(8192))
        os.unlink(self.path("Roms/segacd/Game.srm"))
        self.put("Roms/segacd/Game.brm", cd_ram(seed=2))
        self.put("Roms/segacd/scd_U.brm", cd_ram(seed=3), when=NEW)
        self.put("Roms/segacd/scd_E.brm", cd_ram(seed=3), when=NEW)
        self.put("Roms/segacd/4Mbit_cart.brm", raw(524288), when=NEW)
        self.fetched("SEGACD", self.rom, "segacd/Game.srm", cd_ram(seed=2))

    def test_sega_cd_the_file_for_all_games(self):
        """Only when one region's is there: nothing says whose game it is."""
        for at in ("Roms/segacd/%s", "Roms/segacd/Genesis Plus GX/%s", "MUOS/pickles/sram/genesis_plus_gx/%s", "MUOS/save/file/Genesis Plus GX/%s", "Saves/segacd/%s"):
            with self.subTest(at=at):
                self.fresh()
                self.put("Roms/segacd/Game.cue")
                self.put("Roms/segacd/Game 2.cue")
                self.put(at % "scd_E.brm", cd_ram())
                self.fetched("SEGACD", "Roms/segacd/Game.cue", "segacd/Game.srm", cd_ram())
                self.put("Roms/segacd/scd_J.brm", cd_ram())
                self.skipped("SEGACD", "Roms/segacd/Game 2.cue", "region")


class TestClock(Card):
    def test_a_clock_goes_with_its_save(self):
        clock = struct.pack("<Q", OLD)
        for key, folder, save, rtc, n in (("GBC", "gbc", "Roms/gbc/Game.srm", "Roms/gbc/Game.rtc", 8), ("SGB", "sgb", "Roms/sgb/Game.srm", "Roms/sgb/Game.rtc", 48),
                                          ("GBC", "C (GBC)", "Saves/GBC/Game.gbc.sav", "Saves/GBC/Game.gbc.rtc", 8),
                                          ("GB", "D (GB)", "Saves/GB/Game.sav", "Saves/GB/Game.gb.rtc", 8),
                                          ("GBC", "GBC", "MUOS/pickles/sram/gambatte/GBC/Game.srm", "MUOS/pickles/sram/gambatte/GBC/Game.rtc", 8)):
            for size in (n, 16, 0, None):
                with self.subTest(save=save, size=size):
                    self.fresh()
                    rom = "Roms/%s/Game.%s" % (folder, ext(key))
                    self.put(rom)
                    self.put(save, GOOD["GB"])
                    if size is not None:
                        self.put(rtc, (clock * 6)[:size], when=NEW)
                    self.fetched(key, rom, FOLDER[key] + "/Game.srm", GOOD["GB"])
                    ours = "Saves/%s/Game.rtc" % FOLDER[key]
                    self.assertEqual(self.there(ours), size == n)
                    if size == n:
                        self.assertEqual(self.read(ours), clock * (n // 8))
                        self.assertEqual(int(os.stat(self.path(ours)).st_mtime), NEW)

    def test_a_clock_of_ours_stays(self):
        self.put("Roms/gbc/Game.gbc")
        self.put("Roms/gbc/Game.srm", GOOD["GB"])
        self.put("Roms/gbc/Game.rtc", raw(8))
        self.put("Saves/gbc/Game.rtc", raw(8, 5))
        self.fetched("GBC", "Roms/gbc/Game.gbc", "gbc/Game.srm", GOOD["GB"])
        self.assertEqual(self.read("Saves/gbc/Game.rtc"), raw(8, 5))


class TestWrite(Card):
    def setUp(self):
        super().setUp()
        self.put("Roms/gbc/Game.gbc")
        self.put("Roms/gbc/Game.srm", GOOD["GBC"])
        self.put("Roms/gbc/Game.rtc", raw(8))
        self.rom = "Roms/gbc/Game.gbc"

    def test_the_power_goes_before_the_name(self):
        """Nothing half under the save's name; the next start clears the rest up."""
        for name in ("Game.rtc", "Game.srm"):
            self.run_words("fetch", "GBC", self.rom, code=CUT, PP_FETCH_STOP=name)
            self.assertFalse(self.there("Saves/gbc/Game.srm"))
            self.assertTrue(self.there("Saves/gbc/.pp-tmp-save"))
        self.run_words("fetch", "GBC", self.rom)
        self.assertEqual(self.read("Saves/gbc/Game.srm"), GOOD["GBC"])
        self.assertEqual(sorted(n for n in os.listdir(self.path("Saves/gbc")) if not n.startswith("._")), ["Game.rtc", "Game.srm"])
        self.assertFalse(self.there("Saves/gbc/.pp-tmp-save"))

    def test_a_full_card(self):
        for _ in range(2):
            log = self.fetch("GBC", self.rom, "full", PP_FETCH_FULL="1")
            self.assertEqual((log["result"], self.made), ("failed", []))
        self.fetched("GBC", self.rom, "gbc/Game.srm", GOOD["GBC"])

    def test_a_folder_that_can_not_be_written(self):
        os.makedirs(self.path("Saves/gbc"))
        os.chmod(self.path("Saves/gbc"), 0o555)
        self.addCleanup(os.chmod, self.path("Saves/gbc"), 0o755)
        if os.access(self.path("Saves/gbc"), os.W_OK):
            self.skipTest("no permissions here")
        self.fetch("GBC", self.rom, "failed")
        self.assertEqual(self.made, [])
        os.chmod(self.path("Saves/gbc"), 0o755)
        self.fetched("GBC", self.rom, "gbc/Game.srm", GOOD["GBC"])

    def test_a_file_in_the_folders_place(self):
        self.put("Saves/gbc", b"a file")
        self.fetch("GBC", self.rom, "failed")
        self.assertEqual(self.made, [])


class TestTheirFolders(Card):
    """NextUI's Saves have names that are ours too: Saves/GBA is Saves/gba on FAT, Saves/PS was ours before."""

    def folders(self, key, rom):
        return self.run_words("folders", key, rom).splitlines()[-1].split()[1]

    def test_their_folder_is_not_taken_for_ours(self):
        for rom in ("Roms/Sony PlayStation (PS)/Game.cue", "Roms/psx/Game.cue"):
            for done in (False, True):
                with self.subTest(rom=rom, done=done):
                    self.fresh()
                    self.put(rom)
                    if done:
                        self.put("PaperPlane/names-done", b"")
                    self.put("Saves/PS/Other.cue.sav", GOOD["PS"])
                    self.nothing("PS", rom)
                    self.put("Saves/PS/Game.cue.sav", GOOD["PS"])
                    self.put("Saves/PS/Game.cue.rtc", raw(8))
                    self.assertEqual(self.folders("PS", rom), "Saves/psx")
                    self.fetched("PS", rom, "psx/Game.srm", GOOD["PS"])
                    self.assertEqual(self.folders("PS", rom), "Saves/psx")

    def test_ours_from_before_still_counts(self):
        """Left on both sides by the rename, not renamed yet, or sent by a device with the old names: the newer one."""
        rom = "Roms/psx/Game.cue"
        for done in (False, True):
            self.fresh()
            self.put(rom)
            self.put("Saves/PS/Game.srm", raw(131072), when=NEW)
            self.put("Saves/PS/Theirs.cue.sav", GOOD["PS"])
            self.put("Saves/psx/Game.srm", raw(131072, 2))
            if done:
                self.put("PaperPlane/names-done", b"")
            self.assertEqual(self.folders("PS", rom), "Saves/PS")
            self.assertEqual(self.fetch("PS", rom), {})

    def test_one_folder_in_two_cases(self):
        """Theirs beside ours in it: our save is a new file, theirs stay."""
        rom = "Roms/Game Boy Advance (GBA)/Game.gba"
        self.put(rom)
        self.put("Saves/GBA/Game.gba.sav", GOOD["GBA"])
        self.put("Saves/GBA/Other.gba.sav", raw(512))
        self.fetched("GBA", rom, "gba/Game.srm", GOOD["GBA"])
        self.assertEqual(self.read("Saves/GBA/Game.gba.sav"), GOOD["GBA"])


class TestGamesCard(Card):
    """A card in the second slot, of each kind: the save goes to it, and GAMES has nothing of it."""

    def insert(self, *files):
        if self.base() != self.tmp:
            self.skipTest("a link stands for a mount, and FAT and exFAT have none")
        self.fresh()
        s = bytearray(512)
        s[510:] = b"\x55\xaa"
        s[3:11] = b"EXFAT   "
        s[100:104] = struct.pack("<I", 0x1234ABCD)
        dev = os.path.join(self.tmp, "mmcblk1")
        with open(dev, "wb") as fh:
            fh.write(bytes(s))
        self.card = os.path.join(self.tmp, "card")
        shutil.rmtree(self.card, True)
        for rel, data in files:
            path = os.path.join(self.card, *rel.split("/"))
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "wb") as fh:
                fh.write(data)
            os.utime(path, (OLD, OLD))
        self.env = {"PP_GAMESCARD_DEV": dev, "PP_GAMESCARD_DIR": self.card, "PP_GAMESCARD_WAIT_MS": "0"}

    def from_card(self, key, rom, save, data):
        before = {os.path.join(d, n) for d, _, f in os.walk(self.card) for n in f}
        out = self.run_words("fetch", key, rom)
        self.assertIn("result=copied", out)
        with open(os.path.join(self.card, *save.split("/")), "rb") as fh:
            self.assertEqual(fh.read(), data)
        after = {os.path.join(d, n) for d, _, f in os.walk(self.card) for n in f}
        self.assertEqual(after - before, {os.path.join(self.card, *save.split("/"))})
        for top in ("Saves", "Saves.system"):
            at = os.path.join(self.g, top)
            if os.path.isdir(at) and not os.path.islink(at):
                self.assertEqual(os.listdir(at), [])

    def test_arkos(self):
        self.insert(("gba/Game.gba", b"game"), ("gba/Game.srm", GOOD["GBA"]), ("snes/a.sfc", b"game"), ("psx/a.cue", b"game"), ("bios/x.bin", b"bios"))
        self.from_card("GBA", "Roms/gba/Game.gba", "Saves/gba/Game.srm", GOOD["GBA"])

    def test_arkos4clone(self):
        self.insert(("gba/Game.gba", b"game"), ("gba/armGBA/Game.srm", GOOD["GBA"]), ("snes/a.sfc", b"game"), ("psx/a.cue", b"game"))
        self.from_card("GBA", "Roms/gba/Game.gba", "Saves/gba/Game.srm", GOOD["GBA"])

    def test_rocknix(self):
        self.insert(("roms/megadrive/Game.md", md_rom()), ("roms/megadrive/Game.srm", raw(32768)), ("roms/bios/x.bin", b"bios"))
        self.from_card("MD", "Roms/megadrive/Game.md", "Saves/megadrive/Game.srm", raw(32768))

    def test_muos(self):
        self.insert(("Roms/PS1/Game.cue", b"game"), ("MUOS/pickles/sram/pcsx_rearmed/PS1/Game.srm", GOOD["PS"]), ("MUOS/bios/x.bin", b"bios"))
        self.from_card("PS", "Roms/PS1/Game.cue", "Saves/psx/Game.srm", GOOD["PS"])

    def test_nextui(self):
        for tag, key, name in (("PS", "PS", "Game.cue"), ("FC", "NES", "Game.nes"), ("MD", "MD", "Game.md")):
            self.insert(("Roms/X (%s)/%s" % (tag, name), b"game"), ("Saves/%s/%s.sav" % (tag, name), GOOD[key]), ("Bios/%s/x.bin" % tag, b"bios"))
            self.from_card(key, "Roms/X (%s)/%s" % (tag, name), "Saves/%s/Game.srm" % FOLDER[key], GOOD[key])

    def test_knulli(self):
        self.insert(("roms/segacd/Game.cue", b"game"), ("Saves/segacd/scd_U.brm", GOOD["SEGACD"]), ("Saves/gba/Other.srm", GOOD["GBA"]))
        self.from_card("SEGACD", "Roms/segacd/Game.cue", "Saves/segacd/Game.srm", GOOD["SEGACD"])


@unittest.skipUnless(sys.platform == "darwin", "disk images are made with macOS's hdiutil")
class OnImage:
    FS, SIZE = None, "60m"

    @classmethod
    def setUpClass(cls):
        cls.img = tempfile.mkdtemp(prefix="pp-fetch-img-")
        cls.mnt = os.path.join(cls.img, "mnt")
        os.mkdir(cls.mnt)
        dmg = os.path.join(cls.img, "card.dmg")
        subprocess.run(["hdiutil", "create", "-quiet", "-size", cls.SIZE, "-fs", cls.FS, "-volname", "PPFETCH", "-layout", "NONE", dmg], check=True)
        subprocess.run(["hdiutil", "attach", "-quiet", "-nobrowse", "-mountpoint", cls.mnt, dmg], check=True)

    @classmethod
    def tearDownClass(cls):
        subprocess.run(["hdiutil", "detach", "-quiet", "-force", cls.mnt], check=True)
        shutil.rmtree(cls.img)

    def base(self):
        return self.mnt


class OnCard(OnImage):
    def test_a_card_that_is_really_full(self):
        self.put("Roms/psx/Game.cue")
        self.put("Roms/psx/Game.srm", GOOD["PS"])
        for i in range(1000):  # what a file took ahead is free again once it is closed
            with open(self.path("Roms/filler%d" % i), "wb", buffering=0) as fh:
                n = 0
                try:
                    while True:
                        n += fh.write(bytes(1 << 16))
                except OSError:
                    pass
            if not n:
                break
        out = self.run_words("fetch", "PS", "Roms/psx/Game.cue")
        self.assertIn("fetch full\n", out)
        self.assertFalse(os.path.isdir(self.path("Saves/psx")) and [n for n in os.listdir(self.path("Saves/psx")) if not n.startswith("._")])
        os.unlink(self.path("Roms/filler0"))
        self.fetched("PS", "Roms/psx/Game.cue", "psx/Game.srm", GOOD["PS"])


class TestFat(OnCard, TestTags, TestTheirFolders):
    FS = "MS-DOS FAT32"


class TestExfat(OnCard, TestTags, TestTheirFolders):
    FS = "ExFAT"


if __name__ == "__main__":
    unittest.main()
