#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""PICO-8's own program (src/features/pico8.h) on the H700 host build, with a stand-in for it and a zip made here:
Settings > Install PICO-8, games and Splore started in it in place of fake-08, Quit game's hotkey, the volume keys, and
what it has none of (Recent games, Switch game, states).

  PP_MENU_BIN=out/host-h700/pp-menu-host python3 -I tests/test_pico8.py
"""
import contextlib
import http.server
import importlib.util
import io
import os
import re
import shutil
import ssl
import subprocess
import sys
import tempfile
import threading
import unittest
import zipfile
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
sys.dont_write_bytecode = True
from test_h700 import BIN, BL_MAX, read, write  # noqa: E402
import exec_cache  # noqa: E402
import test_ports as tp  # noqa: E402

THEMES = os.environ.get("PP_THEMES_DIR", os.path.join(ROOT, "out", "theme"))  # scripts/build_theme.py
INSTALLER = os.path.join(ROOT, "frontend", "shared", "overlay", "frontend", "paperplane", "pico8-install.py")
WGET = os.path.join(os.path.dirname(INSTALLER), "pico8-bin", "wget")
BASH, CURL = shutil.which("bash"), "/usr/bin/curl"
ZIP = "pico-8_0.2.7_raspi.zip"
ARM64 = b"\x7fELF\x02\x01\x01" + bytes(9) + b"\x03\x00\xb7\x00" + bytes(44)
ARM32 = b"\x7fELF\x01\x01\x01" + bytes(9) + b"\x03\x00\x28\x00" + bytes(44)

# A stand-in for pico8_64: writes what it got, says it is up, then plays until it is asked to close (0, as PICO-8).
# FAKE_P8=deaf: a stop is ignored. FAKE_P8=fail: it ends at once with an error.
FAKE_P8 = """#!/bin/sh
out="$PAPERPLANE_RUN/pico8"
mkdir -p "$out"
printf '%s\\n' "$@" > "$out/args"
pwd > "$out/cwd"
env > "$out/env"
ps -o pgid= -p $$ | tr -d ' ' > "$out/pgid"
echo $$ > "$out/pid"
[ "$FAKE_P8" = fail ] && exit 3
if [ "$FAKE_P8" = deaf ]; then trap '' TERM; else trap 'echo term >> "$out/args"; exit 0' TERM; fi
echo playing
: > "$PP_FAKE_GAME_UP"
while :; do sleep 0.05; done
"""


def pico8_zip(path, files=None, folder="pico-8/"):
    """A zip as Lexaloffle's for the Raspberry Pi: the three files that are used and some that are not."""
    if files is None:
        files = {"pico8": ARM32, "pico8_64": ARM64, "pico8.dat": b"d" * 5000, "license.txt": b"licence",
                 "readme_raspi.txt": b"read me", "lexaloffle-pico8.png": b"icon"}
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
        for name, data in files.items():
            z.writestr(folder + name, data)
    return path


