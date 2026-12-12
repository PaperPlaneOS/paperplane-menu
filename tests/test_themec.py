#!/usr/bin/env python3
"""The theme converter, ppthemec (tools/themec): small source themes (tests/themec/sources/) built for a few screen
sizes, each pack's SHA-256 and the report pinned in tests/themec/golden.json, and what the packs hold checked against
the design (the smallest theme's derived colours, the values item, the items' order, refusals, the stamp, the errors
file, --picture). Run with: python3 -I tests/test_themec.py [--update] (--update rewrites the goldens: a deliberate
change only).

The test pictures are drawn here (PNG) into a temporary copy of each source, beside the committed JPEG; the font is
Pixel's VT323 (themes/pixel/fonts). Host only: the host converter (make themec)."""
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HERE = os.path.join(ROOT, "tests", "themec")
GOLDEN = os.path.join(HERE, "golden.json")
TOOL = os.path.join(ROOT, "out", "themec", "ppthemec")
FONT = os.path.join(ROOT, "themes", "pixel", "fonts", "VT323-Regular.ttf")
SIZES = ["640x480", "720x480"]
UPDATE = "--update" in sys.argv
if UPDATE:
    sys.argv.remove("--update")
ENV = dict(os.environ, ASAN_OPTIONS="detect_leaks=0")


def png(path, w, h, px):
    """An RGBA PNG of px(x, y) -> (r, g, b, a)."""
    rows = b"".join(b"\0" + b"".join(bytes(px(x, y)) for x in range(w)) for y in range(h))

    def chunk(t, b):
        return struct.pack(">I", len(b)) + t + b + struct.pack(">I", zlib.crc32(t + b) & 0xFFFFFFFF)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as fh:
        fh.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) +
                 chunk(b"IDAT", zlib.compress(rows, 6)) + chunk(b"IEND", b""))


