#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Host tests of the RomM downloader, pp-romm (src/romm/pp_romm.c), against a stand-in server (tests/romm/fake_romm.py,
with the host's curl): out/host/pp-romm-host (make romm-host).

Run with: python3 -I tests/test_romm.py"""
import hashlib
import json
import os
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import time
import unittest
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
BIN = os.path.join(ROOT, "out", "host", "pp-romm-host")
FAKE = os.path.join(HERE, "romm", "fake_romm.py")
TOKEN, CODE = "rmm_0123456789abcdef", "ABCD2345"
HANG_GUARD = 60  # s: far past any run here


def png(w, h):
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 0, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(b"\0" * (w + 1) * h)) + chunk(b"IEND", b""))


def platform(pid, slug, fs=None, name=None, roms=1, bios=0):
    return {"id": pid, "slug": slug, "fs_slug": fs or slug, "name": name or slug.upper(), "custom_name": None, "rom_count": roms,
            "firmware_count": bios}


def rom(rid, pid, fs_name, name=None, files=None, **kw):
    return dict(id=rid, platform=pid, fs_name=fs_name, name=name, files=files or [{"id": rid * 10, "name": fs_name, "size": 5000}], **kw)


class Server:
    def __init__(self):
        self.dir = tempfile.mkdtemp(prefix="pp-fake-romm-")
        self.start()

    def start(self):
        self.proc = subprocess.Popen([sys.executable, "-I", FAKE, self.dir], stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        deadline = time.monotonic() + HANG_GUARD
        while not os.path.exists(os.path.join(self.dir, "port")):
            if self.proc.poll() is not None or time.monotonic() > deadline:
                raise RuntimeError("the stand-in did not start: " + self.proc.stderr.read().decode(errors="replace"))
            time.sleep(0.02)
        self.port = self.read("port")
        self.mdns = self.read("mdns")
        self.url = f"http://127.0.0.1:{self.port}"

    def read(self, name):
        with open(os.path.join(self.dir, name)) as fh:
            return fh.read()

    def world(self, **w):
        base = {"code": CODE, "token": TOKEN, "platforms": [], "roms": [], "firmware": [], "covers": {}}
        base.update(w)
        with open(os.path.join(self.dir, "world.json.tmp"), "w") as fh:
            json.dump(base, fh)
        os.replace(os.path.join(self.dir, "world.json.tmp"), os.path.join(self.dir, "world.json"))
        open(os.path.join(self.dir, "requests.jsonl"), "w").close()

    def requests(self):
        return [json.loads(line) for line in self.read("requests.jsonl").splitlines()]

    def stop(self):
        self.proc.kill()
        self.proc.wait()
        self.proc.stderr.close()
        shutil.rmtree(self.dir, ignore_errors=True)


class Base(unittest.TestCase):
    def setUp(self):
        self.server = Server()
        self.addCleanup(self.server.stop)
        self.tmp = tempfile.mkdtemp(prefix="pp-romm-test-")
        self.addCleanup(shutil.rmtree, self.tmp, ignore_errors=True)
        self.games, self.run_dir = os.path.join(self.tmp, "games"), os.path.join(self.tmp, "run")
        self.wifi, self.net = os.path.join(self.tmp, "wifi"), os.path.join(self.tmp, "net")
        for d in (self.games, self.run_dir, self.wifi, self.net):
            os.makedirs(d)
        self.lease = os.path.join(self.wifi, "lease")
        open(self.lease, "w").close()
        self.server.world()
        self.seq = 0

    def env(self, **extra):
        e = {"PATH": "/usr/bin:/bin", "PAPERPLANE_GAMES": self.games, "PP_ROMM_RUN": self.run_dir, "PP_PPWIFI_RUN": self.wifi,
             "PP_PPNET_RUN": self.net, "PP_CURL": shutil.which("curl"), "PP_ROMM_TEST_MDNS": self.server.mdns,
             "PP_ROMM_TEST_SCALE": "50", "ASAN_OPTIONS": "detect_leaks=0"}
        e.update(extra)
        return e

    def pp(self, *args, stdin="", **env):
        r = subprocess.run([BIN, *args], input=stdin, capture_output=True, text=True, env=self.env(**env), timeout=HANG_GUARD)
        self.assertNotIn("Sanitizer", r.stderr)
        self.assertNotIn("runtime error", r.stderr)
        return r.returncode

    def kv(self, name):
        try:
            with open(os.path.join(self.run_dir, name)) as fh:
                return dict(line.rstrip("\n").split("=", 1) for line in fh if "=" in line)
        except FileNotFoundError:
            return {}

    def signin(self, address=None, code=CODE, **env):
        self.pp("signin", stdin=f"{address or self.server.url}\n{code}\n", **env)
        return self.kv("signin")["result"]

    def account(self):
        self.put("PaperPlane/accounts/romm.txt", f"url={self.server.url}\ntoken={TOKEN}\n".encode())

    def put(self, rel, data=b"x"):
        p = os.path.join(self.games, rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "wb") as fh:
            fh.write(data)
        return p

    def rows(self, *args):
        self.pp("list", *args)
        with open(os.path.join(self.run_dir, "list.tsv"), encoding="utf-8") as fh:
            rows = [line.rstrip("\n").split("\t") for line in fh]
        st = self.kv("list")
        self.assertEqual(int(st["rows"]), len(rows))
        return st["result"], rows

    def job(self, kind, jid, system, **kw):
        self.seq += 1
        text = "".join(f"{k}={v}\n" for k, v in dict(seq=self.seq, system=system, title="T", **kw).items())
        self.put(f"PaperPlane/romm/queue/{kind}{jid}", text.encode())

    def queue(self):
        return sorted(os.listdir(os.path.join(self.games, "PaperPlane", "romm", "queue")))

    def files(self, rel="Roms"):
        top = os.path.join(self.games, rel)
        return sorted(os.path.relpath(os.path.join(d, n), top) for d, _, names in os.walk(top) for n in names)

    def data(self, rel):
        with open(os.path.join(self.games, rel), "rb") as fh:
            return fh.read()


class TestSignIn(Base):
    def test_a_code_is_changed_for_a_token(self):
        for typed in (self.server.url, f"127.0.0.1:{self.server.port}/", f"fake-romm.local:{self.server.port}"):
            self.assertEqual(self.signin(typed, "abcd-2345"), "ok", typed)
            text = self.data("PaperPlane/accounts/romm.txt").decode()
            self.assertIn(f"token={TOKEN}\n", text)
            self.assertTrue(text.startswith("url=http://"), text)
        log = self.data("PaperPlane/logs/romm.txt").decode()
        for secret in (TOKEN, "2345\n", "127.0.0.1", "fake-romm"):
            self.assertNotIn(secret, log)

    def test_what_is_refused(self):
        self.assertEqual(self.signin(code="ZZZZ9999"), "wrong")
        self.assertEqual(self.signin(code='A","x":"'), "wrong")
        self.assertEqual(self.signin("http://romm.example.com"), "insecure")
        self.assertEqual(self.signin("ftp://192.168.1.2"), "address")
        self.assertEqual(self.signin("user:pw@192.168.1.2"), "address")
        self.assertEqual(self.signin("127.0.0.1:1"), "noconn")
        self.server.world(not_romm=True)
        self.assertEqual(self.signin(), "notromm")
        self.server.world(no_scope=True)
        self.assertEqual(self.signin(), "denied")
        self.assertFalse(os.path.exists(os.path.join(self.games, "PaperPlane/accounts/romm.txt")))
        self.server.world()
        os.unlink(self.lease)
        self.assertEqual(self.signin(), "noconn")
        self.assertEqual(self.server.requests(), [])


class TestLists(Base):
    def setUp(self):
        super().setUp()
        self.account()

    def test_systems_only_what_plays_here(self):
        self.server.world(platforms=[platform(1, "ps2"), platform(2, "psx", name="PlayStation"), platform(3, "gba", name="Game Boy Advance", roms=7),
                                     platform(4, "genesis-slash-megadrive", "megadrive"), platform(5, "odd", "wonderswancolor"),
                                     platform(6, "snes", roms=0), platform(7, "win", "windows")])
        res, rows = self.rows("systems")
        self.assertEqual(res, "ok")
        self.assertEqual([(r[0], r[2], r[3]) for r in rows], [("3", "7", "GBA"), ("4", "1", "MD"), ("2", "1", "PS"), ("5", "1", "WSC")])
        self.assertEqual(rows[0][6], "Game Boy Advance")

    def test_games_over_several_pages_with_what_is_here(self):
        roms = [rom(i, 1, f"Game {i:03}.gba", f"Game {i:03}") for i in range(1, 251)]
        roms[4]["fs_name"] = roms[4]["files"][0]["name"] = "Game\t5.xyz"
        self.server.world(platforms=[platform(1, "gba")], roms=roms)
        self.put("Roms/gba/Game 002.gba")
        self.put("Roms/Game Boy Advance (GBA)/Game 003.gba")
        self.job("g", 4, "GBA")
        res, rows = self.rows("games", "1", "GBA")
        self.assertEqual((res, len(rows)), ("ok", 250))
        self.assertEqual([r[1] for r in rows[:6]], ["0", "1", "1", "3", "2", "0"])
        self.assertEqual(len([r for r in self.server.requests() if "/api/roms?" in r["path"]]), 3)

    def test_a_game_of_several_files_is_its_folder(self):
        files = [{"id": 11, "name": "Final (Disc 1).chd", "size": 10}, {"id": 12, "name": "Final (Disc 2).chd", "size": 10},
                 {"id": 13, "name": "manual.pdf", "size": 99, "category": "manual"}]
        nested = [{"id": 21, "name": "Wip3out.chd", "size": 10}, {"id": 22, "name": "Map.pdf", "size": 9, "category": "walkthrough"}]
        self.server.world(platforms=[platform(1, "psx")], roms=[rom(1, 1, "Final", "Final", files), rom(2, 1, "Wip", "Wip", nested)])
        self.put("Roms/psx/Final/Final (Disc 1).chd")
        _, rows = self.rows("games", "1", "PS")
        self.assertEqual([(r[1], r[2], r[4]) for r in rows], [("1", "20", "Final"), ("0", "10", "Wip3out.chd")])

    def test_bios_with_what_is_here(self):
        fw = [dict(id=1, platform=1, name="SCPH1001.BIN", hex="aabb"), dict(id=2, platform=1, name="scph5501.bin", hex="ccdd"),
              dict(id=3, platform=1, name="scph7001.bin", hex="eeff"), dict(id=4, platform=2, name="dc_boot.bin", hex="0102"),
              dict(id=5, platform=3, name="ps2.bin", hex="00")]
        self.server.world(platforms=[platform(1, "psx", bios=3), platform(2, "dc", bios=1, roms=0), platform(3, "ps2", bios=1)], firmware=fw)
        self.put("Bios/scph1001.bin", b"\xaa\xbb")
        self.put("Bios/scph5501.bin", b"\xcc\xde")
        self.put("Bios/dc/dc_boot.bin", b"\x01\x02")
        res, rows = self.rows("bios")
        self.assertEqual(res, "ok")
        self.assertEqual([(r[0], r[1], r[4]) for r in rows], [("4", "1", "dc_boot.bin"), ("1", "1", "scph1001.bin"), ("2", "4", "scph5501.bin"),
                                                             ("3", "0", "scph7001.bin")])
        self.assertEqual(rows[1][6], "SCPH1001.BIN")

    def test_a_token_taken_back(self):
        self.server.world(token="other")
        self.assertEqual(self.rows("systems")[0], "login")
        os.unlink(os.path.join(self.games, "PaperPlane/accounts/romm.txt"))
        self.assertEqual(self.rows("systems")[0], "login")


class TestDownloads(Base):
    def setUp(self):
        super().setUp()
        self.account()

    def start(self, code=0, **env):
        self.assertEqual(self.pp("start", **env), code)
        return self.kv("state")

    def spawn(self, **env):
        p = subprocess.Popen([BIN, "start"], env=self.env(**env), stderr=subprocess.PIPE)
        self.addCleanup(p.stderr.close)
        self.addCleanup(lambda: p.poll() is None and p.kill())
        return p

    def wait(self, pred):
        deadline = time.monotonic() + HANG_GUARD
        while not pred():
            self.assertLess(time.monotonic(), deadline, self.kv("state"))
            time.sleep(0.02)

    def test_a_game_with_its_cover(self):
        self.server.world(platforms=[platform(1, "gba")],
                          roms=[rom(1, 1, "Wario & Luigi #1 (USA).gba", "Wario", cover="/assets/romm/resources/r/1/big.png?ts=2 3",
                                    cover_small="r/1/small.png"),
                                rom(2, 1, "Zelda.gba", "Zelda", cover="r/none.png")],
                          covers={"r/1/big.png": png(1400, 1400).hex(), "r/1/small.png": png(200, 200).hex()})
        self.job("g", 1, "GBA")
        self.job("g", 2, "GBA")
        s = self.start()
        self.assertEqual((s["state"], s["done"], s["total"], s["failed"], s["gen"], s["changed"]), ("done", "2", "2", "0", "2", "GBA"))
        self.assertEqual(self.files(), ["gba/Wario & Luigi #1 (USA).gba", "gba/Zelda.gba", "gba/boxart/Wario & Luigi #1 (USA).png"])
        self.assertEqual(self.data("Roms/gba/boxart/Wario & Luigi #1 (USA).png"), png(200, 200))
        self.assertEqual(len(self.data("Roms/gba/Zelda.gba")), 5000)
        self.assertEqual(self.queue(), [])
        self.assertFalse(os.path.exists(os.path.join(self.games, "Roms/.pp-romm")))

    def test_box_art_off_and_one_that_is_there(self):
        self.server.world(platforms=[platform(1, "gba")], roms=[rom(1, 1, "A.gba", cover="a.png"), rom(2, 1, "B.gba", cover="a.png")],
                          covers={"a.png": png(9, 9).hex()})
        self.put("Roms/gba/boxart/A.jpg", b"mine")
        self.job("g", 1, "GBA")
        self.start()
        self.assertEqual(self.files(), ["gba/A.gba", "gba/boxart/A.jpg"])
        self.put("PaperPlane/romm/settings.txt", b"boxart=off\n")
        self.job("g", 2, "GBA")
        self.start()
        self.assertNotIn("gba/boxart/B.png", self.files())

    def test_discs_go_in_a_folder_with_a_playlist(self):
        files = [{"id": 12, "name": "FF (Disc 2).cue", "size": 50}, {"id": 13, "name": "FF (Disc 2).bin", "size": 700},
                 {"id": 10, "name": "FF (Disc 1).cue", "size": 50}, {"id": 11, "name": "FF (Disc 1).bin", "size": 700}]
        one = [{"id": 20, "name": "Crash.cue", "size": 50}, {"id": 21, "name": "Crash (Track 1).bin", "size": 70},
               {"id": 22, "name": "Crash (Track 2).bin", "size": 70}]
        self.server.world(platforms=[platform(1, "psx")], roms=[rom(1, 1, "FF", "FF", files, cover="c.png"), rom(2, 1, "Crash", "Crash", one)],
                          covers={"c.png": png(9, 9).hex()})
        self.job("g", 1, "PS")
        self.job("g", 2, "PS")
        self.assertEqual(self.start()["state"], "done")
        self.assertEqual(self.data("Roms/psx/FF/FF.m3u"), b"FF (Disc 1).cue\nFF (Disc 2).cue\n")
        self.assertIn("psx/FF/boxart/FF.png", self.files())
        self.assertEqual(sorted(os.listdir(os.path.join(self.games, "Roms/psx/Crash"))), ["Crash (Track 1).bin", "Crash (Track 2).bin", "Crash.cue"])

    def test_it_goes_on_where_a_transfer_was_cut(self):
        big = [{"id": 10, "name": "Big.iso", "size": 900000}]
        self.server.world(platforms=[platform(1, "psp")], roms=[rom(1, 1, "Big.iso", files=big)], cut={"f10": {"bytes": 300000, "times": 2}})
        self.job("g", 1, "PSP")
        self.assertEqual(self.start()["state"], "done")
        got = [r["range"] for r in self.server.requests() if "/content/" in r["path"]]
        self.assertEqual(got[0], None)
        self.assertRegex(got[1], r"bytes=[1-9]\d*-")
        want = b"".join(hashlib.sha256(f"10:{i}".encode()).digest() for i in range(900000 // 32 + 1))[:900000]
        self.assertEqual(self.data("Roms/psp/Big.iso"), want)

    def test_a_server_without_ranges_starts_again(self):
        self.server.world(platforms=[platform(1, "psp")], roms=[rom(1, 1, "Big.iso", files=[{"id": 10, "name": "Big.iso", "size": 900000}])],
                          cut={"f10": {"bytes": 300000, "times": 1}}, no_ranges=True)
        self.job("g", 1, "PSP")
        self.assertEqual(self.start()["state"], "done")
        self.assertEqual(len(self.data("Roms/psp/Big.iso")), 900000)

    def test_held_ended_and_gone_on_with(self):
        self.server.world(platforms=[platform(1, "psp")], roms=[rom(1, 1, "Big.iso", files=[{"id": 10, "name": "Big.iso", "size": 200000}])],
                          slow={"f10": {"bytes": 2000, "s": 0.02}})
        self.job("g", 1, "PSP")
        p = self.spawn()
        self.wait(lambda: 0 < int(self.kv("state").get("bytes", 0)) < 200000)
        self.assertEqual(os.getpgid(p.pid), p.pid)
        self.assertEqual(self.kv("state")["size"], "200000")
        p.send_signal(signal.SIGTERM)
        self.assertEqual(p.wait(HANG_GUARD), 0)
        self.assertEqual(self.kv("state")["state"], "stopped")
        self.assertEqual(self.queue(), ["g1"])
        self.assertEqual(self.files(), [".pp-romm/g1/Big.iso"])
        self.assertEqual(self.start()["state"], "done")
        self.assertEqual(self.files(), ["psp/Big.iso"])
        self.assertRegex([r["range"] for r in self.server.requests() if "/content/" in r["path"]][-1], r"bytes=[1-9]")

    def test_stop_drops_the_queue(self):
        self.server.world(platforms=[platform(1, "psp")], roms=[rom(1, 1, "Big.iso", files=[{"id": 10, "name": "Big.iso", "size": 200000}])],
                          slow={"f10": {"bytes": 2000, "s": 0.02}})
        self.job("g", 1, "PSP")
        self.job("g", 2, "PSP")
        p = self.spawn()
        self.wait(lambda: int(self.kv("state").get("bytes", 0)) > 0)
        p.send_signal(signal.SIGUSR1)
        self.assertEqual(p.wait(HANG_GUARD), 0)
        self.assertEqual((self.queue(), self.files()), ([], []))

    def test_one_taken_out_of_the_queue_is_cancelled(self):
        self.server.world(platforms=[platform(1, "psp")], roms=[rom(1, 1, "Big.iso", files=[{"id": 10, "name": "Big.iso", "size": 900000}]),
                                                                 rom(2, 1, "B.iso")], slow={"f10": {"bytes": 2000, "s": 0.02}})
        self.job("g", 1, "PSP")
        self.job("g", 2, "PSP")
        p = self.spawn()
        self.wait(lambda: int(self.kv("state").get("bytes", 0)) > 0)
        os.unlink(os.path.join(self.games, "PaperPlane/romm/queue/g1"))
        self.assertEqual(p.wait(HANG_GUARD), 0)
        s = self.kv("state")
        self.assertEqual((s["state"], s["done"], s["failed"], self.files()), ("done", "1", "0", ["psp/B.iso"]))

    def test_one_that_fails_does_not_stop_the_others(self):
        roms = [rom(1, 1, "A.xyz"), rom(3, 1, "C.gba"), rom(4, 1, "../../evil.gba"), rom(5, 1, ".hidden.gba")]
        self.server.world(platforms=[platform(1, "gba")], roms=roms)
        for i in (1, 2, 4, 5, 3):
            self.job("g", i, "GBA")
        s = self.start()
        self.assertEqual((s["state"], s["done"], s["failed"]), ("done", "5", "4"))
        self.assertEqual(self.files(), ["gba/C.gba"])
        self.assertFalse(os.path.exists(os.path.join(self.tmp, "evil.gba")))

    def test_why_it_stops(self):
        self.server.world(platforms=[platform(1, "gba")], roms=[rom(1, 1, "A.gba")])
        self.job("g", 1, "GBA")
        s = self.start(1, PP_ROMM_TEST_FREE="1000")
        self.assertEqual((s["state"], s["reason"]), ("failed", "full"))
        os.unlink(self.lease)
        s = self.start(1, PP_ROMM_TEST_SCALE="1000")
        self.assertEqual((s["state"], s["reason"]), ("failed", "wifi"))
        open(self.lease, "w").close()
        self.server.world(token="other")
        s = self.start(1)
        self.assertEqual((s["state"], s["reason"]), ("failed", "login"))
        self.assertEqual(self.queue(), ["g1"])

    def test_wifi_that_comes_back(self):
        self.server.world(platforms=[platform(1, "gba")], roms=[rom(1, 1, "A.gba")], down=2)
        self.job("g", 1, "GBA")
        os.unlink(self.lease)
        p = self.spawn()
        self.wait(lambda: self.kv("state").get("reason") == "wifi")
        self.assertEqual(self.kv("state")["state"], "waiting")
        open(self.lease, "w").close()
        self.assertEqual(p.wait(HANG_GUARD), 0)
        self.assertEqual(self.files(), ["gba/A.gba"])

    def test_nothing_on_the_card_is_replaced(self):
        self.server.world(platforms=[platform(1, "gba")], roms=[rom(1, 1, "A.gba")])
        self.put("Roms/gba/A.gba", b"mine")
        self.job("g", 1, "GBA")
        self.start()
        self.assertEqual(self.data("Roms/gba/A.gba"), b"mine")

    def test_into_the_folder_the_games_are_in(self):
        self.server.world(platforms=[platform(1, "wonderswan-color")], roms=[rom(1, 1, "A.wsc")])
        self.put("Roms/wswanc/B.wsc")
        self.job("g", 1, "WSC")
        self.start()
        self.assertEqual(self.files(), ["wswanc/A.wsc", "wswanc/B.wsc"])

    def test_arcade_sets_keep_their_names(self):
        self.server.world(platforms=[platform(1, "arcade", "fbneo")], roms=[rom(1, 1, "mslug.zip", "Metal Slug"), rom(2, 1, "sf2.zip", "Street Fighter II")])
        self.assertEqual([r[3:5] for r in self.rows("systems")[1]], [["ARCADE", ""]])
        os.makedirs(os.path.join(self.games, "Roms", "arcade"))  # as the menu makes it
        self.job("g", 1, "ARCADE")
        self.start()
        self.assertEqual(self.files(), ["arcade/mslug.zip"])
        os.unlink(os.path.join(self.games, "Roms/arcade/mslug.zip"))
        self.put("Roms/fbneo/kof98.zip")  # a card from Knulli
        self.job("g", 2, "ARCADE")
        self.start()
        self.assertEqual(self.files(), ["fbneo/kof98.zip", "fbneo/sf2.zip"])

    def test_bios_checked_by_its_crc(self):
        fw = [dict(id=1, platform=1, name="SCPH1001.BIN", size=524288), dict(id=2, platform=1, name="scph5501.bin", size=100, crc="00000001")]
        self.server.world(platforms=[platform(1, "psx", bios=2)], firmware=fw)
        _, rows = self.rows("bios")
        for r in rows:
            self.job("b", r[0], r[3], name=r[4], crc=r[5], size=r[2], **{"from": r[6]})
        s = self.start()
        self.assertEqual((s["state"], s["done"], s["failed"], s["changed"]), ("done", "2", "1", ""))
        self.assertEqual(self.files("Bios"), ["scph1001.bin"])
        self.assertEqual(len(self.data("Bios/scph1001.bin")), 524288)
        self.assertEqual(self.rows("bios")[1][0][1], "1")

    def test_a_system_with_a_bios_folder_of_its_own(self):
        """The Amiga's Kickstart files: Bios/amiga, where the menu gives its core its files."""
        self.server.world(platforms=[platform(1, "amiga", bios=1)], firmware=[dict(id=1, platform=1, name="kick34005.A500", hex="aabb")])
        r = self.rows("bios")[1][0]
        self.assertEqual((r[1], r[3]), ("0", "AMIGA"))
        self.job("b", r[0], r[3], name=r[4], crc=r[5], size=r[2], **{"from": r[6]})
        self.assertEqual(self.start()["done"], "1")
        self.assertEqual(self.data("Bios/amiga/kick34005.A500"), b"\xaa\xbb")
        self.assertEqual(self.rows("bios")[1][0][1], "1")


if __name__ == "__main__":
    unittest.main()