class TestInstaller(unittest.TestCase):
    """pico8-install.py by itself."""

    def setUp(self):
        spec = importlib.util.spec_from_file_location("pico8_install", INSTALLER)
        self.p8 = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(self.p8)
        self.tmp = tempfile.mkdtemp(prefix="pp-p8install-")
        self.addCleanup(shutil.rmtree, self.tmp, ignore_errors=True)
        self.dir = os.path.join(self.tmp, "Roms", "pico8")
        self.zip = os.path.join(self.dir, ZIP)

    def install(self):
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            return self.p8.main(["pico8-install.py", self.dir])

    def here(self):
        return sorted(n for n in os.listdir(self.dir) if n != ZIP)

    def test_only_the_needed_files_and_splore(self):
        for folder in ("pico-8/", "", "a/b/"):
            with self.subTest(folder=folder):
                shutil.rmtree(self.dir, ignore_errors=True)
                pico8_zip(self.zip, folder=folder)
                before = open(self.zip, "rb").read()
                self.assertEqual(self.install(), 0)
                self.assertEqual(self.here(), ["Splore.p8", "license.txt", "pico8.dat", "pico8_64"])
                self.assertEqual(open(os.path.join(self.dir, "pico8_64"), "rb").read(), ARM64)
                self.assertTrue(os.access(os.path.join(self.dir, "pico8_64"), os.X_OK))
                self.assertEqual(open(self.zip, "rb").read(), before)
                self.assertTrue(read(os.path.join(self.dir, "Splore.p8")).startswith("pico-8 cartridge"))

    def test_a_wrong_zip_installs_nothing(self):
        full = {"pico8_64": ARM64, "pico8.dat": b"d" * 5000, "license.txt": b"l"}
        for why, files in (("no program", {k: v for k, v in full.items() if k != "pico8_64"}),
                           ("no data", {k: v for k, v in full.items() if k != "pico8.dat"}),
                           ("a 32-bit program", dict(full, pico8_64=ARM32)), ("a PC's program", dict(full, pico8_64=b"MZ" + bytes(60))),
                           ("an empty program", dict(full, pico8_64=b""))):
            with self.subTest(why=why):
                pico8_zip(self.zip, files)
                self.assertEqual(self.install(), 3)
                self.assertEqual(self.here(), [])

    def test_a_damaged_zip_leaves_an_older_install(self):
        write(os.path.join(self.dir, "pico8_64"), "old")
        write(self.zip, "not a zip")
        self.assertEqual(self.install(), 3)
        pico8_zip(self.zip)
        data = bytearray(open(self.zip, "rb").read())
        with zipfile.ZipFile(self.zip) as z:
            at = z.getinfo("pico-8/pico8_64").header_offset
        data[at + 30 + len("pico-8/pico8_64") + 4] ^= 0xFF  # a byte of its packed data
        with open(self.zip, "wb") as fh:
            fh.write(data)
        self.assertEqual(self.install(), 3)
        self.assertEqual(read(os.path.join(self.dir, "pico8_64")), "old")
        self.assertEqual(self.here(), ["pico8_64"])

    def test_every_zip_is_tried_until_the_right_one(self):
        """Whatever their names: carts, another computer's PICO-8, a damaged one and a folder are passed over."""
        full = {"pico8_64": ARM64, "pico8.dat": b"d" * 5000, "license.txt": b"l"}
        pico8_zip(os.path.join(self.dir, "zz carts.zip"), {"a.p8": b"pico-8 cartridge"}, folder="")
        pico8_zip(os.path.join(self.dir, "pico-8_0.3_windows.zip"), {"pico8.exe": b"MZ", "pico8.dat": b"d"})
        write(os.path.join(self.dir, "pico-8 (2).zip"), "not a zip")
        write(os.path.join(self.dir, "\u00b2.zip"), "")
        os.makedirs(os.path.join(self.dir, "zzz.zip"))
        others = self.here()
        self.assertEqual(self.install(), 3)
        self.assertEqual(self.here(), others)
        pico8_zip(os.path.join(self.dir, "0 download.ZIP"), full)
        self.assertEqual(self.install(), 0)
        self.assertEqual(self.here(), sorted(others + ["0 download.ZIP", "Splore.p8", "license.txt", "pico8.dat", "pico8_64"]))

    def test_the_newest_version_first(self):
        for version in ("0.2.7", "0.2.10", "0.2.9"):
            pico8_zip(os.path.join(self.dir, f"pico-8_{version}_raspi.zip"),
                      {"pico8_64": ARM64, "pico8.dat": version.encode(), "license.txt": b"l"})
        self.assertEqual(self.install(), 0)
        self.assertEqual(read(os.path.join(self.dir, "pico8.dat")), "0.2.10")

    def test_no_room(self):
        pico8_zip(self.zip)
        with mock.patch.object(self.p8.shutil, "disk_usage", return_value=mock.Mock(free=1000)):
            self.assertEqual(self.install(), 4)
        self.assertEqual(self.here(), [])
        with mock.patch.object(self.p8.shutil, "copyfileobj", side_effect=OSError(28, "No space left on device")):
            self.assertEqual(self.install(), 4)
        self.assertEqual(self.here(), [])

    def test_an_update_keeps_the_splore_there_is(self):
        pico8_zip(self.zip)
        write(os.path.join(self.dir, "Splore.p8"), "mine")
        self.assertEqual(self.install(), 0)
        self.assertEqual(read(os.path.join(self.dir, "Splore.p8")), "mine")


