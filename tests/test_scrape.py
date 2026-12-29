#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Host tests of the scraper, pp-scrape (src/scrape/pp_scrape.c), against a stand-in ScreenScraper
(tests/scrape/fake_screenscraper.py: HTTPS with a test CA, the host's curl). Never the real API, never a real key:
out/host/pp-scrape-host is built with tests/scrape/fake-key.env (make scrape-host).

Run with: python3 -I tests/test_scrape.py"""
import json
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import time
import unittest
import zipfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
BIN = os.path.join(ROOT, "out", "host", "pp-scrape-host")
NOKEY_BIN = os.path.join(ROOT, "out", "host", "pp-scrape-nokey")
FAKE = os.path.join(HERE, "scrape", "fake_screenscraper.py")
sys.path.insert(0, os.path.join(ROOT, "scripts"))
from systems_list import folder_of  # noqa: E402
sys.dont_write_bytecode = True
import ss_key  # noqa: E402
import ss_key_guard  # noqa: E402

KEY_FILE = os.path.join(HERE, "scrape", "fake-key.env")


def fake_key():
    """The stand-in key's two values, read from its file (so that no other tracked file holds them)."""
    with open(KEY_FILE) as fh:
        kv = dict(line.strip().split("=", 1) for line in fh if "=" in line and not line.startswith("#"))
    return [kv[k].strip('"') for k in ss_key.KEYS]


DEV = fake_key()
USER, PASSWORD = "tester", "s3cret-pw&x"
HANG_GUARD = 60  # s: far past any run here (each takes well under a second of work)

# ScreenScraper system IDs (src/scrape/ss_ident.c)
MD, GBA, GB, GBC, PS, ARCADE, NEOGEO = 1, 12, 9, 10, 57, 75, 142


def crc(data):
    return f"{zlib.crc32(data) & 0xFFFFFFFF:08X}"


def game(gid, system, data, romnom, **kw):
    g = {"id": gid, "system": system, "crc": crc(data) if data is not None else "", "romnom": romnom,
         "size": len(data) if data is not None else 0, "noms": {"wor": f"Game {gid}"}, "synopsis": {"en": f"About game {gid}."},
         "note": 16, "dates": {"us": "1991-06-23"}, "developer": "Dev & Co", "publisher": "Pub", "players": "1-2",
         "genre": {"en": "Platform"}, "media": [["box-2D", "us"], ["ss", "wor"], ["support-texture", "us"],
                                                ["video-normalized", ""]]}
    g.update(kw)
    return g


class Server:
    """The stand-in, one per test class: its world rewritten by each test."""

    def __init__(self):
        self.dir = tempfile.mkdtemp(prefix="pp-fake-ss-")
        self.proc = subprocess.Popen([sys.executable, "-I", FAKE, self.dir], stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        port = os.path.join(self.dir, "port")
        deadline = time.monotonic() + HANG_GUARD
        while not os.path.exists(port):
            if self.proc.poll() is not None or time.monotonic() > deadline:
                raise RuntimeError("fake server did not start: " + self.proc.stderr.read().decode(errors="replace"))
            time.sleep(0.02)
        with open(port) as fh:
            self.port = int(fh.read())
        self.host = f"127.0.0.1:{self.port}"

    def world(self, **w):
        base = {"dev": DEV, "users": {USER: PASSWORD}, "games": [],
                "quota": {"maxthreads": 1, "maxrequestspermin": 0, "maxrequestsperday": 20000, "requeststoday": 0,
                          "requestskotoday": 0, "maxrequestskoperday": 2000, "maxdownloadspeed": 0}}
        base.update(w)
        with open(os.path.join(self.dir, "world.json.tmp"), "w") as fh:
            json.dump(base, fh)
        os.replace(os.path.join(self.dir, "world.json.tmp"), os.path.join(self.dir, "world.json"))
        open(os.path.join(self.dir, "requests.jsonl"), "w").close()

    def requests(self):
        with open(os.path.join(self.dir, "requests.jsonl")) as fh:
            return [json.loads(line) for line in fh if line.strip()]

    def stop(self):
        self.proc.kill()
        self.proc.wait()
        shutil.rmtree(self.dir, ignore_errors=True)


class Base(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.server = Server()

    @classmethod
    def tearDownClass(cls):
        cls.server.stop()

    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="pp-scrape-test-")
        self.games = os.path.join(self.tmp, "games")
        self.run = os.path.join(self.tmp, "run")
        self.wifi = os.path.join(self.tmp, "ppwifi")
        self.net = os.path.join(self.tmp, "ppnet")
        for d in (self.games, self.run, self.wifi, self.net):
            os.makedirs(d)
        open(os.path.join(self.wifi, "lease"), "w").close()
        open(os.path.join(self.net, "clock"), "w").close()
        self.server.world()

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def env(self, **extra):
        e = {"PATH": "/usr/bin:/bin", "PAPERPLANE_GAMES": self.games, "PP_SCRAPE_RUN": self.run, "PP_PPWIFI_RUN": self.wifi,
             "PP_PPNET_RUN": self.net, "PP_CURL": shutil.which("curl") or "/usr/bin/curl",
             "PP_SS_API": f"https://{self.server.host}/api2/", "PP_SS_CACERT": os.path.join(self.server.dir, "ca.pem"),
             "PP_SS_HOST": self.server.host, "PP_SCRAPE_TEST_PACE_MS": "0", "PP_SCRAPE_TEST_SCALE": "1000",
             "PP_PAPERPLANE_RELEASE": os.path.join(self.tmp, "release"), "ASAN_OPTIONS": "detect_leaks=0"}
        e.update(extra)
        return e

    def rom(self, system, name, data):
        p = os.path.join(self.games, "Roms", folder_of(system), name)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "wb") as fh:
            fh.write(data)
        return p

    def settings(self, **kw):
        s = {"boxart": "on", "screenshot": "off", "label": "on", "video": "off", "rating": "on", "synopsis": "on",
             "overwrite": "off", "region": "auto", "systems": "all"}
        s.update(kw)
        d = os.path.join(self.games, "PaperPlane", "scraper")
        os.makedirs(d, exist_ok=True)
        with open(os.path.join(d, "settings.txt"), "w") as fh:
            fh.write("".join(f"{k}={v}\n" for k, v in s.items()))

    def account(self, user=USER, password=PASSWORD):
        d = os.path.join(self.games, "PaperPlane", "accounts")
        os.makedirs(d, exist_ok=True)
        with open(os.path.join(d, "screenscraper.txt"), "w") as fh:
            fh.write(f"user={user}\npassword={password}\n")

    def signin(self, user=USER, password=PASSWORD, **env):
        r = subprocess.run([BIN, "signin"], input=f"{user}\n{password}\n", capture_output=True, text=True, env=self.env(**env),
                           timeout=HANG_GUARD)
        return r.returncode, self.kv(os.path.join(self.run, "signin"))

    def start(self, lang="en", **env):
        return subprocess.Popen([BIN, "start", "--lang", lang], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
                                env=self.env(**env))

    def run_to_end(self, lang="en", **env):
        p = self.start(lang, **env)
        out, err = p.communicate(timeout=HANG_GUARD)
        self.assertNotIn("ERROR: AddressSanitizer", err)
        self.assertNotIn("runtime error", err)
        return p.returncode, self.state()

    def kv(self, path):
        try:
            with open(path) as fh:
                return dict(line.rstrip("\n").split("=", 1) for line in fh if "=" in line)
        except FileNotFoundError:
            return {}

    def state(self):
        return self.kv(os.path.join(self.run, "state"))

    def wait_state(self, pred, p=None):
        deadline = time.monotonic() + HANG_GUARD
        while True:
            s = self.state()
            if pred(s):
                return s
            if p is not None and p.poll() is not None:
                self.fail(f"pp-scrape ended ({p.returncode}) before the state was seen: {s}")
            if time.monotonic() > deadline:  # hang guard: the wait has ended long before this
                self.fail(f"state not seen: {s}")
            time.sleep(0.02)

    def gamelist(self, system):
        with open(os.path.join(self.games, "Roms", folder_of(system), "gamelist.xml"), encoding="utf-8") as fh:
            return fh.read()

    def media(self, system, sub):
        d = os.path.join(self.games, "Roms", folder_of(system), sub)
        return sorted(os.listdir(d)) if os.path.isdir(d) else []

    def calls(self, endpoint):
        return [r for r in self.server.requests() if r["path"].endswith(endpoint)]

    def journal_files(self):
        d = os.path.join(self.games, "PaperPlane", "scraper", "run")
        return sorted(os.listdir(d)) if os.path.isdir(d) else []

    def temp_files(self):
        found = []
        for dp, dn, fn in os.walk(self.games):
            found += [os.path.join(dp, n) for n in fn if n.startswith(".pp-tmp-")]
        return found


class TestSignIn(Base):
    def test_right_password_is_saved_and_the_quota_shown(self):
        rc, res = self.signin()
        self.assertEqual(rc, 0)
        self.assertEqual(res["result"], "ok")
        self.assertEqual(res["max"], "20000")
        with open(os.path.join(self.games, "PaperPlane", "accounts", "screenscraper.txt")) as fh:
            self.assertEqual(fh.read(), f"user={USER}\npassword={PASSWORD}\n")
        q = self.calls("ssuserInfos.php")[0]["query"]
        # the key from the build's header, unscrambled; the password sent as typed (URL-encoded on the way)
        self.assertEqual([q["devid"], q["devpassword"], q["ssid"], q["sspassword"]], DEV + [USER, PASSWORD])
        self.assertEqual(q["output"], "json")
        self.assertTrue(q["softname"].startswith("PaperPlane-"), q["softname"])

    def test_softname_has_the_release_version(self):
        with open(os.path.join(self.tmp, "release"), "w") as fh:
            fh.write('NAME=PaperPlane\nVERSION="0.3.1"\n')
        self.signin()
        self.assertEqual(self.calls("ssuserInfos.php")[0]["query"]["softname"], "PaperPlane-0.3.1")

    def test_wrong_password_is_not_saved(self):
        rc, res = self.signin(password="nope")
        self.assertNotEqual(rc, 0)
        self.assertEqual(res["result"], "wrong")
        self.assertFalse(os.path.exists(os.path.join(self.games, "PaperPlane", "accounts", "screenscraper.txt")))

    def test_refused_key_says_unavailable(self):
        self.server.world(dev=["other", "key"])
        self.assertEqual(self.signin()[1]["result"], "unavailable")

    def test_blocked_version(self):
        self.server.world(forced={"*": [{"status": 426, "body": "obsolete"}]})
        self.assertEqual(self.signin()[1]["result"], "update")

    def test_busy_and_down(self):
        self.server.world(forced={"*": [{"status": 401}]})
        self.assertEqual(self.signin()[1]["result"], "busy")
        self.server.world(forced={"*": [{"status": 423}]})
        self.assertEqual(self.signin()[1]["result"], "down")

    def test_no_lease_is_no_connection_and_no_request(self):
        os.remove(os.path.join(self.wifi, "lease"))
        self.assertEqual(self.signin()[1]["result"], "noconn")
        self.assertEqual(self.server.requests(), [])

    def test_clock_before_the_floor(self):
        self.assertEqual(self.signin(PP_SCRAPE_TEST_NOW="1700000000")[1]["result"], "clock")
        self.assertEqual(self.server.requests(), [])

    def test_wrong_ca_is_no_connection(self):
        self.assertEqual(self.signin(PP_SS_CACERT=os.path.join(self.server.dir, "other-ca.pem"))[1]["result"], "noconn")


class TestRun(Base):
    def setUp(self):
        super().setUp()
        self.account()

    def test_found_by_crc_writes_ticked_media_and_texts(self):
        data = b"sonic" * 100
        self.rom("MD", "Sonic (USA).md", data)
        self.server.world(games=[game(3, MD, data, "Sonic (USA).md", synopsis={"en": "Fast &lt;blue&gt; &amp; &quot;hedgehog&quot;."})])
        self.settings()
        rc, st = self.run_to_end()
        self.assertEqual(rc, 0, st)
        self.assertEqual((st["state"], st["done"], st["total"], st["found"]), ("done", "1", "1", "1"))
        self.assertEqual(self.media("MD", "boxart"), ["Sonic (USA).jpg"])
        self.assertEqual(self.media("MD", "labels"), ["Sonic (USA).png"])
        self.assertEqual(self.media("MD", "screenshots"), [])  # off by default
        self.assertEqual(self.media("MD", "video"), [])
        q = self.calls("jeuInfos.php")[0]["query"]
        self.assertEqual((q["crc"], q["romnom"], q["romtaille"], q["systemeid"]), (crc(data), "Sonic (USA).md", "500", "1"))
        box = [r["query"] for r in self.calls("mediaJeu.php") if r["query"]["media"].startswith("box-2D")][0]
        self.assertEqual((box["maxwidth"], box["maxheight"], box["outputformat"], box["media"]), ("640", "640", "jpg", "box-2D(us)"))
        label = [r["query"] for r in self.calls("mediaJeu.php") if r["query"]["media"].startswith("support-texture")][0]
        self.assertEqual(label["outputformat"], "png")
        xml = self.gamelist("MD")
        self.assertIn('<game id="3" source="ScreenScraper.fr">', xml)
        self.assertIn("<path>./Sonic (USA).md</path>", xml)
        self.assertIn("<name>Game 3</name>", xml)
        self.assertIn("<desc>Fast &lt;blue&gt; &amp; &quot;hedgehog&quot;.</desc>", xml)
        self.assertIn("<rating>0.80</rating>", xml)
        self.assertIn("<releasedate>19910623T000000</releasedate>", xml)
        self.assertIn("<developer>Dev &amp; Co</developer>", xml)
        self.assertIn("<thumbnail>./boxart/Sonic (USA).jpg</thumbnail>", xml)
        # The menu's info index (src/features/ppinfo.h), written with the gamelist: the game's name, rating, synopsis and year.
        with open(os.path.join(self.games, "PaperPlane", "Cache", "Info", "MD.ppi"), "rb") as fh:
            ppi = fh.read()
        self.assertEqual(ppi[:8], b"PPINFO3\0")
        self.assertEqual(int.from_bytes(ppi[28:32], "little"), 1)
        self.assertEqual(ppi[40 + 6], 8)  # 0.80: four stars, in half stars
        self.assertEqual(int.from_bytes(ppi[40 + 14:40 + 16], "little"), 1991)  # <releasedate>19910623T000000
        self.assertTrue(ppi.endswith(b"Sonic (USA).mdGame 3Fast <blue> & \"hedgehog\"."))
        self.assertEqual(self.journal_files(), [])  # a finished run leaves no job
        self.assertEqual(self.temp_files(), [])

    def test_a_game_with_thousands_of_known_roms(self):
        # over the 32,768 tokens and the 4 MB a reply could once have: only the file's own entries are kept
        data = b"mario" * 100
        self.rom("GBA", "Big.gba", data)
        self.server.world(games=[game(4, GBA, data, "Big.gba", roms=12000, hacks=6000)])
        self.settings()
        rc, st = self.run_to_end()
        self.assertEqual((rc, st["state"], st["found"], st["failed"]), (0, "done", "1", "0"), st)
        self.assertEqual(self.media("GBA", "boxart"), ["Big.jpg"])
        self.assertIn("<name>Game 4</name>", self.gamelist("GBA"))

    def test_a_hack_has_its_own_name(self):
        data = b"hacked" * 100
        self.rom("GBA", "my hack.gba", data)
        self.server.world(games=[game(4, GBA, data, "my hack.gba", roms=300,
                                      rom={"romfilename": "Strange World (Game4 Hack).gba", "romcrc": crc(data), "hack": "0"})])
        self.settings()
        rc, st = self.run_to_end()
        self.assertEqual((rc, st["state"], st["found"], st["failed"]), (0, "done", "1", "0"), st)
        xml = self.gamelist("GBA")
        self.assertIn("<path>./my hack.gba</path>", xml)
        self.assertIn("<name>Strange World</name>", xml)

    def test_a_reply_over_12_mb_is_refused_and_the_next_game_goes_on(self):
        data = b"huge" * 100
        self.rom("GBA", "A.gba", data)
        self.rom("GBA", "B.gba", data + b"1")
        self.server.world(games=[game(4, GBA, data, "A.gba", roms=40000), game(5, GBA, data + b"1", "B.gba")])
        self.settings()
        rc, st = self.run_to_end()
        self.assertEqual((rc, st["state"], st["found"], st["failed"]), (0, "done", "1", "1"), st)
        self.assertEqual(self.media("GBA", "boxart"), ["B.jpg"])

    def test_nothing_missing_makes_no_request(self):
        data = b"x" * 64
        self.rom("GBA", "Game.gba", data)
        for sub, name in (("boxart", "Game.png"), ("labels", "Game.jpg")):
            self.rom("GBA", f"{sub}/{name}", b"old")
        with open(os.path.join(self.games, "Roms", "gba", "gamelist.xml"), "w") as fh:
            fh.write('<?xml version="1.0"?>\n<gameList>\n\t<game>\n\t\t<path>./Game.gba</path>\n\t\t<desc>Mine</desc>\n'
                     "\t\t<rating>0.5</rating>\n\t</game>\n</gameList>\n")
        self.server.world(games=[game(5, GBA, data, "Game.gba")])
        self.settings()
        rc, st = self.run_to_end()
        self.assertEqual((st["state"], st["skipped"], st["found"]), ("done", "1", "0"))
        self.assertEqual(self.calls("jeuInfos.php"), [])

    def test_overwrite_replaces_media_and_texts(self):
        data = b"y" * 77
        self.rom("GBA", "Game.gba", data)
        self.rom("GBA", "boxart/Game.png", b"old")  # the index takes .png first: replaced by the new .jpg
        with open(os.path.join(self.games, "Roms", "gba", "gamelist.xml"), "w") as fh:
            fh.write('<?xml version="1.0"?>\n<gameList>\n\t<game>\n\t\t<path>./Game.gba</path>\n\t\t<desc>Old</desc>\n'
                     "\t\t<favorite>true</favorite>\n\t</game>\n</gameList>\n")
        self.server.world(games=[game(5, GBA, data, "Game.gba", synopsis={"en": "English.", "es": "Español."})])
        self.settings(overwrite="on")
        self.run_to_end(lang="es")
        self.assertEqual(self.media("GBA", "boxart"), ["Game.jpg"])
        xml = self.gamelist("GBA")
        self.assertIn("<desc>Español.</desc>", xml)
        self.assertNotIn("Old", xml)
        self.assertIn("<favorite>true</favorite>", xml)

    def test_language_falls_back_to_english_only(self):
        data = b"z" * 50
        self.rom("GBA", "A.gba", data)
        self.rom("GBA", "B.gba", data + b"1")
        self.server.world(games=[game(1, GBA, data, "A.gba", synopsis={"en": "English A.", "fr": "Français A."}),
                                 game(2, GBA, data + b"1", "B.gba", synopsis={"fr": "Français B."})])
        self.settings()
        self.run_to_end(lang="zh")
        xml = self.gamelist("GBA")
        self.assertIn("<desc>English A.</desc>", xml)
        self.assertNotIn("Français", xml)

    def test_region_from_the_file_name_then_the_setting(self):
        data = b"r" * 40
        media = [["box-2D", "jp"], ["box-2D", "eu"], ["box-2D", "us"]]
        self.rom("MD", "Game (Europe).md", data)
        self.rom("MD", "Other.md", data + b"2")
        self.server.world(games=[game(7, MD, data, "Game (Europe).md", media=media),
                                 game(8, MD, data + b"2", "Other.md", media=media)])
        self.settings(label="off", rating="off", synopsis="off")
        self.run_to_end()
        boxes = sorted(r["query"]["media"] + "/" + r["query"]["jeuid"] for r in self.calls("mediaJeu.php"))
        self.assertEqual(boxes, ["box-2D(eu)/7", "box-2D(us)/8"])  # Auto: the tag, else USA first
        shutil.rmtree(os.path.join(self.games, "Roms", "megadrive", "boxart"))
        self.server.world(games=[game(7, MD, data, "Game (Europe).md", media=media),
                                 game(8, MD, data + b"2", "Other.md", media=media)])
        self.settings(label="off", rating="off", synopsis="off", region="jp")
        self.run_to_end()
        boxes = sorted(r["query"]["media"] for r in self.calls("mediaJeu.php"))
        self.assertEqual(boxes, ["box-2D(jp)", "box-2D(jp)"])

    def test_screenshot_and_video_in_the_same_pass(self):
        data = b"v" * 30
        self.rom("GBA", "V.gba", data)
        self.server.world(games=[game(9, GBA, data, "V.gba")])
        self.settings(boxart="off", label="off", rating="off", synopsis="off", screenshot="on", video="on")
        self.run_to_end()
        self.assertEqual(self.media("GBA", "screenshots"), ["V.png"])
        self.assertEqual(self.media("GBA", "video"), ["V.mp4"])
        v = [r["query"] for r in self.calls("mediaVideoJeu.php")]
        self.assertEqual([q["media"] for q in v], ["video-normalized"])
        self.assertNotIn("maxwidth", v[0])
        xml = self.gamelist("GBA")
        self.assertIn("<image>./screenshots/V.png</image>", xml)
        self.assertIn("<video>./video/V.mp4</video>", xml)

    def test_video_over_64_mb_is_not_fetched(self):
        data = b"w" * 30
        self.rom("GBA", "W.gba", data)
        self.server.world(games=[game(10, GBA, data, "W.gba", media=[["video", ""]], media_size={"video": 70 << 20})])
        self.settings(boxart="off", label="off", rating="off", synopsis="off", video="on")
        rc, st = self.run_to_end()
        self.assertEqual((st["state"], st["found"]), ("done", "1"))
        self.assertEqual(self.calls("mediaVideoJeu.php"), [])

    def test_not_found_then_search_exact_name_only(self):
        self.rom("MD", "Streets of Rage (USA) [!].md", b"a" * 10)
        self.rom("MD", "Streets (Japan).md", b"b" * 10)
        sor = game(11, MD, b"nomatch", "x.md", noms={"us": "Streets of Rage", "jp": "Bare Knuckle"})
        sor2 = game(12, MD, b"nomatch2", "y.md", noms={"us": "Streets of Rage 2"})
        self.server.world(games=[sor, sor2])
        self.settings(label="off")
        rc, st = self.run_to_end()
        self.assertEqual((st["found"], st["notfound"]), ("1", "1"), st)
        searches = [r["query"]["recherche"] for r in self.calls("jeuRecherche.php")]
        self.assertEqual(sorted(searches), ["Streets", "Streets of Rage"])
        self.assertEqual(self.media("MD", "boxart"), ["Streets of Rage (USA) [!].jpg"])
        with open(os.path.join(self.games, "PaperPlane", "scraper", "not-found.txt")) as fh:
            self.assertEqual(fh.read(), "megadrive/Streets (Japan).md\n")
        # Overwrite off: the not-found game is not asked again; the found one is complete
        self.server.world(games=[sor, sor2])
        rc, st = self.run_to_end()
        self.assertEqual((st["skipped"], st["notfound"]), ("1", "1"), st)
        self.assertEqual(self.calls("jeuInfos.php") + self.calls("jeuRecherche.php"), [])

    def test_zip_member_crc_then_the_zip_itself(self):
        inner = b"gba-rom" * 50
        p = os.path.join(self.games, "Roms", "gba")
        os.makedirs(p)
        with zipfile.ZipFile(os.path.join(p, "Packed.zip"), "w", zipfile.ZIP_DEFLATED) as z:
            z.writestr("readme.txt", "x")
            z.writestr("folder/Packed (USA).gba", inner)
        with zipfile.ZipFile(os.path.join(p, "Whole.zip"), "w", zipfile.ZIP_DEFLATED) as z:
            z.writestr("Whole.gba", b"other" * 30)
        with open(os.path.join(p, "Whole.zip"), "rb") as fh:
            whole = fh.read()
        self.server.world(games=[game(20, GBA, inner, "Packed (USA).gba"), game(21, GBA, whole, "Whole.zip")])
        self.settings(label="off")
        rc, st = self.run_to_end()
        self.assertEqual(st["found"], "2", st)
        q = [r["query"] for r in self.calls("jeuInfos.php")]
        first = [x for x in q if x["romnom"] == "Packed (USA).gba"][0]
        self.assertEqual((first["crc"], first["romtaille"]), (crc(inner), str(len(inner))))
        self.assertEqual([x["romnom"] for x in q if "Whole" in x["romnom"]], ["Whole.gba", "Whole.zip"])
        self.assertEqual(self.media("GBA", "boxart"), ["Packed.jpg", "Whole.jpg"])

    def test_arcade_sets_by_name(self):
        """An arcade game is asked for by its set's name alone, once, then searched by the name the lists show, a Neo Geo
        game among the arcade games too; its flyer or title screen stands in for a box. A set the core doesn't know is
        left out."""
        system = os.path.join(self.tmp, "system")
        os.makedirs(os.path.join(system, "fbneo"))
        with open(os.path.join(system, "fbneo", "names.txt"), "w") as fh:
            fh.write("aa\t1\tAlpha Run\nbb\t2\tBeta - Ray\ncc\t3\tCee (Japan 910101)\nngm\t4\tNeo Moon\nngs\t5\tNeo Sun\n")
        for rel in ("ARCADE/aa.zip", "ARCADE/bb.7z", "ARCADE/cc.zip", "ARCADE/old.zip", "ARCADE/neogeo.zip",
                    "NEOGEO/ngm.zip", "NEOGEO/ngs.zip"):
            self.rom(*rel.split("/"), b"PK, not read")
        flyer, title = [["ss", "wor"], ["sstitle", "wor"], ["flyer", "wor"]], [["sstitle", "wor"]]
        self.server.world(games=[
            game(1, ARCADE, None, "aa.zip", noms={"wor": "ALPHA RUN"}, media=flyer),
            game(2, ARCADE, None, "", noms={"wor": "Beta: Ray"}, media=title),
            game(3, ARCADE, None, "cc.zip", media=[["flyer", "us"], ["flyer", "jp"], ["box-2D", "eu"]]),
            game(4, NEOGEO, None, "ngm.zip", media=flyer), game(5, ARCADE, None, "ngs.zip", media=flyer)])
        self.settings(label="off", screenshot="on")
        rc, st = self.run_to_end(PP_SYSTEM_FILES=system)
        self.assertEqual((st["total"], st["found"]), ("5", "5"), st)
        asked = [(r["query"]["systemeid"], r["query"]["romnom"]) for r in self.calls("jeuInfos.php")]
        self.assertEqual(sorted(asked), [("142", "ngm.zip"), ("142", "ngs.zip"), ("75", "aa.zip"), ("75", "bb.zip"),
                                         ("75", "cc.zip"), ("75", "ngs.zip")])
        for r in self.calls("jeuInfos.php"):
            self.assertFalse({"crc", "romtaille"} & set(r["query"]))
        self.assertEqual([r["query"]["recherche"] for r in self.calls("jeuRecherche.php")], ["Beta - Ray"])
        boxes = {r["query"]["jeuid"]: r["query"]["media"] for r in self.calls("mediaJeu.php") if "maxwidth" in r["query"] and
                 r["query"].get("outputformat") == "jpg"}
        self.assertEqual(boxes, {"1": "flyer(wor)", "2": "sstitle(wor)", "3": "box-2D(eu)", "4": "flyer(wor)", "5": "flyer(wor)"})
        self.assertEqual(self.media("ARCADE", "boxart"), ["aa.jpg", "bb.jpg", "cc.jpg"])
        self.assertEqual(self.media("ARCADE", "screenshots"), ["aa.png", "bb.png"])
        for name in ("Alpha Run", "Beta - Ray", "Cee (Japan 910101)"):
            self.assertIn(f"<name>{name}</name>", self.gamelist("ARCADE"))

    def test_disc_by_name_and_size_with_the_largest_track(self):
        d = os.path.join(self.games, "Roms", "psx")
        os.makedirs(d)
        with open(os.path.join(d, "Disc (USA).cue"), "w") as fh:
            fh.write('FILE "Disc (USA) (Track 1).bin" BINARY\n  TRACK 01 MODE2/2352\nFILE "Disc (USA) (Track 2).bin" BINARY\n')
        with open(os.path.join(d, "Disc (USA) (Track 1).bin"), "wb") as fh:
            fh.write(b"\0" * 5000)
        with open(os.path.join(d, "Disc (USA) (Track 2).bin"), "wb") as fh:
            fh.write(b"\0" * 300)
        self.server.world(games=[game(30, PS, None, "Disc (USA).cue", size=5000)])
        self.settings(label="off")
        rc, st = self.run_to_end()
        self.assertEqual(st["found"], "1", st)
        q = self.calls("jeuInfos.php")[0]["query"]
        self.assertEqual((q["romnom"], q["romtaille"]), ("Disc (USA).cue", "5000"))
        self.assertNotIn("crc", q)

    def test_systems_chosen_only(self):
        self.rom("GBA", "G.gba", b"1" * 9)
        self.rom("MD", "M.md", b"2" * 9)
        self.server.world(games=[game(1, GBA, b"1" * 9, "G.gba"), game(2, MD, b"2" * 9, "M.md")])
        self.settings(systems="MD")
        rc, st = self.run_to_end()
        self.assertEqual((st["total"], st["found"]), ("1", "1"))
        self.assertEqual([r["query"]["systemeid"] for r in self.calls("jeuInfos.php")], ["1"])

    def test_gameid_from_the_cache_on_a_second_run(self):
        data = b"c" * 20
        self.rom("GBA", "C.gba", data)
        self.server.world(games=[game(44, GBA, data, "C.gba")])
        self.settings(label="off")
        self.run_to_end()
        self.server.world(games=[game(44, GBA, data, "C.gba")])
        self.settings(label="off", overwrite="on")
        self.run_to_end()
        self.assertEqual(self.calls("jeuInfos.php")[0]["query"].get("gameid"), "44")


class TestRefusals(Base):
    def setUp(self):
        super().setUp()
        self.account()
        self.data = b"q" * 33
        self.rom("GBA", "Q.gba", self.data)
        self.settings(label="off")

    def world(self, **kw):
        self.server.world(games=[game(1, GBA, self.data, "Q.gba")], **kw)

    def test_busy_waits_then_goes_on(self):
        self.world(forced={"jeuInfos.php": [{"status": 401}, {"status": 401}]})
        rc, st = self.run_to_end()
        self.assertEqual((st["state"], st["found"]), ("done", "1"))
        self.assertEqual(len(self.calls("jeuInfos.php")), 3)

    def test_busy_is_shown_while_it_waits(self):
        self.world(forced={"jeuInfos.php": [{"status": 423}]})
        p = self.start(PP_SCRAPE_TEST_SCALE="1")  # the real 15 s: stopped below
        self.wait_state(lambda s: s.get("reason") == "down", p)
        p.send_signal(signal.SIGTERM)
        p.communicate(timeout=HANG_GUARD)
        self.assertEqual(self.state()["state"], "stopped")
        self.assertEqual(self.journal_files(), ["job.txt", "journal.txt"])  # kept: Resume

    def test_too_many_threads_retries(self):
        self.world(forced={"jeuInfos.php": [{"status": 429, "retry_after": 1}]})
        rc, st = self.run_to_end()
        self.assertEqual(st["found"], "1")

    def test_the_daily_limit_stops_the_run(self):
        for w in ({"forced": {"jeuInfos.php": [{"status": 430}]}}, {"forced": {"jeuInfos.php": [{"status": 431}]}},
                  {"quota": {"maxthreads": 1, "maxrequestsperday": 3, "requeststoday": 5}}):
            with self.subTest(world=w):
                self.world(**w)
                rc, st = self.run_to_end()
                self.assertEqual((rc, st["state"], st["reason"]), (1, "failed", "daily"))
                self.assertLessEqual(len(self.server.requests()), 2)
                self.assertEqual(self.journal_files(), ["job.txt", "journal.txt"])
        self.world()
        rc, st = self.run_to_end()
        self.assertEqual((st["state"], st["found"]), ("done", "1"))

    def test_wrong_password_stops_the_run(self):
        self.account(password="changed")
        self.world()
        rc, st = self.run_to_end()
        self.assertEqual((st["state"], st["reason"]), ("failed", "login"))
        self.assertEqual(self.journal_files(), ["job.txt", "journal.txt"])

    def test_refused_key_and_blocked_version_stop(self):
        self.world(dev=["x", "y"])
        self.assertEqual(self.run_to_end()[1]["reason"], "unavailable")
        self.world(forced={"*": [{"status": 426}]})
        self.assertEqual(self.run_to_end()[1]["reason"], "update")

    def test_not_signed_in(self):
        os.remove(os.path.join(self.games, "PaperPlane", "accounts", "screenscraper.txt"))
        rc, st = self.run_to_end()
        self.assertEqual((st["state"], st["reason"]), ("failed", "noaccount"))
        self.assertEqual(self.server.requests(), [])

    def test_waits_for_wifi_then_goes_on(self):
        self.world()
        os.remove(os.path.join(self.wifi, "lease"))
        p = self.start()
        self.wait_state(lambda s: s.get("reason") == "wifi", p)
        self.assertEqual(self.server.requests(), [])
        open(os.path.join(self.wifi, "lease"), "w").close()
        p.communicate(timeout=HANG_GUARD)
        self.assertEqual((self.state()["state"], self.state()["found"]), ("done", "1"))

    def test_clock_not_set_waits(self):
        self.world()
        p = self.start(PP_SCRAPE_TEST_NOW="1700000000")
        self.wait_state(lambda s: s.get("reason") == "clock", p)
        p.send_signal(signal.SIGTERM)
        p.communicate(timeout=HANG_GUARD)
        self.assertEqual(self.server.requests(), [])

    def test_lost_connection_retries(self):
        self.world(forced={"jeuInfos.php": [{"status": 503}]})
        rc, st = self.run_to_end()
        self.assertEqual(st["found"], "1")

    def test_card_full_stops_keeping_the_job(self):
        self.world()
        rc, st = self.run_to_end(PP_SCRAPE_TEST_FREE=str(100 << 20))
        self.assertEqual((st["state"], st["reason"]), ("failed", "full"))
        self.assertEqual(self.media("GBA", "boxart"), [])
        self.assertEqual(self.journal_files(), ["job.txt", "journal.txt"])


class Listed(Base):
    """Games G01.gba, G02.gba, ... with only a box to fetch, and what a run made of them."""

    def setUp(self):
        super().setUp()
        self.account()
        self.settings(label="off")

    def world(self, n, games=None, **kw):
        """n games, 1 to n; games: what differs in some of them."""
        listed = []
        for i in range(1, n + 1):
            data = bytes([64 + i]) * (40 + i)
            self.rom("GBA", f"G{i:02}.gba", data)
            listed.append(game(i, GBA, data, f"G{i:02}.gba", **(games or {}).get(i, {})))
        self.server.world(games=listed, **kw)

    def log(self):
        with open(os.path.join(self.games, "PaperPlane", "logs", "scraper.txt")) as fh:
            return fh.read()

    def boxes(self):
        return [int(n[1:3]) for n in self.media("GBA", "boxart")]

    def asked(self, i):
        return [r for r in self.calls("mediaJeu.php") if r["query"]["jeuid"] == str(i)]

    def check_one_failed(self, st, i, n):
        self.assertEqual((st["state"], st["done"], st["found"], st["failed"]), ("done", str(n), str(n - 1), "1"), st)
        self.assertEqual(self.boxes(), [k for k in range(1, n + 1) if k != i])
        self.assertIn(f"<desc>About game {i}.</desc>", self.gamelist("GBA"))  # its texts are kept
        lines = [line for line in self.log().splitlines() if " failed " in line]
        self.assertEqual(len(lines), 1, lines)
        self.assertIn(" media system=gba kind=boxart failed ", lines[0])
        self.assertNotIn("http", self.log())
        self.assertNotIn(".gba", self.log())
        self.assertEqual(self.temp_files(), [])


class TestMediaAddress(Listed):
    """Media addresses go to curl as ScreenScraper's reply has them: one that is not well formed, or a file that never
    comes, must not hold the games after it."""

    def test_what_may_not_stand_in_an_address_is_encoded(self):
        tails = {" a b": "%20a%20b", "[1]": "%5B1%5D", "[a": "%5Ba", "{a,b}": "%7Ba,b%7D", "{": "%7B", "|": "%7C", '"': "%22",
                 "\\": "%5C", "é": "%C3%A9", "%20": "%20", "%5b": "%5b", "%": "%25", "\x01": "%01", "\t": "%09", "\x7f": "%7F"}
        self.world(len(tails), {i: {"media_tail": {"box-2D": t}} for i, t in enumerate(tails, 1)})
        rc, st = self.run_to_end()
        self.assertEqual((st["state"], st["found"], st["failed"]), ("done", str(len(tails)), "0"), st)
        self.assertEqual(self.boxes(), list(range(1, len(tails) + 1)))
        for i, sent in enumerate(tails.values(), 1):
            (r,) = self.asked(i)
            self.assertIn(f"&media=box-2D%28us%29{sent}&maxwidth=640&", r["raw"])

    def test_a_numbered_label_and_a_named_box(self):
        """A game's only label or box may be a disc's or a cartridge's, or a version's."""
        media = [["support-texture", "us", {"support": "1"}], ["box-2D", "us", {"version": "Some Version Name"}]]
        self.settings()
        self.world(1, {1: {"media": media, "media_tail": {"support-texture": "[1]", "box-2D": "(Some Version Name)"}}})
        rc, st = self.run_to_end()
        self.assertEqual((st["state"], st["found"], st["failed"]), ("done", "1", "0"), st)
        self.assertEqual((self.media("GBA", "boxart"), self.media("GBA", "labels")), (["G01.jpg"], ["G01.png"]))
        self.assertEqual(sorted(r["query"]["media"] for r in self.asked(1)),
                         ["box-2D(us)(Some Version Name)", "support-texture(us)[1]"])

    def test_an_address_too_long_is_left_out(self):
        self.world(3, {2: {"media_tail": {"box-2D": "x" * 4000}}})
        rc, st = self.run_to_end()
        self.check_one_failed(st, 2, 3)
        self.assertEqual(self.asked(2), [])

    def test_an_address_curl_never_takes_is_left_out_and_tried_again_by_the_next_run(self):
        self.world(3, media_forced={"2": {"status": 302, "location": "https://not a host/"}})
        rc, st = self.run_to_end()
        self.check_one_failed(st, 2, 3)
        self.assertEqual(len(self.asked(2)), 1)
        self.world(3)
        rc, st = self.run_to_end()
        self.assertEqual((st["found"], st["skipped"], st["failed"]), ("1", "2", "0"), st)
        self.assertEqual(self.boxes(), [1, 2, 3])

    def test_a_file_that_never_comes_is_left_out_while_others_do(self):
        self.world(3, media_forced={"2": {"drop": True}})
        rc, st = self.run_to_end()
        self.check_one_failed(st, 2, 3)
        self.assertEqual(len(self.asked(2)), 2)


class TestServerErrors(Listed):
    """A lookup or a file that gets no answer twice, while the account page answers, fails its game only; a server that is
    down and a lost connection are tried again until they are back."""

    def env(self, **extra):
        return super().env(**{"PP_SCRAPE_TEST_SCALE": "100000", **extra})

    def fresh(self):
        for d in ("Roms", "PaperPlane/scraper", "PaperPlane/logs"):
            shutil.rmtree(os.path.join(self.games, d), ignore_errors=True)
        self.settings(label="off")

    def test_a_picture_that_is_always_a_server_error(self):
        n = 4
        for i, status in ((1, 500), (2, 502), (n, 503)):
            with self.subTest(game=i, status=status):
                self.fresh()
                self.world(n, media_forced={str(i): {"status": status}})
                rc, st = self.run_to_end()
                self.check_one_failed(st, i, n)
                self.assertIn(f" failed code={status} curl=0", self.log())
                self.assertEqual((len(self.asked(i)), len(self.calls("ssuserInfos.php"))), (2, 2))
                self.assertNotIn(" wait ", self.log())
                self.world(n)
                rc, st = self.run_to_end()  # the next run asks again
                self.assertEqual((st["found"], st["skipped"], st["failed"]), ("1", str(n - 1), "0"), st)
                self.assertEqual(self.boxes(), list(range(1, n + 1)))

    def test_the_other_pictures_of_the_game_are_kept(self):
        self.settings()
        self.world(2, media_forced={"1/box-2D": {"status": 500}})
        rc, st = self.run_to_end()
        self.check_one_failed(st, 1, 2)
        self.assertEqual(self.media("GBA", "labels"), ["G01.png", "G02.png"])

    def test_a_lookup_that_is_never_answered(self):
        n = 4
        for i, answer in ((1, {"status": 500}), (2, {"drop": True}), (n, {"status": 503})):
            with self.subTest(game=i, answer=answer):
                self.fresh()
                self.world(n, lookup_forced={f"G{i:02}.gba": answer})
                rc, st = self.run_to_end()
                self.assertEqual((st["state"], st["found"], st["notfound"], st["failed"]), ("done", str(n - 1), "0", "1"), st)
                self.assertEqual(self.boxes(), [k for k in range(1, n + 1) if k != i])
                self.assertEqual(len([line for line in self.log().splitlines() if " failed " in line]), 1)
                self.assertEqual((len(self.calls("jeuInfos.php")), len(self.calls("ssuserInfos.php"))), (n + 1, 2))
                self.assertNotIn(" wait ", self.log())
                self.assertNotIn(".gba", self.log())
                self.assertFalse(os.path.exists(os.path.join(self.games, "PaperPlane", "scraper", "not-found.txt")))
                self.world(n)
                rc, st = self.run_to_end()
                self.assertEqual((st["found"], st["skipped"]), ("1", str(n - 1)), st)

    def test_a_search_that_is_never_answered(self):
        self.rom("GBA", "A game without a match.gba", b"?" * 40)
        self.world(2, forced={"jeuRecherche.php": [{"status": 500}] * 2})
        rc, st = self.run_to_end()
        self.assertEqual((st["state"], st["found"], st["notfound"], st["failed"]), ("done", "2", "0", "1"), st)

    def test_an_outage_of_everything_is_waited_for(self):
        down = {"status": 503}
        self.world(3, forced={"*": [None] + [down] * 9})
        rc, st = self.run_to_end()
        self.assertEqual((st["state"], st["found"], st["failed"]), ("done", "3", "0"), st)
        self.assertEqual(self.boxes(), [1, 2, 3])
        self.assertEqual(len(self.calls("ssuserInfos.php")), 1 + 7 + 1)

    def test_a_loss_that_begins_at_any_step_fails_nothing(self):
        """A file or lookup has its two tries again once ScreenScraper is reached."""
        drop, error = {"drop": True}, {"status": 503}
        for endpoint in ("mediaJeu.php", "jeuInfos.php"):
            for step, answers, account, asked in (
                    ("first try", [drop, drop], [drop] * 5, 3), ("second try", [error, drop], [drop, error], 3),
                    ("account page", [error, error], [error, {"status": 423}], 3),
                    ("first try of the second round", [drop] * 3, [drop], 4)):
                with self.subTest(endpoint=endpoint, step=step):
                    self.fresh()
                    self.world(2, forced={endpoint: answers, "ssuserInfos.php": [None] + account})
                    rc, st = self.run_to_end()
                    self.assertEqual((st["state"], st["found"], st["failed"]), ("done", "2", "0"), st)
                    self.assertEqual(len(self.calls(endpoint)), asked + 1)
                    self.assertEqual(len(self.calls("ssuserInfos.php")), 1 + len(account) + 1)

    def test_a_second_round_without_an_answer_is_the_last(self):
        drop = {"drop": True}
        self.world(2, forced={"mediaJeu.php": [drop] * 4, "ssuserInfos.php": [None, drop]})
        rc, st = self.run_to_end()
        self.check_one_failed(st, 1, 2)
        self.assertEqual((len(self.asked(1)), len(self.calls("ssuserInfos.php"))), (4, 3))

    def test_a_loss_of_wifi_counts_as_an_outage(self):
        """Wi-Fi goes with the first try; the account page then answers at once, but not because the file is bad."""
        lease = os.path.join(self.wifi, "lease")
        self.world(2, forced={"mediaJeu.php": [{"drop": True, "unlink": lease}, {"drop": True}]})
        p = self.start()
        self.wait_state(lambda s: s.get("reason") == "wifi", p)
        open(lease, "w").close()
        p.communicate(timeout=HANG_GUARD)
        st = self.state()
        self.assertEqual((st["state"], st["found"], st["failed"]), ("done", "2", "0"), st)
        self.assertEqual(len(self.asked(1)), 3)

    def test_a_request_that_hangs_ends_at_its_time_limit(self):
        """curl's own limit, made short here for the one that hangs."""
        curl = os.path.join(self.tmp, "curl")
        limits = os.path.join(self.tmp, "limits")
        with open(curl, "w") as fh:
            fh.write('#!/bin/sh\ncfg=$(cat)\ncase $cfg in *"jeuid=2&"* | *romnom=G03*)\n'
                     f"  printf '%s\\n' \"$cfg\" | grep -E '^(max|speed)-time' >>'{limits}'\n"
                     "  cfg=$(printf '%s\\n' \"$cfg\" | sed 's/^max-time = .*/max-time = 1/') ;;\nesac\n"
                     f"printf '%s\\n' \"$cfg\" | '{self.env()['PP_CURL']}' \"$@\"\n")
        os.chmod(curl, 0o755)
        self.world(4, media_forced={"2": {"hang": True}}, lookup_forced={"G03.gba": {"hang": True}})
        rc, st = self.run_to_end(PP_CURL=curl)
        self.assertEqual((st["state"], st["found"], st["failed"]), ("done", "2", "2"), st)
        self.assertEqual(self.boxes(), [1, 4])
        failed = [line.split(" failed ")[1] for line in self.log().splitlines() if " failed " in line]
        self.assertEqual(failed, ["code=0 curl=28"] * 2)
        with open(limits) as fh:
            self.assertEqual(fh.read().split("\n"), ["max-time = 120", "speed-time = 60"] * 2 +
                             ["max-time = 60", "speed-time = 60"] * 2 + [""])

    def test_a_file_that_comes_between_is_no_outage(self):
        n = 9
        self.world(n, media_forced={str(i): {"status": 500} for i in range(1, n + 1) if i != 5})
        rc, st = self.run_to_end()
        self.assertEqual((st["state"], st["found"], st["failed"]), ("done", "1", str(n - 1)), st)

    def test_a_closed_server_is_waited_for_at_the_same_file(self):
        self.world(2, forced={"mediaJeu.php": [{"status": 423}] * 7})
        rc, st = self.run_to_end()
        self.assertEqual((st["state"], st["found"], st["failed"]), ("done", "2", "0"), st)
        self.assertEqual(len(self.asked(1)), 8)

    def test_another_worker_goes_on_meanwhile(self):
        """Two workers, and waits drawn out to hours: the other games are done while the first one's file still waits."""
        self.world(6, media_forced={"1": {"status": 500}}, quota={"maxthreads": 2})
        p = self.start(PP_SCRAPE_TEST_SCALE="0.001")
        st = self.wait_state(lambda s: s.get("done") == "5", p)
        self.assertEqual((st["found"], st["state"], st["reason"], len(self.asked(1))), ("5", "running", "", 1), st)
        p.send_signal(signal.SIGTERM)
        p.communicate(timeout=HANG_GUARD)
        self.assertEqual(self.state()["state"], "stopped")

    def test_the_wait_before_the_second_try_says_nothing(self):
        self.world(1, media_forced={"1": {"status": 500}})
        p = self.start(PP_SCRAPE_TEST_SCALE="0.001")
        deadline = time.monotonic() + HANG_GUARD
        while not self.asked(1) and time.monotonic() < deadline:
            time.sleep(0.02)
        time.sleep(0.6)  # window: the state file is written every 200 ms while it changes
        st = self.state()
        self.assertEqual((st["state"], st["reason"], len(self.asked(1))), ("running", "", 1), st)
        p.send_signal(signal.SIGTERM)
        p.communicate(timeout=HANG_GUARD)

    def test_two_workers_with_a_bad_file_each(self):
        self.world(6, media_forced={"1": {"status": 500}, "2": {"drop": True}}, quota={"maxthreads": 2})
        rc, st = self.run_to_end()
        self.assertEqual((st["state"], st["found"], st["failed"]), ("done", "4", "2"), st)
        self.assertEqual(self.boxes(), [3, 4, 5, 6])


class TestStops(Listed):
    """What the run can't go on without it tries for again for five minutes, shortened here. Then it stops with a reason
    and keeps its job, and the next start goes on from there."""

    SHORT = {"PP_SCRAPE_TEST_GIVE_UP_MS": "500"}
    FIRST = 3  # the requests before the second game's: the account page, a lookup, a box

    def check_stopped(self, reason, **env):
        rc, st = self.run_to_end(**env)
        self.assertEqual((rc, st["state"], st["reason"], st["name"]), (1, "failed", reason, ""), st)
        self.assertEqual(self.journal_files(), ["job.txt", "journal.txt"])
        self.assertEqual(self.temp_files(), [])
        return st

    def check_resumed(self, n, failed=0):
        self.world(n)
        rc, st = self.run_to_end()
        self.assertEqual((rc, st["state"], st["done"], st["found"], st["failed"]),
                         (0, "done", str(n), str(n - failed), str(failed)), st)
        self.assertIn("start resumed=1", self.log())
        self.assertEqual(self.journal_files(), [])

    def test_not_back_in_time(self):
        for reason, answer in (("down", {"status": 503}), ("down", {"status": 423}), ("busy", {"status": 401}),
                               ("busy", {"status": 429}), ("noconn", {"drop": True})):
            for workers in (1, 2):
                with self.subTest(answer=answer, workers=workers):
                    shutil.rmtree(self.games)
                    self.account()
                    self.settings(label="off")
                    self.world(6, forced={"*": [None] * self.FIRST}, then=answer, quota={"maxthreads": workers})
                    st = self.check_stopped(reason, **self.SHORT)
                    self.assertEqual(st["failed"], "0")
                    self.check_resumed(6)

    def test_not_there_at_the_start(self):
        self.world(2, then={"status": 503})
        st = self.check_stopped("down", **self.SHORT)
        self.assertEqual((st["done"], self.calls("jeuInfos.php")), ("0", []))
        self.check_resumed(2)

    def test_no_wifi(self):
        lease = os.path.join(self.wifi, "lease")
        self.world(3, forced={"mediaJeu.php": [None, {"drop": True, "unlink": lease}]})
        self.check_stopped("noconn", **self.SHORT)
        open(lease, "w").close()
        self.check_resumed(3)

    def test_the_clock_not_set(self):
        self.world(2)
        self.check_stopped("clock", PP_SCRAPE_TEST_NOW="1700000000", **self.SHORT)
        clock = os.path.join(self.net, "clock")
        os.remove(clock)
        self.check_stopped("clock", **self.SHORT)
        self.assertEqual(self.server.requests(), [])
        open(clock, "w").close()
        self.check_resumed(2)

    def test_one_error_after_another_does_not_start_the_time_again(self):
        errors = [{"status": 503}, {"status": 401}, {"status": 423}, {"status": 429}, {"drop": True}]
        self.world(2, forced={"*": [None] * self.FIRST + errors * 100}, then={"status": 503})
        rc, st = self.run_to_end(**self.SHORT)
        self.assertEqual(st["state"], "failed", st)
        self.assertIn(st["reason"], ("down", "busy", "noconn"))
        self.check_resumed(2)

    def test_too_long_a_retry_after_stops_at_once(self):
        self.world(2, forced={"jeuInfos.php": [{"status": 429, "retry_after": 301}]})
        self.check_stopped("busy")
        self.assertEqual(len(self.calls("jeuInfos.php")), 1)
        self.check_resumed(2)

    def test_five_given_up_in_a_row(self):
        n = 8
        for workers, w in ((1, {"media_status": 503}), (2, {"media_status": 503}),
                           (1, {"lookup_forced": {f"G{i:02}.gba": {"status": 500} for i in range(1, n + 1)}})):
            with self.subTest(world=w, workers=workers):
                shutil.rmtree(self.games)
                self.account()
                self.settings(label="off")
                self.world(n, quota={"maxthreads": workers}, **w)
                st = self.check_stopped("down")
                failed = int(st["failed"])
                self.assertGreaterEqual(failed, 5)
                self.assertLess(failed, 5 + workers)
                self.assertNotIn(" wait ", self.log())
                self.check_resumed(n, failed)  # after the games that failed
                self.world(n)
                rc, st = self.run_to_end()  # a new run asks for them again
                self.assertEqual((st["state"], st["found"], st["skipped"]), ("done", str(failed), str(n - failed)), st)

    def test_the_time_a_run_is_held_does_not_count(self):
        """Held for a game or a sleep, for longer than the run would try."""
        self.world(3, forced={"*": [None] * self.FIRST}, then={"status": 503})
        p = self.start(PP_SCRAPE_TEST_GIVE_UP_MS="6000")
        s = self.wait_state(lambda s: s.get("reason") == "down", p)
        os.killpg(int(s["pid"]), signal.SIGSTOP)
        self.world(3)
        time.sleep(6.5)  # window: longer than the limit above
        os.killpg(int(s["pid"]), signal.SIGCONT)
        p.communicate(timeout=HANG_GUARD)
        st = self.state()
        self.assertEqual((st["state"], st["found"]), ("done", "3"), st)

    def test_the_time_a_file_takes_does_not_count(self):
        """A clip may take minutes, after a first try that failed too."""
        self.world(1, forced={"mediaJeu.php": [{"drop": True}, {"sleep": 4}]})
        rc, st = self.run_to_end(PP_SCRAPE_TEST_GIVE_UP_MS="3000")
        self.assertEqual((st["state"], st["found"]), ("done", "1"), st)


class TestName(Base):
    """The state file names the game under way: its file's name, an arcade set's title. Every lookup finds the server
    closed, so the run stays at its first game."""

    def setUp(self):
        super().setUp()
        self.account()
        self.settings(label="off")
        self.server.world(forced={"jeuInfos.php": [{"status": 423}] * 40})

    def shown(self, **env):
        """The name while the first game waits, the state file then being whole lines of its own keys."""
        p = self.start(PP_SCRAPE_TEST_SCALE="1", **env)
        self.wait_state(lambda s: (s.get("state"), s.get("reason")) == ("waiting", "down"), p)
        with open(os.path.join(self.run, "state"), "rb") as fh:
            lines = fh.read().decode("utf-8").split("\n")
        p.send_signal(signal.SIGTERM)
        p.communicate(timeout=HANG_GUARD)
        self.assertEqual((self.state()["state"], self.state()["name"]), ("stopped", ""))
        self.assertEqual([line.split("=")[0] for line in lines],
                         ["pid", "state", "reason", "system", "name", "done", "total", "found", "notfound", "failed", "skipped",
                          "today", "max", "gen", "changed", ""])
        with open(os.path.join(self.games, "PaperPlane", "logs", "scraper.txt"), encoding="utf-8") as fh:
            log = fh.read()
        name = lines[4].split("=", 1)[1]
        self.assertNotIn(name, log)
        return name

    def test_names(self):
        for file, name in (("Sonic (USA) [!].gba", "Sonic (USA) [!]"), ("It's \"7\" = 8.gba", "It's \"7\" = 8"),
                           ("ポケットモンスター é.gba", "ポケットモンスター é"), ("字" * 83 + "x.gba", "字" * 83 + "x"),
                           ("Two\nstate=done\x01\x7f.gba", "Two?state=done??"), ("Sub/Folder/Inner.v1.gba", "Inner.v1")):
            with self.subTest(name=name):
                for d in ("Roms", "PaperPlane/scraper/run"):
                    shutil.rmtree(os.path.join(self.games, d), ignore_errors=True)
                self.rom("GBA", file, b"n" * 40)
                self.assertEqual(self.shown(), name)

    def test_an_arcade_set_has_its_games_name(self):
        system = os.path.join(self.tmp, "system")
        os.makedirs(os.path.join(system, "fbneo"))
        with open(os.path.join(system, "fbneo", "names.txt"), "w") as fh:
            fh.write("aa\t1\tAlpha Run (World)\n")
        self.rom("ARCADE", "aa.zip", b"PK, not read")
        self.assertEqual(self.shown(PP_SYSTEM_FILES=system), "Alpha Run (World)")

    def test_a_game_with_nothing_missing_is_not_named_and_a_resume_names_its_game(self):
        self.settings(label="off", rating="off", synopsis="off")
        self.rom("GBA", "A.gba", b"a" * 40)
        self.rom("GBA", "boxart/A.png", b"there")
        self.rom("MD", "B.md", b"b" * 40)
        self.assertEqual(self.shown(), "B")
        self.assertEqual(self.journal_files(), ["job.txt", "journal.txt"])
        self.assertEqual(self.shown(), "B")
        os.remove(os.path.join(self.games, "Roms", "megadrive", "B.md"))
        shutil.rmtree(os.path.join(self.games, "PaperPlane", "scraper", "run"))
        rc, st = self.run_to_end()
        self.assertEqual((st["state"], st["system"], st["name"], st["skipped"]), ("done", "GBA", "", "1"))


class TestResume(Base):
    """A run cut off anywhere (a power cut, a kill) goes on where it was, without partial or duplicate files."""

    def setUp(self):
        super().setUp()
        self.account()
        self.games_data = [(f"G{i}.gba", bytes([65 + i]) * (40 + i)) for i in range(4)]
        for name, data in self.games_data:
            self.rom("GBA", name, data)
        self.settings()

    def world(self):
        self.server.world(games=[game(100 + i, GBA, d, n) for i, (n, d) in enumerate(self.games_data)])

    def check_complete(self):
        self.assertEqual(self.media("GBA", "boxart"), [f"G{i}.jpg" for i in range(4)])
        self.assertEqual(self.media("GBA", "labels"), [f"G{i}.png" for i in range(4)])
        xml = self.gamelist("GBA")
        for i in range(4):
            self.assertEqual(xml.count(f"<path>./G{i}.gba</path>"), 1, xml)
        self.assertEqual(self.temp_files(), [])
        self.assertEqual(self.journal_files(), [])

    def test_cut_at_every_step_then_resume(self):
        for step in ("tmp:1", "tmp:3", "media:2", "journal:1", "journal:3", "gamelist:1"):
            with self.subTest(step=step):
                for sub in ("boxart", "labels"):
                    shutil.rmtree(os.path.join(self.games, "Roms", "gba", sub), ignore_errors=True)
                for f in ("gamelist.xml",):
                    p = os.path.join(self.games, "Roms", "gba", f)
                    if os.path.exists(p):
                        os.remove(p)
                shutil.rmtree(os.path.join(self.games, "PaperPlane", "scraper", "cache"), ignore_errors=True)
                self.world()
                p = self.start(PP_SCRAPE_TEST_DIE=step)
                p.communicate(timeout=HANG_GUARD)
                self.assertEqual(p.returncode, 9)
                self.assertEqual(self.journal_files(), ["job.txt", "journal.txt"])
                rc, st = self.run_to_end()
                self.assertEqual((rc, st["state"], st["done"], st["total"]), (0, "done", "4", "4"), st)
                self.check_complete()
                # no picture fetched twice but the one cut off before its rename (a game found since the gamelist's
                # last write is looked up again for its texts; its pictures are there)
                media = [r["query"]["media"] + r["query"]["jeuid"] for r in self.calls("mediaJeu.php")]
                self.assertLessEqual(len(media), 8 + 1, media)

    def test_stop_drops_the_job_and_term_keeps_it(self):
        self.server.world(games=[game(100 + i, GBA, d, n) for i, (n, d) in enumerate(self.games_data)], slow_ms=300)
        p = self.start()
        self.wait_state(lambda s: s.get("state") == "running", p)
        p.send_signal(signal.SIGTERM)
        p.communicate(timeout=HANG_GUARD)
        self.assertEqual(self.state()["state"], "stopped")
        self.assertEqual(self.journal_files(), ["job.txt", "journal.txt"])
        p = self.start()
        self.wait_state(lambda s: s.get("state") == "running", p)
        p.send_signal(signal.SIGUSR1)
        p.communicate(timeout=HANG_GUARD)
        self.assertEqual(self.state()["state"], "stopped")
        self.assertEqual(self.journal_files(), [])
        self.assertEqual(self.temp_files(), [])

    def test_held_and_continued(self):
        """The menu's hold: SIGSTOP to the run's process group for a game or a sleep, SIGCONT after."""
        self.server.world(games=[game(100 + i, GBA, d, n) for i, (n, d) in enumerate(self.games_data)], slow_ms=100)
        p = self.start()
        s = self.wait_state(lambda s: s.get("state") == "running" and int(s.get("done", 0)) >= 1, p)
        pgid = int(s["pid"])
        self.assertEqual(os.getpgid(p.pid), pgid)  # a group of its own
        os.killpg(pgid, signal.SIGSTOP)
        os.killpg(pgid, signal.SIGCONT)
        p.communicate(timeout=HANG_GUARD)
        self.assertEqual(self.state()["state"], "done")
        self.check_complete()

    def test_one_run_at_a_time(self):
        self.server.world(games=[game(100 + i, GBA, d, n) for i, (n, d) in enumerate(self.games_data)], slow_ms=200)
        p = self.start()
        self.wait_state(lambda s: s.get("state") == "running", p)
        q = self.start()
        q.communicate(timeout=HANG_GUARD)
        self.assertEqual(q.returncode, 2)
        p.communicate(timeout=HANG_GUARD)
        self.check_complete()


class TestSecrets(Base):
    def test_passwords_never_in_a_command_line_log_or_state(self):
        self.account()
        data = b"s" * 20
        self.rom("GBA", "S.gba", data)
        self.server.world(games=[game(1, GBA, data, "S.gba")], slow_ms=400)
        self.settings()
        p = self.start()
        seen = []
        while p.poll() is None:  # every process's command line while the run's curl requests are under way
            ps = subprocess.run(["ps", "-axww", "-o", "command"], capture_output=True, text=True).stdout
            seen.append(ps)
            time.sleep(0.05)
        p.communicate(timeout=HANG_GUARD)
        self.assertTrue(any("curl -q -K -" in s for s in seen), "no curl seen")
        for s in seen:
            for secret in (PASSWORD, DEV[1]):
                self.assertNotIn(secret, s)
        texts = []
        for d in (self.run, os.path.join(self.games, "PaperPlane", "logs"), os.path.join(self.games, "PaperPlane", "scraper"),
                  os.path.join(self.games, "Roms")):
            for dp, dn, fn in os.walk(d):
                for n in fn:
                    with open(os.path.join(dp, n), "rb") as fh:
                        texts.append((n, fh.read()))
        self.assertTrue(texts)
        for n, t in texts:
            for secret in (PASSWORD, DEV[0], DEV[1], USER):
                self.assertNotIn(secret.encode(), t, n)

    def test_build_without_a_key(self):
        self.assertEqual(subprocess.run([NOKEY_BIN, "--has-key"]).returncode, 3)
        self.assertEqual(subprocess.run([BIN, "--has-key"]).returncode, 0)
        self.account()
        r = subprocess.run([NOKEY_BIN, "start"], env=self.env(), capture_output=True, timeout=HANG_GUARD)
        self.assertEqual(r.returncode, 3)
        self.assertEqual(self.state()["reason"], "nokey")
        self.assertEqual(self.server.requests(), [])

    def test_key_header_scrambles_and_refuses_an_open_file(self):
        tmp = os.path.join(self.tmp, "key.env")
        with open(tmp, "w") as fh:
            fh.write("PP_SS_DEVID=abcdefgh\nPP_SS_DEVPASSWORD='pw-123456'\n")
        os.chmod(tmp, 0o644)
        out = os.path.join(self.tmp, "ss_key.h")
        env = dict(os.environ, PP_SS_ENV=tmp)
        r = subprocess.run([sys.executable, "-I", "scripts/ss_key.py", "header", out], cwd=ROOT, env=env, capture_output=True, text=True)
        self.assertEqual(r.returncode, 1)
        self.assertIn("chmod 600", r.stderr)
        self.assertFalse(os.path.exists(out))
        os.chmod(tmp, 0o600)
        r = subprocess.run([sys.executable, "-I", "scripts/ss_key.py", "header", out], cwd=ROOT, env=env, capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        for stream in (r.stdout, r.stderr):
            self.assertNotIn("abcdefgh", stream)
            self.assertNotIn("pw-123456", stream)
        with open(out) as fh:
            h = fh.read()
        self.assertIn("#define PP_SS_HAS_KEY 1", h)
        self.assertNotIn("abcdefgh", h)
        self.assertEqual(os.stat(out).st_mode & 0o777, 0o600)
        # The same key gives the same header (repeatable builds), another key another pad.
        subprocess.run([sys.executable, "-I", "scripts/ss_key.py", "header", out], cwd=ROOT, env=env, check=True,
                       capture_output=True)
        with open(out) as fh:
            self.assertEqual(fh.read(), h)
        with open(tmp, "w") as fh:
            fh.write("PP_SS_DEVID=abcdefgi\nPP_SS_DEVPASSWORD='pw-123456'\n")
        subprocess.run([sys.executable, "-I", "scripts/ss_key.py", "header", out], cwd=ROOT, env=env, check=True,
                       capture_output=True)
        with open(out) as fh:
            other = fh.read()
        pad = lambda text: text.split("ss_key_pad")[1].split("};")[0]  # noqa: E731
        self.assertNotEqual(pad(other), pad(h))
        state = subprocess.run([sys.executable, "-I", "scripts/ss_key.py", "state"], cwd=ROOT, env=env, capture_output=True,
                               text=True).stdout
        self.assertTrue(state.startswith("present size="), state)
        self.assertNotIn("abcdefgh", state)
        env["PP_SS_ENV"] = os.path.join(self.tmp, "none.env")
        self.assertEqual(subprocess.run([sys.executable, "-I", "scripts/ss_key.py", "state"], cwd=ROOT, env=env,
                                        capture_output=True, text=True).stdout.strip(), "absent")


class TestKeyGuard(unittest.TestCase):
    """The developer key is in no file git tracks, in this repository or PaperPlane's (scripts/ss_key_guard.py, also
    the pre-push check). The stand-in key is only in its own file."""

    def test_no_key_in_tracked_files(self):
        base = os.environ.get("PAPERPLANE_BASE") or os.path.join(os.path.dirname(ROOT), "paperplane")
        repos = [ROOT] + ([base] if os.path.isdir(os.path.join(base, ".git")) or os.path.isfile(os.path.join(base, ".git")) else [])
        found = ss_key_guard.scan(repos, ss_key_guard.values() + DEV, allow={KEY_FILE})
        self.assertEqual(found, [])
        # the guard itself finds a value where it is
        found = ss_key_guard.scan([ROOT], DEV[1:])
        self.assertEqual([os.path.relpath(f, ROOT) for f in found], ["tests/scrape/fake-key.env"])


if __name__ == "__main__":
    unittest.main(verbosity=1)
