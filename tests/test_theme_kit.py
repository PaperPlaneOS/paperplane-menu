#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The theme kit download (scripts/make_theme_kit.py): what the zip holds (the preview's sources and data, nothing
only this repository needs, no built-in theme's art, no keys or private paths), and that, unpacked in a folder of its
own, it builds the preview with the computer's compiler and draws a theme exactly as the repository's tool does (the
screens without box art: the kit may have no ffmpeg). Host only. Run with: python3 -I tests/test_theme_kit.py"""
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HANG_GUARD_S = 240  # the kit's first build and a run, far past what they take (about 15 s), inside the job's limit

# What the kit is made of: these files and the files under these folders, nothing else.
FILES = {"README.md", "Makefile", "LICENSE", "THIRD_PARTY.md", "paperplane-theme-kit.json", "tools/theme_preview.py",
         "tests/tourlib.py", "scripts/systems_list.py", "data/strings.txt"}
FOLDERS = ("src/", "third_party/", "tools/themec/", "data/fonts/", "kit/")
NEEDED = FILES | {"data/fonts/rounded.bin", "data/fonts/recursive.bin", "data/fonts/departure.bin",
                  "data/fonts/ubuntu-mono-derivative-paperplane.bin", "data/fonts/LICENCE-UbuntuFont.txt",
                  "data/fonts/LICENSE-RoundedMplus.txt", "data/fonts/OFL-Recursive.txt", "data/fonts/OFL-DepartureMono.txt",
                  "src/core/ui.c", "tools/themec/themec.c", "third_party/stb/stb_image.h"}
PICTURE = re.compile(r"\.(png|jpe?g|gif|webp|bmp|svg|ppz|pack)$", re.I)
# Names never in the kit: Cart's slot art, scraped box art and labels, photos. The menu's own C sources are code, not
# art, whatever their names say (the scraper's: src/scrape/, src/features/scraper*.c).
NEVER_NAMED = re.compile(r"slot|screenscraper|scrape|photo|boxart|labels", re.I)
CODE = re.compile(r"^src/.*\.(c|h|inc)$")
SECRET_NAME = re.compile(r"(\.pem|\.key|\.p12|\.env|id_rsa|id_ed25519|credentials[^/]*)$", re.I)
# Text that only this computer or the private repository has, or a private key.
NEVER_IN_TEXT = [b"/Users/", b"paperplane-private", b"PRIVATE KEY-----"]
TINY = "format = 2\ntheme.name = Tiny\ntheme.author = PaperPlane tests\nview.home = row@1\ncolour.background = 102030\n" \
       "colour.text = f0f0f0\n"


class Kit(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.mkdtemp(prefix="pp-kit-test-")
        r = subprocess.run([sys.executable, "-I", os.path.join(ROOT, "scripts", "make_theme_kit.py"), "--version", "test",
                            "--out", cls.tmp], capture_output=True, text=True, timeout=HANG_GUARD_S)
        assert r.returncode == 0, r.stdout + r.stderr
        cls.zip = os.path.join(cls.tmp, "paperplane-theme-kit-test.zip")
        with zipfile.ZipFile(cls.zip) as z:
            cls.names = z.namelist()
            cls.data = {n: z.read(n) for n in cls.names}

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp, ignore_errors=True)

    def rel(self):
        top = "paperplane-theme-kit-test/"
        self.assertTrue(all(n.startswith(top) for n in self.names), self.names[:5])
        return {n[len(top):] for n in self.names}

    def test_only_the_kits_files(self):
        rel = self.rel()
        self.assertEqual(sorted(n for n in rel if n not in FILES and not n.startswith(FOLDERS)), [])
        self.assertEqual(sorted(NEEDED - rel), [])
        tracked = set(subprocess.run(["git", "-C", ROOT, "ls-files", "src", "third_party", "tools/themec", "kit"],
                                     capture_output=True, text=True, check=True).stdout.split())
        self.assertEqual(sorted(n for n in rel if n.startswith(("src/", "third_party/", "tools/themec/", "kit/"))
                                and n not in tracked), [])  # sources: only what git tracks
        meta = json.loads(self.data["paperplane-theme-kit-test/paperplane-theme-kit.json"])
        self.assertEqual(meta["version"], "test")

    def test_no_art_secrets_or_private_paths(self):
        for n in self.rel():
            self.assertFalse(PICTURE.search(n) and not n.startswith(("kit/starter/art/", "kit/examples/")), n)
            self.assertFalse(NEVER_NAMED.search(n) and not CODE.search(n), n)
            self.assertFalse(SECRET_NAME.search(n), n)
            self.assertFalse(re.search(r"(^|/)(AGENTS|CLAUDE|TODO)\.md$|(^|/)\.git", n), n)
        for n, data in self.data.items():
            for text in NEVER_IN_TEXT:
                self.assertNotIn(text, data, n)

    def test_unpacked_it_builds_and_draws_as_the_repository(self):
        kit = os.path.join(self.tmp, "unpacked")
        with zipfile.ZipFile(self.zip) as z:
            z.extractall(kit)
        top = os.path.join(kit, "paperplane-theme-kit-test")
        theme = os.path.join(self.tmp, "tiny")
        os.makedirs(theme)
        with open(os.path.join(theme, "theme.txt"), "w") as fh:
            fh.write(TINY)
        args = [theme, "--size", "720x540", "--text", "normal"]
        r = subprocess.run([sys.executable, "-I", os.path.join(top, "tools", "theme_preview.py")] + args +
                           ["--out", os.path.join(self.tmp, "kit-out")], capture_output=True, text=True,
                           timeout=HANG_GUARD_S, cwd=self.tmp)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        built = os.path.join(top, "out")  # the kit's own build folder, not this repository's
        self.assertTrue(os.path.isfile(os.path.join(built, "bin", "pp-menu-host")))
        self.assertTrue(os.path.isfile(os.path.join(built, "themec", "ppthemec")))
        r = subprocess.run([sys.executable, "-I", os.path.join(ROOT, "tools", "theme_preview.py")] + args +
                           ["--out", os.path.join(self.tmp, "repo-out")], capture_output=True, text=True,
                           timeout=HANG_GUARD_S)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        kit_shots, repo_shots = (os.path.join(self.tmp, d, "shots") for d in ("kit-out", "repo-out"))
        self.assertEqual(sorted(os.listdir(kit_shots)), sorted(os.listdir(repo_shots)))
        compared = 0
        for n in os.listdir(kit_shots):
            if n.startswith("games."):  # box art only where ffmpeg is
                continue
            with open(os.path.join(kit_shots, n), "rb") as a, open(os.path.join(repo_shots, n), "rb") as b:
                self.assertEqual(a.read(), b.read(), n)
            compared += 1
        self.assertGreaterEqual(compared, 5)


if __name__ == "__main__":
    unittest.main(verbosity=1)