class Site(http.server.BaseHTTPRequestHandler):
    """A stand-in for the BBS. /cart: a cart; /moved: a redirect to it, or for a POST to /post; /none: 404 with a page."""
    CART = b"\x89PNG cart" * 500

    def answer(self):
        body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
        self.server.seen.append((self.command, self.path, body, self.headers.get("User-Agent")))
        if self.path == "/moved":
            self.send_response(301)
            self.send_header("Location", "/cart" if self.command == "GET" else "/post")
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        data = b"not here" if self.path == "/none" else self.CART
        self.send_response(404 if self.path == "/none" else 200)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    do_GET = do_POST = answer

    def log_message(self, *args):
        pass


@unittest.skipUnless(BASH and os.access(CURL, os.X_OK), "bash and /usr/bin/curl")
class TestWget(unittest.TestCase):
    """pico8-bin/wget, as PICO-8 runs it: its own two commands by bash's -c, as system() does with bash as /bin/sh."""

    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="pp-p8wget-")
        self.addCleanup(shutil.rmtree, self.tmp, ignore_errors=True)
        self.out = os.path.join(self.tmp, "a cart.p8.png")

    def site(self, cert=None):
        """A server on this computer, with cert (its certificate and key in one file) over https. Its address."""
        server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Site)
        server.seen = []
        server.handle_error = lambda *a: None  # a client that turns the certificate down
        if cert:
            ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            ctx.load_cert_chain(cert)
            server.socket = ctx.wrap_socket(server.socket, server_side=True, do_handshake_on_connect=False)
        threading.Thread(target=server.serve_forever, kwargs={"poll_interval": 0.02}, daemon=True).start()
        self.addCleanup(server.server_close)
        self.addCleanup(server.shutdown)
        self.seen = server.seen
        return "%s://127.0.0.1:%d" % ("https" if cert else "http", server.server_address[1])

    def sh(self, command, **env):
        e = {k: v for k, v in os.environ.items() if not k.lower().endswith("_proxy")}
        e.update(env, PATH=os.path.dirname(WGET) + ":/usr/bin:/bin", HOME=self.tmp)
        return subprocess.run([BASH, "-c", command], capture_output=True, text=True, env=e,
                              timeout=60)  # hang guard: a download that never ends

    def get(self, url, post=None, **env):
        return self.sh(f'wget "{url}" -q -O "{self.out}"' + (f" --post-file={post}" if post else ""), **env)

    def saved(self):
        with open(self.out, "rb") as fh:
            return fh.read()

    def test_it_can_be_run(self):
        self.assertTrue(os.access(WGET, os.X_OK))

    def test_a_download(self):
        url = self.site() + "/cart?nfo=1&lid=a[1]{b,c}"  # brackets as they are, never curl's lists
        r = self.get(url)
        self.assertEqual((r.returncode, r.stdout, r.stderr), (0, "", ""))
        self.assertEqual(self.saved(), Site.CART)
        self.assertEqual(self.seen, [("GET", "/cart?nfo=1&lid=a[1]{b,c}", b"", "Wget")])

    def test_a_redirect(self):
        self.assertEqual(self.get(self.site() + "/moved").returncode, 0)
        self.assertEqual(self.saved(), Site.CART)

    def test_a_post_stays_one_after_a_redirect(self):
        body = os.path.join(self.tmp, "body")
        write(body, "a=1\nb=2\n")
        self.assertEqual(self.get(self.site() + "/moved", post=body).returncode, 0)
        self.assertEqual([s[:3] for s in self.seen], [("POST", "/moved", b"a=1\nb=2\n"), ("POST", "/post", b"a=1\nb=2\n")])

    def test_a_failure_is_one_and_leaves_no_file(self):
        """An error page is never taken for a cart; nothing listening; a .curlrc in HOME is not read."""
        write(os.path.join(self.tmp, ".curlrc"), "no-fail\n")
        site = self.site()
        for url in (site + "/none", "http://127.0.0.1:1/cart", "file://" + WGET):
            with self.subTest(url=url):
                r = self.get(url)
                self.assertNotEqual(r.returncode, 0)
                self.assertIn("curl: ", r.stderr)  # PaperPlane/logs/pico8.txt says why
                self.assertFalse(os.path.exists(self.out))

    def test_what_it_does_not_know_is_an_error(self):
        url = self.site() + "/cart"
        for args in (f"-c '{url}' -O '{self.out}'", f"'{url}' '{url}' -O '{self.out}'", f"'{url}'", f"'{url}' -O", "-q"):
            with self.subTest(args=args):
                self.assertEqual(self.sh("wget " + args).returncode, 1)
        self.assertEqual(self.seen, [])

    @unittest.skipUnless(shutil.which("openssl"), "openssl")
    def test_the_bbss_certificate(self):
        """https with a P-384 key, which BusyBox's wget cannot read ("could not connect to bbs"), and P-256; one that
        nobody vouches for is turned down."""
        for curve in ("secp384r1", "prime256v1"):
            with self.subTest(curve=curve):
                key, crt, both = (os.path.join(self.tmp, curve + e) for e in (".key", ".crt", ".pem"))
                conf = os.path.join(self.tmp, "openssl.cnf")
                write(conf, "[req]\ndistinguished_name=dn\nx509_extensions=ext\nprompt=no\n[dn]\nCN=127.0.0.1\n"
                            "[ext]\nsubjectAltName=IP:127.0.0.1\nbasicConstraints=critical,CA:TRUE\n")
                for argv in (["ecparam", "-name", curve, "-genkey", "-noout", "-out", key],
                             ["req", "-x509", "-new", "-key", key, "-sha256", "-days", "2", "-config", conf, "-out", crt]):
                    subprocess.run(["openssl"] + argv, check=True, capture_output=True)
                write(both, read(crt) + read(key))
                url = self.site(both) + "/cart"
                r = self.get(url)
                self.assertNotEqual(r.returncode, 0)
                self.assertFalse(os.path.exists(self.out))
                r = self.get(url, CURL_CA_BUNDLE=crt)
                self.assertEqual((r.returncode, r.stderr), (0, ""))
                self.assertEqual(self.saved(), Site.CART)
                os.remove(self.out)


