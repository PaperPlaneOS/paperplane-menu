#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The theme preview (tools/theme_preview.py) on a tiny theme made here, refused at one size: the report (warnings
first, the refused size with the hint the device shows), the frames of each size, index.html, the theme's folder left
as it was; and --watch, which runs again when theme.txt changes. Host only: the layout tour's host build and the host
converter (the tool makes them if missing). Run with: python3 -I tests/test_theme_preview.py"""
import os
import queue
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import threading
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TOOL = os.path.join(ROOT, "tools", "theme_preview.py")
HANG_GUARD_S = 120  # a run, far past what one takes (about 5 s), and inside the job's limit

# A row home whose system name has no room at 640x480 (its size section), so that size is refused for its layout;
# home.foo is an unknown key (a warning).
TINY = """format = 2
theme.name = Tiny
theme.author = PaperPlane tests
view.home = row@1
colour.background = 102030
colour.text = f0f0f0
home.foo = 1
home.name.pos = 0.5 0.5

[size 640x480]
home.name.size = 0.01
"""


def png_size(path):
    with open(path, "rb") as fh:
        head = fh.read(24)
    assert head[:8] == b"\x89PNG\r\n\x1a\n", path
    return struct.unpack(">II", head[16:24])


def snapshot(d):
    out = {}
    for base, _, files in os.walk(d):
        for n in files:
            p = os.path.join(base, n)
            with open(p, "rb") as fh:
                out[os.path.relpath(p, d)] = fh.read()
    return out


class Preview(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        # The tool's own build first, outside the runs' guard: one compiler run of nearly a minute with GCC, more on a
        # busy computer.
        r = subprocess.run([sys.executable, "-I", "-c", f"import sys; sys.path.insert(0, {os.path.dirname(TOOL)!r}); "
                            "import theme_preview; theme_preview.build()"], capture_output=True, text=True)
        assert r.returncode == 0, r.stdout + r.stderr

    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="pp-preview-test-")
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.theme = os.path.join(self.tmp, "tiny")
        os.makedirs(self.theme)
        with open(os.path.join(self.theme, "theme.txt"), "w") as fh:
            fh.write(TINY)
        self.out = os.path.join(self.tmp, "out")

    def test_report_frames_and_contact_sheet(self):
        before = snapshot(self.theme)
        r = subprocess.run([sys.executable, "-I", TOOL, self.theme, "--size", "640x480", "--size", "720x540",
                            "--text", "normal", "--out", self.out], capture_output=True, text=True,
                           timeout=HANG_GUARD_S)
        self.assertEqual(r.returncode, 1, r.stdout + r.stderr)  # a size refused
        lines = r.stdout.splitlines()
        self.assertIn("  theme.txt:7: home.foo: unknown key (ignored)", lines)
        self.assertLess(lines.index("Warnings:"), lines.index("Sizes:"))
        self.assertLess(lines.index("  theme.txt:7: home.foo: unknown key (ignored)"), lines.index("Sizes:"))
        self.assertIn("  640x480   refused: Can't open theme (Doesn't fit screen)", lines)
        self.assertIn("            layout at Text size Normal, language en: a name does not fit home.name's size", lines)
        self.assertTrue(any(ln.startswith("  720x540   built, ") for ln in lines), r.stdout)
        shots = os.path.join(self.out, "shots")
        self.assertEqual(sorted(os.listdir(shots)), sorted([
            "refused.hint.640x480-normal.png", "home.first.720x540-normal.png", "home.middle.720x540-normal.png",
            "home.settings.720x540-normal.png", "move.half.720x540-normal.png", "games.list.720x540-normal.png",
            "appearance.theme-row.720x540-normal.png"]))
        self.assertEqual(png_size(os.path.join(shots, "refused.hint.640x480-normal.png")), (640, 480))
        self.assertEqual(png_size(os.path.join(shots, "home.first.720x540-normal.png")), (720, 540))
        with open(os.path.join(self.out, "index.html")) as fh:
            page = fh.read()
        for name in os.listdir(shots):
            self.assertIn(f'src="shots/{name}?', page)
        self.assertIn("Can&#x27;t open theme (Doesn&#x27;t fit screen)", page)
        self.assertIn("version.js", page)
        self.assertTrue(os.path.isfile(os.path.join(self.out, "version.js")))
        with open(os.path.join(self.out, "report.txt")) as fh:
            self.assertEqual(fh.read().splitlines(), lines[:lines.index("Sizes:") + 4])
        self.assertEqual(snapshot(self.theme), before)  # nothing written into the theme's folder

    def test_watch_runs_again_on_a_change(self):
        p = subprocess.Popen([sys.executable, "-I", TOOL, self.theme, "--size", "640x480", "--text", "normal",
                              "--out", self.out, "--watch"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        self.addCleanup(p.kill)
        lines = queue.Queue()
        threading.Thread(target=lambda: [lines.put(ln.rstrip("\n")) for ln in p.stdout], daemon=True).start()
        seen = []

        def until(text):
            while True:
                try:
                    ln = lines.get(timeout=HANG_GUARD_S)  # hang guard: a run that never prints its line
                except queue.Empty:
                    self.fail(f"no {text!r} after {HANG_GUARD_S} s:\n" + "\n".join(seen))
                seen.append(ln)
                if ln.startswith(text):
                    return

        until("Watching for changes")
        self.assertIn("  640x480   refused: Can't open theme (Doesn't fit screen)", seen)
        with open(os.path.join(self.out, "version.js")) as fh:
            first = fh.read()
        new = os.path.join(self.tmp, "theme.txt")
        with open(new, "w") as fh:
            fh.write(TINY.split("home.name.pos")[0])  # the name in the view's own place: it fits
        os.replace(new, os.path.join(self.theme, "theme.txt"))  # whole: the watch never reads it half written
        until("Changed: theme.txt")
        start = len(seen)
        until("Contact sheet: ")
        self.assertTrue(any(ln.startswith("  640x480   built, ") for ln in seen[start:]), "\n".join(seen))
        with open(os.path.join(self.out, "version.js")) as fh:
            self.assertNotEqual(fh.read(), first)  # an open index.html reloads
        self.assertIn("home.first.640x480-normal.png", os.listdir(os.path.join(self.out, "shots")))
        p.send_signal(signal.SIGINT)
        self.assertEqual(p.wait(timeout=HANG_GUARD_S), 1)  # hang guard: Ctrl-C ends the watch


if __name__ == "__main__":
    unittest.main(verbosity=1)
