#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The theme documents and examples of the kit (kit/): the key reference and the AI theme spec are as
scripts/gen_theme_docs.py makes them from the converter's own table (so they cannot drift from what it accepts), the
spec quotes the two example themes as they are, the documents name no key the table does not know, and every example
theme (the starter, the fuller one, and each complete theme.txt the spec shows) builds at every screen size with
--strict, every language's texts and not one warning. The art scripts still make the pictures the themes name.
Host only: the host converter (make themec). Run with: python3 -I tests/test_theme_docs.py"""
import concurrent.futures
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
KIT = os.path.join(ROOT, "kit")
TOOL = os.path.join(ROOT, "out", "themec", "ppthemec")
ENV = dict(os.environ, ASAN_OPTIONS="detect_leaks=0")
sys.path.insert(0, os.path.join(ROOT, "scripts"))
sys.dont_write_bytecode = True
import build_theme  # noqa: E402  strings_text: the layout check's texts in every language
import gen_theme_docs as gen  # noqa: E402
import theme_preview  # noqa: E402  (tools/, put on the path by gen_theme_docs) the screen sizes

SIZES = theme_preview.DEVICE_SIZES + theme_preview.MORE_SIZES
EXAMPLES = {"starter": os.path.join(KIT, "starter"), "full": os.path.join(KIT, "examples", "full")}


def png_size(path):
    with open(path, "rb") as fh:
        head = fh.read(24)
    assert head[:8] == b"\x89PNG\r\n\x1a\n", path
    return struct.unpack(">II", head[16:24])


class Docs(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.mkdtemp(prefix="pp-theme-docs-")
        cls.strings = os.path.join(cls.tmp, "strings.txt")
        with open(cls.strings, "w") as fh:
            fh.write(build_theme.strings_text())
        cls.facts = gen.Facts(TOOL)
        # The themes to build: the examples, and each complete theme.txt the spec template shows without files
        # (format = 2 and no path), each in a folder of its own.
        cls.themes = dict(EXAMPLES)
        with open(os.path.join(KIT, "theme-spec.md.in")) as fh:
            blocks = fh.read().split("```")[1::2]
        for i, text in enumerate(b for b in blocks if "\nformat = 2\n" in "\n" + b and "/" not in b):
            src = cls.themes[f"snippet{i}"] = os.path.join(cls.tmp, f"snippet{i}")
            os.makedirs(src)
            with open(os.path.join(src, "theme.txt"), "w") as fh:
                fh.write(text.lstrip("\n"))
        jobs = [(name, size) for name in cls.themes for size in SIZES]
        with concurrent.futures.ThreadPoolExecutor(os.cpu_count() or 4) as pool:
            cls.reports = dict(zip(jobs, pool.map(lambda j: cls.build(*j), jobs)))

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp, ignore_errors=True)

    @classmethod
    def build(cls, name, size):
        """(exit status, the converter's report) for a theme at one size, --strict, with every language's texts: one
        size a run, so the sizes build side by side."""
        out = os.path.join(cls.tmp, f"{name}-{size}")
        report = out + ".report"
        r = subprocess.run([TOOL, "--strict", "--strings", cls.strings, "--report", report, "--size", size,
                            cls.themes[name], out], capture_output=True, text=True, env=ENV)
        with open(report) as fh:
            return r.returncode, fh.read() + r.stderr

    def assert_clean(self, name):
        for size in SIZES:
            code, text = self.reports[(name, size)]
            self.assertEqual(code, 0, text)
            self.assertEqual([ln for ln in text.splitlines() if ln.startswith(("warning", "refused"))], [], text)
            self.assertIn(f"size {size}: built", text)
            self.assertTrue(text.rstrip().endswith("result: built"), text)

    def test_generated_files_are_current(self):
        r = subprocess.run([sys.executable, "-I", os.path.join(ROOT, "scripts", "gen_theme_docs.py"), "--check"],
                           capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)

    def test_spec_quotes_the_examples(self):
        with open(os.path.join(KIT, "theme-spec.md")) as fh:
            spec = fh.read()
        for path in EXAMPLES.values():
            with open(os.path.join(path, "theme.txt")) as fh:
                self.assertIn("```\n" + fh.read().rstrip("\n") + "\n```", spec, path)
        with open(os.path.join(KIT, "starter", "THEME-SPEC.md")) as fh:
            self.assertEqual(fh.read(), spec)
        self.assertNotIn("<!-- generate:", spec)

    def test_every_key_is_in_the_spec(self):
        with open(os.path.join(KIT, "theme-spec.md")) as fh:
            spec = fh.read()
        for k in self.facts.keys["keys"]:
            self.assertIn(k["key"] + (" -> " if k["status"] == "renamed" else ""), spec, k["key"])
        for s in self.facts.systems:
            self.assertIn(f"| `{s['key']}` | {s['name']} | `{s['theme']}` |", spec)

    def test_documents_name_only_known_keys(self):
        for rel in gen.KIT_PROSE:
            with open(os.path.join(KIT, rel)) as fh:
                self.assertEqual(gen.unknown_keys(self.facts, fh.read()), [], rel)
        # The check itself: a word the table does not know is found, a key, a key's beginning and a file are not.
        self.assertEqual(gen.unknown_keys(self.facts, "home.clock.pos home.clock games.place.colour frame.GBA.fit "
                                                      "background.picture.<SYSTEM> theme.txt home.clock.where"),
                         ["home.clock.where"])

    def test_examples_build_clean_at_every_size(self):
        for name in EXAMPLES:
            with self.subTest(name):
                self.assert_clean(name)

    def test_spec_snippets_build_clean_at_every_size(self):
        snippets = [n for n in self.themes if n.startswith("snippet")]
        self.assertGreaterEqual(len(snippets), 1)
        for name in snippets:
            with self.subTest(name):
                self.assert_clean(name)

    def test_art_scripts_make_the_pictures(self):
        """Each make_art.py, run in a copy of nothing but itself, writes the same files at the same sizes as the
        folder holds."""
        for name, path in EXAMPLES.items():
            work = os.path.join(self.tmp, "art-" + name)
            os.makedirs(work)
            shutil.copy(os.path.join(path, "make_art.py"), work)
            subprocess.run([sys.executable, "-I", os.path.join(work, "make_art.py")], check=True)

            def pictures(top):
                out = {}
                for d, _, files in os.walk(os.path.join(top, "art")):
                    for n in files:
                        p = os.path.join(d, n)
                        out[os.path.relpath(p, top)] = png_size(p)
                return out
            with self.subTest(name):
                self.assertEqual(pictures(work), pictures(path))


if __name__ == "__main__":
    unittest.main(verbosity=1)