class Pico8(tp.Ports):
    def setUp(self):
        super().setUp()
        self.p8 = os.path.join(self.games, "Roms", "pico8")
        self.out = os.path.join(self.run_dir, "pico8")

    def env(self, extra=None):
        e = {"PP_PORTS_PYTHON": sys.executable, "PP_PICO8_INSTALLER": INSTALLER,
             "PP_FAKE_GAME_UP": os.path.join(self.run_dir, "ra-up"),
             "PP_PICO8_WGET": WGET, "PP_PICO8_CURL": "/bin/sh", "PP_PORTS_BASH": "/bin/sh"}  # looked for, never run
        e.update(extra or {})
        return super().env(e)

    def program(self):
        """PICO-8 as installed, the stand-in its program."""
        exec_cache.install(os.path.join(self.p8, "pico8_64"), FAKE_P8)
        write(os.path.join(self.p8, "pico8.dat"), "data")
        write(os.path.join(self.p8, "Splore.p8"), "pico-8 cartridge\n")

    def ok(self, script, env=None):
        r = self.go(script, env=env)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        return r.stdout

    def banners(self, out):
        return [line.split(" host banner ", 1)[1] for line in out.splitlines() if " host banner " in line]

    def got(self, name):
        return read(os.path.join(self.out, name))