def pictures(d):
    """The test pictures, the same pixels every run."""
    png(os.path.join(d, "art", "tile.png"), 32, 32, lambda x, y: (0xF1, 0xE7, 0xD4, 255) if (x * 7 + y * 13) % 61 else (0xC9, 0xB8, 0x98, 255))
    png(os.path.join(d, "art", "dark-tile.png"), 24, 24, lambda x, y: (0x10, 0x18, 0x20, 255) if (x + 2 * y) % 5 else (0x30, 0x38, 0x40, 255))
    png(os.path.join(d, "art", "icon.png"), 64, 64,
        lambda x, y: (40 + x * 3, 90, 200 - y * 2, 255) if (x - 32) ** 2 + (y - 32) ** 2 < 900 else (0, 0, 0, 0))
    png(os.path.join(d, "art", "stripe.png"), 120, 400, lambda x, y: (x * 2, y * 255 // 400, 128, 255 if x > y // 8 else 0))
    png(os.path.join(d, "art", "logo.png"), 200, 80, lambda x, y: (255, 255, 255, 255 if 10 < y < 70 and (x // 20) % 2 else 0))
    for w, h in ((640, 480), (720, 480)):
        png(os.path.join(d, "art", f"screen-{w}x{h}.png"), w, h,
            lambda x, y: (0xF1, 0xE7, 0xD4, 255) if y < 300 or (x + y) % 61 else (0x8D, 0x7F, 0x66, 255))


def source(case, tmp):
    """A copy of the case's source with the pictures and the font beside it."""
    d = os.path.join(tmp, case)
    shutil.copytree(os.path.join(HERE, "sources", case), d)
    pictures(d)
    os.makedirs(os.path.join(d, "fonts"), exist_ok=True)
    shutil.copyfile(FONT, os.path.join(d, "fonts", "VT323-Regular.ttf"))
    return d


def convert(src, out, *extra, sizes=SIZES):
    cmd = [TOOL] + [a for s in sizes for a in ("--size", s)] + list(extra) + [src, out]
    r = subprocess.run(cmd, capture_output=True, text=True, env=ENV)
    return r.returncode, r.stdout, r.stderr


def read_pack(path):
    """{name: bytes}, in order, checked as src/features/themepack.c checks a pack."""
    with open(path, "rb") as fh:
        data = fh.read()
    assert data[:8] == b"PPPACK2\0", "magic"
    n, size = struct.unpack_from("<II", data, 8)
    assert 1 <= n <= 512 and size == len(data), "header"
    out, at = {}, 16 + 64 * n
    for i in range(n):
        e = data[16 + 64 * i:16 + 64 * (i + 1)]
        name = e[:56].rstrip(b"\0").decode("ascii")
        off, ln = struct.unpack_from("<II", e, 56)
        assert off == at and ln >= 1 and name not in out and re.fullmatch(r"[A-Za-z0-9_./-]{1,55}", name), f"item {i}"
        out[name] = data[off:off + ln]
        at += ln
    assert at == size
    return out


def thm_enum():
    """enum thm_v's names and values (src/features/themev2.h), for reading the values item."""
    with open(os.path.join(ROOT, "src", "features", "themev2.h")) as fh:
        text = fh.read()
    body = re.search(r"enum thm_v \{(.*?)\};", text, re.S).group(1)
    body = re.sub(r"/\*.*?\*/", "", body, flags=re.S)
    known, v = {"PP_ROLE_COUNT": 18, "TR_COUNT": 6}, -1
    for item in [i.strip() for i in body.split(",") if i.strip()]:
        if "=" in item:
            name, expr = (s.strip() for s in item.split("="))
            v = sum(known[t] if t in known else int(t) for t in (s.strip() for s in expr.split("+")))
        else:
            name, v = item, v + 1
        known[name] = v
    return known


def values(item):
    """(values by enum name, face names) of a PPTHM2 item."""
    assert item[:8] == b"PPTHM2\0\0"
    count, faces = struct.unpack_from("<II", item, 8)
    vals = struct.unpack_from(f"<{count}i", item, 20)
    names = [item[20 + 4 * count + 24 * i:20 + 4 * count + 24 * (i + 1)].rstrip(b"\0").decode() for i in range(faces)]
    enum = thm_enum()
    assert enum["THM_COUNT"] == count
    return {k: vals[i] for k, i in enum.items() if k.startswith("THM_") and i < count}, names


ROLES = ["background", "panel", "text", "text_dim", "line", "border", "warning", "status", "charging", "battery_low",
         "bolt", "toggle", "title_text", "selected_text", "accent", "selected_row", "title_line", "hint_key"]


def roles_of(item):
    """The values item's roles (THM_ROLE + enum pp_role_id) as rrggbb."""
    return {r: "%06x" % struct.unpack_from("<i", item, 20 + 4 * i)[0] for i, r in enumerate(ROLES)}


def sha(b):
    return hashlib.sha256(b).hexdigest()


class Converter(unittest.TestCase):
    golden = {}

    @classmethod
    def setUpClass(cls):
        r = subprocess.run(["make", "-s", "-C", ROOT, "themec"], capture_output=True, text=True)
        if r.returncode:
            raise RuntimeError(f"make themec:\n{r.stdout}{r.stderr}")
        if os.path.exists(GOLDEN):
            with open(GOLDEN) as fh:
                cls.golden = json.load(fh)
        cls.tmp = tempfile.mkdtemp(prefix="pp-themec-")
        cls.seen = {}

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp, ignore_errors=True)
        if UPDATE:
            merged = dict(cls.golden)
            merged.update(cls.seen)
            with open(GOLDEN, "w") as fh:
                json.dump(dict(sorted(merged.items())), fh, indent=1)
                fh.write("\n")

    def case(self, case, *extra, sizes=SIZES, key=None):
        """Builds a case; its exit code, report and packs' SHA-256 compared with the golden (or recorded)."""
        key = key or case
        out = os.path.join(self.tmp, key + "-out")
        code, report, err = convert(source(case, os.path.join(self.tmp, key + "-src")), out, *extra, sizes=sizes)
        packs = {}
        if os.path.isdir(out):
            for n in sorted(os.listdir(out)):
                if n.endswith(".pack"):
                    with open(os.path.join(out, n), "rb") as fh:
                        packs[n] = sha(fh.read())
        got = {"exit": code, "report": report.splitlines(), "packs": packs}
        if UPDATE:
            self.seen[key] = got
        else:
            self.assertIn(key, self.golden, "no golden: run python3 -I tests/test_themec.py --update")
            self.assertEqual(got, self.golden[key], err)
        return code, report, out

    def test_mint_derives_the_designs_colours(self):
        """DESIGN 3.8's smallest theme: everything else from Hangar or derived (4.3, 4.4)."""
        code, report, out = self.case("mint")
        self.assertEqual(code, 0, report)
        items = read_pack(os.path.join(out, "640x480.pack"))
        self.assertEqual(list(items), ["values", "meta"])
        r = roles_of(items["values"])
        # DESIGN 3.8's numbers.
        want = {"background": "0f1f1a", "text": "e6f2ee", "accent": "1f7a5c", "panel": "20302b", "text_dim": "909e99",
                "line": "505e5a", "border": "505e5a", "status": "c6d2ce", "selected_text": "ffffff", "hint_key": "62a28d",
                "warning": "f2c14e", "charging": "4cc36a", "battery_low": "e5534b", "bolt": "ffffff", "toggle": "4a5563",
                "title_text": "e6f2ee", "selected_row": "1f7a5c", "title_line": "1f7a5c"}
        self.assertEqual(r, want)
        v, faces = values(items["values"])
        self.assertEqual((v["THM_VIEW_HOME"], v["THM_VIEW_GAMES"], v["THM_FONT_BODY"], v["THM_BARS"], v["THM_TITLE_LINE"]),
                         (0, 0, 3, 0, 0))
        self.assertEqual(faces, [""] * 8)
        self.assertIn(b"name=Mint\n", items["meta"])
        self.assertIn("warning: no theme.author", report)

    def test_strict_needs_author_and_licence(self):
        code, report, out = self.case("mint", "--strict", key="mint-strict")
        self.assertEqual(code, 1)
        self.assertIn("refused: theme.author and theme.licence are required", report)
        self.assertFalse(os.path.exists(os.path.join(out, "640x480.pack")))

    def test_every_key(self):
        """Every key taken: no warning but the advisory scroll bar contrast; the values as given."""
        code, report, out = self.case("every", "--copy-texts", "--stamp")
        self.assertEqual(code, 0, report)
        self.assertEqual([ln for ln in report.splitlines() if ln.startswith("warning") and "no artwork for" not in ln], [])
        items = read_pack(os.path.join(out, "640x480.pack"))
        names = list(items)
        self.assertEqual(names[:4], ["values", "meta", "bg", "home/bg"])
        # Fonts at Normal text size, the entries' pictures, then the Large text size's fonts.
        self.assertEqual(names[4:9], ["font/title-29", "font/text-19", "font/text-24", "font/text-25", "font/title-38"])
        self.assertLess(names.index("home/art/GBA"), names.index("font/title-48"))
        self.assertIn("home/logo/GBA", names)
        self.assertNotIn("home/icon/GBA", names)  # icons belong to the row and grid views
        v, faces = values(items["values"])
        self.assertEqual(faces[:2], ["title", "text"])
        self.assertEqual((v["THM_VIEW_HOME"], v["THM_FONT_BODY"], v["THM_ROW"], v["THM_BORDER"], v["THM_SCROLL"]), (2, 2, 1, 1, 1))
        self.assertEqual((v["THM_TITLE_LINE_PX"], v["THM_BG"], v["THM_HOME_BG"], v["THM_MOVE_KIND"], v["THM_MOVE_MS"]), (3, 1, 1, 1, 300))
        self.assertEqual((v["THM_MOVE_EASE"], v["THM_MOVE_PILE"], v["THM_FADE_IN_MS"], v["THM_ICON_TINT"]), (1, 4, 100, 1))
        self.assertEqual((v["THM_HOME_BAR_OPACITY"], v["THM_HOME_NAME_SHADOW"], v["THM_HOME_STRIPES_VISIBLE"]), (900000, 550000, 4000000))
        self.assertEqual((v["THM_HOME_LOGO_Y"], v["THM_HOME_LOGO_H"], v["THM_HOME_STATUS_RIGHT"]), (216, 144, 621))
        f = v["THM_FONT_FACE"]
        self.assertEqual(f, 1)  # the title bar: face 1
        self.assertEqual(struct.unpack_from("<II", items["bg"], 8), (640, 480))
        v720, _ = values(read_pack(os.path.join(out, "720x480.pack"))["values"])
        self.assertEqual(v720["THM_HOME_STRIPES_VISIBLE"], 4500000)  # [shape 3:2]
        with open(os.path.join(out, "stamp")) as fh:
            stamp = fh.read().splitlines()
        self.assertTrue(stamp[0].endswith(" theme.txt"))
        self.assertTrue(all(re.fullmatch(r"\d+ \d+ \S.*", ln) for ln in stamp))
        self.assertIn("art/photo.jpg", " ".join(stamp))
        self.assertTrue(os.path.isfile(os.path.join(out, "theme.txt")) and os.path.isfile(os.path.join(out, "LICENCE.txt")))

    def test_row(self):
        """The row view: the tile, the home view's background per size, like = and pixel faces."""
        code, report, out = self.case("row", sizes=SIZES + ["720x720"])
        self.assertEqual(code, 0, report)
        items = read_pack(os.path.join(out, "720x480.pack"))
        v, faces = values(items["values"])
        self.assertEqual((v["THM_VIEW_HOME"], v["THM_BG"], v["THM_HOME_BG"]), (3, 2, 1))
        self.assertEqual((v["THM_HOME_NAME_W"], v["THM_HOME_ROW_STEP"], v["THM_HOME_STATUS_RIGHT"]), (620, 177, 708))
        self.assertEqual(struct.unpack_from("<II", items["bg"], 8), (32, 32))  # the tile, unscaled
        self.assertEqual(struct.unpack_from("<II", items["home/icon-sel/GBA"], 8), (176, 176))
        self.assertEqual(faces[0], "text")
        f = items["font/text-25"]
        self.assertEqual(f[:8], b"PPFONT1\0")
        v1, _ = values(read_pack(os.path.join(out, "720x720.pack"))["values"])
        self.assertEqual(v1["THM_HOME_NAME_Y"], 216)  # [shape 1:1]: 0.3 of 720
        self.assertNotIn("home/bg", read_pack(os.path.join(out, "720x720.pack")))
        self.assertIn("warning: no icon for:", report)  # without --strict the fallbacks are listed

    def test_bad_lines_are_warnings(self):
        code, report, out = self.case("bad")
        self.assertEqual(code, 0, report)
        for text in ("no \"=\"", "a section not understood", "no.such.key: unknown key", "colour.mauve: unknown key",
                     "view.home = carousel@2", "view.games = shelf@1", "font.body = comic", "chrome.border = 9",
                     "move.ms = fast", "picture ../outside.png not a path inside the theme's folder", "art/missing.png missing",
                     "icon.NOPE: no such system", "not-a-picture.png not a PNG or JPEG", "home.bar.opacity = 2",
                     "like = 999x999", "font.title_bar.size = big", "colour.background = 12345", "given again",
                     "font.home_help.face = nothere", "fonts/missing.ttf missing"):
            self.assertIn(text, report)
        v, _ = values(read_pack(os.path.join(out, "640x480.pack"))["values"])
        self.assertEqual((v["THM_VIEW_HOME"], v["THM_VIEW_HOME_ASKED"], v["THM_VIEW_GAMES_ASKED"]), (0, 1, 1))

    def test_unreadable_is_refused(self):
        errors = os.path.join(self.tmp, "unreadable-errors.txt")
        code, report, out = self.case("unreadable", "--errors", errors)
        self.assertEqual(code, 1)
        self.assertIn("refused: readability: text 606060 on background 404040", report)
        with open(errors) as fh:
            self.assertEqual(fh.read(), report)
        self.assertFalse(os.path.exists(os.path.join(out, "640x480.pack")))

    def test_errors_file_removed_when_built(self):
        errors = os.path.join(self.tmp, "mint-errors.txt")
        with open(errors, "w") as fh:
            fh.write("old\n")
        d = source("mint", os.path.join(self.tmp, "mint-errors-src"))
        code, _report, _err = convert(d, os.path.join(self.tmp, "mint-errors-out"), "--errors", errors)
        self.assertEqual(code, 0)
        self.assertFalse(os.path.exists(errors))

    def test_format_3_is_refused(self):
        code, report, _out = self.case("format3")
        self.assertEqual(code, 1)
        self.assertIn("format 3 needs a newer PaperPlane", report)

    def test_a_size_whose_layout_does_not_fit(self):
        code, report, out = self.case("layout")
        self.assertEqual(code, 0, report)
        self.assertIn("size 640x480: refused: layout at Text size Normal, language en: the name reaches the count", report)
        self.assertFalse(os.path.exists(os.path.join(out, "640x480.pack")))
        self.assertTrue(os.path.exists(os.path.join(out, "720x480.pack")))
        code, report, _out = self.case("layout", "--strict", key="layout-strict")
        self.assertEqual(code, 1)

    def test_strings_file(self):
        """--strings: every language's texts in the layout check."""
        strings = os.path.join(self.tmp, "strings.txt")
        with open(strings, "w") as fh:
            fh.write("lang xx\ntitle " + "W" * 60 + "\nhint A Open\ncount 9999 games\nclock 12:59 am\nosd Vol 100\njoin %s · %s\n")
        code, report, _out = self.case("row", "--strings", strings, key="row-strings")
        self.assertEqual(code, 1)
        self.assertIn("language xx: a name does not fit its width", report)

    def test_the_menus_backgrounds_pass_as_themes(self):
        """Each Background palette (theme.c) as a theme's colours: readable, but for the scroll bars' advisory."""
        with open(os.path.join(ROOT, "src", "features", "theme.c")) as fh:
            text = fh.read()
        rows = re.findall(r'\{ "(\w+)", N_\("\w+"\), BASE\(([^)]*)\) \}', text.replace("\n", " "))
        self.assertEqual(len(rows), 6)
        fields = ["background", "panel", "text", "text_dim", "line", "warning", "status", "charging", "battery_low", "bolt", "toggle"]
        for key, args in rows:
            vals = [a.strip().lower()[2:8] for a in args.split(",")]
            d = os.path.join(self.tmp, "palette-" + key)
            os.makedirs(d)
            with open(os.path.join(d, "theme.txt"), "w") as fh:
                fh.write("".join(f"colour.{f} = {v}\n" for f, v in zip(fields, vals)))
            code, report, _err = convert(d, d + "-out")
            self.assertEqual(code, 0, report)
            self.assertEqual([ln for ln in report.splitlines() if ln.startswith(("refused", "warning")) and "line" not in ln
                              and "theme.author" not in ln], [], key)

    def test_picture(self):
        """--picture: a PNG fitted into a box as a PPIMGZ1 file (scripts/build_previews.py)."""
        d = os.path.join(self.tmp, "picture")
        pictures(d)
        out = os.path.join(d, "icon.ppz")
        r = subprocess.run([TOOL, "--picture", os.path.join(d, "art", "icon.png"), out, "40", "30", "200"], capture_output=True, env=ENV)
        self.assertEqual(r.returncode, 0, r.stderr)
        with open(out, "rb") as fh:
            b = fh.read()
        self.assertEqual(b[:8], b"PPIMGZ1\0")
        self.assertEqual(struct.unpack_from("<II", b, 8), (30, 30))
        got = sha(b)
        if UPDATE:
            self.seen["picture"] = got
        else:
            self.assertEqual(got, self.golden.get("picture"))


if __name__ == "__main__":
    unittest.main()