class TestInstall(Pico8):
    """Settings > Install PICO-8 (pico8_screen.h), with the real installer."""
    # Settings from the top, round to the bottom: Input test, Reset RetroArch, Open RetroArch, Install PICO-8.
    TO_ROW = "press START\npress L1\npress UP\npress UP\npress UP\npress UP\n"

    def test_install_from_the_screen(self):
        """From the zip that is PICO-8's, whatever its name, with others beside it; then Settings without the row, and
        PICO-8 in the systems list."""
        self.games_in("GBA", "Game.gba")
        pico8_zip(os.path.join(self.p8, "My Download.ZIP"))
        write(os.path.join(self.p8, "pico-8_0.3_windows.zip"), "x")
        out = self.ok("wait\nwaitall\n" + self.TO_ROW + "snap row\npress A\nsnap screen\npress A\nwaitlog files_lists renewed=\n"
                      "snap done\npress B\nquit\n")
        self.assertIn("pico8_screen zips=1", out)
        self.assertRegex(out, r"pico8_install rc=0 ms=\d+ stopped=0")
        self.assertRegex(out, r"files_lists renewed=\d+ systems=2 was=1")
        self.assertEqual(self.banners(out), ["PICO-8 installed"])
        self.assertIn("installed PICO-8 from 'My Download.ZIP'\n", read(os.path.join(self.games, "PaperPlane", "logs", "pico8-install.txt")))
        self.assertEqual(sorted(n for n in os.listdir(self.p8) if not n.lower().endswith(".zip")),
                         ["Splore.p8", "license.txt", "pico8.dat", "pico8_64"])
        for name, png in (("row", "pico8-01-row"), ("screen", "pico8-02-screen"), ("done", "pico8-03-installed")):
            self.keep(name, png)

    def test_carts_in_another_folder_stay_in_the_list(self):
        """A cart in Roms/PICO-8, one of the other names the system's games are read under, right after an install."""
        cart = os.path.join(self.games, "Roms", "PICO-8", "Other.p8")
        write(cart, "")
        pico8_zip(os.path.join(self.p8, ZIP))
        out = self.ok("wait\nwaitall\n" + self.TO_ROW + "press A\npress A\nwaitlog files_lists renewed=\npress B\nwait\nwaitall\n"
                      "press A\nwait\npress DOWN\npress A\nwaitlog menu_back\nquit\n")
        self.assertIn("game_launch system=PICO8 emulator=pico8 splore=0 rom=" + cart, out)

    def rows(self):
        out = self.ok("wait\nwaitall\npress START\nwaitlog host settings_rows\nquit\n")
        return tp.settings_rows(out)

    def test_the_row_only_while_it_is_not_installed(self):
        """Looked at each time Settings opens: gone with both files there, back when one is missing."""
        self.games_in("GBA", "Game.gba")
        rows = self.rows()
        self.assertEqual(rows[rows.index("pico8") + 1], "ra-menu")
        self.program()
        self.assertNotIn("pico8", self.rows())
        for name in ("pico8.dat", "pico8_64"):
            os.remove(os.path.join(self.p8, name))
            self.assertIn("pico8", self.rows())
            self.program()

    def test_no_row_on_an_image_without_the_installer(self):
        self.games_in("GBA", "Game.gba")
        out = self.ok("wait\nwaitall\npress START\nwaitlog host settings_rows\nquit\n", env={"PP_PICO8_INSTALLER": "/no/such"})
        self.assertNotIn("pico8", tp.settings_rows(out))

    def test_its_name_on_the_home_screen(self):
        """PICO-8 (fake-08) until it is installed and PICO-8 from then on, in a theme and in Hangar's list and grid: at the
        start, after an install with the home screen behind it, and after its program is gone. Splore.p8 stays, so the
        count of games is the same."""
        self.games_in("PICO8", "A Cart.p8")
        write(os.path.join(self.p8, "Splore.p8"), "pico-8 cartridge\n")
        pico8_zip(os.path.join(self.p8, ZIP))
        themes = ["hangar-list", "hangar-grid"] + ["art-book-next"] * os.path.isdir(os.path.join(THEMES, "art-book-next"))
        for theme in themes:
            with self.subTest(theme=theme):
                write(os.path.join(self.games, "PaperPlane", "settings.txt"), f"theme={theme}\n")
                drawn = "waittheme\n" if theme == "art-book-next" else "wait\n"
                home = "wait\nwaitall\n" + drawn
                env = {"PP_THEMES_DIR": THEMES}
                self.ok(home + "snap fake08\n" + self.TO_ROW + "press A\npress A\nwaitlog files_lists renewed=\npress B\n" + home +
                        "snap installed\nquit\n", env=env)
                fake08, installed = self.frame("fake08"), self.frame("installed")
                self.assertNotEqual(fake08, installed)
                self.keep("fake08", f"pico8-05-{theme}-fake08")
                self.keep("installed", f"pico8-06-{theme}-installed")
                self.ok(home + "snap start\nquit\n", env=env)
                self.assertEqual(self.frame("start"), installed)
                os.remove(os.path.join(self.p8, "pico8_64"))
                self.ok(home + "snap gone\nquit\n", env=env)
                self.assertEqual(self.frame("gone"), fake08)

    def test_what_went_wrong_and_the_screen_stays(self):
        self.games_in("GBA", "Game.gba")
        write(os.path.join(self.p8, "zip"), "x")
        write(os.path.join(self.p8, "._a.zip"), "x")  # a Mac's
        out = self.ok("wait\nwaitall\n" + self.TO_ROW + "press A\npress A\nsnap none\npress B\nquit\n")
        self.assertIn("pico8_screen zips=0", out)
        self.assertEqual(self.banners(out), ["Install failed (No zip file)"])
        self.assertNotIn("pico8_install", out)
        self.keep("none", "pico8-04-no-zip")
        write(os.path.join(self.p8, ZIP), "not a zip")  # A again: the same screen, the zips tried again
        out = self.ok("wait\nwaitall\n" + self.TO_ROW + "press A\npress A\nwaitlog pico8_install rc=\npress A\n"
                      "waitlog pico8_install rc=\nquit\n")
        self.assertEqual(self.banners(out), ["Install failed (Wrong zip file)"] * 2)
        self.assertEqual(sorted(os.listdir(self.p8)), ["._a.zip", ZIP, "zip"])

    def test_the_words(self):
        with open(BIN, "rb") as fh:
            data = fh.read()
        for text in (b"Install PICO-8", b"Installing PICO-8...", b"PICO-8 installed", b"Install failed (No zip file)",
                     b"Install failed (Wrong zip file)", b"Copy the zip file to Roms/pico8", b"Zip file not found"):
            self.assertIn(text + b"\0", data)


class TestPlaying(Pico8):
    FIRST = "wait\nwaitall\npress A\nwait\npress A\n"  # the first entry of the only system's list
    SECOND = "wait\nwaitall\npress A\nwait\npress DOWN\npress A\n"
    QUIT = "ingame down F\ningame down START\nwaitlog menu_back\nquit\n"

    def setUp(self):
        super().setUp()
        self.games_in("PICO8", "A Cart (v1).p8", "Zed.png")

    def test_a_cart_runs_in_pico_8(self):
        """Its own process group, its folder, the ports' environment, its files in Saves/pico8/pico-8."""
        self.program()
        out = self.ok(self.SECOND + self.QUIT)
        rom, home = os.path.join(self.p8, "A Cart (v1).p8"), os.path.join(self.games, "Saves", "pico8", "pico-8")
        self.assertIn("game_launch system=PICO8 emulator=pico8 splore=0 rom=" + rom, out)
        self.assertEqual(self.got("args").splitlines(), ["-home", home, "-root_path", self.p8, "-desktop",
                                                         os.path.join(self.games, "Screenshots"), "-run", rom, "term"])
        self.assertTrue(os.path.isdir(home))
        self.assertEqual(self.got("cwd").strip(), os.path.realpath(self.p8))
        self.assertEqual(self.got("pgid"), self.got("pid"))
        env = self.got("env").splitlines()
        self.assertIn("SDL_GAMECONTROLLERCONFIG_FILE=" + self.gamepad_db, env)
        self.assertTrue([e for e in env if e.startswith("LD_LIBRARY_PATH=/usr/lib/aarch64-linux-gnu/ports")])
        self.assertTrue(read(os.path.join(self.games, "PaperPlane", "logs", "pico8.txt")).startswith("playing\n"))
        self.assertFalse(os.path.exists(os.path.join(self.run_dir, "ra-args")))

    def test_its_downloads_are_curls(self):
        """bash as its /bin/sh and pico8-bin first on its PATH (pico8.h), for a cart and Splore; the rest of the ports'
        environment stays, and a test boot's log says so."""
        self.program()
        for entry in (self.SECOND, self.FIRST):
            with self.subTest(splore=entry == self.FIRST):
                out = self.ok(entry + self.QUIT, env={"pp_testlog": "1"})
                self.assertIn("program_sh ok=1 sh=/bin/sh\n", out)
                env = self.got("env").splitlines()
                self.assertIn("PATH=/frontend/paperplane/pico8-bin:/usr/bin:/bin:/usr/sbin:/sbin", env)
                self.assertIn("HOME=" + os.path.join(self.games, "Saves", "ports"), env)

    def test_an_image_without_its_wget_curl_or_bash(self):
        """PICO-8 as before, with the device's /bin/sh and the ports' PATH: never bash with no wget to find."""
        self.program()
        for name in ("PP_PICO8_WGET", "PP_PICO8_CURL", "PP_PORTS_BASH"):
            with self.subTest(missing=name):
                out = self.ok(self.SECOND + self.QUIT, env={name: "/no/such", "pp_testlog": "1"})
                self.assertIn("pico8_wget own=0\n", out)
                self.assertNotIn("program_sh", out)
                self.assertIn("PATH=/frontend/paperplane/ports-bin:/usr/bin:/bin:/usr/sbin:/sbin", self.got("env").splitlines())

    def test_a_shell_that_cannot_be_put_in_place(self):
        """The log names the step, and the game starts all the same."""
        self.program()
        for step in ("unshare", "private", "sh"):
            with self.subTest(step=step):
                out = self.ok(self.SECOND + self.QUIT, env={"PP_FAKE_OWN_SH": step})
                self.assertRegex(out, r"program_sh ok=0 step=%s err=\d+\n" % step)
                self.assertIn("game_exit rc=0", out)

    def test_splore_is_first_and_opens_splore(self):
        self.program()
        write(os.path.join(self.p8, "0 Folder", "B.p8"), "")
        out = self.ok(self.FIRST + self.QUIT)
        self.assertIn("emulator=pico8 splore=1 rom=" + os.path.join(self.p8, "Splore.p8"), out)
        self.assertEqual(self.got("args").splitlines()[-2:], ["-splore", "term"])

    def test_fake_08_while_it_is_not_installed(self):
        self.program()
        os.remove(os.path.join(self.p8, "pico8.dat"))
        out = self.ok(self.SECOND + "waitlog menu_back\nquit\n")
        self.assertRegex(out, r"game_launch system=PICO8 core=\S*fake08_libretro\.so rom=")
        self.assertFalse(os.path.exists(self.out))

    def test_fake_08s_exit_save(self):
        """With fake-08's states: A goes on from it in fake-08, but not while PICO-8 itself plays, which leaves it alone."""
        states = os.path.join(self.games, "States", "pico8", "fake-08")
        state, picture = os.path.join(states, "A Cart (v1).state.auto"), os.path.join(states, "A Cart (v1).state.auto.png")
        write(state, "fake-08's")
        write(picture, "its picture")
        out = self.ok(self.FIRST + "waitlog menu_back\nquit\n")
        self.assertIn("list_resume system=PICO8 emulator=retroarch\n", out)
        self.assertRegex(out, r"game_launch system=PICO8 core=\S*fake08_libretro\.so rom=")
        self.program()
        out = self.ok(self.SECOND + self.QUIT)
        self.assertNotIn("list_resume", out)
        self.assertIn("game_launch system=PICO8 emulator=pico8 ", out)
        self.assertEqual((read(state), read(picture)), ("fake-08's", "its picture"))
        os.remove(os.path.join(self.p8, "pico8_64"))
        self.assertIn("list_resume system=PICO8 emulator=retroarch\n", self.ok(self.SECOND + "waitlog menu_back\nquit\n"))

    def test_quit_game_closes_it_at_once(self):
        """Quit game's hotkey (Menu+Start), either button first, Recent games on or off; no error, and never the same
        buttons alone."""
        self.program()
        for keys, setting in ((("F", "START"), 1), (("START", "F"), 1), (("F", "START"), 0)):
            with self.subTest(keys=keys, game_switcher=setting):
                write(os.path.join(self.games, "PaperPlane", "settings.txt"), "game_switcher=%d\n" % setting)
                out = self.ok(self.SECOND + "ingame down START\ningame up START\ningame down A\ningame up A\n" +
                              "".join("ingame down %s\n" % k for k in keys) + "waitlog menu_back\nquit\n")
                self.assertEqual(out.count("pico8_quit why=hotkey"), 1)
                self.assertRegex(out, r"game_stop after_ms=\d+ killed=0")
                self.assertIn("game_exit rc=0", out)
                self.assertEqual(self.banners(out), [])
                self.assertFalse(os.path.exists(self.request))

    def test_quit_game_kills_one_that_does_not_close(self):
        self.program()
        out = self.ok(self.SECOND + self.QUIT, env={"FAKE_P8": "deaf"})
        after = int(re.search(r"game_stop after_ms=(\d+) killed=1", out).group(1))
        self.assertGreaterEqual(after, 990)
        self.assertEqual(self.banners(out), [])
        tp.gone(self, int(self.got("pid")))

    def test_no_switch_game_and_no_recent_games(self):
        """Switch game's hotkey does nothing, and leaving a cart puts nothing in Recent games."""
        self.program()
        out = self.ok(self.SECOND + "ingame down F\ningame down SELECT\ningame up SELECT\ningame up F\n" + self.QUIT)
        self.assertNotIn("quick_open", out)
        self.assertNotIn("switcher_save", out)
        self.assertEqual(out.count("pico8_quit"), 1)
        self.assertFalse(os.path.exists(os.path.join(self.games, "PaperPlane", "recent", "recent.txt")))
        self.assertNotIn("PP_SWITCHER_", self.got("env"))

    def test_older_fake_08_games_left_out_of_recent_games(self):
        self.games_in("GBA", "Game.gba")
        text = "version=1\n"
        for i, (system, rom) in enumerate((("PICO8", "pico8/A Cart (v1).p8"), ("GBA", "gba/Game.gba"))):
            text += "game=%s\nsystem=%s\nstate=none\nframe=none\nplayed_at=%d\n" % (os.path.join(self.games, "Roms", rom), system, 1794571200 - i)
        path = os.path.join(self.games, "PaperPlane", "recent", "recent.txt")
        write(path, text)
        for installed, games in ((False, 2), (True, 1)):
            with self.subTest(installed=installed):
                if installed:
                    self.program()
                out = self.ok("wait\nwaitall\npress F\nwaitlog switcher_read\nquit\n")
                self.assertRegex(out, r"switcher_read games=%d " % games)
                self.assertEqual(read(path), text)  # kept in the file

    def test_volume_and_brightness(self):
        """The volume keys, and with Menu the brightness, as in any game; none of them reaches Quit game."""
        self.program()
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), "volume=10\nbrightness=5\n")
        for entry in (self.SECOND, self.FIRST):  # a cart, Splore
            with self.subTest(splore=entry == self.FIRST):
                out = self.ok(entry + "ingame down VOLUP\ningame up VOLUP\ningame down F\ningame down VOLUP\ningame up VOLUP\n"
                              "ingame up F\n" + self.QUIT)
                self.assertEqual(out.count("pico8_quit"), 1)
        settings = read(os.path.join(self.games, "PaperPlane", "settings.txt"))
        self.assertIn("volume=12\n", settings)
        self.assertIn("brightness=7\n", settings)
        self.assertEqual(self.bl_value("brightness"), BL_MAX * 7 // 10)

    def test_power_held_goes_back_to_the_menu(self):
        """As in a port: no state to come back to, so no power-off."""
        self.program()
        out = self.ok(self.SECOND + "ingame down POWER\nwaitlog menu_back\nquit\n")
        self.assertIn("asking the game to stop: Power held", out)
        self.assertNotIn("game_stop_poweroff", out)
        self.assertIn("game_exit rc=0", out)
        self.assertFalse(os.path.exists(os.path.join(self.games, "PaperPlane", "resume", "resume.txt")))

    def test_y_does_nothing(self):
        self.program()
        out = self.ok("wait\nwaitall\npress A\nwait\nsnap list\npress DOWN\npress Y\nsleep 300\nquit\n")
        self.assertNotIn("game_launch", out)
        self.keep("list", "pico8-05-list")

    def test_from_the_search(self):
        """The game search (search_screen.h; its keyboard opens on q) finds a cart in a folder, though Splore is the list's
        first entry; Y does nothing there either."""
        self.program()
        cart = os.path.join(self.p8, "Folder", "Quack.p8")
        write(cart, "")
        out = self.ok("wait\nwaitall\npress X\nwait\nsleep 300\npress A\npress START\npress Y\nsleep 300\nsnap found\npress A\n" + self.QUIT)
        self.assertEqual([l.split(" game_launch ", 1)[1] for l in out.splitlines() if " game_launch " in l],
                         ["system=PICO8 emulator=pico8 splore=0 rom=" + cart])
        self.keep("found", "pico8-06-search")

    def test_an_error_is_shown(self):
        self.program()
        out = self.ok(self.SECOND + "waitlog menu_back\nquit\n", env={"FAKE_P8": "fail"})
        self.assertEqual(self.banners(out), ["The game stopped with an error (3). See PaperPlane/logs."])


if __name__ == "__main__":
    unittest.main()
